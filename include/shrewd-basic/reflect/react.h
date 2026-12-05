#ifndef SHREWD_BASIC_REFLECT_REACT_H
#define SHREWD_BASIC_REFLECT_REACT_H

/**
 * @file react.h
 * @brief Reactive primitives: ref / effect / computed / watch - the
 *        dependency-graph half of "one value changes, every consumer
 *        follows automatically". GUI-agnostic; LVGL bindings, protocol
 *        adapters and derived module states are all consumers.
 *
 * Mechanics: an effect registers which refs it READS while running
 * (track-during-run via a current-effect cursor); shrewd_basic_reflect_ref_set()
 * re-runs every subscribed effect. ref/effect/computed/watch objects
 * are caller-embedded (no allocation); only the link nodes between
 * them are allocated (and freed on dispose).
 *
 *     shrewd_basic_reflect_ref_t count;
 *     int32_t storage = 0;
 *     shrewd_basic_reflect_ref_bind(&count, &storage, sizeof(storage));
 *     shrewd_basic_reflect_effect_init(&fx, render, ctx);   (runs now)
 *     shrewd_basic_reflect_ref_set(&count, &next, sizeof(next));
 *            (render() re-runs automatically)
 *
 * Threading: effects run synchronously inside the ref_set call - the
 * the caller thread owns the update (UI kits marshal ref_set onto
 * their UI thread first, see docs/reflect.md).
 */

#include <stddef.h>
#include <stdint.h>

#include "shrewd-basic/platform/error.h"
#include "shrewd-basic/reflect/reflect.h"

typedef struct shrewd_basic_reflect_ref shrewd_basic_reflect_ref_t;
typedef struct shrewd_basic_reflect_effect shrewd_basic_reflect_effect_t;
typedef struct shrewd_basic_reflect_computed shrewd_basic_reflect_computed_t;
typedef struct shrewd_basic_reflect_watch shrewd_basic_reflect_watch_t;

/** Effect body: read refs via shrewd_basic_reflect_ref_get() to track them. */
typedef void (*shrewd_basic_reflect_effect_fn)(void *ctx);

/** Computed body: derive the value into @p out (=@c size bytes). */
typedef int (*shrewd_basic_reflect_computed_fn)(void *ctx, void *out, size_t size);

/** Watch callback: fires on change with the previous and new value. */
typedef void (*shrewd_basic_reflect_watch_fn)(void *ctx,
                                              const void *old_value,
                                              const void *new_value,
                                              size_t size);

/**
 * A bindable value cell: "where the data lives + how wide + who is
 * subscribed to it". The handle the whole reactive layer keys on.
 *
 * Two ways to hold the data — the caller picks one per ref:
 *   - **bind**  borrow external memory; the caller owns the bytes;
 *   - **own**   the ref allocates and frees the bytes; the caller never
 *               touches a raw pointer, so it cannot leak or dangle.
 *
 * Placement does not matter, **lifetime does**: a ref must outlive every
 * binding that points at it (bindings hold `ref *`). Embedding a ref in a
 * caller-held struct is the usual choice; a function-local ref is not.
 */
struct shrewd_basic_reflect_ref {
    /** 该值的类型描述:宽度、kind、校验、打印、深拷贝全从它来。NULL = raw。 */
    const shrewd_basic_reflect_type_t *type;
    void *slot;       /**< Value storage. `bind`: caller-owned. `own`: ref-owned. */
    size_t size;      /**< Value width in bytes — 从 type 来(raw 时由调用方给)。 */
    void *react_subs; /**< internal: subscriber edges. */
    int react_owned;  /**< internal: 1 = `slot` was allocated by `own`, free it. */
};

struct shrewd_basic_reflect_effect {
    shrewd_basic_reflect_effect_fn fn;
    void *ctx;
    void *react_deps; /**< internal: dependency edges. */
    int react_flags;  /**< internal: dirty/running state. */
};

struct shrewd_basic_reflect_computed {
    shrewd_basic_reflect_ref_t ref;
    shrewd_basic_reflect_effect_t effect;
    shrewd_basic_reflect_computed_fn fn;
    void *ctx;
};

struct shrewd_basic_reflect_watch {
    shrewd_basic_reflect_effect_t effect;
    shrewd_basic_reflect_ref_t *ref;
    shrewd_basic_reflect_watch_fn fn;
    void *ctx;
    void *react_memo;    /**< internal: previous value snapshot. */
    size_t react_memosz; /**< internal: snapshot width. */
    int react_first;     /**< internal: skip the initial run. */
};

