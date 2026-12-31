/* QuickJS-Turbo x86-64 RJIT Emitter */
static inline int rjit_cpu_has_byte_shuffle(void)
{
#if defined(__SSSE3__)
    return 1;
#elif (defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)) && !defined(__ANDROID__)
    static int cached = -1;
#if defined(__GNUC__) || defined(__clang__)
    int v = __atomic_load_n(&cached, __ATOMIC_RELAXED);
#else
    int v = *(volatile int *)&cached;
#endif
    if (v < 0) {
        v = tjit_arch_has_ssse3() ? 1 : 0;
#if defined(__GNUC__) || defined(__clang__)
        __atomic_store_n(&cached, v, __ATOMIC_RELAXED);
#else
        *(volatile int *)&cached = v;
#endif
    }
    return v;
#else
    return 0;
#endif
}

/* Emit test of byte in EAX (0..255) against 256-bit bitmap; jump to fail_lbl on miss.
 * Does NOT clobber R13/R14/R15/RBP/RBX/R12. Clobbers RAX, RDX. */
static int rjit_emit_test_bitmap8(RJitCompiler *rc, const uint64_t bm[4], int32_t fail_lbl)
{
    TJitBuf *c = &rc->code;
    /* Analyze cardinality / single-range / 2-char case */
    int cnt = 0, first = -1, last = -1, second = -1, contiguous = 1;
    for (int i = 0; i < 256; i++) {
        if (bm[i >> 6] & (1ULL << (i & 63))) {
            if (first < 0)
                first = i;
            else if (cnt == 1)
                second = i;
            if (last >= 0 && i != last + 1)
                contiguous = 0;
            last = i;
            cnt++;
        }
    }
    if (cnt == 0) {
        x_jmp(c, fail_lbl);
        return 1;
    }
    if (cnt == 256) {
        return 1;
    }
    if (cnt == 1) {
        x_cmp32_ri(c, X_RAX, first);
        x_jcc(c, X_CC_NE, fail_lbl);
        return 1;
    }
    if (contiguous) {
        if (first != 0)
            x_sub32_ri(c, X_RAX, first);
        x_cmp32_ri(c, X_RAX, last - first);
        x_jcc(c, X_CC_A, fail_lbl);
        return 1;
    }
    if (cnt == 2 && (first ^ second) == 0x20) {
        x_or32_ri(c, X_RAX, 0x20);
        x_cmp32_ri(c, X_RAX, first | 0x20);
        x_jcc(c, X_CC_NE, fail_lbl);
        return 1;
    }
    if (cnt == 2) {
        int32_t ok_lbl = tb_new_label(c);
        x_cmp32_ri(c, X_RAX, first);
        x_jcc(c, X_CC_E, ok_lbl);
        x_cmp32_ri(c, X_RAX, second);
        x_jcc(c, X_CC_NE, fail_lbl);
        tb_bind(c, ok_lbl);
        return 1;
    }
    /* General 256-bit bitmap: 3 instructions (lea + bt + jnc)! */
    int32_t bm_lbl = rjit_intern_bitmap(rc, bm);
    if (bm_lbl < 0)
        return 0;
    x_lea_rip_label(c, X_RDX, bm_lbl);
    x_bt32_mr(c, X_RDX, X_RAX);
    x_jcc(c, X_CC_AE, fail_lbl); /* JAE == JNC (CF == 0 -> bit not set) */
    return 1;
}

/* Emit stack space check for `need_elems` StackElems (need_elems * 8 bytes).
 * Calls grow_stack_lbl with RSI = need_elems if sp + need*8 > stack_end. */
static void rjit_emit_check_stack(RJitCompiler *rc, uint32_t need_elems)
{
    TJitBuf *c = &rc->code;
    int32_t ok_lbl = tb_new_label(c);
    x_lea(c, X_RAX, X_R15, (int32_t)(need_elems * 8));
    x_cmp64_rm(c, X_RAX, X_RSP, 8); /* [rsp + 8] = stack_end */
    x_jcc(c, X_CC_BE, ok_lbl);
    x_mov_ri32(c, X_RSI, (int32_t)need_elems);
    x_lea_rip_label(c, X_RCX, ok_lbl);
    x_jmp(c, rc->grow_stack_lbl);
    tb_bind(c, ok_lbl);
}

/* Emit SAVE_CAPTURE(idx, val_reg): pushes (idx, old capture[idx]) and writes capture[idx] = val_reg */
static void rjit_emit_save_capture(RJitCompiler *rc, uint32_t idx, int val_reg, int is_null)
{
    TJitBuf *c = &rc->code;
    if (!is_null && val_reg == X_RAX) {
        x_mov_rr(c, X_R8, val_reg);
        val_reg = X_R8;
    }
    rjit_emit_check_stack(rc, 2);
    x_mov_ri64(c, X_RAX, (uint64_t)idx);
    x_mov_mr(c, X_R15, 0, X_RAX);
    x_mov_rm(c, X_RDX, X_R12, (int32_t)(idx * 8));
    x_mov_mr(c, X_R15, 8, X_RDX);
    x_add64_ri(c, X_R15, 16);
    if (is_null) {
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_RAX);
    } else {
        x_mov_mr(c, X_R12, (int32_t)(idx * 8), val_reg);
    }
}

/* Emit SAVE_CAPTURE_CHECK(idx, val_in_R8): calls shared subroutine save_cap_check_lbl */
static void rjit_emit_save_capture_check(RJitCompiler *rc, uint32_t idx, int val_reg)
{
    TJitBuf *c = &rc->code;
    int32_t ret_here = tb_new_label(c);
    if (val_reg != X_R8)
        x_mov_rr(c, X_R8, val_reg);
    x_mov_ri32(c, X_R9, (int32_t)idx);
    x_lea_rip_label(c, X_RCX, ret_here);
    x_jmp(c, rc->save_cap_check_lbl);
    tb_bind(c, ret_here);
}

/* Emit push of SPLIT frame with retry native label `retry_lbl` at current cptr (R13) */
static void rjit_emit_push_split(RJitCompiler *rc, int32_t retry_lbl)
{
    TJitBuf *c = &rc->code;
    rjit_emit_check_stack(rc, 3);
    x_lea_rip_label(c, X_RAX, retry_lbl);
    x_mov_mr(c, X_R15, 0, X_RAX);
    x_mov_mr(c, X_R15, 8, X_R13);
    x_mov_rr(c, X_RAX, X_RBP);
    x_mov_rm(c, X_RDX, X_RSP, 0);
    x_sub64_rr(c, X_RAX, X_RDX); /* bp byte offset from stack_buf */
    x_mov_mr(c, X_R15, 16, X_RAX);
    x_add64_ri(c, X_R15, 24);
    x_mov_rr(c, X_RBP, X_R15);
}

static void rjit_emit_ranges_step8(TJitBuf *c, const RJitQuantInfo8 *qi, int32_t stop_lbl)
{
    x_movdqu_rm(c, 10, X_R13, 0);
    for (int k = 0; k < qi->range_cnt; k++) {
        int dst = (qi->range_cnt == 1) ? 10 : ((k == 0) ? 11 : 12);
        if (dst != 10)
            x_movdqa_rr(c, dst, 10);
        if (qi->fold20[k])
            x_por(c, dst, 8);
        if (qi->lo[k] == qi->hi[k]) {
            x_pcmpeqb(c, dst, k * 2);
        } else {
            x_psubb(c, dst, k * 2);
            x_psubusb(c, dst, k * 2 + 1);
            x_pcmpeqb(c, dst, 9);
        }
        if (k > 0)
            x_por(c, 11, 12);
    }
    x_pmovmskb(c, X_RAX, (qi->range_cnt == 1) ? 10 : 11);
    if (qi->polarity == 1) {
        x_cmp32_ri(c, X_RAX, 0xFFFF);
        x_jcc(c, X_CC_NE, stop_lbl);
    } else {
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, stop_lbl);
    }
}

static void rjit_emit_nibble_step8(TJitBuf *c, const RJitQuantInfo8 *qi, int32_t stop_lbl)
{
    x_movdqu_rm(c, 4, X_R13, 0);
    x_movdqa_rr(c, 5, 4);
    x_psrlw_ri(c, 5, 4);
    x_pand(c, 4, 2);
    x_pand(c, 5, 2);
    x_movdqa_rr(c, 6, 0);
    x_pshufb(c, 6, 4);
    x_movdqa_rr(c, 4, 1);
    x_pshufb(c, 4, 5);
    x_pand(c, 6, 4);
    x_pcmpeqb(c, 6, 3);
    x_pmovmskb(c, X_RAX, 6);
    if (qi->polarity == 1) {
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, stop_lbl);
    } else {
        x_cmp32_ri(c, X_RAX, 0xFFFF);
        x_jcc(c, X_CC_NE, stop_lbl);
    }
}

static int rjit_emit_greedy_quant8(RJitCompiler *rc, const uint8_t *entry, uint32_t bc_len,
                                   uint32_t atom_pos, int lop, bool is_unicode, uint32_t quant_min,
                                   uint32_t quant_max, uint32_t exit_pc)
{
    TJitBuf *c = &rc->code;
    if (rc->pc_labels[exit_pc] < 0)
        rc->pc_labels[exit_pc] = tb_new_label(c);

    int is_tail;
    if (rjit_simd_quant_enabled())
        is_tail = rjit_is_tail_match(entry, bc_len, exit_pc);
    else
        is_tail = (exit_pc + 3u <= bc_len && entry[exit_pc] == REOP_save_end &&
                   entry[exit_pc + 2u] == REOP_match);

    RJitQuantInfo8 qi;
    rjit_analyze_quant8(&qi, entry, atom_pos, lop, is_unicode, rjit_cpu_has_byte_shuffle());

    if (qi.mode == RJIT_Q8_NONE) {
        if (quant_min > 0u)
            x_jmp(c, rc->no_match_lbl);
        return 1;
    }
    if (quant_max == 0u)
        return 1;

    const int has_upper = (quant_max < (uint32_t)INT32_MAX);
    const uint64_t min_bytes = (uint64_t)quant_min;
    const uint64_t max_bytes = (uint64_t)quant_max;
    const int auto_poss = (!is_tail && quant_min < quant_max && rjit_bounded_simd_quant_enabled())
                              ? rjit_is_auto_possessive8(entry, bc_len, qi.bm, is_unicode, exit_pc)
                              : 0;
    const int need_bt = (!is_tail && !auto_poss && quant_min < quant_max);
    const int need_min_check = (quant_min > 0u && qi.mode != RJIT_Q8_ALL);
    const int end_reg = has_upper ? X_R11 : X_R14;

    if (quant_min > 0u || has_upper) {
        x_mov_rr(c, X_RAX, X_R14);
        x_sub64_rr(c, X_RAX, X_R13);
        if (quant_min > 0u) {
            if (min_bytes <= 0x7FFFFFFFULL) {
                x_cmp64_ri(c, X_RAX, (int32_t)min_bytes);
            } else {
                x_mov_ri64(c, X_RDX, min_bytes);
                x_cmp64_rr(c, X_RAX, X_RDX);
            }
            x_jcc(c, X_CC_B, rc->no_match_lbl);
        }
    }

    if (need_bt || need_min_check) {
        if (quant_min == 0u) {
            x_mov_mr(c, X_RSP, 56, X_R13);
        } else {
            if (min_bytes <= 0x7FFFFFFFULL) {
                x_lea(c, X_RDX, X_R13, (int32_t)min_bytes);
            } else {
                x_mov_ri64(c, X_RDX, min_bytes);
                x_add64_rr(c, X_RDX, X_R13);
            }
            x_mov_mr(c, X_RSP, 56, X_RDX);
        }
    }

    if (has_upper) {
        if (quant_min == quant_max) {
            if (max_bytes <= 0x7FFFFFFFULL) {
                x_lea(c, X_R11, X_R13, (int32_t)max_bytes);
            } else {
                x_mov_ri64(c, X_R11, max_bytes);
                x_add64_rr(c, X_R11, X_R13);
            }
        } else {
            int32_t clamp_ok = tb_new_label(c);
            if (max_bytes <= 0x7FFFFFFFULL) {
                x_cmp64_ri(c, X_RAX, (int32_t)max_bytes);
                x_jcc(c, X_CC_BE, clamp_ok);
                x_mov_ri64(c, X_RAX, max_bytes);
            } else {
                x_mov_ri64(c, X_RDX, max_bytes);
                x_cmp64_rr(c, X_RAX, X_RDX);
                x_jcc(c, X_CC_BE, clamp_ok);
                x_mov_rr(c, X_RAX, X_RDX);
            }
            tb_bind(c, clamp_ok);
            x_mov_rr(c, X_R11, X_R13);
            x_add64_rr(c, X_R11, X_RAX);
        }
    }

    int32_t q_done = tb_new_label(c);
    const int use_simd = (!has_upper || quant_max > 4u);

    if (qi.mode == RJIT_Q8_ALL) {
        x_mov_rr(c, X_R13, end_reg);
    } else if (qi.mode == RJIT_Q8_RANGES && use_simd) {
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && qi.vec_exact) ? tb_new_label(c) : -1;
        int need_fold = 0, need_zero = 0;
        for (int k = 0; k < qi.range_cnt; k++) {
            if (qi.fold20[k])
                need_fold = 1;
            if (qi.lo[k] < qi.hi[k])
                need_zero = 1;
        }
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        for (int k = 0; k < qi.range_cnt; k++) {
            uint32_t lo4 = (uint32_t)qi.lo[k] * 0x01010101u;
            x_mov_ri32(c, X_RAX, (int32_t)lo4);
            x_movd_xr(c, k * 2, X_RAX);
            x_pshufd(c, k * 2, k * 2, 0);
            if (qi.lo[k] < qi.hi[k]) {
                uint32_t sp4 = (uint32_t)(uint8_t)(qi.hi[k] - qi.lo[k]) * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)sp4);
                x_movd_xr(c, k * 2 + 1, X_RAX);
                x_pshufd(c, k * 2 + 1, k * 2 + 1, 0);
            }
        }
        if (need_fold) {
            x_mov_ri32(c, X_RAX, 0x20202020);
            x_movd_xr(c, 8, X_RAX);
            x_pshufd(c, 8, 8, 0);
        }
        if (need_zero)
            x_pxor(c, 9, 9);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_ranges_step8(c, &qi, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, q_done);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_ranges_step8(c, &qi, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, q_done);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (qi.polarity == 1)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!qi.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, q_done);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else if (qi.mode == RJIT_Q8_NIBBLE && use_simd) {
        uint64_t nbm[4];
        memcpy(nbm, qi.nibble_lut, 32);
        int32_t lut_lbl = rjit_intern_bitmap(rc, nbm);
        if (lut_lbl < 0)
            return 0;
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && qi.vec_exact) ? tb_new_label(c) : -1;

        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        x_lea_rip_label(c, X_R10, lut_lbl);
        x_movdqu_rm(c, 0, X_R10, 0);
        x_movdqu_rm(c, 1, X_R10, 16);
        x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
        x_movd_xr(c, 2, X_RAX);
        x_pshufd(c, 2, 2, 0);
        x_pxor(c, 3, 3);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_nibble_step8(c, &qi, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, q_done);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_nibble_step8(c, &qi, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, q_done);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (qi.polarity == 0)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!qi.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, q_done);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else {
        int32_t q_loop = tb_new_label(c);
        tb_bind(c, q_loop);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        if (lop != REOP_any) {
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
                return 0;
        }
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_loop);
    }

    tb_bind(c, q_done);
    if (need_min_check) {
        x_mov_rm(c, X_R8, X_RSP, 56);
        x_cmp64_rr(c, X_R13, X_R8);
        x_jcc(c, X_CC_B, rc->no_match_lbl);
    }
    if (need_bt) {
        int32_t q_bt = tb_new_label(c), q_last = tb_new_label(c), q_multi = tb_new_label(c);
        if (!need_min_check)
            x_mov_rm(c, X_R8, X_RSP, 56);
        x_cmp64_rr(c, X_R13, X_R8);
        x_jcc(c, X_CC_BE, rc->pc_labels[exit_pc]);
        x_lea(c, X_RAX, X_R8, 1);
        x_cmp64_rr(c, X_R13, X_RAX);
        x_jcc(c, X_CC_A, q_multi);

        rjit_emit_check_stack(rc, 3);
        x_mov_rm(c, X_R8, X_RSP, 56);
        x_lea_rip_label(c, X_RAX, rc->pc_labels[exit_pc]);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_mov_mr(c, X_R15, 8, X_R8);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, q_multi);
        rjit_emit_check_stack(rc, 6);
        x_mov_rm(c, X_R8, X_RSP, 56);
        x_lea_rip_label(c, X_RAX, rc->no_match_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_mov_mr(c, X_R15, 8, X_R8);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);

        x_lea_rip_label(c, X_RAX, q_bt);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, -1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, q_bt);
        x_cmp64_rm(c, X_R13, X_R15, -16);
        x_jcc(c, X_CC_BE, q_last);
        x_lea_rip_label(c, X_RAX, q_bt);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, -1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, q_last);
        x_sub64_ri(c, X_R15, 24);
        x_mov_rm(c, X_RAX, X_R15, 16);
        x_mov_rm(c, X_RBP, X_RSP, 0);
        x_add64_rr(c, X_RBP, X_RAX);
        x_jmp(c, rc->pc_labels[exit_pc]);
    }
    return 1;
}

