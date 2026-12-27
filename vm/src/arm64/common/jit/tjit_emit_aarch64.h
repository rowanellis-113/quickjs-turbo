/* QuickJS-Turbo Baseline JIT (TJIT) — Ultra-Thin AArch64 (ARM64) Fixed-Width Native Emitter.
 *
 * Features:
 *  - 32-bit fixed-width instruction buffer sharing the TJitBuf / TJitPatch contract with SysV-64.
 *  - Optimal 1..4 word 64-bit immediate materializer (choosing MOVZ vs inverted MOVN base).
 *  - Single-instruction 16-byte JSValue pair load/store (LDP/STP) with large-offset IP1 fallback.
 *  - Overflow-checked 32-bit Int32 ALU (ADDS/SUBS/NEGS/SMULL + B.VS) & zero-flag-clobber TBZ/TBNZ.
 *  - IEEE-754 Float64 scalar instructions (FADD/FSUB/FMUL/FDIV/FSQRT/FCMP/SCVTF/FCVTZS/FJCVTZS/FMOV).
 *  - Fixed-width label linker (B/BL imm26 +/-128 MiB, B.cond/CBZ/ADR imm19 +/-1 MiB, TBZ imm14 +/-32 KiB)
 *    plus external BL26 relocation and automatic 64-bit MOVZ/MOVK+BLR veneer calls.
 *  - Split L1 I-cache / D-cache coherence via __builtin___clear_cache and BRK #0 (0xD4200000) trap fill.
 */
#ifndef QJS_TJIT_EMIT_AARCH64_H
#define QJS_TJIT_EMIT_AARCH64_H

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "tjit_abi_aarch64.h"

/* AArch64 condition codes (NZCV) */
enum {
    A64_CC_EQ = 0x0, /* Z == 1 (equal) */
    A64_CC_NE = 0x1, /* Z == 0 (not equal) */
    A64_CC_CS = 0x2, /* C == 1 (carry set / unsigned >=) */
    A64_CC_HS = 0x2, /* alias: unsigned higher or same */
    A64_CC_CC = 0x3, /* C == 0 (carry clear / unsigned <) */
    A64_CC_LO = 0x3, /* alias: unsigned lower */
    A64_CC_MI = 0x4, /* N == 1 (minus / negative) */
    A64_CC_PL = 0x5, /* N == 0 (plus / positive or zero) */
    A64_CC_VS = 0x6, /* V == 1 (signed overflow / FP unordered NaN) */
    A64_CC_VC = 0x7, /* V == 0 (no overflow / FP ordered) */
    A64_CC_HI = 0x8, /* C == 1 && Z == 0 (unsigned >) */
    A64_CC_LS = 0x9, /* C == 0 || Z == 1 (unsigned <=) */
    A64_CC_GE = 0xA, /* N == V (signed >=) */
    A64_CC_LT = 0xB, /* N != V (signed <) */
    A64_CC_GT = 0xC, /* Z == 0 && N == V (signed >) */
    A64_CC_LE = 0xD, /* Z == 1 || N != V (signed <=) */
    A64_CC_AL = 0xE, /* always */
    A64_CC_NV = 0xF
};

/* Patch kinds for internal label fixups and external code-arena relocations */
enum {
    TJIT_PATCH_A64_B26 = 0, /* B / BL imm26: +/- 128 MiB, bits [25:0] = rel >> 2 */
    TJIT_PATCH_A64_IMM19 =
        1, /* B.cond / CBZ / CBNZ / ADR: +/- 1 MiB, bits [23:5] = rel >> 2 (or byte rel for ADR) */
    TJIT_PATCH_A64_ADR19 =
        2, /* ADR Xd, label: +/- 1 MiB byte-accurate (immlo[30:29], immhi[23:5]) */
    TJIT_PATCH_A64_TBZ14 = 3, /* TBZ / TBNZ imm14: +/- 32 KiB, bits [18:5] = rel >> 2 */
    TJIT_PATCH_EXT_REL32 = 4  /* External B / BL imm26 target resolved at arena publish time */
};

/* AArch64 BRK #0 trap instruction encoding */
#define A64_INSN_NOP 0xD503201Fu
#define A64_INSN_BRK0 0xD4200000u
#define A64_INSN_BTI_C 0xD503245Fu

#define TJIT_INLINE_LABELS 256u
#define TJIT_INLINE_PATCHES 256u

typedef struct TJitPatch {
    uint32_t disp_off; /* byte offset of 32-bit AArch64 instruction in buf */
    uint8_t kind;
    uint8_t cc;
    uint8_t is_short;
    uint8_t pad;
    union {
        uint64_t target_addr; /* absolute target address (for TJIT_PATCH_EXT_REL32) */
        int32_t target_lbl;   /* target label index in labels[] (for internal branches) */
    };
} TJitPatch;
_Static_assert(sizeof(TJitPatch) == 16, "TJitPatch compact 16B layout");

typedef struct TJitBuf {
    uint8_t *buf;
    uint32_t len;
    uint32_t cap;
    int32_t *labels; /* label_id -> byte offset (-1 if unbound) */
    uint32_t label_cnt;
    uint32_t label_cap;
    TJitPatch *patches;
    uint32_t patch_cnt;
    uint32_t patch_cap;
    int oom;
    uint8_t inline_buf[4096];
    int32_t inline_labels[TJIT_INLINE_LABELS];
    TJitPatch inline_patches[TJIT_INLINE_PATCHES];
} TJitBuf;

static inline void tb_init(TJitBuf *b)
{
    b->buf = b->inline_buf;
    b->len = 0;
    b->cap = sizeof(b->inline_buf);
    b->labels = b->inline_labels;
    b->label_cnt = 0;
    b->label_cap = TJIT_INLINE_LABELS;
    b->patches = b->inline_patches;
    b->patch_cnt = 0;
    b->patch_cap = TJIT_INLINE_PATCHES;
    b->oom = 0;
}

static inline void tb_free(TJitBuf *b)
{
    if (b->buf && b->buf != b->inline_buf)
        free(b->buf);
    if (b->labels && b->labels != b->inline_labels)
        free(b->labels);
    if (b->patches && b->patches != b->inline_patches)
        free(b->patches);
}

static inline int tb_reserve(TJitBuf *b, uint32_t extra)
{
    if (b->oom)
        return 0;
    if (b->len + extra <= b->cap)
        return 1;
    uint32_t ncap = b->cap * 2u;
    while (ncap < b->len + extra)
        ncap *= 2u;
    uint8_t *nb = (uint8_t *)malloc(ncap);
    if (!nb) {
        b->oom = 1;
        return 0;
    }
    memcpy(nb, b->buf, b->len);
    if (b->buf != b->inline_buf)
        free(b->buf);
    b->buf = nb;
    b->cap = ncap;
    return 1;
}

static inline void tb_u32(TJitBuf *b, uint32_t insn)
{
    if (tb_reserve(b, 4u)) {
        memcpy(b->buf + b->len, &insn, 4u);
        b->len += 4u;
    }
}

static inline void tb_u64(TJitBuf *b, uint64_t val)
{
    if (tb_reserve(b, 8u)) {
        memcpy(b->buf + b->len, &val, 8u);
        b->len += 8u;
    }
}

static inline int32_t tb_new_label(TJitBuf *b)
{
    if (b->oom)
        return -1;
    if (b->label_cnt >= b->label_cap) {
        uint32_t ncap = b->label_cap ? b->label_cap * 2u : TJIT_INLINE_LABELS;
        int32_t *nl;
        if (b->labels == b->inline_labels) {
            nl = (int32_t *)malloc(ncap * sizeof(int32_t));
            if (nl)
                memcpy(nl, b->inline_labels, b->label_cnt * sizeof(int32_t));
        } else {
            nl = (int32_t *)realloc(b->labels, ncap * sizeof(int32_t));
        }
        if (!nl) {
            b->oom = 1;
            return -1;
        }
        b->labels = nl;
        b->label_cap = ncap;
    }
    int32_t id = (int32_t)b->label_cnt++;
    b->labels[id] = -1;
    return id;
}

