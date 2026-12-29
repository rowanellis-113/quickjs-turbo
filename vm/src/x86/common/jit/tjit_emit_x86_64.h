/* QuickJS-Turbo Baseline JIT (TJIT) — SLJIT-inspired Ultra-Thin x86-64 Emitter.
 * Two-phase staging buffer + ordered label/jump patching + rel8 jump shrinking.
 * Directly supports 16-byte JSValue pair load/store, SSE2 Float64, and CET endbr64. */
#ifndef QJS_TJIT_EMIT_X86_64_H
#define QJS_TJIT_EMIT_X86_64_H

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define TJIT_X64_SSE2 1
#endif
#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__)
#include <cpuid.h>
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* x86-64 GPR encodings */
enum {
    X_RAX = 0,
    X_RCX = 1,
    X_RDX = 2,
    X_RBX = 3,
    X_RSP = 4,
    X_RBP = 5,
    X_RSI = 6,
    X_RDI = 7,
    X_R8 = 8,
    X_R9 = 9,
    X_R10 = 10,
    X_R11 = 11,
    X_R12 = 12,
    X_R13 = 13,
    X_R14 = 14,
    X_R15 = 15
};

/* Condition codes (Jcc opcode = 0x0F 0x80|cc) */
enum {
    X_CC_O = 0x0,
    X_CC_NO = 0x1,
    X_CC_B = 0x2,
    X_CC_AE = 0x3,
    X_CC_E = 0x4,
    X_CC_NE = 0x5,
    X_CC_BE = 0x6,
    X_CC_A = 0x7,
    X_CC_S = 0x8,
    X_CC_NS = 0x9,
    X_CC_P = 0xA,
    X_CC_NP = 0xB,
    X_CC_L = 0xC,
    X_CC_GE = 0xD,
    X_CC_LE = 0xE,
    X_CC_G = 0xF
};

enum {
    TJIT_PATCH_LABEL = 0,
    TJIT_PATCH_JMP = 1,
    TJIT_PATCH_JCC = 2,
    TJIT_PATCH_EXT_REL32 = 3,
};

#define TJIT_INLINE_LABELS 256u
#define TJIT_INLINE_PATCHES 256u

