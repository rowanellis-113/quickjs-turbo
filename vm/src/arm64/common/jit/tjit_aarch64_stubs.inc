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
    if (!b || b->var_count == 0)
        return 1;
    if (b->var_count > 64 || aliased_loc_mask != 0 || has_high_loc_alias || !b->byte_code_buf ||
        b->byte_code_len <= 0)
        return 0;
    const uint8_t *bc = b->byte_code_buf;
    uint32_t bc_len = (uint32_t)b->byte_code_len;
    uint8_t *is_tgt = (uint8_t *)calloc(bc_len + 1u, 1);
    if (!is_tgt)
        return 0;
    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len) {
            free(is_tgt);
            return 0;
        }
        int32_t bt = tc_branch_target(bc, p, op);
        if (bt >= 0 && (uint32_t)bt < bc_len)
            is_tgt[bt] = 1;
        if (op == OP_gosub && p + (uint32_t)sz < bc_len)
            is_tgt[p + (uint32_t)sz] = 1;
        p += (uint32_t)sz;
    }
    /* st_nr[k]: 1=numeric nonref (int/bool/f64), 2=other nonref (null/undef/catch), 0=maybe-ref */
    uint8_t st_nr[32];
    int sp = 0;
    int ok = 1;
    for (uint32_t p = 0; p < bc_len && ok;) {
        if (is_tgt[p])
            sp = 0;
        int op = bc[p];
        int sz = tc_opcode_size(op);
        switch (op) {
        case OP_nop:
#ifdef QJS_DEBUGGER
            ok = 0;
#endif
            break;
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
        case OP_push_i8:
        case OP_push_i16:
        case OP_push_i32:
        case OP_push_false:
        case OP_push_true:
            if (sp < 32)
                st_nr[sp++] = 1;
            break;
        case OP_undefined:
        case OP_null:
        case OP_catch:
            if (sp < 32)
                st_nr[sp++] = 2;
            break;
        case OP_gosub:
            sp = 0;
            break;
        case OP_push_const8:
        case OP_push_const: {
            uint32_t cidx = (op == OP_push_const8) ? bc[p + 1] : get_u32(bc + p + 1);
            uint8_t nr = 0;
            if (b->cpool && cidx < (uint32_t)b->cpool_count) {
                JSValue cv = b->cpool[cidx];
                int32_t ct = JS_VALUE_GET_TAG(cv);
                if (ct == JS_TAG_INT || ct == JS_TAG_FLOAT64 || ct == JS_TAG_BOOL)
                    nr = 1;
                else if (ct == JS_TAG_NULL || ct == JS_TAG_UNDEFINED)
                    nr = 2;
            }
            if (sp < 32)
                st_nr[sp++] = nr;
            break;
        }
        case OP_get_loc0:
        case OP_get_loc1:
        case OP_get_loc2:
        case OP_get_loc3:
        case OP_get_loc8:
        case OP_get_loc:
        case OP_get_loc_check:
            if (sp < 32)
                st_nr[sp++] = 2;
            break;
        case OP_get_loc0_loc1:
            if (sp + 1 < 32) {
                st_nr[sp++] = 2;
                st_nr[sp++] = 2;
            } else
                sp = 0;
            break;
        case OP_dup:
            if (sp >= 1 && sp < 32) {
                st_nr[sp] = st_nr[sp - 1];
                sp++;
            } else
                sp = 0;
            break;
        case OP_drop:
            if (sp > 0)
                sp--;
            break;
        case OP_nip:
            if (sp >= 2) {
                st_nr[sp - 2] = st_nr[sp - 1];
                sp--;
            } else
                sp = 0;
            break;
        case OP_swap:
            if (sp >= 2) {
                uint8_t t = st_nr[sp - 1];
                st_nr[sp - 1] = st_nr[sp - 2];
                st_nr[sp - 2] = t;
            } else
                sp = 0;
            break;
        case OP_sub:
        case OP_mul:
        case OP_div:
        case OP_mod:
        case OP_pow:
        case OP_shl:
        case OP_sar:
        case OP_shr:
        case OP_and:
        case OP_or:
        case OP_xor:
            if (op == OP_shr) {
                if (sp >= 2) {
                    sp--;
                    st_nr[sp - 1] = 1;
                } else {
                    sp = 1;
                    st_nr[0] = 1;
                }
            } else if (sp >= 2 && st_nr[sp - 1] == 1 && st_nr[sp - 2] == 1) {
                sp--;
                st_nr[sp - 1] = 1;
            } else {
                if (sp >= 2) {
                    sp--;
                    st_nr[sp - 1] = 0;
                } else
                    sp = 0;
            }
            break;
        case OP_add:
            if (sp >= 2 && st_nr[sp - 1] == 1 && st_nr[sp - 2] == 1) {
                sp--;
                st_nr[sp - 1] = 1;
            } else {
                if (sp >= 2) {
                    sp--;
                    st_nr[sp - 1] = 0;
                } else
                    sp = 0;
            }
            break;
        case OP_neg:
        case OP_inc:
        case OP_dec:
        case OP_not:
            if (sp >= 1 && st_nr[sp - 1] == 1)
                st_nr[sp - 1] = 1;
            else if (sp >= 1)
                st_nr[sp - 1] = 0;
            break;
        case OP_plus:
        case OP_lnot:
        case OP_is_undefined:
        case OP_is_null:
        case OP_is_undefined_or_null:
        case OP_typeof_is_undefined:
        case OP_typeof_is_function:
            if (sp >= 1)
                st_nr[sp - 1] = 1;
            else {
                sp = 1;
                st_nr[0] = 1;
            }
            break;
        case OP_lt:
        case OP_lte:
        case OP_gt:
        case OP_gte:
        case OP_eq:
        case OP_neq:
        case OP_strict_eq:
        case OP_strict_neq:
        case OP_in:
        case OP_instanceof:
            if (sp >= 2) {
                sp--;
                st_nr[sp - 1] = 1;
            } else {
                sp = 1;
                st_nr[0] = 1;
            }
            break;
        case OP_if_false8:
        case OP_if_true8:
        case OP_if_false:
        case OP_if_true:
            if (sp > 0)
                sp--;
            break;
        case OP_set_loc_uninitialized:
        case OP_inc_loc:
        case OP_dec_loc:
            break;
        case OP_add_loc:
            if (sp >= 1 && st_nr[sp - 1] == 1)
                sp--;
            else
                ok = 0;
            break;
        case OP_put_loc0:
        case OP_put_loc1:
        case OP_put_loc2:
        case OP_put_loc3:
        case OP_put_loc8:
        case OP_put_loc:
        case OP_put_loc_check:
        case OP_put_loc_check_init:
            if (sp >= 1 && st_nr[sp - 1] != 0)
                sp--;
            else
                ok = 0;
            break;
        case OP_set_loc0:
        case OP_set_loc1:
        case OP_set_loc2:
        case OP_set_loc3:
        case OP_set_loc8:
        case OP_set_loc:
            if (!(sp >= 1 && st_nr[sp - 1] != 0))
                ok = 0;
            break;
        default:
            if (op == OP_close_loc || op == OP_make_loc_ref ||
                ((op == OP_fclosure || op == OP_fclosure8) && b->var_ref_count > 0))
                ok = 0;
            sp = 0;
            break;
        }
        p += (uint32_t)sz;
    }
    free(is_tgt);
    return ok;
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

static uint8_t *tjit_a64_ensure_direct_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->direct_call_stub)
        return jrt->direct_call_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t lane_tiny_nothis = tb_new_label(c);
    int32_t lane_tiny_this = tb_new_label(c);
    int32_t lane_tiny_nr_nothis = tb_new_label(c);
    int32_t lane_tiny_nr_this = tb_new_label(c);
    int32_t lane_compact = tb_new_label(c);
    int32_t lane_general = tb_new_label(c);
    int32_t lane_fclosure = tb_new_label(c);
    int32_t non_bc_lbl = tb_new_label(c);
    int32_t dcs_t2_cd_lbl = tb_new_label(c);
    int32_t dcs_go_lbl = tb_new_label(c);
    int32_t dcs_bmat_lbl = tb_new_label(c);
    int32_t slow_lbl = tb_new_label(c);
    int32_t cf_h_direct_c = tb_new_label(c);
    int32_t cf_h_reentrant_c = tb_new_label(c);
    int32_t cf_h_generic_c = tb_new_label(c);
    int32_t do_cfunc_lbl = tb_new_label(c);
    int32_t cf_h_pop = tb_new_label(c);
    int32_t cf_h_push = tb_new_label(c);
    int32_t cf_h_imul = tb_new_label(c);
    int32_t cf_h_clz32 = tb_new_label(c);
    int32_t cf_h_minmax = tb_new_label(c);
    int32_t cf_h_is_array = tb_new_label(c);
    int32_t cf_h_pow2 = tb_new_label(c);
    int32_t cf_h_math_i32 = tb_new_label(c);
    int32_t cf_h_num_pred = tb_new_label(c);
    int32_t cf_h_math_abs = tb_new_label(c);
    int32_t cf_h_math_sqrt = tb_new_label(c);
    int32_t cf_h_charcodeat = tb_new_label(c);
    int32_t cf_h_fromcharcode = tb_new_label(c);
    int32_t cf_h_charat = tb_new_label(c);
    int32_t cf_h_fncall = tb_new_label(c);

    a64_bti_c(c);
    a64_uxtw(c, A64_X9, A64_X1);
    a64_lsl_ri(c, 1, A64_X9, A64_X9, 4);
    a64_sub_rr(c, 1, A64_X9, A64_TJIT_SP, A64_X9);
    a64_uxtw(c, A64_X5, A64_X3);
    a64_add_rr(c, 1, A64_X5, A64_TJIT_BC, A64_X5);

#ifdef QJS_DEBUGGER
    {
        int32_t dbg_ok = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
        a64_cbz_lbl(c, 1, A64_X12, dbg_ok);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
        a64_cbnz_lbl(c, 1, A64_X13, slow_lbl);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
        a64_cbz_lbl(c, 1, A64_X13, dbg_ok);
        a64_ldrb(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
        a64_cbnz_lbl(c, 0, A64_X13, slow_lbl);
        tb_bind_label(c, dbg_ok);
    }
#endif

    a64_ldp_jsval(c, A64_X10, A64_X6, A64_X9, -16);
    a64_cmn_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, non_bc_lbl);

    a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));

    {
        int32_t cic_done = tb_new_label(c);
        int32_t cic_reset = tb_new_label(c);
        int32_t cic_poly = tb_new_label(c);
        int32_t cic_add = tb_new_label(c);
        int32_t cic_h1 = tb_new_label(c);
        int32_t cic_h2 = tb_new_label(c);
        int32_t cic_h3 = tb_new_label(c);

        a64_cbz_lbl(c, 1, A64_X4, cic_done);
        a64_ldrb(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
        a64_cbnz_lbl(c, 0, A64_X12, cic_done);

        a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        a64_ldr64(c, A64_X12, A64_X12, 0);
        a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, cic_reset);

        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 0);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_NE, cic_poly);
        a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 0);
        a64_cmp_ri(c, 0, A64_X14, 1024);
        a64_b_cond_lbl(c, A64_CC_HS, cic_done);
        a64_add_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 0);
        a64_b_lbl(c, cic_done);

        tb_bind_label(c, cic_poly);
        a64_ldrb(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_LS, cic_add);
        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 8);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_h1);
        a64_cmp_ri(c, 0, A64_X13, 2);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_add);
        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 16);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_h2);
        a64_cmp_ri(c, 0, A64_X13, 3);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_add);
        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 24);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_h3);
        a64_mov_ri32(c, A64_X14, 1);
        a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
        a64_b_lbl(c, cic_done);

#define A64_EMIT_CIC_HIT(lbl, off)                                                                 \
    tb_bind_label(c, lbl);                                                                         \
    a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_cmp_ri(c, 0, A64_X14, 1024);                                                               \
    a64_b_cond_lbl(c, A64_CC_HS, cic_done);                                                        \
    a64_add_ri(c, 0, A64_X14, A64_X14, 1);                                                         \
    a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_b_lbl(c, cic_done)
        A64_EMIT_CIC_HIT(cic_h1, 4);
        A64_EMIT_CIC_HIT(cic_h2, 8);
        A64_EMIT_CIC_HIT(cic_h3, 12);
#undef A64_EMIT_CIC_HIT

        tb_bind_label(c, cic_reset);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
        a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitCallICSite, targets));
        a64_mov_ri32(c, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits));
        a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
        a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
        a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, non_bc_seen));
        a64_b_lbl(c, cic_done);

        tb_bind_label(c, cic_add);
        a64_add_ri(c, 0, A64_X14, A64_X13, 1);
        a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
        a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 3);
        a64_str64(c, A64_X11, A64_X14, (int64_t)offsetof(TJitCallICSite, targets));
        a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 2);
        a64_mov_ri32(c, A64_X15, 1);
        a64_str32(c, A64_X15, A64_X14, (int64_t)offsetof(TJitCallICSite, hits));

        tb_bind_label(c, cic_done);
    }

    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
    a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    {
        int32_t b_ok = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LS, b_ok);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbnz_lbl(c, A64_X12, 20, b_ok); /* TJIT_FLAG_BORROW_DCS */
        a64_emit_materialize_borrowed_asm(c, 1);
        tb_bind_label(c, b_ok);
    }
    tb_bind_label(c, dcs_go_lbl);
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, fast_call_entry));
    a64_cbz_lbl(c, 1, A64_X15, slow_lbl);
    a64_mov_rr(c, 1, A64_IP0, A64_X15);
    a64_br(c, A64_IP0);

    /* Lanes 0, 1 (Ref-Locals) & Lanes 6, 7 (NO_REF_LOCALS): 576B Zero-JSStackFrame Thin-Tiny (+lazy var_refs[8]) */
    {
        const int32_t TINY_FRAME = 576;
        const int32_t T_STK = 16, T_VAR = 144, T_CST = 368;
        int32_t tiny_common = tb_new_label(c);
        int32_t tiny_nr_common = tb_new_label(c);
        int32_t tl_v0 = tb_new_label(c);
        int32_t tl_nr_v0 = tb_new_label(c);

#define A64_EMIT_TINY_HDR(lbl, uses_th, comm_lbl)                                                  \
    tb_bind_label(c, lbl);                                                                         \
    a64_bti_c(c);                                                                                  \
    a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));               \
    a64_cmp_rr(c, 0, A64_X1, A64_X12);                                                             \
    a64_b_cond_lbl(c, A64_CC_LO, lane_general);                                                    \
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));                         \
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));                     \
    a64_add_ri(c, 1, A64_X12, A64_X12, 1536 * TJIT_STACK_MARGIN_SCALE);                            \
    a64_mov_sp(c, A64_X13, A64_SP);                                                                \
    a64_cmp_rr(c, 1, A64_X13, A64_X12);                                                            \
    a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);                                                        \
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));          \
    a64_subs_ri32(c, A64_X12, A64_X12, 1);                                                         \
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);                                                        \
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));          \
    a64_sub_ri(c, 1, A64_SP, A64_SP, TINY_FRAME);                                                  \
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);                                                       \
    a64_mov_sp(c, A64_FP, A64_SP);                                                                 \
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);                                                    \
    if (!(uses_th)) {                                                                              \
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,                                                 \
                      T_CST + (int32_t)offsetof(TJitState, this_obj));                             \
        a64_b_lbl(c, comm_lbl);                                                                    \
    } else {                                                                                       \
        int32_t th_u = tb_new_label(c);                                                            \
        a64_tbz_lbl(c, A64_X2, 0, th_u);                                                           \
        a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);                                           \
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,                                                 \
                      T_CST + (int32_t)offsetof(TJitState, this_obj));                             \
        a64_b_lbl(c, comm_lbl);                                                                    \
        tb_bind_label(c, th_u);                                                                    \
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,                                                 \
                      T_CST + (int32_t)offsetof(TJitState, this_obj));                             \
        if ((comm_lbl) != tiny_common)                                                             \
            a64_b_lbl(c, comm_lbl);                                                                \
    }

        A64_EMIT_TINY_HDR(lane_tiny_nothis, 0, tiny_common)
        A64_EMIT_TINY_HDR(lane_tiny_this, 1, tiny_common)

        tb_bind_label(c, tiny_common);
        a64_str32(c, A64_X1, A64_SP, T_CST + 160);
        a64_str32(c, A64_X2, A64_SP, T_CST + 164);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_str32(c, A64_X13, A64_SP, T_CST + 168);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, T_CST + 176);
        a64_str64(c, A64_X5, A64_SP, T_CST + 192);
        a64_cbz_lbl(c, 0, A64_X13, tl_v0);
        for (int k = 0; k < 4; k++) {
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_VAR + k * 16);
            if (k < 3) {
                a64_cmp_ri(c, 0, A64_X13, k + 1);
                a64_b_cond_lbl(c, A64_CC_EQ, tl_v0);
            }
        }
        tb_bind_label(c, tl_v0);
        a64_str64(c, A64_XZR, A64_SP, T_CST + (int64_t)offsetof(TJitState, sf));
        a64_add_ri(c, 1, A64_X12, A64_SP, T_VAR);
        a64_stp64(c, A64_X12, A64_X9, A64_SP, T_CST + (int32_t)offsetof(TJitState, var_buf));
        a64_emit_populate_cst_core(c, T_CST, T_STK, 1);
        a64_add_ri(c, 1, A64_X0, A64_SP, T_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);
        a64_emit_dcs_epilogue_ex(c, jrt, TINY_FRAME, T_STK, T_VAR, T_CST, 0, 0, 0);

        A64_EMIT_TINY_HDR(lane_tiny_nr_nothis, 0, tiny_nr_common)
        A64_EMIT_TINY_HDR(lane_tiny_nr_this, 1, tiny_nr_common)
#undef A64_EMIT_TINY_HDR

        tb_bind_label(c, tiny_nr_common);
        a64_str32(c, A64_X1, A64_SP, T_CST + 160);
        a64_str32(c, A64_X2, A64_SP, T_CST + 164);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, T_CST + 176);
        a64_str64(c, A64_X5, A64_SP, T_CST + 192);
        a64_cbz_lbl(c, 0, A64_X13, tl_nr_v0);
        for (int k = 0; k < 4; k++) {
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_VAR + k * 16);
            if (k < 3) {
                a64_cmp_ri(c, 0, A64_X13, k + 1);
                a64_b_cond_lbl(c, A64_CC_EQ, tl_nr_v0);
            }
        }
        tb_bind_label(c, tl_nr_v0);
        a64_str64(c, A64_XZR, A64_SP, T_CST + (int64_t)offsetof(TJitState, sf));
        a64_add_ri(c, 1, A64_X12, A64_SP, T_VAR);
        a64_stp64(c, A64_X12, A64_X9, A64_SP, T_CST + (int32_t)offsetof(TJitState, var_buf));
        a64_emit_populate_cst_core(c, T_CST, T_STK, 1);
        a64_add_ri(c, 1, A64_X0, A64_SP, T_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);
        a64_emit_dcs_epilogue_ex(c, jrt, TINY_FRAME, T_STK, T_VAR, T_CST, 0, 0, 1);
    }

    /* Lane 2: 960B Zero-JSStackFrame Thin-Compact (+lazy var_refs[8]) */
    {
        const int32_t CMP_FRAME = 960;
        const int32_t C_STK = 16, C_VAR = 272, C_CST = 688;
        int32_t c_slots_done = tb_new_label(c);
        int32_t c_has_ref = tb_new_label(c);
        int32_t c_ndec_ok = tb_new_label(c);

        tb_bind_label(c, lane_compact);
        a64_bti_c(c);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, lane_general);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_add_ri(c, 1, A64_X12, A64_X12, 2048 * TJIT_STACK_MARGIN_SCALE);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, CMP_FRAME);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);

        a64_str32(c, A64_X1, A64_SP, C_CST + 160);
        a64_str32(c, A64_X2, A64_SP, C_CST + 164);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, C_CST + 176);
        a64_str64(c, A64_X5, A64_SP, C_CST + 192);
        a64_str64(c, A64_XZR, A64_SP, C_CST + (int64_t)offsetof(TJitState, sf));

        {
            int32_t th_u = tb_new_label(c), th_ok = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                          C_CST + (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_ok);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                          C_CST + (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_ok);
        }

        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 17, c_has_ref);
        a64_str32(c, A64_XZR, A64_SP, C_CST + 168);
        a64_b_lbl(c, c_ndec_ok);
        tb_bind_label(c, c_has_ref);
        a64_str32(c, A64_X13, A64_SP, C_CST + 168);
        tb_bind_label(c, c_ndec_ok);

        a64_add_ri(c, 1, A64_X6, A64_SP, C_VAR);
        a64_stp64(c, A64_X6, A64_X9, A64_SP, C_CST + (int32_t)offsetof(TJitState, var_buf));
        a64_emit_var_init_2x(c, A64_X6, A64_X13, A64_X14, c_slots_done);
        tb_bind_label(c, c_slots_done);

        a64_emit_populate_cst_core(c, C_CST, C_STK, 1);
        a64_add_ri(c, 1, A64_X0, A64_SP, C_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);
        a64_emit_dcs_epilogue(c, jrt, CMP_FRAME, C_STK, C_VAR, C_CST, 0, 0);
    }

    /* Lane 3: 1968B Zero-JSStackFrame Thin-General (+lazy var_refs[8]) */
    {
        const int32_t GEN_FRAME = 1968;
        const int32_t G_STK = 16, G_VAR = 528, G_CST = 1712;
        int32_t g_under_chk = tb_new_label(c);
        int32_t g_frame_ok = tb_new_label(c);
        int32_t g_under_init = tb_new_label(c);
        int32_t g_slots_done = tb_new_label(c);
        int32_t g_has_ref = tb_new_label(c);
        int32_t g_ndec_ok = tb_new_label(c);

        tb_bind_label(c, lane_general);
        a64_bti_c(c);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, g_under_chk);
        a64_b_lbl(c, g_frame_ok);

        tb_bind_label(c, g_under_chk);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_add_rr(c, 0, A64_X13, A64_X13, A64_X12);
        a64_cmp_ri(c, 0, A64_X13, 64);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);

        tb_bind_label(c, g_frame_ok);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_add_ri(c, 1, A64_X12, A64_X12, 3584 * TJIT_STACK_MARGIN_SCALE);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, GEN_FRAME);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);

        a64_str32(c, A64_X1, A64_SP, G_CST + 160);
        a64_str32(c, A64_X2, A64_SP, G_CST + 164);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, G_CST + 176);
        a64_str64(c, A64_X5, A64_SP, G_CST + 192);
        a64_str64(c, A64_XZR, A64_SP, G_CST + (int64_t)offsetof(TJitState, sf));

        {
            int32_t th_u = tb_new_label(c), th_ok = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                          G_CST + (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_ok);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                          G_CST + (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_ok);
        }

        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, g_under_init);

        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 17, g_has_ref);
        a64_str32(c, A64_XZR, A64_SP, G_CST + 168);
        a64_b_lbl(c, g_ndec_ok);
        tb_bind_label(c, g_has_ref);
        a64_str32(c, A64_X13, A64_SP, G_CST + 168);
        tb_bind_label(c, g_ndec_ok);

        a64_add_ri(c, 1, A64_X6, A64_SP, G_VAR);
        a64_str64(c, A64_X6, A64_SP, G_CST + (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X9, A64_SP, G_CST + (int64_t)offsetof(TJitState, arg_buf));
        a64_emit_var_init_2x(c, A64_X6, A64_X13, A64_X14, g_slots_done);
        a64_b_lbl(c, g_slots_done);

        tb_bind_label(c, g_under_init);
        {
            int32_t cp_pad_lbl = tb_new_label(c);
            int32_t cp_lp_lbl = tb_new_label(c);

            a64_add_rr(c, 0, A64_X15, A64_X12, A64_X13);
            a64_str32(c, A64_X15, A64_SP, G_CST + 168);
            a64_add_ri(c, 1, A64_X6, A64_SP, G_VAR);
            a64_str64(c, A64_X6, A64_SP, G_CST + (int64_t)offsetof(TJitState, arg_buf));
            a64_add_ext64(c, A64_X7, A64_X6, A64_X12, 4);
            a64_str64(c, A64_X7, A64_SP, G_CST + (int64_t)offsetof(TJitState, var_buf));

            a64_sub_rr(c, 0, A64_X15, A64_X15, A64_X1);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            a64_cbz_lbl(c, 0, A64_X12, cp_pad_lbl);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            tb_bind_label(c, cp_lp_lbl);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cp_lp_lbl);

            tb_bind_label(c, cp_pad_lbl);
            a64_emit_var_init_2x(c, A64_X6, A64_X15, A64_X14, g_slots_done);
        }

        tb_bind_label(c, g_slots_done);
        a64_emit_populate_cst_core(c, G_CST, G_STK, 1);

        a64_add_ri(c, 1, A64_X0, A64_SP, G_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);

        a64_emit_dcs_epilogue(c, jrt, GEN_FRAME, G_STK, G_VAR, G_CST, 0, 0);
    }

    /* Lane 4: 1840B Eager-JSStackFrame Closure-Creating Lane (TJIT_FLAG_HAS_FCLOSURE) */
    {
        const int32_t FC_FRAME = 1840;
        const int32_t F_STK = 16, F_VAR = 400, F_VREF = 1424, F_SF = 1488, F_CST = 1584;
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t f_under_chk = tb_new_label(c);
        int32_t f_frame_ok = tb_new_label(c);
        int32_t f_under_init = tb_new_label(c);
        int32_t f_slots_done = tb_new_label(c);
        int32_t f_has_ref = tb_new_label(c);
        int32_t f_ndec_ok = tb_new_label(c);

        tb_bind_label(c, lane_fclosure);
        a64_bti_c(c);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, f_under_chk);
        a64_b_lbl(c, f_frame_ok);

        tb_bind_label(c, f_under_chk);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_add_rr(c, 0, A64_X13, A64_X13, A64_X12);
        a64_cmp_ri(c, 0, A64_X13, 64);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);

        tb_bind_label(c, f_frame_ok);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_add_ri(c, 1, A64_X12, A64_X12, 3584 * TJIT_STACK_MARGIN_SCALE);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, FC_FRAME);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);

        a64_str32(c, A64_X1, A64_SP, F_CST + 160);
        a64_str32(c, A64_X2, A64_SP, F_CST + 164);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_ref_count));
        a64_str32(c, A64_X12, A64_SP, F_CST + 172);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, F_CST + 176);
        a64_str64(c, A64_X5, A64_SP, F_CST + 192);
        a64_stp64(c, A64_X10, A64_X11, A64_SP, F_CST + 200);
        a64_str64(c, A64_X8, A64_SP, F_CST + 216);

        {
            int32_t csf_ok = tb_new_label(c);
            a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
            a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbnz_lbl(c, 1, A64_X13, csf_ok);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
            a64_ldr32(c, A64_X1, A64_SP, F_CST + 160);
            a64_ldr32(c, A64_X2, A64_SP, F_CST + 164);
            a64_ldr64(c, A64_X9, A64_SP, F_CST + 176);
            a64_ldr64(c, A64_X5, A64_SP, F_CST + 192);
            a64_ldp64(c, A64_X10, A64_X11, A64_SP, F_CST + 200);
            a64_ldr64(c, A64_X8, A64_SP, F_CST + 216);
            a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            tb_bind_label(c, csf_ok);
            a64_add_ri(c, 1, A64_X14, A64_X5, 1);
            a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSStackFrame, cur_pc));
        }

        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        {
            int32_t th_u = tb_new_label(c), th_ok = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                          F_CST + (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_ok);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                          F_CST + (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_ok);
        }

        for (int k = 0; k < 4; k++)
            a64_stp64(c, A64_XZR, A64_XZR, A64_SP, F_VREF + k * 16);

        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, f_under_init);

        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 17, f_has_ref);
        a64_str32(c, A64_XZR, A64_SP, F_CST + 168);
        a64_b_lbl(c, f_ndec_ok);
        tb_bind_label(c, f_has_ref);
        a64_str32(c, A64_X13, A64_SP, F_CST + 168);
        tb_bind_label(c, f_ndec_ok);

        a64_add_ri(c, 1, A64_X6, A64_SP, F_VAR);
        a64_str64(c, A64_X6, A64_SP, F_CST + (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X9, A64_SP, F_CST + (int64_t)offsetof(TJitState, arg_buf));
        a64_str64(c, A64_X6, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_buf));
        a64_str64(c, A64_X9, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_buf));
        a64_strh(c, A64_X1, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_count));
        a64_emit_var_init_2x(c, A64_X6, A64_X13, A64_X14, f_slots_done);
        a64_b_lbl(c, f_slots_done);

        tb_bind_label(c, f_under_init);
        {
            int32_t cp_pad_lbl = tb_new_label(c);
            int32_t cp_lp_lbl = tb_new_label(c);

            a64_add_rr(c, 0, A64_X15, A64_X12, A64_X13);
            a64_str32(c, A64_X15, A64_SP, F_CST + 168);
            a64_add_ri(c, 1, A64_X6, A64_SP, F_VAR);
            a64_str64(c, A64_X6, A64_SP, F_CST + (int64_t)offsetof(TJitState, arg_buf));
            a64_str64(c, A64_X6, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_buf));
            a64_strh(c, A64_X12, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_count));
            a64_add_ext64(c, A64_X7, A64_X6, A64_X12, 4);
            a64_str64(c, A64_X7, A64_SP, F_CST + (int64_t)offsetof(TJitState, var_buf));
            a64_str64(c, A64_X7, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_buf));

            a64_sub_rr(c, 0, A64_X15, A64_X15, A64_X1);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            a64_cbz_lbl(c, 0, A64_X12, cp_pad_lbl);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            tb_bind_label(c, cp_lp_lbl);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cp_lp_lbl);

            tb_bind_label(c, cp_pad_lbl);
            a64_emit_var_init_2x(c, A64_X6, A64_X15, A64_X14, f_slots_done);
        }

        tb_bind_label(c, f_slots_done);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, prev_frame));
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X10, A64_X13, A64_SP,
                      F_SF + (int32_t)offsetof(JSStackFrame, cur_func));
        a64_add_ri(c, 1, A64_X13, A64_SP, F_VREF);
        a64_str64(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_refs));
        a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        a64_str64(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, cur_pc));
        a64_ldr32(c, A64_X13, A64_SP, F_CST + 172);
        a64_strh(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_ref_count));
        a64_ldrb(c, A64_X13, A64_X11, (int64_t)bf->fb_strict_off);
        a64_mov_ri32(c, A64_X15, bf->fb_strict_mask);
        a64_tst_rr(c, 0, A64_X13, A64_X15);
        a64_cset(c, 0, A64_X13, A64_CC_NE);
        a64_strb(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, is_strict_mode));
        a64_strb(c, A64_XZR, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, is_constructor));
        a64_str64(c, A64_XZR, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, cur_sp));
        a64_str64(c, A64_XZR, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, cur_gc_obj));

        a64_add_ri(c, 1, A64_X13, A64_SP, F_SF);
        a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X13, A64_SP, F_CST + (int64_t)offsetof(TJitState, sf));
        a64_emit_populate_cst_core(c, F_CST, F_STK, 1);

        a64_add_ri(c, 1, A64_X0, A64_SP, F_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);

        a64_emit_dcs_epilogue(c, jrt, FC_FRAME, F_STK, F_VAR, F_CST, 1, F_SF);
    }

    /* Non-Bytecode Callee Fast Paths: Borrow-Preserving O(1) 256-Slot Dispatch + Pure-ASM Lanes */
    tb_bind_label(c, non_bc_lbl);
    {
        JSShapeProperty dp_wr;
        memset(&dp_wr, 0, sizeof(dp_wr));
        dp_wr.flags = JS_PROP_WRITABLE;
        uint32_t wr_mask = 0;
        memcpy(&wr_mask, &dp_wr, 4);
        const TJitBitfieldLayout *bfl = tjit_bf_layout();

        int32_t try_bound_lbl = tb_new_label(c);
        /* do_cfunc_lbl lifted to outer scope for dcs_cfunc_fast_entry */
        int32_t fn_rc_ok_lbl = tb_new_label(c);
        int32_t cf_exc_lbl = tb_new_label(c);
        int32_t cf_m0_lbl = tb_new_label(c);
        int32_t cf_sc_commit = tb_new_label(c);

        {
            int32_t nbc_mark = tb_new_label(c);
            int32_t nbc_reset = tb_new_label(c);
            int32_t nbc_add = tb_new_label(c);
            int32_t nbc_h0 = tb_new_label(c);
            int32_t nbc_h1 = tb_new_label(c);
            int32_t nbc_h2 = tb_new_label(c);
            int32_t nbc_h3 = tb_new_label(c);

            a64_cbz_lbl(c, 1, A64_X4, do_cfunc_lbl);
            a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, nbc_mark);
            a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_cbz_lbl(c, 1, A64_X11, nbc_mark);
            a64_tbnz_lbl(c, A64_X11, 0, nbc_mark);
            a64_mov_ri32(c, A64_X12, 1);
            a64_orr_rr(c, 1, A64_X11, A64_X11, A64_X12);

            a64_ldrb(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
            a64_cbnz_lbl(c, 0, A64_X12, do_cfunc_lbl);
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
            a64_ldr64(c, A64_X12, A64_X12, 0);
            a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, nbc_reset);

            a64_ldrb(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
            a64_cbz_lbl(c, 0, A64_X13, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 0);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h0);
            a64_cmp_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 8);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h1);
            a64_cmp_ri(c, 0, A64_X13, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 16);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h2);
            a64_cmp_ri(c, 0, A64_X13, 3);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 24);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h3);
            a64_mov_ri32(c, A64_X14, 1);
            a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
            a64_b_lbl(c, do_cfunc_lbl);

#define A64_EMIT_NBC_HIT(lbl, off)                                                                 \
    tb_bind_label(c, lbl);                                                                         \
    a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_cmp_ri(c, 0, A64_X14, 1024);                                                               \
    a64_b_cond_lbl(c, A64_CC_HS, do_cfunc_lbl);                                                    \
    a64_add_ri(c, 0, A64_X14, A64_X14, 1);                                                         \
    a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_b_lbl(c, do_cfunc_lbl)
            A64_EMIT_NBC_HIT(nbc_h0, 0);
            A64_EMIT_NBC_HIT(nbc_h1, 4);
            A64_EMIT_NBC_HIT(nbc_h2, 8);
            A64_EMIT_NBC_HIT(nbc_h3, 12);
