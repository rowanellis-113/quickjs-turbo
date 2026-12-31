/* QuickJS-Turbo AArch64 Stubs: RC Recycle, Free-Vals, Pools & DCS Epilogue */
/*
 * QuickJS-Turbo Three-Tier Light-JIT — AArch64 (ARM64 / AAPCS64) Native IC & Call/Ctor RX Stubs
 *
 * Shared strict-W^X runtime assembly trampolines emitted once per TJitRuntime:
 *   1. tjit_a64_ensure_poly_get_stub   — Polymorphic (2..16-way + MRU swap) & 2-way Megamorphic
 *                                        OP_get_field / OP_get_field2 stub (OWN, PROTO, UNSET,
 *                                        GETTER_FIELD, GETTER_BOOL, 7B inline JS getter).
 *   2. tjit_a64_ensure_poly_put_stub   — Polymorphic (2..16-way + MRU swap), JS_IC_TRANSITION
 *                                        same-capacity shape transition & Megamorphic OP_put_field stub.
 *   3. tjit_a64_ensure_direct_call_stub— Multi-lane JS-to-JS native call IC trampoline (4-way
 *                                        TJitCallICSite + 0-JSStackFrame Thin-Tiny / Thin-General
 *                                        lanes + Eager-JSStackFrame FClosure lane + CFunc/Bound fast bridge).
 *   4. tjit_a64_ensure_direct_ctor_stub— Native OP_call_constructor IC trampoline (new Array,
 *                                        complete boilerplate ctor, pooled JSObject pop & direct BLR).
 *
 * Pinned Caller Registers Preserved Across All Stubs (AAPCS64 callee-saved):
 *   X19 (A64_TJIT_ST)    : TJitState *st
 *   X20 (A64_TJIT_CTX)   : JSContext *ctx
 *   X21 (A64_TJIT_SP)    : JSValue *sp (updated in place on stub hit)
 *   X22 (A64_TJIT_LOC)   : JSValue *var_buf
 *   X23 (A64_TJIT_ARG)   : JSValue *arg_buf
 *   X24 (A64_TJIT_CPOOL) : JSValue *cpool
 *   X25 (A64_TJIT_BC)    : const uint8_t *byte_code_buf
 *   X26                  : JSFunctionBytecode *b
 */

_Static_assert(sizeof(JSStackFrame) <= 96 && (sizeof(JSStackFrame) & 7u) == 0u,
               "AArch64 thin frame reserves 96B below TJitState for lazy JSStackFrame");

/* N2: Shared Zero-Frame Pure-ASM RC==1 Leaf Plain-Object Pool Recycler Stub for AArch64.
 *   Inputs:
 *     X0 = JSContext *ctx (preserved!)
 *     X3 = JSObject *p
 *   Preserves:
 *     X0, X1, X2, X15 (caller-saved LR!), X18..X29 (uses ONLY X3..X14 & emitter IP0/IP1).
 *   Outputs:
 *     W3 = 1 : Hit (unlinked, props & shape decref'd, recycled into jrt->obj_pool[bkt])
 *     W3 = 0 : Miss (zero side effects) */
/* V2: Shared Zero-Frame Pure-ASM RC==1 Non-Atom JSString (NORMAL & SLICE) Arena Recycler Stub.
 * Inputs: X0 = JSContext *ctx, X3 = JSString *sv.
 * Preserves: X0, X1, X2, X15 (caller-saved LR), X18..X29.
 * Outputs: W3 = 1 on hit (freed directly into JSArena), W3 = 0 (0 side effects) on miss. */
