/* Source-level Windows x86-64 native ASM VM supplements.
 * Provides shared entry dispatch, CRT-portable getenv bridge for ASM islands,
 * the decoupled native Property IC / own-bytecode tail controller,
 * JS_FrameSlowDirectData, and 3-tier constructor specialization/continuation. */
#include <stdatomic.h>
#include "src/common/internal/turbo-config.h"

#if defined(_MSC_VER)
#define WIN64_THREAD_LOCAL __declspec(thread)
#else
#define WIN64_THREAD_LOCAL _Thread_local
#endif

unsigned char JS_FrameSlowDirectData = 0;

SHARED_CODE JSValue JS_FrameCallEntryDispatch(JSContext *ctx, JSValueConst func,
                                              JSValueConst this_value, JSValueConst new_target,
                                              int argc, JSValueConst *argv, int flags)
{
    return JS_FrameCallEntryShared(ctx, func, this_value, new_target, argc, argv, flags);
}

/* CRT-portable getenv bridge (works identically under /MD, /MT, MSVC, clang-cl). */
const char *JS_FrameGetenv(const char *name)
{
    return getenv(name);
}

#if defined(_MSC_VER)
#define WIN64_HOST_FAST_CODE __declspec(code_seg(".qjsvm$zzzf")) no_inline
#define WIN64_HOST_COLD_CODE __declspec(code_seg(".qjsvm$zzzg")) no_inline
#else
#define WIN64_HOST_FAST_CODE __attribute__((section(".qjsvm$zzzf"), aligned(64), noipa))
#define WIN64_HOST_COLD_CODE __attribute__((section(".qjsvm$zzzg"), noipa))
#endif

static _Atomic unsigned char win64_call_forward_policy;

static SHARED_INLINE unsigned win64_call_forward_mode(void)
{
    unsigned char mode = atomic_load_explicit(&win64_call_forward_policy, memory_order_relaxed);
    if (unlikely(!mode)) {
        unsigned char desired = 1;
        if (getenv("QJS_DISABLE_FRAME_CALL_FORWARD"))
            desired = 2;
        else if (getenv("QJS_DISABLE_FRAME_APPLY_DIRECT"))
            desired = 3; /* call enabled, apply direct disabled */
        atomic_compare_exchange_strong_explicit(&win64_call_forward_policy, &mode, desired,
                                                memory_order_relaxed, memory_order_relaxed);
        if (!mode)
            mode = desired;
    }
    return mode;
}

static SHARED_INLINE bool win64_host_stack_ok(JSFrameRegisterState *state, JSRuntime *rt,
                                              size_t need)
{
    if (likely(!rt->stack_limit))
        return true;
    size_t extra = state->used_bytes > state->committed_bytes
                       ? (state->used_bytes - state->committed_bytes)
                       : 0;
    return !js_check_stack_overflow(rt, extra + need);
}

static WIN64_HOST_COLD_CODE int win64_host_direct_extra_f8(JSFrameRegisterState *state,
                                                           JSValue *argv, int argc, bool method);

