/* In-process 3-way differential fuzzer, JSInterruptHandler reentry/GC fault-injection harness,
 * monotonic OOM sweep, and coverage-guided (-DQJS_LIBFUZZER=ON) driver for QuickJS-Turbo TJIT/RJIT.
 *
 * Dual build modes:
 *  1. Coverage-guided LibFuzzer / SanitizerCoverage mode (-DQJS_LIBFUZZER=ON):
 *     - Under Clang (-fsanitize=fuzzer): exports LLVMFuzzerTestOneInput & LLVMFuzzerCustomMutator.
 *     - Under GCC (-fsanitize-coverage=trace-pc): provides a built-in edge-hit-bucket evolutionary
 *       corpus fuzzer (__sanitizer_cov_trace_pc) driving LLVMFuzzerTestOneInput +
 *       LLVMFuzzerCustomMutator + corpus crossover.
 *  2. Standalone CI & Deep Stress mode (default main([seed_count])):
 *     - Runs `seed_count` (default 300; supports 10,000..1,000,000+) grammar-synthesized JS
 *       programs across 10 targeted variants (including U63 proto-holder PIC, U64 4-way RJIT
 *       replace/split, U65 constructor pre-shaping/lexical-ext, OSR/DFG, Async/Generator, Proxy,
 *       BigInt) plus 50% custom token-mutated variants across 3 VM configurations:
 *         (a) Interpreter reference (QJS_BASELINE_JIT=0, LeakTracker)
 *         (b) TJIT T=1 isolated-heap (QJS_BASELINE_JIT=1, LeakTracker, 0-leak assertion)
 *         (c) TJIT T=1/T=4 fast-pool runtime (JS_NewRuntime fast_pool_ok=1, ASM object/array pools)
 *     - Runs deterministic JSInterruptHandler interrupt + cross-context JIT/RJIT cache-churn
 *       reentry + GC finalizer reentry + step-abort & same-context recovery sweeps across 6 suites.
 *     - Runs monotonic JS_SetMemoryLimit OOM fault-injection sweeps across 9 suites.
 */

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static inline int fuzz_setenv(const char *k, const char *v, int ov)
{
    (void)ov;
    return _putenv_s(k, v ? v : "");
}
#define setenv(k, v, o) fuzz_setenv((k), (v), (o))
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#define FUZZ_UNUSED
#else
#define FUZZ_UNUSED __attribute__((unused))
#endif

#include "quickjs-turbo.h"
#include "quickjs.h"

typedef struct ExecOutcome {
    int kind; /* 0 = normal, 1 = exception, 2 = step_timeout */
    char repr[512];
} ExecOutcome;

typedef struct StepFuse {
    uint32_t ticks;
    uint32_t max_ticks;
    int tripped;
} StepFuse;

typedef struct LeakTracker {
    size_t live_blocks;
    size_t live_bytes;
    size_t byte_limit;
} LeakTracker;

typedef struct TrackHdr {
    size_t sz;
    uint64_t pad;
} TrackHdr;

static uint64_t g_diff_seq = 0;
static uint64_t g_diff_inputs = 0;
static uint64_t g_diff_compared = 0;

static void *trk_malloc(void *opaque, size_t size)
{
    LeakTracker *t = (LeakTracker *)opaque;
    if (size == 0)
        size = 1;
    if (t->byte_limit != 0 && t->live_bytes + size > t->byte_limit)
        return NULL;
    TrackHdr *h = (TrackHdr *)malloc(sizeof(TrackHdr) + size);
    if (!h)
        return NULL;
    h->sz = size;
    h->pad = 0;
    t->live_blocks++;
    t->live_bytes += size;
    return (void *)(h + 1);
}

static void *trk_calloc(void *opaque, size_t count, size_t size)
{
    if (count != 0 && size > ((size_t)-1) / count)
        return NULL;
    size_t total = count * size;
    void *p = trk_malloc(opaque, total ? total : 1);
    if (p)
        memset(p, 0, total ? total : 1);
    return p;
}

static void trk_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    LeakTracker *t = (LeakTracker *)opaque;
    TrackHdr *h = ((TrackHdr *)ptr) - 1;
    t->live_blocks--;
    t->live_bytes -= h->sz;
    free(h);
}

static void *trk_realloc(void *opaque, void *ptr, size_t size)
{
    if (!ptr)
        return trk_malloc(opaque, size);
    if (size == 0) {
        trk_free(opaque, ptr);
        return NULL;
    }
    LeakTracker *t = (LeakTracker *)opaque;
    TrackHdr *old_h = ((TrackHdr *)ptr) - 1;
    size_t old_sz = old_h->sz;
    if (size > old_sz && t->byte_limit != 0 && t->live_bytes + (size - old_sz) > t->byte_limit)
        return NULL;
    TrackHdr *new_h = (TrackHdr *)realloc(old_h, sizeof(TrackHdr) + size);
    if (!new_h)
        return NULL;
    new_h->sz = size;
    t->live_bytes = t->live_bytes - old_sz + size;
    return (void *)(new_h + 1);
}

static size_t trk_usable_size(const void *ptr)
{
    if (!ptr)
        return 0;
    const TrackHdr *h = ((const TrackHdr *)ptr) - 1;
    return h->sz;
}

static const JSMallocFunctions g_trk_mf = {
    trk_calloc, trk_malloc, trk_free, trk_realloc, trk_usable_size,
};

static int step_interrupt_cb(JSContext *ctx, void *opaque)
{
    (void)ctx;
    StepFuse *f = (StepFuse *)opaque;
    if (++f->ticks >= f->max_ticks) {
        f->tripped = 1;
        return 1;
    }
    return 0;
}

static void canonicalize_val(JSContext *ctx, JSValueConst v, char *buf, size_t cap)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (tag == JS_TAG_UNDEFINED) {
        snprintf(buf, cap, "undef");
    } else if (tag == JS_TAG_NULL) {
        snprintf(buf, cap, "null");
    } else if (tag == JS_TAG_BOOL) {
        snprintf(buf, cap, "bool:%d", JS_VALUE_GET_BOOL(v));
    } else if (JS_IsNumber(v)) {
        double d = 0.0;
        (void)JS_ToFloat64(ctx, &d, v);
        if (isnan(d))
            snprintf(buf, cap, "num:NaN");
        else if (d == 0.0 && signbit(d))
            snprintf(buf, cap, "num:-0");
        else
            snprintf(buf, cap, "num:%.17g", d);
    } else {
        const char *s = JS_ToCString(ctx, v);
        snprintf(buf, cap, "val:%s:%s", JS_IsBigInt(v) ? "bi" : "str", s ? s : "<err>");
        if (s)
            JS_FreeCString(ctx, s);
    }
}

