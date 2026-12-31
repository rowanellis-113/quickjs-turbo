/* QuickJS-Turbo Layer 1 Engine Debug Core.
 * Included at the end of overlaid quickjs.c AFTER #undef malloc/free/realloc so
 * cross-thread QJSDebugSignal and internal debugger tables use standard C heap
 * (zero perturbation to rt->malloc_state or GC thresholds).
 *
 * Strictly platform-neutral C11: no backend-specific tokens or intrinsics.
 */

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <limits.h>
#include <unistd.h>
#endif

#if !defined(__STDC_NO_ATOMICS__)
#include <stdatomic.h>
typedef _Atomic uint32_t qjs_dbg_atomic_u32;
static inline uint32_t qjs_dbg_load_relaxed(const qjs_dbg_atomic_u32 *p)
{
    return atomic_load_explicit(p, memory_order_relaxed);
}
static inline uint32_t qjs_dbg_load_acquire(const qjs_dbg_atomic_u32 *p)
{
    return atomic_load_explicit(p, memory_order_acquire);
}
static inline void qjs_dbg_store_release(qjs_dbg_atomic_u32 *p, uint32_t v)
{
    atomic_store_explicit(p, v, memory_order_release);
}
static inline uint32_t qjs_dbg_exchange_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t v)
{
    return atomic_exchange_explicit(p, v, memory_order_acq_rel);
}
static inline uint32_t qjs_dbg_fetch_add_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t d)
{
    return atomic_fetch_add_explicit(p, d, memory_order_acq_rel);
}
static inline uint32_t qjs_dbg_fetch_sub_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t d)
{
    return atomic_fetch_sub_explicit(p, d, memory_order_acq_rel);
}
#elif defined(_WIN32)
typedef volatile LONG qjs_dbg_atomic_u32;
static inline uint32_t qjs_dbg_load_relaxed(const qjs_dbg_atomic_u32 *p)
{
    return (uint32_t)InterlockedCompareExchange((LONG *)p, 0, 0);
}
static inline uint32_t qjs_dbg_load_acquire(const qjs_dbg_atomic_u32 *p)
{
    return (uint32_t)InterlockedCompareExchange((LONG *)p, 0, 0);
}
static inline void qjs_dbg_store_release(qjs_dbg_atomic_u32 *p, uint32_t v)
{
    (void)InterlockedExchange((LONG *)p, (LONG)v);
}
static inline uint32_t qjs_dbg_exchange_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t v)
{
    return (uint32_t)InterlockedExchange((LONG *)p, (LONG)v);
}
static inline uint32_t qjs_dbg_fetch_add_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t d)
{
    return (uint32_t)(InterlockedExchangeAdd((LONG *)p, (LONG)d));
}
static inline uint32_t qjs_dbg_fetch_sub_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t d)
{
    return (uint32_t)(InterlockedExchangeAdd((LONG *)p, -(LONG)d));
}
#else
typedef volatile uint32_t qjs_dbg_atomic_u32;
static inline uint32_t qjs_dbg_load_relaxed(const qjs_dbg_atomic_u32 *p)
{
    return *p;
}
static inline uint32_t qjs_dbg_load_acquire(const qjs_dbg_atomic_u32 *p)
{
    return *p;
}
static inline void qjs_dbg_store_release(qjs_dbg_atomic_u32 *p, uint32_t v)
{
    *p = v;
}
static inline uint32_t qjs_dbg_exchange_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t v)
{
    uint32_t prev = *p;
    *p = v;
    return prev;
}
static inline uint32_t qjs_dbg_fetch_add_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t d)
{
    uint32_t prev = *p;
    *p = prev + d;
    return prev;
}
static inline uint32_t qjs_dbg_fetch_sub_acq_rel(qjs_dbg_atomic_u32 *p, uint32_t d)
{
    uint32_t prev = *p;
    *p = prev - d;
    return prev;
}
#endif

struct QJSDebugSignal {
    qjs_dbg_atomic_u32 ref_count;
    qjs_dbg_atomic_u32 closed;
    qjs_dbg_atomic_u32 pause_requested;
    qjs_dbg_atomic_u32 abort_eval;
    qjs_dbg_atomic_u32 sample_requested;
    uint64_t session_id;
};

struct QJSDebugEvalGuard {
    QJSDebugEvalGuard *prev;
    QJSDebugSession *session;
};

typedef struct QJSDebugScopeEvent {
    uint32_t pc;
    int32_t scope_first;
} QJSDebugScopeEvent;

typedef struct QJSDebugFinallySite {
    uint32_t trampoline_pc;
    uint32_t rethrow_pc;
} QJSDebugFinallySite;

typedef struct QJSDebugPcBp {
    uint32_t pc;
    uint32_t bp_id; /* 0 = built-in debugger; statement */
} QJSDebugPcBp;

typedef struct QJSDebugBytecodeMeta {
    JSFunctionBytecode *b;
    uint32_t script_id;
    QJSDebugPcBp *pc_bps;
    uint32_t pc_bp_len;
    uint32_t pc_bp_cap;
    QJSDebugScopeEvent *scope_events;
    uint32_t scope_event_len;
    uint32_t scope_event_cap;
    QJSDebugFinallySite *finally_sites;
    uint32_t finally_len;
    uint32_t finally_cap;
} QJSDebugBytecodeMeta;

typedef struct QJSDebugScript {
    uint32_t script_id;
    JSContext *ctx;
    char *url;
    char *raw_filename;
    char *source;
    size_t source_len;
    char *source_map_url;
    char hash[17];
    int start_line;
    int start_col;
    int end_line;
    int end_col;
    uint8_t is_module;
    uint8_t has_source_url;
} QJSDebugScript;

typedef struct QJSDebugBreakpoint {
    uint32_t bp_id;
    uint32_t script_id;
    char *url;
    char *url_regex;
    char *script_hash;
    int line;
    int col;
    char *condition;
} QJSDebugBreakpoint;

typedef struct QJSDebugThrowEntry {
    JSStackFrame *sf;
    uint32_t stack_slot;
    uint64_t throw_seq;
    uint8_t reported;
} QJSDebugThrowEntry;

struct QJSDebugScriptRegistry {
    uint32_t refs;
    uint32_t clients;
    QJSDebugHost *host; /* Weak while retained by an inspector. */
    uint32_t pending_script_id;
    char *parsed_source_url;
    char *parsed_source_map_url;
    uint32_t *pending_dbg_pcs;
    uint32_t pending_dbg_len;
    uint32_t pending_dbg_cap;
    QJSDebugScopeEvent *pending_scopes;
    uint32_t pending_scope_len;
    uint32_t pending_scope_cap;
    int32_t dead_scope_first;
    uint8_t has_dead_scope;

    uint32_t next_script_id;
    QJSDebugScript *scripts;
    uint32_t script_len;
    uint32_t script_cap;

    QJSDebugBytecodeMeta *bc_metas;
    uint32_t bc_meta_len;
    uint32_t bc_meta_cap;
};

struct QJSDebugSession {
    uint64_t session_id;
    JSContext *primary_ctx;
    QJSDebugSignal *signal;
    uint32_t eval_ref_count;
    uint8_t detached;
    QJSDebugCallbacks cbs;
    void *opaque;
    QJSDebugContextCreatedCallback ctx_created_cb;
    void *ctx_created_opaque;
    uint8_t skip_all_pauses;
    uint8_t breakpoints_active;
    uint8_t pause_on_exceptions;
    uint8_t in_pause;
    uint32_t in_debug_eval;

    QJSDebugResumeAction step_mode;
    uint32_t step_start_depth;
    uint32_t step_start_script_id;
    int step_start_line;
    int step_start_col;
    uint8_t has_step_return_val;
    JSContext *step_return_ctx;
    JSValue step_return_val;

    uint64_t next_throw_seq;
    uint64_t active_throw_seq;
    uint8_t active_throw_reported;
    uint8_t suppress_next_throw_seq;
    uint8_t deferred_resume_throw;
    JSObject **reported_async_promises;
    uint32_t reported_async_promise_len;
    uint32_t reported_async_promise_cap;
    QJSDebugThrowEntry *throw_stack;
    uint32_t throw_stack_len;
    uint32_t throw_stack_cap;

    QJSDebugScriptRegistry *registry;
    uint32_t next_bp_id;
    QJSDebugBreakpoint *bps;
    uint32_t bp_len;
    uint32_t bp_cap;

    uint32_t paused_pc_offset;
    uint8_t has_paused_pc;
    char func_name_buf[256];
};

struct QJSDebugHeapIdEntry;
struct QjsHsBuilder;

typedef struct QJSDebugCtxDestroyedListener {
    QJSDebugContextDestroyedCallback cb;
    void *opaque;
    uint64_t seq;
} QJSDebugCtxDestroyedListener;

struct QJSDebugHost {
    QJSDebugHostHead head; /* MUST stay first for debug-hooks.h inline casts */
    uint64_t next_session_id;
    JSPromiseHook *saved_host_promise_hook;
    void *saved_host_promise_hook_opaque;
    JSPromiseHook *dbg_promise_hook;
    void *dbg_promise_hook_opaque;
    uint8_t promise_hook_chained;
    JSContext *cleanup_ctx;
    QJSDebugRuntimeCleanupCallback cleanup_cb;
    void *cleanup_opaque;
    QJSDebugCtxDestroyedListener *ctx_destroyed_listeners;
    uint32_t ctx_destroyed_len;
    uint32_t ctx_destroyed_cap;
    uint64_t ctx_destroyed_next_seq;
    uint32_t ctx_destroyed_dispatch_depth;
    QJSDebugInterruptCallback interrupt_cb;
    void *interrupt_opaque;
    qjs_dbg_atomic_u32 interrupt_pending;
    uint32_t in_interrupt_cb;
    struct QJSDebugHeapIdEntry *heap_id_entries;
    uint32_t heap_id_cap;
    uint32_t heap_id_len;
    uint32_t heap_id_tombstones;
    uint64_t next_heap_obj_id;
    size_t persistent_heap_id_bytes;
    size_t last_snapshot_peak_bytes;
    uint8_t terminate_requested;
    struct QjsHsBuilder *active_heap_builder;
};

static uint32_t qjs_debug_lookup_script_id_noalloc(JSRuntime *rt, JSFunctionBytecode *b)
{
    QJSDebugScriptRegistry *reg;
    uint32_t i;
    if (!rt || !rt->debugger || !b)
        return 0;
    reg = rt->debugger->head.scripts;
    if (!reg)
        return 0;
    for (i = 0; i < reg->bc_meta_len; i++) {
        if (reg->bc_metas[i].b == b)
            return reg->bc_metas[i].script_id;
    }
    return 0;
}

static void qjs_debug_clear_deferred_resume_throw(JSRuntime *rt)
{
    if (rt && rt->debugger && rt->debugger->head.active_session)
        rt->debugger->head.active_session->deferred_resume_throw = 0;
}

static QJSDebugHost *qjs_dbg_get_or_create_host(JSRuntime *rt);

JS_EXTERN void QJS_DebugRequestTerminate(JSRuntime *rt)
{
    QJSDebugHost *host;
    if (!rt || rt->in_free)
        return;
    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return;
    host->terminate_requested = 1;
    if (host->head.active_session && host->head.active_session->signal)
        qjs_dbg_store_release(&host->head.active_session->signal->abort_eval, 1u);
}

JS_EXTERN void QJS_DebugClearPendingTerminate(JSRuntime *rt)
{
    if (rt && rt->debugger)
        rt->debugger->terminate_requested = 0;
}

JS_EXTERN int QJS_DebugCheckAndThrowPendingTerminate(JSContext *ctx, JSValue *inout_val)
{
    JSRuntime *rt;
    if (!ctx || !ctx->rt)
        return 0;
    rt = ctx->rt;
    if (!rt->debugger || !rt->debugger->terminate_requested)
        return 0;
    rt->debugger->terminate_requested = 0;
    if (inout_val && !JS_IsException(*inout_val)) {
        JS_FreeValue(ctx, *inout_val);
        *inout_val = JS_EXCEPTION;
    }
    if (!rt->hard_unwind_active)
        qjs_hard_unwind_throw(ctx);
    return 1;
}

static void qjs_dbg_heap_ids_free(QJSDebugHost *host);

/* --- Small C-heap utilities --- */

static char *qjs_dbg_strdup_len(const char *s, size_t len)
{
    char *copy = (char *)malloc(len + 1);
    if (!copy)
        return NULL;
    if (len > 0)
        memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

static char *qjs_dbg_strdup(const char *s)
{
    if (!s)
        return NULL;
    return qjs_dbg_strdup_len(s, strlen(s));
}

static void qjs_dbg_hash_source(const char *src, size_t len, char out_hex[17])
{
    static const char hex[] = "0123456789abcdef";
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint8_t)src[i];
        h *= UINT64_C(0x100000001b3);
    }
    for (i = 0; i < 16; i++) {
        out_hex[15 - i] = hex[h & 0xFu];
        h >>= 4;
    }
    out_hex[16] = '\0';
}

static bool qjs_dbg_has_uri_scheme(const char *s)
{
    size_t i = 0;
    if (!s || !isalpha((unsigned char)s[0]))
        return false;
    for (i = 1; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == ':') {
            if (s[i + 1] == '/' && s[i + 2] == '/')
                return true;
            if (i == 4 && memcmp(s, "data:", 5) == 0)
                return true;
            return false;
        }
        if (!(isalnum(c) || c == '+' || c == '-' || c == '.'))
            return false;
    }
    return false;
}

static bool qjs_dbg_uri_needs_escape(unsigned char c)
{
    if (c <= 0x20 || c >= 0x7F)
        return true;
    switch (c) {
    case '%':
    case '#':
    case '?':
    case '<':
    case '>':
    case '"':
    case '{':
    case '}':
    case '|':
    case '^':
    case '`':
    case '[':
    case ']':
        return true;
    default:
        return false;
    }
}

static void qjs_dbg_uri_emit(char *out_buf, size_t out_cap, size_t *written, size_t *total,
                             bool *truncated, const char *data, size_t len)
{
    if (!*truncated && out_buf && *written + len < out_cap) {
        memcpy(out_buf + *written, data, len);
        *written += len;
    } else {
        *truncated = true;
    }
    *total += len;
}

static size_t qjs_dbg_encode_file_uri(const char *abs_path, char *out_buf, size_t out_cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t written = 0;
    size_t total = 0;
    bool truncated = false;
    const char *p = abs_path;

    qjs_dbg_uri_emit(out_buf, out_cap, &written, &total, &truncated, "file://", 7);
    if ((p[0] == '\\' && p[1] == '\\') || (p[0] == '/' && p[1] == '/')) {
        /* RFC 8089 UNC authority: \\server\share\file -> file://server/share/file */
        p += 2;
    } else if (p[0] != '/' && p[0] != '\\') {
        /* Drive-letter or non-slash absolute path: C:/... -> file:///C:/... */
        qjs_dbg_uri_emit(out_buf, out_cap, &written, &total, &truncated, "/", 1);
    }
    for (; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\\')
            c = '/';
        if (qjs_dbg_uri_needs_escape(c)) {
            char esc[3];
            esc[0] = '%';
            esc[1] = hex[c >> 4];
            esc[2] = hex[c & 0xFu];
            qjs_dbg_uri_emit(out_buf, out_cap, &written, &total, &truncated, esc, 3);
        } else {
            char ch = (char)c;
            qjs_dbg_uri_emit(out_buf, out_cap, &written, &total, &truncated, &ch, 1);
        }
    }
    if (out_buf && out_cap > 0)
        out_buf[written] = '\0';
    return total;
}

JS_EXTERN size_t QJS_DebugCanonicalizeUrl(const char *filename, char *out_buf, size_t out_cap)
{
    size_t len;
    if (!filename || !filename[0]) {
        if (out_buf && out_cap > 0)
            out_buf[0] = '\0';
        return 0;
    }
    if (filename[0] == '<' || qjs_dbg_has_uri_scheme(filename)) {
        len = strlen(filename);
        if (out_buf && out_cap > 0) {
            size_t n = len < out_cap - 1 ? len : out_cap - 1;
            memcpy(out_buf, filename, n);
            out_buf[n] = '\0';
        }
        return len;
    }
#if defined(_WIN32)
    {
        bool is_abs = (isalpha((unsigned char)filename[0]) && filename[1] == ':' &&
                       (filename[2] == '\\' || filename[2] == '/')) ||
                      (filename[0] == '\\' && filename[1] == '\\') || filename[0] == '/';
        DWORD attrs = GetFileAttributesA(filename);
        if (is_abs || attrs != INVALID_FILE_ATTRIBUTES) {
            char full[4096];
            DWORD n = GetFullPathNameA(filename, (DWORD)sizeof(full), full, NULL);
            if (n > 0 && n < sizeof(full)) {
                return qjs_dbg_encode_file_uri(full, out_buf, out_cap);
            }
            if (is_abs)
                return qjs_dbg_encode_file_uri(filename, out_buf, out_cap);
        }
    }
#else
    {
        char resolved[PATH_MAX];
        if (realpath(filename, resolved) != NULL) {
            return qjs_dbg_encode_file_uri(resolved, out_buf, out_cap);
        }
        if (filename[0] == '/') {
            return qjs_dbg_encode_file_uri(filename, out_buf, out_cap);
        }
    }
#endif
    len = strlen(filename);
    if (out_buf && out_cap > 0) {
        size_t n = len < out_cap - 1 ? len : out_cap - 1;
        memcpy(out_buf, filename, n);
        out_buf[n] = '\0';
    }
    return len;
}

static void qjs_debug_reset_parsed_directives(JSContext *ctx)
{
    QJSDebugScriptRegistry *registry;
    if (!ctx || !qjs_debug_script_registry(ctx->rt) || qjs_debug_in_eval(ctx->rt))
        return;
    registry = qjs_debug_script_registry(ctx->rt);
    free(registry->parsed_source_url);
    registry->parsed_source_url = NULL;
    free(registry->parsed_source_map_url);
    registry->parsed_source_map_url = NULL;
}

static void qjs_debug_on_line_comment(JSContext *ctx, const char *text, size_t len)
{
    QJSDebugScriptRegistry *registry;
    size_t p = 0;
    size_t val_start, val_end;
    char **slot = NULL;
    char *copy;

    if (!ctx || !text || len < 4 || !qjs_debug_script_registry(ctx->rt) ||
        qjs_debug_in_eval(ctx->rt))
        return;
    if (text[0] != '#' && text[0] != '@')
        return;
    p = 1;
    if (p >= len || (text[p] != ' ' && text[p] != '\t'))
        return;
    while (p < len && (text[p] == ' ' || text[p] == '\t'))
        p++;

    registry = qjs_debug_script_registry(ctx->rt);
    if (p + 10 <= len && memcmp(text + p, "sourceURL=", 10) == 0) {
        val_start = p + 10;
        slot = &registry->parsed_source_url;
    } else if (p + 17 <= len && memcmp(text + p, "sourceMappingURL=", 17) == 0) {
        val_start = p + 17;
        slot = &registry->parsed_source_map_url;
    } else {
        return;
    }

    val_end = len;
    while (val_end > val_start && (text[val_end - 1] == ' ' || text[val_end - 1] == '\t'))
        val_end--;
    if (val_end <= val_start)
        return;
    /* Directives must not contain internal whitespace (per Source Map / DevTools grammar). */
    for (p = val_start; p < val_end; p++) {
        if (text[p] == ' ' || text[p] == '\t')
            return;
    }
    copy = qjs_dbg_strdup_len(text + val_start, val_end - val_start);
    if (!copy)
        return;
    free(*slot);
    *slot = copy;
}

/* Compute 1-based (end_line, end_col) using JS line terminators (LF, CR, CRLF, U+2028, U+2029)
 * and UTF-16 code units for columns (matching JS strings and CDP protocol column units). */
static void qjs_dbg_compute_end_loc(const char *src, size_t len, int start_line, int *out_end_line,
                                    int *out_end_col)
{
    int line = start_line > 0 ? start_line : 1;
    int col = 1;
    const uint8_t *p = (const uint8_t *)src;
    const uint8_t *end = p + len;

    while (p < end) {
        uint8_t b = *p;
        if (b == '\r') {
            p++;
            if (p < end && *p == '\n')
                p++;
            line++;
            col = 1;
        } else if (b == '\n') {
            p++;
            line++;
            col = 1;
        } else if (b < 0x80) {
            p++;
            col++;
        } else {
            const uint8_t *next = p;
            uint32_t cp = utf8_decode_len(p, (size_t)(end - p), &next);
            p = (next > p) ? next : (p + 1);
            if (cp == 0x2028u || cp == 0x2029u) {
                line++;
                col = 1;
            } else {
                col += (cp > 0xFFFFu) ? 2 : 1;
            }
        }
    }
    *out_end_line = line;
    *out_end_col = col;
}

/* --- Signal lifecycle (thread-safe) --- */

static QJSDebugSignal *qjs_dbg_signal_new(uint64_t session_id)
{
    QJSDebugSignal *sig = (QJSDebugSignal *)calloc(1, sizeof(QJSDebugSignal));
    if (!sig)
        return NULL;
    qjs_dbg_store_release(&sig->ref_count, 1u);
    sig->session_id = session_id;
    return sig;
}

JS_EXTERN QJSDebugSignal *QJS_DebugAcquireSignal(JSRuntime *rt)
{
    QJSDebugHost *host;
    QJSDebugSession *s;
    if (!rt || !rt->debugger)
        return NULL;
    host = rt->debugger;
    s = host->head.active_session;
    if (!s || !s->signal)
        return NULL;
    qjs_dbg_fetch_add_acq_rel(&s->signal->ref_count, 1u);
    return s->signal;
}

JS_EXTERN void QJS_DebugReleaseSignal(QJSDebugSignal *sig)
{
    if (!sig)
        return;
    if (qjs_dbg_fetch_sub_acq_rel(&sig->ref_count, 1u) == 1u)
        free(sig);
}

JS_EXTERN int QJS_DebugSignalPause(QJSDebugSignal *sig)
{
    if (!sig)
        return -1;
    if (qjs_dbg_load_acquire(&sig->closed) != 0u)
        return 0;
    qjs_dbg_store_release(&sig->pause_requested, 1u);
    return 1;
}