static inline void tb_bind_label(TJitBuf *b, int32_t lbl)
{
    if (lbl >= 0 && (uint32_t)lbl < b->label_cnt)
        b->labels[lbl] = (int32_t)b->len;
}

static inline void tb_add_patch_ex(TJitBuf *b, uint32_t off, int32_t lbl, uint64_t addr,
                                   uint8_t kind, uint8_t cc)
{
    if (b->oom)
        return;
    if (b->patch_cnt >= b->patch_cap) {
        uint32_t ncap = b->patch_cap ? b->patch_cap * 2u : TJIT_INLINE_PATCHES;
        TJitPatch *np;
        if (b->patches == b->inline_patches) {
            np = (TJitPatch *)malloc(ncap * sizeof(TJitPatch));
            if (np)
                memcpy(np, b->inline_patches, b->patch_cnt * sizeof(TJitPatch));
        } else {
            np = (TJitPatch *)realloc(b->patches, ncap * sizeof(TJitPatch));
        }
        if (!np) {
            b->oom = 1;
            return;
        }
        b->patches = np;
        b->patch_cap = ncap;
    }
    TJitPatch *p = &b->patches[b->patch_cnt++];
    p->disp_off = off;
    p->kind = kind;
    p->cc = cc;
    p->is_short = 0;
    p->pad = 0;
    if (kind == TJIT_PATCH_EXT_REL32)
        p->target_addr = addr;
    else
        p->target_lbl = lbl;
}

/* ============================================================================
 * 1. System, Hints & Traps
 * ============================================================================ */
static inline void a64_bti_c(TJitBuf *b)
{
    tb_u32(b, A64_INSN_BTI_C);
}
static inline void a64_brk(TJitBuf *b, uint16_t imm16)
{
    tb_u32(b, 0xD4200000u | ((uint32_t)imm16 << 5));
}

/* ============================================================================
 * 2. Wide Immediate Materialization (MOVZ / MOVN / MOVK)
 * ============================================================================ */
static inline void a64_movz(TJitBuf *b, int is64, int rd, uint16_t imm16, int hw_shift)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t hw = ((uint32_t)(hw_shift / 16) & 3u) << 21;
    tb_u32(b, sf | 0x52800000u | hw | ((uint32_t)imm16 << 5) | ((uint32_t)rd & 31u));
}

static inline void a64_movn(TJitBuf *b, int is64, int rd, uint16_t imm16, int hw_shift)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t hw = ((uint32_t)(hw_shift / 16) & 3u) << 21;
    tb_u32(b, sf | 0x12800000u | hw | ((uint32_t)imm16 << 5) | ((uint32_t)rd & 31u));
}

static inline void a64_movk(TJitBuf *b, int is64, int rd, uint16_t imm16, int hw_shift)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t hw = ((uint32_t)(hw_shift / 16) & 3u) << 21;
    tb_u32(b, sf | 0x72800000u | hw | ((uint32_t)imm16 << 5) | ((uint32_t)rd & 31u));
}

/* Optimal 1..4 instruction 64-bit constant materialization.
 * Counts 0x0000 vs 0xFFFF halfwords to choose MOVZ vs MOVN as the base word. */
static inline void a64_mov_ri64(TJitBuf *b, int rd, uint64_t val)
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
        a64_movz(b, 1, rd, 0, 0);
        return;
    }
    if (ones_cnt == 4) {
        a64_movn(b, 1, rd, 0, 0);
        return;
    }
    if (ones_cnt > zero_cnt) {
        int first = 1;
        for (int i = 0; i < 4; i++) {
            if (hw[i] != 0xFFFFu) {
                if (first) {
                    a64_movn(b, 1, rd, (uint16_t)~hw[i], i * 16);
                    first = 0;
                } else {
                    a64_movk(b, 1, rd, hw[i], i * 16);
                }
            }
        }
    } else {
        int first = 1;
        for (int i = 0; i < 4; i++) {
            if (hw[i] != 0x0000u) {
                if (first) {
                    a64_movz(b, 1, rd, hw[i], i * 16);
                    first = 0;
                } else {
                    a64_movk(b, 1, rd, hw[i], i * 16);
                }
            }
        }
    }
}

static inline void a64_mov_ri32(TJitBuf *b, int rd, int32_t val)
{
    uint32_t u = (uint32_t)val;
    if ((u & 0xFFFF0000u) == 0u) {
        a64_movz(b, 0, rd, (uint16_t)u, 0);
    } else if ((u & 0xFFFF0000u) == 0xFFFF0000u) {
        a64_movn(b, 0, rd, (uint16_t)~u, 0);
    } else if ((u & 0x0000FFFFu) == 0u) {
        a64_movz(b, 0, rd, (uint16_t)(u >> 16), 16);
    } else {
        a64_movz(b, 0, rd, (uint16_t)(u & 0xFFFFu), 0);
        a64_movk(b, 0, rd, (uint16_t)(u >> 16), 16);
    }
}

/* ============================================================================
 * 3. Integer ALU, Shifts, Extensions & Conditional Select
 * ============================================================================ */
