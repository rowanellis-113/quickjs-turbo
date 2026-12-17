/* M1 Layer 1 Engine Debug Core C host acceptance suite.
 * Covers every §6 M1 and Rev 3.1 invariant without any network/CDP layer:
 *   1. Context refcount lifecycle, dual contexts, temp function GC, fallback JS_FreeRuntime
 *   2. Cross-thread QJSDebugSignal pause, detach/reconnect generation isolation,
 *      late signal safety, active-frame unwind & post-detach JS_SetRuntimeTurboOptions
 *   3. Exception pause semantics (try/finally, finally return, outer catch, nested A+B
 *      propagation, duplicate object throws, for..of sentinel, Promise rejections + host tracker)
 *   4. QJS_DebugEvalInFrame writeback (local vs outer/detached closure), dual exception &
 *      backtrace isolation (incl. JS_UNINITIALIZED & throw null), mid-Watch detach+reconnect,
 *      this synthesis, block-scope shadowing & QJS_DebugSetFrameVar
 *   5. debugger; exact start PC, line, column, same-line, jump-compaction, dead code, completion
 *   6. Breakpoints (url/urlRegex/scriptHash/conditional/possible), setSkipAllPauses,
 *      stepping (INTO/OVER/OUT + returnValue), async/generator, QJS_DebugWriteJsonString
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>
#endif

#include "quickjs.h"
#include "quickjs-turbo.h"
#include "quickjs-turbo-debug.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static double now_ms(void)
{
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    LARGE_INTEGER t;
    if (freq.QuadPart == 0)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

static void sleep_ms(unsigned ms)
{
#if defined(_WIN32)
    Sleep(ms);
#else
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000u);
    req.tv_nsec = (long)((ms % 1000u) * 1000000u);
    nanosleep(&req, NULL);
#endif
}

static JSValue eval_str(JSContext *ctx, const char *code, const char *filename, int flags)
{
    return JS_Eval(ctx, code, strlen(code), filename, flags);
}

static void drain_jobs(JSRuntime *rt)
{
    JSContext *c = NULL;
    int err;
    while ((err = JS_ExecutePendingJob(rt, &c)) > 0) {}
    CHECK(err == 0);
}

static char *val_to_cstr_dup(JSContext *ctx, JSValueConst v)
{
    const char *s = JS_ToCString(ctx, v);
    char *copy;
    if (!s)
        return NULL;
    copy = (char *)malloc(strlen(s) + 1);
    CHECK(copy != NULL);
    strcpy(copy, s);
    JS_FreeCString(ctx, s);
    return copy;
}

static char *exc_message_dup(JSContext *ctx, JSValueConst exc)
{
    if (JS_IsObject(exc)) {
        JSValue msg = JS_GetPropertyStr(ctx, exc, "message");
        if (!JS_IsException(msg) && !JS_IsUndefined(msg)) {
            char *s = val_to_cstr_dup(ctx, msg);
            JS_FreeValue(ctx, msg);
            return s;
        }
        JS_FreeValue(ctx, msg);
    }
    return val_to_cstr_dup(ctx, exc);
}

/* ============================================================================
 * 1. Context refcount lifecycle, dual contexts, temp function GC, fallback free
 * ============================================================================ */

typedef struct LifecycleState {
    int pause_count;
    int script_count;
    int ctx_destroyed_count;
    JSContext *last_destroyed_ctx;
    int shutdown_count;
    JSContext *held_root_ctx;
    JSValue held_root;
    bool has_held_root;
} LifecycleState;

static QJSDebugResumeAction lc_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    LifecycleState *st = (LifecycleState *)opaque;
    (void)ctx;
    (void)info;
    st->pause_count++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void lc_on_script(JSContext *ctx, const QJSDebugScriptInfo *info, void *opaque)
{
    LifecycleState *st = (LifecycleState *)opaque;
    (void)ctx;
    (void)info;
    st->script_count++;
}

static void lc_on_ctx_destroyed(JSContext *ctx, void *opaque)
{
    LifecycleState *st = (LifecycleState *)opaque;
    st->ctx_destroyed_count++;
    st->last_destroyed_ctx = ctx;
}

static void lc_on_shutdown(JSRuntime *rt, void *opaque)
{
    LifecycleState *st = (LifecycleState *)opaque;
    (void)rt;
    st->shutdown_count++;
    if (st->has_held_root) {
        JS_FreeValue(st->held_root_ctx, st->held_root);
        st->held_root = JS_UNDEFINED;
        st->has_held_root = false;
    }
}

