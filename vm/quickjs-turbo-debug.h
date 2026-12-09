/* Public dev debugger & CDP API for QuickJS-Turbo.
 * Safe to include from both C11 and C++11 consumers.
 * Upstream quickjs.h remains unmodified and ABI-compatible.
 *
 * Layer 1 symbols (Engine Debug Core in libqjs) use JS_EXTERN.
 * Layer 2/3 symbols (optional static lib qjs-cdp) use QJS_CDP_EXTERN so
 * BUILD_SHARED_LIBS=ON builds never tag static CDP functions as dllimport.
 *
 * Non-CMake consumers linking a QJS_DEBUGGER=ON build must compile with
 * -DQJS_DEBUGGER=1 so the Layer 1/2/3 declarations below are exposed
 * (CMake consumers linking quickjs-turbo::qjs inherit QJS_DEBUGGER automatically).
 */
#ifndef QUICKJS_TURBO_DEBUG_H
#define QUICKJS_TURBO_DEBUG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QJS_DEBUG_API_VERSION 1u

#ifndef QJS_CDP_EXTERN
#if defined(_WIN32)
#define QJS_CDP_EXTERN
#elif defined(__GNUC__) || defined(__clang__)
#define QJS_CDP_EXTERN __attribute__((visibility("default")))
#else
#define QJS_CDP_EXTERN
#endif
#endif

typedef enum QJSDebugPauseReason {
    QJS_DEBUG_PAUSE_NONE = 0,
    QJS_DEBUG_PAUSE_BREAKPOINT = 1,
    QJS_DEBUG_PAUSE_STEP = 2,
    QJS_DEBUG_PAUSE_DEBUGGER_STMT = 3,
    QJS_DEBUG_PAUSE_EXCEPTION = 4,
    QJS_DEBUG_PAUSE_PROMISE_REJECTION = 5,
    QJS_DEBUG_PAUSE_REQUEST = 6,
} QJSDebugPauseReason;

typedef enum QJSDebugResumeAction {
    QJS_DEBUG_RESUME_CONTINUE = 0,
    QJS_DEBUG_RESUME_STEP_INTO = 1,
    QJS_DEBUG_RESUME_STEP_OVER = 2,
    QJS_DEBUG_RESUME_STEP_OUT = 3,
    QJS_DEBUG_RESUME_TERMINATE = 4, /* exit pause into zero-allocation, zero-callback hard unwind */
} QJSDebugResumeAction;

typedef enum QJSDebugPauseOnExceptions {
    QJS_DEBUG_PAUSE_EXC_NONE = 0,
    QJS_DEBUG_PAUSE_EXC_UNCAUGHT = 1,
    QJS_DEBUG_PAUSE_EXC_ALL = 2,
} QJSDebugPauseOnExceptions;

typedef enum QJSDebugScopeType {
    QJS_DEBUG_SCOPE_LOCAL = 0,
    QJS_DEBUG_SCOPE_CLOSURE = 1,
    QJS_DEBUG_SCOPE_BLOCK = 2,
    QJS_DEBUG_SCOPE_CATCH = 3,
    QJS_DEBUG_SCOPE_GLOBAL = 4,
} QJSDebugScopeType;

/* Opaque cross-thread reference-counted signal block.
 * Contains no JSRuntime or JSContext pointers; safe to signal from any thread
 * and release even after detach or JS_FreeRuntime. */
typedef struct QJSDebugSignal QJSDebugSignal;

typedef struct QJSDebugScriptInfo {
    uint32_t script_id;
    JSContext *ctx;
    const char *url;          /* canonical URL (file:// or sourceURL or raw filename) */
    const char *raw_filename; /* original filename passed to JS_Eval / module loader */
    const char *source;       /* UTF-8 source buffer (owned by session) */
    size_t source_len;
    const char *source_map_url; /* optional //# sourceMappingURL= value or "" */
    char hash[17];              /* 64-bit hex content hash */
    int start_line;             /* 1-based */
    int start_col;              /* 1-based */
    int end_line;               /* 1-based */
    int end_col;                /* 1-based */
    uint8_t is_module;
    uint8_t has_source_url;
} QJSDebugScriptInfo;

