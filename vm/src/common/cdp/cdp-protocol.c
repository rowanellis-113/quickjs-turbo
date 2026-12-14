/* Layer 2 CDP Protocol Engine: Runtime, Debugger & Console domains,
 * console hooks, 256-entry ring buffer, and chained Promise async call stacks.
 */

#include "cdp-internal.h"

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/time.h>
#endif

/* --- Shared Utilities --- */

char *cdp_strdup_len(const char *s, size_t n)
{
    char *copy = (char *)malloc(n + 1);
    if (!copy)
        return NULL;
    if (n > 0 && s)
        memcpy(copy, s, n);
    copy[n] = '\0';
    return copy;
}

char *cdp_strdup(const char *s)
{
    if (!s)
        return NULL;
    return cdp_strdup_len(s, strlen(s));
}

double cdp_now_epoch_ms(void)
{
#if defined(_WIN32)
    FILETIME ft;
    ULARGE_INTEGER uli;
    GetSystemTimeAsFileTime(&ft);
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    /* 100-ns intervals since 1601-01-01 -> ms since 1970-01-01 */
    return (double)(uli.QuadPart - UINT64_C(116444736000000000)) / 10000.0;
#else
    struct timeval tv;
    if (gettimeofday(&tv, NULL) == 0)
        return (double)tv.tv_sec * 1000.0 + (double)tv.tv_usec / 1000.0;
    return (double)time(NULL) * 1000.0;
#endif
}

void cdp_notify_signal_update(QJSCdpSession *s, QJSDebugSignal *new_sig)
{
    if (s && s->has_embedder_hooks && s->embedder_hooks.on_signal_update)
        s->embedder_hooks.on_signal_update(new_sig, s->embedder_opaque);
}

void cdp_notify_sampling(QJSCdpSession *s, int active, uint32_t interval_us)
{
    if (s && s->has_embedder_hooks && s->embedder_hooks.on_sampling_change)
        s->embedder_hooks.on_sampling_change(active, interval_us, s->embedder_opaque);
}

void cdp_notify_pause_state(QJSCdpSession *s, int is_paused)
{
    if (s && s->has_embedder_hooks && s->embedder_hooks.on_pause_state_change)
        s->embedder_hooks.on_pause_state_change(s, is_paused, s->embedder_opaque);
}

void cdp_send_buf(QJSCdpSession *s, const CdpStrBuf *sb)
{
    if (!s || s->output_aborted || !s->send_fn || !sb || sb->err || !sb->data || sb->len == 0)
        return;
    s->send_fn(sb->data, sb->len, s->opaque);
}

void cdp_send_event(QJSCdpSession *s, const char *method, const char *params_json,
                    size_t params_len)
{
    CdpStrBuf sb;
    if (!s || !s->client_connected || !s->send_fn)
        return;
    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"method\":");
    cdp_sb_json_cstr(&sb, method);
    cdp_sb_puts(&sb, ",\"params\":");
    if (params_json && params_len > 0)
        cdp_sb_put(&sb, params_json, params_len);
    else
        cdp_sb_puts(&sb, "{}");
    cdp_sb_putc(&sb, '}');
    cdp_send_buf(s, &sb);
    cdp_sb_free(&sb);
}

void cdp_send_event_sb(QJSCdpSession *s, const char *method, const CdpStrBuf *sb)
{
    if (!sb || sb->err)
        return;
    cdp_send_event(s, method, sb->data, sb->len);
}

void cdp_send_result(QJSCdpSession *s, const CdpJsonVal *id_val, const char *result_json,
                     size_t result_len)
{
    CdpStrBuf sb;
    if (!s || !s->send_fn)
        return;
    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"id\":");
    cdp_sb_put_json_val(&sb, id_val);
    cdp_sb_puts(&sb, ",\"result\":");
    if (result_json && result_len > 0)
        cdp_sb_put(&sb, result_json, result_len);
    else
        cdp_sb_puts(&sb, "{}");
    cdp_sb_putc(&sb, '}');
    cdp_send_buf(s, &sb);
    cdp_sb_free(&sb);
}

void cdp_send_result_sb(QJSCdpSession *s, const CdpJsonVal *id_val, const CdpStrBuf *sb)
{
    if (!sb || sb->err)
        cdp_send_error(s, id_val, -32000, "Out of memory");
    else
        cdp_send_result(s, id_val, sb->data, sb->len);
}

void cdp_send_error(QJSCdpSession *s, const CdpJsonVal *id_val, int code, const char *msg)
{
    CdpStrBuf sb;
    if (!s || !s->send_fn)
        return;
    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"id\":");
    cdp_sb_put_json_val(&sb, id_val);
    cdp_sb_puts(&sb, ",\"error\":{\"code\":");
    cdp_sb_put_i64(&sb, code);
    cdp_sb_puts(&sb, ",\"message\":");
    cdp_sb_json_cstr(&sb, msg ? msg : "Internal error");
    cdp_sb_puts(&sb, "}}");
    cdp_send_buf(s, &sb);
    cdp_sb_free(&sb);
}

/* --- Console & Exception 256-Entry Ring Buffer --- */

static void cdp_console_entry_clear(QJSCdpSession *s, CdpConsoleEntry *e)
{
    JSValue *args = e->args;
    uint32_t argc = e->argc;
    char *type = e->type;
    char *stack_json = e->stack_json;
    char *exc_json = e->exc_json;
    uint32_t i;

    memset(e, 0, sizeof(*e));
    if (args) {
        for (i = 0; i < argc; i++)
            JS_FreeValueRT(s->rt, args[i]);
        free(args);
    }
    free(type);
    free(stack_json);
    free(exc_json);
}

static void cdp_console_ring_clear_all(QJSCdpSession *s)
{
    uint32_t i;
    for (i = 0; i < CDP_CONSOLE_RING_CAP; i++)
        cdp_console_entry_clear(s, &s->console_ring[i]);
    s->console_ring_head = 0;
    s->console_ring_count = 0;
}

static void cdp_console_ring_clear_context(QJSCdpSession *s, JSContext *ctx)
{
    uint32_t i;
    for (i = 0; i < s->console_ring_count; i++) {
        uint32_t idx = (s->console_ring_head + i) % CDP_CONSOLE_RING_CAP;
        if (s->console_ring[idx].ctx == ctx)
            cdp_console_entry_clear(s, &s->console_ring[idx]);
    }
}

static CdpConsoleEntry *cdp_console_ring_push_slot(QJSCdpSession *s)
{
    uint32_t idx;
    if (s->console_ring_count < CDP_CONSOLE_RING_CAP) {
        idx = (s->console_ring_head + s->console_ring_count) % CDP_CONSOLE_RING_CAP;
        s->console_ring_count++;
    } else {
        idx = s->console_ring_head;
        s->console_ring_head = (s->console_ring_head + 1) % CDP_CONSOLE_RING_CAP;
        cdp_console_entry_clear(s, &s->console_ring[idx]);
    }
    return &s->console_ring[idx];
}

static void cdp_emit_console_entry(QJSCdpSession *s, const CdpConsoleEntry *e, int emit_runtime,
                                   int emit_console)
{
    CdpStrBuf sb;
    uint32_t i;

    if (!s || !s->client_connected || !e)
        return;

    if (e->is_exception) {
        if (!emit_runtime || !s->runtime_enabled || !e->exc_json)
            return;
        cdp_sb_init(&sb);
        cdp_sb_puts(&sb, "{\"timestamp\":");
        cdp_sb_put_double(&sb, e->timestamp);
        cdp_sb_puts(&sb, ",\"exceptionDetails\":");
        cdp_sb_puts(&sb, e->exc_json);
        cdp_sb_putc(&sb, '}');
        cdp_send_event_sb(s, "Runtime.exceptionThrown", &sb);
        cdp_sb_free(&sb);
        return;
    }

    if (!e->type)
        return;

    if (!(e->ctx ? e->ctx : s->ctx))
        return;

    if (emit_runtime && s->runtime_enabled) {
        int first = 1;
        cdp_sb_init(&sb);
        cdp_sb_putc(&sb, '{');
        cdp_sb_key(&sb, "type", &first);
        cdp_sb_json_cstr(&sb, e->type);
        cdp_sb_key(&sb, "args", &first);
        cdp_sb_putc(&sb, '[');
        for (i = 0; i < e->argc; i++) {
            if (i > 0)
                cdp_sb_putc(&sb, ',');
            (void)cdp_write_remote_object(&sb, s, e->ctx ? e->ctx : s->ctx, e->args[i], "console",
                                          0, 1);
        }
        cdp_sb_putc(&sb, ']');
        cdp_sb_key(&sb, "executionContextId", &first);
        cdp_sb_put_u64(&sb, cdp_find_context_id(s, e->ctx ? e->ctx : s->ctx));
        cdp_sb_key(&sb, "timestamp", &first);
        cdp_sb_put_double(&sb, e->timestamp);
        if (e->stack_json && e->stack_json[0]) {
            cdp_sb_key(&sb, "stackTrace", &first);
            cdp_sb_puts(&sb, e->stack_json);
        }
        cdp_sb_putc(&sb, '}');
        cdp_send_event_sb(s, "Runtime.consoleAPICalled", &sb);
        cdp_sb_free(&sb);
    }

    if (emit_console && s->console_enabled) {
        const char *level = "log";
        CdpStrBuf text_sb;
        if (strcmp(e->type, "error") == 0 || strcmp(e->type, "assert") == 0)
            level = "error";
        else if (strcmp(e->type, "warning") == 0 || strcmp(e->type, "warn") == 0)
            level = "warning";
        else if (strcmp(e->type, "info") == 0)
            level = "info";
        else if (strcmp(e->type, "debug") == 0)
            level = "debug";

        cdp_sb_init(&text_sb);
        for (i = 0; i < e->argc; i++) {
            JSContext *c = e->ctx ? e->ctx : s->ctx;
            if (i > 0)
                cdp_sb_putc(&text_sb, ' ');
            cdp_format_console_arg_text(&text_sb, c, e->args[i]);
        }
        cdp_sb_init(&sb);
        cdp_sb_puts(&sb, "{\"message\":{\"source\":\"console-api\",\"level\":");
        cdp_sb_json_cstr(&sb, level);
        cdp_sb_puts(&sb, ",\"text\":");
        cdp_sb_json_str(&sb, text_sb.data ? text_sb.data : "", text_sb.len);
        cdp_sb_puts(&sb, "}}");
        if (!text_sb.err)
            cdp_send_event_sb(s, "Console.messageAdded", &sb);
        cdp_sb_free(&sb);
        cdp_sb_free(&text_sb);
    }
}

static void cdp_console_ring_replay(QJSCdpSession *s, int emit_runtime, int emit_console)
{
    uint32_t i;
    for (i = 0; i < s->console_ring_count; i++) {
        uint32_t idx = (s->console_ring_head + i) % CDP_CONSOLE_RING_CAP;
        cdp_emit_console_entry(s, &s->console_ring[idx], emit_runtime, emit_console);
    }
}

/* --- Async Call Stack Cache (chained Promise hook) --- */

static void cdp_async_entry_clear(CdpAsyncEntry *e)
{
    uint32_t i;
    if (e->frames) {
        for (i = 0; i < e->frame_count; i++) {
            free(e->frames[i].function_name);
            free(e->frames[i].url);
        }
        free(e->frames);
    }
    free(e->description);
    memset(e, 0, sizeof(*e));
}

static void cdp_async_cache_clear(QJSCdpSession *s)
{
    uint32_t i;
    for (i = 0; i < CDP_ASYNC_RING_CAP; i++)
        cdp_async_entry_clear(&s->async_ring[i]);
    s->async_ring_next = 0;
    s->active_async_depth = 0;
}

static uint64_t cdp_async_find_by_promise_key(const QJSCdpSession *s, uintptr_t key)
{
    uint32_t i;
    if (key == 0)
        return 0;
    for (i = 0; i < CDP_ASYNC_RING_CAP; i++) {
        if (s->async_ring[i].async_id != 0 && s->async_ring[i].promise_key == key)
            return s->async_ring[i].async_id;
    }
    return 0;
}

