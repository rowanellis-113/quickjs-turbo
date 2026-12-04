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

/* F3.1: Direct-mapped TLS shape-slot cache for ES2022 #private fields and hashed-shape
 * transition fast path for JS_DefinePrivateField (0 per-isolate memory overhead). */
typedef struct PrivFieldSlotCache {
    uintptr_t rt_id;
    uintptr_t shape_id;
    uint32_t atom;
    uint32_t slot;
} PrivFieldSlotCache;

#ifndef QJS_FAST_TLS_ARRAY
#if defined(_MSC_VER)
#define QJS_FAST_TLS_ARRAY(type, name, count, bytes)                                               \
    static __declspec(thread) type name[count];                                                    \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return name;                                                                               \
    }
#else
#define QJS_FAST_TLS_ARRAY(type, name, count, bytes)                                               \
    static _Thread_local type name[count];                                                         \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return name;                                                                               \
    }
#endif
#endif

QJS_FAST_TLS_ARRAY(PrivFieldSlotCache, js_priv_field_cache, 256, 6144)

static bool qjs_priv_field_get_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out)
{
    JSRuntime *rt = ctx->rt;
    JSShape *sh = p->shape;
    uint32_t idx =
        (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);
    PrivFieldSlotCache *e = &js_priv_field_cache_tls_ptr()[idx];
    if (likely(e->rt_id == (uintptr_t)rt && e->shape_id == (uintptr_t)sh &&
               e->atom == (uint32_t)prop && e->slot < (uint32_t)sh->prop_count)) {
        JSShapeProperty *prs = &get_shape_prop(sh)[e->slot];
        if (likely(prs->atom == prop && !(prs->flags & JS_PROP_TMASK))) {
            *out = js_dup(p->prop[e->slot].u.value);
            return true;
        }
    }
    JSProperty *pr;
    JSShapeProperty *prs = find_own_property(&pr, p, prop);
    if (likely(prs && !(prs->flags & JS_PROP_TMASK))) {
        e->rt_id = (uintptr_t)rt;
        e->shape_id = (uintptr_t)sh;
        e->atom = (uint32_t)prop;
        e->slot = (uint32_t)(pr - p->prop);
        *out = js_dup(pr->u.value);
        return true;
    }
    return false;
}

static bool qjs_priv_field_set_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue val)
{
    JSRuntime *rt = ctx->rt;
    JSShape *sh = p->shape;
    uint32_t idx =
        (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);
    PrivFieldSlotCache *e = &js_priv_field_cache_tls_ptr()[idx];
    if (likely(e->rt_id == (uintptr_t)rt && e->shape_id == (uintptr_t)sh &&
               e->atom == (uint32_t)prop && e->slot < (uint32_t)sh->prop_count)) {
        JSShapeProperty *prs = &get_shape_prop(sh)[e->slot];
        if (likely(prs->atom == prop && !(prs->flags & JS_PROP_TMASK))) {
            set_value(ctx, &p->prop[e->slot].u.value, val);
            return true;
        }
    }
    JSProperty *pr;
    JSShapeProperty *prs = find_own_property(&pr, p, prop);
    if (likely(prs && !(prs->flags & JS_PROP_TMASK))) {
        e->rt_id = (uintptr_t)rt;
        e->shape_id = (uintptr_t)sh;
        e->atom = (uint32_t)prop;
        e->slot = (uint32_t)(pr - p->prop);
        set_value(ctx, &pr->u.value, val);
        return true;
    }
    return false;
}

/* Returns: 1 = defined (val consumed), 0 = fallback (val NOT consumed), -1 = OOM (val freed). */
static int qjs_priv_field_define_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue val)
{
    JSRuntime *rt = ctx->rt;
    JSShape *sh = p->shape;
    if (likely(p->extensible && !p->is_exotic && p->class_id == JS_CLASS_OBJECT &&
               !p->is_prototype && sh->is_hashed && !sh->deleted_prop_count &&
               !__JS_AtomIsTaggedInt(prop))) {
        /* Hashed shapes never hold duplicate atoms, so a transition hit proves prop is new. */
        JSShape *next_sh = find_hashed_shape_prop(rt, sh, prop, JS_PROP_C_W_E);
        if (likely(next_sh != NULL)) {
            uint32_t cap =
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
                qjs_inline_property_current(p) ? qjs_inline_property_header(p)->property_capacity :
#endif
                                               (uint32_t)sh->prop_size;
            if ((uint32_t)next_sh->prop_size > cap) {
                size_t need = sizeof(JSProperty) * (size_t)next_sh->prop_size;
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                JSProperty *new_prop = qjs_inline_property_realloc(ctx, p, need);
#else
                JSProperty *new_prop = js_realloc(ctx, p->prop, need);
#endif
                if (unlikely(!new_prop)) {
                    JS_FreeValue(ctx, val);
                    return -1;
                }
                p->prop = new_prop;
            }
            p->prop[sh->prop_count].u.value = val;
            p->shape = js_dup_shape(next_sh);
            js_free_shape(rt, sh);
            return 1;
        }
    }
    return 0;
}

/* F3.3: Fast own-property lookup for Proxy handler traps and invariant fast-skip for
 * non-exotic Proxy targets when the target property is absent or configurable. */
