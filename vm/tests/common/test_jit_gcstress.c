/* Dedicated runtime GC-stress (JS_SetGCThreshold(rt, 0)) differential & zero-leak
 * torture suite for BOTH Native Baseline JIT (TJIT/RJIT) and WASM-JIT (Layer 1 & Layer 2).
 *
 * Why this exists:
 *   Compile-time -DQJS_ENABLE_GC_STRESS=ON (FORCE_GC_AT_MALLOC) forces QJS_FRAME_BACKEND
 *   to downgrade to PORTABLE C, completely compiling out Native ASM+TJIT and WASM32_TURBO+WASM-JIT.
 *   This harness runs directly on the active native/Wasm JIT backend with JS_SetGCThreshold(rt, 0)
 *   active from runtime birth, forcing full Mark-Sweep + Cycle-GC + Hybrid-GC drain on EVERY
 *   allocation during JIT compilation, OSR entry, register-to-frame sync, polymorphic IC &
 *   dictionary transitions, closure capture/detach, Dense Array / TypedArray ops, exception
 *   unwinding, and mid-frame Deopt.
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <io.h>
#include <process.h>
static inline int gcs_setenv(const char *k, const char *v, int ov)
{
    (void)ov;
    return _putenv_s(k, v ? v : "");
}
#define setenv(k, v, o) gcs_setenv((k), (v), (o))
#define unsetenv(k) _putenv_s((k), "")
#define getpid() _getpid()
#define unlink(p) _unlink(p)
#else
#include <unistd.h>
#endif

static const char *gcs_tmp_dir(void)
{
    const char *d = getenv("TMPDIR");
    if (!d || !d[0])
        d = getenv("TEMP");
    if (!d || !d[0])
        d = getenv("TMP");
#if defined(_WIN32)
    if (!d || !d[0])
        d = ".";
#elif defined(__ANDROID__)
    if (!d || !d[0])
        d = (access("/data/local/tmp", W_OK) == 0) ? "/data/local/tmp"
            : (access("/tmp", W_OK) == 0)          ? "/tmp"
                                                   : ".";
#else
    if (!d || !d[0])
        d = (access("/tmp", W_OK) == 0) ? "/tmp" : ".";
#endif
    return d;
}

#include "quickjs-turbo.h"
#include "quickjs.h"
#if defined(__wasm32__)
#include "src/wasm/wasi-jit-bridge.h"
#endif

typedef struct LeakAlloc {
    size_t live_allocs;
    size_t live_bytes;
    size_t total_allocs;
} LeakAlloc;

typedef struct LeakHdr {
    size_t size;
    uint64_t magic;
} LeakHdr;

#define LEAK_MAGIC UINT64_C(0x514a534743535452)

static void *gc_leak_calloc(void *opaque, size_t count, size_t size)
{
    LeakAlloc *la = (LeakAlloc *)opaque;
    if (size != 0 && count > (SIZE_MAX - sizeof(LeakHdr)) / size)
        return NULL;
    size_t n = count * size;
    LeakHdr *h = (LeakHdr *)calloc(1, sizeof(LeakHdr) + n);
    if (!h)
        return NULL;
    h->size = n;
    h->magic = LEAK_MAGIC;
    la->live_allocs++;
    la->live_bytes += n;
    la->total_allocs++;
    return (void *)(h + 1);
}

static void *gc_leak_malloc(void *opaque, size_t size)
{
    LeakAlloc *la = (LeakAlloc *)opaque;
    if (size > SIZE_MAX - sizeof(LeakHdr))
        return NULL;
    LeakHdr *h = (LeakHdr *)malloc(sizeof(LeakHdr) + size);
    if (!h)
        return NULL;
    h->size = size;
    h->magic = LEAK_MAGIC;
    la->live_allocs++;
    la->live_bytes += size;
    la->total_allocs++;
    return (void *)(h + 1);
}

static void gc_leak_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    LeakAlloc *la = (LeakAlloc *)opaque;
    LeakHdr *h = ((LeakHdr *)ptr) - 1;
    if (h->magic != LEAK_MAGIC) {
        fprintf(stderr, "GCSTRESS_CORRUPT_FREE ptr=%p\n", ptr);
        abort();
    }
    h->magic = 0;
    la->live_allocs--;
    la->live_bytes -= h->size;
    free(h);
}

static void *gc_leak_realloc(void *opaque, void *ptr, size_t size)
{
    if (!ptr)
        return gc_leak_malloc(opaque, size);
    if (size == 0) {
        gc_leak_free(opaque, ptr);
        return NULL;
    }
    if (size > SIZE_MAX - sizeof(LeakHdr))
        return NULL;
    LeakAlloc *la = (LeakAlloc *)opaque;
    LeakHdr *old_h = ((LeakHdr *)ptr) - 1;
    if (old_h->magic != LEAK_MAGIC) {
        fprintf(stderr, "GCSTRESS_CORRUPT_REALLOC ptr=%p\n", ptr);
        abort();
    }
    size_t old_sz = old_h->size;
    LeakHdr *new_h = (LeakHdr *)realloc(old_h, sizeof(LeakHdr) + size);
    if (!new_h)
        return NULL;
    new_h->size = size;
    new_h->magic = LEAK_MAGIC;
    la->live_bytes = la->live_bytes - old_sz + size;
    la->total_allocs++;
    return (void *)(new_h + 1);
}

static size_t gc_leak_usable_size(const void *ptr)
{
    if (!ptr)
        return 0;
    const LeakHdr *h = ((const LeakHdr *)ptr) - 1;
    return h->size;
}

static const char *GC_STRESS_SUITE =
    "'use strict';\n"
    "const out = [];\n"
    /* 1. Cyclic object + closure capture/detach inside hot JIT loop */
    "function stressCyclicClosures(n) {\n"
    "  let acc = 0;\n"
    "  let carry = { v: 1 };\n"
    "  carry.self = carry;\n"
    "  for (let i = 0; i < n; i++) {\n"
    "    let captured = i * 3 + carry.v;\n"
    "    const peer = { a: carry, fn: (d) => { captured += d; return captured; } };\n"
    "    carry = { v: peer.fn(2) & 1023 };\n"
    "    carry.self = peer;\n"
    "    acc = (acc + carry.v) | 0;\n"
    "  }\n"
    "  return acc;\n"
    "}\n"
    "out.push('c1=' + stressCyclicClosures(36));\n"
    /* 2. OSR cold-entry loop allocating strings, ropes, and nested arrays on every iter */
    "function stressOsrAlloc(n) {\n"
    "  let s = 'seed';\n"
    "  const ring = [null, null, null, null];\n"
    "  for (let i = 0; i < n; i++) {\n"
    "    const item = { tag: s + ':' + (i & 7), arr: [i, i + 1, { back: null }] };\n"
    "    item.arr[2].back = item;\n"
    "    ring[i & 3] = item;\n"
    "    s = item.tag.slice(-6);\n"
    "  }\n"
    "  return s + '|' + ring[1].arr[1];\n"
    "}\n"
    "out.push('c2=' + stressOsrAlloc(80));\n"
    /* 3. Polymorphic PIC -> dictionary delete transition & getter allocation mid-JIT */
    "function readPoly(o, k) {\n"
    "  const t = o.x + o.y;\n"
    "  return t + (o.extra ? o.extra.v : 0) + k;\n"
    "}\n"
    "function stressPicTransitions() {\n"
    "  const shapes = [\n"
    "    { x: 1, y: 2, extra: { v: 10 } },\n"
    "    { a: 0, x: 3, y: 4, extra: { v: 20 } },\n"
    "    { a: 0, b: 1, x: 5, y: 6, extra: null },\n"
    "    Object.defineProperty({ y: 8, extra: { v: 5 } }, 'x', {\n"
    "      get() { const tmp = { g: 7 }; tmp.self = tmp; return tmp.g; }\n"
    "    })\n"
    "  ];\n"
    "  let sum = 0;\n"
    "  for (let r = 0; r < 24; r++) {\n"
    "    const o = shapes[r & 3];\n"
    "    if (r === 12) { o['dyn_' + r] = { r }; delete o['dyn_' + r]; }\n"
    "    sum += readPoly(o, r);\n"
    "  }\n"
    "  return sum;\n"
    "}\n"
    "out.push('c3=' + stressPicTransitions());\n"
    /* 4. Mid-expression Deopt (type flip int -> string/float/object) with live stack & locals */
    "function deoptWithLiveRc(prefix, a, b, mode) {\n"
    "  const liveLocal = { p: prefix + '-loc' };\n"
    "  liveLocal.self = liveLocal;\n"
    "  const box = [{ k: prefix + '-stk' }];\n"
    "  const res = (mode === 0) ? ((a + b) | 0) : (String(a) + ':' + String(b));\n"
    "  return liveLocal.p + '/' + box[0].k + '/' + res;\n"
    "}\n"
    "let dsum = '';\n"
    "for (let i = 0; i < 20; i++) dsum = deoptWithLiveRc('p' + i, i, i + 3, i < 16 ? 0 : 1);\n"
    "out.push('c4=' + dsum);\n"
    /* 5. Nested JIT -> JIT -> exception throw & catch/finally unwind under GC=0 */
    "function leafThrower(i) {\n"
    "  const g = { i, msg: 'err-' + i };\n"
    "  g.self = g;\n"
    "  if ((i & 3) === 2) throw new RangeError(g.msg);\n"
    "  return g.i * 2;\n"
    "}\n"
    "function midCaller(n) {\n"
    "  let total = 0;\n"
    "  for (let i = 0; i < n; i++) {\n"
    "    const hold = { i, list: [i, i + 1] };\n"
    "    hold.self = hold;\n"
    "    try {\n"
    "      total += leafThrower(i) + hold.list[1];\n"
    "    } catch (e) {\n"
    "      total += e.message.length;\n"
    "    } finally {\n"
    "      hold.done = true;\n"
    "    }\n"
    "  }\n"
    "  return total;\n"
    "}\n"
    "out.push('c5=' + midCaller(28));\n"
    /* 6. TypedArray + Dense Array grow + RegExp + JSON under GC=0 */
    "function stressTypedAndJson(n) {\n"
    "  const f64 = new Float64Array(8);\n"
    "  const i32 = new Int32Array(8);\n"
    "  const dense = [];\n"
    "  for (let i = 0; i < n; i++) {\n"
    "    f64[i & 7] = i * 1.25;\n"
    "    i32[i & 7] = (i * 17) | 0;\n"
    "    dense.push({ i, v: f64[i & 7] + i32[i & 7] });\n"
    "  }\n"
    "  const txt = JSON.stringify(dense.slice(-3));\n"
    "  const m = txt.match(/\"v\":([0-9.]+)/g);\n"
    "  return m ? m.join(',') : 'none';\n"
    "}\n"
    "out.push('c6=' + stressTypedAndJson(24));\n"
    /* 7. Regression: borrowed argv (Function.prototype.bind, HOF map/reduce/some, apply, mapped
     *    arguments) into hot JIT callees that mutate arg0 via OP_put_arg0 / arguments[0]. */
    "function mutateArg0(a, b) {\n"
    "  const prev = a.v;\n"
    "  a = { v: prev + b };\n"
    "  return a.v;\n"
    "}\n"
    "function mutateMappedArg0(a, b) {\n"
    "  const prev = a.v;\n"
    "  arguments[0] = { v: prev + b };\n"
    "  return a.v;\n"
    "}\n"
    "function stressBoundAndHofArgMut(n) {\n"
    "  let sum = 0;\n"
    "  const held = [];\n"
    "  for (let i = 0; i < n; i++) {\n"
    "    const box = { v: i + 1, tag: 'b' + i };\n"
    "    box.self = box;\n"
    "    const bfn = mutateArg0.bind(null, box);\n"
    "    const mfn = mutateMappedArg0.bind(null, box);\n"
    "    sum += bfn(2) + bfn(3) + mfn(4);\n"
    "    box.fn = bfn;\n"
    "    held.push(bfn);\n"
    "  }\n"
    "  const objs = [{ v: 10 }, { v: 20 }, { v: 30 }, { v: 40 }];\n"
    "  const mapped = objs.map(mutateArg0);\n"
    "  const reduced = objs.reduce(function(acc, el) {\n"
    "    const s = acc.v + el.v;\n"
    "    acc = { v: s };\n"
    "    el = { v: 0 };\n"
    "    return acc;\n"
    "  }, { v: 0 });\n"
    "  const applied = mutateArg0.apply(null, [objs[0], 5]);\n"
    "  return sum + mapped[3] + reduced.v + applied + objs[0].v + objs[3].v + held.length;\n"
    "}\n"
    "out.push('c7=' + stressBoundAndHofArgMut(28));\n"
    "function stressShortBigIntOverflow(n) {\n"
    "  function mulOvf(k) {\n"
    "    let a = 1000000n, b = 1000000n, acc = 0n;\n"
    "    for (let i = 0; i < k; i++) {\n"
    "      let z = a * b;\n"
    "      let w = z;\n"
    "      acc = w;\n"
    "    }\n"
    "    return acc;\n"
    "  }\n"
    "  function subOvf(k) {\n"
    "    let a = -2000000000n, b = 2000000000n, acc = 0n;\n"
    "    for (let i = 0; i < k; i++) {\n"
    "      let z = a - b;\n"
    "      let w = z;\n"
    "      acc = w;\n"
    "    }\n"
    "    return acc;\n"
    "  }\n"
    "  function incDecOvf(k) {\n"
    "    let hi = 2147483647n, lo = -2147483648n, acc = 0n;\n"
    "    for (let i = 0; i < k; i++) {\n"
    "      let u = hi;\n"
    "      u++;\n"
    "      let v = lo;\n"
    "      v--;\n"
    "      acc = u + v;\n"
    "    }\n"
    "    return acc;\n"
    "  }\n"
    "  let tot = 0n;\n"
    "  for (let r = 0; r < n; r++) {\n"
    "    tot = mulOvf(16) + subOvf(16) + incDecOvf(16);\n"
    "  }\n"
    "  return tot.toString();\n"
    "}\n"
    "out.push('c8=' + stressShortBigIntOverflow(64));\n"
    "out.join(';');\n";