typedef struct TJitPatch {
    uint32_t disp_off; /* offset of rel32/rel8 displacement field in buf */
    uint8_t kind;
    uint8_t cc;
    uint8_t is_short;
    uint8_t pad;
    union {
        uint64_t target_addr; /* absolute target address (for EXT_REL32) */
        int32_t target_lbl;   /* index in labels[] (for LABEL/JMP/JCC) */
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
    uint8_t inline_buf[4096]; /* stack staging buffer for small/medium funcs */
    int32_t inline_labels[TJIT_INLINE_LABELS];
    TJitPatch inline_patches[TJIT_INLINE_PATCHES];
} TJitBuf;

static void tb_init(TJitBuf *b)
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

static void tb_free(TJitBuf *b)
{
    if (b->buf && b->buf != b->inline_buf)
        free(b->buf);
    if (b->labels && b->labels != b->inline_labels)
        free(b->labels);
    if (b->patches && b->patches != b->inline_patches)
        free(b->patches);
}

static int tb_reserve(TJitBuf *b, uint32_t extra)
{
    if (b->oom)
        return 0;
    if (b->len + extra <= b->cap)
        return 1;
    uint32_t ncap = b->cap * 2;
    while (ncap < b->len + extra)
        ncap *= 2;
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

static inline void tb_u8(TJitBuf *b, uint8_t v)
{
    if (tb_reserve(b, 1))
        b->buf[b->len++] = v;
}

static inline void tb_u32(TJitBuf *b, uint32_t v)
{
    if (tb_reserve(b, 4)) {
        memcpy(b->buf + b->len, &v, 4);
        b->len += 4;
    }
}

static inline void tb_u64(TJitBuf *b, uint64_t v)
{
    if (tb_reserve(b, 8)) {
        memcpy(b->buf + b->len, &v, 8);
        b->len += 8;
    }
}

static int32_t tb_new_label(TJitBuf *b)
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

static void tb_bind(TJitBuf *b, int32_t lbl)
{
    if (!b->oom && lbl >= 0 && (uint32_t)lbl < b->label_cnt)
        b->labels[lbl] = (int32_t)b->len;
}

static void tb_add_patch_ex(TJitBuf *b, uint32_t disp_off, int32_t lbl, uint64_t ext_addr,
                            uint8_t kind, uint8_t cc)
{
    if (b->oom || (kind != TJIT_PATCH_EXT_REL32 && lbl < 0))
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
    p->disp_off = disp_off;
    p->kind = kind;
    p->cc = cc;
    p->is_short = 0;
    p->pad = 0;
    if (kind == TJIT_PATCH_EXT_REL32)
        p->target_addr = ext_addr;
    else
        p->target_lbl = lbl;
}

static inline void tb_add_patch(TJitBuf *b, uint32_t disp_off, int32_t lbl)
{
    tb_add_patch_ex(b, disp_off, lbl, 0, TJIT_PATCH_LABEL, 0);
}

static inline uint32_t tb_lookup_patch_end(const TJitPatch *ps, const uint32_t *bkt,
                                           uint32_t orig_off)
{
    uint32_t q = orig_off >> 5;
    uint32_t k = bkt[q], hi = bkt[q + 1u];
    while (k < hi && ps[k].disp_off + 4u <= orig_off)
        k++;
    return k;
}

/* V1: O(N) 32B-bucket-indexed zero-mispredict rel8 relaxation + span-coalesced memmove compaction */
static int tb_link(TJitBuf *b)
{
    if (b->oom)
        return 0;
    uint32_t n = b->patch_cnt;
    if (n == 0)
        return 1;
    uint32_t orig_len = b->len;
    uint32_t any_short = 0, need_cascade = 0;
    for (uint32_t i = 0; i < n; i++) {
        TJitPatch *p = &b->patches[i];
        if (p->kind != TJIT_PATCH_EXT_REL32) {
            int32_t lid = p->target_lbl;
            if (lid < 0 || (uint32_t)lid >= b->label_cnt || b->labels[lid] < 0 ||
                (uint32_t)b->labels[lid] > orig_len)
                return 0;
            if (p->kind == TJIT_PATCH_JMP || p->kind == TJIT_PATCH_JCC) {
                int32_t orig_insn = (int32_t)p->disp_off - (p->kind == TJIT_PATCH_JMP ? 1 : 2);
                int32_t orig_end = (int32_t)p->disp_off + 4;
                int32_t orig_tgt = b->labels[lid];
                int32_t rel =
                    (orig_tgt >= orig_end) ? (orig_tgt - orig_end) : (orig_tgt - (orig_insn + 2));
                if (rel >= -128 && rel <= 127) {
                    p->is_short = 1;
                    any_short = 1;
                } else {
                    need_cascade = 1;
                }
            }
        }
    }
    if (any_short) {
        uint32_t stack_cs[513];
        uint32_t stack_bkt[1026];
        uint32_t nbkt = (orig_len >> 5) + 2u;
        uint32_t *cum_save =
            (n <= 512u) ? stack_cs : (uint32_t *)malloc((n + 1u) * sizeof(uint32_t));
        uint32_t *bkt = (nbkt <= 1026u) ? stack_bkt : (uint32_t *)malloc(nbkt * sizeof(uint32_t));
        if (!cum_save || !bkt) {
            if (cum_save && cum_save != stack_cs)
                free(cum_save);
            if (bkt && bkt != stack_bkt)
                free(bkt);
            b->oom = 1;
            return 0;
        }
        uint32_t cur_p = 0;
        for (uint32_t q = 0; q < nbkt; q++) {
            uint32_t boundary = q << 5;
            while (cur_p < n && b->patches[cur_p].disp_off + 4u <= boundary)
                cur_p++;
            bkt[q] = cur_p;
        }
        cum_save[0] = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t sv =
                b->patches[i].is_short ? (b->patches[i].kind == TJIT_PATCH_JMP ? 3u : 4u) : 0u;
            cum_save[i + 1u] = cum_save[i] + sv;
        }
        if (need_cascade) {
            uint32_t added_short = 0;
            for (uint32_t i = 0; i < n; i++) {
                TJitPatch *p = &b->patches[i];
                if (!p->is_short && (p->kind == TJIT_PATCH_JMP || p->kind == TJIT_PATCH_JCC)) {
                    int32_t orig_insn = (int32_t)p->disp_off - (p->kind == TJIT_PATCH_JMP ? 1 : 2);
                    int32_t orig_end = (int32_t)p->disp_off + 4;
                    int32_t orig_tgt = b->labels[p->target_lbl];
                    int32_t cur_insn = orig_insn - (int32_t)cum_save[i];
                    int32_t cur_end = orig_end - (int32_t)cum_save[i + 1u];
                    uint32_t tk = tb_lookup_patch_end(b->patches, bkt, (uint32_t)orig_tgt);
                    int32_t cur_tgt = orig_tgt - (int32_t)cum_save[tk];
                    int32_t rel =
                        (cur_tgt >= cur_end) ? (cur_tgt - cur_end) : (cur_tgt - (cur_insn + 2));
                    if (rel >= -128 && rel <= 127) {
                        p->is_short = 1;
                        added_short = 1;
                    }
                }
            }
            if (added_short) {
                cum_save[0] = 0;
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t sv = b->patches[i].is_short
                                      ? (b->patches[i].kind == TJIT_PATCH_JMP ? 3u : 4u)
                                      : 0u;
                    cum_save[i + 1u] = cum_save[i] + sv;
                }
            }
        }
        for (uint32_t l = 0; l < b->label_cnt; l++) {
            int32_t loff = b->labels[l];
            if (loff >= 0 && (uint32_t)loff <= orig_len) {
                uint32_t lk = tb_lookup_patch_end(b->patches, bkt, (uint32_t)loff);
                b->labels[l] = loff - (int32_t)cum_save[lk];
            }
        }
        uint32_t src_pos = 0, dst_pos = 0;
        for (uint32_t i = 0; i < n; i++) {
            TJitPatch *p = &b->patches[i];
            if (p->is_short) {
                uint32_t orig_insn = p->disp_off - (p->kind == TJIT_PATCH_JMP ? 1u : 2u);
                uint32_t orig_end = p->disp_off + 4u;
                uint32_t chunk = orig_insn - src_pos;
                if (chunk > 0 && dst_pos != src_pos)
                    memmove(b->buf + dst_pos, b->buf + src_pos, chunk);
                dst_pos += chunk;
                b->buf[dst_pos] = (p->kind == TJIT_PATCH_JMP) ? 0xEBu : (uint8_t)(0x70u | p->cc);
                b->buf[dst_pos + 1u] = 0;
                p->disp_off = dst_pos + 1u;
                dst_pos += 2u;
                src_pos = orig_end;
            } else {
                p->disp_off -= cum_save[i];
            }
        }
        if (src_pos < orig_len) {
            uint32_t tail = orig_len - src_pos;
            if (dst_pos != src_pos)
                memmove(b->buf + dst_pos, b->buf + src_pos, tail);
            dst_pos += tail;
        }
        b->len = dst_pos;
        if (cum_save != stack_cs)
            free(cum_save);
        if (bkt != stack_bkt)
            free(bkt);
    }
    for (uint32_t i = 0; i < n; i++) {
        TJitPatch *p = &b->patches[i];
        if (p->kind == TJIT_PATCH_EXT_REL32)
            continue;
        int32_t target = b->labels[p->target_lbl];
        if (p->is_short) {
            int32_t rel = target - (int32_t)(p->disp_off + 1u);
            if (rel < -128 || rel > 127)
                return 0;
            b->buf[p->disp_off] = (uint8_t)(int8_t)rel;
        } else {
            int32_t rel = target - (int32_t)(p->disp_off + 4u);
            memcpy(b->buf + p->disp_off, &rel, 4);
        }
    }
    return 1;
}

/* REX & ModRM helpers */
static inline void x_rex(TJitBuf *b, int w, int r, int x, int base)
{
    uint8_t v = 0x40 | (w ? 8 : 0) | ((r & 8) ? 4 : 0) | ((x & 8) ? 2 : 0) | ((base & 8) ? 1 : 0);
    if (v != 0x40)
        tb_u8(b, v);
}

static inline void x_modrm_disp(TJitBuf *b, int reg, int base, int32_t disp)
{
    int b7 = base & 7;
    int r7 = reg & 7;
    if (disp == 0 && b7 != 5) {
        tb_u8(b, (uint8_t)((0 << 6) | (r7 << 3) | b7));
        if (b7 == 4)
            tb_u8(b, 0x24); /* SIB for RSP/R12 */
    } else if (disp >= -128 && disp <= 127) {
        tb_u8(b, (uint8_t)((1 << 6) | (r7 << 3) | b7));
        if (b7 == 4)
            tb_u8(b, 0x24);
        tb_u8(b, (uint8_t)(int8_t)disp);
    } else {
        tb_u8(b, (uint8_t)((2 << 6) | (r7 << 3) | b7));
        if (b7 == 4)
            tb_u8(b, 0x24);
        tb_u32(b, (uint32_t)disp);
    }
}

/* Basic instructions */
static inline void x_endbr64(TJitBuf *b)
{
    tb_u8(b, 0xF3);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x1E);
    tb_u8(b, 0xFA);
}
static inline void x_ret(TJitBuf *b)
{
    tb_u8(b, 0xC3);
}
static inline void x_push(TJitBuf *b, int r)
{
    if (r & 8)
        tb_u8(b, 0x41);
    tb_u8(b, (uint8_t)(0x50 | (r & 7)));
}
static inline void x_pop(TJitBuf *b, int r)
{
    if (r & 8)
        tb_u8(b, 0x41);
    tb_u8(b, (uint8_t)(0x58 | (r & 7)));
}

