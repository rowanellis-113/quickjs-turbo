/* Private Layer 1 debugger prelude injected after core types in overlaid quickjs.c.
 * Placed before JS_FreeRuntime, JS_FreeContext, JS_CallInternal and CVM segments so
 * every execution gate sees the same inline runtime check with zero overhead when detached.
 */
#ifndef QJS_DEBUG_HOOKS_H
#define QJS_DEBUG_HOOKS_H

#include "quickjs-turbo-debug.h"

#ifndef QJS_TURBO_FRAME_STATE_PTR
#define QJS_TURBO_FRAME_STATE_PTR(rt_)                                                             \
    (((unsigned char *)(rt_)) + offsetof(JSRuntime, current_stack_frame) - 1)
#endif

typedef struct QJSDebugSession QJSDebugSession;
typedef struct QJSDebugEvalGuard QJSDebugEvalGuard;
typedef struct QJSDebugFrame QJSDebugFrame;
typedef struct QJSDebugHost QJSDebugHost;

/* Public prefix of QJSDebugHost for strict-aliasing-clean inline gating. */
typedef struct QJSDebugHostHead {
    QJSDebugSession *active_session;
    QJSDebugEvalGuard *eval_top;
    QJSDebugFrame *top_frame;
    uint32_t active_debug_frames;
    uint8_t saved_frame_state;
    uint8_t debug_eval_force_this;
    uint8_t debug_interp_enabled;
    uint8_t has_heap_ids;
    QJSDebugScriptRegistry *scripts;
} QJSDebugHostHead;

struct QJSDebugFrame {
    QJSDebugFrame *prev;
    JSStackFrame *sf;
    JSFunctionBytecode *b;
    JSValue *stack_buf;
    JSValue **sp_ptr;
    uint8_t **pc_ptr;
    JSValueConst this_obj;
    uint32_t depth;
    int last_line;
    int last_col;
    uint8_t is_readonly_args;
};

static inline bool qjs_debug_session_active(JSRuntime *rt)
{
    return rt != NULL && rt->debugger != NULL &&
           ((const QJSDebugHostHead *)rt->debugger)->active_session != NULL;
}

static inline QJSDebugScriptRegistry *qjs_debug_script_registry(JSRuntime *rt)
{
    return rt && rt->debugger ? ((const QJSDebugHostHead *)rt->debugger)->scripts : NULL;
}

static inline bool qjs_debug_in_eval(JSRuntime *rt)
{
    return rt != NULL && rt->debugger != NULL &&
           ((const QJSDebugHostHead *)rt->debugger)->eval_top != NULL;
}

static inline bool qjs_debug_use_debug_interp(JSRuntime *rt)
{
    if (likely(rt == NULL || rt->debugger == NULL))
        return false;
    const QJSDebugHostHead *h = (const QJSDebugHostHead *)rt->debugger;
    return (h->active_session != NULL && h->debug_interp_enabled != 0) || h->eval_top != NULL;
}

static inline bool qjs_debug_eval_force_this(JSRuntime *rt)
{
    return rt != NULL && rt->debugger != NULL &&
           ((const QJSDebugHostHead *)rt->debugger)->debug_eval_force_this != 0;
}

#define QJS_DEBUG_CALL_FLAG_RESUME (1 << 28)

typedef struct QJSDebugResumeState {
    JSStackFrame *sf;
    JSFunctionBytecode *b;
    JSValue *var_buf;
    JSValue *arg_buf;
    JSValue *stack_buf;
    JSValue *sp;
    uint8_t *pc;
    JSVarRef **var_refs;
    JSValueConst this_obj;
    JSValueConst func_obj;
    JSValueConst new_target;
    int argc;
    JSValueConst *argv;
    uint8_t is_readonly_args;
} QJSDebugResumeState;

/* Forward declaration of cloned debug interpreter loop (defined in quickjs-debug-interp.inc). */
static JSValue JS_CallInternalDebug(JSContext *caller_ctx, JSValueConst func_obj,
                                    JSValueConst this_obj, JSValueConst new_target, int argc,
                                    JSValueConst *argv, int flags);

