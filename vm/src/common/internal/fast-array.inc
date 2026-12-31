/* Common-C Array & iterator fast paths (included via framework-fastpaths.inc). */

#ifdef QJS_PROPERTY_IC
typedef struct QJS_UNIFIED_CACHE_MAY_ALIAS QjsArraySliceCache {
    uint64_t epoch;
    uint64_t mega_epoch;
    JSContext *ctx;
    JSObject *ap;
    JSShape *ap_sh;
    JSObject *ac;
    JSShape *ac_sh;
    JSObject *sp_getter;
    uint32_t ctor_slot;
    uint32_t sp_slot;
} QjsArraySliceCache;

QJS_UNIFIED_OR_FAST_TLS_VAR(QjsArraySliceCache, qjs_array_slice_cache, 80, ARRAY_SLICE_CACHE,
                            "unified TLS array_slice_cache layout")

typedef struct QJS_UNIFIED_CACHE_MAY_ALIAS QjsArrayIterCache {
    uint64_t epoch;
    uint64_t mega_epoch;
    JSContext *ctx;
    JSObject *ap;
    JSShape *ap_sh;
    JSObject *aip;
    JSShape *aip_sh;
    JSObject *iter_obj;
    JSObject *next_obj;
    uint32_t iter_slot;
    uint32_t next_slot;
} QjsArrayIterCache;

QJS_UNIFIED_OR_FAST_TLS_VAR(QjsArrayIterCache, qjs_array_iter_cache, 80, ARRAY_ITER_CACHE,
                            "unified TLS array_iter_cache layout")
#endif

/* F6.3a: Direct standard-Array fast path for js_for_of_start (skips JS_GetIterator,
 * JS_Call(js_create_array_iterator), and JS_GetProperty("next") while verifying live
 * Array.prototype[Symbol.iterator] and ArrayIterator.prototype.next).
 * Returns: 1 = handled, 0 = decline, -1 = exception. */
static no_inline int qjs_for_of_start_array_fast(JSContext *ctx, JSValue *sp, bool is_async)
{
    JSValue op1, enum_obj;
    JSObject *arr, *ap, *aip, *fn;
    JSProperty *pr = NULL, *pr_next = NULL;
    JSShapeProperty *prs, *prs_next;
    JSArrayIteratorData *it;

    if (unlikely(is_async))
        return 0;
    op1 = sp[-1];
    if (unlikely(JS_VALUE_GET_TAG(op1) != JS_TAG_OBJECT))
        return 0;
    arr = JS_VALUE_GET_OBJ(op1);
    if (unlikely(arr->class_id != JS_CLASS_ARRAY || !arr->fast_array ||
                 arr->shape->prop_count != 1))
        return 0;
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])))
        return 0;
    ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    if (unlikely(arr->shape->proto != ap))
        return 0;

    prs = find_own_property(&pr, ap, JS_ATOM_Symbol_iterator);
    if (unlikely(!prs || (prs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                 !JS_IsObject(pr->u.value)))
        return 0;
    fn = JS_VALUE_GET_OBJ(pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION ||
                 fn->u.cfunc.cproto != JS_CFUNC_generic_magic ||
                 fn->u.cfunc.c_function.generic_magic != js_create_array_iterator ||
                 fn->u.cfunc.magic != JS_ITERATOR_KIND_VALUE || fn->u.cfunc.realm != ctx))
        return 0;

    aip = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
    if (unlikely(aip->is_exotic))
        return 0;
    prs_next = find_own_property(&pr_next, aip, JS_ATOM_next);
    if (unlikely(!prs_next || (prs_next->flags & JS_PROP_TMASK) != JS_PROP_NORMAL))
        return 0;

    enum_obj = qjs_new_array_iterator_object(ctx, JS_CLASS_ARRAY_ITERATOR, &it);
    if (unlikely(JS_IsException(enum_obj)))
        return -1;
    it->obj = op1; /* transfer sp[-1] ownership without dup+free */
    it->kind = JS_ITERATOR_KIND_VALUE;
    it->idx = 0;
    JS_SetOpaqueInternal(enum_obj, it);
    sp[-1] = enum_obj;
    sp[0] = js_dup(pr_next->u.value);
    return 1;
}

/* F6.3b: Side-effect-free no-op check for JS_IteratorClose when neither enum_obj nor
 * any non-exotic prototype along its chain defines a "return" property. */
static no_inline bool qjs_iterator_close_noop_fast(JSValueConst enum_obj)
{
    JSObject *p, *proto;
    JSProperty *pr = NULL;
    unsigned depth = 0;

    if (unlikely(JS_VALUE_GET_TAG(enum_obj) != JS_TAG_OBJECT))
        return false;
    p = JS_VALUE_GET_OBJ(enum_obj);
    if (unlikely(p->is_exotic))
        return false;
    if (p->shape->prop_count != 0) {
        if (unlikely(p->shape->prop_count > 2 || find_own_property(&pr, p, JS_ATOM_return) != NULL))
            return false;
    }
    proto = p->shape->proto;
    while (proto) {
        if (unlikely(proto->is_exotic || ++depth > 8))
            return false;
        if (unlikely(find_own_property(&pr, proto, JS_ATOM_return) != NULL))
            return false;
        proto = proto->shape->proto;
    }
    return true;
}

/* F6.4a: Fast Array(len) / new Array(len) for non-negative small integer length
 * (0 <= len <= 1024). Preserves exact prototype resolution under JS_SetClassProto
 * (using JS_NewArray only when the resolved prototype matches ctx->array_shape->proto)
 * and keeps sparse element backing unallocated until first write so memory quotas match
 * upstream identically. */
static no_inline JSValue qjs_array_new_len_fast(JSContext *ctx, JSValueConst new_target, int len)
{
    JSObject *proto = NULL;
    JSValue obj;
    JSObject *p;

    if (JS_IsUndefined(new_target)) {
        if (likely(JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_ARRAY]) == JS_TAG_OBJECT))
            proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    } else if (likely(JS_VALUE_GET_TAG(new_target) == JS_TAG_OBJECT)) {
        JSObject *cp = JS_VALUE_GET_OBJ(new_target);
        if (likely(!cp->is_exotic)) {
            JSProperty *cpr = NULL;
            JSShapeProperty *cprs = find_own_property(&cpr, cp, JS_ATOM_prototype);
            if (likely(cprs && (cprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                       JS_VALUE_GET_TAG(cpr->u.value) == JS_TAG_OBJECT))
                proto = JS_VALUE_GET_OBJ(cpr->u.value);
        }
    }

    if (likely(proto && ctx->array_shape && proto == ctx->array_shape->proto))
        obj = JS_NewArray(ctx);
    else
        obj = js_create_from_ctor(ctx, new_target, JS_CLASS_ARRAY);
    if (unlikely(JS_IsException(obj)))
        return JS_EXCEPTION;
    p = JS_VALUE_GET_OBJ(obj);
    p->prop[0].u.value = js_int32(len);
    return obj;
}

