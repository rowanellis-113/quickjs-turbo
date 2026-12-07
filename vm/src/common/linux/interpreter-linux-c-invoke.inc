/* SysV C invocation owns a real C SF and a typed shared host anchor. The
 * register VM caches this thread's compiler-managed TLS slot in its existing
 * activation scratch word; no ELF TLS offsets are guessed by assembly. MIT. */
#include <stdatomic.h>
__attribute__((visibility("hidden"))) _Atomic unsigned char JS_LinuxCInvokeControl;
__attribute__((visibility("hidden"))) _Atomic unsigned char JS_LinuxNumericControl;
__attribute__((visibility("hidden"))) _Atomic unsigned char JS_LinuxBuiltinControl;
_Static_assert(sizeof(JSFrameRegisterState) == 168 && offsetof(JSFrameRegisterState, frame) == 0 &&
                   offsetof(JSFrameRegisterState, used_bytes) == 32 &&
                   offsetof(JSFrameRegisterState, result) == 40 &&
                   offsetof(JSFrameRegisterState, rt) == 56 &&
                   offsetof(JSFrameRegisterState, committed_bytes) == 64 &&
                   offsetof(JSFrameRegisterState, native_stack_limit) == 72 &&
                   offsetof(JSFrameRegisterState, shared_stack_limit) == 80 &&
                   offsetof(JSFrameRegisterState, exception_pending) == 160,
               "Linux release invocation state contract");

typedef struct JSLinuxCInvokeFrame {
    JSStackFrame sf;
    uintptr_t dispatch, caller_context;
    int argc;
    unsigned char active, reserved;
    uint16_t formal;
} JSLinuxCInvokeFrame;
_Static_assert(sizeof(JSLinuxCInvokeFrame) == 104 &&
                   offsetof(JSLinuxCInvokeFrame, dispatch) == 80 &&
                   offsetof(JSLinuxCInvokeFrame, caller_context) == 88 &&
                   offsetof(JSLinuxCInvokeFrame, argc) == 96 &&
                   offsetof(JSLinuxCInvokeFrame, active) == 100 &&
                   offsetof(JSLinuxCInvokeFrame, formal) == 102,
               "Linux native C invocation frame contract");
typedef JSValue (*JSLinuxGenericC)(JSContext *, JSValueConst, int, JSValueConst *);
typedef JSValue (*JSLinuxMagicC)(JSContext *, JSValueConst, int, JSValueConst *, int);
typedef double (*JSLinuxUnaryC)(double);
typedef double (*JSLinuxBinaryC)(double, double);
_Static_assert(__builtin_types_compatible_p(__typeof__(((JSCFunctionType *)0)->generic),
                                            JSLinuxGenericC) &&
                   __builtin_types_compatible_p(__typeof__(((JSCFunctionType *)0)->generic_magic),
                                                JSLinuxMagicC),
               "Actual generic and magic SysV C function types");
_Static_assert(__builtin_types_compatible_p(__typeof__(((JSCFunctionType *)0)->f_f),
                                            JSLinuxUnaryC) &&
                   __builtin_types_compatible_p(__typeof__(((JSCFunctionType *)0)->f_f_f),
                                                JSLinuxBinaryC),
               "Actual primitive numeric SysV C function types");
_Static_assert(__builtin_types_compatible_p(__typeof__(&js_array_push), JSLinuxMagicC),
               "Dense push identity is the actual original magic function");
extern __typeof__(js_array_push) qjs_linux_core_js_array_push
    __attribute__((alias("js_array_push"), visibility("hidden")));
_Static_assert(__builtin_types_compatible_p(__typeof__(&js_math_imul), JSLinuxGenericC),
               "Math.imul identity is the actual original generic function");
extern __typeof__(js_math_imul) qjs_linux_core_js_math_imul
    __attribute__((alias("js_math_imul"), visibility("hidden")));
_Static_assert(__builtin_types_compatible_p(__typeof__(&js_math_min_max), JSLinuxMagicC),
               "Math.min/max identity is the actual original magic function");
extern __typeof__(js_math_min_max) qjs_linux_core_js_math_min_max
    __attribute__((alias("js_math_min_max"), visibility("hidden")));
_Static_assert(__builtin_types_compatible_p(__typeof__(&js_string_charCodeAt), JSLinuxGenericC),
               "String.charCodeAt identity is the actual original generic function");
extern __typeof__(js_string_charCodeAt) qjs_linux_core_js_string_charCodeAt
    __attribute__((alias("js_string_charCodeAt"), visibility("hidden")));
_Static_assert(__builtin_types_compatible_p(__typeof__(&js_object_create), JSLinuxGenericC),
               "Object.create identity is the actual original generic function");