static uint8_t *tjit_a64_ensure_recycle_rc1_obj_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->recycle_rc1_obj_stub)
        return jrt->recycle_rc1_obj_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    _Static_assert(offsetof(JSShape, property_ic_refs) == offsetof(JSShape, is_hashed) + 1,
                   "JSShape is_hashed + property_ic_refs packed 32-bit layout");
    _Static_assert(sizeof(JSShapeProperty) == 8, "JSShapeProperty 8B");
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t bail_lbl = tb_new_label(c), ext_prop_lbl = tb_new_label(c),
            chk_pool_lbl = tb_new_label(c);
    int32_t b1_lbl = tb_new_label(c), b2_lbl = tb_new_label(c), b3_lbl = tb_new_label(c);
    int32_t norm_ok_lbl = tb_new_label(c), norm_miss_obj_lbl = tb_new_label(c);
    int32_t have_min_lbl = tb_new_label(c), sh_guard_ok_lbl = tb_new_label(c);
    int32_t prop_lp_lbl = tb_new_label(c), prop_nx_lbl = tb_new_label(c),
            commit_lbl = tb_new_label(c);
    int32_t no_sr2_lbl = tb_new_label(c), sh_rel_dn_lbl = tb_new_label(c);

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t ob_bidx_off = (int32_t)offsetof(JSMallocBlockHeader, u.block_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    int32_t ob_bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                         (int32_t)offsetof(JSMallocBlockHeader, user_data);
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    JSShapeProperty dp_tm;
    memset(&dp_tm, 0, sizeof(dp_tm));
    dp_tm.flags = JS_PROP_TMASK;
    uint32_t prop_tmask_u32 = 0;
    memcpy(&prop_tmask_u32, &dp_tm, 4);

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    int32_t inl_off =
        (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
    int32_t inl_cap_off = inl_off - (int32_t)sizeof(TJitInlinePropHdr) +
                          (int32_t)offsetof(TJitInlinePropHdr, property_capacity);

    int32_t try_arr_lbl = tb_new_label(c), arr_ext_p_lbl = tb_new_label(c),
            arr_p_ok_lbl = tb_new_label(c);
    int32_t arr_min_lbl = tb_new_label(c), arr_sh_ok_lbl = tb_new_label(c),
            arr_lp_lbl = tb_new_label(c);
    int32_t arr_nx_lbl = tb_new_label(c), arr_commit_lbl = tb_new_label(c),
            arr_nosr_lbl = tb_new_label(c);
    int32_t arr_shdn_lbl = tb_new_label(c);
    int32_t norm_miss_arr_lbl = tb_new_label(c), arr_norm_ok_lbl = tb_new_label(c);
    int32_t prop_rc1_lbl = tb_new_label(c), arr_rc1_lbl = tb_new_label(c);
    int32_t self_entry_lbl = tb_new_label(c);

    a64_bti_c(c);
    tb_bind_label(c, self_entry_lbl);
    int32_t non_plain_lbl = tb_new_label(c), try_zero_obj_lbl = tb_new_label(c);
    int32_t plain_hdr_ok_lbl = tb_new_label(c);
    /* 1. Shared header, weakref & arena block checks (X3 = p; X0, X1, X2, X15 preserved!) */
    a64_ldr32(c, A64_X11, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X11, 1);
    a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
    a64_ldr64(c, A64_X11, A64_X3, (int64_t)offsetof(JSObject, first_weak_ref));
    a64_cbnz_lbl(c, 1, A64_X11, bail_lbl);
    a64_ldrh(c, A64_X11, A64_X3, ob_bidx_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_FREE_NIL);
    a64_b_cond_lbl(c, A64_CC_EQ, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X3, ob_bsi_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_BLOCK_SIZE_COUNT);
    a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);

    /* 2. JSRuntime (X4) & embedded constant TJitRuntime (X5) state guards */
    if (jrt->owner_rt)
        a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        a64_ldr64(c, A64_X4, A64_X0, (int64_t)offsetof(JSContext, rt));
    a64_ldrb(c, A64_X11, A64_X4, (int64_t)offsetof(JSRuntime, fast_pool_ok));
    a64_cbz_lbl(c, 0, A64_X11, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X4, (int64_t)offsetof(JSRuntime, in_free));
    a64_cbnz_lbl(c, 0, A64_X11, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X4, (int64_t)bf->rt_gc_phase_off);
    a64_mov_ri32(c, A64_X12, (int32_t)bf->rt_gc_phase_mask);
    a64_tst_rr(c, 0, A64_X11, A64_X12);
    a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X4, (int64_t)offsetof(JSRuntime, hybrid_free_active));
    a64_cbnz_lbl(c, 0, A64_X11, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X4, (int64_t)offsetof(JSRuntime, hybrid_gc_report));
    a64_cbnz_lbl(c, 0, A64_X11, bail_lbl);
    a64_ldr64(c, A64_X11, A64_X4, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
    a64_cbnz_lbl(c, 1, A64_X11, bail_lbl);
    a64_mov_ri64(c, A64_X5, (uint64_t)(uintptr_t)jrt);
    a64_ldrb(c, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, enabled));
    a64_cbz_lbl(c, 0, A64_X11, bail_lbl);

    int32_t try_arr_fast_hdr_lbl = tb_new_label(c);
    /* AA2a + AF2: Fused 32-bit plain JS_CLASS_OBJECT & fast JS_CLASS_ARRAY header guards */
    if (bf->obj_hdr32_ok) {
        a64_ldr32(c, A64_X11, A64_X3, (int64_t)bf->obj_hdr32_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_plain_hdr32_mask);
        a64_and_rr(c, 0, A64_X12, A64_X11, A64_X12);
        a64_mov_ri32(c, A64_X13, (int32_t)bf->obj_plain_hdr32_val);
        a64_cmp_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, plain_hdr_ok_lbl);
        if (bf->obj_arr_hdr32_ok) {
            a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_arr_hdr32_mask);
            a64_and_rr(c, 0, A64_X12, A64_X11, A64_X12);
            a64_mov_ri32(c, A64_X13, (int32_t)bf->obj_arr_hdr32_val);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, try_arr_fast_hdr_lbl);
        }
        a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_ldrh(c, A64_X11, A64_X3, (int64_t)offsetof(JSObject, class_id));
        a64_b_lbl(c, non_plain_lbl);
        tb_bind_label(c, plain_hdr_ok_lbl);
    } else {
        a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_ldrh(c, A64_X11, A64_X3, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_OBJECT);
        a64_b_cond_lbl(c, A64_CC_NE, non_plain_lbl);
        a64_ldrb(c, A64_X12, A64_X3, (int64_t)bf->obj_tflags_other_off);
        a64_mov_ri32(c, A64_X13, (int32_t)bf->obj_tflags_other_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
    }

    /* 3. Classify p->prop (X8) into bucket W6 (0..4) & verify obj_pool_n[bkt] < 2048 (0-prop -> prom_obj_pool!) */
    a64_ldr64(c, A64_X8, A64_X3, (int64_t)offsetof(JSObject, prop));
    a64_cbz_lbl(c, 1, A64_X8, try_zero_obj_lbl);
    a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_tflags32_off);
    a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_tflags32_mask);
    a64_tst_rr(c, 0, A64_X11, A64_X12);
    a64_b_cond_lbl(c, A64_CC_EQ, ext_prop_lbl);
    a64_add_ri(c, 1, A64_X11, A64_X3, inl_off);
    a64_cmp_rr(c, 1, A64_X8, A64_X11);
    a64_b_cond_lbl(c, A64_CC_NE, ext_prop_lbl);
    int32_t b4_lbl = tb_new_label(c);
    a64_ldr32(c, A64_X11, A64_X3, inl_cap_off);
    a64_cmp_ri(c, 0, A64_X11, 28);
    a64_b_cond_lbl(c, A64_CC_HS, b4_lbl);
    a64_cmp_ri(c, 0, A64_X11, 16);
    a64_b_cond_lbl(c, A64_CC_HS, b3_lbl);
    a64_cmp_ri(c, 0, A64_X11, 8);
    a64_b_cond_lbl(c, A64_CC_HS, b2_lbl);
    a64_cmp_ri(c, 0, A64_X11, 4);
    a64_b_cond_lbl(c, A64_CC_HS, b1_lbl);
    a64_cmp_ri(c, 0, A64_X11, 2);
    a64_b_cond_lbl(c, A64_CC_LO, bail_lbl);
    a64_movz(c, 0, A64_X6, 0, 0);
    a64_b_lbl(c, chk_pool_lbl);
    tb_bind_label(c, b4_lbl);
    a64_mov_ri32(c, A64_X6, 4);
    a64_b_lbl(c, chk_pool_lbl);
    tb_bind_label(c, b3_lbl);
    a64_mov_ri32(c, A64_X6, 3);
    a64_b_lbl(c, chk_pool_lbl);
    tb_bind_label(c, b2_lbl);
    a64_mov_ri32(c, A64_X6, 2);
    a64_b_lbl(c, chk_pool_lbl);
    tb_bind_label(c, b1_lbl);
    a64_mov_ri32(c, A64_X6, 1);
    a64_b_lbl(c, chk_pool_lbl);

    tb_bind_label(c, ext_prop_lbl);
    a64_ldrh(c, A64_X11, A64_X8, ob_bidx_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_FREE_NIL);
    a64_b_cond_lbl(c, A64_CC_EQ, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X8, ob_bsi_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_BLOCK_SIZE_COUNT);
    a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, prop_bkt_by_size_idx));
    a64_add_rr(c, 1, A64_X12, A64_X12, A64_X11);
    a64_ldrb(c, A64_X6, A64_X12, 0);
    a64_cmp_ri(c, 0, A64_X6, 4);
    a64_b_cond_lbl(c, A64_CC_HI, bail_lbl);

    tb_bind_label(c, chk_pool_lbl);
    a64_add_ri(c, 1, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, obj_pool_n));
    a64_add_ext64(c, A64_X11, A64_X11, A64_X6, 2);
    a64_ldr32(c, A64_X12, A64_X11, 0);
    a64_cmp_ri(c, 0, A64_X12, 2048);
    a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);

    /* 4. Shape checks (X7 = fsh, W9 = fpcnt): prop_count <= 28, 1024-way norm_sh_cache, sh_rc >= 2 */
    a64_ldr64(c, A64_X7, A64_X3, (int64_t)offsetof(JSObject, shape));
    a64_ldr32(c, A64_X9, A64_X7, (int64_t)offsetof(JSShape, prop_count));
    a64_cmp_ri(c, 0, A64_X9, 28);
    a64_b_cond_lbl(c, A64_CC_HI, bail_lbl);
    a64_cbz_lbl(c, 0, A64_X9, norm_ok_lbl);
    a64_lsr_ri(c, 1, A64_X11, A64_X7, 5);
    a64_mov_ri32(c, A64_X12, (int32_t)TJIT_NORM_SH_CACHE_MASK);
    a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, norm_sh_cache));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X11, 3);
    a64_ldr64(c, A64_X13, A64_X12, 0);
    a64_cmp_rr(c, 1, A64_X13, A64_X7);
    a64_b_cond_lbl(c, A64_CC_NE, norm_miss_obj_lbl);
    tb_bind_label(c, norm_ok_lbl);

    a64_ldr32(c, A64_X11, A64_X7, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X11, 2);
    a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
    a64_ldr32(c, A64_X12, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
    a64_mov_ri32(c, A64_X13, 1);
    a64_tbz_lbl(c, A64_X12, 7, have_min_lbl);
    a64_lsr_ri(c, 0, A64_X13, A64_X12, 8);
    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
    tb_bind_label(c, have_min_lbl);
    a64_cmp_rr(c, 0, A64_X11, A64_X13);
    a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
    a64_b_cond_lbl(c, A64_CC_GT, sh_guard_ok_lbl);
    a64_mov_ri32(c, A64_X13, 1024);
    a64_orr_rr(c, 0, A64_X6, A64_X6, A64_X13);
    a64_tbnz_lbl(c, A64_X12, 6, sh_guard_ok_lbl);
    a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(JSRuntime, property_ic_gc_mode));
    a64_mov_ri32(c, A64_X13, (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
    a64_tst_rr(c, 0, A64_X14, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, sh_guard_ok_lbl);
    a64_ldr64(c, A64_X14, A64_X7, (int64_t)offsetof(JSShape, proto));
    a64_cbz_lbl(c, 1, A64_X14, sh_guard_ok_lbl);
    a64_ldr32(c, A64_X13, A64_X14, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_LE, bail_lbl);
    tb_bind_label(c, sh_guard_ok_lbl);

    /* 5. AA2a: Unrolled 1..4 primitive-property tag-OR fast lane + progressive 2-slot loop */
    int32_t prop_one_lbl = tb_new_label(c), prop_loop_entry_lbl = tb_new_label(c);
    int32_t pf1_lbl = tb_new_label(c), pf2_lbl = tb_new_label(c), pf3_lbl = tb_new_label(c);
    a64_cbz_lbl(c, 0, A64_X9, commit_lbl);
    a64_cmp_ri(c, 0, A64_X9, 4);
    a64_b_cond_lbl(c, A64_CC_HI, prop_loop_entry_lbl);
    a64_cmp_ri(c, 0, A64_X9, 2);
    a64_b_cond_lbl(c, A64_CC_EQ, pf2_lbl);
    a64_b_cond_lbl(c, A64_CC_LO, pf1_lbl);
    a64_cmp_ri(c, 0, A64_X9, 3);
    a64_b_cond_lbl(c, A64_CC_EQ, pf3_lbl);
    a64_ldr32(c, A64_X11, A64_X8, 8);
    a64_ldr32(c, A64_X12, A64_X8, 24);
    a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_ldr32(c, A64_X12, A64_X8, 40);
    a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_ldr32(c, A64_X12, A64_X8, 56);
    a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_tbz_lbl(c, A64_X11, 31, commit_lbl);
    a64_b_lbl(c, prop_loop_entry_lbl);
    tb_bind_label(c, pf3_lbl);
    a64_ldr32(c, A64_X11, A64_X8, 8);
    a64_ldr32(c, A64_X12, A64_X8, 24);
    a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_ldr32(c, A64_X12, A64_X8, 40);
    a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_tbz_lbl(c, A64_X11, 31, commit_lbl);
    a64_b_lbl(c, prop_loop_entry_lbl);
    tb_bind_label(c, pf2_lbl);
    a64_ldr32(c, A64_X11, A64_X8, 8);
    a64_ldr32(c, A64_X12, A64_X8, 24);
    a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_tbz_lbl(c, A64_X11, 31, commit_lbl);
    a64_b_lbl(c, prop_loop_entry_lbl);
    tb_bind_label(c, pf1_lbl);
    a64_ldr32(c, A64_X11, A64_X8, 8);
    a64_tbz_lbl(c, A64_X11, 31, commit_lbl);
    tb_bind_label(c, prop_loop_entry_lbl);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    a64_movz(c, 0, A64_X10, 0, 0);
    tb_bind_label(c, prop_lp_lbl);
    a64_add_ri(c, 0, A64_X11, A64_X10, 2);
    a64_cmp_rr(c, 0, A64_X11, A64_X9);
    a64_b_cond_lbl(c, A64_CC_HI, prop_one_lbl);
    a64_ldr32(c, A64_X11, A64_X8, 8);
    a64_ldr32(c, A64_X12, A64_X8, 24);
    a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_tbnz_lbl(c, A64_X11, 31, prop_one_lbl);
    a64_add_ri(c, 1, A64_X8, A64_X8, 32);
    a64_add_ri(c, 0, A64_X10, A64_X10, 2);
    a64_cmp_rr(c, 0, A64_X10, A64_X9);
    a64_b_cond_lbl(c, A64_CC_LO, prop_lp_lbl);
    a64_b_lbl(c, commit_lbl);
    tb_bind_label(c, prop_one_lbl);
    a64_ldp_jsval(c, A64_X11, A64_X12, A64_X8, 0);
    a64_tbz_lbl(c, A64_X12, 31, prop_nx_lbl);
    a64_ldr32(c, A64_X13, A64_X11, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_LE, prop_rc1_lbl);
    a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
    a64_str32(c, A64_X13, A64_X11, A64_QJS_REF_COUNT_OFF);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X8, 0);
    tb_bind_label(c, prop_nx_lbl);
    a64_add_ri(c, 1, A64_X8, A64_X8, 16);
    a64_add_ri(c, 0, A64_X10, A64_X10, 1);
    a64_cmp_rr(c, 0, A64_X10, A64_X9);
    a64_b_cond_lbl(c, A64_CC_LO, prop_lp_lbl);

    /* 6. Commit: fast non-recursive sh_rc > min_rc path skips 27-insn reload; bit 10 triggers Y1b recheck */
    {
        int32_t commit_slow_lbl = tb_new_label(c), obj_unlink_lbl = tb_new_label(c);
        tb_bind_label(c, commit_lbl);
        a64_tbnz_lbl(c, A64_X6, 10, commit_slow_lbl);
        a64_ldr32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, obj_unlink_lbl);

        tb_bind_label(c, commit_slow_lbl);
        a64_ubfm(c, 0, A64_X6, A64_X6, 0, 2);
        a64_add_ri(c, 1, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, obj_pool_n));
        a64_add_ext64(c, A64_X11, A64_X11, A64_X6, 2);
        a64_ldr32(c, A64_X12, A64_X11, 0);
        a64_cmp_ri(c, 0, A64_X12, 2048);
        a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);

        a64_ldr32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
        a64_ldr32(c, A64_X10, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
        a64_movz(c, 0, A64_X11, 0, 0);
        a64_tbz_lbl(c, A64_X10, 7, no_sr2_lbl);
        a64_lsr_ri(c, 0, A64_X11, A64_X10, 8);
        tb_bind_label(c, no_sr2_lbl);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_cmp_rr(c, 0, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
        a64_b_cond_lbl(c, A64_CC_GT, sh_rel_dn_lbl);
        a64_tbnz_lbl(c, A64_X10, 6, sh_rel_dn_lbl);
        a64_ldr32(c, A64_X13, A64_X4, (int64_t)offsetof(JSRuntime, property_ic_gc_mode));
        a64_mov_ri32(c, A64_X14, (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
        a64_tst_rr(c, 0, A64_X13, A64_X14);
        a64_b_cond_lbl(c, A64_CC_NE, sh_rel_dn_lbl);
        a64_ldr64(c, A64_X13, A64_X7, (int64_t)offsetof(JSShape, proto));
        a64_cbz_lbl(c, 1, A64_X13, sh_rel_dn_lbl);
        a64_ldr32(c, A64_X14, A64_X13, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_LE, bail_lbl);
        a64_mov_ri32(c, A64_X11, JS_IC_PROTO_WEAK);
        a64_orr_rr(c, 0, A64_X10, A64_X10, A64_X11);
        a64_strb(c, A64_X10, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
        a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X13, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, sh_rel_dn_lbl);
        a64_str32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, obj_unlink_lbl);
    }

    a64_ldr64(c, A64_X11, A64_X3, (int64_t)offsetof(struct list_head, next));
    a64_ldr64(c, A64_X12, A64_X3, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X12, A64_X11, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X11, A64_X12, (int64_t)offsetof(struct list_head, next));

    a64_mov_ri32(c, A64_X11, gc_byte_val);
    a64_strb(c, A64_X11, A64_X3, gc_byte_off);
    a64_str32(c, A64_XZR, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_mov_ri32(c, A64_X11, bf->obj_ext_mask);
    a64_strb(c, A64_X11, A64_X3, (int64_t)bf->obj_ext_off);
    a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_tflags32_off);
    a64_mov_ri32(c, A64_X12, bf->obj_tflags32_mask);
    a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_strb(c, A64_X11, A64_X3, (int64_t)bf->obj_tflags32_off);
    a64_str64(c, A64_XZR, A64_X3, (int64_t)offsetof(JSObject, u.opaque));

    a64_add_ri(c, 1, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, obj_pool_n));
    a64_add_ext64(c, A64_X11, A64_X11, A64_X6, 2);
    a64_ldr32(c, A64_X12, A64_X11, 0);
    a64_add_ri(c, 0, A64_X13, A64_X12, 1);
    a64_str32(c, A64_X13, A64_X11, 0);
    a64_lsl_ri(c, 1, A64_X13, A64_X6, 14);
    a64_add_ri(c, 1, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, obj_pool));
    a64_add_rr(c, 1, A64_X11, A64_X11, A64_X13);
    a64_add_ext64(c, A64_X11, A64_X11, A64_X12, 3);
    a64_str64(c, A64_X3, A64_X11, 0);
    a64_mov_ri32(c, A64_X3, 1);
    a64_ret(c);

    /* Out-of-line pure-ASM norm_sh_cache miss verifier for JS_CLASS_OBJECT (X7=fsh, W9=fpcnt, X12=&norm_sh_cache[nslot]; preserves X6, X8) */
    tb_bind_label(c, norm_miss_obj_lbl);
    {
        int32_t nm_lp = tb_new_label(c);
        a64_ldr32(c, A64_X11, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X11, 2);
        a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
        a64_ldr32(c, A64_X11, A64_X7, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_add_ri(c, 0, A64_X11, A64_X11, 1);
        a64_add_ext64(c, A64_X11, A64_X7, A64_X11, 2);
        a64_mov_rr(c, 0, A64_X10, A64_X9);
        a64_mov_ri32(c, A64_X14, (int32_t)prop_tmask_u32);
        tb_bind_label(c, nm_lp);
        a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(JSShape, hash_table));
        a64_tst_rr(c, 0, A64_X13, A64_X14);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_add_ri(c, 1, A64_X11, A64_X11, (int64_t)sizeof(JSShapeProperty));
        a64_subs_ri32(c, A64_X10, A64_X10, 1);
        a64_b_cond_lbl(c, A64_CC_NE, nm_lp);
        a64_str64(c, A64_X7, A64_X12, 0);
        a64_b_lbl(c, norm_ok_lbl);
    }

    /* 7. Fast JS_CLASS_ARRAY -> jrt->arr_pool (prop_count==1) & jrt->re_res_pool (prop_count==3) ASM recycling */
    tb_bind_label(c, try_arr_lbl);
    a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_fast_arr_off);
    a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_fast_arr_mask);
    a64_tst_rr(c, 0, A64_X11, A64_X12);
    a64_b_cond_lbl(c, A64_CC_EQ, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_ext_off);
    a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_ext_mask);
    a64_tst_rr(c, 0, A64_X11, A64_X12);
    a64_b_cond_lbl(c, A64_CC_EQ, bail_lbl);
    tb_bind_label(c, try_arr_fast_hdr_lbl);
    a64_ldr64(c, A64_X8, A64_X3, (int64_t)offsetof(JSObject, prop));
    a64_cbz_lbl(c, 1, A64_X8, bail_lbl);
    a64_ldr32(c, A64_X11, A64_X8, 8);
    a64_tbnz_lbl(c, A64_X11, 31, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_tflags32_off);
    a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_tflags32_mask);
    a64_tst_rr(c, 0, A64_X11, A64_X12);
    a64_b_cond_lbl(c, A64_CC_EQ, arr_ext_p_lbl);
    a64_add_ri(c, 1, A64_X11, A64_X3, inl_off);
    a64_cmp_rr(c, 1, A64_X8, A64_X11);
    a64_b_cond_lbl(c, A64_CC_NE, arr_ext_p_lbl);
    a64_ldr32(c, A64_X10, A64_X3, inl_cap_off);
    a64_cbz_lbl(c, 0, A64_X10, bail_lbl);
    a64_b_lbl(c, arr_p_ok_lbl);

    tb_bind_label(c, arr_ext_p_lbl);
    a64_ldrh(c, A64_X11, A64_X8, ob_bidx_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_FREE_NIL);
    a64_b_cond_lbl(c, A64_CC_EQ, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X8, ob_bsi_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_BLOCK_SIZE_COUNT);
    a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, prop_slots_by_size_idx));
    a64_add_rr(c, 1, A64_X12, A64_X12, A64_X11);
    a64_ldrb(c, A64_X10, A64_X12, 0);
    a64_cbz_lbl(c, 0, A64_X10, bail_lbl);

    int32_t arr_empty_vals_lbl = tb_new_label(c);
    /* W10 = prop_cap_slots; now resolve W9 = acnt, X8 = avals, W6 = val_cap_slots */
    tb_bind_label(c, arr_p_ok_lbl);
    a64_ldr32(c, A64_X9, A64_X3, (int64_t)offsetof(JSObject, u.array.count));
    a64_cmp_ri(c, 0, A64_X9, 31);
    a64_b_cond_lbl(c, A64_CC_HI, bail_lbl);
    a64_ldr64(c, A64_X8, A64_X3, (int64_t)offsetof(JSObject, u.array.u.values));
    a64_cbz_lbl(c, 1, A64_X8, arr_empty_vals_lbl);
    a64_ldrh(c, A64_X11, A64_X8, ob_bidx_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_FREE_NIL);
    a64_b_cond_lbl(c, A64_CC_EQ, bail_lbl);
    a64_ldrb(c, A64_X11, A64_X8, ob_bsi_off);
    a64_cmp_ri(c, 0, A64_X11, JS_ARENA_BLOCK_SIZE_COUNT);
    a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, val_slots_by_size_idx));
    a64_add_rr(c, 1, A64_X12, A64_X12, A64_X11);
    a64_ldrb(c, A64_X6, A64_X12, 0);

    a64_ldr64(c, A64_X7, A64_X3, (int64_t)offsetof(JSObject, shape));
    a64_ldr32(c, A64_X11, A64_X7, (int64_t)offsetof(JSShape, prop_count));
    a64_cmp_ri(c, 0, A64_X11, 1);
    a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
    a64_ldr32(c, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, arr_pool_n));
    a64_cmp_ri(c, 0, A64_X11, (int64_t)TJIT_ARR_POOL_MAX);
    a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);
    a64_sub_ri(c, 0, A64_X11, A64_X6, 8);
    a64_cmp_ri(c, 0, A64_X11, 23);
    a64_b_cond_lbl(c, A64_CC_HI, bail_lbl);
    a64_lsr_ri(c, 1, A64_X11, A64_X7, 5);
    a64_mov_ri32(c, A64_X12, (int32_t)TJIT_NORM_SH_CACHE_MASK);
    a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, norm_sh_cache));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X11, 3);
    a64_ldr64(c, A64_X13, A64_X12, 0);
    a64_cmp_rr(c, 1, A64_X13, A64_X7);
    a64_b_cond_lbl(c, A64_CC_NE, norm_miss_arr_lbl);
    tb_bind_label(c, arr_norm_ok_lbl);

    a64_ldr32(c, A64_X11, A64_X7, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X11, 2);
    a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
    a64_ldr32(c, A64_X12, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
    a64_mov_ri32(c, A64_X13, 1);
    a64_tbz_lbl(c, A64_X12, 7, arr_min_lbl);
    a64_lsr_ri(c, 0, A64_X13, A64_X12, 8);
    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
    tb_bind_label(c, arr_min_lbl);
    a64_cmp_rr(c, 0, A64_X11, A64_X13);
    a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
    a64_b_cond_lbl(c, A64_CC_GT, arr_sh_ok_lbl);
    a64_mov_ri32(c, A64_X13, 1024);
    a64_orr_rr(c, 0, A64_X6, A64_X6, A64_X13);
    a64_tbnz_lbl(c, A64_X12, 6, arr_sh_ok_lbl);
    a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(JSRuntime, property_ic_gc_mode));
    a64_mov_ri32(c, A64_X13, (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
    a64_tst_rr(c, 0, A64_X14, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, arr_sh_ok_lbl);
    a64_ldr64(c, A64_X14, A64_X7, (int64_t)offsetof(JSShape, proto));
    a64_cbz_lbl(c, 1, A64_X14, arr_sh_ok_lbl);
    a64_ldr32(c, A64_X13, A64_X14, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_LE, bail_lbl);
    tb_bind_label(c, arr_sh_ok_lbl);

    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);

    {
        int32_t af1_lbl = tb_new_label(c), af2_lbl = tb_new_label(c), af3_lbl = tb_new_label(c);
        int32_t arr_loop_entry = tb_new_label(c), arr_one_lbl = tb_new_label(c);
        a64_cbz_lbl(c, 0, A64_X9, arr_commit_lbl);
        a64_cmp_ri(c, 0, A64_X9, 4);
        a64_b_cond_lbl(c, A64_CC_HI, arr_loop_entry);
        a64_cmp_ri(c, 0, A64_X9, 2);
        a64_b_cond_lbl(c, A64_CC_EQ, af2_lbl);
        a64_b_cond_lbl(c, A64_CC_LO, af1_lbl);
        a64_cmp_ri(c, 0, A64_X9, 3);
        a64_b_cond_lbl(c, A64_CC_EQ, af3_lbl);
        a64_ldr32(c, A64_X11, A64_X8, 8);
        a64_ldr32(c, A64_X12, A64_X8, 24);
        a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_ldr32(c, A64_X12, A64_X8, 40);
        a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_ldr32(c, A64_X12, A64_X8, 56);
        a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_tbz_lbl(c, A64_X11, 31, arr_commit_lbl);
        a64_movz(c, 0, A64_X10, 0, 0);
        a64_b_lbl(c, arr_one_lbl);
        tb_bind_label(c, af3_lbl);
        a64_ldr32(c, A64_X11, A64_X8, 8);
        a64_ldr32(c, A64_X12, A64_X8, 24);
        a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_ldr32(c, A64_X12, A64_X8, 40);
        a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_tbz_lbl(c, A64_X11, 31, arr_commit_lbl);
        a64_movz(c, 0, A64_X10, 0, 0);
        a64_b_lbl(c, arr_one_lbl);
        tb_bind_label(c, af2_lbl);
        a64_ldr32(c, A64_X11, A64_X8, 8);
        a64_ldr32(c, A64_X12, A64_X8, 24);
        a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_tbz_lbl(c, A64_X11, 31, arr_commit_lbl);
        a64_movz(c, 0, A64_X10, 0, 0);
        a64_b_lbl(c, arr_one_lbl);
        tb_bind_label(c, af1_lbl);
        a64_ldr32(c, A64_X11, A64_X8, 8);
        a64_tbz_lbl(c, A64_X11, 31, arr_commit_lbl);
        a64_movz(c, 0, A64_X10, 0, 0);
        a64_b_lbl(c, arr_one_lbl);

        tb_bind_label(c, arr_loop_entry);
        a64_movz(c, 0, A64_X10, 0, 0);
        tb_bind_label(c, arr_lp_lbl);
        a64_add_ri(c, 0, A64_X11, A64_X10, 2);
        a64_cmp_rr(c, 0, A64_X11, A64_X9);
        a64_b_cond_lbl(c, A64_CC_HI, arr_one_lbl);
        a64_ldr32(c, A64_X11, A64_X8, 8);
        a64_ldr32(c, A64_X12, A64_X8, 24);
        a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_tbnz_lbl(c, A64_X11, 31, arr_one_lbl);
        a64_add_ri(c, 1, A64_X8, A64_X8, 32);
        a64_add_ri(c, 0, A64_X10, A64_X10, 2);
        a64_cmp_rr(c, 0, A64_X10, A64_X9);
        a64_b_cond_lbl(c, A64_CC_LO, arr_lp_lbl);
        a64_b_lbl(c, arr_commit_lbl);
        tb_bind_label(c, arr_one_lbl);
    }
    a64_ldp_jsval(c, A64_X11, A64_X12, A64_X8, 0);
    a64_tbz_lbl(c, A64_X12, 31, arr_nx_lbl);
    a64_ldr32(c, A64_X13, A64_X11, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_LE, arr_rc1_lbl);
    a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
    a64_str32(c, A64_X13, A64_X11, A64_QJS_REF_COUNT_OFF);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X8, 0);
    tb_bind_label(c, arr_nx_lbl);
    a64_add_ri(c, 1, A64_X8, A64_X8, 16);
    a64_add_ri(c, 0, A64_X10, A64_X10, 1);
    a64_cmp_rr(c, 0, A64_X10, A64_X9);
    a64_b_cond_lbl(c, A64_CC_LO, arr_lp_lbl);

    {
        int32_t arr_commit_slow = tb_new_label(c), arr_unlink_lbl = tb_new_label(c);
        tb_bind_label(c, arr_commit_lbl);
        a64_tbnz_lbl(c, A64_X6, 10, arr_commit_slow);
        a64_ldr32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, arr_unlink_lbl);

        tb_bind_label(c, arr_commit_slow);
        a64_ubfm(c, 0, A64_X6, A64_X6, 0, 7);
        a64_ldr32(c, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, arr_pool_n));
        a64_cmp_ri(c, 0, A64_X11, (int64_t)TJIT_ARR_POOL_MAX);
        a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);

        a64_ldr32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
        a64_ldr32(c, A64_X10, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
        a64_movz(c, 0, A64_X11, 0, 0);
        a64_tbz_lbl(c, A64_X10, 7, arr_nosr_lbl);
        a64_lsr_ri(c, 0, A64_X11, A64_X10, 8);
        tb_bind_label(c, arr_nosr_lbl);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_cmp_rr(c, 0, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
        a64_b_cond_lbl(c, A64_CC_GT, arr_shdn_lbl);
        a64_tbnz_lbl(c, A64_X10, 6, arr_shdn_lbl);
        a64_ldr32(c, A64_X13, A64_X4, (int64_t)offsetof(JSRuntime, property_ic_gc_mode));
        a64_mov_ri32(c, A64_X14, (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
        a64_tst_rr(c, 0, A64_X13, A64_X14);
        a64_b_cond_lbl(c, A64_CC_NE, arr_shdn_lbl);
        a64_ldr64(c, A64_X13, A64_X7, (int64_t)offsetof(JSShape, proto));
        a64_cbz_lbl(c, 1, A64_X13, arr_shdn_lbl);
        a64_ldr32(c, A64_X14, A64_X13, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_LE, bail_lbl);
        a64_mov_ri32(c, A64_X11, JS_IC_PROTO_WEAK);
        a64_orr_rr(c, 0, A64_X10, A64_X10, A64_X11);
        a64_strb(c, A64_X10, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
        a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X13, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, arr_shdn_lbl);
        a64_str32(c, A64_X12, A64_X7, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, arr_unlink_lbl);
    }

    a64_ldr64(c, A64_X11, A64_X3, (int64_t)offsetof(struct list_head, next));
    a64_ldr64(c, A64_X12, A64_X3, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X12, A64_X11, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X11, A64_X12, (int64_t)offsetof(struct list_head, next));

    a64_mov_ri32(c, A64_X11, gc_byte_val);
    a64_strb(c, A64_X11, A64_X3, gc_byte_off);
    a64_str32(c, A64_XZR, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_ubfm(c, 0, A64_X11, A64_X6, 0, 7);
    a64_str32(c, A64_X11, A64_X3, (int64_t)offsetof(JSObject, u.array.u1.size));
    a64_ldr32(c, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, arr_pool_n));
    a64_add_ri(c, 0, A64_X12, A64_X11, 1);
    a64_str32(c, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, arr_pool_n));
    a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, arr_pool));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X11, 3);
    a64_str64(c, A64_X3, A64_X12, 0);
    a64_mov_ri32(c, A64_X3, 1);
    a64_ret(c);

    /* AA2a: Empty JS_NewArray (values == NULL, count == 0, prop_count == 1) -> recycle (p, p->prop) into obj_pool[bkt] */
    tb_bind_label(c, arr_empty_vals_lbl);
    {
        int32_t ae_min_lbl = tb_new_label(c);
        a64_cbnz_lbl(c, 0, A64_X9, bail_lbl);
        a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_tflags32_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_tflags32_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_ldr64(c, A64_X8, A64_X3, (int64_t)offsetof(JSObject, prop));
        a64_ldrb(c, A64_X11, A64_X8, ob_bsi_off);
        a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, prop_bkt_by_size_idx));
        a64_add_rr(c, 1, A64_X12, A64_X12, A64_X11);
        a64_ldrb(c, A64_X6, A64_X12, 0);
        a64_cmp_ri(c, 0, A64_X6, 4);
        a64_b_cond_lbl(c, A64_CC_HI, bail_lbl);
        a64_add_ri(c, 1, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, obj_pool_n));
        a64_add_ext64(c, A64_X11, A64_X11, A64_X6, 2);
        a64_ldr32(c, A64_X12, A64_X11, 0);
        a64_cmp_ri(c, 0, A64_X12, 2048);
        a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);
        a64_ldr64(c, A64_X7, A64_X3, (int64_t)offsetof(JSObject, shape));
        a64_ldr32(c, A64_X13, A64_X7, (int64_t)offsetof(JSShape, prop_count));
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_lsr_ri(c, 1, A64_X13, A64_X7, 5);
        a64_mov_ri32(c, A64_X14, (int32_t)TJIT_NORM_SH_CACHE_MASK);
        a64_and_rr(c, 0, A64_X13, A64_X13, A64_X14);
        a64_add_ri(c, 1, A64_X14, A64_X5, (int64_t)offsetof(TJitRuntime, norm_sh_cache));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X13, 3);
        a64_ldr64(c, A64_X14, A64_X14, 0);
        a64_cmp_rr(c, 1, A64_X14, A64_X7);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_ldr32(c, A64_X13, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_ldr32(c, A64_X14, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
        a64_mov_ri32(c, A64_X10, 1);
        a64_tbz_lbl(c, A64_X14, 7, ae_min_lbl);
        a64_lsr_ri(c, 0, A64_X10, A64_X14, 8);
        a64_add_ri(c, 0, A64_X10, A64_X10, 1);
        tb_bind_label(c, ae_min_lbl);
        a64_cmp_rr(c, 0, A64_X13, A64_X10);
        a64_b_cond_lbl(c, A64_CC_LE, bail_lbl);
        a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(struct list_head, next));
        a64_ldr64(c, A64_X14, A64_X3, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X13, A64_X14, (int64_t)offsetof(struct list_head, next));
        a64_mov_ri32(c, A64_X13, gc_byte_val);
        a64_strb(c, A64_X13, A64_X3, gc_byte_off);
        a64_str32(c, A64_XZR, A64_X3, A64_QJS_REF_COUNT_OFF);
        a64_mov_ri32(c, A64_X13, JS_CLASS_OBJECT);
        a64_strh(c, A64_X13, A64_X3, (int64_t)offsetof(JSObject, class_id));
        a64_mov_ri32(c, A64_X13, bf->obj_ext_mask);
        a64_strb(c, A64_X13, A64_X3, (int64_t)bf->obj_ext_off);
        if (bf->obj_tflags32_off != bf->obj_ext_off)
            a64_strb(c, A64_XZR, A64_X3, (int64_t)bf->obj_tflags32_off);
        a64_str64(c, A64_XZR, A64_X3, (int64_t)offsetof(JSObject, u.opaque));
        a64_add_ri(c, 0, A64_X13, A64_X12, 1);
        a64_str32(c, A64_X13, A64_X11, 0);
        a64_lsl_ri(c, 1, A64_X13, A64_X6, 14);
        a64_add_ri(c, 1, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, obj_pool));
        a64_add_rr(c, 1, A64_X11, A64_X11, A64_X13);
        a64_add_ext64(c, A64_X11, A64_X11, A64_X12, 3);
        a64_str64(c, A64_X3, A64_X11, 0);
        a64_mov_ri32(c, A64_X3, 1);
        a64_ret(c);
    }

    tb_bind_label(c, norm_miss_arr_lbl);
    {
        int32_t nma_lp = tb_new_label(c);
        a64_ldr32(c, A64_X11, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X11, 2);
        a64_b_cond_lbl(c, A64_CC_LT, bail_lbl);
        a64_ldr32(c, A64_X11, A64_X7, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_add_ri(c, 0, A64_X11, A64_X11, 1);
        a64_add_ext64(c, A64_X11, A64_X7, A64_X11, 2);
        a64_ldr32(c, A64_X10, A64_X7, (int64_t)offsetof(JSShape, prop_count));
        a64_mov_ri32(c, A64_X14, (int32_t)prop_tmask_u32);
        tb_bind_label(c, nma_lp);
        a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(JSShape, hash_table));
        a64_tst_rr(c, 0, A64_X13, A64_X14);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_add_ri(c, 1, A64_X11, A64_X11, (int64_t)sizeof(JSShapeProperty));
        a64_subs_ri32(c, A64_X10, A64_X10, 1);
        a64_b_cond_lbl(c, A64_CC_NE, nma_lp);
        a64_str64(c, A64_X7, A64_X12, 0);
        a64_b_lbl(c, arr_norm_ok_lbl);
    }

    /* Bounded 2-level RC==1 JSObject/Array self-recursion */
    for (int which = 0; which < 2; which++) {
        int32_t entry_lbl = (which == 0) ? prop_rc1_lbl : arr_rc1_lbl;
        int32_t nx_lbl = (which == 0) ? prop_nx_lbl : arr_nx_lbl;
        tb_bind_label(c, entry_lbl);
        a64_cmn_ri(c, 0, A64_X12, -(int64_t)JS_TAG_OBJECT);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_ldr32(c, A64_IP0, A64_X5, (int64_t)offsetof(TJitRuntime, rec_obj_depth));
        a64_cmp_ri(c, 0, A64_IP0, 2);
        a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);
        a64_add_ri(c, 0, A64_IP0, A64_IP0, 1);
        a64_str32(c, A64_IP0, A64_X5, (int64_t)offsetof(TJitRuntime, rec_obj_depth));
        a64_sub_ri(c, 1, A64_SP, A64_SP, 80);
        a64_stp64(c, A64_X3, A64_X4, A64_SP, 0);
        a64_stp64(c, A64_X5, A64_X6, A64_SP, 16);
        a64_stp64(c, A64_X7, A64_X8, A64_SP, 32);
        a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_stp64(c, A64_X14, A64_LR, A64_SP, 64);
        a64_mov_rr(c, 1, A64_X3, A64_X11);
        a64_bl_lbl(c, self_entry_lbl);
        a64_mov_rr(c, 0, A64_X11, A64_X3);
        a64_ldp64(c, A64_X3, A64_X4, A64_SP, 0);
        a64_ldp64(c, A64_X5, A64_X6, A64_SP, 16);
        a64_ldp64(c, A64_X7, A64_X8, A64_SP, 32);
        a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_ldp64(c, A64_X14, A64_LR, A64_SP, 64);
        a64_add_ri(c, 1, A64_SP, A64_SP, 80);
        a64_ldr32(c, A64_IP0, A64_X5, (int64_t)offsetof(TJitRuntime, rec_obj_depth));
        a64_sub_ri(c, 0, A64_IP0, A64_IP0, 1);
        a64_str32(c, A64_IP0, A64_X5, (int64_t)offsetof(TJitRuntime, rec_obj_depth));
        a64_mov_ri32(c, A64_IP0, 1024);
        a64_orr_rr(c, 0, A64_X6, A64_X6, A64_IP0);
        a64_cbz_lbl(c, 0, A64_X11, bail_lbl);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_X8, 0);
        a64_b_lbl(c, nx_lbl);
    }

    int32_t try_done_iter_lbl = tb_new_label(c);
    tb_bind_label(c, non_plain_lbl);
    a64_ldrb(c, A64_X12, A64_X3, (int64_t)bf->obj_tflags_other_off);
    a64_mov_ri32(c, A64_X13, (int32_t)bf->obj_tflags_other_mask);
    a64_tst_rr(c, 0, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_EQ, try_arr_lbl);
    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY_ITERATOR);
    a64_b_cond_lbl(c, A64_CC_EQ, try_done_iter_lbl);
    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_MAP_ITERATOR);
    a64_b_cond_lbl(c, A64_CC_EQ, try_done_iter_lbl);
    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_SET_ITERATOR);
    a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
    tb_bind_label(c, try_done_iter_lbl);
    a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_exotic_off);
    a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_exotic_mask);
    a64_tst_rr(c, 0, A64_X11, A64_X12);
    a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
    a64_ldr64(c, A64_X11, A64_X3, (int64_t)offsetof(JSObject, prop));
    a64_cbnz_lbl(c, 1, A64_X11, bail_lbl);
    a64_b_lbl(c, try_zero_obj_lbl);

    /* 0-prop JS_CLASS_OBJECT (RC==1, prop==NULL, prop_count==0) -> prom_obj_pool */
    {
        int32_t dt_min_lbl = tb_new_label(c);
        tb_bind_label(c, try_zero_obj_lbl);
        a64_ldrb(c, A64_X11, A64_X3, (int64_t)bf->obj_tflags32_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->obj_tflags32_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, bail_lbl);
        a64_ldr64(c, A64_X11, A64_X3, (int64_t)offsetof(JSObject, u.opaque));
        a64_cbnz_lbl(c, 1, A64_X11, bail_lbl);
        a64_ldr32(c, A64_X11, A64_X5, (int64_t)offsetof(TJitRuntime, prom_obj_pool_n));
        a64_cmp_ri(c, 0, A64_X11, 1024);
        a64_b_cond_lbl(c, A64_CC_HS, bail_lbl);
        a64_ldr64(c, A64_X7, A64_X3, (int64_t)offsetof(JSObject, shape));
        a64_ldr32(c, A64_X12, A64_X7, (int64_t)offsetof(JSShape, prop_count));
        a64_cbnz_lbl(c, 0, A64_X12, bail_lbl);
        a64_ldr32(c, A64_X12, A64_X7, (int64_t)offsetof(JSShape, prop_size));
        a64_cbnz_lbl(c, 0, A64_X12, bail_lbl);
        a64_ldr32(c, A64_X9, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_ldr32(c, A64_X10, A64_X7, (int64_t)offsetof(JSShape, is_hashed));
        a64_mov_ri32(c, A64_X8, 1);
        a64_mov_ri32(c, A64_X12, JS_IC_SHAPE_REFS_VALID);
        a64_tst_rr(c, 0, A64_X10, A64_X12);
        a64_b_cond_lbl(c, A64_CC_EQ, dt_min_lbl);
        a64_lsr_ri(c, 0, A64_X8, A64_X10, 8);
        a64_add_ri(c, 0, A64_X8, A64_X8, 1);
        tb_bind_label(c, dt_min_lbl);
        a64_cmp_rr(c, 0, A64_X9, A64_X8);
        a64_b_cond_lbl(c, A64_CC_LE, bail_lbl);
        a64_ldr64(c, A64_X12, A64_X3, (int64_t)offsetof(struct list_head, next));
        a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X12, A64_X13, (int64_t)offsetof(struct list_head, next));
        a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
        a64_str32(c, A64_X9, A64_X7, A64_QJS_REF_COUNT_OFF);
        a64_str64(c, A64_XZR, A64_X3, (int64_t)offsetof(JSObject, shape));
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_X3, (int32_t)offsetof(JSObject, u.object_data));
        a64_mov_ri32(c, A64_X12, gc_byte_val);
        a64_strb(c, A64_X12, A64_X3, gc_byte_off);
        a64_str32(c, A64_XZR, A64_X3, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X12, A64_X11, 1);
        a64_str32(c, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, prom_obj_pool_n));
        a64_add_ri(c, 1, A64_X12, A64_X5, (int64_t)offsetof(TJitRuntime, prom_obj_pool));
        a64_add_ext64(c, A64_X12, A64_X12, A64_X11, 3);
        a64_str64(c, A64_X3, A64_X12, 0);
        a64_mov_ri32(c, A64_X3, 1);
        a64_ret(c);
    }

    tb_bind_label(c, bail_lbl);
    a64_movz(c, 0, A64_X3, 0, 0);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_recycle_rc1_obj_stub");
    tb_free(&buf);
    if (rx)
        jrt->recycle_rc1_obj_stub = rx;
    return rx;
