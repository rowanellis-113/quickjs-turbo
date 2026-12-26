/* C-host fault-injection, moving-realloc Debug string-list, and constructor-cache
 * lifetime-identity regression tests (covers audit items P1-02, P1-03, and ABA). */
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
#include <time.h>
#if defined(__linux__)
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef QJS_TEST_CTOR_CACHE_PROBES
extern void qjs_test_ctor_cache_get_stats(uint64_t out[3]);
extern void qjs_test_ctor_cache_reset_stats(void);
extern uint32_t qjs_test_runtime_mega_serial_swap(uint32_t new_val);
extern void qjs_test_shared_source_shrink_reset_visits(void);
extern uint64_t qjs_test_shared_source_shrink_get_visits(void);
extern void qjs_test_shared_source_take_lookups(uint64_t *calls, uint64_t *comparisons);
#if QJS_TEST_HAS_PROPERTY_IC
extern uint64_t qjs_test_rt_get_mega_epoch(JSRuntime *rt);
extern void qjs_test_rt_set_mega_epoch(JSRuntime *rt, uint64_t epoch);
extern uint64_t qjs_test_rt_bump_mega_epoch(JSRuntime *rt);
#endif
#endif

typedef struct BlockHdr {
    size_t size;
    uint64_t magic;
} BlockHdr;

#define HDR_MAGIC 0x514a535445535431ull
#define HDR_BYTES 16u

typedef struct TestAlloc {
    int force_move_realloc;
    int fail_grow_realloc;
    size_t fail_grow_min_size;
    int fail_all_after;
    int alloc_count;
    size_t realloc_calls;
    size_t realloc_moves;
    size_t realloc_inplace;
    size_t realloc_fails;
    size_t live_blocks;
    /* LIFO pool keyed by small exact sizes to force address reuse for ABA tests. */
    int use_lifo;
    void *lifo_slots[16][64];
    size_t lifo_sizes[16];
    int lifo_counts[16];
    size_t lifo_reuses;
} TestAlloc;

static void *ta_raw_alloc(TestAlloc *ta, size_t size)
{
    if (ta->fail_all_after > 0 && ta->alloc_count >= ta->fail_all_after)
        return NULL;
    if (ta->use_lifo) {
        for (int b = 0; b < 16; b++) {
            if (ta->lifo_sizes[b] == size && ta->lifo_counts[b] > 0) {
                void *p = ta->lifo_slots[b][--ta->lifo_counts[b]];
                ta->lifo_reuses++;
                ta->alloc_count++;
                return p;
            }
        }
    }
    BlockHdr *h = (BlockHdr *)malloc(HDR_BYTES + size);
    if (!h)
        return NULL;
    h->size = size;
    h->magic = HDR_MAGIC;
    ta->alloc_count++;
    ta->live_blocks++;
    return (uint8_t *)h + HDR_BYTES;
}

static void ta_raw_free(TestAlloc *ta, void *ptr)
{
    if (!ptr)
        return;
    BlockHdr *h = (BlockHdr *)((uint8_t *)ptr - HDR_BYTES);
    assert(h->magic == HDR_MAGIC);
    if (ta->use_lifo && h->size > 0 && h->size <= 4096) {
        int slot = -1;
        for (int b = 0; b < 16; b++) {
            if (ta->lifo_sizes[b] == h->size) {
                slot = b;
                break;
            }
            if (slot < 0 && ta->lifo_sizes[b] == 0)
                slot = b;
        }
        if (slot >= 0 && ta->lifo_counts[slot] < 64) {
            ta->lifo_sizes[slot] = h->size;
            ta->lifo_slots[slot][ta->lifo_counts[slot]++] = ptr;
            return;
        }
    }
    memset(ptr, 0xdd, h->size);
    h->magic = 0;
    free(h);
    assert(ta->live_blocks > 0);
    ta->live_blocks--;
}

static void ta_drain_lifo(TestAlloc *ta)
{
    for (int b = 0; b < 16; b++) {
        while (ta->lifo_counts[b] > 0) {
            void *ptr = ta->lifo_slots[b][--ta->lifo_counts[b]];
            BlockHdr *h = (BlockHdr *)((uint8_t *)ptr - HDR_BYTES);
            assert(h->magic == HDR_MAGIC);
            h->magic = 0;
            free(h);
            assert(ta->live_blocks > 0);
            ta->live_blocks--;
        }
        ta->lifo_sizes[b] = 0;
    }
}

static void *ta_calloc(void *opaque, size_t count, size_t size)
{
    size_t total = count * size;
    void *p = ta_raw_alloc((TestAlloc *)opaque, total);
    if (p)
        memset(p, 0, total);
    return p;
}

static void *ta_malloc(void *opaque, size_t size)
{
    return ta_raw_alloc((TestAlloc *)opaque, size);
}

static void ta_free(void *opaque, void *ptr)
{
    ta_raw_free((TestAlloc *)opaque, ptr);
}

static void *ta_realloc(void *opaque, void *ptr, size_t size)
{
    TestAlloc *ta = (TestAlloc *)opaque;
    if (!ptr)
        return ta_raw_alloc(ta, size);
    if (size == 0) {
        ta_raw_free(ta, ptr);
        return NULL;
    }
    BlockHdr *h = (BlockHdr *)((uint8_t *)ptr - HDR_BYTES);
    assert(h->magic == HDR_MAGIC);
    size_t old_size = h->size;
    ta->realloc_calls++;
    if (ta->fail_grow_realloc && size > old_size && size >= ta->fail_grow_min_size) {
        ta->realloc_fails++;
        return NULL;
    }
    if (ta->fail_all_after > 0 && ta->alloc_count >= ta->fail_all_after) {
        ta->realloc_fails++;
        return NULL;
    }
    if (size <= old_size && !ta->force_move_realloc) {
        ta->realloc_inplace++;
        return ptr;
    }
    if (!ta->force_move_realloc) {
        BlockHdr *nh = (BlockHdr *)realloc(h, HDR_BYTES + size);
        if (!nh)
            return NULL;
        nh->size = size;
        nh->magic = HDR_MAGIC;
        if (nh == h)
            ta->realloc_inplace++;
        else
            ta->realloc_moves++;
        return (uint8_t *)nh + HDR_BYTES;
    }
    /* Force relocation to a brand-new address and poison the freed old block with 0xDD
     * so any dangling rt->string_list link under ENABLE_DUMPS fails immediately. */
    BlockHdr *nh = (BlockHdr *)malloc(HDR_BYTES + size);
    if (!nh)
        return NULL;
    nh->size = size;
    nh->magic = HDR_MAGIC;
    void *np = (uint8_t *)nh + HDR_BYTES;
    memcpy(np, ptr, old_size < size ? old_size : size);
    memset(ptr, 0xdd, old_size);
    h->magic = 0;
    free(h);
    ta->realloc_moves++;
    ta->alloc_count++;
    return np;
}

static size_t ta_usable_size(const void *ptr)
{
    if (!ptr)
        return 0;
    const BlockHdr *h = (const BlockHdr *)((const uint8_t *)ptr - HDR_BYTES);
    assert(h->magic == HDR_MAGIC);
    /* Report exact allocated size (0 slack), matching Windows CRT _msize(). */
    return h->size;
}

static const JSMallocFunctions TA_FUNCS = {
    ta_calloc, ta_malloc, ta_free, ta_realloc, ta_usable_size,
};

static JSValue eval_ok(JSContext *ctx, const char *code, const char *name)
{
    JSValue v = JS_Eval(ctx, code, strlen(code), name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "FAIL %s: unexpected exception: %s\n", name, s ? s : "<null>");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        exit(1);
    }
    if (JS_HasException(ctx)) {
        fprintf(stderr, "FAIL %s: non-exception return with pending JS_HasException(ctx)!\n", name);
        exit(1);
    }
    return v;
}