#undef A64_EMIT_NBC_HIT

            tb_bind_label(c, nbc_reset);
            a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
            a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitCallICSite, targets));
            a64_mov_ri32(c, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits));
            a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
            a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
            a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, non_bc_seen));
            a64_b_lbl(c, do_cfunc_lbl);

            tb_bind_label(c, nbc_add);
            a64_add_ri(c, 0, A64_X14, A64_X13, 1);
            a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
            a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 3);
            a64_str64(c, A64_X11, A64_X14, (int64_t)offsetof(TJitCallICSite, targets));
            a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 2);
            a64_mov_ri32(c, A64_X15, 1);
            a64_str32(c, A64_X15, A64_X14, (int64_t)offsetof(TJitCallICSite, hits));
            a64_b_lbl(c, do_cfunc_lbl);

            tb_bind_label(c, nbc_mark);
            a64_mov_ri32(c, A64_X12, 1);
            a64_strb(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, non_bc_seen));
        }

        tb_bind_label(c, do_cfunc_lbl);
        a64_bti_c(c);
        a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, try_bound_lbl);

        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_tbnz_lbl(c, A64_X2, 2, fn_rc_ok_lbl);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        tb_bind_label(c, fn_rc_ok_lbl);

        /* O(1) probe in 256-slot 32-byte jrt->dcs_cfunc_tab (loads slot->c_handler into X15) */
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
        {
            int32_t cf_probe = tb_new_label(c), cf_hit = tb_new_label(c);
            int32_t cf_tab_miss = tb_new_label(c), cf_miss_go = tb_new_label(c);
            a64_lsr_ri(c, 1, A64_X12, A64_X11, 4);
            a64_lsr_ri(c, 1, A64_X13, A64_X11, 12);
            a64_eor_rr(c, 0, A64_X12, A64_X12, A64_X13);
            a64_ubfm(c, 0, A64_X12, A64_X12, 0, 7);
            a64_lsl_ri(c, 0, A64_X12, A64_X12, 5);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)&jrt->dcs_cfunc_tab[0]);

            tb_bind_label(c, cf_probe);
            a64_add_rr(c, 1, A64_X14, A64_X13, A64_X12);
            a64_ldr64(c, A64_X15, A64_X14, 0);
            a64_cmp_rr(c, 1, A64_X15, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_hit);
            a64_cbz_lbl(c, 1, A64_X15, cf_tab_miss);
            a64_add_ri(c, 0, A64_X12, A64_X12, 32);
            a64_ubfm(c, 0, A64_X12, A64_X12, 0, 12);
            a64_b_lbl(c, cf_probe);

            tb_bind_label(c, cf_hit);
            a64_ldr64(c, A64_X15, A64_X14, 16);
            a64_ldr64(c, A64_X14, A64_X14, 8);
            a64_mov_rr(c, 1, A64_IP0, A64_X14);
            a64_br(c, A64_IP0);

            tb_bind_label(c, cf_tab_miss);
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
            {
                int32_t cf_not_gen = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
                a64_b_cond_lbl(c, A64_CC_NE, cf_not_gen);
                a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
                a64_b_lbl(c, cf_h_generic_c);
                tb_bind_label(c, cf_not_gen);
            }
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic_magic);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f_f);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_constructor_or_func);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_b_lbl(c, slow_lbl);

            tb_bind_label(c, cf_miss_go);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
            a64_b_lbl(c, cf_h_reentrant_c);
        }

        /* 1) Pure-ASM Math.imul / Math.clz32 / Math.min / Math.max */
        tb_bind_label(c, cf_h_imul);
        a64_bti_c(c);
        a64_cmp_ri(c, 0, A64_X1, 2);
        a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 8);
        a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
        a64_ldr32(c, A64_X13, A64_X9, 24);
        a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 0);
        a64_ldr32(c, A64_X13, A64_X9, 16);
        a64_mul_rr(c, 0, A64_X0, A64_X12, A64_X13);
        a64_b_lbl(c, cf_sc_commit);

        tb_bind_label(c, cf_h_clz32);
        a64_bti_c(c);
        a64_cmp_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 8);
        a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 0);
        a64_clz32_rr(c, A64_X0, A64_X12);
        a64_b_lbl(c, cf_sc_commit);

        int32_t cf_minmax_f64 = tb_new_label(c);
        tb_bind_label(c, cf_h_minmax);
        a64_bti_c(c);
        {
            int32_t mm_max = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 2);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, cf_minmax_f64);
            a64_ldr32(c, A64_X13, A64_X9, 24);
            a64_cbnz_lbl(c, 0, A64_X13, cf_minmax_f64);
            a64_ldr32(c, A64_X12, A64_X9, 0);
            a64_ldr32(c, A64_X13, A64_X9, 16);
            a64_ldrh(c, A64_X14, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_cbnz_lbl(c, 0, A64_X14, mm_max);
            a64_csel(c, 0, A64_X0, A64_X12, A64_X13, A64_CC_LT);
            a64_b_lbl(c, cf_sc_commit);
            tb_bind_label(c, mm_max);
            a64_csel(c, 0, A64_X0, A64_X12, A64_X13, A64_CC_GT);
        }

        tb_bind_label(c, cf_sc_commit);
        {
            int32_t sc_free = tb_new_label(c), sc_th_ok = tb_new_label(c);
            int32_t sc_fn_chk = tb_new_label(c);
            int32_t sc_fn1 = tb_new_label(c), sc_fn2 = tb_new_label(c);
            a64_tbnz_lbl(c, A64_X2, 2, sc_fn_chk);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            tb_bind_label(c, sc_fn_chk);
            a64_tbz_lbl(c, A64_X2, 0, sc_free);
            a64_tbnz_lbl(c, A64_X2, 3, sc_th_ok);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_tbz_lbl(c, A64_X13, 31, sc_th_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sc_th_ok);
            a64_tbnz_lbl(c, A64_X2, 2, sc_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sc_fn1);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, sc_free);
            a64_tbnz_lbl(c, A64_X2, 2, sc_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sc_fn2);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        /* 1a-ext) Pure-ASM Math.floor/ceil/trunc(int32 & f64) + Math.round(int32), Math.abs, Math.pow(2, int32), Date.prototype.getTime() */
        int32_t cf_sc_f64_commit = tb_new_label(c);
        int32_t cf_num_f64_commit = tb_new_label(c);
        tb_bind_label(c, cf_h_math_i32);
        a64_bti_c(c);
        {
            int32_t mi_f64 = tb_new_label(c), mi_chk_ceil = tb_new_label(c);
            int32_t mi_chk_trunc = tb_new_label(c), mi_commit = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, mi_f64);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, mi_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_ldr64(c, A64_X13, A64_X9, 0);
            a64_fmov_dx(c, A64_D0, A64_X13);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)js_math_floor);
            a64_cmp_rr(c, 1, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, mi_chk_ceil);
            a64_frintm_d(c, A64_D0, A64_D0);
            a64_b_lbl(c, mi_commit);

            tb_bind_label(c, mi_chk_ceil);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)js_math_ceil);
            a64_cmp_rr(c, 1, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, mi_chk_trunc);
            a64_frintp_d(c, A64_D0, A64_D0);
            a64_b_lbl(c, mi_commit);

            tb_bind_label(c, mi_chk_trunc);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)js_math_trunc);
            a64_cmp_rr(c, 1, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_frintz_d(c, A64_D0, A64_D0);

            tb_bind_label(c, mi_commit);
            a64_fmov_xd(c, A64_X0, A64_D0);
            a64_b_lbl(c, cf_num_f64_commit);
        }
        tb_bind_label(c, cf_h_math_abs);
        a64_bti_c(c);
        {
            int32_t abs_pos = tb_new_label(c), abs_f64 = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, abs_f64);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_tbz_lbl(c, A64_X0, 31, abs_pos);
            a64_mov_ri32(c, A64_X13, (int32_t)0x80000000u);
            a64_cmp_rr(c, 0, A64_X0, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_rr(c, 0, A64_X0, A64_XZR, A64_X0);
            tb_bind_label(c, abs_pos);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, abs_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X0, A64_X9, 0);
            a64_lsl_ri(c, 1, A64_X0, A64_X0, 1);
            a64_lsr_ri(c, 1, A64_X0, A64_X0, 1);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, cf_num_f64_commit);
        }

        tb_bind_label(c, cf_h_math_sqrt);
        a64_bti_c(c);
        {
            int32_t sq_f64 = tb_new_label(c), sq_do = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, sq_f64);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_b_lbl(c, sq_do);

            tb_bind_label(c, sq_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X0, A64_X9, 0);
            a64_fmov_dx(c, A64_D0, A64_X0);

            tb_bind_label(c, sq_do);
            a64_fsqrt_d(c, A64_D0, A64_D0);
            a64_fmov_xd(c, A64_X0, A64_D0);
            a64_b_lbl(c, cf_num_f64_commit);
        }

        tb_bind_label(c, cf_minmax_f64);
        {
            int32_t a_i32 = tb_new_label(c), a_ok = tb_new_label(c);
            int32_t b_i32 = tb_new_label(c), b_ok = tb_new_label(c);
            int32_t mm_is_max = tb_new_label(c), mm_eq_min = tb_new_label(c),
                    mm_eq_max = tb_new_label(c);
            int32_t mm_pick_b = tb_new_label(c), mm_nan = tb_new_label(c);

            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, a_i32);
            a64_ldr64(c, A64_X0, A64_X9, 0);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, a_ok);
            tb_bind_label(c, a_i32);
            a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_fmov_xd(c, A64_X0, A64_D0);
            tb_bind_label(c, a_ok);

            a64_ldr32(c, A64_X13, A64_X9, 24);
            a64_cmp_ri(c, 0, A64_X13, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, b_i32);
            a64_ldr64(c, A64_X12, A64_X9, 16);
            a64_fmov_dx(c, A64_D1, A64_X12);
            a64_b_lbl(c, b_ok);
            tb_bind_label(c, b_i32);
            a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 16);
            a64_scvtf_dx32(c, A64_D1, A64_X12);
            a64_fmov_xd(c, A64_X12, A64_D1);
            tb_bind_label(c, b_ok);

            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_VS, mm_nan);
            a64_ldrh(c, A64_X14, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cbnz_lbl(c, 0, A64_X14, mm_is_max);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_EQ, mm_eq_min);
            a64_b_cond_lbl(c, A64_CC_MI, cf_num_f64_commit);
            a64_b_lbl(c, mm_pick_b);
            tb_bind_label(c, mm_eq_min);
            a64_orr_rr(c, 1, A64_X0, A64_X0, A64_X12);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, cf_num_f64_commit);

            tb_bind_label(c, mm_is_max);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_EQ, mm_eq_max);
            a64_b_cond_lbl(c, A64_CC_GT, cf_num_f64_commit);
            tb_bind_label(c, mm_pick_b);
            a64_mov_rr(c, 1, A64_X0, A64_X12);
            a64_fmov_dd(c, A64_D0, A64_D1);
            a64_b_lbl(c, cf_num_f64_commit);
            tb_bind_label(c, mm_eq_max);
            a64_and_rr(c, 1, A64_X0, A64_X0, A64_X12);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, cf_num_f64_commit);

            tb_bind_label(c, mm_nan);
            a64_mov_ri64(c, A64_X0, 0x7ff8000000000000ULL);
            a64_b_lbl(c, cf_sc_f64_commit);
        }

        tb_bind_label(c, cf_num_f64_commit);
        {
            a64_fcvtzs_xd32(c, A64_X12, A64_D0);
            a64_scvtf_dx32(c, A64_D1, A64_X12);
            a64_fmov_xd(c, A64_X13, A64_D1);
            a64_cmp_rr(c, 1, A64_X13, A64_X0);
            a64_b_cond_lbl(c, A64_CC_NE, cf_sc_f64_commit);
            a64_mov_rr(c, 0, A64_X0, A64_X12);
            a64_b_lbl(c, cf_sc_commit);
        }

        tb_bind_label(c, cf_h_pow2);
        a64_bti_c(c);
        {
            int32_t p2_chk_f64 = tb_new_label(c), p2_base_ok = tb_new_label(c),
                    p2_f64_exp = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 2);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X13, A64_X9, 24);
            a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, p2_chk_f64);
            a64_ldr32(c, A64_X12, A64_X9, 0);
            a64_cmp_ri(c, 0, A64_X12, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, p2_base_ok);
            a64_b_lbl(c, cf_h_direct_c);
            tb_bind_label(c, p2_chk_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X12, A64_X9, 0);
            a64_mov_ri64(c, A64_X13, 0x4000000000000000ULL);
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            tb_bind_label(c, p2_base_ok);
            a64_ldr32(c, A64_X12, A64_X9, 16);
            a64_cmp_ri(c, 0, A64_X12, 30);
            a64_b_cond_lbl(c, A64_CC_HI, p2_f64_exp);
            a64_mov_ri32(c, A64_X13, 1);
            a64_lslv_rr(c, 0, A64_X0, A64_X13, A64_X12);
            a64_b_lbl(c, cf_sc_commit);
            tb_bind_label(c, p2_f64_exp);
            a64_add_ri(c, 0, A64_X0, A64_X12, 1022);
            a64_cmp_ri(c, 0, A64_X0, 2045);
            a64_b_cond_lbl(c, A64_CC_HI, cf_h_direct_c);
            a64_add_ri(c, 0, A64_X0, A64_X0, 1);
            a64_lsl_ri(c, 1, A64_X0, A64_X0, 52);
            a64_b_lbl(c, cf_sc_f64_commit);
        }

        tb_bind_label(c, cf_sc_f64_commit);
        {
            int32_t sf_free = tb_new_label(c), sf_th_ok = tb_new_label(c);
            int32_t sf_fn_chk = tb_new_label(c);
            int32_t sf_fn1 = tb_new_label(c), sf_fn2 = tb_new_label(c);
            a64_mov_ri64(c, A64_X11, JS_TAG_FLOAT64);
            a64_tbnz_lbl(c, A64_X2, 2, sf_fn_chk);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            tb_bind_label(c, sf_fn_chk);
            a64_tbz_lbl(c, A64_X2, 0, sf_free);
            a64_tbnz_lbl(c, A64_X2, 3, sf_th_ok);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_tbz_lbl(c, A64_X13, 31, sf_th_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sf_th_ok);
            a64_tbnz_lbl(c, A64_X2, 2, sf_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sf_fn1);
            a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, sf_free);
            a64_tbnz_lbl(c, A64_X2, 2, sf_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sf_fn2);
            a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        /* AD4a: Pure-ASM Zero-Frame String.prototype.charCodeAt & String.fromCharCode */
        tb_bind_label(c, cf_h_charcodeat);
        a64_bti_c(c);
        {
            JSString dk_m, dk_s;
            memset(&dk_m, 0, sizeof(dk_m));
            dk_m.kind = 3;
            memset(&dk_s, 0, sizeof(dk_s));
            dk_s.kind = JS_STRING_KIND_SLICE;
            uint32_t kind_mask = 0, kind_slice = 0;
            memcpy(&kind_mask, (const uint8_t *)&dk_m + 4, 4);
            memcpy(&kind_slice, (const uint8_t *)&dk_s + 4, 4);

            int32_t cca_is_m = tb_new_label(c), cca_zero = tb_new_label(c),
                    cca_idx_ok = tb_new_label(c);
            int32_t cca_slice = tb_new_label(c), cca_ptr_ok = tb_new_label(c);
            int32_t cca_wide = tb_new_label(c), cca_oob = tb_new_label(c);

            a64_tbnz_lbl(c, A64_X2, 0, cca_is_m);
            a64_b_lbl(c, cf_h_direct_c);
            int32_t cca_have_str = tb_new_label(c);
            tb_bind_label(c, cca_is_m);
            a64_ldp_jsval(c, A64_X11, A64_X12, A64_X9, -32);
            a64_mov_ri32(c, A64_X13, JS_TAG_STRING);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, cca_have_str);
            a64_mov_ri32(c, A64_X14, JS_TAG_STRING_ROPE);
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldp_jsval(c, A64_X14, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, right));
            a64_cmp_rr(c, 0, A64_X3, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X14, A64_X14, 0);
            a64_cbnz_lbl(c, 0, A64_X14, cf_h_direct_c);
            a64_ldp_jsval(c, A64_X11, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, left));
            a64_cmp_rr(c, 0, A64_X3, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            tb_bind_label(c, cca_have_str);

            a64_cbz_lbl(c, 0, A64_X1, cca_zero);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X13, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 0);
            a64_b_lbl(c, cca_idx_ok);
            tb_bind_label(c, cca_zero);
            a64_movz(c, 0, A64_X12, 0, 0);
            tb_bind_label(c, cca_idx_ok);

            a64_ldr32(c, A64_X13, A64_X11, 4);
            a64_mov_ri32(c, A64_X14, (int32_t)kind_mask);
            a64_and_rr(c, 0, A64_X13, A64_X13, A64_X14);
            a64_cbnz_lbl(c, 0, A64_X13, cca_slice);
            a64_add_ri(c, 1, A64_X14, A64_X11, (int64_t)sizeof(JSString));
            a64_b_lbl(c, cca_ptr_ok);
            tb_bind_label(c, cca_slice);
            a64_mov_ri32(c, A64_X14, (int32_t)kind_slice);
            a64_cmp_rr(c, 0, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X14, A64_X11,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
            a64_ldr32(c, A64_X13, A64_X11,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
            a64_add_ri(c, 1, A64_X14, A64_X14, (int64_t)sizeof(JSString));
            a64_add_rr(c, 1, A64_X14, A64_X14, A64_X13);

            tb_bind_label(c, cca_ptr_ok);
            a64_ldr32(c, A64_X13, A64_X11, 0);
            a64_tbnz_lbl(c, A64_X13, 31, cca_wide);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_HS, cca_oob);
            a64_add_rr(c, 1, A64_X14, A64_X14, A64_X12);
            a64_ldrb(c, A64_X0, A64_X14, 0);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, cca_wide);
            a64_ubfm(c, 0, A64_X13, A64_X13, 0, 30);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_HS, cca_oob);
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 1);
            a64_ldrh(c, A64_X0, A64_X14, 0);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, cca_oob);
            a64_mov_ri64(c, A64_X0, 0x7ff8000000000000ULL);
            a64_b_lbl(c, cf_sc_f64_commit);
        }

        tb_bind_label(c, cf_h_fromcharcode);
        a64_bti_c(c);
        {
            void **lc = tjit_ensure_latin1_chars(jrt);
            int32_t fcc_free = tb_new_label(c), fcc_th_ok = tb_new_label(c);
            int32_t fcc_fn1 = tb_new_label(c), fcc_fn2 = tb_new_label(c);
            if (!lc) {
                a64_b_lbl(c, cf_h_direct_c);
            } else {
                a64_cmp_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr32(c, A64_X12, A64_X9, 8);
                a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
                a64_ldrh(c, A64_X12, A64_X9, 0);
                a64_cmp_ri(c, 0, A64_X12, 255);
                a64_b_cond_lbl(c, A64_CC_HI, cf_h_direct_c);
                a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)lc);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_cbz_lbl(c, 1, A64_X0, cf_h_direct_c);

                a64_mov_ri64(c, A64_X11, JS_TAG_STRING);
                {
                    int32_t fcc_fn_chk = tb_new_label(c);
                    a64_tbnz_lbl(c, A64_X2, 2, fcc_fn_chk);
                    a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X14, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
                    tb_bind_label(c, fcc_fn_chk);
                }
                a64_tbz_lbl(c, A64_X2, 0, fcc_free);
                a64_tbnz_lbl(c, A64_X2, 3, fcc_th_ok);
                a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
                a64_tbz_lbl(c, A64_X13, 31, fcc_th_ok);
                a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X14, 1);
                a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
                a64_cmp_rr(c, 1, A64_X12, A64_X10);
                a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, fcc_th_ok);
                a64_ldr32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_tbnz_lbl(c, A64_X2, 2, fcc_fn1);
                a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, fcc_fn1);
                a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_ret(c);

                tb_bind_label(c, fcc_free);
                a64_ldr32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_tbnz_lbl(c, A64_X2, 2, fcc_fn2);
                a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, fcc_fn2);
                a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -16);
                a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_ret(c);
            }
        }

        /* AK2c: Pure-ASM Zero-Frame String.prototype.charAt & 1-char Latin-1 indexOf / includes */
        tb_bind_label(c, cf_h_charat);
        a64_bti_c(c);
        {
            void **lc = tjit_ensure_latin1_chars(jrt);
            JSString dk_m, dk_s;
            memset(&dk_m, 0, sizeof(dk_m));
            dk_m.kind = 3;
            memset(&dk_s, 0, sizeof(dk_s));
            dk_s.kind = JS_STRING_KIND_SLICE;
            uint32_t kind_mask = 0, kind_slice = 0;
            memcpy(&kind_mask, (const uint8_t *)&dk_m + 4, 4);
            memcpy(&kind_slice, (const uint8_t *)&dk_s + 4, 4);
            if (!lc) {
                a64_b_lbl(c, cf_h_direct_c);
            } else {
                int32_t ca_m_ok = tb_new_label(c), ca_zero = tb_new_label(c),
                        ca_idx = tb_new_label(c);
                int32_t ca_slice = tb_new_label(c), ca_ptr_ok = tb_new_label(c);
                int32_t ca_oob = tb_new_label(c), ca_have = tb_new_label(c);
                int32_t ca_th_ok = tb_new_label(c), ca_fn_ok = tb_new_label(c),
                        ca_bail = tb_new_label(c);
                a64_tbnz_lbl(c, A64_X2, 0, ca_m_ok);
                a64_b_lbl(c, cf_h_direct_c);
                tb_bind_label(c, ca_m_ok);
                int32_t ca_have_str = tb_new_label(c);
                a64_ldp_jsval(c, A64_X11, A64_X13, A64_X9, -32);
                a64_cmn_ri(c, 0, A64_X13, 7); /* JS_TAG_STRING == -7 */
                a64_b_cond_lbl(c, A64_CC_EQ, ca_have_str);
                a64_mov_ri32(c, A64_X14, JS_TAG_STRING_ROPE);
                a64_cmp_rr(c, 0, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldp_jsval(c, A64_X14, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, right));
                a64_cmn_ri(c, 0, A64_X3, 7);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr32(c, A64_X14, A64_X14, 0);
                a64_cbnz_lbl(c, 0, A64_X14, cf_h_direct_c);
                a64_ldp_jsval(c, A64_X11, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, left));
                a64_cmn_ri(c, 0, A64_X3, 7);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                tb_bind_label(c, ca_have_str);
                a64_cbz_lbl(c, 0, A64_X1, ca_zero);
                a64_cmp_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr32(c, A64_X13, A64_X9, 8);
                a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
                a64_ldr32(c, A64_X12, A64_X9, 0);
                a64_b_lbl(c, ca_idx);
                tb_bind_label(c, ca_zero);
                a64_movz(c, 0, A64_X12, 0, 0);
                tb_bind_label(c, ca_idx);

                a64_ldr32(c, A64_X13, A64_X11, 0);
                a64_tbnz_lbl(c, A64_X13, 31, ca_bail);
                a64_ldr32(c, A64_X14, A64_X11, 4);
                a64_mov_ri32(c, A64_IP0, (int32_t)kind_mask);
                a64_and_rr(c, 0, A64_X14, A64_X14, A64_IP0);
                a64_cbnz_lbl(c, 0, A64_X14, ca_slice);
                a64_add_ri(c, 1, A64_X14, A64_X11, (int64_t)sizeof(JSString));
                a64_b_lbl(c, ca_ptr_ok);
                tb_bind_label(c, ca_slice);
                a64_mov_ri32(c, A64_IP0, (int32_t)kind_slice);
                a64_cmp_rr(c, 0, A64_X14, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr64(c, A64_X14, A64_X11,
                          (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
                a64_ldr32(c, A64_IP0, A64_X11,
                          (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
                a64_add_ri(c, 1, A64_X14, A64_X14, (int64_t)sizeof(JSString));
                a64_add_rr(c, 1, A64_X14, A64_X14, A64_IP0);

                tb_bind_label(c, ca_ptr_ok);
                a64_cmp_rr(c, 0, A64_X12, A64_X13);
                a64_b_cond_lbl(c, A64_CC_HS, ca_oob);
                a64_add_rr(c, 1, A64_X14, A64_X14, A64_X12);
                a64_ldrb(c, A64_X12, A64_X14, 0);
                a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)lc);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_cbz_lbl(c, 1, A64_X0, cf_h_direct_c);
                a64_b_lbl(c, ca_have);

                tb_bind_label(c, ca_oob);
                a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(JSRuntime, atom_array));
                a64_ldr64(c, A64_X0, A64_X13, (int64_t)(JS_ATOM_empty_string * sizeof(void *)));
                a64_cbz_lbl(c, 1, A64_X0, cf_h_direct_c);

                tb_bind_label(c, ca_have);
                a64_tbnz_lbl(c, A64_X2, 3, ca_th_ok);
                a64_ldr64(c, A64_X11, A64_X9, -32);
                a64_ldr32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X14, 1);
                a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, ca_th_ok);
                a64_ldr32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_tbnz_lbl(c, A64_X2, 2, ca_fn_ok);
                a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, ca_fn_ok);
                a64_mov_ri64(c, A64_X13, JS_TAG_STRING);
                a64_stp_jsval(c, A64_X0, A64_X13, A64_X9, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_ret(c);

                tb_bind_label(c, ca_bail);
                a64_b_lbl(c, cf_h_direct_c);
            }
        }

        /* 1b) Pure-ASM Array.isArray(x) */
        tb_bind_label(c, cf_h_is_array);
        a64_bti_c(c);
        {
            int32_t ia_not_obj = tb_new_label(c), ia_arg_noref = tb_new_label(c);
            int32_t ia_arg_ok = tb_new_label(c);
            int32_t ia_free = tb_new_label(c), ia_th_ok = tb_new_label(c);
            int32_t ia_fn_chk = tb_new_label(c);
            int32_t ia_fn1 = tb_new_label(c), ia_fn2 = tb_new_label(c);
            int32_t ia_dec_arg1 = tb_new_label(c), ia_dec_arg2 = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, 0);
            a64_cmn_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_NE, ia_not_obj);
            a64_ldrh(c, A64_X14, A64_X12, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X14, JS_CLASS_PROXY);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_cmp_ri(c, 0, A64_X14, JS_CLASS_ARRAY);
            a64_cset(c, 0, A64_X0, A64_CC_EQ);
            a64_tbnz_lbl(c, A64_X2, 1, ia_arg_noref);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_mov_rr(c, 1, A64_X11, A64_X12);
            a64_b_lbl(c, ia_arg_ok);

            tb_bind_label(c, ia_not_obj);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_tbnz_lbl(c, A64_X2, 1, ia_arg_noref);
            a64_tbz_lbl(c, A64_X13, 31, ia_arg_noref);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_mov_rr(c, 1, A64_X11, A64_X12);
            a64_b_lbl(c, ia_arg_ok);

            tb_bind_label(c, ia_arg_noref);
            a64_movz(c, 1, A64_X11, 0, 0);

            /* All bailouts happen BEFORE any ref_count decrement (X11 = owned arg0 ptr or 0). */
            tb_bind_label(c, ia_arg_ok);
            a64_mov_ri32(c, A64_X13, JS_TAG_BOOL);
            a64_tbnz_lbl(c, A64_X2, 2, ia_fn_chk);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            tb_bind_label(c, ia_fn_chk);
            a64_tbz_lbl(c, A64_X2, 0, ia_free);
            a64_tbnz_lbl(c, A64_X2, 3, ia_th_ok);
            a64_ldp_jsval(c, A64_X12, A64_X14, A64_X9, -32);
            a64_tbz_lbl(c, A64_X14, 31, ia_th_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_th_ok);
            a64_cbz_lbl(c, 1, A64_X11, ia_dec_arg1);
            a64_ldr32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_dec_arg1);
            a64_tbnz_lbl(c, A64_X2, 2, ia_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_fn1);
            a64_stp_jsval(c, A64_X0, A64_X13, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, ia_free);
            a64_cbz_lbl(c, 1, A64_X11, ia_dec_arg2);
            a64_ldr32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_dec_arg2);
            a64_tbnz_lbl(c, A64_X2, 2, ia_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_fn2);
            a64_stp_jsval(c, A64_X0, A64_X13, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            /* AE4b: Pure-ASM Zero-Frame Number.isInteger / Number.isFinite / Number.isNaN */
            tb_bind_label(c, cf_h_num_pred);
            a64_bti_c(c);
            {
                int32_t np_f64 = tb_new_label(c), np_chk_fin = tb_new_label(c);
                int32_t np_chk_nan = tb_new_label(c), np_int_false = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, 0);
                a64_ldr64(c, A64_X14, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
                a64_cbnz_lbl(c, 0, A64_X13, np_f64);
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)js_number_isNaN);
                a64_cmp_rr(c, 1, A64_X14, A64_IP0);
                a64_cset(c, 0, A64_X0, A64_CC_NE);
                a64_b_lbl(c, ia_arg_noref);

                tb_bind_label(c, np_f64);
                a64_cmp_ri(c, 0, A64_X13, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, ia_not_obj);
                a64_lsl_ri(c, 1, A64_IP1, A64_X12, 1);
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)js_number_isInteger);
                a64_cmp_rr(c, 1, A64_X14, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_NE, np_chk_fin);
                a64_mov_ri64(c, A64_IP0, 0xFFE0000000000000ULL);
                a64_cmp_rr(c, 1, A64_IP1, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_HS, np_int_false);
                a64_fmov_dx(c, A64_D0, A64_X12);
                a64_frintz_d(c, A64_D1, A64_D0);
                a64_fcmp_dd(c, A64_D0, A64_D1);
                a64_cset(c, 0, A64_X0, A64_CC_EQ);
                a64_b_lbl(c, ia_arg_noref);
                tb_bind_label(c, np_int_false);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_b_lbl(c, ia_arg_noref);

                tb_bind_label(c, np_chk_fin);
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)js_number_isFinite);
                a64_cmp_rr(c, 1, A64_X14, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_NE, np_chk_nan);
                a64_mov_ri64(c, A64_IP0, 0xFFE0000000000000ULL);
                a64_cmp_rr(c, 1, A64_IP1, A64_IP0);
                a64_cset(c, 0, A64_X0, A64_CC_LO);
                a64_b_lbl(c, ia_arg_noref);

                tb_bind_label(c, np_chk_nan);
                a64_mov_ri64(c, A64_IP0, 0xFFE0000000000000ULL);
                a64_cmp_rr(c, 1, A64_IP1, A64_IP0);
                a64_cset(c, 0, A64_X0, A64_CC_HI);
                a64_b_lbl(c, ia_arg_noref);
            }
        }

        /* 2) Borrow-Aware Pure-ASM Array.prototype.pop() & Array.prototype.push(...items) */
        tb_bind_label(c, cf_h_pop);
        a64_bti_c(c);
        {
            int32_t pop_empty = tb_new_label(c), pop_th_ok = tb_new_label(c);
            int32_t pop_fn1 = tb_new_label(c), pop_th1 = tb_new_label(c);
            int32_t pop_fn2 = tb_new_label(c), pop_th2 = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, slow_lbl);
            a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
            a64_ldrh(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
            a64_ldp_jsval(c, A64_X8, A64_X12, A64_X9, -32);
            a64_cmn_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_tbnz_lbl(c, A64_X2, 3, pop_th_ok);
            a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, pop_th_ok);
            a64_ldrh(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X12, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_fast_arr_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_fast_arr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_ext_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_ext_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 2);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, hash_table));
            a64_mov_ri32(c, A64_X14, (int32_t)wr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(JSProperty, u.value) + 8);
            a64_cbnz_lbl(c, 0, A64_X14, slow_lbl);
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(JSProperty, u.value));
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_cbz_lbl(c, 0, A64_X12, pop_empty);

            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_str32(c, A64_X12, A64_X13, (int64_t)offsetof(JSProperty, u.value));
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X14, 0);
            a64_tbnz_lbl(c, A64_X2, 2, pop_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_fn1);
            a64_tbnz_lbl(c, A64_X2, 3, pop_th1);
            a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_th1);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, pop_empty);
            a64_tbnz_lbl(c, A64_X2, 2, pop_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_fn2);
            a64_tbnz_lbl(c, A64_X2, 3, pop_th2);
            a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_th2);
            a64_mov_ri32(c, A64_X13, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        tb_bind_label(c, cf_h_push);
        a64_bti_c(c);
        {
            int32_t push_th_ok = tb_new_label(c);
            int32_t push_loop_own = tb_new_label(c), push_loop_bor = tb_new_label(c);
            int32_t push_bor_nx = tb_new_label(c), push_done = tb_new_label(c);
            int32_t push_fn_ok = tb_new_label(c), push_th_done = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, slow_lbl);
            a64_ldrb(c, A64_X12, A64_TJIT_CTX, (int64_t)bfl->ctx_sap_off);
            a64_mov_ri32(c, A64_X13, bfl->ctx_sap_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_cmp_ri(c, 0, A64_X1, 8);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_ldrh(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
            a64_ldp_jsval(c, A64_X8, A64_X12, A64_X9, -32);
            a64_cmn_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_tbnz_lbl(c, A64_X2, 3, push_th_ok);
            a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, push_th_ok);
            a64_ldrh(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X12, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_fast_arr_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_fast_arr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_ext_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_ext_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 2);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, hash_table));
            a64_mov_ri32(c, A64_X14, (int32_t)wr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            int32_t push_grow_lbl = tb_new_label(c), push_cap_ok = tb_new_label(c);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_mov_ri32(c, A64_X14, 0x7FFFFFF0);
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSProperty, u.value) + 8);
            a64_cbnz_lbl(c, 0, A64_X14, slow_lbl);
            a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSProperty, u.value));
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_add_rr(c, 0, A64_X13, A64_X12, A64_X1);
            a64_ldr32(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u1.size));
            a64_cmp_rr(c, 0, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, push_grow_lbl);
            a64_b_lbl(c, push_cap_ok);

            /* Cold zero-frame capacity expansion via tjit_fast_grow_array_no_gc (16B-aligned SP-=80) */
            tb_bind_label(c, push_grow_lbl);
            a64_sub_ri(c, 1, A64_SP, A64_SP, 80);
            a64_stp64(c, A64_X30, A64_X8, A64_SP, 0);
            a64_stp64(c, A64_X9, A64_X10, A64_SP, 16);
            a64_stp64(c, A64_X1, A64_X2, A64_SP, 32);
            a64_stp64(c, A64_X3, A64_X4, A64_SP, 48);
            a64_stp64(c, A64_X12, A64_X13, A64_SP, 64);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X8);
            a64_mov_rr(c, 0, A64_X2, A64_X13);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_fast_grow_array_no_gc);
            a64_mov_rr(c, 0, A64_X14, A64_X0);
            a64_ldp64(c, A64_X30, A64_X8, A64_SP, 0);
            a64_ldp64(c, A64_X9, A64_X10, A64_SP, 16);
            a64_ldp64(c, A64_X1, A64_X2, A64_SP, 32);
            a64_ldp64(c, A64_X3, A64_X4, A64_SP, 48);
            a64_ldp64(c, A64_X12, A64_X13, A64_SP, 64);
            a64_add_ri(c, 1, A64_SP, A64_SP, 80);
            a64_cbnz_lbl(c, 0, A64_X14, slow_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            tb_bind_label(c, push_cap_ok);

            /* X12 = old_count, X13 = new_count */
            a64_str32(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_str32(c, A64_X13, A64_X15, (int64_t)offsetof(JSProperty, u.value));
            a64_cbz_lbl(c, 0, A64_X1, push_done);
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
            a64_mov_rr(c, 1, A64_X15, A64_X9);
            a64_mov_rr(c, 0, A64_X11, A64_X1);
            a64_tbnz_lbl(c, A64_X2, 1, push_loop_bor);

            tb_bind_label(c, push_loop_own);
            a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
            a64_stp_jsval(c, A64_X6, A64_X7, A64_X14, 0);
            a64_add_ri(c, 1, A64_X15, A64_X15, 16);
            a64_add_ri(c, 1, A64_X14, A64_X14, 16);
            a64_subs_ri32(c, A64_X11, A64_X11, 1);
            a64_b_cond_lbl(c, A64_CC_NE, push_loop_own);
            a64_b_lbl(c, push_done);

            tb_bind_label(c, push_loop_bor);
            a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
            a64_tbz_lbl(c, A64_X7, 31, push_bor_nx);
            a64_ldr32(c, A64_X12, A64_X6, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X6, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, push_bor_nx);
            a64_stp_jsval(c, A64_X6, A64_X7, A64_X14, 0);
            a64_add_ri(c, 1, A64_X15, A64_X15, 16);
            a64_add_ri(c, 1, A64_X14, A64_X14, 16);
            a64_subs_ri32(c, A64_X11, A64_X11, 1);
            a64_b_cond_lbl(c, A64_CC_NE, push_loop_bor);

            tb_bind_label(c, push_done);
            a64_tbnz_lbl(c, A64_X2, 2, push_fn_ok);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, push_fn_ok);
            a64_tbnz_lbl(c, A64_X2, 3, push_th_done);
            a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, push_th_done);
            a64_stp_jsval(c, A64_X13, A64_XZR, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        tb_bind_label(c, try_bound_lbl);
        {
            int32_t try_gen_fn_lbl = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BOUND_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, try_gen_fn_lbl);
            a64_emit_materialize_borrowed_asm(c, 0);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_asm_bound_call);
            a64_b_lbl(c, cf_h_direct_c);

            tb_bind_label(c, try_gen_fn_lbl);
            a64_cmp_ri(c, 0, A64_X7, JS_CLASS_GENERATOR_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_emit_materialize_borrowed_asm(c, 0);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_asm_gen_fn_call);
            a64_b_lbl(c, cf_h_direct_c);
        }

        /* 4) Pure-ASM AAPCS64 JS_CFUNC_generic + Reentrant & Direct Per-Family C Leaf Trampolines */
        {
            const int64_t c_sf_sz = (int64_t)((sizeof(JSStackFrame) + 15u) & ~(size_t)15u);
            const int64_t off_csf = 16;
            const int64_t off_argc = off_csf + c_sf_sz;
            const int64_t off_ism = off_argc + 4;
            const int64_t off_argv = off_argc + 8;
            const int64_t off_fn = off_argc + 16;
            const int64_t off_prev = off_argc + 24;
            const int64_t off_ret = off_argc + 32;
            const int64_t frame_sz = off_ret + 16; /* 16B aligned */
            const TJitBitfieldLayout *bf_g = tjit_bf_layout();
            const uint64_t free_vals_fn = a64_free_vals_fn_addr(jrt);

            int32_t gcf_stk_ok = tb_new_label(c), gcf_have_sf = tb_new_label(c);
            int32_t gcf_slow_sf = tb_new_label(c);
            int32_t gcf_strict0 = tb_new_label(c), gcf_strict_done = tb_new_label(c);
            int32_t gcf_meth_this = tb_new_label(c), gcf_do_call = tb_new_label(c);
            int32_t gcf_exc = tb_new_label(c), gcf_gen_commit = tb_new_label(c);
            int32_t gcf_free_fn0 = tb_new_label(c);
            int32_t gcf_args_done = tb_new_label(c);
            int32_t gcf_fn_rc1 = tb_new_label(c), gcf_fn_done = tb_new_label(c);
            int32_t gcf_store_m0 = tb_new_label(c);

            tb_bind_label(c, cf_h_generic_c);
            a64_bti_c(c);
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_reentrant_c);
            a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)js_function_call);
            a64_cmp_rr(c, 1, A64_X11, A64_X12);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_reentrant_c);
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.length));
            a64_cmp_rr(c, 0, A64_X1, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, cf_h_reentrant_c);
            a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_reentrant_c);
            a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, stack_limit));
            a64_cbz_lbl(c, 1, A64_X12, gcf_stk_ok);
            a64_sub_ri(c, 1, A64_X14, A64_SP, 512);
            a64_cmp_rr(c, 1, A64_X14, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, cf_h_reentrant_c);
            tb_bind_label(c, gcf_stk_ok);

            /* Ensure caller sf is linked (inline root-leaf init or 1-shot lazy_init_leaf_sf) */
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbnz_lbl(c, 1, A64_X12, gcf_have_sf);
            a64_ldr64(c, A64_X14, A64_TJIT_ST, 184);
            a64_cbnz_lbl(c, 1, A64_X14, gcf_slow_sf);
            a64_ldr64(c, A64_X14, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
            a64_cmp_rr(c, 1, A64_X14, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, gcf_slow_sf);
            a64_ldr32(c, A64_X14, A64_TJIT_ST, (int64_t)offsetof(TJitState, new_target) + 8);
            a64_cmp_ri(c, 0, A64_X14, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_NE, gcf_slow_sf);
            a64_ldr64(c, A64_X14, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
            a64_ldrh(c, A64_X12, A64_X14, (int64_t)offsetof(JSFunctionBytecode, var_ref_count));
            a64_cbnz_lbl(c, 0, A64_X12, gcf_slow_sf);
#ifdef QJS_DEBUGGER
            a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_cbz_lbl(c, 1, A64_X12, gcf_slow_sf);
            a64_ldr32(c, A64_X12, A64_X12, (int64_t)offsetof(TJitCode, flags));
            a64_tbnz_lbl(c, A64_X12, 22, gcf_slow_sf); /* TJIT_FLAG_ELIDED_ARGS == 1<<22 */
#endif

            /* Inline root leaf sf init at X12 = st - sizeof(JSStackFrame) (X13 = rt, X14 = b) */
            a64_sub_ri(c, 1, A64_X12, A64_TJIT_ST, (int64_t)sizeof(JSStackFrame));
            a64_ldr64(c, A64_X8, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
            a64_str64(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
            a64_ldp_jsval(c, A64_X7, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, func_obj));
            a64_stp_jsval(c, A64_X7, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, cur_func));
            a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
            a64_str64(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, arg_buf));
            a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
            a64_str64(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, var_buf));
            a64_str64(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
            a64_strh(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, var_ref_count));
            a64_str64(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, cur_sp));
            a64_str64(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, cur_gc_obj));
            a64_strb(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, is_constructor));
            a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
            a64_strh(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, arg_count));
            a64_ldrb(c, A64_X8, A64_X14, (int64_t)bf_g->fb_strict_off);
            a64_mov_ri32(c, A64_X7, (int32_t)bf_g->fb_strict_mask);
            a64_tst_rr(c, 0, A64_X8, A64_X7);
            a64_b_cond_lbl(c, A64_CC_EQ, gcf_strict0);
            a64_mov_ri32(c, A64_X8, 1);
            a64_strb(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, is_strict_mode));
            a64_b_lbl(c, gcf_strict_done);
            tb_bind_label(c, gcf_strict0);
            a64_strb(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, is_strict_mode));
            tb_bind_label(c, gcf_strict_done);
            a64_str64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
            a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_b_lbl(c, gcf_have_sf);

            tb_bind_label(c, gcf_slow_sf);
            a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -64);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_str32(c, A64_X1, A64_SP, 16);
            a64_str32(c, A64_X2, A64_SP, 20);
            a64_stp64(c, A64_X5, A64_X9, A64_SP, 24);
            a64_stp64(c, A64_X10, A64_X11, A64_SP, 40);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
            a64_ldr32(c, A64_X1, A64_SP, 16);
            a64_ldr32(c, A64_X2, A64_SP, 20);
            a64_ldp64(c, A64_X5, A64_X9, A64_SP, 24);
            a64_ldp64(c, A64_X10, A64_X11, A64_SP, 40);
            a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 64);
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));

            tb_bind_label(c, gcf_have_sf);
            a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
            a64_add_ri(c, 1, A64_X13, A64_X5, 1);
            a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));

            a64_emit_materialize_borrowed_asm(c, 1);
            a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

            a64_sub_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_str32(c, A64_X1, A64_SP, off_argc);
            a64_str32(c, A64_X2, A64_SP, off_ism);
            a64_str64(c, A64_X9, A64_SP, off_argv);
            a64_str64(c, A64_X10, A64_SP, off_fn);

            /* Initialize & link c_sf at [SP + off_csf .. off_csf + c_sf_sz - 1] */
            a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
            a64_str64(c, A64_X12, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, prev_frame));
            a64_str64(c, A64_X12, A64_SP, off_prev);
            a64_mov_ri64(c, A64_X14, JS_TAG_OBJECT);
            a64_stp_jsval(c, A64_X10, A64_X14, A64_SP,
                          off_csf + (int64_t)offsetof(JSStackFrame, cur_func));
            a64_str64(c, A64_X9, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, arg_buf));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, var_buf));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, var_refs));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, cur_pc));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, cur_sp));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, cur_gc_obj));
            a64_strh(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, var_ref_count));
            a64_strh(c, A64_X1, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, arg_count));
            a64_mov_ri32(c, A64_X12, 1);
            a64_strb(c, A64_X12, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, is_strict_mode));
            a64_strb(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, is_constructor));
            a64_add_ri(c, 1, A64_X12, A64_SP, off_csf);
            a64_str64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));

            /* Invoke fn->u.cfunc.c_function.generic(ctx, this_val, argc, argv) directly! */
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 0, A64_X3, A64_X1);
            a64_mov_rr(c, 1, A64_X4, A64_X9);
            a64_tbnz_lbl(c, A64_X2, 0, gcf_meth_this);
            a64_movz(c, 1, A64_X1, 0, 0);
            a64_mov_ri64(c, A64_X2, JS_TAG_UNDEFINED);
            a64_b_lbl(c, gcf_do_call);
            tb_bind_label(c, gcf_meth_this);
            a64_ldp_jsval(c, A64_X1, A64_X2, A64_X9, -32);
            tb_bind_label(c, gcf_do_call);
            a64_blr(c, A64_X11);

            /* Unlink c_sf immediately (preserve X0:X1 return JSValue!) */
            a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_SP, off_prev);
            a64_str64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));

            a64_cmp_ri(c, 0, A64_X1, JS_TAG_EXCEPTION);
            a64_b_cond_lbl(c, A64_CC_EQ, gcf_exc);

            a64_ldr64(c, A64_X9, A64_SP, off_argv);
            a64_ldr64(c, A64_X10, A64_SP, off_fn);
            a64_ldr32(c, A64_X12, A64_SP, off_argc);
            a64_ldr32(c, A64_X13, A64_SP, off_ism);
            a64_orr_rr(c, 0, A64_X14, A64_X12, A64_X13);
            a64_cbnz_lbl(c, 0, A64_X14, gcf_gen_commit);

            /* Zero-arg non-method fast commit */
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, gcf_free_fn0);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, gcf_free_fn0);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X10);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
            a64_ldr64(c, A64_TJIT_SP, A64_SP, off_argv);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            /* General commit (argc > 0 or is_method): save return JSValue at [SP + off_ret] */
            tb_bind_label(c, gcf_gen_commit);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_SP, off_ret);
            a64_cbz_lbl(c, 0, A64_X12, gcf_args_done);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X9);
            a64_mov_rr(c, 0, A64_X2, A64_X12);
            a64_call_abs(c, free_vals_fn);
            a64_ldr64(c, A64_X9, A64_SP, off_argv);
            a64_ldr64(c, A64_X10, A64_SP, off_fn);

            tb_bind_label(c, gcf_args_done);
            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, gcf_fn_rc1);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_b_lbl(c, gcf_fn_done);

            tb_bind_label(c, gcf_fn_rc1);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X10);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
            a64_ldr64(c, A64_X9, A64_SP, off_argv);

            tb_bind_label(c, gcf_fn_done);
            a64_ldr32(c, A64_X13, A64_SP, off_ism);
            a64_tbz_lbl(c, A64_X13, 0, gcf_store_m0);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_sub_ri(c, 1, A64_X1, A64_X9, 32);
            a64_mov_ri32(c, A64_X2, 1);
            a64_call_abs(c, free_vals_fn);
            a64_ldr64(c, A64_X9, A64_SP, off_argv);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, off_ret);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, gcf_store_m0);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, off_ret);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, gcf_exc);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_capture_backtrace_if_needed);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_mov_ri32(c, A64_X0, 1);
            a64_ret(c);
        }

        /* Pure-ASM Zero-Frame Function.prototype.call(thisArg, ...args) Peeling Lane (AArch64) */
        tb_bind_label(c, cf_h_fncall);
        a64_bti_c(c);
        {
            int32_t fnc_fb = tb_new_label(c), fnc_this_ok = tb_new_label(c);
            int32_t fnc_rc_ok = tb_new_label(c), fnc_under = tb_new_label(c);
            int32_t fnc_ge_bor = tb_new_label(c), fnc_un_fast = tb_new_label(c);
            int32_t fnc_un_bmat = tb_new_label(c), fnc_do_call = tb_new_label(c);
            int32_t fnc_post = tb_new_label(c), fnc_exc = tb_new_label(c);

#ifdef QJS_DEBUGGER
            {
                int32_t fnc_dok = tb_new_label(c);
                a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
                a64_cbz_lbl(c, 1, A64_X12, fnc_dok);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
                a64_cbnz_lbl(c, 1, A64_X13, fnc_fb);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
                a64_cbz_lbl(c, 1, A64_X13, fnc_dok);
                a64_ldrb(c, A64_X13, A64_X12,
                         (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
                a64_cbnz_lbl(c, 0, A64_X13, fnc_fb);
                tb_bind_label(c, fnc_dok);
            }
#endif
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_tbz_lbl(c, A64_X2, 0, fnc_fb);
            a64_cbz_lbl(c, 0, A64_X1, fnc_fb);
            a64_ldp_jsval(c, A64_X6, A64_X12, A64_X9, -32);
            a64_cmn_ri(c, 0, A64_X12, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_ldrh(c, A64_X12, A64_X6, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X12, JS_CLASS_BYTECODE_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_ldr64(c, A64_X11, A64_X6, (int64_t)offsetof(JSObject, u.func.function_bytecode));
            a64_cbz_lbl(c, 1, A64_X11, fnc_fb);
            a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
            a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_cbz_lbl(c, 1, A64_X8, fnc_fb);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
            a64_cbnz_lbl(c, 0, A64_X12, fnc_fb);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_mov_ri32(c, A64_X13, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
            a64_and_rr(c, 0, A64_X14, A64_X12, A64_X13);
            a64_cmp_ri(c, 0, A64_X14, TJIT_FLAG_FAST_CALL);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);

            a64_ldr32(c, A64_X13, A64_X9, 8);
            a64_cmn_ri(c, 0, A64_X13, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_EQ, fnc_this_ok);
            a64_tbz_lbl(c, A64_X12, 6, fnc_this_ok); /* TJIT_FLAG_USES_THIS == 64 */
            a64_ldrb(c, A64_X13, A64_X11, (int64_t)bfl->fb_strict_off);
            a64_mov_ri32(c, A64_X14, (int32_t)bfl->fb_strict_mask);
            a64_tst_rr(c, 0, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_EQ, fnc_fb);
            tb_bind_label(c, fnc_this_ok);

            a64_tbnz_lbl(c, A64_X2, 2, fnc_rc_ok);
            a64_ldr32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_LE, fnc_fb);
            a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
            a64_str32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, fnc_rc_ok);

            a64_mov_rr(c, 1, A64_X10, A64_X6);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, 0);
            a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X9, -16);
            a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
            a64_stp_jsval(c, A64_X10, A64_X13, A64_X9, 0);
            a64_add_ri(c, 1, A64_X9, A64_X9, 16);
            a64_sub_ri(c, 0, A64_X1, A64_X1, 1);

            a64_mov_ri32(c, A64_X13, 2);
            a64_and_rr(c, 0, A64_X13, A64_X2, A64_X13);
            a64_lsl_ri(c, 0, A64_X14, A64_X13, 2);
            a64_orr_rr(c, 0, A64_X13, A64_X13, A64_X14);
            a64_mov_ri32(c, A64_X14, 8);
            a64_and_rr(c, 0, A64_X14, A64_X2, A64_X14);
            a64_lsr_ri(c, 0, A64_X14, A64_X14, 1);
            a64_orr_rr(c, 0, A64_X2, A64_X13, A64_X14);
            a64_mov_ri32(c, A64_X13, 1);
            a64_orr_rr(c, 0, A64_X2, A64_X2, A64_X13);

            a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -32);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_str64(c, A64_TJIT_SP, A64_SP, 16);

            a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
            a64_cmp_rr(c, 0, A64_X1, A64_X13);
            a64_b_cond_lbl(c, A64_CC_LO, fnc_under);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_HI, fnc_ge_bor);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_entry));
            a64_b_lbl(c, fnc_do_call);
            tb_bind_label(c, fnc_ge_bor);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_borrow_entry));
            a64_b_lbl(c, fnc_do_call);

            tb_bind_label(c, fnc_under);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LS, fnc_un_fast);
            a64_tbz_lbl(c, A64_X12, 20, fnc_un_bmat); /* TJIT_FLAG_BORROW_DCS == 1<<20 */
            tb_bind_label(c, fnc_un_fast);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, fast_call_entry));
            a64_b_lbl(c, fnc_do_call);

            tb_bind_label(c, fnc_un_bmat);
            a64_bl_lbl(c, dcs_bmat_lbl);
            a64_b_lbl(c, fnc_post);

            tb_bind_label(c, fnc_do_call);
            a64_blr(c, A64_X15);

            tb_bind_label(c, fnc_post);
            a64_cbnz_lbl(c, 0, A64_X0, fnc_exc);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
            a64_ret(c);

            tb_bind_label(c, fnc_exc);
            a64_ldr64(c, A64_TJIT_SP, A64_SP, 16);
            a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
            a64_ret(c);

            tb_bind_label(c, fnc_fb);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
        }

        tb_bind_label(c, cf_h_reentrant_c);
        a64_bti_c(c);
        a64_mov_rr(c, 1, A64_X8, A64_X15);
        a64_emit_materialize_borrowed_asm(c, 1);
        a64_mov_rr(c, 1, A64_X15, A64_X8);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);

        tb_bind_label(c, cf_h_direct_c);
        a64_bti_c(c);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -48);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str32(c, A64_X2, A64_SP, 20);
        a64_stp64(c, A64_X5, A64_X9, A64_SP, 24);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_mov_rr(c, 0, A64_X3, A64_X2);
        a64_mov_rr(c, 0, A64_X2, A64_X1);
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_blr(c, A64_X15);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr32(c, A64_X2, A64_SP, 20);
        a64_ldp64(c, A64_X5, A64_X9, A64_SP, 24);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 48);

        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
        a64_b_cond_lbl(c, A64_CC_GT, cf_exc_lbl);
        a64_tbz_lbl(c, A64_X2, 0, cf_m0_lbl);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
        a64_ret(c);

        tb_bind_label(c, cf_m0_lbl);
        a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
        a64_ret(c);

        tb_bind_label(c, cf_exc_lbl);
        a64_mov_ri32(c, A64_X0, 1);
        a64_ret(c);
    }

    tb_bind_label(c, slow_lbl);
    a64_bti_c(c);
    a64_emit_materialize_borrowed_asm(c, 0);
    {
        int32_t sf_ok_lbl = tb_new_label(c);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -32);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbnz_lbl(c, 1, A64_X12, sf_ok_lbl);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str32(c, A64_X2, A64_SP, 20);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr32(c, A64_X2, A64_SP, 20);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_ldr64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        tb_bind_label(c, sf_ok_lbl);
        a64_add_ri(c, 1, A64_X13, A64_X5, 1);
        a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_slow_call);
        a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
        a64_ret(c);
    }

    {
        int32_t dtr_go = tb_new_label(c);
        int32_t dtr_lane = tb_new_label(c);
        int32_t do_upg = tb_new_label(c);
        tb_bind_label(c, dcs_t2_cd_lbl);
        a64_bti_c(c);
#ifdef QJS_DEBUGGER
        {
            int32_t dtr_dok = tb_new_label(c);
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
            a64_cbz_lbl(c, 1, A64_X12, dtr_dok);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
            a64_cbnz_lbl(c, 1, A64_X13, slow_lbl);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
            a64_cbz_lbl(c, 1, A64_X13, dtr_dok);
            a64_ldrb(c, A64_X13, A64_X12,
                     (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
            a64_cbnz_lbl(c, 0, A64_X13, slow_lbl);
            tb_bind_label(c, dtr_dok);
        }
#endif
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
        a64_cbz_lbl(c, 0, A64_X12, dtr_go);
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
        a64_b_cond_lbl(c, A64_CC_EQ, do_upg);

        tb_bind_label(c, dtr_go);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
        a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_entry_off));
        a64_cbz_lbl(c, 0, A64_X12, dtr_lane);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);

        tb_bind_label(c, dtr_lane);
        {
            int32_t dtr_dcs = tb_new_label(c);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_bkt));
            a64_cbz_lbl(c, 0, A64_X12, dtr_dcs);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)&jrt->folded_prologues[0]);
            a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
            a64_ldr64(c, A64_IP0, A64_X13, 0);
            a64_cbz_lbl(c, 1, A64_IP0, dtr_dcs);
            a64_br(c, A64_IP0);
            tb_bind_label(c, dtr_dcs);
        }
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, dcs_lane_idx));
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)&jrt->dcs_lanes[0]);
        a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
        a64_ldr64(c, A64_X15, A64_X13, 0);
        a64_cbz_lbl(c, 1, A64_X15, slow_lbl);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);

        tb_bind_label(c, do_upg);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -64);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_stp64(c, A64_X1, A64_X2, A64_SP, 16);
        a64_stp64(c, A64_X3, A64_X5, A64_SP, 32);
        a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_mov_rr(c, 1, A64_X0, A64_X10);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
        a64_mov_rr(c, 1, A64_X8, A64_X0);
        a64_ldp64(c, A64_X1, A64_X2, A64_SP, 16);
        a64_ldp64(c, A64_X3, A64_X5, A64_SP, 32);
        a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 64);
        a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
        {
            int32_t b_ok2 = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LS, b_ok2);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_tbnz_lbl(c, A64_X12, 20, b_ok2);
            a64_emit_materialize_borrowed_asm(c, 1);
            tb_bind_label(c, b_ok2);
        }
        a64_b_lbl(c, dtr_go);
    }

    /* Out-of-line Materializer Trampoline when !TJIT_FLAG_BORROW_DCS (zero C calls, zero stack spills) */
    tb_bind_label(c, dcs_bmat_lbl);
    a64_bti_c(c);
    a64_emit_materialize_borrowed_asm(c, 1);
    {
        int32_t bm_use_de = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_entry_off));
        a64_cbnz_lbl(c, 0, A64_X12, bm_use_de);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_bkt));
        a64_cbnz_lbl(c, 0, A64_X12, bm_use_de);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_HS, bm_use_de);
        a64_b_lbl(c, dcs_go_lbl);
        tb_bind_label(c, bm_use_de);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_entry));
        a64_cbz_lbl(c, 1, A64_X15, slow_lbl);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_direct_call_stub");
    if (rx) {
        jrt->direct_call_stub = rx;
        jrt->direct_call_t2_stub = rx;
        jrt->direct_call_borrow_stub = rx;
        jrt->direct_call_borrow_t2_stub = rx;
        jrt->dcs_lanes[0] = rx + buf.labels[lane_tiny_nothis];
        jrt->dcs_lanes[1] = rx + buf.labels[lane_tiny_this];
        jrt->dcs_lanes[2] = rx + buf.labels[lane_compact];
        jrt->dcs_lanes[3] = rx + buf.labels[lane_general];
        jrt->dcs_lanes[4] = rx + buf.labels[lane_fclosure];
        jrt->dcs_lanes[5] = rx + buf.labels[slow_lbl];
        jrt->dcs_lanes[6] = rx + buf.labels[lane_tiny_nr_nothis];
        jrt->dcs_lanes[7] = rx + buf.labels[lane_tiny_nr_this];
        jrt->dcs_t2_cd_tramp = rx + buf.labels[dcs_t2_cd_lbl];
        jrt->dcs_bmat_tramp = rx + buf.labels[dcs_bmat_lbl];
        jrt->dcs_cfunc_fast_entry = rx + buf.labels[do_cfunc_lbl];
        jrt->dcs_cf_generic_c = rx + buf.labels[cf_h_generic_c];
        tjit_populate_dcs_cfunc_tab(
            jrt, rx + buf.labels[cf_h_direct_c], rx + buf.labels[cf_h_reentrant_c],
            rx + buf.labels[cf_h_pop], rx + buf.labels[cf_h_push], rx + buf.labels[cf_h_imul],
            rx + buf.labels[cf_h_clz32], rx + buf.labels[cf_h_minmax],
            rx + buf.labels[cf_h_is_array], rx + buf.labels[cf_h_pow2],
            rx + buf.labels[cf_h_math_i32], rx + buf.labels[cf_h_math_abs],
            rx + buf.labels[cf_h_math_sqrt], rx + buf.labels[cf_h_charcodeat],
            rx + buf.labels[cf_h_fromcharcode], rx + buf.labels[cf_h_num_pred],
            rx + buf.labels[cf_h_charat], rx + buf.labels[cf_h_fncall]);
        for (TJitCode *it = jrt->code_list; it; it = it->next_code)
            tjit_sync_code_call_entries(jrt, it);
    }
    tb_free(&buf);
    return rx;
}