JS_EXTERN int QJS_DebugSignalAbortEval(QJSDebugSignal *sig)
{
    if (!sig)
        return -1;
    if (qjs_dbg_load_acquire(&sig->closed) != 0u)
        return 0;
    qjs_dbg_store_release(&sig->abort_eval, 1u);
    return 1;
}

JS_EXTERN int QJS_DebugSignalSample(QJSDebugSignal *sig)
{
    if (!sig)
        return -1;
    if (qjs_dbg_load_acquire(&sig->closed) != 0u)
        return 0;
    qjs_dbg_store_release(&sig->sample_requested, 1u);
    return 1;
}

/* --- Session & Host memory management (engine thread only) --- */

static void qjs_dbg_clear_step_return(JSRuntime *rt, QJSDebugSession *s)
{
    if (s->has_step_return_val) {
        JS_FreeValueRT(rt, s->step_return_val);
        s->step_return_val = JS_UNDEFINED;
        s->step_return_ctx = NULL;
        s->has_step_return_val = 0;
    }
}

static void qjs_dbg_free_script_fields(QJSDebugScript *sc)
{
    free(sc->url);
    free(sc->raw_filename);
    free(sc->source);
    free(sc->source_map_url);
    memset(sc, 0, sizeof(*sc));
}

static void qjs_dbg_free_bc_meta_fields(QJSDebugBytecodeMeta *m)
{
    free(m->pc_bps);
    free(m->scope_events);
    free(m->finally_sites);
    memset(m, 0, sizeof(*m));
}

static void qjs_dbg_free_bp_fields(QJSDebugBreakpoint *bp)
{
    free(bp->url);
    free(bp->url_regex);
    free(bp->script_hash);
    free(bp->condition);
    memset(bp, 0, sizeof(*bp));
}

static QJSDebugScriptRegistry *qjs_dbg_acquire_registry(QJSDebugScriptRegistry *registry)
{
    if (!registry)
        registry = (QJSDebugScriptRegistry *)calloc(1, sizeof(*registry));
    if (registry)
        registry->refs++;
    return registry;
}

static void qjs_dbg_release_registry(QJSDebugScriptRegistry *registry)
{
    uint32_t i;
    if (!registry || --registry->refs != 0)
        return;
    for (i = 0; i < registry->script_len; i++)
        qjs_dbg_free_script_fields(&registry->scripts[i]);
    free(registry->scripts);
    for (i = 0; i < registry->bc_meta_len; i++)
        qjs_dbg_free_bc_meta_fields(&registry->bc_metas[i]);
    free(registry->bc_metas);
    free(registry->parsed_source_url);
    free(registry->parsed_source_map_url);
    free(registry->pending_dbg_pcs);
    free(registry->pending_scopes);
    free(registry);
}

static void qjs_dbg_session_destroy(JSRuntime *rt, QJSDebugSession *s)
{
    uint32_t i;
    if (!s)
        return;
    qjs_dbg_clear_step_return(rt, s);
    if (s->signal) {
        qjs_dbg_store_release(&s->signal->closed, 1u);
        QJS_DebugReleaseSignal(s->signal);
        s->signal = NULL;
    }
    qjs_dbg_release_registry(s->registry);
    for (i = 0; i < s->bp_len; i++)
        qjs_dbg_free_bp_fields(&s->bps[i]);
    free(s->bps);
    free(s->reported_async_promises);
    free(s->throw_stack);
    free(s);
}

static void qjs_dbg_session_release(JSRuntime *rt, QJSDebugSession *s)
{
    if (!s)
        return;
    if (--s->eval_ref_count == 0)
        qjs_dbg_session_destroy(rt, s);
}

static QJSDebugHost *qjs_dbg_get_or_create_host(JSRuntime *rt)
{
    QJSDebugHost *host = rt->debugger;
    if (!host) {
        host = (QJSDebugHost *)calloc(1, sizeof(QJSDebugHost));
        if (!host)
            return NULL;
        rt->debugger = host;
    }
    return host;
}

JS_EXTERN QJSDebugScriptRegistry *QJS_DebugRetainScripts(JSRuntime *rt)
{
    QJSDebugHost *host;
    QJSDebugScriptRegistry *registry;
    if (!rt || rt->in_free)
        return NULL;
    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return NULL;
    registry = qjs_dbg_acquire_registry(host->head.scripts);
    if (registry) {
        registry->clients++;
        registry->host = host;
        host->head.scripts = registry;
    }
    return registry;
}

JS_EXTERN void QJS_DebugReleaseScripts(QJSDebugScriptRegistry *registry)
{
    if (!registry)
        return;
    if (--registry->clients == 0) {
        if (registry->host && !registry->host->head.active_session)
            registry->host->head.scripts = NULL;
        registry->host = NULL;
    }
    qjs_dbg_release_registry(registry);
}

static void qjs_debug_set_saved_frame_state(JSRuntime *rt, unsigned char state)
{
    if (!rt || !rt->debugger)
        return;
    rt->debugger->head.saved_frame_state = state;
    if (!rt->debugger->head.debug_interp_enabled)
        *QJS_TURBO_FRAME_STATE_PTR(rt) = state;
}

JS_EXTERN void QJS_DebugSetDebugInterpEnabled(JSRuntime *rt, int enabled)
{
    QJSDebugHost *host;
    if (!qjs_debug_session_active(rt))
        return;
    host = rt->debugger;
    if (enabled) {
        if (!host->head.debug_interp_enabled) {
            struct list_head *el;
            host->head.saved_frame_state = *QJS_TURBO_FRAME_STATE_PTR(rt);
            *QJS_TURBO_FRAME_STATE_PTR(rt) = 2;
            host->head.debug_interp_enabled = 1;
            if (rt->current_stack_frame != NULL) {
                list_for_each(el, &rt->context_list)
                {
                    JSContext *c = list_entry(el, JSContext, link);
                    c->interrupt_counter = 0;
                }
            }
        }
    } else {
        if (host->head.debug_interp_enabled) {
            host->head.debug_interp_enabled = 0;
            *QJS_TURBO_FRAME_STATE_PTR(rt) = host->head.saved_frame_state;
#if defined(QJS_TJIT_ARCH_OK)
            qjs_turbo_sync_rt_jit(rt);
#endif
        }
    }
}

JS_EXTERN int QJS_DebugGetDebugInterpEnabled(JSRuntime *rt)
{
    if (!qjs_debug_session_active(rt))
        return 0;
    return rt->debugger->head.debug_interp_enabled ? 1 : 0;
}

JS_EXTERN int QJS_DebugAttach(JSRuntime *rt, JSContext *primary_ctx, const QJSDebugCallbacks *cbs,
                              void *opaque)
{
    QJSDebugHost *host;
    QJSDebugSession *s;
    QJSDebugSignal *sig;

    if (!rt || rt->in_free)
        return -1;
    if (cbs && cbs->struct_size != 0 && cbs->struct_size != sizeof(*cbs))
        return -1;
    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return -1;
    if (host->head.active_session != NULL)
        return -1; /* already attached */

    s = (QJSDebugSession *)calloc(1, sizeof(QJSDebugSession));
    if (!s)
        return -1;
    s->session_id = ++host->next_session_id;
    sig = qjs_dbg_signal_new(s->session_id);
    if (!sig) {
        free(s);
        return -1;
    }
    s->registry = qjs_dbg_acquire_registry(host->head.scripts);
    if (!s->registry) {
        QJS_DebugReleaseSignal(sig);
        free(s);
        return -1;
    }
    host->head.scripts = s->registry;
    s->signal = sig;
    s->primary_ctx = primary_ctx;
    s->eval_ref_count = 1;
    s->breakpoints_active = 1;
    s->step_return_val = JS_UNDEFINED;
    if (cbs)
        s->cbs = *cbs;
    s->opaque = opaque;

    host->head.saved_frame_state = *QJS_TURBO_FRAME_STATE_PTR(rt);
    host->head.debug_interp_enabled = 1;
    *QJS_TURBO_FRAME_STATE_PTR(rt) = 2;
    host->head.active_session = s;
    if (rt->current_stack_frame != NULL) {
        struct list_head *el;
        list_for_each(el, &rt->context_list)
        {
            JSContext *c = list_entry(el, JSContext, link);
            c->interrupt_counter = 0;
        }
    }
#if defined(QJS_TJIT_ARCH_OK)
    tjit_flush_pools(rt);
#endif
    return 0;
}

JS_EXTERN void QJS_DebugDetach(JSRuntime *rt)
{
    QJSDebugHost *host;
    QJSDebugSession *s;

    if (!rt || !rt->debugger)
        return;
    host = rt->debugger;
    s = host->head.active_session;
    if (!s)
        return;

    /* 1. Close cross-thread signal & abort any in-flight Watch immediately. */
    if (s->signal) {
        qjs_dbg_store_release(&s->signal->closed, 1u);
        qjs_dbg_store_release(&s->signal->abort_eval, 1u);
    }
    /* 2. Detach session from host, restore host Promise hook and FRAME_STATE(rt) immediately so
     *    subsequent JS_SetRuntimeTurboOptions calls are never clobbered when
     *    existing JS_CallInternalDebug frames unwind later. */
    if (host->promise_hook_chained) {
        rt->promise_hook = host->saved_host_promise_hook;
        rt->promise_hook_opaque = host->saved_host_promise_hook_opaque;
        host->saved_host_promise_hook = NULL;
        host->saved_host_promise_hook_opaque = NULL;
        host->dbg_promise_hook = NULL;
        host->dbg_promise_hook_opaque = NULL;
        host->promise_hook_chained = 0;
    }
    s->detached = 1;
    host->head.active_session = NULL;
    if (!s->registry->clients) {
        host->head.scripts = NULL;
    } else if (s->bp_len) {
        /* Only debugger statements belong to the bytecode across client connections. */
        QJSDebugScriptRegistry *registry = s->registry;
        for (uint32_t i = 0; i < registry->bc_meta_len; i++) {
            QJSDebugBytecodeMeta *m = &registry->bc_metas[i];
            uint32_t dst = 0;
            for (uint32_t j = 0; j < m->pc_bp_len; j++) {
                if (m->pc_bps[j].bp_id == 0)
                    m->pc_bps[dst++] = m->pc_bps[j];
            }
            m->pc_bp_len = dst;
        }
    }
    if (host->head.debug_interp_enabled) {
        host->head.debug_interp_enabled = 0;
        *QJS_TURBO_FRAME_STATE_PTR(rt) = host->head.saved_frame_state;
#if defined(QJS_TJIT_ARCH_OK)
        qjs_turbo_sync_rt_jit(rt);
#endif
    }

    /* 3. Drop persistent heap IDs (never touching rt->oom_interrupt_error) and
     *    release host's session reference; if an in-flight Watch holds a ref,
     *    destruction completes cleanly in QJS_DebugEvalInFrame's unified exit block. */
    qjs_dbg_heap_ids_free(host);
    qjs_dbg_clear_step_return(rt, s);
    qjs_dbg_session_release(rt, s);
}

JS_EXTERN int QJS_DebugIsAttached(JSRuntime *rt)
{
    return qjs_debug_session_active(rt) ? 1 : 0;
}

JS_EXTERN uint64_t QJS_DebugGetSessionId(JSRuntime *rt)
{
    if (!qjs_debug_session_active(rt))
        return 0;
    return rt->debugger->head.active_session->session_id;
}

JS_EXTERN void QJS_DebugReleaseContextRoots(JSRuntime *rt, JSContext *ctx)
{
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt))
        return;
    s = rt->debugger->head.active_session;
    if (s->has_step_return_val && (!ctx || s->step_return_ctx == ctx))
        qjs_dbg_clear_step_return(rt, s);
}

JS_EXTERN void QJS_DebugSetSkipAllPauses(JSRuntime *rt, int skip)
{
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt))
        return;
    s = rt->debugger->head.active_session;
    s->skip_all_pauses = skip ? 1 : 0;
    if (skip && s->signal)
        qjs_dbg_store_release(&s->signal->pause_requested, 0u);
}

JS_EXTERN int QJS_DebugGetSkipAllPauses(JSRuntime *rt)
{
    if (!qjs_debug_session_active(rt))
        return 0;
    return rt->debugger->head.active_session->skip_all_pauses ? 1 : 0;
}

JS_EXTERN void QJS_DebugSetBreakpointsActive(JSRuntime *rt, int active)
{
    if (!qjs_debug_session_active(rt))
        return;
    rt->debugger->head.active_session->breakpoints_active = active ? 1 : 0;
}

JS_EXTERN int QJS_DebugGetBreakpointsActive(JSRuntime *rt)
{
    if (!qjs_debug_session_active(rt))
        return 1;
    return rt->debugger->head.active_session->breakpoints_active ? 1 : 0;
}

JS_EXTERN void QJS_DebugSetPauseOnExceptions(JSRuntime *rt, QJSDebugPauseOnExceptions mode)
{
    if (!qjs_debug_session_active(rt))
        return;
    if (mode != QJS_DEBUG_PAUSE_EXC_NONE && mode != QJS_DEBUG_PAUSE_EXC_UNCAUGHT &&
        mode != QJS_DEBUG_PAUSE_EXC_ALL)
        return;
    rt->debugger->head.active_session->pause_on_exceptions = (uint8_t)mode;
}

JS_EXTERN QJSDebugPauseOnExceptions QJS_DebugGetPauseOnExceptions(JSRuntime *rt)
{
    if (!qjs_debug_session_active(rt))
        return QJS_DEBUG_PAUSE_EXC_NONE;
    return (QJSDebugPauseOnExceptions)rt->debugger->head.active_session->pause_on_exceptions;
}

/* --- Context / Runtime lifecycle & finalization hooks (3-layer destruction boundary) --- */

static void qjs_debug_on_context_created(JSContext *ctx)
{
    JSRuntime *rt;
    QJSDebugSession *s;
    if (!ctx)
        return;
    rt = ctx->rt;
    if (!qjs_debug_session_active(rt))
        return;
    s = rt->debugger->head.active_session;
    if (s->ctx_created_cb)
        s->ctx_created_cb(ctx, s->ctx_created_opaque);
}

static void qjs_dbg_remove_context_scripts(QJSDebugScriptRegistry *registry, JSContext *ctx)
{
    uint32_t i, dst;
    /* Remove scripts owned by this dying context; keep other contexts intact. */
    dst = 0;
    for (i = 0; i < registry->script_len; i++) {
        if (registry->scripts[i].ctx == ctx) {
            uint32_t dead_id = registry->scripts[i].script_id;
            uint32_t j;
            for (j = 0; j < registry->bc_meta_len; j++) {
                if (registry->bc_metas[j].script_id == dead_id)
                    registry->bc_metas[j].script_id = 0;
            }
            qjs_dbg_free_script_fields(&registry->scripts[i]);
        } else {
            if (dst != i)
                registry->scripts[dst] = registry->scripts[i];
            dst++;
        }
    }
    registry->script_len = dst;
}

static void qjs_debug_on_context_final_free(JSContext *ctx)
{
    JSRuntime *rt;
    QJSDebugSession *s;
    QJSDebugScriptRegistry *registry;

    if (!ctx)
        return;
    rt = ctx->rt;
    if (rt && rt->debugger && rt->debugger->cleanup_cb && rt->debugger->cleanup_ctx == ctx) {
        QJSDebugHost *host = rt->debugger;
        QJSDebugRuntimeCleanupCallback cb = host->cleanup_cb;
        void *opaque = host->cleanup_opaque;
        host->cleanup_cb = NULL;
        host->cleanup_ctx = NULL;
        host->cleanup_opaque = NULL;
        cb(rt, opaque);
    }
    registry = qjs_debug_script_registry(rt);
    if (registry)
        qjs_dbg_remove_context_scripts(registry, ctx);
    if (rt && rt->debugger && rt->debugger->ctx_destroyed_len > 0) {
        QJSDebugHost *host = rt->debugger;
        uint64_t max_seq = host->ctx_destroyed_next_seq;
        uint64_t last_seq = 0;
        host->ctx_destroyed_dispatch_depth++;
        for (;;) {
            QJSDebugContextDestroyedCallback cb = NULL;
            void *opaque = NULL;
            uint64_t next_seq = 0;
            uint32_t i;
            if (!rt->debugger)
                break;
            host = rt->debugger;
            for (i = 0; i < host->ctx_destroyed_len; i++) {
                QJSDebugCtxDestroyedListener *l = &host->ctx_destroyed_listeners[i];
                if (l->cb && l->seq > last_seq && l->seq <= max_seq &&
                    (next_seq == 0 || l->seq < next_seq)) {
                    next_seq = l->seq;
                    cb = l->cb;
                    opaque = l->opaque;
                }
            }
            if (!cb)
                break;
            last_seq = next_seq;
            cb(ctx, opaque);
        }
        if (rt->debugger) {
            host = rt->debugger;
            if (host->ctx_destroyed_dispatch_depth > 0)
                host->ctx_destroyed_dispatch_depth--;
            if (host->ctx_destroyed_dispatch_depth == 0) {
                uint32_t w = 0, r;
                for (r = 0; r < host->ctx_destroyed_len; r++) {
                    if (host->ctx_destroyed_listeners[r].cb) {
                        if (w != r)
                            host->ctx_destroyed_listeners[w] = host->ctx_destroyed_listeners[r];
                        w++;
                    }
                }
                host->ctx_destroyed_len = w;
            }
        }
    }
    if (!qjs_debug_session_active(rt))
        return;
    s = rt->debugger->head.active_session;
    s->eval_ref_count++;

    if (s->has_step_return_val && s->step_return_ctx == ctx)
        qjs_dbg_clear_step_return(rt, s);

    if (s->cbs.on_context_destroyed)
        s->cbs.on_context_destroyed(ctx, s->opaque);

    if (s->primary_ctx == ctx && !s->detached) {
        QJSDebugShutdownCallback shutdown_cb = s->cbs.on_shutdown;
        void *opaque = s->opaque;
        s->cbs.on_shutdown = NULL;
        if (shutdown_cb)
            shutdown_cb(rt, opaque);
        if (rt->debugger && rt->debugger->head.active_session == s)
            QJS_DebugDetach(rt);
    }

    qjs_dbg_session_release(rt, s);
}

static void qjs_debug_on_runtime_free(JSRuntime *rt)
{
    QJSDebugHost *host;
    if (!rt || !rt->debugger)
        return;
    host = rt->debugger;
    if (host->cleanup_cb) {
        QJSDebugRuntimeCleanupCallback cb = host->cleanup_cb;
        void *opaque = host->cleanup_opaque;
        host->cleanup_cb = NULL;
        host->cleanup_ctx = NULL;
        host->cleanup_opaque = NULL;
        cb(rt, opaque);
    }
    if (host->head.active_session) {
        QJSDebugSession *s = host->head.active_session;
        QJSDebugShutdownCallback shutdown_cb = s->cbs.on_shutdown;
        void *opaque = s->opaque;
        s->cbs.on_shutdown = NULL;
        s->eval_ref_count++;
        if (shutdown_cb)
            shutdown_cb(rt, opaque);
        if (host->head.active_session == s)
            QJS_DebugDetach(rt);
        qjs_dbg_session_release(rt, s);
    }
    if (host->promise_hook_chained) {
        rt->promise_hook = host->saved_host_promise_hook;
        rt->promise_hook_opaque = host->saved_host_promise_hook_opaque;
        host->promise_hook_chained = 0;
    }
    if (host->head.scripts)
        host->head.scripts->host = NULL;
    free(host->ctx_destroyed_listeners);
    host->ctx_destroyed_listeners = NULL;
    host->ctx_destroyed_len = 0;
    host->ctx_destroyed_cap = 0;
    qjs_dbg_heap_ids_free(host);
    free(host);
    rt->debugger = NULL;
}

/* --- Bytecode & Script registry helpers --- */

static QJSDebugBytecodeMeta *qjs_dbg_find_bc_meta(QJSDebugSession *s, JSFunctionBytecode *b)
{
    uint32_t i;
    if (!s || !b)
        return NULL;
    for (i = 0; i < s->registry->bc_meta_len; i++) {
        if (s->registry->bc_metas[i].b == b)
            return &s->registry->bc_metas[i];
    }
    return NULL;
}

static int qjs_dbg_scan_finally_sites(JSFunctionBytecode *b, QJSDebugBytecodeMeta *m);

static QJSDebugBytecodeMeta *qjs_dbg_ensure_bc_meta(QJSDebugSession *s, JSFunctionBytecode *b)
{
    QJSDebugBytecodeMeta *m = qjs_dbg_find_bc_meta(s, b);
    if (m || !s || !b)
        return m;
    if (s->registry->bc_meta_len == s->registry->bc_meta_cap) {
        uint32_t ncap = s->registry->bc_meta_cap ? s->registry->bc_meta_cap * 2 : 32;
        QJSDebugBytecodeMeta *nm =
            (QJSDebugBytecodeMeta *)realloc(s->registry->bc_metas, ncap * sizeof(*nm));
        if (!nm)
            return NULL;
        s->registry->bc_metas = nm;
        s->registry->bc_meta_cap = ncap;
    }
    m = &s->registry->bc_metas[s->registry->bc_meta_len++];
    memset(m, 0, sizeof(*m));
    m->b = b;
    (void)qjs_dbg_scan_finally_sites(b, m);
    return m;
}

static QJSDebugScript *qjs_dbg_find_script(QJSDebugSession *s, uint32_t script_id)
{
    uint32_t i;
    if (!s || script_id == 0)
        return NULL;
    for (i = 0; i < s->registry->script_len; i++) {
        if (s->registry->scripts[i].script_id == script_id)
            return &s->registry->scripts[i];
    }
    return NULL;
}

