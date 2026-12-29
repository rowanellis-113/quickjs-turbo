/* Hybrid Reference Counting + Generational Partial Mark-Sweep + Fast Synchronous RC. */
#define QJS_HYBRID_GC_OVERLAY 1
#include "src/common/internal/turbo-config.h"

#if defined(_MSC_VER)
#define QJS_HYBRID_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define QJS_HYBRID_INLINE inline __attribute__((always_inline))
#else
#define QJS_HYBRID_INLINE inline
#endif

#ifndef QJS_HYBRID_PREFETCH
#if defined(__GNUC__) || defined(__clang__)
#define QJS_HYBRID_PREFETCH(p) __builtin_prefetch((p), 0, 1)
#else
#define QJS_HYBRID_PREFETCH(p) ((void)(p))
#endif
#endif

_Static_assert(offsetof(JSObject, header) == 0 && offsetof(JSFunctionBytecode, header) == 0 &&
                   offsetof(JSShape, header) == 0 &&
                   (uint32_t)(JS_TAG_OBJECT - JS_TAG_FUNCTION_BYTECODE) == 1u,
               "inline child walker relies on contiguous GC tags and header at offset 0");

static void js_hybrid_gc_init(JSRuntime *rt, const JSMallocFunctions *mf)
{
    uint32_t mode = JS_HYBRID_MODE_PARTIAL | JS_HYBRID_MODE_FAST_RC;
    (void)mf;
    if (qjs_turbo_default_hybrid_gc_disabled())
        mode = 0;
    if (getenv("QJS_DISABLE_PARTIAL_CYCLE"))
        mode &= ~JS_HYBRID_MODE_PARTIAL;
    if (getenv("QJS_DISABLE_FAST_RC") || getenv("QJS_DISABLE_ZCT"))
        mode &= ~JS_HYBRID_MODE_FAST_RC;
    rt->hybrid_gc_mode = mode;
    rt->hybrid_gc_report = getenv("QJS_HYBRID_GC_REPORT") ? 1 : 0;
    rt->drc_ok = (mode & JS_HYBRID_MODE_FAST_RC) ? 1 : 0;
    rt->hybrid_deferred_free_stack = NULL;
    rt->hybrid_deferred_free_count = 0;
    rt->hybrid_sync_free_budget = 0;
    rt->hybrid_max_deferred_objs = 65536u;
    rt->hybrid_full_gc_ema_us = 0;
    rt->hybrid_gc_in_frame = 0;
    rt->startup_gc_window_depth = 0;
    rt->startup_gc_prev_in_frame = 0;
    rt->hybrid_gc_full_pending = 0;
    rt->hybrid_draining_deferred = 0;
    rt->hybrid_gc_last_minor_us = 0;
    rt->arena_slab_pool = NULL;
    rt->arena_slab_pool_ok = 0;
#if (!defined(_WIN32) || defined(_WIN64)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__) &&     \
    !JS_ARENA_LARGE_BLOCKS_ONLY
    if (mf && mf->js_malloc == js_def_malloc && mf->js_free == js_def_free &&
        !getenv("QJS_DISABLE_ARENA_MMAP")) {
        rt->arena_slab_pool_ok = 1;
    }
#endif
}

static void js_hybrid_unlink_boundary(JSRuntime *rt)
{
    if (rt->hybrid_gc_boundary_linked) {
        list_del(&rt->hybrid_gc_boundary.node.link);
        rt->hybrid_gc_boundary_linked = 0;
    }
}

static void js_hybrid_link_boundary_tail(JSRuntime *rt)
{
    if (!(rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL) || rt->in_free)
        return;
    js_hybrid_unlink_boundary(rt);
    memset(&rt->hybrid_gc_boundary, 0, sizeof(rt->hybrid_gc_boundary));
    JS_REF_COUNT(&rt->hybrid_gc_boundary.node) = 1;
    JS_GC_TYPE(&rt->hybrid_gc_boundary.node) = JS_GC_OBJ_TYPE_VAR_REF;
    JS_HYBRID_YOUNG(&rt->hybrid_gc_boundary.node) = 0;
    JS_GC_MARK(&rt->hybrid_gc_boundary.node) = 0;
    list_add_tail(&rt->hybrid_gc_boundary.node.link, &rt->gc_obj_list);
    rt->hybrid_gc_boundary_linked = 1;
}

#define JS_HYBRID_SKIP_SHIFT 8u
#define JS_HYBRID_SKIP_MASK 0xfu
#define JS_HYBRID_STREAK_SHIFT 12u
#define JS_HYBRID_STREAK_MASK 0xfu
#define JS_HYBRID_MODE_FLAGS_MASK 0xffu

static void js_hybrid_on_free_runtime(JSRuntime *rt)
{
    if (rt->hybrid_deferred_free_stack)
        js_hybrid_drain_deferred_free(rt, 0);
    js_hybrid_unlink_boundary(rt);
    if (rt->hybrid_gc_report) {
        fprintf(stderr,
                "HYBRID_GC {\"mode\":%u,\"full\":%" PRIu64 ",\"minor\":%" PRIu64
                ",\"skipped\":%" PRIu64 ",\"fast_frees\":%" PRIu64 "}\n",
                rt->hybrid_gc_mode & JS_HYBRID_MODE_FLAGS_MASK, rt->hybrid_gc_full_count,
                rt->hybrid_gc_minor_count, rt->hybrid_gc_skipped_count, rt->hybrid_gc_fast_frees);
    }
}

static inline void js_hybrid_free_rt_fast(JSRuntime *rt, void *ptr)
{
    if (likely(ptr != NULL)) {
        JSMallocBlockHeader *b = container_of(ptr, JSMallocBlockHeader, user_data);
        if (likely(b->u.block_idx != JS_ARENA_FREE_NIL)) {
            unsigned int block_idx = b->u.block_idx;
            unsigned int block_size_idx = b->block_size_idx;
            unsigned int block_size = arena_block_sizes[block_size_idx];
            size_t free_size = (size_t)block_size - sizeof(JSMallocBlockHeader) + MALLOC_OVERHEAD;
            JSArena *ar =
                (JSArena *)((uint8_t *)b - (size_t)block_size * block_idx - sizeof(JSArena));
            JSMallocState *s = &rt->malloc_state;
            if (likely(free_size <= s->malloc_size &&
                       (ar->n_used_blocks > 1 || (rt->fast_pool_ok && !s->malloc_limit &&
                                                  ar->free_link.next == ar->free_link.prev)))) {
#ifdef QJS_DEBUGGER
                qjs_debug_on_heap_entity_free(rt, ptr);
#endif
                s->malloc_count--;
                s->malloc_size -= free_size;
                QJS_ASAN_CHECK_NOT_POISONED(b->user_data);
                b->u.free_next = ar->first_free_block;
                ar->first_free_block = block_idx;
                QJS_ASAN_POISON_REGION(b->user_data,
                                       (size_t)block_size - sizeof(JSMallocBlockHeader));
                if (unlikely(ar->n_used_blocks == ar->n_blocks))
                    list_add(&ar->free_link, &rt->arena_state.free_arena_list[block_size_idx]);
                ar->n_used_blocks--;
                return;
            }
        }
    }
    js_free_rt(rt, ptr);
}

static inline void js_hybrid_push_free(JSRuntime *rt, JSGCObjectHeader *ch)
{
    list_del(&ch->link);
    ch->link.next = (struct list_head *)rt->hybrid_free_stack;
    rt->hybrid_free_stack = ch;
}

static inline void js_hybrid_drop_val(JSRuntime *rt, JSValue v)
{
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        void *r = JS_VALUE_GET_PTR(v);
        if (--JS_REF_COUNT(r) <= 0) {
            uint32_t tag = (uint32_t)JS_VALUE_GET_TAG(v);
            if (likely(tag == (uint32_t)JS_TAG_OBJECT)) {
                js_hybrid_push_free(rt, (JSGCObjectHeader *)r);
            } else if (tag == (uint32_t)JS_TAG_STRING) {
                js_free_string0(rt, (JSString *)r);
            } else {
                js_free_value_rt(rt, v);
            }
        }
    }
}

/* Fast leaf release for ref_count == 1 string/rope values without VM exit or reload. */
void js_hybrid_drop_string1(JSRuntime *rt, void *ptr, uint32_t is_rope)
{
    assert(JS_REF_COUNT(ptr) == 1);
    JS_REF_COUNT(ptr) = 0;
#ifdef ENABLE_DUMPS // JS_DUMP_FREE
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE))) {
        js_free_value_rt(rt, JS_MKPTR(is_rope ? JS_TAG_STRING_ROPE : JS_TAG_STRING, ptr));
        return;
    }
#endif
    if (likely(!is_rope)) {
        JSString *str = (JSString *)ptr;
#ifndef ENABLE_DUMPS // JS_DUMP_LEAKS
        if (likely(!str->atom_type)) {
            if (likely(str->kind == JS_STRING_KIND_NORMAL)) {
                js_hybrid_free_rt_fast(rt, str);
                return;
            }
            if (str->kind == JS_STRING_KIND_SLICE) {
                JSStringSlice *slice = (JSStringSlice *)&str[1];
                js_free_string(rt, slice->parent);
                js_hybrid_free_rt_fast(rt, str);
                return;
            }
        }
#endif
        js_free_string0(rt, str);
    } else {
        JSStringRope *p = (JSStringRope *)ptr;
        JS_FreeValueRT(rt, p->left);
        JS_FreeValueRT(rt, p->right);
        js_hybrid_free_rt_fast(rt, p);
    }
}

static QJS_HYBRID_INLINE void js_hybrid_flush_malloc(JSRuntime *rt, size_t *freed_count,
                                                     size_t *freed_size)
{
    if (*freed_count) {
        JSMallocState *s = &rt->malloc_state;
        s->malloc_count -= *freed_count;
        if (likely(*freed_size <= s->malloc_size))
            s->malloc_size -= *freed_size;
        *freed_count = 0;
        *freed_size = 0;
    }
}