static bool qjs_proxy_get_method_fast(JSValueConst handler, JSAtom name, JSValue *out)
{
    if (likely(JS_VALUE_GET_TAG(handler) == JS_TAG_OBJECT)) {
        JSObject *hp = JS_VALUE_GET_OBJ(handler);
        if (likely(!hp->is_exotic)) {
            JSProperty *pr;
            JSShapeProperty *prs = find_own_property(&pr, hp, name);
            if (likely(prs && !(prs->flags & JS_PROP_TMASK))) {
                *out = js_dup(pr->u.value);
                return true;
            }
        }
    }
    return false;
}

static bool qjs_proxy_invariant_fast_ok(JSValueConst target, JSAtom atom)
{
    JSObject *tp = JS_VALUE_GET_OBJ(target);
    if (likely(!tp->is_exotic)) {
        JSProperty *pr;
        JSShapeProperty *prs = find_own_property(&pr, tp, atom);
        if (!prs || ((prs->flags & JS_PROP_CONFIGURABLE) &&
                     (prs->flags & JS_PROP_TMASK) != JS_PROP_AUTOINIT)) {
            return true;
        }
    }
    return false;
}

/* F4.1: Batch 8-bit JSON string quoting and zero-overhead JSON.stringify fast path
 * for plain objects, dense fast arrays, and primitives when replacer and space are omitted. */
static int qjs_json_emit_quoted_str8(StringBuffer *b, const uint8_t *s, uint32_t len)
{
    static const uint8_t hex[17] = "0123456789abcdef";
    uint32_t i = 0, run = 0;
    if (unlikely(string_buffer_putc8(b, '"')))
        return -1;
    while (i < len) {
        uint8_t c = s[i];
        if (likely(c >= 0x20 && c != '"' && c != '\\')) {
            i++;
            continue;
        }
        if (i > run && unlikely(string_buffer_write8(b, s + run, (int)(i - run))))
            return -1;
        uint8_t esc[6];
        int elen = 2;
        esc[0] = '\\';
        switch (c) {
        case '\t':
            esc[1] = 't';
            break;
        case '\r':
            esc[1] = 'r';
            break;
        case '\n':
            esc[1] = 'n';
            break;
        case '\b':
            esc[1] = 'b';
            break;
        case '\f':
            esc[1] = 'f';
            break;
        case '"':
        case '\\':
            esc[1] = c;
            break;
        default:
            esc[1] = 'u';
            esc[2] = '0';
            esc[3] = '0';
            esc[4] = hex[c >> 4];
            esc[5] = hex[c & 0xf];
            elen = 6;
            break;
        }
        if (unlikely(string_buffer_write8(b, esc, elen)))
            return -1;
        run = ++i;
    }
    if (len > run && unlikely(string_buffer_write8(b, s + run, (int)(len - run))))
        return -1;
    return string_buffer_putc8(b, '"');
}

static JSValue qjs_to_quoted_string8_fast(JSContext *ctx, JSString *p)
{
    StringBuffer b_s;
    if (unlikely(string_buffer_init(ctx, &b_s, p->len + 2)))
        return JS_EXCEPTION;
    if (unlikely(qjs_json_emit_quoted_str8(&b_s, str8(p), p->len))) {
        string_buffer_free(&b_s);
        return JS_EXCEPTION;
    }
    return string_buffer_end(&b_s);
}

static inline bool qjs_json_proto_clean(JSObject *proto)
{
    unsigned depth = 0;
    while (proto) {
        if (unlikely((proto->is_exotic && proto->class_id != JS_CLASS_ARRAY) || ++depth > 4))
            return false;
        JSProperty *pr;
        if (unlikely(find_own_property(&pr, proto, JS_ATOM_toJSON) != NULL))
            return false;
        proto = proto->shape->proto;
    }
    return true;
}

static inline bool qjs_json_is_dense_fast_array(const JSObject *p)
{
    return p->class_id == JS_CLASS_ARRAY && p->fast_array && p->shape->prop_count == 1 &&
           get_shape_prop(p->shape)[0].atom == JS_ATOM_length &&
           JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT &&
           JS_VALUE_GET_INT(p->prop[0].u.value) >= 0 &&
           (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value) == p->u.array.count;
}

static inline bool qjs_json_func_has_no_tojson(JSObject *fp)
{
    if (unlikely(fp->is_exotic))
        return false;
    JSProperty *pr;
    if (unlikely(find_own_property(&pr, fp, JS_ATOM_toJSON) != NULL))
        return false;
    return qjs_json_proto_clean(fp->shape->proto);
}