typedef struct QJSDebugLocation {
    uint32_t script_id;
    int line;           /* 1-based */
    int col;            /* 1-based */
    uint32_t pc_offset; /* bytecode instruction start offset */
} QJSDebugLocation;

typedef struct QJSDebugBreakpointSpec {
    uint32_t script_id;      /* non-zero: bind by script_id; 0: bind by url/regex/hash */
    const char *url;         /* exact match on canonical url or raw_filename */
    const char *url_regex;   /* regex matched via libregexp (QJS_DebugRegexMatch) */
    const char *script_hash; /* 16-hex script hash */
    int line;                /* 1-based requested line */
    int col;                 /* 1-based requested column (<= 0 means any column on line) */
    const char *condition;   /* optional JS expression evaluated in paused frame */
} QJSDebugBreakpointSpec;

typedef struct QJSDebugFrameInfo {
    uint32_t frame_index;      /* 0 = innermost */
    uint32_t script_id;        /* 0 if native / unregistered */
    const char *function_name; /* UTF-8 name ("" for anonymous); valid during pause callback */
    int line;                  /* 1-based */
    int col;                   /* 1-based */
    uint32_t pc_offset;        /* instruction start PC */
    JSValueConst this_obj;     /* borrowed during pause callback */
    uint8_t is_strict;
    uint8_t is_async;
    uint8_t is_generator;
    uint8_t is_bytecode;
    uint8_t is_readonly_args; /* 1 if hot-attached frame with read-only borrowed args */
} QJSDebugFrameInfo;

typedef struct QJSDebugScopeInfo {
    QJSDebugScopeType type;
    int scope_number; /* index passed to QJS_DebugSetFrameVar */
    const char *name; /* optional scope label */
    JSValue object;   /* JS object holding scope bindings; caller must JS_FreeValue */
} QJSDebugScopeInfo;

typedef struct QJSDebugPauseInfo {
    uint64_t session_id;
    QJSDebugPauseReason reason;
    QJSDebugLocation location;
    uint32_t hit_breakpoint_id; /* non-zero when reason == BREAKPOINT */
    JSValueConst exception;     /* borrowed when reason == EXCEPTION / PROMISE_REJECTION */
    JSValueConst return_value;  /* borrowed when reason == STEP after STEP_OUT return */
    uint8_t is_uncaught;        /* 1 for uncaught exception / unhandled rejection */
    uint8_t has_return_value;
} QJSDebugPauseInfo;

typedef struct QJSDebugEvalResult {
    JSValue value;     /* valid when threw == 0; caller must JS_FreeValue */
    JSValue exception; /* valid when threw == 1; caller must JS_FreeValue */
    int threw;         /* 0 = ok; 1 = JS exception; < 0 = invalid frame / internal error */
} QJSDebugEvalResult;

typedef QJSDebugResumeAction (*QJSDebugPauseCallback)(JSContext *ctx, const QJSDebugPauseInfo *info,
                                                      void *opaque);
typedef void (*QJSDebugScriptParsedCallback)(JSContext *ctx, const QJSDebugScriptInfo *info,
                                             void *opaque);
typedef void (*QJSDebugContextCreatedCallback)(JSContext *ctx, void *opaque);
typedef void (*QJSDebugContextDestroyedCallback)(JSContext *ctx, void *opaque);
typedef void (*QJSDebugPromiseRejectionCallback)(JSContext *ctx, JSValueConst promise,
                                                 JSValueConst reason, bool is_handled,
                                                 void *opaque);
typedef void (*QJSDebugShutdownCallback)(JSRuntime *rt, void *opaque);
typedef void (*QJSDebugRuntimeCleanupCallback)(JSRuntime *rt, void *opaque);
typedef void (*QJSDebugInterruptCallback)(JSContext *ctx, void *opaque);
typedef void (*QJSDebugSampleCallback)(JSContext *ctx, void *opaque);
typedef int (*QJSDebugWriteFn)(const char *data, size_t len, void *opaque);

