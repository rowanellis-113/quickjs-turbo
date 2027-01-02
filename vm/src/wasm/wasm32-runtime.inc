/* QuickJS-Turbo WASM32 Hot-Core Split-Loop interpreter runtime foundation.
 *
 * Architecture tuned specifically for WebAssembly JITs (V8 TurboFan, Wasmtime
 * Cranelift, SpiderMonkey Ion, JavaScriptCore OMG):
 *   1. Hot-Core Split-Loop: isolates the ~80 hottest opcodes into one compact,
 *      zero-shadow-stack `br_table` loop with only 6 scalar register locals
 *      (ctx, pc, sp, var_buf, b, wf) + pinned Wasm memory base. All ~170 cold
 *      opcodes, IC misses, slow arithmetic, C calls, and exceptions are
 *      outlined into a single `noinline` `qjs_wasm_cold_step()` function so
 *      cold CFG never pollutes host register allocation.
 *   2. In-Loop Arena Frame JS->JS Calls & Returns: ordinary JS function calls
 *      and returns swap frame pointers in registers and `continue` the SAME
 *      Wasm loop — zero Wasm call frames, zero shadow-stack pressure, and zero
 *      `return_call_indirect` prologue/table-check overhead.
 *   3. NaN-boxed 64-bit `i64` fast arithmetic, single-instruction RC skip
 *      (`v >= 0xfffffff700000000ULL`), branch/loop fusion (`lt+if_false8`,
 *      `inc_loc+goto8`), and inline 32-bit Property IC / Global Binding Cell /
 *      Dense Array / TypedArray fast paths.
 */

#if !defined(__wasm32__)
#error "WASM32_TURBO requires a 32-bit WebAssembly target (__wasm32__)"
#endif
#if !defined(JS_NAN_BOXING) || !JS_NAN_BOXING
#error "WASM32_TURBO requires JS_NAN_BOXING=1 (8-byte i64 JSValue)"
#endif

_Static_assert(sizeof(void *) == 4, "WASM32_TURBO requires 32-bit pointers");
_Static_assert(sizeof(JSValue) == 8, "WASM32_TURBO requires 64-bit NaN-boxed JSValue");
_Static_assert(JS_TAG_INT == 0 && JS_TAG_FIRST == -9 && JS_TAG_OBJECT == -1,
               "WASM32_TURBO JS_NAN_BOXING tag layout contract");
_Static_assert(offsetof(JSRuntime, current_stack_frame) - offsetof(JSRuntime, in_free) >= 2,
               "WASM32_TURBO requires 1-byte padding slot before JSRuntime.current_stack_frame");

#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#endif
#include "src/common/internal/interpreter-env.h"

#ifndef QJS_TURBO_FRAME_STATE_PTR
#define QJS_TURBO_FRAME_STATE_PTR(rt_)                                                             \
    (((unsigned char *)(rt_)) + offsetof(JSRuntime, current_stack_frame) - 1)
#endif

#define QJS_WASM_RC_MIN_VAL ((uint64_t)(uint32_t)JS_TAG_FIRST << 32)
#define QJS_WASM_ARENA_BYTES (256u * 1024u)

#if defined(__wasm_atomics__)
#define QJS_WASM_TLS _Thread_local
#else
#define QJS_WASM_TLS
#endif

static QJS_WASM_TLS uint8_t qjs_wasm_arena_buf[QJS_WASM_ARENA_BYTES] __attribute__((aligned(8)));
static QJS_WASM_TLS uint8_t *qjs_wasm_arena_ptr = NULL;

/* Return codes from noinline qjs_wasm_cold_step(). */
enum {
    QJS_WASM_STEP_CONTINUE = 0,
    QJS_WASM_STEP_RETURN = 1,
    QJS_WASM_STEP_RELOAD_FRAME = 2,
};

enum {
    QJS_WASM_CALL_NORMAL = 0u,
    QJS_WASM_CALL_TAIL = 1u,
    QJS_WASM_CALL_GETTER = 2u,
    QJS_WASM_CALL_SETTER = 3u,
};