/* Register-to-register move (ORR Rd, XZR, Rm for non-SP; ADD Rd, Rn, #0 when SP involved) */
static inline void a64_mov_sp(TJitBuf *b, int rd, int rn)
{
    tb_u32(b, 0x91000000u | (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void a64_mov_rr(TJitBuf *b, int is64, int rd, int rm)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tb_u32(b, sf | 0x2A0003E0u | (((uint32_t)rm & 31u) << 16) | ((uint32_t)rd & 31u));
}

/* Shifted-register ADD/ADDS/SUB/SUBS: shift_type: 0=LSL, 1=LSR, 2=ASR */
static inline void a64_addsub_sreg(TJitBuf *b, int is64, int is_sub, int set_flags, int rd, int rn,
                                   int rm, int shift_type, int shift_amt)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = is_sub ? (1u << 30) : 0u;
    uint32_t s = set_flags ? (1u << 29) : 0u;
    uint32_t sh = ((uint32_t)shift_type & 3u) << 22;
    uint32_t im = ((uint32_t)shift_amt & 63u) << 10;
    tb_u32(b, sf | op | s | 0x0B000000u | sh | (((uint32_t)rm & 31u) << 16) | im |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void a64_add_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_addsub_sreg(b, is64, 0, 0, rd, rn, rm, 0, 0);
}
static inline void a64_adds_rr32(TJitBuf *b, int rd, int rn, int rm)
{
    a64_addsub_sreg(b, 0, 0, 1, rd, rn, rm, 0, 0);
}
static inline void a64_sub_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_addsub_sreg(b, is64, 1, 0, rd, rn, rm, 0, 0);
}
static inline void a64_subs_rr32(TJitBuf *b, int rd, int rn, int rm)
{
    a64_addsub_sreg(b, 0, 1, 1, rd, rn, rm, 0, 0);
}
static inline void a64_cmp_rr(TJitBuf *b, int is64, int rn, int rm)
{
    a64_addsub_sreg(b, is64, 1, 1, A64_XZR, rn, rm, 0, 0);
}
static inline void a64_negs_r32(TJitBuf *b, int rd, int rm)
{
    a64_addsub_sreg(b, 0, 1, 1, rd, A64_XZR, rm, 0, 0);
}

/* Extended-register ADD (supports SP as base/dst, e.g., ADD Xd, SP, Xm) */
static inline void a64_add_ext64(TJitBuf *b, int rd, int rn_sp, int rm, int lsl_0_to_4)
{
    if ((unsigned)lsl_0_to_4 > 4u && rd != A64_SP && rn_sp != A64_SP) {
        a64_addsub_sreg(b, 1, 0, 0, rd, rn_sp, rm, 0, lsl_0_to_4 & 63);
        return;
    }
    uint32_t imm3 = ((uint32_t)lsl_0_to_4 & 7u) << 10;
    /* option = 011 (UXTX / LSL 64-bit) */
    tb_u32(b, 0x8B206000u | (((uint32_t)rm & 31u) << 16) | imm3 | (((uint32_t)rn_sp & 31u) << 5) |
                  ((uint32_t)rd & 31u));
}

/* Immediate ADD/ADDS/SUB/SUBS: encodes uimm12 or (uimm12 << 12), falling back to scratch IP0 */
static inline void a64_addsub_imm_raw(TJitBuf *b, int is64, int is_sub, int set_flags, int rd,
                                      int rn, uint32_t uimm12, int shift12)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = is_sub ? (1u << 30) : 0u;
    uint32_t s = set_flags ? (1u << 29) : 0u;
    uint32_t sh = shift12 ? (1u << 22) : 0u;
    tb_u32(b, sf | op | s | 0x11000000u | sh | ((uimm12 & 0xFFFu) << 10) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void a64_addsub_ri(TJitBuf *b, int is64, int is_sub, int set_flags, int rd, int rn,
                                 int64_t imm)
{
    if (imm < 0) {
        is_sub = !is_sub;
        imm = -imm;
    }
    uint64_t u = (uint64_t)imm;
    if (u <= 0xFFFu) {
        a64_addsub_imm_raw(b, is64, is_sub, set_flags, rd, rn, (uint32_t)u, 0);
    } else if ((u & 0xFFFu) == 0u && (u >> 12) <= 0xFFFu) {
        a64_addsub_imm_raw(b, is64, is_sub, set_flags, rd, rn, (uint32_t)(u >> 12), 1);
    } else if (!set_flags && u <= 0xFFFFFFu) {
        a64_addsub_imm_raw(b, is64, is_sub, 0, rd, rn, (uint32_t)(u >> 12), 1);
        a64_addsub_imm_raw(b, is64, is_sub, 0, rd, rd, (uint32_t)(u & 0xFFFu), 0);
    } else {
        a64_mov_ri64(b, A64_IP0, u);
        if (rn == A64_SP || rd == A64_SP) {
            if (is_sub)
                tb_u32(b, (is64 ? (1u << 31) : 0u) | (set_flags ? (1u << 29) : 0u) | 0x4B206000u |
                              (A64_IP0 << 16) | (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
            else
                tb_u32(b, (is64 ? (1u << 31) : 0u) | (set_flags ? (1u << 29) : 0u) | 0x0B206000u |
                              (A64_IP0 << 16) | (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
        } else {
            a64_addsub_sreg(b, is64, is_sub, set_flags, rd, rn, A64_IP0, 0, 0);
        }
    }
}

static inline void a64_add_ri(TJitBuf *b, int is64, int rd, int rn, int64_t imm)
{
    a64_addsub_ri(b, is64, 0, 0, rd, rn, imm);
}
static inline void a64_sub_ri(TJitBuf *b, int is64, int rd, int rn, int64_t imm)
{
    a64_addsub_ri(b, is64, 1, 0, rd, rn, imm);
}
static inline void a64_adds_ri32(TJitBuf *b, int rd, int rn, int32_t imm)
{
    a64_addsub_ri(b, 0, 0, 1, rd, rn, imm);
}
static inline void a64_subs_ri32(TJitBuf *b, int rd, int rn, int32_t imm)
{
    a64_addsub_ri(b, 0, 1, 1, rd, rn, imm);
}
static inline void a64_cmp_ri(TJitBuf *b, int is64, int rn, int64_t imm)
{
    a64_addsub_ri(b, is64, 1, 1, A64_XZR, rn, imm);
}
static inline void a64_cmn_ri(TJitBuf *b, int is64, int rn, int64_t imm)
{
    a64_addsub_ri(b, is64, 0, 1, A64_XZR, rn, imm);
}

/* Multiply / Divide */
static inline void a64_madd(TJitBuf *b, int is64, int rd, int rn, int rm, int ra)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tb_u32(b, sf | 0x1B000000u | (((uint32_t)rm & 31u) << 16) | (((uint32_t)ra & 31u) << 10) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}
static inline void a64_msub(TJitBuf *b, int is64, int rd, int rn, int rm, int ra)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tb_u32(b, sf | 0x1B008000u | (((uint32_t)rm & 31u) << 16) | (((uint32_t)ra & 31u) << 10) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}
static inline void a64_mul_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_madd(b, is64, rd, rn, rm, A64_XZR);
}
/* SMULL Xd, Wn, Wm (signed 32x32 -> 64-bit product: exact Int32 overflow check via CMP Xd, Wd, SXTW) */
static inline void a64_smull_rr(TJitBuf *b, int xd, int wn, int wm)
{
    tb_u32(b, 0x9B207C00u | (((uint32_t)wm & 31u) << 16) | (((uint32_t)wn & 31u) << 5) |
                  ((uint32_t)xd & 31u));
}
/* CMP Xn, Wm, SXTW (checks if 64-bit Xn fits in signed 32-bit int32_t: A64_CC_NE => overflow!) */
static inline void a64_cmp_sxtw(TJitBuf *b, int xn, int wm)
{
    /* SUBS XZR, Xn, Wm, SXTW #0 -> option = 110 (SXTW) */
    tb_u32(b, 0xEB20C01Fu | (((uint32_t)wm & 31u) << 16) | (((uint32_t)xn & 31u) << 5));
}
static inline void a64_udiv_rr32(TJitBuf *b, int wd, int wn, int wm)
{
    tb_u32(b, 0x1AC00800u | (((uint32_t)wm & 31u) << 16) | (((uint32_t)wn & 31u) << 5) |
                  ((uint32_t)wd & 31u));
}
static inline void a64_sdiv_rr64(TJitBuf *b, int xd, int xn, int xm)
{
    tb_u32(b, 0x9AC00C00u | (((uint32_t)xm & 31u) << 16) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)xd & 31u));
}

/* Shifted-register Logical: opc: 0=AND, 1=ORR, 2=EOR, 3=ANDS; inv=1 for BIC/ORN/EON/BICS */
static inline void a64_logic_sreg(TJitBuf *b, int is64, int opc, int inv, int rd, int rn, int rm,
                                  int shift_type, int shift_amt)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t op = ((uint32_t)opc & 3u) << 29;
    uint32_t sh = ((uint32_t)shift_type & 3u) << 22;
    uint32_t n = inv ? (1u << 21) : 0u;
    uint32_t im = ((uint32_t)shift_amt & 63u) << 10;
    tb_u32(b, sf | op | 0x0A000000u | sh | n | (((uint32_t)rm & 31u) << 16) | im |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}

static inline void a64_and_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_logic_sreg(b, is64, 0, 0, rd, rn, rm, 0, 0);
}
static inline void a64_orr_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_logic_sreg(b, is64, 1, 0, rd, rn, rm, 0, 0);
}
static inline void a64_mvn_rr(TJitBuf *b, int is64, int rd, int rm)
{
    a64_logic_sreg(b, is64, 1, 1, rd, A64_XZR, rm, 0, 0);
}
static inline void a64_eor_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_logic_sreg(b, is64, 2, 0, rd, rn, rm, 0, 0);
}
static inline void a64_tst_rr(TJitBuf *b, int is64, int rn, int rm)
{
    a64_logic_sreg(b, is64, 3, 0, A64_XZR, rn, rm, 0, 0);
}

/* Variable shifts: LSLV (0), LSRV (1), ASRV (2), RORV (3) */
static inline void a64_shift_var(TJitBuf *b, int is64, int op2, int rd, int rn, int rm)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tb_u32(b, sf | 0x1AC02000u | (((uint32_t)rm & 31u) << 16) | (((uint32_t)op2 & 3u) << 10) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}
static inline void a64_lslv_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_shift_var(b, is64, 0, rd, rn, rm);
}
static inline void a64_lsrv_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_shift_var(b, is64, 1, rd, rn, rm);
}
static inline void a64_asrv_rr(TJitBuf *b, int is64, int rd, int rn, int rm)
{
    a64_shift_var(b, is64, 2, rd, rn, rm);
}