/* Lifecycle, interrupt, exception, promise, parser & bytecode hooks (implemented in debug-core.inc). */
static void qjs_debug_on_runtime_free(JSRuntime *rt);
static uint32_t qjs_debug_lookup_script_id_noalloc(JSRuntime *rt, JSFunctionBytecode *b);
static void qjs_debug_clear_deferred_resume_throw(JSRuntime *rt);
static void qjs_debug_on_context_created(JSContext *ctx);
static void qjs_debug_on_context_final_free(JSContext *ctx);
static void qjs_debug_set_saved_frame_state(JSRuntime *rt, unsigned char state);
static int qjs_debug_on_interrupt(JSContext *ctx);
static __attribute__((unused)) int qjs_debug_on_fast_debugger_stmt(JSContext *ctx, JSStackFrame *sf,
                                                                   JSFunctionBytecode *b,
                                                                   uint32_t pc_off);
static void qjs_debug_on_throw(JSContext *ctx, JSValueConst exc);
static void qjs_debug_on_resume_throw(JSContext *ctx, JSValueConst exc);
static void qjs_debug_defer_resume_throw(JSContext *ctx);
static void qjs_debug_maybe_defer_ag_reject(JSContext *ctx, JSValueConst handler);
static void qjs_debug_suppress_next_throw(JSContext *ctx);
static void qjs_debug_save_pending_throw(JSContext *ctx, uint64_t *out_seq, uint8_t *out_rep);
static void qjs_debug_restore_pending_throw(JSContext *ctx, uint64_t seq, uint8_t rep);
static void qjs_debug_on_promise_rejection(JSContext *ctx, JSValueConst promise,
                                           JSValueConst reason, bool is_handled);
static void qjs_debug_intercept_set_promise_hook(JSRuntime *rt, JSPromiseHook *hook, void *opaque);
static bool qjs_debug_promise_reaction_enter(JSContext *ctx, JSValueConst resolve_func,
                                             JSValueConst handler);
static void qjs_debug_promise_reaction_leave(JSContext *ctx, bool entered);
static void qjs_debug_on_promise_free_slow(JSRuntime *rt, JSObject *prom_obj);
static void qjs_debug_on_async_func_free_slow(JSRuntime *rt, JSStackFrame *sf);
static void qjs_debug_on_heap_entity_free_slow(JSRuntime *rt, const void *ptr);
static void qjs_debug_on_array_buffer_free_slow(JSRuntime *rt, const JSObject *p,
                                                const JSArrayBuffer *abuf);
static no_inline __exception int __js_poll_interrupts(JSContext *ctx);

static inline void qjs_debug_on_heap_entity_free(JSRuntime *rt, const void *ptr)
{
    if (unlikely(rt != NULL && rt->debugger != NULL &&
                 ((const QJSDebugHostHead *)rt->debugger)->has_heap_ids != 0))
        qjs_debug_on_heap_entity_free_slow(rt, ptr);
}

static inline void qjs_debug_on_array_buffer_free(JSRuntime *rt, const JSObject *p,
                                                  const JSArrayBuffer *abuf)
{
    if (unlikely(rt != NULL && rt->debugger != NULL &&
                 ((const QJSDebugHostHead *)rt->debugger)->has_heap_ids != 0 && abuf != NULL &&
                 abuf->data != NULL))
        qjs_debug_on_array_buffer_free_slow(rt, p, abuf);
}

static inline __exception int qjs_debug_poll_interrupts_at(JSContext *ctx, JSStackFrame *sf,
                                                           const uint8_t *op_pc_after)
{
    if (unlikely(--ctx->interrupt_counter <= 0)) {
        uint8_t *saved_pc = sf->cur_pc;
        int rc;
        if (unlikely(qjs_debug_session_active(ctx->rt)))
            sf->cur_pc = (uint8_t *)(uintptr_t)op_pc_after;
        rc = __js_poll_interrupts(ctx);
        if (sf->cur_pc == op_pc_after)
            sf->cur_pc = saved_pc;
        return rc;
    }
    return 0;
}

