/**
 * @file react.c
 * @brief Reactive primitives: the dependency graph behind
 *        ref/effect/computed/watch (docs: reflect.md / react.h).
 *
 * Dependency edges are the only allocations in the module (one edge
 * per (ref, effect) pair, freed on re-track or dispose); the ref and
 * effect objects themselves are caller-embedded. Tricking used for
 * auto-tracking: a module-level "current effect" cursor; every
 * ref_get() while an effect runs records the (ref, effect) edge.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "shrewd-basic/platform/memory.h"
#include "shrewd-basic/reflect/react.h"

/* --- internal: dependency edges ----------------------------------------- */

typedef struct react_edge {
    shrewd_basic_reflect_ref_t *ref;
    shrewd_basic_reflect_effect_t *effect;
    struct react_edge *ref_next;
    struct react_edge *ref_prev;
    struct react_edge *fx_next;
    struct react_edge *fx_prev;
} react_edge_t;

#define REACT_F_RUNNING 1
#define REACT_F_DIRTY 2

/* The effect currently collecting dependencies (NULL outside a run). */
static shrewd_basic_reflect_effect_t *g_react_current = NULL;

static void react_edge_unlink(react_edge_t *edge) {
    if (NULL != edge->ref_prev) {
        edge->ref_prev->ref_next = edge->ref_next;
    } else if (NULL != edge->ref) {
        edge->ref->react_subs = edge->ref_next;
    }
    if (NULL != edge->ref_next) {
        edge->ref_next->ref_prev = edge->ref_prev;
    }
    if (NULL != edge->fx_prev) {
        edge->fx_prev->fx_next = edge->fx_next;
    } else if (NULL != edge->effect) {
        edge->effect->react_deps = edge->fx_next;
    }
    if (NULL != edge->fx_next) {
        edge->fx_next->fx_prev = edge->fx_prev;
    }
    {
        void *old = edge;
        (void)shrewd_basic_platform_free(&old);
    }
}

static void react_effect_clear(shrewd_basic_reflect_effect_t *effect) {
    react_edge_t *edge = (react_edge_t *)effect->react_deps;
    while (NULL != edge) {
        react_edge_t *next = edge->fx_next;
        react_edge_unlink(edge);
        edge = next;
    }
    effect->react_deps = NULL;
}

static int react_track(shrewd_basic_reflect_ref_t *ref, shrewd_basic_reflect_effect_t *effect) {
    react_edge_t *edge = NULL;
    for (react_edge_t *e = (react_edge_t *)effect->react_deps; NULL != e; e = e->fx_next) {
        if (e->ref == ref) {
            return SHREWD_BASIC_ERR_OK; /* already tracked this run */
        }
    }
    if (SHREWD_BASIC_ERR_OK != shrewd_basic_platform_calloc((void **)&edge, 1, sizeof(*edge))) {
        return SHREWD_BASIC_ERR_MEM_NOMEM;
    }
    edge->ref = ref;
    edge->effect = effect;
    edge->ref_next = (react_edge_t *)ref->react_subs;
    if (NULL != edge->ref_next) {
        edge->ref_next->ref_prev = edge;
    }
    ref->react_subs = edge;
    edge->fx_next = (react_edge_t *)effect->react_deps;
    if (NULL != edge->fx_next) {
        edge->fx_next->fx_prev = edge;
    }
    effect->react_deps = edge;
    return SHREWD_BASIC_ERR_OK;
}

static int react_effect_run(shrewd_basic_reflect_effect_t *effect);

/* Fire every subscriber of @p ref (synchronous; re-entry defers). */
static void react_ref_notify(shrewd_basic_reflect_ref_t *ref) {
    react_edge_t *edge = (react_edge_t *)ref->react_subs;
    while (NULL != edge) {
        react_edge_t *next = edge->ref_next;
        (void)react_effect_run(edge->effect);
        edge = next;
    }
}

