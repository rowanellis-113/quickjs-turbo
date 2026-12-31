/* Regression tests for compiler-memory shared sources, AVL indexing,
 * escaping-closure shrink, glibc malloc_trim gating, and custom-allocator
 * arena page release under tight host quotas. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs.h"
#include "quickjs-turbo.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif
#if defined(__SANITIZE_ADDRESS__)
#define QJS_TEST_ASAN_ACTIVE 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define QJS_TEST_ASAN_ACTIVE 1
#endif
#endif

#if defined(__GLIBC__) && defined(QJS_TEST_WRAP_MALLOC_TRIM)
static int g_trim_calls = 0;
int __real_malloc_trim(size_t pad);
int __wrap_malloc_trim(size_t pad)
{
    g_trim_calls++;
    return __real_malloc_trim(pad);
}
#endif

typedef struct QuotaHeader {
    size_t size;
    size_t pad;
} QuotaHeader;

typedef struct QuotaLedger {
    size_t live;
    size_t count;
    size_t calls;
    size_t last_request;
    size_t limit;
} QuotaLedger;

static void *ql_alloc(void *opaque, size_t n)
{
    QuotaLedger *l = (QuotaLedger *)opaque;
    if (n > SIZE_MAX - sizeof(QuotaHeader))
        return NULL;
    if (l->live + n > l->limit)
        return NULL;
    QuotaHeader *h = (QuotaHeader *)malloc(sizeof(QuotaHeader) + n);
    if (!h)
        return NULL;
    h->size = n;
    h->pad = 0;
    l->live += n;
    l->count++;
    l->calls++;
    l->last_request = n;
    return h + 1;
}

static void *ql_calloc(void *opaque, size_t n, size_t size)
{
    if (size && n > SIZE_MAX / size)
        return NULL;
    void *p = ql_alloc(opaque, n * size);
    if (p)
        memset(p, 0, n * size);
    return p;
}

static void ql_free(void *opaque, void *p)
{
    if (!p)
        return;
    QuotaLedger *l = (QuotaLedger *)opaque;
    QuotaHeader *h = (QuotaHeader *)p - 1;
    assert(l->count > 0 && l->live >= h->size);
    l->live -= h->size;
    l->count--;
    free(h);
}

static void *ql_realloc(void *opaque, void *p, size_t n)
{
    QuotaLedger *l = (QuotaLedger *)opaque;
    if (!p)
        return ql_alloc(opaque, n);
    if (n == 0) {
        ql_free(opaque, p);
        return NULL;
    }
    QuotaHeader *h = (QuotaHeader *)p - 1;
    size_t old = h->size;
    if (n > old && l->live - old + n > l->limit)
        return NULL;
    QuotaHeader *nh = (QuotaHeader *)realloc(h, sizeof(QuotaHeader) + n);
    if (!nh)
        return NULL;
    nh->size = n;
    l->live = l->live - old + n;
    l->calls++;
    l->last_request = n;
    return nh + 1;
}

static size_t ql_usable(const void *p)
{
    return p ? ((const QuotaHeader *)p - 1)->size : 0;
}

static const JSMallocFunctions g_ql_hooks = {ql_calloc, ql_alloc, ql_free, ql_realloc, ql_usable};

#ifdef QJS_TEST_OWN_BYTECODE_TAIL
extern void JS_FrameOwnBytecodeConfigure(void);
extern int JS_FrameOwnBytecodeTailActive(void);
extern void *JS_FrameOwnBytecodeAllocateCodeContext(JSContext *, size_t, size_t);
extern void *JS_FrameOwnBytecodeAllocateContext(JSContext *, size_t);

static void test_own_bytecode_tail(void)
{
    static const size_t cases[][2] = {{0, 0}, {1, 7}, {2047, 2053}, {2048, 2054}, {2049, 0}};
    static const size_t sizes[] = {1024, 4096};
    QuotaLedger ledger = {0, 0, 0, 0, SIZE_MAX};
    JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &ledger);
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
    JS_FrameOwnBytecodeConfigure();
    assert(JS_FrameOwnBytecodeTailActive());
    for (size_t s = 0; s < 2; s++) {
        size_t size = sizes[s];
        ledger.last_request = 0;
        void *p = js_calloc_rt(rt, 1, size);
        assert(p && ledger.last_request >= size);
        size_t base = ledger.last_request;
        js_free_rt(rt, p);
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            ledger.last_request = 0;
            p = JS_FrameOwnBytecodeAllocateCodeContext(ctx, size, cases[i][0]);
            assert(p && ledger.last_request == base + cases[i][1]);
            js_free(ctx, p);
        }
        ledger.last_request = 0;
        p = JS_FrameOwnBytecodeAllocateContext(ctx, size);
        assert(p && ledger.last_request == base + 6 + (size < 2048 ? size : 2048));
        js_free(ctx, p);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(ledger.live == 0 && ledger.count == 0);
}
#endif

#ifdef QJS_TEST_WRAP_MINGW_ARENA
/* 64-bit Windows GNU builds use a 40-byte page header and 42 blocks in the 96-byte class. */
enum { blocks_per_96_page = 42, page_96_bytes = 40 + 42 * 96 };
static void *tracked_pages[32];
static unsigned pages_allocated, live_pages;
static int tracking_pages;
void *__real_malloc(size_t size);
void __real_free(void *ptr);

void *__wrap_malloc(size_t size)
{
    void *p = __real_malloc(size);
    if (tracking_pages && p && size == page_96_bytes) {
        assert(live_pages < sizeof(tracked_pages) / sizeof(tracked_pages[0]));
        tracked_pages[live_pages++] = p;
        pages_allocated++;
    }
    return p;
}

