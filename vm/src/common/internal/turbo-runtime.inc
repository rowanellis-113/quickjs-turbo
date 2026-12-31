/* Runtime-level QuickJS-Turbo configuration, IC purge, and diagnostic API.
 * Included in the overlaid core TU so it has direct access to JSRuntime fields. */
#include "src/common/internal/turbo-config.h"
#include "src/common/internal/interpreter-env.h"
#include "src/common/internal/framework-fastpaths.inc"
#include "src/common/wire/lazy-qbc.inc"
#include "src/common/property/lazy-init.inc"
#include "src/common/internal/hard-unwind.inc"

#ifndef QJS_TURBO_FRAME_STATE_PTR
#define QJS_TURBO_FRAME_STATE_PTR(rt_)                                                             \
    (((unsigned char *)(rt_)) + offsetof(JSRuntime, current_stack_frame) - 1)
#endif

#if defined(QJS_TJIT_ARCH_OK)
TJIT_HIDDEN int lre_rjit_rt_allowed(void *opaque)
{
    if (likely(opaque != NULL)) {
        JSRuntime *rt = ((JSContext *)opaque)->rt;
        if (likely(rt != NULL)) {
            unsigned char state = *QJS_TURBO_FRAME_STATE_PTR(rt);
            if (unlikely(state == 2))
                return 0;
            if (unlikely(state != 1)) {
                int dis = qjs_internal_interp_frame_disabled() ||
                          getenv("QJS_DISABLE_MIN_CALL_FRAME") != NULL;
                *QJS_TURBO_FRAME_STATE_PTR(rt) = dis ? 2 : 1;
                if (dis)
                    return 0;
            }
            TJitRuntime *jrt = rt->tjit_rt;
            if (unlikely(jrt == NULL || !jrt->enabled))
                return 0;
            {
                extern uint64_t lre_rjit_tls_id(void);
                uint64_t tid = lre_rjit_tls_id();
                if (unlikely(tid != 0ULL && jrt->rjit_owner_tls_id != tid)) {
                    if (jrt->rjit_owner_tls_id == 0ULL)
                        jrt->rjit_owner_tls_id = tid;
                    else
                        jrt->rjit_migrated = 1u;
                }
            }
            return 1;
        }
    }
    return (!qjs_internal_interp_frame_disabled() && !tjit_env_explicitly_disabled()) ? 1 : 0;
}
#endif

/* A cached shape can own a prototype. Drop those references only at an idle
 * boundary, never while a frame or a collector is using the pool. */
static void qjs_drain_idle_fast_pools(JSRuntime *rt)
{
    if (!rt || rt->current_stack_frame || rt->in_free || rt->gc_phase != JS_GC_PHASE_NONE)
        return;
#ifdef QJS_HYBRID_GC_OVERLAY
    if (rt->hybrid_draining_deferred)
        return;
#endif
    qjs_runtime_drain_fast_pools(rt);
#if defined(QJS_TJIT_ARCH_OK)
    js_hybrid_flush_med_pools(rt);
    tjit_flush_pools(rt);
    js_arena_flush_empty(rt);
#endif
#ifdef QJS_HYBRID_GC_OVERLAY
    js_arena_backing_purge(rt);
#endif
}

