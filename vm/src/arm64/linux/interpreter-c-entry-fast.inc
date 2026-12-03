/* Release-flattened AAPCS64 C invocation with Zero-SF builtins and retained ABI symbols. MIT. */
#define ARM_C_ENTRY __attribute__((visibility("hidden"), section(".text.qjs_arm_c_entry"), noipa))
__attribute__((visibility("hidden"))) void *const qjs_fast_core_js_math_min_max =
    (void *)(uintptr_t)&js_math_min_max;
__attribute__((visibility("hidden"))) void *const qjs_fast_core_js_math_imul =
    (void *)(uintptr_t)&js_math_imul;
typedef struct JSAArch64CInvokeScope {
    JSLinuxCInvokeFrame frame;
    JSFrameSharedAnchor anchor;
    JSFrameSharedAnchor **slot;
} JSAArch64CInvokeScope;
__attribute__((visibility("hidden"), used))
const uintptr_t qjs_aarch64_c_entry_geometry[] = {sizeof(JSLinuxCInvokeFrame),
                                                  _Alignof(JSLinuxCInvokeFrame),
                                                  sizeof(JSAArch64CInvokeScope),
                                                  _Alignof(JSAArch64CInvokeScope),
                                                  offsetof(JSAArch64CInvokeScope, anchor),
                                                  offsetof(JSAArch64CInvokeScope, slot),
                                                  sizeof(JSLinuxBuiltinView),
                                                  _Alignof(JSLinuxBuiltinView),
                                                  offsetof(JSLinuxBuiltinView, anchor),
                                                  offsetof(JSLinuxBuiltinView, slot),
                                                  offsetof(JSLinuxBuiltinView, active),
                                                  offsetof(JSLinuxBuiltinView, transient_segment),
                                                  sizeof(JSFrameRegisterState),
                                                  sizeof(JSFrame)};