static int react_effect_run(shrewd_basic_reflect_effect_t *effect) {
    if (0 != (effect->react_flags & REACT_F_RUNNING)) {
        effect->react_flags |= REACT_F_DIRTY; /* re-run after the current pass */
        return SHREWD_BASIC_ERR_OK;
    }
    effect->react_flags |= REACT_F_RUNNING;
    for (;;) {
        int status = 0;
        shrewd_basic_reflect_effect_t *saved = g_react_current;
        effect->react_flags &= (int)~REACT_F_DIRTY;
        react_effect_clear(effect);
        g_react_current = effect;
        effect->fn(effect->ctx);
        g_react_current = saved;
        if (0 == (effect->react_flags & REACT_F_DIRTY)) {
            break;
        }
        (void)status;
    }
    effect->react_flags &= (int)~REACT_F_RUNNING;
    return SHREWD_BASIC_ERR_OK;
}

/* --- ref ---------------------------------------------------------------- */

/* --- 批量:攒一批写、一次通知 ---------------------------------------- */

#define REACT_BATCH_MAX 64

static int g_batch_depth;
static shrewd_basic_reflect_ref_t *g_batch_refs[REACT_BATCH_MAX];
static size_t g_batch_count;

int shrewd_basic_reflect_ref_batch_begin(void) {
    if (0 == g_batch_depth) {
        g_batch_count = 0;
    }
    g_batch_depth += 1;
    return SHREWD_BASIC_ERR_OK;
}

int shrewd_basic_reflect_ref_batch_end(void) {
    if (0 == g_batch_depth) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    g_batch_depth -= 1;
    if (0 != g_batch_depth) {
        return SHREWD_BASIC_ERR_OK; /* 嵌套:等最外层那一下 */
    }
    for (size_t i = 0; i < g_batch_count; ++i) {
        react_ref_notify(g_batch_refs[i]);
    }
    g_batch_count = 0;
    return SHREWD_BASIC_ERR_OK;
}

/* 写入时若在批里,只记一笔,不发通知。同一格只记一次。 */
static void react_batch_record(shrewd_basic_reflect_ref_t *ref) {
    for (size_t i = 0; i < g_batch_count; ++i) {
        if (g_batch_refs[i] == ref) {
            return;
        }
    }
    if (REACT_BATCH_MAX <= g_batch_count) {
        /* 满了就当没在批里 —— 通知不会丢,只是这次不合并。 */
        react_ref_notify(ref);
        return;
    }
    g_batch_refs[g_batch_count] = ref;
    g_batch_count += 1;
}

size_t shrewd_basic_reflect_ref_size(const shrewd_basic_reflect_ref_t *ref) {
    return (NULL != ref) ? ref->size : 0;
}