/* Bitfield move UBFM / SBFM (immediate shifts & sign/zero extensions) */
static inline void a64_ubfm(TJitBuf *b, int is64, int rd, int rn, int immr, int imms)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t n = is64 ? (1u << 22) : 0u;
    tb_u32(b, sf | 0x53000000u | n | (((uint32_t)immr & 63u) << 16) |
                  (((uint32_t)imms & 63u) << 10) | (((uint32_t)rn & 31u) << 5) |
                  ((uint32_t)rd & 31u));
}
static inline void a64_sbfm(TJitBuf *b, int is64, int rd, int rn, int immr, int imms)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t n = is64 ? (1u << 22) : 0u;
    tb_u32(b, sf | 0x13000000u | n | (((uint32_t)immr & 63u) << 16) |
                  (((uint32_t)imms & 63u) << 10) | (((uint32_t)rn & 31u) << 5) |
                  ((uint32_t)rd & 31u));
}

static inline void a64_lsl_ri(TJitBuf *b, int is64, int rd, int rn, int shift)
{
    int width = is64 ? 64 : 32;
    int s = shift & (width - 1);
    if (s == 0)
        a64_mov_rr(b, is64, rd, rn);
    else
        a64_ubfm(b, is64, rd, rn, (width - s) & (width - 1), width - 1 - s);
}
static inline void a64_lsr_ri(TJitBuf *b, int is64, int rd, int rn, int shift)
{
    int width = is64 ? 64 : 32;
    int s = shift & (width - 1);
    a64_ubfm(b, is64, rd, rn, s, width - 1);
}
static inline void a64_asr_ri(TJitBuf *b, int is64, int rd, int rn, int shift)
{
    int width = is64 ? 64 : 32;
    int s = shift & (width - 1);
    a64_sbfm(b, is64, rd, rn, s, width - 1);
}

static inline void a64_sxtw(TJitBuf *b, int xd, int wn)
{
    a64_sbfm(b, 1, xd, wn, 0, 31);
}
static inline void a64_sxtb(TJitBuf *b, int is64, int rd, int wn)
{
    a64_sbfm(b, is64, rd, wn, 0, 7);
}
static inline void a64_sxth(TJitBuf *b, int is64, int rd, int wn)
{
    a64_sbfm(b, is64, rd, wn, 0, 15);
}
static inline void a64_uxtw(TJitBuf *b, int xd, int wn)
{
    a64_mov_rr(b, 0, xd, wn);
}

/* Conditional Select (CSEL / CSINC / CSET) */
static inline void a64_csel(TJitBuf *b, int is64, int rd, int rn, int rm, uint8_t cc)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tb_u32(b, sf | 0x1A800000u | (((uint32_t)rm & 31u) << 16) | (((uint32_t)cc & 15u) << 12) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}
static inline void a64_csinc(TJitBuf *b, int is64, int rd, int rn, int rm, uint8_t cc)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    tb_u32(b, sf | 0x1A800400u | (((uint32_t)rm & 31u) << 16) | (((uint32_t)cc & 15u) << 12) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rd & 31u));
}
static inline void a64_cset(TJitBuf *b, int is64, int rd, uint8_t cc)
{
    a64_csinc(b, is64, rd, A64_XZR, A64_XZR, cc ^ 1u);
}

/* ============================================================================
 * 4. Memory Loads / Stores & 16-Byte JSValue Pair LDP/STP
 * ============================================================================ */
/* Core LDR/STR helper supporting unsigned scaled imm12, signed unscaled imm9 (LDUR/STUR),
 * or automatic IP1 scratch base adjustment for arbitrary byte displacements.
 * size_log2: 0=8b, 1=16b, 2=32b, 3=64b; opc: 0=STR, 1=LDR, 2=LDRSW(size_log2=2) */
static inline void a64_mem_op(TJitBuf *b, int size_log2, int opc, int rt, int rn, int64_t byte_off)
{
    uint32_t sz = ((uint32_t)size_log2 & 3u) << 30;
    uint32_t op = ((uint32_t)opc & 3u) << 22;
    uint32_t scale = 1u << size_log2;
    if (byte_off >= 0 && ((uint64_t)byte_off & (scale - 1u)) == 0u &&
        ((uint64_t)byte_off >> size_log2) <= 0xFFFu) {
        uint32_t uimm12 = (uint32_t)((uint64_t)byte_off >> size_log2);
        tb_u32(b, sz | 0x39000000u | op | (uimm12 << 10) | (((uint32_t)rn & 31u) << 5) |
                      ((uint32_t)rt & 31u));
    } else if (byte_off >= -256 && byte_off <= 255) {
        uint32_t simm9 = (uint32_t)byte_off & 0x1FFu;
        tb_u32(b, sz | 0x38000000u | op | (simm9 << 12) | (((uint32_t)rn & 31u) << 5) |
                      ((uint32_t)rt & 31u));
    } else {
        if (rn == A64_SP) {
            a64_mov_sp(b, A64_IP1, A64_SP);
            a64_add_ri(b, 1, A64_IP1, A64_IP1, byte_off);
        } else {
            a64_add_ri(b, 1, A64_IP1, rn, byte_off);
        }
        tb_u32(b, sz | 0x39000000u | op | (A64_IP1 << 5) | ((uint32_t)rt & 31u));
    }
}

static inline void a64_ldr64(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 3, 1, rt, rn, off);
}
static inline void a64_str64(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 3, 0, rt, rn, off);
}
static inline void a64_ldr32(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 2, 1, rt, rn, off);
}
static inline void a64_str32(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 2, 0, rt, rn, off);
}
static inline void a64_ldrsw(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 2, 2, rt, rn, off);
}
static inline void a64_ldrh(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 1, 1, rt, rn, off);
}
static inline void a64_strh(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 1, 0, rt, rn, off);
}
static inline void a64_ldrb(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 0, 1, rt, rn, off);
}
static inline void a64_strb(TJitBuf *b, int rt, int rn, int64_t off)
{
    a64_mem_op(b, 0, 0, rt, rn, off);
}

/* 64-bit Pair Load/Store (LDP / STP): mode: 1=post-index, 2=signed-offset, 3=pre-index
 * Signed imm7 scaled by 8 bytes => [-512, +504]. */
static inline void a64_pair64_raw(TJitBuf *b, int is_load, int mode, int rt1, int rt2, int rn,
                                  int32_t byte_off)
{
    uint32_t l = is_load ? (1u << 22) : 0u;
    uint32_t m = ((uint32_t)mode & 3u) << 23;
    uint32_t imm7 = ((uint32_t)(byte_off >> 3)) & 0x7Fu;
    tb_u32(b, 0xA8000000u | m | l | (imm7 << 15) | (((uint32_t)rt2 & 31u) << 10) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)rt1 & 31u));
}

static inline void a64_stp64(TJitBuf *b, int rt1, int rt2, int rn, int32_t off)
{
    if ((off & 7) == 0 && off >= -512 && off <= 504) {
        a64_pair64_raw(b, 0, 2, rt1, rt2, rn, off);
    } else {
        if (rn == A64_SP) {
            a64_mov_sp(b, A64_IP1, A64_SP);
            a64_add_ri(b, 1, A64_IP1, A64_IP1, off);
        } else {
            a64_add_ri(b, 1, A64_IP1, rn, off);
        }
        a64_pair64_raw(b, 0, 2, rt1, rt2, A64_IP1, 0);
    }
}

static inline void a64_ldp64(TJitBuf *b, int rt1, int rt2, int rn, int32_t off)
{
    if ((off & 7) == 0 && off >= -512 && off <= 504) {
        a64_pair64_raw(b, 1, 2, rt1, rt2, rn, off);
    } else {
        if (rn == A64_SP) {
            a64_mov_sp(b, A64_IP1, A64_SP);
            a64_add_ri(b, 1, A64_IP1, A64_IP1, off);
        } else {
            a64_add_ri(b, 1, A64_IP1, rn, off);
        }
        a64_pair64_raw(b, 1, 2, rt1, rt2, A64_IP1, 0);
    }
}

