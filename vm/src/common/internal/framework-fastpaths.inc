/* Common-C Wave F1 hot runtime & builtin fast paths (zero per-isolate overhead).
 * Included into the overlaid core TU via turbo-runtime.inc.
 *
 * 1. F1.1: Shape-backed zero-copy for..in iterator (no JSPropertyEnum[] / enum_obj shape rebuild)
 * 2. F1.2: String.prototype.toLowerCase / toUpperCase ASCII fast path (zero-alloc no-op)
 * 3. F1.3: String.prototype.split(1-byte) memchr + direct fast-array construction
 * 4. F1.4: JS_CopyDataProperties ordinary-object shape fast path (Object.assign / {...spread})
 */

#ifndef QJS_CORE_FAST_TLS_VAR
#ifdef QJS_FAST_TLS_VAR
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes) QJS_FAST_TLS_VAR(type, name, bytes)
#elif defined(_MSC_VER)
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static __declspec(thread) type name;                                                           \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#elif defined(__wasi__) && !defined(_REENTRANT) && !defined(__wasm_atomics__)
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static type name;                                                                              \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static _Thread_local type name;                                                                \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#elif defined(__GNUC__) || defined(__clang__)
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static __thread type name;                                                                     \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#else
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static type name;                                                                              \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#endif
#endif

#ifdef QJS_PROPERTY_IC
#ifdef QJS_UNIFIED_TLS_HEADER
#include QJS_UNIFIED_TLS_HEADER
#define QJS_UNIFIED_CACHE_MAY_ALIAS QJS_UNIFIED_TLS_MAY_ALIAS
#else
#define QJS_UNIFIED_CACHE_MAY_ALIAS
#endif

typedef struct QJS_UNIFIED_CACHE_MAY_ALIAS QjsForInProtoCache {
    uint64_t epoch;
    uint64_t mega_epoch;
    JSObject *proto;
    JSShape *sh;
} QjsForInProtoCache;

#ifdef QJS_UNIFIED_TLS_HEADER
QJS_UNIFIED_TLS_ASSERT_SLOT(QjsForInProtoCache, 1, FOR_IN_PROTO_CACHE,
                            "unified TLS for_in_proto_cache layout");
static inline __attribute__((always_inline)) QjsForInProtoCache *
qjs_for_in_proto_cache_tls_ptr(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(FOR_IN_PROTO_CACHE, QjsForInProtoCache);
}
#else
QJS_CORE_FAST_TLS_VAR(QjsForInProtoCache, qjs_for_in_proto_cache, 48)
#endif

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

#ifdef QJS_UNIFIED_TLS_HEADER
QJS_UNIFIED_TLS_ASSERT_SLOT(QjsArraySliceCache, 1, ARRAY_SLICE_CACHE,
                            "unified TLS array_slice_cache layout");
static inline __attribute__((always_inline)) QjsArraySliceCache *qjs_array_slice_cache_tls_ptr(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(ARRAY_SLICE_CACHE, QjsArraySliceCache);
}
#else
QJS_CORE_FAST_TLS_VAR(QjsArraySliceCache, qjs_array_slice_cache, 80)
#endif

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

#ifdef QJS_UNIFIED_TLS_HEADER
QJS_UNIFIED_TLS_ASSERT_SLOT(QjsArrayIterCache, 1, ARRAY_ITER_CACHE,
                            "unified TLS array_iter_cache layout");
static inline __attribute__((always_inline)) QjsArrayIterCache *qjs_array_iter_cache_tls_ptr(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(ARRAY_ITER_CACHE, QjsArrayIterCache);
}
#else
QJS_CORE_FAST_TLS_VAR(QjsArrayIterCache, qjs_array_iter_cache, 80)
#endif

typedef struct QJS_UNIFIED_CACHE_MAY_ALIAS QjsRegExpSymReplaceCache {
    uint64_t epoch;
    uint64_t mega_epoch;
    JSContext *ctx;
    JSObject *proto;
    JSShape *proto_shape;
    JSObject *fn_obj;
    JSCFunction *fn;
    uint32_t proto_prop_count;
    uint32_t slot;
} QjsRegExpSymReplaceCache;

#ifdef QJS_UNIFIED_TLS_HEADER
QJS_UNIFIED_TLS_ASSERT_SLOT(QjsRegExpSymReplaceCache, 1, REGEXP_SYM_REPLACE_CACHE,
                            "unified TLS regexp_sym_replace_cache layout");
static inline __attribute__((always_inline)) QjsRegExpSymReplaceCache *
qjs_regexp_sym_replace_cache_tls_ptr(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(REGEXP_SYM_REPLACE_CACHE, QjsRegExpSymReplaceCache);
}
#else
QJS_CORE_FAST_TLS_VAR(QjsRegExpSymReplaceCache, qjs_regexp_sym_replace_cache, 64)
#endif
#endif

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
#ifdef QJS_PROPERTY_IC
    {
        uint64_t epoch = rt->property_ic_epoch;
        uint64_t mega_epoch = rt->property_ic_mega_epoch;
        QjsForInProtoCache *fi = qjs_for_in_proto_cache_tls_ptr();
        if (proto &&
            likely(epoch && mega_epoch && epoch == fi->epoch && mega_epoch == fi->mega_epoch &&
                   proto == fi->proto && proto->is_prototype && !proto->is_exotic &&
                   proto->shape == fi->sh && proto->shape->proto == NULL)) {
            /* Single-hop clean prototype (e.g. Object.prototype) verified unchanged. */
        } else {
            JSObject *head_proto = proto;
            JSShape *head_sh = proto ? proto->shape : NULL;
            bool single_hop = epoch && mega_epoch && proto && !proto->is_exotic && head_sh &&
                              head_sh->proto == NULL;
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
            if (single_hop) {
                head_proto->is_prototype = true;
                fi->epoch = epoch;
                fi->mega_epoch = mega_epoch;
                fi->proto = head_proto;
                fi->sh = head_sh;
            }
        }
    }
#else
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
#endif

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

#include "src/common/internal/rt-fast-cache.h"

static inline PrivFieldSlotCache *js_priv_field_cache_rt_ptr(JSRuntime *rt)
{
    return (PrivFieldSlotCache *)qjs_rt_fast_cache_get(rt, QJS_RT_FAST_CACHE_PRIV_FIELD,
                                                       sizeof(PrivFieldSlotCache) * 256u);
}