void __wrap_free(void *ptr)
{
    if (tracking_pages) {
        for (unsigned i = 0; i < live_pages; i++) {
            if (tracked_pages[i] == ptr) {
                tracked_pages[i] = tracked_pages[--live_pages];
                break;
            }
        }
    }
    __real_free(ptr);
}

static void test_default_allocator_arena(void)
{
    /* 1. Verify default 64-bit Windows builds route JSArena through the 256 KiB slab pool
     * (bypassing malloc(page_96_bytes) completely) and release cleanly on JS_FreeRuntime. */
    tracking_pages = 1;
    {
        unsigned slab_before = pages_allocated;
        JSRuntime *srt = JS_NewRuntime();
        assert(srt);
        void *slab_burst[4 * blocks_per_96_page];
        for (unsigned i = 0; i < 4 * blocks_per_96_page; i++) {
            slab_burst[i] = js_malloc_rt(srt, 88);
            assert(slab_burst[i]);
        }
        for (unsigned i = 0; i < 4 * blocks_per_96_page; i++)
            js_free_rt(srt, slab_burst[i]);
        JS_RunGC(srt);
        JS_FreeRuntime(srt);
        assert(pages_allocated == slab_before && live_pages == 0);
    }

    /* 2. With QJS_DISABLE_ARENA_MMAP=1, verify the malloc-backed JSArena page lifecycle. */
    assert(_putenv_s("QJS_DISABLE_ARENA_MMAP", "1") == 0);
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    /* Pin any partially occupied startup page and one freshly allocated full page. */
    void *pins[2 * blocks_per_96_page];
    unsigned used = 0;
    unsigned start = pages_allocated;
    do {
        assert(used < blocks_per_96_page + 1);
        pins[used] = js_malloc_rt(rt, 88);
        assert(pins[used++]);
    } while (pages_allocated == start);
    for (unsigned i = 1; i < blocks_per_96_page; i++) {
        pins[used] = js_malloc_rt(rt, 88);
        assert(pins[used++]);
    }
    unsigned full = live_pages;
    for (unsigned mode = 0; mode < 2; mode++) {
        void *burst[4 * blocks_per_96_page];
        for (unsigned i = 0; i < 4 * blocks_per_96_page; i++) {
            burst[i] = js_malloc_rt(rt, 88);
            assert(burst[i]);
        }
        assert(live_pages == full + 4);
        for (unsigned i = 0; i < 4 * blocks_per_96_page; i++) {
            void *p = burst[i];
            if (mode) {
                p = js_realloc_rt(rt, p, 1024);
                assert(p);
            }
            js_free_rt(rt, p);
        }
#ifdef QJS_BASELINE_JIT
        /* Baseline JIT retains up to 32 empty JSArena pages per size class (tail-LRU). */
        assert(live_pages == full + 4);
#else
        assert(live_pages == full + 1);
#endif
        unsigned before = pages_allocated;
        for (unsigned i = 0; i < 256; i++) {
            void *p = js_malloc_rt(rt, 88);
            assert(p);
            js_free_rt(rt, p);
        }
#ifdef QJS_BASELINE_JIT
        assert(pages_allocated == before && live_pages == full + 4);
#else
        assert(pages_allocated == before && live_pages == full + 1);
#endif
    }
    while (used)
        js_free_rt(rt, pins[--used]);
    JS_FreeRuntime(rt);
    assert(live_pages == 0);
    assert(_putenv_s("QJS_DISABLE_ARENA_MMAP", "") == 0);
    tracking_pages = 0;
    puts("  default_allocator_arena ok (96 B, slab + malloc free + realloc)");
}
#endif

#if (!defined(QJS_TEST_ASAN_ACTIVE) || defined(QJS_ASAN_POISON_ARENA)) &&                          \
    !defined(FORCE_GC_AT_MALLOC)
/* Custom allocators via JS_NewRuntime2 must immediately release empty arena
 * pages across both js_free_rt and js_realloc_rt so tight host backing quotas
 * never fail after churn and GC. */
static void test_custom_allocator_arena_quota(size_t width)
{
    const size_t arena_hdr = 4u * sizeof(void *) + 8u;
    const size_t request = width - 8u;
    const size_t blocks_per_page = (4096u - arena_hdr) / width;
    QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
    JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
    assert(rt);

    void *pins[1024];
    size_t used = 0;
    size_t calls = l.calls;
    do {
        assert(used < 978u);
        pins[used] = js_malloc_rt(rt, request);
        assert(pins[used]);
        used++;
    } while (calls == l.calls);

    const size_t page = l.last_request;
    assert(page == arena_hdr + blocks_per_page * width);
    for (size_t i = 1; i < blocks_per_page; i++) {
        pins[used] = js_malloc_rt(rt, request);
        assert(pins[used]);
        used++;
    }
    assert(l.calls == calls + 1u);

    const size_t full = l.live;
    const size_t cap = full + page - 8u;
    l.limit = cap;
    void *control = js_malloc_rt(rt, 1024u);
    assert(control != NULL);
    js_free_rt(rt, control);
    assert(l.live == full);
    l.limit = SIZE_MAX;

    JSMemoryUsage before, after;
    JS_ComputeMemoryUsage(rt, &before);

    /* Mode 0: direct js_free_rt; Mode 1: js_realloc_rt promoting block out of arena. */
    for (int mode = 0; mode < 2; mode++) {
        calls = l.calls;
        for (int i = 0; i < 256; i++) {
            void *p = js_malloc_rt(rt, request);
            assert(p != NULL);
            if (mode) {
                memset(p, 0x66, 80u);
                p = js_realloc_rt(rt, p, 1024u);
                assert(p && ((unsigned char *)p)[79] == 0x66);
            }
            js_free_rt(rt, p);
        }
        size_t page_calls = l.calls - calls - (mode ? 256u : 0u);
        assert(page_calls == 256u);
        assert(l.live == full);
    }

    /* Four-page burst freed in interleaved order must return all four pages. */
    void *burst[46 * 4];
    assert(blocks_per_page <= 46u);
    for (size_t i = 0; i < blocks_per_page * 4u; i++) {
        burst[i] = js_malloc_rt(rt, request);
        assert(burst[i] != NULL);
    }
    assert(l.live == full + 4u * page);
    for (size_t i = 0; i < blocks_per_page; i++) {
        for (size_t j = 0; j < 4u; j++)
            js_free_rt(rt, burst[j * blocks_per_page + i]);
    }
    assert(l.live == full);

    JS_ComputeMemoryUsage(rt, &after);
    assert(before.malloc_size == after.malloc_size && before.malloc_count == after.malloc_count);

    JS_SetMemoryLimit(rt, (size_t)after.malloc_size + 32u);
    assert(js_malloc_rt(rt, request) == NULL);
    JS_SetMemoryLimit(rt, 0);

    JS_RunGC(rt);
    assert(l.live == full);

    l.limit = cap;
    void *large = js_malloc_rt(rt, 1024u);
    assert(large != NULL);
    js_free_rt(rt, large);
    l.limit = SIZE_MAX;

    while (used > 0)
        js_free_rt(rt, pins[--used]);
    JS_FreeRuntime(rt);
    assert(l.count == 0 && l.live == 0);
    printf("  custom_allocator_arena_quota(width=%zu) ok (page=%zu, cap=%zu)\n", width, page, cap);
}
#endif