typedef struct QJSDebugCallbacks {
    uint32_t struct_size;
    QJSDebugPauseCallback on_pause;
    QJSDebugScriptParsedCallback on_script_parsed;
    QJSDebugContextDestroyedCallback on_context_destroyed;
    QJSDebugPromiseRejectionCallback on_promise_rejection;
    QJSDebugShutdownCallback on_shutdown;
    QJSDebugSampleCallback on_sample;
} QJSDebugCallbacks;

/* Always linkable: returns 1 if compiled with QJS_DEBUGGER=ON, 0 otherwise. */
JS_EXTERN int QJS_DebugIsSupported(void);

#ifdef QJS_DEBUGGER

/* Session lifecycle (engine thread only). */
JS_EXTERN int QJS_DebugAttach(JSRuntime *rt, JSContext *primary_ctx, const QJSDebugCallbacks *cbs,
                              void *opaque);
JS_EXTERN void QJS_DebugDetach(JSRuntime *rt);
JS_EXTERN int QJS_DebugIsAttached(JSRuntime *rt);
JS_EXTERN uint64_t QJS_DebugGetSessionId(JSRuntime *rt);
JS_EXTERN void QJS_DebugReleaseContextRoots(JSRuntime *rt, JSContext *ctx);

/* Cross-thread reference-counted signal handles. */
JS_EXTERN QJSDebugSignal *QJS_DebugAcquireSignal(JSRuntime *rt);
JS_EXTERN void QJS_DebugReleaseSignal(QJSDebugSignal *sig);
JS_EXTERN int QJS_DebugSignalPause(QJSDebugSignal *sig);
JS_EXTERN int QJS_DebugSignalAbortEval(QJSDebugSignal *sig);
JS_EXTERN int QJS_DebugSignalSample(QJSDebugSignal *sig);

/* Pause & exception policy (engine thread only). */
JS_EXTERN void QJS_DebugSetSkipAllPauses(JSRuntime *rt, int skip);
JS_EXTERN int QJS_DebugGetSkipAllPauses(JSRuntime *rt);
JS_EXTERN void QJS_DebugSetBreakpointsActive(JSRuntime *rt, int active);
JS_EXTERN int QJS_DebugGetBreakpointsActive(JSRuntime *rt);
JS_EXTERN void QJS_DebugSetPauseOnExceptions(JSRuntime *rt, QJSDebugPauseOnExceptions mode);
JS_EXTERN QJSDebugPauseOnExceptions QJS_DebugGetPauseOnExceptions(JSRuntime *rt);

/* Native-speed vs debug-interpreter execution toggle (engine thread only).
 * QJS_DebugAttach enables debug_interp by default (1) for breakpoints/stepping.
 * Disabling debug_interp (0) restores native VM FRAME_STATE(rt) so CPU profiling
 * and heap inspection run without deoptimizing JS execution. */
JS_EXTERN void QJS_DebugSetDebugInterpEnabled(JSRuntime *rt, int enabled);
JS_EXTERN int QJS_DebugGetDebugInterpEnabled(JSRuntime *rt);

/* Safepoint CPU stack capture (works on native VM and debug-interpreter frames).
 * Writes frames innermost-first (out_frames[0] = top of stack). */
typedef struct QJSDebugSampleFrame {
    uint32_t script_id;      /* 0 if native or compiled before attach */
    int line;                /* 1-based current PC line; 0 if unavailable */
    int col;                 /* 1-based current PC column; 0 if unavailable */
    int func_line;           /* 1-based function start line; 0 if unavailable */
    int func_col;            /* 1-based function start column; 0 if unavailable */
    char function_name[128]; /* UTF-8 function name ("" for anonymous) */
    char url[256];           /* canonical script URL or filename */
} QJSDebugSampleFrame;

JS_EXTERN int QJS_DebugCaptureSampleStack(JSRuntime *rt, QJSDebugSampleFrame *out_frames,
                                          uint32_t max_frames, uint32_t *out_count);

/* Read-only streaming V8 .heapsnapshot capture & stable heap object IDs.
 * Strictly read-only on rt->gc_obj_list and safe with Hybrid GC boundaries. */