static inline void a64_stp64_pre(TJitBuf *b, int rt1, int rt2, int rn, int32_t pre_off)
{
    a64_pair64_raw(b, 0, 3, rt1, rt2, rn, pre_off);
}
static inline void a64_ldp64_post(TJitBuf *b, int rt1, int rt2, int rn, int32_t post_off)
{
    a64_pair64_raw(b, 1, 1, rt1, rt2, rn, post_off);
}

/* 16-byte QuickJS JSValue pair load/store: u at +0, tag at +8 */
static inline void a64_ldp_jsval(TJitBuf *b, int u_reg, int tag_reg, int base_reg, int32_t byte_off)
{
    a64_ldp64(b, u_reg, tag_reg, base_reg, byte_off);
}
static inline void a64_stp_jsval(TJitBuf *b, int u_reg, int tag_reg, int base_reg, int32_t byte_off)
{
    a64_stp64(b, u_reg, tag_reg, base_reg, byte_off);
}

/* ============================================================================
 * 5. Control Flow, Bit-Test Branches & Relocations
 * ============================================================================ */
static inline void a64_b_lbl(TJitBuf *b, int32_t lbl)
{
    uint32_t off = b->len;
    tb_u32(b, 0x14000000u);
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_B26, 0);
}

static inline void a64_bl_lbl(TJitBuf *b, int32_t lbl)
{
    uint32_t off = b->len;
    tb_u32(b, 0x94000000u);
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_B26, 1);
}

static inline void a64_b_cond_lbl(TJitBuf *b, uint8_t cc, int32_t lbl)
{
    uint32_t off = b->len;
    tb_u32(b, 0x54000000u | ((uint32_t)cc & 15u));
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_IMM19, cc);
}

static inline void a64_cbz_lbl(TJitBuf *b, int is64, int rt, int32_t lbl)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t off = b->len;
    tb_u32(b, sf | 0x34000000u | ((uint32_t)rt & 31u));
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_IMM19, 0);
}

static inline void a64_cbnz_lbl(TJitBuf *b, int is64, int rt, int32_t lbl)
{
    uint32_t sf = is64 ? (1u << 31) : 0u;
    uint32_t off = b->len;
    tb_u32(b, sf | 0x35000000u | ((uint32_t)rt & 31u));
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_IMM19, 1);
}

/* TBZ / TBNZ: test bit [0..63] without modifying NZCV flags! */
static inline void a64_tbz_lbl(TJitBuf *b, int rt, int bit, int32_t lbl)
{
    uint32_t b5 = ((uint32_t)bit >> 5) & 1u;
    uint32_t b40 = (uint32_t)bit & 31u;
    uint32_t off = b->len;
    tb_u32(b, (b5 << 31) | 0x36000000u | (b40 << 19) | ((uint32_t)rt & 31u));
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_TBZ14, 0);
}

static inline void a64_tbnz_lbl(TJitBuf *b, int rt, int bit, int32_t lbl)
{
    uint32_t b5 = ((uint32_t)bit >> 5) & 1u;
    uint32_t b40 = (uint32_t)bit & 31u;
    uint32_t off = b->len;
    tb_u32(b, (b5 << 31) | 0x37000000u | (b40 << 19) | ((uint32_t)rt & 31u));
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_TBZ14, 1);
}

static inline void a64_adr_lbl(TJitBuf *b, int rd, int32_t lbl)
{
    uint32_t off = b->len;
    tb_u32(b, 0x10000000u | ((uint32_t)rd & 31u));
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_A64_ADR19, 0);
}

static inline void a64_br(TJitBuf *b, int rn)
{
    tb_u32(b, 0xD61F0000u | (((uint32_t)rn & 31u) << 5));
}
static inline void a64_blr(TJitBuf *b, int rn)
{
    tb_u32(b, 0xD63F0000u | (((uint32_t)rn & 31u) << 5));
}
static inline void a64_ret(TJitBuf *b)
{
    tb_u32(b, 0xD65F03C0u); /* RET X30 */
}

/* External +/- 128 MiB PC-relative BL / B (patched during publish into W^X arena) */
static inline void a64_bl_ext(TJitBuf *b, uint64_t target)
{
    uint32_t off = b->len;
    tb_u32(b, 0x94000000u);
    tb_add_patch_ex(b, off, -1, target, TJIT_PATCH_EXT_REL32, 1);
}
static inline void a64_b_ext(TJitBuf *b, uint64_t target)
{
    uint32_t off = b->len;
    tb_u32(b, 0x14000000u);
    tb_add_patch_ex(b, off, -1, target, TJIT_PATCH_EXT_REL32, 0);
}

/* Arbitrary 64-bit address call via IP0 (X16): works across unlimited 64-bit virtual distance */
static inline void a64_call_abs(TJitBuf *b, uint64_t target)
{
    a64_mov_ri64(b, A64_IP0, target);
    a64_blr(b, A64_IP0);
}

/* ============================================================================
 * 6. IEEE-754 Scalar Float64 (FP / NEON) Instructions
 * ============================================================================ */
static inline void a64_fstr64(TJitBuf *b, int dd, int rn, int64_t byte_off)
{
    if (byte_off >= 0 && (byte_off & 7) == 0 && (byte_off >> 3) <= 0xFFF) {
        uint32_t uimm12 = (uint32_t)(byte_off >> 3);
        tb_u32(b,
               0xFD000000u | (uimm12 << 10) | (((uint32_t)rn & 31u) << 5) | ((uint32_t)dd & 31u));
    } else if (byte_off >= -256 && byte_off <= 255) {
        uint32_t simm9 = (uint32_t)byte_off & 0x1FFu;
        tb_u32(b, 0xFC000000u | (simm9 << 12) | (((uint32_t)rn & 31u) << 5) | ((uint32_t)dd & 31u));
    } else {
        a64_add_ri(b, 1, A64_IP1, rn, byte_off);
        tb_u32(b, 0xFD000000u | (A64_IP1 << 5) | ((uint32_t)dd & 31u));
    }
}

static inline void a64_fstp64(TJitBuf *b, int dt1, int dt2, int rn, int32_t off)
{
    uint32_t imm7 = ((uint32_t)(off >> 3)) & 0x7Fu;
    tb_u32(b, 0x6D000000u | (imm7 << 15) | (((uint32_t)dt2 & 31u) << 10) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)dt1 & 31u));
}

static inline void a64_fldp64(TJitBuf *b, int dt1, int dt2, int rn, int32_t off)
{
    uint32_t imm7 = ((uint32_t)(off >> 3)) & 0x7Fu;
    tb_u32(b, 0x6D400000u | (imm7 << 15) | (((uint32_t)dt2 & 31u) << 10) |
                  (((uint32_t)rn & 31u) << 5) | ((uint32_t)dt1 & 31u));
}