JS_EXTERN int JS_SetRuntimeTurboOptions(JSRuntime *rt, const QJSTurboOptions *opts)
{
    uint32_t fp_flag;
    uint32_t jit_flag;
    if (!rt || !qjs_turbo_valid_options(opts))
        return -1;

    if (opts->own_bytecode_tail != QJS_TURBO_DEFAULT)
        return -1; /* Process-wide allocator option; configure via QJS_SetTurboDefaults(). */
    fp_flag = opts->flags & QJS_TURBO_OPT_FAST_POOLS_MASK;
    jit_flag = opts->flags & QJS_TURBO_OPT_JIT_MASK;
    if (fp_flag != 0u && (rt->gc_phase != JS_GC_PHASE_NONE || rt->in_free
#ifdef QJS_HYBRID_GC_OVERLAY
                          || rt->hybrid_draining_deferred
#endif
                          )) {
        return -1;
    }
#ifdef QJS_HYBRID_GC_OVERLAY
    if ((opts->hybrid_gc == QJS_TURBO_OFF || opts->hybrid_gc == QJS_TURBO_ON) &&
        (rt->gc_phase != JS_GC_PHASE_NONE || rt->in_free || rt->hybrid_draining_deferred)) {
        return -1;
    }
#endif

#ifdef QJS_PROPERTY_IC
    if (opts->property_ic == QJS_TURBO_OFF) {
        rt->property_ic_mode = 2;
        js_property_ic_free_mega(rt);
    } else if (opts->property_ic == QJS_TURBO_ON) {
        rt->property_ic_mode = 1;
    }
    if (opts->binding_cell == QJS_TURBO_OFF) {
        if (!(rt->property_ic_gc_mode & JS_IC_DISABLE_BINDING_CELL)) {
            rt->property_ic_gc_mode |= JS_IC_DISABLE_BINDING_CELL;
            js_property_ic_binding_invalidate_all(rt);
        }
    } else if (opts->binding_cell == QJS_TURBO_ON) {
        if (rt->property_ic_gc_mode & JS_IC_DISABLE_BINDING_CELL) {
            rt->property_ic_gc_mode &= ~JS_IC_DISABLE_BINDING_CELL;
            js_property_ic_binding_invalidate_all(rt);
        }
    }
    if (opts->property_ic_warmup >= 0) {
        uint32_t w = (uint32_t)opts->property_ic_warmup;
        if (w > QJS_TURBO_PROPERTY_IC_WARMUP_MAX)
            w = QJS_TURBO_PROPERTY_IC_WARMUP_MAX;
        rt->property_ic_warmup = w;
    }
#endif

    if (opts->frame_backend == QJS_TURBO_OFF) {
#ifdef QJS_DEBUGGER
        if (qjs_debug_session_active(rt))
            qjs_debug_set_saved_frame_state(rt, 2);
        else
            *QJS_TURBO_FRAME_STATE_PTR(rt) = 2;
#else
        *QJS_TURBO_FRAME_STATE_PTR(rt) = 2;
#endif
#if defined(QJS_TJIT_ARCH_OK)
        if (rt->tjit_rt)
            rt->tjit_rt->enabled = 0;
#endif
    } else if (opts->frame_backend == QJS_TURBO_ON) {
        unsigned char desired_state = (QJS_TURBO_EFFECTIVE_BACKEND_ID != 0) ? 1 : 0;
#ifdef QJS_DEBUGGER
        if (qjs_debug_session_active(rt))
            qjs_debug_set_saved_frame_state(rt, desired_state);
        else
            *QJS_TURBO_FRAME_STATE_PTR(rt) = desired_state;
#else
        *QJS_TURBO_FRAME_STATE_PTR(rt) = desired_state;
#endif
#if defined(QJS_TJIT_ARCH_OK)
        if (desired_state == 1) {
            if (rt->tjit_rt) {
                if (!rt->tjit_rt->user_disabled)
                    rt->tjit_rt->enabled = 1;
            } else if (!tjit_env_explicitly_disabled()) {
                tjit_ensure_runtime(rt);
            }
        }
#endif
    }

#ifdef QJS_HYBRID_GC_OVERLAY
    if (opts->hybrid_gc == QJS_TURBO_OFF) {
        if (rt->hybrid_deferred_free_stack)
            js_hybrid_drain_deferred_free(rt, 0);
        rt->hybrid_gc_in_frame = 0;
        rt->startup_gc_window_depth = 0;
        rt->startup_gc_prev_in_frame = 0;
        rt->hybrid_gc_full_pending = 0;
        rt->hybrid_sync_free_budget = 0;
        rt->hybrid_max_deferred_objs = 0;
        js_hybrid_unlink_boundary(rt);
        rt->hybrid_gc_mode = 0;
        rt->drc_ok = 0;
    } else if (opts->hybrid_gc == QJS_TURBO_ON) {
        rt->hybrid_gc_mode = JS_HYBRID_MODE_PARTIAL | JS_HYBRID_MODE_FAST_RC;
        rt->drc_ok = 1;
    }
#endif

    if (fp_flag == QJS_TURBO_OPT_FAST_POOLS_ON) {
        if (!rt->fast_pool_ok)
            rt->fast_pool_ok = 1;
    } else if (fp_flag == QJS_TURBO_OPT_FAST_POOLS_OFF) {
        rt->fast_pool_ok = 0;
        qjs_drain_idle_fast_pools(rt);
    } else if (fp_flag == QJS_TURBO_OPT_FAST_POOLS_DEFAULT) {
        int def_fp = qjs_turbo_default_fast_value_pools();
        int want_on = rt->default_libc_alloc ? (def_fp != QJS_TURBO_OFF) : (def_fp == QJS_TURBO_ON);
        if (want_on) {
            if (!rt->fast_pool_ok)
                rt->fast_pool_ok = 1;
        } else {
            rt->fast_pool_ok = 0;
            qjs_drain_idle_fast_pools(rt);
        }
    }

    if (jit_flag != 0u) {
#if defined(QJS_TJIT_ARCH_OK)
        if (jit_flag == QJS_TURBO_OPT_JIT_OFF) {
            if (rt->tjit_rt) {
                rt->tjit_rt->enabled = 0;
                rt->tjit_rt->user_disabled = 1;
            }
        } else if (jit_flag == QJS_TURBO_OPT_JIT_ON) {
            if (*QJS_TURBO_FRAME_STATE_PTR(rt) != 2) {
                TJitRuntime *jrt = rt->tjit_rt ? rt->tjit_rt : tjit_ensure_runtime_ex(rt, true);
                if (jrt) {
                    jrt->user_disabled = 0;
                    jrt->enabled = 1;
                    if (jrt->rjit_owner_tls_id == 0ULL) {
                        extern uint64_t lre_rjit_tls_id(void);
                        jrt->rjit_owner_tls_id = lre_rjit_tls_id();
                    }
                }
            }
        } else if (jit_flag == QJS_TURBO_OPT_JIT_DEFAULT) {
            bool want_jit =
                !tjit_env_explicitly_disabled() && (*QJS_TURBO_FRAME_STATE_PTR(rt) != 2);
            if (want_jit) {
                TJitRuntime *jrt = rt->tjit_rt ? rt->tjit_rt : tjit_ensure_runtime(rt);
                if (jrt) {
                    jrt->user_disabled = 0;
                    jrt->enabled = 1;
                }
            } else if (rt->tjit_rt) {
                rt->tjit_rt->user_disabled = 0;
                rt->tjit_rt->enabled = 0;
            }
        }
#elif defined(__wasm32__) && defined(QJS_WASM_JIT_ACTIVE) && QJS_WASM_JIT_ACTIVE
        {
            extern void qjs_wjit_set_rt_enabled(JSRuntime * rt, int mode);
            if (jit_flag == QJS_TURBO_OPT_JIT_OFF)
                qjs_wjit_set_rt_enabled(rt, 0);
            else if (jit_flag == QJS_TURBO_OPT_JIT_ON)
                qjs_wjit_set_rt_enabled(rt, 1);
            else if (jit_flag == QJS_TURBO_OPT_JIT_DEFAULT)
                qjs_wjit_set_rt_enabled(rt, -1);
        }
#endif
    }

    return 0;
}

