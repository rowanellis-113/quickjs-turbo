/* QuickJS-Turbo RegExp JIT (RJIT) — AArch64 (ARM64 / AAPCS64) 8-bit Native Compiler.
 *
 * Strictly opt-in (-DQJS_BASELINE_JIT=ON) and runtime-gated (QJS_BASELINE_JIT=1).
 * Strict W^X: emitted into temporary RW buffer, linked, and published to RX arena
 * with split L1 I-cache / D-cache coherence (__builtin___clear_cache).
 *
 * Pointer-Free Machine Code Invariant (H1 Content-Signature Cache):
 *   Never bakes bc_buf / entry / filter / lookahead pointers as immediate constants;
 *   `entry` (X3 -> X28) and `lookahead` (X4 -> [SP + 96]) are passed at invocation
 *   so dynamic `new RegExp(...)` instances reuse compiled RX machine code on first run.
 *
 * Pinned Callee-Saved Registers Across Native Execution & C Helper Calls:
 *   X19 : REExecContext *s
 *   X20 : uint8_t **capture
 *   X21 : const uint8_t *cptr
 *   X22 : const uint8_t *cbuf_end
 *   X23 : StackElem *sp (backtrack stack top)
 *   X24 : StackElem *bp (backtrack frame base)
 *   X25 : StackElem *stack_buf
 *   X26 : StackElem *stack_end
 *   X27 : const uint8_t *cbuf
 *   X28 : const uint8_t *entry
 */

#define A64_RJIT_FRAME_BYTES 160
#define A64_RJIT_OFF_LOOKAHEAD 96
#define A64_RJIT_OFF_SEARCH_CPTR 104
#define A64_RJIT_OFF_TMP_SP 112
#define A64_RJIT_OFF_TMP_BP 120
#define A64_RJIT_OFF_TMP_SLOT2 128
#define A64_RJIT_OFF_RESUME 136
#define A64_RJIT_OFF_SAVED_VAL 144
#define A64_RJIT_OFF_SAVED_IDX 152

/* Verified AArch64 NEON & bit-manipulation encodings for single-char 16B/cycle SIMD scan */
static inline void a64_rjit_dup_v16b_w(TJitBuf *b, int vd, int wn)
{
    tb_u32(b, 0x4E010C00u | (((uint32_t)wn & 31u) << 5) | ((uint32_t)vd & 31u));
}

static inline void a64_rjit_ldr_q0(TJitBuf *b, int vt, int xn)
{
    tb_u32(b, 0x3DC00000u | (((uint32_t)xn & 31u) << 5) | ((uint32_t)vt & 31u));
}

static inline void a64_rjit_cmeq_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x6E208C00u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

static inline void a64_rjit_shrn_v8b_4(TJitBuf *b, int vd, int vn)
{
    tb_u32(b, 0x0F0C8400u | (((uint32_t)vn & 31u) << 5) | ((uint32_t)vd & 31u));
}

static inline void a64_rjit_rbit64(TJitBuf *b, int xd, int xn)
{
    tb_u32(b, 0xDAC00000u | (((uint32_t)xn & 31u) << 5) | ((uint32_t)xd & 31u));
}

static inline void a64_rjit_clz64(TJitBuf *b, int xd, int xn)
{
    tb_u32(b, 0xDAC01000u | (((uint32_t)xn & 31u) << 5) | ((uint32_t)xd & 31u));
}

static inline void a64_rjit_tst_bit0(TJitBuf *b, int wn)
{
    tb_u32(b, 0x7200001Fu | (((uint32_t)wn & 31u) << 5));
}

static inline void a64_rjit_ldr_q_uoff(TJitBuf *b, int vt, int xn, uint32_t uoff16)
{
    tb_u32(b, 0x3DC00000u | (((uoff16 >> 4) & 0xFFFu) << 10) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)vt & 31u));
}

/* LDUR Qt, [Xn, #simm9] (-256..255 unscaled byte offset) */
static inline void a64_rjit_ldur_q(TJitBuf *b, int vt, int xn, int32_t simm9)
{
    tb_u32(b, 0x3CC00000u | (((uint32_t)simm9 & 0x1FFu) << 12) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)vt & 31u));
}

/* LDUR Wt, [Xn, #simm9] (-256..255 unscaled 32-bit load) */
static inline void a64_rjit_ldur_w(TJitBuf *b, int wt, int xn, int32_t simm9)
{
    tb_u32(b, 0xB8400000u | (((uint32_t)simm9 & 0x1FFu) << 12) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)wt & 31u));
}

/* LDURH Wt, [Xn, #simm9] (-256..255 unscaled 16-bit zero-extending load) */
static inline void a64_rjit_ldurh_w(TJitBuf *b, int wt, int xn, int32_t simm9)
{
    tb_u32(b, 0x78400000u | (((uint32_t)simm9 & 0x1FFu) << 12) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)wt & 31u));
}

/* BIC Xd, Xn, Xm (Xd = Xn & ~Xm) */
static inline void a64_rjit_bic64(TJitBuf *b, int xd, int xn, int xm)
{
    tb_u32(b, 0x8A200000u | (((uint32_t)xm & 31u) << 16) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)xd & 31u));
}

/* UMOV Xd, Vn.D[1] (extract high 64-bit lane of 128-bit vector without SHRN helper) */
static inline void a64_rjit_umov_xd_hi(TJitBuf *b, int xd, int vn)
{
    tb_u32(b, 0x4E183C00u | (((uint32_t)vn & 31u) << 5) | ((uint32_t)xd & 31u));
}

static inline void a64_rjit_orr_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x4EA01C00u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

static inline void a64_rjit_and_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x4E201C00u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

static inline void a64_rjit_tbl1_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x4E000000u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

/* TBL Vd.16B, {Vn.16B, V(n+1).16B, V(n+2).16B, V(n+3).16B}, Vm.16B (64B exact lookup; index >= 64 -> 0) */
static inline void a64_rjit_tbl4_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x4E006000u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

static inline void a64_rjit_ushr_v16b_4(TJitBuf *b, int vd, int vn)
{
    tb_u32(b, 0x6F0C0400u | (((uint32_t)vn & 31u) << 5) | ((uint32_t)vd & 31u));
}

static inline void a64_rjit_sub_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x6E208400u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

static inline void a64_rjit_cmhs_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x6E203C00u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

static inline void a64_rjit_cmtst_v16b(TJitBuf *b, int vd, int vn, int vm)
{
    tb_u32(b, 0x4E208C00u | (((uint32_t)vm & 31u) << 16) | (((uint32_t)vn & 31u) << 5) |
                  ((uint32_t)vd & 31u));
}

static inline void a64_rjit_ubfx_nib32(TJitBuf *b, int wd, int wn, uint32_t lsb)
{
    tb_u32(b, 0x53000000u | ((lsb & 31u) << 16) | (((lsb + 3u) & 31u) << 10) |
                  (((uint32_t)wn & 31u) << 5) | ((uint32_t)wd & 31u));
}

static inline void a64_rjit_ldrb_reg(TJitBuf *b, int wt, int xn, int xm)
{
    tb_u32(b, 0x38606800u | (((uint32_t)xm & 31u) << 16) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)wt & 31u));
}

static inline void a64_rjit_mvn_v16b(TJitBuf *b, int vd, int vn)
{
    tb_u32(b, 0x6E205800u | (((uint32_t)vn & 31u) << 5) | ((uint32_t)vd & 31u));
}

static inline void a64_rjit_cmeq0_v16b(TJitBuf *b, int vd, int vn)
{
    tb_u32(b, 0x4E209800u | (((uint32_t)vn & 31u) << 5) | ((uint32_t)vd & 31u));
}

/* Emit test of byte in W9 (0..255) against 256-bit bitmap; branch to fail_lbl on miss.
 * Uses only volatile scratch X9, X10, X11; preserves X19..X28 and X12..X15. */
static int rjit_emit_test_bitmap8(RJitCompiler *rc, const uint64_t bm[4], int32_t fail_lbl)
{
    TJitBuf *c = &rc->code;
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
        a64_b_lbl(c, fail_lbl);
        return 1;
    }
    if (cnt == 256)
        return 1;
    if (cnt == 1) {
        a64_cmp_ri(c, 0, A64_X9, first);
        a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
        return 1;
    }
    if (contiguous) {
        if (first != 0) {
            a64_sub_ri(c, 0, A64_X10, A64_X9, first);
            a64_cmp_ri(c, 0, A64_X10, last - first);
        } else {
            a64_cmp_ri(c, 0, A64_X9, last);
        }
        a64_b_cond_lbl(c, A64_CC_HI, fail_lbl);
        return 1;
    }
    if (cnt == 2 && (first ^ second) == 0x20) {
        a64_mov_ri32(c, A64_X10, 0x20);
        a64_orr_rr(c, 0, A64_X10, A64_X9, A64_X10);
        a64_cmp_ri(c, 0, A64_X10, first | 0x20);
        a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
        return 1;
    }
    if (cnt == 2) {
        int32_t ok_lbl = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X9, first);
        a64_b_cond_lbl(c, A64_CC_EQ, ok_lbl);
        a64_cmp_ri(c, 0, A64_X9, second);
        a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
        tb_bind_label(c, ok_lbl);
        return 1;
    }
    /* General 256-bit bitmap: ADR + LSR #6 + LDR 64b + LSRV + TST #1 + B.EQ */
    int32_t bm_lbl = rjit_intern_bitmap(rc, bm);
    if (bm_lbl < 0)
        return 0;
    a64_adr_lbl(c, A64_X10, bm_lbl);
    a64_lsr_ri(c, 0, A64_X11, A64_X9, 6);
    a64_add_ext64(c, A64_X10, A64_X10, A64_X11, 3);
    a64_ldr64(c, A64_X11, A64_X10, 0);
    a64_lsrv_rr(c, 1, A64_X11, A64_X11, A64_X9);
    a64_rjit_tst_bit0(c, A64_X11);
    a64_b_cond_lbl(c, A64_CC_EQ, fail_lbl);
    return 1;
}

/* Check backtrack stack capacity for `need_elems` StackElems (`need_elems * 8` bytes).
 * Calls grow_stack_lbl with X14 = need_elems, X15 = resume_lbl if sp + need*8 > stack_end. */
static void rjit_emit_check_stack(RJitCompiler *rc, uint32_t need_elems)
{
    TJitBuf *c = &rc->code;
    int32_t ok_lbl = tb_new_label(c);
    a64_add_ri(c, 1, A64_X9, A64_X23, (int64_t)(need_elems * 8u));
    a64_cmp_rr(c, 1, A64_X9, A64_X26);
    a64_b_cond_lbl(c, A64_CC_LS, ok_lbl);
    a64_mov_ri32(c, A64_X14, (int32_t)need_elems);
    a64_adr_lbl(c, A64_X15, ok_lbl);
    a64_b_lbl(c, rc->grow_stack_lbl);
    tb_bind_label(c, ok_lbl);
}

/* SAVE_CAPTURE(idx, val_reg): pushes (idx, old capture[idx]) onto [X23] and updates capture[idx]. */
static void rjit_emit_save_capture(RJitCompiler *rc, uint32_t idx, int val_reg, int is_null)
{
    TJitBuf *c = &rc->code;
    if (!is_null && (val_reg < A64_X19 || val_reg > A64_X28)) {
        a64_str64(c, val_reg, A64_SP, A64_RJIT_OFF_SAVED_VAL);
        rjit_emit_check_stack(rc, 2);
        a64_ldr64(c, A64_X12, A64_SP, A64_RJIT_OFF_SAVED_VAL);
        val_reg = A64_X12;
    } else {
        rjit_emit_check_stack(rc, 2);
    }
    a64_mov_ri64(c, A64_X9, (uint64_t)idx);
    a64_ldr64(c, A64_X10, A64_X20, (int64_t)(idx * 8u));
    a64_stp64(c, A64_X9, A64_X10, A64_X23, 0);
    a64_add_ri(c, 1, A64_X23, A64_X23, 16);
    if (is_null)
        a64_str64(c, A64_XZR, A64_X20, (int64_t)(idx * 8u));
    else
        a64_str64(c, val_reg, A64_X20, (int64_t)(idx * 8u));
}

/* SAVE_CAPTURE_CHECK(idx, val_reg): invokes save_cap_check_lbl (X13 = new_val, W14 = idx, X15 = ret). */
static void rjit_emit_save_capture_check(RJitCompiler *rc, uint32_t idx, int val_reg)
{
    TJitBuf *c = &rc->code;
    int32_t ret_here = tb_new_label(c);
    if (val_reg != A64_X13)
        a64_mov_rr(c, 1, A64_X13, val_reg);
    a64_mov_ri32(c, A64_X14, (int32_t)idx);
    a64_adr_lbl(c, A64_X15, ret_here);
    a64_b_lbl(c, rc->save_cap_check_lbl);
    tb_bind_label(c, ret_here);
}

/* Push 24-byte SPLIT backtrack frame (retry_lbl, current cptr X21, bp_off = X24 - X25). */
static void rjit_emit_push_split(RJitCompiler *rc, int32_t retry_lbl)
{
    TJitBuf *c = &rc->code;
    rjit_emit_check_stack(rc, 3);
    a64_adr_lbl(c, A64_X9, retry_lbl);
    a64_stp64(c, A64_X9, A64_X21, A64_X23, 0);
    a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
    a64_str64(c, A64_X10, A64_X23, 16);
    a64_add_ri(c, 1, A64_X23, A64_X23, 24);
    a64_mov_rr(c, 1, A64_X24, A64_X23);
}

/* Decrement s->interrupt_counter; if <= 0 jump to poll_timeout_lbl with X15 = resume_lbl, else branch/fallthrough. */
static void a64_rjit_poll_or_jump(RJitCompiler *rc, int32_t target_lbl, int fallthrough_on_ok)
{
    TJitBuf *c = &rc->code;
    a64_ldr32(c, A64_X9, A64_X19, (int64_t)offsetof(REExecContext, interrupt_counter));
    a64_subs_ri32(c, A64_X9, A64_X9, 1);
    a64_str32(c, A64_X9, A64_X19, (int64_t)offsetof(REExecContext, interrupt_counter));
    if (fallthrough_on_ok) {
        int32_t no_poll = tb_new_label(c);
        a64_b_cond_lbl(c, A64_CC_GT, no_poll);
        a64_adr_lbl(c, A64_X15, target_lbl);
        a64_b_lbl(c, rc->poll_timeout_lbl);
        tb_bind_label(c, no_poll);
    } else {
        a64_b_cond_lbl(c, A64_CC_GT, target_lbl);
        a64_adr_lbl(c, A64_X15, target_lbl);
        a64_b_lbl(c, rc->poll_timeout_lbl);
    }
}

/* Emit 16B/cycle NEON 16B Single-Atom Greedy Quantifier (both X+ and X*, tail and mid-pattern).
 * Strictly uses volatile vector registers V0..V7 and V16..V24 (never callee-saved D8..D15). */
static void a64_rjit_emit_ranges_step8(TJitBuf *c, const RJitQuantInfo8 *qi, int32_t stop_lbl)
{
    a64_rjit_ldr_q0(c, 0, A64_X21);
    for (int k = 0; k < qi->range_cnt; k++) {
        int dst = (k == 0) ? 1 : 2;
        int src = 0;
        if (qi->fold20[k]) {
            a64_rjit_orr_v16b(c, dst, 0, 24);
            src = dst;
        }
        if (qi->lo[k] == qi->hi[k]) {
            a64_rjit_cmeq_v16b(c, dst, src, 16 + k * 2);
        } else {
            a64_rjit_sub_v16b(c, dst, src, 16 + k * 2);
            a64_rjit_cmhs_v16b(c, dst, 16 + k * 2 + 1, dst);
        }
        if (k > 0)
            a64_rjit_orr_v16b(c, 1, 1, 2);
    }
    if (qi->polarity == 1)
        a64_rjit_mvn_v16b(c, 1, 1);
    a64_rjit_shrn_v8b_4(c, 1, 1);
    a64_fmov_xd(c, A64_X9, A64_D1);
    a64_cbnz_lbl(c, 1, A64_X9, stop_lbl);
}

