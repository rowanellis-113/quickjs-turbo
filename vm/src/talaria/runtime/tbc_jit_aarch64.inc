/*
 * Talaria TBC v1 Tier-B Microsecond In-Process W^X Native Machine-Code Lowering (ARM64 / AArch64)
 *
 * Included directly by tbc_runtime.c after tbc_jit_wx.inc. Targets AAPCS64 across:
 *   - Linux ARM64 (LINUX_AARCH64)
 *   - macOS Apple Silicon (MACOS_ARM64, MAP_JIT + APRR)
 *   - Android ARM64 (ANDROID_ARM64)
 *   - Windows ARM64 (_M_ARM64)
 *
 * Register Convention (X18 platform register is strictly untouched):
 *   - Callee-saved bases:
 *       X19 = ef           (TbcExecFrame *)
 *       X20 = ef->ri       (int32_t *)
 *       X21 = ef->rf       (double *)
 *       X22 = ef->rs       (TlrSeqDesc **)
 *       X23 = ef->f64_pool (const double *)
 *   - Pinned hot virtual registers (caller-saved, synced around slow C helper calls):
 *       ri[0..4]  -> W9..W13
 *       rf[0..13] -> D16..D29
 *   - Scratch registers:
 *       X0..X7 (W0..W7), X14, X15, X16 (IP0), X17 (IP1), D0, D1, D2
 */

#if TBC_HAS_NATIVE_JIT && (defined(__aarch64__) || defined(_M_ARM64))

#define TBC_A64_PIN_I32 5u
#define TBC_A64_PIN_F64 14u

enum {
    TBC_A64_X0 = 0,
    TBC_A64_X1 = 1,
    TBC_A64_X2 = 2,
    TBC_A64_X3 = 3,
    TBC_A64_X4 = 4,
    TBC_A64_X5 = 5,
    TBC_A64_X6 = 6,
    TBC_A64_X7 = 7,
    TBC_A64_X9 = 9,
    TBC_A64_X10 = 10,
    TBC_A64_X11 = 11,
    TBC_A64_X12 = 12,
    TBC_A64_X13 = 13,
    TBC_A64_X14 = 14,
    TBC_A64_X15 = 15,
    TBC_A64_IP0 = 16,
    TBC_A64_IP1 = 17,
    /* X18 (18) is strictly reserved across Darwin, Windows ARM64, and Android SCS */
    TBC_A64_EF = 19,
    TBC_A64_RI = 20,
    TBC_A64_RF = 21,
    TBC_A64_RS = 22,
    TBC_A64_FP64 = 23,
    TBC_A64_X24 = 24,
    TBC_A64_FP = 29,
    TBC_A64_LR = 30,
    TBC_A64_SP = 31,
    TBC_A64_XZR = 31
};

enum {
    TBC_A64_CC_EQ = 0x0,
    TBC_A64_CC_NE = 0x1,
    TBC_A64_CC_HS = 0x2,
    TBC_A64_CC_LO = 0x3,
    TBC_A64_CC_MI = 0x4,
    TBC_A64_CC_PL = 0x5,
    TBC_A64_CC_VS = 0x6,
    TBC_A64_CC_VC = 0x7,
    TBC_A64_CC_HI = 0x8,
    TBC_A64_CC_LS = 0x9,
    TBC_A64_CC_GE = 0xA,
    TBC_A64_CC_LT = 0xB,
    TBC_A64_CC_GT = 0xC,
    TBC_A64_CC_LE = 0xD
};

typedef struct TbcA64Patch {
    uint32_t code_pos; /* byte offset of 32-bit branch instruction */
    uint16_t kind;     /* 0 = target TBC pc, 1 = deopt, 2 = exc, 3 = ret_ok */
    uint16_t is_b26;   /* 1 = unconditional B (imm26), 0 = B.cond / CBZ / CBNZ (imm19) */
    uint32_t target_pc;
} TbcA64Patch;

typedef struct TbcA64Buf {
    uint8_t *buf;
    uint32_t len;
    uint32_t cap;
    TbcA64Patch *patches;
    uint32_t patch_cnt;
    uint32_t patch_cap;
    uint8_t n_pin_i;
    uint8_t n_pin_f;
    bool oom;
} TbcA64Buf;

static inline bool tbc_a64_ensure(TbcA64Buf *jb, uint32_t extra)
{
    if (TLR_UNLIKELY(jb->oom))
        return false;
    if (jb->len + extra <= jb->cap)
        return true;
    uint32_t ncap = jb->cap ? jb->cap * 2u : 1024u;
    while (ncap < jb->len + extra)
        ncap *= 2u;
    uint8_t *nb = (uint8_t *)realloc(jb->buf, ncap);
    if (!nb) {
        jb->oom = true;
        return false;
    }
    jb->buf = nb;
    jb->cap = ncap;
    return true;
}

static inline void tbc_a64_u32(TbcA64Buf *jb, uint32_t insn)
{
    if (tbc_a64_ensure(jb, 4u)) {
        memcpy(jb->buf + jb->len, &insn, 4u);
        jb->len += 4u;
    }
}

static inline void tbc_a64_add_patch(TbcA64Buf *jb, uint32_t pos, uint16_t kind, uint16_t is_b26,
                                     uint32_t target_pc)
{
    if (TLR_UNLIKELY(jb->oom))
        return;
    if (jb->patch_cnt >= jb->patch_cap) {
        uint32_t ncap = jb->patch_cap ? jb->patch_cap * 2u : 64u;
        TbcA64Patch *np = (TbcA64Patch *)realloc(jb->patches, (size_t)ncap * sizeof(*np));
        if (!np) {
            jb->oom = true;
            return;
        }
        jb->patches = np;
        jb->patch_cap = ncap;
    }
    jb->patches[jb->patch_cnt++] = (TbcA64Patch){pos, kind, is_b26, target_pc};
}

static inline void tbc_a64_b_patch(TbcA64Buf *jb, uint16_t kind, uint32_t target_pc)
{
    uint32_t pos = jb->len;
    tbc_a64_u32(jb, 0x14000000u);
    tbc_a64_add_patch(jb, pos, kind, 1u, target_pc);
}

static inline void tbc_a64_bcond_patch(TbcA64Buf *jb, uint8_t cc, uint16_t kind, uint32_t target_pc)
{
    uint32_t pos = jb->len;
    tbc_a64_u32(jb, 0x54000000u | ((uint32_t)cc & 15u));
    tbc_a64_add_patch(jb, pos, kind, 0u, target_pc);
}

static inline void tbc_a64_cbz_patch(TbcA64Buf *jb, int is64, int rt, int is_nz, uint16_t kind,
                                     uint32_t target_pc)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = is_nz ? 0x35000000u : 0x34000000u;
    uint32_t pos = jb->len;
    tbc_a64_u32(jb, sf | op | ((uint32_t)rt & 31u));
    tbc_a64_add_patch(jb, pos, kind, 0u, target_pc);
}

static inline uint32_t tbc_a64_b_begin(TbcA64Buf *jb)
{
    uint32_t pos = jb->len;
    tbc_a64_u32(jb, 0x14000000u);
    return pos;
}

static inline uint32_t tbc_a64_bcond_begin(TbcA64Buf *jb, uint8_t cc)
{
    uint32_t pos = jb->len;
    tbc_a64_u32(jb, 0x54000000u | ((uint32_t)cc & 15u));
    return pos;
}

static inline uint32_t tbc_a64_cbz_begin(TbcA64Buf *jb, int is64, int rt, int is_nz)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = is_nz ? 0x35000000u : 0x34000000u;
    uint32_t pos = jb->len;
    tbc_a64_u32(jb, sf | op | ((uint32_t)rt & 31u));
    return pos;
}

static inline void tbc_a64_patch_here(TbcA64Buf *jb, uint32_t pos)
{
    if (jb->oom)
        return;
    int32_t rel_words = ((int32_t)jb->len - (int32_t)pos) >> 2;
    uint32_t insn = 0;
    memcpy(&insn, jb->buf + pos, 4u);
    if ((insn & 0xFC000000u) == 0x14000000u) {
        if (TLR_UNLIKELY(rel_words < -(1 << 25) || rel_words >= (1 << 25))) {
            jb->oom = true;
            return;
        }
        insn = (insn & 0xFC000000u) | ((uint32_t)rel_words & 0x03FFFFFFu);
    } else {
        if (TLR_UNLIKELY(rel_words < -(1 << 18) || rel_words >= (1 << 18))) {
            jb->oom = true;
            return;
        }
        insn = (insn & 0xFF00001Fu) | (((uint32_t)rel_words & 0x7FFFFu) << 5);
    }
    memcpy(jb->buf + pos, &insn, 4u);
}

/* ---------- Core ARMv8-A Instruction Encoders ---------- */