static inline void x_mov_rr(TJitBuf *b, int dst, int src)
{
    x_rex(b, 1, src, 0, dst);
    tb_u8(b, 0x89);
    tb_u8(b, (uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}
static inline void x_mov32_rr(TJitBuf *b, int dst, int src)
{
    x_rex(b, 0, src, 0, dst);
    tb_u8(b, 0x89);
    tb_u8(b, (uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}
static inline void x_movsxd(TJitBuf *b, int dst, int src)
{
    x_rex(b, 1, dst, 0, src);
    tb_u8(b, 0x63);
    tb_u8(b, (uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}

static inline void x_mov_ri32(TJitBuf *b, int dst, int32_t imm)
{
    if (imm == 0) {
        x_rex(b, 0, dst, 0, dst);
        tb_u8(b, 0x31);
        tb_u8(b, (uint8_t)(0xC0 | ((dst & 7) << 3) | (dst & 7)));
        return;
    }
    if (dst & 8)
        tb_u8(b, 0x41);
    tb_u8(b, (uint8_t)(0xB8 | (dst & 7)));
    tb_u32(b, (uint32_t)imm);
}
static inline void x_mov_ri64(TJitBuf *b, int dst, uint64_t imm)
{
    if (imm <= 0x7FFFFFFFULL) {
        x_mov_ri32(b, dst, (int32_t)imm);
        return;
    }
    x_rex(b, 1, 0, 0, dst);
    tb_u8(b, (uint8_t)(0xB8 | (dst & 7)));
    tb_u64(b, imm);
}

static inline void x_mov_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 1, dst, 0, base);
    tb_u8(b, 0x8B);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_mov32_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x8B);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_movzx8_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xB6);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_movzx16_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xB7);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_movsx8_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xBE);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_movsx16_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xBF);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_mov_mr(TJitBuf *b, int base, int32_t disp, int src)
{
    x_rex(b, 1, src, 0, base);
    tb_u8(b, 0x89);
    x_modrm_disp(b, src, base, disp);
}
static inline void x_imul32_ri(TJitBuf *b, int d, int s, int32_t imm)
{
    x_rex(b, 0, d, 0, s);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x6B);
        tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
        tb_u8(b, (uint8_t)imm);
    } else {
        tb_u8(b, 0x69);
        tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
        tb_u32(b, (uint32_t)imm);
    }
}
static inline void x_cmp32_mr(TJitBuf *b, int base, int32_t disp, int src)
{
    x_rex(b, 0, src, 0, base);
    tb_u8(b, 0x39);
    x_modrm_disp(b, src, base, disp);
}
static inline void x_add64_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 1, dst, 0, base);
    tb_u8(b, 0x03);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_movd_mr(TJitBuf *b, int base, int32_t disp, int xmm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x7E);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_mov32_mr(TJitBuf *b, int base, int32_t disp, int src)
{
    x_rex(b, 0, src, 0, base);
    tb_u8(b, 0x89);
    x_modrm_disp(b, src, base, disp);
}
static inline void x_mov_mi32(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 1, 0, 0, base);
    tb_u8(b, 0xC7);
    x_modrm_disp(b, 0, base, disp);
    tb_u32(b, (uint32_t)imm);
}
static inline void x_mov32_mi32(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0xC7);
    x_modrm_disp(b, 0, base, disp);
    tb_u32(b, (uint32_t)imm);
}
static inline void x_lea(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 1, dst, 0, base);
    tb_u8(b, 0x8D);
    x_modrm_disp(b, dst, base, disp);
}

/* Indexed memory: [base + idx*8 + disp] */
static inline void x_mov_rm_idx(TJitBuf *b, int dst, int base, int idx, int scale_log2,
                                int32_t disp)
{
    x_rex(b, 1, dst, idx, base);
    tb_u8(b, 0x8B);
    int b7 = base & 7, i7 = idx & 7, r7 = dst & 7;
    if (disp == 0 && b7 != 5) {
        tb_u8(b, (uint8_t)((0 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
    } else if (disp >= -128 && disp <= 127) {
        tb_u8(b, (uint8_t)((1 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
        tb_u8(b, (uint8_t)(int8_t)disp);
    } else {
        tb_u8(b, (uint8_t)((2 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
        tb_u32(b, (uint32_t)disp);
    }
}

/* Arithmetic & Bitwise */
static inline void x_alu64_ri(TJitBuf *b, int op_ext, int dst, int32_t imm)
{
    x_rex(b, 1, 0, 0, dst);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x83);
        tb_u8(b, (uint8_t)(0xC0 | (op_ext << 3) | (dst & 7)));
        tb_u8(b, (uint8_t)(int8_t)imm);
    } else {
        tb_u8(b, 0x81);
        tb_u8(b, (uint8_t)(0xC0 | (op_ext << 3) | (dst & 7)));
        tb_u32(b, (uint32_t)imm);
    }
}
static inline void x_alu32_ri(TJitBuf *b, int op_ext, int dst, int32_t imm)
{
    x_rex(b, 0, 0, 0, dst);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x83);
        tb_u8(b, (uint8_t)(0xC0 | (op_ext << 3) | (dst & 7)));
        tb_u8(b, (uint8_t)(int8_t)imm);
    } else {
        tb_u8(b, 0x81);
        tb_u8(b, (uint8_t)(0xC0 | (op_ext << 3) | (dst & 7)));
        tb_u32(b, (uint32_t)imm);
    }
}
static inline void x_add64_ri(TJitBuf *b, int d, int32_t i)
{
    if (i)
        x_alu64_ri(b, 0, d, i);
}
static inline void x_sub64_ri(TJitBuf *b, int d, int32_t i)
{
    if (i)
        x_alu64_ri(b, 5, d, i);
}
static inline void x_add32_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu32_ri(b, 0, d, i);
}
static inline void x_sub32_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu32_ri(b, 5, d, i);
}
static inline void x_cmp32_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu32_ri(b, 7, d, i);
}
static inline void x_cmp64_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu64_ri(b, 7, d, i);
}
static inline void x_and32_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu32_ri(b, 4, d, i);
}
static inline void x_and64_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu64_ri(b, 4, d, i);
}
static inline void x_or32_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu32_ri(b, 1, d, i);
}
static inline void x_or64_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu64_ri(b, 1, d, i);
}
static inline void x_xor32_ri(TJitBuf *b, int d, int32_t i)
{
    x_alu32_ri(b, 6, d, i);
}
static inline void x_test32_ri(TJitBuf *b, int d, uint32_t imm)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0xF7);
    tb_u8(b, (uint8_t)(0xC0 | (d & 7)));
    tb_u32(b, imm);
}

