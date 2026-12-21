/* Interp-style by-id IC adapted to NG's refcounts and mutable shapes.
 * Included in the declared core overlay after the complete property setter.
 * Only hashed shapes are retained: upstream mutations clone shared shapes.
 * Every shape edge is traced from its bytecode. A cache-only shape keeps a
 * weak prototype pointer until acquisition restores its ordinary edge; the
 * prototype-free hook invalidates that pointer before reuse.
 */
#define JS_IC_GC_SHAPE 0x100u
#define JS_IC_GC_TARGET 0x200u
#define JS_IC_KIND_MASK 0xffu
#include "global-binding-cell.inc"
static const uint8_t js_ic_opcode_sizes[] = {
#define DEF(id, size, n_pop, n_push, fmt) size,
#define def(id, size, n_pop, n_push, fmt)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

static JSPropertyICSite *js_ic_site(JSContext *ctx, JSFunctionBytecode *b, const uint8_t *pc)
{
    JSPropertyIC *ic = b->property_ic;
    uint32_t pos, count, n, map_count, index;
    size_t map_bytes, bytes;
    if (ctx->rt->property_ic_mode != 1 || ic == JS_IC_DISABLED)
        return NULL;
    if (!js_property_ic_is_ptr(ic)) {
        uint32_t warmup = ctx->rt->property_ic_warmup;
        if (!warmup && b->func_name == JS_ATOM__eval_)
            warmup = 4u;
        if (warmup) {
            uint32_t hits = js_property_ic_warmup_count(ic) + 1u;
            if (hits < warmup) {
                b->property_ic = js_property_ic_encode_warmup(hits);
                return NULL;
            }
        }
        /* A function is scanned once. No instruction or serialized atom is
         * modified, and an optional allocation failure never creates an OOM. */
        uint32_t branches = 0, bind_cap = 0;
        bool bind_globals =
            b->realm == ctx && !(ctx->rt->property_ic_gc_mode & JS_IC_DISABLE_BINDING_CELL);
        count = 0;
        for (pos = 0; pos < (uint32_t)b->byte_code_len; pos += n) {
            uint32_t op = b->byte_code_buf[pos];
            if (op >= OP_COUNT)
                return NULL;
            n = js_ic_opcode_sizes[op];
            if (!n || n > (uint32_t)b->byte_code_len - pos)
                return NULL;
            if (op == OP_get_field || op == OP_get_field2 || op == OP_put_field ||
                op == OP_define_field)
                count++;
            else if (bind_globals &&
                     (op == OP_get_var || op == OP_get_var_undef || op == OP_put_var))
                bind_cap++;
            else if (branches < 4u) {
                if (op == OP_if_false8 || op == OP_if_true8 || op == OP_if_false ||
                    op == OP_if_true)
                    branches++;
                else if (op == OP_goto8 && (int8_t)b->byte_code_buf[pos + 1] < 0)
                    branches = 4u;
                else if (op == OP_goto16 && (int16_t)get_u16(b->byte_code_buf + pos + 1) < 0)
                    branches = 4u;
                else if (op == OP_goto && (int32_t)get_u32(b->byte_code_buf + pos + 1) < 0)
                    branches = 4u;
            }
        }
        uint32_t max_sites = branches >= 4u ? JS_IC_MAX_SITES : 1024u;
        size_t max_bytes = branches >= 4u ? JS_IC_MAX_BYTES : (128u * 1024u);
        if ((!count && !bind_cap) || count > max_sites) {
            b->property_ic = JS_IC_DISABLED;
            return NULL;
        }
        map_count = ((uint32_t)b->byte_code_len + 3) / 4;
        map_bytes = (size_t)map_count * sizeof(JSPropertyICSite *);
        map_bytes = (map_bytes + 7) & ~(size_t)7;
        bytes = sizeof(*ic) + map_bytes + (size_t)count * sizeof(JSPropertyICSite) +
                sizeof(JSPropertyICMeta) + (size_t)bind_cap * sizeof(uint32_t);
        if (bytes > max_bytes) {
            b->property_ic = JS_IC_DISABLED;
            return NULL;
        }
        ic = js_calloc_rt(ctx->rt, 1, bytes);
        if (!ic) {
            b->property_ic = JS_IC_DISABLED;
            return NULL;
        }
        ic->sites = (JSPropertyICSite *)((uint8_t *)(ic + 1) + map_bytes);
        ic->map_count = map_count;
        ic->site_count = count;
        ic->bytes = bytes;
        js_ic_meta(ic)->bind_cap = bind_cap;
        /* Both pinned bytecode creators align code buffers to four bytes.
         * Native PC indexing uses unsigned integer arithmetic modulo uintptr;
         * it never forms or dereferences a C pointer outside this allocation. */
        assert(!((uintptr_t)b->byte_code_buf & 3));
        /* The former unused native bias word is now a borrowed realm pointer.
         * Native code already uses relative PC indexing;no layout grows. */
        index = 0;
        for (pos = 0; pos < (uint32_t)b->byte_code_len;
             pos += js_ic_opcode_sizes[b->byte_code_buf[pos]]) {
            uint32_t op = b->byte_code_buf[pos];
            if (op == OP_get_field || op == OP_get_field2 || op == OP_put_field ||
                op == OP_define_field)
                ic->map[pos / 4] = &ic->sites[index++];
            else if (bind_globals && (op == OP_get_var || op == OP_get_var_undef)) {
                assert(!ic->map[pos / 4]);
                uintptr_t binding =
                    js_global_binding_cell_resolve(ctx, ic, get_u32(b->byte_code_buf + pos + 1));
                /* A lazy global may become ordinary on its first read. */
                if (binding != 2) {
                    ic->map[pos / 4] = (JSPropertyICSite *)binding;
                    js_ic_record_binding_pos(ic, pos / 4);
                }
            } else if (bind_globals && op == OP_put_var) {
                assert(!ic->map[pos / 4]);
                uintptr_t binding = js_global_binding_cell_resolve_write(
                    ctx, ic, get_u32(b->byte_code_buf + pos + 1));
                if (binding != 2) {
                    ic->map[pos / 4] = (JSPropertyICSite *)binding;
                    js_ic_record_binding_pos(ic, pos / 4);
                }
            }
        }
        ic->owner = b;
        js_property_ic_slab_register(ctx->rt, ic);
        ic->next = ctx->rt->property_ic_list;
        if (ic->next)
            ic->next->prev = ic;
        ctx->rt->property_ic_list = ic;
        b->property_ic = ic;
    }
    pos = (uint32_t)(pc - b->byte_code_buf) / 4;
    if (pos >= ic->map_count)
        return NULL;
    return ic->map[pos];
}

static void js_ic_release_way(JSRuntime *rt, JSPropertyICWay *way)
{
    JSPropertyICWay old = *way;
    memset(way, 0, sizeof(*way));
    js_property_ic_release_cached_shape(rt, old.transition);
    js_property_ic_release_cached_shape(rt, old.shape);
}

static JSPropertyICWay *js_ic_way(JSPropertyICSite *site, unsigned index)
{
    return index ? &site->secondary[index - 1] : &site->primary;
}

#ifndef QJS_PROPERTY_IC_LIFETIME_MODULE
#include "src/common/property/property-ic-lifetime.inc"
#endif

/* Drop exactly the shape's prototype edge when only IC references remain.
 * Keep the COW shape graph: the constructor can still own its prototype and
 * subsequent acquisitions can reactivate the cached shapes without lookup. */
void js_property_ic_shape_released(JSRuntime *rt, JSShape *shape)
{
    if (!shape->proto || (shape->is_hashed & JS_IC_PROTO_WEAK) ||
        (rt->property_ic_gc_mode & (JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS)))
        return;
    shape->is_hashed |= JS_IC_PROTO_WEAK;
    /* This may synchronously invalidate/free shape. Do not access it again. */
    JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, shape->proto));
}