#else
    return NULL;
#endif
}

/* N3: Shared Zero-Frame AAPCS64 Batch Slot Free Stub `a64_free_vals_stub(JSContext *ctx, JSValue *vals, uint32_t n)`. */
static uint8_t *tjit_a64_ensure_free_vals_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->free_vals_stub)
        return jrt->free_vals_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    uint8_t *rec_st = tjit_a64_ensure_recycle_rc1_obj_stub(jrt);
    if (!rec_st)
        return NULL;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t lp_lbl = tb_new_label(c), nx_lbl = tb_new_label(c), rc1_lbl = tb_new_label(c);
    int32_t empty_ret_lbl = tb_new_label(c), tail_c_lbl = tb_new_label(c);

    a64_bti_c(c);
    a64_cbz_lbl(c, 0, A64_X2, empty_ret_lbl);
    a64_mov_rr(c, 1, A64_X15, A64_LR);

    tb_bind_label(c, lp_lbl);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
    a64_tbz_lbl(c, A64_X4, 31, nx_lbl);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X5, 2);
        a64_b_cond_lbl(c, A64_CC_LT, rc1_lbl);
        a64_b_cond_lbl(c, A64_CC_GT, do_sub);
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, do_sub);
        a64_ldrb(c, A64_IP0, A64_X3, (int64_t)bf_d->obj_tflags1_off);
        a64_tbnz_lbl(c, A64_IP0, bf_d->obj_tflags1_bit, tail_c_lbl);
        tb_bind_label(c, do_sub);
    }
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);

    tb_bind_label(c, nx_lbl);
    a64_add_ri(c, 1, A64_X1, A64_X1, 16);
    a64_subs_ri32(c, A64_X2, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_NE, lp_lbl);
    a64_mov_rr(c, 1, A64_LR, A64_X15);
    tb_bind_label(c, empty_ret_lbl);
    a64_ret(c);

    tb_bind_label(c, rc1_lbl);
    a64_cmn_ri(c, 0, A64_X4, 1);
    a64_b_cond_lbl(c, A64_CC_NE, tail_c_lbl);
    a64_call_stub_ptr(c, jrt, rec_st);
    a64_cbnz_lbl(c, 0, A64_X3, nx_lbl);

    tb_bind_label(c, tail_c_lbl);
    a64_mov_rr(c, 1, A64_LR, A64_X15);
    a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_br(c, A64_IP0);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_free_vals_stub");
    tb_free(&buf);
    if (rx)
        jrt->free_vals_stub = rx;
    return rx;