typedef struct QJSDebugSnapshotAllocator {
    void *(*malloc_fn)(void *opaque, size_t size);
    void *(*calloc_fn)(void *opaque, size_t count, size_t elem_size);
    int (*try_expand_in_place_fn)(void *opaque, void *ptr, size_t old_size, size_t new_size);
    void (*free_fn)(void *opaque, void *ptr, size_t size);
    void *opaque;
} QJSDebugSnapshotAllocator;

typedef int (*QJSDebugSnapshotAbortCheckFn)(void *opaque);

typedef struct QJSDebugHeapSnapshotOptions {
    uint32_t struct_size;
    uint8_t report_progress;
    uint8_t treat_global_objects_as_roots;
    uint8_t capture_numeric_value;
    size_t max_native_bytes;                    /* 0 = unlimited; > 0 = hard live C-heap cap */
    const QJSDebugSnapshotAllocator *allocator; /* NULL uses default C-heap allocator */
    QJSDebugSnapshotAbortCheckFn should_abort;  /* optional abort poll callback */
    void *abort_opaque;                         /* opaque passed to should_abort */
} QJSDebugHeapSnapshotOptions;

typedef int (*QJSDebugHeapChunkFn)(const char *chunk, size_t len, void *opaque);
typedef void (*QJSDebugHeapProgressFn)(uint32_t done, uint32_t total, int finished, void *opaque);

JS_EXTERN int QJS_DebugTakeHeapSnapshot(JSRuntime *rt, JSContext *ctx,
                                        const QJSDebugHeapSnapshotOptions *opts,
                                        QJSDebugHeapChunkFn chunk_fn,
                                        QJSDebugHeapProgressFn progress_fn, void *opaque);
JS_EXTERN int QJS_DebugGetHeapObjectId(JSRuntime *rt, JSValueConst val, uint64_t *out_id);
JS_EXTERN int QJS_DebugGetHeapObjectById(JSRuntime *rt, JSContext *ctx, uint64_t heap_id,
                                         JSValue *out_val);
JS_EXTERN int QJS_DebugGetHeapSnapshotMemoryStats(JSRuntime *rt, size_t *out_last_peak_bytes,
                                                  size_t *out_persistent_id_bytes);

/* Pending debugger terminate control (Layer 1, engine thread). */
JS_EXTERN void QJS_DebugRequestTerminate(JSRuntime *rt);
JS_EXTERN int QJS_DebugCheckAndThrowPendingTerminate(JSContext *ctx, JSValue *inout_val);
JS_EXTERN void QJS_DebugClearPendingTerminate(JSRuntime *rt);

/* Breakpoints (engine thread only).
 * Both QJS_DebugSetBreakpoint and QJS_DebugGetPossibleBreakpoints write at most
 * max_locs entries into out_locs while setting *out_loc_count / *out_count to the
 * total number of matching locations (callers must iterate min(total, max_locs)). */
JS_EXTERN int QJS_DebugSetBreakpoint(JSRuntime *rt, const QJSDebugBreakpointSpec *spec,
                                     uint32_t *out_bp_id, QJSDebugLocation *out_locs,
                                     uint32_t max_locs, uint32_t *out_loc_count);
JS_EXTERN int QJS_DebugRemoveBreakpoint(JSRuntime *rt, uint32_t bp_id);
JS_EXTERN int QJS_DebugGetPossibleBreakpoints(JSRuntime *rt, uint32_t script_id, int start_line,
                                              int start_col, int end_line, int end_col,
                                              QJSDebugLocation *out_locs, uint32_t max_locs,
                                              uint32_t *out_count);

/* Retain source and bytecode locations across debugger sessions. Release the
 * returned reference on the engine thread. It does not keep the runtime alive. */
typedef struct QJSDebugScriptRegistry QJSDebugScriptRegistry;
JS_EXTERN QJSDebugScriptRegistry *QJS_DebugRetainScripts(JSRuntime *rt);
JS_EXTERN void QJS_DebugReleaseScripts(QJSDebugScriptRegistry *registry);
/* Script registry queries (engine thread only). */
JS_EXTERN uint32_t QJS_DebugGetScriptCount(JSRuntime *rt);
JS_EXTERN uint32_t QJS_DebugGetScriptIdAt(JSRuntime *rt, uint32_t index);
JS_EXTERN int QJS_DebugGetScriptInfo(JSRuntime *rt, uint32_t script_id,
                                     QJSDebugScriptInfo *out_info);