/* 1. Moving-realloc string-list integrity (P1-03) across flat, rope, Latin1, and UTF-16 */
static void test_string_grow_moving_and_inplace(int force_move)
{
    TestAlloc ta;
    memset(&ta, 0, sizeof(ta));
    ta.force_move_realloc = force_move;
    JSRuntime *rt = JS_NewRuntime2(&TA_FUNCS, &ta);
    assert(rt);
    QJSTurboInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    int is_windows_x64 = (info.backend == QJS_TURBO_BACKEND_WIN_X86_64);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const char *src =
        "(function(seed, seed16){\n"
        "  var flat = 'x';\n"
        "  for (var i = 0; i < 800; i++) flat += 'a';\n"
        "  if (flat.length !== 801 || flat[0] !== 'x' || flat[800] !== 'a') throw Error('flat8');\n"
        "  var flat16 = '\\u4e2d';\n"
        "  for (var i = 0; i < 350; i++) flat16 += '\\u6587';\n"
        "  if (flat16.length !== 351 || flat16[350] !== '\\u6587') throw Error('flat16');\n"
        "  var rope1 = seed + ('0'.repeat(480) + '1');\n"
        "  for (var i = 0; i < 60; i++) rope1 += 'z';\n"
        "  if (rope1.length !== 10141 || !rope1.endsWith('zzzz')) throw Error('rope_add_loc');\n"
        "  var rope2 = seed + ('0'.repeat(109) + '1');\n"
        "  for (var i = 0; i < 160; i++) rope2 = rope2 + 'q';\n"
        "  if (rope2.length !== 9870 || !rope2.endsWith('qqqq')) throw Error('rope_add');\n"
        "  var rope16 = seed16 + ('\\u6587'.repeat(300) + '\\u6588');\n"
        "  for (var i = 0; i < 80; i++) rope16 += '\\u5b57';\n"
        "  if (rope16.length !== 9381 || rope16[9380] !== '\\u5b57') throw Error('rope16');\n"
        "  return flat.length + flat16.length + rope1.length + rope2.length + rope16.length;\n"
        "})('0123456789abcdef'.repeat(600), '\\u4e2d'.repeat(9000));";

    JSValue v = eval_ok(ctx, src, force_move ? "string_grow_move" : "string_grow_inplace");
    int32_t sum = 0;
    assert(JS_ToInt32(ctx, &sum, v) == 0 && sum == 801 + 351 + 10141 + 9870 + 9381);
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);
    JS_FreeContext(ctx);
    /* In Debug (ENABLE_DUMPS), JS_FreeRuntime walks rt->string_list; any stale link crashes here. */
    JS_FreeRuntime(rt);
    if (force_move) {
        assert(ta.realloc_calls == 0 || ta.realloc_moves > 0);
        if (is_windows_x64)
            assert(ta.realloc_moves >= 3);
    } else {
        (void)is_windows_x64;
    }
    printf("  string_grow_%s ok (realloc=%zu moves=%zu)\n", force_move ? "move" : "inplace",
           ta.realloc_calls, ta.realloc_moves);
}

/* 2. Speculative reserve OOM fault injection + hard OOM propagation (P1-02) */
static void test_string_grow_speculative_oom(void)
{
    TestAlloc ta;
    memset(&ta, 0, sizeof(ta));
    JSRuntime *rt = JS_NewRuntime2(&TA_FUNCS, &ta);
    assert(rt);
    QJSTurboInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    int is_windows_x64 = (info.backend == QJS_TURBO_BACKEND_WIN_X86_64);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    /* Compile functions first before enabling realloc fault injection.
     * Note: QuickJS arena handles blocks <= 512B (including 16B header), so tail len 481
     * (total >= 522B) allocates a large block whose pre-growth goes directly to ta_realloc,
     * while tail len 110 + 20 chars exercises the <= 256B arena pre-growth under JS_SetMemoryLimit. */
    const char *setup = "globalThis.seed9600 = '0123456789abcdef'.repeat(600);\n"
                        "globalThis.runFlat = function() {\n"
                        "  var s = 'x';\n"
                        "  for (var i = 0; i < 800; i++) s += 'a';\n"
                        "  return s;\n"
                        "};\n"
                        "globalThis.runRopeAddLoc = function(seed) {\n"
                        "  var s = seed + ('0'.repeat(480) + '1');\n"
                        "  for (var i = 0; i < 60; i++) s += 'b';\n"
                        "  return s;\n"
                        "};\n"
                        "globalThis.runRopeAdd = function(seed) {\n"
                        "  var s = seed + ('0'.repeat(109) + '1');\n"
                        "  for (var i = 0; i < 120; i++) s = s + 'c';\n"
                        "  return s;\n"
                        "};\n"
                        "globalThis.runRopeAddStep = function(seed) {\n"
                        "  var s = seed + ('0'.repeat(109) + '1');\n"
                        "  s = s + '0123456789012345678c';\n"
                        "  return s;\n"
                        "};\n"
                        "globalThis.runRopeAddLocStep = function(seed) {\n"
                        "  var s = seed + ('0'.repeat(109) + '1');\n"
                        "  s += '0123456789012345678b';\n"
                        "  return s;\n"
                        "};\n";
    JSValue init = eval_ok(ctx, setup, "oom_setup");
    JS_FreeValue(ctx, init);

    JSValue global = JS_GetGlobalObject(ctx);
    JSValue seed = JS_GetPropertyStr(ctx, global, "seed9600");
    JSValue fns[3] = {
        JS_GetPropertyStr(ctx, global, "runFlat"),
        JS_GetPropertyStr(ctx, global, "runRopeAddLoc"),
        JS_GetPropertyStr(ctx, global, "runRopeAdd"),
    };
    JSValue step_fns[2] = {
        JS_GetPropertyStr(ctx, global, "runRopeAddStep"),
        JS_GetPropertyStr(ctx, global, "runRopeAddLocStep"),
    };
    size_t want_len[3] = {801, 10141, 9830};
    char want_end[3] = {'a', 'b', 'c'};

    /* Fail ALL growing large reallocs >= 64B (speculative pre-grow), allowing malloc fallback! */
    ta.fail_grow_realloc = 1;
    ta.fail_grow_min_size = 64;

    size_t fails_each[3] = {0, 0, 0};
    for (int i = 0; i < 3; i++) {
        size_t before = ta.realloc_fails;
        JSValue r = JS_Call(ctx, fns[i], JS_UNDEFINED, i == 0 ? 0 : 1, &seed);
        fails_each[i] = ta.realloc_fails - before;
        assert(!JS_IsException(r));
        assert(!JS_HasException(ctx));
        size_t len = 0;
        const char *cs = JS_ToCStringLen(ctx, &len, r);
        assert(cs && len == want_len[i] && cs[len - 1] == want_end[i]);
        assert(!JS_HasException(ctx));
        JS_FreeCString(ctx, cs);
        JS_FreeValue(ctx, r);
    }
    ta.fail_grow_realloc = 0;
    size_t spec_fails = fails_each[0] + fails_each[1] + fails_each[2];
    const char *bjit_env = getenv("QJS_BASELINE_JIT");
    const char *bthr_env = getenv("QJS_BASELINE_JIT_THRESHOLD");
    int win_tjit_t1 = (bjit_env && bjit_env[0] == '1' && bthr_env && strcmp(bthr_env, "1") == 0);
    if (is_windows_x64 && !win_tjit_t1) {
        assert(fails_each[0] > 0);
        assert(fails_each[1] > 0);
    }

    /* Tight JS_SetMemoryLimit sweep across rope OP_add (<=256B reserve) and OP_add_loc:
     * triggers js_realloc_rt() malloc_limit NULL on speculative reserves while smaller exact
     * fallback concats succeed. Must NEVER leave pending JS_HasException(ctx)! */
    int saw_memlimit_ok = 0;
    int saw_memlimit_oom = 0;
    char step_end[2] = {'c', 'b'};
    for (int k = 0; k < 2; k++) {
        int k_ok = 0, k_oom = 0;
        for (size_t slack = 16; slack <= 2048; slack += 16) {
            JS_RunGC(rt);
            JSMemoryUsage mu;
            JS_ComputeMemoryUsage(rt, &mu);
            JS_SetMemoryLimit(rt, (size_t)mu.malloc_size + slack);
            JSValue r = JS_Call(ctx, step_fns[k], JS_UNDEFINED, 1, &seed);
            if (JS_IsException(r)) {
                assert(JS_HasException(ctx));
                JS_SetMemoryLimit(rt, (size_t)-1);
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
                assert(!JS_HasException(ctx));
                k_oom++;
            } else {
                assert(!JS_HasException(ctx));
                JS_SetMemoryLimit(rt, (size_t)-1);
                size_t len = 0;
                const char *cs = JS_ToCStringLen(ctx, &len, r);
                assert(cs && len == 9730 && cs[len - 1] == step_end[k]);
                JS_FreeCString(ctx, cs);
                JS_FreeValue(ctx, r);
                k_ok++;
            }
        }
        assert(k_ok > 0 && k_oom > 0);
        saw_memlimit_ok += k_ok;
        saw_memlimit_oom += k_oom;
    }
    JS_SetMemoryLimit(rt, (size_t)-1);

    /* Hard OOM: fail ALL allocations immediately -> actual concat MUST throw & propagate! */
    ta.fail_all_after = ta.alloc_count;
    JSValue hr = JS_Call(ctx, fns[0], JS_UNDEFINED, 0, NULL);
    assert(JS_IsException(hr));
    assert(JS_HasException(ctx));
    ta.fail_all_after = 0;
    JSValue exc = JS_GetException(ctx);
    JS_FreeValue(ctx, exc);
    assert(!JS_HasException(ctx));

    /* Post-OOM recovery check */
    JSValue rec = JS_Call(ctx, fns[0], JS_UNDEFINED, 0, NULL);
    assert(!JS_IsException(rec) && !JS_HasException(ctx));
    size_t rlen = 0;
    const char *rcs = JS_ToCStringLen(ctx, &rlen, rec);
    assert(rcs && rlen == 801);
    JS_FreeCString(ctx, rcs);
    JS_FreeValue(ctx, rec);

    for (int i = 0; i < 3; i++)
        JS_FreeValue(ctx, fns[i]);
    JS_FreeValue(ctx, step_fns[0]);
    JS_FreeValue(ctx, step_fns[1]);
    JS_FreeValue(ctx, seed);
    JS_FreeValue(ctx, global);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("  string_grow_speculative_oom ok (flat_fails=%zu rope_loc_fails=%zu total=%zu "
           "memlimit_ok=%d oom=%d)\n",
           fails_each[0], fails_each[1], spec_fails, saw_memlimit_ok, saw_memlimit_oom);
}

