/* Sandbox fault-isolation and recovery test for QuickJS-Turbo.
 * Verifies clean recovery on the SAME JSContext (preserving live global sentinel state) after:
 *   1. JS_SetInterruptHandler preemption across hot loops, calls, RegExp, JSON, and Promise jobs
 *   2. JS_SetMaxStackSize exhaustion across calls, constructors, Reflect.apply, Proxy, try/finally
 *   3. JS_SetMemoryLimit repeated allocation bombs (strictly verifying genuine OOM quota hits,
 *      with explicit negative controls rejecting TypeError and InternalError: string too long)
 * Plus exact allocator zero-leak verification on JS_FreeRuntime. MIT. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "../native_oom_allocator.h"
#include "stability_check.h"

typedef struct {
    int limit;
    int ticks;
    int triggered;
} InterruptState;

static int interrupt_cb(JSContext *ctx, void *opaque)
{
    InterruptState *st = (InterruptState *)opaque;
    (void)ctx;
    if (++st->ticks >= st->limit) {
        st->triggered = 1;
        return 1;
    }
    return 0;
}

static int32_t eval_int32(JSContext *ctx, const char *src, const char *name)
{
    JSValue v = JS_Eval(ctx, src, strlen(src), name, JS_EVAL_TYPE_GLOBAL);
    STAB_CHECK(!JS_IsException(v));
    int32_t out = 0;
    STAB_CHECK(JS_ToInt32(ctx, &out, v) == 0);
    JS_FreeValue(ctx, v);
    return out;
}

static void assert_same_context_healthy(JSContext *ctx, int32_t *sentinel, int32_t delta)
{
    char src[256];
    int32_t expected = *sentinel + delta;
    snprintf(src, sizeof(src),
             "(() => { if (globalThis.__sentinel !== %d) throw new Error('sentinel lost'); "
             "globalThis.__sentinel += %d; return globalThis.__sentinel; })()",
             *sentinel, delta);
    int32_t out = eval_int32(ctx, src, "<health>");
    STAB_CHECK(out == expected);
    *sentinel = expected;
}

static void expect_exception_and_clear(JSContext *ctx, const char *src, const char *name,
                                       const char *substr)
{
    JSValue v = JS_Eval(ctx, src, strlen(src), name, JS_EVAL_TYPE_GLOBAL);
    STAB_CHECK(JS_IsException(v));
    JSValue exc = JS_GetException(ctx);
    const char *msg = JS_ToCString(ctx, exc);
    STAB_CHECK(msg != NULL);
    if (substr && !strstr(msg, substr)) {
        fprintf(stderr, "Expected '%s' in exception for %s, got: %s\n", substr, name, msg);
        abort();
    }
    JS_FreeCString(ctx, msg);
    JS_FreeValue(ctx, exc);
    JS_FreeValue(ctx, v);
}

/* Classify whether an exception represents a genuine QuickJS out-of-memory failure:
 * either JS_NULL (secondary OOM while constructing the InternalError object under a saturated
 * quota) or an InternalError whose message is "out of memory". Rejects ordinary JS errors
 * (TypeError, RangeError, etc.) and non-OOM InternalErrors (such as "string too long"). */
static int is_oom_exception(JSContext *ctx, JSValueConst exc)
{
    if (JS_IsNull(exc))
        return 1;
    if (!JS_IsError(exc))
        return 0;

    JSValue name_v = JS_GetPropertyStr(ctx, exc, "name");
    JSValue msg_v = JS_GetPropertyStr(ctx, exc, "message");
    const char *name = JS_ToCString(ctx, name_v);
    const char *msg = JS_ToCString(ctx, msg_v);
    int match = (name != NULL && msg != NULL && strcmp(name, "InternalError") == 0 &&
                 strcmp(msg, "out of memory") == 0);
    if (name)
        JS_FreeCString(ctx, name);
    if (msg)
        JS_FreeCString(ctx, msg);
    JS_FreeValue(ctx, name_v);
    JS_FreeValue(ctx, msg_v);
    return match;
}

typedef struct {
    const char *name;
    const char *src;
    int32_t expected_generous_result;
} QuotaWorkload;