static inline bool arm_host_stack_ok(JSFrameRegisterState *state, JSRuntime *rt, size_t need)
{
    if (likely(!rt->stack_limit))
        return true;
    size_t extra = state->used_bytes > state->committed_bytes
                       ? (state->used_bytes - state->committed_bytes)
                       : 0;
    return !js_check_stack_overflow(rt, extra + need);
}
static inline void js_arm_c_publish(JSFrameRegisterState *state, JSAArch64CInvokeScope *scope,
                                    JSValue *argv, int argc, int visible)
{
    JSRuntime *rt = state->rt;
    scope->frame.sf.prev_frame = rt->current_stack_frame;
    scope->frame.sf.cur_func = argv[-1];
    scope->frame.sf.arg_buf = argv;
    scope->frame.sf.var_buf = NULL;
    scope->frame.sf.var_refs = NULL;
    scope->frame.sf.cur_pc = NULL;
    scope->frame.sf.var_ref_count = 0;
    scope->frame.sf.arg_count = visible;
    scope->frame.sf.is_strict_mode = false;
    scope->frame.sf.is_constructor = false;
    scope->frame.sf.cur_sp = NULL;
    scope->frame.sf.cur_gc_obj = NULL;
    scope->frame.argc = argc;
    scope->frame.active = FRAME_SHARED_ACTIVE(rt);
    scope->slot = js_frame_shared_slot();
    scope->anchor.prev = *scope->slot;
    scope->anchor.state = state;
    scope->anchor.kind = 0;
    rt->current_stack_frame = &scope->frame.sf;
    FRAME_SHARED_BITS(rt) |= 4;
    *scope->slot = &scope->anchor;
}
static inline JSValue js_arm_c_restore(JSFrameRegisterState *state, JSAArch64CInvokeScope *scope,
                                       JSValue result)
{
    JSRuntime *rt = state->rt;
    state->exception_pending = JS_IsException(result);
    if (unlikely(state->exception_pending))
        state->result = result;
    *scope->slot = scope->anchor.prev;
    FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | scope->frame.active;
    rt->current_stack_frame = scope->frame.sf.prev_frame;
    js_frame_finish_c(state);
    return result;
}
static inline void js_arm_c_observe(unsigned kind, unsigned proto)
{
    (void)kind;
    (void)proto;
}
static inline bool js_arm_dense_pop(JSObject *function, JSValue receiver, int argc, bool method,
                                    JSValue *out)
{
    JSObject *p;
    JSShapeProperty *length;
    uint32_t n;
    if (argc || !method || function->u.cfunc.cproto != JS_CFUNC_generic_magic ||
        function->u.cfunc.length || function->u.cfunc.magic ||
        function->u.cfunc.c_function.generic_magic != JS_FrameDenseArrayPop ||
        atomic_load_explicit(&JS_LinuxDensePopControl, memory_order_relaxed) != 1 ||
        atomic_load_explicit(&JS_LinuxDensePopLeafControl, memory_order_relaxed) != 1 ||
        JS_VALUE_GET_TAG(receiver) != JS_TAG_OBJECT)
        return false;
    p = JS_VALUE_GET_OBJ(receiver);
    if (p->class_id != JS_CLASS_ARRAY || !p->fast_array || !p->extensible)
        return false;
    length = &get_shape_prop(p->shape)[0];
    n = p->u.array.count;
    if (length->atom != JS_ATOM_length || length->flags != (JS_PROP_WRITABLE | JS_PROP_LENGTH) ||
        JS_VALUE_GET_TAG(p->prop[0].u.value) != JS_TAG_INT || n > INT32_MAX ||
        (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value) != n)
        return false;
    if (!n)
        *out = JS_UNDEFINED;
    else {
        *out = p->u.array.u.values[--n];
        p->u.array.count = n;
        p->prop[0].u.value = js_int32(n);
    }
    return true;
}
static __attribute__((noinline, cold)) JSValue js_arm_generic_invoke_padded(
    JSFrameRegisterState *state, JSValue *argv, int argc, bool method, unsigned formal)
{
    JSObject *function = JS_VALUE_GET_OBJ(argv[-1]);
    JSContext *caller = state->frame->bytecode->realm;
    JSValue receiver = method ? argv[-2] : JS_UNDEFINED;
    JSAArch64CInvokeScope scope;
    JSValue result;
    JSValue *args = alloca(sizeof(JSValue) * formal);
    for (unsigned i = 0; i < (unsigned)argc; i++)
        args[i] = argv[i];
    for (unsigned i = (unsigned)argc; i < formal; i++)
        args[i] = JS_UNDEFINED;
    --caller->interrupt_counter;
    js_arm_c_publish(state, &scope, argv, argc, (int)formal);
    scope.frame.sf.arg_buf = args;
    js_arm_c_observe(0, function->u.cfunc.cproto);
    if (function->u.cfunc.cproto == JS_CFUNC_generic)
        result =
            function->u.cfunc.c_function.generic(function->u.cfunc.realm, receiver, argc, vc(args));
    else
        result = function->u.cfunc.c_function.generic_magic(function->u.cfunc.realm, receiver, argc,
                                                            vc(args), function->u.cfunc.magic);
    return js_arm_c_restore(state, &scope, result);
}
static inline __attribute__((always_inline)) JSValue
js_arm_generic_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method)
{
    JSObject *function = JS_VALUE_GET_OBJ(argv[-1]);
    unsigned formal = function->u.cfunc.length;
    if (unlikely((unsigned)argc < formal))
        return js_arm_generic_invoke_padded(state, argv, argc, method, formal);
    JSContext *caller = state->frame->bytecode->realm;
    JSValue receiver = method ? argv[-2] : JS_UNDEFINED;
    JSAArch64CInvokeScope scope;
    JSValue result;
    --caller->interrupt_counter;
    js_arm_c_publish(state, &scope, argv, argc, argc);
    js_arm_c_observe(0, function->u.cfunc.cproto);
    if (likely(function->u.cfunc.cproto == JS_CFUNC_generic)) {
        result =
            function->u.cfunc.c_function.generic(function->u.cfunc.realm, receiver, argc, vc(argv));
    } else if (!unlikely(argc == 0 && method &&
                         js_arm_dense_pop(function, receiver, argc, method, &result))) {
        result = function->u.cfunc.c_function.generic_magic(function->u.cfunc.realm, receiver, argc,
                                                            vc(argv), function->u.cfunc.magic);
    }
    return js_arm_c_restore(state, &scope, result);
}
static inline __attribute__((always_inline)) JSValue
js_arm_numeric_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method)
{
    (void)method;
    JSObject *function = JS_VALUE_GET_OBJ(argv[-1]);
    JSRuntime *rt = state->rt;
    unsigned control = atomic_load_explicit(&JS_LinuxNumericControl, memory_order_relaxed);
    if (likely((control & 1) && !rt->dump_flags)) {
        --state->frame->bytecode->realm->interrupt_counter;
        double a = JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0])
                                                           : JS_VALUE_GET_FLOAT64(argv[0]);
        JSValue result;
        if (function->u.cfunc.cproto == JS_CFUNC_f_f)
            result = js_number(function->u.cfunc.c_function.f_f(a));
        else {
            double b = JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[1])
                                                               : JS_VALUE_GET_FLOAT64(argv[1]);
            result = js_number(function->u.cfunc.c_function.f_f_f(a, b));
        }
        state->exception_pending = false;
        return result;
    }
    JSAArch64CInvokeScope scope;
    JSValue result;
    --state->frame->bytecode->realm->interrupt_counter;
    js_arm_c_publish(state, &scope, argv, argc, argc);
    js_arm_c_observe(control & 1 ? 1 : 2, function->u.cfunc.cproto);
    if (control & 1) {
        double a = JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0])
                                                           : JS_VALUE_GET_FLOAT64(argv[0]);
        if (function->u.cfunc.cproto == JS_CFUNC_f_f)
            result = js_number(function->u.cfunc.c_function.f_f(a));
        else {
            double b = JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[1])
                                                               : JS_VALUE_GET_FLOAT64(argv[1]);
            result = js_number(function->u.cfunc.c_function.f_f_f(a, b));
        }
    } else
        result = JS_LinuxNumericTrampoline(&scope.frame.sf);
    return js_arm_c_restore(state, &scope, result);
}
static inline __attribute__((always_inline)) JSValue
js_arm_builtin_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method)
{
    JSRuntime *rt = state->rt;
    JSLinuxBuiltinView stack, *view = NULL;
    JSValue receiver = method ? argv[-2] : JS_UNDEFINED;
    JSValue result;
    unsigned mode = atomic_load_explicit(&JS_LinuxBuiltinControl, memory_order_relaxed) & 7;
    if (mode != 3) {
        if (mode == 1 && state->arities == (uintptr_t)state->frame &&
            (FRAME_FLAGS(state->frame) & FRAME_FLAG_C_WINDOW)) {
            view = (JSLinuxBuiltinView *)(uintptr_t)state->pushes;
            view->transient_segment = NULL;
        } else
            view = JS_LinuxBuiltinPrepare(state);
    }
    if (!view) {
        view = &stack;
        view->transient_segment = NULL;
    }
    --state->frame->bytecode->realm->interrupt_counter;
    view->sf.prev_frame = rt->current_stack_frame;
    view->sf.cur_func = argv[-1];
    view->sf.arg_buf = argv;
    view->sf.var_buf = &receiver;
    view->sf.var_refs = NULL;
    view->sf.cur_pc = NULL;
    view->sf.cur_sp = NULL;
    view->sf.cur_gc_obj = NULL;
    view->sf.var_ref_count = 0;
    view->sf.arg_count = argc;
    view->sf.is_strict_mode = false;
    view->sf.is_constructor = false;
    view->slot = js_frame_shared_slot();
    view->anchor.prev = *view->slot;
    view->anchor.state = state;
    view->anchor.kind = 0;
    view->active = FRAME_SHARED_ACTIVE(rt);
    rt->current_stack_frame = &view->sf;
    FRAME_SHARED_BITS(rt) |= 4;
    *view->slot = &view->anchor;
    js_arm_c_observe(view->transient_segment ? 4
                     : view == &stack        ? 3
                                             : 7,
                     JS_VALUE_GET_OBJ(argv[-1])->u.cfunc.cproto);
    JS_LinuxBuiltinRun(&view->sf, &result);
    state->exception_pending = JS_IsException(result);
    if (unlikely(state->exception_pending))
        state->result = result;
    *view->slot = view->anchor.prev;
    FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | view->active;
    rt->current_stack_frame = view->sf.prev_frame;
    if (view->transient_segment) {
        view->transient_segment->used -= sizeof(*view);
        js_frame_charge_stack(rt, (size_t)0 - sizeof(*view));
    }
    js_frame_finish_c(state);
    return result;
}
/* Zero-JSStackFrame fast leaves for pure / allocating non-reentrant C builtins.
 * Never allocates a JSStackFrame or touches the shared TLS anchor slot. */