static bool qjs_priv_field_get_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out)
{
    JSRuntime *rt = ctx->rt;
    JSShape *sh = p->shape;
    uint32_t idx =
        (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);
    PrivFieldSlotCache *pfc = js_priv_field_cache_rt_ptr(rt);
    PrivFieldSlotCache *e = pfc ? &pfc[idx] : NULL;
    if (likely(e != NULL && e->rt_id == (uintptr_t)rt && e->shape_id == (uintptr_t)sh &&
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
        if (likely(e != NULL)) {
            e->rt_id = (uintptr_t)rt;
            e->shape_id = (uintptr_t)sh;
            e->atom = (uint32_t)prop;
            e->slot = (uint32_t)(pr - p->prop);
        }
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
    PrivFieldSlotCache *pfc = js_priv_field_cache_rt_ptr(rt);
    PrivFieldSlotCache *e = pfc ? &pfc[idx] : NULL;
    if (likely(e != NULL && e->rt_id == (uintptr_t)rt && e->shape_id == (uintptr_t)sh &&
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
        if (likely(e != NULL)) {
            e->rt_id = (uintptr_t)rt;
            e->shape_id = (uintptr_t)sh;
            e->atom = (uint32_t)prop;
            e->slot = (uint32_t)(pr - p->prop);
        }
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
static inline bool qjs_json_str8_is_clean(const uint8_t *s, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (unlikely(c < 0x20 || c == '"' || c == '\\'))
            return false;
    }
    return true;
}

static inline int qjs_json_buf_ensure8(StringBuffer *b, uint64_t extra)
{
    uint64_t new_len = (uint64_t)(uint32_t)b->len + extra;
    if (unlikely(new_len > (uint64_t)(uint32_t)b->size)) {
        int req = new_len > (uint64_t)JS_STRING_LEN_MAX ? JS_STRING_LEN_MAX + 1 : (int)new_len;
        if (unlikely(string_buffer_realloc(b, req, 0)))
            return -1;
    }
    return 0;
}

static inline int qjs_json_putc8_fast(StringBuffer *b, uint8_t c)
{
    if (likely(!b->is_wide_char && b->len < b->size)) {
        str8(b->str)[b->len++] = c;
        return 0;
    }
    return string_buffer_putc8(b, c);
}

static no_inline int qjs_json_emit_quoted_str8_ex(StringBuffer *b, const uint8_t *s, uint32_t len,
                                                  bool with_comma, bool with_colon)
{
    static const uint8_t hex[17] = "0123456789abcdef";
    uint32_t i = 0;
    while (i < len) {
        uint8_t c = s[i];
        if (unlikely(c < 0x20 || c == '"' || c == '\\'))
            break;
        i++;
    }
    if (likely(i == len && !b->is_wide_char)) {
        uint64_t need = (uint64_t)len + 2u + (uint64_t)with_comma + (uint64_t)with_colon;
        if (unlikely(qjs_json_buf_ensure8(b, need)))
            return -1;
        uint8_t *dst = str8(b->str) + b->len;
        if (with_comma)
            *dst++ = ',';
        *dst++ = '"';
        if (len > 0)
            memcpy(dst, s, len);
        dst[len] = '"';
        if (with_colon)
            dst[len + 1] = ':';
        b->len += (int)need;
        return 0;
    }
    if (with_comma && unlikely(string_buffer_putc8(b, ',')))
        return -1;
    if (unlikely(string_buffer_putc8(b, '"')))
        return -1;
    uint32_t run = 0;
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
    if (unlikely(string_buffer_putc8(b, '"')))
        return -1;
    return with_colon ? string_buffer_putc8(b, ':') : 0;
}

static inline int qjs_json_emit_quoted_str8(StringBuffer *b, const uint8_t *s, uint32_t len)
{
    return qjs_json_emit_quoted_str8_ex(b, s, len, false, false);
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

typedef struct {
    JSObject *obj_proto;        /* first verified clean non-NULL object prototype */
    JSObject *arr_proto;        /* first verified clean non-NULL array prototype */
    const JSShape *clean_shape; /* last verified clean plain-object shape */
    bool clean_shape_fast_keys; /* all slots are enumerable clean 8-bit string atoms */
    int8_t date_proto_ok;       /* 0 = unchecked, 1 = standard Date.prototype, -1 = modified */
    const JSObject *seen[64];
} QJSJsonFastState;

/* Reentrant-safe single-use decline token so declined JSON.stringify calls invoke
 * qjs_json_stringify_fast at most once across native/wrapper/fallback layers. */
#ifdef QJS_UNIFIED_TLS_HEADER
typedef struct QJS_UNIFIED_TLS_MAY_ALIAS {
    JSContext *ctx;
    uint64_t tag_bits;
    const void *ptr;
} QJSJsonDeclineToken;

QJS_UNIFIED_TLS_ASSERT_SLOT(QJSJsonDeclineToken, 1, JSON_DECLINE_TOK,
                            "Unified TLS json_decline_tok layout");
static inline __attribute__((always_inline)) QJSJsonDeclineToken *qjs_json_decline_tok_tls_ptr(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(JSON_DECLINE_TOK, QJSJsonDeclineToken);
}
#else
typedef struct {
    JSContext *ctx;
    uint64_t tag_bits;
    const void *ptr;
} QJSJsonDeclineToken;

QJS_FAST_TLS_ARRAY(QJSJsonDeclineToken, qjs_json_decline_tok, 1, 24)
#endif

static inline void qjs_json_decline_set(JSContext *ctx, JSValueConst obj)
{
    QJSJsonDeclineToken *t = qjs_json_decline_tok_tls_ptr();
    t->ctx = ctx;
    t->tag_bits = (uint64_t)(uint32_t)JS_VALUE_GET_TAG(obj);
    t->ptr = JS_VALUE_HAS_REF_COUNT(obj) ? JS_VALUE_GET_PTR(obj) : NULL;
}

static inline void qjs_json_decline_clear(void)
{
    qjs_json_decline_tok_tls_ptr()->ctx = NULL;
}

static inline bool qjs_json_decline_hit(JSContext *ctx, JSValueConst obj)
{
    QJSJsonDeclineToken *t = qjs_json_decline_tok_tls_ptr();
    if (likely(t->ctx != ctx))
        return false;
    const void *p = JS_VALUE_HAS_REF_COUNT(obj) ? JS_VALUE_GET_PTR(obj) : NULL;
    return t->tag_bits == (uint64_t)(uint32_t)JS_VALUE_GET_TAG(obj) && t->ptr == p;
}

static inline bool qjs_json_decline_consume(JSContext *ctx, JSValueConst obj)
{
    QJSJsonDeclineToken *t = qjs_json_decline_tok_tls_ptr();
    if (likely(t->ctx != ctx))
        return false;
    const void *p = JS_VALUE_HAS_REF_COUNT(obj) ? JS_VALUE_GET_PTR(obj) : NULL;
    bool hit = (t->tag_bits == (uint64_t)(uint32_t)JS_VALUE_GET_TAG(obj) && t->ptr == p);
    t->ctx = NULL;
    return hit;
}

static inline bool qjs_json_date_proto_ok(JSContext *ctx, QJSJsonFastState *st, JSObject *dp)
{
    if (unlikely(!dp || !JS_IsObject(ctx->class_proto[JS_CLASS_DATE]) ||
                 dp != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_DATE])))
        return false;
    if (st->date_proto_ok != 0)
        return st->date_proto_ok > 0;
    if (unlikely(dp->is_exotic)) {
        st->date_proto_ok = -1;
        return false;
    }
    JSProperty *pr = NULL;
    JSShapeProperty *ps;
    JSObject *fn;

    ps = find_own_property(&pr, dp, JS_ATOM_toJSON);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value)))
        goto bad;
    fn = JS_VALUE_GET_OBJ(pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION || fn->u.cfunc.cproto != JS_CFUNC_generic ||
                 fn->u.cfunc.c_function.generic != js_date_toJSON))
        goto bad;

    ps = find_own_property(&pr, dp, JS_ATOM_Symbol_toPrimitive);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value)))
        goto bad;
    fn = JS_VALUE_GET_OBJ(pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION || fn->u.cfunc.cproto != JS_CFUNC_generic ||
                 fn->u.cfunc.c_function.generic != js_date_Symbol_toPrimitive))
        goto bad;

    ps = find_own_property(&pr, dp, JS_ATOM_valueOf);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value)))
        goto bad;
    fn = JS_VALUE_GET_OBJ(pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION || fn->u.cfunc.cproto != JS_CFUNC_generic ||
                 fn->u.cfunc.c_function.generic != js_date_getTime))
        goto bad;

    /* Locate own "toISOString" on Date.prototype without allocating an atom. */
    JSRuntime *rt = ctx->rt;
    JSShape *dsh = dp->shape;
    JSShapeProperty *dprs = get_shape_prop(dsh);
    bool iso_ok = false;
    for (uint32_t i = 0; i < (uint32_t)dsh->prop_count; i++) {
        JSAtom atom = dprs[i].atom;
        if (atom == JS_ATOM_NULL || __JS_AtomIsTaggedInt(atom) ||
            (uint32_t)atom >= (uint32_t)rt->atom_size)
            continue;
        JSAtomStruct *ap = rt->atom_array[atom];
        if (!ap || ap->atom_type != JS_ATOM_TYPE_STRING || ap->is_wide_char || ap->len != 11)
            continue;
        if (memcmp(str8(ap), "toISOString", 11) == 0) {
            if ((dprs[i].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                JS_IsObject(dp->prop[i].u.value)) {
                fn = JS_VALUE_GET_OBJ(dp->prop[i].u.value);
                if (fn->class_id == JS_CLASS_C_FUNCTION &&
                    fn->u.cfunc.cproto == JS_CFUNC_generic_magic &&
                    fn->u.cfunc.c_function.generic_magic == get_date_string &&
                    fn->u.cfunc.magic == 0x23) {
                    iso_ok = true;
                }
            }
            break;
        }
    }
    if (unlikely(!iso_ok))
        goto bad;
    st->date_proto_ok = 1;
    return true;
bad:
    st->date_proto_ok = -1;
    return false;
}

/* Direct ISO-8601 emission for unmodified Date instances (matches Date.prototype.toJSON). */
static no_inline int qjs_json_emit_date_fast(JSContext *ctx, StringBuffer *b, JSValueConst val,
                                             JSObject *p, QJSJsonFastState *st)
{
    if (unlikely(p->is_exotic || p->shape->prop_count != 0 ||
                 !qjs_json_date_proto_ok(ctx, st, p->shape->proto)))
        return 0;
    double fields[9];
    int res = get_date_fields(ctx, val, fields, 0, 0);
    if (unlikely(res < 0))
        return 0;
    if (!res)
        return string_buffer_write8(b, (const uint8_t *)"null", 4) ? -1 : 1;

    int y = (int)fields[0];
    int mon = (int)fields[1] + 1;
    int d = (int)fields[2];
    int h = (int)fields[3];
    int m = (int)fields[4];
    int s = (int)fields[5];
    int ms = (int)fields[6];
    uint8_t buf[32];
    uint8_t *q = buf;
    *q++ = '"';
    if (likely(y >= 0 && y <= 9999)) {
        *q++ = (uint8_t)('0' + (y / 1000) % 10);
        *q++ = (uint8_t)('0' + (y / 100) % 10);
        *q++ = (uint8_t)('0' + (y / 10) % 10);
        *q++ = (uint8_t)('0' + y % 10);
    } else {
        int ay = y < 0 ? -y : y;
        *q++ = y < 0 ? '-' : '+';
        *q++ = (uint8_t)('0' + (ay / 100000) % 10);
        *q++ = (uint8_t)('0' + (ay / 10000) % 10);
        *q++ = (uint8_t)('0' + (ay / 1000) % 10);
        *q++ = (uint8_t)('0' + (ay / 100) % 10);
        *q++ = (uint8_t)('0' + (ay / 10) % 10);
        *q++ = (uint8_t)('0' + ay % 10);
    }
    *q++ = '-';
    *q++ = (uint8_t)('0' + mon / 10);
    *q++ = (uint8_t)('0' + mon % 10);
    *q++ = '-';
    *q++ = (uint8_t)('0' + d / 10);
    *q++ = (uint8_t)('0' + d % 10);
    *q++ = 'T';
    *q++ = (uint8_t)('0' + h / 10);
    *q++ = (uint8_t)('0' + h % 10);
    *q++ = ':';
    *q++ = (uint8_t)('0' + m / 10);
    *q++ = (uint8_t)('0' + m % 10);
    *q++ = ':';
    *q++ = (uint8_t)('0' + s / 10);
    *q++ = (uint8_t)('0' + s % 10);
    *q++ = '.';
    *q++ = (uint8_t)('0' + (ms / 100) % 10);
    *q++ = (uint8_t)('0' + (ms / 10) % 10);
    *q++ = (uint8_t)('0' + ms % 10);
    *q++ = 'Z';
    *q++ = '"';
    int n = (int)(q - buf);
    if (likely(!b->is_wide_char)) {
        if (unlikely(qjs_json_buf_ensure8(b, (uint64_t)n)))
            return -1;
        memcpy(str8(b->str) + b->len, buf, (size_t)n);
        b->len += n;
        return 1;
    }
    return string_buffer_write8(b, buf, n) ? -1 : 1;
}