static int rjit_emit_lazy_quant8(RJitCompiler *rc, const uint8_t *entry, uint32_t bc_len,
                                 uint32_t atom_pos, int lop, bool is_unicode, uint32_t quant_min,
                                 uint32_t quant_max, uint32_t exit_pc, int *out_handled)
{
    TJitBuf *c = &rc->code;
    *out_handled = 0;

    RJitLazyQuantInfo8 li;
    if (!rjit_analyze_lazy_quant8(&li, entry, bc_len, atom_pos, lop, is_unicode, exit_pc,
                                  rjit_cpu_has_byte_shuffle()))
        return 1;

    *out_handled = 1;
    if (rc->pc_labels[exit_pc] < 0)
        rc->pc_labels[exit_pc] = tb_new_label(c);

    if (quant_min > 0u) {
        if (!rjit_emit_greedy_quant8(rc, entry, bc_len, atom_pos, lop, is_unicode, quant_min,
                                     quant_min, exit_pc))
            return 0;
    }

    const int has_upper = (quant_max < (uint32_t)INT32_MAX);
    const uint32_t rem_max = has_upper ? (quant_max - quant_min) : (uint32_t)INT32_MAX;
    if (has_upper && rem_max == 0u) {
        x_jmp(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    const uint64_t max_bytes = (uint64_t)rem_max;
    const int can_bt = !li.disjoint_xt;
    const int end_reg = has_upper ? X_R11 : X_R14;

    if (has_upper) {
        x_mov_rr(c, X_RAX, X_R14);
        x_sub64_rr(c, X_RAX, X_R13);
        int32_t clamp_ok = tb_new_label(c);
        if (max_bytes <= 0x7FFFFFFFULL) {
            x_cmp64_ri(c, X_RAX, (int32_t)max_bytes);
            x_jcc(c, X_CC_BE, clamp_ok);
            x_mov_ri64(c, X_RAX, max_bytes);
        } else {
            x_mov_ri64(c, X_RDX, max_bytes);
            x_cmp64_rr(c, X_RAX, X_RDX);
            x_jcc(c, X_CC_BE, clamp_ok);
            x_mov_rr(c, X_RAX, X_RDX);
        }
        tb_bind(c, clamp_ok);
        x_mov_rr(c, X_R11, X_R13);
        x_add64_rr(c, X_R11, X_RAX);
        if (can_bt) {
            x_mov_mr(c, X_RSP, 32, X_R11); /* [rsp + 32] = max_cptr */
            x_xor32_rr(c, X_RAX, X_RAX);
            x_mov_mr(c, X_RSP, 56, X_RAX); /* [rsp + 56] = has_sentinel (0) */
        }
    }

    int32_t lazy_scan_lbl = tb_new_label(c);
    int32_t lazy_stop = tb_new_label(c);
    int32_t lazy_bt_lbl = (can_bt && has_upper) ? tb_new_label(c) : lazy_scan_lbl;
    const int use_simd = (!has_upper || rem_max > 4u);

    tb_bind(c, lazy_scan_lbl);
    if (li.cont.mode == RJIT_Q8_RANGES && use_simd) {
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && li.cont.vec_exact) ? tb_new_label(c) : -1;
        int need_fold = 0, need_zero = 0;
        for (int k = 0; k < li.cont.range_cnt; k++) {
            if (li.cont.fold20[k])
                need_fold = 1;
            if (li.cont.lo[k] < li.cont.hi[k])
                need_zero = 1;
        }
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        for (int k = 0; k < li.cont.range_cnt; k++) {
            uint32_t lo4 = (uint32_t)li.cont.lo[k] * 0x01010101u;
            x_mov_ri32(c, X_RAX, (int32_t)lo4);
            x_movd_xr(c, k * 2, X_RAX);
            x_pshufd(c, k * 2, k * 2, 0);
            if (li.cont.lo[k] < li.cont.hi[k]) {
                uint32_t sp4 = (uint32_t)(uint8_t)(li.cont.hi[k] - li.cont.lo[k]) * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)sp4);
                x_movd_xr(c, k * 2 + 1, X_RAX);
                x_pshufd(c, k * 2 + 1, k * 2 + 1, 0);
            }
        }
        if (need_fold) {
            x_mov_ri32(c, X_RAX, 0x20202020);
            x_movd_xr(c, 8, X_RAX);
            x_pshufd(c, 8, 8, 0);
        }
        if (need_zero)
            x_pxor(c, 9, 9);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_ranges_step8(c, &li.cont, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, lazy_stop);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_ranges_step8(c, &li.cont, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, lazy_stop);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (li.cont.polarity == 1)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!li.cont.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, lazy_stop);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else if (li.cont.mode == RJIT_Q8_NIBBLE && use_simd) {
        uint64_t nbm[4];
        memcpy(nbm, li.cont.nibble_lut, 32);
        int32_t lut_lbl = rjit_intern_bitmap(rc, nbm);
        if (lut_lbl < 0)
            return 0;
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && li.cont.vec_exact) ? tb_new_label(c) : -1;

        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        x_lea_rip_label(c, X_R10, lut_lbl);
        x_movdqu_rm(c, 0, X_R10, 0);
        x_movdqu_rm(c, 1, X_R10, 16);
        x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
        x_movd_xr(c, 2, X_RAX);
        x_pshufd(c, 2, 2, 0);
        x_pxor(c, 3, 3);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_nibble_step8(c, &li.cont, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, lazy_stop);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_nibble_step8(c, &li.cont, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, lazy_stop);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (li.cont.polarity == 0)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!li.cont.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, lazy_stop);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else {
        int32_t q_loop = tb_new_label(c);
        tb_bind(c, q_loop);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_loop);
    }

    tb_bind(c, lazy_stop);
    x_cmp64_rr(c, X_R13, X_R14);
    x_jcc(c, X_CC_AE, rc->no_match_lbl);
    x_movzx8_rm(c, X_RAX, X_R13, 0);
    if (!rjit_emit_test_bitmap8(rc, li.term_bm, rc->no_match_lbl))
        return 0;

    if (!can_bt) {
        x_jmp(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    if (!has_upper) {
        if (!li.term_subset_x) {
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, li.atom_bm, rc->pc_labels[exit_pc]))
                return 0;
        }
        rjit_emit_check_stack(rc, 3);
        x_lea_rip_label(c, X_RAX, lazy_bt_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, 1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    {
        int32_t no_push_lbl = tb_new_label(c), have_sent_lbl = tb_new_label(c);
        x_cmp64_rr(c, X_R13, X_R11);
        x_jcc(c, X_CC_AE, no_push_lbl);
        if (!li.term_subset_x) {
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, li.atom_bm, no_push_lbl))
                return 0;
        }
        x_mov_rm(c, X_RAX, X_RSP, 56);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, have_sent_lbl);

        rjit_emit_check_stack(rc, 6);
        x_mov_rm(c, X_R8, X_RSP, 32); /* reload max_cptr across possible grow_stack */
        x_lea_rip_label(c, X_RAX, rc->no_match_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_mov_mr(c, X_R15, 8, X_R8);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);

        x_lea_rip_label(c, X_RAX, lazy_bt_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, 1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, have_sent_lbl);
        rjit_emit_check_stack(rc, 3);
        x_lea_rip_label(c, X_RAX, lazy_bt_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, 1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, no_push_lbl);
        x_mov_rm(c, X_RAX, X_RSP, 56);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, rc->pc_labels[exit_pc]);
        x_sub64_ri(c, X_R15, 24);
        x_mov_rm(c, X_RAX, X_R15, 16);
        x_mov_rm(c, X_RBP, X_RSP, 0);
        x_add64_rr(c, X_RBP, X_RAX);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, lazy_bt_lbl);
        x_mov_ri64(c, X_RAX, 1);
        x_mov_mr(c, X_RSP, 56, X_RAX);
        x_mov_rm(c, X_R11, X_R15, -16);
        x_mov_mr(c, X_RSP, 32, X_R11);
        x_jmp(c, lazy_scan_lbl);
    }
    return 1;
}

/* Emit packed 32/16/8-bit unrolled verification of anchor bytes `ai->ch[start_i .. end_i)` at `[base_reg + start_i]`.
 * Clobbers only RAX; preserves RCX, R8, R9, R10, R11, R13, R14. */