static void cdp_promise_hook(JSContext *ctx, JSPromiseHookType type, JSValueConst promise,
                             JSValueConst parent_promise, void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    (void)ctx;
    if (!s || !s->attached || s->async_stack_depth == 0)
        return;

    if (type == JS_PROMISE_HOOK_INIT) {
        uintptr_t pkey = JS_IsObject(promise) ? (uintptr_t)JS_VALUE_GET_PTR(promise) : 0;
        uint64_t parent_id = 0;
        uint32_t depth;
        uint32_t i;
        uint32_t captured = 0;
        CdpSavedFrame tmp[CDP_ASYNC_FRAMES_MAX];
        CdpAsyncEntry *slot;

        if (pkey == 0)
            return;

        /* Overwrite any recycled pointer entry to avoid stale address aliasing. */
        for (i = 0; i < CDP_ASYNC_RING_CAP; i++) {
            if (s->async_ring[i].promise_key == pkey)
                s->async_ring[i].promise_key = 0;
        }

        if (JS_IsObject(parent_promise))
            parent_id =
                cdp_async_find_by_promise_key(s, (uintptr_t)JS_VALUE_GET_PTR(parent_promise));
        if (parent_id == 0 && s->active_async_depth > 0)
            parent_id = s->active_async_stack[s->active_async_depth - 1];

        depth = QJS_DebugGetStackDepth(s->rt);
        for (i = 0; i < depth && captured < CDP_ASYNC_FRAMES_MAX; i++) {
            QJSDebugFrameInfo fi;
            QJSDebugScriptInfo si;
            const char *url = "";
            if (QJS_DebugGetFrameInfo(s->rt, i, &fi) < 0)
                continue;
            if (!fi.is_bytecode)
                continue;
            if (fi.script_id != 0 && QJS_DebugGetScriptInfo(s->rt, fi.script_id, &si) == 0 &&
                si.url)
                url = si.url;
            tmp[captured].function_name = cdp_strdup(fi.function_name ? fi.function_name : "");
            tmp[captured].script_id = fi.script_id;
            tmp[captured].url = cdp_strdup(url);
            tmp[captured].line = fi.line > 0 ? fi.line - 1 : 0;
            tmp[captured].col = fi.col > 0 ? fi.col - 1 : 0;
            captured++;
        }

        if (captured == 0 && parent_id == 0)
            return;

        slot = &s->async_ring[s->async_ring_next];
        s->async_ring_next = (s->async_ring_next + 1) % CDP_ASYNC_RING_CAP;
        cdp_async_entry_clear(slot);
        slot->async_id = ++s->next_async_id;
        slot->parent_async_id = parent_id;
        slot->promise_key = pkey;
        slot->description = cdp_strdup(JS_IsObject(parent_promise) ? "Promise.then" : "Promise");
        if (captured > 0) {
            slot->frames = (CdpSavedFrame *)malloc(captured * sizeof(*slot->frames));
            if (slot->frames) {
                memcpy(slot->frames, tmp, captured * sizeof(*slot->frames));
                slot->frame_count = captured;
            } else {
                for (i = 0; i < captured; i++) {
                    free(tmp[i].function_name);
                    free(tmp[i].url);
                }
            }
        }
    } else if (type == JS_PROMISE_HOOK_BEFORE) {
        uintptr_t pkey = JS_IsObject(promise) ? (uintptr_t)JS_VALUE_GET_PTR(promise) : 0;
        uint64_t aid = cdp_async_find_by_promise_key(s, pkey);
        if (s->active_async_depth < CDP_ASYNC_ACTIVE_MAX)
            s->active_async_stack[s->active_async_depth++] = aid;
    } else if (type == JS_PROMISE_HOOK_AFTER) {
        if (s->active_async_depth > 0)
            s->active_async_depth--;
    }
}

/* --- Multi-Context Tracking, Compiled Script Cache & Pause Gate Helpers --- */

static void cdp_sync_pause_gate(QJSCdpSession *s)
{
    if (!s || !s->attached)
        return;
    QJS_DebugSetSkipAllPauses(s->rt, (!s->debugger_enabled || s->user_skip_all_pauses) ? 1 : 0);
    /* Keep native VM fast path active whenever Debugger domain is disabled (e.g. CPU Profiler). */
    QJS_DebugSetDebugInterpEnabled(s->rt, s->debugger_enabled ? 1 : 0);
}

uint64_t cdp_find_context_id(const QJSCdpSession *s, JSContext *ctx)
{
    uint32_t i;
    if (!s)
        return 1;
    if (ctx) {
        for (i = 0; i < s->exec_ctx_len; i++) {
            if (s->exec_ctxs[i].ctx == ctx)
                return s->exec_ctxs[i].id;
        }
    }
    return s->execution_context_id ? s->execution_context_id : 1;
}

static CdpExecContext *cdp_ensure_exec_context(QJSCdpSession *s, JSContext *ctx)
{
    uint32_t i;
    CdpExecContext *ec;
    if (!s || !ctx)
        return NULL;
    for (i = 0; i < s->exec_ctx_len; i++) {
        if (s->exec_ctxs[i].ctx == ctx)
            return &s->exec_ctxs[i];
    }
    if (s->exec_ctx_len == s->exec_ctx_cap) {
        uint32_t ncap = s->exec_ctx_cap ? s->exec_ctx_cap * 2 : 8;
        CdpExecContext *ne = (CdpExecContext *)realloc(s->exec_ctxs, ncap * sizeof(*ne));
        if (!ne)
            return NULL;
        s->exec_ctxs = ne;
        s->exec_ctx_cap = ncap;
    }
    ec = &s->exec_ctxs[s->exec_ctx_len++];
    memset(ec, 0, sizeof(*ec));
    ec->id = ++s->next_exec_ctx_id;
    ec->ctx = ctx;
    ec->is_default = (ctx == s->ctx) ? 1 : 0;
    if (ec->is_default)
        s->execution_context_id = ec->id;
    return ec;
}

static void cdp_emit_exec_context_created(QJSCdpSession *s, CdpExecContext *ec)
{
    CdpStrBuf ev;
    char name_buf[64];
    if (!s || !ec || !s->client_connected || !s->runtime_enabled)
        return;
    if (ec->is_default)
        snprintf(name_buf, sizeof(name_buf), "quickjs-turbo");
    else
        snprintf(name_buf, sizeof(name_buf), "context-%" PRIu64, ec->id);
    cdp_sb_init(&ev);
    cdp_sb_puts(&ev, "{\"context\":{\"id\":");
    cdp_sb_put_u64(&ev, ec->id);
    cdp_sb_puts(&ev, ",\"origin\":\"\",\"name\":");
    cdp_sb_json_cstr(&ev, name_buf);
    cdp_sb_puts(&ev, ",\"auxData\":{\"isDefault\":");
    cdp_sb_puts(&ev, ec->is_default ? "true" : "false");
    cdp_sb_puts(&ev, "}}}");
    cdp_send_event_sb(s, "Runtime.executionContextCreated", &ev);
    if (!ev.err)
        ec->reported = 1;
    cdp_sb_free(&ev);
}

static void cdp_sync_live_contexts(QJSCdpSession *s)
{
    uint32_t total = 0;
    uint32_t i;
    JSContext *stack_ctxs[16];
    JSContext **ctxs = stack_ctxs;
    uint32_t cap = 16;

    if (!s || !s->rt)
        return;
    if (QJS_DebugGetContexts(s->rt, NULL, 0, &total) < 0 || total == 0)
        return;
    if (total > cap) {
        ctxs = (JSContext **)malloc(total * sizeof(*ctxs));
        if (!ctxs)
            return;
        cap = total;
    }
    if (QJS_DebugGetContexts(s->rt, ctxs, cap, &total) == 0) {
        uint32_t n = (total < cap) ? total : cap;
        for (i = 0; i < n; i++)
            (void)cdp_ensure_exec_context(s, ctxs[i]);
    }
    if (ctxs != stack_ctxs)
        free(ctxs);
}

static void cdp_on_context_created(JSContext *ctx, void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    CdpExecContext *ec;
    if (!s || !ctx)
        return;
    ec = cdp_ensure_exec_context(s, ctx);
    if (ec && s->client_connected && s->runtime_enabled && !ec->reported)
        cdp_emit_exec_context_created(s, ec);
}

static int cdp_resolve_context(QJSCdpSession *s, const CdpJsonVal *params, const char *key_name,
                               JSContext **out_ctx, char *err_buf, size_t err_cap)
{
    const CdpJsonVal *cv = cdp_json_obj_get(params, key_name);
    uint32_t i;

    cdp_sync_live_contexts(s);
    if (!cv) {
        for (i = 0; i < s->exec_ctx_len; i++) {
            if (s->exec_ctxs[i].ctx == s->ctx) {
                *out_ctx = s->ctx;
                return 0;
            }
        }
        snprintf(err_buf, err_cap, "Default execution context is no longer alive");
        return -1;
    }
    if (cv->type != CDP_JSON_NUMBER || !cv->u.number.is_int || cv->u.number.i64 <= 0) {
        snprintf(err_buf, err_cap, "Invalid %s", key_name);
        return -1;
    }
    for (i = 0; i < s->exec_ctx_len; i++) {
        if (s->exec_ctxs[i].id == (uint64_t)cv->u.number.i64) {
            *out_ctx = s->exec_ctxs[i].ctx;
            return 0;
        }
    }
    snprintf(err_buf, err_cap, "Cannot find context with specified id");
    return -1;
}

static void cdp_compiled_scripts_release_context(QJSCdpSession *s, JSContext *ctx)
{
    uint32_t i, dst = 0;
    if (!s || !ctx)
        return;
    for (i = 0; i < s->compiled_script_len; i++) {
        if (s->compiled_scripts[i].ctx == ctx) {
            JSValue fn = s->compiled_scripts[i].func_obj;
            s->compiled_scripts[i].func_obj = JS_UNDEFINED;
            JS_FreeValueRT(s->rt, fn);
        } else {
            if (dst != i)
                s->compiled_scripts[dst] = s->compiled_scripts[i];
            dst++;
        }
    }
    s->compiled_script_len = dst;
}

static void cdp_compiled_scripts_release_all(QJSCdpSession *s)
{
    uint32_t i, len;
    if (!s)
        return;
    len = s->compiled_script_len;
    s->compiled_script_len = 0;
    for (i = 0; i < len; i++) {
        JSValue fn = s->compiled_scripts[i].func_obj;
        s->compiled_scripts[i].func_obj = JS_UNDEFINED;
        JS_FreeValueRT(s->rt, fn);
    }
}

static CdpCompiledScript *cdp_compiled_script_store(QJSCdpSession *s, JSContext *ctx,
                                                    const char *opt_sid, JSValue func_obj)
{
    CdpCompiledScript *cs;
    if (s->compiled_script_len == s->compiled_script_cap) {
        uint32_t ncap = s->compiled_script_cap ? s->compiled_script_cap * 2 : 16;
        CdpCompiledScript *nc =
            (CdpCompiledScript *)realloc(s->compiled_scripts, ncap * sizeof(*nc));
        if (!nc) {
            JS_FreeValue(ctx, func_obj);
            return NULL;
        }
        s->compiled_scripts = nc;
        s->compiled_script_cap = ncap;
    }
    cs = &s->compiled_scripts[s->compiled_script_len++];
    if (opt_sid && opt_sid[0])
        snprintf(cs->script_id, sizeof(cs->script_id), "%s", opt_sid);
    else
        snprintf(cs->script_id, sizeof(cs->script_id), "cs:%" PRIu64, ++s->next_compiled_script_id);
    cs->ctx = ctx;
    cs->func_obj = func_obj;
    return cs;
}

static CdpCompiledScript *cdp_compiled_script_find(QJSCdpSession *s, const char *script_id)
{
    uint32_t i;
    if (!s || !script_id || !script_id[0])
        return NULL;
    for (i = 0; i < s->compiled_script_len; i++) {
        if (strcmp(s->compiled_scripts[i].script_id, script_id) == 0)
            return &s->compiled_scripts[i];
    }
    return NULL;
}