static inline void tbc_a64_movz(TbcA64Buf *jb, int is64, int rd, uint16_t imm16, int hw_shift)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t hw = ((uint32_t)(hw_shift / 16) & 3u) << 21;
    tbc_a64_u32(jb, sf | 0x52800000u | hw | ((uint32_t)imm16 << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_movn(TbcA64Buf *jb, int is64, int rd, uint16_t imm16, int hw_shift)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t hw = ((uint32_t)(hw_shift / 16) & 3u) << 21;
    tbc_a64_u32(jb, sf | 0x12800000u | hw | ((uint32_t)imm16 << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_movk(TbcA64Buf *jb, int is64, int rd, uint16_t imm16, int hw_shift)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t hw = ((uint32_t)(hw_shift / 16) & 3u) << 21;
    tbc_a64_u32(jb, sf | 0x72800000u | hw | ((uint32_t)imm16 << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_mov_ri64(TbcA64Buf *jb, int rd, uint64_t val)
{
    uint16_t hw[4];
    int zero_cnt = 0, ones_cnt = 0;
    for (int i = 0; i < 4; i++) {
        hw[i] = (uint16_t)((val >> (i * 16)) & 0xFFFFu);
        if (hw[i] == 0x0000u)
            zero_cnt++;
        else if (hw[i] == 0xFFFFu)
            ones_cnt++;
    }
    if (zero_cnt == 4) {
        tbc_a64_movz(jb, 1, rd, 0, 0);
        return;
    }
    if (ones_cnt == 4) {
        tbc_a64_movn(jb, 1, rd, 0, 0);
        return;
    }
    if (ones_cnt > zero_cnt) {
        int first = 1;
        for (int i = 0; i < 4; i++) {
            if (hw[i] != 0xFFFFu) {
                if (first) {
                    tbc_a64_movn(jb, 1, rd, (uint16_t)~hw[i], i * 16);
                    first = 0;
                } else {
                    tbc_a64_movk(jb, 1, rd, hw[i], i * 16);
                }
            }
        }
    } else {
        int first = 1;
        for (int i = 0; i < 4; i++) {
            if (hw[i] != 0x0000u) {
                if (first) {
                    tbc_a64_movz(jb, 1, rd, hw[i], i * 16);
                    first = 0;
                } else {
                    tbc_a64_movk(jb, 1, rd, hw[i], i * 16);
                }
            }
        }
    }
}

static inline void tbc_a64_mov_ri32(TbcA64Buf *jb, int rd, int32_t val)
{
    uint32_t u = (uint32_t)val;
    if ((u & 0xFFFF0000u) == 0u) {
        tbc_a64_movz(jb, 0, rd, (uint16_t)u, 0);
    } else if ((u & 0xFFFF0000u) == 0xFFFF0000u) {
        tbc_a64_movn(jb, 0, rd, (uint16_t)~u, 0);
    } else if ((u & 0x0000FFFFu) == 0u) {
        tbc_a64_movz(jb, 0, rd, (uint16_t)(u >> 16), 16);
    } else {
        tbc_a64_movz(jb, 0, rd, (uint16_t)(u & 0xFFFFu), 0);
        tbc_a64_movk(jb, 0, rd, (uint16_t)(u >> 16), 16);
    }
}

static inline void tbc_a64_mov_rr(TbcA64Buf *jb, int is64, int rd, int rm)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tbc_a64_u32(jb, sf | 0x2A0003E0u | (((uint32_t)rm & 31u) << 16) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_mov_sp(TbcA64Buf *jb, int rd, int rn)
{
    tbc_a64_u32(jb, 0x91000000u | (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_addsub_sreg(TbcA64Buf *jb, int is64, int is_sub, int set_flags, int rd,
                                       int rn, int rm, int shift_type, int shift_amt)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = is_sub ? (1u << 30) : 0u;
    uint32_t s = set_flags ? (1u << 29) : 0u;
    uint32_t sh = ((uint32_t)shift_type & 3u) << 22;
    uint32_t im = ((uint32_t)shift_amt & 63u) << 10;
    tbc_a64_u32(jb, sf | op | s | 0x0B000000u | sh | (((uint32_t)rm & 31u) << 16) | im |
                        (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_addsub_imm_raw(TbcA64Buf *jb, int is64, int is_sub, int set_flags,
                                          int rd, int rn, uint32_t uimm12, int shift12)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = is_sub ? (1u << 30) : 0u;
    uint32_t s = set_flags ? (1u << 29) : 0u;
    uint32_t sh = shift12 ? (1u << 22) : 0u;
    tbc_a64_u32(jb, sf | op | s | 0x11000000u | sh | ((uimm12 & 0xFFFu) << 10) |
                        (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_addsub_ri(TbcA64Buf *jb, int is64, int is_sub, int set_flags, int rd,
                                     int rn, int64_t imm)
{
    if (imm < 0 && imm != INT64_MIN) {
        is_sub = !is_sub;
        imm = -imm;
    }
    uint64_t u = (uint64_t)imm;
    if (u <= 0xFFFu) {
        tbc_a64_addsub_imm_raw(jb, is64, is_sub, set_flags, rd, rn, (uint32_t)u, 0);
    } else if ((u & 0xFFFu) == 0u && (u >> 12) <= 0xFFFu) {
        tbc_a64_addsub_imm_raw(jb, is64, is_sub, set_flags, rd, rn, (uint32_t)(u >> 12), 1);
    } else if (!set_flags && u <= 0xFFFFFFu) {
        tbc_a64_addsub_imm_raw(jb, is64, is_sub, 0, rd, rn, (uint32_t)(u >> 12), 1);
        tbc_a64_addsub_imm_raw(jb, is64, is_sub, 0, rd, rd, (uint32_t)(u & 0xFFFu), 0);
    } else {
        if (is64)
            tbc_a64_mov_ri64(jb, TBC_A64_IP0, u);
        else
            tbc_a64_mov_ri32(jb, TBC_A64_IP0, (int32_t)u);
        tbc_a64_addsub_sreg(jb, is64, is_sub, set_flags, rd, rn, TBC_A64_IP0, 0, 0);
    }
}

static inline void tbc_a64_cmp_rr(TbcA64Buf *jb, int is64, int rn, int rm)
{
    tbc_a64_addsub_sreg(jb, is64, 1, 1, TBC_A64_XZR, rn, rm, 0, 0);
}

static inline void tbc_a64_cmp_ri(TbcA64Buf *jb, int is64, int rn, int64_t imm)
{
    tbc_a64_addsub_ri(jb, is64, 1, 1, TBC_A64_XZR, rn, imm);
}

static inline void tbc_a64_logic_sreg(TbcA64Buf *jb, int is64, int opc, int inv, int rd, int rn,
                                      int rm)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = ((uint32_t)opc & 3u) << 29;
    uint32_t n = inv ? (1u << 21) : 0u;
    tbc_a64_u32(jb, sf | op | 0x0A000000u | n | (((uint32_t)rm & 31u) << 16) |
                        (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_shift_var(TbcA64Buf *jb, int is64, int op2, int rd, int rn, int rm)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tbc_a64_u32(jb, sf | 0x1AC02000u | (((uint32_t)rm & 31u) << 16) | (((uint32_t)op2 & 3u) << 10) |
                        (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_ubfm(TbcA64Buf *jb, int is64, int rd, int rn, int immr, int imms)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t n = is64 ? (1u << 22) : 0u;
    tbc_a64_u32(jb, sf | 0x53000000u | n | (((uint32_t)immr & 63u) << 16) |
                        (((uint32_t)imms & 63u) << 10) | (((uint32_t)rn & 31u) << 5) |
                        ((uint32_t)rd & 31u));
}

static inline void tbc_a64_sbfm(TbcA64Buf *jb, int is64, int rd, int rn, int immr, int imms)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t n = is64 ? (1u << 22) : 0u;
    tbc_a64_u32(jb, sf | 0x13000000u | n | (((uint32_t)immr & 63u) << 16) |
                        (((uint32_t)imms & 63u) << 10) | (((uint32_t)rn & 31u) << 5) |
                        ((uint32_t)rd & 31u));
}

static inline void tbc_a64_cset(TbcA64Buf *jb, int is64, int rd, uint8_t cc)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t icc = ((uint32_t)cc ^ 1u) & 15u;
    tbc_a64_u32(jb, sf | 0x1A9F07E0u | (icc << 12) | ((uint32_t)rd & 31u));
}

static inline void tbc_a64_mem_op(TbcA64Buf *jb, int size_log2, int opc, int rt, int rn,
                                  int64_t off)
{
    uint32_t sz = ((uint32_t)size_log2 & 3u) << 30;
    uint32_t op = ((uint32_t)opc & 3u) << 22;
    uint32_t scale = 1u << size_log2;
    if (off >= 0 && ((uint64_t)off & (scale - 1u)) == 0u &&
        ((uint64_t)off >> size_log2) <= 0xFFFu) {
        uint32_t uimm12 = (uint32_t)((uint64_t)off >> size_log2);
        tbc_a64_u32(jb, sz | 0x39000000u | op | (uimm12 << 10) | (((uint32_t)rn & 31u) << 5) |
                            ((uint32_t)rt & 31u));
    } else if (off >= -256 && off <= 255) {
        uint32_t simm9 = (uint32_t)off & 0x1FFu;
        tbc_a64_u32(jb, sz | 0x38000000u | op | (simm9 << 12) | (((uint32_t)rn & 31u) << 5) |
                            ((uint32_t)rt & 31u));
    } else {
        tbc_a64_addsub_ri(jb, 1, 0, 0, TBC_A64_IP1, rn, off);
        tbc_a64_u32(jb, sz | 0x39000000u | op | (TBC_A64_IP1 << 5) | ((uint32_t)rt & 31u));
    }
}

static inline void tbc_a64_ldr64(TbcA64Buf *jb, int rt, int rn, int64_t off)
{
    tbc_a64_mem_op(jb, 3, 1, rt, rn, off);
}
static inline void tbc_a64_str64(TbcA64Buf *jb, int rt, int rn, int64_t off)
{
    tbc_a64_mem_op(jb, 3, 0, rt, rn, off);
}
static inline void tbc_a64_ldr32(TbcA64Buf *jb, int rt, int rn, int64_t off)
{
    tbc_a64_mem_op(jb, 2, 1, rt, rn, off);
}
static inline void tbc_a64_str32(TbcA64Buf *jb, int rt, int rn, int64_t off)
{
    tbc_a64_mem_op(jb, 2, 0, rt, rn, off);
}
static inline void tbc_a64_ldrb(TbcA64Buf *jb, int rt, int rn, int64_t off)
{
    tbc_a64_mem_op(jb, 0, 1, rt, rn, off);
}

static inline void tbc_a64_pair64(TbcA64Buf *jb, int is_load, int mode, int rt1, int rt2, int rn,
                                  int32_t off)
{
    uint32_t l = is_load ? (1u << 22) : 0u;
    uint32_t m = ((uint32_t)mode & 3u) << 23;
    uint32_t imm7 = ((uint32_t)(off >> 3)) & 0x7Fu;
    tbc_a64_u32(jb, 0xA8000000u | m | l | (imm7 << 15) | (((uint32_t)rt2 & 31u) << 10) |
                        (((uint32_t)rn & 31u) << 5) | ((uint32_t)rt1 & 31u));
}

static inline void tbc_a64_fldr64(TbcA64Buf *jb, int dd, int rn, int64_t off)
{
    if (off >= 0 && (off & 7) == 0 && (off >> 3) <= 0xFFF) {
        uint32_t uimm12 = (uint32_t)(off >> 3);
        tbc_a64_u32(jb, 0xFD400000u | (uimm12 << 10) | (((uint32_t)rn & 31u) << 5) |
                            ((uint32_t)dd & 31u));
    } else if (off >= -256 && off <= 255) {
        uint32_t simm9 = (uint32_t)off & 0x1FFu;
        tbc_a64_u32(jb, 0xFC400000u | (simm9 << 12) | (((uint32_t)rn & 31u) << 5) |
                            ((uint32_t)dd & 31u));
    } else {
        tbc_a64_addsub_ri(jb, 1, 0, 0, TBC_A64_IP1, rn, off);
        tbc_a64_u32(jb, 0xFD400000u | (TBC_A64_IP1 << 5) | ((uint32_t)dd & 31u));
    }
}

static inline void tbc_a64_fstr64(TbcA64Buf *jb, int dd, int rn, int64_t off)
{
    if (off >= 0 && (off & 7) == 0 && (off >> 3) <= 0xFFF) {
        uint32_t uimm12 = (uint32_t)(off >> 3);
        tbc_a64_u32(jb, 0xFD000000u | (uimm12 << 10) | (((uint32_t)rn & 31u) << 5) |
                            ((uint32_t)dd & 31u));
    } else if (off >= -256 && off <= 255) {
        uint32_t simm9 = (uint32_t)off & 0x1FFu;
        tbc_a64_u32(jb, 0xFC000000u | (simm9 << 12) | (((uint32_t)rn & 31u) << 5) |
                            ((uint32_t)dd & 31u));
    } else {
        tbc_a64_addsub_ri(jb, 1, 0, 0, TBC_A64_IP1, rn, off);
        tbc_a64_u32(jb, 0xFD000000u | (TBC_A64_IP1 << 5) | ((uint32_t)dd & 31u));
    }
}

static inline void tbc_a64_fmov_dd(TbcA64Buf *jb, int dd, int dn)
{
    if (dd != dn)
        tbc_a64_u32(jb, 0x1E604000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)dd & 31u));
}

static inline void tbc_a64_call_abs(TbcA64Buf *jb, uint64_t target)
{
    tbc_a64_mov_ri64(jb, TBC_A64_IP0, target);
    tbc_a64_u32(jb, 0xD63F0000u | (TBC_A64_IP0 << 5)); /* blr x16 */
}

/* ---------- Pinned Register Bank Access Helpers ---------- */

static inline void tbc_a64_spill_pinned(TbcA64Buf *jb)
{
    for (uint8_t k = 0; k < jb->n_pin_i; k++)
        tbc_a64_str32(jb, (int)(TBC_A64_X9 + k), TBC_A64_RI, (int64_t)k * 4);
    for (uint8_t k = 0; k < jb->n_pin_f; k++)
        tbc_a64_fstr64(jb, (int)(16u + k), TBC_A64_RF, (int64_t)k * 8);
}

static inline void tbc_a64_reload_pinned(TbcA64Buf *jb)
{
    for (uint8_t k = 0; k < jb->n_pin_i; k++)
        tbc_a64_ldr32(jb, (int)(TBC_A64_X9 + k), TBC_A64_RI, (int64_t)k * 4);
    for (uint8_t k = 0; k < jb->n_pin_f; k++)
        tbc_a64_fldr64(jb, (int)(16u + k), TBC_A64_RF, (int64_t)k * 8);
}

static inline void tbc_a64_load_ri(TbcA64Buf *jb, int dst_w, uint16_t slot)
{
    if (slot < TBC_A64_PIN_I32) {
        int src_w = (int)(TBC_A64_X9 + slot);
        if (dst_w != src_w)
            tbc_a64_mov_rr(jb, 0, dst_w, src_w);
    } else {
        tbc_a64_ldr32(jb, dst_w, TBC_A64_RI, (int64_t)slot * 4);
    }
}

static inline void tbc_a64_store_ri(TbcA64Buf *jb, int src_w, uint16_t slot)
{
    if (slot < TBC_A64_PIN_I32) {
        int dst_w = (int)(TBC_A64_X9 + slot);
        if (dst_w != src_w)
            tbc_a64_mov_rr(jb, 0, dst_w, src_w);
    } else {
        tbc_a64_str32(jb, src_w, TBC_A64_RI, (int64_t)slot * 4);
    }
}

static inline int tbc_a64_ri_reg_or_load(TbcA64Buf *jb, uint16_t slot, int scratch_w)
{
    if (slot < TBC_A64_PIN_I32)
        return (int)(TBC_A64_X9 + slot);
    tbc_a64_ldr32(jb, scratch_w, TBC_A64_RI, (int64_t)slot * 4);
    return scratch_w;
}

static inline void tbc_a64_load_idx_w(TbcA64Buf *jb, int dst_w, uint16_t slot, uint16_t n_i32,
                                      const uint8_t *is_c, const int32_t *c_val)
{
    if (is_c && slot < n_i32 && is_c[slot])
        tbc_a64_mov_ri32(jb, dst_w, c_val[slot]);
    else
        tbc_a64_load_ri(jb, dst_w, slot);
}

static inline int tbc_a64_rf_reg_or_load(TbcA64Buf *jb, uint16_t slot, int scratch_d)
{
    if (slot < TBC_A64_PIN_F64)
        return (int)(16u + slot);
    tbc_a64_fldr64(jb, scratch_d, TBC_A64_RF, (int64_t)slot * 8);
    return scratch_d;
}

static inline void tbc_a64_load_rf(TbcA64Buf *jb, int dst_d, uint16_t slot)
{
    if (slot < TBC_A64_PIN_F64)
        tbc_a64_fmov_dd(jb, dst_d, (int)(16u + slot));
    else
        tbc_a64_fldr64(jb, dst_d, TBC_A64_RF, (int64_t)slot * 8);
}

static inline void tbc_a64_store_rf(TbcA64Buf *jb, int src_d, uint16_t slot)
{
    if (slot < TBC_A64_PIN_F64)
        tbc_a64_fmov_dd(jb, (int)(16u + slot), src_d);
    else
        tbc_a64_fstr64(jb, src_d, TBC_A64_RF, (int64_t)slot * 8);
}

static inline bool tbc_a64_op_may_write_ri(uint8_t op)
{
    switch (op) {
    case TBC_OP_MOV_I32:
    case TBC_OP_CONST_I32:
    case TBC_OP_TO_BOOL:
    case TBC_OP_F64_TO_I32:
    case TBC_OP_UNARY_I32:
    case TBC_OP_I32_WRAP:
    case TBC_OP_I32_OVF:
    case TBC_OP_BIT_OP:
    case TBC_OP_MATH:
    case TBC_OP_PRED:
    case TBC_OP_CMP_I32:
    case TBC_OP_CMP_F64:
    case TBC_OP_CMP_REF:
    case TBC_OP_GET_LEN:
    case TBC_OP_SEQ_GET:
    case TBC_OP_STR_OP:
    case TBC_OP_GET_PROP:
    case TBC_OP_SROA_LOAD:
    case TBC_OP_CALL_WORKER:
    case TBC_OP_CALL_METHOD_KERNEL:
    case TBC_OP_COLLECTION_OP:
    case TBC_OP_DYN_PROP:
    case TBC_OP_CALL_JS:
        return true;
    default:
        return false;
    }
}

static inline void tbc_a64_emit_helper_call(TbcA64Buf *jb, uint32_t pc, bool can_return)
{
    tbc_a64_spill_pinned(jb);
    tbc_a64_mov_rr(jb, 1, TBC_A64_X0, TBC_A64_EF);
    tbc_a64_mov_ri32(jb, TBC_A64_X1, (int32_t)pc);
    tbc_a64_call_abs(jb, (uint64_t)(uintptr_t)&tbc_jit_helper_op);
    if (can_return) {
        tbc_a64_cmp_ri(jb, 0, TBC_A64_X0, 2);
        tbc_a64_bcond_patch(jb, TBC_A64_CC_EQ, 3u, 0u);
    }
    tbc_a64_cmp_ri(jb, 0, TBC_A64_X0, 0);
    tbc_a64_bcond_patch(jb, TBC_A64_CC_LT, 1u, 0u); /* < 0 => deopt */
    tbc_a64_bcond_patch(jb, TBC_A64_CC_GT, 2u, 0u); /* > 0 => exc */
    if (!can_return)
        tbc_a64_reload_pinned(jb);
}

static bool tbc_compile_worker_native(TbcImage *img, TbcWorker *w)
{
    if (w->jit_attempted)
        return w->jit_fn != NULL;
    w->jit_attempted = true;
    if (w->code_len == 0u || w->code_len > 65535u)
        return false;

    uint32_t *pc_offs = (uint32_t *)calloc((size_t)w->code_len + 1u, sizeof(uint32_t));
    uint8_t *jmp_tgt = (uint8_t *)calloc((size_t)w->code_len + 1u, 1u);
    uint16_t *ri_defs = (uint16_t *)calloc((size_t)w->n_i32 + 1u, sizeof(uint16_t));
    uint8_t *entry_const_ok = (uint8_t *)calloc((size_t)w->n_i32 + 1u, 1u);
    uint8_t *is_const_i32 = (uint8_t *)calloc((size_t)w->n_i32 + 1u, 1u);
    int32_t *const_i32_val = (int32_t *)calloc((size_t)w->n_i32 + 1u, sizeof(int32_t));
    if (!pc_offs || !jmp_tgt || !ri_defs || !entry_const_ok || !is_const_i32 || !const_i32_val) {
        free(pc_offs);
        free(jmp_tgt);
        free(ri_defs);
        free(entry_const_ok);
        free(is_const_i32);
        free(const_i32_val);
        return false;
    }

    for (uint8_t pi = 0; pi < w->n_params; pi++) {
        uint8_t pty = w->params[pi].ty;
        if ((pty == TBC_TY_I32 || pty == TBC_TY_BOOL || pty == TBC_TY_CMP_FN) &&
            w->params[pi].dst_reg < w->n_i32 && ri_defs[w->params[pi].dst_reg] < 65535u) {
            ri_defs[w->params[pi].dst_reg]++;
        }
    }
    for (uint32_t q = 0; q < w->code_len;) {
        uint64_t qi = w->code[q];
        uint8_t qop = TBC_INST_OP(qi);
        uint16_t qd = TBC_INST_DST(qi), qa = TBC_INST_A(qi), qb = TBC_INST_B(qi);
        if (qop == TBC_OP_JUMP && qd <= w->code_len)
            jmp_tgt[qd] = 1u;
        else if (qop == TBC_OP_BRANCH) {
            if (qa <= w->code_len)
                jmp_tgt[qa] = 1u;
            if (qb <= w->code_len)
                jmp_tgt[qb] = 1u;
        } else if (tbc_a64_op_may_write_ri(qop) && qd < w->n_i32 && ri_defs[qd] < 65535u) {
            ri_defs[qd]++;
        }
        q += 1u + tbc_inst_ext_words(qi);
    }
    for (uint32_t q = 0; q < w->code_len;) {
        if (jmp_tgt[q])
            break;
        uint64_t qi = w->code[q];
        uint8_t qop = TBC_INST_OP(qi);
        if (qop == TBC_OP_JUMP || qop == TBC_OP_BRANCH || qop == TBC_OP_RETURN ||
            qop == TBC_OP_RETURN_AGG || qop == TBC_OP_DEOPT)
            break;
        uint16_t qd = TBC_INST_DST(qi);
        if (qop == TBC_OP_CONST_I32 && qd < w->n_i32 && ri_defs[qd] == 1u)
            entry_const_ok[qd] = 1u;
        q += 1u + tbc_inst_ext_words(qi);
    }

    TbcA64Buf jb;
    memset(&jb, 0, sizeof(jb));
    jb.n_pin_i = (w->n_i32 < TBC_A64_PIN_I32) ? (uint8_t)w->n_i32 : (uint8_t)TBC_A64_PIN_I32;
    jb.n_pin_f = (w->n_f64 < TBC_A64_PIN_F64) ? (uint8_t)w->n_f64 : (uint8_t)TBC_A64_PIN_F64;

    /* AAPCS64 Prologue: BTI c landing pad + 64-byte 16B-aligned frame */
    tbc_a64_u32(&jb, 0xD503245Fu); /* bti c */
    tbc_a64_pair64(&jb, 0, 3, TBC_A64_FP, TBC_A64_LR, TBC_A64_SP, -64);
    tbc_a64_mov_sp(&jb, TBC_A64_FP, TBC_A64_SP);
    tbc_a64_pair64(&jb, 0, 2, TBC_A64_EF, TBC_A64_RI, TBC_A64_SP, 16);
    tbc_a64_pair64(&jb, 0, 2, TBC_A64_RF, TBC_A64_RS, TBC_A64_SP, 32);
    tbc_a64_pair64(&jb, 0, 2, TBC_A64_FP64, TBC_A64_X24, TBC_A64_SP, 48);

    tbc_a64_mov_rr(&jb, 1, TBC_A64_EF, TBC_A64_X0);
    tbc_a64_ldr64(&jb, TBC_A64_RI, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, ri));
    tbc_a64_ldr64(&jb, TBC_A64_RF, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rf));
    tbc_a64_ldr64(&jb, TBC_A64_RS, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rs));
    tbc_a64_ldr64(&jb, TBC_A64_FP64, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, f64_pool));

    tbc_a64_reload_pinned(&jb);

    for (uint32_t pc = 0; pc < w->code_len;) {
        pc_offs[pc] = jb.len;
        uint64_t inst = w->code[pc];
        uint8_t op = TBC_INST_OP(inst);
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t dst = TBC_INST_DST(inst);
        uint16_t a = TBC_INST_A(inst);
        uint16_t b = TBC_INST_B(inst);
        uint32_t ext = tbc_inst_ext_words(inst);
        uint32_t next_pc = pc + 1u + ext;

        switch (op) {
        case TBC_OP_NOP:
            break;

        case TBC_OP_LOOP_TICK: {
            tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, iters_acc));
            tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X2, 0);
            tbc_a64_addsub_ri(&jb, 0, 0, 0, TBC_A64_X0, TBC_A64_X0, 1);
            tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_X2, 0);
            /* and w0, w0, #63 -> ubfm / and imm: 0x12001400 is and w0, w0, #0x3f */
            tbc_a64_u32(&jb, 0x12001400u);
            uint32_t m_skip = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X0, 1); /* cbnz w0, .skip */
            tbc_a64_spill_pinned(&jb);
            tbc_a64_mov_rr(&jb, 1, TBC_A64_X0, TBC_A64_EF);
            tbc_a64_call_abs(&jb, (uint64_t)(uintptr_t)&tbc_jit_poll_interrupt);
            tbc_a64_cbz_patch(&jb, 0, TBC_A64_X0, 1, 2u, 0u); /* cbnz w0, exc */
            tbc_a64_reload_pinned(&jb);
            tbc_a64_patch_here(&jb, m_skip);
            break;
        }

        case TBC_OP_DEOPT:
            tbc_a64_b_patch(&jb, 1u, 0u);
            break;

        case TBC_OP_JUMP:
            if (dst != next_pc)
                tbc_a64_b_patch(&jb, 0u, dst);
            break;

        case TBC_OP_BRANCH: {
            int r_cond = tbc_a64_ri_reg_or_load(&jb, dst, TBC_A64_X0);
            if (b == next_pc) {
                tbc_a64_cbz_patch(&jb, 0, r_cond, 1, 0u, a); /* cbnz r_cond, a */
            } else if (a == next_pc) {
                tbc_a64_cbz_patch(&jb, 0, r_cond, 0, 0u, b); /* cbz r_cond, b */
            } else {
                tbc_a64_cbz_patch(&jb, 0, r_cond, 1, 0u, a);
                tbc_a64_b_patch(&jb, 0u, b);
            }
            break;
        }

        case TBC_OP_RETURN:
            if (w->n_sroa == 0u && b == 0u) {
                if (dst == 0u && sub != TBC_TY_VOID) {
                    tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, out_ret));
                    tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 3u, 0u); /* cbz x2, ret_ok */
                    if (sub == TBC_TY_I32 || sub == TBC_TY_BOOL || sub == TBC_TY_CMP_FN) {
                        int rw = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                        tbc_a64_str32(&jb, rw, TBC_A64_X2, 0);
                    } else if (sub == TBC_TY_F64) {
                        int rd = tbc_a64_rf_reg_or_load(&jb, a, 0);
                        tbc_a64_fstr64(&jb, rd, TBC_A64_X2, 0);
                    } else if (sub == TBC_TY_SEQ) {
                        tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_RS, (int64_t)a * 8);
                        tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X2, 0);
                    } else if (sub == TBC_TY_STR) {
                        tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF,
                                      (int64_t)offsetof(TbcExecFrame, rst));
                        tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, (int64_t)a * 8);
                        tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X2, 0);
                    } else {
                        tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF,
                                      (int64_t)offsetof(TbcExecFrame, rv));
                        int64_t voff = (int64_t)a * (int64_t)sizeof(JSValue);
                        tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, voff);
                        tbc_a64_ldr64(&jb, TBC_A64_X1, TBC_A64_X3, voff + 8);
                        tbc_a64_pair64(&jb, 0, 2, TBC_A64_X0, TBC_A64_X1, TBC_A64_X2, 0);
                    }
                }
                tbc_a64_b_patch(&jb, 3u, 0u);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, true);
            }
            break;

        case TBC_OP_RETURN_AGG:
            tbc_a64_emit_helper_call(&jb, pc, true);
            break;

        case TBC_OP_MOV_I32:
            if (dst != a) {
                int rw = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                tbc_a64_store_ri(&jb, rw, dst);
            }
            break;

        case TBC_OP_MOV_F64:
            if (sub == 0u) {
                if (dst != a) {
                    int rd = tbc_a64_rf_reg_or_load(&jb, a, 0);
                    tbc_a64_store_rf(&jb, rd, dst);
                }
            } else {
                int rw = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
                tbc_a64_u32(&jb, 0x1E620000u | (((uint32_t)rw & 31u) << 5) |
                                     (uint32_t)dd); /* scvtf dd, rw */
                if (dst >= TBC_A64_PIN_F64)
                    tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
            }
            break;

        case TBC_OP_MOV_PTR:
            if (dst != a) {
                if (sub == 0u) {
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_RS, (int64_t)a * 8);
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_RS, (int64_t)dst * 8);
                } else if (sub == 1u) {
                    tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, rst));
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, (int64_t)a * 8);
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X3, (int64_t)dst * 8);
                } else {
                    tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                    int64_t aoff = (int64_t)a * (int64_t)sizeof(JSValue);
                    int64_t doff = (int64_t)dst * (int64_t)sizeof(JSValue);
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, aoff);
                    tbc_a64_ldr64(&jb, TBC_A64_X1, TBC_A64_X3, aoff + 8);
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X3, doff);
                    tbc_a64_str64(&jb, TBC_A64_X1, TBC_A64_X3, doff + 8);
                }
            }
            break;

        case TBC_OP_CONST_I32: {
            int32_t imm = (int32_t)((uint32_t)a | ((uint32_t)b << 16));
            if (sub == 1u && imm != 0)
                imm += (int32_t)img->cid_base;
            if (dst < w->n_i32 && entry_const_ok[dst]) {
                is_const_i32[dst] = 1u;
                const_i32_val[dst] = imm;
            }
            int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
            tbc_a64_mov_ri32(&jb, dw, imm);
            if (dst >= TBC_A64_PIN_I32)
                tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            break;
        }

        case TBC_OP_CONST_F64: {
            int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
            tbc_a64_fldr64(&jb, dd, TBC_A64_FP64, (int64_t)a * 8);
            if (dst >= TBC_A64_PIN_F64)
                tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
            break;
        }

        case TBC_OP_CONST_SPECIAL:
            if (sub == 2u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rst));
                tbc_a64_str64(&jb, TBC_A64_XZR, TBC_A64_X3, (int64_t)dst * 8);
            } else if (sub == 3u) {
                tbc_a64_str64(&jb, TBC_A64_XZR, TBC_A64_RS, (int64_t)dst * 8);
            } else if ((sub == 4u || sub == 5u) && sizeof(JSValue) == 16u) {
                int64_t goff = (sub == 4u) ? (int64_t)offsetof(TbcRtRegistry, global_obj)
                                           : (int64_t)offsetof(TbcRtRegistry, global_var_obj);
                tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, ts));
                tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X0,
                              (int64_t)offsetof(TlrThreadState, cur_rt));
                tbc_a64_ldr64(&jb, TBC_A64_X1, TBC_A64_X0, goff);
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X0, goff + 8);
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                int64_t doff = (int64_t)dst * 16;
                tbc_a64_str64(&jb, TBC_A64_X1, TBC_A64_X3, doff);
                tbc_a64_str64(&jb, TBC_A64_X2, TBC_A64_X3, doff + 8);
            } else if (sub <= 1u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                int64_t doff = (int64_t)dst * (int64_t)sizeof(JSValue);
                tbc_a64_str64(&jb, TBC_A64_XZR, TBC_A64_X3, doff);
                tbc_a64_movz(&jb, 1, TBC_A64_X0,
                             (sub == 0u) ? (uint16_t)JS_TAG_NULL : (uint16_t)JS_TAG_UNDEFINED, 0);
                tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X3, doff + 8);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_CONST_STR:
            if (a < img->n_strs) {
                uintptr_t ptr = (uintptr_t)&img->cstrs[a];
                tbc_a64_mov_ri64(&jb, TBC_A64_X0, (uint64_t)ptr);
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rst));
                tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X3, (int64_t)dst * 8);
            } else {
                tbc_a64_b_patch(&jb, 1u, 0u);
            }
            break;

        case TBC_OP_TO_BOOL:
            if (sub == 0u) {
                int rw = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cmp_ri(&jb, 0, rw, 0);
                tbc_a64_cset(&jb, 0, dw, TBC_A64_CC_NE);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == 1u) {
                int rd = tbc_a64_rf_reg_or_load(&jb, a, 0);
                tbc_a64_u32(&jb, 0x1E602008u | (((uint32_t)rd & 31u) << 5)); /* fcmp rd, #0.0 */
                tbc_a64_cset(&jb, 0, TBC_A64_X0, TBC_A64_CC_MI);
                tbc_a64_cset(&jb, 0, TBC_A64_X1, TBC_A64_CC_GT);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_logic_sreg(&jb, 0, 1, 0, dw, TBC_A64_X0, TBC_A64_X1); /* orr dw, w0, w1 */
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == 2u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rst));
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X3, (int64_t)a * 8);
                tbc_a64_movz(&jb, 0, TBC_A64_X0, 0, 0);
                uint32_t m_null = tbc_a64_cbz_begin(&jb, 1, TBC_A64_X2, 0); /* cbz x2, .done */
                tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X2, (int64_t)offsetof(TlrStrDesc, len));
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, 0);
                tbc_a64_cset(&jb, 0, TBC_A64_X0, TBC_A64_CC_NE);
                tbc_a64_patch_here(&jb, m_null);
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
            } else if (sub == 3u) {
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_RS, (int64_t)a * 8);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cmp_ri(&jb, 1, TBC_A64_X2, 0);
                tbc_a64_cset(&jb, 0, dw, TBC_A64_CC_NE);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == 4u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X3,
                              (int64_t)a * (int64_t)sizeof(JSValue) + 8);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_OBJECT);
                tbc_a64_cset(&jb, 0, dw, TBC_A64_CC_EQ);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_F64_TO_I32: {
            int rd = tbc_a64_rf_reg_or_load(&jb, a, 0);
            if (sub == 0u) {
                /* 64-bit FCVTZS X1, D(rd): exact JS ToInt32 for all NaN, +/-0, int32, uint32 & int53 in [-2^62, 2^62) */
                tbc_a64_u32(&jb, 0x9E780000u | (((uint32_t)rd & 31u) << 5) | TBC_A64_X1);
                tbc_a64_sbfm(&jb, 1, TBC_A64_X2, TBC_A64_X1, 62, 63); /* asr x2, x1, #62 */
                tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2, 1);
                tbc_a64_cmp_ri(&jb, 1, TBC_A64_X2, 2);
                uint32_t m_slow = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);
                tbc_a64_store_ri(&jb, TBC_A64_X1, dst);
                uint32_t m_done = tbc_a64_b_begin(&jb);
                tbc_a64_patch_here(&jb, m_slow);
                tbc_a64_emit_helper_call(&jb, pc, false);
                tbc_a64_patch_here(&jb, m_done);
            } else {
                /* Exact non-negative int32 array index guard */
                tbc_a64_u32(&jb, 0x1E780000u | (((uint32_t)rd & 31u) << 5) |
                                     TBC_A64_X0); /* fcvtzs w0, d(rd) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X0, 0);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_LT, 1u, 0u);
                tbc_a64_u32(&jb, 0x1E620001u | (TBC_A64_X0 << 5));           /* scvtf d1, w0 */
                tbc_a64_u32(&jb, 0x1E612000u | (((uint32_t)rd & 31u) << 5)); /* fcmp d(rd), d1 */
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_VS, 1u, 0u);
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
            }
            break;
        }

        case TBC_OP_UNARY_I32: {
            int rw = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
            int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
            if (sub == 0u) {
                tbc_a64_cmp_ri(&jb, 0, rw, 0);
                tbc_a64_cset(&jb, 0, dw, TBC_A64_CC_EQ);
            } else if (sub == 1u) {
                tbc_a64_logic_sreg(&jb, 0, 1, 1, dw, TBC_A64_XZR, rw); /* mvn dw, rw */
            } else if (sub == 3u) {
                tbc_a64_addsub_sreg(&jb, 0, 1, 0, dw, TBC_A64_XZR, rw, 0, 0); /* neg dw, rw */
            } else {
                tbc_a64_cbz_patch(&jb, 0, rw, 0, 1u, 0u); /* cbz rw, deopt (-0 guard) */
                tbc_a64_addsub_sreg(&jb, 0, 1, 1, TBC_A64_X0, TBC_A64_XZR, rw, 0,
                                    0);                          /* negs w0, rw */
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_VS, 1u, 0u); /* INT32_MIN overflow -> deopt */
                if (dw != TBC_A64_X0)
                    tbc_a64_mov_rr(&jb, 0, dw, TBC_A64_X0);
            }
            if (dst >= TBC_A64_PIN_I32)
                tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            break;
        }

        case TBC_OP_UNARY_F64: {
            int rd = tbc_a64_rf_reg_or_load(&jb, a, 0);
            int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
            tbc_a64_u32(&jb,
                        0x1E614000u | (((uint32_t)rd & 31u) << 5) | (uint32_t)dd); /* fneg dd, rd */
            if (dst >= TBC_A64_PIN_F64)
                tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
            break;
        }

        case TBC_OP_I32_WRAP: {
            int ra = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
            int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
            if (sub <= 1u && b < w->n_i32 && is_const_i32[b]) {
                int64_t imm = (int64_t)const_i32_val[b];
                if (imm >= -4095 && imm <= 4095) {
                    tbc_a64_addsub_ri(&jb, 0, (sub == 1u) ? 1 : 0, 0, dw, ra, imm);
                    if (dst >= TBC_A64_PIN_I32)
                        tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
                    break;
                }
            }
            int rb = tbc_a64_ri_reg_or_load(&jb, b, TBC_A64_X1);
            if (sub == 0u)
                tbc_a64_addsub_sreg(&jb, 0, 0, 0, dw, ra, rb, 0, 0);
            else if (sub == 1u)
                tbc_a64_addsub_sreg(&jb, 0, 1, 0, dw, ra, rb, 0, 0);
            else
                tbc_a64_u32(&jb, 0x1B007C00u | (((uint32_t)rb & 31u) << 16) |
                                     (((uint32_t)ra & 31u) << 5) | (uint32_t)dw);
            if (dst >= TBC_A64_PIN_I32)
                tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            break;
        }

        case TBC_OP_I32_OVF: {
            int ra = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X1);
            if (sub <= 1u && b < w->n_i32 && is_const_i32[b]) {
                int64_t imm = (int64_t)const_i32_val[b];
                if (imm >= -4095 && imm <= 4095) {
                    tbc_a64_addsub_ri(&jb, 0, (sub == 1u) ? 1 : 0, 1, TBC_A64_X0, ra, imm);
                    tbc_a64_bcond_patch(&jb, TBC_A64_CC_VS, 1u, 0u);
                    tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                    break;
                }
            }
            int rb = tbc_a64_ri_reg_or_load(&jb, b, TBC_A64_X2);
            if (sub == 0u) {
                tbc_a64_addsub_sreg(&jb, 0, 0, 1, TBC_A64_X0, ra, rb, 0, 0); /* adds w0, ra, rb */
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_VS, 1u, 0u);
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
            } else if (sub == 1u) {
                tbc_a64_addsub_sreg(&jb, 0, 1, 1, TBC_A64_X0, ra, rb, 0, 0); /* subs w0, ra, rb */
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_VS, 1u, 0u);
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
            } else if (sub == 2u) {
                /* smull x0, ra, rb; cmp x0, w0, sxtw -> NE means 32-bit signed overflow */
                tbc_a64_u32(&jb, 0x9B207C00u | (((uint32_t)rb & 31u) << 16) |
                                     (((uint32_t)ra & 31u) << 5) | TBC_A64_X0);
                tbc_a64_u32(&jb, 0xEB20C01Fu | (TBC_A64_X0 << 16) | (TBC_A64_X0 << 5));
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                uint32_t m_nz = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X0, 1); /* cbnz w0, .ok */
                tbc_a64_logic_sreg(&jb, 0, 1, 0, TBC_A64_X3, ra, rb);     /* orr w3, ra, rb */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X3, 0);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_LT, 1u, 0u); /* -0 guard */
                tbc_a64_patch_here(&jb, m_nz);
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
            } else {
                tbc_a64_cmp_ri(&jb, 0, ra, 0);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_LE, 1u, 0u);
                tbc_a64_cbz_patch(&jb, 0, rb, 0, 1u, 0u);
                /* sdiv w3, ra, rb; msub w0, w3, rb, ra */
                tbc_a64_u32(&jb, 0x1AC00C00u | (((uint32_t)rb & 31u) << 16) |
                                     (((uint32_t)ra & 31u) << 5) | TBC_A64_X3);
                tbc_a64_u32(&jb, 0x1B008000u | (((uint32_t)rb & 31u) << 16) |
                                     (((uint32_t)ra & 31u) << 10) | (TBC_A64_X3 << 5) | TBC_A64_X0);
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
            }
            break;
        }

        case TBC_OP_BIT_OP:
            if (sub <= 2u || sub == 6u) {
                int ra = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                int dw = (sub < 6u && dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                if (b < w->n_i32 && is_const_i32[b]) {
                    int sh = (int)((uint32_t)const_i32_val[b] & 31u);
                    if (sh == 0) {
                        if (dw != ra)
                            tbc_a64_mov_rr(&jb, 0, dw, ra);
                    } else if (sub == 0u) {
                        tbc_a64_ubfm(&jb, 0, dw, ra, (32 - sh) & 31, 31 - sh);
                    } else if (sub == 1u) {
                        tbc_a64_sbfm(&jb, 0, dw, ra, sh, 31);
                    } else {
                        tbc_a64_ubfm(&jb, 0, dw, ra, sh, 31);
                    }
                } else {
                    int rb = tbc_a64_ri_reg_or_load(&jb, b, TBC_A64_X1);
                    int op2 = (sub == 0u) ? 0 : (sub == 1u) ? 2 : 1; /* 0=LSLV, 1=LSRV, 2=ASRV */
                    tbc_a64_shift_var(&jb, 0, op2, dw, ra, rb);
                }
                if (sub < 6u) {
                    if (dst >= TBC_A64_PIN_I32)
                        tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
                } else {
                    int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
                    tbc_a64_u32(&jb, 0x1E630000u | (((uint32_t)dw & 31u) << 5) |
                                         (uint32_t)dd); /* ucvtf dd, dw */
                    if (dst >= TBC_A64_PIN_F64)
                        tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
                }
            } else {
                int ra = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                int rb = tbc_a64_ri_reg_or_load(&jb, b, TBC_A64_X1);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                int opc = (sub == 3u) ? 1 : (sub == 4u) ? 0 : 2; /* 1=ORR, 0=AND, 2=EOR */
                tbc_a64_logic_sreg(&jb, 0, opc, 0, dw, ra, rb);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            }
            break;

        case TBC_OP_F64_BIN:
            if (sub <= 3u) {
                int da = tbc_a64_rf_reg_or_load(&jb, a, 0);
                int db = tbc_a64_rf_reg_or_load(&jb, b, 1);
                int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
                uint32_t fop = (sub == 0u)   ? 0x1E602800u
                               : (sub == 1u) ? 0x1E603800u
                               : (sub == 2u) ? 0x1E600800u
                                             : 0x1E601800u;
                tbc_a64_u32(&jb, fop | (((uint32_t)db & 31u) << 16) | (((uint32_t)da & 31u) << 5) |
                                     (uint32_t)dd);
                if (dst >= TBC_A64_PIN_F64)
                    tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_MATH:
            if (sub == TBC_MATH_CLZ32) {
                int ra = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_u32(&jb, 0x5AC01000u | (((uint32_t)ra & 31u) << 5) |
                                     (uint32_t)dw); /* clz dw, ra */
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == TBC_MATH_ABS || sub == TBC_MATH_SQRT || sub == TBC_MATH_FLOOR ||
                       sub == TBC_MATH_CEIL || sub == TBC_MATH_TRUNC) {
                int da = tbc_a64_rf_reg_or_load(&jb, a, 0);
                int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
                uint32_t mop = (sub == TBC_MATH_ABS)     ? 0x1E60C000u
                               : (sub == TBC_MATH_SQRT)  ? 0x1E61C000u
                               : (sub == TBC_MATH_FLOOR) ? 0x1E654000u
                               : (sub == TBC_MATH_CEIL)  ? 0x1E64C000u
                                                         : 0x1E65C000u;
                tbc_a64_u32(&jb, mop | (((uint32_t)da & 31u) << 5) | (uint32_t)dd);
                if (dst >= TBC_A64_PIN_F64)
                    tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
            } else if (sub == TBC_MATH_FROUND) {
                int da = tbc_a64_rf_reg_or_load(&jb, a, 0);
                int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
                tbc_a64_u32(&jb, 0x1E624000u | (((uint32_t)da & 31u) << 5)); /* fcvt s0, da */
                tbc_a64_u32(&jb, 0x1E22C000u | (uint32_t)dd);                /* fcvt dd, s0 */
                if (dst >= TBC_A64_PIN_F64)
                    tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
            } else if (sub == TBC_MATH_MIN || sub == TBC_MATH_MAX) {
                int da = tbc_a64_rf_reg_or_load(&jb, a, 0);
                int db = tbc_a64_rf_reg_or_load(&jb, b, 1);
                tbc_a64_u32(&jb, 0x1E602000u | (((uint32_t)db & 31u) << 16) |
                                     (((uint32_t)da & 31u) << 5)); /* fcmp da, db */
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_VS, 1u, 0u);   /* NaN -> deopt */
                uint32_t m_neq = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_u32(&jb, 0x1E602008u | (((uint32_t)da & 31u) << 5)); /* fcmp da, #0.0 */
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_EQ, 1u, 0u);             /* -0/+0 -> deopt */
                tbc_a64_patch_here(&jb, m_neq);
                /* fcsel dd, da, db, MI(min) / GT(max): 0x1E600C00 | (dm<<16) | (cc<<12) | (dn<<5) | dd */
                uint8_t cc = (sub == TBC_MATH_MIN) ? TBC_A64_CC_MI : TBC_A64_CC_GT;
                int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
                tbc_a64_u32(&jb, 0x1E600C00u | (((uint32_t)db & 31u) << 16) | ((uint32_t)cc << 12) |
                                     (((uint32_t)da & 31u) << 5) | (uint32_t)dd);
                if (dst >= TBC_A64_PIN_F64)
                    tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_CMP_I32: {
            static const uint8_t kCcI32[6] = {TBC_A64_CC_EQ, TBC_A64_CC_NE, TBC_A64_CC_LT,
                                              TBC_A64_CC_LE, TBC_A64_CC_GT, TBC_A64_CC_GE};
            static const uint8_t kInvCcI32[6] = {TBC_A64_CC_NE, TBC_A64_CC_EQ, TBC_A64_CC_GE,
                                                 TBC_A64_CC_GT, TBC_A64_CC_LE, TBC_A64_CC_LT};
            int ra = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
            if (b < w->n_i32 && is_const_i32[b] && const_i32_val[b] >= -4095 &&
                const_i32_val[b] <= 4095) {
                tbc_a64_cmp_ri(&jb, 0, ra, (int64_t)const_i32_val[b]);
            } else {
                int rb = tbc_a64_ri_reg_or_load(&jb, b, TBC_A64_X1);
                tbc_a64_cmp_rr(&jb, 0, ra, rb);
            }
            uint8_t sidx = (sub <= 5u) ? sub : 0u;
            int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
            /* cset does NOT modify NZCV, so CMP + BRANCH macro-fusion branches directly on live NZCV */
            tbc_a64_cset(&jb, 0, dw, kCcI32[sidx]);
            if (dst >= TBC_A64_PIN_I32)
                tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            if (next_pc < w->code_len && !jmp_tgt[next_pc]) {
                uint64_t br_inst = w->code[next_pc];
                if (TBC_INST_OP(br_inst) == TBC_OP_BRANCH && TBC_INST_DST(br_inst) == dst) {
                    uint16_t ba = TBC_INST_A(br_inst), bb = TBC_INST_B(br_inst);
                    uint32_t after_br = next_pc + 1u;
                    pc_offs[next_pc] = jb.len;
                    if (bb == after_br) {
                        tbc_a64_bcond_patch(&jb, kCcI32[sidx], 0u, ba);
                    } else if (ba == after_br) {
                        tbc_a64_bcond_patch(&jb, kInvCcI32[sidx], 0u, bb);
                    } else {
                        tbc_a64_bcond_patch(&jb, kCcI32[sidx], 0u, ba);
                        tbc_a64_b_patch(&jb, 0u, bb);
                    }
                    next_pc = after_br;
                }
            }
            break;
        }

        case TBC_OP_CMP_F64: {
            /* IEEE-754 NaN-accurate condition codes after FCMP da, db */
            static const uint8_t kCcF64[6] = {TBC_A64_CC_EQ, TBC_A64_CC_NE, TBC_A64_CC_MI,
                                              TBC_A64_CC_LS, TBC_A64_CC_GT, TBC_A64_CC_GE};
            int da = tbc_a64_rf_reg_or_load(&jb, a, 0);
            int db = tbc_a64_rf_reg_or_load(&jb, b, 1);
            tbc_a64_u32(&jb,
                        0x1E602000u | (((uint32_t)db & 31u) << 16) | (((uint32_t)da & 31u) << 5));
            int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
            tbc_a64_cset(&jb, 0, dw, kCcF64[(sub <= 5u) ? sub : 0u]);
            if (dst >= TBC_A64_PIN_I32)
                tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            break;
        }

        case TBC_OP_CMP_REF:
            if (sub == 6u || sub == 7u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rst));
                tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, (int64_t)a * 8);
                tbc_a64_cmp_ri(&jb, 1, TBC_A64_X0, 0);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cset(&jb, 0, dw, (sub == 6u) ? TBC_A64_CC_EQ : TBC_A64_CC_NE);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == 8u || sub == 9u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                int64_t aoff = (int64_t)a * (int64_t)sizeof(JSValue);
                int64_t boff = (int64_t)b * (int64_t)sizeof(JSValue);
                tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, aoff);
                tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X3, aoff + 8);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_OBJECT);
                /* csel x0, xzr, x0, ne (NE=1 => 0x1000) */
                tbc_a64_u32(&jb, 0x9A8013E0u | (TBC_A64_X0 << 16) | TBC_A64_X0);
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X3, boff);
                tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X3, boff + 8);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_OBJECT);
                tbc_a64_u32(&jb, 0x9A8013E0u | (TBC_A64_X2 << 16) | TBC_A64_X2);
                tbc_a64_cmp_rr(&jb, 1, TBC_A64_X0, TBC_A64_X2);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cset(&jb, 0, dw, (sub == 8u) ? TBC_A64_CC_EQ : TBC_A64_CC_NE);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == 16u || sub == 17u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X3,
                              (int64_t)a * (int64_t)sizeof(JSValue) + 8);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_NULL);
                uint32_t m_nu = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_UNDEFINED);
                tbc_a64_patch_here(&jb, m_nu);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cset(&jb, 0, dw, (sub == 16u) ? TBC_A64_CC_EQ : TBC_A64_CC_NE);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == 10u || sub == 11u || sub == 20u || sub == 21u) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X3,
                              (int64_t)a * (int64_t)sizeof(JSValue) + 8);
                int ctag = (sub <= 11u) ? JS_TAG_NULL : JS_TAG_UNDEFINED;
                uint32_t cc = (sub == 10u || sub == 20u) ? TBC_A64_CC_EQ : TBC_A64_CC_NE;
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, ctag);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cset(&jb, 0, dw, cc);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else if (sub == 14u || sub == 15u) {
                tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_RS, (int64_t)a * 8);
                tbc_a64_cmp_ri(&jb, 1, TBC_A64_X0, 0);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_cset(&jb, 0, dw, (sub == 14u) ? TBC_A64_CC_EQ : TBC_A64_CC_NE);
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_GET_LEN:
            if (sub == 0u) {
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_RS, (int64_t)a * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_ldr32(&jb, dw, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, cur_len));
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            } else {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rst));
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X3, (int64_t)a * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                tbc_a64_ldrb(&jb, TBC_A64_X0, TBC_A64_X2, (int64_t)offsetof(TlrStrDesc, is_wide));
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X0, 0xFFu);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_EQ, 1u, 0u);
                int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                tbc_a64_ldr32(&jb, dw, TBC_A64_X2, (int64_t)offsetof(TlrStrDesc, len));
                if (dst >= TBC_A64_PIN_I32)
                    tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
            }
            break;

        case TBC_OP_SEQ_GET:
            if (sub == 0u) {
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_RS, (int64_t)a * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                tbc_a64_load_idx_w(&jb, TBC_A64_X1, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, cur_len));
                tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X3);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_HS, 1u, 0u);
                tbc_a64_ldr32(&jb, TBC_A64_X4, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, kind));

                /* Int32Array (27) / Uint32Array (28) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT32_ARRAY);
                uint32_t m_ni32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xB86158A0u); /* ldr w0, [x5, w1, uxtw #2] */
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_ni32);

                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT32_ARRAY);
                uint32_t m_nu32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xB86158A0u); /* ldr w0, [x5, w1, uxtw #2] */
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nu32);

                /* Uint8Array (24) / Uint8ClampedArray (22) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT8_ARRAY);
                uint32_t m_u8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT8C_ARRAY);
                uint32_t m_nu8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_patch_here(&jb, m_u8);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x386148A0u); /* ldrb w0, [x5, w1, uxtw] */
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nu8);

                /* Int8Array (23) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT8_ARRAY);
                uint32_t m_ni8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x38E148A0u); /* ldrsb w0, [x5, w1, uxtw] */
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_ni8);

                /* Uint16Array (26) / Int16Array (25) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT16_ARRAY);
                uint32_t m_nu16 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x786158A0u); /* ldrh w0, [x5, w1, uxtw #1] */
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nu16);

                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT16_ARRAY);
                uint32_t m_ni16 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x78E158A0u); /* ldrsh w0, [x5, w1, uxtw #1] */
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_ni16);

                /* FastArray RO (100) / DIRECT (103) with JS_TAG_INT */
                if (sizeof(JSValue) == 16u) {
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_RO);
                    uint32_t m_fro = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_DIRECT);
                    uint32_t m_nf = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_patch_here(&jb, m_fro);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, js_vals));
                    tbc_a64_ubfm(&jb, 1, TBC_A64_X6, TBC_A64_X1, 60, 31); /* lsl x6, x1(uxtw), #4 */
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X5, TBC_A64_X5, TBC_A64_X6, 0, 0);
                    tbc_a64_ldr32(&jb, TBC_A64_X7, TBC_A64_X5, 8);
                    uint32_t m_ntag =
                        tbc_a64_cbz_begin(&jb, 0, TBC_A64_X7, 1); /* JS_TAG_INT == 0 */
                    tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                    tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                    tbc_a64_b_patch(&jb, 0u, next_pc);
                    tbc_a64_patch_here(&jb, m_ntag);
                    tbc_a64_patch_here(&jb, m_nf);
                }

                tbc_a64_emit_helper_call(&jb, pc, false);
            } else if (sub == 1u) {
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_RS, (int64_t)a * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                tbc_a64_load_idx_w(&jb, TBC_A64_X1, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, cur_len));
                tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X3);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_HS, 1u, 0u);
                tbc_a64_ldr32(&jb, TBC_A64_X4, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, kind));

                /* Float64Array (33) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_FLOAT64_ARRAY);
                uint32_t m_nf64 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xFC6158A0u); /* ldr d0, [x5, w1, uxtw #3] */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nf64);

                /* Int32Array (27) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT32_ARRAY);
                uint32_t m_nfi32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xB86158A0u); /* ldr w0, [x5, w1, uxtw #2] */
                tbc_a64_u32(&jb, 0x1E620000u); /* scvtf d0, w0 */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nfi32);

                /* Uint32Array (28) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT32_ARRAY);
                uint32_t m_nfu32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xB86158A0u); /* ldr w0, [x5, w1, uxtw #2] */
                tbc_a64_u32(&jb, 0x1E630000u); /* ucvtf d0, w0 */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nfu32);

                /* Uint8Array (24) / Uint8ClampedArray (22) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT8_ARRAY);
                uint32_t m_fu8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT8C_ARRAY);
                uint32_t m_nfu8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_patch_here(&jb, m_fu8);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x386148A0u); /* ldrb w0, [x5, w1, uxtw] */
                tbc_a64_u32(&jb, 0x1E620000u); /* scvtf d0, w0 */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nfu8);

                /* Float32Array (32) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_FLOAT32_ARRAY);
                uint32_t m_nf32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xBC6158A0u); /* ldr s0, [x5, w1, uxtw #2] */
                tbc_a64_u32(&jb, 0x1E22C000u); /* fcvt d0, s0 */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nf32);

                /* Uint16Array (26) / Int16Array (25) / Int8Array (23) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT16_ARRAY);
                uint32_t m_nfu16 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x786158A0u); /* ldrh w0, [x5, w1, uxtw #1] */
                tbc_a64_u32(&jb, 0x1E620000u); /* scvtf d0, w0 */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nfu16);

                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT16_ARRAY);
                uint32_t m_nfi16 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x78E158A0u); /* ldrsh w0, [x5, w1, uxtw #1] */
                tbc_a64_u32(&jb, 0x1E620000u); /* scvtf d0, w0 */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nfi16);

                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT8_ARRAY);
                uint32_t m_nfi8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x38E148A0u); /* ldrsb w0, [x5, w1, uxtw] */
                tbc_a64_u32(&jb, 0x1E620000u); /* scvtf d0, w0 */
                tbc_a64_store_rf(&jb, 0, dst);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nfi8);

                /* FastArray RO (100) / DIRECT (103) */
                if (sizeof(JSValue) == 16u) {
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_RO);
                    uint32_t m_fro2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_DIRECT);
                    uint32_t m_nf2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_patch_here(&jb, m_fro2);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, js_vals));
                    tbc_a64_ubfm(&jb, 1, TBC_A64_X6, TBC_A64_X1, 60, 31);
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X5, TBC_A64_X5, TBC_A64_X6, 0, 0);
                    tbc_a64_ldr32(&jb, TBC_A64_X7, TBC_A64_X5, 8);
                    uint32_t m_nint2 = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X7, 1);
                    tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                    tbc_a64_u32(&jb, 0x1E620000u); /* scvtf d0, w0 */
                    tbc_a64_store_rf(&jb, 0, dst);
                    tbc_a64_b_patch(&jb, 0u, next_pc);
                    tbc_a64_patch_here(&jb, m_nint2);
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_FLOAT64);
                    uint32_t m_nflt2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_fldr64(&jb, 0, TBC_A64_X5, 0);
                    tbc_a64_store_rf(&jb, 0, dst);
                    tbc_a64_b_patch(&jb, 0u, next_pc);
                    tbc_a64_patch_here(&jb, m_nflt2);
                    tbc_a64_patch_here(&jb, m_nf2);
                }

                tbc_a64_emit_helper_call(&jb, pc, false);
            } else if (sub == 2u && sizeof(JSValue) == 16u) {
                /* PlainObj load from FastArray RO/DIRECT/LOCAL_ARR */
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_RS, (int64_t)a * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                tbc_a64_load_idx_w(&jb, TBC_A64_X1, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, cur_len));
                tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X3);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_HS, 1u, 0u);
                tbc_a64_ldr32(&jb, TBC_A64_X4, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, kind));
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_RO);
                uint32_t m_po1 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_DIRECT);
                uint32_t m_po2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_LOCAL_ARR);
                uint32_t m_pon = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_patch_here(&jb, m_po1);
                tbc_a64_patch_here(&jb, m_po2);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, js_vals));
                tbc_a64_ubfm(&jb, 1, TBC_A64_X6, TBC_A64_X1, 60, 31);
                tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X5, TBC_A64_X5, TBC_A64_X6, 0, 0);
                tbc_a64_pair64(&jb, 1, 2, TBC_A64_X0, TBC_A64_X7, TBC_A64_X5, 0);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_OBJECT);
                uint32_t m_pook = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_NULL);
                uint32_t m_pook2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_UNDEFINED);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                tbc_a64_patch_here(&jb, m_pook2);
                tbc_a64_patch_here(&jb, m_pook);
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                int64_t doff = (int64_t)dst * 16;
                tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X3, doff);
                tbc_a64_str64(&jb, TBC_A64_X7, TBC_A64_X3, doff + 8);
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_pon);
                tbc_a64_emit_helper_call(&jb, pc, false);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_SEQ_SET:
            if (sub == 0u) {
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_RS, (int64_t)dst * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                tbc_a64_load_idx_w(&jb, TBC_A64_X1, a, w->n_i32, is_const_i32, const_i32_val);
                tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, cur_len));
                tbc_a64_ldr32(&jb, TBC_A64_X4, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, kind));

                tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X3);
                uint32_t m_oob = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);

                /* Int32Array (27) / Uint32Array (28) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT32_ARRAY);
                uint32_t m_si32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT32_ARRAY);
                uint32_t m_nsi32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_patch_here(&jb, m_si32);
                tbc_a64_load_ri(&jb, TBC_A64_X0, b);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xB82158A0u); /* str w0, [x5, w1, uxtw #2] */
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nsi32);

                /* Uint8Array (24) / Int8Array (23) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT8_ARRAY);
                uint32_t m_su8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT8_ARRAY);
                uint32_t m_nsu8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_patch_here(&jb, m_su8);
                tbc_a64_load_ri(&jb, TBC_A64_X0, b);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x382148A0u); /* strb w0, [x5, w1, uxtw] */
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nsu8);

                /* Uint16Array (26) / Int16Array (25) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT16_ARRAY);
                uint32_t m_su16 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT16_ARRAY);
                uint32_t m_nsu16 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_patch_here(&jb, m_su16);
                tbc_a64_load_ri(&jb, TBC_A64_X0, b);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x782158A0u); /* strh w0, [x5, w1, uxtw #1] */
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nsu16);

                /* Uint8ClampedArray (22) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_UINT8C_ARRAY);
                uint32_t m_nu8c = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_load_ri(&jb, TBC_A64_X0, b);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X0, 0);
                /* csel w0, wzr, w0, lt: 0x1A80B3E0 */
                tbc_a64_u32(&jb, 0x1A80B3E0u);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X0, 255);
                tbc_a64_movz(&jb, 0, TBC_A64_X6, 255, 0);
                /* csel w0, w6, w0, gt: 0x1A80C0C0 */
                tbc_a64_u32(&jb, 0x1A80C0C0u);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0x382148A0u); /* strb w0, [x5, w1, uxtw] */
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nu8c);

                /* FASTARRAY_DIRECT (103) inline bitmap + undo-logged direct I32 store */
                if (sizeof(JSValue) == 16u) {
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_DIRECT);
                    uint32_t m_ndir = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, init_len));
                    tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X3);
                    uint32_t m_doob = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, js_vals));
                    tbc_a64_ubfm(&jb, 1, TBC_A64_X6, TBC_A64_X1, 60, 31); /* lsl x6, x1, #4 */
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X5, TBC_A64_X5, TBC_A64_X6, 0,
                                        0);                        /* x5 = &js_vals[u] */
                    tbc_a64_ldr32(&jb, TBC_A64_X7, TBC_A64_X5, 8); /* oldv.tag */
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_FIRST);
                    uint32_t m_drc = tbc_a64_bcond_begin(
                        &jb, TBC_A64_CC_HS); /* unsigned >= JS_TAG_FIRST => has refcount */
                    /* Check saved_bits[u >> 6] & (1ULL << (u & 63)) */
                    tbc_a64_ubfm(&jb, 0, TBC_A64_X6, TBC_A64_X1, 6, 31); /* lsr w6, w1, #6 */
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X3, TBC_A64_X2,
                                      (int64_t)offsetof(TlrSeqDesc, saved_bits));
                    tbc_a64_u32(&jb, 0xF8667867u); /* ldr x7, [x3, x6, lsl #3] */
                    tbc_a64_movz(&jb, 1, TBC_A64_X4, 1, 0);
                    tbc_a64_shift_var(&jb, 1, 0, TBC_A64_X4, TBC_A64_X4,
                                      TBC_A64_X1); /* lslv x4, x4, x1 */
                    tbc_a64_logic_sreg(&jb, 1, 3, 0, TBC_A64_XZR, TBC_A64_X7,
                                       TBC_A64_X4); /* tst x7, x4 */
                    uint32_t m_dsaved = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    /* Check undo_top < TLR_UNDO_CAP before mutating saved_bits */
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, ts));
                    tbc_a64_ldr64(&jb, TBC_A64_X14, TBC_A64_X0,
                                  (int64_t)offsetof(TlrThreadState, undo_top));
                    tbc_a64_mov_ri64(&jb, TBC_A64_X15, TLR_UNDO_CAP);
                    tbc_a64_cmp_rr(&jb, 1, TBC_A64_X14, TBC_A64_X15);
                    uint32_t m_ducap = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);
                    /* Set saved_bits bit & push TlrUndoEntry */
                    tbc_a64_logic_sreg(&jb, 1, 1, 0, TBC_A64_X7, TBC_A64_X7,
                                       TBC_A64_X4); /* orr x7, x7, x4 */
                    tbc_a64_u32(&jb, 0xF8267867u);  /* str x7, [x3, x6, lsl #3] */
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X15, TBC_A64_X14, 1);
                    tbc_a64_str64(&jb, TBC_A64_X15, TBC_A64_X0,
                                  (int64_t)offsetof(TlrThreadState, undo_top));
                    tbc_a64_movz(&jb, 1, TBC_A64_X15, (uint16_t)sizeof(TlrUndoEntry), 0);
                    tbc_a64_u32(&jb, 0x9B000000u | ((uint32_t)TBC_A64_X15 << 16) |
                                         ((uint32_t)TBC_A64_X0 << 10) |
                                         ((uint32_t)TBC_A64_X14 << 5) |
                                         (uint32_t)TBC_A64_X14); /* madd x14, x14, x15, x0 */
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X14, TBC_A64_X14,
                                      (int64_t)offsetof(TlrThreadState, undo_arena));
                    tbc_a64_str64(&jb, TBC_A64_X5, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, slot));
                    tbc_a64_pair64(&jb, 1, 2, TBC_A64_X3, TBC_A64_X4, TBC_A64_X5, 0);
                    tbc_a64_str64(&jb, TBC_A64_X3, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, old_val));
                    tbc_a64_str64(&jb, TBC_A64_X4, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, old_val) + 8);
                    tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, obj_identity));
                    tbc_a64_str64(&jb, TBC_A64_X3, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, seq_ident));
                    tbc_a64_str32(&jb, TBC_A64_X1, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, idx));
                    tbc_a64_mem_op(&jb, 0, 0, TBC_A64_XZR, TBC_A64_X14,
                                   (int64_t)offsetof(TlrUndoEntry, owns_rc));
                    tbc_a64_patch_here(&jb, m_dsaved);
                    tbc_a64_load_ri(&jb, TBC_A64_X0, b); /* w0 zero-extended in x0 */
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                    tbc_a64_str64(&jb, TBC_A64_XZR, TBC_A64_X5, 8); /* JS_TAG_INT == 0 */
                    tbc_a64_b_patch(&jb, 0u, next_pc);
                    tbc_a64_patch_here(&jb, m_ducap);
                    tbc_a64_patch_here(&jb, m_drc);
                    tbc_a64_patch_here(&jb, m_doob);
                    tbc_a64_patch_here(&jb, m_ndir);
                }

                tbc_a64_patch_here(&jb, m_oob);
                tbc_a64_emit_helper_call(&jb, pc, false);
            } else if (sub == 1u) {
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_RS, (int64_t)dst * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                tbc_a64_load_idx_w(&jb, TBC_A64_X1, a, w->n_i32, is_const_i32, const_i32_val);
                tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, cur_len));
                tbc_a64_ldr32(&jb, TBC_A64_X4, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, kind));

                tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X3);
                uint32_t m_foob = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);

                /* Float64Array (33) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_FLOAT64_ARRAY);
                uint32_t m_nsf64 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_load_rf(&jb, 0, b);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xFC2158A0u); /* str d0, [x5, w1, uxtw #3] */
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nsf64);

                /* Float32Array (32) */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_FLOAT32_ARRAY);
                uint32_t m_nsf32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_load_rf(&jb, 0, b);
                tbc_a64_u32(&jb, 0x1E624000u); /* fcvt s0, d0 */
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xBC2158A0u); /* str s0, [x5, w1, uxtw #2] */
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_nsf32);

                /* Int32Array (27) exact integer store */
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_CLS_INT32_ARRAY);
                uint32_t m_nsfi32 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_load_rf(&jb, 0, b);
                tbc_a64_u32(&jb, 0x1E780000u); /* fcvtzs w0, d0 */
                tbc_a64_u32(&jb, 0x1E620001u); /* scvtf d1, w0 */
                tbc_a64_u32(&jb, 0x1E612000u); /* fcmp d0, d1 */
                uint32_t m_ninex = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                uint32_t m_nnan = tbc_a64_bcond_begin(&jb, TBC_A64_CC_VS);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_a64_u32(&jb, 0xB82158A0u); /* str w0, [x5, w1, uxtw #2] */
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_ninex);
                tbc_a64_patch_here(&jb, m_nnan);
                tbc_a64_patch_here(&jb, m_nsfi32);

                /* FASTARRAY_DIRECT (103) inline bitmap + undo-logged canonical F64/I32 store */

                if (sizeof(JSValue) == 16u) {
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X4, TLR_SEQ_FASTARRAY_DIRECT);
                    uint32_t m_nfdir = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, init_len));
                    tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X3);
                    uint32_t m_fdoob = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, js_vals));
                    tbc_a64_ubfm(&jb, 1, TBC_A64_X6, TBC_A64_X1, 60, 31); /* lsl x6, x1, #4 */
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X5, TBC_A64_X5, TBC_A64_X6, 0,
                                        0);                        /* x5 = &js_vals[u] */
                    tbc_a64_ldr32(&jb, TBC_A64_X7, TBC_A64_X5, 8); /* oldv.tag */
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_FIRST);
                    uint32_t m_fdrc = tbc_a64_bcond_begin(
                        &jb, TBC_A64_CC_HS); /* unsigned >= JS_TAG_FIRST => has refcount */
                    /* Check saved_bits[u >> 6] & (1ULL << (u & 63)) */
                    tbc_a64_ubfm(&jb, 0, TBC_A64_X6, TBC_A64_X1, 6, 31); /* lsr w6, w1, #6 */
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X3, TBC_A64_X2,
                                      (int64_t)offsetof(TlrSeqDesc, saved_bits));
                    tbc_a64_u32(&jb, 0xF8667867u); /* ldr x7, [x3, x6, lsl #3] */
                    tbc_a64_movz(&jb, 1, TBC_A64_X4, 1, 0);
                    tbc_a64_shift_var(&jb, 1, 0, TBC_A64_X4, TBC_A64_X4,
                                      TBC_A64_X1); /* lslv x4, x4, x1 */
                    tbc_a64_logic_sreg(&jb, 1, 3, 0, TBC_A64_XZR, TBC_A64_X7,
                                       TBC_A64_X4); /* tst x7, x4 */
                    uint32_t m_fdsaved = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    /* Check undo_top < TLR_UNDO_CAP before mutating saved_bits */
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, ts));
                    tbc_a64_ldr64(&jb, TBC_A64_X14, TBC_A64_X0,
                                  (int64_t)offsetof(TlrThreadState, undo_top));
                    tbc_a64_mov_ri64(&jb, TBC_A64_X15, TLR_UNDO_CAP);
                    tbc_a64_cmp_rr(&jb, 1, TBC_A64_X14, TBC_A64_X15);
                    uint32_t m_fducap = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);
                    /* Set saved_bits bit & push TlrUndoEntry */
                    tbc_a64_logic_sreg(&jb, 1, 1, 0, TBC_A64_X7, TBC_A64_X7,
                                       TBC_A64_X4); /* orr x7, x7, x4 */
                    tbc_a64_u32(&jb, 0xF8267867u);  /* str x7, [x3, x6, lsl #3] */
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X15, TBC_A64_X14, 1);
                    tbc_a64_str64(&jb, TBC_A64_X15, TBC_A64_X0,
                                  (int64_t)offsetof(TlrThreadState, undo_top));
                    tbc_a64_movz(&jb, 1, TBC_A64_X15, (uint16_t)sizeof(TlrUndoEntry), 0);
                    tbc_a64_u32(&jb, 0x9B000000u | ((uint32_t)TBC_A64_X15 << 16) |
                                         ((uint32_t)TBC_A64_X0 << 10) |
                                         ((uint32_t)TBC_A64_X14 << 5) |
                                         (uint32_t)TBC_A64_X14); /* madd x14, x14, x15, x0 */
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X14, TBC_A64_X14,
                                      (int64_t)offsetof(TlrThreadState, undo_arena));
                    tbc_a64_str64(&jb, TBC_A64_X5, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, slot));
                    tbc_a64_pair64(&jb, 1, 2, TBC_A64_X3, TBC_A64_X4, TBC_A64_X5, 0);
                    tbc_a64_str64(&jb, TBC_A64_X3, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, old_val));
                    tbc_a64_str64(&jb, TBC_A64_X4, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, old_val) + 8);
                    tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_X2,
                                  (int64_t)offsetof(TlrSeqDesc, obj_identity));
                    tbc_a64_str64(&jb, TBC_A64_X3, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, seq_ident));
                    tbc_a64_str32(&jb, TBC_A64_X1, TBC_A64_X14,
                                  (int64_t)offsetof(TlrUndoEntry, idx));
                    tbc_a64_mem_op(&jb, 0, 0, TBC_A64_XZR, TBC_A64_X14,
                                   (int64_t)offsetof(TlrUndoEntry, owns_rc));
                    tbc_a64_patch_here(&jb, m_fdsaved);
                    tbc_a64_load_rf(&jb, 0, b);
                    tbc_a64_u32(&jb, 0x1E780000u); /* fcvtzs w0, d0 */
                    tbc_a64_u32(&jb, 0x1E620001u); /* scvtf d1, w0 */
                    tbc_a64_u32(&jb, 0x1E612000u); /* fcmp d0, d1 */
                    uint32_t m_fd_ne = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_u32(&jb, 0x9E660006u); /* fmov x6, d0 */
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X0, 0);
                    uint32_t m_fd_nz = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_cmp_ri(&jb, 1, TBC_A64_X6, 0);
                    uint32_t m_fd_mz = tbc_a64_bcond_begin(&jb, TBC_A64_CC_LT); /* -0.0 */
                    tbc_a64_patch_here(&jb, m_fd_nz);
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                    tbc_a64_str64(&jb, TBC_A64_XZR, TBC_A64_X5, 8); /* JS_TAG_INT == 0 */
                    tbc_a64_b_patch(&jb, 0u, next_pc);
                    tbc_a64_patch_here(&jb, m_fd_ne);
                    tbc_a64_u32(&jb, 0x9E660006u); /* fmov x6, d0 */
                    tbc_a64_patch_here(&jb, m_fd_mz);
                    tbc_a64_str64(&jb, TBC_A64_X6, TBC_A64_X5, 0);
                    tbc_a64_movz(&jb, 1, TBC_A64_X7, (uint16_t)JS_TAG_FLOAT64, 0);
                    tbc_a64_str64(&jb, TBC_A64_X7, TBC_A64_X5, 8);
                    tbc_a64_b_patch(&jb, 0u, next_pc);
                    tbc_a64_patch_here(&jb, m_fducap);
                    tbc_a64_patch_here(&jb, m_fdrc);
                    tbc_a64_patch_here(&jb, m_fdoob);
                    tbc_a64_patch_here(&jb, m_nfdir);
                }

                tbc_a64_patch_here(&jb, m_foob);
                tbc_a64_emit_helper_call(&jb, pc, false);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_STR_OP:
            if (sub == TBC_STR_CHAR_CODE_I32) {
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rst));
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X3, (int64_t)a * 8);
                tbc_a64_cbz_patch(&jb, 1, TBC_A64_X2, 0, 1u, 0u);
                tbc_a64_load_idx_w(&jb, TBC_A64_X1, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_a64_ldr32(&jb, TBC_A64_X4, TBC_A64_X2, (int64_t)offsetof(TlrStrDesc, len));
                tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X4);
                tbc_a64_bcond_patch(&jb, TBC_A64_CC_HS, 1u, 0u);
                tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X2, (int64_t)offsetof(TlrStrDesc, raw));
                tbc_a64_ldrb(&jb, TBC_A64_X6, TBC_A64_X2, (int64_t)offsetof(TlrStrDesc, is_wide));
                uint32_t m_wide = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X6, 1);
                tbc_a64_u32(&jb, 0x386148A0u); /* ldrb w0, [x5, w1, uxtw] */
                uint32_t m_sdone = tbc_a64_b_begin(&jb);
                tbc_a64_patch_here(&jb, m_wide);
                tbc_a64_u32(&jb, 0x786158A0u); /* ldrh w0, [x5, w1, uxtw #1] */
                tbc_a64_patch_here(&jb, m_sdone);
                tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
            } else {
                tbc_a64_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_GET_PROP:
            if (sizeof(JSValue) == 16u &&
                (sub == TBC_TY_F64 || sub == TBC_TY_I32 || sub == TBC_TY_BOOL ||
                 sub == TBC_TY_PLAIN_OBJ || sub == TBC_TY_BOXED)) {
                uint16_t pic_idx = tbc_ext_u16(&w->code[pc + 1u], 0);
                uint16_t seq_fl = tbc_ext_u16(&w->code[pc + 1u], 1);
                if (pic_idx < w->n_pic && b < img->n_atoms) {
                    /* 1. Ensure fsp->prop_write_count == 0 */
                    tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, fsp));
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2,
                                  (int64_t)offsetof(TlrFrameState, prop_write_count));
                    uint32_t m_bloom =
                        tbc_a64_cbz_begin(&jb, 0, TBC_A64_X3, 1); /* cbnz w3, .slow */

                    /* 2. Load object JSValue & verify JS_TAG_OBJECT */
                    tbc_a64_ldr64(&jb, TBC_A64_X4, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                    int64_t ooff = (int64_t)a * 16;
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X4, ooff);
                    tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X4, ooff + 8);
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_OBJECT);
                    tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);

                    /* 3. Verify !(p[16] & 0x08) and Monomorphic JSShape* PIC probe */
                    tbc_a64_ldrb(&jb, TBC_A64_X2, TBC_A64_X0, 16);
                    tbc_a64_u32(&jb, 0x721D005Fu); /* tst w2, #0x08 */
                    uint32_t m_exo = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X0, QJS_ABI_OFF_JSObject_shape);
                    tbc_a64_ldr64(&jb, TBC_A64_X6, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, pics));
                    int64_t poff = (int64_t)pic_idx * (int64_t)sizeof(TlrPropIC);
                    tbc_a64_ldr64(&jb, TBC_A64_X7, TBC_A64_X6, poff);
                    tbc_a64_cmp_rr(&jb, 1, TBC_A64_X5, TBC_A64_X7);
                    uint32_t m_miss = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);

                    /* 3b. Support TLR_PIC_OWN (1) and 1-hop TLR_PIC_PRIV_GETTER (3) inline! */
                    uint32_t m_pg1 = 0, m_pg2 = 0, m_pg3 = 0, m_pg4 = 0, m_pg5 = 0, m_pg6 = 0;
                    tbc_a64_ldrb(&jb, TBC_A64_X1, TBC_A64_X6,
                                 poff + (int64_t)offsetof(TlrPropIC, kind));
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, TLR_PIC_OWN);
                    if ((seq_fl & TBC_PROP_OWN_ONLY) != 0u) {
                        m_pg1 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    } else {
                        uint32_t m_is_own = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                        tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, TLR_PIC_PRIV_GETTER);
                        m_pg1 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                        tbc_a64_ldrb(&jb, TBC_A64_X1, TBC_A64_X6,
                                     poff + (int64_t)offsetof(TlrPropIC, getter_hops));
                        tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, 1);
                        m_pg2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                        tbc_a64_ldr64(&jb, TBC_A64_X1, TBC_A64_X5, QJS_ABI_OFF_JSShape_proto);
                        m_pg3 = tbc_a64_cbz_begin(&jb, 1, TBC_A64_X1, 0); /* cbz x1, .slow */
                        tbc_a64_ldrb(&jb, TBC_A64_X2, TBC_A64_X1, 16);
                        tbc_a64_u32(&jb, 0x721D005Fu); /* tst w2, #0x08 */
                        m_pg4 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                        tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X1, QJS_ABI_OFF_JSObject_shape);
                        tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_X6,
                                      poff + (int64_t)offsetof(TlrPropIC, proto_shapes));
                        tbc_a64_cmp_rr(&jb, 1, TBC_A64_X2, TBC_A64_X3);
                        m_pg5 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                        tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X1, QJS_ABI_OFF_JSObject_prop);
                        /* ldrh w3, [x6 + poff + proto_slot]: load via add + ldrh */
                        tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X6,
                                      poff + (int64_t)offsetof(TlrPropIC, kind));
                        tbc_a64_ubfm(&jb, 0, TBC_A64_X3, TBC_A64_X3, 16,
                                     31); /* w3 = proto_slot (bytes 2..3 after kind,getter_hops) */
                        tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2, TBC_A64_X3, 0,
                                            4); /* pprops + proto_slot*16 */
                        tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X2, 0);
                        tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_X6,
                                      poff + (int64_t)offsetof(TlrPropIC, getter_ptr));
                        tbc_a64_cmp_rr(&jb, 1, TBC_A64_X2, TBC_A64_X3);
                        m_pg6 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                        tbc_a64_patch_here(&jb, m_is_own);
                    }

                    tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X6,
                                  poff + (int64_t)offsetof(TlrPropIC, slot));
                    tbc_a64_ldr32(&jb, TBC_A64_X2, TBC_A64_X5, QJS_ABI_OFF_JSShape_prop_count);
                    tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X2);
                    uint32_t m_scnt = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);
                    tbc_a64_ldr32(&jb, TBC_A64_X2, TBC_A64_X5, QJS_ABI_OFF_JSShape_prop_hash_mask);
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2, 1);
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X5, TBC_A64_X2, 0,
                                        2); /* sh + (mask+1)*4 */
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2,
                                      QJS_ABI_OFF_JSShape_hash_table);
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2, TBC_A64_X1, 0,
                                        3); /* sp = sp_base + slot*8 */
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, 4);
                    tbc_a64_ldr32(&jb, TBC_A64_X14, TBC_A64_X6,
                                  poff + (int64_t)offsetof(TlrPropIC, target_atom));
                    tbc_a64_cmp_rr(&jb, 0, TBC_A64_X3, TBC_A64_X14);
                    uint32_t m_satom = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, 0);
                    tbc_a64_u32(&jb, 0x7202047Fu); /* tst w3, #0xC0000000 (TMASK) */
                    uint32_t m_sflg = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X0, QJS_ABI_OFF_JSObject_prop);
                    tbc_a64_ubfm(&jb, 1, TBC_A64_X1, TBC_A64_X1, 60, 31); /* lsl x1, x1, #4 */
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X5, TBC_A64_X5, TBC_A64_X1, 0, 0);
                    tbc_a64_ldr32(&jb, TBC_A64_X7, TBC_A64_X5, 8); /* pv.tag */

                    if (sub == TBC_TY_F64) {
                        uint32_t m_nint = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X7, 1);
                        tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                        tbc_a64_u32(&jb, 0x1E620000u); /* scvtf d0, w0 */
                        tbc_a64_store_rf(&jb, 0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                        tbc_a64_patch_here(&jb, m_nint);

                        tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_FLOAT64);
                        tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                        tbc_a64_fldr64(&jb, 0, TBC_A64_X5, 0);
                        tbc_a64_store_rf(&jb, 0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                    } else if (sub == TBC_TY_I32) {
                        uint32_t m_ni = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X7, 1);
                        tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                        tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                        tbc_a64_patch_here(&jb, m_ni);
                    } else if (sub == TBC_TY_BOOL) {
                        tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_BOOL);
                        tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                        tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                        tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                    } else {
                        if (sub != TBC_TY_BOXED) {
                            tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_OBJECT);
                            uint32_t m_ok = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                            tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_NULL);
                            uint32_t m_ok2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                            tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_UNDEFINED);
                            tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                            tbc_a64_patch_here(&jb, m_ok2);
                            tbc_a64_patch_here(&jb, m_ok);
                        }
                        tbc_a64_pair64(&jb, 1, 2, TBC_A64_X0, TBC_A64_X1, TBC_A64_X5, 0);
                        int64_t doff = (int64_t)dst * 16;
                        tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X4, doff);
                        tbc_a64_str64(&jb, TBC_A64_X1, TBC_A64_X4, doff + 8);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                    }

                    tbc_a64_patch_here(&jb, m_sflg);
                    tbc_a64_patch_here(&jb, m_satom);
                    tbc_a64_patch_here(&jb, m_scnt);
                    if (m_pg1)
                        tbc_a64_patch_here(&jb, m_pg1);
                    if (m_pg2)
                        tbc_a64_patch_here(&jb, m_pg2);
                    if (m_pg3)
                        tbc_a64_patch_here(&jb, m_pg3);
                    if (m_pg4)
                        tbc_a64_patch_here(&jb, m_pg4);
                    if (m_pg5)
                        tbc_a64_patch_here(&jb, m_pg5);
                    if (m_pg6)
                        tbc_a64_patch_here(&jb, m_pg6);
                    tbc_a64_patch_here(&jb, m_exo);
                    tbc_a64_patch_here(&jb, m_bloom);
                    tbc_a64_patch_here(&jb, m_miss);
                }
            }
            tbc_a64_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_SROA_LOAD:
            if (a < w->n_sroa) {
                uint8_t vty = w->sroa_descs[a].val_ty;
                int64_t voff = (int64_t)a * (int64_t)sizeof(TbcAnyVal);
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_EF,
                              (int64_t)offsetof(TbcExecFrame, sroa_st));
                tbc_a64_ldrb(&jb, TBC_A64_X1, TBC_A64_X2, (int64_t)a);
                uint32_t m_srl = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X1, 0); /* cbz w1, .slow */
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF,
                              (int64_t)offsetof(TbcExecFrame, sroa_vals));
                if (vty == TBC_TY_F64) {
                    int dd = (dst < TBC_A64_PIN_F64) ? (int)(16u + dst) : 0;
                    tbc_a64_fldr64(&jb, dd, TBC_A64_X3, voff);
                    if (dst >= TBC_A64_PIN_F64)
                        tbc_a64_fstr64(&jb, 0, TBC_A64_RF, (int64_t)dst * 8);
                } else if (vty == TBC_TY_I32 || vty == TBC_TY_BOOL || vty == TBC_TY_CMP_FN) {
                    int dw = (dst < TBC_A64_PIN_I32) ? (int)(TBC_A64_X9 + dst) : TBC_A64_X0;
                    tbc_a64_ldr32(&jb, dw, TBC_A64_X3, voff);
                    if (dst >= TBC_A64_PIN_I32)
                        tbc_a64_str32(&jb, TBC_A64_X0, TBC_A64_RI, (int64_t)dst * 4);
                } else if (vty == TBC_TY_STR) {
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, voff);
                    tbc_a64_ldr64(&jb, TBC_A64_X4, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, rst));
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X4, (int64_t)dst * 8);
                } else {
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X3, voff);
                    tbc_a64_ldr64(&jb, TBC_A64_X1, TBC_A64_X3, voff + 8);
                    tbc_a64_ldr64(&jb, TBC_A64_X4, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                    int64_t doff = (int64_t)dst * (int64_t)sizeof(JSValue);
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X4, doff);
                    tbc_a64_str64(&jb, TBC_A64_X1, TBC_A64_X4, doff + 8);
                }
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_srl);
            }
            tbc_a64_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_SROA_STORE:
            if (dst < w->n_sroa) {
                uint8_t vty = w->sroa_descs[dst].val_ty;
                int64_t voff = (int64_t)dst * (int64_t)sizeof(TbcAnyVal);
                tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_EF,
                              (int64_t)offsetof(TbcExecFrame, sroa_st));
                tbc_a64_ldrb(&jb, TBC_A64_X1, TBC_A64_X2, (int64_t)dst);
                tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, 2);
                uint32_t m_srs = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                tbc_a64_ldr64(&jb, TBC_A64_X3, TBC_A64_EF,
                              (int64_t)offsetof(TbcExecFrame, sroa_vals));
                if (vty == TBC_TY_F64) {
                    int rd = tbc_a64_rf_reg_or_load(&jb, a, 0);
                    tbc_a64_fstr64(&jb, rd, TBC_A64_X3, voff);
                } else if (vty == TBC_TY_I32 || vty == TBC_TY_BOOL || vty == TBC_TY_CMP_FN) {
                    int rw = tbc_a64_ri_reg_or_load(&jb, a, TBC_A64_X0);
                    tbc_a64_str32(&jb, rw, TBC_A64_X3, voff);
                } else if (vty == TBC_TY_STR) {
                    tbc_a64_ldr64(&jb, TBC_A64_X4, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, rst));
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X4, (int64_t)a * 8);
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X3, voff);
                } else {
                    tbc_a64_ldr64(&jb, TBC_A64_X4, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                    int64_t aoff = (int64_t)a * (int64_t)sizeof(JSValue);
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X4, aoff);
                    tbc_a64_ldr64(&jb, TBC_A64_X1, TBC_A64_X4, aoff + 8);
                    tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X3, voff);
                    tbc_a64_str64(&jb, TBC_A64_X1, TBC_A64_X3, voff + 8);
                }
                tbc_a64_b_patch(&jb, 0u, next_pc);
                tbc_a64_patch_here(&jb, m_srs);
            }
            tbc_a64_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_DYN_PROP:
            if (sizeof(JSValue) == 16u && sub != 0u && pc + 1u < w->code_len &&
                (sub == TBC_TY_F64 || sub == TBC_TY_I32 || sub == TBC_TY_BOOL ||
                 sub == TBC_TY_PLAIN_OBJ || sub == TBC_TY_BOXED)) {
                uint16_t pic_idx = tbc_ext_u16(&w->code[pc + 1u], 0u);
                uint8_t key_ty = (uint8_t)(tbc_ext_u16(&w->code[pc + 1u], 1u) & 0xFFu);
                if (pic_idx < w->n_pic && (key_ty == TBC_TY_BOXED || key_ty == TBC_TY_PLAIN_OBJ)) {
                    int64_t poff = (int64_t)pic_idx * (int64_t)sizeof(TlrPropIC);
                    tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, fsp));
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2,
                                  (int64_t)offsetof(TlrFrameState, prop_write_count));
                    uint32_t m_dp1 = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X3, 1);

                    tbc_a64_ldr64(&jb, TBC_A64_X4, TBC_A64_EF, (int64_t)offsetof(TbcExecFrame, rv));
                    int64_t koff = (int64_t)b * 16;
                    tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X4, koff + 8);
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_SYMBOL);
                    uint32_t m_dp2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr64(&jb, TBC_A64_X2, TBC_A64_X4, koff);
                    tbc_a64_ldr64(&jb, TBC_A64_X6, TBC_A64_EF,
                                  (int64_t)offsetof(TbcExecFrame, pics));
                    tbc_a64_ldr64(&jb, TBC_A64_X7, TBC_A64_X6,
                                  poff + (int64_t)offsetof(TlrPropIC, proto_ptr));
                    tbc_a64_cmp_rr(&jb, 1, TBC_A64_X2, TBC_A64_X7);
                    uint32_t m_dp3 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);

                    int64_t ooff = (int64_t)a * 16;
                    tbc_a64_ldr64(&jb, TBC_A64_X0, TBC_A64_X4, ooff);
                    tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X4, ooff + 8);
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, JS_TAG_OBJECT);
                    uint32_t m_dp4 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldrb(&jb, TBC_A64_X2, TBC_A64_X0, 16);
                    tbc_a64_u32(&jb, 0x721D005Fu);
                    uint32_t m_dp5 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X0, QJS_ABI_OFF_JSObject_shape);
                    tbc_a64_ldr64(&jb, TBC_A64_X7, TBC_A64_X6, poff);
                    tbc_a64_cmp_rr(&jb, 1, TBC_A64_X5, TBC_A64_X7);
                    uint32_t m_dp6 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldrb(&jb, TBC_A64_X1, TBC_A64_X6,
                                 poff + (int64_t)offsetof(TlrPropIC, kind));
                    tbc_a64_cmp_ri(&jb, 0, TBC_A64_X1, TLR_PIC_OWN);
                    uint32_t m_dp7 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);

                    tbc_a64_ldr32(&jb, TBC_A64_X1, TBC_A64_X6,
                                  poff + (int64_t)offsetof(TlrPropIC, slot));
                    tbc_a64_ldr32(&jb, TBC_A64_X2, TBC_A64_X5, QJS_ABI_OFF_JSShape_prop_count);
                    tbc_a64_cmp_rr(&jb, 0, TBC_A64_X1, TBC_A64_X2);
                    uint32_t m_dp8 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_HS);
                    tbc_a64_ldr32(&jb, TBC_A64_X2, TBC_A64_X5, QJS_ABI_OFF_JSShape_prop_hash_mask);
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2, 1);
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X5, TBC_A64_X2, 0, 2);
                    tbc_a64_addsub_ri(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2,
                                      QJS_ABI_OFF_JSShape_hash_table);
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X2, TBC_A64_X2, TBC_A64_X1, 0, 3);
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, 4);
                    tbc_a64_ldr32(&jb, TBC_A64_X14, TBC_A64_X6,
                                  poff + (int64_t)offsetof(TlrPropIC, target_atom));
                    tbc_a64_cmp_rr(&jb, 0, TBC_A64_X3, TBC_A64_X14);
                    uint32_t m_dp9 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr32(&jb, TBC_A64_X3, TBC_A64_X2, 0);
                    tbc_a64_u32(&jb, 0x7202047Fu);
                    uint32_t m_dp10 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_NE);
                    tbc_a64_ldr64(&jb, TBC_A64_X5, TBC_A64_X0, QJS_ABI_OFF_JSObject_prop);
                    tbc_a64_ubfm(&jb, 1, TBC_A64_X1, TBC_A64_X1, 60, 31);
                    tbc_a64_addsub_sreg(&jb, 1, 0, 0, TBC_A64_X5, TBC_A64_X5, TBC_A64_X1, 0, 0);
                    tbc_a64_ldr32(&jb, TBC_A64_X7, TBC_A64_X5, 8);

                    if (sub == TBC_TY_F64) {
                        uint32_t m_nint = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X7, 1);
                        tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                        tbc_a64_u32(&jb, 0x1E620000u);
                        tbc_a64_store_rf(&jb, 0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                        tbc_a64_patch_here(&jb, m_nint);
                        tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_FLOAT64);
                        tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                        tbc_a64_fldr64(&jb, 0, TBC_A64_X5, 0);
                        tbc_a64_store_rf(&jb, 0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                    } else if (sub == TBC_TY_I32) {
                        uint32_t m_ni = tbc_a64_cbz_begin(&jb, 0, TBC_A64_X7, 1);
                        tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                        tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                        tbc_a64_patch_here(&jb, m_ni);
                    } else if (sub == TBC_TY_BOOL) {
                        tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_BOOL);
                        tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                        tbc_a64_ldr32(&jb, TBC_A64_X0, TBC_A64_X5, 0);
                        tbc_a64_store_ri(&jb, TBC_A64_X0, dst);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                    } else {
                        if (sub != TBC_TY_BOXED) {
                            tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_OBJECT);
                            uint32_t m_ok = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                            tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_NULL);
                            uint32_t m_ok2 = tbc_a64_bcond_begin(&jb, TBC_A64_CC_EQ);
                            tbc_a64_cmp_ri(&jb, 0, TBC_A64_X7, JS_TAG_UNDEFINED);
                            tbc_a64_bcond_patch(&jb, TBC_A64_CC_NE, 1u, 0u);
                            tbc_a64_patch_here(&jb, m_ok2);
                            tbc_a64_patch_here(&jb, m_ok);
                        }
                        tbc_a64_pair64(&jb, 1, 2, TBC_A64_X0, TBC_A64_X1, TBC_A64_X5, 0);
                        int64_t doff = (int64_t)dst * 16;
                        tbc_a64_str64(&jb, TBC_A64_X0, TBC_A64_X4, doff);
                        tbc_a64_str64(&jb, TBC_A64_X1, TBC_A64_X4, doff + 8);
                        tbc_a64_b_patch(&jb, 0u, next_pc);
                    }
                    tbc_a64_patch_here(&jb, m_dp10);
                    tbc_a64_patch_here(&jb, m_dp9);
                    tbc_a64_patch_here(&jb, m_dp8);
                    tbc_a64_patch_here(&jb, m_dp7);
                    tbc_a64_patch_here(&jb, m_dp6);
                    tbc_a64_patch_here(&jb, m_dp5);
                    tbc_a64_patch_here(&jb, m_dp4);
                    tbc_a64_patch_here(&jb, m_dp3);
                    tbc_a64_patch_here(&jb, m_dp2);
                    tbc_a64_patch_here(&jb, m_dp1);
                }
            }
            tbc_a64_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_CALL_WORKER:
            tbc_a64_spill_pinned(&jb);
            tbc_a64_mov_rr(&jb, 1, TBC_A64_X0, TBC_A64_EF);
            tbc_a64_mov_ri32(&jb, TBC_A64_X1, (int32_t)pc);
            tbc_a64_call_abs(&jb, (uint64_t)(uintptr_t)&tbc_jit_call_worker_fast);
            tbc_a64_cmp_ri(&jb, 0, TBC_A64_X0, 0);
            tbc_a64_bcond_patch(&jb, TBC_A64_CC_LT, 1u, 0u);
            tbc_a64_bcond_patch(&jb, TBC_A64_CC_GT, 2u, 0u);
            tbc_a64_reload_pinned(&jb);
            break;

        default:
            tbc_a64_emit_helper_call(&jb, pc, false);
            break;
        }

        pc = next_pc;
    }
    pc_offs[w->code_len] = jb.len;

    uint32_t off_ret_ok = jb.len;
    tbc_a64_movz(&jb, 0, TBC_A64_X0, 0, 0);
    uint32_t m_ret = tbc_a64_b_begin(&jb);

    uint32_t off_exc = jb.len;
    tbc_a64_movz(&jb, 0, TBC_A64_X0, 1, 0);
    uint32_t m_exc = tbc_a64_b_begin(&jb);

    uint32_t off_deopt = jb.len;
    tbc_a64_movn(&jb, 0, TBC_A64_X0, 0, 0); /* mov w0, #-1 */

    tbc_a64_patch_here(&jb, m_ret);
    tbc_a64_patch_here(&jb, m_exc);
    tbc_a64_pair64(&jb, 1, 2, TBC_A64_FP64, TBC_A64_X24, TBC_A64_SP, 48);
    tbc_a64_pair64(&jb, 1, 2, TBC_A64_RF, TBC_A64_RS, TBC_A64_SP, 32);
    tbc_a64_pair64(&jb, 1, 2, TBC_A64_EF, TBC_A64_RI, TBC_A64_SP, 16);
    tbc_a64_pair64(&jb, 1, 1, TBC_A64_FP, TBC_A64_LR, TBC_A64_SP, 64);
    tbc_a64_u32(&jb, 0xD65F03C0u); /* ret */

    free(jmp_tgt);
    free(ri_defs);
    free(entry_const_ok);
    free(is_const_i32);
    free(const_i32_val);

    if (jb.oom || jb.len == 0u || (jb.len & 3u) != 0u) {
        free(jb.buf);
        free(jb.patches);
        free(pc_offs);
        return false;
    }

    for (uint32_t i = 0; i < jb.patch_cnt; i++) {
        const TbcA64Patch *p = &jb.patches[i];
        uint32_t dst_off;
        if (p->kind == 0u) {
            if (p->target_pc > w->code_len) {
                free(jb.buf);
                free(jb.patches);
                free(pc_offs);
                return false;
            }
            dst_off = pc_offs[p->target_pc];
        } else if (p->kind == 1u) {
            dst_off = off_deopt;
        } else if (p->kind == 2u) {
            dst_off = off_exc;
        } else {
            dst_off = off_ret_ok;
        }
        int32_t rel_words = ((int32_t)dst_off - (int32_t)p->code_pos) >> 2;
        uint32_t insn = 0;
        memcpy(&insn, jb.buf + p->code_pos, 4u);
        if (p->is_b26) {
            if (TLR_UNLIKELY(rel_words < -(1 << 25) || rel_words >= (1 << 25))) {
                free(jb.buf);
                free(jb.patches);
                free(pc_offs);
                return false;
            }
            insn = (insn & 0xFC000000u) | ((uint32_t)rel_words & 0x03FFFFFFu);
        } else {
            if (TLR_UNLIKELY(rel_words < -(1 << 18) || rel_words >= (1 << 18))) {
                free(jb.buf);
                free(jb.patches);
                free(pc_offs);
                return false;
            }
            insn = (insn & 0xFF00001Fu) | (((uint32_t)rel_words & 0x7FFFFu) << 5);
        }
        memcpy(jb.buf + p->code_pos, &insn, 4u);
    }

    free(jb.patches);
    free(pc_offs);
    void *mem = tbc_alloc_jit_slab_code(img, jb.buf, jb.len);
    free(jb.buf);
    if (!mem)
        return false;
    w->jit_mem = NULL;
    w->jit_map_len = 0u;
    w->jit_fn = (TbcJitEntryFn)(uintptr_t)mem;
    return true;
}

#endif /* TBC_HAS_NATIVE_JIT && (__aarch64__ || _M_ARM64) */