typedef struct QJSWasmFrame {
    JSRuntime *rt;
    JSContext *ctx;
    JSContext *caller_ctx;
    JSFunctionBytecode *b;
    JSStackFrame *sf;
    JSValue *local_buf;
    JSValue *stack_buf;
    JSValue *var_buf;
    JSValue *arg_buf;
    JSVarRef **var_refs;
    JSValueConst *argv;
    uint8_t *cur_pc;
    JSValue *cur_sp;
    JSValue func_obj;
    JSValue this_obj;
    JSValue new_target;
    JSValue ret_val;
    int argc;
    int flags;
    int arg_allocated_size;
    /* In-Loop Arena Frame caller link (NULL on outer C-stack entry frame). */
    struct QJSWasmFrame *caller_wf;
    uint8_t *caller_pc;
    JSValue *caller_sp;
    uint8_t *arena_mark;
    uint32_t caller_free_count;
    uint8_t caller_is_tail;
} QJSWasmFrame;

static QJS_WASM_TLS QJSWasmFrame *qjs_wasm_next_wf = NULL;
#ifndef QJS_WASM_PORTABLE_WJIT
static QJS_WASM_TLS uint32_t qjs_wasm_poll_ticks = 0;
static QJS_WASM_TLS uint32_t qjs_wasm_cold_ticks = 0;
#endif

#ifdef QJS_WASM_PROFILE_COLD
#if defined(__wasm_atomics__)
#define QJS_WASM_PROF_INC(v_) __atomic_fetch_add(&(v_), 1u, __ATOMIC_RELAXED)
#define QJS_WASM_PROF_LOAD(v_) __atomic_load_n(&(v_), __ATOMIC_RELAXED)
#define QJS_WASM_PROF_ZERO(v_) __atomic_store_n(&(v_), 0u, __ATOMIC_RELAXED)
#define QJS_WASM_PROF_TRY_REGISTER()                                                               \
    (__atomic_load_n(&qjs_wasm_prof_registered, __ATOMIC_RELAXED) == 0 &&                          \
     __atomic_exchange_n(&qjs_wasm_prof_registered, 1, __ATOMIC_ACQ_REL) == 0)
#else
#define QJS_WASM_PROF_INC(v_) (++(v_))
#define QJS_WASM_PROF_LOAD(v_) (v_)
#define QJS_WASM_PROF_ZERO(v_) ((v_) = 0)
#define QJS_WASM_PROF_TRY_REGISTER()                                                               \
    (!qjs_wasm_prof_registered ? ((qjs_wasm_prof_registered = 1), 1) : 0)
#endif

static uint64_t qjs_wasm_prof_cold_ops[256];
static uint64_t qjs_wasm_prof_hot_total = 0;
static uint64_t qjs_wasm_prof_cold_total = 0;
static uint64_t qjs_wasm_prof_arena_calls = 0;
static uint64_t qjs_wasm_prof_c_calls = 0;
static uint64_t qjs_wasm_prof_call_misses = 0;
static uint64_t qjs_wasm_prof_ic_get_hits = 0;
static uint64_t qjs_wasm_prof_ic_get_misses = 0;
static int qjs_wasm_prof_registered = 0;

