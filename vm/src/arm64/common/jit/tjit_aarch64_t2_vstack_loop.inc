/* QuickJS-Turbo AArch64 Tier-2 Submodule: VStack, Loop Pinning & Inline Ctor */
static void a64_t2_release_vslot_reg(A64T2Ctx *cu, const A64T2VSlot *v)
{
    if (v->kind == A64_VS_TMP_I32 || v->kind == A64_VS_TMP_BOOL) {
        for (uint8_t i = 0; i < 6u; i++)
            if (a64_t2_tmp_gprs[i] == v->reg)
                cu->used_gpr_mask &= (uint8_t)~(1u << i);
    } else if (v->kind == A64_VS_TMP_F64) {
        for (uint8_t i = 0; i < 6u; i++)
            if (a64_t2_tmp_fprs[i] == v->reg)
                cu->used_fpr_mask &= (uint8_t)~(1u << i);
    }
}

/* Materialize a single A64T2VSlot onto physical operand stack [X21] and advance X21 += 16.
 * Clobbers ONLY instruction-local scratches X8, X9, X10! */
static void a64_t2_emit_materialize_vslot(TJitBuf *c, const A64T2VSlot *v, uint8_t cur_sound_kt)
{
    switch (v->kind) {
    case A64_VS_IMM_I32:
        if (v->imm32 == 0) {
            a64_stp_jsval(c, A64_XZR, A64_XZR, A64_TJIT_SP, 0);
        } else {
            a64_mov_ri32(c, A64_X8, v->imm32);
            a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, 0);
        }
        break;
    case A64_VS_IMM_TAG: {
        int u_r = A64_XZR;
        if (v->u64 != 0) {
            a64_mov_ri64(c, A64_X8, v->u64);
            u_r = A64_X8;
        }
        if (v->tag == 0) {
            a64_stp_jsval(c, u_r, A64_XZR, A64_TJIT_SP, 0);
        } else {
            a64_mov_ri64(c, A64_X9, (uint64_t)(int64_t)v->tag);
            a64_stp_jsval(c, u_r, A64_X9, A64_TJIT_SP, 0);
        }
        break;
    }
    case A64_VS_IMM_F64:
        a64_mov_ri64(c, A64_X8, v->u64);
        a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_PIN_I32:
    case A64_VS_TMP_I32:
        a64_mov_rr(c, 0, A64_X8, v->reg);
        a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, 0);
        break;
    case A64_VS_TMP_BOOL:
        a64_mov_rr(c, 0, A64_X8, v->reg);
        a64_mov_ri64(c, A64_X9, JS_TAG_BOOL);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_PIN_F64:
    case A64_VS_TMP_F64:
        a64_fmov_xd(c, A64_X8, v->reg);
        a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_PIN_OBJ:
        a64_ldr32(c, A64_X8, v->reg, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X8, A64_X8, 1);
        a64_str32(c, A64_X8, v->reg, A64_QJS_REF_COUNT_OFF);
        a64_mov_ri64(c, A64_X9, (uint64_t)(int64_t)JS_TAG_OBJECT);
        a64_stp_jsval(c, v->reg, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_BORROW: {
        int breg = v->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        a64_ldp_jsval(c, A64_X8, A64_X9, breg, (int32_t)(v->idx * 16u));
        if (!a64_t2_kt_is_nonref(cur_sound_kt))
            a64_emit_jsval_dup_inline(c, A64_X8, A64_X9, A64_X10);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    }
    case A64_VS_BORROW_THIS: {
        a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
        a64_emit_jsval_dup_inline(c, A64_X8, A64_X9, A64_X10);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    }
    }
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
}

static void a64_t2_flush_vs_bottom(A64T2Ctx *cu, uint32_t pos)
{
    if (cu->vs_depth == 0)
        return;
    A64T2VSlot bot = cu->vs[0];
    uint8_t skt = (bot.sid < 16u) ? cu->sound_kt[(size_t)pos * 16u + bot.sid] : A64_KT_BOT;
    a64_t2_emit_materialize_vslot(&cu->code, &bot, skt);
    a64_t2_release_vslot_reg(cu, &bot);
    for (uint8_t i = 1; i < cu->vs_depth; i++)
        cu->vs[i - 1] = cu->vs[i];
    cu->vs_depth--;
}

static void a64_t2_flush_vs(A64T2Ctx *cu, uint32_t pos)
{
    while (cu->vs_depth > 0)
        a64_t2_flush_vs_bottom(cu, pos);
}

static void a64_t2_prepare_push(A64T2Ctx *cu, uint32_t pos)
{
    if (cu->vs_depth >= A64_T2_VS_MAX)
        a64_t2_flush_vs_bottom(cu, pos);
}

static uint8_t a64_t2_alloc_tmp_gpr(A64T2Ctx *cu, uint32_t pos)
{
    for (;;) {
        for (uint8_t i = 0; i < 6u; i++) {
            if (!(cu->used_gpr_mask & (1u << i))) {
                cu->used_gpr_mask |= (uint8_t)(1u << i);
                return a64_t2_tmp_gprs[i];
            }
        }
        a64_t2_flush_vs_bottom(cu, pos);
    }
}

static uint8_t a64_t2_alloc_tmp_fpr(A64T2Ctx *cu, uint32_t pos)
{
    for (;;) {
        for (uint8_t i = 0; i < 6u; i++) {
            if (!(cu->used_fpr_mask & (1u << i))) {
                cu->used_fpr_mask |= (uint8_t)(1u << i);
                return a64_t2_tmp_fprs[i];
            }
        }
        a64_t2_flush_vs_bottom(cu, pos);
    }
}