JS_EXTERN size_t JS_PurgePropertyIC(JSRuntime *rt)
{
    size_t freed = 0;
#ifdef QJS_PROPERTY_IC
#if defined(QJS_TJIT_ARCH_OK)
    void *tjit_saved_ic = tjit_pre_property_ic_purge(rt);
#endif
    freed = js_property_ic_purge(rt);
#if defined(QJS_TJIT_ARCH_OK)
    tjit_post_property_ic_purge(rt, tjit_saved_ic);
#endif
    if (rt && !rt->current_stack_frame) {
        /* js_property_ic_purge() only calls js_property_ic_free_mega() when
         * property_ic_mega_cache is allocated; reclaim lazy fast_cache_slots[]
         * even when mega cache was not allocated on this cycle. */
        bool has_fast_cache = false;
        for (size_t i = 0; i < sizeof(rt->fast_cache_slots) / sizeof(rt->fast_cache_slots[0]);
             i++) {
            if (rt->fast_cache_slots[i]) {
                has_fast_cache = true;
                break;
            }
        }
        if (has_fast_cache)
            js_property_ic_free_mega(rt);
#ifdef QJS_HAS_DYN_TRANS_SHAPE_CACHE
        qjs_clear_dyn_trans_shapes(rt);
#endif
#if defined(__wasm32__) && defined(QJS_WASM_JIT_ACTIVE) && QJS_WASM_JIT_ACTIVE
        {
            extern void qjs_wjit_purge_idle_runtime(JSRuntime * rt);
            qjs_wjit_purge_idle_runtime(rt);
        }
#endif
    } else {
        js_len_cache_clear(rt);
    }
#endif
    qjs_drain_idle_fast_pools(rt);
    return freed;
}