/* Returns: 1 = emitted, 0 = decline (0 JS side effects), -1 = OOM/error. */
static int qjs_json_emit_val(JSContext *ctx, StringBuffer *b, JSValueConst val,
                             const JSObject **seen, int depth)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(depth >= 64 || js_check_stack_overflow(rt, 0)))
        return 0;
    switch (JS_VALUE_GET_NORM_TAG(val)) {
    case JS_TAG_INT: {
        char nbuf[16];
        size_t n = i32toa(nbuf, JS_VALUE_GET_INT(val));
        return string_buffer_write8(b, (const uint8_t *)nbuf, (int)n) ? -1 : 1;
    }
    case JS_TAG_BOOL:
        if (JS_VALUE_GET_BOOL(val))
            return string_buffer_write8(b, (const uint8_t *)"true", 4) ? -1 : 1;
        return string_buffer_write8(b, (const uint8_t *)"false", 5) ? -1 : 1;
    case JS_TAG_NULL:
        return string_buffer_write8(b, (const uint8_t *)"null", 4) ? -1 : 1;
    case JS_TAG_FLOAT64: {
        double d = JS_VALUE_GET_FLOAT64(val);
        if (!isfinite(d))
            return string_buffer_write8(b, (const uint8_t *)"null", 4) ? -1 : 1;
        char dbuf[64];
        JSDTOATempMem dtoa_mem;
        int dn = js_dtoa(dbuf, d, 10, 0, JS_DTOA_FORMAT_FREE, &dtoa_mem);
        return string_buffer_write8(b, (const uint8_t *)dbuf, dn) ? -1 : 1;
    }
    case JS_TAG_STRING: {
        JSString *sp = JS_VALUE_GET_STRING(val);
        if (likely(!sp->is_wide_char))
            return qjs_json_emit_quoted_str8(b, str8(sp), sp->len) ? -1 : 1;
        JSValue q = JS_ToQuotedString(ctx, val);
        if (unlikely(JS_IsException(q)))
            return -1;
        return string_buffer_concat_value_free(b, q) ? -1 : 1;
    }
    case JS_TAG_STRING_ROPE: {
        JSValue q = JS_ToQuotedString(ctx, val);
        if (unlikely(JS_IsException(q)))
            return -1;
        return string_buffer_concat_value_free(b, q) ? -1 : 1;
    }
    case JS_TAG_OBJECT: {
        JSObject *p = JS_VALUE_GET_OBJ(val);
        for (int k = 0; k < depth; k++) {
            if (unlikely(seen[k] == p))
                return 0;
        }
        if (qjs_json_is_dense_fast_array(p)) {
            if (unlikely(!qjs_json_proto_clean(p->shape->proto)))
                return 0;
            seen[depth] = p;
            if (unlikely(string_buffer_putc8(b, '[')))
                return -1;
            uint32_t count = p->u.array.count;
            for (uint32_t i = 0; i < count; i++) {
                if (i > 0 && unlikely(string_buffer_putc8(b, ',')))
                    return -1;
                JSValue elem = p->u.array.u.values[i];
                uint32_t etag = JS_VALUE_GET_NORM_TAG(elem);
                if (etag == JS_TAG_UNDEFINED || etag == JS_TAG_SYMBOL) {
                    if (unlikely(string_buffer_write8(b, (const uint8_t *)"null", 4)))
                        return -1;
                } else if (etag == JS_TAG_OBJECT && JS_IsFunction(ctx, elem)) {
                    if (!qjs_json_func_has_no_tojson(JS_VALUE_GET_OBJ(elem)))
                        return 0;
                    if (unlikely(string_buffer_write8(b, (const uint8_t *)"null", 4)))
                        return -1;
                } else {
                    int r = qjs_json_emit_val(ctx, b, elem, seen, depth + 1);
                    if (r <= 0)
                        return r;
                }
            }
            return string_buffer_putc8(b, ']') ? -1 : 1;
        }
        if (p->class_id == JS_CLASS_OBJECT && !p->is_exotic && (p->shape->is_hashed & 1)) {
            if (unlikely(!qjs_json_proto_clean(p->shape->proto)))
                return 0;
            JSShape *sh = p->shape;
            JSShapeProperty *prs = get_shape_prop(sh);
            uint32_t pc = (uint32_t)sh->prop_count;
            for (uint32_t i = 0; i < pc; i++) {
                JSAtom atom = prs[i].atom;
                if (unlikely(atom == JS_ATOM_toJSON))
                    return 0;
                if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
                    continue;
                if (!qjs_atom_is_string_key(rt, atom))
                    continue;
                if (unlikely((prs[i].flags & JS_PROP_TMASK) != 0 ||
                             qjs_atom_may_be_array_index(rt, atom)))
                    return 0;
            }
            seen[depth] = p;
            if (unlikely(string_buffer_putc8(b, '{')))
                return -1;
            bool has = false;
            for (uint32_t i = 0; i < pc; i++) {
                JSAtom atom = prs[i].atom;
                if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
                    continue;
                if (!qjs_atom_is_string_key(rt, atom))
                    continue;
                JSValue v = p->prop[i].u.value;
                uint32_t vtag = JS_VALUE_GET_NORM_TAG(v);
                if (vtag == JS_TAG_UNDEFINED || vtag == JS_TAG_SYMBOL)
                    continue;
                if (vtag == JS_TAG_OBJECT && JS_IsFunction(ctx, v)) {
                    if (!qjs_json_func_has_no_tojson(JS_VALUE_GET_OBJ(v)))
                        return 0;
                    continue;
                }
                if (has && unlikely(string_buffer_putc8(b, ',')))
                    return -1;
                JSAtomStruct *ap = rt->atom_array[atom];
                if (likely(!ap->is_wide_char)) {
                    if (unlikely(qjs_json_emit_quoted_str8(b, str8(ap), ap->len)))
                        return -1;
                } else {
                    JSValue qk = JS_ToQuotedString(ctx, JS_MKPTR(JS_TAG_STRING, ap));
                    if (unlikely(JS_IsException(qk)))
                        return -1;
                    if (unlikely(string_buffer_concat_value_free(b, qk)))
                        return -1;
                }
                if (unlikely(string_buffer_putc8(b, ':')))
                    return -1;
                int r = qjs_json_emit_val(ctx, b, v, seen, depth + 1);
                if (r <= 0)
                    return r;
                has = true;
            }
            return string_buffer_putc8(b, '}') ? -1 : 1;
        }
        return 0;
    }
    default:
        return 0;
    }
}