static inline void a64_fmov_dd(TJitBuf *b, int dd, int dn)
{
    tb_u32(b, 0x1E604000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)dd & 31u));
}
/* FMOV Dd, Xn (64-bit raw bitcast GPR -> FP, e.g., JSValueUnion.uint64 -> double) */
static inline void a64_fmov_dx(TJitBuf *b, int dd, int xn)
{
    tb_u32(b, 0x9E670000u | (((uint32_t)xn & 31u) << 5) | ((uint32_t)dd & 31u));
}
/* FMOV Xd, Dn (64-bit raw bitcast FP -> GPR, e.g., double -> JSValueUnion.uint64) */
static inline void a64_fmov_xd(TJitBuf *b, int xd, int dn)
{
    tb_u32(b, 0x9E660000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)xd & 31u));
}
/* SCVTF Dd, Wn / Xn */
static inline void a64_scvtf_dx32(TJitBuf *b, int dd, int wn)
{
    tb_u32(b, 0x1E620000u | (((uint32_t)wn & 31u) << 5) | ((uint32_t)dd & 31u));
}
static inline void a64_scvtf_dx64(TJitBuf *b, int dd, int xn)
{
    tb_u32(b, 0x9E620000u | (((uint32_t)xn & 31u) << 5) | ((uint32_t)dd & 31u));
}
static inline void a64_fldr32(TJitBuf *b, int sd, int rn, int64_t byte_off)
{
    uint32_t uimm12 = (uint32_t)(byte_off >> 2) & 0xFFFu;
    tb_u32(b, 0xBD400000u | (uimm12 << 10) | (((uint32_t)rn & 31u) << 5) | ((uint32_t)sd & 31u));
}
static inline void a64_fstr32(TJitBuf *b, int sd, int rn, int64_t byte_off)
{
    uint32_t uimm12 = (uint32_t)(byte_off >> 2) & 0xFFFu;
    tb_u32(b, 0xBD000000u | (uimm12 << 10) | (((uint32_t)rn & 31u) << 5) | ((uint32_t)sd & 31u));
}
static inline void a64_fcvt_ds(TJitBuf *b, int dd, int sn)
{
    tb_u32(b, 0x1E22C000u | (((uint32_t)sn & 31u) << 5) | ((uint32_t)dd & 31u));
}
static inline void a64_fcvt_sd(TJitBuf *b, int sd, int dn)
{
    tb_u32(b, 0x1E624000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)sd & 31u));
}
static inline void a64_scvtf_sx32(TJitBuf *b, int sd, int wn)
{
    tb_u32(b, 0x1E220000u | (((uint32_t)wn & 31u) << 5) | ((uint32_t)sd & 31u));
}
static inline void a64_clz64(TJitBuf *b, int xd, int xn)
{
    tb_u32(b, 0xDAC01000u | (((uint32_t)xn & 31u) << 5) | ((uint32_t)xd & 31u));
}
static inline void a64_lsrv64(TJitBuf *b, int xd, int xn, int xm)
{
    tb_u32(b, 0x9AC02400u | (((uint32_t)xm & 31u) << 16) | (((uint32_t)xn & 31u) << 5) |
                  ((uint32_t)xd & 31u));
}
/* FCVTZS Wd, Dn (truncate toward zero to signed 32-bit int) */
static inline void a64_fcvtzs_xd32(TJitBuf *b, int wd, int dn)
{
    tb_u32(b, 0x1E780000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)wd & 31u));
}
static inline void a64_fcvtzs_xd64(TJitBuf *b, int xd, int dn)
{
    tb_u32(b, 0x9E780000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)xd & 31u));
}
/* FJCVTZS Wd, Dn (ARMv8.3-JS hardware JavaScript ToInt32 conversion, sets Z=1 if exact int32) */
static inline void a64_fjcvtzs(TJitBuf *b, int wd, int dn)
{
    tb_u32(b, 0x1E7E0000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)wd & 31u));
}

static inline void a64_fadd_d(TJitBuf *b, int dd, int dn, int dm)
{
    tb_u32(b, 0x1E602800u | (((uint32_t)dm & 31u) << 16) | (((uint32_t)dn & 31u) << 5) |
                  ((uint32_t)dd & 31u));
}
static inline void a64_fsub_d(TJitBuf *b, int dd, int dn, int dm)
{
    tb_u32(b, 0x1E603800u | (((uint32_t)dm & 31u) << 16) | (((uint32_t)dn & 31u) << 5) |
                  ((uint32_t)dd & 31u));
}
static inline void a64_fmul_d(TJitBuf *b, int dd, int dn, int dm)
{
    tb_u32(b, 0x1E600800u | (((uint32_t)dm & 31u) << 16) | (((uint32_t)dn & 31u) << 5) |
                  ((uint32_t)dd & 31u));
}
static inline void a64_fdiv_d(TJitBuf *b, int dd, int dn, int dm)
{
    tb_u32(b, 0x1E601800u | (((uint32_t)dm & 31u) << 16) | (((uint32_t)dn & 31u) << 5) |
                  ((uint32_t)dd & 31u));
}
static inline void a64_fneg_d(TJitBuf *b, int dd, int dn)
{
    tb_u32(b, 0x1E614000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)dd & 31u));
}
static inline void a64_frintp_d(TJitBuf *b, int dd, int dn)
{
    tb_u32(b, 0x1E64C000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)dd & 31u));
}
static inline void a64_frintm_d(TJitBuf *b, int dd, int dn)
{
    tb_u32(b, 0x1E654000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)dd & 31u));
}
static inline void a64_frintz_d(TJitBuf *b, int dd, int dn)
{
    tb_u32(b, 0x1E65C000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)dd & 31u));
}
static inline void a64_fsqrt_d(TJitBuf *b, int dd, int dn)
{
    tb_u32(b, 0x1E61C000u | (((uint32_t)dn & 31u) << 5) | ((uint32_t)dd & 31u));
}
/* FCMP Dn, Dm / FCMP Dn, #0.0:
 * On unordered (either operand NaN), NZCV = 0011 -> V == 1 (A64_CC_VS)! */
static inline void a64_fcmp_dd(TJitBuf *b, int dn, int dm)
{
    tb_u32(b, 0x1E602000u | (((uint32_t)dm & 31u) << 16) | (((uint32_t)dn & 31u) << 5));
}
static inline void a64_fcmp_dz(TJitBuf *b, int dn)
{
    tb_u32(b, 0x1E602008u | (((uint32_t)dn & 31u) << 5));
}

/* ============================================================================
 * 7. Standard AAPCS64 TJIT Prologue, Epilogue & JSValue Refcount Helpers
 * ============================================================================ */
static inline uint32_t a64_emit_tjit_prologue(TJitBuf *b, uint32_t extra_stack_bytes)
{
    uint32_t total = A64_TJIT_BASE_FRAME_BYTES + A64_TJIT_ALIGN16(extra_stack_bytes);
    a64_bti_c(b);
    if (total <= 504u) {
        a64_stp64_pre(b, A64_FP, A64_LR, A64_SP, -(int32_t)total);
    } else {
        a64_sub_ri(b, 1, A64_SP, A64_SP, (int64_t)total);
        a64_stp64(b, A64_FP, A64_LR, A64_SP, 0);
    }
    a64_mov_sp(b, A64_FP, A64_SP);
    a64_stp64(b, A64_X19, A64_X20, A64_SP, 16);
    a64_stp64(b, A64_X21, A64_X22, A64_SP, 32);
    a64_stp64(b, A64_X23, A64_X24, A64_SP, 48);
    a64_stp64(b, A64_X25, A64_X26, A64_SP, 64);
    a64_stp64(b, A64_X27, A64_X28, A64_SP, 80);
    a64_fstp64(b, A64_D8, A64_D9, A64_SP, 96);
    a64_fstp64(b, A64_D10, A64_D11, A64_SP, 112);
    a64_fstp64(b, A64_D12, A64_D13, A64_SP, 128);
    a64_fstp64(b, A64_D14, A64_D15, A64_SP, 144);
    return total;
}

static inline void a64_emit_tjit_epilogue(TJitBuf *b, uint32_t total_frame_bytes)
{
    a64_fldp64(b, A64_D14, A64_D15, A64_SP, 144);
    a64_fldp64(b, A64_D12, A64_D13, A64_SP, 128);
    a64_fldp64(b, A64_D10, A64_D11, A64_SP, 112);
    a64_fldp64(b, A64_D8, A64_D9, A64_SP, 96);
    a64_ldp64(b, A64_X27, A64_X28, A64_SP, 80);
    a64_ldp64(b, A64_X25, A64_X26, A64_SP, 64);
    a64_ldp64(b, A64_X23, A64_X24, A64_SP, 48);
    a64_ldp64(b, A64_X21, A64_X22, A64_SP, 32);
    a64_ldp64(b, A64_X19, A64_X20, A64_SP, 16);
    if (total_frame_bytes <= 504u) {
        a64_ldp64_post(b, A64_FP, A64_LR, A64_SP, (int32_t)total_frame_bytes);
    } else {
        a64_ldp64(b, A64_FP, A64_LR, A64_SP, 0);
        a64_add_ri(b, 1, A64_SP, A64_SP, (int64_t)total_frame_bytes);
    }
    a64_ret(b);
}