/* F8.3a: Single-allocation 8-bit fast path for Array.prototype.join on dense fast arrays
 * containing 8-bit strings, int32s, null, or undefined. Returns JS_UNDEFINED on decline. */
static no_inline JSValue qjs_array_join_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                             JSValueConst *argv, int toLocaleString)
{
    if (unlikely(toLocaleString || JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT))
        return JS_UNDEFINED;
    JSObject *ao = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(!qjs_json_is_dense_fast_array(ao)))
        return JS_UNDEFINED;

    const uint8_t *sep_ptr = (const uint8_t *)",";
    uint32_t sep_len = 1;
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (unlikely(JS_VALUE_GET_TAG(argv[0]) != JS_TAG_STRING))
            return JS_UNDEFINED;
        JSString *sep_s = JS_VALUE_GET_STRING(argv[0]);
        if (unlikely(sep_s->is_wide_char))
            return JS_UNDEFINED;
        sep_ptr = str8(sep_s);
        sep_len = sep_s->len;
    }

    uint32_t count = ao->u.array.count;
    if (count == 0)
        return js_empty_string(ctx->rt);
    JSValue *vals = ao->u.array.u.values;
    if (count == 1) {
        uint32_t t0 = JS_VALUE_GET_TAG(vals[0]);
        if (t0 == JS_TAG_STRING)
            return js_dup(vals[0]);
        if (t0 == JS_TAG_NULL || t0 == JS_TAG_UNDEFINED)
            return js_empty_string(ctx->rt);
        if (t0 == JS_TAG_INT) {
            char ibuf[16];
            int ilen = (int)i32toa(ibuf, JS_VALUE_GET_INT(vals[0]));
            return js_new_string8_len(ctx, ibuf, ilen);
        }
        return JS_UNDEFINED;
    }

    uint64_t total = (uint64_t)(count - 1) * (uint64_t)sep_len;
    bool has_int = false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t etag = JS_VALUE_GET_TAG(vals[i]);
        if (likely(etag == JS_TAG_STRING)) {
            JSString *sp = JS_VALUE_GET_STRING(vals[i]);
            if (unlikely(sp->is_wide_char))
                return JS_UNDEFINED;
            total += sp->len;
        } else if (etag == JS_TAG_INT) {
            has_int = true;
            char ibuf[16];
            total += i32toa(ibuf, JS_VALUE_GET_INT(vals[i]));
        } else if (etag != JS_TAG_NULL && etag != JS_TAG_UNDEFINED) {
            return JS_UNDEFINED;
        }
    }
    if (unlikely(total > (uint64_t)JS_STRING_LEN_MAX))
        return JS_UNDEFINED;
    if (total == 0)
        return js_empty_string(ctx->rt);

    JSString *out = js_alloc_string(ctx, (int)total, 0);
    if (unlikely(!out))
        return JS_EXCEPTION;
    uint8_t *dst = str8(out);
    if (likely(!has_int)) {
        for (uint32_t i = 0; i < count; i++) {
            if (i > 0 && sep_len > 0) {
                if (sep_len == 1)
                    *dst++ = sep_ptr[0];
                else {
                    memcpy(dst, sep_ptr, sep_len);
                    dst += sep_len;
                }
            }
            if (likely(JS_VALUE_GET_TAG(vals[i]) == JS_TAG_STRING)) {
                JSString *sp = JS_VALUE_GET_STRING(vals[i]);
                if (sp->len > 0) {
                    memcpy(dst, str8(sp), sp->len);
                    dst += sp->len;
                }
            }
        }
    } else {
        for (uint32_t i = 0; i < count; i++) {
            if (i > 0 && sep_len > 0) {
                if (sep_len == 1)
                    *dst++ = sep_ptr[0];
                else {
                    memcpy(dst, sep_ptr, sep_len);
                    dst += sep_len;
                }
            }
            uint32_t etag = JS_VALUE_GET_TAG(vals[i]);
            if (etag == JS_TAG_STRING) {
                JSString *sp = JS_VALUE_GET_STRING(vals[i]);
                if (sp->len > 0) {
                    memcpy(dst, str8(sp), sp->len);
                    dst += sp->len;
                }
            } else if (etag == JS_TAG_INT) {
                dst += i32toa((char *)dst, JS_VALUE_GET_INT(vals[i]));
            }
        }
    }
    *dst = '\0';
    return JS_MKPTR(JS_TAG_STRING, out);
}

/* F8.3b: Direct dense fast-array scan for Array.prototype.indexOf & includes.
 * Returns JS_UNINITIALIZED on decline. */
