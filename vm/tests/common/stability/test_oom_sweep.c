/* Systematic N=1..K allocation-failure sweep across core QuickJS-Turbo subsystems.
 * Verifies zero crashes, zero leaked allocations (exact allocator balance), and
 * clean runtime recovery at every injected OOM point. MIT. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "../native_oom_allocator.h"
#include "stability_check.h"

typedef enum {
    OOM_MODE_EVAL = 0,
    OOM_MODE_BYTECODE_ROUNDTRIP = 1,
    OOM_MODE_QBC_V2_MULTI_ENTRY = 2,
    OOM_MODE_GC_SCHED_FAST_POOLS = 3,
    OOM_MODE_IMMUTABLE_SOURCE_INLINE_PC2LINE = 4,
    OOM_MODE_QBC_V2_MODULE = 5,
} OomMode;

typedef struct {
    const char *name;
    const char *script;
    OomMode mode;
} OomCase;

static void oom_free_buf_cb(void *opaque, const uint8_t *buf, size_t len)
{
    int *released = (int *)opaque;
    (void)len;
    if (released)
        (*released)++;
    free((void *)buf);
}

static const OomCase OOM_CASES[] = {
    {
        "compile_slab",
        "'use strict';\n"
        "class Box { #v; constructor(v) { this.#v = v; } get() { return this.#v; } }\n"
        "function sum(n) {\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    const b = new Box(i * 3);\n"
        "    acc += b.get();\n"
        "  }\n"
        "  return `${acc}:${n}`;\n"
        "}\n"
        "if (sum(12) !== '198:12') throw new Error('bad sum');\n"
        "sum(6);\n",
        0,
    },
    {
        "property_ic",
        "function readX(o) { return o.x + (o.y || 0); }\n"
        "const objs = [\n"
        "  { x: 1, y: 2 }, { a: 0, x: 3, y: 4 }, { b: 0, c: 1, x: 5, y: 6 },\n"
        "  { d: 0, e: 1, f: 2, x: 7, y: 8 }, { g: 0, h: 1, i: 2, j: 3, x: 9, y: 10 }\n"
        "];\n"
        "let total = 0;\n"
        "for (let r = 0; r < 40; r++) {\n"
        "  for (let i = 0; i < objs.length; i++) {\n"
        "    total += readX(objs[i]);\n"
        "    objs[i].z = r;\n"
        "  }\n"
        "}\n"
        "if (total !== 2200) throw new Error('bad ic total ' + total);\n"
        "total;\n",
        0,
    },
    {
        "coroutines_generators",
        "function* inner(n) {\n"
        "  try {\n"
        "    for (let i = 1; i <= n; i++) yield i * i;\n"
        "  } finally {\n"
        "    void 0;\n"
        "  }\n"
        "}\n"
        "function* outer() { yield* inner(5); return 99; }\n"
        "let s = 0;\n"
        "for (const v of outer()) s += v;\n"
        "async function compute(x) { return (await Promise.resolve(x)) + 7; }\n"
        "let asyncRes = 0;\n"
        "compute(s).then(v => { asyncRes = v; });\n"
        "s;\n",
        0,
    },
    {
        "json_date",
        "const d = new Date('2026-12-06T12:34:56.789Z');\n"
        "const payload = [];\n"
        "for (let i = 0; i < 8; i++) {\n"
        "  payload.push({ id: i, tag: 'ord-' + i, price: i * 12.5, created: d, ok: (i & 1) === 0 });\n"
        "}\n"
        "const text = JSON.stringify(payload);\n"
        "const parsed = JSON.parse(text);\n"
        "if (parsed.length !== 8 || parsed[7].created !== '2026-12-06T12:34:56.789Z') throw new Error('json');\n"
        "parsed.length;\n",
        0,
    },
    {
        "regexp_unicode",
        "const re = /(?<=id:)([\\p{L}0-9_]+)-(\\d+)/gu;\n"
        "const src = 'id:alpha_1-42 id:beta_2-99 id:gamma_3-107';\n"
        "const hits = [];\n"
        "let m;\n"
        "while ((m = re.exec(src)) !== null) hits.push(m[1] + ':' + m[2]);\n"
        "const rep = src.replace(/(\\d+)/g, '[$1]');\n"
        "const parts = rep.split(/\\s+/);\n"
        "if (hits.length !== 3 || parts.length !== 3) throw new Error('re');\n"
        "hits.join(',');\n",
        0,
    },
    {
        "collections_proxy",
        "const mp = new Map();\n"
        "const st = new Set();\n"
        "for (let i = 0; i < 20; i++) { mp.set('k' + i, i * 2); st.add(i % 7); }\n"
        "const target = { base: 10 };\n"
        "const px = new Proxy(target, {\n"
        "  get(t, p, r) { return p === 'scaled' ? t.base * 3 : Reflect.get(t, p, r); }\n"
        "});\n"
        "const arr = Array.from({ length: 12 }, (_, i) => (12 - i) * 2).sort((a, b) => a - b);\n"
        "const sum = Reflect.apply(function(a, b, c) { return a + b + c; }, null, [px.scaled, mp.get('k5'), st.size]);\n"
        "if (sum !== 47 || arr[0] !== 2) throw new Error('col');\n"
        "sum;\n",
        0,
    },
    {
        "bytecode_roundtrip",
        "function fib(n) { return n <= 1 ? n : fib(n - 1) + fib(n - 2); }\n"
        "const obj = { a: fib(8), b: [1, 2, 3].map(x => x * x) };\n"
        "if (obj.a !== 21 || obj.b[2] !== 9) throw new Error('rt');\n"
        "obj.a + obj.b[2];\n",
        1,
    },
    {
        "class_private_brand",
        "'use strict';\n"
        "class Branded {\n"
        "  #x = 1;\n"
        "  #y = 2;\n"
        "  #m(v) { return this.#x + this.#y + v; }\n"
        "  get #g() { return this.#m(3); }\n"
        "  static #s(n) { return n * 2; }\n"
        "  run() { return this.#g + Branded.#s(4); }\n"
        "}\n"
        "if (new Branded().run() !== 14) throw new Error('brand');\n"
        "new Branded().run();\n",
        OOM_MODE_EVAL,
    },
    {
        "qbc_v2_lazy_multi_entry",
        "function outer(x) {\n"
        "  const re = /v(\\d+)/;\n"
        "  function inner(y) { return x + y; }\n"
        "  const m = re.exec('v12');\n"
        "  return inner(m ? Number(m[1]) : 0);\n"
        "}\n"
        "if (outer(30) !== 42) throw new Error('qbc2');\n"
        "outer(30);\n",
        OOM_MODE_QBC_V2_MULTI_ENTRY,
    },
    {
        "gc_frame_scheduler_fast_pools",
        "let acc = 0n;\n"
        "for (let i = 0; i < 24; i++) {\n"
        "  let tmp = { id: i, child: { arr: [i, i + 1, i + 2], b: BigInt(i) } };\n"
        "  acc += tmp.child.b;\n"
        "  tmp = null;\n"
        "}\n"
        "if (acc !== 276n) throw new Error('fp_sched');\n"
        "Number(acc);\n",
        OOM_MODE_GC_SCHED_FAST_POOLS,
    },
    {
        "immutable_source_inline_pc2line",
        "function compute(a, b) {\n"
        "  function leaf(k) { return k * 2; }\n"
        "  return leaf(a) + b;\n"
        "}\n"
        "if (compute(15, 12) !== 42 || compute.toString().indexOf('leaf') < 0)\n"
        "  throw new Error('ro_src');\n"
        "compute(15, 12);\n",
        OOM_MODE_IMMUTABLE_SOURCE_INLINE_PC2LINE,
    },
    {
        "qbc_v2_module",
        "export function doubleIt(x) { return x * 2; }\n"
        "export class Calc { add(a, b) { return a + b; } }\n"
        "const c = new Calc();\n"
        "if (c.add(doubleIt(15), 12) !== 42) throw new Error('qbc_mod');\n",
        OOM_MODE_QBC_V2_MODULE,
    },
};

static void verify_allocator_alignment(void)
{
    Allocator alloc;
    size_t req_align = QJS_TEST_ALLOC_ALIGN;
    void *p1, *p2, *p3;
    uint8_t *fill;

    memset(&alloc, 0, sizeof(alloc));
    STAB_CHECK((sizeof(Header) % req_align) == 0);
    p1 = allocate(&alloc, 17);
    STAB_CHECK(p1 != NULL);
    STAB_CHECK(((uintptr_t)p1 % req_align) == 0);

    p2 = allocate_zero(&alloc, 5, 7);
    STAB_CHECK(p2 != NULL);
    STAB_CHECK(((uintptr_t)p2 % req_align) == 0);
    for (size_t i = 0; i < 35; ++i)
        STAB_CHECK(((const uint8_t *)p2)[i] == 0);

    /* Force a moving realloc by growing from 17 B to 64 KiB while another block is live. */
    fill = (uint8_t *)p1;
    for (size_t i = 0; i < 17; ++i)
        fill[i] = (uint8_t)(0xA0u + i);
    p3 = resize(&alloc, p1, 65536u);
    STAB_CHECK(p3 != NULL);
    STAB_CHECK(((uintptr_t)p3 % req_align) == 0);
    for (size_t i = 0; i < 17; ++i)
        STAB_CHECK(((const uint8_t *)p3)[i] == (uint8_t)(0xA0u + i));

    release(&alloc, p2);
    release(&alloc, p3);
    STAB_CHECK(alloc.live == 0);
    STAB_CHECK(alloc.bytes == 0);
}