static QJS_HYBRID_INLINE void js_hybrid_free_rt_batched(JSRuntime *rt, void *ptr,
                                                        JSGCObjectHeader **stack,
                                                        size_t *freed_count, size_t *freed_size)
{
    if (likely(ptr != NULL)) {
        JSMallocBlockHeader *b = container_of(ptr, JSMallocBlockHeader, user_data);
        if (likely(b->u.block_idx != JS_ARENA_FREE_NIL)) {
            unsigned int block_idx = b->u.block_idx;
            unsigned int block_size_idx = b->block_size_idx;
            unsigned int block_size = arena_block_sizes[block_size_idx];
            size_t free_size = (size_t)block_size - sizeof(JSMallocBlockHeader) + MALLOC_OVERHEAD;
            JSArena *ar =
                (JSArena *)((uint8_t *)b - (size_t)block_size * block_idx - sizeof(JSArena));
            if (likely(ar->n_used_blocks > 1 ||
                       (rt->fast_pool_ok && !rt->malloc_state.malloc_limit &&
                        ar->free_link.next == ar->free_link.prev))) {
#ifdef QJS_DEBUGGER
                qjs_debug_on_heap_entity_free(rt, ptr);
#endif
                QJS_ASAN_CHECK_NOT_POISONED(b->user_data);
                b->u.free_next = ar->first_free_block;
                ar->first_free_block = block_idx;
                QJS_ASAN_POISON_REGION(b->user_data,
                                       (size_t)block_size - sizeof(JSMallocBlockHeader));
                if (unlikely(ar->n_used_blocks == ar->n_blocks))
                    list_add(&ar->free_link, &rt->arena_state.free_arena_list[block_size_idx]);
                ar->n_used_blocks--;
                (*freed_count)++;
                (*freed_size) += free_size;
                return;
            }
        }
    }
    js_hybrid_flush_malloc(rt, freed_count, freed_size);
    rt->hybrid_free_stack = *stack;
    js_free_rt(rt, ptr);
    *stack = rt->hybrid_free_stack;
}

static QJS_HYBRID_INLINE void js_hybrid_drop_val_fast(JSRuntime *rt, JSValue v,
                                                      JSGCObjectHeader **next_cur,
                                                      JSGCObjectHeader **stack, size_t *freed_count,
                                                      size_t *freed_size)
{
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        void *r = JS_VALUE_GET_PTR(v);
        if (--JS_REF_COUNT(r) <= 0) {
            uint32_t tag = (uint32_t)JS_VALUE_GET_TAG(v);
            if (likely(tag == (uint32_t)JS_TAG_OBJECT)) {
                JSGCObjectHeader *ch = (JSGCObjectHeader *)r;
                list_del(&ch->link);
                if (*next_cur == NULL) {
                    *next_cur = ch;
                } else {
                    ch->link.next = (struct list_head *)(*stack);
                    *stack = ch;
                }
            } else if (tag == (uint32_t)JS_TAG_STRING) {
                JSString *str = (JSString *)r;
#ifndef ENABLE_DUMPS
                if (likely(!str->atom_type)) {
                    if (likely(str->kind == JS_STRING_KIND_NORMAL)) {
                        js_hybrid_free_rt_batched(rt, str, stack, freed_count, freed_size);
                        return;
                    }
                    if (str->kind == JS_STRING_KIND_SLICE) {
                        JSStringSlice *slice = (JSStringSlice *)&str[1];
                        JSString *par = slice->parent;
                        if (likely(JS_REF_COUNT(par) > 1)) {
                            JS_REF_COUNT(par)--;
                            js_hybrid_free_rt_batched(rt, str, stack, freed_count, freed_size);
                            return;
                        }
                    }
                }
#endif
                js_hybrid_flush_malloc(rt, freed_count, freed_size);
                rt->hybrid_free_stack = *stack;
                js_free_string0(rt, str);
                *stack = rt->hybrid_free_stack;
            } else {
                js_hybrid_flush_malloc(rt, freed_count, freed_size);
                rt->hybrid_free_stack = *stack;
                js_free_value_rt(rt, v);
                *stack = rt->hybrid_free_stack;
            }
        }
    }
}

/* Iterative O(1)-C-stack synchronous LIFO destruction using link.next after unlink. */
static void *qjs_hybrid_take_promise_func_data(JSObject *o, JSValue *out_promise,
                                               void **out_sr_free);

static QJS_HYBRID_INLINE bool js_hybrid_can_defer_obj(JSGCObjectHeader *h)
{
    JSObject *obj;
    uint16_t cid;
    if (unlikely(JS_GC_TYPE(h) != JS_GC_OBJ_TYPE_JS_OBJECT))
        return false;
    obj = (JSObject *)h;
    if (unlikely(obj->first_weak_ref || obj->is_prototype))
        return false;
    cid = obj->class_id;
    return (uint16_t)(cid - JS_CLASS_OBJECT) <= (JS_CLASS_ARRAY - JS_CLASS_OBJECT) ||
           (cid == JS_CLASS_BYTECODE_FUNCTION && !obj->u.func.home_object);
}

