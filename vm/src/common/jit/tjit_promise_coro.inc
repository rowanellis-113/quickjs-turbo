#if defined(QJS_TJIT_ARCH_OK)
#pragma push_macro("malloc")
#pragma push_macro("calloc")
#pragma push_macro("realloc")
#pragma push_macro("free")
#undef malloc
#undef calloc
#undef realloc
#undef free

static __maybe_unused void
js_promise_resolve_function_free_resolved(JSRuntime *rt, JSPromiseFunctionDataResolved *sr);
static __maybe_unused int tjit_asm_new_promise(TJitState *st, JSValue *call_argv, int argc)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) ||
                 rt->malloc_state.malloc_limit != 0 || rt->promise_hook != NULL || argc < 1 ||
                 !JS_IsObject(ctx->promise_ctor) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_PROMISE]) ||
                 !JS_IsObject(ctx->function_proto) ||
                 JS_VALUE_GET_OBJ(call_argv[-2]) != JS_VALUE_GET_OBJ(ctx->promise_ctor) ||
                 TJIT_DUMP_FREE(rt)))
        return -1;
    JSValue exec_val = call_argv[0];
    if (unlikely(JS_VALUE_GET_TAG(exec_val) != JS_TAG_OBJECT || !JS_IsFunction(ctx, exec_val)))
        return -1;
    if (unlikely(js_check_stack_overflow(rt, 4096)))
        return -1;

    /* Verify Promise.prototype === ctx->class_proto[JS_CLASS_PROMISE] (cached by property_ic_epoch) */
    JSObject *pctor_obj = JS_VALUE_GET_OBJ(ctx->promise_ctor);
    uint64_t ep = rt->property_ic_epoch;
    if (unlikely(ep == 0 || jrt->prom_new_std_epoch != ep ||
                 jrt->prom_new_ctor_shape != (void *)pctor_obj->shape)) {
        if (unlikely(pctor_obj->is_exotic))
            return -1;
        JSProperty *cprop = NULL;
        JSShapeProperty *csp = find_own_property(&cprop, pctor_obj, JS_ATOM_prototype);
        if (!csp || (csp->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
            !js_same_value(ctx, cprop->u.value, ctx->class_proto[JS_CLASS_PROMISE]))
            return -1;
        jrt->prom_new_ctor_shape = (void *)pctor_obj->shape;
        jrt->prom_new_std_epoch = ep;
    }

    JSShape *if_sh = ctx->internal_function_shape;
    if (unlikely(!if_sh || !(ctx->internal_function_mode & 1) || if_sh->prop_count != 2 ||
                 if_sh->prop_size < 2 || if_sh->proto != JS_VALUE_GET_OBJ(ctx->function_proto) ||
                 !rt->atom_array[JS_ATOM_empty_string] ||
                 rt->atom_array[JS_ATOM_empty_string]->atom_type != JS_ATOM_TYPE_STRING))
        return -1;

    tjit_ensure_sf_for_cfunc(st);

    JSValue prom_val = tjit_try_alloc_prom_obj(ctx);
    if (unlikely(JS_IsException(prom_val))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    JSPromiseData *pd = (JSPromiseData *)tjit_alloc_prom_data(ctx, sizeof(JSPromiseData));
    if (unlikely(!pd)) {
        JS_FreeValue(ctx, prom_val);
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    pd->promise_state = JS_PROMISE_PENDING;
    pd->is_handled = false;
    init_list_head(&pd->promise_reactions[0]);
    init_list_head(&pd->promise_reactions[1]);
    pd->promise_result = JS_UNDEFINED;
    JS_SetOpaqueInternal(prom_val, pd);

    JSPromiseFunctionDataResolved *sr = NULL;
#ifndef FORCE_GC_AT_MALLOC
    if (likely(jrt->prom_sr_pool_n > 0))
        sr = (JSPromiseFunctionDataResolved *)jrt->prom_sr_pool[--jrt->prom_sr_pool_n];
    else
#endif
        sr = (JSPromiseFunctionDataResolved *)js_malloc(ctx, sizeof(*sr));
    if (unlikely(!sr)) {
        JS_FreeValue(ctx, prom_val);
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    sr->ref_count = 1;
    sr->already_resolved = false;

    JSValue rfuncs[2] = {JS_UNDEFINED, JS_UNDEFINED};
    JSString *empty_s = rt->atom_array[JS_ATOM_empty_string];
    for (int i = 0; i < 2; i++) {
        JSValue rf_obj =
            tjit_alloc_object_with_cap(ctx, js_dup_shape(if_sh), (uint32_t)if_sh->prop_size);
        if (unlikely(JS_IsException(rf_obj))) {
            JS_FreeValue(ctx, rfuncs[0]);
            js_promise_resolve_function_free_resolved(rt, sr);
            JS_FreeValue(ctx, prom_val);
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        JS_VALUE_GET_OBJ(rf_obj)->class_id = (JSClassID)(JS_CLASS_PROMISE_RESOLVE_FUNCTION + i);
        JSPromiseFunctionData *pfd = NULL;
#ifndef FORCE_GC_AT_MALLOC
        if (likely(jrt->prom_fndata_pool_n > 0))
            pfd = (JSPromiseFunctionData *)jrt->prom_fndata_pool[--jrt->prom_fndata_pool_n];
        else
#endif
            pfd = (JSPromiseFunctionData *)js_malloc(ctx, sizeof(*pfd));
        if (unlikely(!pfd)) {
            JS_FreeValue(ctx, rf_obj);
            JS_FreeValue(ctx, rfuncs[0]);
            js_promise_resolve_function_free_resolved(rt, sr);
            JS_FreeValue(ctx, prom_val);
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        sr->ref_count++;
        pfd->presolved = sr;
        pfd->promise = js_dup(prom_val);
        JSObject *rfp = JS_VALUE_GET_OBJ(rf_obj);
        rfp->u.promise_function_data = pfd;
        if (likely(rfp->shape == if_sh)) {
            JS_REF_COUNT(empty_s)++;
            rfp->prop[0].u.value = js_int32(1);
            rfp->prop[1].u.value = JS_MKPTR(JS_TAG_STRING, empty_s);
        } else {
            js_internal_function_finish_properties(ctx, rf_obj, JS_ATOM_empty_string, 1);
        }
        rfuncs[i] = rf_obj;
    }
    js_promise_resolve_function_free_resolved(rt, sr);

    JSStackFrame c_sf = {
        .prev_frame = rt->current_stack_frame,
        .cur_func = call_argv[-2],
        .arg_buf = call_argv,
        .arg_count = (uint16_t)argc,
        .is_strict_mode = true,
        .is_constructor = true,
    };
    rt->current_stack_frame = &c_sf;
    JSValue ret = JS_UNDEFINED;
    int drc = tjit_direct_call_js(ctx, exec_val, JS_UNDEFINED, 2, rfuncs, &ret);
    if (drc < 0) {
        ret = JS_Call(ctx, exec_val, JS_UNDEFINED, 2, vc(rfuncs));
        drc = JS_IsException(ret) ? 1 : 0;
    }
    if (unlikely(drc != 0)) {
        JSValue error = JS_GetException(ctx);
        JSValue ret2 = JS_Call(ctx, rfuncs[1], JS_UNDEFINED, 1, vc(&error));
        JS_FreeValue(ctx, error);
        if (unlikely(JS_IsException(ret2))) {
            rt->current_stack_frame = c_sf.prev_frame;
            JS_FreeValue(ctx, rfuncs[0]);
            JS_FreeValue(ctx, rfuncs[1]);
            JS_FreeValue(ctx, prom_val);
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        tjit_dec_or_free_val(ctx, ret2);
    } else {
        tjit_dec_or_free_val(ctx, ret);
    }
    rt->current_stack_frame = c_sf.prev_frame;

    tjit_dec_or_free_val(ctx, rfuncs[0]);
    tjit_dec_or_free_val(ctx, rfuncs[1]);
    for (int ai = 0; ai < argc; ai++)
        tjit_dec_or_free_val(ctx, call_argv[ai]);
    tjit_dec_or_free_val(ctx, call_argv[-2]);
    tjit_dec_or_free_val(ctx, call_argv[-1]);
    call_argv[-2] = prom_val;
    return 0;
}

static inline int tjit_promise_proto_std_fast(JSContext *ctx, TJitRuntime *jrt)
{
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_PROMISE]) ||
                 !JS_IsObject(ctx->promise_ctor)))
        return 0;
    JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]);
    uint64_t ep = ctx->rt->property_ic_epoch;
    if (likely(ep != 0 && jrt->prom_proto_std_epoch == ep &&
               jrt->prom_proto_std_shape == (void *)proto->shape &&
               jrt->prom_ctor_cached == (void *)JS_VALUE_GET_OBJ(ctx->promise_ctor))) {
        JSValue cv = proto->prop[jrt->prom_ctor_slot].u.value;
        return JS_VALUE_GET_TAG(cv) == JS_TAG_OBJECT &&
               JS_VALUE_GET_OBJ(cv) == (JSObject *)jrt->prom_ctor_cached;
    }
    if (unlikely(proto->is_exotic))
        return 0;
    JSProperty *prop = NULL;
    JSShapeProperty *sp = find_own_property(&prop, proto, JS_ATOM_constructor);
    if (!sp || (sp->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !js_same_value(ctx, prop->u.value, ctx->promise_ctor))
        return 0;
    jrt->prom_ctor_slot = (uint32_t)(prop - proto->prop);
    jrt->prom_proto_std_shape = (void *)proto->shape;
    jrt->prom_ctor_cached = (void *)JS_VALUE_GET_OBJ(ctx->promise_ctor);
    jrt->prom_proto_std_epoch = ep;
    return 1;
}

static __maybe_unused int tjit_try_new_promise_capability(JSContext *ctx, JSValue *resolving_funcs,
                                                          JSValue *out_prom)
{
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->malloc_state.malloc_limit != 0 || rt->promise_hook != NULL ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_PROMISE]) ||
                 !JS_IsObject(ctx->function_proto) || TJIT_DUMP_FREE(rt)))
        return 0;
    JSShape *if_sh = ctx->internal_function_shape;
    if (unlikely(!if_sh || !(ctx->internal_function_mode & 1) || if_sh->prop_count != 2 ||
                 if_sh->prop_size < 2 || if_sh->proto != JS_VALUE_GET_OBJ(ctx->function_proto) ||
                 !rt->atom_array[JS_ATOM_empty_string] ||
                 rt->atom_array[JS_ATOM_empty_string]->atom_type != JS_ATOM_TYPE_STRING))
        return 0;

    JSValue prom_val = tjit_try_alloc_prom_obj(ctx);
    if (unlikely(JS_IsException(prom_val))) {
        *out_prom = JS_EXCEPTION;
        return 1;
    }
    JSPromiseData *pd = NULL;
    if (likely(rt->fast_pools && rt->fast_pools->promise_data_count)) {
        pd = (JSPromiseData *)
                 rt->fast_pools->promise_data_pool[--rt->fast_pools->promise_data_count];
    } else {
        pd = (JSPromiseData *)tjit_alloc_prom_data(ctx, sizeof(JSPromiseData));
        if (unlikely(!pd)) {
            JS_FreeValue(ctx, prom_val);
            *out_prom = JS_EXCEPTION;
            return 1;
        }
    }
    pd->promise_state = JS_PROMISE_PENDING;
    pd->is_handled = false;
    init_list_head(&pd->promise_reactions[0]);
    init_list_head(&pd->promise_reactions[1]);
    pd->promise_result = JS_UNDEFINED;
    JS_SetOpaqueInternal(prom_val, pd);

    JSPromiseFunctionDataResolved *sr =
        (jrt->prom_sr_pool_n > 0)
            ? (JSPromiseFunctionDataResolved *)jrt->prom_sr_pool[--jrt->prom_sr_pool_n]
            : (JSPromiseFunctionDataResolved *)js_malloc(ctx, sizeof(*sr));
    if (unlikely(!sr)) {
        JS_FreeValue(ctx, prom_val);
        *out_prom = JS_EXCEPTION;
        return 1;
    }
    sr->ref_count = 1;
    sr->already_resolved = false;

    JSString *empty_s = rt->atom_array[JS_ATOM_empty_string];
    resolving_funcs[0] = JS_UNDEFINED;
    resolving_funcs[1] = JS_UNDEFINED;
    for (int i = 0; i < 2; i++) {
        JSValue rf_obj =
            tjit_alloc_object_with_cap(ctx, js_dup_shape(if_sh), (uint32_t)if_sh->prop_size);
        if (unlikely(JS_IsException(rf_obj))) {
            JS_FreeValue(ctx, resolving_funcs[0]);
            resolving_funcs[0] = JS_UNDEFINED;
            js_promise_resolve_function_free_resolved(rt, sr);
            JS_FreeValue(ctx, prom_val);
            *out_prom = JS_EXCEPTION;
            return 1;
        }
        JS_VALUE_GET_OBJ(rf_obj)->class_id = (JSClassID)(JS_CLASS_PROMISE_RESOLVE_FUNCTION + i);
        JSPromiseFunctionData *pfd =
            (jrt->prom_fndata_pool_n > 0)
                ? (JSPromiseFunctionData *)jrt->prom_fndata_pool[--jrt->prom_fndata_pool_n]
                : (JSPromiseFunctionData *)js_malloc(ctx, sizeof(*pfd));
        if (unlikely(!pfd)) {
            JS_FreeValue(ctx, rf_obj);
            JS_FreeValue(ctx, resolving_funcs[0]);
            resolving_funcs[0] = JS_UNDEFINED;
            js_promise_resolve_function_free_resolved(rt, sr);
            JS_FreeValue(ctx, prom_val);
            *out_prom = JS_EXCEPTION;
            return 1;
        }
        sr->ref_count++;
        pfd->presolved = sr;
        pfd->promise = js_dup(prom_val);
        JSObject *rfp = JS_VALUE_GET_OBJ(rf_obj);
        rfp->u.promise_function_data = pfd;
        if (likely(rfp->shape == if_sh)) {
            JS_REF_COUNT(empty_s)++;
            rfp->prop[0].u.value = js_int32(1);
            rfp->prop[1].u.value = JS_MKPTR(JS_TAG_STRING, empty_s);
        } else {
            js_internal_function_finish_properties(ctx, rf_obj, JS_ATOM_empty_string, 1);
        }
        resolving_funcs[i] = rf_obj;
    }
    js_promise_resolve_function_free_resolved(rt, sr);
    *out_prom = prom_val;
    return 1;