/* Returns: 1 = handled (*out set), 0 = fallback to generic JS_JSONStringify, -1 = exception. */
static int qjs_json_stringify_fast(JSContext *ctx, JSValueConst obj, JSValue *out)
{
    uint32_t tag = JS_VALUE_GET_NORM_TAG(obj);
    if (tag == JS_TAG_UNDEFINED || tag == JS_TAG_SYMBOL) {
        *out = JS_UNDEFINED;
        return 1;
    }
    if (tag == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        if (!((p->class_id == JS_CLASS_OBJECT && !p->is_exotic && (p->shape->is_hashed & 1)) ||
              qjs_json_is_dense_fast_array(p)))
            return 0;
    } else if (tag != JS_TAG_INT && tag != JS_TAG_FLOAT64 && tag != JS_TAG_BOOL &&
               tag != JS_TAG_NULL && tag != JS_TAG_STRING && tag != JS_TAG_STRING_ROPE) {
        return 0;
    }
    StringBuffer b_s;
    const JSObject *seen[64];
    if (unlikely(string_buffer_init(ctx, &b_s, 256)))
        return -1;
    int r = qjs_json_emit_val(ctx, &b_s, obj, seen, 0);
    if (r <= 0) {
        string_buffer_free(&b_s);
        return r;
    }
    JSValue res = string_buffer_end(&b_s);
    if (unlikely(JS_IsException(res)))
        return -1;
    *out = res;
    return 1;
}

/* F4.2: Zero-intermediate-string stack-buffer concat for 8-bit string + int32 / int32 + string
 * (plus in-place slack append when LHS has refcount == 1). Consumes operands on hit/OOM;
 * returns JS_UNDEFINED without consuming operands to fall back to generic JS_ConcatString. */
static JSValue qjs_concat_string_int_fast(JSContext *ctx, JSValue op1, JSValue op2)
{
    uint32_t t1 = JS_VALUE_GET_TAG(op1);
    uint32_t t2 = JS_VALUE_GET_TAG(op2);
    if (t1 == JS_TAG_STRING && t2 == JS_TAG_INT) {
        JSString *p1 = JS_VALUE_GET_STRING(op1);
        if (likely(!p1->is_wide_char && p1->len <= JS_STRING_ROPE_SHORT2_LEN)) {
            int32_t v = JS_VALUE_GET_INT(op2);
            if (p1->len == 0 && (uint32_t)v < 10u) {
                JS_FreeValue(ctx, op1);
                return js_new_string_char(ctx, '0' + v);
            }
            char buf[16];
            size_t ilen = i32toa(buf, v);
            size_t nlen = (size_t)p1->len + ilen;
            if (unlikely(nlen > JS_STRING_LEN_MAX))
                return JS_UNDEFINED;
            if (JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL &&
                js_malloc_usable_size(ctx, p1) >= sizeof(JSString) + nlen + 1) {
                if (unlikely(p1->hash))
                    p1->hash = 0;
                memcpy(str8(p1) + p1->len, buf, ilen);
                p1->len = (uint32_t)nlen;
                str8(p1)[nlen] = '\0';
                return op1;
            }
            JSString *res = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!res)) {
                JS_FreeValue(ctx, op1);
                return JS_EXCEPTION;
            }
            uint8_t *dst = str8(res);
            if (p1->len > 0)
                memcpy(dst, str8(p1), p1->len);
            memcpy(dst + p1->len, buf, ilen);
            dst[nlen] = '\0';
            JS_FreeValue(ctx, op1);
            return JS_MKPTR(JS_TAG_STRING, res);
        }
    } else if (t1 == JS_TAG_INT && t2 == JS_TAG_STRING) {
        JSString *p2 = JS_VALUE_GET_STRING(op2);
        if (likely(!p2->is_wide_char && p2->len <= JS_STRING_ROPE_SHORT2_LEN)) {
            int32_t v = JS_VALUE_GET_INT(op1);
            if (p2->len == 0 && (uint32_t)v < 10u) {
                JS_FreeValue(ctx, op2);
                return js_new_string_char(ctx, '0' + v);
            }
            char buf[16];
            size_t ilen = i32toa(buf, v);
            size_t nlen = ilen + (size_t)p2->len;
            if (unlikely(nlen > JS_STRING_LEN_MAX))
                return JS_UNDEFINED;
            JSString *res = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!res)) {
                JS_FreeValue(ctx, op2);
                return JS_EXCEPTION;
            }
            uint8_t *dst = str8(res);
            memcpy(dst, buf, ilen);
            if (p2->len > 0)
                memcpy(dst + ilen, str8(p2), p2->len);
            dst[nlen] = '\0';
            JS_FreeValue(ctx, op2);
            return JS_MKPTR(JS_TAG_STRING, res);
        }
    }
    return JS_UNDEFINED;
}

