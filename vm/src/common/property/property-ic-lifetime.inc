/* Cold IC-owned reference release and prototype invalidation.
 * Native object builds compile this in an ordinary C module; PORTABLE includes it in core.
 * Keep owner protection and detach-before-release ordering identical in both.
 */
bool js_property_ic_extend_site(JSContext *ctx, JSPropertyIC *ic, JSPropertyICSite *site)
{
    unsigned capacity = site->capacity ? site->capacity : JS_IC_INLINE_WAYS;
    unsigned next_capacity;
    size_t bytes;
    JSPropertyICWay *secondary;
    if (site->count >= JS_IC_MAX_WAYS)
        return false;
    if (site->count < capacity)
        return true;
    /* A fresh process control declines only additional growth. Existing four
     * native probes, ordinary learning and give-up policy remain available. */
    if (getenv("QJS_DISABLE_IC_ADAPTIVE_WAYS"))
        return false;
    next_capacity = capacity * 2;
    assert(site->count == capacity && site->secondary &&
           (capacity == JS_IC_INLINE_WAYS || capacity == 8));
    bytes = ic->bytes;
    for (unsigned i = 0; i < ic->site_count; i++) {
        JSPropertyICSite *other = &ic->sites[i];
        if (other->secondary) {
            unsigned allocated = other->capacity ? other->capacity : JS_IC_INLINE_WAYS;
            bytes += (allocated - 1) * sizeof(JSPropertyICWay);
        }
    }
    if (bytes > JS_IC_MAX_BYTES ||
        (next_capacity - capacity) * sizeof(JSPropertyICWay) > JS_IC_MAX_BYTES - bytes)
        return false;
    /* Runtime raw realloc never triggers GC or throws an exception in this
     * pinned source. Failure leaves all old ways and references untouched. */
    secondary =
        js_realloc_rt(ctx->rt, site->secondary, (next_capacity - 1) * sizeof(JSPropertyICWay));
    if (!secondary)
        return false;
    memset(secondary + capacity - 1, 0, (next_capacity - capacity) * sizeof(JSPropertyICWay));
    site->secondary = secondary;
    site->capacity = (uint8_t)next_capacity;
    return true;
}

void js_property_ic_release_cached_shape(JSRuntime *rt, JSShape *shape)
{
    uint32_t refs;
    if (!shape)
        return;
    refs = js_property_ic_shape_refs(shape);
    assert(refs != 0);
    js_property_ic_set_shape_refs(shape, refs - 1);
    js_property_ic_release_shape_ref(rt, shape);
}

#define JS_IC_PROTO_TOMBSTONE ((JSObject *)(uintptr_t)1)

typedef struct JSPropertyICProtoEntry {
    JSObject *proto;
    uint32_t slab_ids[JS_IC_PROTO_MAP_INLINE];
    uint8_t count; /* 1..4 = exact slab_ids, 5 = overflow (fallback full scan) */
} JSPropertyICProtoEntry;

typedef struct JSPropertyICProtoIndex {
    JSPropertyIC **slabs;
    uint32_t *free_ids;
    uint32_t slab_cap;
    uint32_t slab_used;
    uint32_t free_count;
    JSPropertyICProtoEntry *entries;
    uint32_t cap;   /* power of 2 */
    uint32_t count; /* live entries */
    uint32_t used;  /* live + tombstones */
    bool overflow;  /* set on OOM -> fallback to full property_ic_list scan */
} JSPropertyICProtoIndex;

static inline uint32_t js_ic_proto_hash(const JSObject *proto, uint32_t mask)
{
    uint64_t h = (uint64_t)(uintptr_t)proto * UINT64_C(0x9e3779b97f4a7c15);
    return (uint32_t)((h ^ (h >> 32)) & mask);
}