static int has_native_ctor_cache(JSRuntime *rt)
{
#if defined(QJS_TEST_VM_INSTRUMENT) && QJS_TEST_VM_INSTRUMENT
    (void)rt;
    return 0;
#else
    QJSTurboInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    return info.backend != QJS_TURBO_BACKEND_C_FALLBACK && info.property_ic_compiled;
#endif
}

static void assert_ctor_learn_and_hit(JSContext *ctx, JSValue fn_one, JSValue fn_many, JSValue ctor,
                                      int32_t expect_x, int native_ctor, uint64_t *out_hits)
{
#ifdef QJS_TEST_CTOR_CACHE_PROBES
    uint64_t st[3] = {0, 0, 0};
    qjs_test_ctor_cache_reset_stats();
#else
    (void)native_ctor;
    (void)out_hits;
#endif
    /* First 1-2 calls admit bytecode (if new) and populate the TLS cache without any stale hit. */
    for (int step = 0; step < 2; step++) {
        JSValue args[2] = {ctor, JS_NewInt32(ctx, step)};
        JSValue rv = JS_Call(ctx, fn_one, JS_UNDEFINED, 2, args);
        assert(!JS_IsException(rv) && !JS_HasException(ctx));
        int32_t got = 0;
        assert(JS_ToInt32(ctx, &got, rv) == 0 && got == expect_x + step);
        JS_FreeValue(ctx, rv);
#ifdef QJS_TEST_CTOR_CACHE_PROBES
        qjs_test_ctor_cache_get_stats(st);
        /* Must NEVER observe a cache hit before the new constructor has been learned. */
        assert(st[0] == 0);
        if (!native_ctor || st[1] > 0)
            break;
#endif
    }
#ifdef QJS_TEST_CTOR_CACHE_PROBES
    if (native_ctor)
        assert(st[1] == 1 && st[0] == 0);
#endif

    /* Subsequent 200 calls must hit the learned TLS cache entry with zero extra misses. */
    JSValue margs[2] = {ctor, JS_NewInt32(ctx, 200)};
    JSValue mv = JS_Call(ctx, fn_many, JS_UNDEFINED, 2, margs);
    assert(!JS_IsException(mv) && !JS_HasException(ctx));
    int32_t msum = 0;
    int32_t want_sum = 200 * expect_x + (199 * 200) / 2;
    assert(JS_ToInt32(ctx, &msum, mv) == 0 && msum == want_sum);
    JS_FreeValue(ctx, mv);
#ifdef QJS_TEST_CTOR_CACHE_PROBES
    qjs_test_ctor_cache_get_stats(st);
    if (native_ctor)
        assert(st[0] >= 199 && st[1] == 1);
    if (out_hits)
        *out_hits += st[0];
#endif
}

/* 3. Constructor cache hit/invalidation & forced-address-reuse ABA test */
static void test_ctor_cache_lifetime_aba(void)
{
    TestAlloc ta;
    memset(&ta, 0, sizeof(ta));
    ta.use_lifo = 1;
    uint64_t total_hits = 0;

    const char *helpers =
        "globalThis.makeOne = function(C, a) { var o = new C(a); return o.x + o.y; };\n"
        "globalThis.makeMany = function(C, n) {\n"
        "  var s = 0;\n"
        "  for (var i = 0; i < n; i++) { var o = new C(i); s += o.x + o.y; }\n"
        "  return s;\n"
        "};\n";

    /* 3A: Cross-runtime LIFO reuse with identical constructor bytecode length */
#if defined(QJS_TEST_CTOR_CACHE_PROBES) && QJS_TEST_HAS_PROPERTY_IC
    uint64_t prev_rt_serial = 0;
#endif
    for (int rt_round = 0; rt_round < 2; rt_round++) {
        JSRuntime *rt = JS_NewRuntime2(&TA_FUNCS, &ta);
        assert(rt);
        int native_ctor = has_native_ctor_cache(rt);
#if defined(QJS_TEST_CTOR_CACHE_PROBES) && QJS_TEST_HAS_PROPERTY_IC
        uint64_t ep = qjs_test_rt_get_mega_epoch(rt);
        uint64_t serial = ep >> 32;
        assert(serial != 0 && (ep & 0xffffffffull) == 1ull);
        if (rt_round > 0)
            assert(serial > prev_rt_serial);
        prev_rt_serial = serial;
#endif
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx);
        JSValue h = eval_ok(ctx, helpers, "aba_helpers");
        JS_FreeValue(ctx, h);
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue fn_one = JS_GetPropertyStr(ctx, g, "makeOne");
        JSValue fn_many = JS_GetPropertyStr(ctx, g, "makeMany");
        JSValue ctor = eval_ok(ctx,
                               rt_round == 0 ? "(function C(a){ this.x = 11; this.y = a; })"
                                             : "(function C(a){ this.x = 22; this.y = a; })",
                               rt_round == 0 ? "aba_rt0" : "aba_rt1");
        assert_ctor_learn_and_hit(ctx, fn_one, fn_many, ctor, rt_round == 0 ? 11 : 22, native_ctor,
                                  &total_hits);
        JS_FreeValue(ctx, ctor);
        JS_FreeValue(ctx, fn_one);
        JS_FreeValue(ctx, fn_many);
        JS_FreeValue(ctx, g);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 3B: Same-runtime destructor invalidation + LIFO reuse + re-learn proof */
    {
        JSRuntime *rt = JS_NewRuntime2(&TA_FUNCS, &ta);
        assert(rt);
        int native_ctor = has_native_ctor_cache(rt);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx);
        JSValue h = eval_ok(ctx, helpers, "aba_same_helpers");
        JS_FreeValue(ctx, h);
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue fn_one = JS_GetPropertyStr(ctx, g, "makeOne");
        JSValue fn_many = JS_GetPropertyStr(ctx, g, "makeMany");

        JSValue c1 = eval_ok(ctx, "(function C(a){ this.x = 11; this.y = a; })", "aba_same_c1");
        assert_ctor_learn_and_hit(ctx, fn_one, fn_many, c1, 11, native_ctor, &total_hits);
#if defined(QJS_TEST_CTOR_CACHE_PROBES) && QJS_TEST_HAS_PROPERTY_IC
        uint64_t ep_before = qjs_test_rt_get_mega_epoch(rt);
#endif
        JS_FreeValue(ctx, c1);
        JS_RunGC(rt);
#if defined(QJS_TEST_CTOR_CACHE_PROBES) && QJS_TEST_HAS_PROPERTY_IC
        uint64_t ep_after = qjs_test_rt_get_mega_epoch(rt);
        assert(ep_after > ep_before);
#endif

        JSValue c2 = eval_ok(ctx, "(function C(a){ this.x = 22; this.y = a; })", "aba_same_c2");
        assert_ctor_learn_and_hit(ctx, fn_one, fn_many, c2, 22, native_ctor, &total_hits);
        JS_FreeValue(ctx, c2);

        /* Also verify empty vs side-effecting constructor reuse */
        const char *side_src =
            "(function(){\n"
            "  var E = eval('(function E(){})');\n"
            "  for (var i = 0; i < 100; i++) { var e = new E(); if (!e) throw Error('e1'); }\n"
            "  return 1;\n"
            "})();";
        JSValue sv1 = eval_ok(ctx, side_src, "aba_empty1");
        JS_FreeValue(ctx, sv1);
        JS_RunGC(rt);
        const char *side_src2 = "(function(){\n"
                                "  var side = 0;\n"
                                "  var E = eval('(function E(){ side++; })');\n"
                                "  for (var i = 0; i < 100; i++) { new E(); }\n"
                                "  return side;\n"
                                "})();";
        JSValue sv2 = eval_ok(ctx, side_src2, "aba_empty2");
        int32_t side = 0;
        assert(JS_ToInt32(ctx, &side, sv2) == 0 && side == 100);
        JS_FreeValue(ctx, sv2);

        JS_FreeValue(ctx, fn_one);
        JS_FreeValue(ctx, fn_many);
        JS_FreeValue(ctx, g);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    ta_drain_lifo(&ta);
    assert(ta.lifo_reuses > 0);
    printf("  ctor_cache_lifetime_aba ok (lifo_reuses=%zu cache_hits=%llu)\n", ta.lifo_reuses,
           (unsigned long long)total_hits);
}