/* Call stack, scopes, variable writeback & frame eval (engine thread, while paused).
 * - QJS_DebugGetFrameInfo reports is_readonly_args=1 for any frame lacking positive debug-frame
 *   ownership proof (e.g. frames already active before hot-attach).
 * - QJS_DebugSetFrameVar rejects uninitialized (TDZ) and const bindings (returns -1) across
 *   Block, Local, and Closure scopes, and operates in the target frame's Realm for Global scope.
 * - QJS_DebugEvalInFrame compiles and executes in the target frame's Realm, isolating both the
 *   caller context and target Realm error backtraces as well as the pending exception. */
JS_EXTERN uint32_t QJS_DebugGetStackDepth(JSRuntime *rt);
JS_EXTERN int QJS_DebugGetFrameInfo(JSRuntime *rt, uint32_t frame_idx, QJSDebugFrameInfo *out_info);
JS_EXTERN int QJS_DebugGetFrameScopes(JSContext *ctx, uint32_t frame_idx,
                                      QJSDebugScopeInfo *out_scopes, uint32_t max_scopes,
                                      uint32_t *out_count);
JS_EXTERN int QJS_DebugSetFrameVar(JSContext *ctx, uint32_t frame_idx, int scope_number,
                                   const char *var_name, JSValueConst new_val);
JS_EXTERN int QJS_DebugEvalInFrame(JSContext *ctx, uint32_t frame_idx, const char *expr,
                                   size_t expr_len, QJSDebugEvalResult *out_res);

/* Helpers shared by Layer 1 and Layer 2/3 (zero JS heap allocation for regex). */
JS_EXTERN int QJS_DebugRegexMatch(JSContext *ctx, const char *pattern, const char *text);
JS_EXTERN int QJS_DebugWriteJsonString(JSContext *ctx, JSValueConst val, QJSDebugWriteFn write_fn,
                                       void *opaque);
JS_EXTERN size_t QJS_DebugCanonicalizeUrl(const char *filename, char *out_buf, size_t out_cap);

/* Read-only collection & Proxy inspection (zero JS side effects / zero trap invocations). */
typedef struct QJSDebugCollectionEntry {
    JSValue key;   /* caller must JS_FreeValue (JS_UNDEFINED for Set) */
    JSValue value; /* caller must JS_FreeValue */
} QJSDebugCollectionEntry;

JS_EXTERN int QJS_DebugGetCollectionEntries(JSContext *ctx, JSValueConst val,
                                            QJSDebugCollectionEntry *out_entries,
                                            uint32_t max_entries, uint32_t *out_count,
                                            uint32_t *out_total_count);
JS_EXTERN int QJS_DebugGetProxyInfo(JSContext *ctx, JSValueConst val, JSValue *out_target,
                                    JSValue *out_handler, int *out_is_revoked);

/* Chained Promise hook for async call stack tracking (preserves host JS_SetPromiseHook). */
JS_EXTERN int QJS_DebugSetPromiseHook(JSRuntime *rt, JSPromiseHook *hook, void *opaque);

/* Live Context enumeration, creation notification & Runtime-bound server teardown fallback. */
JS_EXTERN int QJS_DebugGetContexts(JSRuntime *rt, JSContext **out_ctxs, uint32_t max_ctxs,
                                   uint32_t *out_count);
JS_EXTERN int QJS_DebugSetContextCreatedCallback(JSRuntime *rt, QJSDebugContextCreatedCallback cb,
                                                 void *opaque);
JS_EXTERN int QJS_DebugAddContextDestroyedCallback(JSRuntime *rt,
                                                   QJSDebugContextDestroyedCallback cb,
                                                   void *opaque);
JS_EXTERN int QJS_DebugRemoveContextDestroyedCallback(JSRuntime *rt,
                                                      QJSDebugContextDestroyedCallback cb,
                                                      void *opaque);