/* Detach any VStack references to (is_arg, idx) before that slot is mutated! */
static void a64_t2_detach_slot(A64T2Ctx *cu, uint32_t pos, int is_arg, uint32_t idx)
{
    TJitBuf *c = &cu->code;
    uint8_t k = 0;
    while (k < cu->vs_depth) {
        A64T2VSlot *v = &cu->vs[k];
        if (v->kind == A64_VS_PIN_I32 && v->is_arg == (uint8_t)is_arg && v->idx == idx) {
            if ((cu->used_gpr_mask & 0x3Fu) == 0x3Fu) {
                a64_t2_flush_vs(cu, pos);
                return;
            }
            uint8_t tr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, tr, v->reg);
            v->kind = A64_VS_TMP_I32;
            v->reg = tr;
            v->sid = 0xFFu;
        } else if (v->kind == A64_VS_PIN_F64 && v->is_arg == (uint8_t)is_arg && v->idx == idx) {
            if ((cu->used_fpr_mask & 0x3Fu) == 0x3Fu) {
                a64_t2_flush_vs(cu, pos);
                return;
            }
            uint8_t td = a64_t2_alloc_tmp_fpr(cu, pos);
            a64_fmov_dd(c, td, v->reg);
            v->kind = A64_VS_TMP_F64;
            v->reg = td;
            v->sid = 0xFFu;
        } else if ((v->kind == A64_VS_BORROW || v->kind == A64_VS_PIN_OBJ) &&
                   v->is_arg == (uint8_t)is_arg && v->idx == idx) {
            while (cu->vs_depth > k) {
                /* Flush from bottom through k so old slot value is dup'd onto [X21] before overwrite */
                a64_t2_flush_vs_bottom(cu, pos);
                if (k == 0)
                    break;
                k--;
            }
            k = 0;
            continue;
        }
        k++;
    }
}

static inline int a64_has_jscvt(void)
{
#if defined(__APPLE__)
    return 1;
#elif defined(__linux__) || defined(__ANDROID__)
    extern unsigned long getauxval(unsigned long);
    static int cached = -1;
    int v = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (unlikely(v < 0)) {
        v = ((getauxval(16UL) & (1UL << 13)) != 0UL) ? 1 : 0;
        __atomic_store_n(&cached, v, __ATOMIC_RELAXED);
    }
    return v;
#else
    return 0;
#endif
}

static void a64_t2_push_imm_i32(A64T2Ctx *cu, uint32_t pos, int32_t val)
{
    a64_t2_prepare_push(cu, pos);
    A64T2VSlot *v = &cu->vs[cu->vs_depth++];
    memset(v, 0, sizeof(*v));
    v->kind = A64_VS_IMM_I32;
    v->sid = 0xFFu;
    v->imm32 = val;
}

static void a64_t2_push_imm_tag(A64T2Ctx *cu, uint32_t pos, int32_t tag, uint64_t u64)
{
    a64_t2_prepare_push(cu, pos);
    A64T2VSlot *v = &cu->vs[cu->vs_depth++];
    memset(v, 0, sizeof(*v));
    v->kind = (tag == JS_TAG_FLOAT64) ? A64_VS_IMM_F64 : A64_VS_IMM_TAG;
    v->sid = 0xFFu;
    v->tag = tag;
    v->u64 = u64;
}

static void a64_t2_push_tmp(A64T2Ctx *cu, uint32_t pos, uint8_t kind, uint8_t reg)
{
    a64_t2_prepare_push(cu, pos);
    A64T2VSlot *v = &cu->vs[cu->vs_depth++];
    memset(v, 0, sizeof(*v));
    v->kind = kind;
    v->reg = reg;
    v->sid = 0xFFu;
}

static const A64T2PinSlot *a64_t2_find_pin(const A64T2Ctx *cu, int is_arg, uint32_t idx)
{
    if (cu->cur_lp1 == 0)
        return NULL;
    if (idx >= 8u)
        return NULL;
    uint32_t sid = is_arg ? (8u + idx) : idx;
    const A64T2LoopPlan *lp = &cu->loops[cu->cur_lp1 - 1u];
    int8_t pi = lp->sid_to_pin[sid];
    return (pi >= 0) ? &lp->slots[(uint8_t)pi] : NULL;
}

/* Emit dirty pinned register write-backs for loop `lp` into var_buf/arg_buf (clobbers X8, X9) */
static void a64_t2_emit_loop_writeback(TJitBuf *c, const A64T2LoopPlan *lp)
{
    for (uint8_t i = 0; i < lp->nslots; i++) {
        const A64T2PinSlot *ps = &lp->slots[i];
        if (!ps->is_dirty || ps->write_through)
            continue;
        int breg = ps->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        int32_t disp = (int32_t)(ps->idx * 16u);
        if (ps->kind == A64_PIN_I32) {
            a64_mov_rr(c, 0, A64_X8, ps->reg);
            a64_stp_jsval(c, A64_X8, A64_XZR, breg, disp);
        } else if (ps->kind == A64_PIN_F64) {
            a64_fmov_xd(c, A64_X8, ps->reg);
            a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
        }
    }
}