int shrewd_basic_reflect_ref_bind(shrewd_basic_reflect_ref_t *ref,
                                  const shrewd_basic_reflect_type_t *type,
                                  void *slot) {
    if ((NULL == ref) || (NULL == slot) || (NULL == type) || (0 == type->sb_refl_size)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    ref->type = type;
    ref->slot = slot;
    ref->size = type->sb_refl_size;
    ref->react_subs = NULL; /* 初始化:清订阅链。保留订阅的是 rebind */
    ref->react_owned = 0;
    return SHREWD_BASIC_ERR_OK;
}

int shrewd_basic_reflect_ref_bind_raw(shrewd_basic_reflect_ref_t *ref, void *slot, size_t size) {
    if ((NULL == ref) || (NULL == slot) || (0 == size)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    /* 逃生舱:type 给 NULL —— 就是一坨字节,没有校验/打印/深拷贝。 */
    ref->type = NULL;
    ref->slot = slot;
    ref->size = size;
    ref->react_subs = NULL;
    ref->react_owned = 0;
    return SHREWD_BASIC_ERR_OK;
}

int shrewd_basic_reflect_ref_own(shrewd_basic_reflect_ref_t *ref,
                                 const shrewd_basic_reflect_type_t *type) {
    if ((NULL == ref) || (NULL == type) || (0 == type->sb_refl_size)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    size_t size = type->sb_refl_size;
    void *slot = NULL;
    if (SHREWD_BASIC_ERR_OK != shrewd_basic_platform_calloc(&slot, 1, size)) {
        return SHREWD_BASIC_ERR_MEM_NOMEM;
    }
    ref->type = type;
    ref->slot = slot;
    ref->size = size;
    ref->react_subs = NULL;
    ref->react_owned = 1;
    return SHREWD_BASIC_ERR_OK;
}

int shrewd_basic_reflect_ref_own_raw(shrewd_basic_reflect_ref_t *ref, size_t size) {
    if ((NULL == ref) || (0 == size)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    void *slot = NULL;
    if (SHREWD_BASIC_ERR_OK != shrewd_basic_platform_calloc(&slot, 1, size)) {
        return SHREWD_BASIC_ERR_MEM_NOMEM;
    }
    ref->type = NULL;
    ref->slot = slot;
    ref->size = size;
    ref->react_subs = NULL;
    ref->react_owned = 1;
    return SHREWD_BASIC_ERR_OK;
}

int shrewd_basic_reflect_ref_rebind(shrewd_basic_reflect_ref_t *ref, void *slot) {
    if ((NULL == ref) || (NULL == slot)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    if (0 != ref->react_owned) {
        return SHREWD_BASIC_ERR_ARG_INVALID; /* own 的存储归自己,没有"改指向" */
    }
    ref->slot = slot;
    react_ref_notify(ref); /* 读者拿到的东西换了,通知一次 */
    return SHREWD_BASIC_ERR_OK;
}

void shrewd_basic_reflect_ref_dispose(shrewd_basic_reflect_ref_t *ref) {
    if (NULL == ref) {
        return;
    }
    if (0 != ref->react_owned) {
        void *slot = ref->slot;
        (void)shrewd_basic_platform_free(&slot);
        ref->react_owned = 0;
    }
    ref->slot = NULL;
    ref->size = 0;
}

int shrewd_basic_reflect_ref_set(shrewd_basic_reflect_ref_t *ref, const void *value) {
    if ((NULL == ref) || (NULL == value) || (NULL == ref->slot)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    /*
     * **写进箱子 = 校验 + 拷入**,顺序不能反:
     *   1. `reflect_check` 走遍类型图的 ops->check —— 非法值不许进数据;
     *   2. 深拷贝:`copy` 克隆出一份独立的图,再把**根字节**搬进槽位。
     *      槽位里旧的那张图先 `destroy` 掉 —— 否则带指针目标的类型会漏。
     *      只搬根、不搬克隆本体,是因为槽位是定长缓冲,而 `copy` 出来的是
     *      单独分配的根。
     */
    if (NULL != ref->type) {
        int status = shrewd_basic_reflect_check(value, ref->type);
        if (SHREWD_BASIC_ERR_OK != status) {
            return status; /* 校验不过就不写 */
        }
        /*
         * **深拷贝暂时不做** —— reflect 的 `ops->destroy` 是 `ops->copy` 的逆,
         * 它**连对象本身一起释放**(「Release an object produced by copy」)。
         * 而 ref 的槽位不是 copy 出来的,拿 destroy 去清它会把槽位本身 free 掉
         * (实测 `free(): invalid pointer`)。
         *
         * 要支持"拷进已有槽位",reflect 需要一个 `ops->release(pointee)` ——
         * 只放它持有的一切、不放对象本身。**那个口子没有,所以这里只能浅拷贝。**
         * 带指针目标的类型,由应用自己用 `reflect_copy`/`reflect_destroy` 管。
         */
        /*
         * **持有东西的类型(`ops->copy` / `ops->copy_into`)必须深拷贝** ——
         * 浅拷贝会让槽位和源共享指针,之后两边各 release 一次就是双释放。
         *
         * 路子是 `release` 旧内容 + `copy_into` 新内容:两个口子配套,
         * 一个清空、一个克隆写进已有内存。
         */
        int owned = (NULL != ref->type->sb_refl_ops)
                    && ((NULL != ref->type->sb_refl_ops->copy)
                        || (NULL != ref->type->sb_refl_ops->copy_into));
        if (0 != owned) {
            int deep = shrewd_basic_reflect_release(ref->slot, ref->type);
            if (SHREWD_BASIC_ERR_OK != deep) {
                return deep; /* 放不掉旧内容就不动它 */
            }
            deep = shrewd_basic_reflect_copy_into(ref->slot, value, ref->type);
            if (SHREWD_BASIC_ERR_OK != deep) {
                return deep;
            }
        } else {
            memcpy(ref->slot, value, ref->size);
        }
    } else {
        /* raw:没有类型,只能浅拷贝 —— 调用方自己保证里面没有要共享的指针。 */
        memcpy(ref->slot, value, ref->size);
    }
    react_ref_notify(ref);
    return SHREWD_BASIC_ERR_OK;
}

/*
 * 按 C 字符串写:拷到 NUL 为止,**剩下的零填充**到 ref 的宽度,超长截断。
 *
 * 它对**任何够宽的 ref** 都成立 —— 不看 type。理由:reflect 的内置串类型
 * (`string`/`string16`/`string32`)是**指针型**(size=8),不是定长字符数组;
 * 而定长数组得由调用方用 reflect 宏声明。与其让 `ref_set` 去猜 kind,不如
 * 把"写文本"这件事单独做成一个入口 —— **它就是那个零填充的写法**。
 */
int shrewd_basic_reflect_ref_set_str(shrewd_basic_reflect_ref_t *ref, const char *text) {
    if ((NULL == ref) || (NULL == ref->slot)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    size_t size = ref->size;
    const char *src = (NULL != text) ? text : "";
    (void)memset(ref->slot, 0, size);
    size_t n = 0;
    while ((n + 1 < size) && (src[n] != '\0')) {
        n += 1;
    }
    (void)memcpy(ref->slot, src, n);
    if (0 != g_batch_depth) {
        react_batch_record(ref); /* 攒着,一批一次 */
    } else {
        react_ref_notify(ref);
    }
    return SHREWD_BASIC_ERR_OK;
}

/* --- 标量便捷:省掉 sizeof 和强转 ------------------------------------- */

int shrewd_basic_reflect_ref_set_i32(shrewd_basic_reflect_ref_t *ref, int32_t value) {
    return shrewd_basic_reflect_ref_set(ref, &value);
}

int32_t shrewd_basic_reflect_ref_get_i32(shrewd_basic_reflect_ref_t *ref) {
    if ((NULL == ref) || (sizeof(int32_t) != ref->size)) {
        return 0;
    }
    return *(const int32_t *)shrewd_basic_reflect_ref_get(ref);
}

int shrewd_basic_reflect_ref_set_u32(shrewd_basic_reflect_ref_t *ref, uint32_t value) {
    return shrewd_basic_reflect_ref_set(ref, &value);
}

uint32_t shrewd_basic_reflect_ref_get_u32(shrewd_basic_reflect_ref_t *ref) {
    if ((NULL == ref) || (sizeof(uint32_t) != ref->size)) {
        return 0;
    }
    return *(const uint32_t *)shrewd_basic_reflect_ref_get(ref);
}

const void *shrewd_basic_reflect_ref_get(shrewd_basic_reflect_ref_t *ref) {
    if (NULL == ref) {
        return NULL;
    }
    if (NULL != g_react_current) {
        (void)react_track(ref, g_react_current); /* allocation failure: untracked dependency */
    }
    return ref->slot;
}

/* --- effect ------------------------------------------------------------- */

int shrewd_basic_reflect_effect_init(shrewd_basic_reflect_effect_t *effect,
                                     shrewd_basic_reflect_effect_fn fn,
                                     void *ctx) {
    if ((NULL == effect) || (NULL == fn)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    effect->fn = fn;
    effect->ctx = ctx;
    effect->react_deps = NULL;
    effect->react_flags = 0;
    return react_effect_run(effect);
}

int shrewd_basic_reflect_effect_run(shrewd_basic_reflect_effect_t *effect) {
    if ((NULL == effect) || (NULL == effect->fn)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    return react_effect_run(effect);
}

void shrewd_basic_reflect_effect_dispose(shrewd_basic_reflect_effect_t *effect) {
    if (NULL != effect) {
        react_effect_clear(effect);
    }
}

/* --- computed ----------------------------------------------------------- */

static void react_computed_run(void *ctx) {
    shrewd_basic_reflect_computed_t *computed = (shrewd_basic_reflect_computed_t *)ctx;
    if (SHREWD_BASIC_ERR_OK
        == computed->fn(computed->ctx, computed->ref.slot, computed->ref.size)) {
        react_ref_notify(&computed->ref); /* value replaced: wake consumers */
    }
}

int shrewd_basic_reflect_computed_init_raw(shrewd_basic_reflect_computed_t *computed,
                                           shrewd_basic_reflect_computed_fn fn,
                                           void *ctx,
                                           void *slot,
                                           size_t size) {
    int status = 0;
    if ((NULL == computed) || (NULL == fn)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    computed->fn = fn;
    computed->ctx = ctx;
    status = shrewd_basic_reflect_ref_bind_raw(&computed->ref, slot, size);
    if (SHREWD_BASIC_ERR_OK != status) {
        return status;
    }
    return shrewd_basic_reflect_effect_init(&computed->effect, react_computed_run, computed);
}

int shrewd_basic_reflect_computed_init(shrewd_basic_reflect_computed_t *computed,
                                       shrewd_basic_reflect_computed_fn fn,
                                       void *ctx,
                                       const shrewd_basic_reflect_type_t *type,
                                       void *slot) {
    int status = 0;
    if ((NULL == computed) || (NULL == fn)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    computed->fn = fn;
    computed->ctx = ctx;
    status = shrewd_basic_reflect_ref_bind(&computed->ref, type, slot);
    if (SHREWD_BASIC_ERR_OK != status) {
        return status;
    }
    return shrewd_basic_reflect_effect_init(&computed->effect, react_computed_run, computed);
}

void shrewd_basic_reflect_computed_dispose(shrewd_basic_reflect_computed_t *computed) {
    if (NULL != computed) {
        shrewd_basic_reflect_effect_dispose(&computed->effect);
    }
}

/* --- watch -------------------------------------------------------------- */

static void react_watch_run(void *ctx) {
    shrewd_basic_reflect_watch_t *watch = (shrewd_basic_reflect_watch_t *)ctx;
    const void *cur = shrewd_basic_reflect_ref_get(watch->ref); /* tracks */
    if (0 != watch->react_first) {
        watch->react_first = 0; /* snapshot only: watch fires on CHANGE */
        memcpy(watch->react_memo, cur, watch->react_memosz);
        return;
    }
    watch->fn(watch->ctx, watch->react_memo, cur, watch->react_memosz);
    memcpy(watch->react_memo, cur, watch->react_memosz);
}

int shrewd_basic_reflect_watch_init(shrewd_basic_reflect_watch_t *watch,
                                    shrewd_basic_reflect_ref_t *ref,
                                    shrewd_basic_reflect_watch_fn fn,
                                    void *ctx,
                                    void *memo,
                                    size_t size) {
    if ((NULL == watch) || (NULL == ref) || (NULL == fn) || (NULL == memo)) {
        return SHREWD_BASIC_ERR_ARG_INVALID;
    }
    if (size != ref->size) {
        return SHREWD_BASIC_ERR_REFLECT_MISMATCH;
    }
    watch->ref = ref;
    watch->fn = fn;
    watch->ctx = ctx;
    watch->react_memo = memo;
    watch->react_memosz = size;
    watch->react_first = 1;
    memset(memo, 0, size);
    return shrewd_basic_reflect_effect_init(&watch->effect, react_watch_run, watch);
}

void shrewd_basic_reflect_watch_dispose(shrewd_basic_reflect_watch_t *watch) {
    if (NULL != watch) {
        shrewd_basic_reflect_effect_dispose(&watch->effect);
    }
}
