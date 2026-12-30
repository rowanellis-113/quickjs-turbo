/* In-process 3-way differential fuzzer, JSInterruptHandler reentry harness,
 * GC-threshold=0 interleaving, and monotonic OOM sweep for QuickJS-Turbo WASM-JIT.
 *
 * Mirrors Native TJIT's fuzz_tjit_diff.c for WASM32_TURBO:
 *   1. Grammar-synthesized seeded JS programs covering i32 overflow, -0/NaN/f64,
 *      polymorphic Property IC & delete, closures & detached var_refs, Dense Array &
 *      TypedArray bounds, sloppy/strict `this` at pc_off=0, try/catch/finally unwind,
 *      OSR hot loops, and mid-expression Deopt.
 *   2. Differential oracle across:
 *        (a) Tier-0 WASM32_TURBO interpreter (QJS_WASM_JIT=0)
 *        (b) WASM-JIT Layer 1 forced (QJS_WASM_JIT=1, LAYER=1, HOT=1, ALL=1)
 *        (c) WASM-JIT Layer 2 forced when host-bound (QJS_WASM_JIT=1, LAYER=2, HOT=1, ALL=1)
 *      with JS_SetGCThreshold(rt, 0) enabled on every 4th seed and exact 0-leak verification.
 *   3. JSInterruptHandler step-fuse abort & same-context recovery inside L1/L2 loops.
 *   4. Monotonic JS_SetMemoryLimit OOM sweep across WASM-JIT IR/L2 compiler & execution.
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "src/wasm/wasi-jit-bridge.h"

typedef struct FuzzLeak {
    size_t live_blocks;
    size_t live_bytes;
    size_t byte_limit;
} FuzzLeak;

typedef struct FuzzHdr {
    size_t sz;
    uint64_t magic;
} FuzzHdr;

#define WFUZZ_MAGIC UINT64_C(0x574a495446555a5a)

static void *wfuzz_calloc(void *opaque, size_t count, size_t size)
{
    FuzzLeak *fl = (FuzzLeak *)opaque;
    if (size != 0 && count > (SIZE_MAX - sizeof(FuzzHdr)) / size)
        return NULL;
    size_t n = count * size;
    if (fl->byte_limit != 0 && fl->live_bytes + n > fl->byte_limit)
        return NULL;
    FuzzHdr *h = (FuzzHdr *)calloc(1, sizeof(FuzzHdr) + n);
    if (!h)
        return NULL;
    h->sz = n;
    h->magic = WFUZZ_MAGIC;
    fl->live_blocks++;
    fl->live_bytes += n;
    return (void *)(h + 1);
}

static void *wfuzz_malloc(void *opaque, size_t size)
{
    FuzzLeak *fl = (FuzzLeak *)opaque;
    if (size > SIZE_MAX - sizeof(FuzzHdr))
        return NULL;
    if (fl->byte_limit != 0 && fl->live_bytes + size > fl->byte_limit)
        return NULL;
    FuzzHdr *h = (FuzzHdr *)malloc(sizeof(FuzzHdr) + size);
    if (!h)
        return NULL;
    h->sz = size;
    h->magic = WFUZZ_MAGIC;
    fl->live_blocks++;
    fl->live_bytes += size;
    return (void *)(h + 1);
}

static void wfuzz_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    FuzzLeak *fl = (FuzzLeak *)opaque;
    FuzzHdr *h = ((FuzzHdr *)ptr) - 1;
    if (h->magic != WFUZZ_MAGIC) {
        fprintf(stderr, "WFUZZ_BAD_FREE ptr=%p\n", ptr);
        abort();
    }
    h->magic = 0;
    fl->live_blocks--;
    fl->live_bytes -= h->sz;
    free(h);
}

static void *wfuzz_realloc(void *opaque, void *ptr, size_t size)
{
    if (!ptr)
        return wfuzz_malloc(opaque, size);
    if (size == 0) {
        wfuzz_free(opaque, ptr);
        return NULL;
    }
    if (size > SIZE_MAX - sizeof(FuzzHdr))
        return NULL;
    FuzzLeak *fl = (FuzzLeak *)opaque;
    FuzzHdr *oh = ((FuzzHdr *)ptr) - 1;
    if (oh->magic != WFUZZ_MAGIC) {
        fprintf(stderr, "WFUZZ_BAD_REALLOC ptr=%p\n", ptr);
        abort();
    }
    size_t old_sz = oh->sz;
    if (fl->byte_limit != 0 && size > old_sz && (fl->live_bytes - old_sz + size) > fl->byte_limit)
        return NULL;
    FuzzHdr *nh = (FuzzHdr *)realloc(oh, sizeof(FuzzHdr) + size);
    if (!nh)
        return NULL;
    nh->sz = size;
    nh->magic = WFUZZ_MAGIC;
    fl->live_bytes = fl->live_bytes - old_sz + size;
    return (void *)(nh + 1);
}

static size_t wfuzz_usable(const void *ptr)
{
    if (!ptr)
        return 0;
    return (((const FuzzHdr *)ptr) - 1)->sz;
}

static const JSMallocFunctions WFUZZ_MF = {
    wfuzz_calloc, wfuzz_malloc, wfuzz_free, wfuzz_realloc, wfuzz_usable,
};

static uint64_t xorshift64(uint64_t *s)
{
    uint64_t x = *s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *s = x;
    return x;
}

static void gen_expr(uint64_t *rng, int depth, char *buf, size_t cap)
{
    static const char *ATOMS[] = {
        "0",         "-0",  "1",        "-1",    "7",     "2147483647",   "-2147483648", "1.5",
        "-0.25",     "NaN", "Infinity", "'s'",   "'9'",   "true",         "false",       "null",
        "undefined", "a",   "b",        "(o.x)", "(o.y)", "(arr[i & 3])", "(ta[i & 3])"};
    static const char *OPS[] = {"+",   "-",   "*",   "/",  "%",  "|", "&",  "^", "<<", ">>",
                                ">>>", "===", "!==", "==", "!=", "<", "<=", ">", ">="};
    if (depth >= 2 || (xorshift64(rng) % 100u) < 45u) {
        const char *at = ATOMS[xorshift64(rng) % (sizeof(ATOMS) / sizeof(ATOMS[0]))];
        snprintf(buf, cap, "%s", at);
        return;
    }
    char lhs[256], rhs[256];
    gen_expr(rng, depth + 1, lhs, sizeof(lhs));
    gen_expr(rng, depth + 1, rhs, sizeof(rhs));
    const char *op = OPS[xorshift64(rng) % (sizeof(OPS) / sizeof(OPS[0]))];
    snprintf(buf, cap, "(%s %s %s)", lhs, op, rhs);
}

static void synthesize_program(uint32_t seed, char *out, size_t cap)
{
    uint64_t rng = ((uint64_t)seed + 1u) * UINT64_C(0x9e3779b97f4a7c15);
    char e1[512], e2[512], e3[512];
    gen_expr(&rng, 0, e1, sizeof(e1));
    gen_expr(&rng, 0, e2, sizeof(e2));
    gen_expr(&rng, 0, e3, sizeof(e3));
    uint32_t iters = 4u + (uint32_t)(xorshift64(&rng) % 24u);
    uint32_t variant = seed % 6u;

    if (variant == 5u) {
        uint32_t flip_at = 2u + (iters >> 1);
        snprintf(
            out, cap,
            "function strictArgs(a, b) {\n"
            "  'use strict';\n"
            "  let s = arguments.length;\n"
            "  for (let i = 0; i < arguments.length; i++) s += (Number(arguments[i]) || 0);\n"
            "  return s + ':' + String(a) + ':' + String(arguments[1]);\n"
            "}\n"
            "function sloppyArgs(a, b) {\n"
            "  let v = arguments[1];\n"
            "  if (arguments.length > 0) arguments[0] = (Number(arguments[0]) || 0) + 1;\n"
            "  return String(a) + ':' + String(v) + ':' + arguments.length;\n"
            "}\n"
            "function callLeaf(x, y) { return (this ? (this.k | 0) : 0) + ((x + y) | 0); }\n"
            "function runArgsCall(n) {\n"
            "  const box = { k: 5 };\n"
            "  let acc = '';\n"
            "  try {\n"
            "    for (let i = 0; i < n; i++) {\n"
            "      if (i === %u) {\n"
            "        Object.defineProperty(Object.prototype, '1', {\n"
            "          configurable: true,\n"
            "          get() { if (this && this.length === 1) { delete this[0]; return 55; } return 99; }\n"
            "        });\n"
            "      }\n"
            "      const c1 = callLeaf.call(box, i, i + 2);\n"
            "      const c2 = callLeaf.apply(box, [i, 3]);\n"
            "      const s1 = (i & 1) ? sloppyArgs(i) : sloppyArgs(i, i + 1);\n"
            "      const s2 = strictArgs(i, c1, c2);\n"
            "      acc = s1 + '|' + s2;\n"
            "    }\n"
            "  } finally {\n"
            "    delete Object.prototype[1];\n"
            "  }\n"
            "  return acc;\n"
            "}\n"
            "runArgsCall(%u);\n",
            flip_at, iters + 6u);
        return;
    }

    snprintf(
        out, cap,
        "function sloppyThis() { return typeof this + ':' + String(this); }\n"
        "function makeAdder(base) {\n"
        "  let cap = base;\n"
        "  return function(v) { cap = (cap + (Number(v) || 0)) | 0; return cap; };\n"
        "}\n"
        "function kernel(n, flip) {\n"
        "  const shapes = [{x:1,y:2},{a:0,x:3,y:4},{a:1,b:2,x:5,y:6}];\n"
        "  const arr = [10, -20, 3.5, 'k'];\n"
        "  const ta = (%u === 0) ? new Float64Array([1.25, -2.5, 0.0, 4.75])\n"
        "                        : new Int32Array([11, -22, 33, 44]);\n"
        "  const clos = makeAdder(n);\n"
        "  let acc = 0;\n"
        "  let tag = '';\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    const o = shapes[i %% 3];\n"
        "    let a = (i & 1) ? i : (flip ? 'z' : -i);\n"
        "    let b = (i * 3) - 5;\n"
        "    const step = (function hotStep(o, a, b, i) {\n"
        "      const v1 = %s;\n"
        "      const v2 = %s;\n"
        "      const c = (%s) ? v1 : v2;\n"
        "      ta[i & 3] = Number(v1) || 0;\n"
        "      arr[i & 3] = c;\n"
        "      if (%u === 2 && i === (n >> 1)) { o.dyn = i; delete o.dyn; }\n"
        "      if (%u === 3 && (i & 7) === 5) throw new Error('e' + i);\n"
        "      tag = String(Object.is(v1, -0) ? '-0' : typeof c);\n"
        "      return (clos(c) + (ta[i & 3] | 0)) | 0;\n"
        "    });\n"
        "    try { acc = (acc + step(o, a, b, i)) | 0; } catch (err) { acc = (acc ^ err.message.length) | 0; }\n"
        "  }\n"
        "  return acc + '|' + tag + '|' + sloppyThis.call(42) + '|' + ta[1];\n"
        "}\n"
        "[kernel(%u, false), kernel(%u, true)].join(';;');\n",
        variant & 1u, e1, e2, e3, variant, variant, iters, (iters >> 1) + 2u);
}

typedef struct Outcome {
    int kind; /* 0 = value, 1 = exception */
    char text[512];
} Outcome;

