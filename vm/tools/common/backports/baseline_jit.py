"""Optional Linux 64-bit native three-tier Baseline JIT (TJIT) source overlay.
Strictly bound to the native interpreter backend (JS_FrameInterp Tier-0 -> TJIT Tier-1 -> Tier-2);
upstream quickjs.c stays untouched and logical line numbers are strictly preserved."""


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Baseline JIT source anchor changed: " + old[:120])
    if new.count("\n") != old.count("\n"):
        raise ValueError("Baseline JIT overlay must preserve exact logical line count")
    return text.replace(old, new, 1)


def core_overlay(text):
    text = replace_once(
        text,
        '#include "dtoa.h"\n\n',
        '#include "dtoa.h"\n#include "src/common/jit/tjit_arena.h"\n',
    )
    # 1. Add private TJIT fields to JSRuntime and JSFunctionBytecode (0 extra lines)
    text = replace_once(
        text,
        "    JSRuntimeFinalizerState *finalizers;",
        "    JSRuntimeFinalizerState *finalizers; struct TJitRuntime *tjit_rt; uint8_t empty_arena_cnt[JS_ARENA_BLOCK_SIZE_COUNT]; void *med_blk_pool[6][32]; uint8_t med_blk_pool_n[6];",
    )
    text = replace_once(
        text,
        "struct JSPropertyIC *property_ic;",
        "struct JSPropertyIC *property_ic; struct TJitCode *tjit_code; uint32_t tjit_hotness;",
    )

    # 2. Inject TJIT implementation in place of blank line before JS_CallInternal (0 extra lines)
    idx_c = text.index(
        "static JSValue JS_CallInternal(JSContext *caller_ctx, JSValueConst func_obj,"
    )
    b_idx = text.rfind("\n\n", max(0, idx_c - 600), idx_c)
    if b_idx < 0:
        raise ValueError("No blank line before JS_CallInternal")
    text = text[:b_idx] + '\n#include "src/common/jit/tjit.inc"\n' + text[b_idx + 2 :]

    # 3. Hook runtime, pool flushes, JSVarRef pool, and fast closure recycle (0 extra lines)
    text = replace_once(
        text,
        "        // value is fractional if remaining low bits are non-zero\n        return !(u << 12 << e);\n    }\n}",
        "        // value is fractional if remaining low bits are non-zero\n        return !(u << 12 << e);\n    }\n} static __maybe_unused int tjit_is_enabled_rt(JSRuntime *rt); static __maybe_unused void *tjit_pre_property_ic_purge(JSRuntime *rt); static __maybe_unused void tjit_post_property_ic_purge(JSRuntime *rt, void *saved_head); static inline __maybe_unused int tjit_try_recycle_plain_obj(JSRuntime *rt, JSObject *obj, JSProperty *prop); static __maybe_unused int tjit_try_recycle_fast_array(JSRuntime *rt, JSObject *obj, JSProperty *prop, JSValue *vals); static __maybe_unused int tjit_try_recycle_closure_unlinked(JSRuntime *rt, JSObject *p); static __maybe_unused void tjit_on_runtime_init(JSRuntime *rt); static __maybe_unused void tjit_on_runtime_free(JSRuntime *rt); static __maybe_unused void tjit_invalidate_regexp_bc(JSRuntime *rt, const uint8_t *bc_buf); static inline __maybe_unused int tjit_linux_should_tier_up(JSFunctionBytecode *b); static __maybe_unused void tjit_flush_pools(JSRuntime *rt); static __maybe_unused int qjs_tjit_get_inlined_sample_frame(JSRuntime *rt, const JSStackFrame *caller_sf, const JSStackFrame *inner_sf, JSFunctionBytecode **out_cb, uint32_t *out_cpc); static __maybe_unused void tjit_free_var_ref_blk(JSRuntime *rt, JSVarRef *vr); static __maybe_unused JSVarRef *tjit_alloc_var_ref_blk(JSContext *ctx); static __maybe_unused int tjit_try_recycle_closure(JSRuntime *rt, JSObject *p); static __maybe_unused int tjit_try_recycle_prom_obj(JSRuntime *rt, JSObject *p); static inline __maybe_unused JSValue tjit_try_alloc_prom_obj(JSContext *ctx); static __maybe_unused void *tjit_alloc_prom_data(JSContext *ctx, size_t sz); static __maybe_unused int tjit_try_recycle_prom_data(JSRuntime *rt, void *s); static __maybe_unused int tjit_try_create_iter_result(JSContext *ctx, JSShape *ish, JSValue val, bool done, JSValue *out); static inline __maybe_unused JSValue tjit_try_resume_coro(JSContext *ctx, JSAsyncFunctionState *s, int *p_done); static __maybe_unused JSValue tjit_alloc_coro_inst(JSContext *ctx, JSValueConst func_obj, int class_id); static __maybe_unused void *tjit_alloc_gen_data(JSContext *ctx, size_t sz, int is_async); static __maybe_unused void tjit_free_gen_data(JSRuntime *rt, void *ptr, int is_async); static __maybe_unused void *tjit_alloc_coro_frame_buf(JSContext *ctx, size_t sz); static __maybe_unused void tjit_free_coro_frame_buf(JSRuntime *rt, void *ptr); static __maybe_unused void *tjit_alloc_afunc_data(JSContext *ctx, size_t sz); static __maybe_unused void tjit_free_afunc_data(JSRuntime *rt, void *ptr); static __maybe_unused void *tjit_alloc_job2(JSContext *ctx); static __maybe_unused int tjit_recycle_job2(JSRuntime *rt, void *e); static __maybe_unused int tjit_try_await_pending_afunc(JSContext *ctx, void *s, JSValueConst value); static __maybe_unused void tjit_trigger_coro_reaction(JSContext *ctx, void *rd_ptr, JSValueConst value); static __maybe_unused int tjit_free_coro_reaction(JSRuntime *rt, void *rd_ptr); static __maybe_unused void tjit_mark_coro_reaction(JSRuntime *rt, void *rd_ptr, JS_MarkFunc *mark_func); static __maybe_unused JSValue js_async_func_fast_reject_job(JSContext *ctx, int argc, JSValueConst *argv); static __maybe_unused JSValue tjit_create_pair_array_fast(JSContext *ctx, JSValueConst k, JSValueConst v); static __maybe_unused int tjit_fast_for_await_next_obj(JSContext *ctx, JSValue gen_val, JSValue *out_val); static __maybe_unused int tjit_try_osr(JSContext *ctx, JSFunctionBytecode *b, JSStackFrame *sf, JSValue *var_buf, JSValue *arg_buf, JSValue *stack_buf, JSValue **psp, uint8_t **ppc, JSVarRef **var_refs, JSValueConst this_obj, JSValueConst func_obj, JSValueConst new_target, int argc, JSValueConst *argv, JSValue *pret); static __maybe_unused int tjit_linux_try_call_direct(JSContext *ctx, JSValueConst func_obj, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags, JSValue *pret); static __maybe_unused JSValue tjit_fast_regexp_match_nonglobal(JSContext *ctx, JSValueConst str_val, JSValueConst rx_val, int check_sm_prop, int *p_ok); static __maybe_unused JSValue tjit_fast_regexp_search(JSContext *ctx, JSValueConst str_val, JSValueConst rx_val, int check_ss_prop, int *p_ok); static __maybe_unused int tjit_fast_regexp_test_zbt(JSContext *ctx, JSValueConst rx_val, JSValueConst str_val, int from_bool_fusion, JSValue *pret); static inline __maybe_unused int tjit_try_new_shape_obj(JSContext *ctx, JSShape *sh, JSClassID class_id, JSProperty *props, JSValue *pout); static inline __maybe_unused JSMapRecord *tjit_alloc_map_record(JSContext *ctx); static inline __maybe_unused void tjit_free_map_record(JSRuntime *rt, JSMapRecord *mr); static inline __maybe_unused void tjit_free_coll_state(JSRuntime *rt, JSMapState *s); static __maybe_unused int tjit_try_new_promise_capability(JSContext *ctx, JSValue *resolving_funcs, JSValue *out_prom); static inline __maybe_unused int tjit_try_recycle_freed_obj(JSRuntime *rt, JSObject *p, JSProperty *fprop, uint16_t orig_cid, int was_inline, uint8_t orig_tflags); static inline __maybe_unused void *tjit_alloc_shape_blk(JSContext *ctx, size_t req_size); static inline __maybe_unused void tjit_free_shape_blk(JSRuntime *rt, void *sh_alloc, size_t cur_size);",
    )
    text = replace_once(
        text,
        "            js_free_rt(rt, var_ref);\n        }\n    }\n}",
        "            tjit_free_var_ref_blk(rt, var_ref);\n        }\n    }\n}",
    )
    text = replace_once(
        text,
        "        /* create a new one */\n        var_ref = js_malloc(ctx, sizeof(JSVarRef));",
        "        /* create a new one */\n        var_ref = tjit_alloc_var_ref_blk(ctx);",
    )
    text = replace_once(
        text,
        "    if (p->is_prototype) js_property_ic_prototype_free(rt, p); p->free_mark = 1;",
        "    if (unlikely((p->turbo_obj_flags & 0x48) == 0x48) && tjit_try_recycle_closure(rt, p)) return; if (p->is_prototype) js_property_ic_prototype_free(rt, p); p->free_mark = 1;",
    )
    text = replace_once(
        text,
        "void JS_ComputeMemoryUsage(JSRuntime *rt, JSMemoryUsage *s) { struct list_head *el, *el1;",
        "void JS_ComputeMemoryUsage(JSRuntime *rt, JSMemoryUsage *s) { tjit_flush_pools(rt); struct list_head *el, *el1;",
    )
    if "    js_hybrid_run_full_gc(rt);" in text:
        text = replace_once(
            text,
            "    js_hybrid_run_full_gc(rt);",
            "    tjit_flush_pools(rt); js_hybrid_run_full_gc(rt); tjit_flush_pools(rt); rt->hybrid_gc_full_malloc = rt->malloc_state.malloc_size;",
        )
    else:
        text = replace_once(
            text,
            "void JS_RunGC(JSRuntime *rt)\n{",
            "void JS_RunGC(JSRuntime *rt)\n{ tjit_flush_pools(rt);",
        )
    text = replace_once(
        text,
        "    js_closure_templates_set_class_proto(ctx, class_id, obj);",
        "    tjit_flush_pools(ctx->rt); js_closure_templates_set_class_proto(ctx, class_id, obj);",
    )
    text = replace_once(
        text,
        "    js_free_shape_null(ctx->rt, ctx->array_shape); js_closure_templates_cleanup(ctx);",
        "    tjit_flush_pools(ctx->rt); js_free_shape_null(ctx->rt, ctx->array_shape); js_closure_templates_cleanup(ctx);",
    )
    text = replace_once(
        text,
        "    rt->current_exception = JS_UNINITIALIZED;\n    if (qjs_turbo_default_fast_value_pools() == 1) rt->fast_pool_ok = 1;\n    return rt;",
        "    rt->current_exception = JS_UNINITIALIZED;\n    if (qjs_turbo_default_fast_value_pools() == 1) rt->fast_pool_ok = 1; tjit_on_runtime_init(rt);\n    return rt;",
    )
    text = replace_once(
        text,
        "    rt->in_free = true;",
        "    rt->in_free = true; tjit_on_runtime_free(rt);",
    )
    text = replace_once(
        text,
        "    int i; js_property_ic_free(rt, b);",
        "    int i; js_property_ic_free(rt, b); tjit_on_bytecode_free(rt, b);",
    )
    text = replace_once(
        text,
        "    JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_STRING, re->bytecode));",
        "    { if (re->bytecode && JS_REF_COUNT(re->bytecode) <= 1) tjit_invalidate_regexp_bc(rt, str8(re->bytecode)); } JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_STRING, re->bytecode));",
    )

    # 4. Hook TJIT execution on the exact restart: line inside JS_CallInternal (0 extra lines)
    idx_call = text.index(
        "static JSValue JS_CallInternal(JSContext *caller_ctx, JSValueConst func_obj,"
    )
    restart_anchor = " restart:\n"
    idx_restart = text.index(restart_anchor, idx_call)
    tjit_dispatch = (
        " restart: if (unlikely(rt->tjit_rt != NULL) && likely((b->func_kind == JS_FUNC_NORMAL && !(flags & JS_CALL_FLAG_GENERATOR)) || (b->func_kind != JS_FUNC_NORMAL && (flags & JS_CALL_FLAG_GENERATOR)))) {"
        " int _tjit_rc = tjit_try_exec(ctx, caller_ctx, b, sf, var_buf, arg_buf, stack_buf, &sp, &pc, var_refs, this_obj, func_obj, new_target, argc, argv, &ret_val);"
        " if (_tjit_rc == 1) goto done;"
        " if (_tjit_rc == 2) goto exception;"
        " if (_tjit_rc == 3) goto done_generator;"
        " if (!b->tjit_code && b->func_kind == JS_FUNC_NORMAL && b->tjit_hotness != UINT32_MAX && !rt->interrupt_handler && ctx->interrupt_counter > 1531) ctx->interrupt_counter = 1531;"
        " }\n"
    )
    text = text[:idx_restart] + tjit_dispatch + text[idx_restart + len(restart_anchor) :]

    if "static inline void *js_arena_malloc_fast(" in text:
        text = replace_once(
            text,
            "static size_t js_arena_usable_size(JSRuntime *rt, const void *ptr);\n"
            "static inline void *js_arena_malloc_fast(JSRuntime *rt, size_t size, size_t *pusable)\n"
            "{\n"
            "    if (unlikely(size == 0)) { *pusable = 0; return arena_zero_block(rt)->user_data; }\n"
            "    size_t total_size = ((size + JS_ARENA_ALIGN - 1) & ~(size_t)(JS_ARENA_ALIGN - 1)) + sizeof(JSMallocBlockHeader);\n"
            "    if (!JS_ARENA_LARGE_BLOCKS_ONLY && likely(total_size <= JS_ARENA_MAX_SMALL_SIZE)) {\n"
            "        int block_size_idx = arena_get_size_index(total_size);\n"
            "        unsigned int block_size = arena_block_sizes[block_size_idx];\n"
            "        struct list_head *head = &rt->arena_state.free_arena_list[block_size_idx], *el = head->next;\n"
            "        JSArena *ar = unlikely(el == head) ? arena_new(rt, block_size_idx) : list_entry(el, JSArena, free_link);\n"
            "        if (unlikely(!ar)) return NULL;\n"
            "        unsigned int block_idx = ar->first_free_block;\n"
            "        JSMallocBlockHeader *b = arena_get_block(ar, block_idx, block_size);\n"
            "        ar->first_free_block = b->u.free_next;\n"
            "        b->u.block_idx = block_idx;\n"
            "        if (unlikely(++ar->n_used_blocks == ar->n_blocks)) list_del(&ar->free_link);\n"
            "        *pusable = block_size - sizeof(JSMallocBlockHeader); QJS_ASAN_UNPOISON_REGION(b->user_data, *pusable);\n"
            "        return b->user_data;\n"
            "    }\n"
            "    void *ptr = arena_malloc_large(rt, size);\n"
            "    if (ptr) *pusable = js_arena_usable_size(rt, ptr);\n"
            "    return ptr;\n"
            "}\n"
            "static void *js_arena_malloc(JSRuntime *rt, size_t size)\n"
            "{ size_t u; return js_arena_malloc_fast(rt, size, &u); }\n\n\n\n\n\n\n\n\n\n",
            "static size_t js_arena_usable_size(JSRuntime *rt, const void *ptr);\n"
            "#ifdef QJS_TJIT_ASAN_ACTIVE\n"
            "#define QJS_MED_POOL_OK(rt_) (((!JS_ARENA_LARGE_BLOCKS_ONLY) || qjs_tjit_asan_pools_mode()) && (rt_)->fast_pool_ok && !(rt_)->in_free && !(rt_)->malloc_state.malloc_limit)\n"
            "#define QJS_MED_POISON(p_, sz_) TJIT_ASAN_POISON((p_), (sz_))\n"
            "#define QJS_MED_UNPOISON(p_, sz_) TJIT_ASAN_UNPOISON((p_), (sz_))\n"
            "#else\n"
            "#define QJS_MED_POOL_OK(rt_) (!JS_ARENA_LARGE_BLOCKS_ONLY && (rt_)->fast_pool_ok && !(rt_)->in_free && !(rt_)->malloc_state.malloc_limit)\n"
            "#define QJS_MED_POISON(p_, sz_) QJS_ASAN_POISON_REGION((p_), (sz_))\n"
            "#define QJS_MED_UNPOISON(p_, sz_) QJS_ASAN_UNPOISON_REGION((p_), (sz_))\n"
            "#endif\n"
            "static inline int js_arena_try_retain_empty(JSRuntime *rt, JSArena *ar, unsigned int sidx) { if (likely(rt->fast_pool_ok && !rt->in_free && !rt->malloc_state.malloc_limit && rt->empty_arena_cnt[sidx] < 32u)) { list_del(&ar->free_link); list_add_tail(&ar->free_link, &rt->arena_state.free_arena_list[sidx]); rt->empty_arena_cnt[sidx]++; return 1; } return 0; } static inline void js_arena_flush_empty(JSRuntime *rt) { for (unsigned int i = 0; i < JS_ARENA_BLOCK_SIZE_COUNT; i++) { if (!rt->empty_arena_cnt[i]) continue; struct list_head *el, *el1; list_for_each_safe(el, el1, &rt->arena_state.free_arena_list[i]) { JSArena *ar = list_entry(el, JSArena, free_link); if (ar->n_used_blocks == 0) { list_del(&ar->link); list_del(&ar->free_link); QJS_ASAN_UNPOISON_REGION(ar->blocks, (size_t)ar->n_blocks * arena_block_sizes[i]); rt->mf.js_free(rt->malloc_state.opaque, ar); } } rt->empty_arena_cnt[i] = 0; } } static inline double qjs_fast_fmod(double d1, double d2) { double ad2 = fabs(d2); if (likely(ad2 > 0.0 && ad2 < 4503599627370496.0 && d1 > -4503599627370496.0 && d1 < 4503599627370496.0)) { int64_t i1 = (int64_t)d1, i2 = (int64_t)ad2; if (likely((double)i1 == d1 && (double)i2 == ad2)) { int64_t r = i1 % i2; return (r == 0 && signbit(d1)) ? -0.0 : (double)r; } if (fabs(d1) < ad2) return d1; if (ad2 == 1.0) { double r = d1 - trunc(d1); return (r == 0.0 && signbit(d1)) ? -0.0 : r; } } return fmod(d1, d2); }\n"
            "static inline void js_hybrid_flush_med_pools(JSRuntime *rt) { for (unsigned int mb = 0; mb < 6u; mb++) { size_t usz = ((size_t)1024u << mb) - sizeof(JSMallocBlockHeader); while (rt->med_blk_pool_n[mb] > 0) { JSMallocBlockHeader *bh = (JSMallocBlockHeader *)rt->med_blk_pool[mb][--rt->med_blk_pool_n[mb]]; QJS_MED_UNPOISON(bh->user_data, usz); rt->mf.js_free(rt->malloc_state.opaque, bh); } } }\n"
            "static inline void *js_arena_malloc_med_or_large(JSRuntime *rt, size_t size, size_t total_size, size_t *pusable) { if (likely(total_size <= 32768u && QJS_MED_POOL_OK(rt))) { unsigned int bkt = (total_size <= 1024u) ? 0u : (unsigned int)(32 - __builtin_clz((uint32_t)(total_size - 1u)) - 10); size_t asz = (size_t)1024u << bkt, usz = asz - sizeof(JSMallocBlockHeader); JSMallocBlockHeader *b; if (likely(rt->med_blk_pool_n[bkt] > 0)) { b = (JSMallocBlockHeader *)rt->med_blk_pool[bkt][--rt->med_blk_pool_n[bkt]]; QJS_MED_UNPOISON(b->user_data, usz); } else { b = (JSMallocBlockHeader *)rt->mf.js_malloc(rt->malloc_state.opaque, asz); if (unlikely(!b)) return NULL; } b->u.block_idx = JS_ARENA_FREE_NIL; b->block_size_idx = (uint8_t)(0xf0u + bkt); *pusable = usz; return b->user_data; } void *ptr = arena_malloc_large(rt, size); if (ptr) *pusable = js_arena_usable_size(rt, ptr); return ptr; }\n"
            "static inline void *js_arena_malloc_fast(JSRuntime *rt, size_t size, size_t *pusable)\n"
            "{\n"
            "    if (unlikely(size == 0)) { *pusable = 0; return arena_zero_block(rt)->user_data; }\n"
            "    size_t total_size = ((size + JS_ARENA_ALIGN - 1) & ~(size_t)(JS_ARENA_ALIGN - 1)) + sizeof(JSMallocBlockHeader);\n"
            "    if (!JS_ARENA_LARGE_BLOCKS_ONLY && likely(total_size <= JS_ARENA_MAX_SMALL_SIZE)) {\n"
            "        int block_size_idx = arena_get_size_index(total_size);\n"
            "        unsigned int block_size = arena_block_sizes[block_size_idx];\n"
            "        struct list_head *head = &rt->arena_state.free_arena_list[block_size_idx], *el = head->next;\n"
            "        JSArena *ar; if (unlikely(el == head)) { ar = arena_new(rt, block_size_idx); } else { ar = list_entry(el, JSArena, free_link); if (unlikely(ar->n_used_blocks == 0 && rt->empty_arena_cnt[block_size_idx])) rt->empty_arena_cnt[block_size_idx]--; }\n"
            "        if (unlikely(!ar)) return NULL;\n"
            "        unsigned int block_idx = ar->first_free_block;\n"
            "        JSMallocBlockHeader *b = arena_get_block(ar, block_idx, block_size);\n"
            "        ar->first_free_block = b->u.free_next;\n"
            "        b->u.block_idx = block_idx;\n"
            "        if (unlikely(++ar->n_used_blocks == ar->n_blocks)) list_del(&ar->free_link);\n"
            "        *pusable = block_size - sizeof(JSMallocBlockHeader); QJS_ASAN_UNPOISON_REGION(b->user_data, *pusable);\n"
            "        return b->user_data;\n"
            "    }\n"
            "    return js_arena_malloc_med_or_large(rt, size, total_size, pusable);\n"
            "}\n"
            "static void *js_arena_malloc(JSRuntime *rt, size_t size) { size_t u; return js_arena_malloc_fast(rt, size, &u); }\n",
        )
        text = replace_once(
            text,
            "        /* large or zero-size block */\n        if (b == arena_zero_block(rt)) {\n            /* nothing to do */\n        } else {\n            rt->mf.js_free(rt->malloc_state.opaque, b);\n        }",
            "        uint8_t _mbi = (uint8_t)(b->block_size_idx - 0xf0u);\n        if (_mbi < 6u) {\n            size_t _usz = ((size_t)1024u << _mbi) - sizeof(JSMallocBlockHeader); QJS_ASAN_CHECK_NOT_POISONED(b->user_data);\n            if (likely(QJS_MED_POOL_OK(rt) && rt->med_blk_pool_n[_mbi] < 32u)) { QJS_MED_POISON(b->user_data, _usz); rt->med_blk_pool[_mbi][rt->med_blk_pool_n[_mbi]++] = b; } else { rt->mf.js_free(rt->malloc_state.opaque, b); }\n        } else if (b != arena_zero_block(rt)) {\n            rt->mf.js_free(rt->malloc_state.opaque, b); }",
        )
        text = replace_once(
            text,
            "        if (unlikely(ar->n_used_blocks == 0 && (!rt->fast_pool_ok || rt->malloc_state.malloc_limit || ar->free_link.next != ar->free_link.prev))) {",
            "        if (unlikely(ar->n_used_blocks == 0) && !js_arena_try_retain_empty(rt, ar, block_size_idx)) {",
        )
        text = replace_once(
            text,
            "    if (b->u.block_idx == JS_ARENA_FREE_NIL) {\n        if (b == arena_zero_block(rt)) {\n            return 0;",
            "    if (b->u.block_idx == JS_ARENA_FREE_NIL) {\n        uint8_t _mbi = (uint8_t)(b->block_size_idx - 0xf0u); if (_mbi < 6u) return ((size_t)1024u << _mbi) - sizeof(JSMallocBlockHeader);\n        if (b == arena_zero_block(rt)) { return 0;",
        )
        text = replace_once(
            text,
            "    if (!JS_ARENA_LARGE_BLOCKS_ONLY && total_size <= JS_ARENA_MAX_SMALL_SIZE) {",
            "    if (!JS_ARENA_LARGE_BLOCKS_ONLY && (total_size <= JS_ARENA_MAX_SMALL_SIZE || (total_size <= 32768u && QJS_MED_POOL_OK(rt)))) {",
        )
        text = replace_once(
            text,
            "            QJS_ASAN_UNPOISON_REGION(ar->blocks, (size_t)ar->n_blocks * arena_block_sizes[i]); rt->mf.js_free(rt->malloc_state.opaque, ar);\n        }\n        init_list_head(&s->arena_list[i]);\n        init_list_head(&s->free_arena_list[i]);\n    }\n}",
            "            QJS_ASAN_UNPOISON_REGION(ar->blocks, (size_t)ar->n_blocks * arena_block_sizes[i]); rt->mf.js_free(rt->malloc_state.opaque, ar);\n        }\n        rt->empty_arena_cnt[i] = 0; init_list_head(&s->arena_list[i]);\n        init_list_head(&s->free_arena_list[i]);\n    }\n    js_hybrid_flush_med_pools(rt); }",
        )
        text = replace_once(
            text,
            "        if (unlikely(--ar->n_used_blocks == 0) && unlikely(!rt->fast_pool_ok || s->malloc_limit || ar->free_link.next != ar->free_link.prev)) { list_del(&ar->link); list_del(&ar->free_link); QJS_ASAN_UNPOISON_REGION(ar->blocks, (size_t)ar->n_blocks * bsz); rt->mf.js_free(s->opaque, ar); }\n        return; }",
            '        if (unlikely(--ar->n_used_blocks == 0) && !js_arena_try_retain_empty(rt, ar, sidx)) { list_del(&ar->link); list_del(&ar->free_link); QJS_ASAN_UNPOISON_REGION(ar->blocks, (size_t)ar->n_blocks * bsz); rt->mf.js_free(s->opaque, ar); }\n        return; } uint8_t _mbi = (uint8_t)(b->block_size_idx - 0xf0u); if (likely(_mbi < 6u)) { size_t _usz = ((size_t)1024u << _mbi) - sizeof(JSMallocBlockHeader), _fsz = _usz + MALLOC_OVERHEAD; if (unlikely(_fsz > s->malloc_size)) { printf("js_free_rt: malloc_size underflow: freeing %zu but only %zu tracked\\n", _fsz, s->malloc_size); abort(); } s->malloc_count--; s->malloc_size -= _fsz; QJS_ASAN_CHECK_NOT_POISONED(b->user_data); if (likely(QJS_MED_POOL_OK(rt) && rt->med_blk_pool_n[_mbi] < 32u)) { QJS_MED_POISON(b->user_data, _usz); rt->med_blk_pool[_mbi][rt->med_blk_pool_n[_mbi]++] = b; } else { rt->mf.js_free(s->opaque, b); } return; }',
        )
        text = replace_once(
            text,
            "                sp[-2] = js_number(fmod(v1, v2));",
            "                sp[-2] = js_number(qjs_fast_fmod((double)v1, (double)v2));",
        )
        text = replace_once(
            text,
            "            dr = fmod(d1, d2);",
            "            dr = qjs_fast_fmod(d1, d2);",
        )
        text = replace_once(
            text,
            "    mn = fmod(m, 12);",
            "    mn = qjs_fast_fmod(m, 12.0);",
        )
    if "static void *js_arena_realloc(JSRuntime *rt, void *ptr, size_t size)" in text:
        text = replace_once(
            text,
            "        if (b == arena_zero_block(rt)) {\n            return js_arena_malloc(rt, size);\n        } else {",
            "        uint8_t _rmbi = (uint8_t)(b->block_size_idx - 0xf0u); if (_rmbi < 6u) { size_t _ou = ((size_t)1024u << _rmbi) - sizeof(JSMallocBlockHeader); if (size <= _ou && (_ou <= 2048u || size >= (_ou >> 2))) return ptr; void *_np = js_arena_malloc(rt, size); if (!_np) return NULL; JSMallocBlockHeader *_nb = container_of(_np, JSMallocBlockHeader, user_data); _nb->gc_obj_type = b->gc_obj_type; _nb->hybrid_young = b->hybrid_young; _nb->mark = b->mark; _nb->ref_count = b->ref_count; memcpy(_np, ptr, size < _ou ? size : _ou); js_arena_free(rt, ptr); return _np; }\n        if (b == arena_zero_block(rt)) { return js_arena_malloc(rt, size);\n        } else if (tjit_is_enabled_rt(rt) && js_arena_usable_size(rt, ptr) <= 32768u && size <= js_arena_usable_size(rt, ptr) && (js_arena_usable_size(rt, ptr) <= 2048u || size >= (js_arena_usable_size(rt, ptr) >> 1))) { return ptr; } else {",
        )
    # 5. FP-4 & FP-5: Direct TJIT coroutine resume + pooled iter_result / Promise / AsyncGenerator (0 extra lines)
    text = replace_once(
        text,
        "        pr++;\n    }\n    js_free_rt(rt, p->prop);\n    /* as an optimization we destroy the shape immediately without",
        "        pr++;\n    } JSProperty *_tjit_fprop = p->prop; int _tjit_inl_p = ((p->turbo_obj_flags & 32) && (uint8_t *)_tjit_fprop >= (uint8_t *)p && (uint8_t *)_tjit_fprop < (uint8_t *)p + 512u) ? 1 : 0; if (p->is_prototype) { _tjit_fprop = NULL; _tjit_inl_p = -1;\n    js_free_rt(rt, p->prop);\n    } /* as an optimization we destroy the shape immediately without",
    )
    text = replace_once(
        text,
        "    /* fail safe */\n    p->class_id = 0;",
        "    uint16_t _tjit_ocid = (_tjit_inl_p >= 0 && !p->is_prototype) ? p->class_id : 0; uint8_t _tjit_otf = p->turbo_obj_flags;\n    p->class_id = 0;",
    )
    text = replace_once(
        text,
        "    if (rt->gc_phase == JS_GC_PHASE_REMOVE_CYCLES && JS_REF_COUNT(p) != 0) {\n        list_add_tail(&p->header.link, &rt->gc_zero_ref_count_list);\n    } else {\n        js_free_rt(rt, p);\n    }",
        "    if (rt->gc_phase == JS_GC_PHASE_REMOVE_CYCLES && JS_REF_COUNT(p) != 0) {\n        if (_tjit_inl_p == 0 && _tjit_fprop) js_free_rt(rt, _tjit_fprop); list_add_tail(&p->header.link, &rt->gc_zero_ref_count_list);\n    } else if (!_tjit_ocid || !tjit_try_recycle_freed_obj(rt, p, _tjit_fprop, _tjit_ocid, _tjit_inl_p, _tjit_otf)) {\n        if (_tjit_inl_p == 0 && _tjit_fprop) js_free_rt(rt, _tjit_fprop); js_free_rt(rt, p);\n    }",
    )
    text = replace_once(
        text,
        "    { QJSFastValuePools *_fp = ctx->rt->fast_pools; if (likely(_fp && _fp->iter_result_shape && JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) && _fp->iter_result_shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]))) { JSProperty _props[2]; _props[0].u.value = val; _props[1].u.value = js_bool(done); return JS_NewObjectFromShape(ctx, js_dup_shape(_fp->iter_result_shape), JS_CLASS_OBJECT, _props); } }",
        "    { QJSFastValuePools *_fp = ctx->rt->fast_pools; if (likely(_fp && _fp->iter_result_shape && JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) && _fp->iter_result_shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]))) { JSValue _po; if (tjit_try_create_iter_result(ctx, _fp->iter_result_shape, val, done, &_po)) return _po; JSProperty _props[2]; _props[0].u.value = val; _props[1].u.value = js_bool(done); return JS_NewObjectFromShape(ctx, js_dup_shape(_fp->iter_result_shape), JS_CLASS_OBJECT, _props); } }",
    )
    text = replace_once(
        text,
        "static JSValue async_func_resume(JSContext *ctx, JSAsyncFunctionState *s)\n{\n    JSValue func_obj;\n    if (js_check_stack_overflow(ctx->rt, 0))",
        "static JSValue async_func_resume(JSContext *ctx, JSAsyncFunctionState *s)\n{\n    JSValue func_obj; { int _td = 0; JSValue _tr = tjit_try_resume_coro(ctx, s, &_td); if (_td) return _tr; }\n    if (js_check_stack_overflow(ctx->rt, 0))",
    )
    text = replace_once(
        text,
        "    obj = JS_IsUndefined(new_target) ? JS_NewObjectProtoClass(ctx, ctx->class_proto[JS_CLASS_PROMISE], JS_CLASS_PROMISE) : js_create_from_ctor(ctx, new_target, JS_CLASS_PROMISE);\n    if (unlikely(JS_IsException(obj))) return JS_EXCEPTION;\n#ifndef FORCE_GC_AT_MALLOC\n    if (likely(ctx->rt->fast_pools && ctx->rt->fast_pools->promise_data_count)) { s = (JSPromiseData *)ctx->rt->fast_pools->promise_data_pool[--ctx->rt->fast_pools->promise_data_count]; memset(s, 0, sizeof(*s)); } else\n#endif\n    { s = js_mallocz(ctx, sizeof(*s));",
        "    obj = JS_IsUndefined(new_target) ? tjit_try_alloc_prom_obj(ctx) : js_create_from_ctor(ctx, new_target, JS_CLASS_PROMISE);\n    if (unlikely(JS_IsException(obj))) return JS_EXCEPTION;\n#ifndef FORCE_GC_AT_MALLOC\n    if (likely(ctx->rt->fast_pools && ctx->rt->fast_pools->promise_data_count)) { s = (JSPromiseData *)ctx->rt->fast_pools->promise_data_pool[--ctx->rt->fast_pools->promise_data_count]; memset(s, 0, sizeof(*s)); } else\n#endif\n    { s = (JSPromiseData *)tjit_alloc_prom_data(ctx, sizeof(*s));",
    )
    text = replace_once(
        text,
        "    js_free_rt(rt, s); }",
        "    if (!tjit_try_recycle_prom_data(rt, s)) js_free_rt(rt, s); }",
    )
    text = replace_once(
        text,
        "    obj = js_create_from_ctor(ctx, func_obj, JS_CLASS_GENERATOR);",
        "    obj = tjit_alloc_coro_inst(ctx, func_obj, JS_CLASS_GENERATOR);",
    )
    text = replace_once(
        text,
        "    obj = js_create_from_ctor(ctx, func_obj, JS_CLASS_ASYNC_GENERATOR);",
        "    obj = tjit_alloc_coro_inst(ctx, func_obj, JS_CLASS_ASYNC_GENERATOR);",
    )
    text = replace_once(
        text,
        "    JSGeneratorData *s;\n\n    s = js_mallocz(ctx, sizeof(*s));",
        "    JSGeneratorData *s;\n\n    s = tjit_alloc_gen_data(ctx, sizeof(*s), 0);",
    )
    text = replace_once(
        text,
        "    if (s) {\n        free_generator_stack_rt(rt, s);\n        js_free_rt(rt, s);\n    }",
        "    if (s) {\n        free_generator_stack_rt(rt, s);\n        tjit_free_gen_data(rt, s, 0);\n    }",
    )
    text = replace_once(
        text,
        "    JSAsyncGeneratorData *s;\n\n    s = js_mallocz(ctx, sizeof(*s));",
        "    JSAsyncGeneratorData *s;\n\n    s = tjit_alloc_gen_data(ctx, sizeof(*s), 1);",
    )
    text = replace_once(
        text,
        "    if (s->state != JS_ASYNC_GENERATOR_STATE_COMPLETED &&\n        s->state != JS_ASYNC_GENERATOR_STATE_AWAITING_RETURN) {\n        async_func_free(rt, &s->func_state);\n    }\n    js_free_rt(rt, s);",
        "    if (s->state != JS_ASYNC_GENERATOR_STATE_COMPLETED &&\n        s->state != JS_ASYNC_GENERATOR_STATE_AWAITING_RETURN) {\n        async_func_free(rt, &s->func_state);\n    }\n    tjit_free_gen_data(rt, s, 1);",
    )
    # 6. AJ-1..AJ-4: Pending-Promise direct await, expanded job2/coro frame pools, initial_yield skip & Map iterator pools
    text = replace_once(
        text,
        "static inline JSJobEntry *qjs_job2_alloc_fast(JSContext *ctx) { QJSFastValuePools *fp = ctx->rt->fast_pools; if (likely(fp && fp->job2_count)) return (JSJobEntry *)fp->job2_pool[--fp->job2_count]; return js_malloc(ctx, sizeof(JSJobEntry) + 2 * sizeof(JSValue)); }",
        "static inline JSJobEntry *qjs_job2_alloc_fast(JSContext *ctx) { QJSFastValuePools *fp = ctx->rt->fast_pools; if (likely(fp && fp->job2_count)) return (JSJobEntry *)fp->job2_pool[--fp->job2_count]; return (JSJobEntry *)tjit_alloc_job2(ctx); }",
    )
    text = replace_once(
        text,
        "    if (likely(e->argc == 2 && rt->fast_pool_ok && !rt->in_free && !rt->malloc_state.malloc_limit && (rt->fast_pools || (rt->fast_pool_ok >= 8 ? (rt->fast_pools = js_mallocz_rt(rt, sizeof(QJSFastValuePools))) != NULL : (++rt->fast_pool_ok, false))) && rt->fast_pools->job2_count < 16u)) { rt->fast_pools->job2_pool[rt->fast_pools->job2_count++] = e; } else",
        "    if (likely(e->argc == 2 && rt->fast_pool_ok && !rt->in_free && !rt->malloc_state.malloc_limit && (rt->fast_pools || (rt->fast_pool_ok >= 8 ? (rt->fast_pools = js_mallocz_rt(rt, sizeof(QJSFastValuePools))) != NULL : (++rt->fast_pool_ok, false))) && rt->fast_pools->job2_count < 16u)) { rt->fast_pools->job2_pool[rt->fast_pools->job2_count++] = e; } else if (e->argc == 2 && tjit_recycle_job2(rt, e)) { } else",
    )
    text = replace_once(
        text,
        "        if (e->job_func == js_async_func_fast_resume_job) js_async_function_free(rt, JS_VALUE_GET_PTR(e->argv[0]));",
        "        if (e->job_func == js_async_func_fast_resume_job || e->job_func == js_async_func_fast_reject_job) js_async_function_free(rt, JS_VALUE_GET_PTR(e->argv[0]));",
    )
    text = replace_once(
        text,
        "    sf->arg_buf = js_malloc(ctx, alloc_size);",
        "    sf->arg_buf = tjit_alloc_coro_frame_buf(ctx, alloc_size);",
    )
    text = replace_once(
        text,
        "        for(sp = sf->arg_buf; sp < sf->cur_sp; sp++) {\n            JS_FreeValueRT(rt, *sp);\n        }\n        js_free_rt(rt, sf->arg_buf);",
        "        for(sp = sf->arg_buf; sp < sf->cur_sp; sp++) {\n            JS_FreeValueRT(rt, *sp);\n        }\n        tjit_free_coro_frame_buf(rt, sf->arg_buf);",
    )
    text = replace_once(
        text,
        "    /* execute the function up to 'OP_initial_yield' */\n    func_ret = async_func_resume(ctx, &s->func_state);\n    if (JS_IsException(func_ret))\n        goto fail;\n    JS_FreeValue(ctx, func_ret);",
        "    if (likely(tjit_is_enabled_rt(ctx->rt) && qjs_tjit_pools_allowed(ctx->rt) && s->func_state.frame.cur_pc[0] == OP_initial_yield && ctx->interrupt_counter > 1 && !js_check_stack_overflow(ctx->rt, 0))) { --ctx->interrupt_counter; s->func_state.frame.cur_pc++; } else {\n    func_ret = async_func_resume(ctx, &s->func_state);\n    if (JS_IsException(func_ret))\n        goto fail;\n    JS_FreeValue(ctx, func_ret); }",
    )
    text = replace_once(
        text,
        "    /* execute the function up to 'OP_initial_yield' (no yield nor\n       await are possible) */\n    func_ret = async_func_resume(ctx, &s->func_state);\n    if (JS_IsException(func_ret))\n        goto fail;\n    JS_FreeValue(ctx, func_ret);",
        "    /* fast OP_initial_yield skip when no param init bytecode precedes it */\n    if (likely(tjit_is_enabled_rt(ctx->rt) && qjs_tjit_pools_allowed(ctx->rt) && s->func_state.frame.cur_pc[0] == OP_initial_yield && ctx->interrupt_counter > 1 && !js_check_stack_overflow(ctx->rt, 0))) { --ctx->interrupt_counter; s->func_state.frame.cur_pc++; } else {\n    func_ret = async_func_resume(ctx, &s->func_state);\n    if (JS_IsException(func_ret)) \n        goto fail;\n    JS_FreeValue(ctx, func_ret); }",
    )
    text = replace_once(
        text,
        "    JSValue promise;\n    JSAsyncFunctionData *s;\n\n    s = js_mallocz(ctx, sizeof(*s));",
        "    JSValue promise;\n    JSAsyncFunctionData *s;\n\n    s = tjit_alloc_afunc_data(ctx, sizeof(*s));",
    )
    text = replace_once(
        text,
        "    remove_gc_object(&s->header);\n    js_free_rt(rt, s);\n}",
        "    remove_gc_object(&s->header);\n    tjit_free_afunc_data(rt, s);\n}",
    )
    text = replace_once(
        text,
        "            { int _af = js_async_function_await_fast(ctx, s, value); if (likely(_af != 0)) { JS_FreeValue(ctx, value); if (_af < 0) goto fail; return is_success; } }",
        "            { int _af = js_async_function_await_fast(ctx, s, value); if (_af == 0) _af = tjit_try_await_pending_afunc(ctx, s, value); if (likely(_af != 0)) { JS_FreeValue(ctx, value); if (_af < 0) goto fail; return is_success; } }",
    )
    text = replace_once(
        text,
        "static void qjs_async_direct_reaction_free(JSRuntime *rt, JSPromiseReactionData *rd);\n"
        "static void qjs_async_direct_reaction_fire(JSContext *ctx, JSPromiseReactionData *rd, JSValueConst value, bool is_reject);\n"
        "static void promise_reaction_data_free(JSRuntime *rt, JSPromiseReactionData *rd) {\n"
        "    if (unlikely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) { qjs_async_direct_reaction_free(rt, rd); return; }",
        '#include "src/common/jit/tjit_promise_coro.inc"\n'
        "static void qjs_async_direct_reaction_free(JSRuntime *rt, JSPromiseReactionData *rd); static void qjs_async_direct_reaction_fire(JSContext *ctx, JSPromiseReactionData *rd, JSValueConst value, bool is_reject);\n"
        "static void promise_reaction_data_free(JSRuntime *rt, JSPromiseReactionData *rd) {\n"
        "    if (tjit_free_coro_reaction(rt, rd)) return; if (unlikely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) { qjs_async_direct_reaction_free(rt, rd); return; }",
    )
    text = replace_once(
        text,
        "        rd = list_entry(el, JSPromiseReactionData, link); if (likely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) { list_del(&rd->link); qjs_async_direct_reaction_fire(ctx, rd, value, is_reject); continue; }",
        "        rd = list_entry(el, JSPromiseReactionData, link); if (JS_VALUE_GET_TAG(rd->resolving_funcs[0]) == JS_TAG_CATCH_OFFSET) { list_del(&rd->link); tjit_trigger_coro_reaction(ctx, rd, value); continue; } if (likely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) { list_del(&rd->link); qjs_async_direct_reaction_fire(ctx, rd, value, is_reject); continue; }",
    )
    text = replace_once(
        text,
        "            if (unlikely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) {",
        "            if (JS_VALUE_GET_TAG(rd->resolving_funcs[0]) == JS_TAG_CATCH_OFFSET) { tjit_mark_coro_reaction(rt, rd, mark_func); continue; } if (unlikely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) {",
    )
    text = replace_once(
        text,
        "        if (it->kind == JS_ITERATOR_KIND_VALUE) {\n            return js_dup(args[1]);\n        } else {\n            return js_create_array(ctx, 2, args);\n        }",
        "        if (it->kind == JS_ITERATOR_KIND_VALUE) {\n            return js_dup(args[1]);\n        } else {\n            return tjit_create_pair_array_fast(ctx, args[0], args[1]);\n        }",
    )
    # 7. LB-6: Gated fast JSON.parse & JSON.stringify (0 net line-count delta in generated quickjs.c)
    text = replace_once(
        text,
        "static JSValue js_json_parse(JSContext *ctx, JSValueConst this_val,\n                             int argc, JSValueConst *argv)\n{\n    JSValue obj;\n    const char *str;\n    size_t len;\n\n    str = JS_ToCStringLen(ctx, &len, argv[0]);",
        '#include "src/common/jit/tjit_json_fast.inc"\nstatic JSValue js_json_parse(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)\n{\n    JSValue obj;\n    const char *str;\n    size_t len;\n\n    if (!(argc > 1 && JS_IsFunction(ctx, argv[1]))) { int _jp_ok = 0; JSValue _jpr = tjit_fast_json_parse(ctx, argv[0], &_jp_ok); if (_jp_ok) return _jpr; } str = JS_ToCStringLen(ctx, &len, argv[0]);',
    )
    text = replace_once(
        text,
        "    StringBuffer b_s; if (JS_IsUndefined(replacer) && JS_IsUndefined(space0) && !qjs_json_decline_consume(ctx, obj))",
        "    { int _js_ok = 0; JSValue _jsr = tjit_fast_json_stringify(ctx, obj, replacer, space0, &_js_ok); if (_js_ok) return _jsr; } StringBuffer b_s; if (JS_IsUndefined(replacer) && JS_IsUndefined(space0) && !qjs_json_decline_consume(ctx, obj))",
    )
    # 8. H2: Zero-copy medium-string slice (>= 64B) with root-parent >64KB pinning guard (0 net line delta)
    text = replace_once(
        text,
        "    if (len > (JS_STRING_SLICE_LEN_MAX >> p->is_wide_char)) {",
        "    { int _rlen = (p->kind == JS_STRING_KIND_SLICE) ? ((JSStringSlice *)(void *)&p[1])->parent->len : p->len; if (len > (JS_STRING_SLICE_LEN_MAX >> p->is_wide_char) || (tjit_is_enabled_rt(ctx->rt) && len >= (64 >> p->is_wide_char) && (_rlen <= (65536 >> p->is_wide_char) || len >= (_rlen >> 5)))) {",
    )
    text = replace_once(
        text,
        "        slice->start = start << p->is_wide_char; // chars -> bytes\n        JS_REF_COUNT(p)++;\n        return JS_MKPTR(JS_TAG_STRING, q);\n    }",
        "        slice->start = start << p->is_wide_char; // chars -> bytes\n        JS_REF_COUNT(p)++;\n        return JS_MKPTR(JS_TAG_STRING, q);\n    } }",
    )
    text = replace_once(
        text,
        "    if (!JS_IsException(msg)) {\n        JS_DefinePropertyValue(ctx, obj, JS_ATOM_message, msg,\n                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);\n    }",
        "    if (JS_IsException(msg) ||\n        JS_DefinePropertyValue(ctx, obj, JS_ATOM_message, msg, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {\n        if (ctx->rt->in_out_of_memory) { JS_FreeValue(ctx, obj); return JS_EXCEPTION; }\n    }",
    )
    text = replace_once(
        text,
        '    if (JS_IsUndefined(O) || JS_IsNull(O))\n        return JS_ThrowTypeError(ctx, "cannot convert to object");\n\n    if (JS_IsObject(regexp)) {',
        '    if (JS_IsUndefined(O) || JS_IsNull(O))\n        return JS_ThrowTypeError(ctx, "cannot convert to object");\n    if (argc >= 1 && unlikely(ctx->rt->tjit_rt != NULL)) { if (atom == JS_ATOM_Symbol_match) { int _zmg_ok = 0; JSValue _zmg = tjit_fast_regexp_match_nonglobal(ctx, O, regexp, 1, &_zmg_ok); if (_zmg_ok) return _zmg; } else if (atom == JS_ATOM_Symbol_search) { int _zsr_ok = 0; JSValue _zsr = tjit_fast_regexp_search(ctx, O, regexp, 1, &_zsr_ok); if (_zsr_ok) return _zsr; } }\n    if (JS_IsObject(regexp)) {',
    )
    # 9. Embedded JSWeakRefRecord + O(1) weak_pprev unlink & 2-bucket inline_buckets in JSMapState (0 net line delta)
    text = replace_once(
        text,
        "    JSValue key;\n    JSValue value;\n} JSMapRecord;",
        "    JSValue key;\n"
        "    JSValue value; JSWeakRefRecord weak_rec; struct JSWeakRefRecord **weak_pprev;\n"
        "} JSMapRecord;",
    )
    text = replace_once(
        text,
        "    uint32_t record_count_threshold; /* count at which a hash table\n"
        "                                        resize is needed */\n"
        "} JSMapState;",
        "    uint32_t record_count_threshold;\n"
        "    struct list_head inline_buckets[2];\n"
        "} JSMapState;",
    )
    text = replace_once(
        text,
        "    s->hash_size = 1;\n"
        "    s->hash_table = js_malloc(ctx, sizeof(s->hash_table[0]) * s->hash_size);\n"
        "    if (!s->hash_table)\n"
        "        goto fail;\n"
        "    init_list_head(&s->hash_table[0]);\n"
        "    s->record_count_threshold = 4;",
        "    s->hash_size = 2;\n"
        "    s->hash_table = s->inline_buckets;\n"
        "    init_list_head(&s->inline_buckets[0]);\n"
        "    init_list_head(&s->inline_buckets[1]);\n"
        "    /* inline 2-bucket fast init */\n"
        "    s->record_count_threshold = 4;",
    )
    text = replace_once(
        text,
        "    new_hash_size = (s->hash_size == 1) ? 8 : (s->hash_size * 2);\n\n\n\n"
        "    new_hash_table = js_realloc(ctx, s->hash_table,\n"
        "                                sizeof(new_hash_table[0]) * new_hash_size);",
        "    if (s->hash_table == s->inline_buckets) {\n"
        "        new_hash_size = 8;\n"
        "        new_hash_table = js_malloc(ctx, sizeof(new_hash_table[0]) * new_hash_size);\n"
        "    } else {\n"
        "        new_hash_size = (s->hash_size == 1) ? 8 : (s->hash_size * 2);\n"
        "        new_hash_table = js_realloc(ctx, s->hash_table, sizeof(new_hash_table[0]) * new_hash_size); }",
    )
    text = replace_once(
        text,
        "        JSWeakRefRecord *wr = js_malloc(ctx, sizeof(*wr));\n"
        "        if (unlikely(!wr)) { js_free(ctx, mr); return NULL; }\n"
        "        wr->kind = JS_WEAK_REF_KIND_MAP; wr->u.map_record = mr; insert_weakref_record(key, wr); mr->key = unsafe_unconst(key);",
        "        JSWeakRefRecord *wr = &mr->weak_rec;\n"
        "        /* embedded weak_rec: zero malloc */\n"
        "        wr->kind = JS_WEAK_REF_KIND_MAP; wr->u.map_record = mr; insert_weakref_record(key, wr); mr->key = unsafe_unconst(key);",
    )
    text = replace_once(
        text,
        "static void delete_map_weak_ref(JSRuntime *rt, JSMapRecord *mr)\n"
        "{\n"
        "    JSWeakRefRecord **pwr, *wr;\n"
        "\n"
        "    pwr = get_first_weak_ref(mr->key);\n"
        "    for(;;) {\n"
        "        wr = *pwr;\n"
        "        assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_MAP && wr->u.map_record == mr)\n"
        "            break;\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;\n"
        "    js_free_rt(rt, wr);\n"
        "}",
        "static void delete_map_weak_ref(JSRuntime *rt, JSMapRecord *mr)\n"
        "{\n"
        "    (void)rt; JSWeakRefRecord *wr = &mr->weak_rec, *next = wr->next_weak_ref, **pwr = mr->weak_pprev;\n"
        "    if (likely(pwr && *pwr == wr)) {\n"
        "        *pwr = next; if (next && next->kind == JS_WEAK_REF_KIND_MAP) next->u.map_record->weak_pprev = pwr; return;\n"
        "    }\n"
        "    pwr = get_first_weak_ref(mr->key); bool owned = true;\n"
        "    for(;;) {\n"
        "        JSWeakRefRecord *cur = *pwr; assert(cur != NULL);\n"
        "        if (cur == wr) break;\n"
        "        owned = ((unsigned)cur->kind <= (unsigned)JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY);\n"
        "        pwr = &cur->next_weak_ref;\n"
        "    }\n"
        "    *pwr = next; if (next && next->kind == JS_WEAK_REF_KIND_MAP) next->u.map_record->weak_pprev = owned ? pwr : NULL;\n"
        "}",
    )
    text = replace_once(
        text,
        "        js_free_rt(rt, s->hash_table);\n        js_free_rt(rt, s);",
        "        if (s->hash_table != s->inline_buckets) js_free_rt(rt, s->hash_table);\n"
        "        js_free_rt(rt, s);",
    )
    text = replace_once(
        text,
        "    pwr = get_first_weak_ref(wrd->target);\n"
        "    for(;;) {\n"
        "        wr = *pwr;\n"
        "        assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_WEAK_REF && wr->u.weak_ref_data == wrd)\n"
        "            break;\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;",
        "    pwr = get_first_weak_ref(wrd->target); bool owned = true;\n"
        "    for(;;) {\n"
        "        wr = *pwr; assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_WEAK_REF && wr->u.weak_ref_data == wrd) break;\n"
        "        owned = ((unsigned)wr->kind <= (unsigned)JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY);\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;\n"
        "    if (wr->next_weak_ref && wr->next_weak_ref->kind == JS_WEAK_REF_KIND_MAP) wr->next_weak_ref->u.map_record->weak_pprev = owned ? pwr : NULL;",
    )
    text = replace_once(
        text,
        "    pwr = get_first_weak_ref(fre->target);\n"
        "    for(;;) {\n"
        "        wr = *pwr;\n"
        "        assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY && wr->u.fin_rec_entry == fre)\n"
        "            break;\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;",
        "    pwr = get_first_weak_ref(fre->target); bool owned = true;\n"
        "    for(;;) {\n"
        "        wr = *pwr; assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY && wr->u.fin_rec_entry == fre) break;\n"
        "        owned = ((unsigned)wr->kind <= (unsigned)JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY);\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;\n"
        "    if (wr->next_weak_ref && wr->next_weak_ref->kind == JS_WEAK_REF_KIND_MAP) wr->next_weak_ref->u.map_record->weak_pprev = owned ? pwr : NULL;",
    )
    text = replace_once(
        text,
        "    for(wr = *first_weak_ref; wr != NULL; wr = wr_next) {\n"
        "        wr_next = wr->next_weak_ref;\n"
        "        switch(wr->kind) {",
        "    for(wr = *first_weak_ref; wr != NULL; wr = wr_next) {\n"
        "        JSWeakRefKindEnum wr_kind = wr->kind; wr_next = wr->next_weak_ref;\n"
        "        switch(wr_kind) {",
    )
    text = replace_once(
        text,
        "        default:\n"
        "            abort();\n"
        "        }\n"
        "        js_free_rt(rt, wr);\n"
        "    }\n"
        "\n"
        "    *first_weak_ref = NULL; /* fail safe */",
        "        default:\n"
        "            abort();\n"
        "        }\n"
        "        if (wr_kind != JS_WEAK_REF_KIND_MAP) js_free_rt(rt, wr);\n"
        "    }\n"
        "\n"
        "    *first_weak_ref = NULL; /* fail safe */",
    )
    text = replace_once(
        text,
        "static void insert_weakref_record(JSValueConst target,\n"
        "                                  struct JSWeakRefRecord *wr)\n"
        "{\n"
        "    JSWeakRefRecord **pwr = get_first_weak_ref(target);\n"
        "    /* Add the weak reference */\n"
        "    wr->next_weak_ref = *pwr;\n"
        "    *pwr = wr;\n"
        "}",
        "static void insert_weakref_record(JSValueConst target,\n"
        "                                  struct JSWeakRefRecord *wr)\n"
        "{\n"
        "    JSWeakRefRecord **pwr = get_first_weak_ref(target), *first = *pwr; wr->next_weak_ref = first;\n"
        "    if (wr->kind == JS_WEAK_REF_KIND_MAP) wr->u.map_record->weak_pprev = pwr;\n"
        "    if (first && first->kind == JS_WEAK_REF_KIND_MAP) first->u.map_record->weak_pprev = &wr->next_weak_ref;\n"
        "    *pwr = wr;\n"
        "}",
    )
    # 10. AA3a + AA3b + AA3c: JSMapRecord pool, symmetric JS_NewObjectFromShape obj_pool consumer & Promise/CFunctionData pooling
    text = replace_once(
        text,
        "static JSValue JS_NewObjectFromShape(JSContext *ctx, JSShape *sh, JSClassID class_id,\n                                     JSProperty *props)\n{\n    JSObject *p;\n    int i;",
        "static JSValue JS_NewObjectFromShape(JSContext *ctx, JSShape *sh, JSClassID class_id,\n                                     JSProperty *props)\n{\n    JSObject *p;\n    int i; { JSValue _tjo; if (tjit_try_new_shape_obj(ctx, sh, class_id, props, &_tjo)) return _tjo; }",
    )
    text = replace_once(
        text,
        "    uint32_t h; JSMapRecord *mr = js_malloc(ctx, sizeof(*mr));",
        "    uint32_t h; JSMapRecord *mr = tjit_alloc_map_record(ctx);",
    )
    text = replace_once(
        text,
        "        mr->key = js_linearize_string_rope(ctx, key); if (unlikely(JS_IsException(mr->key))) { js_free(ctx, mr); return NULL; }",
        "        mr->key = js_linearize_string_rope(ctx, key); if (unlikely(JS_IsException(mr->key))) { tjit_free_map_record(ctx->rt, mr); return NULL; }",
    )
    text = replace_once(
        text,
        "    if (--mr->ref_count == 0) {\n        list_del(&mr->link);\n        js_free_rt(rt, mr);\n    }",
        "    if (--mr->ref_count == 0) {\n        list_del(&mr->link);\n        tjit_free_map_record(rt, mr);\n    }",
    )
    text = replace_once(
        text,
        "    if (--mr->ref_count == 0) {\n        /* the record can be safely removed */\n        assert(mr->empty);\n        list_del(&mr->link);\n        js_free_rt(rt, mr);\n    }",
        "    if (--mr->ref_count == 0) {\n        /* the record can be safely removed */\n        assert(mr->empty);\n        list_del(&mr->link);\n        tjit_free_map_record(rt, mr);\n    }",
    )
    text = replace_once(
        text,
        "            if (!mr->empty) {\n                if (!s->is_weak)\n                    JS_FreeValueRT(rt, mr->key);\n                JS_FreeValueRT(rt, mr->value);\n            }\n            js_free_rt(rt, mr);",
        "            if (!mr->empty) {\n                if (!s->is_weak)\n                    JS_FreeValueRT(rt, mr->key);\n                JS_FreeValueRT(rt, mr->value);\n            }\n            tjit_free_map_record(rt, mr);",
    )
    text = replace_once(
        text,
        "        if (s->hash_table != s->inline_buckets) js_free_rt(rt, s->hash_table);\n        js_free_rt(rt, s);",
        "        if (s->hash_table != s->inline_buckets) js_free_rt(rt, s->hash_table);\n        tjit_free_coll_state(rt, s);",
    )
    text = replace_once(
        text,
        "        case JS_WEAK_REF_KIND_MAP:\n            mr = wr->u.map_record;\n            JS_FreeValueRT(rt, mr->value);\n            js_free_rt(rt, mr);\n            break;",
        "        case JS_WEAK_REF_KIND_MAP:\n            mr = wr->u.map_record;\n            JS_FreeValueRT(rt, mr->value);\n            tjit_free_map_record(rt, mr);\n            break;",
    )
    text = replace_once(
        text,
        "    if (JS_IsUndefined(ctor) || js_same_value(ctx, ctor, ctx->promise_ctor))\n        return js_promise_new(ctx, JS_UNDEFINED, resolving_funcs);",
        "    if (JS_IsUndefined(ctor) || js_same_value(ctx, ctor, ctx->promise_ctor)) {\n        JSValue _pfast; if (resolving_funcs && tjit_try_new_promise_capability(ctx, resolving_funcs, &_pfast)) return _pfast; return js_promise_new(ctx, JS_UNDEFINED, resolving_funcs); }",
    )
    text = replace_once(
        text,
        "    sh_alloc = js_malloc(ctx, get_shape_size(hash_size, prop_size));",
        "    sh_alloc = tjit_alloc_shape_blk(ctx, get_shape_size(hash_size, prop_size));",
    )
    text = replace_once(
        text,
        "    size = get_shape_size(hash_size, sh1->prop_size);\n    sh_alloc = js_malloc(ctx, size);",
        "    size = get_shape_size(hash_size, sh1->prop_size);\n    sh_alloc = tjit_alloc_shape_blk(ctx, size);",
    )
    text = replace_once(
        text,
        "    remove_gc_object(&sh->header);\n    js_free_rt(rt, get_alloc_from_shape(sh));",
        "    { size_t _sh_sz = get_shape_size(sh->prop_hash_mask ? sh->prop_hash_mask + 1 : 0, sh->prop_size); remove_gc_object(&sh->header);\n    tjit_free_shape_blk(rt, get_alloc_from_shape(sh), _sh_sz); }",
    )
    text = replace_once(
        text,
        "        sh_alloc = js_malloc(ctx, get_shape_size(new_hash_size, new_size));",
        "        sh_alloc = tjit_alloc_shape_blk(ctx, get_shape_size(new_hash_size, new_size));",
    )
    text = replace_once(
        text,
        "        js_free(ctx, get_alloc_from_shape(old_sh));",
        "        tjit_free_shape_blk(ctx->rt, get_alloc_from_shape(old_sh), get_shape_size(old_sh->prop_hash_mask ? old_sh->prop_hash_mask + 1 : 0, old_sh->prop_size));",
    )
    return text


