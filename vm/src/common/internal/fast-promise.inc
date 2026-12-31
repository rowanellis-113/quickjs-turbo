/* Common-C Promise & async/await fast paths (included via framework-fastpaths.inc). */

/* F4.4: Direct pending-Promise reaction for async/await (zero JS_CLASS_ASYNC_FUNCTION_RESOLVE/REJECT
 * allocations, pooled JSPromiseReactionData, and direct 2-arg job2_pool resume for both fulfill &
 * reject). Encoded in JSPromiseReactionData via rd->handler = JS_MKPTR(JS_TAG_UNINITIALIZED, s)
 * and rd->resolving_funcs[0] = JS_MKPTR(JS_TAG_INT, await_ctx) (owning JS_DupContext ref). */
static inline JSPromiseReactionData *qjs_reaction_alloc_fast(JSContext *ctx)
{
#ifndef FORCE_GC_AT_MALLOC
    QJSFastValuePools *fp = ctx->rt->fast_pools;
    if (likely(fp && fp->reaction_count && !ctx->rt->malloc_state.malloc_limit))
        return (JSPromiseReactionData *)fp->reaction_pool[--fp->reaction_count];
#endif
    return (JSPromiseReactionData *)js_malloc(ctx, sizeof(JSPromiseReactionData));
}

static inline void qjs_reaction_free_slot(JSRuntime *rt, JSPromiseReactionData *rd)
{
#ifndef FORCE_GC_AT_MALLOC
    if (likely(rt->fast_pool_ok && !rt->in_free && !rt->malloc_state.malloc_limit &&
               (rt->fast_pools ||
                (rt->fast_pool_ok >= 8
                     ? (rt->fast_pools = js_mallocz_rt(rt, sizeof(QJSFastValuePools))) != NULL
                     : (++rt->fast_pool_ok, false))) &&
               rt->fast_pools->reaction_count < 16u)) {
        rt->fast_pools->reaction_pool[rt->fast_pools->reaction_count++] = rd;
        return;
    }
#endif
    js_free_rt(rt, rd);
}

static void qjs_async_direct_reaction_free(JSRuntime *rt, JSPromiseReactionData *rd)
{
    JSAsyncFunctionData *as = (JSAsyncFunctionData *)JS_VALUE_GET_PTR(rd->handler);
    JSContext *ac = (JSContext *)JS_VALUE_GET_PTR(rd->resolving_funcs[0]);
    if (as)
        js_async_function_free(rt, as);
    if (ac)
        JS_FreeContext(ac);
    qjs_reaction_free_slot(rt, rd);
}

static void qjs_async_direct_reaction_fire(JSContext *ctx, JSPromiseReactionData *rd,
                                           JSValueConst value, bool is_reject)
{
    JSRuntime *rt = ctx->rt;
    JSAsyncFunctionData *as = (JSAsyncFunctionData *)JS_VALUE_GET_PTR(rd->handler);
    JSContext *ac = (JSContext *)JS_VALUE_GET_PTR(rd->resolving_funcs[0]);
    JSJobEntry *job;
    if (likely(ac == ctx)) {
        job = (!rt->malloc_state.malloc_limit)
                  ? qjs_job2_alloc_fast(ctx)
                  : (JSJobEntry *)js_malloc(ctx, sizeof(JSJobEntry) + 2 * sizeof(JSValue));
        if (unlikely(!job)) {
            qjs_async_direct_reaction_free(rt, rd);
            return;
        }
        job->ctx = ctx;
        job->job_func = js_async_func_fast_resume_job;
        job->argc = 2;
        job->argv[0] = JS_MKPTR(is_reject ? JS_TAG_BOOL : JS_TAG_INT, as);
        job->argv[1] = js_dup(value);
    } else {
        job = (JSJobEntry *)js_malloc(ac, sizeof(JSJobEntry) + 3 * sizeof(JSValue));
        if (unlikely(!job)) {
            qjs_async_direct_reaction_free(rt, rd);
            return;
        }
        job->ctx = ac;
        job->job_func = js_async_func_fast_resume_job;
        job->argc = 3;
        job->argv[0] = JS_MKPTR(is_reject ? JS_TAG_BOOL : JS_TAG_INT, as);
        job->argv[1] = js_dup(value);
        job->argv[2] = js_dup(ac->function_proto);
    }
    list_add_tail(&job->link, &rt->job_list);
    if (ac)
        JS_FreeContext(ac);
    qjs_reaction_free_slot(rt, rd);
}

/* 1 = attached direct reaction, 0 = decline (fallback to standard await), -1 = OOM. */
static int js_async_promise_try_attach_pending(JSContext *ctx, JSAsyncFunctionData *s,
                                               JSValueConst value)
{
    if (unlikely(ctx->link.next != ctx->link.prev || !js_async_promise_proto_ctor_std(ctx)))
        return 0;
    JSObject *po = JS_VALUE_GET_OBJ(value);
    JSPromiseData *d = po->u.promise_data;
    if (!d || d->promise_state != JS_PROMISE_PENDING || po->is_exotic ||
        po->shape->prop_count != 0 ||
        po->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]))
        return 0;
    JSPromiseReactionData *rd0 = qjs_reaction_alloc_fast(ctx);
    if (unlikely(!rd0))
        return -1;
    JSPromiseReactionData *rd1 = qjs_reaction_alloc_fast(ctx);
    if (unlikely(!rd1)) {
        qjs_reaction_free_slot(ctx->rt, rd0);
        return -1;
    }
    d = po->u.promise_data;
    if (unlikely(ctx->rt->promise_hook || ctx->link.next != ctx->link.prev ||
                 !js_async_promise_proto_ctor_std(ctx) || !d ||
                 d->promise_state != JS_PROMISE_PENDING || po->is_exotic ||
                 po->shape->prop_count != 0 ||
                 po->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]))) {
        qjs_reaction_free_slot(ctx->rt, rd0);
        qjs_reaction_free_slot(ctx->rt, rd1);
        return 0;
    }
    JS_REF_COUNT(s) += 2;
    JS_DupContext(ctx);
    JS_DupContext(ctx);
    rd0->resolving_funcs[0] = JS_MKPTR(JS_TAG_INT, ctx);
    rd0->resolving_funcs[1] = JS_UNDEFINED;
    rd0->handler = JS_MKPTR(JS_TAG_UNINITIALIZED, s);
    rd1->resolving_funcs[0] = JS_MKPTR(JS_TAG_INT, ctx);
    rd1->resolving_funcs[1] = JS_UNDEFINED;
    rd1->handler = JS_MKPTR(JS_TAG_UNINITIALIZED, s);
    list_add_tail(&rd0->link, &d->promise_reactions[0]);
    list_add_tail(&rd1->link, &d->promise_reactions[1]);
    d->is_handled = true;
    return 1;
}

#ifdef QJS_HYBRID_GC_OVERLAY
/* W6A: Extract JSPromiseFunctionData fields for batched destruction inside hybrid-gc.inc. */
static void *qjs_hybrid_take_promise_func_data(JSObject *o, JSValue *out_promise,
                                               void **out_sr_free)
{
    JSPromiseFunctionData *pfd = o->u.promise_function_data;
    if (!pfd)
        return NULL;
    o->u.promise_function_data = NULL;
    if (--pfd->presolved->ref_count == 0)
        *out_sr_free = pfd->presolved;
    *out_promise = pfd->promise;
    return pfd;
}
#endif