/* Emit loop preheader / cold-resume checks & register reloads, jumping to `fail_lbl` if invalidated */
static void a64_t2_emit_loop_preload_and_guards(TJitBuf *c, const A64T2LoopPlan *lp,
                                                int32_t fail_lbl)
{
    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
    size_t pr_o = tjit_bf_layout()->obj_proto_off;
    uint8_t pr_m = tjit_bf_layout()->obj_proto_mask;
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

    for (uint8_t i = 0; i < lp->nslots; i++) {
        const A64T2PinSlot *ps = &lp->slots[i];
        int breg = ps->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        int32_t disp = (int32_t)(ps->idx * 16u);
        if (ps->kind == A64_PIN_I32) {
            int32_t i32_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, breg, disp);
            a64_mov_rr(c, 0, ps->reg, A64_X8);
            a64_cbz_lbl(c, 0, A64_X9, i32_ok);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            a64_fmov_dx(c, A64_D0, A64_X8);
            a64_fcvtzs_xd32(c, A64_X10, A64_D0);
            a64_scvtf_dx32(c, A64_D1, A64_X10);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            a64_mov_rr(c, 0, ps->reg, A64_X10);
            a64_cbnz_lbl(c, 0, A64_X10, i32_ok);
            a64_cbnz_lbl(c, 1, A64_X8, fail_lbl); /* Reject -0.0 (0x8000000000000000) */
            tb_bind_label(c, i32_ok);
        } else if (ps->kind == A64_PIN_F64) {
            int32_t is_f64 = tb_new_label(c);
            int32_t f64_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, breg, disp);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, is_f64);
            a64_cbnz_lbl(c, 0, A64_X9, fail_lbl);
            a64_scvtf_dx32(c, ps->reg, A64_X8);
            a64_b_lbl(c, f64_ok);
            tb_bind_label(c, is_f64);
            a64_fmov_dx(c, ps->reg, A64_X8);
            tb_bind_label(c, f64_ok);
        } else if (ps->kind == A64_PIN_OBJ) {
            a64_ldp_jsval(c, ps->reg, A64_X9, breg, disp);
            a64_cmn_ri(c, 0, A64_X9, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            if (ps->hoist_shape) {
                a64_ldrb(c, A64_X10, ps->reg, (int64_t)exo_o);
                a64_mov_ri32(c, A64_X11, exo_m);
                a64_tst_rr(c, 0, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                if (ps->hoist_chk_proto) {
                    a64_ldrb(c, A64_X10, ps->reg, (int64_t)pr_o);
                    a64_mov_ri32(c, A64_X11, pr_m);
                    a64_tst_rr(c, 0, A64_X10, A64_X11);
                    a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                }
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, shape));
                a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)ps->hoist_shape);
                a64_cmp_rr(c, 1, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            } else if (ps->hoist_fast_arr) {
                int32_t try_ta_hdr = (ps->hoist_fast_arr >= 2u) ? tb_new_label(c) : fail_lbl;
                int32_t arr_hdr_ok = tb_new_label(c);
                a64_ldrh(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X10, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, try_ta_hdr);
                a64_ldrb(c, A64_X10, ps->reg, (int64_t)fa_o);
                a64_mov_ri32(c, A64_X11, fa_m);
                a64_tst_rr(c, 0, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_EQ, fail_lbl);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, prop));
                a64_ldp_jsval(c, A64_X11, A64_X12, A64_X10, 0);
                a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                a64_ldr32(c, A64_X13, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                a64_cmp_rr(c, 0, A64_X11, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                if (ps->hoist_fast_arr >= 2u) {
                    int32_t ta_cls_ok = tb_new_label(c);
                    a64_b_lbl(c, arr_hdr_ok);
                    tb_bind_label(c, try_ta_hdr);
                    a64_sub_ri(c, 0, A64_X14, A64_X10, JS_CLASS_UINT8C_ARRAY);
                    a64_cmp_ri(c, 0, A64_X14, JS_CLASS_UINT32_ARRAY - JS_CLASS_UINT8C_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_LS, ta_cls_ok);
                    a64_cmp_ri(c, 0, A64_X10, JS_CLASS_FLOAT32_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_EQ, ta_cls_ok);
                    a64_cmp_ri(c, 0, A64_X10, JS_CLASS_FLOAT64_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                    tb_bind_label(c, ta_cls_ok);
                    if (ps->hoist_chk_ta_len) {
                        a64_ldr64(c, A64_X12, ps->reg, (int64_t)offsetof(JSObject, shape));
                        a64_cbz_lbl(c, 1, A64_X12, fail_lbl);
                        a64_ldr32(c, A64_X13, A64_X12, (int64_t)offsetof(JSShape, prop_count));
                        a64_cbnz_lbl(c, 0, A64_X13, fail_lbl);
                        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)lp->ta_epoch_ptr);
                        a64_ldr64(c, A64_X13, A64_X13, 0);
                        a64_mov_ri64(c, A64_X14, lp->ta_proto_epoch);
                        a64_cmp_rr(c, 1, A64_X13, A64_X14);
                        a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                        a64_ldr64(c, A64_X13, A64_TJIT_CTX,
                                  (int64_t)offsetof(JSContext, class_proto));
                        a64_add_ext64(c, A64_X13, A64_X13, A64_X10, 4);
                        a64_ldr64(c, A64_X13, A64_X13, 0);
                        a64_cbz_lbl(c, 1, A64_X13, fail_lbl);
                        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSShape, proto));
                        a64_cmp_rr(c, 1, A64_X13, A64_X14);
                        a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                        a64_ldr32(c, A64_X13, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                        a64_cmp_ri(c, 0, A64_X13, 0);
                        a64_b_cond_lbl(c, A64_CC_LT, fail_lbl);
                    }
                    a64_ldr64(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.typed_array));
                    a64_cbz_lbl(c, 1, A64_X11, fail_lbl);
                    a64_ldrb(c, A64_X12, A64_X11, (int64_t)offsetof(JSTypedArray, track_rab));
                    a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                    if (ps->hoist_fast_arr == 3u || ps->hoist_chk_ta_len) {
                        a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSTypedArray, buffer));
                        a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSObject, u.array_buffer));
                        if (ps->hoist_fast_arr == 3u) {
                            a64_ldrb(c, A64_X12, A64_X11,
                                     (int64_t)offsetof(JSArrayBuffer, immutable));
                            a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                        }
                        if (ps->hoist_chk_ta_len) {
                            a64_ldrb(c, A64_X12, A64_X11,
                                     (int64_t)offsetof(JSArrayBuffer, detached));
                            a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                            a64_ldr32(c, A64_X12, A64_X11,
                                      (int64_t)offsetof(JSArrayBuffer, max_byte_length));
                            a64_cmp_ri(c, 0, A64_X12, 0);
                            a64_b_cond_lbl(c, A64_CC_GE, fail_lbl);
                        }
                    }
                    tb_bind_label(c, arr_hdr_ok);
                }
            }
        }
    }
    for (uint8_t fi = 0; fi < lp->nfconsts; fi++) {
        a64_mov_ri64(c, A64_X8, lp->fconsts[fi].bits);
        a64_fmov_dx(c, lp->fconsts[fi].fpr, A64_X8);
    }
}

static int32_t a64_t2_get_branch_target_lbl(A64T2Ctx *cu, uint32_t tgt_pc)
{
    if (cu->cur_lp1 == 0)
        return cu->pc_labels[tgt_pc];
    uint8_t li = cu->cur_lp1 - 1u;
    const A64T2LoopPlan *lp = &cu->loops[li];
    if (tgt_pc == lp->hdr_pc)
        return lp->inner_hdr_lbl;
    if (tgt_pc > lp->hdr_pc && tgt_pc < lp->end_pc)
        return cu->pc_labels[tgt_pc];

    /* Out-of-loop jump: route through per-(li, tgt_pc) exit write-back shim if any slot is dirty */
    int any_dirty = 0;
    for (uint8_t i = 0; i < lp->nslots; i++)
        if (lp->slots[i].is_dirty && !lp->slots[i].write_through)
            any_dirty = 1;
    if (!any_dirty)
        return cu->pc_labels[tgt_pc];

    for (uint32_t si = 0; si < cu->exit_shim_cnt; si++) {
        if (cu->exit_shims[si].lp_idx == li && cu->exit_shims[si].tgt_pc == tgt_pc)
            return cu->exit_shims[si].shim_lbl;
    }
    if (cu->exit_shim_cnt >= cu->exit_shim_cap) {
        uint32_t ncap = cu->exit_shim_cap ? cu->exit_shim_cap * 2u : 16u;
        A64T2ExitShim *ns = (A64T2ExitShim *)realloc(cu->exit_shims, ncap * sizeof(A64T2ExitShim));
        if (!ns) {
            cu->code.oom = 1;
            return cu->pc_labels[tgt_pc];
        }
        cu->exit_shims = ns;
        cu->exit_shim_cap = ncap;
    }
    int32_t sl = tb_new_label(&cu->code);
    A64T2ExitShim *es = &cu->exit_shims[cu->exit_shim_cnt++];
    es->lp_idx = li;
    es->tgt_pc = tgt_pc;
    es->shim_lbl = sl;
    return sl;
}

