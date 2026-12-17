/* LibFuzzer + standalone structured GC-graph fuzzer targeting Hybrid GC,
 * JSArena manual poisoning, Property IC pruning, WeakRef/FinalizationRegistry,
 * Proxy, closure cycles, and suspended/abandoned generators.
 *
 * Uses public quickjs.h + quickjs-turbo.h APIs only. Enforces:
 *   - Explicit host step budget: MAX_HOST_STEPS = 1000 operations per input
 *   - Strict per-runtime memory limit: 8 MiB
 *   - Cooperative JS interrupt handler + exact live == 0 && bytes == 0 teardown.
 * MIT. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"

#include "../native_oom_allocator.h"
#include "../stability/stability_check.h"

#define FUZZ_GC_MAX_HOST_STEPS 1000u
#define FUZZ_GC_MEM_LIMIT_BYTES (8u * 1024u * 1024u)
#define FUZZ_GC_SLOTS 16u

static int fuzz_gc_interrupt(JSContext *ctx, void *opaque)
{
    uint32_t *ticks = (uint32_t *)opaque;
    (void)ctx;
    return ++(*ticks) > 256u;
}

static void clear_exc(JSContext *ctx, JSValue v)
{
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        JS_FreeValue(ctx, e);
    }
    JS_FreeValue(ctx, v);
}

static const char *k_gc_harness_js =
    "const slots = new Array(16).fill(null);\n"
    "const wrs = new Array(8).fill(null);\n"
    "const fr = new FinalizationRegistry((tag) => { void tag; });\n"
    "const keys = ['a', 'b', 'c', 'd', 'p0', 'p1', 'k_long_key_name', '0'];\n"
    "function makeGen(seed) {\n"
    "  let acc = { v: seed };\n"
    "  return (function* () {\n"
    "    let local = { peer: acc, n: seed };\n"
    "    acc.peer = local;\n"
    "    yield local.n;\n"
    "    yield local.peer.v;\n"
    "  })();\n"
    "}\n"
    "function stepOp(op, a, b) {\n"
    "  const sA = a & 15, sB = b & 15, k = keys[b & 7], kind = op & 15;\n"
    "  let effected = 1;\n"
    "  switch (kind) {\n"
    "    case 0: { const o = Object.create(null); o[k] = a; slots[sA] = o; break; }\n"
    "    case 1: { const o = { a: sA, b: sB }; o[k] = 's_' + a + '_' + b; slots[sA] = o; break; }\n"
    "    case 2: { const x = { id: a }, y = { id: b, next: x }; x.next = y; slots[sA] = x; break; }\n"
    "    case 3: {\n"
    "      const x = { n: 1 }, y = { n: 2, p: x }, z = { n: 3, p: y };\n"
    "      x.p = z; slots[sA] = x; slots[sB] = y; break;\n"
    "    }\n"
    "    case 4: {\n"
    "      let captured = { v: a };\n"
    "      const fn = () => { captured.v = (captured.v + 1) | 0; return captured.v; };\n"
    "      captured.fn = fn; slots[sA] = fn; break;\n"
    "    }\n"
    "    case 5: {\n"
    "      const g = makeGen(a); g.next(); slots[sA] = g; break;\n"
    "    }\n"
    "    case 6: {\n"
    "      const target = slots[sB] && typeof slots[sB] === 'object' ? slots[sB] : { t: a };\n"
    "      slots[sA] = new Proxy(target, { get(t, p) { return p in t ? t[p] : a; } });\n"
    "      break;\n"
    "    }\n"
    "    case 7: {\n"
    "      const obj = slots[sA];\n"
    "      if (obj && typeof obj === 'object') {\n"
    "        wrs[b & 7] = new WeakRef(obj);\n"
    "        fr.register(obj, a);\n"
    "      } else {\n"
    "        effected = 0;\n"
    "      }\n"
    "      break;\n"
    "    }\n"
    "    case 8: {\n"
    "      const w = wrs[a & 7];\n"
    "      if (w) { const d = w.deref(); if (d && typeof d === 'object') void d[k]; }\n"
    "      else { effected = 0; }\n"
    "      break;\n"
    "    }\n"
    "    case 9: {\n"
    "      const obj = slots[sA];\n"
    "      if (obj && typeof obj === 'object') {\n"
    "        obj[k] = slots[sB];\n"
    "        void obj[keys[(b + 1) & 7]];\n"
    "      } else {\n"
    "        effected = 0;\n"
    "      }\n"
    "      break;\n"
    "    }\n"
    "    case 10: {\n"
    "      const obj = slots[sA];\n"
    "      if (obj && typeof obj === 'object') delete obj[k];\n"
    "      else effected = 0;\n"
    "      break;\n"
    "    }\n"
    "    case 11: { slots[sA] = null; break; }\n"
    "    case 12: {\n"
    "      const arr = [];\n"
    "      for (let i = 0; i < (b & 7) + 1; i++) arr.push({ i, s: 'v' + (a + i) });\n"
    "      slots[sA] = arr; break;\n"
    "    }\n"
    "    case 13: {\n"
    "      const fn = slots[sA];\n"
    "      if (typeof fn === 'function') fn();\n"
    "      else if (fn && typeof fn.next === 'function') fn.next();\n"
    "      else effected = 0;\n"
    "      break;\n"
    "    }\n"
    "    case 14: { slots[sA] = slots[sB]; break; }\n"
    "    default: { slots[sA] = ('rope_' + a) + ('_tail_' + b); break; }\n"
    "  }\n"
    "  return (1 << kind) | (effected ? (1 << 16) : 0);\n"
    "}\n"
    "stepOp;\n";

typedef struct {
    uint32_t executed_steps;
    uint32_t effected_steps;
    uint32_t op_mask;
    uint32_t gc_runs;
    uint32_t ic_purges;
    uint32_t sched_ops;
    int harness_ok;
} FuzzGcStats;

static void run_gc_graph_input(const uint8_t *data, size_t size, FuzzGcStats *out)
{
    Allocator alloc;
    uint32_t ticks = 0;
    FuzzGcStats stats;
    int startup_depth = 0;

    memset(&stats, 0, sizeof(stats));
    if (out)
        *out = stats;

    if (size < 3u || size > 4096u)
        return;

    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    if (!rt)
        return;
    JS_SetMemoryLimit(rt, FUZZ_GC_MEM_LIMIT_BYTES);
    JS_SetMaxStackSize(rt, 256u * 1024u);
    JS_SetInterruptHandler(rt, fuzz_gc_interrupt, &ticks);

    /* Input-driven opt-in for PR #47 custom-allocator fast pools and Wave G1.5 scheduler. */
    if ((data[0] & 0x80u) != 0u) {
        QJSTurboOptions topts;
        QJS_TurboOptionsInit(&topts);
        topts.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        (void)JS_SetRuntimeTurboOptions(rt, &topts);
    }
    if ((data[0] & 0x40u) != 0u) {
        QJSGCSchedulerConfig gcfg;
        QJS_GCSchedulerConfigInit(&gcfg);
        gcfg.sync_free_budget = 4u + (uint32_t)(data[1] & 15u);
        gcfg.max_deferred_objs = 16u + (uint32_t)(data[2] & 63u);
        (void)QJS_SetGCScheduler(rt, &gcfg);
    }

    JSContext *ctx = JS_NewContext(rt);
    if (ctx) {
        JSValue step_fn = JS_Eval(ctx, k_gc_harness_js, strlen(k_gc_harness_js), "<fuzz-gc-graph>",
                                  JS_EVAL_TYPE_GLOBAL);
        if (!JS_IsException(step_fn) && JS_IsFunction(ctx, step_fn)) {
            stats.harness_ok = 1;
            uint32_t steps = 0;
            for (size_t off = 0; off + 2u < size && steps < FUZZ_GC_MAX_HOST_STEPS;
                 off += 3u, ++steps) {
                uint8_t op = data[off];
                uint8_t a = data[off + 1u];
                uint8_t b = data[off + 2u];

                /* Host-driven GC / Property IC purge / Wave G1.5 scheduler triggers. */
                if ((op & 0x70u) == 0x70u) {
                    JS_RunGC(rt);
                    ++stats.gc_runs;
                } else if ((op & 0x70u) == 0x60u) {
                    JS_PurgePropertyIC(rt);
                    ++stats.ic_purges;
                } else if ((op & 0x70u) == 0x50u) {
                    QJS_SetGCFrameMode(rt, (a & 1u) ? 1 : 0);
                    ++stats.sched_ops;
                } else if ((op & 0x70u) == 0x40u) {
                    (void)QJS_RunGCIdle(rt, 50u);
                    ++stats.sched_ops;
                } else if ((op & 0x70u) == 0x30u) {
                    if ((a & 1u) && startup_depth < 3) {
                        QJS_BeginStartupGCWindow(rt, 1024u * 1024u);
                        ++startup_depth;
                    } else if (startup_depth > 0) {
                        QJS_EndStartupGCWindow(rt);
                        --startup_depth;
                    }
                    ++stats.sched_ops;
                }

                JSValue argv[3] = {
                    JS_NewInt32(ctx, (int32_t)op),
                    JS_NewInt32(ctx, (int32_t)a),
                    JS_NewInt32(ctx, (int32_t)b),
                };
                JSValue r = JS_Call(ctx, step_fn, JS_UNDEFINED, 3, argv);
                if (!JS_IsException(r)) {
                    int32_t bits = 0;
                    if (JS_ToInt32(ctx, &bits, r) == 0 && (bits & 0xffff) != 0) {
                        ++stats.executed_steps;
                        stats.op_mask |= (uint32_t)(bits & 0xffff);
                        if (bits & (1 << 16))
                            ++stats.effected_steps;
                    }
                }
                clear_exc(ctx, r);
                if (ticks > 256u)
                    break;
            }
            /* Drain pending microtasks/finalizers and exercise full cycle collection. */
            JSContext *jctx = NULL;
            for (int j = 0; j < 16; ++j) {
                int jr = JS_ExecutePendingJob(rt, &jctx);
                if (jr <= 0) {
                    if (jr < 0 && jctx) {
                        JSValue e = JS_GetException(jctx);
                        JS_FreeValue(jctx, e);
                    }
                    break;
                }
            }
            while (startup_depth > 0) {
                QJS_EndStartupGCWindow(rt);
                --startup_depth;
            }
            QJS_SetGCFrameMode(rt, 0);
            (void)QJS_RunGCIdle(rt, 0u);
            JS_RunGC(rt);
            JS_PurgePropertyIC(rt);
        }
        clear_exc(ctx, step_fn);
        JS_FreeContext(ctx);
    }

    JS_FreeRuntime(rt);
    STAB_CHECK(alloc.live == 0 && alloc.bytes == 0);
    if (out)
        *out = stats;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    FuzzGcStats stats;
    run_gc_graph_input(data, size, &stats);
    return 0;
}