static int run_one_vm(const char *code, size_t len, int enable_jit, int use_fast_pool,
                      const char *jit_thresh, uint32_t max_ticks, ExecOutcome *out)
{
    StepFuse fuse = {0, max_ticks, 0};
    LeakTracker trk = {0, 0, 32u * 1024u * 1024u};
    JSRuntime *rt;
    JSContext *ctx;
    JSValue val;

    memset(out, 0, sizeof(*out));
    setenv("QJS_BASELINE_JIT", enable_jit ? "1" : "0", 1);
    if (enable_jit)
        setenv("QJS_BASELINE_JIT_THRESHOLD", jit_thresh ? jit_thresh : "1", 1);

    rt = use_fast_pool ? JS_NewRuntime() : JS_NewRuntime2(&g_trk_mf, &trk);
    if (!rt)
        return -1;
    JS_SetMemoryLimit(rt, 32u * 1024u * 1024u);
    JS_SetMaxStackSize(rt, 512u * 1024u);
    JS_SetInterruptHandler(rt, step_interrupt_cb, &fuse);

    ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return -1;
    }

    val = JS_Eval(ctx, code, len, "fuzz_input.js", JS_EVAL_TYPE_GLOBAL);
    if (!JS_IsException(val)) {
        for (int jobs = 0; jobs < 256 && !fuse.tripped; jobs++) {
            JSContext *jctx = NULL;
            int jrc = JS_ExecutePendingJob(rt, &jctx);
            if (jrc < 0) {
                if (jctx)
                    JS_FreeValue(jctx, JS_GetException(jctx));
                break;
            }
            if (jrc == 0)
                break;
        }
    }

    if (fuse.tripped) {
        out->kind = 2;
        snprintf(out->repr, sizeof(out->repr), "timeout");
        if (JS_IsException(val))
            JS_FreeValue(ctx, JS_GetException(ctx));
        else
            JS_FreeValue(ctx, val);
        JS_ResetUncatchableError(ctx);
    } else if (JS_IsException(val)) {
        JSMemoryUsage mu_exc;
        JS_ComputeMemoryUsage(rt, &mu_exc);
        JSValue exc = JS_GetException(ctx);
        out->kind = 1;
        if (JS_IsObject(exc)) {
            JSValue nm = JS_GetPropertyStr(ctx, exc, "name");
            JSValue msg = JS_GetPropertyStr(ctx, exc, "message");
            const char *ns = JS_ToCString(ctx, nm);
            const char *ms = JS_ToCString(ctx, msg);
            if (ms && strcmp(ms, "out of memory") == 0) {
                out->kind = 2;
                snprintf(out->repr, sizeof(out->repr), "oom_cap");
            } else {
                snprintf(out->repr, sizeof(out->repr), "exc:%s:%s", ns ? ns : "", ms ? ms : "");
            }
            if (ns)
                JS_FreeCString(ctx, ns);
            if (ms)
                JS_FreeCString(ctx, ms);
            JS_FreeValue(ctx, nm);
            JS_FreeValue(ctx, msg);
        } else if (JS_IsNull(exc) && mu_exc.malloc_size >= 16 * 1024 * 1024) {
            out->kind = 2;
            snprintf(out->repr, sizeof(out->repr), "oom_cap");
        } else {
            canonicalize_val(ctx, exc, out->repr, sizeof(out->repr));
        }
        JS_FreeValue(ctx, exc);
    } else {
        out->kind = 0;
        canonicalize_val(ctx, val, out->repr, sizeof(out->repr));
        JS_FreeValue(ctx, val);
    }

    JS_SetInterruptHandler(rt, NULL, NULL);
    if (JS_HasException(ctx)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_ResetUncatchableError(ctx);
    }
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JS_FreeRuntime(rt);
    if (!use_fast_pool && (trk.live_blocks != 0 || trk.live_bytes != 0)) {
        fprintf(stderr, "FUZZ_LEAK enable_jit=%d blocks=%zu bytes=%zu\n", enable_jit,
                trk.live_blocks, trk.live_bytes);
        abort();
    }
    return 0;
}

static void check_differential(const char *src, size_t len)
{
    ExecOutcome ref, dut_trk, dut_pool;
    if (len == 0 || len > 16384 || memchr(src, '\0', len) != NULL)
        return;
    g_diff_inputs++;
    const char *pool_th = ((g_diff_seq++ & 1ULL) != 0ULL) ? "4" : "1";
    if (run_one_vm(src, len, 0, 0, "1", 18u, &ref) != 0)
        return;
    if (run_one_vm(src, len, 1, 0, "1", 18u, &dut_trk) != 0)
        return;
    if (run_one_vm(src, len, 1, 1, pool_th, 18u, &dut_pool) != 0)
        return;
    if (ref.kind == 2 || dut_trk.kind == 2 || dut_pool.kind == 2)
        return;
    g_diff_compared++;
    if (ref.kind != dut_trk.kind || strcmp(ref.repr, dut_trk.repr) != 0) {
        fprintf(stderr,
                "DIFFERENTIAL MISMATCH (TRACKED)!\n--- SOURCE (%zuB) ---\n%.*s\n"
                "--- REF (JIT=0) ---\n[%d] %s\n--- DUT (JIT=1 T=1) ---\n[%d] %s\n",
                len, (int)len, src, ref.kind, ref.repr, dut_trk.kind, dut_trk.repr);
        abort();
    }
    if (ref.kind != dut_pool.kind || strcmp(ref.repr, dut_pool.repr) != 0) {
        fprintf(stderr,
                "DIFFERENTIAL MISMATCH (FAST_POOL T=%s)!\n--- SOURCE (%zuB) ---\n%.*s\n"
                "--- REF (JIT=0) ---\n[%d] %s\n--- DUT (JIT=1 POOL) ---\n[%d] %s\n",
                pool_th, len, (int)len, src, ref.kind, ref.repr, dut_pool.kind, dut_pool.repr);
        abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max_size, unsigned int seed);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *buf;
    if (size == 0 || size > 8192)
        return 0;
    buf = (char *)malloc(size + 1u);
    if (!buf)
        return 0;
    memcpy(buf, data, size);
    buf[size] = '\0';
    for (size_t i = 0; i < size; i++) {
        if (buf[i] == '\0')
            buf[i] = ' ';
    }
    check_differential(buf, size);
    free(buf);
    return 0;
}

static const char *const kJsTokens[] = {
    "0",
    "-0",
    "1",
    "-1",
    "2147483647",
    "-2147483648",
    "0.5",
    "NaN",
    "null",
    "true",
    "false",
    "undefined",
    "1n",
    "-1n",
    " + ",
    " - ",
    " * ",
    " | ",
    " ^ ",
    " >>> ",
    " === ",
    " !== ",
    "?.a",
    "[0]",
    ".x",
    "delete o.x;",
    "break;",
    "continue;",
    "Object.keys(o).length",
    ".replace(/a+/g,'b')",
    ".split(/[,;]/,2)",
    "new Proxy({}, {})",
};

static uint32_t xorshift32(uint32_t *state)
{
    uint32_t x = *state ? *state : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max_size, unsigned int seed)
{
    uint32_t rng = seed ? seed : 1u;
    if (size == 0 || max_size < 16)
        return size;
    uint32_t action = xorshift32(&rng) % 4u;
    if (action == 0 && size >= 4) {
        size_t pos = xorshift32(&rng) % size;
        const char *chars = "012379+-*^|&<>=";
        data[pos] = (uint8_t)chars[xorshift32(&rng) % strlen(chars)];
        return size;
    }
    if (action == 3 && size >= 12) {
        /* Delete a small slice to create new syntax/control-flow edges */
        size_t del_len = 1u + (xorshift32(&rng) % 6u);
        size_t pos = xorshift32(&rng) % (size - del_len);
        memmove(data + pos, data + pos + del_len, size - pos - del_len);
        return size - del_len;
    }
    const char *tok = kJsTokens[xorshift32(&rng) % (sizeof(kJsTokens) / sizeof(kJsTokens[0]))];
    size_t tlen = strlen(tok);
    if (size + tlen < max_size) {
        size_t pos = xorshift32(&rng) % (size + 1u);
        memmove(data + pos + tlen, data + pos, size - pos);
        memcpy(data + pos, tok, tlen);
        return size + tlen;
    }
    return size;
}