/* 4. P2-01 generation-counter boundary tests: INT32_MAX crossing, low-32 wrap, exhaustion */
static void test_ctor_epoch_boundaries(void)
{
#if defined(QJS_TEST_CTOR_CACHE_PROBES) && QJS_TEST_HAS_PROPERTY_IC
    uint32_t saved_serial = qjs_test_runtime_mega_serial_swap(0x7ffffffeu);
    uint64_t wrap_hits = 0;
    uint64_t exhausted_declines = 0;

    /* 4A: Unsigned crossing across INT32_MAX (0x7fffffff -> 0x80000000) */
    JSRuntime *rt_a = JS_NewRuntime();
    JSRuntime *rt_b = JS_NewRuntime();
    assert(rt_a && rt_b);
    assert(qjs_test_rt_get_mega_epoch(rt_a) == 0x7fffffff00000001ull);
    assert(qjs_test_rt_get_mega_epoch(rt_b) == 0x8000000000000001ull);
    JS_FreeRuntime(rt_a);

    /* 4B: Low-32 wraparound advances upper-32 serial and invalidates live TLS ctor cache */
    int native_ctor = has_native_ctor_cache(rt_b);
    JSContext *ctx_b = JS_NewContext(rt_b);
    assert(ctx_b);
    const char *setup =
        "globalThis.makeOne = function(C, a) { var o = new C(a); return o.x + o.y; };\n"
        "globalThis.makeMany = function(C, n) {\n"
        "  var s = 0;\n"
        "  for (var i = 0; i < n; i++) { var o = new C(i); s += o.x + o.y; }\n"
        "  return s;\n"
        "};\n"
        "globalThis.Ctor = function Ctor(a) { this.x = 33; this.y = a; };\n";
    JSValue init = eval_ok(ctx_b, setup, "boundary_setup");
    JS_FreeValue(ctx_b, init);
    JSValue g = JS_GetGlobalObject(ctx_b);
    JSValue fn_one = JS_GetPropertyStr(ctx_b, g, "makeOne");
    JSValue fn_many = JS_GetPropertyStr(ctx_b, g, "makeMany");
    JSValue ctor = JS_GetPropertyStr(ctx_b, g, "Ctor");

    /* Warm Ctor at epoch 0x8000000000000001 so it is admitted and resident in TLS cache */
    assert_ctor_learn_and_hit(ctx_b, fn_one, fn_many, ctor, 33, native_ctor, &wrap_hits);

    /* Force low-32 to 0xffffffff and bump -> must move to fresh serial 0x80000001|1 */
    qjs_test_rt_set_mega_epoch(rt_b, 0x80000000ffffffffull);
    uint64_t wrapped = qjs_test_rt_bump_mega_epoch(rt_b);
    assert(wrapped == 0x8000000100000001ull);

    /* Next single call on already-admitted Ctor MUST miss (not hit stale 0x80000000|1 entry) */
    uint64_t st[3] = {0, 0, 0};
    qjs_test_ctor_cache_reset_stats();
    JSValue oargs[2] = {ctor, JS_NewInt32(ctx_b, 5)};
    JSValue ov = JS_Call(ctx_b, fn_one, JS_UNDEFINED, 2, oargs);
    assert(!JS_IsException(ov) && !JS_HasException(ctx_b));
    int32_t oval = 0;
    assert(JS_ToInt32(ctx_b, &oval, ov) == 0 && oval == 38);
    JS_FreeValue(ctx_b, ov);
    qjs_test_ctor_cache_get_stats(st);
    assert(st[0] == 0);
    if (native_ctor)
        assert(st[1] == 1);

    /* Following calls re-hit under the new 0x8000000100000001 generation */
    JSValue margs[2] = {ctor, JS_NewInt32(ctx_b, 60)};
    JSValue mv = JS_Call(ctx_b, fn_many, JS_UNDEFINED, 2, margs);
    assert(!JS_IsException(mv) && !JS_HasException(ctx_b));
    int32_t mval = 0;
    assert(JS_ToInt32(ctx_b, &mval, mv) == 0 && mval == 60 * 33 + (59 * 60) / 2);
    JS_FreeValue(ctx_b, mv);
    qjs_test_ctor_cache_get_stats(st);
    if (native_ctor)
        assert(st[0] == 60 && st[1] == 1);
    wrap_hits += st[0];

    /* 4C: Serial exhaustion (UINT32_MAX) -> low-32 wrap disables caching (mega_epoch == 0) */
    (void)qjs_test_runtime_mega_serial_swap(UINT32_MAX);
    qjs_test_rt_set_mega_epoch(rt_b, 0x80000001ffffffffull);
    assert(qjs_test_rt_bump_mega_epoch(rt_b) == 0ull);
    assert(qjs_test_rt_bump_mega_epoch(rt_b) == 0ull);

    qjs_test_ctor_cache_reset_stats();
    JSValue eargs[2] = {ctor, JS_NewInt32(ctx_b, 50)};
    JSValue ev = JS_Call(ctx_b, fn_many, JS_UNDEFINED, 2, eargs);
    assert(!JS_IsException(ev) && !JS_HasException(ctx_b));
    int32_t eval_sum = 0;
    assert(JS_ToInt32(ctx_b, &eval_sum, ev) == 0 && eval_sum == 50 * 33 + (49 * 50) / 2);
    JS_FreeValue(ctx_b, ev);
    qjs_test_ctor_cache_get_stats(st);
    assert(st[0] == 0 && st[1] == 0);
    if (native_ctor)
        assert(st[2] >= 50);
    exhausted_declines += st[2];

    JS_FreeValue(ctx_b, ctor);
    JS_FreeValue(ctx_b, fn_one);
    JS_FreeValue(ctx_b, fn_many);
    JS_FreeValue(ctx_b, g);
    JS_FreeContext(ctx_b);
    JS_FreeRuntime(rt_b);

    /* 4D: Fresh runtime created while serial is exhausted gets mega_epoch == 0 and declines */
    JSRuntime *rt_c = JS_NewRuntime();
    assert(rt_c);
    assert(qjs_test_rt_get_mega_epoch(rt_c) == 0ull);
    JSContext *ctx_c = JS_NewContext(rt_c);
    assert(ctx_c);
    qjs_test_ctor_cache_reset_stats();
    const char *c_src = "(function(){\n"
                        "  function C(a) { this.x = 44; this.y = a; }\n"
                        "  var s = 0;\n"
                        "  for (var i = 0; i < 30; i++) { var o = new C(i); s += o.x + o.y; }\n"
                        "  return s;\n"
                        "})();";
    JSValue cv = eval_ok(ctx_c, c_src, "boundary_exhausted_new_rt");
    int32_t csum = 0;
    assert(JS_ToInt32(ctx_c, &csum, cv) == 0 && csum == 30 * 44 + (29 * 30) / 2);
    JS_FreeValue(ctx_c, cv);
    qjs_test_ctor_cache_get_stats(st);
    assert(st[0] == 0 && st[1] == 0);
    if (native_ctor)
        assert(st[2] >= 29);
    exhausted_declines += st[2];
    JS_FreeContext(ctx_c);
    JS_FreeRuntime(rt_c);

    /* Restore serial counter cleanly */
    (void)qjs_test_runtime_mega_serial_swap(saved_serial);
    printf("  ctor_epoch_boundaries ok (wrap_hits=%llu exhausted_declines=%llu)\n",
           (unsigned long long)wrap_hits, (unsigned long long)exhausted_declines);
#endif
}