#else
    (void)ctx;
    (void)resolving_funcs;
    (void)out_prom;
    return 0;
#endif
}

JS_EXTERN JSValue qjs_tjit_new_promise_capability_fast(JSContext *ctx, JSValue *resolving_funcs)
{
    if (unlikely(!ctx || !resolving_funcs))
        return JS_EXCEPTION;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (likely(jrt && !rt->promise_hook && tjit_promise_proto_std_fast(ctx, jrt))) {
        JSValue prom = JS_UNDEFINED;
        if (likely(tjit_try_new_promise_capability(ctx, resolving_funcs, &prom)))
            return prom;
    }
    return JS_NewPromiseCapability(ctx, resolving_funcs);
}

static JSValue promise_reaction_job(JSContext *ctx, int argc, JSValueConst *argv);

static inline JSPromiseReactionData *tjit_alloc_prom_react(JSContext *ctx, TJitRuntime *jrt)
{
#ifndef FORCE_GC_AT_MALLOC
    if (likely(qjs_tjit_pools_allowed(ctx->rt) && jrt->prom_react_pool_n > 0 &&
               !ctx->rt->malloc_state.malloc_limit)) {
        JSPromiseReactionData *rd =
            (JSPromiseReactionData *)jrt->prom_react_pool[--jrt->prom_react_pool_n];
        TJIT_ASAN_UNPOISON(rd, sizeof(JSPromiseReactionData));
        return rd;
    }
#endif
    return (JSPromiseReactionData *)js_mallocz(ctx, sizeof(JSPromiseReactionData));
}

static __maybe_unused int tjit_fast_promise_then_catch(JSContext *ctx, JSObject *fn,
                                                       JSValueConst tval, int argc,
                                                       const JSValue *call_argv, JSValue *pret)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || ctx->link.next != ctx->link.prev ||
                 rt->promise_hook != NULL || JS_VALUE_GET_TAG(tval) != JS_TAG_OBJECT ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_PROMISE]) ||
                 !JS_IsObject(ctx->promise_ctor)))
        return -1;
    JSObject *po = JS_VALUE_GET_OBJ(tval);
    JSObject *pproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]);
    if (unlikely(po->class_id != JS_CLASS_PROMISE || po->is_exotic || !po->u.promise_data ||
                 po->shape->prop_count != 0 || po->shape->proto != pproto))
        return -1;
    JSPromiseData *pd = po->u.promise_data;
    if (unlikely(pd->promise_state == JS_PROMISE_REJECTED && !pd->is_handled &&
                 rt->host_promise_rejection_tracker != NULL))
        return -1;

    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    uint64_t ep = rt->property_ic_epoch;
    if (gf == js_promise_catch) {
        if (unlikely(ep == 0 || jrt->prom_catch_epoch != ep ||
                     jrt->prom_catch_proto_shape != (void *)pproto->shape)) {
            if (unlikely(pproto->is_exotic))
                return -1;
            JSProperty *tpr = NULL;
            JSShapeProperty *tprs = find_own_property(&tpr, pproto, JS_ATOM_then);
            if (!tprs || (tprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                JS_VALUE_GET_TAG(tpr->u.value) != JS_TAG_OBJECT)
                return -1;
            JSObject *tfn = JS_VALUE_GET_OBJ(tpr->u.value);
            if (tfn->class_id != JS_CLASS_C_FUNCTION || tfn->u.cfunc.realm != ctx ||
                tfn->u.cfunc.cproto != JS_CFUNC_generic ||
                tfn->u.cfunc.c_function.generic != js_promise_then)
                return -1;
            jrt->prom_catch_proto_shape = (void *)pproto->shape;
            jrt->prom_catch_epoch = ep;
        }
    } else if (unlikely(gf != js_promise_then)) {
        return -1;
    }

    if (unlikely(!tjit_promise_proto_std_fast(ctx, jrt)))
        return -1;
    JSObject *pctor = JS_VALUE_GET_OBJ(ctx->promise_ctor);
    if (unlikely(ep == 0 || jrt->prom_species_epoch != ep ||
                 jrt->prom_species_ctor_shape != (void *)pctor->shape)) {
        if (unlikely(pctor->is_exotic))
            return -1;
        JSProperty *spr = NULL;
        JSShapeProperty *sprs = find_own_property(&spr, pctor, JS_ATOM_Symbol_species);
        if (!sprs || (sprs->flags & JS_PROP_TMASK) != JS_PROP_GETSET || !spr->u.getset.getter ||
            spr->u.getset.getter->class_id != JS_CLASS_C_FUNCTION ||
            spr->u.getset.getter->u.cfunc.cproto != JS_CFUNC_getter ||
            spr->u.getset.getter->u.cfunc.c_function.getter != js_get_this ||
            spr->u.getset.getter->u.cfunc.realm != ctx)
            return -1;
        jrt->prom_species_ctor_shape = (void *)pctor->shape;
        jrt->prom_species_epoch = ep;
    }

    JSValue resolving_funcs[2];
    JSValue result_promise = JS_UNDEFINED;
    if (unlikely(!tjit_try_new_promise_capability(ctx, resolving_funcs, &result_promise)))
        return -1;
    if (unlikely(JS_IsException(result_promise)))
        return 1;

    JSValueConst raw0 =
        (gf == js_promise_catch) ? JS_UNDEFINED : ((argc > 0) ? call_argv[0] : JS_UNDEFINED);
    JSValueConst raw1 = (gf == js_promise_catch) ? ((argc > 0) ? call_argv[0] : JS_UNDEFINED)
                                                 : ((argc > 1) ? call_argv[1] : JS_UNDEFINED);
    JSValueConst h0 = JS_IsFunction(ctx, raw0) ? raw0 : JS_UNDEFINED;
    JSValueConst h1 = JS_IsFunction(ctx, raw1) ? raw1 : JS_UNDEFINED;

    if (pd->promise_state == JS_PROMISE_PENDING) {
        JSPromiseReactionData *rd0 = tjit_alloc_prom_react(ctx, jrt);
        JSPromiseReactionData *rd1 = rd0 ? tjit_alloc_prom_react(ctx, jrt) : NULL;
        if (unlikely(!rd0 || !rd1)) {
            if (rd0)
                js_free_rt(rt, rd0);
            JS_FreeValue(ctx, resolving_funcs[0]);
            JS_FreeValue(ctx, resolving_funcs[1]);
            JS_FreeValue(ctx, result_promise);
            return 1;
        }
        rd0->resolving_funcs[0] = resolving_funcs[0];
        rd0->resolving_funcs[1] = resolving_funcs[1];
        rd0->handler = js_dup(h0);
        rd1->resolving_funcs[0] = js_dup(resolving_funcs[0]);
        rd1->resolving_funcs[1] = js_dup(resolving_funcs[1]);
        rd1->handler = js_dup(h1);
        list_add_tail(&rd0->link, &pd->promise_reactions[0]);
        list_add_tail(&rd1->link, &pd->promise_reactions[1]);
    } else {
        int idx = pd->promise_state - JS_PROMISE_FULFILLED;
        JSValueConst jargs[5] = {
            resolving_funcs[0], resolving_funcs[1], (idx == 0) ? h0 : h1,
            js_bool(idx),       pd->promise_result,
        };
        int jrc = JS_EnqueueJob(ctx, promise_reaction_job, 5, jargs);
        tjit_dec_or_free_val(ctx, resolving_funcs[0]);
        tjit_dec_or_free_val(ctx, resolving_funcs[1]);
        if (unlikely(jrc < 0)) {
            JS_FreeValue(ctx, result_promise);
            return 1;
        }
    }
    pd->is_handled = true;
    *pret = result_promise;
    return 0;
}

static void js_async_function_free(JSRuntime *rt, JSAsyncFunctionData *s);
static bool js_async_function_resume(JSContext *ctx, JSAsyncFunctionData *s);
static JSValue js_async_generator_resolve_function(JSContext *ctx, JSValueConst this_obj, int argc,
                                                   JSValueConst *argv, int magic,
                                                   JSValueConst *func_data);
static JSValue js_async_gen_core_resume_job(JSContext *ctx, int argc, JSValueConst *argv);
static JSValue js_async_func_fast_resume_job(JSContext *ctx, int argc, JSValueConst *argv);

static __maybe_unused JSValue js_async_gen_core_reject_job(JSContext *ctx, int argc,
                                                           JSValueConst *argv)
{
    (void)argc;
    if (unlikely(js_poll_interrupts(ctx)))
        return JS_EXCEPTION;
    if (unlikely(!JS_GetOpaque(argv[0], JS_CLASS_ASYNC_GENERATOR)))
        return JS_UNDEFINED;
    return js_async_generator_resolve_function(ctx, JS_UNDEFINED, 1, &argv[1], 1, &argv[0]);
}

static __maybe_unused JSValue js_async_func_fast_reject_job(JSContext *ctx, int argc,
                                                            JSValueConst *argv)
{
    JSAsyncFunctionData *s = (JSAsyncFunctionData *)JS_VALUE_GET_PTR(argv[0]);
    bool ok;
    (void)argc;
    if (unlikely(js_poll_interrupts(ctx))) {
        js_async_function_free(ctx->rt, s);
        return JS_EXCEPTION;
    }
    s->func_state.throw_flag = true;
    JS_Throw(ctx, js_dup(argv[1]));
    ok = js_async_function_resume(ctx, s);
    js_async_function_free(ctx->rt, s);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

static __maybe_unused int tjit_try_await_pending_afunc(JSContext *ctx, void *s_ptr,
                                                       JSValueConst value)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->promise_hook ||
                 ctx->link.next != ctx->link.prev || !JS_IsObject(value)))
        return 0;
    JSObject *po = JS_VALUE_GET_OBJ(value);
    if (po->class_id != JS_CLASS_PROMISE)
        return 0;
    JSPromiseData *d = po->u.promise_data;
    if (unlikely(!d || d->promise_state != JS_PROMISE_PENDING || po->is_exotic ||
                 po->shape->prop_count != 0 ||
                 po->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]) ||
                 !tjit_promise_proto_std_fast(ctx, jrt)))
        return 0;
    JSAsyncFunctionData *s = (JSAsyncFunctionData *)s_ptr;
    JSPromiseReactionData *rd0 = tjit_alloc_prom_react(ctx, jrt);
    if (unlikely(!rd0))
        return -1;
    JSPromiseReactionData *rd1 = tjit_alloc_prom_react(ctx, jrt);
    if (unlikely(!rd1)) {
        js_free(ctx, rd0);
        return -1;
    }
    JS_REF_COUNT(s) += 2;
    rd0->resolving_funcs[0] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 3);
    rd0->resolving_funcs[1] = JS_MKPTR(JS_TAG_INT, ctx);
    rd0->handler = JS_MKPTR(JS_TAG_INT, s);
    rd1->resolving_funcs[0] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 4);
    rd1->resolving_funcs[1] = JS_MKPTR(JS_TAG_INT, ctx);
    rd1->handler = JS_MKPTR(JS_TAG_INT, s);
    list_add_tail(&rd0->link, &d->promise_reactions[0]);
    list_add_tail(&rd1->link, &d->promise_reactions[1]);
    d->is_handled = true;
    return 1;
}