/* Seeded structured JS generator covering 10 tricky TJIT/RJIT/IC/GC edges */
static FUZZ_UNUSED void synthesize_program(uint32_t seed, char *out, size_t cap)
{
    uint32_t rng = seed * 2654435761u + 17u;
    static const char *const kOps[] = {"+", "-", "*", "|", "&", "^", ">>>", "<<", "==", "===", "<"};
    static const char *const kVals[] = {
        "0",     "-0",  "1",    "-1",    "2",    "7",         "0x7ffffffe", "-0x80000000", "1.5",
        "-2.25", "NaN", "true", "false", "null", "undefined", "'s'",        "'12'"};
    const char *op1 = kOps[xorshift32(&rng) % 11u];
    const char *op2 = kOps[xorshift32(&rng) % 11u];
    const char *v1 = kVals[xorshift32(&rng) % 17u];
    const char *v2 = kVals[xorshift32(&rng) % 17u];
    const char *v3 = kVals[xorshift32(&rng) % 17u];
    int n_iters = 8 + (int)(xorshift32(&rng) % 26u);
    uint32_t variant = seed % 11u;

    if (variant == 0) {
        /* Arithmetic + closure + polymorphic object IC */
        snprintf(out, cap,
                 "function leaf(a, b) { return (a %s b) %s (%s); }\n"
                 "function run() {\n"
                 "  let acc = %s;\n"
                 "  const arr = [{x:1,y:2}, {y:3,x:4,z:5}, {a:0,x:%s,y:%s}];\n"
                 "  for (let i = 0; i < %d; i++) {\n"
                 "    const o = arr[i %% 3];\n"
                 "    const fn = (k) => leaf(o.x, k);\n"
                 "    acc = leaf(acc, fn(i));\n"
                 "  }\n"
                 "  return String(acc) + ':' + (1 / acc === -Infinity);\n"
                 "}\n"
                 "run();\n",
                 op1, op2, v1, v2, v1, v3, n_iters);
    } else if (variant == 1) {
        /* Nested try/catch/finally + for-of break/throw materialization */
        int throw_at = (int)(xorshift32(&rng) % 8u);
        snprintf(out, cap,
                 "function f(a, stop) {\n"
                 "  let log = [];\n"
                 "  try {\n"
                 "    for (const x of a) {\n"
                 "      try {\n"
                 "        if (x === stop) throw new RangeError('t' + x);\n"
                 "        if (x === %d) break;\n"
                 "        log.push(x %s (%s));\n"
                 "      } finally {\n"
                 "        log.push('F' + x);\n"
                 "      }\n"
                 "    }\n"
                 "  } catch (e) {\n"
                 "    log.push(e.name + ':' + e.message);\n"
                 "  }\n"
                 "  return JSON.stringify(log);\n"
                 "}\n"
                 "let r = '';\n"
                 "for (let i = 0; i < %d; i++) r = f([0,1,2,3,4,5,6], i %% 7);\n"
                 "r;\n",
                 throw_at, op1, v1, n_iters);
    } else if (variant == 2) {
        /* Dual-field SRO destructuring + switch + prototype mutation */
        snprintf(out, cap,
                 "function P() {}\n"
                 "P.prototype.k = %s;\n"
                 "function pair(i) { return { u: i %s (%s), v: (i * 3) | 0 }; }\n"
                 "function step(n) {\n"
                 "  let out = [];\n"
                 "  const p = new P();\n"
                 "  for (let i = 0; i < n; i++) {\n"
                 "    if (i === (n >> 1)) P.prototype.k = %s;\n"
                 "    const { u, v } = pair(i);\n"
                 "    switch (i & 3) {\n"
                 "      case 0: out.push(u); break;\n"
                 "      case 1: out.push(v); break;\n"
                 "      default: out.push(p.k);\n"
                 "    }\n"
                 "  }\n"
                 "  return JSON.stringify(out);\n"
                 "}\n"
                 "let s = ''; for (let r = 0; r < 12; r++) s = step(%d);\n"
                 "s;\n",
                 v1, op1, v2, v3, n_iters);
    } else if (variant == 3) {
        /* BigInt arithmetic & comparison edge cases */
        int64_t b1 = (int64_t)(int32_t)xorshift32(&rng);
        int64_t b2 = (int64_t)(int32_t)(xorshift32(&rng) | 1u);
        snprintf(out, cap,
                 "function biWork(a, b, n) {\n"
                 "  let x = BigInt(a), y = BigInt(b) | 1n;\n"
                 "  for (let i = 0; i < n; i++) {\n"
                 "    x = (x * y + BigInt(i)) - (x / y);\n"
                 "    if ((x %% 3n) === 0n) x = -x;\n"
                 "  }\n"
                 "  return x.toString() + ':' + (x < y);\n"
                 "}\n"
                 "let last = '';\n"
                 "for (let k = 0; k < 15; k++) last = biWork(%" PRId64 ", %" PRId64 ", %d);\n"
                 "last;\n",
                 b1, b2, 8 + (n_iters % 12));
    } else if (variant == 4) {
        /* Generator + Async + Map iterator */
        snprintf(out, cap,
                 "function* g(n) {\n"
                 "  for (let i = 0; i < n; i++) yield (i %s (%s));\n"
                 "}\n"
                 "async function runAsync(n) {\n"
                 "  let acc = [];\n"
                 "  for (const v of g(n)) {\n"
                 "    acc.push(await Promise.resolve(v));\n"
                 "  }\n"
                 "  globalThis.__res = JSON.stringify(acc);\n"
                 "}\n"
                 "for (let k = 0; k < 12; k++) runAsync(%d);\n"
                 "globalThis.__res;\n",
                 op1, v1, 4 + (n_iters % 8));
    } else if (variant == 5) {
        /* Proxy getter mutating receiver shape mid-IC + under/over-arg calls */
        snprintf(out, cap,
                 "function callee(a, b, c) {\n"
                 "  return String(a) + '|' + String(b) + '|' + String(c);\n"
                 "}\n"
                 "function testProxy(n) {\n"
                 "  const target = { a: %s, b: %s };\n"
                 "  const px = new Proxy(target, {\n"
                 "    get(t, p) {\n"
                 "      if (p === 'a') t['dyn_' + n] = 1;\n"
                 "      return t[p];\n"
                 "    }\n"
                 "  });\n"
                 "  let r = '';\n"
                 "  for (let i = 0; i < n; i++) {\n"
                 "    r = (i & 1) ? callee(px.a) : callee(px.a, px.b, i, 'extra');\n"
                 "  }\n"
                 "  return r;\n"
                 "}\n"
                 "let out = ''; for (let k = 1; k <= 14; k++) out = testProxy(k);\n"
                 "out;\n",
                 v1, v2);
    } else if (variant == 6) {
        /* U63: 4-class polymorphic prototype-holder Call-IC + mid-loop prototype override */
        int flip = 3 + (n_iters >> 1);
        snprintf(
            out, cap,
            "class B { constructor(w) { this.w = w; } calc(x) { return (this.w %s x) %s (%s); } }\n"
            "class C1 extends B { constructor(w) { super(w); this.p1 = 1; } }\n"
            "class C2 extends B { constructor(w) { super(w); this.p2 = 2; this.q = 3; } }\n"
            "class C3 extends C1 { calc(x) { return String(this.w) + ':' + String(x); } }\n"
            "function runPic(n) {\n"
            "  const xs = [new B(2), new C1(5), new C2(9), new C3(4)];\n"
            "  let out = [];\n"
            "  for (let i = 0; i < n; i++) {\n"
            "    if (i === %d) B.prototype.calc = function(z) { return (this.w - z) | 0; };\n"
            "    out.push(xs[i & 3].calc(i));\n"
            "  }\n"
            "  return JSON.stringify(out);\n"
            "}\n"
            "runPic(%d);\n",
            op1, op2, v1, flip, n_iters);
    } else if (variant == 7) {
        /* U64: 6-RegExp 4-way RJIT cache churn + exec/test/replace/split + named groups & bt */
        uint32_t lim = 1u + (xorshift32(&rng) % 4u);
        snprintf(
            out, cap,
            "const rxs = [/^(?<h>[a-z]+)-(\\d+)$/, /(a+)+b/, /[0-9]+/y, /[,;|]+/, /\\s+/g, /([xy])\\1/];\n"
            "function lex(i) {\n"
            "  const s = 'ab-42 ; xx  aaab,cd|' + String(i);\n"
            "  const m = rxs[0].exec('tok-' + i);\n"
            "  const bt = rxs[1].test((i & 1) ? 'aaaaab' : 'aaaaac');\n"
            "  rxs[2].lastIndex = 3;\n"
            "  const st = rxs[2].test('id=987');\n"
            "  const cl = s.replace(rxs[4], '_');\n"
            "  const sp = cl.split(rxs[3], %u);\n"
            "  return (m ? m.groups.h + m[2] : '') + ':' + bt + st + ':' + sp.join('/') + ':' + rxs[5].test(cl);\n"
            "}\n"
            "let acc = ''; for (let i = 0; i < %d; i++) acc = lex(i);\n"
            "acc;\n",
            lim, n_iters);
    } else if (variant == 8) {
        /* U65: G1a+G1b+G2a + G7-4b sub-ctor + OP_put_loc8 (>=6 locals) + ext const mutation/getter */
        snprintf(
            out, cap,
            "let Cfg = { K: %s };\n"
            "class Sub { constructor(u) { this.u = u; this.tag = 'S'; } }\n"
            "class Node {\n"
            "  constructor(x) {\n"
            "    let l0=1,l1=2,l2=3,l3=4,l4=5,l5=6;\n"
            "    this.x = x; this.sum = (l0+l1+l2+l3+l4+l5) %s (%s);\n"
            "    this.arr = [x]; this.meta = { ok: !x };\n"
            "    this.sub = new Sub(x); this.k = Cfg.K;\n"
            "  }\n"
            "}\n"
            "class SubNode extends Node {}\n"
            "function build(n) {\n"
            "  let log = [];\n"
            "  for (let i = 0; i < n; i++) {\n"
            "    if (i === (n >> 1)) Cfg.K = %s;\n"
            "    if (i === n - 2) Object.defineProperty(Cfg, 'K', { get() { return 99; }, configurable: true });\n"
            "    const o = (i & 1) ? new Node(i) : new SubNode(i);\n"
            "    log.push(String(o.k) + ':' + Object.keys(o).length + ':' + o.sub.u);\n"
            "  }\n"
            "  return log.join(',');\n"
            "}\n"
            "build(%d);\n",
            v1, op1, v2, v3, n_iters);
    } else if (variant == 9) {
        /* Tier-2 DFG edge merge + int32 overflow bailout + fast/sparse array + HOF sort/map/reduce */
        int base_ov = (xorshift32(&rng) & 1u) ? 2147483640 : -2147483640;
        snprintf(out, cap,
                 "function hofAndDfg(n) {\n"
                 "  let v = %d;\n"
                 "  const a = [];\n"
                 "  for (let i = 0; i < n; i++) {\n"
                 "    v = (i & 1) ? (v + i) : (v - (i %s 3));\n"
                 "    a.push((i * 17) ^ 5);\n"
                 "  }\n"
                 "  a.sort((x, y) => (x | 0) - (y | 0));\n"
                 "  const s = a.map(x => x + 1).reduce((p, c) => p + c, 0);\n"
                 "  return String(v) + ':' + String(s) + ':' + a.length;\n"
                 "}\n"
                 "let r = ''; for (let k = 4; k < %d; k++) r = hofAndDfg(k);\n"
                 "r;\n",
                 base_ov, op1, 8 + (n_iters % 14));
    } else {
        /* Sloppy/strict elided arguments + fn.call/apply peeling + Object.prototype getter unwind */
        int flip_iter = 4 + (n_iters >> 1);
        snprintf(out, cap,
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
                 "function callLeaf(x, y) { return (this ? (this.k | 0) : 0) + ((x %s y) | 0); }\n"
                 "function runArgsCall(n) {\n"
                 "  const box = { k: 7 };\n"
                 "  let acc = '';\n"
                 "  try {\n"
                 "    for (let i = 0; i < n; i++) {\n"
                 "      if (i === %d) {\n"
                 "        Object.defineProperty(Object.prototype, '1', {\n"
                 "          configurable: true,\n"
                 "          get() {\n"
                 "            if (this && this.length === 1) { delete this[0]; return 55; }\n"
                 "            return 99;\n"
                 "          }\n"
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
                 "runArgsCall(%d);\n",
                 op1, flip_iter, 10 + (n_iters % 18));
    }
}