static int32_t a64_t2_add_cold(A64T2Ctx *cu, uint8_t kind, uint32_t pc_off, uint32_t resume_pc_off,
                               int32_t resume_lbl, void *fn_ptr, uint32_t arg1, uint32_t arg2,
                               void *ptr_arg)
{
    if (cu->code.oom)
        return -1;
    if (cu->stub_cnt >= cu->stub_cap) {
        uint32_t ncap = cu->stub_cap ? cu->stub_cap * 2u : 64u;
        A64T2ColdStub *ns = (A64T2ColdStub *)realloc(cu->stubs, ncap * sizeof(A64T2ColdStub));
        if (!ns) {
            cu->code.oom = 1;
            return -1;
        }
        cu->stubs = ns;
        cu->stub_cap = ncap;
    }
    int32_t sl = tb_new_label(&cu->code);
    A64T2ColdStub *s = &cu->stubs[cu->stub_cnt++];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->active_lp1 = cu->cur_lp1;
    s->stub_lbl = sl;
    s->resume_lbl = resume_lbl;
    s->branch_lbl = -1;
    s->pc_off = pc_off;
    s->resume_pc_off = resume_pc_off;
    s->arg1 = arg1;
    s->arg2 = arg2;
    s->ptr_arg = ptr_arg;
    s->fn_ptr = fn_ptr;
    return sl;
}

/* Snapshot live VStack + active loop for lossless mid-instruction speculative deopt at `pc_off` */
static int32_t a64_t2_add_deopt(A64T2Ctx *cu, uint32_t pc_off)
{
    int32_t sl = a64_t2_add_cold(cu, A64_T2_COLD_SPEC_DEOPT, pc_off, pc_off, -1, NULL, 0, 0, NULL);
    if (sl >= 0) {
        A64T2ColdStub *s = &cu->stubs[cu->stub_cnt - 1u];
        s->vs_cnt = cu->vs_depth;
        if (cu->vs_depth > 0)
            memcpy(s->vs_snap, cu->vs, cu->vs_depth * sizeof(A64T2VSlot));
    }
    return sl;
}

static inline void a64_t2_emit_free_jsval(A64T2Ctx *cu, uint32_t pos, uint32_t next_pos, int u_reg,
                                          int tag_reg, int scratch_w)
{
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_FREE_VAL, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_free_val, 0, 0, NULL);
    if (slow_lbl >= 0) {
        cu->stubs[cu->stub_cnt - 1u].u_reg = (uint8_t)u_reg;
        cu->stubs[cu->stub_cnt - 1u].tag_reg = (uint8_t)tag_reg;
    }
    a64_emit_jsval_free_fast(c, u_reg, tag_reg, scratch_w, slow_lbl);
    tb_bind_label(c, cont_lbl);
}

static inline void a64_t2_emit_free_loc_jsval(A64T2Ctx *cu, uint32_t pos, uint32_t next_pos,
                                              int is_arg, int u_reg, int tag_reg, int scratch_w)
{
    if (is_arg) {
        a64_t2_emit_free_jsval(cu, pos, next_pos, u_reg, tag_reg, scratch_w);
        return;
    }
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_FREE_VAL, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_free_val, 0, 0, NULL);
    if (slow_lbl >= 0) {
        cu->stubs[cu->stub_cnt - 1u].u_reg = (uint8_t)u_reg;
        cu->stubs[cu->stub_cnt - 1u].tag_reg = (uint8_t)tag_reg;
    }
    a64_emit_jsval_free_loc_fast(c, u_reg, tag_reg, scratch_w, slow_lbl);
    tb_bind_label(c, cont_lbl);
}

static inline void a64_t2_emit_helper_invoke(A64T2Ctx *cu, uint32_t pos, void *fn_ptr,
                                             int check_exc)
{
    TJitBuf *c = &cu->code;
    if (cu->thin_mat_lbl >= 0)
        a64_bl_lbl(c, cu->thin_mat_lbl);
    uint8_t *tstub = (cu->leaf_helper_stub && tjit_is_leaf_sf_safe_helper(fn_ptr))
                         ? cu->leaf_helper_stub
                         : cu->helper_stub;
    a64_mov_ri32(c, A64_X9, (int32_t)pos);
    a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)fn_ptr);
    a64_call_stub_ptr(c, cu->jrt, tstub);
    if (check_exc)
        a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
}

static inline void a64_t2_emit_synced_helper(A64T2Ctx *cu, uint32_t pos, void *fn_ptr,
                                             int check_exc, int *did_helper)
{
    if (cu->cur_lp1 > 0) {
        a64_t2_emit_loop_writeback(&cu->code, &cu->loops[cu->cur_lp1 - 1u]);
        *did_helper = 1;
    }
    a64_t2_emit_helper_invoke(cu, pos, fn_ptr, check_exc);
}

/* Helpers to inspect VStack operand categories */
static inline int a64_t2_vs_is_i32(const A64T2VSlot *v)
{
    return v->kind == A64_VS_IMM_I32 || v->kind == A64_VS_PIN_I32 || v->kind == A64_VS_TMP_I32;
}

static inline int a64_t2_vs_is_i32_kt(const A64T2Ctx *cu, uint32_t pos, const A64T2VSlot *v)
{
    if (a64_t2_vs_is_i32(v))
        return 1;
    if (v->kind == A64_VS_BORROW && v->sid < 16u &&
        cu->sound_kt[(size_t)pos * 16u + v->sid] == A64_KT_INT)
        return 1;
    return 0;
}