/* F4.3: Direct JS_TAG_STRING + JS_TAG_INT fast paths for String.prototype.slice & substring. */
static JSValue qjs_string_slice_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING)) {
        JSValueConst a0 = argc > 0 ? argv[0] : JS_UNDEFINED;
        JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
        uint32_t t0 = JS_VALUE_GET_TAG(a0);
        uint32_t t1 = JS_VALUE_GET_TAG(a1);
        if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                   (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED))) {
            JSString *p = JS_VALUE_GET_STRING(this_val);
            int len = p->len;
            int start = 0;
            if (t0 == JS_TAG_INT) {
                int64_t s64 = JS_VALUE_GET_INT(a0);
                start =
                    s64 < 0 ? (s64 + len > 0 ? (int)(s64 + len) : 0) : (s64 < len ? (int)s64 : len);
            }
            int end = len;
            if (t1 == JS_TAG_INT) {
                int64_t e64 = JS_VALUE_GET_INT(a1);
                end =
                    e64 < 0 ? (e64 + len > 0 ? (int)(e64 + len) : 0) : (e64 < len ? (int)e64 : len);
            }
            if (end <= start)
                return js_empty_string(ctx->rt);
            if (start == 0 && end == len)
                return js_dup(this_val);
            if (likely(!p->is_wide_char)) {
                int n = end - start;
                if (n == 1)
                    return js_new_string_char(ctx, str8(p)[start]);
                if (likely(n <= JS_STRING_SLICE_LEN_MAX))
                    return js_new_string8_len(ctx, (const char *)(str8(p) + start), n);
            }
            return js_sub_string(ctx, p, start, end);
        }
    }
    return JS_UNDEFINED;
}

static JSValue qjs_string_substring_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                         JSValueConst *argv)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING)) {
        JSValueConst a0 = argc > 0 ? argv[0] : JS_UNDEFINED;
        JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
        uint32_t t0 = JS_VALUE_GET_TAG(a0);
        uint32_t t1 = JS_VALUE_GET_TAG(a1);
        if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                   (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED))) {
            JSString *p = JS_VALUE_GET_STRING(this_val);
            int len = p->len;
            int a = 0;
            if (t0 == JS_TAG_INT) {
                int v = JS_VALUE_GET_INT(a0);
                a = v < 0 ? 0 : (v > len ? len : v);
            }
            int b = len;
            if (t1 == JS_TAG_INT) {
                int v = JS_VALUE_GET_INT(a1);
                b = v < 0 ? 0 : (v > len ? len : v);
            }
            int start = a < b ? a : b;
            int end = a < b ? b : a;
            if (end <= start)
                return js_empty_string(ctx->rt);
            if (start == 0 && end == len)
                return js_dup(this_val);
            if (likely(!p->is_wide_char)) {
                int n = end - start;
                if (n == 1)
                    return js_new_string_char(ctx, str8(p)[start]);
                if (likely(n <= JS_STRING_SLICE_LEN_MAX))
                    return js_new_string8_len(ctx, (const char *)(str8(p) + start), n);
            }
            return js_sub_string(ctx, p, start, end);
        }
    }
    return JS_UNDEFINED;
}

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

/* F5.1: Single-pass memchr/table fast paths for decodeURI/decodeURIComponent and
 * encodeURI/encodeURIComponent.
 * - Normal clean strings return js_dup without allocation.
 * - Clean JS_STRING_KIND_SLICE inputs copy compactly so a short URI return value never
 *   retains a multi-megabyte parent string (P1-01).
 * - Escaped 8-bit inputs batch-copy clean runs via string_buffer_write8 (P2-01). */
static const uint8_t qjs_uri_tbl[128] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x00..0x0f */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x10..0x1f */
    0, 1, 0, 2, 2, 0, 2, 1, 1, 1, 1, 2, 2, 1, 1, 2, /* 0x20..0x2f */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 0, 2, 0, 2, /* 0x30..0x3f */
    2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x40..0x4f */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, /* 0x50..0x5f */
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x60..0x6f */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0, /* 0x70..0x7f */
};

