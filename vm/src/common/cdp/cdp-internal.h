/* Internal shared definitions for QuickJS-Turbo Layer 2+3 CDP library (qjs-cdp). */
#ifndef QJS_CDP_INTERNAL_H
#define QJS_CDP_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cdp-json.h"
#include "quickjs-turbo-debug.h"

#define CDP_CONSOLE_RING_CAP 256u
#define CDP_ASYNC_RING_CAP 512u
#define CDP_ASYNC_ACTIVE_MAX 64u
#define CDP_ASYNC_FRAMES_MAX 16u

typedef struct QJSCdpServer QJSCdpServer;

typedef struct CdpHandleEntry {
    uint64_t id;
    char *group;
    JSContext *ctx;
    JSValue val;
    uint8_t in_use;
} CdpHandleEntry;

typedef struct CdpConsoleEntry {
    uint8_t is_exception;
    char *type;
    double timestamp;
    JSContext *ctx;
    JSValue *args;
    uint32_t argc;
    char *stack_json; /* optional pre-serialized StackTrace object JSON */
    char *exc_json;   /* optional pre-serialized exceptionDetails JSON (for is_exception) */
} CdpConsoleEntry;

typedef struct CdpSavedFrame {
    char *function_name;
    uint32_t script_id;
    char *url;
    int line; /* 0-based CDP lineNumber */
    int col;  /* 0-based CDP columnNumber */
} CdpSavedFrame;

typedef struct CdpAsyncEntry {
    uint64_t async_id;
    uint64_t parent_async_id;
    uintptr_t promise_key; /* opaque address key; never dereferenced */
    char *description;
    CdpSavedFrame *frames;
    uint32_t frame_count;
} CdpAsyncEntry;

typedef struct CdpConsoleRefBox {
    QJSCdpSession *session;
} CdpConsoleRefBox;

typedef struct CdpExecContext {
    uint64_t id;
    JSContext *ctx;
    uint8_t is_default;
    uint8_t reported;
} CdpExecContext;

typedef struct CdpCompiledScript {
    char script_id[32];
    JSContext *ctx;
    JSValue func_obj;
} CdpCompiledScript;

struct QJSCdpSession {
    QJSDebugScriptRegistry *script_registry;
    JSRuntime *rt;
    JSContext *ctx;
    QJSCdpSendFn send_fn;
    QJSCdpPumpFn pump_fn;
    void *opaque;

    uint8_t attached;
    uint8_t client_connected;
    uint8_t runtime_enabled;
    uint8_t debugger_enabled;
    uint8_t console_enabled;
    uint8_t user_skip_all_pauses;
    uint8_t break_on_start;
    uint8_t waiting_for_debugger;
    uint8_t is_paused;
    uint8_t resume_requested;
    QJSDebugResumeAction resume_action;

    uint32_t async_stack_depth;
    uint32_t next_exception_id;
    uint64_t execution_context_id;

    /* Live JSContext -> CDP ExecutionContextId table (multi-Realm support). */
    uint64_t next_exec_ctx_id;
    CdpExecContext *exec_ctxs;
    uint32_t exec_ctx_len;
    uint32_t exec_ctx_cap;

    /* Persisted compiled scripts from Runtime.compileScript(persistScript: true). */
    uint64_t next_compiled_script_id;
    CdpCompiledScript *compiled_scripts;
    uint32_t compiled_script_len;
    uint32_t compiled_script_cap;

    /* Strong-rooted RemoteObject handle table with free-slot reuse. */
    uint64_t next_handle_id;
    CdpHandleEntry *handles;
    uint32_t handle_cap;
    uint32_t live_handle_count;

    /* 256-entry ring buffer for Console API & exceptionThrown replay/discard. */
    CdpConsoleEntry console_ring[CDP_CONSOLE_RING_CAP];
    uint32_t console_ring_head;
    uint32_t console_ring_count;

    /* Bounded async stack ring cache (Promise creation -> reaction). */
    CdpAsyncEntry async_ring[CDP_ASYNC_RING_CAP];
    uint32_t async_ring_next;
    uint64_t next_async_id;
    uint64_t active_async_stack[CDP_ASYNC_ACTIVE_MAX];
    uint32_t active_async_depth;

    /* Console wrapper lifetime indirection (avoids UAF if session destroyed before ctx). */
    CdpConsoleRefBox *console_ref_box;
    uint8_t console_hooks_installed;