static int qjs_dbg_add_pc_bp(QJSDebugBytecodeMeta *m, uint32_t pc, uint32_t bp_id)
{
    uint32_t i;
    for (i = 0; i < m->pc_bp_len; i++) {
        if (m->pc_bps[i].pc == pc && m->pc_bps[i].bp_id == bp_id)
            return 0;
    }
    if (m->pc_bp_len == m->pc_bp_cap) {
        uint32_t ncap = m->pc_bp_cap ? m->pc_bp_cap * 2 : 8;
        QJSDebugPcBp *nb = (QJSDebugPcBp *)realloc(m->pc_bps, ncap * sizeof(*nb));
        if (!nb)
            return -1;
        m->pc_bps = nb;
        m->pc_bp_cap = ncap;
    }
    m->pc_bps[m->pc_bp_len].pc = pc;
    m->pc_bps[m->pc_bp_len].bp_id = bp_id;
    m->pc_bp_len++;
    return 0;
}

static int qjs_dbg_scan_finally_sites(JSFunctionBytecode *b, QJSDebugBytecodeMeta *m)
{
    uint32_t pos = 0;
    const uint8_t *buf = b->byte_code_buf;
    uint32_t len = (uint32_t)b->byte_code_len;
    if (!buf || len == 0)
        return 0;
    while (pos < len) {
        uint8_t op = buf[pos];
        uint32_t sz = (uint32_t)short_opcode_info(op).size;
        if (sz == 0)
            break;
        if (op == OP_gosub && pos + 5 < len && buf[pos + 5] == OP_throw) {
            if (m->finally_len == m->finally_cap) {
                uint32_t ncap = m->finally_cap ? m->finally_cap * 2 : 4;
                QJSDebugFinallySite *nf =
                    (QJSDebugFinallySite *)realloc(m->finally_sites, ncap * sizeof(*nf));
                if (!nf)
                    return -1;
                m->finally_sites = nf;
                m->finally_cap = ncap;
            }
            m->finally_sites[m->finally_len].trampoline_pc = pos;
            m->finally_sites[m->finally_len].rethrow_pc = pos + 5;
            m->finally_len++;
        }
        pos += sz;
    }
    return 0;
}

static bool qjs_dbg_is_finally_trampoline(const QJSDebugBytecodeMeta *m, uint32_t pc)
{
    uint32_t i;
    if (!m)
        return false;
    for (i = 0; i < m->finally_len; i++) {
        if (m->finally_sites[i].trampoline_pc == pc)
            return true;
    }
    return false;
}

static bool qjs_dbg_is_finally_rethrow(const QJSDebugBytecodeMeta *m, uint32_t pc)
{
    uint32_t i;
    if (!m)
        return false;
    for (i = 0; i < m->finally_len; i++) {
        if (m->finally_sites[i].rethrow_pc == pc)
            return true;
    }
    return false;
}

static int qjs_dbg_lookup_scope_first(const QJSDebugBytecodeMeta *m, uint32_t pc_off)
{
    uint32_t i;
    int result = -1;
    if (!m)
        return -1;
    for (i = 0; i < m->scope_event_len; i++) {
        if (m->scope_events[i].pc <= pc_off)
            result = m->scope_events[i].scope_first;
        else
            break;
    }
    return result;
}

/* --- RegExp helper (libregexp, UTF-16 code-unit aware, zero JS object allocation) --- */

static uint16_t *qjs_dbg_utf8_to_utf16(const char *s, size_t len, int *out_u16_len)
{
    uint16_t *buf = (uint16_t *)malloc((len + 1) * sizeof(uint16_t));
    const uint8_t *p = (const uint8_t *)s;
    const uint8_t *end = p + len;
    int n = 0;

    if (!buf)
        return NULL;
    while (p < end) {
        if (*p < 0x80) {
            buf[n++] = (uint16_t)*p++;
        } else {
            const uint8_t *next = p;
            uint32_t cp = utf8_decode_len(p, (size_t)(end - p), &next);
            p = (next > p) ? next : (p + 1);
            if (cp <= 0xFFFFu) {
                buf[n++] = (uint16_t)cp;
            } else {
                uint32_t u = cp - 0x10000u;
                buf[n++] = (uint16_t)(0xD800u + (u >> 10));
                buf[n++] = (uint16_t)(0xDC00u + (u & 0x3FFu));
            }
        }
    }
    *out_u16_len = n;
    return buf;
}

JS_EXTERN int QJS_DebugRegexMatch(JSContext *ctx, const char *pattern, const char *text)
{
    int bc_len = 0;
    char err_msg[128];
    uint8_t *bc_buf;
    int alloc_count;
    uint8_t *stack_cap[32];
    uint8_t **capture = stack_cap;
    size_t text_len, i;
    bool has_non_ascii = false;
    uint16_t *u16_text = NULL;
    int ret;

    if (!ctx || !pattern || !text)
        return -1;
    text_len = strlen(text);
    if (text_len > (size_t)INT_MAX)
        return -1;
    bc_buf = lre_compile(&bc_len, err_msg, (int)sizeof(err_msg), pattern, strlen(pattern), 0, ctx);
    if (!bc_buf)
        return -1;
    alloc_count = lre_get_alloc_count(bc_buf);
    if (alloc_count <= 0) {
        js_free(ctx, bc_buf);
        return -1;
    }
    if ((size_t)alloc_count > countof(stack_cap)) {
        if ((size_t)alloc_count > SIZE_MAX / sizeof(uint8_t *)) {
            js_free(ctx, bc_buf);
            return -1;
        }
        capture = (uint8_t **)malloc((size_t)alloc_count * sizeof(uint8_t *));
        if (!capture) {
            js_free(ctx, bc_buf);
            return -1;
        }
    }
    for (i = 0; i < text_len; i++) {
        if ((unsigned char)text[i] >= 0x80) {
            has_non_ascii = true;
            break;
        }
    }
    if (has_non_ascii) {
        int u16_len = 0;
        u16_text = qjs_dbg_utf8_to_utf16(text, text_len, &u16_len);
        if (!u16_text) {
            if (capture != stack_cap)
                free(capture);
            js_free(ctx, bc_buf);
            return -1;
        }
        ret = lre_exec(capture, bc_buf, (const uint8_t *)u16_text, 0, u16_len, 1, ctx);
        free(u16_text);
    } else {
        ret = lre_exec(capture, bc_buf, (const uint8_t *)text, 0, (int)text_len, 0, ctx);
    }
    if (capture != stack_cap)
        free(capture);
    js_free(ctx, bc_buf);
    if (ret > 0)
        return 1;
    if (ret == 0)
        return 0;
    return -1;
}

/* --- Breakpoint matching & resolution --- */

static bool qjs_dbg_bp_matches_script(JSContext *ctx, const QJSDebugBreakpoint *bp,
                                      const QJSDebugScript *sc)
{
    if (bp->script_id != 0)
        return bp->script_id == sc->script_id;
    if (bp->script_hash && bp->script_hash[0]) {
        if (strcmp(bp->script_hash, sc->hash) != 0)
            return false;
    }
    if (bp->url && bp->url[0]) {
        bool match_url = sc->url && strcmp(bp->url, sc->url) == 0;
        bool match_raw = sc->raw_filename && strcmp(bp->url, sc->raw_filename) == 0;
        if (!match_url && !match_raw)
            return false;
    }
    if (bp->url_regex && bp->url_regex[0]) {
        bool m1 = sc->url && QJS_DebugRegexMatch(ctx, bp->url_regex, sc->url) == 1;
        bool m2 = !m1 && sc->raw_filename &&
                  QJS_DebugRegexMatch(ctx, bp->url_regex, sc->raw_filename) == 1;
        if (!m1 && !m2)
            return false;
    }
    return true;
}

/* Resolve a requested (line, col) in script_id to the best breakable instruction PC. */
static bool qjs_dbg_resolve_bp_in_script(QJSDebugSession *s, uint32_t script_id, int req_line,
                                         int req_col, QJSDebugBytecodeMeta **out_meta,
                                         QJSDebugLocation *out_loc)
{
    uint32_t i;
    QJSDebugBytecodeMeta *best_meta = NULL;
    uint32_t best_pc = 0;
    int best_line = 0;
    int best_col = 0;
    bool found = false;

    for (i = 0; i < s->registry->bc_meta_len; i++) {
        QJSDebugBytecodeMeta *m = &s->registry->bc_metas[i];
        JSFunctionBytecode *b = m->b;
        uint32_t pos = 0;
        if (m->script_id != script_id || !b || !b->byte_code_buf || b->byte_code_len <= 0)
            continue;
        while (pos < (uint32_t)b->byte_code_len) {
            uint8_t op = b->byte_code_buf[pos];
            uint32_t sz = (uint32_t)short_opcode_info(op).size;
            int col = 1;
            int line;
            if (sz == 0)
                break;
            line = find_line_num(b->realm, b, pos, &col);
            if (line > 0) {
                bool ok =
                    (line > req_line) || (line == req_line && (req_col <= 0 || col >= req_col));
                if (ok) {
                    if (!found || line < best_line || (line == best_line && col < best_col)) {
                        found = true;
                        best_meta = m;
                        best_pc = pos;
                        best_line = line;
                        best_col = col;
                    }
                }
            }
            pos += sz;
        }
    }
    if (!found)
        return false;
    *out_meta = best_meta;
    out_loc->script_id = script_id;
    out_loc->line = best_line;
    out_loc->col = best_col;
    out_loc->pc_offset = best_pc;
    return true;
}

static void qjs_dbg_bind_bp_to_script(JSContext *ctx, QJSDebugSession *s,
                                      const QJSDebugBreakpoint *bp, const QJSDebugScript *sc,
                                      QJSDebugLocation *out_loc, bool *out_bound)
{
    QJSDebugBytecodeMeta *m = NULL;
    QJSDebugLocation loc;
    if (out_bound)
        *out_bound = false;
    if (!qjs_dbg_bp_matches_script(ctx, bp, sc))
        return;
    if (!qjs_dbg_resolve_bp_in_script(s, sc->script_id, bp->line, bp->col, &m, &loc))
        return;
    if (qjs_dbg_add_pc_bp(m, loc.pc_offset, bp->bp_id) == 0) {
        if (out_loc)
            *out_loc = loc;
        if (out_bound)
            *out_bound = true;
    }
}

JS_EXTERN int QJS_DebugSetBreakpoint(JSRuntime *rt, const QJSDebugBreakpointSpec *spec,
                                     uint32_t *out_bp_id, QJSDebugLocation *out_locs,
                                     uint32_t max_locs, uint32_t *out_loc_count)
{
    QJSDebugSession *s;
    QJSDebugBreakpoint *bp;
    uint32_t i, bound_count = 0;

    if (out_loc_count)
        *out_loc_count = 0;
    if (!qjs_debug_session_active(rt) || !spec || spec->line <= 0)
        return -1;
    s = rt->debugger->head.active_session;
    if (s->bp_len == s->bp_cap) {
        uint32_t ncap = s->bp_cap ? s->bp_cap * 2 : 8;
        QJSDebugBreakpoint *nb = (QJSDebugBreakpoint *)realloc(s->bps, ncap * sizeof(*nb));
        if (!nb)
            return -1;
        s->bps = nb;
        s->bp_cap = ncap;
    }
    bp = &s->bps[s->bp_len];
    memset(bp, 0, sizeof(*bp));
    bp->bp_id = ++s->next_bp_id;
    bp->script_id = spec->script_id;
    bp->line = spec->line;
    bp->col = spec->col;
    if (spec->url && spec->url[0]) {
        bp->url = qjs_dbg_strdup(spec->url);
        if (!bp->url)
            goto oom;
    }
    if (spec->url_regex && spec->url_regex[0]) {
        bp->url_regex = qjs_dbg_strdup(spec->url_regex);
        if (!bp->url_regex)
            goto oom;
    }
    if (spec->script_hash && spec->script_hash[0]) {
        bp->script_hash = qjs_dbg_strdup(spec->script_hash);
        if (!bp->script_hash)
            goto oom;
    }
    if (spec->condition && spec->condition[0]) {
        bp->condition = qjs_dbg_strdup(spec->condition);
        if (!bp->condition)
            goto oom;
    }
    s->bp_len++;

    for (i = 0; i < s->registry->script_len; i++) {
        QJSDebugLocation loc;
        bool bound = false;
        JSContext *match_ctx =
            s->registry->scripts[i].ctx ? s->registry->scripts[i].ctx : s->primary_ctx;
        qjs_dbg_bind_bp_to_script(match_ctx, s, bp, &s->registry->scripts[i], &loc, &bound);
        if (bound) {
            if (out_locs && bound_count < max_locs)
                out_locs[bound_count] = loc;
            bound_count++;
        }
    }
    if (out_bp_id)
        *out_bp_id = bp->bp_id;
    if (out_loc_count)
        *out_loc_count = bound_count;
    return 0;
oom:
    qjs_dbg_free_bp_fields(bp);
    return -1;
}

JS_EXTERN int QJS_DebugRemoveBreakpoint(JSRuntime *rt, uint32_t bp_id)
{
    QJSDebugSession *s;
    uint32_t i, j;
    bool found = false;

    if (!qjs_debug_session_active(rt) || bp_id == 0)
        return -1;
    s = rt->debugger->head.active_session;
    for (i = 0; i < s->bp_len; i++) {
        if (s->bps[i].bp_id == bp_id) {
            qjs_dbg_free_bp_fields(&s->bps[i]);
            if (i + 1 < s->bp_len)
                memmove(&s->bps[i], &s->bps[i + 1], (s->bp_len - i - 1) * sizeof(s->bps[0]));
            s->bp_len--;
            found = true;
            break;
        }
    }
    if (!found)
        return -1;
    for (i = 0; i < s->registry->bc_meta_len; i++) {
        QJSDebugBytecodeMeta *m = &s->registry->bc_metas[i];
        uint32_t dst = 0;
        for (j = 0; j < m->pc_bp_len; j++) {
            if (m->pc_bps[j].bp_id != bp_id) {
                if (dst != j)
                    m->pc_bps[dst] = m->pc_bps[j];
                dst++;
            }
        }
        m->pc_bp_len = dst;
    }
    return 0;
}

JS_EXTERN int QJS_DebugGetPossibleBreakpoints(JSRuntime *rt, uint32_t script_id, int start_line,
                                              int start_col, int end_line, int end_col,
                                              QJSDebugLocation *out_locs, uint32_t max_locs,
                                              uint32_t *out_count)
{
    QJSDebugSession *s;
    uint32_t i, count = 0;

    if (out_count)
        *out_count = 0;
    if (!qjs_debug_session_active(rt) || script_id == 0)
        return -1;
    s = rt->debugger->head.active_session;
    for (i = 0; i < s->registry->bc_meta_len; i++) {
        QJSDebugBytecodeMeta *m = &s->registry->bc_metas[i];
        JSFunctionBytecode *b = m->b;
        uint32_t pos = 0;
        int prev_line = -1, prev_col = -1;
        if (m->script_id != script_id || !b || !b->byte_code_buf || b->byte_code_len <= 0)
            continue;
        while (pos < (uint32_t)b->byte_code_len) {
            uint8_t op = b->byte_code_buf[pos];
            uint32_t sz = (uint32_t)short_opcode_info(op).size;
            int col = 1;
            int line;
            if (sz == 0)
                break;
            line = find_line_num(b->realm, b, pos, &col);
            if (line > 0 && (line != prev_line || col != prev_col)) {
                bool after_start = (line > start_line) ||
                                   (line == start_line && (start_col <= 0 || col >= start_col));
                bool before_end = (end_line <= 0) || (line < end_line) ||
                                  (line == end_line && (end_col <= 0 || col <= end_col));
                if (after_start && before_end) {
                    if (out_locs && count < max_locs) {
                        out_locs[count].script_id = script_id;
                        out_locs[count].line = line;
                        out_locs[count].col = col;
                        out_locs[count].pc_offset = pos;
                    }
                    count++;
                    prev_line = line;
                    prev_col = col;
                }
            }
            pos += sz;
        }
    }
    if (out_count)
        *out_count = count;
    return 0;
}

/* --- Script & Bytecode compile hooks --- */

static void qjs_debug_clear_pending_compile(JSContext *ctx)
{
    QJSDebugScriptRegistry *registry;
    if (!ctx || !qjs_debug_script_registry(ctx->rt))
        return;
    registry = qjs_debug_script_registry(ctx->rt);
    registry->pending_dbg_len = 0;
    registry->pending_scope_len = 0;
    registry->has_dead_scope = 0;
}

static void qjs_debug_record_pending_debugger_pc(JSContext *ctx, int pc)
{
    QJSDebugScriptRegistry *registry;
    if (!ctx || !qjs_debug_script_registry(ctx->rt) || qjs_debug_in_eval(ctx->rt) || pc < 0)
        return;
    registry = qjs_debug_script_registry(ctx->rt);
    if (registry->pending_dbg_len == registry->pending_dbg_cap) {
        uint32_t ncap = registry->pending_dbg_cap ? registry->pending_dbg_cap * 2 : 8;
        uint32_t *np = (uint32_t *)realloc(registry->pending_dbg_pcs, ncap * sizeof(*np));
        if (!np)
            return;
        registry->pending_dbg_pcs = np;
        registry->pending_dbg_cap = ncap;
    }
    registry->pending_dbg_pcs[registry->pending_dbg_len++] = (uint32_t)pc;
}

static void qjs_debug_record_pending_scope_event(JSContext *ctx, int pc, int scope_first)
{
    QJSDebugScriptRegistry *registry;
    if (!ctx || !qjs_debug_script_registry(ctx->rt) || qjs_debug_in_eval(ctx->rt) || pc < 0)
        return;
    registry = qjs_debug_script_registry(ctx->rt);
    if (registry->pending_scope_len > 0 &&
        registry->pending_scopes[registry->pending_scope_len - 1].pc == (uint32_t)pc) {
        registry->pending_scopes[registry->pending_scope_len - 1].scope_first =
            (int32_t)scope_first;
        return;
    }
    if (registry->pending_scope_len == registry->pending_scope_cap) {
        uint32_t ncap = registry->pending_scope_cap ? registry->pending_scope_cap * 2 : 8;
        QJSDebugScopeEvent *ne =
            (QJSDebugScopeEvent *)realloc(registry->pending_scopes, ncap * sizeof(*ne));
        if (!ne)
            return;
        registry->pending_scopes = ne;
        registry->pending_scope_cap = ncap;
    }
    registry->pending_scopes[registry->pending_scope_len].pc = (uint32_t)pc;
    registry->pending_scopes[registry->pending_scope_len].scope_first = (int32_t)scope_first;
    registry->pending_scope_len++;
}

static void qjs_debug_adjust_pending_pcs(JSContext *ctx, int pos, int delta)
{
    QJSDebugScriptRegistry *registry;
    uint32_t i;
    if (!ctx || !qjs_debug_script_registry(ctx->rt))
        return;
    registry = qjs_debug_script_registry(ctx->rt);
    for (i = 0; i < registry->pending_dbg_len; i++) {
        if ((int)registry->pending_dbg_pcs[i] > pos)
            registry->pending_dbg_pcs[i] -= (uint32_t)delta;
    }
    for (i = 0; i < registry->pending_scope_len; i++) {
        if ((int)registry->pending_scopes[i].pc > pos)
            registry->pending_scopes[i].pc -= (uint32_t)delta;
    }
}

static void qjs_dbg_on_dead_scope_change(JSContext *ctx, int scope_first)
{
    QJSDebugScriptRegistry *registry;
    if (!ctx || !qjs_debug_script_registry(ctx->rt) || qjs_debug_in_eval(ctx->rt))
        return;
    registry = qjs_debug_script_registry(ctx->rt);
    registry->dead_scope_first = (int32_t)scope_first;
    registry->has_dead_scope = 1;
}

static bool qjs_dbg_consume_dead_scope(JSContext *ctx, int *out_scope_first)
{
    QJSDebugScriptRegistry *registry;
    if (!ctx || !qjs_debug_script_registry(ctx->rt) || qjs_debug_in_eval(ctx->rt))
        return false;
    registry = qjs_debug_script_registry(ctx->rt);
    if (!registry->has_dead_scope)
        return false;
    registry->has_dead_scope = 0;
    *out_scope_first = (int)registry->dead_scope_first;
    return true;
}

static uint32_t qjs_debug_begin_script_compile(JSContext *ctx, const char *input, size_t input_len,
                                               const char *filename, int line, int flags,
                                               uint32_t *saved_pending_id)
{
    QJSDebugScriptRegistry *registry;
    QJSDebugScript *sc;
    char *source_url;
    char *source_map_url;
    char url_buf[4096];

    *saved_pending_id = 0;
    if (!ctx || !qjs_debug_script_registry(ctx->rt) || qjs_debug_in_eval(ctx->rt))
        return 0;
    registry = qjs_debug_script_registry(ctx->rt);
    *saved_pending_id = registry->pending_script_id;

    if (registry->script_len == registry->script_cap) {
        uint32_t ncap = registry->script_cap ? registry->script_cap * 2 : 16;
        QJSDebugScript *ns = (QJSDebugScript *)realloc(registry->scripts, ncap * sizeof(*ns));
        if (!ns)
            return 0;
        registry->scripts = ns;
        registry->script_cap = ncap;
    }
    sc = &registry->scripts[registry->script_len];
    memset(sc, 0, sizeof(*sc));
    sc->script_id = ++registry->next_script_id;
    sc->ctx = ctx;
    sc->raw_filename = qjs_dbg_strdup(filename ? filename : "");
    sc->source = qjs_dbg_strdup_len(input ? input : "", input_len);
    sc->source_len = input_len;
    sc->start_line = line > 0 ? line : 1;
    sc->start_col = 1;
    sc->is_module = ((flags & JS_EVAL_TYPE_MASK) == JS_EVAL_TYPE_MODULE) ? 1 : 0;

    /* Consume parser-recognized //# sourceURL & //# sourceMappingURL directives. */
    source_url = registry->parsed_source_url;
    registry->parsed_source_url = NULL;
    source_map_url = registry->parsed_source_map_url;
    registry->parsed_source_map_url = NULL;

    if (source_url) {
        sc->url = source_url;
        sc->has_source_url = 1;
    } else {
        size_t need = QJS_DebugCanonicalizeUrl(filename, url_buf, sizeof(url_buf));
        if (need < sizeof(url_buf)) {
            sc->url = qjs_dbg_strdup_len(url_buf, need);
        } else {
            char *dyn = (char *)malloc(need + 1);
            if (dyn)
                QJS_DebugCanonicalizeUrl(filename, dyn, need + 1);
            sc->url = dyn;
        }
    }
    sc->source_map_url = source_map_url ? source_map_url : qjs_dbg_strdup("");
    qjs_dbg_hash_source(input ? input : "", input_len, sc->hash);
    qjs_dbg_compute_end_loc(input ? input : "", input_len, sc->start_line, &sc->end_line,
                            &sc->end_col);

    if (!sc->raw_filename || !sc->source || !sc->url || !sc->source_map_url) {
        qjs_dbg_free_script_fields(sc);
        return 0;
    }
    registry->script_len++;
    registry->pending_script_id = sc->script_id;
    return sc->script_id;
}

