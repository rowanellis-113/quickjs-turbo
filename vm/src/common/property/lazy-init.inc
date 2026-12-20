/* Deferred data properties for module methods and embedder globals.
 * This file is included after lazy-qbc.inc. A property owns its initializer
 * until it is replaced, deleted or successfully resolved. */
static void qjs_free_deferred_init(JSRuntime *rt, QJSPropertyInit *init)
{
    if (init->kind == QJS_INIT_METHOD)
        QJS_ReleaseLazyImage(rt, init->u.image);
    else if (init->u.loader)
        JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, init->u.loader));
    js_free_rt(rt, init);
}

JS_EXTERN int QJS_DefineLazyGlobal(JSContext *ctx, JSAtom atom, JSValueConst loader, int flags)
{
    if (unlikely(!ctx))
        return -1;
    JSProperty *pr;
    JSObject *global = JS_VALUE_GET_OBJ(ctx->global_obj);
    if (atom == JS_ATOM_NULL || (flags & ~JS_PROP_C_W_E) || !JS_IsFunction(ctx, loader) ||
        !global->extensible || find_own_property(&pr, global, atom)) {
        JS_ThrowTypeError(ctx, "invalid lazy global definition");
        return -1;
    }
    QJSPropertyInit *init = js_malloc(ctx, sizeof(*init));
    if (!init)
        return -1;
    init->kind = QJS_INIT_GLOBAL;
    init->u.loader = JS_VALUE_GET_OBJ(loader);
    (void)JS_DupValue(ctx, loader);
    int ret =
        JS_DefineAutoInitProperty(ctx, ctx->global_obj, atom, JS_AUTOINIT_ID_BYTECODE, init, flags);
    if (ret <= 0)
        qjs_free_deferred_init(ctx->rt, init);
    return ret;
}

/* The interpreter calls this only for non-computed, non-enumerable methods.
 * A closure with captures cannot be reconstructed from an image index. */