static inline int a64_t2_vs_is_i32_spec(const A64T2Ctx *cu, uint32_t pos, const A64T2VSlot *v)
{
    if (a64_t2_vs_is_i32_kt(cu, pos, v))
        return 1;
    if (v->kind == A64_VS_BORROW && cu->cur_lp1 > 0 && cu->loops[cu->cur_lp1 - 1u].pure_i32_arr)
        return 1;
    return 0;
}

static inline int a64_t2_vs_is_f64(const A64T2VSlot *v)
{
    return v->kind == A64_VS_IMM_F64 || v->kind == A64_VS_PIN_F64 || v->kind == A64_VS_TMP_F64;
}

static inline int a64_t2_vs_is_num(const A64T2VSlot *v)
{
    return a64_t2_vs_is_i32(v) || a64_t2_vs_is_f64(v);
}

static int a64_t2_load_vs_i32_reg(TJitBuf *c, const A64T2VSlot *v, int scratch_gpr)
{
    if (v->kind == A64_VS_PIN_I32 || v->kind == A64_VS_TMP_I32)
        return v->reg;
    if (v->kind == A64_VS_BORROW) {
        int breg = v->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        a64_ldr32(c, scratch_gpr, breg, (int32_t)(v->idx * 16u));
        return scratch_gpr;
    }
    a64_mov_ri32(c, scratch_gpr, v->imm32);
    return scratch_gpr;
}

static int a64_t2_load_vs_i32_spec(const A64T2Ctx *cu, uint32_t pos, TJitBuf *c,
                                   const A64T2VSlot *v, int scratch_gpr, int tag_scratch,
                                   int32_t deopt_lbl)
{
    if (a64_t2_vs_is_i32_kt(cu, pos, v))
        return a64_t2_load_vs_i32_reg(c, v, scratch_gpr);
    int breg = v->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
    a64_ldp_jsval(c, scratch_gpr, tag_scratch, breg, (int32_t)(v->idx * 16u));
    a64_cbnz_lbl(c, 0, tag_scratch, deopt_lbl);
    return scratch_gpr;
}

/* Inline pure-ASM dict-int JSShape hash probe for sparse Arrays & plain Objects.
 * Inputs: X0 = JSObject *obj (preserved), W8 = non-negative int32 key (preserved).
 * Output: X14 = &obj->prop[slot]. Clobbers X9..X15. Branches to miss_lbl on miss/special. */
static void a64_t2_emit_dict_int_probe(TJitBuf *c, int for_write, int32_t miss_lbl)
{
    const TJitBitfieldLayout *bf = tjit_bf_layout();
    if (for_write) {
        a64_ldrb(c, A64_X11, A64_X0, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X12, bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    }
    a64_ldr64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, shape));
    a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
    a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
    a64_cbz_lbl(c, 0, A64_X11, miss_lbl);
    a64_mov_ri32(c, A64_X9, (int32_t)0x80000000u);
    a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X8);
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
    a64_cbz_lbl(c, 0, A64_X12, miss_lbl);
    a64_mov_ri32(c, A64_X11, 0x03ffffff);
    int32_t di_lp = tb_new_label(c), di_nxt = tb_new_label(c), di_hit = tb_new_label(c);
    tb_bind_label(c, di_lp);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_add_ext64(c, A64_X15, A64_X14, A64_X12, 3);
    a64_ldr32(c, A64_X13, A64_X15, 4);
    a64_cmp_rr(c, 0, A64_X13, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, di_nxt);
    a64_ldr32(c, A64_X13, A64_X15, 0);
    a64_lsr_ri(c, 0, A64_X13, A64_X13, 26);
    if (for_write) {
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK | JS_PROP_WRITABLE);
        a64_and_rr(c, 0, A64_X13, A64_X13, A64_X10);
        a64_cmp_ri(c, 0, A64_X13, JS_PROP_WRITABLE);
    } else {
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK);
        a64_tst_rr(c, 0, A64_X13, A64_X10);
    }
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X14, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
    a64_b_lbl(c, di_hit);
    tb_bind_label(c, di_nxt);
    a64_ldr32(c, A64_X12, A64_X15, 0);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X11);
    a64_cbnz_lbl(c, 0, A64_X12, di_lp);
    a64_b_lbl(c, miss_lbl);
    tb_bind_label(c, di_hit);
}

static int a64_t2_load_vs_f64_reg(TJitBuf *c, const A64T2VSlot *v, int scratch_fpr, int scratch_gpr)
{
    if (v->kind == A64_VS_PIN_F64 || v->kind == A64_VS_TMP_F64)
        return v->reg;
    if (v->kind == A64_VS_IMM_F64) {
        a64_mov_ri64(c, scratch_gpr, v->u64);
        a64_fmov_dx(c, scratch_fpr, scratch_gpr);
        return scratch_fpr;
    }
    if (v->kind == A64_VS_PIN_I32 || v->kind == A64_VS_TMP_I32) {
        a64_scvtf_dx32(c, scratch_fpr, v->reg);
        return scratch_fpr;
    }
    /* A64_VS_IMM_I32 */
    a64_mov_ri32(c, scratch_gpr, v->imm32);
    a64_scvtf_dx32(c, scratch_fpr, scratch_gpr);
    return scratch_fpr;
}

/* ============================================================================
 * Pass 1: Optimizing Instruction & Super-Operation Emitter
 * ============================================================================ */

/* ============================================================================
 * Phase 5: Blueprint Constructor Inlining, Acyclic Leaf Callee Inlining &
 *          Prototype-Method Watchpoint Inlining (Native Stack Scratch Layout)
 *
 * Extra Native Stack Scratch Layout when `cu->has_inline_sites != 0` (304B -> 464B frame):
 *   [SP + 160 .. 167] : saved caller_sp (JSValue *)
 *   [SP + 168 .. 183] : inl_this_val    (16B JSValue, borrowed)
 *   [SP + 184 .. 247] : inl_arg_buf[4]  (64B = 4 x 16B JSValue, borrowed / JS_UNDEFINED)
 *   [SP + 248 .. 311] : inl_var_buf[4]  (64B = 4 x 16B JSValue, owned)
 *   [SP + 312 .. 439] : inl_stk_buf[8]  (128B = 8 x 16B JSValue, owned; X21 cursor during body)
 *   [SP + 440 .. 455] : inl_res_slot    (16B JSValue, stashed return value)
 * ============================================================================ */