static void qjs_dbg_fill_script_info(const QJSDebugScript *sc, QJSDebugScriptInfo *out)
{
    out->script_id = sc->script_id;
    out->ctx = sc->ctx;
    out->url = sc->url ? sc->url : "";
    out->raw_filename = sc->raw_filename ? sc->raw_filename : "";
    out->source = sc->source ? sc->source : "";
    out->source_len = sc->source_len;
    out->source_map_url = sc->source_map_url ? sc->source_map_url : "";
    memcpy(out->hash, sc->hash, sizeof(out->hash));
    out->start_line = sc->start_line;
    out->start_col = sc->start_col;
    out->end_line = sc->end_line;
    out->end_col = sc->end_col;
    out->is_module = sc->is_module;
    out->has_source_url = sc->has_source_url;
}

static void qjs_debug_end_script_compile(JSContext *ctx, uint32_t script_id,
                                         uint32_t saved_pending_id, bool success)
{
    QJSDebugSession *s;
    QJSDebugScriptRegistry *registry;
    QJSDebugScript *sc;
    uint32_t i;

    if (!ctx || script_id == 0 || !(registry = qjs_debug_script_registry(ctx->rt)))
        return;
    s = ctx->rt->debugger->head.active_session;
    registry->pending_script_id = saved_pending_id;

    if (!success) {
        /* Roll back script entry on compile error. */
        for (i = registry->script_len; i > 0; i--) {
            if (registry->scripts[i - 1].script_id == script_id) {
                qjs_dbg_free_script_fields(&registry->scripts[i - 1]);
                if (i < registry->script_len)
                    memmove(&registry->scripts[i - 1], &registry->scripts[i],
                            (registry->script_len - i) * sizeof(registry->scripts[0]));
                registry->script_len--;
                break;
            }
        }
        return;
    }

    if (!s)
        return;
    sc = qjs_dbg_find_script(s, script_id);
    if (!sc)
        return;
    /* Bind any matching pre-registered URL / urlRegex / scriptHash breakpoints. */
    for (i = 0; i < s->bp_len; i++) {
        qjs_dbg_bind_bp_to_script(ctx, s, &s->bps[i], sc, NULL, NULL);
    }
    if (s->cbs.on_script_parsed) {
        QJSDebugScriptInfo info;
        qjs_dbg_fill_script_info(sc, &info);
        /* Pin session for callback duration so borrowed info pointers stay valid even if
         * on_script_parsed calls QJS_DebugDetach(rt). */
        s->eval_ref_count++;
        s->cbs.on_script_parsed(ctx, &info, s->opaque);
        qjs_dbg_session_release(ctx->rt, s);
    }
}

static void qjs_debug_register_bytecode(JSContext *ctx, JSFunctionBytecode *b)
{
    QJSDebugScriptRegistry *registry;
    QJSDebugBytecodeMeta *m;
    uint32_t i;

    if (!ctx || !b || !qjs_debug_script_registry(ctx->rt) || qjs_debug_in_eval(ctx->rt)) {
        qjs_debug_clear_pending_compile(ctx);
        return;
    }
    registry = qjs_debug_script_registry(ctx->rt);
    if (registry->bc_meta_len == registry->bc_meta_cap) {
        uint32_t ncap = registry->bc_meta_cap ? registry->bc_meta_cap * 2 : 32;
        QJSDebugBytecodeMeta *nm =
            (QJSDebugBytecodeMeta *)realloc(registry->bc_metas, ncap * sizeof(*nm));
        if (!nm) {
            qjs_debug_clear_pending_compile(ctx);
            return;
        }
        registry->bc_metas = nm;
        registry->bc_meta_cap = ncap;
    }
    m = &registry->bc_metas[registry->bc_meta_len++];
    memset(m, 0, sizeof(*m));
    m->b = b;
    m->script_id = registry->pending_script_id;

    for (i = 0; i < registry->pending_dbg_len; i++) {
        (void)qjs_dbg_add_pc_bp(m, registry->pending_dbg_pcs[i], 0u);
    }
    if (registry->pending_scope_len > 0) {
        m->scope_events =
            (QJSDebugScopeEvent *)malloc(registry->pending_scope_len * sizeof(QJSDebugScopeEvent));
        if (m->scope_events) {
            memcpy(m->scope_events, registry->pending_scopes,
                   registry->pending_scope_len * sizeof(QJSDebugScopeEvent));
            m->scope_event_len = registry->pending_scope_len;
            m->scope_event_cap = registry->pending_scope_len;
        }
    }
    (void)qjs_dbg_scan_finally_sites(b, m);
    qjs_debug_clear_pending_compile(ctx);
}

static void qjs_debug_unregister_bytecode(JSRuntime *rt, JSFunctionBytecode *b)
{
    QJSDebugScriptRegistry *registry;
    uint32_t i;
    if (!rt || !b || !qjs_debug_script_registry(rt))
        return;
    registry = qjs_debug_script_registry(rt);
    for (i = 0; i < registry->bc_meta_len; i++) {
        if (registry->bc_metas[i].b == b) {
            qjs_dbg_free_bc_meta_fields(&registry->bc_metas[i]);
            if (i + 1 < registry->bc_meta_len)
                registry->bc_metas[i] = registry->bc_metas[registry->bc_meta_len - 1];
            registry->bc_meta_len--;
            return;
        }
    }
}

JS_EXTERN uint32_t QJS_DebugGetScriptCount(JSRuntime *rt)
{
    if (!qjs_debug_session_active(rt))
        return 0;
    return rt->debugger->head.active_session->registry->script_len;
}

JS_EXTERN uint32_t QJS_DebugGetScriptIdAt(JSRuntime *rt, uint32_t index)
{
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt))
        return 0;
    s = rt->debugger->head.active_session;
    if (index >= s->registry->script_len)
        return 0;
    return s->registry->scripts[index].script_id;
}

JS_EXTERN int QJS_DebugGetScriptInfo(JSRuntime *rt, uint32_t script_id,
                                     QJSDebugScriptInfo *out_info)
{
    QJSDebugScript *sc;
    if (!qjs_debug_session_active(rt) || !out_info)
        return -1;
    sc = qjs_dbg_find_script(rt->debugger->head.active_session, script_id);
    if (!sc)
        return -1;
    qjs_dbg_fill_script_info(sc, out_info);
    return 0;
}

/* --- Frame stack, pause dispatch & stepping --- */

static void qjs_dbg_prune_throw_stack_for_frame(QJSDebugSession *s, JSStackFrame *sf,
                                                uint32_t min_slot)
{
    uint32_t i, dst = 0;
    if (!s || s->throw_stack_len == 0)
        return;
    for (i = 0; i < s->throw_stack_len; i++) {
        if (s->throw_stack[i].sf == sf && s->throw_stack[i].stack_slot >= min_slot)
            continue;
        if (dst != i)
            s->throw_stack[dst] = s->throw_stack[i];
        dst++;
    }
    s->throw_stack_len = dst;
}

static void qjs_debug_push_frame(JSRuntime *rt, QJSDebugFrame *f, JSStackFrame *sf,
                                 JSFunctionBytecode *b, JSValue *stack_buf, JSValue **sp_ptr,
                                 uint8_t **pc_ptr, JSValueConst this_obj, uint8_t is_readonly_args)
{
    QJSDebugHost *host = qjs_dbg_get_or_create_host(rt);
    if (!host) {
        memset(f, 0, sizeof(*f));
        return;
    }
    f->prev = host->head.top_frame;
    f->sf = sf;
    f->b = b;
    f->stack_buf = stack_buf;
    f->sp_ptr = sp_ptr;
    f->pc_ptr = pc_ptr;
    f->this_obj = this_obj;
    f->depth = host->head.top_frame ? host->head.top_frame->depth + 1 : 1;
    f->last_line = -1;
    f->last_col = -1;
    f->is_readonly_args = is_readonly_args;
    host->head.top_frame = f;
    host->head.active_debug_frames++;
}

static JSObject *qjs_dbg_get_async_promise_obj(JSStackFrame *sf, JSFunctionBytecode *b);
static void qjs_dbg_record_reported_async_promise(QJSDebugSession *s, JSObject *prom_obj);
static bool qjs_dbg_consume_reported_async_promise(QJSDebugSession *s, JSObject *prom_obj);

static void qjs_debug_pop_frame(JSRuntime *rt, QJSDebugFrame *f, bool is_exception,
                                bool is_suspended)
{
    QJSDebugHost *host;
    if (!rt || !rt->debugger || !f->sf)
        return;
    host = rt->debugger;
    if (host->head.active_session && !host->head.eval_top) {
        QJSDebugSession *s = host->head.active_session;
        if (!is_suspended) {
            qjs_dbg_prune_throw_stack_for_frame(s, f->sf, 0u);
            if (f->b &&
                (f->b->func_kind == JS_FUNC_ASYNC || f->b->func_kind == JS_FUNC_ASYNC_GENERATOR)) {
                JSObject *prom_obj = qjs_dbg_get_async_promise_obj(f->sf, f->b);
                if (is_exception) {
                    if (s->active_throw_reported) {
                        if (prom_obj) {
                            JSPromiseData *pd = prom_obj->u.promise_data;
                            if (!pd || !pd->is_handled)
                                qjs_dbg_record_reported_async_promise(s, prom_obj);
                        }
                        s->active_throw_reported = 0;
                        s->active_throw_seq = 0;
                    }
                } else if (prom_obj) {
                    (void)qjs_dbg_consume_reported_async_promise(s, prom_obj);
                }
            }
        }
    }
    if (host->head.top_frame == f) {
        host->head.top_frame = f->prev;
    } else {
        QJSDebugFrame **pp = &host->head.top_frame;
        while (*pp && *pp != f)
            pp = &(*pp)->prev;
        if (*pp == f)
            *pp = f->prev;
    }
    if (host->head.active_debug_frames > 0)
        host->head.active_debug_frames--;
    /* Never touch *QJS_TURBO_FRAME_STATE_PTR(rt) here: QJS_DebugDetach restores it
     * immediately, so post-detach JS_SetRuntimeTurboOptions updates are preserved. */
}

static uint32_t qjs_dbg_current_stack_depth(JSRuntime *rt)
{
    JSStackFrame *sf = rt->current_stack_frame;
    uint32_t n = 0;
    while (sf) {
        n++;
        sf = sf->prev_frame;
    }
    return n;
}

static QJSDebugFrame *qjs_dbg_find_debug_frame(JSRuntime *rt, JSStackFrame *sf)
{
    QJSDebugFrame *df;
    if (!rt || !rt->debugger)
        return NULL;
    for (df = rt->debugger->head.top_frame; df != NULL; df = df->prev) {
        if (df->sf == sf)
            return df;
    }
    return NULL;
}

static __attribute__((unused)) bool qjs_debug_has_frame(JSRuntime *rt, JSStackFrame *sf)
{
    return qjs_dbg_find_debug_frame(rt, sf) != NULL;
}

static __attribute__((unused)) bool qjs_debug_needs_bailout(JSRuntime *rt)
{
    if (qjs_debug_use_debug_interp(rt))
        return true;
    if (rt && rt->debugger && rt->debugger->head.active_session &&
        rt->debugger->head.active_session->step_mode != QJS_DEBUG_RESUME_CONTINUE)
        return true;
    return false;
}

static int qjs_dbg_trigger_pause(JSContext *ctx, QJSDebugSession *s, QJSDebugPauseReason reason,
                                 const QJSDebugLocation *loc, uint32_t hit_bp_id, JSValueConst exc,
                                 uint8_t is_uncaught)
{
    JSRuntime *rt = ctx->rt;
    uint64_t expected_id = s->session_id;
    QJSDebugPauseInfo info;
    QJSDebugResumeAction action = QJS_DEBUG_RESUME_CONTINUE;
    int terminate = 0;

    if (s->in_pause || s->skip_all_pauses || !s->cbs.on_pause)
        return 0;

    memset(&info, 0, sizeof(info));
    info.session_id = expected_id;
    info.reason = reason;
    if (loc)
        info.location = *loc;
    info.hit_breakpoint_id = hit_bp_id;
    info.exception = exc;
    info.is_uncaught = is_uncaught;
    if (reason == QJS_DEBUG_PAUSE_STEP && s->has_step_return_val) {
        info.has_return_value = 1;
        info.return_value = s->step_return_val;
    } else {
        info.return_value = JS_UNDEFINED;
    }

    s->in_pause = 1;
    s->has_paused_pc = 1;
    s->paused_pc_offset = loc ? loc->pc_offset : 0;
    s->eval_ref_count++;

    action = s->cbs.on_pause(ctx, &info, s->opaque);

    /* Reload session via host->head.active_session: callback may have detached or reattached. */
    if (!s->detached && rt->debugger && rt->debugger->head.active_session == s &&
        s->session_id == expected_id) {
        s->in_pause = 0;
        s->has_paused_pc = 0;
        qjs_dbg_clear_step_return(rt, s);
        if (action == QJS_DEBUG_RESUME_TERMINATE || rt->debugger->terminate_requested) {
            s->step_mode = QJS_DEBUG_RESUME_CONTINUE;
            rt->debugger->terminate_requested = 0;
            terminate = 1;
        } else {
            s->step_mode = action;
            if (action != QJS_DEBUG_RESUME_CONTINUE) {
                s->step_start_depth = qjs_dbg_current_stack_depth(rt);
                s->step_start_script_id = loc ? loc->script_id : 0;
                s->step_start_line = loc ? loc->line : -1;
                s->step_start_col = loc ? loc->col : -1;
            }
        }
    } else {
        s->in_pause = 0;
        s->has_paused_pc = 0;
        if (action == QJS_DEBUG_RESUME_TERMINATE ||
            (rt->debugger && rt->debugger->terminate_requested)) {
            if (rt->debugger)
                rt->debugger->terminate_requested = 0;
            terminate = 1;
        }
    }
    qjs_dbg_session_release(rt, s);
    if (terminate) {
        qjs_hard_unwind_throw(ctx);
        return -1;
    }
    return 0;
}

static bool qjs_dbg_eval_bp_condition(JSContext *ctx, const char *cond)
{
    QJSDebugEvalResult res;
    int truthy = 0;
    if (!cond || !cond[0])
        return true;
    if (QJS_DebugEvalInFrame(ctx, 0, cond, strlen(cond), &res) < 0)
        return false;
    if (res.threw == 0) {
        truthy = JS_ToBool(ctx, res.value) > 0;
        JS_FreeValue(ctx, res.value);
    } else {
        JS_FreeValue(ctx, res.exception);
        truthy = 0;
    }
    return truthy != 0;
}

static QJSDebugBreakpoint *qjs_dbg_find_bp_by_id(QJSDebugSession *s, uint32_t bp_id)
{
    uint32_t i;
    for (i = 0; i < s->bp_len; i++) {
        if (s->bps[i].bp_id == bp_id)
            return &s->bps[i];
    }
    return NULL;
}

static int qjs_debug_before_op(JSContext *ctx, QJSDebugFrame *f, const uint8_t *op_pc)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugHost *host = rt->debugger;
    QJSDebugSession *s;
    uint32_t pc_off;
    QJSDebugBytecodeMeta *m;
    QJSDebugLocation loc;
    QJSDebugPauseReason reason = QJS_DEBUG_PAUSE_NONE;
    uint32_t hit_bp_id = 0;
    uint32_t i;
    int line = 0, col = 1;

    if (!host)
        return 0;

    /* 1. If inside Watch eval, check abort/detach of the Watch's owning session. */
    if (host->head.eval_top != NULL) {
        QJSDebugSession *es = host->head.eval_top->session;
        if (es->detached || qjs_dbg_load_relaxed(&es->signal->abort_eval) != 0u) {
            if (es->detached || qjs_dbg_load_acquire(&es->signal->abort_eval) != 0u) {
                JS_ThrowInterrupted(ctx);
                return -1;
            }
        }
        return 0;
    }

    s = host->head.active_session;
    if ((!s || !s->in_pause) && unlikely(rt->hard_unwind_active || host->terminate_requested)) {
        host->terminate_requested = 0;
        if (!rt->hard_unwind_active)
            qjs_hard_unwind_throw(ctx);
        return -1;
    }
    if (!s || s->in_pause)
        return 0;

    /* Always keep sf->cur_pc synchronized to op_pc + 1 so build_backtrace and
     * exception hooks observe the exact start PC (cur_pc - 1 == op_pc). */
    f->sf->cur_pc = (uint8_t *)(op_pc + 1);
    if (s->skip_all_pauses)
        return 0;

    pc_off = (uint32_t)(op_pc - f->b->byte_code_buf);
    m = qjs_dbg_find_bc_meta(s, f->b);

    /* 2. Check cross-thread pause request (relaxed read, acquire exchange on hit). */
    if (unlikely(qjs_dbg_load_relaxed(&s->signal->pause_requested) != 0u)) {
        if (qjs_dbg_exchange_acq_rel(&s->signal->pause_requested, 0u) != 0u)
            reason = QJS_DEBUG_PAUSE_REQUEST;
    }

    /* 3. Check PC breakpoints & built-in debugger; statements at exact start PC.
     *    OP_nop is exclusively emitted by TOK_DEBUGGER (pass-2 strips all others),
     *    so checking *op_pc == OP_nop also preserves debugger; across detach/reconnect. */
    if (*op_pc == OP_nop) {
        reason = QJS_DEBUG_PAUSE_DEBUGGER_STMT;
        hit_bp_id = 0;
    }
    if (reason != QJS_DEBUG_PAUSE_DEBUGGER_STMT && m && m->pc_bp_len > 0) {
        /* Snapshot candidate bp_ids at pc_off before running any JS condition so mutations to
         * s->registry->bc_metas / m->pc_bps or detach/reconnect inside conditions cannot invalidate m. */
        uint32_t stack_ids[8];
        uint32_t *cand_ids = stack_ids;
        uint32_t cand_len = 0, cand_cap = 8;
        bool has_dbg_bp = false;

        for (i = 0; i < m->pc_bp_len; i++) {
            if (m->pc_bps[i].pc == pc_off) {
                uint32_t bp_id = m->pc_bps[i].bp_id;
                if (bp_id == 0u) {
                    has_dbg_bp = true;
                    break;
                }
                if (!s->breakpoints_active)
                    continue;
                if (cand_len == cand_cap) {
                    uint32_t ncap = cand_cap * 2;
                    uint32_t *nb = (uint32_t *)malloc(ncap * sizeof(uint32_t));
                    if (!nb)
                        break;
                    memcpy(nb, cand_ids, cand_len * sizeof(uint32_t));
                    if (cand_ids != stack_ids)
                        free(cand_ids);
                    cand_ids = nb;
                    cand_cap = ncap;
                }
                cand_ids[cand_len++] = bp_id;
            }
        }

        if (has_dbg_bp) {
            reason = QJS_DEBUG_PAUSE_DEBUGGER_STMT;
            hit_bp_id = 0;
        } else {
            for (i = 0; i < cand_len; i++) {
                uint32_t bp_id = cand_ids[i];
                QJSDebugBreakpoint *bp = qjs_dbg_find_bp_by_id(s, bp_id);
                if (!bp)
                    continue;
                if (bp->condition) {
                    uint64_t expected_id = s->session_id;
                    char *cond_copy = qjs_dbg_strdup(bp->condition);
                    bool cond_ok = false;
                    bool still_same;
                    if (!cond_copy)
                        continue;
                    /* Pin session across condition evaluation and has_paused_pc cleanup so
                     * mid-condition detach/reconnect cannot UAF s. */
                    s->eval_ref_count++;
                    s->has_paused_pc = 1;
                    s->paused_pc_offset = pc_off;
                    cond_ok = qjs_dbg_eval_bp_condition(ctx, cond_copy);
                    free(cond_copy);
                    s->has_paused_pc = 0;
                    still_same =
                        (!s->detached && rt->debugger && rt->debugger->head.active_session == s &&
                         s->session_id == expected_id);
                    qjs_dbg_session_release(rt, s);
                    if (!still_same) {
                        if (cand_ids != stack_ids)
                            free(cand_ids);
                        return 0;
                    }
                    /* Re-lookup bytecode metadata & verify bp_id still bound at pc_off. */
                    m = qjs_dbg_find_bc_meta(s, f->b);
                    if (!cond_ok || !qjs_dbg_find_bp_by_id(s, bp_id) || !m)
                        continue;
                    {
                        uint32_t k;
                        bool still_bound = false;
                        for (k = 0; k < m->pc_bp_len; k++) {
                            if (m->pc_bps[k].pc == pc_off && m->pc_bps[k].bp_id == bp_id) {
                                still_bound = true;
                                break;
                            }
                        }
                        if (!still_bound)
                            continue;
                    }
                }
                reason = QJS_DEBUG_PAUSE_BREAKPOINT;
                hit_bp_id = bp_id;
                break;
            }
        }
        if (cand_ids != stack_ids)
            free(cand_ids);
    }

    /* 4. Check stepping state machine if not already pausing.
     *    Never step into unregistered precompiled/bootstrap bytecode (script_id == 0)
     *    when stepping started inside a registered script: CDP clients have no script
     *    for scriptId "0", so pausing there traps the user inside invisible runtime frames. */
    if (reason == QJS_DEBUG_PAUSE_NONE && s->step_mode != QJS_DEBUG_RESUME_CONTINUE) {
        uint32_t depth = qjs_dbg_current_stack_depth(rt);
        uint32_t script_id = m ? m->script_id : 0;
        if (script_id != 0 || s->step_start_script_id == 0) {
            line = find_line_num(ctx, f->b, pc_off, &col);
            if (line > 0) {
                bool loc_changed = (script_id != s->step_start_script_id) ||
                                   (line != s->step_start_line) || (col != s->step_start_col);
                if (s->step_mode == QJS_DEBUG_RESUME_STEP_INTO) {
                    if (depth != s->step_start_depth || loc_changed)
                        reason = QJS_DEBUG_PAUSE_STEP;
                } else if (s->step_mode == QJS_DEBUG_RESUME_STEP_OVER) {
                    if (depth < s->step_start_depth ||
                        (depth == s->step_start_depth && loc_changed))
                        reason = QJS_DEBUG_PAUSE_STEP;
                } else if (s->step_mode == QJS_DEBUG_RESUME_STEP_OUT) {
                    if (depth < s->step_start_depth)
                        reason = QJS_DEBUG_PAUSE_STEP;
                }
            }
        }
    }

    if (reason != QJS_DEBUG_PAUSE_NONE) {
        if (line <= 0)
            line = find_line_num(ctx, f->b, pc_off, &col);
        loc.script_id = m ? m->script_id : 0;
        loc.line = line > 0 ? line : f->b->line_num;
        loc.col = line > 0 ? col : f->b->col_num;
        loc.pc_offset = pc_off;
        if (qjs_dbg_trigger_pause(ctx, s, reason, &loc, hit_bp_id, JS_UNDEFINED, 0) < 0)
            return -1;
    }
    return 0;
}