/* --- ref: value cell + subscriber list ---------------------------------- */

/** Value width in bytes (0 if @p ref is NULL). */
size_t shrewd_basic_reflect_ref_size(const shrewd_basic_reflect_ref_t *ref);

/**
 * **Borrow** external storage: the bytes at @p slot stay the caller's,
 * and so does their lifetime.
 *
 * @param ref  caller-embedded ref object.
 * @param slot @c size readable/writable bytes owned by the caller.
 * @param size value width in bytes; must be > 0.
 * @return `SHREWD_BASIC_ERR_OK`, or `SHREWD_BASIC_ERR_ARG_INVALID`.
 */
int shrewd_basic_reflect_ref_bind(shrewd_basic_reflect_ref_t *ref,
                                  const shrewd_basic_reflect_type_t *type,
                                  void *slot);

/**
 * **Own** the data: the ref allocates @c size bytes and frees them on
 * `shrewd_basic_reflect_ref_dispose()`. The caller touches the value only
 * through `ref_set` / `ref_get`, so it can neither leak nor dangle it.
 *
 * @return `SHREWD_BASIC_ERR_OK`, `SHREWD_BASIC_ERR_ARG_INVALID`, or
 *         `SHREWD_BASIC_ERR_MEM_NOMEM`.
 */
int shrewd_basic_reflect_ref_own(shrewd_basic_reflect_ref_t *ref,
                                 const shrewd_basic_reflect_type_t *type);

/**
 * Re-point a **bound** ref at different storage (the widget tree stays,
 * only the data source changes). Notifies subscribers afterwards — the
 * value they read is no longer the one they had.
 *
 * Only meaningful for `bind`; an `own`ed ref owns its bytes and has no
 * "somewhere else" to point at.
 *
 * @return `SHREWD_BASIC_ERR_OK`, `SHREWD_BASIC_ERR_ARG_INVALID`, or
 *         `SHREWD_BASIC_ERR_REFLECT_MISMATCH` if @p size differs.
 */
int shrewd_basic_reflect_ref_rebind(shrewd_basic_reflect_ref_t *ref, void *slot);

/**
 * **逃生舱**:@p type 给 NULL 的 `bind` —— 退回"就是一坨字节"的行为。
 * 例外,不是默认:享受不到校验、打印、深拷贝。
 */
int shrewd_basic_reflect_ref_bind_raw(shrewd_basic_reflect_ref_t *ref, void *slot, size_t size);

/** `own` 的逃生舱:自己分配 @p size 字节,但不带 type。 */
int shrewd_basic_reflect_ref_own_raw(shrewd_basic_reflect_ref_t *ref, size_t size);

/**
 * Release internally-owned data. **No-op for `bind`** — borrowed bytes are
 * not the ref's to free. Idempotent.
 */
void shrewd_basic_reflect_ref_dispose(shrewd_basic_reflect_ref_t *ref);

/**
 * 开一批:`ref_set` **只写不通知**,攒到 `ref_batch_end` 一次发。
 *
 * 解「一次外部事件改多个字段」—— 一批写、一次通知,而不是 N 次重跑。
 * 每个被写的 ref 在结尾**只通知一次**(去重),所以改同一格三次也只醒一次。
 *
 * 可嵌套:内层 `begin`/`end` 不发通知,最外层那一下才发。
 * @return `SHREWD_BASIC_ERR_OK`,或 `SHREWD_BASIC_ERR_FULL` 攒满了。
 */
int shrewd_basic_reflect_ref_batch_begin(void);

/** 收一批:通知攒下的每个 ref 一次。嵌套时只在最外层生效。 */
int shrewd_basic_reflect_ref_batch_end(void);

/**
 * Write @p value and re-run subscribed effects (synchronously).
 * @p size must match the ref width (REFLECT_MISMATCH otherwise).
 */
int shrewd_basic_reflect_ref_set(shrewd_basic_reflect_ref_t *ref, const void *value);

/**
 * Read the current value AND register the running effect as a
 * subscriber (outside an effect run this is a plain read).
 */