static inline bool qjs_json_proto_clean_cached(QJSJsonFastState *st, JSObject *proto, bool is_array)
{
    if (!proto)
        return true;
    JSObject **slot = is_array ? &st->arr_proto : &st->obj_proto;
    if (likely(*slot == proto))
        return true;
    if (unlikely(!qjs_json_proto_clean(proto)))
        return false;
    if (!*slot)
        *slot = proto;
    return true;
}

/* Returns: 1 = emitted, 0 = decline (0 JS side effects), -1 = OOM/error. */
static no_inline int qjs_json_emit_val(JSContext *ctx, StringBuffer *b, JSValueConst val,
                                       QJSJsonFastState *st, int depth)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(depth >= 64 || js_check_stack_overflow(rt, 0)))
        return 0;
    switch (JS_VALUE_GET_NORM_TAG(val)) {
    case JS_TAG_INT: {
        if (likely(!b->is_wide_char &&
                   (uint64_t)(uint32_t)b->len + 12u <= (uint64_t)JS_STRING_LEN_MAX)) {
            if (unlikely(qjs_json_buf_ensure8(b, 12u)))
                return -1;
            b->len += (int)i32toa((char *)(str8(b->str) + b->len), JS_VALUE_GET_INT(val));
            return 1;
        }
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
            if (unlikely(st->seen[k] == p))
                return 0;
        }
        if (qjs_json_is_dense_fast_array(p)) {
            if (unlikely(!qjs_json_proto_clean_cached(st, p->shape->proto, true)))
                return 0;
            st->seen[depth] = p;
            if (unlikely(qjs_json_putc8_fast(b, '[')))
                return -1;
            uint32_t count = p->u.array.count;
            for (uint32_t i = 0; i < count; i++) {
                JSValue elem = p->u.array.u.values[i];
                uint32_t etag = JS_VALUE_GET_NORM_TAG(elem);
                if (likely(!b->is_wide_char)) {
                    if (etag == JS_TAG_STRING) {
                        JSString *sp = JS_VALUE_GET_STRING(elem);
                        if (likely(!sp->is_wide_char &&
                                   qjs_json_str8_is_clean(str8(sp), sp->len))) {
                            uint32_t slen = sp->len;
                            uint64_t need = (uint64_t)(i > 0) + (uint64_t)slen + 2u;
                            if (unlikely(qjs_json_buf_ensure8(b, need)))
                                return -1;
                            uint8_t *dst = str8(b->str) + b->len;
                            if (i > 0)
                                *dst++ = ',';
                            *dst++ = '"';
                            if (slen > 0)
                                memcpy(dst, str8(sp), slen);
                            dst[slen] = '"';
                            b->len += (int)need;
                            continue;
                        }
                    } else if (etag == JS_TAG_INT &&
                               (uint64_t)(uint32_t)b->len + 13u <= (uint64_t)JS_STRING_LEN_MAX) {
                        if (unlikely(qjs_json_buf_ensure8(b, 13u)))
                            return -1;
                        uint8_t *dst = str8(b->str) + b->len;
                        uint8_t *p0 = dst;
                        if (i > 0)
                            *dst++ = ',';
                        dst += i32toa((char *)dst, JS_VALUE_GET_INT(elem));
                        b->len += (int)(dst - p0);
                        continue;
                    }
                }
                if (i > 0 && unlikely(qjs_json_putc8_fast(b, ',')))
                    return -1;
                if (etag == JS_TAG_UNDEFINED || etag == JS_TAG_SYMBOL) {
                    if (unlikely(string_buffer_write8(b, (const uint8_t *)"null", 4)))
                        return -1;
                } else if (etag == JS_TAG_OBJECT && JS_IsFunction(ctx, elem)) {
                    if (!qjs_json_func_has_no_tojson(JS_VALUE_GET_OBJ(elem)))
                        return 0;
                    if (unlikely(string_buffer_write8(b, (const uint8_t *)"null", 4)))
                        return -1;
                } else {
                    int r = qjs_json_emit_val(ctx, b, elem, st, depth + 1);
                    if (r <= 0)
                        return r;
                }
            }
            return qjs_json_putc8_fast(b, ']') ? -1 : 1;
        }
        if (p->class_id == JS_CLASS_OBJECT && !p->is_exotic && (p->shape->is_hashed & 1)) {
            JSShape *sh = p->shape;
            bool fast_keys;
            if (likely(sh == st->clean_shape)) {
                fast_keys = st->clean_shape_fast_keys;
            } else {
                if (unlikely(!qjs_json_proto_clean_cached(st, sh->proto, false)))
                    return 0;
                JSShapeProperty *prs = get_shape_prop(sh);
                uint32_t pc = (uint32_t)sh->prop_count;
                fast_keys = true;
                for (uint32_t i = 0; i < pc; i++) {
                    JSAtom atom = prs[i].atom;
                    if (unlikely(atom == JS_ATOM_toJSON))
                        return 0;
                    if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE)) {
                        fast_keys = false;
                        continue;
                    }
                    if (!qjs_atom_is_string_key(rt, atom)) {
                        fast_keys = false;
                        continue;
                    }
                    if (unlikely((prs[i].flags & JS_PROP_TMASK) != 0 ||
                                 qjs_atom_may_be_array_index(rt, atom)))
                        return 0;
                    JSAtomStruct *ap = rt->atom_array[atom];
                    if (unlikely(ap->is_wide_char || !qjs_json_str8_is_clean(str8(ap), ap->len)))
                        fast_keys = false;
                }
                st->clean_shape = sh;
                st->clean_shape_fast_keys = fast_keys;
            }
            st->seen[depth] = p;
            if (unlikely(qjs_json_putc8_fast(b, '{')))
                return -1;
            JSShapeProperty *prs = get_shape_prop(sh);
            uint32_t pc = (uint32_t)sh->prop_count;
            bool has = false;
            for (uint32_t i = 0; i < pc; i++) {
                JSAtom atom = prs[i].atom;
                if (!fast_keys) {
                    if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
                        continue;
                    if (!qjs_atom_is_string_key(rt, atom))
                        continue;
                }
                JSValue v = p->prop[i].u.value;
                uint32_t vtag = JS_VALUE_GET_NORM_TAG(v);
                if (unlikely(vtag == JS_TAG_UNDEFINED || vtag == JS_TAG_SYMBOL))
                    continue;
                if (unlikely(vtag == JS_TAG_OBJECT && JS_IsFunction(ctx, v))) {
                    if (!qjs_json_func_has_no_tojson(JS_VALUE_GET_OBJ(v)))
                        return 0;
                    continue;
                }
                JSAtomStruct *ap = rt->atom_array[atom];
                if (likely(fast_keys && !b->is_wide_char)) {
                    uint32_t klen = ap->len;
                    const uint8_t *ks = str8(ap);
                    if (vtag == JS_TAG_STRING) {
                        JSString *sp = JS_VALUE_GET_STRING(v);
                        if (likely(!sp->is_wide_char &&
                                   qjs_json_str8_is_clean(str8(sp), sp->len))) {
                            uint32_t vlen = sp->len;
                            uint64_t need = (uint64_t)has + (uint64_t)klen + (uint64_t)vlen + 5u;
                            if (unlikely(qjs_json_buf_ensure8(b, need)))
                                return -1;
                            uint8_t *dst = str8(b->str) + b->len;
                            if (has)
                                *dst++ = ',';
                            *dst++ = '"';
                            if (klen > 0)
                                memcpy(dst, ks, klen);
                            dst += klen;
                            dst[0] = '"';
                            dst[1] = ':';
                            dst[2] = '"';
                            dst += 3;
                            if (vlen > 0)
                                memcpy(dst, str8(sp), vlen);
                            dst[vlen] = '"';
                            b->len += (int)need;
                            has = true;
                            continue;
                        }
                    } else if (vtag == JS_TAG_INT) {
                        uint64_t max_need = (uint64_t)has + (uint64_t)klen + 15u;
                        if (likely((uint64_t)(uint32_t)b->len + max_need <=
                                   (uint64_t)JS_STRING_LEN_MAX)) {
                            if (unlikely(qjs_json_buf_ensure8(b, max_need)))
                                return -1;
                            uint8_t *dst = str8(b->str) + b->len;
                            uint8_t *p0 = dst;
                            if (has)
                                *dst++ = ',';
                            *dst++ = '"';
                            if (klen > 0)
                                memcpy(dst, ks, klen);
                            dst += klen;
                            dst[0] = '"';
                            dst[1] = ':';
                            dst += 2;
                            dst += i32toa((char *)dst, JS_VALUE_GET_INT(v));
                            b->len += (int)(dst - p0);
                            has = true;
                            continue;
                        }
                    } else if (vtag == JS_TAG_BOOL || vtag == JS_TAG_NULL) {
                        const char *lit = vtag == JS_TAG_NULL
                                              ? "null"
                                              : (JS_VALUE_GET_BOOL(v) ? "true" : "false");
                        uint32_t llen = (vtag == JS_TAG_BOOL && !JS_VALUE_GET_BOOL(v)) ? 5u : 4u;
                        uint64_t need = (uint64_t)has + (uint64_t)klen + 3u + (uint64_t)llen;
                        if (unlikely(qjs_json_buf_ensure8(b, need)))
                            return -1;
                        uint8_t *dst = str8(b->str) + b->len;
                        if (has)
                            *dst++ = ',';
                        *dst++ = '"';
                        if (klen > 0)
                            memcpy(dst, ks, klen);
                        dst += klen;
                        dst[0] = '"';
                        dst[1] = ':';
                        memcpy(dst + 2, lit, llen);
                        b->len += (int)need;
                        has = true;
                        continue;
                    }
                    uint64_t kneed = (uint64_t)has + (uint64_t)klen + 3u;
                    if (unlikely(qjs_json_buf_ensure8(b, kneed)))
                        return -1;
                    uint8_t *dst = str8(b->str) + b->len;
                    if (has)
                        *dst++ = ',';
                    *dst++ = '"';
                    if (klen > 0)
                        memcpy(dst, ks, klen);
                    dst[klen] = '"';
                    dst[klen + 1] = ':';
                    b->len += (int)kneed;
                } else if (likely(!ap->is_wide_char)) {
                    if (unlikely(qjs_json_emit_quoted_str8_ex(b, str8(ap), ap->len, has, true)))
                        return -1;
                } else {
                    if (has && unlikely(string_buffer_putc8(b, ',')))
                        return -1;
                    JSValue qk = JS_ToQuotedString(ctx, JS_MKPTR(JS_TAG_STRING, ap));
                    if (unlikely(JS_IsException(qk)))
                        return -1;
                    if (unlikely(string_buffer_concat_value_free(b, qk)))
                        return -1;
                    if (unlikely(string_buffer_putc8(b, ':')))
                        return -1;
                }
                int r = qjs_json_emit_val(ctx, b, v, st, depth + 1);
                if (r <= 0)
                    return r;
                has = true;
            }
            return qjs_json_putc8_fast(b, '}') ? -1 : 1;
        }
        if (p->class_id == JS_CLASS_DATE)
            return qjs_json_emit_date_fast(ctx, b, val, p, st);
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
    int init_cap = 256;
    if (tag == JS_TAG_UNDEFINED || tag == JS_TAG_SYMBOL) {
        *out = JS_UNDEFINED;
        return 1;
    }
    if (tag == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        if (p->class_id == JS_CLASS_OBJECT && !p->is_exotic && (p->shape->is_hashed & 1)) {
            if (ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit &&
                p->shape->prop_count >= 5)
                init_cap = 1536;
        } else if (qjs_json_is_dense_fast_array(p)) {
            if (ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit &&
                p->u.array.count >= 5)
                init_cap = 1024;
        } else if (p->class_id == JS_CLASS_DATE && !p->is_exotic && p->shape->prop_count == 0) {
            init_cap = 64;
        } else {
            return 0;
        }
    } else if (tag != JS_TAG_INT && tag != JS_TAG_FLOAT64 && tag != JS_TAG_BOOL &&
               tag != JS_TAG_NULL && tag != JS_TAG_STRING && tag != JS_TAG_STRING_ROPE) {
        return 0;
    }
    StringBuffer b_s;
    QJSJsonFastState st;
    st.obj_proto = NULL;
    st.arr_proto = NULL;
    st.clean_shape = NULL;
    st.clean_shape_fast_keys = false;
    st.date_proto_ok = 0;
    if (unlikely(string_buffer_init(ctx, &b_s, init_cap))) {
        if (init_cap <= 256)
            return -1;
        JS_FreeValue(ctx, JS_GetException(ctx));
        if (unlikely(string_buffer_init(ctx, &b_s, 256)))
            return -1;
    }
    int r = qjs_json_emit_val(ctx, &b_s, obj, &st, 0);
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
static inline bool qjs_to_clamped_pos_fast(JSValueConst v, int len, int default_pos, int *out_pos,
                                           bool is_last_index_of, int max_pos)
{
    uint32_t t = JS_VALUE_GET_TAG(v);
    if (likely(t == JS_TAG_UNDEFINED)) {
        *out_pos = default_pos;
        return true;
    }
    if (likely(t == JS_TAG_INT)) {
        int n = JS_VALUE_GET_INT(v);
        int hi = is_last_index_of ? max_pos : len;
        *out_pos = n < 0 ? 0 : (n > hi ? hi : n);
        return true;
    }
    if (t == JS_TAG_FLOAT64) {
        double d = JS_VALUE_GET_FLOAT64(v);
        if (is_last_index_of) {
            if (isnan(d) || d >= (double)max_pos)
                *out_pos = max_pos;
            else if (d <= 0.0)
                *out_pos = 0;
            else
                *out_pos = (int)d;
            return true;
        }
        if (isnan(d) || d <= 0.0)
            *out_pos = 0;
        else if (d >= (double)len)
            *out_pos = len;
        else
            *out_pos = (int)d;
        return true;
    }
    return false;
}

