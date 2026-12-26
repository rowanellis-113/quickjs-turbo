/* Comprehensive regression, differential, OSR/Deopt, closure/IC, and zero-leak
 * test suite for QuickJS-Turbo WASM32_TURBO Adaptive Dual-Layer WASM-JIT.
 *
 * Runs both standalone under Wasmtime (verifying Layer 1 Zero-Call Register-IR
 * with 0 non-WASI imports) and under Node WASI via `test_wasi_jit_host.mjs`
 * (verifying Layer 2 dynamic `.wasm` compilation via `QJS_WasmJitBindHost`).
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"
#include "quickjs-turbo.h"
#include "src/wasm/wasi-jit-bridge.h"

typedef struct TrackAlloc {
    size_t live_allocs;
    size_t live_bytes;
    size_t peak_bytes;
} TrackAlloc;

typedef struct TrackHdr {
    size_t size;
    uint64_t magic;
} TrackHdr;

#define TRACK_MAGIC UINT64_C(0x574a495448445231)

static void *track_calloc(void *opaque, size_t count, size_t size)
{
    TrackAlloc *ta = (TrackAlloc *)opaque;
    if (size != 0 && count > (SIZE_MAX - sizeof(TrackHdr)) / size)
        return NULL;
    size_t bytes = count * size;
    TrackHdr *h = (TrackHdr *)calloc(1, sizeof(TrackHdr) + bytes);
    if (!h)
        return NULL;
    h->size = bytes;
    h->magic = TRACK_MAGIC;
    ta->live_allocs++;
    ta->live_bytes += bytes;
    if (ta->live_bytes > ta->peak_bytes)
        ta->peak_bytes = ta->live_bytes;
    return (void *)(h + 1);
}

static void *track_malloc(void *opaque, size_t size)
{
    TrackAlloc *ta = (TrackAlloc *)opaque;
    if (size > SIZE_MAX - sizeof(TrackHdr))
        return NULL;
    TrackHdr *h = (TrackHdr *)malloc(sizeof(TrackHdr) + size);
    if (!h)
        return NULL;
    h->size = size;
    h->magic = TRACK_MAGIC;
    ta->live_allocs++;
    ta->live_bytes += size;
    if (ta->live_bytes > ta->peak_bytes)
        ta->peak_bytes = ta->live_bytes;
    return (void *)(h + 1);
}

static void track_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    TrackAlloc *ta = (TrackAlloc *)opaque;
    TrackHdr *h = ((TrackHdr *)ptr) - 1;
    assert(h->magic == TRACK_MAGIC);
    h->magic = 0;
    assert(ta->live_allocs > 0 && ta->live_bytes >= h->size);
    ta->live_allocs--;
    ta->live_bytes -= h->size;
    free(h);
}

static void *track_realloc(void *opaque, void *ptr, size_t size)
{
    if (!ptr)
        return track_malloc(opaque, size);
    if (size == 0) {
        track_free(opaque, ptr);
        return NULL;
    }
    TrackAlloc *ta = (TrackAlloc *)opaque;
    TrackHdr *old_h = ((TrackHdr *)ptr) - 1;
    assert(old_h->magic == TRACK_MAGIC);
    size_t old_sz = old_h->size;
    TrackHdr *nh = (TrackHdr *)realloc(old_h, sizeof(TrackHdr) + size);
    if (!nh)
        return NULL;
    nh->size = size;
    nh->magic = TRACK_MAGIC;
    ta->live_bytes = ta->live_bytes - old_sz + size;
    if (ta->live_bytes > ta->peak_bytes)
        ta->peak_bytes = ta->live_bytes;
    return (void *)(nh + 1);
}

static size_t track_usable_size(const void *ptr)
{
    if (!ptr)
        return 0;
    const TrackHdr *h = ((const TrackHdr *)ptr) - 1;
    assert(h->magic == TRACK_MAGIC);
    return h->size;
}

static const JSMallocFunctions track_mf = {
    track_calloc, track_malloc, track_free, track_realloc, track_usable_size,
};

static const char *DIFF_SUITE_JS =
    "(function() {\n"
    "  const out = [];\n"
    "  /* 1. Int32, wraparound (a+b)|0, (a*b)|0 2^53 edge, -0.0, >>> */\n"
    "  function arithKernel(n) {\n"
    "    let acc = 0;\n"
    "    for (let i = 1; i <= n; i++) {\n"
    "      acc = (acc + ((i * 2654435761) | 0)) | 0;\n"
    "      acc = (acc ^ (acc >>> 13)) | 0;\n"
    "      acc = (acc - (i << 3)) | 0;\n"
    "    }\n"
    "    return acc;\n"
    "  }\n"
    "  function mulBigEdge(a, b) { return (a * b) | 0; }\n"
    "  function negZeroCheck(a, b) { return 1 / (a * b); }\n"
    "  function divCheck(a, b) { return (a / b) + 0.25; }\n"
    "  for (let k = 0; k < 40; k++) {\n"
    "    out.push(arithKernel(35));\n"
    "    out.push(mulBigEdge(0x7fffffff, 0x7fffffff));\n"
    "    out.push(negZeroCheck(-1, 0) === -Infinity ? -999 : 999);\n"
    "    out.push(divCheck(6, 2), divCheck(7, 2));\n"
    "  }\n"
    "\n"
    "  /* 2. Float64 & NaN branch semantics */\n"
    "  function floatKernel(v, x) {\n"
    "    let s = 0.0;\n"
    "    for (let i = 0; i < 32; i++) {\n"
    "      s = s + v * 1.5 - (i * 0.125);\n"
    "    }\n"
    "    if (x < 5.0) return s + 10.0;\n"
    "    return s - 10.0;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) {\n"
    "    out.push(Math.round(floatKernel(2.5, 3.0) * 100));\n"
    "    out.push(Math.round(floatKernel(2.5, NaN) * 100));\n"
    "  }\n"
    "\n"
    "  /* 3. Property IC (OWN, REPLACE, transition), Linked-list !== null, String concat */\n"
    "  function makeList(n) {\n"
    "    let head = null;\n"
    "    for (let i = 0; i < n; i++) head = { val: i + 1, tag: 'n', next: head };\n"
    "    return head;\n"
    "  }\n"
    "  function walkAndMutate(head) {\n"
    "    let sum = 0;\n"
    "    let s = '';\n"
    "    let cur = head;\n"
    "    while (cur !== null) {\n"
    "      sum += cur.val;\n"
    "      cur.val = cur.val + 1;\n"
    "      if ((sum & 3) === 0) s = s + cur.tag;\n"
    "      cur = cur.next;\n"
    "    }\n"
    "    return sum * 100 + s.length;\n"
    "  }\n"
    "  const lst = makeList(20);\n"
    "  for (let k = 0; k < 40; k++) out.push(walkAndMutate(lst));\n"
    "\n"
    "  /* 4. Dense Array & TypedArrays (Int32, Uint8, Uint8Clamped, Float64) */\n"
    "  const arr = [1, 2, 3, 4, 5, 6, 7, 8];\n"
    "  const i32a = new Int32Array(8);\n"
    "  const u8a = new Uint8Array(8);\n"
    "  const u8c = new Uint8ClampedArray([10, 200, 255, 4]);\n"
    "  const f64a = new Float64Array(8);\n"
    "  function arrayKernel(iter) {\n"
    "    let total = 0;\n"
    "    for (let i = 0; i < arr.length; i++) {\n"
    "      arr[i] = (arr[i] + iter + i) & 1023;\n"
    "      i32a[i] = arr[i] * -3;\n"
    "      u8a[i] = (arr[i] + 7) & 255;\n"
    "      f64a[i] = arr[i] * 0.5;\n"
    "      total += arr[i] + i32a[i] + u8a[i] + u8c[i & 3] + (f64a[i] * 2);\n"
    "    }\n"
    "    return total;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) out.push(arrayKernel(k));\n"
    "\n"
    "  /* 5. Closures mutating captured outer locals across calls + TDZ check */\n"
    "  function closureOuter(seed) {\n"
    "    let x = seed;\n"
    "    const step = function(d) { x = x + d; return x * 2; };\n"
    "    let a = step(3);\n"
    "    x = x + 5;\n"
    "    let b = step(7);\n"
    "    return a + b + x;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) out.push(closureOuter(k));\n"
    "  function tdzWrite(trigger) {\n"
    "    if (trigger) { x = { leakCheck: 123 }; }\n"
    "    let x = 42;\n"
    "    return x;\n"
    "  }\n"
    "  for (let k = 0; k < 35; k++) out.push(tdzWrite(false));\n"
    "  let tdzCaught = 0;\n"
    "  try { tdzWrite(true); } catch (e) { if (e instanceof ReferenceError) tdzCaught = 1; }\n"
    "  out.push(tdzCaught);\n"
    "\n"
    "  /* 6. Recursion, Cold Deopt Throw, and Top-Level Loop OSR */\n"
    "  function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }\n"
    "  out.push(fib(15));\n"
    "  function mayThrow(x) {\n"
    "    let y = x * 3 + 1;\n"
    "    if (x < 0) throw new RangeError('neg:' + x);\n"
    "    return y;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) out.push(mayThrow(k));\n"
    "  let throwCaught = '';\n"
    "  try { mayThrow(-7); } catch (e) { throwCaught = e.message; }\n"
    "  out.push(throwCaught);\n"
    "\n"
    "  let osrSum = 0;\n"
    "  for (let i = 0; i < 500; i++) osrSum = (osrSum + i * 3) | 0;\n"
    "  out.push(osrSum);\n"
    "  function innerWork(n) { let s = 0; for (let i = 0; i < n; i++) s = (s + i) | 0; return s; }\n"
    "  function nestedTailDeopt(k, acc) {\n"
    "    let v = innerWork(20);\n"
    "    for (let j = 0; j < 8; j++) v = (v + j) | 0;\n"
    "    return k <= 0 ? (acc + v) : nestedTailDeopt(k - 1, acc + v);\n"
    "  }\n"
    "  for (let k = 0; k < 12; k++) out.push(nestedTailDeopt(4, k));\n"
    "  return JSON.stringify(out);\n"
    "})();\n";