static bool js_ic_proto_index_rehash(JSRuntime *rt, JSPropertyICProtoIndex *idx, uint32_t new_cap)
{
    JSPropertyICProtoEntry *fresh = js_calloc_rt(rt, new_cap, sizeof(JSPropertyICProtoEntry));
    if (!fresh) {
        if (rt->property_ic_proto_index == idx)
            idx->overflow = true;
        return false;
    }
    /* Custom allocators may re-enter JS/GC during allocation and purge or grow idx. */
    if (unlikely(rt->property_ic_proto_index != idx || idx->overflow)) {
        js_free_rt(rt, fresh);
        return false;
    }
    if (unlikely(idx->cap >= new_cap && (idx->used + 1u) * 4u < idx->cap * 3u)) {
        js_free_rt(rt, fresh);
        return true;
    }
    JSPropertyICProtoEntry *old_entries = idx->entries;
    uint32_t old_cap = idx->cap;
    uint32_t mask = new_cap - 1u;
    uint32_t live = 0;
    for (uint32_t i = 0; i < old_cap; i++) {
        JSObject *p = old_entries[i].proto;
        if (!p || p == JS_IC_PROTO_TOMBSTONE)
            continue;
        uint32_t slot = js_ic_proto_hash(p, mask);
        while (fresh[slot].proto)
            slot = (slot + 1u) & mask;
        fresh[slot] = old_entries[i];
        live++;
    }
    idx->entries = fresh;
    idx->cap = new_cap;
    idx->count = live;
    idx->used = live;
    js_free_rt(rt, old_entries);
    return true;
}

void js_property_ic_slab_register(JSRuntime *rt, JSPropertyIC *ic)
{
    JSPropertyICMeta *meta = js_ic_meta(ic);
    JSPropertyICProtoIndex *idx = rt->property_ic_proto_index;
    meta->slab_id = JS_IC_SLAB_ID_NONE;
    if (!idx) {
        /* Only create the reverse index when registering the very first live slab
         * so it can never miss pre-existing slabs; skip under tiny memory limits. */
        if (rt->property_ic_list != NULL)
            return;
        if (rt->malloc_state.malloc_limit != 0 && rt->malloc_state.malloc_limit < (256u * 1024u))
            return;
        idx = js_calloc_rt(rt, 1, sizeof(*idx));
        if (!idx)
            return;
        idx->slabs = js_calloc_rt(rt, 64u, sizeof(JSPropertyIC *));
        idx->free_ids = js_malloc_rt(rt, 64u * sizeof(uint32_t));
        idx->entries = js_calloc_rt(rt, 128u, sizeof(JSPropertyICProtoEntry));
        if (!idx->slabs || !idx->free_ids || !idx->entries ||
            unlikely(rt->property_ic_proto_index != NULL || rt->property_ic_list != NULL)) {
            js_free_rt(rt, idx->slabs);
            js_free_rt(rt, idx->free_ids);
            js_free_rt(rt, idx->entries);
            js_free_rt(rt, idx);
            idx = rt->property_ic_proto_index;
            if (!idx)
                return;
        } else {
            idx->slab_cap = 64u;
            idx->cap = 128u;
            rt->property_ic_proto_index = idx;
        }
    }
    if (idx->overflow)
        return;
    uint32_t sid;
    if (idx->free_count > 0) {
        sid = idx->free_ids[--idx->free_count];
    } else {
        if (idx->slab_used == idx->slab_cap) {
            if (idx->slab_cap > (UINT32_MAX >> 1)) {
                idx->overflow = true;
                return;
            }
            uint32_t new_cap = idx->slab_cap * 2u;
            JSPropertyIC **new_slabs = js_calloc_rt(rt, new_cap, sizeof(JSPropertyIC *));
            uint32_t *new_free =
                new_slabs ? js_malloc_rt(rt, (size_t)new_cap * sizeof(uint32_t)) : NULL;
            if (!new_slabs || !new_free) {
                js_free_rt(rt, new_slabs);
                js_free_rt(rt, new_free);
                if (rt->property_ic_proto_index == idx)
                    idx->overflow = true;
                return;
            }
            if (unlikely(rt->property_ic_proto_index != idx || idx->overflow)) {
                js_free_rt(rt, new_slabs);
                js_free_rt(rt, new_free);
                return;
            }
            if (idx->slab_cap < new_cap) {
                JSPropertyIC **old_slabs = idx->slabs;
                uint32_t *old_free = idx->free_ids;
                memcpy(new_slabs, old_slabs, (size_t)idx->slab_used * sizeof(JSPropertyIC *));
                if (idx->free_count > 0)
                    memcpy(new_free, old_free, (size_t)idx->free_count * sizeof(uint32_t));
                idx->slabs = new_slabs;
                idx->free_ids = new_free;
                idx->slab_cap = new_cap;
                js_free_rt(rt, old_slabs);
                js_free_rt(rt, old_free);
            } else {
                js_free_rt(rt, new_slabs);
                js_free_rt(rt, new_free);
            }
            if (idx->free_count > 0) {
                sid = idx->free_ids[--idx->free_count];
                idx->slabs[sid] = ic;
                meta->slab_id = sid;
                return;
            }
            if (unlikely(idx->slab_used >= idx->slab_cap)) {
                idx->overflow = true;
                return;
            }
        }
        sid = idx->slab_used++;
    }
    idx->slabs[sid] = ic;
    meta->slab_id = sid;
}