static inline int qjs_str_find_16_8(const uint16_t *s, int len, const uint8_t *s1, int v_len,
                                    int pos)
{
    uint16_t c0 = s1[0];
    int stop = len - v_len;
    if (v_len == 1) {
        for (int i = pos; i <= stop; i++) {
            if (s[i] == c0)
                return i;
        }
        return -1;
    }
    for (int i = pos; i <= stop; i++) {
        if (s[i] == c0) {
            int j = 1;
            while (j < v_len && s[i + j] == s1[j])
                j++;
            if (j == v_len)
                return i;
        }
    }
    return -1;
}

static inline int qjs_str_find_16_16(const uint16_t *s, int len, const uint16_t *s1, int v_len,
                                     int pos)
{
    uint16_t c0 = s1[0];
    int stop = len - v_len;
    if (v_len == 1) {
        for (int i = pos; i <= stop; i++) {
            if (s[i] == c0)
                return i;
        }
        return -1;
    }
    size_t tail_bytes = (size_t)(v_len - 1) * sizeof(uint16_t);
    for (int i = pos; i <= stop; i++) {
        if (s[i] == c0 && memcmp(s + i + 1, s1 + 1, tail_bytes) == 0)
            return i;
    }
    return -1;
}

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define QJS_SWAR_ZERO_HI_MASK(x)                                                                   \
    (~((((x) & UINT64_C(0x7F7F7F7F7F7F7F7F)) + UINT64_C(0x7F7F7F7F7F7F7F7F)) | (x) |               \
       UINT64_C(0x7F7F7F7F7F7F7F7F)))
#endif