static int cdp_compiled_script_take(QJSCdpSession *s, const char *script_id, JSContext **out_ctx,
                                    JSValue *out_func_obj)
{
    uint32_t i;
    if (!s || !script_id || !script_id[0])
        return -1;
    for (i = 0; i < s->compiled_script_len; i++) {
        if (strcmp(s->compiled_scripts[i].script_id, script_id) == 0) {
            if (out_ctx)
                *out_ctx = s->compiled_scripts[i].ctx;
            if (out_func_obj)
                *out_func_obj = s->compiled_scripts[i].func_obj;
            if (i + 1 < s->compiled_script_len) {
                memmove(&s->compiled_scripts[i], &s->compiled_scripts[i + 1],
                        (s->compiled_script_len - i - 1) * sizeof(s->compiled_scripts[0]));
            }
            s->compiled_script_len--;
            return 0;
        }
    }
    return -1;
}

/* --- Layer 1 Callback Implementations --- */

static void cdp_emit_script_parsed(QJSCdpSession *s, const QJSDebugScriptInfo *info)
{
    CdpStrBuf sb;
    char sid_buf[24];
    int first = 1;

    if (!s || !s->client_connected || !s->debugger_enabled || !info)
        return;

    cdp_sb_init(&sb);
    cdp_sb_putc(&sb, '{');
    cdp_sb_key(&sb, "scriptId", &first);
    snprintf(sid_buf, sizeof(sid_buf), "%" PRIu32, info->script_id);
    cdp_sb_json_cstr(&sb, sid_buf);
    cdp_sb_key(&sb, "url", &first);
    cdp_sb_json_cstr(&sb, info->url ? info->url : "");
    cdp_sb_key(&sb, "startLine", &first);
    cdp_sb_put_i64(&sb, info->start_line > 0 ? info->start_line - 1 : 0);
    cdp_sb_key(&sb, "startColumn", &first);
    cdp_sb_put_i64(&sb, info->start_col > 0 ? info->start_col - 1 : 0);
    cdp_sb_key(&sb, "endLine", &first);
    cdp_sb_put_i64(&sb, info->end_line > 0 ? info->end_line - 1 : 0);
    cdp_sb_key(&sb, "endColumn", &first);
    cdp_sb_put_i64(&sb, info->end_col > 0 ? info->end_col - 1 : 0);
    cdp_sb_key(&sb, "executionContextId", &first);
    cdp_sb_put_u64(&sb, cdp_find_context_id(s, info->ctx));
    cdp_sb_key(&sb, "hash", &first);
    cdp_sb_json_cstr(&sb, info->hash);
    cdp_sb_key(&sb, "sourceMapURL", &first);
    cdp_sb_json_cstr(&sb, info->source_map_url ? info->source_map_url : "");
    cdp_sb_key(&sb, "hasSourceURL", &first);
    cdp_sb_puts(&sb, info->has_source_url ? "true" : "false");
    cdp_sb_key(&sb, "isModule", &first);
    cdp_sb_puts(&sb, info->is_module ? "true" : "false");
    cdp_sb_key(&sb, "length", &first);
    cdp_sb_put_u64(&sb, (uint64_t)info->source_len);
    cdp_sb_putc(&sb, '}');
    cdp_send_event_sb(s, "Debugger.scriptParsed", &sb);
    cdp_sb_free(&sb);
}

static void cdp_on_script_parsed(JSContext *ctx, const QJSDebugScriptInfo *info, void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    (void)ctx;
    cdp_emit_script_parsed(s, info);
}

static const char *cdp_scope_type_str(QJSDebugScopeType t)
{
    switch (t) {
    case QJS_DEBUG_SCOPE_LOCAL:
        return "local";
    case QJS_DEBUG_SCOPE_CLOSURE:
        return "closure";
    case QJS_DEBUG_SCOPE_BLOCK:
        return "block";
    case QJS_DEBUG_SCOPE_CATCH:
        return "catch";
    case QJS_DEBUG_SCOPE_GLOBAL:
        return "global";
    default:
        return "local";
    }
}

static const char *cdp_pause_reason_str(QJSDebugPauseReason r)
{
    switch (r) {
    case QJS_DEBUG_PAUSE_EXCEPTION:
        return "exception";
    case QJS_DEBUG_PAUSE_PROMISE_REJECTION:
        return "promiseRejection";
    case QJS_DEBUG_PAUSE_DEBUGGER_STMT:
        return "debugCommand";
    default:
        return "other";
    }
}

static QJSDebugResumeAction cdp_on_pause(JSContext *ctx, const QJSDebugPauseInfo *info,
                                         void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    CdpStrBuf sb;
    uint32_t depth;
    uint32_t i;
    int first_top = 1;

    if (!s || !s->client_connected || !s->debugger_enabled || !info)
        return QJS_DEBUG_RESUME_CONTINUE;

    /* Release any previous pause's "backtrace" RemoteObject group. */
    cdp_handle_release_group(s, "backtrace");

    cdp_sb_init(&sb);
    cdp_sb_putc(&sb, '{');
    cdp_sb_key(&sb, "callFrames", &first_top);
    cdp_sb_putc(&sb, '[');

    depth = QJS_DebugGetStackDepth(s->rt);
    for (i = 0; i < depth; i++) {
        QJSDebugFrameInfo fi;
        QJSDebugScriptInfo si;
        QJSDebugScopeInfo scopes[16];
        uint32_t scope_count = 0;
        uint32_t si_idx;
        const char *url = "";
        char cf_id[64];
        char sid_buf[24];
        int ff = 1;

        if (QJS_DebugGetFrameInfo(s->rt, i, &fi) < 0)
            continue;
        if (fi.script_id != 0 && QJS_DebugGetScriptInfo(s->rt, fi.script_id, &si) == 0 && si.url)
            url = si.url;

        if (i > 0)
            cdp_sb_putc(&sb, ',');
        cdp_sb_putc(&sb, '{');
        cdp_sb_key(&sb, "callFrameId", &ff);
        snprintf(cf_id, sizeof(cf_id), "cf:%" PRIu64 ":%" PRIu32, info->session_id, i);
        cdp_sb_json_cstr(&sb, cf_id);
        cdp_sb_key(&sb, "functionName", &ff);
        cdp_sb_json_cstr(&sb, fi.function_name ? fi.function_name : "");
        cdp_sb_key(&sb, "location", &ff);
        snprintf(sid_buf, sizeof(sid_buf), "%" PRIu32, fi.script_id);
        cdp_sb_puts(&sb, "{\"scriptId\":");
        cdp_sb_json_cstr(&sb, sid_buf);
        cdp_sb_puts(&sb, ",\"lineNumber\":");
        cdp_sb_put_i64(&sb, fi.line > 0 ? fi.line - 1 : 0);
        cdp_sb_puts(&sb, ",\"columnNumber\":");
        cdp_sb_put_i64(&sb, fi.col > 0 ? fi.col - 1 : 0);
        cdp_sb_putc(&sb, '}');
        cdp_sb_key(&sb, "url", &ff);
        cdp_sb_json_cstr(&sb, url);

        cdp_sb_key(&sb, "scopeChain", &ff);
        cdp_sb_putc(&sb, '[');
        if (QJS_DebugGetFrameScopes(ctx, i, scopes, 16, &scope_count) == 0) {
            for (si_idx = 0; si_idx < scope_count; si_idx++) {
                int sf_first = 1;
                if (si_idx > 0)
                    cdp_sb_putc(&sb, ',');
                cdp_sb_putc(&sb, '{');
                cdp_sb_key(&sb, "type", &sf_first);
                cdp_sb_json_cstr(&sb, cdp_scope_type_str(scopes[si_idx].type));
                cdp_sb_key(&sb, "object", &sf_first);
                (void)cdp_write_remote_object(&sb, s, ctx, scopes[si_idx].object, "backtrace", 0,
                                              0);
                if (scopes[si_idx].name && scopes[si_idx].name[0]) {
                    cdp_sb_key(&sb, "name", &sf_first);
                    cdp_sb_json_cstr(&sb, scopes[si_idx].name);
                }
                cdp_sb_putc(&sb, '}');
                JS_FreeValue(ctx, scopes[si_idx].object);
            }
        }
        cdp_sb_putc(&sb, ']');

        cdp_sb_key(&sb, "this", &ff);
        (void)cdp_write_remote_object(&sb, s, ctx, fi.this_obj, "backtrace", 0, 0);

        if (i == 0 && info->has_return_value) {
            cdp_sb_key(&sb, "returnValue", &ff);
            (void)cdp_write_remote_object(&sb, s, ctx, info->return_value, "backtrace", 0, 0);
        }
        cdp_sb_putc(&sb, '}');
    }
    cdp_sb_putc(&sb, ']');

    cdp_sb_key(&sb, "reason", &first_top);
    cdp_sb_json_cstr(&sb, cdp_pause_reason_str(info->reason));

    if (info->reason == QJS_DEBUG_PAUSE_EXCEPTION ||
        info->reason == QJS_DEBUG_PAUSE_PROMISE_REJECTION) {
        cdp_sb_key(&sb, "data", &first_top);
        (void)cdp_write_remote_object(&sb, s, ctx, info->exception, "backtrace", 0, 0);
    }

    if (info->hit_breakpoint_id != 0) {
        char bpid[32];
        snprintf(bpid, sizeof(bpid), "bp:%" PRIu32, info->hit_breakpoint_id);
        cdp_sb_key(&sb, "hitBreakpoints", &first_top);
        cdp_sb_putc(&sb, '[');
        cdp_sb_json_cstr(&sb, bpid);
        cdp_sb_putc(&sb, ']');
    }

    if (s->async_stack_depth > 0 && s->active_async_depth > 0) {
        uint64_t aid = s->active_async_stack[s->active_async_depth - 1];
        if (aid != 0) {
            uint32_t j;
            for (j = 0; j < CDP_ASYNC_RING_CAP; j++) {
                if (s->async_ring[j].async_id == aid) {
                    cdp_sb_key(&sb, "asyncStackTrace", &first_top);
                    cdp_write_async_stack_trace(&sb, s, aid, s->async_stack_depth);
                    break;
                }
            }
        }
    }
    cdp_sb_putc(&sb, '}');

    cdp_send_event_sb(s, "Debugger.paused", &sb);
    cdp_sb_free(&sb);

    /* Pump incoming CDP messages while paused until resume/step/terminate or disconnect. */
    s->is_paused = 1;
    s->resume_requested = 0;
    s->resume_action = QJS_DEBUG_RESUME_CONTINUE;
    cdp_notify_pause_state(s, 1);
    while (!s->resume_requested && s->client_connected && s->attached) {
        if (!s->pump_fn || s->pump_fn(s, 50, s->opaque) < 0)
            break;
    }
    s->is_paused = 0;
    cdp_notify_pause_state(s, 0);

    /* Automatically release "backtrace" RemoteObject group on resume. */
    cdp_handle_release_group(s, "backtrace");

    if (s->client_connected && !s->output_aborted)
        cdp_send_event(s, "Debugger.resumed", "{}", 2);

    return s->resume_action;
}

static void cdp_on_context_destroyed(JSContext *ctx, void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    uint64_t destroyed_id = 0;
    uint8_t was_reported = 0;
    uint32_t i;

    if (!s)
        return;
    cdp_handle_release_context(s, ctx);
    cdp_console_ring_clear_context(s, ctx);
    cdp_compiled_scripts_release_context(s, ctx);
    if (ctx == s->ctx) {
        if (s->console_ref_box) {
            s->console_ref_box->session = NULL;
            s->console_ref_box = NULL;
        }
        s->ctx = NULL;
    }

    for (i = 0; i < s->exec_ctx_len; i++) {
        if (s->exec_ctxs[i].ctx == ctx) {
            destroyed_id = s->exec_ctxs[i].id;
            was_reported = s->exec_ctxs[i].reported;
            if (i + 1 < s->exec_ctx_len) {
                memmove(&s->exec_ctxs[i], &s->exec_ctxs[i + 1],
                        (s->exec_ctx_len - i - 1) * sizeof(s->exec_ctxs[0]));
            }
            s->exec_ctx_len--;
            break;
        }
    }

    if (s->client_connected && s->runtime_enabled && destroyed_id != 0 && was_reported) {
        CdpStrBuf sb;
        cdp_sb_init(&sb);
        cdp_sb_puts(&sb, "{\"executionContextId\":");
        cdp_sb_put_u64(&sb, destroyed_id);
        cdp_sb_putc(&sb, '}');
        cdp_send_event_sb(s, "Runtime.executionContextDestroyed", &sb);
        cdp_sb_free(&sb);
    }
}