JS_EXTERN int QJS_GetTurboInfo(JSRuntime *rt, QJSTurboInfo *info)
{
    QJSTurboInfo local;
    uint32_t caller_size;
    size_t copy_size;
    int native_compiled;
    if (!info)
        return -1;
    caller_size = info->struct_size;
    if (caller_size == 0)
        caller_size = (uint32_t)sizeof(local);
    else if (caller_size < sizeof(uint32_t))
        return -1;
    memset(&local, 0, sizeof(local));
    copy_size = caller_size < sizeof(local) ? (size_t)caller_size : sizeof(local);
    native_compiled = (QJS_TURBO_EFFECTIVE_BACKEND_ID != 0) ? 1 : 0;
    local.struct_size = (uint32_t)copy_size;
    local.api_version = QJS_TURBO_API_VERSION;
    local.backend = (QJSTurboBackend)QJS_TURBO_EFFECTIVE_BACKEND_ID;
    local.backend_name = QJS_TURBO_EFFECTIVE_BACKEND_NAME;
    local.native_vm_compiled = (uint8_t)native_compiled;
    if (native_compiled) {
        if (rt) {
            unsigned char rt_state = *QJS_TURBO_FRAME_STATE_PTR(rt);
            if (rt_state == 2)
                local.native_vm_active = 0;
            else if (rt_state == 1)
                local.native_vm_active = 1;
            else
                local.native_vm_active = qjs_internal_interp_frame_disabled() ? 0u : 1u;
        } else {
            local.native_vm_active = qjs_internal_interp_frame_disabled() ? 0u : 1u;
        }
    }
    local.own_bytecode_tail_on = (uint8_t)(qjs_turbo_own_bytecode_tail_active() ? 1u : 0u);
#ifdef QJS_PROPERTY_IC
    local.property_ic_compiled = 1u;
    if (rt) {
        local.property_ic_enabled = (rt->property_ic_mode == 1) ? 1u : 0u;
        local.property_ic_warmup = rt->property_ic_warmup;
        js_property_ic_stats(rt, &local.property_ic_slab_count, &local.property_ic_bytes);
    } else {
        local.property_ic_enabled = (qjs_turbo_default_property_ic_mode() == 1) ? 1u : 0u;
        local.property_ic_warmup = qjs_turbo_default_property_ic_warmup();
    }
#endif
#ifdef QJS_HYBRID_GC_OVERLAY
    local.hybrid_gc_compiled = 1u;
#endif
    local.pregenerated_asm = (QJS_TURBO_PREGEN_ASM != 0) ? 1u : 0u;
    if (rt)
        local.fast_value_pools_enabled = rt->fast_pool_ok && !rt->malloc_state.malloc_limit;
    else
        local.fast_value_pools_enabled =
            (qjs_turbo_default_fast_value_pools() != QJS_TURBO_OFF) ? 1u : 0u;
#if defined(QJS_TJIT_ARCH_OK)
    local.jit_compiled = 1u;
    if (local.native_vm_active) {
        if (rt)
            local.jit_enabled = tjit_is_enabled_rt(rt) ? 1u : 0u;
        else
            local.jit_enabled = tjit_env_explicitly_disabled() ? 0u : 1u;
    }
#elif defined(__wasm32__) && defined(QJS_WASM_JIT_ACTIVE) && QJS_WASM_JIT_ACTIVE
    local.jit_compiled = 1u;
    if (local.native_vm_active) {
        extern int qjs_wjit_is_rt_enabled(JSRuntime * rt);
        local.jit_enabled = qjs_wjit_is_rt_enabled(rt) ? 1u : 0u;
    }
#endif
    memcpy(info, &local, copy_size);
    return 0;
}

JS_EXTERN int QJS_GetDateValue(JSContext *ctx, JSValueConst v, double *epoch_ms)
{
    double d;
    if (!ctx || !epoch_ms)
        return -1;
    if (JS_ThisTimeValue(ctx, &d, v) < 0)
        return -1;
    *epoch_ms = d;
    return 0;
}

typedef struct QJSArrayBufferAliasOwner {
    size_t ref_count;
    JSReallocArrayBufferDataFunc *realloc_func;
    void *opaque;
    uint8_t mem_seen;
} QJSArrayBufferAliasOwner;

static void *qjs_array_buffer_alias_realloc(JSRuntime *rt, void *opaque, void *ptr, size_t size)
{
    QJSArrayBufferAliasOwner *owner = (QJSArrayBufferAliasOwner *)opaque;
    /* Aliased backing stores cannot be resized in place. */
    if (size != 0)
        return NULL;
    assert(owner && owner->ref_count > 0);
    if (--owner->ref_count == 0) {
#ifdef QJS_DEBUGGER
        if (ptr)
            qjs_debug_on_heap_entity_free(rt, ptr);
#endif
        if (owner->realloc_func)
            owner->realloc_func(rt, owner->opaque, ptr, 0);
        js_free_rt(rt, owner);
    }
    return NULL;
}

static bool qjs_array_buffer_is_alias(const JSArrayBuffer *abuf)
{
    return abuf != NULL && abuf->realloc_func == qjs_array_buffer_alias_realloc;
}

