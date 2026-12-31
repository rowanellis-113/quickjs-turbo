/* Common-C Object, for-in, #private field, Proxy, and Map/Set ctor fast paths
 * (included via framework-fastpaths.inc). */

#ifdef QJS_PROPERTY_IC
typedef struct QJS_UNIFIED_CACHE_MAY_ALIAS QjsForInProtoCache {
    uint64_t epoch;
    uint64_t mega_epoch;
    JSObject *proto;
    JSShape *sh;
} QjsForInProtoCache;

QJS_UNIFIED_OR_FAST_TLS_VAR(QjsForInProtoCache, qjs_for_in_proto_cache, 48, FOR_IN_PROTO_CACHE,
                            "unified TLS for_in_proto_cache layout")
#endif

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

#include "src/common/internal/rt-fast-cache.h"

static inline PrivFieldSlotCache *js_priv_field_cache_rt_ptr(JSRuntime *rt)
{
    return (PrivFieldSlotCache *)qjs_rt_fast_cache_get(rt, QJS_RT_FAST_CACHE_PRIV_FIELD,
                                                       sizeof(PrivFieldSlotCache) * 256u);
}

QJS_FAST_INLINE JSProperty *qjs_priv_field_lookup_fast(JSRuntime *rt, JSObject *p, JSAtom prop)
{
    JSShape *sh = p->shape;
    uint32_t idx =
        (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);
    PrivFieldSlotCache *pfc = js_priv_field_cache_rt_ptr(rt);
    PrivFieldSlotCache *e = pfc ? &pfc[idx] : NULL;
    if (likely(e != NULL && e->rt_id == (uintptr_t)rt && e->shape_id == (uintptr_t)sh &&
               e->atom == (uint32_t)prop && e->slot < (uint32_t)sh->prop_count)) {
        JSShapeProperty *prs = &get_shape_prop(sh)[e->slot];
        if (likely(prs->atom == prop && !(prs->flags & JS_PROP_TMASK)))
            return &p->prop[e->slot];
    }
    JSProperty *pr = NULL;
    JSShapeProperty *prs = find_own_property(&pr, p, prop);
    if (likely(prs && !(prs->flags & JS_PROP_TMASK))) {
        if (likely(e != NULL)) {
            e->rt_id = (uintptr_t)rt;
            e->shape_id = (uintptr_t)sh;
            e->atom = (uint32_t)prop;
            e->slot = (uint32_t)(pr - p->prop);
        }
        return pr;
    }
    return NULL;
}

static bool qjs_priv_field_get_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out)
{
    JSProperty *pr = qjs_priv_field_lookup_fast(ctx->rt, p, prop);
    if (likely(pr != NULL)) {
        *out = js_dup(pr->u.value);
        return true;
    }
    return false;
}

static bool qjs_priv_field_set_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue val)
{
    JSProperty *pr = qjs_priv_field_lookup_fast(ctx->rt, p, prop);
    if (likely(pr != NULL)) {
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