/* 5. Ownership balance for numeric-string array indexing (arr[strKey]):
 *    Group 1: element aliases the array itself (arr[k] === arr)
 *    Group 2: element aliases the exact key string object (arr[k] === k)
 *    Group 3: element is an independent object (arr[k] === obj), with both
 *             shared (rc > 1) and freshly created (rc == 1) string keys. */
static JSClassID owned_tok_class = 0;

static void owned_tok_finalizer(JSRuntime *rt, JSValue val)
{
    (void)rt;
    unsigned *cnt = (unsigned *)JS_GetOpaque(val, owned_tok_class);
    if (cnt)
        (*cnt)++;
}

static JSValue make_owned_tok(JSContext *ctx, unsigned *counter)
{
    JSValue obj = JS_NewObjectClass(ctx, owned_tok_class);
    assert(!JS_IsException(obj));
    JS_SetOpaque(obj, counter);
    return obj;
}

static JSValue call_fn_ok(JSContext *ctx, JSValue fn, int argc, JSValue *argv, const char *tag)
{
    JSValue v = JS_Call(ctx, fn, JS_UNDEFINED, argc, argv);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "FAIL %s: unexpected exception: %s\n", tag, s ? s : "<null>");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        exit(1);
    }
    assert(!JS_HasException(ctx));
    return v;
}