static void qjs_array_buffer_compute_memory_usage(const JSArrayBuffer *abuf, JSMemoryUsage *s,
                                                  bool *any_alias)
{
    s->memory_used_count += 1;
    s->memory_used_size += sizeof(*abuf);
    if (qjs_array_buffer_is_alias(abuf)) {
        QJSArrayBufferAliasOwner *owner = (QJSArrayBufferAliasOwner *)abuf->opaque;
        if (owner && !owner->mem_seen) {
            owner->mem_seen = 1;
            *any_alias = true;
            s->memory_used_count += 1;
            s->memory_used_size += sizeof(*owner);
            if (abuf->data) {
                s->memory_used_count += 1;
                s->memory_used_size += abuf->byte_length;
            }
        }
    } else if (abuf->data) {
        s->memory_used_count += 1;
        s->memory_used_size += abuf->byte_length;
    }
}

static void qjs_array_buffer_clear_memory_usage_marks(JSRuntime *rt)
{
    struct list_head *el;
    list_for_each(el, &rt->gc_obj_list)
    {
#ifdef QJS_HYBRID_GC_OVERLAY
        if (el == &rt->hybrid_gc_boundary.node.link)
            continue;
#endif
        JSGCObjectHeader *gp = list_entry(el, JSGCObjectHeader, link);
        if (JS_GC_TYPE(gp) == JS_GC_OBJ_TYPE_JS_OBJECT) {
            JSObject *p = (JSObject *)gp;
            if (p->class_id == JS_CLASS_ARRAY_BUFFER && p->u.array_buffer &&
                qjs_array_buffer_is_alias(p->u.array_buffer)) {
                QJSArrayBufferAliasOwner *owner =
                    (QJSArrayBufferAliasOwner *)p->u.array_buffer->opaque;
                if (owner)
                    owner->mem_seen = 0;
            }
        }
    }
}

JS_EXTERN JSValue QJS_NewArrayBufferAlias(JSContext *ctx, JSValueConst obj)
{
    JSArrayBuffer *abuf;
    QJSArrayBufferAliasOwner *owner;
    JSValue ret;
    bool existing;
    if (!ctx)
        return JS_EXCEPTION;
    abuf = JS_GetOpaque2(ctx, obj, JS_CLASS_ARRAY_BUFFER);
    if (!abuf)
        return JS_EXCEPTION;
    if (abuf->detached)
        return JS_ThrowTypeErrorDetachedArrayBuffer(ctx);
    if (abuf->shared || abuf->immutable || array_buffer_is_resizable(abuf))
        return JS_ThrowTypeError(ctx, "alias requires a mutable fixed-length ArrayBuffer");
    if (!abuf->data)
        return JS_NewArrayBufferCopy(ctx, NULL, 0);
    existing = (abuf->realloc_func == qjs_array_buffer_alias_realloc);
    if (existing) {
        owner = (QJSArrayBufferAliasOwner *)abuf->opaque;
        if (owner->ref_count == SIZE_MAX)
            return JS_ThrowOutOfMemory(ctx);
    } else {
        owner = js_malloc(ctx, sizeof(*owner));
        if (!owner)
            return JS_EXCEPTION;
        owner->ref_count = 1;
        owner->realloc_func = abuf->realloc_func;
        owner->opaque = abuf->opaque;
        owner->mem_seen = 0;
    }
    ret = JS_NewArrayBuffer(ctx, abuf->data, abuf->byte_length, 0, qjs_array_buffer_alias_realloc,
                            owner, false);
    if (JS_IsException(ret)) {
        if (!existing)
            js_free(ctx, owner);
        return ret;
    }
    ++owner->ref_count;
    abuf->realloc_func = qjs_array_buffer_alias_realloc;
    abuf->opaque = owner;
    return ret;
}