/* Paired tight-vs-generous quota attribution:
 * A workload counts as a verified quota-induced OOM ONLY if:
 *   1. Under `tight_quota`, evaluation throws an exception classified as OOM (`is_oom_exception`).
 *   2. After raising to `generous_quota` (and running GC) on the SAME context, the exact same
 *      workload succeeds with NO exception and produces `expected_generous_result`.
 * This eliminates both false positives (e.g. `throw null;` on a high-occupancy context still
 * throws under generous_quota) and false negatives (e.g. single 4 MiB allocation rejected
 * immediately at low alloc.peak succeeds under generous_quota). */
static int run_paired_quota_oom_check(JSRuntime *rt, JSContext *ctx, Allocator *alloc,
                                      size_t tight_quota, size_t generous_quota,
                                      const QuotaWorkload *wl)
{
    JS_SetMemoryLimit(rt, tight_quota);
    alloc->peak = alloc->bytes;

    JSValue v_tight = JS_Eval(ctx, wl->src, strlen(wl->src), wl->name, JS_EVAL_TYPE_GLOBAL);
    JS_SetMemoryLimit(rt, (size_t)-1);

    if (!JS_IsException(v_tight)) {
        JS_FreeValue(ctx, v_tight);
        return 0;
    }

    JSValue exc = JS_GetException(ctx);
    int oom_exc = is_oom_exception(ctx, exc);
    JS_FreeValue(ctx, exc);
    JS_FreeValue(ctx, v_tight);
    if (!oom_exc)
        return 0;

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);

    /* Paired control: the exact same workload MUST succeed under generous_quota. */
    JS_SetMemoryLimit(rt, generous_quota);
    JSValue v_gen = JS_Eval(ctx, wl->src, strlen(wl->src), wl->name, JS_EVAL_TYPE_GLOBAL);
    JS_SetMemoryLimit(rt, (size_t)-1);

    if (JS_IsException(v_gen)) {
        JSValue gexc = JS_GetException(ctx);
        JS_FreeValue(ctx, gexc);
        JS_FreeValue(ctx, v_gen);
        return 0;
    }

    int32_t out = 0;
    int ok = (JS_ToInt32(ctx, &out, v_gen) == 0 && out == wl->expected_generous_result);
    JS_FreeValue(ctx, v_gen);
    return ok;
}