static void qjs_wasm_prof_dump(void)
{
    uint64_t hot_total = QJS_WASM_PROF_LOAD(qjs_wasm_prof_hot_total);
    uint64_t cold_total = QJS_WASM_PROF_LOAD(qjs_wasm_prof_cold_total);
    uint64_t arena_calls = QJS_WASM_PROF_LOAD(qjs_wasm_prof_arena_calls);
    uint64_t c_calls = QJS_WASM_PROF_LOAD(qjs_wasm_prof_c_calls);
    uint64_t call_misses = QJS_WASM_PROF_LOAD(qjs_wasm_prof_call_misses);
    fprintf(stderr,
            "\n=== QJS_WASM_PROFILE_COLD ===\n"
            "hot_ops=%llu cold_ops=%llu (%.2f%%) arena_calls=%llu c_calls=%llu call_misses=%llu\n",
            (unsigned long long)hot_total, (unsigned long long)cold_total,
            hot_total ? (100.0 * (double)cold_total / (double)hot_total) : 0.0,
            (unsigned long long)arena_calls, (unsigned long long)c_calls,
            (unsigned long long)call_misses);
    for (int r = 0; r < 25; r++) {
        int best = -1;
        uint64_t bv = 0;
        for (int i = 0; i < 256; i++) {
            uint64_t cur = QJS_WASM_PROF_LOAD(qjs_wasm_prof_cold_ops[i]);
            if (cur > bv) {
                bv = cur;
                best = i;
            }
        }
        if (best < 0 || bv == 0)
            break;
        fprintf(stderr, "  cold_op[%3d] count=%10llu (%.2f%% cold, %.3f%% all)\n", best,
                (unsigned long long)bv,
                cold_total ? (100.0 * (double)bv / (double)cold_total) : 0.0,
                hot_total ? (100.0 * (double)bv / (double)hot_total) : 0.0);
        QJS_WASM_PROF_ZERO(qjs_wasm_prof_cold_ops[best]);
    }
}
#endif

#ifndef QJS_WASM_PORTABLE_WJIT
static __attribute__((noinline)) int qjs_wasm_cold_step(QJSWasmFrame *wf, uint32_t opcode);
#endif
static __attribute__((noinline)) int qjs_wasm_cold_exception(QJSWasmFrame *wf);
static __attribute__((noinline)) int qjs_wasm_cold_done(QJSWasmFrame *wf, JSValue ret_val);
static __attribute__((noinline)) JSValue qjs_wasm_hot_loop(QJSWasmFrame *wf);
#if QJS_WASM_JIT_ACTIVE
static bool qjs_wjit_fast_gate(JSRuntime *rt);
static bool qjs_wjit_sync_entry_gate(JSRuntime *rt);
static __attribute__((noinline, cold)) int qjs_wjit_top_entry(QJSWasmFrame *wf, JSValue *out_ret);
static __attribute__((noinline, cold)) int qjs_wjit_dispatch_cold(QJSWasmFrame *wf,
                                                                  uint32_t entry_pc_off);
#endif

static inline JSValue qjs_wasm_run_loop(QJSWasmFrame *wf)
{
    if (unlikely(qjs_wasm_arena_ptr == NULL))
        qjs_wasm_arena_ptr = qjs_wasm_arena_buf;
#ifdef QJS_WASM_PROFILE_COLD
    if (unlikely(QJS_WASM_PROF_TRY_REGISTER()))
        atexit(qjs_wasm_prof_dump);
#endif
#if QJS_WASM_JIT_ACTIVE
    if (unlikely(qjs_wjit_sync_entry_gate(wf->rt) &&
                 wf->b->wjit_state != 1u /* QJS_WJIT_DECLINED */)) {
        JSValue top_ret = JS_UNDEFINED;
        if (qjs_wjit_top_entry(wf, &top_ret))
            return top_ret;
        wf = qjs_wasm_next_wf;
    }
#endif
    for (;;) {
        JSValue ret = qjs_wasm_hot_loop(wf);
        if (likely(ret != JS_UNINITIALIZED))
            return ret;
        wf = qjs_wasm_next_wf;
    }
}

static inline bool qjs_wasm_debug_inactive(JSRuntime *rt)
{
#ifdef QJS_DEBUGGER
    return !qjs_debug_use_debug_interp(rt);
#else
    (void)rt;
    return true;
#endif
}

static inline bool qjs_wasm_is_int(JSValue v)
{
    return (v >> 32) == 0;
}

static inline bool qjs_wasm_is_both_int(JSValue a, JSValue b)
{
    return ((a | b) >> 32) == 0;
}

static inline JSValue qjs_wasm_box_int(int32_t v)
{
    return (JSValue)(uint32_t)v;
}

static inline bool qjs_wasm_has_rc(JSValue v)
{
    return v >= QJS_WASM_RC_MIN_VAL;
}