void js_property_ic_slab_unregister(JSRuntime *rt, JSPropertyIC *ic)
{
    JSPropertyICMeta *meta = js_ic_meta(ic);
    JSPropertyICProtoIndex *idx = rt->property_ic_proto_index;
    uint32_t sid = meta->slab_id;
    meta->slab_id = JS_IC_SLAB_ID_NONE;
    if (!idx || sid == JS_IC_SLAB_ID_NONE || sid >= idx->slab_used)
        return;
    idx->slabs[sid] = NULL;
    if (idx->free_count < idx->slab_cap)
        idx->free_ids[idx->free_count++] = sid;
}

void js_property_ic_proto_index_add(JSRuntime *rt, JSObject *proto, JSPropertyIC *ic)
{
    JSPropertyICProtoIndex *idx = rt->property_ic_proto_index;
    if (!idx || idx->overflow)
        return;
    uint32_t sid = js_ic_meta(ic)->slab_id;
    if (sid == JS_IC_SLAB_ID_NONE) {
        idx->overflow = true;
        return;
    }
    if ((idx->used + 1u) * 4u >= idx->cap * 3u) {
        uint32_t new_cap = (idx->count * 2u < idx->cap) ? idx->cap : (idx->cap * 2u);
        if (new_cap < idx->cap || !js_ic_proto_index_rehash(rt, idx, new_cap))
            return;
        if (unlikely(rt->property_ic_proto_index != idx || idx->overflow))
            return;
    }
    uint32_t mask = idx->cap - 1u;
    uint32_t slot = js_ic_proto_hash(proto, mask);
    uint32_t first_tomb = UINT32_MAX;
    for (;;) {
        JSPropertyICProtoEntry *e = &idx->entries[slot];
        if (!e->proto) {
            uint32_t dst = (first_tomb != UINT32_MAX) ? first_tomb : slot;
            JSPropertyICProtoEntry *ins = &idx->entries[dst];
            if (first_tomb == UINT32_MAX)
                idx->used++;
            ins->proto = proto;
            ins->slab_ids[0] = sid;
            ins->count = 1u;
            idx->count++;
            return;
        }
        if (e->proto == proto) {
            if (e->count >= JS_IC_PROTO_MAP_OVERFLOW)
                return;
            for (uint8_t k = 0; k < e->count; k++) {
                if (e->slab_ids[k] == sid)
                    return;
            }
            if (e->count < JS_IC_PROTO_MAP_INLINE) {
                e->slab_ids[e->count++] = sid;
            } else {
                e->count = JS_IC_PROTO_MAP_OVERFLOW;
            }
            return;
        }
        if (e->proto == JS_IC_PROTO_TOMBSTONE && first_tomb == UINT32_MAX)
            first_tomb = slot;
        slot = (slot + 1u) & mask;
    }
}

size_t js_property_ic_free_proto_index(JSRuntime *rt)
{
    JSPropertyICProtoIndex *idx;
    size_t freed = 0;
    if (!rt || !rt->property_ic_proto_index)
        return 0;
    idx = rt->property_ic_proto_index;
    rt->property_ic_proto_index = NULL;
    if (idx->slabs)
        freed += (size_t)idx->slab_cap * sizeof(JSPropertyIC *);
    if (idx->free_ids)
        freed += (size_t)idx->slab_cap * sizeof(uint32_t);
    if (idx->entries)
        freed += (size_t)idx->cap * sizeof(JSPropertyICProtoEntry);
    freed += sizeof(*idx);
    js_free_rt(rt, idx->slabs);
    js_free_rt(rt, idx->free_ids);
    js_free_rt(rt, idx->entries);
    js_free_rt(rt, idx);
    return freed;
}