static char *build_outer_with_leaf(size_t padding, const char *leaf_text, int invoke)
{
    const char *prefix = "(function auditOuter(){/*";
    const char *middle = "*/return ";
    const char *suffix = invoke ? "})()" : "})";
    size_t size =
        strlen(prefix) + padding + strlen(middle) + strlen(leaf_text) + strlen(suffix) + 1u;
    char *s = (char *)malloc(size);
    assert(s != NULL);
    strcpy(s, prefix);
    memset(s + strlen(prefix), 'a', padding);
    strcpy(s + strlen(prefix) + padding, middle);
    strcat(s, leaf_text);
    strcat(s, suffix);
    return s;
}

static void check_fn_source_and_call(JSContext *ctx, JSValue fn, const char *expected_src,
                                     int32_t expected_ret)
{
    assert(JS_IsFunction(ctx, fn));
    size_t len = 0;
    const char *text = JS_ToCStringLen(ctx, &len, fn);
    assert(text != NULL && len == strlen(expected_src) && memcmp(text, expected_src, len) == 0);
    JS_FreeCString(ctx, text);
    JSValue res = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
    int32_t v = 0;
    assert(!JS_IsException(res) && JS_ToInt32(ctx, &v, res) == 0 && v == expected_ret);
    JS_FreeValue(ctx, res);
}

/* Audit P1-01 (tiny escaping leaf <= 64 B + wire roundtrip): 1 MiB outer comment
 * must not stay pinned after outer is dropped and GC runs. */
static void test_escaping_small_leaf_and_wire(void)
{
    static const char leaf_text[] = "function auditLeaf(){return 42}";
    int64_t retained_64 = 0;
    int64_t retained_1m = 0;
    int64_t retained_wire = 0;

    for (int pass = 0; pass < 3; pass++) {
        size_t padding = (pass == 0) ? 64u : (1024u * 1024u);
        int wire = (pass == 2);
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        char *s = build_outer_with_leaf(padding, leaf_text, 1);
        JSValue v = JS_Eval(ctx, s, strlen(s), "small_leaf.js",
                            JS_EVAL_TYPE_GLOBAL | (wire ? JS_EVAL_FLAG_COMPILE_ONLY : 0));
        assert(!JS_IsException(v));
        memset(s, 0, strlen(s));
        free(s);

        if (wire) {
            size_t blen = 0;
            uint8_t *buf = JS_WriteObject(ctx, &blen, v, JS_WRITE_OBJ_BYTECODE);
            assert(buf && blen > 0);
            JS_FreeValue(ctx, v);
            JS_RunGC(rt);
            v = JS_ReadObject(ctx, buf, blen, JS_READ_OBJ_BYTECODE);
            assert(!JS_IsException(v));
            js_free(ctx, buf);
            v = JS_EvalFunction(ctx, v);
            assert(!JS_IsException(v));
        }

        JS_RunGC(rt);
        check_fn_source_and_call(ctx, v, leaf_text, 42);

        JSMemoryUsage held, gone;
        JS_ComputeMemoryUsage(rt, &held);
        JS_FreeValue(ctx, v);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &gone);
        assert(gone.js_func_size == 0 && gone.js_func_count == 0);

        int64_t delta = held.malloc_size - gone.malloc_size;
        assert(delta > 0 && delta < 4096);
        if (pass == 0)
            retained_64 = delta;
        else if (pass == 1)
            retained_1m = delta;
        else
            retained_wire = delta;

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    assert(retained_1m == retained_64);
    assert(retained_wire == retained_64);
    printf("  escaping_small_leaf_and_wire ok (64B=%lld, 1MiB=%lld, wire=%lld)\n",
           (long long)retained_64, (long long)retained_1m, (long long)retained_wire);
}

/* Audit P1-01 (medium escaping closure > 64 B): initially attaches to parent
 * shared source, then detaches on JS_RunGC via js_shared_source_shrink_bloated.
 * Also verifies OOM safety when shrink runs under a tight memory limit. */