static void qjs_debug_on_frame_return(JSContext *ctx, QJSDebugFrame *f, JSValueConst ret_val)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    (void)f;
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    s = rt->debugger->head.active_session;
    if (s->step_mode == QJS_DEBUG_RESUME_STEP_OUT &&
        qjs_dbg_current_stack_depth(rt) == s->step_start_depth) {
        qjs_dbg_clear_step_return(rt, s);
        s->step_return_val = JS_DupValue(ctx, ret_val);
        s->step_return_ctx = ctx;
        s->has_step_return_val = 1;
    }
}

static __attribute__((unused)) int qjs_debug_on_fast_debugger_stmt(JSContext *ctx, JSStackFrame *sf,
                                                                   JSFunctionBytecode *b,
                                                                   uint32_t pc_off)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugHost *host = rt->debugger;
    QJSDebugSession *s;
    if (!host || host->head.eval_top != NULL)
        return 0;
    s = host->head.active_session;
    if (!s || s->in_pause || s->skip_all_pauses)
        return 0;
    if (sf && b && b->byte_code_buf)
        sf->cur_pc = b->byte_code_buf + pc_off + 1u;
    QJSDebugLocation loc;
    memset(&loc, 0, sizeof(loc));
    if (b) {
        QJSDebugBytecodeMeta *m = qjs_dbg_find_bc_meta(s, b);
        int col = 1;
        int line = find_line_num(ctx, b, pc_off, &col);
        loc.script_id = m ? m->script_id : 0;
        loc.line = line > 0 ? line : b->line_num;
        loc.col = line > 0 ? col : b->col_num;
        loc.pc_offset = pc_off;
    }
    if (qjs_dbg_trigger_pause(ctx, s, QJS_DEBUG_PAUSE_DEBUGGER_STMT, &loc, 0, JS_UNDEFINED, 0) <
        0) {
        JS_ThrowInterrupted(ctx);
        return -1;
    }
    if (rt->debugger && unlikely(rt->debugger->terminate_requested)) {
        rt->debugger->terminate_requested = 0;
        qjs_hard_unwind_throw(ctx);
        return -1;
    }
    return 0;
}

static int qjs_debug_on_interrupt(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugHost *host = rt->debugger;
    QJSDebugSession *s;

    if (!host)
        return 0;
    if (host->head.eval_top != NULL) {
        QJSDebugSession *es = host->head.eval_top->session;
        if (es->detached || host->terminate_requested ||
            qjs_dbg_load_acquire(&es->signal->abort_eval) != 0u)
            return 1;
        return 0;
    }
    if (unlikely(host->terminate_requested)) {
        host->terminate_requested = 0;
        return 1;
    }
    s = host->head.active_session;
    if (host->interrupt_cb && host->in_interrupt_cb == 0 && (!s || !s->in_pause) &&
        unlikely(qjs_dbg_load_relaxed(&host->interrupt_pending) != 0u)) {
        if (qjs_dbg_exchange_acq_rel(&host->interrupt_pending, 0u) != 0u) {
            QJSDebugInterruptCallback icb = host->interrupt_cb;
            void *iopaque = host->interrupt_opaque;
            host->in_interrupt_cb++;
            icb(ctx, iopaque);
            host->in_interrupt_cb--;
            host = rt->debugger;
            if (!host)
                return 0;
            s = host->head.active_session;
        }
    }
    if (!s)
        return 0;

    if (!s->in_pause && unlikely(qjs_dbg_load_relaxed(&s->signal->sample_requested) != 0u)) {
        if (qjs_dbg_exchange_acq_rel(&s->signal->sample_requested, 0u) != 0u && s->cbs.on_sample) {
            uint64_t expected_id = s->session_id;
            bool still_same;
            s->eval_ref_count++;
            s->cbs.on_sample(ctx, s->opaque);
            still_same = (!s->detached && rt->debugger && rt->debugger->head.active_session == s &&
                          s->session_id == expected_id);
            qjs_dbg_session_release(rt, s);
            if (!still_same)
                return 0;
        }
    }
    if (!s->skip_all_pauses && !s->in_pause &&
        unlikely(qjs_dbg_load_relaxed(&s->signal->pause_requested) != 0u)) {
        if (qjs_dbg_exchange_acq_rel(&s->signal->pause_requested, 0u) != 0u) {
            QJSDebugLocation loc;
            memset(&loc, 0, sizeof(loc));
            JSStackFrame *sf = rt->current_stack_frame;
            if (sf && JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
                JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);
                if (js_class_has_bytecode(p->class_id)) {
                    JSFunctionBytecode *b = p->u.func.function_bytecode;
                    QJSDebugBytecodeMeta *m = qjs_dbg_find_bc_meta(s, b);
                    uint32_t pc_off = (sf->cur_pc && sf->cur_pc > b->byte_code_buf)
                                          ? (uint32_t)(sf->cur_pc - b->byte_code_buf - 1)
                                          : 0;
                    int col = 1;
                    int line = find_line_num(ctx, b, pc_off, &col);
                    loc.script_id = m ? m->script_id : 0;
                    loc.line = line > 0 ? line : b->line_num;
                    loc.col = line > 0 ? col : b->col_num;
                    loc.pc_offset = pc_off;
                }
            }
            if (qjs_dbg_trigger_pause(ctx, s, QJS_DEBUG_PAUSE_REQUEST, &loc, 0, JS_UNDEFINED, 0) <
                0)
                return 1;
        }
    }
    if (rt->debugger && unlikely(rt->debugger->terminate_requested)) {
        rt->debugger->terminate_requested = 0;
        return 1;
    }
    return 0;
}

/* --- Exception propagation state machine (nested throw_stack + Promise rejection) --- */

static void qjs_debug_before_op_throw(JSContext *ctx, QJSDebugFrame *f, const uint8_t *op_pc,
                                      uint32_t slot_offset)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    QJSDebugBytecodeMeta *m;
    uint32_t pc_off;

    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    s = rt->debugger->head.active_session;
    pc_off = (uint32_t)(op_pc - f->b->byte_code_buf);
    m = qjs_dbg_ensure_bc_meta(s, f->b);
    if (!qjs_dbg_is_finally_rethrow(m, pc_off))
        return;
    if (s->throw_stack_len > 0) {
        uint32_t i = s->throw_stack_len;
        while (i > 0) {
            i--;
            if (s->throw_stack[i].sf == f->sf && s->throw_stack[i].stack_slot == slot_offset) {
                s->active_throw_seq = s->throw_stack[i].throw_seq;
                s->active_throw_reported = s->throw_stack[i].reported;
                s->suppress_next_throw_seq = 1;
                if (i + 1u < s->throw_stack_len) {
                    memmove(&s->throw_stack[i], &s->throw_stack[i + 1u],
                            (s->throw_stack_len - i - 1u) * sizeof(s->throw_stack[0]));
                }
                s->throw_stack_len--;
                return;
            }
        }
    }
    /* Even if throw_stack had no entry (e.g. attached mid-finally), never double-pause
     * at a synthetic compiler-generated finally rethrow. */
    s->suppress_next_throw_seq = 1;
}

static void qjs_debug_on_unwind_slot(JSRuntime *rt, JSStackFrame *sf, uint32_t new_sp_offset)
{
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    qjs_dbg_prune_throw_stack_for_frame(rt->debugger->head.active_session, sf, new_sp_offset);
}

static void qjs_debug_on_catch_dispatch(JSContext *ctx, QJSDebugFrame *f, uint32_t catch_pc,
                                        uint32_t saved_exc_slot)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    QJSDebugBytecodeMeta *m;

    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    s = rt->debugger->head.active_session;
    m = qjs_dbg_ensure_bc_meta(s, f->b);

    if (qjs_dbg_is_finally_trampoline(m, catch_pc)) {
        /* Entering try/finally cleanup: push active propagation onto nested stack so
         * an inner throw+catch inside finally cannot clobber the outer propagation. */
        qjs_dbg_prune_throw_stack_for_frame(s, f->sf, saved_exc_slot);
        if (s->throw_stack_len == s->throw_stack_cap) {
            uint32_t ncap = s->throw_stack_cap ? s->throw_stack_cap * 2 : 8;
            QJSDebugThrowEntry *nt =
                (QJSDebugThrowEntry *)realloc(s->throw_stack, ncap * sizeof(*nt));
            if (nt) {
                s->throw_stack = nt;
                s->throw_stack_cap = ncap;
            }
        }
        if (s->throw_stack_len < s->throw_stack_cap) {
            QJSDebugThrowEntry *e = &s->throw_stack[s->throw_stack_len++];
            e->sf = f->sf;
            e->stack_slot = saved_exc_slot;
            e->throw_seq = s->active_throw_seq;
            e->reported = s->active_throw_reported;
        }
        s->active_throw_seq = 0;
        s->active_throw_reported = 0;
    } else {
        /* Absorbed by a real user catch handler; preserve any lower-slot outer finally entries. */
        s->active_throw_seq = 0;
        s->active_throw_reported = 0;
    }
}

static JSObject *qjs_dbg_get_async_promise_obj(JSStackFrame *sf, JSFunctionBytecode *b)
{
    if (!sf || !b || !sf->cur_gc_obj)
        return NULL;
    if (b->func_kind == JS_FUNC_ASYNC &&
        JS_GC_TYPE(sf->cur_gc_obj) == JS_GC_OBJ_TYPE_ASYNC_FUNCTION) {
        JSAsyncFunctionData *afd = (JSAsyncFunctionData *)sf->cur_gc_obj;
        JSValueConst prom = JS_UNDEFINED;
        if (JS_IsUndefined(afd->resolving_funcs[1])) {
            /* Capability-free async output stores the public Promise directly in slot 0. */
            prom = afd->resolving_funcs[0];
        } else if (JS_VALUE_GET_TAG(afd->resolving_funcs[1]) == JS_TAG_OBJECT) {
            JSObject *rej = JS_VALUE_GET_OBJ(afd->resolving_funcs[1]);
            if (rej->class_id == JS_CLASS_PROMISE_REJECT_FUNCTION && rej->u.promise_function_data) {
                prom = rej->u.promise_function_data->promise;
            }
        }
        if (JS_VALUE_GET_TAG(prom) == JS_TAG_OBJECT) {
            JSObject *po = JS_VALUE_GET_OBJ(prom);
            if (po->class_id == JS_CLASS_PROMISE)
                return po;
        }
        return NULL;
    }
    if (b->func_kind == JS_FUNC_ASYNC_GENERATOR &&
        JS_GC_TYPE(sf->cur_gc_obj) == JS_GC_OBJ_TYPE_JS_OBJECT) {
        JSObject *go = (JSObject *)sf->cur_gc_obj;
        if (go->class_id == JS_CLASS_ASYNC_GENERATOR && go->u.async_generator_data) {
            JSAsyncGeneratorData *agd = go->u.async_generator_data;
            if (!list_empty(&agd->queue)) {
                JSAsyncGeneratorRequest *req =
                    list_entry(agd->queue.next, JSAsyncGeneratorRequest, link);
                if (JS_VALUE_GET_TAG(req->promise) == JS_TAG_OBJECT) {
                    JSObject *po = JS_VALUE_GET_OBJ(req->promise);
                    if (po->class_id == JS_CLASS_PROMISE)
                        return po;
                }
            }
        }
    }
    return NULL;
}

static void qjs_dbg_record_reported_async_promise(QJSDebugSession *s, JSObject *prom_obj)
{
    uint32_t i;
    if (!s || !prom_obj)
        return;
    for (i = 0; i < s->reported_async_promise_len; i++) {
        if (s->reported_async_promises[i] == prom_obj)
            return;
    }
    if (s->reported_async_promise_len == s->reported_async_promise_cap) {
        uint32_t ncap = s->reported_async_promise_cap ? s->reported_async_promise_cap * 2u : 16u;
        JSObject **na;
        if (ncap < s->reported_async_promise_cap)
            return;
        na = (JSObject **)realloc(s->reported_async_promises, ncap * sizeof(*na));
        if (!na)
            return;
        s->reported_async_promises = na;
        s->reported_async_promise_cap = ncap;
    }
    s->reported_async_promises[s->reported_async_promise_len++] = prom_obj;
}

static bool qjs_dbg_consume_reported_async_promise(QJSDebugSession *s, JSObject *prom_obj)
{
    uint32_t i;
    if (!s || !prom_obj)
        return false;
    for (i = 0; i < s->reported_async_promise_len; i++) {
        if (s->reported_async_promises[i] == prom_obj) {
            s->reported_async_promises[i] =
                s->reported_async_promises[--s->reported_async_promise_len];
            return true;
        }
    }
    return false;
}

static void qjs_debug_on_promise_free_slow(JSRuntime *rt, JSObject *prom_obj)
{
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt) || !prom_obj)
        return;
    s = rt->debugger->head.active_session;
    if (s->reported_async_promise_len > 0)
        (void)qjs_dbg_consume_reported_async_promise(s, prom_obj);
}

static void qjs_debug_on_async_func_free_slow(JSRuntime *rt, JSStackFrame *sf)
{
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt) || !sf)
        return;
    s = rt->debugger->head.active_session;
    if (s->throw_stack_len > 0)
        qjs_dbg_prune_throw_stack_for_frame(s, sf, 0u);
}

JS_EXTERN int qjs_debug_test_get_pending_counts(JSRuntime *rt, uint32_t *out_promise_records,
                                                uint32_t *out_throw_records)
{
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt))
        return -1;
    s = rt->debugger->head.active_session;
    if (out_promise_records)
        *out_promise_records = s->reported_async_promise_len;
    if (out_throw_records)
        *out_throw_records = s->throw_stack_len;
    return 0;
}

/* Determine whether an exception thrown at rt->current_stack_frame is caught by a user catch
 * handler or a handled enclosing async Promise. */
static bool qjs_dbg_is_exception_caught(JSRuntime *rt, QJSDebugSession *s)
{
    JSStackFrame *sf;
    for (sf = rt->current_stack_frame; sf != NULL; sf = sf->prev_frame) {
        QJSDebugFrame *df = qjs_dbg_find_debug_frame(rt, sf);
        if (df && df->b && df->stack_buf && df->sp_ptr && *df->sp_ptr) {
            QJSDebugBytecodeMeta *m = qjs_dbg_ensure_bc_meta(s, df->b);
            JSValue *p = *df->sp_ptr;
            while (p > df->stack_buf) {
                JSValue v = *--p;
                if (JS_VALUE_GET_TAG(v) == JS_TAG_CATCH_OFFSET) {
                    int target_pc = JS_VALUE_GET_INT(v);
                    if (target_pc == 0)
                        continue; /* for..of iterator-close sentinel */
                    if (qjs_dbg_is_finally_trampoline(m, (uint32_t)target_pc))
                        continue; /* cleanup-only finally, not a user catch */
                    return true;
                }
            }
            if (df->b->func_kind == JS_FUNC_ASYNC || df->b->func_kind == JS_FUNC_ASYNC_GENERATOR) {
                JSObject *prom_obj = qjs_dbg_get_async_promise_obj(sf, df->b);
                if (prom_obj) {
                    JSPromiseData *pd = prom_obj->u.promise_data;
                    if (pd && pd->is_handled)
                        return true;
                }
                return false;
            }
        }
    }
    return false;
}

static void qjs_debug_defer_resume_throw(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    s = rt->debugger->head.active_session;
    s->suppress_next_throw_seq = 1;
    s->deferred_resume_throw = 1;
}

static void qjs_debug_maybe_defer_ag_reject(JSContext *ctx, JSValueConst handler)
{
    JSRuntime *rt = ctx->rt;
    JSCFunctionDataRecord *rec;
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    if (JS_VALUE_GET_TAG(handler) != JS_TAG_OBJECT)
        return;
    if (JS_VALUE_GET_OBJ(handler)->class_id != JS_CLASS_C_FUNCTION_DATA)
        return;
    rec = JS_VALUE_GET_OBJ(handler)->u.c_function_data_record;
    if (rec && rec->func == js_async_generator_resolve_function && rec->magic == 1) {
        JSAsyncGeneratorData *agd = JS_GetOpaque(rec->data[0], JS_CLASS_ASYNC_GENERATOR);
        if (agd && agd->state == JS_ASYNC_GENERATOR_STATE_EXECUTING)
            qjs_debug_defer_resume_throw(ctx);
    }
}

static void qjs_debug_suppress_next_throw(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    rt->debugger->head.active_session->suppress_next_throw_seq = 1;
}

static void qjs_debug_save_pending_throw(JSContext *ctx, uint64_t *out_seq, uint8_t *out_rep)
{
    JSRuntime *rt = ctx->rt;
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    *out_seq = rt->debugger->head.active_session->active_throw_seq;
    *out_rep = rt->debugger->head.active_session->active_throw_reported;
}

static void qjs_debug_restore_pending_throw(JSContext *ctx, uint64_t seq, uint8_t rep)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    s = rt->debugger->head.active_session;
    s->active_throw_seq = seq;
    s->active_throw_reported = rep;
    s->suppress_next_throw_seq = 1;
}

static void qjs_debug_on_throw(JSContext *ctx, JSValueConst exc)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    bool is_rethrow;
    bool is_caught;
    QJSDebugLocation loc;
    JSStackFrame *sf;

    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    if (rt->in_build_stack_trace || rt->in_out_of_memory || rt->hard_unwind_active ||
        rt->suppress_debug_throw_depth > 0 || JS_IsUncatchableError(exc))
        return;
    s = rt->debugger->head.active_session;
    if (s->in_pause || s->skip_all_pauses)
        return;

    is_rethrow = (s->suppress_next_throw_seq != 0);
    s->suppress_next_throw_seq = 0;

    if (is_rethrow) {
        /* Synthetic finally rethrow or deferred pre-resume throw: never allocate/pause here. */
        return;
    }

    s->active_throw_seq = ++s->next_throw_seq;
    s->active_throw_reported = 0;

    if (s->pause_on_exceptions == QJS_DEBUG_PAUSE_EXC_NONE)
        return;

    is_caught = qjs_dbg_is_exception_caught(rt, s);
    if (s->pause_on_exceptions == QJS_DEBUG_PAUSE_EXC_UNCAUGHT && is_caught)
        return;

    s->active_throw_reported = 1;

    /* Populate .stack before pausing so inspector / Watch sees full stack trace. */
    if (needs_backtrace(rt->current_exception) || JS_IsUndefined(ctx->error_back_trace)) {
        build_backtrace(ctx, rt->current_exception, JS_UNDEFINED, NULL, 0, 0, 0);
    }

    sf = rt->current_stack_frame;
    memset(&loc, 0, sizeof(loc));
    if (sf && JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);
        if (js_class_has_bytecode(p->class_id)) {
            JSFunctionBytecode *b = p->u.func.function_bytecode;
            QJSDebugBytecodeMeta *m = qjs_dbg_find_bc_meta(s, b);
            uint32_t pc_off = (sf->cur_pc && sf->cur_pc > b->byte_code_buf)
                                  ? (uint32_t)(sf->cur_pc - b->byte_code_buf - 1)
                                  : 0;
            int col = 1;
            int line = find_line_num(ctx, b, pc_off, &col);
            loc.script_id = m ? m->script_id : 0;
            loc.line = line > 0 ? line : b->line_num;
            loc.col = line > 0 ? col : b->col_num;
            loc.pc_offset = pc_off;
        }
    }
    qjs_dbg_trigger_pause(ctx, s, QJS_DEBUG_PAUSE_EXCEPTION, &loc, 0, rt->current_exception,
                          is_caught ? 0 : 1);
}

static void qjs_debug_on_resume_throw(JSContext *ctx, JSValueConst exc)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    s = rt->debugger->head.active_session;
    if (!s->deferred_resume_throw)
        return;
    s->deferred_resume_throw = 0;
    s->suppress_next_throw_seq = 0;
    qjs_debug_on_throw(ctx, exc);
}