static void cdp_on_promise_rejection(JSContext *ctx, JSValueConst promise, JSValueConst reason,
                                     bool is_handled, void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    CdpStrBuf exc_sb;
    CdpConsoleEntry *slot;

    (void)promise;
    if (!s || is_handled)
        return;

    cdp_sb_init(&exc_sb);
    cdp_write_exception_details(&exc_sb, s, ctx, reason, "Uncaught (in promise)", NULL);
    if (!exc_sb.err && exc_sb.data) {
        slot = cdp_console_ring_push_slot(s);
        slot->is_exception = 1;
        slot->timestamp = cdp_now_epoch_ms();
        slot->ctx = ctx;
        slot->exc_json = exc_sb.data;
        exc_sb.data = NULL;
        cdp_emit_console_entry(s, slot, 1, 1);
    }
    cdp_sb_free(&exc_sb);
}

static void cdp_on_shutdown(JSRuntime *rt, void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    (void)rt;
    if (!s)
        return;
    cdp_handle_release_all(s);
    cdp_console_ring_clear_all(s);
    cdp_compiled_scripts_release_all(s);
    cdp_async_cache_clear(s);
    s->exec_ctx_len = 0;
    if (s->console_ref_box) {
        s->console_ref_box->session = NULL;
        s->console_ref_box = NULL;
    }
    cdp_notify_signal_update(s, NULL);
    cdp_profiler_reset(s);
    s->attached = 0;
    s->client_connected = 0;
    s->resume_requested = 1;
}

/* --- Console Hooks (JS_NewCFunctionData2, idempotent, skips wrapper frame) --- */

static const char *const k_console_methods[] = {
    "log",    "debug", "info",  "error", "warn", "dir",     "trace",
    "assert", "clear", "table", "count", "time", "timeEnd",
};

static const char *const k_console_cdp_types[] = {
    "log",    "debug", "info",  "error", "warning", "dir",     "trace",
    "assert", "clear", "table", "count", "time",    "timeEnd",
};

#define CDP_CONSOLE_METHOD_COUNT (sizeof(k_console_methods) / sizeof(k_console_methods[0]))

static void cdp_console_ref_finalizer(JSRuntime *rt, JSValueConst val)
{
    CdpConsoleRefBox *box = (CdpConsoleRefBox *)JS_GetOpaque(val, JS_GetClassID(val));
    (void)rt;
    if (box) {
        if (box->session && box->session->console_ref_box == box)
            box->session->console_ref_box = NULL;
        free(box);
    }
}

static JSValue cdp_console_trampoline(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv, int magic, JSValue *func_data)
{
    JSValue orig_fn = func_data[0];
    JSValue ref_obj = func_data[1];
    CdpConsoleRefBox *box = (CdpConsoleRefBox *)JS_GetOpaque(ref_obj, JS_GetClassID(ref_obj));

    if (box && box->session && magic >= 0 && (size_t)magic < CDP_CONSOLE_METHOD_COUNT) {
        const char *cdp_type = k_console_cdp_types[magic];
        int should_emit = 1;
        if (strcmp(cdp_type, "assert") == 0) {
            if (argc > 0 && JS_ToBool(ctx, argv[0]) > 0)
                should_emit = 0;
        }
        if (should_emit) {
            if (strcmp(cdp_type, "assert") == 0 && argc > 0)
                QJS_CdpEmitConsoleAPI(box->session, cdp_type, argc - 1, argv + 1);
            else
                QJS_CdpEmitConsoleAPI(box->session, cdp_type, argc, argv);
        }
    }

    if (JS_IsFunction(ctx, orig_fn))
        return JS_Call(ctx, orig_fn, this_val, argc, argv);
    return JS_UNDEFINED;
}

QJS_CDP_EXTERN int QJS_CdpInstallConsoleHooks(QJSCdpSession *session, uint32_t flags)
{
    JSContext *ctx;
    JSValue global;
    JSValue console_obj;
    JSClassID cid = 0;
    JSClassDef cdef;
    JSValue ref_obj;
    CdpConsoleRefBox *box;
    size_t i;

    if (!session || !session->ctx)
        return -1;
    if (flags == 0)
        return 0;
    if (session->console_hooks_installed)
        return 0;

    ctx = session->ctx;
    JS_NewClassID(session->rt, &cid);
    memset(&cdef, 0, sizeof(cdef));
    cdef.class_name = "QJSCdpConsoleRef";
    cdef.finalizer = cdp_console_ref_finalizer;
    if (JS_NewClass(session->rt, cid, &cdef) < 0)
        return -1;

    box = (CdpConsoleRefBox *)calloc(1, sizeof(*box));
    if (!box)
        return -1;
    box->session = session;

    ref_obj = JS_NewObjectProtoClass(ctx, JS_NULL, cid);
    if (JS_IsException(ref_obj)) {
        free(box);
        return -1;
    }
    JS_SetOpaque(ref_obj, box);

    global = JS_GetGlobalObject(ctx);
    console_obj = JS_GetPropertyStr(ctx, global, "console");
    if (JS_IsException(console_obj)) {
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
        console_obj = JS_UNDEFINED;
    }
    if (!JS_IsObject(console_obj)) {
        JS_FreeValue(ctx, console_obj);
        if (!(flags & QJS_CDP_CONSOLE_INSTALL_MISSING)) {
            JS_FreeValue(ctx, global);
            JS_FreeValue(ctx, ref_obj);
            return 0;
        }
        console_obj = JS_NewObject(ctx);
        if (JS_IsException(console_obj)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            JS_FreeValue(ctx, global);
            JS_FreeValue(ctx, ref_obj);
            return -1;
        }
        if (JS_SetPropertyStr(ctx, global, "console", JS_DupValue(ctx, console_obj)) < 0) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
        }
    }

    for (i = 0; i < CDP_CONSOLE_METHOD_COUNT; i++) {
        JSValue existing = JS_GetPropertyStr(ctx, console_obj, k_console_methods[i]);
        if (JS_IsException(existing)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            existing = JS_UNDEFINED;
        }
        int has_fn = JS_IsFunction(ctx, existing);
        if ((has_fn && (flags & QJS_CDP_CONSOLE_WRAP_EXISTING)) ||
            (!has_fn && (flags & QJS_CDP_CONSOLE_INSTALL_MISSING))) {
            JSValueConst data[2];
            JSValue wrapper;
            data[0] = has_fn ? existing : JS_UNDEFINED;
            data[1] = ref_obj;
            wrapper = JS_NewCFunctionData2(ctx, cdp_console_trampoline, k_console_methods[i], 0,
                                           (int)i, 2, data);
            if (JS_IsException(wrapper)) {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
            } else if (JS_SetPropertyStr(ctx, console_obj, k_console_methods[i], wrapper) < 0) {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
            }
        }
        JS_FreeValue(ctx, existing);
    }

    session->console_ref_box = box;
    session->console_hooks_installed = 1;
    JS_FreeValue(ctx, console_obj);
    JS_FreeValue(ctx, global);
    JS_FreeValue(ctx, ref_obj);
    return 0;
}

QJS_CDP_EXTERN void QJS_CdpEmitConsoleAPI(QJSCdpSession *session, const char *type, int argc,
                                          JSValueConst *argv)
{
    CdpConsoleEntry *slot;
    CdpStrBuf stack_sb;
    int i;

    if (!session || !session->ctx || !type || !type[0])
        return;

    slot = cdp_console_ring_push_slot(session);
    slot->is_exception = 0;
    slot->type = cdp_strdup(type);
    slot->timestamp = cdp_now_epoch_ms();
    slot->ctx = session->ctx;
    if (argc > 0 && argv) {
        slot->args = (JSValue *)malloc((size_t)argc * sizeof(JSValue));
        if (slot->args) {
            slot->argc = (uint32_t)argc;
            for (i = 0; i < argc; i++)
                slot->args[i] = JS_DupValue(session->ctx, argv[i]);
        }
    }

    cdp_sb_init(&stack_sb);
    cdp_write_stack_trace_current(&stack_sb, session, 1);
    if (!stack_sb.err && stack_sb.data) {
        slot->stack_json = stack_sb.data;
        stack_sb.data = NULL;
    }
    cdp_sb_free(&stack_sb);

    cdp_emit_console_entry(session, slot, 1, 1);
}

/* --- Session Lifecycle --- */

QJS_CDP_EXTERN QJSCdpSession *QJS_CdpCreate(JSContext *ctx, QJSCdpSendFn send_fn,
                                            QJSCdpPumpFn pump_fn, void *opaque)
{
    QJSCdpSession *s;
    if (!ctx)
        return NULL;
    s = (QJSCdpSession *)calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->ctx = ctx;
    s->rt = JS_GetRuntime(ctx);
    s->script_registry = QJS_DebugRetainScripts(s->rt);
    if (!s->script_registry) {
        free(s);
        return NULL;
    }
    s->send_fn = send_fn;
    s->pump_fn = pump_fn;
    s->opaque = opaque;
    s->execution_context_id = 1;
    cdp_profiler_init(s);
    if (QJS_DebugAddContextDestroyedCallback(s->rt, cdp_on_context_destroyed, s) < 0) {
        cdp_profiler_free(s);
        QJS_DebugReleaseScripts(s->script_registry);
        free(s);
        return NULL;
    }
    return s;
}

QJS_CDP_EXTERN void *QJS_CdpGetOpaque(const QJSCdpSession *session)
{
    return session ? session->opaque : NULL;
}

QJS_CDP_EXTERN int QJS_CdpOnClientConnected(QJSCdpSession *session)
{
    QJSDebugCallbacks cbs;
    if (!session)
        return -1;
    if (session->client_connected)
        return 0;

    if (!session->attached) {
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = (uint32_t)sizeof(cbs);
        cbs.on_pause = cdp_on_pause;
        cbs.on_script_parsed = cdp_on_script_parsed;
        cbs.on_context_destroyed = NULL;
        cbs.on_promise_rejection = cdp_on_promise_rejection;
        cbs.on_shutdown = cdp_on_shutdown;
        cbs.on_sample = cdp_on_sample;
        if (QJS_DebugAttach(session->rt, session->ctx, &cbs, session) < 0)
            return -1;
        session->attached = 1;
    }

    session->client_connected = 1;
    session->output_aborted = 0;
    session->runtime_enabled = 0;
    session->debugger_enabled = 0;
    session->console_enabled = 0;
    session->user_skip_all_pauses = 0;
    session->async_stack_depth = 0;
    session->active_async_depth = 0;
    session->exec_ctx_len = 0;
    cdp_profiler_reset(session);
    (void)QJS_DebugSetContextCreatedCallback(session->rt, cdp_on_context_created, session);
    cdp_sync_live_contexts(session);
    cdp_sync_pause_gate(session);
    if (session->break_on_start)
        session->waiting_for_debugger = 1;

    if (session->has_embedder_hooks && session->embedder_hooks.on_signal_update) {
        QJSDebugSignal *sig = QJS_DebugAcquireSignal(session->rt);
        cdp_notify_signal_update(session, sig);
        QJS_DebugReleaseSignal(sig);
    }
    return 0;
}

QJS_CDP_EXTERN void QJS_CdpOnClientDisconnected(QJSCdpSession *session)
{
    if (!session)
        return;

    session->client_connected = 0;
    session->runtime_enabled = 0;
    session->debugger_enabled = 0;
    session->console_enabled = 0;
    session->resume_requested = 1;
    session->resume_action = QJS_DEBUG_RESUME_CONTINUE;
    session->async_stack_depth = 0;

    cdp_notify_signal_update(session, NULL);
    cdp_profiler_reset(session);

    /* Detach Layer 1 before releasing JSValue roots so dropping the last reference
     * to a JSContext cannot re-enter Layer 1 teardown callbacks. */
    if (session->attached) {
        session->attached = 0;
        (void)QJS_DebugSetContextCreatedCallback(session->rt, NULL, NULL);
        (void)QJS_DebugSetPromiseHook(session->rt, NULL, NULL);
        QJS_DebugDetach(session->rt);
    }

    cdp_handle_release_all(session);
    cdp_compiled_scripts_release_all(session);
    cdp_async_cache_clear(session);
    session->exec_ctx_len = 0;
    session->user_skip_all_pauses = 0;
}