#ifdef QJS_LIBFUZZER
#if !defined(__clang__)
/* GCC -DQJS_LIBFUZZER=ON coverage-guided evolutionary driver using -fsanitize-coverage=trace-pc */
#define COV_MAP_SIZE 65536u
#define MAX_CORPUS 1024u
#define MAX_INPUT_LEN 4096u

static uint8_t g_trace_active = 0;
static uint8_t g_run_hits[COV_MAP_SIZE];
static uint8_t g_global_buckets[COV_MAP_SIZE];

void __sanitizer_cov_trace_pc(void)
{
    if (!g_trace_active)
        return;
#if defined(_MSC_VER) && !defined(__clang__)
    uintptr_t pc = (uintptr_t)_ReturnAddress();
#else
    uintptr_t pc = (uintptr_t)__builtin_return_address(0);
#endif
    uint32_t idx = (uint32_t)(((pc >> 2) ^ (pc >> 15) * 2654435761u) & (COV_MAP_SIZE - 1u));
    uint8_t h = g_run_hits[idx];
    if (h < 255u)
        g_run_hits[idx] = (uint8_t)(h + 1u);
}

static inline uint8_t hit_to_bucket(uint8_t h)
{
    if (h == 0)
        return 0;
    if (h == 1)
        return 1u << 0;
    if (h == 2)
        return 1u << 1;
    if (h == 3)
        return 1u << 2;
    if (h <= 7)
        return 1u << 3;
    if (h <= 15)
        return 1u << 4;
    if (h <= 31)
        return 1u << 5;
    if (h <= 127)
        return 1u << 6;
    return 1u << 7;
}

typedef struct CorpusItem {
    uint8_t *data;
    size_t len;
} CorpusItem;

static uint64_t monotonic_ms(void)
{
#if defined(_WIN32)
    LARGE_INTEGER freq, ctr;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&ctr);
    return (uint64_t)((ctr.QuadPart * 1000LL) / freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
#endif
}

int main(int argc, char **argv)
{
    int max_runs = 3000;
    uint32_t rng = 0x517cc1b7u;
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], "-runs=", 6) == 0) {
            int v = atoi(argv[i] + 6);
            if (v > 0)
                max_runs = v;
        } else if (strncmp(argv[i], "-seed=", 6) == 0) {
            uint32_t s = (uint32_t)strtoul(argv[i] + 6, NULL, 10);
            if (s != 0)
                rng = s;
        }
    }

    CorpusItem *corpus = (CorpusItem *)calloc(MAX_CORPUS, sizeof(CorpusItem));
    uint8_t *work = (uint8_t *)malloc(MAX_INPUT_LEN);
    if (!corpus || !work)
        abort();

    size_t corpus_cnt = 0;
    uint32_t total_edges = 0;
    uint32_t total_features = 0;
    uint64_t t0 = monotonic_ms();

    for (int run = 0; run < max_runs; run++) {
        size_t wlen = 0;
        if (run < 40 || corpus_cnt == 0) {
            synthesize_program((uint32_t)(run + 1), (char *)work, MAX_INPUT_LEN - 1u);
            wlen = strlen((const char *)work);
        } else {
            const CorpusItem *p1 = &corpus[xorshift32(&rng) % corpus_cnt];
            wlen = p1->len;
            memcpy(work, p1->data, wlen);
            /* Optional 2-parent splice crossover on 25% of runs */
            if (corpus_cnt >= 2 && (xorshift32(&rng) & 3u) == 0u) {
                const CorpusItem *p2 = &corpus[xorshift32(&rng) % corpus_cnt];
                if (wlen >= 8 && p2->len >= 8) {
                    size_t cut1 = xorshift32(&rng) % wlen;
                    size_t cut2 = xorshift32(&rng) % p2->len;
                    size_t tail = p2->len - cut2;
                    if (cut1 + tail < MAX_INPUT_LEN - 1u) {
                        memcpy(work + cut1, p2->data + cut2, tail);
                        wlen = cut1 + tail;
                    }
                }
            }
            int n_mut = 1 + (int)(xorshift32(&rng) % 3u);
            for (int m = 0; m < n_mut; m++)
                wlen = LLVMFuzzerCustomMutator(work, wlen, MAX_INPUT_LEN - 1u, xorshift32(&rng));
        }

        memset(g_run_hits, 0, sizeof(g_run_hits));
        g_trace_active = 1;
        LLVMFuzzerTestOneInput(work, wlen);
        g_trace_active = 0;

        int gained = 0;
        for (uint32_t idx = 0; idx < COV_MAP_SIZE; idx++) {
            uint8_t h = g_run_hits[idx];
            if (!h)
                continue;
            uint8_t b = hit_to_bucket(h);
            uint8_t prev = g_global_buckets[idx];
            if ((prev & b) == 0) {
                if (prev == 0)
                    total_edges++;
                g_global_buckets[idx] = (uint8_t)(prev | b);
                total_features++;
                gained = 1;
            }
        }

        if (gained) {
            size_t slot =
                (corpus_cnt < MAX_CORPUS) ? corpus_cnt++ : (xorshift32(&rng) % MAX_CORPUS);
            free(corpus[slot].data);
            corpus[slot].data = (uint8_t *)malloc(wlen + 1u);
            if (corpus[slot].data) {
                memcpy(corpus[slot].data, work, wlen);
                corpus[slot].data[wlen] = '\0';
                corpus[slot].len = wlen;
            }
        }

        if (((run + 1) % 500) == 0 || run + 1 == max_runs) {
            uint64_t dt = monotonic_ms() - t0;
            uint64_t eps = dt > 0 ? ((uint64_t)(run + 1) * 1000ULL) / dt : (uint64_t)(run + 1);
            printf("#%d\tcov: %u ft: %u corp: %zu diff_cmp: %" PRIu64 " exec/s: %" PRIu64 "\n",
                   run + 1, total_edges, total_features, corpus_cnt, g_diff_compared, eps);
            fflush(stdout);
        }
    }

    for (size_t i = 0; i < corpus_cnt; i++)
        free(corpus[i].data);
    free(corpus);
    free(work);

    printf(
        "QJS_LIBFUZZER_COV_PASS runs=%d cov_edges=%u features=%u corpus=%zu diff_compared=%" PRIu64
        "\n",
        max_runs, total_edges, total_features, corpus_cnt, g_diff_compared);
    return 0;
}
#endif /* !__clang__ */
#else  /* !QJS_LIBFUZZER */