static inline JSValue qjs_wasm_dup_fast(JSValue v)
{
    if (qjs_wasm_has_rc(v)) {
        void *p = JS_VALUE_GET_PTR(v);
        JS_REF_COUNT(p)++;
    }
    return v;
}

static __attribute__((noinline)) void qjs_wasm_free_slow(JSRuntime *rt, JSValue v)
{
    js_free_value_rt(rt, v);
}

static inline void qjs_wasm_free_ptr_fast(JSContext *ctx, JSValue v, void *p)
{
    if (unlikely(--JS_REF_COUNT(p) <= 0)) {
        qjs_wasm_free_slow(ctx->rt, v);
    }
}

static inline void qjs_wasm_free_fast(JSContext *ctx, JSValue v)
{
    if (qjs_wasm_has_rc(v)) {
        void *p = JS_VALUE_GET_PTR(v);
        if (unlikely(--JS_REF_COUNT(p) <= 0)) {
            qjs_wasm_free_slow(ctx->rt, v);
        }
    }
}

static inline void qjs_wasm_set_value_fast(JSContext *ctx, JSValue *pval, JSValue new_val)
{
    JSValue old_val = *pval;
    *pval = new_val;
    qjs_wasm_free_fast(ctx, old_val);
}

static inline bool qjs_wasm_is_float64(JSValue v)
{
    uint32_t tag = (uint32_t)(v >> 32);
    return JS_TAG_IS_FLOAT64((int32_t)tag);
}

static inline bool qjs_wasm_is_num(JSValue v)
{
    return qjs_wasm_is_int(v) || qjs_wasm_is_float64(v);
}

static inline double qjs_wasm_num_to_f64(JSValue v)
{
    return qjs_wasm_is_int(v) ? (double)(int32_t)v : JS_VALUE_GET_FLOAT64(v);
}

static inline bool qjs_wasm_to_fast_double(JSValue v, double *out)
{
    if (qjs_wasm_is_int(v)) {
        *out = (double)(int32_t)v;
        return true;
    }
    if (qjs_wasm_is_float64(v)) {
        *out = JS_VALUE_GET_FLOAT64(v);
        return true;
    }
    return false;
}

static inline bool qjs_wasm_is_fast_i32_num(JSValue v)
{
    if (likely(qjs_wasm_is_int(v)))
        return true;
    if (qjs_wasm_is_float64(v)) {
        double d = JS_VALUE_GET_FLOAT64(v);
        return d >= -2147483648.0 && d <= 2147483647.0;
    }
    return false;
}

static inline int32_t qjs_wasm_fast_num_to_i32(JSValue v)
{
    return likely(qjs_wasm_is_int(v)) ? (int32_t)v : (int32_t)JS_VALUE_GET_FLOAT64(v);
}

static inline int qjs_wasm_str_eq(JSContext *ctx, JSString *s1, JSString *s2)
{
    (void)ctx;
    if (s1 == s2)
        return 1;
    if (s1->len != s2->len)
        return 0;
    if (likely(s1->kind == JS_STRING_KIND_NORMAL && s2->kind == JS_STRING_KIND_NORMAL &&
               !s1->is_wide_char && !s2->is_wide_char))
        return memcmp(str8(s1), str8(s2), s1->len) == 0;
    return js_string_compare(s1, s2) == 0;
}

static inline int qjs_wasm_to_bool_free(JSContext *ctx, JSValue v)
{
    uint32_t tag = (uint32_t)(v >> 32);
    if (likely(tag <= (uint32_t)JS_TAG_UNDEFINED))
        return (int32_t)v != 0;
    if (tag == (uint32_t)JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(v);
        int res = !p->is_HTMLDDA;
        qjs_wasm_free_ptr_fast(ctx, v, p);
        return res;
    }
    return JS_ToBoolFree(ctx, v);
}