static __maybe_unused int tjit_free_coro_reaction(JSRuntime *rt, void *rd_ptr)
{
    JSPromiseReactionData *rd = (JSPromiseReactionData *)rd_ptr;
    if (JS_VALUE_GET_TAG(rd->resolving_funcs[0]) != JS_TAG_CATCH_OFFSET) {
#ifndef FORCE_GC_AT_MALLOC
        if (unlikely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED))
            return 0;
        TJitRuntime *jrt_n = rt->tjit_rt;
        if (likely(jrt_n && jrt_n->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
                   !rt->malloc_state.malloc_limit && jrt_n->prom_react_pool_n < 1024u)) {
            JS_FreeValueRT(rt, rd->resolving_funcs[0]);
            JS_FreeValueRT(rt, rd->resolving_funcs[1]);
            JS_FreeValueRT(rt, rd->handler);
            TJIT_ASAN_POISON(rd, sizeof(JSPromiseReactionData));
            jrt_n->prom_react_pool[jrt_n->prom_react_pool_n++] = rd;
            return 1;
        }
#endif
        return 0;
    }
    int kind = JS_VALUE_GET_INT(rd->resolving_funcs[0]);
    if (kind >= 3) {
        void *af = JS_VALUE_GET_PTR(rd->handler);
        if (af)
            js_async_function_free(rt, (JSAsyncFunctionData *)af);
    } else {
        JS_FreeValueRT(rt, rd->handler);
    }
#ifndef FORCE_GC_AT_MALLOC
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->prom_react_pool_n < 1024u)) {
        TJIT_ASAN_POISON(rd, sizeof(JSPromiseReactionData));
        jrt->prom_react_pool[jrt->prom_react_pool_n++] = rd;
        return 1;
    }
#endif
    js_free_rt(rt, rd);
    return 1;
}

static __maybe_unused void tjit_trigger_coro_reaction(JSContext *ctx, void *rd_ptr,
                                                      JSValueConst value)
{
    JSPromiseReactionData *rd = (JSPromiseReactionData *)rd_ptr;
    int kind = JS_VALUE_GET_INT(rd->resolving_funcs[0]);
    JSContext *rctx = (JSContext *)JS_VALUE_GET_PTR(rd->resolving_funcs[1]);
    JSJobEntry *j = qjs_job2_alloc_fast(rctx);
    if (likely(j != NULL)) {
        j->ctx = rctx;
        j->job_func = (kind == 1)   ? js_async_gen_core_resume_job
                      : (kind == 2) ? js_async_gen_core_reject_job
                      : (kind == 3) ? js_async_func_fast_resume_job
                                    : js_async_func_fast_reject_job;
        j->argc = 2;
        j->argv[0] = rd->handler;
        j->argv[1] = js_dup(value);
        list_add_tail(&j->link, &rctx->rt->job_list);
        rd->handler = JS_UNDEFINED;
        if (kind >= 3)
            rd->resolving_funcs[0] =
                JS_MKVAL(JS_TAG_CATCH_OFFSET, 1); /* handler already transferred */
    }
    tjit_free_coro_reaction(ctx->rt, rd);
}

static __maybe_unused void tjit_mark_coro_reaction(JSRuntime *rt, void *rd_ptr,
                                                   JS_MarkFunc *mark_func)
{
    JSPromiseReactionData *rd = (JSPromiseReactionData *)rd_ptr;
    int kind = JS_VALUE_GET_INT(rd->resolving_funcs[0]);
    if (kind >= 3) {
        JSAsyncFunctionData *s = (JSAsyncFunctionData *)JS_VALUE_GET_PTR(rd->handler);
        if (s)
            mark_func(rt, &s->header);
    } else {
        JS_MarkValue(rt, rd->handler, mark_func);
    }
}

/* LB-1: Direct In-TU Sync Generator Resume for OP_for_of_next (collapses 5 C frames into 1!)
 * Returns: 0 = yielded/completed (sp[0..1] populated), -1 = JS exception, 1 = fallback */
/* G8-3: Shared post-entry tail handler for generator OP_for_of_next (handles YIELD, completion, YIELD_STAR, bailout, & exception) */
static int tjit_try_fast_free_completed_gen_ex(JSRuntime *rt, JSObject *p, int already_unlinked)
{
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return 0;
#endif
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->malloc_state.malloc_limit != 0 || p->class_id != JS_CLASS_GENERATOR ||
                 p->is_exotic || p->is_prototype || p->first_weak_ref ||
                 (p->turbo_obj_flags & ~32u) != 0))
        return 0;
    JSShape *fsh = p->shape;
    if (unlikely(!fsh || fsh->prop_count != 0))
        return 0;
    JSGeneratorData *gs = (JSGeneratorData *)p->u.generator_data;
    if (gs && gs->state != JS_GENERATOR_STATE_COMPLETED)
        return 0;
    int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
        (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
        1;
#endif
    int proto_safe = (!fsh->proto || JS_REF_COUNT(fsh->proto) > 1);
#ifdef QJS_PROPERTY_IC
    if (!proto_safe &&
        ((fsh->is_hashed & JS_IC_PROTO_WEAK) ||
         (fsh_min > 1 && (rt->property_ic_gc_mode & (JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS)))))
        proto_safe = 1;
#endif
    if (unlikely(!(JS_REF_COUNT(fsh) > fsh_min || (JS_REF_COUNT(fsh) >= 1 && proto_safe))))
        return 0;
    if (!already_unlinked)
        list_del(&p->header.link);
    if (gs) {
        p->u.generator_data = NULL;
        tjit_free_gen_data(rt, gs, 0);
    }
    js_free_shape(rt, fsh);
    p->shape = NULL;
    int inline_prop = tjit_obj_inline_prop_current(p);
    JSProperty *saved_prop = p->prop;
    uint8_t orig_tf = p->turbo_obj_flags;
    p->prop = NULL;
    if (!tjit_try_recycle_freed_obj(rt, p, saved_prop, JS_CLASS_GENERATOR, inline_prop, orig_tf)) {
        if (saved_prop && !inline_prop)
            js_free_rt(rt, saved_prop);
        js_free_rt(rt, p);
    }
    return 1;
}

static inline void tjit_fast_free_generator_stack(JSContext *ctx, JSGeneratorData *gs)
{
    if (gs->state == JS_GENERATOR_STATE_COMPLETED)
        return;
    JSRuntime *rt = ctx->rt;
    if (likely(qjs_tjit_pools_allowed(rt) && !rt->in_free && rt->gc_phase == JS_GC_PHASE_NONE &&
               !rt->hybrid_free_active && rt->malloc_state.malloc_limit == 0)) {
        JSStackFrame *sf = &gs->func_state.frame;
        if (sf->arg_buf) {
            if (sf->var_ref_count != 0)
                tjit_close_var_refs_fast(rt, sf);
            uint32_t nslots = (uint32_t)(sf->cur_sp - sf->arg_buf);
            if (nslots > 0)
                tjit_asm_free_vals(ctx, sf->arg_buf, nslots);
            tjit_free_coro_frame_buf(rt, sf->arg_buf);
            sf->arg_buf = NULL;
        }
        JSValue cf = sf->cur_func;
        JSValue tv = gs->func_state.this_val;
        sf->cur_func = JS_UNDEFINED;
        gs->func_state.this_val = JS_UNDEFINED;
        tjit_dec_or_free_val(ctx, cf);
        tjit_dec_or_free_val(ctx, tv);
        gs->state = JS_GENERATOR_STATE_COMPLETED;
        return;
    }
    free_generator_stack(ctx, gs);
}

static __maybe_unused int tjit_finish_gen_for_of_tail(JSContext *ctx, JSValue *sp, int offset,
                                                      JSGeneratorData *gs, TJitCode *gjc,
                                                      TJitState *pgst)
{
    JSRuntime *rt = ctx->rt;
    JSStackFrame *gsf = &gs->func_state.frame;
    JSObject *gfn = JS_VALUE_GET_OBJ(gsf->cur_func);
    JSFunctionBytecode *gb = gfn->u.func.function_bytecode;
    JSValue *g_stack_buf = gsf->var_buf + gb->var_count;
#define gst (*pgst)

    if (likely(gst.exit_kind == TJIT_EXIT_YIELD)) {
        if (unlikely(gjc->bailout_streak))
            gjc->bailout_streak = 0;
        gsf->cur_pc = gst.pc;
        gsf->cur_sp = gst.sp;
        gs->state = JS_GENERATOR_STATE_SUSPENDED_YIELD;
        if (likely(JS_VALUE_GET_TAG(gst.result) == JS_TAG_INT &&
                   JS_VALUE_GET_INT(gst.result) == FUNC_RET_YIELD)) {
            sp[0] = gsf->cur_sp[-1];
            gsf->cur_sp[-1] = JS_UNDEFINED;
            sp[1] = JS_FALSE;
            return 0;
        }
        if (JS_VALUE_GET_TAG(gst.result) == JS_TAG_UNDEFINED) {
            if (likely(gsf->cur_sp > g_stack_buf)) {
                tjit_dec_or_free_val(ctx, gsf->cur_sp[-1]);
                gsf->cur_sp[-1] = JS_UNDEFINED;
            }
            tjit_fast_free_generator_stack(ctx, gs);
            JSValue c = sp[offset];
            sp[offset] = JS_UNDEFINED;
            tjit_dec_or_free_val(ctx, c);
            sp[0] = JS_UNDEFINED;
            sp[1] = JS_TRUE;
            return 0;
        }
    handle_yield_star_obj:;
        JSValue yobj = gsf->cur_sp[-1];
        gsf->cur_sp[-1] = JS_UNDEFINED;
        gs->state = JS_GENERATOR_STATE_SUSPENDED_YIELD_STAR;
#if !defined(FORCE_GC_AT_MALLOC)
        if (likely(JS_VALUE_GET_TAG(yobj) == JS_TAG_OBJECT && qjs_tjit_pools_allowed(rt))) {
            JSObject *yp = JS_VALUE_GET_OBJ(yobj);
            QJSFastValuePools *fp = rt->fast_pools;
            if (likely(fp && fp->iter_result_shape && yp->shape == fp->iter_result_shape &&
                       !yp->is_exotic && JS_VALUE_GET_TAG(yp->prop[1].u.value) == JS_TAG_BOOL)) {
                int ydone = JS_VALUE_GET_BOOL(yp->prop[1].u.value);
                JSValue yval;
                if (likely(JS_REF_COUNT(yp) == 1 && !yp->first_weak_ref && !rt->in_free &&
                           !rt->malloc_state.malloc_limit && TJIT_NO_DUMP_FREE(rt))) {
                    yval = yp->prop[0].u.value;
                    yp->prop[0].u.value = JS_UNDEFINED;
                    list_del(&yp->header.link);
                    JS_REF_COUNT(yp->shape)--;
                    yp->shape = NULL;
                    if (unlikely(!tjit_try_recycle_plain_obj(rt, yp, yp->prop))) {
                        yp->shape = js_dup_shape(fp->iter_result_shape);
                        list_add_tail(&yp->header.link, &rt->gc_obj_list);
                        JS_FreeValue(ctx, yobj);
                    }
                } else {
                    yval = js_dup(yp->prop[0].u.value);
                    JS_FreeValue(ctx, yobj);
                }
                if (ydone) {
                    JS_FreeValue(ctx, yval);
                    JSValue c = sp[offset];
                    sp[offset] = JS_UNDEFINED;
                    JS_FreeValue(ctx, c);
                    sp[0] = JS_UNDEFINED;
                    sp[1] = JS_TRUE;
                    return 0;
                }
                sp[0] = yval;
                sp[1] = JS_FALSE;
                return 0;
            }
        }
#endif
        JSValue dv = JS_GetProperty(ctx, yobj, JS_ATOM_done);
        if (JS_IsException(dv)) {
            JS_FreeValue(ctx, yobj);
            JSValue c = sp[offset];
            sp[offset] = JS_UNDEFINED;
            JS_FreeValue(ctx, c);
            return -1;
        }
        int done = JS_ToBoolFree(ctx, dv);
        if (done) {
            JS_FreeValue(ctx, yobj);
            JSValue c = sp[offset];
            sp[offset] = JS_UNDEFINED;
            JS_FreeValue(ctx, c);
            sp[0] = JS_UNDEFINED;
            sp[1] = JS_TRUE;
            return 0;
        }
        JSValue nv = JS_GetProperty(ctx, yobj, JS_ATOM_value);
        JS_FreeValue(ctx, yobj);
        if (JS_IsException(nv)) {
            JSValue c = sp[offset];
            sp[offset] = JS_UNDEFINED;
            JS_FreeValue(ctx, c);
            return -1;
        }
        sp[0] = nv;
        sp[1] = JS_FALSE;
        return 0;
    }

    for (JSValue *p = g_stack_buf; p < gst.sp; p++) {
        uint32_t ptag = (uint32_t)JS_VALUE_GET_TAG(*p);
        if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_GOSUB_BASE))
            *p = JS_NewInt32(gst.ctx, (int32_t)(ptag & 0x1ffffu));
        else if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_CATCH_BASE))
            *p = JS_MKVAL(JS_TAG_CATCH_OFFSET, (int32_t)(ptag & 0x1ffffu));
    }
    for (JSValue *p = g_stack_buf; p + 1 < gst.sp; p++) {
        if (unlikely(JS_VALUE_GET_TAG(p[1]) == TJIT_TAG_FAST_ARR_ITER)) {
            JSValue saved_exc = JS_UNINITIALIZED;
            if (gst.exit_kind == TJIT_EXIT_EXCEPTION) {
                saved_exc = rt->current_exception;
                rt->current_exception = JS_UNINITIALIZED;
            }
            if (tjit_materialize_fast_arr_iter(gst.ctx, p) < 0 &&
                gst.exit_kind != TJIT_EXIT_EXCEPTION)
                gst.exit_kind = TJIT_EXIT_EXCEPTION;
            if (!JS_IsUninitialized(saved_exc))
                JS_Throw(gst.ctx, saved_exc);
        }
    }
    gsf->cur_pc = gst.pc;
    gsf->cur_sp = gst.sp;
    if (gst.exit_kind == TJIT_EXIT_RETURN) {
        if (gsf->cur_sp > g_stack_buf) {
            tjit_dec_or_free_val(ctx, gsf->cur_sp[-1]);
            gsf->cur_sp[-1] = JS_UNDEFINED;
        }
        tjit_dec_or_free_val(ctx, gst.result);
        gs->state = JS_GENERATOR_STATE_SUSPENDED_YIELD;
        tjit_fast_free_generator_stack(ctx, gs);
        JSValue c = sp[offset];
        sp[offset] = JS_UNDEFINED;
        tjit_dec_or_free_val(ctx, c);
        sp[0] = JS_UNDEFINED;
        sp[1] = JS_TRUE;
        return 0;
    }
    if (gst.exit_kind == TJIT_EXIT_EXCEPTION) {
        gs->state = JS_GENERATOR_STATE_SUSPENDED_YIELD;
        tjit_fast_free_generator_stack(ctx, gs);
        JSValue c = sp[offset];
        sp[offset] = JS_UNDEFINED;
        tjit_dec_or_free_val(ctx, c);
        return -1;
    }
    JSValue cvm_ret = JS_CVMResumeEntry(ctx, JS_MKPTR(JS_TAG_INT, &gs->func_state),
                                        gs->func_state.this_val, JS_UNDEFINED, gs->func_state.argc,
                                        vc(gsf->arg_buf), JS_CALL_FLAG_GENERATOR);
    gs->state = JS_GENERATOR_STATE_SUSPENDED_YIELD;
    if (JS_IsException(cvm_ret)) {
        free_generator_stack(ctx, gs);
        JSValue c = sp[offset];
        sp[offset] = JS_UNDEFINED;
        JS_FreeValue(ctx, c);
        return -1;
    }
    if (JS_VALUE_GET_TAG(cvm_ret) == JS_TAG_INT) {
        if (JS_VALUE_GET_INT(cvm_ret) == FUNC_RET_YIELD) {
            sp[0] = gsf->cur_sp[-1];
            gsf->cur_sp[-1] = JS_UNDEFINED;
            sp[1] = JS_FALSE;
            return 0;
        }
        if (JS_VALUE_GET_INT(cvm_ret) == FUNC_RET_YIELD_STAR)
            goto handle_yield_star_obj;
    }
    if (likely(gsf->cur_sp > g_stack_buf)) {
        tjit_dec_or_free_val(ctx, gsf->cur_sp[-1]);
        gsf->cur_sp[-1] = JS_UNDEFINED;
    }
    tjit_dec_or_free_val(ctx, cvm_ret);
    tjit_fast_free_generator_stack(ctx, gs);
    JSValue c = sp[offset];
    sp[offset] = JS_UNDEFINED;
    tjit_dec_or_free_val(ctx, c);
    sp[0] = JS_UNDEFINED;
    sp[1] = JS_TRUE;
    return 0;