static inline void x_add32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, s, 0, d);
    tb_u8(b, 0x01);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_sub32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, s, 0, d);
    tb_u8(b, 0x29);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_and32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, s, 0, d);
    tb_u8(b, 0x21);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_or32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, s, 0, d);
    tb_u8(b, 0x09);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_xor32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, s, 0, d);
    tb_u8(b, 0x31);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_cmp32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, s, 0, d);
    tb_u8(b, 0x39);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_cmp64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, s, 0, d);
    tb_u8(b, 0x39);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_test32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, s, 0, d);
    tb_u8(b, 0x85);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_test64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, s, 0, d);
    tb_u8(b, 0x85);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_add64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, s, 0, d);
    tb_u8(b, 0x01);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_xor64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, s, 0, d);
    tb_u8(b, 0x31);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_sub64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, s, 0, d);
    tb_u8(b, 0x29);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}
static inline void x_mov16_mr(TJitBuf *b, int base, int32_t disp, int src)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, src, 0, base);
    tb_u8(b, 0x89);
    x_modrm_disp(b, src, base, disp);
}
static inline void x_mov8_mr(TJitBuf *b, int base, int32_t disp, int src)
{
    if (src >= 4 || (base & 8))
        x_rex(b, 0, src, 0, base);
    tb_u8(b, 0x88);
    x_modrm_disp(b, src, base, disp);
}
static inline void x_mov8_mi(TJitBuf *b, int base, int32_t disp, uint8_t imm)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0xC6);
    x_modrm_disp(b, 0, base, disp);
    tb_u8(b, imm);
}
static inline void x_mov16_mi(TJitBuf *b, int base, int32_t disp, uint16_t imm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0xC7);
    x_modrm_disp(b, 0, base, disp);
    tb_u8(b, (uint8_t)imm);
    tb_u8(b, (uint8_t)(imm >> 8));
}
static inline void x_cmp64_rm(TJitBuf *b, int reg, int base, int32_t disp)
{
    x_rex(b, 1, reg, 0, base);
    tb_u8(b, 0x3B);
    x_modrm_disp(b, reg, base, disp);
}
static inline void x_imul32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xAF);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_neg32(TJitBuf *b, int d)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0xF7);
    tb_u8(b, (uint8_t)(0xD8 | (d & 7)));
}
static inline void x_not32(TJitBuf *b, int d)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0xF7);
    tb_u8(b, (uint8_t)(0xD0 | (d & 7)));
}
static inline void x_cdq(TJitBuf *b)
{
    tb_u8(b, 0x99);
}
static inline void x_cqo(TJitBuf *b)
{
    tb_u8(b, 0x48);
    tb_u8(b, 0x99);
}
static inline void x_idiv32(TJitBuf *b, int d)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0xF7);
    tb_u8(b, (uint8_t)(0xF8 | (d & 7)));
}
static inline void x_idiv64(TJitBuf *b, int d)
{
    x_rex(b, 1, 0, 0, d);
    tb_u8(b, 0xF7);
    tb_u8(b, (uint8_t)(0xF8 | (d & 7)));
}
static inline void x_shl32_cl(TJitBuf *b, int d)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0xD3);
    tb_u8(b, (uint8_t)(0xE0 | (d & 7)));
}
static inline void x_shr32_cl(TJitBuf *b, int d)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0xD3);
    tb_u8(b, (uint8_t)(0xE8 | (d & 7)));
}
static inline void x_sar32_cl(TJitBuf *b, int d)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0xD3);
    tb_u8(b, (uint8_t)(0xF8 | (d & 7)));
}
static inline void x_shl64_ri(TJitBuf *b, int d, uint8_t imm)
{
    x_rex(b, 1, 0, 0, d);
    tb_u8(b, 0xC1);
    tb_u8(b, (uint8_t)(0xE0 | (d & 7)));
    tb_u8(b, imm);
}
static inline void x_setcc(TJitBuf *b, int cc, int d)
{
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0x0F);
    tb_u8(b, (uint8_t)(0x90 | cc));
    tb_u8(b, (uint8_t)(0xC0 | (d & 7)));
}
static inline void x_movzx8_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xB6);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}

/* Memory ALU helpers */
static inline void x_cmp32_mi(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 0, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x83);
        x_modrm_disp(b, 7, base, disp);
        tb_u8(b, (uint8_t)(int8_t)imm);
    } else {
        tb_u8(b, 0x81);
        x_modrm_disp(b, 7, base, disp);
        tb_u32(b, (uint32_t)imm);
    }
}
static inline void x_cmp64_mr(TJitBuf *b, int base, int32_t disp, int reg)
{
    x_rex(b, 1, reg, 0, base);
    tb_u8(b, 0x39);
    x_modrm_disp(b, reg, base, disp);
}
static inline void x_test8_mi(TJitBuf *b, int base, int32_t disp, uint8_t mask)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0xF6);
    x_modrm_disp(b, 0, base, disp);
    tb_u8(b, mask);
}
static inline void x_and8_mi(TJitBuf *b, int base, int32_t disp, uint8_t mask)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0x80);
    x_modrm_disp(b, 4, base, disp);
    tb_u8(b, mask);
}
static inline void x_or8_mi(TJitBuf *b, int base, int32_t disp, uint8_t mask)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0x80);
    x_modrm_disp(b, 1, base, disp);
    tb_u8(b, mask);
}
static inline void x_prefetchw_m(TJitBuf *b, int base, int32_t disp)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0x0f);
    tb_u8(b, 0x0d);
    x_modrm_disp(b, 1, base, disp);
}
static inline void x_add32_mi(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 0, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x83);
        x_modrm_disp(b, 0, base, disp);
        tb_u8(b, (uint8_t)(int8_t)imm);
    } else {
        tb_u8(b, 0x81);
        x_modrm_disp(b, 0, base, disp);
        tb_u32(b, (uint32_t)imm);
    }
}
static inline void x_sub32_mi(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 0, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x83);
        x_modrm_disp(b, 5, base, disp);
        tb_u8(b, (uint8_t)(int8_t)imm);
    } else {
        tb_u8(b, 0x81);
        x_modrm_disp(b, 5, base, disp);
        tb_u32(b, (uint32_t)imm);
    }
}