static void test_html_dda_typeof(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue callable = JS_GetPropertyStr(ctx, global, "parseInt");
    assert(JS_IsFunction(ctx, callable));
    JS_SetIsHTMLDDA(ctx, callable);
    JS_FreeValue(ctx, callable);
    JS_FreeValue(ctx, global);
    JSValue result =
        eval_ok(ctx,
                "function eq(x){return typeof x === 'function'}"
                "function ne(x){return typeof x != 'function'}"
                "function *gen(x){yield typeof x == 'function';return typeof x !== 'function'}"
                "for(let i=0;i<128;i++){for(const x of [parseInt,parseFloat,{}]){"
                " const callable=x===parseFloat; const g=gen(x);"
                " if(eq(x)!==callable || ne(x)===callable || g.next().value!==callable ||"
                " g.next().value===callable) throw Error('typeof callable'); }}",
                "typeof-callable.js");
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_get_array_el_str_key_ownership(void)
{
    TestAlloc ta;
    memset(&ta, 0, sizeof(ta));
    JSRuntime *rt = JS_NewRuntime2(&TA_FUNCS, &ta);
    assert(rt);
    JS_NewClassID(rt, &owned_tok_class);
    JSClassDef def;
    memset(&def, 0, sizeof(def));
    def.class_name = "OwnedTok";
    def.finalizer = owned_tok_finalizer;
    assert(JS_NewClass(rt, owned_tok_class, &def) == 0);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const char *setup = "globalThis.makeDense = function(s, v) {\n"
                        "  return [s, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, v];\n"
                        "};\n"
                        "globalThis.readOnce = function(a, k) {\n"
                        "  return a[k];\n"
                        "};\n"
                        "globalThis.readLoop = function(a, k, n) {\n"
                        "  var r;\n"
                        "  for (var i = 0; i < n; i++) r = a[k];\n"
                        "  return r;\n"
                        "};\n"
                        "globalThis.readFreshKeyLoop = function(a, n) {\n"
                        "  var r;\n"
                        "  for (var i = 0; i < n; i++) {\n"
                        "    var k = '' + (10 + (i & 1) + (2 - (i & 1)));\n"
                        "    r = a[k];\n"
                        "  }\n"
                        "  return r;\n"
                        "};\n";
    JSValue sv = eval_ok(ctx, setup, "str_key_ownership_setup");
    JS_FreeValue(ctx, sv);

    JSValue g = JS_GetGlobalObject(ctx);
    JSValue fn_make_dense = JS_GetPropertyStr(ctx, g, "makeDense");
    JSValue fn_read_once = JS_GetPropertyStr(ctx, g, "readOnce");
    JSValue fn_read_loop = JS_GetPropertyStr(ctx, g, "readLoop");
    JSValue fn_read_fresh = JS_GetPropertyStr(ctx, g, "readFreshKeyLoop");
    assert(JS_IsFunction(ctx, fn_make_dense) && JS_IsFunction(ctx, fn_read_once));
    assert(JS_IsFunction(ctx, fn_read_loop) && JS_IsFunction(ctx, fn_read_fresh));

    /* Warm up helpers and OwnedTok class shape before taking baseline memory snapshot. */
    {
        unsigned warm_fin = 0;
        JSValue wt = make_owned_tok(ctx, &warm_fin);
        JSValue wk = JS_NewStringLen(ctx, "12", 2);
        JSValue ma[2] = {wt, JS_NewInt32(ctx, 7)};
        JSValue wa = call_fn_ok(ctx, fn_make_dense, 2, ma, "warm_make");
        JS_FreeValue(ctx, wt);
        JSValue ra[2] = {wa, wk};
        JSValue r1 = call_fn_ok(ctx, fn_read_once, 2, ra, "warm_once");
        JSValue la[3] = {wa, wk, JS_NewInt32(ctx, 4)};
        JSValue r2 = call_fn_ok(ctx, fn_read_loop, 3, la, "warm_loop");
        JSValue fa[2] = {wa, JS_NewInt32(ctx, 4)};
        JSValue r3 = call_fn_ok(ctx, fn_read_fresh, 2, fa, "warm_fresh");
        JS_FreeValue(ctx, r1);
        JS_FreeValue(ctx, r2);
        JS_FreeValue(ctx, r3);
        JS_FreeValue(ctx, wa);
        JS_FreeValue(ctx, wk);
        JS_RunGC(rt);
        assert(warm_fin == 1);
    }

    JSMemoryUsage mu0;
    JS_ComputeMemoryUsage(rt, &mu0);

    /* Group 1: Returning the array itself (arr[k] === arr) */
    {
        unsigned arr_fin = 0;
        JSValue tok = make_owned_tok(ctx, &arr_fin);
        JSValue ma[2] = {tok, JS_NULL};
        JSValue arr = call_fn_ok(ctx, fn_make_dense, 2, ma, "g1_make");
        JS_FreeValue(ctx, tok);
        assert(JS_SetPropertyUint32(ctx, arr, 12, JS_DupValue(ctx, arr)) >= 0);
        JSValue key = JS_NewStringLen(ctx, "12", 2);

        JSValue ra[2] = {arr, key};
        JSValue res = call_fn_ok(ctx, fn_read_once, 2, ra, "g1_once");
        assert(JS_VALUE_GET_PTR(res) == JS_VALUE_GET_PTR(arr));
        assert(arr_fin == 0);

        /* Break self-cycle, then release res; arr must stay alive (catches -1 under-count). */
        assert(JS_SetPropertyUint32(ctx, arr, 12, JS_NULL) >= 0);
        JS_RunGC(rt);
        assert(arr_fin == 0);
        JS_FreeValue(ctx, res);
        JS_RunGC(rt);
        assert(arr_fin == 0);
        JSValue chk = JS_GetPropertyUint32(ctx, arr, 0);
        assert(JS_GetOpaque(chk, owned_tok_class) == &arr_fin);
        JS_FreeValue(ctx, chk);

        /* Releasing C handle arr must finalize arr_sentinel (catches +1 leak). */
        JS_FreeValue(ctx, arr);
        JS_FreeValue(ctx, key);
        JS_RunGC(rt);
        assert(arr_fin == 1);

        /* 64-iteration loop stress: returning arr itself repeatedly. */
        unsigned arr_fin2 = 0;
        JSValue tok2 = make_owned_tok(ctx, &arr_fin2);
        JSValue ma2[2] = {tok2, JS_NULL};
        JSValue arr2 = call_fn_ok(ctx, fn_make_dense, 2, ma2, "g1_make2");
        JS_FreeValue(ctx, tok2);
        assert(JS_SetPropertyUint32(ctx, arr2, 12, JS_DupValue(ctx, arr2)) >= 0);
        JSValue key2 = JS_NewStringLen(ctx, "12", 2);
        JSValue la2[3] = {arr2, key2, JS_NewInt32(ctx, 64)};
        JSValue res2 = call_fn_ok(ctx, fn_read_loop, 3, la2, "g1_loop");
        assert(JS_VALUE_GET_PTR(res2) == JS_VALUE_GET_PTR(arr2));
        assert(arr_fin2 == 0);
        assert(JS_SetPropertyUint32(ctx, arr2, 12, JS_NULL) >= 0);
        JS_FreeValue(ctx, res2);
        JS_RunGC(rt);
        assert(arr_fin2 == 0);
        JS_FreeValue(ctx, arr2);
        JS_FreeValue(ctx, key2);
        JS_RunGC(rt);
        assert(arr_fin2 == 1);

        JSMemoryUsage mu1;
        JS_ComputeMemoryUsage(rt, &mu1);
        assert(mu1.obj_count == mu0.obj_count);
        assert(mu1.malloc_count == mu0.malloc_count);
    }

    /* Group 2: Returning the same key string object (arr[k] === k) */
    {
        unsigned arr_fin = 0;
        JSValue key = JS_NewStringLen(ctx, "12", 2);
        JSMemoryUsage mu_k;
        JS_ComputeMemoryUsage(rt, &mu_k);
        assert(mu_k.malloc_count == mu0.malloc_count + 1);

        JSValue tok = make_owned_tok(ctx, &arr_fin);
        JSValue ma[2] = {tok, key};
        JSValue arr = call_fn_ok(ctx, fn_make_dense, 2, ma, "g2_make");
        JS_FreeValue(ctx, tok);

        JSValue ra[2] = {arr, key};
        JSValue res = call_fn_ok(ctx, fn_read_once, 2, ra, "g2_once");
        assert(JS_IsString(res) && JS_VALUE_GET_PTR(res) == JS_VALUE_GET_PTR(key));
        assert(arr_fin == 0);

        /* Release array; arr_sentinel must finalize while key remains owned by key & res. */
        assert(JS_SetPropertyUint32(ctx, arr, 12, JS_NULL) >= 0);
        JS_FreeValue(ctx, arr);
        JS_RunGC(rt);
        assert(arr_fin == 1);

        /* Release res; key must remain alive (catches -1 under-count on key). */
        JS_FreeValue(ctx, res);
        JS_RunGC(rt);
        JSMemoryUsage mu_mid;
        JS_ComputeMemoryUsage(rt, &mu_mid);
        assert(mu_mid.malloc_count == mu0.malloc_count + 1);
        const char *ks = JS_ToCString(ctx, key);
        assert(ks && strcmp(ks, "12") == 0);
        JS_FreeCString(ctx, ks);

        /* Release key; heap count must return to baseline (catches +1 leak on key). */
        JS_FreeValue(ctx, key);
        JS_RunGC(rt);
        JSMemoryUsage mu_end;
        JS_ComputeMemoryUsage(rt, &mu_end);
        assert(mu_end.malloc_count == mu0.malloc_count);

        /* 64-iteration loop stress: returning the exact key string object repeatedly. */
        unsigned arr_fin2 = 0;
        JSValue key2 = JS_NewStringLen(ctx, "12", 2);
        JSValue tok2 = make_owned_tok(ctx, &arr_fin2);
        JSValue ma2[2] = {tok2, key2};
        JSValue arr2 = call_fn_ok(ctx, fn_make_dense, 2, ma2, "g2_make2");
        JS_FreeValue(ctx, tok2);
        JSValue la2[3] = {arr2, key2, JS_NewInt32(ctx, 64)};
        JSValue res2 = call_fn_ok(ctx, fn_read_loop, 3, la2, "g2_loop");
        assert(JS_IsString(res2) && JS_VALUE_GET_PTR(res2) == JS_VALUE_GET_PTR(key2));
        assert(arr_fin2 == 0);
        assert(JS_SetPropertyUint32(ctx, arr2, 12, JS_NULL) >= 0);
        JS_FreeValue(ctx, arr2);
        JS_RunGC(rt);
        assert(arr_fin2 == 1);
        JS_FreeValue(ctx, res2);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &mu_mid);
        assert(mu_mid.malloc_count == mu0.malloc_count + 1);
        ks = JS_ToCString(ctx, key2);
        assert(ks && strcmp(ks, "12") == 0);
        JS_FreeCString(ctx, ks);
        JS_FreeValue(ctx, key2);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &mu_end);
        assert(mu_end.obj_count == mu0.obj_count);
        assert(mu_end.malloc_count == mu0.malloc_count);
    }

    /* Group 3: Returning an independent object (arr[k] === obj), shared & rc==1 keys */
    {
        unsigned arr_fin = 0;
        unsigned obj_fin = 0;
        JSValue key = JS_NewStringLen(ctx, "12", 2);
        JSValue obj = make_owned_tok(ctx, &obj_fin);
        JSValue tok = make_owned_tok(ctx, &arr_fin);
        JSValue ma[2] = {tok, obj};
        JSValue arr = call_fn_ok(ctx, fn_make_dense, 2, ma, "g3_make");
        JS_FreeValue(ctx, tok);

        JSValue ra[2] = {arr, key};
        JSValue res = call_fn_ok(ctx, fn_read_once, 2, ra, "g3_once");
        assert(JS_VALUE_GET_PTR(res) == JS_VALUE_GET_PTR(obj));
        assert(arr_fin == 0 && obj_fin == 0);

        /* Release array; arr_sentinel finalizes while obj stays alive for obj & res. */
        assert(JS_SetPropertyUint32(ctx, arr, 12, JS_NULL) >= 0);
        JS_FreeValue(ctx, arr);
        JS_RunGC(rt);
        assert(arr_fin == 1 && obj_fin == 0);

        /* Release res; obj must stay alive (catches -1 under-count on obj). */
        JS_FreeValue(ctx, res);
        JS_RunGC(rt);
        assert(obj_fin == 0);

        /* Release obj; obj must now finalize (catches +1 leak on obj). */
        JS_FreeValue(ctx, obj);
        JS_RunGC(rt);
        assert(obj_fin == 1);

        /* Verify key survived intact and releases cleanly back to baseline. */
        JSMemoryUsage mu_k;
        JS_ComputeMemoryUsage(rt, &mu_k);
        assert(mu_k.malloc_count == mu0.malloc_count + 1);
        const char *ks = JS_ToCString(ctx, key);
        assert(ks && strcmp(ks, "12") == 0);
        JS_FreeCString(ctx, ks);
        JS_FreeValue(ctx, key);
        JS_RunGC(rt);
        JSMemoryUsage mu_end;
        JS_ComputeMemoryUsage(rt, &mu_end);
        assert(mu_end.obj_count == mu0.obj_count);
        assert(mu_end.malloc_count == mu0.malloc_count);

        /* 64-iteration loops: both shared key (rc > 1) and freshly allocated key (rc == 1). */
        unsigned arr_fin2 = 0;
        unsigned obj_fin2 = 0;
        JSValue key2 = JS_NewStringLen(ctx, "12", 2);
        JSValue obj2 = make_owned_tok(ctx, &obj_fin2);
        JSValue tok2 = make_owned_tok(ctx, &arr_fin2);
        JSValue ma2[2] = {tok2, obj2};
        JSValue arr2 = call_fn_ok(ctx, fn_make_dense, 2, ma2, "g3_make2");
        JS_FreeValue(ctx, tok2);

        JSValue la2[3] = {arr2, key2, JS_NewInt32(ctx, 64)};
        JSValue res2a = call_fn_ok(ctx, fn_read_loop, 3, la2, "g3_loop_shared");
        JSValue fa2[2] = {arr2, JS_NewInt32(ctx, 64)};
        JSValue res2b = call_fn_ok(ctx, fn_read_fresh, 2, fa2, "g3_loop_fresh");
        assert(JS_VALUE_GET_PTR(res2a) == JS_VALUE_GET_PTR(obj2));
        assert(JS_VALUE_GET_PTR(res2b) == JS_VALUE_GET_PTR(obj2));
        assert(arr_fin2 == 0 && obj_fin2 == 0);

        assert(JS_SetPropertyUint32(ctx, arr2, 12, JS_NULL) >= 0);
        JS_FreeValue(ctx, arr2);
        JS_RunGC(rt);
        assert(arr_fin2 == 1 && obj_fin2 == 0);
        JS_FreeValue(ctx, res2a);
        JS_FreeValue(ctx, res2b);
        JS_RunGC(rt);
        assert(obj_fin2 == 0);
        JS_FreeValue(ctx, obj2);
        JS_FreeValue(ctx, key2);
        JS_RunGC(rt);
        assert(obj_fin2 == 1);

        JS_ComputeMemoryUsage(rt, &mu_end);
        assert(mu_end.obj_count == mu0.obj_count);
        assert(mu_end.malloc_count == mu0.malloc_count);
    }

    JS_FreeValue(ctx, fn_make_dense);
    JS_FreeValue(ctx, fn_read_once);
    JS_FreeValue(ctx, fn_read_loop);
    JS_FreeValue(ctx, fn_read_fresh);
    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(ta.live_blocks == 0);
    printf("  get_array_el_str_key_ownership ok (self, same-key, independent)\n");
}