static void qjs_debug_on_promise_rejection(JSContext *ctx, JSValueConst promise,
                                           JSValueConst reason, bool is_handled)
{
    JSRuntime *rt = ctx->rt;
    QJSDebugSession *s;
    bool already_paused = false;

    if (!qjs_debug_session_active(rt) || qjs_debug_in_eval(rt))
        return;
    s = rt->debugger->head.active_session;
    if (s->cbs.on_promise_rejection) {
        uint64_t expected_id = s->session_id;
        bool still_same;
        s->eval_ref_count++;
        s->cbs.on_promise_rejection(ctx, promise, reason, is_handled, s->opaque);
        still_same = (!s->detached && rt->debugger && rt->debugger->head.active_session == s &&
                      s->session_id == expected_id);
        qjs_dbg_session_release(rt, s);
        if (!still_same)
            return;
    }

    if (JS_VALUE_GET_TAG(promise) == JS_TAG_OBJECT)
        already_paused = qjs_dbg_consume_reported_async_promise(s, JS_VALUE_GET_OBJ(promise));

    if (!is_handled && !already_paused && !s->skip_all_pauses && !s->in_pause &&
        s->pause_on_exceptions != QJS_DEBUG_PAUSE_EXC_NONE) {
        QJSDebugLocation loc;
        JSStackFrame *sf = rt->current_stack_frame;
        memset(&loc, 0, sizeof(loc));
        if (sf && JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);
            if (js_class_has_bytecode(p->class_id)) {
                JSFunctionBytecode *b = p->u.func.function_bytecode;
                QJSDebugBytecodeMeta *m = qjs_dbg_find_bc_meta(s, b);
                uint32_t pc_off = (sf->cur_pc && sf->cur_pc > b->byte_code_buf)
                                      ? (uint32_t)(sf->cur_pc - b->byte_code_buf - 1)
                                      : 0;
                int col = 1;
                int line = find_line_num(ctx, b, pc_off, &col);
                loc.script_id = m ? m->script_id : 0;
                loc.line = line > 0 ? line : b->line_num;
                loc.col = line > 0 ? col : b->col_num;
                loc.pc_offset = pc_off;
            }
        }
        qjs_dbg_trigger_pause(ctx, s, QJS_DEBUG_PAUSE_PROMISE_REJECTION, &loc, 0, reason, 1);
    }
}

/* --- Call stack inspection, scopes, setVariableValue & evalInFrame --- */

static JSStackFrame *qjs_dbg_get_sf_at(JSRuntime *rt, uint32_t frame_idx)
{
    JSStackFrame *sf = rt->current_stack_frame;
    uint32_t i = 0;
    while (sf && i < frame_idx) {
        sf = sf->prev_frame;
        i++;
    }
    return sf;
}

static uint32_t qjs_dbg_frame_pc_offset(QJSDebugSession *s, uint32_t frame_idx, JSStackFrame *sf,
                                        JSFunctionBytecode *b)
{
    if (frame_idx == 0 && s && s->has_paused_pc)
        return s->paused_pc_offset;
    if (sf->cur_pc && b->byte_code_buf && b->byte_code_len > 0 && sf->cur_pc > b->byte_code_buf &&
        sf->cur_pc <= b->byte_code_buf + b->byte_code_len)
        return (uint32_t)(sf->cur_pc - b->byte_code_buf - 1);
    return 0;
}

JS_EXTERN uint32_t QJS_DebugGetStackDepth(JSRuntime *rt)
{
    if (!rt)
        return 0;
    return qjs_dbg_current_stack_depth(rt);
}

JS_EXTERN int QJS_DebugGetFrameInfo(JSRuntime *rt, uint32_t frame_idx, QJSDebugFrameInfo *out_info)
{
    QJSDebugSession *s;
    JSStackFrame *sf;
    QJSDebugFrame *df;

    if (!rt || !out_info)
        return -1;
    memset(out_info, 0, sizeof(*out_info));
    sf = qjs_dbg_get_sf_at(rt, frame_idx);
    if (!sf)
        return -1;
    s = qjs_debug_session_active(rt) ? rt->debugger->head.active_session : NULL;
    df = qjs_dbg_find_debug_frame(rt, sf);

    out_info->frame_index = frame_idx;
    out_info->function_name = "";
    out_info->this_obj = df ? df->this_obj : JS_UNDEFINED;
    /* Require positive debug-frame ownership proof before reporting writable arguments. */
    out_info->is_readonly_args = (df && df->is_readonly_args == 0) ? 0 : 1;

    if (JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);
        if (js_class_has_bytecode(p->class_id)) {
            JSFunctionBytecode *b = p->u.func.function_bytecode;
            QJSDebugBytecodeMeta *m = qjs_dbg_find_bc_meta(s, b);
            uint32_t pc_off = qjs_dbg_frame_pc_offset(s, frame_idx, sf, b);
            int col = 1;
            int line = find_line_num(b->realm, b, pc_off, &col);
            out_info->is_bytecode = 1;
            out_info->is_strict = b->is_strict_mode ? 1 : 0;
            out_info->is_async =
                (b->func_kind == JS_FUNC_ASYNC || b->func_kind == JS_FUNC_ASYNC_GENERATOR) ? 1 : 0;
            out_info->is_generator =
                (b->func_kind == JS_FUNC_GENERATOR || b->func_kind == JS_FUNC_ASYNC_GENERATOR) ? 1
                                                                                               : 0;
            out_info->script_id = m ? m->script_id : 0;
            out_info->pc_offset = pc_off;
            out_info->line = line > 0 ? line : b->line_num;
            out_info->col = line > 0 ? col : b->col_num;
            if (s && b->func_name != JS_ATOM_NULL) {
                const char *fn = JS_AtomGetStr(b->realm, s->func_name_buf, sizeof(s->func_name_buf),
                                               b->func_name);
                if (fn)
                    out_info->function_name = fn;
            }
        }
    }
    return 0;
}

static bool qjs_dbg_is_internal_var(JSAtom atom)
{
    return atom == JS_ATOM_NULL || atom == JS_ATOM__ret_ || atom == JS_ATOM__eval_ ||
           atom == JS_ATOM__var_ || atom == JS_ATOM__arg_var_ || atom == JS_ATOM__with_ ||
           atom == JS_ATOM_home_object || atom == JS_ATOM_this_active_func ||
           atom == JS_ATOM_new_target || atom == JS_ATOM_this;
}

static void qjs_dbg_materialize_elided_arguments(JSContext *ctx, JSStackFrame *sf,
                                                 JSFunctionBytecode *b, uint32_t pc_off)
{
    const uint8_t *bc;
    uint32_t bc_len, pos = 0, put_end = 0;
    uint8_t sarg, pop0;
    int32_t aloc = -1;
    JSValue aobj;

    if (!ctx || !sf || !b || !b->arguments_allowed || !b->vardefs || !b->byte_code_buf ||
        !sf->var_buf)
        return;
    bc = b->byte_code_buf;
    bc_len = (uint32_t)b->byte_code_len;
    /* Skip stack-neutral local prologue (OP_set_loc_uninitialized, OP_push_this + OP_put_loc*)
     * matching the TJIT / WJIT elided-arguments prologue detector. */
    while (pos < bc_len) {
        uint8_t op = bc[pos];
        if (op == OP_set_loc_uninitialized && pos + 3u <= bc_len) {
            pos += 3u;
            continue;
        }
        if (op == OP_push_this && pos + 2u <= bc_len) {
            uint8_t pl_op = bc[pos + 1u];
            if (pl_op >= OP_put_loc0 && pl_op <= OP_put_loc3) {
                pos += 2u;
                continue;
            }
            if (pl_op == OP_put_loc8 && pos + 3u <= bc_len) {
                pos += 3u;
                continue;
            }
            if (pl_op == OP_put_loc && pos + 4u <= bc_len) {
                pos += 4u;
                continue;
            }
        }
        break;
    }
    if (pos + 3u > bc_len || bc[pos] != OP_special_object)
        return;
    sarg = bc[pos + 1u];
    if (sarg != OP_SPECIAL_OBJECT_ARGUMENTS && sarg != OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
        return;
    pop0 = bc[pos + 2u];
    if (pop0 >= OP_put_loc0 && pop0 <= OP_put_loc3) {
        aloc = (int32_t)(pop0 - OP_put_loc0);
        put_end = pos + 3u;
    } else if (pop0 == OP_put_loc8 && pos + 4u <= bc_len) {
        aloc = (int32_t)bc[pos + 3u];
        put_end = pos + 4u;
    } else if (pop0 == OP_put_loc && pos + 5u <= bc_len) {
        aloc = (int32_t)get_u16(bc + pos + 3u);
        put_end = pos + 5u;
    }
    if (aloc < 0 || aloc >= b->var_count || pc_off < put_end)
        return;
    if (b->vardefs[b->arg_count + aloc].scope_level != 0 ||
        b->vardefs[b->arg_count + aloc].var_name != JS_ATOM_arguments ||
        b->vardefs[b->arg_count + aloc].is_captured)
        return;
    /* Elided arguments remain JS_UNDEFINED (or JS_UNINITIALIZED) because the JIT skipped
     * `OP_special_object + OP_put_loc*(aloc)`. Verify `aloc` is never written after `put_end`
     * so user code that explicitly wrote `arguments = undefined` is preserved verbatim. */
    if (!JS_IsUndefined(sf->var_buf[aloc]) && !JS_IsUninitialized(sf->var_buf[aloc]))
        return;
    for (uint32_t sp_pos = put_end; sp_pos < bc_len;) {
        uint8_t op = bc[sp_pos];
        uint32_t sz = (uint32_t)short_opcode_info(op).size;
        int32_t wloc = -1;
        if (sz == 0u || sp_pos + sz > bc_len)
            return;
        if (op == OP_eval || op == OP_apply_eval || op == OP_make_loc_ref ||
            op == OP_with_put_var || op == OP_with_delete_var || op == OP_with_make_ref)
            return;
        if (op >= OP_put_loc0 && op <= OP_put_loc3)
            wloc = (int32_t)(op - OP_put_loc0);
        else if (op >= OP_set_loc0 && op <= OP_set_loc3)
            wloc = (int32_t)(op - OP_set_loc0);
        else if (op == OP_put_loc8 || op == OP_set_loc8 || op == OP_inc_loc || op == OP_dec_loc ||
                 op == OP_add_loc)
            wloc = (int32_t)bc[sp_pos + 1u];
        else if (op == OP_put_loc || op == OP_set_loc || op == OP_set_loc_uninitialized ||
                 op == OP_put_loc_check || op == OP_put_loc_check_init)
            wloc = (int32_t)get_u16(bc + sp_pos + 1u);
        if (wloc == aloc)
            return;
        sp_pos += sz;
    }
    int actual_argc = (int)sf->arg_count;
#if defined(QJS_TJIT_ARCH_OK)
    int has_tjit_frame = tjit_dbg_lookup_elided_argc(ctx->rt, sf, b, &actual_argc);
#endif
#if defined(__wasm32__) && defined(QJS_WASM_JIT_ACTIVE) && QJS_WASM_JIT_ACTIVE
    {
        extern int qjs_wjit_dbg_lookup_elided_argc(JSRuntime * rt, JSStackFrame * sf,
                                                   JSFunctionBytecode * b, int *out_argc);
        (void)qjs_wjit_dbg_lookup_elided_argc(ctx->rt, sf, b, &actual_argc);
    }
#endif
    if (actual_argc > 0 && !sf->arg_buf)
        return;
    {
        JSValue saved_exc = ctx->rt->current_exception;
        ctx->rt->current_exception = JS_UNINITIALIZED;
        if (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) {
            int mapped_cnt = min_int(actual_argc, (int)b->arg_count);
#if defined(QJS_TJIT_ARCH_OK)
            int alloc_vrefs = 0;
            if (mapped_cnt > 0 && sf->var_refs == NULL && has_tjit_frame) {
                alloc_vrefs = tjit_ensure_heap_vrefs_for_sf(ctx, sf, b);
                if (unlikely(alloc_vrefs < 0)) {
                    JS_FreeValue(ctx, ctx->rt->current_exception);
                    ctx->rt->current_exception = saved_exc;
                    return;
                }
            }
#endif
            int eff_mapped =
                (mapped_cnt > 0 && sf->var_refs != NULL && mapped_cnt <= (int)sf->var_ref_count)
                    ? mapped_cnt
                    : 0;
            JSStackFrame *saved_sf = ctx->rt->current_stack_frame;
            ctx->rt->current_stack_frame = sf;
            aobj = js_build_mapped_arguments(ctx, actual_argc, (JSValueConst *)sf->arg_buf, sf,
                                             eff_mapped);
            ctx->rt->current_stack_frame = saved_sf;
#if defined(QJS_TJIT_ARCH_OK)
            if (unlikely(JS_IsException(aobj)) && alloc_vrefs > 0)
                tjit_close_var_refs_fast(ctx->rt, sf);
#endif
        } else {
            aobj = js_build_arguments(ctx, actual_argc, (JSValueConst *)sf->arg_buf);
        }
        if (unlikely(JS_IsException(aobj))) {
            JS_FreeValue(ctx, ctx->rt->current_exception);
            ctx->rt->current_exception = saved_exc;
            return;
        }
        ctx->rt->current_exception = saved_exc;
    }
    sf->var_buf[aloc] = aobj;
}

JS_EXTERN int QJS_DebugGetFrameScopes(JSContext *ctx, uint32_t frame_idx,
                                      QJSDebugScopeInfo *out_scopes, uint32_t max_scopes,
                                      uint32_t *out_count)
{
    JSRuntime *rt;
    QJSDebugSession *s;
    JSStackFrame *sf;
    JSObject *p;
    JSFunctionBytecode *b;
    QJSDebugBytecodeMeta *m;
    uint32_t pc_off;
    int scope_first;
    uint32_t count = 0;

    if (out_count)
        *out_count = 0;
    if (!ctx || !out_scopes || max_scopes == 0)
        return -1;
    rt = ctx->rt;
    s = qjs_debug_session_active(rt) ? rt->debugger->head.active_session : NULL;
    sf = qjs_dbg_get_sf_at(rt, frame_idx);
    if (!sf || JS_VALUE_GET_TAG(sf->cur_func) != JS_TAG_OBJECT)
        return -1;
    p = JS_VALUE_GET_OBJ(sf->cur_func);
    if (!js_class_has_bytecode(p->class_id))
        return -1;
    b = p->u.func.function_bytecode;
    m = qjs_dbg_find_bc_meta(s, b);
    pc_off = qjs_dbg_frame_pc_offset(s, frame_idx, sf, b);
    scope_first = qjs_dbg_lookup_scope_first(m, pc_off);
    qjs_dbg_materialize_elided_arguments(b->realm ? b->realm : ctx, sf, b, pc_off);

    /* 1. Block scope (lexical vars with scope_level > 0, innermost first). */
    if (scope_first >= 0 && b->vardefs && count < max_scopes) {
        JSValue block_obj = JS_NewObjectProto(ctx, JS_NULL);
        int idx = scope_first;
        int added = 0;
        while (idx >= 0 && idx < b->var_count) {
            JSVarDef *vd = &b->vardefs[b->arg_count + idx];
            if (vd->scope_level > 0 && !qjs_dbg_is_internal_var(vd->var_name)) {
                JSValue v = sf->var_buf[idx];
                if (!JS_IsUninitialized(v) && JS_HasProperty(ctx, block_obj, vd->var_name) == 0) {
                    JS_DefinePropertyValue(ctx, block_obj, vd->var_name, js_dup(v), JS_PROP_C_W_E);
                    added++;
                }
            }
            idx = vd->scope_next;
        }
        if (added > 0) {
            out_scopes[count].type = QJS_DEBUG_SCOPE_BLOCK;
            out_scopes[count].scope_number = (int)count;
            out_scopes[count].name = "Block";
            out_scopes[count].object = block_obj;
            count++;
        } else {
            JS_FreeValue(ctx, block_obj);
        }
    }

    /* 2. Local scope (args + scope_level == 0 locals). */
    if (count < max_scopes) {
        JSValue local_obj = JS_NewObjectProto(ctx, JS_NULL);
        int i;
        if (b->vardefs) {
            for (i = 0; i < b->arg_count; i++) {
                JSVarDef *vd = &b->vardefs[i];
                if (vd->var_name != JS_ATOM_NULL && i < sf->arg_count) {
                    JSValue v = sf->arg_buf[i];
                    if (!JS_IsUninitialized(v))
                        JS_DefinePropertyValue(ctx, local_obj, vd->var_name, js_dup(v),
                                               JS_PROP_C_W_E);
                }
            }
            for (i = 0; i < b->var_count; i++) {
                JSVarDef *vd = &b->vardefs[b->arg_count + i];
                if (vd->scope_level == 0 && !qjs_dbg_is_internal_var(vd->var_name)) {
                    JSValue v = sf->var_buf[i];
                    if (!JS_IsUninitialized(v))
                        JS_DefinePropertyValue(ctx, local_obj, vd->var_name, js_dup(v),
                                               JS_PROP_C_W_E);
                }
            }
        }
        out_scopes[count].type = QJS_DEBUG_SCOPE_LOCAL;
        out_scopes[count].scope_number = (int)count;
        out_scopes[count].name = "Local";
        out_scopes[count].object = local_obj;
        count++;
    }

    /* 3. Closure scope (outer var_refs). */
    if (b->closure_var_count > 0 && p->u.func.var_refs && count < max_scopes) {
        JSValue closure_obj = JS_NewObjectProto(ctx, JS_NULL);
        int i, added = 0;
        for (i = 0; i < b->closure_var_count; i++) {
            JSClosureVar *cv = &b->closure_var[i];
            JSVarRef *vr = p->u.func.var_refs[i];
            if (!vr || qjs_dbg_is_internal_var(cv->var_name))
                continue;
            if (!JS_IsUninitialized(*vr->pvalue)) {
                JS_DefinePropertyValue(ctx, closure_obj, cv->var_name, js_dup(*vr->pvalue),
                                       JS_PROP_C_W_E);
                added++;
            }
        }
        if (added > 0) {
            out_scopes[count].type = QJS_DEBUG_SCOPE_CLOSURE;
            out_scopes[count].scope_number = (int)count;
            out_scopes[count].name = "Closure";
            out_scopes[count].object = closure_obj;
            count++;
        } else {
            JS_FreeValue(ctx, closure_obj);
        }
    }

    /* 4. Global scope (always bound to the target frame's Realm, not the caller's ctx). */
    if (count < max_scopes) {
        JSContext *frame_ctx = b->realm ? b->realm : ctx;
        out_scopes[count].type = QJS_DEBUG_SCOPE_GLOBAL;
        out_scopes[count].scope_number = (int)count;
        out_scopes[count].name = "Global";
        out_scopes[count].object = js_dup(frame_ctx->global_obj);
        count++;
    }

    if (out_count)
        *out_count = count;
    return 0;
}

JS_EXTERN int QJS_DebugSetFrameVar(JSContext *ctx, uint32_t frame_idx, int scope_number,
                                   const char *var_name, JSValueConst new_val)
{
    JSRuntime *rt;
    QJSDebugSession *s;
    JSStackFrame *sf;
    QJSDebugFrame *df;
    JSObject *p;
    JSFunctionBytecode *b;
    QJSDebugBytecodeMeta *m;
    JSAtom atom;
    uint32_t pc_off;
    int scope_first;
    int cur_scope = 0;
    int i;
    int ret = -1;

    if (!ctx || !var_name || !var_name[0])
        return -1;
    rt = ctx->rt;
    s = qjs_debug_session_active(rt) ? rt->debugger->head.active_session : NULL;
    sf = qjs_dbg_get_sf_at(rt, frame_idx);
    if (!sf || JS_VALUE_GET_TAG(sf->cur_func) != JS_TAG_OBJECT)
        return -1;
    df = qjs_dbg_find_debug_frame(rt, sf);
    p = JS_VALUE_GET_OBJ(sf->cur_func);
    if (!js_class_has_bytecode(p->class_id))
        return -1;
    b = p->u.func.function_bytecode;
    {
        JSContext *frame_ctx = b->realm ? b->realm : ctx;
        m = qjs_dbg_find_bc_meta(s, b);
        pc_off = qjs_dbg_frame_pc_offset(s, frame_idx, sf, b);
        scope_first = qjs_dbg_lookup_scope_first(m, pc_off);
        atom = JS_NewAtom(frame_ctx, var_name);
        if (atom == JS_ATOM_NULL)
            return -1;

        /* Match scope_number ordering identical to QJS_DebugGetFrameScopes. */
        {
            bool has_block = false;
            if (scope_first >= 0 && b->vardefs) {
                int idx = scope_first;
                while (idx >= 0 && idx < b->var_count) {
                    JSVarDef *vd = &b->vardefs[b->arg_count + idx];
                    if (vd->scope_level > 0 && !qjs_dbg_is_internal_var(vd->var_name) &&
                        !JS_IsUninitialized(sf->var_buf[idx])) {
                        has_block = true;
                        break;
                    }
                    idx = vd->scope_next;
                }
            }
            if (has_block) {
                if (scope_number == cur_scope) {
                    int idx = scope_first;
                    while (idx >= 0 && idx < b->var_count) {
                        JSVarDef *vd = &b->vardefs[b->arg_count + idx];
                        if (vd->scope_level > 0 && vd->var_name == atom) {
                            /* Reject internal, const, or uninitialized (TDZ) bindings. */
                            if (qjs_dbg_is_internal_var(vd->var_name) || vd->is_const ||
                                JS_IsUninitialized(sf->var_buf[idx]))
                                goto done;
                            set_value(frame_ctx, &sf->var_buf[idx], js_dup(new_val));
                            ret = 0;
                            goto done;
                        }
                        idx = vd->scope_next;
                    }
                    goto done;
                }
                cur_scope++;
            }
        }

        /* Local scope */
        if (scope_number == cur_scope) {
            if (b->vardefs) {
                for (i = 0; i < b->var_count; i++) {
                    JSVarDef *vd = &b->vardefs[b->arg_count + i];
                    if (vd->scope_level == 0 && vd->var_name == atom) {
                        if (qjs_dbg_is_internal_var(vd->var_name) || vd->is_const ||
                            JS_IsUninitialized(sf->var_buf[i]))
                            goto done;
                        set_value(frame_ctx, &sf->var_buf[i], js_dup(new_val));
                        ret = 0;
                        goto done;
                    }
                }
                /* Require positive debug-frame ownership proof before mutating arg_buf. */
                if (df && !df->is_readonly_args) {
                    for (i = 0; i < b->arg_count; i++) {
                        JSVarDef *vd = &b->vardefs[i];
                        if (vd->var_name == atom && i < sf->arg_count) {
                            if (vd->is_const || JS_IsUninitialized(sf->arg_buf[i]))
                                goto done;
                            set_value(frame_ctx, &sf->arg_buf[i], js_dup(new_val));
                            ret = 0;
                            goto done;
                        }
                    }
                }
            }
            goto done;
        }
        cur_scope++;

        /* Closure scope */
        {
            bool has_closure = false;
            if (b->closure_var_count > 0 && p->u.func.var_refs) {
                for (i = 0; i < b->closure_var_count; i++) {
                    if (p->u.func.var_refs[i] &&
                        !qjs_dbg_is_internal_var(b->closure_var[i].var_name) &&
                        !JS_IsUninitialized(*p->u.func.var_refs[i]->pvalue)) {
                        has_closure = true;
                        break;
                    }
                }
            }
            if (has_closure) {
                if (scope_number == cur_scope) {
                    for (i = 0; i < b->closure_var_count; i++) {
                        JSClosureVar *cv = &b->closure_var[i];
                        JSVarRef *vr = p->u.func.var_refs[i];
                        if (cv->var_name == atom && vr) {
                            if (qjs_dbg_is_internal_var(cv->var_name) || cv->is_const ||
                                JS_IsUninitialized(*vr->pvalue))
                                goto done;
                            set_value(frame_ctx, vr->pvalue, js_dup(new_val));
                            ret = 0;
                            goto done;
                        }
                    }
                    goto done;
                }
                cur_scope++;
            }
        }

        /* Global scope (always mutates target frame's Realm, never caller ctx).
         * Isolate exceptions & re-entrant debugger eval state (matching QJS_DebugCallIsolated)
         * so read-only globals or throwing setters never leak TypeError or clobber a paused
         * exception. */
        if (scope_number == cur_scope) {
            JSRuntime *frame_rt = frame_ctx->rt;
            QJSDebugHost *dbg_host = NULL;
            QJSDebugSession *eval_session = NULL;
            QJSDebugEvalGuard guard;
            JSValue saved_exc;
            JSValue saved_bt;
            bool saved_in_bt;

            if (qjs_debug_session_active(frame_rt)) {
                dbg_host = frame_rt->debugger;
                eval_session = dbg_host->head.active_session;
                eval_session->eval_ref_count++;
                eval_session->in_debug_eval++;
                if (eval_session->in_debug_eval == 1 && eval_session->signal)
                    qjs_dbg_store_release(&eval_session->signal->abort_eval, 0u);
                guard.prev = dbg_host->head.eval_top;
                guard.session = eval_session;
                dbg_host->head.eval_top = &guard;
            }

            saved_exc = frame_rt->current_exception;
            frame_rt->current_exception = JS_UNINITIALIZED;
            saved_bt = frame_ctx->error_back_trace;
            frame_ctx->error_back_trace = JS_UNDEFINED;
            saved_in_bt = frame_rt->in_build_stack_trace;
            frame_rt->in_build_stack_trace = false;

            if (JS_SetProperty(frame_ctx, frame_ctx->global_obj, atom, js_dup(new_val)) >= 0)
                ret = 0;

            JS_FreeValueRT(frame_rt, frame_ctx->error_back_trace);
            frame_ctx->error_back_trace = saved_bt;
            frame_rt->in_build_stack_trace = saved_in_bt;
            JS_FreeValueRT(frame_rt, frame_rt->current_exception);
            frame_rt->current_exception = saved_exc;

            if (eval_session) {
                dbg_host->head.eval_top = guard.prev;
                eval_session->in_debug_eval--;
                qjs_dbg_session_release(frame_rt, eval_session);
            }
        }
    done:
        JS_FreeAtom(frame_ctx, atom);
    }
    return ret;
}

/* Safe tag+payload snapshot comparison without reading uninitialized union padding. */
static uint64_t qjs_dbg_val_payload_bits(JSValueConst v)
{
    int64_t tag = JS_VALUE_GET_TAG(v);
    if (tag == JS_TAG_FLOAT64) {
        double d = JS_VALUE_GET_FLOAT64(v);
        uint64_t u = 0;
        memcpy(&u, &d, sizeof(u));
        return u;
    }
    if (tag == JS_TAG_INT || tag == JS_TAG_BOOL || tag == JS_TAG_CATCH_OFFSET)
        return (uint64_t)(uint32_t)JS_VALUE_GET_INT(v);
    if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED || tag == JS_TAG_UNINITIALIZED ||
        tag == JS_TAG_EXCEPTION)
        return 0u;
    return (uint64_t)(uintptr_t)JS_VALUE_GET_PTR(v);
}

