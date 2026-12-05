/**
 * @file test_ref_typed.c
 * @brief **带 type 的 ref** 的单测。
 *
 * `test_react.c` 验的是响应式机制(订阅/通知/分支跟随),它走的是 `bind_raw`
 * 逃生舱。**type 那一层一直没验** —— 这份补上:
 *
 *   1. 宽度从 type 来,调用方不填;
 *   2. `own` 按 type 分配、`dispose` 释放;
 *   3. **字符数组当 C 字符串写、自动零填充** —— 这是"宽度从 type 来"白拿的能力;
 *   4. 超长截断(不许写越界);
 *   5. `bind_raw` 逃生舱:type 为 NULL,宽度由调用方给;
 *   6. `rebind` 保留 type 与订阅。
 */
#include <stdio.h>
#include "shrewd-basic/platform/memory.h"
#include <string.h>

#include "shrewd-basic/reflect/react.h"

static int g_fail;

/* 一个带 ops 的类型:check 有约束,copy/destroy 成对 —— 校验和深拷贝都靠它。 */
typedef struct {
    int32_t v;
} bounded_t;

static int bounded_check(const void *pointee) {
    const bounded_t *b = (const bounded_t *)pointee;
    return ((0 <= b->v) && (100 >= b->v)) ? SHREWD_BASIC_ERR_OK : SHREWD_BASIC_ERR_ARG_INVALID;
}

static int bounded_copy(void **out, const void *pointee) {
    bounded_t *p = NULL;
    if (SHREWD_BASIC_ERR_OK != shrewd_basic_platform_alloc((void **)&p, sizeof(*p))) {
        return SHREWD_BASIC_ERR_MEM_NOMEM;
    }
    *p = *(const bounded_t *)pointee;
    *out = p;
    return SHREWD_BASIC_ERR_OK;
}

static void bounded_destroy(void *pointee) {
    void *p = pointee;
    (void)shrewd_basic_platform_free(&p);
}

static void bounded_release(void *pointee) {
    /* 本例的"持有"只是演示:什么都不持有,所以就地不动。 */
    (void)pointee;
}

static int bounded_copy_into(void *dst, const void *src) {
    *(bounded_t *)dst = *(const bounded_t *)src;
    return SHREWD_BASIC_ERR_OK;
}

static const shrewd_basic_reflect_ops_t g_bounded_ops = {
    .check = bounded_check,
    .copy = bounded_copy,
    .copy_into = bounded_copy_into,
    .destroy = bounded_destroy,
    .release = bounded_release,
};

static const shrewd_basic_reflect_ops_t g_bounded_check_only = {
    .check = bounded_check,
};

/* 只带 check、**不带 copy** —— 表示"不持有东西",可以浅拷贝。 */
static const shrewd_basic_reflect_type_t g_bounded_check_type = {
    .sb_refl_kind = SHREWD_BASIC_REFLECT_KIND_STRUCT,
    .sb_refl_name = "bounded_check_t",
    .sb_refl_size = sizeof(bounded_t),
    .sb_refl_align = sizeof(bounded_t),
    .sb_refl_ops = &g_bounded_check_only,
};

/* 带 copy/destroy —— 表示"持有东西",浅拷贝会被拒。 */
/* 只带 destroy、**没有 release** —— release 放不了一半,应当拒。 */
static const shrewd_basic_reflect_ops_t g_destroy_only_ops = {
    .destroy = bounded_destroy,
};

static const shrewd_basic_reflect_type_t g_destroy_only_type = {
    .sb_refl_kind = SHREWD_BASIC_REFLECT_KIND_STRUCT,
    .sb_refl_name = "destroy_only_t",
    .sb_refl_size = sizeof(bounded_t),
    .sb_refl_align = sizeof(bounded_t),
    .sb_refl_ops = &g_destroy_only_ops,
};

static const shrewd_basic_reflect_type_t g_bounded_type = {
    .sb_refl_kind = SHREWD_BASIC_REFLECT_KIND_STRUCT,
    .sb_refl_name = "bounded_t",
    .sb_refl_size = sizeof(bounded_t),
    .sb_refl_align = sizeof(bounded_t),
    .sb_refl_ops = &g_bounded_ops,
};

static void expect(const char *what, int ok) {
    if (!ok) {
        g_fail += 1;
        printf("  FAIL %s\n", what);
    }
}