/* Lightweight 80-byte Tier-1 prologue/epilogue (saves FP/LR + X19..X26; X27..X28 & D8..D15 untouched by Tier-1) */
static inline uint32_t a64_emit_tjit_tier1_prologue(TJitBuf *b, uint32_t extra_stack_bytes)
{
    uint32_t total = 80u + A64_TJIT_ALIGN16(extra_stack_bytes);
    a64_bti_c(b);
    if (total <= 504u) {
        a64_stp64_pre(b, A64_FP, A64_LR, A64_SP, -(int32_t)total);
    } else {
        a64_sub_ri(b, 1, A64_SP, A64_SP, (int64_t)total);
        a64_stp64(b, A64_FP, A64_LR, A64_SP, 0);
    }
    a64_mov_sp(b, A64_FP, A64_SP);
    a64_stp64(b, A64_X19, A64_X20, A64_SP, 16);
    a64_stp64(b, A64_X21, A64_X22, A64_SP, 32);
    a64_stp64(b, A64_X23, A64_X24, A64_SP, 48);
    a64_stp64(b, A64_X25, A64_X26, A64_SP, 64);
    return total;
}

static inline void a64_emit_tjit_tier1_epilogue(TJitBuf *b, uint32_t total_frame_bytes)
{
    a64_ldp64(b, A64_X25, A64_X26, A64_SP, 64);
    a64_ldp64(b, A64_X23, A64_X24, A64_SP, 48);
    a64_ldp64(b, A64_X21, A64_X22, A64_SP, 32);
    a64_ldp64(b, A64_X19, A64_X20, A64_SP, 16);
    if (total_frame_bytes <= 504u) {
        a64_ldp64_post(b, A64_FP, A64_LR, A64_SP, (int32_t)total_frame_bytes);
    } else {
        a64_ldp64(b, A64_FP, A64_LR, A64_SP, 0);
        a64_add_ri(b, 1, A64_SP, A64_SP, (int64_t)total_frame_bytes);
    }
    a64_ret(b);
}

/* Inline JS_DupValue: if ((unsigned)tag >= (unsigned)JS_TAG_FIRST [-9]) JS_REF_COUNT(u)++ at [u - 4] (LDUR/STUR) */
static inline void a64_emit_jsval_dup_inline(TJitBuf *b, int u_reg, int tag_reg, int scratch_w)
{
    int32_t lbl_done = tb_new_label(b);
    /* CMN Wtag, #9 sets C=1 (HS) iff (uint32_t)tag >= 0xFFFFFFF7u ((unsigned)JS_TAG_FIRST) */
    a64_cmn_ri(b, 0, tag_reg, 9);
    a64_b_cond_lbl(b, A64_CC_LO, lbl_done);
    a64_ldr32(b, scratch_w, u_reg, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(b, 0, scratch_w, scratch_w, 1);
    a64_str32(b, scratch_w, u_reg, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(b, lbl_done);
}

/* Inline JS_FreeValue fast path: decrements JS_REF_COUNT(u) at [u - 4]; branches to lbl_free_slow when <= 0 */
static inline void a64_emit_jsval_free_fast(TJitBuf *b, int u_reg, int tag_reg, int scratch_w,
                                            int32_t lbl_free_slow)
{
    int32_t lbl_done = tb_new_label(b);
    a64_cmn_ri(b, 0, tag_reg, 9);
    a64_b_cond_lbl(b, A64_CC_LO, lbl_done);
    a64_ldr32(b, scratch_w, u_reg, A64_QJS_REF_COUNT_OFF);
    a64_subs_ri32(b, scratch_w, scratch_w, 1);
    a64_str32(b, scratch_w, u_reg, A64_QJS_REF_COUNT_OFF);
    a64_b_cond_lbl(b, A64_CC_LE, lbl_free_slow);
    tb_bind_label(b, lbl_done);
}

/* ============================================================================
 * 8. Fixed-Width Branch Linker & Architecture W^X / I-Cache Hooks
 * ============================================================================ */
static inline int tb_link(TJitBuf *b)
{
    if (b->oom || (b->len & 3u) != 0u)
        return 0;
    for (uint32_t i = 0; i < b->patch_cnt; i++) {
        const TJitPatch *p = &b->patches[i];
        if (p->kind == TJIT_PATCH_EXT_REL32)
            continue;
        if (p->target_lbl < 0 || (uint32_t)p->target_lbl >= b->label_cnt)
            return 0;
        int32_t target_off = b->labels[p->target_lbl];
        if (target_off < 0 || ((uint32_t)target_off & 3u) != 0u)
            return 0;
        int64_t rel_bytes = (int64_t)target_off - (int64_t)p->disp_off;
        uint32_t insn;
        memcpy(&insn, b->buf + p->disp_off, 4u);

        if (p->kind == TJIT_PATCH_A64_B26) {
            int64_t rel_words = rel_bytes >> 2;
            if (rel_words < -(1LL << 25) || rel_words >= (1LL << 25))
                return 0;
            insn = (insn & 0xFC000000u) | ((uint32_t)rel_words & 0x03FFFFFFu);
        } else if (p->kind == TJIT_PATCH_A64_IMM19) {
            int64_t rel_words = rel_bytes >> 2;
            if (rel_words < -(1LL << 18) || rel_words >= (1LL << 18))
                return 0;
            insn = (insn & 0xFF00001Fu) | (((uint32_t)rel_words & 0x7FFFFu) << 5);
        } else if (p->kind == TJIT_PATCH_A64_ADR19) {
            if (rel_bytes < -(1LL << 20) || rel_bytes >= (1LL << 20))
                return 0;
            uint32_t urel = (uint32_t)rel_bytes;
            uint32_t immlo = (urel & 3u) << 29;
            uint32_t immhi = ((urel >> 2) & 0x7FFFFu) << 5;
            insn = (insn & 0x9F00001Fu) | immlo | immhi;
        } else if (p->kind == TJIT_PATCH_A64_TBZ14) {
            int64_t rel_words = rel_bytes >> 2;
            if (rel_words < -(1LL << 13) || rel_words >= (1LL << 13))
                return 0;
            insn = (insn & 0xFFF8001Fu) | (((uint32_t)rel_words & 0x3FFFu) << 5);
        } else {
            return 0;
        }
        memcpy(b->buf + p->disp_off, &insn, 4u);
    }
    return 1;
}

static inline void tjit_arch_fill_trap(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    uint32_t brk = A64_INSN_BRK0;
    while (len >= 4u) {
        memcpy(p, &brk, 4u);
        p += 4u;
        len -= 4u;
    }
    if (len > 0u)
        memset(p, 0, len);
}

static inline void tjit_arch_flush_icache(void *rx, size_t len)
{
#ifdef __APPLE__
    sys_icache_invalidate(rx, len);
#else
    char *start = (char *)rx;
    char *end = start + len;
    __builtin___clear_cache(start, end);
#endif
}

static inline int tjit_arch_patch_ext_rel32(uint8_t *dst, uint32_t disp_off, uint64_t target_addr)
{
    int64_t rel_bytes = (int64_t)target_addr - (int64_t)((uintptr_t)dst + disp_off);
    if ((rel_bytes & 3) != 0)
        return 0;
    int64_t rel_words = rel_bytes >> 2;
    if (rel_words < -(1LL << 25) || rel_words >= (1LL << 25))
        return 0;
    uint32_t insn;
    memcpy(&insn, dst + disp_off, 4u);
    insn = (insn & 0xFC000000u) | ((uint32_t)rel_words & 0x03FFFFFFu);
    memcpy(dst + disp_off, &insn, 4u);
    return 1;
}

/* 16B/Cycle NEON First+Last Substring & 16-Bit UTF-16 Search Helpers */
static inline int tjit_arch_simd_memchr8_short_first(const uint8_t *hay, int hlen, uint8_t ch)
{
    if (hlen <= 0)
        return -1;
#ifdef __ARM_NEON
    if (hlen >= 16) {
        const uint8x16_t vc = vdupq_n_u8(ch);
        uint8x16_t cmp0 = vceqq_u8(vld1q_u8(hay), vc);
        uint64_t m0 =
            vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(cmp0), 4)), 0);
        if (m0 != 0ULL)
            return __builtin_ctzll(m0) >> 2;
        if (hlen >= 32) {
            uint8x16_t cmp1 = vceqq_u8(vld1q_u8(hay + 16), vc);
            uint64_t m1 =
                vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(cmp1), 4)), 0);
            if (m1 != 0ULL)
                return 16 + (__builtin_ctzll(m1) >> 2);
            if (hlen > 32) {
                const uint8_t *hit = (const uint8_t *)memchr(hay + 32, ch, (size_t)(hlen - 32));
                return hit ? (int)(hit - hay) : -1;
            }
            return -1;
        }
        for (int i = 16; i < hlen; i++) {
            if (hay[i] == ch)
                return i;
        }
        return -1;
    }