#define A64_T2_INL_EXTRA_BYTES 304u
#define A64_T2_INL_SAVED_SP 160
#define A64_T2_INL_THIS_OFF 168
#define A64_T2_INL_ARG_OFF 184
#define A64_T2_INL_VAR_OFF 248
#define A64_T2_INL_STK_OFF 312
#define A64_T2_INL_RES_OFF 440

static int a64_t2_try_emit_inline_bp_ctor(A64T2Ctx *cu, const TJitCtorCache *cc, uint32_t argc,
                                          int32_t done_lbl, int32_t miss_lbl)
{
    JSContext *ctx = cu->ctx;
    if (!tc_can_inline_bp_ctor(ctx, cc, argc))
        return 0;

    TJitBuf *c = &cu->code;
    JSShape *fsh = cc->final_shapes[0];
    uint32_t pslot = cc->final_proto_slots[0];
    uint32_t need_cap =
        cc->final_caps[0] > (uint32_t)fsh->prop_size ? cc->final_caps[0] : (uint32_t)fsh->prop_size;
    int bkt = (need_cap <= 2u)    ? 0
              : (need_cap <= 4u)  ? 1
              : (need_cap <= 8u)  ? 2
              : (need_cap <= 16u) ? 3
                                  : 4;
    int32_t fn_off = -((int32_t)argc + 2) * 16;
    int32_t nt_off = -((int32_t)argc + 1) * 16;

    uint8_t arg_uses[8] = {0};
    uint8_t arg_shape_checked[4] = {0};
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        if (cc->bp_ops[k].kind == TJIT_BP_ARG && (uint32_t)cc->bp_ops[k].imm < argc)
            arg_uses[cc->bp_ops[k].imm]++;
    }
    uint32_t unused_cnt = 0;
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0)
            unused_cnt++;
    }

    /* 1. Guard func_obj & new_target (supporting both direct `new C()` and derived `super()` where nt != fn)! */
    {
        size_t ic_off = tjit_bf_layout()->obj_ctor_off, ex_off = tjit_bf_layout()->obj_exotic_off;
        uint8_t ic_mask = tjit_bf_layout()->obj_ctor_mask,
                ex_mask = tjit_bf_layout()->obj_exotic_mask;
        int32_t nt_diff = tb_new_label(c), nt_ok = tb_new_label(c);
        a64_ldp_jsval(c, A64_X10, A64_X12, A64_TJIT_SP, fn_off);
        a64_cmn_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldp_jsval(c, A64_X9, A64_X14, A64_TJIT_SP, nt_off);
        a64_cmn_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_cmp_rr(c, 1, A64_X10, A64_X9);
        a64_b_cond_lbl(c, A64_CC_NE, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, (int32_t)(2u + unused_cnt));
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_b_lbl(c, nt_ok);
        tb_bind_label(c, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, (int32_t)(1u + unused_cnt));
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_ldr32(c, A64_X12, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, (int32_t)(1u + unused_cnt));
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_ldrh(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X12, JS_CLASS_BYTECODE_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldrb(c, A64_X12, A64_X10, (int64_t)ic_off);
        a64_mov_ri32(c, A64_X13, ic_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        a64_ldrb(c, A64_X12, A64_X9, (int64_t)ic_off);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        a64_ldrb(c, A64_X12, A64_X9, (int64_t)ex_off);
        a64_mov_ri32(c, A64_X13, ex_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        tb_bind_label(c, nt_ok);
    }

    a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)cc);
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, property_ic_epoch));
    a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
    a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitCtorCache, final_epoch));
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X1, A64_X11, (int64_t)offsetof(TJitCtorCache, final_shapes[0]));
    a64_cbz_lbl(c, 1, A64_X1, miss_lbl);
    a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(TJitCtorCache, final_nt_shapes[0]));
    a64_ldr64(c, A64_X14, A64_X9, (int64_t)offsetof(JSObject, shape));
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X13, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
    a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)cc->bp_cb);
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    if (cc->bp_has_field_init_vref) {
        a64_ldr64(c, A64_X13, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
        a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
        a64_ldr64(c, A64_X13, A64_X13, 0);
        a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
        a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(JSVarRef, pvalue));
        a64_ldr32(c, A64_X13, A64_X13, 8);
        a64_cmp_ri(c, 0, A64_X13, JS_TAG_UNDEFINED);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    }

    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(TJitCtorCache, final_proto_slots[0]));
    a64_cmp_ri(c, 0, A64_X13, (int32_t)pslot);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X14, A64_X9, (int64_t)offsetof(JSObject, prop));
    a64_ldp_jsval(c, A64_X13, A64_X15, A64_X14, (int32_t)(pslot * 16u));
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X15, A64_X11, (int64_t)offsetof(TJitCtorCache, final_protos[0]));
    a64_cmp_rr(c, 1, A64_X13, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* 2. Guard TJIT_BP_ARG_PROP argument shapes + arg_mega_epoch and unused refcounted args (rc > 1) */
    {
        int has_bp_ap = 0;
        for (uint32_t k = 0; k < cc->bp_count; k++) {
            if (cc->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
                has_bp_ap = 1;
                break;
            }
        }
        if (has_bp_ap) {
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
            a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitCtorCache, arg_mega_epoch));
            a64_cmp_rr(c, 1, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        }
    }
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        if (cc->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
            uint8_t aidx = cc->bp_ops[k].arg_idx;
            int32_t a_off = -((int32_t)(argc - aidx)) * 16;
            if (!arg_shape_checked[aidx]) {
                arg_shape_checked[aidx] = 1;
                a64_ldp_jsval(c, A64_X8, A64_X13, A64_TJIT_SP, a_off);
                a64_cmn_ri(c, 0, A64_X13, 1);
                a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
                a64_ldr64(
                    c, A64_X13, A64_X11,
                    (int64_t)(offsetof(TJitCtorCache, bp_arg_shapes) + aidx * sizeof(JSShape *)));
                a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
                a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, shape));
                a64_cmp_rr(c, 1, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            } else {
                a64_ldr64(c, A64_X8, A64_TJIT_SP, a_off);
            }
            a64_ldrh(c, A64_X13, A64_X11,
                     (int64_t)(offsetof(TJitCtorCache, bp_ops) + k * sizeof(TJitBpOp) +
                               offsetof(TJitBpOp, cached_slot)));
            a64_cmp_ri(c, 0, A64_X13, (int32_t)cc->bp_ops[k].cached_slot);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldr32(c, A64_X15, A64_X14, (int64_t)(cc->bp_ops[k].cached_slot * 16u + 8u));
            a64_cmp_ri(c, 0, A64_X15, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        }
    }
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0) {
            int32_t a_off = -((int32_t)(argc - a)) * 16;
            int32_t non_ref = tb_new_label(c);
            a64_ldp_jsval(c, A64_X13, A64_X14, A64_TJIT_SP, a_off);
            a64_cmn_ri(c, 0, A64_X14, 9);
            a64_b_cond_lbl(c, A64_CC_LO, non_ref);
            a64_ldr32(c, A64_X15, A64_X13, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X15, (int32_t)(unused_cnt + 2u));
            a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
            tb_bind_label(c, non_ref);
        }
    }

    /* 3. Pop pooled JSObject* into X8 (X1 = fsh, W2 = bkt | acyc_flag) */
    {
        int can_acyc = (cc->bp_count >= 1u && cc->bp_count == (uint32_t)fsh->prop_count);
        for (uint32_t k = 0; k < cc->bp_count && can_acyc; k++) {
            uint8_t kd = cc->bp_ops[k].kind;
            if (kd == TJIT_BP_UNDEF || kd == TJIT_BP_NULL || kd == TJIT_BP_ARG_PROP) {
                can_acyc = 0;
            } else if (kd == TJIT_BP_CONST) {
                int ctg = JS_VALUE_GET_TAG(cc->bp_cb->cpool[cc->bp_ops[k].imm]);
                if (ctg == JS_TAG_NULL || ctg == JS_TAG_UNDEFINED ||
                    (uint32_t)(ctg - JS_TAG_FUNCTION_BYTECODE) <= 1u)
                    can_acyc = 0;
            } else if (kd == TJIT_BP_ARG && (uint32_t)cc->bp_ops[k].imm >= argc) {
                can_acyc = 0;
            }
        }
        if (can_acyc) {
            int32_t not_acyc_lbl = tb_new_label(c), do_pop_lbl = tb_new_label(c);
            a64_mov_ri32(c, A64_X0, bkt | 8);
            for (uint32_t k = 0; k < cc->bp_count; k++) {
                if (cc->bp_ops[k].kind == TJIT_BP_ARG) {
                    int32_t a_off = -((int32_t)(argc - (uint32_t)cc->bp_ops[k].imm)) * 16;
                    a64_ldr32(c, A64_X13, A64_TJIT_SP, a_off + 8);
                    a64_cmn_ri(c, 0, A64_X13, 1);
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                    a64_cmn_ri(c, 0, A64_X13, 3); /* JS_TAG_FUNCTION_BYTECODE == -3 */
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                    a64_cmp_ri(c, 0, A64_X13, JS_TAG_NULL);
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                    a64_cmp_ri(c, 0, A64_X13, JS_TAG_UNDEFINED);
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                }
            }
            a64_b_lbl(c, do_pop_lbl);
            tb_bind_label(c, not_acyc_lbl);
            a64_mov_ri32(c, A64_X0, bkt);
            tb_bind_label(c, do_pop_lbl);
        } else {
            a64_mov_ri32(c, A64_X0, bkt);
        }
    }