static int eval_mode(const char *prog, int layer, bool gc_stress, Outcome *out, uint32_t *out_l1,
                     uint32_t *out_l2)
{
    FuzzLeak fl = {0, 0, 0};
    if (layer == 0) {
        setenv("QJS_WASM_JIT", "0", 1);
        unsetenv("QJS_WASM_JIT_LAYER");
    } else if (layer == 1) {
        setenv("QJS_WASM_JIT", "1", 1);
        setenv("QJS_WASM_JIT_LAYER", "1", 1);
        setenv("QJS_WASM_JIT_HOT", "1", 1);
        setenv("QJS_WASM_JIT_ALL", "1", 1);
    } else {
        setenv("QJS_WASM_JIT", "1", 1);
        setenv("QJS_WASM_JIT_LAYER", "2", 1);
        setenv("QJS_WASM_JIT_HOT", "1", 1);
        setenv("QJS_WASM_JIT_ALL", "1", 1);
    }
    uint32_t st0[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(st0);

    JSRuntime *rt = JS_NewRuntime2(&WFUZZ_MF, &fl);
    if (!rt)
        return -1;
    if (gc_stress)
        JS_SetGCThreshold(rt, 0);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return -1;
    }

    JSValue v = JS_Eval(ctx, prog, strlen(prog), "<wfuzz>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        out->kind = 1;
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        snprintf(out->text, sizeof(out->text), "EXC:%s", s ? s : "?");
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
    } else {
        out->kind = 0;
        const char *s = JS_ToCString(ctx, v);
        snprintf(out->text, sizeof(out->text), "VAL:%s", s ? s : "?");
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, v);
    }

    uint32_t st1[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(st1);
    if (out_l1)
        *out_l1 = st1[QJS_WJIT_STAT_L1_COMPILED] - st0[QJS_WJIT_STAT_L1_COMPILED];
    if (out_l2)
        *out_l2 = st1[QJS_WJIT_STAT_L2_COMPILED] - st0[QJS_WJIT_STAT_L2_COMPILED];

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

    if (fl.live_blocks != 0 || fl.live_bytes != 0) {
        fprintf(stderr, "WFUZZ_LEAK layer=%d blocks=%zu bytes=%zu\n", layer, fl.live_blocks,
                fl.live_bytes);
        return -2;
    }
    return 0;
}

