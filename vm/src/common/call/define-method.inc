static QJS_FRAME_SLOW_HOST_CODE int
js_native_op_define_method(JSContext *ctx, JSValue *sp, JSAtom atom, int op_flags, bool is_computed)
{
    int flags, ret;
    JSValue value = JS_UNDEFINED, getter = JS_UNDEFINED, setter = JS_UNDEFINED;
    if (is_computed) {
        atom = JS_ValueToAtom(ctx, sp[-2]);
        if (unlikely(atom == JS_ATOM_NULL))
            return -1;
    }
    flags =
        JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE | JS_PROP_THROW;
    if (op_flags & 4)
        flags |= JS_PROP_ENUMERABLE;
    if ((op_flags & 3) == 0) {
        value = sp[-1];
        flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE;
    } else if ((op_flags & 3) == 1) {
        getter = sp[-1];
        flags |= JS_PROP_HAS_GET;
    } else {
        setter = sp[-1];
        flags |= JS_PROP_HAS_SET;
    }
    if (!is_computed && op_flags == 0) {
        ret = qjs_try_defer_method(ctx, sp[-2], atom, value);
        if (ret != 0)
            return ret;
    }
    ret = js_method_set_properties(ctx, sp[-1], atom, flags, sp[-2 - (int)is_computed]);
    if (ret >= 0)
        ret = JS_DefineProperty(ctx, sp[-2 - (int)is_computed], atom, value, getter, setter, flags);
    if (is_computed)
        JS_FreeAtom(ctx, atom);
    return ret;
}