JS_EXTERN int QJS_DebugSetRuntimeCleanup(JSRuntime *rt, JSContext *primary_ctx,
                                         QJSDebugRuntimeCleanupCallback cb, void *opaque);
JS_EXTERN int QJS_DebugSetInterruptCallback(JSRuntime *rt, QJSDebugInterruptCallback cb,
                                            void *opaque);
JS_EXTERN int QJS_DebugClearInterruptCallbackIfOwner(JSRuntime *rt, QJSDebugInterruptCallback cb,
                                                     void *opaque);
JS_EXTERN void QJS_DebugSignalInterrupt(JSRuntime *rt);

/* Isolated global eval / function call with dual-exception & backtrace preservation. */
JS_EXTERN int QJS_DebugEvalIsolated(JSContext *ctx, const char *expr, size_t expr_len,
                                    int eval_flags, QJSDebugEvalResult *out_res);
JS_EXTERN int QJS_DebugEvalFunctionIsolated(JSContext *ctx, JSValueConst func_obj,
                                            QJSDebugEvalResult *out_res);
JS_EXTERN int QJS_DebugCallIsolated(JSContext *ctx, JSValueConst func, JSValueConst this_obj,
                                    int argc, JSValueConst *argv, QJSDebugEvalResult *out_res);
JS_EXTERN JSValue QJS_DebugParseBigInt(JSContext *ctx, const char *str, size_t len);

/* --- Layer 2: Serverless CDP Protocol Core (quickjs-turbo::qjs-cdp-core) ---
 * --- Layer 3: Built-in Dev Server (quickjs-turbo::qjs-cdp) --- */

typedef struct QJSCdpSession QJSCdpSession;

/* Transport send callback: delivers one complete UTF-8 JSON CDP message (response or event). */
typedef void (*QJSCdpSendFn)(const char *json, size_t len, void *opaque);

/* Transport pump callback invoked while paused on the JS engine thread.
 * Waits up to wait_ms for incoming messages and feeds them into QJS_CdpDispatch,
 * or calls QJS_CdpOnClientDisconnected on disconnect. Returns >= 0 normally, < 0 on close. */
typedef int (*QJSCdpPumpFn)(QJSCdpSession *session, int wait_ms, void *opaque);

/* Embedder lifecycle & resource-governance hooks (used by both Layer 3 server and
 * custom serverless embedders linking quickjs-turbo::qjs-cdp-core). */
typedef void (*QJSCdpSignalUpdateFn)(QJSDebugSignal *sig, void *opaque);
typedef void (*QJSCdpSamplingFn)(int active, uint32_t interval_us, void *opaque);
typedef void (*QJSCdpPauseStateFn)(QJSCdpSession *session, int is_paused, void *opaque);

typedef struct QJSCdpEmbedderHooks {
    uint32_t struct_size;
    QJSCdpSignalUpdateFn on_signal_update;
    QJSCdpSamplingFn on_sampling_change;
    QJSCdpPauseStateFn on_pause_state_change;
    QJSDebugSnapshotAbortCheckFn should_abort_snapshot;
    size_t max_snapshot_native_bytes;                    /* 0 = unlimited; > 0 = hard C-heap cap */
    const QJSDebugSnapshotAllocator *snapshot_allocator; /* NULL uses default allocator */
} QJSCdpEmbedderHooks;

#define QJS_CDP_CONSOLE_WRAP_EXISTING (1u << 0)
#define QJS_CDP_CONSOLE_INSTALL_MISSING (1u << 1)
#define QJS_CDP_CONSOLE_DEFAULT (QJS_CDP_CONSOLE_WRAP_EXISTING | QJS_CDP_CONSOLE_INSTALL_MISSING)

typedef struct QJSCdpServerOptions {
    uint32_t struct_size;
    const char *host;           /* default "127.0.0.1"; "localhost" dual-binds IPv4+IPv6 */
    uint16_t port;              /* default 9229; 0 = ephemeral OS port */
    int break_on_start;         /* non-zero: wait for attach + pause on first statement */
    int wait_for_disconnect;    /* non-zero: keep idle loop alive until client disconnects */
    int silent_banner;          /* non-zero: suppress stderr "Debugger listening on ..." banner */
    uint32_t console_flags;     /* QJS_CDP_CONSOLE_* (0 = do not install console hooks) */
    const char *target_title;   /* optional /json/list title (default "quickjs-turbo") */
    const char *target_url;     /* optional /json/list url (default "") */
    uint32_t shutdown_drain_ms; /* graceful outbox drain grace period (default 350 ms) */
} QJSCdpServerOptions;