#undef gst
}

/* AK3: Zero-`async_func_resume` sync generator creator for pure `(OP_set_loc_uninitialized|OP_nop)* + OP_initial_yield`
 * prologues. Pre-warms embedded `pgst` so step 1 immediately enters pure-ASM `gen_for_of_next_stub` (`SUSPENDED_START`)! */
static __attribute__((hot)) int tjit_try_fast_create_generator(JSContext *ctx, JSValue func_obj,
                                                               JSValue this_val, int argc,
                                                               JSValue *call_argv,
                                                               int take_ownership, JSValue *pret)
{
    JSRuntime *rt = ctx->rt;
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_use_debug_interp(rt)))
        return -1;
#endif
    if (unlikely(JS_VALUE_GET_TAG(func_obj) != JS_TAG_OBJECT || rt->in_free ||
                 rt->malloc_state.malloc_limit != 0 || argc < 0 || argc > 64))
        return -1;
    JSObject *fp = JS_VALUE_GET_OBJ(func_obj);
    if (unlikely(fp->class_id != JS_CLASS_GENERATOR_FUNCTION || fp->is_exotic))
        return -1;
    JSFunctionBytecode *cb = fp->u.func.function_bytecode;
    if (cb && unlikely(!cb->byte_code_buf && cb->lazy_state && cb->realm == ctx))
        (void)qjs_lazy_materialize_func(ctx, cb);
    if (unlikely(!cb || cb->func_kind != JS_FUNC_GENERATOR || cb->realm != ctx ||
                 !cb->byte_code_buf || cb->byte_code_len <= 0 || js_check_stack_overflow(rt, 1024)))
        return -1;

    const uint8_t *bc = cb->byte_code_buf;
    uint32_t blen = (uint32_t)cb->byte_code_len;
    uint32_t iy_pos = 0;
    int32_t push_this_loc = -1;
    while (iy_pos < blen) {
        uint8_t op0 = bc[iy_pos];
        if (op0 == OP_initial_yield)
            break;
        if (op0 == OP_set_loc_uninitialized && iy_pos + 3u < blen) {
            if (unlikely(get_u16(bc + iy_pos + 1u) >= (uint32_t)cb->var_count))
                return -1;
            iy_pos += 3u;
        } else if (op0 == OP_push_this && push_this_loc < 0 && iy_pos + 2u < blen &&
                   (cb->is_strict_mode || JS_VALUE_GET_TAG(this_val) == JS_TAG_OBJECT ||
                    JS_IsUndefined(this_val) || JS_IsNull(this_val))) {
            uint8_t op1 = bc[iy_pos + 1u];
            uint32_t tloc;
            uint32_t step;
            if (op1 >= OP_put_loc0 && op1 <= OP_put_loc3) {
                tloc = (uint32_t)(op1 - OP_put_loc0);
                step = 2u;
            } else if (op1 == OP_put_loc8 && iy_pos + 3u < blen) {
                tloc = bc[iy_pos + 2u];
                step = 3u;
            } else if (op1 == OP_put_loc && iy_pos + 4u < blen) {
                tloc = get_u16(bc + iy_pos + 2u);
                step = 4u;
            } else {
                return -1;
            }
            if (unlikely(tloc >= (uint32_t)cb->var_count))
                return -1;
            push_this_loc = (int32_t)tloc;
            iy_pos += step;
        } else if (op0 == OP_nop) {
            iy_pos += 1u;
        } else {
            return -1;
        }
    }
    if (unlikely(iy_pos >= blen || bc[iy_pos] != OP_initial_yield))
        return -1;

    /* Ensure `func_obj.prototype` is a plain own data property (0 observable getter side effects!) */
    TJitRuntime *jrt = rt->tjit_rt;
    JSShape *fsh = fp->shape;
    int proto_ok = 0;
    if (likely(jrt != NULL && fsh != NULL)) {
        uint32_t cidx = (uint32_t)(((uintptr_t)fp >> 5) & (TJIT_CORO_INST_CACHE_SIZE - 1u));
        if (likely(jrt->coro_inst_cache[cidx].fp == (void *)fp &&
                   jrt->coro_inst_cache[cidx].fsh == (void *)fsh &&
                   jrt->coro_inst_cache[cidx].ish != NULL &&
                   jrt->coro_inst_cache[cidx].proto_slot < (uint32_t)fsh->prop_count &&
                   get_shape_prop(fsh)[jrt->coro_inst_cache[cidx].proto_slot].atom ==
                       JS_ATOM_prototype &&
                   !(get_shape_prop(fsh)[jrt->coro_inst_cache[cidx].proto_slot].flags &
                     JS_PROP_TMASK) &&
                   JS_VALUE_GET_TAG(fp->prop[jrt->coro_inst_cache[cidx].proto_slot].u.value) ==
                       JS_TAG_OBJECT)) {
            proto_ok = 1;
        }
    }
    if (unlikely(!proto_ok)) {
        JSProperty *pr = NULL;
        JSShapeProperty *prs = find_own_property(&pr, fp, JS_ATOM_prototype);
        if (!prs || (prs->flags & JS_PROP_TMASK) != 0 ||
            JS_VALUE_GET_TAG(pr->u.value) != JS_TAG_OBJECT)
            return -1;
    }

    if (likely(ctx->interrupt_counter > 1)) {
        --ctx->interrupt_counter;
    } else if (unlikely(js_poll_interrupts(ctx))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }

    if (unlikely(!cb->tjit_code) && jrt && jrt->enabled && cb->tjit_hotness != UINT32_MAX &&
        cb->byte_code_len <= 16384) {
        uint32_t h = ++cb->tjit_hotness;
        uint32_t thr;
        if (jrt->threshold_custom) {
            thr = jrt->threshold;
        } else if (tjit_bc_has_backedge(cb->byte_code_buf, (uint32_t)cb->byte_code_len)) {
            thr = 1u;
        } else if (cb->byte_code_len <= 4096) {
            thr = (cb->byte_code_len <= 256) ? 2u : 3u;
        } else {
            thr = jrt->threshold;
        }
        if (h >= thr) {
            TJitCode *njc = tjit_compile_function_ex(ctx, cb, fp->u.func.var_refs);
            if (njc)
                tjit_bind_code(cb, njc);
            else
                cb->tjit_hotness = UINT32_MAX;
        }
    }

    JSValue obj = tjit_alloc_coro_inst(ctx, func_obj, JS_CLASS_GENERATOR);
    if (unlikely(JS_IsException(obj))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    JSGeneratorData *gs = (JSGeneratorData *)tjit_alloc_gen_data(ctx, sizeof(*gs), 0);
    if (unlikely(!gs)) {
        JS_FreeValue(ctx, obj);
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    int arg_buf_len = cb->arg_count > argc ? cb->arg_count : argc;
    int local_count = arg_buf_len + cb->var_count + cb->stack_size;
    size_t alloc_size = sizeof(JSValue) * (size_t)(local_count > 1 ? local_count : 1) +
                        sizeof(JSVarRef *) * (size_t)cb->var_ref_count;
    JSValue *arg_buf = (JSValue *)tjit_alloc_coro_frame_buf(ctx, alloc_size);
    if (unlikely(!arg_buf)) {
        tjit_free_gen_data(rt, gs, 0);
        JS_FreeValue(ctx, obj);
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }

    gs->state = JS_GENERATOR_STATE_SUSPENDED_START;
    gs->func_state.throw_flag = false;
    gs->func_state.argc = argc;
    JSStackFrame *sf = &gs->func_state.frame;
    sf->is_strict_mode = cb->is_strict_mode;
    sf->is_constructor = false;
    sf->cur_pc = (uint8_t *)(bc + iy_pos + 1u);
    sf->arg_buf = arg_buf;
    sf->arg_count = arg_buf_len;
    sf->var_buf = arg_buf + arg_buf_len;
    sf->cur_sp = sf->var_buf + cb->var_count;
    sf->var_refs = (JSVarRef **)(sf->cur_sp + cb->stack_size);
    sf->var_ref_count = cb->var_ref_count;
    for (int i = 0; i < cb->var_ref_count; i++)
        sf->var_refs[i] = NULL;

    if (take_ownership) {
        sf->cur_func = func_obj;
        gs->func_state.this_val = this_val;
        for (int i = 0; i < argc; i++)
            arg_buf[i] = call_argv[i];
    } else {
        sf->cur_func = js_dup(func_obj);
        gs->func_state.this_val = js_dup(this_val);
        for (int i = 0; i < argc; i++)
            arg_buf[i] = js_dup(call_argv[i]);
    }
    int n_undef = arg_buf_len + cb->var_count;
    for (int i = argc; i < n_undef; i++)
        arg_buf[i] = JS_UNDEFINED;
    for (uint32_t qp = 0; qp < iy_pos;) {
        uint8_t qop = bc[qp];
        if (qop == OP_set_loc_uninitialized) {
            sf->var_buf[get_u16(bc + qp + 1u)] = JS_UNINITIALIZED;
            qp += 3u;
        } else if (qop == OP_push_this) {
            uint8_t qop1 = bc[qp + 1u];
            qp += (qop1 >= OP_put_loc0 && qop1 <= OP_put_loc3) ? 2u
                  : (qop1 == OP_put_loc8)                      ? 3u
                                                               : 4u;
        } else {
            qp += 1u;
        }
    }
    if (push_this_loc >= 0) {
        JSValue tv = gs->func_state.this_val;
        sf->var_buf[push_this_loc] = (!cb->is_strict_mode && (JS_IsUndefined(tv) || JS_IsNull(tv)))
                                         ? js_dup(ctx->global_obj)
                                         : js_dup(tv);
    }

    JS_SetOpaqueInternal(obj, gs);
    sf->cur_gc_obj = &JS_VALUE_GET_OBJ(obj)->header;

    TJitState *pgst = (TJitState *)((uint8_t *)gs + ((sizeof(JSGeneratorData) + 15u) & ~15u));
    pgst->ctx = ctx;
    pgst->b = cb;
    pgst->sf = sf;
    pgst->var_buf = sf->var_buf;
    pgst->arg_buf = arg_buf;
    pgst->cpool = cb->cpool;
    pgst->var_refs = fp->u.func.var_refs;
    pgst->this_obj = gs->func_state.this_val;
    pgst->func_obj = sf->cur_func;
    pgst->new_target = JS_UNDEFINED;
    pgst->argv = vc(arg_buf);
    pgst->argc = argc;
    pgst->stack_buf = sf->cur_sp;

    *pret = obj;
    return 0;
}

static __maybe_unused __attribute__((hot)) int
tjit_asm_gen_fn_call(TJitState *st, JSValue *call_argv, int argc, int mode)
{
    JSContext *ctx = st->ctx;
    int is_method = (mode & 1);
    JSValue func_obj = call_argv[-1];
    JSValue this_val = is_method ? call_argv[-2] : JS_UNDEFINED;
    JSValue res = JS_UNDEFINED;
    int rc = tjit_try_fast_create_generator(ctx, func_obj, this_val, argc, call_argv, 1, &res);
    if (likely(rc == 0)) {
        if (is_method)
            call_argv[-2] = res;
        else
            call_argv[-1] = res;
        return 0;
    }
    if (unlikely(rc > 0))
        return 1;
    tjit_ensure_sf_for_cfunc(st);
    rc = tjit_direct_call_coro_fn(ctx, func_obj, this_val, argc, call_argv, &res);
    if (rc < 0)
        return -1;
    if (unlikely(rc > 0))
        return 1;
    for (int i = 0; i < argc; i++)
        tjit_dec_or_free_val(ctx, call_argv[i]);
    tjit_dec_or_free_val(ctx, func_obj);
    if (is_method) {
        tjit_dec_or_free_val(ctx, this_val);
        call_argv[-2] = res;
    } else {
        call_argv[-1] = res;
    }
    return 0;
}

static __maybe_unused __attribute__((hot)) int tjit_for_of_next_gen_direct(JSContext *ctx,
                                                                           JSValue *sp, int offset)
{
    JSValueConst gv = sp[offset];
    JSValueConst mv = sp[offset + 1];
    if (likely(JS_VALUE_GET_TAG(gv) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(mv) == JS_TAG_OBJECT)) {
        JSObject *go = JS_VALUE_GET_OBJ(gv);
        JSObject *mp = JS_VALUE_GET_OBJ(mv);
        JSRuntime *rt = ctx->rt;
        TJitRuntime *jrt_g = rt->tjit_rt;
        int mp_ok = (jrt_g && mp == (JSObject *)jrt_g->gen_next_cfunc_obj &&
                     jrt_g->gen_next_ctx == (void *)ctx);
        if (unlikely(!mp_ok)) {
            if (mp->class_id == JS_CLASS_C_FUNCTION &&
                mp->u.cfunc.cproto == JS_CFUNC_iterator_next &&
                mp->u.cfunc.c_function.iterator_next == js_generator_next &&
                mp->u.cfunc.magic == 0) {
                mp_ok = 1;
                if (jrt_g) {
                    jrt_g->gen_next_cfunc_obj = (void *)mp;
                    jrt_g->gen_next_ctx = (void *)ctx;
                }
            }
        }
        if (likely(go->class_id == JS_CLASS_GENERATOR && mp_ok)) {
            JSGeneratorData *gs = go->u.generator_data;
            if (likely(gs &&
                       (gs->state == JS_GENERATOR_STATE_SUSPENDED_START ||
                        gs->state == JS_GENERATOR_STATE_SUSPENDED_YIELD ||
                        gs->state == JS_GENERATOR_STATE_SUSPENDED_YIELD_STAR) &&
                       !gs->func_state.throw_flag)) {
                JSStackFrame *gsf = &gs->func_state.frame;
                if (likely(JS_VALUE_GET_TAG(gsf->cur_func) == JS_TAG_OBJECT)) {
                    JSObject *gfn = JS_VALUE_GET_OBJ(gsf->cur_func);
                    if (likely(js_class_has_bytecode(gfn->class_id))) {
                        JSFunctionBytecode *gb = gfn->u.func.function_bytecode;
                        TJitCode *gjc = gb->tjit_code;
                        if (gjc &&
                            unlikely(gjc->tier2_countdown > 0 && --gjc->tier2_countdown == 0))
                            gjc = tjit_upgrade_to_tier2(gb->realm, gb, gfn->u.func.var_refs);
                        if (likely(gjc && !gjc->disabled && ctx->interrupt_counter > 1 &&
                                   (rt->stack_limit == 0 ||
                                    (uintptr_t)__builtin_frame_address(0) >
                                        rt->stack_limit + 2048 * TJIT_STACK_MARGIN_SCALE))) {
                            uint8_t *entry_pc = NULL;
                            if (gsf->cur_pc != gb->byte_code_buf) {
                                uint32_t want = (uint32_t)(gsf->cur_pc - gb->byte_code_buf);
                                if (likely(gjc->last_resume_pc_off == want)) {
                                    entry_pc = gjc->entry + gjc->last_resume_code_off;
                                } else {
                                    const TJitResumeEntry *rtab =
                                        (const TJitResumeEntry *)gjc->resume_tab;
                                    uint32_t lo = 0, hi = gjc->resume_cnt;
                                    while (lo < hi) {
                                        uint32_t mid = (lo + hi) >> 1;
                                        if (rtab[mid].pc_off == want) {
                                            gjc->last_resume_pc_off = want;
                                            gjc->last_resume_code_off = rtab[mid].code_off;
                                            entry_pc = gjc->entry + rtab[mid].code_off;
                                            break;
                                        }
                                        if (rtab[mid].pc_off < want)
                                            lo = mid + 1;
                                        else
                                            hi = mid;
                                    }
                                }
                            }
                            if (likely(gsf->cur_pc == gb->byte_code_buf || entry_pc != NULL)) {
                                --ctx->interrupt_counter;
                                if (gs->state != JS_GENERATOR_STATE_SUSPENDED_START) {
                                    gsf->cur_sp[-1] = JS_UNDEFINED;
                                    gsf->cur_sp[0] = JS_MKVAL(JS_TAG_INT, GEN_MAGIC_NEXT);
                                    gsf->cur_sp++;
                                }
                                gs->state = JS_GENERATOR_STATE_EXECUTING;
                                JSValue *g_var_buf = gsf->var_buf;
                                JSValue *g_stack_buf = g_var_buf + gb->var_count;
                                JSValue *g_sp = gsf->cur_sp;
                                gsf->cur_sp = NULL;
                                gsf->prev_frame = rt->current_stack_frame;
                                rt->current_stack_frame = gsf;

                                TJitState *pgst =
                                    (TJitState *)((uint8_t *)gs +
                                                  ((sizeof(JSGeneratorData) + 15u) & ~15u));
                                if (unlikely(pgst->b != gb || pgst->sf != gsf ||
                                             pgst->var_buf != g_var_buf)) {
                                    pgst->ctx = gb->realm;
                                    pgst->b = gb;
                                    pgst->sf = gsf;
                                    pgst->var_buf = g_var_buf;
                                    pgst->arg_buf = gsf->arg_buf;
                                    pgst->cpool = gb->cpool;
                                    pgst->var_refs = gfn->u.func.var_refs;
                                    pgst->this_obj = gs->func_state.this_val;
                                    pgst->func_obj = gsf->cur_func;
                                    pgst->new_target = JS_UNDEFINED;
                                    pgst->argv = vc(gsf->arg_buf);
                                    pgst->argc = gs->func_state.argc;
                                    pgst->stack_buf = g_stack_buf;
                                }
                                pgst->sp = g_sp;
                                pgst->pc = entry_pc;
                                pgst->exit_kind = TJIT_EXIT_BAILOUT;
#define gst (*pgst)

                                tjit_invoke_entry_caller(rt->tjit_rt, gjc->entry, pgst, ctx);
                                rt->current_stack_frame = gsf->prev_frame;
#undef gst
                                return tjit_finish_gen_for_of_tail(ctx, sp, offset, gs, gjc, pgst);
                            }
                        }
                    }
                }
            }
        }
    }
    return js_generator_for_of_next_fast(ctx, sp, offset);
}

/* D1: Fused synchronous yield* step for generator sub-iterators.
 * Returns: 2 = sub-gen completed (sp[-4]=ret_val, st->sp=sp-3 -> jump past 3x OP_nip),
 *          3 = sub-gen yielded (sp[-1]=iter_res_obj -> jump directly to OP_yield_star),
 *          0 = generic OP_iterator_next fallback (sp[-1]=iter_res_obj -> continue to OP_check_object),
 *          1 = JS exception thrown. */
/* LB-5: Fast Generator IteratorClose (frees gen_val and returns 1 on fast-close hit, 0 on fallback) */
static __maybe_unused int tjit_close_gen_fast(JSContext *ctx, JSValue gen_val)
{
    JSObject *go = JS_VALUE_GET_OBJ(gen_val);
    if (go->class_id != JS_CLASS_GENERATOR || unlikely(go->is_exotic || go->shape->prop_count != 0))
        return 0;
    JSGeneratorData *gs = go->u.generator_data;
    if (gs && gs->state != JS_GENERATOR_STATE_COMPLETED &&
        gs->state != JS_GENERATOR_STATE_SUSPENDED_START) {
        if (gs->state != JS_GENERATOR_STATE_SUSPENDED_YIELD)
            return 0;
        JSStackFrame *sf = &gs->func_state.frame;
        if (JS_VALUE_GET_TAG(sf->cur_func) != JS_TAG_OBJECT)
            return 0;
        JSObject *fn = JS_VALUE_GET_OBJ(sf->cur_func);
        if (!js_class_has_bytecode(fn->class_id))
            return 0;
        TJitCode *jc = fn->u.func.function_bytecode->tjit_code;
        if (!jc || !(jc->flags & TJIT_FLAG_CORO_SIMPLE_CLOSE))
            return 0;
    }
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt))
        return 0;
    JSObject *inst_proto = go->shape->proto;
    if (unlikely(!inst_proto || inst_proto->is_exotic))
        return 0;
    JSObject *gp = inst_proto->shape->proto;
    if (unlikely(!gp || gp != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_GENERATOR]) ||
                 gp->is_exotic))
        return 0;
    uint64_t ep = rt->property_ic_epoch;
    int proto_ok = 0;
    if (likely(ep != 0 && jrt->gen_close_epoch == ep &&
               jrt->gen_close_inst_shape == (void *)inst_proto->shape &&
               jrt->gen_close_gp_shape == (void *)gp->shape)) {
        JSValue rv = gp->prop[jrt->gen_close_ret_slot].u.value;
        proto_ok = (JS_VALUE_GET_TAG(rv) == JS_TAG_OBJECT &&
                    JS_VALUE_GET_OBJ(rv) == (JSObject *)jrt->gen_close_ret_obj);
    } else {
        JSProperty *pr = NULL;
        if (!find_own_property(&pr, inst_proto, JS_ATOM_return)) {
            JSShapeProperty *prs = find_own_property(&pr, gp, JS_ATOM_return);
            if (prs && (prs->flags & JS_PROP_TMASK) == 0 &&
                JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT) {
                JSObject *ret_fn = JS_VALUE_GET_OBJ(pr->u.value);
                if (ret_fn->class_id == JS_CLASS_C_FUNCTION &&
                    ret_fn->u.cfunc.cproto == JS_CFUNC_iterator_next &&
                    ret_fn->u.cfunc.c_function.iterator_next == js_generator_next &&
                    ret_fn->u.cfunc.magic == GEN_MAGIC_RETURN) {
                    jrt->gen_close_inst_shape = (void *)inst_proto->shape;
                    jrt->gen_close_gp_shape = (void *)gp->shape;
                    jrt->gen_close_ret_obj = (void *)ret_fn;
                    jrt->gen_close_ret_slot = (uint32_t)(pr - gp->prop);
                    jrt->gen_close_epoch = ep;
                    proto_ok = 1;
                }
            }
        }
    }
    if (!proto_ok)
        return 0;
    if (gs)
        tjit_fast_free_generator_stack(ctx, gs);
    tjit_dec_or_free_val(ctx, gen_val);
    return 1;
}