static void a64_rjit_emit_nibble_step8(TJitBuf *c, const RJitQuantInfo8 *qi, int32_t stop_lbl)
{
    a64_rjit_ldr_q0(c, A64_D2, A64_X21);
    a64_rjit_and_v16b(c, A64_D4, A64_D2, A64_D3);
    a64_rjit_ushr_v16b_4(c, A64_D5, A64_D2);
    a64_rjit_tbl1_v16b(c, A64_D6, A64_D0, A64_D4);
    a64_rjit_tbl1_v16b(c, A64_D7, A64_D1, A64_D5);
    a64_rjit_and_v16b(c, A64_D6, A64_D6, A64_D7);
    if (qi->polarity == 1)
        a64_rjit_cmeq0_v16b(c, A64_D6, A64_D6);
    else
        a64_rjit_cmtst_v16b(c, A64_D6, A64_D6, A64_D6);
    a64_rjit_shrn_v8b_4(c, A64_D6, A64_D6);
    a64_fmov_xd(c, A64_X9, A64_D6);
    a64_cbnz_lbl(c, 1, A64_X9, stop_lbl);
}

static int a64_rjit_emit_greedy_quant8(RJitCompiler *rc, const uint8_t *entry, uint32_t bc_len,
                                       uint32_t atom_pos, int lop, bool is_unicode,
                                       uint32_t quant_min, uint32_t quant_max, uint32_t exit_pc)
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
    rjit_analyze_quant8(&qi, entry, atom_pos, lop, is_unicode, 1);

    if (qi.mode == RJIT_Q8_NONE) {
        if (quant_min > 0u)
            a64_b_lbl(c, rc->no_match_lbl);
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
    const int end_reg = has_upper ? A64_X14 : A64_X22;

    if (quant_min > 0u || has_upper) {
        a64_sub_rr(c, 1, A64_X9, A64_X22, A64_X21);
        if (quant_min > 0u) {
            a64_cmp_ri(c, 1, A64_X9, (int64_t)min_bytes);
            a64_b_cond_lbl(c, A64_CC_LO, rc->no_match_lbl);
        }
    }

    if (need_bt || need_min_check) {
        if (quant_min == 0u) {
            a64_str64(c, A64_X21, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        } else {
            a64_add_ri(c, 1, A64_X10, A64_X21, (int64_t)min_bytes);
            a64_str64(c, A64_X10, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        }
    }

    if (has_upper) {
        if (quant_min == quant_max) {
            a64_add_ri(c, 1, A64_X14, A64_X21, (int64_t)max_bytes);
        } else {
            a64_mov_ri64(c, A64_X11, max_bytes);
            a64_cmp_rr(c, 1, A64_X9, A64_X11);
            a64_csel(c, 1, A64_X9, A64_X11, A64_X9, A64_CC_HI);
            a64_add_rr(c, 1, A64_X14, A64_X21, A64_X9);
        }
    }

    int32_t q_done = tb_new_label(c);
    const int use_simd = (!has_upper || quant_max > 4u);

    if (qi.mode == RJIT_Q8_ALL) {
        a64_mov_rr(c, 1, A64_X21, end_reg);
    } else if (qi.mode == RJIT_Q8_RANGES && use_simd) {
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && qi.vec_exact) ? tb_new_label(c) : -1;
        int need_fold = 0;
        for (int k = 0; k < qi.range_cnt; k++) {
            if (qi.fold20[k])
                need_fold = 1;
        }
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, q_done);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);

        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, A64_X22);
        a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 4);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        }

        for (int k = 0; k < qi.range_cnt; k++) {
            a64_mov_ri32(c, A64_X9, qi.lo[k]);
            a64_rjit_dup_v16b_w(c, 16 + k * 2, A64_X9);
            if (qi.lo[k] < qi.hi[k]) {
                a64_mov_ri32(c, A64_X9, (uint32_t)(qi.hi[k] - qi.lo[k]));
                a64_rjit_dup_v16b_w(c, 16 + k * 2 + 1, A64_X9);
            }
        }
        if (need_fold) {
            a64_mov_ri32(c, A64_X9, 0x20);
            a64_rjit_dup_v16b_w(c, 24, A64_X9);
        }

        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind_label(c, vec_loop);
        a64_rjit_emit_ranges_step8(c, &qi, vec_stop);
        a64_add_ri(c, 1, A64_X21, A64_X21, 16);
        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, end_reg);
        a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

        if (vec_clamped >= 0) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HS, q_done);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
            tb_bind_label(c, vec_clamped);
            a64_rjit_emit_ranges_step8(c, &qi, vec_stop);
            a64_mov_rr(c, 1, A64_X21, A64_X14);
            a64_b_lbl(c, q_done);
        }

        tb_bind_label(c, q_tail);
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, q_done);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);
        a64_b_lbl(c, q_tail);

        tb_bind_label(c, vec_stop);
        a64_rjit_rbit64(c, A64_X9, A64_X9);
        a64_rjit_clz64(c, A64_X9, A64_X9);
        a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
        a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
        if (!qi.vec_exact) {
            a64_b_lbl(c, q_tail);
        } else if (has_upper) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_csel(c, 1, A64_X21, A64_X14, A64_X21, A64_CC_HI);
        }
    } else if (qi.mode == RJIT_Q8_NIBBLE && use_simd) {
        uint64_t nbm[4];
        memcpy(nbm, qi.nibble_lut, 32);
        int32_t lut_lbl = rjit_intern_bitmap(rc, nbm);
        if (lut_lbl < 0)
            return 0;
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && qi.vec_exact) ? tb_new_label(c) : -1;

        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, q_done);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);

        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, A64_X22);
        a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 4);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        }

        a64_adr_lbl(c, A64_X12, lut_lbl);
        a64_rjit_ldr_q0(c, A64_D0, A64_X12);
        a64_rjit_ldr_q_uoff(c, A64_D1, A64_X12, 16);
        a64_mov_ri32(c, A64_X9, 0x0F);
        a64_rjit_dup_v16b_w(c, A64_D3, A64_X9);

        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind_label(c, vec_loop);
        a64_rjit_emit_nibble_step8(c, &qi, vec_stop);
        a64_add_ri(c, 1, A64_X21, A64_X21, 16);
        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, end_reg);
        a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

        if (vec_clamped >= 0) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HS, q_done);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
            tb_bind_label(c, vec_clamped);
            a64_rjit_emit_nibble_step8(c, &qi, vec_stop);
            a64_mov_rr(c, 1, A64_X21, A64_X14);
            a64_b_lbl(c, q_done);
        }

        tb_bind_label(c, q_tail);
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, q_done);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);
        a64_b_lbl(c, q_tail);

        tb_bind_label(c, vec_stop);
        a64_rjit_rbit64(c, A64_X9, A64_X9);
        a64_rjit_clz64(c, A64_X9, A64_X9);
        a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
        a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
        if (!qi.vec_exact) {
            a64_b_lbl(c, q_tail);
        } else if (has_upper) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_csel(c, 1, A64_X21, A64_X14, A64_X21, A64_CC_HI);
        }
    } else {
        int32_t q_loop = tb_new_label(c);
        tb_bind_label(c, q_loop);
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, q_done);
        if (lop != REOP_any) {
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
                return 0;
        }
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);
        a64_b_lbl(c, q_loop);
    }

    tb_bind_label(c, q_done);
    if (need_min_check) {
        a64_ldr64(c, A64_X13, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        a64_cmp_rr(c, 1, A64_X21, A64_X13);
        a64_b_cond_lbl(c, A64_CC_LO, rc->no_match_lbl);
    }
    if (need_bt) {
        int32_t q_bt = tb_new_label(c), q_last = tb_new_label(c), q_multi = tb_new_label(c);
        if (!need_min_check)
            a64_ldr64(c, A64_X13, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        a64_cmp_rr(c, 1, A64_X21, A64_X13);
        a64_b_cond_lbl(c, A64_CC_LS, rc->pc_labels[exit_pc]);
        a64_add_ri(c, 1, A64_X9, A64_X13, 1);
        a64_cmp_rr(c, 1, A64_X21, A64_X9);
        a64_b_cond_lbl(c, A64_CC_HI, q_multi);

        rjit_emit_check_stack(rc, 3);
        a64_ldr64(c, A64_X13, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        a64_adr_lbl(c, A64_X9, rc->pc_labels[exit_pc]);
        a64_stp64(c, A64_X9, A64_X13, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);

        tb_bind_label(c, q_multi);
        rjit_emit_check_stack(rc, 6);
        a64_ldr64(c, A64_X13, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        a64_adr_lbl(c, A64_X9, rc->no_match_lbl);
        a64_stp64(c, A64_X9, A64_X13, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);

        a64_adr_lbl(c, A64_X9, q_bt);
        a64_sub_ri(c, 1, A64_X10, A64_X21, 1);
        a64_stp64(c, A64_X9, A64_X10, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);

        tb_bind_label(c, q_bt);
        a64_ldr64(c, A64_X9, A64_X23, -16);
        a64_cmp_rr(c, 1, A64_X21, A64_X9);
        a64_b_cond_lbl(c, A64_CC_LS, q_last);
        a64_adr_lbl(c, A64_X9, q_bt);
        a64_sub_ri(c, 1, A64_X10, A64_X21, 1);
        a64_stp64(c, A64_X9, A64_X10, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);

        tb_bind_label(c, q_last);
        a64_sub_ri(c, 1, A64_X23, A64_X23, 24);
        a64_ldr64(c, A64_X9, A64_X23, 16);
        a64_add_rr(c, 1, A64_X24, A64_X25, A64_X9);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);
    }
    return 1;
}

static int a64_rjit_emit_lazy_quant8(RJitCompiler *rc, const uint8_t *entry, uint32_t bc_len,
                                     uint32_t atom_pos, int lop, bool is_unicode,
                                     uint32_t quant_min, uint32_t quant_max, uint32_t exit_pc,
                                     int *out_handled)
{
    TJitBuf *c = &rc->code;
    *out_handled = 0;

    RJitLazyQuantInfo8 li;
    if (!rjit_analyze_lazy_quant8(&li, entry, bc_len, atom_pos, lop, is_unicode, exit_pc, 1))
        return 1;

    *out_handled = 1;
    if (rc->pc_labels[exit_pc] < 0)
        rc->pc_labels[exit_pc] = tb_new_label(c);

    if (quant_min > 0u) {
        if (!a64_rjit_emit_greedy_quant8(rc, entry, bc_len, atom_pos, lop, is_unicode, quant_min,
                                         quant_min, exit_pc))
            return 0;
    }

    const int has_upper = (quant_max < (uint32_t)INT32_MAX);
    const uint32_t rem_max = has_upper ? (quant_max - quant_min) : (uint32_t)INT32_MAX;
    if (has_upper && rem_max == 0u) {
        a64_b_lbl(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    const uint64_t max_bytes = (uint64_t)rem_max;
    const int can_bt = !li.disjoint_xt;
    const int end_reg = has_upper ? A64_X14 : A64_X22;

    if (has_upper) {
        a64_sub_rr(c, 1, A64_X9, A64_X22, A64_X21);
        a64_mov_ri64(c, A64_X11, max_bytes);
        a64_cmp_rr(c, 1, A64_X9, A64_X11);
        a64_csel(c, 1, A64_X9, A64_X11, A64_X9, A64_CC_HI);
        a64_add_rr(c, 1, A64_X14, A64_X21, A64_X9);
        if (can_bt) {
            a64_str64(c, A64_X14, A64_SP, A64_RJIT_OFF_SAVED_VAL);
            a64_str64(c, A64_XZR, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        }
    }

    int32_t lazy_scan_lbl = tb_new_label(c);
    int32_t lazy_stop = tb_new_label(c);
    int32_t lazy_bt_lbl = (can_bt && has_upper) ? tb_new_label(c) : lazy_scan_lbl;
    const int use_simd = (!has_upper || rem_max > 4u);

    tb_bind_label(c, lazy_scan_lbl);
    if (li.cont.mode == RJIT_Q8_RANGES && use_simd) {
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && li.cont.vec_exact) ? tb_new_label(c) : -1;
        int need_fold = 0;
        for (int k = 0; k < li.cont.range_cnt; k++) {
            if (li.cont.fold20[k])
                need_fold = 1;
        }
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, lazy_stop);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);

        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, A64_X22);
        a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 4);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        }

        for (int k = 0; k < li.cont.range_cnt; k++) {
            a64_mov_ri32(c, A64_X9, li.cont.lo[k]);
            a64_rjit_dup_v16b_w(c, 16 + k * 2, A64_X9);
            if (li.cont.lo[k] < li.cont.hi[k]) {
                a64_mov_ri32(c, A64_X9, (uint32_t)(li.cont.hi[k] - li.cont.lo[k]));
                a64_rjit_dup_v16b_w(c, 16 + k * 2 + 1, A64_X9);
            }
        }
        if (need_fold) {
            a64_mov_ri32(c, A64_X9, 0x20);
            a64_rjit_dup_v16b_w(c, 24, A64_X9);
        }

        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind_label(c, vec_loop);
        a64_rjit_emit_ranges_step8(c, &li.cont, vec_stop);
        a64_add_ri(c, 1, A64_X21, A64_X21, 16);
        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, end_reg);
        a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

        if (vec_clamped >= 0) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HS, lazy_stop);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
            tb_bind_label(c, vec_clamped);
            a64_rjit_emit_ranges_step8(c, &li.cont, vec_stop);
            a64_mov_rr(c, 1, A64_X21, A64_X14);
            a64_b_lbl(c, lazy_stop);
        }

        tb_bind_label(c, q_tail);
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, lazy_stop);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);
        a64_b_lbl(c, q_tail);

        tb_bind_label(c, vec_stop);
        a64_rjit_rbit64(c, A64_X9, A64_X9);
        a64_rjit_clz64(c, A64_X9, A64_X9);
        a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
        a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
        if (!li.cont.vec_exact) {
            a64_b_lbl(c, q_tail);
        } else if (has_upper) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_csel(c, 1, A64_X21, A64_X14, A64_X21, A64_CC_HI);
        }
    } else if (li.cont.mode == RJIT_Q8_NIBBLE && use_simd) {
        uint64_t nbm[4];
        memcpy(nbm, li.cont.nibble_lut, 32);
        int32_t lut_lbl = rjit_intern_bitmap(rc, nbm);
        if (lut_lbl < 0)
            return 0;
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && li.cont.vec_exact) ? tb_new_label(c) : -1;

        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, lazy_stop);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);

        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, A64_X22);
        a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 4);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
        }

        a64_adr_lbl(c, A64_X12, lut_lbl);
        a64_rjit_ldr_q0(c, A64_D0, A64_X12);
        a64_rjit_ldr_q_uoff(c, A64_D1, A64_X12, 16);
        a64_mov_ri32(c, A64_X9, 0x0F);
        a64_rjit_dup_v16b_w(c, A64_D3, A64_X9);

        if (has_upper) {
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind_label(c, vec_loop);
        a64_rjit_emit_nibble_step8(c, &li.cont, vec_stop);
        a64_add_ri(c, 1, A64_X21, A64_X21, 16);
        a64_add_ri(c, 1, A64_X9, A64_X21, 16);
        a64_cmp_rr(c, 1, A64_X9, end_reg);
        a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

        if (vec_clamped >= 0) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HS, lazy_stop);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, q_tail);
            tb_bind_label(c, vec_clamped);
            a64_rjit_emit_nibble_step8(c, &li.cont, vec_stop);
            a64_mov_rr(c, 1, A64_X21, A64_X14);
            a64_b_lbl(c, lazy_stop);
        }

        tb_bind_label(c, q_tail);
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, lazy_stop);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);
        a64_b_lbl(c, q_tail);

        tb_bind_label(c, vec_stop);
        a64_rjit_rbit64(c, A64_X9, A64_X9);
        a64_rjit_clz64(c, A64_X9, A64_X9);
        a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
        a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
        if (!li.cont.vec_exact) {
            a64_b_lbl(c, q_tail);
        } else if (has_upper) {
            a64_cmp_rr(c, 1, A64_X21, A64_X14);
            a64_csel(c, 1, A64_X21, A64_X14, A64_X21, A64_CC_HI);
        }
    } else {
        int32_t q_loop = tb_new_label(c);
        tb_bind_label(c, q_loop);
        a64_cmp_rr(c, 1, A64_X21, end_reg);
        a64_b_cond_lbl(c, A64_CC_HS, lazy_stop);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);
        a64_b_lbl(c, q_loop);
    }

    tb_bind_label(c, lazy_stop);
    a64_cmp_rr(c, 1, A64_X21, A64_X22);
    a64_b_cond_lbl(c, A64_CC_HS, rc->no_match_lbl);
    a64_ldrb(c, A64_X9, A64_X21, 0);
    if (!rjit_emit_test_bitmap8(rc, li.term_bm, rc->no_match_lbl))
        return 0;

    if (!can_bt) {
        a64_b_lbl(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    if (!has_upper) {
        if (!li.term_subset_x) {
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(rc, li.atom_bm, rc->pc_labels[exit_pc]))
                return 0;
        }
        rjit_emit_check_stack(rc, 3);
        a64_adr_lbl(c, A64_X9, lazy_bt_lbl);
        a64_add_ri(c, 1, A64_X10, A64_X21, 1);
        a64_stp64(c, A64_X9, A64_X10, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    {
        int32_t no_push_lbl = tb_new_label(c), have_sent_lbl = tb_new_label(c);
        a64_cmp_rr(c, 1, A64_X21, A64_X14);
        a64_b_cond_lbl(c, A64_CC_HS, no_push_lbl);
        if (!li.term_subset_x) {
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(rc, li.atom_bm, no_push_lbl))
                return 0;
        }
        a64_ldr64(c, A64_X9, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        a64_cbnz_lbl(c, 1, A64_X9, have_sent_lbl);

        rjit_emit_check_stack(rc, 6);
        a64_ldr64(c, A64_X13, A64_SP, A64_RJIT_OFF_SAVED_VAL);
        a64_adr_lbl(c, A64_X9, rc->no_match_lbl);
        a64_stp64(c, A64_X9, A64_X13, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);

        a64_adr_lbl(c, A64_X9, lazy_bt_lbl);
        a64_add_ri(c, 1, A64_X10, A64_X21, 1);
        a64_stp64(c, A64_X9, A64_X10, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);

        tb_bind_label(c, have_sent_lbl);
        rjit_emit_check_stack(rc, 3);
        a64_adr_lbl(c, A64_X9, lazy_bt_lbl);
        a64_add_ri(c, 1, A64_X10, A64_X21, 1);
        a64_stp64(c, A64_X9, A64_X10, A64_X23, 0);
        a64_sub_rr(c, 1, A64_X10, A64_X24, A64_X25);
        a64_str64(c, A64_X10, A64_X23, 16);
        a64_add_ri(c, 1, A64_X23, A64_X23, 24);
        a64_mov_rr(c, 1, A64_X24, A64_X23);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);

        tb_bind_label(c, no_push_lbl);
        a64_ldr64(c, A64_X9, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        a64_cbz_lbl(c, 1, A64_X9, rc->pc_labels[exit_pc]);
        a64_sub_ri(c, 1, A64_X23, A64_X23, 24);
        a64_ldr64(c, A64_X9, A64_X23, 16);
        a64_add_rr(c, 1, A64_X24, A64_X25, A64_X9);
        a64_b_lbl(c, rc->pc_labels[exit_pc]);

        tb_bind_label(c, lazy_bt_lbl);
        a64_mov_ri64(c, A64_X9, 1);
        a64_str64(c, A64_X9, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
        a64_ldr64(c, A64_X14, A64_X23, -16);
        a64_str64(c, A64_X14, A64_SP, A64_RJIT_OFF_SAVED_VAL);
        a64_b_lbl(c, lazy_scan_lbl);
    }
    return 1;
}

/* Unrolled packed 32/16/8-bit middle verifier for AArch64 8-bit anchor `ai->ch[start_i..end_i)`.
 * Clobbers only X9, X10; preserves X2, X3, X4, X12, X13, X14, X15, X21, X22. */
static void a64_rjit_emit_verify_anchor_span8(TJitBuf *c, const RJitAnchorInfo8 *ai, int base_reg,
                                              uint32_t start_i, uint32_t end_i,
                                              int32_t mismatch_lbl)
{
    uint32_t i = start_i;
    while (i + 4u <= end_i) {
        uint32_t tgt32 = (uint32_t)ai->ch[i] | ((uint32_t)ai->ch[i + 1u] << 8) |
                         ((uint32_t)ai->ch[i + 2u] << 16) | ((uint32_t)ai->ch[i + 3u] << 24);
        uint32_t msk32 = (ai->fold20[i] ? 0x20u : 0u) | (ai->fold20[i + 1u] ? 0x2000u : 0u) |
                         (ai->fold20[i + 2u] ? 0x200000u : 0u) |
                         (ai->fold20[i + 3u] ? 0x20000000u : 0u);
        a64_rjit_ldur_w(c, A64_X9, base_reg, (int32_t)i);
        if (msk32 != 0u) {
            a64_mov_ri32(c, A64_X10, msk32);
            a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
        }
        a64_mov_ri32(c, A64_X10, tgt32);
        a64_cmp_rr(c, 0, A64_X9, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mismatch_lbl);
        i += 4u;
    }
    if (i + 2u <= end_i) {
        uint32_t tgt16 = (uint32_t)ai->ch[i] | ((uint32_t)ai->ch[i + 1u] << 8);
        uint32_t msk16 = (ai->fold20[i] ? 0x20u : 0u) | (ai->fold20[i + 1u] ? 0x2000u : 0u);
        a64_rjit_ldurh_w(c, A64_X9, base_reg, (int32_t)i);
        if (msk16 != 0u) {
            a64_mov_ri32(c, A64_X10, msk16);
            a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
        }
        a64_mov_ri32(c, A64_X10, tgt16);
        a64_cmp_rr(c, 0, A64_X9, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mismatch_lbl);
        i += 2u;
    }
    if (i < end_i) {
        a64_ldrb(c, A64_X9, base_reg, (int64_t)i);
        if (ai->fold20[i]) {
            a64_mov_ri32(c, A64_X10, 0x20);
            a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
        }
        a64_cmp_ri(c, 0, A64_X9, ai->ch[i]);
        a64_b_cond_lbl(c, A64_CC_NE, mismatch_lbl);
    }
}

static int a64_rjit_emit_first_last_anchor8(RJitCompiler *rc, const RJitAnchorInfo8 *ai,
                                            const RJitStartInfo8 *si, int has_filter,
                                            int32_t search_scan_lbl)
{
    TJitBuf *c = &rc->code;
    const uint32_t L = ai->len;
    const uint32_t span = L - 1u;
    const uint32_t min_b = ai->min_off;
    const uint32_t max_b = ai->max_off;
    const int need_fold = (ai->fold20[0] != 0 || ai->fold20[span] != 0);

    int32_t vec_loop = tb_new_label(c), vec_hit = tb_new_label(c), vec_next_bit = tb_new_label(c);
    int32_t scalar_tail = tb_new_label(c), scalar_next = tb_new_label(c);
    int32_t anchor_matched = tb_new_label(c), anchor_done = tb_new_label(c);

    if (si->mandatory && si->cnt == 0) {
        a64_b_lbl(c, rc->ret_0_lbl);
        return 1;
    }

    a64_sub_rr(c, 1, A64_X9, A64_X22, A64_X21);
    a64_cmp_ri(c, 1, A64_X9, (int64_t)(min_b + L));
    a64_b_cond_lbl(c, A64_CC_LO, rc->ret_0_lbl);

    if (min_b > 0u)
        a64_add_ri(c, 1, A64_X13, A64_X21, (int64_t)min_b);
    else
        a64_mov_rr(c, 1, A64_X13, A64_X21);
    a64_sub_ri(c, 1, A64_X15, A64_X22, (int64_t)L); /* X15 = scalar_limit */

    a64_sub_rr(c, 1, A64_X9, A64_X22, A64_X13);
    a64_cmp_ri(c, 1, A64_X9, (int64_t)(span + 16u));
    a64_b_cond_lbl(c, A64_CC_LO, scalar_tail);

    a64_sub_ri(c, 1, A64_X14, A64_X22, (int64_t)(span + 16u)); /* X14 = vec_limit */
    a64_mov_ri32(c, A64_X9, ai->ch[0]);
    a64_rjit_dup_v16b_w(c, A64_D0, A64_X9);
    a64_mov_ri32(c, A64_X9, ai->ch[span]);
    a64_rjit_dup_v16b_w(c, A64_D1, A64_X9);
    if (need_fold) {
        a64_mov_ri32(c, A64_X9, 0x20);
        a64_rjit_dup_v16b_w(c, A64_D2, A64_X9);
    }

    /* 16B/cycle First+Last Dual-Vector NEON CMEQ.16B + AND.16B + Fast 128-bit Zero Reject
     * (defers SHRN.8B #4 narrowing exclusively to hit chunks!) */
    int32_t vec_compute_mask = tb_new_label(c);
    tb_bind_label(c, vec_loop);
    a64_rjit_ldr_q0(c, A64_D3, A64_X13);
    if ((span & 15u) == 0u)
        a64_rjit_ldr_q_uoff(c, A64_D4, A64_X13, span);
    else
        a64_rjit_ldur_q(c, A64_D4, A64_X13, (int32_t)span);
    if (ai->fold20[0])
        a64_rjit_orr_v16b(c, A64_D3, A64_D3, A64_D2);
    if (ai->fold20[span])
        a64_rjit_orr_v16b(c, A64_D4, A64_D4, A64_D2);
    a64_rjit_cmeq_v16b(c, A64_D3, A64_D3, A64_D0);
    a64_rjit_cmeq_v16b(c, A64_D4, A64_D4, A64_D1);
    a64_rjit_and_v16b(c, A64_D3, A64_D3, A64_D4);
    a64_fmov_xd(c, A64_X9, A64_D3);
    a64_rjit_umov_xd_hi(c, A64_X10, A64_D3);
    a64_orr_rr(c, 1, A64_X9, A64_X9, A64_X10);
    a64_cbnz_lbl(c, 1, A64_X9, vec_compute_mask);
    a64_add_ri(c, 1, A64_X13, A64_X13, 16);
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_LS, vec_loop);
    a64_b_lbl(c, scalar_tail);

    /* Multi-hit in-chunk 4-bit nibble clear loop + packed 32/16/8-bit middle verification */
    tb_bind_label(c, vec_compute_mask);
    a64_rjit_shrn_v8b_4(c, A64_D3, A64_D3);
    a64_fmov_xd(c, A64_X12, A64_D3);
    tb_bind_label(c, vec_hit);
    a64_rjit_rbit64(c, A64_X9, A64_X12);
    a64_rjit_clz64(c, A64_X9, A64_X9);          /* X9 = 4 * lane_k */
    a64_lsr_ri(c, 1, A64_X10, A64_X9, 2);       /* X10 = lane_k */
    a64_lsl_ri(c, 1, A64_X3, A64_X10, 2);       /* X3 = exact 4*lane_k nibble shift */
    a64_add_rr(c, 1, A64_X2, A64_X13, A64_X10); /* X2 = cand_q */
    if (L > 2u)
        a64_rjit_emit_verify_anchor_span8(c, ai, A64_X2, 1u, span, vec_next_bit);
    a64_b_lbl(c, anchor_matched);

    tb_bind_label(c, vec_next_bit);
    a64_mov_ri32(c, A64_X11, 0xFu);
    a64_lslv_rr(c, 1, A64_X11, A64_X11, A64_X3);
    a64_rjit_bic64(c, A64_X12, A64_X12, A64_X11);
    a64_cbnz_lbl(c, 1, A64_X12, vec_hit);
    a64_add_ri(c, 1, A64_X13, A64_X13, 16);
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

    tb_bind_label(c, scalar_tail);
    a64_cmp_rr(c, 1, A64_X13, A64_X15);
    a64_b_cond_lbl(c, A64_CC_HI, rc->ret_0_lbl);
    a64_rjit_emit_verify_anchor_span8(c, ai, A64_X13, 0u, L, scalar_next);
    a64_mov_rr(c, 1, A64_X2, A64_X13);
    a64_b_lbl(c, anchor_matched);

    tb_bind_label(c, scalar_next);
    a64_add_ri(c, 1, A64_X13, A64_X13, 1);
    a64_b_lbl(c, scalar_tail);

    tb_bind_label(c, anchor_matched);
    if (min_b == max_b) {
        if (min_b > 0u)
            a64_sub_ri(c, 1, A64_X21, A64_X2, (int64_t)min_b);
        else
            a64_mov_rr(c, 1, A64_X21, A64_X2);
        if (has_filter || (min_b > 0u && si->mandatory && si->cnt < 256)) {
            int32_t bm_miss = tb_new_label(c);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
                return 0;
            a64_b_lbl(c, anchor_done);
            tb_bind_label(c, bm_miss);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, search_scan_lbl);
        }
    } else {
        int32_t keep_cptr = tb_new_label(c);
        a64_sub_rr(c, 1, A64_X9, A64_X2, A64_X21);
        a64_cmp_ri(c, 1, A64_X9, (int64_t)max_b);
        a64_b_cond_lbl(c, A64_CC_LS, keep_cptr);
        a64_sub_ri(c, 1, A64_X21, A64_X2, (int64_t)max_b);
        tb_bind_label(c, keep_cptr);
        if (has_filter || (si->mandatory && si->cnt < 256)) {
            int32_t chk_bm = tb_new_label(c), bm_miss = tb_new_label(c);
            if (min_b > 0u)
                a64_sub_ri(c, 1, A64_X3, A64_X2, (int64_t)min_b);
            else
                a64_mov_rr(c, 1, A64_X3, A64_X2); /* X3 = latest valid cptr */
            tb_bind_label(c, chk_bm);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
                return 0;
            a64_b_lbl(c, anchor_done);
            tb_bind_label(c, bm_miss);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_cmp_rr(c, 1, A64_X21, A64_X3);
            a64_b_cond_lbl(c, A64_CC_LS, chk_bm);
            a64_b_lbl(c, search_scan_lbl);
        }
    }
    tb_bind_label(c, anchor_done);
    return 1;
}

static void a64_rjit_emit_verify_teddy_pat8(TJitBuf *c, const RJitTeddyPat8 *pat, int base_reg,
                                            int32_t mismatch_lbl)
{
    uint32_t i = 0u, end_i = pat->len;
    while (i + 4u <= end_i) {
        uint32_t tgt32 = (uint32_t)pat->ch[i] | ((uint32_t)pat->ch[i + 1u] << 8) |
                         ((uint32_t)pat->ch[i + 2u] << 16) | ((uint32_t)pat->ch[i + 3u] << 24);
        uint32_t msk32 = (pat->fold20[i] ? 0x20u : 0u) | (pat->fold20[i + 1u] ? 0x2000u : 0u) |
                         (pat->fold20[i + 2u] ? 0x200000u : 0u) |
                         (pat->fold20[i + 3u] ? 0x20000000u : 0u);
        a64_rjit_ldur_w(c, A64_X9, base_reg, (int32_t)i);
        if (msk32 != 0u) {
            a64_mov_ri32(c, A64_X10, msk32);
            a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
        }
        a64_mov_ri32(c, A64_X10, tgt32);
        a64_cmp_rr(c, 0, A64_X9, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mismatch_lbl);
        i += 4u;
    }
    if (i + 2u <= end_i) {
        uint32_t tgt16 = (uint32_t)pat->ch[i] | ((uint32_t)pat->ch[i + 1u] << 8);
        uint32_t msk16 = (pat->fold20[i] ? 0x20u : 0u) | (pat->fold20[i + 1u] ? 0x2000u : 0u);
        a64_rjit_ldurh_w(c, A64_X9, base_reg, (int32_t)i);
        if (msk16 != 0u) {
            a64_mov_ri32(c, A64_X10, msk16);
            a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
        }
        a64_mov_ri32(c, A64_X10, tgt16);
        a64_cmp_rr(c, 0, A64_X9, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, mismatch_lbl);
        i += 2u;
    }
    if (i < end_i) {
        a64_ldrb(c, A64_X9, base_reg, (int64_t)i);
        if (pat->fold20[i]) {
            a64_mov_ri32(c, A64_X10, 0x20);
            a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
        }
        a64_cmp_ri(c, 0, A64_X9, pat->ch[i]);
        a64_b_cond_lbl(c, A64_CC_NE, mismatch_lbl);
    }
}

static int a64_rjit_emit_teddy8(RJitCompiler *rc, const RJitTeddyInfo8 *ti,
                                const RJitStartInfo8 *si, int has_filter, int32_t search_scan_lbl)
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
        a64_b_lbl(c, rc->ret_0_lbl);
        return 1;
    }

    const uint32_t D = ti->fixed_off;
    const uint32_t min_l = ti->min_len;
    const uint32_t vec_span = ti->max_len - 1u;
    int32_t vec_loop = tb_new_label(c), vec_compute_mask = tb_new_label(c),
            vec_hit = tb_new_label(c);
    int32_t scalar_tail = tb_new_label(c), scalar_loop = tb_new_label(c),
            scalar_next = tb_new_label(c);
    int32_t verify_cand = tb_new_label(c), cand_mismatch = tb_new_label(c);
    int32_t teddy_matched = tb_new_label(c), teddy_done = tb_new_label(c);

    a64_sub_rr(c, 1, A64_X9, A64_X22, A64_X21);
    a64_cmp_ri(c, 1, A64_X9, (int64_t)(D + min_l));
    a64_b_cond_lbl(c, A64_CC_LO, rc->ret_0_lbl);

    if (D > 0u)
        a64_add_ri(c, 1, A64_X13, A64_X21, (int64_t)D);
    else
        a64_mov_rr(c, 1, A64_X13, A64_X21);
    a64_sub_ri(c, 1, A64_X15, A64_X22, (int64_t)min_l); /* X15 = scalar_limit */
    a64_adr_lbl(c, A64_X6, lut0_lbl);
    a64_adr_lbl(c, A64_X7, lut1_lbl);

    a64_sub_rr(c, 1, A64_X9, A64_X22, A64_X13);
    a64_cmp_ri(c, 1, A64_X9, (int64_t)(vec_span + 16u));
    a64_b_cond_lbl(c, A64_CC_LO, scalar_tail);

    /* Synthesize exact 64B TBL4 windows (when modular byte span <= 63) & Dual-Position Z/256Z Hull Fast-Skip */
    uint8_t exact_m[2][256];
    memset(exact_m, 0, sizeof(exact_m));
    for (uint32_t m = 0; m < ti->num_pats; m++) {
        uint8_t bbit = (uint8_t)(1u << ti->pats[m].bucket);
        uint8_t c0 = ti->pats[m].ch[ti->pos0];
        exact_m[0][c0] |= bbit;
        if (ti->pats[m].fold20[ti->pos0])
            exact_m[0][c0 & ~0x20u] |= bbit;
        uint8_t c1 = ti->pats[m].ch[ti->pos1];
        exact_m[1][c1] |= bbit;
        if (ti->pats[m].fold20[ti->pos1])
            exact_m[1][c1 & ~0x20u] |= bbit;
    }

    uint8_t raw_lo[2] = {0, 0}, raw_span[2] = {255, 255};
    int use_tbl4[2] = {0, 0};
    int32_t tbl64_lo_lbl[2] = {-1, -1}, tbl64_hi_lbl[2] = {-1, -1};
    uint8_t h_lo[2] = {0, 0}, h_span[2] = {255, 255}, h_or20[2] = {0, 0};

    for (int k = 0; k < 2; k++) {
        uint32_t best_gap = 0, best_end = 0, cur_g = 0;
        for (uint32_t step = 0; step < 512u; step++) {
            if (exact_m[k][step & 255u] == 0u) {
                cur_g++;
                if (cur_g > 255u)
                    cur_g = 255u;
                if (cur_g > best_gap) {
                    best_gap = cur_g;
                    best_end = step & 255u;
                }
            } else {
                cur_g = 0;
            }
        }
        if (best_gap > 0u && best_gap < 256u) {
            raw_lo[k] = (uint8_t)((best_end + 1u) & 255u);
            raw_span[k] = (uint8_t)(255u - best_gap);
        }
        h_lo[k] = raw_lo[k];
        h_span[k] = raw_span[k];
        h_or20[k] = 0u;

        /* Check if |0x20 case-projection yields an even tighter modular byte-arc hull */
        uint8_t f20_m[256];
        memset(f20_m, 0, sizeof(f20_m));
        for (uint32_t c_i = 0; c_i < 256u; c_i++) {
            if (exact_m[k][c_i])
                f20_m[c_i | 0x20u] = 1u;
        }
        uint32_t fg_best = 0, fg_end = 0, fg_cur = 0;
        for (uint32_t step = 0; step < 512u; step++) {
            if (!f20_m[step & 255u]) {
                fg_cur++;
                if (fg_cur > 255u)
                    fg_cur = 255u;
                if (fg_cur > fg_best) {
                    fg_best = fg_cur;
                    fg_end = step & 255u;
                }
            } else {
                fg_cur = 0;
            }
        }
        if (fg_best > 0u && fg_best < 256u) {
            uint8_t cand_lo = (uint8_t)((fg_end + 1u) & 255u);
            uint8_t cand_span = (uint8_t)(255u - fg_best);
            if ((uint32_t)cand_span + 8u < (uint32_t)h_span[k]) {
                h_lo[k] = cand_lo;
                h_span[k] = cand_span;
                h_or20[k] = 1u;
            }
        }

        if (raw_span[k] <= 63u) {
            uint8_t tbl64[64];
            for (uint32_t j = 0; j < 64u; j++)
                tbl64[j] = exact_m[k][(raw_lo[k] + j) & 255u];
            uint64_t b_lo[4], b_hi[4];
            memcpy(b_lo, tbl64, 32);
            memcpy(b_hi, tbl64 + 32, 32);
            int32_t l_lo = rjit_intern_bitmap(rc, b_lo);
            int32_t l_hi = rjit_intern_bitmap(rc, b_hi);
            if (l_lo >= 0 && l_hi >= 0) {
                tbl64_lo_lbl[k] = l_lo;
                tbl64_hi_lbl[k] = l_hi;
                use_tbl4[k] = 1;
            }
        }
    }

    uint32_t hull_pass_w = 0u, hull_tot_w = 0u;
    {
        uint8_t in0[95], in1[95], wt[95];
        for (uint32_t i = 0; i < 95u; i++) {
            uint32_t ch = 0x20u + i;
            uint8_t f0 = (uint8_t)(ch | (h_or20[0] ? 0x20u : 0u));
            uint8_t f1 = (uint8_t)(ch | (h_or20[1] ? 0x20u : 0u));
            in0[i] = ((uint8_t)(f0 - h_lo[0]) <= h_span[0]) ? 1u : 0u;
            in1[i] = ((uint8_t)(f1 - h_lo[1]) <= h_span[1]) ? 1u : 0u;
            wt[i] = ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == ' ' ||
                     ch == '_' || ch == '=' || ch == ':' || ch == '-' || ch == '/')
                        ? 4u
                        : 1u;
        }
        for (uint32_t i = 0; i < 95u; i++) {
            uint32_t wi = wt[i];
            for (uint32_t j = 0; j < 95u; j++) {
                uint32_t w2 = wi * wt[j];
                hull_tot_w += w2;
                if (in0[i] && in1[j])
                    hull_pass_w += w2;
            }
        }
    }
    const int use_hull = (hull_pass_w * 5u <= hull_tot_w * 2u) ? 1 : 0;
    int32_t vec_next = tb_new_label(c);

    a64_sub_ri(c, 1, A64_X14, A64_X22, (int64_t)(vec_span + 16u)); /* X14 = vec_limit */
    if (use_tbl4[0]) {
        a64_adr_lbl(c, A64_X9, tbl64_lo_lbl[0]);
        a64_rjit_ldr_q0(c, A64_D0, A64_X9);
        a64_rjit_ldr_q_uoff(c, A64_D1, A64_X9, 16);
        a64_adr_lbl(c, A64_X9, tbl64_hi_lbl[0]);
        a64_rjit_ldr_q0(c, A64_D2, A64_X9);
        a64_rjit_ldr_q_uoff(c, A64_D3, A64_X9, 16);
        if (raw_lo[0] != 0u) {
            a64_mov_ri32(c, A64_X9, raw_lo[0]);
            a64_rjit_dup_v16b_w(c, 24, A64_X9);
        }
    } else {
        a64_rjit_ldr_q0(c, A64_D0, A64_X6);
        a64_rjit_ldr_q_uoff(c, A64_D1, A64_X6, 16);
    }
    if (use_tbl4[1]) {
        a64_adr_lbl(c, A64_X9, tbl64_lo_lbl[1]);
        a64_rjit_ldr_q0(c, 16, A64_X9);
        a64_rjit_ldr_q_uoff(c, 17, A64_X9, 16);
        a64_adr_lbl(c, A64_X9, tbl64_hi_lbl[1]);
        a64_rjit_ldr_q0(c, 18, A64_X9);
        a64_rjit_ldr_q_uoff(c, 19, A64_X9, 16);
        if (raw_lo[1] != 0u) {
            a64_mov_ri32(c, A64_X9, raw_lo[1]);
            a64_rjit_dup_v16b_w(c, 25, A64_X9);
        }
    } else {
        a64_rjit_ldr_q0(c, 16, A64_X7);
        a64_rjit_ldr_q_uoff(c, 17, A64_X7, 16);
    }
    if (!use_tbl4[0] || !use_tbl4[1]) {
        a64_mov_ri32(c, A64_X9, 0x0F);
        a64_rjit_dup_v16b_w(c, A64_D4, A64_X9);
    }
    if (use_hull) {
        a64_mov_ri32(c, A64_X9, h_lo[0]);
        a64_rjit_dup_v16b_w(c, 26, A64_X9);
        if (h_span[0] != 0u || h_or20[0]) {
            a64_mov_ri32(c, A64_X9, h_span[0]);
            a64_rjit_dup_v16b_w(c, 27, A64_X9);
        }
        a64_mov_ri32(c, A64_X9, h_lo[1]);
        a64_rjit_dup_v16b_w(c, 28, A64_X9);
        if (h_span[1] != 0u || h_or20[1]) {
            a64_mov_ri32(c, A64_X9, h_span[1]);
            a64_rjit_dup_v16b_w(c, 29, A64_X9);
        }
        if (h_or20[0] || h_or20[1]) {
            a64_mov_ri32(c, A64_X9, 0x20);
            a64_rjit_dup_v16b_w(c, 30, A64_X9);
        }
    }

    /* 16B/cycle NEON Teddy 8-Bucket Dual-Position Loop (Dual-Hull Fast-Skip + 64B TBL4 / 32B TBL1) */
    tb_bind_label(c, vec_loop);
    if (ti->pos0 == 0u)
        a64_rjit_ldr_q0(c, A64_D5, A64_X13);
    else
        a64_rjit_ldur_q(c, A64_D5, A64_X13, (int32_t)ti->pos0);
    a64_rjit_ldur_q(c, A64_D6, A64_X13, (int32_t)ti->pos1);

    if (use_hull) {
        if (h_span[0] == 0u && !h_or20[0]) {
            a64_rjit_cmeq_v16b(c, A64_D7, A64_D5, 26);
        } else {
            int s0 = A64_D5;
            if (h_or20[0]) {
                a64_rjit_orr_v16b(c, A64_D7, A64_D5, 30);
                s0 = A64_D7;
            }
            a64_rjit_sub_v16b(c, A64_D7, s0, 26);
            a64_rjit_cmhs_v16b(c, A64_D7, 27, A64_D7);
        }
        if (h_span[1] == 0u && !h_or20[1]) {
            a64_rjit_cmeq_v16b(c, 20, A64_D6, 28);
        } else {
            int s1 = A64_D6;
            if (h_or20[1]) {
                a64_rjit_orr_v16b(c, 20, A64_D6, 30);
                s1 = 20;
            }
            a64_rjit_sub_v16b(c, 20, s1, 28);
            a64_rjit_cmhs_v16b(c, 20, 29, 20);
        }
        a64_rjit_and_v16b(c, A64_D7, A64_D7, 20);
        a64_fmov_xd(c, A64_X9, A64_D7);
        a64_rjit_umov_xd_hi(c, A64_X10, A64_D7);
        a64_orr_rr(c, 1, A64_X9, A64_X9, A64_X10);
        a64_cbz_lbl(c, 1, A64_X9, vec_next);
    }

    if (use_tbl4[0]) {
        if (raw_lo[0] != 0u)
            a64_rjit_sub_v16b(c, A64_D5, A64_D5, 24);
        a64_rjit_tbl4_v16b(c, A64_D5, A64_D0, A64_D5);
    } else {
        a64_rjit_ushr_v16b_4(c, A64_D7, A64_D5);
        a64_rjit_and_v16b(c, A64_D5, A64_D5, A64_D4);
        a64_rjit_tbl1_v16b(c, A64_D5, A64_D0, A64_D5);
        a64_rjit_tbl1_v16b(c, A64_D7, A64_D1, A64_D7);
        a64_rjit_and_v16b(c, A64_D5, A64_D5, A64_D7);
    }

    if (use_tbl4[1]) {
        if (raw_lo[1] != 0u)
            a64_rjit_sub_v16b(c, A64_D6, A64_D6, 25);
        a64_rjit_tbl4_v16b(c, A64_D6, 16, A64_D6);
    } else {
        a64_rjit_ushr_v16b_4(c, A64_D7, A64_D6);
        a64_rjit_and_v16b(c, A64_D6, A64_D6, A64_D4);
        a64_rjit_tbl1_v16b(c, A64_D6, 16, A64_D6);
        a64_rjit_tbl1_v16b(c, A64_D7, 17, A64_D7);
        a64_rjit_and_v16b(c, A64_D6, A64_D6, A64_D7);
    }

    a64_rjit_and_v16b(c, A64_D5, A64_D5, A64_D6); /* V5 = M = B0 & B1 */
    a64_fmov_xd(c, A64_X9, A64_D5);
    a64_rjit_umov_xd_hi(c, A64_X10, A64_D5);
    a64_orr_rr(c, 1, A64_X9, A64_X9, A64_X10);
    a64_cbnz_lbl(c, 1, A64_X9, vec_compute_mask);
    tb_bind_label(c, vec_next);
    a64_add_ri(c, 1, A64_X13, A64_X13, 16);
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_LS, vec_loop);
    a64_b_lbl(c, scalar_tail);

    tb_bind_label(c, vec_compute_mask);
    a64_rjit_cmtst_v16b(c, A64_D5, A64_D5, A64_D5);
    a64_rjit_shrn_v8b_4(c, A64_D5, A64_D5);
    a64_fmov_xd(c, A64_X12, A64_D5);

    tb_bind_label(c, vec_hit);
    a64_rjit_rbit64(c, A64_X9, A64_X12);
    a64_rjit_clz64(c, A64_X9, A64_X9);
    a64_lsr_ri(c, 1, A64_X10, A64_X9, 2);
    a64_lsl_ri(c, 1, A64_X3, A64_X10, 2);
    a64_add_rr(c, 1, A64_X2, A64_X13, A64_X10); /* X2 = cand_q, X12 != 0 */
    a64_b_lbl(c, verify_cand);

    tb_bind_label(c, scalar_tail);
    a64_mov_ri32(c, A64_X12, 0); /* X12 == 0 sentinel */
    tb_bind_label(c, scalar_loop);
    a64_cmp_rr(c, 1, A64_X13, A64_X15);
    a64_b_cond_lbl(c, A64_CC_HI, rc->ret_0_lbl);
    a64_mov_rr(c, 1, A64_X2, A64_X13);

    /* Shared 8-bucket candidate verifier (X2 = cand_q, X5 = bmask) */
    tb_bind_label(c, verify_cand);
    a64_add_ri(c, 1, A64_X11, A64_X6, 16);
    a64_ldrb(c, A64_X9, A64_X2, (int64_t)ti->pos0);
    a64_rjit_ubfx_nib32(c, A64_X10, A64_X9, 0);
    a64_rjit_ldrb_reg(c, A64_X5, A64_X6, A64_X10);
    a64_lsr_ri(c, 0, A64_X9, A64_X9, 4);
    a64_rjit_ldrb_reg(c, A64_X9, A64_X11, A64_X9);
    a64_and_rr(c, 0, A64_X5, A64_X5, A64_X9);

    a64_add_ri(c, 1, A64_X11, A64_X7, 16);
    a64_ldrb(c, A64_X9, A64_X2, (int64_t)ti->pos1);
    a64_rjit_ubfx_nib32(c, A64_X10, A64_X9, 0);
    a64_rjit_ldrb_reg(c, A64_X10, A64_X7, A64_X10);
    a64_and_rr(c, 0, A64_X5, A64_X5, A64_X10);
    a64_lsr_ri(c, 0, A64_X9, A64_X9, 4);
    a64_rjit_ldrb_reg(c, A64_X9, A64_X11, A64_X9);
    a64_and_rr(c, 0, A64_X5, A64_X5, A64_X9);
    a64_cbz_lbl(c, 0, A64_X5, cand_mismatch);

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
        a64_tbz_lbl(c, A64_X5, (int)b, skip_b);
        for (uint32_t m = 0; m < ti->num_pats; m++) {
            if (ti->pats[m].bucket != b)
                continue;
            int32_t next_m = tb_new_label(c);
            if (ti->pats[m].len > min_l) {
                a64_add_ri(c, 1, A64_X9, A64_X2, (int64_t)ti->pats[m].len);
                a64_cmp_rr(c, 1, A64_X9, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HI, next_m);
            }
            a64_rjit_emit_verify_teddy_pat8(c, &ti->pats[m], A64_X2, next_m);
            a64_b_lbl(c, teddy_matched);
            tb_bind_label(c, next_m);
        }
        tb_bind_label(c, skip_b);
    }

    tb_bind_label(c, cand_mismatch);
    a64_cbz_lbl(c, 1, A64_X12, scalar_next);
    a64_mov_ri32(c, A64_X11, 0xFu);
    a64_lslv_rr(c, 1, A64_X11, A64_X11, A64_X3);
    a64_rjit_bic64(c, A64_X12, A64_X12, A64_X11);
    a64_cbnz_lbl(c, 1, A64_X12, vec_hit);
    a64_add_ri(c, 1, A64_X13, A64_X13, 16);
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_LS, vec_loop);
    a64_b_lbl(c, scalar_tail);

    tb_bind_label(c, scalar_next);
    a64_add_ri(c, 1, A64_X13, A64_X13, 1);
    a64_b_lbl(c, scalar_loop);

    tb_bind_label(c, teddy_matched);
    if (D > 0u)
        a64_sub_ri(c, 1, A64_X21, A64_X2, (int64_t)D);
    else
        a64_mov_rr(c, 1, A64_X21, A64_X2);
    if (has_filter || (D > 0u && si->mandatory && si->cnt < 256)) {
        int32_t bm_miss = tb_new_label(c);
        a64_ldrb(c, A64_X9, A64_X21, 0);
        if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
            return 0;
        a64_b_lbl(c, teddy_done);
        tb_bind_label(c, bm_miss);
        a64_add_ri(c, 1, A64_X21, A64_X21, 1);
        a64_b_lbl(c, search_scan_lbl);
    }
    tb_bind_label(c, teddy_done);
    return 1;
}