#else
    return NULL;
#endif
}

static inline uint64_t a64_free_vals_fn_addr(TJitRuntime *jrt)
{
    uint8_t *st = jrt ? tjit_a64_ensure_free_vals_stub(jrt) : NULL;
    return st ? (uint64_t)(uintptr_t)st : (uint64_t)(uintptr_t)tjit_asm_free_vals;
}

/* N2: Shared Single-Value Cold Free Stub for AArch64 (`X1 = ptr`, `W2 = tag`, `X19 = st`, `X20 = ctx`, `X21 = sp`). */
static uint8_t *tjit_a64_ensure_free_val_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->free_val_stub)
        return jrt->free_val_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t c_fb_lbl = tb_new_label(c);

    a64_bti_c(c);
    a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_GT, c_fb_lbl);
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    uint8_t *rec_st = tjit_a64_ensure_recycle_rc1_obj_stub(jrt);
    if (rec_st) {
        int32_t not_obj_lbl = tb_new_label(c);
        a64_cmn_ri(c, 0, A64_X2, 1); /* JS_TAG_OBJECT == -1 */
        a64_b_cond_lbl(c, A64_CC_NE, not_obj_lbl);
        a64_mov_rr(c, 1, A64_X15, A64_LR);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X3, A64_X1);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_mov_rr(c, 1, A64_LR, A64_X15);
        a64_cbz_lbl(c, 0, A64_X3, c_fb_lbl);
        a64_ret(c);
        tb_bind_label(c, not_obj_lbl);
    }
#endif
#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE)
    {
        int32_t bi_miss_lbl = tb_new_label(c);
        a64_cmn_ri(c, 0, A64_X2, -(int64_t)JS_TAG_BIG_INT);
        a64_b_cond_lbl(c, A64_CC_NE, bi_miss_lbl);
        a64_ldr32(c, A64_X4, A64_X1, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, bi_miss_lbl);
        a64_ldr32(c, A64_X5, A64_X1, (int64_t)offsetof(JSBigInt, len));
        a64_sub_ri(c, 0, A64_X6, A64_X5, 1);
        a64_cmp_ri(c, 0, A64_X6, 18);
        a64_b_cond_lbl(c, A64_CC_HS, bi_miss_lbl);
        a64_ldr64(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X8, A64_X7, (int64_t)offsetof(JSRuntime, fast_pools));
        a64_cbz_lbl(c, 1, A64_X8, bi_miss_lbl);
        a64_ldrb(c, A64_X9, A64_X7, (int64_t)offsetof(JSRuntime, fast_pool_ok));
        a64_cbz_lbl(c, 0, A64_X9, bi_miss_lbl);
        a64_ldrb(c, A64_X9, A64_X7, (int64_t)offsetof(JSRuntime, in_free));
        a64_cbnz_lbl(c, 0, A64_X9, bi_miss_lbl);
        a64_ldr64(c, A64_X9, A64_X7, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
        a64_cbnz_lbl(c, 1, A64_X9, bi_miss_lbl);
        a64_add_ri(c, 1, A64_X10, A64_X8, (int64_t)offsetof(QJSFastValuePools, bigint_count));
        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X5);
        a64_ldrb(c, A64_X11, A64_X10, 0);
        a64_cmp_ri(c, 0, A64_X11, 8);
        a64_b_cond_lbl(c, A64_CC_HS, bi_miss_lbl);
        a64_str32(c, A64_XZR, A64_X1, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X12, A64_X11, 1);
        a64_strb(c, A64_X12, A64_X10, 0);
        a64_lsl_ri(c, 1, A64_X12, A64_X5, 6);
        a64_add_ri(c, 1, A64_X13, A64_X8, (int64_t)offsetof(QJSFastValuePools, bigint_pool));
        a64_add_rr(c, 1, A64_X13, A64_X13, A64_X12);
        a64_add_ext64(c, A64_X13, A64_X13, A64_X11, 3);
        a64_str64(c, A64_X1, A64_X13, 0);
        a64_ret(c);
        tb_bind_label(c, bi_miss_lbl);
    }
#endif
    tb_bind_label(c, c_fb_lbl);
    /* Pass pinned A64_TJIT_CTX (X20) directly so THIN_SELF frames (st->ctx == NULL)
     * can free rc == 1 values without materializing the thin chain! */
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)tjit_asm_free_val_ctx);
    a64_br(c, A64_IP0);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_free_val_stub");
    tb_free(&buf);
    if (rx)
        jrt->free_val_stub = rx;
    return rx;
}

#ifdef QJS_PROPERTY_IC
/* ============================================================================
 * 1. Shared Polymorphic + Megamorphic Property Get RX Stub
 *    Inputs:
 *      X8  = JSObject *receiver (tag == JS_TAG_OBJECT; if !is_f2, ref_count > 1 verified)
 *      X10 = JSShape *sh (receiver->shape)
 *      X11 = JSPropertyICSite *site (or 0 when b->property_ic == JS_IC_DISABLED)
 *      W3  = uint32_t atom
 *      W4  = int is_f2 (0 = OP_get_field, 1 = OP_get_field2)
 *    Outputs:
 *      W0 = 0 : Hit (stack & refcounts updated, X21 adjusted if is_f2)
 *      W0 = 1 : Miss (zero side effects; caller invokes tjit_slow_get_field)
 * ============================================================================ */