#ifdef QJS_FUZZ_STANDALONE
static uint32_t xorshift32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

int main(void)
{
    static const struct {
        uint8_t bytes[18];
        uint32_t expected_steps;
        uint32_t expected_mask;
        uint32_t expected_gc;
        uint32_t expected_ic;
        uint32_t min_sched;
    } curated[4] = {
        /* Object.create(null) + 2-node cycle + WeakRef/FR + GC + deref + IC purge + drop */
        {{0x00, 0x01, 0x02, 0x02, 0x02, 0x03, 0x07, 0x02, 0x01, 0x7b, 0x02, 0x00, 0x08, 0x01, 0x00,
          0x6b, 0x01, 0x00},
         6u,
         (1u << 0) | (1u << 2) | (1u << 7) | (1u << 8) | (1u << 11),
         1u,
         1u,
         0u},
        /* Suspended generator + closure cycle + Proxy + generator resume + IC purge + prop mutate + GC */
        {{0x05, 0x00, 0x01, 0x04, 0x01, 0x02, 0x06, 0x02, 0x01, 0x0d, 0x00, 0x00, 0x69, 0x02, 0x03,
          0x7b, 0x00, 0x00},
         6u,
         (1u << 5) | (1u << 4) | (1u << 6) | (1u << 13) | (1u << 9) | (1u << 11),
         1u,
         1u,
         0u},
        /* Object + property delete + dense array + rope + GC + slot alias + drop */
        {{0x01, 0x04, 0x05, 0x0a, 0x04, 0x05, 0x0c, 0x06, 0x07, 0x0f, 0x07, 0x08, 0x7e, 0x04, 0x06,
          0x0b, 0x06, 0x00},
         6u,
         (1u << 1) | (1u << 10) | (1u << 12) | (1u << 15) | (1u << 14) | (1u << 11),
         1u,
         0u,
         0u},
        /* FAST_POOLS_ON + Wave G1.5 scheduler + frame mode + startup window + WeakRef + idle drain */
        {{0xdc, 0x01, 0x07, 0x37, 0x01, 0x02, 0x5b, 0x01, 0x00, 0x48, 0x02, 0x00, 0x3c, 0x00, 0x05,
          0x5b, 0x00, 0x00},
         6u,
         (1u << 12) | (1u << 7) | (1u << 11) | (1u << 8),
         0u,
         0u,
         6u},
    };
    uint32_t runs = 0;
    uint32_t curated_steps = 0;
    uint32_t total_steps = 0;
    uint32_t total_op_mask = 0;
    for (size_t i = 0; i < sizeof(curated) / sizeof(curated[0]); ++i) {
        FuzzGcStats stats;
        run_gc_graph_input(curated[i].bytes, sizeof(curated[i].bytes), &stats);
        STAB_CHECK(stats.harness_ok == 1);
        STAB_CHECK(stats.executed_steps == curated[i].expected_steps);
        STAB_CHECK(stats.effected_steps == curated[i].expected_steps);
        STAB_CHECK(stats.op_mask == curated[i].expected_mask);
        STAB_CHECK(stats.gc_runs == curated[i].expected_gc);
        STAB_CHECK(stats.ic_purges == curated[i].expected_ic);
        STAB_CHECK(stats.sched_ops >= curated[i].min_sched);
        curated_steps += stats.executed_steps;
        total_steps += stats.executed_steps;
        total_op_mask |= stats.op_mask;
        ++runs;
    }

    uint32_t rng = 0x51a7c913u;
    uint8_t buf[300];
    for (uint32_t i = 0; i < 128u; ++i) {
        FuzzGcStats stats;
        size_t len = 18u + (xorshift32(&rng) % (sizeof(buf) - 18u));
        for (size_t j = 0; j < len; ++j)
            buf[j] = (uint8_t)(xorshift32(&rng) & 0xffu);
        run_gc_graph_input(buf, len, &stats);
        STAB_CHECK(stats.harness_ok == 1);
        STAB_CHECK(stats.executed_steps > 0u);
        total_steps += stats.executed_steps;
        total_op_mask |= stats.op_mask;
        ++runs;
    }

    STAB_CHECK(curated_steps == 24u);
    STAB_CHECK(total_op_mask == 0xffffu);
    printf("FUZZ_GC_GRAPH_OK runs=%u curated_steps=%u total_steps=%u op_mask=0x%04x "
           "steps_cap=%u mem_limit=%u live=0 bytes=0\n",
           runs, curated_steps, total_steps, total_op_mask, (unsigned)FUZZ_GC_MAX_HOST_STEPS,
           (unsigned)FUZZ_GC_MEM_LIMIT_BYTES);
    return 0;
}
#endif