/* Pre-Decoded Lightweight Direct Call Lanes (`jrt->light_call_lanes[0..8]`) */
/* AM1b: Shared Zero-C-Frame Pure-ASM Map/Set OP_for_of_next Stub (AArch64)
 * C ABI compatible signature: (X0 = ctx, X1 = sp_iter, X2 = sp_out) -> W0 = 0 (yielded),
 * tail-branches with LR intact to tjit_for_of_next_map_set_direct on done/tombstone/entries. */
static __maybe_unused __attribute__((hot)) int
tjit_for_of_next_map_set_direct(JSContext *ctx, JSValue *sp_iter, JSValue *sp_out);
static uint8_t *tjit_a64_ensure_light_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->light_call_stub)
        return jrt->light_call_stub;
    if (!tjit_a64_ensure_direct_call_stub(jrt))
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const int32_t TINY_FRAME = 576;
    const int32_t T_STK = 16, T_VAR = 144, T_CST = 368;
    int32_t lc_0 = tb_new_label(c);
    int32_t lc_1 = tb_new_label(c);
    int32_t lc01_comm = tb_new_label(c);
    int32_t lc_slow = tb_new_label(c);
#ifdef QJS_DEBUGGER
    int32_t lc_dbg_tramps[7];
    for (int i = 0; i < 7; i++)
        lc_dbg_tramps[i] = tb_new_label(c);
#define A64_LC_DBG_GUARD()                                                                         \
    do {                                                                                           \
        int32_t _dok = tb_new_label(c);                                                            \
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));                     \
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));                    \
        a64_cbz_lbl(c, 1, A64_X12, _dok);                                                          \
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));             \
        a64_cbnz_lbl(c, 1, A64_X13, lc_slow);                                                      \
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));       \
        a64_cbz_lbl(c, 1, A64_X13, _dok);                                                          \
        a64_ldrb(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));  \
        a64_cbnz_lbl(c, 0, A64_X13, lc_slow);                                                      \
        tb_bind_label(c, _dok);                                                                    \
    } while (0)
#else
#define A64_LC_DBG_GUARD() ((void)0)
#endif

    tb_bind_label(c, lc_0);
    a64_bti_c(c);
    A64_LC_DBG_GUARD();
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_add_ri(c, 1, A64_X12, A64_X12, 1536 * TJIT_STACK_MARGIN_SCALE);
    a64_mov_sp(c, A64_X13, A64_SP);
    a64_cmp_rr(c, 1, A64_X13, A64_X12);
    a64_b_cond_lbl(c, A64_CC_LO, lc_slow);
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, lc_slow);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_sub_ri(c, 1, A64_SP, A64_SP, TINY_FRAME);
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_CST + (int32_t)offsetof(TJitState, this_obj));
    a64_b_lbl(c, lc01_comm);

    tb_bind_label(c, lc_1);
    a64_bti_c(c);
    A64_LC_DBG_GUARD();
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_add_ri(c, 1, A64_X12, A64_X12, 1536 * TJIT_STACK_MARGIN_SCALE);
    a64_mov_sp(c, A64_X13, A64_SP);
    a64_cmp_rr(c, 1, A64_X13, A64_X12);
    a64_b_cond_lbl(c, A64_CC_LO, lc_slow);
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, lc_slow);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_sub_ri(c, 1, A64_SP, A64_SP, TINY_FRAME);
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    {
        int32_t th_u = tb_new_label(c);
        a64_tbz_lbl(c, A64_X2, 0, th_u);
        a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP, T_CST + (int32_t)offsetof(TJitState, this_obj));
        a64_b_lbl(c, lc01_comm);
        tb_bind_label(c, th_u);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_CST + (int32_t)offsetof(TJitState, this_obj));
    }

    tb_bind_label(c, lc01_comm);
    a64_str32(c, A64_X1, A64_SP, T_CST + 160);
    a64_str32(c, A64_X2, A64_SP, T_CST + 164);
    a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, T_CST + 176);
    a64_str64(c, A64_X5, A64_SP, T_CST + 192);
    a64_str64(c, A64_XZR, A64_SP, T_CST + (int64_t)offsetof(TJitState, sf));
    a64_add_ri(c, 1, A64_X12, A64_SP, T_VAR);
    a64_stp64(c, A64_X12, A64_X9, A64_SP, T_CST + (int32_t)offsetof(TJitState, var_buf));
    a64_emit_populate_cst_core(c, T_CST, T_STK, 1);
    a64_add_ri(c, 1, A64_X0, A64_SP, T_CST);
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
    a64_blr(c, A64_X15);
    a64_emit_dcs_epilogue_ex(c, jrt, TINY_FRAME, T_STK, T_VAR, T_CST, 0, 0, 1);

#ifdef QJS_DEBUGGER
    {
        static const uint8_t map_dcs[7] = {6, 7, 0, 1, 2, 3, 4};
        for (int i = 0; i < 7; i++) {
            tb_bind_label(c, lc_dbg_tramps[i]);
            a64_bti_c(c);
            A64_LC_DBG_GUARD();
            if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[map_dcs[i]]))
                a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[map_dcs[i]]);
            else {
                a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_lanes[map_dcs[i]]);
                a64_mov_rr(c, 1, A64_IP0, A64_X15);
                a64_br(c, A64_IP0);
            }
        }
    }
#endif
#undef A64_LC_DBG_GUARD

    tb_bind_label(c, lc_slow);
    if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5]))
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    else {
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_light_call_stub");
    if (rx) {
        jrt->light_call_stub = rx;
        jrt->light_call_lanes[0] = rx + buf.labels[lc_0];
        jrt->light_call_lanes[1] = rx + buf.labels[lc_1];
#ifdef QJS_DEBUGGER
        for (int i = 0; i < 7; i++)
            jrt->light_call_lanes[2 + i] = rx + buf.labels[lc_dbg_tramps[i]];
#else
        jrt->light_call_lanes[2] = jrt->dcs_lanes[6];
        jrt->light_call_lanes[3] = jrt->dcs_lanes[7];
        jrt->light_call_lanes[4] = jrt->dcs_lanes[0];
        jrt->light_call_lanes[5] = jrt->dcs_lanes[1];
        jrt->light_call_lanes[6] = jrt->dcs_lanes[2];
        jrt->light_call_lanes[7] = jrt->dcs_lanes[3];
        jrt->light_call_lanes[8] = jrt->dcs_lanes[4];
#endif
        for (TJitCode *it = jrt->code_list; it; it = it->next_code)
            tjit_sync_code_call_entries(jrt, it);
    }
    tb_free(&buf);
    return rx;
}

/* Q1: Zero-C Pure-ASM 2-Way Polymorphic Dynamic Call Site Populator & Direct Tail-Dispatcher (`jrt->dyn_call_stub`).
 * Entry ABI: W1 = argc, W2 = call_mode, W3 = pos, X4 = TJitT2DynCallSite *ds,
 *            X19 = caller st, X20 = ctx, X21 = caller sp, X25 = caller bc. */
static uint8_t *tjit_a64_ensure_dyn_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->dyn_call_stub)
        return jrt->dyn_call_stub;
    if (!tjit_a64_ensure_direct_call_stub(jrt) || !tjit_a64_ensure_light_call_stub(jrt))
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t ds_try_cf = tb_new_label(c);
    int32_t ds_skip = tb_new_label(c);
    int32_t ds_slow = tb_new_label(c);

    a64_bti_c(c);
    a64_uxtw(c, A64_X9, A64_X1);
    a64_lsl_ri(c, 1, A64_X9, A64_X9, 4);
    a64_sub_rr(c, 1, A64_X9, A64_TJIT_SP, A64_X9);
    a64_uxtw(c, A64_X5, A64_X3);
    a64_add_rr(c, 1, A64_X5, A64_TJIT_BC, A64_X5);
    a64_ldp_jsval(c, A64_X10, A64_X6, A64_X9, -16);
    a64_cmn_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_NE, ds_skip);
#ifdef QJS_DEBUGGER
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
    a64_cbnz_lbl(c, 1, A64_X12, ds_skip);