static no_inline JSValue qjs_array_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                                JSValueConst *argv, bool is_includes)
{
    (void)ctx;
    if (unlikely(JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *ao = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(!qjs_json_is_dense_fast_array(ao)))
        return JS_UNINITIALIZED;
    uint32_t count = ao->u.array.count;
    int64_t start = 0;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        if (unlikely(JS_VALUE_GET_TAG(argv[1]) != JS_TAG_INT))
            return JS_UNINITIALIZED;
        start = JS_VALUE_GET_INT(argv[1]);
        if (start < 0) {
            start += (int64_t)count;
            if (start < 0)
                start = 0;
        }
    }
    if ((uint64_t)start >= (uint64_t)count)
        return is_includes ? JS_FALSE : js_int32(-1);

    JSValueConst needle = argc > 0 ? argv[0] : JS_UNDEFINED;
    uint32_t ntag = JS_VALUE_GET_TAG(needle);
    JSValue *vals = ao->u.array.u.values;
    uint32_t i = (uint32_t)start;

    if (ntag == JS_TAG_STRING) {
        JSString *sp = JS_VALUE_GET_STRING(needle);
        uint32_t slen = sp->len;
        bool swide = sp->is_wide_char;
        for (; i < count; i++) {
            uint32_t etag = JS_VALUE_GET_TAG(vals[i]);
            if (etag == JS_TAG_STRING) {
                JSString *ep = JS_VALUE_GET_STRING(vals[i]);
                if (ep == sp)
                    return is_includes ? JS_TRUE : js_int32((int32_t)i);
                if (ep->len == slen) {
                    if (likely(!swide && !ep->is_wide_char)) {
                        if (slen == 0 || memcmp(str8(ep), str8(sp), slen) == 0)
                            return is_includes ? JS_TRUE : js_int32((int32_t)i);
                    } else if (slen == 0 || js_string_memcmp(ep, sp, slen) == 0) {
                        return is_includes ? JS_TRUE : js_int32((int32_t)i);
                    }
                }
            } else if (unlikely(etag == JS_TAG_STRING_ROPE)) {
                return JS_UNINITIALIZED;
            }
        }
        return is_includes ? JS_FALSE : js_int32(-1);
    }
    if (ntag == JS_TAG_INT) {
        int32_t iv = JS_VALUE_GET_INT(needle);
        double dv = (double)iv;
        for (; i < count; i++) {
            uint32_t etag = JS_VALUE_GET_NORM_TAG(vals[i]);
            if (etag == JS_TAG_INT) {
                if (JS_VALUE_GET_INT(vals[i]) == iv)
                    return is_includes ? JS_TRUE : js_int32((int32_t)i);
            } else if (unlikely(etag == JS_TAG_FLOAT64)) {
                if (JS_VALUE_GET_FLOAT64(vals[i]) == dv)
                    return is_includes ? JS_TRUE : js_int32((int32_t)i);
            }
        }
        return is_includes ? JS_FALSE : js_int32(-1);
    }
    if (ntag == JS_TAG_OBJECT || ntag == JS_TAG_SYMBOL) {
        void *np = JS_VALUE_GET_PTR(needle);
        for (; i < count; i++) {
            if (JS_VALUE_GET_TAG(vals[i]) == ntag && JS_VALUE_GET_PTR(vals[i]) == np)
                return is_includes ? JS_TRUE : js_int32((int32_t)i);
        }
        return is_includes ? JS_FALSE : js_int32(-1);
    }
    if (ntag == JS_TAG_BOOL) {
        int bv = JS_VALUE_GET_BOOL(needle);
        for (; i < count; i++) {
            if (JS_VALUE_GET_TAG(vals[i]) == JS_TAG_BOOL && JS_VALUE_GET_BOOL(vals[i]) == bv)
                return is_includes ? JS_TRUE : js_int32((int32_t)i);
        }
        return is_includes ? JS_FALSE : js_int32(-1);
    }
    if (ntag == JS_TAG_NULL || ntag == JS_TAG_UNDEFINED) {
        for (; i < count; i++) {
            if (JS_VALUE_GET_TAG(vals[i]) == ntag)
                return is_includes ? JS_TRUE : js_int32((int32_t)i);
        }
        return is_includes ? JS_FALSE : js_int32(-1);
    }
    return JS_UNINITIALIZED;
}

/* Verify ao has standard Array.prototype and unmodified Array.prototype.constructor / Symbol.species. */
static inline bool qjs_array_species_is_default(JSContext *ctx, JSObject *ao)
{
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) || !JS_IsObject(ctx->array_ctor) ||
                 !ctx->array_shape))
        return false;
    JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    if (unlikely(ao->shape->proto != ap || ctx->array_shape->proto != ap))
        return false;

    /* Verify Array.prototype.constructor === Array && Array[Symbol.species] === js_get_this. */
    JSObject *ac = JS_VALUE_GET_OBJ(ctx->array_ctor);
    if (unlikely(ac->is_exotic))
        return false;
#ifdef QJS_PROPERTY_IC
    {
        uint64_t epoch = ctx->rt->property_ic_epoch;
        uint64_t mega_epoch = ctx->rt->property_ic_mega_epoch;
        QjsArraySliceCache *sl = qjs_array_slice_cache_tls_ptr();
        bool cache_hit = false;
        if (likely(epoch && mega_epoch && epoch == sl->epoch && mega_epoch == sl->mega_epoch &&
                   ctx == sl->ctx && ap == sl->ap && ap->is_prototype && ap->shape == sl->ap_sh &&
                   ac == sl->ac && ac->shape == sl->ac_sh &&
                   sl->sp_slot < (uint32_t)ac->shape->prop_count)) {
            JSShapeProperty *sp_ps = &get_shape_prop(ac->shape)[sl->sp_slot];
            JSObject *sp_g = ac->prop[sl->sp_slot].u.getset.getter;
            if (likely(JS_VALUE_GET_TAG(ap->prop[sl->ctor_slot].u.value) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_OBJ(ap->prop[sl->ctor_slot].u.value) == ac &&
                       sp_ps->atom == JS_ATOM_Symbol_species &&
                       (sp_ps->flags & JS_PROP_TMASK) == JS_PROP_GETSET && sp_g == sl->sp_getter &&
                       sp_g->class_id == JS_CLASS_C_FUNCTION &&
                       sp_g->u.cfunc.cproto == JS_CFUNC_getter &&
                       sp_g->u.cfunc.c_function.getter == js_get_this)) {
                cache_hit = true;
            }
        }
        if (unlikely(!cache_hit)) {
            JSProperty *pr = NULL;
            JSShapeProperty *ps = find_own_property(&pr, ap, JS_ATOM_constructor);
            if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                         !JS_IsObject(pr->u.value) || JS_VALUE_GET_OBJ(pr->u.value) != ac))
                return false;
            uint32_t ctor_slot = (uint32_t)(pr - ap->prop);
            ps = find_own_property(&pr, ac, JS_ATOM_Symbol_species);
            if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_GETSET ||
                         !pr->u.getset.getter ||
                         pr->u.getset.getter->class_id != JS_CLASS_C_FUNCTION ||
                         pr->u.getset.getter->u.cfunc.cproto != JS_CFUNC_getter ||
                         pr->u.getset.getter->u.cfunc.c_function.getter != js_get_this))
                return false;
            if (epoch && mega_epoch) {
                ap->is_prototype = true;
                sl->epoch = epoch;
                sl->mega_epoch = mega_epoch;
                sl->ctx = ctx;
                sl->ap = ap;
                sl->ap_sh = ap->shape;
                sl->ctor_slot = ctor_slot;
                sl->ac = ac;
                sl->ac_sh = ac->shape;
                sl->sp_slot = (uint32_t)(pr - ac->prop);
                sl->sp_getter = pr->u.getset.getter;
            }
        }
    }