static JSValue qjs_string_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv, int lastIndexOf)
{
    (void)ctx;
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)) {
        JSString *p = JS_VALUE_GET_STRING(this_val);
        JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
        int len = (int)p->len;
        int v_len = (int)p1->len;
        int max_pos = len - v_len;
        int pos = lastIndexOf ? max_pos : 0;
        if (likely(argc == 1 || JS_VALUE_GET_TAG(argv[1]) == JS_TAG_UNDEFINED ||
                   qjs_to_clamped_pos_fast(argv[1], len, pos, &pos, lastIndexOf != 0, max_pos))) {
            if (!lastIndexOf) {
                if (v_len == 0)
                    return js_int32(pos);
                if (pos > max_pos)
                    return js_int32(-1);
                if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                    const uint8_t *s = str8(p);
                    const uint8_t *s1 = str8(p1);
                    uint8_t c0 = s1[0];
                    const uint8_t *cur = s + pos;
                    const uint8_t *end = s + max_pos + 1;
                    while (cur < end) {
                        const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                        if (!hit)
                            return js_int32(-1);
                        if (v_len == 1 || memcmp(hit + 1, s1 + 1, (size_t)(v_len - 1)) == 0)
                            return js_int32((int)(hit - s));
                        cur = hit + 1;
                    }
                    return js_int32(-1);
                }
                if (p->is_wide_char) {
                    if (!p1->is_wide_char)
                        return js_int32(qjs_str_find_16_8(str16(p), len, str8(p1), v_len, pos));
                    return js_int32(qjs_str_find_16_16(str16(p), len, str16(p1), v_len, pos));
                }
                /* 8-bit haystack, 16-bit needle */
                const uint16_t *s1 = str16(p1);
                for (int j = 0; j < v_len; j++) {
                    if (s1[j] > 0xff)
                        return js_int32(-1);
                }
                const uint8_t *s = str8(p);
                uint8_t c0 = (uint8_t)s1[0];
                const uint8_t *cur = s + pos;
                const uint8_t *end = s + max_pos + 1;
                while (cur < end) {
                    const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                    if (!hit)
                        return js_int32(-1);
                    int j = 1;
                    while (j < v_len && hit[j] == (uint8_t)s1[j])
                        j++;
                    if (j == v_len)
                        return js_int32((int)(hit - s));
                    cur = hit + 1;
                }
                return js_int32(-1);
            } else {
                if (v_len > len)
                    return js_int32(-1);
                if (v_len == 0)
                    return js_int32(pos);
                if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                    const uint8_t *s = str8(p);
                    const uint8_t *s1 = str8(p1);
                    uint8_t c0 = s1[0];
                    int i = pos;
                    if (v_len == 1) {
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
                        uint64_t bc0 = UINT64_C(0x0101010101010101) * c0;
                        while (i >= 7) {
                            int base = i - 7;
                            uint64_t w0;
                            memcpy(&w0, s + base, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK(w0 ^ bc0);
                            if (m)
                                return js_int32(base + ((63 - __builtin_clzll(m)) >> 3));
                            i -= 8;
                        }
                        if (i >= 0 && len >= 8) {
                            uint64_t w0;
                            memcpy(&w0, s, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK(w0 ^ bc0) &
                                         ((UINT64_C(1) << ((i + 1) << 3)) - 1u);
                            return m ? js_int32((63 - __builtin_clzll(m)) >> 3) : js_int32(-1);
                        }
#endif
                        for (; i >= 0; i--) {
                            if (s[i] == c0)
                                return js_int32(i);
                        }
                        return js_int32(-1);
                    }
                    uint8_t clast = s1[v_len - 1];
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
                    if (i >= 7) {
                        uint64_t bc0 = UINT64_C(0x0101010101010101) * c0;
                        uint64_t bcl = UINT64_C(0x0101010101010101) * clast;
                        while (i >= 7) {
                            int base = i - 7;
                            uint64_t w0, wl;
                            memcpy(&w0, s + base, 8);
                            memcpy(&wl, s + base + v_len - 1, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK((w0 ^ bc0) | (wl ^ bcl));
                            while (m) {
                                int k = (63 - __builtin_clzll(m)) >> 3;
                                if (v_len <= 2 ||
                                    memcmp(s + base + k + 1, s1 + 1, (size_t)(v_len - 2)) == 0)
                                    return js_int32(base + k);
                                m ^= (UINT64_C(0x80) << (k << 3));
                            }
                            i -= 8;
                        }
                        if (i >= 0) {
                            uint64_t w0, wl;
                            memcpy(&w0, s, 8);
                            memcpy(&wl, s + v_len - 1, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK((w0 ^ bc0) | (wl ^ bcl)) &
                                         ((UINT64_C(1) << ((i + 1) << 3)) - 1u);
                            while (m) {
                                int k = (63 - __builtin_clzll(m)) >> 3;
                                if (v_len <= 2 ||
                                    memcmp(s + k + 1, s1 + 1, (size_t)(v_len - 2)) == 0)
                                    return js_int32(k);
                                m ^= (UINT64_C(0x80) << (k << 3));
                            }
                            return js_int32(-1);
                        }
                        return js_int32(-1);
                    }
#endif
                    for (; i >= 0; i--) {
                        if (s[i + v_len - 1] == clast && s[i] == c0 &&
                            (v_len <= 2 || memcmp(s + i + 1, s1 + 1, (size_t)(v_len - 2)) == 0))
                            return js_int32(i);
                    }
                    return js_int32(-1);
                }
                if (p->is_wide_char) {
                    const uint16_t *s = str16(p);
                    if (!p1->is_wide_char) {
                        const uint8_t *s1 = str8(p1);
                        uint16_t c0 = s1[0];
                        for (int i = pos; i >= 0; i--) {
                            if (s[i] == c0) {
                                int j = 1;
                                while (j < v_len && s[i + j] == s1[j])
                                    j++;
                                if (j == v_len)
                                    return js_int32(i);
                            }
                        }
                        return js_int32(-1);
                    } else {
                        const uint16_t *s1 = str16(p1);
                        uint16_t c0 = s1[0];
                        size_t tail_bytes = (size_t)(v_len - 1) * sizeof(uint16_t);
                        for (int i = pos; i >= 0; i--) {
                            if (s[i] == c0 &&
                                (v_len == 1 || memcmp(s + i + 1, s1 + 1, tail_bytes) == 0))
                                return js_int32(i);
                        }
                        return js_int32(-1);
                    }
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
        JSString *p = JS_VALUE_GET_STRING(this_val);
        JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
        int len = (int)p->len;
        int v_len = (int)p1->len;
        int pos = 0;
        if (likely(qjs_to_clamped_pos_fast(a1, len, (magic == 2) ? len : 0, &pos, false, len))) {
            if (v_len == 0)
                return JS_TRUE;
            if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                const uint8_t *s = str8(p);
                const uint8_t *s1 = str8(p1);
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
            if (p->is_wide_char) {
                const uint16_t *s = str16(p);
                if (magic == 0) {
                    if (pos > len - v_len)
                        return JS_FALSE;
                    int r = !p1->is_wide_char ? qjs_str_find_16_8(s, len, str8(p1), v_len, pos)
                                              : qjs_str_find_16_16(s, len, str16(p1), v_len, pos);
                    return js_bool(r >= 0);
                }
                int start = (magic == 1) ? pos : (pos - v_len);
                if (start < 0 || start > len - v_len)
                    return JS_FALSE;
                if (!p1->is_wide_char) {
                    const uint8_t *s1 = str8(p1);
                    for (int j = 0; j < v_len; j++) {
                        if (s[start + j] != s1[j])
                            return JS_FALSE;
                    }
                    return JS_TRUE;
                }
                return js_bool(memcmp(s + start, str16(p1), (size_t)v_len * sizeof(uint16_t)) == 0);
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

/* Non-consuming ASCII case helpers for native fast-cfunc dispatchers:
 * qjs_string_ascii_case_scan8 returns:
 *   len        -> already in target ASCII case (caller returns js_dup without C-frame setup)
 *   < len      -> index of first ASCII letter needing conversion (stops immediately)
 *   UINT32_MAX -> non-ASCII byte >= 0x80 found before any change (fallback to Unicode path) */
static inline uint32_t qjs_string_ascii_case_scan8(const uint8_t *src, uint32_t len, int to_lower)
{
    uint8_t lo = to_lower ? 'A' : 'a';
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = src[i];
        if (unlikely(c >= 0x80))
            return UINT32_MAX;
        if ((uint8_t)(c - lo) <= (uint8_t)('Z' - 'A'))
            return i;
    }
    return len;
}

static inline __maybe_unused JSValue qjs_string_ascii_case_alloc8(JSContext *ctx, JSString *p,
                                                                  int to_lower,
                                                                  uint32_t first_change)
{
    uint32_t len = p->len;
    const uint8_t *src = str8(p);
    uint8_t lo = to_lower ? 'A' : 'a';
    JSString *out = js_alloc_string(ctx, (int)len, 0);
    if (unlikely(!out))
        return JS_EXCEPTION;
    uint8_t *dst = str8(out);
    if (first_change > 0)
        memcpy(dst, src, first_change);
    for (uint32_t i = first_change; i < len; i++) {
        uint8_t c = src[i];
        if (unlikely(c >= 0x80)) {
            JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, out));
            return JS_UNDEFINED;
        }
        dst[i] = ((uint8_t)(c - lo) <= (uint8_t)('Z' - 'A')) ? (uint8_t)(c ^ 0x20) : c;
    }
    dst[len] = '\0';
    return JS_MKPTR(JS_TAG_STRING, out);
}

/* ============================================================================
 * Wave F6: Object.keys/values/entries direct shape builder, standard-array
 * OP_for_of_start + JS_IteratorClose fast paths, builtin constructor fast paths,
 * and exact-int64 Number.prototype.toString.
 * ============================================================================ */

/* F6.1: Direct shape-backed builder for Object.keys / Object.values / Object.entries
 * on ordinary non-exotic objects without array-index keys (and without accessors for
 * values/entries). Returns JS_UNINITIALIZED on decline. */
static no_inline JSValue qjs_object_keys_fast(JSContext *ctx, JSValueConst obj1, int flags,
                                              int kind)
{
    JSRuntime *rt = ctx->rt;
    JSObject *p, *ro;
    JSShape *sh;
    JSShapeProperty *prs;
    uint32_t prop_count, enum_count = 0, i, j = 0;
    bool need_val;
    JSValue r;

    if (unlikely(flags != (JS_GPN_ENUM_ONLY | JS_GPN_STRING_MASK)))
        return JS_UNINITIALIZED;
    if (unlikely(JS_VALUE_GET_TAG(obj1) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    p = JS_VALUE_GET_OBJ(obj1);
    if (unlikely(p->is_exotic || p->fast_array))
        return JS_UNINITIALIZED;

    sh = p->shape;
    prop_count = (uint32_t)sh->prop_count;
    prs = get_shape_prop(sh);
    need_val = (kind != JS_ITERATOR_KIND_KEY);
    for (i = 0; i < prop_count; i++) {
        JSAtom atom = prs[i].atom;
        if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
            continue;
        if (!qjs_atom_is_string_key(rt, atom))
            continue;
        if (unlikely(qjs_atom_may_be_array_index(rt, atom)))
            return JS_UNINITIALIZED;
        if (need_val && unlikely((prs[i].flags & JS_PROP_TMASK) != JS_PROP_NORMAL))
            return JS_UNINITIALIZED;
        enum_count++;
    }

#if defined(QJS_TJIT_ARCH_OK)
    r = tjit_alloc_std_fast_array(ctx, 0, (int32_t)(enum_count < 8u ? 8u : enum_count));
    if (unlikely(JS_IsException(r)))
        return JS_EXCEPTION;
    if (enum_count == 0)
        return r;
    ro = JS_VALUE_GET_OBJ(r);
#else
    r = JS_NewArray(ctx);
    if (unlikely(JS_IsException(r)))
        return JS_EXCEPTION;
    if (enum_count == 0)
        return r;

    ro = JS_VALUE_GET_OBJ(r);
    if (unlikely(expand_fast_array(ctx, ro, enum_count) < 0)) {
        JS_FreeValue(ctx, r);
        return JS_EXCEPTION;
    }
    ro->u.array.count = 0;
#endif

    for (i = 0; i < prop_count; i++) {
        JSAtom atom = prs[i].atom;
        JSValue elem;
        if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
            continue;
        if (!qjs_atom_is_string_key(rt, atom))
            continue;
        if (kind == JS_ITERATOR_KIND_KEY) {
            elem = JS_AtomToString(ctx, atom);
            if (unlikely(JS_IsException(elem))) {
                JS_FreeValue(ctx, r);
                return JS_EXCEPTION;
            }
        } else if (kind == JS_ITERATOR_KIND_VALUE) {
            elem = js_dup(p->prop[i].u.value);
        } else {
            JSValue pair[2];
            pair[0] = JS_AtomToString(ctx, atom);
            if (unlikely(JS_IsException(pair[0]))) {
                JS_FreeValue(ctx, r);
                return JS_EXCEPTION;
            }
            pair[1] = js_dup(p->prop[i].u.value);
            elem = JS_NewArrayFrom(ctx, 2, pair);
            if (unlikely(JS_IsException(elem))) {
                JS_FreeValue(ctx, r);
                return JS_EXCEPTION;
            }
        }
        ro->u.array.u.values[j++] = elem;
        ro->u.array.count = j;
    }
    ro->prop[0].u.value = js_int32((int32_t)j);
    return r;
}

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

/* Cut B: O(1) Object.prototype.hasOwnProperty fast path for ordinary objects + string keys. */
static no_inline JSValue qjs_object_has_own_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                                 JSValueConst *argv)
{
    if (unlikely(argc < 1 || JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(argv[0]) != JS_TAG_STRING))
        return JS_UNINITIALIZED;
    JSObject *p = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(p->is_exotic))
        return JS_UNINITIALIZED;
    JSString *str = JS_VALUE_GET_STRING(argv[0]);
    bool may_num = false;
    JSAtom atom = js_find_existing_string_atom(ctx->rt, str, &may_num);
    if (atom == JS_ATOM_NULL) {
        if (!may_num)
            return JS_FALSE;
        return JS_UNINITIALIZED;
    }
    JSProperty *pr = NULL;
    return js_bool(p->shape->prop_count != 0 && find_own_property(&pr, p, atom) != NULL);
}

/* F6.4b: Fast empty Map/Set/WeakMap/WeakSet constructor delegating object creation
 * to js_create_from_ctor so new_target.prototype and JS_SetClassProto semantics match
 * upstream identically while skipping iterable handling when no iterable is given. */
static no_inline JSValue qjs_map_new_empty_fast(JSContext *ctx, JSValueConst new_target,
                                                int class_id, bool is_weak)
{
    JSValue obj = js_create_from_ctor(ctx, new_target, class_id);
    JSMapState *s;

    if (unlikely(JS_IsException(obj)))
        return JS_EXCEPTION;
    s = (JSMapState *)js_mallocz(ctx, sizeof(*s));
    if (unlikely(!s)) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    init_list_head(&s->records);
    s->is_weak = is_weak;
    JS_SetOpaqueInternal(obj, s);
    s->hash_size = 2;
    s->hash_table = s->inline_buckets;
    init_list_head(&s->inline_buckets[0]);
    init_list_head(&s->inline_buckets[1]);
    s->record_count_threshold = 4;
    return obj;
}

/* F6.4c: Exact int64 float64 radix formatting for Number.prototype.toString(radix).
 * Every exact integer double in [-(2^53 - 1), 2^53 - 1] formats identically to
 * i64toa_radix for all radices 2..36 (including -0.0 -> "0", never scientific notation). */
static JSValue qjs_number_to_string_int64_fast(JSContext *ctx, double d, int base)
{
    if (likely(isfinite(d) && d >= -9007199254740991.0 && d <= 9007199254740991.0)) {
        int64_t iv = (int64_t)d;
        if (likely((double)iv == d)) {
            char buf1[70];
            int len = (int)i64toa_radix(buf1, iv, base);
            return js_new_string8_len(ctx, buf1, len);
        }
    }
    return JS_UNDEFINED;
}

/* ============================================================================
 * Wave F8: Hot String/Array/Object builtin fast paths
 *   - F8.2: String.prototype.trim/trimStart/trimEnd & String.prototype.replace(str, str)
 *   - F8.3: Array.prototype.join, indexOf/includes, slice
 *   - F8.4: Object.fromEntries(entries)
 * ============================================================================ */

static inline bool qjs_is_ascii_space(uint8_t c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

/* F8.2a: Zero-alloc 8-bit ASCII fast path for String.prototype.trim/trimStart/trimEnd.
 * Declines with JS_UNDEFINED if any boundary byte is >= 0x80 (e.g. U+00A0 NBSP). */
static JSValue qjs_string_trim_fast(JSContext *ctx, JSValueConst this_val, int magic)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING)) {
        JSString *p = JS_VALUE_GET_STRING(this_val);
        if (likely(!p->is_wide_char)) {
            const uint8_t *s = str8(p);
            int len = (int)p->len;
            int a = 0;
            int b = len;
            if (magic & 1) {
                while (a < len && qjs_is_ascii_space(s[a]))
                    a++;
                if (unlikely(a < len && s[a] >= 0x80))
                    return JS_UNDEFINED;
            }
            if (magic & 2) {
                while (b > a && qjs_is_ascii_space(s[b - 1]))
                    b--;
                if (unlikely(b > a && s[b - 1] >= 0x80))
                    return JS_UNDEFINED;
            }
            if (a == 0 && b == len)
                return js_dup(this_val);
            if (a == b)
                return js_empty_string(ctx->rt);
            int n = b - a;
            if (n == 1)
                return js_new_string_char(ctx, s[a]);
            if (likely(n <= JS_STRING_SLICE_LEN_MAX))
                return js_new_string8_len(ctx, (const char *)(s + a), n);
            return js_sub_string(ctx, p, a, b);
        }
    }
    return JS_UNDEFINED;
}

/* F8.2b: Direct 8-bit literal fast path for String.prototype.replace(str, str)
 * when replaceStr contains no '$' substitution marker. Returns JS_UNDEFINED on decline. */
static no_inline JSValue qjs_string_replace_str_fast(JSContext *ctx, JSValueConst this_val,
                                                     int argc, JSValueConst *argv,
                                                     int is_replaceAll)
{
    if (likely(!is_replaceAll && argc >= 2 && JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING &&
               JS_VALUE_GET_TAG(argv[1]) == JS_TAG_STRING)) {
        JSString *sp = JS_VALUE_GET_STRING(this_val);
        JSString *searchp = JS_VALUE_GET_STRING(argv[0]);
        JSString *repp = JS_VALUE_GET_STRING(argv[1]);
        if (likely(!sp->is_wide_char && !searchp->is_wide_char && !repp->is_wide_char)) {
            const uint8_t *rs = str8(repp);
            uint32_t rlen = repp->len;
            if (rlen > 0 && unlikely(memchr(rs, '$', rlen) != NULL))
                return JS_UNDEFINED;
            const uint8_t *s = str8(sp);
            uint32_t len = sp->len;
            const uint8_t *ss = str8(searchp);
            uint32_t slen = searchp->len;
            int64_t pos = -1;
            if (slen == 0) {
                pos = 0;
            } else if (slen <= len) {
                uint8_t c0 = ss[0];
                const uint8_t *cur = s;
                const uint8_t *end = s + (len - slen) + 1;
                while (cur < end) {
                    const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                    if (!hit)
                        break;
                    if (slen == 1 || memcmp(hit + 1, ss + 1, (size_t)(slen - 1)) == 0) {
                        pos = (int64_t)(hit - s);
                        break;
                    }
                    cur = hit + 1;
                }
            }
            if (pos < 0)
                return js_dup(this_val);
            uint64_t nlen = (uint64_t)len - (uint64_t)slen + (uint64_t)rlen;
            if (unlikely(nlen > (uint64_t)JS_STRING_LEN_MAX))
                return JS_UNDEFINED;
            if (nlen == 0)
                return js_empty_string(ctx->rt);
            JSString *out = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!out))
                return JS_EXCEPTION;
            uint8_t *dst = str8(out);
            uint32_t p32 = (uint32_t)pos;
            uint32_t tail = len - p32 - slen;
            if (p32 > 0)
                memcpy(dst, s, p32);
            if (rlen > 0)
                memcpy(dst + p32, rs, rlen);
            if (tail > 0)
                memcpy(dst + p32 + rlen, s + p32 + slen, tail);
            dst[nlen] = '\0';
            return JS_MKPTR(JS_TAG_STRING, out);
        }
    }
#ifdef QJS_PROPERTY_IC
    else if (!is_replaceAll && argc >= 2 && JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING &&
             JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT &&
             (JS_VALUE_GET_TAG(argv[1]) == JS_TAG_STRING || JS_IsFunction(ctx, argv[1])) &&
             !ctx->rt->interrupt_handler && !ctx->rt->dump_flags && ctx->interrupt_counter > 1 &&
             !js_check_stack_overflow(ctx->rt, 4096) &&
             JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP])) {
        JSObject *ro = JS_VALUE_GET_OBJ(argv[0]);
        JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
        if (likely(ro->class_id == JS_CLASS_REGEXP && !ro->is_exotic && ro->shape->proto == proto &&
                   ro->shape->prop_count == 1 && !ro->shape->deleted_prop_count &&
                   get_shape_prop(ro->shape)[0].atom == JS_ATOM_lastIndex && !proto->is_exotic &&
                   !proto->shape->deleted_prop_count)) {
            uint64_t epoch = ctx->rt->property_ic_epoch;
            uint64_t mega_epoch = ctx->rt->property_ic_mega_epoch;
            JSShape *psh = proto->shape;
            QjsRegExpSymReplaceCache *c = qjs_regexp_sym_replace_cache_tls_ptr();
            JSCFunction *fn = NULL;
            if (likely(epoch && mega_epoch && proto->is_prototype && c->ctx == ctx &&
                       c->epoch == epoch && c->mega_epoch == mega_epoch && c->proto == proto &&
                       c->proto_shape == psh && c->proto_prop_count == (uint32_t)psh->prop_count)) {
                JSValue fv = proto->prop[c->slot].u.value;
                if (likely(JS_VALUE_GET_TAG(fv) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(fv) == c->fn_obj)) {
                    fn = c->fn;
                }
            }
            if (unlikely(!fn)) {
                JSProperty *pr;
                JSShapeProperty *prs = find_own_property(&pr, proto, JS_ATOM_Symbol_replace);
                if (prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                    JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT) {
                    JSObject *fobj = JS_VALUE_GET_OBJ(pr->u.value);
                    if (fobj->class_id == JS_CLASS_C_FUNCTION &&
                        fobj->u.cfunc.cproto == JS_CFUNC_generic && fobj->u.cfunc.realm == ctx &&
                        fobj->u.cfunc.length == 2) {
                        JSCFunction *cand = fobj->u.cfunc.c_function.generic;
                        JSCFunction *intr = js_regexp_Symbol_replace;
                        for (size_t fi = 0; fi < countof(js_regexp_proto_funcs); fi++) {
                            if (js_regexp_proto_funcs[fi].def_type == JS_DEF_CFUNC &&
                                strcmp(js_regexp_proto_funcs[fi].name, "[Symbol.replace]") == 0) {
                                intr = js_regexp_proto_funcs[fi].u.func.cfunc.generic;
                                break;
                            }
                        }
                        if (cand == js_regexp_Symbol_replace || cand == intr) {
                            fn = cand;
                            if (epoch && mega_epoch) {
                                proto->is_prototype = true;
                                c->ctx = ctx;
                                c->epoch = epoch;
                                c->mega_epoch = mega_epoch;
                                c->proto = proto;
                                c->proto_shape = psh;
                                c->fn_obj = fobj;
                                c->fn = fn;
                                c->proto_prop_count = (uint32_t)psh->prop_count;
                                c->slot = (uint32_t)(pr - proto->prop);
                            }
                        }
                    }
                }
            }
            if (likely(fn != NULL)) {
                JSValueConst rep_args[2];
                rep_args[0] = this_val;
                rep_args[1] = argv[1];
                --ctx->interrupt_counter;
                return fn(ctx, argv[0], 2, rep_args);
            }
        }
    }