static void js_ic_evict_group(JSRuntime *rt, JSObject *proto)
{
    JSPropertyIC *ic, *next;
    uint64_t bit = js_ic_proto_bit(proto);
    JSShape *deferred[32];
    unsigned deferred_count = 0;
    bool need_full_protect = false;
    uint32_t i, j;
    JSPropertyICProtoIndex *idx = rt->property_ic_proto_index;

    /* O(1) indexed fast path for prototypes tracked in <= 4 IC slabs. */
    if (idx && !idx->overflow) {
        uint32_t mask = idx->cap - 1u;
        uint32_t slot = js_ic_proto_hash(proto, mask);
        JSPropertyICProtoEntry *found = NULL;
        for (;;) {
            JSPropertyICProtoEntry *e = &idx->entries[slot];
            if (!e->proto)
                break;
            if (e->proto == proto) {
                found = e;
                break;
            }
            slot = (slot + 1u) & mask;
        }
        if (!found)
            return;
        uint8_t scount = found->count;
        uint32_t sids[JS_IC_PROTO_MAP_INLINE];
        if (scount <= JS_IC_PROTO_MAP_INLINE) {
            for (uint8_t k = 0; k < scount; k++)
                sids[k] = found->slab_ids[k];
        }
        /* Detach index entry before releasing shapes so re-entrant evictions are safe. */
        found->proto = JS_IC_PROTO_TOMBSTONE;
        found->count = 0;
        idx->count--;

        if (scount <= JS_IC_PROTO_MAP_INLINE) {
            for (uint8_t k = 0; k < scount; k++) {
                uint32_t sid = sids[k];
                if (sid >= idx->slab_used)
                    continue;
                ic = idx->slabs[sid];
                if (!ic || !(js_ic_meta(ic)->proto_bloom & bit))
                    continue;
                for (i = 0; i < ic->site_count; i++) {
                    JSPropertyICSite *site = &ic->sites[i];
                    for (j = 0; j < site->count;) {
                        JSPropertyICWay *way = js_ic_way(site, j);
                        JSPropertyICWay old;
                        if (!way->shape || way->shape->proto != proto) {
                            j++;
                            continue;
                        }
                        if (deferred_count + 2u > 32u) {
                            need_full_protect = true;
                            goto indexed_release_deferred;
                        }
                        old = *way;
                        *way = *js_ic_way(site, --site->count);
                        memset(js_ic_way(site, site->count), 0, sizeof(*way));
                        site->churn = 0;
                        site->reserved2++;
                        if (old.transition)
                            deferred[deferred_count++] = old.transition;
                        deferred[deferred_count++] = old.shape;
                    }
                }
            }
        indexed_release_deferred:
            for (i = 0; i < deferred_count; i++)
                js_property_ic_release_cached_shape(rt, deferred[i]);
            if (!need_full_protect)
                return;
            /* >16 ways matched across <=4 slabs: protect only those owners. */
            JSFunctionBytecode *owners[JS_IC_PROTO_MAP_INLINE];
            JSPropertyIC *live_slabs[JS_IC_PROTO_MAP_INLINE];
            uint8_t nlive = 0;
            for (uint8_t k = 0; k < scount; k++) {
                uint32_t sid = sids[k];
                if (sid < idx->slab_used && idx->slabs[sid]) {
                    JSPropertyIC *s = idx->slabs[sid];
                    JS_REF_COUNT(s->owner)++;
                    owners[nlive] = s->owner;
                    live_slabs[nlive] = s;
                    nlive++;
                }
            }
            for (uint8_t k = 0; k < nlive; k++) {
                ic = live_slabs[k];
                if (!(js_ic_meta(ic)->proto_bloom & bit))
                    continue;
                for (i = 0; i < ic->site_count; i++) {
                    JSPropertyICSite *site = &ic->sites[i];
                    for (j = 0; j < site->count;) {
                        JSPropertyICWay *way = js_ic_way(site, j);
                        JSPropertyICWay old;
                        if (!way->shape || way->shape->proto != proto) {
                            j++;
                            continue;
                        }
                        old = *way;
                        *way = *js_ic_way(site, --site->count);
                        memset(js_ic_way(site, site->count), 0, sizeof(*way));
                        site->churn = 0;
                        site->reserved2++;
                        js_property_ic_release_cached_shape(rt, old.transition);
                        js_property_ic_release_cached_shape(rt, old.shape);
                    }
                }
            }
            for (uint8_t k = 0; k < nlive; k++)
                JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, owners[k]));
            return;
        }
    }

    /* Fallback full scan for mega-prototypes (>4 slabs) or index OOM. */
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        if (!(js_ic_meta(ic)->proto_bloom & bit))
            continue;
        for (i = 0; i < ic->site_count; i++) {
            JSPropertyICSite *site = &ic->sites[i];
            for (j = 0; j < site->count;) {
                JSPropertyICWay *way = js_ic_way(site, j);
                JSPropertyICWay old;
                if (!way->shape || way->shape->proto != proto) {
                    j++;
                    continue;
                }
                if (deferred_count + 2u > 32u) {
                    need_full_protect = true;
                    goto release_deferred;
                }
                old = *way;
                *way = *js_ic_way(site, --site->count);
                memset(js_ic_way(site, site->count), 0, sizeof(*way));
                site->churn = 0;
                site->reserved2++;
                if (old.transition)
                    deferred[deferred_count++] = old.transition;
                deferred[deferred_count++] = old.shape;
            }
        }
    }