static WIN64_HOST_COLD_CODE int win64_host_direct_extra(JSFrameRegisterState *state, JSValue *argv,
                                                        int argc, bool method)
{
    JSObject *fn = JS_VALUE_GET_OBJ(argv[-1]);
    uint8_t cproto = fn->u.cfunc.cproto;
    void *fp = (void *)fn->u.cfunc.c_function.generic;

    if (cproto == JS_CFUNC_generic) {
        if (method) {
            if (fp == (void *)js_string_substring && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
                int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
                int t1 = argc >= 2 ? JS_VALUE_GET_TAG(argv[1]) : JS_TAG_UNDEFINED;
                if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                           (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED))) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                        JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                        int len = (int)p->len;
                        int a = 0;
                        int b = len;
                        if (t0 == JS_TAG_INT) {
                            int n = JS_VALUE_GET_INT(argv[0]);
                            a = n < 0 ? 0 : (n > len ? len : n);
                        }
                        if (t1 == JS_TAG_INT) {
                            int n = JS_VALUE_GET_INT(argv[1]);
                            b = n < 0 ? 0 : (n > len ? len : n);
                        }
                        int start = a < b ? a : b;
                        int end = a < b ? b : a;
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = js_sub_string(ctx, p, start, end);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            } else if (fp == (void *)js_string_substr &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
                int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
                int t1 = argc >= 2 ? JS_VALUE_GET_TAG(argv[1]) : JS_TAG_UNDEFINED;
                if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                           (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED))) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                        JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                        int len = (int)p->len;
                        int a = 0;
                        if (t0 == JS_TAG_INT) {
                            int n0 = JS_VALUE_GET_INT(argv[0]);
                            a = n0 < 0 ? max_int(n0 + len, 0) : min_int(n0, len);
                        }
                        int n = len - a;
                        if (t1 == JS_TAG_INT) {
                            int m = JS_VALUE_GET_INT(argv[1]);
                            n = m < 0 ? 0 : (m > len - a ? len - a : m);
                        }
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = js_sub_string(ctx, p, a, a + n);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            } else if (fp == (void *)js_regexp_exec && argc >= 1 &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {
                JSObject *ro = JS_VALUE_GET_OBJ(argv[-2]);
                if (likely(ro->class_id == JS_CLASS_REGEXP && !ro->is_exotic &&
                           ro->shape->prop_count >= 1)) {
                    JSShapeProperty *prs = get_shape_prop(ro->shape);
                    if (likely(prs[0].atom == JS_ATOM_lastIndex &&
                               (prs[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                                   JS_PROP_WRITABLE &&
                               JS_VALUE_GET_TAG(ro->prop[0].u.value) == JS_TAG_INT)) {
                        JSContext *ctx = state->frame->bytecode->realm;
                        JSRuntime *rt = state->rt;
                        if (likely(!rt->interrupt_handler && ctx->interrupt_counter > 2 &&
                                   !rt->dump_flags && fn->u.cfunc.realm == ctx &&
                                   win64_host_stack_ok(state, rt, 4096))) {
                            JSFrame *frame = state->frame;
                            frame->sf.cur_sp = state->sp;
                            js_frame_begin_c(state);
                            JSValue res = js_regexp_exec(ctx, argv[-2], 1, (JSValueConst *)argv);
                            if (!FRAME_CHECKPOINT(frame))
                                frame->sf.cur_sp = NULL;
                            js_frame_finish_c(state);
                            ctx->interrupt_counter--;
                            state->result = res;
                            state->exception_pending = JS_IsException(res);
                            return state->exception_pending;
                        }
                    }
                }
            } else if (fp == (void *)js_string_split && argc >= 1 &&
                       (argc == 1 || JS_IsUndefined(argv[1])) &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {
                JSString *sp = JS_VALUE_GET_STRING(argv[-2]);
                JSString *sep = JS_VALUE_GET_STRING(argv[0]);
                if (likely(!sp->is_wide_char && !sep->is_wide_char && sep->len == 1)) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 1024))) {
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue arr = JS_NewArray(ctx);
                        if (likely(!JS_IsException(arr))) {
                            if (unlikely(qjs_string_split_single_byte_fast(ctx, sp, str8(sep)[0],
                                                                           UINT32_MAX, arr) < 0)) {
                                JS_FreeValue(ctx, arr);
                                arr = JS_EXCEPTION;
                            }
                        }
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = arr;
                        state->exception_pending = JS_IsException(arr);
                        return state->exception_pending;
                    }
                }
            }
        }
        if (fp == (void *)js_string_fromCharCode && argc == 1 &&
            JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags && fn->u.cfunc.realm == ctx &&
                       win64_host_stack_ok(state, rt, 256))) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res =
                    JS_FrameSmallCharNew(ctx, (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[0]));
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                ctx->interrupt_counter--;
                state->result = res;
                state->exception_pending = JS_IsException(res);
                return state->exception_pending;
            }
        } else if (fp == (void *)js_string_fromCharCode && argc >= 2 && argc <= 16) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags && fn->u.cfunc.realm == ctx &&
                       win64_host_stack_ok(state, rt, 256))) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = qjs_string_from_char_code_fast(ctx, argc, (JSValueConst *)argv);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(!JS_IsUninitialized(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            }
        } else if (fp == (void *)js_object_create && argc == 1 && JS_IsNull(argv[0])) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags && fn->u.cfunc.realm == ctx &&
                       win64_host_stack_ok(state, rt, 256))) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res;
                if (likely(rt->fast_pool_ok && !rt->malloc_state.malloc_limit)) {
                    JSShape *sh = find_hashed_shape_proto(rt, NULL);
                    sh = sh ? js_dup_shape(sh) : js_new_shape(ctx, NULL);
                    if (unlikely(!sh)) {
                        res = JS_EXCEPTION;
                    } else {
                        JSProperty dummy_prop;
                        dummy_prop.u.value = JS_UNDEFINED;
                        res = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, &dummy_prop);
                    }
                } else {
                    res = JS_NewObjectProto(ctx, JS_NULL);
                }
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                ctx->interrupt_counter--;
                state->result = res;
                state->exception_pending = JS_IsException(res);
                return state->exception_pending;
            }
        } else if (fp == (void *)js_parseInt && argc >= 1) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                       win64_host_stack_ok(state, rt, 256))) {
                JSValue res = qjs_parse_int_fast(ctx, argc, (JSValueConst *)argv);
                if (likely(!JS_IsUndefined(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = false;
                    return 0;
                }
            }
        } else if (fp == (void *)js_number_isFinite) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                       win64_host_stack_ok(state, rt, 256))) {
                bool fin = false;
                if (argc >= 1) {
                    int tag = JS_VALUE_GET_TAG(argv[0]);
                    if (tag == JS_TAG_INT)
                        fin = true;
                    else if (tag == JS_TAG_FLOAT64)
                        fin = isfinite(JS_VALUE_GET_FLOAT64(argv[0])) != 0;
                }
                ctx->interrupt_counter--;
                state->result = js_bool(fin);
                state->exception_pending = false;
                return 0;
            }
        } else if (fp == (void *)js_array_isArray) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                       win64_host_stack_ok(state, rt, 256))) {
                if (argc == 0 || JS_VALUE_GET_TAG(argv[0]) != JS_TAG_OBJECT) {
                    ctx->interrupt_counter--;
                    state->result = JS_FALSE;
                    state->exception_pending = false;
                    return 0;
                }
                JSObject *ao = JS_VALUE_GET_OBJ(argv[0]);
                if (likely(ao->class_id != JS_CLASS_PROXY)) {
                    ctx->interrupt_counter--;
                    state->result = js_bool(ao->class_id == JS_CLASS_ARRAY);
                    state->exception_pending = false;
                    return 0;
                }
            }
        } else if (fp == (void *)js_object_assign && argc == 2 &&
                   JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(argv[1]) == JS_TAG_OBJECT) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags && fn->u.cfunc.realm == ctx &&
                       win64_host_stack_ok(state, rt, 512))) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                int rc = qjs_copy_data_properties_fast(ctx, argv[0], argv[1], true);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(rc != 0)) {
                    ctx->interrupt_counter--;
                    state->result = rc < 0 ? JS_EXCEPTION : js_dup(argv[0]);
                    state->exception_pending = rc < 0;
                    return rc < 0;
                }
            }
        } else if (fp == (void *)JS_FrameJSONStringify && argc >= 1 &&
                   (argc < 2 || JS_IsUndefined(argv[1])) && (argc < 3 || JS_IsUndefined(argv[2]))) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags && fn->u.cfunc.realm == ctx &&
                       win64_host_stack_ok(state, rt, 2048))) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = JS_UNDEFINED;
                int rc = qjs_json_stringify_fast(ctx, argv[0], &res);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(rc != 0)) {
                    ctx->interrupt_counter--;
                    state->result = rc < 0 ? JS_EXCEPTION : res;
                    state->exception_pending = rc < 0;
                    return rc < 0;
                }
                qjs_json_decline_set(ctx, argv[0]);
                int host_r = JS_FrameInterpHostDirectShared(state, argv, argc, method);
                qjs_json_decline_clear();
                return host_r;
            }
        } else if (fp == (void *)js_reflect_apply && argc >= 3 && JS_IsObject(argv[0]) &&
                   JS_IsObject(argv[2])) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 2 && !rt->dump_flags && fn->u.cfunc.realm == ctx &&
                       js_frame_shared_enabled(rt) && !(FRAME_SHARED_BITS(rt) & 8) &&
                       FRAME_STATE(rt) == 1 && FRAME_REGISTER_STATE(rt) == 1 &&
                       win64_call_forward_mode() == 1 && win64_host_stack_ok(state, rt, 4096))) {
                JSObject *arr = JS_VALUE_GET_OBJ(argv[2]);
                int fwd_argc = -1;
                JSValueConst *fwd_argv = NULL;
                if (likely(
                        (arr->class_id == JS_CLASS_ARRAY || arr->class_id == JS_CLASS_ARGUMENTS) &&
                        arr->fast_array && arr->u.array.count <= 32765 &&
                        arr->shape->prop_count <= 32)) {
                    JSShapeProperty *props = get_shape_prop(arr->shape);
                    for (int pi = 0; pi < arr->shape->prop_count; pi++) {
                        if (props[pi].atom == JS_ATOM_length) {
                            JSValue lv = arr->prop[pi].u.value;
                            if ((props[pi].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                JS_VALUE_GET_TAG(lv) == JS_TAG_INT && JS_VALUE_GET_INT(lv) >= 0 &&
                                (uint32_t)JS_VALUE_GET_INT(lv) == arr->u.array.count) {
                                fwd_argc = (int)arr->u.array.count;
                                fwd_argv = (JSValueConst *)arr->u.array.u.values;
                            }
                            break;
                        }
                    }
                }
                if (likely(fwd_argc >= 0)) {
                    JSObject *target_obj = JS_VALUE_GET_OBJ(argv[0]);
                    if (target_obj->class_id == JS_CLASS_BYTECODE_FUNCTION) {
                        JSFunctionBytecode *tb = target_obj->u.func.function_bytecode;
                        if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
                                   !tb->is_derived_class_constructor)) {
                            if (unlikely(!FRAME_KIND(tb)) && !js_frame_win64_admit(tb))
                                FRAME_KIND(tb) = 2;
                            if (likely(FRAME_SUPPORTED(tb))) {
                                JSFrame *frame = state->frame;
                                JSStackFrame host_frame;
                                JSFrameSharedAnchor **slot, anchor;
                                unsigned char active;
                                frame->saved_sp = state->sp;
                                frame->sf.cur_sp = state->sp;
                                js_frame_begin_c(state);
                                host_frame.prev_frame = rt->current_stack_frame;
                                host_frame.cur_func = argv[-1];
                                host_frame.arg_buf = argv;
                                host_frame.arg_count = argc;
                                host_frame.is_strict_mode = false;
                                FRAME_CLEAR_STACK_AUX(&host_frame);
                                rt->current_stack_frame = &host_frame;
                                slot = js_frame_shared_slot();
                                anchor.prev = *slot;
                                anchor.state = state;
                                anchor.kind = 0;
                                active = FRAME_SHARED_ACTIVE(rt);
                                FRAME_SHARED_BITS(rt) |= 4;
                                *slot = &anchor;
                                ctx->interrupt_counter--;
                                JSValue res =
                                    js_frame_run_shared(ctx, argv[0], argv[1], fwd_argc, fwd_argv,
                                                        JS_CALL_FLAG_COPY_ARGV, tb, &anchor);
                                *slot = anchor.prev;
                                FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
                                rt->current_stack_frame = host_frame.prev_frame;
                                if (!FRAME_CHECKPOINT(frame))
                                    frame->sf.cur_sp = NULL;
                                js_frame_finish_c(state);
                                state->result = res;
                                state->exception_pending = JS_IsException(res);
                                return state->exception_pending;
                            }
                        }
                    } else if (target_obj->class_id == JS_CLASS_C_FUNCTION &&
                               target_obj->u.cfunc.cproto <= JS_CFUNC_generic_magic &&
                               target_obj->u.cfunc.realm == ctx && fwd_argc <= 8 &&
                               target_obj->u.cfunc.length <= 8) {
                        JSValue padded[8];
                        int pad_n = fwd_argc > target_obj->u.cfunc.length
                                        ? fwd_argc
                                        : target_obj->u.cfunc.length;
                        uint32_t rc_mask = 0;
                        for (int i = 0; i < fwd_argc; i++) {
                            padded[i] = fwd_argv[i];
                            if (JS_VALUE_HAS_REF_COUNT(padded[i])) {
                                js_dup(padded[i]);
                                rc_mask |= (1u << (uint32_t)i);
                            }
                        }
                        for (int i = fwd_argc; i < pad_n; i++)
                            padded[i] = JS_UNDEFINED;
                        JSFrame *frame = state->frame;
                        JSStackFrame host_frame;
                        frame->saved_sp = state->sp;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        host_frame.prev_frame = rt->current_stack_frame;
                        host_frame.cur_func = argv[0];
                        host_frame.arg_buf = padded;
                        host_frame.arg_count = fwd_argc;
                        host_frame.is_strict_mode = false;
                        FRAME_CLEAR_STACK_AUX(&host_frame);
                        rt->current_stack_frame = &host_frame;
                        ctx->interrupt_counter--;
                        JSValue res;
                        if (target_obj->u.cfunc.cproto == JS_CFUNC_generic) {
                            res = target_obj->u.cfunc.c_function.generic(ctx, argv[1], fwd_argc,
                                                                         (JSValueConst *)padded);
                        } else {
                            res = target_obj->u.cfunc.c_function.generic_magic(
                                ctx, argv[1], fwd_argc, (JSValueConst *)padded,
                                target_obj->u.cfunc.magic);
                        }
                        rt->current_stack_frame = host_frame.prev_frame;
                        if (unlikely(rc_mask)) {
                            for (int i = 0; i < fwd_argc; i++) {
                                if (rc_mask & (1u << (uint32_t)i))
                                    JS_FreeValue(ctx, padded[i]);
                            }
                        }
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            }
        }
    } else if (method && fp == (void *)js_string_indexOf && fn->u.cfunc.magic == 0 && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING &&
               (argc < 2 || JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT || JS_IsUndefined(argv[1]))) {
        JSString *p = JS_VALUE_GET_STRING(argv[-2]);
        JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
        if (likely(!p->is_wide_char && !p1->is_wide_char)) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                       win64_host_stack_ok(state, rt, 256))) {
                int len = (int)p->len;
                int v_len = (int)p1->len;
                int pos = 0;
                if (argc >= 2 && JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT) {
                    int n = JS_VALUE_GET_INT(argv[1]);
                    pos = n < 0 ? 0 : (n > len ? len : n);
                }
                int ret = -1;
                if (v_len == 0) {
                    ret = pos;
                } else if (pos <= len - v_len) {
                    const uint8_t *s = str8(p);
                    const uint8_t *s1 = str8(p1);
                    uint8_t c0 = s1[0];
                    const uint8_t *cur = s + pos;
                    const uint8_t *end = s + (len - v_len) + 1;
                    while (cur < end) {
                        const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                        if (!hit)
                            break;
                        if (v_len == 1 || memcmp(hit + 1, s1 + 1, (size_t)(v_len - 1)) == 0) {
                            ret = (int)(hit - s);
                            break;
                        }
                        cur = hit + 1;
                    }
                }
                ctx->interrupt_counter--;
                state->result = js_int32(ret);
                state->exception_pending = false;
                return 0;
            }
        }
    } else if (cproto == JS_CFUNC_generic_magic) {
        JSContext *ctx = state->frame->bytecode->realm;
        JSRuntime *rt = state->rt;
        if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                   win64_host_stack_ok(state, rt, 256))) {
            if (method) {
                if (fp == (void *)js_string_toLowerCase &&
                    (fn->u.cfunc.magic == 0 || fn->u.cfunc.magic == 1) &&
                    JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
                    JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                    if (likely(!p->is_wide_char)) {
                        uint32_t first_change =
                            qjs_string_ascii_case_scan8(str8(p), p->len, fn->u.cfunc.magic);
                        if (first_change == p->len) {
                            ctx->interrupt_counter--;
                            state->result = js_dup(argv[-2]);
                            state->exception_pending = false;
                            return 0;
                        }
                        if (likely(first_change != UINT32_MAX && fn->u.cfunc.realm == ctx)) {
                            JSFrame *frame = state->frame;
                            frame->sf.cur_sp = state->sp;
                            js_frame_begin_c(state);
                            JSValue res = qjs_string_ascii_case_alloc8(ctx, p, fn->u.cfunc.magic,
                                                                       first_change);
                            if (!FRAME_CHECKPOINT(frame))
                                frame->sf.cur_sp = NULL;
                            js_frame_finish_c(state);
                            if (likely(!JS_IsUndefined(res))) {
                                ctx->interrupt_counter--;
                                state->result = res;
                                state->exception_pending = JS_IsException(res);
                                return state->exception_pending;
                            }
                        }
                    }
                } else if (fp == (void *)js_string_includes && (unsigned)fn->u.cfunc.magic <= 2u &&
                           argc >= 1 && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
                           JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {
                    JSValue res = qjs_string_includes_fast(ctx, argv[-2], argc,
                                                           (JSValueConst *)argv, fn->u.cfunc.magic);
                    if (likely(!JS_IsUndefined(res))) {
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = false;
                        return 0;
                    }
                } else if (fp == (void *)js_string_pad &&
                           (fn->u.cfunc.magic == 0 || fn->u.cfunc.magic == 1) && argc >= 1 &&
                           JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
                           JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT && fn->u.cfunc.realm == ctx) {
                    JSFrame *frame = state->frame;
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    JSValue res = qjs_string_pad_fast(ctx, argv[-2], argc, (JSValueConst *)argv,
                                                      fn->u.cfunc.magic);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    if (likely(!JS_IsUndefined(res))) {
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            }
            if (fp == (void *)js_global_decodeURI && argc >= 1 &&
                JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {
                JSString *p = JS_VALUE_GET_STRING(argv[0]);
                if (likely(!p->is_wide_char)) {
                    const uint8_t *s = str8(p);
                    const uint8_t *hit = p->len ? (const uint8_t *)memchr(s, '%', p->len) : NULL;
                    if (!hit && likely(p->kind != JS_STRING_KIND_SLICE)) {
                        ctx->interrupt_counter--;
                        state->result = js_dup(argv[0]);
                        state->exception_pending = false;
                        return 0;
                    }
                    if (likely(fn->u.cfunc.realm == ctx)) {
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = hit ? qjs_decode_uri_8bit_escaped(ctx, js_dup(argv[0]),
                                                                        fn->u.cfunc.magic,
                                                                        (uint32_t)(hit - s))
                                          : js_new_string8_len(ctx, (const char *)s, (int)p->len);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            } else if (fp == (void *)js_global_encodeURI && argc >= 1 &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {
                JSString *p = JS_VALUE_GET_STRING(argv[0]);
                if (likely(!p->is_wide_char)) {
                    const uint8_t *s = str8(p);
                    uint32_t len = p->len;
                    uint32_t first_bad = qjs_encode_uri_scan8(s, len, fn->u.cfunc.magic);
                    if (first_bad == len && likely(p->kind != JS_STRING_KIND_SLICE)) {
                        ctx->interrupt_counter--;
                        state->result = js_dup(argv[0]);
                        state->exception_pending = false;
                        return 0;
                    }
                    if (likely(fn->u.cfunc.realm == ctx)) {
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = qjs_encode_uri_8bit_from(ctx, js_dup(argv[0]),
                                                               fn->u.cfunc.magic, first_bad);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            } else if (fp == (void *)js_object_getPrototypeOf && argc >= 1 &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT) {
                JSObject *o = JS_VALUE_GET_OBJ(argv[0]);
                if (likely(!o->is_exotic || o->fast_array)) {
                    ctx->interrupt_counter--;
                    state->result = o->shape->proto
                                        ? js_dup(JS_MKPTR(JS_TAG_OBJECT, o->shape->proto))
                                        : JS_NULL;
                    state->exception_pending = false;
                    return 0;
                }
            } else if (fp == (void *)js_object_keys && argc >= 1 &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT && fn->u.cfunc.realm == ctx) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = qjs_object_keys_fast(
                    ctx, argv[0], JS_GPN_ENUM_ONLY | JS_GPN_STRING_MASK, fn->u.cfunc.magic);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(!JS_IsUninitialized(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            }
        }
    }
    return win64_host_direct_extra_f8(state, argv, argc, method);
}

typedef struct QjsWin64HofCtx {
    JSFrameRegisterState sub_state;
    JSFrameSharedAnchor **slot;
    JSFrameSharedAnchor *anchor;
    JSFrameSharedAnchor barrier;
    JSFunctionBytecode *b;
    size_t bytes;
    int owned;
    int fwd_flags;
} QjsWin64HofCtx;

static WIN64_HOST_COLD_CODE JSValue win64_hof_invoke_subframe(JSContext *ctx, JSValueConst func,
                                                              JSValueConst this_value, int argc,
                                                              JSValueConst *argv, void *opaque)
{
    QjsWin64HofCtx *w = (QjsWin64HofCtx *)opaque;
    JSRuntime *rt = ctx->rt;
    JSFunctionBytecode *b = w->b;
    JSFrameSegment *segment = w->anchor->state->segment;
    JSFrameRegisterState *sub = &w->sub_state;
    JSFrame *frame;
    JSStackFrame *sf;
    JSValue *locals, *args, *vars, *stack;
    int i;

    if (unlikely(w->bytes > segment->capacity - segment->used ||
                 js_check_stack_overflow(rt, w->bytes + 4096) || ctx->interrupt_counter <= 1)) {
        return js_frame_run_shared(ctx, func, this_value, argc, argv, w->fwd_flags, b, w->anchor);
    }
    --ctx->interrupt_counter;
    frame = (JSFrame *)(segment->data + segment->used);
    frame->segment = segment;
    frame->frame_bytes = (uint32_t)w->bytes;
    segment->used += w->bytes;
    js_frame_charge_stack(rt, w->bytes);
    frame->bytecode = b;
    frame->this_value = unsafe_unconst(this_value);
    frame->owned_args = (uint16_t)w->owned;
    frame->pending = 0;
    locals = (JSValue *)((uint8_t *)frame + FRAME_HEADER_BYTES);
    if (w->owned) {
        args = locals;
        for (i = 0; i < min_int(argc, b->arg_count); i++)
            args[i] = js_dup(argv[i]);
        for (; i < b->arg_count; i++)
            args[i] = JS_UNDEFINED;
    } else {
        args = (JSValue *)argv;
    }
    vars = locals + w->owned;
    for (i = 0; i < b->var_count; i++)
        vars[i] = JS_UNDEFINED;
    stack = vars + b->var_count;
    sf = &frame->sf;
    sf->prev_frame = rt->current_stack_frame;
    sf->cur_func = unsafe_unconst(func);
    sf->arg_buf = args;
    sf->var_buf = vars;
    sf->var_refs = b->var_ref_count ? (JSVarRef **)(stack + b->stack_size) : NULL;
    sf->var_ref_count = b->var_ref_count;
    for (i = 0; i < sf->var_ref_count; i++)
        sf->var_refs[i] = NULL;
    sf->arg_count = w->owned ? b->arg_count : max_int(argc, b->arg_count);
    sf->is_strict_mode = b->is_strict_mode;
    FRAME_CLEAR_STACK_AUX(sf);
    sf->cur_pc = NULL;
    sf->cur_sp = NULL;
    FRAME_FLAGS(frame) = 0;
    FRAME_ROOT(frame) = 1;
    rt->current_stack_frame = sf;
    sub->frame = frame;
    sub->segment = segment;
    sub->pc = b->byte_code_buf;
    sub->sp = stack;
    sub->used_bytes = w->bytes;
    sub->committed_bytes = w->bytes;
    sub->shared_stack_limit = rt->stack_limit;
    sub->native_stack_limit = rt->stack_limit ? rt->stack_limit - w->bytes : 0;
    sub->result = JS_UNDEFINED;
    sub->exception_pending = false;
    sub->arities = 0;
    sub->iterator_checkpoint_depth = 0;
#ifdef QJS_INTERP_FRAME_DIAGNOSTICS
    sub->pushes = 1;
    sub->depth = sub->max_depth = 1;
    sub->peak_bytes = w->bytes;
#endif
    w->barrier.prev = *w->slot;
    *w->slot = &w->barrier;
    JS_FrameInterp(sub);
    *w->slot = w->barrier.prev;
    if (unlikely(sub->used_bytes != sub->committed_bytes))
        js_frame_charge_stack(rt, sub->used_bytes - sub->committed_bytes);
    return sub->result;
}

static WIN64_HOST_COLD_CODE int win64_host_array_hof_fast(JSFrameRegisterState *state,
                                                          JSValue *argv, int argc, int special)
{
    JSObject *ao = JS_VALUE_GET_OBJ(argv[-2]);
    JSObject *target_obj = JS_VALUE_GET_OBJ(argv[0]);
    JSContext *ctx = state->frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    if (unlikely(!qjs_json_is_dense_fast_array(ao)))
        return -1;
    if (likely(target_obj->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
        JSFunctionBytecode *tb = target_obj->u.func.function_bytecode;
        if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
                   !tb->is_derived_class_constructor && ctx->interrupt_counter > 2 &&
                   !rt->dump_flags && js_frame_shared_enabled(rt) && !(FRAME_SHARED_BITS(rt) & 8) &&
                   FRAME_STATE(rt) == 1 && FRAME_REGISTER_STATE(rt) == 1 &&
                   win64_host_stack_ok(state, rt, 4096))) {
            if (unlikely(!FRAME_KIND(tb)) && !js_frame_win64_admit(tb))
                FRAME_KIND(tb) = 2;
            if (likely(FRAME_SUPPORTED(tb))) {
                JSFrame *frame = state->frame;
                JSStackFrame host_frame;
                JSFrameSharedAnchor **slot, anchor;
                unsigned char active;
                QjsWin64HofCtx wctx;
                int fwd_flags = FRAME_READONLY_ARGS(tb) ? 0 : JS_CALL_FLAG_COPY_ARGV;
                int owned =
                    (fwd_flags || 3 < tb->arg_count || FRAME_CAPTURED_ARGS(tb)) ? tb->arg_count : 0;
                size_t bytes = FRAME_HEADER_BYTES +
                               sizeof(JSValue) * (owned + tb->var_count + tb->stack_size) +
                               FRAME_CAPTURE_BYTES(tb);
                memset(&wctx.sub_state, 0, sizeof(wctx.sub_state));
                wctx.sub_state.rt = rt;
                wctx.sub_state.caller_ctx = ctx;
                wctx.sub_state.sites = state->sites;
                wctx.sub_state.cache_next = state->cache_next;
                wctx.sub_state.direct_host_calls = state->direct_host_calls;
                frame->saved_sp = state->sp;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                host_frame.prev_frame = rt->current_stack_frame;
                host_frame.cur_func = argv[-1];
                host_frame.arg_buf = argv;
                host_frame.arg_count = argc;
                host_frame.is_strict_mode = false;
                FRAME_CLEAR_STACK_AUX(&host_frame);
                rt->current_stack_frame = &host_frame;
                slot = js_frame_shared_slot();
                anchor.prev = *slot;
                anchor.state = state;
                anchor.kind = 0;
                active = FRAME_SHARED_ACTIVE(rt);
                FRAME_SHARED_BITS(rt) |= 4;
                *slot = &anchor;
                wctx.slot = slot;
                wctx.anchor = &anchor;
                wctx.barrier.state = &wctx.sub_state;
                wctx.barrier.kind = 1;
                wctx.b = tb;
                wctx.bytes = bytes;
                wctx.owned = owned;
                wctx.fwd_flags = fwd_flags;
                JSValue res = qjs_array_hof_dense_loop(ctx, argv[-2], argc, (JSValueConst *)argv,
                                                       special, win64_hof_invoke_subframe, &wctx);
                *slot = anchor.prev;
                FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
                rt->current_stack_frame = host_frame.prev_frame;
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (unlikely(JS_IsUninitialized(res)))
                    return -1;
                ctx->interrupt_counter--;
                state->result = res;
                state->exception_pending = JS_IsException(res);
                return state->exception_pending;
            }
        }
    }
    return -1;
}

static WIN64_HOST_COLD_CODE int win64_host_direct_extra_f8(JSFrameRegisterState *state,
                                                           JSValue *argv, int argc, bool method)
{
    JSObject *fn = JS_VALUE_GET_OBJ(argv[-1]);
    uint8_t cproto = fn->u.cfunc.cproto;
    void *fp = (void *)fn->u.cfunc.c_function.generic;
    JSContext *ctx = state->frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
               win64_host_stack_ok(state, rt, 1024))) {
        if (cproto == JS_CFUNC_generic) {
            if (method && (fp == (void *)js_array_indexOf || fp == (void *)js_array_includes) &&
                JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSValue res = qjs_array_indexof_fast(ctx, argv[-2], argc, (JSValueConst *)argv,
                                                     fp == (void *)js_array_includes);
                if (likely(!JS_IsUninitialized(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = false;
                    return 0;
                }
            } else if (fp == (void *)js_object_fromEntries && argc >= 1 &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT && fn->u.cfunc.realm == ctx) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = qjs_object_from_entries_fast(ctx, argv[0]);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(!JS_IsUninitialized(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            }
        } else if (cproto == JS_CFUNC_generic_magic && method && fn->u.cfunc.realm == ctx) {
            JSFrame *frame = state->frame;
            if (fp == (void *)js_string_trim && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = qjs_string_trim_fast(ctx, argv[-2], fn->u.cfunc.magic);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(!JS_IsUndefined(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            } else if (fp == (void *)js_string_replace && fn->u.cfunc.magic == 0 && argc >= 2 &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING &&
                       JS_VALUE_GET_TAG(argv[1]) == JS_TAG_STRING) {
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res =
                    qjs_string_replace_str_fast(ctx, argv[-2], argc, (JSValueConst *)argv, 0);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(!JS_IsUndefined(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            } else if (fp == (void *)js_string_replace && argc >= 2 &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT && !rt->interrupt_handler &&
                       ctx->interrupt_counter > 2 && win64_host_stack_ok(state, rt, 4096)) {
                JSObject *ro = JS_VALUE_GET_OBJ(argv[0]);
                if (likely(ro->class_id == JS_CLASS_REGEXP && !ro->is_exotic)) {
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    JSValue res = js_string_replace(ctx, argv[-2], argc, (JSValueConst *)argv,
                                                    fn->u.cfunc.magic);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            } else if (fp == (void *)js_array_join && fn->u.cfunc.magic == 0 &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = qjs_array_join_fast(ctx, argv[-2], argc, (JSValueConst *)argv, 0);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(!JS_IsUndefined(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            } else if (fp == (void *)js_array_slice && fn->u.cfunc.magic == 0 &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = qjs_array_slice_fast(ctx, argv[-2], argc, (JSValueConst *)argv, 0);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (likely(!JS_IsUninitialized(res))) {
                    ctx->interrupt_counter--;
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            } else if (fp == (void *)js_array_every && (uint32_t)fn->u.cfunc.magic <= 4u &&
                       argc >= 1 && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT && fn->u.cfunc.realm == ctx) {
                int hof_rc = win64_host_array_hof_fast(state, argv, argc, fn->u.cfunc.magic);
                if (likely(hof_rc >= 0))
                    return hof_rc;
            }
        }
    }
    return JS_FrameInterpHostDirectShared(state, argv, argc, method);
}

static WIN64_HOST_COLD_CODE int win64_host_call_forward(JSFrameRegisterState *state, JSValue *argv,
                                                        int argc, JSObject *fn)
{
    JSObject *target_obj = JS_VALUE_GET_OBJ(argv[-2]);
    if (unlikely(target_obj->class_id == JS_CLASS_C_FUNCTION &&
                 target_obj->u.cfunc.cproto == JS_CFUNC_generic &&
                 target_obj->u.cfunc.c_function.generic == js_object_hasOwnProperty && argc >= 2)) {
        JSContext *ctx = state->frame->bytecode->realm;
        if (likely(ctx->interrupt_counter > 1 && !state->rt->dump_flags)) {
            JSValue res =
                qjs_object_has_own_fast(ctx, argv[0], argc - 1, (JSValueConst *)(argv + 1));
            if (likely(!JS_IsUninitialized(res))) {
                ctx->interrupt_counter--;
                state->result = res;
                state->exception_pending = false;
                return 0;
            }
        }
    }
    if (likely(target_obj->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
        JSContext *ctx = state->frame->bytecode->realm;
        JSRuntime *rt = state->rt;
        JSFunctionBytecode *tb = target_obj->u.func.function_bytecode;
        if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
                   !tb->is_derived_class_constructor && fn->u.cfunc.realm == ctx &&
                   ctx->interrupt_counter > 2 && !rt->dump_flags && js_frame_shared_enabled(rt) &&
                   !(FRAME_SHARED_BITS(rt) & 8) && FRAME_STATE(rt) == 1 &&
                   FRAME_REGISTER_STATE(rt) == 1 && win64_call_forward_mode() != 2 &&
                   win64_host_stack_ok(state, rt, 4096))) {
            if (unlikely(!FRAME_KIND(tb)) && !js_frame_win64_admit(tb))
                FRAME_KIND(tb) = 2;
            if (likely(FRAME_SUPPORTED(tb))) {
                JSValue fwd_this = argc >= 1 ? argv[0] : JS_UNDEFINED;
                int fwd_argc = argc > 1 ? argc - 1 : 0;
                JSValueConst *fwd_argv = argc > 1 ? (JSValueConst *)(argv + 1) : NULL;
                JSValue leaf_res;
                if (js_try_fast_borrowed_leaf(ctx, argv[-2], fwd_this, fwd_argc, fwd_argv,
                                              &leaf_res)) {
                    ctx->interrupt_counter--;
                    state->result = leaf_res;
                    state->exception_pending = false;
                    return 0;
                }
                JSFrame *frame = state->frame;
                JSStackFrame host_frame;
                JSFrameSharedAnchor **slot, anchor;
                unsigned char active;
                frame->saved_sp = state->sp;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                host_frame.prev_frame = rt->current_stack_frame;
                host_frame.cur_func = argv[-1];
                host_frame.arg_buf = argv;
                host_frame.arg_count = argc;
                host_frame.is_strict_mode = false;
                FRAME_CLEAR_STACK_AUX(&host_frame);
                rt->current_stack_frame = &host_frame;
                slot = js_frame_shared_slot();
                anchor.prev = *slot;
                anchor.state = state;
                anchor.kind = 0;
                active = FRAME_SHARED_ACTIVE(rt);
                FRAME_SHARED_BITS(rt) |= 4;
                *slot = &anchor;
                ctx->interrupt_counter--;
                int fwd_flags = FRAME_READONLY_ARGS(tb) ? 0 : JS_CALL_FLAG_COPY_ARGV;
                JSValue res = js_frame_run_shared(ctx, argv[-2], fwd_this, fwd_argc, fwd_argv,
                                                  fwd_flags, tb, &anchor);
                *slot = anchor.prev;
                FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
                rt->current_stack_frame = host_frame.prev_frame;
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                state->result = res;
                state->exception_pending = JS_IsException(res);
                return state->exception_pending;
            }
        }
    }
    return win64_host_direct_extra(state, argv, argc, true);
}

static WIN64_HOST_COLD_CODE int win64_host_apply_forward(JSFrameRegisterState *state, JSValue *argv,
                                                         int argc, JSObject *fn)
{
    JSObject *target_obj = JS_VALUE_GET_OBJ(argv[-2]);
    if (likely(target_obj->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
        JSContext *ctx = state->frame->bytecode->realm;
        JSRuntime *rt = state->rt;
        JSFunctionBytecode *tb = target_obj->u.func.function_bytecode;
        if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
                   !tb->is_derived_class_constructor && fn->u.cfunc.realm == ctx &&
                   ctx->interrupt_counter > 2 && !rt->dump_flags && js_frame_shared_enabled(rt) &&
                   !(FRAME_SHARED_BITS(rt) & 8) && FRAME_STATE(rt) == 1 &&
                   FRAME_REGISTER_STATE(rt) == 1 && win64_call_forward_mode() == 1 &&
                   win64_host_stack_ok(state, rt, 4096))) {
            JSValue fwd_this = argc >= 1 ? argv[0] : JS_UNDEFINED;
            JSValue list = argc >= 2 ? argv[1] : JS_UNDEFINED;
            int fwd_argc = -1;
            JSValueConst *fwd_argv = NULL;
            if (JS_IsNull(list) || JS_IsUndefined(list)) {
                fwd_argc = 0;
            } else if (JS_IsObject(list)) {
                JSObject *arr = JS_VALUE_GET_OBJ(list);
                if ((arr->class_id == JS_CLASS_ARRAY || arr->class_id == JS_CLASS_ARGUMENTS) &&
                    arr->fast_array && arr->u.array.count <= 32765 &&
                    arr->shape->prop_count <= 32) {
                    JSShapeProperty *props = get_shape_prop(arr->shape);
                    for (int pi = 0; pi < arr->shape->prop_count; pi++) {
                        if (props[pi].atom == JS_ATOM_length) {
                            JSValue lv = arr->prop[pi].u.value;
                            if ((props[pi].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                JS_VALUE_GET_TAG(lv) == JS_TAG_INT && JS_VALUE_GET_INT(lv) >= 0 &&
                                (uint32_t)JS_VALUE_GET_INT(lv) == arr->u.array.count) {
                                fwd_argc = (int)arr->u.array.count;
                                fwd_argv = (JSValueConst *)arr->u.array.u.values;
                            }
                            break;
                        }
                    }
                }
            }
            if (likely(fwd_argc >= 0)) {
                if (unlikely(!FRAME_KIND(tb)) && !js_frame_win64_admit(tb))
                    FRAME_KIND(tb) = 2;
                if (likely(FRAME_SUPPORTED(tb))) {
                    JSFrame *frame = state->frame;
                    JSStackFrame host_frame;
                    JSFrameSharedAnchor **slot, anchor;
                    unsigned char active;
                    frame->saved_sp = state->sp;
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    host_frame.prev_frame = rt->current_stack_frame;
                    host_frame.cur_func = argv[-1];
                    host_frame.arg_buf = argv;
                    host_frame.arg_count = argc;
                    host_frame.is_strict_mode = false;
                    FRAME_CLEAR_STACK_AUX(&host_frame);
                    rt->current_stack_frame = &host_frame;
                    slot = js_frame_shared_slot();
                    anchor.prev = *slot;
                    anchor.state = state;
                    anchor.kind = 0;
                    active = FRAME_SHARED_ACTIVE(rt);
                    FRAME_SHARED_BITS(rt) |= 4;
                    *slot = &anchor;
                    ctx->interrupt_counter--;
                    JSValue res = js_frame_run_shared(ctx, argv[-2], fwd_this, fwd_argc, fwd_argv,
                                                      JS_CALL_FLAG_COPY_ARGV, tb, &anchor);
                    *slot = anchor.prev;
                    FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
                    rt->current_stack_frame = host_frame.prev_frame;
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            }
        }
    }
    return win64_host_direct_extra(state, argv, argc, true);
}

/* Zero-JSStackFrame fast leaves for Win64 direct C-function dispatch (cproto <= 1):
 * Split immediately by cproto (0 = generic, 1 = generic_magic) so misses fall through
 * with minimal branches while hot builtins skip JSStackFrame push/pop and arg padding. */
WIN64_HOST_FAST_CODE int JS_Win64HostDirectFast(JSFrameRegisterState *state, JSValue *argv,
                                                int argc, bool method)
{
    JSObject *fn = JS_VALUE_GET_OBJ(argv[-1]);
    uint8_t cproto = fn->u.cfunc.cproto;
    void *fp = (void *)fn->u.cfunc.c_function.generic;

    if (cproto == JS_CFUNC_generic) {
        if (method) {
            if (fp == (void *)js_string_charCodeAt && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
                int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
                if (likely(t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED)) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               win64_host_stack_ok(state, rt, 256))) {
                        JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                        int idx = t0 == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0]) : 0;
                        ctx->interrupt_counter--;
                        state->result = (idx < 0 || (uint32_t)idx >= p->len)
                                            ? JS_NAN
                                            : js_int32(string_get(p, idx));
                        state->exception_pending = false;
                        return 0;
                    }
                }
            } else if (fp == (void *)js_function_call &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                return win64_host_call_forward(state, argv, argc, fn);
            } else if (fp == (void *)js_string_slice &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
                int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
                int t1 = argc >= 2 ? JS_VALUE_GET_TAG(argv[1]) : JS_TAG_UNDEFINED;
                if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                           (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED))) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                        JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                        int len = (int)p->len;
                        int start = 0;
                        int end = len;
                        if (t0 == JS_TAG_INT) {
                            int n = JS_VALUE_GET_INT(argv[0]);
                            start = n < 0 ? max_int(n + len, 0) : min_int(n, len);
                        }
                        if (t1 == JS_TAG_INT) {
                            int n = JS_VALUE_GET_INT(argv[1]);
                            end = n < 0 ? max_int(n + len, 0) : min_int(n, len);
                        }
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = js_sub_string(ctx, p, start, max_int(end, start));
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            } else if (fp == (void *)js_string_concat &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
                JSContext *ctx = state->frame->bytecode->realm;
                JSRuntime *rt = state->rt;
                if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                           fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                    if (argc == 0) {
                        ctx->interrupt_counter--;
                        state->result = js_dup(argv[-2]);
                        state->exception_pending = false;
                        return 0;
                    }
                    if (argc == 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = js_string_concat(ctx, argv[-2], 1, (JSValueConst *)argv);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            }
        }
        if (fp == (void *)js_math_imul && argc == 2 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT &&
            JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                       win64_host_stack_ok(state, rt, 256))) {
                ctx->interrupt_counter--;
                int32_t prod = (int32_t)((uint32_t)JS_VALUE_GET_INT(argv[0]) *
                                         (uint32_t)JS_VALUE_GET_INT(argv[1]));
                state->result = JS_MKVAL(JS_TAG_INT, prod);
                state->exception_pending = false;
                return 0;
            }
        } else if (fp == (void *)js_Date_now) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                       win64_host_stack_ok(state, rt, 256))) {
                ctx->interrupt_counter--;
                state->result = js_int64(date_now());
                state->exception_pending = false;
                return 0;
            }
        }
    } else if (cproto == JS_CFUNC_generic_magic) {
        if (method) {
            if (fp == (void *)js_function_apply && fn->u.cfunc.magic == 0 &&
                JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                return win64_host_apply_forward(state, argv, argc, fn);
            } else if (fp == (void *)js_array_push && argc == 1 && fn->u.cfunc.magic == 0 &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSContext *ctx = state->frame->bytecode->realm;
                JSRuntime *rt = state->rt;
                if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                           fn->u.cfunc.realm == ctx && ctx->std_array_prototype &&
                           JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) &&
                           win64_host_stack_ok(state, rt, 256))) {
                    JSObject *arr = JS_VALUE_GET_OBJ(argv[-2]);
                    if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array &&
                               arr->extensible && arr->is_exotic && arr->shape->prop_count > 0 &&
                               arr->shape->proto ==
                                   JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) &&
                               get_shape_prop(arr->shape)[0].atom == JS_ATOM_length &&
                               get_shape_prop(arr->shape)[0].flags ==
                                   (JS_PROP_WRITABLE | JS_PROP_LENGTH) &&
                               JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT)) {
                        uint32_t count = arr->u.array.count;
                        if (likely((uint32_t)JS_VALUE_GET_INT(arr->prop[0].u.value) == count &&
                                   count < (uint32_t)INT32_MAX && count < arr->u.array.u1.size)) {
                            ctx->interrupt_counter--;
                            arr->u.array.u.values[count] = js_dup(argv[0]);
                            count++;
                            arr->u.array.count = count;
                            arr->prop[0].u.value = JS_MKVAL(JS_TAG_INT, (int32_t)count);
                            state->result = JS_MKVAL(JS_TAG_INT, (int32_t)count);
                            state->exception_pending = false;
                            return 0;
                        }
                    }
                }
            } else if (fp == (void *)js_array_pop && argc == 0 && fn->u.cfunc.magic == 0 &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSContext *ctx = state->frame->bytecode->realm;
                JSRuntime *rt = state->rt;
                if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                           win64_host_stack_ok(state, rt, 256))) {
                    JSObject *arr = JS_VALUE_GET_OBJ(argv[-2]);
                    if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array &&
                               arr->extensible && arr->is_exotic && arr->shape->prop_count > 0 &&
                               get_shape_prop(arr->shape)[0].atom == JS_ATOM_length &&
                               get_shape_prop(arr->shape)[0].flags ==
                                   (JS_PROP_WRITABLE | JS_PROP_LENGTH) &&
                               JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT)) {
                        uint32_t count = arr->u.array.count;
                        if (likely((uint32_t)JS_VALUE_GET_INT(arr->prop[0].u.value) == count &&
                                   count <= (uint32_t)INT32_MAX)) {
                            ctx->interrupt_counter--;
                            if (count == 0) {
                                state->result = JS_UNDEFINED;
                            } else {
                                count--;
                                JSValue v = arr->u.array.u.values[count];
                                arr->u.array.count = count;
                                arr->prop[0].u.value = JS_MKVAL(JS_TAG_INT, (int32_t)count);
                                state->result = v;
                            }
                            state->exception_pending = false;
                            return 0;
                        }
                    }
                }
            } else if ((fp == (void *)js_map_get || fp == (void *)js_map_has) &&
                       JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSObject *mobj = JS_VALUE_GET_OBJ(argv[-2]);
                int magic = fn->u.cfunc.magic;
                if (likely(mobj->class_id == (uint16_t)(JS_CLASS_MAP + magic) &&
                           mobj->u.map_state != NULL)) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                        JSValueConst key =
                            argc >= 1 ? map_normalize_key_const(ctx, argv[0]) : JS_UNDEFINED;
                        int ktag = JS_VALUE_GET_TAG(key);
                        if (likely(ktag == JS_TAG_STRING || ktag == JS_TAG_OBJECT ||
                                   ktag == JS_TAG_INT || ktag == JS_TAG_SYMBOL)) {
                            uint32_t raw_h;
                            JSMapRecord *mr =
                                js_map_find_record_hash(ctx, mobj->u.map_state, key, &raw_h);
                            ctx->interrupt_counter--;
                            if (fp == (void *)js_map_get)
                                state->result = mr ? js_dup(mr->value) : JS_UNDEFINED;
                            else
                                state->result = js_bool(mr != NULL);
                            state->exception_pending = false;
                            return 0;
                        }
                    }
                }
            } else if (fp == (void *)js_map_set && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSObject *mobj = JS_VALUE_GET_OBJ(argv[-2]);
                int magic = fn->u.cfunc.magic;
                JSMapState *ms = mobj->u.map_state;
                if (likely(mobj->class_id == (uint16_t)(JS_CLASS_MAP + magic) && ms != NULL)) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    JSValueConst key =
                        argc >= 1 ? map_normalize_key_const(ctx, argv[0]) : JS_UNDEFINED;
                    if (likely((!ms->is_weak || is_valid_weakref_target(key)) &&
                               ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                        JSValueConst val = (magic & MAGIC_SET)
                                               ? JS_UNDEFINED
                                               : (argc >= 2 ? argv[1] : JS_UNDEFINED);
                        uint32_t raw_h;
                        JSMapRecord *mr = js_map_find_record_hash(ctx, ms, key, &raw_h);
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        if (mr) {
                            JS_FreeValue(ctx, mr->value);
                            mr->value = js_dup(val);
                        } else {
                            mr = map_add_record_hashed(ctx, ms, key, raw_h);
                            if (unlikely(!mr)) {
                                if (!FRAME_CHECKPOINT(frame))
                                    frame->sf.cur_sp = NULL;
                                js_frame_finish_c(state);
                                ctx->interrupt_counter--;
                                state->result = JS_EXCEPTION;
                                state->exception_pending = true;
                                return 1;
                            }
                            mr->value = js_dup(val);
                        }
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = js_dup(argv[-2]);
                        state->exception_pending = false;
                        return 0;
                    }
                }
            } else if (fp == (void *)js_map_delete && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSObject *mobj = JS_VALUE_GET_OBJ(argv[-2]);
                int magic = fn->u.cfunc.magic;
                JSMapState *ms = mobj->u.map_state;
                if (likely(mobj->class_id == (uint16_t)(JS_CLASS_MAP + magic) && ms != NULL)) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                        JSValueConst key =
                            argc >= 1 ? map_normalize_key_const(ctx, argv[0]) : JS_UNDEFINED;
                        uint32_t raw_h;
                        JSMapRecord *mr = js_map_find_record_hash(ctx, ms, key, &raw_h);
                        if (!mr) {
                            ctx->interrupt_counter--;
                            state->result = JS_FALSE;
                            state->exception_pending = false;
                            return 0;
                        }
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        map_delete_record(rt, ms, mr);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = JS_TRUE;
                        state->exception_pending = false;
                        return 0;
                    }
                }
            } else if (fp == (void *)js_number_toString && fn->u.cfunc.magic == 0 &&
                       (argc == 0 || JS_IsUndefined(argv[0]) ||
                        (JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT &&
                         JS_VALUE_GET_INT(argv[0]) >= 2 && JS_VALUE_GET_INT(argv[0]) <= 36))) {
                int rtag = JS_VALUE_GET_TAG(argv[-2]);
                if (likely(rtag == JS_TAG_INT || rtag == JS_TAG_FLOAT64)) {
                    JSContext *ctx = state->frame->bytecode->realm;
                    JSRuntime *rt = state->rt;
                    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                               fn->u.cfunc.realm == ctx && win64_host_stack_ok(state, rt, 256))) {
                        int base = (argc >= 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT)
                                       ? JS_VALUE_GET_INT(argv[0])
                                       : 10;
                        JSFrame *frame = state->frame;
                        JSValue res;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        if (rtag == JS_TAG_INT) {
                            if (base == 10) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
                                res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(argv[-2]));
#else
                                char buf[16];
                                int len = (int)i32toa(buf, JS_VALUE_GET_INT(argv[-2]));
                                res = js_new_string8_len(ctx, buf, len);
#endif
                            } else {
                                char buf[70];
                                int len = (int)i64toa_radix(buf, JS_VALUE_GET_INT(argv[-2]), base);
                                res = js_new_string8_len(ctx, buf, len);
                            }
                        } else {
                            double d = JS_VALUE_GET_FLOAT64(argv[-2]);
                            res = qjs_number_to_string_int64_fast(ctx, d, base);
                            if (JS_IsUndefined(res)) {
                                int dflags =
                                    JS_DTOA_FORMAT_FREE | (base != 10 ? JS_DTOA_EXP_DISABLED : 0);
                                res = js_dtoa2(ctx, d, base, 0, dflags);
                            }
                        }
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        ctx->interrupt_counter--;
                        state->result = res;
                        state->exception_pending = JS_IsException(res);
                        return state->exception_pending;
                    }
                }
            }
        }
        if (fp == (void *)js_math_min_max && argc == 2 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT &&
            JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
                       win64_host_stack_ok(state, rt, 256))) {
                int32_t a = JS_VALUE_GET_INT(argv[0]);
                int32_t b = JS_VALUE_GET_INT(argv[1]);
                int32_t r = fn->u.cfunc.magic ? (a > b ? a : b) : (a < b ? a : b);
                ctx->interrupt_counter--;
                state->result = JS_MKVAL(JS_TAG_INT, r);
                state->exception_pending = false;
                return 0;
            }
        }
    }
    return win64_host_direct_extra(state, argv, argc, method);
}