/* Inner loop operating strictly on already-unlinked nodes (never calls list_del on cur). */
static no_inline QJS_HYBRID_HOT uint32_t js_hybrid_free_unlinked_loop(JSRuntime *rt,
                                                                      JSGCObjectHeader *cur,
                                                                      uint32_t step_budget,
                                                                      uint32_t defer_cap)
{
    JSGCObjectHeader *stack = NULL;
    size_t freed_count = 0, freed_size = 0;
    uint64_t fast_frees = 0;
    uint32_t steps = 0;
    const uint8_t report = rt->hybrid_gc_report;

    assert(rt->hybrid_free_stack == NULL);
    rt->gc_phase = JS_GC_PHASE_DECREF;
    rt->hybrid_free_active = 1;

    for (;;) {
        JSGCObjectHeader *next_cur = NULL;
        if (likely(JS_GC_TYPE(cur) == JS_GC_OBJ_TYPE_JS_OBJECT)) {
            JSObject *obj = (JSObject *)cur;
            uint16_t cid = obj->class_id;
            if (likely((uint16_t)(cid - JS_CLASS_OBJECT) <= (JS_CLASS_ARRAY - JS_CLASS_OBJECT) &&
                       !obj->first_weak_ref)) {
                JSShape *sh;
                JSShapeProperty *pr;
                JSProperty *prop;
                uint32_t i, prop_count;

#ifdef QJS_PROPERTY_IC
                if (unlikely(obj->is_prototype)) {
                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                    rt->hybrid_free_stack = stack;
                    js_property_ic_prototype_free(rt, obj);
                    stack = rt->hybrid_free_stack;
                }
#endif
                obj->free_mark = 1;
                sh = obj->shape;
                prop = obj->prop;
                prop_count = (uint32_t)sh->prop_count;
                if (prop_count) {
                    pr = get_shape_prop(sh);
                    for (i = 0; i < prop_count; i++) {
                        if (unlikely(pr[i].flags & JS_PROP_TMASK)) {
                            js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                            rt->hybrid_free_stack = stack;
                            free_property(rt, &prop[i], pr[i].flags);
                            stack = rt->hybrid_free_stack;
                        } else {
                            js_hybrid_drop_val_fast(rt, prop[i].u.value, &next_cur, &stack,
                                                    &freed_count, &freed_size);
                        }
                    }
                }
#ifdef QJS_PROPERTY_IC
                {
                    int32_t sh_rc = --JS_REF_COUNT(sh);
                    if (unlikely(sh_rc <= (int32_t)js_property_ic_shape_refs(sh))) {
                        js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                        rt->hybrid_free_stack = stack;
                        if (sh_rc <= 0)
                            js_free_shape0(rt, sh);
                        else if ((uint32_t)sh_rc == js_property_ic_shape_refs(sh))
                            js_property_ic_shape_released(rt, sh);
                        stack = rt->hybrid_free_stack;
                    }
                }
#else
                if (unlikely(--JS_REF_COUNT(sh) <= 0)) {
                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                    rt->hybrid_free_stack = stack;
                    js_free_shape0(rt, sh);
                    stack = rt->hybrid_free_stack;
                }
#endif

                if (cid == JS_CLASS_ARRAY) {
                    uint32_t j, acount = obj->u.array.count;
                    JSValue *vals = obj->u.array.u.values;
                    for (j = 0; j < acount; j++) {
                        js_hybrid_drop_val_fast(rt, vals[j], &next_cur, &stack, &freed_count,
                                                &freed_size);
                    }
#if defined(QJS_TJIT_ARCH_OK)
                    if (!obj->is_prototype && prop && vals &&
                        tjit_try_recycle_fast_array(rt, obj, prop, vals)) {
                        if (unlikely(report))
                            fast_frees++;
                        goto next_unlinked_node;
                    }
#endif
                    if (vals)
                        js_hybrid_free_rt_batched(rt, vals, &stack, &freed_count, &freed_size);
                }
#if defined(QJS_TJIT_ARCH_OK)
                else if (cid == JS_CLASS_OBJECT && !obj->is_prototype && prop &&
                         tjit_try_recycle_plain_obj(rt, obj, prop)) {
                    if (unlikely(report))
                        fast_frees++;
                    goto next_unlinked_node;
                }
#endif
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                if (prop && !qjs_inline_property_current(obj))
                    js_hybrid_free_rt_batched(rt, prop, &stack, &freed_count, &freed_size);
#else
                if (prop)
                    js_hybrid_free_rt_batched(rt, prop, &stack, &freed_count, &freed_size);
#endif
                js_hybrid_free_rt_batched(rt, obj, &stack, &freed_count, &freed_size);
                if (unlikely(report))
                    fast_frees++;
            } else if (likely(cid == JS_CLASS_BYTECODE_FUNCTION && !obj->first_weak_ref &&
                              !obj->u.func.home_object && !obj->is_prototype)) {
#if defined(QJS_TJIT_ARCH_OK)
                if (unlikely((obj->turbo_obj_flags & 0x48u) == 0x48u)) {
                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                    rt->hybrid_free_stack = stack;
                    int _rec_cl = tjit_try_recycle_closure_unlinked(rt, obj);
                    stack = rt->hybrid_free_stack;
                    if (_rec_cl) {
                        if (unlikely(report))
                            fast_frees++;
                        goto next_unlinked_node;
                    }
                }
#endif
                JSShape *sh;
                JSShapeProperty *pr;
                JSProperty *prop;
                uint32_t i, prop_count;
                JSFunctionBytecode *b;
                JSVarRef **var_refs;

                obj->free_mark = 1;
                sh = obj->shape;
                prop = obj->prop;
                prop_count = (uint32_t)sh->prop_count;
                if (likely(prop_count)) {
                    pr = get_shape_prop(sh);
                    for (i = 0; i < prop_count; i++) {
                        if (unlikely(pr[i].flags & JS_PROP_TMASK)) {
                            js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                            rt->hybrid_free_stack = stack;
                            free_property(rt, &prop[i], pr[i].flags);
                            stack = rt->hybrid_free_stack;
                        } else {
                            js_hybrid_drop_val_fast(rt, prop[i].u.value, &next_cur, &stack,
                                                    &freed_count, &freed_size);
                        }
                    }
                }
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                if (prop && !qjs_inline_property_current(obj))
                    js_hybrid_free_rt_batched(rt, prop, &stack, &freed_count, &freed_size);
#else
                if (prop)
                    js_hybrid_free_rt_batched(rt, prop, &stack, &freed_count, &freed_size);
#endif
                b = obj->u.func.function_bytecode;
                if (likely(b != NULL)) {
                    var_refs = obj->u.func.var_refs;
                    if (var_refs) {
                        int nrefs = b->closure_var_count;
                        for (int k = 0; k < nrefs; k++) {
                            JSVarRef *vr = var_refs[k];
                            if (!vr)
                                continue;
                            if (likely(JS_REF_COUNT(vr) > 1)) {
                                --JS_REF_COUNT(vr);
                                continue;
                            }
                            assert(JS_REF_COUNT(vr) == 1);
                            if (!vr->is_detached) {
                                if (unlikely(vr->is_coro)) {
                                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                                    rt->hybrid_free_stack = stack;
                                    free_var_ref(rt, vr);
                                    stack = rt->hybrid_free_stack;
                                    continue;
                                }
                                /* The stack frame owns the value until the cell is detached. */
                                JSStackFrame *sf = vr->stack_frame;
                                assert(sf->var_refs[vr->var_ref_idx] == vr);
                                sf->var_refs[vr->var_ref_idx] = NULL;
                                JS_REF_COUNT(vr) = 0;
                            } else {
                                list_del(&vr->header.link);
                                js_hybrid_drop_val_fast(rt, vr->value, &next_cur, &stack,
                                                        &freed_count, &freed_size);
                            }
                            js_hybrid_free_rt_batched(rt, vr, &stack, &freed_count, &freed_size);
                        }
#ifdef QJS_PROPERTY_IC
                        if (!(obj->turbo_obj_flags & 64))
#endif
                            js_hybrid_free_rt_batched(rt, var_refs, &stack, &freed_count,
                                                      &freed_size);
                    }
                    if (likely(JS_REF_COUNT(b) > 1)) {
                        --JS_REF_COUNT(b);
                    } else {
                        js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                        rt->hybrid_free_stack = stack;
                        JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b));
                        stack = rt->hybrid_free_stack;
                    }
                }
#ifdef QJS_PROPERTY_IC
                {
                    int32_t sh_rc = --JS_REF_COUNT(sh);
                    if (unlikely(sh_rc <= (int32_t)js_property_ic_shape_refs(sh))) {
                        js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                        rt->hybrid_free_stack = stack;
                        if (sh_rc <= 0)
                            js_free_shape0(rt, sh);
                        else if ((uint32_t)sh_rc == js_property_ic_shape_refs(sh))
                            js_property_ic_shape_released(rt, sh);
                        stack = rt->hybrid_free_stack;
                    }
                }
#else
                if (unlikely(--JS_REF_COUNT(sh) <= 0)) {
                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                    rt->hybrid_free_stack = stack;
                    js_free_shape0(rt, sh);
                    stack = rt->hybrid_free_stack;
                }
#endif
                js_hybrid_free_rt_batched(rt, obj, &stack, &freed_count, &freed_size);
                if (unlikely(report))
                    fast_frees++;
            } else if ((cid == JS_CLASS_PROMISE_RESOLVE_FUNCTION ||
                        cid == JS_CLASS_PROMISE_REJECT_FUNCTION) &&
                       !obj->first_weak_ref && !obj->is_prototype && obj->shape->prop_count == 0) {
                /* W6A: Fast inline Promise resolving function destruction (targets p-limit/async). */
                JSShape *sh = obj->shape;
                JSProperty *prop = obj->prop;
                JSValue pval = JS_UNDEFINED;
                void *sr_free = NULL;
                void *pfd = qjs_hybrid_take_promise_func_data(obj, &pval, &sr_free);

                obj->free_mark = 1;
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                if (prop && !qjs_inline_property_current(obj))
                    js_hybrid_free_rt_batched(rt, prop, &stack, &freed_count, &freed_size);
#else
                if (prop)
                    js_hybrid_free_rt_batched(rt, prop, &stack, &freed_count, &freed_size);
#endif
                if (likely(pfd != NULL)) {
                    if (sr_free)
                        js_hybrid_free_rt_batched(rt, sr_free, &stack, &freed_count, &freed_size);
                    js_hybrid_drop_val_fast(rt, pval, &next_cur, &stack, &freed_count, &freed_size);
                    js_hybrid_free_rt_batched(rt, pfd, &stack, &freed_count, &freed_size);
                }
#ifdef QJS_PROPERTY_IC
                {
                    int32_t sh_rc = --JS_REF_COUNT(sh);
                    if (unlikely(sh_rc <= (int32_t)js_property_ic_shape_refs(sh))) {
                        js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                        rt->hybrid_free_stack = stack;
                        if (sh_rc <= 0)
                            js_free_shape0(rt, sh);
                        else if ((uint32_t)sh_rc == js_property_ic_shape_refs(sh))
                            js_property_ic_shape_released(rt, sh);
                        stack = rt->hybrid_free_stack;
                    }
                }
#else
                if (unlikely(--JS_REF_COUNT(sh) <= 0)) {
                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                    rt->hybrid_free_stack = stack;
                    js_free_shape0(rt, sh);
                    stack = rt->hybrid_free_stack;
                }
#endif
                js_hybrid_free_rt_batched(rt, obj, &stack, &freed_count, &freed_size);
                if (unlikely(report))
                    fast_frees++;
            } else {
                js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                rt->hybrid_free_stack = stack;
                init_list_head(&cur->link);
                free_gc_object(rt, cur);
                stack = rt->hybrid_free_stack;
            }
        } else {
            js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
            rt->hybrid_free_stack = stack;
            init_list_head(&cur->link);
            free_gc_object(rt, cur);
            stack = rt->hybrid_free_stack;
        }

#if defined(QJS_TJIT_ARCH_OK)
    next_unlinked_node:;
#endif
        if (next_cur) {
            cur = next_cur;
            if (stack)
                QJS_HYBRID_PREFETCH(stack);
        } else {
            cur = stack;
            if (!cur)
                break;
            stack = (JSGCObjectHeader *)cur->link.next;
            if (stack)
                QJS_HYBRID_PREFETCH(stack);
        }
        /* Checked only after confirming a cascading child exists (0 instructions for leaves). */
        if (unlikely(step_budget != 0 && ++steps >= step_budget && defer_cap != 0 && !rt->in_free &&
                     rt->hybrid_deferred_free_count < defer_cap)) {
            JSGCObjectHeader *sync_stack = NULL;
            JSGCObjectHeader *node = cur;
            cur->link.next = (struct list_head *)stack;
            stack = NULL;
            while (node) {
                JSGCObjectHeader *next_node = (JSGCObjectHeader *)node->link.next;
                if (rt->hybrid_deferred_free_count < defer_cap && js_hybrid_can_defer_obj(node)) {
                    node->link.next = (struct list_head *)rt->hybrid_deferred_free_stack;
                    rt->hybrid_deferred_free_stack = node;
                    rt->hybrid_deferred_free_count++;
                } else {
                    node->link.next = (struct list_head *)sync_stack;
                    sync_stack = node;
                }
                node = next_node;
            }
            if (!sync_stack)
                break;
            cur = sync_stack;
            stack = (JSGCObjectHeader *)cur->link.next;
            steps = step_budget;
        }
    }

    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
    rt->hybrid_free_stack = NULL;
    rt->hybrid_free_active = 0;
    rt->gc_phase = JS_GC_PHASE_NONE;
    if (unlikely(report))
        rt->hybrid_gc_fast_frees += fast_frees;
    return steps + 1u;
}

static no_inline QJS_HYBRID_HOT void js_hybrid_free_object_root(JSRuntime *rt,
                                                                JSGCObjectHeader *root)
{
    list_del(&root->link);
    root->link.next = NULL;
    (void)js_hybrid_free_unlinked_loop(rt, root, rt->hybrid_sync_free_budget,
                                       rt->hybrid_max_deferred_objs);
}

static no_inline uint32_t js_hybrid_drain_deferred_free(JSRuntime *rt, uint32_t max_steps)
{
    uint32_t drained = 0;
    if (!rt->hybrid_deferred_free_stack || rt->gc_phase != JS_GC_PHASE_NONE ||
        rt->hybrid_draining_deferred) {
        return 0;
    }
    rt->hybrid_draining_deferred = 1;
    while (rt->hybrid_deferred_free_stack != NULL) {
        JSGCObjectHeader *node = rt->hybrid_deferred_free_stack;
        uint32_t budget = 0;
        uint32_t defer_cap = 0;
        rt->hybrid_deferred_free_stack = (JSGCObjectHeader *)node->link.next;
        node->link.next = NULL;
        if (rt->hybrid_deferred_free_count > 0)
            rt->hybrid_deferred_free_count--;
        if (max_steps > 0) {
            budget = (drained < max_steps) ? (max_steps - drained) : 1u;
            defer_cap = rt->hybrid_max_deferred_objs;
        }
        drained += js_hybrid_free_unlinked_loop(rt, node, budget, defer_cap);
        if (max_steps > 0 && drained >= max_steps)
            break;
    }
    rt->hybrid_draining_deferred = 0;
    return drained;
}