#endif
    return JS_UNDEFINED;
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
static JSValue qjs_string_from_char_code_fast(JSContext *ctx, int argc, JSValueConst *argv)
{
    if (argc == 1 && likely(JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT)) {
        uint16_t c16 = (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[0]);
        if (likely(c16 < 128u))
            return js_new_string_char(ctx, c16);
    }
    if (likely(argc >= 2 && argc <= 64)) {
        uint8_t tmp[64];
        for (int i = 0; i < argc; i++) {
            if (unlikely(JS_VALUE_GET_TAG(argv[i]) != JS_TAG_INT))
                return JS_UNINITIALIZED;
            uint16_t c16 = (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[i]);
            if (unlikely(c16 > 0xff))
                return JS_UNINITIALIZED;
            tmp[i] = (uint8_t)c16;
        }
        JSString *p = js_alloc_string(ctx, argc, 0);
        if (unlikely(!p))
            return JS_EXCEPTION;
        memcpy(str8(p), tmp, (size_t)argc);
        str8(p)[argc] = '\0';
        return JS_MKPTR(JS_TAG_STRING, p);
    }
    if (argc > 64 && argc <= 8192) {
        for (int i = 0; i < argc; i++) {
            if (unlikely(JS_VALUE_GET_TAG(argv[i]) != JS_TAG_INT))
                return JS_UNINITIALIZED;
            uint16_t c16 = (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[i]);
            if (unlikely(c16 > 0xff))
                return JS_UNINITIALIZED;
        }
        JSString *p = js_alloc_string(ctx, argc, 0);
        if (unlikely(!p))
            return JS_EXCEPTION;
        uint8_t *dst = str8(p);
        for (int i = 0; i < argc; i++)
            dst[i] = (uint8_t)(uint32_t)JS_VALUE_GET_INT(argv[i]);
        dst[argc] = '\0';
        return JS_MKPTR(JS_TAG_STRING, p);
    }
    return JS_UNINITIALIZED;
}