#ifndef QJS_WASM_PORTABLE_WJIT
/* Return: 0 = ok, 1 = exception, 2 = OSR re-enter hot loop (for V8 TurboFan tier-up). */
static __attribute__((noinline)) int qjs_wasm_poll_slow(JSContext *ctx)
{
    if (unlikely(js_poll_interrupts(ctx) != 0))
        return 1;
    uint32_t tick = ++qjs_wasm_poll_ticks;
    /* Re-enter once per 10,000 backedges during initial warm-up (covers V8
     * background Liftoff->TurboFan latency), then once per 160,000 backedges. */
    if (tick <= 32u || (tick & 15u) == 0u)
        return 2;
    return 0;
}
#endif

static inline int qjs_wasm_frame_active(JSRuntime *rt)
{
    unsigned char state = *QJS_TURBO_FRAME_STATE_PTR(rt);
    if (unlikely(state == 2))
        return 0;
    if (likely(state == 1))
        return 1;
    if (unlikely(qjs_internal_interp_frame_disabled())) {
        *QJS_TURBO_FRAME_STATE_PTR(rt) = 2;
        return 0;
    }
    *QJS_TURBO_FRAME_STATE_PTR(rt) = 1;
    return 1;
}

static __attribute__((noinline)) JSValue qjs_wasm_get_field_miss(JSContext *ctx,
                                                                 JSFunctionBytecode *b,
                                                                 JSStackFrame *sf,
                                                                 const uint8_t *op_pc,
                                                                 JSValueConst obj, JSAtom atom)
{
    JSRuntime *rt = ctx->rt;
#ifdef QJS_PROPERTY_IC
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
        JSObject *r = JS_VALUE_GET_OBJ(obj);
        JSPropertyIC *ic = b->property_ic;
        if (likely(!r->is_exotic && r->shape->is_hashed && rt->property_ic_mode == 1 &&
                   ic != (struct JSPropertyIC *)(uintptr_t)1)) {
            uint32_t pos = (uint32_t)(op_pc - b->byte_code_buf) >> 2;
            JSPropertyICSite *s =
                (js_property_ic_is_ptr(ic) && pos < ic->map_count) ? ic->map[pos] : NULL;
            if (s != NULL && s->megamorphic && !__JS_AtomIsTaggedInt(atom)) {
                JSPropertyICMegaEntry *me = js_ic_mega_lookup(rt, r->shape, atom);
                if (me != NULL) {
                    uint32_t mk = me->slot_kind & 0xffu;
                    uint32_t ms = me->slot_kind >> 8;
                    if (mk == JS_IC_OWN)
                        return qjs_wasm_dup_fast(r->prop[ms].u.value);
                    if (mk == JS_IC_PROTO || mk == JS_IC_UNSET) {
                        return (mk == JS_IC_UNSET)
                                   ? JS_UNDEFINED
                                   : qjs_wasm_dup_fast(me->holder->prop[ms].u.value);
                    }
                }
            }
            sf->cur_pc = (uint8_t *)(op_pc + 5);
            return js_property_ic_get(ctx, b, op_pc, obj, atom);
        }
    }
#endif
    sf->cur_pc = (uint8_t *)(op_pc + 5);
    return JS_GetProperty(ctx, obj, atom);
}