/* Zero-JSStackFrame fast lane for pure C math builtins (JS_CFUNC_f_f / JS_CFUNC_f_f_f).
 * Pure double(*)(double[,double]) callbacks cannot throw, allocate, or reenter JS. */
WIN64_HOST_FAST_CODE int JS_Win64HostNumericFast(JSFrameRegisterState *state, JSValue *argv,
                                                 int argc, bool method)
{
    JSContext *ctx = state->frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSObject *fn = JS_VALUE_GET_OBJ(argv[-1]);
    int formal = fn->u.cfunc.length;
    if (likely(argc >= formal && formal >= 1 && ctx->interrupt_counter > 1 && !rt->dump_flags &&
               win64_host_stack_ok(state, rt, sizeof(JSValue) * (size_t)formal + 256))) {
        int t0 = JS_VALUE_GET_TAG(argv[0]);
        if (likely(t0 == JS_TAG_INT || t0 == JS_TAG_FLOAT64)) {
            double d0 = (t0 == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(argv[0])
                                           : JS_VALUE_GET_FLOAT64(argv[0]);
            if (fn->u.cfunc.cproto == JS_CFUNC_f_f) {
                ctx->interrupt_counter--;
                state->result = js_number(fn->u.cfunc.c_function.f_f(d0));
                state->exception_pending = false;
                return 0;
            }
            if (likely(argc >= 2)) {
                int t1 = JS_VALUE_GET_TAG(argv[1]);
                if (likely(t1 == JS_TAG_INT || t1 == JS_TAG_FLOAT64)) {
                    double d1 = (t1 == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(argv[1])
                                                   : JS_VALUE_GET_FLOAT64(argv[1]);
                    ctx->interrupt_counter--;
                    state->result = js_number(fn->u.cfunc.c_function.f_f_f(d0, d1));
                    state->exception_pending = false;
                    return 0;
                }
            }
        }
    }
    return JS_FrameInterpHostShared(state, argv, argc, method);
}

_Static_assert(JS_CFUNC_constructor_or_func == 4 && JS_CFUNC_f_f == 6 &&
                   JS_CLASS_NUMBER == JS_CLASS_STRING - 1,
               "Win64 host dispatch cproto and primitive class_proto layout");

/* Pure-leaf C function pointer table matched directly by JS_Win64HostLeafAsm. */
void *const JS_Win64HostLeafTable[2] = {(void *)js_string_charCodeAt, (void *)js_math_imul};

/* Zero-JSStackFrame fast lane for constructor-or-func builtins called without 'new':
 * String(x), Number(x), Boolean(x). Routed only on misses of generic/numeric cprotos. */
WIN64_HOST_COLD_CODE int JS_Win64HostCtorFuncFast(JSFrameRegisterState *state, JSValue *argv,
                                                  int argc, bool method)
{
    JSObject *fn = JS_VALUE_GET_OBJ(argv[-1]);
    void *fp = (void *)fn->u.cfunc.c_function.constructor;
    JSContext *ctx = state->frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    if (likely(ctx->interrupt_counter > 1 && !rt->dump_flags &&
               win64_host_stack_ok(state, rt, 256))) {
        if (fp == (void *)js_string_constructor) {
            if (argc == 0) {
                ctx->interrupt_counter--;
                state->result = js_empty_string(rt);
                state->exception_pending = false;
                return 0;
            }
            int t0 = JS_VALUE_GET_TAG(argv[0]);
            if (likely(t0 == JS_TAG_STRING)) {
                ctx->interrupt_counter--;
                state->result = js_dup(argv[0]);
                state->exception_pending = false;
                return 0;
            }
            if (t0 == JS_TAG_INT && fn->u.cfunc.realm == ctx) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
                JSValue res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(argv[0]));
#else
                char buf[16];
                int len = (int)i32toa(buf, JS_VALUE_GET_INT(argv[0]));
                JSValue res = js_new_string8_len(ctx, buf, len);
#endif
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                ctx->interrupt_counter--;
                state->result = res;
                state->exception_pending = JS_IsException(res);
                return state->exception_pending;
            }
        } else if (fp == (void *)js_number_constructor) {
            if (argc == 0) {
                ctx->interrupt_counter--;
                state->result = js_int32(0);
                state->exception_pending = false;
                return 0;
            }
            int t0 = JS_VALUE_GET_TAG(argv[0]);
            if (t0 == JS_TAG_INT || t0 == JS_TAG_FLOAT64) {
                ctx->interrupt_counter--;
                state->result = argv[0];
                state->exception_pending = false;
                return 0;
            }
            if (t0 == JS_TAG_BOOL) {
                ctx->interrupt_counter--;
                state->result = js_int32(JS_VALUE_GET_BOOL(argv[0]));
                state->exception_pending = false;
                return 0;
            }
        } else if (fp == (void *)js_boolean_constructor) {
            if (argc == 0) {
                ctx->interrupt_counter--;
                state->result = JS_FALSE;
                state->exception_pending = false;
                return 0;
            }
            int t0 = JS_VALUE_GET_TAG(argv[0]);
            int bv = -1;
            switch (t0) {
            case JS_TAG_INT:
            case JS_TAG_BOOL:
                bv = JS_VALUE_GET_INT(argv[0]) != 0;
                break;
            case JS_TAG_NULL:
            case JS_TAG_UNDEFINED:
                bv = 0;
                break;
            case JS_TAG_FLOAT64: {
                double d = JS_VALUE_GET_FLOAT64(argv[0]);
                bv = !(d != d) && d != 0.0;
                break;
            }
            case JS_TAG_STRING:
                bv = JS_VALUE_GET_STRING(argv[0])->len != 0;
                break;
            case JS_TAG_OBJECT:
                bv = !JS_VALUE_GET_OBJ(argv[0])->is_HTMLDDA;
                break;
            default:
                break;
            }
            if (likely(bv >= 0)) {
                ctx->interrupt_counter--;
                state->result = js_bool(bv);
                state->exception_pending = false;
                return 0;
            }
        }
    }
    return JS_FrameInterpHostShared(state, argv, argc, method);
}

/* Direct Win64 dispatch for JS_CLASS_BOUND_FUNCTION targeting admitted bytecode
 * functions (0..4 bound args, total <= 12): bypasses JS_Call + alloca + C-interp. */
WIN64_HOST_FAST_CODE int JS_Win64HostBoundFast(JSFrameRegisterState *state, JSValue *argv, int argc,
                                               bool method)
{
    JSObject *bf_obj = JS_VALUE_GET_OBJ(argv[-1]);
    JSBoundFunction *bf = bf_obj->u.bound_function;
    if (likely(bf && bf->argc <= 4 && argc <= 8 &&
               JS_VALUE_GET_TAG(bf->func_obj) == JS_TAG_OBJECT)) {
        JSObject *target_obj = JS_VALUE_GET_OBJ(bf->func_obj);
        if (likely(target_obj->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
            JSContext *ctx = state->frame->bytecode->realm;
            JSRuntime *rt = state->rt;
            JSFunctionBytecode *tb = target_obj->u.func.function_bytecode;
            if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
                       !tb->is_derived_class_constructor && ctx->interrupt_counter > 2 &&
                       !rt->dump_flags && js_frame_shared_enabled(rt) &&
                       !(FRAME_SHARED_BITS(rt) & 8) && FRAME_STATE(rt) == 1 &&
                       FRAME_REGISTER_STATE(rt) == 1 && win64_call_forward_mode() != 2 &&
                       win64_host_stack_ok(state, rt, 4096))) {
                if (unlikely(!FRAME_KIND(tb)) && !js_frame_win64_admit(tb))
                    FRAME_KIND(tb) = 2;
                if (likely(FRAME_SUPPORTED(tb))) {
                    JSValue combined[12];
                    int fwd_argc;
                    JSValueConst *fwd_argv;
                    int fwd_flags;
                    if (likely(bf->argc == 0)) {
                        fwd_argc = argc;
                        fwd_argv = (JSValueConst *)argv;
                        fwd_flags = FRAME_READONLY_ARGS(tb) ? 0 : JS_CALL_FLAG_COPY_ARGV;
                    } else {
                        for (int i = 0; i < bf->argc; i++)
                            combined[i] = bf->argv[i];
                        for (int i = 0; i < argc; i++)
                            combined[bf->argc + i] = argv[i];
                        fwd_argc = bf->argc + argc;
                        fwd_argv = (JSValueConst *)combined;
                        fwd_flags = JS_CALL_FLAG_COPY_ARGV;
                    }
                    JSValue leaf_res;
                    if (js_try_fast_borrowed_leaf(ctx, bf->func_obj, bf->this_val, fwd_argc,
                                                  fwd_argv, &leaf_res)) {
                        ctx->interrupt_counter--;
                        state->result = leaf_res;
                        state->exception_pending = false;
                        return 0;
                    }
                    JSFrame *frame = state->frame;
                    JSFrameSharedAnchor **slot, anchor;
                    unsigned char active;
                    frame->saved_sp = state->sp;
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    slot = js_frame_shared_slot();
                    anchor.prev = *slot;
                    anchor.state = state;
                    anchor.kind = 0;
                    active = FRAME_SHARED_ACTIVE(rt);
                    FRAME_SHARED_BITS(rt) |= 4;
                    *slot = &anchor;
                    ctx->interrupt_counter--;
                    JSValue res = js_frame_run_shared(ctx, bf->func_obj, bf->this_val, fwd_argc,
                                                      fwd_argv, fwd_flags, tb, &anchor);
                    *slot = anchor.prev;
                    FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    state->result = res;
                    state->exception_pending = JS_IsException(res);
                    return state->exception_pending;
                }
            }
        }
    }
    return JS_FrameInterpHostShared(state, argv, argc, method);
}

static _Atomic unsigned char win64_local_rope_mode;

static SHARED_INLINE unsigned JS_Win64LocalRopeModeGet(void)
{
    unsigned char mode = atomic_load_explicit(&win64_local_rope_mode, memory_order_relaxed);
    if (unlikely(!mode)) {
        unsigned char desired = getenv("QJS_DISABLE_LOCAL_ROPE_APPEND") ? 2 : (1 | 16);
        atomic_compare_exchange_strong_explicit(&win64_local_rope_mode, &mode, desired,
                                                memory_order_relaxed, memory_order_relaxed);
        if (!mode)
            mode = desired;
    }
    return mode;
}

static _Atomic unsigned char win64_shared_concat_policy;

static SHARED_INLINE unsigned char win64_shared_concat_mode(void)
{
    unsigned char mode = atomic_load_explicit(&win64_shared_concat_policy, memory_order_relaxed);
    if (unlikely(!mode)) {
        unsigned char desired = getenv("QJS_DISABLE_SHARED_CONCAT_ROPE") ? 2 : 1;
        atomic_compare_exchange_strong_explicit(&win64_shared_concat_policy, &mode, desired,
                                                memory_order_relaxed, memory_order_relaxed);
        if (!mode)
            mode = desired;
    }
    return mode;
}

/* Optional geometric pre-growth for unaliased normal JSStrings on Windows CRT
 * (where _msize() reports exact allocation size with zero slack).
 * Uses js_realloc_rt() so speculative OOM never mutates ctx->rt->current_exception,
 * and unlinks/relinks rt->string_list under ENABLE_DUMPS (Debug builds) so moving
 * realloc never leaves dangling links in the runtime string list. */
static inline JSString *win64_try_grow_string(JSRuntime *rt, JSString *p, size_t new_alloc_size)
{
    JSString *grown;
#ifdef ENABLE_DUMPS
    list_del(&p->link);
#endif
    grown = (JSString *)js_realloc_rt(rt, p, new_alloc_size);
    if (grown) {
#ifdef ENABLE_DUMPS
        list_add_tail(&grown->link, &rt->string_list);
#endif
        return grown;
    }
#ifdef ENABLE_DUMPS
    list_add_tail(&p->link, &rt->string_list);
#endif
    return NULL;
}

static WIN64_HOST_FAST_CODE int win64_string_concat_step(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSValue *sp = state->sp;
    JSContext *ctx = frame->bytecode->realm;
    uint8_t *pc = state->pc;
    JSValue left = sp[-2];
    JSValue right = sp[-1];
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 1;
    js_frame_begin_c(state);
    sp[-2] = JS_UNDEFINED;
    sp[-1] = JS_UNDEFINED;
    JSValue res = JS_UNDEFINED;
    int ltag = JS_VALUE_GET_TAG(left);
    int rtag = JS_VALUE_GET_TAG(right);
    if (ltag == JS_TAG_STRING && rtag == JS_TAG_STRING) {
        JSString *p1 = JS_VALUE_GET_STRING(left);
        JSString *p2 = JS_VALUE_GET_STRING(right);
        if (likely(!p1->is_wide_char && !p2->is_wide_char && p1->len <= JS_STRING_ROPE_SHORT_LEN &&
                   p2->len <= JS_STRING_ROPE_SHORT_LEN)) {
            size_t nlen = (size_t)p1->len + (size_t)p2->len;
            if (JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL) {
                size_t need = sizeof(*p1) + nlen + 1u;
                bool can_append = js_malloc_usable_size(ctx, p1) >= need;
                if (!can_append && p1->len >= 24u && ctx->rt->fast_pool_ok &&
                    !ctx->rt->malloc_state.malloc_limit && need <= 256u) {
                    size_t grow_bytes = need <= 128u ? 128u : 256u;
                    JSString *grown = win64_try_grow_string(ctx->rt, p1, grow_bytes);
                    if (grown) {
                        p1 = grown;
                        left = JS_MKPTR(JS_TAG_STRING, p1);
                        can_append = true;
                    }
                }
                if (can_append) {
                    if (unlikely(p1->hash))
                        p1->hash = 0;
                    if (p2->len > 0)
                        memcpy(str8(p1) + p1->len, str8(p2), p2->len);
                    p1->len = (uint32_t)nlen;
                    str8(p1)[nlen] = '\0';
                    if (likely(JS_REF_COUNT(p2) > 1))
                        --JS_REF_COUNT(p2);
                    else
                        JS_FreeValue(ctx, right);
                    res = left;
                }
            }
            if (JS_IsUndefined(res)) {
                JSString *out = js_alloc_string(ctx, (int)nlen, 0);
                if (unlikely(!out)) {
                    JS_FreeValue(ctx, left);
                    JS_FreeValue(ctx, right);
                    res = JS_EXCEPTION;
                } else {
                    uint8_t *dst = str8(out);
                    if (p1->len > 0)
                        memcpy(dst, str8(p1), p1->len);
                    if (p2->len > 0)
                        memcpy(dst + p1->len, str8(p2), p2->len);
                    dst[nlen] = '\0';
                    if (likely(JS_REF_COUNT(p1) > 1))
                        --JS_REF_COUNT(p1);
                    else
                        JS_FreeValue(ctx, left);
                    if (likely(JS_REF_COUNT(p2) > 1))
                        --JS_REF_COUNT(p2);
                    else
                        JS_FreeValue(ctx, right);
                    res = JS_MKPTR(JS_TAG_STRING, out);
                }
            }
        } else if (p1->len > JS_STRING_ROPE_SHORT_LEN && p1->len <= JS_STRING_ROPE_SHORT2_LEN &&
                   p2->len > 0 && p2->len <= JS_STRING_ROPE_SHORT_LEN && JS_REF_COUNT(p1) > 1 &&
                   win64_shared_concat_mode() == 1) {
            res = js_new_string_rope(ctx, left, right);
        } else {
            res = JS_ConcatString(ctx, left, right);
        }
    } else if (ltag == JS_TAG_STRING && rtag == JS_TAG_INT) {
        JSString *p1 = JS_VALUE_GET_STRING(left);
        if (likely(!p1->is_wide_char && p1->len <= JS_STRING_ROPE_SHORT2_LEN)) {
            int32_t v = JS_VALUE_GET_INT(right);
            char ibuf[16];
            size_t ilen = i32toa(ibuf, v);
            size_t nlen = (size_t)p1->len + ilen;
            if (JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL) {
                size_t need = sizeof(*p1) + nlen + 1u;
                bool can_append = js_malloc_usable_size(ctx, p1) >= need;
                if (!can_append && p1->len >= 24u && ctx->rt->fast_pool_ok &&
                    !ctx->rt->malloc_state.malloc_limit && need <= 256u) {
                    size_t grow_bytes = need <= 128u ? 128u : 256u;
                    JSString *grown = win64_try_grow_string(ctx->rt, p1, grow_bytes);
                    if (grown) {
                        p1 = grown;
                        left = JS_MKPTR(JS_TAG_STRING, p1);
                        can_append = true;
                    }
                }
                if (can_append) {
                    if (unlikely(p1->hash))
                        p1->hash = 0;
                    memcpy(str8(p1) + p1->len, ibuf, ilen);
                    p1->len = (uint32_t)nlen;
                    str8(p1)[nlen] = '\0';
                    res = left;
                }
            }
            if (JS_IsUndefined(res)) {
                JSString *out = js_alloc_string(ctx, (int)nlen, 0);
                if (unlikely(!out)) {
                    JS_FreeValue(ctx, left);
                    res = JS_EXCEPTION;
                } else {
                    uint8_t *dst = str8(out);
                    if (p1->len > 0)
                        memcpy(dst, str8(p1), p1->len);
                    memcpy(dst + p1->len, ibuf, ilen);
                    dst[nlen] = '\0';
                    if (likely(JS_REF_COUNT(p1) > 1))
                        --JS_REF_COUNT(p1);
                    else
                        JS_FreeValue(ctx, left);
                    res = JS_MKPTR(JS_TAG_STRING, out);
                }
            }
        } else {
            res = JS_ConcatString(ctx, left, right);
        }
    } else {
        res = JS_ConcatString(ctx, left, right);
    }
    if (unlikely(JS_IsException(res))) {
        state->sp = sp - 2;
        state->pc = pc + 1;
        frame->saved_sp = sp - 2;
        frame->sf.cur_sp = sp - 2;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    sp[-2] = res;
    state->sp = sp - 1;
    state->pc = pc + 1;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 0;
}

static WIN64_HOST_FAST_CODE int win64_empty_str_num_step(JSFrameRegisterState *state,
                                                         JSValue str_val, JSValue num_val)
{
    JSFrame *frame = state->frame;
    JSValue *sp = state->sp;
    JSContext *ctx = frame->bytecode->realm;
    uint8_t *pc = state->pc;
    int ntag = JS_VALUE_GET_TAG(num_val);
    JSString *pe = JS_VALUE_GET_STRING(str_val);
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 1;
    js_frame_begin_c(state);
    sp[-2] = JS_UNDEFINED;
    sp[-1] = JS_UNDEFINED;
    JSValue res;
    if (ntag == JS_TAG_INT) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
        res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(num_val));
#else
        char buf[16];
        int len = (int)i32toa(buf, JS_VALUE_GET_INT(num_val));
        res = js_new_string8_len(ctx, buf, len);
#endif
    } else {
        res = js_dtoa2(ctx, JS_VALUE_GET_FLOAT64(num_val), 10, 0, JS_DTOA_FORMAT_FREE);
    }
    if (likely(JS_REF_COUNT(pe) > 1))
        --JS_REF_COUNT(pe);
    else
        JS_FreeValue(ctx, str_val);
    if (unlikely(JS_IsException(res))) {
        state->sp = sp - 2;
        state->pc = pc + 1;
        frame->saved_sp = sp - 2;
        frame->sf.cur_sp = sp - 2;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    sp[-2] = res;
    state->sp = sp - 1;
    state->pc = pc + 1;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 0;
}