static void a64_rjit_assign_zbt_slots(RJitZeroBtInfo *zbt, int is_search)
{
    /* Repurpose freed callee-saved backtrack-stack GPRs X23..X26:
     *   - X25 holds saved_search_cptr (and simultaneously all fuse_entry_mask capture slots!);
     *     when !is_search && fuse_entry_mask == 0, X25 is also available as a general capture GPR!
     *   - X21 (cptr) directly supplies all fuse_tail_mask capture slots at REOP_match!
     *   - X23, X24, X26 (+ X25 when free) hold up to 4 additional hot capture pointers in pure GPRs! */
    int gpr_pool[4] = {A64_X23, A64_X24, A64_X26, A64_X25};
    uint32_t gpr_limit = (!is_search && zbt->fuse_entry_mask == 0u) ? 4u : 3u;
    uint32_t gpr_used = 0u, stage_cnt = 0u;

    zbt->uses_extra_reg0 = 0u; /* X23/X24 pair at [SP + 48] */
    zbt->uses_extra_reg1 =
        (is_search || zbt->fuse_entry_mask != 0u) ? 1u : 0u; /* X25/X26 pair at [SP + 64] */

    for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
        uint32_t bit = (1u << idx);
        if (!(zbt->written_mask & bit))
            continue;
        if ((zbt->fuse_entry_mask | zbt->fuse_tail_mask) & bit)
            continue;
        if (gpr_used < gpr_limit) {
            int r = gpr_pool[gpr_used++];
            zbt->slot_reg[idx] = (int8_t)r;
            if (r == A64_X23 || r == A64_X24)
                zbt->uses_extra_reg0 = 1u;
            else
                zbt->uses_extra_reg1 = 1u;
        } else {
            zbt->slot_reg[idx] = -1;
            zbt->slot_sp_off[idx] = (int16_t)(A64_RJIT_FRAME_BYTES + stage_cnt * 8u);
            stage_cnt++;
        }
    }
    zbt->stack_stage_cnt = stage_cnt;
}