/* Literal-scope roots are ordinary shape references too. */
void js_property_ic_release_shape_ref(JSRuntime *rt, JSShape *shape)
{
    if (shape)
        js_free_shape(rt, shape);
}

static void js_ic_install(JSContext *ctx, JSFunctionBytecode *b, JSPropertyICSite *site,
                          JSPropertyICWay *fresh)
{
    unsigned index;
    JSPropertyICWay old;
    if (!site || site->megamorphic)
        return;
    if (js_property_ic_shape_refs(fresh->shape) == JS_IC_MAX_SHAPE_REFS ||
        (fresh->transition && js_property_ic_shape_refs(fresh->transition) == JS_IC_MAX_SHAPE_REFS))
        return; /* Optional bounded cache, never wrap the private count. */
    assert(!fresh->transition || fresh->transition->proto == fresh->shape->proto);
    assert(!(fresh->shape->is_hashed & JS_IC_PROTO_WEAK));
    if (fresh->shape->proto) {
        fresh->shape->proto->is_prototype = true;
        fresh->shape->proto->turbo_obj_flags |= JS_TURBO_OBJ_IC_PROTO;
        js_ic_meta(b->property_ic)->proto_bloom |= js_ic_proto_bit(fresh->shape->proto);
        js_property_ic_proto_index_add(ctx->rt, fresh->shape->proto, b->property_ic);
    }
    /* Refresh an invalidated prototype/transition proof in its existing way. */
    for (index = 0; index < site->count; index++)
        if (js_ic_way(site, index)->shape == fresh->shape)
            break;
    if (index == site->count) {
        if (site->count < JS_IC_INLINE_WAYS ||
            js_property_ic_extend_site(ctx, b->property_ic, site)) {
            if (site->count == 1 && !site->secondary) {
                site->secondary = js_calloc_rt(ctx->rt, 3, sizeof(JSPropertyICWay));
                if (!site->secondary)
                    return;
                site->capacity = JS_IC_INLINE_WAYS;
            }
            site->count++;
        } else {
            /* Bounded PIC, then generic fallback at a persistently diverse
             * site. This policy depends on shapes, never workload names. */
            if (++site->churn >= 12) {
                site->megamorphic = 1;
                for (index = 0; index < site->count; index++)
                    js_ic_release_way(ctx->rt, js_ic_way(site, index));
                js_free_rt(ctx->rt, site->secondary);
                site->secondary = NULL;
                site->count = 0;
                site->capacity = 0;
                return;
            }
            /* Full sites have4/8/16 ways, also after an optional growth OOM. */
            index = site->next++ & (site->count - 1);
        }
    }
    old = *js_ic_way(site, index);
    /* Take all edges before publishing/releasing: aliases are permitted. */
    fresh->shape = js_dup_shape(fresh->shape);
    js_property_ic_set_shape_refs(fresh->shape, js_property_ic_shape_refs(fresh->shape) + 1);
    if (fresh->transition) {
        fresh->transition = js_dup_shape(fresh->transition);
        js_property_ic_set_shape_refs(fresh->transition,
                                      js_property_ic_shape_refs(fresh->transition) + 1);
    }
    *js_ic_way(site, index) = *fresh;
    if (index) {
        JSPropertyICWay swap = site->primary;
        site->primary = *js_ic_way(site, index);
        *js_ic_way(site, index) = swap;
    }
    js_property_ic_release_cached_shape(ctx->rt, old.transition);
    js_property_ic_release_cached_shape(ctx->rt, old.shape);
}