/* ---- Deterministic JSInterruptHandler + Cross-Context JIT/RJIT Reentry + GC Finalizer Sweep ---- */
typedef struct IrqReentryState {
    JSRuntime *rt;
    JSContext *reentry_ctx;
    JSValue reentry_fn;
    uint32_t ticks;
    uint32_t trip_at;
    uint32_t reentries;
    uint32_t finalizer_reentries;
    uint32_t born_tokens;
    uint32_t finalized_tokens;
    int in_reentry;
    int tripped;
    int teardown;
} IrqReentryState;

static JSClassID g_irq_token_class_id = 0;
static IrqReentryState *g_irq_active_st = NULL;

static void irq_token_finalizer(JSRuntime *rt, JSValue val)
{
    (void)rt;
    (void)val;
    IrqReentryState *st = g_irq_active_st;
    if (!st)
        return;
    st->finalized_tokens++;
    if (!st->teardown && st->reentry_ctx && JS_IsObject(st->reentry_fn)) {
        int prev = st->in_reentry;
        st->in_reentry = 1;
        JSValue rv = JS_Call(st->reentry_ctx, st->reentry_fn, JS_UNDEFINED, 0, NULL);
        int32_t iv = 0;
        if (JS_IsException(rv) || JS_ToInt32(st->reentry_ctx, &iv, rv) != 0 || iv != 777) {
            fprintf(stderr, "IRQ_FINALIZER_REENTRY_FAIL iv=%" PRId32 "\n", iv);
            abort();
        }
        JS_FreeValue(st->reentry_ctx, rv);
        st->finalizer_reentries++;
        st->in_reentry = prev;
    }
}

static JSValue js_make_irq_token(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    JSValue obj = JS_NewObjectClass(ctx, g_irq_token_class_id);
    if (!JS_IsException(obj) && g_irq_active_st)
        g_irq_active_st->born_tokens++;
    return obj;
}

static int irq_reentrant_cb(JSContext *ic_ctx, void *opaque)
{
    (void)ic_ctx;
    IrqReentryState *st = (IrqReentryState *)opaque;
    if (st->in_reentry || st->teardown)
        return 0;
    st->ticks++;
    st->in_reentry = 1;

    /* 1. Re-enter sibling JSContext sharing the same JSRuntime & TJitRuntime/RJitGlobal,
     *    exercising U65 constructors, U63 proto PIC, U64 8-regex cache churn, and Array.sort! */
    JSValue rv = JS_Call(st->reentry_ctx, st->reentry_fn, JS_UNDEFINED, 0, NULL);
    int32_t iv = 0;
    if (JS_IsException(rv) || JS_ToInt32(st->reentry_ctx, &iv, rv) != 0 || iv != 777) {
        fprintf(stderr, "IRQ_HANDLER_REENTRY_FAIL tick=%u iv=%" PRId32 "\n", st->ticks, iv);
        abort();
    }
    JS_FreeValue(st->reentry_ctx, rv);
    st->reentries++;

    /* 2. Force full mark-and-sweep GC (and token finalizer reentry) while outer JIT/RJIT frames
     *    and pooled values are suspended mid-execution on the C stack! */
    JS_RunGC(st->rt);

    st->in_reentry = 0;
    if (st->trip_at > 0 && st->ticks >= st->trip_at) {
        st->tripped = 1;
        return 1;
    }
    return 0;
}