#endif
    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, ds_try_cf);

    /* 1) JS_CLASS_BYTECODE_FUNCTION: resolve lane_entry, MRU-update 2-way ds, tail-branch directly */
    {
        int32_t js_no_bmat = tb_new_label(c), js_use_de = tb_new_label(c);
        int32_t js_got_lane = tb_new_label(c), js_same_w0 = tb_new_label(c);
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
        a64_cbz_lbl(c, 1, A64_X11, ds_slow);
        a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, ds_slow);
        a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
        a64_cbz_lbl(c, 1, A64_X8, ds_slow);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
        a64_cbnz_lbl(c, 0, A64_X12, ds_slow);

        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LS, js_no_bmat);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbnz_lbl(c, A64_X12, 20, js_no_bmat);
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_bmat_tramp);
        a64_b_lbl(c, js_got_lane);

        tb_bind_label(c, js_no_bmat);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_entry_off));
        a64_cbnz_lbl(c, 0, A64_X12, js_use_de);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_bkt));
        a64_cbnz_lbl(c, 0, A64_X12, js_use_de);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_HS, js_use_de);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, fast_call_entry));
        a64_b_lbl(c, js_got_lane);

        tb_bind_label(c, js_use_de);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_entry));

        tb_bind_label(c, js_got_lane);
        a64_cbz_lbl(c, 1, A64_X15, ds_slow);
        a64_ldr64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_cmp_rr(c, 1, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, js_same_w0);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 0);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 32);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 16);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 48);
        tb_bind_label(c, js_same_w0);
        a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        a64_ldr64(c, A64_X12, A64_X12, 0);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, epoch));
        a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_str64(c, A64_X8, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_jc));
        a64_str64(c, A64_X15, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, lane_entry));
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    /* 2) JS_CLASS_C_FUNCTION: probe dcs_cfunc_tab + generic cproto fallback, MRU-update 2-way ds, tail-branch */
    tb_bind_label(c, ds_try_cf);
    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, ds_skip);
    {
        int32_t cf_rc_ok = tb_new_label(c), cf_prb = tb_new_label(c);
        int32_t cf_hit = tb_new_label(c), cf_miss = tb_new_label(c), cf_gen = tb_new_label(c);
        int32_t cf_store = tb_new_label(c), cf_same_w0 = tb_new_label(c), cf_ep2 = tb_new_label(c),
                cf_go = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, ds_slow);
        a64_tbnz_lbl(c, A64_X2, 2, cf_rc_ok);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, ds_slow);
        tb_bind_label(c, cf_rc_ok);
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
        a64_cbz_lbl(c, 1, A64_X11, ds_slow);
        a64_tbnz_lbl(c, A64_X11, 0, ds_slow);

        a64_lsr_ri(c, 1, A64_X12, A64_X11, 4);
        a64_lsr_ri(c, 1, A64_X13, A64_X11, 12);
        a64_eor_rr(c, 0, A64_X12, A64_X12, A64_X13);
        a64_mov_ri32(c, A64_X13, (int32_t)TJIT_DCS_CFUNC_TAB_MASK);
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
        a64_lsl_ri(c, 1, A64_X12, A64_X12, 5);
        a64_mov_ri64(c, A64_X8, (uint64_t)(uintptr_t)&jrt->dcs_cfunc_tab[0]);

        tb_bind_label(c, cf_prb);
        a64_add_rr(c, 1, A64_X13, A64_X8, A64_X12);
        a64_ldr64(c, A64_X14, A64_X13, 0);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_hit);
        a64_cbz_lbl(c, 1, A64_X14, cf_miss);
        a64_add_ri(c, 0, A64_X12, A64_X12, 32);
        a64_mov_ri32(c, A64_X14, (int32_t)(TJIT_DCS_CFUNC_TAB_MASK * 32u));
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X14);
        a64_b_lbl(c, cf_prb);

        tb_bind_label(c, cf_hit);
        a64_ldr64(c, A64_X14, A64_X13, 8);
        a64_ldr64(c, A64_X15, A64_X13, 16);
        a64_b_lbl(c, cf_store);

        tb_bind_label(c, cf_miss);
        a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
        if (jrt->dcs_cf_generic_c) {
            int32_t cf_not_gen_ds = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_NE, cf_not_gen_ds);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)jrt->dcs_cf_generic_c);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
            a64_b_lbl(c, cf_store);
            tb_bind_label(c, cf_not_gen_ds);
        } else {
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        }
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic_magic);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f_f);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_constructor_or_func);
        a64_b_cond_lbl(c, A64_CC_NE, ds_slow);
        tb_bind_label(c, cf_gen);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)jrt->dcs_cf_reentrant_c);
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);

        tb_bind_label(c, cf_store);
        a64_cbz_lbl(c, 1, A64_X14, ds_slow);
        a64_mov_ri32(c, A64_X12, 1);
        a64_orr_rr(c, 1, A64_X11, A64_X11, A64_X12);
        a64_ldr64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_cmp_rr(c, 1, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_same_w0);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 0);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 32);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 16);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 48);
        tb_bind_label(c, cf_same_w0);
        a64_str64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, lane_entry));
        a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_str64(c, A64_X15, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_jc));
        a64_cbz_lbl(c, 1, A64_X15, cf_ep2);
        a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)jrt->dcs_cf_direct_c);
        a64_cmp_rr(c, 1, A64_X14, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, cf_ep2);
        a64_mov_ri32(c, A64_X12, 1);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, epoch));
        a64_b_lbl(c, cf_go);
        tb_bind_label(c, cf_ep2);
        a64_mov_ri32(c, A64_X12, 2);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, epoch));
        tb_bind_label(c, cf_go);
        a64_mov_rr(c, 1, A64_IP0, A64_X14);
        a64_br(c, A64_IP0);
    }

    tb_bind_label(c, ds_slow);
    if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5]))
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    else {
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    tb_bind_label(c, ds_skip);
    a64_movz(c, 1, A64_X4, 0, 0);
    if (tjit_ptr_in_arena_res(jrt, jrt->direct_call_stub))
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->direct_call_stub);
    else {
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->direct_call_stub);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_dyn_call_stub");
    if (rx)
        jrt->dyn_call_stub = rx;
    tb_free(&buf);
    return rx;
}

/* L1: Shared Cold/Ref Return & Exception Unwind Tail for AArch64 Folded Direct-Entry Frames.
 * Tail-branched (`B`) from per-function `folded_epilogue`:
 *   SP  = post-prologue 16B-aligned folded frame ([SP+0]=FP/LR, [SP+16]=X22/X23, [SP+32]=X24/X25),
 *   X19 = st (== SP + cst_off), X20 = ctx, W6 = FOLDED_FRAME.
 *   Any function-specific extra registers (X26..X28, D8..D15) were already restored before jumping here. */
static uint8_t *tjit_a64_ensure_folded_ret_tail_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_ret_tail_stub)
        return jrt->folded_ret_tail_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t sf_unl = tb_new_label(c), sf_done = tb_new_label(c);
    int32_t vd_go = tb_new_label(c), vd_done = tb_new_label(c), fvc_cold = tb_new_label(c);
    int32_t pd_done = tb_new_label(c);
    int32_t ad_done = tb_new_label(c), fac_cold = tb_new_label(c);
    int32_t fn_cold = tb_new_label(c), fn_done = tb_new_label(c);
    int32_t th_cold = tb_new_label(c), res_nom = tb_new_label(c);
    int32_t res_m = tb_new_label(c), res_dn = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);

    a64_bti_c(c);
    a64_uxtw(c, A64_X6, A64_X6);
    a64_str64(c, A64_X6, A64_TJIT_ST, 200);

    a64_ldr32(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_cbnz_lbl(c, 0, A64_X12, exc_lbl);

    /* 1. Unlink lazy JSStackFrame if materialized (skip C close_var_refs when all var_refs == NULL) */
    a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_cbz_lbl(c, 1, A64_X12, sf_done);
    a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, var_ref_count));
    a64_cbz_lbl(c, 0, A64_X13, sf_unl);
    {
        int32_t vr_lp = tb_new_label(c), vr_call = tb_new_label(c);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
        a64_cbz_lbl(c, 1, A64_X14, sf_unl);
        a64_sub_ri(c, 1, A64_X15, A64_X12, 64);
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, vr_call);
        tb_bind_label(c, vr_lp);
        a64_ldr64(c, A64_X15, A64_X14, 0);
        a64_cbnz_lbl(c, 1, A64_X15, vr_call);
        a64_add_ri(c, 1, A64_X14, A64_X14, 8);
        a64_subs_ri32(c, A64_X13, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, vr_lp);
        a64_b_lbl(c, sf_unl);
        tb_bind_label(c, vr_call);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X12);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    }
    tb_bind_label(c, sf_unl);
    a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
    a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
    tb_bind_label(c, sf_done);

    /* 2. Decref var_buf unless TJIT_FLAG_NO_REF_LOCALS */
    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, vd_go);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_tbnz_lbl(c, A64_X12, 17, vd_done);
    tb_bind_label(c, vd_go);
    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
    a64_cbz_lbl(c, 0, A64_X13, vd_done);
    a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
    a64_emit_stub_decref_loop(c, fvc_cold);
    tb_bind_label(c, vd_done);

    /* 3. Decref under-applied padded arg_buf if owned (byte [st + 165] == 0) and arg_buf != argv */
    {
        int32_t fpad_c = tb_new_label(c);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldrb(c, A64_X12, A64_TJIT_ST, 165);
        a64_cbnz_lbl(c, 0, A64_X12, pd_done);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        a64_cmp_rr(c, 1, A64_X12, A64_X9);
        a64_b_cond_lbl(c, A64_CC_EQ, pd_done);
        a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cbz_lbl(c, 0, A64_X13, pd_done);
        a64_emit_stub_decref_loop(c, fpad_c);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_b_lbl(c, pd_done);

        tb_bind_label(c, fpad_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X12);
        a64_mov_rr(c, 0, A64_X2, A64_X13);
        a64_call_abs(c, a64_free_vals_fn_addr(jrt));
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    }
    tb_bind_label(c, pd_done);

    /* 4. Decref caller argv, func_obj, this_obj respecting borrow bits (byte [st + 164]) */
    a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
    a64_cmp_ri(c, 0, A64_X2, 6);
    a64_b_cond_lbl(c, A64_CC_EQ, res_nom);
    a64_cmp_ri(c, 0, A64_X2, 15);
    a64_b_cond_lbl(c, A64_CC_EQ, res_m);

    a64_tbnz_lbl(c, A64_X2, 1, ad_done);
    a64_ldr32(c, A64_X13, A64_TJIT_ST, 160);
    a64_cbz_lbl(c, 0, A64_X13, ad_done);
    a64_mov_rr(c, 1, A64_X12, A64_X9);
    a64_emit_stub_decref_loop(c, fac_cold);
    tb_bind_label(c, ad_done);

    a64_tbnz_lbl(c, A64_X2, 2, fn_done);
    a64_ldr64(c, A64_X10, A64_X9, -16);
    a64_ldr32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, fn_cold);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, fn_done);

    a64_tbz_lbl(c, A64_X2, 0, res_nom);
    a64_tbnz_lbl(c, A64_X2, 3, res_m);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X9, -32);
    a64_cmn_ri(c, 0, A64_X15, 9);
    a64_b_cond_lbl(c, A64_CC_LO, res_m);
    a64_ldr32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, th_cold);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);

    tb_bind_label(c, res_m);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
    a64_b_lbl(c, res_dn);

    tb_bind_label(c, res_nom);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
    a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);

    tb_bind_label(c, res_dn);
    a64_ldr64(c, A64_X6, A64_TJIT_ST, 200);
    a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
    a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
    a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
    a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ext64(c, A64_SP, A64_SP, A64_X6, 0);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, fvc_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_b_lbl(c, vd_done);

    tb_bind_label(c, fac_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
    a64_b_lbl(c, ad_done);

    tb_bind_label(c, fn_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_sub_ri(c, 1, A64_X1, A64_X9, 16);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
    a64_b_lbl(c, fn_done);

    tb_bind_label(c, th_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_sub_ri(c, 1, A64_X1, A64_X9, 32);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_b_lbl(c, res_m);

    tb_bind_label(c, exc_lbl);
    {
        int32_t nm = tb_new_label(c), npb = tb_new_label(c), sf_rdy = tb_new_label(c);
        a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LS, nm);
        a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldr32(c, A64_X1, A64_TJIT_ST, 160);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        tb_bind_label(c, nm);

        a64_ldrb(c, A64_X12, A64_TJIT_ST, 165);
        a64_cbz_lbl(c, 0, A64_X12, npb);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbnz_lbl(c, 1, A64_X12, sf_rdy);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        tb_bind_label(c, sf_rdy);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        tb_bind_label(c, npb);
    }
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
    a64_ldr64(c, A64_X1, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    a64_ldr32(c, A64_X12, A64_TJIT_ST, 160);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_add_ext64(c, A64_TJIT_SP, A64_X9, A64_X12, 4);
    a64_ldr64(c, A64_X6, A64_TJIT_ST, 200);
    a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
    a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
    a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
    a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ext64(c, A64_SP, A64_SP, A64_X6, 0);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_folded_ret_tail_stub");
    if (rx)
        jrt->folded_ret_tail_stub = rx;
    tb_free(&buf);
    return rx;
}

/* S1 & S4: AArch64 Complete Zero-Bailout Folded Return Epilogue with Fused ASM RC==1 Recycling.
 * Entry: SP = folded frame ([SP+0..15] = caller FP/LR), X19 = st, X20 = ctx,
 *        X22 = var_buf, X23 = arg_buf, W6 = fold_sz. */
static uint8_t *tjit_a64_ensure_folded_shared_epilogue_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_shared_epilogue_stub)
        return jrt->folded_shared_epilogue_stub;
    uint8_t *ret_tail = tjit_a64_ensure_folded_ret_tail_stub(jrt);
    if (!ret_tail)
        return NULL;
    uint8_t *rec_st = tjit_a64_ensure_recycle_rc1_obj_stub(jrt);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t go_tail = tb_new_label(c);
    int32_t loc_go = tb_new_label(c), loc_lp = tb_new_label(c), loc_nx = tb_new_label(c);
    int32_t loc_rc1 = tb_new_label(c), loc_c = tb_new_label(c), loc_done = tb_new_label(c);
    int32_t pad_lp = tb_new_label(c), pad_nx = tb_new_label(c), pad_rc1 = tb_new_label(c);
    int32_t pad_c = tb_new_label(c), pad_done = tb_new_label(c);
    int32_t arg_lp = tb_new_label(c), arg_nx = tb_new_label(c), arg_rc1 = tb_new_label(c);
    int32_t arg_c = tb_new_label(c), arg_done = tb_new_label(c);
    int32_t th_rc1 = tb_new_label(c), th_c = tb_new_label(c), th_done = tb_new_label(c);
    int32_t fn_rc1 = tb_new_label(c), fn_c = tb_new_label(c), fn_done = tb_new_label(c);
    int32_t commit_nom = tb_new_label(c), commit_m = tb_new_label(c), ret_done = tb_new_label(c);

    a64_bti_c(c);
    a64_uxtw(c, A64_X6, A64_X6);
    a64_ldr32(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_cbnz_lbl(c, 0, A64_X12, go_tail);
    {
        int32_t sf_ok = tb_new_label(c), sf_unl = tb_new_label(c), vr_lp = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbz_lbl(c, 1, A64_X12, sf_ok);
        a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, var_ref_count));
        a64_cbz_lbl(c, 0, A64_X13, sf_unl);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
        a64_cbz_lbl(c, 1, A64_X14, sf_unl);
        a64_sub_ri(c, 1, A64_X15, A64_X12, 64);
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, go_tail);
        tb_bind_label(c, vr_lp);
        a64_ldr64(c, A64_X15, A64_X14, 0);
        a64_cbnz_lbl(c, 1, A64_X15, go_tail);
        a64_add_ri(c, 1, A64_X14, A64_X14, 8);
        a64_subs_ri32(c, A64_X13, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, vr_lp);
        tb_bind_label(c, sf_unl);
        a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
        a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
        tb_bind_label(c, sf_ok);
    }
    a64_str64(c, A64_X6, A64_TJIT_ST, 200);

    /* 1. Complete local var_buf teardown (0..64 locals) */
    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, loc_go);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_tbnz_lbl(c, A64_X12, 17, loc_done);
    tb_bind_label(c, loc_go);
    a64_ldrh(c, A64_X2, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
    a64_cbz_lbl(c, 0, A64_X2, loc_done);
    int32_t loc_one = tb_new_label(c);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_LOC);
    tb_bind_label(c, loc_lp);
    a64_cmp_ri(c, 0, A64_X2, 2);
    a64_b_cond_lbl(c, A64_CC_LO, loc_one);
    a64_ldr32(c, A64_X4, A64_X1, 8);
    a64_ldr32(c, A64_X5, A64_X1, 24);
    a64_orr_rr(c, 0, A64_X5, A64_X5, A64_X4);
    a64_tbnz_lbl(c, A64_X5, 31, loc_one);
    a64_add_ri(c, 1, A64_X1, A64_X1, 32);
    a64_subs_ri32(c, A64_X2, A64_X2, 2);
    a64_b_cond_lbl(c, A64_CC_NE, loc_lp);
    a64_b_lbl(c, loc_done);
    tb_bind_label(c, loc_one);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
    a64_tbz_lbl(c, A64_X4, 31, loc_nx);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X5, 2);
        a64_b_cond_lbl(c, A64_CC_LT, loc_rc1);
        a64_b_cond_lbl(c, A64_CC_GT, do_sub);
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, do_sub);
        a64_ldrb(c, A64_IP0, A64_X3, (int64_t)bf_d->obj_tflags1_off);
        a64_tbnz_lbl(c, A64_IP0, bf_d->obj_tflags1_bit, loc_c);
        tb_bind_label(c, do_sub);
    }
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, loc_nx);
    a64_add_ri(c, 1, A64_X1, A64_X1, 16);
    a64_subs_ri32(c, A64_X2, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_NE, loc_lp);
    tb_bind_label(c, loc_done);

    /* 2. Owned under-applied pad_buf teardown */
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X12, A64_TJIT_ST, 165);
    a64_cbnz_lbl(c, 0, A64_X12, pad_done);
    a64_cmp_rr(c, 1, A64_TJIT_ARG, A64_X9);
    a64_b_cond_lbl(c, A64_CC_EQ, pad_done);
    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldrh(c, A64_X2, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
    a64_cbz_lbl(c, 0, A64_X2, pad_done);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_ARG);
    tb_bind_label(c, pad_lp);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
    a64_tbz_lbl(c, A64_X4, 31, pad_nx);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, pad_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, pad_nx);
    a64_add_ri(c, 1, A64_X1, A64_X1, 16);
    a64_subs_ri32(c, A64_X2, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_NE, pad_lp);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    tb_bind_label(c, pad_done);

    /* 3. Unified 16-mode caller frame decref (W15 = call_mode) */
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_cmp_ri(c, 0, A64_X15, 6);
    a64_b_cond_lbl(c, A64_CC_EQ, commit_nom);
    a64_cmp_ri(c, 0, A64_X15, 15);
    a64_b_cond_lbl(c, A64_CC_EQ, commit_m);

    a64_tbnz_lbl(c, A64_X15, 1, arg_done);
    a64_ldr32(c, A64_X2, A64_TJIT_ST, 160);
    a64_cbz_lbl(c, 0, A64_X2, arg_done);
    a64_mov_rr(c, 1, A64_X1, A64_X9);
    tb_bind_label(c, arg_lp);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
    a64_tbz_lbl(c, A64_X4, 31, arg_nx);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, arg_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, arg_nx);
    a64_add_ri(c, 1, A64_X1, A64_X1, 16);
    a64_subs_ri32(c, A64_X2, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_NE, arg_lp);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    tb_bind_label(c, arg_done);

    a64_tbz_lbl(c, A64_X15, 0, th_done);
    a64_tbnz_lbl(c, A64_X15, 3, th_done);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, -32);
    a64_tbz_lbl(c, A64_X4, 31, th_done);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, th_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, th_done);

    a64_tbnz_lbl(c, A64_X15, 2, fn_done);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, -16);
    a64_tbz_lbl(c, A64_X4, 31, fn_done);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, fn_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, fn_done);

    a64_tbnz_lbl(c, A64_X15, 0, commit_m);

    tb_bind_label(c, commit_nom);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
    a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
    a64_b_lbl(c, ret_done);

    tb_bind_label(c, commit_m);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);

    tb_bind_label(c, ret_done);
    a64_ldr64(c, A64_X6, A64_TJIT_ST, 200);
    a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
    a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
    a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
    a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ext64(c, A64_SP, A64_SP, A64_X6, 0);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    /* Out-of-line RC == 1 handlers (recycle_rc1_obj_stub / recycle_rc1_str_stub preserve X0, X1, X2, X15!) */
    tb_bind_label(c, loc_rc1);
    if (rec_st) {
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, loc_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, loc_nx);
    }
    tb_bind_label(c, loc_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_b_lbl(c, loc_done);

    tb_bind_label(c, pad_rc1);
    if (rec_st) {
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, pad_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, pad_nx);
    }
    tb_bind_label(c, pad_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_b_lbl(c, pad_done);

    tb_bind_label(c, arg_rc1);
    if (rec_st) {
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, arg_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, arg_nx);
    }
    tb_bind_label(c, arg_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_b_lbl(c, arg_done);

    tb_bind_label(c, th_rc1);
    if (rec_st) {
        int32_t th_ok = tb_new_label(c);
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, th_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, th_ok);
        a64_b_lbl(c, th_c);
        tb_bind_label(c, th_ok);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
        a64_b_lbl(c, th_done);
    }
    tb_bind_label(c, th_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_sub_ri(c, 1, A64_X1, A64_X9, 32);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_b_lbl(c, th_done);

    tb_bind_label(c, fn_rc1);
    if (rec_st) {
        int32_t fn_ok = tb_new_label(c);
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, fn_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, fn_ok);
        a64_b_lbl(c, fn_c);
        tb_bind_label(c, fn_ok);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
        a64_b_lbl(c, fn_done);
    }
    tb_bind_label(c, fn_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_sub_ri(c, 1, A64_X1, A64_X9, 16);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_b_lbl(c, fn_done);

    tb_bind_label(c, go_tail);
    if (tjit_ptr_in_arena_res(jrt, ret_tail)) {
        a64_b_ext(c, (uint64_t)(uintptr_t)ret_tail);
    } else {
        a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)ret_tail);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_folded_shared_epilogue_stub");
    if (rx)
        jrt->folded_shared_epilogue_stub = rx;
    tb_free(&buf);
    return rx;
}

/* M2 & S1: AArch64 4 Size-Class Bucketed Shared Folded-Prologue Stubs (`jrt->folded_prologues[0..3]`). */
static uint8_t *tjit_a64_ensure_folded_prologues(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_prologues[0])
        return jrt->folded_prologues[0];
    if (!tjit_a64_ensure_direct_call_stub(jrt) ||
        !tjit_a64_ensure_folded_shared_epilogue_stub(jrt) || !jrt->dcs_lanes[5])
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t bkt_lbls[4];
    int32_t stk_ovf_lbl = tb_new_label(c);

    for (int bkt = 0; bkt < 4; bkt++) {
        int32_t stk_off = 0, pad_off = 0, var_off = 0, cst_off = 0, fold_sz = 0;
        tjit_folded_bucket_layout(bkt, 64, 208, &stk_off, &pad_off, &var_off, &cst_off, &fold_sz);
        int32_t stk_margin = ((fold_sz + 1024 + 511) & ~511) * TJIT_STACK_MARGIN_SCALE;
        if (stk_margin < 1536 * TJIT_STACK_MARGIN_SCALE)
            stk_margin = 1536 * TJIT_STACK_MARGIN_SCALE;

        bkt_lbls[bkt] = tb_new_label(c);
        int32_t under_lbl = tb_new_label(c);
        int32_t args_ok_lbl = tb_new_label(c);
        int32_t v_done_lbl = tb_new_label(c);

        tb_bind_label(c, bkt_lbls[bkt]);
        a64_bti_c(c);
#ifdef QJS_DEBUGGER
        {
            int32_t f_dok = tb_new_label(c);
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
            a64_cbz_lbl(c, 1, A64_X12, f_dok);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
            a64_cbnz_lbl(c, 1, A64_X13, stk_ovf_lbl);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
            a64_cbz_lbl(c, 1, A64_X13, f_dok);
            a64_ldrb(c, A64_X13, A64_X12,
                     (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
            a64_cbnz_lbl(c, 0, A64_X13, stk_ovf_lbl);
            tb_bind_label(c, f_dok);
        }
#endif
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_mov_ri32(c, A64_X13, stk_margin);
        a64_add_rr(c, 1, A64_X12, A64_X12, A64_X13);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, stk_ovf_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, stk_ovf_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, fold_sz);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_stp64(c, A64_X22, A64_X23, A64_SP, 16);
        a64_stp64(c, A64_X24, A64_X25, A64_SP, 32);
        a64_str64(c, A64_X26, A64_SP, 48);

        a64_mov_rr(c, 1, A64_X13, A64_TJIT_ST);
        a64_add_ri(c, 1, A64_TJIT_ST, A64_SP, cst_off);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
        a64_add_ri(c, 1, A64_TJIT_LOC, A64_SP, var_off);
        a64_mov_rr(c, 1, A64_TJIT_ARG, A64_X9);
        a64_ldr64(c, A64_TJIT_BC, A64_X11, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        a64_ldr64(c, A64_TJIT_CPOOL, A64_X11, (int64_t)offsetof(JSFunctionBytecode, cpool));
        a64_mov_rr(c, 1, A64_X26, A64_X11);

        a64_str32(c, A64_X1, A64_TJIT_ST, 160);
        a64_str32(c, A64_X2, A64_TJIT_ST, 164);
        a64_stp64(c, A64_X13, A64_X5, A64_TJIT_ST, 184);
        a64_mov_sp(c, A64_X12, A64_SP);
        a64_mvn_rr(c, 1, A64_X12, A64_X12);
        a64_str64(c, A64_X12, A64_TJIT_ST, 200);

        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        {
            int32_t th_u = tb_new_label(c), th_dn = tb_new_label(c);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_tbz_lbl(c, A64_X12, 6, th_u);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_dn);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_dn);
        }

        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cbz_lbl(c, 0, A64_X13, v_done_lbl);
        if (bkt == 0) {
            for (int k = 0; k < 4; k++) {
                a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_LOC, k * 16);
                if (k < 3) {
                    a64_cmp_ri(c, 0, A64_X13, k + 1);
                    a64_b_cond_lbl(c, A64_CC_EQ, v_done_lbl);
                }
            }
        } else {
            a64_mov_rr(c, 1, A64_X12, A64_TJIT_LOC);
            a64_emit_var_init_2x(c, A64_X12, A64_X13, A64_X14, v_done_lbl);
        }
        tb_bind_label(c, v_done_lbl);

        a64_ldrh(c, A64_X15, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X15);
        a64_b_cond_lbl(c, A64_CC_LO, under_lbl);
        tb_bind_label(c, args_ok_lbl);

        a64_stp64(c, A64_TJIT_CTX, A64_X11, A64_TJIT_ST, (int32_t)offsetof(TJitState, ctx));
        a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_stp64(c, A64_TJIT_LOC, A64_TJIT_ARG, A64_TJIT_ST,
                  (int32_t)offsetof(TJitState, var_buf));
        a64_stp64(c, A64_TJIT_SP, A64_XZR, A64_TJIT_ST, (int32_t)offsetof(TJitState, sp));
        a64_ldr64(c, A64_X15, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
        a64_stp64(c, A64_TJIT_CPOOL, A64_X15, A64_TJIT_ST, (int32_t)offsetof(TJitState, cpool));
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X10, A64_X13, A64_TJIT_ST, (int32_t)offsetof(TJitState, func_obj));
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST, (int32_t)offsetof(TJitState, new_target));
        a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_str32(c, A64_X1, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
        a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));

        a64_ldrh(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, body_entry_off));
        a64_ldr64(c, A64_IP0, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_add_rr(c, 1, A64_IP0, A64_IP0, A64_X12);
        a64_br(c, A64_IP0);

        /* Out-of-line under-applied argument padding (zero-dup when TJIT_FLAG_NO_PUT_ARG; W15 = arg_count, X14 = JS_TAG_UNDEFINED) */
        {
            int32_t up_bor = tb_new_label(c), up_bcp = tb_new_label(c);
            int32_t up_cp = tb_new_label(c), up_pd = tb_new_label(c), up_pl = tb_new_label(c);
            tb_bind_label(c, under_lbl);
            a64_add_ri(c, 1, A64_TJIT_ARG, A64_SP, pad_off);
            a64_mov_rr(c, 1, A64_X6, A64_TJIT_ARG);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_tbnz_lbl(c, A64_X12, 4, up_bor); /* TJIT_FLAG_NO_PUT_ARG == 16 */
            a64_cbz_lbl(c, 0, A64_X1, up_pd);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            tb_bind_label(c, up_cp);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, up_cp);
            a64_b_lbl(c, up_pd);

            tb_bind_label(c, up_bor);
            a64_mov_ri32(c, A64_X12, 1);
            a64_strb(c, A64_X12, A64_TJIT_ST, 165);
            a64_cbz_lbl(c, 0, A64_X1, up_pd);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            tb_bind_label(c, up_bcp);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, up_bcp);

            tb_bind_label(c, up_pd);
            a64_sub_rr(c, 0, A64_X12, A64_X15, A64_X1);
            tb_bind_label(c, up_pl);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X6, 0);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, up_pl);
            a64_b_lbl(c, args_ok_lbl);
        }
    }

    tb_bind_label(c, stk_ovf_lbl);
    if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5])) {
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    } else {
        a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_folded_prologues_stub");
    if (rx) {
        for (int bkt = 0; bkt < 4; bkt++)
            jrt->folded_prologues[bkt] = rx + buf.labels[bkt_lbls[bkt]];
    }
    tb_free(&buf);
    return rx;
}

/* ============================================================================
 * 5. Shared Native Constructor IC Trampoline (`OP_call_constructor`)
 *    Inputs:
 *      W1  = uint32_t argc
 *      X2  = TJitCtorCache *cache (or NULL)
 *      W3  = uint32_t pos (caller bytecode offset)
 *      X19 = caller TJitState *st, X20 = JSContext *ctx, X21 = caller sp, X25 = caller bc
 *    Outputs:
 *      W0 = 0 (completed, result object at call_argv[-2], X21 = call_argv - 16)
 *      W0 = 1 (exception thrown)
 * ============================================================================ */
static uint8_t *tjit_a64_ensure_direct_ctor_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->direct_ctor_stub)
        return jrt->direct_ctor_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    const int32_t CTOR_FRAME = 1024;
    const int32_t OFF_STACK = 16;      /* 16 slots = 256B */
    const int32_t OFF_VAR = 272;       /* 24 slots = 384B */
    const int32_t OFF_CST = 752;       /* [656..751] = 96B reserved lazy JSStackFrame */
    const int32_t OFF_ARGC = 912;      /* OFF_CST + 160 */
    const int32_t OFF_ARGV = 920;      /* OFF_CST + 168 */
    const int32_t OFF_P = 928;         /* OFF_CST + 176 */
    const int32_t OFF_CALLER_ST = 936; /* OFF_CST + 184 (mandatory for tjit_lazy_init_leaf_sf) */
    const int32_t OFF_CALLER_PC = 944; /* OFF_CST + 192 (mandatory for tjit_lazy_init_leaf_sf) */
    const int32_t OFF_CB = 952;
    const int32_t OFF_JC = 960;
    const int32_t OFF_THIS = 968;
    const int32_t OFF_CALLEE = 976;
    const int32_t OFF_IS_WRAP = 984;    /* uint32_t */
    const int32_t OFF_IS_DERIVED = 988; /* uint32_t */
    const int32_t OFF_CACHE = 992;
    const int32_t OFF_NT = 1000;
    const int32_t OFF_NDEC = 1008; /* uint32_t slots in OFF_VAR to decref */

    int32_t try_wrap_lbl = tb_new_label(c);
    int32_t common_chk_lbl = tb_new_label(c);
    int32_t free_var_done = tb_new_label(c);
    int32_t free_var_cold = tb_new_label(c);
    int32_t free_args_done = tb_new_label(c);
    int32_t free_args_cold = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);
    int32_t alloc_exc_lbl = tb_new_label(c);
    int32_t slow_lbl = tb_new_label(c);
    int32_t ctor_after_t2 = tb_new_label(c);
    int32_t ctor_t2_tramp = tb_new_label(c);
    int32_t wrap_after_t2 = tb_new_label(c);
    int32_t wrap_t2_tramp = tb_new_label(c);

    a64_bti_c(c);
    /* X9 = call_argv = X21 - (W1 << 4), X5 = caller_pc = X25 + W3 */
    a64_uxtw(c, A64_X9, A64_X1);
    a64_lsl_ri(c, 1, A64_X9, A64_X9, 4);
    a64_sub_rr(c, 1, A64_X9, A64_TJIT_SP, A64_X9);
    a64_uxtw(c, A64_X5, A64_X3);
    a64_add_rr(c, 1, A64_X5, A64_TJIT_BC, A64_X5);