static void js_async_generator_complete(JSContext *ctx, JSAsyncGeneratorData *s);
static int js_async_generator_await(JSContext *ctx, JSAsyncGeneratorData *s, JSValue value);
static JSValue async_func_resume(JSContext *ctx, JSAsyncFunctionState *s);

/* F3-6a: Fast AsyncGeneratorNext for empty queue & standard Promise/Object prototypes.
 * If want_raw_iter_result != 0 (caller is fused OP_iterator_next + OP_await!), returns the non-thenable
 * { value, done } object directly without allocating JSPromise / JSPromiseData / JSAsyncGeneratorRequest!
 * Returns 1 when *out_val is populated (including JS_EXCEPTION), 0 to fall back. */
static __maybe_unused int tjit_step_async_gen_sync(JSContext *ctx, JSAsyncGeneratorData *s,
                                                   int argc, JSValueConst *argv, int magic,
                                                   int want_raw_iter_result, JSValue *out_val)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || rt->promise_hook || magic != GEN_MAGIC_NEXT ||
                 !list_empty(&s->queue) || !tjit_promise_proto_std_fast(ctx, jrt)))
        return 0;
    if (unlikely(ctx->interrupt_counter <= 4 || js_check_stack_overflow(rt, 4608)))
        return 0;

    if (s->state == JS_ASYNC_GENERATOR_STATE_COMPLETED) {
        JSValue ir = js_create_iterator_result(ctx, JS_UNDEFINED, true);
        if (unlikely(JS_IsException(ir))) {
            *out_val = JS_EXCEPTION;
            return 1;
        }
        if (want_raw_iter_result && likely(js_async_value_non_thenable(ctx, ir))) {
            *out_val = ir;
            return 1;
        }
        JSValue prom = js_promise_new(ctx, JS_UNDEFINED, NULL);
        if (unlikely(JS_IsException(prom))) {
            JS_FreeValue(ctx, ir);
            *out_val = JS_EXCEPTION;
            return 1;
        }
        JSPromiseData *pd = JS_VALUE_GET_OBJ(prom)->u.promise_data;
        pd->promise_state = JS_PROMISE_FULFILLED;
        pd->promise_result = ir;
        *out_val = prom;
        return 1;
    }

    if (s->state != JS_ASYNC_GENERATOR_STATE_SUSPENDED_START &&
        s->state != JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD)
        return 0;

    /* Link a stack request while executing so re-entrant s.next() queues cleanly behind it!
     * If re-entrant code settles it early, we allocate a real promise beforeresume_next touches it. */
    JSValue prom = JS_UNINITIALIZED;
    JSAsyncGeneratorRequest *heap_req = NULL;
    if (!want_raw_iter_result) {
        prom = js_promise_new(ctx, JS_UNDEFINED, NULL);
        if (unlikely(JS_IsException(prom))) {
            *out_val = JS_EXCEPTION;
            return 1;
        }
    }

    JSAsyncGeneratorRequest stack_req;
    stack_req.completion_type = GEN_MAGIC_NEXT;
    stack_req.result = (argc > 0) ? js_dup(argv[0]) : JS_UNDEFINED;
    stack_req.promise = JS_UNINITIALIZED;
    stack_req.resolving_funcs[0] = JS_UNDEFINED;
    stack_req.resolving_funcs[1] = JS_UNDEFINED;
    list_add_tail(&stack_req.link, &s->queue);

    if (s->state == JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD) {
        s->func_state.frame.cur_sp[-1] = js_dup(stack_req.result);
        s->func_state.frame.cur_sp[0] = js_int32(GEN_MAGIC_NEXT);
        s->func_state.frame.cur_sp++;
    }
    s->func_state.throw_flag = false;
    s->state = JS_ASYNC_GENERATOR_STATE_EXECUTING;

    JSValue func_ret = async_func_resume(ctx, &s->func_state);

    /* Fast common case: synchronous yield or completion with no re-entrant queue entries! */
    if (likely(s->queue.next == &stack_req.link && s->queue.prev == &stack_req.link)) {
        if (likely(!JS_IsException(func_ret))) {
            if (JS_VALUE_GET_TAG(func_ret) == JS_TAG_INT) {
                int code = JS_VALUE_GET_INT(func_ret);
                JSValue yval = s->func_state.frame.cur_sp[-1];
                s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
                if (likely(code == FUNC_RET_YIELD || code == FUNC_RET_YIELD_STAR)) {
                    list_del(&stack_req.link);
                    JS_FreeValue(ctx, stack_req.result);
                    s->state = (code == FUNC_RET_YIELD_STAR)
                                   ? JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD_STAR
                                   : JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD;
                    JSValue ir = js_create_iterator_result(ctx, yval, false);
                    if (unlikely(JS_IsException(ir))) {
                        JS_FreeValue(ctx, prom);
                        *out_val = JS_EXCEPTION;
                        return 1;
                    }
                    if (want_raw_iter_result &&
                        likely(!rt->promise_hook && js_async_value_non_thenable(ctx, ir))) {
                        --ctx->interrupt_counter;
                        *out_val = ir;
                        return 1;
                    }
                    if (JS_IsUninitialized(prom)) {
                        prom = js_promise_new(ctx, JS_UNDEFINED, NULL);
                        if (unlikely(JS_IsException(prom))) {
                            JS_FreeValue(ctx, ir);
                            *out_val = JS_EXCEPTION;
                            return 1;
                        }
                    }
                    if (likely(!rt->promise_hook && js_async_value_non_thenable(ctx, ir))) {
                        --ctx->interrupt_counter;
                        JSPromiseData *pd = JS_VALUE_GET_OBJ(prom)->u.promise_data;
                        pd->promise_state = JS_PROMISE_FULFILLED;
                        pd->promise_result = ir;
                        *out_val = prom;
                        return 1;
                    }
                    fulfill_or_reject_promise(ctx, prom, ir, 0);
                    JS_FreeValue(ctx, ir);
                    *out_val = prom;
                    return 1;
                }
                /* FUNC_RET_AWAIT: migrate stack_req to heap_req before suspending! */
                if (JS_IsUninitialized(prom)) {
                    prom = js_promise_new(ctx, JS_UNDEFINED, NULL);
                    if (unlikely(JS_IsException(prom))) {
                        list_del(&stack_req.link);
                        JS_FreeValue(ctx, stack_req.result);
                        JS_FreeValue(ctx, yval);
                        *out_val = JS_EXCEPTION;
                        return 1;
                    }
                }
                heap_req = (JSAsyncGeneratorRequest *)js_mallocz(ctx, sizeof(*heap_req));
                if (unlikely(!heap_req)) {
                    list_del(&stack_req.link);
                    JS_FreeValue(ctx, stack_req.result);
                    JS_FreeValue(ctx, yval);
                    JS_FreeValue(ctx, prom);
                    *out_val = JS_EXCEPTION;
                    return 1;
                }
                heap_req->completion_type = GEN_MAGIC_NEXT;
                heap_req->result = stack_req.result;
                heap_req->promise = js_dup(prom);
                heap_req->resolving_funcs[0] = JS_UNDEFINED;
                heap_req->resolving_funcs[1] = JS_UNDEFINED;
                list_del(&stack_req.link);
                list_add_tail(&heap_req->link, &s->queue);
                int arc = js_async_generator_await(ctx, s, yval);
                JS_FreeValue(ctx, yval);
                if (unlikely(arc < 0)) {
                    s->func_state.throw_flag = true;
                    js_async_generator_resume_next(ctx, s);
                }
                *out_val = prom;
                return 1;
            }
            /* Normal generator return (JS_IsUndefined(func_ret)) */
            JSValue rval = s->func_state.frame.cur_sp[-1];
            s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
            list_del(&stack_req.link);
            JS_FreeValue(ctx, stack_req.result);
            js_async_generator_complete(ctx, s);
            JSValue ir = js_create_iterator_result(ctx, rval, true);
            if (unlikely(JS_IsException(ir))) {
                JS_FreeValue(ctx, prom);
                *out_val = JS_EXCEPTION;
                return 1;
            }
            if (want_raw_iter_result &&
                likely(!rt->promise_hook && js_async_value_non_thenable(ctx, ir))) {
                --ctx->interrupt_counter;
                *out_val = ir;
                return 1;
            }
            if (JS_IsUninitialized(prom)) {
                prom = js_promise_new(ctx, JS_UNDEFINED, NULL);
                if (unlikely(JS_IsException(prom))) {
                    JS_FreeValue(ctx, ir);
                    *out_val = JS_EXCEPTION;
                    return 1;
                }
            }
            if (likely(!rt->promise_hook && js_async_value_non_thenable(ctx, ir))) {
                --ctx->interrupt_counter;
                JSPromiseData *pd = JS_VALUE_GET_OBJ(prom)->u.promise_data;
                pd->promise_state = JS_PROMISE_FULFILLED;
                pd->promise_result = ir;
                *out_val = prom;
                return 1;
            }
            fulfill_or_reject_promise(ctx, prom, ir, 0);
            JS_FreeValue(ctx, ir);
            *out_val = prom;
            return 1;
        }
    }

    /* Slow fallback: either an exception occurred or re-entrant s.next() queued behind stack_req! */
    if (JS_IsUninitialized(prom)) {
        JSValue saved_exc = JS_UNINITIALIZED;
        if (JS_IsException(func_ret)) {
            saved_exc = rt->current_exception;
            rt->current_exception = JS_UNINITIALIZED;
        }
        prom = js_promise_new(ctx, JS_UNDEFINED, NULL);
        if (!JS_IsUninitialized(saved_exc))
            rt->current_exception = saved_exc;
        if (unlikely(JS_IsException(prom))) {
            list_del(&stack_req.link);
            JS_FreeValue(ctx, stack_req.result);
            if (!JS_IsException(func_ret))
                JS_FreeValue(ctx, func_ret);
            *out_val = JS_EXCEPTION;
            return 1;
        }
    }
    heap_req = (JSAsyncGeneratorRequest *)js_mallocz(ctx, sizeof(*heap_req));
    if (unlikely(!heap_req)) {
        list_del(&stack_req.link);
        JS_FreeValue(ctx, stack_req.result);
        JS_FreeValue(ctx, prom);
        *out_val = JS_EXCEPTION;
        return 1;
    }
    heap_req->completion_type = GEN_MAGIC_NEXT;
    heap_req->result = stack_req.result;
    heap_req->promise = js_dup(prom);
    heap_req->resolving_funcs[0] = JS_UNDEFINED;
    heap_req->resolving_funcs[1] = JS_UNDEFINED;
    heap_req->link.prev = stack_req.link.prev;
    heap_req->link.next = stack_req.link.next;
    heap_req->link.prev->next = &heap_req->link;
    heap_req->link.next->prev = &heap_req->link;

    if (JS_IsException(func_ret)) {
        JSValue err = JS_GetException(ctx);
        js_async_generator_complete(ctx, s);
        fulfill_or_reject_promise(ctx, heap_req->promise, err, 1);
        list_del(&heap_req->link);
        JS_FreeValue(ctx, heap_req->result);
        JS_FreeValue(ctx, heap_req->promise);
        js_free_rt(rt, heap_req);
        JS_FreeValue(ctx, err);
        if (!list_empty(&s->queue))
            js_async_generator_resume_next(ctx, s);
        *out_val = prom;
        return 1;
    }
    if (JS_VALUE_GET_TAG(func_ret) == JS_TAG_INT) {
        int code = JS_VALUE_GET_INT(func_ret);
        JSValue yval = s->func_state.frame.cur_sp[-1];
        s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
        if (code == FUNC_RET_AWAIT) {
            int arc = js_async_generator_await(ctx, s, yval);
            JS_FreeValue(ctx, yval);
            if (arc < 0) {
                s->func_state.throw_flag = true;
                js_async_generator_resume_next(ctx, s);
            }
            *out_val = prom;
            return 1;
        }
        s->state = (code == FUNC_RET_YIELD_STAR) ? JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD_STAR
                                                 : JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD;
        JSValue ir = js_create_iterator_result(ctx, yval, false);
        fulfill_or_reject_promise(ctx, heap_req->promise, ir, 0);
        JS_FreeValue(ctx, ir);
    } else {
        JSValue rval = s->func_state.frame.cur_sp[-1];
        s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
        js_async_generator_complete(ctx, s);
        JSValue ir = js_create_iterator_result(ctx, rval, true);
        fulfill_or_reject_promise(ctx, heap_req->promise, ir, 0);
        JS_FreeValue(ctx, ir);
    }
    list_del(&heap_req->link);
    JS_FreeValue(ctx, heap_req->result);
    JS_FreeValue(ctx, heap_req->promise);
    js_free_rt(rt, heap_req);
    if (!list_empty(&s->queue))
        js_async_generator_resume_next(ctx, s);
    *out_val = prom;
    return 1;
}