    /* M4 CPU Profiler & HeapProfiler state (owned by cdp-profiler.c). */
    struct CdpProfilerState *profiler;
    uint8_t heap_profiler_enabled;

    /* Embedder lifecycle & resource-governance hooks (used by both serverless
     * embedders linking qjs-cdp-core and the built-in Layer 3 server). */
    QJSCdpEmbedderHooks embedder_hooks;
    void *embedder_opaque;
    uint8_t has_embedder_hooks;
    uint8_t output_aborted;

    /* Optional owning Layer 3 dev server (NULL for standalone Layer 2 sessions). */
    QJSCdpServer *server;
};

/* Utility helpers */
char *cdp_strdup(const char *s);
char *cdp_strdup_len(const char *s, size_t n);
double cdp_now_epoch_ms(void);
uint64_t cdp_monotonic_us(void);
void cdp_send_buf(QJSCdpSession *s, const CdpStrBuf *sb);
void cdp_send_event(QJSCdpSession *s, const char *method, const char *params_json,
                    size_t params_len);
void cdp_send_event_sb(QJSCdpSession *s, const char *method, const CdpStrBuf *sb);
void cdp_send_result(QJSCdpSession *s, const CdpJsonVal *id_val, const char *result_json,
                     size_t result_len);
void cdp_send_result_sb(QJSCdpSession *s, const CdpJsonVal *id_val, const CdpStrBuf *sb);
void cdp_send_error(QJSCdpSession *s, const CdpJsonVal *id_val, int code, const char *msg);
uint64_t cdp_find_context_id(const QJSCdpSession *s, JSContext *ctx);

/* Embedder hook dispatch helpers (zero dependency on Layer 3 cdp-server.c). */
void cdp_notify_signal_update(QJSCdpSession *s, QJSDebugSignal *new_sig);
void cdp_notify_sampling(QJSCdpSession *s, int active, uint32_t interval_us);
void cdp_notify_pause_state(QJSCdpSession *s, int is_paused);

/* M4 Profiler & HeapProfiler domains (cdp-profiler.c) */
void cdp_profiler_init(QJSCdpSession *s);
void cdp_profiler_reset(QJSCdpSession *s);
void cdp_profiler_free(QJSCdpSession *s);
void cdp_on_sample(JSContext *ctx, void *opaque);
int cdp_dispatch_profiler(QJSCdpSession *s, const char *method, const CdpJsonVal *id_val,
                          const CdpJsonVal *params);
int cdp_dispatch_heap_profiler(QJSCdpSession *s, const char *method, const CdpJsonVal *id_val,
                               const CdpJsonVal *params);

/* Handle table management (cdp-remote-object.c) */
int cdp_handle_create(QJSCdpSession *s, JSContext *ctx, JSValueConst val, const char *group,
                      char *out_id, size_t out_cap);
CdpHandleEntry *cdp_handle_find(QJSCdpSession *s, const char *object_id);
int cdp_handle_release(QJSCdpSession *s, const char *object_id);
void cdp_handle_release_group(QJSCdpSession *s, const char *group);
void cdp_handle_release_context(QJSCdpSession *s, JSContext *ctx);
void cdp_handle_release_all(QJSCdpSession *s);

/* RemoteObject, CallArgument, getProperties, exceptionDetails (cdp-remote-object.c) */
int cdp_write_remote_object(CdpStrBuf *sb, QJSCdpSession *s, JSContext *ctx, JSValueConst val,
                            const char *group, int return_by_value, int generate_preview);
int cdp_parse_call_argument(QJSCdpSession *s, JSContext *ctx, const CdpJsonVal *arg_obj,
                            JSValue *out_val);
int cdp_build_get_properties_result(CdpStrBuf *sb, QJSCdpSession *s, const CdpJsonVal *params,
                                    char *err_buf, size_t err_cap);
void cdp_write_stack_trace_current(CdpStrBuf *sb, QJSCdpSession *s, int skip_native_top);
void cdp_write_async_stack_trace(CdpStrBuf *sb, QJSCdpSession *s, uint64_t async_id,
                                 uint32_t max_depth);
void cdp_write_exception_details(CdpStrBuf *sb, QJSCdpSession *s, JSContext *ctx, JSValueConst exc,
                                 const char *text_prefix, const QJSDebugLocation *opt_loc);
void cdp_format_console_arg_text(CdpStrBuf *sb, JSContext *ctx, JSValueConst val);

#endif /* QJS_CDP_INTERNAL_H */