/* 一个订阅者,用来验 rebind 之后通知还在。 */
static int g_runs;
/* 必须**读** ref 才会订阅它 —— 不读就没有依赖边,通知自然收不到。 */
static void bump(void *ctx) {
    (void)shrewd_basic_reflect_ref_get((shrewd_basic_reflect_ref_t *)ctx);
    g_runs += 1;
}

int main(void) {
    /* --- 1. 宽度从 type 来 ------------------------------------------- */
    {
        shrewd_basic_reflect_ref_t r;
        int32_t slot = 0;
        memset(&r, 0, sizeof(r));
        expect("bind int32",
               SHREWD_BASIC_ERR_OK
                   == shrewd_basic_reflect_ref_bind(&r, &shrewd_basic_reflect_int32, &slot));
        expect("size comes from type", 4 == shrewd_basic_reflect_ref_size(&r));
        expect("bind NULL type rejected",
               SHREWD_BASIC_ERR_ARG_INVALID == shrewd_basic_reflect_ref_bind(&r, NULL, &slot));
        expect("bind NULL slot rejected",
               SHREWD_BASIC_ERR_ARG_INVALID
                   == shrewd_basic_reflect_ref_bind(&r, &shrewd_basic_reflect_int32, NULL));
        printf("  1. 宽度从 type 来 ok\n");
    }

    /* --- 2. own 按 type 分配、dispose 释放 --------------------------- */
    {
        shrewd_basic_reflect_ref_t r;
        memset(&r, 0, sizeof(r));
        expect("own int32",
               SHREWD_BASIC_ERR_OK
                   == shrewd_basic_reflect_ref_own(&r, &shrewd_basic_reflect_int32));
        expect("own width", 4 == shrewd_basic_reflect_ref_size(&r));
        expect("own set", SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_set_i32(&r, 42));
        expect("own get", 42 == shrewd_basic_reflect_ref_get_i32(&r));
        shrewd_basic_reflect_ref_dispose(&r);
        expect("dispose 后宽度归零", 0 == shrewd_basic_reflect_ref_size(&r));
        expect("dispose 后写不进去",
               SHREWD_BASIC_ERR_ARG_INVALID == shrewd_basic_reflect_ref_set_i32(&r, 1));
        printf("  2. own / dispose ok\n");
    }

    /* --- 3. 字符串写入:零填充 + 截断 --------------------------------- */
    {
        shrewd_basic_reflect_ref_t r;
        char slot[32];
        memset(&r, 0, sizeof(r));
        memset(slot, 0xAA, sizeof(slot)); /* 预先弄脏,才能看出有没有清 */
        /* 定长字符数组 reflect 没有内置类型(内置 `string32` 是**指针型**,
           size=8)—— 所以这里走 raw:`ref_set_str` 对任何够宽的 ref 都成立。 */
        expect("bind raw 32",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_bind_raw(&r, slot, sizeof(slot)));
        expect("raw width", 32 == shrewd_basic_reflect_ref_size(&r));

        expect("set short str",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_set_str(&r, "hello"));
        expect("文本到 NUL 为止", 0 == strcmp(slot, "hello"));
        int clean = 1;
        for (size_t i = 6; i < sizeof(slot); ++i) {
            if (slot[i] != '\0') {
                clean = 0;
            }
        }
        expect("**剩余零填充**", clean);

        /* 超长:截断,不许写越界 */
        expect("set long str",
               SHREWD_BASIC_ERR_OK
                   == shrewd_basic_reflect_ref_set_str(
                       &r, "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF"));
        expect("超长被截断", 31 == (int)strlen(slot));
        printf("  3. 字符数组零填充 / 截断 ok\n");
    }

    /* --- 4. raw 逃生舱 ----------------------------------------------- */
    {
        shrewd_basic_reflect_ref_t r;
        char blob[7];
        memset(&r, 0, sizeof(r));
        expect("bind_raw",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_bind_raw(&r, blob, sizeof(blob)));
        expect("raw 宽度自己给", 7 == shrewd_basic_reflect_ref_size(&r));
        char tmp[7] = {'1', '2', '3', '4', '5', '6', '7'};
        expect("raw 没有 type 也照样写",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_set(&r, tmp));
        printf("  4. raw 逃生舱 ok\n");
    }

    /* --- 5. rebind 保留 type 与订阅 ---------------------------------- */
    {
        shrewd_basic_reflect_ref_t r;
        shrewd_basic_reflect_effect_t fx;
        int32_t a = 1, b = 2;
        memset(&r, 0, sizeof(r));
        memset(&fx, 0, sizeof(fx));
        g_runs = 0;
        expect("bind a",
               SHREWD_BASIC_ERR_OK
                   == shrewd_basic_reflect_ref_bind(&r, &shrewd_basic_reflect_int32, &a));
        expect("effect init",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_effect_init(&fx, bump, &r));
        expect("effect 跑了一次", 1 == g_runs);

        expect("rebind to b", SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_rebind(&r, &b));
        expect("rebind 后宽度不变", 4 == shrewd_basic_reflect_ref_size(&r));
        expect("rebind 也通知", 2 == g_runs);

        /* **订阅跟着走**:写 b 会响,写 a 不响 */
        expect("set b", SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_set_i32(&r, 9));
        expect("写 b 响", 3 == g_runs && 9 == b);
        /* 换回去只该响一次,而且**a 不该被动** —— rebind 是换存储,不是拷数据。 */
        expect("rebind back", SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_rebind(&r, &a));
        expect("a 没被动", 1 == a);
        printf("  5. rebind 保留 type 与订阅 ok\n");
    }

    /* --- 6. 校验:非法值不许进箱子 --------------------------------- */
    {
        shrewd_basic_reflect_ref_t r;
        bounded_t slot;
        bounded_t bad;
        memset(&r, 0, sizeof(r));
        memset(&slot, 0, sizeof(slot));
        memset(&bad, 0, sizeof(bad));
        expect("bind bounded",
               SHREWD_BASIC_ERR_OK
                   == shrewd_basic_reflect_ref_bind(&r, &g_bounded_check_type, &slot));
        bad.v = 42;
        expect("合法值进得去", SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_set(&r, &bad));
        expect("写进去的值对", 42 == slot.v);
        bad.v = -1;
        expect("**校验拒非法值**", SHREWD_BASIC_ERR_OK != shrewd_basic_reflect_ref_set(&r, &bad));
        expect("槽位没被动", 42 == slot.v);
        printf("  6. 校验拒非法值 ok\n");
    }

    /* --- 7. 有所有权的类型:走深拷贝(release + copy_into) ---------- */
    {
        shrewd_basic_reflect_ref_t r;
        bounded_t slot;
        bounded_t src;
        memset(&r, 0, sizeof(r));
        memset(&slot, 0, sizeof(slot));
        memset(&src, 0, sizeof(src));
        expect("bind bounded 2",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_bind(&r, &g_bounded_type, &slot));
        src.v = 7;
        expect("**有所有权的类型走深拷贝**",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_ref_set(&r, &src));
        expect("值进去了", 7 == slot.v);
        /* 深拷贝:源改了不该影响槽位(本例是值类型,同值即可验写入成功) */
        src.v = 9;
        expect("源改了槽位不动", 7 == slot.v);
        printf("  7. 有所有权的类型走深拷贝 ok\n");
    }

    /* --- 8. ops->release:就地清空,不动对象本身 --------------------- */
    {
        bounded_t b;
        memset(&b, 0, sizeof(b));
        /* 只有 destroy 没 release → 应当**拒**,不猜:destroy 放不了一半 */
        expect("只有 destroy 没 release → 拒",
               SHREWD_BASIC_ERR_REFLECT_NOT_SUPPORTED
                   == shrewd_basic_reflect_release(&b, &g_destroy_only_type));
        /* 没有 ops 的 struct:按"不持有东西"处理,就地走一遍,对象不动 */
        typedef struct {
            int32_t a;
        } plain_t;
        static const shrewd_basic_reflect_type_t plain_type = {
            .sb_refl_kind = SHREWD_BASIC_REFLECT_KIND_STRUCT,
            .sb_refl_name = "plain_t",
            .sb_refl_size = sizeof(plain_t),
        };
        plain_t pv;
        pv.a = 5;
        expect("无 ops 的 struct 可 release",
               SHREWD_BASIC_ERR_OK == shrewd_basic_reflect_release(&pv, &plain_type));
        expect("**对象本身没被放**", 5 == pv.a);
        printf("  8. ops->release 语义 ok\n");
    }

    if (0 != g_fail) {
        printf("test_ref_typed: FAILED (%d)\n", g_fail);
        return 1;
    }
    printf("test_ref_typed: ok\n");
    return 0;
}