static bool qjs_dbg_val_raw_same(JSValueConst v, int64_t orig_tag, uint64_t orig_bits)
{
    if (JS_VALUE_GET_TAG(v) != orig_tag)
        return false;
    return qjs_dbg_val_payload_bits(v) == orig_bits;
}

typedef struct QJSDebugWritebackItem {
    JSVarRef *var_ref;
    uint16_t var_idx;
    uint8_t is_arg;
    int64_t orig_tag;
    uint64_t orig_bits;
} QJSDebugWritebackItem;

static bool qjs_dbg_bytecode_has_this(const JSFunctionBytecode *b)
{
    int i;
    if (b->vardefs) {
        for (i = 0; i < b->var_count; i++) {
            if (b->vardefs[b->arg_count + i].var_name == JS_ATOM_this)
                return true;
        }
    }
    for (i = 0; i < b->closure_var_count; i++) {
        if (b->closure_var[i].var_name == JS_ATOM_this)
            return true;
    }
    return false;
}

JS_EXTERN int QJS_DebugEvalInFrame(JSContext *ctx, uint32_t frame_idx, const char *expr,
                                   size_t expr_len, QJSDebugEvalResult *out_res)
{
    JSRuntime *rt;
    QJSDebugHost *host;
    QJSDebugSession *eval_session;
    QJSDebugEvalGuard guard;
    JSStackFrame *target_sf;
    JSStackFrame *saved_top_sf;
    QJSDebugFrame *target_df;
    JSObject *target_p;
    JSFunctionBytecode *target_b;
    QJSDebugBytecodeMeta *target_m;
    uint32_t pc_off;
    int scope_idx;
    JSValue saved_exc;
    JSValue saved_caller_bt;
    JSValue saved_frame_bt = JS_UNDEFINED;
    bool saved_in_bt;
    JSContext *frame_ctx;
    JSValueConst call_this;
    JSValue fun_obj = JS_UNDEFINED;
    JSValue eval_func = JS_UNDEFINED;
    JSValue ret = JS_UNDEFINED;
    QJSDebugWritebackItem *wb = NULL;
    uint32_t wb_len = 0;
    uint32_t i;
    int rc = 0;

    if (!out_res)
        return -1;
    out_res->value = JS_UNDEFINED;
    out_res->exception = JS_UNDEFINED;
    out_res->threw = -1;

    if (!ctx || !expr)
        return -1;
    rt = ctx->rt;
    if (!qjs_debug_session_active(rt))
        return -1;
    host = rt->debugger;
    eval_session = host->head.active_session;

    target_sf = qjs_dbg_get_sf_at(rt, frame_idx);
    if (!target_sf || JS_VALUE_GET_TAG(target_sf->cur_func) != JS_TAG_OBJECT)
        return -1;
    target_df = qjs_dbg_find_debug_frame(rt, target_sf);
    /* Require positive debug-frame ownership proof (reject hot-attached pre-existing frames). */
    if (!target_df || target_df->is_readonly_args)
        return -1;
    target_p = JS_VALUE_GET_OBJ(target_sf->cur_func);
    if (!js_class_has_bytecode(target_p->class_id))
        return -1;
    target_b = target_p->u.func.function_bytecode;
    frame_ctx = target_b->realm ? target_b->realm : ctx;
    target_m = qjs_dbg_find_bc_meta(eval_session, target_b);
    pc_off = qjs_dbg_frame_pc_offset(eval_session, frame_idx, target_sf, target_b);
    scope_idx = qjs_dbg_lookup_scope_first(target_m, pc_off);
    call_this = target_df->this_obj;

    /* 1. Pin eval_session so mid-Watch detach defers session free until unified cleanup. */
    eval_session->eval_ref_count++;
    eval_session->in_debug_eval++;
    guard.prev = host->head.eval_top;
    guard.session = eval_session;
    host->head.eval_top = &guard;
    qjs_dbg_store_release(&eval_session->signal->abort_eval, 0u);

    /* 2. Save & clear original program exception A (sets JS_UNINITIALIZED!) and backtraces
     *    on BOTH caller ctx and target frame_ctx when inspecting across Realms. */
    saved_exc = JS_GetException(ctx);
    saved_caller_bt = ctx->error_back_trace;
    ctx->error_back_trace = JS_UNDEFINED;
    if (frame_ctx != ctx) {
        saved_frame_bt = frame_ctx->error_back_trace;
        frame_ctx->error_back_trace = JS_UNDEFINED;
    }
    saved_in_bt = rt->in_build_stack_trace;
    rt->in_build_stack_trace = false;
    saved_top_sf = rt->current_stack_frame;
    qjs_dbg_materialize_elided_arguments(frame_ctx, target_sf, target_b, pc_off);

    /* 3. Compile expression in target frame's Realm, lexical & closure scope. */
    host->head.debug_eval_force_this = qjs_dbg_bytecode_has_this(target_b) ? 0 : 1;
    rt->current_stack_frame = target_sf;
    fun_obj = __JS_EvalInternal(frame_ctx, call_this, expr, expr_len, "<debug-eval>", 1,
                                JS_EVAL_TYPE_DIRECT | JS_EVAL_FLAG_COMPILE_ONLY, scope_idx);
    host->head.debug_eval_force_this = 0;
    rt->current_stack_frame = saved_top_sf;

    if (JS_IsException(fun_obj)) {
        out_res->exception = JS_GetException(frame_ctx);
        out_res->value = JS_UNDEFINED;
        out_res->threw = 1;
        goto cleanup;
    }

    /* 4. Bind closure variables to target_sf & target_p->u.func.var_refs in target Realm. */
    eval_func = js_closure(frame_ctx, fun_obj, target_p->u.func.var_refs, target_sf);
    fun_obj = JS_UNDEFINED; /* consumed by js_closure */
    if (JS_IsException(eval_func)) {
        out_res->exception = JS_GetException(frame_ctx);
        out_res->value = JS_UNDEFINED;
        out_res->threw = 1;
        goto cleanup;
    }

    /* 5. Snapshot detached writeback candidates ONLY for uncaptured LOCAL / ARG slots. */
    {
        JSObject *ep = JS_VALUE_GET_OBJ(eval_func);
        JSFunctionBytecode *eb = ep->u.func.function_bytecode;
        if (eb->closure_var_count > 0 && ep->u.func.var_refs && target_b->vardefs) {
            wb = (QJSDebugWritebackItem *)malloc((size_t)eb->closure_var_count * sizeof(*wb));
            if (!wb) {
                rc = -1;
                out_res->threw = -1;
                goto cleanup;
            }
            for (i = 0; i < (uint32_t)eb->closure_var_count; i++) {
                JSClosureVar *cv = &eb->closure_var[i];
                JSVarRef *vr = ep->u.func.var_refs[i];
                JSVarDef *vd;
                if (!vr || !vr->is_detached)
                    continue;
                if (cv->closure_type != JS_CLOSURE_LOCAL && cv->closure_type != JS_CLOSURE_ARG)
                    continue; /* NEVER write back JS_CLOSURE_REF / JS_CLOSURE_GLOBAL_REF */
                if (cv->closure_type == JS_CLOSURE_ARG) {
                    if (cv->var_idx >= target_b->arg_count || cv->var_idx >= target_sf->arg_count)
                        continue;
                    vd = &target_b->vardefs[cv->var_idx];
                } else {
                    if (cv->var_idx >= target_b->var_count)
                        continue;
                    vd = &target_b->vardefs[target_b->arg_count + cv->var_idx];
                }
                if (vd->is_captured)
                    continue;
                wb[wb_len].var_ref = vr;
                wb[wb_len].var_idx = cv->var_idx;
                wb[wb_len].is_arg = (cv->closure_type == JS_CLOSURE_ARG) ? 1 : 0;
                wb[wb_len].orig_tag = JS_VALUE_GET_TAG(vr->value);
                wb[wb_len].orig_bits = qjs_dbg_val_payload_bits(vr->value);
                wb_len++;
            }
        }
    }

    /* 6. Execute via JS_Call in target Realm (NEVER JS_CallFree: eval_func stays alive). */
    ret = JS_Call(frame_ctx, eval_func, call_this, 0, NULL);
    if (JS_IsException(ret)) {
        out_res->exception = JS_GetException(frame_ctx);
        out_res->value = JS_UNDEFINED;
        out_res->threw = 1;
    } else {
        out_res->value = ret;
        out_res->exception = JS_UNDEFINED;
        out_res->threw = 0;
    }

    /* 7. Commit mutated uncaptured LOCAL/ARG slots back to target_sf before freeing eval_func. */
    for (i = 0; i < wb_len; i++) {
        JSVarRef *vr = wb[i].var_ref;
        if (!qjs_dbg_val_raw_same(vr->value, wb[i].orig_tag, wb[i].orig_bits)) {
            JSValue *slot = wb[i].is_arg ? &target_sf->arg_buf[wb[i].var_idx]
                                         : &target_sf->var_buf[wb[i].var_idx];
            set_value(frame_ctx, slot, js_dup(vr->value));
        }
    }

cleanup:
    free(wb);
    JS_FreeValue(frame_ctx, eval_func);
    JS_FreeValue(frame_ctx, fun_obj);

    /* 8. Unified restoration of frame, exception A, both Realm backtraces & session pin. */
    host->head.eval_top = guard.prev;
    host->head.debug_eval_force_this = 0;
    rt->current_stack_frame = saved_top_sf;

    if (frame_ctx != ctx) {
        JS_FreeValueRT(rt, frame_ctx->error_back_trace);
        frame_ctx->error_back_trace = saved_frame_bt;
    }
    JS_FreeValueRT(rt, ctx->error_back_trace);
    ctx->error_back_trace = saved_caller_bt;
    rt->in_build_stack_trace = saved_in_bt;
    JS_FreeValueRT(rt, rt->current_exception);
    rt->current_exception = saved_exc;

    eval_session->in_debug_eval--;
    qjs_dbg_session_release(rt, eval_session);
    return rc;
}

/* --- Valid RFC 8259 UTF-8 JSON string emitter (escapes lone UTF-16 surrogates as \uXXXX) --- */

typedef struct QJSDebugJsonBuf {
    char buf[512];
    size_t len;
    QJSDebugWriteFn write_fn;
    void *opaque;
    int err;
} QJSDebugJsonBuf;

static void qjs_dbg_jbuf_flush(QJSDebugJsonBuf *jb)
{
    if (jb->len > 0 && !jb->err) {
        if (jb->write_fn(jb->buf, jb->len, jb->opaque) < 0)
            jb->err = 1;
        jb->len = 0;
    }
}

static void qjs_dbg_jbuf_put(QJSDebugJsonBuf *jb, const char *s, size_t n)
{
    if (jb->err)
        return;
    if (jb->len + n > sizeof(jb->buf)) {
        qjs_dbg_jbuf_flush(jb);
        if (jb->err)
            return;
        if (n >= sizeof(jb->buf)) {
            if (jb->write_fn(s, n, jb->opaque) < 0)
                jb->err = 1;
            return;
        }
    }
    memcpy(jb->buf + jb->len, s, n);
    jb->len += n;
}

static void qjs_dbg_jbuf_putc(QJSDebugJsonBuf *jb, char c)
{
    qjs_dbg_jbuf_put(jb, &c, 1);
}

static void qjs_dbg_jbuf_put_u_escape(QJSDebugJsonBuf *jb, uint16_t cu)
{
    static const char hex[] = "0123456789abcdef";
    char esc[6];
    esc[0] = '\\';
    esc[1] = 'u';
    esc[2] = hex[(cu >> 12) & 0xFu];
    esc[3] = hex[(cu >> 8) & 0xFu];
    esc[4] = hex[(cu >> 4) & 0xFu];
    esc[5] = hex[cu & 0xFu];
    qjs_dbg_jbuf_put(jb, esc, 6);
}