typedef struct StepFuse {
    uint32_t ticks;
    uint32_t limit;
} StepFuse;

static int fuse_interrupt_cb(JSContext *ctx, void *opaque)
{
    (void)ctx;
    StepFuse *f = (StepFuse *)opaque;
    return (++f->ticks >= f->limit) ? 1 : 0;
}

static int test_interrupt_reentry_and_oom(bool has_host_l2)
{
    /* 1. JSInterruptHandler step-abort & same-context recovery inside L1/L2 loops */
    for (int layer = 1; layer <= (has_host_l2 ? 2 : 1); layer++) {
        FuzzLeak fl = {0, 0, 0};
        setenv("QJS_WASM_JIT", "1", 1);
        setenv("QJS_WASM_JIT_LAYER", layer == 1 ? "1" : "2", 1);
        setenv("QJS_WASM_JIT_HOT", "1", 1);
        setenv("QJS_WASM_JIT_ALL", "1", 1);

        JSRuntime *rt = JS_NewRuntime2(&WFUZZ_MF, &fl);
        JSContext *ctx = JS_NewContext(rt);
        StepFuse fuse = {0, 4};
        JS_SetInterruptHandler(rt, fuse_interrupt_cb, &fuse);

        const char *inf_src = "function spin() {\n"
                              "  let acc = { v: 1 };\n"
                              "  for (let i = 0; i < 100000000; i++) {\n"
                              "    acc = { v: (acc.v + i) | 0, prev: acc };\n"
                              "    acc.prev = null;\n"
                              "  }\n"
                              "  return acc.v;\n"
                              "}\n"
                              "spin();\n";
        JSValue r = JS_Eval(ctx, inf_src, strlen(inf_src), "<spin>", JS_EVAL_TYPE_GLOBAL);
        if (!JS_IsException(r)) {
            fprintf(stderr, "WFUZZ_INTERRUPT_FAIL: spin did not abort on layer=%d\n", layer);
            return 1;
        }
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);

        /* Same context must recover cleanly after interrupt abort! */
        JS_SetInterruptHandler(rt, NULL, NULL);
        const char *rec_src = "(function rec(n){let s=0;for(let i=1;i<=n;i++)s+=i;return s;})(20)";
        JSValue ok = JS_Eval(ctx, rec_src, strlen(rec_src), "<recover>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        if (JS_IsException(ok) || JS_ToInt32(ctx, &v, ok) != 0 || v != 210) {
            fprintf(stderr, "WFUZZ_RECOVERY_FAIL: layer=%d v=%d\n", layer, v);
            return 1;
        }
        JS_FreeValue(ctx, ok);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (fl.live_blocks != 0 || fl.live_bytes != 0) {
            fprintf(stderr, "WFUZZ_INTERRUPT_LEAK: layer=%d blocks=%zu bytes=%zu\n", layer,
                    fl.live_blocks, fl.live_bytes);
            return 1;
        }
    }

    /* 2. Monotonic OOM byte-limit sweep through WASM-JIT IR/L2 compiler & runtime */
    const char *oom_prog = "function hotOom(n) {\n"
                           "  const arr = [1, 2, 3, 4];\n"
                           "  let s = 0;\n"
                           "  for (let i = 0; i < n; i++) {\n"
                           "    const o = { x: i, y: i + 1 };\n"
                           "    arr[i & 3] = o.x + o.y;\n"
                           "    s = (s + arr[i & 3]) | 0;\n"
                           "  }\n"
                           "  return s;\n"
                           "}\n"
                           "hotOom(40);\n";
    int oom_succeeded = 0;
    for (size_t lim = 32 * 1024; lim <= 768 * 1024; lim += 12 * 1024) {
        FuzzLeak fl = {0, 0, lim};
        setenv("QJS_WASM_JIT", "1", 1);
        setenv("QJS_WASM_JIT_LAYER", has_host_l2 ? "2" : "1", 1);
        setenv("QJS_WASM_JIT_HOT", "1", 1);
        setenv("QJS_WASM_JIT_ALL", "1", 1);
        JSRuntime *rt = JS_NewRuntime2(&WFUZZ_MF, &fl);
        if (!rt)
            continue;
        JSContext *ctx = JS_NewContext(rt);
        if (ctx) {
            JSValue v = JS_Eval(ctx, oom_prog, strlen(oom_prog), "<oom>", JS_EVAL_TYPE_GLOBAL);
            if (JS_IsException(v)) {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
            } else {
                int32_t iv = 0;
                if (JS_ToInt32(ctx, &iv, v) == 0 && iv == 1600)
                    oom_succeeded++;
                JS_FreeValue(ctx, v);
            }
            JS_FreeContext(ctx);
        }
        JS_FreeRuntime(rt);
        if (fl.live_blocks != 0 || fl.live_bytes != 0) {
            fprintf(stderr, "WFUZZ_OOM_LEAK lim=%zu blocks=%zu bytes=%zu\n", lim, fl.live_blocks,
                    fl.live_bytes);
            return 1;
        }
    }
    if (oom_succeeded == 0) {
        fprintf(stderr, "WFUZZ_OOM_NEVER_SUCCEEDED\n");
        return 1;
    }
    return 0;
}