static void rjit_emit_verify_anchor_span8(TJitBuf *c, const RJitAnchorInfo8 *ai, int base_reg,
                                          uint32_t start_i, uint32_t end_i, int32_t mismatch_lbl)
{
    uint32_t i = start_i;
    while (i + 4u <= end_i) {
        uint32_t tgt32 = (uint32_t)ai->ch[i] | ((uint32_t)ai->ch[i + 1u] << 8) |
                         ((uint32_t)ai->ch[i + 2u] << 16) | ((uint32_t)ai->ch[i + 3u] << 24);
        uint32_t msk32 = (ai->fold20[i] ? 0x20u : 0u) | (ai->fold20[i + 1u] ? 0x2000u : 0u) |
                         (ai->fold20[i + 2u] ? 0x200000u : 0u) |
                         (ai->fold20[i + 3u] ? 0x20000000u : 0u);
        if (msk32 == 0u) {
            x_cmp32_mi(c, base_reg, (int32_t)i, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        } else {
            x_mov32_rm(c, X_RAX, base_reg, (int32_t)i);
            x_or32_ri(c, X_RAX, (int32_t)msk32);
            x_cmp32_ri(c, X_RAX, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        }
        i += 4u;
    }
    if (i + 2u <= end_i) {
        uint32_t tgt16 = (uint32_t)ai->ch[i] | ((uint32_t)ai->ch[i + 1u] << 8);
        uint32_t msk16 = (ai->fold20[i] ? 0x20u : 0u) | (ai->fold20[i + 1u] ? 0x2000u : 0u);
        x_movzx16_rm(c, X_RAX, base_reg, (int32_t)i);
        if (msk16 != 0u)
            x_or32_ri(c, X_RAX, (int32_t)msk16);
        x_cmp32_ri(c, X_RAX, (int32_t)tgt16);
        x_jcc(c, X_CC_NE, mismatch_lbl);
        i += 2u;
    }
    if (i < end_i) {
        x_movzx8_rm(c, X_RAX, base_reg, (int32_t)i);
        if (ai->fold20[i])
            x_or32_ri(c, X_RAX, 0x20);
        x_cmp32_ri(c, X_RAX, (int32_t)ai->ch[i]);
        x_jcc(c, X_CC_NE, mismatch_lbl);
    }
}

static int rjit_emit_first_last_anchor8(RJitCompiler *rc, const RJitAnchorInfo8 *ai,
                                        const RJitStartInfo8 *si, int has_filter,
                                        int32_t search_scan_lbl)
{
    TJitBuf *c = &rc->code;
    const uint32_t L = ai->len;
    const uint32_t span = L - 1u;
    const uint32_t min_b = ai->min_off;
    const uint32_t max_b = ai->max_off;
    const int need_fold = (ai->fold20[0] != 0 || ai->fold20[span] != 0);

    int32_t vec64_loop = tb_new_label(c);
    int32_t vec_loop = tb_new_label(c), vec_hit = tb_new_label(c), vec_next_bit = tb_new_label(c);
    int32_t scalar_tail = tb_new_label(c), scalar_next = tb_new_label(c);
    int32_t anchor_matched = tb_new_label(c), anchor_done = tb_new_label(c);

    if (si->mandatory && si->cnt == 0) {
        x_jmp(c, rc->ret_0_lbl);
        return 1;
    }

    /* Require at least (min_b + L) bytes remaining in [R13, R14) */
    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R13);
    x_cmp64_ri(c, X_RAX, (int32_t)(min_b + L));
    x_jcc(c, X_CC_B, rc->ret_0_lbl);

    /* R10 = q = R13 + min_b; R11 = scalar_limit = R14 - L */
    if (min_b > 0u)
        x_lea(c, X_R10, X_R13, (int32_t)min_b);
    else
        x_mov_rr(c, X_R10, X_R13);
    x_lea(c, X_R11, X_R14, -(int32_t)L);

    /* Check if at least (span + 16) bytes remain from R10 for dual 16B vector loads */
    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R10);
    x_cmp64_ri(c, X_RAX, (int32_t)(span + 16u));
    x_jcc(c, X_CC_B, scalar_tail);

    x_lea(c, X_R9, X_R14, -(int32_t)(span + 16u)); /* R9 = vec_limit */
    x_mov_ri32(c, X_RAX, (int32_t)((uint32_t)ai->ch[0] * 0x01010101u));
    x_movd_xr(c, 0, X_RAX);
    x_pshufd(c, 0, 0, 0); /* XMM0 = dup16(first) */
    x_mov_ri32(c, X_RAX, (int32_t)((uint32_t)ai->ch[span] * 0x01010101u));
    x_movd_xr(c, 1, X_RAX);
    x_pshufd(c, 1, 1, 0); /* XMM1 = dup16(last) */
    if (need_fold) {
        x_mov_ri32(c, X_RAX, 0x20202020);
        x_movd_xr(c, 2, X_RAX);
        x_pshufd(c, 2, 2, 0); /* XMM2 = dup16(0x20) */
    }

    /* 64B/iter (4x16B) First+Last Dual-Vector Unrolled Fast Scan (XMM0..XMM5 volatile only) */
    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R10);
    x_cmp64_ri(c, X_RAX, (int32_t)(span + 64u));
    x_jcc(c, X_CC_B, vec_loop);
    x_lea(c, X_RDX, X_R14, -(int32_t)(span + 64u)); /* RDX = vec64_limit */

    tb_bind(c, vec64_loop);
    for (int lane = 0; lane < 4; lane++) {
        int32_t off = lane * 16;
        x_movdqu_rm(c, 3, X_R10, off);
        x_movdqu_rm(c, 4, X_R10, off + (int32_t)span);
        if (ai->fold20[0])
            x_por(c, 3, 2);
        if (ai->fold20[span])
            x_por(c, 4, 2);
        x_pcmpeqb(c, 3, 0);
        x_pcmpeqb(c, 4, 1);
        x_pand(c, 3, 4);
        if (lane == 0)
            x_movdqa_rr(c, 5, 3);
        else
            x_por(c, 5, 3);
    }
    x_pmovmskb(c, X_RCX, 5);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NE, vec_loop);
    x_add64_ri(c, X_R10, 64);
    x_cmp64_rr(c, X_R10, X_RDX);
    x_jcc(c, X_CC_BE, vec64_loop);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_A, scalar_tail);

    /* 16B/cycle First+Last Dual-Vector Lane Bitmask AND Loop */
    tb_bind(c, vec_loop);
    x_movdqu_rm(c, 3, X_R10, 0);
    x_movdqu_rm(c, 4, X_R10, (int32_t)span);
    if (ai->fold20[0])
        x_por(c, 3, 2);
    if (ai->fold20[span])
        x_por(c, 4, 2);
    x_pcmpeqb(c, 3, 0);
    x_pcmpeqb(c, 4, 1);
    x_pand(c, 3, 4);
    x_pmovmskb(c, X_RCX, 3);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);
    x_jmp(c, scalar_tail);

    /* Multi-hit in-chunk bit-clear loop with inline packed 32/16/8-bit middle verification */
    tb_bind(c, vec_hit);
    x_bsf32_rr(c, X_RAX, X_RCX);
    x_mov_rr(c, X_R8, X_R10);
    x_add64_rr(c, X_R8, X_RAX); /* R8 = cand_q */
    if (L > 2u)
        rjit_emit_verify_anchor_span8(c, ai, X_R8, 1u, span, vec_next_bit);
    x_jmp(c, anchor_matched);

    tb_bind(c, vec_next_bit);
    x_lea(c, X_RDX, X_RCX, -1);
    x_and32_rr(c, X_RCX, X_RDX);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);

    /* Scalar tail for remaining < 16 positions up to R11 = cbuf_end - L */
    tb_bind(c, scalar_tail);
    x_cmp64_rr(c, X_R10, X_R11);
    x_jcc(c, X_CC_A, rc->ret_0_lbl);
    rjit_emit_verify_anchor_span8(c, ai, X_R10, 0u, L, scalar_next);
    x_mov_rr(c, X_R8, X_R10);
    x_jmp(c, anchor_matched);

    tb_bind(c, scalar_next);
    x_add64_ri(c, X_R10, 1);
    x_jmp(c, scalar_tail);

    /* Full L-byte anchor verified at R8 = q_hit! */
    tb_bind(c, anchor_matched);
    if (min_b == max_b) {
        if (min_b > 0u)
            x_lea(c, X_R13, X_R8, -(int32_t)min_b);
        else
            x_mov_rr(c, X_R13, X_R8);
        if (has_filter || (min_b > 0u && si->mandatory && si->cnt < 256)) {
            int32_t bm_miss = tb_new_label(c);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
                return 0;
            x_jmp(c, anchor_done);
            tb_bind(c, bm_miss);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
        }
    } else {
        int32_t keep_cptr = tb_new_label(c);
        x_mov_rr(c, X_RAX, X_R8);
        x_sub64_rr(c, X_RAX, X_R13);
        x_cmp64_ri(c, X_RAX, (int32_t)max_b);
        x_jcc(c, X_CC_BE, keep_cptr);
        x_lea(c, X_R13, X_R8, -(int32_t)max_b);
        tb_bind(c, keep_cptr);
        if (has_filter || (si->mandatory && si->cnt < 256)) {
            int32_t chk_bm = tb_new_label(c), bm_miss = tb_new_label(c);
            if (min_b > 0u)
                x_lea(c, X_R9, X_R8, -(int32_t)min_b);
            else
                x_mov_rr(c, X_R9, X_R8); /* R9 = latest valid cptr for q_hit */
            tb_bind(c, chk_bm);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
                return 0;
            x_jmp(c, anchor_done);
            tb_bind(c, bm_miss);
            x_add64_ri(c, X_R13, 1);
            x_cmp64_rr(c, X_R13, X_R9);
            x_jcc(c, X_CC_BE, chk_bm);
            x_jmp(c, search_scan_lbl);
        }
    }
    tb_bind(c, anchor_done);
    return 1;
}

static void rjit_emit_verify_teddy_pat8(TJitBuf *c, const RJitTeddyPat8 *pat, int base_reg,
                                        int32_t mismatch_lbl)
{
    uint32_t i = 0u, end_i = pat->len;
    while (i + 4u <= end_i) {
        uint32_t tgt32 = (uint32_t)pat->ch[i] | ((uint32_t)pat->ch[i + 1u] << 8) |
                         ((uint32_t)pat->ch[i + 2u] << 16) | ((uint32_t)pat->ch[i + 3u] << 24);
        uint32_t msk32 = (pat->fold20[i] ? 0x20u : 0u) | (pat->fold20[i + 1u] ? 0x2000u : 0u) |
                         (pat->fold20[i + 2u] ? 0x200000u : 0u) |
                         (pat->fold20[i + 3u] ? 0x20000000u : 0u);
        if (msk32 == 0u) {
            x_cmp32_mi(c, base_reg, (int32_t)i, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        } else {
            x_mov32_rm(c, X_RAX, base_reg, (int32_t)i);
            x_or32_ri(c, X_RAX, (int32_t)msk32);
            x_cmp32_ri(c, X_RAX, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        }
        i += 4u;
    }
    if (i + 2u <= end_i) {
        uint32_t tgt16 = (uint32_t)pat->ch[i] | ((uint32_t)pat->ch[i + 1u] << 8);
        uint32_t msk16 = (pat->fold20[i] ? 0x20u : 0u) | (pat->fold20[i + 1u] ? 0x2000u : 0u);
        x_movzx16_rm(c, X_RAX, base_reg, (int32_t)i);
        if (msk16 != 0u)
            x_or32_ri(c, X_RAX, (int32_t)msk16);
        x_cmp32_ri(c, X_RAX, (int32_t)tgt16);
        x_jcc(c, X_CC_NE, mismatch_lbl);
        i += 2u;
    }
    if (i < end_i) {
        x_movzx8_rm(c, X_RAX, base_reg, (int32_t)i);
        if (pat->fold20[i])
            x_or32_ri(c, X_RAX, 0x20);
        x_cmp32_ri(c, X_RAX, (int32_t)pat->ch[i]);
        x_jcc(c, X_CC_NE, mismatch_lbl);
    }
}

static int rjit_emit_teddy8(RJitCompiler *rc, const RJitTeddyInfo8 *ti, const RJitStartInfo8 *si,
                            int has_filter, int32_t search_scan_lbl)
{
    TJitBuf *c = &rc->code;
    uint64_t lbm0[4], lbm1[4];
    memcpy(lbm0, ti->lut0, 32);
    memcpy(lbm1, ti->lut1, 32);
    int32_t lut0_lbl = rjit_intern_bitmap(rc, lbm0);
    int32_t lut1_lbl = rjit_intern_bitmap(rc, lbm1);
    if (lut0_lbl < 0 || lut1_lbl < 0)
        return 0;

    if (si->mandatory && si->cnt == 0) {
        x_jmp(c, rc->ret_0_lbl);
        return 1;
    }

    const uint32_t D = ti->fixed_off;
    const uint32_t min_l = ti->min_len;
    const uint32_t vec_span = ti->max_len - 1u;
    int32_t vec_loop = tb_new_label(c), vec_hit = tb_new_label(c);
    int32_t scalar_tail = tb_new_label(c), scalar_loop = tb_new_label(c),
            scalar_next = tb_new_label(c);
    int32_t verify_cand = tb_new_label(c), cand_mismatch = tb_new_label(c);
    int32_t teddy_matched = tb_new_label(c), teddy_done = tb_new_label(c);

    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R13);
    x_cmp64_ri(c, X_RAX, (int32_t)(D + min_l));
    x_jcc(c, X_CC_B, rc->ret_0_lbl);

    if (D > 0u)
        x_lea(c, X_R10, X_R13, (int32_t)D);
    else
        x_mov_rr(c, X_R10, X_R13);
    x_lea(c, X_R11, X_R14, -(int32_t)min_l); /* R11 = scalar_limit */
    x_lea_rip_label(c, X_RDI, lut0_lbl);
    x_lea_rip_label(c, X_RSI, lut1_lbl);

    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R10);
    x_cmp64_ri(c, X_RAX, (int32_t)(vec_span + 16u));
    x_jcc(c, X_CC_B, scalar_tail);

    x_lea(c, X_R9, X_R14, -(int32_t)(vec_span + 16u)); /* R9 = vec_limit */
    x_movdqu_rm(c, 0, X_RDI, 0);                       /* XMM0 = lut0_lo */
    x_movdqu_rm(c, 1, X_RDI, 16);                      /* XMM1 = lut0_hi */
    x_movdqu_rm(c, 2, X_RSI, 0);                       /* XMM2 = lut1_lo */
    x_movdqu_rm(c, 3, X_RSI, 16);                      /* XMM3 = lut1_hi */
    x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
    x_movd_xr(c, 4, X_RAX);
    x_pshufd(c, 4, 4, 0); /* XMM4 = 16x 0x0F */
    x_pxor(c, 5, 5);      /* XMM5 = 0 */

    /* 16B/cycle SSSE3 Teddy 8-Bucket Dual-Position Nibble Fingerprint Vector Loop */
    tb_bind(c, vec_loop);
    x_movdqu_rm(c, 6, X_R10, (int32_t)ti->pos0);
    x_movdqa_rr(c, 7, 6);
    x_psrlw_ri(c, 7, 4);
    x_pand(c, 6, 4);
    x_pand(c, 7, 4);
    x_movdqa_rr(c, 8, 0);
    x_pshufb(c, 8, 6);
    x_movdqa_rr(c, 6, 1);
    x_pshufb(c, 6, 7);
    x_pand(c, 8, 6); /* XMM8 = B0 */

    x_movdqu_rm(c, 6, X_R10, (int32_t)ti->pos1);
    x_movdqa_rr(c, 7, 6);
    x_psrlw_ri(c, 7, 4);
    x_pand(c, 6, 4);
    x_pand(c, 7, 4);
    x_movdqa_rr(c, 9, 2);
    x_pshufb(c, 9, 6);
    x_movdqa_rr(c, 6, 3);
    x_pshufb(c, 6, 7);
    x_pand(c, 9, 6); /* XMM9 = B1 */

    x_pand(c, 8, 9); /* M = B0 & B1 */
    x_pcmpeqb(c, 8, 5);
    x_pmovmskb(c, X_RCX, 8);
    x_xor32_ri(c, X_RCX, 0xFFFF);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);
    x_jmp(c, scalar_tail);

    tb_bind(c, vec_hit);
    x_bsf32_rr(c, X_RAX, X_RCX);
    x_mov_rr(c, X_R8, X_R10);
    x_add64_rr(c, X_R8, X_RAX); /* R8 = cand_q, ECX != 0 */
    x_jmp(c, verify_cand);

    tb_bind(c, scalar_tail);
    x_xor32_rr(c, X_RCX, X_RCX); /* ECX == 0 sentinel for scalar_tail */
    tb_bind(c, scalar_loop);
    x_cmp64_rr(c, X_R10, X_R11);
    x_jcc(c, X_CC_A, rc->ret_0_lbl);
    x_mov_rr(c, X_R8, X_R10);

    /* Shared bucket-dispatched candidate verifier (uses only RAX & RDX as scratch!) */
    tb_bind(c, verify_cand);
    x_movzx8_rm(c, X_RAX, X_R8, (int32_t)ti->pos0);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, 15);
    x_movzx8_rm_idx(c, X_RDX, X_RDI, X_RDX, 0, 0);
    x_shr32_ri(c, X_RAX, 4);
    x_movzx8_rm_idx(c, X_RAX, X_RDI, X_RAX, 0, 16);
    x_and32_rr(c, X_RDX, X_RAX);

    x_movzx8_rm(c, X_RAX, X_R8, (int32_t)ti->pos1);
    x_and32_ri(c, X_RAX, 15);
    x_movzx8_rm_idx(c, X_RAX, X_RSI, X_RAX, 0, 0);
    x_and32_rr(c, X_RDX, X_RAX);
    x_movzx8_rm(c, X_RAX, X_R8, (int32_t)ti->pos1);
    x_shr32_ri(c, X_RAX, 4);
    x_movzx8_rm_idx(c, X_RAX, X_RSI, X_RAX, 0, 16);
    x_and32_rr(c, X_RDX, X_RAX);
    x_jcc(c, X_CC_E, cand_mismatch);

    for (uint32_t b = 0; b < ti->num_buckets; b++) {
        int has_b = 0;
        for (uint32_t m = 0; m < ti->num_pats; m++) {
            if (ti->pats[m].bucket == b) {
                has_b = 1;
                break;
            }
        }
        if (!has_b)
            continue;
        int32_t skip_b = tb_new_label(c);
        x_test32_ri(c, X_RDX, 1u << b);
        x_jcc(c, X_CC_E, skip_b);
        for (uint32_t m = 0; m < ti->num_pats; m++) {
            if (ti->pats[m].bucket != b)
                continue;
            int32_t next_m = tb_new_label(c);
            if (ti->pats[m].len > min_l) {
                x_lea(c, X_RAX, X_R8, (int32_t)ti->pats[m].len);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, next_m);
            }
            rjit_emit_verify_teddy_pat8(c, &ti->pats[m], X_R8, next_m);
            x_jmp(c, teddy_matched);
            tb_bind(c, next_m);
        }
        tb_bind(c, skip_b);
    }

    tb_bind(c, cand_mismatch);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, scalar_next);
    x_lea(c, X_RAX, X_RCX, -1);
    x_and32_rr(c, X_RCX, X_RAX);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);
    x_jmp(c, scalar_tail);

    tb_bind(c, scalar_next);
    x_add64_ri(c, X_R10, 1);
    x_jmp(c, scalar_loop);

    tb_bind(c, teddy_matched);
    if (D > 0u)
        x_lea(c, X_R13, X_R8, -(int32_t)D);
    else
        x_mov_rr(c, X_R13, X_R8);
    if (has_filter || (D > 0u && si->mandatory && si->cnt < 256)) {
        int32_t bm_miss = tb_new_label(c);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
            return 0;
        x_jmp(c, teddy_done);
        tb_bind(c, bm_miss);
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, search_scan_lbl);
    }
    tb_bind(c, teddy_done);
    return 1;
}