/* Consumes owned 8-bit JS_TAG_STRING `str`. `first_pct` is the exact offset of the first '%'. */
static JSValue qjs_decode_uri_8bit_escaped(JSContext *ctx, JSValue str, int isComponent,
                                           uint32_t first_pct)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    const uint8_t *s = str8(p);
    uint32_t len = p->len;
    StringBuffer b_s, *b = &b_s;

    if (unlikely(string_buffer_init(ctx, b, 0))) {
        JS_FreeValue(ctx, str);
        return JS_EXCEPTION;
    }
    uint32_t k = first_pct;
    if (first_pct > 0 && unlikely(string_buffer_write8(b, s, (int)first_pct)))
        goto fail;
    while (k < len) {
        if (s[k] != '%') {
            const uint8_t *hit = (const uint8_t *)memchr(s + k, '%', (size_t)(len - k));
            uint32_t end = hit ? (uint32_t)(hit - s) : len;
            if (unlikely(string_buffer_write8(b, s + k, (int)(end - k))))
                goto fail;
            k = end;
            if (k >= len)
                break;
        }
        int c = hex_decode(ctx, p, (int)k);
        if (unlikely(c < 0))
            goto fail;
        k += 3;
        if (c < 0x80) {
            if (!isComponent && isURIReserved(c)) {
                c = '%';
                k -= 2;
            }
        } else {
            int n, c_min, c1;
            if (c >= 0xc0 && c <= 0xdf) {
                n = 1;
                c_min = 0x80;
                c &= 0x1f;
            } else if (c >= 0xe0 && c <= 0xef) {
                n = 2;
                c_min = 0x800;
                c &= 0xf;
            } else if (c >= 0xf0 && c <= 0xf7) {
                n = 3;
                c_min = 0x10000;
                c &= 0x7;
            } else {
                n = 0;
                c_min = 1;
                c = 0;
            }
            while (n-- > 0) {
                c1 = hex_decode(ctx, p, (int)k);
                if (unlikely(c1 < 0))
                    goto fail;
                k += 3;
                if ((c1 & 0xc0) != 0x80) {
                    c = 0;
                    break;
                }
                c = (c << 6) | (c1 & 0x3f);
            }
            if (c < c_min || c > 0x10FFFF || is_surrogate(c)) {
                js_throw_URIError(ctx, "malformed UTF-8");
                goto fail;
            }
        }
        if (unlikely(string_buffer_putc(b, (uint32_t)c)))
            goto fail;
    }
    JS_FreeValue(ctx, str);
    return string_buffer_end(b);
fail:
    JS_FreeValue(ctx, str);
    string_buffer_free(b);
    return JS_EXCEPTION;
}

/* Consumes owned JS_TAG_STRING `str` on hit/OOM; returns JS_UNDEFINED without consuming `str`
 * only for wide strings that contain '%' (handled by the original loop). */
static JSValue qjs_decode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    if (likely(!p->is_wide_char)) {
        const uint8_t *s = str8(p);
        uint32_t len = p->len;
        const uint8_t *hit = len ? (const uint8_t *)memchr(s, '%', len) : NULL;
        if (!hit) {
            if (likely(p->kind != JS_STRING_KIND_SLICE))
                return str;
            JSValue copy = js_new_string8_len(ctx, (const char *)s, (int)len);
            JS_FreeValue(ctx, str);
            return copy;
        }
        return qjs_decode_uri_8bit_escaped(ctx, str, isComponent, (uint32_t)(hit - s));
    }
    const uint16_t *s16 = str16(p);
    uint32_t len = p->len;
    for (uint32_t i = 0; i < len; i++) {
        if (s16[i] == '%')
            return JS_UNDEFINED;
    }
    if (likely(p->kind != JS_STRING_KIND_SLICE))
        return str;
    JSValue copy = js_new_string16_len(ctx, s16, (int)len);
    JS_FreeValue(ctx, str);
    return copy;
}

/* Consumes owned 8-bit JS_TAG_STRING `str`. `first_bad` is the index of the first byte
 * requiring percent-encoding (or p->len if none). */
static JSValue qjs_encode_uri_8bit_from(JSContext *ctx, JSValue str, int isComponent,
                                        uint32_t first_bad)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    const uint8_t *s = str8(p);
    uint32_t len = p->len;
    if (first_bad == len) {
        if (likely(p->kind != JS_STRING_KIND_SLICE))
            return str;
        JSValue copy = js_new_string8_len(ctx, (const char *)s, (int)len);
        JS_FreeValue(ctx, str);
        return copy;
    }
    StringBuffer b_s, *b = &b_s;
    if (unlikely(string_buffer_init(ctx, b, (int)len))) {
        JS_FreeValue(ctx, str);
        return JS_EXCEPTION;
    }
    uint8_t mask = isComponent ? 1u : 3u;
    uint32_t run = 0;
    uint32_t k = first_bad;
    for (;;) {
        if (k > run && unlikely(string_buffer_write8(b, s + run, (int)(k - run))))
            goto fail;
        if (k >= len)
            break;
        uint8_t c = s[k++];
        if (c < 0x80) {
            if (unlikely(encodeURI_hex(b, c)))
                goto fail;
        } else {
            if (unlikely(encodeURI_hex(b, (c >> 6) | 0xc0) || encodeURI_hex(b, (c & 0x3f) | 0x80)))
                goto fail;
        }
        run = k;
        while (k < len && s[k] < 128u && (qjs_uri_tbl[s[k]] & mask))
            k++;
    }
    JS_FreeValue(ctx, str);
    return string_buffer_end(b);
fail:
    JS_FreeValue(ctx, str);
    string_buffer_free(b);
    return JS_EXCEPTION;
}