#else
    {
        JSProperty *pr = NULL;
        JSShapeProperty *ps = find_own_property(&pr, ap, JS_ATOM_constructor);
        if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                     !JS_IsObject(pr->u.value) || JS_VALUE_GET_OBJ(pr->u.value) != ac))
            return false;
        ps = find_own_property(&pr, ac, JS_ATOM_Symbol_species);
        if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_GETSET || !pr->u.getset.getter ||
                     pr->u.getset.getter->class_id != JS_CLASS_C_FUNCTION ||
                     pr->u.getset.getter->u.cfunc.cproto != JS_CFUNC_getter ||
                     pr->u.getset.getter->u.cfunc.c_function.getter != js_get_this))
            return false;
    }
#endif
    return true;
}

/* F8.3c: Bulk fast-array slice for standard Arrays with unmodified constructor & Symbol.species.
 * Returns JS_UNINITIALIZED on decline. */
static no_inline JSValue qjs_array_slice_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                              JSValueConst *argv, int splice)
{
    if (unlikely(splice || JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *ao = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(!qjs_json_is_dense_fast_array(ao)))
        return JS_UNINITIALIZED;
    if (unlikely(!qjs_array_species_is_default(ctx, ao)))
        return JS_UNINITIALIZED;

    JSValueConst a0 = argc > 0 ? argv[0] : JS_UNDEFINED;
    JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
    uint32_t t0 = JS_VALUE_GET_TAG(a0);
    uint32_t t1 = JS_VALUE_GET_TAG(a1);
    if (unlikely((t0 != JS_TAG_INT && t0 != JS_TAG_UNDEFINED) ||
                 (t1 != JS_TAG_INT && t1 != JS_TAG_UNDEFINED)))
        return JS_UNINITIALIZED;

    int64_t len = (int64_t)ao->u.array.count;
    int64_t start = 0;
    if (t0 == JS_TAG_INT) {
        int64_t s = JS_VALUE_GET_INT(a0);
        start = s < 0 ? (s + len > 0 ? s + len : 0) : (s < len ? s : len);
    }
    int64_t final = len;
    if (t1 == JS_TAG_INT) {
        int64_t e = JS_VALUE_GET_INT(a1);
        final = e < 0 ? (e + len > 0 ? e + len : 0) : (e < len ? e : len);
    }
    uint32_t out_n = final > start ? (uint32_t)(final - start) : 0u;

    JSValue r = JS_NewArray(ctx);
    if (unlikely(JS_IsException(r)))
        return JS_EXCEPTION;
    if (out_n == 0)
        return r;
    JSObject *ro = JS_VALUE_GET_OBJ(r);
    if (unlikely(expand_fast_array(ctx, ro, out_n) < 0)) {
        JS_FreeValue(ctx, r);
        return JS_EXCEPTION;
    }
    JSValue *src = ao->u.array.u.values + (uint32_t)start;
    JSValue *dst = ro->u.array.u.values;
    for (uint32_t i = 0; i < out_n; i++)
        dst[i] = js_dup(src[i]);
    ro->u.array.count = out_n;
    ro->prop[0].u.value = js_int32((int32_t)out_n);
    return r;
}

typedef JSValue (*qjs_array_hof_invoke_fn)(JSContext *ctx, JSValueConst func, JSValueConst this_arg,
                                           int argc, JSValueConst *argv, void *opaque);

static JSValue qjs_array_hof_invoke_js_call(JSContext *ctx, JSValueConst func,
                                            JSValueConst this_arg, int argc, JSValueConst *argv,
                                            void *opaque)
{
    (void)opaque;
    return JS_Call(ctx, func, this_arg, argc, argv);
}

/* Dense fast-array HOF engine for every/some/forEach/map/filter.
 * Avoids JS_ArraySpeciesCreate, JS_TryGetPropertyInt64, and JS_DefinePropertyValueInt64 on dense
 * arrays while preserving full mutation/OOM/interrupt semantics and allowing callers to plug in a
 * reusable sub-frame callback invoker. Returns JS_UNINITIALIZED on decline. */
static no_inline JSValue qjs_array_hof_dense_loop(JSContext *ctx, JSValueConst this_val, int argc,
                                                  JSValueConst *argv, int special,
                                                  qjs_array_hof_invoke_fn invoke, void *opaque)
{
    if (unlikely((unsigned)special > special_filter || JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *ao = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(!qjs_json_is_dense_fast_array(ao) || argc < 1))
        return JS_UNINITIALIZED;
    JSValueConst func = argv[0];
    if (unlikely(JS_VALUE_GET_TAG(func) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    {
        JSObject *fo = JS_VALUE_GET_OBJ(func);
        if (unlikely(fo->class_id != JS_CLASS_BYTECODE_FUNCTION &&
                     fo->class_id != JS_CLASS_C_FUNCTION && !JS_IsFunction(ctx, func)))
            return JS_UNINITIALIZED;
    }
    if ((special == special_map || special == special_filter) &&
        unlikely(!qjs_array_species_is_default(ctx, ao)))
        return JS_UNINITIALIZED;

    uint32_t len = ao->u.array.count;
    if (unlikely(len > (uint32_t)INT32_MAX))
        return JS_UNINITIALIZED;
    if (len == 0) {
        if (special == special_every)
            return JS_TRUE;
        if (special == special_some)
            return JS_FALSE;
        if (special == special_forEach)
            return JS_UNDEFINED;
        return JS_NewArray(ctx);
    }

    JSValue obj = js_dup(this_val);
    JSValue val = JS_UNDEFINED;
    JSValue ret = JS_UNDEFINED;
    JSObject *ro = NULL;
    JSValueConst this_arg = argc > 1 ? argv[1] : JS_UNDEFINED;
    JSValueConst args[3];
    uint32_t k, n = 0;

    if (special == special_every) {
        ret = JS_TRUE;
    } else if (special == special_some) {
        ret = JS_FALSE;
    } else if (special == special_map) {
        ret = JS_NewArray(ctx);
        if (unlikely(JS_IsException(ret)))
            goto exception;
        ro = JS_VALUE_GET_OBJ(ret);
        if (unlikely(expand_fast_array(ctx, ro, len) < 0))
            goto exception;
    } else if (special == special_filter) {
        ret = JS_NewArray(ctx);
        if (unlikely(JS_IsException(ret)))
            goto exception;
        ro = JS_VALUE_GET_OBJ(ret);
    }

    for (k = 0; k < len; k++) {
        int present;
        if (unlikely(js_poll_interrupts(ctx)))
            goto exception;
        if (likely(ao->fast_array && k < ao->u.array.count)) {
            val = js_dup(ao->u.array.u.values[k]);
            present = 1;
        } else {
            present = JS_TryGetPropertyInt64(ctx, obj, k, &val);
            if (unlikely(present < 0))
                goto exception;
        }
        if (likely(present)) {
            JSValue res;
            args[0] = val;
            args[1] = js_int32((int32_t)k);
            args[2] = obj;
            res = invoke(ctx, func, this_arg, 3, args, opaque);
            if (unlikely(JS_IsException(res)))
                goto exception;
            switch (special) {
            case special_every:
                if (!JS_ToBoolFree(ctx, res)) {
                    ret = JS_FALSE;
                    goto done;
                }
                break;
            case special_some:
                if (JS_ToBoolFree(ctx, res)) {
                    ret = JS_TRUE;
                    goto done;
                }
                break;
            case special_map:
                if (likely(ro->fast_array && ro->u.array.count == k && k < ro->u.array.u1.size)) {
                    ro->u.array.u.values[k] = res;
                    ro->u.array.count = k + 1;
                    ro->prop[0].u.value = js_int32((int32_t)(k + 1));
                } else {
                    if (JS_DefinePropertyValueInt64(ctx, ret, k, res,
                                                    JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                        goto exception;
                }
                break;
            case special_filter:
                if (JS_ToBoolFree(ctx, res)) {
                    if (likely(ro->fast_array && ro->u.array.count == n)) {
                        if (unlikely(n >= ro->u.array.u1.size &&
                                     expand_fast_array(ctx, ro, n + 1) < 0))
                            goto exception;
                        ro->u.array.u.values[n] = val;
                        val = JS_UNDEFINED;
                        ro->u.array.count = ++n;
                        ro->prop[0].u.value = js_int32((int32_t)n);
                    } else {
                        if (JS_DefinePropertyValueInt64Const(ctx, ret, n++, val,
                                                             JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                            goto exception;
                    }
                }
                break;
            default:
                JS_FreeValue(ctx, res);
                break;
            }
            JS_FreeValue(ctx, val);
            val = JS_UNDEFINED;
        }
    }
done:
    if (special == special_map && unlikely(!ro->fast_array || ro->u.array.count < len)) {
        if (ro->fast_array) {
            if (JS_SetProperty(ctx, ret, JS_ATOM_length, js_int32((int32_t)len)) < 0)
                goto exception;
        } else {
            JSValue lv = JS_GetProperty(ctx, ret, JS_ATOM_length);
            int64_t cur_len = 0;
            if (JS_IsException(lv) || JS_ToInt64Free(ctx, &cur_len, lv) < 0)
                goto exception;
            if (cur_len < (int64_t)len &&
                JS_SetProperty(ctx, ret, JS_ATOM_length, js_int32((int32_t)len)) < 0)
                goto exception;
        }
    }
    JS_FreeValue(ctx, val);
    JS_FreeValue(ctx, obj);
    return ret;
exception:
    JS_FreeValue(ctx, val);
    JS_FreeValue(ctx, obj);
    JS_FreeValue(ctx, ret);
    return JS_EXCEPTION;
}

static no_inline JSValue qjs_array_every_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                              JSValueConst *argv, int special)
{
    return qjs_array_hof_dense_loop(ctx, this_val, argc, argv, special,
                                    qjs_array_hof_invoke_js_call, NULL);
}

/* Dense fast-array HOF fast path for Array.prototype.{find,findIndex,findLast,findLastIndex}.
 * Unlike every/some, ES2023 find* visits holes as undefined; on a dense fast array there are no
 * holes initially, and if the callback mutates or shrinks the array mid-loop, JS_GetPropertyInt64
 * preserves exact spec semantics (including prototype lookup and undefined for holes). */
static no_inline JSValue qjs_array_find_dense_loop(JSContext *ctx, JSValueConst this_val, int argc,
                                                   JSValueConst *argv, int mode,
                                                   qjs_array_hof_invoke_fn invoke, void *opaque)
{
    if (unlikely(JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT || argc < 1))
        return JS_UNINITIALIZED;
    JSObject *ao = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(!qjs_json_is_dense_fast_array(ao)))
        return JS_UNINITIALIZED;
    JSValueConst func = argv[0];
    if (unlikely(JS_VALUE_GET_TAG(func) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    {
        JSObject *fo = JS_VALUE_GET_OBJ(func);
        if (unlikely(fo->class_id != JS_CLASS_BYTECODE_FUNCTION &&
                     fo->class_id != JS_CLASS_C_FUNCTION && !JS_IsFunction(ctx, func)))
            return JS_UNINITIALIZED;
    }

    uint32_t len = ao->u.array.count;
    if (unlikely(len > (uint32_t)INT32_MAX))
        return JS_UNINITIALIZED;
    int is_index = (mode == ArrayFindIndex || mode == ArrayFindLastIndex);
    int is_last = (mode == ArrayFindLast || mode == ArrayFindLastIndex);
    if (len == 0)
        return is_index ? js_int32(-1) : JS_UNDEFINED;

    JSValue obj = js_dup(this_val);
    JSValue val = JS_UNDEFINED;
    JSValue ret = is_index ? js_int32(-1) : JS_UNDEFINED;
    JSValueConst this_arg = argc > 1 ? argv[1] : JS_UNDEFINED;
    JSValueConst args[3];
    int64_t k = is_last ? (int64_t)len - 1 : 0;
    int64_t end = is_last ? -1 : (int64_t)len;
    int64_t dir = is_last ? -1 : 1;

    for (; k != end; k += dir) {
        JSValue res;
        if (unlikely(js_poll_interrupts(ctx)))
            goto exception;
        if (likely(ao->fast_array && (uint64_t)k < ao->u.array.count)) {
            val = js_dup(ao->u.array.u.values[k]);
        } else {
            val = JS_GetPropertyInt64(ctx, obj, k);
            if (unlikely(JS_IsException(val)))
                goto exception;
        }
        args[0] = val;
        args[1] = js_int32((int32_t)k);
        args[2] = obj;
        res = invoke(ctx, func, this_arg, 3, args, opaque);
        if (unlikely(JS_IsException(res)))
            goto exception;
        {
            uint32_t rtag = JS_VALUE_GET_TAG(res);
            int truthy =
                likely(rtag == JS_TAG_BOOL)
                    ? JS_VALUE_GET_BOOL(res)
                    : (rtag == JS_TAG_INT ? (JS_VALUE_GET_INT(res) != 0) : JS_ToBoolFree(ctx, res));
            if (unlikely(truthy)) {
                if (is_index) {
                    ret = js_int32((int32_t)k);
                } else {
                    ret = val;
                    val = JS_UNDEFINED;
                }
                break;
            }
        }
        if (JS_VALUE_HAS_REF_COUNT(val)) {
            if (likely(JS_REF_COUNT(JS_VALUE_GET_PTR(val)) > 1))
                --JS_REF_COUNT(JS_VALUE_GET_PTR(val));
            else
                JS_FreeValue(ctx, val);
        }
        val = JS_UNDEFINED;
    }
    JS_FreeValue(ctx, val);
    JS_FreeValue(ctx, obj);
    return ret;
exception:
    JS_FreeValue(ctx, val);
    JS_FreeValue(ctx, obj);
    return JS_EXCEPTION;
}

#if defined(QJS_CVM_FAST_NATIVE) && !defined(QJS_AARCH64_VM_INSTRUMENT) && !defined(_WIN32)
static JSValue qjs_array_find_prepared_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                            JSValueConst *argv, int mode);
#endif

static no_inline JSValue qjs_array_find_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                             JSValueConst *argv, int mode)
{
#if defined(QJS_CVM_FAST_NATIVE) && !defined(QJS_AARCH64_VM_INSTRUMENT) && !defined(_WIN32)
    JSValue prepared = qjs_array_find_prepared_fast(ctx, this_val, argc, argv, mode);
    if (!JS_IsUninitialized(prepared))
        return prepared;
#endif
    return qjs_array_find_dense_loop(ctx, this_val, argc, argv, mode, qjs_array_hof_invoke_js_call,
                                     NULL);
}

/* W6A-3: Fast unpack of plain 2-property {value, done} / {done, value} iterator results. */
static bool qjs_iterator_unpack_fast(JSValueConst obj, JSValue *out_val, int *pdone)
{
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSShape *sh = p->shape;
        if (likely(!p->is_exotic && sh->prop_count == 2)) {
            JSShapeProperty *prs = get_shape_prop(sh);
            if (likely(prs[0].atom == JS_ATOM_value && !(prs[0].flags & JS_PROP_TMASK) &&
                       prs[1].atom == JS_ATOM_done && !(prs[1].flags & JS_PROP_TMASK) &&
                       JS_VALUE_GET_TAG(p->prop[1].u.value) == JS_TAG_BOOL)) {
                int done = JS_VALUE_GET_BOOL(p->prop[1].u.value);
                *pdone = done;
                *out_val = done ? JS_UNDEFINED : js_dup(p->prop[0].u.value);
                return true;
            }
            if (prs[0].atom == JS_ATOM_done && !(prs[0].flags & JS_PROP_TMASK) &&
                prs[1].atom == JS_ATOM_value && !(prs[1].flags & JS_PROP_TMASK) &&
                JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_BOOL) {
                int done = JS_VALUE_GET_BOOL(p->prop[0].u.value);
                *pdone = done;
                *out_val = done ? JS_UNDEFINED : js_dup(p->prop[1].u.value);
                return true;
            }
        }
    }
    return false;
}

/* W5B: Fast String.fromCharCode for 2..16 integer 8-bit char codes (avoids StringBuffer/realloc). */

static inline bool qjs_default_array_iter_ctx_ok(JSContext *ctx, JSValue *out_next_fn)
{
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])))
        return false;
    JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    JSObject *aip = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
#ifdef QJS_PROPERTY_IC
    JSRuntime *rt = ctx->rt;
    uint64_t epoch = rt->property_ic_epoch;
    uint64_t mega_epoch = rt->property_ic_mega_epoch;
    QjsArrayIterCache *ic = qjs_array_iter_cache_tls_ptr();
    if (likely(epoch && mega_epoch && ic->epoch == epoch && ic->mega_epoch == mega_epoch &&
               ic->ctx == ctx && ic->ap == ap && ap->is_prototype && ap->shape == ic->ap_sh &&
               ap->class_id == JS_CLASS_ARRAY && ic->aip == aip && aip->is_prototype &&
               aip->shape == ic->aip_sh && !aip->is_exotic && ic->iter_obj && ic->next_obj &&
               ic->iter_slot < (uint32_t)ap->shape->prop_count &&
               ic->next_slot < (uint32_t)aip->shape->prop_count &&
               JS_VALUE_GET_TAG(ap->prop[ic->iter_slot].u.value) == JS_TAG_OBJECT &&
               JS_VALUE_GET_OBJ(ap->prop[ic->iter_slot].u.value) == ic->iter_obj &&
               JS_VALUE_GET_TAG(aip->prop[ic->next_slot].u.value) == JS_TAG_OBJECT &&
               JS_VALUE_GET_OBJ(aip->prop[ic->next_slot].u.value) == ic->next_obj)) {
        if (out_next_fn)
            *out_next_fn = JS_MKPTR(JS_TAG_OBJECT, ic->next_obj);
        return true;
    }
#endif
    if (unlikely(ap->class_id != JS_CLASS_ARRAY || aip->is_exotic))
        return false;
    JSProperty *iter_pr = NULL;
    JSShapeProperty *ps = find_own_property(&iter_pr, ap, JS_ATOM_Symbol_iterator);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                 !JS_IsObject(iter_pr->u.value)))
        return false;
    JSObject *fn = JS_VALUE_GET_OBJ(iter_pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION ||
                 fn->u.cfunc.cproto != JS_CFUNC_generic_magic ||
                 fn->u.cfunc.c_function.generic_magic != js_create_array_iterator ||
                 fn->u.cfunc.magic != JS_ITERATOR_KIND_VALUE || fn->u.cfunc.realm != ctx))
        return false;

    JSProperty *next_pr = NULL;
    ps = find_own_property(&next_pr, aip, JS_ATOM_next);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                 !JS_IsObject(next_pr->u.value)))
        return false;
    JSObject *next_obj = JS_VALUE_GET_OBJ(next_pr->u.value);
    if (unlikely(next_obj->class_id != JS_CLASS_C_FUNCTION ||
                 next_obj->u.cfunc.cproto != JS_CFUNC_iterator_next ||
                 next_obj->u.cfunc.c_function.iterator_next != js_array_iterator_next))
        return false;