static char *run_suite_in_mode(const char *env_jit, const char *env_layer, TrackAlloc *ta_out,
                               bool test_purge_and_stack_overflow)
{
    if (env_jit)
        setenv("QJS_WASM_JIT", env_jit, 1);
    else
        unsetenv("QJS_WASM_JIT");
    if (env_layer)
        setenv("QJS_WASM_JIT_LAYER", env_layer, 1);
    else
        unsetenv("QJS_WASM_JIT_LAYER");

    TrackAlloc ta = {0};
    JSRuntime *rt = JS_NewRuntime2(&track_mf, &ta);
    assert(rt != NULL);
    JS_SetMaxStackSize(rt, 131072u);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    JSValue val =
        JS_Eval(ctx, DIFF_SUITE_JS, strlen(DIFF_SUITE_JS), "<wjit-diff>", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(val));
    const char *cstr = JS_ToCString(ctx, val);
    assert(cstr != NULL);
    char *copy = strdup(cstr);
    assert(copy != NULL);
    JS_FreeCString(ctx, cstr);
    JS_FreeValue(ctx, val);

    if (test_purge_and_stack_overflow) {
        /* Test JS_PurgePropertyIC mid-session + re-warmup + stack overflow recovery */
        JS_RunGC(rt);
        (void)JS_PurgePropertyIC(rt);
        JS_RunGC(rt);

        JSValue v2 = JS_Eval(ctx, DIFF_SUITE_JS, strlen(DIFF_SUITE_JS), "<wjit-after-purge>",
                             JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(v2));
        const char *s2 = JS_ToCString(ctx, v2);
        assert(s2 != NULL && strcmp(copy, s2) == 0);
        JS_FreeCString(ctx, s2);
        JS_FreeValue(ctx, v2);

        const char *so_js = "function inf(a) { return inf(a + 1) + 1; }\n"
                            "let caught = 0;\n"
                            "try { inf(1); } catch (e) { caught = 1; }\n"
                            "caught;\n";
        JSValue vso = JS_Eval(ctx, so_js, strlen(so_js), "<wjit-so>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(vso));
        int32_t c_so = 0;
        int r_so = JS_ToInt32(ctx, &c_so, vso);
        assert(r_so == 0 && c_so == 1);
        (void)r_so;
        (void)c_so;
        JS_FreeValue(ctx, vso);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(ta.live_allocs == 0 && ta.live_bytes == 0);
    if (ta_out)
        *ta_out = ta;
    return copy;
}

int main(void)
{
    /* 1. Cold runtime startup/teardown must allocate and leak 0 bytes. */
    TrackAlloc cold_ta = {0};
    JSRuntime *cold_rt = JS_NewRuntime2(&track_mf, &cold_ta);
    assert(cold_rt != NULL);
    JS_FreeRuntime(cold_rt);
    assert(cold_ta.live_allocs == 0 && cold_ta.live_bytes == 0);

    const QJSWasmJitAbiTable *abi = QJS_WasmJitGetAbiTable();
    assert(abi != NULL);
    assert(abi->magic == QJS_WASM_JIT_ABI_MAGIC);
    assert(abi->version == QJS_WASM_JIT_ABI_VERSION);
    assert(abi->helper_count >= 10u);
    (void)abi;

    uint32_t stats_before[QJS_WJIT_STAT_COUNT] = {0};
    (void)QJS_WasmJitGetStats(stats_before);
    const char *env_jit = getenv("QJS_WASM_JIT");
    const char *env_layer = getenv("QJS_WASM_JIT_LAYER");

    /* 2. Run suite in active runtime configuration (Tier-0 when QJS_WASM_JIT=0,
     * Layer 1 on standalone WASI, or Layer 2 when QJS_WasmJitBindHost is bound). */
    TrackAlloc jit_ta = {0};
    unsetenv("QJS_WASM_JIT_ALL");
    char *res_active = run_suite_in_mode(env_jit, env_layer, &jit_ta, false);
    setenv("QJS_WASM_JIT_ALL", "1", 1);
    char *res_all = run_suite_in_mode(env_jit, env_layer, &jit_ta, true);
    unsetenv("QJS_WASM_JIT_ALL");
    assert(strcmp(res_active, res_all) == 0);
    free(res_all);

    uint32_t stats_after[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t active_layer = QJS_WasmJitGetStats(stats_after);
    if (active_layer == 0u) {
        assert(stats_after[QJS_WJIT_STAT_L1_COMPILED] == stats_before[QJS_WJIT_STAT_L1_COMPILED]);
    } else {
        assert(stats_after[QJS_WJIT_STAT_L1_COMPILED] > stats_before[QJS_WJIT_STAT_L1_COMPILED]);
        if (active_layer == 2u) {
            assert(stats_after[QJS_WJIT_STAT_L2_COMPILED] >
                   stats_before[QJS_WJIT_STAT_L2_COMPILED]);
            assert(stats_after[QJS_WJIT_STAT_L2_ENTRIES] > stats_before[QJS_WJIT_STAT_L2_ENTRIES]);
        } else {
            assert(stats_after[QJS_WJIT_STAT_L1_ENTRIES] > stats_before[QJS_WJIT_STAT_L1_ENTRIES]);
        }
        assert(stats_after[QJS_WJIT_STAT_OSR_ENTRIES] > stats_before[QJS_WJIT_STAT_OSR_ENTRIES]);
    }

    uint64_t fnv = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)res_active; *p; p++) {
        fnv ^= (uint64_t)(*p);
        fnv *= UINT64_C(1099511628211);
    }

    printf("WASM_JIT_TEST_PASS layer=%u l1_comp=%u l2_comp=%u l1_ent=%u l2_ent=%u osr=%u deopt=%u "
           "live_allocs=%zu live_bytes=%zu digest_len=%zu digest_fnv64=%016llx\n",
           active_layer, stats_after[QJS_WJIT_STAT_L1_COMPILED],
           stats_after[QJS_WJIT_STAT_L2_COMPILED], stats_after[QJS_WJIT_STAT_L1_ENTRIES],
           stats_after[QJS_WJIT_STAT_L2_ENTRIES], stats_after[QJS_WJIT_STAT_OSR_ENTRIES],
           stats_after[QJS_WJIT_STAT_DEOPTS], jit_ta.live_allocs, jit_ta.live_bytes,
           strlen(res_active), (unsigned long long)fnv);
    free(res_active);

    /* 3. Verify oversized straight-line (> 16 KiB emitted .wasm) functions stay in Layer 1
     * without incurring synchronous host Layer 2 compilation when QJS_WASM_JIT_ALL is unset. */
    if (active_layer == 2u) {
        TrackAlloc cap_ta = {0};
        JSRuntime *cap_rt = JS_NewRuntime2(&track_mf, &cap_ta);
        assert(cap_rt != NULL);
        JSContext *cap_ctx = JS_NewContext(cap_rt);
        assert(cap_ctx != NULL);
        uint32_t sb[QJS_WJIT_STAT_COUNT] = {0}, sa[QJS_WJIT_STAT_COUNT] = {0};
        (void)QJS_WasmJitGetStats(sb);
        const char *gen_js =
            "const a = new Float64Array(64); for (let i = 0; i < 64; i++) a[i] = i + 0.5;\n"
            "let body = 'let s = 0.0; for (let r = 0; r < 2; r++) {';\n"
            "for (let i = 0; i < 48; i++) body += `a[${i}] = a[${(i+1)&63}] * 1.25 + ${i}; s += a[${i}];`;\n"
            "body += '} return s;';\n"
            "const bigFn = new Function('a', body);\n"
            "let acc = 0.0; for (let k = 0; k < 80; k++) acc += bigFn(a);\n"
            "Math.round(acc);\n";
        JSValue cv = JS_Eval(cap_ctx, gen_js, strlen(gen_js), "<wjit-l2-cap>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(cv));
        JS_FreeValue(cap_ctx, cv);
        (void)QJS_WasmJitGetStats(sa);
        assert(sa[QJS_WJIT_STAT_L1_COMPILED] == sb[QJS_WJIT_STAT_L1_COMPILED] + 1u);
        assert(sa[QJS_WJIT_STAT_L2_COMPILED] == sb[QJS_WJIT_STAT_L2_COMPILED]);
        assert(sa[QJS_WJIT_STAT_L1_ENTRIES] > sb[QJS_WJIT_STAT_L1_ENTRIES]);
        JS_FreeContext(cap_ctx);
        JS_FreeRuntime(cap_rt);
        assert(cap_ta.live_allocs == 0 && cap_ta.live_bytes == 0);
    }
    return 0;
}