static int test_cross_realm_and_qbc_parity(bool has_host_l2)
{
    static const char kRealmSrc[] =
        "function probe(a) { return String(a) + ':' + String(arguments[1]) + ':' + arguments.length; }\n"
        "function runProbe(n) { let r = ''; for (let i = 0; i < n; i++) r = probe(i); return r; }\n";
    static const char kQbcSrc[] =
        "function qbcWork(n) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < n; i++) s = (s + ((i * 3) ^ 5)) | 0;\n"
        "  return s;\n"
        "}\n"
        "let total = 0;\n"
        "for (let k = 0; k < 20; k++) total = (total + qbcWork(20)) | 0;\n"
        "total;\n";
    char results[3][256];
    int max_layer = has_host_l2 ? 2 : 1;

    for (int layer = 0; layer <= max_layer; layer++) {
        FuzzLeak fl = {0, 0, 0};
        if (layer == 0) {
            setenv("QJS_WASM_JIT", "0", 1);
            unsetenv("QJS_WASM_JIT_LAYER");
        } else {
            setenv("QJS_WASM_JIT", "1", 1);
            setenv("QJS_WASM_JIT_LAYER", layer == 1 ? "1" : "2", 1);
            setenv("QJS_WASM_JIT_HOT", "1", 1);
            setenv("QJS_WASM_JIT_ALL", "1", 1);
        }
        JSRuntime *rt = JS_NewRuntime2(&WFUZZ_MF, &fl);
        if (!rt)
            return 1;
        JSContext *ctx_a = JS_NewContext(rt);
        JSContext *ctx_b = JS_NewContext(rt);
        if (!ctx_a || !ctx_b) {
            if (ctx_b)
                JS_FreeContext(ctx_b);
            if (ctx_a)
                JS_FreeContext(ctx_a);
            JS_FreeRuntime(rt);
            return 1;
        }
        JSValue r0 =
            JS_Eval(ctx_a, kRealmSrc, strlen(kRealmSrc), "<wrealm_a>", JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx_a, r0);
        JSValue warm = JS_Eval(ctx_a, "runProbe(16)", 12, "<wwarm_a>", JS_EVAL_TYPE_GLOBAL);
        const char *ws = JS_ToCString(ctx_a, warm);
        char wcopy[64];
        snprintf(wcopy, sizeof(wcopy), "%s", ws ? ws : "?");
        if (ws)
            JS_FreeCString(ctx_a, ws);
        JS_FreeValue(ctx_a, warm);

        JSValue pb = JS_Eval(
            ctx_b,
            "Object.defineProperty(Object.prototype, '1', { configurable: true, get() { return 88; } });",
            91, "<wpollute_b>", JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx_b, pb);
        JSValue after_b = JS_Eval(ctx_a, "runProbe(8)", 11, "<wafter_b>", JS_EVAL_TYPE_GLOBAL);
        const char *ab = JS_ToCString(ctx_a, after_b);
        char abcopy[64];
        snprintf(abcopy, sizeof(abcopy), "%s", ab ? ab : "?");
        if (ab)
            JS_FreeCString(ctx_a, ab);
        JS_FreeValue(ctx_a, after_b);

        JSValue pa = JS_Eval(
            ctx_a,
            "Object.defineProperty(Object.prototype, '1', { configurable: true, get() { return 77; } });",
            91, "<wpollute_a>", JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx_a, pa);
        JSValue after_a = JS_Eval(ctx_a, "runProbe(8)", 11, "<wafter_a>", JS_EVAL_TYPE_GLOBAL);
        const char *aa = JS_ToCString(ctx_a, after_a);
        char aacopy[64];
        snprintf(aacopy, sizeof(aacopy), "%s", aa ? aa : "?");
        if (aa)
            JS_FreeCString(ctx_a, aa);
        JS_FreeValue(ctx_a, after_a);

        JSValue comp = JS_Eval(ctx_a, kQbcSrc, strlen(kQbcSrc), "<wqbc_src>",
                               JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        size_t qbc_len = 0;
        uint8_t *qbc_buf = QJS_WriteLazyBytecode(ctx_a, &qbc_len, comp, 0);
        JS_FreeValue(ctx_a, comp);
        int32_t qbc_res = -1;
        if (qbc_buf && qbc_len > 0) {
            JSValue loaded = JS_ReadObject(ctx_a, qbc_buf, qbc_len, JS_READ_OBJ_BYTECODE);
            js_free(ctx_a, qbc_buf);
            if (!JS_IsException(loaded)) {
                JSValue ev = JS_EvalFunction(ctx_a, loaded);
                if (!JS_IsException(ev)) {
                    (void)JS_ToInt32(ctx_a, &qbc_res, ev);
                    JS_FreeValue(ctx_a, ev);
                } else {
                    JS_FreeValue(ctx_a, JS_GetException(ctx_a));
                }
            } else {
                JS_FreeValue(ctx_a, JS_GetException(ctx_a));
            }
        }
        snprintf(results[layer], sizeof(results[layer]), "%s|%s|%s|qbc=%" PRId32, wcopy, abcopy,
                 aacopy, qbc_res);

        JS_RunGC(rt);
        (void)JS_PurgePropertyIC(rt);
        JS_FreeContext(ctx_b);
        JS_FreeContext(ctx_a);
        JS_FreeRuntime(rt);
        if (fl.live_blocks != 0 || fl.live_bytes != 0) {
            fprintf(stderr, "WFUZZ_CROSS_REALM_QBC_LEAK layer=%d blocks=%zu bytes=%zu\n", layer,
                    fl.live_blocks, fl.live_bytes);
            return 1;
        }
    }
    for (int layer = 1; layer <= max_layer; layer++) {
        if (strcmp(results[0], results[layer]) != 0) {
            fprintf(stderr, "WFUZZ_CROSS_REALM_QBC_MISMATCH T0=%s L%d=%s\n", results[0], layer,
                    results[layer]);
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    uint32_t count = 120;
    if (argc > 1 && atoi(argv[1]) > 0)
        count = (uint32_t)atoi(argv[1]);

    uint32_t init_st[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t init_layer = QJS_WasmJitGetStats(init_st);
    bool has_host_l2 = (init_layer >= 2u);

    uint32_t total_l1 = 0, total_l2 = 0;
    char prog[4096];

    for (uint32_t seed = 0; seed < count; seed++) {
        synthesize_program(seed, prog, sizeof(prog));
        bool gc_stress = ((seed & 3u) == 0u);
        Outcome o0, o1, o2;
        uint32_t l1c = 0, l2c = 0;

        if (eval_mode(prog, 0, false, &o0, NULL, NULL) != 0)
            return 1;
        if (eval_mode(prog, 1, gc_stress, &o1, &l1c, NULL) != 0)
            return 1;
        total_l1 += l1c;
        if (o0.kind != o1.kind || strcmp(o0.text, o1.text) != 0) {
            fprintf(stderr, "WFUZZ_DIFF_L1 seed=%" PRIu32 ":\n  T0=%s\n  L1=%s\nPROG:\n%s\n", seed,
                    o0.text, o1.text, prog);
            return 1;
        }

        if (has_host_l2) {
            uint32_t l1_2 = 0;
            if (eval_mode(prog, 2, gc_stress, &o2, &l1_2, &l2c) != 0)
                return 1;
            total_l2 += l2c;
            if (o0.kind != o2.kind || strcmp(o0.text, o2.text) != 0) {
                fprintf(stderr, "WFUZZ_DIFF_L2 seed=%" PRIu32 ":\n  T0=%s\n  L2=%s\nPROG:\n%s\n",
                        seed, o0.text, o2.text, prog);
                return 1;
            }
        }
    }

    if (total_l1 == 0 || (has_host_l2 && total_l2 == 0)) {
        fprintf(stderr, "WFUZZ_NO_JIT_COMPILES l1=%" PRIu32 " l2=%" PRIu32 " host_l2=%d\n",
                total_l1, total_l2, (int)has_host_l2);
        return 1;
    }

    if (test_cross_realm_and_qbc_parity(has_host_l2) != 0)
        return 1;

    if (test_interrupt_reentry_and_oom(has_host_l2) != 0)
        return 1;

    printf("WASM_JIT_FUZZ_DIFF_OK seeds=%" PRIu32 " host_l2=%d l1_comp=%" PRIu32 " l2_comp=%" PRIu32
           " live_allocs=0 live_bytes=0\n",
           count, (int)has_host_l2, total_l1, total_l2);
    return 0;
}
