/* Dedicated integration test suite for WASM-JIT (Layer 1 & Layer 2) x Debug Core x CDP.
 *
 * Parity counterpart to Native TJIT's test_tjit_debug_cdp.c (D1-D5):
 *   D1. Pre-warmed WASM-JIT (L1 or L2) -> Attach -> conditional breakpoint, GetFrameScopes,
 *       EvalInFrame, SetFrameVar -> StepOver -> Detach -> 80x post-detach execution proving
 *       WASM-JIT L1/L2 resumes natively (not retired by debug deopts!).
 *   D2. `debugger;` (OP_nop) compiled & run in WASM-JIT while detached -> Attached pause hit
 *       in BOTH standard debug-interp mode AND fast-attach (debug_interp=0) mode, reading and
 *       mutating live JIT locals via EvalInFrame & SetFrameVar.
 *   D3. Live mid-loop QJS_DebugSignalPause inside running WASM-JIT loops (both integer backedge
 *       and float slow-compare BR_CMP backedge) with debug_interp=0: verifies live JIT locals
 *       are synced BEFORE on_pause, SetFrameVar edits while paused are preserved (not clobbered
 *       by stale registers), and flipping debug_interp 0 -> 1 + setting a dynamic breakpoint
 *       immediately fires on the next iteration.
 *   D4. Full-speed CDP Profiler.start / Profiler.stop (Debugger disabled -> debug_interp=0)
 *       across a multi-frame WASM-JIT call chain (outerProf -> midProf -> hotLeaf), proving
 *       JIT executes at full speed while emitting valid V8 .cpuprofile nodes & positionTicks.
 *   D5. CDP HeapProfiler.takeHeapSnapshot + collectGarbage mid-call while WASM-JIT outer frames
 *       with overwritten OSR locals are live on rt->current_stack_frame, verifying zero dangling
 *       sf->var_buf pointers and exact live_allocs=0 live_bytes=0 on teardown.
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo-debug.h"
#include "quickjs-turbo.h"
#include "quickjs.h"
#include "src/wasm/wasi-jit-bridge.h"

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "WJIT_CDP_FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

typedef struct LeakCounter {
    size_t live_allocs;
    size_t live_bytes;
} LeakCounter;

typedef struct LeakBox {
    size_t sz;
    uint64_t tag;
} LeakBox;

#define DBG_LEAK_TAG UINT64_C(0x574a444247434450)

static void *dbg_calloc(void *op, size_t cnt, size_t sz)
{
    LeakCounter *lc = (LeakCounter *)op;
    if (sz != 0 && cnt > (SIZE_MAX - sizeof(LeakBox)) / sz)
        return NULL;
    size_t n = cnt * sz;
    LeakBox *b = (LeakBox *)calloc(1, sizeof(LeakBox) + n);
    if (!b)
        return NULL;
    b->sz = n;
    b->tag = DBG_LEAK_TAG;
    lc->live_allocs++;
    lc->live_bytes += n;
    return (void *)(b + 1);
}

static void *dbg_malloc(void *op, size_t sz)
{
    LeakCounter *lc = (LeakCounter *)op;
    if (sz > SIZE_MAX - sizeof(LeakBox))
        return NULL;
    LeakBox *b = (LeakBox *)malloc(sizeof(LeakBox) + sz);
    if (!b)
        return NULL;
    b->sz = sz;
    b->tag = DBG_LEAK_TAG;
    lc->live_allocs++;
    lc->live_bytes += sz;
    return (void *)(b + 1);
}

static void dbg_free(void *op, void *ptr)
{
    if (!ptr)
        return;
    LeakCounter *lc = (LeakCounter *)op;
    LeakBox *b = ((LeakBox *)ptr) - 1;
    if (b->tag != DBG_LEAK_TAG)
        abort();
    b->tag = 0;
    lc->live_allocs--;
    lc->live_bytes -= b->sz;
    free(b);
}

static void *dbg_realloc(void *op, void *ptr, size_t sz)
{
    if (!ptr)
        return dbg_malloc(op, sz);
    if (sz == 0) {
        dbg_free(op, ptr);
        return NULL;
    }
    LeakCounter *lc = (LeakCounter *)op;
    LeakBox *ob = ((LeakBox *)ptr) - 1;
    if (ob->tag != DBG_LEAK_TAG)
        abort();
    size_t old_sz = ob->sz;
    LeakBox *nb = (LeakBox *)realloc(ob, sizeof(LeakBox) + sz);
    if (!nb)
        return NULL;
    nb->sz = sz;
    nb->tag = DBG_LEAK_TAG;
    lc->live_bytes = lc->live_bytes - old_sz + sz;
    return (void *)(nb + 1);
}

static size_t dbg_usable(const void *ptr)
{
    return ptr ? (((const LeakBox *)ptr) - 1)->sz : 0;
}

static const JSMallocFunctions DBG_MF = {
    dbg_calloc, dbg_malloc, dbg_free, dbg_realloc, dbg_usable,
};

/* ---- Transport harness for in-process QJS_Cdp* session ---- */
typedef struct CdpOutbox {
    char **msgs;
    uint32_t count;
    uint32_t cap;
} CdpOutbox;