#ifdef QJS_PROPERTY_IC
    if (likely(epoch && mega_epoch)) {
        ap->is_prototype = true;
        aip->is_prototype = true;
        ic->epoch = epoch;
        ic->mega_epoch = mega_epoch;
        ic->ctx = ctx;
        ic->ap = ap;
        ic->ap_sh = ap->shape;
        ic->aip = aip;
        ic->aip_sh = aip->shape;
        ic->iter_obj = fn;
        ic->next_obj = next_obj;
        ic->iter_slot = (uint32_t)(iter_pr - ap->prop);
        ic->next_slot = (uint32_t)(next_pr - aip->prop);
    }
#endif
    if (out_next_fn)
        *out_next_fn = JS_MKPTR(JS_TAG_OBJECT, next_obj);
    return true;
}

static inline bool qjs_array_default_iter_ok(JSContext *ctx, JSObject *ao)
{
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) ||
                 ao->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY])))
        return false;
    if (unlikely(ao->shape->prop_count > 1)) {
        JSProperty *pr = NULL;
        if (find_own_property(&pr, ao, JS_ATOM_Symbol_iterator))
            return false;
    }
    return qjs_default_array_iter_ctx_ok(ctx, NULL);
}

static inline bool qjs_arguments_default_iter_ok(JSContext *ctx, JSObject *ao)
{
    if (ao->class_id != JS_CLASS_ARGUMENTS || !ao->fast_array ||
        ao->shape != ctx->arguments_shape || ao->shape->prop_count < 2)
        return false;
    if (JS_VALUE_GET_TAG(ao->prop[0].u.value) != JS_TAG_INT ||
        JS_VALUE_GET_INT(ao->prop[0].u.value) < 0 ||
        (uint32_t)JS_VALUE_GET_INT(ao->prop[0].u.value) != ao->u.array.count)
        return false;
    if (!JS_IsObject(ao->prop[1].u.value) || !JS_IsObject(ctx->array_proto_values) ||
        JS_VALUE_GET_OBJ(ao->prop[1].u.value) != JS_VALUE_GET_OBJ(ctx->array_proto_values))
        return false;
    return qjs_default_array_iter_ctx_ok(ctx, NULL);
}