static JSPropertyICWay *js_ic_match(JSRuntime *rt, JSPropertyICSite *site, JSShape *shape)
{
    unsigned i;
    if (!site || site->megamorphic)
        return NULL;
    for (i = 0; i < site->count; i++) {
        JSPropertyICWay *way = js_ic_way(site, i);
        if (way->shape != shape)
            continue;
        if (way->kind != JS_IC_OWN && way->kind != JS_IC_REPLACE &&
            (!rt->property_ic_epoch || way->epoch != rt->property_ic_epoch))
            continue;
        if (i) {
            JSPropertyICWay swap = site->primary;
            site->primary = *way;
            *way = swap;
        }
        return &site->primary;
    }
    return NULL;
}

static inline uint32_t js_ic_mega_index(const JSShape *shape, JSAtom atom)
{
    return (uint32_t)(((uintptr_t)shape >> 6) ^ (uint32_t)atom ^
                      ((uint32_t)atom >> JS_IC_MEGA_BITS)) &
           JS_IC_MEGA_MASK;
}

static inline JSPropertyICMegaEntry *js_ic_mega_lookup(JSRuntime *rt, JSShape *shape, JSAtom atom)
{
    JSPropertyICMegaEntry *table = rt->property_ic_mega_cache;
    uint64_t epoch = rt->property_ic_mega_epoch;
    JSPropertyICMegaEntry *entry;
    if (!table || !epoch)
        return NULL;
    entry = &table[js_ic_mega_index(shape, atom)];
    if (entry->shape == shape && entry->atom == atom && entry->epoch == epoch)
        return entry;
    return NULL;
}

static void js_ic_mega_install(JSRuntime *rt, JSShape *shape, JSAtom atom, uint32_t slot,
                               uint32_t kind, JSObject *holder)
{
    JSPropertyICMegaEntry *table = rt->property_ic_mega_cache;
    JSPropertyICMegaEntry *entry;
    if (!rt->property_ic_mega_epoch || slot >= (1u << 24) || !shape->is_hashed ||
        __JS_AtomIsTaggedInt(atom))
        return;
    if (!table) {
        table = js_calloc_rt(rt, JS_IC_MEGA_SIZE, sizeof(JSPropertyICMegaEntry));
        if (!table)
            return;
        rt->property_ic_mega_cache = table;
    }
    shape->is_hashed |= JS_IC_MEGA_CACHED;
    entry = &table[js_ic_mega_index(shape, atom)];
    entry->shape = shape;
    entry->holder = holder;
    entry->epoch = rt->property_ic_mega_epoch;
    entry->atom = atom;
    entry->slot_kind = (slot << 8) | (kind & 0xffu);
}

#include "src/common/property/property-ic-getter.inc"

