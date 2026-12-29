/* Shared non-thenable value proof and standard Promise.prototype.constructor
 * check used by async-output.inc and generator-capability.inc. MIT, as quickjs.c. */
#ifndef QJS_PROMISE_NON_THENABLE_COMMON_H
#define QJS_PROMISE_NON_THENABLE_COMMON_H

/* A proof, not a cache: no allocation/callback/getter and no borrowed metadata
 * survives an allocation. Object/prototype changes are re-read at commit. */
static inline bool js_promise_value_non_thenable(JSValueConst value)
{
    JSObject *obj;
    unsigned depth = 0;
    if (!JS_IsObject(value))
        return true;
    obj = JS_VALUE_GET_OBJ(value);
    if (obj->class_id == JS_CLASS_OBJECT && !obj->is_exotic) {
        JSShape *sh = obj->shape;
        if (sh->prop_count == 2) {
            JSShapeProperty *prs = get_shape_prop(sh);
            if (prs[0].atom == JS_ATOM_value && prs[1].atom == JS_ATOM_done) {
                obj = sh->proto;
                depth = 1;
            }
        }
    } else if ((obj->class_id == JS_CLASS_DATAVIEW || obj->class_id == JS_CLASS_ARRAY_BUFFER ||
                obj->class_id == JS_CLASS_MAP || obj->class_id == JS_CLASS_SET) &&
               !obj->is_exotic) {
        /* non-exotic built-in container; check own + prototype chain */
    } else if ((obj->class_id == JS_CLASS_ARRAY || (obj->class_id >= JS_CLASS_UINT8C_ARRAY &&
                                                    obj->class_id <= JS_CLASS_FLOAT64_ARRAY)) &&
               obj->fast_array) {
        /* JS_ATOM_then is never a numeric index; fast_array exotic does not intercept it */
    } else {
        return false;
    }
    while (obj) {
        JSProperty *prop;
        JSShapeProperty *sp;
        if (++depth > 8)
            return false;
        if (depth > 1 && !((obj->class_id == JS_CLASS_OBJECT && !obj->is_exotic) ||
                           (obj->class_id == JS_CLASS_ARRAY && obj->fast_array)))
            return false;
        sp = find_own_property(&prop, obj, JS_ATOM_then);
        if (sp)
            return (sp->flags & JS_PROP_TMASK) == JS_PROP_NORMAL && JS_IsUndefined(prop->u.value);
        obj = obj->shape->proto;
    }
    return true;
}

static inline bool js_promise_proto_ctor_std(JSContext *ctx)
{
    JSObject *proto;
    JSProperty *prop;
    JSShapeProperty *sp;
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_PROMISE]) ||
                 !JS_IsObject(ctx->promise_ctor)))
        return false;
    proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]);
    if (unlikely(proto->is_exotic))
        return false;
    sp = find_own_property(&prop, proto, JS_ATOM_constructor);
    return sp && (sp->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
           js_same_value(ctx, prop->u.value, ctx->promise_ctor);
}

#endif /* QJS_PROMISE_NON_THENABLE_COMMON_H */