static no_inline JSValue qjs_array_reduce_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                               JSValueConst *argv, int special)
{
    if (unlikely((special & special_TA) || argc < 1 || JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *p = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(!qjs_json_is_dense_fast_array(p)))
        return JS_UNINITIALIZED;
    JSValueConst func = argv[0];
    if (unlikely(!JS_IsFunction(ctx, func)))
        return JS_UNINITIALIZED;

    uint32_t len = p->u.array.count;
    if (unlikely(len > (uint32_t)INT32_MAX))
        return JS_UNINITIALIZED;
    bool right = (special & special_reduceRight) != 0;
    uint32_t k = 0;
    JSValue acc;

    if (argc > 1) {
        acc = js_dup(argv[1]);
    } else {
        if (unlikely(len == 0))
            return JS_ThrowTypeError(ctx, "empty array");
        uint32_t k1 = right ? (len - 1u) : 0u;
        acc = js_dup(p->u.array.u.values[k1]);
        k = 1u;
    }

    JSValueConst args[4];
    args[3] = this_val;
    for (; k < len; k++) {
        if (unlikely(js_poll_interrupts(ctx))) {
            JS_FreeValue(ctx, acc);
            return JS_EXCEPTION;
        }
        uint32_t k1 = right ? (len - 1u - k) : k;
        JSValue val;
        if (likely(p->fast_array && k1 < p->u.array.count)) {
            val = js_dup(p->u.array.u.values[k1]);
        } else {
            int present = JS_TryGetPropertyInt64(ctx, this_val, (int64_t)k1, &val);
            if (unlikely(present < 0)) {
                JS_FreeValue(ctx, acc);
                return JS_EXCEPTION;
            }
            if (!present)
                continue;
        }
        args[0] = acc;
        args[1] = val;
        args[2] = js_int32((int32_t)k1);
        JSValue acc1 = qjs_array_hof_invoke_js_call(ctx, func, JS_UNDEFINED, 4, args, NULL);
        JS_FreeValue(ctx, val);
        JS_FreeValue(ctx, acc);
        if (unlikely(JS_IsException(acc1)))
            return JS_EXCEPTION;
        acc = acc1;
    }
    return acc;
}

/* Zero-iterator dense fast-array spread for OP_append ([...arr]).
 * Returns 1 if handled, 0 on decline, -1 on OOM exception. */
static no_inline int qjs_append_fast_array(JSContext *ctx, JSValue *sp)
{
    if (unlikely(JS_VALUE_GET_TAG(sp[-2]) != JS_TAG_INT ||
                 JS_VALUE_GET_TAG(sp[-3]) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(sp[-1]) != JS_TAG_OBJECT))
        return 0;
    int32_t pos_i = JS_VALUE_GET_INT(sp[-2]);
    if (unlikely(pos_i < 0))
        return 0;
    uint32_t pos = (uint32_t)pos_i;
    JSObject *dst = JS_VALUE_GET_OBJ(sp[-3]);
    JSObject *src = JS_VALUE_GET_OBJ(sp[-1]);
    if (unlikely(!qjs_json_is_dense_fast_array(dst) || !dst->extensible ||
                 dst->u.array.count != pos || dst->shape->prop_count < 1))
        return 0;
    if (!((qjs_json_is_dense_fast_array(src) && qjs_array_default_iter_ok(ctx, src)) ||
          qjs_arguments_default_iter_ok(ctx, src)))
        return 0;
    JSShapeProperty *dst_len_p = get_shape_prop(dst->shape);
    if (unlikely(dst_len_p[0].atom != JS_ATOM_length ||
                 (dst_len_p[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) != JS_PROP_WRITABLE))
        return 0;
    uint32_t src_count = src->u.array.count;
    if (src_count == 0)
        return 1;
    if (unlikely(src_count > (uint32_t)INT32_MAX - pos))
        return 0;
    uint32_t new_count = pos + src_count;
    if (unlikely(expand_fast_array(ctx, dst, new_count) < 0))
        return -1;
    JSValue *dst_vals = dst->u.array.u.values + pos;
    JSValue *src_vals = src->u.array.u.values;
    for (uint32_t i = 0; i < src_count; i++)
        dst_vals[i] = js_dup(src_vals[i]);
    dst->u.array.count = new_count;
    JSValue old_len = dst->prop[0].u.value;
    dst->prop[0].u.value = js_int32((int32_t)new_count);
    if (unlikely(JS_VALUE_HAS_REF_COUNT(old_len)))
        JS_FreeValue(ctx, old_len);
    sp[-2] = js_int32((int32_t)new_count);
    return 1;
}

static inline bool qjs_array_iter_no_return_ok(JSContext *ctx)
{
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])))
        return false;
    JSObject *cur = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
    for (int depth = 0; cur && depth < 8; depth++) {
        if (unlikely(cur->is_exotic))
            return false;
        JSProperty *pr = NULL;
        if (unlikely(find_own_property(&pr, cur, JS_ATOM_return) != NULL))
            return false;
        cur->is_prototype = true;
        cur = cur->shape->proto;
    }
    return cur == NULL;
}