static inline uint32_t qjs_encode_uri_scan8(const uint8_t *s, uint32_t len, int isComponent)
{
    uint8_t mask = isComponent ? 1u : 3u;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (unlikely(c >= 128u || !(qjs_uri_tbl[c] & mask)))
            return i;
    }
    return len;
}

static JSValue qjs_encode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    if (likely(!p->is_wide_char)) {
        uint32_t first_bad = qjs_encode_uri_scan8(str8(p), p->len, isComponent);
        return qjs_encode_uri_8bit_from(ctx, str, isComponent, first_bad);
    }
    return JS_UNDEFINED;
}

/* F5.2: Zero-allocation 8-bit decimal fast path for parseInt(str[, radix]).
 * Bails with JS_UNDEFINED on non-ASCII whitespace, hex prefix (radix==0), -0,
 * >9 significant digits, or non-10/0 radix so generic js_parseInt preserves full spec. */
static JSValue qjs_parse_int_fast(JSContext *ctx, int argc, JSValueConst *argv)
{
    (void)ctx;
    if (unlikely(argc < 1))
        return JS_UNDEFINED;
    int32_t radix = 0;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        if (unlikely(JS_VALUE_GET_TAG(argv[1]) != JS_TAG_INT))
            return JS_UNDEFINED;
        radix = JS_VALUE_GET_INT(argv[1]);
        if (radix != 10 && radix != 0)
            return JS_UNDEFINED;
    }
    uint32_t t0 = JS_VALUE_GET_TAG(argv[0]);
    if (t0 == JS_TAG_INT)
        return argv[0];
    if (likely(t0 == JS_TAG_STRING)) {
        JSString *p = JS_VALUE_GET_STRING(argv[0]);
        if (likely(!p->is_wide_char)) {
            const uint8_t *s = str8(p);
            uint32_t len = p->len;
            uint32_t i = 0;
            while (i < len && (s[i] == ' ' || (s[i] >= '\t' && s[i] <= '\r')))
                i++;
            if (i < len && unlikely(s[i] >= 0x80))
                return JS_UNDEFINED;
            bool neg = false;
            if (i < len && (s[i] == '-' || s[i] == '+')) {
                neg = (s[i] == '-');
                i++;
            }
            if (radix == 0 && i + 1 < len && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X'))
                return JS_UNDEFINED;
            if (i >= len || s[i] < '0' || s[i] > '9')
                return JS_NAN;
            while (i < len && s[i] == '0')
                i++;
            uint32_t acc = 0;
            uint32_t ndigits = 0;
            while (i < len && (unsigned)(s[i] - '0') < 10u) {
                if (unlikely(++ndigits > 9))
                    return JS_UNDEFINED;
                acc = acc * 10u + (uint32_t)(s[i] - '0');
                i++;
            }
            if (neg) {
                if (unlikely(acc == 0))
                    return JS_UNDEFINED; /* preserve -0 via generic path */
                return js_int32(-(int32_t)acc);
            }
            return js_int32((int32_t)acc);
        }
    }
    return JS_UNDEFINED;
}

/* F5.3: Hardware memchr/memcmp 8-bit fast paths for indexOf/lastIndexOf and
 * includes/startsWith/endsWith. Returns JS_UNDEFINED to fall back. */
static JSValue qjs_string_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv, int lastIndexOf)
{
    (void)ctx;
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)) {
        JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
        uint32_t t1 = JS_VALUE_GET_TAG(a1);
        if (likely(t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED)) {
            JSString *p = JS_VALUE_GET_STRING(this_val);
            JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
            if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                int len = (int)p->len;
                int v_len = (int)p1->len;
                const uint8_t *s = str8(p);
                const uint8_t *s1 = str8(p1);
                if (!lastIndexOf) {
                    int pos = 0;
                    if (t1 == JS_TAG_INT) {
                        int n = JS_VALUE_GET_INT(a1);
                        pos = n < 0 ? 0 : (n > len ? len : n);
                    }
                    if (v_len == 0)
                        return js_int32(pos);
                    if (pos > len - v_len)
                        return js_int32(-1);
                    uint8_t c0 = s1[0];
                    const uint8_t *cur = s + pos;
                    const uint8_t *end = s + (len - v_len) + 1;
                    while (cur < end) {
                        const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                        if (!hit)
                            return js_int32(-1);
                        if (v_len == 1 || memcmp(hit + 1, s1 + 1, (size_t)(v_len - 1)) == 0)
                            return js_int32((int)(hit - s));
                        cur = hit + 1;
                    }
                    return js_int32(-1);
                } else {
                    if (v_len > len)
                        return js_int32(-1);
                    int max_pos = len - v_len;
                    int pos = max_pos;
                    if (t1 == JS_TAG_INT) {
                        int n = JS_VALUE_GET_INT(a1);
                        pos = n < 0 ? 0 : (n > max_pos ? max_pos : n);
                    }
                    if (v_len == 0)
                        return js_int32(pos);
                    uint8_t c0 = s1[0];
                    for (int i = pos; i >= 0; i--) {
                        if (s[i] == c0 &&
                            (v_len == 1 || memcmp(s + i + 1, s1 + 1, (size_t)(v_len - 1)) == 0))
                            return js_int32(i);
                    }
                    return js_int32(-1);
                }
            }
        }
    }
    return JS_UNDEFINED;
}