#define FRAME_INLINE SHARED_INLINE
#define LOCAL_STRING_CODE static WIN64_HOST_FAST_CODE
#define JS_FrameLocalRopeModeGet JS_Win64LocalRopeModeGet
#define JS_FrameInterpAddTrampoline win64_string_concat_step
#define qjs_frame_core_js_new_string_rope js_new_string_rope
#include "src/common/string/local-rope-append.inc"
#undef qjs_frame_core_js_new_string_rope
#undef JS_FrameInterpAddTrampoline
#undef JS_FrameLocalRopeModeGet
#undef LOCAL_STRING_CODE
#undef FRAME_INLINE

/* Fast Win64 OP_add slow boundary: handles zero-C-frame empty string identity,
 * in-place local/temp rope append (string and int32), fast "" + num conversions,
 * and direct string/rope concat. */
WIN64_HOST_FAST_CODE int JS_Win64AddSlow(JSFrameRegisterState *state)
{
    JSValue *sp = state->sp;
    int left = JS_VALUE_GET_TAG(sp[-2]);
    int right = JS_VALUE_GET_TAG(sp[-1]);
    if (left == JS_TAG_STRING && JS_VALUE_GET_STRING(sp[-2])->len == 0) {
        if (right == JS_TAG_STRING || right == JS_TAG_STRING_ROPE) {
            JSString *pe = JS_VALUE_GET_STRING(sp[-2]);
            if (likely(JS_REF_COUNT(pe) > 1)) {
                --JS_REF_COUNT(pe);
                sp[-2] = sp[-1];
                sp[-1] = JS_UNDEFINED;
                state->sp = sp - 1;
                state->pc = state->pc + 1;
                return 0;
            }
            return win64_string_concat_step(state);
        }
        if (right == JS_TAG_INT || JS_TAG_IS_FLOAT64(right))
            return win64_empty_str_num_step(state, sp[-2], sp[-1]);
    }
    if (right == JS_TAG_STRING && JS_VALUE_GET_STRING(sp[-1])->len == 0) {
        if (left == JS_TAG_STRING || left == JS_TAG_STRING_ROPE) {
            JSString *pe = JS_VALUE_GET_STRING(sp[-1]);
            if (likely(JS_REF_COUNT(pe) > 1)) {
                --JS_REF_COUNT(pe);
                sp[-1] = JS_UNDEFINED;
                state->sp = sp - 1;
                state->pc = state->pc + 1;
                return 0;
            }
            return win64_string_concat_step(state);
        }
        if (left == JS_TAG_INT || JS_TAG_IS_FLOAT64(left))
            return win64_empty_str_num_step(state, sp[-1], sp[-2]);
    }
    if (left == JS_TAG_STRING_ROPE) {
        JSStringRope *rope = JS_VALUE_GET_STRING_ROPE(sp[-2]);
        if (right == JS_TAG_STRING) {
            if (JS_REF_COUNT(rope) == 1) {
                JSString *part = JS_VALUE_GET_STRING(sp[-1]);
                uint32_t added = part->len;
                if (likely(JS_VALUE_GET_TAG(rope->right) == JS_TAG_STRING && added > 0 &&
                           added <= JS_STRING_ROPE_SHORT_LEN &&
                           rope->len <= JS_STRING_LEN_MAX - added)) {
                    JSString *tail = JS_VALUE_GET_STRING(rope->right);
                    bool wide = part->is_wide_char;
                    if (likely(tail->len <= JS_STRING_ROPE_SHORT_LEN && JS_REF_COUNT(tail) == 1 &&
                               !tail->atom_type && tail->kind == JS_STRING_KIND_NORMAL &&
                               tail->is_wide_char == wide)) {
                        size_t new_len = (size_t)tail->len + added;
                        size_t need = sizeof(*tail) + (new_len << wide) + (size_t)(!wide);
                        JSFrame *frame = state->frame;
                        JSContext *ctx = frame->bytecode->realm;
                        bool can_append = js_malloc_usable_size(ctx, tail) >= need;
                        if (!can_append && ctx->rt->fast_pool_ok &&
                            !ctx->rt->malloc_state.malloc_limit && need <= 256u) {
                            size_t grow_bytes = need <= 128u ? 128u : 256u;
                            frame->saved_sp = sp;
                            frame->sf.cur_sp = sp;
                            frame->sf.cur_pc = state->pc + 1;
                            js_frame_begin_c(state);
                            JSString *grown = win64_try_grow_string(ctx->rt, tail, grow_bytes);
                            if (!FRAME_CHECKPOINT(frame))
                                frame->sf.cur_sp = NULL;
                            js_frame_finish_c(state);
                            if (grown) {
                                tail = grown;
                                rope->right = JS_MKPTR(JS_TAG_STRING, tail);
                                can_append = true;
                            }
                        }
                        if (likely(can_append)) {
                            if (wide) {
                                memcpy(str16(tail) + tail->len, str16(part), (size_t)added * 2);
                            } else {
                                memcpy(str8(tail) + tail->len, str8(part), added);
                                str8(tail)[new_len] = '\0';
                            }
                            tail->len = (uint32_t)new_len;
                            if (unlikely(tail->hash))
                                tail->hash = 0;
                            rope->len += added;
                            rope->is_wide_char |= wide;
                            JSValue consumed = sp[-1];
                            sp[-1] = JS_UNDEFINED;
                            if (likely(JS_REF_COUNT(part) > 1)) {
                                --JS_REF_COUNT(part);
                            } else {
                                frame->saved_sp = sp - 1;
                                frame->sf.cur_sp = sp - 1;
                                frame->sf.cur_pc = state->pc + 1;
                                js_frame_begin_c(state);
                                JS_FreeValue(ctx, consumed);
                                if (!FRAME_CHECKPOINT(frame))
                                    frame->sf.cur_sp = NULL;
                                js_frame_finish_c(state);
                            }
                            state->sp = sp - 1;
                            state->pc = state->pc + 1;
                            return 0;
                        }
                    }
                }
            } else if (JS_REF_COUNT(rope) == 2) {
                JSString *part = JS_VALUE_GET_STRING(sp[-1]);
                if (JS_VALUE_GET_TAG(rope->right) == JS_TAG_STRING && part->len > 0 &&
                    part->len <= JS_STRING_ROPE_SHORT_LEN) {
                    JSString *tail = JS_VALUE_GET_STRING(rope->right);
                    bool wide = part->is_wide_char;
                    if (tail->len <= JS_STRING_ROPE_SHORT_LEN && JS_REF_COUNT(tail) == 1 &&
                        !tail->atom_type && tail->kind == JS_STRING_KIND_NORMAL &&
                        tail->is_wide_char == wide) {
                        size_t new_len = (size_t)tail->len + part->len;
                        size_t need = sizeof(*tail) + (new_len << wide) + (size_t)(!wide);
                        JSContext *ctx = state->frame->bytecode->realm;
                        if (need <= 256u && ctx->rt->fast_pool_ok &&
                            !ctx->rt->malloc_state.malloc_limit &&
                            js_malloc_usable_size(ctx, tail) < need) {
                            size_t grow_bytes = need <= 128u ? 128u : 256u;
                            JSString *grown = win64_try_grow_string(ctx->rt, tail, grow_bytes);
                            if (grown)
                                rope->right = JS_MKPTR(JS_TAG_STRING, grown);
                        }
                    }
                }
                int ret = JS_FrameLocalRopeAppendStep(state);
                if (ret == 0 && state->frame && !FRAME_CHECKPOINT(state->frame))
                    state->frame->sf.cur_sp = NULL;
                return ret;
            }
            return win64_string_concat_step(state);
        }
        if (right == JS_TAG_INT) {
            if (JS_REF_COUNT(rope) == 1 && JS_VALUE_GET_TAG(rope->right) == JS_TAG_STRING) {
                char ibuf[16];
                uint32_t added = (uint32_t)i32toa(ibuf, JS_VALUE_GET_INT(sp[-1]));
                JSString *tail = JS_VALUE_GET_STRING(rope->right);
                if (likely(rope->len <= JS_STRING_LEN_MAX - added &&
                           tail->len <= JS_STRING_ROPE_SHORT_LEN && JS_REF_COUNT(tail) == 1 &&
                           !tail->atom_type && tail->kind == JS_STRING_KIND_NORMAL &&
                           !tail->is_wide_char)) {
                    size_t new_len = (size_t)tail->len + added;
                    size_t need = sizeof(*tail) + new_len + 1u;
                    JSFrame *frame = state->frame;
                    JSContext *ctx = frame->bytecode->realm;
                    bool can_append = js_malloc_usable_size(ctx, tail) >= need;
                    if (!can_append && ctx->rt->fast_pool_ok &&
                        !ctx->rt->malloc_state.malloc_limit && need <= 256u) {
                        size_t grow_bytes = need <= 128u ? 128u : 256u;
                        frame->saved_sp = sp;
                        frame->sf.cur_sp = sp;
                        frame->sf.cur_pc = state->pc + 1;
                        js_frame_begin_c(state);
                        JSString *grown = win64_try_grow_string(ctx->rt, tail, grow_bytes);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        if (grown) {
                            tail = grown;
                            rope->right = JS_MKPTR(JS_TAG_STRING, tail);
                            can_append = true;
                        }
                    }
                    if (likely(can_append)) {
                        memcpy(str8(tail) + tail->len, ibuf, added);
                        tail->len = (uint32_t)new_len;
                        str8(tail)[new_len] = '\0';
                        if (unlikely(tail->hash))
                            tail->hash = 0;
                        rope->len += added;
                        sp[-1] = JS_UNDEFINED;
                        state->sp = sp - 1;
                        state->pc = state->pc + 1;
                        return 0;
                    }
                }
            }
            return win64_string_concat_step(state);
        }
        if (right == JS_TAG_STRING_ROPE)
            return win64_string_concat_step(state);
    }
    if ((left == JS_TAG_STRING &&
         (right == JS_TAG_STRING || right == JS_TAG_STRING_ROPE || right == JS_TAG_INT)) ||
        (left == JS_TAG_INT && (right == JS_TAG_STRING || right == JS_TAG_STRING_ROPE))) {
        return win64_string_concat_step(state);
    }
    return JS_FrameInterpBig_add(state);
}

/* Fast Win64 OP_add_loc string/rope boundary: zero-allocation in-place append
 * on unaliased flat strings and rope tails, returning 2 for fast PC/SP resume. */