static void a64_rjit_emit_zbt_cand_init(RJitCompiler *rc, int is_search)
{
    TJitBuf *c = &rc->code;
    if (is_search || rc->zbt.fuse_entry_mask != 0u)
        a64_mov_rr(c, 1, A64_X25, A64_X21);
    if (rc->zbt.opt_mask != 0u) {
        for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
            if (!(rc->zbt.opt_mask & (1u << idx)))
                continue;
            if (rc->zbt.slot_reg[idx] >= 0)
                a64_movz(c, 1, rc->zbt.slot_reg[idx], 0, 0);
            else
                a64_str64(c, A64_XZR, A64_SP, rc->zbt.slot_sp_off[idx]);
        }
    }
}

static void a64_rjit_emit_zbt_save(RJitCompiler *rc, uint32_t idx)
{
    TJitBuf *c = &rc->code;
    uint32_t bit = (1u << idx);
    if ((rc->zbt.fuse_entry_mask | rc->zbt.fuse_tail_mask) & bit)
        return;
    if (rc->zbt.slot_reg[idx] >= 0)
        a64_mov_rr(c, 1, rc->zbt.slot_reg[idx], A64_X21);
    else
        a64_str64(c, A64_X21, A64_SP, rc->zbt.slot_sp_off[idx]);
}

