/* Darwin ARM64 synchronous array iterator entry. MIT. */
static FRAME_CODE int js_macos_arm64_for_of_start(JSContext *ctx, JSValue *sp)
{
    JSValue array = sp[-1];
    if (!js_is_fast_array(ctx, array))
        return js_for_of_start(ctx, sp, false);

    JSValue method = JS_GetProperty(ctx, array, JS_ATOM_Symbol_iterator);
    if (JS_IsException(method))
        return -1;

    JSValue iterator;
    JSObject *function = JS_IsObject(method) ? JS_VALUE_GET_OBJ(method) : NULL;
    if (function && function->class_id == JS_CLASS_C_FUNCTION &&
        function->u.cfunc.cproto == JS_CFUNC_generic_magic &&
        function->u.cfunc.magic == JS_ITERATOR_KIND_VALUE &&
        function->u.cfunc.c_function.generic_magic == js_create_array_iterator) {
        /* Keep the caller's poll and the original C frame, callee realm,
         * stack check and allocation sequence. The looked-up method is owned
         * across the poll, including when the interrupt hook reenters. */
        iterator = js_poll_interrupts(ctx)
                       ? JS_EXCEPTION
                       : js_call_c_function(ctx, method, array, 0, NULL, JS_CALL_FLAG_COPY_ARGV);
    } else if (JS_IsFunction(ctx, method)) {
        iterator = JS_GetIterator2(ctx, array, method);
    } else {
        JS_FreeValue(ctx, method);
        JS_ThrowTypeError(ctx, "value is not iterable");
        return -1;
    }
    JS_FreeValue(ctx, method);
    if (JS_IsException(iterator))
        return -1;

    JS_FreeValue(ctx, array);
    sp[-1] = iterator;
    method = JS_GetProperty(ctx, iterator, JS_ATOM_next);
    if (JS_IsException(method))
        return -1;
    sp[0] = method;
    return 0;
}