static int run_interrupt_reentry_case(const char *name, const char *setup_src, const char *loop_src,
                                      const char *verify_src, int32_t expected, int use_fast_pool)
{
    static const char *const kSiblingReentrySrc =
        "let RCfg = { K: 19 };\n"
        "class RBase { m(v) { return (v + this.k) | 0; } }\n"
        "class RSub extends RBase { constructor(a) { super(); this.a = a; this.b = [a]; this.k = RCfg.K; } }\n"
        "const rPool = [/a+b/g, /c+d/g, /e+f/g, /g+h/g, /i+j/g, /k+l/g, /\\s+/g, /[,;]/];\n"
        "(function reenterStep() {\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 8; i++) {\n"
        "    const o = new RSub(i);\n"
        "    const s = 'aaab cccd  eeef;gggh,iiij kkkl'.replace(rPool[i & 6], 'X');\n"
        "    acc += o.m(i) + s.split(rPool[7]).length;\n"
        "  }\n"
        "  const arr = [5, 1, 4, 2, 3]; arr.sort((x, y) => x - y);\n"
        "  return (acc > 0 && arr[0] === 1 && arr[4] === 5) ? 777 : -1;\n"
        "})";

    static const uint32_t kTripSchedule[] = {0u, 1u, 2u, 4u};

    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);

    for (size_t ti = 0; ti < sizeof(kTripSchedule) / sizeof(kTripSchedule[0]); ti++) {
        uint32_t trip_at = kTripSchedule[ti];
        LeakTracker trk = {0, 0, 0};
        JSRuntime *rt = use_fast_pool ? JS_NewRuntime() : JS_NewRuntime2(&g_trk_mf, &trk);
        if (!rt)
            return 1;
        JS_SetMaxStackSize(rt, 1024u * 1024u);

        if (g_irq_token_class_id == 0)
            JS_NewClassID(rt, &g_irq_token_class_id);
        JSClassDef cdef;
        memset(&cdef, 0, sizeof(cdef));
        cdef.class_name = "IrqToken";
        cdef.finalizer = irq_token_finalizer;
        if (JS_NewClass(rt, g_irq_token_class_id, &cdef) != 0)
            abort();

        JSContext *ctx = JS_NewContext(rt);
        JSContext *rctx = JS_NewContext(rt);
        if (!ctx || !rctx)
            abort();

        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__mkTok", JS_NewCFunction(ctx, js_make_irq_token, "__mkTok", 0));
        JS_FreeValue(ctx, g);

        JSValue rfn = JS_Eval(rctx, kSiblingReentrySrc, strlen(kSiblingReentrySrc),
                              "irq_sibling.js", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(rfn))
            abort();

        IrqReentryState st;
        memset(&st, 0, sizeof(st));
        st.rt = rt;
        st.reentry_ctx = rctx;
        st.reentry_fn = rfn;
        st.trip_at = trip_at;
        g_irq_active_st = &st;

        JSValue sv = JS_Eval(ctx, setup_src, strlen(setup_src), name, JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(sv)) {
            fprintf(stderr, "IRQ_SETUP_FAIL [%s]\n", name);
            abort();
        }
        JS_FreeValue(ctx, sv);

        JS_SetInterruptHandler(rt, irq_reentrant_cb, &st);
        const char *run_code = (trip_at == 0u) ? verify_src : loop_src;
        JSValue rv = JS_Eval(ctx, run_code, strlen(run_code), name, JS_EVAL_TYPE_GLOBAL);
        JS_SetInterruptHandler(rt, NULL, NULL);

        if (trip_at == 0u) {
            /* Pass-through reentry + mid-flight GC mode: must complete with exact expected value! */
            int32_t got = 0;
            if (JS_IsException(rv) || JS_ToInt32(ctx, &got, rv) != 0 || got != expected ||
                st.ticks == 0) {
                fprintf(stderr,
                        "IRQ_PASSTHROUGH_FAIL [%s pool=%d] got=%" PRId32 " expected=%" PRId32
                        " ticks=%u\n",
                        name, use_fast_pool, got, expected, st.ticks);
                abort();
            }
            JS_FreeValue(ctx, rv);
        } else {
            /* Step-abort mode: must raise uncatchable interrupt error, NOT be swallowed by catch,
             * and cleanly recover on the SAME JSContext afterwards! */
            if (!JS_IsException(rv) || !st.tripped) {
                fprintf(stderr, "IRQ_ABORT_NOT_TRIPPED [%s pool=%d trip_at=%u ticks=%u]\n", name,
                        use_fast_pool, trip_at, st.ticks);
                abort();
            }
            JS_FreeValue(ctx, JS_GetException(ctx));
            JS_ResetUncatchableError(ctx);

            JSValue g2 = JS_GetGlobalObject(ctx);
            JSValue sw = JS_GetPropertyStr(ctx, g2, "__swallowed");
            int32_t sw_i = 0;
            (void)JS_ToInt32(ctx, &sw_i, sw);
            JS_FreeValue(ctx, sw);
            JS_FreeValue(ctx, g2);
            if (sw_i != 0) {
                fprintf(stderr, "IRQ_SWALLOWED_BY_CATCH [%s pool=%d trip_at=%u]\n", name,
                        use_fast_pool, trip_at);
                abort();
            }

            /* Same-context post-interrupt recovery verification */
            JSValue rec = JS_Eval(ctx, verify_src, strlen(verify_src), name, JS_EVAL_TYPE_GLOBAL);
            int32_t got = 0;
            if (JS_IsException(rec) || JS_ToInt32(ctx, &got, rec) != 0 || got != expected) {
                fprintf(stderr,
                        "IRQ_RECOVERY_FAIL [%s pool=%d trip_at=%u] got=%" PRId32
                        " expected=%" PRId32 "\n",
                        name, use_fast_pool, trip_at, got, expected);
                abort();
            }
            JS_FreeValue(ctx, rec);
        }

        /* Run GC while reentry_ctx is still alive so any remaining IrqToken finalizers re-enter cleanly */
        JS_RunGC(rt);
        st.teardown = 1;
        JS_FreeValue(rctx, rfn);
        st.reentry_fn = JS_UNDEFINED;
        st.reentry_ctx = NULL;
        JS_FreeContext(rctx);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        g_irq_active_st = NULL;
        JS_FreeRuntime(rt);

        if (st.born_tokens != st.finalized_tokens) {
            fprintf(stderr, "IRQ_TOKEN_FINALIZER_MISMATCH [%s] born=%u finalized=%u\n", name,
                    st.born_tokens, st.finalized_tokens);
            abort();
        }
        if (!use_fast_pool && (trk.live_blocks != 0 || trk.live_bytes != 0)) {
            fprintf(stderr, "IRQ_LEAK [%s trip=%u] blocks=%zu bytes=%zu\n", name, trip_at,
                    trk.live_blocks, trk.live_bytes);
            abort();
        }
    }
    return 0;
}

static int run_all_interrupt_reentry_sweeps(void)
{
    static const struct {
        const char *name;
        const char *setup_src;
        const char *loop_src;
        const char *verify_src;
    } kIrqSuites[] = {
        {
            "irq_t2_dfg_osr_try_finally",
            "globalThis.__swallowed = 0; globalThis.__fin = 0;\n"
            "function dfgRun(n) {\n"
            "  let s = 0; const arr = [{x:3,y:1}, {y:2,x:5,z:9}];\n"
            "  for (let i = 0; i < n; i++) {\n"
            "    if ((i & 255) === 0) __mkTok();\n"
            "    const o = arr[i & 1];\n"
            "    s = (s + ((o.x * 3) ^ (i & 15))) | 0;\n"
            "  }\n"
            "  return s;\n"
            "}\n",
            "try { dfgRun(100000000); } catch (e) { globalThis.__swallowed = 1; } finally { globalThis.__fin++; }",
            "dfgRun(24000);",
        },
        {
            "irq_u63_poly_proto_call_ic",
            "globalThis.__swallowed = 0;\n"
            "class P0 { constructor(v) { this.v = v; } step(i) { return (this.v + (i & 7)) | 0; } }\n"
            "class P1 extends P0 { constructor(v) { super(v); this.a = 1; } }\n"
            "class P2 extends P0 { constructor(v) { super(v); this.a = 1; this.b = 2; } }\n"
            "class P3 extends P1 { step(i) { return (this.v * 2 + (i & 3)) | 0; } }\n"
            "const pInst = [new P0(2), new P1(4), new P2(6), new P3(3)];\n"
            "function picLoop(n) {\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < n; i++) {\n"
            "    if ((i & 255) === 0) __mkTok();\n"
            "    acc = (acc + pInst[i & 3].step(i)) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "}\n",
            "try { picLoop(100000000); } catch (e) { globalThis.__swallowed = 1; }",
            "picLoop(24000);",
        },
        {
            "irq_u64_rjit_bt_replace_split",
            "globalThis.__swallowed = 0;\n"
            "const btRe = /(a+)+b/g, wsRe = /\\s+/g, spRe = /[,;|]/;\n"
            "function rxLoop(n, heavyBt) {\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < n; i++) {\n"
            "    if ((i & 63) === 0) __mkTok();\n"
            "    if (heavyBt) btRe.test('aaaaaaaaaaaaaaaaaaaaaaaaaac');\n"
            "    const c = 'aaab  aaab;cc,dd|ee'.replace(btRe, 'Z').replace(wsRe, '_');\n"
            "    acc = (acc + c.split(spRe).length) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "}\n",
            "try { rxLoop(10000000, true); } catch (e) { globalThis.__swallowed = 1; }",
            "rxLoop(14000, false);",
        },
        {
            "irq_u65_ctor_ext_subctor",
            "globalThis.__swallowed = 0;\n"
            "let ExtC = { V: 7 };\n"
            "class Leaf { constructor(z) { this.z = z; } }\n"
            "class FullC {\n"
            "  constructor(i) {\n"
            "    let a=1,b=2,c=3,d=4,e=5,f=6;\n"
            "    this.i = i; this.s = a+b+c+d+e+f; this.arr = [i];\n"
            "    this.lf = new Leaf(i); this.ev = ExtC.V;\n"
            "  }\n"
            "}\n"
            "class FullSub extends FullC {}\n"
            "function ctorLoop(n) {\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < n; i++) {\n"
            "    if ((i & 127) === 0) __mkTok();\n"
            "    const o = (i & 1) ? new FullC(i) : new FullSub(i);\n"
            "    acc = (acc + o.ev + o.s + (o.lf.z & 15)) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "}\n",
            "try { ctorLoop(100000000); } catch (e) { globalThis.__swallowed = 1; }",
            "ctorLoop(16000);",
        },
        {
            "irq_hof_sort_map_reduce",
            "globalThis.__swallowed = 0;\n"
            "function hofLoop(rounds) {\n"
            "  let total = 0;\n"
            "  const base = []; for (let i = 0; i < 600; i++) base.push((i * 73) & 511);\n"
            "  for (let r = 0; r < rounds; r++) {\n"
            "    __mkTok();\n"
            "    const cp = base.map(x => (x ^ (r & 15)));\n"
            "    cp.sort((a, b) => a - b);\n"
            "    total = (total + cp.reduce((p, c) => (p + c) | 0, 0)) | 0;\n"
            "  }\n"
            "  return total;\n"
            "}\n",
            "try { hofLoop(1000000); } catch (e) { globalThis.__swallowed = 1; }",
            "hofLoop(32);",
        },
        {
            "irq_generator_coro_yield",
            "globalThis.__swallowed = 0;\n"
            "function* coroGen(n) {\n"
            "  for (let i = 1; i <= n; i++) {\n"
            "    if ((i & 255) === 0) __mkTok();\n"
            "    if ((i & 63) === 0) yield i;\n"
            "  }\n"
            "}\n"
            "function drainCoro(n) {\n"
            "  let s = 0;\n"
            "  for (const v of coroGen(n)) s = (s + v) | 0;\n"
            "  return s;\n"
            "}\n",
            "try { drainCoro(100000000); } catch (e) { globalThis.__swallowed = 1; }",
            "drainCoro(26000);",
        },
    };

    for (size_t i = 0; i < sizeof(kIrqSuites) / sizeof(kIrqSuites[0]); i++) {
        /* Compute exact reference value on pure interpreter first */
        setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt0 = JS_NewRuntime();
        JSContext *ctx0 = JS_NewContext(rt0);
        if (g_irq_token_class_id == 0)
            JS_NewClassID(rt0, &g_irq_token_class_id);
        JSClassDef cdef0;
        memset(&cdef0, 0, sizeof(cdef0));
        cdef0.class_name = "IrqToken";
        JS_NewClass(rt0, g_irq_token_class_id, &cdef0);
        JSValue g0 = JS_GetGlobalObject(ctx0);
        JS_SetPropertyStr(ctx0, g0, "__mkTok",
                          JS_NewCFunction(ctx0, js_make_irq_token, "__mkTok", 0));
        JS_FreeValue(ctx0, g0);

        JSValue sv = JS_Eval(ctx0, kIrqSuites[i].setup_src, strlen(kIrqSuites[i].setup_src),
                             kIrqSuites[i].name, JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx0, sv);
        JSValue rv = JS_Eval(ctx0, kIrqSuites[i].verify_src, strlen(kIrqSuites[i].verify_src),
                             kIrqSuites[i].name, JS_EVAL_TYPE_GLOBAL);
        int32_t ref_val = 0;
        if (JS_IsException(rv) || JS_ToInt32(ctx0, &ref_val, rv) != 0)
            abort();
        JS_FreeValue(ctx0, rv);
        JS_FreeContext(ctx0);
        JS_FreeRuntime(rt0);

        if (run_interrupt_reentry_case(kIrqSuites[i].name, kIrqSuites[i].setup_src,
                                       kIrqSuites[i].loop_src, kIrqSuites[i].verify_src, ref_val,
                                       0) != 0)
            return 1;
        if (run_interrupt_reentry_case(kIrqSuites[i].name, kIrqSuites[i].setup_src,
                                       kIrqSuites[i].loop_src, kIrqSuites[i].verify_src, ref_val,
                                       1) != 0)
            return 1;
    }
    return 0;
}