int main(void)
{
    Allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    STAB_CHECK(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    STAB_CHECK(ctx != NULL);

    int32_t sentinel = 1000;
    STAB_CHECK(eval_int32(ctx, "globalThis.__sentinel = 1000; globalThis.__sentinel;", "<init>") ==
               sentinel);

    /* 1a. Interrupt handler preemption across 4 synchronous execution paths on the SAME context */
    static const char *const SYNC_INTERRUPT_SCRIPTS[4] = {
        /* Hot numeric loop */
        "let x = 0; while (true) { x = (x + 1) | 0; }",
        /* Hot call loop */
        "function step(n) { let s = 0; for (let i = 0; i < n; i++) s += (i * 3) ^ i; return s; } "
        "while (true) step(2000);",
        /* RegExp match storm */
        "const s = 'ab'.repeat(500); const re = /(a+)+c/; while (true) re.test('a'.repeat(24) + 'b');",
        /* Repeated JSON.stringify of nested Date payload */
        "const o = { d: new Date(1700000000000), a: [1, 2, 3, 4, 5], s: 'payload' }; "
        "while (true) JSON.stringify(o);",
    };

    int interrupts_ok = 0;
    for (int i = 0; i < 4; ++i) {
        InterruptState st = {.limit = 2, .ticks = 0, .triggered = 0};
        JS_SetInterruptHandler(rt, interrupt_cb, &st);
        expect_exception_and_clear(ctx, SYNC_INTERRUPT_SCRIPTS[i], "int_sync.js", "interrupted");
        JS_SetInterruptHandler(rt, NULL, NULL);
        STAB_CHECK(st.triggered == 1);
        assert_same_context_healthy(ctx, &sentinel, 10 + i);
        ++interrupts_ok;
    }

    /* 1b. Promise microtask preemption and recovery on the EXACT SAME JSContext */
    {
        static const char enqueue_src[] =
            "globalThis.__job_started = 0;\n"
            "globalThis.__job_finished = 0;\n"
            "function spinJob() {\n"
            "  globalThis.__job_started++;\n"
            "  let acc = 0;\n"
            "  for (let k = 0; k < 500000; k++) acc = (acc + k) | 0;\n"
            "  globalThis.__job_finished++;\n"
            "  Promise.resolve().then(spinJob);\n"
            "}\n"
            "Promise.resolve().then(spinJob);\n"
            "globalThis.__job_started;\n";
        /* Step A: Queue the job with interrupt handler disabled; verify queued and not yet run. */
        STAB_CHECK(eval_int32(ctx, enqueue_src, "int_job_enqueue.js") == 0);
        STAB_CHECK(JS_IsJobPending(rt) == 1);

        /* Step B: Arm interrupt handler and execute pending job; must abort inside job execution. */
        InterruptState st = {.limit = 2, .ticks = 0, .triggered = 0};
        JS_SetInterruptHandler(rt, interrupt_cb, &st);
        JSContext *jctx = NULL;
        int jr = 0;
        while ((jr = JS_ExecutePendingJob(rt, &jctx)) > 0) {
            /* keep draining until interrupt trips */
        }
        JS_SetInterruptHandler(rt, NULL, NULL);

        STAB_CHECK(jr < 0);
        STAB_CHECK(jctx == ctx);
        STAB_CHECK(st.triggered == 1);
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        STAB_CHECK(msg != NULL && strstr(msg, "interrupted") != NULL);
        JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);

        /* Verify the job actually started and was preempted before finishing/re-queuing. */
        STAB_CHECK(eval_int32(ctx, "globalThis.__job_started;", "<job_chk>") >= 1);
        STAB_CHECK(eval_int32(ctx, "globalThis.__job_finished;", "<job_chk>") == 0);
        STAB_CHECK(JS_IsJobPending(rt) == 0);

        /* Step C: Verify SAME context health AND a fresh Promise job succeeding to completion. */
        assert_same_context_healthy(ctx, &sentinel, 17);
        static const char recover_job_src[] =
            "Promise.resolve(19).then(v => { globalThis.__sentinel += v; });";
        JSValue pv = JS_Eval(ctx, recover_job_src, sizeof(recover_job_src) - 1, "job_recover.js",
                             JS_EVAL_TYPE_GLOBAL);
        STAB_CHECK(!JS_IsException(pv));
        JS_FreeValue(ctx, pv);
        STAB_CHECK(JS_IsJobPending(rt) == 1);
        int executed = 0;
        while ((jr = JS_ExecutePendingJob(rt, &jctx)) > 0) {
            STAB_CHECK(jctx == ctx);
            ++executed;
        }
        STAB_CHECK(jr == 0 && executed >= 1);
        sentinel += 19;
        STAB_CHECK(eval_int32(ctx, "globalThis.__sentinel;", "<job_done>") == sentinel);
        ++interrupts_ok;
    }

    /* 2. Stack limit exhaustion across 5 call / unwind mechanisms on the SAME context */
    JS_SetMaxStackSize(rt, 96u * 1024u);
    static const char *const STACK_SCRIPTS[5] = {
        "function f(n) { return f(n + 1) + 1; } f(0);",
        "class Node { constructor(n) { this.n = n; this.next = new Node(n + 1); } } new Node(0);",
        "function r(n) { return Reflect.apply(r, null, [n + 1]); } r(0);",
        "const p = new Proxy(function(){}, { apply(t, th, a) { return p(a[0] + 1); } }); p(0);",
        "let fin = 0; function g(n) { try { return g(n + 1); } finally { fin++; } } g(0);",
    };
    int stack_ok = 0;
    for (int i = 0; i < 5; ++i) {
        expect_exception_and_clear(ctx, STACK_SCRIPTS[i], "stack.js", "stack");
        assert_same_context_healthy(ctx, &sentinel, 20 + i);
        ++stack_ok;
    }
    JS_SetMaxStackSize(rt, 512u * 1024u);

    /* 3a. Built-in negative controls: ordinary TypeError, string-length limit, low-occupancy
     * `throw null;`, and high-occupancy (1.5 MiB retained ArrayBuffer) `throw null;` MUST NOT
     * count as quota-induced OOM. */
    const size_t tight_quota = 3u * 1024u * 1024u;
    const size_t generous_quota = 32u * 1024u * 1024u;
    static const QuotaWorkload NEG_TYPEERROR = {
        "neg_typeerror.js",
        "(() => { throw new TypeError('ordinary'); })()",
        0,
    };
    static const QuotaWorkload NEG_STR_LIMIT = {
        "neg_str_limit.js",
        "(() => { return 'a'.repeat(0x7fffffff).length; })()",
        0,
    };
    static const QuotaWorkload NEG_THROW_NULL = {
        "neg_throw_null.js",
        "(() => { throw null; })()",
        0,
    };
    STAB_CHECK(run_paired_quota_oom_check(rt, ctx, &alloc, tight_quota, generous_quota,
                                          &NEG_TYPEERROR) == 0);
    STAB_CHECK(run_paired_quota_oom_check(rt, ctx, &alloc, tight_quota, generous_quota,
                                          &NEG_STR_LIMIT) == 0);
    STAB_CHECK(run_paired_quota_oom_check(rt, ctx, &alloc, tight_quota, generous_quota,
                                          &NEG_THROW_NULL) == 0);

    /* High-occupancy control: hold 1.5 MiB live ArrayBuffer in the same context, then `throw null`. */
    {
        static const char hold_src[] =
            "globalThis.__hold = new ArrayBuffer(1536 * 1024); globalThis.__hold.byteLength;";
        static const char release_src[] = "delete globalThis.__hold; 1;";
        STAB_CHECK(eval_int32(ctx, hold_src, "<hold_1536k>") == 1536 * 1024);
        STAB_CHECK(alloc.bytes >= 1536u * 1024u);
        STAB_CHECK(run_paired_quota_oom_check(rt, ctx, &alloc, tight_quota, generous_quota,
                                              &NEG_THROW_NULL) == 0);
        STAB_CHECK(eval_int32(ctx, release_src, "<release_1536k>") == 1);
        JS_RunGC(rt);
    }
    assert_same_context_healthy(ctx, &sentinel, 3);

    /* 3b. Repeated verified memory-limit wall hits on the SAME JSContext across 5 distinct
     * bounded workloads (including a single immediate 4 MiB ArrayBuffer rejection). */
    static const QuotaWorkload OOM_BOMBS[5] = {
        {
            "oom_objects.js",
            "(() => { const a = []; for (let i = 0; i < 35000; i++) a.push({ v: i, s: 'item-' + i }); return a.length; })()",
            35000,
        },
        {
            "oom_strings.js",
            "(() => { const a = []; for (let i = 0; i < 2400; i++) a.push('x'.repeat(2048)); return a.length; })()",
            2400,
        },
        {
            "oom_map.js",
            "(() => { const m = new Map(); for (let i = 0; i < 24000; i++) m.set('key_' + i, [i, i + 1]); return m.size; })()",
            24000,
        },
        {
            "oom_json.js",
            "(() => { let o = { d: 1234567890 }; for (let i = 0; i < 17; i++) o = { l: o, r: o }; return JSON.stringify(o).length; })()",
            3538933,
        },
        {
            "oom_single_4m.js",
            "(() => { return new ArrayBuffer(4 * 1024 * 1024).byteLength; })()",
            4194304,
        },
    };
    int oom_ok = 0;
    for (int i = 0; i < 20; ++i) {
        int hit = run_paired_quota_oom_check(rt, ctx, &alloc, tight_quota, generous_quota,
                                             &OOM_BOMBS[i % 5]);
        STAB_CHECK(hit == 1);
        JS_RunGC(rt);
        (void)JS_PurgePropertyIC(rt);
        assert_same_context_healthy(ctx, &sentinel, 1);
        ++oom_ok;
    }

    JS_FreeContext(ctx);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeRuntime(rt);

    STAB_CHECK(alloc.live == 0);
    STAB_CHECK(alloc.bytes == 0);

    printf("STABILITY_FAULT_RECOVERY_OK interrupts=%d stack_overflows=%d oom_bombs=%d "
           "neg_controls=4 live=0 bytes=0\n",
           interrupts_ok, stack_ok, oom_ok);
    return 0;
}