release_deferred:
    for (i = 0; i < deferred_count; i++)
        js_property_ic_release_cached_shape(rt, deferred[i]);
    if (!need_full_protect)
        return;
    /* Fallback when >16 ways match one prototype: protect every metadata owner
     * until the full traversal has completed. */
    for (ic = rt->property_ic_list; ic; ic = ic->next)
        JS_REF_COUNT(ic->owner)++;
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        if (!(js_ic_meta(ic)->proto_bloom & bit))
            continue;
        for (i = 0; i < ic->site_count; i++) {
            JSPropertyICSite *site = &ic->sites[i];
            for (j = 0; j < site->count;) {
                JSPropertyICWay *way = js_ic_way(site, j);
                JSPropertyICWay old;
                if (!way->shape || way->shape->proto != proto) {
                    j++;
                    continue;
                }
                old = *way;
                *way = *js_ic_way(site, --site->count);
                memset(js_ic_way(site, site->count), 0, sizeof(*way));
                site->churn = 0;
                site->reserved2++;
                js_property_ic_release_cached_shape(rt, old.transition);
                js_property_ic_release_cached_shape(rt, old.shape);
            }
        }
    }
    for (ic = rt->property_ic_list; ic; ic = next) {
        JSFunctionBytecode *owner = ic->owner;
        next = ic->next; /* Every not-yet-visited owner is still protected. */
        JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, owner));
    }
}

/* No allocation,release,GC or dereference of the borrowed cell itself.
 * owner unlinks its slab before releasing realm,so a linked realm is valid.
 * Structural hooks run before any realloc,descriptor conversion,compaction
 * or prototype change,including later-OOM paths. Free hooks run before values.
 */
static void js_property_ic_clear_binding_cells(JSPropertyIC *ic)
{
    JSPropertyICMeta *meta = js_ic_meta(ic);
    uint32_t i;
    if (meta->bind_used <= meta->bind_cap) {
        for (i = 0; i < meta->bind_used; ++i) {
            uint32_t pos = meta->bind_pos[i];
            if ((uintptr_t)ic->map[pos] & 1)
                ic->map[pos] = NULL;
        }
    } else {
        for (i = 0; i < ic->map_count; ++i)
            if ((uintptr_t)ic->map[i] & 1)
                ic->map[i] = NULL;
    }
    meta->bind_used = 0;
}

void js_property_ic_context_free(JSContext *ctx)
{
    JSPropertyIC *ic = ctx->binding_ic_list;
    ctx->binding_ic_list = NULL;
    while (ic) {
        JSPropertyICMeta *meta = js_ic_meta(ic);
        JSPropertyIC *next = meta->bind_next;
        meta->bind_next = NULL;
        meta->bind_prev = NULL;
        ic->binding_realm = NULL;
        js_property_ic_clear_binding_cells(ic);
        ic = next;
    }
}