/* SSE2 Float64 & 128-bit XMM0..XMM15 helpers (full REX.R / REX.B support) */
static inline void x_movq_xr(TJitBuf *b, int xmm, int gpr)
{
    tb_u8(b, 0x66);
    x_rex(b, 1, xmm, 0, gpr);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x6E);
    tb_u8(b, (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static inline void x_movq_rx(TJitBuf *b, int gpr, int xmm)
{
    tb_u8(b, 0x66);
    x_rex(b, 1, xmm, 0, gpr);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x7E);
    tb_u8(b, (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static inline void x_movd_rx(TJitBuf *b, int gpr, int xmm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, xmm, 0, gpr);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x7E);
    tb_u8(b, (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static inline void x_movapd_xx(TJitBuf *b, int d, int s)
{
    if (d == s)
        return;
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x28);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_movsd_rm(TJitBuf *b, int xmm, int base, int32_t disp)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x10);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_movsd_mr(TJitBuf *b, int base, int32_t disp, int xmm)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x11);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_cvtsi2sd(TJitBuf *b, int xmm, int gpr)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, xmm, 0, gpr);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x2A);
    tb_u8(b, (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static inline void x_cvtsi2sd_rm(TJitBuf *b, int xmm, int base, int32_t disp)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x2A);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_addsd(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x58);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_sqrtsd(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x51);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_subsd(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x5C);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_mulsd(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x59);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_divsd(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x5E);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_ucomisd(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x2E);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_cvttsd2si(TJitBuf *b, int gpr, int xmm)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, gpr, 0, xmm);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x2C);
    tb_u8(b, (uint8_t)(0xC0 | ((gpr & 7) << 3) | (xmm & 7)));
}
static inline void x_cvttsd2si64(TJitBuf *b, int gpr, int xmm)
{
    tb_u8(b, 0xF2);
    x_rex(b, 1, gpr, 0, xmm);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x2C);
    tb_u8(b, (uint8_t)(0xC0 | ((gpr & 7) << 3) | (xmm & 7)));
}
static inline void x_cvtsi2sd64(TJitBuf *b, int xmm, int gpr)
{
    tb_u8(b, 0xF2);
    x_rex(b, 1, xmm, 0, gpr);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x2A);
    tb_u8(b, (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static inline void x_cvtss2sd_rm(TJitBuf *b, int xmm, int base, int32_t disp)
{
    tb_u8(b, 0xF3);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x5A);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_cvtsd2ss(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0xF2);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x5A);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_cvtsi2ss(TJitBuf *b, int xmm, int gpr)
{
    tb_u8(b, 0xF3);
    x_rex(b, 0, xmm, 0, gpr);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x2A);
    tb_u8(b, (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static inline void x_movss_mr(TJitBuf *b, int base, int32_t disp, int xmm)
{
    tb_u8(b, 0xF3);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x11);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_pxor(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xEF);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_roundsd_rr(TJitBuf *b, int d, int s, uint8_t imm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x3A);
    tb_u8(b, 0x0B);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
    tb_u8(b, imm);
}
static inline void x_roundsd_rm(TJitBuf *b, int d, int base, int32_t disp, uint8_t imm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x3A);
    tb_u8(b, 0x0B);
    x_modrm_disp(b, d, base, disp);
    tb_u8(b, imm);
}

/* Branches & Calls */
static inline void x_jmp(TJitBuf *b, int32_t lbl)
{
    tb_u8(b, 0xE9);
    uint32_t off = b->len;
    tb_u32(b, 0);
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_JMP, 0);
}
static inline void x_jcc(TJitBuf *b, int cc, int32_t lbl)
{
    tb_u8(b, 0x0F);
    tb_u8(b, (uint8_t)(0x80 | cc));
    uint32_t off = b->len;
    tb_u32(b, 0);
    tb_add_patch_ex(b, off, lbl, 0, TJIT_PATCH_JCC, (uint8_t)cc);
}
static inline void x_call_reg(TJitBuf *b, int r)
{
    if (r & 8)
        tb_u8(b, 0x41);
    tb_u8(b, 0xFF);
    tb_u8(b, (uint8_t)(0xD0 | (r & 7)));
}

/* Turbo-specific 16-byte JSValue & RC primitives */
static inline void x_load_jsval(TJitBuf *b, int val_r, int tag_r, int base, int32_t disp)
{
    if (val_r == base) {
        x_mov32_rm(b, tag_r, base, disp + 8);
        x_mov_rm(b, val_r, base, disp);
    } else {
        x_mov_rm(b, val_r, base, disp);
        x_mov32_rm(b, tag_r, base, disp + 8);
    }
}
static inline void x_store_jsval(TJitBuf *b, int base, int32_t disp, int val_r, int tag_r)
{
    x_mov_mr(b, base, disp, val_r);
    x_movsxd(b, tag_r, tag_r);
    x_mov_mr(b, base, disp + 8, tag_r);
}
static inline void x_dup_if_ref(TJitBuf *b, int val_r, int tag_r, int32_t rc_off)
{
    x_test32_rr(b, tag_r, tag_r);
    tb_u8(b, 0x79); /* jns rel8 — exact fixed-length add32_mi, 0 labels & 0 patches! */
    uint32_t disp_pos = b->len;
    tb_u8(b, 0);
    x_add32_mi(b, val_r, rc_off, 1);
    if (!b->oom)
        b->buf[disp_pos] = (uint8_t)(b->len - (disp_pos + 1u));
}
static inline void x_free_if_ref(TJitBuf *b, int val_r, int tag_r, int32_t rc_off, int32_t slow_lbl)
{
    int32_t done = tb_new_label(b);
    x_test32_rr(b, tag_r, tag_r);
    x_jcc(b, X_CC_NS, done);
    x_cmp32_mi(b, val_r, rc_off, 1);
    x_jcc(b, X_CC_LE, slow_lbl);
    x_sub32_mi(b, val_r, rc_off, 1);
    tb_bind(b, done);
}

static inline void x_imul64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xAF);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_bsr64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xBD);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_shr64_cl(TJitBuf *b, int r)
{
    x_rex(b, 1, 0, 0, r);
    tb_u8(b, 0xD3);
    tb_u8(b, (uint8_t)(0xE8 | (r & 7)));
}
static inline void x_neg64(TJitBuf *b, int r)
{
    x_rex(b, 1, 0, 0, r);
    tb_u8(b, 0xF7);
    tb_u8(b, (uint8_t)(0xD8 | (r & 7)));
}
static inline void x_shl32_ri(TJitBuf *b, int r, uint8_t imm)
{
    if (r >= 8)
        x_rex(b, 0, 0, 0, r);
    tb_u8(b, 0xC1);
    tb_u8(b, (uint8_t)(0xE0 | (r & 7)));
    tb_u8(b, imm);
}
static inline void x_shr32_ri(TJitBuf *b, int r, uint8_t imm)
{
    if (r >= 8)
        x_rex(b, 0, 0, 0, r);
    tb_u8(b, 0xC1);
    tb_u8(b, (uint8_t)(0xE8 | (r & 7)));
    tb_u8(b, imm);
}
static inline void x_sar32_ri(TJitBuf *b, int r, uint8_t imm)
{
    if (r >= 8)
        x_rex(b, 0, 0, 0, r);
    tb_u8(b, 0xC1);
    tb_u8(b, (uint8_t)(0xF8 | (r & 7)));
    tb_u8(b, imm);
}