static uint8_t *tjit_a64_ensure_poly_get_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->ic_poly_mega_get_stub)
        return jrt->ic_poly_mega_get_stub;

    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);
    if (!mcache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    const size_t exo_off = bf->obj_exotic_off;
    const uint8_t exo_mask = bf->obj_exotic_mask;
    const int allow_inline_getter = js_ic_inline_getter_enabled() ? 1 : 0;
    const int32_t ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    int32_t try_sec_lbl = tb_new_label(c);
    int32_t sec_loop_lbl = tb_new_label(c);
    int32_t sec_hit_lbl = tb_new_label(c);
    int32_t sec_after_mru = tb_new_label(c);
    int32_t way_ext_lbl = tb_new_label(c);
    int32_t chk_unset_lbl = tb_new_label(c);
    int32_t chk_gfield_lbl = tb_new_label(c);
    int32_t chk_gbool_lbl = tb_new_label(c);
    int32_t chk_getter_lbl = tb_new_label(c);
    int32_t try_mega_lbl = tb_new_label(c);
    int32_t mega_chk_pu_lbl = tb_new_label(c);
    int32_t commit_lbl = tb_new_label(c);
    int32_t commit_f2_lbl = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    a64_bti_c(c);
    /* If site == NULL or bit0-tagged TJitBracketICSite*, jump directly to megamorphic cache */
    a64_cbz_lbl(c, 1, A64_X11, try_mega_lbl);
    a64_tbnz_lbl(c, A64_X11, 0, try_mega_lbl);

    /* Check primary.shape == X10 (handles non-OWN primary kinds: PROTO / UNSET / GETTER_*) */
    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
    a64_cmp_rr(c, 1, A64_X10, A64_X12);
    a64_b_cond_lbl(c, A64_CC_NE, try_sec_lbl);
    a64_mov_rr(c, 1, A64_X12, A64_X11); /* X12 = &site->primary */
    a64_ldr32(c, A64_X13, A64_X12, (int64_t)offsetof(JSPropertyICWay, kind));
    a64_cmp_ri(c, 0, A64_X13, JS_IC_OWN);
    a64_b_cond_lbl(c, A64_CC_NE, way_ext_lbl);
    a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
    a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
    a64_b_lbl(c, commit_lbl);

    /* Probe secondary[0 .. site->count - 2] */
    tb_bind_label(c, try_sec_lbl);
    a64_ldrb(c, A64_X14, A64_X11, (int64_t)offsetof(JSPropertyICSite, count));
    a64_cmp_ri(c, 0, A64_X14, 2);
    a64_b_cond_lbl(c, A64_CC_LO, try_mega_lbl);
    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, secondary));
    a64_cbz_lbl(c, 1, A64_X12, try_mega_lbl);
    a64_sub_ri(c, 0, A64_X14, A64_X14, 1); /* rem = count - 1 */

    tb_bind_label(c, sec_loop_lbl);
    a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(JSPropertyICWay, shape));
    a64_cmp_rr(c, 1, A64_X10, A64_X15);
    a64_b_cond_lbl(c, A64_CC_EQ, sec_hit_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X12, (int64_t)sizeof(JSPropertyICWay));
    a64_subs_ri32(c, A64_X14, A64_X14, 1);
    a64_b_cond_lbl(c, A64_CC_NE, sec_loop_lbl);
    a64_b_lbl(c, try_mega_lbl);

    /* Secondary way hit: hysteresis-8 MRU swap with site->primary (stored in reserved2+5, preserving site->churn!) */
    tb_bind_label(c, sec_hit_lbl);
    a64_ldrb(c, A64_X14, A64_X11, (int64_t)TJIT_IC_MRU_STREAK_OFF);
    a64_add_ri(c, 0, A64_X14, A64_X14, 1);
    a64_strb(c, A64_X14, A64_X11, (int64_t)TJIT_IC_MRU_STREAK_OFF);
    a64_mov_ri32(c, A64_X15, 7);
    a64_tst_rr(c, 0, A64_X14, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, sec_after_mru);
    /* Swap 40B JSPropertyICWay between [X11] (primary) and [X12] (sec) */
    a64_ldp64(c, A64_X5, A64_X6, A64_X11, 0);
    a64_ldp64(c, A64_X7, A64_X9, A64_X12, 0);
    a64_stp64(c, A64_X7, A64_X9, A64_X11, 0);
    a64_stp64(c, A64_X5, A64_X6, A64_X12, 0);
    a64_ldp64(c, A64_X5, A64_X6, A64_X11, 16);
    a64_ldp64(c, A64_X7, A64_X9, A64_X12, 16);
    a64_stp64(c, A64_X7, A64_X9, A64_X11, 16);
    a64_stp64(c, A64_X5, A64_X6, A64_X12, 16);
    a64_ldr64(c, A64_X5, A64_X11, 32);
    a64_ldr64(c, A64_X7, A64_X12, 32);
    a64_str64(c, A64_X7, A64_X11, 32);
    a64_str64(c, A64_X5, A64_X12, 32);
    a64_mov_rr(c, 1, A64_X12, A64_X11);

    tb_bind_label(c, sec_after_mru);
    a64_ldr32(c, A64_X13, A64_X12, (int64_t)offsetof(JSPropertyICWay, kind));
    a64_cmp_ri(c, 0, A64_X13, JS_IC_OWN);
    a64_b_cond_lbl(c, A64_CC_NE, way_ext_lbl);
    a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
    a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
    a64_b_lbl(c, commit_lbl);

    /* Non-OWN way handler: X12 = JSPropertyICWay*, W13 = way->kind */
    tb_bind_label(c, way_ext_lbl);
    a64_ldrb(c, A64_X14, A64_X8, (int64_t)exo_off);
    a64_mov_ri32(c, A64_X15, exo_mask);
    a64_tst_rr(c, 0, A64_X14, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X9, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X14, A64_X9, (int64_t)offsetof(JSRuntime, property_ic_epoch));
    a64_cbz_lbl(c, 1, A64_X14, miss_lbl);
    a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(JSPropertyICWay, epoch));
    a64_cmp_rr(c, 1, A64_X14, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* 1) JS_IC_PROTO */
    a64_cmp_ri(c, 0, A64_X13, JS_IC_PROTO);
    a64_b_cond_lbl(c, A64_CC_NE, chk_unset_lbl);
    a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(JSPropertyICWay, holder));
    a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
    a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
    a64_b_lbl(c, commit_lbl);

    /* 2) JS_IC_UNSET */
    tb_bind_label(c, chk_unset_lbl);
    a64_cmp_ri(c, 0, A64_X13, JS_IC_UNSET);
    a64_b_cond_lbl(c, A64_CC_NE, allow_inline_getter ? chk_gfield_lbl : miss_lbl);
    a64_movz(c, 1, A64_X0, 0, 0);
    a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
    a64_b_lbl(c, commit_lbl);

    if (allow_inline_getter) {
        /* 3) JS_IC_GETTER_FIELD & JS_IC_GETTER_BOOL & 7B trivial JS getter */
        tb_bind_label(c, chk_gfield_lbl);
#ifdef ENABLE_DUMPS
        {
            JSRuntime drt;
            memset(&drt, 0, sizeof(drt));
            drt.dump_flags = 0xffffffu;
            size_t df_off = 0;
            uint32_t df_m = 0;
            for (size_t k = 0; k + 4 <= sizeof(drt); k += 4) {
                uint32_t w;
                memcpy(&w, (const uint8_t *)&drt + k, 4);
                if (w) {
                    df_off = k;
                    df_m = w;
                    break;
                }
            }
            if (df_m) {
                a64_ldr32(c, A64_X14, A64_X9, (int64_t)df_off);
                a64_mov_ri32(c, A64_X15, (int32_t)df_m);
                a64_tst_rr(c, 0, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            }
        }
#endif
        a64_ldr32(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_cmp_ri(c, 0, A64_X7, 2);
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);

        a64_cmp_ri(c, 0, A64_X13, JS_IC_GETTER_FIELD);
        a64_b_cond_lbl(c, A64_CC_NE, chk_gbool_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
        a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
        a64_str32(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_b_lbl(c, commit_lbl);

        tb_bind_label(c, chk_gbool_lbl);
        a64_cmp_ri(c, 0, A64_X13, JS_IC_GETTER_BOOL);
        a64_b_cond_lbl(c, A64_CC_NE, chk_getter_lbl);
        a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
        a64_str32(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
        a64_cmp_ri(c, 0, A64_X14, 0);
        a64_cset(c, 0, A64_X0, A64_CC_NE);
        a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
        a64_b_lbl(c, commit_lbl);

        /* 4) JS_IC_GETTER: undefined getter or 7-byte `return this.<field>` JS getter */
        tb_bind_label(c, chk_getter_lbl);
        a64_cmp_ri(c, 0, A64_X13, JS_IC_GETTER);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        {
            int32_t have_gh = tb_new_label(c);
            int32_t has_gfn = tb_new_label(c);
            a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(JSPropertyICWay, holder));
            a64_cbnz_lbl(c, 1, A64_X15, have_gh);
            a64_mov_rr(c, 1, A64_X15, A64_X8);
            tb_bind_label(c, have_gh);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
            a64_ldr64(c, A64_X5, A64_X15, (int64_t)offsetof(JSProperty, u.getset.getter));
            a64_cbnz_lbl(c, 1, A64_X5, has_gfn);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_b_lbl(c, commit_lbl);

            tb_bind_label(c, has_gfn);
            a64_ldrh(c, A64_X14, A64_X5, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X14, JS_CLASS_BYTECODE_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X6, A64_X5, (int64_t)offsetof(JSObject, u.func.function_bytecode));
            a64_ldr32(c, A64_X14, A64_X6, (int64_t)offsetof(JSFunctionBytecode, byte_code_len));
            a64_cmp_ri(c, 0, A64_X14, 7);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X14, A64_X6, (int64_t)offsetof(JSFunctionBytecode, realm));
            a64_cmp_rr(c, 1, A64_X14, A64_TJIT_CTX);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X15, A64_X6, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
            a64_ldrb(c, A64_X14, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X14, OP_push_this);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldrb(c, A64_X14, A64_X15, 1);
            a64_cmp_ri(c, 0, A64_X14, OP_get_field);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldrb(c, A64_X14, A64_X15, 6);
            a64_cmp_ri(c, 0, A64_X14, OP_return);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X15, A64_X6, (int64_t)offsetof(JSFunctionBytecode, property_ic));
            a64_cmp_ri(c, 1, A64_X15, JS_IC_TAG_MAX);
            a64_b_cond_lbl(c, A64_CC_LS, miss_lbl);
            a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSPropertyIC, map_count));
            a64_cbz_lbl(c, 0, A64_X14, miss_lbl);
            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSPropertyIC, map));
            a64_cmp_ri(c, 1, A64_X15, 8);
            a64_b_cond_lbl(c, A64_CC_LS, miss_lbl);
            a64_tbnz_lbl(c, A64_X15, 0, miss_lbl);
            a64_tbnz_lbl(c, A64_X15, 1, miss_lbl);
            a64_ldr64(c, A64_X14, A64_X15, (int64_t)offsetof(JSPropertyICSite, primary.shape));
            a64_cmp_rr(c, 1, A64_X10, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSPropertyICSite, primary.kind));
            a64_cmp_ri(c, 0, A64_X14, JS_IC_OWN);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSPropertyICSite, primary.slot));
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
            a64_str32(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_b_lbl(c, commit_lbl);
        }
    } else {
        (void)chk_gfield_lbl;
        (void)chk_gbool_lbl;
        (void)chk_getter_lbl;
    }

    /* 4-way Set-Associative Megamorphic + Unhashed Homomorphic + TypedArray + BracketIC Lookup */
    tb_bind_label(c, try_mega_lbl);
    {
        int32_t do_mega_lbl = tb_new_label(c);
        int32_t chk_unh_exo_lbl = tb_new_label(c);
        int32_t mg_w1_lbl = tb_new_label(c);
        int32_t mg_w2_lbl = tb_new_label(c);
        int32_t mg_w3_lbl = tb_new_label(c);
        int32_t mg_hit_lbl = tb_new_label(c);
        int32_t mg_cold_fill_lbl = tb_new_label(c);
        int32_t mg_cold_miss_lbl = tb_new_label(c);

        a64_cbz_lbl(c, 1, A64_X11, do_mega_lbl);
        a64_tbnz_lbl(c, A64_X11, 0, do_mega_lbl);
        /* U61-2: O(1) shape-independent homomorphic own-slot fast check (reserved2+6) before 4-way mcache! */
        {
            int32_t a64_homo_skip = tb_new_label(c);
            a64_ldrh(c, A64_X13, A64_X11, (int64_t)TJIT_IC_HOMO_HINT_OFF);
            a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
            a64_cmp_ri(c, 0, A64_X13, 254);
            a64_b_cond_lbl(c, A64_CC_HS, a64_homo_skip);
            a64_ldrb(c, A64_X5, A64_X8, (int64_t)exo_off);
            a64_mov_ri32(c, A64_X6, exo_mask);
            a64_tst_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, a64_homo_skip);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X13, A64_X15);
            a64_b_cond_lbl(c, A64_CC_HS, a64_homo_skip);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_add_ri(c, 1, A64_X15, A64_X15, (int64_t)offsetof(JSShape, hash_table) + 4);
            a64_add_ext64(c, A64_X15, A64_X15, A64_X13, 3);
            a64_ldr32(c, A64_X5, A64_X15, 4);
            a64_cmp_rr(c, 0, A64_X5, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, a64_homo_skip);
            a64_ldr32(c, A64_X5, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X5, A64_X5, 26);
            a64_mov_ri32(c, A64_X6, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X13, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
            a64_b_lbl(c, commit_lbl);
            tb_bind_label(c, a64_homo_skip);
        }
        a64_ldrb(c, A64_X14, A64_X11, (int64_t)offsetof(JSPropertyICSite, megamorphic));
        a64_cbnz_lbl(c, 0, A64_X14, do_mega_lbl);
        tb_bind_label(c, chk_unh_exo_lbl);
        a64_ldrb(c, A64_X14, A64_X10, (int64_t)offsetof(JSShape, is_hashed));
        a64_tbz_lbl(c, A64_X14, 0, do_mega_lbl);
        a64_ldrb(c, A64_X5, A64_X8, (int64_t)exo_off);
        a64_mov_ri32(c, A64_X6, exo_mask);
        a64_tst_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);

        tb_bind_label(c, do_mega_lbl);
        /* idx0 = ((sh >> 5) ^ (atom * 0x9e3779b1u)) & (TJIT_MEGA_CACHE_SIZE - 4u) */
        a64_lsr_ri(c, 1, A64_X12, A64_X10, 5);
        a64_mov_ri32(c, A64_X13, (int32_t)0x9e3779b1u);
        a64_mul_rr(c, 0, A64_X13, A64_X13, A64_X3);
        a64_eor_rr(c, 0, A64_X12, A64_X12, A64_X13);
        a64_mov_ri32(c, A64_X13, (int32_t)(TJIT_MEGA_CACHE_SIZE - 4u));
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)mcache);
        a64_addsub_sreg(c, 1, 0, 0, A64_X12, A64_X14, A64_X12, 0, 5); /* * 32B */

        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mg_w1_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
        a64_cmp_rr(c, 0, A64_X14, A64_X3);
        a64_b_cond_lbl(c, A64_CC_EQ, mg_hit_lbl);

        tb_bind_label(c, mg_w1_lbl);
        a64_add_ri(c, 1, A64_X12, A64_X12, 32);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mg_w2_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
        a64_cmp_rr(c, 0, A64_X14, A64_X3);
        a64_b_cond_lbl(c, A64_CC_EQ, mg_hit_lbl);

        tb_bind_label(c, mg_w2_lbl);
        a64_add_ri(c, 1, A64_X12, A64_X12, 32);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mg_w3_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
        a64_cmp_rr(c, 0, A64_X14, A64_X3);
        a64_b_cond_lbl(c, A64_CC_EQ, mg_hit_lbl);

        tb_bind_label(c, mg_w3_lbl);
        a64_add_ri(c, 1, A64_X12, A64_X12, 32);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mg_cold_fill_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
        a64_cmp_rr(c, 0, A64_X14, A64_X3);
        a64_b_cond_lbl(c, A64_CC_NE, mg_cold_fill_lbl);

        tb_bind_label(c, mg_hit_lbl);
        a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(TJitMegaEntry, slot));
        a64_ldrh(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, prs_off4));
        a64_cmp_ri(c, 0, A64_X14, (int64_t)TJIT_MEGA_KIND_PROTO);
        a64_b_cond_lbl(c, A64_CC_HS, mega_chk_pu_lbl);

        /* Cached OWN entry: zero-GC ABA verification against live X10 (receiver->shape) */
        a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_count));
        a64_cmp_rr(c, 0, A64_X13, A64_X15);
        a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
        a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X13);
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X13);
        a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_plus1);
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

        a64_add_ext64(c, A64_X15, A64_X10, A64_X14, 2); /* X15 = &prs[slot] */
        a64_ldr32(c, A64_X5, A64_X15, 4);               /* prs[slot].atom */
        a64_cmp_rr(c, 0, A64_X5, A64_X3);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr32(c, A64_X5, A64_X15, 0); /* prs[slot] flags in bits [31:26] */
        a64_lsr_ri(c, 0, A64_X5, A64_X5, 26);
        a64_mov_ri32(c, A64_X6, JS_PROP_TMASK);
        a64_tst_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X13, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
        a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        a64_b_lbl(c, commit_lbl);

        /* Cached PROTO / UNSET entry */
        tb_bind_label(c, mega_chk_pu_lbl);
        {
            int32_t pu_exo_ok = tb_new_label(c);
            int32_t mg_unset = tb_new_label(c);
            a64_ldrb(c, A64_X5, A64_X8, (int64_t)exo_off);
            a64_mov_ri32(c, A64_X6, exo_mask);
            a64_tst_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_EQ, pu_exo_ok);
            a64_tbnz_lbl(c, A64_X3, 31,
                         miss_lbl); /* tagged-int atom rejected on exotic Array/TypedArray */
            a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_EQ, pu_exo_ok);
            a64_sub_ri(c, 0, A64_X5, A64_X5, JS_CLASS_UINT8C_ARRAY);
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
            a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
            a64_ldr64(c, A64_X5, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr32(c, A64_X6, A64_X5, (int64_t)offsetof(JSRuntime, atom_size));
            a64_cmp_rr(c, 0, A64_X3, A64_X6);
            a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
            a64_ldr64(c, A64_X5, A64_X5, (int64_t)offsetof(JSRuntime, atom_array));
            a64_add_ext64(c, A64_X5, A64_X5, A64_X3, 3);
            a64_ldr64(c, A64_X5, A64_X5, 0);
            a64_cbz_lbl(c, 1, A64_X5, miss_lbl);
            a64_tbnz_lbl(c, A64_X5, 0, miss_lbl);
            a64_ldr32(c, A64_X6, A64_X5, 0);
            a64_cmp_ri(c, 0, A64_X6, 0);
            a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
            a64_ldrb(c, A64_X6, A64_X5, (int64_t)sizeof(JSString));
            a64_cmp_ri(c, 0, A64_X6, '_');
            a64_b_cond_lbl(c, A64_CC_EQ, pu_exo_ok);
            a64_sub_ri(c, 0, A64_X6, A64_X6, 'a');
            a64_cmp_ri(c, 0, A64_X6, 25);
            a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
            tb_bind_label(c, pu_exo_ok);

            a64_ldr64(c, A64_X5, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X5, A64_X5, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X5, miss_lbl);
            a64_ldr64(c, A64_X6, A64_X12, (int64_t)offsetof(TJitMegaEntry, epoch));
            a64_cmp_rr(c, 1, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

            a64_cmp_ri(c, 0, A64_X14, (int64_t)TJIT_MEGA_KIND_UNSET);
            a64_b_cond_lbl(c, A64_CC_EQ, mg_unset);
            a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(TJitMegaEntry, holder));
            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X13, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_b_lbl(c, commit_lbl);

            tb_bind_label(c, mg_unset);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_b_lbl(c, commit_lbl);
        }

        /* Cold 4-way mcache miss / TypedArray getter / unhashed / BracketIC: populate via C leaf helper! */
        tb_bind_label(c, mg_cold_fill_lbl);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 48);
        a64_stp64(c, A64_X30, A64_X8, A64_SP, 0);
        a64_str64(c, A64_X4, A64_SP, 16);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X8);
        a64_mov_rr(c, 0, A64_X2, A64_X3);
        a64_mov_ri32(c, A64_X4, 1);
        a64_and_rr(c, 0, A64_X4, A64_X11, A64_X4);
        a64_sub_rr(c, 1, A64_X3, A64_X11, A64_X4);
        a64_add_ri(c, 1, A64_X5, A64_SP, 32);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_portable_mega_bric_get);
        a64_ldp64(c, A64_X30, A64_X8, A64_SP, 0);
        a64_ldr64(c, A64_X4, A64_SP, 16);
        a64_cbnz_lbl(c, 0, A64_X0, mg_cold_miss_lbl);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, 32);
        a64_add_ri(c, 1, A64_SP, A64_SP, 48);
        /* Value at [SP+32] is already JS_DupValue'd! Commit without double-dup: */
        a64_cbnz_lbl(c, 0, A64_X4, commit_f2_lbl);
        a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);

        tb_bind_label(c, mg_cold_miss_lbl);
        a64_add_ri(c, 1, A64_SP, A64_SP, 48);
        a64_b_lbl(c, miss_lbl);
    }

    /* Commit hit: dup(val) BEFORE decrementing receiver->ref_count (self-aliasing safe!) */
    tb_bind_label(c, commit_lbl);
    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X12);
    a64_cbnz_lbl(c, 0, A64_X4, commit_f2_lbl);
    a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, commit_f2_lbl);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_ic_poly_get_stub");
    tb_free(&buf);
    if (rx)
        jrt->ic_poly_mega_get_stub = rx;
    return rx;
}