/* W4B: Process-shared .bss cache for lre_compile() bytecode keyed by (pattern, flags).
 * Uses 0 bytes of per-thread static TLS and a non-blocking per-slot atomic try-lock
 * so concurrent threads never spin, never leak, and stay TSan acquire/release clean. */
static uint8_t *qjs_lre_compile_cached(int *plen, char *error_msg, int error_msg_size,
                                       const char *buf, size_t buf_len, int re_flags,
                                       JSContext *ctx)
{
#if defined(__wasi__) && !defined(_REENTRANT) && !defined(__wasm_atomics__)
    if (likely(buf_len <= 512 && ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit)) {
        typedef struct {
            uint64_t hash;
            int re_flags;
            uint16_t pat_len;
            uint16_t bc_len;
            uint8_t valid;
            char pat[512];
            uint8_t bc[1024];
        } QjsReCompileSlot;
        static QjsReCompileSlot cache[16];
        uint64_t h = 14695981039346656037ULL ^ (uint64_t)(uint32_t)re_flags;
        for (size_t i = 0; i < buf_len; i++) {
            h ^= (uint8_t)buf[i];
            h *= 1099511628211ULL;
        }
        QjsReCompileSlot *slot = &cache[h & 15u];
        if (likely(slot->valid && slot->hash == h && slot->re_flags == re_flags &&
                   slot->pat_len == (uint16_t)buf_len &&
                   (buf_len == 0 || memcmp(slot->pat, buf, buf_len) == 0))) {
            uint16_t copy_len = slot->bc_len;
            uint8_t *copy = (uint8_t *)js_malloc(ctx, copy_len);
            if (unlikely(!copy)) {
                if (error_msg_size > 0) {
                    snprintf(error_msg, (size_t)error_msg_size, "out of memory");
                }
                return NULL;
            }
            memcpy(copy, slot->bc, copy_len);
            *plen = (int)copy_len;
            return copy;
        }
        uint8_t *bc = lre_compile(plen, error_msg, error_msg_size, buf, buf_len, re_flags, ctx);
        if (likely(bc != NULL && *plen > 0 && *plen <= 1024)) {
            slot->hash = h;
            slot->re_flags = re_flags;
            slot->pat_len = (uint16_t)buf_len;
            slot->bc_len = (uint16_t)*plen;
            if (buf_len > 0)
                memcpy(slot->pat, buf, buf_len);
            memcpy(slot->bc, bc, (size_t)*plen);
            slot->valid = 1;
        }
        return bc;
    }
#elif defined(CONFIG_ATOMICS) &&                                                                   \
    (!defined(__wasi__) || defined(_REENTRANT) || defined(__wasm_atomics__))
    if (likely(buf_len <= 512 && ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit)) {
        typedef struct {
            _Atomic uint32_t lock;
            uint64_t hash;
            int re_flags;
            uint16_t pat_len;
            uint16_t bc_len;
            uint8_t valid;
            char pat[512];
            uint8_t bc[1024];
        } QjsReCompileSlot;
        static QjsReCompileSlot cache[16];
        uint64_t h = 14695981039346656037ULL ^ (uint64_t)(uint32_t)re_flags;
        for (size_t i = 0; i < buf_len; i++) {
            h ^= (uint8_t)buf[i];
            h *= 1099511628211ULL;
        }
        QjsReCompileSlot *slot = &cache[h & 15u];
        if (likely(atomic_exchange_explicit(&slot->lock, 1u, memory_order_acquire) == 0u)) {
            if (likely(slot->valid && slot->hash == h && slot->re_flags == re_flags &&
                       slot->pat_len == (uint16_t)buf_len &&
                       (buf_len == 0 || memcmp(slot->pat, buf, buf_len) == 0))) {
                uint16_t copy_len = slot->bc_len;
                uint8_t tmp_bc[1024];
                memcpy(tmp_bc, slot->bc, copy_len);
                atomic_store_explicit(&slot->lock, 0u, memory_order_release);
                uint8_t *copy = (uint8_t *)js_malloc(ctx, copy_len);
                if (unlikely(!copy)) {
                    if (error_msg_size > 0) {
                        snprintf(error_msg, (size_t)error_msg_size, "out of memory");
                    }
                    return NULL;
                }
                memcpy(copy, tmp_bc, copy_len);
                *plen = (int)copy_len;
                return copy;
            }
            atomic_store_explicit(&slot->lock, 0u, memory_order_release);
        }
        uint8_t *bc = lre_compile(plen, error_msg, error_msg_size, buf, buf_len, re_flags, ctx);
        if (likely(bc != NULL && *plen > 0 && *plen <= 1024)) {
            if (likely(atomic_exchange_explicit(&slot->lock, 1u, memory_order_acquire) == 0u)) {
                slot->hash = h;
                slot->re_flags = re_flags;
                slot->pat_len = (uint16_t)buf_len;
                slot->bc_len = (uint16_t)*plen;
                if (buf_len > 0)
                    memcpy(slot->pat, buf, buf_len);
                memcpy(slot->bc, bc, (size_t)*plen);
                slot->valid = 1;
                atomic_store_explicit(&slot->lock, 0u, memory_order_release);
            }
        }
        return bc;
    }
#endif
    return lre_compile(plen, error_msg, error_msg_size, buf, buf_len, re_flags, ctx);
}

