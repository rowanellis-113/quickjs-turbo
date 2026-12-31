/* QuickJS-Turbo TJIT Submodule: Multi-Lane Direct/Proto Call RX Stubs & Spread-Call Matcher */

static __maybe_unused int tjit_proto_call_slow(TJitState *st, JSObject *recv, JSObject *mo,
                                               int argc, JSValue *out_ret)
{
    JSContext *ctx = st->ctx;
    if (unlikely(st->sf == NULL))
        tjit_lazy_init_leaf_sf(st);
    st->sf->cur_pc = st->pc + 1;
    JSValue *call_argv = st->sp - argc;
    if (mo->class_id == JS_CLASS_C_FUNCTION && mo->u.cfunc.cproto == JS_CFUNC_generic &&
        mo->u.cfunc.c_function.generic == js_function_call && mo->u.cfunc.realm == ctx) {
        JSValue new_this = (argc >= 1) ? call_argv[0] : JS_UNDEFINED;
        int sub_argc = (argc >= 1) ? (argc - 1) : 0;
        JSValue *sub_argv = (argc >= 1) ? (call_argv + 1) : call_argv;
        JSValue recv_val = JS_MKPTR(JS_TAG_OBJECT, recv);
        JS_REF_COUNT(recv)++;
        JSValue uret = JS_UNDEFINED;
        int urc = -1;
        if (recv->class_id == JS_CLASS_C_FUNCTION && recv->u.cfunc.realm == ctx) {
            urc = tjit_invoke_cfunc_unwrapped(ctx, st, recv_val, recv, new_this, sub_argc, sub_argv,
                                              &uret);
        } else {
            urc = tjit_direct_call_coro_fn(ctx, recv_val, new_this, sub_argc, sub_argv, &uret);
            if (urc < 0)
                urc = tjit_direct_call_js(ctx, recv_val, new_this, sub_argc, sub_argv, &uret);
        }
        tjit_dec_or_free_val(ctx, recv_val);
        if (urc >= 0) {
            if (unlikely(urc != 0))
                return 1;
            for (int i = 0; i < argc; i++)
                tjit_dec_or_free_val(ctx, call_argv[i]);
            st->sp = call_argv;
            *out_ret = uret;
            return 0;
        }
    }
    JSValue func_val = JS_MKPTR(JS_TAG_OBJECT, mo);
    JSValue this_val = JS_MKPTR(JS_TAG_OBJECT, recv);
    JS_REF_COUNT(mo)++;
    JS_REF_COUNT(recv)++;
    JSValue ret;
    int drc = tjit_direct_call_coro_fn(ctx, func_val, this_val, argc, call_argv, &ret);
    if (drc < 0)
        drc = tjit_direct_call_js(ctx, func_val, this_val, argc, call_argv, &ret);
    if (drc < 0)
        drc = tjit_direct_call_cfunc(ctx, func_val, this_val, argc, call_argv, &ret);
    if (drc < 0) {
        ret = JS_CallInternal(ctx, func_val, this_val, JS_UNDEFINED, argc, call_argv, 0);
        drc = JS_IsException(ret) ? 1 : 0;
    }
    tjit_dec_or_free_val(ctx, func_val);
    tjit_dec_or_free_val(ctx, this_val);
    if (unlikely(drc != 0))
        return 1;
    for (int i = 0; i < argc; i++)
        tjit_dec_or_free_val(ctx, call_argv[i]);
    st->sp = call_argv;
    *out_ret = ret;
    return 0;
}

/* A64_GUARD_CALL_STUBS */
#ifdef __x86_64__
#include "jit/tjit_x86_call_stubs_a.inc"
#include "jit/tjit_x86_call_stubs_b.inc"
#else
static __maybe_unused uint8_t *tjit_ensure_proto_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_direct_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_direct_call_t2_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_light_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_dyn_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_folded_ret_tail_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_folded_shared_epilogue_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_folded_prologues(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
#endif /* __x86_64__ */
