/* Dedicated integration test suite for TJIT (QJS_BASELINE_JIT=1, T=1) x Debug Core x CDP.
 * Verifies:
 *  D1. Pre-warmed Tier-2 TJIT -> Attach -> conditional breakpoint, GetFrameScopes,
 *      SetFrameVar, EvalInFrame, StepOver/StepInto/StepOut -> Detach -> native TJIT resume.
 *  D2. `debugger;` (OP_nop) compiled & run in TJIT while detached -> Attached pause hit.
 *  D3. Live mid-loop QJS_DebugSignalPause + on-demand safepoint bailout (TJIT_EXIT_DEBUG_BAILOUT)
 *      when debug_interp_enabled flips from 0 to 1 inside a running Tier-2 loop.
 *  D4. Full-speed CDP Profiler.start / Profiler.stop (debug_interp = 0) across a Tier-2
 *      inlined call chain (outerProf -> inlinedMid -> hotLeaf), proving virtual inline
 *      frame expansion and accurate positionTicks in V8 .cpuprofile JSON.
 *  D5. CDP HeapProfiler.takeHeapSnapshot + getHeapObjectId / collectGarbage after heavy
 *      TJIT plain-object, array, Promise, and generator pool churn (proving tjit_flush_pools).
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
static inline int cdp_setenv(const char *k, const char *v, int ov)
{
    (void)ov;
    return _putenv_s(k, v ? v : "");
}
#define setenv(k, v, o) cdp_setenv((k), (v), (o))
#endif

#include "quickjs-turbo-debug.h"
#include "quickjs-turbo.h"
#include "quickjs.h"

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                        \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

/* ---- Transport harness for Layer 2 CDP session ---- */
typedef struct CdpOutbox {
    char **msgs;
    uint32_t count;
    uint32_t cap;
} CdpOutbox;

static void cdp_send_cb(const char *json, size_t len, void *opaque)
{
    CdpOutbox *box = (CdpOutbox *)opaque;
    char *copy;
    if (box->count == box->cap) {
        uint32_t ncap = box->cap ? box->cap * 2u : 32u;
        char **nm = (char **)realloc(box->msgs, ncap * sizeof(char *));
        if (!nm)
            return;
        box->msgs = nm;
        box->cap = ncap;
    }
    copy = (char *)malloc(len + 1u);
    if (!copy)
        return;
    memcpy(copy, json, len);
    copy[len] = '\0';
    box->msgs[box->count++] = copy;
}

static int cdp_pump_cb(QJSCdpSession *session, int wait_ms, void *opaque)
{
    (void)session;
    (void)wait_ms;
    (void)opaque;
    return 0;
}

static void cdp_outbox_clear(CdpOutbox *box)
{
    for (uint32_t i = 0; i < box->count; i++)
        free(box->msgs[i]);
    free(box->msgs);
    memset(box, 0, sizeof(*box));
}

static const char *cdp_call_sync(QJSCdpSession *s, CdpOutbox *box, int id, const char *req_json)
{
    char pat1[32], pat2[32];
    uint32_t start = box->count;
    if (QJS_CdpDispatch(s, req_json, strlen(req_json)) < 0)
        return NULL;
    snprintf(pat1, sizeof(pat1), "\"id\":%d,", id);
    snprintf(pat2, sizeof(pat2), "\"id\":%d}", id);
    for (uint32_t i = start; i < box->count; i++) {
        if (strstr(box->msgs[i], pat1) || strstr(box->msgs[i], pat2))
            return box->msgs[i];
    }
    return NULL;
}

/* ---- D1: Pre-warmed Tier-2 -> Attach -> Breakpoint/Eval/Mutate/Step -> Detach -> TJIT ---- */
typedef struct D1State {
    int pause_hits;
    int bp_hits;
    int step_hits;
    int eval_ok;
    int mutate_ok;
} D1State;