static JSValue qjs_string_includes_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                        JSValueConst *argv, int magic)
{
    (void)ctx;
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)) {
        JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
        uint32_t t1 = JS_VALUE_GET_TAG(a1);
        if (likely(t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED)) {
            JSString *p = JS_VALUE_GET_STRING(this_val);
            JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
            if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                int len = (int)p->len;
                int v_len = (int)p1->len;
                const uint8_t *s = str8(p);
                const uint8_t *s1 = str8(p1);
                int pos = (magic == 2) ? len : 0;
                if (t1 == JS_TAG_INT) {
                    int n = JS_VALUE_GET_INT(a1);
                    pos = n < 0 ? 0 : (n > len ? len : n);
                }
                if (v_len == 0)
                    return JS_TRUE;
                if (magic == 1) {
                    if (pos > len - v_len)
                        return JS_FALSE;
                    return js_bool(memcmp(s + pos, s1, (size_t)v_len) == 0);
                }
                if (magic == 2) {
                    if (pos < v_len)
                        return JS_FALSE;
                    return js_bool(memcmp(s + (pos - v_len), s1, (size_t)v_len) == 0);
                }
                if (pos > len - v_len)
                    return JS_FALSE;
                uint8_t c0 = s1[0];
                const uint8_t *cur = s + pos;
                const uint8_t *end = s + (len - v_len) + 1;
                while (cur < end) {
                    const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                    if (!hit)
                        return JS_FALSE;
                    if (v_len == 1 || memcmp(hit + 1, s1 + 1, (size_t)(v_len - 1)) == 0)
                        return JS_TRUE;
                    cur = hit + 1;
                }
                return JS_FALSE;
            }
        }
    }
    return JS_UNDEFINED;
}

/* F5.4: Fast path for String.prototype.padStart / padEnd (zero-alloc when len >= n or
 * fill is empty; single-alloc memset+memcpy for short 8-bit 1-byte fills). */
static JSValue qjs_string_pad_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv, int padEnd)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT)) {
        JSString *p = JS_VALUE_GET_STRING(this_val);
        int len = (int)p->len;
        int n = JS_VALUE_GET_INT(argv[0]);
        if (len >= n)
            return js_dup(this_val);
        if (likely(!p->is_wide_char && n <= 128)) {
            uint8_t fill_ch = ' ';
            if (argc >= 2 && !JS_IsUndefined(argv[1])) {
                if (unlikely(JS_VALUE_GET_TAG(argv[1]) != JS_TAG_STRING))
                    return JS_UNDEFINED;
                JSString *p1 = JS_VALUE_GET_STRING(argv[1]);
                if (p1->len == 0)
                    return js_dup(this_val);
                if (p1->len != 1 || p1->is_wide_char)
                    return JS_UNDEFINED;
                fill_ch = str8(p1)[0];
            }
            JSString *res = js_alloc_string(ctx, n, 0);
            if (unlikely(!res))
                return JS_EXCEPTION;
            uint8_t *dst = str8(res);
            int pad = n - len;
            if (padEnd) {
                if (len > 0)
                    memcpy(dst, str8(p), (size_t)len);
                memset(dst + len, fill_ch, (size_t)pad);
            } else {
                memset(dst, fill_ch, (size_t)pad);
                if (len > 0)
                    memcpy(dst + pad, str8(p), (size_t)len);
            }
            dst[n] = '\0';
            return JS_MKPTR(JS_TAG_STRING, res);
        }
    }
    return JS_UNDEFINED;
}

/* Non-consuming ASCII case fast path for native fast-cfunc dispatchers (zero-alloc when
 * already in target case, single-alloc when ASCII conversion is needed, JS_UNDEFINED on
 * non-ASCII so caller falls back to full Unicode case folding). */
static __maybe_unused JSValue qjs_string_ascii_case_borrow(JSContext *ctx, JSValueConst this_val,
                                                           int to_lower)
{
    JSString *p = JS_VALUE_GET_STRING(this_val);
    if (unlikely(p->is_wide_char))
        return JS_UNDEFINED;
    uint32_t len = p->len;
    const uint8_t *src = str8(p);
    uint8_t lo = to_lower ? 'A' : 'a';
    uint8_t hi = to_lower ? 'Z' : 'z';
    uint32_t first_change = len;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = src[i];
        if (unlikely(c >= 0x80))
            return JS_UNDEFINED;
        if (first_change == len && c >= lo && c <= hi)
            first_change = i;
    }
    if (first_change == len)
        return js_dup(this_val);
    JSString *out = js_alloc_string(ctx, (int)len, 0);
    if (unlikely(!out))
        return JS_EXCEPTION;
    uint8_t *dst = str8(out);
    if (first_change > 0)
        memcpy(dst, src, first_change);
    for (uint32_t i = first_change; i < len; i++) {
        uint8_t c = src[i];
        dst[i] = (c >= lo && c <= hi) ? (uint8_t)(c ^ 0x20) : c;
    }
    dst[len] = '\0';
    return JS_MKPTR(JS_TAG_STRING, out);
}