def post_debugger_overlay(text):
    sig = "static JSValue JS_CallInternal(JSContext *caller_ctx, JSValueConst func_obj,"
    idx_call = text.index(sig)
    idx_restart = text.index(" restart: ", idx_call)
    idx_call_end = text.index("\n}\n", idx_restart)
    sub_body = text[idx_restart:idx_call_end]
    osr_tail = "if (unlikely(rt->tjit_rt != NULL) && sp == stack_buf && b->func_kind == JS_FUNC_NORMAL && !(flags & JS_CALL_FLAG_GENERATOR)) { int _or = tjit_try_osr(ctx, b, sf, var_buf, arg_buf, stack_buf, &sp, &pc, var_refs, this_obj, func_obj, new_target, argc, argv, &ret_val); if (_or == 1) goto done; if (_or == 2) goto exception; } }"
    if "qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)" in sub_body:
        d1 = "if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n                goto exception;"
        d2 = "if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n                    goto exception;"
        r1 = (
            "{ int _dp = qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_); if (unlikely(_dp)) goto exception; "
            + osr_tail
            + "\n                if (0) goto exception;"
        )
        r2 = (
            "{ int _dp = qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_); if (unlikely(_dp)) goto exception; "
            + osr_tail
            + "\n                    if (0) goto exception;"
        )
        if sub_body.count(d1) != 3 or sub_body.count(d2) != 4:
            raise ValueError("JS_CallInternal debug branch interrupt poll anchors changed")
        sub_body = sub_body.replace(d1, r1).replace(d2, r2)
    else:
        p1 = "if (unlikely(js_poll_interrupts(ctx)))\n                goto exception;"
        p2 = "if (unlikely(js_poll_interrupts(ctx)))\n                    goto exception;"
        r1 = (
            "if (unlikely(--ctx->interrupt_counter <= 0)) { if (__js_poll_interrupts(ctx)) goto exception; "
            + osr_tail
            + "\n                if (0) goto exception;"
        )
        r2 = (
            "if (unlikely(--ctx->interrupt_counter <= 0)) { if (__js_poll_interrupts(ctx)) goto exception; "
            + osr_tail
            + "\n                    if (0) goto exception;"
        )
        if sub_body.count(p1) != 3 or sub_body.count(p2) != 4:
            raise ValueError("JS_CallInternal branch interrupt poll anchors changed")
        sub_body = sub_body.replace(p1, r1).replace(p2, r2)
    text = text[:idx_restart] + sub_body + text[idx_call_end:]

    # 6. Non-reentrant external ArrayBuffer callback & pre-callback TypedArray view invalidation
    text = replace_once(
        text,
        "    uint8_t shared; /* if shared, the array buffer cannot be detached */",
        "    uint8_t shared; uint8_t in_realloc; /* non-reentrant callback lock */",
    )
    text = replace_once(
        text,
        "    abuf->shared = (class_id == JS_CLASS_SHARED_ARRAY_BUFFER);",
        "    abuf->shared = (class_id == JS_CLASS_SHARED_ARRAY_BUFFER); abuf->in_realloc = 0;",
    )
    if "        if (abuf->data) qjs_debug_on_array_buffer_free(rt, p, abuf);\n" in text:
        text = replace_once(
            text,
            "        if (abuf->data) qjs_debug_on_array_buffer_free(rt, p, abuf);\n"
            "        if (abuf->shared && rt->sab_funcs.sab_free) { rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, abuf->data);\n"
            "        } else {\n"
            "            if (abuf->realloc_func)\n"
            "                abuf->realloc_func(rt, abuf->opaque, abuf->data, 0);\n"
            "        }",
            "        if (abuf->data) qjs_debug_on_array_buffer_free(rt, p, abuf);\n"
            "        { uint8_t _sh = abuf->shared, *_dt = abuf->data; JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func; void *_op = abuf->opaque;\n"
            "          p->u.array_buffer = NULL; abuf->data = NULL; abuf->byte_length = 0; abuf->detached = true; abuf->realloc_func = NULL; abuf->opaque = NULL;\n"
            "          if (_sh && rt->sab_funcs.sab_free) rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, _dt);\n"
            "          else if (_rf) { abuf->in_realloc = 1; _rf(rt, _op, _dt, 0); abuf->in_realloc = 0; }\n"
            "        }",
        )
        text = replace_once(
            text,
            "    if (!abuf || abuf->detached) return;\n"
            "    if (abuf->data) qjs_debug_on_array_buffer_free(ctx->rt, JS_VALUE_GET_OBJ(obj), abuf);\n"
            "    if (abuf->realloc_func) {\n"
            "        abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, 0);\n"
            "        /* The backing data has been released. Do not release it again when\n"
            "           the detached ArrayBuffer object is later finalized. */\n"
            "        abuf->realloc_func = NULL;\n"
            "        abuf->opaque = NULL;\n"
            "    }\n"
            "    abuf->data = NULL;\n"
            "    abuf->byte_length = 0;\n"
            "    abuf->detached = true;\n\n"
            "    list_for_each(el, &abuf->array_list) {\n"
            "        JSTypedArray *ta;\n"
            "        JSObject *p;\n\n"
            "        ta = list_entry(el, JSTypedArray, link);\n"
            "        p = ta->obj;\n"
            "        /* Note: the typed array length and offset fields are not modified */\n"
            "        if (p->class_id != JS_CLASS_DATAVIEW) {\n"
            "            p->u.array.count = 0;\n"
            "            p->u.array.u.ptr = NULL;\n"
            "        }\n"
            "    }",
            "    if (!abuf || abuf->detached || abuf->in_realloc) return;\n"
            "    if (abuf->data) qjs_debug_on_array_buffer_free(ctx->rt, JS_VALUE_GET_OBJ(obj), abuf);\n"
            "    { JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func;\n"
            "      void *_op = abuf->opaque;\n"
            "      uint8_t *_dt = abuf->data;\n"
            "      abuf->realloc_func = NULL;\n"
            "      abuf->opaque = NULL;\n"
            "      abuf->data = NULL;\n"
            "      abuf->byte_length = 0;\n"
            "      abuf->detached = true;\n"
            "      list_for_each(el, &abuf->array_list) {\n"
            "          JSTypedArray *ta = list_entry(el, JSTypedArray, link);\n"
            "          JSObject *p = ta->obj;\n"
            "          if (p->class_id != JS_CLASS_DATAVIEW) {\n"
            "              p->u.array.count = 0;\n"
            "              p->u.array.u.ptr = NULL;\n"
            "          }\n"
            "      }\n"
            "      if (_rf) {\n"
            "          JSValue _keep = JS_DupValue(ctx, obj);\n"
            "          abuf->in_realloc = 1;\n"
            "          _rf(ctx->rt, _op, _dt, 0);\n"
            "          abuf->in_realloc = 0;\n"
            "          JS_FreeValue(ctx, _keep);\n"
            "      } }",
        )
        text = replace_once(
            text,
            "        { uint8_t *dbg_old_ = abuf->data;\n"
            "        data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, max_int(len, 1));\n"
            "        if (!data) return JS_ThrowOutOfMemory(ctx);",
            '        { if (unlikely(abuf->in_realloc)) return JS_ThrowTypeError(ctx, "ArrayBuffer resize is not reentrant"); uint8_t *dbg_old_ = abuf->data;\n'
            "        abuf->in_realloc = 1; data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, max_int(len, 1)); abuf->in_realloc = 0;\n"
            "        if (!data) return JS_ThrowOutOfMemory(ctx);",
        )
    else:
        text = replace_once(
            text,
            "        if (abuf->shared && rt->sab_funcs.sab_free) {\n"
            "            rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, abuf->data);\n"
            "        } else {\n"
            "            if (abuf->realloc_func)\n"
            "                abuf->realloc_func(rt, abuf->opaque, abuf->data, 0);\n"
            "        }",
            "        { uint8_t _sh = abuf->shared, *_dt = abuf->data; JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func; void *_op = abuf->opaque;\n"
            "          p->u.array_buffer = NULL; abuf->data = NULL; abuf->byte_length = 0; abuf->detached = true; abuf->realloc_func = NULL; abuf->opaque = NULL;\n"
            "          if (_sh && rt->sab_funcs.sab_free) rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, _dt);\n"
            "          else if (_rf) { abuf->in_realloc = 1; _rf(rt, _op, _dt, 0); abuf->in_realloc = 0; }\n"
            "          (void)0;\n"
            "        }",
        )
        text = replace_once(
            text,
            "    if (!abuf || abuf->detached)\n"
            "        return;\n"
            "    if (abuf->realloc_func) {\n"
            "        abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, 0);\n"
            "        /* The backing data has been released. Do not release it again when\n"
            "           the detached ArrayBuffer object is later finalized. */\n"
            "        abuf->realloc_func = NULL;\n"
            "        abuf->opaque = NULL;\n"
            "    }\n"
            "    abuf->data = NULL;\n"
            "    abuf->byte_length = 0;\n"
            "    abuf->detached = true;\n\n"
            "    list_for_each(el, &abuf->array_list) {\n"
            "        JSTypedArray *ta;\n"
            "        JSObject *p;\n\n"
            "        ta = list_entry(el, JSTypedArray, link);\n"
            "        p = ta->obj;\n"
            "        /* Note: the typed array length and offset fields are not modified */\n"
            "        if (p->class_id != JS_CLASS_DATAVIEW) {\n"
            "            p->u.array.count = 0;\n"
            "            p->u.array.u.ptr = NULL;\n"
            "        }\n"
            "    }",
            "    if (!abuf || abuf->detached || abuf->in_realloc)\n"
            "        return;\n"
            "    { JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func;\n"
            "      void *_op = abuf->opaque;\n"
            "      uint8_t *_dt = abuf->data;\n"
            "      abuf->realloc_func = NULL;\n"
            "      abuf->opaque = NULL;\n"
            "      abuf->data = NULL;\n"
            "      abuf->byte_length = 0;\n"
            "      abuf->detached = true;\n"
            "      list_for_each(el, &abuf->array_list) {\n"
            "          JSTypedArray *ta = list_entry(el, JSTypedArray, link);\n"
            "          JSObject *p = ta->obj;\n"
            "          if (p->class_id != JS_CLASS_DATAVIEW) {\n"
            "              p->u.array.count = 0;\n"
            "              p->u.array.u.ptr = NULL;\n"
            "          }\n"
            "      }\n"
            "      if (_rf) {\n"
            "          JSValue _keep = JS_DupValue(ctx, obj);\n"
            "          abuf->in_realloc = 1;\n"
            "          _rf(ctx->rt, _op, _dt, 0);\n"
            "          abuf->in_realloc = 0;\n"
            "          JS_FreeValue(ctx, _keep);\n"
            "      } }",
        )
        text = replace_once(
            text,
            "        data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data,\n"
            "                                  max_int(len, 1));\n"
            "        if (!data)\n"
            "            return JS_ThrowOutOfMemory(ctx);",
            '        if (unlikely(abuf->in_realloc)) return JS_ThrowTypeError(ctx, "ArrayBuffer resize is not reentrant");\n'
            "        abuf->in_realloc = 1; data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, max_int(len, 1)); abuf->in_realloc = 0;\n"
            "        if (!data)\n"
            "            return JS_ThrowOutOfMemory(ctx);",
        )
    text = replace_once(
        text,
        "    if (abuf->detached)\n"
        "        return JS_ThrowTypeErrorDetachedArrayBuffer(ctx);\n"
        "    pmax_len = NULL;",
        "    if (abuf->detached) return JS_ThrowTypeErrorDetachedArrayBuffer(ctx);\n"
        '    if (unlikely(abuf->in_realloc)) return JS_ThrowTypeError(ctx, "ArrayBuffer transfer is not reentrant");\n'
        "    pmax_len = NULL;",
    )
    text = replace_once(
        text,
        "        ret = js_array_buffer_constructor3(ctx, JS_UNDEFINED, new_len, pmax_len, JS_CLASS_ARRAY_BUFFER, bs, realloc_func, opaque, false);\n"
        "        if (JS_IsException(ret))\n"
        "            return ret;\n"
        "        new_bs = realloc_func(ctx->rt, opaque, bs, new_len);\n"
        "        if (!new_bs) {\n"
        "            JSArrayBuffer *dest = JS_GetOpaque(ret, JS_CLASS_ARRAY_BUFFER);\n"
        "            dest->data = NULL; dest->byte_length = 0; dest->detached = true; dest->realloc_func = NULL; dest->opaque = NULL;\n"
        "            JS_FreeValue(ctx, ret);\n"
        "            return JS_ThrowOutOfMemory(ctx);\n"
        "        }\n"
        "        bs = new_bs;\n"
        "        if (new_len > old_len)\n"
        "            memset(bs + old_len, 0, new_len - old_len);\n"
        "        { JSArrayBuffer *dest = JS_GetOpaque(ret, JS_CLASS_ARRAY_BUFFER);\n"
        "          dest->data = bs; }",
        "        ret = js_array_buffer_constructor3(ctx, JS_UNDEFINED, new_len, pmax_len, JS_CLASS_ARRAY_BUFFER, (uint8_t *)1, realloc_func, NULL, false);\n"
        "        if (JS_IsException(ret))\n"
        "            return ret;\n"
        "        abuf->in_realloc = 1; new_bs = realloc_func(ctx->rt, opaque, bs, new_len); abuf->in_realloc = 0;\n"
        "        if (!new_bs) {\n"
        "            JSArrayBuffer *dest = JS_GetOpaque(ret, JS_CLASS_ARRAY_BUFFER);\n"
        "            dest->data = NULL; dest->byte_length = 0; dest->detached = true; dest->realloc_func = NULL; dest->opaque = NULL;\n"
        "            JS_FreeValue(ctx, ret);\n"
        "            return JS_ThrowOutOfMemory(ctx);\n"
        "        }\n"
        "        bs = new_bs;\n"
        "        if (new_len > old_len)\n"
        "            memset(bs + old_len, 0, new_len - old_len);\n"
        "        { JSArrayBuffer *dest = JS_GetOpaque(ret, JS_CLASS_ARRAY_BUFFER);\n"
        "          dest->data = bs; dest->opaque = opaque; }",
    )
    return text
