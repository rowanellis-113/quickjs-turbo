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
