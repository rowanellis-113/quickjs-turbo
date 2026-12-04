/* Common-C Wave F1 hot runtime & builtin fast paths (zero per-isolate overhead).
 * Included into the overlaid core TU via turbo-runtime.inc.
 *
 * 1. F1.1: Shape-backed zero-copy for..in iterator (no JSPropertyEnum[] / enum_obj shape rebuild)
 * 2. F1.2: String.prototype.toLowerCase / toUpperCase ASCII fast path (zero-alloc no-op)
 * 3. F1.3: String.prototype.split(1-byte) memchr + direct fast-array construction
 * 4. F1.4: JS_CopyDataProperties ordinary-object shape fast path (Object.assign / {...spread})
 */

static inline bool qjs_atom_is_string_key(JSRuntime *rt, JSAtom atom)
{
    if (__JS_AtomIsTaggedInt(atom))
        return true;
    if (atom == JS_ATOM_NULL || (uint32_t)atom >= (uint32_t)rt->atom_size)
        return false;
    return rt->atom_array[atom] && rt->atom_array[atom]->atom_type == JS_ATOM_TYPE_STRING;
}

static inline bool qjs_atom_may_be_array_index(JSRuntime *rt, JSAtom atom)
{
    if (__JS_AtomIsTaggedInt(atom))
        return true;
    JSAtomStruct *p = rt->atom_array[atom];
    if (!p || p->len == 0)
        return false;
    uint32_t c0 = p->is_wide_char ? str16(p)[0] : str8(p)[0];
    return c0 >= '0' && c0 <= '9';
}

/* F1.1: Fast prototype-chain & hashed-shape path for build_for_in_iterator.
 * Returns: 1 = handled (it->fast_shape set or empty object), 0 = fallback to original path. */