#endif
    for (int i = 0; i < hlen; i++) {
        if (hay[i] == ch)
            return i;
    }
    return -1;
}

static inline int tjit_arch_simd_memmem8(const uint8_t *hay, int hlen, const uint8_t *ndl, int nlen)
{
    const int limit = hlen - nlen;
    if (limit < 0)
        return -1;
    const uint8_t first = ndl[0];
    const uint8_t last = ndl[nlen - 1];
    int i = 0;
#ifdef __ARM_NEON
    if (limit >= 15) {
        const uint8x16_t vf = vdupq_n_u8(first);
        const uint8x16_t vl = vdupq_n_u8(last);
        for (; i + 15 <= limit; i += 16) {
            uint8x16_t b0 = vld1q_u8(hay + i);
            uint8x16_t b1 = vld1q_u8(hay + i + nlen - 1);
            uint8x16_t cmp = vandq_u8(vceqq_u8(b0, vf), vceqq_u8(b1, vl));
            uint8x8_t narrow = vshrn_n_u16(vreinterpretq_u16_u8(cmp), 4);
            uint64_t m64 = vget_lane_u64(vreinterpret_u64_u8(narrow), 0);
            while (m64 != 0ULL) {
                int lane = __builtin_ctzll(m64) >> 2;
                int idx = i + lane;
                if (nlen <= 2 || memcmp(hay + idx + 1, ndl + 1, (size_t)(nlen - 2)) == 0)
                    return idx;
                m64 &= ~(UINT64_C(0xF) << (lane * 4));
            }
        }
    }
#endif
    for (; i <= limit; i++) {
        if (hay[i] == first && hay[i + nlen - 1] == last &&
            (nlen <= 2 || memcmp(hay + i + 1, ndl + 1, (size_t)(nlen - 2)) == 0))
            return i;
    }
    return -1;
}

static inline int tjit_arch_simd_rmemchr8(const uint8_t *hay, int max_pos, uint8_t ch)
{
    int i = max_pos;
#ifdef __ARM_NEON
    const uint8x16_t vc = vdupq_n_u8(ch);
    while (i >= 15) {
        int base = i - 15;
        uint8x16_t b0 = vld1q_u8(hay + base);
        uint8x8_t narrow = vshrn_n_u16(vreinterpretq_u16_u8(vceqq_u8(b0, vc)), 4);
        uint64_t m64 = vget_lane_u64(vreinterpret_u64_u8(narrow), 0);
        if (m64 != 0ULL)
            return base + ((63 - __builtin_clzll(m64)) >> 2);
        i = base - 1;
    }
#endif
    for (; i >= 0; i--) {
        if (hay[i] == ch)
            return i;
    }
    return -1;
}

static inline int tjit_arch_simd_rmemmem8(const uint8_t *hay, int max_pos, const uint8_t *ndl,
                                          int nlen)
{
    const uint8_t first = ndl[0];
    const uint8_t last = ndl[nlen - 1];
    int i = max_pos;
#ifdef __ARM_NEON
    const uint8x16_t vf = vdupq_n_u8(first);
    const uint8x16_t vl = vdupq_n_u8(last);
    while (i >= 15) {
        int base = i - 15;
        uint8x16_t b0 = vld1q_u8(hay + base);
        uint8x16_t b1 = vld1q_u8(hay + base + nlen - 1);
        uint8x16_t cmp = vandq_u8(vceqq_u8(b0, vf), vceqq_u8(b1, vl));
        uint8x8_t narrow = vshrn_n_u16(vreinterpretq_u16_u8(cmp), 4);
        uint64_t m64 = vget_lane_u64(vreinterpret_u64_u8(narrow), 0);
        while (m64 != 0ULL) {
            int lane = (63 - __builtin_clzll(m64)) >> 2;
            int idx = base + lane;
            if (nlen <= 2 || memcmp(hay + idx + 1, ndl + 1, (size_t)(nlen - 2)) == 0)
                return idx;
            m64 &= ~(UINT64_C(0xF) << (lane * 4));
        }
        i = base - 1;
    }
#endif
    for (; i >= 0; i--) {
        if (hay[i] == first && hay[i + nlen - 1] == last &&
            (nlen <= 2 || memcmp(hay + i + 1, ndl + 1, (size_t)(nlen - 2)) == 0))
            return i;
    }
    return -1;
}

static inline int tjit_arch_simd_memchr16(const uint16_t *hay, int hlen, uint16_t ch)
{
    int i = 0;
#ifdef __ARM_NEON
    if (hlen >= 8) {
        const uint16x8_t vc = vdupq_n_u16(ch);
        for (; i + 8 <= hlen; i += 8) {
            uint16x8_t w = vld1q_u16(hay + i);
            uint8x8_t narrow = vshrn_n_u16(vceqq_u16(w, vc), 4);
            uint64_t m64 = vget_lane_u64(vreinterpret_u64_u8(narrow), 0);
            if (m64 != 0ULL)
                return i + (__builtin_ctzll(m64) >> 3);
        }
    }
#endif
    for (; i < hlen; i++) {
        if (hay[i] == ch)
            return i;
    }
    return -1;
}

static inline int tjit_arch_simd_memmem16(const uint16_t *hay, int hlen, const uint16_t *ndl,
                                          int nlen)
{
    const int limit = hlen - nlen;
    if (limit < 0)
        return -1;
    const uint16_t first = ndl[0];
    const uint16_t last = ndl[nlen - 1];
    int i = 0;
#ifdef __ARM_NEON
    if (limit >= 7) {
        const uint16x8_t vf = vdupq_n_u16(first);
        const uint16x8_t vl = vdupq_n_u16(last);
        for (; i + 7 <= limit; i += 8) {
            uint16x8_t w0 = vld1q_u16(hay + i);
            uint16x8_t w1 = vld1q_u16(hay + i + nlen - 1);
            uint16x8_t cmp = vandq_u16(vceqq_u16(w0, vf), vceqq_u16(w1, vl));
            uint8x8_t narrow = vshrn_n_u16(cmp, 4);
            uint64_t m64 = vget_lane_u64(vreinterpret_u64_u8(narrow), 0);
            while (m64 != 0ULL) {
                int lane = __builtin_ctzll(m64) >> 3;
                int idx = i + lane;
                if (nlen <= 2 || memcmp(hay + idx + 1, ndl + 1, (size_t)(nlen - 2) * 2u) == 0)
                    return idx;
                m64 &= ~(UINT64_C(0xFF) << (lane * 8));
            }
        }
    }
#endif
    for (; i <= limit; i++) {
        if (hay[i] == first && hay[i + nlen - 1] == last &&
            (nlen <= 2 || memcmp(hay + i + 1, ndl + 1, (size_t)(nlen - 2) * 2u) == 0))
            return i;
    }
    return -1;
}

#endif /* QJS_TJIT_EMIT_AARCH64_H */