/* U61-3: Shared AArch64 Zero-DCS Array.prototype.pop() / push(x) Fast Stub
 * Inputs:  X8 = JSObject *arr (JS_TAG_OBJECT verified); if is_push: X0:X1 = item JSValue
 * Outputs: W2 = 0 on hit (X0:X1 = popped value or new int32 length), W2 = 1 on miss (zero side effects) */
static __maybe_unused uint8_t *tjit_a64_ensure_arr_pop_push_fast_stub(TJitRuntime *jrt, int is_push)
{
    if (!jrt)
        return NULL;
    uint8_t *cached = is_push ? jrt->arr_push1_fast_stub : jrt->arr_pop_fast_stub;
    if (cached)
        return cached;

    TJitBuf sb;
    tb_init(&sb);
    TJitBuf *c = &sb;
    int32_t miss_lbl = tb_new_label(c);

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    JSShapeProperty dp;
    memset(&dp, 0, sizeof(dp));
    dp.flags = JS_PROP_WRITABLE;
    uint32_t wr_mask = 0;
    memcpy(&wr_mask, &dp, 4);

    a64_bti_c(c);
    if (is_push) {
        a64_mov_rr(c, 1, A64_X6, A64_X0);
        a64_sxtw(c, A64_X7, A64_X1);
    }
    a64_ldrb(c, A64_X9, A64_TJIT_CTX, (int64_t)bf->ctx_sap_off);
    a64_mov_ri32(c, A64_X10, bf->ctx_sap_mask);
    a64_tst_rr(c, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);

    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X11, A64_TJIT_CTX, (int64_t)offsetof(JSContext, array_shape));
    a64_cmp_rr(c, 1, A64_X10, A64_X11);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldrh(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X9, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrb(c, A64_X9, A64_X8, (int64_t)bf->obj_fast_arr_off);
    a64_mov_ri32(c, A64_X11, bf->obj_fast_arr_mask);
    a64_tst_rr(c, 0, A64_X9, A64_X11);
    a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
    a64_ldrb(c, A64_X9, A64_X8, (int64_t)bf->obj_ext_off);
    a64_mov_ri32(c, A64_X11, bf->obj_ext_mask);
    a64_tst_rr(c, 0, A64_X9, A64_X11);
    a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);

    /* Verify prs[0] ("length") is writable on hashed array_shape */
    a64_ldr32(c, A64_X9, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
    a64_add_ri(c, 0, A64_X9, A64_X9, 1);
    a64_add_ext64(c, A64_X9, A64_X10, A64_X9, 2);
    a64_ldr32(c, A64_X9, A64_X9, (int64_t)offsetof(JSShape, hash_table));
    a64_mov_ri32(c, A64_X11, (int32_t)wr_mask);
    a64_tst_rr(c, 0, A64_X9, A64_X11);
    a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);

    /* Verify Array.prototype shape & live push/pop CFunc slot */
    a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)jrt);
    a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, proto));
    a64_cbz_lbl(c, 1, A64_X12, miss_lbl);
    a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitRuntime, ap_fast_sh));
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr32(c, A64_X14, A64_X11,
              is_push ? (int64_t)offsetof(TJitRuntime, ap_push_prs_off)
                      : (int64_t)offsetof(TJitRuntime, ap_pop_prs_off));
    a64_add_rr(c, 1, A64_X13, A64_X13, A64_X14);
    a64_ldr32(c, A64_X14, A64_X11,
              is_push ? (int64_t)offsetof(TJitRuntime, ap_push_atom)
                      : (int64_t)offsetof(TJitRuntime, ap_pop_atom));
    a64_ldr32(c, A64_X15, A64_X13, 4);
    a64_cmp_rr(c, 0, A64_X14, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr32(c, A64_X15, A64_X13, 0);
    a64_lsr_ri(c, 0, A64_X15, A64_X15, 26);
    a64_mov_ri32(c, A64_X14, JS_PROP_TMASK);
    a64_tst_rr(c, 0, A64_X15, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr32(c, A64_X14, A64_X11,
              is_push ? (int64_t)offsetof(TJitRuntime, ap_push_slot)
                      : (int64_t)offsetof(TJitRuntime, ap_pop_slot));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSObject, prop));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X14, 4);
    a64_ldp_jsval(c, A64_X13, A64_X14, A64_X12, 0);
    a64_cmn_ri(c, 0, A64_X14, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X15, A64_X11,
              is_push ? (int64_t)offsetof(TJitRuntime, ap_push_fn)
                      : (int64_t)offsetof(TJitRuntime, ap_pop_fn));
    a64_cmp_rr(c, 1, A64_X13, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* Verify prop[0] int32 length == u.array.count */
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSProperty, u.value) + 8);
    a64_cbnz_lbl(c, 0, A64_X14, miss_lbl);
    a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSProperty, u.value));
    a64_cmp_rr(c, 0, A64_X12, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    if (!is_push) {
        a64_cbz_lbl(c, 0, A64_X12, miss_lbl);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
        a64_str32(c, A64_X12, A64_X15, (int64_t)offsetof(JSProperty, u.value));
        a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
        a64_movz(c, 0, A64_X2, 0, 0);
        a64_ret(c);
    } else {
        int32_t p1_grow = tb_new_label(c), p1_store = tb_new_label(c);
        a64_mov_ri32(c, A64_X14, 0x7FFFFFF0);
        a64_cmp_rr(c, 0, A64_X12, A64_X14);
        a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
        a64_ldr32(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u1.size));
        a64_cmp_rr(c, 0, A64_X12, A64_X14);
        a64_b_cond_lbl(c, A64_CC_HS, p1_grow);

        tb_bind_label(c, p1_store);
        a64_emit_jsval_dup_inline(c, A64_X6, A64_X7, A64_X14);
        a64_add_ri(c, 0, A64_X0, A64_X12, 1);
        a64_str32(c, A64_X0, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
        a64_str32(c, A64_X0, A64_X15, (int64_t)offsetof(JSProperty, u.value));
        a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
        a64_stp_jsval(c, A64_X6, A64_X7, A64_X14, 0);
        a64_movz(c, 0, A64_X1, 0, 0);
        a64_movz(c, 0, A64_X2, 0, 0);
        a64_ret(c);

        tb_bind_label(c, p1_grow);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 48);
        a64_stp64(c, A64_X30, A64_X8, A64_SP, 0);
        a64_stp64(c, A64_X6, A64_X7, A64_SP, 16);
        a64_str64(c, A64_X12, A64_SP, 32);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X8);
        a64_add_ri(c, 0, A64_X2, A64_X12, 1);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_fast_grow_array_no_gc);
        a64_mov_rr(c, 0, A64_X14, A64_X0);
        a64_ldp64(c, A64_X30, A64_X8, A64_SP, 0);
        a64_ldp64(c, A64_X6, A64_X7, A64_SP, 16);
        a64_ldr64(c, A64_X12, A64_SP, 32);
        a64_add_ri(c, 1, A64_SP, A64_SP, 48);
        a64_cbnz_lbl(c, 0, A64_X14, miss_lbl);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_b_lbl(c, p1_store);
    }

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X2, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&sb);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(
        jrt, &sb, is_push ? "a64_arr_push1_fast_stub" : "a64_arr_pop_fast_stub");
    tb_free(&sb);
    if (rx) {
        if (is_push)
            jrt->arr_push1_fast_stub = rx;
        else
            jrt->arr_pop_fast_stub = rx;
    }
    return rx;
}

/* ============================================================================
 * 2. Shared Polymorphic + Transition + Megamorphic Property Put RX Stub
 *    Inputs:
 *      X8  = JSObject *receiver (tag == JS_TAG_OBJECT, ref_count > 1 verified)
 *      X10 = JSShape *sh (receiver->shape)
 *      X11 = JSPropertyICSite *site (or 0 when b->property_ic == JS_IC_DISABLED)
 *      W3  = uint32_t atom
 *      sp[-2] = receiver, sp[-1] = value to store
 *    Outputs:
 *      W0 = 0 : Hit (value stored, old_val & receiver decref'd, X21 -= 32)
 *      W0 = 1 : Miss (zero side effects; caller invokes tjit_slow_put_field)
 * ============================================================================ */
static uint8_t *tjit_a64_ensure_poly_put_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->ic_poly_mega_put_stub)
        return jrt->ic_poly_mega_put_stub;

    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);
    TJitMegaTransEntry *tcache = tjit_ensure_mega_trans_cache(jrt);
    if (!mcache || !tcache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    const size_t ext_off = bf->obj_ext_off, exo_off = bf->obj_exotic_off,
                 pr_off = bf->obj_proto_off;
    const uint8_t ext_m = bf->obj_ext_mask, exo_m = bf->obj_exotic_mask, pr_m = bf->obj_proto_mask;
    const int32_t ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    int32_t try_sec_lbl = tb_new_label(c);
    int32_t sec_loop_lbl = tb_new_label(c);
    int32_t sec_hit_lbl = tb_new_label(c);
    int32_t sec_after_mru = tb_new_label(c);
    int32_t do_replace_lbl = tb_new_label(c);
    int32_t try_trans_lbl = tb_new_label(c);
    int32_t apply_trans = tb_new_label(c);
    int32_t try_mega_lbl = tb_new_label(c);
    int32_t mega_trans_lbl = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    a64_bti_c(c);
    a64_cbz_lbl(c, 1, A64_X11, try_mega_lbl);

    /* Check primary.shape == X10 (inline path already handled primary JS_IC_REPLACE; check JS_IC_TRANSITION!) */
    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
    a64_cmp_rr(c, 1, A64_X10, A64_X12);
    a64_b_cond_lbl(c, A64_CC_NE, try_sec_lbl);
    a64_mov_rr(c, 1, A64_X12, A64_X11);
    a64_ldr32(c, A64_X13, A64_X12, (int64_t)offsetof(JSPropertyICWay, kind));
    a64_cmp_ri(c, 0, A64_X13, JS_IC_REPLACE);
    a64_b_cond_lbl(c, A64_CC_NE, try_trans_lbl);
    a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
    a64_b_lbl(c, do_replace_lbl);

    /* Probe secondary[0 .. site->count - 2] */
    tb_bind_label(c, try_sec_lbl);
    a64_ldrb(c, A64_X14, A64_X11, (int64_t)offsetof(JSPropertyICSite, count));
    a64_cmp_ri(c, 0, A64_X14, 2);
    a64_b_cond_lbl(c, A64_CC_LO, try_mega_lbl);
    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, secondary));
    a64_cbz_lbl(c, 1, A64_X12, try_mega_lbl);
    a64_sub_ri(c, 0, A64_X14, A64_X14, 1);

    tb_bind_label(c, sec_loop_lbl);
    a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(JSPropertyICWay, shape));
    a64_cmp_rr(c, 1, A64_X10, A64_X15);
    a64_b_cond_lbl(c, A64_CC_EQ, sec_hit_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X12, (int64_t)sizeof(JSPropertyICWay));
    a64_subs_ri32(c, A64_X14, A64_X14, 1);
    a64_b_cond_lbl(c, A64_CC_NE, sec_loop_lbl);
    a64_b_lbl(c, try_mega_lbl);

    /* Secondary hit: hysteresis-8 MRU swap with site->primary (stored in reserved2+5, preserving site->churn!) */
    tb_bind_label(c, sec_hit_lbl);
    a64_ldrb(c, A64_X14, A64_X11, (int64_t)TJIT_IC_MRU_STREAK_OFF);
    a64_add_ri(c, 0, A64_X14, A64_X14, 1);
    a64_strb(c, A64_X14, A64_X11, (int64_t)TJIT_IC_MRU_STREAK_OFF);
    a64_mov_ri32(c, A64_X15, 7);
    a64_tst_rr(c, 0, A64_X14, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, sec_after_mru);
    a64_ldp64(c, A64_X5, A64_X6, A64_X11, 0);
    a64_ldp64(c, A64_X7, A64_X9, A64_X12, 0);
    a64_stp64(c, A64_X7, A64_X9, A64_X11, 0);
    a64_stp64(c, A64_X5, A64_X6, A64_X12, 0);
    a64_ldp64(c, A64_X5, A64_X6, A64_X11, 16);
    a64_ldp64(c, A64_X7, A64_X9, A64_X12, 16);
    a64_stp64(c, A64_X7, A64_X9, A64_X11, 16);
    a64_stp64(c, A64_X5, A64_X6, A64_X12, 16);
    a64_ldr64(c, A64_X5, A64_X11, 32);
    a64_ldr64(c, A64_X7, A64_X12, 32);
    a64_str64(c, A64_X7, A64_X11, 32);
    a64_str64(c, A64_X5, A64_X12, 32);
    a64_mov_rr(c, 1, A64_X12, A64_X11);

    tb_bind_label(c, sec_after_mru);
    a64_ldr32(c, A64_X13, A64_X12, (int64_t)offsetof(JSPropertyICWay, kind));
    a64_cmp_ri(c, 0, A64_X13, JS_IC_REPLACE);
    a64_b_cond_lbl(c, A64_CC_NE, try_trans_lbl);
    a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));

    /* Shared in-place replace commit: X14 = slot (zero-extended) */
    tb_bind_label(c, do_replace_lbl);
    {
        int32_t old_ok_lbl = tb_new_label(c);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
        a64_ldp_jsval(c, A64_X5, A64_X6, A64_X15, 0);
        a64_cmn_ri(c, 0, A64_X6, 9);
        a64_b_cond_lbl(c, A64_CC_LO, old_ok_lbl);
        a64_cmp_rr(c, 1, A64_X5, A64_X8);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl); /* self-aliasing bailout before any mutation */
        a64_ldr32(c, A64_X7, A64_X5, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X7, 1);
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
        a64_str32(c, A64_X7, A64_X5, A64_QJS_REF_COUNT_OFF);

        tb_bind_label(c, old_ok_lbl);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
        a64_ldr32(c, A64_X7, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
        a64_str32(c, A64_X7, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
    }

    /* Same-capacity JS_IC_TRANSITION + pre-sized JS_IC_TRANSITION_RESIZE way handler */
    tb_bind_label(c, try_trans_lbl);
    {
        int32_t tr_kind_ok = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X13, JS_IC_TRANSITION);
        a64_b_cond_lbl(c, A64_CC_EQ, tr_kind_ok);
        a64_cmp_ri(c, 0, A64_X13, JS_IC_TRANSITION_RESIZE);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        tb_bind_label(c, tr_kind_ok);
    }

    a64_ldr64(c, A64_X5, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X5, A64_X5, (int64_t)offsetof(JSRuntime, property_ic_epoch));
    a64_cbz_lbl(c, 1, A64_X5, miss_lbl);
    a64_ldr64(c, A64_X6, A64_X12, (int64_t)offsetof(JSPropertyICWay, epoch));
    a64_cmp_rr(c, 1, A64_X5, A64_X6);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldrb(c, A64_X5, A64_X8, (int64_t)ext_off);
    a64_mov_ri32(c, A64_X6, ext_m);
    a64_tst_rr(c, 0, A64_X5, A64_X6);
    a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
    a64_ldrb(c, A64_X5, A64_X8, (int64_t)exo_off);
    a64_mov_ri32(c, A64_X6, exo_m);
    a64_tst_rr(c, 0, A64_X5, A64_X6);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrb(c, A64_X5, A64_X8, (int64_t)pr_off);
    a64_mov_ri32(c, A64_X6, pr_m);
    a64_tst_rr(c, 0, A64_X5, A64_X6);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X9, A64_X12, (int64_t)offsetof(JSPropertyICWay, transition));
    a64_cbz_lbl(c, 1, A64_X9, miss_lbl);
    a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));

    /* Shared shape transition commit: X9 = new_shape, X10 = old_shape, X14 = slot */
    tb_bind_label(c, apply_trans);
    {
        int32_t not_weak_lbl = tb_new_label(c);
        int32_t cap_ok_lbl = tb_new_label(c);
        /* Verify old_shape->rc > 1, receiver->prop != NULL, and capacity >= new_shape->prop_size */
        a64_ldr32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X5, 1);
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_cbz_lbl(c, 1, A64_X15, miss_lbl);
        a64_ldr32(c, A64_X6, A64_X9, (int64_t)offsetof(JSShape, prop_size));
        a64_ldr32(c, A64_X7, A64_X10, (int64_t)offsetof(JSShape, prop_size));
        a64_cmp_rr(c, 0, A64_X6, A64_X7);
        a64_b_cond_lbl(c, A64_CC_LE, cap_ok_lbl);