static inline void x_jmp_reg(TJitBuf *b, int r)
{
    if (r & 8)
        tb_u8(b, 0x41);
    tb_u8(b, 0xFF);
    tb_u8(b, (uint8_t)(0xE0 | (r & 7)));
}
static inline void x_jmp_rm(TJitBuf *b, int base, int32_t disp)
{
    if (base & 8)
        tb_u8(b, 0x41);
    tb_u8(b, 0xFF);
    x_modrm_disp(b, 4, base, disp);
}
static inline void x_lea_rip_label(TJitBuf *b, int dst, int32_t lbl)
{
    x_rex(b, 1, dst, 0, 0);
    tb_u8(b, 0x8D);
    tb_u8(b, (uint8_t)(((dst & 7) << 3) | 5));
    tb_add_patch(b, b->len, lbl);
    tb_u32(b, 0);
}
static inline void x_bt32_mr(TJitBuf *b, int base, int bit_reg)
{
    x_rex(b, 0, bit_reg, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xA3);
    x_modrm_disp(b, bit_reg, base, 0);
}

static inline void x_movd_xr(TJitBuf *b, int xmm, int gpr)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, xmm, 0, gpr);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x6E);
    tb_u8(b, (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static inline void x_pshufd(TJitBuf *b, int d, int s, uint8_t imm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x70);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
    tb_u8(b, imm);
}
static inline void x_movdqu_rm(TJitBuf *b, int xmm, int base, int32_t disp)
{
    tb_u8(b, 0xF3);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x6F);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_movdqu_mr(TJitBuf *b, int base, int32_t disp, int xmm)
{
    tb_u8(b, 0xF3);
    x_rex(b, 0, xmm, 0, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x7F);
    x_modrm_disp(b, xmm, base, disp);
}
static inline void x_movdqa_rr(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x6F);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_pcmpeqb(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x74);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_pcmpeqw(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x75);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_pand(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xDB);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_por(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xEB);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_psubusb(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xD8);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_psubusw(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xD9);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_psubb(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xF8);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_psubw(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xF9);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_psrlw_ri(TJitBuf *b, int d, uint8_t imm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, 0, 0, d);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x71);
    tb_u8(b, (uint8_t)(0xD0 | (d & 7)));
    tb_u8(b, imm);
}
static inline void x_pshufb(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x38);
    tb_u8(b, 0x00);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}
static inline void x_pmovmskb(TJitBuf *b, int gpr, int xmm)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, gpr, 0, xmm);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xD7);
    tb_u8(b, (uint8_t)(0xC0 | ((gpr & 7) << 3) | (xmm & 7)));
}
static inline void x_bsf32_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xBC);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}

static inline void x_shr64_ri(TJitBuf *b, int r, uint8_t imm)
{
    x_rex(b, 1, 0, 0, r);
    tb_u8(b, 0xC1);
    tb_u8(b, (uint8_t)(0xE8 | (r & 7)));
    tb_u8(b, imm);
}
static inline void x_or64_rr(TJitBuf *b, int d, int s)
{
    x_rex(b, 1, s, 0, d);
    tb_u8(b, 0x09);
    tb_u8(b, (uint8_t)(0xC0 | ((s & 7) << 3) | (d & 7)));
}