extern __typeof__(js_object_create) qjs_linux_core_js_object_create
    __attribute__((alias("js_object_create"), visibility("hidden")));
_Static_assert(__builtin_types_compatible_p(__typeof__(&js_reflect_apply), JSLinuxGenericC),
               "Reflect.apply identity is the actual original generic function");
extern __typeof__(js_reflect_apply) qjs_linux_core_js_reflect_apply
    __attribute__((alias("js_reflect_apply"), visibility("hidden")));
_Static_assert(JS_TAG_NULL == 2 && JS_TAG_STRING == -7 && JS_CLASS_BOUND_FUNCTION == 14 &&
                   JS_CFUNC_constructor_or_func == 4,
               "Linux host extra fast-lane tag/class/cproto contract");

static inline bool js_linux_host_stack_ok(JSFrameRegisterState *state, JSRuntime *rt, size_t need)
{
    if (likely(!rt->stack_limit))
        return true;
    size_t extra = state->used_bytes > state->committed_bytes
                       ? (state->used_bytes - state->committed_bytes)
                       : 0;
    return !js_check_stack_overflow(rt, extra + need);
}

/* Cold host fast lane for JS_CLASS_BOUND_FUNCTION, JS_CFUNC_constructor_or_func
 * (String/Number/Boolean), Object.create(null) inline 4-slot alloc, and Reflect.apply. */