/* 6. TypedArray hot .length read + own getter / setPrototypeOf invalidation */
static void test_typed_array_length_getter_invalidation(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
    const char *src = "(function(){\n"
                      "  var ta = new Uint8Array(8);\n"
                      "  var s = 0;\n"
                      "  for (var i = 0; i < 64; i++) s += ta.length;\n"
                      "  if (s !== 512) throw Error('pre_len:' + s);\n"
                      "  Object.defineProperty(ta, 'length', { get: function() { return 91; }, "
                      "configurable: true });\n"
                      "  for (var i = 0; i < 16; i++) {\n"
                      "    if (ta.length !== 91) throw Error('own_len:' + ta.length);\n"
                      "    if (Reflect.get(ta, 'length') !== 91) throw Error('reflect_len');\n"
                      "  }\n"
                      "  var ta2 = new Int32Array(8);\n"
                      "  for (var i = 0; i < 64; i++) if (ta2.length !== 8) throw Error('pre2');\n"
                      "  Object.setPrototypeOf(ta2, { get length() { return 77; } });\n"
                      "  if (ta2.length !== 77 || Reflect.get(ta2, 'length') !== 77) throw "
                      "Error('proto_len');\n"
                      "  return 1;\n"
                      "})();";
    JSValue v = eval_ok(ctx, src, "ta_length_getter_invalidation");
    int32_t ok = 0;
    assert(JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("  typed_array_length_getter_invalidation ok\n");
}

#if defined(__linux__)
typedef struct ConcurrentInitArg {
    pthread_barrier_t *barrier;
    int tid;
    int ok;
} ConcurrentInitArg;

static void *concurrent_init_worker(void *opaque)
{
    ConcurrentInitArg *arg = (ConcurrentInitArg *)opaque;
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
    const char *src = "(function(seed){\n"
                      "  var o = { a: 1, b: 2 };\n"
                      "  var s = 0;\n"
                      "  for (var i = 0; i < 200; i++) {\n"
                      "    o.a = i + seed;\n"
                      "    if (i & 1) s += o.a; else s += ('' + i).length;\n"
                      "  }\n"
                      "  var f = function(x) { return x + seed; };\n"
                      "  return s + f(10);\n"
                      "})(3);";
    pthread_barrier_wait(arg->barrier);
    JSValue v = eval_ok(ctx, src, "concurrent_init_worker");
    int32_t res = 0;
    assert(JS_ToInt32(ctx, &res, v) == 0 && res > 0);
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    arg->ok = 1;
    return NULL;
}

static int run_concurrent_cold_init_child(void)
{
    pthread_barrier_t barrier;
    pthread_t th[4];
    ConcurrentInitArg args[4];
    assert(pthread_barrier_init(&barrier, NULL, 4) == 0);
    for (int i = 0; i < 4; i++) {
        args[i].barrier = &barrier;
        args[i].tid = i;
        args[i].ok = 0;
        assert(pthread_create(&th[i], NULL, concurrent_init_worker, &args[i]) == 0);
    }
    for (int i = 0; i < 4; i++) {
        assert(pthread_join(th[i], NULL) == 0);
        assert(args[i].ok == 1);
    }
    pthread_barrier_destroy(&barrier);
    return 0;
}

static void test_concurrent_cold_init_disabled_paths(void)
{
    fflush(stdout);
    for (int iter = 0; iter < 6; iter++) {
        pid_t pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            setenv("QJS_DISABLE_FRAME_TRUTHINESS", "1", 1);
            setenv("QJS_DISABLE_FRAME_STACK_INSERT", "1", 1);
            setenv("QJS_DISABLE_FRAME_INDEXED_OWN", "1", 1);
            setenv("QJS_DISABLE_FRAME_LEAF_ENTRY", "1", 1);
            _exit(run_concurrent_cold_init_child());
        }
        int status = 0;
        assert(waitpid(pid, &status, 0) == pid);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    printf("  concurrent_cold_init_disabled_paths ok (6x4 threads)\n");
}
#endif

#ifdef QJS_TEST_CTOR_CACHE_PROBES
static void check_lookup_cost(unsigned count)
{
    uint64_t calls, comparisons;
    qjs_test_shared_source_take_lookups(&calls, &comparisons);
    unsigned bits = 0;
    for (unsigned n = count; n; n >>= 1)
        bits++;
    assert(calls >= count && comparisons >= calls && comparisons <= calls * (2u * bits));
}

static void test_shared_source_lookup_cost(unsigned count, unsigned stride)
{
    char src[768];
    memset(src, ' ', sizeof(src));
    const char prefix[] = "(function parent(){";
    const char suffix[] = "return function leaf(){return 1}})";
    memcpy(src, prefix, sizeof(prefix) - 1);
    memcpy(src + sizeof(src) - sizeof(suffix), suffix, sizeof(suffix));
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    JSValue *parents = calloc(count, sizeof(*parents));
    assert(ctx && parents);
    for (unsigned i = 0; i < count; i++) {
        parents[i] = JS_Eval(ctx, src, sizeof(src) - 1, "lookup.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsFunction(ctx, parents[i]));
    }
    uint64_t calls, comparisons;
    qjs_test_shared_source_take_lookups(&calls, &comparisons);
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(rt, &usage);
    assert(usage.js_func_count == 2 * (int64_t)count);
    check_lookup_cost(count);
    /* Odd strides permute power-of-two counts, exercising distinct deletion orders. */
    for (unsigned i = 0; i < count; i++)
        JS_FreeValue(ctx, parents[(i * stride) % count]);
    check_lookup_cost(count);
    free(parents);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* Deterministic single-pass O(G) verification for multi-block shared-source GC shrink. */
static void test_shared_source_shrink_single_pass_probe(void)
{
    const unsigned groups = 256u;
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    assert(rt && ctx);

    char src[4096];
    size_t used = (size_t)snprintf(src, sizeof(src), "(function g(){/*");
    memset(src + used, 'p', 2500u);
    used += 2500u;
    used += (size_t)snprintf(
        src + used, sizeof(src) - used,
        "*/return [function a(){/*%080u*/return 1},function b(){/*%080u*/return 2}]})", 1u, 2u);

    JSValue *parents = (JSValue *)calloc(groups, sizeof(JSValue));
    JSValue *roots = (JSValue *)calloc(groups, sizeof(JSValue));
    assert(parents && roots);
    for (unsigned i = 0; i < groups; i++) {
        parents[i] = JS_Eval(ctx, src, used, "probe_batch.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsFunction(ctx, parents[i]));
        roots[i] = JS_Call(ctx, parents[i], JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(roots[i]));
    }
    JS_RunGC(rt);
    for (unsigned i = 0; i < groups; i++)
        JS_FreeValue(ctx, parents[i]);
    free(parents);

    JSMemoryUsage before, after;
    JS_ComputeMemoryUsage(rt, &before);
    qjs_test_shared_source_shrink_reset_visits();
    JS_RunGC(rt);
    uint64_t visits = qjs_test_shared_source_shrink_get_visits();
    JS_ComputeMemoryUsage(rt, &after);

    assert(before.js_func_size - after.js_func_size > (int64_t)groups * 1000);
    /* Single gc_obj_list pass visits O(G) (~1,500) objects, never O(M*G) (~350,000+). */
    assert(visits > 0 && visits < 4000u);

    for (unsigned i = 0; i < groups; i++)
        JS_FreeValue(ctx, roots[i]);
    free(roots);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("  shared_source_shrink_single_pass_probe ok (groups=%u visits=%llu)\n", groups,
           (unsigned long long)visits);
}

#if QJS_TEST_HAS_PROPERTY_IC
/* Regression for P2-01: exhausted mega_epoch (== 0) must disable TLS prototype caches
 * in for..in, Array.prototype.slice, and RegExp empty replace fast paths. */
static void test_epoch_exhaustion_fastpaths(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    assert(rt && ctx);

    /* Force mega_epoch == 0 (exhausted generation) before warming caches. */
    qjs_test_rt_set_mega_epoch(rt, 0ull);
    assert(qjs_test_rt_get_mega_epoch(rt) == 0ull);

    const char *js =
        "(function(){\n"
        "  var o = { a: 1, b: 2 };\n"
        "  var k1 = [];\n"
        "  for (var k in o) k1.push(k);\n"
        "  if (k1.join(',') !== 'a,b') throw new Error('bad k1:' + k1.join(','));\n"
        "  Object.defineProperty(Object.prototype, 'toString', { enumerable: true });\n"
        "  var k2 = [];\n"
        "  for (var k in o) k2.push(k);\n"
        "  Object.defineProperty(Object.prototype, 'toString', { enumerable: false });\n"
        "  if (k2.indexOf('toString') < 0) throw new Error('stale for-in cache:' + k2.join(','));\n"
        "  var s1 = [1, 2, 3].slice(1);\n"
        "  if (s1.length !== 2 || s1[0] !== 2) throw new Error('bad s1');\n"
        "  var speciesCalls = 0;\n"
        "  var origSpecies = Object.getOwnPropertyDescriptor(Array, Symbol.species);\n"
        "  Object.defineProperty(Array, Symbol.species, {\n"
        "    configurable: true,\n"
        "    get: function() { speciesCalls++; return Array; }\n"
        "  });\n"
        "  [1, 2, 3].slice(1);\n"
        "  Object.defineProperty(Array, Symbol.species, origSpecies);\n"
        "  if (speciesCalls !== 1) throw new Error('stale slice cache:' + speciesCalls);\n"
        "  if ('aba'.replace(/a/g, '') !== 'b') throw new Error('bad rep1');\n"
        "  var execCalls = 0;\n"
        "  var origExec = RegExp.prototype.exec;\n"
        "  RegExp.prototype.exec = function(s) { execCalls++; return origExec.call(this, s); };\n"
        "  var rep2 = 'aba'.replace(/a/g, '');\n"
        "  RegExp.prototype.exec = origExec;\n"
        "  if (rep2 !== 'b' || execCalls < 1) throw new Error('stale regexp cache:' + execCalls);\n"
        "  return 1;\n"
        "})();";
    JSValue r = eval_ok(ctx, js, "epoch_exhaustion_fastpaths");
    int32_t rv = 0;
    assert(JS_ToInt32(ctx, &rv, r) == 0 && rv == 1);
    JS_FreeValue(ctx, r);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("  epoch_exhaustion_fastpaths ok\n");
}
#endif
#endif

#if !defined(_WIN32) && !defined(__wasi__)
static void host_set_tz(const char *tz)
{
    if (tz)
        (void)setenv("TZ", tz, 1);
    else
        (void)unsetenv("TZ");
    tzset();
}
#endif

/* Regression for P1-02: mid-process TZ + tzset() switch on the exact same Date timestamp
 * must immediately update local getters (getHours, getFullYear, getDate, getTimezoneOffset). */
static void test_date_timezone_switch(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    assert(rt && ctx);

#if defined(_WIN32) || defined(__wasi__)
    /* Windows getTimezoneOffset() reads OS GetTimeZoneInformation() (not CRT TZ),
     * and WASI has no POSIX setenv/tzset. Verify exact consistency between local getters,
     * UTC getters, and getTimezoneOffset(). */
    JSValue vw = eval_ok(
        ctx,
        "(function(){\n"
        "  var d = new Date(0);\n"
        "  var off = d.getTimezoneOffset();\n"
        "  var localAsUtc = Date.UTC(d.getFullYear(), d.getMonth(), d.getDate(),\n"
        "                            d.getHours(), d.getMinutes(), d.getSeconds(), d.getMilliseconds());\n"
        "  if (localAsUtc + off * 60000 !== 0) throw new Error('local mismatch');\n"
        "  if (d.getUTCHours() !== 0 || d.getUTCFullYear() !== 1970) throw new Error('utc mismatch');\n"
        "  return 1;\n"
        "})();",
        "tz_local_consistency");
    int32_t wv = 0;
    assert(JS_ToInt32(ctx, &wv, vw) == 0 && wv == 1);
    JS_FreeValue(ctx, vw);
#else
    const char *orig_tz = getenv("TZ");
    char saved_tz[128];
    int had_tz = 0;
    if (orig_tz) {
        size_t n = strlen(orig_tz);
        if (n < sizeof(saved_tz)) {
            memcpy(saved_tz, orig_tz, n + 1);
            had_tz = 1;
        }
    }

    /* End each phase on a local getter and start the next phase with getHours()
     * so any stale local-offset cache is caught on the very first call after tzset(). */
    host_set_tz("UTC0");
    JSValue v1 =
        eval_ok(ctx,
                "globalThis.__tzDate = new Date(0);\n"
                "[__tzDate.getUTCHours(), __tzDate.getTimezoneOffset(), __tzDate.getFullYear(),\n"
                " __tzDate.getMonth(), __tzDate.getDate(), __tzDate.getHours()].join(',');",
                "tz_utc0");
    const char *s1 = JS_ToCString(ctx, v1);
    assert(s1 && strcmp(s1, "0,0,1970,0,1,0") == 0);
    JS_FreeCString(ctx, s1);
    JS_FreeValue(ctx, v1);

    host_set_tz("EST5");
    JSValue v2 =
        eval_ok(ctx,
                "[__tzDate.getHours(), __tzDate.getDate(), __tzDate.getMonth(),\n"
                " __tzDate.getFullYear(), __tzDate.getTimezoneOffset(), __tzDate.getUTCHours(),\n"
                " __tzDate.getHours()].join(',');",
                "tz_est5");
    const char *s2 = JS_ToCString(ctx, v2);
    assert(s2 && strcmp(s2, "19,31,11,1969,300,0,19") == 0);
    JS_FreeCString(ctx, s2);
    JS_FreeValue(ctx, v2);

    host_set_tz("UTC0");
    JSValue v3 = eval_ok(
        ctx,
        "[__tzDate.getHours(), __tzDate.getDate(), __tzDate.getMonth(),\n"
        " __tzDate.getFullYear(), __tzDate.getTimezoneOffset(), __tzDate.getUTCHours()].join(',');",
        "tz_utc0_back");
    const char *s3 = JS_ToCString(ctx, v3);
    assert(s3 && strcmp(s3, "0,1,0,1970,0,0") == 0);
    JS_FreeCString(ctx, s3);
    JS_FreeValue(ctx, v3);

    host_set_tz(had_tz ? saved_tz : NULL);
#endif
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("  date_timezone_switch ok\n");
}

int main(int argc, char **argv)
{
#if defined(__linux__)
    if (argc >= 2 && strcmp(argv[1], "--concurrent-init") == 0)
        return run_concurrent_cold_init_child();
    test_concurrent_cold_init_disabled_paths();
#else
    (void)argc;
    (void)argv;
#endif
    test_string_grow_moving_and_inplace(0);
    test_string_grow_moving_and_inplace(1);
    test_string_grow_speculative_oom();
    test_ctor_cache_lifetime_aba();
    test_ctor_epoch_boundaries();
    test_html_dda_typeof();
    test_get_array_el_str_key_ownership();
    test_typed_array_length_getter_invalidation();
    test_date_timezone_switch();
#ifdef QJS_TEST_CTOR_CACHE_PROBES
    for (unsigned count = 128; count <= 1024; count *= 8) {
        test_shared_source_lookup_cost(count, 1);
        test_shared_source_lookup_cost(count, count - 1);
        test_shared_source_lookup_cost(count, 53);
    }
    test_shared_source_shrink_single_pass_probe();
#if QJS_TEST_HAS_PROPERTY_IC
    test_epoch_exhaustion_fastpaths();
#endif
#endif
    printf("P0_P2_HOST_PASS\n");
    return 0;
}