static void cdp_send_cb(const char *json, size_t len, void *opaque)
{
    CdpOutbox *box = (CdpOutbox *)opaque;
    if (box->count == box->cap) {
        uint32_t ncap = box->cap ? box->cap * 2u : 32u;
        char **nm = (char **)realloc(box->msgs, ncap * sizeof(char *));
        if (!nm)
            return;
        box->msgs = nm;
        box->cap = ncap;
    }
    char *copy = (char *)malloc(len + 1u);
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

/* ---- D1: Pre-warmed WASM-JIT -> Attach -> Breakpoint/Eval/Mutate/Step -> Detach -> 80x JIT ---- */
typedef struct D1State {
    int bp_hits;
    int step_hits;
    int eval_ok;
    int mutate_ok;
} D1State;

static QJSDebugResumeAction d1_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D1State *st = (D1State *)opaque;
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
        if (st->step_hits < 2)
            return QJS_DEBUG_RESUME_STEP_OVER;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d1_prewarm_attach_detach(bool expect_l2)
{
    LeakCounter lc = {0, 0};
    JSRuntime *rt = JS_NewRuntime2(&DBG_MF, &lc);
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
    CHECK(reg != NULL, "D1 retain scripts");

    const char *src = "function addStep(a, b) {\n"
                      "  return (a + b) | 0;\n"
                      "}\n"
                      "function computeHot(n) {\n"
                      "  let acc = 0;\n"
                      "  for (let i = 0; i < n; i++) {\n"
                      "    acc = addStep(acc, i);\n"
                      "  }\n"
                      "  return acc + 2;\n"
                      "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d1_wjit.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "D1 compile");
    JS_FreeValue(ctx, rv);

    uint32_t s_base[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t s0[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(s_base);
    for (int k = 0; k < 15; k++) {
        JSValue r = JS_Eval(ctx, "computeHot(10)", 14, "<d1_warm>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 47, "D1 warmup");
        JS_FreeValue(ctx, r);
    }
    QJS_WasmJitGetStats(s0);
    CHECK(s0[QJS_WJIT_STAT_L1_COMPILED] >= s_base[QJS_WJIT_STAT_L1_COMPILED] + 2u,
          "D1 pre-warmed into WASM-JIT L1");
    if (expect_l2) {
        CHECK(s0[QJS_WJIT_STAT_L2_COMPILED] >= s_base[QJS_WJIT_STAT_L2_COMPILED] + 2u &&
                  s0[QJS_WJIT_STAT_L2_ENTRIES] >= s_base[QJS_WJIT_STAT_L2_ENTRIES] + 10u,
              "D1 pre-warmed into WASM-JIT L2");
    }

    D1State st = {0, 0, 0, 0};
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d1_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "D1 attach");

    QJSDebugBreakpointSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.url_regex = ".*d1_wjit\\.js$";
    spec.line = 7; /* acc = addStep(acc, i); */
    spec.condition = "i === 7";
    uint32_t bp_id = 0, lcnt = 0;
    QJSDebugLocation loc;
    CHECK(QJS_DebugSetBreakpoint(rt, &spec, &bp_id, &loc, 1, &lcnt) == 0 && lcnt >= 1, "D1 set bp");

    JSValue dr = JS_Eval(ctx, "computeHot(10)", 14, "<d1_dbg>", JS_EVAL_TYPE_GLOBAL);
    int32_t dv = 0;
    CHECK(!JS_IsException(dr) && JS_ToInt32(ctx, &dv, dr) == 0 && dv == 1047,
          "D1 SetFrameVar(acc=1021) reflected in result 1047");
    JS_FreeValue(ctx, dr);
    CHECK(st.bp_hits == 1 && st.eval_ok == 1 && st.mutate_ok == 1 && st.step_hits >= 2,
          "D1 bp + EvalInFrame + SetFrameVar + StepOver fired");

    QJS_DebugDetach(rt);

    /* Run 80x post-detach (> 64 deopt limit) and prove JIT resumes natively! */
    uint32_t s1[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t s2[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(s1);
    for (int k = 0; k < 80; k++) {
        JSValue r = JS_Eval(ctx, "computeHot(10)", 14, "<d1_post>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 47, "D1 post-detach");
        JS_FreeValue(ctx, r);
    }
    QJS_WasmJitGetStats(s2);
    if (expect_l2)
        CHECK(s2[QJS_WJIT_STAT_L2_ENTRIES] >= s1[QJS_WJIT_STAT_L2_ENTRIES] + 80u,
              "D1 resumed Layer 2 natively after detach");
    else
        CHECK(s2[QJS_WJIT_STAT_L1_ENTRIES] >= s1[QJS_WJIT_STAT_L1_ENTRIES] + 80u,
              "D1 resumed Layer 1 natively after detach");

    QJS_DebugReleaseScripts(reg);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(lc.live_allocs == 0 && lc.live_bytes == 0, "D1 zero memory leaks");
    return 0;
}

/* ---- D2: `debugger;` (OP_nop) compiled in WASM-JIT detached -> fast-mode & full-mode hit ---- */
typedef struct D2State {
    int hits;
    int line;
    int eval_y;
} D2State;

static QJSDebugResumeAction d2_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D2State *st = (D2State *)opaque;
    if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
        st->hits++;
        st->line = info->location.line;
        QJSDebugEvalResult eres;
        if (QJS_DebugEvalInFrame(ctx, 0, "y", 1, &eres) == 0 && eres.threw == 0) {
            int32_t yv = 0;
            if (JS_ToInt32(ctx, &yv, eres.value) == 0)
                st->eval_y = yv;
        }
        JS_FreeValue(ctx, eres.value);
        JS_FreeValue(ctx, eres.exception);
        /* Also mutate local `y` from 15 -> 50 while paused inside JIT OP_nop safepoint! */
        QJSDebugScopeInfo scopes[8];
        uint32_t nscopes = 0;
        if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 8, &nscopes) == 0) {
            for (uint32_t i = 0; i < nscopes; i++) {
                if (scopes[i].type == QJS_DEBUG_SCOPE_LOCAL ||
                    scopes[i].type == QJS_DEBUG_SCOPE_BLOCK) {
                    (void)QJS_DebugSetFrameVar(ctx, 0, scopes[i].scope_number, "y",
                                               JS_NewInt32(ctx, 50));
                }
                JS_FreeValue(ctx, scopes[i].object);
            }
        }
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d2_debugger_stmt(bool expect_l2)
{
    LeakCounter lc = {0, 0};
    JSRuntime *rt = JS_NewRuntime2(&DBG_MF, &lc);
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
    CHECK(reg != NULL, "D2 retain scripts");

    const char *src = "function fnWithDebugger(x) {\n" /* line 1 */
                      "  let y = x + 10;\n"            /* line 2 */
                      "  debugger;\n"                  /* line 3 */
                      "  return y * 2;\n"              /* line 4 */
                      "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d2_wjit.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "D2 compile");
    JS_FreeValue(ctx, rv);

    uint32_t s_base[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t s0[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(s_base);
    for (int i = 0; i < 12; i++) {
        JSValue r = JS_Eval(ctx, "fnWithDebugger(5)", 17, "<d2_warm>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 30, "D2 detached noop");
        JS_FreeValue(ctx, r);
    }
    QJS_WasmJitGetStats(s0);
    CHECK(
        s0[QJS_WJIT_STAT_L1_COMPILED] >= s_base[QJS_WJIT_STAT_L1_COMPILED] + 1u &&
            (!expect_l2 || s0[QJS_WJIT_STAT_L2_COMPILED] >= s_base[QJS_WJIT_STAT_L2_COMPILED] + 1u),
        "D2 compiled in JIT");

    D2State st = {0, 0, 0};
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d2_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "D2 attach");

    /* Mode A: Fast-attach (debug_interp=0) -> runs directly inside L1/L2 WJIT_OP_DEBUGGER! */
    QJS_DebugSetDebugInterpEnabled(rt, 0);
    JSValue r1 = JS_Eval(ctx, "fnWithDebugger(5)", 17, "<d2_fast>", JS_EVAL_TYPE_GLOBAL);
    int32_t v1 = 0;
    CHECK(!JS_IsException(r1) && JS_ToInt32(ctx, &v1, r1) == 0 && v1 == 100,
          "D2 fast-mode debugger; hit and preserved SetFrameVar(y=50 -> 100)");
    JS_FreeValue(ctx, r1);
    CHECK(st.hits == 1 && st.line == 3 && st.eval_y == 15,
          "D2 fast-mode paused at line 3 with synced JIT local y=15");

    /* Mode B: Standard debug-interp mode (debug_interp=1) */
    QJS_DebugSetDebugInterpEnabled(rt, 1);
    JSValue r2 = JS_Eval(ctx, "fnWithDebugger(5)", 17, "<d2_full>", JS_EVAL_TYPE_GLOBAL);
    int32_t v2 = 0;
    CHECK(!JS_IsException(r2) && JS_ToInt32(ctx, &v2, r2) == 0 && v2 == 100, "D2 full-mode result");
    JS_FreeValue(ctx, r2);
    CHECK(st.hits == 2 && st.line == 3, "D2 full-mode paused at line 3");

    QJS_DebugDetach(rt);
    QJS_DebugReleaseScripts(reg);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(lc.live_allocs == 0 && lc.live_bytes == 0, "D2 zero memory leaks");
    return 0;
}

/* ---- D3: Mid-loop QJS_DebugSignalPause + Synced Locals + SetFrameVar + Slow BR_CMP Bailout ---- */
static QJSDebugSignal *g_d3_sig = NULL;
static JSValue d3_req_pause_cfunc(JSContext *ctx, JSValueConst this_val, int argc,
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
    int outer_i_seen;
    int mutated_s;
    bool flip_to_debug_interp;
} D3State;

static QJSDebugResumeAction d3_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D3State *st = (D3State *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    if (info->reason == QJS_DEBUG_PAUSE_REQUEST) {
        st->pause_req_hits++;
        /* Inspect live JIT loop variable `i` and mutate `s` += 10000 while paused at backedge! */
        QJSDebugEvalResult eres;
        if (QJS_DebugEvalInFrame(ctx, 0, "i", 1, &eres) == 0 && eres.threw == 0) {
            JS_ToInt32(ctx, &st->outer_i_seen, eres.value);
            JS_FreeValue(ctx, eres.value);
        }
        int32_t cur_s = 0;
        if (QJS_DebugEvalInFrame(ctx, 0, "s", 1, &eres) == 0 && eres.threw == 0) {
            JS_ToInt32(ctx, &cur_s, eres.value);
            JS_FreeValue(ctx, eres.value);
        }
        QJSDebugScopeInfo scopes[8];
        uint32_t nscopes = 0;
        if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 8, &nscopes) == 0) {
            for (uint32_t i = 0; i < nscopes; i++) {
                if (!st->mutated_s && (scopes[i].type == QJS_DEBUG_SCOPE_LOCAL ||
                                       scopes[i].type == QJS_DEBUG_SCOPE_BLOCK)) {
                    if (QJS_DebugSetFrameVar(ctx, 0, scopes[i].scope_number, "s",
                                             JS_NewInt32(ctx, cur_s + 10000)) == 0)
                        st->mutated_s = 1;
                }
                JS_FreeValue(ctx, scopes[i].object);
            }
        }
        if (st->flip_to_debug_interp) {
            QJS_DebugSetDebugInterpEnabled(rt, 1);
            QJSDebugBreakpointSpec spec;
            memset(&spec, 0, sizeof(spec));
            spec.url_regex = ".*d3_wjit\\.js$";
            spec.line = 2;
            uint32_t bp_id = 0, lcnt = 0;
            QJSDebugLocation loc;
            (void)QJS_DebugSetBreakpoint(rt, &spec, &bp_id, &loc, 1, &lcnt);
        }
        return QJS_DEBUG_RESUME_CONTINUE;
    }
    if (info->reason == QJS_DEBUG_PAUSE_BREAKPOINT) {
        st->bp_after_bailout_hits++;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int test_d3_mid_loop_bailout_and_sync(bool expect_l2)
{
    LeakCounter lc = {0, 0};
    JSRuntime *rt = JS_NewRuntime2(&DBG_MF, &lc);
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__reqPause",
                      JS_NewCFunction(ctx, d3_req_pause_cfunc, "__reqPause", 0));
    JS_FreeValue(ctx, g);

    D3State st;
    memset(&st, 0, sizeof(st));
    st.flip_to_debug_interp = true;
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d3_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "D3 attach");
    QJS_DebugSetDebugInterpEnabled(rt, 0);

    const char *src = "function childAfterBailout(v) {\n" /* line 1 */
                      "  return v + 1;\n"                 /* line 2 */
                      "}\n"
                      "function hotFloatCmpLoop(lim, arm) {\n"
                      "  let s = 0;\n"
                      "  let i = 0.5;\n"
                      "  while (i < lim) {\n"
                      "    if (i >= lim - 30.0) s = (s + childAfterBailout(i | 0)) | 0;\n"
                      "    else s = (s + ((i | 0) + 1)) | 0;\n"
                      "    i = i + 1.0;\n"
                      "    if (arm && i === 21.5) __reqPause();\n"
                      "  }\n"
                      "  return s;\n"
                      "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d3_wjit.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "D3 compile");
    JS_FreeValue(ctx, rv);

    uint32_t s_base[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t s0[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(s_base);
    for (int k = 0; k < 10; k++) {
        JSValue w = JS_Eval(ctx, "hotFloatCmpLoop(40.0, false)", 28, "<d3_w>", JS_EVAL_TYPE_GLOBAL);
        int32_t wv = 0;
        CHECK(!JS_IsException(w) && JS_ToInt32(ctx, &wv, w) == 0 && wv == 820, "D3 warmup");
        JS_FreeValue(ctx, w);
    }

    QJS_WasmJitGetStats(s0);
    CHECK(
        s0[QJS_WJIT_STAT_L1_COMPILED] >= s_base[QJS_WJIT_STAT_L1_COMPILED] + 2u &&
            (!expect_l2 || s0[QJS_WJIT_STAT_L2_COMPILED] >= s_base[QJS_WJIT_STAT_L2_COMPILED] + 2u),
        "D3 compiled in JIT");

    g_d3_sig = QJS_DebugAcquireSignal(rt);
    CHECK(g_d3_sig != NULL, "D3 signal");

    /* Run 15000 iterations (> JS_INTERRUPT_COUNTER_INIT=10000) so atomic QJS_DebugSignalPause
     * fires naturally on a WASM-JIT loop backedge poll! */
    JSValue run_v =
        JS_Eval(ctx, "hotFloatCmpLoop(15000.0, true)", 30, "<d3_run>", JS_EVAL_TYPE_GLOBAL);
    int32_t got = 0;
    CHECK(!JS_IsException(run_v) && JS_ToInt32(ctx, &got, run_v) == 0, "D3 run ok");
    JS_FreeValue(ctx, run_v);
    /* 1..15000 sum = 112507500, plus +10000 mutated via SetFrameVar during mid-loop pause = 112517500! */
    CHECK(got == 112517500,
          "D3 SetFrameVar(s += 10000) preserved across mid-loop JIT bailout (112517500)");
    CHECK(st.pause_req_hits == 1 && st.outer_i_seen >= 21,
          "D3 live JIT local i synced before pause");
    CHECK(st.bp_after_bailout_hits == 30, "D3 dynamic breakpoint hit immediately after bailout");

    QJS_DebugReleaseSignal(g_d3_sig);
    g_d3_sig = NULL;
    QJS_DebugDetach(rt);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(lc.live_allocs == 0 && lc.live_bytes == 0, "D3 zero memory leaks");
    return 0;
}

/* ---- D4 & D5: Full-Speed CDP Profiler.start/stop & Mid-JIT HeapProfiler.takeHeapSnapshot ---- */
static QJSCdpSession *g_d5_cdp = NULL;
static CdpOutbox *g_d5_box = NULL;
static int g_d5_snap_ok = 0;

static JSValue d5_mid_call_snapshot_cfunc(JSContext *ctx, JSValueConst this_val, int argc,
                                          JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    /* Called while outer WASM-JIT frame has overwritten an OSR local object!
     * HeapProfiler.takeHeapSnapshot walks rt->current_stack_frame->var_buf[] —
     * verifying zero dangling pointers in sf->var_buf! */
    const char *r = cdp_call_sync(g_d5_cdp, g_d5_box, 50,
                                  "{\"id\":50,\"method\":\"HeapProfiler.takeHeapSnapshot\","
                                  "\"params\":{\"reportProgress\":false}}");
    if (r && strstr(r, "\"result\":{}"))
        g_d5_snap_ok = 1;
    return JS_NewInt32(ctx, g_d5_snap_ok);
}

static int test_d4_d5_cdp_profiler_and_heapsnapshot(bool expect_l2)
{
    LeakCounter lc = {0, 0};
    JSRuntime *rt = JS_NewRuntime2(&DBG_MF, &lc);
    JSContext *ctx = JS_NewContext(rt);
    CdpOutbox box;
    memset(&box, 0, sizeof(box));

    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__midSnap",
                      JS_NewCFunction(ctx, d5_mid_call_snapshot_cfunc, "__midSnap", 0));
    JS_FreeValue(ctx, g);

    QJSCdpSession *cdp = QJS_CdpCreate(ctx, cdp_send_cb, cdp_pump_cb, &box);
    CHECK(cdp != NULL, "D4/D5 QJS_CdpCreate");
    CHECK(QJS_CdpOnClientConnected(cdp) == 0, "D4/D5 client connected");

    /* Note: Debugger domain is NOT enabled -> debug_interp_enabled == 0 -> WASM-JIT runs full speed! */
    const char *r = cdp_call_sync(cdp, &box, 1, "{\"id\":1,\"method\":\"Profiler.enable\"}");
    CHECK(r && strstr(r, "\"result\""), "D4 Profiler.enable");
    r = cdp_call_sync(
        cdp, &box, 2,
        "{\"id\":2,\"method\":\"Profiler.setSamplingInterval\",\"params\":{\"interval\":100}}");
    CHECK(r && strstr(r, "\"result\""), "D4 setSamplingInterval");

    const char *prof_src = "function hotLeaf(v) {\n"
                           "  let t = 0;\n"
                           "  for (let k = 0; k < 40; k++) t = (t + ((v * k) ^ k)) | 0;\n"
                           "  return t;\n"
                           "}\n"
                           "function midProf(x) {\n"
                           "  return (hotLeaf(x) + hotLeaf(x + 1)) | 0;\n"
                           "}\n"
                           "function outerProf(n) {\n"
                           "  let acc = 0;\n"
                           "  for (let i = 0; i < n; i++) acc = (acc + midProf(i)) | 0;\n"
                           "  return acc;\n"
                           "}\n";
    JSValue rv = JS_Eval(ctx, prof_src, strlen(prof_src), "d4_prof.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "D4 compile");
    JS_FreeValue(ctx, rv);

    uint32_t before_prof[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t after_prof[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(before_prof);

    r = cdp_call_sync(cdp, &box, 3, "{\"id\":3,\"method\":\"Profiler.start\"}");
    CHECK(r && strstr(r, "\"result\""), "D4 Profiler.start");
    QJSDebugSignal *sig = QJS_CdpAcquireSignal(cdp);
    CHECK(sig != NULL, "D4 signal");

    for (int iter = 0; iter < 30; iter++) {
        (void)QJS_DebugSignalSample(sig);
        JSValue pr = JS_Eval(ctx, "outerProf(60)", 13, "<d4_tick>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(pr), "D4 outerProf tick");
        JS_FreeValue(ctx, pr);
    }
    QJS_DebugReleaseSignal(sig);

    r = cdp_call_sync(cdp, &box, 4, "{\"id\":4,\"method\":\"Profiler.stop\"}");
    CHECK(r != NULL && strstr(r, "\"profile\"") && strstr(r, "\"nodes\""), "D4 Profiler.stop JSON");
    CHECK(strstr(r, "outerProf") || strstr(r, "hotLeaf") || strstr(r, "midProf"),
          "D4 CPU profile captured WASM-JIT frames");

    QJS_WasmJitGetStats(after_prof);
    if (expect_l2)
        CHECK(after_prof[QJS_WJIT_STAT_L2_ENTRIES] > before_prof[QJS_WJIT_STAT_L2_ENTRIES] + 100u,
              "D4 WASM-JIT Layer 2 ran at full speed during CDP CPU profiling");
    else
        CHECK(after_prof[QJS_WJIT_STAT_L1_ENTRIES] > before_prof[QJS_WJIT_STAT_L1_ENTRIES] + 100u,
              "D4 WASM-JIT Layer 1 ran at full speed during CDP CPU profiling");

    /* D5: Mid-JIT HeapProfiler.takeHeapSnapshot after OSR overwrote & freed an old local object! */
    g_d5_cdp = cdp;
    g_d5_box = &box;
    g_d5_snap_ok = 0;
    cdp_outbox_clear(&box);
    r = cdp_call_sync(cdp, &box, 49, "{\"id\":49,\"method\":\"HeapProfiler.enable\"}");
    CHECK(r && strstr(r, "\"result\""), "D5 HeapProfiler.enable");

    const char *d5_src = "function osrOverwriteAndSnap(n) {\n"
                         "  let hold = { tag: 'initial_doomed_obj', arr: [1, 2, 3] };\n"
                         "  let sum = 0;\n"
                         "  for (let i = 0; i < n; i++) {\n"
                         "    hold = { tag: 'live_' + i, idx: i };\n"
                         "    if (i === n - 2) sum += __midSnap();\n"
                         "    sum += hold.idx;\n"
                         "  }\n"
                         "  return sum + ':' + hold.tag;\n"
                         "}\n"
                         "osrOverwriteAndSnap(120);\n";
    JSValue d5r = JS_Eval(ctx, d5_src, strlen(d5_src), "d5_heap.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(d5r), "D5 osrOverwriteAndSnap");
    JS_FreeValue(ctx, d5r);
    CHECK(g_d5_snap_ok == 1, "D5 mid-JIT HeapProfiler.takeHeapSnapshot succeeded");

    uint32_t snap_chunks = 0;
    for (uint32_t i = 0; i < box.count; i++) {
        if (strstr(box.msgs[i], "HeapProfiler.addHeapSnapshotChunk"))
            snap_chunks++;
    }
    CHECK(snap_chunks > 0, "D5 emitted non-empty HeapSnapshot chunks");

    r = cdp_call_sync(cdp, &box, 51, "{\"id\":51,\"method\":\"HeapProfiler.collectGarbage\"}");
    CHECK(r && strstr(r, "\"result\""), "D5 collectGarbage");

    QJS_CdpOnClientDisconnected(cdp);
    QJS_CdpDestroy(cdp);
    cdp_outbox_clear(&box);
    g_d5_cdp = NULL;
    g_d5_box = NULL;

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(lc.live_allocs == 0 && lc.live_bytes == 0, "D4/D5 zero memory leaks");
    return 0;
}

/* ---- D6: Pre-warmed WJIT arguments EvalInFrame + fn.call StepInto + live caller-frame inspection ---- */
typedef struct D6State {
    int strict_ok;
    int sloppy_ok;
    int call_bp_hits;
    int stepped_into_target;
    int scope_ok;
    int fast_pauses;
    int fast_strict_scope_ok;
    int fast_strict_eval_ok;
    int fast_sloppy_scope_ok;
    int fast_sloppy_eval_ok;
} D6State;

static int d6_check_local_arguments(JSContext *ctx, uint32_t frame_idx, int32_t expect_arg0,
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

static QJSDebugResumeAction d6_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    D6State *st = (D6State *)opaque;
    if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
        st->fast_pauses++;
        if (st->fast_pauses == 1) {
            st->fast_strict_scope_ok = d6_check_local_arguments(ctx, 1, 10, 3, NULL);
            QJSDebugEvalResult eres;
            if (QJS_DebugEvalInFrame(ctx, 1, "arguments[0] + ':' + arguments.length", 37, &eres) ==
                    0 &&
                eres.threw == 0) {
                const char *s = JS_ToCString(ctx, eres.value);
                if (s && strcmp(s, "10:3") == 0)
                    st->fast_strict_eval_ok = 1;
                if (s)
                    JS_FreeCString(ctx, s);
                JS_FreeValue(ctx, eres.value);
            }
        } else if (st->fast_pauses == 2) {
            st->fast_sloppy_scope_ok = d6_check_local_arguments(ctx, 1, 20, 2, "sloppyOuter");
            QJSDebugEvalResult eres;
            const char *sloppy_eval =
                "arguments[0] + ':' + arguments.length + ':' + (arguments.callee === sloppyOuter)";
            if (QJS_DebugEvalInFrame(ctx, 1, sloppy_eval, strlen(sloppy_eval), &eres) == 0 &&
                eres.threw == 0) {
                const char *s = JS_ToCString(ctx, eres.value);
                if (s && strcmp(s, "20:2:true") == 0)
                    st->fast_sloppy_eval_ok = 1;
                if (s)
                    JS_FreeCString(ctx, s);
                JS_FreeValue(ctx, eres.value);
            }
            /* Trigger post-call debug deopt in sloppyOuter to verify zero leak on sync! */
            QJS_DebugSetDebugInterpEnabled(JS_GetRuntime(ctx), 1);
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

static int test_d6_elide_args_and_fncall_step_into(bool expect_l2)
{
    (void)expect_l2;
    LeakCounter lc = {0, 0};
    JSRuntime *rt = JS_NewRuntime2(&DBG_MF, &lc);
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
    CHECK(reg != NULL, "D6 retain scripts");

    const char *src = "function callTarget(x, y) {\n"                             /* line 1 */
                      "  let t = this.base + x * 2;\n"                            /* line 2 */
                      "  return t + y;\n"                                         /* line 3 */
                      "}\n"                                                       /* line 4 */
                      "function strictArgFn(a, b) {\n"                            /* line 5 */
                      "  'use strict';\n"                                         /* line 6 */
                      "  return arguments[0] + arguments.length + b;\n"           /* line 7 */
                      "}\n"                                                       /* line 8 */
                      "function sloppyArgFn(a, b) {\n"                            /* line 9 */
                      "  let t = a + 0;\n"                                        /* line 10 */
                      "  return arguments[0] + arguments.length + b + (t - a);\n" /* line 11 */
                      "}\n"                                                       /* line 12 */
                      "function callFwd(obj, x, y) {\n"                           /* line 13 */
                      "  let r = callTarget.call(obj, x, y);\n"                   /* line 14 */
                      "  return r;\n"                                             /* line 15 */
                      "}\n"                                                       /* line 16 */
                      "var d6ArmPause = 0;\n"                                     /* line 17 */
                      "function pauseChild() {\n"                                 /* line 18 */
                      "  if (d6ArmPause) debugger;\n"                             /* line 19 */
                      "  return 1;\n"                                             /* line 20 */
                      "}\n"                                                       /* line 21 */
                      "function strictOuter(a, b) {\n"                            /* line 22 */
                      "  'use strict';\n"                                         /* line 23 */
                      "  let c = pauseChild();\n"                                 /* line 24 */
                      "  return arguments[0] + arguments.length + b + c;\n"       /* line 25 */
                      "}\n"                                                       /* line 26 */
                      "function sloppyOuter(a, b) {\n"                            /* line 27 */
                      "  let c = pauseChild();\n"                                 /* line 28 */
                      "  return arguments[0] + arguments.length + b + c;\n"       /* line 29 */
                      "}\n";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "d6_wjit_args_call.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(rv), "D6 compile");
    JS_FreeValue(ctx, rv);

    const char *run_expr =
        "strictArgFn(10, 5, 1) + sloppyArgFn(20, 4) + callFwd({ base: 100 }, 3, 7)";
    const char *fast_expr = "strictOuter(10, 5, 1) + sloppyOuter(20, 4)";
    for (int k = 0; k < 15; k++) {
        JSValue r = JS_Eval(ctx, run_expr, strlen(run_expr), "<d6_warm>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 157, "D6 warmup");
        JS_FreeValue(ctx, r);
        JSValue fr = JS_Eval(ctx, fast_expr, strlen(fast_expr), "<d6_fwarm>", JS_EVAL_TYPE_GLOBAL);
        int32_t fv = 0;
        CHECK(!JS_IsException(fr) && JS_ToInt32(ctx, &fv, fr) == 0 && fv == 46, "D6 fast warmup");
        JS_FreeValue(ctx, fr);
    }

    D6State st;
    memset(&st, 0, sizeof(st));
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = d6_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0, "D6 attach");

    /* Phase 1: pre-attached breakpoints + fn.call StepInto */
    static const int kBpLines[3] = {7, 11, 14};
    uint32_t bp_ids[3] = {0, 0, 0};
    for (int i = 0; i < 3; i++) {
        QJSDebugBreakpointSpec spec;
        memset(&spec, 0, sizeof(spec));
        spec.url_regex = ".*d6_wjit_args_call\\.js$";
        spec.line = kBpLines[i];
        uint32_t lcnt = 0;
        QJSDebugLocation loc;
        CHECK(QJS_DebugSetBreakpoint(rt, &spec, &bp_ids[i], &loc, 1, &lcnt) == 0 && lcnt >= 1,
              "D6 set bp");
    }

    JSValue dr = JS_Eval(ctx, run_expr, strlen(run_expr), "<d6_dbg>", JS_EVAL_TYPE_GLOBAL);
    int32_t dv = 0;
    CHECK(!JS_IsException(dr) && JS_ToInt32(ctx, &dv, dr) == 0 && dv == 157, "D6 debug result 157");
    JS_FreeValue(ctx, dr);
    for (int i = 0; i < 3; i++)
        (void)QJS_DebugRemoveBreakpoint(rt, bp_ids[i]);

    /* Phase 2: fast-mode live in-flight WJIT caller frames with elided strict & mapped arguments */
    QJS_DebugSetDebugInterpEnabled(rt, 0);
    JSValue arm_v = JS_Eval(ctx, "d6ArmPause = 1", 14, "<d6_arm>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(arm_v), "D6 arm fast pause");
    JS_FreeValue(ctx, arm_v);
    JSValue fr = JS_Eval(ctx, fast_expr, strlen(fast_expr), "<d6_fdbg>", JS_EVAL_TYPE_GLOBAL);
    int32_t fv = 0;
    CHECK(!JS_IsException(fr) && JS_ToInt32(ctx, &fv, fr) == 0 && fv == 46, "D6 fast result 46");
    JS_FreeValue(ctx, fr);
    JSValue disarm_v = JS_Eval(ctx, "d6ArmPause = 0", 14, "<d6_disarm>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(disarm_v), "D6 disarm fast pause");
    JS_FreeValue(ctx, disarm_v);

    if (!(st.scope_ok == 1 && st.strict_ok == 1 && st.sloppy_ok == 1 && st.call_bp_hits >= 1 &&
          st.stepped_into_target == 1 && st.fast_pauses == 2 && st.fast_strict_scope_ok == 1 &&
          st.fast_strict_eval_ok == 1 && st.fast_sloppy_scope_ok == 1 &&
          st.fast_sloppy_eval_ok == 1)) {
        fprintf(stderr,
                "D6 diag: scope=%d strict=%d sloppy=%d call_bp=%d step=%d fp=%d fs=%d fe=%d "
                "ls=%d le=%d\n",
                st.scope_ok, st.strict_ok, st.sloppy_ok, st.call_bp_hits, st.stepped_into_target,
                st.fast_pauses, st.fast_strict_scope_ok, st.fast_strict_eval_ok,
                st.fast_sloppy_scope_ok, st.fast_sloppy_eval_ok);
    }
    CHECK(st.scope_ok == 1 && st.strict_ok == 1 && st.sloppy_ok == 1 && st.call_bp_hits >= 1 &&
              st.stepped_into_target == 1 && st.fast_pauses == 2 && st.fast_strict_scope_ok == 1 &&
              st.fast_strict_eval_ok == 1 && st.fast_sloppy_scope_ok == 1 &&
              st.fast_sloppy_eval_ok == 1,
          "D6 EvalInFrame(arguments) + fn.call StepInto + live caller-frame elided args verified");

    QJS_DebugDetach(rt);

    for (int k = 0; k < 30; k++) {
        JSValue r = JS_Eval(ctx, run_expr, strlen(run_expr), "<d6_post>", JS_EVAL_TYPE_GLOBAL);
        int32_t v = 0;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 157, "D6 post-detach");
        JS_FreeValue(ctx, r);
        JSValue pr = JS_Eval(ctx, fast_expr, strlen(fast_expr), "<d6_fpost>", JS_EVAL_TYPE_GLOBAL);
        int32_t pv = 0;
        CHECK(!JS_IsException(pr) && JS_ToInt32(ctx, &pv, pr) == 0 && pv == 46,
              "D6 fast post-detach");
        JS_FreeValue(ctx, pr);
    }

    QJS_DebugReleaseScripts(reg);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(lc.live_allocs == 0 && lc.live_bytes == 0, "D6 zero memory leaks");
    return 0;
}

int main(void)
{
    setenv("QJS_WASM_JIT", "1", 1);
    setenv("QJS_WASM_JIT_HOT", "2", 1);
    setenv("QJS_WASM_JIT_ALL", "1", 1);

    uint32_t init_st[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t init_layer = QJS_WasmJitGetStats(init_st);
    bool expect_l2 = (init_layer >= 2u);

    if (test_d1_prewarm_attach_detach(expect_l2) != 0)
        return 1;
    if (test_d2_debugger_stmt(expect_l2) != 0)
        return 1;
    if (test_d3_mid_loop_bailout_and_sync(expect_l2) != 0)
        return 1;
    if (test_d4_d5_cdp_profiler_and_heapsnapshot(expect_l2) != 0)
        return 1;
    if (test_d6_elide_args_and_fncall_step_into(expect_l2) != 0)
        return 1;

    uint32_t fin_st[QJS_WJIT_STAT_COUNT] = {0};
    QJS_WasmJitGetStats(fin_st);
    printf("WASM_JIT_DEBUG_CDP_PASS layer=%" PRIu32 " l1_comp=%" PRIu32 " l2_comp=%" PRIu32
           " l1_ent=%" PRIu32 " l2_ent=%" PRIu32 " deopts=%" PRIu32 " live_allocs=0 live_bytes=0\n",
           fin_st[QJS_WJIT_STAT_ACTIVE_LAYER], fin_st[QJS_WJIT_STAT_L1_COMPILED],
           fin_st[QJS_WJIT_STAT_L2_COMPILED], fin_st[QJS_WJIT_STAT_L1_ENTRIES],
           fin_st[QJS_WJIT_STAT_L2_ENTRIES], fin_st[QJS_WJIT_STAT_DEOPTS]);
    return 0;
}