#ifdef QJS_HYBRID_GC_OVERLAY
/* Strictly read-only memory accounting for containers queued on hybrid_deferred_free_stack. */
static void js_hybrid_compute_deferred_memory_usage(JSRuntime *rt, JSMemoryUsage *s, void *hp_void)
{
    JSMemoryUsage_helper *hp = (JSMemoryUsage_helper *)hp_void;
    uint64_t def_objs = 0;
    for (JSGCObjectHeader *gp = rt->hybrid_deferred_free_stack; gp != NULL;
         gp = (JSGCObjectHeader *)gp->link.next) {
        JSObject *p;
        JSShape *sh;
        JSShapeProperty *prs;
        int i;
        if (JS_GC_TYPE(gp) != JS_GC_OBJ_TYPE_JS_OBJECT)
            continue;
        p = (JSObject *)gp;
        sh = p->shape;
        s->obj_count++;
        def_objs++;
        if (p->prop && sh) {
            s->memory_used_count++;
            s->prop_size += sh->prop_size * sizeof(*p->prop);
            s->prop_count += sh->prop_count;
#ifdef QJS_HYBRID_INLINE_PROPERTIES
            qjs_inline_property_account(s, p);
#endif
            prs = get_shape_prop(sh);
            for (i = 0; i < sh->prop_count; i++) {
                JSProperty *pr = &p->prop[i];
                if (prs->atom != JS_ATOM_NULL && !(prs->flags & JS_PROP_TMASK))
                    compute_value_size(pr->u.value, hp);
                prs++;
            }
        }
        /* Match main loop: count unhashed dictionary shapes explicitly. */
        if (sh && !sh->is_hashed) {
            int hash_size = sh->prop_hash_mask + 1;
            s->shape_count++;
            s->shape_size += get_shape_size(hash_size, sh->prop_size);
        }
        if (p->class_id == JS_CLASS_ARRAY) {
            s->array_count++;
            if (p->fast_array) {
                s->fast_array_count++;
                if (p->u.array.u.values) {
                    s->memory_used_count++;
                    s->memory_used_size += p->u.array.count * sizeof(*p->u.array.u.values);
                    s->fast_array_elements += p->u.array.count;
                    for (i = 0; i < (int)p->u.array.count; i++)
                        compute_value_size(p->u.array.u.values[i], hp);
                }
            }
        } else if (p->class_id == JS_CLASS_BYTECODE_FUNCTION) {
            JSFunctionBytecode *b = p->u.func.function_bytecode;
            JSVarRef **var_refs = p->u.func.var_refs;
            if (b && var_refs) {
#ifdef QJS_PROPERTY_IC
                if (!(p->turbo_obj_flags & 64))
#endif
                    s->memory_used_count++;
                hp->js_func_size += (double)(b->closure_var_count * sizeof(*var_refs));
                for (i = 0; i < b->closure_var_count; i++) {
                    if (var_refs[i]) {
                        int rc = JS_REF_COUNT(var_refs[i]);
                        if (rc > 0) {
                            double ref_count = (double)rc;
                            hp->memory_used_count += 1.0 / ref_count;
                            hp->js_func_size += (double)sizeof(*var_refs[i]) / ref_count;
                        }
                        if (var_refs[i]->pvalue == &var_refs[i]->value)
                            compute_value_size(var_refs[i]->value, hp);
                    }
                }
            }
        } else if (p->class_id == JS_CLASS_ARRAY_ITERATOR ||
                   p->class_id == JS_CLASS_STRING_ITERATOR) {
            if (p->u.array_iterator_data) {
                if ((void *)p->u.array_iterator_data == (void *)(p + 1))
                    s->obj_size += sizeof(JSArrayIteratorData);
                else
                    s->memory_used_count += 1;
            }
        } else if (p->class_id == JS_CLASS_ERROR) {
            compute_value_size(p->u.object_data, hp);
            if (p->u.error_data.source) {
                s->memory_used_count += 1;
                s->memory_used_size += sizeof(*p->u.error_data.source);
            }
        }
    }
    s->obj_size += def_objs * sizeof(JSObject);
}
#endif

JS_EXTERN int QJS_SetGCScheduler(JSRuntime *rt, const QJSGCSchedulerConfig *cfg)
{
    if (!rt || !cfg)
        return -1;
    if (cfg->struct_size != 0 && cfg->struct_size != sizeof(*cfg))
        return -1;
    if (cfg->reserved[0] != 0 || cfg->reserved[1] != 0)
        return -1;
#ifdef QJS_HYBRID_GC_OVERLAY
    if (rt->gc_phase != JS_GC_PHASE_NONE || rt->in_free || rt->hybrid_draining_deferred)
        return -1;
    if (cfg->sync_free_budget > 0 && !(rt->hybrid_gc_mode & JS_HYBRID_MODE_FAST_RC))
        return -1;
    rt->hybrid_sync_free_budget = cfg->sync_free_budget;
    rt->hybrid_max_deferred_objs = cfg->max_deferred_objs ? cfg->max_deferred_objs : 65536u;
    if (cfg->sync_free_budget == 0) {
        if (rt->hybrid_deferred_free_stack)
            js_hybrid_drain_deferred_free(rt, 0);
    } else {
        while (rt->hybrid_deferred_free_count > rt->hybrid_max_deferred_objs) {
            uint32_t excess = rt->hybrid_deferred_free_count - rt->hybrid_max_deferred_objs;
            if (js_hybrid_drain_deferred_free(rt, excess) == 0)
                break;
        }
    }
    return 0;
#else
    return (cfg->sync_free_budget > 0) ? -1 : 0;
#endif
}