JSValue js_property_ic_get(JSContext *ctx, JSFunctionBytecode *b, const uint8_t *pc,
                           JSValueConst obj, JSAtom atom)
{
    JSPropertyICSite *site;
    JSPropertyICWay fresh = {0}, *way;
    JSObject *receiver, *p;
    JSProperty *pr;
    JSShapeProperty *prs;
    uint32_t depth = 0;
    bool cacheable, mega_cacheable;
    if (JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT)
        return JS_GetPropertyInternal(ctx, obj, atom, obj, false);
    receiver = JS_VALUE_GET_OBJ(obj);
    site = js_ic_site(ctx, b, pc);
    if (site && site->megamorphic && !js_ic_is_get_exotic(receiver) && receiver->shape->is_hashed &&
        !__JS_AtomIsTaggedInt(atom)) {
        JSPropertyICMegaEntry *me = js_ic_mega_lookup(ctx->rt, receiver->shape, atom);
        if (me) {
            uint32_t mk = me->slot_kind & 0xffu;
            uint32_t ms = me->slot_kind >> 8;
            if (mk == JS_IC_OWN || mk == JS_IC_REPLACE)
                return js_dup(receiver->prop[ms].u.value);
            if (mk == JS_IC_PROTO)
                return js_dup(me->holder->prop[ms].u.value);
            if (mk == JS_IC_UNSET)
                return JS_UNDEFINED;
            if (mk == JS_IC_GETTER) {
                JSObject *gh = me->holder ? me->holder : receiver;
                JSObject *getter = gh->prop[ms].u.getset.getter;
                if (unlikely(!getter))
                    return JS_UNDEFINED;
                return js_ic_invoke_getter(ctx, receiver, getter, obj);
            }
        }
    }
    way = js_ic_match(ctx->rt, site, receiver->shape);
    if (way && way->kind != JS_IC_OWN &&
        (js_ic_is_get_exotic(receiver) || (receiver->is_exotic && __JS_AtomIsTaggedInt(atom))))
        way = NULL;
    if (way) {
        if (way->kind == JS_IC_OWN)
            return js_dup(receiver->prop[way->slot].u.value);
        if (way->kind == JS_IC_PROTO)
            return js_dup(way->holder->prop[way->slot].u.value);
        if (way->kind == JS_IC_UNSET)
            return JS_UNDEFINED;
        if (way->kind == JS_IC_GETTER) {
            JSObject *gh = way->holder ? way->holder : receiver;
            JSObject *getter = gh->prop[way->slot].u.getset.getter;
            if (unlikely(!getter))
                return JS_UNDEFINED;
            return js_ic_invoke_getter(ctx, receiver, getter, obj);
        }
        if ((way->kind == JS_IC_GETTER_FIELD || way->kind == JS_IC_GETTER_BOOL) &&
            js_ic_inline_getter_allowed(ctx->rt) && ctx->interrupt_counter > 2
#ifdef ENABLE_DUMPS
            && !ctx->rt->dump_flags
#endif
        ) {
            if (way->kind == JS_IC_GETTER_FIELD) {
                JSValue v = receiver->prop[way->slot].u.value;
                if (likely(!JS_IsUninitialized(v))) {
                    ctx->interrupt_counter--;
                    return js_dup(v);
                }
            } else {
                ctx->interrupt_counter--;
                return JS_NewBool(ctx, way->slot != 0);
            }
        }
    }
    /* The ordinary inline lookup is also the miss path; never repeat it in
     * the generic getter after finding a plain data slot. */
    cacheable =
        site && !site->megamorphic && receiver->shape->is_hashed && !__JS_AtomIsTaggedInt(atom);
    mega_cacheable = site && site->megamorphic && !js_ic_is_get_exotic(receiver) &&
                     receiver->shape->is_hashed && !__JS_AtomIsTaggedInt(atom);
    p = receiver;
    for (;;) {
        /* Upstream is_prototype is not set by every shape producer. Installing
         * a dependent proof must first arm every observed prototype object. */
        if ((cacheable || mega_cacheable) && p != receiver)
            p->is_prototype = true;
        prs = find_own_property(&pr, p, atom);
        if (prs) {
            if (unlikely(prs->flags & JS_PROP_TMASK)) {
                uint32_t tmask = prs->flags & JS_PROP_TMASK;
                if (tmask == JS_PROP_GETSET) {
                    uint32_t gslot = (uint32_t)(pr - p->prop);
                    JSObject *getter = pr->u.getset.getter;
                    if (mega_cacheable && (p == receiver || ctx->rt->property_ic_epoch)) {
                        js_ic_mega_install(ctx->rt, receiver->shape, atom, gslot, JS_IC_GETTER,
                                           p == receiver ? NULL : p);
                    }
                    if (unlikely(!getter))
                        return JS_UNDEFINED;
                    if (cacheable && js_ic_classify_getter(ctx, b, receiver, p, getter,
                                                           gslot, &fresh)) {
                        if (fresh.kind == JS_IC_GETTER_FIELD && ctx->interrupt_counter > 2
#ifdef ENABLE_DUMPS
                            && !ctx->rt->dump_flags
#endif
                        ) {
                            JSValue result = js_dup(receiver->prop[fresh.slot].u.value);
                            ctx->interrupt_counter--;
                            js_ic_install(ctx, b, site, &fresh);
                            return result;
                        }
                        if (fresh.kind == JS_IC_GETTER_BOOL && ctx->interrupt_counter > 2
#ifdef ENABLE_DUMPS
                            && !ctx->rt->dump_flags
#endif
                        ) {
                            ctx->interrupt_counter--;
                            js_ic_install(ctx, b, site, &fresh);
                            return JS_NewBool(ctx, fresh.slot != 0);
                        }
                        js_ic_install(ctx, b, site, &fresh);
                    }
                    return js_ic_invoke_getter(ctx, receiver, getter, obj);
                }
                if (tmask == JS_PROP_VARREF) {
                    JSValue val = *pr->u.var_ref->pvalue;
                    if (unlikely(JS_IsUninitialized(val)))
                        return JS_ThrowReferenceErrorUninitialized(ctx, prs->atom);
                    return js_dup(val);
                }
                break;
            }
            if (cacheable && (p == receiver || ctx->rt->property_ic_epoch)) {
                fresh.shape = receiver->shape;
                fresh.slot = (uint32_t)(pr - p->prop);
                fresh.kind = p == receiver ? JS_IC_OWN : JS_IC_PROTO;
                fresh.holder = p == receiver ? NULL : p;
                fresh.epoch = ctx->rt->property_ic_epoch;
                /* Shape retention may release older cached prototype edges.
                 * Capture the result first, including its owned reference. */
                JSValue result = js_dup(pr->u.value);
                js_ic_install(ctx, b, site, &fresh);
                return result;
            }
            if (mega_cacheable && (p == receiver || ctx->rt->property_ic_epoch)) {
                uint32_t slot = (uint32_t)(pr - p->prop);
                uint32_t mkind =
                    p == receiver
                        ? (((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                            JS_PROP_WRITABLE)
                               ? JS_IC_REPLACE
                               : JS_IC_OWN)
                        : JS_IC_PROTO;
                JSValue result = js_dup(pr->u.value);
                js_ic_mega_install(ctx->rt, receiver->shape, atom, slot, mkind,
                                   p == receiver ? NULL : p);
                return result;
            }
            return js_dup(pr->u.value);
        }
        if (js_ic_is_get_exotic(p) || (p->is_exotic && __JS_AtomIsTaggedInt(atom)))
            break;
        if (++depth > 32) {
            cacheable = false;
            mega_cacheable = false;
        }
        p = p->shape->proto;
        if (!p) {
            if (cacheable && ctx->rt->property_ic_epoch) {
                fresh.shape = receiver->shape;
                fresh.kind = JS_IC_UNSET;
                fresh.epoch = ctx->rt->property_ic_epoch;
                js_ic_install(ctx, b, site, &fresh);
            } else if (mega_cacheable && ctx->rt->property_ic_epoch) {
                js_ic_mega_install(ctx->rt, receiver->shape, atom, 0, JS_IC_UNSET, NULL);
            }
            return JS_UNDEFINED;
        }
    }
    return JS_GetPropertyInternal(ctx, obj, atom, obj, false);
}

static inline JSProperty *js_ic_resize_properties(JSContext *ctx, JSObject *p, uint32_t count)
{
    size_t bytes = (size_t)count * sizeof(p->prop[0]);
#ifdef QJS_HYBRID_INLINE_PROPERTIES
    return qjs_inline_property_realloc(ctx, p, bytes);
#else
    return js_realloc(ctx, p->prop, bytes);
#endif
}

/* Validate the complete ordinary [[Set]] chain. A writable inherited data
 * property terminates lookup; accessors, autoinit, varrefs and exotics decline.
 * The epoch invalidates the resulting proof on any prototype structure edit. */
static bool js_ic_can_transition(JSContext *ctx, JSObject *receiver, JSAtom atom)
{
    JSObject *p = receiver->shape->proto;
    JSProperty *pr;
    JSShapeProperty *prs;
    unsigned depth = 0;
    if (!ctx->rt->property_ic_epoch || !receiver->extensible || receiver->is_exotic ||
        receiver->is_prototype || !receiver->shape->is_hashed || __JS_AtomIsTaggedInt(atom))
        return false;
    while (p) {
        p->is_prototype = true;
        if (++depth > 32)
            return false;
        prs = find_own_property(&pr, p, atom);
        if (prs)
            return (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                   JS_PROP_WRITABLE;
        if (p->is_exotic)
            return false;
        p = p->shape->proto;
    }
    return true;
}

int js_property_ic_put(JSContext *ctx, JSFunctionBytecode *b, const uint8_t *pc, JSValueConst obj,
                       JSAtom atom, JSValue value)
{
    JSPropertyICSite *site;
    JSPropertyICWay fresh = {0}, *way;
    JSObject *p;
    JSShape *old;
    JSProperty *pr;
    JSShapeProperty *prs;
    int slot;
    if (JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT)
        return JS_SetPropertyInternal2(ctx, obj, atom, value, obj, JS_PROP_THROW_STRICT);
    p = JS_VALUE_GET_OBJ(obj);
    site = js_ic_site(ctx, b, pc);
    if (site && site->megamorphic && !p->is_exotic && p->shape->is_hashed &&
        !__JS_AtomIsTaggedInt(atom)) {
        JSPropertyICMegaEntry *me = js_ic_mega_lookup(ctx->rt, p->shape, atom);
        if (me && (me->slot_kind & 0xffu) == JS_IC_REPLACE) {
            set_value(ctx, &p->prop[me->slot_kind >> 8].u.value, value);
            return true;
        }
    }
    way = js_ic_match(ctx->rt, site, p->shape);
    if (way) {
        if (way->kind == JS_IC_REPLACE) {
            set_value(ctx, &p->prop[way->slot].u.value, value);
            return true;
        }
        if (way->kind == JS_IC_SETTER && !p->is_exotic) {
            JSObject *sh_holder = way->holder ? way->holder : p;
            JSObject *setter = sh_holder->prop[way->slot].u.getset.setter;
            if (likely(setter != NULL)) {
                JSValue ret =
                    JS_CallFree(ctx, js_dup(JS_MKPTR(JS_TAG_OBJECT, setter)), obj, 1, &value);
                JS_FreeValue(ctx, value);
                if (unlikely(JS_IsException(ret)))
                    return -1;
                JS_FreeValue(ctx, ret);
                return true;
            }
        }
        if ((way->kind == JS_IC_TRANSITION || way->kind == JS_IC_TRANSITION_RESIZE) &&
            p->extensible && !p->is_exotic && !p->is_prototype) {
            if (way->kind == JS_IC_TRANSITION_RESIZE || unlikely(!p->prop)) {
                JSProperty *props = js_ic_resize_properties(ctx, p, way->transition->prop_size);
                if (!props) {
                    /* Neither shape nor live array has changed on failure. */
                    JS_FreeValue(ctx, value);
                    return -1;
                }
                p->prop = props;
            }
            old = p->shape;
            p->shape = js_dup_shape(way->transition);
            p->prop[way->slot].u.value = value;
            /* old is held by the way: this decref cannot run a finalizer. */
            js_free_shape(ctx->rt, old);
            return true;
        }
    }
    prs = find_own_property(&pr, p, atom);
    if (prs) {
        if ((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
            JS_PROP_WRITABLE) {
            slot = (int)(pr - p->prop);
            if (site && p->shape->is_hashed && !__JS_AtomIsTaggedInt(atom)) {
                if (site->megamorphic) {
                    if (!p->is_exotic)
                        js_ic_mega_install(ctx->rt, p->shape, atom, (uint32_t)slot, JS_IC_REPLACE,
                                           NULL);
                } else {
                    fresh.shape = p->shape;
                    fresh.slot = slot;
                    fresh.kind = JS_IC_REPLACE;
                    js_ic_install(ctx, b, site, &fresh);
                    /* Re-read the live property array after cache management. */
                    pr = &p->prop[slot];
                }
            }
            set_value(ctx, &pr->u.value, value);
            return true;
        }
        if ((prs->flags & JS_PROP_TMASK) == JS_PROP_GETSET && !p->is_exotic &&
            pr->u.getset.setter != NULL) {
            JSObject *setter = pr->u.getset.setter;
            if (site && !site->megamorphic && p->shape->is_hashed && !__JS_AtomIsTaggedInt(atom) &&
                ctx->rt->property_ic_epoch) {
                fresh.shape = p->shape;
                fresh.slot = (uint32_t)(pr - p->prop);
                fresh.kind = JS_IC_SETTER;
                fresh.holder = NULL;
                fresh.epoch = ctx->rt->property_ic_epoch;
                js_ic_install(ctx, b, site, &fresh);
            }
            JSValue ret = JS_CallFree(ctx, js_dup(JS_MKPTR(JS_TAG_OBJECT, setter)), obj, 1, &value);
            JS_FreeValue(ctx, value);
            if (unlikely(JS_IsException(ret)))
                return -1;
            JS_FreeValue(ctx, ret);
            return true;
        }
    } else if (site && !site->megamorphic && js_ic_can_transition(ctx, p, atom)) {
        old = js_dup_shape(p->shape);
        slot = old->prop_count;
        /* Retaining the predecessor forces copy-on-write on this first miss;
         * subsequent executions install the shared successor directly. */
        pr = add_property(ctx, p, atom, JS_PROP_C_W_E);
        if (!pr) {
            js_free_shape(ctx->rt, old);
            JS_FreeValue(ctx, value);
            return -1;
        }
        pr->u.value = value;
        if (p->shape->is_hashed && p->shape->prop_count == slot + 1) {
            fresh.shape = old;
            fresh.slot = slot;
            fresh.kind =
                p->shape->prop_size == old->prop_size ? JS_IC_TRANSITION : JS_IC_TRANSITION_RESIZE;
            fresh.epoch = ctx->rt->property_ic_epoch;
            fresh.transition = p->shape;
            js_ic_install(ctx, b, site, &fresh);
        }
        js_free_shape(ctx->rt, old);
        return true;
    } else if (site && !site->megamorphic && !p->is_exotic && p->shape->is_hashed &&
               !__JS_AtomIsTaggedInt(atom) && ctx->rt->property_ic_epoch) {
        JSObject *cur = p->shape->proto;
        for (int depth = 0; cur && depth < 4; depth++) {
            if (unlikely(cur->is_exotic))
                break;
            JSProperty *hpr = NULL;
            JSShapeProperty *hps = find_own_property(&hpr, cur, atom);
            if (hps) {
                if ((hps->flags & JS_PROP_TMASK) == JS_PROP_GETSET &&
                    hpr->u.getset.setter != NULL) {
                    JSObject *setter = hpr->u.getset.setter;
                    for (JSObject *mark = p->shape->proto;; mark = mark->shape->proto) {
                        mark->is_prototype = true;
                        if (mark == cur)
                            break;
                    }
                    fresh.shape = p->shape;
                    fresh.slot = (uint32_t)(hpr - cur->prop);
                    fresh.kind = JS_IC_SETTER;
                    fresh.holder = cur;
                    fresh.epoch = ctx->rt->property_ic_epoch;
                    js_ic_install(ctx, b, site, &fresh);
                    JSValue ret =
                        JS_CallFree(ctx, js_dup(JS_MKPTR(JS_TAG_OBJECT, setter)), obj, 1, &value);
                    JS_FreeValue(ctx, value);
                    if (unlikely(JS_IsException(ret)))
                        return -1;
                    JS_FreeValue(ctx, ret);
                    return true;
                }
                break;
            }
            cur = cur->shape ? cur->shape->proto : NULL;
        }
    }
    return JS_SetPropertyInternal2(ctx, obj, atom, value, obj, JS_PROP_THROW_STRICT);
}

int js_property_ic_define(JSContext *ctx, JSFunctionBytecode *b, const uint8_t *pc,
                          JSValueConst obj, JSAtom atom, JSValue value)
{
    JSPropertyICSite *site;
    JSPropertyICWay fresh = {0}, *way;
    JSObject *p;
    JSShape *old;
    JSProperty *pr;
    JSShapeProperty *prs;
    int slot;
    if (unlikely(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
        return JS_DefinePropertyValue(ctx, obj, atom, value, JS_PROP_C_W_E | JS_PROP_THROW);
    p = JS_VALUE_GET_OBJ(obj);
    site = js_ic_site(ctx, b, pc);
    way = js_ic_match(ctx->rt, site, p->shape);
    if (likely(way && (way->kind == JS_IC_TRANSITION || way->kind == JS_IC_TRANSITION_RESIZE) &&
               p->class_id == JS_CLASS_OBJECT && p->extensible && !p->is_exotic &&
               !p->is_prototype)) {
        if (way->kind == JS_IC_TRANSITION_RESIZE || unlikely(!p->prop)) {
            JSProperty *props = js_ic_resize_properties(ctx, p, way->transition->prop_size);
            if (unlikely(!props)) {
                JS_FreeValue(ctx, value);
                return -1;
            }
            p->prop = props;
        }
        old = p->shape;
        p->shape = js_dup_shape(way->transition);
        p->prop[way->slot].u.value = value;
        js_free_shape(ctx->rt, old);
        return true;
    }
    if (likely(site && !site->megamorphic && ctx->rt->property_ic_epoch &&
               p->class_id == JS_CLASS_OBJECT && p->extensible && !p->is_exotic &&
               !p->is_prototype && p->shape->is_hashed && !p->shape->deleted_prop_count &&
               !__JS_AtomIsTaggedInt(atom))) {
        prs = find_own_property(&pr, p, atom);
        if (likely(!prs)) {
            old = js_dup_shape(p->shape);
            slot = old->prop_count;
            pr = add_property(ctx, p, atom, JS_PROP_C_W_E);
            if (unlikely(!pr)) {
                js_free_shape(ctx->rt, old);
                JS_FreeValue(ctx, value);
                return -1;
            }
            pr->u.value = value;
            if (p->shape->is_hashed && !p->shape->deleted_prop_count &&
                p->shape->prop_count == slot + 1) {
                fresh.shape = old;
                fresh.slot = slot;
                fresh.kind = p->shape->prop_size == old->prop_size ? JS_IC_TRANSITION
                                                                   : JS_IC_TRANSITION_RESIZE;
                fresh.epoch = ctx->rt->property_ic_epoch;
                fresh.transition = p->shape;
                js_ic_install(ctx, b, site, &fresh);
            }
            js_free_shape(ctx->rt, old);
            return true;
        }
    }
    return JS_DefinePropertyValue(ctx, obj, atom, value, JS_PROP_C_W_E | JS_PROP_THROW);
}

void js_property_ic_mark(JSRuntime *rt, JSFunctionBytecode *b, JS_MarkFunc *mark)
{
    JSPropertyIC *ic = b->property_ic;
    uint32_t i, j;
    if (!js_property_ic_is_ptr(ic))
        return;
    /* Trial deletion subtracts every owned reference. The live-root scan then
     * omits cache edges; transition propagation below conditionally keeps the
     * graph, and restore/prune balance RC before releasing weak-dead entries. */
    if (rt->property_ic_gc_mode & JS_IC_GC_SCAN)
        return;
    for (i = 0; i < ic->site_count; i++) {
        JSPropertyICSite *site = &ic->sites[i];
        for (j = 0; j < site->count; j++) {
            JSPropertyICWay *way = js_ic_way(site, j);
            if (way->shape)
                mark(rt, &way->shape->header);
            if (way->transition)
                mark(rt, &way->transition->header);
        }
    }
}

void js_property_ic_free(JSRuntime *rt, JSFunctionBytecode *b)
{
    JSPropertyIC *ic = b->property_ic;
    uint32_t i, j;
    js_property_ic_bump_mega_epoch(rt);
    b->property_ic = NULL;
    if (!js_property_ic_is_ptr(ic))
        return;
    js_ic_unlink_binding(ic);
    js_property_ic_slab_unregister(rt, ic);
    if (ic->prev)
        ic->prev->next = ic->next;
    else
        rt->property_ic_list = ic->next;
    if (ic->next)
        ic->next->prev = ic->prev;
    for (i = 0; i < ic->site_count; i++) {
        JSPropertyICSite *site = &ic->sites[i];
        for (j = 0; j < site->count; j++)
            js_ic_release_way(rt, js_ic_way(site, j));
        js_free_rt(rt, site->secondary);
    }
    js_free_rt(rt, ic);
    if (!rt->property_ic_list)
        js_property_ic_free_proto_index(rt);
}

int js_property_ic_inspect(JSValueConst func, uint32_t counts[7])
{
    JSPropertyIC *ic;
    JSObject *p;
    uint32_t i, j;
    memset(counts, 0, 7 * sizeof(*counts));
    if (JS_VALUE_GET_TAG(func) != JS_TAG_OBJECT)
        return -1;
    p = JS_VALUE_GET_OBJ(func);
    if (!js_class_has_bytecode(p->class_id))
        return -1;
    ic = p->u.func.function_bytecode->property_ic;
    if (!js_property_ic_is_ptr(ic))
        return 0;
    for (i = 0; i < ic->site_count; i++) {
        JSPropertyICSite *site = &ic->sites[i];
        counts[0] += site->megamorphic != 0;
        for (j = 0; j < site->count; j++) {
            uint32_t kind = js_ic_way(site, j)->kind & JS_IC_KIND_MASK;
            if (kind < 7)
                counts[kind]++;
        }
    }
    return (int)ic->site_count;
}

/* Like Interp's conditional transition marking, a live shape can keep its
 * transition neighbour. NG has no previous-structure chain, so propagate in
 * BOTH directions to preserve a constructor's COW transition graph while any
 * instance shape is live. Every transition shares exactly the same prototype;
 * this cannot turn an otherwise dead prototype into a cache root. */
bool js_property_ic_gc_propagate(JSRuntime *rt, JS_MarkFunc *mark)
{
    JSPropertyIC *ic;
    bool changed = false;
    uint32_t i, j;
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        if (!ic->site_count || JS_GC_MARK(ic->owner))
            continue;
        for (i = 0; i < ic->site_count; i++) {
            JSPropertyICSite *site = &ic->sites[i];
            for (j = 0; j < site->count; j++) {
                JSPropertyICWay *way = js_ic_way(site, j);
                if (!way->transition || !rt->property_ic_epoch ||
                    way->epoch != rt->property_ic_epoch)
                    continue;
                assert(way->shape->proto == way->transition->proto);
                if (!JS_GC_MARK(way->shape) && JS_GC_MARK(way->transition)) {
                    mark(rt, &way->transition->header);
                    way->kind |= JS_IC_GC_TARGET;
                    changed = true;
                } else if (JS_GC_MARK(way->shape) && !JS_GC_MARK(way->transition)) {
                    mark(rt, &way->shape->header);
                    way->kind |= JS_IC_GC_SHAPE;
                    changed = true;
                }
            }
        }
    }
    return changed;
}

/* Complete the live owners' cache reference restoration without marking any
 * weak-dead shape. Dead bytecodes use the upstream tmp-list restoration pass.
 * A propagation increment was already ONE real cache edge; never count twice. */
void js_property_ic_gc_restore(JSRuntime *rt)
{
    JSPropertyIC *ic;
    uint32_t i, j;
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        if (!ic->site_count || JS_GC_MARK(ic->owner))
            continue;
        for (i = 0; i < ic->site_count; i++) {
            JSPropertyICSite *site = &ic->sites[i];
            for (j = 0; j < site->count; j++) {
                JSPropertyICWay *way = js_ic_way(site, j);
                if (way->shape && !(way->kind & JS_IC_GC_SHAPE))
                    JS_REF_COUNT(way->shape)++;
                if (way->transition && !(way->kind & JS_IC_GC_TARGET))
                    JS_REF_COUNT(way->transition)++;
                way->kind &= JS_IC_KIND_MASK;
            }
        }
    }
}

/* All ordinary and cache RCs have been restored at this point. Prune only
 * live owners: they are reachable without IC edges, so releasing weak-dead
 * shapes cannot free the owner currently being visited. Normal RC frees can
 * unlink dead owners elsewhere in this weak metadata list. No allocation. */
void js_property_ic_gc_prune(JSRuntime *rt)
{
    JSPropertyIC *ic;
    uint32_t i, j, write;
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        if (!ic->site_count || JS_GC_MARK(ic->owner))
            continue;
        for (i = 0; i < ic->site_count; i++) {
            JSPropertyICSite *site = &ic->sites[i];
            for (j = 0; j < site->count; j++) {
                JSPropertyICWay *way = js_ic_way(site, j);
                if (JS_GC_MARK(way->shape) || (way->transition && JS_GC_MARK(way->transition)) ||
                    ((way->kind != JS_IC_OWN && way->kind != JS_IC_REPLACE) &&
                     (!rt->property_ic_epoch || way->epoch != rt->property_ic_epoch)))
                    js_ic_release_way(rt, way);
            }
            write = 0;
            for (j = 0; j < site->count; j++) {
                JSPropertyICWay *way = js_ic_way(site, j);
                if (!way->shape)
                    continue;
                if (write != j) {
                    *js_ic_way(site, write) = *way;
                    memset(way, 0, sizeof(*way));
                }
                write++;
            }
            site->count = (uint8_t)write;
            site->churn = 0;
        }
    }
}

size_t js_property_ic_memory_size(JSFunctionBytecode *b, int *allocations)
{
    JSPropertyIC *ic = b->property_ic;
    size_t bytes;
    uint32_t i;
    if (!js_property_ic_is_ptr(ic))
        return 0;
    bytes = ic->bytes;
    (*allocations)++;
    for (i = 0; i < ic->site_count; i++) {
        if (ic->sites[i].secondary) {
            unsigned capacity = ic->sites[i].capacity ? ic->sites[i].capacity : JS_IC_INLINE_WAYS;
            bytes += (capacity - 1) * sizeof(JSPropertyICWay);
            (*allocations)++;
        }
    }
    return bytes;
}

static bool js_property_ic_owner_active(JSRuntime *rt, const JSFunctionBytecode *owner)
{
    JSStackFrame *sf;
    for (sf = rt->current_stack_frame; sf; sf = sf->prev_frame) {
        if (JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
            JSObject *fn = JS_VALUE_GET_OBJ(sf->cur_func);
            if (js_class_has_bytecode(fn->class_id) && fn->u.func.function_bytecode == owner)
                return true;
        }
    }
    return false;
}

size_t js_property_ic_purge(JSRuntime *rt)
{
    size_t freed_bytes = 0;
    if (!rt)
        return 0;
    if (rt->property_ic_mega_cache) {
        freed_bytes += (size_t)JS_IC_MEGA_SIZE * sizeof(JSPropertyICMegaEntry);
        js_property_ic_free_mega(rt);
    }
    if (!rt->property_ic_list) {
        freed_bytes += js_property_ic_free_proto_index(rt);
        return freed_bytes;
    }
    if (!rt->current_stack_frame) {
        while (rt->property_ic_list) {
            JSFunctionBytecode *owner = rt->property_ic_list->owner;
            int allocs = 0;
            freed_bytes += js_property_ic_memory_size(owner, &allocs);
            JS_REF_COUNT(owner)++;
            js_property_ic_free(rt, owner);
            JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, owner));
        }
        freed_bytes += js_property_ic_free_proto_index(rt);
        return freed_bytes;
    }
    /* Reentrant call while JS frames are live: skip bytecodes on the active stack. */
    for (;;) {
        JSPropertyIC *ic = rt->property_ic_list;
        while (ic && js_property_ic_owner_active(rt, ic->owner))
            ic = ic->next;
        if (!ic)
            break;
        {
            JSFunctionBytecode *owner = ic->owner;
            int allocs = 0;
            freed_bytes += js_property_ic_memory_size(owner, &allocs);
            JS_REF_COUNT(owner)++;
            js_property_ic_free(rt, owner);
            JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, owner));
        }
    }
    return freed_bytes;
}

void js_property_ic_stats(JSRuntime *rt, uint32_t *slab_count, size_t *total_bytes)
{
    JSPropertyIC *ic;
    uint32_t count = 0;
    size_t bytes = 0;
    if (rt) {
        for (ic = rt->property_ic_list; ic; ic = ic->next) {
            int allocs = 0;
            count++;
            bytes += js_property_ic_memory_size(ic->owner, &allocs);
        }
        if (rt->property_ic_mega_cache)
            bytes += (size_t)JS_IC_MEGA_SIZE * sizeof(JSPropertyICMegaEntry);
    }
    if (slab_count)
        *slab_count = count;
    if (total_bytes)
        *total_bytes = bytes;
}