static inline int tjit_obj_proto_no_then_fast(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) || rt->property_ic_epoch == 0))
        return 0;
    JSObject *oproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
    (void)jrt;
    JSProperty *op_pr = NULL;
    if (!oproto->is_exotic && !oproto->shape->proto &&
        !find_own_property(&op_pr, oproto, JS_ATOM_then))
        return 1;
    return 0;
}

/* G8-4: Zero-allocation unboxed synchronous step for fused
 * `OP_iterator_next + OP_await + OP_iterator_get_value_done` on JS_CLASS_ASYNC_GENERATOR!
 * Returns:
 *   2 = unboxed (value, done) ready in *out_val / *out_done (0 {value,done} JSObject alloc, 0 OP_await!),
 *   1 = async/exception/raw *out_val produced for normal OP_iterator_next (JS_EXCEPTION if threw),
 *   0 = fallback to generic OP_iterator_next. */
static __maybe_unused int tjit_step_async_gen_unboxed(JSContext *ctx, JSValue gen_val,
                                                      JSValue *out_val, int *out_done)
{
    if (unlikely(JS_VALUE_GET_TAG(gen_val) != JS_TAG_OBJECT))
        return 0;
    JSObject *go = JS_VALUE_GET_OBJ(gen_val);
    if (unlikely(go->class_id != JS_CLASS_ASYNC_GENERATOR || !go->u.async_generator_data))
        return 0;
    JSAsyncGeneratorData *s = go->u.async_generator_data;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || rt->promise_hook || !list_empty(&s->queue) ||
                 !tjit_promise_proto_std_fast(ctx, jrt) || !tjit_obj_proto_no_then_fast(ctx, jrt)))
        return 0;
    if (unlikely(ctx->interrupt_counter <= 4 || js_check_stack_overflow(rt, 4608)))
        return 0;

    if (s->state == JS_ASYNC_GENERATOR_STATE_COMPLETED) {
        --ctx->interrupt_counter;
        *out_val = JS_UNDEFINED;
        *out_done = 1;
        return 2;
    }
    if (s->state != JS_ASYNC_GENERATOR_STATE_SUSPENDED_START &&
        s->state != JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD)
        return 0;

    JSAsyncGeneratorRequest stack_req;
    stack_req.completion_type = GEN_MAGIC_NEXT;
    stack_req.result = JS_UNDEFINED;
    stack_req.promise = JS_UNINITIALIZED;
    stack_req.resolving_funcs[0] = JS_UNDEFINED;
    stack_req.resolving_funcs[1] = JS_UNDEFINED;
    list_add_tail(&stack_req.link, &s->queue);

    if (s->state == JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD) {
        s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
        s->func_state.frame.cur_sp[0] = js_int32(GEN_MAGIC_NEXT);
        s->func_state.frame.cur_sp++;
    }
    s->func_state.throw_flag = false;
    s->state = JS_ASYNC_GENERATOR_STATE_EXECUTING;

    JSValue func_ret = async_func_resume(ctx, &s->func_state);

    if (likely(s->queue.next == &stack_req.link && s->queue.prev == &stack_req.link &&
               !JS_IsException(func_ret) && !rt->promise_hook &&
               tjit_obj_proto_no_then_fast(ctx, jrt))) {
        if (JS_VALUE_GET_TAG(func_ret) == JS_TAG_INT) {
            int code = JS_VALUE_GET_INT(func_ret);
            if (likely(code == FUNC_RET_YIELD || code == FUNC_RET_YIELD_STAR)) {
                JSValue yval = s->func_state.frame.cur_sp[-1];
                s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
                list_del(&stack_req.link);
                s->state = (code == FUNC_RET_YIELD_STAR)
                               ? JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD_STAR
                               : JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD;
                --ctx->interrupt_counter;
                *out_val = yval;
                *out_done = 0;
                return 2;
            }
        } else {
            JSValue rval = s->func_state.frame.cur_sp[-1];
            s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
            list_del(&stack_req.link);
            js_async_generator_complete(ctx, s);
            --ctx->interrupt_counter;
            *out_val = rval;
            *out_done = 1;
            return 2;
        }
    }

    /* Suspended at inner OP_await, threw exception, or re-entrant queue mutation:
     * materialize exact Promise + heap_req just like tjit_step_async_gen_sync! */
    JSValue saved_exc = JS_UNINITIALIZED;
    if (JS_IsException(func_ret)) {
        saved_exc = rt->current_exception;
        rt->current_exception = JS_UNINITIALIZED;
    }
    JSValue prom = js_promise_new(ctx, JS_UNDEFINED, NULL);
    if (!JS_IsUninitialized(saved_exc))
        rt->current_exception = saved_exc;
    if (unlikely(JS_IsException(prom))) {
        list_del(&stack_req.link);
        if (!JS_IsException(func_ret))
            JS_FreeValue(ctx, func_ret);
        *out_val = JS_EXCEPTION;
        return 1;
    }
    JSAsyncGeneratorRequest *heap_req =
        (JSAsyncGeneratorRequest *)js_mallocz(ctx, sizeof(*heap_req));
    if (unlikely(!heap_req)) {
        list_del(&stack_req.link);
        JS_FreeValue(ctx, prom);
        *out_val = JS_EXCEPTION;
        return 1;
    }
    heap_req->completion_type = GEN_MAGIC_NEXT;
    heap_req->result = JS_UNDEFINED;
    heap_req->promise = js_dup(prom);
    heap_req->resolving_funcs[0] = JS_UNDEFINED;
    heap_req->resolving_funcs[1] = JS_UNDEFINED;
    heap_req->link.prev = stack_req.link.prev;
    heap_req->link.next = stack_req.link.next;
    heap_req->link.prev->next = &heap_req->link;
    heap_req->link.next->prev = &heap_req->link;

    if (JS_IsException(func_ret)) {
        JSValue err = JS_GetException(ctx);
        js_async_generator_complete(ctx, s);
        fulfill_or_reject_promise(ctx, heap_req->promise, err, 1);
        list_del(&heap_req->link);
        JS_FreeValue(ctx, heap_req->promise);
        js_free_rt(rt, heap_req);
        JS_FreeValue(ctx, err);
        if (!list_empty(&s->queue))
            js_async_generator_resume_next(ctx, s);
        *out_val = prom;
        return 1;
    }
    if (JS_VALUE_GET_TAG(func_ret) == JS_TAG_INT) {
        int code = JS_VALUE_GET_INT(func_ret);
        JSValue yval = s->func_state.frame.cur_sp[-1];
        s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
        if (code == FUNC_RET_AWAIT) {
            int arc = js_async_generator_await(ctx, s, yval);
            JS_FreeValue(ctx, yval);
            if (arc < 0) {
                s->func_state.throw_flag = true;
                js_async_generator_resume_next(ctx, s);
            }
            *out_val = prom;
            return 1;
        }
        s->state = (code == FUNC_RET_YIELD_STAR) ? JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD_STAR
                                                 : JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD;
        JSValue ir = js_create_iterator_result(ctx, yval, false);
        fulfill_or_reject_promise(ctx, heap_req->promise, ir, 0);
        JS_FreeValue(ctx, ir);
    } else {
        JSValue rval = s->func_state.frame.cur_sp[-1];
        s->func_state.frame.cur_sp[-1] = JS_UNDEFINED;
        js_async_generator_complete(ctx, s);
        JSValue ir = js_create_iterator_result(ctx, rval, true);
        fulfill_or_reject_promise(ctx, heap_req->promise, ir, 0);
        JS_FreeValue(ctx, ir);
    }
    list_del(&heap_req->link);
    JS_FreeValue(ctx, heap_req->promise);
    js_free_rt(rt, heap_req);
    if (!list_empty(&s->queue))
        js_async_generator_resume_next(ctx, s);
    *out_val = prom;
    return 1;
}