static inline void x_cmp32_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x3B);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_and32_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x23);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_or32_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 0, dst, 0, base);
    tb_u8(b, 0x0B);
    x_modrm_disp(b, dst, base, disp);
}
static inline void x_cmp8_mi(TJitBuf *b, int base, int32_t disp, int8_t imm)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0x80);
    x_modrm_disp(b, 7, base, disp);
    tb_u8(b, (uint8_t)imm);
}
static inline void x_cmp64_mi32(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 1, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x83);
        x_modrm_disp(b, 7, base, disp);
        tb_u8(b, (uint8_t)(int8_t)imm);
    } else {
        tb_u8(b, 0x81);
        x_modrm_disp(b, 7, base, disp);
        tb_u32(b, (uint32_t)imm);
    }
}
static inline void x_sub64_mi32(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 1, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        tb_u8(b, 0x83);
        x_modrm_disp(b, 5, base, disp);
        tb_u8(b, (uint8_t)(int8_t)imm);
    } else {
        tb_u8(b, 0x81);
        x_modrm_disp(b, 5, base, disp);
        tb_u32(b, (uint32_t)imm);
    }
}
static inline void x_sub64_mr(TJitBuf *b, int base, int32_t disp, int reg)
{
    x_rex(b, 1, reg, 0, base);
    tb_u8(b, 0x29);
    x_modrm_disp(b, reg, base, disp);
}
static inline void x_test32_mi(TJitBuf *b, int base, int32_t disp, int32_t imm)
{
    x_rex(b, 0, 0, 0, base);
    tb_u8(b, 0xF7);
    x_modrm_disp(b, 0, base, disp);
    tb_u32(b, (uint32_t)imm);
}
static inline void x_movsxd32(TJitBuf *b, int dst, int src)
{
    uint8_t rex = 0x48 | ((dst & 8) ? 4 : 0) | ((src & 8) ? 1 : 0);
    tb_u8(b, rex);
    tb_u8(b, 0x63);
    tb_u8(b, (uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}

static inline void x_punpcklqdq(TJitBuf *b, int d, int s)
{
    tb_u8(b, 0x66);
    x_rex(b, 0, d, 0, s);
    tb_u8(b, 0x0F);
    tb_u8(b, 0x6C);
    tb_u8(b, (uint8_t)(0xC0 | ((d & 7) << 3) | (s & 7)));
}

static inline void x_movzx8_rm_idx(TJitBuf *b, int dst, int base, int idx, int scale_log2,
                                   int32_t disp)
{
    x_rex(b, 0, dst, idx, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xB6);
    int b7 = base & 7, i7 = idx & 7, r7 = dst & 7;
    if (disp == 0 && b7 != 5) {
        tb_u8(b, (uint8_t)((0 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
    } else if (disp >= -128 && disp <= 127) {
        tb_u8(b, (uint8_t)((1 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
        tb_u8(b, (uint8_t)(int8_t)disp);
    } else {
        tb_u8(b, (uint8_t)((2 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
        tb_u32(b, (uint32_t)disp);
    }
}

static inline void x_movzx16_rm_idx(TJitBuf *b, int dst, int base, int idx, int scale_log2,
                                    int32_t disp)
{
    x_rex(b, 0, dst, idx, base);
    tb_u8(b, 0x0F);
    tb_u8(b, 0xB7);
    int b7 = base & 7, i7 = idx & 7, r7 = dst & 7;
    if (disp == 0 && b7 != 5) {
        tb_u8(b, (uint8_t)((0 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
    } else if (disp >= -128 && disp <= 127) {
        tb_u8(b, (uint8_t)((1 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
        tb_u8(b, (uint8_t)(int8_t)disp);
    } else {
        tb_u8(b, (uint8_t)((2 << 6) | (r7 << 3) | 4));
        tb_u8(b, (uint8_t)((scale_log2 << 6) | (i7 << 3) | b7));
        tb_u32(b, (uint32_t)disp);
    }
}

/* G8-2: Store 32-bit int32/bool payload as a full 64-bit QWORD into JSValue.u [base+disp].
 * Matches QuickJS JS_MKVAL (`u.uint64 = (uint32_t)val`) and eliminates 16-cycle x86-64
 * partial-store-to-wide-load forwarding stalls when subsequently read via 64-bit `x_load_jsval`! */
static inline void x_store_u32_payload(TJitBuf *b, int base, int32_t disp, int src)
{
    if (src == X_R11) {
        x_mov32_rr(b, X_R11, X_R11);
        x_mov_mr(b, base, disp, X_R11);
    } else if (base == X_R11) {
        x_mov32_mr(b, base, disp, src);
        x_mov32_mi32(b, base, disp + 4, 0);
    } else {
        x_mov32_rr(b, X_R11, src);
        x_mov_mr(b, base, disp, X_R11);
    }
}

/* Variant when `src` is dead after the store (zero-extends `src` in place, 0 scratch regs!) */
static inline void x_store_u32_payload_consume(TJitBuf *b, int base, int32_t disp, int src)
{
    x_mov32_rr(b, src, src);
    x_mov_mr(b, base, disp, src);
}

/* Portable ISA abstractions for common/jit/ */
#define TJIT_CC_FP_NAN X_CC_P
#define TJIT_ARCH_CALL_PUSH_BYTES 8

static inline void x_arch_entry(TJitBuf *b)
{
    x_endbr64(b);
}

static inline void x_align_code_nop(TJitBuf *b, uint32_t align_mask)
{
    while (b->len & align_mask)
        tb_u8(b, 0x90);
}

static inline void x_align_code_trap(TJitBuf *b, uint32_t align_mask)
{
    while (b->len & align_mask)
        tb_u8(b, 0xCC);
}

static inline void tb_emit_bytes(TJitBuf *b, const void *src, uint32_t n)
{
    const uint8_t *p = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++)
        tb_u8(b, p[i]);
}

static inline void x_movsxd32_rm(TJitBuf *b, int dst, int base, int32_t disp)
{
    x_rex(b, 1, dst, 0, base);
    tb_u8(b, 0x63);
    x_modrm_disp(b, dst, base, disp);
}

static inline void x_emit_jtbl_rel32(TJitBuf *b, int32_t target_lbl)
{
    if (target_lbl >= 0)
        tb_add_patch(b, b->len, target_lbl);
    tb_u32(b, 0);
}

static inline void x_emit_jtbl_pad32(TJitBuf *b)
{
    tb_u32(b, 0);
}

static inline void x_call_lbl(TJitBuf *b, int32_t lbl)
{
    tb_u8(b, 0xE8);
    uint32_t off = b->len;
    tb_u32(b, 0);
    tb_add_patch(b, off, lbl);
}

static inline void x_call_rel32_ext(TJitBuf *b, uint64_t target)
{
    tb_u8(b, 0xE8);
    uint32_t off = b->len;
    tb_u32(b, 0);
    tb_add_patch_ex(b, off, -1, target, TJIT_PATCH_EXT_REL32, 0);
}

static inline void x_jmp_rel32_ext(TJitBuf *b, uint64_t target)
{
    tb_u8(b, 0xE9);
    uint32_t off = b->len;
    tb_u32(b, 0);
    tb_add_patch_ex(b, off, -1, target, TJIT_PATCH_EXT_REL32, 0);
}

static inline void tjit_arch_fill_trap(void *dst, size_t len)
{
    memset(dst, 0xCC, len);
}

static inline void tjit_arch_flush_icache(void *rx, size_t len)
{
#if defined(_WIN32)
    FlushInstructionCache(GetCurrentProcess(), rx, len);
#else
    (void)rx;
    (void)len;
#endif
}

static inline int tjit_arch_has_ssse3(void)
{
#if defined(__SSSE3__)
    return 1;
#elif defined(_MSC_VER)
    static volatile long cached = -1;
    long v = cached;
    if (v >= 0)
        return (int)v;
    int cpu_info[4] = {0, 0, 0, 0};
    __cpuid(cpu_info, 1);
    v = (cpu_info[2] & (1 << 9)) != 0 ? 1L : 0L;
    cached = v;
    return (int)v;
#elif defined(__x86_64__)
    static int cached = -1;
    int v = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (v >= 0)
        return v;
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    v = (__get_cpuid(1u, &eax, &ebx, &ecx, &edx) && (ecx & (1u << 9)) != 0) ? 1 : 0;
    __atomic_store_n(&cached, v, __ATOMIC_RELAXED);
    return v;
#else
    return 0;
#endif
}

#if defined(__APPLE__) && defined(__x86_64__)
#define TJIT_HAS_FAST_THREAD_ID 1
static inline uintptr_t tjit_arch_fast_thread_id(void)
{
    uintptr_t tp;
    __asm__("movq %%gs:0, %0"
            : "=r"(tp)); /* Darwin XNU TSD slot 0 = _pthread_self (>=8, 8B-aligned) */
    return tp;
}
#elif (defined(__linux__) || defined(__ANDROID__)) && defined(__x86_64__)
#define TJIT_HAS_FAST_THREAD_ID 1
static inline uintptr_t tjit_arch_fast_thread_id(void)
{
    uintptr_t tp;
    __asm__("movq %%fs:0, %0"
            : "=r"(tp)); /* SysV/Bionic x86-64 TCB self-pointer (>=16, 16B-aligned) */
    return tp;
}
#elif defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
#define TJIT_HAS_FAST_THREAD_ID 1
static inline uintptr_t tjit_arch_fast_thread_id(void)
{
#if defined(_MSC_VER)
    return (uintptr_t)__readgsqword(0x30); /* Win64 TEB NT_TIB.Self (>=4096, page-aligned) */
#else
    uintptr_t tp;
    __asm__("movq %%gs:0x30, %0" : "=r"(tp)); /* Win64 TEB NT_TIB.Self (>=4096, page-aligned) */
    return tp;
#endif
}
#endif

/* Convert internal SysV arg regs (RDI,RSI,RDX,RCX,R8,R9) to host C ABI.
 * On SysV targets this is a single `call reg` / `jmp reg`.
 * On Win64 (MSVC & MinGW) this allocates 32B shadow space + 16B stack args (48B total,
 * preserving 16B alignment) and shuffles args to RCX,RDX,R8,R9,[rsp+32],[rsp+40]. */
static inline void x_call_c_reg(TJitBuf *b, int reg)
{
#if defined(_WIN32)
    if (reg != X_RAX)
        x_mov_rr(b, X_RAX, reg);
    x_sub64_ri(b, X_RSP, 48);
    x_mov_mr(b, X_RSP, 32, X_R8);
    x_mov_mr(b, X_RSP, 40, X_R9);
    x_mov_rr(b, X_R9, X_RCX);
    x_mov_rr(b, X_R8, X_RDX);
    x_mov_rr(b, X_RDX, X_RSI);
    x_mov_rr(b, X_RCX, X_RDI);
    x_call_reg(b, X_RAX);
    x_add64_ri(b, X_RSP, 48);
#else
    x_call_reg(b, reg);
#endif
}

/* Tail-call from an internal JIT stub entry (RSP % 16 == 8) to a host C function. */
static inline void x_tailcall_c_reg(TJitBuf *b, int reg)
{
#if defined(_WIN32)
    if (reg != X_RAX)
        x_mov_rr(b, X_RAX, reg);
    x_sub64_ri(b, X_RSP, 56);
    x_mov_mr(b, X_RSP, 32, X_R8);
    x_mov_mr(b, X_RSP, 40, X_R9);
    x_mov_rr(b, X_R9, X_RCX);
    x_mov_rr(b, X_R8, X_RDX);
    x_mov_rr(b, X_RDX, X_RSI);
    x_mov_rr(b, X_RCX, X_RDI);
    x_call_reg(b, X_RAX);
    x_add64_ri(b, X_RSP, 56);
    x_ret(b);
#else
    x_jmp_reg(b, reg);
#endif
}

static inline int tjit_arch_patch_ext_rel32(uint8_t *dst, uint32_t disp_off, uint64_t target_addr)
{
    int64_t rel64 = (int64_t)target_addr - (int64_t)((uintptr_t)dst + disp_off + 4u);
    if (rel64 < INT32_MIN || rel64 > INT32_MAX)
        return 0;
    int32_t rel32 = (int32_t)rel64;
    memcpy(dst + disp_off, &rel32, 4);
    return 1;
}

/* 16B/Cycle SSE2 First+Last Substring & 16-Bit UTF-16 Search Helpers */
static inline int tjit_arch_simd_memchr8_short_first(const uint8_t *hay, int hlen, uint8_t ch)
{
    if (hlen <= 0)
        return -1;
#ifdef TJIT_X64_SSE2
    if (hlen >= 16) {
        const __m128i vc = _mm_set1_epi8((char)ch);
        __m128i b0 = _mm_loadu_si128((const __m128i *)(const void *)hay);
        uint32_t m0 = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(b0, vc));
        if (m0 != 0u)
            return (int)__builtin_ctz(m0);
        if (hlen >= 32) {
            __m128i b1 = _mm_loadu_si128((const __m128i *)(const void *)(hay + 16));
            uint32_t m1 = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(b1, vc));
            if (m1 != 0u)
                return 16 + (int)__builtin_ctz(m1);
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
#ifdef TJIT_X64_SSE2
    if (limit >= 15) {
        const __m128i vf = _mm_set1_epi8((char)first);
        const __m128i vl = _mm_set1_epi8((char)last);
        for (; i + 15 <= limit; i += 16) {
            __m128i b0 = _mm_loadu_si128((const __m128i *)(const void *)(hay + i));
            __m128i b1 = _mm_loadu_si128((const __m128i *)(const void *)(hay + i + nlen - 1));
            uint32_t mask = (uint32_t)_mm_movemask_epi8(
                _mm_and_si128(_mm_cmpeq_epi8(b0, vf), _mm_cmpeq_epi8(b1, vl)));
            while (mask != 0u) {
                uint32_t bit = (uint32_t)__builtin_ctz(mask);
                int idx = i + (int)bit;
                if (nlen <= 2 || memcmp(hay + idx + 1, ndl + 1, (size_t)(nlen - 2)) == 0)
                    return idx;
                mask &= mask - 1u;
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
#ifdef TJIT_X64_SSE2
    const __m128i vc = _mm_set1_epi8((char)ch);
    while (i >= 15) {
        int base = i - 15;
        __m128i b0 = _mm_loadu_si128((const __m128i *)(const void *)(hay + base));
        uint32_t mask = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(b0, vc));
        if (mask != 0u)
            return base + (31 - __builtin_clz(mask));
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
#ifdef TJIT_X64_SSE2
    const __m128i vf = _mm_set1_epi8((char)first);
    const __m128i vl = _mm_set1_epi8((char)last);
    while (i >= 15) {
        int base = i - 15;
        __m128i b0 = _mm_loadu_si128((const __m128i *)(const void *)(hay + base));
        __m128i b1 = _mm_loadu_si128((const __m128i *)(const void *)(hay + base + nlen - 1));
        uint32_t mask = (uint32_t)_mm_movemask_epi8(
            _mm_and_si128(_mm_cmpeq_epi8(b0, vf), _mm_cmpeq_epi8(b1, vl)));
        while (mask != 0u) {
            int bit = 31 - __builtin_clz(mask);
            int idx = base + bit;
            if (nlen <= 2 || memcmp(hay + idx + 1, ndl + 1, (size_t)(nlen - 2)) == 0)
                return idx;
            mask &= ~(1u << bit);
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
#ifdef TJIT_X64_SSE2
    if (hlen >= 8) {
        const __m128i vc = _mm_set1_epi16((short)ch);
        for (; i + 8 <= hlen; i += 8) {
            __m128i w = _mm_loadu_si128((const __m128i *)(const void *)(hay + i));
            uint32_t mask = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi16(w, vc));
            if (mask != 0u)
                return i + ((int)__builtin_ctz(mask) >> 1);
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
#ifdef TJIT_X64_SSE2
    if (limit >= 7) {
        const __m128i vf = _mm_set1_epi16((short)first);
        const __m128i vl = _mm_set1_epi16((short)last);
        for (; i + 7 <= limit; i += 8) {
            __m128i w0 = _mm_loadu_si128((const __m128i *)(const void *)(hay + i));
            __m128i w1 = _mm_loadu_si128((const __m128i *)(const void *)(hay + i + nlen - 1));
            uint32_t mask = (uint32_t)_mm_movemask_epi8(
                _mm_and_si128(_mm_cmpeq_epi16(w0, vf), _mm_cmpeq_epi16(w1, vl)));
            while (mask != 0u) {
                uint32_t bit = (uint32_t)__builtin_ctz(mask);
                int lane = (int)(bit >> 1);
                int idx = i + lane;
                if (nlen <= 2 || memcmp(hay + idx + 1, ndl + 1, (size_t)(nlen - 2) * 2u) == 0)
                    return idx;
                mask &= ~(3u << (lane * 2));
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

#endif /* QJS_TJIT_EMIT_X86_64_H */