#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(ENABLE_DUMPS) &&    \
    !defined(QJS_DEBUGGER)
    {
        int32_t bp_c_pop = tb_new_label(c), bp_pop_done = tb_new_label(c);
        int32_t bp_link_tail = tb_new_label(c), bp_linked = tb_new_label(c);
        JSMallocBlockHeader dh;
        memset(&dh, 0, sizeof(dh));
        dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
        int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                              (int32_t)offsetof(JSMallocBlockHeader, user_data);
        uint8_t gc_byte_val =
            ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];
        size_t ext_boff = tjit_bf_layout()->obj_ext_off,
               f32_boff = tjit_bf_layout()->obj_tflags32_off;
        uint8_t ext_bval = tjit_bf_layout()->obj_ext_mask,
                f32_bmask = tjit_bf_layout()->obj_tflags32_mask;

        /* X1 = fsh, W0 = bkt_flags; pop inline from jrt->obj_pool[bkt] without touching VStack/FPRs! */
        a64_ldr64(c, A64_X9, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X13, A64_X9, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
        a64_cbnz_lbl(c, 1, A64_X13, bp_c_pop);
        a64_ldr64(c, A64_X11, A64_X9, (int64_t)offsetof(JSRuntime, tjit_rt));
        a64_cbz_lbl(c, 1, A64_X11, bp_c_pop);
        a64_ldr32(c, A64_X12, A64_X11,
                  (int64_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u));
        a64_cbz_lbl(c, 0, A64_X12, bp_c_pop);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X11,
                  (int64_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u));
        a64_add_ri(c, 1, A64_X13, A64_X11,
                   (int64_t)(offsetof(TJitRuntime, obj_pool) + (size_t)bkt * 2048u * 8u));
        a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
        a64_ldr64(c, A64_X8, A64_X13, 0);

        a64_mov_ri32(c, A64_X13, gc_byte_val);
        a64_strb(c, A64_X13, A64_X8, gc_byte_off);
        a64_mov_ri32(c, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_mov_ri32(c, A64_X13, ext_bval);
        a64_strb(c, A64_X13, A64_X8, (int64_t)ext_boff);
        a64_ldrb(c, A64_X13, A64_X8, (int64_t)f32_boff);
        a64_mov_ri32(c, A64_X14, f32_bmask);
        a64_and_rr(c, 0, A64_X13, A64_X13, A64_X14);
        a64_strb(c, A64_X13, A64_X8, (int64_t)f32_boff);
        a64_mov_ri32(c, A64_X13, JS_CLASS_OBJECT);
        a64_strh(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, class_id));
#ifdef QJS_PROPERTY_IC
        {
            int32_t pw_ok = tb_new_label(c);
            a64_ldrb(c, A64_X13, A64_X1, (int64_t)offsetof(JSShape, is_hashed));
            a64_tbz_lbl(c, A64_X13, 6, pw_ok);
            a64_mov_ri32(c, A64_X14, (int32_t)(uint8_t)~JS_IC_PROTO_WEAK);
            a64_and_rr(c, 0, A64_X13, A64_X13, A64_X14);
            a64_strb(c, A64_X13, A64_X1, (int64_t)offsetof(JSShape, is_hashed));
            a64_ldr64(c, A64_X14, A64_X1, (int64_t)offsetof(JSShape, proto));
            a64_ldr32(c, A64_X13, A64_X14, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X13, A64_X13, 1);
            a64_str32(c, A64_X13, A64_X14, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pw_ok);
        }