QJS_CDP_EXTERN void QJS_CdpSetEmbedderHooks(QJSCdpSession *session,
                                            const QJSCdpEmbedderHooks *hooks, void *opaque)
{
    if (!session)
        return;
    if (!hooks) {
        memset(&session->embedder_hooks, 0, sizeof(session->embedder_hooks));
        session->embedder_opaque = NULL;
        session->has_embedder_hooks = 0;
        return;
    }
    if (hooks->struct_size != sizeof(*hooks))
        return;
    session->embedder_hooks = *hooks;
    session->embedder_opaque = opaque;
    session->has_embedder_hooks = 1;
}

QJS_CDP_EXTERN void QJS_CdpAbortOutput(QJSCdpSession *session)
{
    if (!session)
        return;
    session->output_aborted = 1;
}

QJS_CDP_EXTERN int QJS_CdpRequestFastPause(QJSCdpSession *session)
{
    QJSDebugSignal *sig;
    int rc;
    if (!session)
        return -1;
    if (!session->attached || !session->client_connected || !session->debugger_enabled ||
        session->user_skip_all_pauses || session->is_paused)
        return 0;
    sig = QJS_DebugAcquireSignal(session->rt);
    if (!sig)
        return -1;
    rc = QJS_DebugSignalPause(sig);
    QJS_DebugReleaseSignal(sig);
    return rc;
}

QJS_CDP_EXTERN void QJS_CdpTerminateFromPause(QJSCdpSession *session)
{
    if (!session)
        return;
    session->resume_action = QJS_DEBUG_RESUME_TERMINATE;
    session->resume_requested = 1;
    session->waiting_for_debugger = 0;
    if (session->rt)
        QJS_DebugRequestTerminate(session->rt);
}

QJS_CDP_EXTERN void QJS_CdpDestroy(QJSCdpSession *session)
{
    if (!session)
        return;
    if (session->rt)
        (void)QJS_DebugRemoveContextDestroyedCallback(session->rt, cdp_on_context_destroyed,
                                                      session);
    if (session->console_ref_box) {
        session->console_ref_box->session = NULL;
        session->console_ref_box = NULL;
    }
    QJS_CdpOnClientDisconnected(session);
    cdp_profiler_free(session);
    cdp_console_ring_clear_all(session);
    QJS_DebugReleaseScripts(session->script_registry);
    free(session->exec_ctxs);
    session->exec_ctxs = NULL;
    session->exec_ctx_len = 0;
    session->exec_ctx_cap = 0;
    free(session->compiled_scripts);
    session->compiled_scripts = NULL;
    session->compiled_script_len = 0;
    session->compiled_script_cap = 0;
    free(session->handles);
    session->handles = NULL;
    session->handle_cap = 0;
    free(session);
}

QJS_CDP_EXTERN int QJS_CdpIsPaused(const QJSCdpSession *session)
{
    return (session && session->is_paused) ? 1 : 0;
}

QJS_CDP_EXTERN int QJS_CdpIsWaitingForDebugger(const QJSCdpSession *session)
{
    return (session && session->waiting_for_debugger) ? 1 : 0;
}

QJS_CDP_EXTERN void QJS_CdpSetBreakOnStart(QJSCdpSession *session, int break_on_start)
{
    if (!session)
        return;
    session->break_on_start = break_on_start ? 1 : 0;
    session->waiting_for_debugger = break_on_start ? 1 : 0;
}

QJS_CDP_EXTERN int QJS_CdpIsClientConnected(const QJSCdpSession *session)
{
    return (session && session->client_connected) ? 1 : 0;
}

QJS_CDP_EXTERN QJSDebugSignal *QJS_CdpAcquireSignal(QJSCdpSession *session)
{
    if (!session || !session->attached)
        return NULL;
    return QJS_DebugAcquireSignal(session->rt);
}

/* --- Command Parameter Helpers --- */

static int cdp_parse_u32_str(const char *s, uint32_t *out)
{
    uint64_t v = 0;
    if (!s || !*s)
        return -1;
    while (*s) {
        if (*s < '0' || *s > '9')
            return -1;
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > UINT32_MAX)
            return -1;
        s++;
    }
    *out = (uint32_t)v;
    return 0;
}

static int cdp_parse_bp_id(const char *s, uint32_t *out)
{
    if (!s)
        return -1;
    if (memcmp(s, "bp:", 3) == 0)
        return cdp_parse_u32_str(s + 3, out);
    return cdp_parse_u32_str(s, out);
}

static int cdp_parse_call_frame_id(const char *cf_id, uint64_t *out_sid, uint32_t *out_idx)
{
    const char *p;
    uint64_t sid = 0;
    uint64_t idx = 0;
    if (!cf_id || memcmp(cf_id, "cf:", 3) != 0)
        return -1;
    p = cf_id + 3;
    if (!*p || *p < '0' || *p > '9')
        return -1;
    while (*p >= '0' && *p <= '9') {
        uint64_t digit = (uint64_t)(*p - '0');
        if (sid > (UINT64_MAX - digit) / 10u)
            return -1;
        sid = sid * 10u + digit;
        p++;
    }
    if (*p != ':')
        return -1;
    p++;
    if (!*p || *p < '0' || *p > '9')
        return -1;
    while (*p >= '0' && *p <= '9') {
        idx = idx * 10u + (uint64_t)(*p - '0');
        if (idx > UINT32_MAX)
            return -1;
        p++;
    }
    if (*p != '\0')
        return -1;
    *out_sid = sid;
    *out_idx = (uint32_t)idx;
    return 0;
}

static void cdp_write_location(CdpStrBuf *sb, const QJSDebugLocation *loc)
{
    char sid_buf[24];
    snprintf(sid_buf, sizeof(sid_buf), "%" PRIu32, loc->script_id);
    cdp_sb_puts(sb, "{\"scriptId\":");
    cdp_sb_json_cstr(sb, sid_buf);
    cdp_sb_puts(sb, ",\"lineNumber\":");
    cdp_sb_put_i64(sb, loc->line > 0 ? loc->line - 1 : 0);
    cdp_sb_puts(sb, ",\"columnNumber\":");
    cdp_sb_put_i64(sb, loc->col > 0 ? loc->col - 1 : 0);
    cdp_sb_putc(sb, '}');
}

/* --- CDP Command Handlers --- */

static void cdp_cmd_runtime_evaluate(QJSCdpSession *s, const CdpJsonVal *id_val,
                                     const CdpJsonVal *params)
{
    size_t expr_len = 0;
    const char *expr = cdp_json_get_str(params, "expression", &expr_len);
    const char *group = cdp_json_get_str(params, "objectGroup", NULL);
    int return_by_value = cdp_json_get_bool(params, "returnByValue", 0);
    int gen_preview = cdp_json_get_bool(params, "generatePreview", 0);
    int silent = cdp_json_get_bool(params, "silent", 0);
    JSContext *target_ctx = NULL;
    char err_buf[128];
    QJSDebugEvalResult er;
    CdpStrBuf sb;

    if (!expr) {
        cdp_send_error(s, id_val, -32602, "Missing expression");
        return;
    }
    err_buf[0] = '\0';
    if (cdp_resolve_context(s, params, "contextId", &target_ctx, err_buf, sizeof(err_buf)) < 0) {
        cdp_send_error(s, id_val, -32000, err_buf[0] ? err_buf : "Cannot find context");
        return;
    }

    er.value = JS_UNDEFINED;
    er.exception = JS_UNDEFINED;
    er.threw = 0;

    if (s->is_paused || silent) {
        if (QJS_DebugEvalIsolated(target_ctx, expr, expr_len, JS_EVAL_TYPE_GLOBAL, &er) < 0) {
            cdp_send_error(s, id_val, -32000, "Evaluation failed");
            return;
        }
    } else {
        JSValue r = JS_Eval(target_ctx, expr, expr_len, "<eval>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) {
            er.threw = 1;
            er.exception = JS_GetException(target_ctx);
            er.value = JS_UNDEFINED;
        } else {
            er.threw = 0;
            er.value = r;
            er.exception = JS_UNDEFINED;
        }
    }

    cdp_sb_init(&sb);
    if (er.threw) {
        cdp_sb_puts(&sb, "{\"result\":");
        (void)cdp_write_remote_object(&sb, s, target_ctx, er.exception, group, 0, gen_preview);
        cdp_sb_puts(&sb, ",\"exceptionDetails\":");
        cdp_write_exception_details(&sb, s, target_ctx, er.exception, "Uncaught", NULL);
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(target_ctx, er.exception);
        cdp_send_result_sb(s, id_val, &sb);
    } else {
        cdp_sb_puts(&sb, "{\"result\":");
        if (cdp_write_remote_object(&sb, s, target_ctx, er.value, group, return_by_value,
                                    gen_preview) < 0) {
            JS_FreeValue(target_ctx, er.value);
            cdp_sb_free(&sb);
            cdp_send_error(s, id_val, -32000, "Object could not be serialized by value");
            return;
        }
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(target_ctx, er.value);
        cdp_send_result_sb(s, id_val, &sb);
    }
    cdp_sb_free(&sb);
}