/* ---- Monotonic JS_SetMemoryLimit OOM Fault-Injection Sweep ---- */
static int run_oom_sweep_workload(const char *name, const char *src, int32_t expected)
{
    size_t src_len = strlen(src);
    size_t limit;
    int succeeded = 0;
    int oom_trials = 0;

    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);

    size_t base_bytes = 0;
    {
        JSRuntime *rt0 = JS_NewRuntime();
        JSContext *ctx0 = JS_NewContext(rt0);
        JSMemoryUsage mu0;
        JS_ComputeMemoryUsage(rt0, &mu0);
        base_bytes = (size_t)mu0.malloc_size;
        JS_FreeContext(ctx0);
        JS_FreeRuntime(rt0);
    }

    for (limit = base_bytes + 512u; limit <= base_bytes + 512u * 1024u;
         limit += (oom_trials < 24 ? 512u : 4096u)) {
        LeakTracker oom_trk = {0, 0, 0};
        JSRuntime *rt = JS_NewRuntime2(&g_trk_mf, &oom_trk);
        JSContext *ctx = JS_NewContext(rt);
        if (!ctx) {
            JS_FreeRuntime(rt);
            continue;
        }
        JS_SetMemoryLimit(rt, limit);
        oom_trials++;

        JSValue val = JS_Eval(ctx, src, src_len, name, JS_EVAL_TYPE_GLOBAL);
        int job_failed = 0;
        if (!JS_IsException(val)) {
            for (;;) {
                JSContext *jctx = NULL;
                int jrc = JS_ExecutePendingJob(rt, &jctx);
                if (jrc == 0)
                    break;
                if (jrc < 0) {
                    if (jctx)
                        JS_FreeValue(jctx, JS_GetException(jctx));
                    job_failed = 1;
                    break;
                }
            }
        }
        if (JS_IsException(val) || job_failed) {
            if (JS_IsException(val))
                JS_FreeValue(ctx, JS_GetException(ctx));
            else
                JS_FreeValue(ctx, val);
        } else {
            int32_t got = 0;
            JS_SetMemoryLimit(rt, 0);
            oom_trk.byte_limit = 0;
            if (JS_ToInt32(ctx, &got, val) != 0 || got != expected) {
                fprintf(stderr,
                        "OOM_SWEEP [%s] wrong value at limit=%zu: got=%" PRId32 " expected=%" PRId32
                        "\n",
                        name, limit, got, expected);
                JS_FreeValue(ctx, val);
                JS_FreeContext(ctx);
                JS_FreeRuntime(rt);
                return 1;
            }
            JS_FreeValue(ctx, val);
            succeeded = 1;
        }

        JS_SetMemoryLimit(rt, 0);
        oom_trk.byte_limit = 0;
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (oom_trk.live_blocks != 0 || oom_trk.live_bytes != 0) {
            fprintf(stderr, "OOM_SWEEP [%s] leaked blocks=%zu bytes=%zu at limit=%zu\n", name,
                    oom_trk.live_blocks, oom_trk.live_bytes, limit);
            return 1;
        }
        if (succeeded && oom_trials >= 6)
            break;
    }

    if (!succeeded) {
        fprintf(stderr, "OOM_SWEEP [%s] never succeeded up to cap!\n", name);
        return 1;
    }
    return 0;
}