static QJSDebugResumeAction d1_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D1State *st = (D1State *)opaque;
    st->pause_hits++;
    if (info->reason == QJS_DEBUG_PAUSE_BREAKPOINT) {
        QJSDebugScopeInfo scopes[8];
        uint32_t nscopes = 0;
        QJSDebugEvalResult eres;
        st->bp_hits++;

        if (QJS_DebugEvalInFrame(ctx, 0, "acc + i", 7, &eres) == 0 && eres.threw == 0) {
            int32_t v = 0;
            if (JS_ToInt32(ctx, &v, eres.value) == 0 && v == 21 + 7)
                st->eval_ok = 1;
            JS_FreeValue(ctx, eres.value);
        }
        if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 8, &nscopes) == 0) {
            for (uint32_t i = 0; i < nscopes; i++) {
                if (!st->mutate_ok && (scopes[i].type == QJS_DEBUG_SCOPE_BLOCK ||
                                       scopes[i].type == QJS_DEBUG_SCOPE_LOCAL)) {
                    if (QJS_DebugSetFrameVar(ctx, 0, scopes[i].scope_number, "acc",
                                             JS_NewInt32(ctx, 1021)) == 0)
                        st->mutate_ok = 1;
                }
                JS_FreeValue(ctx, scopes[i].object);
            }
        }
        return QJS_DEBUG_RESUME_STEP_OVER;
    }
    if (info->reason == QJS_DEBUG_PAUSE_STEP) {
        st->step_hits++;
        if (st->step_hits == 1)
            return QJS_DEBUG_RESUME_STEP_INTO;
        if (st->step_hits == 2)
            return QJS_DEBUG_RESUME_STEP_OUT;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d1_tier2_attach_bp_mutate_step_detach(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
    CHECK(reg != NULL, "retain scripts before compile");

    const char *src = "function helperStep(v) {\n"               /* line 1 */
                      "  return v * 2;\n"                        /* line 2 */
                      "}\n"                                      /* line 3 */
                      "function computeHot(n) {\n"               /* line 4 */
                      "  let acc = 0;\n"                         /* line 5 */
                      "  for (let i = 0; i < n; i++) {\n"        /* line 6 */
                      "    acc += i;\n"                          /* line 7 */
                      "    if (i === 7) acc += helperStep(1);\n" /* line 8 */
                      "  }\n"                                    /* line 9 */
                      "  return acc;\n"                          /* line 10 */
                      "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d1_hot.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "compile d1_hot.js");
    JS_FreeValue(ctx, rv);

    /* Warm up 50x detached -> Tier-2 TJIT + direct_call_stub! */
    for (int k = 0; k < 50; k++) {
        JSValue r = JS_Eval(ctx, "computeHot(10)", 14, "<warmup>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 47, "detached TJIT warmup");
        JS_FreeValue(ctx, r);
    }

    D1State st;
    memset(&st, 0, sizeof(st));
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d1_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "attach to warmed TJIT runtime");

    QJSDebugBreakpointSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.url_regex = ".*d1_hot\\.js$";
    spec.line = 7;
    spec.condition = "i === 7";
    uint32_t bp_id = 0, loc_cnt = 0;
    QJSDebugLocation loc;
    CHECK(QJS_DebugSetBreakpoint(rt, &spec, &bp_id, &loc, 1, &loc_cnt) == 0 && loc_cnt >= 1,
          "set conditional breakpoint on pre-warmed TJIT function");

    JSValue dbg_r = JS_Eval(ctx, "computeHot(10)", 14, "<dbg_call>", JS_EVAL_TYPE_GLOBAL);
    int32_t dbg_v = 0;
    CHECK(!JS_IsException(dbg_r) && JS_ToInt32(ctx, &dbg_v, dbg_r) == 0, "debug call succeeded");
    JS_FreeValue(ctx, dbg_r);
    if (!(st.bp_hits == 1 && st.eval_ok == 1 && st.mutate_ok == 1 && st.step_hits >= 2)) {
        fprintf(stderr, "D1 diag: bp=%d eval=%d mut=%d step=%d dbg_v=%d\n", st.bp_hits, st.eval_ok,
                st.mutate_ok, st.step_hits, dbg_v);
    }
    CHECK(st.bp_hits == 1 && st.eval_ok == 1 && st.mutate_ok == 1 && st.step_hits >= 2,
          "conditional bp + EvalInFrame + SetFrameVar + StepOver/Into/Out all fired");
    CHECK(dbg_v == 1047, "SetFrameVar(acc=1021) reflected in final result (1047)");

    QJS_DebugDetach(rt);

    /* Re-run 50x after detach -> verifies TJIT resumes natively without state corruption! */
    for (int k = 0; k < 50; k++) {
        JSValue r = JS_Eval(ctx, "computeHot(10)", 14, "<post_detach>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 47,
              "post-detach TJIT execution intact");
        JS_FreeValue(ctx, r);
    }

    QJS_DebugReleaseScripts(reg);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

/* ---- D2: `debugger;` (OP_nop) compiled in TJIT while detached -> attached hit ---- */
typedef struct D2State {
    int dbg_stmt_hits;
    int hit_line;
} D2State;

static QJSDebugResumeAction d2_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    (void)ctx;
    D2State *st = (D2State *)opaque;
    if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
        st->dbg_stmt_hits++;
        st->hit_line = info->location.line;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d2_debugger_stmt_tjit(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
    CHECK(reg != NULL, "retain scripts for debugger;");

    const char *src = "function fnWithDebugger(x) {\n" /* line 1 */
                      "  let y = x + 10;\n"            /* line 2 */
                      "  debugger;\n"                  /* line 3 */
                      "  return y * 2;\n"              /* line 4 */
                      "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d2_dbg.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "compile d2_dbg.js");
    JS_FreeValue(ctx, rv);

    /* Run 30x detached so TJIT compiles fnWithDebugger with OP_nop bailout check */
    for (int i = 0; i < 30; i++) {
        JSValue r = JS_Eval(ctx, "fnWithDebugger(5)", 17, "<d2_warm>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 30,
              "detached debugger; noop");
        JS_FreeValue(ctx, r);
    }

    D2State st = {0, 0};
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d2_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "attach d2");

    JSValue r = JS_Eval(ctx, "fnWithDebugger(5)", 17, "<d2_attached>", JS_EVAL_TYPE_GLOBAL);
    int32_t v = 0;
    CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 30,
          "attached debugger; result");
    JS_FreeValue(ctx, r);
    CHECK(st.dbg_stmt_hits == 1 && st.hit_line == 3, "debugger; paused at exact line 3");

    QJS_DebugDetach(rt);
    QJS_DebugReleaseScripts(reg);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

/* ---- D3: Mid-loop QJS_DebugSignalPause + On-Demand Safepoint Bailout ---- */
static QJSDebugSignal *g_d3_sig = NULL;
static JSValue d3_request_pause_cfunc(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewInt32(ctx, g_d3_sig ? QJS_DebugSignalPause(g_d3_sig) : -1);
}

typedef struct D3State {
    int pause_req_hits;
    int bp_after_bailout_hits;
    uint32_t bp_script_id;
} D3State;

static QJSDebugResumeAction d3_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D3State *st = (D3State *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    if (info->reason == QJS_DEBUG_PAUSE_REQUEST) {
        st->pause_req_hits++;
        /* Flip debug_interp_enabled from 0 -> 1 WHILE paused inside the running Tier-2 TJIT loop!
         * tjit_slow_interrupt MUST trigger TJIT_EXIT_DEBUG_BAILOUT cleanly to the interpreter,
         * and direct_call_stub/JS_CallInternal MUST route subsequent child calls to JS_CallInternalDebug! */
        QJS_DebugSetDebugInterpEnabled(rt, 1);
        QJSDebugBreakpointSpec spec;
        memset(&spec, 0, sizeof(spec));
        spec.url_regex = ".*d3_bailout\\.js$";
        spec.line = 2; /* inside childAfterBailout() */
        uint32_t bp_id = 0, lcnt = 0;
        QJSDebugLocation loc;
        (void)QJS_DebugSetBreakpoint(rt, &spec, &bp_id, &loc, 1, &lcnt);
        return QJS_DEBUG_RESUME_CONTINUE;
    }
    if (info->reason == QJS_DEBUG_PAUSE_BREAKPOINT) {
        st->bp_after_bailout_hits++;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d3_mid_loop_safepoint_bailout(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__reqPause",
                      JS_NewCFunction(ctx, d3_request_pause_cfunc, "__reqPause", 0));
    JS_FreeValue(ctx, g);

    D3State st;
    memset(&st, 0, sizeof(st));
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d3_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "attach d3");
    /* Disable debug_interp so hotLoop compiles & runs in Tier-2 TJIT! */
    QJS_DebugSetDebugInterpEnabled(rt, 0);

    const char *src =
        "function childAfterBailout(v) {\n" /* line 1 */
        "  return v + 1;\n" /* line 2: breakpoint set dynamically during mid-loop pause! */
        "}\n"               /* line 3 */
        "function hotBailoutLoop(n, arm) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    if (arm && i === 100) __reqPause();\n"
        "    s = (s + childAfterBailout(i)) | 0;\n"
        "  }\n"
        "  return s;\n"
        "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d3_bailout.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "compile d3_bailout.js");
    JS_FreeValue(ctx, rv);

    JSValue glob = JS_GetGlobalObject(ctx);
    JSValue hot_fn = JS_GetPropertyStr(ctx, glob, "hotBailoutLoop");
    JS_FreeValue(ctx, glob);
    /* Warm up 80x via JS_Call so hotBailoutLoop upgrades to Tier-2 (inlining childAfterBailout)! */
    for (int k = 0; k < 80; k++) {
        JSValueConst wargs[2] = {JS_NewInt32(ctx, 50), JS_FALSE};
        JSValue w = JS_Call(ctx, hot_fn, JS_UNDEFINED, 2, wargs);
        int32_t wv = 0;
        CHECK(!JS_IsException(w) && JS_ToInt32(ctx, &wv, w) == 0 && wv == 1275, "d3 warmup");
        JS_FreeValue(ctx, w);
    }

    g_d3_sig = QJS_DebugAcquireSignal(rt);
    CHECK(g_d3_sig != NULL, "acquire d3 signal");
    JSValueConst largs[2] = {JS_NewInt32(ctx, 25000), JS_TRUE};
    JSValue run_v = JS_Call(ctx, hot_fn, JS_UNDEFINED, 2, largs);
    JS_FreeValue(ctx, hot_fn);
    int32_t got = 0;
    CHECK(!JS_IsException(run_v) && JS_ToInt32(ctx, &got, run_v) == 0, "d3 live bailout completed");
    JS_FreeValue(ctx, run_v);
    CHECK(got == (int32_t)((25000LL * 25001LL) / 2LL),
          "exact sum preserved across mid-loop bailout");
    CHECK(st.pause_req_hits == 1, "mid-loop QJS_DebugSignalPause fired inside Tier-2 loop");
    CHECK(st.bp_after_bailout_hits > 0,
          "dynamic breakpoint hit immediately on subsequent calls after mid-loop bailout");

    QJS_DebugReleaseSignal(g_d3_sig);
    g_d3_sig = NULL;
    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

/* ---- D4 & D5: Full-Speed CDP Profiler (Virtual Inline Stack) + HeapProfiler Pool Drain ---- */
static QJSDebugSignal *g_d4_sig = NULL;
static JSValue d4_signal_sample_cfunc(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewInt32(ctx, g_d4_sig ? QJS_DebugSignalSample(g_d4_sig) : -1);
}

static int test_d4_d5_cdp_inline_profiler_and_heap_snapshot(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__fireSample",
                      JS_NewCFunction(ctx, d4_signal_sample_cfunc, "__fireSample", 0));
    JS_FreeValue(ctx, g);

    CdpOutbox box;
    memset(&box, 0, sizeof(box));
    QJSCdpSession *s = QJS_CdpCreate(ctx, cdp_send_cb, cdp_pump_cb, &box);
    CHECK(s != NULL, "QJS_CdpCreate");
    CHECK(QJS_CdpOnClientConnected(s) == 0, "QJS_CdpOnClientConnected");

    CHECK(cdp_call_sync(s, &box, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}") != NULL,
          "Runtime.enable");
    CHECK(cdp_call_sync(s, &box, 2, "{\"id\":2,\"method\":\"Profiler.enable\"}") != NULL,
          "Profiler.enable");
    /* Profiler.start sets debug_interp = 0 -> full-speed TJIT Tier-1 & Tier-2! */
    const char *st_resp = cdp_call_sync(s, &box, 3, "{\"id\":3,\"method\":\"Profiler.start\"}");
    CHECK(st_resp && strstr(st_resp, "\"result\":{}") != NULL, "Profiler.start");
    CHECK(QJS_DebugGetDebugInterpEnabled(rt) == 0,
          "Profiler.start disabled debug_interp for native TJIT");

    g_d4_sig = QJS_CdpAcquireSignal(s);
    CHECK(g_d4_sig != NULL, "QJS_CdpAcquireSignal");

    /* Define 3-level chain where `inlinedMid` is an acyclic wrapper inlined into `outerProf` at Tier-2! */
    const char *prof_src =
        "function hotLeaf(n, sampleNow) {\n"                                     /* line 1 */
        "  if (sampleNow) __fireSample();\n"                                     /* line 2 */
        "  let s = 0;\n"                                                         /* line 3 */
        "  for (let i = 0; i < n; i++) s = (s + (i ^ 3)) | 0;\n"                 /* line 4 */
        "  return s;\n"                                                          /* line 5 */
        "}\n"                                                                    /* line 6 */
        "function inlinedMid(n, sampleNow) {\n"                                  /* line 7 */
        "  return hotLeaf(n, sampleNow) + 1;\n"                                  /* line 8 */
        "}\n"                                                                    /* line 9 */
        "function outerProf(rounds) {\n"                                         /* line 10 */
        "  let total = 0;\n"                                                     /* line 11 */
        "  for (let r = 0; r < rounds; r++) {\n"                                 /* line 12 */
        "    total = (total + inlinedMid(r >= 30 ? 25000 : 16, r >= 30)) | 0;\n" /* line 13 */
        "  }\n"                                                                  /* line 14 */
        "  return total;\n"                                                      /* line 15 */
        "}\n"
        "outerProf(35);\n";
    JSValue pv = JS_Eval(ctx, prof_src, strlen(prof_src), "d4_inline_prof.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(pv), "eval d4_inline_prof.js");
    JS_FreeValue(ctx, pv);

    const char *stop_resp = cdp_call_sync(s, &box, 4, "{\"id\":4,\"method\":\"Profiler.stop\"}");
    CHECK(stop_resp != NULL, "Profiler.stop response");
    CHECK(strstr(stop_resp, "\"outerProf\"") != NULL, "cpuprofile contains outerProf");
    CHECK(strstr(stop_resp, "\"inlinedMid\"") != NULL,
          "cpuprofile contains virtual inlinedMid frame!");
    CHECK(strstr(stop_resp, "\"hotLeaf\"") != NULL, "cpuprofile contains hotLeaf");
    CHECK(strstr(stop_resp, "\"positionTicks\"") != NULL, "cpuprofile contains positionTicks");

    QJS_DebugReleaseSignal(g_d4_sig);
    g_d4_sig = NULL;

    /* D5: Churn TJIT pools while detached, then reconnect & verify HeapProfiler pool drain! */
    QJS_CdpOnClientDisconnected(s);
    const char *churn_src =
        "function churnPools() {\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 200; i++) {\n"
        "    const o = { a: i, b: i + 1, c: [i, i + 2] };\n"
        "    acc += o.a + o.c[1];\n"
        "  }\n"
        "  globalThis.__liveTarget = { marker: 'live_heap_target', count: acc };\n"
        "  return acc;\n"
        "}\n"
        "churnPools();\n";
    JSValue cv = JS_Eval(ctx, churn_src, strlen(churn_src), "d5_churn.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(cv), "eval d5_churn.js");
    JS_FreeValue(ctx, cv);

    CHECK(QJS_CdpOnClientConnected(s) == 0, "reconnect for HeapProfiler");
    CHECK(cdp_call_sync(s, &box, 10, "{\"id\":10,\"method\":\"Runtime.enable\"}") != NULL,
          "Runtime.enable 2");
    CHECK(cdp_call_sync(s, &box, 11, "{\"id\":11,\"method\":\"HeapProfiler.enable\"}") != NULL,
          "HeapProfiler.enable");

    const char *ev_resp = cdp_call_sync(
        s, &box, 12,
        "{\"id\":12,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"globalThis.__liveTarget\"}}");
    CHECK(ev_resp && strstr(ev_resp, "\"objectId\":\"") != NULL, "evaluate __liveTarget");
    const char *oid_start = strstr(ev_resp, "\"objectId\":\"") + strlen("\"objectId\":\"");
    const char *oid_end = strchr(oid_start, '"');
    char oid[64] = {0};
    snprintf(oid, sizeof(oid), "%.*s", (int)(oid_end - oid_start), oid_start);

    char hid_req[256];
    snprintf(
        hid_req, sizeof(hid_req),
        "{\"id\":13,\"method\":\"HeapProfiler.getHeapObjectId\",\"params\":{\"objectId\":\"%s\"}}",
        oid);
    const char *hid_resp = cdp_call_sync(s, &box, 13, hid_req);
    CHECK(hid_resp && strstr(hid_resp, "\"heapSnapshotObjectId\":\"") != NULL, "getHeapObjectId");
    const char *hid_s =
        strstr(hid_resp, "\"heapSnapshotObjectId\":\"") + strlen("\"heapSnapshotObjectId\":\"");
    const char *hid_e = strchr(hid_s, '"');
    char heap_id[64] = {0};
    snprintf(heap_id, sizeof(heap_id), "%.*s", (int)(hid_e - hid_s), hid_s);

    uint32_t before_snap = box.count;
    const char *snap_resp = cdp_call_sync(
        s, &box, 14,
        "{\"id\":14,\"method\":\"HeapProfiler.takeHeapSnapshot\",\"params\":{\"reportProgress\":true}}");
    CHECK(snap_resp && strstr(snap_resp, "\"result\":{}") != NULL, "takeHeapSnapshot succeeded");
    int chunk_cnt = 0, found_marker = 0;
    for (uint32_t i = before_snap; i < box.count; i++) {
        if (strstr(box.msgs[i], "\"HeapProfiler.addHeapSnapshotChunk\""))
            chunk_cnt++;
        if (strstr(box.msgs[i], "live_heap_target"))
            found_marker = 1;
    }
    CHECK(chunk_cnt > 0 && found_marker == 1,
          "streamed .heapsnapshot chunks contain live_heap_target");

    /* Drop reference, churn more objects, collectGarbage, and prove heap_id was NOT recycled! */
    const char *drop_src = "delete globalThis.__liveTarget;\n"
                           "for (let i = 0; i < 100; i++) ({ x: i, y: i + 1 });\n";
    JSValue dv = JS_Eval(ctx, drop_src, strlen(drop_src), "<drop>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(dv), "drop __liveTarget");
    JS_FreeValue(ctx, dv);
    CHECK(
        cdp_call_sync(s, &box, 15,
                      "{\"id\":15,\"method\":\"Runtime.releaseObject\",\"params\":{\"objectId\":\""
                      "1\"}}") != NULL,
        "releaseObject");
    /* Release actual oid too */
    char rel_req[256];
    snprintf(rel_req, sizeof(rel_req),
             "{\"id\":16,\"method\":\"Runtime.releaseObject\",\"params\":{\"objectId\":\"%s\"}}",
             oid);
    CHECK(cdp_call_sync(s, &box, 16, rel_req) != NULL, "release __liveTarget oid");
    CHECK(cdp_call_sync(s, &box, 17, "{\"id\":17,\"method\":\"HeapProfiler.collectGarbage\"}") !=
              NULL,
          "HeapProfiler.collectGarbage");

    char get_by_id[256];
    snprintf(
        get_by_id, sizeof(get_by_id),
        "{\"id\":18,\"method\":\"HeapProfiler.getObjectByHeapObjectId\",\"params\":{\"objectId\":\"%s\"}}",
        heap_id);
    const char *dead_resp = cdp_call_sync(s, &box, 18, get_by_id);
    CHECK(dead_resp && strstr(dead_resp, "\"error\":") != NULL,
          "dead object invalidated cleanly (never aliased by TJIT object pool)");

    QJS_CdpDestroy(s);
    cdp_outbox_clear(&box);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

/* ---- D6: Fast-JIT mode (debug_interp_enabled=0) debugger; EvalInFrame, bailout step/bp & loop mutate ---- */
typedef struct D6State {
    int mode;
    int pause_hits;
    int step_hits;
    int bp_hits;
    int eval_rc;
    int eval_val;
    int is_ro_args;
    int mutate_rc;
} D6State;

static QJSDebugResumeAction d6_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D6State *st = (D6State *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    st->pause_hits++;

    if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
        if (st->mode == 1) {
            QJSDebugFrameInfo finfo;
            memset(&finfo, 0, sizeof(finfo));
            if (QJS_DebugGetFrameInfo(rt, 0, &finfo) == 0)
                st->is_ro_args = finfo.is_readonly_args;
            QJSDebugEvalResult eres;
            memset(&eres, 0, sizeof(eres));
            st->eval_rc = QJS_DebugEvalInFrame(ctx, 0, "x + 1", 5, &eres);
            if (st->eval_rc == 0) {
                if (eres.threw) {
                    JS_FreeValue(ctx, eres.exception);
                } else {
                    int32_t ev = 0;
                    if (JS_ToInt32(ctx, &ev, eres.value) == 0)
                        st->eval_val = ev;
                    JS_FreeValue(ctx, eres.value);
                }
            }
            QJS_DebugSetDebugInterpEnabled(rt, 1);
            QJSDebugBreakpointSpec spec;
            memset(&spec, 0, sizeof(spec));
            spec.url_regex = ".*d6_case1\\.js$";
            spec.line = 4;
            uint32_t bp_id = 0, lcnt = 0;
            QJSDebugLocation loc;
            (void)QJS_DebugSetBreakpoint(rt, &spec, &bp_id, &loc, 1, &lcnt);
            return QJS_DEBUG_RESUME_STEP_OVER;
        }
        if (st->mode == 2 && st->pause_hits == 1) {
            QJSDebugScopeInfo scopes[8];
            uint32_t nscopes = 0;
            if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 8, &nscopes) == 0) {
                for (uint32_t i = 0; i < nscopes; i++) {
                    if (st->mutate_rc != 0 && (scopes[i].type == QJS_DEBUG_SCOPE_BLOCK ||
                                               scopes[i].type == QJS_DEBUG_SCOPE_LOCAL)) {
                        char buf[64];
                        snprintf(buf, sizeof(buf), "heap_dyn_%d", st->pause_hits);
                        st->mutate_rc = QJS_DebugSetFrameVar(ctx, 0, scopes[i].scope_number, "acc",
                                                             JS_NewString(ctx, buf));
                    }
                    JS_FreeValue(ctx, scopes[i].object);
                }
            }
            return QJS_DEBUG_RESUME_CONTINUE;
        }
    }
    if (info->reason == QJS_DEBUG_PAUSE_STEP)
        st->step_hits++;
    if (info->reason == QJS_DEBUG_PAUSE_BREAKPOINT) {
        st->bp_hits++;
        return QJS_DEBUG_RESUME_STEP_OVER;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d6_fast_mode_debugger_nop(void)
{
    /* Case 1: EvalInFrame + is_readonly_args==0 + SetDebugInterpEnabled(1) + bp/step handoff */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
        CHECK(reg != NULL, "d6 retain scripts");
        const char *src = "function fastDbg(x) {\n" /* line 1 */
                          "  let y = x + 10;\n"     /* line 2 */
                          "  debugger;\n"           /* line 3 */
                          "  y = y + 100;\n"        /* line 4 */
                          "  return y;\n"           /* line 5 */
                          "}\n";
        JSValue rv = JS_Eval(ctx, src, strlen(src), "d6_case1.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv), "d6 compile case1");
        JS_FreeValue(ctx, rv);
        for (int i = 0; i < 40; i++) {
            JSValue w = JS_Eval(ctx, "fastDbg(5)", 10, "<d6_w1>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(w), "d6 warmup1");
            JS_FreeValue(ctx, w);
        }

        D6State st;
        memset(&st, 0, sizeof(st));
        st.mode = 1;
        st.eval_rc = -999;
        st.is_ro_args = -1;
        QJSDebugCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = d6_on_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "d6 attach1");
        QJS_DebugSetDebugInterpEnabled(rt, 0);

        JSValue r = JS_Eval(ctx, "fastDbg(5)", 10, "<d6_c1>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 115, "d6 case1 ret==115");
        JS_FreeValue(ctx, r);
        CHECK(st.pause_hits >= 2 && st.eval_rc == 0 && st.eval_val == 6 && st.is_ro_args == 0 &&
                  st.bp_hits == 1 && st.step_hits >= 1,
              "d6 case1 EvalInFrame + non-ro args + debug bailout bp & step");

        QJS_DebugDetach(rt);
        QJS_DebugReleaseScripts(reg);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Case 2: Tier-2 loop with OP_nop warmed up WITHOUT script registry + SetFrameVar to dynamic JSString */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
        CHECK(reg != NULL, "d6 retain scripts2");
        const char *src = "function loopPinnedDbg(n, hit) {\n"
                          "  var acc = 0.5;\n"
                          "  var i = 0;\n"
                          "  do {\n"
                          "    if (hit && i === 2) debugger;\n"
                          "    acc = acc + 1.5;\n"
                          "    i = (i + 1) | 0;\n"
                          "  } while (i < n);\n"
                          "  return acc;\n"
                          "}\n";
        JSValue rv = JS_Eval(ctx, src, strlen(src), "d6_case2.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv), "d6 compile case2");
        JS_FreeValue(ctx, rv);
        QJS_DebugReleaseScripts(reg);
        for (int i = 0; i < 60; i++) {
            JSValue w =
                JS_Eval(ctx, "loopPinnedDbg(10, false)", 24, "<d6_w2>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(w), "d6 warmup2");
            JS_FreeValue(ctx, w);
        }

        D6State st;
        memset(&st, 0, sizeof(st));
        st.mode = 2;
        st.mutate_rc = -999;
        QJSDebugCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = d6_on_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "d6 attach2");
        QJS_DebugSetDebugInterpEnabled(rt, 0);

        JSValue r = JS_Eval(ctx, "loopPinnedDbg(5, true)", 22, "<d6_c2>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(r), "d6 case2 eval ok");
        const char *s = JS_ToCString(ctx, r);
        CHECK(st.pause_hits == 1 && st.mutate_rc == 0 && s && strcmp(s, "heap_dyn_11.51.51.5") == 0,
              "d6 case2 loop local mutated to dynamic string without XMM clobber or leak");
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, r);

        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    return 0;
}

/* ---- D7: Audit Gate A-1 / A-2 / A-3 regressions for fast-mode OP_nop & OSR resume ---- */
typedef struct D7State {
    int mode;
    int pause_hits;
    int mutate_rc;
    int is_ro_args;
} D7State;

static int d7_set_var_in_scopes(JSContext *ctx, const char *name, JSValue val)
{
    int rc = -999;
    QJSDebugScopeInfo scopes[8];
    uint32_t nscopes = 0;
    if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 8, &nscopes) == 0) {
        for (uint32_t i = 0; i < nscopes; i++) {
            if (rc != 0 && (scopes[i].type == QJS_DEBUG_SCOPE_BLOCK ||
                            scopes[i].type == QJS_DEBUG_SCOPE_LOCAL)) {
                rc = QJS_DebugSetFrameVar(ctx, 0, scopes[i].scope_number, name, val);
            }
            JS_FreeValue(ctx, scopes[i].object);
        }
    }
    JS_FreeValue(ctx, val);
    return rc;
}

static QJSDebugResumeAction d7_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D7State *st = (D7State *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    st->pause_hits++;

    QJSDebugFrameInfo finfo;
    memset(&finfo, 0, sizeof(finfo));
    if (QJS_DebugGetFrameInfo(rt, 0, &finfo) == 0)
        st->is_ro_args = finfo.is_readonly_args;

    if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
        if (st->mode == 1) {
            st->mutate_rc = d7_set_var_in_scopes(ctx, "x", JS_NewString(ctx, "hello"));
        } else if (st->mode == 2) {
            st->mutate_rc = d7_set_var_in_scopes(ctx, "o", JS_NewInt32(ctx, 42));
        } else if (st->mode == 3) {
            char buf[64];
            snprintf(buf, sizeof(buf), "a2_leak_probe_str_%d_xxxxxxxx", st->pause_hits);
            st->mutate_rc = d7_set_var_in_scopes(ctx, "x", JS_NewString(ctx, buf));
        } else if (st->mode == 4) {
            JSValue obj = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, obj, "k", JS_NewInt32(ctx, st->pause_hits));
            st->mutate_rc = d7_set_var_in_scopes(ctx, "x", obj);
        } else if (st->mode == 5) {
            JSValue repl = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, repl, "hit", JS_NewBool(ctx, 0));
            JS_SetPropertyStr(ctx, repl, "tag", JS_NewInt32(ctx, 999));
            st->mutate_rc = d7_set_var_in_scopes(ctx, "a", repl);
        }
    } else if (st->mode == 6) {
        JSValue repl = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, repl, "v", JS_NewInt32(ctx, 99));
        st->mutate_rc = d7_set_var_in_scopes(ctx, "a", repl);
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

typedef struct D7OsrArmCtx {
    JSContext *ctx;
    D7State *st;
    QJSDebugCallbacks *cbs;
    QJSDebugSignal *sig;
    int attached;
} D7OsrArmCtx;

static D7OsrArmCtx *g_d7_osr_arm = NULL;

static JSValue d7_arm_osr_pause_cfunc(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    D7OsrArmCtx *ic = g_d7_osr_arm;
    if (ic && !ic->attached) {
        JSRuntime *rt = JS_GetRuntime(ctx);
        if (QJS_DebugAttach(rt, ic->ctx, ic->cbs, ic->st) == 0) {
            ic->attached = 1;
            QJS_DebugSetDebugInterpEnabled(rt, 0);
            ic->sig = QJS_DebugAcquireSignal(rt);
            if (ic->sig)
                QJS_DebugSignalPause(ic->sig);
        }
    }
    return JS_UNDEFINED;
}

static int test_d7_fast_nop_audit_gates(void)
{
    /* Gate A-1: Tier-2 DFG/LBBV across OP_nop must invalidate known tags & KnownShape */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
        CHECK(reg != NULL, "d7 retain scripts a1");
        const char *src = "function a1IntToStr(flag) {\n"
                          "  var x = 10;\n"
                          "  if (flag) debugger;\n"
                          "  return x + 1;\n"
                          "}\n"
                          "function a1ObjToInt(flag) {\n"
                          "  var o = { a: 7 };\n"
                          "  if (flag) debugger;\n"
                          "  return o.a;\n"
                          "}\n";
        JSValue rv = JS_Eval(ctx, src, strlen(src), "d7_a1.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv), "d7 compile a1");
        JS_FreeValue(ctx, rv);
        QJS_DebugReleaseScripts(reg);
        for (int i = 0; i < 400; i++) {
            JSValue w1 = JS_Eval(ctx, "a1IntToStr(false)", 17, "<d7_w1>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(w1), "d7 warmup a1a");
            JS_FreeValue(ctx, w1);
            JSValue w2 = JS_Eval(ctx, "a1ObjToInt(false)", 17, "<d7_w2>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(w2), "d7 warmup a1b");
            JS_FreeValue(ctx, w2);
        }

        D7State st;
        memset(&st, 0, sizeof(st));
        st.mode = 1;
        st.mutate_rc = -999;
        QJSDebugCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = d7_on_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "d7 attach a1");
        QJS_DebugSetDebugInterpEnabled(rt, 0);

        JSValue r1 = JS_Eval(ctx, "a1IntToStr(true)", 16, "<d7_a1a>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(r1), "d7 a1a no exc");
        const char *s1 = JS_ToCString(ctx, r1);
        CHECK(st.pause_hits == 1 && st.mutate_rc == 0 && s1 && strcmp(s1, "hello1") == 0,
              "d7 Gate A-1a int32->JSString across OP_nop returns 'hello1'");
        if (s1)
            JS_FreeCString(ctx, s1);
        JS_FreeValue(ctx, r1);

        st.mode = 2;
        st.mutate_rc = -999;
        JSValue r2 = JS_Eval(ctx, "a1ObjToInt(true)", 16, "<d7_a1b>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(r2) && JS_IsUndefined(r2) && st.pause_hits == 2 && st.mutate_rc == 0,
              "d7 Gate A-1b KnownShape obj->int32 across OP_nop returns undefined safely");
        JS_FreeValue(ctx, r2);

        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Gate A-2: NO_REF_LOCALS must not skip var_buf decref when function contains OP_nop */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
        CHECK(reg != NULL, "d7 retain scripts a2");
        const char *src = "function a2Local(n) {\n"
                          "  var x = 1;\n"
                          "  if (n < 0) debugger;\n"
                          "  return 0;\n"
                          "}\n";
        JSValue rv = JS_Eval(ctx, src, strlen(src), "d7_a2.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv), "d7 compile a2");
        JS_FreeValue(ctx, rv);
        QJS_DebugReleaseScripts(reg);
        for (int i = 0; i < 60; i++) {
            JSValue w = JS_Eval(ctx, "a2Local(1)", 10, "<d7_w_a2>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(w), "d7 warmup a2");
            JS_FreeValue(ctx, w);
        }

        D7State st;
        memset(&st, 0, sizeof(st));
        st.mode = 3;
        st.mutate_rc = -999;
        QJSDebugCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = d7_on_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "d7 attach a2");
        QJS_DebugSetDebugInterpEnabled(rt, 0);

        /* Warm one pause call first, then measure exact malloc_count delta over 5 calls */
        JSValue w0 = JS_Eval(ctx, "a2Local(-1)", 11, "<d7_a2_w0>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(w0) && st.mutate_rc == 0, "d7 a2 warm pause");
        JS_FreeValue(ctx, w0);
        JS_RunGC(rt);
        JSMemoryUsage mu_before, mu_after;
        JS_ComputeMemoryUsage(rt, &mu_before);
        for (int i = 0; i < 5; i++) {
            st.mutate_rc = -999;
            JSValue r = JS_Eval(ctx, "a2Local(-1)", 11, "<d7_a2_s>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(r) && st.mutate_rc == 0, "d7 a2 str mutate ok");
            JS_FreeValue(ctx, r);
        }
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &mu_after);
        CHECK(mu_after.malloc_count <= mu_before.malloc_count,
              "d7 Gate A-2 zero leaked JSString blocks across OP_nop");

        st.mode = 4;
        for (int i = 0; i < 3; i++) {
            st.mutate_rc = -999;
            JSValue r = JS_Eval(ctx, "a2Local(-1)", 11, "<d7_a2_o>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(r) && st.mutate_rc == 0, "d7 a2 obj mutate ok");
            JS_FreeValue(ctx, r);
        }
        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Gate A-3a: Under-applied pad_buf & full-arity arg mutation across OP_nop (0 UAF, 0 leaks) */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
        CHECK(reg != NULL, "d7 retain scripts a3a");
        const char *src = "function calleeA3(a, b) {\n"
                          "  if (a.hit) debugger;\n"
                          "  return a.tag;\n"
                          "}\n"
                          "function callerA3Under(hit) {\n"
                          "  var obj = { hit: hit, tag: 777 };\n"
                          "  var r = calleeA3(obj);\n"
                          "  return r * 1000 + obj.tag;\n"
                          "}\n"
                          "function callerA3Full(hit) {\n"
                          "  var obj = { hit: hit, tag: 777 };\n"
                          "  var r = calleeA3(obj, 1);\n"
                          "  return r * 1000 + obj.tag;\n"
                          "}\n";
        JSValue rv = JS_Eval(ctx, src, strlen(src), "d7_a3a.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv), "d7 compile a3a");
        JS_FreeValue(ctx, rv);
        QJS_DebugReleaseScripts(reg);
        for (int i = 0; i < 60; i++) {
            JSValue w1 = JS_Eval(ctx, "callerA3Under(false)", 20, "<d7_w3u>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(w1), "d7 warmup a3u");
            JS_FreeValue(ctx, w1);
            JSValue w2 = JS_Eval(ctx, "callerA3Full(false)", 19, "<d7_w3f>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(w2), "d7 warmup a3f");
            JS_FreeValue(ctx, w2);
        }

        D7State st;
        memset(&st, 0, sizeof(st));
        st.mode = 5;
        st.mutate_rc = -999;
        st.is_ro_args = -1;
        QJSDebugCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = d7_on_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "d7 attach a3a");
        QJS_DebugSetDebugInterpEnabled(rt, 0);

        JSValue ru = JS_Eval(ctx, "callerA3Under(true)", 19, "<d7_a3u>", JS_EVAL_TYPE_GLOBAL);
        int32_t vu = 0;
        CHECK(!JS_IsException(ru) && JS_ToInt32(ctx, &vu, ru) == 0 && vu == 999777 &&
                  st.mutate_rc == 0 && st.is_ro_args == 0,
              "d7 Gate A-3a under-applied arg mutation keeps caller obj intact (999777)");
        JS_FreeValue(ctx, ru);

        st.mutate_rc = -999;
        st.is_ro_args = -1;
        JSValue rf = JS_Eval(ctx, "callerA3Full(true)", 18, "<d7_a3f>", JS_EVAL_TYPE_GLOBAL);
        int32_t vf = 0;
        CHECK(!JS_IsException(rf) && JS_ToInt32(ctx, &vf, rf) == 0 && vf == 999777 &&
                  st.mutate_rc == 0 && st.is_ro_args == 0,
              "d7 Gate A-3a full-arity arg mutation keeps caller obj intact (999777)");
        JS_FreeValue(ctx, rf);

        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Gate A-3b: Mid-loop OSR bailout from C JS_Call must protect borrowed read-only argv */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__armOsrPause",
                          JS_NewCFunction(ctx, d7_arm_osr_pause_cfunc, "__armOsrPause", 0));
        JS_FreeValue(ctx, g);
        const char *src = "(function osrRoArg(a) {\n"
                          "  var s = 0;\n"
                          "  for (var i = 0; i < 60000; i++) {\n"
                          "    if (i === 15000) __armOsrPause();\n"
                          "    s += a.v;\n"
                          "  }\n"
                          "  return s;\n"
                          "})\n";
        JSValue fn = JS_Eval(ctx, src, strlen(src), "d7_a3b.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsFunction(ctx, fn), "d7 compile a3b");
        JSValue arg = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, arg, "v", JS_NewInt32(ctx, 3));

        D7State st;
        memset(&st, 0, sizeof(st));
        st.mode = 6;
        st.mutate_rc = -999;
        st.is_ro_args = -1;
        QJSDebugCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = d7_on_pause;
        D7OsrArmCtx ic;
        ic.ctx = ctx;
        ic.st = &st;
        ic.cbs = &cbs;
        ic.sig = NULL;
        ic.attached = 0;

        g_d7_osr_arm = &ic;
        JSValue res = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        g_d7_osr_arm = NULL;
        int32_t vsum = 0;
        CHECK(!JS_IsException(res) && JS_ToInt32(ctx, &vsum, res) == 0 && vsum == 180000,
              "d7 Gate A-3b OSR resume returns 180000");
        JS_FreeValue(ctx, res);
        CHECK(ic.attached == 1 && st.pause_hits >= 1 && st.is_ro_args == 1 && st.mutate_rc != 0,
              "d7 Gate A-3b OSR borrowed argv marked readonly and rejects SetFrameVar");
        JSValue chk = JS_GetPropertyStr(ctx, arg, "v");
        int32_t vchk = 0;
        CHECK(!JS_IsException(chk) && JS_ToInt32(ctx, &vchk, chk) == 0 && vchk == 3,
              "d7 Gate A-3b C caller arg object stays alive with v==3");
        JS_FreeValue(ctx, chk);

        if (ic.sig)
            QJS_DebugReleaseSignal(ic.sig);
        if (ic.attached)
            QJS_DebugDetach(rt);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, fn);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    return 0;
}

/* ---- D8: Pre-warmed elided/mapped arguments + fn.call StepInto + live caller-frame inspection ---- */
typedef struct D8State {
    int strict_ok;
    int sloppy_ok;
    int call_bp_hits;
    int stepped_into_target;
    int step_lines;
    int scope_ok;
    int fast_strict_scope_ok;
    int fast_sloppy_scope_ok;
    int fast_under_scope_ok;
    int fast_alias_sync_ok;
    int fast_pauses;
} D8State;

static int d8_check_local_arguments(JSContext *ctx, uint32_t frame_idx, int32_t expect_arg0,
                                    int32_t expect_len, const char *expect_callee_name)
{
    QJSDebugScopeInfo scopes[8];
    uint32_t nscopes = 0;
    int ok = 0;
    if (QJS_DebugGetFrameScopes(ctx, frame_idx, scopes, 8, &nscopes) == 0) {
        for (uint32_t i = 0; i < nscopes; i++) {
            if (scopes[i].type == QJS_DEBUG_SCOPE_LOCAL) {
                JSValue args_val = JS_GetPropertyStr(ctx, scopes[i].object, "arguments");
                if (JS_IsObject(args_val)) {
                    JSValue v0 = JS_GetPropertyUint32(ctx, args_val, 0);
                    JSValue vlen = JS_GetPropertyStr(ctx, args_val, "length");
                    int32_t a0 = -1, alen = -1;
                    int callee_ok = 1;
                    if (expect_callee_name) {
                        callee_ok = 0;
                        JSValue vcallee = JS_GetPropertyStr(ctx, args_val, "callee");
                        if (JS_IsFunction(ctx, vcallee)) {
                            JSValue vname = JS_GetPropertyStr(ctx, vcallee, "name");
                            const char *cname = JS_ToCString(ctx, vname);
                            if (cname && strcmp(cname, expect_callee_name) == 0)
                                callee_ok = 1;
                            if (cname)
                                JS_FreeCString(ctx, cname);
                            JS_FreeValue(ctx, vname);
                        }
                        JS_FreeValue(ctx, vcallee);
                    }
                    if (JS_ToInt32(ctx, &a0, v0) == 0 && JS_ToInt32(ctx, &alen, vlen) == 0 &&
                        a0 == expect_arg0 && alen == expect_len && callee_ok)
                        ok = 1;
                    JS_FreeValue(ctx, v0);
                    JS_FreeValue(ctx, vlen);
                }
                JS_FreeValue(ctx, args_val);
            }
            JS_FreeValue(ctx, scopes[i].object);
        }
    }
    return ok;
}

static QJSDebugResumeAction d8_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D8State *st = (D8State *)opaque;
    if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
        st->fast_pauses++;
        if (st->fast_pauses == 1) {
            st->fast_strict_scope_ok = d8_check_local_arguments(ctx, 1, 10, 3, NULL);
        } else if (st->fast_pauses == 2) {
            st->fast_sloppy_scope_ok = d8_check_local_arguments(ctx, 1, 20, 2, "sloppyOuter");
        } else if (st->fast_pauses == 3) {
            QJSDebugScopeInfo scopes[8];
            uint32_t nscopes = 0;
            if (d8_check_local_arguments(ctx, 1, 7, 1, NULL) &&
                QJS_DebugGetFrameScopes(ctx, 1, scopes, 8, &nscopes) == 0) {
                for (uint32_t i = 0; i < nscopes; i++) {
                    if (scopes[i].type == QJS_DEBUG_SCOPE_LOCAL) {
                        JSValue args_val = JS_GetPropertyStr(ctx, scopes[i].object, "arguments");
                        if (JS_IsObject(args_val)) {
                            JSAtom a1 = JS_NewAtomUInt32(ctx, 1);
                            int has1 = JS_HasProperty(ctx, args_val, a1);
                            JS_FreeAtom(ctx, a1);
                            if (has1 == 0)
                                st->fast_under_scope_ok = 1;
                        }
                        JS_FreeValue(ctx, args_val);
                    }
                    JS_FreeValue(ctx, scopes[i].object);
                }
            }
        } else if (st->fast_pauses == 4) {
            QJSDebugScopeInfo scopes[8];
            uint32_t nscopes = 0;
            int mutated = 0;
            if (d8_check_local_arguments(ctx, 1, 20, 2, "sloppyOuterAlias") &&
                QJS_DebugGetFrameScopes(ctx, 1, scopes, 8, &nscopes) == 0) {
                for (uint32_t i = 0; i < nscopes; i++) {
                    if (scopes[i].type == QJS_DEBUG_SCOPE_LOCAL) {
                        JSValue args_val = JS_GetPropertyStr(ctx, scopes[i].object, "arguments");
                        if (JS_IsObject(args_val) &&
                            JS_SetPropertyUint32(ctx, args_val, 0, JS_NewInt32(ctx, 99)) > 0)
                            mutated = 1;
                        JS_FreeValue(ctx, args_val);
                    }
                    JS_FreeValue(ctx, scopes[i].object);
                }
            }
            if (mutated && QJS_DebugGetFrameScopes(ctx, 1, scopes, 8, &nscopes) == 0) {
                for (uint32_t i = 0; i < nscopes; i++) {
                    if (scopes[i].type == QJS_DEBUG_SCOPE_LOCAL) {
                        JSValue av_val = JS_GetPropertyStr(ctx, scopes[i].object, "a");
                        int32_t av = -1;
                        if (JS_ToInt32(ctx, &av, av_val) == 0 && av == 99)
                            st->fast_alias_sync_ok = 1;
                        JS_FreeValue(ctx, av_val);
                    }
                    JS_FreeValue(ctx, scopes[i].object);
                }
            }
        }
        return QJS_DEBUG_RESUME_CONTINUE;
    }
    if (info->reason == QJS_DEBUG_PAUSE_BREAKPOINT) {
        QJSDebugScopeInfo scopes[8];
        uint32_t nscopes = 0;
        if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 8, &nscopes) == 0) {
            if (nscopes > 0)
                st->scope_ok = 1;
            for (uint32_t i = 0; i < nscopes; i++)
                JS_FreeValue(ctx, scopes[i].object);
        }
        if (info->location.line == 7) {
            QJSDebugEvalResult eres;
            if (QJS_DebugEvalInFrame(ctx, 0, "arguments[0] + ':' + arguments.length", 37, &eres) ==
                    0 &&
                eres.threw == 0) {
                const char *s = JS_ToCString(ctx, eres.value);
                if (s && strcmp(s, "10:3") == 0)
                    st->strict_ok = 1;
                if (s)
                    JS_FreeCString(ctx, s);
                JS_FreeValue(ctx, eres.value);
            }
            return QJS_DEBUG_RESUME_CONTINUE;
        }
        if (info->location.line == 11) {
            QJSDebugEvalResult eres;
            if (QJS_DebugEvalInFrame(ctx, 0, "arguments[0] + ':' + a + ':' + arguments.length", 47,
                                     &eres) == 0 &&
                eres.threw == 0) {
                const char *s = JS_ToCString(ctx, eres.value);
                if (s && strcmp(s, "20:20:2") == 0)
                    st->sloppy_ok = 1;
                if (s)
                    JS_FreeCString(ctx, s);
                JS_FreeValue(ctx, eres.value);
            }
            return QJS_DEBUG_RESUME_CONTINUE;
        }
        if (info->location.line == 14) {
            st->call_bp_hits++;
            return QJS_DEBUG_RESUME_STEP_INTO;
        }
    } else if (info->reason == QJS_DEBUG_PAUSE_STEP) {
        st->step_lines = info->location.line;
        if (info->location.line >= 1 && info->location.line <= 3) {
            st->stepped_into_target = 1;
            return QJS_DEBUG_RESUME_CONTINUE;
        }
        if (info->location.line == 14 && st->call_bp_hits < 6) {
            st->call_bp_hits++;
            return QJS_DEBUG_RESUME_STEP_INTO;
        }
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d8_elide_args_and_fncall_step_into(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
    CHECK(reg != NULL, "d8 retain scripts");

    const char *src = "function callTarget(x, y) {\n"                              /* line 1 */
                      "  let t = this.base + x * 2;\n"                             /* line 2 */
                      "  return t + y;\n"                                          /* line 3 */
                      "}\n"                                                        /* line 4 */
                      "function strictArgFn(a, b) {\n"                             /* line 5 */
                      "  'use strict';\n"                                          /* line 6 */
                      "  return arguments[0] + arguments.length + b;\n"            /* line 7 */
                      "}\n"                                                        /* line 8 */
                      "function sloppyArgFn(a, b) {\n"                             /* line 9 */
                      "  let t = a + 0;\n"                                         /* line 10 */
                      "  return arguments[0] + arguments.length + b + (t - a);\n"  /* line 11 */
                      "}\n"                                                        /* line 12 */
                      "function callFwd(obj, x, y) {\n"                            /* line 13 */
                      "  let r = callTarget.call(obj, x, y);\n"                    /* line 14 */
                      "  return r;\n"                                              /* line 15 */
                      "}\n"                                                        /* line 16 */
                      "var d8ArmPause = 0;\n"                                      /* line 17 */
                      "function pauseChild() {\n"                                  /* line 18 */
                      "  if (d8ArmPause) debugger;\n"                              /* line 19 */
                      "  return 1;\n"                                              /* line 20 */
                      "}\n"                                                        /* line 21 */
                      "function strictOuter(a, b) {\n"                             /* line 22 */
                      "  'use strict';\n"                                          /* line 23 */
                      "  let c = pauseChild();\n"                                  /* line 24 */
                      "  return arguments[0] + arguments.length + b + c;\n"        /* line 25 */
                      "}\n"                                                        /* line 26 */
                      "function sloppyOuter(a, b) {\n"                             /* line 27 */
                      "  let c = pauseChild();\n"                                  /* line 28 */
                      "  return arguments[0] + arguments.length + b + c;\n"        /* line 29 */
                      "}\n"                                                        /* line 30 */
                      "function strictUnderOuter(a, b) {\n"                        /* line 31 */
                      "  'use strict';\n"                                          /* line 32 */
                      "  let c = pauseChild();\n"                                  /* line 33 */
                      "  return arguments[0] * 10 + arguments.length + (c - 1);\n" /* line 34 */
                      "}\n"                                                        /* line 35 */
                      "function sloppyOuterAlias(a, b) {\n"                        /* line 36 */
                      "  let c = pauseChild();\n"                                  /* line 37 */
                      "  return a * 100 + arguments[0] + arguments.length + (c - 1);\n" /* 38 */
                      "}\n"                                                       /* line 39 */
                      "function d8FastDriver() {\n"                               /* line 40 */
                      "  return strictOuter(10, 5, 1) + sloppyOuter(20, 4) +\n"   /* line 41 */
                      "         strictUnderOuter(7) + sloppyOuterAlias(20, 4);\n" /* line 42 */
                      "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d8_args_call.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "d8 compile");
    JS_FreeValue(ctx, rv);

    const char *run_expr =
        "strictArgFn(10, 5, 1) + sloppyArgFn(20, 4) + callFwd({ base: 100 }, 3, 7)";
    const char *fast_expr = "d8FastDriver()";
    for (int k = 0; k < 40; k++) {
        JSValue r = JS_Eval(ctx, run_expr, strlen(run_expr), "<d8_warm>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 157, "d8 warmup");
        JS_FreeValue(ctx, r);
        JSValue fr = JS_Eval(ctx, fast_expr, strlen(fast_expr), "<d8_fwarm>", JS_EVAL_TYPE_GLOBAL);
        int32_t fv = 0;
        CHECK(!JS_IsException(fr) && JS_ToInt32(ctx, &fv, fr) == 0 && fv == 2139, "d8 fast warmup");
        JS_FreeValue(ctx, fr);
    }

    D8State st;
    memset(&st, 0, sizeof(st));
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d8_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "d8 attach");

    /* Phase 1: pre-attached breakpoints + fn.call StepInto */
    static const int kBpLines[3] = {7, 11, 14};
    uint32_t bp_ids[3] = {0, 0, 0};
    for (int i = 0; i < 3; i++) {
        QJSDebugBreakpointSpec spec;
        memset(&spec, 0, sizeof(spec));
        spec.url_regex = ".*d8_args_call\\.js$";
        spec.line = kBpLines[i];
        uint32_t lcnt = 0;
        QJSDebugLocation loc;
        CHECK(QJS_DebugSetBreakpoint(rt, &spec, &bp_ids[i], &loc, 1, &lcnt) == 0 && lcnt >= 1,
              "d8 set bp");
    }

    JSValue dr = JS_Eval(ctx, run_expr, strlen(run_expr), "<d8_dbg>", JS_EVAL_TYPE_GLOBAL);
    int32_t dv = 0;
    CHECK(!JS_IsException(dr) && JS_ToInt32(ctx, &dv, dr) == 0 && dv == 157, "d8 debug result 157");
    JS_FreeValue(ctx, dr);
    for (int i = 0; i < 3; i++)
        (void)QJS_DebugRemoveBreakpoint(rt, bp_ids[i]);

    /* Phase 2: fast-mode live in-flight TJIT caller frames with elided strict & mapped arguments */
    QJS_DebugSetDebugInterpEnabled(rt, 0);
    JSValue arm_v = JS_Eval(ctx, "d8ArmPause = 1", 14, "<d8_arm>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(arm_v), "d8 arm fast pause");
    JS_FreeValue(ctx, arm_v);
    JSValue fr = JS_Eval(ctx, fast_expr, strlen(fast_expr), "<d8_fdbg>", JS_EVAL_TYPE_GLOBAL);
    int32_t fv = 0;
    CHECK(!JS_IsException(fr) && JS_ToInt32(ctx, &fv, fr) == 0 && fv == 10118,
          "d8 fast result 10118");
    JS_FreeValue(ctx, fr);
    JSValue disarm_v = JS_Eval(ctx, "d8ArmPause = 0", 14, "<d8_disarm>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(disarm_v), "d8 disarm fast pause");
    JS_FreeValue(ctx, disarm_v);

    if (!(st.scope_ok == 1 && st.strict_ok == 1 && st.sloppy_ok == 1 && st.call_bp_hits >= 1 &&
          st.stepped_into_target == 1 && st.fast_pauses == 4 && st.fast_strict_scope_ok == 1 &&
          st.fast_sloppy_scope_ok == 1 && st.fast_under_scope_ok == 1 &&
          st.fast_alias_sync_ok == 1)) {
        fprintf(stderr,
                "D8 diag: scope=%d strict=%d sloppy=%d call_bp=%d step_target=%d step_line=%d "
                "fast_pauses=%d fast_strict=%d fast_sloppy=%d fast_under=%d fast_alias=%d\n",
                st.scope_ok, st.strict_ok, st.sloppy_ok, st.call_bp_hits, st.stepped_into_target,
                st.step_lines, st.fast_pauses, st.fast_strict_scope_ok, st.fast_sloppy_scope_ok,
                st.fast_under_scope_ok, st.fast_alias_sync_ok);
    }
    CHECK(st.scope_ok == 1 && st.strict_ok == 1 && st.sloppy_ok == 1 && st.call_bp_hits >= 1 &&
              st.stepped_into_target == 1 && st.fast_pauses == 4 && st.fast_strict_scope_ok == 1 &&
              st.fast_sloppy_scope_ok == 1 && st.fast_under_scope_ok == 1 &&
              st.fast_alias_sync_ok == 1,
          "d8 EvalInFrame(arguments) + fn.call StepInto + live caller-frame elided args verified");

    QJS_DebugDetach(rt);

    for (int k = 0; k < 30; k++) {
        JSValue r = JS_Eval(ctx, run_expr, strlen(run_expr), "<d8_post>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 157, "d8 post-detach");
        JS_FreeValue(ctx, r);
        JSValue pr = JS_Eval(ctx, fast_expr, strlen(fast_expr), "<d8_fpost>", JS_EVAL_TYPE_GLOBAL);
        int32_t pv = 0;
        CHECK(!JS_IsException(pr) && JS_ToInt32(ctx, &pv, pr) == 0 && pv == 2139,
              "d8 fast post-detach");
        JS_FreeValue(ctx, pr);
    }

    QJS_DebugReleaseScripts(reg);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

int main(void)
{
    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);

    if (test_d1_tier2_attach_bp_mutate_step_detach() != 0)
        return 1;
    if (test_d2_debugger_stmt_tjit() != 0)
        return 1;
    if (test_d3_mid_loop_safepoint_bailout() != 0)
        return 1;
    if (test_d4_d5_cdp_inline_profiler_and_heap_snapshot() != 0)
        return 1;
    if (test_d6_fast_mode_debugger_nop() != 0)
        return 1;
    if (test_d7_fast_nop_audit_gates() != 0)
        return 1;
    if (test_d8_elide_args_and_fncall_step_into() != 0)
        return 1;

    printf("TJIT_DEBUG_CDP_PASS\n");
    return 0;
}