static int qjs_build_for_in_fast(JSContext *ctx, JSForInIterator *it, JSValueConst obj)
{
    JSRuntime *rt = ctx->rt;
    JSObject *target, *proto;
    JSShape *sh;
    JSShapeProperty *prs;
    uint32_t i, prop_count, enum_str_count = 0;
    unsigned depth = 0;

    if (unlikely(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
        return 0;
    target = JS_VALUE_GET_OBJ(obj);
    if (unlikely(target->is_exotic || target->fast_array))
        return 0;
    sh = target->shape;
    if (unlikely(!(sh->is_hashed & 1)))
        return 0;

    /* Verify prototype chain has no exotic objects and no enumerable string keys
     * without allocating JSPropertyEnum[] on Object.prototype or custom prototypes. */
    proto = sh->proto;
    while (proto) {
        if (unlikely(proto->is_exotic || ++depth > 16))
            return 0;
        JSShape *psh = proto->shape;
        JSShapeProperty *pprs = get_shape_prop(psh);
        for (i = 0; i < (uint32_t)psh->prop_count; i++) {
            JSAtom pa = pprs[i].atom;
            if (pa != JS_ATOM_NULL && (pprs[i].flags & JS_PROP_ENUMERABLE) &&
                qjs_atom_is_string_key(rt, pa))
                return 0;
        }
        proto = psh->proto;
    }

    /* Check own shape keys: decline if any enumerable key may be an integer index
     * (so ES OrdinaryOwnPropertyKeys numeric index sorting stays 100% exact). */
    prop_count = (uint32_t)sh->prop_count;
    prs = get_shape_prop(sh);
    for (i = 0; i < prop_count; i++) {
        JSAtom atom = prs[i].atom;
        if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
            continue;
        if (!qjs_atom_is_string_key(rt, atom))
            continue;
        if (unlikely(qjs_atom_may_be_array_index(rt, atom)))
            return 0;
        enum_str_count++;
    }

    if (enum_str_count > 0)
        it->fast_shape = js_dup_shape(sh);
    return 1;
}

/* F1.2: Zero-alloc ASCII fast path for String.prototype.toLowerCase / toUpperCase.
 * Takes ownership of val on hit/exception; returns JS_UNDEFINED (without freeing val)
 * if val contains any non-ASCII byte >= 0x80 so caller runs the full Unicode path. */
static JSValue qjs_string_ascii_case_fast(JSContext *ctx, JSValue val, int to_lower)
{
    JSString *p = JS_VALUE_GET_STRING(val);
    if (unlikely(p->is_wide_char))
        return JS_UNDEFINED;
    const uint8_t *src = str8(p);
    uint32_t len = p->len;
    uint32_t first_change = len;
    uint8_t lo = to_lower ? (uint8_t)'A' : (uint8_t)'a';
    uint8_t hi = to_lower ? (uint8_t)'Z' : (uint8_t)'z';
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = src[i];
        if (unlikely(c >= 0x80))
            return JS_UNDEFINED;
        if (c >= lo && c <= hi && first_change == len)
            first_change = i;
    }
    if (first_change == len)
        return val;
    JSString *out = js_alloc_string(ctx, (int)len, 0);
    if (unlikely(!out)) {
        JS_FreeValue(ctx, val);
        return JS_EXCEPTION;
    }
    uint8_t *dst = str8(out);
    if (first_change > 0)
        memcpy(dst, src, first_change);
    for (uint32_t i = first_change; i < len; i++) {
        uint8_t c = src[i];
        dst[i] = (c >= lo && c <= hi) ? (uint8_t)(c ^ 0x20) : c;
    }
    dst[len] = '\0';
    JS_FreeValue(ctx, val);
    return JS_MKPTR(JS_TAG_STRING, out);
}

/* F1.3: SIMD memchr + direct fast-array path for String.prototype.split(1-byte-sep).
 * Populates freshly allocated empty fast array A; returns 0 on success, -1 on exception. */
static int qjs_string_split_single_byte_fast(JSContext *ctx, JSString *sp, uint8_t sep,
                                             uint32_t lim, JSValue A)
{
    const uint8_t *buf = str8(sp);
    uint32_t s = sp->len;
    uint32_t p = 0;
    uint32_t lengthA = 0;
    JSValue stack_vals[32];
    JSValue *vals = stack_vals;
    uint32_t cap = 32;
    JSObject *ao = JS_VALUE_GET_OBJ(A);

    while (lengthA < lim) {
        const uint8_t *hit =
            (p < s) ? (const uint8_t *)memchr(buf + p, sep, (size_t)(s - p)) : NULL;
        uint32_t end = hit ? (uint32_t)(hit - buf) : s;
        JSValue seg = js_sub_string(ctx, sp, (int)p, (int)end);
        if (unlikely(JS_IsException(seg)))
            goto fail;
        if (unlikely(lengthA == cap)) {
            if (cap > UINT32_MAX / 2) {
                JS_FreeValue(ctx, seg);
                JS_ThrowOutOfMemory(ctx);
                goto fail;
            }
            uint32_t new_cap = cap * 2;
            JSValue *nv = (vals == stack_vals)
                              ? (JSValue *)js_malloc(ctx, (size_t)new_cap * sizeof(JSValue))
                              : (JSValue *)js_realloc(ctx, vals, (size_t)new_cap * sizeof(JSValue));
            if (unlikely(!nv)) {
                JS_FreeValue(ctx, seg);
                goto fail;
            }
            if (vals == stack_vals)
                memcpy(nv, stack_vals, (size_t)lengthA * sizeof(JSValue));
            vals = nv;
            cap = new_cap;
        }
        vals[lengthA++] = seg;
        if (!hit)
            break;
        p = end + 1;
    }

    if (lengthA > 0) {
        if (vals != stack_vals) {
            ao->u.array.u.values = vals;
            ao->u.array.u1.size = cap;
            ao->u.array.count = lengthA;
            ao->prop[0].u.value = JS_NewUint32(ctx, lengthA);
            vals = stack_vals;
        } else {
            if (unlikely(expand_fast_array(ctx, ao, lengthA)))
                goto fail;
            memcpy(ao->u.array.u.values, stack_vals, (size_t)lengthA * sizeof(JSValue));
            ao->u.array.count = lengthA;
            ao->prop[0].u.value = js_int32((int32_t)lengthA);
        }
    }
    return 0;

fail:
    for (uint32_t i = 0; i < lengthA; i++)
        JS_FreeValue(ctx, vals[i]);
    if (vals != stack_vals)
        js_free(ctx, vals);
    return -1;
}

/* F1.4: Ordinary-object shape fast path for JS_CopyDataProperties (Object.assign / {...spread}).
 * Returns: 1 = handled completely, 0 = decline to original path, -1 = exception. */
static int qjs_copy_data_properties_fast(JSContext *ctx, JSValue target, JSValue source,
                                         bool setprop)
{
    JSRuntime *rt = ctx->rt;
    JSObject *src, *dst, *dst_proto;
    JSShape *src_sh;
    JSShapeProperty *prs;
    uint32_t i, prop_count;
    bool all_cwe_enum = true;
    bool simple_proto;
    int32_t cached_slot[16];
    bool use_cached_slots = false;

    if (unlikely(JS_VALUE_GET_TAG(source) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(target) != JS_TAG_OBJECT))
        return 0;
    src = JS_VALUE_GET_OBJ(source);
    dst = JS_VALUE_GET_OBJ(target);
    if (unlikely(src == dst || src->is_exotic || src->class_id != JS_CLASS_OBJECT ||
                 dst->is_exotic || dst->class_id != JS_CLASS_OBJECT || !dst->extensible ||
                 dst->is_prototype))
        return 0;

    src_sh = src->shape;
    prop_count = (uint32_t)src_sh->prop_count;
    if (prop_count == 0)
        return 1;

    dst_proto = dst->shape->proto;
    simple_proto = (dst_proto == NULL) ||
                   (!dst_proto->is_exotic && dst_proto->shape && dst_proto->shape->proto == NULL);
    if (setprop && !simple_proto)
        return 0;

    /* Verify every enumerable own property of src is a normal non-index string data property
     * so shape order matches OrdinaryOwnPropertyKeys and no user getters can run. */
    prs = get_shape_prop(src_sh);
    for (i = 0; i < prop_count; i++) {
        JSAtom atom = prs[i].atom;
        uint32_t flags = prs[i].flags;
        if (atom == JS_ATOM_NULL) {
            all_cwe_enum = false;
            continue;
        }
        if (!(flags & JS_PROP_ENUMERABLE)) {
            all_cwe_enum = false;
            continue;
        }
        if (unlikely((flags & JS_PROP_TMASK) != JS_PROP_NORMAL))
            return 0;
        if (unlikely(!qjs_atom_is_string_key(rt, atom) || qjs_atom_may_be_array_index(rt, atom)))
            return 0;
        if ((flags & JS_PROP_C_W_E) != JS_PROP_C_W_E)
            all_cwe_enum = false;
    }

    /* Before any observable write, prove that NO key can invoke a setter, hit a non-writable
     * property, or fail/reenter user JS. Decline to original JS_CopyDataProperties otherwise. */
    if (dst->shape->prop_count == 0) {
        if (setprop && dst_proto != NULL) {
            for (i = 0; i < prop_count; i++) {
                JSAtom atom = prs[i].atom;
                JSProperty *dpr;
                if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
                    continue;
                if (unlikely(find_own_property(&dpr, dst_proto, atom) != NULL))
                    return 0;
            }
        }
        /* Fast path A: empty target with matching prototype & hashed all-enumerable CWE shape. */
        if (all_cwe_enum && dst->shape->proto == src_sh->proto && (src_sh->is_hashed & 1)) {
            if (dst->prop == NULL || dst->shape->prop_size != src_sh->prop_size) {
                size_t need_bytes = (size_t)src_sh->prop_size * sizeof(JSProperty);
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                JSProperty *new_props = qjs_inline_property_realloc(ctx, dst, need_bytes);
#else
                JSProperty *new_props = (JSProperty *)js_realloc(ctx, dst->prop, need_bytes);
#endif
                if (unlikely(!new_props))
                    return -1;
                dst->prop = new_props;
            }
            for (i = 0; i < prop_count; i++)
                dst->prop[i].u.value = js_dup(src->prop[i].u.value);
            JSShape *old_sh = dst->shape;
            dst->shape = js_dup_shape(src_sh);
            js_free_shape(rt, old_sh);
            return 1;
        }
    } else {
        uint32_t req_mask =
            setprop ? (JS_PROP_TMASK | JS_PROP_WRITABLE) : (JS_PROP_TMASK | JS_PROP_C_W_E);
        uint32_t req_val = setprop ? JS_PROP_WRITABLE : JS_PROP_C_W_E;
        JSShapeProperty *dst_base = get_shape_prop(dst->shape);
        use_cached_slots =
            (prop_count <= countof(cached_slot) && dst->shape->deleted_prop_count == 0);
        for (i = 0; i < prop_count; i++) {
            JSAtom atom = prs[i].atom;
            JSProperty *dpr;
            JSShapeProperty *dprs;
            if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE)) {
                if (use_cached_slots)
                    cached_slot[i] = -2;
                continue;
            }
            dprs = find_own_property(&dpr, dst, atom);
            if (dprs) {
                if (unlikely((dprs->flags & req_mask) != req_val))
                    return 0;
                if (use_cached_slots)
                    cached_slot[i] = (int32_t)(dprs - dst_base);
            } else {
                if (setprop && dst_proto != NULL &&
                    unlikely(find_own_property(&dpr, dst_proto, atom) != NULL))
                    return 0;
                if (use_cached_slots)
                    cached_slot[i] = -1;
            }
        }
    }

    /* Fast path B: all writes are guaranteed pure non-reentrant data stores or additions. */
    for (i = 0; i < prop_count; i++) {
        JSAtom atom = prs[i].atom;
        JSProperty *dpr;
        if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
            continue;
        JSValue val = js_dup(src->prop[i].u.value);
        if (use_cached_slots) {
            int32_t idx = cached_slot[i];
            if (idx >= 0) {
                set_value(ctx, &dst->prop[idx].u.value, val);
                continue;
            }
        } else if (dst->shape->prop_count != 0) {
            JSShapeProperty *dprs = find_own_property(&dpr, dst, atom);
            if (dprs) {
                set_value(ctx, &dpr->u.value, val);
                continue;
            }
        }
        dpr = add_property(ctx, dst, atom, JS_PROP_C_W_E);
        if (unlikely(!dpr)) {
            JS_FreeValue(ctx, val);
            return -1;
        }
        dpr->u.value = val;
    }
    return 1;
}