#define JS_HYBRID_FULL_DECREF_HDR(rt_, hdr_)                                                       \
    do {                                                                                           \
        JSGCObjectHeader *_p = (hdr_);                                                             \
        assert(JS_REF_COUNT(_p) > 0);                                                              \
        JS_REF_COUNT(_p)--;                                                                        \
        if (JS_REF_COUNT(_p) == 0 && JS_GC_MARK(_p) == 1) {                                        \
            list_del(&_p->link);                                                                   \
            list_add_tail(&_p->link, &(rt_)->tmp_obj_list);                                        \
        }                                                                                          \
    } while (0)

#define JS_HYBRID_FULL_SCAN1_HDR(rt_, hdr_)                                                        \
    do {                                                                                           \
        JSGCObjectHeader *_p = (hdr_);                                                             \
        JS_REF_COUNT(_p)++;                                                                        \
        if (JS_REF_COUNT(_p) == 1) {                                                               \
            list_del(&_p->link);                                                                   \
            list_add_tail(&_p->link, &(rt_)->gc_obj_list);                                         \
            JS_GC_MARK(_p) = 0;                                                                    \
        }                                                                                          \
    } while (0)

#define JS_HYBRID_FULL_SCAN2_HDR(rt_, hdr_)                                                        \
    do {                                                                                           \
        (void)(rt_);                                                                               \
        JS_REF_COUNT((hdr_))++;                                                                    \
    } while (0)