void js_property_ic_binding_invalidate(JSRuntime *rt, JSObject *holder)
{
    struct list_head *el;
    if (!(holder->turbo_obj_flags & JS_TURBO_OBJ_BINDING_ARMED))
        return;
    holder->turbo_obj_flags &= ~JS_TURBO_OBJ_BINDING_ARMED;
    list_for_each(el, &rt->context_list)
    {
        JSContext *ctx = list_entry(el, JSContext, link);
        if (!ctx->binding_ic_list)
            continue;
        if ((JS_VALUE_GET_TAG(ctx->global_var_obj) != JS_TAG_OBJECT ||
             JS_VALUE_GET_OBJ(ctx->global_var_obj) != holder) &&
            (JS_VALUE_GET_TAG(ctx->global_obj) != JS_TAG_OBJECT ||
             JS_VALUE_GET_OBJ(ctx->global_obj) != holder))
            continue;
        js_property_ic_context_free(ctx);
    }
}

void js_property_ic_binding_invalidate_all(JSRuntime *rt)
{
    struct list_head *el;
    JSPropertyIC *ic;
    uint32_t i;
    if (!rt)
        return;
    list_for_each(el, &rt->context_list)
    {
        JSContext *ctx = list_entry(el, JSContext, link);
        ctx->binding_ic_list = NULL;
    }
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        JSPropertyICMeta *meta = js_ic_meta(ic);
        ic->binding_realm = NULL;
        meta->bind_next = NULL;
        meta->bind_prev = NULL;
        meta->bind_used = 0;
        for (i = 0; i < ic->map_count; ++i)
            if ((uintptr_t)ic->map[i] & 3)
                ic->map[i] = NULL;
    }
}

void js_property_ic_free_mega(JSRuntime *rt)
{
    size_t i;
    if (!rt)
        return;
    if (rt->property_ic_mega_cache) {
        js_free_rt(rt, rt->property_ic_mega_cache);
        rt->property_ic_mega_cache = NULL;
    }
    for (i = 0; i < sizeof(rt->fast_cache_slots) / sizeof(rt->fast_cache_slots[0]); i++) {
        if (rt->fast_cache_slots[i]) {
            js_free_rt(rt, rt->fast_cache_slots[i]);
            rt->fast_cache_slots[i] = NULL;
        }
    }
    js_property_ic_bump_mega_epoch(rt);
}

static void js_ic_proto_index_remove(JSRuntime *rt, const JSObject *proto)
{
    JSPropertyICProtoIndex *idx = rt->property_ic_proto_index;
    if (!idx || idx->overflow || idx->count == 0)
        return;
    uint32_t mask = idx->cap - 1u;
    uint32_t slot = js_ic_proto_hash(proto, mask);
    for (;;) {
        JSPropertyICProtoEntry *e = &idx->entries[slot];
        if (!e->proto)
            return;
        if (e->proto == proto) {
            e->proto = JS_IC_PROTO_TOMBSTONE;
            e->count = 0;
            idx->count--;
            return;
        }
        slot = (slot + 1u) & mask;
    }
}

void js_property_ic_prototype_free(JSRuntime *rt, JSObject *proto)
{
    if (unlikely(proto->turbo_obj_flags & JS_TURBO_OBJ_BINDING_ARMED))
        js_property_ic_binding_invalidate(rt, proto);
    js_property_ic_bump_mega_epoch(rt);
    if (unlikely(proto->turbo_obj_flags & JS_TURBO_OBJ_IC_PROTO)) {
        if (rt->property_ic_list && !(rt->property_ic_gc_mode & JS_IC_RETAIN_ORPHANS))
            js_ic_evict_group(rt, proto);
        else
            js_ic_proto_index_remove(rt, proto);
    }
}

#ifdef QJS_TEST_CTOR_CACHE_PROBES
uint64_t qjs_test_rt_get_mega_epoch(JSRuntime *rt)
{
    return rt ? rt->property_ic_mega_epoch : 0ull;
}

void qjs_test_rt_set_mega_epoch(JSRuntime *rt, uint64_t epoch)
{
    if (rt)
        rt->property_ic_mega_epoch = epoch;
}

uint64_t qjs_test_rt_bump_mega_epoch(JSRuntime *rt)
{
    if (!rt)
        return 0ull;
    js_property_ic_bump_mega_epoch(rt);
    return rt->property_ic_mega_epoch;
}
#endif