#ifdef QJS_DEBUGGER
    {
        int32_t dbg_ok = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
        a64_cbz_lbl(c, 1, A64_X12, dbg_ok);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
        a64_cbnz_lbl(c, 1, A64_X13, slow_lbl);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
        a64_cbz_lbl(c, 1, A64_X13, dbg_ok);
        a64_ldrb(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
        a64_cbnz_lbl(c, 0, A64_X13, slow_lbl);
        tb_bind_label(c, dbg_ok);
    }
#endif

    /* Verify call_argv[-2] (func_obj) and call_argv[-1] (new_target) are JS_TAG_OBJECT */
    a64_ldp_jsval(c, A64_X10, A64_X12, A64_X9, -32); /* X10 = p */
    a64_cmn_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldp_jsval(c, A64_X6, A64_X13, A64_X9, -16); /* X6 = nt_obj */
    a64_cmn_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));

    /* Fast Path A: Pooled `new Array(...)` when func_obj == new_target == Array */
    {
        int32_t not_c_ctor = tb_new_label(c);
        int32_t na_exc = tb_new_label(c);
        int32_t na_miss = tb_new_label(c);
        a64_cmp_rr(c, 1, A64_X6, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, not_c_ctor);
        a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, not_c_ctor);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        int32_t c_try_prom = tb_new_label(c);
        int32_t c_try_map = tb_new_label(c), c_do_call = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)js_array_constructor);
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, c_try_prom);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)tjit_asm_new_array);
        a64_b_lbl(c, c_do_call);

        tb_bind_label(c, c_try_prom);
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)js_promise_constructor);
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, c_try_map);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)tjit_asm_new_promise);
        a64_b_lbl(c, c_do_call);

        tb_bind_label(c, c_try_map);
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)js_map_constructor);
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)tjit_asm_new_map_set);

        tb_bind_label(c, c_do_call);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -48);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str64(c, A64_X2, A64_SP, 24);
        a64_stp64(c, A64_X5, A64_X9, A64_SP, 32);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_mov_rr(c, 0, A64_X2, A64_X1);
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_blr(c, A64_X14);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr64(c, A64_X2, A64_SP, 24);
        a64_ldp64(c, A64_X5, A64_X9, A64_SP, 32);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 48);

        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, na_miss);
        a64_b_cond_lbl(c, A64_CC_GT, na_exc);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
        a64_ret(c);
        tb_bind_label(c, na_exc);
        a64_mov_ri32(c, A64_X0, 1);
        a64_ret(c);
        tb_bind_label(c, na_miss);
        a64_b_lbl(c, slow_lbl);

        tb_bind_label(c, not_c_ctor);
    }

    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    {
        int32_t nt_diff = tb_new_label(c), nt_ok = tb_new_label(c);
        a64_ldrb(c, A64_X12, A64_X10, (int64_t)bf->obj_ctor_off);
        a64_mov_ri32(c, A64_X13, bf->obj_ctor_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
        a64_cmp_rr(c, 1, A64_X6, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_b_lbl(c, nt_ok);

        tb_bind_label(c, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_ldr32(c, A64_X12, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_ldrb(c, A64_X12, A64_X6, (int64_t)bf->obj_ctor_off);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
        a64_ldrb(c, A64_X12, A64_X6, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X13, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        tb_bind_label(c, nt_ok);
    }

    /* X11 = cb = p->u.func.function_bytecode */
    a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));

    /* Fast Path B: Zero-frame complete boilerplate constructor (cache->bp_complete == 1) */
    {
        int32_t not_bp_comp = tb_new_label(c);
        int32_t bp_exc = tb_new_label(c);
        a64_cbz_lbl(c, 1, A64_X2, not_bp_comp);
        a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_complete));
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_NE, not_bp_comp);
        a64_ldr64(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_cb));
        a64_cmp_rr(c, 1, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_NE, not_bp_comp);

        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -80);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str64(c, A64_X2, A64_SP, 24);
        a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_str64(c, A64_X11, A64_SP, 64);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_mov_rr(c, 1, A64_X3, A64_X2);
        a64_mov_rr(c, 0, A64_X2, A64_X1);
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_complete_ctor);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr64(c, A64_X2, A64_SP, 24);
        a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_ldr64(c, A64_X11, A64_SP, 64);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 80);

        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, not_bp_comp);
        a64_b_cond_lbl(c, A64_CC_GT, bp_exc);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
        a64_ret(c);
        tb_bind_label(c, bp_exc);
        a64_mov_ri32(c, A64_X0, 1);
        a64_ret(c);

        tb_bind_label(c, not_bp_comp);
    }

    /* Fast Path C: Direct BLR into compiled constructor jc->entry (or 21B Class.create wrapper) */
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, try_wrap_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, try_wrap_lbl);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, ctor_t2_tramp);
    tb_bind_label(c, ctor_after_t2);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_mov_ri32(c, A64_X13, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_cmp_ri(c, 0, A64_X12, TJIT_FLAG_FAST_CALL);
    a64_b_cond_lbl(c, A64_CC_NE, try_wrap_lbl);
    a64_mov_rr(c, 1, A64_X7, A64_X10); /* X7 = callee = p */
    a64_b_lbl(c, common_chk_lbl);

    /* 21-byte Class.create() wrapper forwarding */
    tb_bind_label(c, try_wrap_lbl);
    a64_cmp_rr(c, 1, A64_X6, A64_X10);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_cbz_lbl(c, 1, A64_X2, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, wrap_cb));
    a64_cmp_rr(c, 1, A64_X12, A64_X11);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, property_ic_epoch));
    a64_cbz_lbl(c, 1, A64_X12, slow_lbl);
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_epoch));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, ctor_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    /* proto = p->prop[cache->proto_slot] */
    a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, proto_slot));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X13, 4);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X12, 0);
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, proto_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    /* ifo = proto->prop[cache->init_slot] */
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_slot));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X13, 4);
    a64_ldp_jsval(c, A64_X7, A64_X15, A64_X12, 0); /* X7 = ifo */
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_fn_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldrh(c, A64_X12, A64_X7, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X12, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    /* Verify Function.prototype.apply unchanged */
    a64_ldr64(c, A64_X14, A64_TJIT_CTX, (int64_t)offsetof(JSContext, function_proto));
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, fproto_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, apply_slot));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X13, 4);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X12, 0);
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, cached_apply_fn));
    a64_cmp_rr(c, 1, A64_X14, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X11, A64_X7, (int64_t)offsetof(JSObject, u.func.function_bytecode));
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, wrap_t2_tramp);
    tb_bind_label(c, wrap_after_t2);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_mov_ri32(c, A64_X13, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_cmp_ri(c, 0, A64_X12, TJIT_FLAG_FAST_CALL);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

    /* Common eligibility checks: X10 = p, X6 = nt_obj, X7 = callee (p or ifo), X11 = cb, X8 = jc */
    tb_bind_label(c, common_chk_lbl);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_tbnz_lbl(c, A64_X12, 3, slow_lbl); /* TJIT_FLAG_HAS_FCLOSURE == 8 (bit 3) */
    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
    a64_cmp_ri(c, 0, A64_X13, 24);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    {
        int32_t need_copy = tb_new_label(c), copy_ok = tb_new_label(c);
        a64_ldrh(c, A64_X14, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X14);
        a64_b_cond_lbl(c, A64_CC_LO, need_copy);
        a64_cmp_rr(c, 1, A64_X7, A64_X10);
        a64_b_cond_lbl(c, A64_CC_EQ, copy_ok);
        a64_tbnz_lbl(c, A64_X12, 4, copy_ok); /* TJIT_FLAG_NO_PUT_ARG == 16 (bit 4) */
        tb_bind_label(c, need_copy);
        a64_add_rr(c, 0, A64_X15, A64_X13, A64_X14);
        a64_cmp_ri(c, 0, A64_X15, 24);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
        tb_bind_label(c, copy_ok);
    }
    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, stack_size));
    a64_cmp_ri(c, 0, A64_X13, 16);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
    a64_cmp_rr(c, 1, A64_X13, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

    /* Stack limit + interrupt_counter check */
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_add_ri(c, 1, A64_X12, A64_X12, 3072 * TJIT_STACK_MARGIN_SCALE);
    a64_mov_sp(c, A64_X13, A64_SP);
    a64_cmp_rr(c, 1, A64_X13, A64_X12);
    a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

    /* Allocate 1024B constructor frame */
    a64_sub_ri(c, 1, A64_SP, A64_SP, CTOR_FRAME);
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_mov_sp(c, A64_FP, A64_SP);

    a64_str64(c, A64_X1, A64_SP, OFF_ARGC);
    a64_str64(c, A64_X9, A64_SP, OFF_ARGV);
    a64_str64(c, A64_X10, A64_SP, OFF_P);
    a64_str64(c, A64_TJIT_ST, A64_SP, OFF_CALLER_ST);
    a64_str64(c, A64_X5, A64_SP, OFF_CALLER_PC);
    a64_str64(c, A64_X11, A64_SP, OFF_CB);
    a64_str64(c, A64_X8, A64_SP, OFF_JC);
    a64_str64(c, A64_X7, A64_SP, OFF_CALLEE);
    a64_cmp_rr(c, 1, A64_X7, A64_X10);
    a64_cset(c, 0, A64_X12, A64_CC_NE);
    a64_str32(c, A64_X12, A64_SP, OFF_IS_WRAP);
    a64_str64(c, A64_X2, A64_SP, OFF_CACHE);
    a64_str64(c, A64_X6, A64_SP, OFF_NT);

    /* Allocate `this_obj` (skipped for derived constructors!) */
    {
        int32_t do_base_alloc = tb_new_label(c);
        int32_t alloc_done = tb_new_label(c);
        a64_ldrb(c, A64_X12, A64_X11, (int64_t)bf->fb_derived_off);
        a64_mov_ri32(c, A64_X13, bf->fb_derived_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, do_base_alloc);
        a64_mov_ri32(c, A64_X12, 1);
        a64_str32(c, A64_X12, A64_SP, OFF_IS_DERIVED);
        a64_str64(c, A64_XZR, A64_SP, OFF_THIS);
        a64_b_lbl(c, alloc_done);

        tb_bind_label(c, do_base_alloc);
        a64_str32(c, A64_XZR, A64_SP, OFF_IS_DERIVED);

#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(ENABLE_DUMPS) &&    \
    !defined(QJS_DEBUGGER)
        {
            int32_t c_alloc_lbl = tb_new_label(c);
            int32_t try_mono_empty = tb_new_label(c);
            int32_t way_loop_lbl = tb_new_label(c);
            int32_t way_hit_lbl = tb_new_label(c);
            int32_t have_fsh_lbl = tb_new_label(c);
            int32_t pop_bkt_lbl = tb_new_label(c);
            int32_t try_ext_pool = tb_new_label(c);
            int32_t obj_popped = tb_new_label(c);
            int32_t p_clr_lp = tb_new_label(c);
            int32_t p_clr_dn = tb_new_label(c);

            a64_cbz_lbl(c, 1, A64_X2, c_alloc_lbl);
            a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_state));
            a64_sxtb(c, 0, A64_X12, A64_X12);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, try_mono_empty);

            {
                int32_t vr0_ok = tb_new_label(c);
                a64_ldrb(c, A64_X12, A64_X2,
                         (int64_t)offsetof(TJitCtorCache, bp_has_field_init_vref));
                a64_cbz_lbl(c, 0, A64_X12, vr0_ok);
                a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
                a64_cbz_lbl(c, 1, A64_X12, c_alloc_lbl);
                a64_ldr64(c, A64_X12, A64_X12, 0);
                a64_cbz_lbl(c, 1, A64_X12, c_alloc_lbl);
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSVarRef, pvalue));
                a64_ldr32(c, A64_X12, A64_X12, 8);
                a64_cmp_ri(c, 0, A64_X12, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
                tb_bind_label(c, vr0_ok);
            }
            a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_has_ext));
            a64_cbnz_lbl(c, 0, A64_X12, c_alloc_lbl);
            a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, final_cnt));
            a64_cbz_lbl(c, 0, A64_X12, c_alloc_lbl);
            a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_cb));
            a64_cmp_rr(c, 1, A64_X13, A64_X11);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

            /* X3 = rt; verify malloc_limit == 0 && final_epoch == property_ic_epoch != 0 */
            a64_ldr64(c, A64_X3, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
            a64_cbnz_lbl(c, 1, A64_X13, c_alloc_lbl);
            a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(JSRuntime, property_ic_epoch));
            a64_cbz_lbl(c, 1, A64_X13, c_alloc_lbl);
            a64_ldr64(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, final_epoch));
            a64_cmp_rr(c, 1, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

            /* Match nt_obj->shape across final_nt_shapes[0 .. final_cnt - 1] */
            a64_ldr64(c, A64_X13, A64_X6, (int64_t)offsetof(JSObject, shape));
            a64_movz(c, 0, A64_X14, 0, 0); /* w = 0 */
            tb_bind_label(c, way_loop_lbl);
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 3);
            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(TJitCtorCache, final_nt_shapes));
            a64_cmp_rr(c, 1, A64_X15, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, way_hit_lbl);
            a64_add_ri(c, 0, A64_X14, A64_X14, 1);
            a64_cmp_rr(c, 0, A64_X14, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, way_loop_lbl);
            a64_b_lbl(c, c_alloc_lbl);

            tb_bind_label(c, way_hit_lbl);
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 1);
            a64_ldrh(c, A64_X15, A64_X15, (int64_t)offsetof(TJitCtorCache, final_proto_slots));
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X15, A64_X12);
            a64_b_cond_lbl(c, A64_CC_HS, c_alloc_lbl);
            a64_ldr64(c, A64_X12, A64_X6, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X12, A64_X12, A64_X15, 4);
            a64_ldp_jsval(c, A64_X0, A64_X15, A64_X12, 0);
            a64_cmn_ri(c, 0, A64_X15, 1);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 3);
            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(TJitCtorCache, final_protos));
            a64_cmp_rr(c, 1, A64_X0, A64_X15);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

            /* X4 = target JSShape*, W0 = bkt (< 5) */
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 3);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(TJitCtorCache, final_shapes));
            a64_cbnz_lbl(c, 1, A64_X4, have_fsh_lbl);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(TJitCtorCache, empty_shapes));
            a64_cbz_lbl(c, 1, A64_X4, c_alloc_lbl);
            tb_bind_label(c, have_fsh_lbl);
            a64_add_rr(c, 1, A64_X15, A64_X2, A64_X14);
            a64_ldrb(c, A64_X0, A64_X15, (int64_t)offsetof(TJitCtorCache, final_bkts));
            a64_cmp_ri(c, 0, A64_X0, 5);
            a64_b_cond_lbl(c, A64_CC_HS, c_alloc_lbl);

            /* Pop JSObject* from jrt->obj_pool[bkt..min(bkt+2,4)] or jrt->obj_pool_ext[..] (X3 = rt, X4 = shape, W0 = bkt) */
            tb_bind_label(c, pop_bkt_lbl);
            a64_ldr64(c, A64_X12, A64_X3, (int64_t)offsetof(JSRuntime, tjit_rt));
            a64_cbz_lbl(c, 1, A64_X12, c_alloc_lbl);
            {
                int32_t try_bkt_loop = tb_new_label(c);
                int32_t next_bkt_lbl = tb_new_label(c);
                /* W5 = max_sb = min(bkt + 2, 4) (X5 already saved in OFF_CALLER_PC) */
                a64_add_ri(c, 0, A64_X5, A64_X0, 2);
                a64_mov_ri32(c, A64_X13, 4);
                a64_cmp_ri(c, 0, A64_X5, 4);
                a64_csel(c, 0, A64_X5, A64_X13, A64_X5, A64_CC_HI);

                tb_bind_label(c, try_bkt_loop);
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool_n));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X0, 2);
                a64_ldr32(c, A64_X14, A64_X13, 0);
                a64_cbz_lbl(c, 0, A64_X14, try_ext_pool);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X13, 0);
                a64_lsl_ri(c, 1, A64_X15, A64_X0, 14); /* bkt * 2048 * 8 */
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool));
                a64_add_rr(c, 1, A64_X13, A64_X13, A64_X15);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X14, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_b_lbl(c, obj_popped);

                tb_bind_label(c, try_ext_pool);
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool_ext_n));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X0, 2);
                a64_ldr32(c, A64_X14, A64_X13, 0);
                a64_cbz_lbl(c, 0, A64_X14, next_bkt_lbl);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X13, 0);
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool_ext));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X0, 3);
                a64_ldr64(c, A64_X13, A64_X13, 0);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X14, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_b_lbl(c, obj_popped);

                tb_bind_label(c, next_bkt_lbl);
                a64_add_ri(c, 0, A64_X0, A64_X0, 1);
                a64_cmp_rr(c, 0, A64_X0, A64_X5);
                a64_b_cond_lbl(c, A64_CC_LS, try_bkt_loop);
                a64_b_lbl(c, c_alloc_lbl);
            }

            /* Initialize X0 (JSObject*) with X4 (JSShape*) and link onto rt->gc_obj_list */
            tb_bind_label(c, obj_popped);
#ifdef QJS_PROPERTY_IC
            {
                int32_t pw_ok = tb_new_label(c);
                a64_ldrb(c, A64_X12, A64_X4, (int64_t)offsetof(JSShape, is_hashed));
                a64_tbz_lbl(c, A64_X12, 6, pw_ok);
                a64_mov_ri32(c, A64_X13, (int32_t)(uint8_t)~JS_IC_PROTO_WEAK);
                a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
                a64_strb(c, A64_X12, A64_X4, (int64_t)offsetof(JSShape, is_hashed));
                a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(JSShape, proto));
                a64_ldr32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X12, A64_X12, 1);
                a64_str32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, pw_ok);
            }
#endif
            a64_mov_ri32(c, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_ldr32(c, A64_X12, A64_X4, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X4, A64_QJS_REF_COUNT_OFF);
            a64_str64(c, A64_X4, A64_X0, (int64_t)offsetof(JSObject, shape));

            a64_ldr32(c, A64_X12, A64_X4, (int64_t)offsetof(JSShape, prop_count));
            a64_cbz_lbl(c, 0, A64_X12, p_clr_dn);
            a64_ldr64(c, A64_X13, A64_X0, (int64_t)offsetof(JSObject, prop));
            a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
            tb_bind_label(c, p_clr_lp);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, p_clr_lp);
            tb_bind_label(c, p_clr_dn);

            a64_add_ri(c, 1, A64_X12, A64_X3, (int64_t)offsetof(JSRuntime, gc_obj_list));
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(struct list_head, prev));
            a64_str64(c, A64_X12, A64_X0, (int64_t)offsetof(struct list_head, next));
            a64_str64(c, A64_X13, A64_X0, (int64_t)offsetof(struct list_head, prev));
            a64_str64(c, A64_X0, A64_X13, (int64_t)offsetof(struct list_head, next));
            a64_str64(c, A64_X0, A64_X12, (int64_t)offsetof(struct list_head, prev));
            a64_str64(c, A64_X0, A64_SP, OFF_THIS);
            a64_b_lbl(c, alloc_done);

            /* Dynamic constructor mono_empty_shape + init_prop_cap pool pop (bp_state < 0) */
            tb_bind_label(c, try_mono_empty);
            {
                int32_t mb0 = tb_new_label(c), mb1 = tb_new_label(c);
                int32_t mb2 = tb_new_label(c), mb3 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, 0);
                a64_b_cond_lbl(c, A64_CC_GE, c_alloc_lbl);
                a64_ldr64(c, A64_X4, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_empty_shape));
                a64_cbz_lbl(c, 1, A64_X4, c_alloc_lbl);
                a64_ldr64(c, A64_X3, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X13, A64_X3,
                          (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
                a64_cbnz_lbl(c, 1, A64_X13, c_alloc_lbl);
                a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(JSRuntime, property_ic_epoch));
                a64_cbz_lbl(c, 1, A64_X13, c_alloc_lbl);
                a64_ldr64(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_epoch));
                a64_cmp_rr(c, 1, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

                a64_ldr64(c, A64_X13, A64_X6, (int64_t)offsetof(JSObject, shape));
                a64_ldr64(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_nt_shape));
                a64_cmp_rr(c, 1, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
                a64_ldrh(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_proto_slot));
                a64_ldr32(c, A64_X15, A64_X13, (int64_t)offsetof(JSShape, prop_count));
                a64_cmp_rr(c, 0, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_HS, c_alloc_lbl);
                a64_ldr64(c, A64_X13, A64_X6, (int64_t)offsetof(JSObject, prop));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X14, 4);
                a64_ldp_jsval(c, A64_X14, A64_X15, A64_X13, 0);
                a64_cmn_ri(c, 0, A64_X15, 1);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
                a64_ldr64(c, A64_X15, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_proto));
                a64_cmp_rr(c, 1, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

                a64_ldrh(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_prop_cap));
                a64_cmp_ri(c, 0, A64_X13, 28);
                a64_b_cond_lbl(c, A64_CC_HI, c_alloc_lbl);
                a64_cmp_ri(c, 0, A64_X13, 2);
                a64_b_cond_lbl(c, A64_CC_LS, mb0);
                a64_cmp_ri(c, 0, A64_X13, 4);
                a64_b_cond_lbl(c, A64_CC_LS, mb1);
                a64_cmp_ri(c, 0, A64_X13, 8);
                a64_b_cond_lbl(c, A64_CC_LS, mb2);
                a64_cmp_ri(c, 0, A64_X13, 16);
                a64_b_cond_lbl(c, A64_CC_LS, mb3);
                a64_mov_ri32(c, A64_X0, 4);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb0);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb1);
                a64_mov_ri32(c, A64_X0, 1);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb2);
                a64_mov_ri32(c, A64_X0, 2);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb3);
                a64_mov_ri32(c, A64_X0, 3);
                a64_b_lbl(c, pop_bkt_lbl);
            }

            tb_bind_label(c, c_alloc_lbl);
        }
#endif
        /* Heap / cold allocation fallback: tjit_asm_ctor_alloc_this(st, nt_obj, p, cache) */
        a64_ldr64(c, A64_X5, A64_SP, OFF_CALLER_PC);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_ldr64(c, A64_X1, A64_SP, OFF_NT);
        a64_ldr64(c, A64_X2, A64_SP, OFF_P);
        a64_ldr64(c, A64_X3, A64_SP, OFF_CACHE);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_ctor_alloc_this);
        a64_cbz_lbl(c, 1, A64_X0, alloc_exc_lbl);
        a64_str64(c, A64_X0, A64_SP, OFF_THIS);

        tb_bind_label(c, alloc_done);
    }

    /* Reload saved registers & root wrapper callee if needed */
    a64_ldr64(c, A64_X1, A64_SP, OFF_ARGC);
    a64_ldr64(c, A64_X9, A64_SP, OFF_ARGV);
    a64_ldr64(c, A64_X10, A64_SP, OFF_CALLEE);
    a64_ldr64(c, A64_X11, A64_SP, OFF_CB);
    a64_ldr64(c, A64_X8, A64_SP, OFF_JC);
    {
        int32_t no_root = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X12, no_root);
        a64_ldr32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, no_root);
    }

    /* Set up arg_buf & var_buf (including under-applied pad_args or mutable-arg wrapper copy) */
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    {
        int32_t c_under_init = tb_new_label(c);
        int32_t c_no_copy = tb_new_label(c);
        int32_t c_ptrs_done = tb_new_label(c);

        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, c_under_init);
        a64_ldr32(c, A64_X15, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X15, c_no_copy);
        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 4, c_under_init); /* !TJIT_FLAG_NO_PUT_ARG */

        tb_bind_label(c, c_no_copy);
        a64_str32(c, A64_X13, A64_SP, OFF_NDEC);
        a64_add_ri(c, 1, A64_X6, A64_SP, OFF_VAR);
        a64_str64(c, A64_X6, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X9, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, arg_buf));
        a64_cbz_lbl(c, 0, A64_X13, c_ptrs_done);
        {
            int32_t vlp = tb_new_label(c);
            tb_bind_label(c, vlp);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X6, 0);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X13, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_NE, vlp);
        }
        a64_b_lbl(c, c_ptrs_done);

        tb_bind_label(c, c_under_init);
        {
            int32_t cp_min_ok = tb_new_label(c);
            int32_t cp_pad = tb_new_label(c);
            int32_t cp_lp = tb_new_label(c);
            int32_t pad_lp = tb_new_label(c);

            a64_add_rr(c, 0, A64_X15, A64_X12, A64_X13); /* total = arg_count + var_count */
            a64_str32(c, A64_X15, A64_SP, OFF_NDEC);
            a64_add_ri(c, 1, A64_X6, A64_SP, OFF_VAR);
            a64_str64(c, A64_X6, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, arg_buf));
            a64_add_ext64(c, A64_X7, A64_X6, A64_X12, 4);
            a64_str64(c, A64_X7, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, var_buf));

            /* copy_n = min(argc, arg_count) */
            a64_mov_rr(c, 0, A64_X5, A64_X1);
            a64_cmp_rr(c, 0, A64_X5, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LS, cp_min_ok);
            a64_mov_rr(c, 0, A64_X5, A64_X12);
            tb_bind_label(c, cp_min_ok);

            a64_sub_rr(c, 0, A64_X15, A64_X15, A64_X5);
            a64_cbz_lbl(c, 0, A64_X5, cp_pad);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            tb_bind_label(c, cp_lp);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X5, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cp_lp);

            tb_bind_label(c, cp_pad);
            a64_cbz_lbl(c, 0, A64_X15, c_ptrs_done);
            tb_bind_label(c, pad_lp);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X6, 0);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X15, A64_X15, 1);
            a64_b_cond_lbl(c, A64_CC_NE, pad_lp);
        }
        tb_bind_label(c, c_ptrs_done);
    }

    /* Populate zero-JSStackFrame TJitState cst */
    a64_str64(c, A64_XZR, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, sf));
    a64_emit_populate_cst_core(c, OFF_CST, OFF_STACK, 0);
    {
        int32_t th_obj = tb_new_label(c), th_done = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_SP, OFF_THIS);
        a64_cbnz_lbl(c, 1, A64_X12, th_obj);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, this_obj));
        a64_b_lbl(c, th_done);
        tb_bind_label(c, th_obj);
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, this_obj));
        tb_bind_label(c, th_done);
    }
    {
        int32_t nt_wrap = tb_new_label(c), nt_done = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbnz_lbl(c, 0, A64_X12, nt_wrap);
        a64_ldr64(c, A64_X12, A64_SP, OFF_NT);
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, new_target));
        a64_b_lbl(c, nt_done);
        tb_bind_label(c, nt_wrap);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, new_target));
        tb_bind_label(c, nt_done);
    }

    /* Direct call into constructor compiled entry */
    a64_add_ri(c, 1, A64_X0, A64_SP, OFF_CST);
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
    a64_blr(c, A64_X15);

    a64_ldr32(c, A64_X12, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, exit_kind));
    a64_cbnz_lbl(c, 0, A64_X12, exc_lbl);

    a64_emit_unlink_lazy_sf(c, OFF_CST);

    /* Unroot wrapper callee if OFF_IS_WRAP != 0 */
    {
        int32_t no_unroot = tb_new_label(c), unroot_slow = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X12, no_unroot);
        a64_ldr64(c, A64_X10, A64_SP, OFF_CALLEE);
        a64_ldr32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_LE, unroot_slow);
        a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, no_unroot);
        tb_bind_label(c, unroot_slow);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X10);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        tb_bind_label(c, no_unroot);
    }

    /* Decref var_buf (and padded arg_buf if copied) */
    a64_ldr32(c, A64_X13, A64_SP, OFF_NDEC);
    a64_cbz_lbl(c, 0, A64_X13, free_var_done);
    a64_add_ri(c, 1, A64_X12, A64_SP, OFF_VAR);
    a64_emit_stub_decref_loop(c, free_var_cold);
    tb_bind_label(c, free_var_done);

    /* ECMAScript constructor return value resolution */
    {
        int32_t ret_derived = tb_new_label(c);
        int32_t ret_is_obj = tb_new_label(c);
        int32_t ret_discard = tb_new_label(c);
        int32_t ret_done = tb_new_label(c);

        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_DERIVED);
        a64_cbnz_lbl(c, 0, A64_X12, ret_derived);
        a64_ldr32(c, A64_X13, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, result) + 8);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbnz_lbl(c, 0, A64_X12, ret_discard);
        a64_cmn_ri(c, 0, A64_X13, 1); /* JS_TAG_OBJECT */
        a64_b_cond_lbl(c, A64_CC_EQ, ret_is_obj);

        tb_bind_label(c, ret_discard);
        a64_cmn_ri(c, 0, A64_X13, 9);
        a64_b_cond_lbl(c, A64_CC_LO, ret_done);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_add_ri(c, 1, A64_X1, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, result));
        a64_mov_ri32(c, A64_X2, 1);
        a64_call_abs(c, a64_free_vals_fn_addr(jrt));
        a64_b_lbl(c, ret_done);

        tb_bind_label(c, ret_is_obj);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_ldr64(c, A64_X1, A64_SP, OFF_THIS);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        tb_bind_label(c, ret_derived);
        a64_ldr64(c, A64_X12, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, result));
        a64_str64(c, A64_X12, A64_SP, OFF_THIS);

        tb_bind_label(c, ret_done);
    }

    /* Release func_obj (OFF_P) + new_target (OFF_NT) */
    {
        int32_t p_diff = tb_new_label(c), p_slow = tb_new_label(c), p_done = tb_new_label(c);
        a64_ldr64(c, A64_X10, A64_SP, OFF_P);
        a64_ldr64(c, A64_X6, A64_SP, OFF_NT);
        a64_cmp_rr(c, 1, A64_X10, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, p_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LE, p_slow);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 2);
        a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, p_done);

        tb_bind_label(c, p_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, p_slow);
        a64_ldr32(c, A64_X13, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_LE, p_slow);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, p_done);

        tb_bind_label(c, p_slow);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_ldr64(c, A64_X1, A64_SP, OFF_ARGV);
        a64_sub_ri(c, 1, A64_X1, A64_X1, 32);
        a64_mov_ri32(c, A64_X2, 2);
        a64_call_abs(c, a64_free_vals_fn_addr(jrt));
        tb_bind_label(c, p_done);
    }

    /* Release call_argv[0 .. argc - 1] */
    a64_ldr32(c, A64_X13, A64_SP, OFF_ARGC);
    a64_cbz_lbl(c, 0, A64_X13, free_args_done);
    a64_ldr64(c, A64_X12, A64_SP, OFF_ARGV);
    a64_emit_stub_decref_loop(c, free_args_cold);
    tb_bind_label(c, free_args_done);

    /* Learn cache->init_prop_cap from final this_obj->shape->prop_size (<= 32) */
    a64_ldr64(c, A64_X0, A64_SP, OFF_THIS);
    {
        int32_t skip_cap = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_DERIVED);
        a64_cbnz_lbl(c, 0, A64_X12, skip_cap);
        a64_ldr64(c, A64_X2, A64_SP, OFF_CACHE);
        a64_cbz_lbl(c, 1, A64_X2, skip_cap);
        a64_ldr64(c, A64_X12, A64_X0, (int64_t)offsetof(JSObject, shape));
        a64_ldr32(c, A64_X12, A64_X12, (int64_t)offsetof(JSShape, prop_size));
        a64_cmp_ri(c, 0, A64_X12, 32);
        a64_b_cond_lbl(c, A64_CC_HI, skip_cap);
        a64_ldrh(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_prop_cap));
        a64_cmp_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_LS, skip_cap);
        a64_strh(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, init_prop_cap));
        tb_bind_label(c, skip_cap);
    }

    /* Store final object at call_argv[-2], update X21 = call_argv - 16 */
    a64_ldr64(c, A64_X9, A64_SP, OFF_ARGV);
    a64_mov_ri64(c, A64_X1, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, CTOR_FRAME);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    /* Cold out-of-line C frees */
    tb_bind_label(c, free_var_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_b_lbl(c, free_var_done);

    tb_bind_label(c, free_args_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_b_lbl(c, free_args_done);

    /* Exception unwind */
    tb_bind_label(c, exc_lbl);
    a64_add_ri(c, 1, A64_X0, A64_SP, OFF_CST);
    a64_add_ri(c, 1, A64_X1, A64_SP, OFF_STACK);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    {
        int32_t exc_no_wrap = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X12, exc_no_wrap);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_ldr64(c, A64_X1, A64_SP, OFF_CALLEE);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        tb_bind_label(c, exc_no_wrap);
    }
    a64_ldr64(c, A64_X1, A64_SP, OFF_THIS);
    a64_cbz_lbl(c, 1, A64_X1, alloc_exc_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    tb_bind_label(c, alloc_exc_lbl);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, CTOR_FRAME);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    /* Cold Tier-2 upgrade trampoline for direct_ctor_stub */
    tb_bind_label(c, ctor_t2_tramp);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, ctor_after_t2);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -80);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_stp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_str64(c, A64_X11, A64_SP, 64);
    a64_mov_rr(c, 1, A64_X0, A64_X10);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
    a64_mov_rr(c, 1, A64_X8, A64_X0);
    a64_ldp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_ldr64(c, A64_X11, A64_SP, 64);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 80);
    a64_cbz_lbl(c, 1, A64_X8, try_wrap_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, try_wrap_lbl);
    a64_b_lbl(c, ctor_after_t2);

    /* Cold Tier-2 upgrade trampoline for Class.create() wrapper's initialize() */
    tb_bind_label(c, wrap_t2_tramp);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, wrap_after_t2);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -80);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_stp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_stp64(c, A64_X11, A64_X7, A64_SP, 64);
    a64_mov_rr(c, 1, A64_X0, A64_X7);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
    a64_mov_rr(c, 1, A64_X8, A64_X0);
    a64_ldp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_ldp64(c, A64_X11, A64_X7, A64_SP, 64);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 80);
    a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
    a64_b_lbl(c, wrap_after_t2);

    /* Slow Fallback: sync st->sp & st->pc, lazy-init st->sf, call tjit_slow_call_ctor */
    tb_bind_label(c, slow_lbl);
    {
        int32_t sf_ok_lbl = tb_new_label(c);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -32);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbnz_lbl(c, 1, A64_X12, sf_ok_lbl);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str64(c, A64_X2, A64_SP, 24);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr64(c, A64_X2, A64_SP, 24);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_ldr64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        tb_bind_label(c, sf_ok_lbl);
        a64_add_ri(c, 1, A64_X13, A64_X5, 1);
        a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_slow_call_ctor);
        a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
        a64_ret(c);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_direct_ctor_stub");
    tb_free(&buf);
    if (rx)
        jrt->direct_ctor_stub = rx;
    return rx;
}

/* ============================================================================
 * 6. Object-Literal Pre-Scanner, Pooled Object-Literal Allocator RX Stub,
 *    Zero-C-Frame Sync Generator OP_for_of_next Resume RX Stub & BP Ctor Helpers
 * ============================================================================ */

typedef TJitObjLitPlan A64ObjLitPlan;