static void cdp_cmd_runtime_call_function_on(QJSCdpSession *s, const CdpJsonVal *id_val,
                                             const CdpJsonVal *params)
{
    size_t decl_len = 0;
    const char *decl = cdp_json_get_str(params, "functionDeclaration", &decl_len);
    const char *object_id = cdp_json_get_str(params, "objectId", NULL);
    const char *group = cdp_json_get_str(params, "objectGroup", NULL);
    char *inherited_group = NULL;
    const char *effective_group = NULL;
    int return_by_value = cdp_json_get_bool(params, "returnByValue", 0);
    int gen_preview = cdp_json_get_bool(params, "generatePreview", 0);
    int silent = cdp_json_get_bool(params, "silent", 0);
    const CdpJsonVal *args_arr = cdp_json_obj_get(params, "arguments");
    JSContext *ctx = NULL;
    JSValue this_obj = JS_UNDEFINED;
    CdpStrBuf wrap;
    QJSDebugEvalResult fn_res;
    QJSDebugEvalResult call_res;
    JSValue *argv = NULL;
    size_t argc = 0;
    size_t i;
    CdpStrBuf sb;

    if (!decl) {
        cdp_send_error(s, id_val, -32602, "Missing functionDeclaration");
        return;
    }

    if (object_id) {
        CdpHandleEntry *e = cdp_handle_find(s, object_id);
        if (!e) {
            cdp_send_error(s, id_val, -32000, "Could not find object with given id");
            return;
        }
        ctx = e->ctx;
        this_obj = JS_DupValue(ctx, e->val);
        /* CDP Runtime.callFunctionOn: when objectGroup is omitted and objectId is given,
         * inherit the receiver object's objectGroup. */
        if (!group && e->group && e->group[0])
            inherited_group = cdp_strdup(e->group);
    } else {
        char err_buf[128];
        err_buf[0] = '\0';
        if (cdp_resolve_context(s, params, "executionContextId", &ctx, err_buf, sizeof(err_buf)) <
            0) {
            cdp_send_error(s, id_val, -32000, err_buf[0] ? err_buf : "Cannot find context");
            return;
        }
        this_obj = JS_GetGlobalObject(ctx);
    }
    effective_group = group ? group : inherited_group;

    /* Compile "(<functionDeclaration>)" isolated so it never fires scriptParsed or pauses. */
    cdp_sb_init(&wrap);
    cdp_sb_putc(&wrap, '(');
    cdp_sb_put(&wrap, decl, decl_len);
    cdp_sb_putc(&wrap, ')');
    if (wrap.err ||
        QJS_DebugEvalIsolated(ctx, wrap.data, wrap.len, JS_EVAL_TYPE_GLOBAL, &fn_res) < 0) {
        cdp_sb_free(&wrap);
        JS_FreeValue(ctx, this_obj);
        free(inherited_group);
        cdp_send_error(s, id_val, -32000, "Failed to compile functionDeclaration");
        return;
    }
    cdp_sb_free(&wrap);

    if (fn_res.threw) {
        cdp_sb_init(&sb);
        cdp_sb_puts(&sb, "{\"result\":");
        (void)cdp_write_remote_object(&sb, s, ctx, fn_res.exception, effective_group, 0,
                                      gen_preview);
        cdp_sb_puts(&sb, ",\"exceptionDetails\":");
        cdp_write_exception_details(&sb, s, ctx, fn_res.exception, "Uncaught", NULL);
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(ctx, fn_res.exception);
        JS_FreeValue(ctx, this_obj);
        free(inherited_group);
        cdp_send_result_sb(s, id_val, &sb);
        cdp_sb_free(&sb);
        return;
    }

    if (!JS_IsFunction(ctx, fn_res.value)) {
        JS_FreeValue(ctx, fn_res.value);
        JS_FreeValue(ctx, this_obj);
        free(inherited_group);
        cdp_send_error(s, id_val, -32000, "functionDeclaration did not evaluate to a function");
        return;
    }

    if (args_arr && args_arr->type == CDP_JSON_ARRAY && args_arr->u.array.len > 0) {
        argc = args_arr->u.array.len;
        argv = (JSValue *)malloc(argc * sizeof(JSValue));
        if (!argv) {
            JS_FreeValue(ctx, fn_res.value);
            JS_FreeValue(ctx, this_obj);
            free(inherited_group);
            cdp_send_error(s, id_val, -32000, "Out of memory");
            return;
        }
        for (i = 0; i < argc; i++) {
            if (cdp_parse_call_argument(s, ctx, args_arr->u.array.items[i], &argv[i]) < 0) {
                size_t j;
                for (j = 0; j < i; j++)
                    JS_FreeValue(ctx, argv[j]);
                free(argv);
                JS_FreeValue(ctx, fn_res.value);
                JS_FreeValue(ctx, this_obj);
                free(inherited_group);
                cdp_send_error(s, id_val, -32000, "Could not resolve CallArgument");
                return;
            }
        }
    }

    call_res.value = JS_UNDEFINED;
    call_res.exception = JS_UNDEFINED;
    call_res.threw = 0;
    if (s->is_paused || silent) {
        (void)QJS_DebugCallIsolated(ctx, fn_res.value, this_obj, (int)argc, (JSValueConst *)argv,
                                    &call_res);
    } else {
        JSValue r = JS_Call(ctx, fn_res.value, this_obj, (int)argc, (JSValueConst *)argv);
        if (JS_IsException(r)) {
            call_res.threw = 1;
            call_res.exception = JS_GetException(ctx);
        } else {
            call_res.value = r;
        }
    }

    for (i = 0; i < argc; i++)
        JS_FreeValue(ctx, argv[i]);
    free(argv);
    JS_FreeValue(ctx, fn_res.value);
    JS_FreeValue(ctx, this_obj);

    cdp_sb_init(&sb);
    if (call_res.threw) {
        cdp_sb_puts(&sb, "{\"result\":");
        (void)cdp_write_remote_object(&sb, s, ctx, call_res.exception, effective_group, 0,
                                      gen_preview);
        cdp_sb_puts(&sb, ",\"exceptionDetails\":");
        cdp_write_exception_details(&sb, s, ctx, call_res.exception, "Uncaught", NULL);
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(ctx, call_res.exception);
        free(inherited_group);
        cdp_send_result_sb(s, id_val, &sb);
    } else {
        cdp_sb_puts(&sb, "{\"result\":");
        if (cdp_write_remote_object(&sb, s, ctx, call_res.value, effective_group, return_by_value,
                                    gen_preview) < 0) {
            JS_FreeValue(ctx, call_res.value);
            free(inherited_group);
            cdp_sb_free(&sb);
            cdp_send_error(s, id_val, -32000, "Object could not be serialized by value");
            return;
        }
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(ctx, call_res.value);
        free(inherited_group);
        cdp_send_result_sb(s, id_val, &sb);
    }
    cdp_sb_free(&sb);
}

static void cdp_cmd_runtime_compile_script(QJSCdpSession *s, const CdpJsonVal *id_val,
                                           const CdpJsonVal *params)
{
    size_t expr_len = 0;
    const char *expr = cdp_json_get_str(params, "expression", &expr_len);
    const char *src_url = cdp_json_get_str(params, "sourceURL", NULL);
    int persist = cdp_json_get_bool(params, "persistScript", 0);
    JSContext *target_ctx = NULL;
    char err_buf[128];
    uint32_t before_scripts = 0;
    JSValue compiled = JS_UNDEFINED;
    JSValue exc = JS_UNDEFINED;
    int threw = 0;

    if (!expr) {
        cdp_send_error(s, id_val, -32602, "Missing expression");
        return;
    }
    err_buf[0] = '\0';
    if (cdp_resolve_context(s, params, "executionContextId", &target_ctx, err_buf,
                            sizeof(err_buf)) < 0) {
        cdp_send_error(s, id_val, -32000, err_buf[0] ? err_buf : "Cannot find context");
        return;
    }

    if (s->attached)
        before_scripts = QJS_DebugGetScriptCount(s->rt);

    if (s->is_paused || !persist) {
        QJSDebugEvalResult er;
        if (QJS_DebugEvalIsolated(target_ctx, expr, expr_len,
                                  JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY, &er) < 0) {
            cdp_send_error(s, id_val, -32000, "Compilation failed");
            return;
        }
        threw = er.threw;
        compiled = er.value;
        exc = er.exception;
    } else {
        compiled = JS_Eval(target_ctx, expr, expr_len, src_url ? src_url : "",
                           JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(compiled)) {
            threw = 1;
            exc = JS_GetException(target_ctx);
            compiled = JS_UNDEFINED;
        }
    }

    if (threw) {
        CdpStrBuf sb;
        cdp_sb_init(&sb);
        cdp_sb_puts(&sb, "{\"exceptionDetails\":");
        cdp_write_exception_details(&sb, s, target_ctx, exc, "Uncaught", NULL);
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(target_ctx, exc);
        cdp_send_result_sb(s, id_val, &sb);
        cdp_sb_free(&sb);
        return;
    }

    if (persist) {
        char opt_sid[32];
        CdpCompiledScript *cs;
        opt_sid[0] = '\0';
        if (s->attached) {
            uint32_t after_scripts = QJS_DebugGetScriptCount(s->rt);
            if (after_scripts > before_scripts) {
                uint32_t l1_sid = QJS_DebugGetScriptIdAt(s->rt, after_scripts - 1);
                if (l1_sid != 0)
                    snprintf(opt_sid, sizeof(opt_sid), "%" PRIu32, l1_sid);
            }
        }
        cs = cdp_compiled_script_store(s, target_ctx, opt_sid[0] ? opt_sid : NULL, compiled);
        if (!cs) {
            cdp_send_error(s, id_val, -32000, "Out of memory");
            return;
        }
        {
            CdpStrBuf sb;
            cdp_sb_init(&sb);
            cdp_sb_puts(&sb, "{\"scriptId\":");
            cdp_sb_json_cstr(&sb, cs->script_id);
            cdp_sb_putc(&sb, '}');
            cdp_send_result_sb(s, id_val, &sb);
            cdp_sb_free(&sb);
        }
    } else {
        JS_FreeValue(target_ctx, compiled);
        cdp_send_result(s, id_val, "{}", 2);
    }
}

static void cdp_cmd_runtime_run_script(QJSCdpSession *s, const CdpJsonVal *id_val,
                                       const CdpJsonVal *params)
{
    const char *script_id = cdp_json_get_str(params, "scriptId", NULL);
    const char *group = cdp_json_get_str(params, "objectGroup", NULL);
    int return_by_value = cdp_json_get_bool(params, "returnByValue", 0);
    int gen_preview = cdp_json_get_bool(params, "generatePreview", 0);
    int silent = cdp_json_get_bool(params, "silent", 0);
    CdpCompiledScript *cs;
    JSContext *target_ctx;
    JSValue func_obj = JS_UNDEFINED;
    QJSDebugEvalResult er;
    CdpStrBuf sb;

    if (!script_id) {
        cdp_send_error(s, id_val, -32602, "Missing scriptId");
        return;
    }
    cs = cdp_compiled_script_find(s, script_id);
    if (!cs) {
        cdp_send_error(s, id_val, -32000, "No script for id");
        return;
    }
    target_ctx = cs->ctx;
    if (cdp_json_obj_get(params, "executionContextId") != NULL) {
        JSContext *req_ctx = NULL;
        char err_buf[128];
        err_buf[0] = '\0';
        if (cdp_resolve_context(s, params, "executionContextId", &req_ctx, err_buf,
                                sizeof(err_buf)) < 0) {
            cdp_send_error(s, id_val, -32000, err_buf[0] ? err_buf : "Cannot find context");
            return;
        }
        target_ctx = req_ctx;
    }

    /* Consume the persisted entry once scriptId and executionContextId are validated;
     * keep func_obj alive locally until result/exception serialization finishes so the
     * bytecode and its realm are released immediately afterward (matching V8 inspector). */
    if (cdp_compiled_script_take(s, script_id, NULL, &func_obj) < 0) {
        cdp_send_error(s, id_val, -32000, "No script for id");
        return;
    }

    er.value = JS_UNDEFINED;
    er.exception = JS_UNDEFINED;
    er.threw = 0;

    if (s->is_paused || silent) {
        if (QJS_DebugEvalFunctionIsolated(target_ctx, func_obj, &er) < 0) {
            JS_FreeValueRT(s->rt, func_obj);
            cdp_send_error(s, id_val, -32000, "Script execution failed");
            return;
        }
    } else {
        JSValue r = JS_EvalFunction(target_ctx, JS_DupValue(target_ctx, func_obj));
        if (JS_IsException(r)) {
            er.threw = 1;
            er.exception = JS_GetException(target_ctx);
        } else {
            er.value = r;
        }
    }

    cdp_sb_init(&sb);
    if (er.threw) {
        cdp_sb_puts(&sb, "{\"result\":");
        (void)cdp_write_remote_object(&sb, s, target_ctx, er.exception, group, 0, gen_preview);
        cdp_sb_puts(&sb, ",\"exceptionDetails\":");
        cdp_write_exception_details(&sb, s, target_ctx, er.exception, "Uncaught", NULL);
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(target_ctx, er.exception);
        cdp_send_result_sb(s, id_val, &sb);
    } else {
        cdp_sb_puts(&sb, "{\"result\":");
        if (cdp_write_remote_object(&sb, s, target_ctx, er.value, group, return_by_value,
                                    gen_preview) < 0) {
            JS_FreeValue(target_ctx, er.value);
            cdp_sb_free(&sb);
            JS_FreeValueRT(s->rt, func_obj);
            cdp_send_error(s, id_val, -32000, "Object could not be serialized by value");
            return;
        }
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(target_ctx, er.value);
        cdp_send_result_sb(s, id_val, &sb);
    }
    cdp_sb_free(&sb);
    JS_FreeValueRT(s->rt, func_obj);
}