static __attribute__((noinline)) int qjs_wasm_put_field_miss(JSContext *ctx, JSFunctionBytecode *b,
                                                             JSStackFrame *sf, const uint8_t *op_pc,
                                                             JSValueConst obj, JSAtom atom,
                                                             JSValue val)
{
    JSRuntime *rt = ctx->rt;
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
        JSObject *r = JS_VALUE_GET_OBJ(obj);
#ifdef QJS_PROPERTY_IC
        JSPropertyIC *ic = b->property_ic;
        if (likely(!r->is_exotic && r->shape->is_hashed && rt->property_ic_mode == 1 &&
                   ic != (struct JSPropertyIC *)(uintptr_t)1)) {
            uint32_t pos = (uint32_t)(op_pc - b->byte_code_buf) >> 2;
            JSPropertyICSite *s =
                (js_property_ic_is_ptr(ic) && pos < ic->map_count) ? ic->map[pos] : NULL;
            if (s != NULL && s->megamorphic && !__JS_AtomIsTaggedInt(atom)) {
                JSPropertyICMegaEntry *me = js_ic_mega_lookup(rt, r->shape, atom);
                if (me != NULL && (me->slot_kind & 0xffu) == JS_IC_REPLACE) {
                    qjs_wasm_set_value_fast(ctx, &r->prop[me->slot_kind >> 8].u.value, val);
                    return 1;
                }
            }
            sf->cur_pc = (uint8_t *)(op_pc + 5);
            return js_property_ic_put(ctx, b, op_pc, obj, atom, val);
        }
#endif
        if (r->class_id == JS_CLASS_ARRAY && atom == JS_ATOM_length && qjs_wasm_is_int(val)) {
            int32_t nlen = (int32_t)val;
            if (likely(nlen >= 0 && (get_shape_prop(r->shape)[0].flags & JS_PROP_WRITABLE))) {
                if (r->fast_array) {
                    uint32_t cur = r->u.array.count;
                    r->prop[0].u.value = val;
                    if ((uint32_t)nlen < cur) {
                        r->u.array.count = (uint32_t)nlen;
                        for (uint32_t k = (uint32_t)nlen; k < cur; k++) {
                            JSValue old_val = r->u.array.u.values[k];
                            r->u.array.u.values[k] = JS_UNDEFINED;
                            qjs_wasm_free_fast(ctx, old_val);
                        }
                    }
                    return 1;
                }
                if (r->shape->prop_count - r->shape->deleted_prop_count == 1) {
                    r->prop[0].u.value = val;
                    return 1;
                }
            }
        }
    }
    sf->cur_pc = (uint8_t *)(op_pc + 5);
    return JS_SetPropertyInternal2(ctx, obj, atom, val, obj, JS_PROP_THROW_STRICT);
}

static __attribute__((noinline)) int
qjs_wasm_define_field_miss(JSContext *ctx, JSFunctionBytecode *b, JSStackFrame *sf,
                           const uint8_t *op_pc, JSValueConst obj, JSAtom atom, JSValue val)
{
    sf->cur_pc = (uint8_t *)(op_pc + 5);
#ifdef QJS_PROPERTY_IC
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
        JSObject *r = JS_VALUE_GET_OBJ(obj);
        if (likely(!r->is_exotic && r->shape->is_hashed && ctx->rt->property_ic_mode == 1 &&
                   b->property_ic != (struct JSPropertyIC *)(uintptr_t)1)) {
            return js_property_ic_define(ctx, b, op_pc, obj, atom, val);
        }
    }
#endif
    return JS_DefinePropertyValue(ctx, obj, atom, val, JS_PROP_C_W_E | JS_PROP_THROW);
}

static __attribute__((noinline)) int qjs_wasm_cold_done(QJSWasmFrame *wf, JSValue ret_val)
{
    for (;;) {
        JSStackFrame *sf = wf->sf;
        JSRuntime *rt = wf->rt;
        JSContext *ctx = wf->ctx;
        JSValue *sp = wf->cur_sp;
        if (unlikely(sf->var_ref_count != 0)) {
            close_var_refs(rt, sf);
        }
        for (JSValue *pval = wf->local_buf; pval < sp; pval++) {
            qjs_wasm_free_fast(ctx, *pval);
        }
        uint8_t call_mode = wf->caller_is_tail;
        if (unlikely(call_mode >= QJS_WASM_CALL_GETTER)) {
            qjs_wasm_free_fast(ctx, wf->func_obj);
        }
        rt->current_stack_frame = sf->prev_frame;
        if (wf->caller_wf == NULL) {
            wf->ret_val = ret_val;
            qjs_wasm_next_wf = wf;
            return QJS_WASM_STEP_RETURN;
        }
        QJSWasmFrame *caller = wf->caller_wf;
        uint8_t *caller_pc = wf->caller_pc;
        JSValue *caller_sp = wf->caller_sp;
        uint32_t free_count = wf->caller_free_count;
        qjs_wasm_arena_ptr = wf->arena_mark;

        wf = caller;
        wf->cur_pc = caller_pc;
        wf->cur_sp = caller_sp;
        if (unlikely(call_mode == QJS_WASM_CALL_TAIL)) {
            continue;
        }
        for (uint32_t k = 0; k < free_count; k++) {
            qjs_wasm_free_fast(wf->ctx, caller_sp[-1 - (int32_t)k]);
        }
        caller_sp -= free_count;
        if (unlikely(call_mode == QJS_WASM_CALL_SETTER)) {
            qjs_wasm_free_fast(wf->ctx, ret_val);
        } else {
            *caller_sp++ = ret_val;
        }
        wf->cur_sp = caller_sp;
        qjs_wasm_next_wf = wf;
        return QJS_WASM_STEP_RELOAD_FRAME;
    }
}