static int qjs_try_defer_method(JSContext *ctx, JSValueConst obj, JSAtom atom, JSValueConst method)
{
    JSFunctionBytecode *b = JS_GetFunctionBytecode(method);
    if (!b || !b->lazy_state || b->byte_code_buf || !b->lazy_state->u.stub.module_child ||
        b->closure_var_count || b->has_prototype || !b->super_allowed ||
        b->func_kind != JS_FUNC_NORMAL || !JS_IsObject(obj))
        return 0;
    JSObject *p = JS_VALUE_GET_OBJ(obj);
    JSProperty *pr;
    if (!p->extensible ||
        (p->class_id != JS_CLASS_OBJECT && p->class_id != JS_CLASS_BYTECODE_FUNCTION) ||
        find_own_property(&pr, p, atom))
        return 0;
    QJSLazyImage *image = QJS_RetainLazyImage(ctx, method);
    if (!image)
        return 0;
    QJSPropertyInit *init = js_malloc(ctx, sizeof(*init));
    if (!init) {
        QJS_ReleaseLazyImage(ctx->rt, image);
        return -1;
    }
    init->kind = QJS_INIT_METHOD;
    init->func_id = b->lazy_state->u.stub.func_id;
    init->u.image = image;
    int ret = JS_DefineAutoInitProperty(ctx, obj, atom, JS_AUTOINIT_ID_BYTECODE, init,
                                        JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
    if (ret <= 0)
        qjs_free_deferred_init(ctx->rt, init);
    return ret;
}

/* Look up the resolved layout before cloning. Matching a peer avoids both
 * the allocation and the copy. Bound the scan for large prototypes. */
static int qjs_resolve_property_shape(JSContext *ctx, JSObject *p, JSShapeProperty *slot,
                                      bool method)
{
    JSRuntime *rt = ctx->rt;
    JSShape *sh = p->shape;
    bool share = method && sh->is_hashed && !sh->deleted_prop_count && sh->prop_count <= 32;
    uint32_t h = 0;
    if (share) {
        const JSShapeProperty *props = get_shape_prop(sh);
        JSShapeProperty resolved[32];
        h = shape_initial_hash(sh->proto);
        for (uint32_t i = 0; i < sh->prop_count; i++) {
            resolved[i] = props[i];
            if (props + i == slot)
                resolved[i].flags &= ~JS_PROP_TMASK;
            h = shape_hash(shape_hash(h, resolved[i].atom), resolved[i].flags);
        }
        for (JSShape *other = rt->shape_hash[get_shape_hash(h, rt->shape_hash_bits)]; other;
             other = other->shape_hash_next) {
            if (other->hash == h && other->proto == sh->proto &&
                other->prop_size == sh->prop_size && other->prop_count == sh->prop_count &&
                other->prop_hash_mask == sh->prop_hash_mask &&
                !memcmp(get_shape_prop(other), resolved, sizeof(*props) * sh->prop_count)) {
                p->shape = js_dup_shape(other);
                js_free_shape(rt, sh);
                return 0;
            }
        }
    }
    if (js_shape_prepare_update(ctx, p, &slot))
        return -1;
    slot->flags &= ~JS_PROP_TMASK;
    if (share) {
        sh = p->shape;
        if (2 * (rt->shape_hash_count + 1) > rt->shape_hash_size &&
            resize_shape_hash(rt, rt->shape_hash_bits + 1))
            return 0;
        sh->hash = h;
        sh->is_hashed = true;
        js_shape_hash_link(rt, sh);
    }
    return 0;
}

static int qjs_resolve_deferred_init(JSContext *ctx, JSObject *p, JSAtom atom, JSProperty *pr,
                                     JSShapeProperty *prs, QJSPropertyInit *init)
{
    JSContext *realm = js_autoinit_get_realm(pr);
    bool method = init->kind == QJS_INIT_METHOD;
    JSValue value;
    if (method) {
        value = QJS_NewLazyClosure(realm, init->u.image, init->func_id);
        if (JS_IsException(value))
            return -1;
        if (js_method_set_properties(realm, value, atom, 0, JS_MKPTR(JS_TAG_OBJECT, p)) < 0) {
            JS_FreeValue(ctx, value);
            return -1;
        }
    } else {
        if (!init->u.loader) {
            JS_ThrowTypeError(ctx, "recursive global initialization");
            return -1;
        }
        JSValue name = JS_AtomToValue(realm, atom);
        if (JS_IsException(name))
            return -1;
        /* Move the strong reference out of the slot while the loader runs.
         * JS_Call can resize the property table, collect, or replace the slot. */
        JSValue loader = JS_MKPTR(JS_TAG_OBJECT, init->u.loader);
        init->u.loader = NULL;
        value = JS_Call(realm, loader, JS_UNDEFINED, 1, vc(&name));
        JS_FreeValue(ctx, name);
        prs = find_own_property(&pr, p, atom);
        init =
            prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT ? qjs_deferred_init(pr) : NULL;
        if (!init || init->kind != QJS_INIT_GLOBAL || init->u.loader) {
            JS_FreeValue(ctx, loader);
            if (JS_IsException(value))
                return -1;
            JS_FreeValue(ctx, value);
            return 0;
        }
        init->u.loader = JS_VALUE_GET_OBJ(loader);
        if (JS_IsException(value))
            return -1;
    }
    return qjs_publish_deferred_value(ctx, p, pr, prs, value, method);
}

/* Consumes value on both paths. A failed shape update leaves the loader intact. */
static int qjs_publish_deferred_value(JSContext *ctx, JSObject *p, JSProperty *pr,
                                      JSShapeProperty *prs, JSValue value, bool method)
{
    if (qjs_resolve_property_shape(ctx, p, prs, method)) {
        JS_FreeValue(ctx, value);
        return -1;
    }
    /* Publish the data property before releasing references that may run finalizers. */
    JSProperty old = *pr;
    pr->u.value = value;
    js_autoinit_free(ctx->rt, &old);
    return 0;
}