static void a64_rjit_emit_zbt_reset(RJitCompiler *rc, uint32_t v1, uint32_t v2)
{
    TJitBuf *c = &rc->code;
    for (uint32_t v = v1; v <= v2; v++) {
        for (uint32_t k = 0; k < 2u; k++) {
            uint32_t idx = 2u * v + k;
            if (!(rc->zbt.written_mask & (1u << idx)))
                continue;
            if (rc->zbt.slot_reg[idx] >= 0)
                a64_movz(c, 1, rc->zbt.slot_reg[idx], 0, 0);
            else
                a64_str64(c, A64_XZR, A64_SP, rc->zbt.slot_sp_off[idx]);
        }
    }
}

static int a64_rjit_resolve_zbt_src(RJitCompiler *rc, uint32_t idx, int scratch_reg)
{
    uint32_t bit = (1u << idx);
    if (rc->zbt.fuse_entry_mask & bit)
        return A64_X25;
    if (rc->zbt.fuse_tail_mask & bit)
        return A64_X21;
    if (rc->zbt.slot_reg[idx] >= 0)
        return rc->zbt.slot_reg[idx];
    a64_ldr64(&rc->code, scratch_reg, A64_SP, rc->zbt.slot_sp_off[idx]);
    return scratch_reg;
}

static void a64_rjit_emit_zbt_commit(RJitCompiler *rc)
{
    TJitBuf *c = &rc->code;
    for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS;) {
        uint32_t bit0 = (1u << idx);
        if (!(rc->zbt.written_mask & bit0)) {
            idx++;
            continue;
        }
        if (idx + 1u < RJIT_ZERO_BT_MAX_SLOTS && (rc->zbt.written_mask & (1u << (idx + 1u)))) {
            /* Paired 128-bit STP commit for adjacent capture slots! */
            int r0, r1;
            if (rc->zbt.slot_reg[idx] < 0 && !(rc->zbt.fuse_entry_mask & bit0) &&
                !(rc->zbt.fuse_tail_mask & bit0) && rc->zbt.slot_reg[idx + 1u] < 0 &&
                !(rc->zbt.fuse_entry_mask & (1u << (idx + 1u))) &&
                !(rc->zbt.fuse_tail_mask & (1u << (idx + 1u))) &&
                rc->zbt.slot_sp_off[idx + 1u] == rc->zbt.slot_sp_off[idx] + 8) {
                a64_ldp64(c, A64_X9, A64_X10, A64_SP, rc->zbt.slot_sp_off[idx]);
                r0 = A64_X9;
                r1 = A64_X10;
            } else {
                r0 = a64_rjit_resolve_zbt_src(rc, idx, A64_X9);
                r1 = a64_rjit_resolve_zbt_src(rc, idx + 1u, A64_X10);
            }
            a64_stp64(c, r0, r1, A64_X20, (int64_t)(idx * 8u));
            idx += 2u;
        } else {
            int r0 = a64_rjit_resolve_zbt_src(rc, idx, A64_X9);
            a64_str64(c, r0, A64_X20, (int64_t)(idx * 8u));
            idx += 1u;
        }
    }
}

static void a64_rjit_emit_lit_diamond8(RJitCompiler *rc, const RJitLitDiamond8 *di)
{
    TJitBuf *c = &rc->code;
    if (rc->pc_labels[di->join_pc] < 0)
        rc->pc_labels[di->join_pc] = tb_new_label(c);
    for (uint32_t m = 0; m < di->num_arms; m++) {
        const RJitLitArm8 *arm = &di->arms[m];
        int32_t next_lbl = (m + 1u < di->num_arms) ? tb_new_label(c) : rc->no_match_lbl;
        a64_add_ri(c, 1, A64_X9, A64_X21, (int64_t)arm->len);
        a64_cmp_rr(c, 1, A64_X9, A64_X22);
        a64_b_cond_lbl(c, A64_CC_HI, next_lbl);
        uint32_t k = 0;
        while (k + 4u <= arm->len) {
            uint32_t target = (uint32_t)arm->ch[k] | ((uint32_t)arm->ch[k + 1u] << 8) |
                              ((uint32_t)arm->ch[k + 2u] << 16) | ((uint32_t)arm->ch[k + 3u] << 24);
            uint32_t fmask = (arm->fold20[k] ? 0x20u : 0u) | (arm->fold20[k + 1u] ? 0x2000u : 0u) |
                             (arm->fold20[k + 2u] ? 0x200000u : 0u) |
                             (arm->fold20[k + 3u] ? 0x20000000u : 0u);
            a64_ldr32(c, A64_X9, A64_X21, (int64_t)k);
            if (fmask != 0u) {
                a64_mov_ri32(c, A64_X10, (int32_t)fmask);
                a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
            }
            a64_mov_ri32(c, A64_X10, (int32_t)target);
            a64_cmp_rr(c, 0, A64_X9, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, next_lbl);
            k += 4u;
        }
        if (k + 2u <= arm->len) {
            uint32_t target16 = (uint32_t)arm->ch[k] | ((uint32_t)arm->ch[k + 1u] << 8);
            uint32_t fmask16 = (arm->fold20[k] ? 0x20u : 0u) | (arm->fold20[k + 1u] ? 0x2000u : 0u);
            a64_ldrh(c, A64_X9, A64_X21, (int64_t)k);
            if (fmask16 != 0u) {
                a64_mov_ri32(c, A64_X10, (int32_t)fmask16);
                a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
            }
            a64_mov_ri32(c, A64_X10, (int32_t)target16);
            a64_cmp_rr(c, 0, A64_X9, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, next_lbl);
            k += 2u;
        }
        if (k < arm->len) {
            a64_ldrb(c, A64_X9, A64_X21, (int64_t)k);
            if (arm->fold20[k]) {
                a64_mov_ri32(c, A64_X10, 0x20);
                a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
            }
            a64_cmp_ri(c, 0, A64_X9, (int32_t)arm->ch[k]);
            a64_b_cond_lbl(c, A64_CC_NE, next_lbl);
        }
        a64_add_ri(c, 1, A64_X21, A64_X21, (int64_t)arm->len);
        a64_b_lbl(c, rc->pc_labels[di->join_pc]);
        if (m + 1u < di->num_arms)
            tb_bind_label(c, next_lbl);
    }
}