/* Verify unmodified Array.prototype[Symbol.iterator] and ArrayIterator.prototype.next
 * with O(1) prototype-epoch caching. */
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

/* F8.4: Direct dense-array builder for Object.fromEntries([[k, v], ...]).
 * Verifies unmodified Array.prototype[Symbol.iterator] and ArrayIterator.prototype.next,
 * pre-validates all entries are 2+ element dense fast arrays with 8-bit non-index string keys.
 * Returns JS_UNINITIALIZED on decline. */
static no_inline JSValue qjs_object_from_entries_fast(JSContext *ctx, JSValueConst iterable)
{
    if (unlikely(JS_VALUE_GET_TAG(iterable) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *ao = JS_VALUE_GET_OBJ(iterable);
    if (unlikely(!qjs_json_is_dense_fast_array(ao) || !qjs_array_default_iter_ok(ctx, ao)))
        return JS_UNINITIALIZED;

    uint32_t count = ao->u.array.count;
    JSValue *entries = ao->u.array.u.values;
    for (uint32_t i = 0; i < count; i++) {
        if (unlikely(JS_VALUE_GET_TAG(entries[i]) != JS_TAG_OBJECT))
            return JS_UNINITIALIZED;
        JSObject *eo = JS_VALUE_GET_OBJ(entries[i]);
        if (unlikely(!qjs_json_is_dense_fast_array(eo) || eo->u.array.count < 2))
            return JS_UNINITIALIZED;
        JSValue k = eo->u.array.u.values[0];
        if (unlikely(JS_VALUE_GET_TAG(k) != JS_TAG_STRING))
            return JS_UNINITIALIZED;
        JSString *ks = JS_VALUE_GET_STRING(k);
        if (unlikely(ks->is_wide_char || (ks->len > 0 && str8(ks)[0] >= '0' && str8(ks)[0] <= '9')))
            return JS_UNINITIALIZED;
    }

    JSValue obj = JS_NewObject(ctx);
    if (unlikely(JS_IsException(obj)))
        return JS_EXCEPTION;
    JSRuntime *rt = ctx->rt;
    JSObject *po = JS_VALUE_GET_OBJ(obj);
    for (uint32_t i = 0; i < count; i++) {
        JSObject *eo = JS_VALUE_GET_OBJ(entries[i]);
        JSValue k = eo->u.array.u.values[0];
        JSValue v = eo->u.array.u.values[1];
        JSString *ks = JS_VALUE_GET_STRING(k);
        JSShape *sh = po->shape;
        if (likely(sh->is_hashed && !sh->deleted_prop_count)) {
            bool may_num = false;
            JSAtom ex_atom = js_find_existing_string_atom(rt, ks, &may_num);
            if (likely(!may_num && ex_atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(ex_atom))) {
                JSShape *next_sh = find_hashed_shape_prop(rt, sh, ex_atom, JS_PROP_C_W_E);
                if (likely(next_sh != NULL)) {
                    uint32_t cap =
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                        qjs_inline_property_current(po)
                            ? qjs_inline_property_header(po)->property_capacity
                            :
#endif
                            (uint32_t)sh->prop_size;
                    if (unlikely(po->prop == NULL || (uint32_t)next_sh->prop_size > cap)) {
                        size_t need_bytes = sizeof(JSProperty) * (size_t)next_sh->prop_size;
                        JSProperty *new_prop =
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                            qjs_inline_property_realloc(ctx, po, need_bytes);
#else
                            js_realloc(ctx, po->prop, need_bytes);
#endif
                        if (unlikely(!new_prop)) {
                            JS_FreeValue(ctx, obj);
                            return JS_EXCEPTION;
                        }
                        po->prop = new_prop;
                    }
                    po->prop[sh->prop_count].u.value = js_dup(v);
                    po->shape = js_dup_shape(next_sh);
                    js_free_shape(rt, sh);
                    continue;
                }
            }
        }
        JSAtom atom = JS_ValueToAtom(ctx, k);
        if (unlikely(atom == JS_ATOM_NULL)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        int ret = JS_DefinePropertyValue(ctx, obj, atom, js_dup(v), JS_PROP_C_W_E | JS_PROP_THROW);
        JS_FreeAtom(ctx, atom);
        if (unlikely(ret < 0)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
#ifdef QJS_HAS_DYN_TRANS_SHAPE_CACHE
        qjs_retain_dyn_trans_shape(ctx, po->shape);
#endif
    }
    return obj;
}

/* ============================================================================
 * Tier 1 (Cuts E, F, G): split(""), normalize() ASCII fastpath, direct C
 * RegExp test/replace/match/split without intermediate match JSArrays or
 * 8-getter flags strings, and dense fast-array Array.prototype.reduce.
 * ============================================================================ */

static no_inline int qjs_string_split_empty_fast(JSContext *ctx, JSString *sp, uint32_t lim,
                                                 JSValue A)
{
    uint32_t count = sp->len < lim ? sp->len : lim;
    JSObject *ao = JS_VALUE_GET_OBJ(A);
    const uint8_t *buf = str8(sp);
    if (unlikely(expand_fast_array(ctx, ao, count) < 0))
        return -1;
    ao->u.array.count = 0;
    for (uint32_t i = 0; i < count; i++) {
        JSValue ch = js_new_string_char(ctx, buf[i]);
        if (unlikely(JS_IsException(ch)))
            return -1;
        ao->u.array.u.values[i] = ch;
        ao->u.array.count = i + 1;
    }
    ao->prop[0].u.value = js_int32((int32_t)count);
    return 0;
}

static no_inline JSValue qjs_string_normalize_ascii_fast(JSContext *ctx, JSValueConst val, int argc,
                                                         JSValueConst *argv)
{
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (unlikely(JS_VALUE_GET_TAG(argv[0]) != JS_TAG_STRING))
            return JS_UNINITIALIZED;
        JSString *fp = JS_VALUE_GET_STRING(argv[0]);
        if (unlikely(fp->is_wide_char || (fp->len != 3 && fp->len != 4)))
            return JS_UNINITIALIZED;
        const uint8_t *fs = str8(fp);
        if (unlikely(fs[0] != 'N' || fs[1] != 'F'))
            return JS_UNINITIALIZED;
        if (fp->len == 3) {
            if (unlikely(fs[2] != 'C' && fs[2] != 'D'))
                return JS_UNINITIALIZED;
        } else {
            if (unlikely(fs[2] != 'K' || (fs[3] != 'C' && fs[3] != 'D')))
                return JS_UNINITIALIZED;
        }
    }
    JSString *p = JS_VALUE_GET_STRING(val);
    if (unlikely(p->is_wide_char))
        return JS_UNINITIALIZED;
    const uint8_t *src = str8(p);
    uint32_t len = p->len, i = 0;
    while (i + 8u <= len) {
        uint64_t w;
        memcpy(&w, src + i, 8);
        if (unlikely(w & UINT64_C(0x8080808080808080)))
            return JS_UNINITIALIZED;
        i += 8u;
    }
    for (; i < len; i++) {
        if (unlikely(src[i] & 0x80u))
            return JS_UNINITIALIZED;
    }
    return unsafe_unconst(val);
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