static no_inline void qjs_array_from_maybe_close_iter(JSContext *ctx, JSValueConst iterable)
{
    if (unlikely(!qjs_array_iter_no_return_ok(ctx))) {
        JSValue saved_exc = JS_GetException(ctx);
        JSValue iter = js_create_array_iterator(ctx, iterable, 0, NULL, JS_ITERATOR_KIND_VALUE);
        JS_Throw(ctx, saved_exc);
        if (!JS_IsException(iter)) {
            JS_IteratorClose(ctx, iter, true);
            JS_FreeValue(ctx, iter);
        }
    }
}

/* Fast Array.from(items[, mapfn[, thisArg]]) for dense fast arrays and fast arguments
 * when receiver is the intrinsic realm Array constructor. Returns JS_UNINITIALIZED on decline. */
static no_inline JSValue qjs_array_from_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                             JSValueConst *argv)
{
    if (unlikely(argc < 1 || !JS_IsObject(this_val) || !JS_IsObject(ctx->array_ctor) ||
                 JS_VALUE_GET_OBJ(this_val) != JS_VALUE_GET_OBJ(ctx->array_ctor) ||
                 JS_VALUE_GET_TAG(argv[0]) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *src = JS_VALUE_GET_OBJ(argv[0]);
    bool is_dense_arr = qjs_json_is_dense_fast_array(src) && qjs_array_default_iter_ok(ctx, src);
    bool is_fast_args = !is_dense_arr && qjs_arguments_default_iter_ok(ctx, src);
    if (!is_dense_arr && !is_fast_args)
        return JS_UNINITIALIZED;
    uint32_t count = src->u.array.count;
    if (unlikely(count > (uint32_t)INT32_MAX))
        return JS_UNINITIALIZED;
    bool has_map = (argc > 1 && !JS_IsUndefined(argv[1]));
    if (!has_map)
        return js_create_array(ctx, (int)count, count ? src->u.array.u.values : NULL);

    JSValueConst mapfn = argv[1];
    if (unlikely(!JS_IsFunction(ctx, mapfn) || !qjs_array_iter_no_return_ok(ctx)))
        return JS_UNINITIALIZED;
    JSValueConst this_arg = (argc > 2) ? argv[2] : JS_UNDEFINED;
    JSValue r = JS_NewArray(ctx);
    if (unlikely(JS_IsException(r)))
        return JS_EXCEPTION;
    JSObject *ro = JS_VALUE_GET_OBJ(r);
    if (count > 0 && unlikely(expand_fast_array(ctx, ro, count) < 0)) {
        JS_FreeValue(ctx, r);
        return JS_EXCEPTION;
    }
    JSValueConst args[2];
    for (uint32_t k = 0;; k++) {
        if (unlikely(js_poll_interrupts(ctx))) {
            JS_FreeValue(ctx, r);
            return JS_EXCEPTION;
        }
        uint32_t cur_len = src->u.array.count;
        bool fast_len_ok =
            src->fast_array &&
            (!is_fast_args || (src->shape == ctx->arguments_shape &&
                               JS_VALUE_GET_TAG(src->prop[0].u.value) == JS_TAG_INT &&
                               JS_VALUE_GET_INT(src->prop[0].u.value) >= 0 &&
                               (uint32_t)JS_VALUE_GET_INT(src->prop[0].u.value) == cur_len));
        if (!fast_len_ok) {
            JSValue len_v = JS_GetProperty(ctx, argv[0], JS_ATOM_length);
            if (JS_IsException(len_v)) {
                JS_FreeValue(ctx, r);
                return JS_EXCEPTION;
            }
            int64_t l64 = 0;
            if (JS_ToLengthFree(ctx, &l64, len_v) < 0) {
                JS_FreeValue(ctx, r);
                return JS_EXCEPTION;
            }
            if ((uint64_t)k >= (uint64_t)l64)
                break;
        } else if (k >= cur_len) {
            break;
        }
        JSValue elem;
        if (likely(src->fast_array && k < src->u.array.count)) {
            elem = js_dup(src->u.array.u.values[k]);
        } else {
            elem = JS_GetPropertyInt64(ctx, argv[0], (int64_t)k);
            if (unlikely(JS_IsException(elem))) {
                JS_FreeValue(ctx, r);
                return JS_EXCEPTION;
            }
        }
        args[0] = elem;
        args[1] = js_int32((int32_t)k);
        JSValue mapped = qjs_array_hof_invoke_js_call(ctx, mapfn, this_arg, 2, args, NULL);
        JS_FreeValue(ctx, elem);
        if (unlikely(JS_IsException(mapped))) {
            qjs_array_from_maybe_close_iter(ctx, argv[0]);
            JS_FreeValue(ctx, r);
            return JS_EXCEPTION;
        }
        if (likely(ro->fast_array && ro->extensible && ro->u.array.count == k)) {
            if (unlikely(k >= ro->u.array.u1.size && expand_fast_array(ctx, ro, k + 1u) < 0)) {
                JS_FreeValue(ctx, mapped);
                qjs_array_from_maybe_close_iter(ctx, argv[0]);
                JS_FreeValue(ctx, r);
                return JS_EXCEPTION;
            }
            ro->u.array.u.values[k] = mapped;
            ro->u.array.count = k + 1u;
            ro->prop[0].u.value = js_int32((int32_t)(k + 1u));
        } else if (unlikely(JS_DefinePropertyValueInt64(ctx, r, (int64_t)k, mapped,
                                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)) {
            qjs_array_from_maybe_close_iter(ctx, argv[0]);
            JS_FreeValue(ctx, r);
            return JS_EXCEPTION;
        }
    }
    return r;
}