static inline void qjs_debug_on_promise_free(JSRuntime *rt, JSValueConst val)
{
    if (unlikely(qjs_debug_session_active(rt)) && JS_VALUE_GET_TAG(val) == JS_TAG_OBJECT)
        qjs_debug_on_promise_free_slow(rt, JS_VALUE_GET_OBJ(val));
}

static inline void qjs_debug_on_async_func_free(JSRuntime *rt, JSStackFrame *sf)
{
    if (unlikely(qjs_debug_session_active(rt)))
        qjs_debug_on_async_func_free_slow(rt, sf);
}

static void qjs_debug_reset_parsed_directives(JSContext *ctx);
static void qjs_debug_on_line_comment(JSContext *ctx, const char *text, size_t len);
static uint32_t qjs_debug_begin_script_compile(JSContext *ctx, const char *input, size_t input_len,
                                               const char *filename, int line, int flags,
                                               uint32_t *saved_pending_id);
static void qjs_debug_end_script_compile(JSContext *ctx, uint32_t script_id,
                                         uint32_t saved_pending_id, bool success);
static void qjs_debug_clear_pending_compile(JSContext *ctx);
static void qjs_debug_record_pending_debugger_pc(JSContext *ctx, int pc);
static void qjs_debug_record_pending_scope_event(JSContext *ctx, int pc, int scope_first);
static void qjs_debug_adjust_pending_pcs(JSContext *ctx, int pos, int delta);
static void qjs_dbg_on_dead_scope_change(JSContext *ctx, int scope_first);
static bool qjs_dbg_consume_dead_scope(JSContext *ctx, int *out_scope_first);
static void qjs_debug_register_bytecode(JSContext *ctx, JSFunctionBytecode *b);
static void qjs_debug_unregister_bytecode(JSRuntime *rt, JSFunctionBytecode *b);

/* Debug interpreter loop hooks (called only from JS_CallInternalDebug). */
static void qjs_debug_push_frame(JSRuntime *rt, QJSDebugFrame *f, JSStackFrame *sf,
                                 JSFunctionBytecode *b, JSValue *stack_buf, JSValue **sp_ptr,
                                 uint8_t **pc_ptr, JSValueConst this_obj, uint8_t is_readonly_args);
static void qjs_debug_pop_frame(JSRuntime *rt, QJSDebugFrame *f, bool is_exception,
                                bool is_suspended);
static __attribute__((unused)) bool qjs_debug_has_frame(JSRuntime *rt, JSStackFrame *sf);
static __attribute__((unused)) bool qjs_debug_needs_bailout(JSRuntime *rt);
static int qjs_debug_before_op(JSContext *ctx, QJSDebugFrame *f, const uint8_t *op_pc);
static void qjs_debug_before_op_throw(JSContext *ctx, QJSDebugFrame *f, const uint8_t *op_pc,
                                      uint32_t slot_offset);
static void qjs_debug_on_catch_dispatch(JSContext *ctx, QJSDebugFrame *f, uint32_t catch_pc,
                                        uint32_t saved_exc_slot);
static void qjs_debug_on_unwind_slot(JSRuntime *rt, JSStackFrame *sf, uint32_t new_sp_offset);
static void qjs_debug_on_frame_return(JSContext *ctx, QJSDebugFrame *f, JSValueConst ret_val);

static inline int qjs_tjit_pools_allowed(JSRuntime *rt)
{
    if (unlikely(rt == NULL || !rt->fast_pool_ok))
        return 0;
    if (unlikely(rt->debugger != NULL &&
                 (((const QJSDebugHostHead *)rt->debugger)->active_session != NULL ||
                  ((const QJSDebugHostHead *)rt->debugger)->has_heap_ids != 0)))
        return 0;
    return 1;
}

#endif /* QJS_DEBUG_HOOKS_H */