static void a64_prescan_objlit_sites(const uint8_t *bc, uint32_t bc_len, const uint8_t *boundaries,
                                     A64ObjLitPlan **out_plans, TJitObjLitSite **out_sites,
                                     uint32_t *out_cnt)
{
    *out_plans = NULL;
    *out_sites = NULL;
    *out_cnt = 0;
#ifdef QJS_PROPERTY_IC
    uint32_t cap = 0;
    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            break;
        if (op == OP_object)
            cap++;
        p += (uint32_t)sz;
    }
    if (cap == 0 || cap > 512u)
        return;

    A64ObjLitPlan *plans = (A64ObjLitPlan *)malloc(cap * sizeof(A64ObjLitPlan));
    uint8_t *acyc = (uint8_t *)calloc(cap, 1);
    if (!plans || !acyc) {
        free(plans);
        free(acyc);
        return;
    }

    uint32_t cnt = 0;
    for (uint32_t p = 0; p < bc_len && cnt < cap;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            break;
        uint8_t is_acyc = 0;
        if (op == OP_object &&
            tjit_scan_objlit_ex(bc, bc_len, boundaries, p, &plans[cnt], &is_acyc)) {
            int overlap = 0;
            for (uint32_t prev = 0; prev < cnt && !overlap; prev++) {
                for (uint32_t a = 0; a < plans[prev].count && !overlap; a++) {
                    for (uint32_t b2 = 0; b2 < plans[cnt].count; b2++) {
                        if (plans[prev].def_pos[a] == plans[cnt].def_pos[b2]) {
                            overlap = 1;
                            break;
                        }
                    }
                }
            }
            if (!overlap) {
                acyc[cnt] = is_acyc;
                cnt++;
            }
        }
        p += (uint32_t)sz;
    }

    if (cnt == 0) {
        free(plans);
        free(acyc);
        return;
    }

    TJitObjLitSite *sites = (TJitObjLitSite *)calloc(cnt, sizeof(TJitObjLitSite));
    if (!sites) {
        free(plans);
        free(acyc);
        return;
    }
    for (uint32_t i = 0; i < cnt; i++) {
        sites[i].count = plans[i].count;
        sites[i].is_acyclic = acyc[i];
        for (uint32_t k = 0; k < plans[i].count; k++)
            sites[i].atoms[k] = plans[i].atoms[k];
        if (plans[i].count == 0u) {
            uint32_t np = plans[i].obj_pos + 1u;
            if (np < bc_len && !(boundaries[np >> 3] & (uint8_t)(1u << (np & 7u)))) {
                int nop = bc[np];
                int nsz = tc_opcode_size(nop);
                int32_t loc_idx = -1;
                if (nop >= OP_put_loc0 && nop <= OP_put_loc3)
                    loc_idx = nop - OP_put_loc0;
                else if (nop == OP_put_loc8)
                    loc_idx = bc[np + 1u];
                else if (nop == OP_put_loc)
                    loc_idx = (int32_t)get_u16(bc + np + 1u);
                else if (nop >= OP_set_loc0 && nop <= OP_set_loc3)
                    loc_idx = nop - OP_set_loc0;
                else if (nop == OP_set_loc8)
                    loc_idx = bc[np + 1u];
                else if (nop == OP_set_loc)
                    loc_idx = (int32_t)get_u16(bc + np + 1u);
                if (loc_idx >= 0 && nsz > 0) {
                    uint32_t reads = 0u, puts = 0u, pel = 0u;
                    for (uint32_t spc = np + (uint32_t)nsz; spc < bc_len;) {
                        int sop = bc[spc];
                        int ssz = tc_opcode_size(sop);
                        if (ssz <= 0 || spc + (uint32_t)ssz > bc_len)
                            break;
                        int32_t gidx = -1, widx = -1;
                        if (sop >= OP_get_loc0 && sop <= OP_get_loc3)
                            gidx = sop - OP_get_loc0;
                        else if (sop == OP_get_loc8)
                            gidx = bc[spc + 1u];
                        else if (sop == OP_get_loc)
                            gidx = (int32_t)get_u16(bc + spc + 1u);
                        else if (sop >= OP_put_loc0 && sop <= OP_put_loc3)
                            widx = sop - OP_put_loc0;
                        else if (sop == OP_put_loc8)
                            widx = bc[spc + 1u];
                        else if (sop == OP_put_loc)
                            widx = (int32_t)get_u16(bc + spc + 1u);
                        else if (sop == OP_put_field)
                            puts++;
                        else if (sop == OP_put_array_el)
                            pel++;
                        if (gidx == loc_idx)
                            reads++;
                        if (widx == loc_idx)
                            break;
                        spc += (uint32_t)ssz;
                    }
                    if (reads > 0u && (puts > 0u || pel > 0u)) {
                        uint32_t est = (reads > 1u) ? (reads - 1u) : 1u;
                        if (pel > 0u && est < 4u)
                            est = 4u;
                        sites[i].pool_bkt = (est <= 2u)   ? 1u
                                            : (est <= 4u) ? 2u
                                            : (est <= 8u) ? 3u
                                                          : 4u;
                    }
                } else if (nop == OP_put_field && nsz > 0) {
                    for (uint32_t spc = np + (uint32_t)nsz; spc < bc_len;) {
                        int sop = bc[spc];
                        int ssz = tc_opcode_size(sop);
                        if (ssz <= 0 || spc + (uint32_t)ssz > bc_len)
                            break;
                        if (sop == OP_put_array_el) {
                            sites[i].pool_bkt = 2u;
                            break;
                        }
                        spc += (uint32_t)ssz;
                    }
                }
            }
        }
    }
    free(acyc);
    *out_plans = plans;
    *out_sites = sites;
    *out_cnt = cnt;
#else
    (void)bc;
    (void)bc_len;
    (void)boundaries;
#endif
}

/* Pooled Object-Literal Allocator RX Stub:
 *   Inputs:
 *     X1  = TJitObjLitSite *site
 *     X20 = JSContext *ctx (A64_TJIT_CTX)
 *     X21 = JSValue *sp    (A64_TJIT_SP)
 *   Outputs:
 *     W0 = 0 : Hit (allocated & initialized JSObject pushed at [X21], X21 += 16)
 *     W0 = 1 : Miss (zero side effects; caller invokes tjit_fast_objlit_alloc) */
static uint8_t *tjit_a64_ensure_objlit_alloc_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->objlit_alloc_stub)
        return jrt->objlit_alloc_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t nozero_entry_lbl = tb_new_label(c), common_entry_lbl = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);
    int32_t b0_lbl = tb_new_label(c);
    int32_t have_bkt_lbl = tb_new_label(c), try_ext_lbl = tb_new_label(c);
    int32_t popped_lbl = tb_new_label(c), clr_lp_lbl = tb_new_label(c),
            clr_dn_lbl = tb_new_label(c);

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    size_t ext_boff = bf->obj_ext_off, f32_boff = bf->obj_tflags32_off;
    uint8_t ext_bval = bf->obj_ext_mask, f32_bmask = bf->obj_tflags32_mask;

    /* Entry 1 (`objlit_alloc_stub`): W3 = 0 (zero-clear prop[0..prop_count-1]) */
    a64_bti_c(c);
    a64_movz(c, 0, A64_X3, 0, 0);
    a64_b_lbl(c, common_entry_lbl);

    /* Entry 2 (`objlit_alloc_nozero_stub`): W3 = 1 (caller fills all prop[0..count-1] via returned X2 = p->prop) */
    tb_bind_label(c, nozero_entry_lbl);
    a64_bti_c(c);
    a64_mov_ri32(c, A64_X3, 1);

    tb_bind_label(c, common_entry_lbl);
    /* 1. Validate site->shape, site->realm == ctx, ctx->class_proto[OBJECT] == site->proto, !PROTO_WEAK */
    a64_ldr64(c, A64_X10, A64_X1, (int64_t)offsetof(TJitObjLitSite, shape));
    a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
    a64_ldr64(c, A64_X11, A64_X1, (int64_t)offsetof(TJitObjLitSite, realm));
    a64_cmp_rr(c, 1, A64_X11, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X11, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
    a64_ldp_jsval(c, A64_X11, A64_X12, A64_X11, (int32_t)(JS_CLASS_OBJECT * sizeof(JSValue)));
    a64_cmn_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X13, A64_X1, (int64_t)offsetof(TJitObjLitSite, proto));
    a64_cmp_rr(c, 1, A64_X11, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* 2. Check rt->fast_pool_ok && rt->malloc_state.malloc_limit == 0, O(1) site->pool_bkt lookup */
    if (jrt->owner_rt)
        a64_mov_ri64(c, A64_X8, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        a64_ldr64(c, A64_X8, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(JSRuntime, fast_pool_ok));
    a64_cbz_lbl(c, 0, A64_X12, miss_lbl);
    a64_ldr64(c, A64_X12, A64_X8, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
    a64_cbnz_lbl(c, 1, A64_X12, miss_lbl);
    a64_mov_ri64(c, A64_X9, (uint64_t)(uintptr_t)jrt);

    int32_t popped_zero_lbl = tb_new_label(c), not_zero_lbl = tb_new_label(c);
    a64_ldrb(c, A64_X12, A64_X1, (int64_t)offsetof(TJitObjLitSite, pool_bkt));
    a64_cbnz_lbl(c, 0, A64_X12, not_zero_lbl);
    a64_ldr32(c, A64_X15, A64_X9, (int64_t)offsetof(TJitRuntime, prom_obj_pool_n));
    a64_cbz_lbl(c, 0, A64_X15, b0_lbl);
    a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
    a64_str32(c, A64_X15, A64_X9, (int64_t)offsetof(TJitRuntime, prom_obj_pool_n));
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, prom_obj_pool));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X15, 3);
    a64_ldr64(c, A64_X0, A64_X14, 0);
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_b_lbl(c, popped_zero_lbl);

    tb_bind_label(c, not_zero_lbl);
    a64_cmp_ri(c, 0, A64_X12, 5);
    a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
    a64_sub_ri(c, 0, A64_X13, A64_X12, 1);
    a64_b_lbl(c, have_bkt_lbl);
    tb_bind_label(c, b0_lbl);
    a64_movz(c, 0, A64_X13, 0, 0);
    tb_bind_label(c, have_bkt_lbl);

    /* 3. Pop JSObject* from jrt->obj_pool[bkt] or jrt->obj_pool_ext[bkt] (with bucket-stealing) into X0 */
    int32_t pop_bkt_lp = tb_new_label(c), got_ext_lbl = tb_new_label(c);
    a64_movz(c, 0, A64_X11, 0, 0);
    tb_bind_label(c, pop_bkt_lp);
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool_n));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X13, 2);
    a64_ldr32(c, A64_X15, A64_X14, 0);
    a64_cbz_lbl(c, 0, A64_X15, try_ext_lbl);
    a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
    a64_str32(c, A64_X15, A64_X14, 0);
    a64_lsl_ri(c, 1, A64_X12, A64_X13, 14); /* bkt * 2048 * 8 */
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool));
    a64_add_rr(c, 1, A64_X14, A64_X14, A64_X12);
    a64_add_ext64(c, A64_X14, A64_X14, A64_X15, 3);
    a64_ldr64(c, A64_X0, A64_X14, 0);
    a64_b_lbl(c, popped_lbl);

    tb_bind_label(c, try_ext_lbl);
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool_ext_n));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X13, 2);
    a64_ldr32(c, A64_X15, A64_X14, 0);
    a64_cbnz_lbl(c, 0, A64_X15, got_ext_lbl);
    a64_cmp_ri(c, 0, A64_X13, 4);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_cmp_ri(c, 0, A64_X11, 2);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
    a64_add_ri(c, 0, A64_X11, A64_X11, 1);
    a64_b_lbl(c, pop_bkt_lp);
    tb_bind_label(c, got_ext_lbl);
    a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
    a64_str32(c, A64_X15, A64_X14, 0);
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool_ext));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X13, 3);
    a64_ldr64(c, A64_X14, A64_X14, 0);
    a64_add_ext64(c, A64_X14, A64_X14, A64_X15, 3);
    a64_ldr64(c, A64_X0, A64_X14, 0);

    /* 4. Initialize JSObject header, flags, shape & prop[0..prop_count-1], link into GC list */
    int32_t fix_pw_lbl = tb_new_label(c), pw_done_lbl = tb_new_label(c);
    int32_t clr_many_lbl = tb_new_label(c), clr_tail_lbl = tb_new_label(c);
    tb_bind_label(c, popped_lbl);
    tb_bind_label(c, popped_zero_lbl);
    a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, is_hashed));
    a64_tbnz_lbl(c, A64_X12, 6, fix_pw_lbl); /* JS_IC_PROTO_WEAK == 0x40 (bit 6) */
    tb_bind_label(c, pw_done_lbl);
    a64_mov_ri32(c, A64_X12, gc_byte_val);
    a64_strb(c, A64_X12, A64_X0, gc_byte_off);
    a64_mov_ri32(c, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_mov_ri32(c, A64_X12, ext_bval);
    a64_strb(c, A64_X12, A64_X0, (int64_t)ext_boff);
    a64_ldrb(c, A64_X12, A64_X0, (int64_t)f32_boff);
    a64_mov_ri32(c, A64_X13, f32_bmask);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_strb(c, A64_X12, A64_X0, (int64_t)f32_boff);
    a64_mov_ri32(c, A64_X12, JS_CLASS_OBJECT);
    a64_strh(c, A64_X12, A64_X0, (int64_t)offsetof(JSObject, class_id));

    a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_str64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, shape));
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, first_weak_ref));
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, u.opaque));

    a64_ldr64(c, A64_X2, A64_X0, (int64_t)offsetof(JSObject, prop)); /* Return X2 = p->prop */
    a64_cbnz_lbl(c, 0, A64_X3, clr_dn_lbl);
    a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, prop_count));
    a64_cbz_lbl(c, 0, A64_X12, clr_dn_lbl);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    a64_cmp_ri(c, 0, A64_X12, 4);
    a64_b_cond_lbl(c, A64_CC_HI, clr_many_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 0);
    a64_cmp_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_EQ, clr_dn_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 16);
    a64_cmp_ri(c, 0, A64_X12, 2);
    a64_b_cond_lbl(c, A64_CC_EQ, clr_dn_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 32);
    a64_cmp_ri(c, 0, A64_X12, 3);
    a64_b_cond_lbl(c, A64_CC_EQ, clr_dn_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 48);
    tb_bind_label(c, clr_dn_lbl);

    a64_add_ri(c, 1, A64_X12, A64_X8, (int64_t)offsetof(JSRuntime, gc_obj_list));
    a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X12, A64_X0, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X13, A64_X0, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X0, A64_X13, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X0, A64_X12, (int64_t)offsetof(struct list_head, prev));

    a64_mov_ri64(c, A64_X12, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X0, A64_X12, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, fix_pw_lbl);
    a64_mov_ri32(c, A64_X13, (int32_t)(uint8_t)~JS_IC_PROTO_WEAK);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_strb(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, is_hashed));
    a64_ldr64(c, A64_X13, A64_X10, (int64_t)offsetof(JSShape, proto));
    a64_ldr32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(c, pw_done_lbl);

    tb_bind_label(c, clr_many_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 0);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 16);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 32);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 48);
    a64_add_ri(c, 1, A64_X13, A64_X2, 64);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 4);
    a64_cmp_ri(c, 0, A64_X12, 2);
    a64_b_cond_lbl(c, A64_CC_LO, clr_tail_lbl);
    tb_bind_label(c, clr_lp_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 0);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 16);
    a64_add_ri(c, 1, A64_X13, A64_X13, 32);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 2);
    a64_cmp_ri(c, 0, A64_X12, 2);
    a64_b_cond_lbl(c, A64_CC_HS, clr_lp_lbl);
    a64_cbz_lbl(c, 0, A64_X12, clr_dn_lbl);
    tb_bind_label(c, clr_tail_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 0);
    a64_b_lbl(c, clr_dn_lbl);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_objlit_alloc_stub");
    if (rx) {
        jrt->objlit_alloc_stub = rx;
        jrt->objlit_alloc_nozero_stub = rx + buf.labels[nozero_entry_lbl];
    }
    tb_free(&buf);
    return rx;
#else
    return NULL;
#endif
}

/* Pure-ASM Sync Generator OP_for_of_next Resume RX Stub (0 C frames on steady yield!):
 *   Inputs:
 *     X0  = JSObject *go (class_id == JS_CLASS_GENERATOR verified)
 *     X1  = JSValue *(sp + off_b)
 *     W2  = int offset (-3 - (int32_t)depth)
 *     X3  = const uint8_t *after_pc (bc + pos + 2)
 *     X19 = caller TJitState *st, X20 = JSContext *ctx, X21 = caller sp
 *   Outputs:
 *     W0 =  0 : Yielded/completed (sp[0] = val, sp[1] = done; caller advances X21)
 *     W0 =  1 : Slow fallback (caller invokes tjit_slow_for_of_next)
 *     W0 = -1 : Exception thrown */
static uint8_t *tjit_a64_ensure_gen_for_of_next_stub(TJitRuntime *jrt);

/* Blueprint Constructor Helpers for AArch64 Tier-2 Inline Boilerplate Constructors */
static JSObject *a64_fast_pop_bp_obj(JSContext *ctx, JSShape *fsh, int bkt_flags)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return NULL;
#endif
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) ||
                 rt->malloc_state.malloc_limit != 0))
        return NULL;
    int acyclic_old = (bkt_flags >> 3) & 1;
    int bkt = bkt_flags & 7;
    static const uint8_t bkt_caps[5] = {2u, 4u, 8u, 16u, 28u};
    uint32_t acap = bkt_caps[bkt];
    if (unlikely((uint32_t)fsh->prop_size > acap))
        return NULL;
    JSObject *obj;
    if (likely(jrt->obj_pool_n[bkt] > 0)) {
        obj = (JSObject *)jrt->obj_pool[bkt][--jrt->obj_pool_n[bkt]];
        TJIT_ASAN_UNPOISON(obj, sizeof(JSObject));
    } else if (jrt->obj_pool_ext_n[bkt] > 0) {
        uint32_t ext_n = jrt->obj_pool_ext_n[bkt];
        uint32_t batch = ext_n > 2048u ? 2048u : ext_n;
        memcpy(jrt->obj_pool[bkt], &jrt->obj_pool_ext[bkt][ext_n - batch], batch * sizeof(void *));
        jrt->obj_pool_ext_n[bkt] = ext_n - batch;
        jrt->obj_pool_n[bkt] = batch - 1u;
        obj = (JSObject *)jrt->obj_pool[bkt][batch - 1u];
        TJIT_ASAN_UNPOISON(obj, sizeof(JSObject));
    } else {
        uint8_t init_tflags = 0;
        size_t need_bytes = sizeof(JSObject) + sizeof(JSProperty) * acap + 256u;
        if (unlikely(rt->malloc_state.malloc_size + need_bytes > rt->malloc_gc_threshold))
            return NULL;
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
        if (acap <= 16u) {
            size_t inl_bytes = qjs_inline_property_offset(0) + (size_t)acap * sizeof(JSProperty);
            obj = (JSObject *)js_malloc_rt(rt, inl_bytes);
            if (unlikely(!obj))
                return NULL;
            obj->turbo_obj_flags = 0;
            obj->prop = qjs_inline_property_initialize(obj, fsh, 0, inl_bytes);
            init_tflags = 32u;
        } else
#endif
        {
            obj = (JSObject *)js_malloc_rt(rt, sizeof(JSObject));
            if (unlikely(!obj))
                return NULL;
            obj->prop = (JSProperty *)js_malloc_rt(rt, sizeof(JSProperty) * acap);
            if (unlikely(!obj->prop)) {
                js_free_rt(rt, obj);
                return NULL;
            }
        }
        obj->class_id = JS_CLASS_OBJECT;
        obj->extensible = true;
        obj->free_mark = 0;
        obj->is_exotic = 0;
        obj->fast_array = 0;
        obj->is_constructor = 0;
        obj->is_uncatchable_error = 0;
        obj->tmp_mark = 0;
        obj->is_HTMLDDA = 0;
        obj->is_prototype = 0;
        obj->turbo_obj_flags = init_tflags;
        obj->first_weak_ref = NULL;
        obj->u.opaque = NULL;
    }
    obj->shape = js_dup_shape(fsh);
    JS_REF_COUNT(obj) = 1;
    if (bkt_flags & 16) {
        for (int k = 0; k < fsh->prop_count; k++)
            obj->prop[k].u.value = JS_UNDEFINED;
    }
    add_gc_object(rt, &obj->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    (void)acyclic_old;
    return obj;
}

static uint8_t *tjit_a64_build_str_key_get_stub_common(TJitRuntime *jrt, int is_el2)
{
    if (!jrt)
        return NULL;
    if (!is_el2 && jrt->a64_str_key_get_stub)
        return jrt->a64_str_key_get_stub;
    if (is_el2 && jrt->a64_get_el2_stub)
        return jrt->a64_get_el2_stub;
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);

    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_sym = tb_new_label(c), try_sbi = tb_new_label(c), call_c = tb_new_label(c);
    int32_t dict_int_try = tb_new_label(c);
    int32_t commit_all = tb_new_label(c), miss_lbl = tb_new_label(c);
    const int64_t ht_off4_p1 = (int64_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    JSString ds_mask, ds_val, ds_sym, ds_gsym;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    memset(&ds_sym, 0, sizeof(ds_sym));
    ds_sym.atom_type = JS_ATOM_TYPE_SYMBOL;
    memset(&ds_gsym, 0, sizeof(ds_gsym));
    ds_gsym.atom_type = JS_ATOM_TYPE_GLOBAL_SYMBOL;
    uint32_t at_mask = 0, at_val = 0, sym_at_val = 0, gsym_at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);
    memcpy(&sym_at_val, (const uint8_t *)&ds_sym + 4, 4);
    memcpy(&gsym_at_val, (const uint8_t *)&ds_gsym + 4, 4);

    a64_bti_c(c);
    a64_ldp_jsval(c, A64_X9, A64_X1, A64_TJIT_SP, -16);
    a64_cbz_lbl(c, 0, A64_X1,
                dict_int_try); /* JS_TAG_INT == 0: fast dict-int / sparse-array path */
    a64_mov_ri32(c, A64_X2, JS_TAG_STRING);
    a64_cmp_rr(c, 0, A64_X1, A64_X2);
    a64_b_cond_lbl(c, A64_CC_NE, try_sym);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
    a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    {
        int32_t try_sk = tb_new_label(c);
        int32_t drop_obj1 = tb_new_label(c), after_obj = tb_new_label(c),
                drop_str1 = tb_new_label(c);
        uint8_t *rec_obj_st = tjit_a64_ensure_recycle_rc1_obj_stub(jrt);

        int32_t exotic_arr_lbl = !is_el2 ? tb_new_label(c) : call_c;
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)tjit_bf_layout()->obj_exotic_off);
        a64_mov_ri32(c, A64_X5, tjit_bf_layout()->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X5);
        a64_b_cond_lbl(c, A64_CC_NE, exotic_arr_lbl);
        if (!is_el2) {
            int32_t arr_idx_ok = tb_new_label(c);
            int32_t after_exotic_arr = tb_new_label(c);
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            JSString d_km_a, d_kn_a;
            memset(&d_km_a, 0, sizeof(d_km_a));
            d_km_a.kind = 3;
            memset(&d_kn_a, 0, sizeof(d_kn_a));
            d_kn_a.kind = JS_STRING_KIND_NORMAL;
            uint32_t km_ma = 0, kn_va = 0;
            memcpy(&km_ma, (const uint8_t *)&d_km_a + 4, 4);
            memcpy(&kn_va, (const uint8_t *)&d_kn_a + 4, 4);

            a64_b_lbl(c, after_exotic_arr);
            tb_bind_label(c, exotic_arr_lbl);
            a64_ldrh(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrb(c, A64_X4, A64_X8, (int64_t)fa_o);
            a64_mov_ri32(c, A64_X5, (int32_t)fa_m);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_ldr32(c, A64_X6, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X6, 1);
            a64_b_cond_lbl(c, A64_CC_LE, call_c);
            a64_ldr32(c, A64_X7, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X7, 1);
            a64_b_cond_lbl(c, A64_CC_LE, call_c);
            a64_ldr32(c, A64_X4, A64_X9, 0);
            a64_sub_ri(c, 0, A64_X5, A64_X4, 1);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);
            a64_ldr32(c, A64_X4, A64_X9, 4);
            a64_mov_ri32(c, A64_X3, (int32_t)km_ma);
            a64_and_rr(c, 0, A64_X4, A64_X4, A64_X3);
            a64_mov_ri32(c, A64_X3, (int32_t)kn_va);
            a64_cmp_rr(c, 0, A64_X4, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrb(c, A64_X2, A64_X9, (int64_t)sizeof(JSString));
            a64_sub_ri(c, 0, A64_X2, A64_X2, '0');
            a64_cmp_ri(c, 0, A64_X2, 9);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);
            a64_cbz_lbl(c, 0, A64_X5, arr_idx_ok);
            a64_cbz_lbl(c, 0, A64_X2, call_c);
            a64_ldrb(c, A64_X4, A64_X9, (int64_t)sizeof(JSString) + 1);
            a64_sub_ri(c, 0, A64_X4, A64_X4, '0');
            a64_cmp_ri(c, 0, A64_X4, 9);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);
            a64_mov_ri32(c, A64_X3, 10);
            a64_mul_rr(c, 0, A64_X2, A64_X2, A64_X3);
            a64_add_rr(c, 0, A64_X2, A64_X2, A64_X4);

            tb_bind_label(c, arr_idx_ok);
            a64_ldr32(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, call_c);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X2, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_ldr32(c, A64_X7, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
            a64_str32(c, A64_X7, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_ldr32(c, A64_X6, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X6, A64_X6, 1);
            a64_str32(c, A64_X6, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
            tb_bind_label(c, after_exotic_arr);
        }
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));

        if (icache) {
            int32_t ic_unset = tb_new_label(c);
            a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X3, 1);
            a64_b_cond_lbl(c, A64_CC_LE, try_sk);
            a64_ldr32(c, A64_X4, A64_X9, 4);
            a64_mov_ri32(c, A64_X5, (int32_t)at_mask);
            a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
            a64_mov_ri32(c, A64_X5, (int32_t)at_val);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);

            int32_t ic_have_ksh = tb_new_label(c);
            const int32_t oproto_off_a64 = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
            a64_mov_rr(c, 1, A64_X3, A64_X10);
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cbnz_lbl(c, 0, A64_X4, ic_have_ksh);
            a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
            a64_cbz_lbl(c, 1, A64_X4, ic_have_ksh);
            a64_ldp_jsval(c, A64_X4, A64_X5, A64_X4, oproto_off_a64);
            a64_cmn_ri(c, 0, A64_X5, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, ic_have_ksh);
            a64_ldr64(c, A64_X5, A64_X10, (int64_t)offsetof(JSShape, proto));
            a64_cmp_rr(c, 1, A64_X5, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, ic_have_ksh);
            a64_add_ri(c, 1, A64_X3, A64_X4, 1);
            tb_bind_label(c, ic_have_ksh);

            a64_lsr_ri(c, 1, A64_X11, A64_X3, 5);
            a64_lsr_ri(c, 1, A64_X12, A64_X9, 4);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
            a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
            a64_cmp_rr(c, 1, A64_X11, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
            a64_cmp_rr(c, 1, A64_X11, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
            a64_cmp_rr(c, 0, A64_X14, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, try_sk);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
            a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
            a64_ldr64(c, A64_X4, A64_X4, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X12, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, ic_unset);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
            a64_cmp_rr(c, 0, A64_X15, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_cmp_rr(c, 0, A64_X4, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr32(c, A64_X4, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
            a64_mov_ri32(c, A64_X5, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);

            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, ic_unset);
            a64_cmn_ri(c, 0, A64_X12, 2); /* 0xFFFFFFFEu */
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X4, try_sk);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, mega_epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_b_lbl(c, commit_all);
        }

        /* X3: Pure-ASM AArch64 sk_cache lookup for NORMAL / SLICE / INDIRECT (len <= 32, OWN / PROTO / UNSET) */
        tb_bind_label(c, try_sk);
        {
            int32_t sl_k = tb_new_label(c), ind_k = tb_new_label(c), have_sb = tb_new_label(c);
            int32_t h_rdy = tb_new_label(c), h_lp = tb_new_label(c), h_xor = tb_new_label(c);
            int32_t le16 = tb_new_label(c), lt8 = tb_new_label(c), lt4 = tb_new_label(c),
                    b_ok = tb_new_label(c);
            int32_t neg_chk = tb_new_label(c), proto_chk = tb_new_label(c),
                    neg_emp = tb_new_label(c);
            JSString d_at2, d_km, d_kn, d_ks, d_ki;
            memset(&d_at2, 0, sizeof(d_at2));
            d_at2.atom_type = 2;
            memset(&d_km, 0, sizeof(d_km));
            d_km.kind = 3;
            memset(&d_kn, 0, sizeof(d_kn));
            d_kn.kind = JS_STRING_KIND_NORMAL;
            memset(&d_ks, 0, sizeof(d_ks));
            d_ks.kind = JS_STRING_KIND_SLICE;
            memset(&d_ki, 0, sizeof(d_ki));
            d_ki.kind = JS_STRING_KIND_INDIRECT;
            uint32_t at2_m = 0, km_m = 0, kn_v = 0, ks_v = 0, ki_v = 0;
            memcpy(&at2_m, (const uint8_t *)&d_at2 + 4, 4);
            memcpy(&km_m, (const uint8_t *)&d_km + 4, 4);
            memcpy(&kn_v, (const uint8_t *)&d_kn + 4, 4);
            memcpy(&ks_v, (const uint8_t *)&d_ks + 4, 4);
            memcpy(&ki_v, (const uint8_t *)&d_ki + 4, 4);

            a64_ldr32(c, A64_X2, A64_X9, 0);
            a64_cmp_ri(c, 0, A64_X2, (int32_t)TJIT_SK_INLINE_MAX);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);

            a64_ldr32(c, A64_X3, A64_X9, 4);
            a64_mov_ri32(c, A64_X4, (int32_t)at2_m);
            a64_tst_rr(c, 0, A64_X3, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_mov_ri32(c, A64_X4, (int32_t)km_m);
            a64_and_rr(c, 0, A64_X5, A64_X3, A64_X4);
            a64_mov_ri32(c, A64_X6, (int32_t)kn_v);
            a64_cmp_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, sl_k);
            a64_add_ri(c, 1, A64_X7, A64_X9, (int64_t)sizeof(JSString));
            a64_b_lbl(c, have_sb);

            tb_bind_label(c, sl_k);
            a64_mov_ri32(c, A64_X6, (int32_t)ks_v);
            a64_cmp_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, ind_k);
            a64_ldr64(c, A64_X7, A64_X9,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
            a64_ldr32(c, A64_X11, A64_X7, 4);
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X4);
            a64_mov_ri32(c, A64_X6, (int32_t)kn_v);
            a64_cmp_rr(c, 0, A64_X11, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X11, A64_X9,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
            a64_add_ri(c, 1, A64_X7, A64_X7, (int64_t)sizeof(JSString));
            a64_add_rr(c, 1, A64_X7, A64_X7, A64_X11);
            a64_b_lbl(c, have_sb);

            tb_bind_label(c, ind_k);
            a64_mov_ri32(c, A64_X6, (int32_t)ki_v);
            a64_cmp_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X7, A64_X9, (int64_t)sizeof(JSString));

            tb_bind_label(c, have_sb);
            a64_mov_ri32(c, A64_X4, JS_ATOM_HASH_MASK);
            a64_and_rr(c, 0, A64_X3, A64_X3, A64_X4);
            a64_cbnz_lbl(c, 0, A64_X3, h_rdy);
            a64_mov_ri32(c, A64_X3, JS_ATOM_TYPE_STRING);
            a64_cbz_lbl(c, 0, A64_X2, h_xor);
            a64_mov_rr(c, 1, A64_X11, A64_X7);
            a64_mov_rr(c, 0, A64_X12, A64_X2);
            a64_mov_ri32(c, A64_X13, 263);
            tb_bind_label(c, h_lp);
            a64_mul_rr(c, 0, A64_X3, A64_X3, A64_X13);
            a64_ldrb(c, A64_X14, A64_X11, 0);
            a64_add_rr(c, 0, A64_X3, A64_X3, A64_X14);
            a64_add_ri(c, 1, A64_X11, A64_X11, 1);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, h_lp);
            tb_bind_label(c, h_xor);
            a64_mov_ri32(c, A64_X11, (int32_t)0x61c88647u);
            a64_mul_rr(c, 0, A64_X11, A64_X11, A64_X2);
            a64_eor_rr(c, 0, A64_X3, A64_X3, A64_X11);
            a64_and_rr(c, 0, A64_X3, A64_X3, A64_X4);
            a64_ldr32(c, A64_X11, A64_X9, 4);
            a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X3);
            a64_str32(c, A64_X11, A64_X9, 4);

            tb_bind_label(c, h_rdy);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)jrt);
            a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(TJitRuntime, sk_cache));
            a64_cbz_lbl(c, 1, A64_X13, call_c);
            a64_lsr_ri(c, 1, A64_X11, A64_X10, 5);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X3);
            a64_lsr_ri(c, 0, A64_X12, A64_X3, 11);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_SK_CACHE_SIZE - 1u));
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_addsub_sreg(c, 1, 0, 0, A64_X11, A64_X11, A64_X11, 0, 2); /* * 5 */
            a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 4); /* * 80 -> X13 = se */

            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, shape));
            a64_cmp_rr(c, 1, A64_X11, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, hash));
            a64_cmp_rr(c, 0, A64_X11, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrh(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, len));
            a64_cmp_rr(c, 0, A64_X11, A64_X2);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrh(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, has_inline_key));
            a64_cbz_lbl(c, 0, A64_X11, call_c);

            a64_cbz_lbl(c, 0, A64_X2, b_ok);
            a64_add_ri(c, 1, A64_X14, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, key_bytes));
            a64_cmp_ri(c, 0, A64_X2, 16);
            a64_b_cond_lbl(c, A64_CC_LS, le16);
            a64_ldr64(c, A64_X4, A64_X7, 0);
            a64_ldr64(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X4, A64_X7, 8);
            a64_ldr64(c, A64_X5, A64_X14, 8);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldr64(c, A64_X4, A64_X11, -16);
            a64_ldr64(c, A64_X5, A64_X12, -16);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X4, A64_X11, -8);
            a64_ldr64(c, A64_X5, A64_X12, -8);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_b_lbl(c, b_ok);

            tb_bind_label(c, le16);
            a64_cmp_ri(c, 0, A64_X2, 8);
            a64_b_cond_lbl(c, A64_CC_LO, lt8);
            a64_ldr64(c, A64_X4, A64_X7, 0);
            a64_ldr64(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldr64(c, A64_X4, A64_X11, -8);
            a64_ldr64(c, A64_X5, A64_X12, -8);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_b_lbl(c, b_ok);

            tb_bind_label(c, lt8);
            a64_cmp_ri(c, 0, A64_X2, 4);
            a64_b_cond_lbl(c, A64_CC_LO, lt4);
            a64_ldr32(c, A64_X4, A64_X7, 0);
            a64_ldr32(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldr32(c, A64_X4, A64_X11, -4);
            a64_ldr32(c, A64_X5, A64_X12, -4);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_b_lbl(c, b_ok);

            tb_bind_label(c, lt4);
            a64_ldrb(c, A64_X4, A64_X7, 0);
            a64_ldrb(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldrb(c, A64_X4, A64_X11, -1);
            a64_ldrb(c, A64_X5, A64_X12, -1);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_lsr_ri(c, 0, A64_X11, A64_X2, 1);
            a64_add_rr(c, 1, A64_X7, A64_X7, A64_X11);
            a64_add_rr(c, 1, A64_X14, A64_X14, A64_X11);
            a64_ldrb(c, A64_X4, A64_X7, 0);
            a64_ldrb(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);

            tb_bind_label(c, b_ok);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, slot));
            a64_cmn_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_EQ, neg_chk);
            a64_tbnz_lbl(c, A64_X12, 31, proto_chk);

            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X12, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, call_c);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, atom));
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X4, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
            a64_mov_ri32(c, A64_X5, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, proto_chk);
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X4, call_c);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_prop_cnt));
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_del_cnt));
            a64_lsl_ri(c, 1, A64_X5, A64_X5, 32);
            a64_orr_rr(c, 1, A64_X4, A64_X4, A64_X5);
            a64_ubfm(c, 0, A64_X12, A64_X12, 0, 30);
            a64_ldr64(c, A64_X15, A64_X4, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, neg_chk);
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_epoch));
            a64_cbz_lbl(c, 1, A64_X4, call_c);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_prop_cnt));
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, deleted_prop_count));
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_del_cnt));
            a64_cmp_rr(c, 0, A64_X11, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_cbz_lbl(c, 0, A64_X4, neg_emp);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X4);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X4);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, atom));
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            tb_bind_label(c, neg_emp);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
        }

        tb_bind_label(c, commit_all);
        if (is_el2) {
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_b_lbl(c, after_obj);
        } else {
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LE, drop_obj1);
            a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
            a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
        }
        tb_bind_label(c, after_obj);
        a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X3, 1);
        a64_b_cond_lbl(c, A64_CC_LE, drop_str1);
        a64_sub_ri(c, 0, A64_X3, A64_X3, 1);
        a64_str32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);

        tb_bind_label(c, drop_obj1);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 32);
        a64_stp64(c, A64_X8, A64_X9, A64_SP, 0);
        a64_str64(c, A64_X30, A64_SP, 16);
        if (rec_obj_st) {
            int32_t obj_c = tb_new_label(c);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X3, A64_X8);
            a64_call_stub_ptr(c, jrt, rec_obj_st);
            a64_cbz_lbl(c, 0, A64_X3, obj_c);
            a64_ldr64(c, A64_X9, A64_SP, 8);
            a64_ldr64(c, A64_X30, A64_SP, 16);
            a64_add_ri(c, 1, A64_SP, A64_SP, 32);
            a64_b_lbl(c, after_obj);
            tb_bind_label(c, obj_c);
            a64_ldr64(c, A64_X8, A64_SP, 0);
        }
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X8);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        a64_ldr64(c, A64_X9, A64_SP, 8);
        a64_ldr64(c, A64_X30, A64_SP, 16);
        a64_add_ri(c, 1, A64_SP, A64_SP, 32);
        a64_b_lbl(c, after_obj);

        tb_bind_label(c, drop_str1);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 16);
        a64_stp64(c, A64_X9, A64_X30, A64_SP, 0);
        a64_ldr64(c, A64_X0, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_movz(c, 0, A64_X2, 0, 0);
        a64_call_abs(c, (uint64_t)(uintptr_t)js_hybrid_drop_string1);
        a64_ldr64(c, A64_X30, A64_SP, 8);
        a64_add_ri(c, 1, A64_SP, A64_SP, 16);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
    }

    /* AC3: Pure-ASM AArch64 JS_TAG_SYMBOL bracket lookup (OWN + Array/Object PROTO + UNSET via 4-way mega_cache) */
    tb_bind_label(c, try_sym);
    {
        int32_t sym_gsym_lk = tb_new_label(c), sym_at_lp = tb_new_label(c),
                sym_at_ok = tb_new_label(c);
        int32_t sm_w1 = tb_new_label(c), sm_w2 = tb_new_label(c), sm_w3 = tb_new_label(c);
        int32_t sm_hit = tb_new_label(c), sm_pu = tb_new_label(c), sm_cold = tb_new_label(c),
                sm_cold_miss = tb_new_label(c);
        size_t exo_off = tjit_bf_layout()->obj_exotic_off;
        uint8_t exo_mask = tjit_bf_layout()->obj_exotic_mask;

        a64_mov_ri32(c, A64_X2, JS_TAG_SYMBOL);
        a64_cmp_rr(c, 0, A64_X1, A64_X2);
        a64_b_cond_lbl(c, A64_CC_NE, try_sbi);
        a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -32);
        a64_cmn_ri(c, 0, A64_X2, 1); /* JS_TAG_OBJECT == -1 */
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr32(c, A64_X2, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);

        /* P1a: O(1) 1-probe (JSShape*, Symbol*) istr_cache lookup before 4-way mega_cache! */
        if (icache) {
            int32_t sym_ic_miss = tb_new_label(c), sym_ic_unset = tb_new_label(c);
            a64_ldrb(c, A64_X4, A64_X8, (int64_t)exo_off);
            a64_mov_ri32(c, A64_X5, exo_mask);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
            int32_t sym_ic_have_ksh = tb_new_label(c);
            const int32_t sym_oproto_off_a64 = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
            a64_mov_rr(c, 1, A64_X3, A64_X10);
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cbnz_lbl(c, 0, A64_X4, sym_ic_have_ksh);
            a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
            a64_cbz_lbl(c, 1, A64_X4, sym_ic_have_ksh);
            a64_ldp_jsval(c, A64_X4, A64_X5, A64_X4, sym_oproto_off_a64);
            a64_cmn_ri(c, 0, A64_X5, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_have_ksh);
            a64_ldr64(c, A64_X5, A64_X10, (int64_t)offsetof(JSShape, proto));
            a64_cmp_rr(c, 1, A64_X5, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_have_ksh);
            a64_add_ri(c, 1, A64_X3, A64_X4, 1);
            tb_bind_label(c, sym_ic_have_ksh);

            a64_lsr_ri(c, 1, A64_X11, A64_X3, 5);
            a64_lsr_ri(c, 1, A64_X12, A64_X9, 4);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
            a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
            a64_cmp_rr(c, 1, A64_X11, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
            a64_cmp_rr(c, 1, A64_X11, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
            a64_cmp_rr(c, 0, A64_X14, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, sym_ic_miss);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
            a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
            a64_ldr64(c, A64_X4, A64_X4, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X12, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, sym_ic_unset);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
            a64_cmp_rr(c, 0, A64_X15, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_cmp_rr(c, 0, A64_X4, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr32(c, A64_X4, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
            a64_mov_ri32(c, A64_X5, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, sym_ic_unset);
            a64_cmn_ri(c, 0, A64_X12, 2); /* 0xFFFFFFFEu */
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X4, sym_ic_miss);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, mega_epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, sym_ic_miss);
        }

        a64_ldr32(c, A64_X4, A64_X9, 4);
        a64_mov_ri32(c, A64_X5, (int32_t)at_mask);
        a64_and_rr(c, 0, A64_X5, A64_X4, A64_X5);
        a64_mov_ri32(c, A64_X6, (int32_t)gsym_at_val);
        a64_cmp_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_EQ, sym_gsym_lk);
        a64_mov_ri32(c, A64_X6, (int32_t)sym_at_val);
        a64_cmp_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr32(c, A64_X3, A64_X9, (int64_t)offsetof(JSString, hash_next));
        a64_b_lbl(c, sym_at_ok);

        tb_bind_label(c, sym_gsym_lk);
        a64_mov_ri32(c, A64_X5, JS_ATOM_HASH_MASK);
        a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
        a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr32(c, A64_X5, A64_X15, (int64_t)offsetof(JSRuntime, atom_hash_size));
        a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
        a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
        a64_ldr64(c, A64_X6, A64_X15, (int64_t)offsetof(JSRuntime, atom_hash));
        a64_add_ext64(c, A64_X6, A64_X6, A64_X4, 2);
        a64_ldr32(c, A64_X3, A64_X6, 0);
        a64_ldr64(c, A64_X7, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
        tb_bind_label(c, sym_at_lp);
        a64_cbz_lbl(c, 0, A64_X3, miss_lbl);
        a64_add_ext64(c, A64_X6, A64_X7, A64_X3, 3);
        a64_ldr64(c, A64_X6, A64_X6, 0);
        a64_cmp_rr(c, 1, A64_X6, A64_X9);
        a64_b_cond_lbl(c, A64_CC_EQ, sym_at_ok);
        a64_ldr32(c, A64_X3, A64_X6, (int64_t)offsetof(JSString, hash_next));
        a64_b_lbl(c, sym_at_lp);

        tb_bind_label(c, sym_at_ok);
        a64_tbnz_lbl(c, A64_X3, 31, miss_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
        if (!mcache) {
            a64_b_lbl(c, sm_cold);
        } else {
            a64_lsr_ri(c, 1, A64_X12, A64_X10, 5);
            a64_mov_ri32(c, A64_X13, (int32_t)0x9e3779b1u);
            a64_mul_rr(c, 0, A64_X13, A64_X13, A64_X3);
            a64_eor_rr(c, 0, A64_X12, A64_X12, A64_X13);
            a64_mov_ri32(c, A64_X13, (int32_t)(TJIT_MEGA_CACHE_SIZE - 4u));
            a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)mcache);
            a64_addsub_sreg(c, 1, 0, 0, A64_X12, A64_X14, A64_X12, 0, 5);

            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_w1);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, sm_hit);

            tb_bind_label(c, sm_w1);
            a64_add_ri(c, 1, A64_X12, A64_X12, 32);
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_w2);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, sm_hit);

            tb_bind_label(c, sm_w2);
            a64_add_ri(c, 1, A64_X12, A64_X12, 32);
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_w3);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, sm_hit);

            tb_bind_label(c, sm_w3);
            a64_add_ri(c, 1, A64_X12, A64_X12, 32);
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_cold);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, sm_cold);

            tb_bind_label(c, sm_hit);
            a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(TJitMegaEntry, slot));
            a64_ldrh(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, prs_off4));
            a64_cmp_ri(c, 0, A64_X14, (int64_t)TJIT_MEGA_KIND_PROTO);
            a64_b_cond_lbl(c, A64_CC_HS, sm_pu);

            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X13, A64_X15);
            a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X13);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X13);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_cmp_rr(c, 1, A64_X14, A64_X15);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X14, 2);
            a64_ldr32(c, A64_X5, A64_X15, 4);
            a64_cmp_rr(c, 0, A64_X5, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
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
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, sm_pu);
            {
                int32_t sm_exo_ok = tb_new_label(c), sm_unset = tb_new_label(c);
                a64_ldrb(c, A64_X5, A64_X8, (int64_t)exo_off);
                a64_mov_ri32(c, A64_X6, exo_mask);
                a64_tst_rr(c, 0, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_EQ, sm_exo_ok);
                a64_tbnz_lbl(c, A64_X3, 31, miss_lbl);
                a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, sm_exo_ok);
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
                a64_b_cond_lbl(c, A64_CC_EQ, sm_exo_ok);
                a64_sub_ri(c, 0, A64_X6, A64_X6, 'a');
                a64_cmp_ri(c, 0, A64_X6, 25);
                a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
                tb_bind_label(c, sm_exo_ok);

                a64_ldr64(c, A64_X5, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X5, A64_X5, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
                a64_cbz_lbl(c, 1, A64_X5, miss_lbl);
                a64_ldr64(c, A64_X6, A64_X12, (int64_t)offsetof(TJitMegaEntry, epoch));
                a64_cmp_rr(c, 1, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
                a64_cmp_ri(c, 0, A64_X14, (int64_t)TJIT_MEGA_KIND_UNSET);
                a64_b_cond_lbl(c, A64_CC_EQ, sm_unset);
                a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(TJitMegaEntry, holder));
                a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSObject, prop));
                a64_add_ext64(c, A64_X15, A64_X15, A64_X13, 4);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
                a64_b_lbl(c, commit_all);

                tb_bind_label(c, sm_unset);
                a64_movz(c, 1, A64_X0, 0, 0);
                a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
                a64_b_lbl(c, commit_all);
            }
        }

        tb_bind_label(c, sm_cold);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 48);
        a64_stp64(c, A64_X8, A64_X9, A64_SP, 0);
        a64_str64(c, A64_X30, A64_SP, 16);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X8);
        a64_mov_rr(c, 0, A64_X2, A64_X3);
        a64_movz(c, 1, A64_X3, 0, 0);
        a64_movz(c, 0, A64_X4, 0, 0);
        a64_add_ri(c, 1, A64_X5, A64_SP, 32);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_portable_mega_bric_get);
        a64_ldp64(c, A64_X8, A64_X9, A64_SP, 0);
        a64_ldr64(c, A64_X30, A64_SP, 16);
        a64_cbnz_lbl(c, 0, A64_X0, sm_cold_miss);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, 32);
        a64_add_ri(c, 1, A64_SP, A64_SP, 48);
        a64_b_lbl(c, commit_all);

        tb_bind_label(c, sm_cold_miss);
        a64_add_ri(c, 1, A64_SP, A64_SP, 48);
        a64_b_lbl(c, miss_lbl);
    }

    int32_t sbi_chk_obj = tb_new_label(c);
    tb_bind_label(c, try_sbi);
    a64_cbz_lbl(c, 0, A64_X1, dict_int_try); /* JS_TAG_INT == 0 */
    a64_cmp_ri(c, 0, A64_X1, JS_TAG_SHORT_BIG_INT);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    tb_bind_label(c, sbi_chk_obj);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
    a64_cmn_ri(c, 0, A64_X1, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_b_lbl(c, call_c);

    /* Pure-ASM AArch64 dict-int probe for sparse JS_CLASS_ARRAY (!fast_array) & plain JS_CLASS_OBJECT */
    tb_bind_label(c, dict_int_try);
    {
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t di_cls_ok = tb_new_label(c);
        a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
        a64_cmn_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        if (!is_el2) {
            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LE, call_c);
        }
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_fast_arr_off);
        a64_mov_ri32(c, A64_X6, bf->obj_fast_arr_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldrh(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, di_cls_ok);
        a64_cmp_ri(c, 0, A64_X4, JS_CLASS_OBJECT);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X6, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        tb_bind_label(c, di_cls_ok);
        a64_mov_rr(c, 0, A64_X5, A64_X9); /* W5 = int32 key */
        a64_tbnz_lbl(c, A64_X5, 31, call_c);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, call_c);
        a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_cbz_lbl(c, 0, A64_X11, call_c);
        a64_mov_ri32(c, A64_X9, (int32_t)0x80000000u);
        a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X5);
        a64_add_ri(c, 0, A64_X11, A64_X11, 1);
        a64_clz64(c, A64_X13, A64_X11);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_mov_ri64(c, A64_X12, 0x61c8864680b583ebULL);
        a64_mul_rr(c, 1, A64_X12, A64_X12, A64_X9);
        a64_lsrv64(c, A64_X12, A64_X12, A64_X13);
        a64_add_ri(c, 1, A64_X14, A64_X10, (int64_t)offsetof(JSShape, hash_table));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X11, 2);
        a64_add_ri(c, 1, A64_X12, A64_X12, 1);
        a64_addsub_sreg(c, 1, 1, 0, A64_X15, A64_X14, A64_X12, 0, 2);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_cbz_lbl(c, 0, A64_X12, call_c);
        a64_mov_ri32(c, A64_X11, 0x03ffffff);
        int32_t di_lp = tb_new_label(c), di_nxt = tb_new_label(c);
        tb_bind_label(c, di_lp);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_add_ext64(c, A64_X15, A64_X14, A64_X12, 3);
        a64_ldr32(c, A64_X13, A64_X15, 4);
        a64_cmp_rr(c, 0, A64_X13, A64_X9);
        a64_b_cond_lbl(c, A64_CC_NE, di_nxt);
        a64_ldr32(c, A64_X13, A64_X15, 0);
        a64_lsr_ri(c, 0, A64_X13, A64_X13, 26);
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK);
        a64_tst_rr(c, 0, A64_X13, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
        a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
        if (is_el2) {
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
        } else {
            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
            a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        }
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
        tb_bind_label(c, di_nxt);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X11);
        a64_cbnz_lbl(c, 0, A64_X12, di_lp);
    }

    tb_bind_label(c, call_c);
    a64_sub_ri(c, 1, A64_SP, A64_SP, 16);
    a64_str64(c, A64_X30, A64_SP, 0);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_SP);
    a64_mov_ri32(c, A64_X2, is_el2);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_str_key_at0_ex);
    a64_ldr64(c, A64_X30, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, 16);
    a64_cbnz_lbl(c, 0, A64_X0, miss_lbl);
    if (!is_el2)
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx =
        tjit_arena_publish_stub(jrt, &buf, is_el2 ? "a64_get_el2_stub" : "a64_str_key_get_stub");
    tb_free(&buf);
    if (rx) {
        if (is_el2)
            jrt->a64_get_el2_stub = rx;
        else
            jrt->a64_str_key_get_stub = rx;
    }
    return rx;
}