#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE)
        {
            /* Pre-sized JS_IC_TRANSITION_RESIZE: check inline prop capacity, arena block size, or cap64 */
            int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                              (int32_t)offsetof(JSMallocBlockHeader, user_data);
            int32_t inl_prop_off =
                (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
            int32_t chk_bsi = tb_new_label(c), chk_cap64 = tb_new_label(c);
            a64_ldrb(c, A64_X7, A64_X8, (int64_t)bf->obj_tflags32_off);
            a64_mov_ri32(c, A64_X0, bf->obj_tflags32_mask);
            a64_tst_rr(c, 0, A64_X7, A64_X0);
            a64_b_cond_lbl(c, A64_CC_EQ, chk_bsi);
            a64_ldrb(c, A64_X7, A64_X8, (int64_t)bf->obj_tflags64_off);
            a64_mov_ri32(c, A64_X0, bf->obj_tflags64_mask);
            a64_tst_rr(c, 0, A64_X7, A64_X0);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_add_ri(c, 1, A64_X7, A64_X8, inl_prop_off);
            a64_cmp_rr(c, 1, A64_X15, A64_X7);
            a64_b_cond_lbl(c, A64_CC_NE, chk_bsi);
            a64_ldr32(c, A64_X7, A64_X15, -4);
            a64_cmp_rr(c, 0, A64_X7, A64_X6);
            a64_b_cond_lbl(c, A64_CC_HS, cap_ok_lbl);
            a64_b_lbl(c, miss_lbl);

            tb_bind_label(c, chk_bsi);
            a64_ldrb(c, A64_X7, A64_X15, bsi_off);
            a64_cmp_ri(c, 0, A64_X7, JS_ARENA_BLOCK_SIZE_COUNT);
            a64_b_cond_lbl(c, A64_CC_HS, chk_cap64);
            a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)arena_block_sizes);
            a64_add_ext64(c, A64_X0, A64_X0, A64_X7, 1);
            a64_ldrh(c, A64_X7, A64_X0, 0);
            a64_sub_ri(c, 0, A64_X7, A64_X7, (int32_t)sizeof(JSMallocBlockHeader));
            a64_lsl_ri(c, 1, A64_X0, A64_X6, 4);
            a64_cmp_rr(c, 1, A64_X7, A64_X0);
            a64_b_cond_lbl(c, A64_CC_HS, cap_ok_lbl);
            a64_b_lbl(c, miss_lbl);

            tb_bind_label(c, chk_cap64);
            a64_ldrb(c, A64_X7, A64_X8, (int64_t)bf->obj_tcap64_off);
            a64_mov_ri32(c, A64_X0, bf->obj_tcap64_mask);
            a64_tst_rr(c, 0, A64_X7, A64_X0);
            a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
            a64_cmp_ri(c, 0, A64_X6, 32);
            a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
        }
#else
        a64_b_lbl(c, miss_lbl);
#endif
        tb_bind_label(c, cap_ok_lbl);

        /* Restore prototype strong ref if JS_IC_PROTO_WEAK (bit 6 = 0x40) is set on new_shape->is_hashed */
        a64_ldrb(c, A64_X6, A64_X9, (int64_t)offsetof(JSShape, is_hashed));
        a64_tbz_lbl(c, A64_X6, 6, not_weak_lbl);
        a64_mov_ri32(c, A64_X7, (int32_t)(uint8_t)~JS_IC_PROTO_WEAK);
        a64_and_rr(c, 0, A64_X6, A64_X6, A64_X7);
        a64_strb(c, A64_X6, A64_X9, (int64_t)offsetof(JSShape, is_hashed));
        a64_ldr64(c, A64_X6, A64_X9, (int64_t)offsetof(JSShape, proto));
        a64_ldr32(c, A64_X7, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X7, A64_X7, 1);
        a64_str32(c, A64_X7, A64_X6, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, not_weak_lbl);

        /* new_shape->rc++, old_shape->rc--, receiver->shape = new_shape */
        a64_ldr32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X6, A64_X6, 1);
        a64_str32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
        a64_str32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_str64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, shape));

        a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
        a64_ldr32(c, A64_X7, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
        a64_str32(c, A64_X7, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
    }

    /* Megamorphic Put (In-Place Replace via TJitMegaEntry + Same-Capacity Transition via TJitMegaTransEntry) */
    tb_bind_label(c, try_mega_lbl);
    {
        int32_t do_mega_put = tb_new_label(c);
        int32_t mp_w1_lbl = tb_new_label(c);
        int32_t mp_hit_lbl = tb_new_label(c);

        a64_cbz_lbl(c, 1, A64_X11, do_mega_put);
        a64_ldrb(c, A64_X14, A64_X11, (int64_t)offsetof(JSPropertyICSite, megamorphic));
        a64_cbz_lbl(c, 0, A64_X14, miss_lbl);

        tb_bind_label(c, do_mega_put);
        /* Guard !is_exotic && !is_prototype */
        a64_ldrb(c, A64_X5, A64_X8, (int64_t)exo_off);
        a64_mov_ri32(c, A64_X6, exo_m);
        a64_tst_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldrb(c, A64_X5, A64_X8, (int64_t)pr_off);
        a64_mov_ri32(c, A64_X6, pr_m);
        a64_tst_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

        /* Compute hash = (sh >> 5) ^ (atom * 0x9e3779b1u) in W7 */
        a64_lsr_ri(c, 1, A64_X7, A64_X10, 5);
        a64_mov_ri32(c, A64_X13, (int32_t)0x9e3779b1u);
        a64_mul_rr(c, 0, A64_X13, A64_X13, A64_X3);
        a64_eor_rr(c, 0, A64_X7, A64_X7, A64_X13);

        a64_mov_ri32(c, A64_X13, (int32_t)(TJIT_MEGA_CACHE_SIZE - 2u));
        a64_and_rr(c, 0, A64_X12, A64_X7, A64_X13);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)mcache);
        a64_addsub_sreg(c, 1, 0, 0, A64_X12, A64_X14, A64_X12, 0, 5);

        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mp_w1_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
        a64_cmp_rr(c, 0, A64_X14, A64_X3);
        a64_b_cond_lbl(c, A64_CC_EQ, mp_hit_lbl);

        tb_bind_label(c, mp_w1_lbl);
        a64_add_ri(c, 1, A64_X12, A64_X12, 32);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mega_trans_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
        a64_cmp_rr(c, 0, A64_X14, A64_X3);
        a64_b_cond_lbl(c, A64_CC_NE, mega_trans_lbl);

        tb_bind_label(c, mp_hit_lbl);
        a64_ldrh(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, slot));
        a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(TJitMegaEntry, prs_off4));
        a64_cmp_ri(c, 0, A64_X13, (int64_t)TJIT_MEGA_KIND_PROTO);
        a64_b_cond_lbl(c, A64_CC_HS, mega_trans_lbl);

        a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_count));
        a64_cmp_rr(c, 0, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_HS, mega_trans_lbl);
        a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X14);
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X14);
        a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_plus1);
        a64_cmp_rr(c, 1, A64_X13, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, mega_trans_lbl);

        a64_add_ext64(c, A64_X15, A64_X10, A64_X13, 2);
        a64_ldr32(c, A64_X5, A64_X15, 4);
        a64_cmp_rr(c, 0, A64_X5, A64_X3);
        a64_b_cond_lbl(c, A64_CC_NE, mega_trans_lbl);
        a64_ldr32(c, A64_X5, A64_X15, 0);
        a64_lsr_ri(c, 0, A64_X5, A64_X5, 26);
        a64_mov_ri32(c, A64_X6, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
        a64_and_rr(c, 0, A64_X5, A64_X5, A64_X6);
        a64_cmp_ri(c, 0, A64_X5, JS_PROP_WRITABLE);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_b_lbl(c, do_replace_lbl);

        /* Probe TJitMegaTransEntry (W7 holds precomputed hash) */
        tb_bind_label(c, mega_trans_lbl);
        a64_ldrb(c, A64_X5, A64_X8, (int64_t)ext_off);
        a64_mov_ri32(c, A64_X6, ext_m);
        a64_tst_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);

        a64_mov_ri32(c, A64_X13, (int32_t)(TJIT_MEGA_TRANS_SIZE - 1u));
        a64_and_rr(c, 0, A64_X12, A64_X7, A64_X13);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)tcache);
        a64_addsub_sreg(c, 1, 0, 0, A64_X12, A64_X14, A64_X12, 0, 5);

        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaTransEntry, old_shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaTransEntry, atom));
        a64_cmp_rr(c, 0, A64_X14, A64_X3);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr64(c, A64_X5, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X5, A64_X5, (int64_t)offsetof(JSRuntime, property_ic_epoch));
        a64_cbz_lbl(c, 1, A64_X5, miss_lbl);
        a64_ldr64(c, A64_X6, A64_X12, (int64_t)offsetof(TJitMegaTransEntry, epoch));
        a64_cmp_rr(c, 1, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr64(c, A64_X9, A64_X12, (int64_t)offsetof(TJitMegaTransEntry, new_shape));
        a64_cbz_lbl(c, 1, A64_X9, miss_lbl);
        a64_ldrh(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaTransEntry, slot));
        a64_b_lbl(c, apply_trans);
    }

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_ic_poly_put_stub");
    tb_free(&buf);
    if (rx)
        jrt->ic_poly_mega_put_stub = rx;
    return rx;
}
#endif /* QJS_PROPERTY_IC */

/* ============================================================================
 * 3. Shared Helpers for AArch64 Direct Call & Direct Ctor Stubs
 * ============================================================================ */

_Static_assert(TJIT_FLAG_TINY_CALL == (1u << 11), "TINY_CALL bit 11");
_Static_assert(TJIT_FLAG_NO_REF_LOCALS == (1u << 17), "NO_REF_LOCALS bit 17");
_Static_assert(TJIT_FLAG_BORROW_DCS == (1u << 20), "BORROW_DCS bit 20");

/* Whole-function proof that var_buf[0 .. var_count - 1] only ever holds non-refcounted tags
 * (up to 64 locals, zero aliased locals), enabling zero-decref epilogues across Tier-1 & Tier-2. */
static int a64_prove_no_ref_locals(const JSFunctionBytecode *b, uint64_t aliased_loc_mask,
                                   int has_high_loc_alias)
{
    return tjit_bc_prove_no_ref_locals(b, aliased_loc_mask, has_high_loc_alias);
}

/* Emit 2x-unrolled 32B/iter var_buf undefined initialization */
static void a64_emit_var_init_2x(TJitBuf *c, int ptr_reg, int cnt_reg, int undef_tag_reg,
                                 int32_t done_lbl)
{
    int32_t lp2_lbl = tb_new_label(c);
    int32_t rem1_lbl = tb_new_label(c);
    a64_cbz_lbl(c, 0, cnt_reg, done_lbl);
    a64_cmp_ri(c, 0, cnt_reg, 2);
    a64_b_cond_lbl(c, A64_CC_LO, rem1_lbl);
    tb_bind_label(c, lp2_lbl);
    a64_stp_jsval(c, A64_XZR, undef_tag_reg, ptr_reg, 0);
    a64_stp_jsval(c, A64_XZR, undef_tag_reg, ptr_reg, 16);
    a64_add_ri(c, 1, ptr_reg, ptr_reg, 32);
    a64_sub_ri(c, 0, cnt_reg, cnt_reg, 2);
    a64_cmp_ri(c, 0, cnt_reg, 2);
    a64_b_cond_lbl(c, A64_CC_HS, lp2_lbl);
    a64_cbz_lbl(c, 0, cnt_reg, done_lbl);
    tb_bind_label(c, rem1_lbl);
    a64_stp_jsval(c, A64_XZR, undef_tag_reg, ptr_reg, 0);
    a64_add_ri(c, 1, ptr_reg, ptr_reg, 16);
}

/* Emit pure-ASM JSValue array decref loop with 4-slot (64B cacheline) sign-bit tag sweep:
 *   X12 = JSValue *ptr (advanced in place), W13 = uint32_t count (decremented in place, > 0 on entry).
 *   Branches to cold_free_lbl with (X12 = current slot, W13 = remaining count) if any ref_count <= 1. */