#endif
        a64_ldr32(c, A64_X13, A64_X1, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X1, A64_QJS_REF_COUNT_OFF);
        a64_str64(c, A64_X1, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSObject, first_weak_ref));
        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSObject, u.opaque));

        (void)bp_link_tail;
        (void)bp_linked;
        a64_add_ri(c, 1, A64_X13, A64_X9, (int64_t)offsetof(JSRuntime, gc_obj_list));
        a64_ldr64(c, A64_X14, A64_X13, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X13, A64_X8, (int64_t)offsetof(struct list_head, next));
        a64_str64(c, A64_X14, A64_X8, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X8, A64_X14, (int64_t)offsetof(struct list_head, next));
        a64_str64(c, A64_X8, A64_X13, (int64_t)offsetof(struct list_head, prev));
        a64_b_lbl(c, bp_pop_done);

        tb_bind_label(c, bp_c_pop);
        a64_mov_rr(c, 0, A64_X2, A64_X0);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_abs(c, (uint64_t)(uintptr_t)a64_fast_pop_bp_obj);
        a64_cbz_lbl(c, 1, A64_X0, miss_lbl);
        a64_mov_rr(c, 1, A64_X8, A64_X0);
        tb_bind_label(c, bp_pop_done);
        a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, prop));
    }
#else
    a64_mov_rr(c, 0, A64_X2, A64_X0);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)a64_fast_pop_bp_obj);
    a64_cbz_lbl(c, 1, A64_X0, miss_lbl);
    a64_mov_rr(c, 1, A64_X8, A64_X0);
    a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, prop));
#endif

    /* 4. Unrolled field stores into obj->prop[0..prop_count-1] with direct ownership transfer */
    JSFunctionBytecode *cb = cc->bp_cb;
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        int32_t pd = (int32_t)(k * 16u);
        uint8_t kd = cc->bp_ops[k].kind;
        int32_t imm = cc->bp_ops[k].imm;
        if (kd == TJIT_BP_UNDEF) {
            a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, pd);
        } else if (kd == TJIT_BP_NULL) {
            a64_mov_ri64(c, A64_X13, JS_TAG_NULL);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, pd);
        } else if (kd == TJIT_BP_BOOL) {
            a64_mov_ri32(c, A64_X12, imm ? 1 : 0);
            a64_mov_ri64(c, A64_X13, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
        } else if (kd == TJIT_BP_INT32) {
            if (imm == 0) {
                a64_stp_jsval(c, A64_XZR, A64_XZR, A64_X9, pd);
            } else {
                a64_mov_ri32(c, A64_X12, imm);
                a64_stp_jsval(c, A64_X12, A64_XZR, A64_X9, pd);
            }
        } else if (kd == TJIT_BP_EMPTY_STR) {
            JSValue es = js_empty_string(ctx->rt);
            void *sptr = JS_VALUE_GET_PTR(es);
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)sptr);
            a64_ldr32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X13, A64_X13, 1);
            a64_str32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_mov_ri64(c, A64_X13, JS_TAG_STRING);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            JS_FreeValue(ctx, es);
        } else if (kd == TJIT_BP_CONST) {
            JSValue cv = cb->cpool[imm];
            int ctg = JS_VALUE_GET_TAG(cv);
            if (ctg == JS_TAG_STRING) {
                void *sptr = JS_VALUE_GET_PTR(cv);
                a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)sptr);
                a64_ldr32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X13, A64_X13, 1);
                a64_str32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
                a64_mov_ri64(c, A64_X13, JS_TAG_STRING);
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            } else if (ctg == JS_TAG_FLOAT64) {
                a64_mov_ri64(c, A64_X12, cv.u.uint64);
                a64_mov_ri64(c, A64_X13, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            } else {
                a64_mov_ri32(c, A64_X12, JS_VALUE_GET_INT(cv));
                a64_mov_ri64(c, A64_X13, (uint64_t)(int64_t)ctg);
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            }
        } else if (kd == TJIT_BP_ARG) {
            if ((uint32_t)imm >= argc) {
                a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, pd);
            } else {
                int32_t a_off = -((int32_t)(argc - (uint32_t)imm)) * 16;
                a64_ldp_jsval(c, A64_X12, A64_X13, A64_TJIT_SP, a_off);
                if (arg_uses[imm] > 1) {
                    arg_uses[imm]--;
                    a64_emit_jsval_dup_inline(c, A64_X12, A64_X13, A64_X14);
                }
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            }
        } else { /* TJIT_BP_ARG_PROP */
            uint8_t aidx = cc->bp_ops[k].arg_idx;
            int32_t a_off = -((int32_t)(argc - aidx)) * 16;
            a64_ldr64(c, A64_X14, A64_TJIT_SP, a_off);
            a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, prop));
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X14, (int32_t)(cc->bp_ops[k].cached_slot * 16u));
            a64_emit_jsval_dup_inline(c, A64_X12, A64_X13, A64_X15);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
        }
    }
    for (uint32_t k = cc->bp_count; k < (uint32_t)fsh->prop_count; k++) {
        a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
        a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, (int32_t)(k * 16u));
    }

    /* 5. Decref unused args (verified rc > 1) and func_obj + new_target (rc -= 2) */
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0) {
            int32_t a_off = -((int32_t)(argc - a)) * 16;
            int32_t nr = tb_new_label(c);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_TJIT_SP, a_off);
            a64_cmn_ri(c, 0, A64_X13, 9);
            a64_b_cond_lbl(c, A64_CC_LO, nr);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, nr);
        }
    }
    a64_ldr64(c, A64_X10, A64_TJIT_SP, fn_off);
    a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_ldr64(c, A64_X10, A64_TJIT_SP, nt_off);
    a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);

    a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X8, A64_X13, A64_TJIT_SP, fn_off);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, (int64_t)((argc + 1u) * 16u));
    a64_b_lbl(c, done_lbl);
    return 1;
}

/* Verify acyclic leaf JS callee eligibility for zero-JSStackFrame native-stack inlining */