static inline __attribute__((always_inline)) bool
js_arm_zero_sf_builtin(JSFrameRegisterState *state, JSContext *ctx, JSRuntime *rt,
                       JSObject *function, JSValue *argv, int argc, bool method, unsigned proto,
                       unsigned bcontrol, JSValue *out_res)
{
    if (unlikely(rt->dump_flags || function->u.cfunc.realm != ctx))
        return false;
    void *fp = (void *)function->u.cfunc.c_function.generic;
    if (proto == JS_CFUNC_generic_magic) {
        if (method) {
            if ((fp == (void *)js_map_get || fp == (void *)js_map_has) &&
                JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSObject *mobj = JS_VALUE_GET_OBJ(argv[-2]);
                int magic = function->u.cfunc.magic;
                if (likely(mobj->class_id == (uint16_t)(JS_CLASS_MAP + magic) &&
                           mobj->u.map_state != NULL && arm_host_stack_ok(state, rt, 256))) {
                    JSValueConst key =
                        argc >= 1 ? map_normalize_key_const(ctx, argv[0]) : JS_UNDEFINED;
                    int ktag = JS_VALUE_GET_TAG(key);
                    if (likely(ktag == JS_TAG_STRING || ktag == JS_TAG_OBJECT ||
                               ktag == JS_TAG_INT || ktag == JS_TAG_SYMBOL)) {
                        uint32_t raw_h;
                        JSMapRecord *mr =
                            js_map_find_record_hash(ctx, mobj->u.map_state, key, &raw_h);
                        --ctx->interrupt_counter;
                        *out_res = (fp == (void *)js_map_get)
                                       ? (mr ? js_dup(mr->value) : JS_UNDEFINED)
                                       : js_bool(mr != NULL);
                        state->exception_pending = false;
                        return true;
                    }
                }
            } else if (fp == (void *)js_map_set && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSObject *mobj = JS_VALUE_GET_OBJ(argv[-2]);
                int magic = function->u.cfunc.magic;
                JSMapState *ms = mobj->u.map_state;
                if (likely(mobj->class_id == (uint16_t)(JS_CLASS_MAP + magic) && ms != NULL &&
                           arm_host_stack_ok(state, rt, 256))) {
                    JSValueConst key =
                        argc >= 1 ? map_normalize_key_const(ctx, argv[0]) : JS_UNDEFINED;
                    if (likely(!ms->is_weak || is_valid_weakref_target(key))) {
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
                                --ctx->interrupt_counter;
                                state->result = JS_EXCEPTION;
                                state->exception_pending = true;
                                *out_res = JS_EXCEPTION;
                                return true;
                            }
                            mr->value = js_dup(val);
                        }
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        --ctx->interrupt_counter;
                        state->exception_pending = false;
                        *out_res = js_dup(argv[-2]);
                        return true;
                    }
                }
            } else if (fp == (void *)js_map_delete && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT) {
                JSObject *mobj = JS_VALUE_GET_OBJ(argv[-2]);
                int magic = function->u.cfunc.magic;
                JSMapState *ms = mobj->u.map_state;
                if (likely(mobj->class_id == (uint16_t)(JS_CLASS_MAP + magic) && ms != NULL &&
                           arm_host_stack_ok(state, rt, 256))) {
                    JSValueConst key =
                        argc >= 1 ? map_normalize_key_const(ctx, argv[0]) : JS_UNDEFINED;
                    uint32_t raw_h;
                    JSMapRecord *mr = js_map_find_record_hash(ctx, ms, key, &raw_h);
                    if (!mr) {
                        --ctx->interrupt_counter;
                        state->exception_pending = false;
                        *out_res = JS_FALSE;
                        return true;
                    }
                    JSFrame *frame = state->frame;
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    map_delete_record(rt, ms, mr);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    --ctx->interrupt_counter;
                    state->exception_pending = false;
                    *out_res = JS_TRUE;
                    return true;
                }
            } else if (fp == (void *)js_number_toString && !(bcontrol & 32)) {
                int rtag = JS_VALUE_GET_TAG(argv[-2]);
                if (likely(rtag == JS_TAG_INT || rtag == JS_TAG_FLOAT64)) {
                    int base = -1;
                    if (function->u.cfunc.magic || argc == 0 || JS_IsUndefined(argv[0])) {
                        base = 10;
                    } else if (JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT) {
                        int b = JS_VALUE_GET_INT(argv[0]);
                        if (b >= 2 && b <= 36)
                            base = b;
                    }
                    if (likely(base > 0 && arm_host_stack_ok(state, rt, 256))) {
                        JSFrame *frame = state->frame;
                        JSValue res;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        if (rtag == JS_TAG_INT) {
                            if (likely(base == 10)) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
                                res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(argv[-2]));
#else
                                char buf[16];
                                int len = (int)i32toa(buf, JS_VALUE_GET_INT(argv[-2]));
                                res = js_new_string8_len(ctx, buf, len);
#endif
                            } else {
                                char buf1[70];
                                int len = i64toa_radix(buf1, JS_VALUE_GET_INT(argv[-2]), base);
                                res = js_new_string8_len(ctx, buf1, len);
                            }
                        } else {
                            int flags =
                                JS_DTOA_FORMAT_FREE | (base != 10 ? JS_DTOA_EXP_DISABLED : 0);
                            res = js_dtoa2(ctx, JS_VALUE_GET_FLOAT64(argv[-2]), base, 0, flags);
                        }
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        --ctx->interrupt_counter;
                        state->exception_pending = JS_IsException(res);
                        if (unlikely(state->exception_pending))
                            state->result = res;
                        *out_res = res;
                        return true;
                    }
                }
            } else if (fp == (void *)js_string_indexOf && function->u.cfunc.magic == 0 &&
                       argc >= 1 && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING &&
                       (argc < 2 || JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT ||
                        JS_IsUndefined(argv[1]))) {
                JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
                if (likely(!p->is_wide_char && !p1->is_wide_char &&
                           arm_host_stack_ok(state, rt, 256))) {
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
                            const uint8_t *hit =
                                (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                            if (!hit)
                                break;
                            if (v_len == 1 || memcmp(hit + 1, s1 + 1, (size_t)(v_len - 1)) == 0) {
                                ret = (int)(hit - s);
                                break;
                            }
                            cur = hit + 1;
                        }
                    }
                    --ctx->interrupt_counter;
                    state->exception_pending = false;
                    *out_res = js_int32(ret);
                    return true;
                }
            }
        }
        if (fp == (void *)js_math_min_max && argc == 2 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT &&
            JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT && arm_host_stack_ok(state, rt, 256)) {
            int32_t a = JS_VALUE_GET_INT(argv[0]);
            int32_t b = JS_VALUE_GET_INT(argv[1]);
            int32_t r = function->u.cfunc.magic ? (a > b ? a : b) : (a < b ? a : b);
            --ctx->interrupt_counter;
            state->exception_pending = false;
            *out_res = JS_MKVAL(JS_TAG_INT, r);
            return true;
        }
        return false;
    }
    /* proto == JS_CFUNC_generic */
    if (method) {
        if (fp == (void *)js_string_slice && (bcontrol & 7) != 2 &&
            JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
            int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
            int t1 = argc >= 2 ? JS_VALUE_GET_TAG(argv[1]) : JS_TAG_UNDEFINED;
            if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                       (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED) &&
                       arm_host_stack_ok(state, rt, 256))) {
                JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                int len = (int)p->len;
                int start = 0, end = len;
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
                --ctx->interrupt_counter;
                state->exception_pending = JS_IsException(res);
                if (unlikely(state->exception_pending))
                    state->result = res;
                *out_res = res;
                return true;
            }
        } else if (fp == (void *)js_number_toFixed) {
            int rtag = JS_VALUE_GET_TAG(argv[-2]);
            int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
            if (likely((rtag == JS_TAG_INT || rtag == JS_TAG_FLOAT64) &&
                       (t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                       arm_host_stack_ok(state, rt, 256))) {
                int f = t0 == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0]) : 0;
                if (likely(f >= 0 && f <= 100)) {
                    double d = rtag == JS_TAG_INT ? (double)JS_VALUE_GET_INT(argv[-2])
                                                  : JS_VALUE_GET_FLOAT64(argv[-2]);
                    int flags = fabs(d) >= 1e21 ? JS_DTOA_FORMAT_FREE : JS_DTOA_FORMAT_FRAC;
                    JSFrame *frame = state->frame;
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    JSValue res = js_dtoa2(ctx, d, 10, f, flags);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    --ctx->interrupt_counter;
                    state->exception_pending = JS_IsException(res);
                    if (unlikely(state->exception_pending))
                        state->result = res;
                    *out_res = res;
                    return true;
                }
            }
        } else if (fp == (void *)js_number_toExponential) {
            int rtag = JS_VALUE_GET_TAG(argv[-2]);
            int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
            if (likely((rtag == JS_TAG_INT || rtag == JS_TAG_FLOAT64) &&
                       (t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                       arm_host_stack_ok(state, rt, 256))) {
                double d = rtag == JS_TAG_INT ? (double)JS_VALUE_GET_INT(argv[-2])
                                              : JS_VALUE_GET_FLOAT64(argv[-2]);
                if (likely(isfinite(d))) {
                    int f = 0, flags = JS_DTOA_FORMAT_FREE;
                    bool ok = true;
                    if (t0 == JS_TAG_INT) {
                        int n = JS_VALUE_GET_INT(argv[0]);
                        if (n >= 0 && n <= 100) {
                            f = n + 1;
                            flags = JS_DTOA_FORMAT_FIXED;
                        } else
                            ok = false;
                    }
                    if (likely(ok)) {
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = js_dtoa2(ctx, d, 10, f, flags | JS_DTOA_EXP_ENABLED);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        --ctx->interrupt_counter;
                        state->exception_pending = JS_IsException(res);
                        if (unlikely(state->exception_pending))
                            state->result = res;
                        *out_res = res;
                        return true;
                    }
                }
            }
        } else if (fp == (void *)js_number_toPrecision) {
            int rtag = JS_VALUE_GET_TAG(argv[-2]);
            int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
            if (likely((rtag == JS_TAG_INT || rtag == JS_TAG_FLOAT64) &&
                       (t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                       arm_host_stack_ok(state, rt, 256))) {
                double d = rtag == JS_TAG_INT ? (double)JS_VALUE_GET_INT(argv[-2])
                                              : JS_VALUE_GET_FLOAT64(argv[-2]);
                if (likely(isfinite(d))) {
                    if (t0 == JS_TAG_UNDEFINED) {
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = js_dtoa2(ctx, d, 10, 0, JS_DTOA_FORMAT_FREE);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        --ctx->interrupt_counter;
                        state->exception_pending = JS_IsException(res);
                        if (unlikely(state->exception_pending))
                            state->result = res;
                        *out_res = res;
                        return true;
                    }
                    int p = JS_VALUE_GET_INT(argv[0]);
                    if (likely(p >= 1 && p <= 100)) {
                        JSFrame *frame = state->frame;
                        frame->sf.cur_sp = state->sp;
                        js_frame_begin_c(state);
                        JSValue res = js_dtoa2(ctx, d, 10, p, JS_DTOA_FORMAT_FIXED);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        js_frame_finish_c(state);
                        --ctx->interrupt_counter;
                        state->exception_pending = JS_IsException(res);
                        if (unlikely(state->exception_pending))
                            state->result = res;
                        *out_res = res;
                        return true;
                    }
                }
            }
        } else if (fp == (void *)js_number_valueOf) {
            int rtag = JS_VALUE_GET_TAG(argv[-2]);
            if (likely((rtag == JS_TAG_INT || rtag == JS_TAG_FLOAT64) &&
                       arm_host_stack_ok(state, rt, 256))) {
                --ctx->interrupt_counter;
                state->exception_pending = false;
                *out_res = argv[-2];
                return true;
            }
        } else if (fp == (void *)js_string_substring &&
                   JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
            int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
            int t1 = argc >= 2 ? JS_VALUE_GET_TAG(argv[1]) : JS_TAG_UNDEFINED;
            if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                       (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED) &&
                       arm_host_stack_ok(state, rt, 256))) {
                JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                int len = (int)p->len;
                int a = 0, b = len;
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
                --ctx->interrupt_counter;
                state->exception_pending = JS_IsException(res);
                if (unlikely(state->exception_pending))
                    state->result = res;
                *out_res = res;
                return true;
            }
        } else if (fp == (void *)js_string_substr && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
            int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
            int t1 = argc >= 2 ? JS_VALUE_GET_TAG(argv[1]) : JS_TAG_UNDEFINED;
            if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                       (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED) &&
                       arm_host_stack_ok(state, rt, 256))) {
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
                --ctx->interrupt_counter;
                state->exception_pending = JS_IsException(res);
                if (unlikely(state->exception_pending))
                    state->result = res;
                *out_res = res;
                return true;
            }
        } else if (fp == (void *)js_string_concat && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING &&
                   arm_host_stack_ok(state, rt, 256)) {
            if (argc == 0) {
                --ctx->interrupt_counter;
                state->exception_pending = false;
                *out_res = js_dup(argv[-2]);
                return true;
            }
            if (argc == 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {
                JSFrame *frame = state->frame;
                frame->sf.cur_sp = state->sp;
                js_frame_begin_c(state);
                JSValue res = js_string_concat(ctx, argv[-2], 1, vc(argv));
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                --ctx->interrupt_counter;
                state->exception_pending = JS_IsException(res);
                if (unlikely(state->exception_pending))
                    state->result = res;
                *out_res = res;
                return true;
            }
        } else if (fp == (void *)js_string_charAt && JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_STRING) {
            int t0 = argc >= 1 ? JS_VALUE_GET_TAG(argv[0]) : JS_TAG_UNDEFINED;
            if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                       arm_host_stack_ok(state, rt, 256))) {
                JSString *p = JS_VALUE_GET_STRING(argv[-2]);
                int idx = t0 == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0]) : 0;
                JSValue res;
                if (idx < 0 || (uint32_t)idx >= p->len) {
                    res = js_empty_string(rt);
                } else {
                    JSFrame *frame = state->frame;
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    res = JS_FrameSmallCharNew(ctx, (uint16_t)string_get(p, idx));
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                }
                --ctx->interrupt_counter;
                state->exception_pending = JS_IsException(res);
                if (unlikely(state->exception_pending))
                    state->result = res;
                *out_res = res;
                return true;
            }
        } else if (fp == (void *)js_regexp_exec && argc >= 1 &&
                   JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING && !rt->interrupt_handler &&
                   ctx->interrupt_counter > 2 && arm_host_stack_ok(state, rt, 4096)) {
            JSObject *ro = JS_VALUE_GET_OBJ(argv[-2]);
            if (likely(ro->class_id == JS_CLASS_REGEXP && !ro->is_exotic &&
                       ro->shape->prop_count >= 1)) {
                JSShapeProperty *prs = get_shape_prop(ro->shape);
                if (likely(prs[0].atom == JS_ATOM_lastIndex &&
                           (prs[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                               JS_PROP_WRITABLE &&
                           JS_VALUE_GET_TAG(ro->prop[0].u.value) == JS_TAG_INT)) {
                    JSFrame *frame = state->frame;
                    frame->sf.cur_sp = state->sp;
                    js_frame_begin_c(state);
                    JSValue res = js_regexp_exec(ctx, argv[-2], 1, vc(argv));
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    js_frame_finish_c(state);
                    --ctx->interrupt_counter;
                    state->exception_pending = JS_IsException(res);
                    if (unlikely(state->exception_pending))
                        state->result = res;
                    *out_res = res;
                    return true;
                }
            }
        }
    }
    if (fp == (void *)js_string_fromCharCode && argc == 1 &&
        JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT && arm_host_stack_ok(state, rt, 256)) {
        JSFrame *frame = state->frame;
        frame->sf.cur_sp = state->sp;
        js_frame_begin_c(state);
        JSValue res = JS_FrameSmallCharNew(ctx, (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[0]));
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        --ctx->interrupt_counter;
        state->exception_pending = JS_IsException(res);
        if (unlikely(state->exception_pending))
            state->result = res;
        *out_res = res;
        return true;
    } else if (fp == (void *)js_Date_now && arm_host_stack_ok(state, rt, 256)) {
        --ctx->interrupt_counter;
        state->exception_pending = false;
        *out_res = js_int64(date_now());
        return true;
    } else if (fp == (void *)js_object_create && argc == 1 && JS_IsNull(argv[0]) &&
               arm_host_stack_ok(state, rt, 256)) {
        JSFrame *frame = state->frame;
        frame->sf.cur_sp = state->sp;
        js_frame_begin_c(state);
        JSValue res = JS_NewObjectProto(ctx, JS_NULL);
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        --ctx->interrupt_counter;
        state->exception_pending = JS_IsException(res);
        if (unlikely(state->exception_pending))
            state->result = res;
        *out_res = res;
        return true;
    } else if (fp == (void *)js_math_imul && argc == 2 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT &&
               JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT && arm_host_stack_ok(state, rt, 256)) {
        int32_t prod =
            (int32_t)((uint32_t)JS_VALUE_GET_INT(argv[0]) * (uint32_t)JS_VALUE_GET_INT(argv[1]));
        --ctx->interrupt_counter;
        state->exception_pending = false;
        *out_res = JS_MKVAL(JS_TAG_INT, prod);
        return true;
    }
    return false;
}
static inline __attribute__((always_inline)) JSValue js_arm_c_invoke_inl(
    JSFrameRegisterState *state, JSValue *argv, int argc, bool method, bool class_route)
{
    JSRuntime *rt = state->rt;
    JSObject *function;
    unsigned proto, formal, control;
    JSContext *caller = state->frame->bytecode->realm;
    if (unlikely(FRAME_REGISTER_STATE(rt) != 1 || !state->direct_host_calls || argc < 0 ||
                 argc > 65535 || rt->current_stack_frame != &state->frame->sf ||
                 caller->interrupt_counter <= 1))
        goto original;
    unsigned cinv = atomic_load_explicit(&JS_LinuxCInvokeControl, memory_order_relaxed);
    unsigned nctl = atomic_load_explicit(&JS_LinuxNumericControl, memory_order_relaxed);
    control = atomic_load_explicit(&JS_LinuxBuiltinControl, memory_order_relaxed);
    if (unlikely(!cinv || !nctl || !control)) {
        js_frame_begin_c(state);
        js_frame_finish_c(state);
        if (!JS_LinuxCInvokeInit(state))
            goto original;
        control = atomic_load_explicit(&JS_LinuxBuiltinControl, memory_order_relaxed);
    } else if (unlikely(cinv != 1 || !js_frame_shared_enabled(rt) || (FRAME_SHARED_BITS(rt) & 8)))
        goto original;
    if (unlikely(JS_VALUE_GET_TAG(argv[-1]) != JS_TAG_OBJECT))
        goto original;
    function = JS_VALUE_GET_OBJ(argv[-1]);
    if (unlikely(function->class_id != JS_CLASS_C_FUNCTION || function->u.cfunc.realm->rt != rt))
        goto original;
    proto = function->u.cfunc.cproto;
    if (likely(proto == JS_CFUNC_generic || proto == JS_CFUNC_generic_magic)) {
        JSValue fast_res;
        if (js_arm_zero_sf_builtin(state, caller, rt, function, argv, argc, method, proto, control,
                                   &fast_res))
            return fast_res;
        js_frame_begin_c(state);
        js_frame_finish_c(state);
        formal = function->u.cfunc.length;
        size_t padding = (unsigned)argc < formal ? sizeof(JSValue) * formal : 0;
        if (unlikely(js_check_stack_overflow(rt, sizeof(JSAArch64CInvokeScope) +
                                                     sizeof(JSLinuxBuiltinView) + 512 + padding)))
            goto original;
        bool slice = proto == JS_CFUNC_generic && formal == 2 &&
                     function->u.cfunc.c_function.generic == JS_LinuxBuiltinTargets[0].generic;
        bool number =
            proto == JS_CFUNC_generic_magic && formal == 1 && !argc && !function->u.cfunc.magic &&
            !(control & 32) &&
            function->u.cfunc.c_function.generic_magic == JS_LinuxBuiltinTargets[1].generic_magic;
        if ((slice || number) && (control & 7) != 2)
            return js_arm_builtin_invoke_inl(state, argv, argc, method);
        return js_arm_generic_invoke_inl(state, argv, argc, method);
    }
    if (proto != JS_CFUNC_f_f && proto != JS_CFUNC_f_f_f)
        goto original;
    formal = function->u.cfunc.length;
    if ((unsigned)argc < formal || argc < (proto == JS_CFUNC_f_f ? 1 : 2) ||
        !(atomic_load_explicit(&JS_LinuxNumericControl, memory_order_relaxed) & 3))
        goto original;
    for (unsigned i = 0; i < (proto == JS_CFUNC_f_f ? 1u : 2u); i++) {
        int tag = JS_VALUE_GET_TAG(argv[i]);
        if (tag != JS_TAG_INT && tag != JS_TAG_FLOAT64)
            goto original;
    }
    if (unlikely(!arm_host_stack_ok(state, rt, sizeof(JSAArch64CInvokeScope) + 512))) {
        js_frame_begin_c(state);
        js_frame_finish_c(state);
        goto original;
    }
    return js_arm_numeric_invoke_inl(state, argv, argc, method);
original:
    if (class_route)
        JS_FrameInterpHostSharedOriginal(state, argv, argc, method);
    else
        JS_FrameInterpHostDirectSharedOriginal(state, argv, argc, method);
    return state->result;
}
ARM_C_ENTRY JSValue JS_FrameAArch64GenericInvoke(JSFrameRegisterState *state, JSValue *argv,
                                                 int argc, bool method)
{
    return js_arm_generic_invoke_inl(state, argv, argc, method);
}
ARM_C_ENTRY JSValue JS_FrameAArch64NumericInvoke(JSFrameRegisterState *state, JSValue *argv,
                                                 int argc, bool method)
{
    return js_arm_numeric_invoke_inl(state, argv, argc, method);
}
ARM_C_ENTRY JSValue JS_FrameAArch64BuiltinInvoke(JSFrameRegisterState *state, JSValue *argv,
                                                 int argc, bool method)
{
    return js_arm_builtin_invoke_inl(state, argv, argc, method);
}
ARM_C_ENTRY JSValue JS_FrameAArch64CInvoke(JSFrameRegisterState *state, JSValue *argv, int argc,
                                           bool method, bool class_route)
{
    return js_arm_c_invoke_inl(state, argv, argc, method, class_route);
}
ARM_C_ENTRY JSValue JS_FrameAArch64HostDirectValue(JSFrameRegisterState *state, JSValue *argv,
                                                   int argc, bool method)
{
    return js_arm_c_invoke_inl(state, argv, argc, method, false);
}
ARM_C_ENTRY JSValue JS_FrameAArch64HostValue(JSFrameRegisterState *state, JSValue *argv, int argc,
                                             bool method)
{
    return js_arm_c_invoke_inl(state, argv, argc, method, true);
}
ARM_C_ENTRY int JS_FrameInterpHostDirectShared(JSFrameRegisterState *state, JSValue *argv, int argc,
                                               bool method)
{
    state->result = js_arm_c_invoke_inl(state, argv, argc, method, false);
    return state->exception_pending;
}
ARM_C_ENTRY int JS_FrameInterpHostShared(JSFrameRegisterState *state, JSValue *argv, int argc,
                                         bool method)
{
    state->result = js_arm_c_invoke_inl(state, argv, argc, method, true);
    return state->exception_pending;
}
#undef ARM_C_ENTRY