JS_EXTERN void QJS_SetGCFrameMode(JSRuntime *rt, int in_frame)
{
    if (!rt)
        return;
#ifdef QJS_HYBRID_GC_OVERLAY
    if (rt->startup_gc_window_depth > 0) {
        if (!in_frame || (rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL))
            rt->startup_gc_prev_in_frame = in_frame ? 1u : 0u;
        return;
    }
    if (in_frame && !(rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL))
        return;
    rt->hybrid_gc_in_frame = in_frame ? 1u : 0u;
#else
    (void)in_frame;
#endif
}

JS_EXTERN QJSGCIdleStatus QJS_RunGCIdle(JSRuntime *rt, uint64_t budget_us)
{
    if (!rt)
        return QJS_GC_IDLE_DONE;
#ifdef QJS_HYBRID_GC_OVERLAY
    return (QJSGCIdleStatus)js_hybrid_run_gc_idle(rt, budget_us);
#else
    (void)budget_us;
    return QJS_GC_IDLE_DONE;
#endif
}

/* Single-allocation inline JSArrayIteratorData object creator (co-locates
 * JSArrayIteratorData directly after JSObject, with optional inline properties). */
static JSValue qjs_new_array_iterator_object(JSContext *ctx, JSClassID class_id,
                                             JSArrayIteratorData **pit)
{
    JSObject *proto = object_or_null(ctx->class_proto[class_id]);
    JSShape *sh = find_hashed_shape_proto(ctx->rt, proto);
    if (likely(sh)) {
        sh = js_dup_shape(sh);
    } else {
        sh = js_new_shape(ctx, proto);
        if (!sh)
            return JS_EXCEPTION;
    }
    _Static_assert(_Alignof(JSObject) >= _Alignof(JSArrayIteratorData), "iterator state alignment");
#ifdef QJS_HYBRID_INLINE_PROPERTIES
    size_t inline_bytes = qjs_inline_property_plan(sh, sizeof(JSArrayIteratorData), 0);
    size_t object_size =
        inline_bytes ? inline_bytes : (sizeof(JSObject) + sizeof(JSArrayIteratorData));
#else
    size_t object_size = sizeof(JSObject) + sizeof(JSArrayIteratorData);
#endif
    js_trigger_gc(ctx->rt, object_size);
    JSObject *p = js_mallocz(ctx, object_size);
    if (unlikely(!p)) {
        js_free_shape(ctx->rt, sh);
        return JS_EXCEPTION;
    }
    p->class_id = class_id;
    p->extensible = true;
    p->shape = sh;
#ifdef QJS_HYBRID_INLINE_PROPERTIES
    p->turbo_obj_flags = 64;
    if (inline_bytes) {
        p->prop = qjs_inline_property_initialize(p, sh, sizeof(JSArrayIteratorData), inline_bytes);
    } else if (sh->prop_size > 0) {
        p->prop = js_malloc(ctx, sizeof(*p->prop) * sh->prop_size);
        if (unlikely(!p->prop)) {
            js_free(ctx, p);
            js_free_shape(ctx->rt, sh);
            return JS_EXCEPTION;
        }
    }
#else
    if (sh->prop_size > 0) {
        p->prop = js_malloc(ctx, sizeof(*p->prop) * sh->prop_size);
        if (unlikely(!p->prop)) {
            js_free(ctx, p);
            js_free_shape(ctx->rt, sh);
            return JS_EXCEPTION;
        }
    }
#endif
    JS_REF_COUNT(p) = 1;
    add_gc_object(ctx->rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    *pit = (JSArrayIteratorData *)(p + 1);
    return JS_MKPTR(JS_TAG_OBJECT, p);
}

static void js_error_finalizer(JSRuntime *rt, JSValueConst val)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    if (p->u.error_data.source) {
        JS_FreeAtomRT(rt, p->u.error_data.source->filename);
        js_free_rt(rt, p->u.error_data.source);
        p->u.error_data.source = NULL;
    }
    js_object_data_finalizer(rt, val);
}

static void qjs_store_error_source(JSContext *ctx, JSValueConst error, JSAtom filename, int line,
                                   int column)
{
    if (JS_VALUE_GET_TAG(error) != JS_TAG_OBJECT || filename == JS_ATOM_NULL || line <= 0)
        return;
    JSObject *p = JS_VALUE_GET_OBJ(error);
    if (p->class_id != JS_CLASS_ERROR || p->u.error_data.source)
        return;
    /* Backtrace construction must never replace the original exception on OOM. */
    JSErrorSourceLocation *source = js_malloc_rt(ctx->rt, sizeof(*source));
    if (!source)
        return;
    source->filename = JS_DupAtom(ctx, filename);
    source->line = line;
    source->column = column;
    p->u.error_data.source = source;
}