static void a64_emit_stub_decref_loop(TJitBuf *c, int32_t cold_free_lbl)
{
    int32_t chk4_lbl = tb_new_label(c);
    int32_t lp_lbl = tb_new_label(c);
    int32_t nx_lbl = tb_new_label(c);
    int32_t done_lbl = tb_new_label(c);

    tb_bind_label(c, chk4_lbl);
    a64_cmp_ri(c, 0, A64_X13, 4);
    a64_b_cond_lbl(c, A64_CC_LO, lp_lbl);
    a64_ldr32(c, A64_X14, A64_X12, 8);
    a64_ldr32(c, A64_X15, A64_X12, 24);
    a64_orr_rr(c, 0, A64_X14, A64_X14, A64_X15);
    a64_ldr32(c, A64_X5, A64_X12, 40);
    a64_ldr32(c, A64_X15, A64_X12, 56);
    a64_orr_rr(c, 0, A64_X5, A64_X5, A64_X15);
    a64_orr_rr(c, 0, A64_X14, A64_X14, A64_X5);
    a64_tbnz_lbl(c, A64_X14, 31, lp_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X12, 64);
    a64_subs_ri32(c, A64_X13, A64_X13, 4);
    a64_b_cond_lbl(c, A64_CC_NE, chk4_lbl);
    a64_b_lbl(c, done_lbl);

    tb_bind_label(c, lp_lbl);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X12, 0);
    a64_cmn_ri(c, 0, A64_X15, 9);
    a64_b_cond_lbl(c, A64_CC_LO, nx_lbl);
    a64_ldr32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X5, 2);
        a64_b_cond_lbl(c, A64_CC_LT, cold_free_lbl);
        a64_b_cond_lbl(c, A64_CC_GT, do_sub);
        a64_cmn_ri(c, 0, A64_X15, 1);
        a64_b_cond_lbl(c, A64_CC_NE, do_sub);
        a64_ldrb(c, A64_IP0, A64_X14, (int64_t)bf_d->obj_tflags1_off);
        a64_tbnz_lbl(c, A64_IP0, bf_d->obj_tflags1_bit, cold_free_lbl);
        tb_bind_label(c, do_sub);
    }
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, nx_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X12, 16);
    a64_subs_ri32(c, A64_X13, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_NE, chk4_lbl);
    tb_bind_label(c, done_lbl);
}

/* Pure-ASM zero-frame materializer for borrowed caller slots (when W2 > 1).
 * Derives call_argv = X21 - (uxtw(W1) << 4) so it never depends on caller-saved X9,
 * clobbering only X0, X12, X13, X14, X15 while preserving X1..X11 and FP/LR, then masks W2 &= 1. */
static void a64_emit_materialize_borrowed_asm(TJitBuf *c, int save_callee_meta)
{
    (void)save_callee_meta;
    int32_t ok_lbl = tb_new_label(c);
    int32_t chk_th = tb_new_label(c);
    int32_t chk_av = tb_new_label(c);
    int32_t av_lp = tb_new_label(c);
    int32_t bd_lbl = tb_new_label(c);

    a64_cmp_ri(c, 0, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_LS, ok_lbl);
    a64_uxtw(c, A64_X12, A64_X1);
    a64_lsl_ri(c, 1, A64_X12, A64_X12, 4);
    a64_sub_rr(c, 1, A64_X12, A64_TJIT_SP, A64_X12);

    a64_tbz_lbl(c, A64_X2, 2, chk_th);
    a64_ldp_jsval(c, A64_X13, A64_X14, A64_X12, -16);
    a64_emit_jsval_dup_inline(c, A64_X13, A64_X14, A64_X15);

    tb_bind_label(c, chk_th);
    a64_tbz_lbl(c, A64_X2, 3, chk_av);
    a64_ldp_jsval(c, A64_X13, A64_X14, A64_X12, -32);
    a64_emit_jsval_dup_inline(c, A64_X13, A64_X14, A64_X15);

    tb_bind_label(c, chk_av);
    a64_tbz_lbl(c, A64_X2, 1, bd_lbl);
    a64_cbz_lbl(c, 0, A64_X1, bd_lbl);
    a64_mov_rr(c, 0, A64_X15, A64_X1);
    tb_bind_label(c, av_lp);
    a64_ldp_jsval(c, A64_X13, A64_X14, A64_X12, 0);
    a64_emit_jsval_dup_inline(c, A64_X13, A64_X14, A64_X0);
    a64_add_ri(c, 1, A64_X12, A64_X12, 16);
    a64_subs_ri32(c, A64_X15, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, av_lp);

    tb_bind_label(c, bd_lbl);
    a64_ubfm(c, 0, A64_X2, A64_X2, 0, 0); /* W2 &= 1 */
    tb_bind_label(c, ok_lbl);
}

/* Emit unlink of lazily-materialized cst.sf (if non-NULL):
 *   st_off = byte offset of TJitState cst from SP. */
_Static_assert(TJIT_FLAG_LAZY_VREFS == (1u << 21), "TJIT_FLAG_LAZY_VREFS bit 21");

static void a64_emit_unlink_lazy_sf(TJitBuf *c, int32_t st_off)
{
    int32_t done_lbl = tb_new_label(c);
    int32_t unl_lbl = tb_new_label(c);
    a64_ldr64(c, A64_X12, A64_SP, st_off + (int64_t)offsetof(TJitState, sf));
    a64_cbz_lbl(c, 1, A64_X12, done_lbl);
    a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, var_ref_count));
    a64_cbz_lbl(c, 0, A64_X13, unl_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
    a64_ldr64(c, A64_X12, A64_SP, st_off + (int64_t)offsetof(TJitState, sf));
    tb_bind_label(c, unl_lbl);
    a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
    a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
    tb_bind_label(c, done_lbl);
}

/* Populate common TJitState fields at [SP + st_off]:
 *   Assumes:
 *     X20 = ctx, X11 = cb, X10 = func_obj (JSObject*), X9 = call_argv, W1 = argc,
 *     X14 = JS_TAG_UNDEFINED (int64_t), stack_buf at [SP + stack_off].
 *     var_buf, arg_buf, sf, this_obj, new_target set by caller or below. */
static void a64_emit_populate_cst_core(TJitBuf *c, int32_t st_off, int32_t stack_off,
                                       int set_undef_nt)
{
    a64_stp64(c, A64_TJIT_CTX, A64_X11, A64_SP,
              st_off + (int32_t)offsetof(TJitState, ctx)); /* ctx@0, b@8 */
    a64_add_ri(c, 1, A64_X12, A64_SP, stack_off);
    a64_str64(c, A64_X12, A64_SP, st_off + (int64_t)offsetof(TJitState, sp));
    a64_str64(c, A64_XZR, A64_SP, st_off + (int64_t)offsetof(TJitState, pc));
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, st_off + (int32_t)offsetof(TJitState, result));
    a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, cpool));
    a64_ldr64(c, A64_X15, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
    a64_stp64(c, A64_X13, A64_X15, A64_SP,
              st_off + (int32_t)offsetof(TJitState, cpool)); /* cpool@72, var_refs@80 */
    a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X10, A64_X13, A64_SP, st_off + (int32_t)offsetof(TJitState, func_obj));
    if (set_undef_nt)
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                      st_off + (int32_t)offsetof(TJitState, new_target));
    a64_str64(c, A64_X9, A64_SP, st_off + (int64_t)offsetof(TJitState, argv));
    a64_str32(c, A64_X1, A64_SP, st_off + (int64_t)offsetof(TJitState, argc));
    a64_str32(c, A64_XZR, A64_SP, st_off + (int64_t)offsetof(TJitState, exit_kind));
    a64_str64(c, A64_X12, A64_SP, st_off + (int64_t)offsetof(TJitState, stack_buf));
}

/* Shared post-BLR epilogue for direct_call_stub lanes:
 *   Frame metadata relative to st_off:
 *     [st_off + 160] : uint32_t argc
 *     [st_off + 164] : uint32_t is_method
 *     [st_off + 168] : uint32_t n_decref (var_count, or arg_count + var_count when padded)
 *     [st_off + 172] : uint32_t vrc (only used when eager_sf != 0)
 *     [st_off + 176] : JSValue *call_argv
 *     [st_off + 184] : TJitState *caller_st
 *     [st_off + 192] : uint8_t *caller_pc */
static void a64_emit_dcs_epilogue_ex(TJitBuf *c, TJitRuntime *jrt, int32_t frame_sz,
                                     int32_t stack_off, int32_t var_off, int32_t st_off,
                                     int eager_sf, int32_t sf_off, int skip_var_decref)
{
    const int32_t argc_off = st_off + 160;
    const int32_t is_m_off = st_off + 164;
    const int32_t ndec_off = st_off + 168;
    const int32_t vrc_off = st_off + 172;
    const int32_t argv_off = st_off + 176;

    int32_t exc_lbl = tb_new_label(c);
    int32_t vd_done_lbl = skip_var_decref ? -1 : tb_new_label(c);
    int32_t fvc_cold_lbl = skip_var_decref ? -1 : tb_new_label(c);
    int32_t ad_done_lbl = tb_new_label(c);
    int32_t fac_cold_lbl = tb_new_label(c);
    int32_t fn_cold_lbl = tb_new_label(c);
    int32_t fn_done_lbl = tb_new_label(c);
    int32_t th_cold_lbl = tb_new_label(c);
    int32_t res_nom_lbl = tb_new_label(c);
    int32_t res_m_lbl = tb_new_label(c);
    int32_t ret_done_lbl = tb_new_label(c);

    a64_ldr32(c, A64_X12, A64_SP, st_off + (int64_t)offsetof(TJitState, exit_kind));
    a64_cbnz_lbl(c, 0, A64_X12, exc_lbl);

    if (eager_sf) {
        int32_t no_vref_lbl = tb_new_label(c);
        int32_t vr_chk_loop = tb_new_label(c);
        int32_t do_close_lbl = tb_new_label(c);
        a64_ldr32(c, A64_X13, A64_SP, vrc_off);
        a64_cbz_lbl(c, 0, A64_X13, no_vref_lbl);
        a64_ldr64(c, A64_X12, A64_SP, sf_off + (int64_t)offsetof(JSStackFrame, var_refs));
        tb_bind_label(c, vr_chk_loop);
        a64_ldr64(c, A64_X14, A64_X12, 0);
        a64_cbnz_lbl(c, 1, A64_X14, do_close_lbl);
        a64_add_ri(c, 1, A64_X12, A64_X12, 8);
        a64_subs_ri32(c, A64_X13, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, vr_chk_loop);
        a64_b_lbl(c, no_vref_lbl);

        tb_bind_label(c, do_close_lbl);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_add_ri(c, 1, A64_X1, A64_SP, sf_off);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);

        tb_bind_label(c, no_vref_lbl);
        a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X14, A64_SP, sf_off + (int64_t)offsetof(JSStackFrame, prev_frame));
        a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
    } else {
        a64_emit_unlink_lazy_sf(c, st_off);
    }

    if (!skip_var_decref) {
        a64_ldr32(c, A64_X13, A64_SP, ndec_off);
        a64_cbz_lbl(c, 0, A64_X13, vd_done_lbl);
        a64_add_ri(c, 1, A64_X12, A64_SP, var_off);
        a64_emit_stub_decref_loop(c, fvc_cold_lbl);
        tb_bind_label(c, vd_done_lbl);
    }

    /* Fast zero-decref exits when all caller call slots are borrowed (mode == 6 or mode == 15) */
    a64_ldr64(c, A64_X9, A64_SP, argv_off);
    a64_ldr32(c, A64_X2, A64_SP, is_m_off);
    a64_cmp_ri(c, 0, A64_X2, 6);
    a64_b_cond_lbl(c, A64_CC_EQ, res_nom_lbl);
    a64_cmp_ri(c, 0, A64_X2, 15);
    a64_b_cond_lbl(c, A64_CC_EQ, res_m_lbl);

    /* 2) Decref caller call_argv[0 .. argc - 1] unless BORROW_ARGV (bit 1) */
    a64_tbnz_lbl(c, A64_X2, 1, ad_done_lbl);
    a64_ldr32(c, A64_X13, A64_SP, argc_off);
    a64_cbz_lbl(c, 0, A64_X13, ad_done_lbl);
    a64_mov_rr(c, 1, A64_X12, A64_X9);
    a64_emit_stub_decref_loop(c, fac_cold_lbl);
    tb_bind_label(c, ad_done_lbl);

    /* 3) Decref func_obj (call_argv[-1]) unless BORROW_FUNC (bit 2) */
    a64_tbnz_lbl(c, A64_X2, 2, fn_done_lbl);
    a64_ldr64(c, A64_X10, A64_X9, -16);
    a64_ldr32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, fn_cold_lbl);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, fn_done_lbl);

    /* 4) If is_method (bit 0), decref this_obj (unless BORROW_THIS bit 3) & commit at call_argv[-2] */
    a64_tbz_lbl(c, A64_X2, 0, res_nom_lbl);
    a64_tbnz_lbl(c, A64_X2, 3, res_m_lbl);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X9, -32);
    a64_cmn_ri(c, 0, A64_X15, 9);
    a64_b_cond_lbl(c, A64_CC_LO, res_m_lbl);
    a64_ldr32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, th_cold_lbl);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);

    tb_bind_label(c, res_m_lbl);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, st_off + (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
    a64_b_lbl(c, ret_done_lbl);

    tb_bind_label(c, res_nom_lbl);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, st_off + (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
    a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);

    tb_bind_label(c, ret_done_lbl);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    if (!skip_var_decref) {
        tb_bind_label(c, fvc_cold_lbl);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X12);
        a64_mov_rr(c, 0, A64_X2, A64_X13);
        a64_call_abs(c, a64_free_vals_fn_addr(jrt));
        a64_b_lbl(c, vd_done_lbl);
    }

    tb_bind_label(c, fac_cold_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_SP, argv_off);
    a64_ldr32(c, A64_X2, A64_SP, is_m_off);
    a64_b_lbl(c, ad_done_lbl);

    tb_bind_label(c, fn_cold_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_sub_ri(c, 1, A64_X1, A64_X9, 16);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_SP, argv_off);
    a64_ldr32(c, A64_X2, A64_SP, is_m_off);
    a64_b_lbl(c, fn_done_lbl);

    tb_bind_label(c, th_cold_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_sub_ri(c, 1, A64_X1, A64_X9, 32);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_SP, argv_off);
    a64_b_lbl(c, res_m_lbl);

    /* Exception unwind: materialize any borrowed caller slots before unwinding cst! */
    tb_bind_label(c, exc_lbl);
    {
        int32_t exc_mat_done = tb_new_label(c);
        a64_ldr32(c, A64_X2, A64_SP, is_m_off); /* W2 = mode */
        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LS, exc_mat_done);
        a64_ldr64(c, A64_X0, A64_SP, argv_off); /* X0 = call_argv */
        a64_ldr32(c, A64_X1, A64_SP, argc_off); /* W1 = argc */
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        tb_bind_label(c, exc_mat_done);
    }
    a64_add_ri(c, 1, A64_X0, A64_SP, st_off);
    a64_add_ri(c, 1, A64_X1, A64_SP, stack_off);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);
}

static void a64_emit_dcs_epilogue(TJitBuf *c, TJitRuntime *jrt, int32_t frame_sz, int32_t stack_off,
                                  int32_t var_off, int32_t st_off, int eager_sf, int32_t sf_off)
{
    a64_emit_dcs_epilogue_ex(c, jrt, frame_sz, stack_off, var_off, st_off, eager_sf, sf_off, 0);
}

/* ============================================================================
 * 4. Shared Multi-Lane JS-to-JS & CFunc Direct Call IC Trampoline
 *    Inputs:
 *      W1  = uint32_t argc
 *      W2  = int is_method (0 or 1)
 *      W3  = uint32_t pos (caller bytecode offset)
 *      X4  = TJitCallICSite *cic (or NULL)
 *      X19 = caller TJitState *st, X20 = JSContext *ctx, X21 = caller sp, X25 = caller bc
 *    Outputs:
 *      W0 = 0 (completed, X21 updated) or W0 = 1 (exception thrown)
 * ============================================================================ */
static inline void a64_clz32_rr(TJitBuf *b, int wd, int wn)
{
    tb_u32(b, 0x5AC01000u | (((uint32_t)wn & 31u) << 5) | ((uint32_t)wd & 31u));
}