static __maybe_unused uint8_t *tjit_a64_ensure_str_key_get_stub(TJitRuntime *jrt)
{
    return tjit_a64_build_str_key_get_stub_common(jrt, 0);
}

static __maybe_unused uint8_t *tjit_a64_ensure_get_el2_stub(TJitRuntime *jrt)
{
    return tjit_a64_build_str_key_get_stub_common(jrt, 1);
}

/* Pure-ASM AArch64 OP_in fast stub (interned String & Symbol OWN + UNSET via istr_cache):
 * Inputs:  X20 = JSContext *ctx, X21 = sp ([X21-32] = key, [X21-16] = obj)
 * Clobbers: X0..X15 only (preserves X19..X28 & D8..D15; never touches var_buf/arg_buf)
 * Outputs: W0 = 0 on hit (decrefs key & obj, writes JS_TRUE/JS_FALSE at [X21-32], X21 -= 16)
 *          W0 = 1 on miss (zero side effects; caller falls back to tjit_slow_in) */
static __maybe_unused uint8_t *tjit_a64_ensure_in_fast_stub(TJitRuntime *jrt)
{
#ifdef QJS_PROPERTY_IC
    if (!jrt)
        return NULL;
    if (jrt->in_fast_stub)
        return jrt->in_fast_stub;
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    if (!icache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t unset_lbl = tb_new_label(c);
    int32_t try_sym = tb_new_label(c);
    int32_t key_ok = tb_new_label(c);
    int32_t have_ksh = tb_new_label(c);
    const int64_t ht_off4_p1 = (int64_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    const int32_t oproto_off = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;

    JSString ds_mask, ds_val;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    uint32_t at_mask = 0, at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);

    a64_bti_c(c);
    /* Validate obj ([SP-16]) is JS_TAG_OBJECT, !is_exotic, RC > 1 */
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -16);
    a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrb(c, A64_X4, A64_X8, (int64_t)exo_o);
    a64_mov_ri32(c, A64_X5, exo_m);
    a64_tst_rr(c, 0, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);

    /* Validate key ([SP-32]) is interned JS_TAG_STRING (RC > 1) or JS_TAG_SYMBOL (RC > 1) */
    a64_ldp_jsval(c, A64_X9, A64_X1, A64_TJIT_SP, -32);
    a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
    a64_cmp_rr(c, 0, A64_X1, A64_X4);
    a64_b_cond_lbl(c, A64_CC_NE, try_sym);
    a64_ldr32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
    a64_ldr32(c, A64_X4, A64_X9, 4);
    a64_mov_ri32(c, A64_X5, (int32_t)at_mask);
    a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
    a64_mov_ri32(c, A64_X5, (int32_t)at_val);
    a64_cmp_rr(c, 0, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_b_lbl(c, key_ok);

    tb_bind_label(c, try_sym);
    a64_mov_ri32(c, A64_X4, JS_TAG_SYMBOL);
    a64_cmp_rr(c, 0, A64_X1, A64_X4);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);

    tb_bind_label(c, key_ok);
    /* X10 = sh = p->shape; normalize empty Object.prototype shape to (Object.prototype | 1) in X3 */
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
    a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
    a64_mov_rr(c, 1, A64_X3, A64_X10);
    a64_ldr32(c, A64_X7, A64_X10, (int64_t)offsetof(JSShape, prop_count));
    a64_cbnz_lbl(c, 0, A64_X7, have_ksh);
    a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
    a64_cbz_lbl(c, 1, A64_X4, have_ksh);
    a64_ldp_jsval(c, A64_X4, A64_X5, A64_X4, oproto_off);
    a64_cmn_ri(c, 0, A64_X5, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, have_ksh);
    a64_ldr64(c, A64_X5, A64_X10, (int64_t)offsetof(JSShape, proto));
    a64_cmp_rr(c, 1, A64_X5, A64_X4);
    a64_b_cond_lbl(c, A64_CC_NE, have_ksh);
    a64_add_ri(c, 1, A64_X3, A64_X4, 1);

    tb_bind_label(c, have_ksh);
    /* Probe istr_cache[((ksh >> 5) ^ (key >> 4)) & (TJIT_ISTR_CACHE_SIZE - 1)] */
    a64_lsr_ri(c, 1, A64_X11, A64_X3, 5);
    a64_lsr_ri(c, 1, A64_X12, A64_X9, 4);
    a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
    a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
    a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);

    a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
    a64_cmp_rr(c, 1, A64_X11, A64_X3);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
    a64_cmp_rr(c, 1, A64_X11, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
    a64_cbz_lbl(c, 0, A64_X14, miss_lbl);
    if (jrt->owner_rt)
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
    a64_cmp_rr(c, 0, A64_X14, A64_X4);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
    a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
    a64_ldr64(c, A64_X4, A64_X4, 0);
    a64_cmp_rr(c, 1, A64_X4, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* X12 = slot; W7 still holds sh->prop_count */
    a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
    a64_cmn_ri(c, 0, A64_X12, 2); /* TJIT_ISTR_SLOT_UNSET == 0xFFFFFFFEu */
    a64_b_cond_lbl(c, A64_CC_EQ, unset_lbl);
    a64_cmp_rr(c, 0, A64_X12, A64_X7);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
    a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
    a64_cmp_rr(c, 0, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_add_rr(c, 1, A64_X4, A64_X4, A64_X12);
    a64_add_rr(c, 1, A64_X4, A64_X4, A64_X12);
    a64_add_ri(c, 1, A64_X4, A64_X4, ht_off4_p1);
    a64_add_ext64(c, A64_X4, A64_X10, A64_X4, 2);
    a64_ldr32(c, A64_X5, A64_X4, 4);
    a64_cmp_rr(c, 0, A64_X5, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* OWN property hit -> decref key (X9, W6) & obj (X8, W2), push JS_TRUE, SP -= 16 */
    a64_sub_ri(c, 0, A64_X6, A64_X6, 1);
    a64_str32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
    a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_movz(c, 1, A64_X0, 1, 0);
    a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, unset_lbl);
    a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
    a64_cbz_lbl(c, 1, A64_X4, miss_lbl);
    a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, mega_epoch));
    a64_cmp_rr(c, 1, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    /* UNSET hit -> decref key & obj, push JS_FALSE, SP -= 16 */
    a64_sub_ri(c, 0, A64_X6, A64_X6, 1);
    a64_str32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
    a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_movz(c, 1, A64_X0, 0, 0);
    a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_in_fast_stub");
    tb_free(&buf);
    if (rx)
        jrt->in_fast_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_a64_ensure_for_in_next_stub(TJitRuntime *jrt)
{
#if defined(QJS_INT_TO_STRING_FAST_AVAILABLE) && !defined(FORCE_GC_AT_MALLOC)
    if (!jrt)
        return NULL;
    if (jrt->for_in_next_stub)
        return jrt->for_in_next_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t done_lbl = tb_new_label(c);
    int32_t ge10_lbl = tb_new_label(c);
    int32_t have_key_lbl = tb_new_label(c);
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

    a64_bti_c(c);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -16);
    a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrh(c, A64_X2, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X2, JS_CLASS_FOR_IN_ITERATOR);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, u.for_in_iterator));
    a64_ldrb(c, A64_X2, A64_X9, (int64_t)offsetof(JSForInIterator, is_array));
    a64_cbz_lbl(c, 0, A64_X2, miss_lbl);
    a64_ldr32(c, A64_X3, A64_X9, (int64_t)offsetof(JSForInIterator, idx));
    a64_ldr32(c, A64_X4, A64_X9, (int64_t)offsetof(JSForInIterator, array_length));
    a64_cmp_rr(c, 0, A64_X3, A64_X4);
    a64_b_cond_lbl(c, A64_CC_HS, done_lbl);
    a64_cmp_ri(c, 0, A64_X3, 100);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_ldp_jsval(c, A64_X10, A64_X1, A64_X9, (int64_t)offsetof(JSForInIterator, obj));
    a64_cmn_ri(c, 0, A64_X1, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrh(c, A64_X2, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X2, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrb(c, A64_X2, A64_X10, (int64_t)fa_o);
    a64_mov_ri32(c, A64_X4, (int32_t)fa_m);
    a64_tst_rr(c, 0, A64_X2, A64_X4);
    a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
    a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSObject, u.array.count));
    a64_cmp_rr(c, 0, A64_X3, A64_X4);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);

    if (jrt->owner_rt)
        a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        a64_ldr64(c, A64_X11, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSRuntime, fast_pools));
    a64_cbz_lbl(c, 1, A64_X11, miss_lbl);

    a64_cmp_ri(c, 0, A64_X3, 10);
    a64_b_cond_lbl(c, A64_CC_HS, ge10_lbl);
    a64_mov_ri32(c, A64_X12,
                 (int32_t)(offsetof(QJSFastValuePools, ascii_chars) + 48 * sizeof(JSString *)));
    a64_add_rr(c, 1, A64_X12, A64_X11, A64_X12);
    a64_add_ext64(c, A64_X12, A64_X12, A64_X3, 3);
    a64_ldr64(c, A64_X0, A64_X12, 0);
    a64_b_lbl(c, have_key_lbl);

    tb_bind_label(c, ge10_lbl);
    a64_sub_ri(c, 0, A64_X4, A64_X3, 10);
    a64_mov_ri32(c, A64_X12, (int32_t)offsetof(QJSFastValuePools, small_int_strings));
    a64_add_rr(c, 1, A64_X12, A64_X11, A64_X12);
    a64_add_ext64(c, A64_X12, A64_X12, A64_X4, 3);
    a64_ldr64(c, A64_X0, A64_X12, 0);

    tb_bind_label(c, have_key_lbl);
    a64_cbz_lbl(c, 1, A64_X0, miss_lbl);
    a64_ldr32(c, A64_X5, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X9, (int64_t)offsetof(JSForInIterator, idx));
    a64_mov_ri64(c, A64_X1, JS_TAG_STRING);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_mov_ri64(c, A64_X2, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_XZR, A64_X2, A64_TJIT_SP, 16);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, done_lbl);
    a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
    a64_stp_jsval(c, A64_XZR, A64_X1, A64_TJIT_SP, 0);
    a64_movz(c, 1, A64_X4, 1, 0);
    a64_mov_ri64(c, A64_X2, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X4, A64_X2, A64_TJIT_SP, 16);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_for_in_next_stub");
    tb_free(&buf);
    if (rx)
        jrt->for_in_next_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_a64_ensure_put_el_tail_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->a64_put_el_tail_stub)
        return jrt->a64_put_el_tail_stub;

    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    const int32_t ht_off4_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t call_c = tb_new_label(c), miss_lbl = tb_new_label(c);
    int32_t f32_f64 = tb_new_label(c), f32_store = tb_new_label(c);
    int32_t try_dict_put = tb_new_label(c);
    int32_t try_istr_put = icache ? tb_new_label(c) : call_c;

    a64_bti_c(c);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -48);
    a64_cmn_ri(c, 0, A64_X1, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* Pure-ASM Float32Array, dict-int & Symbol/Interned-String istr_cache write fast paths */
    a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_LE, call_c);
    a64_ldp_jsval(c, A64_X5, A64_X3, A64_TJIT_SP, -32);
    a64_cbnz_lbl(c, 0, A64_X3, try_istr_put);
    a64_ldrh(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_EQ, try_dict_put);
    a64_cmp_ri(c, 0, A64_X4, JS_CLASS_OBJECT);
    a64_b_cond_lbl(c, A64_CC_EQ, try_dict_put);
    a64_cmp_ri(c, 0, A64_X4, JS_CLASS_FLOAT32_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, call_c);
    a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
    a64_cbz_lbl(c, 1, A64_X14, call_c);
    a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
    a64_cbnz_lbl(c, 0, A64_X15, call_c);
    a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSTypedArray, buffer));
    a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, u.array_buffer));
    a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSArrayBuffer, immutable));
    a64_cbnz_lbl(c, 0, A64_X15, call_c);
    a64_ldr32(c, A64_X6, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
    a64_cmp_rr(c, 0, A64_X5, A64_X6);
    a64_b_cond_lbl(c, A64_CC_HS, call_c);
    a64_uxtw(c, A64_X5, A64_X5);
    a64_ldp_jsval(c, A64_X7, A64_X6, A64_TJIT_SP, -16);
    a64_cbnz_lbl(c, 0, A64_X6, f32_f64);
    a64_scvtf_sx32(c, A64_D0, A64_X7);
    a64_b_lbl(c, f32_store);
    tb_bind_label(c, f32_f64);
    a64_cmp_ri(c, 0, A64_X6, JS_TAG_FLOAT64);
    a64_b_cond_lbl(c, A64_CC_NE, call_c);
    a64_fmov_dx(c, A64_D0, A64_X7);
    a64_fcvt_sd(c, A64_D0, A64_D0);
    tb_bind_label(c, f32_store);
    a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, u.array.u.ptr));
    a64_add_ext64(c, A64_X9, A64_X9, A64_X5, 2);
    a64_fstr32(c, A64_D0, A64_X9, 0);
    a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
    a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    /* Pure-ASM dict-int in-place write for sparse JS_CLASS_ARRAY (!fast_array) & plain JS_CLASS_OBJECT */
    tb_bind_label(c, try_dict_put);
    {
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t dp_cls_ok = tb_new_label(c);
        a64_tbnz_lbl(c, A64_X5, 31, call_c);
        a64_ldrb(c, A64_X6, A64_X8, (int64_t)bf->obj_fast_arr_off);
        a64_mov_ri32(c, A64_X7, bf->obj_fast_arr_mask);
        a64_tst_rr(c, 0, A64_X6, A64_X7);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, dp_cls_ok);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X6, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        tb_bind_label(c, dp_cls_ok);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X6, bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, call_c);
        a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_cbz_lbl(c, 0, A64_X11, call_c);
        a64_mov_ri32(c, A64_X9, (int32_t)0x80000000u);
        a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X5);
        a64_add_ri(c, 0, A64_X11, A64_X11, 1);
        a64_clz64(c, A64_X13, A64_X11);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_mov_ri64(c, A64_X12, 0x61c8864680b583ebULL);
        a64_mul_rr(c, 1, A64_X12, A64_X12, A64_X9);
        a64_lsrv64(c, A64_X12, A64_X12, A64_X13);
        a64_add_ri(c, 1, A64_X14, A64_X10, (int64_t)offsetof(JSShape, hash_table));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X11, 2);
        a64_add_ri(c, 1, A64_X12, A64_X12, 1);
        a64_addsub_sreg(c, 1, 1, 0, A64_X15, A64_X14, A64_X12, 0, 2);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_cbz_lbl(c, 0, A64_X12, call_c);
        a64_mov_ri32(c, A64_X11, 0x03ffffff);
        int32_t dp_lp = tb_new_label(c), dp_nxt = tb_new_label(c), dp_old_ok = tb_new_label(c);
        tb_bind_label(c, dp_lp);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_add_ext64(c, A64_X15, A64_X14, A64_X12, 3);
        a64_ldr32(c, A64_X13, A64_X15, 4);
        a64_cmp_rr(c, 0, A64_X13, A64_X9);
        a64_b_cond_lbl(c, A64_CC_NE, dp_nxt);
        a64_ldr32(c, A64_X13, A64_X15, 0);
        a64_lsr_ri(c, 0, A64_X13, A64_X13, 26);
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK | JS_PROP_WRITABLE);
        a64_and_rr(c, 0, A64_X13, A64_X13, A64_X10);
        a64_cmp_ri(c, 0, A64_X13, JS_PROP_WRITABLE);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_cmn_ri(c, 0, A64_X7, 9);
        a64_b_cond_lbl(c, A64_CC_LO, dp_old_ok);
        a64_cmp_rr(c, 1, A64_X6, A64_X8);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_ldr32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_LE, call_c);
        a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, dp_old_ok);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_TJIT_SP, -16);
        a64_stp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
        a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
        tb_bind_label(c, dp_nxt);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X11);
        a64_cbnz_lbl(c, 0, A64_X12, dp_lp);
    }

    /* P1b: Pure-ASM O(1) in-place JS_TAG_SYMBOL / interned JS_TAG_STRING write via istr_cache! */
    if (icache) {
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t ip_k_ok = tb_new_label(c), ip_old_ok = tb_new_label(c);
        tb_bind_label(c, try_istr_put);
        a64_mov_ri32(c, A64_X4, JS_TAG_SYMBOL);
        a64_cmp_rr(c, 0, A64_X3, A64_X4);
        a64_b_cond_lbl(c, A64_CC_EQ, ip_k_ok);
        a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
        a64_cmp_rr(c, 0, A64_X3, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);

        tb_bind_label(c, ip_k_ok);
        a64_ldr32(c, A64_X9, A64_X5, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X9, 1);
        a64_b_cond_lbl(c, A64_CC_LE, call_c);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X6, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X6, bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, call_c);

        a64_lsr_ri(c, 1, A64_X11, A64_X10, 5);
        a64_lsr_ri(c, 1, A64_X12, A64_X5, 4);
        a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
        a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);
        a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
        a64_cmp_rr(c, 1, A64_X11, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
        a64_cmp_rr(c, 1, A64_X11, A64_X5);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
        a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
        a64_cmp_rr(c, 0, A64_X14, A64_X4);
        a64_b_cond_lbl(c, A64_CC_HS, call_c);
        a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
        a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
        a64_ldr64(c, A64_X4, A64_X4, 0);
        a64_cmp_rr(c, 1, A64_X4, A64_X5);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
        a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
        a64_cmp_rr(c, 0, A64_X12, A64_X4);
        a64_b_cond_lbl(c, A64_CC_HS, call_c);
        a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
        a64_cmp_rr(c, 0, A64_X15, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
        a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
        a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
        a64_ldr32(c, A64_X4, A64_X15, 4);
        a64_cmp_rr(c, 0, A64_X4, A64_X14);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr32(c, A64_X4, A64_X15, 0);
        a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
        a64_mov_ri32(c, A64_X6, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
        a64_and_rr(c, 0, A64_X4, A64_X4, A64_X6);
        a64_cmp_ri(c, 0, A64_X4, JS_PROP_WRITABLE);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);

        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_cmn_ri(c, 0, A64_X7, 9);
        a64_b_cond_lbl(c, A64_CC_LO, ip_old_ok);
        a64_cmp_rr(c, 1, A64_X6, A64_X8);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_cmp_rr(c, 1, A64_X6, A64_X5);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_ldr32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_LE, call_c);
        a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);

        tb_bind_label(c, ip_old_ok);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_TJIT_SP, -16);
        a64_stp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
        a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
        a64_str32(c, A64_X9, A64_X5, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
    }

    tb_bind_label(c, call_c);
    a64_sub_ri(c, 1, A64_SP, A64_SP, 16);
    a64_str64(c, A64_X30, A64_SP, 0);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_SP);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_put_el_fast);
    a64_ldr64(c, A64_X30, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, 16);
    a64_cbnz_lbl(c, 0, A64_X0, miss_lbl);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_put_el_tail_stub");
    tb_free(&buf);
    if (rx)
        jrt->a64_put_el_tail_stub = rx;
    return rx;
}

/* V3-V4: Shared Zero-Frame Pure-ASM Closure Allocation & Precompiled VarRef Capture Stub.
 * Inputs: X20 = JSContext *ctx, X19 = TJitState *st, X2 = const TJitClosSite *site, LR = return addr.
 * Outputs: X0 = JSObject *p (on pooled hit or cold tail-call) or NULL (fallback to tjit_slow_fclosure). */