WIN64_HOST_FAST_CODE int JS_Win64AddLocalString(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSValue *pv = &frame->sf.var_buf[pc[1]];
    JSValue op1 = sp[-1];
    int ltag = JS_VALUE_GET_TAG(*pv);
    int rtag = JS_VALUE_GET_TAG(op1);

    if (ltag == JS_TAG_STRING_ROPE && rtag == JS_TAG_STRING) {
        JSString *part = JS_VALUE_GET_STRING(op1);
        uint32_t added = part->len;
        if (unlikely(added == 0)) {
            sp[-1] = JS_UNDEFINED;
            if (likely(JS_REF_COUNT(part) > 1)) {
                --JS_REF_COUNT(part);
            } else {
                frame->saved_sp = sp - 1;
                frame->sf.cur_sp = sp - 1;
                frame->sf.cur_pc = pc + 2;
                js_frame_begin_c(state);
                JS_FreeValue(ctx, op1);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
            }
            state->sp = sp - 1;
            state->pc = pc + 2;
            return 2;
        }
        JSStringRope *rope = JS_VALUE_GET_STRING_ROPE(*pv);
        if (likely(JS_REF_COUNT(rope) == 1 && JS_VALUE_GET_TAG(rope->right) == JS_TAG_STRING &&
                   added <= JS_STRING_ROPE_SHORT_LEN && rope->len <= JS_STRING_LEN_MAX - added)) {
            JSString *tail = JS_VALUE_GET_STRING(rope->right);
            bool wide = part->is_wide_char;
            size_t new_len = (size_t)tail->len + added;
            if (likely(tail->len <= JS_STRING_ROPE_SHORT_LEN && JS_REF_COUNT(tail) == 1 &&
                       !tail->atom_type && tail->kind == JS_STRING_KIND_NORMAL &&
                       tail->is_wide_char == wide)) {
                size_t need = sizeof(*tail) + (new_len << wide) + (size_t)(!wide);
                bool can_append = js_malloc_usable_size(ctx, tail) >= need;
                if (!can_append) {
                    size_t cap_len = (size_t)JS_STRING_ROPE_SHORT_LEN + added;
                    size_t grow_len = new_len < 64u ? 64u : new_len * 2u;
                    if (grow_len > cap_len)
                        grow_len = cap_len;
                    if (grow_len < new_len)
                        grow_len = new_len;
                    size_t grow_bytes = sizeof(*tail) + (grow_len << wide) + (size_t)(!wide);
                    frame->saved_sp = sp;
                    frame->sf.cur_sp = sp;
                    frame->sf.cur_pc = pc + 2;
                    js_frame_begin_c(state);
                    JSString *grown = win64_try_grow_string(ctx->rt, tail, grow_bytes);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    if (grown) {
                        tail = grown;
                        rope->right = JS_MKPTR(JS_TAG_STRING, tail);
                        can_append = true;
                    }
                }
                if (likely(can_append)) {
                    if (wide) {
                        memcpy(str16(tail) + tail->len, str16(part), (size_t)added * 2);
                    } else {
                        memcpy(str8(tail) + tail->len, str8(part), added);
                        str8(tail)[new_len] = '\0';
                    }
                    tail->len = (uint32_t)new_len;
                    if (unlikely(tail->hash))
                        tail->hash = 0;
                    rope->len += added;
                    rope->is_wide_char |= wide;
                    sp[-1] = JS_UNDEFINED;
                    if (likely(JS_REF_COUNT(part) > 1)) {
                        --JS_REF_COUNT(part);
                    } else {
                        frame->saved_sp = sp - 1;
                        frame->sf.cur_sp = sp - 1;
                        frame->sf.cur_pc = pc + 2;
                        js_frame_begin_c(state);
                        JS_FreeValue(ctx, op1);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                    }
                    state->sp = sp - 1;
                    state->pc = pc + 2;
                    return 2;
                }
            }
        }
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 2;
        js_frame_begin_c(state);
        sp[-1] = JS_UNDEFINED;
        if (unlikely(js_frame_append_local_rope(ctx, pv, op1) < 0)) {
            state->sp = sp - 1;
            state->pc = pc + 2;
            frame->saved_sp = sp - 1;
            frame->sf.cur_sp = sp - 1;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        state->sp = sp - 1;
        state->pc = pc + 2;
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }

    if (ltag == JS_TAG_STRING && rtag == JS_TAG_STRING) {
        JSString *p1 = JS_VALUE_GET_STRING(*pv);
        JSString *p2 = JS_VALUE_GET_STRING(op1);
        if (unlikely(p2->len == 0)) {
            sp[-1] = JS_UNDEFINED;
            if (likely(JS_REF_COUNT(p2) > 1)) {
                --JS_REF_COUNT(p2);
            } else {
                frame->saved_sp = sp - 1;
                frame->sf.cur_sp = sp - 1;
                frame->sf.cur_pc = pc + 2;
                js_frame_begin_c(state);
                JS_FreeValue(ctx, op1);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
            }
            state->sp = sp - 1;
            state->pc = pc + 2;
            return 2;
        }
        bool wide = p1->is_wide_char;
        if (likely(JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL &&
                   wide == p2->is_wide_char && p1->len <= JS_STRING_LEN_MAX - p2->len)) {
            size_t new_len = (size_t)p1->len + (size_t)p2->len;
            size_t need = sizeof(*p1) + (new_len << wide) + (size_t)(!wide);
            bool can_append = js_malloc_usable_size(ctx, p1) >= need;
            if (!can_append && new_len <= JS_STRING_ROPE_SHORT2_LEN) {
                size_t grow_len = new_len < 64u ? 64u : new_len * 2u;
                if (grow_len > JS_STRING_ROPE_SHORT2_LEN)
                    grow_len = JS_STRING_ROPE_SHORT2_LEN;
                if (grow_len < new_len)
                    grow_len = new_len;
                size_t grow_bytes = sizeof(*p1) + (grow_len << wide) + (size_t)(!wide);
                frame->saved_sp = sp;
                frame->sf.cur_sp = sp;
                frame->sf.cur_pc = pc + 2;
                js_frame_begin_c(state);
                JSString *grown = win64_try_grow_string(ctx->rt, p1, grow_bytes);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                if (grown) {
                    p1 = grown;
                    *pv = JS_MKPTR(JS_TAG_STRING, p1);
                    can_append = true;
                }
            }
            if (likely(can_append)) {
                if (wide) {
                    memcpy(str16(p1) + p1->len, str16(p2), (size_t)p2->len << 1);
                    p1->len += p2->len;
                } else {
                    memcpy(str8(p1) + p1->len, str8(p2), p2->len);
                    p1->len += p2->len;
                    str8(p1)[p1->len] = '\0';
                }
                if (unlikely(p1->hash))
                    p1->hash = 0;
                sp[-1] = JS_UNDEFINED;
                if (likely(JS_REF_COUNT(p2) > 1)) {
                    --JS_REF_COUNT(p2);
                } else {
                    frame->saved_sp = sp - 1;
                    frame->sf.cur_sp = sp - 1;
                    frame->sf.cur_pc = pc + 2;
                    js_frame_begin_c(state);
                    JS_FreeValue(ctx, op1);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                }
                state->sp = sp - 1;
                state->pc = pc + 2;
                return 2;
            }
        }
    }

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 2;
    js_frame_begin_c(state);
    sp[-1] = JS_UNDEFINED;
    JSValue res = JS_ConcatString(ctx, js_dup(*pv), op1);
    if (unlikely(JS_IsException(res))) {
        state->sp = sp - 1;
        state->pc = pc + 2;
        frame->saved_sp = sp - 1;
        frame->sf.cur_sp = sp - 1;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    set_value(ctx, pv, res);
    state->sp = sp - 1;
    state->pc = pc + 2;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

static _Atomic unsigned char win64_str_index_policy;
static _Atomic unsigned char win64_array_iter_policy;

static SHARED_INLINE unsigned char win64_str_index_mode(void)
{
    unsigned char mode = atomic_load_explicit(&win64_str_index_policy, memory_order_relaxed);
    if (unlikely(!mode)) {
        unsigned char desired = getenv("QJS_DISABLE_FRAME_STRING_INDEX") ? 2 : 1;
        atomic_compare_exchange_strong_explicit(&win64_str_index_policy, &mode, desired,
                                                memory_order_relaxed, memory_order_relaxed);
        if (!mode)
            mode = desired;
    }
    return mode;
}

static SHARED_INLINE unsigned char win64_array_iter_mode(void)
{
    unsigned char mode = atomic_load_explicit(&win64_array_iter_policy, memory_order_relaxed);
    if (unlikely(!mode)) {
        unsigned char desired = getenv("QJS_DISABLE_FRAME_ARRAY_ITERATOR") ? 2 : 1;
        atomic_compare_exchange_strong_explicit(&win64_array_iter_policy, &mode, desired,
                                                memory_order_relaxed, memory_order_relaxed);
        if (!mode)
            mode = desired;
    }
    return mode;
}

/* Fast Win64 OP_get_array_el / OP_get_array_el2 on JS_TAG_STRING using the
 * bounded 256-entry single-char cache, returning 2 for fast PC/SP resume. */
WIN64_HOST_FAST_CODE int JS_Win64StringIndexStep(JSFrameRegisterState *state)
{
    if (unlikely(win64_str_index_mode() != 1))
        return JS_FrameInterpSlow(state);
    JSFrame *frame = state->frame;
    JSStackFrame *sf = &frame->sf;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc;
    unsigned op = *pc;
    if (unlikely((op != OP_get_array_el && op != OP_get_array_el2) ||
                 JS_VALUE_GET_TAG(sp[-2]) != JS_TAG_STRING ||
                 JS_VALUE_GET_TAG(sp[-1]) != JS_TAG_INT))
        return JS_FrameInterpSlow(state);
    JSString *str = JS_VALUE_GET_STRING(sp[-2]);
    uint32_t idx = (uint32_t)JS_VALUE_GET_INT(sp[-1]);
    if (unlikely(idx >= str->len))
        return JS_FrameInterpSlow(state);
    JSContext *ctx = frame->bytecode->realm;
    uint8_t *next_pc = pc + 1;
    frame->saved_sp = sp;
    sf->cur_sp = sp;
    sf->cur_pc = next_pc;
    js_frame_begin_c(state);
    JSValue val = JS_FrameSmallCharNew(ctx, (uint16_t)string_get(str, (int)idx));
    if (unlikely(JS_IsException(val))) {
        state->pc = next_pc;
        state->sp = sp;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    if (op == OP_get_array_el) {
        JSValue consumed = sp[-2];
        sp[-2] = val;
        sp[-1] = JS_UNDEFINED;
        sp--;
        state->sp = sp;
        state->pc = next_pc;
        frame->saved_sp = sp;
        sf->cur_sp = sp;
        sf->cur_pc = next_pc;
        if (likely(JS_REF_COUNT(str) > 1))
            --JS_REF_COUNT(str);
        else
            JS_FreeValue(ctx, consumed);
    } else {
        sp[-1] = val;
        state->sp = sp;
        state->pc = next_pc;
        frame->saved_sp = sp;
        sf->cur_sp = sp;
        sf->cur_pc = next_pc;
    }
    if (!FRAME_CHECKPOINT(frame))
        sf->cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

static WIN64_HOST_COLD_CODE int win64_for_of_next_bytecode(JSFrameRegisterState *state,
                                                           JSFrame *frame, JSContext *ctx,
                                                           uint8_t *pc, JSValue *sp, int offset,
                                                           JSObject *method)
{
    JSRuntime *rt = state->rt;
    JSFunctionBytecode *tb = method->u.func.function_bytecode;
    if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
               !tb->is_derived_class_constructor && ctx->interrupt_counter > 2 && !rt->dump_flags &&
               js_frame_shared_enabled(rt) && !(FRAME_SHARED_BITS(rt) & 8) &&
               FRAME_STATE(rt) == 1 && FRAME_REGISTER_STATE(rt) == 1 &&
               !js_check_stack_overflow(rt, 4096))) {
        if (unlikely(!FRAME_KIND(tb)) && !js_frame_win64_admit(tb))
            FRAME_KIND(tb) = 2;
        if (likely(FRAME_SUPPORTED(tb))) {
            JSFrameSegment *segment = state->segment;
            JSFrameSharedAnchor anchor, **slot = js_frame_shared_slot();
            unsigned char active;
            uint8_t *npc = pc + 2;
            frame->saved_sp = sp;
            frame->sf.cur_sp = sp;
            frame->sf.cur_pc = npc;
            js_frame_begin_c(state);
            state->pc = npc;
            state->sp = sp;
            anchor.prev = *slot;
            anchor.state = state;
            anchor.kind = 0;
            active = FRAME_SHARED_ACTIVE(rt);
            FRAME_SHARED_BITS(rt) |= 4;
            *slot = &anchor;
            JSValue res =
                js_frame_run_shared(ctx, sp[offset + 1], sp[offset], 0, NULL, 0, tb, &anchor);
            *slot = anchor.prev;
            FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
            if (unlikely(JS_IsException(res))) {
                JSValue old_it = sp[offset];
                sp[offset] = JS_UNDEFINED;
                JS_FreeValue(ctx, old_it);
                state->pc = npc;
                state->sp = sp;
                frame->saved_sp = sp;
                frame->sf.cur_pc = npc;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            if (unlikely(!JS_IsObject(res))) {
                JS_FreeValue(ctx, res);
                JSValue old_it = sp[offset];
                sp[offset] = JS_UNDEFINED;
                JS_FreeValue(ctx, old_it);
                JS_ThrowTypeError(ctx, "iterator must return an object");
                state->pc = npc;
                state->sp = sp;
                frame->saved_sp = sp;
                frame->sf.cur_pc = npc;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            JSObject *ro = JS_VALUE_GET_OBJ(res);
            int done = -1;
            if (likely(ro->class_id == JS_CLASS_OBJECT && !ro->is_exotic)) {
                JSProperty *dp = NULL;
                JSShapeProperty *dsp = find_own_property(&dp, ro, JS_ATOM_done);
                if (likely(dsp && !(dsp->flags & JS_PROP_TMASK))) {
                    JSValue dv = dp->u.value;
                    int dtag = JS_VALUE_GET_TAG(dv);
                    if (likely(dtag == JS_TAG_BOOL))
                        done = JS_VALUE_GET_BOOL(dv);
                    else if (dtag == JS_TAG_INT)
                        done = JS_VALUE_GET_INT(dv) != 0;
                    else if (dtag == JS_TAG_UNDEFINED || dtag == JS_TAG_NULL)
                        done = 0;
                    else
                        done = JS_ToBool(ctx, dv);
                }
            }
            if (unlikely(done < 0)) {
                JSValue dv = JS_GetProperty(ctx, res, JS_ATOM_done);
                if (unlikely(JS_IsException(dv))) {
                    JS_FreeValue(ctx, res);
                    JSValue old_it = sp[offset];
                    sp[offset] = JS_UNDEFINED;
                    JS_FreeValue(ctx, old_it);
                    state->pc = npc;
                    state->sp = sp;
                    frame->saved_sp = sp;
                    frame->sf.cur_pc = npc;
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                done = JS_ToBoolFree(ctx, dv);
            }
            JSValue val = JS_UNDEFINED;
            if (!done) {
                bool got_val = false;
                if (likely(ro->class_id == JS_CLASS_OBJECT && !ro->is_exotic)) {
                    JSProperty *vp = NULL;
                    JSShapeProperty *vsp = find_own_property(&vp, ro, JS_ATOM_value);
                    if (likely(vsp && !(vsp->flags & JS_PROP_TMASK))) {
                        if (likely(JS_REF_COUNT(ro) == 1)) {
                            val = vp->u.value;
                            vp->u.value = JS_UNDEFINED;
                        } else {
                            val = js_dup(vp->u.value);
                        }
                        got_val = true;
                    }
                }
                if (unlikely(!got_val)) {
                    val = JS_GetProperty(ctx, res, JS_ATOM_value);
                    if (unlikely(JS_IsException(val))) {
                        JS_FreeValue(ctx, res);
                        JSValue old_it = sp[offset];
                        sp[offset] = JS_UNDEFINED;
                        JS_FreeValue(ctx, old_it);
                        state->pc = npc;
                        state->sp = sp;
                        frame->saved_sp = sp;
                        frame->sf.cur_pc = npc;
                        state->exception_pending = true;
                        js_frame_finish_c(state);
                        return JS_FrameInterpSlow(state);
                    }
                }
                JS_FreeValue(ctx, res);
            } else {
                JS_FreeValue(ctx, res);
                JSValue old_it = sp[offset];
                sp[offset] = JS_UNDEFINED;
                JS_FreeValue(ctx, old_it);
            }
            sp[0] = val;
            sp[1] = js_bool(done);
            sp += 2;
            if (unlikely(state->frame != frame || state->segment != segment)) {
                state->pc = npc;
                state->sp = sp;
                frame->saved_sp = sp;
                frame->sf.cur_pc = npc;
                if (state->frame && !FRAME_CHECKPOINT(state->frame))
                    state->frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 0;
            }
            if (npc[0] == OP_if_false8 && ctx->interrupt_counter > 1) {
                sp -= 1;
                ctx->interrupt_counter--;
                npc = !done ? (npc + 1 + (int8_t)npc[1]) : (npc + 2);
            } else if (npc[0] == OP_if_true8 && ctx->interrupt_counter > 1) {
                sp -= 1;
                ctx->interrupt_counter--;
                npc = done ? (npc + 1 + (int8_t)npc[1]) : (npc + 2);
            } else if (npc[0] == OP_drop) {
                sp -= 1;
                npc += 1;
            }
            state->pc = npc;
            state->sp = sp;
            frame->saved_sp = sp;
            frame->sf.cur_pc = npc;
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 2;
        }
    }
    return JS_FrameInterpSlow(state);
}

/* Fast Win64 OP_for_of_next: dense ArrayIterator (zero C-call + branch fusion)
 * and native C iterator_next (with shared anchor + branch fusion). */
WIN64_HOST_FAST_CODE int JS_Win64ForOfNext(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    if (unlikely(state->exception_pending || !frame || FRAME_CHECKPOINT(frame)))
        return JS_FrameInterpSlow(state);
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    int offset = -3 - (int)pc[1];
    if (likely(JS_IsObject(sp[offset]) && JS_IsObject(sp[offset + 1]))) {
        JSObject *it_obj = JS_VALUE_GET_OBJ(sp[offset]);
        JSObject *method = JS_VALUE_GET_OBJ(sp[offset + 1]);
        JSContext *ctx = frame->bytecode->realm;
        if (it_obj->class_id == JS_CLASS_ARRAY_ITERATOR &&
            method->class_id == JS_CLASS_C_FUNCTION &&
            method->u.cfunc.cproto == JS_CFUNC_iterator_next &&
            method->u.cfunc.c_function.iterator_next == js_array_iterator_next &&
            win64_array_iter_mode() == 1) {
            JSArrayIteratorData *it = it_obj->u.array_iterator_data;
            if (likely(it && it->kind == JS_ITERATOR_KIND_VALUE && JS_IsObject(it->obj))) {
                JSObject *arr = JS_VALUE_GET_OBJ(it->obj);
                if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array &&
                           arr->shape->prop_count >= 1)) {
                    JSShapeProperty *first = get_shape_prop(arr->shape);
                    if (likely(first->atom == JS_ATOM_length && !(first->flags & JS_PROP_TMASK) &&
                               (first->flags & JS_PROP_LENGTH))) {
                        JSValue len_val = arr->prop[0].u.value;
                        if (likely(JS_VALUE_GET_TAG(len_val) == JS_TAG_INT &&
                                   JS_VALUE_GET_INT(len_val) >= 0)) {
                            uint32_t idx = it->idx;
                            uint32_t alen = (uint32_t)JS_VALUE_GET_INT(len_val);
                            if (likely(idx < alen && idx < arr->u.array.count)) {
                                uint8_t *npc = pc + 2;
                                it->idx = idx + 1;
                                sp[0] = js_dup(arr->u.array.u.values[idx]);
                                sp[1] = JS_FALSE;
                                sp += 2;
                                if (npc[0] == OP_drop) {
                                    sp -= 1;
                                    npc += 1;
                                } else if (npc[0] == OP_if_true8 && ctx->interrupt_counter > 1) {
                                    sp -= 1;
                                    ctx->interrupt_counter--;
                                    npc += 2;
                                } else if (npc[0] == OP_if_false8 && ctx->interrupt_counter > 1) {
                                    sp -= 1;
                                    ctx->interrupt_counter--;
                                    npc = npc + 1 + (int8_t)npc[1];
                                }
                                state->pc = npc;
                                state->sp = sp;
                                frame->saved_sp = sp;
                                frame->sf.cur_pc = npc;
                                frame->sf.cur_sp = NULL;
                                return 2;
                            }
                            if (idx >= alen) {
                                uint8_t *npc = pc + 2;
                                JSValue old_arr = it->obj;
                                it->obj = JS_UNDEFINED;
                                frame->saved_sp = sp;
                                frame->sf.cur_sp = sp;
                                frame->sf.cur_pc = npc;
                                js_frame_begin_c(state);
                                JS_FreeValue(ctx, old_arr);
                                JSValue old_it = sp[offset];
                                JSValue old_m = sp[offset + 1];
                                sp[offset] = JS_UNDEFINED;
                                sp[offset + 1] = JS_UNDEFINED;
                                sp[0] = JS_UNDEFINED;
                                sp[1] = JS_TRUE;
                                sp += 2;
                                if (npc[0] == OP_if_true8 && ctx->interrupt_counter > 1) {
                                    sp -= 1;
                                    ctx->interrupt_counter--;
                                    npc = npc + 1 + (int8_t)npc[1];
                                } else if (npc[0] == OP_drop) {
                                    sp -= 1;
                                    npc += 1;
                                }
                                state->pc = npc;
                                state->sp = sp;
                                frame->saved_sp = sp;
                                frame->sf.cur_sp = sp;
                                frame->sf.cur_pc = npc;
                                JS_FreeValue(ctx, old_it);
                                JS_FreeValue(ctx, old_m);
                                if (!FRAME_CHECKPOINT(frame))
                                    frame->sf.cur_sp = NULL;
                                js_frame_finish_c(state);
                                return 2;
                            }
                        }
                    }
                }
            }
        } else if (method->class_id == JS_CLASS_C_FUNCTION &&
                   method->u.cfunc.cproto == JS_CFUNC_iterator_next) {
            JSRuntime *rt = state->rt;
            JSFrameSegment *segment = state->segment;
            JSFrameSharedAnchor anchor, **slot = NULL;
            unsigned char active = 0;
            bool pushed = false;
            uint8_t *npc = pc + 2;
            frame->saved_sp = sp;
            frame->sf.cur_sp = sp;
            frame->sf.cur_pc = npc;
            js_frame_begin_c(state);
            if (js_frame_shared_enabled(rt) && !(FRAME_SHARED_BITS(rt) & 8)) {
                state->pc = npc;
                state->sp = sp;
                slot = js_frame_shared_slot();
                anchor.prev = *slot;
                anchor.state = state;
                anchor.kind = 0;
                active = FRAME_SHARED_ACTIVE(rt);
                FRAME_SHARED_BITS(rt) |= 4;
                *slot = &anchor;
                pushed = true;
            }
            int rc = js_for_of_next(ctx, sp, offset);
            if (pushed) {
                *slot = anchor.prev;
                FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
            }
            if (unlikely(rc < 0)) {
                state->pc = npc;
                state->sp = sp;
                frame->saved_sp = sp;
                frame->sf.cur_pc = npc;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            sp += 2;
            if (unlikely(state->frame != frame || state->segment != segment)) {
                state->pc = npc;
                state->sp = sp;
                frame->saved_sp = sp;
                frame->sf.cur_pc = npc;
                if (state->frame && !FRAME_CHECKPOINT(state->frame))
                    state->frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 0;
            }
            if (npc[0] == OP_if_false8 && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_BOOL &&
                ctx->interrupt_counter > 1) {
                int done = JS_VALUE_GET_BOOL(sp[-1]);
                sp -= 1;
                ctx->interrupt_counter--;
                if (!done)
                    npc = npc + 1 + (int8_t)npc[1];
                else
                    npc += 2;
            }
            state->pc = npc;
            state->sp = sp;
            frame->saved_sp = sp;
            frame->sf.cur_pc = npc;
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 2;
        } else if (method->class_id == JS_CLASS_BYTECODE_FUNCTION) {
            return win64_for_of_next_bytecode(state, frame, ctx, pc, sp, offset, method);
        }
    }
    return JS_FrameInterpSlow(state);
}

/* Fast Win64 OP_array_from: direct JS_NewArrayFrom with fast PC/SP resume. */
WIN64_HOST_FAST_CODE int JS_Win64ArrayFrom(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    uint16_t argc = get_u16(pc + 1);
    JSValue *sp = state->sp;
    JSValue *tab = sp - argc;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    uint8_t *next_pc = pc + 3;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
    JSValue arr = JS_NewArrayFrom(ctx, argc, tab);
    if (unlikely(JS_IsException(arr))) {
        state->pc = next_pc;
        state->sp = tab;
        frame->saved_sp = tab;
        frame->sf.cur_sp = tab;
        frame->sf.cur_pc = next_pc;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    if (argc == 0 &&
        next_pc + 2 <= frame->bytecode->byte_code_buf + frame->bytecode->byte_code_len &&
        next_pc[0] == OP_push_0 && next_pc[1] == OP_for_of_next) {
        JSObject *ao = JS_VALUE_GET_OBJ(arr);
        if (ao->fast_array && ao->u.array.u1.size == 0) {
            if (expand_fast_array(ctx, ao, 4) < 0) {
                JS_FreeValue(ctx, arr);
                state->pc = next_pc;
                state->sp = tab;
                frame->saved_sp = tab;
                frame->sf.cur_sp = tab;
                frame->sf.cur_pc = next_pc;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            ao->u.array.count = 0;
        }
    }
    tab[0] = arr;
    state->pc = next_pc;
    state->sp = tab + 1;
    frame->saved_sp = tab + 1;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

#include "src/common/kernel/literal-field-scan.h"

typedef struct Win64ObjReserveHint {
    uintptr_t pc_tag;
    uint32_t bc_len;
    uint32_t first_u32;
    uint8_t reserve;
} Win64ObjReserveHint;

QJS_FAST_TLS_ARRAY(Win64ObjReserveHint, win64_obj_reserve_cache, 128, 3072)

static SHARED_INLINE JSValue win64_new_reserved_object(JSContext *ctx, JSObject *proto,
                                                       unsigned reserve)
{
    JSRuntime *rt = ctx->rt;
    uint32_t hash = shape_initial_hash(proto) ^ hash32(reserve);
    uint32_t bucket = hash >> (32 - rt->shape_hash_bits);
    for (JSShape *sh = rt->shape_hash[bucket]; sh != NULL; sh = sh->shape_hash_next) {
        if (sh->hash == hash && sh->proto == proto && sh->prop_count == 0 &&
            sh->prop_size == (int)reserve && sh->prop_hash_mask == reserve - 1) {
            return JS_NewObjectFromShape(ctx, js_dup_shape(sh), JS_CLASS_OBJECT, NULL);
        }
    }
    if (2 * (rt->shape_hash_count + 1) > rt->shape_hash_size)
        resize_shape_hash(rt, rt->shape_hash_bits + 1);
    JSShape *sh = js_new_shape_nohash(ctx, proto, (int)reserve, (int)reserve);
    if (unlikely(!sh))
        return JS_EXCEPTION;
    sh->hash = hash;
    sh->is_hashed = true;
    js_shape_hash_link(rt, sh);
    return JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, NULL);
}

/* Fast Win64 OP_object: pre-reserves 2/4/8/16 slots (4 and 8 co-allocated
 * inline inside JSObject) using bounded expression-aware literal scanning. */
WIN64_HOST_FAST_CODE int JS_Win64Object(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    uint8_t *next_pc = pc + 1;
    uint32_t bc_len = (uint32_t)frame->bytecode->byte_code_len;
    const uint8_t *end = frame->bytecode->byte_code_buf + bc_len;
    uint32_t first_u32 = (end - next_pc >= 4) ? get_u32(next_pc) : 0;
    uint32_t hidx = (uint32_t)((((uintptr_t)pc >> 2) ^ ((uintptr_t)pc >> 9)) & 127u);
    Win64ObjReserveHint *hint = &win64_obj_reserve_cache_tls_ptr()[hidx];
    unsigned reserve;
    if (likely(hint->pc_tag == (uintptr_t)pc && hint->bc_len == bc_len &&
               hint->first_u32 == first_u32)) {
        reserve = hint->reserve;
    } else {
        unsigned fields = qjs_scan_literal_fields(next_pc, end);
        reserve = fields <= JS_PROP_INITIAL_SIZE ? JS_PROP_INITIAL_SIZE
                                                 : (fields <= 4 ? 4u : (fields <= 8 ? 8u : 16u));
        hint->pc_tag = (uintptr_t)pc;
        hint->bc_len = bc_len;
        hint->first_u32 = first_u32;
        hint->reserve = (uint8_t)reserve;
    }
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
    JSValue obj;
    if (likely(JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]))) {
        JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
        if (reserve > JS_PROP_INITIAL_SIZE) {
            obj = win64_new_reserved_object(ctx, proto, reserve);
        } else {
            JSShape *sh = find_hashed_shape_proto(rt, proto);
            sh = sh ? js_dup_shape(sh) : js_new_shape(ctx, proto);
            obj = unlikely(!sh) ? JS_EXCEPTION
                                : JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, NULL);
        }
    } else {
        obj = JS_NewObject(ctx);
    }
    if (unlikely(JS_IsException(obj))) {
        state->pc = next_pc;
        state->sp = sp;
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = next_pc;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    sp[0] = obj;
    state->pc = next_pc;
    state->sp = sp + 1;
    frame->saved_sp = sp + 1;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

/* Fast Win64 OP_define_field: O(1) inline Property IC transition hit (zero C
 * frame boundary, zero hash lookup), falling through to js_property_ic_define
 * or direct hashed-shape transition when Property IC is off. */
WIN64_HOST_FAST_CODE int JS_Win64DefineField(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSAtom atom = get_u32(pc + 1);
    uint8_t *next_pc = pc + 5;
    if (likely(JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(sp[-2]);
        JSShape *sh = p->shape;
#ifdef QJS_PROPERTY_IC
        JSPropertyIC *ic = frame->bytecode->property_ic;
        if (likely(js_property_ic_is_ptr(ic))) {
            uint32_t pos = (uint32_t)(pc - frame->bytecode->byte_code_buf) >> 2;
            JSPropertyICSite *site = pos < ic->map_count ? ic->map[pos] : NULL;
            if (likely(site && !site->megamorphic && site->count > 0)) {
                JSPropertyICWay *way = &site->primary;
                if (likely(way->shape == sh && way->kind == JS_IC_TRANSITION &&
                           rt->property_ic_epoch && way->epoch == rt->property_ic_epoch &&
                           p->class_id == JS_CLASS_OBJECT && p->extensible && !p->is_exotic &&
                           !p->is_prototype)) {
                    p->prop[way->slot].u.value = sp[-1];
                    sp[-1] = JS_UNDEFINED;
                    p->shape = js_dup_shape(way->transition);
                    js_free_shape(rt, sh);
                    state->pc = next_pc;
                    state->sp = sp - 1;
                    frame->saved_sp = sp - 1;
                    frame->sf.cur_pc = next_pc;
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    return 2;
                }
            }
        } else if (rt->property_ic_mode != 1 || ic == JS_IC_DISABLED)
#endif
        {
            if (likely(p->class_id == JS_CLASS_OBJECT && !p->is_exotic && p->extensible &&
                       !p->is_prototype && sh->is_hashed && !sh->deleted_prop_count &&
                       !__JS_AtomIsTaggedInt(atom))) {
                /* Hashed shapes never contain duplicate atoms, so a hit proves atom is new. */
                JSShape *next_sh = find_hashed_shape_prop(rt, sh, atom, JS_PROP_C_W_E);
                if (likely(next_sh != NULL)) {
                    uint32_t cap = qjs_inline_property_current(p)
                                       ? qjs_inline_property_header(p)->property_capacity
                                       : (uint32_t)sh->prop_size;
                    if (likely((uint32_t)next_sh->prop_size <= cap)) {
                        p->prop[sh->prop_count].u.value = sp[-1];
                        sp[-1] = JS_UNDEFINED;
                        p->shape = js_dup_shape(next_sh);
                        js_free_shape(rt, sh);
                        state->pc = next_pc;
                        state->sp = sp - 1;
                        frame->saved_sp = sp - 1;
                        frame->sf.cur_pc = next_pc;
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        return 2;
                    }
                }
            }
        }
    }
    JSValue val = sp[-1];
    sp[-1] = JS_UNDEFINED;
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    frame->sf.cur_sp = sp - 1;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
#ifdef QJS_PROPERTY_IC
    int ret = (rt->property_ic_mode == 1 && frame->bytecode->property_ic != JS_IC_DISABLED)
                  ? js_property_ic_define(ctx, frame->bytecode, pc, sp[-2], atom, val)
                  : JS_DefinePropertyValue(ctx, sp[-2], atom, val, JS_PROP_C_W_E | JS_PROP_THROW);
#else
    int ret = JS_DefinePropertyValue(ctx, sp[-2], atom, val, JS_PROP_C_W_E | JS_PROP_THROW);
#endif
    if (unlikely(ret < 0)) {
        state->pc = next_pc;
        state->sp = sp - 1;
        frame->saved_sp = sp - 1;
        frame->sf.cur_sp = sp - 1;
        frame->sf.cur_pc = next_pc;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    state->pc = next_pc;
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

/* Fast Win64 OP_get_private_field: zero-C-frame TLS shape-slot cache lookup,
 * returning 2 for fast PC/SP resume and declining to JS_FrameInterpSlow on miss/error. */
WIN64_HOST_FAST_CODE int JS_Win64GetPrivateField(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue obj = sp[-2];
    JSValue name = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSAtom prop = js_symbol_to_atom(ctx, name);
        JSValue val;
        if (likely(qjs_priv_field_get_fast(ctx, p, prop, &val))) {
            uint8_t *next_pc = pc + 1;
            JSAtomStruct *sym = (JSAtomStruct *)JS_VALUE_GET_PTR(name);
            sp[-2] = val;
            sp[-1] = JS_UNDEFINED;
            state->pc = next_pc;
            state->sp = sp - 1;
            frame->saved_sp = sp - 1;
            frame->sf.cur_pc = next_pc;
            if (likely(JS_REF_COUNT(p) > 1 && JS_REF_COUNT(sym) > 1)) {
                --JS_REF_COUNT(p);
                --JS_REF_COUNT(sym);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                return 2;
            }
            frame->sf.cur_sp = sp - 1;
            js_frame_begin_c(state);
            if (JS_REF_COUNT(sym) > 1)
                --JS_REF_COUNT(sym);
            else
                JS_FreeValue(ctx, name);
            if (JS_REF_COUNT(p) > 1)
                --JS_REF_COUNT(p);
            else
                JS_FreeValue(ctx, obj);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 2;
        }
    }
    return JS_FrameInterpSlow(state);
}

/* Fast Win64 OP_put_private_field: zero-C-frame TLS shape-slot store when old value,
 * object, and private symbol do not trigger destruction. */
WIN64_HOST_FAST_CODE int JS_Win64PutPrivateField(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue obj = sp[-3];
    JSValue val = sp[-2];
    JSValue name = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSRuntime *rt = state->rt;
        JSShape *sh = p->shape;
        JSAtom prop = js_symbol_to_atom(ctx, name);
        uint32_t idx =
            (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);
        PrivFieldSlotCache *e = &js_priv_field_cache_tls_ptr()[idx];
        JSProperty *pr = NULL;
        if (likely(e->rt_id == (uintptr_t)rt && e->shape_id == (uintptr_t)sh &&
                   e->atom == (uint32_t)prop && e->slot < (uint32_t)sh->prop_count)) {
            JSShapeProperty *prs = &get_shape_prop(sh)[e->slot];
            if (likely(prs->atom == prop && !(prs->flags & JS_PROP_TMASK)))
                pr = &p->prop[e->slot];
        }
        if (unlikely(!pr)) {
            JSProperty *found_pr = NULL;
            JSShapeProperty *prs = find_own_property(&found_pr, p, prop);
            if (likely(prs && !(prs->flags & JS_PROP_TMASK))) {
                e->rt_id = (uintptr_t)rt;
                e->shape_id = (uintptr_t)sh;
                e->atom = (uint32_t)prop;
                e->slot = (uint32_t)(found_pr - p->prop);
                pr = found_pr;
            }
        }
        if (likely(pr != NULL)) {
            uint8_t *next_pc = pc + 1;
            JSValue old_val = pr->u.value;
            JSAtomStruct *sym = (JSAtomStruct *)JS_VALUE_GET_PTR(name);
            pr->u.value = val;
            sp[-3] = JS_UNDEFINED;
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            state->pc = next_pc;
            state->sp = sp - 3;
            frame->saved_sp = sp - 3;
            frame->sf.cur_pc = next_pc;
            bool old_fast =
                !JS_VALUE_HAS_REF_COUNT(old_val) || JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1;
            if (likely(old_fast && JS_REF_COUNT(p) > 1 && JS_REF_COUNT(sym) > 1)) {
                if (JS_VALUE_HAS_REF_COUNT(old_val))
                    --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                --JS_REF_COUNT(p);
                --JS_REF_COUNT(sym);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                return 2;
            }
            frame->sf.cur_sp = sp - 3;
            js_frame_begin_c(state);
            if (JS_VALUE_HAS_REF_COUNT(old_val)) {
                if (JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1)
                    --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                else
                    JS_FreeValue(ctx, old_val);
            }
            if (JS_REF_COUNT(sym) > 1)
                --JS_REF_COUNT(sym);
            else
                JS_FreeValue(ctx, name);
            if (JS_REF_COUNT(p) > 1)
                --JS_REF_COUNT(p);
            else
                JS_FreeValue(ctx, obj);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 2;
        }
    }
    return JS_FrameInterpSlow(state);
}

/* Fast Win64 OP_define_private_field: zero-C-frame hashed-shape transition when
 * property capacity already fits, falling back cleanly to qjs_priv_field_define_fast
 * or JS_FrameInterpSlow on first shape creation / error. */
WIN64_HOST_FAST_CODE int JS_Win64DefinePrivateField(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSValue obj = sp[-3];
    JSValue name = sp[-2];
    JSValue val = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSAtom prop = js_symbol_to_atom(ctx, name);
        JSShape *sh = p->shape;
        if (likely(p->extensible && !p->is_exotic && p->class_id == JS_CLASS_OBJECT &&
                   !p->is_prototype && sh->is_hashed && !sh->deleted_prop_count &&
                   !__JS_AtomIsTaggedInt(prop))) {
            JSShape *next_sh = find_hashed_shape_prop(rt, sh, prop, JS_PROP_C_W_E);
            if (likely(next_sh != NULL)) {
                uint32_t cap = qjs_inline_property_current(p)
                                   ? qjs_inline_property_header(p)->property_capacity
                                   : (uint32_t)sh->prop_size;
                uint8_t *next_pc = pc + 1;
                JSAtomStruct *sym = (JSAtomStruct *)JS_VALUE_GET_PTR(name);
                if (likely((uint32_t)next_sh->prop_size <= cap && JS_REF_COUNT(sym) > 1)) {
                    p->prop[sh->prop_count].u.value = val;
                    p->shape = js_dup_shape(next_sh);
                    js_free_shape(rt, sh);
                    --JS_REF_COUNT(sym);
                    sp[-2] = JS_UNDEFINED;
                    sp[-1] = JS_UNDEFINED;
                    state->pc = next_pc;
                    state->sp = sp - 2;
                    frame->saved_sp = sp - 2;
                    frame->sf.cur_pc = next_pc;
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    return 2;
                }
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                state->sp = sp - 2;
                frame->saved_sp = sp - 2;
                frame->sf.cur_sp = sp - 2;
                frame->sf.cur_pc = next_pc;
                js_frame_begin_c(state);
                if ((uint32_t)next_sh->prop_size > cap) {
                    size_t need = sizeof(JSProperty) * (size_t)next_sh->prop_size;
                    JSProperty *new_prop = qjs_inline_property_realloc(ctx, p, need);
                    if (unlikely(!new_prop)) {
                        JS_FreeValue(ctx, val);
                        if (JS_REF_COUNT(sym) > 1)
                            --JS_REF_COUNT(sym);
                        else
                            JS_FreeValue(ctx, name);
                        state->pc = next_pc;
                        state->exception_pending = true;
                        js_frame_finish_c(state);
                        return JS_FrameInterpSlow(state);
                    }
                    p->prop = new_prop;
                }
                p->prop[sh->prop_count].u.value = val;
                p->shape = js_dup_shape(next_sh);
                js_free_shape(rt, sh);
                if (JS_REF_COUNT(sym) > 1)
                    --JS_REF_COUNT(sym);
                else
                    JS_FreeValue(ctx, name);
                state->pc = next_pc;
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 2;
            }
        }
    }
    return JS_FrameInterpSlow(state);
}

/* Fast Win64 OP_get_array_el on JS_CLASS_OBJECT with JS_TAG_STRING key:
 * zero-C-frame TLS StrKeySlotCache lookup, falling back to js_try_get_property_string
 * and returning 3 to decline cleanly to interp_slow on exotic/accessor/numeric keys. */
WIN64_HOST_FAST_CODE int JS_Win64GetArrayElStrObj(JSFrameRegisterState *state)
{
    if (unlikely(!js_string_key_lookup_enabled()))
        return 3;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSValue obj_val = sp[-2];
    JSValue key_val = sp[-1];
    JSObject *obj = JS_VALUE_GET_OBJ(obj_val);
    JSString *str = JS_VALUE_GET_STRING(key_val);
    uint8_t *next_pc = pc + 1;
    uint32_t c_slot = 0, c_idx = 0, c_h = 0;

    if (likely(!obj->is_exotic && !str->is_wide_char &&
               (str->atom_type == 0 || str->atom_type == JS_ATOM_TYPE_STRING) &&
               js_str_key_cache_probe(rt, obj, str, &c_slot, &c_idx, &c_h))) {
        JSValue v = obj->prop[c_slot].u.value;
        if (likely(!JS_IsUninitialized(v))) {
            sp[-2] = js_dup(v);
            sp[-1] = JS_UNDEFINED;
            state->pc = next_pc;
            state->sp = sp - 1;
            frame->saved_sp = sp - 1;
            frame->sf.cur_pc = next_pc;
            if (likely(JS_REF_COUNT(obj) > 1 && JS_REF_COUNT(str) > 1)) {
                --JS_REF_COUNT(obj);
                --JS_REF_COUNT(str);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                return 2;
            }
            frame->sf.cur_sp = sp - 1;
            js_frame_begin_c(state);
            if (JS_REF_COUNT(str) > 1)
                --JS_REF_COUNT(str);
            else
                JS_FreeValue(ctx, key_val);
            if (JS_REF_COUNT(obj) > 1)
                --JS_REF_COUNT(obj);
            else
                JS_FreeValue(ctx, obj_val);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 2;
        }
    }

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
    JSValue val = JS_UNDEFINED;
    bool ok = js_try_get_property_string(ctx, obj_val, key_val, &val);
    if (likely(ok)) {
        sp[-2] = val;
        sp[-1] = JS_UNDEFINED;
        state->pc = next_pc;
        state->sp = sp - 1;
        frame->saved_sp = sp - 1;
        frame->sf.cur_sp = sp - 1;
        if (JS_REF_COUNT(obj) > 1)
            --JS_REF_COUNT(obj);
        else
            JS_FreeValue(ctx, obj_val);
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 3;
}

/* Fast Win64 OP_put_array_el on JS_CLASS_OBJECT with JS_TAG_STRING key:
 * zero-C-frame TLS StrKeySlotCache overwrite, plus direct js_try_set_property_string
 * for new properties on null-proto / ordinary extensible objects. */
WIN64_HOST_FAST_CODE int JS_Win64PutArrayElStrObj(JSFrameRegisterState *state)
{
    if (unlikely(!js_string_key_lookup_enabled()))
        return 3;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSValue obj_val = sp[-3];
    JSValue key_val = sp[-2];
    JSValue val = sp[-1];
    JSObject *obj = JS_VALUE_GET_OBJ(obj_val);
    JSString *str = JS_VALUE_GET_STRING(key_val);
    uint8_t *next_pc = pc + 1;
    uint32_t c_slot = 0, c_idx = 0, c_h = 0;

    if (likely(!obj->is_exotic && !str->is_wide_char &&
               (str->atom_type == 0 || str->atom_type == JS_ATOM_TYPE_STRING))) {
        JSShape *sh = obj->shape;
        if (sh->prop_count != 0 && js_str_key_cache_probe(rt, obj, str, &c_slot, &c_idx, &c_h)) {
            JSShapeProperty *prs = &get_shape_prop(sh)[c_slot];
            if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                       JS_PROP_WRITABLE)) {
                JSValue old_val = obj->prop[c_slot].u.value;
                obj->prop[c_slot].u.value = val;
                sp[-3] = JS_UNDEFINED;
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                state->pc = next_pc;
                state->sp = sp - 3;
                frame->saved_sp = sp - 3;
                frame->sf.cur_pc = next_pc;
                bool old_fast =
                    !JS_VALUE_HAS_REF_COUNT(old_val) || JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1;
                if (likely(old_fast && JS_REF_COUNT(obj) > 1 && JS_REF_COUNT(str) > 1)) {
                    if (JS_VALUE_HAS_REF_COUNT(old_val))
                        --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                    --JS_REF_COUNT(obj);
                    --JS_REF_COUNT(str);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    return 2;
                }
                frame->sf.cur_sp = sp - 3;
                js_frame_begin_c(state);
                if (JS_VALUE_HAS_REF_COUNT(old_val)) {
                    if (JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1)
                        --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                    else
                        JS_FreeValue(ctx, old_val);
                }
                if (JS_REF_COUNT(str) > 1)
                    --JS_REF_COUNT(str);
                else
                    JS_FreeValue(ctx, key_val);
                if (JS_REF_COUNT(obj) > 1)
                    --JS_REF_COUNT(obj);
                else
                    JS_FreeValue(ctx, obj_val);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 2;
            }
        }
        if (likely(obj->extensible && !obj->is_prototype && sh->proto == NULL && sh->is_hashed &&
                   !sh->deleted_prop_count && JS_REF_COUNT(obj) > 1)) {
            bool may_num = false;
            JSAtom atom = js_find_existing_string_atom(rt, str, &may_num);
            if (likely(!may_num && atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom))) {
                JSShape *next_sh = find_hashed_shape_prop(rt, sh, atom, JS_PROP_C_W_E);
                if (likely(next_sh != NULL)) {
                    uint32_t cap = qjs_inline_property_current(obj)
                                       ? qjs_inline_property_header(obj)->property_capacity
                                       : (uint32_t)sh->prop_size;
                    if (likely((uint32_t)next_sh->prop_size <= cap)) {
                        obj->prop[sh->prop_count].u.value = val;
                        obj->shape = js_dup_shape(next_sh);
                        js_free_shape(rt, sh);
                        --JS_REF_COUNT(obj);
                        sp[-3] = JS_UNDEFINED;
                        sp[-2] = JS_UNDEFINED;
                        sp[-1] = JS_UNDEFINED;
                        state->pc = next_pc;
                        state->sp = sp - 3;
                        frame->saved_sp = sp - 3;
                        frame->sf.cur_pc = next_pc;
                        if (likely(JS_REF_COUNT(str) > 1)) {
                            --JS_REF_COUNT(str);
                            if (!FRAME_CHECKPOINT(frame))
                                frame->sf.cur_sp = NULL;
                            return 2;
                        }
                        frame->sf.cur_sp = sp - 3;
                        js_frame_begin_c(state);
                        JS_FreeValue(ctx, key_val);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        return 2;
                    }
                }
            }
        }
    }

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
    int out_ret = 0;
    bool ok = js_try_set_property_string(ctx, obj_val, key_val, val, 0, &out_ret);
    if (likely(ok)) {
        sp[-3] = JS_UNDEFINED;
        sp[-2] = JS_UNDEFINED;
        sp[-1] = JS_UNDEFINED;
        state->pc = next_pc;
        state->sp = sp - 3;
        frame->saved_sp = sp - 3;
        frame->sf.cur_sp = sp - 3;
        if (JS_REF_COUNT(obj) > 1)
            --JS_REF_COUNT(obj);
        else
            JS_FreeValue(ctx, obj_val);
        if (unlikely(out_ret < 0)) {
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 3;
}
#undef WIN64_HOST_FAST_CODE

static _Atomic(unsigned) win64_construct_policy = 0;

static SHARED_INLINE bool win64_construct_enabled(void)
{
    unsigned policy = atomic_load_explicit(&win64_construct_policy, memory_order_relaxed);
    if (unlikely(!policy)) {
        policy = getenv("QJS_DISABLE_FRAME_CONSTRUCT_CONTINUATION") ? 2 : 1;
        atomic_store_explicit(&win64_construct_policy, policy, memory_order_relaxed);
    }
    return policy == 1;
}

enum {
    WIN64_CTOR_SRC_ARG = 1,
    WIN64_CTOR_SRC_I32 = 2,
    WIN64_CTOR_SRC_NULL = 3,
    WIN64_CTOR_SRC_UNDEF = 4,
    WIN64_CTOR_SRC_BOOL = 5,
    WIN64_CTOR_SRC_CPOOL = 6,
};

#define WIN64_CTOR_THIS_TAG 99

typedef struct Win64FastCtorMeta {
    uintptr_t rt_id;
    uintptr_t callee_id;
    uintptr_t bc_id;
    uintptr_t bc_buf_id;
    uintptr_t callee_shape_id;
    uintptr_t proto_id;
    uintptr_t proto_shape_id;
    uintptr_t shape_id;
    uintptr_t init_holder_id;
    uintptr_t init_holder_shape_id;
    uintptr_t init_fn_id;
    uintptr_t init_fn_shape_id;
    uintptr_t fn_proto_id;
    uintptr_t fn_proto_shape_id;
    uintptr_t apply_id;
    uint64_t epoch;
    uint64_t mega_epoch;
    uint32_t bc_len;
    uint32_t bc_sig;
    uint32_t shape_hash;
    uint32_t proto_slot;
    uint32_t init_slot;
    uint32_t apply_slot;
    uint8_t init_depth;
    uint8_t tier; /* 1=leaf fields, 2=general shared child, 3=va_wrapper, 4=declined */
    uint8_t n_fields;
    uint8_t need_undef_varref0;
    uint8_t ret_this;
    uint8_t want_inline;
    uint8_t src_kind[16];
    uint8_t ctor_pc_off;
    int8_t ctor_this_loc;
    int32_t src_imm[16];
    JSAtom atoms[16];
} Win64FastCtorMeta;

#define WIN64_FAST_CTOR_CACHE_SIZE 256u
#ifdef QJS_FAST_TLS_ARRAY
QJS_FAST_TLS_ARRAY(Win64FastCtorMeta, win64_fast_ctor_cache, 256, 81920)
#else
static WIN64_THREAD_LOCAL Win64FastCtorMeta win64_fast_ctor_cache[WIN64_FAST_CTOR_CACHE_SIZE];
static inline Win64FastCtorMeta *win64_fast_ctor_cache_tls_ptr(void)
{
    return win64_fast_ctor_cache;
}
#endif

static SHARED_INLINE bool win64_ctor_parse_val(JSFunctionBytecode *b, const uint8_t *buf,
                                               uint32_t len, uint32_t *pk, uint8_t *kind,
                                               int32_t *imm)
{
    uint32_t k = *pk;
    if (k >= len)
        return false;
    uint8_t op = buf[k];
    if (op >= OP_get_arg0 && op <= OP_get_arg3) {
        *kind = WIN64_CTOR_SRC_ARG;
        *imm = op - OP_get_arg0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_get_arg) {
        if (k + 3 > len)
            return false;
        *kind = WIN64_CTOR_SRC_ARG;
        *imm = (int32_t)get_u16(buf + k + 1);
        *pk = k + 3;
        return true;
    }
    if (op >= OP_push_minus1 && op <= OP_push_7) {
        *kind = WIN64_CTOR_SRC_I32;
        *imm = (int32_t)op - OP_push_0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_push_i8) {
        if (k + 2 > len)
            return false;
        *kind = WIN64_CTOR_SRC_I32;
        *imm = (int8_t)buf[k + 1];
        *pk = k + 2;
        return true;
    }
    if (op == OP_push_i16) {
        if (k + 3 > len)
            return false;
        *kind = WIN64_CTOR_SRC_I32;
        *imm = (int16_t)get_u16(buf + k + 1);
        *pk = k + 3;
        return true;
    }
    if (op == OP_push_i32) {
        if (k + 5 > len)
            return false;
        *kind = WIN64_CTOR_SRC_I32;
        *imm = (int32_t)get_u32(buf + k + 1);
        *pk = k + 5;
        return true;
    }
    if (op == OP_null) {
        *kind = WIN64_CTOR_SRC_NULL;
        *imm = 0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_undefined) {
        *kind = WIN64_CTOR_SRC_UNDEF;
        *imm = 0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_push_false || op == OP_push_true) {
        *kind = WIN64_CTOR_SRC_BOOL;
        *imm = (op == OP_push_true);
        *pk = k + 1;
        return true;
    }
    if (op == OP_push_const8 || op == OP_push_const) {
        uint32_t idx;
        if (op == OP_push_const8) {
            if (k + 2 > len)
                return false;
            idx = buf[k + 1];
            *pk = k + 2;
        } else {
            if (k + 5 > len)
                return false;
            idx = get_u32(buf + k + 1);
            *pk = k + 5;
        }
        if (idx >= b->cpool_count)
            return false;
        int tag = JS_VALUE_GET_TAG(b->cpool[idx]);
        if (tag != JS_TAG_INT && tag != JS_TAG_FLOAT64 && tag != JS_TAG_STRING &&
            tag != JS_TAG_BOOL && tag != JS_TAG_NULL && tag != JS_TAG_UNDEFINED)
            return false;
        *kind = WIN64_CTOR_SRC_CPOOL;
        *imm = (int32_t)idx;
        return true;
    }
    return false;
}

static SHARED_INLINE bool win64_ctor_proto_ok(JSObject *proto_obj, JSAtom atom)
{
    if (atom == JS_ATOM___proto__ || __JS_AtomIsTaggedInt(atom))
        return false;
    unsigned depth = 0;
    for (JSObject *cur = proto_obj; cur; cur = cur->shape->proto) {
        JSProperty *p2;
        JSShapeProperty *prs;
        if (++depth > 16 || cur->is_exotic)
            return false;
        cur->is_prototype = true;
        prs = find_own_property(&p2, cur, atom);
        if (prs)
            return (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                   JS_PROP_WRITABLE;
    }
    return true;
}

static SHARED_INLINE int win64_ctor_to_bool(JSValueConst v)
{
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
        return JS_VALUE_GET_INT(v) != 0;
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        return 0;
    case JS_TAG_FLOAT64: {
        double d = JS_VALUE_GET_FLOAT64(v);
        return !(d != d) && d != 0.0;
    }
    case JS_TAG_STRING:
        return JS_VALUE_GET_STRING(v)->len != 0;
    case JS_TAG_OBJECT:
        return !JS_VALUE_GET_OBJ(v)->is_HTMLDDA;
    default:
        return -1;
    }
}

static bool win64_ctor_eval_init(JSFunctionBytecode *ib, uint16_t incoming_argc,
                                 const JSValue *argv, JSObject *proto_obj, Win64FastCtorMeta *m,
                                 JSAtom *out_atoms, JSValue *out_vals, uint8_t *out_n,
                                 bool *hit_unsupported_op)
{
    const uint8_t *ibuf = ib->byte_code_buf;
    uint32_t len = ib->byte_code_len;
    *out_n = 0;
    *hit_unsupported_op = false;
    if (ib->arg_count > 8)
        return false;
    if (ib->var_count == 0) {
        if (len == 1 && ibuf[0] == OP_return_undef)
            return true;
        *hit_unsupported_op = true;
        return false;
    }
    if (ib->var_count != 1 || len < 3 || ibuf[0] != OP_push_this || ibuf[1] != OP_put_loc0) {
        *hit_unsupported_op = true;
        return false;
    }
    JSValue loc_args[8];
    for (uint32_t i = 0; i < ib->arg_count; i++)
        loc_args[i] = i < incoming_argc ? argv[i] : JS_UNDEFINED;
    JSValue eval_sp[16];
    int sp_top = 0;
    JSValue this_sentinel = JS_MKVAL(WIN64_CTOR_THIS_TAG, 0);
    uint32_t ip = 2;
    uint8_t n = 0;
    for (unsigned step = 0; step < 64; step++) {
        if (ip >= len) {
            *hit_unsupported_op = true;
            return false;
        }
        uint8_t op = ibuf[ip];
        switch (op) {
        case OP_return_undef:
            if (sp_top != 0) {
                *hit_unsupported_op = true;
                return false;
            }
            *out_n = n;
            return true;
        case OP_get_loc0:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = this_sentinel;
            ip += 1;
            break;
        case OP_get_arg0:
        case OP_get_arg1:
        case OP_get_arg2:
        case OP_get_arg3: {
            uint32_t idx = (uint32_t)(op - OP_get_arg0);
            if (idx >= ib->arg_count || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = loc_args[idx];
            ip += 1;
            break;
        }
        case OP_get_arg: {
            if (ip + 3 > len) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = get_u16(ibuf + ip + 1);
            if (idx >= ib->arg_count || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = loc_args[idx];
            ip += 3;
            break;
        }
        case OP_put_arg0:
        case OP_put_arg1:
        case OP_put_arg2:
        case OP_put_arg3: {
            uint32_t idx = (uint32_t)(op - OP_put_arg0);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[--sp_top];
            ip += 1;
            break;
        }
        case OP_put_arg: {
            if (ip + 3 > len) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = get_u16(ibuf + ip + 1);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[--sp_top];
            ip += 3;
            break;
        }
        case OP_set_arg0:
        case OP_set_arg1:
        case OP_set_arg2:
        case OP_set_arg3: {
            uint32_t idx = (uint32_t)(op - OP_set_arg0);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[sp_top - 1];
            ip += 1;
            break;
        }
        case OP_set_arg: {
            if (ip + 3 > len) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = get_u16(ibuf + ip + 1);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[sp_top - 1];
            ip += 3;
            break;
        }
        case OP_dup:
            if (sp_top < 1 || sp_top >= 16 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top] = eval_sp[sp_top - 1];
            sp_top++;
            ip += 1;
            break;
        case OP_drop:
            if (sp_top < 1) {
                *hit_unsupported_op = true;
                return false;
            }
            sp_top--;
            ip += 1;
            break;
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int32_t)op - OP_push_0);
            ip += 1;
            break;
        case OP_push_i8:
            if (ip + 2 > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int8_t)ibuf[ip + 1]);
            ip += 2;
            break;
        case OP_push_i16:
            if (ip + 3 > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int16_t)get_u16(ibuf + ip + 1));
            ip += 3;
            break;
        case OP_push_i32:
            if (ip + 5 > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int32_t)get_u32(ibuf + ip + 1));
            ip += 5;
            break;
        case OP_undefined:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = JS_UNDEFINED;
            ip += 1;
            break;
        case OP_null:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = JS_NULL;
            ip += 1;
            break;
        case OP_push_false:
        case OP_push_true:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = JS_MKVAL(JS_TAG_BOOL, op == OP_push_true);
            ip += 1;
            break;
        case OP_push_const8:
        case OP_push_const: {
            uint32_t ilen = (op == OP_push_const8) ? 2 : 5;
            if (ip + ilen > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = (op == OP_push_const8) ? ibuf[ip + 1] : get_u32(ibuf + ip + 1);
            if (idx >= ib->cpool_count) {
                *hit_unsupported_op = true;
                return false;
            }
            int ctag = JS_VALUE_GET_TAG(ib->cpool[idx]);
            if (ctag != JS_TAG_INT && ctag != JS_TAG_FLOAT64 && ctag != JS_TAG_STRING &&
                ctag != JS_TAG_BOOL && ctag != JS_TAG_NULL && ctag != JS_TAG_UNDEFINED) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = ib->cpool[idx];
            ip += ilen;
            break;
        }
        case OP_lnot: {
            if (sp_top < 1 || JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            int bval = win64_ctor_to_bool(eval_sp[sp_top - 1]);
            if (bval < 0)
                return false;
            eval_sp[sp_top - 1] = JS_MKVAL(JS_TAG_BOOL, !bval);
            ip += 1;
            break;
        }
        case OP_if_false8:
        case OP_if_true8:
        case OP_if_false:
        case OP_if_true: {
            bool is8 = (op == OP_if_false8 || op == OP_if_true8);
            bool want_true = (op == OP_if_true8 || op == OP_if_true);
            uint32_t ilen = is8 ? 2 : 5;
            if (ip + ilen > len || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            int bval = win64_ctor_to_bool(eval_sp[--sp_top]);
            if (bval < 0)
                return false;
            if ((bval != 0) == want_true) {
                int32_t disp = is8 ? (int8_t)ibuf[ip + 1] : (int32_t)get_u32(ibuf + ip + 1);
                int32_t next_ip = (int32_t)(ip + 1) + disp;
                if (next_ip < 2 || (uint32_t)next_ip >= len) {
                    *hit_unsupported_op = true;
                    return false;
                }
                ip = (uint32_t)next_ip;
            } else {
                ip += ilen;
            }
            break;
        }
        case OP_goto8:
        case OP_goto16:
        case OP_goto: {
            uint32_t ilen = (op == OP_goto8) ? 2 : (op == OP_goto16 ? 3 : 5);
            if (ip + ilen > len) {
                *hit_unsupported_op = true;
                return false;
            }
            int32_t disp = (op == OP_goto8) ? (int8_t)ibuf[ip + 1]
                                            : (op == OP_goto16 ? (int16_t)get_u16(ibuf + ip + 1)
                                                               : (int32_t)get_u32(ibuf + ip + 1));
            int32_t next_ip = (int32_t)(ip + 1) + disp;
            if (next_ip < 2 || (uint32_t)next_ip >= len) {
                *hit_unsupported_op = true;
                return false;
            }
            ip = (uint32_t)next_ip;
            break;
        }
        case OP_put_field: {
            if (ip + 5 > len || sp_top < 2 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 2]) != WIN64_CTOR_THIS_TAG ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == WIN64_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            JSValue val = eval_sp[--sp_top];
            sp_top--;
            JSAtom atom = get_u32(ibuf + ip + 1);
            bool updated_slot = false;
            for (uint8_t j = 0; j < n; j++) {
                if (out_atoms[j] == atom) {
                    out_vals[j] = val;
                    updated_slot = true;
                    break;
                }
            }
            if (!updated_slot) {
                if (n >= 16) {
                    *hit_unsupported_op = true;
                    return false;
                }
                if (!(m->n_fields != 0xFF && n < m->n_fields && m->atoms[n] == atom)) {
                    if (!win64_ctor_proto_ok(proto_obj, atom))
                        return false;
                }
                out_atoms[n] = atom;
                out_vals[n] = val;
                n++;
            }
            ip += 5;
            break;
        }
        default:
            *hit_unsupported_op = true;
            return false;
        }
    }
    *hit_unsupported_op = true;
    return false;
}

/* Borrowed shape lookup: verifies cached shape inside rt->shape_hash without holding
 * an owned refcount in TLS so runtime destruction never leaks shapes or atoms. */
static JSShape *win64_ctor_ensure_shape(JSContext *ctx, JSRuntime *rt, Win64FastCtorMeta *m,
                                        JSObject *proto_obj, uint8_t n_fields, const JSAtom *atoms)
{
    if (m->rt_id == (uintptr_t)rt && m->shape_id != 0) {
        uint32_t h = get_shape_hash(m->shape_hash, rt->shape_hash_bits);
        for (JSShape *p = rt->shape_hash[h]; p; p = p->shape_hash_next) {
            if ((uintptr_t)p == m->shape_id && p->hash == m->shape_hash && p->proto == proto_obj &&
                p->is_hashed && !p->deleted_prop_count && p->prop_count == n_fields) {
                bool match = true;
                JSShapeProperty *props = get_shape_prop(p);
                for (uint8_t f = 0; f < n_fields; f++) {
                    if (props[f].atom != atoms[f] || props[f].flags != JS_PROP_C_W_E) {
                        match = false;
                        break;
                    }
                }
                if (match)
                    return js_dup_shape(p);
            }
        }
    }
    JSShape *sh = find_hashed_shape_proto(rt, proto_obj);
    sh = sh ? js_dup_shape(sh) : js_new_shape(ctx, proto_obj);
    if (!sh)
        return NULL;
    for (uint8_t f = 0; f < n_fields; f++) {
        JSShape *next = find_hashed_shape_prop(rt, sh, atoms[f], JS_PROP_C_W_E);
        if (next) {
            JSShape *old_sh = sh;
            sh = js_dup_shape(next);
            js_free_shape(rt, old_sh);
        } else {
            if (JS_REF_COUNT(sh) != 1) {
                JSShape *clone = js_clone_shape(ctx, sh);
                if (!clone) {
                    js_free_shape(rt, sh);
                    return NULL;
                }
                clone->is_hashed = true;
                js_shape_hash_link(rt, clone);
                js_free_shape(rt, sh);
                sh = clone;
            }
            if (add_shape_property(ctx, &sh, NULL, atoms[f], JS_PROP_C_W_E)) {
                js_free_shape(rt, sh);
                return NULL;
            }
        }
    }
    m->rt_id = (uintptr_t)rt;
    m->shape_id = (uintptr_t)sh;
    m->shape_hash = sh->hash;
    return sh;
}

static bool win64_ctor_analyze_check_ctor(JSFunctionBytecode *b, uint8_t *out_pc_off,
                                          int8_t *out_this_loc)
{
    const uint8_t *buf = b->byte_code_buf;
    int len = b->byte_code_len;
    int start = 0;
    int8_t this_loc = -1;
    if (len >= 1 && buf[0] == OP_check_ctor) {
        start = 1;
    } else if (len >= 3 && buf[0] == OP_push_this && buf[1] >= OP_put_loc0 &&
               buf[1] <= OP_put_loc3 && buf[2] == OP_check_ctor &&
               b->var_count > (int)(buf[1] - OP_put_loc0)) {
        start = 3;
        this_loc = (int8_t)(buf[1] - OP_put_loc0);
    } else if (len >= 4 && buf[0] == OP_push_this && buf[1] == OP_put_loc8 &&
               buf[3] == OP_check_ctor && buf[2] < 127 && b->var_count > (int)buf[2]) {
        start = 4;
        this_loc = (int8_t)buf[2];
    }
    for (int pos = start; pos < len;) {
        uint8_t op = buf[pos];
        uint8_t sz = op < countof(js_frame_opcode_sizes) ? js_frame_opcode_sizes[op] : 0;
        if (unlikely(!sz) || op == OP_check_ctor)
            return false;
        pos += sz;
    }
    *out_pc_off = (uint8_t)start;
    *out_this_loc = this_loc;
    return true;
}

static SHARED_CODE JSValue win64_frame_run_shared_ctor(JSContext *ctx, JSValueConst func,
                                                       JSValueConst this_value, int argc,
                                                       JSValueConst *argv, JSFunctionBytecode *b,
                                                       JSFrameSharedAnchor *host, uint8_t pc_off,
                                                       int8_t this_loc)
{
    JSRuntime *rt = ctx->rt;
    JSFrameRegisterState state = {0};
    JSFrameSharedAnchor **slot = js_frame_shared_slot(), barrier;
    JSFrameSegment *segment = host->state->segment;
    JSFrame *frame;
    JSStackFrame *sf;
    JSValue *locals, *args, *vars, *stack;
    JSValue result;
    size_t bytes;
    int owned, i;

    if (unlikely(js_poll_interrupts(ctx)))
        return JS_EXCEPTION;
    owned = (argc < b->arg_count || FRAME_CAPTURED_ARGS(b)) ? b->arg_count : 0;
    bytes = FRAME_HEADER_BYTES + sizeof(JSValue) * (owned + b->var_count + b->stack_size) +
            FRAME_CAPTURE_BYTES(b);
    state.rt = rt;
    barrier.prev = *slot;
    barrier.state = &state;
    barrier.kind = 1;
    *slot = &barrier;
    if (unlikely(js_check_stack_overflow(rt, bytes + 4096))) {
        result = JS_ThrowStackOverflow(ctx);
        goto done;
    }
    if (unlikely(bytes > segment->capacity - segment->used)) {
        segment = js_frame_grow(ctx, segment, bytes);
        if (!segment) {
            result = JS_EXCEPTION;
            goto done;
        }
    }
    frame = (JSFrame *)(segment->data + segment->used);
    frame->segment = segment;
    frame->frame_bytes = bytes;
    segment->used += bytes;
    js_frame_charge_stack(rt, bytes);
    frame->bytecode = b;
    frame->this_value = unsafe_unconst(this_value);
    frame->owned_args = owned;
    frame->pending = 0;
    locals = (JSValue *)((uint8_t *)frame + FRAME_HEADER_BYTES);
    args = (JSValue *)argv;
    if (owned) {
        args = locals;
        for (i = 0; i < min_int(argc, b->arg_count); i++)
            args[i] = js_dup(argv[i]);
        for (; i < b->arg_count; i++)
            args[i] = JS_UNDEFINED;
    }
    vars = locals + owned;
    for (i = 0; i < b->var_count; i++)
        vars[i] = JS_UNDEFINED;
    if (this_loc >= 0)
        vars[this_loc] = js_dup(this_value);
    stack = vars + b->var_count;
    sf = &frame->sf;
    sf->prev_frame = rt->current_stack_frame;
    sf->cur_func = unsafe_unconst(func);
    sf->arg_buf = args;
    sf->var_buf = vars;
    sf->var_refs = b->var_ref_count ? (JSVarRef **)(stack + b->stack_size) : NULL;
    sf->var_ref_count = b->var_ref_count;
    for (i = 0; i < sf->var_ref_count; i++)
        sf->var_refs[i] = NULL;
    sf->arg_count = owned ? b->arg_count : max_int(argc, b->arg_count);
    sf->is_strict_mode = b->is_strict_mode;
    FRAME_CLEAR_STACK_AUX(sf);
    sf->cur_pc = NULL;
    sf->cur_sp = NULL;
    FRAME_FLAGS(frame) = 0;
    FRAME_ROOT(frame) = 1;
    rt->current_stack_frame = sf;
    state.frame = frame;
    state.segment = segment;
    state.pc = b->byte_code_buf + pc_off;
    state.sp = stack;
    state.used_bytes = bytes;
    state.committed_bytes = bytes;
    state.shared_stack_limit = rt->stack_limit;
    state.native_stack_limit = rt->stack_limit ? rt->stack_limit - bytes : 0;
    state.result = JS_UNDEFINED;
    state.caller_ctx = ctx;
    state.sites = host->state->sites;
    state.cache_next = host->state->cache_next;
    state.direct_host_calls = host->state->direct_host_calls;
#ifdef QJS_INTERP_FRAME_DIAGNOSTICS
    state.pushes = 1;
    state.depth = state.max_depth = 1;
    state.peak_bytes = bytes;
#endif
    JS_FrameInterp(&state);
    if (state.used_bytes != state.committed_bytes)
        js_frame_charge_stack(rt, state.used_bytes - state.committed_bytes);
    result = state.result;
done:
    *slot = barrier.prev;
    return result;
}

int JS_FrameVarargsConstructCall(JSFrameRegisterState *state)
{
#ifndef QJS_PROPERTY_IC
    (void)state;
    return -1;
#else
    uint8_t *pc = state->pc;
    uint16_t incoming_argc = get_u16(pc + 1);
    if (!win64_construct_enabled() || incoming_argc > 32765)
        return -1;
    JSFrame *frame = state->frame;
    JSRuntime *rt = state->rt;
    JSContext *ctx = frame->bytecode->realm;
    if (FRAME_REGISTER_STATE(rt) != 1 || rt->dump_flags || rt->property_ic_mode != 1 ||
        !rt->property_ic_epoch || ctx->interrupt_counter <= 2)
        return -1;
    JSValue *sp = state->sp;
    JSValue *argv = sp - incoming_argc;
    JSValue func_obj = argv[-2];
    if (!JS_IsObject(func_obj) || !JS_IsObject(argv[-1]) ||
        JS_VALUE_GET_OBJ(func_obj) != JS_VALUE_GET_OBJ(argv[-1]))
        return -1;
    JSObject *callee = JS_VALUE_GET_OBJ(func_obj);
    if (incoming_argc == 0 && callee->class_id == JS_CLASS_C_FUNCTION && callee->is_constructor &&
        !callee->is_exotic &&
        (callee->u.cfunc.cproto == JS_CFUNC_constructor ||
         callee->u.cfunc.cproto == JS_CFUNC_constructor_or_func) &&
        callee->u.cfunc.c_function.constructor == js_object_constructor &&
        callee->u.cfunc.realm == ctx) {
        if (rt->dump_flags || ctx->interrupt_counter <= 2 ||
            !JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]))
            return -1;
        JSObject *op_proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 3;
        state->pc = pc + 3;
        state->sp = sp;
        js_frame_begin_c(state);
        JSShape *sh = find_hashed_shape_proto(rt, op_proto);
        sh = sh ? js_dup_shape(sh) : js_new_shape(ctx, op_proto);
        if (!sh) {
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        JSProperty dummy_prop;
        dummy_prop.u.value = JS_UNDEFINED;
        JSValue this_obj = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, &dummy_prop);
        if (JS_IsException(this_obj)) {
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        ctx->interrupt_counter--;
        JSValue old_f0 = argv[-2], old_f1 = argv[-1];
        JSValue *new_sp = argv - 1;
        argv[-2] = this_obj;
        argv[-1] = JS_UNDEFINED;
        state->pc = pc + 3;
        state->sp = new_sp;
        frame->saved_sp = new_sp;
        frame->sf.cur_sp = new_sp;
        frame->sf.cur_pc = pc + 3;
        if (JS_REF_COUNT(callee) > 2) {
            JS_REF_COUNT(callee) -= 2;
        } else {
            JS_FreeValue(ctx, old_f0);
            JS_FreeValue(ctx, old_f1);
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 0;
    }
    if (callee->class_id == JS_CLASS_C_FUNCTION && callee->is_constructor && !callee->is_exotic &&
        callee->u.cfunc.realm == ctx) {
        if (incoming_argc == 1 && callee->u.cfunc.cproto == JS_CFUNC_constructor_or_func &&
            callee->u.cfunc.c_function.constructor == js_array_constructor &&
            JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT) {
            int alen = JS_VALUE_GET_INT(argv[0]);
            if (likely(alen >= 0 && alen <= 1024 && !rt->dump_flags && ctx->interrupt_counter > 2 &&
                       JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]))) {
                frame->saved_sp = sp;
                frame->sf.cur_sp = sp;
                frame->sf.cur_pc = pc + 3;
                state->pc = pc + 3;
                state->sp = sp;
                js_frame_begin_c(state);
                JSValue arr = qjs_array_new_len_fast(ctx, argv[-1], alen);
                if (unlikely(JS_IsException(arr))) {
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                ctx->interrupt_counter--;
                JSValue old_f0 = argv[-2], old_f1 = argv[-1];
                JSValue *new_sp = argv - 1;
                argv[-2] = arr;
                argv[-1] = JS_UNDEFINED;
                argv[0] = JS_UNDEFINED;
                state->pc = pc + 3;
                state->sp = new_sp;
                frame->saved_sp = new_sp;
                frame->sf.cur_sp = new_sp;
                frame->sf.cur_pc = pc + 3;
                if (JS_REF_COUNT(callee) > 2) {
                    JS_REF_COUNT(callee) -= 2;
                } else {
                    JS_FreeValue(ctx, old_f0);
                    JS_FreeValue(ctx, old_f1);
                }
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 0;
            }
        } else if (incoming_argc == 0 && callee->u.cfunc.cproto == JS_CFUNC_constructor_magic &&
                   callee->u.cfunc.c_function.constructor_magic == js_map_constructor &&
                   (unsigned)callee->u.cfunc.magic <= 3u) {
            int magic = callee->u.cfunc.magic;
            if (likely(!rt->dump_flags && ctx->interrupt_counter > 2 &&
                       JS_IsObject(ctx->class_proto[JS_CLASS_MAP + magic]))) {
                frame->saved_sp = sp;
                frame->sf.cur_sp = sp;
                frame->sf.cur_pc = pc + 3;
                state->pc = pc + 3;
                state->sp = sp;
                js_frame_begin_c(state);
                JSValue mobj = qjs_map_new_empty_fast(ctx, argv[-1], JS_CLASS_MAP + magic,
                                                      (magic & MAGIC_WEAK) != 0);
                if (unlikely(JS_IsException(mobj))) {
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                ctx->interrupt_counter--;
                JSValue old_f0 = argv[-2], old_f1 = argv[-1];
                JSValue *new_sp = argv - 1;
                argv[-2] = mobj;
                argv[-1] = JS_UNDEFINED;
                state->pc = pc + 3;
                state->sp = new_sp;
                frame->saved_sp = new_sp;
                frame->sf.cur_sp = new_sp;
                frame->sf.cur_pc = pc + 3;
                if (JS_REF_COUNT(callee) > 2) {
                    JS_REF_COUNT(callee) -= 2;
                } else {
                    JS_FreeValue(ctx, old_f0);
                    JS_FreeValue(ctx, old_f1);
                }
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 0;
            }
        } else if (incoming_argc == 2 && callee->u.cfunc.cproto == JS_CFUNC_constructor &&
                   callee->u.cfunc.c_function.constructor == js_proxy_constructor &&
                   JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(argv[1]) == JS_TAG_OBJECT) {
            if (likely(!rt->dump_flags && ctx->interrupt_counter > 2)) {
                frame->saved_sp = sp;
                frame->sf.cur_sp = sp;
                frame->sf.cur_pc = pc + 3;
                state->pc = pc + 3;
                state->sp = sp;
                js_frame_begin_c(state);
                JSValue pobj = JS_NewProxy(ctx, argv[0], argv[1]);
                if (unlikely(JS_IsException(pobj))) {
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                ctx->interrupt_counter--;
                JSValue old_f0 = argv[-2], old_f1 = argv[-1];
                JSValue old_a0 = argv[0], old_a1 = argv[1];
                JSValue *new_sp = argv - 1;
                argv[-2] = pobj;
                argv[-1] = JS_UNDEFINED;
                argv[0] = JS_UNDEFINED;
                argv[1] = JS_UNDEFINED;
                state->pc = pc + 3;
                state->sp = new_sp;
                frame->saved_sp = new_sp;
                frame->sf.cur_sp = new_sp;
                frame->sf.cur_pc = pc + 3;
                JS_FreeValue(ctx, old_a0);
                JS_FreeValue(ctx, old_a1);
                if (JS_REF_COUNT(callee) > 2) {
                    JS_REF_COUNT(callee) -= 2;
                } else {
                    JS_FreeValue(ctx, old_f0);
                    JS_FreeValue(ctx, old_f1);
                }
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 0;
            }
        }
    }
    if (callee->class_id != JS_CLASS_BYTECODE_FUNCTION || !callee->is_constructor ||
        callee->is_exotic)
        return -1;
    JSFunctionBytecode *b = callee->u.func.function_bytecode;
    if (b->is_derived_class_constructor || b->func_kind != JS_FUNC_NORMAL || b->realm != ctx)
        return -1;
    if (!FRAME_KIND(b) && !js_frame_win64_admit(b))
        FRAME_KIND(b) = 2;
    bool is_kind1 = FRAME_SUPPORTED(b) != 0;
    bool is_va_wrapper =
        !is_kind1 && FRAME_KIND(b) == 2 && !rt->interrupt_handler && ctx->interrupt_counter > 4 &&
        b->byte_code_len == 21 && b->arg_count == 0 && b->var_count == 2 && b->var_ref_count == 0 &&
        b->closure_var_count == 0 && b->stack_size == 4 && b->byte_code_buf[0] == OP_push_this;
    if (!is_kind1 && !is_va_wrapper)
        return -1;
    if (unlikely(!rt->property_ic_mega_epoch)) {
#ifdef QJS_TEST_CTOR_CACHE_PROBES
        qjs_test_ctor_cache_record_decline();
#endif
        return -1;
    }

    uint32_t slot =
        (uint32_t)((((uintptr_t)callee >> 4) ^ ((uintptr_t)callee >> 10) ^ ((uintptr_t)b >> 4)) &
                   (WIN64_FAST_CTOR_CACHE_SIZE - 1u));
    Win64FastCtorMeta *m = &win64_fast_ctor_cache_tls_ptr()[slot];
    JSObject *proto_obj = NULL;
    JSFunctionBytecode *init_b = NULL;
    uint32_t bc_sig =
        b->byte_code_len >= 4
            ? (get_u32(b->byte_code_buf) ^ get_u32(b->byte_code_buf + b->byte_code_len - 4) ^
               (uint32_t)b->byte_code_buf[b->byte_code_len >> 1])
            : (b->byte_code_len ? (uint32_t)b->byte_code_buf[0] : 0u);
    if (m->rt_id == (uintptr_t)rt && m->tier != 0 &&
        (is_va_wrapper ? (m->tier >= 3) : (m->tier <= 2 || m->tier == 4)) &&
        m->callee_id == (uintptr_t)callee && m->bc_id == (uintptr_t)b &&
        m->bc_buf_id == (uintptr_t)b->byte_code_buf && m->bc_len == b->byte_code_len &&
        m->bc_sig == bc_sig && m->callee_shape_id == (uintptr_t)callee->shape &&
        m->epoch == rt->property_ic_epoch && m->mega_epoch == rt->property_ic_mega_epoch &&
        m->proto_slot < (uint32_t)callee->shape->prop_count &&
        get_shape_prop(callee->shape)[m->proto_slot].atom == JS_ATOM_prototype &&
        (get_shape_prop(callee->shape)[m->proto_slot].flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
        JSValue pval = callee->prop[m->proto_slot].u.value;
        if (JS_IsObject(pval)) {
            JSObject *po = JS_VALUE_GET_OBJ(pval);
            if ((uintptr_t)po == m->proto_id && po->is_prototype && !po->is_exotic &&
                (uintptr_t)po->shape == m->proto_shape_id) {
                proto_obj = po;
            }
        }
    }
    if (proto_obj && is_va_wrapper) {
        if (m->tier == 4)
            return -1;
        JSObject *cur = proto_obj;
        for (uint8_t d = 1; d < m->init_depth && cur; d++) {
            if (cur->is_exotic || !cur->is_prototype) {
                cur = NULL;
                break;
            }
            cur = cur->shape->proto;
        }
        if (cur && (uintptr_t)cur == m->init_holder_id && !cur->is_exotic && cur->is_prototype &&
            (uintptr_t)cur->shape == m->init_holder_shape_id &&
            m->init_slot < (uint32_t)cur->shape->prop_count &&
            get_shape_prop(cur->shape)[m->init_slot].atom == get_u32(b->byte_code_buf + 7) &&
            (get_shape_prop(cur->shape)[m->init_slot].flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
            JSValue iv = cur->prop[m->init_slot].u.value;
            if (JS_IsObject(iv)) {
                JSObject *ifo = JS_VALUE_GET_OBJ(iv);
                if ((uintptr_t)ifo == m->init_fn_id &&
                    ifo->class_id == JS_CLASS_BYTECODE_FUNCTION && !ifo->is_exotic &&
                    (uintptr_t)ifo->shape == m->init_fn_shape_id && ifo->shape->proto &&
                    (uintptr_t)ifo->shape->proto == m->fn_proto_id &&
                    ifo->shape->proto->is_prototype && !ifo->shape->proto->is_exotic &&
                    (uintptr_t)ifo->shape->proto->shape == m->fn_proto_shape_id &&
                    m->apply_slot < (uint32_t)ifo->shape->proto->shape->prop_count &&
                    get_shape_prop(ifo->shape->proto->shape)[m->apply_slot].atom == JS_ATOM_apply &&
                    (get_shape_prop(ifo->shape->proto->shape)[m->apply_slot].flags &
                     JS_PROP_TMASK) == JS_PROP_NORMAL) {
                    JSValue apv = ifo->shape->proto->prop[m->apply_slot].u.value;
                    if (JS_IsObject(apv) && (uintptr_t)JS_VALUE_GET_OBJ(apv) == m->apply_id)
                        init_b = ifo->u.func.function_bytecode;
                }
            }
        }
        if (!init_b)
            proto_obj = NULL;
    }
#ifdef QJS_TEST_CTOR_CACHE_PROBES
    if (proto_obj)
        qjs_test_ctor_cache_record_hit();
#endif
    if (!proto_obj) {
        JSProperty *pr = NULL;
        JSShapeProperty *ps = find_own_property(&pr, callee, JS_ATOM_prototype);
        if (!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value))
            return -1;
        proto_obj = JS_VALUE_GET_OBJ(pr->u.value);
        if (proto_obj->is_exotic || proto_obj->class_id != JS_CLASS_OBJECT)
            return -1;
        proto_obj->is_prototype = true;
#ifdef QJS_TEST_CTOR_CACHE_PROBES
        qjs_test_ctor_cache_record_miss();
#endif

        m->rt_id = (uintptr_t)rt;
        m->callee_id = (uintptr_t)callee;
        m->bc_id = (uintptr_t)b;
        m->bc_buf_id = (uintptr_t)b->byte_code_buf;
        m->bc_len = b->byte_code_len;
        m->bc_sig = bc_sig;
        m->callee_shape_id = (uintptr_t)callee->shape;
        m->proto_id = (uintptr_t)proto_obj;
        m->proto_shape_id = (uintptr_t)proto_obj->shape;
        m->shape_id = 0;
        m->shape_hash = 0;
        m->proto_slot = (uint32_t)(pr - callee->prop);
        m->epoch = rt->property_ic_epoch;
        m->mega_epoch = rt->property_ic_mega_epoch;
        m->init_holder_id = 0;
        m->init_holder_shape_id = 0;
        m->init_depth = 0;
        m->init_fn_id = 0;
        m->init_fn_shape_id = 0;
        m->fn_proto_id = 0;
        m->fn_proto_shape_id = 0;
        m->apply_id = 0;
        m->init_slot = 0;
        m->apply_slot = 0;
        m->tier = 4;
        m->n_fields = 0;
        m->need_undef_varref0 = 0;
        m->ret_this = 0;
        m->want_inline = 0;

        const uint8_t *buf = b->byte_code_buf;
        uint32_t len = b->byte_code_len;
        if (is_va_wrapper) {
            if (buf[1] != OP_put_loc0 || buf[2] != OP_special_object ||
                (buf[3] != OP_SPECIAL_OBJECT_ARGUMENTS &&
                 buf[3] != OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) ||
                buf[4] != OP_put_loc1 || buf[5] != OP_get_loc0 || buf[6] != OP_get_field ||
                buf[11] != OP_get_field2 || get_u32(buf + 12) != JS_ATOM_apply ||
                buf[16] != OP_get_loc0_loc1 || buf[17] != OP_call_method ||
                get_u16(buf + 18) != 2 || buf[20] != OP_return_undef) {
                return -1;
            }
            JSAtom init_atom = get_u32(buf + 7);
            JSObject *init_holder = proto_obj;
            JSProperty *init_pr = NULL, *own_apply = NULL, *proto_apply = NULL;
            JSShapeProperty *init_ps = NULL;
            uint8_t init_depth = 0;
            for (uint8_t d = 0; d < 8 && init_holder; d++) {
                if (init_holder->is_exotic || (d > 0 && !init_holder->is_prototype)) {
                    init_holder = NULL;
                    break;
                }
                init_holder->is_prototype = true;
                init_ps = find_own_property(&init_pr, init_holder, init_atom);
                if (init_ps) {
                    init_depth = (uint8_t)(d + 1);
                    break;
                }
                init_holder = init_holder->shape->proto;
            }
            if (!init_holder || !init_ps || (init_ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                !JS_IsObject(init_pr->u.value)) {
                m->tier = 0;
                return -1;
            }
            JSObject *init_fn = JS_VALUE_GET_OBJ(init_pr->u.value);
            if (init_fn->class_id != JS_CLASS_BYTECODE_FUNCTION || init_fn->is_exotic ||
                find_own_property(&own_apply, init_fn, JS_ATOM_apply)) {
                m->tier = 0;
                return -1;
            }
            JSObject *fn_proto = init_fn->shape->proto;
            if (!fn_proto || fn_proto->is_exotic) {
                m->tier = 0;
                return -1;
            }
            JSShapeProperty *apply_ps = find_own_property(&proto_apply, fn_proto, JS_ATOM_apply);
            if (!apply_ps || (apply_ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                !JS_IsObject(proto_apply->u.value)) {
                m->tier = 0;
                return -1;
            }
            JSObject *apply_obj = JS_VALUE_GET_OBJ(proto_apply->u.value);
            if (apply_obj->class_id != JS_CLASS_C_FUNCTION ||
                apply_obj->u.cfunc.cproto != JS_CFUNC_generic_magic ||
                apply_obj->u.cfunc.magic != 0 || apply_obj->u.cfunc.length != 2 ||
                apply_obj->u.cfunc.realm != ctx ||
                apply_obj->u.cfunc.c_function.generic_magic != js_function_apply) {
                m->tier = 0;
                return -1;
            }
            init_b = init_fn->u.func.function_bytecode;
            if (!FRAME_KIND(init_b) && !js_frame_win64_admit(init_b))
                FRAME_KIND(init_b) = 2;
            if (init_b->realm != ctx || !(FRAME_KIND(init_b) & 1) ||
                init_b->func_kind != JS_FUNC_NORMAL || init_b->is_derived_class_constructor ||
                init_b->arg_count > 8 || init_b->var_count > 1 || init_b->var_ref_count != 0 ||
                init_b->closure_var_count != 0 || init_b->stack_size > 8 ||
                init_b->byte_code_len > 128) {
                m->tier = 4;
                return -1;
            }
            fn_proto->is_prototype = true;
            m->init_holder_id = (uintptr_t)init_holder;
            m->init_holder_shape_id = (uintptr_t)init_holder->shape;
            m->init_depth = init_depth;
            m->init_fn_id = (uintptr_t)init_fn;
            m->init_fn_shape_id = (uintptr_t)init_fn->shape;
            m->fn_proto_id = (uintptr_t)fn_proto;
            m->fn_proto_shape_id = (uintptr_t)fn_proto->shape;
            m->apply_id = (uintptr_t)apply_obj;
            m->init_slot = (uint32_t)(init_pr - init_holder->prop);
            m->apply_slot = (uint32_t)(proto_apply - fn_proto->prop);
            m->tier = 3;
            m->n_fields = 0xFF;
        } else if (len == 1 && buf[0] == OP_return_undef && b->var_count == 0 &&
                   b->var_ref_count == 0 && b->closure_var_count == 0) {
            m->tier = 1;
        } else if (b->var_count == 1 && b->var_ref_count == 0 && len >= 3 &&
                   buf[0] == OP_push_this && buf[1] == OP_put_loc0) {
            uint32_t k = 2;
            uint8_t n_f = 0, need_vr0 = 0, ret_this = 0;
            bool ok = true;
            if (b->closure_var_count == 1) {
                if (len >= 15 && buf[2] == OP_check_ctor && buf[3] == OP_get_var_ref_check &&
                    buf[4] == 0 && buf[5] == 0 && buf[6] == OP_dup && buf[7] == OP_if_false8 &&
                    buf[8] == 6 && buf[9] == OP_get_loc0 && buf[10] == OP_swap &&
                    buf[11] == OP_call_method && buf[12] == 0 && buf[13] == 0 &&
                    buf[14] == OP_drop) {
                    need_vr0 = 1;
                    k = 15;
                } else {
                    ok = false;
                }
            } else if (b->closure_var_count == 0) {
                if (k < len && buf[k] == OP_check_ctor)
                    k++;
            } else {
                ok = false;
            }
            while (ok && k < len && buf[k] == OP_get_loc0) {
                if (k + 2 == len && buf[k + 1] == OP_return) {
                    ret_this = 1;
                    k += 2;
                    break;
                }
                if (n_f >= 16) {
                    ok = false;
                    break;
                }
                k++;
                uint8_t kind = 0;
                int32_t imm = 0;
                if (!win64_ctor_parse_val(b, buf, len, &k, &kind, &imm) || k + 5 > len ||
                    buf[k] != OP_put_field) {
                    ok = false;
                    break;
                }
                JSAtom atom = get_u32(buf + k + 1);
                k += 5;
                for (uint8_t j = 0; j < n_f; j++) {
                    if (m->atoms[j] == atom) {
                        ok = false;
                        break;
                    }
                }
                if (!ok || !win64_ctor_proto_ok(proto_obj, atom)) {
                    ok = false;
                    break;
                }
                m->src_kind[n_f] = kind;
                m->src_imm[n_f] = imm;
                m->atoms[n_f] = atom;
                n_f++;
            }
            if (ok && ((ret_this && k == len) ||
                       (!ret_this && k + 1 == len && buf[k] == OP_return_undef))) {
                m->tier = 1;
                m->n_fields = n_f;
                m->need_undef_varref0 = need_vr0;
                m->ret_this = ret_this;
            }
        }
        if (m->tier == 4 && is_kind1) {
            uint8_t ctor_pc_off = 0;
            int8_t ctor_this_loc = -1;
            if (win64_ctor_analyze_check_ctor(b, &ctor_pc_off, &ctor_this_loc)) {
                uint8_t puts = 0;
                bool has_call = false;
                for (uint32_t pos = ctor_pc_off; pos < len && puts <= 8;) {
                    uint8_t op = buf[pos];
                    uint8_t sz =
                        op < countof(js_frame_opcode_sizes) ? js_frame_opcode_sizes[op] : 0;
                    if (unlikely(!sz))
                        break;
                    if (op == OP_put_field || op == OP_define_field)
                        puts++;
                    else if (op == OP_call || op == OP_tail_call || op == OP_call_method ||
                             op == OP_tail_call_method || op == OP_apply ||
                             (op >= OP_call0 && op <= OP_call3)) {
                        has_call = true;
                        break;
                    }
                    pos += sz;
                }
                m->tier = 2;
                m->ctor_pc_off = ctor_pc_off;
                m->ctor_this_loc = ctor_this_loc;
                m->want_inline = (!has_call && puts >= 1 && puts <= 8) ? 1 : 0;
            }
        }
    }

    /* Tier 3: Prototype.js 21-byte varargs wrapper around pure this.initialize(...) */
    if (is_va_wrapper) {
        if (m->tier != 3 || !init_b)
            return -1;
        JSAtom out_atoms[16];
        JSValue out_vals[16];
        uint8_t n_f = 0;
        bool hit_unsup = false;
        if (!win64_ctor_eval_init(init_b, incoming_argc, argv, proto_obj, m, out_atoms, out_vals,
                                  &n_f, &hit_unsup)) {
            if (hit_unsup)
                m->tier = 4;
            return -1;
        }
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 3;
        state->pc = pc + 3;
        state->sp = sp;
        js_frame_begin_c(state);
        if (m->n_fields == 0xFF) {
            m->n_fields = n_f;
            if (n_f)
                memcpy(m->atoms, out_atoms, (size_t)n_f * sizeof(JSAtom));
        }
        JSShape *sh = win64_ctor_ensure_shape(ctx, rt, m, proto_obj, n_f, out_atoms);
        if (!sh) {
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        JSProperty props[16];
        props[0].u.value = JS_UNDEFINED;
        for (unsigned f = 0; f < n_f; f++)
            props[f].u.value = js_dup(out_vals[f]);
        JSValue this_obj = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, n_f ? props : NULL);
        if (JS_IsException(this_obj)) {
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        ctx->interrupt_counter -= 4;
        JSValue old_f0 = argv[-2], old_f1 = argv[-1];
        JSValue *new_sp = argv - 1;
        argv[-2] = this_obj;
        argv[-1] = JS_UNDEFINED;
        state->pc = pc + 3;
        state->sp = new_sp;
        frame->saved_sp = new_sp;
        frame->sf.cur_sp = new_sp;
        frame->sf.cur_pc = pc + 3;
        if (likely(JS_REF_COUNT(callee) > 2)) {
            JS_REF_COUNT(callee) -= 2;
        } else {
            JS_FreeValue(ctx, old_f0);
            JS_FreeValue(ctx, old_f1);
        }
        for (int i = 0; i < incoming_argc; i++) {
            JSValue a = argv[i];
            argv[i] = JS_UNDEFINED;
            if (JS_VALUE_HAS_REF_COUNT(a)) {
                void *ap = JS_VALUE_GET_PTR(a);
                if (likely(JS_REF_COUNT(ap) > 1))
                    --JS_REF_COUNT(ap);
                else
                    JS_FreeValue(ctx, a);
            }
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 0;
    }

    /* Tier 1: Direct leaf constructor object materialization */
    if (m->tier == 1 &&
        (!m->need_undef_varref0 || (callee->u.func.var_refs && callee->u.func.var_refs[0] &&
                                    JS_IsUndefined(*callee->u.func.var_refs[0]->pvalue)))) {
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 3;
        state->pc = pc + 3;
        state->sp = sp;
        js_frame_begin_c(state);
        JSShape *sh = win64_ctor_ensure_shape(ctx, rt, m, proto_obj, m->n_fields, m->atoms);
        if (!sh) {
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        JSProperty props[16];
        uint32_t moved_mask = 0;
        props[0].u.value = JS_UNDEFINED;
        for (unsigned f = 0; f < m->n_fields; f++) {
            JSValue v;
            switch (m->src_kind[f]) {
            case WIN64_CTOR_SRC_ARG: {
                uint32_t aidx = (uint32_t)m->src_imm[f];
                if (aidx < incoming_argc) {
                    if (likely(aidx < 32u && !(moved_mask & (1u << aidx)))) {
                        moved_mask |= (1u << aidx);
                        v = argv[aidx];
                    } else {
                        v = js_dup(argv[aidx]);
                    }
                } else {
                    v = JS_UNDEFINED;
                }
                break;
            }
            case WIN64_CTOR_SRC_I32:
                v = js_int32(m->src_imm[f]);
                break;
            case WIN64_CTOR_SRC_NULL:
                v = JS_NULL;
                break;
            case WIN64_CTOR_SRC_UNDEF:
                v = JS_UNDEFINED;
                break;
            case WIN64_CTOR_SRC_BOOL:
                v = JS_MKVAL(JS_TAG_BOOL, m->src_imm[f]);
                break;
            default:
                v = js_dup(b->cpool[m->src_imm[f]]);
                break;
            }
            props[f].u.value = v;
        }
        JSValue this_obj =
            JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, m->n_fields ? props : NULL);
        if (unlikely(JS_IsException(this_obj))) {
            for (uint32_t i = 0; i < incoming_argc && i < 32u; i++) {
                if (moved_mask & (1u << i))
                    argv[i] = JS_UNDEFINED;
            }
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        ctx->interrupt_counter -= 2;
        JSValue old_f0 = argv[-2], old_f1 = argv[-1];
        JSValue *new_sp = argv - 1;
        argv[-2] = this_obj;
        argv[-1] = JS_UNDEFINED;
        state->pc = pc + 3;
        state->sp = new_sp;
        frame->saved_sp = new_sp;
        frame->sf.cur_sp = new_sp;
        frame->sf.cur_pc = pc + 3;
        if (likely(JS_REF_COUNT(callee) > 2)) {
            JS_REF_COUNT(callee) -= 2;
        } else {
            JS_FreeValue(ctx, old_f0);
            JS_FreeValue(ctx, old_f1);
        }
        for (int i = 0; i < incoming_argc; i++) {
            if (likely((uint32_t)i < 32u && (moved_mask & (1u << (uint32_t)i)))) {
                argv[i] = JS_UNDEFINED;
            } else {
                JSValue a = argv[i];
                argv[i] = JS_UNDEFINED;
                if (JS_VALUE_HAS_REF_COUNT(a)) {
                    void *ap = JS_VALUE_GET_PTR(a);
                    if (likely(JS_REF_COUNT(ap) > 1))
                        --JS_REF_COUNT(ap);
                    else
                        JS_FreeValue(ctx, a);
                }
            }
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 0;
    }

    /* Tier 2: General ordinary/class bytecode constructor via shared-segment ASM execution */
    if (m->tier != 2 || !is_kind1 || !js_frame_shared_enabled(rt) ||
        unlikely(js_check_stack_overflow(rt, 4096)))
        return -1;
#ifdef QJS_DEBUGGER
    if (m->ctor_pc_off && unlikely(qjs_debug_use_debug_interp(rt)))
        return -1;
#endif

    uint8_t ctor_pc_off = m->ctor_pc_off;
    int8_t ctor_this_loc = m->ctor_this_loc;

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 3;
    state->pc = pc + 3;
    state->sp = sp;
    js_frame_begin_c(state);
    JSShape *sh = win64_ctor_ensure_shape(ctx, rt, m, proto_obj, 0, NULL);
    if (!sh) {
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    JSProperty dummy_prop;
    dummy_prop.u.value = JS_UNDEFINED;
    JSValue this_obj =
        JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, m->want_inline ? &dummy_prop : NULL);
    if (JS_IsException(this_obj)) {
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }

    /* Root this_obj in argv[-2]; argv[-1] still roots callee across the shared call. */
    JSValue old_m2 = argv[-2];
    argv[-2] = this_obj;
    if (likely(JS_REF_COUNT(callee) > 1))
        --JS_REF_COUNT(callee);
    else
        JS_FreeValue(ctx, old_m2);
    js_frame_finish_c(state);

    JSFrameSharedAnchor **slot_ptr = js_frame_shared_slot(), anchor;
    anchor.prev = *slot_ptr;
    anchor.state = state;
    anchor.kind = 0;
    unsigned char prev_active = FRAME_SHARED_ACTIVE(rt);
    FRAME_SHARED_BITS(rt) |= 4;
    *slot_ptr = &anchor;
    JSValue res = ctor_pc_off ? win64_frame_run_shared_ctor(ctx, argv[-1], argv[-2], incoming_argc,
                                                            (JSValueConst *)argv, b, &anchor,
                                                            ctor_pc_off, ctor_this_loc)
                              : js_frame_run_shared(ctx, argv[-1], argv[-2], incoming_argc,
                                                    (JSValueConst *)argv, 0, b, &anchor);
    *slot_ptr = anchor.prev;
    FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | prev_active;

    js_frame_begin_c(state);
    JSValue constructed = argv[-2];
    JSValue old_callee = argv[-1];
    argv[-2] = JS_UNDEFINED;
    argv[-1] = JS_UNDEFINED;
    if (likely(JS_REF_COUNT(callee) > 1))
        --JS_REF_COUNT(callee);
    else
        JS_FreeValue(ctx, old_callee);
    for (int i = 0; i < incoming_argc; i++) {
        JSValue a = argv[i];
        argv[i] = JS_UNDEFINED;
        if (JS_VALUE_HAS_REF_COUNT(a)) {
            void *ap = JS_VALUE_GET_PTR(a);
            if (likely(JS_REF_COUNT(ap) > 1))
                --JS_REF_COUNT(ap);
            else
                JS_FreeValue(ctx, a);
        }
    }
    if (JS_IsException(res)) {
        JS_FreeValue(ctx, constructed);
        state->sp = argv - 2;
        frame->saved_sp = argv - 2;
        frame->sf.cur_sp = argv - 2;
        state->pc = pc + 3;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    if (JS_IsObject(res)) {
        JS_FreeValue(ctx, constructed);
        constructed = res;
    } else {
        JS_FreeValue(ctx, res);
    }
    argv[-2] = constructed;
    JSValue *new_sp = argv - 1;
    state->sp = new_sp;
    frame->saved_sp = new_sp;
    frame->sf.cur_sp = new_sp;
    state->pc = pc + 3;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 0;
#endif
}

/* Tier 2 Cut H: Direct Win64 native ASM VM leaf ops for instanceof, regexp,
 * set_name, and append (eliminating interp_slow C switch trips). */
int JS_Win64InstanceOf(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue op1 = sp[-2];
    JSValue op2 = sp[-1];
    if (unlikely(JS_VALUE_GET_TAG(op2) != JS_TAG_OBJECT))
        return 3;
    JSObject *ctor = JS_VALUE_GET_OBJ(op2);
    if (unlikely(ctor->is_exotic || ctor->class_id == JS_CLASS_BOUND_FUNCTION ||
                 !JS_IsObject(ctx->function_proto) ||
                 ctor->shape->proto != JS_VALUE_GET_OBJ(ctx->function_proto) ||
                 !JS_IsFunction(ctx, op2)))
        return 3;
    JSProperty *pr = NULL;
    if (unlikely(find_own_property(&pr, ctor, JS_ATOM_Symbol_hasInstance) != NULL))
        return 3;
    JSObject *fproto = JS_VALUE_GET_OBJ(ctx->function_proto);
    if (unlikely(fproto->is_exotic))
        return 3;
    JSShapeProperty *ps = find_own_property(&pr, fproto, JS_ATOM_Symbol_hasInstance);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                 !JS_IsCFunction(ctx, pr->u.value, js_function_hasInstance, 0)))
        return 3;

    bool res = false;
    if (JS_VALUE_GET_TAG(op1) == JS_TAG_OBJECT) {
        ps = find_own_property(&pr, ctor, JS_ATOM_prototype);
        if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                     JS_VALUE_GET_TAG(pr->u.value) != JS_TAG_OBJECT))
            return 3;
        JSObject *target_proto = JS_VALUE_GET_OBJ(pr->u.value);
        JSObject *cur = JS_VALUE_GET_OBJ(op1);
        if (unlikely(cur->is_exotic))
            return 3;
        cur = cur->shape->proto;
        for (int depth = 0; depth < 8; depth++) {
            if (!cur) {
                res = false;
                goto matched;
            }
            if (cur == target_proto) {
                res = true;
                goto matched;
            }
            if (unlikely(cur->is_exotic))
                return 3;
            cur = cur->shape->proto;
        }
        return 3;
    }

matched:
    sp[-2] = js_bool(res);
    sp[-1] = JS_UNDEFINED;
    uint8_t *next_pc = pc + 1;
    state->pc = next_pc;
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    frame->sf.cur_pc = next_pc;
    if (unlikely(JS_VALUE_HAS_REF_COUNT(op1) && JS_REF_COUNT(JS_VALUE_GET_PTR(op1)) <= 1) ||
        unlikely(JS_REF_COUNT(ctor) <= 1)) {
        frame->sf.cur_sp = sp - 1;
        js_frame_begin_c(state);
        JS_FreeValue(ctx, op1);
        JS_FreeValue(ctx, op2);
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
    } else {
        if (JS_VALUE_HAS_REF_COUNT(op1))
            --JS_REF_COUNT(JS_VALUE_GET_PTR(op1));
        --JS_REF_COUNT(ctor);
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
    }
    return 2;
}

int JS_Win64RegExp(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    uint8_t *next_pc = pc + 1;
    JSValue pat = sp[-2];
    JSValue bc = sp[-1];
    sp[-2] = JS_UNDEFINED;
    sp[-1] = JS_UNDEFINED;
    state->sp = sp - 2;
    frame->saved_sp = sp - 2;
    frame->sf.cur_sp = sp - 2;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
    JSValue re = js_regexp_constructor_internal(ctx, JS_UNDEFINED, pat, bc);
    if (unlikely(JS_IsException(re))) {
        state->pc = next_pc;
        state->sp = sp - 2;
        frame->saved_sp = sp - 2;
        frame->sf.cur_sp = sp - 2;
        frame->sf.cur_pc = next_pc;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    sp[-2] = re;
    state->pc = next_pc;
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

int JS_Win64SetName(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSAtom atom = get_u32(pc + 1);
    uint8_t *next_pc = pc + 5;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
    int ret = JS_DefineObjectName(ctx, sp[-1], atom, JS_PROP_CONFIGURABLE);
    if (unlikely(ret < 0)) {
        state->pc = next_pc;
        state->sp = sp;
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = next_pc;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    state->pc = next_pc;
    state->sp = sp;
    frame->saved_sp = sp;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

int JS_Win64Append(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    uint8_t *next_pc = pc + 1;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
    js_frame_begin_c(state);
    int ret = js_append_enumerate(ctx, sp);
    if (unlikely(ret < 0)) {
        state->pc = next_pc;
        state->sp = sp;
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = next_pc;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    JSValue src = sp[-1];
    sp[-1] = JS_UNDEFINED;
    JS_FreeValue(ctx, src);
    state->pc = next_pc;
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

/* Native Property IC & own-bytecode control block (80-byte ABI).
 * Byte 0: tail mode (1 = tail ON, 2 = OFF, 4 = PIC-only no tail)
 * Byte 5 (reserved[3]): PIC dispatch active (1 = native PIC ON, 2 = OFF) */
struct JSFrameOwnBytecodeState {
    unsigned char mode;
    unsigned char initialized;
    unsigned char reserved[6];
    uint64_t counts[9];
};

struct JSFrameOwnBytecodeState JS_FrameOwnBytecodeData = {0};

static void qjs_win64_own_bytecode_apply_mode(unsigned char mode)
{
    unsigned char pic_active = (mode == 1 || mode == 4) ? 1 : 2;
    JS_FrameOwnBytecodeData.mode = mode;
    JS_FrameOwnBytecodeData.reserved[1] =
        (pic_active == 1 && getenv("QJS_DISABLE_BORROWED_FIELD") == NULL) ? 1 : 2;
    JS_FrameOwnBytecodeData.reserved[3] = pic_active;
    JS_FrameOwnBytecodeData.initialized = 1;
}

static void qjs_win64_own_bytecode_set_tail(int enabled)
{
#ifdef QJS_PROPERTY_IC
    /* Win64 source-level VM uses PIC-only mode (zero tail copy overhead) when
     * Property IC is enabled, regardless of tail toggle, unless PIC is disabled. */
    (void)enabled;
    int pic_disabled = (qjs_turbo_default_property_ic_mode() != 1);
    qjs_win64_own_bytecode_apply_mode(pic_disabled ? 2 : 4);
#else
    (void)enabled;
    qjs_win64_own_bytecode_apply_mode(2);
#endif
}

static int qjs_win64_own_bytecode_tail_active(void)
{
    return JS_FrameOwnBytecodeData.mode == 1 ? 1 : 0;
}

static void qjs_win64_own_bytecode_init(void)
{
    if (!JS_FrameOwnBytecodeData.initialized) {
#ifdef QJS_PROPERTY_IC
        int pic_disabled = (qjs_turbo_default_property_ic_mode() != 1);
        qjs_win64_own_bytecode_apply_mode(pic_disabled ? 2 : 4);
#else
        qjs_win64_own_bytecode_apply_mode(2);
#endif
    }
    qjs_turbo_register_own_bytecode_hooks(qjs_win64_own_bytecode_set_tail,
                                          qjs_win64_own_bytecode_tail_active);
}

#if defined(_MSC_VER)
#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU")) void (*const qjs_win64_own_bytecode_ctor)(void) =
    qjs_win64_own_bytecode_init;
#pragma comment(linker, "/include:qjs_win64_own_bytecode_ctor")
#else
__attribute__((constructor)) static void qjs_win64_own_bytecode_ctor(void)
{
    qjs_win64_own_bytecode_init();
}
#endif