static void test_context_lifecycle(void)
{
    JSRuntime *rt;
    JSContext *ctx1, *ctx2;
    LifecycleState st;
    QJSDebugCallbacks cbs;
    JSValue v;

    CHECK(QJS_DebugIsSupported() == 1);

    /* 1A: DupContext/FreeContext, temp function GC, dual contexts, explicit detach. */
    rt = JS_NewRuntime();
    CHECK(rt != NULL);
    ctx1 = JS_NewContext(rt);
    ctx2 = JS_NewContext(rt);
    CHECK(ctx1 && ctx2);

    memset(&st, 0, sizeof(st));
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = lc_on_pause;
    cbs.on_script_parsed = lc_on_script;
    cbs.on_context_destroyed = lc_on_ctx_destroyed;
    cbs.on_shutdown = lc_on_shutdown;

    CHECK(QJS_DebugAttach(rt, ctx1, &cbs, &st) == 0);
    CHECK(QJS_DebugIsAttached(rt) == 1);
    CHECK(QJS_DebugGetSessionId(rt) == 1);

    /* Normal JS_DupContext + JS_FreeContext must NOT disconnect or fire destroy callback. */
    JS_DupContext(ctx1);
    JS_FreeContext(ctx1);
    CHECK(QJS_DebugIsAttached(rt) == 1);
    CHECK(st.ctx_destroyed_count == 0);
    CHECK(st.shutdown_count == 0);

    /* Compile & GC temporary functions (triggers JS_FreeContext(b->realm)) -> must stay attached. */
    v = eval_str(ctx1, "for (let i = 0; i < 64; i++) { new Function('return ' + i)(); } 1;",
                 "temp_gc.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx1, v);
    JS_RunGC(rt);
    CHECK(QJS_DebugIsAttached(rt) == 1);
    CHECK(st.ctx_destroyed_count == 0);

    /* Verify debugger; still works on ctx1 after temp GC. */
    v = eval_str(ctx1, "debugger; 7;", "after_gc.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx1, v);
    CHECK(st.pause_count == 1);

    /* Dual context: eval on ctx2, then free ctx2 + GC (breaks ctx2<->intrinsics cycle)
     * -> must notify for ctx2 while keeping ctx1 attached and alive. */
    v = eval_str(ctx2, "let k = 123; k;", "ctx2_script.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx2, v);
    JS_FreeContext(ctx2);
    JS_RunGC(rt);
    CHECK(st.ctx_destroyed_count == 1);
    CHECK(st.last_destroyed_ctx == ctx2);
    CHECK(QJS_DebugIsAttached(rt) == 1);

    v = eval_str(ctx1, "debugger; 9;", "still_alive.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx1, v);
    CHECK(st.pause_count == 2);

    /* Explicit detach then free ctx1 & rt. */
    QJS_DebugDetach(rt);
    CHECK(QJS_DebugIsAttached(rt) == 0);
    JS_FreeContext(ctx1);
    JS_FreeRuntime(rt);

    /* 1B: Fallback JS_FreeRuntime WITHOUT explicit detach, with held JSValue function root
     *     keeping ctx alive until on_shutdown releases it before JS_RunGC! */
    rt = JS_NewRuntime();
    ctx1 = JS_NewContext(rt);
    memset(&st, 0, sizeof(st));
    st.held_root = JS_UNDEFINED;
    CHECK(QJS_DebugAttach(rt, ctx1, &cbs, &st) == 0);
    st.held_root =
        eval_str(ctx1, "(function held() { return 42; })", "held.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsFunction(ctx1, st.held_root));
    st.held_root_ctx = ctx1;
    st.has_held_root = true;

    /* Host drops its own ref to ctx1 while debugger's RemoteObject root still holds held_root. */
    JS_FreeContext(ctx1);
    CHECK(st.shutdown_count == 0);
    /* JS_FreeRuntime must invoke on_shutdown -> release held_root -> free ctx1 -> 0 leaks. */
    JS_FreeRuntime(rt);
    CHECK(st.shutdown_count == 1);
    CHECK(!st.has_held_root);
}

/* ============================================================================
 * 2. Cross-thread signal, detach/reconnect isolation, active unwind & turbo opts
 * ============================================================================ */

typedef struct SignalThreadArg {
    QJSDebugSignal *sig;
    unsigned delay_ms;
    int last_rc;
} SignalThreadArg;

#if !defined(__wasi__) && !defined(__EMSCRIPTEN__)
#if defined(_WIN32)
static DWORD WINAPI signal_thread_fn(LPVOID arg)
{
    SignalThreadArg *a = (SignalThreadArg *)arg;
    if (a->delay_ms > 0)
        sleep_ms(a->delay_ms);
    a->last_rc = QJS_DebugSignalPause(a->sig);
    return 0;
}
#else
static void *signal_thread_fn(void *arg)
{
    SignalThreadArg *a = (SignalThreadArg *)arg;
    if (a->delay_ms > 0)
        sleep_ms(a->delay_ms);
    a->last_rc = QJS_DebugSignalPause(a->sig);
    return NULL;
}
#endif
#endif

typedef struct CrossThreadState {
    uint64_t paused_session_ids[8];
    QJSDebugPauseReason paused_reasons[8];
    int pause_count;
    bool detach_and_reattach_on_first;
    QJSDebugCallbacks reattach_cbs;
    struct CrossThreadState *reattach_state;
    bool detach_and_set_turbo_off;
    bool detach_and_set_turbo_on;
} CrossThreadState;

static QJSDebugResumeAction ct_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    CrossThreadState *st = (CrossThreadState *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    if (st->pause_count < 8) {
        st->paused_session_ids[st->pause_count] = info->session_id;
        st->paused_reasons[st->pause_count] = info->reason;
    }
    st->pause_count++;
    if (st->detach_and_reattach_on_first && st->pause_count == 1) {
        QJS_DebugDetach(rt);
        CHECK(QJS_DebugAttach(rt, ctx, &st->reattach_cbs, st->reattach_state) == 0);
        CHECK(QJS_DebugGetSessionId(rt) == info->session_id + 1);
    } else if (st->detach_and_set_turbo_off) {
        QJSTurboOptions opts;
        QJS_TurboOptionsInit(&opts);
        opts.frame_backend = QJS_TURBO_OFF;
        QJS_DebugDetach(rt);
        CHECK(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    } else if (st->detach_and_set_turbo_on) {
        QJSTurboOptions opts;
        QJS_TurboOptionsInit(&opts);
        opts.frame_backend = QJS_TURBO_ON;
        QJS_DebugDetach(rt);
        CHECK(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void test_cross_thread_and_turbo_options(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    CrossThreadState st1, st2;
    QJSDebugCallbacks cbs;
    QJSDebugSignal *sig1;
    SignalThreadArg targ1, targ_late;
    JSValue v;

    memset(&st1, 0, sizeof(st1));
    memset(&st2, 0, sizeof(st2));
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = ct_on_pause;

    st1.detach_and_reattach_on_first = true;
    st1.reattach_cbs = cbs;
    st1.reattach_state = &st2;

#if !defined(__wasi__) && !defined(__EMSCRIPTEN__)
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st1) == 0);
    sig1 = QJS_DebugAcquireSignal(rt);
    CHECK(sig1 != NULL);

    /* Thread 1 requests pause on session 1 while tight loop runs. */
    targ1.sig = sig1;
    targ1.delay_ms = 5;
    targ1.last_rc = -1;
#if defined(_WIN32)
    HANDLE th1 = CreateThread(NULL, 0, signal_thread_fn, &targ1, 0, NULL);
    CHECK(th1 != NULL);
#else
    pthread_t th1;
    CHECK(pthread_create(&th1, NULL, signal_thread_fn, &targ1) == 0);
#endif

    v = eval_str(ctx,
                 "let acc = 0;\n"
                 "for (let i = 0; i < 400000; i++) { acc += (i & 3); }\n"
                 "acc;\n",
                 "tight_loop.js", JS_EVAL_TYPE_GLOBAL);
#if defined(_WIN32)
    WaitForSingleObject(th1, INFINITE);
    CloseHandle(th1);
#else
    pthread_join(th1, NULL);
#endif
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);

    /* Session 1 paused once via PAUSE_REQUEST, detached, and immediately reattached as session 2. */
    CHECK(st1.pause_count == 1);
    CHECK(st1.paused_session_ids[0] == 1);
    CHECK(st1.paused_reasons[0] == QJS_DEBUG_PAUSE_REQUEST);
    CHECK(QJS_DebugGetSessionId(rt) == 2);

    /* Now fire a LATE cross-thread signal on old closed handle sig1 while session 2 runs! */
    targ_late.sig = sig1;
    targ_late.delay_ms = 0;
    targ_late.last_rc = -1;
#if defined(_WIN32)
    HANDLE th2 = CreateThread(NULL, 0, signal_thread_fn, &targ_late, 0, NULL);
    CHECK(th2 != NULL);
    WaitForSingleObject(th2, INFINITE);
    CloseHandle(th2);
#else
    pthread_t th2;
    CHECK(pthread_create(&th2, NULL, signal_thread_fn, &targ_late) == 0);
    pthread_join(th2, NULL);
#endif
    /* Closed old handle must return 0 (ignored) and NEVER pause new session 2. */
    CHECK(targ_late.last_rc == 0);
    v = eval_str(ctx, "let s = 0; for (let i = 0; i < 5000; i++) s += i; s;", "after_reconnect.js",
                 JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(st2.pause_count == 0);

    /* Verify session 2 itself still works normally on debugger;. */
    v = eval_str(ctx, "debugger; 1;", "s2_dbg.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(st2.pause_count == 1);
    CHECK(st2.paused_session_ids[0] == 2);

    QJS_DebugReleaseSignal(sig1);
    QJS_DebugDetach(rt);
#else
    (void)st1;
    (void)st2;
    (void)sig1;
    (void)targ1;
    (void)targ_late;
    (void)v;
#endif

    /* 2B: Detach inside active JS_CallInternalDebug frames + update JS_SetRuntimeTurboOptions,
     *     verify unwinding old frames NEVER overwrites the host's post-detach setting! */
    {
        QJSTurboInfo info = {0};
        CHECK(QJS_GetTurboInfo(rt, &info) == 0);
        if (info.native_vm_compiled) {
            /* Start with native ON -> attach -> detach mid-stack & set OFF -> unwind -> stays OFF. */
            QJSTurboOptions init_on;
            QJS_TurboOptionsInit(&init_on);
            init_on.frame_backend = QJS_TURBO_ON;
            CHECK(JS_SetRuntimeTurboOptions(rt, &init_on) == 0);
            CHECK(QJS_GetTurboInfo(rt, &info) == 0 && info.native_vm_active == 1);

            memset(&st1, 0, sizeof(st1));
            st1.detach_and_set_turbo_off = true;
            CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st1) == 0);
            v = eval_str(ctx,
                         "function inner() { debugger; return 10; }\n"
                         "function outer() { return inner() + 5; }\n"
                         "outer();\n",
                         "unwind_off.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            {
                int32_t iv = 0;
                CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 15);
            }
            JS_FreeValue(ctx, v);
            CHECK(QJS_DebugIsAttached(rt) == 0);
            CHECK(QJS_GetTurboInfo(rt, &info) == 0);
            CHECK(info.native_vm_active == 0);

            /* Reverse: start with OFF -> attach -> detach mid-stack & set ON -> unwind -> stays ON. */
            memset(&st1, 0, sizeof(st1));
            st1.detach_and_set_turbo_on = true;
            CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st1) == 0);
            v = eval_str(ctx, "outer();", "unwind_on.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(QJS_DebugIsAttached(rt) == 0);
            CHECK(QJS_GetTurboInfo(rt, &info) == 0);
            CHECK(info.native_vm_active == 1);
        }
    }

    /* 2C: Signal handle outliving JS_FreeRuntime (no UAF, TSan clean). */
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st2) == 0);
    sig1 = QJS_DebugAcquireSignal(rt);
    CHECK(sig1 != NULL);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(QJS_DebugSignalPause(sig1) == 0);
    QJS_DebugReleaseSignal(sig1);
}

/* ============================================================================
 * 3. Exception pause semantics (try/finally, nested A+B, for..of, Promises)
 * ============================================================================ */

typedef struct ExcLog {
    int pause_count;
    char *messages[16];
    uint8_t is_uncaught[16];
    int lines[16];
    QJSDebugPauseReason reasons[16];
    int dbg_prom_events;
    bool dbg_prom_handled[16];
    int host_prom_events;
    bool host_prom_handled[16];
} ExcLog;

static void exc_log_clear(ExcLog *log)
{
    int i;
    for (i = 0; i < log->pause_count && i < 16; i++)
        free(log->messages[i]);
    memset(log, 0, sizeof(*log));
}

static QJSDebugResumeAction exc_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                         void *opaque)
{
    ExcLog *log = (ExcLog *)opaque;
    if (log->pause_count < 16) {
        log->messages[log->pause_count] = exc_message_dup(ctx, info->exception);
        log->is_uncaught[log->pause_count] = info->is_uncaught;
        log->lines[log->pause_count] = info->location.line;
        log->reasons[log->pause_count] = info->reason;
    }
    log->pause_count++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void exc_on_promise_rejection(JSContext *ctx, JSValueConst promise, JSValueConst reason,
                                     bool is_handled, void *opaque)
{
    ExcLog *log = (ExcLog *)opaque;
    (void)ctx;
    (void)promise;
    (void)reason;
    if (log->dbg_prom_events < 16)
        log->dbg_prom_handled[log->dbg_prom_events] = is_handled;
    log->dbg_prom_events++;
}

static void host_promise_tracker(JSContext *ctx, JSValueConst promise, JSValueConst reason,
                                 bool is_handled, void *opaque)
{
    ExcLog *log = (ExcLog *)opaque;
    (void)ctx;
    (void)promise;
    (void)reason;
    if (log->host_prom_events < 16)
        log->host_prom_handled[log->host_prom_events] = is_handled;
    log->host_prom_events++;
}

static void test_exception_semantics(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    ExcLog log;
    QJSDebugCallbacks cbs;
    JSValue v, exc;

    memset(&log, 0, sizeof(log));
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = exc_on_pause;
    cbs.on_promise_rejection = exc_on_promise_rejection;

    JS_SetHostPromiseRejectionTracker(rt, host_promise_tracker, &log);
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &log) == 0);

    /* 3a: try/finally without outer catch -> 1 pause at original throw, 0 on finally rethrow. */
    {
        const char *src = "globalThis.cleaned = 0;\n"
                          "try {\n"
                          "  throw new Error('only_finally');\n"
                          "} finally {\n"
                          "  globalThis.cleaned = 1;\n"
                          "}\n";
        for (int pass = 0; pass < 2; pass++) {
            exc_log_clear(&log);
            QJS_DebugSetPauseOnExceptions(rt, pass == 0 ? QJS_DEBUG_PAUSE_EXC_UNCAUGHT
                                                        : QJS_DEBUG_PAUSE_EXC_ALL);
            v = eval_str(ctx, src, "only_finally.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(JS_IsException(v));
            exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            CHECK(log.pause_count == 1);
            CHECK(log.lines[0] == 3);
            CHECK(log.is_uncaught[0] == 1);
            CHECK(strcmp(log.messages[0], "only_finally") == 0);
            v = eval_str(ctx, "globalThis.cleaned", "chk.js", JS_EVAL_TYPE_GLOBAL);
            {
                int32_t iv = 0;
                CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 1);
            }
            JS_FreeValue(ctx, v);
        }
    }

    /* 3b: try/finally with explicit return -> 1 pause at throw, returns 42, 0 second pauses. */
    {
        const char *src = "function f() {\n"
                          "  try {\n"
                          "    throw new Error('fin_ret');\n"
                          "  } finally {\n"
                          "    return 42;\n"
                          "  }\n"
                          "}\n"
                          "f();\n";
        for (int pass = 0; pass < 2; pass++) {
            int32_t iv = 0;
            exc_log_clear(&log);
            QJS_DebugSetPauseOnExceptions(rt, pass == 0 ? QJS_DEBUG_PAUSE_EXC_UNCAUGHT
                                                        : QJS_DEBUG_PAUSE_EXC_ALL);
            v = eval_str(ctx, src, "fin_ret.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 42);
            JS_FreeValue(ctx, v);
            CHECK(log.pause_count == 1);
            CHECK(log.lines[0] == 3);
        }
    }

    /* 3c: Outer catch + inner try/finally -> UNCAUGHT pauses 0, ALL pauses 1 (0 on rethrow). */
    {
        const char *src = "var c = 0, got = '';\n"
                          "try {\n"
                          "  try {\n"
                          "    throw new Error('outer_caught');\n"
                          "  } finally {\n"
                          "    c = 1;\n"
                          "  }\n"
                          "} catch (e) {\n"
                          "  got = e.message;\n"
                          "}\n"
                          "c === 1 && got === 'outer_caught';\n";
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(ctx, src, "outer_catch.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_ToBool(ctx, v) == 1);
        JS_FreeValue(ctx, v);
        CHECK(log.pause_count == 0);

        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_ALL);
        v = eval_str(ctx, src, "outer_catch2.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_ToBool(ctx, v) == 1);
        JS_FreeValue(ctx, v);
        CHECK(log.pause_count == 1);
        CHECK(log.is_uncaught[0] == 0);
    }

    /* 3d (Rev 3.1 #2): Nested propagation — A propagates through finally while finally throws
     *                  and catches B; then A rethrows outward!
     *                  ALL: pauses on [A, B], 0 on synthetic rethrow.
     *                  UNCAUGHT: pauses on [A] only, 0 on caught B, 0 on synthetic rethrow. */
    {
        const char *src = "globalThis.innerCaught = '';\n"
                          "try {\n"
                          "  throw new Error('A');\n"
                          "} finally {\n"
                          "  try {\n"
                          "    throw new Error('B');\n"
                          "  } catch (e) {\n"
                          "    globalThis.innerCaught = e.message;\n"
                          "  }\n"
                          "}\n";
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_ALL);
        v = eval_str(ctx, src, "nested_all.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(v));
        exc = JS_GetException(ctx);
        {
            char *m = exc_message_dup(ctx, exc);
            CHECK(strcmp(m, "A") == 0);
            free(m);
        }
        JS_FreeValue(ctx, exc);
        CHECK(log.pause_count == 2);
        CHECK(strcmp(log.messages[0], "A") == 0 && log.is_uncaught[0] == 1);
        CHECK(strcmp(log.messages[1], "B") == 0 && log.is_uncaught[1] == 0);

        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(ctx, src, "nested_uncaught.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(v));
        exc = JS_GetException(ctx);
        {
            char *m = exc_message_dup(ctx, exc);
            CHECK(strcmp(m, "A") == 0);
            free(m);
        }
        JS_FreeValue(ctx, exc);
        CHECK(log.pause_count == 1);
        CHECK(strcmp(log.messages[0], "A") == 0 && log.is_uncaught[0] == 1);

        /* Nested replacement: finally throws uncaught B replacing A. */
        const char *rep_src = "try {\n"
                              "  try {\n"
                              "    throw new Error('A_rep');\n"
                              "  } finally {\n"
                              "    throw new Error('B_rep');\n"
                              "  }\n"
                              "} finally {\n"
                              "  globalThis.outerFin = 1;\n"
                              "}\n";
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(ctx, rep_src, "nested_replace.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(v));
        exc = JS_GetException(ctx);
        {
            char *m = exc_message_dup(ctx, exc);
            CHECK(strcmp(m, "B_rep") == 0);
            free(m);
        }
        JS_FreeValue(ctx, exc);
        CHECK(log.pause_count == 2);
        CHECK(strcmp(log.messages[0], "A_rep") == 0);
        CHECK(strcmp(log.messages[1], "B_rep") == 0);
    }

    /* 3e: Same exception object thrown twice independently -> ALL pauses twice; UNCAUGHT once. */
    {
        const char *src = "var same_e = new Error('same_obj');\n"
                          "try { throw same_e; } catch (_) {}\n"
                          "throw same_e;\n";
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_ALL);
        v = eval_str(ctx, src, "same_obj_all.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(v));
        JS_FreeValue(ctx, JS_GetException(ctx));
        CHECK(log.pause_count == 2);
        CHECK(log.lines[0] == 2 && log.lines[1] == 3);

        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(ctx, src, "same_obj_unc.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(v));
        JS_FreeValue(ctx, JS_GetException(ctx));
        CHECK(log.pause_count == 1);
        CHECK(log.lines[0] == 3);
    }

    /* 3f: for..of uncaught throw must NOT be fooled by CATCH_OFFSET == 0 sentinel. */
    {
        const char *src = "for (const x of [1, 2, 3]) {\n"
                          "  if (x === 2) throw new Error('for_of_boom');\n"
                          "}\n";
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(ctx, src, "for_of.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(v));
        JS_FreeValue(ctx, JS_GetException(ctx));
        CHECK(log.pause_count == 1);
        CHECK(log.lines[0] == 2);
    }

    /* 3g (Rev 3.1 #2): Promise rejections (already-handled / unhandled / late-handled) + host tracker. */
    {
        /* (i) Already-handled before rejection (both manual Promise and async function). */
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(
            ctx,
            "let rej;\n"
            "const p1 = new Promise((_, r) => { rej = r; });\n"
            "p1.catch(() => {});\n"
            "rej(new Error('p_handled'));\n"
            "async function af() { await Promise.resolve(); throw new Error('a_handled'); }\n"
            "af().catch(() => {});\n",
            "prom_handled.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        drain_jobs(rt);
        CHECK(log.pause_count == 0);
        CHECK(log.dbg_prom_events == 0);
        CHECK(log.host_prom_events == 0);

        /* (ii) Unhandled rejection (Promise.reject + async throw without catch). */
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(
            ctx,
            "Promise.reject(new Error('p_unhandled'));\n"
            "async function uf() { await Promise.resolve(); throw new Error('a_unhandled'); }\n"
            "uf();\n",
            "prom_unhandled.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        drain_jobs(rt);
        CHECK(log.dbg_prom_events == 2);
        CHECK(log.dbg_prom_handled[0] == false && log.dbg_prom_handled[1] == false);
        CHECK(log.host_prom_events == 2);
        CHECK(log.host_prom_handled[0] == false && log.host_prom_handled[1] == false);
        CHECK(log.pause_count ==
              2); /* 1 for Promise.reject + 1 for async throw (no double pause!) */

        /* (iii) Late-handled rejection (.catch attached AFTER rejection). */
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_NONE);
        v = eval_str(ctx,
                     "const lp = Promise.reject(new Error('p_late'));\n"
                     "lp.catch(() => {});\n",
                     "prom_late.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        drain_jobs(rt);
        CHECK(log.dbg_prom_events == 2);
        CHECK(log.dbg_prom_handled[0] == false && log.dbg_prom_handled[1] == true);
        CHECK(log.host_prom_events == 2);
        CHECK(log.host_prom_handled[0] == false && log.host_prom_handled[1] == true);
    }

    exc_log_clear(&log);
    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * 4. EvalInFrame writeback, dual exception/backtrace isolation, mid-Watch detach,
 *    this synthesis & block-scope shadowing
 * ============================================================================ */

typedef struct EvalTestState {
    int mode;
    int pause_idx;
    bool ok;
    int new_session_pauses;
} EvalTestState;

static QJSDebugResumeAction reconnect_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                               void *opaque)
{
    EvalTestState *st = (EvalTestState *)opaque;
    (void)ctx;
    CHECK(info->session_id >= 2);
    st->new_session_pauses++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static JSValue js_mid_watch_detach(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    EvalTestState *st = (EvalTestState *)JS_GetContextOpaque(ctx);
    QJSDebugCallbacks cbs2;
    (void)this_val;
    (void)argc;
    (void)argv;
    memset(&cbs2, 0, sizeof(cbs2));
    cbs2.struct_size = sizeof(cbs2);
    cbs2.on_pause = reconnect_on_pause;
    QJS_DebugDetach(rt);
    CHECK(QJS_DebugAttach(rt, ctx, &cbs2, st) == 0);
    return JS_UNDEFINED;
}

static QJSDebugResumeAction eval_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                          void *opaque)
{
    EvalTestState *st = (EvalTestState *)opaque;
    QJSDebugEvalResult res;
    int32_t iv = 0;

    if (st->mode == 1) {
        /* 4a: Outer closure + uncaptured local + shadowed local writeback. */
        CHECK(QJS_DebugEvalInFrame(
                  ctx, 0,
                  "outerVar = 100; localVar = 200; shared = 300; outerVar + localVar + shared",
                  strlen(
                      "outerVar = 100; localVar = 200; shared = 300; outerVar + localVar + shared"),
                  &res) == 0);
        CHECK(res.threw == 0);
        CHECK(JS_ToInt32(ctx, &iv, res.value) == 0 && iv == 600);
        JS_FreeValue(ctx, res.value);
        st->ok = true;
    } else if (st->mode == 2) {
        /* 4b: Outer detached JS_CLOSURE_REF must NOT write back to target local0. */
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "detachedOuter = 999; local0",
                                   strlen("detachedOuter = 999; local0"), &res) == 0);
        CHECK(res.threw == 0);
        CHECK(JS_ToInt32(ctx, &iv, res.value) == 0 && iv == 11);
        JS_FreeValue(ctx, res.value);
        st->ok = true;
    } else if (st->mode == 3) {
        /* 4c (i): Normal pause (no pending exc) -> JS_HasException must be false inside Watch,
         *         Watch syntax error returns SyntaxError, then program continues cleanly. */
        CHECK(!JS_HasException(ctx));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "1 + 2", 5, &res) == 0);
        CHECK(res.threw == 0 && JS_ToInt32(ctx, &iv, res.value) == 0 && iv == 3);
        JS_FreeValue(ctx, res.value);
        CHECK(!JS_HasException(ctx));

        CHECK(QJS_DebugEvalInFrame(ctx, 0, "let === bad", 11, &res) == 0);
        CHECK(res.threw == 1 && JS_IsError(res.exception));
        JS_FreeValue(ctx, res.exception);
        CHECK(!JS_HasException(ctx));
        st->ok = true;
    } else if (st->mode == 4) {
        /* 4c (ii): Paused on exception A -> Watch mutates x = 42 and throws B, then SyntaxError.
         *          Program must resume propagating A with A's original backtrace intact! */
        CHECK(info->reason == QJS_DEBUG_PAUSE_EXCEPTION);
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "x = 42; throw new Error('watch_B');",
                                   strlen("x = 42; throw new Error('watch_B');"), &res) == 0);
        CHECK(res.threw == 1);
        {
            char *m = exc_message_dup(ctx, res.exception);
            CHECK(strcmp(m, "watch_B") == 0);
            free(m);
        }
        JS_FreeValue(ctx, res.exception);

        CHECK(QJS_DebugEvalInFrame(ctx, 0, "((( broken", 10, &res) == 0);
        CHECK(res.threw == 1 && JS_IsError(res.exception));
        JS_FreeValue(ctx, res.exception);
        st->ok = true;
    } else if (st->mode == 5) {
        /* 4c (iii): Paused on `throw null;` -> Watch succeeds & throws B -> original `null` preserved! */
        CHECK(info->reason == QJS_DEBUG_PAUSE_EXCEPTION);
        CHECK(JS_IsNull(info->exception));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "2 + 3", 5, &res) == 0);
        CHECK(res.threw == 0 && JS_ToInt32(ctx, &iv, res.value) == 0 && iv == 5);
        JS_FreeValue(ctx, res.value);
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "throw 'watch_str';", 18, &res) == 0);
        CHECK(res.threw == 1);
        JS_FreeValue(ctx, res.exception);
        st->ok = true;
    } else if (st->mode == 6) {
        /* 4d (Rev 3.1 #3): Watch detaches & immediately reconnects mid-eval, then loops.
         *                  Watch must abort cleanly, clean up old session ONCE, restore exception A,
         *                  and resumed program's next debugger; must pause on NEW session! */
        const char *watch_code =
            "midWatchDetach(); let z = 0; for (let k = 0; k < 50000; k++) z += k; z;";
        CHECK(QJS_DebugEvalInFrame(ctx, 0, watch_code, strlen(watch_code), &res) == 0);
        CHECK(res.threw == 1); /* aborted by detach */
        JS_FreeValue(ctx, res.exception);
        st->ok = true;
    } else if (st->mode == 7) {
        /* 4e: `this` synthesis in Watch for function that never referenced `this`, and arrow fn. */
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "this.tag", 8, &res) == 0);
        CHECK(res.threw == 0);
        {
            char *s = val_to_cstr_dup(ctx, res.value);
            if (st->pause_idx == 0)
                CHECK(strcmp(s, "plain_receiver") == 0);
            else
                CHECK(strcmp(s, "arrow_receiver") == 0);
            free(s);
        }
        JS_FreeValue(ctx, res.value);
        st->pause_idx++;
        st->ok = true;
    } else if (st->mode == 8) {
        /* 4f: Block-scope shadowing + QJS_DebugGetFrameScopes + QJS_DebugSetFrameVar. */
        const char *expected[4] = {"inner1", "inner2", "outer", "outer"};
        QJSDebugScopeInfo scopes[8];
        uint32_t sc_count = 0, i;
        CHECK(st->pause_idx < 4);
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "v", 1, &res) == 0);
        CHECK(res.threw == 0);
        {
            char *s = val_to_cstr_dup(ctx, res.value);
            CHECK(strcmp(s, expected[st->pause_idx]) == 0);
            free(s);
        }
        JS_FreeValue(ctx, res.value);

        CHECK(QJS_DebugGetFrameScopes(ctx, 0, scopes, 8, &sc_count) == 0);
        CHECK(sc_count >= 2);
        /* Verify innermost scope object holds expected v. */
        {
            JSValue sv = JS_GetPropertyStr(ctx, scopes[0].object, "v");
            char *s = val_to_cstr_dup(ctx, sv);
            CHECK(strcmp(s, expected[st->pause_idx]) == 0);
            free(s);
            JS_FreeValue(ctx, sv);
        }
        if (st->pause_idx == 1) {
            /* Mutate block-scoped v via QJS_DebugSetFrameVar without touching outer v. */
            JSValue nv = JS_NewString(ctx, "inner2_edited");
            CHECK(QJS_DebugSetFrameVar(ctx, 0, scopes[0].scope_number, "v", nv) == 0);
            JS_FreeValue(ctx, nv);
        }
        for (i = 0; i < sc_count; i++)
            JS_FreeValue(ctx, scopes[i].object);
        st->pause_idx++;
        st->ok = true;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void test_eval_in_frame(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    EvalTestState st;
    QJSDebugCallbacks cbs;
    JSValue v, global, fn;

    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = eval_on_pause;

    JS_SetContextOpaque(ctx, &st);
    global = JS_GetGlobalObject(ctx);
    fn = JS_NewCFunction(ctx, js_mid_watch_detach, "midWatchDetach", 0);
    JS_SetPropertyStr(ctx, global, "midWatchDetach", fn);
    JS_FreeValue(ctx, global);

    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);

    /* 4a */
    memset(&st, 0, sizeof(st));
    st.mode = 1;
    v = eval_str(ctx,
                 "function outer() {\n"
                 "  let outerVar = 1, shared = 2;\n"
                 "  function inner() {\n"
                 "    let localVar = 3, shared = 4;\n"
                 "    debugger;\n"
                 "    return [outerVar, localVar, shared];\n"
                 "  }\n"
                 "  const r = inner();\n"
                 "  return [r[0], r[1], r[2], outerVar, shared];\n"
                 "}\n"
                 "outer().join(',');\n",
                 "wb_closure.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && st.ok);
    {
        char *s = val_to_cstr_dup(ctx, v);
        CHECK(strcmp(s, "100,200,300,100,2") == 0);
        free(s);
    }
    JS_FreeValue(ctx, v);

    /* 4b: Outer already returned -> detached JS_CLOSURE_REF must NOT overwrite target local0. */
    memset(&st, 0, sizeof(st));
    st.mode = 2;
    v = eval_str(ctx,
                 "function makeClosure() {\n"
                 "  let detachedOuter = 7;\n"
                 "  return function target() {\n"
                 "    let local0 = 11;\n"
                 "    debugger;\n"
                 "    return [detachedOuter, local0].join(',');\n"
                 "  };\n"
                 "}\n"
                 "const fn = makeClosure();\n"
                 "fn();\n",
                 "wb_detached.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && st.ok);
    {
        char *s = val_to_cstr_dup(ctx, v);
        CHECK(strcmp(s, "999,11") == 0);
        free(s);
    }
    JS_FreeValue(ctx, v);

    /* 4c (i): Normal pause Watch + SyntaxError */
    memset(&st, 0, sizeof(st));
    st.mode = 3;
    v = eval_str(ctx, "let a = 5; debugger; a;", "watch_normal.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && st.ok);
    {
        int32_t iv = 0;
        CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 5);
    }
    JS_FreeValue(ctx, v);

    /* 4c (ii): Dual exception A + Watch throws B & SyntaxError + original backtrace preserved */
    memset(&st, 0, sizeof(st));
    st.mode = 4;
    QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
    v = eval_str(ctx,
                 "globalThis.mutX = 0;\n"
                 "function throwerA() {\n"
                 "  let x = 1;\n"
                 "  try {\n"
                 "    throw new Error('orig_A');\n"
                 "  } finally {\n"
                 "    globalThis.mutX = x;\n"
                 "  }\n"
                 "}\n"
                 "throwerA();\n",
                 "dual_exc.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(v) && st.ok);
    {
        JSValue exc_a = JS_GetException(ctx);
        char *msg = exc_message_dup(ctx, exc_a);
        JSValue st_val = JS_GetPropertyStr(ctx, exc_a, "stack");
        char *stack_str = val_to_cstr_dup(ctx, st_val);
        CHECK(strcmp(msg, "orig_A") == 0);
        CHECK(stack_str != NULL && strstr(stack_str, "throwerA") != NULL);
        free(msg);
        free(stack_str);
        JS_FreeValue(ctx, st_val);
        JS_FreeValue(ctx, exc_a);
    }
    v = eval_str(ctx, "globalThis.mutX", "chk_x.js", JS_EVAL_TYPE_GLOBAL);
    {
        int32_t iv = 0;
        CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 42);
    }
    JS_FreeValue(ctx, v);

    /* 4c (iii): `throw null;` preserved across Watch */
    memset(&st, 0, sizeof(st));
    st.mode = 5;
    v = eval_str(ctx, "throw null;", "throw_null.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(v) && st.ok);
    {
        JSValue exc_null = JS_GetException(ctx);
        CHECK(JS_IsNull(exc_null));
        JS_FreeValue(ctx, exc_null);
    }
    QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_NONE);

    /* 4e: `this` synthesis (function without `this` + arrow capturing outer `this`) */
    memset(&st, 0, sizeof(st));
    st.mode = 7;
    v = eval_str(
        ctx,
        "const o1 = { tag: 'plain_receiver', f() { let k = 1; debugger; return k; } };\n"
        "o1.f();\n"
        "const o2 = { tag: 'arrow_receiver', g() { const a = () => { const t = this; debugger; return t; }; return a(); } };\n"
        "o2.g();\n",
        "this_synth.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && st.ok && st.pause_idx == 2);
    JS_FreeValue(ctx, v);

    /* 4f: Block-scope shadowing + dead-scope recovery + QJS_DebugSetFrameVar */
    memset(&st, 0, sizeof(st));
    st.mode = 8;
    v = eval_str(ctx,
                 "function blk(flag) {\n"
                 "  let v = 'outer';\n"
                 "  let seen2 = '';\n"
                 "  {\n"
                 "    let v = 'inner1';\n"
                 "    debugger;\n"
                 "    {\n"
                 "      let v = 'inner2';\n"
                 "      debugger;\n"
                 "      seen2 = v;\n"
                 "    }\n"
                 "  }\n"
                 "  debugger;\n"
                 "  if (flag) {\n"
                 "    let v = 'dead_branch';\n"
                 "    throw new Error('never');\n"
                 "  }\n"
                 "  debugger;\n"
                 "  return seen2 + '|' + v;\n"
                 "}\n"
                 "blk(false);\n",
                 "block_shadow.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && st.ok && st.pause_idx == 4);
    {
        char *s = val_to_cstr_dup(ctx, v);
        CHECK(strcmp(s, "inner2_edited|outer") == 0);
        free(s);
    }
    JS_FreeValue(ctx, v);

    /* 4d: Mid-Watch detach + abort + immediate reconnect! */
    memset(&st, 0, sizeof(st));
    st.mode = 6;
    QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
    v = eval_str(ctx,
                 "try {\n"
                 "  throw new Error('survive_detach');\n"
                 "} finally {\n"
                 "  debugger;\n"
                 "}\n",
                 "mid_watch_detach.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(v) && st.ok);
    {
        JSValue exc_a = JS_GetException(ctx);
        char *m = exc_message_dup(ctx, exc_a);
        CHECK(strcmp(m, "survive_detach") == 0);
        free(m);
        JS_FreeValue(ctx, exc_a);
    }
    /* The debugger; inside finally ran AFTER mid-Watch detach+reconnect -> MUST pause on new session! */
    CHECK(st.new_session_pauses == 1);

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * 5. debugger; exact start PC, line, column, jump compaction, dead code, eval completion
 * ============================================================================ */

typedef struct DbgStmtLog {
    int count;
    int lines[16];
    int cols[16];
    uint32_t pcs[16];
    QJSDebugPauseReason reasons[16];
} DbgStmtLog;

static QJSDebugResumeAction dbg_stmt_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                              void *opaque)
{
    DbgStmtLog *log = (DbgStmtLog *)opaque;
    QJSDebugFrameInfo fi;
    CHECK(QJS_DebugGetFrameInfo(JS_GetRuntime(ctx), 0, &fi) == 0);
    CHECK(fi.line == info->location.line);
    CHECK(fi.col == info->location.col);
    CHECK(fi.pc_offset == info->location.pc_offset);
    if (log->count < 16) {
        log->lines[log->count] = info->location.line;
        log->cols[log->count] = info->location.col;
        log->pcs[log->count] = info->location.pc_offset;
        log->reasons[log->count] = info->reason;
    }
    log->count++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void test_debugger_statement(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    DbgStmtLog log;
    QJSDebugCallbacks cbs;
    JSValue v;
    int32_t iv = 0;

    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = dbg_stmt_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &log) == 0);

    /* 5a: Adjacent lines + indented column */
    memset(&log, 0, sizeof(log));
    v = eval_str(ctx,
                 "let x = 1;\n"
                 "debugger;\n"
                 "  debugger;\n"
                 "x;\n",
                 "adj.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(log.count == 2);
    CHECK(log.reasons[0] == QJS_DEBUG_PAUSE_DEBUGGER_STMT);
    CHECK(log.lines[0] == 2 && log.cols[0] == 1);
    CHECK(log.lines[1] == 3 && log.cols[1] == 3);
    CHECK(log.pcs[1] > log.pcs[0]);

    /* 5b: Two debugger; on the SAME line (line 2 has 1-based cols 1 and 11; line 1 matches lexer). */
    memset(&log, 0, sizeof(log));
    v = eval_str(ctx, "\ndebugger; debugger;\n", "same_line.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(log.count == 2);
    CHECK(log.lines[0] == 2 && log.cols[0] == 1);
    CHECK(log.lines[1] == 2 && log.cols[1] == 11);
    CHECK(log.pcs[1] > log.pcs[0]);

    /* 5c: Surrounded by pass-3 jump compaction */
    memset(&log, 0, sizeof(log));
    v = eval_str(ctx,
                 "function jc(a, b) {\n"
                 "  let s = 0;\n"
                 "  if (a) { s += 1; }\n"
                 "  debugger;\n"
                 "  if (b) { s += 2; }\n"
                 "    debugger;\n"
                 "  return s;\n"
                 "}\n"
                 "jc(true, false);\n",
                 "jump_compact.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(log.count == 2);
    CHECK(log.lines[0] == 4 && log.cols[0] == 3);
    CHECK(log.lines[1] == 6 && log.cols[1] == 5);

    /* 5d: Unreachable dead debugger; -> 0 pauses */
    memset(&log, 0, sizeof(log));
    v = eval_str(ctx, "function dead() { return 7; debugger; } dead();", "dead.js",
                 JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &iv, v) == 0 && iv == 7);
    JS_FreeValue(ctx, v);
    CHECK(log.count == 0);

    /* 5e: Completion value of eval("1; debugger;") === 1 */
    memset(&log, 0, sizeof(log));
    v = eval_str(ctx, "eval('1; debugger;')", "completion.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &iv, v) == 0 && iv == 1);
    JS_FreeValue(ctx, v);
    CHECK(log.count == 1);
    CHECK(log.lines[0] == 1 && log.cols[0] == 3);

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * 6. Breakpoints, urlRegex, stepping, async/generator & QJS_DebugWriteJsonString
 * ============================================================================ */

typedef struct StepState {
    int count;
    int lines[32];
    uint32_t script_ids[32];
    QJSDebugPauseReason reasons[32];
    uint32_t bp_ids[32];
    QJSDebugResumeAction script_actions[32];
    int step_out_ret_val;
    bool got_step_out_ret;
} StepState;

static QJSDebugResumeAction step_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                          void *opaque)
{
    StepState *st = (StepState *)opaque;
    int idx = st->count;
    if (idx < 32) {
        st->lines[idx] = info->location.line;
        st->script_ids[idx] = info->location.script_id;
        st->reasons[idx] = info->reason;
        st->bp_ids[idx] = info->hit_breakpoint_id;
    }
    if (info->has_return_value) {
        int32_t rv = 0;
        if (JS_ToInt32(ctx, &rv, info->return_value) == 0) {
            st->step_out_ret_val = rv;
            st->got_step_out_ret = true;
        }
    }
    st->count++;
    if (idx < 32)
        return st->script_actions[idx];
    return QJS_DEBUG_RESUME_CONTINUE;
}

typedef struct JsonAcc {
    char buf[1024];
    size_t len;
} JsonAcc;

static int json_acc_write(const char *data, size_t len, void *opaque)
{
    JsonAcc *acc = (JsonAcc *)opaque;
    if (acc->len + len >= sizeof(acc->buf))
        return -1;
    memcpy(acc->buf + acc->len, data, len);
    acc->len += len;
    acc->buf[acc->len] = '\0';
    return 0;
}

static bool is_valid_utf8(const unsigned char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        unsigned char c = s[i];
        if (c < 0x80) {
            i++;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= len || (s[i + 1] & 0xC0) != 0x80)
                return false;
            uint32_t cp = ((uint32_t)(c & 0x1F) << 6) | (s[i + 1] & 0x3F);
            if (cp < 0x80)
                return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= len || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80)
                return false;
            uint32_t cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(s[i + 1] & 0x3F) << 6) |
                          (s[i + 2] & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))
                return false; /* lone surrogates MUST NOT appear as raw UTF-8! */
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= len || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80 ||
                (s[i + 3] & 0xC0) != 0x80)
                return false;
            uint32_t cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(s[i + 1] & 0x3F) << 12) |
                          ((uint32_t)(s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF)
                return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

static void check_json_roundtrip(JSContext *ctx, const char *js_expr, const char *must_contain)
{
    JSValue val = eval_str(ctx, js_expr, "jrt.js", JS_EVAL_TYPE_GLOBAL);
    JsonAcc acc;
    JSValue parsed;
    JSValue eq_fn;
    CHECK(!JS_IsException(val));
    acc.len = 0;
    acc.buf[0] = '\0';
    CHECK(QJS_DebugWriteJsonString(ctx, val, json_acc_write, &acc) == 0);
    CHECK(is_valid_utf8((const unsigned char *)acc.buf, acc.len));
    if (must_contain)
        CHECK(strstr(acc.buf, must_contain) != NULL);
    parsed = JS_ParseJSON(ctx, acc.buf, acc.len, "roundtrip.json");
    CHECK(!JS_IsException(parsed));
    eq_fn = eval_str(ctx, "(a, b) => a === b", "eq.js", JS_EVAL_TYPE_GLOBAL);
    {
        JSValueConst argv[2] = {val, parsed};
        JSValue eq = JS_Call(ctx, eq_fn, JS_UNDEFINED, 2, argv);
        CHECK(JS_ToBool(ctx, eq) == 1);
        JS_FreeValue(ctx, eq);
    }
    JS_FreeValue(ctx, eq_fn);
    JS_FreeValue(ctx, parsed);
    JS_FreeValue(ctx, val);
}

static void test_breakpoints_stepping_async_json(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    StepState st;
    QJSDebugCallbacks cbs;
    QJSDebugBreakpointSpec spec;
    QJSDebugLocation locs[16];
    uint32_t bp_id = 0, loc_count = 0;
    JSValue v;

    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = step_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);

    /* 6a: Regex helper + Pending urlRegex conditional breakpoint + sourceURL/sourceMappingURL */
    CHECK(QJS_DebugRegexMatch(ctx, "foo.*\\.js$", "file:///tmp/foo_bar.js") == 1);
    CHECK(QJS_DebugRegexMatch(ctx, "foo.*\\.js$", "file:///tmp/baz.ts") == 0);
    CHECK(QJS_DebugRegexMatch(ctx, "[invalid(", "abc") == -1);

    memset(&st, 0, sizeof(st));
    memset(&spec, 0, sizeof(spec));
    spec.url_regex = "app_virtual\\.js$";
    spec.line = 4;
    spec.condition = "i === 3";
    CHECK(QJS_DebugSetBreakpoint(rt, &spec, &bp_id, locs, 16, &loc_count) == 0);
    CHECK(bp_id > 0 && loc_count == 0); /* pending until script parses */

    v = eval_str(ctx,
                 "function runLoop() {\n"
                 "  let sum = 0;\n"
                 "  for (let i = 0; i < 6; i++) {\n"
                 "    sum += i;\n"
                 "  }\n"
                 "  return sum;\n"
                 "}\n"
                 "runLoop();\n"
                 "//# sourceURL=app_virtual.js\n"
                 "//# sourceMappingURL=app_virtual.js.map\n",
                 "raw_name.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(st.count == 1);
    CHECK(st.reasons[0] == QJS_DEBUG_PAUSE_BREAKPOINT);
    CHECK(st.bp_ids[0] == bp_id);
    CHECK(st.lines[0] == 4);

    /* Inspect script metadata & possible breakpoints & scriptHash breakpoint. */
    {
        uint32_t sc_cnt = QJS_DebugGetScriptCount(rt);
        uint32_t sid = QJS_DebugGetScriptIdAt(rt, sc_cnt - 1);
        QJSDebugScriptInfo sinfo;
        uint32_t pcnt = 0;
        uint32_t hash_bp = 0, hlocs = 0;
        CHECK(QJS_DebugGetScriptInfo(rt, sid, &sinfo) == 0);
        CHECK(sinfo.has_source_url == 1);
        CHECK(strcmp(sinfo.url, "app_virtual.js") == 0);
        CHECK(strcmp(sinfo.source_map_url, "app_virtual.js.map") == 0);
        CHECK(strlen(sinfo.hash) == 16);
        CHECK(QJS_DebugGetPossibleBreakpoints(rt, sid, 1, 1, 7, 10, locs, 16, &pcnt) == 0);
        CHECK(pcnt >= 3);

        memset(&spec, 0, sizeof(spec));
        spec.script_hash = sinfo.hash;
        spec.line = 6;
        CHECK(QJS_DebugSetBreakpoint(rt, &spec, &hash_bp, locs, 16, &hlocs) == 0);
        CHECK(hlocs == 1 && locs[0].line == 6);
        CHECK(QJS_DebugRemoveBreakpoint(rt, hash_bp) == 0);
        CHECK(QJS_DebugRemoveBreakpoint(rt, bp_id) == 0);
    }

    /* 6b: setSkipAllPauses suppresses & restores pauses */
    memset(&st, 0, sizeof(st));
    QJS_DebugSetSkipAllPauses(rt, 1);
    CHECK(QJS_DebugGetSkipAllPauses(rt) == 1);
    v = eval_str(ctx, "debugger; 1;", "skip1.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(st.count == 0);
    QJS_DebugSetSkipAllPauses(rt, 0);
    v = eval_str(ctx, "debugger; 2;", "skip2.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(st.count == 1);

    /* 6c: Stepping INTO -> OVER -> OUT (with returnValue capture!) */
    memset(&st, 0, sizeof(st));
    st.script_actions[0] = QJS_DEBUG_RESUME_STEP_INTO; /* from debugger; onto callee() call */
    st.script_actions[1] = QJS_DEBUG_RESUME_STEP_INTO; /* enter callee() */
    st.script_actions[2] = QJS_DEBUG_RESUME_STEP_OVER; /* step over line in callee */
    st.script_actions[3] = QJS_DEBUG_RESUME_STEP_OUT;  /* step out of callee -> captures 77 */
    st.script_actions[4] = QJS_DEBUG_RESUME_CONTINUE;
    v = eval_str(ctx,
                 "function callee(n) {\n"
                 "  let a = n + 1;\n"
                 "  let b = a * 7;\n"
                 "  return b;\n"
                 "}\n"
                 "function caller() {\n"
                 "  debugger;\n"
                 "  let r = callee(10);\n"
                 "  return r + 1;\n"
                 "}\n"
                 "caller();\n",
                 "stepping.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    {
        int32_t iv = 0;
        CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 78);
    }
    JS_FreeValue(ctx, v);
    CHECK(st.count >= 4);
    CHECK(st.got_step_out_ret && st.step_out_ret_val == 77);

    /* 6c2: Stepping into an unregistered pre-attach bootstrap function (script_id == 0)
     * must skip the unregistered frame and never pause at script_id == 0. */
    {
        JSRuntime *rt_boot = JS_NewRuntime();
        JSContext *ctx_boot = JS_NewContext(rt_boot);
        StepState st_boot;
        QJSDebugCallbacks cbs_boot;
        JSValue vb;
        int32_t iv_boot = 0;

        vb = eval_str(ctx_boot,
                      "function __bootHelper(n) {\n"
                      "  let a = n + 1;\n"
                      "  return a * 2;\n"
                      "}\n",
                      "bootstrap_pre_attach.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(vb));
        JS_FreeValue(ctx_boot, vb);

        memset(&st_boot, 0, sizeof(st_boot));
        st_boot.script_actions[0] = QJS_DEBUG_RESUME_STEP_INTO;
        st_boot.script_actions[1] = QJS_DEBUG_RESUME_STEP_INTO;
        st_boot.script_actions[2] = QJS_DEBUG_RESUME_STEP_INTO;
        st_boot.script_actions[3] = QJS_DEBUG_RESUME_CONTINUE;
        memset(&cbs_boot, 0, sizeof(cbs_boot));
        cbs_boot.struct_size = sizeof(cbs_boot);
        cbs_boot.on_pause = step_on_pause;
        CHECK(QJS_DebugAttach(rt_boot, ctx_boot, &cbs_boot, &st_boot) == 0);

        vb = eval_str(ctx_boot,
                      "function userEntry() {\n"
                      "  debugger;\n"
                      "  let r = __bootHelper(20);\n"
                      "  return r + 1;\n"
                      "}\n"
                      "userEntry();\n",
                      "user_step_boot.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(vb));
        CHECK(JS_ToInt32(ctx_boot, &iv_boot, vb) == 0 && iv_boot == 43);
        JS_FreeValue(ctx_boot, vb);
        CHECK(st_boot.count >= 2);
        for (int pi = 0; pi < st_boot.count && pi < 32; pi++)
            CHECK(st_boot.script_ids[pi] != 0);

        QJS_DebugDetach(rt_boot);
        JS_FreeContext(ctx_boot);
        JS_FreeRuntime(rt_boot);
    }

    /* 6d: Async & Generator pause & resume across await / yield */
    memset(&st, 0, sizeof(st));
    v = eval_str(ctx,
                 "function* gen() {\n"
                 "  let a = 1;\n"
                 "  debugger;\n"
                 "  yield a;\n"
                 "  a += 2;\n"
                 "  debugger;\n"
                 "  return a;\n"
                 "}\n"
                 "const g = gen();\n"
                 "const r1 = g.next().value;\n"
                 "const r2 = g.next().value;\n"
                 "async function af() {\n"
                 "  debugger;\n"
                 "  const x = await Promise.resolve(10);\n"
                 "  debugger;\n"
                 "  return x + r1 + r2;\n"
                 "}\n"
                 "globalThis.asyncDone = 0;\n"
                 "af().then(v => { globalThis.asyncDone = v; });\n",
                 "async_gen.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    drain_jobs(rt);
    CHECK(st.count == 4);
    v = eval_str(ctx, "globalThis.asyncDone", "chk_async.js", JS_EVAL_TYPE_GLOBAL);
    {
        int32_t iv = 0;
        CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 14);
    }
    JS_FreeValue(ctx, v);

    /* 6e: QJS_DebugWriteJsonString UTF-8 + lone UTF-16 surrogates + rope split surrogate pair */
    check_json_roundtrip(ctx, "'hello\\n\\t\"\\\\\\x01'", "\\n\\t\\\"\\\\\\u0001");
    check_json_roundtrip(ctx, "'中文测试'", "中文测试");
    check_json_roundtrip(ctx, "'\\uD83D\\uDE00'", NULL); /* valid surrogate pair -> 4-byte UTF-8 */
    check_json_roundtrip(ctx, "'\\uD800'", "\\ud800");   /* lone high surrogate -> \ud800 */
    check_json_roundtrip(ctx, "'\\uDC00'", "\\udc00");   /* lone low surrogate -> \udc00 */
    check_json_roundtrip(ctx, "'A' + '\\uD800' + 'B' + '\\uDC00'", "\\ud800");
    /* Rope string concatenating high & low surrogate across children -> valid 4-byte UTF-8! */
    check_json_roundtrip(
        ctx, "('prefix_long_enough_to_rope_' + '\\uD83D') + ('\\uDE00' + '_tail_rope')", NULL);

    /* 6f: File URL canonicalization sanity */
    {
        char out[512];
        size_t n = QJS_DebugCanonicalizeUrl("<eval>", out, sizeof(out));
        CHECK(n == 6 && strcmp(out, "<eval>") == 0);
        n = QJS_DebugCanonicalizeUrl("file:///a/b.js", out, sizeof(out));
        CHECK(strcmp(out, "file:///a/b.js") == 0);
#if defined(_WIN32)
        n = QJS_DebugCanonicalizeUrl("C:\\dev\\my app\\index.js", out, sizeof(out));
        CHECK(strncmp(out, "file:///C:/dev/my%20app/index.js", 32) == 0);
#else
        n = QJS_DebugCanonicalizeUrl("/tmp/my app/index.js", out, sizeof(out));
        CHECK(strcmp(out, "file:///tmp/my%20app/index.js") == 0);
#endif
    }

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * 7. External Audit M1 Regressions (P0-02, P0-03, P0-04, P1-01..04, P2-01..03,
 *    hot-attach read-only frames, on_script_parsed detach, in_free attach reject)
 * ============================================================================ */

typedef struct AuditSampleCtx {
    int mode; /* 1 = detach, 2 = detach + reattach */
    int sample_calls;
    int old_pauses;
    int new_pauses;
    QJSDebugCallbacks new_cbs;
} AuditSampleCtx;

static QJSDebugResumeAction audit_old_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                            void *opaque)
{
    AuditSampleCtx *st = (AuditSampleCtx *)opaque;
    (void)ctx;
    (void)info;
    st->old_pauses++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static QJSDebugResumeAction audit_new_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                            void *opaque)
{
    AuditSampleCtx *st = (AuditSampleCtx *)opaque;
    (void)ctx;
    (void)info;
    st->new_pauses++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void audit_on_sample(JSContext *ctx, void *opaque)
{
    AuditSampleCtx *st = (AuditSampleCtx *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    st->sample_calls++;
    QJS_DebugDetach(rt);
    if (st->mode == 2) {
        CHECK(QJS_DebugAttach(rt, ctx, &st->new_cbs, st) == 0);
    }
}

typedef struct AuditCondCtx {
    uint32_t bp_id;
    int old_pauses;
    uint32_t last_bp_id;
    int new_pauses;
    QJSDebugCallbacks new_cbs;
} AuditCondCtx;

static AuditCondCtx *g_cond_ctx = NULL;

static QJSDebugResumeAction cond_old_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                           void *opaque)
{
    AuditCondCtx *st = (AuditCondCtx *)opaque;
    (void)ctx;
    st->old_pauses++;
    st->last_bp_id = info->hit_breakpoint_id;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static QJSDebugResumeAction cond_new_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                           void *opaque)
{
    AuditCondCtx *st = (AuditCondCtx *)opaque;
    (void)ctx;
    (void)info;
    st->new_pauses++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static JSValue js_cond_action(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int32_t mode = 0;
    JSRuntime *rt = JS_GetRuntime(ctx);
    (void)this_val;
    if (argc > 0)
        JS_ToInt32(ctx, &mode, argv[0]);
    if (mode == 1) {
        CHECK(QJS_DebugRemoveBreakpoint(rt, g_cond_ctx->bp_id) == 0);
    } else if (mode == 2) {
        QJS_DebugDetach(rt);
    } else if (mode == 3) {
        QJS_DebugDetach(rt);
        CHECK(QJS_DebugAttach(rt, ctx, &g_cond_ctx->new_cbs, g_cond_ctx) == 0);
    } else if (mode == 4) {
        /* Force bps array growth during condition eval. */
        int k;
        for (k = 0; k < 12; k++) {
            QJSDebugBreakpointSpec extra;
            uint32_t eid = 0;
            memset(&extra, 0, sizeof(extra));
            extra.url = "nonexistent_extra.js";
            extra.line = k + 1;
            CHECK(QJS_DebugSetBreakpoint(rt, &extra, &eid, NULL, 0, NULL) == 0);
        }
    }
    return JS_TRUE;
}

typedef struct AuditStepAsyncCtx {
    int count;
    int got_ret;
    int32_t ret_val;
    int saw_exc_ret;
    QJSDebugResumeAction actions[8];
} AuditStepAsyncCtx;

static QJSDebugResumeAction audit_step_async_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                                   void *opaque)
{
    AuditStepAsyncCtx *st = (AuditStepAsyncCtx *)opaque;
    int idx = st->count++;
    if (info->has_return_value) {
        int32_t v = 0;
        st->got_ret++;
        if (JS_ToInt32(ctx, &v, info->return_value) == 0)
            st->ret_val = v;
        if (info->reason == QJS_DEBUG_PAUSE_EXCEPTION)
            st->saw_exc_ret = 1;
    }
    if (idx < 8)
        return st->actions[idx];
    return QJS_DEBUG_RESUME_CONTINUE;
}

typedef struct AuditRealmCtx {
    char watched[32];
    char listed[32];
    int set_global_rc;
    int watch_b_threw;
    int cross_frame_checked;
} AuditRealmCtx;

static QJSDebugResumeAction audit_realm_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                              void *opaque)
{
    AuditRealmCtx *st = (AuditRealmCtx *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    uint32_t depth, i;
    if (info->reason != QJS_DEBUG_PAUSE_DEBUGGER_STMT && info->reason != QJS_DEBUG_PAUSE_EXCEPTION)
        return QJS_DEBUG_RESUME_CONTINUE;
    depth = QJS_DebugGetStackDepth(rt);
    for (i = 0; i < depth; i++) {
        QJSDebugFrameInfo fi;
        if (QJS_DebugGetFrameInfo(rt, i, &fi) != 0 || strcmp(fi.function_name, "outerA") != 0)
            continue;
        QJSDebugEvalResult ev;
        const char *expr = "globalThis.realmMarker";
        if (QJS_DebugEvalInFrame(ctx, i, expr, strlen(expr), &ev) == 0) {
            if (!ev.threw) {
                const char *s = JS_ToCString(ctx, ev.value);
                if (s) {
                    snprintf(st->watched, sizeof(st->watched), "%s", s);
                    JS_FreeCString(ctx, s);
                }
            }
            JS_FreeValue(ctx, ev.value);
            JS_FreeValue(ctx, ev.exception);
        }
        if (info->reason == QJS_DEBUG_PAUSE_EXCEPTION) {
            const char *throw_expr = "(() => { throw new Error('watch_in_A'); })()";
            if (QJS_DebugEvalInFrame(ctx, i, throw_expr, strlen(throw_expr), &ev) == 0) {
                st->watch_b_threw = ev.threw;
                JS_FreeValue(ctx, ev.value);
                JS_FreeValue(ctx, ev.exception);
            }
        }
        {
            QJSDebugScopeInfo scopes[16];
            uint32_t cnt = 0, j;
            if (QJS_DebugGetFrameScopes(ctx, i, scopes, 16, &cnt) == 0) {
                for (j = 0; j < cnt; j++) {
                    if (scopes[j].type == QJS_DEBUG_SCOPE_GLOBAL) {
                        JSValue v = JS_GetPropertyStr(ctx, scopes[j].object, "realmMarker");
                        const char *s = JS_ToCString(ctx, v);
                        if (s) {
                            snprintf(st->listed, sizeof(st->listed), "%s", s);
                            JS_FreeCString(ctx, s);
                        }
                        JS_FreeValue(ctx, v);
                        JSValue nv = JS_NewString(ctx, "onlyA");
                        st->set_global_rc = QJS_DebugSetFrameVar(ctx, i, (int)j, "realmWrite", nv);
                        JS_FreeValue(ctx, nv);
                    }
                    JS_FreeValue(ctx, scopes[j].object);
                }
            }
        }
        st->cross_frame_checked = 1;
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

typedef struct AuditTdzCtx {
    int watch_const_threw;
    int watch_tdz_threw;
    int set_const_rc;
    int set_tdz_rc;
} AuditTdzCtx;

static QJSDebugResumeAction audit_tdz_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                            void *opaque)
{
    AuditTdzCtx *st = (AuditTdzCtx *)opaque;
    QJSDebugScopeInfo scopes[16];
    uint32_t cnt = 0, j;
    if (info->reason != QJS_DEBUG_PAUSE_DEBUGGER_STMT)
        return QJS_DEBUG_RESUME_CONTINUE;
    if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 16, &cnt) == 0) {
        for (j = 0; j < cnt; j++) {
            if (scopes[j].type == QJS_DEBUG_SCOPE_BLOCK) {
                QJSDebugEvalResult ev;
                CHECK(QJS_DebugEvalInFrame(ctx, 0, "fixed = 9", 9, &ev) == 0);
                st->watch_const_threw = ev.threw;
                JS_FreeValue(ctx, ev.value);
                JS_FreeValue(ctx, ev.exception);

                CHECK(QJS_DebugEvalInFrame(ctx, 0, "future", 6, &ev) == 0);
                st->watch_tdz_threw = ev.threw;
                JS_FreeValue(ctx, ev.value);
                JS_FreeValue(ctx, ev.exception);

                st->set_const_rc =
                    QJS_DebugSetFrameVar(ctx, 0, (int)j, "fixed", JS_NewInt32(ctx, 9));
                st->set_tdz_rc =
                    QJS_DebugSetFrameVar(ctx, 0, (int)j, "future", JS_NewInt32(ctx, 7));
            }
            JS_FreeValue(ctx, scopes[j].object);
        }
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

typedef struct AuditHotCtx {
    int checked;
    uint8_t inner_ro;
    uint8_t outer_ro;
    int inner_eval_rc;
    int outer_eval_rc;
    QJSDebugCallbacks cbs;
} AuditHotCtx;

static AuditHotCtx *g_hot_ctx = NULL;

static QJSDebugResumeAction audit_hot_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                            void *opaque)
{
    AuditHotCtx *st = (AuditHotCtx *)opaque;
    JSRuntime *rt = JS_GetRuntime(ctx);
    QJSDebugFrameInfo f0, f1;
    QJSDebugEvalResult ev;
    uint32_t depth, i;
    int outer_idx = -1;
    (void)info;
    CHECK(QJS_DebugGetFrameInfo(rt, 0, &f0) == 0);
    st->inner_ro = f0.is_readonly_args;
    st->inner_eval_rc = QJS_DebugEvalInFrame(ctx, 0, "1 + 2", 5, &ev);
    JS_FreeValue(ctx, ev.value);
    JS_FreeValue(ctx, ev.exception);

    depth = QJS_DebugGetStackDepth(rt);
    for (i = 1; i < depth; i++) {
        if (QJS_DebugGetFrameInfo(rt, i, &f1) == 0 && strcmp(f1.function_name, "outerHot") == 0) {
            outer_idx = (int)i;
            st->outer_ro = f1.is_readonly_args;
            break;
        }
    }
    CHECK(outer_idx > 0);
    st->outer_eval_rc = QJS_DebugEvalInFrame(ctx, (uint32_t)outer_idx, "a", 1, &ev);
    JS_FreeValue(ctx, ev.value);
    JS_FreeValue(ctx, ev.exception);
    st->checked = 1;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static JSValue js_hot_attach_and_call(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    (void)this_val;
    (void)argc;
    (void)argv;
    CHECK(QJS_DebugAttach(rt, ctx, &g_hot_ctx->cbs, g_hot_ctx) == 0);
    return eval_str(ctx, "function innerDbg() { debugger; return 99; } innerDbg();", "hot_inner.js",
                    JS_EVAL_TYPE_GLOBAL);
}

typedef struct AuditScriptCbCtx {
    char url[128];
    int end_line;
    int end_col;
    int detach_in_cb;
    size_t source_len_after_detach;
} AuditScriptCbCtx;

static void audit_on_script_parsed(JSContext *ctx, const QJSDebugScriptInfo *info, void *opaque)
{
    AuditScriptCbCtx *st = (AuditScriptCbCtx *)opaque;
    if (st->detach_in_cb) {
        QJS_DebugDetach(JS_GetRuntime(ctx));
        /* info->url and info->source must stay valid until callback returns! */
        st->source_len_after_detach = strlen(info->source);
    }
    snprintf(st->url, sizeof(st->url), "%s", info->url);
    st->end_line = info->end_line;
    st->end_col = info->end_col;
}

static int g_in_free_reattach_rc = 0;

static void audit_shutdown_try_reattach(JSRuntime *rt, void *opaque)
{
    JSContext *ctx = (JSContext *)opaque;
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    QJS_DebugDetach(rt);
    g_in_free_reattach_rc = QJS_DebugAttach(rt, ctx, &cbs, NULL);
}

static int g_fail_writer_calls = 0;
static int fail_json_writer(const char *data, size_t len, void *opaque)
{
    (void)data;
    (void)len;
    (void)opaque;
    g_fail_writer_calls++;
    return -1;
}

typedef struct AuditAsyncCounts {
    int throws;
    int rejection_pauses;
    int notifications;
} AuditAsyncCounts;

static QJSDebugResumeAction audit_async_count_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                                    void *opaque)
{
    AuditAsyncCounts *c = (AuditAsyncCounts *)opaque;
    (void)ctx;
    if (info->reason == QJS_DEBUG_PAUSE_EXCEPTION)
        c->throws++;
    else if (info->reason == QJS_DEBUG_PAUSE_PROMISE_REJECTION)
        c->rejection_pauses++;
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void audit_async_count_rej(JSContext *ctx, JSValueConst promise, JSValueConst reason,
                                  bool handled, void *opaque)
{
    AuditAsyncCounts *c = (AuditAsyncCounts *)opaque;
    (void)ctx;
    (void)promise;
    (void)reason;
    if (!handled)
        c->notifications++;
}

/* Internal test-only probe exported by debug-core.inc to verify GC cleanup of session tables. */
JS_EXTERN int qjs_debug_test_get_pending_counts(JSRuntime *rt, uint32_t *out_promise_records,
                                                uint32_t *out_throw_records);
JS_EXTERN int qjs_debug_test_hs_realloc_shrink_probe(const QJSDebugSnapshotAllocator *alloc,
                                                     size_t max_bytes, size_t initial_bytes,
                                                     size_t shrink_bytes, int *out_shrunk,
                                                     size_t *out_live_bytes,
                                                     size_t *out_peak_bytes);

static void run_async_dedup_case(const char *name, const char *src, QJSDebugPauseOnExceptions mode,
                                 int exp_throws, int exp_rej_pauses, int exp_notifs, bool run_gc)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    AuditAsyncCounts c;
    QJSDebugCallbacks cbs;
    JSValue v;
    uint32_t prom_recs = 99, throw_recs = 99;

    memset(&c, 0, sizeof(c));
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = audit_async_count_pause;
    cbs.on_promise_rejection = audit_async_count_rej;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &c) == 0);
    QJS_DebugSetPauseOnExceptions(rt, mode);

    v = eval_str(ctx, src, name, JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    drain_jobs(rt);
    if (run_gc) {
        JS_RunGC(rt);
        CHECK(qjs_debug_test_get_pending_counts(rt, &prom_recs, &throw_recs) == 0);
        CHECK(prom_recs == 0 && throw_recs == 0);
        v = eval_str(ctx, "Promise.reject(9);", "after_gc_rej.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        drain_jobs(rt);
    }

    CHECK(c.throws == exp_throws);
    CHECK(c.rejection_pauses == exp_rej_pauses);
    CHECK(c.notifications == exp_notifs);
    CHECK(qjs_debug_test_get_pending_counts(rt, &prom_recs, &throw_recs) == 0);
    CHECK(prom_recs == 0 && throw_recs == 0);

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_audit_m1_regressions(void)
{
    /* 7A (P0-02): on_sample detaching and detaching+reattaching with simultaneous pause signal. */
    for (int mode = 1; mode <= 2; mode++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        AuditSampleCtx st;
        QJSDebugCallbacks cbs;
        QJSDebugSignal *sig;
        JSValue v;

        memset(&st, 0, sizeof(st));
        st.mode = mode;
        memset(&st.new_cbs, 0, sizeof(st.new_cbs));
        st.new_cbs.struct_size = sizeof(st.new_cbs);
        st.new_cbs.on_pause = audit_new_pause;

        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = audit_old_pause;
        cbs.on_sample = audit_on_sample;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);
        sig = QJS_DebugAcquireSignal(rt);
        CHECK(QJS_DebugSignalSample(sig) == 1);
        CHECK(QJS_DebugSignalPause(sig) == 1);
        /* Loop enough iterations to trigger __js_poll_interrupts (JS_INTERRUPT_COUNTER_INIT). */
        v = eval_str(ctx, "var s = 0; for (var i = 0; i < 20000; i++) s += i; s;", "samp.js",
                     JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        CHECK(st.sample_calls == 1);
        CHECK(st.old_pauses == 0);
        CHECK(st.new_pauses == 0);
        if (mode == 2) {
            /* New session must still work cleanly on a fresh debugger; statement. */
            v = eval_str(ctx, "debugger; 1;", "after_samp.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(st.new_pauses == 1);
        }
        QJS_DebugReleaseSignal(sig);
        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 7B (P0-03): Conditional breakpoint self-removal, detach, detach+reattach, bps realloc. */
    for (int mode = 1; mode <= 4; mode++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        AuditCondCtx st;
        QJSDebugCallbacks cbs;
        QJSDebugBreakpointSpec spec;
        JSValue g, v;
        char cond_buf[64];

        memset(&st, 0, sizeof(st));
        memset(&st.new_cbs, 0, sizeof(st.new_cbs));
        st.new_cbs.struct_size = sizeof(st.new_cbs);
        st.new_cbs.on_pause = cond_new_pause;
        g_cond_ctx = &st;

        g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__condAction",
                          JS_NewCFunction(ctx, js_cond_action, "__condAction", 1));
        JS_FreeValue(ctx, g);

        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = cond_old_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);

        snprintf(cond_buf, sizeof(cond_buf), "__condAction(%d)", mode);
        memset(&spec, 0, sizeof(spec));
        spec.url = "cond_mut.js";
        spec.line = 2;
        spec.condition = cond_buf;
        CHECK(QJS_DebugSetBreakpoint(rt, &spec, &st.bp_id, NULL, 0, NULL) == 0);

        v = eval_str(ctx,
                     "function hitMe() {\n"
                     "  var x = 1;\n"
                     "  return x;\n"
                     "}\n"
                     "hitMe();\n",
                     "cond_mut.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);

        if (mode == 1 || mode == 2 || mode == 3) {
            CHECK(st.old_pauses == 0);
            CHECK(st.new_pauses == 0);
            if (mode == 3) {
                v = eval_str(ctx, "debugger; 2;", "cond_reconn.js", JS_EVAL_TYPE_GLOBAL);
                CHECK(!JS_IsException(v));
                JS_FreeValue(ctx, v);
                CHECK(st.new_pauses == 1);
            }
        } else {
            CHECK(st.old_pauses == 1);
            CHECK(st.last_bp_id == st.bp_id);
        }
        g_cond_ctx = NULL;
        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 7C (P0-04): STEP_OUT normal async return captures value; throw exit publishes NO return val. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        AuditStepAsyncCtx st;
        QJSDebugCallbacks cbs;
        JSValue v;

        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = audit_step_async_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);

        /* Async normal OP_return_async: STEP_OUT inside af() captures 88 when caller steps. */
        memset(&st, 0, sizeof(st));
        st.actions[0] = QJS_DEBUG_RESUME_STEP_OUT;
        st.actions[1] = QJS_DEBUG_RESUME_CONTINUE;
        v = eval_str(ctx,
                     "async function af() {\n"
                     "  debugger;\n"
                     "  return 88;\n"
                     "}\n"
                     "function driver() {\n"
                     "  const p = af();\n"
                     "  return p;\n"
                     "}\n"
                     "driver();\n",
                     "async_step_out.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        drain_jobs(rt);
        CHECK(st.got_ret == 1 && st.ret_val == 88);

        /* Generator/async throw exit via gen.throw() must NOT publish a return value. */
        memset(&st, 0, sizeof(st));
        st.actions[0] = QJS_DEBUG_RESUME_STEP_OUT;
        st.actions[1] = QJS_DEBUG_RESUME_CONTINUE;
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_ALL);
        v = eval_str(ctx,
                     "function* g() { yield 55; }\n"
                     "const it = g();\n"
                     "it.next();\n"
                     "try { it.throw(new Error('gen_boom')); } catch (_) {}\n",
                     "gen_throw_exit.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        CHECK(st.got_ret == 0 && st.saw_exc_ret == 0);

        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 7D (P1-01): Caught async throw + independent Promise.reject; handled await in UNCAUGHT. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        ExcLog log;
        QJSDebugCallbacks cbs;
        JSValue v;
        int32_t iv = 0;

        memset(&log, 0, sizeof(log));
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = exc_on_pause;
        cbs.on_promise_rejection = exc_on_promise_rejection;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &log) == 0);

        /* (i) ALL: caught throw inside async + independent Promise.reject(2). */
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_ALL);
        v = eval_str(ctx,
                     "async function f(){ try { throw 1; } catch (e) {} }\n"
                     "f();\n"
                     "Promise.reject(2);\n",
                     "indep_rej.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        CHECK(log.pause_count == 2);
        CHECK(log.reasons[0] == QJS_DEBUG_PAUSE_EXCEPTION);
        CHECK(log.reasons[1] == QJS_DEBUG_PAUSE_PROMISE_REJECTION);
        CHECK(log.dbg_prom_events == 1 && log.dbg_prom_handled[0] == false);

        /* (ii) UNCAUGHT: deferred rejection caught by async try/catch around await -> 0 pauses. */
        exc_log_clear(&log);
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        v = eval_str(
            ctx,
            "let rejectLater;\n"
            "let pending = new Promise((_, r) => { rejectLater = r; });\n"
            "globalThis.caughtIt = 0;\n"
            "async function handledAwait() { try { await pending; } catch (e) { caughtIt = e; } }\n"
            "handledAwait();\n"
            "rejectLater(17);\n",
            "handled_await.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        drain_jobs(rt);
        CHECK(log.pause_count == 0);
        CHECK(log.dbg_prom_events == 0);
        v = eval_str(ctx, "caughtIt", "chk_c.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_ToInt32(ctx, &iv, v) == 0 && iv == 17);
        JS_FreeValue(ctx, v);

        exc_log_clear(&log);
        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);

        /* (iii) P1-01a & P1-01b: await inside finally, nested >8 in-flight async throws,
         * async generator await-finally, finally-return cleanup, and GC abandoned cleanup,
         * checked under both ALL and UNCAUGHT modes. */
        {
            const QJSDebugPauseOnExceptions modes[2] = {QJS_DEBUG_PAUSE_EXC_ALL,
                                                        QJS_DEBUG_PAUSE_EXC_UNCAUGHT};
            for (int mi = 0; mi < 2; mi++) {
                QJSDebugPauseOnExceptions m = modes[mi];
                run_async_dedup_case("async_direct.js", "async function f(){throw 1} f()", m, 1, 0,
                                     1, false);
                run_async_dedup_case("async_sync_fin.js",
                                     "async function f(){try{throw 1}finally{void 0}} f()", m, 1, 0,
                                     1, false);
                run_async_dedup_case("async_await_fin.js",
                                     "async function f(){try{throw 1}finally{await 0}} f()", m, 1,
                                     0, 1, false);
                run_async_dedup_case(
                    "async_double_await_fin.js",
                    "async function f(){try{throw 1}finally{await 0;try{throw 2}catch(_){}await 0}} f()",
                    m, (m == QJS_DEBUG_PAUSE_EXC_ALL) ? 2 : 1, 0, 1, false);
                run_async_dedup_case(
                    "async_fin_ret_override.js",
                    "async function f(){try{throw 1}finally{await 0;return 42}} f(); Promise.reject(9);",
                    m, 1, 1, 1, false);
                run_async_dedup_case(
                    "async_gen_await_fin.js",
                    "async function* ag(){try{throw 17}finally{await 0}} ag().next()", m, 1, 0, 1,
                    false);
                run_async_dedup_case(
                    "async_gen_yield_two_reqs.js",
                    "globalThis.firstOK=false;"
                    "async function* g(){try{throw 17}finally{yield 7}}"
                    "const it=g();it.next().then(r=>{firstOK=!r.done&&r.value===7;if(!firstOK)throw 99});it.next();",
                    m, 1, 0, 1, false);
                run_async_dedup_case(
                    "async_gen_yield_interleaved_rej.js",
                    "async function* g(){try{throw 17}finally{yield 7}}"
                    "const it=g();it.next().then(()=>{Promise.reject(99)});it.next();",
                    m, 1, 1, 2, false);
                run_async_dedup_case(
                    "async_gen_multi_yield_await.js",
                    "async function* g(){try{throw 17}finally{yield 7;yield 8;await 0}}"
                    "const it=g();it.next();it.next();it.next();",
                    m, 1, 0, 1, false);
                run_async_dedup_case("async_nest_9.js",
                                     "async function f(n){try{throw n}finally{if(n)f(n-1)}} f(8)",
                                     m, 9, 0, 9, false);
                run_async_dedup_case(
                    "async_nest_20_await.js",
                    "async function f(n){try{throw n}finally{if(n)f(n-1);await 0}} f(19)", m, 20, 0,
                    20, false);
                run_async_dedup_case(
                    "async_abandoned_gc.js",
                    "async function ab(){try{throw 1}finally{await new Promise(()=>{})}} ab()", m,
                    1, 1, 1, true);
                run_async_dedup_case(
                    "gen_abandoned_gc.js",
                    "function* g(){try{throw 1}finally{yield 0}} {let it=g();it.next();}", m, 1, 1,
                    1, true);
                run_async_dedup_case(
                    "async_gen_abandoned_gc.js",
                    "async function* g(){try{throw 1}finally{yield 0}} {let it=g();it.next();}", m,
                    1, 1, 1, true);

                /* Live suspended frame retains its throw record across GC and resumes cleanly. */
                {
                    JSRuntime *lrt = JS_NewRuntime();
                    JSContext *lctx = JS_NewContext(lrt);
                    AuditAsyncCounts lc;
                    QJSDebugCallbacks lcbs;
                    uint32_t pr = 99, tr = 99;
                    JSValue lv;

                    memset(&lc, 0, sizeof(lc));
                    memset(&lcbs, 0, sizeof(lcbs));
                    lcbs.struct_size = sizeof(lcbs);
                    lcbs.on_pause = audit_async_count_pause;
                    lcbs.on_promise_rejection = audit_async_count_rej;
                    CHECK(QJS_DebugAttach(lrt, lctx, &lcbs, &lc) == 0);
                    QJS_DebugSetPauseOnExceptions(lrt, m);

                    lv = eval_str(
                        lctx,
                        "globalThis.__resume = null;\n"
                        "async function live(){try{throw 17}finally{await new Promise(r=>{__resume=r})}}\n"
                        "globalThis.__lp = live();\n",
                        "live_gc_resume.js", JS_EVAL_TYPE_GLOBAL);
                    CHECK(!JS_IsException(lv));
                    JS_FreeValue(lctx, lv);
                    drain_jobs(lrt);
                    JS_RunGC(lrt);
                    CHECK(qjs_debug_test_get_pending_counts(lrt, &pr, &tr) == 0);
                    CHECK(pr == 0 && tr == 1);

                    lv = eval_str(lctx, "__resume();", "live_gc_go.js", JS_EVAL_TYPE_GLOBAL);
                    CHECK(!JS_IsException(lv));
                    JS_FreeValue(lctx, lv);
                    drain_jobs(lrt);
                    CHECK(lc.throws == 1 && lc.rejection_pauses == 0 && lc.notifications == 1);
                    CHECK(qjs_debug_test_get_pending_counts(lrt, &pr, &tr) == 0);
                    CHECK(pr == 0 && tr == 0);

                    QJS_DebugDetach(lrt);
                    JS_FreeContext(lctx);
                    JS_FreeRuntime(lrt);
                }
            }
        }
    }

    /* 7E (P1-02): Cross-Realm outer frame Watch, Global scope read/write, and backtrace isolation. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *a = JS_NewContext(rt);
        JSContext *b = JS_NewContext(rt);
        AuditRealmCtx st;
        QJSDebugCallbacks cbs;
        JSValue b_func, ga, v, exc;

        memset(&st, 0, sizeof(st));
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = audit_realm_pause;
        CHECK(QJS_DebugAttach(rt, a, &cbs, &st) == 0);

        v = eval_str(b, "globalThis.realmMarker = 'B';", "b_mark.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(b, v);
        b_func =
            eval_str(b, "(function inB(){ debugger; return 4; })", "b_fn.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(b_func));
        ga = JS_GetGlobalObject(a);
        JS_SetPropertyStr(a, ga, "intoB", b_func);
        JS_FreeValue(a, ga);

        v = eval_str(a,
                     "globalThis.realmMarker = 'A';\n"
                     "function outerA() { return intoB() + 1; }\n"
                     "outerA();\n",
                     "a_fn.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(a, v);
        CHECK(st.cross_frame_checked == 1);
        CHECK(strcmp(st.watched, "A") == 0);
        CHECK(strcmp(st.listed, "A") == 0);
        CHECK(st.set_global_rc == 0);

        /* Verify global write only mutated Realm A, never Realm B. */
        v = eval_str(a, "globalThis.realmWrite === 'onlyA'", "chk_a.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_ToBool(a, v) == 1);
        JS_FreeValue(a, v);
        v = eval_str(b, "globalThis.realmWrite === undefined", "chk_b.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_ToBool(b, v) == 1);
        JS_FreeValue(b, v);

        /* Cross-Realm Watch throwing Error B while paused on Error A preserves A's message & stack. */
        memset(&st, 0, sizeof(st));
        QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
        b_func = eval_str(b, "(function throwInB(){ throw new Error('err_from_B'); })", "b_err.js",
                          JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(b_func));
        ga = JS_GetGlobalObject(a);
        JS_SetPropertyStr(a, ga, "throwInB", b_func);
        JS_FreeValue(a, ga);
        v = eval_str(a, "function outerA(){ return throwInB(); } outerA();", "a_err.js",
                     JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(v));
        exc = JS_GetException(a);
        {
            char *m = exc_message_dup(a, exc);
            JSValue stk = JS_GetPropertyStr(a, exc, "stack");
            const char *ss = JS_ToCString(a, stk);
            CHECK(strcmp(m, "err_from_B") == 0);
            CHECK(ss && strstr(ss, "throwInB") != NULL && strstr(ss, "outerA") != NULL);
            if (ss)
                JS_FreeCString(a, ss);
            JS_FreeValue(a, stk);
            free(m);
        }
        JS_FreeValue(a, exc);
        CHECK(st.watch_b_threw == 1);

        QJS_DebugDetach(rt);
        JS_FreeContext(b);
        JS_FreeContext(a);
        JS_FreeRuntime(rt);
    }

    /* 7F (P1-03 + hot-attach read-only frames + on_script_parsed detach + in_free attach). */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        AuditTdzCtx tdz;
        QJSDebugCallbacks cbs;
        JSValue v;

        memset(&tdz, 0, sizeof(tdz));
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        cbs.on_pause = audit_tdz_pause;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &tdz) == 0);

        v = eval_str(ctx,
                     "(function(){\n"
                     "  const fixed = 1;\n"
                     "  debugger;\n"
                     "  let observed;\n"
                     "  try { observed = future; } catch (e) { observed = 'TDZ'; }\n"
                     "  let future = 2;\n"
                     "  return [fixed, observed].join(',');\n"
                     "})()\n",
                     "tdz_const.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        {
            const char *s = JS_ToCString(ctx, v);
            CHECK(s && strcmp(s, "1,TDZ") == 0);
            if (s)
                JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, v);
        CHECK(tdz.watch_const_threw == 1 && tdz.watch_tdz_threw == 1);
        CHECK(tdz.set_const_rc == -1 && tdz.set_tdz_rc == -1);
        QJS_DebugDetach(rt);

        /* Hot-attach: pre-attach frame outerHot reports is_readonly_args=1 & rejects EvalInFrame. */
        {
            AuditHotCtx hot;
            JSValue g = JS_GetGlobalObject(ctx);
            int32_t iv = 0;
            memset(&hot, 0, sizeof(hot));
            hot.cbs.struct_size = sizeof(hot.cbs);
            hot.cbs.on_pause = audit_hot_pause;
            g_hot_ctx = &hot;
            JS_SetPropertyStr(ctx, g, "__hotAttach",
                              JS_NewCFunction(ctx, js_hot_attach_and_call, "__hotAttach", 0));
            JS_FreeValue(ctx, g);
            v = eval_str(ctx, "function outerHot(a) { return __hotAttach(); } outerHot(7);",
                         "hot_outer.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &iv, v) == 0 && iv == 99);
            JS_FreeValue(ctx, v);
            CHECK(hot.checked == 1);
            CHECK(hot.inner_ro == 0 && hot.inner_eval_rc == 0);
            CHECK(hot.outer_ro == 1 && hot.outer_eval_rc == -1);
            g_hot_ctx = NULL;
            QJS_DebugDetach(rt);
        }

        /* P1-04, P2-01, P2-02, P2-03 & on_script_parsed detach safety. */
        {
            AuditScriptCbCtx sc;
            memset(&sc, 0, sizeof(sc));
            memset(&cbs, 0, sizeof(cbs));
            cbs.struct_size = sizeof(cbs);
            cbs.on_script_parsed = audit_on_script_parsed;
            CHECK(QJS_DebugAttach(rt, ctx, &cbs, &sc) == 0);

            /* Template literal must NOT override script URL. */
            v = eval_str(ctx, "const t = `x\n//# sourceURL=inside-template.js\ny`;", "literal.js",
                         JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(strcmp(sc.url, "literal.js") == 0);

            /* Real line comment + CRLF + repeated directive (last wins). */
            v = eval_str(ctx,
                         "var z = 1;\r\n"
                         "//# sourceURL=first.js\r\n"
                         "//# sourceURL=last.js\r\n",
                         "orig.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(strcmp(sc.url, "last.js") == 0);

            /* UTF-16 BMP & supplementary columns + CR / CRLF / LS line endings. */
            v = eval_str(ctx, "'\xe4\xb8\xad'", "col_bmp.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(sc.end_line == 1 && sc.end_col == 4);

            v = eval_str(ctx, "'\xf0\x9f\x98\x80'", "col_supp.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(sc.end_line == 1 && sc.end_col == 5);

            v = eval_str(ctx, "1\r2", "cr.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(sc.end_line == 2 && sc.end_col == 2);

            v = eval_str(ctx, "1\r\n2", "crlf.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(sc.end_line == 2 && sc.end_col == 2);

            v = eval_str(ctx,
                         "1\xe2\x80\xa8"
                         "2",
                         "ls.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(sc.end_line == 2 && sc.end_col == 2);

            /* Non-ASCII BMP regex match & URL truncation NUL termination. */
            CHECK(QJS_DebugRegexMatch(ctx, "^.$", "\xe4\xb8\xad") == 1);
            CHECK(QJS_DebugRegexMatch(ctx, "^\xe4\xb8\xad$", "\xe4\xb8\xad") == 1);
            {
#ifdef _WIN32
                char small_buf[13];
                memset(small_buf, '~', sizeof(small_buf));
                size_t need = QJS_DebugCanonicalizeUrl("C:\\ a", small_buf, sizeof(small_buf));
                CHECK(need == strlen("file:///C:/%20a"));
                CHECK(strcmp(small_buf, "file:///C:/") == 0);
                CHECK(strchr(small_buf, '~') == NULL);
#else
                char small_buf[10];
                memset(small_buf, '~', sizeof(small_buf));
                size_t need = QJS_DebugCanonicalizeUrl("/ ", small_buf, sizeof(small_buf));
                CHECK(need == 11);
                CHECK(strcmp(small_buf, "file:///") == 0);
                CHECK(strchr(small_buf, '~') == NULL);
#endif
            }
#ifdef _WIN32
            {
                char unc_buf[128];
                size_t unc_len =
                    QJS_DebugCanonicalizeUrl("\\\\server\\share\\a b.js", unc_buf, sizeof(unc_buf));
                CHECK(unc_len == strlen("file://server/share/a%20b.js"));
                CHECK(strcmp(unc_buf, "file://server/share/a%20b.js") == 0);
            }
#endif

            /* JSON writer failure stops immediately on first error. */
            g_fail_writer_calls = 0;
            v = eval_str(ctx, "'a'.repeat(1050) + 'z'", "json_fail.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            CHECK(QJS_DebugWriteJsonString(ctx, v, fail_json_writer, NULL) == -1);
            CHECK(g_fail_writer_calls == 1);
            JS_FreeValue(ctx, v);

            /* Detaching inside on_script_parsed keeps borrowed info fields alive until return. */
            sc.detach_in_cb = 1;
            v = eval_str(ctx, "42;", "detach_cb.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);
            CHECK(sc.source_len_after_detach == 3);
            CHECK(QJS_DebugIsAttached(rt) == 0);
        }

        /* Reject QJS_DebugAttach during JS_FreeRuntime (in_free == true). */
        {
            g_in_free_reattach_rc = 0;
            memset(&cbs, 0, sizeof(cbs));
            cbs.struct_size = sizeof(cbs);
            cbs.on_shutdown = audit_shutdown_try_reattach;
            CHECK(QJS_DebugAttach(rt, ctx, &cbs, ctx) == 0);
            /* Drop host ctx ref (remains in intrinsic cycle until JS_FreeRuntime -> JS_RunGC);
             * qjs_debug_on_runtime_free fires with rt->in_free == true -> re-attach must fail! */
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            CHECK(g_in_free_reattach_rc == -1);
        }
    }
}

/* ============================================================================
 * Test 8: M4 Native-Speed CPU Sampling & Read-Only Hybrid-GC-Safe Heap Snapshot
 * ============================================================================ */

typedef struct M4SampleState {
    uint32_t sample_count;
    uint32_t saw_inner;
    uint32_t saw_outer;
    uint32_t saw_url;
    uint32_t max_depth;
    uint32_t saw_branch_decl;
    uint32_t saw_branch_left;
    uint32_t saw_branch_right;
    uint32_t saw_branch_other;
} M4SampleState;

static void m4_on_sample(JSContext *ctx, void *opaque)
{
    M4SampleState *st = (M4SampleState *)opaque;
    QJSDebugSampleFrame frames[32];
    uint32_t count = 0, i;

    st->sample_count++;
    if (QJS_DebugCaptureSampleStack(JS_GetRuntime(ctx), frames, 32, &count) == 0) {
        if (count > st->max_depth)
            st->max_depth = count;
        for (i = 0; i < count; i++) {
            if (strcmp(frames[i].function_name, "innerWork") == 0)
                st->saw_inner++;
            if (strcmp(frames[i].function_name, "outerWork") == 0)
                st->saw_outer++;
            if (strstr(frames[i].url, "native_prof.js") != NULL && frames[i].line > 0 &&
                frames[i].func_line > 0)
                st->saw_url++;
            if (i == 0 && strcmp(frames[i].function_name, "selectedBranch") == 0 &&
                frames[i].line > 0) {
                if (frames[i].line == 1)
                    st->saw_branch_decl++;
                else if (frames[i].line >= 5 && frames[i].line <= 8)
                    st->saw_branch_left++;
                else if (frames[i].line >= 10 && frames[i].line <= 13)
                    st->saw_branch_right++;
                else if (frames[i].line != 4)
                    st->saw_branch_other++;
            }
        }
    }
}

typedef struct M4SamplerArg {
    QJSDebugSignal *sig;
#if defined(_WIN32)
    volatile LONG stop_flag;
#else
    atomic_int stop_flag;
#endif
} M4SamplerArg;

#if !defined(__wasi__) && !defined(__EMSCRIPTEN__)
static int m4_sampler_should_stop(M4SamplerArg *a)
{
#if defined(_WIN32)
    return InterlockedCompareExchange(&a->stop_flag, 0, 0) != 0;
#else
    return atomic_load_explicit(&a->stop_flag, memory_order_acquire) != 0;
#endif
}

static void m4_sampler_request_stop(M4SamplerArg *a)
{
#if defined(_WIN32)
    InterlockedExchange(&a->stop_flag, 1);
#else
    atomic_store_explicit(&a->stop_flag, 1, memory_order_release);
#endif
}

#if defined(_WIN32)
static DWORD WINAPI m4_sampler_thread_fn(LPVOID arg)
{
    M4SamplerArg *a = (M4SamplerArg *)arg;
    while (!m4_sampler_should_stop(a)) {
        (void)QJS_DebugSignalSample(a->sig);
        sleep_ms(1);
    }
    return 0;
}
#else
static void *m4_sampler_thread_fn(void *arg)
{
    M4SamplerArg *a = (M4SamplerArg *)arg;
    while (!m4_sampler_should_stop(a)) {
        (void)QJS_DebugSignalSample(a->sig);
        sleep_ms(1);
    }
    return NULL;
}
#endif
#endif

typedef struct M4HeapBuf {
    char *data;
    size_t len;
    size_t cap;
    uint32_t chunks;
    uint32_t invalid_utf8_chunks;
    uint32_t progress_calls;
    uint32_t last_done;
    uint32_t last_total;
    int saw_finished;
} M4HeapBuf;

static int m4_is_valid_utf8(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80u) {
            i++;
        } else if ((c & 0xE0u) == 0xC0u) {
            if (i + 1u >= n || (s[i + 1u] & 0xC0u) != 0x80u || c < 0xC2u)
                return 0;
            i += 2u;
        } else if ((c & 0xF0u) == 0xE0u) {
            if (i + 2u >= n || (s[i + 1u] & 0xC0u) != 0x80u || (s[i + 2u] & 0xC0u) != 0x80u)
                return 0;
            i += 3u;
        } else if ((c & 0xF8u) == 0xF0u) {
            if (i + 3u >= n || (s[i + 1u] & 0xC0u) != 0x80u || (s[i + 2u] & 0xC0u) != 0x80u ||
                (s[i + 3u] & 0xC0u) != 0x80u || c > 0xF4u)
                return 0;
            i += 4u;
        } else {
            return 0;
        }
    }
    return 1;
}

static int m4_heap_chunk_cb(const char *chunk, size_t len, void *opaque)
{
    M4HeapBuf *b = (M4HeapBuf *)opaque;
    if (!m4_is_valid_utf8((const uint8_t *)chunk, len))
        b->invalid_utf8_chunks++;
    if (b->len + len + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 65536;
        char *nd;
        while (ncap < b->len + len + 1)
            ncap *= 2;
        nd = (char *)realloc(b->data, ncap);
        if (!nd)
            return -1;
        b->data = nd;
        b->cap = ncap;
    }
    memcpy(b->data + b->len, chunk, len);
    b->len += len;
    b->data[b->len] = '\0';
    b->chunks++;
    return 0;
}

static void m4_heap_progress_cb(uint32_t done, uint32_t total, int finished, void *opaque)
{
    M4HeapBuf *b = (M4HeapBuf *)opaque;
    b->progress_calls++;
    b->last_done = done;
    b->last_total = total;
    if (finished)
        b->saw_finished = 1;
}

static void m4_run_heap_snapshot_suite(int disable_hybrid_gc)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;
    JSMemoryUsage mem_before, mem_after;
    JSValue v, target_obj, by_id, g;
    uint64_t hid = 0;
    int32_t ok = 0;

    if (disable_hybrid_gc) {
        QJSTurboOptions topts;
        QJS_TurboOptionsInit(&topts);
        topts.hybrid_gc = QJS_TURBO_OFF;
        CHECK(JS_SetRuntimeTurboOptions(rt, &topts) == 0);
    }

    v = eval_str(
        ctx,
        "class SensorNode { constructor(tag) { this.tag = tag; } }\n"
        "globalThis.targetObj = new SensorNode('sensor_alpha');\n"
        "targetObj.buf = new ArrayBuffer(4096);\n"
        "targetObj.u8 = new Uint8Array(targetObj.buf);\n"
        "targetObj.rope = 'L'.repeat(160) + 'R'.repeat(160);\n"
        "targetObj.surr = 'hi\\uD800lo\\uDC00end';\n"
        "targetObj.big = (1n << 128n) + 7n;\n"
        "targetObj.sym = Symbol('sensorSym');\n"
        "targetObj.map = new Map([['mk', { mv: 42 }]]);\n"
        "targetObj.set = new Set(['sv']);\n"
        "targetObj.wm = new WeakMap([[targetObj.map, 'weakVal']]);\n"
        "targetObj.re = /sensor_[0-9]+/gi;\n"
        "targetObj.fn = (function(captured){ return function boundCb(){ return captured; }; })('capVal');\n"
        "targetObj.bfn = targetObj.fn.bind(targetObj, 9);\n"
        "targetObj.px = new Proxy({ pv: 1 }, {});\n"
        "globalThis.keepBuf = new ArrayBuffer(12345);\n"
        "globalThis.keepStr = 'surviving_str_' + (987654).toString();\n"
        "globalThis.dropBuf = new ArrayBuffer(2048);\n"
        "globalThis.utf8Bag = {};\n"
        "const p2 = 'caf' + '\\u00e9'.repeat(8) + '_';\n"
        "const p3 = '\\u6771\\u4eac\\u4e0a\\u6d77'.repeat(4) + '_';\n"
        "const p4 = '\\u{1F600}\\u{1F680}'.repeat(4) + '_';\n"
        "for (let i = 0; i < 800; i++) {\n"
        "  utf8Bag[p2 + i] = i;\n"
        "  utf8Bag[p3 + i] = i;\n"
        "  utf8Bag[p4 + i] = i;\n"
        "}\n"
        "globalThis.churn = function(n) {\n"
        "  for (let i = 0; i < n; i++) { let a = { i }; let b = { a }; a.b = b; }\n"
        "};\n"
        "churn(4000);\n",
        "heap_test.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);

    g = JS_GetGlobalObject(ctx);
    target_obj = JS_GetPropertyStr(ctx, g, "targetObj");
    JS_FreeValue(ctx, g);
    CHECK(JS_IsObject(target_obj));
    CHECK(QJS_DebugGetHeapObjectId(rt, target_obj, &hid) == 0 && hid >= 15 && (hid & 1u) == 1u);

    /* Snapshot MUST be strictly read-only on rt->malloc_state (zero QuickJS allocations). */
    JS_ComputeMemoryUsage(rt, &mem_before);
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.report_progress = 1;
    opts.treat_global_objects_as_roots = 1;
    opts.capture_numeric_value = 1;
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, m4_heap_progress_cb, &hbuf) ==
          0);
    JS_ComputeMemoryUsage(rt, &mem_after);
    CHECK(mem_before.malloc_count == mem_after.malloc_count);
    CHECK(mem_before.malloc_size == mem_after.malloc_size);
    CHECK(hbuf.chunks >= 3 && hbuf.len > 131072);
    CHECK(hbuf.invalid_utf8_chunks == 0);
    CHECK(hbuf.progress_calls >= 2 && hbuf.saw_finished == 1 && hbuf.last_done == hbuf.last_total);

    /* Validate strict JSON parsing, V8 invariants, UTF-8 key integrity, and record baseline IDs. */
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<heapsnapshot>");
        char check_js[2048];
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__snap1", parsed) >= 0);
        JS_FreeValue(ctx, g);
        snprintf(
            check_js, sizeof(check_js),
            "(function(){\n"
            "  const s = globalThis.__snap1;\n"
            "  const nc = s.snapshot.node_count, ec = s.snapshot.edge_count;\n"
            "  if (s.nodes.length !== nc * 7 || s.edges.length !== ec * 3) return -1;\n"
            "  if (s.strings[0] !== '') return -2;\n"
            "  const ids = new Set();\n"
            "  let sumEc = 0, keepBufId = 0, dropBufId = 0, keepStrId = 0;\n"
            "  for (let i = 0; i < nc; i++) {\n"
            "    const ntype = s.nodes[i * 7], name = s.strings[s.nodes[i * 7 + 1]];\n"
            "    const nid = s.nodes[i * 7 + 2], sz = s.nodes[i * 7 + 3];\n"
            "    if (nid <= 0 || ids.has(nid)) return -3;\n"
            "    ids.add(nid);\n"
            "    sumEc += s.nodes[i * 7 + 4];\n"
            "    if (name === 'ArrayBufferData' && sz === 12345) keepBufId = nid;\n"
            "    if (name === 'ArrayBufferData' && sz === 2048) dropBufId = nid;\n"
            "    if (ntype === 2 && name === 'surviving_str_987654') keepStrId = nid;\n"
            "  }\n"
            "  if (sumEc !== ec) return -4;\n"
            "  for (let i = 0; i < ec; i++) {\n"
            "    const to = s.edges[i * 3 + 2];\n"
            "    if (to < 0 || (to %% 7) !== 0 || to >= s.nodes.length) return -5;\n"
            "  }\n"
            "  if (!ids.has(%llu)) return -6;\n"
            "  const ss = new Set(s.strings);\n"
            "  if (!ss.has('SensorNode') || !ss.has('ArrayBufferData') || !ss.has('sensor_alpha')) return -7;\n"
            "  for (let i = 0; i < s.strings.length; i++) if (s.strings[i].includes('\\uFFFD')) return -8;\n"
            "  const p2 = 'caf' + '\\u00e9'.repeat(8) + '_';\n"
            "  const p3 = '\\u6771\\u4eac\\u4e0a\\u6d77'.repeat(4) + '_';\n"
            "  const p4 = '\\u{1F600}\\u{1F680}'.repeat(4) + '_';\n"
            "  for (let i = 0; i < 800; i++) {\n"
            "    if (!ss.has(p2 + i) || !ss.has(p3 + i) || !ss.has(p4 + i)) return -9;\n"
            "  }\n"
            "  if (keepBufId <= 0 || dropBufId <= 0 || keepStrId <= 0) return -10;\n"
            "  globalThis.__ids1 = { keepBufId, dropBufId, keepStrId };\n"
            "  globalThis.__snap1 = null;\n"
            "  return 1;\n"
            "})()",
            (unsigned long long)hid);
        v = eval_str(ctx, check_js, "verify_snap1.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    /* P1-05: Free a plain JSObject and reuse its exact arena address with a new same-class
     * JSObject BEFORE taking any snapshot; old heap ID MUST fail, querying ID MUST NOT extend
     * object lifetime, and new object at reused address gets a fresh ID. */
    {
        JSMemoryUsage obj_mem0, obj_mem1;
        JSValue orig;
        void *orig_ptr;
        uint64_t orig_id = 0, reused_id = 0;
        JSValue pool[256];
        int k, reused_idx = -1;

        JS_ComputeMemoryUsage(rt, &obj_mem0);
        orig = JS_NewObject(ctx);
        orig_ptr = JS_VALUE_GET_PTR(orig);
        CHECK(QJS_DebugGetHeapObjectId(rt, orig, &orig_id) == 0 && orig_id >= 15);
        JS_FreeValue(ctx, orig);
        JS_ComputeMemoryUsage(rt, &obj_mem1);
        CHECK(obj_mem1.obj_count == obj_mem0.obj_count);
        by_id = JS_UNDEFINED;
        CHECK(QJS_DebugGetHeapObjectById(rt, ctx, orig_id, &by_id) < 0);

        for (k = 0; k < 256; k++) {
            pool[k] = JS_NewObject(ctx);
            if (JS_VALUE_GET_PTR(pool[k]) == orig_ptr && reused_idx < 0)
                reused_idx = k;
        }
        /* Under ASan, QuickJS disables small-block arena reuse in favor of ASan quarantine.
         * All non-ASan builds (Hybrid GC + Standard GC) deterministically reuse orig_ptr. */
#if defined(__SANITIZE_ADDRESS__)
        (void)0;
#elif defined(__has_feature)
#if !__has_feature(address_sanitizer)
        CHECK(reused_idx >= 0);
#endif
#else
        CHECK(reused_idx >= 0);
#endif
        by_id = JS_UNDEFINED;
        CHECK(QJS_DebugGetHeapObjectById(rt, ctx, orig_id, &by_id) < 0);
        if (reused_idx >= 0) {
            CHECK(QJS_DebugGetHeapObjectId(rt, pool[reused_idx], &reused_id) == 0);
            CHECK(reused_id >= 15 && reused_id != orig_id);
            CHECK(QJS_DebugGetHeapObjectById(rt, ctx, reused_id, &by_id) == 0);
            CHECK(JS_VALUE_GET_PTR(by_id) == orig_ptr);
            JS_FreeValue(ctx, by_id);
        } else {
            CHECK(QJS_DebugGetHeapObjectId(rt, pool[0], &reused_id) == 0);
            CHECK(reused_id >= 15 && reused_id != orig_id);
        }
        for (k = 0; k < 256; k++)
            JS_FreeValue(ctx, pool[k]);
        by_id = JS_UNDEFINED;
        CHECK(QJS_DebugGetHeapObjectById(rt, ctx, reused_id, &by_id) < 0);
    }

    /* QJS_DebugGetHeapObjectById resolves exact live JSObject*, and returns -1 after GC. */
    by_id = JS_UNDEFINED;
    CHECK(QJS_DebugGetHeapObjectById(rt, ctx, hid, &by_id) == 0);
    CHECK(JS_IsObject(by_id) && JS_VALUE_GET_PTR(by_id) == JS_VALUE_GET_PTR(target_obj));
    JS_FreeValue(ctx, by_id);
    JS_FreeValue(ctx, target_obj);

    /* Hybrid GC / Standard GC post-snapshot survival: drop targetObj & dropBuf, allocate newBuf,
     * verify dead IDs disappear and surviving ArrayBufferData & JSString keep identical IDs! */
    v = eval_str(ctx,
                 "globalThis.targetObj = null; globalThis.dropBuf = null;\n"
                 "globalThis.newBuf = new ArrayBuffer(6144); churn(5000);",
                 "post_snap.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);

    by_id = JS_UNDEFINED;
    CHECK(QJS_DebugGetHeapObjectById(rt, ctx, hid, &by_id) < 0);

    memset(&hbuf, 0, sizeof(hbuf));
    opts.report_progress = 0;
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    CHECK(hbuf.len > 100 && hbuf.invalid_utf8_chunks == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<heapsnapshot2>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__snap2", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(ctx,
                     "(function(){\n"
                     "  const s = globalThis.__snap2, nc = s.snapshot.node_count;\n"
                     "  const ids = new Set();\n"
                     "  let keepBufId = 0, newBufId = 0, keepStrId = 0;\n"
                     "  for (let i = 0; i < nc; i++) {\n"
                     "    const ntype = s.nodes[i * 7], name = s.strings[s.nodes[i * 7 + 1]];\n"
                     "    const nid = s.nodes[i * 7 + 2], sz = s.nodes[i * 7 + 3];\n"
                     "    ids.add(nid);\n"
                     "    if (name === 'ArrayBufferData' && sz === 12345) keepBufId = nid;\n"
                     "    if (name === 'ArrayBufferData' && sz === 6144) newBufId = nid;\n"
                     "    if (ntype === 2 && name === 'surviving_str_987654') keepStrId = nid;\n"
                     "  }\n"
                     "  if (keepBufId !== globalThis.__ids1.keepBufId) return -1;\n"
                     "  if (keepStrId !== globalThis.__ids1.keepStrId) return -2;\n"
                     "  if (ids.has(globalThis.__ids1.dropBufId)) return -3;\n"
                     "  if (newBufId <= 0 || newBufId === globalThis.__ids1.dropBufId) return -4;\n"
                     "  globalThis.__snap2 = null;\n"
                     "  return 1;\n"
                     "})()",
                     "verify_snap2.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    /* One more churn + GC pass to prove hybrid_gc_boundary stayed intact after multiple snapshots. */
    v = eval_str(ctx, "churn(4000);", "post_snap2.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

typedef struct M4SabHeader {
    int ref_count;
    uint64_t data[1];
} M4SabHeader;

typedef struct M4SabStats {
    int allocs;
    int frees;
    int dups;
} M4SabStats;

static void *m4_sab_alloc(void *opaque, size_t size)
{
    M4SabStats *st = (M4SabStats *)opaque;
    M4SabHeader *hdr = (M4SabHeader *)calloc(1, offsetof(M4SabHeader, data) + size);
    if (!hdr)
        return NULL;
    hdr->ref_count = 1;
    st->allocs++;
    return hdr->data;
}

static void m4_sab_free(void *opaque, void *ptr)
{
    M4SabStats *st = (M4SabStats *)opaque;
    M4SabHeader *hdr;
    if (!ptr)
        return;
    hdr = (M4SabHeader *)((uint8_t *)ptr - offsetof(M4SabHeader, data));
    CHECK(hdr->ref_count > 0);
    if (--hdr->ref_count == 0) {
        st->frees++;
        free(hdr);
    }
}

static void m4_sab_dup(void *opaque, void *ptr)
{
    M4SabStats *st = (M4SabStats *)opaque;
    M4SabHeader *hdr = (M4SabHeader *)((uint8_t *)ptr - offsetof(M4SabHeader, data));
    hdr->ref_count++;
    st->dups++;
}

static void m4_run_sab_and_high_class_id_suite(int disable_hybrid_gc)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    M4SabStats sstats;
    JSSharedArrayBufferFunctions sfuncs;
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;
    JSValue g, v;
    int32_t ok = 0;

    if (disable_hybrid_gc) {
        QJSTurboOptions topts;
        QJS_TurboOptionsInit(&topts);
        topts.hybrid_gc = QJS_TURBO_OFF;
        CHECK(JS_SetRuntimeTurboOptions(rt, &topts) == 0);
    }

    /* P2-03: All legal 16-bit host class IDs (including bit-15 >= 0x8000 and 0xffff)
     * MUST round-trip cleanly through QJS_DebugGetHeapObjectId / QJS_DebugGetHeapObjectById. */
    {
        static const JSClassID targets[] = {0x7fffu, 0x8000u, 0x8001u, 0xffffu};
        JSClassDef def;
        size_t ti;
        memset(&def, 0, sizeof(def));
        def.class_name = "AuditHighClass";
        for (ti = 0; ti < sizeof(targets) / sizeof(targets[0]); ti++) {
            JSClassID cid = 0;
            JSValue live, resolved = JS_UNDEFINED;
            uint64_t hid = 0;
            do {
                cid = 0;
                JS_NewClassID(rt, &cid);
            } while (cid < targets[ti]);
            CHECK(cid == targets[ti]);
            CHECK(JS_NewClass(rt, cid, &def) == 0);
            live = JS_NewObjectClass(ctx, cid);
            CHECK(!JS_IsException(live) && JS_GetClassID(live) == cid);
            CHECK(QJS_DebugGetHeapObjectId(rt, live, &hid) == 0 && hid >= 15 && (hid & 1u) == 1u);
            CHECK(QJS_DebugGetHeapObjectById(rt, ctx, hid, &resolved) == 0);
            CHECK(JS_IsObject(resolved) && JS_VALUE_GET_PTR(resolved) == JS_VALUE_GET_PTR(live));
            JS_FreeValue(ctx, resolved);
            JS_FreeValue(ctx, live);
            resolved = JS_UNDEFINED;
            CHECK(QJS_DebugGetHeapObjectById(rt, ctx, hid, &resolved) < 0);
        }
    }

    /* P1-02a: SharedArrayBuffer backing store ID MUST remain stable while any sibling
     * SharedArrayBuffer wrapper in this runtime survives, and invalidate once the last
     * wrapper is finalized. */
    memset(&sstats, 0, sizeof(sstats));
    memset(&sfuncs, 0, sizeof(sfuncs));
    sfuncs.sab_alloc = m4_sab_alloc;
    sfuncs.sab_free = m4_sab_free;
    sfuncs.sab_dup = m4_sab_dup;
    sfuncs.sab_opaque = &sstats;
    JS_SetSharedArrayBufferFunctions(rt, &sfuncs);

    v = eval_str(ctx,
                 "globalThis.sabPrimary = new SharedArrayBuffer(23457);\n"
                 "new Uint8Array(sabPrimary)[0] = 73;\n"
                 "new Uint8Array(sabPrimary)[1] = 91;\n",
                 "sab_setup.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(sstats.allocs == 1 && sstats.frees == 0);

    {
        size_t sab_len = 0;
        uint8_t *sab_data;
        JSValue sab1, sab2;
        g = JS_GetGlobalObject(ctx);
        sab1 = JS_GetPropertyStr(ctx, g, "sabPrimary");
        sab_data = JS_GetArrayBuffer(ctx, &sab_len, sab1);
        CHECK(sab_data != NULL && sab_len == 23457);
        sab2 = JS_NewArrayBuffer(ctx, sab_data, sab_len, 0, NULL, NULL, true);
        CHECK(!JS_IsException(sab2));
        CHECK(JS_SetPropertyStr(ctx, g, "sabSibling", sab2) >= 0);
        JS_FreeValue(ctx, sab1);
        JS_FreeValue(ctx, g);
        CHECK(sstats.dups == 1 && sstats.frees == 0);
    }

    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);

    /* Snapshots 1 & 2 with both wrappers alive -> identical backing store ID. */
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<sab_s1>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__sabS1", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(
            ctx,
            "(function(){\n"
            "  const s = globalThis.__sabS1, ids = [];\n"
            "  for (let i = 0; i < s.snapshot.node_count; i++) {\n"
            "    if (s.strings[s.nodes[i*7+1]] === 'ArrayBufferData' && s.nodes[i*7+3] === 23457)\n"
            "      ids.push(s.nodes[i*7+2]);\n"
            "  }\n"
            "  globalThis.__sabS1 = null;\n"
            "  if (ids.length !== 1) return -1;\n"
            "  globalThis.__sabId1 = ids[0];\n"
            "  return 1;\n"
            "})()",
            "sab_v1.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    /* Release ONLY sabSibling + GC -> sab_free decrements ref_count 2->1 (frees==0),
     * sabPrimary stays intact, and Snapshot 2 keeps the EXACT same backing-store ID! */
    v = eval_str(ctx, "globalThis.sabSibling = null;", "sab_drop_one.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);
    CHECK(sstats.frees == 0);

    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<sab_s2>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__sabS2", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(
            ctx,
            "(function(){\n"
            "  const u = new Uint8Array(sabPrimary);\n"
            "  if (sabPrimary.byteLength !== 23457 || u[0] !== 73 || u[1] !== 91) return -1;\n"
            "  const s = globalThis.__sabS2, ids = [];\n"
            "  for (let i = 0; i < s.snapshot.node_count; i++) {\n"
            "    if (s.strings[s.nodes[i*7+1]] === 'ArrayBufferData' && s.nodes[i*7+3] === 23457)\n"
            "      ids.push(s.nodes[i*7+2]);\n"
            "  }\n"
            "  globalThis.__sabS2 = null;\n"
            "  if (ids.length !== 1 || ids[0] !== globalThis.__sabId1) return -2;\n"
            "  return 1;\n"
            "})()",
            "sab_v2.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    /* Release the LAST wrapper + GC -> backing store is freed (frees==1), allocate replacement
     * SharedArrayBuffer(32123), and verify old ID disappears while new buffer gets a fresh ID! */
    v = eval_str(ctx, "globalThis.sabPrimary = null;", "sab_drop_last.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);
    CHECK(sstats.frees == 1);

    v = eval_str(ctx, "globalThis.sabReplacement = new SharedArrayBuffer(32123);", "sab_rep.js",
                 JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(sstats.allocs == 2 && sstats.frees == 1);

    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<sab_s3>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__sabS3", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(
            ctx,
            "(function(){\n"
            "  const s = globalThis.__sabS3, allIds = new Set(), repIds = [], oldSz = [];\n"
            "  for (let i = 0; i < s.snapshot.node_count; i++) {\n"
            "    const name = s.strings[s.nodes[i*7+1]], nid = s.nodes[i*7+2], sz = s.nodes[i*7+3];\n"
            "    allIds.add(nid);\n"
            "    if (name === 'ArrayBufferData' && sz === 23457) oldSz.push(nid);\n"
            "    if (name === 'ArrayBufferData' && sz === 32123) repIds.push(nid);\n"
            "  }\n"
            "  globalThis.__sabS3 = null;\n"
            "  if (allIds.has(globalThis.__sabId1) || oldSz.length !== 0) return -1;\n"
            "  if (repIds.length !== 1 || repIds[0] === globalThis.__sabId1) return -2;\n"
            "  return 1;\n"
            "})()",
            "sab_v3.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(sstats.frees == sstats.allocs);
}

static uint64_t m4_find_single_abuf_data_id(JSRuntime *rt, JSContext *ctx, int64_t expected_size,
                                            int *out_count)
{
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;
    JSValue parsed, g, v;
    int64_t id = 0;
    int count = 0;

    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<alias_snap>");
    free(hbuf.data);
    CHECK(!JS_IsException(parsed));

    g = JS_GetGlobalObject(ctx);
    CHECK(JS_SetPropertyStr(ctx, g, "__aliasSnap", parsed) >= 0);
    CHECK(JS_SetPropertyStr(ctx, g, "__aliasTargetSz", JS_NewInt64(ctx, expected_size)) >= 0);
    JS_FreeValue(ctx, g);

    v = eval_str(
        ctx,
        "(function(){\n"
        "  const s = globalThis.__aliasSnap, target = globalThis.__aliasTargetSz, ids = [];\n"
        "  for (let i = 0; i < s.snapshot.node_count; i++) {\n"
        "    if (s.strings[s.nodes[i*7+1]] === 'ArrayBufferData' && s.nodes[i*7+3] === target)\n"
        "      ids.push(s.nodes[i*7+2]);\n"
        "  }\n"
        "  globalThis.__aliasSnap = null;\n"
        "  globalThis.__aliasIds = ids;\n"
        "  return ids.length;\n"
        "})()",
        "alias_snap_scan.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &count, v) == 0);
    JS_FreeValue(ctx, v);
    if (out_count)
        *out_count = count;
    if (count == 1) {
        v = eval_str(ctx, "globalThis.__aliasIds[0]", "alias_snap_id.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt64(ctx, &id, v) == 0 && id > 0);
        JS_FreeValue(ctx, v);
    }
    return (uint64_t)id;
}

static void m4_run_aliased_array_buffer_snapshot_suite(int disable_hybrid_gc)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue g, orig, alias1, alias2, ctrl;
    size_t sz = 0;
    uint8_t *orig_ptr, *p;
    int count = 0;
    uint64_t id1, id2, id3, id4, id5, id_ctrl;

    if (disable_hybrid_gc) {
        QJSTurboOptions topts;
        QJS_TurboOptionsInit(&topts);
        topts.hybrid_gc = QJS_TURBO_OFF;
        CHECK(JS_SetRuntimeTurboOptions(rt, &topts) == 0);
    }

    /* 1. Create a 262,147-byte engine-owned ArrayBuffer and an alias. */
    orig = eval_str(ctx,
                    "(function(){ const b = new ArrayBuffer(262147); new Uint8Array(b)[0] = 0x5A;"
                    " return b; })()",
                    "alias_orig.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(orig));
    orig_ptr = JS_GetArrayBuffer(ctx, &sz, orig);
    CHECK(orig_ptr != NULL && sz == 262147 && orig_ptr[0] == 0x5A);

    alias1 = QJS_NewArrayBufferAlias(ctx, orig);
    CHECK(!JS_IsException(alias1));
    g = JS_GetGlobalObject(ctx);
    CHECK(JS_SetPropertyStr(ctx, g, "alOrig", JS_DupValue(ctx, orig)) >= 0);
    CHECK(JS_SetPropertyStr(ctx, g, "alKeep", JS_DupValue(ctx, alias1)) >= 0);
    JS_FreeValue(ctx, g);

    /* 2. Two consecutive snapshots with both wrappers alive -> stable single ID. */
    id1 = m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 1 && id1 != 0);
    id2 = m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 1 && id2 == id1);

    /* 3. Explicit detach of original wrapper while alias1 survives -> ID stays identical. */
    JS_DetachArrayBuffer(ctx, orig);
    p = JS_GetArrayBuffer(ctx, &sz, alias1);
    CHECK(p == orig_ptr && sz == 262147 && p[0] == 0x5A);
    id3 = m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 1 && id3 == id1);

    /* 4. Create a third wrapper from surviving alias1 -> ID stays identical. */
    alias2 = QJS_NewArrayBufferAlias(ctx, alias1);
    CHECK(!JS_IsException(alias2));
    id4 = m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 1 && id4 == id1);

    /* 5. Finalize alias2 via GC while alias1 survives -> ID stays identical. */
    JS_FreeValue(ctx, alias2);
    JS_RunGC(rt);
    p = JS_GetArrayBuffer(ctx, &sz, alias1);
    CHECK(p == orig_ptr && sz == 262147 && p[0] == 0x5A);
    id5 = m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 1 && id5 == id1);

    /* 6. Release the last surviving wrapper + GC -> node disappears cleanly. */
    g = JS_GetGlobalObject(ctx);
    CHECK(JS_SetPropertyStr(ctx, g, "alOrig", JS_NULL) >= 0);
    CHECK(JS_SetPropertyStr(ctx, g, "alKeep", JS_NULL) >= 0);
    JS_FreeValue(ctx, g);
    JS_FreeValue(ctx, orig);
    JS_FreeValue(ctx, alias1);
    JS_RunGC(rt);
    (void)m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 0);

    /* 7. Control: independent non-aliased ArrayBuffer gets a fresh ID and disappears on detach. */
    ctrl = eval_str(ctx, "new ArrayBuffer(262147)", "alias_ctrl.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(ctrl));
    id_ctrl = m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 1 && id_ctrl != 0 && id_ctrl != id1);
    JS_DetachArrayBuffer(ctx, ctrl);
    (void)m4_find_single_abuf_data_id(rt, ctx, 262147, &count);
    CHECK(count == 0);
    JS_FreeValue(ctx, ctrl);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_m4_shared_source_heap_snapshot(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;
    JSValue g, v;
    int32_t ok = 0;

    CHECK(rt && ctx);
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);

    /* Helper that inspects all "system / SharedSource" nodes and their incoming edges. */
    v = eval_str(
        ctx,
        "globalThis.__inspectSS = function(snap) {\n"
        "  const nf = snap.snapshot.meta.node_fields.length;\n"
        "  const ef = snap.snapshot.meta.edge_fields.length;\n"
        "  const ntypes = snap.snapshot.meta.node_types[0];\n"
        "  const etypes = snap.snapshot.meta.edge_types[0];\n"
        "  const nodes = snap.nodes, edges = snap.edges, strs = snap.strings;\n"
        "  const nc = snap.snapshot.node_count;\n"
        "  const ss = new Map();\n"
        "  const codeSizes = {};\n"
        "  for (let i = 0; i < nc; i++) {\n"
        "    const off = i * nf;\n"
        "    const tp = ntypes[nodes[off]];\n"
        "    const nm = strs[nodes[off + 1]];\n"
        "    const id = nodes[off + 2];\n"
        "    const sz = nodes[off + 3];\n"
        "    if (nm === 'system / SharedSource')\n"
        "      ss.set(off, { id, type: tp, size: sz, inc: [] });\n"
        "    if (tp === 'code' && (nm === 'outerSS' || nm === 'childSS1' || nm === 'childSS2' || nm === 'bigSS'))\n"
        "      codeSizes[nm] = sz;\n"
        "  }\n"
        "  let ep = 0;\n"
        "  for (let i = 0; i < nc; i++) {\n"
        "    const off = i * nf;\n"
        "    const fromName = strs[nodes[off + 1]];\n"
        "    const ec = nodes[off + 4];\n"
        "    for (let j = 0; j < ec; j++) {\n"
        "      const et = etypes[edges[ep]];\n"
        "      const en = et === 'element' ? String(edges[ep + 1]) : strs[edges[ep + 1]];\n"
        "      const toOff = edges[ep + 2];\n"
        "      if (ss.has(toOff)) ss.get(toOff).inc.push(fromName + ':' + et + ':' + en);\n"
        "      ep += ef;\n"
        "    }\n"
        "  }\n"
        "  const arr = Array.from(ss.values());\n"
        "  for (const x of arr) x.inc.sort();\n"
        "  return { ss: arr, codeSizes };\n"
        "};\n",
        "ss_inspect.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);

    /* State 1: 16 KiB outerSS with two >64B children sharing a single QJSSharedSource. */
    {
        char *pad = (char *)malloc(16385u);
        char *src = (char *)malloc(18000u);
        CHECK(pad && src);
        memset(pad, 'x', 16384u);
        pad[16384] = '\0';
        snprintf(
            src, 18000u,
            "globalThis.outerSS = function outerSS(){/*%s*/ "
            "function childSS1(a,b){/*child_ss1_padding_over_64_bytes_for_shared_source_test*/return a+b+1;} "
            "function childSS2(a,b){/*child_ss2_padding_over_64_bytes_for_shared_source_test*/return a+b+2;} "
            "return childSS1;};",
            pad);
        v = eval_str(ctx, src, "ss_s1.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        free(src);
        free(pad);
    }

    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<ss_snap1>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__snap", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(
            ctx,
            "(function(){\n"
            "  const r = __inspectSS(__snap); __snap = null;\n"
            "  if (r.ss.length !== 1) return -1;\n"
            "  const node = r.ss[0];\n"
            "  if (node.type !== 'hidden' || node.size < 16384) return -2;\n"
            "  if (node.inc.join(',') !== 'childSS1:internal:shared_source,childSS2:internal:shared_source,outerSS:internal:shared_source') return -3;\n"
            "  if (r.codeSizes.outerSS >= 16384 || r.codeSizes.childSS1 >= 1024) return -4;\n"
            "  globalThis.__ssId1 = node.id;\n"
            "  globalThis.__child1PreSz = r.codeSizes.childSS1;\n"
            "  return 1;\n"
            "})()",
            "ss_chk1.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    /* State 2: Drop outerSS keeping only childSS1, BEFORE JS_RunGC -> same SharedSource ID. */
    v = eval_str(ctx, "globalThis.leafSS = globalThis.outerSS(); globalThis.outerSS = null;",
                 "ss_drop.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);

    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<ss_snap2>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__snap", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(
            ctx,
            "(function(){\n"
            "  const r = __inspectSS(__snap); __snap = null;\n"
            "  if (r.ss.length !== 1 || r.ss[0].id !== __ssId1) return -1;\n"
            "  if (r.ss[0].inc.join(',') !== 'childSS1:internal:shared_source') return -2;\n"
            "  return 1;\n"
            "})()",
            "ss_chk2.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    /* State 3: After JS_RunGC -> bloated 16 KiB block is shrunk & freed; childSS1 owns its source. */
    JS_RunGC(rt);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<ss_snap3>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__snap", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(ctx,
                     "(function(){\n"
                     "  if (leafSS(10, 20) !== 31) return -10;\n"
                     "  const r = __inspectSS(__snap); __snap = null;\n"
                     "  if (r.ss.length !== 0) return -1;\n"
                     "  if (r.codeSizes.childSS1 <= __child1PreSz) return -2;\n"
                     "  return 1;\n"
                     "})()",
                     "ss_chk3.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    v = eval_str(ctx, "globalThis.leafSS = null;", "ss_clr1.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);

    /* State 4: Non-bloated >50% slice stays shared across GC with a fresh SharedSource node ID. */
    {
        char *ps = (char *)malloc(1025u);
        char *pc = (char *)malloc(12289u);
        char *src = (char *)malloc(14000u);
        CHECK(ps && pc && src);
        memset(ps, 'y', 1024u);
        ps[1024] = '\0';
        memset(pc, 'z', 12288u);
        pc[12288] = '\0';
        snprintf(
            src, 14000u,
            "globalThis.bigLeafSS = (function outer2(){/*%s*/return function bigSS(){/*%s*/return 99;};})();",
            ps, pc);
        v = eval_str(ctx, src, "ss_s4.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        free(src);
        free(pc);
        free(ps);
    }
    JS_RunGC(rt);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<ss_snap4>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__snap", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(
            ctx,
            "(function(){\n"
            "  const r = __inspectSS(__snap); __snap = null;\n"
            "  if (r.ss.length !== 1 || r.ss[0].id === __ssId1) return -1;\n"
            "  if (r.ss[0].size < 13000 || r.ss[0].inc.join(',') !== 'bigSS:internal:shared_source') return -2;\n"
            "  return 1;\n"
            "})()",
            "ss_chk4.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    /* State 5: Drop bigLeafSS + GC -> SharedSource node completely reclaimed. */
    v = eval_str(ctx, "globalThis.bigLeafSS = null;", "ss_clr2.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    {
        JSValue parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<ss_snap5>");
        CHECK(!JS_IsException(parsed));
        g = JS_GetGlobalObject(ctx);
        CHECK(JS_SetPropertyStr(ctx, g, "__snap", parsed) >= 0);
        JS_FreeValue(ctx, g);
        v = eval_str(
            ctx,
            "(function(){ const r = __inspectSS(__snap); __snap = null; return r.ss.length === 0 ? 1 : -1; })()",
            "ss_chk5.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &ok, v) == 0 && ok == 1);
        JS_FreeValue(ctx, v);
    }
    free(hbuf.data);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_m4_profiler_and_heap_snapshot(void)
{
    /* A. Native-speed CPU sampling: FRAME_STATE(rt) NOT forced to 2 when debug_interp_enabled=0. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSTurboInfo ti0 = {0}, ti1 = {0}, ti2 = {0};
        QJSDebugCallbacks cbs;
        M4SampleState st;
        QJSDebugSignal *sig;
        M4SamplerArg sarg;
        JSValue v;

        CHECK(QJS_GetTurboInfo(rt, &ti0) == 0);

        memset(&cbs, 0, sizeof(cbs));
        memset(&st, 0, sizeof(st));
        cbs.struct_size = sizeof(cbs);
        cbs.on_sample = m4_on_sample;
        CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);
        CHECK(QJS_DebugGetDebugInterpEnabled(rt) == 1);

        /* Disable debug interpreter so native VM runs at full speed while sampling! */
        QJS_DebugSetDebugInterpEnabled(rt, 0);
        CHECK(QJS_DebugGetDebugInterpEnabled(rt) == 0);
        CHECK(QJS_GetTurboInfo(rt, &ti1) == 0);
        CHECK(ti1.native_vm_active == ti0.native_vm_active);

#if !defined(__wasi__) && !defined(__EMSCRIPTEN__)
        sig = QJS_DebugAcquireSignal(rt);
        CHECK(sig != NULL);
        memset(&sarg, 0, sizeof(sarg));
        sarg.sig = sig;

#if defined(_WIN32)
        HANDLE th = CreateThread(NULL, 0, m4_sampler_thread_fn, &sarg, 0, NULL);
        CHECK(th != NULL);
#else
        pthread_t th;
        CHECK(pthread_create(&th, NULL, m4_sampler_thread_fn, &sarg) == 0);
#endif
        v = eval_str(ctx,
                     "function innerWork(n) {\n"
                     "  let s = 0;\n"
                     "  for (let i = 0; i < n; i++) s = (s + ((i * 13) ^ (s >>> 2))) | 0;\n"
                     "  return s;\n"
                     "}\n"
                     "function outerWork() {\n"
                     "  const t0 = Date.now();\n"
                     "  let acc = 0;\n"
                     "  while (Date.now() - t0 < 120) { acc = (acc + innerWork(12000)) | 0; }\n"
                     "  return acc;\n"
                     "}\n"
                     "outerWork();\n",
                     "native_prof.js", JS_EVAL_TYPE_GLOBAL);
        m4_sampler_request_stop(&sarg);
#if defined(_WIN32)
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
#else
        pthread_join(th, NULL);
#endif
        CHECK(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        QJS_DebugReleaseSignal(sig);

        CHECK(st.sample_count > 0);
        CHECK(st.saw_inner > 0 || st.saw_outer > 0);
        CHECK(st.saw_url > 0);
        CHECK(st.max_depth >= 2);

        /* P1-01: Two-branch loop line attribution under native VM (debug_interp=0).
         * Samples MUST land strictly inside the executed branch, NEVER on line 1 (declaration)
         * or the inactive branch! */
        {
            const char *branch_src = "function selectedBranch(left) {\n"              /* line 1 */
                                     "  let idx = 0;\n"                               /* line 2 */
                                     "  let val = 123;\n"                             /* line 3 */
                                     "  if (left) {\n"                                /* line 4 */
                                     "    while (idx < 600000) {\n"                   /* line 5 */
                                     "      val = ((val + idx) ^ (val >>> 3)) | 0;\n" /* line 6 */
                                     "      idx++;\n"                                 /* line 7 */
                                     "    }\n"                                        /* line 8 */
                                     "  } else {\n"                                   /* line 9 */
                                     "    while (idx < 600000) {\n"                   /* line 10 */
                                     "      val = ((val - idx) ^ (val >>> 5)) | 0;\n" /* line 11 */
                                     "      idx++;\n"                                 /* line 12 */
                                     "    }\n"                                        /* line 13 */
                                     "  }\n"                                          /* line 14 */
                                     "  return val;\n"                                /* line 15 */
                                     "}\n"                                            /* line 16 */
                                     "function driveBranch(left) {\n"
                                     "  const end = Date.now() + 140;\n"
                                     "  let acc = 0;\n"
                                     "  while (Date.now() < end) acc ^= selectedBranch(left);\n"
                                     "  return acc;\n"
                                     "}\n";
            int pass;
            v = eval_str(ctx, branch_src, "branch_prof.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v));
            JS_FreeValue(ctx, v);

            for (pass = 0; pass < 2; pass++) {
                sig = QJS_DebugAcquireSignal(rt);
                CHECK(sig != NULL);
                memset(&st, 0, sizeof(st));
                memset(&sarg, 0, sizeof(sarg));
                sarg.sig = sig;
#if defined(_WIN32)
                HANDLE th2 = CreateThread(NULL, 0, m4_sampler_thread_fn, &sarg, 0, NULL);
                CHECK(th2 != NULL);
#else
                pthread_t th2;
                CHECK(pthread_create(&th2, NULL, m4_sampler_thread_fn, &sarg) == 0);
#endif
                v = eval_str(ctx, pass == 0 ? "driveBranch(false);" : "driveBranch(true);",
                             "branch_call.js", JS_EVAL_TYPE_GLOBAL);
                m4_sampler_request_stop(&sarg);
#if defined(_WIN32)
                WaitForSingleObject(th2, INFINITE);
                CloseHandle(th2);
#else
                pthread_join(th2, NULL);
#endif
                CHECK(!JS_IsException(v));
                JS_FreeValue(ctx, v);
                QJS_DebugReleaseSignal(sig);

                CHECK(st.saw_branch_decl == 0);
                CHECK(st.saw_branch_other == 0);
                if (pass == 0) {
                    CHECK(st.saw_branch_right > 0 && st.saw_branch_left == 0);
                } else {
                    CHECK(st.saw_branch_left > 0 && st.saw_branch_right == 0);
                }
            }
        }
#else
        (void)sig;
        (void)sarg;
        (void)v;
#endif

        /* Verify toggling debug_interp back to 1 deoptimizes, and 0 restores native_vm_active. */
        QJS_DebugSetDebugInterpEnabled(rt, 1);
        CHECK(QJS_GetTurboInfo(rt, &ti2) == 0 && ti2.native_vm_active == 0);
        QJS_DebugSetDebugInterpEnabled(rt, 0);
        CHECK(QJS_GetTurboInfo(rt, &ti2) == 0 && ti2.native_vm_active == ti0.native_vm_active);

        /* Also verify JS_SetRuntimeTurboOptions(frame_backend=OFF) takes effect when debug_interp=0. */
        {
            QJSTurboOptions topts;
            QJS_TurboOptionsInit(&topts);
            topts.frame_backend = QJS_TURBO_OFF;
            CHECK(JS_SetRuntimeTurboOptions(rt, &topts) == 0);
            CHECK(QJS_GetTurboInfo(rt, &ti2) == 0 && ti2.native_vm_active == 0);
        }

        QJS_DebugDetach(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* B. Heap snapshot, SAB lifetime, aliased ArrayBuffer IDs & 16-bit class IDs under both GC modes. */
    m4_run_heap_snapshot_suite(0);
    m4_run_heap_snapshot_suite(1);
    m4_run_sab_and_high_class_id_suite(0);
    m4_run_sab_and_high_class_id_suite(1);
    m4_run_aliased_array_buffer_snapshot_suite(0);
    m4_run_aliased_array_buffer_snapshot_suite(1);
}

/* ============================================================================
 * Optional pause latency benchmark (--bench-latency)
 * ============================================================================ */

typedef struct LatArg {
    QJSDebugSignal *sig;
    double send_ms;
    unsigned delay_ms;
} LatArg;

#if defined(_WIN32)
static DWORD WINAPI lat_thread_fn(LPVOID arg)
{
    LatArg *a = (LatArg *)arg;
    sleep_ms(a->delay_ms);
    a->send_ms = now_ms();
    QJS_DebugSignalPause(a->sig);
    return 0;
}
#else
static void *lat_thread_fn(void *arg)
{
    LatArg *a = (LatArg *)arg;
    sleep_ms(a->delay_ms);
    a->send_ms = now_ms();
    QJS_DebugSignalPause(a->sig);
    return NULL;
}
#endif

typedef struct LatState {
    double hit_ms;
    int hit;
} LatState;

static QJSDebugResumeAction lat_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                         void *opaque)
{
    LatState *st = (LatState *)opaque;
    JSValue g = JS_GetGlobalObject(ctx);
    (void)info;
    st->hit_ms = now_ms();
    st->hit = 1;
    JS_SetPropertyStr(ctx, g, "running", JS_FALSE);
    JS_FreeValue(ctx, g);
    return QJS_DEBUG_RESUME_CONTINUE;
}

static int cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static void bench_pause_latency(void)
{
    enum { N = 15 };
    double samples[N];
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugCallbacks cbs;
    LatState st;
    int i;

    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = lat_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);

    for (i = 0; i < N; i++) {
        QJSDebugSignal *sig = QJS_DebugAcquireSignal(rt);
        LatArg arg = {sig, 0.0, 5};
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue v;
        st.hit = 0;
        st.hit_ms = 0.0;
        /* Set running=true BEFORE spawning the pause thread so an early pause cannot be
         * overwritten by eval_str's prologue into an infinite loop under slow TSan runs. */
        JS_SetPropertyStr(ctx, g, "running", JS_TRUE);
        JS_FreeValue(ctx, g);
#if defined(_WIN32)
        HANDLE th = CreateThread(NULL, 0, lat_thread_fn, &arg, 0, NULL);
        CHECK(th != NULL);
#else
        pthread_t th;
        CHECK(pthread_create(&th, NULL, lat_thread_fn, &arg) == 0);
#endif
        v = eval_str(ctx, "var i = 0; while (globalThis.running) { i++; } i;", "lat.js",
                     JS_EVAL_TYPE_GLOBAL);
#if defined(_WIN32)
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
#else
        pthread_join(th, NULL);
#endif
        CHECK(!JS_IsException(v) && st.hit == 1);
        JS_FreeValue(ctx, v);
        QJS_DebugReleaseSignal(sig);
        samples[i] = st.hit_ms - arg.send_ms;
        if (samples[i] < 0.0)
            samples[i] = 0.0;
    }
    qsort(samples, N, sizeof(double), cmp_double);
    printf("DEBUGGER_PAUSE_LATENCY_MS n=%d p50=%.3f p99=%.3f max=%.3f\n", N, samples[N / 2],
           samples[N - 1], samples[N - 1]);

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_retained_script_context_lifetime(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *main_ctx = JS_NewContext(rt);
    JSContext *other = JS_NewContext(rt);
    QJSDebugScriptRegistry *first = QJS_DebugRetainScripts(rt);
    QJSDebugScriptRegistry *second = QJS_DebugRetainScripts(rt);
    QJSDebugScriptInfo info;
    JSValue v;

    CHECK(first && second && !QJS_DebugIsAttached(rt));
    v = eval_str(main_ctx, "40 + 2", "keep.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(main_ctx, v);
    v = eval_str(other, "3 + 4", "gone.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(other, v);
    CHECK(QJS_DebugAttach(rt, main_ctx, NULL, NULL) == 0);
    CHECK(QJS_DebugGetScriptCount(rt) == 2);
    QJS_DebugDetach(rt);
    QJS_DebugReleaseScripts(first);
    JS_FreeContext(other);
    JS_RunGC(rt);
    CHECK(QJS_DebugAttach(rt, main_ctx, NULL, NULL) == 0);
    CHECK(QJS_DebugGetScriptCount(rt) == 1);
    CHECK(QJS_DebugGetScriptInfo(rt, QJS_DebugGetScriptIdAt(rt, 0), &info) == 0);
    CHECK(info.ctx == main_ctx && strcmp(info.raw_filename, "keep.js") == 0);
    QJS_DebugDetach(rt);
    JS_FreeContext(main_ctx);
    JS_FreeRuntime(rt);
    QJS_DebugReleaseScripts(second);
}

/* ============================================================================
 * 10. Turbo native fast-path x Debugger Attach/Detach matrix & HeapProfiler
 *     memory-conservation invariant
 * ============================================================================ */

typedef struct FastPathDebugState {
    int hit_ctor;
    int hit_ic;
    int hit_loop;
    int hit_async;
    int hit_gen;
    int hit_leaf;
    int step_after_ic;
    int eval_ok;
} FastPathDebugState;

static QJSDebugResumeAction fp_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    FastPathDebugState *st = (FastPathDebugState *)opaque;
    QJSDebugEvalResult ev;
    int32_t ival = 0;

    if (info->reason == QJS_DEBUG_PAUSE_STEP) {
        st->step_after_ic++;
        return QJS_DEBUG_RESUME_CONTINUE;
    }
    if (info->reason != QJS_DEBUG_PAUSE_BREAKPOINT)
        return QJS_DEBUG_RESUME_CONTINUE;

    switch (info->location.line) {
    case 3: /* FastPoint Tier-5 VA constructor body */
        st->hit_ctor++;
        memset(&ev, 0, sizeof(ev));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "a + b + c", 9, &ev) == 0 && ev.threw == 0);
        CHECK(JS_ToInt32(ctx, &ival, ev.value) == 0 && ival == 18);
        JS_FreeValue(ctx, ev.value);
        st->eval_ok++;
        return QJS_DEBUG_RESUME_CONTINUE;
    case 8: /* readProp Property IC body */
        st->hit_ic++;
        memset(&ev, 0, sizeof(ev));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "p.x + p.y + p.z", 15, &ev) == 0 && ev.threw == 0);
        CHECK(JS_ToInt32(ctx, &ival, ev.value) == 0 && ival == 18);
        JS_FreeValue(ctx, ev.value);
        st->eval_ok++;
        return QJS_DEBUG_RESUME_STEP_OVER;
    case 14: /* fusedLoop compare-branch body */
        st->hit_loop++;
        memset(&ev, 0, sizeof(ev));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "n", 1, &ev) == 0 && ev.threw == 0);
        CHECK(JS_ToInt32(ctx, &ival, ev.value) == 0 && ival == 10);
        JS_FreeValue(ctx, ev.value);
        st->eval_ok++;
        return QJS_DEBUG_RESUME_CONTINUE;
    case 19: /* asyncDrive after await (CVM resume) */
        st->hit_async++;
        memset(&ev, 0, sizeof(ev));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "v", 1, &ev) == 0 && ev.threw == 0);
        CHECK(JS_ToInt32(ctx, &ival, ev.value) == 0 && ival == 7);
        JS_FreeValue(ctx, ev.value);
        st->eval_ok++;
        return QJS_DEBUG_RESUME_CONTINUE;
    case 24: /* genDrive yield body */
        st->hit_gen++;
        memset(&ev, 0, sizeof(ev));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "x * 2", 5, &ev) == 0 && ev.threw == 0);
        CHECK(JS_ToInt32(ctx, &ival, ev.value) == 0 && ival == 14);
        JS_FreeValue(ctx, ev.value);
        st->eval_ok++;
        return QJS_DEBUG_RESUME_CONTINUE;
    case 29: /* leafAdd shared-source escaping leaf */
        st->hit_leaf++;
        memset(&ev, 0, sizeof(ev));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "u + w", 5, &ev) == 0 && ev.threw == 0);
        CHECK(JS_ToInt32(ctx, &ival, ev.value) == 0 && ival == 9);
        JS_FreeValue(ctx, ev.value);
        st->eval_ok++;
        return QJS_DEBUG_RESUME_CONTINUE;
    default:
        return QJS_DEBUG_RESUME_CONTINUE;
    }
}

static void test_turbo_fastpath_attach_detach_matrix(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(rt);
    QJSTurboInfo ti0 = {0}, ti1 = {0}, ti2 = {0};
    QJSDebugCallbacks cbs;
    FastPathDebugState st;
    JSValue v;
    int32_t expected_res = 0, debug_res = 0, post_res = 0;
    const int bp_lines[6] = {3, 8, 14, 19, 24, 29};
    int i;
    char *pad = (char *)malloc(2049u);
    char *script = (char *)malloc(4096u);
    CHECK(reg && pad && script);
    memset(pad, 'p', 2048u);
    pad[2048] = '\0';

    /* Line numbers are pinned so breakpoints hit exact statements inside each fast path. */
    snprintf(script, 4096u,
             "function FastPoint(a, b, c) {\n"                                /* 1 */
             "  this.x = a; this.y = b;\n"                                    /* 2 */
             "  this.z = c;\n"                                                /* 3: ctor BP */
             "}\n"                                                            /* 4 */
             "function readProp(p) {\n"                                       /* 5 */
             "  let t = p.x + p.y;\n"                                         /* 6 */
             "  t += p.z;\n"                                                  /* 7 */
             "  const r = t + 1;\n"                                           /* 8: IC BP + step */
             "  return r;\n"                                                  /* 9 */
             "}\n"                                                            /* 10 */
             "function fusedLoop(n) {\n"                                      /* 11 */
             "  let s = 0;\n"                                                 /* 12 */
             "  for (let i = n; i > 0; i--) s += i;\n"                        /* 13 */
             "  return s;\n"                                                  /* 14: loop BP */
             "}\n"                                                            /* 15 */
             "async function asyncDrive(x) {\n"                               /* 16 */
             "  const v = await Promise.resolve(x);\n"                        /* 17 */
             "  const re = /([0-9]+)/.exec('id42');\n"                        /* 18 */
             "  return v + Number(re[1]) + Number(10n + 2n);\n"               /* 19: async BP */
             "}\n"                                                            /* 20 */
             "function* genDrive(x) {\n"                                      /* 21 */
             "  yield x;\n"                                                   /* 22 */
             "  const d = x * 2;\n"                                           /* 23 */
             "  return d;\n"                                                  /* 24: gen BP */
             "}\n"                                                            /* 25 */
             "function makeLeaf() {\n"                                        /* 26 */
             "  const _pad = '%s';\n"                                         /* 27 */
             "  return function leafAdd(u, w) {\n"                            /* 28 */
             "    return u + w;\n"                                            /* 29: leaf BP */
             "  };\n"                                                         /* 30 */
             "}\n"                                                            /* 31 */
             "globalThis.__leaf = makeLeaf();\n"                              /* 32 */
             "globalThis.__runOnce = async function() {\n"                    /* 33 */
             "  const pt = new FastPoint(5, 6, 7);\n"                         /* 34 */
             "  const a = readProp(pt);\n"                                    /* 35 */
             "  const b = fusedLoop(10);\n"                                   /* 36 */
             "  const c = await asyncDrive(7);\n"                             /* 37 */
             "  const g = genDrive(7); g.next(); const d = g.next().value;\n" /* 38 */
             "  const e = globalThis.__leaf(4, 5);\n"                         /* 39 */
             "  const j = JSON.parse(JSON.stringify({ k: 3 })).k;\n"          /* 40 */
             "  return a + b + c + d + e + j;\n"                              /* 41 */
             "};\n",                                                          /* 42 */
             pad);

    CHECK(QJS_GetTurboInfo(rt, &ti0) == 0);
    v = eval_str(ctx, script, "fp_matrix.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    free(script);
    free(pad);

    /* Phase A (Detached): warm up all native ASM / IC / CVM / Tier-5 fast paths. */
    v = eval_str(ctx,
                 "globalThis.__out = 0; (async () => {\n"
                 "  let r = 0;\n"
                 "  for (let i = 0; i < 200; i++) r = await globalThis.__runOnce();\n"
                 "  globalThis.__out = r;\n"
                 "})();",
                 "fp_warm.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    drain_jobs(rt);
    v = eval_str(ctx, "globalThis.__out", "fp_rd0.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &expected_res, v) == 0 && expected_res == 161);
    JS_FreeValue(ctx, v);

    /* Phase B (Attach mid-runtime): every warmed-up fast path must route through debug interp. */
    memset(&cbs, 0, sizeof(cbs));
    memset(&st, 0, sizeof(st));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = fp_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);
    CHECK(QJS_GetTurboInfo(rt, &ti1) == 0 && ti1.native_vm_active == 0);

    for (i = 0; i < 6; i++) {
        QJSDebugBreakpointSpec spec;
        uint32_t bp_id = 0;
        QJSDebugLocation locs[4];
        uint32_t loc_count = 0;
        memset(&spec, 0, sizeof(spec));
        spec.url = "fp_matrix.js";
        spec.line = bp_lines[i];
        spec.col = 0;
        CHECK(QJS_DebugSetBreakpoint(rt, &spec, &bp_id, locs, 4, &loc_count) == 0);
        CHECK(bp_id != 0 && loc_count >= 1);
    }

    v = eval_str(ctx, "globalThis.__runOnce().then(r => { globalThis.__dbgOut = r; });",
                 "fp_dbg_run.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    drain_jobs(rt);
    v = eval_str(ctx, "globalThis.__dbgOut", "fp_rd1.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &debug_res, v) == 0 && debug_res == expected_res);
    JS_FreeValue(ctx, v);

    CHECK(st.hit_ctor == 1);
    CHECK(st.hit_ic == 1);
    CHECK(st.step_after_ic == 1);
    CHECK(st.hit_loop == 1);
    CHECK(st.hit_async == 1);
    CHECK(st.hit_gen == 1);
    CHECK(st.hit_leaf == 1);
    CHECK(st.eval_ok == 6);

    /* Phase C (Detach): native ASM VM cleanly re-engages and matches exact result. */
    QJS_DebugDetach(rt);
    CHECK(QJS_GetTurboInfo(rt, &ti2) == 0 && ti2.native_vm_active == ti0.native_vm_active);
    v = eval_str(ctx,
                 "(async () => {\n"
                 "  let r = 0;\n"
                 "  for (let i = 0; i < 200; i++) r = await globalThis.__runOnce();\n"
                 "  globalThis.__postOut = r;\n"
                 "})();",
                 "fp_post.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    drain_jobs(rt);
    v = eval_str(ctx, "globalThis.__postOut", "fp_rd2.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &post_res, v) == 0 && post_res == expected_res);
    JS_FreeValue(ctx, v);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    QJS_DebugReleaseScripts(reg);
}

static int64_t sum_heap_snapshot_self_size(JSContext *ctx, const char *json, size_t len)
{
    JSValue parsed = JS_ParseJSON(ctx, json, len, "<cons_snap>");
    JSValue g, v;
    int64_t total = -1;
    CHECK(!JS_IsException(parsed));
    g = JS_GetGlobalObject(ctx);
    CHECK(JS_SetPropertyStr(ctx, g, "__consSnap", parsed) >= 0);
    JS_FreeValue(ctx, g);
    v = eval_str(ctx,
                 "(function(){\n"
                 "  const s = __consSnap; __consSnap = null;\n"
                 "  const fields = s.snapshot.meta.node_fields;\n"
                 "  const stride = fields.length;\n"
                 "  const szIdx = fields.indexOf('self_size');\n"
                 "  let sum = 0;\n"
                 "  for (let i = szIdx; i < s.nodes.length; i += stride) sum += s.nodes[i];\n"
                 "  return sum;\n"
                 "})()",
                 "cons_sum.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v) && JS_ToInt64(ctx, &total, v) == 0 && total > 0);
    JS_FreeValue(ctx, v);
    return total;
}

typedef struct {
    size_t req_size;
    size_t pad;
} ConsAllocHdr;

static void *cons_malloc(void *opaque, size_t size)
{
    ConsAllocHdr *h;
    (void)opaque;
    if (size > SIZE_MAX - sizeof(ConsAllocHdr))
        return NULL;
    h = (ConsAllocHdr *)malloc(sizeof(ConsAllocHdr) + size);
    if (!h)
        return NULL;
    h->req_size = size;
    h->pad = 0;
    return (void *)(h + 1);
}

static void *cons_calloc(void *opaque, size_t count, size_t size)
{
    size_t total;
    void *p;
    if (count != 0 && size > SIZE_MAX / count)
        return NULL;
    total = count * size;
    p = cons_malloc(opaque, total);
    if (p)
        memset(p, 0, total);
    return p;
}

static void cons_free(void *opaque, void *ptr)
{
    (void)opaque;
    if (ptr)
        free(((ConsAllocHdr *)ptr) - 1);
}

static void *cons_realloc(void *opaque, void *ptr, size_t size)
{
    ConsAllocHdr *h;
    if (!ptr)
        return cons_malloc(opaque, size);
    if (size == 0) {
        cons_free(opaque, ptr);
        return NULL;
    }
    if (size > SIZE_MAX - sizeof(ConsAllocHdr))
        return NULL;
    h = (ConsAllocHdr *)realloc(((ConsAllocHdr *)ptr) - 1, sizeof(ConsAllocHdr) + size);
    if (!h)
        return NULL;
    h->req_size = size;
    return (void *)(h + 1);
}

static size_t cons_usable_size(const void *ptr)
{
    if (!ptr)
        return 0;
    return (((const ConsAllocHdr *)ptr) - 1)->req_size;
}

static void run_heap_snapshot_conservation_case(JSRuntime *rt, bool check_malloc_delta)
{
    JSContext *ctx = JS_NewContext(rt);
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;
    JSMemoryUsage m0, m1;
    int64_t snap0, snap1, snap_delta, malloc_delta, mem_used_delta;
    JSValue v;
    char *pad = (char *)malloc(262145u);
    char *src = (char *)malloc(263000u);
    CHECK(ctx && pad && src);

    memset(&opts, 0, sizeof(opts));
    opts.struct_size = sizeof(opts);

    /* Baseline snapshot & memory usage. */
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &m0);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    snap0 = sum_heap_snapshot_self_size(ctx, hbuf.data, hbuf.len);
    free(hbuf.data);

    /* Retain a multi-subsystem payload (~256 KiB shared source + 128 KiB TypedArray + 64 KiB string
     * + Property IC objects + RegExp + BigInt) so any un-accounted slab trips the ratio check. */
    memset(pad, 'q', 262144u);
    pad[262144] = '\0';
    snprintf(
        src, 263000u,
        "globalThis.__consRoot = (function() {\n"
        "  const bigSrc = function outerCons() {\n"
        "    const filler = '%s';\n"
        "    return function innerCons(x) { return x + filler.length; };\n"
        "  };\n"
        "  const buf = new Uint8Array(131072);\n"
        "  buf[0] = 1; buf[131071] = 2;\n"
        "  const str = 's'.repeat(65536);\n"
        "  const objs = [];\n"
        "  for (let i = 0; i < 64; i++) objs.push({ a: i, b: i + 1, c: /ab+c/gi, d: BigInt(i) << 128n });\n"
        "  return { bigSrc, buf, str, objs };\n"
        "})();",
        pad);
    v = eval_str(ctx, src, "cons_payload.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    free(src);
    free(pad);

    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &m1);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    snap1 = sum_heap_snapshot_self_size(ctx, hbuf.data, hbuf.len);
    free(hbuf.data);

    snap_delta = snap1 - snap0;
    mem_used_delta = (m1.memory_used_size - m0.memory_used_size) - (m1.atom_size - m0.atom_size);
    CHECK(mem_used_delta > 400000);
    /* HeapProfiler must account for >=80% (and not double-count >130%) of retained non-atom heap. */
    CHECK(snap_delta * 100 >= mem_used_delta * 80);
    CHECK(snap_delta * 100 <= mem_used_delta * 130);
    if (check_malloc_delta) {
        malloc_delta = (m1.malloc_size - m0.malloc_size) - (m1.atom_size - m0.atom_size);
        CHECK(malloc_delta > 400000);
        CHECK(snap_delta * 100 >= malloc_delta * 80);
        CHECK(snap_delta * 100 <= malloc_delta * 130);
    }

    JS_FreeContext(ctx);
}

static void test_heap_snapshot_memory_conservation(void)
{
    static const JSMallocFunctions exact_mf = {
        cons_calloc, cons_malloc, cons_free, cons_realloc, cons_usable_size,
    };
    /* 1. Exact-size allocator removes OS malloc_usable_size / shrink-in-place slack (e.g. Darwin
     *    libmalloc large-cache reuse) while still catching any unaccounted js_malloc slab. */
    JSRuntime *exact_rt = JS_NewRuntime2(&exact_mf, NULL);
    /* 2. Default runtime exercises the platform allocator and arena pools. */
    JSRuntime *def_rt = JS_NewRuntime();
    CHECK(exact_rt && def_rt);
    run_heap_snapshot_conservation_case(exact_rt, true);
#if defined(__APPLE__)
    run_heap_snapshot_conservation_case(def_rt, false);
#else
    run_heap_snapshot_conservation_case(def_rt, true);
#endif
    JS_FreeRuntime(def_rt);
    JS_FreeRuntime(exact_rt);
}

static void run_f4_pending_await_heap_case(int is_reject)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSRuntime *chk_rt = JS_NewRuntime();
    JSContext *chk_ctx = JS_NewContext(chk_rt);
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;
    JSValue v, g, local_ref, parsed, check_v;
    uint64_t target_hid = 0;
    int32_t ok = 0;
    char check_js[2048];
    const char *setup_src =
        is_reject ? "globalThis.__res = 0;\n"
                    "let settle;\n"
                    "const p = new Promise((_, rj) => { settle = rj; });\n"
                    "const localObj = { tag: 'f4_rej_local', v: 20 };\n"
                    "globalThis.__tmpLocal = localObj;\n"
                    "async function run(o) {\n"
                    "  try { await p; return -1; } catch (e) { globalThis.__res = e + o.v; }\n"
                    "}\n"
                    "run(localObj);\n"
                    "globalThis.__settle = () => settle(0);\n"
                  : "globalThis.__res = 0;\n"
                    "let settle;\n"
                    "const p = new Promise(rs => { settle = rs; });\n"
                    "const localObj = { tag: 'f4_ful_local', v: 2 };\n"
                    "globalThis.__tmpLocal = localObj;\n"
                    "async function run(o) {\n"
                    "  const x = await p; globalThis.__res = x + o.v;\n"
                    "}\n"
                    "run(localObj);\n"
                    "globalThis.__settle = () => settle(40);\n";

    CHECK(rt && ctx && chk_rt && chk_ctx);
    v = eval_str(ctx, setup_src, "f4_heap_await.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);

    g = JS_GetGlobalObject(ctx);
    local_ref = JS_GetPropertyStr(ctx, g, "__tmpLocal");
    CHECK(JS_IsObject(local_ref));
    CHECK(QJS_DebugGetHeapObjectId(rt, local_ref, &target_hid) == 0 && target_hid >= 15);
    JS_FreeValue(ctx, local_ref);
    JS_FreeValue(ctx, g);

    /* Remove temporary global ref and settle so the ONLY retaining path is via (Jobs). */
    v = eval_str(ctx,
                 "delete globalThis.__tmpLocal; globalThis.__settle(); delete globalThis.__settle;",
                 "f4_heap_settle.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);
    CHECK(JS_IsJobPending(rt) == 1);

    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.treat_global_objects_as_roots = 1;
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    CHECK(hbuf.data != NULL && hbuf.len > 100);

    /* Parse and BFS strong edges from (Jobs) -> AsyncFunctionState -> target_hid in chk_ctx. */
    parsed = JS_ParseJSON(chk_ctx, hbuf.data, hbuf.len, "<f4-jobs-snap>");
    CHECK(!JS_IsException(parsed));
    g = JS_GetGlobalObject(chk_ctx);
    CHECK(JS_SetPropertyStr(chk_ctx, g, "__snap", parsed) >= 0);
    JS_FreeValue(chk_ctx, g);

    snprintf(
        check_js, sizeof(check_js),
        "(function() {\n"
        "  const s = __snap, m = s.snapshot.meta;\n"
        "  const nf = m.node_fields.length, ef = m.edge_fields.length;\n"
        "  const nName = m.node_fields.indexOf('name'), nId = m.node_fields.indexOf('id'), nEc = m.node_fields.indexOf('edge_count');\n"
        "  const eType = m.edge_fields.indexOf('type'), eTo = m.edge_fields.indexOf('to_node');\n"
        "  const weakIdx = m.edge_types[0].indexOf('weak');\n"
        "  const N = s.nodes.length / nf;\n"
        "  const starts = new Int32Array(N + 1);\n"
        "  let jobsIdx = -1, targetIdx = -1;\n"
        "  for (let i = 0; i < N; i++) {\n"
        "    starts[i + 1] = starts[i] + s.nodes[i * nf + nEc];\n"
        "    if (s.strings[s.nodes[i * nf + nName]] === '(Jobs)') jobsIdx = i;\n"
        "    if (s.nodes[i * nf + nId] === %llu) targetIdx = i;\n"
        "  }\n"
        "  if (jobsIdx < 0 || targetIdx < 0) return -1;\n"
        "  if (s.nodes[jobsIdx * nf + nEc] <= 0) return -2;\n"
        "  const prev = new Int32Array(N).fill(-1);\n"
        "  const q = [jobsIdx]; prev[jobsIdx] = jobsIdx;\n"
        "  for (let qi = 0; qi < q.length; qi++) {\n"
        "    const u = q[qi];\n"
        "    if (u === targetIdx) break;\n"
        "    for (let e = starts[u]; e < starts[u + 1]; e++) {\n"
        "      if (s.edges[e * ef + eType] === weakIdx) continue;\n"
        "      const v = s.edges[e * ef + eTo] / nf;\n"
        "      if (prev[v] === -1) { prev[v] = u; q.push(v); }\n"
        "    }\n"
        "  }\n"
        "  if (prev[targetIdx] === -1) return -3;\n"
        "  let sawAsync = false;\n"
        "  for (let cur = targetIdx; cur !== jobsIdx; cur = prev[cur]) {\n"
        "    const nm = s.strings[s.nodes[cur * nf + nName]] || '';\n"
        "    if (nm.indexOf('AsyncFunction') >= 0) sawAsync = true;\n"
        "  }\n"
        "  return sawAsync ? 1 : -4;\n"
        "})()",
        (unsigned long long)target_hid);
    check_v = eval_str(chk_ctx, check_js, "f4_jobs_bfs.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(check_v));
    CHECK(JS_ToInt32(chk_ctx, &ok, check_v) == 0 && ok == 1);
    JS_FreeValue(chk_ctx, check_v);

    /* Now drain the job and confirm exact JS completion value. */
    drain_jobs(rt);
    v = eval_str(ctx, "globalThis.__res", "f4_heap_res.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    CHECK(JS_ToInt32(ctx, &ok, v) == 0 && ok == (is_reject ? 20 : 42));
    JS_FreeValue(ctx, v);

    free(hbuf.data);
    JS_FreeContext(chk_ctx);
    JS_FreeRuntime(chk_rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_wave_f4_pending_await_heap_snapshot(void)
{
    run_f4_pending_await_heap_case(0);
    run_f4_pending_await_heap_case(1);
}

typedef struct LedgerAllocTrack {
    size_t live_bytes;
    size_t peak_bytes;
    size_t inplace_ok_count;
    int allow_inplace;
} LedgerAllocTrack;

static void *ledger_test_malloc(void *opaque, size_t size)
{
    LedgerAllocTrack *tr = (LedgerAllocTrack *)opaque;
    void *p = malloc(size);
    if (p) {
        tr->live_bytes += size;
        if (tr->live_bytes > tr->peak_bytes)
            tr->peak_bytes = tr->live_bytes;
    }
    return p;
}

static void *ledger_test_calloc(void *opaque, size_t count, size_t elem_size)
{
    LedgerAllocTrack *tr = (LedgerAllocTrack *)opaque;
    void *p = calloc(count, elem_size);
    if (p) {
        size_t bytes = count * elem_size;
        tr->live_bytes += bytes;
        if (tr->live_bytes > tr->peak_bytes)
            tr->peak_bytes = tr->live_bytes;
    }
    return p;
}

static int ledger_test_try_expand(void *opaque, void *ptr, size_t old_size, size_t new_size)
{
    LedgerAllocTrack *tr = (LedgerAllocTrack *)opaque;
    (void)ptr;
    (void)old_size;
    (void)new_size;
    if (!tr->allow_inplace)
        return 0;
    /* Note: standard C heap cannot guarantee in-place growth without moving ptr, so we only
     * allow shrinking in-place here; Class III growth falls back to relocating malloc+memcpy+free. */
    if (new_size <= old_size) {
        tr->live_bytes -= (old_size - new_size);
        tr->inplace_ok_count++;
        return 1;
    }
    return 0;
}

static void ledger_test_free(void *opaque, void *ptr, size_t size)
{
    LedgerAllocTrack *tr = (LedgerAllocTrack *)opaque;
    if (!ptr)
        return;
    free(ptr);
    CHECK(tr->live_bytes >= size);
    tr->live_bytes -= size;
}

static int ledger_abort_after_polls(void *opaque)
{
    int *polls = (int *)opaque;
    (*polls)++;
    return *polls >= 2 ? 1 : 0;
}

static int discard_chunk_cb(const char *chunk, size_t len, void *opaque)
{
    size_t *total = (size_t *)opaque;
    (void)chunk;
    if (total)
        *total += len;
    return 0;
}

static QJSDebugResumeAction terminate_on_pause_cb(JSContext *ctx, const QJSDebugPauseInfo *info,
                                                  void *opaque)
{
    int *hits = (int *)opaque;
    (void)ctx;
    (void)info;
    (*hits)++;
    return QJS_DEBUG_RESUME_TERMINATE;
}

static int detach_timeout_interrupt(JSContext *ctx, void *opaque)
{
    (void)ctx;
    return *(int *)opaque;
}

static void test_heap_snapshot_four_class_ledger_and_abort(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    CHECK(rt && ctx);

    JSValue v = eval_str(
        ctx,
        "globalThis.__arr = [];\n"
        "for (let i = 0; i < 400; i++) __arr.push({ id: i, sym: Symbol('s' + i), txt: 'item_' + i });\n",
        "ledger_data.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);

    /* 1. Unlimited snapshot with custom allocator verifies zero leaks and exact peak stats. */
    LedgerAllocTrack tr;
    memset(&tr, 0, sizeof(tr));
    QJSDebugSnapshotAllocator alloc = {
        ledger_test_malloc, ledger_test_calloc, ledger_test_try_expand, ledger_test_free, &tr,
    };
    QJSDebugHeapSnapshotOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.allocator = &alloc;

    size_t bytes_out = 0;
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, discard_chunk_cb, NULL, &bytes_out) == 0);
    CHECK(bytes_out > 1000);
    CHECK(tr.live_bytes == 0);

    size_t last_peak = 0, persist_bytes = 0;
    CHECK(QJS_DebugGetHeapSnapshotMemoryStats(rt, &last_peak, &persist_bytes) == 0);
    CHECK(last_peak > tr.peak_bytes); /* includes persistent heap ID table bytes */
    CHECK(persist_bytes > 0);

    /* 2. Tight cap (half of last_peak) must reject cleanly with zero allocator leaks. */
    memset(&tr, 0, sizeof(tr));
    size_t tight_cap = last_peak / 2u;
    opts.max_native_bytes = tight_cap;
    bytes_out = 0;
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, discard_chunk_cb, NULL, &bytes_out) < 0);
    CHECK(tr.live_bytes == 0);
    size_t capped_peak = 0;
    CHECK(QJS_DebugGetHeapSnapshotMemoryStats(rt, &capped_peak, NULL) == 0);
    CHECK(capped_peak <= tight_cap);

    /* 3. Abort callback cancels snapshot cleanly with zero allocator leaks. */
    memset(&tr, 0, sizeof(tr));
    int abort_polls = 0;
    opts.max_native_bytes = 0;
    opts.should_abort = ledger_abort_after_polls;
    opts.abort_opaque = &abort_polls;
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, discard_chunk_cb, NULL, &bytes_out) < 0);
    CHECK(abort_polls >= 2);
    CHECK(tr.live_bytes == 0);

    /* 3b. P1-3: Legacy 8-byte v1 struct with struct_size == 0 must NEVER read v2 fields
     *     past offset 8 (verified with poisoned trailing bytes and ASan). */
    {
        struct LegacyV1SnapshotOpts {
            uint32_t struct_size;
            uint8_t report_progress;
            uint8_t treat_global_objects_as_roots;
            uint8_t capture_numeric_value;
            uint8_t reserved;
        };
        struct LegacyV1SnapshotOpts *v1 = (struct LegacyV1SnapshotOpts *)malloc(sizeof(*v1));
        CHECK(v1 != NULL);
        memset(v1, 0, sizeof(*v1)); /* struct_size == 0 */
        bytes_out = 0;
        CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, (const QJSDebugHeapSnapshotOptions *)v1,
                                        discard_chunk_cb, NULL, &bytes_out) == 0);
        CHECK(bytes_out > 1000);
        free(v1);
    }

    /* 3c. P2-3: Lock all 3 exact qjs_hs_realloc shrink coexistence & quota boundaries
     *     (relocating unlimited -> 120 B peak, relocating cap=120 -> 120 B ok,
     *      relocating cap=100 -> rejected/80 B intact, in-place cap=100 -> 40 B live/80 B peak). */
    {
        int shrunk = -1;
        size_t live_b = 0, peak_b = 0;

        /* Relocating allocator (try_expand_in_place_fn == NULL). */
        LedgerAllocTrack tr_reloc;
        QJSDebugSnapshotAllocator alloc_reloc = {
            ledger_test_malloc, ledger_test_calloc, NULL, ledger_test_free, &tr_reloc,
        };
        memset(&tr_reloc, 0, sizeof(tr_reloc));
        CHECK(qjs_debug_test_hs_realloc_shrink_probe(&alloc_reloc, 0, 80, 40, &shrunk, &live_b,
                                                     &peak_b) == 0);
        CHECK(shrunk == 1 && live_b == 40 && peak_b == 120);
        CHECK(tr_reloc.live_bytes == 0 && tr_reloc.peak_bytes == 120);

        memset(&tr_reloc, 0, sizeof(tr_reloc));
        CHECK(qjs_debug_test_hs_realloc_shrink_probe(&alloc_reloc, 120, 80, 40, &shrunk, &live_b,
                                                     &peak_b) == 0);
        CHECK(shrunk == 1 && live_b == 40 && peak_b == 120);
        CHECK(tr_reloc.live_bytes == 0 && tr_reloc.peak_bytes == 120);

        memset(&tr_reloc, 0, sizeof(tr_reloc));
        CHECK(qjs_debug_test_hs_realloc_shrink_probe(&alloc_reloc, 100, 80, 40, &shrunk, &live_b,
                                                     &peak_b) == 0);
        CHECK(shrunk == 0 && live_b == 80 && peak_b == 80);
        CHECK(tr_reloc.live_bytes == 0 && tr_reloc.peak_bytes == 80);

        /* In-place shrink allocator (try_expand_in_place_fn succeeds for shrink). */
        LedgerAllocTrack tr_inplace;
        QJSDebugSnapshotAllocator alloc_inplace = {
            ledger_test_malloc, ledger_test_calloc, ledger_test_try_expand,
            ledger_test_free,   &tr_inplace,
        };
        memset(&tr_inplace, 0, sizeof(tr_inplace));
        tr_inplace.allow_inplace = 1;
        CHECK(qjs_debug_test_hs_realloc_shrink_probe(&alloc_inplace, 100, 80, 40, &shrunk, &live_b,
                                                     &peak_b) == 0);
        CHECK(shrunk == 1 && live_b == 40 && peak_b == 80);
        CHECK(tr_inplace.live_bytes == 0 && tr_inplace.peak_bytes == 80);
    }

    /* 4. QJS_DebugDetach frees persistent heap ID table (persistent_bytes -> 0) without freeing
     *    rt->oom_interrupt_error so post-detach timeout still hard-unwinds cleanly. */
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = (uint32_t)sizeof(cbs);
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, NULL) == 0);
    QJS_DebugDetach(rt);
    CHECK(QJS_DebugGetHeapSnapshotMemoryStats(rt, NULL, &persist_bytes) == 0);
    CHECK(persist_bytes == 0);

    int fire = 1;
    JS_SetInterruptHandler(rt, detach_timeout_interrupt, &fire);
    JSValue rv =
        eval_str(ctx, "for (let i = 0; i < 1e9; i++) {}", "post_detach.js", JS_EVAL_TYPE_GLOBAL);
    fire = 0;
    JS_SetInterruptHandler(rt, NULL, NULL);
    CHECK(JS_IsException(rv));
    JSHardUnwindDiag diag;
    CHECK(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
    CHECK(diag.has_frame == 1 && strcmp(diag.filename, "post_detach.js") == 0);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_terminate_from_pause_and_pending_terminate(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    CHECK(rt && ctx);

    int pause_hits = 0;
    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = (uint32_t)sizeof(cbs);
    cbs.on_pause = terminate_on_pause_cb;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &pause_hits) == 0);

    JSValue rv = eval_str(ctx,
                          "globalThis.__after = 0;\n"
                          "try { debugger; __after = 1; } catch (e) { __after = 2; }\n",
                          "term_pause.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(rv));
    CHECK(pause_hits == 1);
    CHECK(JS_IsHardUnwindActive(rt) == 1);
    JSHardUnwindDiag diag;
    CHECK(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
    CHECK(diag.has_frame == 1 && diag.script_id > 0);
    CHECK(strcmp(diag.filename, "term_pause.js") == 0);

    JSValue after = eval_str(ctx, "__after", "chk.js", JS_EVAL_TYPE_GLOBAL);
    int32_t after_i = -1;
    CHECK(!JS_IsException(after) && JS_ToInt32(ctx, &after_i, after) == 0 && after_i == 0);
    JS_FreeValue(ctx, after);

    /* Pending terminate check converts normal value to JS_EXCEPTION and activates hard unwind. */
    QJS_DebugRequestTerminate(rt);
    JSValue ok_val = JS_NewString(ctx, "live");
    CHECK(QJS_DebugCheckAndThrowPendingTerminate(ctx, &ok_val) == 1);
    CHECK(JS_IsException(ok_val));
    CHECK(JS_IsHardUnwindActive(rt) == 1);
    CHECK(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
    CHECK(JS_IsHardUnwindActive(rt) == 0);

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void borrowed_leaf_interrupt_cb(JSContext *ctx, void *opaque)
{
    (void)ctx;
    (*(int *)opaque)++;
}

/* Regression test (PR #27 Gate A-1): js_try_fast_borrowed_leaf must not starve
 * debugger async interrupts (QJS_DebugSignalInterrupt) or QJS_DebugRequestTerminate
 * when QJS_DebugSetDebugInterpEnabled(rt, 0) keeps native FRAME_STATE == 1. */
static void test_borrowed_leaf_debugger_interrupt_and_terminate(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    CHECK(rt && ctx);

    QJSDebugCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.struct_size = (uint32_t)sizeof(cbs);
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, NULL) == 0);
    QJS_DebugSetDebugInterpEnabled(rt, 0);

    int hits = 0;
    CHECK(QJS_DebugSetInterruptCallback(rt, borrowed_leaf_interrupt_cb, &hits) == 0);

    JSValue ev = eval_str(
        ctx,
        "globalThis.__clos_leaf = (() => { let k = 10; return (x) => x + k; })();\n"
        "globalThis.__getter_obj = { _v: 42, get v() { return this._v; } };\n"
        "globalThis.__getter_fn = Object.getOwnPropertyDescriptor(__getter_obj, 'v').get;\n",
        "borrowed_leaf_dbg.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(ev));
    JS_FreeValue(ctx, ev);

    JSValue g = JS_GetGlobalObject(ctx);
    JSValue clos = JS_GetPropertyStr(ctx, g, "__clos_leaf");
    JSValue gobj = JS_GetPropertyStr(ctx, g, "__getter_obj");
    JSValue gfn = JS_GetPropertyStr(ctx, g, "__getter_fn");
    JSValue arg = JS_NewInt32(ctx, 7);

    QJS_DebugSignalInterrupt(rt);
    for (int i = 0; i < 25000 && hits == 0; i++) {
        JSValue r = JS_Call(ctx, clos, JS_UNDEFINED, 1, &arg);
        CHECK(!JS_IsException(r));
        JS_FreeValue(ctx, r);
    }
    CHECK(hits > 0);

    int before_getter = hits;
    QJS_DebugSignalInterrupt(rt);
    for (int i = 0; i < 25000 && hits == before_getter; i++) {
        JSValue r = JS_Call(ctx, gfn, gobj, 0, NULL);
        CHECK(!JS_IsException(r));
        JS_FreeValue(ctx, r);
    }
    CHECK(hits > before_getter);

    int term_caught = 0;
    QJS_DebugRequestTerminate(rt);
    for (int i = 0; i < 25000; i++) {
        JSValue r = JS_Call(ctx, clos, JS_UNDEFINED, 1, &arg);
        if (JS_IsException(r)) {
            term_caught = 1;
            break;
        }
        JS_FreeValue(ctx, r);
    }
    CHECK(term_caught == 1);
    JSHardUnwindDiag diag;
    CHECK(JS_ConsumeHardUnwindException(ctx, &diag) == 1);

    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, gfn);
    JS_FreeValue(ctx, gobj);
    JS_FreeValue(ctx, clos);
    JS_FreeValue(ctx, g);
    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

typedef struct Audit1212GlobalSetVarCtx {
    int pause_count;
    int ro_rc;
    int throw_rc;
    int reentrant_rc;
    int writable_rc;
    int had_exc_after_ro;
    int had_exc_after_throw;
    int had_exc_after_reentrant;
} Audit1212GlobalSetVarCtx;

static QJSDebugResumeAction
audit_1212_global_setvar_pause(JSContext *ctx, const QJSDebugPauseInfo *info, void *opaque)
{
    Audit1212GlobalSetVarCtx *st = (Audit1212GlobalSetVarCtx *)opaque;
    QJSDebugScopeInfo scopes[16];
    uint32_t cnt = 0, j;

    st->pause_count++;
    if (info->reason != QJS_DEBUG_PAUSE_DEBUGGER_STMT && info->reason != QJS_DEBUG_PAUSE_EXCEPTION)
        return QJS_DEBUG_RESUME_CONTINUE;
    if (QJS_DebugGetFrameScopes(ctx, 0, scopes, 16, &cnt) == 0) {
        for (j = 0; j < cnt; j++) {
            if (scopes[j].type == QJS_DEBUG_SCOPE_GLOBAL) {
                JSValue nv = JS_NewInt32(ctx, 99);
                st->ro_rc = QJS_DebugSetFrameVar(ctx, 0, (int)j, "RO_GLOBAL", nv);
                st->had_exc_after_ro = JS_HasException(ctx);
                st->throw_rc = QJS_DebugSetFrameVar(ctx, 0, (int)j, "THROW_GLOBAL", nv);
                st->had_exc_after_throw = JS_HasException(ctx);
                st->reentrant_rc = QJS_DebugSetFrameVar(ctx, 0, (int)j, "REENTRANT_GLOBAL", nv);
                st->had_exc_after_reentrant = JS_HasException(ctx);
                JS_FreeValue(ctx, nv);

                if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
                    JSValue wv = JS_NewInt32(ctx, 77);
                    st->writable_rc = QJS_DebugSetFrameVar(ctx, 0, (int)j, "WRITABLE_GLOBAL", wv);
                    JS_FreeValue(ctx, wv);
                }
            }
            JS_FreeValue(ctx, scopes[j].object);
        }
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void test_audit_2026_12_12_global_setvar_isolation(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    Audit1212GlobalSetVarCtx st;
    QJSDebugCallbacks cbs;
    JSValue r;
    int32_t iv = 0;

    memset(&cbs, 0, sizeof(cbs));
    cbs.on_pause = audit_1212_global_setvar_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);

    r = eval_str(ctx,
                 "Object.defineProperty(globalThis, 'RO_GLOBAL', {\n"
                 "  value: 1, writable: false, configurable: false\n"
                 "});\n"
                 "Object.defineProperty(globalThis, 'THROW_GLOBAL', {\n"
                 "  set() { throw new Error('SETTER_BOOM'); }, configurable: true\n"
                 "});\n"
                 "Object.defineProperty(globalThis, 'REENTRANT_GLOBAL', {\n"
                 "  set() { debugger; throw new Error('REENTRANT_BOOM'); }, configurable: true\n"
                 "});\n"
                 "globalThis.WRITABLE_GLOBAL = 10;\n",
                 "audit_1212_setup.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(r));
    JS_FreeValue(ctx, r);

    /* Case 1: Normal debugger pause — failing global writes must NOT leak pending exceptions
     * or allow re-entrant pauses inside setters. */
    memset(&st, 0, sizeof(st));
    st.writable_rc = -1;
    r = eval_str(ctx,
                 "function f1212() {\n"
                 "  debugger;\n"
                 "  return globalThis.WRITABLE_GLOBAL + globalThis.RO_GLOBAL;\n"
                 "}\n"
                 "f1212();\n",
                 "audit_1212_normal.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(r));
    CHECK(JS_ToInt32(ctx, &iv, r) == 0 && iv == 78);
    JS_FreeValue(ctx, r);
    CHECK(st.pause_count == 1);
    CHECK(st.ro_rc == -1 && st.had_exc_after_ro == 0);
    CHECK(st.throw_rc == -1 && st.had_exc_after_throw == 0);
    CHECK(st.reentrant_rc == -1 && st.had_exc_after_reentrant == 0);
    CHECK(st.writable_rc == 0);
    CHECK(!JS_HasException(ctx));

    /* Case 2: Exception pause — failing global writes must preserve original exception & message. */
    memset(&st, 0, sizeof(st));
    QJS_DebugSetPauseOnExceptions(rt, QJS_DEBUG_PAUSE_EXC_ALL);
    r = eval_str(ctx,
                 "globalThis.__caught_1212 = '';\n"
                 "try {\n"
                 "  throw new Error('ORIGINAL_ERROR_1212');\n"
                 "} catch (e) {\n"
                 "  globalThis.__caught_1212 = e && e.message ? e.message : String(e);\n"
                 "}\n"
                 "globalThis.__caught_1212;\n",
                 "audit_1212_exc.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(r));
    {
        const char *msg = JS_ToCString(ctx, r);
        CHECK(msg != NULL && strcmp(msg, "ORIGINAL_ERROR_1212") == 0);
        JS_FreeCString(ctx, msg);
    }
    JS_FreeValue(ctx, r);
    CHECK(st.pause_count == 1);
    CHECK(st.ro_rc == -1);
    CHECK(st.throw_rc == -1);
    CHECK(st.reentrant_rc == -1);
    CHECK(!JS_HasException(ctx));

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_wave_g15_deferred_free_heap_snapshot_readonly(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSGCSchedulerConfig cfg;
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;
    JSMemoryUsage mem_before, mem_after;
    JSValue v, parsed;

    CHECK(rt && ctx);
    CHECK(QJS_DebugAttach(rt, ctx, NULL, NULL) == 0);

    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 64;
    CHECK(QJS_SetGCScheduler(rt, &cfg) == 0);

    v = eval_str(ctx,
                 "{\n"
                 "  const tree = [];\n"
                 "  for (let i = 0; i < 2000; i++) tree.push({ id: i, sub: [i, { k: i }] });\n"
                 "  globalThis.__g15_tree = tree;\n"
                 "}\n"
                 "globalThis.__g15_tree = null;\n"
                 "1;\n",
                 "g15_dbg_snap.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v));
    JS_FreeValue(ctx, v);

    /* G1.5-4: HeapSnapshot MUST remain strictly read-only even with pending deferred frees. */
    JS_ComputeMemoryUsage(rt, &mem_before);
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    JS_ComputeMemoryUsage(rt, &mem_after);
    CHECK(mem_before.malloc_count == mem_after.malloc_count);
    CHECK(mem_before.malloc_size == mem_after.malloc_size);
    CHECK(hbuf.data != NULL && hbuf.len > 1024);

    parsed = JS_ParseJSON(ctx, hbuf.data, hbuf.len, "<g15-heapsnapshot>");
    CHECK(!JS_IsException(parsed));
    {
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue ok;
        int32_t res = 0;
        CHECK(JS_SetPropertyStr(ctx, g, "__g15_snap", parsed) >= 0);
        JS_FreeValue(ctx, g);
        ok = eval_str(
            ctx,
            "(function(){\n"
            "  const s = globalThis.__g15_snap;\n"
            "  const nc = s.snapshot.node_count, ec = s.snapshot.edge_count;\n"
            "  if (s.nodes.length !== nc * 7 || s.edges.length !== ec * 3) return -1;\n"
            "  let sumEc = 0, hasDefRoot = 0;\n"
            "  for (let i = 0; i < nc; i++) {\n"
            "    sumEc += s.nodes[i * 7 + 4];\n"
            "    if (s.strings[s.nodes[i * 7 + 1]] === '(Pending Deferred Free)') hasDefRoot = 1;\n"
            "  }\n"
            "  return (sumEc === ec && hasDefRoot === 1) ? 1 : -2;\n"
            "})()\n",
            "g15_dbg_snap_check.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(ok));
        CHECK(JS_ToInt32(ctx, &res, ok) == 0 && res == 1);
        JS_FreeValue(ctx, ok);
    }
    free(hbuf.data);

    CHECK(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

typedef struct LazyQbcDbgPauseState {
    int paused;
    uint32_t depth;
    int32_t eval_sum;
} LazyQbcDbgPauseState;

static QJSDebugResumeAction lazy_qbc_dbg_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                                  void *opaque)
{
    LazyQbcDbgPauseState *st = (LazyQbcDbgPauseState *)opaque;
    QJSDebugEvalResult ev;
    int32_t v = 0;
    if (info->reason == QJS_DEBUG_PAUSE_DEBUGGER_STMT) {
        st->paused++;
        st->depth = QJS_DebugGetStackDepth(JS_GetRuntime(ctx));
        memset(&ev, 0, sizeof(ev));
        CHECK(QJS_DebugEvalInFrame(ctx, 0, "a + b", 5, &ev) == 0);
        CHECK(!ev.threw);
        CHECK(JS_ToInt32(ctx, &v, ev.value) == 0);
        st->eval_sum = v;
        JS_FreeValue(ctx, ev.value);
        JS_FreeValue(ctx, ev.exception);
    }
    return QJS_DEBUG_RESUME_CONTINUE;
}

static void test_lazy_qbc_v2_under_attached_debugger(void)
{
    JSRuntime *rt_compile = JS_NewRuntime();
    JSContext *ctx_compile = JS_NewContext(rt_compile);
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    const char *src = "function innerLazy(a, b) {\n"
                      "  debugger;\n"
                      "  return a + b;\n"
                      "}\n"
                      "function outerLazy(x) {\n"
                      "  return innerLazy(x, 22);\n"
                      "}\n"
                      "outerLazy(20);\n";
    JSValue bc;
    size_t qbc_len = 0;
    uint8_t *qbc, *owned_qbc;
    QJSDebugCallbacks cbs;
    LazyQbcDbgPauseState st;
    JSValue lazy_root, res;
    int32_t out_val = 0;
    QJSDebugHeapSnapshotOptions opts;
    M4HeapBuf hbuf;

    QJSDebugScriptRegistry *reg;

    CHECK(rt_compile != NULL && ctx_compile != NULL);
    CHECK(rt != NULL && ctx != NULL);
    reg = QJS_DebugRetainScripts(rt_compile);
    CHECK(reg != NULL);
    bc = JS_Eval(ctx_compile, src, strlen(src), "lazy_dbg_p0.js",
                 JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(bc));
    qbc = QJS_WriteLazyBytecode(ctx_compile, &qbc_len, bc, 0);
    CHECK(qbc != NULL && qbc_len > 32);
    owned_qbc = (uint8_t *)malloc(qbc_len);
    CHECK(owned_qbc != NULL);
    memcpy(owned_qbc, qbc, qbc_len);
    js_free(ctx_compile, qbc);
    JS_FreeValue(ctx_compile, bc);
    QJS_DebugReleaseScripts(reg);
    JS_FreeContext(ctx_compile);
    JS_FreeRuntime(rt_compile);

    memset(&cbs, 0, sizeof(cbs));
    memset(&st, 0, sizeof(st));
    cbs.struct_size = sizeof(cbs);
    cbs.on_pause = lazy_qbc_dbg_on_pause;
    CHECK(QJS_DebugAttach(rt, ctx, &cbs, &st) == 0);

    lazy_root = QJS_ReadLazyBytecode(ctx, owned_qbc, qbc_len, NULL, NULL, 0);
    CHECK(!JS_IsException(lazy_root));
    res = JS_EvalFunction(ctx, lazy_root);
    CHECK(!JS_IsException(res));
    CHECK(JS_ToInt32(ctx, &out_val, res) == 0 && out_val == 42);
    JS_FreeValue(ctx, res);
    CHECK(st.paused == 1);
    CHECK(st.depth >= 3);
    CHECK(st.eval_sum == 42);

    memset(&opts, 0, sizeof(opts));
    opts.struct_size = sizeof(opts);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    CHECK(hbuf.data != NULL && hbuf.len > 256);
    free(hbuf.data);

    QJS_DebugDetach(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    free(owned_qbc);
}

/* P2-1: Unmaterialized QBC v2 child stubs + borrowed pc2line + QJS_SetImmutableSource
 * must conserve HeapSnapshot 4-class accounting without double-counting external RO source
 * or borrowed mmap intervals. */
static void test_lazy_qbc_v2_unmaterialized_heap_snapshot_conservation(void)
{
    static const JSMallocFunctions exact_mf = {
        cons_calloc, cons_malloc, cons_free, cons_realloc, cons_usable_size,
    };
    const size_t pad_len = 131072u;
    char *pad = (char *)malloc(pad_len + 1u);
    char *src = (char *)malloc(pad_len + 4096u);
    CHECK(pad != NULL && src != NULL);
    memset(pad, 'z', pad_len);
    pad[pad_len] = '\0';

    /* 12 cold functions stay unmaterialized (byte_code_buf == NULL && lazy_state != NULL)
     * while 1 hot function executes and allocates retained JS objects. The 128 KiB comment
     * stays purely in the external QJS_SetImmutableSource buffer (never interned as an atom). */
    snprintf(
        src, pad_len + 4096u,
        "/* %s */\n"
        "function cold0(x){return x+1;} function cold1(x){return x+2;}\n"
        "function cold2(x){return x+3;} function cold3(x){return x+4;}\n"
        "function cold4(x){return x+5;} function cold5(x){return x+6;}\n"
        "function cold6(x){return x+7;} function cold7(x){return x+8;}\n"
        "function cold8(x){return x+9;} function cold9(x){return x+10;}\n"
        "function cold10(x){return x+11;} function cold11(x){return x+12;}\n"
        "function hotInit() {\n"
        "  const arr = new Uint8Array(65536);\n"
        "  arr[0] = 7; arr[65535] = 9;\n"
        "  return { arr, cold: [cold0,cold1,cold2,cold3,cold4,cold5,cold6,cold7,cold8,cold9,cold10,cold11] };\n"
        "}\n"
        "globalThis.__lazyCons = hotInit();\n"
        "globalThis.__lazyCons.cold.length;\n",
        pad);
    size_t src_len = strlen(src);

    /* Compile to QBC v2 with JS_WRITE_OBJ_SOURCE_OFFSETS so cold stubs borrow RO source. */
    uint8_t *owned_qbc = NULL;
    size_t qbc_len = 0;
    {
        JSRuntime *crt = JS_NewRuntime();
        CHECK(crt != NULL);
        QJS_SetImmutableSource(crt, src, src_len);
        JSContext *cctx = JS_NewContext(crt);
        CHECK(cctx != NULL);
        JSValue bc = JS_Eval(cctx, src, src_len, "lazy_cons_p2.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(!JS_IsException(bc));
        uint8_t *qbc = QJS_WriteLazyBytecode(cctx, &qbc_len, bc, JS_WRITE_OBJ_SOURCE_OFFSETS);
        CHECK(qbc != NULL && qbc_len > 64u);
        owned_qbc = (uint8_t *)malloc(qbc_len);
        CHECK(owned_qbc != NULL);
        memcpy(owned_qbc, qbc, qbc_len);
        js_free(cctx, qbc);
        JS_FreeValue(cctx, bc);
        JS_FreeContext(cctx);
        JS_FreeRuntime(crt);
    }

    JSRuntime *rt = JS_NewRuntime2(&exact_mf, NULL);
    CHECK(rt != NULL);
    QJS_SetImmutableSource(rt, src, src_len);
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL);

    QJSDebugHeapSnapshotOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = sizeof(opts);
    M4HeapBuf hbuf;
    JSMemoryUsage m0 = {0}, m1 = {0};

    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &m0);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    int64_t snap0 = sum_heap_snapshot_self_size(ctx, hbuf.data, hbuf.len);
    free(hbuf.data);

    JSValue lazy_root = QJS_ReadLazyBytecode(ctx, owned_qbc, qbc_len, NULL, NULL, 0);
    CHECK(!JS_IsException(lazy_root));
    JSValue res = JS_EvalFunction(ctx, lazy_root);
    CHECK(!JS_IsException(res));
    int32_t cold_cnt = 0;
    CHECK(JS_ToInt32(ctx, &cold_cnt, res) == 0 && cold_cnt == 12);
    JS_FreeValue(ctx, res);

    /* Confirm cold child closures genuinely stayed unmaterialized. */
    QJSLazyBytecodeStats lstats;
    memset(&lstats, 0, sizeof(lstats));
    QJS_GetLazyBytecodeStats(rt, &lstats);
    CHECK(lstats.funcs_total >= 14u);
    CHECK(lstats.funcs_materialized < lstats.funcs_total);

    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &m1);
    memset(&hbuf, 0, sizeof(hbuf));
    CHECK(QJS_DebugTakeHeapSnapshot(rt, ctx, &opts, m4_heap_chunk_cb, NULL, &hbuf) == 0);
    int64_t snap1 = sum_heap_snapshot_self_size(ctx, hbuf.data, hbuf.len);
    free(hbuf.data);

    int64_t snap_delta = snap1 - snap0;
    int64_t mem_used_delta =
        (m1.memory_used_size - m0.memory_used_size) - (m1.atom_size - m0.atom_size);
    int64_t malloc_delta = (m1.malloc_size - m0.malloc_size) - (m1.atom_size - m0.atom_size);
    CHECK(mem_used_delta > 65000);
    /* External 128 KiB immutable source must NOT inflate snapshot or heap accounting. */
    CHECK(snap_delta < 120000);
    CHECK(snap_delta * 100 >= mem_used_delta * 75);
    CHECK(snap_delta * 100 <= mem_used_delta * 130);
    CHECK(snap_delta * 100 >= malloc_delta * 75);
    CHECK(snap_delta * 100 <= malloc_delta * 130);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    free(owned_qbc);
    free(src);
    free(pad);
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--bench-latency") == 0) {
        bench_pause_latency();
        return 0;
    }
    test_context_lifecycle();
    test_cross_thread_and_turbo_options();
    test_exception_semantics();
    test_eval_in_frame();
    test_debugger_statement();
    test_breakpoints_stepping_async_json();
    test_audit_m1_regressions();
    test_m4_profiler_and_heap_snapshot();
    test_m4_shared_source_heap_snapshot();
    test_retained_script_context_lifetime();
    test_turbo_fastpath_attach_detach_matrix();
    test_heap_snapshot_memory_conservation();
    test_wave_f4_pending_await_heap_snapshot();
    test_heap_snapshot_four_class_ledger_and_abort();
    test_terminate_from_pause_and_pending_terminate();
    test_borrowed_leaf_debugger_interrupt_and_terminate();
    test_audit_2026_12_12_global_setvar_isolation();
    test_wave_g15_deferred_free_heap_snapshot_readonly();
    test_lazy_qbc_v2_under_attached_debugger();
    test_lazy_qbc_v2_unmaterialized_heap_snapshot_conservation();
    printf("DEBUGGER_CORE_PASS\n");
    return 0;
}