static void rjit_assign_zbt_slots_amd64(RJitZeroBtInfo *zbt, int is_search)
{
    int rdi_avail = (int)zbt->rdi_free;
    int rsi_avail = (int)zbt->rsi_free;
    int can_use_r15_for_slot = (!is_search && zbt->fuse_entry_mask == 0u);
    int rbp_free = 1;
    uint32_t stage_cnt = 0u;
    zbt->uses_extra_reg0 = 0u;
    zbt->uses_extra_reg1 = (is_search || zbt->fuse_entry_mask != 0u) ? 1u : 0u;

    for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
        uint32_t bit = (1u << idx);
        if (!(zbt->written_mask & bit))
            continue;
        if ((zbt->fuse_entry_mask | zbt->fuse_tail_mask) & bit)
            continue;
        if (rdi_avail) {
            zbt->slot_reg[idx] = (int8_t)X_RDI;
            rdi_avail = 0;
        } else if (rsi_avail) {
            zbt->slot_reg[idx] = (int8_t)X_RSI;
            rsi_avail = 0;
        } else if (rbp_free) {
            zbt->slot_reg[idx] = (int8_t)X_RBP;
            zbt->uses_extra_reg0 = 1u;
            rbp_free = 0;
        } else if (can_use_r15_for_slot) {
            zbt->slot_reg[idx] = (int8_t)X_R15;
            zbt->uses_extra_reg1 = 1u;
            can_use_r15_for_slot = 0;
        } else {
            zbt->slot_reg[idx] = -1;
            zbt->slot_sp_off[idx] = (int16_t)(72u + stage_cnt * 8u);
            stage_cnt++;
        }
    }
    zbt->stack_stage_cnt = stage_cnt;
}

static void rjit_emit_zbt_cand_init_amd64(RJitCompiler *rc, int is_search)
{
    TJitBuf *c = &rc->code;
    if (is_search || rc->zbt.fuse_entry_mask != 0u)
        x_mov_rr(c, X_R15, X_R13);
    if (rc->zbt.opt_mask != 0u) {
        int zeroed_rax = 0;
        for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
            if (!(rc->zbt.opt_mask & (1u << idx)))
                continue;
            if (rc->zbt.slot_reg[idx] >= 0) {
                x_xor32_rr(c, rc->zbt.slot_reg[idx], rc->zbt.slot_reg[idx]);
            } else {
                if (!zeroed_rax) {
                    x_xor32_rr(c, X_RAX, X_RAX);
                    zeroed_rax = 1;
                }
                x_mov_mr(c, X_RSP, rc->zbt.slot_sp_off[idx], X_RAX);
            }
        }
    }
}

static void rjit_emit_zbt_save_amd64(RJitCompiler *rc, uint32_t idx)
{
    TJitBuf *c = &rc->code;
    uint32_t bit = (1u << idx);
    if ((rc->zbt.fuse_entry_mask | rc->zbt.fuse_tail_mask) & bit)
        return;
    if (rc->zbt.slot_reg[idx] >= 0)
        x_mov_rr(c, rc->zbt.slot_reg[idx], X_R13);
    else
        x_mov_mr(c, X_RSP, rc->zbt.slot_sp_off[idx], X_R13);
}

static void rjit_emit_zbt_reset_amd64(RJitCompiler *rc, uint32_t v1, uint32_t v2)
{
    TJitBuf *c = &rc->code;
    int zeroed_rax = 0;
    for (uint32_t v = v1; v <= v2; v++) {
        for (uint32_t k = 0; k < 2u; k++) {
            uint32_t idx = 2u * v + k;
            if (!(rc->zbt.written_mask & (1u << idx)))
                continue;
            if (rc->zbt.slot_reg[idx] >= 0) {
                x_xor32_rr(c, rc->zbt.slot_reg[idx], rc->zbt.slot_reg[idx]);
            } else {
                if (!zeroed_rax) {
                    x_xor32_rr(c, X_RAX, X_RAX);
                    zeroed_rax = 1;
                }
                x_mov_mr(c, X_RSP, rc->zbt.slot_sp_off[idx], X_RAX);
            }
        }
    }
}

static void rjit_emit_zbt_commit_amd64(RJitCompiler *rc)
{
    TJitBuf *c = &rc->code;
    for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
        uint32_t bit = (1u << idx);
        if (!(rc->zbt.written_mask & bit))
            continue;
        if (rc->zbt.fuse_entry_mask & bit) {
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), X_R15);
        } else if (rc->zbt.fuse_tail_mask & bit) {
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), X_R13);
        } else if (rc->zbt.slot_reg[idx] >= 0) {
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), rc->zbt.slot_reg[idx]);
        } else {
            x_mov_rm(c, X_RAX, X_RSP, rc->zbt.slot_sp_off[idx]);
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), X_RAX);
        }
    }
}

static void rjit_emit_lit_diamond8_amd64(RJitCompiler *rc, const RJitLitDiamond8 *di)
{
    TJitBuf *c = &rc->code;
    if (rc->pc_labels[di->join_pc] < 0)
        rc->pc_labels[di->join_pc] = tb_new_label(c);
    for (uint32_t m = 0; m < di->num_arms; m++) {
        const RJitLitArm8 *arm = &di->arms[m];
        int32_t next_lbl = (m + 1u < di->num_arms) ? tb_new_label(c) : rc->no_match_lbl;
        x_lea(c, X_RAX, X_R13, (int32_t)arm->len);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, next_lbl);
        uint32_t k = 0;
        while (k + 4u <= arm->len) {
            uint32_t target = (uint32_t)arm->ch[k] | ((uint32_t)arm->ch[k + 1u] << 8) |
                              ((uint32_t)arm->ch[k + 2u] << 16) | ((uint32_t)arm->ch[k + 3u] << 24);
            uint32_t fmask = (arm->fold20[k] ? 0x20u : 0u) | (arm->fold20[k + 1u] ? 0x2000u : 0u) |
                             (arm->fold20[k + 2u] ? 0x200000u : 0u) |
                             (arm->fold20[k + 3u] ? 0x20000000u : 0u);
            if (fmask == 0u) {
                x_cmp32_mi(c, X_R13, (int32_t)k, (int32_t)target);
            } else {
                x_mov32_rm(c, X_RAX, X_R13, (int32_t)k);
                x_or32_ri(c, X_RAX, (int32_t)fmask);
                x_cmp32_ri(c, X_RAX, (int32_t)target);
            }
            x_jcc(c, X_CC_NE, next_lbl);
            k += 4u;
        }
        if (k + 2u <= arm->len) {
            uint32_t target16 = (uint32_t)arm->ch[k] | ((uint32_t)arm->ch[k + 1u] << 8);
            uint32_t fmask16 = (arm->fold20[k] ? 0x20u : 0u) | (arm->fold20[k + 1u] ? 0x2000u : 0u);
            x_movzx16_rm(c, X_RAX, X_R13, (int32_t)k);
            if (fmask16 != 0u)
                x_or32_ri(c, X_RAX, (int32_t)fmask16);
            x_cmp32_ri(c, X_RAX, (int32_t)target16);
            x_jcc(c, X_CC_NE, next_lbl);
            k += 2u;
        }
        if (k < arm->len) {
            x_movzx8_rm(c, X_RAX, X_R13, (int32_t)k);
            if (arm->fold20[k])
                x_or32_ri(c, X_RAX, 0x20);
            x_cmp32_ri(c, X_RAX, (int32_t)arm->ch[k]);
            x_jcc(c, X_CC_NE, next_lbl);
        }
        x_add64_ri(c, X_R13, (int32_t)arm->len);
        x_jmp(c, rc->pc_labels[di->join_pc]);
        if (m + 1u < di->num_arms)
            tb_bind(c, next_lbl);
    }
}

