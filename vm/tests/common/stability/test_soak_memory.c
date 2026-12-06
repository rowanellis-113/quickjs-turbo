/* Long-running memory soak & leak-slope stability test for QuickJS-Turbo.
 * Exercises multi-tenant JSContext churn, dynamic Property IC eviction + purge,
 * cyclic hybrid/cycle GC graphs, rope strings, RegExp/JSON, and GC-threshold=0 bursts.
 * Asserts bounded steady-state memory slope and zero live allocations on teardown. MIT. */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "../native_oom_allocator.h"
#include "stability_check.h"

static void eval_checked(JSContext *ctx, const char *code, const char *filename)
{
    JSValue v = JS_Eval(ctx, code, strlen(code), filename, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "SOAK_EVAL_FAIL (%s): %s\n", filename, msg ? msg : "<exception>");
        if (msg)
            JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        abort();
    }
    JS_FreeValue(ctx, v);
}

static void drain_jobs(JSRuntime *rt)
{
    JSContext *job_ctx = NULL;
    int r;
    while ((r = JS_ExecutePendingJob(rt, &job_ctx)) > 0) {
        /* keep draining */
    }
    STAB_CHECK(r == 0);
}

static int within_pct_limit(size_t baseline, size_t sample, size_t max_pct)
{
    size_t limit = baseline + (baseline * max_pct) / 100u;
    return sample <= limit;
}

static void verify_threshold_boundary_unit_controls(void)
{
    /* Exact 5% boundary checks on representative 182,163 B baseline (limit = 191,271 B). */
    STAB_CHECK(within_pct_limit(182163u, 191271u, 5u) == 1);
    STAB_CHECK(within_pct_limit(182163u, 191272u, 5u) == 0);
    STAB_CHECK(within_pct_limit(182163u, 204941u, 5u) == 0);
}

/* Live-runtime threshold self-check measuring relative to its OWN starting baseline `probe_base`
 * so legitimate in-budget workload drift (e.g. +3%) never compounds with the +4% self-check. */
static void verify_live_threshold_self_checks(JSRuntime *rt, Allocator *alloc, size_t max_drift_pct)
{
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    size_t probe_base = alloc->bytes;
    STAB_CHECK(probe_base > 1024u);

    size_t pass_bytes = (probe_base * 4u) / 100u;
    size_t fail_bytes = (probe_base * 6u) / 100u + 64u;

    void *p_pass = js_malloc_rt(rt, pass_bytes);
    STAB_CHECK(p_pass != NULL);
    JS_RunGC(rt);
    STAB_CHECK(within_pct_limit(probe_base, alloc->bytes, max_drift_pct) == 1);
    js_free_rt(rt, p_pass);

    void *p_fail = js_malloc_rt(rt, fail_bytes);
    STAB_CHECK(p_fail != NULL);
    JS_RunGC(rt);
    STAB_CHECK(within_pct_limit(probe_base, alloc->bytes, max_drift_pct) == 0);
    js_free_rt(rt, p_fail);
}