static __maybe_unused int tjit_fast_for_await_next_obj(JSContext *ctx, JSValue gen_val,
                                                       JSValue *out_val)
{
    if (unlikely(JS_VALUE_GET_TAG(gen_val) != JS_TAG_OBJECT))
        return 0;
    JSObject *go = JS_VALUE_GET_OBJ(gen_val);
    if (unlikely(go->class_id != JS_CLASS_ASYNC_GENERATOR || !go->u.async_generator_data))
        return 0;
    return tjit_step_async_gen_sync(ctx, go->u.async_generator_data, 0, NULL, GEN_MAGIC_NEXT, 1,
                                    out_val);
}

/* G8-3: Pure-ASM Sync Generator OP_for_of_next Resume Stub!
 * Inputs: RAX = go (JSObject* with class_id == JS_CLASS_GENERATOR),
 *         RSI = sp + offset, EDX = offset (-3 - depth), RCX = caller after_pc,
 *         RBX = caller TJitState*, R12 = ctx, R13 = caller sp.
 * Outputs: EAX = 0 (sp[0]=val, sp[1]=done), 1 (slow fallback), -1 (exception). */
static __maybe_unused uint8_t *tjit_ensure_gen_for_of_next_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#ifdef __x86_64__
    if (jrt->gen_for_of_next_stub)
        return jrt->gen_for_of_next_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t fb_lbl = tb_new_label(c), tail_lbl = tb_new_label(c);
    const int32_t PGST_OFF = (int32_t)((sizeof(JSGeneratorData) + 15u) & ~15u);

    x_arch_entry(c);
    /* 1. Verify cached generator next C function (jrt->gen_next_ctx == R12 && sp[offset+1] == gen_next_cfunc_obj) */
    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)&jrt->gen_next_ctx);
    x_cmp64_mr(c, X_R8, 0, X_R12);
    x_jcc(c, X_CC_NE, fb_lbl);
    x_cmp32_mi(c, X_RSI, 24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, fb_lbl);
    x_mov_rm(c, X_R9, X_RSI, 16);
    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)&jrt->gen_next_cfunc_obj);
    x_cmp64_mr(c, X_R8, 0, X_R9);
    x_jcc(c, X_CC_NE, fb_lbl);

    /* 2. Load gs = go->u.generator_data, verify state in {SUSPENDED_START(0), SUSPENDED_YIELD(1)} && !throw_flag */
    _Static_assert(JS_GENERATOR_STATE_SUSPENDED_START == 0 &&
                       JS_GENERATOR_STATE_SUSPENDED_YIELD == 1,
                   "gen state order");
    x_mov_rm(c, X_R8, X_RAX, offsetof(JSObject, u.generator_data));
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, fb_lbl);
    if (sizeof(((JSGeneratorData *)0)->state) == 4)
        x_cmp32_mi(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_YIELD);
    else
        x_cmp8_mi(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_YIELD);
    x_jcc(c, X_CC_A, fb_lbl);
    if (sizeof(((JSGeneratorData *)0)->func_state.throw_flag) == 4)
        x_cmp32_mi(c, X_R8, offsetof(JSGeneratorData, func_state.throw_flag), 0);
    else
        x_cmp8_mi(c, X_R8, offsetof(JSGeneratorData, func_state.throw_flag), 0);
    x_jcc(c, X_CC_NE, fb_lbl);

    /* 3. Load gsf (&gs->func_state.frame), gfn, gb, gjc, and pgst */
    x_lea(c, X_R9, X_R8, offsetof(JSGeneratorData, func_state.frame));
    x_cmp32_mi(c, X_R9, offsetof(JSStackFrame, cur_func) + 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, fb_lbl);
    x_mov_rm(c, X_R10, X_R9, offsetof(JSStackFrame, cur_func));
    x_movzx16_rm(c, X_R11, X_R10, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_R11, JS_CLASS_GENERATOR_FUNCTION);
    x_jcc(c, X_CC_NE, fb_lbl);
    x_mov_rm(c, X_R10, X_R10, offsetof(JSObject, u.func.function_bytecode)); /* gb */
    x_mov_rm(c, X_R11, X_R10, offsetof(JSFunctionBytecode, tjit_code));      /* gjc */
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, fb_lbl);
    x_cmp8_mi(c, X_R11, offsetof(TJitCode, disabled), 0);
    x_jcc(c, X_CC_NE, fb_lbl);
    {
        int32_t g_cd_ok = tb_new_label(c);
        x_cmp32_mi(c, X_R11, offsetof(TJitCode, tier2_countdown), 1);
        x_jcc(c, X_CC_E, fb_lbl);
        x_jcc(c, X_CC_B, g_cd_ok);
        x_sub32_mi(c, X_R11, offsetof(TJitCode, tier2_countdown), 1);
        tb_bind(c, g_cd_ok);
    }

    /* Verify embedded pgst is already warmed (pgst->b == gb && pgst->sf == gsf) */
    x_lea(c, X_RDI, X_R8, PGST_OFF);
    x_cmp64_mr(c, X_RDI, offsetof(TJitState, b), X_R10);
    x_jcc(c, X_CC_NE, fb_lbl);
    x_cmp64_mr(c, X_RDI, offsetof(TJitState, sf), X_R9);
    x_jcc(c, X_CC_NE, fb_lbl);

    /* 4. Check interrupt_counter > 1 & native stack margin */
    x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
    x_jcc(c, X_CC_LE, fb_lbl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
    x_add64_ri(c, X_RAX, 3072 * TJIT_STACK_MARGIN_SCALE);
    x_cmp64_rr(c, X_RSP, X_RAX);
    x_jcc(c, X_CC_B, fb_lbl);

    /* 5. Match gsf->cur_pc - gb->byte_code_buf against gjc->last_resume_pc_off,
     *    or binary-search gjc->resume_tab inline for multi-yield generators (js-tokens)! */
    {
        int32_t rs_hit = tb_new_label(c), rs_loop = tb_new_label(c), rs_gt = tb_new_label(c),
                rs_found = tb_new_label(c);
        x_mov_rm(c, X_RAX, X_R9, offsetof(JSStackFrame, cur_pc));
        x_mov_rm(c, X_RSI, X_R10, offsetof(JSFunctionBytecode, byte_code_buf));
        x_sub64_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_E, fb_lbl);
        x_mov32_rm(c, X_RSI, X_R11, offsetof(TJitCode, last_resume_pc_off));
        x_cmp64_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_E, rs_hit);

        /* Binary search gjc->resume_tab (8B entries: uint32_t pc_off, uint32_t code_off)
         * Preserve RDX (offset), RCX (after_pc), R8 (gs), R9 (gsf), R11 (gjc), RDI (pgst);
         * R10 is no longer needed once RAX = want is computed! */
        x_mov_rm(c, X_R10, X_R11, offsetof(TJitCode, resume_tab));
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, fb_lbl);
        x_push(c, X_RDX);
        x_push(c, X_RCX);
        x_xor32_rr(c, X_RDX, X_RDX);                                   /* lo = 0 */
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(TJitCode, resume_cnt)); /* hi = resume_cnt */
        tb_bind(c, rs_loop);
        x_cmp32_rr(c, X_RDX, X_RCX);
        if (1) {
            int32_t rs_miss = tb_new_label(c);
            x_jcc(c, X_CC_AE, rs_miss);
            x_lea(c, X_RSI, X_RDX, 0);
            x_add32_rr(c, X_RSI, X_RCX);
            x_shr32_ri(c, X_RSI, 1); /* mid = (lo + hi) >> 1 */
            /* Compare rtab[mid].pc_off (at [R10 + RSI*8]) vs EAX (want) */
            x_shl64_ri(c, X_RSI, 3);
            x_add64_rr(c, X_RSI, X_R10);
            x_cmp32_rm(c, X_RAX, X_RSI, 0);
            x_jcc(c, X_CC_E, rs_found);
            x_jcc(c, X_CC_A, rs_gt);
            /* rtab[mid].pc_off > want -> hi = mid */
            x_sub64_rr(c, X_RSI, X_R10);
            x_shr32_ri(c, X_RSI, 3);
            x_mov32_rr(c, X_RCX, X_RSI);
            x_jmp(c, rs_loop);
            tb_bind(c, rs_gt);
            /* rtab[mid].pc_off < want -> lo = mid + 1 */
            x_sub64_rr(c, X_RSI, X_R10);
            x_shr32_ri(c, X_RSI, 3);
            x_lea(c, X_RDX, X_RSI, 1);
            x_jmp(c, rs_loop);

            tb_bind(c, rs_miss);
            x_pop(c, X_RCX);
            x_pop(c, X_RDX);
            x_jmp(c, fb_lbl);
        }
        tb_bind(c, rs_found);
        x_mov32_mr(c, X_R11, offsetof(TJitCode, last_resume_pc_off), X_RAX);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_mov32_mr(c, X_R11, offsetof(TJitCode, last_resume_code_off), X_RAX);
        x_pop(c, X_RCX);
        x_pop(c, X_RDX);
        tb_bind(c, rs_hit);
    }

    /* === HOT ZERO-C-CALL GENERATOR RESUME! === */
    x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
    x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
    {
        int32_t gfn_sf_ok = tb_new_label(c);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, gfn_sf_ok);
        x_sub64_ri(c, X_RSP, 56);
        x_mov_mr(c, X_RSP, 0, X_R8);
        x_mov_mr(c, X_RSP, 8, X_R9);
        x_mov_mr(c, X_RSP, 16, X_R11);
        x_mov_mr(c, X_RSP, 24, X_RDI);
        x_mov_mr(c, X_RSP, 32, X_RDX);
        x_mov_mr(c, X_RSP, 40, X_RCX);
        x_lea(c, X_RAX, X_RCX, -2);
        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        x_call_c_reg(c, X_RAX);
        x_mov_rm(c, X_R8, X_RSP, 0);
        x_mov_rm(c, X_R9, X_RSP, 8);
        x_mov_rm(c, X_R11, X_RSP, 16);
        x_mov_rm(c, X_RDI, X_RSP, 24);
        x_mov_rm(c, X_RDX, X_RSP, 32);
        x_mov_rm(c, X_RCX, X_RSP, 40);
        x_add64_ri(c, X_RSP, 56);
        x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
        tb_bind(c, gfn_sf_ok);
    }
    x_mov_mr(c, X_RAX, offsetof(JSStackFrame, cur_pc), X_RCX);

    x_sub64_ri(c, X_RSP, 56);        /* 56 + 8 ret = 64B (16B aligned!) */
    x_mov_mr(c, X_RSP, 0, X_R8);     /* gs */
    x_mov_mr(c, X_RSP, 8, X_R9);     /* gsf */
    x_mov_mr(c, X_RSP, 16, X_R11);   /* gjc */
    x_mov_mr(c, X_RSP, 24, X_RDI);   /* pgst */
    x_mov32_mr(c, X_RSP, 32, X_RDX); /* offset */

    x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);

    /* Push (JS_UNDEFINED, GEN_MAGIC_NEXT) onto gsf->cur_sp only when state == SUSPENDED_YIELD */
    {
        int32_t g_skip_push = tb_new_label(c);
        x_mov_rm(c, X_RAX, X_R9, offsetof(JSStackFrame, cur_sp));
        if (sizeof(((JSGeneratorData *)0)->state) == 4)
            x_cmp32_mi(c, X_R8, offsetof(JSGeneratorData, state),
                       JS_GENERATOR_STATE_SUSPENDED_START);
        else
            x_cmp8_mi(c, X_R8, offsetof(JSGeneratorData, state),
                      JS_GENERATOR_STATE_SUSPENDED_START);
        x_jcc(c, X_CC_E, g_skip_push);
        x_mov_mi32(c, X_RAX, -16, 0);
        x_mov_mi32(c, X_RAX, -8, JS_TAG_UNDEFINED);
        x_mov_mi32(c, X_RAX, 0, GEN_MAGIC_NEXT);
        x_mov_mi32(c, X_RAX, 8, JS_TAG_INT);
        x_add64_ri(c, X_RAX, 16);
        tb_bind(c, g_skip_push);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_mov_mr(c, X_R9, offsetof(JSStackFrame, cur_sp), X_RCX);
        x_mov_mr(c, X_RDI, offsetof(TJitState, sp), X_RAX);
    }

    if (sizeof(((JSGeneratorData *)0)->state) == 4)
        x_mov32_mi32(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_EXECUTING);
    else {
        x_mov8_mi(c, X_R8, (int32_t)offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_EXECUTING);
    }

    /* Link gsf into rt->current_stack_frame */
    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDX, X_RCX, offsetof(JSRuntime, current_stack_frame));
    x_mov_mr(c, X_R9, offsetof(JSStackFrame, prev_frame), X_RDX);
    x_mov_mr(c, X_RCX, offsetof(JSRuntime, current_stack_frame), X_R9);

    /* Compute entry_pc = gjc->entry + gjc->last_resume_code_off */
    x_mov_rm(c, X_RAX, X_R11, offsetof(TJitCode, entry));
    x_mov32_rm(c, X_RDX, X_R11, offsetof(TJitCode, last_resume_code_off));
    x_add64_rr(c, X_RDX, X_RAX);
    x_mov_mr(c, X_RDI, offsetof(TJitState, pc), X_RDX);
    x_mov32_mi32(c, X_RDI, offsetof(TJitState, exit_kind), TJIT_EXIT_BAILOUT);

    x_call_reg(c, X_RAX);

    x_mov_rm(c, X_R8, X_RSP, 0);
    x_mov_rm(c, X_R9, X_RSP, 8);
    x_mov_rm(c, X_R11, X_RSP, 16);
    x_mov_rm(c, X_RDI, X_RSP, 24);

    /* Unlink rt->current_stack_frame = gsf->prev_frame */
    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDX, X_R9, offsetof(JSStackFrame, prev_frame));
    x_mov_mr(c, X_RCX, offsetof(JSRuntime, current_stack_frame), X_RDX);

    x_cmp32_mi(c, X_RDI, offsetof(TJitState, exit_kind), TJIT_EXIT_YIELD);
    x_jcc(c, X_CC_NE, tail_lbl);
    x_cmp32_mi(c, X_RDI, offsetof(TJitState, result) + 8, JS_TAG_INT);
    x_jcc(c, X_CC_NE, tail_lbl);
    x_cmp32_mi(c, X_RDI, offsetof(TJitState, result), FUNC_RET_YIELD);
    x_jcc(c, X_CC_NE, tail_lbl);

    /* Fast FUNC_RET_YIELD transfer: g_sp[-1] -> caller sp[0], sp[1] = JS_FALSE */
    x_mov32_mi32(c, X_R11, offsetof(TJitCode, bailout_streak), 0);
    x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitState, pc));
    x_mov_mr(c, X_R9, offsetof(JSStackFrame, cur_pc), X_RAX);
    x_mov_rm(c, X_RCX, X_RDI, offsetof(TJitState, sp));
    x_mov_mr(c, X_R9, offsetof(JSStackFrame, cur_sp), X_RCX);
    if (sizeof(((JSGeneratorData *)0)->state) == 4)
        x_mov32_mi32(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_YIELD);
    else {
        x_mov8_mi(c, X_R8, (int32_t)offsetof(JSGeneratorData, state),
                  JS_GENERATOR_STATE_SUSPENDED_YIELD);
    }

    x_load_jsval(c, X_RAX, X_RDX, X_RCX, -16);
    x_mov_mi32(c, X_RCX, -16, 0);
    x_mov_mi32(c, X_RCX, -8, JS_TAG_UNDEFINED);
    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
    x_mov_mi32(c, X_R13, 16, 0);
    x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
    x_add64_ri(c, X_RSP, 56);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    /* Completion / YIELD_STAR / exception / bailout tail */
    tb_bind(c, tail_lbl);
    x_mov_rr(c, X_R9, X_RDI);        /* arg6: pgst */
    x_mov_rr(c, X_RCX, X_R8);        /* arg4: gs */
    x_mov_rr(c, X_R8, X_R11);        /* arg5: gjc */
    x_mov32_rm(c, X_RDX, X_RSP, 32); /* arg3: offset */
    x_mov_rr(c, X_RSI, X_R13);       /* arg2: sp */
    x_mov_rr(c, X_RDI, X_R12);       /* arg1: ctx */
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_finish_gen_for_of_tail);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 56);
    x_ret(c);

    /* Cold/initial miss -> tail-jump directly to tjit_for_of_next_gen_direct(ctx, sp, offset) */
    tb_bind(c, fb_lbl);
    x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
    x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
    {
        int32_t gfb_sf_ok = tb_new_label(c);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, gfb_sf_ok);
        x_sub64_ri(c, X_RSP, 24);
        x_mov_mr(c, X_RSP, 0, X_RDX);
        x_mov_mr(c, X_RSP, 8, X_RCX);
        x_lea(c, X_RAX, X_RCX, -2);
        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        x_call_c_reg(c, X_RAX);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_mov_rm(c, X_RCX, X_RSP, 8);
        x_add64_ri(c, X_RSP, 24);
        x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
        tb_bind(c, gfb_sf_ok);
    }
    x_mov_mr(c, X_RAX, offsetof(JSStackFrame, cur_pc), X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_for_of_next_gen_direct);
    x_tailcall_c_reg(c, X_RAX);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->gen_for_of_next_stub = tjit_arena_publish_stub(jrt, &buf, "gen_for_of_next_stub");
    tb_free(&buf);
    return jrt->gen_for_of_next_stub;
#else
    (void)jrt;
    return NULL;
#endif
}

#ifdef __aarch64__
#include "jit/tjit_aarch64_coro_stub.inc"
#endif

#pragma pop_macro("free")
#pragma pop_macro("realloc")
#pragma pop_macro("calloc")
#pragma pop_macro("malloc")
#endif
