/* Realm isolation overlay for pinned QuickJS-NG 0.17.0.
 * A promise reaction job runs in its handler's realm (NewPromiseReactionJob);
 * an await continuation runs in its async function's realm. Kept in a private
 * TU so the pinned core's logical line table stays byte-identical. MIT.
 */

/* A reaction job runs in the realm of its handler, not in the realm of the
   code that settled the promise. */
static JSContext *js_promise_job_realm(JSContext *ctx, JSValueConst handler)
{
    JSContext *realm;
    JSObject *p;

    if (JS_VALUE_GET_TAG(handler) != JS_TAG_OBJECT)
        return ctx;
    p = JS_VALUE_GET_OBJ(handler);
    if (p->class_id == JS_CLASS_ASYNC_FUNCTION_RESOLVE ||
        p->class_id == JS_CLASS_ASYNC_FUNCTION_REJECT) {
        JSAsyncFunctionData *s = p->u.async_function_data;
        if (!s || !s->is_active)
            return ctx;
        handler = s->func_state.frame.cur_func;
    }
    realm = JS_GetFunctionRealm(ctx, handler);
    if (!realm) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return ctx;
    }
    return realm;
}

static inline int js_enqueue_reaction(JSContext *ctx, JSJobFunc *job, JSValueConst *args)
{
    /* With one live context there is no other owner to resolve. */
    if (likely(ctx->link.next == ctx->link.prev))
        return JS_EnqueueJob(ctx, job, 5, args);
    JSContext *realm = js_promise_job_realm(ctx, args[2]);
    if (realm == ctx)
        return JS_EnqueueJob(ctx, job, 5, args);

    /* Queued jobs borrow their context pointer. A proxy handler may be
       revoked before delivery. The intrinsic function prototype retains its
       creation realm and is released along with the other job arguments. */
    JSValue rooted[6];
    memcpy(rooted, args, 5 * sizeof(*args));
    rooted[5] = realm->function_proto;
    return JS_EnqueueJob(realm, job, 6, rooted);
}

/* A fulfilled promise has no reaction list to populate. The queued job takes
   its own references to the selected handler, capability and result. */
static int js_enqueue_fulfilled_reaction(JSContext *ctx, JSJobFunc *job, JSValueConst handler,
                                         JSValueConst *capability, JSValueConst result)
{
    JSValueConst args[5] = {capability[0], capability[1],
                            JS_IsFunction(ctx, handler) ? handler : JS_UNDEFINED, JS_FALSE, result};
    return js_enqueue_reaction(ctx, job, args);
}