static void cdp_cmd_debugger_set_breakpoint_by_url(QJSCdpSession *s, const CdpJsonVal *id_val,
                                                   const CdpJsonVal *params)
{
    int line_found = 0, col_found = 0;
    int line_cdp = cdp_json_get_int(params, "lineNumber", 0, &line_found);
    int col_cdp = cdp_json_get_int(params, "columnNumber", -1, &col_found);
    QJSDebugBreakpointSpec spec;
    uint32_t bp_id = 0;
    QJSDebugLocation stack_locs[32];
    QJSDebugLocation *locs = stack_locs;
    uint32_t cap = 32;
    uint32_t script_count = 0;
    uint32_t loc_count = 0, written = 0, i;
    CdpStrBuf sb;
    char bpid_str[32];

    if (!line_found || line_cdp < 0 || line_cdp >= INT_MAX ||
        (col_found && (col_cdp < 0 || col_cdp >= INT_MAX))) {
        cdp_send_error(s, id_val, -32602, "Invalid lineNumber");
        return;
    }

    /* Layer 1 binds at most one location per registered script, so sizing to script_count
     * guarantees complete locations in a single registration call with zero OOB read. */
    script_count = s->attached ? QJS_DebugGetScriptCount(s->rt) : 0;
    if (script_count > cap) {
        locs = (QJSDebugLocation *)malloc(script_count * sizeof(*locs));
        if (!locs) {
            cdp_send_error(s, id_val, -32000, "Out of memory");
            return;
        }
        cap = script_count;
    }

    memset(&spec, 0, sizeof(spec));
    spec.url = cdp_json_get_str(params, "url", NULL);
    spec.url_regex = cdp_json_get_str(params, "urlRegex", NULL);
    spec.script_hash = cdp_json_get_str(params, "scriptHash", NULL);
    spec.condition = cdp_json_get_str(params, "condition", NULL);
    spec.line = line_cdp + 1;
    spec.col = (col_found && col_cdp >= 0) ? (col_cdp + 1) : 0;

    if (QJS_DebugSetBreakpoint(s->rt, &spec, &bp_id, locs, cap, &loc_count) < 0) {
        if (locs != stack_locs)
            free(locs);
        cdp_send_error(s, id_val, -32000, "Failed to set breakpoint");
        return;
    }

    written = (loc_count < cap) ? loc_count : cap;
    snprintf(bpid_str, sizeof(bpid_str), "bp:%" PRIu32, bp_id);
    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"breakpointId\":");
    cdp_sb_json_cstr(&sb, bpid_str);
    cdp_sb_puts(&sb, ",\"locations\":[");
    for (i = 0; i < written; i++) {
        if (i > 0)
            cdp_sb_putc(&sb, ',');
        cdp_write_location(&sb, &locs[i]);
    }
    cdp_sb_puts(&sb, "]}");
    if (locs != stack_locs)
        free(locs);
    cdp_send_result_sb(s, id_val, &sb);
    cdp_sb_free(&sb);
}

static void cdp_cmd_debugger_set_breakpoint(QJSCdpSession *s, const CdpJsonVal *id_val,
                                            const CdpJsonVal *params)
{
    const CdpJsonVal *loc = cdp_json_obj_get(params, "location");
    const char *sid_str = cdp_json_get_str(loc, "scriptId", NULL);
    uint32_t script_id = 0;
    int line_found = 0, col_found = 0;
    int line_cdp = cdp_json_get_int(loc, "lineNumber", 0, &line_found);
    int col_cdp = cdp_json_get_int(loc, "columnNumber", -1, &col_found);
    QJSDebugBreakpointSpec spec;
    uint32_t bp_id = 0;
    QJSDebugLocation actual_loc;
    uint32_t loc_count = 0;
    CdpStrBuf sb;
    char bpid_str[32];

    if (!loc || !sid_str || cdp_parse_u32_str(sid_str, &script_id) < 0 || !line_found ||
        line_cdp < 0 || line_cdp >= INT_MAX || (col_found && (col_cdp < 0 || col_cdp >= INT_MAX))) {
        cdp_send_error(s, id_val, -32602, "Invalid location");
        return;
    }

    memset(&spec, 0, sizeof(spec));
    spec.script_id = script_id;
    spec.line = line_cdp + 1;
    spec.col = (col_found && col_cdp >= 0) ? (col_cdp + 1) : 0;
    spec.condition = cdp_json_get_str(params, "condition", NULL);

    if (QJS_DebugSetBreakpoint(s->rt, &spec, &bp_id, &actual_loc, 1, &loc_count) < 0 ||
        loc_count == 0) {
        cdp_send_error(s, id_val, -32000, "Could not resolve breakpoint location");
        return;
    }

    snprintf(bpid_str, sizeof(bpid_str), "bp:%" PRIu32, bp_id);
    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"breakpointId\":");
    cdp_sb_json_cstr(&sb, bpid_str);
    cdp_sb_puts(&sb, ",\"actualLocation\":");
    cdp_write_location(&sb, &actual_loc);
    cdp_sb_putc(&sb, '}');
    cdp_send_result_sb(s, id_val, &sb);
    cdp_sb_free(&sb);
}

static void cdp_cmd_debugger_get_possible_breakpoints(QJSCdpSession *s, const CdpJsonVal *id_val,
                                                      const CdpJsonVal *params)
{
    const CdpJsonVal *start = cdp_json_obj_get(params, "start");
    const CdpJsonVal *end = cdp_json_obj_get(params, "end");
    const char *sid_str = cdp_json_get_str(start, "scriptId", NULL);
    uint32_t script_id = 0;
    int sl_found = 0, sc_found = 0, el_found = 0, ec_found = 0;
    int start_line = cdp_json_get_int(start, "lineNumber", 0, &sl_found);
    int start_col = cdp_json_get_int(start, "columnNumber", 0, &sc_found);
    int end_line = cdp_json_get_int(end, "lineNumber", 0, &el_found);
    int end_col = cdp_json_get_int(end, "columnNumber", 0, &ec_found);
    int q_sl, q_sc, q_el, q_ec;
    uint32_t total = 0, count = 0, written = 0, i;
    QJSDebugLocation *locs = NULL;
    CdpStrBuf sb;

    if (!start || !sid_str || cdp_parse_u32_str(sid_str, &script_id) < 0 || !sl_found ||
        start_line < 0 || start_line >= INT_MAX ||
        (sc_found && (start_col < 0 || start_col >= INT_MAX)) ||
        (el_found && (end_line < 0 || end_line >= INT_MAX)) ||
        (ec_found && (end_col < 0 || end_col >= INT_MAX))) {
        cdp_send_error(s, id_val, -32602, "Invalid start location");
        return;
    }

    q_sl = start_line + 1;
    q_sc = sc_found ? (start_col + 1) : 1;
    q_el = el_found ? (end_line + 1) : 0;
    q_ec = ec_found ? (end_col + 1) : 0;

    /* Pass 1: count all matching locations (read-only). */
    if (QJS_DebugGetPossibleBreakpoints(s->rt, script_id, q_sl, q_sc, q_el, q_ec, NULL, 0, &total) <
        0) {
        cdp_send_error(s, id_val, -32000, "Failed to query possible breakpoints");
        return;
    }
    if (total > 0) {
        locs = (QJSDebugLocation *)malloc(total * sizeof(*locs));
        if (!locs) {
            cdp_send_error(s, id_val, -32000, "Out of memory");
            return;
        }
        /* Pass 2: fill exact buffer and clamp written count defensively. */
        if (QJS_DebugGetPossibleBreakpoints(s->rt, script_id, q_sl, q_sc, q_el, q_ec, locs, total,
                                            &count) < 0) {
            free(locs);
            cdp_send_error(s, id_val, -32000, "Failed to query possible breakpoints");
            return;
        }
        written = (count < total) ? count : total;
    }

    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"locations\":[");
    for (i = 0; i < written; i++) {
        if (i > 0)
            cdp_sb_putc(&sb, ',');
        cdp_write_location(&sb, &locs[i]);
    }
    cdp_sb_puts(&sb, "]}");
    free(locs);
    cdp_send_result_sb(s, id_val, &sb);
    cdp_sb_free(&sb);
}

static void cdp_cmd_debugger_eval_on_frame(QJSCdpSession *s, const CdpJsonVal *id_val,
                                           const CdpJsonVal *params)
{
    const char *cf_id = cdp_json_get_str(params, "callFrameId", NULL);
    size_t expr_len = 0;
    const char *expr = cdp_json_get_str(params, "expression", &expr_len);
    const char *group = cdp_json_get_str(params, "objectGroup", NULL);
    int return_by_value = cdp_json_get_bool(params, "returnByValue", 0);
    int gen_preview = cdp_json_get_bool(params, "generatePreview", 0);
    uint64_t sid = 0;
    uint32_t frame_idx = 0;
    QJSDebugEvalResult er;
    CdpStrBuf sb;

    if (!s->is_paused) {
        cdp_send_error(s, id_val, -32000, "Can only perform operation while paused.");
        return;
    }
    if (!cf_id || !expr || cdp_parse_call_frame_id(cf_id, &sid, &frame_idx) < 0 ||
        sid != QJS_DebugGetSessionId(s->rt)) {
        cdp_send_error(s, id_val, -32000, "Invalid callFrameId");
        return;
    }

    if (!s->ctx) {
        cdp_send_error(s, id_val, -32000, "Execution context is no longer available");
        return;
    }
    if (QJS_DebugEvalInFrame(s->ctx, frame_idx, expr, expr_len, &er) < 0) {
        cdp_send_error(s, id_val, -32000, "Frame evaluation failed");
        return;
    }

    cdp_sb_init(&sb);
    if (er.threw) {
        cdp_sb_puts(&sb, "{\"result\":");
        (void)cdp_write_remote_object(&sb, s, s->ctx, er.exception, group, 0, gen_preview);
        cdp_sb_puts(&sb, ",\"exceptionDetails\":");
        cdp_write_exception_details(&sb, s, s->ctx, er.exception, "Uncaught", NULL);
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(s->ctx, er.exception);
        cdp_send_result_sb(s, id_val, &sb);
    } else {
        cdp_sb_puts(&sb, "{\"result\":");
        if (cdp_write_remote_object(&sb, s, s->ctx, er.value, group, return_by_value, gen_preview) <
            0) {
            JS_FreeValue(s->ctx, er.value);
            cdp_sb_free(&sb);
            cdp_send_error(s, id_val, -32000, "Object could not be serialized by value");
            return;
        }
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(s->ctx, er.value);
        cdp_send_result_sb(s, id_val, &sb);
    }
    cdp_sb_free(&sb);
}

static void cdp_cmd_debugger_set_variable_value(QJSCdpSession *s, const CdpJsonVal *id_val,
                                                const CdpJsonVal *params)
{
    const char *cf_id = cdp_json_get_str(params, "callFrameId", NULL);
    const char *var_name = cdp_json_get_str(params, "variableName", NULL);
    const CdpJsonVal *new_val_obj = cdp_json_obj_get(params, "newValue");
    int scope_found = 0;
    int scope_num = cdp_json_get_int(params, "scopeNumber", -1, &scope_found);
    uint64_t sid = 0;
    uint32_t frame_idx = 0;
    JSValue val = JS_UNDEFINED;
    int rc;

    if (!s->is_paused) {
        cdp_send_error(s, id_val, -32000, "Can only perform operation while paused.");
        return;
    }
    if (!cf_id || !var_name || !scope_found || !new_val_obj ||
        cdp_parse_call_frame_id(cf_id, &sid, &frame_idx) < 0 ||
        sid != QJS_DebugGetSessionId(s->rt)) {
        cdp_send_error(s, id_val, -32602, "Invalid setVariableValue parameters");
        return;
    }
    if (!s->ctx) {
        cdp_send_error(s, id_val, -32000, "Execution context is no longer available");
        return;
    }
    if (cdp_parse_call_argument(s, s->ctx, new_val_obj, &val) < 0) {
        cdp_send_error(s, id_val, -32000, "Invalid newValue CallArgument");
        return;
    }
    rc = QJS_DebugSetFrameVar(s->ctx, frame_idx, scope_num, var_name, val);
    JS_FreeValue(s->ctx, val);
    if (rc < 0) {
        cdp_send_error(s, id_val, -32000, "Failed to update variable value");
        return;
    }
    cdp_send_result(s, id_val, "{}", 2);
}

static void cdp_set_async_stack_depth(QJSCdpSession *s, int max_depth)
{
    if (max_depth < 0)
        max_depth = 0;
    if (max_depth > 64)
        max_depth = 64;
    s->async_stack_depth = (uint32_t)max_depth;
    if (s->attached) {
        if (s->async_stack_depth > 0) {
            (void)QJS_DebugSetPromiseHook(s->rt, cdp_promise_hook, s);
        } else {
            (void)QJS_DebugSetPromiseHook(s->rt, NULL, NULL);
            cdp_async_cache_clear(s);
        }
    }
}

/* --- Main CDP JSON-RPC Dispatcher --- */