static RJitEntryFn rjit_compile_8bit(const uint8_t *bc_buf, const uint8_t *entry, uint32_t bc_len,
                                     int cap_count, bool is_unicode, int is_search,
                                     const uint8_t *filter, const uint8_t *lookahead,
                                     uint8_t *out_zbt_flags)
{
    (void)bc_buf;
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
    for (uint32_t pos = 0; pos < bc_len;) {
        int op = entry[pos];
        int sz = rjit_opcode_len(entry, pos, bc_len);
        if (sz <= 0)
            goto fail;
        switch (op) {
        case REOP_invalid:
        case REOP_backward_back_reference:
        case REOP_backward_back_reference_i:
            goto fail;
        case REOP_save_start:
        case REOP_save_end:
            if (entry[pos + 1] >= (uint32_t)cap_count)
                goto fail;
            break;
        case REOP_save_reset:
            if (entry[pos + 2] >= (uint32_t)cap_count || entry[pos + 1] > entry[pos + 2])
                goto fail;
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

    rc.is_zero_bt =
        rjit_analyze_zero_bt8(&rc.zbt, entry, bc_len, cap_count, is_unicode, rc.is_target, 1);
    if (rc.is_zero_bt)
        a64_rjit_assign_zbt_slots(&rc.zbt, is_search);
    const int uses_23_24 = (!rc.is_zero_bt || rc.zbt.uses_extra_reg0);
    const int uses_25_26 = (!rc.is_zero_bt || rc.zbt.uses_extra_reg1);
    const int32_t frame_bytes =
        A64_RJIT_FRAME_BYTES +
        (rc.is_zero_bt ? (int32_t)(((rc.zbt.stack_stage_cnt + 1u) & ~1u) * 8u) : 0);

    TJitBuf *c = &rc.code;
    rc.ret_lbl = tb_new_label(c);
    rc.ret_0_lbl = tb_new_label(c);
    rc.no_match_lbl = (rc.is_zero_bt && !is_search) ? rc.ret_0_lbl : tb_new_label(c);
    rc.poll_timeout_lbl = tb_new_label(c);
    rc.grow_stack_lbl = rc.is_zero_bt ? -1 : tb_new_label(c);
    rc.save_cap_check_lbl = rc.is_zero_bt ? -1 : tb_new_label(c);
    rc.word_bm_lbl = -1;

    /* Prologue: AAPCS64 (X0=s, X1=capture, X2=cptr, X3=entry, X4=lookahead) */
    a64_bti_c(c);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -frame_bytes);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_stp64(c, A64_X19, A64_X20, A64_SP, 16);
    a64_stp64(c, A64_X21, A64_X22, A64_SP, 32);
    if (uses_23_24)
        a64_stp64(c, A64_X23, A64_X24, A64_SP, 48);
    if (uses_25_26)
        a64_stp64(c, A64_X25, A64_X26, A64_SP, 64);
    a64_stp64(c, A64_X27, A64_X28, A64_SP, 80);
    a64_str64(c, A64_X4, A64_SP, A64_RJIT_OFF_LOOKAHEAD);

    a64_mov_rr(c, 1, A64_X19, A64_X0); /* s */
    a64_mov_rr(c, 1, A64_X20, A64_X1); /* capture */
    a64_mov_rr(c, 1, A64_X21, A64_X2); /* cptr */
    a64_mov_rr(c, 1, A64_X28, A64_X3); /* entry */
    a64_ldr64(c, A64_X22, A64_X19, (int64_t)offsetof(REExecContext, cbuf_end));
    if (!rc.is_zero_bt) {
        a64_ldr64(c, A64_X25, A64_X19, (int64_t)offsetof(REExecContext, stack_buf));
        a64_mov_rr(c, 1, A64_X23, A64_X25); /* sp */
        a64_mov_rr(c, 1, A64_X24, A64_X25); /* bp */
        a64_ldr64(c, A64_X9, A64_X19, (int64_t)offsetof(REExecContext, stack_size));
        a64_add_ext64(c, A64_X26, A64_X25, A64_X9, 3); /* stack_end */
    }
    a64_ldr64(c, A64_X27, A64_X19, (int64_t)offsetof(REExecContext, cbuf));

    /* Integrated Outer Search Loop (8-Bucket 16B/Cycle NEON Nibble & Range Scanners) */
    int32_t search_scan_lbl = -1;
    int search_mandatory = 0;
    if (is_search) {
        RJitStartInfo8 si;
        RJitAnchorInfo8 ai;
        RJitTeddyInfo8 ti;
        search_scan_lbl = tb_new_label(c);
        rjit_extract_start_info8(&si, entry, bc_len, filter, is_unicode);
        rjit_extract_anchor8(&ai, entry, bc_len, is_unicode);
        rjit_extract_teddy8(&ti, entry, bc_len, is_unicode, 1);
        const int use_teddy =
            ti.ok && (!ai.ok || (ai.min_off < ai.max_off && ti.min_len >= ai.len));
        const int use_anchor = (ai.ok && !use_teddy) || use_teddy;
        search_mandatory = si.mandatory;
        int is_win_la = (lookahead != NULL && (lookahead[1] & RE_SEARCH_LOOKAHEAD_WINDOW) != 0);
        uint32_t la_cnt_h = (!is_win_la && lookahead) ? RE_SEARCH_LOOKAHEAD_COUNT(lookahead) : 0u;
        uint32_t la_step_h =
            (!is_win_la && lookahead) ? (uint32_t)(lookahead[3] - lookahead[2] + 1u) : 0u;
        int simd_ready =
            search_mandatory && (si.cnt == 0 || si.single_ch >= 0 || si.pair_ci_ch >= 0 ||
                                 si.simd_range_cnt > 0 || si.nibble_ok);
        int use_simd_over_la =
            (!use_anchor && !is_win_la && lookahead != NULL && simd_ready && la_step_h <= 4u);
        int has_lookahead = (!use_anchor && lookahead != NULL && !use_simd_over_la);
        tb_bind_label(c, search_scan_lbl);
        if (use_teddy) {
            if (!a64_rjit_emit_teddy8(&rc, &ti, &si, filter != NULL, search_scan_lbl))
                goto fail;
        } else if (ai.ok) {
            if (!a64_rjit_emit_first_last_anchor8(&rc, &ai, &si, filter != NULL, search_scan_lbl))
                goto fail;
        } else if (has_lookahead && !is_win_la) {
            /* Pure-ASM YARR/Horspool Multi-Position Search Lookahead Scanner */
            uint32_t count = RE_SEARCH_LOOKAHEAD_COUNT(lookahead);
            uint32_t from = lookahead[2], to = lookahead[3];
            uint32_t step = to - from + 1;
            uint64_t ubm[4];
            rjit_expand_search_map8(ubm, lookahead + RE_SEARCH_LOOKAHEAD_HEADER);
            int32_t la_loop = tb_new_label(c), la_step = tb_new_label(c);
            int32_t la_adv1 = tb_new_label(c), la_matched = tb_new_label(c);

            a64_sub_ri(c, 1, A64_X12, A64_X22, (int64_t)count); /* X12 = last = cbuf_end - count */
            a64_cmp_rr(c, 1, A64_X21, A64_X12);
            a64_b_cond_lbl(c, A64_CC_HI, rc.ret_0_lbl);

            tb_bind_label(c, la_loop);
            a64_ldrb(c, A64_X9, A64_X21, (int64_t)to);
            if (!rjit_emit_test_bitmap8(&rc, ubm, la_step))
                goto fail;
            for (uint32_t pi = 0; pi < count; pi++) {
                uint64_t pbm[4];
                rjit_expand_search_map8(pbm, lookahead + RE_SEARCH_LOOKAHEAD_BASE +
                                                 pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                a64_ldrb(c, A64_X9, A64_X21, (int64_t)pi);
                if (!rjit_emit_test_bitmap8(&rc, pbm, la_adv1))
                    goto fail;
            }
            a64_b_lbl(c, la_matched);

            tb_bind_label(c, la_step);
            a64_add_ri(c, 1, A64_X9, A64_X21, (int64_t)step);
            a64_cmp_rr(c, 1, A64_X9, A64_X12);
            a64_b_cond_lbl(c, A64_CC_HI, rc.ret_0_lbl);
            a64_mov_rr(c, 1, A64_X21, A64_X9);
            a64_b_lbl(c, la_loop);

            tb_bind_label(c, la_adv1);
            a64_cmp_rr(c, 1, A64_X21, A64_X12);
            a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, la_loop);

            tb_bind_label(c, la_matched);
        } else if (has_lookahead) {
            int32_t la_hit = tb_new_label(c);
            a64_mov_rr(c, 1, A64_X0, A64_X19);
            a64_ldr64(c, A64_X1, A64_SP, A64_RJIT_OFF_LOOKAHEAD);
            a64_mov_rr(c, 1, A64_X2, A64_X21);
            a64_mov_sp(c, A64_X3, A64_SP);
            a64_add_ri(c, 1, A64_X3, A64_X3, A64_RJIT_OFF_TMP_SLOT2);
            a64_call_abs(c, (uint64_t)(uintptr_t)rjit_scan_lookahead_helper);
            a64_cbnz_lbl(c, 1, A64_X0, la_hit);
            a64_ldrsw(c, A64_X0, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
            a64_b_lbl(c, rc.ret_lbl);
            tb_bind_label(c, la_hit);
            a64_mov_rr(c, 1, A64_X21, A64_X0);
        }
        if (!use_anchor && !has_lookahead && search_mandatory && si.cnt == 0) {
            a64_b_lbl(c, rc.ret_0_lbl);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.single_ch >= 0) {
            /* Gear 1: Inline NEON 16-byte/cycle CMEQ.16B + SHRN #4 + RBIT + CLZ >> 2 */
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            a64_mov_ri32(c, A64_X9, si.single_ch);
            a64_rjit_dup_v16b_w(c, A64_D0, A64_X9);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, scalar_tail);

            tb_bind_label(c, vec_loop);
            a64_rjit_ldr_q0(c, A64_D1, A64_X21);
            a64_rjit_cmeq_v16b(c, A64_D1, A64_D1, A64_D0);
            a64_rjit_shrn_v8b_4(c, A64_D1, A64_D1);
            a64_fmov_xd(c, A64_X9, A64_D1);
            a64_cbnz_lbl(c, 1, A64_X9, vec_hit);
            a64_add_ri(c, 1, A64_X21, A64_X21, 16);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

            tb_bind_label(c, scalar_tail);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            a64_cmp_ri(c, 0, A64_X9, si.single_ch);
            a64_b_cond_lbl(c, A64_CC_EQ, scan_hit);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, scalar_tail);

            tb_bind_label(c, vec_hit);
            a64_rjit_rbit64(c, A64_X9, A64_X9);
            a64_rjit_clz64(c, A64_X9, A64_X9);
            a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
            a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
            tb_bind_label(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.pair_ci_ch >= 0) {
            /* Gear 2: Inline NEON 16-byte/cycle Case-Insensitive 2-Byte (ORR.16B 0x20 + CMEQ.16B) */
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, scalar_tail);
            a64_mov_ri32(c, A64_X9, si.pair_ci_ch);
            a64_rjit_dup_v16b_w(c, A64_D0, A64_X9);
            a64_mov_ri32(c, A64_X10, 0x20);
            a64_rjit_dup_v16b_w(c, A64_D2, A64_X10);

            tb_bind_label(c, vec_loop);
            a64_rjit_ldr_q0(c, A64_D1, A64_X21);
            a64_rjit_orr_v16b(c, A64_D1, A64_D1, A64_D2);
            a64_rjit_cmeq_v16b(c, A64_D1, A64_D1, A64_D0);
            a64_rjit_shrn_v8b_4(c, A64_D1, A64_D1);
            a64_fmov_xd(c, A64_X9, A64_D1);
            a64_cbnz_lbl(c, 1, A64_X9, vec_hit);
            a64_add_ri(c, 1, A64_X21, A64_X21, 16);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

            tb_bind_label(c, scalar_tail);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            a64_mov_ri32(c, A64_X10, 0x20);
            a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X10);
            a64_cmp_ri(c, 0, A64_X9, si.pair_ci_ch);
            a64_b_cond_lbl(c, A64_CC_EQ, scan_hit);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, scalar_tail);

            tb_bind_label(c, vec_hit);
            a64_rjit_rbit64(c, A64_X9, A64_X9);
            a64_rjit_clz64(c, A64_X9, A64_X9);
            a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
            a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
            tb_bind_label(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.simd_range_cnt > 0) {
            /* Gear 3: Inline NEON 16-byte/cycle Unsigned 1..2 Byte-Range Vector Scanner:
             *   SUB.16B(V, lo) + CMHS.16B(hi - lo, V - lo) -> 0xFF on hit! */
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            const int need_fold =
                (si.simd_fold20[0] != 0) || (si.simd_range_cnt == 2 && si.simd_fold20[1] != 0);

            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, scalar_tail);

            for (int k = 0; k < si.simd_range_cnt; k++) {
                a64_mov_ri32(c, A64_X9, si.simd_lo[k]);
                a64_rjit_dup_v16b_w(c, k * 2, A64_X9);
                a64_mov_ri32(c, A64_X9, (uint32_t)(uint8_t)(si.simd_hi[k] - si.simd_lo[k]));
                a64_rjit_dup_v16b_w(c, k * 2 + 1, A64_X9);
            }
            if (need_fold) {
                a64_mov_ri32(c, A64_X9, 0x20);
                a64_rjit_dup_v16b_w(c, A64_D6, A64_X9);
            }

            tb_bind_label(c, vec_loop);
            a64_rjit_ldr_q0(c, A64_D4, A64_X21);
            if (si.simd_fold20[0]) {
                a64_rjit_orr_v16b(c, A64_D5, A64_D4, A64_D6);
                a64_rjit_sub_v16b(c, A64_D5, A64_D5, A64_D0);
            } else {
                a64_rjit_sub_v16b(c, A64_D5, A64_D4, A64_D0);
            }
            a64_rjit_cmhs_v16b(c, A64_D5, A64_D1, A64_D5);
            if (si.simd_range_cnt == 2) {
                if (si.simd_fold20[1]) {
                    a64_rjit_orr_v16b(c, A64_D7, A64_D4, A64_D6);
                    a64_rjit_sub_v16b(c, A64_D7, A64_D7, A64_D2);
                } else {
                    a64_rjit_sub_v16b(c, A64_D7, A64_D4, A64_D2);
                }
                a64_rjit_cmhs_v16b(c, A64_D7, A64_D3, A64_D7);
                a64_rjit_orr_v16b(c, A64_D5, A64_D5, A64_D7);
            }
            a64_rjit_shrn_v8b_4(c, A64_D5, A64_D5);
            a64_fmov_xd(c, A64_X9, A64_D5);
            a64_cbnz_lbl(c, 1, A64_X9, vec_hit);
            a64_add_ri(c, 1, A64_X21, A64_X21, 16);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

            tb_bind_label(c, scalar_tail);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            for (int k = 0; k < si.simd_range_cnt; k++) {
                if (si.simd_fold20[k]) {
                    a64_mov_ri32(c, A64_X11, 0x20);
                    a64_orr_rr(c, 0, A64_X10, A64_X9, A64_X11);
                } else {
                    a64_mov_rr(c, 0, A64_X10, A64_X9);
                }
                if (si.simd_lo[k] != 0)
                    a64_sub_ri(c, 0, A64_X10, A64_X10, (int64_t)si.simd_lo[k]);
                a64_cmp_ri(c, 0, A64_X10, (int64_t)(si.simd_hi[k] - si.simd_lo[k]));
                a64_b_cond_lbl(c, A64_CC_LS, scan_hit);
            }
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, scalar_tail);

            tb_bind_label(c, vec_hit);
            a64_rjit_rbit64(c, A64_X9, A64_X9);
            a64_rjit_clz64(c, A64_X9, A64_X9);
            a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
            a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
            tb_bind_label(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.nibble_ok) {
            /* Gear 4: Inline NEON 8-Bucket 8-bit Nibble Bitmask Vector Scanner (16 chars / 16B per cycle):
             *   M = TBL.16B(lut_lo, V & 0x0F) & TBL.16B(lut_hi, V >>_u8 4)
             *   CMTST.16B(M, M) + SHRN.8B #4 + FMOV + RBIT + CLZ >> 2 -> exact 1B lane offset! */
            uint64_t nbm[4];
            memcpy(nbm, si.nibble_lut, 32);
            int32_t lut_lbl = rjit_intern_bitmap(&rc, nbm);
            if (lut_lbl < 0)
                goto fail;
            int32_t vec_loop = tb_new_label(c), vec_next = tb_new_label(c),
                    scalar_tail = tb_new_label(c);
            int32_t tail_loop = tb_new_label(c), vec_hit = tb_new_label(c),
                    scan_hit = tb_new_label(c);

            a64_adr_lbl(c, A64_X12, lut_lbl);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, scalar_tail);

            a64_rjit_ldr_q0(c, A64_D0, A64_X12);         /* V0.16B = lut_lo */
            a64_rjit_ldr_q_uoff(c, A64_D1, A64_X12, 16); /* V1.16B = lut_hi */
            a64_mov_ri32(c, A64_X9, 0x0F);
            a64_rjit_dup_v16b_w(c, A64_D3, A64_X9); /* V3.16B = 16x 0x0F */
            if (si.hull_ok) {
                a64_mov_ri32(c, A64_X9, si.hull_lo);
                a64_rjit_dup_v16b_w(c, 16, A64_X9); /* V16.16B = hull_lo (volatile scratch) */
                a64_mov_ri32(c, A64_X9, si.hull_span);
                a64_rjit_dup_v16b_w(c, 17, A64_X9); /* V17.16B = hull_span (volatile scratch) */
                if (si.hull_and7f) {
                    a64_mov_ri32(c, A64_X9, 0x7F);
                    a64_rjit_dup_v16b_w(c, 18, A64_X9);
                } else if (si.hull_or20) {
                    a64_mov_ri32(c, A64_X9, 0x20);
                    a64_rjit_dup_v16b_w(c, 18, A64_X9);
                }
            }

            tb_bind_label(c, vec_loop);
            a64_rjit_ldr_q0(c, A64_D2, A64_X21);
            if (si.hull_ok) {
                int vsrc = A64_D2;
                if (si.hull_and7f) {
                    a64_rjit_and_v16b(c, A64_D4, vsrc, 18);
                    vsrc = A64_D4;
                } else if (si.hull_or20) {
                    a64_rjit_orr_v16b(c, A64_D4, vsrc, 18);
                    vsrc = A64_D4;
                }
                a64_rjit_sub_v16b(c, A64_D4, vsrc, 16);
                a64_rjit_cmhs_v16b(c, A64_D4, 17, A64_D4);
                a64_rjit_shrn_v8b_4(c, A64_D4, A64_D4);
                a64_fmov_xd(c, A64_X9, A64_D4);
                a64_cbz_lbl(c, 1, A64_X9, vec_next);
            }
            a64_rjit_and_v16b(c, A64_D4, A64_D2, A64_D3);
            a64_rjit_ushr_v16b_4(c, A64_D5, A64_D2);
            a64_rjit_tbl1_v16b(c, A64_D6, A64_D0, A64_D4);
            a64_rjit_tbl1_v16b(c, A64_D7, A64_D1, A64_D5);
            a64_rjit_and_v16b(c, A64_D6, A64_D6, A64_D7);
            a64_rjit_cmtst_v16b(c, A64_D6, A64_D6, A64_D6);
            a64_rjit_shrn_v8b_4(c, A64_D6, A64_D6);
            a64_fmov_xd(c, A64_X9, A64_D6);
            a64_cbnz_lbl(c, 1, A64_X9, vec_hit);
            tb_bind_label(c, vec_next);
            a64_add_ri(c, 1, A64_X21, A64_X21, 16);
            a64_add_ri(c, 1, A64_X9, A64_X21, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_LS, vec_loop);

            tb_bind_label(c, scalar_tail);
            if (si.nibble_exact) {
                a64_add_ri(c, 1, A64_X13, A64_X12, 16);
                tb_bind_label(c, tail_loop);
                a64_cmp_rr(c, 1, A64_X21, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
                a64_ldrb(c, A64_X9, A64_X21, 0);
                a64_rjit_ubfx_nib32(c, A64_X10, A64_X9, 0);
                a64_rjit_ldrb_reg(c, A64_X10, A64_X12, A64_X10);
                a64_lsr_ri(c, 0, A64_X9, A64_X9, 4);
                a64_rjit_ldrb_reg(c, A64_X9, A64_X13, A64_X9);
                a64_and_rr(c, 0, A64_X10, A64_X10, A64_X9);
                a64_cbnz_lbl(c, 0, A64_X10, scan_hit);
                a64_add_ri(c, 1, A64_X21, A64_X21, 1);
                a64_b_lbl(c, tail_loop);
            } else {
                int32_t tail_next = tb_new_label(c);
                tb_bind_label(c, tail_loop);
                a64_cmp_rr(c, 1, A64_X21, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
                a64_ldrb(c, A64_X9, A64_X21, 0);
                if (!rjit_emit_test_bitmap8(&rc, si.bm, tail_next))
                    goto fail;
                a64_b_lbl(c, scan_hit);
                tb_bind_label(c, tail_next);
                a64_add_ri(c, 1, A64_X21, A64_X21, 1);
                a64_b_lbl(c, tail_loop);
            }

            tb_bind_label(c, vec_hit);
            a64_rjit_rbit64(c, A64_X9, A64_X9);
            a64_rjit_clz64(c, A64_X9, A64_X9);
            a64_lsr_ri(c, 1, A64_X9, A64_X9, 2);
            a64_add_rr(c, 1, A64_X21, A64_X21, A64_X9);
            if (!si.nibble_exact) {
                int32_t fp_retry = tb_new_label(c);
                a64_ldrb(c, A64_X9, A64_X21, 0);
                if (!rjit_emit_test_bitmap8(&rc, si.bm, fp_retry))
                    goto fail;
                a64_b_lbl(c, scan_hit);
                tb_bind_label(c, fp_retry);
                a64_add_ri(c, 1, A64_X21, A64_X21, 1);
                a64_b_lbl(c, search_scan_lbl);
            }
            tb_bind_label(c, scan_hit);
        } else if (has_lookahead && filter) {
            int32_t flt_ok = tb_new_label(c), flt_miss = tb_new_label(c);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, flt_ok);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(&rc, si.bm, flt_miss))
                goto fail;
            a64_b_lbl(c, flt_ok);
            tb_bind_label(c, flt_miss);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, search_scan_lbl);
            tb_bind_label(c, flt_ok);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.cnt < 256) {
            int32_t sc_hit = tb_new_label(c), sc_next = tb_new_label(c);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(&rc, si.bm, sc_next))
                goto fail;
            a64_b_lbl(c, sc_hit);
            tb_bind_label(c, sc_next);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, search_scan_lbl);
            tb_bind_label(c, sc_hit);
        }
        if (use_simd_over_la && si.cnt > 0 && la_cnt_h > 1u) {
            int32_t la_ok = tb_new_label(c), la_miss = tb_new_label(c);
            a64_add_ri(c, 1, A64_X9, A64_X21, (int64_t)la_cnt_h);
            a64_cmp_rr(c, 1, A64_X9, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HI, rc.ret_0_lbl);
            for (uint32_t pi = 1u; pi < la_cnt_h; pi++) {
                uint64_t pbm[4];
                rjit_expand_search_map8(pbm, lookahead + RE_SEARCH_LOOKAHEAD_BASE +
                                                 pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                a64_ldrb(c, A64_X9, A64_X21, (int64_t)pi);
                if (!rjit_emit_test_bitmap8(&rc, pbm, la_miss))
                    goto fail;
            }
            a64_b_lbl(c, la_ok);
            tb_bind_label(c, la_miss);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_b_lbl(c, search_scan_lbl);
            tb_bind_label(c, la_ok);
        }
        if (rc.is_zero_bt)
            a64_rjit_emit_zbt_cand_init(&rc, 1);
        else
            a64_str64(c, A64_X21, A64_SP, A64_RJIT_OFF_SEARCH_CPTR);
    } else if (rc.is_zero_bt) {
        a64_rjit_emit_zbt_cand_init(&rc, 0);
    }

    const int32_t zbt_outer_no_match_lbl = rc.no_match_lbl;
    int32_t zbt_neg_la_fail_lbl = -1;

    /* Main single-pass bytecode compilation loop */
    for (uint32_t pos = 0; pos < bc_len;) {
        if (rc.pc_labels[pos] >= 0)
            tb_bind_label(c, rc.pc_labels[pos]);

        int op = entry[pos];
        int sz = rjit_opcode_len(entry, pos, bc_len);

        /* Multi-char REOP_char literal fusion (2..4 consecutive 8-bit chars) */
        if (op == REOP_char) {
            uint32_t ch0 = get_u16(entry + pos + 1);
            if (ch0 >= 256) {
                a64_b_lbl(c, rc.no_match_lbl);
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
                a64_add_ri(c, 1, A64_X9, A64_X21, 4);
                a64_cmp_rr(c, 1, A64_X9, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HI, rc.no_match_lbl);
                a64_ldr32(c, A64_X9, A64_X21, 0);
                a64_mov_ri32(c, A64_X10, (int32_t)imm32);
                a64_cmp_rr(c, 0, A64_X9, A64_X10);
                a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
                a64_add_ri(c, 1, A64_X21, A64_X21, 4);
                pos = scan;
                continue;
            }
            if (lit_len >= 2) {
                uint16_t imm16;
                memcpy(&imm16, lit, 2);
                a64_add_ri(c, 1, A64_X9, A64_X21, (int64_t)lit_len);
                a64_cmp_rr(c, 1, A64_X9, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HI, rc.no_match_lbl);
                a64_ldrh(c, A64_X9, A64_X21, 0);
                a64_mov_ri32(c, A64_X10, (int32_t)imm16);
                a64_cmp_rr(c, 0, A64_X9, A64_X10);
                a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
                if (lit_len == 3) {
                    a64_ldrb(c, A64_X9, A64_X21, 2);
                    a64_cmp_ri(c, 0, A64_X9, (int32_t)lit[2]);
                    a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
                }
                a64_add_ri(c, 1, A64_X21, A64_X21, (int64_t)lit_len);
                pos = scan;
                continue;
            }
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.no_match_lbl);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            a64_cmp_ri(c, 0, A64_X9, (int32_t)ch0);
            a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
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
                a64_add_ri(c, 1, A64_X9, A64_X21, (int64_t)count);
                a64_cmp_rr(c, 1, A64_X9, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HI, rc.no_match_lbl);
                for (uint32_t pi = 0; pi < count; pi++) {
                    uint64_t pbm[4];
                    rjit_expand_search_map8(pbm, slm + RE_SEARCH_LOOKAHEAD_BASE +
                                                     pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                    a64_ldrb(c, A64_X9, A64_X21, (int64_t)pi);
                    if (!rjit_emit_test_bitmap8(&rc, pbm, rc.no_match_lbl))
                        goto fail;
                }
                break;
            }
            a64_mov_rr(c, 1, A64_X0, A64_X19);
            a64_add_ri(c, 1, A64_X1, A64_X28, (int64_t)pos);
            a64_mov_rr(c, 1, A64_X2, A64_X21);
            a64_call_abs(c, (uint64_t)(uintptr_t)rjit_search_lookahead_helper);
            a64_cmp_ri(c, 1, A64_X0, 0);
            a64_b_cond_lbl(c, A64_CC_LT, rc.ret_lbl);
            a64_b_cond_lbl(c, A64_CC_EQ, rc.no_match_lbl);
            break;
        }

        case REOP_match:
            if (rc.is_zero_bt)
                a64_rjit_emit_zbt_commit(&rc);
            a64_mov_ri32(c, A64_X0, 1);
            a64_b_lbl(c, rc.ret_lbl);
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
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.no_match_lbl);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            if (!rjit_emit_test_bitmap8(&rc, bm, rc.no_match_lbl))
                goto fail;
            break;
        }

        case REOP_any:
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.no_match_lbl);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            break;

        case REOP_prev:
            a64_cmp_rr(c, 1, A64_X21, A64_X27);
            a64_b_cond_lbl(c, A64_CC_EQ, rc.no_match_lbl);
            a64_sub_ri(c, 1, A64_X21, A64_X21, 1);
            break;

        case REOP_line_start:
            a64_cmp_rr(c, 1, A64_X21, A64_X27);
            a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
            break;

        case REOP_line_start_m: {
            int32_t ok_lbl = tb_new_label(c);
            a64_cmp_rr(c, 1, A64_X21, A64_X27);
            a64_b_cond_lbl(c, A64_CC_EQ, ok_lbl);
            a64_ldrb(c, A64_X9, A64_X21, -1);
            a64_cmp_ri(c, 0, A64_X9, '\n');
            a64_b_cond_lbl(c, A64_CC_EQ, ok_lbl);
            a64_cmp_ri(c, 0, A64_X9, '\r');
            a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
            tb_bind_label(c, ok_lbl);
            break;
        }

        case REOP_line_end:
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
            break;

        case REOP_line_end_m: {
            int32_t ok_lbl = tb_new_label(c);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_EQ, ok_lbl);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            a64_cmp_ri(c, 0, A64_X9, '\n');
            a64_b_cond_lbl(c, A64_CC_EQ, ok_lbl);
            a64_cmp_ri(c, 0, A64_X9, '\r');
            a64_b_cond_lbl(c, A64_CC_NE, rc.no_match_lbl);
            tb_bind_label(c, ok_lbl);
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
            a64_movz(c, 0, A64_X13, 0, 0);
            a64_cmp_rr(c, 1, A64_X21, A64_X27);
            a64_b_cond_lbl(c, A64_CC_EQ, prev_done);
            a64_ldrb(c, A64_X9, A64_X21, -1);
            a64_adr_lbl(c, A64_X10, rc.word_bm_lbl);
            a64_lsr_ri(c, 0, A64_X11, A64_X9, 6);
            a64_add_ext64(c, A64_X10, A64_X10, A64_X11, 3);
            a64_ldr64(c, A64_X11, A64_X10, 0);
            a64_lsrv_rr(c, 1, A64_X13, A64_X11, A64_X9);
            a64_ubfm(c, 0, A64_X13, A64_X13, 0, 0);
            tb_bind_label(c, prev_done);

            a64_movz(c, 0, A64_X14, 0, 0);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, cur_done);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            a64_adr_lbl(c, A64_X10, rc.word_bm_lbl);
            a64_lsr_ri(c, 0, A64_X11, A64_X9, 6);
            a64_add_ext64(c, A64_X10, A64_X10, A64_X11, 3);
            a64_ldr64(c, A64_X11, A64_X10, 0);
            a64_lsrv_rr(c, 1, A64_X14, A64_X11, A64_X9);
            a64_ubfm(c, 0, A64_X14, A64_X14, 0, 0);
            tb_bind_label(c, cur_done);

            a64_eor_rr(c, 0, A64_X13, A64_X13, A64_X14);
            if (is_boundary)
                a64_cbz_lbl(c, 0, A64_X13, rc.no_match_lbl);
            else
                a64_cbnz_lbl(c, 0, A64_X13, rc.no_match_lbl);
            break;
        }

        case REOP_goto: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            if ((uint32_t)tgt <= pos) {
                a64_rjit_poll_or_jump(&rc, rc.pc_labels[tgt], 0);
            } else {
                a64_b_lbl(c, rc.pc_labels[tgt]);
            }
            break;
        }

        case REOP_split_goto_first:
        case REOP_split_next_first: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            /* 16B/Cycle NEON 16B Single-Atom Greedy Quantifier (X+, X*, and X{0,n}) */
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc,
                                           &q_exit_pc, &q_min, &q_max)) {
                if (!a64_rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                                 is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc, &q_exit_pc,
                                         &q_min, &q_max)) {
                int lq_handled = 0;
                if (!a64_rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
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
                a64_cmp_rr(c, 1, A64_X21, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HS, skip_opt);
                if (entry[q_atom_pc] != REOP_any) {
                    uint64_t obm[4];
                    rjit_build_bitmap8(obm, entry, q_atom_pc, entry[q_atom_pc], is_unicode);
                    a64_ldrb(c, A64_X9, A64_X21, 0);
                    if (!rjit_emit_test_bitmap8(&rc, obm, skip_opt))
                        goto fail;
                }
                a64_add_ri(c, 1, A64_X21, A64_X21, 1);
                tb_bind_label(c, skip_opt);
                pos = q_exit_pc;
                continue;
            }
            {
                RJitLitDiamond8 di;
                if (rjit_match_lit_diamond8(&di, entry, bc_len, pos, op, is_unicode)) {
                    a64_rjit_emit_lit_diamond8(&rc, &di);
                    pos = di.join_pc;
                    continue;
                }
            }
            /* Forward literal peek */
            if ((uint32_t)tgt > pos) {
                uint32_t probe = (op == REOP_split_next_first) ? fall : (uint32_t)tgt;
                if (probe + 2 < bc_len && entry[probe] == REOP_save_start)
                    probe += 2;
                if (probe + 3 <= bc_len && entry[probe] == REOP_char) {
                    uint32_t pch = get_u16(entry + probe + 1);
                    if (pch < 256) {
                        int32_t do_split = tb_new_label(c);
                        a64_cmp_rr(c, 1, A64_X21, A64_X22);
                        a64_b_cond_lbl(c, A64_CC_HS, do_split);
                        a64_ldrb(c, A64_X9, A64_X21, 0);
                        a64_cmp_ri(c, 0, A64_X9, (int32_t)pch);
                        a64_b_cond_lbl(c, A64_CC_EQ, do_split);
                        a64_b_lbl(c, (op == REOP_split_next_first) ? rc.pc_labels[tgt]
                                                                   : rc.pc_labels[fall]);
                        tb_bind_label(c, do_split);
                    }
                }
            }
            int32_t retry_lbl =
                (op == REOP_split_goto_first) ? rc.pc_labels[fall] : rc.pc_labels[tgt];
            rjit_emit_push_split(&rc, retry_lbl);
            if (op == REOP_split_goto_first)
                a64_b_lbl(c, rc.pc_labels[tgt]);
            break;
        }

        case REOP_split_guard_goto_first:
        case REOP_split_guard_next_first: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc,
                                           &q_exit_pc, &q_min, &q_max)) {
                if (!a64_rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                                 is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc, &q_exit_pc,
                                         &q_min, &q_max)) {
                int lq_handled = 0;
                if (!a64_rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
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
                a64_cmp_rr(c, 1, A64_X21, A64_X22);
                a64_b_cond_lbl(c, A64_CC_HS, skip_opt);
                if (entry[q_atom_pc] != REOP_any) {
                    uint64_t obm[4];
                    rjit_build_bitmap8(obm, entry, q_atom_pc, entry[q_atom_pc], is_unicode);
                    a64_ldrb(c, A64_X9, A64_X21, 0);
                    if (!rjit_emit_test_bitmap8(&rc, obm, skip_opt))
                        goto fail;
                }
                a64_add_ri(c, 1, A64_X21, A64_X21, 1);
                tb_bind_label(c, skip_opt);
                pos = q_exit_pc;
                continue;
            }
            {
                RJitLitDiamond8 di;
                if (rjit_match_lit_diamond8(&di, entry, bc_len, pos, op, is_unicode)) {
                    a64_rjit_emit_lit_diamond8(&rc, &di);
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
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, skip_push);
            a64_ldrb(c, A64_X9, A64_X21, 0);
            if (!rjit_emit_test_bitmap8(&rc, bm, skip_push))
                goto fail;
            rjit_emit_push_split(&rc, retry_lbl);
            if (op == REOP_split_guard_goto_first) {
                a64_b_lbl(c, rc.pc_labels[tgt]);
                tb_bind_label(c, skip_push);
                a64_rjit_poll_or_jump(&rc, rc.pc_labels[tgt], 0);
            } else {
                int32_t done_sg = tb_new_label(c);
                a64_b_lbl(c, done_sg);
                tb_bind_label(c, skip_push);
                a64_rjit_poll_or_jump(&rc, done_sg, 0);
                tb_bind_label(c, done_sg);
            }
            break;
        }

        case REOP_save_start:
        case REOP_save_end: {
            uint32_t idx = 2u * entry[pos + 1] + (uint32_t)(op - REOP_save_start);
            if (rc.is_zero_bt)
                a64_rjit_emit_zbt_save(&rc, idx);
            else
                rjit_emit_save_capture(&rc, idx, A64_X21, 0);
            break;
        }

        case REOP_save_reset: {
            uint32_t v1 = entry[pos + 1], v2 = entry[pos + 2];
            if (rc.is_zero_bt) {
                a64_rjit_emit_zbt_reset(&rc, v1, v2);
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
                if (!a64_rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                                 is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_set_bc(entry, bc_len, pos, &q_atom_pc, &q_exit_pc, &q_min,
                                       &q_max)) {
                int lq_handled = 0;
                if (!a64_rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                               is_unicode, q_min, q_max, q_exit_pc, &lq_handled))
                    goto fail;
                if (lq_handled) {
                    pos = q_exit_pc;
                    continue;
                }
            }
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            uint32_t val = get_u32(entry + pos + 2);
            a64_mov_ri64(c, A64_X13, (uint64_t)val);
            if (rc.is_zero_bt)
                a64_str64(c, A64_X13, A64_X20, (int64_t)(idx * 8u));
            else
                rjit_emit_save_capture_check(&rc, idx, A64_X13);
            break;
        }

        case REOP_loop: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            int32_t tgt = rjit_branch_target(entry, pos, op);
            int32_t loop_done = tb_new_label(c);
            a64_ldr64(c, A64_X13, A64_X20, (int64_t)(idx * 8u));
            a64_sub_ri(c, 1, A64_X13, A64_X13, 1);
            if (rc.is_zero_bt)
                a64_str64(c, A64_X13, A64_X20, (int64_t)(idx * 8u));
            else
                rjit_emit_save_capture_check(&rc, idx, A64_X13);
            a64_cbz_lbl(c, 1, A64_X13, loop_done);
            a64_rjit_poll_or_jump(&rc, rc.pc_labels[tgt], 0);
            tb_bind_label(c, loop_done);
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

            a64_ldr64(c, A64_X13, A64_X20, (int64_t)(idx * 8u));
            a64_sub_ri(c, 1, A64_X13, A64_X13, 1);
            rjit_emit_save_capture_check(&rc, idx, A64_X13);
            a64_mov_ri32(c, A64_X10, (int32_t)limit);
            a64_cmp_rr(c, 0, A64_X13, A64_X10);
            a64_b_cond_lbl(c, A64_CC_LS, le_limit);
            a64_rjit_poll_or_jump(&rc, rc.pc_labels[tgt], 0);

            tb_bind_label(c, le_limit);
            if (is_chk) {
                int32_t adv_ok = tb_new_label(c);
                a64_mov_ri32(c, A64_X10, (int32_t)limit);
                a64_cmp_rr(c, 0, A64_X13, A64_X10);
                a64_b_cond_lbl(c, A64_CC_EQ, adv_ok);
                a64_ldr64(c, A64_X10, A64_X20, (int64_t)((idx + 1u) * 8u));
                a64_cmp_rr(c, 1, A64_X21, A64_X10);
                a64_b_cond_lbl(c, A64_CC_EQ, rc.no_match_lbl);
                tb_bind_label(c, adv_ok);
            }
            a64_cbz_lbl(c, 0, A64_X13, done_lbl);
            rjit_emit_push_split(&rc, is_next ? rc.pc_labels[tgt] : rc.pc_labels[fall]);
            if (!is_next)
                a64_b_lbl(c, rc.pc_labels[tgt]);
            tb_bind_label(c, done_lbl);
            break;
        }

        case REOP_set_char_pos: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            if (rc.is_zero_bt)
                a64_str64(c, A64_X21, A64_X20, (int64_t)(idx * 8u));
            else
                rjit_emit_save_capture_check(&rc, idx, A64_X21);
            break;
        }

        case REOP_lookahead:
        case REOP_negative_lookahead: {
            if (rc.is_zero_bt) {
                a64_str64(c, A64_X21, A64_SP, A64_RJIT_OFF_TMP_BP);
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
            a64_adr_lbl(c, A64_X9, rc.pc_labels[tgt]);
            a64_stp64(c, A64_X9, A64_X21, A64_X23, 0);
            a64_sub_rr(c, 1, A64_X9, A64_X24, A64_X25);
            a64_mov_ri64(c, A64_X10, type << RJIT_BP_TYPE_SHIFT);
            a64_orr_rr(c, 1, A64_X9, A64_X9, A64_X10);
            a64_str64(c, A64_X9, A64_X23, 16);
            a64_add_ri(c, 1, A64_X23, A64_X23, 24);
            a64_mov_rr(c, 1, A64_X24, A64_X23);
            break;
        }

        case REOP_lookahead_match: {
            if (rc.is_zero_bt) {
                a64_ldr64(c, A64_X21, A64_SP, A64_RJIT_OFF_TMP_BP);
                break;
            }
            a64_stp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
            a64_str64(c, A64_X21, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
            a64_mov_rr(c, 1, A64_X0, A64_X19);
            a64_mov_sp(c, A64_X1, A64_SP);
            a64_add_ri(c, 1, A64_X1, A64_X1, A64_RJIT_OFF_TMP_SP);
            a64_add_ri(c, 1, A64_X2, A64_X1, 8);
            a64_add_ri(c, 1, A64_X3, A64_X1, 16);
            a64_call_abs(c, (uint64_t)(uintptr_t)rjit_lookahead_match_helper);
            a64_ldp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
            a64_ldr64(c, A64_X21, A64_SP, A64_RJIT_OFF_TMP_SLOT2);
            a64_br(c, A64_X0);
            break;
        }

        case REOP_negative_lookahead_match: {
            if (rc.is_zero_bt) {
                rc.no_match_lbl = zbt_outer_no_match_lbl;
                a64_b_lbl(c, zbt_outer_no_match_lbl);
                tb_bind_label(c, zbt_neg_la_fail_lbl);
                zbt_neg_la_fail_lbl = -1;
                a64_ldr64(c, A64_X21, A64_SP, A64_RJIT_OFF_TMP_BP);
                break;
            }
            a64_stp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
            a64_mov_rr(c, 1, A64_X0, A64_X19);
            a64_mov_rr(c, 1, A64_X1, A64_X20);
            a64_mov_sp(c, A64_X2, A64_SP);
            a64_add_ri(c, 1, A64_X2, A64_X2, A64_RJIT_OFF_TMP_SP);
            a64_add_ri(c, 1, A64_X3, A64_X2, 8);
            a64_call_abs(c, (uint64_t)(uintptr_t)rjit_neg_lookahead_match_helper);
            a64_ldp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
            a64_b_lbl(c, rc.no_match_lbl);
            break;
        }

        case REOP_back_reference:
        case REOP_back_reference_i: {
            a64_mov_rr(c, 1, A64_X0, A64_X19);
            a64_mov_rr(c, 1, A64_X1, A64_X20);
            a64_mov_rr(c, 1, A64_X2, A64_X21);
            a64_add_ri(c, 1, A64_X3, A64_X28, (int64_t)pos);
            a64_mov_ri32(c, A64_X4, (op == REOP_back_reference_i) ? 1 : 0);
            a64_call_abs(c, (uint64_t)(uintptr_t)rjit_backref8_helper);
            a64_cbz_lbl(c, 1, A64_X0, rc.no_match_lbl);
            a64_mov_rr(c, 1, A64_X21, A64_X0);
            break;
        }

        case REOP_check_advance: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            a64_ldr64(c, A64_X9, A64_X20, (int64_t)(idx * 8u));
            a64_cmp_rr(c, 1, A64_X21, A64_X9);
            a64_b_cond_lbl(c, A64_CC_EQ, rc.no_match_lbl);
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
            tb_bind_label(c, rc.no_match_lbl);
            a64_mov_rr(c, 1, A64_X21, A64_X25); /* saved_search_cptr directly from GPR X25 */
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_rjit_poll_or_jump(&rc, search_scan_lbl, 0);
        }
    } else {
        tb_bind_label(c, rc.no_match_lbl);
        int32_t undo_loop = tb_new_label(c), pop_state = tb_new_label(c);
        int32_t at_root = tb_new_label(c);
        tb_bind_label(c, undo_loop);
        a64_cmp_rr(c, 1, A64_X23, A64_X24);
        a64_b_cond_lbl(c, A64_CC_LS, pop_state);
        a64_sub_ri(c, 1, A64_X23, A64_X23, 16);
        a64_ldr32(c, A64_X9, A64_X23, 0);
        a64_ldr64(c, A64_X10, A64_X23, 8);
        a64_add_ext64(c, A64_X9, A64_X20, A64_X9, 3);
        a64_str64(c, A64_X10, A64_X9, 0);
        a64_b_lbl(c, undo_loop);

        tb_bind_label(c, pop_state);
        a64_cmp_rr(c, 1, A64_X24, A64_X25);
        a64_b_cond_lbl(c, A64_CC_EQ, is_search ? at_root : rc.ret_0_lbl);
        a64_sub_ri(c, 1, A64_X23, A64_X23, 24);
        a64_ldp64(c, A64_X15, A64_X21, A64_X23, 0); /* X15 = retry addr, X21 = cptr */
        a64_ldr64(c, A64_X9, A64_X23, 16);
        a64_lsr_ri(c, 1, A64_X10, A64_X9, RJIT_BP_TYPE_SHIFT);
        a64_ubfm(c, 1, A64_X9, A64_X9, 0, RJIT_BP_TYPE_SHIFT - 1u);
        a64_add_rr(c, 1, A64_X24, A64_X25, A64_X9);
        a64_cmp_ri(c, 0, A64_X10, RE_EXEC_STATE_LOOKAHEAD);
        a64_b_cond_lbl(c, A64_CC_EQ, rc.no_match_lbl);
        a64_ldr32(c, A64_X9, A64_X19, (int64_t)offsetof(REExecContext, interrupt_counter));
        a64_subs_ri32(c, A64_X9, A64_X9, 1);
        a64_str32(c, A64_X9, A64_X19, (int64_t)offsetof(REExecContext, interrupt_counter));
        a64_b_cond_lbl(c, A64_CC_LE, rc.poll_timeout_lbl);
        a64_br(c, A64_X15);

        if (is_search) {
            tb_bind_label(c, at_root);
            a64_ldr64(c, A64_X21, A64_SP, A64_RJIT_OFF_SEARCH_CPTR);
            a64_cmp_rr(c, 1, A64_X21, A64_X22);
            a64_b_cond_lbl(c, A64_CC_HS, rc.ret_0_lbl);
            a64_add_ri(c, 1, A64_X21, A64_X21, 1);
            a64_rjit_poll_or_jump(&rc, search_scan_lbl, 0);
        }
    }

    /* Shared Timeout Poll Cold Stub (input: X15 = native resume target) */
    tb_bind_label(c, rc.poll_timeout_lbl);
    a64_str64(c, A64_X15, A64_SP, A64_RJIT_OFF_RESUME);
    a64_mov_rr(c, 1, A64_X0, A64_X19);
    a64_call_abs(c, (uint64_t)(uintptr_t)rjit_poll_timeout_helper);
    a64_cbnz_lbl(c, 1, A64_X0, rc.ret_lbl);
    a64_ldr64(c, A64_X15, A64_SP, A64_RJIT_OFF_RESUME);
    a64_br(c, A64_X15);

    if (!rc.is_zero_bt) {
        /* Shared Stack Realloc Cold Stub (input: W14 = need_elems, X15 = native resume target) */
        tb_bind_label(c, rc.grow_stack_lbl);
        a64_str64(c, A64_X15, A64_SP, A64_RJIT_OFF_RESUME);
        a64_stp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
        a64_mov_rr(c, 1, A64_X0, A64_X19);
        a64_mov_sp(c, A64_X1, A64_SP);
        a64_add_ri(c, 1, A64_X1, A64_X1, A64_RJIT_OFF_TMP_SP);
        a64_add_ri(c, 1, A64_X2, A64_X1, 8);
        a64_uxtw(c, A64_X3, A64_X14);
        a64_call_abs(c, (uint64_t)(uintptr_t)rjit_grow_stack);
        a64_cbnz_lbl(c, 1, A64_X0, rc.ret_lbl);
        a64_ldp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
        a64_ldr64(c, A64_X25, A64_X19, (int64_t)offsetof(REExecContext, stack_buf));
        a64_ldr64(c, A64_X9, A64_X19, (int64_t)offsetof(REExecContext, stack_size));
        a64_add_ext64(c, A64_X26, A64_X25, A64_X9, 3);
        a64_ldr64(c, A64_X15, A64_SP, A64_RJIT_OFF_RESUME);
        a64_br(c, A64_X15);

        /* Shared SAVE_CAPTURE_CHECK Subroutine (X13 = new_val, W14 = idx, X15 = resume target) */
        tb_bind_label(c, rc.save_cap_check_lbl);
        {
            int32_t scan_loop = tb_new_label(c), do_push = tb_new_label(c);
            int32_t push_ok = tb_new_label(c), write_val = tb_new_label(c);
            a64_mov_rr(c, 1, A64_X10, A64_X23);
            tb_bind_label(c, scan_loop);
            a64_cmp_rr(c, 1, A64_X10, A64_X24);
            a64_b_cond_lbl(c, A64_CC_LS, do_push);
            a64_sub_ri(c, 1, A64_X10, A64_X10, 16);
            a64_ldr32(c, A64_X9, A64_X10, 0);
            a64_cmp_rr(c, 0, A64_X9, A64_X14);
            a64_b_cond_lbl(c, A64_CC_EQ, write_val);
            a64_b_lbl(c, scan_loop);

            tb_bind_label(c, do_push);
            a64_add_ri(c, 1, A64_X9, A64_X23, 16);
            a64_cmp_rr(c, 1, A64_X9, A64_X26);
            a64_b_cond_lbl(c, A64_CC_LS, push_ok);

            /* Spill X13 (new_val), X14 (idx), X15 (resume) across rjit_grow_stack */
            a64_str64(c, A64_X15, A64_SP, A64_RJIT_OFF_RESUME);
            a64_stp64(c, A64_X13, A64_X14, A64_SP, A64_RJIT_OFF_SAVED_VAL);
            a64_stp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
            a64_mov_rr(c, 1, A64_X0, A64_X19);
            a64_mov_sp(c, A64_X1, A64_SP);
            a64_add_ri(c, 1, A64_X1, A64_X1, A64_RJIT_OFF_TMP_SP);
            a64_add_ri(c, 1, A64_X2, A64_X1, 8);
            a64_mov_ri32(c, A64_X3, 2);
            a64_call_abs(c, (uint64_t)(uintptr_t)rjit_grow_stack);
            a64_cbnz_lbl(c, 1, A64_X0, rc.ret_lbl);
            a64_ldp64(c, A64_X23, A64_X24, A64_SP, A64_RJIT_OFF_TMP_SP);
            a64_ldr64(c, A64_X25, A64_X19, (int64_t)offsetof(REExecContext, stack_buf));
            a64_ldr64(c, A64_X9, A64_X19, (int64_t)offsetof(REExecContext, stack_size));
            a64_add_ext64(c, A64_X26, A64_X25, A64_X9, 3);
            a64_ldr64(c, A64_X15, A64_SP, A64_RJIT_OFF_RESUME);
            a64_ldp64(c, A64_X13, A64_X14, A64_SP, A64_RJIT_OFF_SAVED_VAL);

            tb_bind_label(c, push_ok);
            a64_uxtw(c, A64_X9, A64_X14);
            a64_add_ext64(c, A64_X10, A64_X20, A64_X9, 3);
            a64_ldr64(c, A64_X11, A64_X10, 0);
            a64_stp64(c, A64_X9, A64_X11, A64_X23, 0);
            a64_add_ri(c, 1, A64_X23, A64_X23, 16);

            tb_bind_label(c, write_val);
            a64_uxtw(c, A64_X9, A64_X14);
            a64_add_ext64(c, A64_X10, A64_X20, A64_X9, 3);
            a64_str64(c, A64_X13, A64_X10, 0);
            a64_br(c, A64_X15);
        }
    } /* !rc.is_zero_bt */

    /* Return 0 & Epilogue */
    tb_bind_label(c, rc.ret_0_lbl);
    a64_movz(c, 1, A64_X0, 0, 0);
    tb_bind_label(c, rc.ret_lbl);
    a64_ldp64(c, A64_X27, A64_X28, A64_SP, 80);
    if (uses_25_26)
        a64_ldp64(c, A64_X25, A64_X26, A64_SP, 64);
    if (uses_23_24)
        a64_ldp64(c, A64_X23, A64_X24, A64_SP, 48);
    a64_ldp64(c, A64_X21, A64_X22, A64_SP, 32);
    a64_ldp64(c, A64_X19, A64_X20, A64_SP, 16);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, frame_bytes);
    a64_ret(c);

    /* Emit 16-byte aligned 256-bit constant bitmaps after code inside same RX allocation */
    while (c->len & 15u)
        a64_brk(c, 0);
    for (uint32_t i = 0; i < rc.bitmap_cnt; i++) {
        tb_bind_label(c, rc.bitmaps[i].lbl);
        for (int w = 0; w < 4; w++)
            tb_u64(c, rc.bitmaps[i].bm[w]);
    }

    if (c->len > 24576u || !tb_link(c))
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