static int run_single_trial(const OomCase *tc, size_t fail_at, int *did_reject,
                            size_t *total_allocs_out)
{
    Allocator alloc;
    JSRuntime *rt = NULL;
    JSContext *ctx = NULL;
    JSValue val = JS_UNDEFINED;
    JSValue exc = JS_UNDEFINED;
    int ok = 0;
    int lazy_buf_handed_off = 0;
    int lazy_buf_released = 0;

    memset(&alloc, 0, sizeof(alloc));
    alloc.fail_at = fail_at;

    rt = JS_NewRuntime2(&functions, &alloc);
    if (!rt)
        goto cleanup;

    if (tc->mode == OOM_MODE_GC_SCHED_FAST_POOLS) {
        QJSTurboOptions topts;
        QJS_TurboOptionsInit(&topts);
        topts.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        (void)JS_SetRuntimeTurboOptions(rt, &topts);

        QJSGCSchedulerConfig gcfg;
        QJS_GCSchedulerConfigInit(&gcfg);
        gcfg.sync_free_budget = 8;
        gcfg.max_deferred_objs = 64;
        (void)QJS_SetGCScheduler(rt, &gcfg);
        QJS_SetGCFrameMode(rt, 1);
    } else if (tc->mode == OOM_MODE_IMMUTABLE_SOURCE_INLINE_PC2LINE) {
        QJS_SetImmutableSource(rt, tc->script, strlen(tc->script));
    }

    ctx = JS_NewContext(rt);
    if (!ctx)
        goto cleanup;

    if (tc->mode == OOM_MODE_BYTECODE_ROUNDTRIP) {
        JSValue fn = JS_Eval(ctx, tc->script, strlen(tc->script), tc->name,
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(fn)) {
            size_t bc_len = 0;
            uint8_t *bc = JS_WriteObject(ctx, &bc_len, fn, JS_WRITE_OBJ_BYTECODE);
            JS_FreeValue(ctx, fn);
            if (bc) {
                JSValue loaded = JS_ReadObject(ctx, bc, bc_len, JS_READ_OBJ_BYTECODE);
                js_free(ctx, bc);
                if (!JS_IsException(loaded)) {
                    val = JS_EvalFunction(ctx, loaded);
                } else {
                    val = JS_EXCEPTION;
                }
            } else {
                val = JS_EXCEPTION;
            }
        } else {
            val = JS_EXCEPTION;
        }
    } else if (tc->mode == OOM_MODE_QBC_V2_MULTI_ENTRY) {
        static const char entry_b[] = "function inc(n) { return n + 1; } inc(41);";
        JSValue fn_a = JS_Eval(ctx, tc->script, strlen(tc->script), "qbc_a.js",
                               JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        JSValue fn_b = JS_Eval(ctx, entry_b, sizeof(entry_b) - 1, "qbc_b.js",
                               JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(fn_a) && !JS_IsException(fn_b)) {
            JSValueConst entries[2] = {fn_a, fn_b};
            uint32_t ids[2] = {0u, 0u};
            size_t qlen = 0;
            uint8_t *qbc = QJS_WriteLazyBytecodeEntries(ctx, &qlen, 2u, entries, ids, 0);
            JS_FreeValue(ctx, fn_b);
            JS_FreeValue(ctx, fn_a);
            if (qbc) {
                uint8_t *copy = (uint8_t *)malloc(qlen);
                if (copy) {
                    memcpy(copy, qbc, qlen);
                    js_free(ctx, qbc);
                    lazy_buf_handed_off = 1;
                    JSValue loaded = QJS_ReadLazyBytecode(ctx, copy, qlen, oom_free_buf_cb,
                                                          &lazy_buf_released, 0);
                    if (!JS_IsException(loaded)) {
                        QJSLazyImage *img = QJS_RetainLazyImage(ctx, loaded);
                        JSValue cl_b = img ? QJS_NewLazyClosure(ctx, img, ids[1]) : JS_UNDEFINED;
                        if (img)
                            QJS_ReleaseLazyImage(rt, img);
                        if (!JS_IsException(cl_b) && JS_IsFunction(ctx, cl_b)) {
                            JSValue rb = JS_Call(ctx, cl_b, JS_UNDEFINED, 0, NULL);
                            JS_FreeValue(ctx, cl_b);
                            if (!JS_IsException(rb)) {
                                JS_FreeValue(ctx, rb);
                                val = JS_EvalFunction(ctx, loaded);
                            } else {
                                JS_FreeValue(ctx, loaded);
                                val = JS_EXCEPTION;
                            }
                        } else {
                            JS_FreeValue(ctx, cl_b);
                            JS_FreeValue(ctx, loaded);
                            val = JS_EXCEPTION;
                        }
                    } else {
                        val = JS_EXCEPTION;
                    }
                } else {
                    js_free(ctx, qbc);
                    val = JS_EXCEPTION;
                }
            } else {
                val = JS_EXCEPTION;
            }
        } else {
            if (!JS_IsException(fn_a))
                JS_FreeValue(ctx, fn_a);
            if (!JS_IsException(fn_b))
                JS_FreeValue(ctx, fn_b);
            val = JS_EXCEPTION;
        }
    } else if (tc->mode == OOM_MODE_QBC_V2_MODULE) {
        JSValue mod = JS_Eval(ctx, tc->script, strlen(tc->script), "oom_mod.mjs",
                              JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(mod)) {
            size_t qlen = 0;
            uint8_t *qbc = QJS_WriteLazyBytecode(ctx, &qlen, mod, 0);
            JS_FreeValue(ctx, mod);
            if (qbc) {
                uint8_t *copy = (uint8_t *)malloc(qlen);
                if (copy) {
                    memcpy(copy, qbc, qlen);
                    js_free(ctx, qbc);
                    lazy_buf_handed_off = 1;
                    JSValue loaded =
                        QJS_ReadLazyBytecode(ctx, copy, qlen, oom_free_buf_cb, &lazy_buf_released,
                                             QJS_READ_OBJ_LAZY_METHODS);
                    if (!JS_IsException(loaded)) {
                        if (JS_ResolveModule(ctx, loaded) == 0) {
                            val = JS_EvalFunction(ctx, loaded);
                        } else {
                            JS_FreeValue(ctx, loaded);
                            val = JS_EXCEPTION;
                        }
                    } else {
                        val = JS_EXCEPTION;
                    }
                } else {
                    js_free(ctx, qbc);
                    val = JS_EXCEPTION;
                }
            } else {
                val = JS_EXCEPTION;
            }
        } else {
            val = JS_EXCEPTION;
        }
    } else if (tc->mode == OOM_MODE_IMMUTABLE_SOURCE_INLINE_PC2LINE) {
        JSValue fn = JS_Eval(ctx, tc->script, strlen(tc->script), tc->name,
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(fn)) {
            size_t bc_len = 0;
            uint8_t *bc = JS_WriteObject(ctx, &bc_len, fn,
                                         JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_INLINE_PC2LINE |
                                             JS_WRITE_OBJ_SOURCE_OFFSETS);
            size_t qlen = 0;
            uint8_t *qbc = QJS_WriteLazyBytecode(ctx, &qlen, fn, JS_WRITE_OBJ_SOURCE_OFFSETS);
            JS_FreeValue(ctx, fn);
            if (bc && qbc) {
                JSValue l1 = JS_ReadObject(ctx, bc, bc_len, JS_READ_OBJ_BYTECODE);
                js_free(ctx, bc);
                bc = NULL;
                if (!JS_IsException(l1)) {
                    JSValue r1 = JS_EvalFunction(ctx, l1);
                    if (!JS_IsException(r1)) {
                        JS_FreeValue(ctx, r1);
                        JSValue l2 = JS_ReadObject(ctx, qbc, qlen, JS_READ_OBJ_BYTECODE);
                        js_free(ctx, qbc);
                        qbc = NULL;
                        val = !JS_IsException(l2) ? JS_EvalFunction(ctx, l2) : JS_EXCEPTION;
                    } else {
                        val = JS_EXCEPTION;
                    }
                } else {
                    val = JS_EXCEPTION;
                }
            } else {
                val = JS_EXCEPTION;
            }
            if (bc)
                js_free(ctx, bc);
            if (qbc)
                js_free(ctx, qbc);
        } else {
            val = JS_EXCEPTION;
        }
    } else {
        val = JS_Eval(ctx, tc->script, strlen(tc->script), tc->name, JS_EVAL_TYPE_GLOBAL);
        if (tc->mode == OOM_MODE_GC_SCHED_FAST_POOLS) {
            QJS_SetGCFrameMode(rt, 0);
            (void)QJS_RunGCIdle(rt, 50);
        }
    }

    if (!JS_IsException(val)) {
        JSContext *job_ctx = NULL;
        int job_ret;
        while ((job_ret = JS_ExecutePendingJob(rt, &job_ctx)) > 0) {
            /* drain microtasks */
        }
        if (job_ret >= 0)
            ok = 1;
    } else {
        exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
    }
    JS_FreeValue(ctx, val);

    /* Snapshot exact allocation boundary BEFORE lifting fault injection for recovery & teardown. */
    if (total_allocs_out)
        *total_allocs_out = alloc.sequence;

    /* Lift fault injection and verify runtime/context recovery on the same instance. */
    alloc.fail_at = 0;
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    {
        static const char probe[] = "19 + 23";
        JSValue p = JS_Eval(ctx, probe, sizeof(probe) - 1, "<recover>", JS_EVAL_TYPE_GLOBAL);
        int32_t num = 0;
        STAB_CHECK(!JS_IsException(p));
        STAB_CHECK(JS_ToInt32(ctx, &num, p) == 0 && num == 42);
        JS_FreeValue(ctx, p);
    }

cleanup:
    if (total_allocs_out && *total_allocs_out == 0)
        *total_allocs_out = alloc.sequence;
    alloc.fail_at = 0;
    if (ctx)
        JS_FreeContext(ctx);
    if (rt) {
        JS_RunGC(rt);
        (void)JS_PurgePropertyIC(rt);
        JS_FreeRuntime(rt);
    }
    if (lazy_buf_handed_off)
        STAB_CHECK(lazy_buf_released == 1);
    if (alloc.live != 0 || alloc.bytes != 0) {
        fprintf(stderr, "OOM_LEAK case=%s fail_at=%zu live=%zu bytes=%zu\n", tc->name, fail_at,
                alloc.live, alloc.bytes);
        exit(1);
    }

    *did_reject = alloc.rejected > 0;
    return ok;
}

/* Validate a single OOM trial outcome:
 *  - If rejected == 1: valid fault injection (returns 1).
 *  - If rejected == 0: ONLY valid as end-of-workload boundary if the workload genuinely
 *    terminated BEFORE reaching ordinal `k` (trial_allocs < k) AND completed cleanly (trial_ok==1).
 *    If trial_allocs >= k while rejected == 0, the allocator silently let a reached ordinal pass,
 *    which returns -1 (hard failure). */
static int classify_oom_trial(size_t k, int rejected, size_t trial_allocs, int trial_ok)
{
    if (rejected)
        return 1;
    if (trial_allocs >= k)
        return -1;
    if (!trial_ok)
        return -1;
    return 0;
}

static void verify_oom_boundary_controls(void)
{
    /* 1. No-injection control: reached ordinal 1 (trial_allocs=116) without rejecting -> MUST fail. */
    STAB_CHECK(classify_oom_trial(1, 0, 116, 1) == -1);
    /* 2. Mid-sweep skip control: reached ordinal 25 (trial_allocs=116) without rejecting -> MUST fail. */
    STAB_CHECK(classify_oom_trial(25, 0, 116, 1) == -1);
    /* 3. Reached tail skip control: reached ordinal 116 (trial_allocs=116) without rejecting -> MUST fail. */
    STAB_CHECK(classify_oom_trial(116, 0, 116, 1) == -1);
    /* 4. Genuine end-of-workload boundary: finished at 115 < 116 cleanly -> valid boundary (0). */
    STAB_CHECK(classify_oom_trial(116, 0, 115, 1) == 0);
    /* 5. Normal fault hit -> valid rejection (1). */
    STAB_CHECK(classify_oom_trial(115, 1, 115, 0) == 1);
}

int main(int argc, char **argv)
{
    int full_mode = 0;
    size_t total_faults = 0;
    size_t total_expected_faults = 0;
    const size_t case_count = sizeof(OOM_CASES) / sizeof(OOM_CASES[0]);
    const char *env_full = getenv("QJS_OOM_SWEEP_FULL");

    verify_allocator_alignment();
    verify_oom_boundary_controls();

    if (env_full && env_full[0] == '1')
        full_mode = 1;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--full") == 0)
            full_mode = 1;
        else if (strcmp(argv[i], "--quick") == 0)
            full_mode = 0;
    }

    for (size_t i = 0; i < case_count; ++i) {
        const OomCase *tc = &OOM_CASES[i];
        int rejected = 0;
        size_t target_allocs = 0;
        size_t case_faults = 0;
        /* Warm up one un-injected trial so steady-state target_allocs matches subsequent trials. */
        int warm_ok = run_single_trial(tc, 0, &rejected, &target_allocs);
        STAB_CHECK(warm_ok == 1);
        STAB_CHECK(rejected == 0);
        target_allocs = 0;
        int ok = run_single_trial(tc, 0, &rejected, &target_allocs);
        STAB_CHECK(ok == 1);
        STAB_CHECK(rejected == 0);
        STAB_CHECK(target_allocs > 16);

        size_t min_boundary = target_allocs > 2 ? target_allocs - 2 : 1;
        size_t max_boundary = target_allocs + 4;

        if (full_mode) {
            /* Exhaustive sweep: every reached ordinal MUST reject (trial_allocs >= k && !r aborts).
             * The first unrejected ordinal G must have genuinely finished before reaching G
             * (trial_allocs < G), lie in [K-2, K+4], and G+1 must also finish before G+1. */
            size_t first_gap = 0;
            for (size_t k = 1; k <= max_boundary; ++k) {
                int r = 0;
                size_t trial_allocs = 0;
                int trial_ok = run_single_trial(tc, k, &r, &trial_allocs);
                int status = classify_oom_trial(k, r, trial_allocs, trial_ok);
                STAB_CHECK(status >= 0);
                if (status == 0) {
                    first_gap = k;
                    break;
                }
                ++case_faults;
            }
            STAB_CHECK(first_gap >= min_boundary && first_gap <= max_boundary);
            STAB_CHECK(case_faults == first_gap - 1);
            {
                int next_r = 0;
                size_t next_allocs = 0;
                int next_ok = run_single_trial(tc, first_gap + 1, &next_r, &next_allocs);
                STAB_CHECK(classify_oom_trial(first_gap + 1, next_r, next_allocs, next_ok) == 0);
            }
            total_expected_faults += case_faults;
        } else {
            /* Quick PR mode: strided samples across [1, tail_start) MUST all reject, followed
             * by the final 16 allocations checked with exact per-trial reached-ordinal tracking. */
            size_t step = target_allocs > 80 ? target_allocs / 64 : 1;
            size_t tail_start = target_allocs > 16 ? target_allocs - 15 : 1;
            size_t sampled_expected = 0;
            for (size_t k = 1; k < tail_start; k += step) {
                int r = 0;
                size_t trial_allocs = 0;
                int trial_ok = run_single_trial(tc, k, &r, &trial_allocs);
                STAB_CHECK(classify_oom_trial(k, r, trial_allocs, trial_ok) == 1);
                ++case_faults;
                ++sampled_expected;
            }
            size_t first_gap = 0;
            for (size_t k = tail_start; k <= max_boundary; ++k) {
                int r = 0;
                size_t trial_allocs = 0;
                int trial_ok = run_single_trial(tc, k, &r, &trial_allocs);
                int status = classify_oom_trial(k, r, trial_allocs, trial_ok);
                STAB_CHECK(status >= 0);
                if (status == 0) {
                    first_gap = k;
                    break;
                }
                ++case_faults;
            }
            STAB_CHECK(first_gap >= min_boundary && first_gap <= max_boundary);
            STAB_CHECK(case_faults == sampled_expected + (first_gap - tail_start));
            STAB_CHECK(case_faults >= 14);
            {
                int next_r = 0;
                size_t next_allocs = 0;
                int next_ok = run_single_trial(tc, first_gap + 1, &next_r, &next_allocs);
                STAB_CHECK(classify_oom_trial(first_gap + 1, next_r, next_allocs, next_ok) == 0);
            }
            total_expected_faults += case_faults;
        }
        total_faults += case_faults;
    }

    STAB_CHECK(total_faults == total_expected_faults && total_faults >= case_count * 14);
    printf("STABILITY_OOM_SWEEP_OK mode=%s subsystems=%zu total_faults=%zu oom_controls=5 "
           "live=0 bytes=0\n",
           full_mode ? "full" : "quick", case_count, total_faults);
    return 0;
}