QJS_CDP_EXTERN int QJS_CdpDispatch(QJSCdpSession *session, const char *json, size_t len)
{
    CdpJsonVal *root;
    const CdpJsonVal *id_val;
    const CdpJsonVal *params;
    const char *method;

    if (!session || !json)
        return -1;
    if (!session->client_connected) {
        if (QJS_CdpOnClientConnected(session) < 0)
            return -1;
    }

    root = cdp_json_parse(json, len);
    if (!root || root->type != CDP_JSON_OBJECT) {
        cdp_json_free(root);
        cdp_send_error(session, NULL, -32700, "Parse error");
        return -1;
    }

    id_val = cdp_json_obj_get(root, "id");
    params = cdp_json_obj_get(root, "params");
    method = cdp_json_get_str(root, "method", NULL);
    if (!method) {
        cdp_send_error(session, id_val, -32600, "Invalid Request: missing method");
        cdp_json_free(root);
        return -1;
    }

    /* --- Runtime domain --- */
    if (strcmp(method, "Runtime.enable") == 0) {
        int was_enabled = session->runtime_enabled;
        uint32_t i;
        session->runtime_enabled = 1;
        cdp_sync_live_contexts(session);
        for (i = 0; i < session->exec_ctx_len; i++) {
            if (!session->exec_ctxs[i].reported)
                cdp_emit_exec_context_created(session, &session->exec_ctxs[i]);
        }
        if (!was_enabled)
            cdp_console_ring_replay(session, 1, 0);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Runtime.disable") == 0) {
        uint32_t i;
        session->runtime_enabled = 0;
        for (i = 0; i < session->exec_ctx_len; i++)
            session->exec_ctxs[i].reported = 0;
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Runtime.runIfWaitingForDebugger") == 0) {
        int should_arm_brk = (session->break_on_start != 0);
        session->waiting_for_debugger = 0;
        session->break_on_start = 0;
        cdp_send_result(session, id_val, "{}", 2);
        if (should_arm_brk && session->attached && session->debugger_enabled &&
            !session->user_skip_all_pauses) {
            QJSDebugSignal *sig = QJS_DebugAcquireSignal(session->rt);
            if (sig) {
                (void)QJS_DebugSignalPause(sig);
                QJS_DebugReleaseSignal(sig);
            }
        }
    } else if (strcmp(method, "Runtime.evaluate") == 0) {
        cdp_cmd_runtime_evaluate(session, id_val, params);
    } else if (strcmp(method, "Runtime.callFunctionOn") == 0) {
        cdp_cmd_runtime_call_function_on(session, id_val, params);
    } else if (strcmp(method, "Runtime.getProperties") == 0) {
        CdpStrBuf sb;
        char err_buf[128];
        err_buf[0] = '\0';
        cdp_sb_init(&sb);
        if (cdp_build_get_properties_result(&sb, session, params, err_buf, sizeof(err_buf)) < 0)
            cdp_send_error(session, id_val, -32000, err_buf[0] ? err_buf : "getProperties failed");
        else
            cdp_send_result_sb(session, id_val, &sb);
        cdp_sb_free(&sb);
    } else if (strcmp(method, "Runtime.releaseObject") == 0) {
        const char *oid = cdp_json_get_str(params, "objectId", NULL);
        if (oid)
            (void)cdp_handle_release(session, oid);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Runtime.releaseObjectGroup") == 0) {
        const char *grp = cdp_json_get_str(params, "objectGroup", NULL);
        if (grp)
            cdp_handle_release_group(session, grp);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Runtime.discardConsoleEntries") == 0) {
        cdp_console_ring_clear_all(session);
        cdp_handle_release_group(session, "console");
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Runtime.terminateExecution") == 0) {
        if (session->attached) {
            QJSDebugSignal *sig = QJS_DebugAcquireSignal(session->rt);
            if (sig) {
                (void)QJS_DebugSignalAbortEval(sig);
                QJS_DebugReleaseSignal(sig);
            }
        }
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Runtime.compileScript") == 0) {
        cdp_cmd_runtime_compile_script(session, id_val, params);
    } else if (strcmp(method, "Runtime.runScript") == 0) {
        cdp_cmd_runtime_run_script(session, id_val, params);
    } else if (strcmp(method, "Runtime.setAsyncCallStackDepth") == 0) {
        int d = cdp_json_get_int(params, "maxDepth", 0, NULL);
        cdp_set_async_stack_depth(session, d);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Runtime.getIsolateId") == 0) {
        char iso_buf[64];
        int n = snprintf(iso_buf, sizeof(iso_buf), "{\"id\":\"qjs-iso-%" PRIxPTR "\"}",
                         (uintptr_t)session);
        cdp_send_result(session, id_val, iso_buf, n > 0 ? (size_t)n : 0);
    } else if (strcmp(method, "Runtime.setCustomObjectFormatterEnabled") == 0 ||
               strcmp(method, "Runtime.setMaxCallStackSizeToCapture") == 0 ||
               strcmp(method, "Runtime.addBinding") == 0 ||
               strcmp(method, "Runtime.removeBinding") == 0) {
        cdp_send_result(session, id_val, "{}", 2);
    }
    /* --- Debugger domain --- */
    else if (strcmp(method, "Debugger.enable") == 0) {
        char dbg_buf[64];
        int n;
        uint32_t count, i;
        session->debugger_enabled = 1;
        cdp_sync_pause_gate(session);
        if (session->attached) {
            count = QJS_DebugGetScriptCount(session->rt);
            for (i = 0; i < count; i++) {
                uint32_t sid = QJS_DebugGetScriptIdAt(session->rt, i);
                QJSDebugScriptInfo si;
                if (QJS_DebugGetScriptInfo(session->rt, sid, &si) == 0)
                    cdp_emit_script_parsed(session, &si);
            }
        }
        n = snprintf(dbg_buf, sizeof(dbg_buf), "{\"debuggerId\":\"qjs-dbg-%" PRIxPTR "\"}",
                     (uintptr_t)session);
        cdp_send_result(session, id_val, dbg_buf, n > 0 ? (size_t)n : 0);
    } else if (strcmp(method, "Debugger.disable") == 0) {
        session->debugger_enabled = 0;
        cdp_sync_pause_gate(session);
        cdp_set_async_stack_depth(session, 0);
        if (session->is_paused) {
            session->resume_action = QJS_DEBUG_RESUME_CONTINUE;
            session->resume_requested = 1;
        }
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.pause") == 0) {
        (void)QJS_CdpRequestFastPause(session);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.resume") == 0) {
        if (session->is_paused) {
            session->resume_action = QJS_DEBUG_RESUME_CONTINUE;
            session->resume_requested = 1;
        }
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.stepOver") == 0) {
        if (session->is_paused) {
            session->resume_action = QJS_DEBUG_RESUME_STEP_OVER;
            session->resume_requested = 1;
        }
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.stepInto") == 0) {
        if (session->is_paused) {
            session->resume_action = QJS_DEBUG_RESUME_STEP_INTO;
            session->resume_requested = 1;
        }
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.stepOut") == 0) {
        if (session->is_paused) {
            session->resume_action = QJS_DEBUG_RESUME_STEP_OUT;
            session->resume_requested = 1;
        }
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.setBreakpointByUrl") == 0) {
        cdp_cmd_debugger_set_breakpoint_by_url(session, id_val, params);
    } else if (strcmp(method, "Debugger.setBreakpoint") == 0) {
        cdp_cmd_debugger_set_breakpoint(session, id_val, params);
    } else if (strcmp(method, "Debugger.removeBreakpoint") == 0) {
        const char *bpid_str = cdp_json_get_str(params, "breakpointId", NULL);
        uint32_t bp_id = 0;
        if (!bpid_str || cdp_parse_bp_id(bpid_str, &bp_id) < 0) {
            cdp_send_error(session, id_val, -32602, "Invalid breakpointId");
        } else {
            (void)QJS_DebugRemoveBreakpoint(session->rt, bp_id);
            cdp_send_result(session, id_val, "{}", 2);
        }
    } else if (strcmp(method, "Debugger.getPossibleBreakpoints") == 0) {
        cdp_cmd_debugger_get_possible_breakpoints(session, id_val, params);
    } else if (strcmp(method, "Debugger.getScriptSource") == 0) {
        const char *sid_str = cdp_json_get_str(params, "scriptId", NULL);
        uint32_t script_id = 0;
        QJSDebugScriptInfo si;
        if (!sid_str || cdp_parse_u32_str(sid_str, &script_id) < 0 ||
            QJS_DebugGetScriptInfo(session->rt, script_id, &si) < 0) {
            cdp_send_error(session, id_val, -32000, "No script for id");
        } else {
            CdpStrBuf sb;
            cdp_sb_init(&sb);
            cdp_sb_puts(&sb, "{\"scriptSource\":");
            cdp_sb_json_str(&sb, si.source ? si.source : "", si.source_len);
            cdp_sb_putc(&sb, '}');
            cdp_send_result_sb(session, id_val, &sb);
            cdp_sb_free(&sb);
        }
    } else if (strcmp(method, "Debugger.evaluateOnCallFrame") == 0) {
        cdp_cmd_debugger_eval_on_frame(session, id_val, params);
    } else if (strcmp(method, "Debugger.setVariableValue") == 0) {
        cdp_cmd_debugger_set_variable_value(session, id_val, params);
    } else if (strcmp(method, "Debugger.setPauseOnExceptions") == 0) {
        const char *state = cdp_json_get_str(params, "state", NULL);
        if (!state) {
            cdp_send_error(session, id_val, -32602, "Missing state");
        } else if (strcmp(state, "none") == 0) {
            QJS_DebugSetPauseOnExceptions(session->rt, QJS_DEBUG_PAUSE_EXC_NONE);
            cdp_send_result(session, id_val, "{}", 2);
        } else if (strcmp(state, "uncaught") == 0) {
            QJS_DebugSetPauseOnExceptions(session->rt, QJS_DEBUG_PAUSE_EXC_UNCAUGHT);
            cdp_send_result(session, id_val, "{}", 2);
        } else if (strcmp(state, "all") == 0) {
            QJS_DebugSetPauseOnExceptions(session->rt, QJS_DEBUG_PAUSE_EXC_ALL);
            cdp_send_result(session, id_val, "{}", 2);
        } else {
            cdp_send_error(session, id_val, -32602, "Invalid pause-on-exceptions state");
        }
    } else if (strcmp(method, "Debugger.setSkipAllPauses") == 0) {
        int skip = cdp_json_get_bool(params, "skip", 0);
        session->user_skip_all_pauses = skip ? 1 : 0;
        cdp_sync_pause_gate(session);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.setBreakpointsActive") == 0) {
        int active = cdp_json_get_bool(params, "active", 1);
        QJS_DebugSetBreakpointsActive(session->rt, active);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.setAsyncCallStackDepth") == 0) {
        int d = cdp_json_get_int(params, "maxDepth", 0, NULL);
        cdp_set_async_stack_depth(session, d);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Debugger.setBlackboxPatterns") == 0 ||
               strcmp(method, "Debugger.setBlackboxedRanges") == 0) {
        cdp_send_result(session, id_val, "{}", 2);
    }
    /* --- Legacy Console domain --- */
    else if (strcmp(method, "Console.enable") == 0) {
        int was_enabled = session->console_enabled;
        session->console_enabled = 1;
        if (!was_enabled)
            cdp_console_ring_replay(session, 0, 1);
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Console.disable") == 0) {
        session->console_enabled = 0;
        cdp_send_result(session, id_val, "{}", 2);
    } else if (strcmp(method, "Console.clearMessages") == 0) {
        cdp_console_ring_clear_all(session);
        cdp_handle_release_group(session, "console");
        cdp_send_result(session, id_val, "{}", 2);
    }
    /* --- Profiler & HeapProfiler domains (M4) --- */
    else if (cdp_dispatch_profiler(session, method, id_val, params)) {
        /* handled */
    } else if (cdp_dispatch_heap_profiler(session, method, id_val, params)) {
        /* handled */
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "'%s' wasn't found", method);
        cdp_send_error(session, id_val, -32601, msg);
    }

    cdp_json_free(root);
    return 0;
}