#define JS_HYBRID_MINOR_DECREF_HDR(rt_, hdr_)                                                      \
    do {                                                                                           \
        JSGCObjectHeader *_p = (hdr_);                                                             \
        if (JS_HYBRID_YOUNG(_p)) {                                                                 \
            assert(JS_REF_COUNT(_p) > 0);                                                          \
            JS_REF_COUNT(_p)--;                                                                    \
            if (JS_REF_COUNT(_p) == 0 && JS_GC_MARK(_p) == 1) {                                    \
                list_del(&_p->link);                                                               \
                list_add_tail(&_p->link, &(rt_)->tmp_obj_list);                                    \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define JS_HYBRID_MINOR_SCAN1_HDR(rt_, hdr_)                                                       \
    do {                                                                                           \
        JSGCObjectHeader *_p = (hdr_);                                                             \
        if (JS_HYBRID_YOUNG(_p)) {                                                                 \
            JS_REF_COUNT(_p)++;                                                                    \
            if (JS_REF_COUNT(_p) == 1) {                                                           \
                list_del(&_p->link);                                                               \
                list_add_tail(&_p->link, &(rt_)->gc_obj_list);                                     \
                JS_GC_MARK(_p) = 0;                                                                \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define JS_HYBRID_MINOR_SCAN2_HDR(rt_, hdr_)                                                       \
    do {                                                                                           \
        JSGCObjectHeader *_p = (hdr_);                                                             \
        if (JS_HYBRID_YOUNG(_p))                                                                   \
            JS_REF_COUNT(_p)++;                                                                    \
    } while (0)

#ifdef QJS_PROPERTY_IC
#define JS_HYBRID_SHAPE_HAS_STRONG_PROTO(sh_)                                                      \
    ((sh_)->proto != NULL && !((sh_)->is_hashed & JS_IC_PROTO_WEAK))
#else
#define JS_HYBRID_SHAPE_HAS_STRONG_PROTO(sh_) ((sh_)->proto != NULL)
#endif

#define JS_HYBRID_DEFINE_WALKER(name_, action_, fallback_fn_)                                      \
    static inline void name_(JSRuntime *rt, JSGCObjectHeader *gp)                                  \
    {                                                                                              \
        if (likely(JS_GC_TYPE(gp) == JS_GC_OBJ_TYPE_JS_OBJECT)) {                                  \
            JSObject *p = (JSObject *)gp;                                                          \
            uint16_t cid = p->class_id;                                                            \
            if (likely(((uint16_t)(cid - JS_CLASS_OBJECT) <= (JS_CLASS_ARRAY - JS_CLASS_OBJECT) || \
                        cid == JS_CLASS_BYTECODE_FUNCTION) &&                                      \
                       !p->first_weak_ref)) {                                                      \
                JSShape *sh = p->shape;                                                            \
                JSShapeProperty *prs = get_shape_prop(sh);                                         \
                JSProperty *props = p->prop;                                                       \
                int i, prop_count = sh->prop_count;                                                \
                action_(rt, &sh->header);                                                          \
                for (i = 0; i < prop_count; i++) {                                                 \
                    if (likely(prs[i].atom != JS_ATOM_NULL)) {                                     \
                        uint8_t flags = prs[i].flags;                                              \
                        if (unlikely(flags & JS_PROP_TMASK)) {                                     \
                            if ((flags & JS_PROP_TMASK) == JS_PROP_GETSET) {                       \
                                if (props[i].u.getset.getter)                                      \
                                    action_(rt, &props[i].u.getset.getter->header);                \
                                if (props[i].u.getset.setter)                                      \
                                    action_(rt, &props[i].u.getset.setter->header);                \
                            } else if ((flags & JS_PROP_TMASK) == JS_PROP_VARREF) {                \
                                if (props[i].u.var_ref->is_detached ||                             \
                                    props[i].u.var_ref->is_coro)                                   \
                                    action_(rt, &props[i].u.var_ref->header);                      \
                            } else if ((flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {              \
                                js_autoinit_mark(rt, &props[i], (fallback_fn_));                   \
                            }                                                                      \
                        } else {                                                                   \
                            JSValue v = props[i].u.value;                                          \
                            if ((uint32_t)(JS_VALUE_GET_TAG(v) - JS_TAG_FUNCTION_BYTECODE) <=      \
                                1u) {                                                              \
                                action_(rt, (JSGCObjectHeader *)JS_VALUE_GET_PTR(v));              \
                            }                                                                      \
                        }                                                                          \
                    }                                                                              \
                }                                                                                  \
                if (cid == JS_CLASS_ARRAY) {                                                       \
                    uint32_t j, acount = p->u.array.count;                                         \
                    JSValue *vals = p->u.array.u.values;                                           \
                    for (j = 0; j < acount; j++) {                                                 \
                        JSValue v = vals[j];                                                       \
                        if ((uint32_t)(JS_VALUE_GET_TAG(v) - JS_TAG_FUNCTION_BYTECODE) <= 1u) {    \
                            action_(rt, (JSGCObjectHeader *)JS_VALUE_GET_PTR(v));                  \
                        }                                                                          \
                    }                                                                              \
                } else if (cid == JS_CLASS_BYTECODE_FUNCTION) {                                    \
                    JSFunctionBytecode *b = p->u.func.function_bytecode;                           \
                    if (p->u.func.home_object)                                                     \
                        action_(rt, &p->u.func.home_object->header);                               \
                    if (likely(b != NULL)) {                                                       \
                        JSVarRef **var_refs = p->u.func.var_refs;                                  \
                        if (var_refs) {                                                            \
                            int k, nrefs = b->closure_var_count;                                   \
                            for (k = 0; k < nrefs; k++) {                                          \
                                JSVarRef *vr = var_refs[k];                                        \
                                if (vr && (vr->is_detached || vr->is_coro))                        \
                                    action_(rt, &vr->header);                                      \
                            }                                                                      \
                        }                                                                          \
                        action_(rt, &b->header);                                                   \
                    }                                                                              \
                }                                                                                  \
                return;                                                                            \
            }                                                                                      \
        } else if (JS_GC_TYPE(gp) == JS_GC_OBJ_TYPE_SHAPE) {                                       \
            JSShape *sh = (JSShape *)gp;                                                           \
            if (JS_HYBRID_SHAPE_HAS_STRONG_PROTO(sh)) {                                            \
                action_(rt, &sh->proto->header);                                                   \
            }                                                                                      \
            return;                                                                                \
        } else if (JS_GC_TYPE(gp) == JS_GC_OBJ_TYPE_VAR_REF) {                                     \
            JSVarRef *var_ref = (JSVarRef *)gp;                                                    \
            assert(gp != &rt->hybrid_gc_boundary.node);                                            \
            if (var_ref->is_detached) {                                                            \
                JSValue v = *var_ref->pvalue;                                                      \
                if ((uint32_t)(JS_VALUE_GET_TAG(v) - JS_TAG_FUNCTION_BYTECODE) <= 1u)              \
                    action_(rt, (JSGCObjectHeader *)JS_VALUE_GET_PTR(v));                          \
            } else {                                                                               \
                assert(var_ref->is_coro);                                                          \
                action_(rt, var_ref->stack_frame->cur_gc_obj);                                     \
            }                                                                                      \
            return;                                                                                \
        }                                                                                          \
        mark_children(rt, gp, (fallback_fn_));                                                     \
    }

static void js_hybrid_minor_decref_child(JSRuntime *rt, JSGCObjectHeader *p)
{
    JS_HYBRID_MINOR_DECREF_HDR(rt, p);
}

static void js_hybrid_minor_scan_incref_child(JSRuntime *rt, JSGCObjectHeader *p)
{
    JS_HYBRID_MINOR_SCAN1_HDR(rt, p);
}

static void js_hybrid_minor_scan_incref_child2(JSRuntime *rt, JSGCObjectHeader *p)
{
    JS_HYBRID_MINOR_SCAN2_HDR(rt, p);
}

JS_HYBRID_DEFINE_WALKER(js_hybrid_walk_full_decref, JS_HYBRID_FULL_DECREF_HDR, gc_decref_child)
JS_HYBRID_DEFINE_WALKER(js_hybrid_walk_full_scan1, JS_HYBRID_FULL_SCAN1_HDR, gc_scan_incref_child)
JS_HYBRID_DEFINE_WALKER(js_hybrid_walk_full_scan2, JS_HYBRID_FULL_SCAN2_HDR, gc_scan_incref_child2)
JS_HYBRID_DEFINE_WALKER(js_hybrid_walk_minor_decref, JS_HYBRID_MINOR_DECREF_HDR,
                        js_hybrid_minor_decref_child)
JS_HYBRID_DEFINE_WALKER(js_hybrid_walk_minor_scan1, JS_HYBRID_MINOR_SCAN1_HDR,
                        js_hybrid_minor_scan_incref_child)
JS_HYBRID_DEFINE_WALKER(js_hybrid_walk_minor_scan2, JS_HYBRID_MINOR_SCAN2_HDR,
                        js_hybrid_minor_scan_incref_child2)

static no_inline void js_hybrid_full_decref(JSRuntime *rt)
{
    struct list_head *el, *el1;
    JSGCObjectHeader *p;

    init_list_head(&rt->tmp_obj_list);
    list_for_each_safe(el, el1, &rt->gc_obj_list)
    {
        QJS_HYBRID_PREFETCH(el1);
        p = list_entry(el, JSGCObjectHeader, link);
        assert(JS_GC_MARK(p) == 0);
        js_hybrid_walk_full_decref(rt, p);
        JS_GC_MARK(p) = 1;
        if (JS_REF_COUNT(p) == 0) {
            list_del(&p->link);
            list_add_tail(&p->link, &rt->tmp_obj_list);
        }
    }
}

static no_inline void js_hybrid_full_scan(JSRuntime *rt)
{
    struct list_head *el;
#ifdef QJS_PROPERTY_IC
    struct list_head *ic_cursor;
#endif
    JSGCObjectHeader *p;

#ifdef QJS_PROPERTY_IC
    rt->property_ic_gc_mode |= JS_IC_GC_SCAN;
#endif
    list_for_each(el, &rt->gc_obj_list)
    {
        QJS_HYBRID_PREFETCH(el->next);
        p = list_entry(el, JSGCObjectHeader, link);
        assert(JS_REF_COUNT(p) > 0);
        JS_GC_MARK(p) = 0;
        js_hybrid_walk_full_scan1(rt, p);
    }
#ifdef QJS_PROPERTY_IC
    if (!list_empty(&rt->tmp_obj_list)) {
        ic_cursor = rt->gc_obj_list.prev;
        while (js_property_ic_gc_propagate(rt, gc_scan_incref_child)) {
            while (ic_cursor->next != &rt->gc_obj_list) {
                ic_cursor = ic_cursor->next;
                p = list_entry(ic_cursor, JSGCObjectHeader, link);
                js_hybrid_walk_full_scan1(rt, p);
            }
        }
    }
    js_property_ic_gc_restore(rt);
    rt->property_ic_gc_mode &= ~JS_IC_GC_SCAN;
#endif
#ifdef QJS_PROPERTY_IC
    bool has_dead_shape = false;
#endif
    list_for_each(el, &rt->tmp_obj_list)
    {
        p = list_entry(el, JSGCObjectHeader, link);
#ifdef QJS_PROPERTY_IC
        if (JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_SHAPE && js_property_ic_shape_refs((JSShape *)p) != 0)
            has_dead_shape = true;
#endif
        js_hybrid_walk_full_scan2(rt, p);
    }
#ifdef QJS_PROPERTY_IC
    if (has_dead_shape || rt->property_ic_epoch == 0 ||
        rt->property_ic_epoch != rt->hybrid_last_pruned_ic_epoch) {
        rt->gc_phase = JS_GC_PHASE_REMOVE_CYCLES;
        js_property_ic_gc_prune(rt);
        rt->gc_phase = JS_GC_PHASE_NONE;
        rt->hybrid_last_pruned_ic_epoch = rt->property_ic_epoch;
    }
#endif
}

static QJS_HYBRID_INLINE void
js_hybrid_free_rt_batched_cycle(JSRuntime *rt, void *ptr, size_t *freed_count, size_t *freed_size)
{
    if (likely(ptr != NULL)) {
        JSMallocBlockHeader *b = container_of(ptr, JSMallocBlockHeader, user_data);
        if (likely(b->u.block_idx != JS_ARENA_FREE_NIL)) {
            unsigned int block_idx = b->u.block_idx;
            unsigned int block_size_idx = b->block_size_idx;
            unsigned int block_size = arena_block_sizes[block_size_idx];
            size_t free_size = (size_t)block_size - sizeof(JSMallocBlockHeader) + MALLOC_OVERHEAD;
            JSArena *ar =
                (JSArena *)((uint8_t *)b - (size_t)block_size * block_idx - sizeof(JSArena));
            if (likely(ar->n_used_blocks > 1 ||
                       (rt->fast_pool_ok && !rt->malloc_state.malloc_limit &&
                        ar->free_link.next == ar->free_link.prev))) {
#ifdef QJS_DEBUGGER
                qjs_debug_on_heap_entity_free(rt, ptr);
#endif
                QJS_ASAN_CHECK_NOT_POISONED(b->user_data);
                b->u.free_next = ar->first_free_block;
                ar->first_free_block = block_idx;
                QJS_ASAN_POISON_REGION(b->user_data,
                                       (size_t)block_size - sizeof(JSMallocBlockHeader));
                if (unlikely(ar->n_used_blocks == ar->n_blocks))
                    list_add(&ar->free_link, &rt->arena_state.free_arena_list[block_size_idx]);
                ar->n_used_blocks--;
                (*freed_count)++;
                (*freed_size) += free_size;
                return;
            }
        }
    }
    js_hybrid_flush_malloc(rt, freed_count, freed_size);
    js_free_rt(rt, ptr);
}

static QJS_HYBRID_INLINE void js_hybrid_cycle_drop_val(JSRuntime *rt, JSValue v,
                                                       size_t *freed_count, size_t *freed_size)
{
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        void *r = JS_VALUE_GET_PTR(v);
        if (--JS_REF_COUNT(r) <= 0) {
            uint32_t tag = (uint32_t)JS_VALUE_GET_TAG(v);
            if (likely((uint32_t)(tag - (uint32_t)JS_TAG_FUNCTION_BYTECODE) <= 1u)) {
                JSGCObjectHeader *ch = (JSGCObjectHeader *)r;
                if (JS_GC_MARK(ch) == 0) {
                    JS_GC_MARK(ch) = 1;
                    list_del(&ch->link);
                    list_add_tail(&ch->link, &rt->tmp_obj_list);
                }
            } else if (tag == (uint32_t)JS_TAG_STRING) {
                JSString *str = (JSString *)r;
#ifndef ENABLE_DUMPS
                if (likely(!str->atom_type)) {
                    if (likely(str->kind == JS_STRING_KIND_NORMAL)) {
                        js_hybrid_free_rt_batched_cycle(rt, str, freed_count, freed_size);
                        return;
                    }
                    if (str->kind == JS_STRING_KIND_SLICE) {
                        JSStringSlice *slice = (JSStringSlice *)&str[1];
                        JSString *par = slice->parent;
                        if (likely(JS_REF_COUNT(par) > 1)) {
                            JS_REF_COUNT(par)--;
                            js_hybrid_free_rt_batched_cycle(rt, str, freed_count, freed_size);
                            return;
                        }
                    }
                }
#endif
                js_hybrid_flush_malloc(rt, freed_count, freed_size);
                js_free_string0(rt, str);
            } else {
                js_hybrid_flush_malloc(rt, freed_count, freed_size);
                js_free_value_rt(rt, v);
            }
        }
    }
}

static no_inline void js_hybrid_free_cycles(JSRuntime *rt)
{
    struct list_head *el, *el1;
    JSGCObjectHeader *p;
    size_t freed_count = 0, freed_size = 0;

    if (list_empty(&rt->tmp_obj_list)) {
#ifdef QJS_SHARED_SOURCE_OVERLAY
        js_shared_source_shrink_bloated(rt);
#endif
        return;
    }
    if (!(rt->hybrid_gc_mode & JS_HYBRID_MODE_FAST_RC) || js_hybrid_dump_gc_free_enabled(rt)) {
        gc_free_cycles(rt);
        return;
    }

    rt->gc_phase = JS_GC_PHASE_REMOVE_CYCLES;

    for (;;) {
        el = rt->tmp_obj_list.next;
        if (el == &rt->tmp_obj_list)
            break;
        p = list_entry(el, JSGCObjectHeader, link);
        if (likely(JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_JS_OBJECT)) {
            JSObject *obj = (JSObject *)p;
            uint16_t cid = obj->class_id;
            if (likely(((uint16_t)(cid - JS_CLASS_OBJECT) <= (JS_CLASS_ARRAY - JS_CLASS_OBJECT) ||
                        cid == JS_CLASS_BYTECODE_FUNCTION) &&
                       !obj->first_weak_ref && !obj->is_prototype)) {
                JSShape *sh = obj->shape;
                JSProperty *prop = obj->prop;
                uint32_t i, prop_count = (uint32_t)sh->prop_count;

                obj->free_mark = 1;
                if (prop_count) {
                    JSShapeProperty *pr = get_shape_prop(sh);
                    for (i = 0; i < prop_count; i++) {
                        if (unlikely(pr[i].flags & JS_PROP_TMASK)) {
                            js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                            free_property(rt, &prop[i], pr[i].flags);
                        } else {
                            js_hybrid_cycle_drop_val(rt, prop[i].u.value, &freed_count,
                                                     &freed_size);
                        }
                    }
                }
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                if (prop && !qjs_inline_property_current(obj))
                    js_hybrid_free_rt_batched_cycle(rt, prop, &freed_count, &freed_size);
#else
                if (prop)
                    js_hybrid_free_rt_batched_cycle(rt, prop, &freed_count, &freed_size);
#endif
#ifdef QJS_PROPERTY_IC
                {
                    int32_t sh_rc = --JS_REF_COUNT(sh);
                    if (unlikely(sh_rc <= (int32_t)js_property_ic_shape_refs(sh))) {
                        js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                        if (sh_rc <= 0)
                            js_free_shape0(rt, sh);
                        else if ((uint32_t)sh_rc == js_property_ic_shape_refs(sh))
                            js_property_ic_shape_released(rt, sh);
                    }
                }
#else
                if (unlikely(--JS_REF_COUNT(sh) <= 0)) {
                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                    js_free_shape0(rt, sh);
                }
#endif
                obj->shape = NULL;
                obj->prop = NULL;

                if (cid == JS_CLASS_ARRAY) {
                    uint32_t j, acount = obj->u.array.count;
                    JSValue *vals = obj->u.array.u.values;
                    for (j = 0; j < acount; j++) {
                        js_hybrid_cycle_drop_val(rt, vals[j], &freed_count, &freed_size);
                    }
                    if (vals)
                        js_hybrid_free_rt_batched_cycle(rt, vals, &freed_count, &freed_size);
                } else if (cid == JS_CLASS_BYTECODE_FUNCTION) {
                    JSObject *home = obj->u.func.home_object;
                    JSFunctionBytecode *b = obj->u.func.function_bytecode;
                    if (home)
                        js_hybrid_cycle_drop_val(rt, JS_MKPTR(JS_TAG_OBJECT, home), &freed_count,
                                                 &freed_size);
                    if (likely(b != NULL)) {
                        JSVarRef **var_refs = obj->u.func.var_refs;
                        if (var_refs) {
                            int k, nrefs = b->closure_var_count;
                            for (k = 0; k < nrefs; k++) {
                                JSVarRef *vr = var_refs[k];
                                if (likely(vr && JS_REF_COUNT(vr) > 1)) {
                                    --JS_REF_COUNT(vr);
                                } else if (vr && vr->is_detached) {
                                    JS_REF_COUNT(vr) = 0;
                                    js_hybrid_cycle_drop_val(rt, vr->value, &freed_count,
                                                             &freed_size);
                                    list_del(&vr->header.link);
                                    js_hybrid_free_rt_batched_cycle(rt, vr, &freed_count,
                                                                    &freed_size);
                                } else if (vr) {
                                    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
                                    free_var_ref(rt, vr);
                                }
                            }
#ifdef QJS_PROPERTY_IC
                            if (!(obj->turbo_obj_flags & 64))
#endif
                                js_hybrid_free_rt_batched_cycle(rt, var_refs, &freed_count,
                                                                &freed_size);
                        }
                        js_hybrid_cycle_drop_val(rt, JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b),
                                                 &freed_count, &freed_size);
                    }
                }

                obj->class_id = 0;
                obj->u.opaque = NULL;
                obj->u.func.var_refs = NULL;
                obj->u.func.home_object = NULL;

                list_del(&obj->header.link);
                if (JS_REF_COUNT(obj) != 0) {
                    list_add_tail(&obj->header.link, &rt->gc_zero_ref_count_list);
                } else {
                    js_hybrid_free_rt_batched_cycle(rt, obj, &freed_count, &freed_size);
                }
                continue;
            }
            js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
            free_gc_object(rt, p);
        } else if (JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_FUNCTION_BYTECODE) {
            js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
            free_gc_object(rt, p);
        } else {
            list_del(&p->link);
            list_add_tail(&p->link, &rt->gc_zero_ref_count_list);
        }
    }
    rt->gc_phase = JS_GC_PHASE_NONE;

    list_for_each_safe(el, el1, &rt->gc_zero_ref_count_list)
    {
        p = list_entry(el, JSGCObjectHeader, link);
        assert(JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_JS_OBJECT ||
               JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);
        js_hybrid_free_rt_batched_cycle(rt, p, &freed_count, &freed_size);
    }
    js_hybrid_flush_malloc(rt, &freed_count, &freed_size);
    init_list_head(&rt->gc_zero_ref_count_list);
#ifdef QJS_SHARED_SOURCE_OVERLAY
    js_shared_source_shrink_bloated(rt);
#endif
}

#ifdef QJS_PROPERTY_IC
static bool js_hybrid_ic_minor_propagate(JSRuntime *rt, JS_MarkFunc *mark)
{
    JSPropertyIC *ic;
    bool changed = false;
    uint32_t i, j;
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        if (!ic->site_count || !JS_HYBRID_YOUNG(ic->owner) || JS_GC_MARK(ic->owner))
            continue;
        for (i = 0; i < ic->site_count; i++) {
            JSPropertyICSite *site = &ic->sites[i];
            for (j = 0; j < site->count; j++) {
                JSPropertyICWay *way = j ? &site->secondary[j - 1] : &site->primary;
                if (!way->transition || !rt->property_ic_epoch ||
                    way->epoch != rt->property_ic_epoch)
                    continue;
                if (!JS_GC_MARK(way->shape) && JS_GC_MARK(way->transition)) {
                    mark(rt, &way->transition->header);
                    way->kind |= 0x200u;
                    changed = true;
                } else if (JS_GC_MARK(way->shape) && !JS_GC_MARK(way->transition)) {
                    mark(rt, &way->shape->header);
                    way->kind |= 0x100u;
                    changed = true;
                }
            }
        }
    }
    return changed;
}

static void js_hybrid_ic_minor_restore(JSRuntime *rt)
{
    JSPropertyIC *ic;
    uint32_t i, j;
    for (ic = rt->property_ic_list; ic; ic = ic->next) {
        if (!ic->site_count || !JS_HYBRID_YOUNG(ic->owner) || JS_GC_MARK(ic->owner))
            continue;
        for (i = 0; i < ic->site_count; i++) {
            JSPropertyICSite *site = &ic->sites[i];
            for (j = 0; j < site->count; j++) {
                JSPropertyICWay *way = j ? &site->secondary[j - 1] : &site->primary;
                if (way->shape && JS_HYBRID_YOUNG(way->shape) && !(way->kind & 0x100u))
                    JS_REF_COUNT(way->shape)++;
                if (way->transition && JS_HYBRID_YOUNG(way->transition) && !(way->kind & 0x200u))
                    JS_REF_COUNT(way->transition)++;
                way->kind &= 0xffu;
            }
        }
    }
}
#endif

static no_inline void js_hybrid_gc_minor(JSRuntime *rt)
{
    struct list_head *boundary = &rt->hybrid_gc_boundary.node.link;
    struct list_head *el, *el1;
    JSGCObjectHeader *p;
    size_t young_count = 0;
#ifdef QJS_PROPERTY_IC
    struct list_head *ic_cursor;
#endif

    for (el = boundary->next; el != &rt->gc_obj_list; el = el->next) {
        p = list_entry(el, JSGCObjectHeader, link);
        assert(JS_GC_MARK(p) == 0);
        JS_HYBRID_YOUNG(p) = 1;
        young_count++;
    }
    if (!young_count) {
        rt->hybrid_gc_skipped_count++;
        rt->hybrid_gc_minor_since_full++;
        return;
    }

    init_list_head(&rt->tmp_obj_list);

    for (el = boundary->next; el != &rt->gc_obj_list; el = el1) {
        el1 = el->next;
        p = list_entry(el, JSGCObjectHeader, link);
        assert(JS_GC_MARK(p) == 0);
        js_hybrid_walk_minor_decref(rt, p);
        JS_GC_MARK(p) = 1;
        if (JS_REF_COUNT(p) == 0) {
            list_del(&p->link);
            list_add_tail(&p->link, &rt->tmp_obj_list);
        }
    }

#ifdef QJS_PROPERTY_IC
    rt->property_ic_gc_mode |= JS_IC_GC_SCAN;
    bool has_young_live_ic_owner = false;
#endif
    for (el = boundary->next; el != &rt->gc_obj_list; el = el->next) {
        p = list_entry(el, JSGCObjectHeader, link);
        assert(JS_REF_COUNT(p) > 0);
        JS_GC_MARK(p) = 0;
#ifdef QJS_PROPERTY_IC
        if (unlikely(JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_FUNCTION_BYTECODE &&
                     js_property_ic_is_ptr(((JSFunctionBytecode *)p)->property_ic)))
            has_young_live_ic_owner = true;
#endif
        js_hybrid_walk_minor_scan1(rt, p);
    }
#ifdef QJS_PROPERTY_IC
    if (has_young_live_ic_owner) {
        if (!list_empty(&rt->tmp_obj_list)) {
            ic_cursor = rt->gc_obj_list.prev;
            while (js_hybrid_ic_minor_propagate(rt, js_hybrid_minor_scan_incref_child)) {
                while (ic_cursor->next != &rt->gc_obj_list) {
                    ic_cursor = ic_cursor->next;
                    p = list_entry(ic_cursor, JSGCObjectHeader, link);
                    JS_GC_MARK(p) = 0;
                    js_hybrid_walk_minor_scan1(rt, p);
                }
            }
        }
        js_hybrid_ic_minor_restore(rt);
    }
    rt->property_ic_gc_mode &= ~JS_IC_GC_SCAN;
#endif

#ifdef QJS_PROPERTY_IC
    bool has_dead_shape = false;
#endif
    list_for_each(el, &rt->tmp_obj_list)
    {
        p = list_entry(el, JSGCObjectHeader, link);
#ifdef QJS_PROPERTY_IC
        if (JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_SHAPE && js_property_ic_shape_refs((JSShape *)p) != 0)
            has_dead_shape = true;
#endif
        js_hybrid_walk_minor_scan2(rt, p);
    }

    for (el = boundary->next; el != &rt->gc_obj_list; el = el->next) {
        p = list_entry(el, JSGCObjectHeader, link);
        JS_HYBRID_YOUNG(p) = 0;
    }
    list_for_each(el, &rt->tmp_obj_list)
    {
        p = list_entry(el, JSGCObjectHeader, link);
        JS_HYBRID_YOUNG(p) = 0;
    }

    if (!list_empty(&rt->tmp_obj_list)) {
#ifdef QJS_PROPERTY_IC
        if (has_dead_shape || rt->property_ic_epoch == 0) {
            rt->gc_phase = JS_GC_PHASE_REMOVE_CYCLES;
            js_property_ic_gc_prune(rt);
            rt->gc_phase = JS_GC_PHASE_NONE;
            if (rt->property_ic_epoch == 0)
                rt->hybrid_last_pruned_ic_epoch = 0;
        }
#endif
        js_hybrid_free_cycles(rt);
    }
    rt->hybrid_gc_minor_count++;
    rt->hybrid_gc_minor_since_full++;
    js_hybrid_link_boundary_tail(rt);
}

static void js_hybrid_run_full_gc(JSRuntime *rt)
{
    if (unlikely(rt->hybrid_deferred_free_stack && rt->gc_phase == JS_GC_PHASE_NONE))
        js_hybrid_drain_deferred_free(rt, 0);
    qjs_clear_fast_shape_caches(rt);
    js_hybrid_unlink_boundary(rt);
    if (!(rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL)) {
        gc_decref(rt);
        gc_scan(rt);
        gc_free_cycles(rt);
    } else {
        js_hybrid_full_decref(rt);
        js_hybrid_full_scan(rt);
        js_hybrid_free_cycles(rt);
    }
    rt->hybrid_gc_full_count++;
    rt->hybrid_gc_minor_since_full = 0;
    rt->hybrid_gc_full_pending = 0;
    rt->hybrid_gc_full_malloc = rt->malloc_state.malloc_size;
    js_hybrid_link_boundary_tail(rt);
    js_arena_backing_purge(rt);
}

static inline size_t js_hybrid_sat_add(size_t a, size_t b)
{
    return (a > SIZE_MAX - b) ? SIZE_MAX : (a + b);
}

static inline size_t js_hybrid_full_cap(size_t base)
{
    if (base < (256u * 1024u))
        base = 256u * 1024u;
    size_t full_step = js_hybrid_sat_add(base >> 1, base >> 2);
    if (full_step > (32u * 1024u * 1024u))
        full_step = 32u * 1024u * 1024u;
    size_t full_cap = js_hybrid_sat_add(base, full_step);
    size_t min_full_cap = js_hybrid_sat_add(base, (512u * 1024u) + (256u * 1024u));
    return full_cap < min_full_cap ? min_full_cap : full_cap;
}

static inline size_t js_hybrid_next_threshold(JSRuntime *rt, size_t after, size_t min_step)
{
    /* Cap the young-gen step on large heaps so dead cyclic subtrees are reclaimed
     * while still cache-hot rather than ballooning RSS by 50+ MiB between GCs. */
    size_t step = after >> 1;
    if (step > (24u * 1024u * 1024u))
        step = 24u * 1024u * 1024u;
    size_t base_next = js_hybrid_sat_add(after, step);
    size_t next = step < min_step ? js_hybrid_sat_add(after, min_step) : base_next;
    size_t lim = rt->malloc_state.malloc_limit;
    if (lim != 0 && next >= lim) {
        if (lim > js_hybrid_sat_add(after, 32u * 1024u)) {
            size_t pre_step = (lim - after) >> 1;
            if (pre_step < (16u * 1024u))
                pre_step = 16u * 1024u;
            next = js_hybrid_sat_add(after, pre_step);
            if (next >= lim)
                next = lim - 1u;
        } else if (lim > after) {
            size_t rem = lim - after;
            next = after + (rem >> 1);
            if (next >= lim)
                next = lim - 1u;
        } else {
            next = base_next;
        }
    }
    return next;
}

static inline size_t js_hybrid_next_threshold_post_full(JSRuntime *rt, size_t before,
                                                        size_t prev_thresh, size_t after,
                                                        size_t min_step)
{
    size_t base_next = js_hybrid_sat_add(after, after >> 1);
    size_t lim = rt->malloc_state.malloc_limit;
    if (lim != 0 && after >= before &&
        (lim <= js_hybrid_sat_add(after, 32u * 1024u) || before <= prev_thresh)) {
        /* Full GC reclaimed 0 bytes in the tight tail or after an oversized allocation
         * crossed prev_thresh without growing the heap: back off to base_next (>= lim)
         * so repeated try/catch OOM retries fail in O(1) instead of Zeno-spinning Full GC. */
        return base_next;
    }
    return js_hybrid_next_threshold(rt, after, min_step);
}

static void js_hybrid_on_set_memory_limit(JSRuntime *rt)
{
    if ((rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL) && rt->malloc_gc_threshold != (size_t)-1 &&
        rt->malloc_state.malloc_limit != 0 &&
        rt->malloc_gc_threshold >= rt->malloc_state.malloc_limit) {
        size_t clamped = js_hybrid_next_threshold(rt, rt->malloc_state.malloc_size, 512u * 1024u);
        if (clamped < rt->malloc_gc_threshold)
            rt->malloc_gc_threshold = clamped;
    }
}

static inline size_t js_hybrid_frame_next_threshold(size_t after_m, size_t emergency_cap,
                                                    size_t lim, bool *must_run_full)
{
    size_t step_m = after_m >> 2;
    size_t next_m;
    if (step_m < (512u * 1024u))
        step_m = 512u * 1024u;
    next_m = js_hybrid_sat_add(after_m, step_m);
    if (next_m > emergency_cap)
        next_m = emergency_cap;
    if (lim != 0) {
        /* Never push malloc_gc_threshold past malloc_limit or skip the near_limit safety valve. */
        if (next_m >= lim || js_hybrid_sat_add(next_m, next_m >> 2) > lim) {
            if (lim > js_hybrid_sat_add(after_m, 32u * 1024u)) {
                size_t pre_step = (lim - after_m) >> 1;
                if (pre_step < (16u * 1024u))
                    pre_step = 16u * 1024u;
                next_m = js_hybrid_sat_add(after_m, pre_step);
                if (next_m >= lim)
                    next_m = lim - 1u;
            } else {
                *must_run_full = true;
                return next_m;
            }
        }
    }
    *must_run_full = false;
    return next_m;
}

static no_inline void js_hybrid_trigger_gc_slow(JSRuntime *rt)
{
    if (unlikely(rt->gc_phase != JS_GC_PHASE_NONE || rt->in_free))
        return;
#ifdef ENABLE_DUMPS // JS_DUMP_GC
    if (check_dump_flag(rt, JS_DUMP_GC)) {
        printf("GC: size=%zd\n", rt->malloc_state.malloc_size);
    }
#endif
#ifdef FORCE_GC_AT_MALLOC
    if (0)
        js_hybrid_gc_minor(rt);
    JS_RunGC(rt);
    rt->malloc_gc_threshold = rt->malloc_state.malloc_size + (rt->malloc_state.malloc_size >> 1);
#else
    if (!(rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL)) {
        JS_RunGC(rt);
        rt->malloc_gc_threshold =
            rt->malloc_state.malloc_size + (rt->malloc_state.malloc_size >> 1);
    } else if (!rt->hybrid_gc_boundary_linked) {
        size_t before = rt->malloc_state.malloc_size;
        size_t prev_thresh = rt->malloc_gc_threshold;
        JS_RunGC(rt);
        rt->malloc_gc_threshold = js_hybrid_next_threshold_post_full(
            rt, before, prev_thresh, rt->malloc_state.malloc_size, 512u * 1024u);
    } else {
        size_t before = rt->malloc_state.malloc_size;
        size_t prev_thresh = rt->malloc_gc_threshold;
        size_t lim = rt->malloc_state.malloc_limit;
        size_t base = rt->hybrid_gc_full_malloc;
        bool small_old_gen = base < (1024u * 1024u);
        if (base < (256u * 1024u))
            base = 256u * 1024u;
        size_t full_cap = js_hybrid_full_cap(base);
        size_t emergency_cap = js_hybrid_sat_add(full_cap, full_cap >> 1);
        size_t min_emergency_cap = js_hybrid_sat_add(js_hybrid_sat_add(base, base), 1024u * 1024u);
        if (emergency_cap < min_emergency_cap)
            emergency_cap = min_emergency_cap;
        bool near_limit = (lim != 0 && js_hybrid_sat_add(before, before >> 2) > lim);
        if (unlikely(rt->hybrid_deferred_free_stack != NULL)) {
            /* G1.5-3: Reclaim pending deferred subtrees before Minor/Full GC to avoid
             * promoting dead young subtrees (and young cycles) into old generation. */
            if (near_limit || before > emergency_cap)
                js_hybrid_drain_deferred_free(rt, 0);
            else
                js_hybrid_drain_deferred_free(rt, 1024u);
            before = rt->malloc_state.malloc_size;
            if (before <= rt->malloc_gc_threshold)
                return;
            near_limit = (lim != 0 && js_hybrid_sat_add(before, before >> 2) > lim);
        }
        bool defer_full = (rt->hybrid_gc_in_frame != 0 && !near_limit && before <= emergency_cap);
        uint32_t skip = (rt->hybrid_gc_mode >> JS_HYBRID_SKIP_SHIFT) & JS_HYBRID_SKIP_MASK;
        uint32_t streak = (rt->hybrid_gc_mode >> JS_HYBRID_STREAK_SHIFT) & JS_HYBRID_STREAK_MASK;
        if (defer_full && (skip > 0u || small_old_gen || rt->hybrid_gc_minor_since_full >= 12 ||
                           before > full_cap)) {
            bool must_run_full = false;
            size_t next_m;
            if (rt->hybrid_gc_boundary.node.link.next != &rt->gc_obj_list)
                js_hybrid_gc_minor(rt);
            next_m = js_hybrid_frame_next_threshold(rt->malloc_state.malloc_size, emergency_cap,
                                                    lim, &must_run_full);
            if (must_run_full) {
                JS_RunGC(rt);
                rt->malloc_gc_threshold = js_hybrid_next_threshold_post_full(
                    rt, before, prev_thresh, rt->malloc_state.malloc_size, 512u * 1024u);
            } else {
                rt->hybrid_gc_full_pending = 1;
                rt->malloc_gc_threshold = next_m;
            }
        } else if (skip > 0u) {
            rt->hybrid_gc_mode = (rt->hybrid_gc_mode & JS_HYBRID_MODE_FLAGS_MASK) |
                                 ((skip - 1u) << JS_HYBRID_SKIP_SHIFT) |
                                 (streak << JS_HYBRID_STREAK_SHIFT);
            JS_RunGC(rt);
            rt->malloc_gc_threshold = js_hybrid_next_threshold_post_full(
                rt, before, prev_thresh, rt->malloc_state.malloc_size, 512u * 1024u);
        } else if (small_old_gen || rt->hybrid_gc_minor_since_full >= 12 || near_limit ||
                   before > full_cap) {
            JS_RunGC(rt);
            /* Bound heap growth uniformly across all platforms after a full collection. */
            rt->malloc_gc_threshold = js_hybrid_next_threshold_post_full(
                rt, before, prev_thresh, rt->malloc_state.malloc_size, 512u * 1024u);
        } else {
            if (defer_full && before <= full_cap) {
                /* Active render frame below full_cap safety line: soft-defer young-gen collection
                 * to the upcoming endFrame() -> QJS_RunGCIdle VSync idle window instead of stalling
                 * the UI frame mid-render. If allocations continue past full_cap in the same frame,
                 * the branch above safely runs Minor GC and marks full_pending. */
                size_t defer_thresh = js_hybrid_sat_add(before, before >> 3);
                if (defer_thresh > full_cap)
                    defer_thresh = full_cap;
                if (lim != 0 && defer_thresh >= lim)
                    defer_thresh = before;
                if (defer_thresh > rt->malloc_gc_threshold) {
                    rt->malloc_gc_threshold = defer_thresh;
                    return;
                }
            }
            size_t after;
            js_hybrid_gc_minor(rt);
            after = rt->malloc_state.malloc_size;
            if (after >= base + (base >> 2) + (base >> 3) && after >= before - (before >> 3)) {
                if (defer_full) {
                    bool must_run_full = false;
                    size_t next_m =
                        js_hybrid_frame_next_threshold(after, emergency_cap, lim, &must_run_full);
                    if (must_run_full) {
                        JS_RunGC(rt);
                        rt->malloc_gc_threshold = js_hybrid_next_threshold_post_full(
                            rt, before, prev_thresh, rt->malloc_state.malloc_size, 512u * 1024u);
                    } else {
                        rt->hybrid_gc_full_pending = 1;
                        rt->malloc_gc_threshold = next_m;
                    }
                } else {
                    /* Minor collection at ~1.5x base reclaimed < 12.5% and left the heap
                     * >= 1.375x post-full baseline: live working set growth or old-gen cycles
                     * dominate, so promote immediately and back off minor probes (1 -> 2 -> 4). */
                    uint32_t next_streak = streak < 3u ? streak + 1u : 3u;
                    uint32_t next_skip = 1u << (next_streak - 1u);
                    rt->hybrid_gc_mode = (rt->hybrid_gc_mode & JS_HYBRID_MODE_FLAGS_MASK) |
                                         (next_skip << JS_HYBRID_SKIP_SHIFT) |
                                         (next_streak << JS_HYBRID_STREAK_SHIFT);
                    JS_RunGC(rt);
                    rt->malloc_gc_threshold = js_hybrid_next_threshold_post_full(
                        rt, before, prev_thresh, rt->malloc_state.malloc_size, 512u * 1024u);
                }
            } else {
                if (streak || skip)
                    rt->hybrid_gc_mode &= JS_HYBRID_MODE_FLAGS_MASK;
                if (after <= base + (base >> 3)) {
                    size_t next_thresh = js_hybrid_next_threshold(rt, after, 256u * 1024u);
                    if (next_thresh > full_cap)
                        next_thresh = full_cap;
                    rt->malloc_gc_threshold = next_thresh;
                } else {
                    size_t minor_step = after >> 2;
                    if (minor_step > (16u * 1024u * 1024u))
                        minor_step = 16u * 1024u * 1024u;
                    size_t next_thresh = js_hybrid_sat_add(after, minor_step);
                    size_t cap_thresh = full_cap;
                    size_t min_step_q = after >> 3;
                    if (min_step_q > (8u * 1024u * 1024u))
                        min_step_q = 8u * 1024u * 1024u;
                    size_t min_thresh = js_hybrid_sat_add(after, min_step_q);
                    if (next_thresh > cap_thresh)
                        next_thresh = cap_thresh;
                    if (next_thresh < min_thresh)
                        next_thresh = min_thresh;
                    rt->malloc_gc_threshold = next_thresh;
                }
            }
        }
    }
#endif
}

static inline uint64_t js_hybrid_now_us(void)
{
    return js__hrtime_ns() / 1000u;
}

static inline uint64_t js_hybrid_estimate_full_gc_us(JSRuntime *rt, uint64_t budget_us)
{
    uint64_t est = rt->hybrid_full_gc_ema_us;
    if (est == 0 && budget_us > 0) {
        /* G1.5-5: Conservative cold-start estimate (~1 us per 16 allocs + 1 us per 8 KiB)
         * so a large resident tree never blows the first VSync idle window before EMA warms up. */
        est = ((uint64_t)rt->malloc_state.malloc_count >> 4) +
              ((uint64_t)rt->malloc_state.malloc_size >> 13);
    }
    return est;
}

static int js_hybrid_run_gc_idle(JSRuntime *rt, uint64_t budget_us)
{
    uint64_t start_us;
    if (rt->gc_phase != JS_GC_PHASE_NONE || rt->in_free || rt->hybrid_draining_deferred)
        return 1; /* QJS_GC_IDLE_MORE_WORK */

    start_us = js_hybrid_now_us();

    /* Phase 1: Drain deferred_free_stack in small bounded chunks (64 objects/slice). */
    while (rt->hybrid_deferred_free_stack != NULL) {
        js_hybrid_drain_deferred_free(rt, 64u);
        if (budget_us > 0 && rt->hybrid_deferred_free_stack != NULL) {
            if (js_hybrid_now_us() - start_us >= budget_us)
                return 1; /* QJS_GC_IDLE_MORE_WORK */
        }
    }

    /* Phase 2: Fast young-gen Minor GC if young objects exist and Full GC won't run right away.
     * Guard on elapsed <= budget_us / 2 so Phase 2 does not start right at the end of a tight
     * VSync slice and overshoot budget_us. Under bounded 60 Hz VSync ticks (budget_us > 0),
     * apply a young-gen hysteresis gate so continuous async workloads do not trigger 60 Hz
     * premature promotions of in-flight temporary objects into Old Gen. */
    if ((rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL) && rt->hybrid_gc_boundary_linked &&
        rt->hybrid_gc_boundary.node.link.next != &rt->gc_obj_list) {
        bool run_minor = (budget_us == 0);
        if (!run_minor) {
            size_t cur_m = rt->malloc_state.malloc_size;
            size_t full_cap = js_hybrid_full_cap(rt->hybrid_gc_full_malloc);
            if (!rt->hybrid_gc_full_pending && cur_m >= full_cap) {
                run_minor = true;
            } else if (rt->malloc_gc_threshold != (size_t)-1 && cur_m >= rt->malloc_gc_threshold) {
                run_minor = true;
            } else if ((!rt->hybrid_gc_full_pending && rt->hybrid_gc_last_minor_us == 0) ||
                       ((!rt->hybrid_gc_full_pending || budget_us >= 1000u) &&
                        rt->hybrid_gc_last_minor_us != 0 &&
                        (js_hybrid_now_us() - rt->hybrid_gc_last_minor_us) >= 1000000u)) {
                run_minor = true;
            }
        }
        uint64_t elapsed = run_minor ? (js_hybrid_now_us() - start_us) : 0;
        if (run_minor && (budget_us == 0 || elapsed <= (budget_us >> 1))) {
            uint64_t rem = (budget_us == 0) ? UINT64_MAX : (budget_us - elapsed);
            uint64_t est = js_hybrid_estimate_full_gc_us(rt, budget_us);
            if (!rt->hybrid_gc_full_pending || (budget_us > 0 && est > rem)) {
                uint8_t prev_minor_since = rt->hybrid_gc_minor_since_full;
                js_hybrid_gc_minor(rt);
                rt->hybrid_gc_last_minor_us = js_hybrid_now_us();
                {
                    size_t after = rt->malloc_state.malloc_size;
                    size_t base = rt->hybrid_gc_full_malloc;
                    if (base < (256u * 1024u))
                        base = 256u * 1024u;
                    /* Opportunistic VSync idle sweeps on flat/near-baseline heaps (< 1.25x base)
                     * must not artificially inflate the 12-wave Old-Gen escalation counter. */
                    if (after <= base + (base >> 2))
                        rt->hybrid_gc_minor_since_full = prev_minor_since;
                    if (rt->malloc_gc_threshold != (size_t)-1) {
                        size_t full_cap = js_hybrid_full_cap(base);
                        if (after >= full_cap) {
                            bool dummy_full = false;
                            size_t emergency_cap = js_hybrid_sat_add(full_cap, full_cap >> 1);
                            size_t min_emergency =
                                js_hybrid_sat_add(js_hybrid_sat_add(base, base), 1024u * 1024u);
                            if (emergency_cap < min_emergency)
                                emergency_cap = min_emergency;
                            rt->hybrid_gc_full_pending = 1;
                            size_t next_t = js_hybrid_frame_next_threshold(
                                after, emergency_cap, rt->malloc_state.malloc_limit, &dummy_full);
                            if (!dummy_full && next_t > rt->malloc_gc_threshold)
                                rt->malloc_gc_threshold = next_t;
                        } else {
                            size_t next_t = js_hybrid_next_threshold(rt, after, 256u * 1024u);
                            if (next_t > full_cap)
                                next_t = full_cap;
                            rt->malloc_gc_threshold = next_t;
                            if (rt->hybrid_gc_full_pending && rt->hybrid_gc_minor_since_full < 12)
                                rt->hybrid_gc_full_pending = 0;
                        }
                    }
                }
            }
        }
    }

    /* Phase 3: Run pending Full GC only when budget allows (or unbounded budget_us == 0). */
    if (rt->hybrid_gc_full_pending) {
        uint64_t elapsed = js_hybrid_now_us() - start_us;
        uint64_t rem =
            (budget_us == 0) ? UINT64_MAX : (elapsed >= budget_us ? 0u : budget_us - elapsed);
        uint64_t est = js_hybrid_estimate_full_gc_us(rt, budget_us);
        if (budget_us == 0 || est <= rem) {
            uint64_t t0 = js_hybrid_now_us();
            JS_RunGC(rt);
            uint64_t dur = js_hybrid_now_us() - t0;
            if (dur == 0)
                dur = 1;
            if (dur > UINT32_MAX)
                dur = UINT32_MAX;
            uint32_t old = rt->hybrid_full_gc_ema_us;
            rt->hybrid_full_gc_ema_us =
                (old == 0) ? (uint32_t)dur : (uint32_t)(((uint64_t)old * 3u + dur) >> 2);
            rt->hybrid_gc_full_pending = 0;
            if (rt->malloc_gc_threshold != (size_t)-1) {
                rt->malloc_gc_threshold =
                    js_hybrid_next_threshold(rt, rt->malloc_state.malloc_size, 512u * 1024u);
            }
            return 0; /* QJS_GC_IDLE_DONE */
        }
        return 2; /* QJS_GC_IDLE_FULL_PENDING */
    }
    return 0; /* QJS_GC_IDLE_DONE */
}