static uint8_t *tjit_a64_ensure_fclosure_fast_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->fclosure_fast_stub)
        return jrt->fclosure_fast_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    _Static_assert(sizeof(JSGCObjectHeader) == 16 && offsetof(JSObject, shape) == 24,
                   "JSObject packed flags + class_id at +16");
    _Static_assert(offsetof(JSVarRef, is_coro) == offsetof(JSVarRef, is_detached) + 3,
                   "JSVarRef 4-byte packed flags");

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    JSObject d_np, d_hp;
    memset(&d_np, 0, sizeof(d_np));
    d_np.extensible = 1;
    d_np.turbo_obj_flags = TJIT_TURBO_FAST_CLOS;
    d_np.class_id = JS_CLASS_BYTECODE_FUNCTION;
    d_hp = d_np;
    d_hp.is_constructor = 1;
    uint32_t clos_flags_np = 0, clos_flags_hp = 0;
    memcpy(&clos_flags_np, (const uint8_t *)&d_np + 16, 4);
    memcpy(&clos_flags_hp, (const uint8_t *)&d_hp + 16, 4);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    int32_t cold_lbl = tb_new_label(c), sf_ok_lbl = tb_new_label(c);
    int32_t lazy_sf_lbl = tb_new_label(c), sf_have_lbl = tb_new_label(c);
    int32_t hp_lbl = tb_new_label(c), popped_lbl = tb_new_label(c);
    int32_t cap_lp = tb_new_label(c), loc_cap = tb_new_label(c);
    int32_t alloc_vr = tb_new_label(c), store_vr = tb_new_label(c), done_lbl = tb_new_label(c);

    a64_bti_c(c);
    a64_ldrb(c, A64_X3, A64_TJIT_CTX, (int64_t)offsetof(JSContext, closure_template_mode));
    a64_mov_ri32(c, A64_X4, 5);
    a64_and_rr(c, 0, A64_X3, A64_X3, A64_X4);
    a64_cmp_ri(c, 0, A64_X3, 5);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);

    a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldrb(c, A64_X3, A64_X4, (int64_t)offsetof(JSRuntime, fast_pool_ok));
    a64_cbz_lbl(c, 0, A64_X3, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X4, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
    a64_cbnz_lbl(c, 1, A64_X3, cold_lbl);
    a64_ldr64(c, A64_X5, A64_X4, (int64_t)offsetof(JSRuntime, tjit_rt));
    a64_cbz_lbl(c, 1, A64_X5, cold_lbl);

    a64_ldr64(c, A64_X6, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
    a64_cbz_lbl(c, 1, A64_X6, cold_lbl);
    a64_ldp_jsval(c, A64_X6, A64_X7, A64_X6,
                  (int32_t)(JS_CLASS_BYTECODE_FUNCTION * sizeof(JSValue)));
    a64_cmn_ri(c, 0, A64_X7, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);

    a64_ldrb(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, need_sf));
    a64_cbz_lbl(c, 0, A64_X3, sf_ok_lbl);
    a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_cbz_lbl(c, 1, A64_X8, lazy_sf_lbl);
    a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, cur_gc_obj));
    a64_cbnz_lbl(c, 1, A64_X3, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));
    a64_cbz_lbl(c, 1, A64_X3, cold_lbl);
    tb_bind_label(c, sf_have_lbl);
    a64_ldrb(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, cvc));
    a64_ldr32(c, A64_X7, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool_n));
    a64_cmp_rr(c, 0, A64_X7, A64_X3);
    a64_b_cond_lbl(c, A64_CC_LO, cold_lbl);
    tb_bind_label(c, sf_ok_lbl);

    a64_ldrb(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, has_proto));
    a64_cbnz_lbl(c, 0, A64_X3, hp_lbl);

    /* Non-prototype closure -> jrt->clos_pool */
    a64_ldr64(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, closure_template_shapes));
    a64_cbz_lbl(c, 1, A64_X7, cold_lbl);
    a64_ldr32(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, prop_count));
    a64_cmp_ri(c, 0, A64_X3, 2);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, proto));
    a64_cmp_rr(c, 1, A64_X3, A64_X6);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_tmpl_shape));
    a64_cmp_rr(c, 1, A64_X3, A64_X7);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_tmpl_ctx));
    a64_cmp_rr(c, 1, A64_X3, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_pool_n));
    a64_cbz_lbl(c, 0, A64_X9, cold_lbl);
    a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
    a64_str32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_pool_n));
    a64_add_ri(c, 1, A64_X10, A64_X5, (int64_t)offsetof(TJitRuntime, clos_pool));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
    a64_ldr64(c, A64_X0, A64_X10, 0);
    a64_mov_ri32(c, A64_X3, (int32_t)clos_flags_np);
    a64_str32(c, A64_X3, A64_X0, 16);
    a64_b_lbl(c, popped_lbl);

    /* Prototype closure -> jrt->clos_proto_pool */
    tb_bind_label(c, hp_lbl);
    a64_ldr64(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, closure_template_shapes) + 8);
    a64_cbz_lbl(c, 1, A64_X7, cold_lbl);
    a64_ldr32(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, prop_count));
    a64_cmp_ri(c, 0, A64_X3, 3);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, proto));
    a64_cmp_rr(c, 1, A64_X3, A64_X6);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_tmpl_shape));
    a64_cmp_rr(c, 1, A64_X3, A64_X7);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_tmpl_ctx));
    a64_cmp_rr(c, 1, A64_X3, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_pool_n));
    a64_cbz_lbl(c, 0, A64_X9, cold_lbl);
    a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
    a64_str32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_pool_n));
    a64_add_ri(c, 1, A64_X10, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_pool));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
    a64_ldr64(c, A64_X0, A64_X10, 0);
    a64_mov_ri32(c, A64_X3, (int32_t)clos_flags_hp);
    a64_str32(c, A64_X3, A64_X0, 16);
    a64_ldr32(c, A64_X3, A64_TJIT_CTX, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_TJIT_CTX, A64_QJS_REF_COUNT_OFF);
    a64_ldr64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_mov_ri32(c, A64_X3, JS_AUTOINIT_ID_PROTOTYPE);
    a64_orr_rr(c, 1, A64_X3, A64_TJIT_CTX, A64_X3);
    a64_stp64(c, A64_X3, A64_XZR, A64_X10, 32);

    tb_bind_label(c, popped_lbl);
    a64_mov_ri32(c, A64_X3, gc_byte_val);
    a64_strb(c, A64_X3, A64_X0, gc_byte_off);
    a64_mov_ri32(c, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, first_weak_ref));
    a64_ldr64(c, A64_X9, A64_X2, (int64_t)offsetof(TJitClosSite, ccb));
    a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_str64(c, A64_X9, A64_X0, (int64_t)offsetof(JSObject, u.func.function_bytecode));
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, u.func.home_object));
    a64_add_ri(c, 1, A64_X11, A64_X0, (int64_t)sizeof(JSObject)); /* X11 = var_refs */
    a64_str64(c, A64_X11, A64_X0, (int64_t)offsetof(JSObject, u.func.var_refs));

    a64_ldr64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, def_argc));
    a64_mov_ri64(c, A64_X6, (uint64_t)(int64_t)JS_TAG_INT);
    a64_stp_jsval(c, A64_X3, A64_X6, A64_X10, 0);
    a64_ldr64(c, A64_X9, A64_X2, (int64_t)offsetof(TJitClosSite, nm_s));
    a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_mov_ri64(c, A64_X6, (uint64_t)(int64_t)JS_TAG_STRING);
    a64_stp_jsval(c, A64_X9, A64_X6, A64_X10, 16);

    /* list_add_tail(&p->header.link, &rt->gc_obj_list) */
    a64_add_ri(c, 1, A64_X6, A64_X4, (int64_t)offsetof(JSRuntime, gc_obj_list));
    a64_ldr64(c, A64_X7, A64_X6, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X6, A64_X0, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X7, A64_X0, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X0, A64_X7, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X0, A64_X6, (int64_t)offsetof(struct list_head, prev));

    a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitClosSite, cvc));
    a64_cbz_lbl(c, 0, A64_X12, done_lbl);
    a64_add_ri(c, 1, A64_X2, A64_X2, (int64_t)offsetof(TJitClosSite, caps));

    tb_bind_label(c, cap_lp);
    a64_ldrb(c, A64_X6, A64_X2, (int64_t)offsetof(TJitClosCapOp, kind));
    a64_ldrh(c, A64_X7, A64_X2, (int64_t)offsetof(TJitClosCapOp, src_idx));
    a64_cbnz_lbl(c, 0, A64_X6, loc_cap);

    /* OUTER_REF: vr = st->var_refs[src_idx], vr->ref_count++ */
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
    a64_add_ext64(c, A64_X9, A64_X9, A64_X7, 3);
    a64_ldr64(c, A64_X13, A64_X9, 0);
    a64_ldr32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(c, store_vr);

    /* LOCAL (1) or ARG (2): sf->var_refs[vri] */
    tb_bind_label(c, loc_cap);
    a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_ldrh(c, A64_X9, A64_X2, (int64_t)offsetof(TJitClosCapOp, vri));
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));
    a64_add_ext64(c, A64_X14, A64_X10, A64_X9, 3);
    a64_ldr64(c, A64_X13, A64_X14, 0);
    a64_cbz_lbl(c, 1, A64_X13, alloc_vr);
    a64_ldr32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(c, store_vr);

    tb_bind_label(c, alloc_vr);
    a64_ldr32(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool_n));
    a64_sub_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool_n));
    a64_add_ri(c, 1, A64_X15, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool));
    a64_add_ext64(c, A64_X15, A64_X15, A64_X3, 3);
    a64_ldr64(c, A64_X13, A64_X15, 0);
    a64_mov_ri32(c, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_str32(c, A64_XZR, A64_X13, (int64_t)offsetof(JSVarRef, is_detached));
    a64_strh(c, A64_X9, A64_X13, (int64_t)offsetof(JSVarRef, var_ref_idx));
    a64_str64(c, A64_X8, A64_X13, (int64_t)offsetof(JSVarRef, stack_frame));
    {
        int32_t is_a = tb_new_label(c), pv_ok = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X6, 2);
        a64_b_cond_lbl(c, A64_CC_EQ, is_a);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSStackFrame, var_buf));
        a64_b_lbl(c, pv_ok);
        tb_bind_label(c, is_a);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSStackFrame, arg_buf));
        tb_bind_label(c, pv_ok);
        a64_add_ext64(c, A64_X15, A64_X15, A64_X7, 4);
        a64_str64(c, A64_X15, A64_X13, (int64_t)offsetof(JSVarRef, pvalue));
    }
    a64_str64(c, A64_X13, A64_X14, 0);

    tb_bind_label(c, store_vr);
    a64_str64(c, A64_X13, A64_X11, 0);
    a64_add_ri(c, 1, A64_X11, A64_X11, 8);
    a64_add_ri(c, 1, A64_X2, A64_X2, (int64_t)sizeof(TJitClosCapOp));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_NE, cap_lp);

    tb_bind_label(c, done_lbl);
    a64_ret(c);

    /* Pure-ASM zero-C JSStackFrame + vrefs[0..7] materialization for TJIT_FLAG_LAZY_VREFS frames
     * Preserves: A64_X2 (site), A64_X4 (rt), A64_X5 (jrt), A64_X6 (func_proto), X19..X30. */
    tb_bind_label(c, lazy_sf_lbl);
    {
        int32_t no_caller_lbl = tb_new_label(c), pc_ok_lbl = tb_new_label(c);
        int32_t ac_ok_lbl = tb_new_label(c), call_c_sf_lbl = tb_new_label(c);
        a64_ldr64(c, A64_X10, A64_TJIT_ST, 184);
        a64_cbz_lbl(c, 1, A64_X10, no_caller_lbl);
        a64_tbnz_lbl(c, A64_X10, 0, call_c_sf_lbl);
        a64_ldr64(c, A64_X11, A64_TJIT_ST, 192);
        a64_cbz_lbl(c, 1, A64_X11, no_caller_lbl);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(TJitState, sf));
        a64_cbz_lbl(c, 1, A64_X12, call_c_sf_lbl);
        a64_str64(c, A64_X11, A64_X10, (int64_t)offsetof(TJitState, pc));
        a64_add_ri(c, 1, A64_X11, A64_X11, 1);
        a64_str64(c, A64_X11, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));
        tb_bind_label(c, no_caller_lbl);

        a64_ldr64(c, A64_X7, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
        a64_cbz_lbl(c, 1, A64_X7, cold_lbl);
        a64_ldr64(c, A64_X10, A64_X7, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
        a64_cbz_lbl(c, 1, A64_X10, cold_lbl);
        a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X11, 21, cold_lbl); /* TJIT_FLAG_LAZY_VREFS == bit 21 */
        a64_ldrh(c, A64_X10, A64_X7, (int64_t)offsetof(JSFunctionBytecode, var_ref_count));
        a64_cbz_lbl(c, 0, A64_X10, cold_lbl);
        a64_cmp_ri(c, 0, A64_X10, 8);
        a64_b_cond_lbl(c, A64_CC_HI, cold_lbl);

        a64_sub_ri(c, 1, A64_X8, A64_TJIT_ST, (int64_t)sizeof(JSStackFrame));
        a64_sub_ri(c, 1, A64_X9, A64_TJIT_ST,
                   (int64_t)(sizeof(JSStackFrame) + 8 * sizeof(JSVarRef *)));
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 0);
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 16);
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 32);
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 48);

        a64_ldr64(c, A64_X11, A64_X4, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, prev_frame));
        a64_ldp_jsval(c, A64_X11, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, func_obj));
        a64_stp_jsval(c, A64_X11, A64_X12, A64_X8, (int32_t)offsetof(JSStackFrame, cur_func));
        a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        a64_str64(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, arg_buf));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X12, A64_X8, (int64_t)offsetof(JSStackFrame, var_buf));
        a64_str64(c, A64_X9, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));

        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_cbnz_lbl(c, 1, A64_X12, pc_ok_lbl);
        a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        tb_bind_label(c, pc_ok_lbl);
        a64_str64(c, A64_X12, A64_X8, (int64_t)offsetof(JSStackFrame, cur_pc));

        a64_strh(c, A64_X10, A64_X8, (int64_t)offsetof(JSStackFrame, var_ref_count));
        a64_ldr32(c, A64_X10, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_cmp_rr(c, 1, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_EQ, ac_ok_lbl);
        a64_ldrh(c, A64_X13, A64_X7, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X13, A64_X10);
        a64_b_cond_lbl(c, A64_CC_LE, ac_ok_lbl);
        a64_mov_rr(c, 0, A64_X10, A64_X13);
        tb_bind_label(c, ac_ok_lbl);
        a64_strh(c, A64_X10, A64_X8, (int64_t)offsetof(JSStackFrame, arg_count));

        a64_ldrb(c, A64_X11, A64_X7, (int64_t)bf->fb_strict_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->fb_strict_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_cset(c, 0, A64_X11, A64_CC_NE);
        a64_strb(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, is_strict_mode));

        a64_ldr32(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, new_target) + 8);
        a64_cmp_ri(c, 0, A64_X11, JS_TAG_UNDEFINED);
        a64_cset(c, 0, A64_X11, A64_CC_NE);
        a64_strb(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, is_constructor));

        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSStackFrame, cur_sp));
        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSStackFrame, cur_gc_obj));

        a64_str64(c, A64_X8, A64_X4, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_b_lbl(c, sf_have_lbl);

        /* AF4: Materialize multi-level lazy caller/HOF chain via tjit_lazy_init_leaf_sf(st) and stay in ASM clos_pool! */
        tb_bind_label(c, call_c_sf_lbl);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -48);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_stp64(c, A64_X2, A64_X4, A64_SP, 16);
        a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldp64(c, A64_X2, A64_X4, A64_SP, 16);
        a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 48);
        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbz_lbl(c, 1, A64_X8, cold_lbl);
        a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, cur_gc_obj));
        a64_cbnz_lbl(c, 1, A64_X3, cold_lbl);
        a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));
        a64_cbz_lbl(c, 1, A64_X3, cold_lbl);
        a64_b_lbl(c, sf_have_lbl);
    }

    tb_bind_label(c, cold_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_ST);
    a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)tjit_fast_fclosure_site_cold);
    a64_br(c, A64_IP0);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_fclosure_fast_stub");
    tb_free(&buf);
    if (rx)
        jrt->fclosure_fast_stub = rx;
    return rx;
#else
    return NULL;
#endif
}

/* AC4: Shared Pure-ASM AArch64 Non-Int32 Compare + Branch Stub (OP_lt .. OP_strict_neq)
 * Inputs:  (X0, W2) = sp[-2] (payload, tag), (X1, W3) = sp[-1] (payload, tag), X21 = sp
 * Outputs: W0 = 1 (TRUE, sp -= 32, refs dec'd), W0 = 0 (FALSE, sp -= 32, refs dec'd),
 *          W0 = -1 (slow fallback required; sp & stack untouched!)
 * 100% C-call-free: touches only X0..X15 and D0..D1; preserves X19..X30 and D8..D15! */
static __maybe_unused uint8_t *tjit_a64_ensure_cmp_br_stub(TJitRuntime *jrt, int op)
{
    int idx = op - OP_lt;
    if (!jrt || idx < 0 || idx >= 10 || idx == 4 || idx == 5)
        return NULL;
    if (jrt->a64_cmp_br_stub[idx])
        return jrt->a64_cmp_br_stub[idx];

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int is_neq = (op == OP_neq || op == OP_strict_neq);
    int32_t ret_true = tb_new_label(c), ret_false = tb_new_label(c), slow_lbl = tb_new_label(c);
    int32_t eq_true_lbl = is_neq ? ret_false : ret_true;
    int32_t eq_false_lbl = is_neq ? ret_true : ret_false;

    JSString ds_atm, ds_atv, d_km, d_kn;
    memset(&ds_atm, 0, sizeof(ds_atm));
    ds_atm.atom_type = 3;
    memset(&ds_atv, 0, sizeof(ds_atv));
    ds_atv.atom_type = JS_ATOM_TYPE_STRING;
    memset(&d_km, 0, sizeof(d_km));
    d_km.kind = 3;
    memset(&d_kn, 0, sizeof(d_kn));
    d_kn.kind = JS_STRING_KIND_NORMAL;
    uint32_t at_m = 0, at_v = 0, km_m = 0, kn_v = 0;
    memcpy(&at_m, (const uint8_t *)&ds_atm + 4, 4);
    memcpy(&at_v, (const uint8_t *)&ds_atv + 4, 4);
    memcpy(&km_m, (const uint8_t *)&d_km + 4, 4);
    memcpy(&kn_v, (const uint8_t *)&d_kn + 4, 4);

    a64_bti_c(c);
    if (op == OP_eq || op == OP_neq || op == OP_strict_eq || op == OP_strict_neq) {
        int is_strict = (op == OP_strict_eq || op == OP_strict_neq);
        int32_t try_num = tb_new_label(c), same_tag = tb_new_label(c);
        a64_cmp_rr(c, 0, A64_X2, A64_X3);
        a64_b_cond_lbl(c, A64_CC_EQ, same_tag);
        if (is_strict) {
            int32_t has_ref_d = tb_new_label(c);
            int32_t chk_b = tb_new_label(c), do_pop = tb_new_label(c), dec_b = tb_new_label(c),
                    done_d = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, try_num);
            a64_cmp_ri(c, 0, A64_X3, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, try_num);
            a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
            a64_tbnz_lbl(c, A64_X4, 31, has_ref_d);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_false_lbl);

            tb_bind_label(c, has_ref_d);
            a64_mov_ri32(c, A64_X4, JS_TAG_STRING_ROPE);
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_cmp_rr(c, 0, A64_X3, A64_X4);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_tbz_lbl(c, A64_X2, 31, chk_b);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, chk_b);
            a64_tbz_lbl(c, A64_X3, 31, do_pop);
            a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, do_pop);
            a64_tbz_lbl(c, A64_X2, 31, dec_b);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, dec_b);
            a64_tbz_lbl(c, A64_X3, 31, done_d);
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, done_d);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_false_lbl);
        } else {
            int32_t b_nu = tb_new_label(c), a_nu = tb_new_label(c);
            size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
            uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
            a64_cmp_ri(c, 0, A64_X3, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, b_nu);
            a64_cmp_ri(c, 0, A64_X3, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_EQ, b_nu);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, a_nu);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_NE, try_num);

            tb_bind_label(c, a_nu);
            {
                int32_t pop_f = tb_new_label(c);
                a64_tbz_lbl(c, A64_X3, 31, pop_f);
                if (hdda_mask) {
                    int32_t nb_o = tb_new_label(c);
                    a64_cmn_ri(c, 0, A64_X3, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, nb_o);
                    a64_ldrb(c, A64_X4, A64_X1, (int64_t)hdda_off);
                    a64_mov_ri32(c, A64_X5, hdda_mask);
                    a64_tst_rr(c, 0, A64_X4, A64_X5);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    tb_bind_label(c, nb_o);
                }
                a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X5, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
                a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, pop_f);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_false_lbl);
            }

            tb_bind_label(c, b_nu);
            {
                int32_t a_also = tb_new_label(c), pop_f2 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X2, JS_TAG_NULL);
                a64_b_cond_lbl(c, A64_CC_EQ, a_also);
                a64_cmp_ri(c, 0, A64_X2, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_EQ, a_also);
                a64_tbz_lbl(c, A64_X2, 31, pop_f2);
                if (hdda_mask) {
                    int32_t na_o = tb_new_label(c);
                    a64_cmn_ri(c, 0, A64_X2, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, na_o);
                    a64_ldrb(c, A64_X4, A64_X0, (int64_t)hdda_off);
                    a64_mov_ri32(c, A64_X5, hdda_mask);
                    a64_tst_rr(c, 0, A64_X4, A64_X5);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    tb_bind_label(c, na_o);
                }
                a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X4, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, pop_f2);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_false_lbl);
                tb_bind_label(c, a_also);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_true_lbl);
            }
        }

        tb_bind_label(c, same_tag);
        {
            /* AG3: Hot-first same-tag dispatch: STRING -> OBJECT -> UNDEFINED/NULL -> FLOAT64 -> BOOL -> SYMBOL */
            int32_t ptr_eq_chk = tb_new_label(c), ptr_diff = tb_new_label(c);
            int32_t chk_val = tb_new_label(c), always_eq = tb_new_label(c), cmp_w = tb_new_label(c),
                    do_str_eq = tb_new_label(c);
            a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_EQ, do_str_eq);
            a64_cmn_ri(c, 0, A64_X2, 1); /* JS_TAG_OBJECT */
            a64_b_cond_lbl(c, A64_CC_EQ, ptr_eq_chk);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_EQ, always_eq);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, always_eq);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, try_num);
            a64_mov_ri32(c, A64_X4, JS_TAG_SYMBOL);
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, chk_val);

            tb_bind_label(c, ptr_eq_chk);
            a64_cmp_rr(c, 1, A64_X0, A64_X1);
            a64_b_cond_lbl(c, A64_CC_NE, ptr_diff);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 2);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 2);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_true_lbl);

            tb_bind_label(c, ptr_diff);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_false_lbl);

            tb_bind_label(c, chk_val);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_BOOL);
            a64_b_cond_lbl(c, A64_CC_EQ, cmp_w);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_SHORT_BIG_INT);
            a64_b_cond_lbl(c, A64_CC_NE, try_num);
            tb_bind_label(c, cmp_w);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_cmp_rr(c, 0, A64_X0, A64_X1);
            a64_b_cond_lbl(c, A64_CC_EQ, eq_true_lbl);
            a64_b_lbl(c, eq_false_lbl);

            tb_bind_label(c, always_eq);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_true_lbl);

            tb_bind_label(c, do_str_eq);
            {

                int32_t s_neq = tb_new_label(c), s_eq = tb_new_label(c), s_bytes = tb_new_label(c);
                int32_t s_lp8 = tb_new_label(c), s_lp1_chk = tb_new_label(c),
                        s_lp1 = tb_new_label(c);
                a64_cmp_rr(c, 1, A64_X0, A64_X1);
                a64_b_cond_lbl(c, A64_CC_EQ, ptr_eq_chk);
                a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X4, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X5, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);

                a64_ldr32(c, A64_X6, A64_X0, 0);
                a64_ldr32(c, A64_X7, A64_X1, 0);
                a64_eor_rr(c, 0, A64_X8, A64_X6, A64_X7);
                a64_ubfm(c, 0, A64_X8, A64_X8, 0, 30);
                a64_cbnz_lbl(c, 0, A64_X8, s_neq);

                a64_ldr32(c, A64_X9, A64_X0, 4);
                a64_ldr32(c, A64_X10, A64_X1, 4);
                a64_mov_ri32(c, A64_X11, (int32_t)at_m);
                a64_mov_ri32(c, A64_X12, (int32_t)at_v);
                a64_and_rr(c, 0, A64_X8, A64_X9, A64_X11);
                a64_cmp_rr(c, 0, A64_X8, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, s_bytes);
                a64_and_rr(c, 0, A64_X8, A64_X10, A64_X11);
                a64_cmp_rr(c, 0, A64_X8, A64_X12);
                a64_b_cond_lbl(c, A64_CC_EQ, s_neq);

                tb_bind_label(c, s_bytes);
                a64_orr_rr(c, 0, A64_X8, A64_X6, A64_X7);
                a64_tbnz_lbl(c, A64_X8, 31, slow_lbl);
                a64_mov_ri32(c, A64_X11, (int32_t)km_m);
                a64_mov_ri32(c, A64_X12, (int32_t)kn_v);
                a64_and_rr(c, 0, A64_X9, A64_X9, A64_X11);
                a64_cmp_rr(c, 0, A64_X9, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_and_rr(c, 0, A64_X10, A64_X10, A64_X11);
                a64_cmp_rr(c, 0, A64_X10, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

                a64_cbz_lbl(c, 0, A64_X6, s_eq);
                a64_add_ri(c, 1, A64_X9, A64_X0, (int64_t)sizeof(JSString));
                a64_add_ri(c, 1, A64_X10, A64_X1, (int64_t)sizeof(JSString));
                tb_bind_label(c, s_lp8);
                a64_cmp_ri(c, 0, A64_X6, 8);
                a64_b_cond_lbl(c, A64_CC_LO, s_lp1_chk);
                a64_ldr64(c, A64_X11, A64_X9, 0);
                a64_ldr64(c, A64_X12, A64_X10, 0);
                a64_cmp_rr(c, 1, A64_X11, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, s_neq);
                a64_add_ri(c, 1, A64_X9, A64_X9, 8);
                a64_add_ri(c, 1, A64_X10, A64_X10, 8);
                a64_subs_ri32(c, A64_X6, A64_X6, 8);
                a64_b_cond_lbl(c, A64_CC_NE, s_lp8);
                a64_b_lbl(c, s_eq);

                tb_bind_label(c, s_lp1_chk);
                a64_cbz_lbl(c, 0, A64_X6, s_eq);
                tb_bind_label(c, s_lp1);
                a64_ldrb(c, A64_X11, A64_X9, 0);
                a64_ldrb(c, A64_X12, A64_X10, 0);
                a64_cmp_rr(c, 0, A64_X11, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, s_neq);
                a64_add_ri(c, 1, A64_X9, A64_X9, 1);
                a64_add_ri(c, 1, A64_X10, A64_X10, 1);
                a64_subs_ri32(c, A64_X6, A64_X6, 1);
                a64_b_cond_lbl(c, A64_CC_NE, s_lp1);

                tb_bind_label(c, s_eq);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
                a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_true_lbl);

                tb_bind_label(c, s_neq);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
                a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_false_lbl);
            }
        }
        tb_bind_label(c, try_num);
    } else {
        uint8_t sbi_cc = (op == OP_lt)    ? A64_CC_LT
                         : (op == OP_lte) ? A64_CC_LE
                         : (op == OP_gt)  ? A64_CC_GT
                                          : A64_CC_GE;
        uint8_t str_ucc = (op == OP_lt)    ? A64_CC_LO
                          : (op == OP_lte) ? A64_CC_LS
                          : (op == OP_gt)  ? A64_CC_HI
                                           : A64_CC_HS;
        int32_t not_str_rel = tb_new_label(c), try_num_rel = tb_new_label(c);

        /* AG3: Pure-ASM 8-bit JS_STRING_KIND_NORMAL relational (<, <=, >, >=) comparison on AArch64 */
        a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
        a64_cmp_rr(c, 0, A64_X2, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, not_str_rel);
        a64_cmp_rr(c, 0, A64_X3, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        {
            int32_t sr_diff_p = tb_new_label(c), sr_min_ok = tb_new_label(c);
            int32_t sr_lp8 = tb_new_label(c), sr_lp1_chk = tb_new_label(c),
                    sr_lp1 = tb_new_label(c);
            int32_t sr_tie = tb_new_label(c), sr_fin = tb_new_label(c);
            a64_cmp_rr(c, 1, A64_X0, A64_X1);
            a64_b_cond_lbl(c, A64_CC_NE, sr_diff_p);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 2);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 2);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, (op == OP_lte || op == OP_gte) ? ret_true : ret_false);

            tb_bind_label(c, sr_diff_p);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);

            a64_ldr32(c, A64_X6, A64_X0, 0);
            a64_ldr32(c, A64_X7, A64_X1, 0);
            a64_orr_rr(c, 0, A64_X8, A64_X6, A64_X7);
            a64_tbnz_lbl(c, A64_X8, 31, slow_lbl);

            a64_ldr32(c, A64_X9, A64_X0, 4);
            a64_ldr32(c, A64_X10, A64_X1, 4);
            a64_mov_ri32(c, A64_X11, (int32_t)km_m);
            a64_mov_ri32(c, A64_X12, (int32_t)kn_v);
            a64_and_rr(c, 0, A64_X9, A64_X9, A64_X11);
            a64_cmp_rr(c, 0, A64_X9, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_and_rr(c, 0, A64_X10, A64_X10, A64_X11);
            a64_cmp_rr(c, 0, A64_X10, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

            a64_mov_rr(c, 0, A64_X8, A64_X6);
            a64_cmp_rr(c, 0, A64_X7, A64_X8);
            a64_b_cond_lbl(c, A64_CC_HS, sr_min_ok);
            a64_mov_rr(c, 0, A64_X8, A64_X7);
            tb_bind_label(c, sr_min_ok);
            a64_add_ri(c, 1, A64_X9, A64_X0, (int64_t)sizeof(JSString));
            a64_add_ri(c, 1, A64_X10, A64_X1, (int64_t)sizeof(JSString));

            tb_bind_label(c, sr_lp8);
            a64_cmp_ri(c, 0, A64_X8, 8);
            a64_b_cond_lbl(c, A64_CC_LO, sr_lp1_chk);
            a64_ldr64(c, A64_X11, A64_X9, 0);
            a64_ldr64(c, A64_X12, A64_X10, 0);
            a64_cmp_rr(c, 1, A64_X11, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, sr_lp1);
            a64_add_ri(c, 1, A64_X9, A64_X9, 8);
            a64_add_ri(c, 1, A64_X10, A64_X10, 8);
            a64_subs_ri32(c, A64_X8, A64_X8, 8);
            a64_b_cond_lbl(c, A64_CC_NE, sr_lp8);
            a64_b_lbl(c, sr_tie);

            tb_bind_label(c, sr_lp1_chk);
            a64_cbz_lbl(c, 0, A64_X8, sr_tie);
            tb_bind_label(c, sr_lp1);
            a64_ldrb(c, A64_X11, A64_X9, 0);
            a64_ldrb(c, A64_X12, A64_X10, 0);
            a64_cmp_rr(c, 0, A64_X11, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, sr_fin);
            a64_add_ri(c, 1, A64_X9, A64_X9, 1);
            a64_add_ri(c, 1, A64_X10, A64_X10, 1);
            a64_subs_ri32(c, A64_X8, A64_X8, 1);
            a64_b_cond_lbl(c, A64_CC_NE, sr_lp1);

            tb_bind_label(c, sr_tie);
            a64_mov_rr(c, 0, A64_X11, A64_X6);
            a64_mov_rr(c, 0, A64_X12, A64_X7);

            tb_bind_label(c, sr_fin);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_cmp_rr(c, 0, A64_X11, A64_X12);
            a64_b_cond_lbl(c, str_ucc, ret_true);
            a64_b_lbl(c, ret_false);
        }

        tb_bind_label(c, not_str_rel);
        a64_cmp_ri(c, 0, A64_X2, JS_TAG_SHORT_BIG_INT);
        a64_b_cond_lbl(c, A64_CC_NE, try_num_rel);
        a64_cmp_ri(c, 0, A64_X3, JS_TAG_SHORT_BIG_INT);
        a64_b_cond_lbl(c, A64_CC_NE, try_num_rel);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
        a64_cmp_rr(c, 0, A64_X0, A64_X1);
        a64_b_cond_lbl(c, sbi_cc, ret_true);
        a64_b_lbl(c, ret_false);
        tb_bind_label(c, try_num_rel);
    }
    {
        int32_t l_nf = tb_new_label(c), chk_r = tb_new_label(c), r_nf = tb_new_label(c),
                do_fc = tb_new_label(c);
        a64_cbnz_lbl(c, 0, A64_X2, l_nf);
        a64_scvtf_dx32(c, A64_D0, A64_X0);
        a64_b_lbl(c, chk_r);
        tb_bind_label(c, l_nf);
        a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_fmov_dx(c, A64_D0, A64_X0);

        tb_bind_label(c, chk_r);
        a64_cbnz_lbl(c, 0, A64_X3, r_nf);
        a64_scvtf_dx32(c, A64_D1, A64_X1);
        a64_b_lbl(c, do_fc);
        tb_bind_label(c, r_nf);
        a64_cmp_ri(c, 0, A64_X3, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_fmov_dx(c, A64_D1, A64_X1);

        tb_bind_label(c, do_fc);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
        a64_fcmp_dd(c, A64_D0, A64_D1);
        a64_b_cond_lbl(c, A64_CC_VS, is_neq ? ret_true : ret_false);
        uint8_t fcc = (op == OP_lt)                         ? A64_CC_MI
                      : (op == OP_lte)                      ? A64_CC_LS
                      : (op == OP_gt)                       ? A64_CC_GT
                      : (op == OP_gte)                      ? A64_CC_GE
                      : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                            : A64_CC_NE;
        a64_b_cond_lbl(c, fcc, ret_true);
    }
    tb_bind_label(c, ret_false);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, ret_true);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    tb_bind_label(c, slow_lbl);
    a64_mov_ri32(c, A64_X0, -1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_cmp_br_stub");
    tb_free(&buf);
    if (rx)
        jrt->a64_cmp_br_stub[idx] = rx;
    return rx;
}