static RJitEntryFn rjit_compile_8bit(const uint8_t *bc_buf, const uint8_t *entry, uint32_t bc_len,
                                     int cap_count, bool is_unicode, int is_search,
                                     const uint8_t *filter, const uint8_t *lookahead,
                                     uint8_t *out_zbt_flags)
{
    if (out_zbt_flags)
        *out_zbt_flags = 0u;
    if (bc_len == 0 || bc_len > 32768)
        return NULL;

    RJitCompiler rc;
    memset(&rc, 0, sizeof(rc));
    tb_init(&rc.code);
    rc.bc_len = bc_len;
    rc.cap_count = cap_count;
    rc.pc_labels = (int32_t *)malloc(bc_len * sizeof(int32_t));
    rc.is_target = (uint8_t *)calloc(bc_len + 1, 1);
    if (!rc.pc_labels || !rc.is_target)
        goto fail;
    for (uint32_t i = 0; i < bc_len; i++)
        rc.pc_labels[i] = -1;

    /* Pass 0: validate all opcodes & pre-allocate jump target labels */
    int has_quant_op = 0;
    for (uint32_t pos = 0; pos < bc_len;) {
        int op = entry[pos];
        int sz = rjit_opcode_len(entry, pos, bc_len);
        if (sz <= 0)
            goto fail;
        switch (op) {
        case REOP_invalid:
        case REOP_backward_back_reference:
        case REOP_backward_back_reference_i:
            goto fail; /* delegate rare backward backref to C VM */
        case REOP_save_start:
        case REOP_save_end:
            if (entry[pos + 1] >= (uint32_t)cap_count)
                goto fail;
            break;
        case REOP_save_reset:
            if (entry[pos + 2] >= (uint32_t)cap_count || entry[pos + 1] > entry[pos + 2])
                goto fail;
            break;
        case REOP_split_goto_first:
        case REOP_split_next_first:
        case REOP_split_guard_goto_first:
        case REOP_split_guard_next_first:
        case REOP_set_i32:
            has_quant_op = 1;
            break;
        default:
            break;
        }
        int32_t tgt = rjit_branch_target(entry, pos, op);
        if (tgt >= 0) {
            if ((uint32_t)tgt >= bc_len)
                goto fail;
            if (rc.pc_labels[tgt] < 0)
                rc.pc_labels[tgt] = tb_new_label(&rc.code);
            rc.is_target[tgt] = 1;
        }
        /* split_* also push fallthrough pos + sz as retry target */
        if (op == REOP_split_goto_first || op == REOP_split_next_first ||
            op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first ||
            op == REOP_loop_split_goto_first || op == REOP_loop_split_next_first ||
            op == REOP_loop_check_adv_split_goto_first ||
            op == REOP_loop_check_adv_split_next_first) {
            uint32_t fall = pos + (uint32_t)sz;
            if (fall >= bc_len)
                goto fail;
            if (rc.pc_labels[fall] < 0)
                rc.pc_labels[fall] = tb_new_label(&rc.code);
            rc.is_target[fall] = 1;
        }
        pos += (uint32_t)sz;
    }

    rc.is_zero_bt = rjit_analyze_zero_bt8(&rc.zbt, entry, bc_len, cap_count, is_unicode,
                                          rc.is_target, rjit_cpu_has_byte_shuffle());
    if (rc.is_zero_bt)
        rjit_assign_zbt_slots_amd64(&rc.zbt, is_search);
    const int uses_rbp = (!rc.is_zero_bt || rc.zbt.uses_extra_reg0);
    const int uses_r15 = (!rc.is_zero_bt || rc.zbt.uses_extra_reg1);
    RJitStartInfo8 si = {0};
    RJitAnchorInfo8 ai = {0};
    RJitTeddyInfo8 ti = {0};
    int use_teddy = 0;
    int use_anchor = 0;
    int search_mandatory = 0;
    int is_win_la = 0;
    uint32_t la_cnt_h = 0u;
    uint32_t la_step_h = 0u;
    int simd_ready = 0;
    int use_simd_over_la = 0;
    int has_lookahead = 0;
    if (is_search) {
        rjit_extract_start_info8(&si, entry, bc_len, filter, is_unicode);
        rjit_extract_anchor8(&ai, entry, bc_len, is_unicode);
        rjit_extract_teddy8(&ti, entry, bc_len, is_unicode, rjit_cpu_has_byte_shuffle());
        use_teddy = ti.ok && (!ai.ok || (ai.min_off < ai.max_off && ti.min_len >= ai.len));
        use_anchor = (ai.ok && !use_teddy) || use_teddy;
        search_mandatory = si.mandatory;
        is_win_la = (lookahead != NULL && (lookahead[1] & RE_SEARCH_LOOKAHEAD_WINDOW) != 0);
        la_cnt_h = (!is_win_la && lookahead) ? RE_SEARCH_LOOKAHEAD_COUNT(lookahead) : 0u;
        la_step_h = (!is_win_la && lookahead) ? (uint32_t)(lookahead[3] - lookahead[2] + 1u) : 0u;
        simd_ready = search_mandatory &&
                     (si.cnt == 0 || si.single_ch >= 0 || si.pair_ci_ch >= 0 ||
                      si.simd_range_cnt > 0 || (si.nibble_ok && rjit_cpu_has_byte_shuffle()));
        use_simd_over_la =
            (!use_anchor && !is_win_la && lookahead != NULL && simd_ready && la_step_h <= 4u);
        has_lookahead = (!use_anchor && lookahead != NULL && !use_simd_over_la);
    }
#if defined(_WIN32)
    const uint32_t npushes = 6u + (uses_rbp ? 1u : 0u) + (uses_r15 ? 1u : 0u);
    /* Save only the Windows 64-bit non-volatile XMM6..XMM12 registers actually touched by this regex:
     * - ZBT and greedy/lazy/bounded quantifier SIMD scans touch at most XMM6..XMM12 (7 regs; XMM13..15 unused).
     * - Teddy / SIMD range / SSSE3 nibble search loops touch at most XMM6..XMM9 (4 regs).
     * - Plain literal/anchored/char/pair-ci regexes without quantifiers touch only XMM0..XMM5 (0 saves). */
    const uint32_t xmm_save_cnt =
        (rc.is_zero_bt || has_quant_op)
            ? 7u
            : ((is_search && (use_teddy || (!use_anchor && !has_lookahead && search_mandatory &&
                                            (si.simd_range_cnt > 0 ||
                                             (si.nibble_ok && rjit_cpu_has_byte_shuffle())))))
                   ? 4u
                   : 0u);
    const uint32_t xmm_save_bytes = xmm_save_cnt * 16u;
#else
    const uint32_t npushes = 4u + (uses_rbp ? 1u : 0u) + (uses_r15 ? 1u : 0u);
    const uint32_t xmm_save_bytes = 0u;
#endif
    const uint32_t base_sub = ((npushes & 1u) != 0u) ? 80u : 72u;
    const uint32_t zbt_stage_bytes =
        rc.is_zero_bt ? (((rc.zbt.stack_stage_cnt + 1u) & ~1u) * 8u) : 0u;
    const uint32_t xmm_save_off = base_sub + zbt_stage_bytes;
    const uint32_t frame_sub = xmm_save_off + xmm_save_bytes;

    TJitBuf *c = &rc.code;
    rc.ret_lbl = tb_new_label(c);
    rc.ret_0_lbl = tb_new_label(c);
    rc.no_match_lbl = (rc.is_zero_bt && !is_search) ? rc.ret_0_lbl : tb_new_label(c);
    rc.poll_timeout_lbl = tb_new_label(c);
    rc.grow_stack_lbl = rc.is_zero_bt ? -1 : tb_new_label(c);
    rc.save_cap_check_lbl = rc.is_zero_bt ? -1 : tb_new_label(c);
    rc.word_bm_lbl = -1;

    /* Prologue: SysV (RDI=s, RSI=capture, RDX=cptr, RCX=entry, R8=lookahead)
     * or Windows 64-bit (RCX=s, RDX=capture, R8=cptr, R9=entry, [entry_rsp+40]=lookahead) */
    x_arch_entry(c);
    if (uses_rbp)
        x_push(c, X_RBP);
#if defined(_WIN32)
    x_push(c, X_RDI);
    x_push(c, X_RSI);
#endif
    x_push(c, X_RBX);
    x_push(c, X_R12);
    x_push(c, X_R13);
    x_push(c, X_R14);
    if (uses_r15)
        x_push(c, X_R15);
    x_sub64_ri(c, X_RSP, (int32_t)frame_sub);
#if defined(_WIN32)
    for (uint32_t xr = 0; xr < xmm_save_cnt; xr++)
        x_movdqu_mr(c, X_RSP, (int32_t)(xmm_save_off + xr * 16u), (int)(6u + xr));
    x_mov_mr(c, X_RSP, 40, X_R9); /* [rsp + 40] = entry */
    x_mov_rm(c, X_RAX, X_RSP, (int32_t)(frame_sub + npushes * 8u + 40u));
    x_mov_mr(c, X_RSP, 64, X_RAX); /* [rsp + 64] = lookahead */
    x_mov_rr(c, X_RBX, X_RCX);     /* s */
    x_mov_rr(c, X_R12, X_RDX);     /* capture */
    x_mov_rr(c, X_R13, X_R8);      /* cptr */
#else
    x_mov_mr(c, X_RSP, 40, X_RCX); /* [rsp + 40] = entry */
    x_mov_mr(c, X_RSP, 64, X_R8);  /* [rsp + 64] = lookahead */
    x_mov_rr(c, X_RBX, X_RDI);     /* s */
    x_mov_rr(c, X_R12, X_RSI);     /* capture */
    x_mov_rr(c, X_R13, X_RDX);     /* cptr */
#endif
    x_mov_rm(c, X_R14, X_RBX, offsetof(REExecContext, cbuf_end));
    if (!rc.is_zero_bt) {
        x_mov_rm(c, X_R15, X_RBX, offsetof(REExecContext, stack_buf));
        x_mov_rr(c, X_RBP, X_R15);
        x_mov_mr(c, X_RSP, 0, X_R15); /* [rsp + 0] = stack_buf */
        x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, stack_size));
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_RAX, X_R15);
        x_mov_mr(c, X_RSP, 8, X_RAX); /* [rsp + 8] = stack_end */
    }
    x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, cbuf));
    x_mov_mr(c, X_RSP, 16, X_RAX); /* [rsp + 16] = cbuf */

    /* Integrated Outer Search Loop (RJIT v2 + 8-Bucket 16B/Cycle SIMD Nibble & Range Scanners) */
    int32_t search_scan_lbl = -1;
    if (is_search) {
        search_scan_lbl = tb_new_label(c);
        tb_bind(c, search_scan_lbl);
        if (use_teddy) {
            if (!rjit_emit_teddy8(&rc, &ti, &si, filter != NULL, search_scan_lbl))
                goto fail;
        } else if (ai.ok) {
            if (!rjit_emit_first_last_anchor8(&rc, &ai, &si, filter != NULL, search_scan_lbl))
                goto fail;
        } else if (has_lookahead && !is_win_la) {
            /* Z7: Pure-ASM YARR/Horspool Multi-Position Search Lookahead Scanner!
             * Advances `step = to - from + 1` bytes per cycle when `cptr[to]` misses union map! */
            uint32_t count = RE_SEARCH_LOOKAHEAD_COUNT(lookahead);
            uint32_t from = lookahead[2], to = lookahead[3];
            uint32_t step = to - from + 1;
            uint64_t ubm[4];
            rjit_expand_search_map8(ubm, lookahead + RE_SEARCH_LOOKAHEAD_HEADER);
            int32_t la_loop = tb_new_label(c), la_step = tb_new_label(c);
            int32_t la_adv1 = tb_new_label(c), la_matched = tb_new_label(c);
            /* R11 = last = cbuf_end - count; if cptr > last -> ret 0 */
            x_lea(c, X_R11, X_R14, -(int32_t)count);
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_A, rc.ret_0_lbl);

            tb_bind(c, la_loop);
            x_movzx8_rm(c, X_RAX, X_R13, (int32_t)to);
            if (!rjit_emit_test_bitmap8(&rc, ubm, la_step))
                goto fail;
            /* Union hit at cptr[to]: verify all positions 0..count-1 inline! */
            for (uint32_t pi = 0; pi < count; pi++) {
                uint64_t pbm[4];
                rjit_expand_search_map8(pbm, lookahead + RE_SEARCH_LOOKAHEAD_BASE +
                                                 pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                x_movzx8_rm(c, X_RAX, X_R13, (int32_t)pi);
                if (!rjit_emit_test_bitmap8(&rc, pbm, la_adv1))
                    goto fail;
            }
            x_jmp(c, la_matched);

            tb_bind(c, la_step);
            x_lea(c, X_RAX, X_R13, (int32_t)step);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, rc.ret_0_lbl);
            x_mov_rr(c, X_R13, X_RAX);
            x_jmp(c, la_loop);

            tb_bind(c, la_adv1);
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, la_loop);

            tb_bind(c, la_matched);
        } else if (has_lookahead) {
            /* Window lookahead fallback helper */
            int32_t la_hit = tb_new_label(c);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rm(c, X_RSI, X_RSP, 64);
            x_mov_rr(c, X_RDX, X_R13);
            x_lea(c, X_RCX, X_RSP, 56);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_scan_lookahead_helper);
            x_call_c_reg(c, X_RAX);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, la_hit);
            x_mov32_rm(c, X_RAX, X_RSP, 56);
            x_jmp(c, rc.ret_lbl);
            tb_bind(c, la_hit);
            x_mov_rr(c, X_R13, X_RAX);
        }
        if (!use_anchor && !has_lookahead && search_mandatory && si.cnt == 0) {
            x_jmp(c, rc.ret_0_lbl);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.single_ch >= 0) {
            /* Gear 1: Inline SSE2 4x16B (64-byte/iter) + 16B PCMPEQB + PMOVMSKB + BSF */
            int32_t vec64_loop = tb_new_label(c), vec16_check = tb_new_label(c);
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            uint32_t ch4 = (uint32_t)(uint8_t)si.single_ch * 0x01010101u;
            x_mov_ri32(c, X_RAX, (int32_t)ch4);
            x_movd_xr(c, 0, X_RAX);
            x_pshufd(c, 0, 0, 0);
            x_lea(c, X_RAX, X_R13, 64);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, vec16_check);
            tb_bind(c, vec64_loop);
            x_movdqu_rm(c, 1, X_R13, 0);
            x_pcmpeqb(c, 1, 0);
            x_movdqu_rm(c, 2, X_R13, 16);
            x_pcmpeqb(c, 2, 0);
            x_movdqu_rm(c, 3, X_R13, 32);
            x_pcmpeqb(c, 3, 0);
            x_movdqu_rm(c, 4, X_R13, 48);
            x_pcmpeqb(c, 4, 0);
            x_por(c, 1, 2);
            x_por(c, 3, 4);
            x_por(c, 1, 3);
            x_pmovmskb(c, X_RAX, 1);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_loop);
            x_add64_ri(c, X_R13, 64);
            x_lea(c, X_RAX, X_R13, 64);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec64_loop);
            tb_bind(c, vec16_check);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);
            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 1, X_R13, 0);
            x_pcmpeqb(c, 1, 0);
            x_pmovmskb(c, X_RAX, 1);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_hit);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);
            tb_bind(c, scalar_tail);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_cmp32_ri(c, X_RAX, si.single_ch);
            x_jcc(c, X_CC_E, scan_hit);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, scalar_tail);
            tb_bind(c, vec_hit);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            tb_bind(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.pair_ci_ch >= 0) {
            /* Gear 2: Inline SSE2 16-byte/cycle Case-Insensitive 2-Byte (POR 0x20 + PCMPEQB + PMOVMSKB + BSF) */
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            uint32_t ch4 = (uint32_t)(uint8_t)si.pair_ci_ch * 0x01010101u;
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);
            x_mov_ri32(c, X_RAX, (int32_t)ch4);
            x_movd_xr(c, 0, X_RAX);
            x_pshufd(c, 0, 0, 0);
            x_mov_ri32(c, X_RAX, 0x20202020);
            x_movd_xr(c, 2, X_RAX);
            x_pshufd(c, 2, 2, 0);
            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 1, X_R13, 0);
            x_por(c, 1, 2);
            x_pcmpeqb(c, 1, 0);
            x_pmovmskb(c, X_RAX, 1);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_hit);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);
            tb_bind(c, scalar_tail);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_or32_ri(c, X_RAX, 0x20);
            x_cmp32_ri(c, X_RAX, si.pair_ci_ch);
            x_jcc(c, X_CC_E, scan_hit);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, scalar_tail);
            tb_bind(c, vec_hit);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            tb_bind(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.simd_range_cnt > 0) {
            /* Gear 3: Inline SSE2 16-byte/cycle Unsigned 1..2 Byte-Range Vector Scanner:
             *   PSUBUSB(c -_u8 lo, hi - lo) == 0  <=>  lo <=_u8 c <=_u8 hi! */
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            const int need_fold =
                (si.simd_fold20[0] != 0) || (si.simd_range_cnt == 2 && si.simd_fold20[1] != 0);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);
            for (int k = 0; k < si.simd_range_cnt; k++) {
                uint32_t lo4 = (uint32_t)si.simd_lo[k] * 0x01010101u;
                uint32_t sp4 = (uint32_t)(uint8_t)(si.simd_hi[k] - si.simd_lo[k]) * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)lo4);
                x_movd_xr(c, k * 2, X_RAX);
                x_pshufd(c, k * 2, k * 2, 0);
                x_mov_ri32(c, X_RAX, (int32_t)sp4);
                x_movd_xr(c, k * 2 + 1, X_RAX);
                x_pshufd(c, k * 2 + 1, k * 2 + 1, 0);
            }
            if (need_fold) {
                x_mov_ri32(c, X_RAX, 0x20202020);
                x_movd_xr(c, 6, X_RAX);
                x_pshufd(c, 6, 6, 0);
            }
            x_pxor(c, 7, 7);

            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 4, X_R13, 0);
            if (si.simd_range_cnt == 1) {
                if (si.simd_fold20[0])
                    x_por(c, 4, 6);
                x_psubb(c, 4, 0);
                x_psubusb(c, 4, 1);
                x_pcmpeqb(c, 4, 7);
                x_pmovmskb(c, X_RAX, 4);
            } else {
                x_movdqa_rr(c, 5, 4);
                if (si.simd_fold20[0])
                    x_por(c, 5, 6);
                x_psubb(c, 5, 0);
                x_psubusb(c, 5, 1);
                x_pcmpeqb(c, 5, 7);
                if (si.simd_fold20[1])
                    x_por(c, 4, 6);
                x_psubb(c, 4, 2);
                x_psubusb(c, 4, 3);
                x_pcmpeqb(c, 4, 7);
                x_por(c, 5, 4);
                x_pmovmskb(c, X_RAX, 5);
            }
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_hit);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);

            tb_bind(c, scalar_tail);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            for (int k = 0; k < si.simd_range_cnt; k++) {
                x_mov32_rr(c, X_RDX, X_RAX);
                if (si.simd_fold20[k])
                    x_or32_ri(c, X_RDX, 0x20);
                if (si.simd_lo[k] != 0)
                    x_sub32_ri(c, X_RDX, (int32_t)si.simd_lo[k]);
                x_cmp32_ri(c, X_RDX, (int32_t)(si.simd_hi[k] - si.simd_lo[k]));
                x_jcc(c, X_CC_BE, scan_hit);
            }
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, scalar_tail);

            tb_bind(c, vec_hit);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            tb_bind(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.nibble_ok &&
                   rjit_cpu_has_byte_shuffle()) {
            /* Gear 4: Inline SSSE3 8-Bucket 8-bit Nibble Bitmask Vector Scanner (16 chars / 16B per cycle):
             *   M = PSHUFB(lut_lo, V & 0x0F) & PSHUFB(lut_hi, (V >> 4) & 0x0F)
             *   PCMPEQB(M, 0) + PMOVMSKB -> 0xFFFF on all-miss; XOR 0xFFFF + BSF -> exact 1B lane offset! */
            uint64_t nbm[4];
            memcpy(nbm, si.nibble_lut, 32);
            int32_t lut_lbl = rjit_intern_bitmap(&rc, nbm);
            if (lut_lbl < 0)
                goto fail;
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);

            x_lea_rip_label(c, X_R10, lut_lbl);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);

            x_movdqu_rm(c, 0, X_R10, 0);  /* XMM0 = lut_lo */
            x_movdqu_rm(c, 1, X_R10, 16); /* XMM1 = lut_hi */
            x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
            x_movd_xr(c, 2, X_RAX);
            x_pshufd(c, 2, 2, 0); /* XMM2 = 16x 0x0F */
            x_pxor(c, 3, 3);      /* XMM3 = 0 */
            int32_t vec_next = tb_new_label(c);
            if (si.hull_ok) {
                uint32_t hlo4 = (uint32_t)si.hull_lo * 0x01010101u;
                uint32_t hsp4 = (uint32_t)si.hull_span * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)hlo4);
                x_movd_xr(c, 7, X_RAX);
                x_pshufd(c, 7, 7, 0); /* XMM7 = hull_lo */
                x_mov_ri32(c, X_RAX, (int32_t)hsp4);
                x_movd_xr(c, 8, X_RAX);
                x_pshufd(c, 8, 8, 0); /* XMM8 = hull_span */
                if (si.hull_and7f) {
                    x_mov_ri32(c, X_RAX, 0x7F7F7F7F);
                    x_movd_xr(c, 9, X_RAX);
                    x_pshufd(c, 9, 9, 0); /* XMM9 = 0x7F */
                } else if (si.hull_or20) {
                    x_mov_ri32(c, X_RAX, 0x20202020);
                    x_movd_xr(c, 9, X_RAX);
                    x_pshufd(c, 9, 9, 0); /* XMM9 = 0x20 */
                }
            }

            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 4, X_R13, 0);
            if (si.hull_ok) {
                x_movdqa_rr(c, 5, 4);
                if (si.hull_and7f)
                    x_pand(c, 5, 9);
                else if (si.hull_or20)
                    x_por(c, 5, 9);
                x_psubb(c, 5, 7);
                x_psubusb(c, 5, 8);
                x_pcmpeqb(c, 5, 3);
                x_pmovmskb(c, X_RAX, 5);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, vec_next);
            }
            x_movdqa_rr(c, 5, 4);
            x_psrlw_ri(c, 5, 4);
            x_pand(c, 4, 2);
            x_pand(c, 5, 2);
            x_movdqa_rr(c, 6, 0);
            x_pshufb(c, 6, 4);
            x_movdqa_rr(c, 4, 1);
            x_pshufb(c, 4, 5);
            x_pand(c, 6, 4);
            x_pcmpeqb(c, 6, 3);
            x_pmovmskb(c, X_RAX, 6);
            x_cmp32_ri(c, X_RAX, 0xFFFF);
            x_jcc(c, X_CC_NE, vec_hit);
            tb_bind(c, vec_next);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);

            tb_bind(c, scalar_tail);
            if (si.nibble_exact) {
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, rc.ret_0_lbl);
                x_movzx8_rm(c, X_RAX, X_R13, 0);
                x_mov32_rr(c, X_RCX, X_RAX);
                x_and32_ri(c, X_RCX, 15);
                x_movzx8_rm_idx(c, X_RDX, X_R10, X_RCX, 0, 0);
                x_shr32_ri(c, X_RAX, 4);
                x_movzx8_rm_idx(c, X_RAX, X_R10, X_RAX, 0, 16);
                x_test32_rr(c, X_RDX, X_RAX);
                x_jcc(c, X_CC_NE, scan_hit);
                x_add64_ri(c, X_R13, 1);
                x_jmp(c, scalar_tail);
            } else {
                int32_t tail_next = tb_new_label(c);
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, rc.ret_0_lbl);
                x_movzx8_rm(c, X_RAX, X_R13, 0);
                if (!rjit_emit_test_bitmap8(&rc, si.bm, tail_next))
                    goto fail;
                x_jmp(c, scan_hit);
                tb_bind(c, tail_next);
                x_add64_ri(c, X_R13, 1);
                x_jmp(c, scalar_tail);
            }

            tb_bind(c, vec_hit);
            x_xor32_ri(c, X_RAX, 0xFFFF);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            if (!si.nibble_exact) {
                int32_t fp_retry = tb_new_label(c);
                x_movzx8_rm(c, X_RAX, X_R13, 0);
                if (!rjit_emit_test_bitmap8(&rc, si.bm, fp_retry))
                    goto fail;
                x_jmp(c, scan_hit);
                tb_bind(c, fp_retry);
                x_add64_ri(c, X_R13, 1);
                x_jmp(c, search_scan_lbl);
            }
            tb_bind(c, scan_hit);
        } else if (has_lookahead && filter) {
            int32_t flt_ok = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, flt_ok);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            int32_t flt_miss = tb_new_label(c);
            if (!rjit_emit_test_bitmap8(&rc, si.bm, flt_miss))
                goto fail;
            x_jmp(c, flt_ok);
            tb_bind(c, flt_miss);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
            tb_bind(c, flt_ok);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.cnt < 256) {
            /* High-density / non-SSSE3 fallback -> tight native bitmap scan loop */
            int32_t sc_hit = tb_new_label(c), sc_next = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(&rc, si.bm, sc_next))
                goto fail;
            x_jmp(c, sc_hit);
            tb_bind(c, sc_next);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
            tb_bind(c, sc_hit);
        }
        if (use_simd_over_la && si.cnt > 0 && la_cnt_h > 1u) {
            int32_t la_ok = tb_new_label(c), la_miss = tb_new_label(c);
            x_lea(c, X_RAX, X_R13, (int32_t)la_cnt_h);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, rc.ret_0_lbl);
            for (uint32_t pi = 1u; pi < la_cnt_h; pi++) {
                uint64_t pbm[4];
                rjit_expand_search_map8(pbm, lookahead + RE_SEARCH_LOOKAHEAD_BASE +
                                                 pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                x_movzx8_rm(c, X_RAX, X_R13, (int32_t)pi);
                if (!rjit_emit_test_bitmap8(&rc, pbm, la_miss))
                    goto fail;
            }
            x_jmp(c, la_ok);
            tb_bind(c, la_miss);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
            tb_bind(c, la_ok);
        }
        if (rc.is_zero_bt)
            rjit_emit_zbt_cand_init_amd64(&rc, 1);
        else
            x_mov_mr(c, X_RSP, 48, X_R13); /* [rsp + 48] = saved_search_cptr */
    } else if (rc.is_zero_bt) {
        rjit_emit_zbt_cand_init_amd64(&rc, 0);
    }

    const int32_t zbt_outer_no_match_lbl = rc.no_match_lbl;
    int32_t zbt_neg_la_fail_lbl = -1;

    /* Main single-pass compilation loop */
    for (uint32_t pos = 0; pos < bc_len;) {
        if (rc.pc_labels[pos] >= 0)
            tb_bind(c, rc.pc_labels[pos]);

        int op = entry[pos];
        int sz = rjit_opcode_len(entry, pos, bc_len);

        /* Multi-char REOP_char literal fusion (2..4 consecutive ASCII/8-bit chars!) */
        if (op == REOP_char) {
            uint32_t ch0 = get_u16(entry + pos + 1);
            if (ch0 >= 256) {
                x_jmp(c, rc.no_match_lbl);
                pos += (uint32_t)sz;
                continue;
            }
            uint8_t lit[4];
            lit[0] = (uint8_t)ch0;
            uint32_t lit_len = 1;
            uint32_t scan = pos + 3;
            while (lit_len < 4 && scan + 3 <= bc_len && !rc.is_target[scan] &&
                   entry[scan] == REOP_char) {
                uint32_t chn = get_u16(entry + scan + 1);
                if (chn >= 256)
                    break;
                lit[lit_len++] = (uint8_t)chn;
                scan += 3;
            }
            if (lit_len == 4) {
                uint32_t imm32;
                memcpy(&imm32, lit, 4);
                x_lea(c, X_RAX, X_R13, 4);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, rc.no_match_lbl);
                x_cmp32_mi(c, X_R13, 0, (int32_t)imm32);
                x_jcc(c, X_CC_NE, rc.no_match_lbl);
                x_add64_ri(c, X_R13, 4);
                pos = scan;
                continue;
            }
            if (lit_len >= 2) {
                uint16_t imm16;
                memcpy(&imm16, lit, 2);
                x_lea(c, X_RAX, X_R13, (int32_t)lit_len);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, rc.no_match_lbl);
                x_movzx16_rm(c, X_RAX, X_R13, 0);
                x_cmp32_ri(c, X_RAX, (int32_t)imm16);
                x_jcc(c, X_CC_NE, rc.no_match_lbl);
                if (lit_len == 3) {
                    x_movzx8_rm(c, X_RAX, X_R13, 2);
                    x_cmp32_ri(c, X_RAX, (int32_t)lit[2]);
                    x_jcc(c, X_CC_NE, rc.no_match_lbl);
                }
                x_add64_ri(c, X_R13, (int32_t)lit_len);
                pos = scan;
                continue;
            }
            /* Single byte REOP_char */
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.no_match_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_cmp32_ri(c, X_RAX, (int32_t)ch0);
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            x_add64_ri(c, X_R13, 1);
            pos += (uint32_t)sz;
            continue;
        }

        switch (op) {
        case REOP_literal_hint:
            break;

        case REOP_search_lookahead: {
            const uint8_t *slm = entry + pos;
            if (!(slm[1] & RE_SEARCH_LOOKAHEAD_WINDOW)) {
                uint32_t count = RE_SEARCH_LOOKAHEAD_COUNT(slm);
                x_lea(c, X_RAX, X_R13, (int32_t)count);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, rc.no_match_lbl);
                for (uint32_t pi = 0; pi < count; pi++) {
                    uint64_t pbm[4];
                    rjit_expand_search_map8(pbm, slm + RE_SEARCH_LOOKAHEAD_BASE +
                                                     pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                    x_movzx8_rm(c, X_RAX, X_R13, (int32_t)pi);
                    if (!rjit_emit_test_bitmap8(&rc, pbm, rc.no_match_lbl))
                        goto fail;
                }
                break;
            }
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rm(c, X_RSI, X_RSP, 40);
            if (pos != 0)
                x_add64_ri(c, X_RSI, (int32_t)pos);
            x_mov_rr(c, X_RDX, X_R13);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_search_lookahead_helper);
            x_call_c_reg(c, X_RAX);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_S, rc.ret_lbl);
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            break;
        }

        case REOP_match:
            if (rc.is_zero_bt)
                rjit_emit_zbt_commit_amd64(&rc);
            x_mov_ri32(c, X_RAX, 1);
            x_jmp(c, rc.ret_lbl);
            break;

        case REOP_char_i:
        case REOP_char32:
        case REOP_char32_i:
        case REOP_dot:
        case REOP_space:
        case REOP_not_space:
        case REOP_range:
        case REOP_range_i:
        case REOP_range32:
        case REOP_range32_i: {
            uint64_t bm[4];
            rjit_build_bitmap8(bm, entry, pos, op, is_unicode);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.no_match_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_add64_ri(c, X_R13, 1);
            if (!rjit_emit_test_bitmap8(&rc, bm, rc.no_match_lbl))
                goto fail;
            break;
        }

        case REOP_any:
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.no_match_lbl);
            x_add64_ri(c, X_R13, 1);
            break;

        case REOP_prev:
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            x_sub64_ri(c, X_R13, 1);
            break;

        case REOP_line_start:
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            break;

        case REOP_line_start_m: {
            int32_t ok_lbl = tb_new_label(c);
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_E, ok_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, -1);
            x_cmp32_ri(c, X_RAX, '\n');
            x_jcc(c, X_CC_E, ok_lbl);
            x_cmp32_ri(c, X_RAX, '\r');
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            tb_bind(c, ok_lbl);
            break;
        }

        case REOP_line_end:
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            break;

        case REOP_line_end_m: {
            int32_t ok_lbl = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_E, ok_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_cmp32_ri(c, X_RAX, '\n');
            x_jcc(c, X_CC_E, ok_lbl);
            x_cmp32_ri(c, X_RAX, '\r');
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            tb_bind(c, ok_lbl);
            break;
        }

        case REOP_word_boundary:
        case REOP_word_boundary_i:
        case REOP_not_word_boundary:
        case REOP_not_word_boundary_i: {
            int is_boundary = (op == REOP_word_boundary || op == REOP_word_boundary_i);
            if (rc.word_bm_lbl < 0) {
                uint64_t wbm[4] = {0, 0, 0, 0};
                for (uint32_t ch = 0; ch < 256; ch++)
                    if (lre_is_word_byte(ch))
                        wbm[ch >> 6] |= (1ULL << (ch & 63));
                rc.word_bm_lbl = rjit_intern_bitmap(&rc, wbm);
                if (rc.word_bm_lbl < 0)
                    goto fail;
            }
            int32_t prev_done = tb_new_label(c), cur_done = tb_new_label(c);
            /* R8d = v1 (prev is word) */
            x_xor32_rr(c, X_R8, X_R8);
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_E, prev_done);
            x_movzx8_rm(c, X_RAX, X_R13, -1);
            x_lea_rip_label(c, X_RDX, rc.word_bm_lbl);
            x_bt32_mr(c, X_RDX, X_RAX);
            x_setcc(c, X_CC_B, X_R8); /* SETC */
            tb_bind(c, prev_done);
            /* R9d = v2 (cur is word) */
            x_xor32_rr(c, X_R9, X_R9);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, cur_done);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_lea_rip_label(c, X_RDX, rc.word_bm_lbl);
            x_bt32_mr(c, X_RDX, X_RAX);
            x_setcc(c, X_CC_B, X_R9); /* SETC */
            tb_bind(c, cur_done);
            x_xor32_rr(c, X_R8, X_R9);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, is_boundary ? X_CC_E : X_CC_NE, rc.no_match_lbl);
            break;
        }

        case REOP_goto: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            if ((uint32_t)tgt <= pos) {
                x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
                int32_t no_poll = tb_new_label(c);
                x_jcc(c, X_CC_G, no_poll);
                x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
                x_jmp(c, rc.poll_timeout_lbl);
                tb_bind(c, no_poll);
            }
            x_jmp(c, rc.pc_labels[tgt]);
            break;
        }

        case REOP_split_goto_first:
        case REOP_split_next_first: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            /* 16B/Cycle SIMD Single-Atom Greedy Quantifier (X+, X*, and X{0,n}) */
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc,
                                           &q_exit_pc, &q_min, &q_max)) {
                if (!rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                             is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc, &q_exit_pc,
                                         &q_min, &q_max)) {
                int lq_handled = 0;
                if (!rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                           is_unicode, q_min, q_max, q_exit_pc, &lq_handled))
                    goto fail;
                if (lq_handled) {
                    pos = q_exit_pc;
                    continue;
                }
            }
            if (rjit_match_auto_poss_opt8(entry, bc_len, pos, op, tgt, fall, is_unicode, &q_atom_pc,
                                          &q_exit_pc)) {
                int32_t skip_opt = tb_new_label(c);
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, skip_opt);
                if (entry[q_atom_pc] != REOP_any) {
                    uint64_t obm[4];
                    rjit_build_bitmap8(obm, entry, q_atom_pc, entry[q_atom_pc], is_unicode);
                    x_movzx8_rm(c, X_RAX, X_R13, 0);
                    if (!rjit_emit_test_bitmap8(&rc, obm, skip_opt))
                        goto fail;
                }
                x_add64_ri(c, X_R13, 1);
                tb_bind(c, skip_opt);
                pos = q_exit_pc;
                continue;
            }
            {
                RJitLitDiamond8 di;
                if (rjit_match_lit_diamond8(&di, entry, bc_len, pos, op, is_unicode)) {
                    rjit_emit_lit_diamond8_amd64(&rc, &di);
                    pos = di.join_pc;
                    continue;
                }
            }
            /* Forward literal peek: skip split push when next char cannot match the first-tried literal */
            if ((uint32_t)tgt > pos) {
                uint32_t probe = (op == REOP_split_next_first) ? fall : (uint32_t)tgt;
                if (probe + 2 < bc_len && entry[probe] == REOP_save_start)
                    probe += 2;
                if (probe + 3 <= bc_len && entry[probe] == REOP_char) {
                    uint32_t pch = get_u16(entry + probe + 1);
                    if (pch < 256) {
                        int32_t do_split = tb_new_label(c);
                        x_cmp64_rr(c, X_R13, X_R14);
                        x_jcc(c, X_CC_AE, do_split);
                        x_movzx8_rm(c, X_RAX, X_R13, 0);
                        x_cmp32_ri(c, X_RAX, (int32_t)pch);
                        x_jcc(c, X_CC_E, do_split);
                        /* First branch guaranteed to fail on *cptr -> jump straight to second branch! */
                        if (op == REOP_split_next_first)
                            x_jmp(c, rc.pc_labels[tgt]);
                        else
                            x_jmp(c, rc.pc_labels[fall]);
                        tb_bind(c, do_split);
                    }
                }
            }
            int32_t retry_lbl =
                (op == REOP_split_goto_first) ? rc.pc_labels[fall] : rc.pc_labels[tgt];
            rjit_emit_push_split(&rc, retry_lbl);
            if (op == REOP_split_goto_first)
                x_jmp(c, rc.pc_labels[tgt]);
            break;
        }

        case REOP_split_guard_goto_first:
        case REOP_split_guard_next_first: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc,
                                           &q_exit_pc, &q_min, &q_max)) {
                if (!rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                             is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc, &q_exit_pc,
                                         &q_min, &q_max)) {
                int lq_handled = 0;
                if (!rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                           is_unicode, q_min, q_max, q_exit_pc, &lq_handled))
                    goto fail;
                if (lq_handled) {
                    pos = q_exit_pc;
                    continue;
                }
            }
            if (rjit_match_auto_poss_opt8(entry, bc_len, pos, op, tgt, fall, is_unicode, &q_atom_pc,
                                          &q_exit_pc)) {
                int32_t skip_opt = tb_new_label(c);
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, skip_opt);
                if (entry[q_atom_pc] != REOP_any) {
                    uint64_t obm[4];
                    rjit_build_bitmap8(obm, entry, q_atom_pc, entry[q_atom_pc], is_unicode);
                    x_movzx8_rm(c, X_RAX, X_R13, 0);
                    if (!rjit_emit_test_bitmap8(&rc, obm, skip_opt))
                        goto fail;
                }
                x_add64_ri(c, X_R13, 1);
                tb_bind(c, skip_opt);
                pos = q_exit_pc;
                continue;
            }
            {
                RJitLitDiamond8 di;
                if (rjit_match_lit_diamond8(&di, entry, bc_len, pos, op, is_unicode)) {
                    rjit_emit_lit_diamond8_amd64(&rc, &di);
                    pos = di.join_pc;
                    continue;
                }
            }
            uint32_t retry_pc = (op == REOP_split_guard_goto_first) ? fall : (uint32_t)tgt;
            int32_t retry_lbl = rc.pc_labels[retry_pc];
            int atom_op = entry[retry_pc];
            uint64_t bm[4];
            rjit_build_bitmap8(bm, entry, retry_pc, atom_op, is_unicode);
            int32_t skip_push = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, skip_push);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(&rc, bm, skip_push))
                goto fail;
            rjit_emit_push_split(&rc, retry_lbl);
            if (op == REOP_split_guard_goto_first) {
                x_jmp(c, rc.pc_labels[tgt]);
                tb_bind(c, skip_push);
                x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
                x_jcc(c, X_CC_G, rc.pc_labels[tgt]);
                x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
                x_jmp(c, rc.poll_timeout_lbl);
            } else {
                int32_t done_sg = tb_new_label(c);
                x_jmp(c, done_sg);
                tb_bind(c, skip_push);
                x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
                x_jcc(c, X_CC_G, done_sg);
                x_lea_rip_label(c, X_RCX, done_sg);
                x_jmp(c, rc.poll_timeout_lbl);
                tb_bind(c, done_sg);
            }
            break;
        }

        case REOP_save_start:
        case REOP_save_end: {
            uint32_t idx = 2u * entry[pos + 1] + (uint32_t)(op - REOP_save_start);
            if (rc.is_zero_bt)
                rjit_emit_zbt_save_amd64(&rc, idx);
            else
                rjit_emit_save_capture(&rc, idx, X_R13, 0);
            break;
        }

        case REOP_save_reset: {
            uint32_t v1 = entry[pos + 1], v2 = entry[pos + 2];
            if (rc.is_zero_bt) {
                rjit_emit_zbt_reset_amd64(&rc, v1, v2);
            } else {
                for (uint32_t v = v1; v <= v2; v++) {
                    rjit_emit_save_capture(&rc, 2u * v, 0, 1);
                    rjit_emit_save_capture(&rc, 2u * v + 1u, 0, 1);
                }
            }
            break;
        }

        case REOP_set_i32: {
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_bounded_set_bc(entry, bc_len, pos, &q_atom_pc, &q_exit_pc, &q_min,
                                          &q_max)) {
                if (!rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                             is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_set_bc(entry, bc_len, pos, &q_atom_pc, &q_exit_pc, &q_min,
                                       &q_max)) {
                int lq_handled = 0;
                if (!rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                           is_unicode, q_min, q_max, q_exit_pc, &lq_handled))
                    goto fail;
                if (lq_handled) {
                    pos = q_exit_pc;
                    continue;
                }
            }
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            uint32_t val = get_u32(entry + pos + 2);
            x_mov_ri64(c, X_R8, (uint64_t)val);
            if (rc.is_zero_bt)
                x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_R8);
            else
                rjit_emit_save_capture_check(&rc, idx, X_R8);
            break;
        }

        case REOP_loop: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            int32_t tgt = rjit_branch_target(entry, pos, op);
            x_mov_rm(c, X_R8, X_R12, (int32_t)(idx * 8));
            x_sub64_ri(c, X_R8, 1);
            if (rc.is_zero_bt)
                x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_R8);
            else
                rjit_emit_save_capture_check(&rc, idx, X_R8);
            x_test64_rr(c, X_R8, X_R8);
            int32_t loop_done = tb_new_label(c);
            x_jcc(c, X_CC_E, loop_done);
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, rc.pc_labels[tgt]);
            x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
            x_jmp(c, rc.poll_timeout_lbl);
            tb_bind(c, loop_done);
            break;
        }

        case REOP_loop_split_goto_first:
        case REOP_loop_split_next_first:
        case REOP_loop_check_adv_split_goto_first:
        case REOP_loop_check_adv_split_next_first: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            uint32_t limit = get_u32(entry + pos + 2);
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            int is_chk = (op == REOP_loop_check_adv_split_goto_first ||
                          op == REOP_loop_check_adv_split_next_first);
            int is_next =
                (op == REOP_loop_split_next_first || op == REOP_loop_check_adv_split_next_first);
            int32_t le_limit = tb_new_label(c), done_lbl = tb_new_label(c);
            x_mov_rm(c, X_R8, X_R12, (int32_t)(idx * 8));
            x_sub64_ri(c, X_R8, 1);
            rjit_emit_save_capture_check(&rc, idx, X_R8);
            x_cmp32_ri(c, X_R8, (int32_t)limit);
            x_jcc(c, X_CC_BE, le_limit);
            /* val2 > limit -> normal loop */
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, rc.pc_labels[tgt]);
            x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
            x_jmp(c, rc.poll_timeout_lbl);

            tb_bind(c, le_limit);
            if (is_chk) {
                int32_t adv_ok = tb_new_label(c);
                x_cmp32_ri(c, X_R8, (int32_t)limit);
                x_jcc(c, X_CC_E, adv_ok);
                x_cmp64_rm(c, X_R13, X_R12, (int32_t)((idx + 1) * 8));
                x_jcc(c, X_CC_E, rc.no_match_lbl);
                tb_bind(c, adv_ok);
            }
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_E, done_lbl);
            rjit_emit_push_split(&rc, is_next ? rc.pc_labels[tgt] : rc.pc_labels[fall]);
            if (!is_next)
                x_jmp(c, rc.pc_labels[tgt]);
            tb_bind(c, done_lbl);
            break;
        }

        case REOP_set_char_pos: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            if (rc.is_zero_bt)
                x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_R13);
            else
                rjit_emit_save_capture_check(&rc, idx, X_R13);
            break;
        }

        case REOP_lookahead:
        case REOP_negative_lookahead: {
            if (rc.is_zero_bt) {
                x_mov_mr(c, X_RSP, 32, X_R13);
                if (op == REOP_negative_lookahead) {
                    zbt_neg_la_fail_lbl = tb_new_label(c);
                    rc.no_match_lbl = zbt_neg_la_fail_lbl;
                }
                break;
            }
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint64_t type =
                (op == REOP_lookahead) ? RE_EXEC_STATE_LOOKAHEAD : RE_EXEC_STATE_NEGATIVE_LOOKAHEAD;
            rjit_emit_check_stack(&rc, 3);
            x_lea_rip_label(c, X_RAX, rc.pc_labels[tgt]);
            x_mov_mr(c, X_R15, 0, X_RAX);
            x_mov_mr(c, X_R15, 8, X_R13);
            x_mov_rr(c, X_RAX, X_RBP);
            x_mov_rm(c, X_RDX, X_RSP, 0);
            x_sub64_rr(c, X_RAX, X_RDX);
            x_mov_ri64(c, X_RDX, type << RJIT_BP_TYPE_SHIFT);
            x_or64_rr(c, X_RAX, X_RDX);
            x_mov_mr(c, X_R15, 16, X_RAX);
            x_add64_ri(c, X_R15, 24);
            x_mov_rr(c, X_RBP, X_R15);
            break;
        }

        case REOP_lookahead_match: {
            if (rc.is_zero_bt) {
                x_mov_rm(c, X_R13, X_RSP, 32);
                break;
            }
            x_mov_mr(c, X_RSP, 24, X_R15);
            x_mov_mr(c, X_RSP, 32, X_RBP);
            x_mov_mr(c, X_RSP, 56, X_R13);
            x_mov_rr(c, X_RDI, X_RBX);
            x_lea(c, X_RSI, X_RSP, 24);
            x_lea(c, X_RDX, X_RSP, 32);
            x_lea(c, X_RCX, X_RSP, 56);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_lookahead_match_helper);
            x_call_c_reg(c, X_RAX);
            x_mov_rm(c, X_R15, X_RSP, 24);
            x_mov_rm(c, X_RBP, X_RSP, 32);
            x_mov_rm(c, X_R13, X_RSP, 56);
            x_jmp_reg(c, X_RAX);
            break;
        }

        case REOP_negative_lookahead_match: {
            if (rc.is_zero_bt) {
                rc.no_match_lbl = zbt_outer_no_match_lbl;
                x_jmp(c, zbt_outer_no_match_lbl);
                tb_bind(c, zbt_neg_la_fail_lbl);
                zbt_neg_la_fail_lbl = -1;
                x_mov_rm(c, X_R13, X_RSP, 32);
                break;
            }
            x_mov_mr(c, X_RSP, 24, X_R15);
            x_mov_mr(c, X_RSP, 32, X_RBP);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rr(c, X_RSI, X_R12);
            x_lea(c, X_RDX, X_RSP, 24);
            x_lea(c, X_RCX, X_RSP, 32);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_neg_lookahead_match_helper);
            x_call_c_reg(c, X_RAX);
            x_mov_rm(c, X_R15, X_RSP, 24);
            x_mov_rm(c, X_RBP, X_RSP, 32);
            x_jmp(c, rc.no_match_lbl);
            break;
        }

        case REOP_back_reference:
        case REOP_back_reference_i: {
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rr(c, X_RSI, X_R12);
            x_mov_rr(c, X_RDX, X_R13);
            x_mov_rm(c, X_RCX, X_RSP, 40);
            if (pos != 0)
                x_add64_ri(c, X_RCX, (int32_t)pos);
            x_mov_ri32(c, X_R8, (op == REOP_back_reference_i) ? 1 : 0);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_backref8_helper);
            x_call_c_reg(c, X_RAX);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            x_mov_rr(c, X_R13, X_RAX);
            break;
        }

        case REOP_check_advance: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            x_cmp64_rm(c, X_R13, X_R12, (int32_t)(idx * 8));
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            break;
        }

        default:
            goto fail;
        }
        pos += (uint32_t)sz;
    }

    /* Shared Backtrack / Zero-Backtrack Next-Candidate Handler (no_match_lbl) */
    if (rc.is_zero_bt) {
        if (is_search) {
            tb_bind(c, rc.no_match_lbl);
            x_mov_rr(c, X_R13, X_R15); /* saved_search_cptr directly from GPR R15 */
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_add64_ri(c, X_R13, 1);
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, search_scan_lbl);
            x_lea_rip_label(c, X_RCX, search_scan_lbl);
            x_jmp(c, rc.poll_timeout_lbl);
        }
    } else {
        tb_bind(c, rc.no_match_lbl);
        int32_t undo_loop = tb_new_label(c), pop_state = tb_new_label(c);
        int32_t at_root = tb_new_label(c);
        tb_bind(c, undo_loop);
        x_cmp64_rr(c, X_R15, X_RBP);
        x_jcc(c, X_CC_BE, pop_state);
        x_sub64_ri(c, X_R15, 16);
        x_mov32_rm(c, X_RAX, X_R15, 0);
        x_mov_rm(c, X_RDX, X_R15, 8);
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_RAX, X_R12);
        x_mov_mr(c, X_RAX, 0, X_RDX);
        x_jmp(c, undo_loop);

        tb_bind(c, pop_state);
        x_cmp64_rm(c, X_RBP, X_RSP, 0); /* bp == stack_buf? */
        x_jcc(c, X_CC_E, is_search ? at_root : rc.ret_0_lbl);
        x_sub64_ri(c, X_R15, 24);
        x_mov_rm(c, X_RCX, X_R15, 0);  /* native retry address */
        x_mov_rm(c, X_R13, X_R15, 8);  /* cptr */
        x_mov_rm(c, X_RAX, X_R15, 16); /* bp_word: low 61 bits = byte_off, high 3 bits = type */
        x_mov_rr(c, X_RDX, X_RAX);
        x_shr64_ri(c, X_RDX, RJIT_BP_TYPE_SHIFT);
        x_shl64_ri(c, X_RAX, 3);
        x_shr64_ri(c, X_RAX, 3);
        x_mov_rm(c, X_RBP, X_RSP, 0);
        x_add64_rr(c, X_RBP, X_RAX);
        x_cmp32_ri(c, X_RDX, RE_EXEC_STATE_LOOKAHEAD);
        x_jcc(c, X_CC_E, rc.no_match_lbl);
        x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
        x_jcc(c, X_CC_LE, rc.poll_timeout_lbl);
        x_jmp_reg(c, X_RCX);

        if (is_search) {
            tb_bind(c, at_root);
            x_mov_rm(c, X_R13, X_RSP, 48); /* saved_search_cptr */
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_add64_ri(c, X_R13, 1);
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, search_scan_lbl);
            x_lea_rip_label(c, X_RCX, search_scan_lbl);
            x_jmp(c, rc.poll_timeout_lbl);
        }
    }

    /* Shared Timeout Poll Cold Stub (input: RCX = resume native target) */
    tb_bind(c, rc.poll_timeout_lbl);
    x_mov_mr(c, X_RSP, 24, X_RCX);
    x_mov_rr(c, X_RDI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_poll_timeout_helper);
    x_call_c_reg(c, X_RAX);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, rc.ret_lbl);
    x_mov_rm(c, X_RCX, X_RSP, 24);
    x_jmp_reg(c, X_RCX);

    if (!rc.is_zero_bt) {
        /* Shared Stack Realloc Cold Stub (input: RSI = need_elems, RCX = resume native target) */
        tb_bind(c, rc.grow_stack_lbl);
        x_mov_mr(c, X_RSP, 24, X_RCX);
        x_mov_mr(c, X_RSP, 0, X_R15); /* temp slot for &sp */
        x_mov_mr(c, X_RSP, 8, X_RBP); /* temp slot for &bp */
        x_mov_rr(c, X_RCX, X_RSI);    /* arg4: need_elems */
        x_mov_rr(c, X_RDI, X_RBX);    /* arg1: s */
        x_lea(c, X_RSI, X_RSP, 0);    /* arg2: &sp */
        x_lea(c, X_RDX, X_RSP, 8);    /* arg3: &bp */
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_grow_stack);
        x_call_c_reg(c, X_RAX);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, rc.ret_lbl);
        x_mov_rm(c, X_R15, X_RSP, 0);
        x_mov_rm(c, X_RBP, X_RSP, 8);
        x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, stack_buf));
        x_mov_mr(c, X_RSP, 0, X_RAX);
        x_mov_rm(c, X_RDX, X_RBX, offsetof(REExecContext, stack_size));
        x_shl64_ri(c, X_RDX, 3);
        x_add64_rr(c, X_RDX, X_RAX);
        x_mov_mr(c, X_RSP, 8, X_RDX);
        x_mov_rm(c, X_RCX, X_RSP, 24);
        x_jmp_reg(c, X_RCX);

        /* Shared SAVE_CAPTURE_CHECK Subroutine (R9d = idx, R8 = new_val, RCX = resume target) */
        tb_bind(c, rc.save_cap_check_lbl);
        {
            int32_t scan_loop = tb_new_label(c), do_push = tb_new_label(c),
                    write_val = tb_new_label(c);
            int32_t push_ok = tb_new_label(c);
            x_mov_rr(c, X_R10, X_R15); /* sp1 = sp */
            tb_bind(c, scan_loop);
            x_cmp64_rr(c, X_R10, X_RBP);
            x_jcc(c, X_CC_BE, do_push);
            x_sub64_ri(c, X_R10, 16);
            x_mov32_rm(c, X_RAX, X_R10, 0);
            x_cmp32_rr(c, X_RAX, X_R9);
            x_jcc(c, X_CC_E, write_val);
            x_jmp(c, scan_loop);

            tb_bind(c, do_push);
            x_lea(c, X_RAX, X_R15, 16);
            x_cmp64_rm(c, X_RAX, X_RSP, 8);
            x_jcc(c, X_CC_BE, push_ok);
            /* Need grow_stack: preserve R8, R9, RCX across grow_stack */
            x_mov_mr(c, X_RSP, 32, X_RCX);
            x_mov_rr(c, X_R11, X_R8);
            x_mov_rr(c, X_R10, X_R9);
            x_mov_mr(c, X_RSP, 0, X_R15);
            x_mov_mr(c, X_RSP, 8, X_RBP);
            x_mov_rr(c, X_RDI, X_RBX);
            x_lea(c, X_RSI, X_RSP, 0);
            x_lea(c, X_RDX, X_RSP, 8);
            x_mov_ri32(c, X_RCX, 2);
            /* Save R8/R9 on C stack across call */
            x_push(c, X_R8);
            x_push(c, X_R9);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_grow_stack);
            x_call_c_reg(c, X_RAX);
            x_pop(c, X_R9);
            x_pop(c, X_R8);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, rc.ret_lbl);
            x_mov_rm(c, X_R15, X_RSP, 0);
            x_mov_rm(c, X_RBP, X_RSP, 8);
            x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, stack_buf));
            x_mov_mr(c, X_RSP, 0, X_RAX);
            x_mov_rm(c, X_RDX, X_RBX, offsetof(REExecContext, stack_size));
            x_shl64_ri(c, X_RDX, 3);
            x_add64_rr(c, X_RDX, X_RAX);
            x_mov_mr(c, X_RSP, 8, X_RDX);
            x_mov_rm(c, X_RCX, X_RSP, 32);

            tb_bind(c, push_ok);
            x_mov32_rr(c, X_RAX, X_R9);
            x_mov_mr(c, X_R15, 0, X_RAX);
            x_shl64_ri(c, X_RAX, 3);
            x_add64_rr(c, X_RAX, X_R12);
            x_mov_rm(c, X_RDX, X_RAX, 0);
            x_mov_mr(c, X_R15, 8, X_RDX);
            x_add64_ri(c, X_R15, 16);

            tb_bind(c, write_val);
            x_mov32_rr(c, X_RAX, X_R9);
            x_shl64_ri(c, X_RAX, 3);
            x_add64_rr(c, X_RAX, X_R12);
            x_mov_mr(c, X_RAX, 0, X_R8);
            x_jmp_reg(c, X_RCX);
        }
    } /* !rc.is_zero_bt */

    /* Return 0 & Epilogue */
    tb_bind(c, rc.ret_0_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    tb_bind(c, rc.ret_lbl);
#if defined(_WIN32)
    for (uint32_t xr = 0; xr < xmm_save_cnt; xr++)
        x_movdqu_rm(c, (int)(6u + xr), X_RSP, (int32_t)(xmm_save_off + xr * 16u));
#endif
    x_add64_ri(c, X_RSP, (int32_t)frame_sub);
    if (uses_r15)
        x_pop(c, X_R15);
    x_pop(c, X_R14);
    x_pop(c, X_R13);
    x_pop(c, X_R12);
    x_pop(c, X_RBX);
#if defined(_WIN32)
    x_pop(c, X_RSI);
    x_pop(c, X_RDI);
#endif
    if (uses_rbp)
        x_pop(c, X_RBP);
    x_ret(c);

    /* Emit 256-bit constant bitmaps & nibble LUTs after code (16-byte aligned inside same RX chunk) */
    x_align_code_trap(c, 15u);
    for (uint32_t i = 0; i < rc.bitmap_cnt; i++) {
        tb_bind(c, rc.bitmaps[i].lbl);
        const uint8_t *raw = (const uint8_t *)rc.bitmaps[i].bm;
        tb_emit_bytes(c, raw, 32);
    }

    if (c->len > 24576 || !tb_link(c))
        goto fail;

    RJitGlobal *rg = rjit_get_tls(1);
    uint8_t *rx = rg ? tjit_arena_publish(&rg->arena, c->buf, c->len) : NULL;
    if (rx && out_zbt_flags)
        *out_zbt_flags = rjit_compute_zbt_flags(&rc.zbt, cap_count);
    free(rc.pc_labels);
    free(rc.is_target);
    tb_free(&rc.code);
    return (RJitEntryFn)(uintptr_t)rx;

fail:
    free(rc.pc_labels);
    free(rc.is_target);
    tb_free(&rc.code);
    return NULL;
}