static int run_once(bool enable_jit, const char *req_layer, char *digest_out, size_t digest_cap,
                    uint32_t *out_l1, uint32_t *out_l2, size_t *out_total_allocs)
{
    const JSMallocFunctions mf = {
        gc_leak_calloc, gc_leak_malloc, gc_leak_free, gc_leak_realloc, gc_leak_usable_size,
    };
    LeakAlloc la = {0, 0, 0};

#if defined(__wasm32__)
    if (enable_jit) {
        setenv("QJS_WASM_JIT", "1", 1);
        if (req_layer && req_layer[0])
            setenv("QJS_WASM_JIT_LAYER", req_layer, 1);
        setenv("QJS_WASM_JIT_HOT", "1", 1);
        setenv("QJS_WASM_JIT_ALL", "1", 1);
    } else {
        setenv("QJS_WASM_JIT", "0", 1);
    }
    uint32_t st0[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(st0);
#else
    (void)req_layer;
    if (enable_jit) {
        setenv("QJS_BASELINE_JIT", "1", 1);
        setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);
    } else {
        setenv("QJS_BASELINE_JIT", "0", 1);
    }
#endif

#if !defined(__wasm32__)
    char map_path[512];
    map_path[0] = '\0';
    if (enable_jit) {
        snprintf(map_path, sizeof(map_path), "%s/qjs_gcstress_%d.map", gcs_tmp_dir(),
                 (int)getpid());
        unlink(map_path);
        setenv("QJS_JIT_PERF_MAP_PATH", map_path, 1);
    }
#endif
    JSRuntime *rt = JS_NewRuntime2(&mf, &la);
#if !defined(__wasm32__)
    if (enable_jit)
        unsetenv("QJS_JIT_PERF_MAP_PATH");
#endif
    if (!rt)
        return 1;
    /* Force full GC before every single allocation while keeping native/Wasm JIT active! */
    JS_SetGCThreshold(rt, 0);

    QJSTurboInfo tinfo;
    memset(&tinfo, 0, sizeof(tinfo));
    tinfo.struct_size = sizeof(tinfo);
    if (QJS_GetTurboInfo(rt, &tinfo) != 0) {
        fprintf(stderr, "GCSTRESS_FAIL: QJS_GetTurboInfo failed\n");
        JS_FreeRuntime(rt);
        return 1;
    }

    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }

    JSValue val = JS_Eval(ctx, GC_STRESS_SUITE, strlen(GC_STRESS_SUITE), "<jit_gcstress>",
                          JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "GCSTRESS_EXCEPTION (jit=%d): %s\n", (int)enable_jit, es ? es : "?");
        if (es)
            JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }

    const char *cstr = JS_ToCString(ctx, val);
    if (!cstr) {
        JS_FreeValue(ctx, val);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    snprintf(digest_out, digest_cap, "%s", cstr);
    JS_FreeCString(ctx, cstr);
    JS_FreeValue(ctx, val);

#if defined(__wasm32__)
    uint32_t st1[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(st1);
    if (out_l1)
        *out_l1 = st1[QJS_WJIT_STAT_L1_COMPILED] - st0[QJS_WJIT_STAT_L1_COMPILED];
    if (out_l2)
        *out_l2 = st1[QJS_WJIT_STAT_L2_COMPILED] - st0[QJS_WJIT_STAT_L2_COMPILED];
#endif

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

#if !defined(__wasm32__)
    /* Read and remove the perf map AFTER JS_FreeRuntime(rt) so perf_map_fp is flushed & closed
     * on all platforms (Windows refuses _unlink on an open FILE*). */
    uint32_t t1_cnt = 0, t2_cnt = 0;
    if (enable_jit && map_path[0]) {
        FILE *fp = fopen(map_path, "r");
        if (fp) {
            char line[512];
            while (fgets(line, sizeof(line), fp)) {
                if (strstr(line, " tjit_T2:"))
                    t2_cnt++;
                else if (strstr(line, " tjit_T1:"))
                    t1_cnt++;
            }
            fclose(fp);
        }
        unlink(map_path);
    }
    if (out_l1)
        *out_l1 = t1_cnt;
    if (out_l2)
        *out_l2 = t2_cnt;
#endif

    if (la.live_allocs != 0 || la.live_bytes != 0) {
        fprintf(stderr, "GCSTRESS_LEAK (jit=%d): live_allocs=%zu live_bytes=%zu\n", (int)enable_jit,
                la.live_allocs, la.live_bytes);
        return 1;
    }
    if (out_total_allocs)
        *out_total_allocs = la.total_allocs;
    return 0;
}

int main(void)
{
    char ref_digest[1024];
    char jit_digest[1024];
    uint32_t l1 = 0, l2 = 0;
    size_t ref_allocs = 0, jit_allocs = 0;
    const char *orig_layer = getenv("QJS_WASM_JIT_LAYER");
    char saved_layer[16] = {0};
    if (orig_layer)
        snprintf(saved_layer, sizeof(saved_layer), "%s", orig_layer);

    if (run_once(false, saved_layer, ref_digest, sizeof(ref_digest), NULL, NULL, &ref_allocs) != 0)
        return 1;
    if (run_once(true, saved_layer, jit_digest, sizeof(jit_digest), &l1, &l2, &jit_allocs) != 0)
        return 1;

    if (strcmp(ref_digest, jit_digest) != 0) {
        fprintf(stderr, "GCSTRESS_DIGEST_MISMATCH:\n  ref=%s\n  jit=%s\n", ref_digest, jit_digest);
        return 1;
    }
#if defined(__wasm32__)
    if (l1 == 0) {
        fprintf(stderr, "GCSTRESS_NO_WJIT_COMPILES: l1=0\n");
        return 1;
    }
    const char *req_l2 = getenv("QJS_GCSTRESS_REQUIRE_L2");
    if (req_l2 && req_l2[0] == '1' && l2 == 0) {
        fprintf(stderr, "GCSTRESS_NO_WJIT_L2_COMPILES: l2=0\n");
        return 1;
    }
#else
    if (l1 == 0 && l2 == 0) {
        fprintf(stderr, "GCSTRESS_NO_TJIT_COMPILES: l1=0 l2=0\n");
        return 1;
    }
#endif
    printf("JIT_GCSTRESS_OK l1=%" PRIu32 " l2=%" PRIu32
           " allocs=%zu live_allocs=0 live_bytes=0 digest=%s\n",
           l1, l2, jit_allocs, jit_digest);
    return 0;
}