static void test_escaping_medium_closure_gc_shrink_and_oom(void)
{
    static const char med_leaf[] =
        "function mediumLeaf(){/*padding_to_exceed_64_byte_compile_guard_so_it_attaches*/return 77}";

    /* Normal GC shrink reclaims 64 KiB backing block. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        char *s = build_outer_with_leaf(65536u, med_leaf, 1);
        JSValue fn = JS_Eval(ctx, s, strlen(s), "med_leaf.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(fn));
        memset(s, 0, strlen(s));
        free(s);

        JSMemoryUsage pre, post, gone;
        JS_ComputeMemoryUsage(rt, &pre);
        assert(pre.js_func_size >= 65536);

        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &post);
        assert(pre.malloc_size - post.malloc_size >= 60000);
        assert(post.js_func_size < 1024);

        check_fn_source_and_call(ctx, fn, med_leaf, 77);
        JS_FreeValue(ctx, fn);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &gone);
        assert(gone.js_func_count == 0 && gone.js_func_size == 0);

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Tight memory limit during GC shrink must gracefully skip detach without leaking. */
    {
        QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
        JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        char *s = build_outer_with_leaf(32768u, med_leaf, 1);
        JSValue fn = JS_Eval(ctx, s, strlen(s), "med_oom.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(fn));
        free(s);

        JSMemoryUsage u;
        JS_ComputeMemoryUsage(rt, &u);
        JS_SetMemoryLimit(rt, (size_t)u.malloc_size + 16u);
        JS_RunGC(rt);
        JS_SetMemoryLimit(rt, 0);

        check_fn_source_and_call(ctx, fn, med_leaf, 77);
        JS_FreeValue(ctx, fn);
        JS_RunGC(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(l.count == 0 && l.live == 0);
    }

    /* Non-bloated slice (> 50% of backing block) stays shared across GC and frees cleanly. */
    {
        QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
        JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        char *inner_pad = (char *)malloc(12289u);
        assert(inner_pad != NULL);
        memset(inner_pad, 'z', 12288u);
        inner_pad[12288] = '\0';
        char *big_leaf = (char *)malloc(12400u);
        assert(big_leaf != NULL);
        snprintf(big_leaf, 12400u, "function bigLeaf(){/*%s*/return 99}", inner_pad);
        free(inner_pad);

        char *s = build_outer_with_leaf(1024u, big_leaf, 1);
        JSValue fn = JS_Eval(ctx, s, strlen(s), "big_leaf.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(fn));
        free(s);

        JS_RunGC(rt);
        check_fn_source_and_call(ctx, fn, big_leaf, 99);
        free(big_leaf);

        JS_FreeValue(ctx, fn);
        JS_RunGC(rt);
        JSMemoryUsage gone;
        JS_ComputeMemoryUsage(rt, &gone);
        assert(gone.js_func_count == 0 && gone.js_func_size == 0);

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(l.count == 0 && l.live == 0);
    }
    printf("  escaping_medium_closure_gc_shrink_and_oom ok\n");
}

/* Audit P1-01a: multi-slice shared-source shrink must be atomic per block.
 * Under tight engine JS_SetMemoryLimit or custom host allocator quotas where
 * only 1 or 2 of 3 slice copies could fit, JS_RunGC must roll back all staged
 * copies so subsequent host allocations (1,200 B js_malloc_rt and ArrayBuffer)
 * still succeed; once quota is lifted, GC detaches all 3 slices cleanly. */
static void test_multi_slice_quota_atomic_rollback(void)
{
    char padding[16385];
    char body[1001];
    char script[24000];
    char expected[3][1100];
    const uint8_t payload[1200] = {0};

    memset(padding, 'p', sizeof(padding) - 1u);
    padding[sizeof(padding) - 1u] = '\0';
    memset(body, 'c', sizeof(body) - 1u);
    body[sizeof(body) - 1u] = '\0';
    snprintf(expected[0], sizeof(expected[0]), "function a(){/*%s*/return 1}", body);
    snprintf(expected[1], sizeof(expected[1]), "function b(){/*%s*/return 2}", body);
    snprintf(expected[2], sizeof(expected[2]), "function c(){/*%s*/return 3}", body);
    int slen = snprintf(script, sizeof(script), "(function parent(){/*%s*/return [%s,%s,%s]})",
                        padding, expected[0], expected[1], expected[2]);
    assert(slen > 0 && (size_t)slen < sizeof(script));

    /* Case 1 & 2: JS_SetMemoryLimit allowing only 1 copy (+1500 B) or 2 copies (+2300 B). */
    const size_t headrooms[2] = {1500u, 2300u};
    for (int hi = 0; hi < 2; hi++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        JSValue parent = JS_Eval(ctx, script, (size_t)slen, "listeners.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsFunction(ctx, parent));
        JSValue children = JS_Call(ctx, parent, JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(children));
        JS_RunGC(rt);
        JS_FreeValue(ctx, parent);

        JSMemoryUsage before, after, recovered;
        JS_ComputeMemoryUsage(rt, &before);
        JS_SetMemoryLimit(rt, (size_t)before.malloc_size + headrooms[hi]);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        assert(after.malloc_size == before.malloc_size);

        void *req = js_malloc_rt(rt, 1200u);
        assert(req != NULL);
        js_free_rt(rt, req);
        assert(!JS_HasException(ctx));

        JSValue ab = JS_NewArrayBufferCopy(ctx, payload, sizeof(payload));
        assert(!JS_IsException(ab));
        JS_FreeValue(ctx, ab);

        JS_SetMemoryLimit(rt, 0);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &recovered);
        assert(recovered.malloc_size + 12000 < before.malloc_size);

        for (uint32_t i = 0; i < 3u; i++) {
            JSValue child = JS_GetPropertyUint32(ctx, children, i);
            check_fn_source_and_call(ctx, child, expected[i], (int32_t)(i + 1u));
            JS_FreeValue(ctx, child);
        }
        JS_FreeValue(ctx, children);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Case 3: Custom host allocator hard quota (malloc_limit == 0) exercising actual
     * staging + rollback when copies[0] & copies[1] succeed and copies[2] fails. */
    for (int hi = 0; hi < 2; hi++) {
        QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
        JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        JSValue parent =
            JS_Eval(ctx, script, (size_t)slen, "listeners_host.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsFunction(ctx, parent));
        JSValue children = JS_Call(ctx, parent, JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(children));
        JS_RunGC(rt);
        JS_FreeValue(ctx, parent);

        JSMemoryUsage before, after, recovered;
        JS_ComputeMemoryUsage(rt, &before);
        size_t live_before = l.live;
        l.limit = live_before + headrooms[hi];
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        assert(after.malloc_size == before.malloc_size);
        assert(l.live == live_before);

        void *req = js_malloc_rt(rt, 1200u);
        assert(req != NULL);
        js_free_rt(rt, req);
        assert(!JS_HasException(ctx));

        JSValue ab = JS_NewArrayBufferCopy(ctx, payload, sizeof(payload));
        assert(!JS_IsException(ab));
        JS_FreeValue(ctx, ab);

        l.limit = SIZE_MAX;
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &recovered);
        assert(recovered.malloc_size + 12000 < before.malloc_size);

        for (uint32_t i = 0; i < 3u; i++) {
            JSValue child = JS_GetPropertyUint32(ctx, children, i);
            check_fn_source_and_call(ctx, child, expected[i], (int32_t)(i + 1u));
            JS_FreeValue(ctx, child);
        }
        JS_FreeValue(ctx, children);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(l.count == 0 && l.live == 0);
    }

    printf("  multi_slice_quota_atomic_rollback ok\n");
}

/* Verify single-pass batch shrink across many simultaneous multi-slice blocks
 * (including arity 1 vs 2, stack/heap copy staging boundaries 32 & 33, and
 * optional bucketing skip when flat_bcs cannot fit under a tight host quota). */
static void test_multi_block_batch_and_boundary_quota(void)
{
    /* A. Batch shrink: 512x2, 1024x2, and 1024x1 groups released together. */
    const unsigned cases[3][2] = {{512u, 2u}, {1024u, 2u}, {1024u, 1u}};
    for (int ci = 0; ci < 3; ci++) {
        unsigned groups = cases[ci][0];
        unsigned arity = cases[ci][1];
        QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
        JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        size_t cap = 4096u + (size_t)arity * 512u;
        char *src = (char *)calloc(1u, cap);
        assert(src != NULL);
        size_t used = (size_t)snprintf(src, cap, "(function group(){/*");
        size_t padding = 2048u + (size_t)arity * 220u;
        memset(src + used, 'p', padding);
        used += padding;
        used += (size_t)snprintf(src + used, cap - used, "*/return [");
        for (unsigned j = 0; j < arity; j++) {
            used +=
                (size_t)snprintf(src + used, cap - used, "%sfunction cb%u(){/*%080u*/return %u}",
                                 j ? "," : "", j, j, j);
        }
        used += (size_t)snprintf(src + used, cap - used, "]})");
        assert(used < cap);

        JSValue *parents = (JSValue *)calloc(groups, sizeof(JSValue));
        JSValue *roots = (JSValue *)calloc(groups, sizeof(JSValue));
        assert(parents && roots);
        for (unsigned i = 0; i < groups; i++) {
            parents[i] = JS_Eval(ctx, src, used, "batch.js", JS_EVAL_TYPE_GLOBAL);
            assert(JS_IsFunction(ctx, parents[i]));
            roots[i] = JS_Call(ctx, parents[i], JS_UNDEFINED, 0, NULL);
            assert(!JS_IsException(roots[i]));
        }
        free(src);

        JS_RunGC(rt);
        for (unsigned i = 0; i < groups; i++)
            JS_FreeValue(ctx, parents[i]);
        free(parents);

        JSMemoryUsage before, after;
        JS_ComputeMemoryUsage(rt, &before);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        assert(before.js_func_count == (int64_t)(arity * groups));
        assert(after.js_func_count == before.js_func_count);
        assert(before.js_func_size - after.js_func_size > (int64_t)groups * 1000);

        for (unsigned j = 0; j < arity; j++) {
            JSValue f = JS_GetPropertyUint32(ctx, roots[groups - 1u], j);
            JSValue r = JS_Call(ctx, f, JS_UNDEFINED, 0, NULL);
            int32_t v = 0;
            assert(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == (int32_t)j);
            JS_FreeValue(ctx, r);
            JS_FreeValue(ctx, f);
        }
        for (unsigned i = 0; i < groups; i++)
            JS_FreeValue(ctx, roots[i]);
        free(roots);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(l.count == 0 && l.live == 0);
    }

    /* B. Stack/heap staging boundaries (32 and 33 slices) + tight quota flat_bcs OOM skip. */
    const unsigned arities[2] = {32u, 33u};
    const uint8_t payload[1200] = {0};
    for (int ai = 0; ai < 2; ai++) {
        unsigned arity = arities[ai];
        QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
        JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        size_t cap = 80u * 1024u;
        char *src = (char *)calloc(1u, cap);
        assert(src != NULL);
        size_t used = (size_t)snprintf(src, cap, "(function bigGroup(){/*");
        memset(src + used, 'q', 65536u);
        used += 65536u;
        used += (size_t)snprintf(src + used, cap - used, "*/return [");
        for (unsigned j = 0; j < arity; j++) {
            used +=
                (size_t)snprintf(src + used, cap - used, "%sfunction cb%u(){/*%0120u*/return %u}",
                                 j ? "," : "", j, j, j);
        }
        used += (size_t)snprintf(src + used, cap - used, "]})");
        assert(used < cap);

        JSValue parent = JS_Eval(ctx, src, used, "arity_quota.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsFunction(ctx, parent));
        JSValue children = JS_Call(ctx, parent, JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(children));
        free(src);
        JS_RunGC(rt);
        JS_FreeValue(ctx, parent);

        JSMemoryUsage before, after, recovered;
        JS_ComputeMemoryUsage(rt, &before);
        size_t live_before = l.live;
        /* Leave 1,800 B: enough for a few copies + 1,200 B ArrayBuffer, not all 32/33 copies. */
        l.limit = live_before + 1800u;
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        assert(after.malloc_size == before.malloc_size && l.live == live_before);

        JSValue ab = JS_NewArrayBufferCopy(ctx, payload, sizeof(payload));
        assert(!JS_IsException(ab));
        JS_FreeValue(ctx, ab);

        l.limit = SIZE_MAX;
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &recovered);
        assert(recovered.js_func_size + 50000 < before.js_func_size);

        JSValue last = JS_GetPropertyUint32(ctx, children, arity - 1u);
        JSValue r = JS_Call(ctx, last, JS_UNDEFINED, 0, NULL);
        int32_t v = 0;
        assert(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == (int32_t)(arity - 1u));
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, last);
        JS_FreeValue(ctx, children);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(l.count == 0 && l.live == 0);
    }

    /* C. >64 total multi-refs where flat_bcs allocation itself fails under tight host quota. */
    {
        /* Keep flat_bcs = 2 * groups * sizeof(void*) == 640 B (> arena max) on both 32/64-bit. */
        const unsigned groups = (sizeof(void *) >= 8u) ? 40u : 80u;
        QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
        JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        char *src = (char *)calloc(1u, 8192u);
        assert(src != NULL);
        size_t used = (size_t)snprintf(src, 8192u, "(function g(){/*");
        memset(src + used, 'r', 4096u);
        used += 4096u;
        used += (size_t)snprintf(
            src + used, 8192u - used,
            "*/return [function a(){/*%090u*/return 1},function b(){/*%090u*/return 2}]})", 1u, 2u);
        JSValue parents[80], roots[80];
        for (unsigned i = 0; i < groups; i++) {
            parents[i] = JS_Eval(ctx, src, used, "flat_oom.js", JS_EVAL_TYPE_GLOBAL);
            assert(JS_IsFunction(ctx, parents[i]));
            roots[i] = JS_Call(ctx, parents[i], JS_UNDEFINED, 0, NULL);
            assert(!JS_IsException(roots[i]));
        }
        free(src);
        JS_RunGC(rt);
        for (unsigned i = 0; i < groups; i++)
            JS_FreeValue(ctx, parents[i]);

        JSMemoryUsage before, after;
        JS_ComputeMemoryUsage(rt, &before);
        size_t live_before = l.live;
        /* Only 128 B headroom: flat_bcs (80 * 8 = 640 B) must fail cleanly without leaking. */
        l.limit = live_before + 128u;
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        assert(after.malloc_size == before.malloc_size && l.live == live_before);

        l.limit = SIZE_MAX;
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        assert(before.js_func_size - after.js_func_size > (int64_t)groups * 2000);
        for (unsigned i = 0; i < groups; i++)
            JS_FreeValue(ctx, roots[i]);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(l.count == 0 && l.live == 0);
    }

    printf("  multi_block_batch_and_boundary_quota ok\n");
}

/* Verify syntax/compile errors and nested eval inside active compilation leave
 * zero leaked QJSSharedSource blocks. */
static void test_compile_error_and_nested_eval_cleanup(void)
{
    QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
    JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
    JSContext *ctx = JS_NewContext(rt);
    assert(rt && ctx);

    /* Large outer function with valid child1 and syntax error in child2. */
    char pad[1025];
    memset(pad, 'p', 1024u);
    pad[1024] = '\0';
    char bad_src[2048];
    snprintf(
        bad_src, sizeof(bad_src),
        "(function outerErr(){/*%s*/ function c1(){/*valid_child_body_over_64_bytes_xyz*/return 1;} "
        "function c2(){ return @@@; } return c1;})",
        pad);
    JSValue err = JS_Eval(ctx, bad_src, strlen(bad_src), "err.js", JS_EVAL_TYPE_GLOBAL);
    assert(JS_IsException(err));
    JSValue exc = JS_GetException(ctx);
    JS_FreeValue(ctx, exc);

    /* Nested eval invoked during execution of outer script returning shared closures. */
    char nested_src[4096];
    int nlen = snprintf(
        nested_src, sizeof(nested_src),
        "(function outerNest(){/*%s*/ "
        "var inner = eval('(function eOuter(){/*%s*/return function eLeaf(){return 13}})()'); "
        "function sibling(){/*sibling_body_exceeding_64_bytes_for_shared_source*/return inner() + "
        "29;} "
        "return sibling;})()",
        pad, pad);
    assert(nlen > 0 && (size_t)nlen < sizeof(nested_src));
    JSValue fn = JS_Eval(ctx, nested_src, strlen(nested_src), "nested.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(fn));
    JS_RunGC(rt);
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
    int32_t iv = 0;
    assert(!JS_IsException(r) && JS_ToInt32(ctx, &iv, r) == 0 && iv == 42);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, fn);
    JS_RunGC(rt);

    JSMemoryUsage u;
    JS_ComputeMemoryUsage(rt, &u);
    assert(u.js_func_count == 0 && u.js_func_size == 0);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(l.count == 0 && l.live == 0);
    printf("  compile_error_and_nested_eval_cleanup ok\n");
}

/* Audit P1-02: AVL index correctness across forward, reverse, and random release
 * of 2,000 independent shared-source parents (4,000 functions total). */
static void test_shared_source_avl_release_orders(void)
{
    static const char *orders[3] = {"forward", "reverse", "random"};
    const size_t n = 2000u;
    char *src = build_outer_with_leaf(600u, "function leaf(){return 7}", 0);
    size_t slen = strlen(src);

    for (int oi = 0; oi < 3; oi++) {
        QuotaLedger l = {0, 0, 0, 0, SIZE_MAX};
        JSRuntime *rt = JS_NewRuntime2(&g_ql_hooks, &l);
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);

        JSValue *vals = (JSValue *)calloc(n, sizeof(JSValue));
        size_t *idx = (size_t *)malloc(n * sizeof(size_t));
        assert(vals && idx);

        for (size_t i = 0; i < n; i++) {
            vals[i] = JS_Eval(ctx, src, slen, "avl.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(vals[i]));
            idx[i] = i;
        }

        JSMemoryUsage u;
        JS_ComputeMemoryUsage(rt, &u);
        assert(u.js_func_count == (int64_t)(n * 2u));

        if (oi == 1) {
            for (size_t i = 0; i < n / 2u; i++) {
                size_t t = idx[i];
                idx[i] = idx[n - 1u - i];
                idx[n - 1u - i] = t;
            }
        } else if (oi == 2) {
            uint32_t seed = 0x12345678u;
            for (size_t i = n - 1u; i > 0; i--) {
                seed = seed * 1664525u + 1013904223u;
                size_t j = (size_t)(seed % (uint32_t)(i + 1u));
                size_t t = idx[i];
                idx[i] = idx[j];
                idx[j] = t;
            }
        }

        for (size_t i = 0; i < n; i++)
            JS_FreeValue(ctx, vals[idx[i]]);
        JS_RunGC(rt);

        JSMemoryUsage u2;
        JS_ComputeMemoryUsage(rt, &u2);
        assert(u2.js_func_count == 0 && u2.js_func_size == 0);

        free(idx);
        free(vals);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(l.count == 0 && l.live == 0);
        printf("  shared_source_avl(%s, n=%zu) ok\n", orders[oi], n);
    }
    free(src);
}

#if defined(__GLIBC__) && defined(QJS_TEST_WRAP_MALLOC_TRIM)
/* Audit note (glibc malloc_trim(0) 64 KiB boundary): trivial 65,536 B inputs with
 * tiny heap delta must not trigger malloc_trim(0), while real large compilations
 * whose heap delta reaches >= 64 KiB still trim transient glibc arenas. */
static void test_glibc_malloc_trim_gate(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    assert(rt && ctx);

    /* 1. Trivial 65,536 B whitespace input: 0 trims across 50 rounds. */
    size_t tlen = 65536u;
    char *trivial = (char *)malloc(tlen + 1u);
    assert(trivial != NULL);
    memset(trivial, ' ', tlen);
    trivial[0] = '1';
    trivial[1] = ';';
    trivial[tlen] = '\0';

    g_trim_calls = 0;
    for (int i = 0; i < 50; i++) {
        JSValue v = JS_Eval(ctx, trivial, tlen, "trivial64k.js",
                            JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(v));
        JS_FreeValue(ctx, v);
    }
    assert(g_trim_calls == 0);
    free(trivial);

    /* 2. Real >= 100 KiB script with many functions (heap delta >= 64 KiB): trims >= 1. */
    size_t cap = 200u * 1024u;
    char *real_js = (char *)malloc(cap);
    assert(real_js != NULL);
    size_t pos = 0;
    for (int i = 0; i < 2000 && pos + 80u < cap; i++) {
        pos += (size_t)snprintf(real_js + pos, cap - pos,
                                "function fn_%d(a,b){var x=a+b+%d;return x*2;}\n", i, i);
    }
    assert(pos >= 65536u);
    g_trim_calls = 0;
    JSValue big =
        JS_Eval(ctx, real_js, pos, "real100k.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(big));
    assert(g_trim_calls >= 1);
    JS_FreeValue(ctx, big);
    int real_trims = g_trim_calls;

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

    /* 3. Custom allocator (JS_NewRuntime2) with QJS_TURBO_OPT_FAST_POOLS_ON enabled
     * must NEVER call glibc malloc_trim(0), even on the same >= 100 KiB compilation. */
    {
        QuotaLedger ledger = {0};
        ledger.limit = 64u * 1024u * 1024u;
        JSRuntime *crt = JS_NewRuntime2(&g_ql_hooks, &ledger);
        assert(crt != NULL);
        QJSTurboOptions fp_on;
        QJS_TurboOptionsInit(&fp_on);
        fp_on.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        assert(JS_SetRuntimeTurboOptions(crt, &fp_on) == 0);
        QJSTurboInfo info = {0};
        assert(QJS_GetTurboInfo(crt, &info) == 0);
        assert(info.fast_value_pools_enabled == 1u);
        JSContext *cctx = JS_NewContext(crt);
        assert(cctx != NULL);
        g_trim_calls = 0;
        JSValue cbig = JS_Eval(cctx, real_js, pos, "real100k_custom.js",
                               JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(cbig));
        assert(g_trim_calls == 0);
        JS_FreeValue(cctx, cbig);
        JS_FreeContext(cctx);
        JS_FreeRuntime(crt);
        assert(ledger.count == 0 && ledger.live == 0);
    }

    free(real_js);
    printf("  glibc_malloc_trim_gate ok (trivial_trims=0, real_trims=%d, custom_fp_trims=0)\n",
           real_trims);
}
#endif

#if defined(__APPLE__) && !defined(QJS_TEST_ASAN_ACTIVE) && !defined(FORCE_GC_AT_MALLOC)
static uint64_t darwin_phys_footprint(void)
{
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) == KERN_SUCCESS)
        return (uint64_t)info.phys_footprint;
    return 0;
}

static void test_darwin_slab_pool_reclaim(void)
{
    /* Verify default Darwin builds reclaim JSArena slab pool pages via MADV_FREE_REUSABLE and
     * preserve exact contents across MADV_FREE_REUSE reallocation cycles, plus verify the
     * QJS_DISABLE_ARENA_MMAP=1 fallback path. */
    const char *orig_env = getenv("QJS_DISABLE_ARENA_MMAP");
    char *saved_env = orig_env ? strdup(orig_env) : NULL;
    assert(!orig_env || saved_env != NULL);
    const size_t n_blocks = 8192u;
    void **ptrs = (void **)malloc(n_blocks * sizeof(void *));
    assert(ptrs != NULL);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    /* Pin one block so the first slab stays alive while subsequent slabs/pages reclaim. */
    void *pin = js_malloc_rt(rt, 88);
    assert(pin != NULL);
    memset(pin, 0xA5, 88);

    uint64_t fp_base = darwin_phys_footprint();
    for (size_t i = 0; i < n_blocks; i++) {
        ptrs[i] = js_malloc_rt(rt, 88);
        assert(ptrs[i] != NULL);
        memset(ptrs[i], (int)(i & 0xFFu), 88);
    }
    uint64_t fp_peak = darwin_phys_footprint();
    for (size_t i = 0; i < n_blocks; i++)
        js_free_rt(rt, ptrs[i]);
    JS_RunGC(rt);
    uint64_t fp_after_gc = darwin_phys_footprint();

    /* Reallocate and verify MADV_FREE_REUSE keeps live writes intact. */
    for (size_t i = 0; i < n_blocks / 4u; i++) {
        ptrs[i] = js_malloc_rt(rt, 88);
        assert(ptrs[i] != NULL);
        memset(ptrs[i], (int)((i ^ 0x5Au) & 0xFFu), 88);
    }
    for (size_t i = 0; i < n_blocks / 4u; i++) {
        const uint8_t *b = (const uint8_t *)ptrs[i];
        uint8_t expect = (uint8_t)((i ^ 0x5Au) & 0xFFu);
        assert(b[0] == expect && b[87] == expect);
        js_free_rt(rt, ptrs[i]);
    }
    assert(((const uint8_t *)pin)[0] == 0xA5 && ((const uint8_t *)pin)[87] == 0xA5);
    js_free_rt(rt, pin);
    JS_FreeRuntime(rt);

    /* With QJS_DISABLE_ARENA_MMAP=1, verify the malloc-backed fallback still runs cleanly. */
    assert(setenv("QJS_DISABLE_ARENA_MMAP", "1", 1) == 0);
    JSRuntime *mrt = JS_NewRuntime();
    assert(mrt != NULL);
    for (size_t i = 0; i < 512u; i++) {
        ptrs[i] = js_malloc_rt(mrt, 88);
        assert(ptrs[i] != NULL);
        memset(ptrs[i], 0x3C, 88);
    }
    for (size_t i = 0; i < 512u; i++)
        js_free_rt(mrt, ptrs[i]);
    JS_RunGC(mrt);
    JS_FreeRuntime(mrt);
    if (saved_env)
        assert(setenv("QJS_DISABLE_ARENA_MMAP", saved_env, 1) == 0);
    else
        assert(unsetenv("QJS_DISABLE_ARENA_MMAP") == 0);
    free(ptrs);

    /* Peak grew materially (~768 KiB+); GC+slab purge must return a meaningful fraction. */
    if (!saved_env && fp_peak > fp_base + 512u * 1024u)
        assert(fp_after_gc < fp_peak);
    free(saved_env);
    printf("  darwin_slab_pool_reclaim ok (base=%lluKB peak=%lluKB after_gc=%lluKB)\n",
           (unsigned long long)(fp_base / 1024u), (unsigned long long)(fp_peak / 1024u),
           (unsigned long long)(fp_after_gc / 1024u));
}
#endif

int main(int argc, char **argv)
{
#ifdef QJS_TEST_OWN_BYTECODE_TAIL
    if (argc == 2 && !strcmp(argv[1], "--own-bytecode-tail")) {
        test_own_bytecode_tail();
        puts("OWN_BYTECODE_TAIL_PASS");
        return 0;
    }
#endif
    (void)argv;
    assert(argc == 1);
#ifdef QJS_TEST_WRAP_MINGW_ARENA
    test_default_allocator_arena();
#endif
#if defined(__APPLE__) && !defined(QJS_TEST_ASAN_ACTIVE) && !defined(FORCE_GC_AT_MALLOC)
    test_darwin_slab_pool_reclaim();
#endif
#if (!defined(QJS_TEST_ASAN_ACTIVE) || defined(QJS_ASAN_POISON_ARENA)) &&                          \
    !defined(FORCE_GC_AT_MALLOC)
    test_custom_allocator_arena_quota(88u);
    test_custom_allocator_arena_quota(96u);
#endif
    test_escaping_small_leaf_and_wire();
    test_escaping_medium_closure_gc_shrink_and_oom();
    test_multi_slice_quota_atomic_rollback();
    test_multi_block_batch_and_boundary_quota();
    test_compile_error_and_nested_eval_cleanup();
    test_shared_source_avl_release_orders();
#if defined(__GLIBC__) && defined(QJS_TEST_WRAP_MALLOC_TRIM)
    test_glibc_malloc_trim_gate();
#endif
    printf("COMPILER_MEMORY_PASS\n");
    return 0;
}