int main(int argc, char **argv)
{
    int scale = 1;
    size_t inject_leak_bytes = 0;
    const size_t max_drift_pct = 5u;
    const char *env_scale = getenv("QJS_SOAK_SCALE");

    verify_threshold_boundary_unit_controls();
    if (env_scale && atoi(env_scale) > 0)
        scale = atoi(env_scale);
    for (int i = 1; i < argc - 1; ++i) {
        if (strcmp(argv[i], "--scale") == 0 && atoi(argv[i + 1]) > 0)
            scale = atoi(argv[i + 1]);
        else if (strcmp(argv[i], "--inject-leak-bytes") == 0 && atol(argv[i + 1]) > 0)
            inject_leak_bytes = (size_t)atol(argv[i + 1]);
    }

    Allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    STAB_CHECK(rt != NULL);

    /* Phase A: Multi-tenant JSContext lifecycle churn on one long-lived JSRuntime. */
    const int ctx_cycles = 250 * scale;
    const int sample_every = 25 * scale;
    size_t phase_a_warmup_bytes = 0;
    size_t phase_a_tail_max_bytes = 0;
    size_t total_ic_purged = 0;

    static const char tenant_script[] =
        "class Order { #n; constructor(n) { this.#n = n; } val() { return this.#n * 2; } }\n"
        "const list = [];\n"
        "for (let i = 0; i < 16; i++) list.push({ id: i, v: new Order(i).val(), t: new Date(1700000000000 + i * 1000) });\n"
        "const s = JSON.stringify(list);\n"
        "const p = JSON.parse(s);\n"
        "let ok = 0;\n"
        "Promise.resolve(p.length).then(n => { ok = n; });\n"
        "if (!/^\\[\\{\"id\":0/.test(s)) throw new Error('tenant');\n";

    for (int i = 1; i <= ctx_cycles; ++i) {
        JSContext *ctx = JS_NewContext(rt);
        STAB_CHECK(ctx != NULL);
        eval_checked(ctx, tenant_script, "tenant.js");
        drain_jobs(rt);
        JS_FreeContext(ctx);
        if ((i % sample_every) == 0) {
            JS_RunGC(rt);
            total_ic_purged += JS_PurgePropertyIC(rt);
            if (i == sample_every * 2) {
                phase_a_warmup_bytes = alloc.bytes;
            } else if (i > sample_every * 2) {
                if (alloc.bytes > phase_a_tail_max_bytes)
                    phase_a_tail_max_bytes = alloc.bytes;
            }
        }
    }
    JS_RunGC(rt);
    total_ic_purged += JS_PurgePropertyIC(rt);
    size_t phase_a_final_bytes = alloc.bytes;

    /* Strictly enforce <= 5% steady-state drift over warmup baseline (no hidden additive slack). */
    size_t phase_a_limit = phase_a_warmup_bytes + (phase_a_warmup_bytes * max_drift_pct) / 100u;
    if (!within_pct_limit(phase_a_warmup_bytes, phase_a_tail_max_bytes, max_drift_pct) ||
        !within_pct_limit(phase_a_warmup_bytes, phase_a_final_bytes, max_drift_pct)) {
        fprintf(stderr, "SOAK_PHASE_A_DRIFT warmup=%zu tail_max=%zu final=%zu limit=%zu\n",
                phase_a_warmup_bytes, phase_a_tail_max_bytes, phase_a_final_bytes, phase_a_limit);
        return 1;
    }

    /* Phase B: Single-context mixed IC/GC/Rope/Exception torture + GC-threshold=0 burst. */
    JSContext *ctx = JS_NewContext(rt);
    STAB_CHECK(ctx != NULL);
    static const char setup_script[] =
        "function step(iter) {\n"
        "  // 1. Dynamic shape churn (IC eviction pressure)\n"
        "  const bag = {};\n"
        "  bag['k_' + (iter & 63)] = iter;\n"
        "  bag.x = iter + 1;\n"
        "  bag.y = iter + 2;\n"
        "  // 2. Cyclic object + closure graph (cycle GC pressure)\n"
        "  const a = { n: iter };\n"
        "  const b = { peer: a, fn: () => a.n + bag.x };\n"
        "  a.peer = b;\n"
        "  // 3. Rope string concat + slice + RegExp + JSON/Date\n"
        "  let rope = 'hdr';\n"
        "  for (let j = 0; j < 12; j++) rope += '-' + (iter + j);\n"
        "  const sliced = rope.slice(4, 36);\n"
        "  const jstr = JSON.stringify({ s: sliced, v: b.fn(), d: new Date(1700000000000 + iter) });\n"
        "  if (!/\\d{4}-\\d{2}-\\d{2}T/.test(jstr)) throw new Error('date');\n"
        "  // 4. Nested exception unwind\n"
        "  try { (function inner(d) { if (d === 0) throw new RangeError('boom'); return inner(d - 1); })(4); }\n"
        "  catch (e) { if (!(e instanceof RangeError)) throw e; }\n"
        "  return jstr.length;\n"
        "}\n";
    eval_checked(ctx, setup_script, "soak_setup.js");

    const int soak_rounds = 300 * scale;
    const int soak_sample = 30 * scale;
    size_t phase_b_warmup_bytes = 0;
    size_t phase_b_tail_max_bytes = 0;
    size_t saved_gc_threshold = JS_GetGCThreshold(rt);
    void *injected_leak = NULL;

    for (int r = 1; r <= soak_rounds; ++r) {
        char call_buf[64];
        snprintf(call_buf, sizeof(call_buf), "step(%d);", r);
        /* Periodically force GC-on-every-allocation directly on the active VM + hybrid GC. */
        if ((r % 50) == 0)
            JS_SetGCThreshold(rt, 0);
        eval_checked(ctx, call_buf, "soak_step.js");
        if ((r % 50) == 0)
            JS_SetGCThreshold(rt, saved_gc_threshold);

        if ((r % soak_sample) == 0) {
            JS_RunGC(rt);
            total_ic_purged += JS_PurgePropertyIC(rt);
            if (r == soak_sample * 2) {
                phase_b_warmup_bytes = alloc.bytes;
                if (inject_leak_bytes > 0 && !injected_leak) {
                    injected_leak = js_malloc_rt(rt, inject_leak_bytes);
                    STAB_CHECK(injected_leak != NULL);
                }
            } else if (r > soak_sample * 2) {
                if (alloc.bytes > phase_b_tail_max_bytes)
                    phase_b_tail_max_bytes = alloc.bytes;
            }
        }
    }

    JS_RunGC(rt);
    total_ic_purged += JS_PurgePropertyIC(rt);
    size_t phase_b_final_bytes = alloc.bytes;

    QJSTurboInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    STAB_CHECK(QJS_GetTurboInfo(rt, &info) == 0);
    /* Idle runtime after JS_PurgePropertyIC must have zero live IC slabs. */
    STAB_CHECK(info.property_ic_bytes == 0);

    size_t phase_b_limit = phase_b_warmup_bytes + (phase_b_warmup_bytes * max_drift_pct) / 100u;
    int phase_b_ok =
        within_pct_limit(phase_b_warmup_bytes, phase_b_tail_max_bytes, max_drift_pct) &&
        within_pct_limit(phase_b_warmup_bytes, phase_b_final_bytes, max_drift_pct);
    double drift_pct = phase_b_warmup_bytes
                           ? ((double)phase_b_final_bytes - (double)phase_b_warmup_bytes) * 100.0 /
                                 (double)phase_b_warmup_bytes
                           : 0.0;
    double peak_drift_pct = phase_b_warmup_bytes
                                ? ((double)phase_b_tail_max_bytes - (double)phase_b_warmup_bytes) *
                                      100.0 / (double)phase_b_warmup_bytes
                                : 0.0;

    /* Live-runtime threshold self-checks: run on their own snapshot baseline (NEVER compounding
     * with legitimate <=5% workload drift). Also explicitly regress a simulated +3% legitimate
     * workload drift in default mode to prove both self-checks still pass cleanly on top of it. */
    if (phase_b_ok) {
        verify_live_threshold_self_checks(rt, &alloc, max_drift_pct);
        if (inject_leak_bytes == 0 && alloc.bytes > 1024u) {
            size_t sim_base = alloc.bytes;
            size_t legit_3pct = (sim_base * 3u) / 100u;
            void *p_legit = js_malloc_rt(rt, legit_3pct);
            STAB_CHECK(p_legit != NULL);
            JS_RunGC(rt);
            STAB_CHECK(within_pct_limit(sim_base, alloc.bytes, max_drift_pct) == 1);
            verify_live_threshold_self_checks(rt, &alloc, max_drift_pct);
            js_free_rt(rt, p_legit);
        }
    }

    if (injected_leak)
        js_free_rt(rt, injected_leak);

    JS_FreeContext(ctx);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeRuntime(rt);

    STAB_CHECK(alloc.live == 0);
    STAB_CHECK(alloc.bytes == 0);

    if (!phase_b_ok) {
        fprintf(stderr,
                "SOAK_PHASE_B_DRIFT warmup=%zu tail_max=%zu final=%zu limit=%zu "
                "drift_pct=%.2f peak_drift_pct=%.2f\n",
                phase_b_warmup_bytes, phase_b_tail_max_bytes, phase_b_final_bytes, phase_b_limit,
                drift_pct, peak_drift_pct);
        return 1;
    }

    printf("STABILITY_SOAK_MEMORY_OK backend=%s scale=%d contexts=%d rounds=%d "
           "baseline_b=%zu final_b=%zu drift_pct=%.2f peak_drift_pct=%.2f "
           "ic_purged_b=%zu live=0 bytes=0\n",
           info.backend_name ? info.backend_name : "unknown", scale, ctx_cycles, soak_rounds,
           phase_b_warmup_bytes, phase_b_final_bytes, drift_pct, peak_drift_pct, total_ic_purged);
    return 0;
}