static int run_all_oom_sweeps(void)
{
    static const struct {
        const char *name;
        const char *src;
        int32_t expected;
    } kCases[] = {
        {"oom_t1_t2_compile",
         "function hot(n) { let s = 0; for (let i = 0; i < n; i++) s += (i * 3) ^ 1; return s; }\n"
         "let r = 0; for (let k = 0; k < 25; k++) r = hot(30); r;\n",
         1305},
        {"oom_pic_transitions",
         "function mk(i) { const o = {}; o.a = i; o.b = i + 1; o['k' + (i & 3)] = i; return o.a + o.b; }\n"
         "let s = 0; for (let i = 0; i < 40; i++) s += mk(i); s;\n",
         1600},
        {"oom_inliner_sro",
         "function step(x) { return { p: x + 2, q: x * 2 }; }\n"
         "function outer(n) { let s = 0; for (let i = 0; i < n; i++) { const { p, q } = step(i); s += p + q; } return s; }\n"
         "let v = 0; for (let k = 0; k < 20; k++) v = outer(20); v;\n",
         610},
        {"oom_fast_arr_iter_bailout",
         "function iterWork(a) { let s = 0; try { for (const x of a) { if (x === 9) throw new Error('x'); s += x; } } catch (e) { s += 100; } return s; }\n"
         "let v = 0; for (let k = 0; k < 20; k++) v = iterWork([1,2,3,4,9,5]); v;\n",
         110},
        {"oom_generator_coro",
         "function* gen(n) { for (let i = 1; i <= n; i++) yield i * 2; }\n"
         "let s = 0; for (let k = 0; k < 15; k++) { s = 0; for (const v of gen(8)) s += v; } s;\n",
         72},
        {"oom_async_await",
         "globalThis.__ar = 0;\n"
         "async function af(n) { let s = 0; for (let i = 1; i <= n; i++) s += await Promise.resolve(i); globalThis.__ar = s; }\n"
         "for (let k = 0; k < 10; k++) af(10);\n"
         "42;\n",
         42},
        {"oom_json_fast",
         "let ok = 0;\n"
         "for (let i = 0; i < 20; i++) {\n"
         "  const s = JSON.stringify({ id: i, list: [1, 'two', true, null] });\n"
         "  const o = JSON.parse(s);\n"
         "  if (o.id === i && o.list.length === 4) ok++;\n"
         "}\n"
         "ok;\n",
         20},
        {"oom_bigint_divrem",
         "function bi(n) { let x = 12345678901234567890123456789n; for (let i = 1; i <= n; i++) x = (x * 17n + BigInt(i)) % 1000000007n; return Number(x % 1000n); }\n"
         "let r = 0; for (let k = 0; k < 15; k++) r = bi(12); r;\n",
         122},
        {"oom_u63_u65_ctor_ext_re_pic",
         "class EC {} EC.C = 4; class T { constructor() { this.s = 1; } } class L { constructor(x) { this.x = x; this.a = []; this.m = { k: 1 }; this.t = new T(); this.c = EC.C; } setX(v) { this.x = v; } } class L2 extends L {}\n"
         "function work(i) { const o = (i & 1) ? new L(i) : new L2(i); o.setX(i + 1); const p = ('a;b; c').replace(/\\s+/g, '').split(/;/); return o.x + o.c + o.t.s + p.length; }\n"
         "let s = 0; for (let i = 0; i < 36; i++) s += work(i); s;\n",
         954},
    };

    for (size_t i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) {
        setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSValue rv =
            JS_Eval(ctx, kCases[i].src, strlen(kCases[i].src), kCases[i].name, JS_EVAL_TYPE_GLOBAL);
        int32_t ref_val = 0;
        (void)JS_ToInt32(ctx, &ref_val, rv);
        JS_FreeValue(ctx, rv);
        for (;;) {
            JSContext *jctx = NULL;
            if (JS_ExecutePendingJob(rt, &jctx) <= 0)
                break;
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);

        if (run_oom_sweep_workload(kCases[i].name, kCases[i].src, ref_val) != 0)
            return 1;
    }
    return 0;
}

static int run_cross_realm_and_qbc_diff_check(void)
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
        "for (let k = 0; k < 24; k++) total = (total + qbcWork(20)) | 0;\n"
        "total;\n";
    char results[2][256];

    for (int mode = 0; mode < 2; mode++) {
        LeakTracker trk = {0, 0, 0};
        setenv("QJS_BASELINE_JIT", mode ? "1" : "0", 1);
        setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);
        JSRuntime *rt = JS_NewRuntime2(&g_trk_mf, &trk);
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
        /* 1. Cross-realm Object.prototype pollution parity */
        JSValue r0 = JS_Eval(ctx_a, kRealmSrc, strlen(kRealmSrc), "<realm_a>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r0)) {
            JS_FreeValue(ctx_a, JS_GetException(ctx_a));
            JS_FreeContext(ctx_b);
            JS_FreeContext(ctx_a);
            JS_FreeRuntime(rt);
            return 1;
        }
        JS_FreeValue(ctx_a, r0);
        JSValue warm = JS_Eval(ctx_a, "runProbe(20)", 12, "<warm_a>", JS_EVAL_TYPE_GLOBAL);
        const char *ws = JS_ToCString(ctx_a, warm);
        char wcopy[64];
        snprintf(wcopy, sizeof(wcopy), "%s", ws ? ws : "?");
        if (ws)
            JS_FreeCString(ctx_a, ws);
        JS_FreeValue(ctx_a, warm);

        JSValue pb = JS_Eval(
            ctx_b,
            "Object.defineProperty(Object.prototype, '1', { configurable: true, get() { return 88; } });",
            91, "<pollute_b>", JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx_b, pb);
        JSValue after_b = JS_Eval(ctx_a, "runProbe(10)", 12, "<after_b>", JS_EVAL_TYPE_GLOBAL);
        const char *ab = JS_ToCString(ctx_a, after_b);
        char abcopy[64];
        snprintf(abcopy, sizeof(abcopy), "%s", ab ? ab : "?");
        if (ab)
            JS_FreeCString(ctx_a, ab);
        JS_FreeValue(ctx_a, after_b);

        JSValue pa = JS_Eval(
            ctx_a,
            "Object.defineProperty(Object.prototype, '1', { configurable: true, get() { return 77; } });",
            91, "<pollute_a>", JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx_a, pa);
        JSValue after_a = JS_Eval(ctx_a, "runProbe(10)", 12, "<after_a>", JS_EVAL_TYPE_GLOBAL);
        const char *aa = JS_ToCString(ctx_a, after_a);
        char aacopy[64];
        snprintf(aacopy, sizeof(aacopy), "%s", aa ? aa : "?");
        if (aa)
            JS_FreeCString(ctx_a, aa);
        JS_FreeValue(ctx_a, after_a);

        /* 2. QBC v2 lazy roundtrip -> JIT execution parity */
        JSValue comp = JS_Eval(ctx_a, kQbcSrc, strlen(kQbcSrc), "<qbc_src>",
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
        snprintf(results[mode], sizeof(results[mode]), "%s|%s|%s|qbc=%" PRId32, wcopy, abcopy,
                 aacopy, qbc_res);

        JS_FreeContext(ctx_b);
        JS_FreeContext(ctx_a);
        JS_RunGC(rt);
        JS_FreeRuntime(rt);
        if (trk.live_blocks != 0 || trk.live_bytes != 0) {
            fprintf(stderr, "CROSS_REALM_QBC_LEAK mode=%d blocks=%zu bytes=%zu\n", mode,
                    trk.live_blocks, trk.live_bytes);
            return 1;
        }
    }
    if (strcmp(results[0], results[1]) != 0) {
        fprintf(stderr, "CROSS_REALM_QBC_MISMATCH T0=%s JIT=%s\n", results[0], results[1]);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    int count = 300;
    if (argc >= 2) {
        int v = atoi(argv[1]);
        if (v > 0 && v <= 1000000)
            count = v;
    }

    char prog[4096];
    for (int i = 0; i < count; i++) {
        synthesize_program((uint32_t)(i + 1), prog, sizeof(prog));
        check_differential(prog, strlen(prog));

        /* Exercise custom token mutator on half of synthesized seeds */
        if ((i & 1) == 1) {
            size_t mlen = strlen(prog);
            mlen = LLVMFuzzerCustomMutator((uint8_t *)prog, mlen, sizeof(prog) - 1u,
                                           (unsigned int)(i * 977u + 3u));
            prog[mlen] = '\0';
            check_differential(prog, mlen);
        }
    }

    if (run_cross_realm_and_qbc_diff_check() != 0)
        return 1;

    if (run_all_interrupt_reentry_sweeps() != 0)
        return 1;

    if (run_all_oom_sweeps() != 0)
        return 1;

    printf("TJIT_FUZZ_DIFF_AND_OOM_PASS seeds=%d programs=%" PRIu64 " compared=%" PRIu64
           " irq_suites=6 oom_suites=9\n",
           count, g_diff_inputs, g_diff_compared);
    return 0;
}
#endif /* QJS_LIBFUZZER */