static __attribute__((noinline)) int qjs_wasm_cold_exception(QJSWasmFrame *wf)
{
    for (;;) {
        JSRuntime *rt = wf->rt;
        JSContext *ctx = wf->ctx;
        JSFunctionBytecode *b = wf->b;
        JSStackFrame *sf = wf->sf;
        JSValue *stack_buf = wf->stack_buf;
        uint8_t *pc = wf->cur_pc;
        JSValue *sp = wf->cur_sp;

        if (needs_backtrace(rt->current_exception) || JS_IsUndefined(ctx->error_back_trace)) {
            sf->cur_pc = pc;
            build_backtrace(ctx, rt->current_exception, JS_UNDEFINED, NULL, 0, 0, 0);
        }
        if (!JS_IsUncatchableError(rt->current_exception)) {
            while (sp > stack_buf) {
                JSValue val = *--sp;
                qjs_wasm_free_fast(ctx, val);
                if (JS_VALUE_GET_TAG(val) == JS_TAG_CATCH_OFFSET) {
                    int pos = JS_VALUE_GET_INT(val);
                    if (pos == 0) {
                        qjs_wasm_free_fast(ctx, sp[-1]);
                        sp--;
                        JS_IteratorClose(ctx, sp[-1], true);
                        if (unlikely(JS_IsUncatchableError(rt->current_exception)))
                            break;
                    } else {
                        *sp++ = rt->current_exception;
                        rt->current_exception = JS_UNINITIALIZED;
                        JS_FreeValueRT(rt, ctx->error_back_trace);
                        ctx->error_back_trace = JS_UNDEFINED;
                        wf->cur_pc = b->byte_code_buf + pos;
                        wf->cur_sp = sp;
                        qjs_wasm_next_wf = wf;
                        return QJS_WASM_STEP_RELOAD_FRAME;
                    }
                }
            }
        }
        if (b->func_kind != JS_FUNC_NORMAL) {
            sf->cur_pc = pc;
            sf->cur_sp = sp;
            rt->current_stack_frame = sf->prev_frame;
            wf->ret_val = JS_EXCEPTION;
            qjs_wasm_next_wf = wf;
            return QJS_WASM_STEP_RETURN;
        }
        if (unlikely(sf->var_ref_count != 0)) {
            close_var_refs(rt, sf);
        }
        for (JSValue *pval = wf->local_buf; pval < sp; pval++) {
            qjs_wasm_free_fast(ctx, *pval);
        }
        if (unlikely(wf->caller_is_tail >= QJS_WASM_CALL_GETTER)) {
            qjs_wasm_free_fast(ctx, wf->func_obj);
        }
        rt->current_stack_frame = sf->prev_frame;
        if (wf->caller_wf == NULL) {
            wf->ret_val = JS_EXCEPTION;
            qjs_wasm_next_wf = wf;
            return QJS_WASM_STEP_RETURN;
        }
        QJSWasmFrame *caller = wf->caller_wf;
        uint8_t *caller_pc = wf->caller_pc;
        JSValue *caller_sp = wf->caller_sp;
        qjs_wasm_arena_ptr = wf->arena_mark;

        wf = caller;
        wf->cur_pc = caller_pc;
        wf->cur_sp = caller_sp;
    }
}