static void qjs_store_error_source_cstr(JSContext *ctx, JSValueConst error, const char *filename,
                                        int line, int column)
{
    if (!filename || filename[0] == '\0' || line <= 0 || JS_VALUE_GET_TAG(error) != JS_TAG_OBJECT)
        return;
    JSObject *p = JS_VALUE_GET_OBJ(error);
    if (p->class_id != JS_CLASS_ERROR || p->u.error_data.source || ctx->rt->hard_unwind_active)
        return;
    JSValue saved = ctx->rt->current_exception;
    ctx->rt->current_exception = JS_UNINITIALIZED;
    JSAtom atom = JS_NewAtom(ctx, filename);
    if (unlikely(atom == JS_ATOM_NULL)) {
        if (!JS_IsUninitialized(ctx->rt->current_exception))
            JS_FreeValueRT(ctx->rt, ctx->rt->current_exception);
        ctx->rt->current_exception = saved;
        return;
    }
    ctx->rt->current_exception = saved;
    qjs_store_error_source(ctx, error, atom, line, column);
    JS_FreeAtom(ctx, atom);
}

static void qjs_capture_error_source_fallback(JSContext *ctx, JSValueConst error_obj,
                                              JSStackFrame *sf_start, JSValueConst filter_func,
                                              int backtrace_flags)
{
    if (!ctx || !sf_start || JS_VALUE_GET_TAG(error_obj) != JS_TAG_OBJECT)
        return;
    JSObject *errp = JS_VALUE_GET_OBJ(error_obj);
    if (errp->class_id != JS_CLASS_ERROR || errp->u.error_data.source ||
        ctx->rt->hard_unwind_active)
        return;
    if ((backtrace_flags & JS_BACKTRACE_FLAG_FILTER_FUNC) && !JS_IsUndefined(filter_func)) {
        for (JSStackFrame *sf = sf_start; sf != NULL; sf = sf->prev_frame) {
            if (js_same_value(ctx, sf->cur_func, filter_func)) {
                sf_start = sf;
                break;
            }
        }
    }
    int skip_first = (backtrace_flags & JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL) != 0;
    for (JSStackFrame *sf = sf_start; sf != NULL; sf = sf->prev_frame) {
        if (skip_first) {
            skip_first = 0;
            continue;
        }
        JSObject *fp = JS_VALUE_GET_OBJ(sf->cur_func);
        if (js_class_has_bytecode(fp->class_id)) {
            JSFunctionBytecode *b = fp->u.func.function_bytecode;
            if (b && sf->cur_pc) {
                int sc = 0;
                uint32_t pc = sf->cur_pc > b->byte_code_buf
                                  ? (uint32_t)(sf->cur_pc - b->byte_code_buf - 1)
                                  : 0u;
                int sl = find_line_num(ctx, b, pc, &sc);
                if (sl > 0) {
                    qjs_store_error_source(ctx, error_obj, b->filename, sl, sc);
                    return;
                }
            }
            if (b && b->backtrace_barrier)
                break;
        }
    }
}

JS_EXTERN void QJS_GetErrorSourceLocation(JSContext *ctx, JSValueConst error, JSValue *filename,
                                          int *line, int *column)
{
    if (filename)
        *filename = JS_UNDEFINED;
    if (line)
        *line = 0;
    if (column)
        *column = -1;
    if (!ctx || JS_VALUE_GET_TAG(error) != JS_TAG_OBJECT)
        return;
    JSObject *p = JS_VALUE_GET_OBJ(error);
    if (p->class_id != JS_CLASS_ERROR || !p->u.error_data.source)
        return;
    if (filename)
        *filename = JS_AtomToString(ctx, p->u.error_data.source->filename);
    if (line)
        *line = p->u.error_data.source->line;
    if (column) {
        /* QuickJS source columns are 1-based; expose 0-based (-1 if absent, matching header). */
        int c = p->u.error_data.source->column;
        *column = c > 0 ? c - 1 : -1;
    }
}

JS_EXTERN void QJS_SetAllowDynamicCode(JSContext *ctx, bool allow)
{
    if (!ctx)
        return;
    ctx->disallow_dynamic_code = allow ? 0u : 1u;
}

JS_EXTERN bool QJS_GetAllowDynamicCode(JSContext *ctx)
{
    return ctx ? (ctx->disallow_dynamic_code == 0u) : true;
}

static JSValue JS_PRINTF_FORMAT_ATTR(2, 3)
    qjs_throw_eval_error(JSContext *ctx, JS_PRINTF_FORMAT const char *fmt, ...)
{
    JSValue val;
    va_list ap;
    va_start(ap, fmt);
    val = JS_ThrowError(ctx, JS_EVAL_ERROR, fmt, ap);
    va_end(ap);
    return val;
}