/**
 * Read the current value AND register the running effect as a subscriber
 * (outside an effect run this is a plain read).
 *
 * @return the ref's storage — **treat it as read-only**; writing through
 *         it does not notify anyone. Use `ref_set` to change the value.
 */
const void *shrewd_basic_reflect_ref_get(shrewd_basic_reflect_ref_t *ref);

/* --- scalar shortcuts: skip the sizeof/cast ceremony ------------------- */

/**
 * 按 C 字符串写入:拷到 NUL 为止,**剩下的零填充**到 ref 的宽度,超长截断。
 *
 * **对任何够宽的 ref 都成立,不看 type** —— 它就是"写文本"的入口。内置串类型
 * (`string`/`string16`/`string32`)是**指针型**,定长字符数组得调用方自己声明,
 * 所以不该让 `ref_set` 去猜 kind。
 */
int shrewd_basic_reflect_ref_set_str(shrewd_basic_reflect_ref_t *ref, const char *text);

/** Write an `int32_t`. @return `SHREWD_BASIC_ERR_REFLECT_MISMATCH` if the ref is not 4 bytes. */
int shrewd_basic_reflect_ref_set_i32(shrewd_basic_reflect_ref_t *ref, int32_t value);
/** Read as `int32_t`; 0 if the ref is not 4 bytes. */
int32_t shrewd_basic_reflect_ref_get_i32(shrewd_basic_reflect_ref_t *ref);

/** Write a `uint32_t`. @return `SHREWD_BASIC_ERR_REFLECT_MISMATCH` if the ref is not 4 bytes. */
int shrewd_basic_reflect_ref_set_u32(shrewd_basic_reflect_ref_t *ref, uint32_t value);

/** Read as `uint32_t`; 0 if the ref is not 4 bytes. */
uint32_t shrewd_basic_reflect_ref_get_u32(shrewd_basic_reflect_ref_t *ref);

/* --- effect: auto-tracked re-computation -------------------------------- */

/** Bind @p fn to @p ctx and run it once (dependencies collected). */
int shrewd_basic_reflect_effect_init(shrewd_basic_reflect_effect_t *effect,
                                     shrewd_basic_reflect_effect_fn fn,
                                     void *ctx);

/** Re-run by hand (drops and re-collects dependencies). */
int shrewd_basic_reflect_effect_run(shrewd_basic_reflect_effect_t *effect);

/** Unsubscribe from all refs; safe to re-init afterwards. */
void shrewd_basic_reflect_effect_dispose(shrewd_basic_reflect_effect_t *effect);

/* --- computed: a ref whose value is derived automatically --------------- */

/**
 * Derived value: @p fn fills the storage of @p computed.ref from its
 * own dependencies; every ref_get inside @p fn is tracked. Read the
 * result with shrewd_basic_reflect_ref_get(&computed.ref).
 */
int shrewd_basic_reflect_computed_init(shrewd_basic_reflect_computed_t *computed,
                                       shrewd_basic_reflect_computed_fn fn,
                                       void *ctx,
                                       const shrewd_basic_reflect_type_t *type,
                                       void *slot);

/** 逃生舱:结果值不带类型(校验/打印/深拷贝都享受不到)。 */
int shrewd_basic_reflect_computed_init_raw(shrewd_basic_reflect_computed_t *computed,
                                           shrewd_basic_reflect_computed_fn fn,
                                           void *ctx,
                                           void *slot,
                                           size_t size);

/**
 * 停掉派生:退订依赖,并 `ref_dispose` 掉它的结果 ref(`own` 的数据一起还)。
 * 幂等。
 */
void shrewd_basic_reflect_computed_dispose(shrewd_basic_reflect_computed_t *computed);

/* --- watch: fire on change (not on the initial run) --------------------- */

/**
 * Call @p fn(old, new) whenever @p ref changes; @p memo is caller
 * storage of @c size bytes holding the previous value between calls.
 */
int shrewd_basic_reflect_watch_init(shrewd_basic_reflect_watch_t *watch,
                                    shrewd_basic_reflect_ref_t *ref,
                                    shrewd_basic_reflect_watch_fn fn,
                                    void *ctx,
                                    void *memo,
                                    size_t size);

/**
 * 停掉观察:退订、释放内部的旧值快照。幂等。
 */
void shrewd_basic_reflect_watch_dispose(shrewd_basic_reflect_watch_t *watch);

#endif /* SHREWD_BASIC_REFLECT_REACT_H */