static void qjs_dbg_jbuf_put_cp_utf8(QJSDebugJsonBuf *jb, uint32_t cp)
{
    char tmp[4];
    if (cp < 0x80u) {
        if (cp == '"') {
            qjs_dbg_jbuf_put(jb, "\\\"", 2);
        } else if (cp == '\\') {
            qjs_dbg_jbuf_put(jb, "\\\\", 2);
        } else if (cp == '\b') {
            qjs_dbg_jbuf_put(jb, "\\b", 2);
        } else if (cp == '\f') {
            qjs_dbg_jbuf_put(jb, "\\f", 2);
        } else if (cp == '\n') {
            qjs_dbg_jbuf_put(jb, "\\n", 2);
        } else if (cp == '\r') {
            qjs_dbg_jbuf_put(jb, "\\r", 2);
        } else if (cp == '\t') {
            qjs_dbg_jbuf_put(jb, "\\t", 2);
        } else if (cp < 0x20u) {
            qjs_dbg_jbuf_put_u_escape(jb, (uint16_t)cp);
        } else {
            qjs_dbg_jbuf_putc(jb, (char)cp);
        }
    } else if (cp < 0x800u) {
        tmp[0] = (char)(0xC0u | (cp >> 6));
        tmp[1] = (char)(0x80u | (cp & 0x3Fu));
        qjs_dbg_jbuf_put(jb, tmp, 2);
    } else if (cp < 0x10000u) {
        tmp[0] = (char)(0xE0u | (cp >> 12));
        tmp[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[2] = (char)(0x80u | (cp & 0x3Fu));
        qjs_dbg_jbuf_put(jb, tmp, 3);
    } else {
        tmp[0] = (char)(0xF0u | (cp >> 18));
        tmp[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        tmp[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[3] = (char)(0x80u | (cp & 0x3Fu));
        qjs_dbg_jbuf_put(jb, tmp, 4);
    }
}

JS_EXTERN int QJS_DebugWriteJsonString(JSContext *ctx, JSValueConst val, QJSDebugWriteFn write_fn,
                                       void *opaque)
{
    JSValue flat = JS_UNDEFINED;
    bool owned = false;
    JSString *p;
    QJSDebugJsonBuf jb;
    uint32_t i;

    if (!ctx || !write_fn)
        return -1;
    if (JS_VALUE_GET_TAG(val) == JS_TAG_STRING) {
        p = JS_VALUE_GET_STRING(val);
    } else if (JS_VALUE_GET_TAG(val) == JS_TAG_STRING_ROPE) {
        StringBuffer sb;
        if (string_buffer_init(ctx, &sb, (int)JS_VALUE_GET_STRING_ROPE(val)->len) < 0)
            return -1;
        if (string_buffer_concat_value(&sb, val) < 0) {
            string_buffer_free(&sb);
            return -1;
        }
        flat = string_buffer_end(&sb);
        if (JS_IsException(flat))
            return -1;
        owned = true;
        p = JS_VALUE_GET_STRING(flat);
    } else {
        flat = JS_ToString(ctx, val);
        if (JS_IsException(flat))
            return -1;
        owned = true;
        if (JS_VALUE_GET_TAG(flat) == JS_TAG_STRING_ROPE) {
            StringBuffer sb;
            if (string_buffer_init(ctx, &sb, (int)JS_VALUE_GET_STRING_ROPE(flat)->len) < 0) {
                JS_FreeValue(ctx, flat);
                return -1;
            }
            if (string_buffer_concat_value(&sb, flat) < 0) {
                string_buffer_free(&sb);
                JS_FreeValue(ctx, flat);
                return -1;
            }
            JS_FreeValue(ctx, flat);
            flat = string_buffer_end(&sb);
            if (JS_IsException(flat))
                return -1;
        }
        p = JS_VALUE_GET_STRING(flat);
    }

    jb.len = 0;
    jb.write_fn = write_fn;
    jb.opaque = opaque;
    jb.err = 0;
    qjs_dbg_jbuf_putc(&jb, '"');
    if (!p->is_wide_char) {
        const uint8_t *s8 = str8(p);
        for (i = 0; i < p->len && !jb.err; i++)
            qjs_dbg_jbuf_put_cp_utf8(&jb, (uint32_t)s8[i]);
    } else {
        const uint16_t *s16 = str16(p);
        for (i = 0; i < p->len && !jb.err; i++) {
            uint16_t c = s16[i];
            if (c >= 0xD800u && c <= 0xDBFFu) {
                if (i + 1 < p->len && s16[i + 1] >= 0xDC00u && s16[i + 1] <= 0xDFFFu) {
                    uint32_t cp = 0x10000u + ((((uint32_t)c - 0xD800u) << 10) |
                                              ((uint32_t)s16[i + 1] - 0xDC00u));
                    qjs_dbg_jbuf_put_cp_utf8(&jb, cp);
                    i++;
                } else {
                    qjs_dbg_jbuf_put_u_escape(&jb, c);
                }
            } else if (c >= 0xDC00u && c <= 0xDFFFu) {
                qjs_dbg_jbuf_put_u_escape(&jb, c);
            } else {
                qjs_dbg_jbuf_put_cp_utf8(&jb, (uint32_t)c);
            }
        }
    }
    qjs_dbg_jbuf_putc(&jb, '"');
    qjs_dbg_jbuf_flush(&jb);

    if (owned)
        JS_FreeValue(ctx, flat);
    return jb.err ? -1 : 0;
}

/* --- Chained Promise hook (preserves host JS_SetPromiseHook) --- */

static void qjs_debug_chained_promise_hook(JSContext *ctx, JSPromiseHookType type,
                                           JSValueConst promise, JSValueConst parent_promise,
                                           void *opaque)
{
    JSRuntime *rt = (JSRuntime *)opaque;
    QJSDebugHost *host;
    JSPromiseHook *host_fn = NULL;
    void *host_op = NULL;

    if (!rt)
        return;
    host = rt->debugger;
    if (host) {
        host_fn = host->saved_host_promise_hook;
        host_op = host->saved_host_promise_hook_opaque;
    }
    if (host_fn)
        host_fn(ctx, type, promise, parent_promise, host_op);

    host = rt->debugger;
    if (host && host->dbg_promise_hook && qjs_debug_session_active(rt) && !qjs_debug_in_eval(rt) &&
        !host->head.active_session->in_pause) {
        host->dbg_promise_hook(ctx, type, promise, parent_promise, host->dbg_promise_hook_opaque);
    }
}

static void qjs_debug_intercept_set_promise_hook(JSRuntime *rt, JSPromiseHook *hook, void *opaque)
{
    if (!rt)
        return;
    if (rt->debugger && rt->debugger->promise_hook_chained) {
        rt->debugger->saved_host_promise_hook = hook;
        rt->debugger->saved_host_promise_hook_opaque = opaque;
        return;
    }
    rt->promise_hook = hook;
    rt->promise_hook_opaque = opaque;
}

JS_EXTERN int QJS_DebugSetPromiseHook(JSRuntime *rt, JSPromiseHook *hook, void *opaque)
{
    QJSDebugHost *host;
    if (!rt || !qjs_debug_session_active(rt))
        return -1;
    host = rt->debugger;
    if (!hook) {
        if (host->promise_hook_chained) {
            rt->promise_hook = host->saved_host_promise_hook;
            rt->promise_hook_opaque = host->saved_host_promise_hook_opaque;
            host->saved_host_promise_hook = NULL;
            host->saved_host_promise_hook_opaque = NULL;
            host->dbg_promise_hook = NULL;
            host->dbg_promise_hook_opaque = NULL;
            host->promise_hook_chained = 0;
        }
        return 0;
    }
    if (!host->promise_hook_chained) {
        host->saved_host_promise_hook = rt->promise_hook;
        host->saved_host_promise_hook_opaque = rt->promise_hook_opaque;
        host->promise_hook_chained = 1;
        rt->promise_hook = qjs_debug_chained_promise_hook;
        rt->promise_hook_opaque = rt;
    }
    host->dbg_promise_hook = hook;
    host->dbg_promise_hook_opaque = opaque;
    return 0;
}

static bool qjs_debug_promise_reaction_enter(JSContext *ctx, JSValueConst resolve_func,
                                             JSValueConst handler)
{
    JSRuntime *rt;
    QJSDebugHost *host;
    JSValueConst prom = JS_UNDEFINED;

    if (!ctx)
        return false;
    rt = ctx->rt;
    if (likely(!qjs_debug_session_active(rt)))
        return false;
    host = rt->debugger;
    if (!host->dbg_promise_hook || qjs_debug_in_eval(rt) || host->head.active_session->in_pause)
        return false;

    if (JS_VALUE_GET_TAG(resolve_func) == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(resolve_func);
        if ((p->class_id == JS_CLASS_PROMISE_RESOLVE_FUNCTION ||
             p->class_id == JS_CLASS_PROMISE_REJECT_FUNCTION) &&
            p->u.promise_function_data != NULL) {
            prom = p->u.promise_function_data->promise;
        }
    }
    if (JS_IsUndefined(prom) && JS_VALUE_GET_TAG(handler) == JS_TAG_OBJECT) {
        JSObject *hp = JS_VALUE_GET_OBJ(handler);
        if ((hp->class_id == JS_CLASS_ASYNC_FUNCTION_RESOLVE ||
             hp->class_id == JS_CLASS_ASYNC_FUNCTION_REJECT) &&
            hp->u.async_function_data != NULL) {
            JSValueConst rf = hp->u.async_function_data->resolving_funcs[0];
            if (JS_VALUE_GET_TAG(rf) == JS_TAG_OBJECT) {
                JSObject *rp = JS_VALUE_GET_OBJ(rf);
                if ((rp->class_id == JS_CLASS_PROMISE_RESOLVE_FUNCTION ||
                     rp->class_id == JS_CLASS_PROMISE_REJECT_FUNCTION) &&
                    rp->u.promise_function_data != NULL) {
                    prom = rp->u.promise_function_data->promise;
                }
            }
        }
    }
    if (JS_VALUE_GET_TAG(prom) != JS_TAG_OBJECT)
        return false;
    host->dbg_promise_hook(ctx, JS_PROMISE_HOOK_BEFORE, prom, JS_UNDEFINED,
                           host->dbg_promise_hook_opaque);
    return true;
}

static void qjs_debug_promise_reaction_leave(JSContext *ctx, bool entered)
{
    JSRuntime *rt;
    QJSDebugHost *host;
    if (!entered || !ctx)
        return;
    rt = ctx->rt;
    if (!qjs_debug_session_active(rt))
        return;
    host = rt->debugger;
    if (!host->dbg_promise_hook || qjs_debug_in_eval(rt) || host->head.active_session->in_pause)
        return;
    host->dbg_promise_hook(ctx, JS_PROMISE_HOOK_AFTER, JS_UNDEFINED, JS_UNDEFINED,
                           host->dbg_promise_hook_opaque);
}

/* --- Side-effect-free Map/Set & Proxy inspection --- */

JS_EXTERN int QJS_DebugGetCollectionEntries(JSContext *ctx, JSValueConst val,
                                            QJSDebugCollectionEntry *out_entries,
                                            uint32_t max_entries, uint32_t *out_count,
                                            uint32_t *out_total_count)
{
    JSObject *p;
    JSMapState *ms;
    struct list_head *el;
    uint32_t count = 0;
    uint32_t total = 0;
    bool is_set;

    if (!ctx || JS_VALUE_GET_TAG(val) != JS_TAG_OBJECT)
        return -1;
    p = JS_VALUE_GET_OBJ(val);
    if (p->class_id != JS_CLASS_MAP && p->class_id != JS_CLASS_SET)
        return -1;
    ms = p->u.map_state;
    if (!ms)
        return -1;
    is_set = (p->class_id == JS_CLASS_SET);

    list_for_each(el, &ms->records)
    {
        JSMapRecord *mr = list_entry(el, JSMapRecord, link);
        if (mr->empty)
            continue;
        if (out_entries && count < max_entries) {
            if (is_set) {
                out_entries[count].key = JS_UNDEFINED;
                out_entries[count].value = JS_DupValue(ctx, mr->key);
            } else {
                out_entries[count].key = JS_DupValue(ctx, mr->key);
                out_entries[count].value = JS_DupValue(ctx, mr->value);
            }
            count++;
        }
        total++;
    }
    if (out_count)
        *out_count = count;
    if (out_total_count)
        *out_total_count = total;
    return 0;
}

JS_EXTERN int QJS_DebugGetProxyInfo(JSContext *ctx, JSValueConst val, JSValue *out_target,
                                    JSValue *out_handler, int *out_is_revoked)
{
    JSObject *p;
    JSProxyData *pd;

    if (!ctx || JS_VALUE_GET_TAG(val) != JS_TAG_OBJECT)
        return -1;
    p = JS_VALUE_GET_OBJ(val);
    if (p->class_id != JS_CLASS_PROXY)
        return -1;
    pd = p->u.proxy_data;
    if (!pd)
        return -1;
    if (out_is_revoked)
        *out_is_revoked = pd->is_revoked ? 1 : 0;
    if (out_target)
        *out_target = pd->is_revoked ? JS_NULL : JS_DupValue(ctx, pd->target);
    if (out_handler)
        *out_handler = pd->is_revoked ? JS_NULL : JS_DupValue(ctx, pd->handler);
    return 0;
}

/* --- Isolated global eval & function call (dual-exception + backtrace safe) --- */

JS_EXTERN int QJS_DebugEvalIsolated(JSContext *ctx, const char *expr, size_t expr_len,
                                    int eval_flags, QJSDebugEvalResult *out_res)
{
    JSRuntime *rt;
    QJSDebugHost *host = NULL;
    QJSDebugSession *eval_session = NULL;
    QJSDebugEvalGuard guard = {NULL, NULL};
    JSValue saved_exc;
    JSValue saved_bt;
    bool saved_in_bt;
    JSValue ret;

    if (!out_res)
        return -1;
    out_res->value = JS_UNDEFINED;
    out_res->exception = JS_UNDEFINED;
    out_res->threw = -1;
    if (!ctx || !expr)
        return -1;

    rt = ctx->rt;
    if (qjs_debug_session_active(rt)) {
        host = rt->debugger;
        eval_session = host->head.active_session;
        eval_session->eval_ref_count++;
        eval_session->in_debug_eval++;
        if (eval_session->in_debug_eval == 1 && eval_session->signal)
            qjs_dbg_store_release(&eval_session->signal->abort_eval, 0u);
        guard.prev = host->head.eval_top;
        guard.session = eval_session;
        host->head.eval_top = &guard;
    }

    saved_exc = rt->current_exception;
    rt->current_exception = JS_UNINITIALIZED;
    saved_bt = ctx->error_back_trace;
    ctx->error_back_trace = JS_UNDEFINED;
    saved_in_bt = rt->in_build_stack_trace;
    rt->in_build_stack_trace = false;

    ret = JS_Eval(ctx, expr, expr_len, "<debugger>", eval_flags);
    if (JS_IsException(ret)) {
        out_res->exception = JS_GetException(ctx);
        out_res->value = JS_UNDEFINED;
        out_res->threw = 1;
    } else {
        out_res->value = ret;
        out_res->exception = JS_UNDEFINED;
        out_res->threw = 0;
    }

    JS_FreeValueRT(rt, ctx->error_back_trace);
    ctx->error_back_trace = saved_bt;
    rt->in_build_stack_trace = saved_in_bt;
    JS_FreeValueRT(rt, rt->current_exception);
    rt->current_exception = saved_exc;

    if (eval_session) {
        host->head.eval_top = guard.prev;
        eval_session->in_debug_eval--;
        qjs_dbg_session_release(rt, eval_session);
    }
    return 0;
}

JS_EXTERN int QJS_DebugCallIsolated(JSContext *ctx, JSValueConst func, JSValueConst this_obj,
                                    int argc, JSValueConst *argv, QJSDebugEvalResult *out_res)
{
    JSRuntime *rt;
    QJSDebugHost *host = NULL;
    QJSDebugSession *eval_session = NULL;
    QJSDebugEvalGuard guard = {NULL, NULL};
    JSValue saved_exc;
    JSValue saved_bt;
    bool saved_in_bt;
    JSValue ret;

    if (!out_res)
        return -1;
    out_res->value = JS_UNDEFINED;
    out_res->exception = JS_UNDEFINED;
    out_res->threw = -1;
    if (!ctx)
        return -1;

    rt = ctx->rt;
    if (qjs_debug_session_active(rt)) {
        host = rt->debugger;
        eval_session = host->head.active_session;
        eval_session->eval_ref_count++;
        eval_session->in_debug_eval++;
        if (eval_session->in_debug_eval == 1 && eval_session->signal)
            qjs_dbg_store_release(&eval_session->signal->abort_eval, 0u);
        guard.prev = host->head.eval_top;
        guard.session = eval_session;
        host->head.eval_top = &guard;
    }

    saved_exc = rt->current_exception;
    rt->current_exception = JS_UNINITIALIZED;
    saved_bt = ctx->error_back_trace;
    ctx->error_back_trace = JS_UNDEFINED;
    saved_in_bt = rt->in_build_stack_trace;
    rt->in_build_stack_trace = false;

    ret = JS_Call(ctx, func, this_obj, argc, argv);
    if (JS_IsException(ret)) {
        out_res->exception = JS_GetException(ctx);
        out_res->value = JS_UNDEFINED;
        out_res->threw = 1;
    } else {
        out_res->value = ret;
        out_res->exception = JS_UNDEFINED;
        out_res->threw = 0;
    }

    JS_FreeValueRT(rt, ctx->error_back_trace);
    ctx->error_back_trace = saved_bt;
    rt->in_build_stack_trace = saved_in_bt;
    JS_FreeValueRT(rt, rt->current_exception);
    rt->current_exception = saved_exc;

    if (eval_session) {
        host->head.eval_top = guard.prev;
        eval_session->in_debug_eval--;
        qjs_dbg_session_release(rt, eval_session);
    }
    return 0;
}

/* --- Live Context Enumeration, Creation Callback & Runtime Cleanup Fallback --- */

JS_EXTERN int QJS_DebugGetContexts(JSRuntime *rt, JSContext **out_ctxs, uint32_t max_ctxs,
                                   uint32_t *out_count)
{
    struct list_head *el;
    JSContext *primary = NULL;
    uint32_t total = 0;

    if (out_count)
        *out_count = 0;
    if (!rt)
        return -1;
    if (qjs_debug_session_active(rt))
        primary = rt->debugger->head.active_session->primary_ctx;

    /* Emit primary_ctx first if it is live in rt->context_list. */
    if (primary) {
        list_for_each(el, &rt->context_list)
        {
            JSContext *c = list_entry(el, JSContext, link);
            if (c == primary) {
                if (out_ctxs && total < max_ctxs)
                    out_ctxs[total] = c;
                total++;
                break;
            }
        }
    }
    list_for_each(el, &rt->context_list)
    {
        JSContext *c = list_entry(el, JSContext, link);
        if (c == primary)
            continue;
        if (out_ctxs && total < max_ctxs)
            out_ctxs[total] = c;
        total++;
    }
    if (out_count)
        *out_count = total;
    return 0;
}

JS_EXTERN int QJS_DebugSetContextCreatedCallback(JSRuntime *rt, QJSDebugContextCreatedCallback cb,
                                                 void *opaque)
{
    QJSDebugSession *s;
    if (!rt || !qjs_debug_session_active(rt))
        return -1;
    s = rt->debugger->head.active_session;
    s->ctx_created_cb = cb;
    s->ctx_created_opaque = opaque;
    return 0;
}

JS_EXTERN int QJS_DebugAddContextDestroyedCallback(JSRuntime *rt,
                                                   QJSDebugContextDestroyedCallback cb,
                                                   void *opaque)
{
    QJSDebugHost *host;
    uint32_t i;
    if (!rt || !cb)
        return -1;
    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return -1;
    for (i = 0; i < host->ctx_destroyed_len; i++) {
        if (host->ctx_destroyed_listeners[i].cb == cb &&
            host->ctx_destroyed_listeners[i].opaque == opaque)
            return 0;
    }
    if (host->ctx_destroyed_len == host->ctx_destroyed_cap) {
        uint32_t new_cap = host->ctx_destroyed_cap ? host->ctx_destroyed_cap * 2 : 4;
        QJSDebugCtxDestroyedListener *grown;
        if (new_cap <= host->ctx_destroyed_cap || new_cap > UINT32_MAX / (uint32_t)sizeof(*grown))
            return -1;
        grown = (QJSDebugCtxDestroyedListener *)realloc(host->ctx_destroyed_listeners,
                                                        (size_t)new_cap * sizeof(*grown));
        if (!grown)
            return -1;
        host->ctx_destroyed_listeners = grown;
        host->ctx_destroyed_cap = new_cap;
    }
    host->ctx_destroyed_listeners[host->ctx_destroyed_len].cb = cb;
    host->ctx_destroyed_listeners[host->ctx_destroyed_len].opaque = opaque;
    host->ctx_destroyed_listeners[host->ctx_destroyed_len].seq = ++host->ctx_destroyed_next_seq;
    host->ctx_destroyed_len++;
    return 0;
}

JS_EXTERN int QJS_DebugRemoveContextDestroyedCallback(JSRuntime *rt,
                                                      QJSDebugContextDestroyedCallback cb,
                                                      void *opaque)
{
    QJSDebugHost *host;
    uint32_t i;
    if (!rt || !cb)
        return -1;
    host = rt->debugger;
    if (!host)
        return 0;
    for (i = 0; i < host->ctx_destroyed_len; i++) {
        if (host->ctx_destroyed_listeners[i].cb == cb &&
            host->ctx_destroyed_listeners[i].opaque == opaque) {
            if (host->ctx_destroyed_dispatch_depth > 0) {
                host->ctx_destroyed_listeners[i].cb = NULL;
                host->ctx_destroyed_listeners[i].opaque = NULL;
            } else {
                if (i + 1 < host->ctx_destroyed_len) {
                    memmove(&host->ctx_destroyed_listeners[i],
                            &host->ctx_destroyed_listeners[i + 1],
                            (size_t)(host->ctx_destroyed_len - i - 1) *
                                sizeof(*host->ctx_destroyed_listeners));
                }
                host->ctx_destroyed_len--;
            }
            break;
        }
    }
    return 0;
}

JS_EXTERN JSValue QJS_DebugParseBigInt(JSContext *ctx, const char *str, size_t len)
{
    JSRuntime *rt;
    JSValue saved_exc;
    char stack_buf[128];
    char *buf = stack_buf;
    const char *p = NULL;
    JSValue val;

    if (!ctx || !str || len == 0)
        return JS_EXCEPTION;
    rt = ctx->rt;
    saved_exc = rt->current_exception;
    rt->current_exception = JS_NULL;

    if (len >= sizeof(stack_buf)) {
        buf = (char *)malloc(len + 1u);
        if (!buf) {
            rt->current_exception = saved_exc;
            return JS_EXCEPTION;
        }
    }
    memcpy(buf, str, len);
    buf[len] = '\0';

    val = js_atof(ctx, buf, &p, 0, ATOD_INT_ONLY | ATOD_ACCEPT_BIN_OCT | ATOD_TYPE_BIG_INT);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
        val = JS_EXCEPTION;
    } else if (!JS_IsBigInt(val) || !p || (size_t)(p - buf) != len) {
        JS_FreeValue(ctx, val);
        val = JS_EXCEPTION;
    }

    if (buf != stack_buf)
        free(buf);
    rt->current_exception = saved_exc;
    return val;
}

JS_EXTERN int QJS_DebugSetRuntimeCleanup(JSRuntime *rt, JSContext *primary_ctx,
                                         QJSDebugRuntimeCleanupCallback cb, void *opaque)
{
    QJSDebugHost *host;
    if (!rt)
        return -1;
    if (!cb) {
        if (rt->debugger) {
            rt->debugger->cleanup_ctx = NULL;
            rt->debugger->cleanup_cb = NULL;
            rt->debugger->cleanup_opaque = NULL;
        }
        return 0;
    }
    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return -1;
    if (host->cleanup_cb != NULL)
        return -1;
    host->cleanup_ctx = primary_ctx;
    host->cleanup_cb = cb;
    host->cleanup_opaque = opaque;
    return 0;
}

JS_EXTERN int QJS_DebugSetInterruptCallback(JSRuntime *rt, QJSDebugInterruptCallback cb,
                                            void *opaque)
{
    QJSDebugHost *host;
    if (!rt)
        return -1;
    if (!cb) {
        if (rt->debugger) {
            rt->debugger->interrupt_cb = NULL;
            rt->debugger->interrupt_opaque = NULL;
            qjs_dbg_store_release(&rt->debugger->interrupt_pending, 0u);
        }
        return 0;
    }
    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return -1;
    host->interrupt_cb = cb;
    host->interrupt_opaque = opaque;
    qjs_dbg_store_release(&host->interrupt_pending, 0u);
    return 0;
}

JS_EXTERN int QJS_DebugClearInterruptCallbackIfOwner(JSRuntime *rt, QJSDebugInterruptCallback cb,
                                                     void *opaque)
{
    if (!rt)
        return -1;
    if (rt->debugger && rt->debugger->interrupt_cb == cb &&
        rt->debugger->interrupt_opaque == opaque) {
        rt->debugger->interrupt_cb = NULL;
        rt->debugger->interrupt_opaque = NULL;
        qjs_dbg_store_release(&rt->debugger->interrupt_pending, 0u);
        return 1;
    }
    return 0;
}

JS_EXTERN void QJS_DebugSignalInterrupt(JSRuntime *rt)
{
    QJSDebugHost *host;
    if (!rt)
        return;
    host = rt->debugger;
    if (!host)
        return;
    qjs_dbg_store_release(&host->interrupt_pending, 1u);
}

JS_EXTERN int QJS_DebugEvalFunctionIsolated(JSContext *ctx, JSValueConst func_obj,
                                            QJSDebugEvalResult *out_res)
{
    JSRuntime *rt;
    QJSDebugHost *host = NULL;
    QJSDebugSession *eval_session = NULL;
    QJSDebugEvalGuard guard = {NULL, NULL};
    JSValue saved_exc;
    JSValue saved_bt;
    bool saved_in_bt;
    JSValue ret;

    if (!out_res)
        return -1;
    out_res->value = JS_UNDEFINED;
    out_res->exception = JS_UNDEFINED;
    out_res->threw = -1;
    if (!ctx)
        return -1;

    rt = ctx->rt;
    if (qjs_debug_session_active(rt)) {
        host = rt->debugger;
        eval_session = host->head.active_session;
        eval_session->eval_ref_count++;
        eval_session->in_debug_eval++;
        if (eval_session->in_debug_eval == 1 && eval_session->signal)
            qjs_dbg_store_release(&eval_session->signal->abort_eval, 0u);
        guard.prev = host->head.eval_top;
        guard.session = eval_session;
        host->head.eval_top = &guard;
    }

    saved_exc = rt->current_exception;
    rt->current_exception = JS_UNINITIALIZED;
    saved_bt = ctx->error_back_trace;
    ctx->error_back_trace = JS_UNDEFINED;
    saved_in_bt = rt->in_build_stack_trace;
    rt->in_build_stack_trace = false;

    ret = JS_EvalFunction(ctx, JS_DupValue(ctx, func_obj));
    if (JS_IsException(ret)) {
        out_res->exception = JS_GetException(ctx);
        out_res->value = JS_UNDEFINED;
        out_res->threw = 1;
    } else {
        out_res->value = ret;
        out_res->exception = JS_UNDEFINED;
        out_res->threw = 0;
    }

    JS_FreeValueRT(rt, ctx->error_back_trace);
    ctx->error_back_trace = saved_bt;
    rt->in_build_stack_trace = saved_in_bt;
    JS_FreeValueRT(rt, rt->current_exception);
    rt->current_exception = saved_exc;

    if (eval_session) {
        host->head.eval_top = guard.prev;
        eval_session->in_debug_eval--;
        qjs_dbg_session_release(rt, eval_session);
    }
    return 0;
}

#include "src/common/debug/debug-heap.inc"