/* Layer 2: Transport-agnostic CDP Protocol Session. */
QJS_CDP_EXTERN QJSCdpSession *QJS_CdpCreate(JSContext *ctx, QJSCdpSendFn send_fn,
                                            QJSCdpPumpFn pump_fn, void *opaque);
QJS_CDP_EXTERN void *QJS_CdpGetOpaque(const QJSCdpSession *session);
QJS_CDP_EXTERN void QJS_CdpDestroy(QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpOnClientConnected(QJSCdpSession *session);
QJS_CDP_EXTERN void QJS_CdpOnClientDisconnected(QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpDispatch(QJSCdpSession *session, const char *json, size_t len);
QJS_CDP_EXTERN int QJS_CdpIsPaused(const QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpIsWaitingForDebugger(const QJSCdpSession *session);
QJS_CDP_EXTERN void QJS_CdpSetBreakOnStart(QJSCdpSession *session, int break_on_start);
QJS_CDP_EXTERN int QJS_CdpIsClientConnected(const QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpInstallConsoleHooks(QJSCdpSession *session, uint32_t flags);
QJS_CDP_EXTERN void QJS_CdpEmitConsoleAPI(QJSCdpSession *session, const char *type, int argc,
                                          JSValueConst *argv);
QJS_CDP_EXTERN QJSDebugSignal *QJS_CdpAcquireSignal(QJSCdpSession *session);
QJS_CDP_EXTERN void QJS_CdpSetEmbedderHooks(QJSCdpSession *session,
                                            const QJSCdpEmbedderHooks *hooks, void *opaque);
QJS_CDP_EXTERN void QJS_CdpAbortOutput(QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpRequestFastPause(QJSCdpSession *session);
QJS_CDP_EXTERN void QJS_CdpTerminateFromPause(QJSCdpSession *session);

/* Layer 3: Built-in Cross-Platform HTTP /json + RFC 6455 WebSocket Dev Server. */
QJS_CDP_EXTERN void QJS_CdpServerOptionsInit(QJSCdpServerOptions *opts);
QJS_CDP_EXTERN QJSCdpSession *QJS_CdpStartServer(JSContext *ctx, const QJSCdpServerOptions *opts);
QJS_CDP_EXTERN QJSCdpSession *QJS_CdpStartFromEnv(JSContext *ctx);
QJS_CDP_EXTERN uint16_t QJS_CdpGetBoundPort(const QJSCdpSession *session);
QJS_CDP_EXTERN const char *QJS_CdpGetWsUrl(const QJSCdpSession *session);
QJS_CDP_EXTERN const char *QJS_CdpGetUuid(const QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpPoll(QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpWaitForAttach(QJSCdpSession *session, int timeout_ms);
QJS_CDP_EXTERN void QJS_CdpStopServer(QJSCdpSession *session);
QJS_CDP_EXTERN intptr_t QJS_CdpGetWakeupHandle(const QJSCdpSession *session);
QJS_CDP_EXTERN int QJS_CdpShouldKeepAlive(const QJSCdpSession *session);

/* Optional quickjs-libc idle event-loop wakeup bridge (available when quickjs-libc is linked). */
typedef int (*QJSStdCdpPollFn)(void *opaque);
typedef int (*QJSStdCdpKeepAliveFn)(void *opaque);

JS_LIBC_EXTERN void js_std_set_cdp_wakeup(JSRuntime *rt, intptr_t wakeup_handle,
                                          QJSStdCdpPollFn poll_cb,
                                          QJSStdCdpKeepAliveFn keep_alive_fn, void *opaque);

#endif /* QJS_DEBUGGER */

#ifdef __cplusplus
}
#endif

#endif /* QUICKJS_TURBO_DEBUG_H */