__attribute__((visibility("hidden"), section(".text.qjs_linux_cold"), noipa)) int
JS_LinuxHostExtraFast(JSFrameRegisterState *state, JSValue *argv, int argc, bool method)
{
    JSContext *ctx = state->frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    if (likely(JS_VALUE_GET_TAG(argv[-1]) == JS_TAG_OBJECT && ctx->interrupt_counter > 2 &&
               !rt->dump_flags && FRAME_REGISTER_STATE(rt) == 1 &&
               rt->current_stack_frame == &state->frame->sf &&
               js_linux_host_stack_ok(state, rt, 512))) {
        JSObject *fn = JS_VALUE_GET_OBJ(argv[-1]);
        uint16_t cid = fn->class_id;
        if (cid == JS_CLASS_C_FUNCTION) {
            uint8_t cproto = fn->u.cfunc.cproto;
            if (cproto == JS_CFUNC_constructor_or_func) {
                void *fp = (void *)fn->u.cfunc.c_function.constructor;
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
            } else if (cproto == JS_CFUNC_generic && fn->u.cfunc.realm == ctx) {
                void *fp = (void *)fn->u.cfunc.c_function.generic;
                if (fp == (void *)js_string_fromCharCode && argc == 1 &&
                    JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT) {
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
                if (fp == (void *)js_object_create && argc == 1 && JS_IsNull(argv[0])) {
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
                if (fp == (void *)js_reflect_apply && argc >= 3 && JS_IsObject(argv[0]) &&
                    JS_IsObject(argv[2]) && js_frame_shared_enabled(rt) &&
                    !(FRAME_SHARED_BITS(rt) & 8) && FRAME_STATE(rt) == 1 &&
                    js_linux_host_stack_ok(state, rt, 4096)) {
                    JSObject *target_obj = JS_VALUE_GET_OBJ(argv[0]);
                    JSObject *arg_obj = JS_VALUE_GET_OBJ(argv[2]);
                    if (likely(arg_obj->fast_array &&
                               (arg_obj->class_id == JS_CLASS_ARRAY ||
                                arg_obj->class_id == JS_CLASS_ARGUMENTS) &&
                               target_obj->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                        uint32_t arr_len = arg_obj->u.array.count;
                        bool len_ok = false;
                        if (arg_obj->shape->prop_count <= 32) {
                            JSShapeProperty *props = get_shape_prop(arg_obj->shape);
                            for (int pi = 0; pi < arg_obj->shape->prop_count; pi++) {
                                if (props[pi].atom == JS_ATOM_length) {
                                    JSValue lv = arg_obj->prop[pi].u.value;
                                    if ((props[pi].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                        JS_VALUE_GET_TAG(lv) == JS_TAG_INT &&
                                        JS_VALUE_GET_INT(lv) >= 0 &&
                                        (uint32_t)JS_VALUE_GET_INT(lv) == arr_len) {
                                        len_ok = true;
                                    }
                                    break;
                                }
                            }
                        }
                        if (likely(len_ok && arr_len <= 16u)) {
                            JSFunctionBytecode *tb = target_obj->u.func.function_bytecode;
                            if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
                                       !tb->is_derived_class_constructor && FRAME_SUPPORTED(tb))) {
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
                                JSValue res =
                                    js_frame_run_shared(ctx, argv[0], argv[1], (int)arr_len,
                                                        (JSValueConst *)arg_obj->u.array.u.values,
                                                        JS_CALL_FLAG_COPY_ARGV, tb, &anchor);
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
            }
        } else if (cid == JS_CLASS_BOUND_FUNCTION && js_frame_shared_enabled(rt) &&
                   !(FRAME_SHARED_BITS(rt) & 8) && FRAME_STATE(rt) == 1 &&
                   js_linux_host_stack_ok(state, rt, 4096)) {
            JSBoundFunction *bf = fn->u.bound_function;
            if (likely(bf && bf->argc <= 4 && argc <= 8 &&
                       JS_VALUE_GET_TAG(bf->func_obj) == JS_TAG_OBJECT)) {
                JSObject *target_obj = JS_VALUE_GET_OBJ(bf->func_obj);
                if (likely(target_obj->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                    JSFunctionBytecode *tb = target_obj->u.func.function_bytecode;
                    if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
                               !tb->is_derived_class_constructor && FRAME_SUPPORTED(tb))) {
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
    }
    return JS_FrameInterpHostShared(state, argv, argc, method);
}

/* The slower primitive trampoline is an independent component control. Its
 * caller has checked exact prototypes and INT/FLOAT arguments before commit;
 * original coercing/missing-argument cases keep the complete core boundary. */
__attribute__((visibility("hidden"), section(".text.qjs_linux_numeric"), noipa)) JSValue
JS_LinuxNumericTrampoline(JSStackFrame *sf)
{
    JSObject *function = JS_VALUE_GET_OBJ(sf->cur_func);
    JSValueConst *args = sf->arg_buf;
    double a = JS_VALUE_GET_TAG(args[0]) == JS_TAG_INT ? JS_VALUE_GET_INT(args[0])
                                                       : JS_VALUE_GET_FLOAT64(args[0]);
    if (function->u.cfunc.cproto == JS_CFUNC_f_f)
        return js_number(function->u.cfunc.c_function.f_f(a));
    double b = JS_VALUE_GET_TAG(args[1]) == JS_TAG_INT ? JS_VALUE_GET_INT(args[1])
                                                       : JS_VALUE_GET_FLOAT64(args[1]);
    return js_number(function->u.cfunc.c_function.f_f_f(a, b));
}

__attribute__((visibility("hidden"), noipa)) void *JS_LinuxCInvokeInit(JSFrameRegisterState *state)
{
    unsigned char mode = atomic_load_explicit(&JS_LinuxCInvokeControl, memory_order_relaxed);
    if (!mode) {
        unsigned char expected = 0;
        mode = getenv("QJS_DISABLE_C_INVOKE") ? 2 : 1;
        if (!atomic_compare_exchange_strong_explicit(&JS_LinuxCInvokeControl, &expected, mode,
                                                     memory_order_relaxed, memory_order_relaxed))
            mode = expected;
    }
    if (mode != 1 || !js_frame_shared_enabled(state->rt) || (FRAME_SHARED_BITS(state->rt) & 8))
        return NULL;
    if (!atomic_load_explicit(&JS_LinuxNumericControl, memory_order_relaxed)) {
        unsigned char expected = 0;
        unsigned char desired = 128 | (getenv("QJS_DISABLE_NATIVE_NUMERIC_INVOKE") ? 0 : 1) |
                                (getenv("QJS_DISABLE_NUMERIC_TRAMPOLINE") ? 0 : 2);
        atomic_compare_exchange_strong_explicit(&JS_LinuxNumericControl, &expected, desired,
                                                memory_order_relaxed, memory_order_relaxed);
    }
    if (!atomic_load_explicit(&JS_LinuxBuiltinControl, memory_order_relaxed)) {
        unsigned char expected = 0;
        unsigned char desired = getenv("QJS_DISABLE_NATIVE_SLICE") ||
                                        getenv("QJS_DISABLE_NATIVE_CALL_LINK") ||
                                        getenv("QJS_DISABLE_NATIVE_VM_BRIDGE")
                                    ? 2
                                : getenv("QJS_DISABLE_NATIVE_FRAME_ARENA")    ? 3
                                : getenv("QJS_DISABLE_NATIVE_FRAME_REUSE")    ? 4
                                : getenv("QJS_DISABLE_NATIVE_FRAME_LIFETIME") ? 5
                                                                              : 1;
        if (getenv("QJS_DISABLE_NATIVE_NUMBER_FRAME"))
            desired |= 32;
        atomic_compare_exchange_strong_explicit(&JS_LinuxBuiltinControl, &expected, desired,
                                                memory_order_relaxed, memory_order_relaxed);
    }
    return js_frame_shared_slot();
}

#include "src/common/linux/interpreter-linux-builtin.inc"
