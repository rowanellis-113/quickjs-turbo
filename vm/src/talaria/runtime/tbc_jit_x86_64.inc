/*
 * Talaria TBC v1 Tier-B Microsecond In-Process W^X Native Machine-Code Lowering (System V AMD64)
 *
 * Included directly by tbc_runtime.c. Lowers register-allocated 64-bit TBC v1 instructions into
 * native machine code with:
 *   - Global physical register pinning: ri[0..4] -> r8d..r11d, edi; rf[0..7] -> xmm2..xmm9
 *   - Inline TypedArray (u8/i32/u32/f32/f64) & JS FastArray (RO/RW/DIRECT) load/store fastpaths
 *   - Inline Monomorphic JSShape* PIC property read fastpath (zero C call on IC hit)
 *   - Inline F64_TO_I32, RETURN, TO_BOOL, MOV_PTR, CONST_*, STR_CHAR_CODE_I32, and MATH intrinsics
 */

#if TBC_HAS_NATIVE_JIT && (defined(__x86_64__) || defined(_M_X64))

#if defined(_WIN32) || defined(TBC_FORCE_MS_ABI_TEST)
#define TBC_X64_MS_ABI 1
#else
#define TBC_X64_MS_ABI 0
#endif
#define TBC_JIT_PIN_I32 5u
#define TBC_JIT_PIN_F64 14u

typedef struct TbcJitPatch {
    uint32_t code_pos; /* offset of rel32 in buf */
    uint32_t kind;     /* 0 = target TBC pc, 1 = deopt, 2 = exc, 3 = ret_ok */
    uint32_t target_pc;
} TbcJitPatch;

typedef struct TbcJitBuf {
    uint8_t *buf;
    uint32_t len;
    uint32_t cap;
    TbcJitPatch *patches;
    uint32_t patch_cnt;
    uint32_t patch_cap;
    uint8_t n_pin_i;
    uint8_t n_pin_f;
    bool oom;
} TbcJitBuf;

static inline bool tbc_jb_ensure(TbcJitBuf *jb, uint32_t extra)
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

static inline void tbc_jb_u8(TbcJitBuf *jb, uint8_t b0)
{
    if (tbc_jb_ensure(jb, 1u))
        jb->buf[jb->len++] = b0;
}

static inline void tbc_jb_b2(TbcJitBuf *jb, uint8_t b0, uint8_t b1)
{
    if (tbc_jb_ensure(jb, 2u)) {
        jb->buf[jb->len++] = b0;
        jb->buf[jb->len++] = b1;
    }
}

static inline void tbc_jb_b3(TbcJitBuf *jb, uint8_t b0, uint8_t b1, uint8_t b2)
{
    if (tbc_jb_ensure(jb, 3u)) {
        jb->buf[jb->len++] = b0;
        jb->buf[jb->len++] = b1;
        jb->buf[jb->len++] = b2;
    }
}

static inline void tbc_jb_b4(TbcJitBuf *jb, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3)
{
    if (tbc_jb_ensure(jb, 4u)) {
        jb->buf[jb->len++] = b0;
        jb->buf[jb->len++] = b1;
        jb->buf[jb->len++] = b2;
        jb->buf[jb->len++] = b3;
    }
}

static inline void tbc_jb_b5(TbcJitBuf *jb, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3,
                             uint8_t b4)
{
    if (tbc_jb_ensure(jb, 5u)) {
        jb->buf[jb->len++] = b0;
        jb->buf[jb->len++] = b1;
        jb->buf[jb->len++] = b2;
        jb->buf[jb->len++] = b3;
        jb->buf[jb->len++] = b4;
    }
}

static inline void tbc_jb_i32(TbcJitBuf *jb, int32_t v)
{
    if (tbc_jb_ensure(jb, 4u)) {
        memcpy(jb->buf + jb->len, &v, 4u);
        jb->len += 4u;
    }
}

static inline void tbc_jb_u64(TbcJitBuf *jb, uint64_t v)
{
    if (tbc_jb_ensure(jb, 8u)) {
        memcpy(jb->buf + jb->len, &v, 8u);
        jb->len += 8u;
    }
}

static inline uint32_t tbc_jb_jcc8_begin(TbcJitBuf *jb, uint8_t op8)
{
    tbc_jb_b2(jb, op8, 0u);
    return jb->len;
}

static inline void tbc_jb_jcc8_end(TbcJitBuf *jb, uint32_t mark)
{
    if (!jb->oom) {
        uint32_t rel = jb->len - mark;
        if (TLR_UNLIKELY(rel > 127u))
            jb->oom = true;
        else
            jb->buf[mark - 1u] = (uint8_t)rel;
    }
}

static inline uint32_t tbc_jb_jcc32_begin(TbcJitBuf *jb, uint8_t cc2)
{
    tbc_jb_b2(jb, 0x0F, cc2);
    tbc_jb_i32(jb, 0);
    return jb->len;
}

static inline void tbc_jb_jcc32_end(TbcJitBuf *jb, uint32_t mark_after)
{
    if (!jb->oom) {
        int32_t rel = (int32_t)jb->len - (int32_t)mark_after;
        memcpy(jb->buf + (mark_after - 4u), &rel, 4u);
    }
}

static inline void tbc_jb_add_patch(TbcJitBuf *jb, uint32_t code_pos, uint32_t kind,
                                    uint32_t target_pc)
{
    if (TLR_UNLIKELY(jb->oom))
        return;
    if (jb->patch_cnt >= jb->patch_cap) {
        uint32_t ncap = jb->patch_cap ? jb->patch_cap * 2u : 64u;
        TbcJitPatch *np = (TbcJitPatch *)realloc(jb->patches, (size_t)ncap * sizeof(*np));
        if (!np) {
            jb->oom = true;
            return;
        }
        jb->patches = np;
        jb->patch_cap = ncap;
    }
    jb->patches[jb->patch_cnt++] = (TbcJitPatch){code_pos, kind, target_pc};
}

static inline void tbc_jb_jmp_patch(TbcJitBuf *jb, uint32_t kind, uint32_t target_pc)
{
    tbc_jb_u8(jb, 0xE9);
    uint32_t pos = jb->len;
    tbc_jb_i32(jb, 0);
    tbc_jb_add_patch(jb, pos, kind, target_pc);
}

static inline void tbc_jb_jcc_patch(TbcJitBuf *jb, uint8_t cc2, uint32_t kind, uint32_t target_pc)
{
    tbc_jb_b2(jb, 0x0F, cc2);
    uint32_t pos = jb->len;
    tbc_jb_i32(jb, 0);
    tbc_jb_add_patch(jb, pos, kind, target_pc);
}

/* Fixed register mapping across native worker:
 *   Callee-saved bases:
 *     rbx = ef->ri       (int32_t *)
 *     r12 = ef->rf       (double *)
 *     r13 = ef->rs       (TlrSeqDesc **)
 *     r14 = ef           (TbcExecFrame *)
 *     r15 = ef->f64_pool (const double *)
 *   Pinned hot virtual registers (synced around C helper calls):
 *     ri[0..3] -> r8d, r9d, r10d, r11d
 *     ri[4]    -> edi
 *     rf[0..5] -> xmm2..xmm7
 *     rf[6..7] -> xmm8..xmm9
 *   Scratch registers:
 *     rax, rcx, rdx, rsi, xmm0, xmm1
 */
static inline void tbc_emit_spill_pinned(TbcJitBuf *jb)
{
    for (uint8_t k = 0; k < jb->n_pin_i; k++) {
        if (k < 4u)
            tbc_jb_b4(jb, 0x44, 0x89, (uint8_t)(0x43u | (k << 3)), (uint8_t)(k * 4u));
        else
            tbc_jb_b3(jb, 0x89, 0x7B, 16u);
    }
    for (uint8_t k = 0; k < jb->n_pin_f; k++) {
        if (k < 6u) {
            tbc_jb_b5(jb, 0xF2, 0x41, 0x0F, 0x11, (uint8_t)(0x44u | ((k + 2u) << 3)));
            tbc_jb_b2(jb, 0x24, (uint8_t)(k * 8u));
        } else {
            tbc_jb_b5(jb, 0xF2, 0x45, 0x0F, 0x11, (uint8_t)(0x44u | ((k - 6u) << 3)));
            tbc_jb_b2(jb, 0x24, (uint8_t)(k * 8u));
        }
    }
}

static inline void tbc_emit_reload_pinned(TbcJitBuf *jb)
{
    for (uint8_t k = 0; k < jb->n_pin_i; k++) {
        if (k < 4u)
            tbc_jb_b4(jb, 0x44, 0x8B, (uint8_t)(0x43u | (k << 3)), (uint8_t)(k * 4u));
        else
            tbc_jb_b3(jb, 0x8B, 0x7B, 16u);
    }
    for (uint8_t k = 0; k < jb->n_pin_f; k++) {
        if (k < 6u) {
            tbc_jb_b5(jb, 0xF2, 0x41, 0x0F, 0x10, (uint8_t)(0x44u | ((k + 2u) << 3)));
            tbc_jb_b2(jb, 0x24, (uint8_t)(k * 8u));
        } else {
            tbc_jb_b5(jb, 0xF2, 0x45, 0x0F, 0x10, (uint8_t)(0x44u | ((k - 6u) << 3)));
            tbc_jb_b2(jb, 0x24, (uint8_t)(k * 8u));
        }
    }
}

static inline void tbc_emit_load_ri_gpr(TbcJitBuf *jb, uint8_t dst_gpr, uint16_t slot)
{
    if (slot < 4u) {
        tbc_jb_b3(jb, 0x44, 0x89, (uint8_t)(0xC0u | ((uint8_t)slot << 3) | dst_gpr));
    } else if (slot == 4u) {
        tbc_jb_b2(jb, 0x89, (uint8_t)(0xF8u | dst_gpr));
    } else {
        uint32_t off = (uint32_t)slot * 4u;
        if (off < 128u) {
            tbc_jb_b3(jb, 0x8B, (uint8_t)(0x43u | (dst_gpr << 3)), (uint8_t)off);
        } else {
            tbc_jb_b2(jb, 0x8B, (uint8_t)(0x83u | (dst_gpr << 3)));
            tbc_jb_i32(jb, (int32_t)off);
        }
    }
}

static inline void tbc_emit_store_ri_gpr(TbcJitBuf *jb, uint8_t src_gpr, uint16_t slot)
{
    if (slot < 4u) {
        tbc_jb_b3(jb, 0x41, 0x89, (uint8_t)(0xC0u | (src_gpr << 3) | (uint8_t)slot));
    } else if (slot == 4u) {
        tbc_jb_b2(jb, 0x89, (uint8_t)(0xC7u | (src_gpr << 3)));
    } else {
        uint32_t off = (uint32_t)slot * 4u;
        if (off < 128u) {
            tbc_jb_b3(jb, 0x89, (uint8_t)(0x43u | (src_gpr << 3)), (uint8_t)off);
        } else {
            tbc_jb_b2(jb, 0x89, (uint8_t)(0x83u | (src_gpr << 3)));
            tbc_jb_i32(jb, (int32_t)off);
        }
    }
}

static inline void tbc_emit_load_ri_eax(TbcJitBuf *jb, uint16_t slot)
{
    tbc_emit_load_ri_gpr(jb, 0u, slot);
}
static inline void tbc_emit_load_ri_ecx(TbcJitBuf *jb, uint16_t slot)
{
    tbc_emit_load_ri_gpr(jb, 1u, slot);
}
static inline void tbc_emit_load_ri_edx(TbcJitBuf *jb, uint16_t slot)
{
    tbc_emit_load_ri_gpr(jb, 2u, slot);
}
static inline void tbc_emit_load_idx_edx(TbcJitBuf *jb, uint16_t slot, uint16_t n_i32,
                                         const uint8_t *is_c, const int32_t *c_val)
{
    if (is_c && slot < n_i32 && is_c[slot]) {
        int32_t v = c_val[slot];
        if (v == 0) {
            tbc_jb_b2(jb, 0x31, 0xD2);
        } else {
            tbc_jb_u8(jb, 0xBA);
            tbc_jb_i32(jb, v);
        }
    } else {
        tbc_emit_load_ri_edx(jb, slot);
    }
}
static inline bool tbc_op_may_write_ri(uint8_t op)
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
static inline void tbc_emit_store_ri_eax(TbcJitBuf *jb, uint16_t slot)
{
    tbc_emit_store_ri_gpr(jb, 0u, slot);
}
static inline void tbc_emit_store_ri_ecx(TbcJitBuf *jb, uint16_t slot)
{
    tbc_emit_store_ri_gpr(jb, 1u, slot);
}

static inline void tbc_emit_load_rf_xmm(TbcJitBuf *jb, uint8_t dst_xmm, uint16_t slot)
{
    if (slot < 6u) {
        tbc_jb_b4(jb, 0x66, 0x0F, 0x28, (uint8_t)(0xC0u | (dst_xmm << 3) | ((uint8_t)slot + 2u)));
    } else if (slot < 14u) {
        tbc_jb_b5(jb, 0x66, 0x41, 0x0F, 0x28,
                  (uint8_t)(0xC0u | (dst_xmm << 3) | ((uint8_t)slot - 6u)));
    } else {
        uint32_t off = (uint32_t)slot * 8u;
        if (off < 128u) {
            tbc_jb_b5(jb, 0xF2, 0x41, 0x0F, 0x10, (uint8_t)(0x44u | (dst_xmm << 3)));
            tbc_jb_b2(jb, 0x24, (uint8_t)off);
        } else {
            tbc_jb_b5(jb, 0xF2, 0x41, 0x0F, 0x10, (uint8_t)(0x84u | (dst_xmm << 3)));
            tbc_jb_u8(jb, 0x24);
            tbc_jb_i32(jb, (int32_t)off);
        }
    }
}

static inline void tbc_emit_load_rf_xmm0(TbcJitBuf *jb, uint16_t slot)
{
    tbc_emit_load_rf_xmm(jb, 0u, slot);
}
static inline void tbc_emit_load_rf_xmm1(TbcJitBuf *jb, uint16_t slot)
{
    tbc_emit_load_rf_xmm(jb, 1u, slot);
}

static inline void tbc_emit_store_rf_xmm0(TbcJitBuf *jb, uint16_t slot)
{
    if (slot < 6u) {
        tbc_jb_b4(jb, 0x66, 0x0F, 0x28, (uint8_t)(0xC0u | (((uint8_t)slot + 2u) << 3)));
    } else if (slot < 14u) {
        tbc_jb_b5(jb, 0x66, 0x44, 0x0F, 0x28, (uint8_t)(0xC0u | (((uint8_t)slot - 6u) << 3)));
    } else {
        uint32_t off = (uint32_t)slot * 8u;
        if (off < 128u) {
            tbc_jb_b5(jb, 0xF2, 0x41, 0x0F, 0x11, 0x44);
            tbc_jb_b2(jb, 0x24, (uint8_t)off);
        } else {
            tbc_jb_b5(jb, 0xF2, 0x41, 0x0F, 0x11, 0x84);
            tbc_jb_u8(jb, 0x24);
            tbc_jb_i32(jb, (int32_t)off);
        }
    }
}

static inline void tbc_emit_load_rs_rcx(TbcJitBuf *jb, uint16_t slot)
{
    uint32_t off = (uint32_t)slot * 8u;
    if (off < 128u) {
        tbc_jb_b4(jb, 0x49, 0x8B, 0x4D, (uint8_t)off);
    } else {
        tbc_jb_b3(jb, 0x49, 0x8B, 0x8D);
        tbc_jb_i32(jb, (int32_t)off);
    }
}

static inline void tbc_emit_helper_call(TbcJitBuf *jb, uint32_t pc, bool can_return)
{
    tbc_emit_spill_pinned(jb);
#if TBC_X64_MS_ABI
    tbc_jb_b3(jb, 0x4C, 0x89, 0xF1); /* mov rcx, r14 */
    tbc_jb_u8(jb, 0xBA);             /* mov edx, pc */
#else
    tbc_jb_b3(jb, 0x4C, 0x89, 0xF7); /* mov rdi, r14 */
    tbc_jb_u8(jb, 0xBE);             /* mov esi, pc */
#endif
    tbc_jb_i32(jb, (int32_t)pc);
    tbc_jb_b2(jb, 0x48, 0xB8); /* movabs rax, &tbc_jit_helper_op */
    tbc_jb_u64(jb, (uint64_t)(uintptr_t)&tbc_jit_helper_op);
    tbc_jb_b2(jb, 0xFF, 0xD0); /* call rax */
    if (can_return) {
        tbc_jb_b3(jb, 0x83, 0xF8, 0x02); /* cmp eax, 2 */
        tbc_jb_jcc_patch(jb, 0x84, 3u, 0u);
    }
    tbc_jb_b2(jb, 0x85, 0xC0);          /* test eax, eax */
    tbc_jb_jcc_patch(jb, 0x88, 1u, 0u); /* js deopt */
    tbc_jb_jcc_patch(jb, 0x8F, 2u, 0u); /* jg exc */
    if (!can_return)
        tbc_emit_reload_pinned(jb);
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
        } else if (tbc_op_may_write_ri(qop) && qd < w->n_i32 && ri_defs[qd] < 65535u) {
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

    TbcJitBuf jb;
    memset(&jb, 0, sizeof(jb));
    jb.n_pin_i = (w->n_i32 < TBC_JIT_PIN_I32) ? (uint8_t)w->n_i32 : (uint8_t)TBC_JIT_PIN_I32;
    jb.n_pin_f = (w->n_f64 < TBC_JIT_PIN_F64) ? (uint8_t)w->n_f64 : (uint8_t)TBC_JIT_PIN_F64;

#if TBC_X64_MS_ABI
    /* Microsoft x64 ABI: rcx = TbcExecFrame *ef; rdi/rsi/xmm6..xmm15 callee-saved + 32B shadow space */
    tbc_jb_u8(&jb, 0x55);             /* push rbp */
    tbc_jb_b3(&jb, 0x48, 0x89, 0xE5); /* mov rbp, rsp */
    tbc_jb_u8(&jb, 0x53);             /* push rbx */
    tbc_jb_u8(&jb, 0x57);             /* push rdi */
    tbc_jb_u8(&jb, 0x56);             /* push rsi */
    tbc_jb_b2(&jb, 0x41, 0x54);       /* push r12 */
    tbc_jb_b2(&jb, 0x41, 0x55);       /* push r13 */
    tbc_jb_b2(&jb, 0x41, 0x56);       /* push r14 */
    tbc_jb_b2(&jb, 0x41, 0x57);       /* push r15 */
    tbc_jb_b3(&jb, 0x48, 0x81, 0xEC); /* sub rsp, 200 (16B-aligned: 32B home + 160B XMM save) */
    tbc_jb_i32(&jb, 200);
    for (uint8_t k = 4u; k < jb.n_pin_f; k++) {
        int32_t xoff = 32 + (int32_t)(k - 4u) * 16;
        if (k < 6u) {
            tbc_jb_b4(&jb, 0x0F, 0x29, (uint8_t)(0x84u | ((k + 2u) << 3)), 0x24);
        } else {
            tbc_jb_b5(&jb, 0x44, 0x0F, 0x29, (uint8_t)(0x84u | ((k - 6u) << 3)), 0x24);
        }
        tbc_jb_i32(&jb, xoff);
    }
    tbc_jb_b3(&jb, 0x49, 0x89, 0xCE); /* mov r14, rcx */
#else
    /* System V AMD64 ABI: rdi = TbcExecFrame *ef; 6 pushes + sub rsp, 8 => 16B aligned */
    tbc_jb_u8(&jb, 0x55);                   /* push rbp */
    tbc_jb_b3(&jb, 0x48, 0x89, 0xE5);       /* mov rbp, rsp */
    tbc_jb_u8(&jb, 0x53);                   /* push rbx */
    tbc_jb_b2(&jb, 0x41, 0x54);             /* push r12 */
    tbc_jb_b2(&jb, 0x41, 0x55);             /* push r13 */
    tbc_jb_b2(&jb, 0x41, 0x56);             /* push r14 */
    tbc_jb_b2(&jb, 0x41, 0x57);             /* push r15 */
    tbc_jb_b4(&jb, 0x48, 0x83, 0xEC, 0x08); /* sub rsp, 8 */
    tbc_jb_b3(&jb, 0x49, 0x89, 0xFE);       /* mov r14, rdi */
#endif
    tbc_jb_b3(&jb, 0x49, 0x8B, 0x9E); /* mov rbx, [r14 + ri] */
    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, ri));
    tbc_jb_b3(&jb, 0x4D, 0x8B, 0xA6); /* mov r12, [r14 + rf] */
    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rf));
    tbc_jb_b3(&jb, 0x4D, 0x8B, 0xAE); /* mov r13, [r14 + rs] */
    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rs));
    tbc_jb_b3(&jb, 0x4D, 0x8B, 0xBE); /* mov r15, [r14 + f64_pool] */
    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, f64_pool));

    /* Load hot entry parameters into pinned GPR / XMM registers */
    tbc_emit_reload_pinned(&jb);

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
            tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* mov rax, [r14 + iters_acc] */
            tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, iters_acc));
            tbc_jb_b3(&jb, 0x83, 0x00, 0x01);                /* add dword ptr [rax], 1 */
            tbc_jb_b3(&jb, 0xF6, 0x00, 0x3F);                /* test byte ptr [rax], 63 */
            uint32_t m_skip = tbc_jb_jcc32_begin(&jb, 0x85); /* jnz .skip */
            tbc_emit_spill_pinned(&jb);
#if TBC_X64_MS_ABI
            tbc_jb_b3(&jb, 0x4C, 0x89, 0xF1); /* mov rcx, r14 */
#else
            tbc_jb_b3(&jb, 0x4C, 0x89, 0xF7); /* mov rdi, r14 */
#endif
            tbc_jb_b2(&jb, 0x48, 0xB8); /* movabs rax, &tbc_jit_poll_interrupt */
            tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&tbc_jit_poll_interrupt);
            tbc_jb_b2(&jb, 0xFF, 0xD0); /* call rax */
            tbc_jb_b2(&jb, 0x85, 0xC0); /* test eax, eax */
            tbc_jb_jcc_patch(&jb, 0x85, 2u, 0u);
            tbc_emit_reload_pinned(&jb);
            tbc_jb_jcc32_end(&jb, m_skip);
            break;
        }

        case TBC_OP_DEOPT:
            tbc_jb_jmp_patch(&jb, 1u, 0u);
            break;

        case TBC_OP_JUMP:
            if (dst != next_pc)
                tbc_jb_jmp_patch(&jb, 0u, dst);
            break;

        case TBC_OP_BRANCH:
            if (dst < 4u) {
                tbc_jb_b3(&jb, 0x45, 0x85, (uint8_t)(0xC0u | ((uint8_t)dst << 3) | (uint8_t)dst));
            } else if (dst == 4u) {
                tbc_jb_b2(&jb, 0x85, 0xFF);
            } else {
                tbc_emit_load_ri_eax(&jb, dst);
                tbc_jb_b2(&jb, 0x85, 0xC0);
            }
            if (b == next_pc) {
                tbc_jb_jcc_patch(&jb, 0x85, 0u, a);
            } else if (a == next_pc) {
                tbc_jb_jcc_patch(&jb, 0x84, 0u, b);
            } else {
                tbc_jb_jcc_patch(&jb, 0x85, 0u, a);
                tbc_jb_jmp_patch(&jb, 0u, b);
            }
            break;

        case TBC_OP_RETURN:
            if (w->n_sroa == 0u && b == 0u) {
                if (dst == 0u && sub != TBC_TY_VOID) {
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E); /* mov rcx, [r14 + out_ret] */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, out_ret));
                    tbc_jb_b3(&jb, 0x48, 0x85, 0xC9); /* test rcx, rcx */
                    tbc_jb_jcc_patch(&jb, 0x84, 3u, 0u);
                    if (sub == TBC_TY_I32 || sub == TBC_TY_BOOL || sub == TBC_TY_CMP_FN) {
                        tbc_emit_load_ri_eax(&jb, a);
                        tbc_jb_b2(&jb, 0x89, 0x01); /* mov [rcx], eax */
                    } else if (sub == TBC_TY_F64) {
                        tbc_emit_load_rf_xmm0(&jb, a);
                        tbc_jb_b4(&jb, 0xF2, 0x0F, 0x11, 0x01); /* movsd [rcx], xmm0 */
                    } else if (sub == TBC_TY_SEQ) {
                        tbc_jb_b3(&jb, 0x49, 0x8B, 0x85);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x01);
                    } else if (sub == TBC_TY_STR) {
                        tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                        tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                        tbc_jb_b3(&jb, 0x48, 0x8B, 0x80);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x01);
                    } else {
                        tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                        tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                        tbc_jb_b3(&jb, 0x48, 0x8B, 0x90);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)a * (uint32_t)sizeof(JSValue)));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x11);
                        if (sizeof(JSValue) == 16u) {
                            tbc_jb_b3(&jb, 0x48, 0x8B, 0x90);
                            tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + 8u));
                            tbc_jb_b4(&jb, 0x48, 0x89, 0x51, 0x08);
                        }
                    }
                }
                tbc_jb_jmp_patch(&jb, 3u, 0u);
            } else {
                tbc_emit_helper_call(&jb, pc, true);
            }
            break;

        case TBC_OP_RETURN_AGG:
            tbc_emit_helper_call(&jb, pc, true);
            break;

        case TBC_OP_MOV_I32:
            if (dst != a) {
                tbc_emit_load_ri_eax(&jb, a);
                tbc_emit_store_ri_eax(&jb, dst);
            }
            break;

        case TBC_OP_MOV_F64:
            if (sub == 0u) {
                if (dst != a) {
                    tbc_emit_load_rf_xmm0(&jb, a);
                    tbc_emit_store_rf_xmm0(&jb, dst);
                }
            } else {
                tbc_emit_load_ri_eax(&jb, a);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2A, 0xC0);
                tbc_emit_store_rf_xmm0(&jb, dst);
            }
            break;

        case TBC_OP_MOV_PTR:
            if (dst != a) {
                if (sub == 0u) {
                    tbc_emit_load_rs_rcx(&jb, a);
                    tbc_jb_b3(&jb, 0x49, 0x89, 0x8D);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                } else if (sub == 1u) {
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                    tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                } else {
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)a * (uint32_t)sizeof(JSValue)));
                    tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * (uint32_t)sizeof(JSValue)));
                    if (sizeof(JSValue) == 16u) {
                        tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + 8u));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u + 8u));
                    }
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
            if (dst < 4u) {
                if (imm == 0) {
                    tbc_jb_b3(&jb, 0x45, 0x31,
                              (uint8_t)(0xC0u | ((uint8_t)dst << 3) | (uint8_t)dst));
                } else {
                    tbc_jb_b2(&jb, 0x41, (uint8_t)(0xB8u + (uint8_t)dst));
                    tbc_jb_i32(&jb, imm);
                }
            } else if (dst == 4u) {
                if (imm == 0) {
                    tbc_jb_b2(&jb, 0x31, 0xFF);
                } else {
                    tbc_jb_u8(&jb, 0xBF);
                    tbc_jb_i32(&jb, imm);
                }
            } else {
                tbc_jb_b2(&jb, 0xC7, 0x83);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 4u));
                tbc_jb_i32(&jb, imm);
            }
            break;
        }

        case TBC_OP_CONST_F64:
            tbc_jb_b5(&jb, 0xF2, 0x41, 0x0F, 0x10, 0x87);
            tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
            tbc_emit_store_rf_xmm0(&jb, dst);
            break;

        case TBC_OP_CONST_STR:
            if (a < img->n_strs) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b2(&jb, 0x48, 0xB8);
                tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&img->cstrs[a]);
                tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
            } else {
                tbc_jb_jmp_patch(&jb, 1u, 0u);
            }
            break;

        case TBC_OP_CONST_SPECIAL:
            if (sub == 2u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                tbc_jb_i32(&jb, 0);
            } else if (sub == 3u) {
                tbc_jb_b3(&jb, 0x49, 0xC7, 0x85);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                tbc_jb_i32(&jb, 0);
#if !defined(JS_NAN_BOXING)
            } else if (sub <= 1u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u));
                tbc_jb_i32(&jb, 0);
                tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u + 8u));
                tbc_jb_i32(&jb, (sub == 0u) ? JS_TAG_NULL : JS_TAG_UNDEFINED);
            } else if (sub == 4u || sub == 5u) {
                int32_t goff = (sub == 4u) ? (int32_t)offsetof(TbcRtRegistry, global_obj)
                                           : (int32_t)offsetof(TbcRtRegistry, global_var_obj);
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* mov rax, [r14 + ts] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, ts));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x80); /* mov rax, [rax + cur_rt] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, cur_rt));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x88); /* mov rcx, [rax + goff] */
                tbc_jb_i32(&jb, goff);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x90); /* mov rdx, [rax + goff + 8] */
                tbc_jb_i32(&jb, goff + 8);
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* mov rax, [r14 + rv] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                tbc_jb_b3(&jb, 0x48, 0x89, 0x88);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u));
                tbc_jb_b3(&jb, 0x48, 0x89, 0x90);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u + 8u));
#endif
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_TO_BOOL:
            if (sub == 0u) {
                tbc_emit_load_ri_ecx(&jb, a);
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b2(&jb, 0x85, 0xC9);
                tbc_jb_b3(&jb, 0x0F, 0x95, 0xC0);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 1u) {
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC9);       /* xorps xmm1, xmm1 */
                tbc_jb_b2(&jb, 0x31, 0xC0);             /* xor eax, eax */
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1); /* ucomisd xmm0, xmm1 */
                tbc_jb_b3(&jb, 0x0F, 0x95, 0xC0);       /* setne al (ZF=1 for +-0 and NaN) */
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 2u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x89);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                uint32_t m_sn = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b2(&jb, 0x83, 0xB9);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, len));
                tbc_jb_u8(&jb, 0x00);
                tbc_jb_b3(&jb, 0x0F, 0x95, 0xC0);
                tbc_jb_jcc8_end(&jb, m_sn);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 3u) {
                tbc_emit_load_rs_rcx(&jb, a);
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_b3(&jb, 0x0F, 0x95, 0xC0);
                tbc_emit_store_ri_eax(&jb, dst);
#if !defined(JS_NAN_BOXING)
            } else if (sub == 4u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b2(&jb, 0x83, 0xB9);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, tag)));
                tbc_jb_u8(&jb, (uint8_t)JS_TAG_OBJECT);
                tbc_jb_b3(&jb, 0x0F, 0x94, 0xC0);
                tbc_emit_store_ri_eax(&jb, dst);
#endif
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_F64_TO_I32:
            if (sub == 1u) {
                /* Exact non-negative int32 index guard */
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2C, 0xC0); /* cvttsd2si eax, xmm0 */
                tbc_jb_b2(&jb, 0x85, 0xC0);             /* test eax, eax */
                tbc_jb_jcc_patch(&jb, 0x88, 1u, 0u);    /* js deopt */
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x57, 0xC9); /* xorpd xmm1, xmm1 */
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2A, 0xC8); /* cvtsi2sd xmm1, eax */
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1); /* ucomisd xmm0, xmm1 */
                tbc_jb_jcc_patch(&jb, 0x8A, 1u, 0u);    /* jp deopt (NaN) */
                tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);    /* jne deopt */
                tbc_emit_store_ri_eax(&jb, dst);
            } else {
                /* ECMA-262 ToInt32 fastpath for |d| < 2^52 */
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_jb_b5(&jb, 0xF2, 0x48, 0x0F, 0x2C, 0xC0);   /* cvttsd2si rax, xmm0 */
                tbc_jb_b3(&jb, 0x48, 0x89, 0xC1);               /* mov rcx, rax */
                tbc_jb_b4(&jb, 0x48, 0xC1, 0xF9, 52u);          /* sar rcx, 52 */
                tbc_jb_b4(&jb, 0x48, 0x83, 0xC1, 0x01);         /* add rcx, 1 */
                tbc_jb_b4(&jb, 0x48, 0x83, 0xF9, 0x02);         /* cmp rcx, 2 */
                uint32_t m_slow = tbc_jb_jcc8_begin(&jb, 0x73); /* jae .slow */
                tbc_emit_store_ri_eax(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_slow);
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_UNARY_I32:
            if (sub == 0u) {
                tbc_emit_load_ri_ecx(&jb, a);
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b2(&jb, 0x85, 0xC9);
                tbc_jb_b3(&jb, 0x0F, 0x94, 0xC0);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 1u) {
                tbc_emit_load_ri_eax(&jb, a);
                tbc_jb_b2(&jb, 0xF7, 0xD0);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 3u) {
                tbc_emit_load_ri_eax(&jb, a);
                tbc_jb_b2(&jb, 0xF7, 0xD8); /* neg eax (wrapping) */
                tbc_emit_store_ri_eax(&jb, dst);
            } else {
                tbc_emit_load_ri_eax(&jb, a);
                tbc_jb_b2(&jb, 0x85, 0xC0);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_jb_b2(&jb, 0xF7, 0xD8);
                tbc_jb_jcc_patch(&jb, 0x80, 1u, 0u);
                tbc_emit_store_ri_eax(&jb, dst);
            }
            break;

        case TBC_OP_UNARY_F64:
            tbc_emit_load_rf_xmm0(&jb, a);
            tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x7E, 0xC0); /* movq rax, xmm0 */
            tbc_jb_b5(&jb, 0x48, 0x0F, 0xBA, 0xF8, 0x3F); /* btc rax, 63 */
            tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x6E, 0xC0); /* movq xmm0, rax */
            tbc_emit_store_rf_xmm0(&jb, dst);
            break;

        case TBC_OP_I32_WRAP:
            if ((sub == 0u || sub == 1u) && b < w->n_i32 && is_const_i32[b]) {
                tbc_emit_load_ri_eax(&jb, a);
                tbc_jb_u8(&jb, sub == 0u ? 0x05u : 0x2Du);
                tbc_jb_i32(&jb, const_i32_val[b]);
                tbc_emit_store_ri_eax(&jb, dst);
                break;
            }
            if (dst == a && dst < 4u && b < 4u) {
                if (sub == 0u) {
                    tbc_jb_b3(&jb, 0x45, 0x01, (uint8_t)(0xC0u | ((uint8_t)b << 3) | (uint8_t)dst));
                } else if (sub == 1u) {
                    tbc_jb_b3(&jb, 0x45, 0x29, (uint8_t)(0xC0u | ((uint8_t)b << 3) | (uint8_t)dst));
                } else {
                    tbc_jb_b4(&jb, 0x45, 0x0F, 0xAF,
                              (uint8_t)(0xC0u | ((uint8_t)dst << 3) | (uint8_t)b));
                }
                break;
            }
            tbc_emit_load_ri_eax(&jb, a);
            tbc_emit_load_ri_ecx(&jb, b);
            if (sub == 0u) {
                tbc_jb_b2(&jb, 0x01, 0xC8);
            } else if (sub == 1u) {
                tbc_jb_b2(&jb, 0x29, 0xC8);
            } else {
                tbc_jb_b3(&jb, 0x0F, 0xAF, 0xC1);
            }
            tbc_emit_store_ri_eax(&jb, dst);
            break;

        case TBC_OP_I32_OVF:
            if (sub == 0u || sub == 1u) {
                tbc_emit_load_ri_eax(&jb, a);
                if (b < w->n_i32 && is_const_i32[b]) {
                    tbc_jb_u8(&jb, sub == 0u ? 0x05u : 0x2Du);
                    tbc_jb_i32(&jb, const_i32_val[b]);
                } else {
                    tbc_emit_load_ri_ecx(&jb, b);
                    tbc_jb_b2(&jb, sub == 0u ? 0x01 : 0x29, 0xC8);
                }
                tbc_jb_jcc_patch(&jb, 0x80, 1u, 0u);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 2u) {
                tbc_emit_load_ri_eax(&jb, a);
                tbc_emit_load_ri_ecx(&jb, b);
                tbc_jb_b3(&jb, 0x0F, 0xAF, 0xC1);
                tbc_jb_jcc_patch(&jb, 0x80, 1u, 0u);
                tbc_jb_b2(&jb, 0x85, 0xC0);
                uint32_t m_nz = tbc_jb_jcc8_begin(&jb, 0x75); /* jnz .store */
                tbc_emit_load_ri_edx(&jb, a);
                tbc_jb_b2(&jb, 0x09, 0xCA); /* or edx, ecx */
                tbc_jb_jcc_patch(&jb, 0x88, 1u, 0u);
                tbc_jb_jcc8_end(&jb, m_nz);
                tbc_emit_store_ri_eax(&jb, dst);
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_BIT_OP:
            if (b < w->n_i32 && is_const_i32[b]) {
                int32_t kb = const_i32_val[b];
                uint8_t sh = (uint8_t)((uint32_t)kb & 31u);
                tbc_emit_load_ri_eax(&jb, a);
                if (sub == 0u) {
                    if (sh)
                        tbc_jb_b3(&jb, 0xC1, 0xE0, sh);
                    tbc_emit_store_ri_eax(&jb, dst);
                } else if (sub == 1u) {
                    if (sh)
                        tbc_jb_b3(&jb, 0xC1, 0xF8, sh);
                    tbc_emit_store_ri_eax(&jb, dst);
                } else if (sub == 2u) {
                    if (sh)
                        tbc_jb_b3(&jb, 0xC1, 0xE8, sh);
                    tbc_emit_store_ri_eax(&jb, dst);
                } else if (sub == 6u) {
                    if (sh)
                        tbc_jb_b3(&jb, 0xC1, 0xE8, sh);
                    else
                        tbc_jb_b2(&jb, 0x89, 0xC0);
                    tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                    tbc_jb_b5(&jb, 0xF2, 0x48, 0x0F, 0x2A, 0xC0);
                    tbc_emit_store_rf_xmm0(&jb, dst);
                } else {
                    tbc_jb_u8(&jb, (sub == 3u) ? 0x0Du : (sub == 4u) ? 0x25u : 0x35u);
                    tbc_jb_i32(&jb, kb);
                    tbc_emit_store_ri_eax(&jb, dst);
                }
                break;
            }
            if (dst == a && dst < 4u && b < 4u && (sub == 3u || sub == 4u || sub == 5u)) {
                uint8_t rop = (sub == 3u) ? 0x09 : (sub == 4u) ? 0x21 : 0x31;
                tbc_jb_b3(&jb, 0x45, rop, (uint8_t)(0xC0u | ((uint8_t)b << 3) | (uint8_t)dst));
                break;
            }
            tbc_emit_load_ri_eax(&jb, a);
            tbc_emit_load_ri_ecx(&jb, b);
            if (sub == 0u) {
                tbc_jb_b2(&jb, 0xD3, 0xE0);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 1u) {
                tbc_jb_b2(&jb, 0xD3, 0xF8);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 2u) {
                tbc_jb_b2(&jb, 0xD3, 0xE8);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 6u) {
                tbc_jb_b2(&jb, 0xD3, 0xE8);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b5(&jb, 0xF2, 0x48, 0x0F, 0x2A, 0xC0);
                tbc_emit_store_rf_xmm0(&jb, dst);
            } else {
                uint8_t alu_op = (sub == 3u) ? 0x09 : (sub == 4u) ? 0x21 : 0x31;
                tbc_jb_b2(&jb, alu_op, 0xC8);
                tbc_emit_store_ri_eax(&jb, dst);
            }
            break;

        case TBC_OP_F64_BIN:
            if (sub <= 3u) {
                static const uint8_t kSseOp[4] = {0x58, 0x5C, 0x59, 0x5E};
                if (dst == a && dst < 14u && b < 14u) {
                    uint8_t d_phys = (uint8_t)dst + 2u;
                    uint8_t b_phys = (uint8_t)b + 2u;
                    uint8_t rex =
                        (uint8_t)(((d_phys >= 8u) ? 0x44u : 0u) | ((b_phys >= 8u) ? 0x41u : 0u));
                    uint8_t modrm = (uint8_t)(0xC0u | ((d_phys & 7u) << 3) | (b_phys & 7u));
                    if (rex)
                        tbc_jb_b5(&jb, 0xF2, rex, 0x0F, kSseOp[sub], modrm);
                    else
                        tbc_jb_b4(&jb, 0xF2, 0x0F, kSseOp[sub], modrm);
                } else {
                    tbc_emit_load_rf_xmm0(&jb, a);
                    tbc_emit_load_rf_xmm1(&jb, b);
                    tbc_jb_b4(&jb, 0xF2, 0x0F, kSseOp[sub], 0xC1);
                    tbc_emit_store_rf_xmm0(&jb, dst);
                }
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_MATH:
            if (sub == TBC_MATH_CLZ32) {
                tbc_emit_load_ri_ecx(&jb, a);
                tbc_jb_u8(&jb, 0xB8);
                tbc_jb_i32(&jb, 32);        /* mov eax, 32 */
                tbc_jb_b2(&jb, 0x85, 0xC9); /* test ecx, ecx */
                uint32_t m_z = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b3(&jb, 0x0F, 0xBD, 0xC9); /* bsr ecx, ecx */
                tbc_jb_u8(&jb, 0xB8);
                tbc_jb_i32(&jb, 31);        /* mov eax, 31 */
                tbc_jb_b2(&jb, 0x29, 0xC8); /* sub eax, ecx */
                tbc_jb_jcc8_end(&jb, m_z);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == TBC_MATH_ABS) {
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x7E, 0xC0); /* movq rax, xmm0 */
                tbc_jb_b5(&jb, 0x48, 0x0F, 0xBA, 0xF0, 0x3F); /* btr rax, 63 */
                tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x6E, 0xC0); /* movq xmm0, rax */
                tbc_emit_store_rf_xmm0(&jb, dst);
            } else if (sub == TBC_MATH_FROUND) {
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC9);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x5A, 0xC8);
                tbc_jb_b4(&jb, 0xF3, 0x0F, 0x5A, 0xC1);
                tbc_emit_store_rf_xmm0(&jb, dst);
            } else if (sub == TBC_MATH_SQRT) {
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x51, 0xC0);
                tbc_emit_store_rf_xmm0(&jb, dst);
            } else if (sub == TBC_MATH_MIN || sub == TBC_MATH_MAX) {
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_emit_load_rf_xmm1(&jb, b);
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1);        /* ucomisd xmm0, xmm1 */
                uint32_t m_nan = tbc_jb_jcc8_begin(&jb, 0x7A); /* jp .is_nan */
                uint32_t m_neq = tbc_jb_jcc8_begin(&jb, 0x75); /* jne .do_minmax */
                tbc_jb_b4(&jb, 0x66, 0x0F, sub == TBC_MATH_MIN ? 0x56u : 0x54u,
                          0xC1); /* orpd/andpd xmm0, xmm1 */
                uint32_t m_eq_done = tbc_jb_jcc8_begin(&jb, 0xEB);
                tbc_jb_jcc8_end(&jb, m_nan);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x58, 0xC1); /* addsd xmm0, xmm1 (quiet NaN) */
                uint32_t m_nan_done = tbc_jb_jcc8_begin(&jb, 0xEB);
                tbc_jb_jcc8_end(&jb, m_neq);
                tbc_jb_b4(&jb, 0xF2, 0x0F, sub == TBC_MATH_MIN ? 0x5Du : 0x5Fu, 0xC1);
                tbc_jb_jcc8_end(&jb, m_eq_done);
                tbc_jb_jcc8_end(&jb, m_nan_done);
                tbc_emit_store_rf_xmm0(&jb, dst);
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_CMP_I32: {
            static const uint8_t kSetCc[6] = {0x94, 0x95, 0x9C, 0x9E, 0x9F, 0x9D};
            static const uint8_t kJccCc[6] = {0x84, 0x85, 0x8C, 0x8E, 0x8F, 0x8D};
            uint8_t sidx = (sub <= 5u) ? sub : 0u;
            tbc_emit_load_ri_eax(&jb, a);
            if (b < w->n_i32 && is_const_i32[b]) {
                tbc_jb_u8(&jb, 0x3Du);
                tbc_jb_i32(&jb, const_i32_val[b]);
            } else {
                tbc_emit_load_ri_edx(&jb, b);
                tbc_jb_b2(&jb, 0x39, 0xD0); /* cmp eax, edx */
            }
            tbc_jb_b3(&jb, 0x0F, kSetCc[sidx], 0xC1); /* setcc cl (preserves EFLAGS) */
            tbc_jb_b3(&jb, 0x0F, 0xB6, 0xC9);         /* movzx ecx, cl (preserves EFLAGS) */
            tbc_emit_store_ri_ecx(&jb, dst);          /* mov (preserves EFLAGS) */
            if (next_pc < w->code_len && !jmp_tgt[next_pc]) {
                uint64_t binst = w->code[next_pc];
                if (TBC_INST_OP(binst) == TBC_OP_BRANCH && TBC_INST_DST(binst) == dst) {
                    uint16_t br_a = TBC_INST_A(binst), br_b = TBC_INST_B(binst);
                    uint32_t after_br = next_pc + 1u;
                    pc_offs[next_pc] = jb.len;
                    if (br_b == after_br) {
                        tbc_jb_jcc_patch(&jb, kJccCc[sidx], 0u, br_a);
                    } else if (br_a == after_br) {
                        tbc_jb_jcc_patch(&jb, (uint8_t)(kJccCc[sidx] ^ 1u), 0u, br_b);
                    } else {
                        tbc_jb_jcc_patch(&jb, kJccCc[sidx], 0u, br_a);
                        tbc_jb_jmp_patch(&jb, 0u, br_b);
                    }
                    next_pc = after_br;
                }
            }
            break;
        }

        case TBC_OP_CMP_F64:
            tbc_jb_b2(&jb, 0x31, 0xC9);
            if (sub == 2u || sub == 3u) {
                tbc_emit_load_rf_xmm0(&jb, b);
                tbc_emit_load_rf_xmm1(&jb, a);
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1);
                tbc_jb_b3(&jb, 0x0F, (sub == 2u) ? 0x97 : 0x93, 0xC1);
            } else if (sub == 4u || sub == 5u) {
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_emit_load_rf_xmm1(&jb, b);
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1);
                tbc_jb_b3(&jb, 0x0F, (sub == 4u) ? 0x97 : 0x93, 0xC1);
            } else if (sub == 0u) {
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_emit_load_rf_xmm1(&jb, b);
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1);
                tbc_jb_b3(&jb, 0x0F, 0x94, 0xC1);
                tbc_jb_b3(&jb, 0x0F, 0x9B, 0xC0);
                tbc_jb_b2(&jb, 0x21, 0xC1);
            } else {
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_emit_load_rf_xmm0(&jb, a);
                tbc_emit_load_rf_xmm1(&jb, b);
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1);
                tbc_jb_b3(&jb, 0x0F, 0x95, 0xC1);
                tbc_jb_b3(&jb, 0x0F, 0x9A, 0xC0);
                tbc_jb_b2(&jb, 0x09, 0xC1);
            }
            tbc_emit_store_ri_ecx(&jb, dst);
            break;

        case TBC_OP_CMP_REF:
            if (sub == 6u || sub == 7u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x89);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_b3(&jb, 0x0F, sub == 6u ? 0x94 : 0x95, 0xC0);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 14u || sub == 15u) {
                tbc_emit_load_rs_rcx(&jb, a);
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_b3(&jb, 0x0F, sub == 14u ? 0x94 : 0x95, 0xC0);
                tbc_emit_store_ri_eax(&jb, dst);
#if !defined(JS_NAN_BOXING)
            } else if (sub == 16u || sub == 17u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                tbc_jb_b2(&jb, 0x8B, 0x91);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, tag)));
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_NULL);
                tbc_jb_b3(&jb, 0x0F, 0x94, 0xC0);
                tbc_jb_b2(&jb, 0x31, 0xC9);
                tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_UNDEFINED);
                tbc_jb_b3(&jb, 0x0F, 0x94, 0xC1);
                tbc_jb_b2(&jb, 0x09, 0xC8);
                if (sub == 17u)
                    tbc_jb_b3(&jb, 0x83, 0xF0, 0x01);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 10u || sub == 11u || sub == 20u || sub == 21u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b2(&jb, 0x83, 0xB9);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, tag)));
                uint8_t ctag = (sub <= 11u) ? (uint8_t)JS_TAG_NULL : (uint8_t)JS_TAG_UNDEFINED;
                uint8_t scc = (sub == 10u || sub == 20u) ? 0x94 : 0x95;
                tbc_jb_u8(&jb, ctag);
                tbc_jb_b3(&jb, 0x0F, scc, 0xC0);
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == 8u || sub == 9u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                tbc_jb_b2(&jb, 0x31, 0xC0);
                tbc_jb_b2(&jb, 0x83, 0xB9);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, tag)));
                tbc_jb_u8(&jb, (uint8_t)JS_TAG_OBJECT);
                uint32_t m_an = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, u)));
                tbc_jb_jcc8_end(&jb, m_an);
                tbc_jb_b2(&jb, 0x31, 0xD2);
                tbc_jb_b2(&jb, 0x83, 0xB9);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)b * 16u + (uint32_t)offsetof(JSValue, tag)));
                tbc_jb_u8(&jb, (uint8_t)JS_TAG_OBJECT);
                uint32_t m_bn = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x91);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)b * 16u + (uint32_t)offsetof(JSValue, u)));
                tbc_jb_jcc8_end(&jb, m_bn);
                tbc_jb_b2(&jb, 0x31, 0xC9);
                tbc_jb_b3(&jb, 0x48, 0x39, 0xD0);
                tbc_jb_b3(&jb, 0x0F, sub == 8u ? 0x94 : 0x95, 0xC1);
                tbc_emit_store_ri_ecx(&jb, dst);
#endif
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_GET_LEN:
            if (sub == 0u) {
                tbc_emit_load_rs_rcx(&jb, a);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_jb_b2(&jb, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_emit_store_ri_eax(&jb, dst);
            } else {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x89);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_jb_b2(&jb, 0x80, 0xB9);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, is_wide));
                tbc_jb_u8(&jb, 0xFFu);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_jb_b2(&jb, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, len));
                tbc_emit_store_ri_eax(&jb, dst);
            }
            break;

        case TBC_OP_SEQ_GET:
            if (sub == 0u) {
                tbc_emit_load_rs_rcx(&jb, a);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_emit_load_idx_edx(&jb, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                uint32_t m_oob = tbc_jb_jcc32_begin(&jb, 0x83); /* jae .helper */
                tbc_jb_b2(&jb, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, kind));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, raw_ptr));

                /* Int32Array(27) / Uint32Array(28) */
                tbc_jb_b3(&jb, 0x83, 0xE8, 27u);
                tbc_jb_b3(&jb, 0x83, 0xF8, 1u);
                uint32_t m1 = tbc_jb_jcc8_begin(&jb, 0x77);
                tbc_jb_b3(&jb, 0x8B, 0x04, 0x96);
                tbc_emit_store_ri_eax(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m1);

                /* Uint8Array(24) => eax == -3 */
                tbc_jb_b3(&jb, 0x83, 0xF8, 0xFD);
                uint32_t m2 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b4(&jb, 0x0F, 0xB6, 0x04, 0x16);
                tbc_emit_store_ri_eax(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m2);

                /* Uint16Array(26) => eax == -1 */
                tbc_jb_b3(&jb, 0x83, 0xF8, 0xFF);
                uint32_t m_u16 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b4(&jb, 0x0F, 0xB7, 0x04, 0x56);
                tbc_emit_store_ri_eax(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_u16);

                /* Int16Array(25) => eax == -2 */
                tbc_jb_b3(&jb, 0x83, 0xF8, 0xFE);
                uint32_t m_i16 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b4(&jb, 0x0F, 0xBF, 0x04, 0x56);
                tbc_emit_store_ri_eax(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_i16);

                /* Int8Array(23) => eax == -4 */
                tbc_jb_b3(&jb, 0x83, 0xF8, 0xFC);
                uint32_t m_i8 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b4(&jb, 0x0F, 0xBE, 0x04, 0x16);
                tbc_emit_store_ri_eax(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_i8);

#if !defined(JS_NAN_BOXING)
                /* FASTARRAY_RO(100=>73) / FASTARRAY_DIRECT(103=>76) with JS_TAG_INT */
                tbc_jb_b3(&jb, 0x83, 0xF8, 73u);
                uint32_t m_ro = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b3(&jb, 0x83, 0xF8, 76u);
                uint32_t m_sl = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_jcc8_end(&jb, m_ro);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, js_vals));
                tbc_jb_b4(&jb, 0x48, 0xC1, 0xE2, 0x04);
                tbc_jb_b4(&jb, 0x83, 0x7C, 0x16, (uint8_t)offsetof(JSValue, tag));
                tbc_jb_u8(&jb, (uint8_t)JS_TAG_INT);
                uint32_t m_ni = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x8B, 0x04, 0x16);
                tbc_emit_store_ri_eax(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_ni);
                tbc_jb_jcc8_end(&jb, m_sl);
#endif

                tbc_jb_jcc32_end(&jb, m_oob);
                tbc_emit_helper_call(&jb, pc, false);
            } else if (sub == 1u) {
                tbc_emit_load_rs_rcx(&jb, a);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_emit_load_idx_edx(&jb, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b2(&jb, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, kind));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, raw_ptr));

                /* Float64Array(33) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 33u);
                uint32_t m_f64 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b5(&jb, 0xF2, 0x0F, 0x10, 0x04, 0xD6);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_f64);

                /* Float32Array(32) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 32u);
                uint32_t m_f32 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b5(&jb, 0xF3, 0x0F, 0x5A, 0x04, 0x96);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_f32);

                /* Uint8Array(24) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 24u);
                uint32_t m_u8 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b4(&jb, 0x0F, 0xB6, 0x04, 0x16);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2A, 0xC0);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_u8);

                /* Int32Array(27) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 27u);
                uint32_t m_i32 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x8B, 0x04, 0x96);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2A, 0xC0);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_i32);

                /* Uint32Array(28) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 28u);
                uint32_t m_u32 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x8B, 0x04, 0x96);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b5(&jb, 0xF2, 0x48, 0x0F, 0x2A, 0xC0);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_u32);

                /* FASTARRAY_RW(101) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 101u);
                uint32_t m_rw = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, state));
                tbc_jb_b4(&jb, 0x80, 0x3C, 0x10, 0x00);
                uint32_t m_rw0 = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, vals));
                tbc_jb_b5(&jb, 0xF2, 0x0F, 0x10, 0x04, 0xD0);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_rw0);
                tbc_jb_jcc8_end(&jb, m_rw);

#if !defined(JS_NAN_BOXING)
                /* FASTARRAY_RO(100) / FASTARRAY_DIRECT(103) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 100u);
                uint32_t m_fro = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b3(&jb, 0x83, 0xF8, 103u);
                uint32_t m_fsl = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_jcc8_end(&jb, m_fro);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, js_vals));
                tbc_jb_b4(&jb, 0x48, 0xC1, 0xE2, 0x04);
                tbc_jb_b4(&jb, 0x8B, 0x44, 0x16, (uint8_t)offsetof(JSValue, tag));
                tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)JS_TAG_FLOAT64);
                uint32_t m_nf = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b5(&jb, 0xF2, 0x0F, 0x10, 0x04, 0x16);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_nf);
                tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)JS_TAG_INT);
                uint32_t m_nfi = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b5(&jb, 0xF2, 0x0F, 0x2A, 0x04, 0x16);
                tbc_emit_store_rf_xmm0(&jb, dst);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_nfi);
                tbc_jb_jcc8_end(&jb, m_fsl);
#endif

                tbc_emit_helper_call(&jb, pc, false);
#if !defined(JS_NAN_BOXING)
            } else if (sub == 2u || sub == 3u) {
                tbc_emit_load_rs_rcx(&jb, a);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_emit_load_idx_edx(&jb, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                uint32_t m_sl_oob = 0;
                if (sub == 3u)
                    m_sl_oob = tbc_jb_jcc32_begin(&jb, 0x83);
                else
                    tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b2(&jb, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, kind));
                tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)TLR_SEQ_FASTARRAY_RO);
                uint32_t m_ok1 = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)TLR_SEQ_FASTARRAY_DIRECT);
                uint32_t m_ok2 = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)TLR_SEQ_LOCAL_ARR);
                uint32_t m_sl_any = tbc_jb_jcc32_begin(&jb, 0x85);
                tbc_jb_jcc8_end(&jb, m_ok1);
                tbc_jb_jcc8_end(&jb, m_ok2);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, js_vals));
                tbc_jb_b4(&jb, 0x48, 0xC1, 0xE2, 0x04);
                tbc_jb_b4(&jb, 0x48, 0x8B, 0x44, 0x16);
                tbc_jb_u8(&jb, 0x08u);
                if (sub == 2u) {
                    tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)JS_TAG_OBJECT);
                    uint32_t m_obj = tbc_jb_jcc8_begin(&jb, 0x74);
                    tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)JS_TAG_NULL);
                    uint32_t m_nul = tbc_jb_jcc8_begin(&jb, 0x74);
                    tbc_jb_b3(&jb, 0x83, 0xF8, (uint8_t)JS_TAG_UNDEFINED);
                    tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                    tbc_jb_jcc8_end(&jb, m_nul);
                    tbc_jb_jcc8_end(&jb, m_obj);
                }
                tbc_jb_b4(&jb, 0x48, 0x8B, 0x0C, 0x16);
                tbc_jb_b3(&jb, 0x49, 0x8B, 0xB6);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                tbc_jb_b3(&jb, 0x48, 0x89, 0x8E);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u));
                tbc_jb_b3(&jb, 0x48, 0x89, 0x86);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u + 8u));
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                if (m_sl_oob)
                    tbc_jb_jcc32_end(&jb, m_sl_oob);
                tbc_jb_jcc32_end(&jb, m_sl_any);
                tbc_emit_helper_call(&jb, pc, false);
#endif
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_SEQ_SET:
            if (sub == 0u) {
                tbc_emit_load_rs_rcx(&jb, dst);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_emit_load_idx_edx(&jb, a, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, kind));

                /* Int32Array(27) / Uint32Array(28) */
                tbc_jb_b3(&jb, 0x83, 0xE8, 27u);
                tbc_jb_b3(&jb, 0x83, 0xF8, 1u);
                uint32_t ms1 = tbc_jb_jcc8_begin(&jb, 0x77);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_emit_load_ri_eax(&jb, b);
                tbc_jb_b3(&jb, 0x89, 0x04, 0x96);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms1);

                /* Uint8Array(24) => eax == -3 */
                tbc_jb_b3(&jb, 0x83, 0xF8, 0xFD);
                uint32_t ms2 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_emit_load_ri_eax(&jb, b);
                tbc_jb_b3(&jb, 0x88, 0x04, 0x16);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms2);

                /* Uint16Array(26 => -1) / Int16Array(25 => -2) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 0xFF);
                uint32_t ms_u16 = tbc_jb_jcc8_begin(&jb, 0x74);
                tbc_jb_b3(&jb, 0x83, 0xF8, 0xFE);
                uint32_t ms_n16 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_jcc8_end(&jb, ms_u16);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_emit_load_ri_eax(&jb, b);
                tbc_jb_b4(&jb, 0x66, 0x89, 0x04, 0x56);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms_n16);

                /* FASTARRAY_RW(101 => eax == 74) in-bounds overwrite or push (edx <= cur_len && edx < cap) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 74u);
                uint32_t ms_rw_i = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cap));
                uint32_t ms_rw_icap = tbc_jb_jcc8_begin(&jb, 0x73);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                uint32_t ms_rw_ilen = tbc_jb_jcc8_begin(&jb, 0x77);   /* ja slow */
                uint32_t ms_rw_inoinc = tbc_jb_jcc8_begin(&jb, 0x75); /* jne .no_inc */
                tbc_jb_b3(&jb, 0x8D, 0x42, 0x01);                     /* lea eax, [rdx + 1] */
                tbc_jb_b2(&jb, 0x89, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc8_end(&jb, ms_rw_inoinc);
                tbc_emit_load_ri_eax(&jb, b);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2A, 0xC0);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, vals));
                tbc_jb_b5(&jb, 0xF2, 0x0F, 0x11, 0x04, 0xD6);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, state));
                tbc_jb_b4(&jb, 0xC6, 0x04, 0x16, 0x02);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_min));
                uint32_t mi_dmin = tbc_jb_jcc8_begin(&jb, 0x73);
                tbc_jb_b2(&jb, 0x89, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_min));
                tbc_jb_jcc8_end(&jb, mi_dmin);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_max));
                uint32_t mi_dmax = tbc_jb_jcc8_begin(&jb, 0x76);
                tbc_jb_b2(&jb, 0x89, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_max));
                tbc_jb_jcc8_end(&jb, mi_dmax);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms_rw_ilen);
                tbc_jb_jcc8_end(&jb, ms_rw_icap);
                tbc_jb_jcc8_end(&jb, ms_rw_i);

#if !defined(JS_NAN_BOXING)
                /* FASTARRAY_DIRECT(103 => eax == 76) inline bitmap + undo-logged direct I32 store */
                tbc_jb_b3(&jb, 0x83, 0xF8, 76u);
                uint32_t ms_dir = tbc_jb_jcc32_begin(&jb, 0x85);
                tbc_jb_b2(&jb, 0x3B, 0x91); /* cmp edx, [rcx + init_len] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, init_len));
                uint32_t ms_dir_oob = tbc_jb_jcc32_begin(&jb, 0x83);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1); /* mov rsi, [rcx + js_vals] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, js_vals));
                tbc_jb_b2(&jb, 0x89, 0xD0);             /* mov eax, edx */
                tbc_jb_b4(&jb, 0x48, 0xC1, 0xE0, 0x04); /* shl rax, 4 */
                tbc_jb_b3(&jb, 0x48, 0x01, 0xC6);       /* add rsi, rax (&js_vals[u]) */
                tbc_jb_b4(&jb, 0x83, 0x7E, (uint8_t)offsetof(JSValue, tag), (uint8_t)JS_TAG_FIRST);
                uint32_t ms_dir_rc = tbc_jb_jcc32_begin(&jb, 0x83); /* jae slow (has refcount) */
                /* bt dword ptr [rcx + saved_bits], edx */
                tbc_jb_b3(&jb, 0x0F, 0xA3, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, saved_bits));
                uint32_t ms_dir_saved = tbc_jb_jcc8_begin(&jb, 0x72); /* jc .already_saved */
                /* Save old_val -> xmm0, obj_identity -> xmm1, check undo_top < TLR_UNDO_CAP */
                tbc_jb_b3(&jb, 0x0F, 0x10, 0x06);             /* movups xmm0, [rsi] */
                tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x6E, 0x89); /* movq xmm1, [rcx + obj_identity] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, obj_identity));
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* mov rax, [r14 + ts] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, ts));
                tbc_jb_b3(&jb, 0x48, 0x81, 0xB8); /* cmp qword ptr [rax + undo_top], TLR_UNDO_CAP */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                tbc_jb_i32(&jb, (int32_t)TLR_UNDO_CAP);
                uint32_t ms_dir_ucap = tbc_jb_jcc32_begin(&jb, 0x83); /* jae slow */
                /* Now safe to set saved_bits bit edx & push TlrUndoEntry */
                tbc_jb_b3(&jb, 0x0F, 0xAB, 0x91); /* bts dword ptr [rcx + saved_bits], edx */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, saved_bits));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x88); /* mov rcx, [rax + undo_top] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                tbc_jb_b3(&jb, 0x48, 0x83, 0x80); /* add qword ptr [rax + undo_top], 1 */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                tbc_jb_u8(&jb, 0x01);
                tbc_jb_b4(&jb, 0x48, 0x6B, 0xC9,
                          (uint8_t)sizeof(TlrUndoEntry)); /* imul rcx, rcx, sizeof(TlrUndoEntry) */
                tbc_jb_b3(&jb, 0x48, 0x01, 0xC8);         /* add rax, rcx */
                tbc_jb_b3(&jb, 0x48, 0x89, 0xB0);         /* mov [rax + undo_arena + slot], rsi */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, slot)));
                tbc_jb_b3(&jb, 0x0F, 0x11, 0x80); /* movups [rax + undo_arena + old_val], xmm0 */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, old_val)));
                tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x7E,
                          0x88); /* movq [rax + undo_arena + seq_ident], xmm1 */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, seq_ident)));
                tbc_jb_b2(&jb, 0x89, 0x90); /* mov [rax + undo_arena + idx], edx */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, idx)));
                tbc_jb_b2(&jb, 0xC6, 0x80); /* mov byte ptr [rax + undo_arena + owns_rc], 0 */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, owns_rc)));
                tbc_jb_u8(&jb, 0x00);
                tbc_jb_jcc8_end(&jb, ms_dir_saved);
                tbc_emit_load_ri_eax(&jb, b);     /* mov eax, ri[b] (zero-extends to rax) */
                tbc_jb_b3(&jb, 0x48, 0x89, 0x06); /* mov [rsi], rax */
                tbc_jb_b4(&jb, 0x48, 0xC7, 0x46, (uint8_t)offsetof(JSValue, tag));
                tbc_jb_i32(&jb, JS_TAG_INT);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc32_end(&jb, ms_dir_ucap);
                tbc_jb_jcc32_end(&jb, ms_dir_rc);
                tbc_jb_jcc32_end(&jb, ms_dir_oob);
                tbc_jb_jcc32_end(&jb, ms_dir);
#endif

                tbc_emit_helper_call(&jb, pc, false);
            } else if (sub == 1u) {
                tbc_emit_load_rs_rcx(&jb, dst);
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_jb_b2(&jb, 0x8B, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, kind));

                /* Float64Array(33) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 33u);
                uint32_t ms3 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_emit_load_idx_edx(&jb, a, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_emit_load_rf_xmm0(&jb, b);
                tbc_jb_b5(&jb, 0xF2, 0x0F, 0x11, 0x04, 0xD6);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms3);

                /* Float32Array(32) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 32u);
                uint32_t ms4 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_emit_load_idx_edx(&jb, a, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, raw_ptr));
                tbc_emit_load_rf_xmm0(&jb, b);
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC9);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x5A, 0xC8);
                tbc_jb_b5(&jb, 0xF3, 0x0F, 0x11, 0x0C, 0x96);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms4);

                /* FASTARRAY_RW(101) in-bounds overwrite or push (edx <= cur_len && edx < cap) */
                tbc_jb_b3(&jb, 0x83, 0xF8, 101u);
                uint32_t ms5 = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_emit_load_idx_edx(&jb, a, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cap));
                uint32_t ms5_cap = tbc_jb_jcc8_begin(&jb, 0x73);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                uint32_t ms5_oob = tbc_jb_jcc8_begin(&jb, 0x77);   /* ja slow */
                uint32_t ms5_noinc = tbc_jb_jcc8_begin(&jb, 0x75); /* jne .no_inc */
                tbc_jb_b3(&jb, 0x8D, 0x42, 0x01);                  /* lea eax, [rdx + 1] */
                tbc_jb_b2(&jb, 0x89, 0x81);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                tbc_jb_jcc8_end(&jb, ms5_noinc);
                tbc_emit_load_rf_xmm0(&jb, b);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, vals));
                tbc_jb_b5(&jb, 0xF2, 0x0F, 0x11, 0x04, 0xD6);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, state));
                tbc_jb_b4(&jb, 0xC6, 0x04, 0x16, 0x02);
                /* update dirty_min / dirty_max */
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_min));
                uint32_t m_dmin = tbc_jb_jcc8_begin(&jb, 0x73);
                tbc_jb_b2(&jb, 0x89, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_min));
                tbc_jb_jcc8_end(&jb, m_dmin);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_max));
                uint32_t m_dmax = tbc_jb_jcc8_begin(&jb, 0x76);
                tbc_jb_b2(&jb, 0x89, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_max));
                tbc_jb_jcc8_end(&jb, m_dmax);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms5_oob);
                tbc_jb_jcc8_end(&jb, ms5_cap);
                tbc_jb_jcc8_end(&jb, ms5);

#if !defined(JS_NAN_BOXING)
                /* FASTARRAY_DIRECT(103) inline bitmap + undo-logged canonical F64/I32 store */

                tbc_jb_b3(&jb, 0x83, 0xF8, 103u);
                uint32_t ms_fdir = tbc_jb_jcc32_begin(&jb, 0x85);
                tbc_emit_load_idx_edx(&jb, a, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91); /* cmp edx, [rcx + init_len] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, init_len));
                uint32_t ms_fdir_oob = tbc_jb_jcc32_begin(&jb, 0x83);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1); /* mov rsi, [rcx + js_vals] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, js_vals));
                tbc_jb_b2(&jb, 0x89, 0xD0);             /* mov eax, edx */
                tbc_jb_b4(&jb, 0x48, 0xC1, 0xE0, 0x04); /* shl rax, 4 */
                tbc_jb_b3(&jb, 0x48, 0x01, 0xC6);       /* add rsi, rax (&js_vals[u]) */
                tbc_jb_b4(&jb, 0x83, 0x7E, (uint8_t)offsetof(JSValue, tag), (uint8_t)JS_TAG_FIRST);
                uint32_t ms_fdir_rc = tbc_jb_jcc32_begin(&jb, 0x83); /* jae slow (has refcount) */
                /* bt dword ptr [rcx + saved_bits], edx */
                tbc_jb_b3(&jb, 0x0F, 0xA3, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, saved_bits));
                uint32_t ms_fdir_saved = tbc_jb_jcc8_begin(&jb, 0x72); /* jc .already_saved */
                /* Save old_val -> xmm0, obj_identity -> xmm1, check undo_top < TLR_UNDO_CAP */
                tbc_jb_b3(&jb, 0x0F, 0x10, 0x06);             /* movups xmm0, [rsi] */
                tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x6E, 0x89); /* movq xmm1, [rcx + obj_identity] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, obj_identity));
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* mov rax, [r14 + ts] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, ts));
                tbc_jb_b3(&jb, 0x48, 0x81, 0xB8); /* cmp qword ptr [rax + undo_top], TLR_UNDO_CAP */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                tbc_jb_i32(&jb, (int32_t)TLR_UNDO_CAP);
                uint32_t ms_fdir_ucap = tbc_jb_jcc32_begin(&jb, 0x83); /* jae slow */
                /* Now safe to set saved_bits bit edx & push TlrUndoEntry */
                tbc_jb_b3(&jb, 0x0F, 0xAB, 0x91); /* bts dword ptr [rcx + saved_bits], edx */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, saved_bits));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x88); /* mov rcx, [rax + undo_top] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                tbc_jb_b3(&jb, 0x48, 0x83, 0x80); /* add qword ptr [rax + undo_top], 1 */
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                tbc_jb_u8(&jb, 0x01);
                tbc_jb_b4(&jb, 0x48, 0x6B, 0xC9,
                          (uint8_t)sizeof(TlrUndoEntry)); /* imul rcx, rcx, sizeof(TlrUndoEntry) */
                tbc_jb_b3(&jb, 0x48, 0x01, 0xC8);         /* add rax, rcx */
                tbc_jb_b3(&jb, 0x48, 0x89, 0xB0);         /* mov [rax + undo_arena + slot], rsi */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, slot)));
                tbc_jb_b3(&jb, 0x0F, 0x11, 0x80); /* movups [rax + undo_arena + old_val], xmm0 */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, old_val)));
                tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x7E,
                          0x88); /* movq [rax + undo_arena + seq_ident], xmm1 */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, seq_ident)));
                tbc_jb_b2(&jb, 0x89, 0x90); /* mov [rax + undo_arena + idx], edx */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, idx)));
                tbc_jb_b2(&jb, 0xC6, 0x80); /* mov byte ptr [rax + undo_arena + owns_rc], 0 */
                tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                          offsetof(TlrUndoEntry, owns_rc)));
                tbc_jb_u8(&jb, 0x00);
                tbc_jb_jcc8_end(&jb, ms_fdir_saved);
                tbc_emit_load_rf_xmm0(&jb, b);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2C, 0xC0);            /* cvttsd2si eax, xmm0 */
                tbc_jb_b3(&jb, 0x0F, 0x57, 0xC9);                  /* xorps xmm1, xmm1 */
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x2A, 0xC8);            /* cvtsi2sd xmm1, eax */
                tbc_jb_b4(&jb, 0x66, 0x0F, 0x2E, 0xC1);            /* ucomisd xmm0, xmm1 */
                uint32_t ms_fd_nan = tbc_jb_jcc8_begin(&jb, 0x7A); /* jp .store_f64 */
                uint32_t ms_fd_ne = tbc_jb_jcc8_begin(&jb, 0x75);  /* jne .store_f64 */
                tbc_jb_b2(&jb, 0x85, 0xC0);                        /* test eax, eax */
                uint32_t ms_fd_nz = tbc_jb_jcc8_begin(&jb, 0x75);  /* jnz .store_i32 */
                tbc_jb_b5(&jb, 0x66, 0x48, 0x0F, 0x7E, 0xC1);      /* movq rcx, xmm0 */
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);                  /* test rcx, rcx */
                uint32_t ms_fd_mz = tbc_jb_jcc8_begin(&jb, 0x78);  /* js .store_f64 (-0.0) */
                tbc_jb_jcc8_end(&jb, ms_fd_nz);
                tbc_jb_b3(&jb, 0x48, 0x89, 0x06); /* mov [rsi], rax */
                tbc_jb_b4(&jb, 0x48, 0xC7, 0x46, (uint8_t)offsetof(JSValue, tag));
                tbc_jb_i32(&jb, JS_TAG_INT);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, ms_fd_nan);
                tbc_jb_jcc8_end(&jb, ms_fd_ne);
                tbc_jb_jcc8_end(&jb, ms_fd_mz);
                tbc_jb_b4(&jb, 0xF2, 0x0F, 0x11, 0x06); /* movsd [rsi], xmm0 */
                tbc_jb_b4(&jb, 0x48, 0xC7, 0x46, (uint8_t)offsetof(JSValue, tag));
                tbc_jb_i32(&jb, JS_TAG_FLOAT64);
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc32_end(&jb, ms_fdir_ucap);
                tbc_jb_jcc32_end(&jb, ms_fdir_rc);
                tbc_jb_jcc32_end(&jb, ms_fdir_oob);
                tbc_jb_jcc32_end(&jb, ms_fdir);
#endif

                tbc_emit_helper_call(&jb, pc, false);
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

        case TBC_OP_STR_OP:
            if (sub == TBC_STR_CHAR_CODE_I32 || sub == TBC_STR_CHAR_CODE_OOB_NEG1) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x89);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_jb_b2(&jb, 0x80, 0xB9);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, is_wide));
                tbc_jb_u8(&jb, 0x00);
                tbc_jb_jcc_patch(&jb, 0x8C, 1u, 0u); /* jl deopt (undef sentinel 0xFF) */
                tbc_emit_load_idx_edx(&jb, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, len));
                uint32_t m_oob = 0;
                if (sub == TBC_STR_CHAR_CODE_I32)
                    tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                else
                    m_oob = tbc_jb_jcc8_begin(&jb, 0x73);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, raw));
                tbc_jb_b2(&jb, 0x80, 0xB9);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, is_wide));
                tbc_jb_u8(&jb, 0x00);
                uint32_t m_wide = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b4(&jb, 0x0F, 0xB6, 0x04, 0x16); /* movzx eax, byte [rsi + rdx] */
                uint32_t m_done = tbc_jb_jcc8_begin(&jb, 0xEB);
                tbc_jb_jcc8_end(&jb, m_wide);
                tbc_jb_b4(&jb, 0x0F, 0xB7, 0x04, 0x56); /* movzx eax, word [rsi + rdx*2] */
                tbc_jb_jcc8_end(&jb, m_done);
                if (sub == TBC_STR_CHAR_CODE_OOB_NEG1) {
                    uint32_t m_store = tbc_jb_jcc8_begin(&jb, 0xEB);
                    tbc_jb_jcc8_end(&jb, m_oob);
                    tbc_jb_b5(&jb, 0xB8, 0xFF, 0xFF, 0xFF, 0xFF); /* mov eax, -1 */
                    tbc_jb_jcc8_end(&jb, m_store);
                }
                tbc_emit_store_ri_eax(&jb, dst);
            } else if (sub == TBC_STR_ELEM_AT && sizeof(TlrStrDesc) < 128u) {
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b3(&jb, 0x48, 0x8B, 0x89);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                tbc_jb_b3(&jb, 0x48, 0x85, 0xC9);
                tbc_jb_jcc_patch(&jb, 0x84, 1u, 0u);
                tbc_emit_load_idx_edx(&jb, b, w->n_i32, is_const_i32, const_i32_val);
                tbc_jb_b2(&jb, 0x3B, 0x91);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, len));
                tbc_jb_jcc_patch(&jb, 0x83, 1u, 0u);
                tbc_jb_b2(&jb, 0x80, 0xB9);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, is_wide));
                tbc_jb_u8(&jb, 0x00);
                uint32_t m_sw = tbc_jb_jcc8_begin(&jb, 0x75);
                tbc_jb_b3(&jb, 0x48, 0x8B, 0xB1);
                tbc_jb_i32(&jb, (int32_t)offsetof(TlrStrDesc, raw));
                tbc_jb_b4(&jb, 0x0F, 0xB6, 0x04, 0x16); /* movzx eax, byte [rsi + rdx] */
                tbc_jb_b3(&jb, 0x83, 0xF8, 127u);
                uint32_t m_na = tbc_jb_jcc8_begin(&jb, 0x77);
                tbc_jb_b4(&jb, 0x48, 0x6B, 0xC0, (uint8_t)sizeof(TlrStrDesc));
                tbc_jb_b2(&jb, 0x48, 0xB9);
                tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&__tlr_ascii_chars[0]);
                tbc_jb_b3(&jb, 0x48, 0x01, 0xC8);
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E);
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc8_end(&jb, m_sw);
                tbc_jb_jcc8_end(&jb, m_na);
                tbc_emit_helper_call(&jb, pc, false);
            } else {
                tbc_emit_helper_call(&jb, pc, false);
            }
            break;

#if !defined(JS_NAN_BOXING)
        case TBC_OP_GET_PROP:
            if ((sub == TBC_TY_F64 || sub == TBC_TY_I32 || sub == TBC_TY_BOOL ||
                 sub == TBC_TY_PLAIN_OBJ || sub == TBC_TY_BOXED || sub == TBC_TY_SEQ) &&
                b < img->n_atoms && pc + 1u < w->code_len) {
                uint16_t pic_idx = tbc_ext_u16(&w->code[pc + 1u], 0u);
                uint16_t seq_fl = tbc_ext_u16(&w->code[pc + 1u], 1u);
                if (pic_idx < w->n_pic &&
                    (sub != TBC_TY_SEQ ||
                     (seq_fl & ~(1u | TBC_PROP_MUST_EXIST | TBC_PROP_OWN_ONLY)) == 0u)) {
                    /* 1. Ensure fsp->prop_write_count == 0 (deferred new-prop writes bypass PIC) */
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, fsp));
                    tbc_jb_b2(&jb, 0x83, 0xB8); /* cmp dword ptr [rax + prop_write_count], 0 */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TlrFrameState, prop_write_count));
                    tbc_jb_u8(&jb, 0u);
                    uint32_t m_sl1 = tbc_jb_jcc32_begin(&jb, 0x85); /* jne .slow */

                    /* 2. Check ef->rv[a] is JS_TAG_OBJECT */
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                    tbc_jb_b2(&jb, 0x83, 0xB8);
                    tbc_jb_i32(&jb,
                               (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, tag)));
                    tbc_jb_u8(&jb, (uint8_t)JS_TAG_OBJECT);
                    tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u); /* jne deopt */
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x88);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, u)));

                    /* 3. Verify !(p[16] & 0x08) */
                    tbc_jb_b4(&jb, 0xF6, 0x41, 16u, 0x08u);
                    uint32_t m_sl2 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b4(&jb, 0x48, 0x8B, 0x51, (uint8_t)QJS_ABI_OFF_JSObject_shape);
                    tbc_jb_b2(&jb, 0x48, 0xBE);
                    tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&w->pics[pic_idx]);

                    /* 3b. Subclass-polymorphic TLR_PIC_OWN (1) & shape-guarded 1-hop TLR_PIC_PRIV_GETTER (3) */
                    uint32_t m_sl3 = 0, m_pg1 = 0, m_pg2 = 0, m_pg3 = 0, m_pg4 = 0, m_pg5 = 0,
                             m_pg6 = 0;
                    tbc_jb_b4(&jb, 0x80, 0x7E, (uint8_t)offsetof(TlrPropIC, kind),
                              (uint8_t)TLR_PIC_OWN);
                    if ((seq_fl & TBC_PROP_OWN_ONLY) != 0u) {
                        m_pg1 = tbc_jb_jcc32_begin(&jb, 0x85);
                    } else {
                        uint32_t m_is_own = tbc_jb_jcc8_begin(&jb, 0x74); /* je .own_ok */
                        tbc_jb_b3(&jb, 0x48, 0x3B, 0x16);                 /* cmp rdx, [rsi + 0] */
                        m_sl3 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0x80, 0x7E, (uint8_t)offsetof(TlrPropIC, kind),
                                  (uint8_t)TLR_PIC_PRIV_GETTER);
                        m_pg1 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0x80, 0x7E, (uint8_t)offsetof(TlrPropIC, getter_hops), 1u);
                        m_pg2 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x42,
                                  (uint8_t)QJS_ABI_OFF_JSShape_proto); /* rax = sh->proto */
                        tbc_jb_b3(&jb, 0x48, 0x85, 0xC0);
                        m_pg3 = tbc_jb_jcc32_begin(&jb, 0x84);
                        tbc_jb_b4(&jb, 0xF6, 0x40, 16u, 0x08u);
                        m_pg4 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x50, (uint8_t)QJS_ABI_OFF_JSObject_shape);
                        tbc_jb_b4(&jb, 0x48, 0x3B, 0x56,
                                  (uint8_t)offsetof(TlrPropIC, proto_shapes));
                        m_pg5 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x40, (uint8_t)QJS_ABI_OFF_JSObject_prop);
                        tbc_jb_b4(&jb, 0x0F, 0xB7, 0x56, (uint8_t)offsetof(TlrPropIC, proto_slot));
                        tbc_jb_b4(&jb, 0x48, 0xC1, 0xE2, 0x04);
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x04,
                                  0x10); /* rax = proto->prop[proto_slot].getter */
                        tbc_jb_b4(&jb, 0x48, 0x3B, 0x46, (uint8_t)offsetof(TlrPropIC, getter_ptr));
                        m_pg6 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x51,
                                  (uint8_t)QJS_ABI_OFF_JSObject_shape); /* reload rdx = p->shape */
                        tbc_jb_jcc8_end(&jb, m_is_own);
                    }

                    tbc_jb_b3(&jb, 0x8B, 0x46, (uint8_t)offsetof(TlrPropIC, slot));
                    tbc_jb_b3(&jb, 0x3B, 0x42, (uint8_t)QJS_ABI_OFF_JSShape_prop_count);
                    uint32_t m_sl4 = tbc_jb_jcc32_begin(&jb, 0x83);

                    /* 4. Verify sp->atom == pic->target_atom && normal data property */
                    tbc_jb_b3(&jb, 0x8B, 0x46,
                              (uint8_t)offsetof(TlrPropIC, target_atom)); /* eax = target_atom */
                    tbc_jb_b3(&jb, 0x8B, 0x76, (uint8_t)offsetof(TlrPropIC, slot)); /* esi = slot */
                    tbc_jb_b4(&jb, 0x48, 0xC1, 0xE6, 0x03); /* rsi = slot * 8 */
                    tbc_jb_b3(&jb, 0x48, 0x01, 0xD6);       /* rsi = rdx + slot * 8 */
                    tbc_jb_b3(&jb, 0x8B, 0x52, (uint8_t)QJS_ABI_OFF_JSShape_prop_hash_mask);
                    tbc_jb_b4(&jb, 0x48, 0x83, 0xC2, 0x01);
                    tbc_jb_b5(&jb, 0x48, 0x8D, 0x54, 0x96,
                              (uint8_t)QJS_ABI_OFF_JSShape_hash_table); /* rdx = sp */
                    tbc_jb_b2(&jb, 0x48, 0xBE);
                    tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&w->pics[pic_idx]);
                    tbc_jb_b3(&jb, 0x39, 0x42, 0x04); /* cmp [rdx + 4], eax */
                    uint32_t m_sl5 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b3(&jb, 0x8B, 0x46,
                              (uint8_t)offsetof(TlrPropIC, slot)); /* reload eax = slot */
                    tbc_jb_b2(&jb, 0xF7, 0x02); /* test dword ptr [rdx], 0xC0000000 */
                    tbc_jb_i32(&jb, (int32_t)0xC0000000u);
                    uint32_t m_sl6 = tbc_jb_jcc32_begin(&jb, 0x85);
                    goto x64_gp_load_ok;
                x64_gp_load_ok:;
                    /* sp normal flag already verified above */

                    /* 5. Load props[slot] & unbox */
                    tbc_jb_b4(&jb, 0x48, 0x8B, 0x49, (uint8_t)QJS_ABI_OFF_JSObject_prop);
                    tbc_jb_b4(&jb, 0x48, 0xC1, 0xE0, 0x04);
                    tbc_jb_b4(&jb, 0x8B, 0x54, 0x01, (uint8_t)offsetof(JSValue, tag));
                    uint32_t m_sl7 = 0;
                    if (sub == TBC_TY_F64) {
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_FLOAT64);
                        uint32_t m_chk_i = tbc_jb_jcc8_begin(&jb, 0x75);
                        tbc_jb_b5(&jb, 0xF2, 0x0F, 0x10, 0x04, 0x01);
                        tbc_emit_store_rf_xmm0(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                        tbc_jb_jcc8_end(&jb, m_chk_i);
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_INT);
                        tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                        tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                        tbc_jb_b5(&jb, 0xF2, 0x0F, 0x2A, 0x04, 0x01);
                        tbc_emit_store_rf_xmm0(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    } else if (sub == TBC_TY_I32) {
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_INT);
                        m_sl7 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b3(&jb, 0x8B, 0x04, 0x01);
                        tbc_emit_store_ri_eax(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    } else if (sub == TBC_TY_BOOL) {
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_BOOL);
                        tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                        tbc_jb_b3(&jb, 0x8B, 0x04, 0x01);
                        tbc_emit_store_ri_eax(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    } else if (sub == TBC_TY_SEQ) {
                        /* Fast inline bind for dense JS_CLASS_ARRAY (RO => roseq_arena, RW => fsp->seqs[0] FASTARRAY_DIRECT) */
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_OBJECT);
                        m_sl7 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x0C,
                                  0x01); /* mov rcx, [rcx + rax] (JSObject *arr_p) */
                        tbc_jb_b5(&jb, 0x66, 0x83, 0x79, (uint8_t)QJS_ABI_OFF_JSObject_class_id,
                                  (uint8_t)TLR_CLS_ARRAY);
                        uint32_t m_sq1 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b4(&jb, 0xF6, 0x41, 16u,
                                  0x10u); /* test byte [rcx + 16], 0x10 (fast_array) */
                        uint32_t m_sq2 = tbc_jb_jcc32_begin(&jb, 0x84);
                        tbc_jb_b3(
                            &jb, 0x8B, 0x51,
                            (uint8_t)
                                QJS_ABI_OFF_JSObject_u_array_count); /* mov edx, [rcx + count] */
                        /* Verify dense fast_array: props[0].tag == JS_TAG_INT && props[0].u.int32 == count */
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x71, (uint8_t)QJS_ABI_OFF_JSObject_prop);
                        tbc_jb_b4(&jb, 0x83, 0x7E, (uint8_t)offsetof(JSValue, tag),
                                  (uint8_t)JS_TAG_INT);
                        uint32_t m_sq3 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b2(&jb, 0x3B, 0x16); /* cmp edx, [rsi] */
                        uint32_t m_sq4 = tbc_jb_jcc32_begin(&jb, 0x85);
                        uint32_t m_sq5 = 0;
                        if (seq_fl & 1u) {
                            tbc_jb_b2(&jb, 0x81, 0xFA); /* cmp edx, 262144 */
                            tbc_jb_i32(&jb, 262144);
                            m_sq5 = tbc_jb_jcc32_begin(&jb, 0x87);
                            tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* mov rax, [r14 + ts] */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, ts));
                            tbc_jb_b3(&jb, 0x48, 0x8B, 0xB0); /* mov rsi, [rax + roseq_top] */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, roseq_top));
                            tbc_jb_b3(&jb, 0x48, 0x81, 0xFE);
                            tbc_jb_i32(&jb, TLR_ROSEQ_ARENA_CAP);
                            uint32_t m_sq_cap = tbc_jb_jcc32_begin(&jb, 0x83);
                            tbc_jb_b3(&jb, 0x48, 0x83, 0x80); /* add qword [rax + roseq_top], 1 */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, roseq_top));
                            tbc_jb_u8(&jb, 0x01);
                            tbc_jb_b3(&jb, 0x48, 0x69,
                                      0xF6); /* imul rsi, rsi, sizeof(TlrSeqDesc) */
                            tbc_jb_i32(&jb, (int32_t)sizeof(TlrSeqDesc));
                            tbc_jb_b3(&jb, 0x48, 0x01, 0xF0); /* add rax, rsi */
                            tbc_jb_b2(&jb, 0x48, 0x05);       /* add rax, offsetof(roseq_arena) */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, roseq_arena));
                            tbc_jb_b2(&jb, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, kind));
                            tbc_jb_i32(&jb, (int32_t)TLR_SEQ_FASTARRAY_RO);
                            tbc_jb_b4(&jb, 0x48, 0x8B, 0x71,
                                      (uint8_t)QJS_ABI_OFF_JSObject_u_array_u_values);
                            tbc_jb_b3(&jb, 0x48, 0x89, 0xB0);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, js_vals));
                            tbc_jb_b3(&jb, 0x48, 0x89, 0x88);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, obj));
                            tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)(offsetof(TlrSeqDesc, obj) + 8u));
                            tbc_jb_i32(&jb, JS_TAG_OBJECT);
                            tbc_jb_b3(&jb, 0x48, 0x89, 0x88);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, obj_identity));
                            tbc_jb_b2(&jb, 0x89, 0x90);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, init_len));
                            tbc_jb_b2(&jb, 0x89, 0x90);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                            tbc_jb_b2(&jb, 0x89, 0x90);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cap));
                            tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, ta_snap));
                            tbc_jb_i32(&jb, 0);
                            tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, jstage));
                            tbc_jb_i32(&jb, 0);
                            tbc_jb_b2(&jb, 0xC6, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, heap_backed));
                            tbc_jb_u8(&jb, 0);
                            tbc_jb_b3(&jb, 0x49, 0x89, 0x85); /* mov [r13 + dst*8], rax */
                            tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                            tbc_jb_jmp_patch(&jb, 0u, next_pc);
                            tbc_jb_jcc32_end(&jb, m_sq_cap);
                        } else {
                            /* RW FASTARRAY_DIRECT fast bind when cnt <= 256 and fsp->seq_count == 0 */
                            tbc_jb_b2(&jb, 0x81, 0xFA);
                            tbc_jb_i32(&jb, 256);
                            m_sq5 = tbc_jb_jcc32_begin(&jb, 0x87);
                            tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* mov rax, [r14 + fsp] */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, fsp));
                            tbc_jb_b2(&jb, 0x83, 0xB8); /* cmp dword [rax + seq_count], 0 */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrFrameState, seq_count));
                            tbc_jb_u8(&jb, 0);
                            uint32_t m_sq_nz = tbc_jb_jcc32_begin(&jb, 0x85);
                            tbc_jb_b2(&jb, 0xC7, 0x80); /* mov dword [rax + seq_count], 1 */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrFrameState, seq_count));
                            tbc_jb_i32(&jb, 1);
                            tbc_jb_b2(&jb, 0x48, 0x05); /* add rax, offsetof(TlrFrameState, seqs) */
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrFrameState, seqs));
                            tbc_jb_b2(&jb, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, kind));
                            tbc_jb_i32(&jb, (int32_t)TLR_SEQ_FASTARRAY_DIRECT);
                            tbc_jb_b4(&jb, 0x48, 0x8B, 0x71,
                                      (uint8_t)QJS_ABI_OFF_JSObject_u_array_u_values);
                            tbc_jb_b3(&jb, 0x48, 0x89, 0xB0);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, js_vals));
                            tbc_jb_b3(&jb, 0x48, 0x89, 0x88);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, obj));
                            tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)(offsetof(TlrSeqDesc, obj) + 8u));
                            tbc_jb_i32(&jb, JS_TAG_OBJECT);
                            tbc_jb_b3(&jb, 0x48, 0x89, 0x88);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, obj_identity));
                            tbc_jb_b2(&jb, 0x89, 0x90);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, init_len));
                            tbc_jb_b2(&jb, 0x89, 0x90);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cur_len));
                            tbc_jb_b2(&jb, 0x89, 0x90);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, cap));
                            tbc_jb_b2(&jb, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_min));
                            tbc_jb_i32(&jb, -1);
                            tbc_jb_b2(&jb, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, dirty_max));
                            tbc_jb_i32(&jb, 0);
                            tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, ta_snap));
                            tbc_jb_i32(&jb, 0);
                            tbc_jb_b3(&jb, 0x48, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, jstage));
                            tbc_jb_i32(&jb, 0);
                            tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0); /* xorps xmm0, xmm0 */
                            tbc_jb_b3(&jb, 0x0F, 0x11, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, saved_bits));
                            tbc_jb_b3(&jb, 0x0F, 0x11, 0x80);
                            tbc_jb_i32(&jb, (int32_t)(offsetof(TlrSeqDesc, saved_bits) + 16u));
                            tbc_jb_b2(&jb, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, direct_cap));
                            tbc_jb_i32(&jb, (int32_t)TLR_DIRECT_CAP_UNPROBED);
                            tbc_jb_b2(&jb, 0x89, 0x90);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, init_prop0_len));
                            tbc_jb_b3(&jb, 0x66, 0xC7, 0x80);
                            tbc_jb_i32(&jb, (int32_t)offsetof(TlrSeqDesc, heap_backed));
                            tbc_jb_b2(&jb, 0x00, 0x00);
                            tbc_jb_b3(&jb, 0x49, 0x89, 0x85); /* mov [r13 + dst*8], rax */
                            tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                            tbc_jb_jmp_patch(&jb, 0u, next_pc);
                            tbc_jb_jcc32_end(&jb, m_sq_nz);
                        }
                        tbc_jb_jcc32_end(&jb, m_sq5);
                        tbc_jb_jcc32_end(&jb, m_sq4);
                        tbc_jb_jcc32_end(&jb, m_sq3);
                        tbc_jb_jcc32_end(&jb, m_sq2);
                        tbc_jb_jcc32_end(&jb, m_sq1);
                    } else {
                        if (sub != TBC_TY_BOXED) {
                            tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_OBJECT);
                            uint32_t m_ok_o = tbc_jb_jcc8_begin(&jb, 0x74);
                            tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_NULL);
                            uint32_t m_ok_n = tbc_jb_jcc8_begin(&jb, 0x74);
                            tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_UNDEFINED);
                            tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                            tbc_jb_jcc8_end(&jb, m_ok_n);
                            tbc_jb_jcc8_end(&jb, m_ok_o);
                        }
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x34, 0x01);
                        tbc_jb_b5(&jb, 0x48, 0x8B, 0x54, 0x01, 0x08);
                        tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                        tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0xB0);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x90);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u + 8u));
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    }

                    tbc_jb_jcc32_end(&jb, m_sl1);
                    tbc_jb_jcc32_end(&jb, m_sl2);
                    if (m_sl3)
                        tbc_jb_jcc32_end(&jb, m_sl3);
                    if (m_pg1)
                        tbc_jb_jcc32_end(&jb, m_pg1);
                    if (m_pg2)
                        tbc_jb_jcc32_end(&jb, m_pg2);
                    if (m_pg3)
                        tbc_jb_jcc32_end(&jb, m_pg3);
                    if (m_pg4)
                        tbc_jb_jcc32_end(&jb, m_pg4);
                    if (m_pg5)
                        tbc_jb_jcc32_end(&jb, m_pg5);
                    if (m_pg6)
                        tbc_jb_jcc32_end(&jb, m_pg6);
                    tbc_jb_jcc32_end(&jb, m_sl4);
                    tbc_jb_jcc32_end(&jb, m_sl5);
                    tbc_jb_jcc32_end(&jb, m_sl6);
                    if (m_sl7 != 0u)
                        tbc_jb_jcc32_end(&jb, m_sl7);
                    tbc_emit_helper_call(&jb, pc, false);
                    break;
                }
            }
            tbc_emit_helper_call(&jb, pc, false);
            break;
#endif

        case TBC_OP_SROA_LOAD:
            if (a < w->n_sroa) {
                uint8_t vty = w->sroa_descs[a].val_ty;
                uint32_t voff = (uint32_t)a * (uint32_t)sizeof(TbcAnyVal);
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E); /* mov rcx, [r14 + sroa_st] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, sroa_st));
                tbc_jb_b2(&jb, 0x80, 0xB9); /* cmp byte ptr [rcx + a], 0 */
                tbc_jb_i32(&jb, (int32_t)(uint32_t)a);
                tbc_jb_u8(&jb, 0x00);
                uint32_t m_srl = tbc_jb_jcc32_begin(&jb, 0x84); /* jz .slow */
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x96);               /* mov rdx, [r14 + sroa_vals] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, sroa_vals));
                if (vty == TBC_TY_F64) {
                    tbc_jb_b4(&jb, 0xF2, 0x0F, 0x10, 0x82); /* movsd xmm0, [rdx + voff] */
                    tbc_jb_i32(&jb, (int32_t)voff);
                    tbc_emit_store_rf_xmm0(&jb, dst);
                } else if (vty == TBC_TY_I32 || vty == TBC_TY_BOOL || vty == TBC_TY_CMP_FN) {
                    tbc_jb_b2(&jb, 0x8B, 0x82); /* mov eax, [rdx + voff] */
                    tbc_jb_i32(&jb, (int32_t)voff);
                    tbc_emit_store_ri_eax(&jb, dst);
                } else if (vty == TBC_TY_STR) {
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x82); /* mov rax, [rdx + voff] */
                    tbc_jb_i32(&jb, (int32_t)voff);
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E); /* mov rcx, [r14 + rst] */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                    tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 8u));
                } else {
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x82); /* mov rax, [rdx + voff] */
                    tbc_jb_i32(&jb, (int32_t)voff);
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E); /* mov rcx, [r14 + rv] */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                    tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * (uint32_t)sizeof(JSValue)));
                    if (sizeof(JSValue) == 16u) {
                        tbc_jb_b3(&jb, 0x48, 0x8B, 0x82);
                        tbc_jb_i32(&jb, (int32_t)(voff + 8u));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x81);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u + 8u));
                    }
                }
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc32_end(&jb, m_srl);
            }
            tbc_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_SROA_STORE:
            if (dst < w->n_sroa) {
                uint8_t vty = w->sroa_descs[dst].val_ty;
                uint32_t voff = (uint32_t)dst * (uint32_t)sizeof(TbcAnyVal);
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E); /* mov rcx, [r14 + sroa_st] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, sroa_st));
                tbc_jb_b2(&jb, 0x80, 0xB9); /* cmp byte ptr [rcx + dst], 2 */
                tbc_jb_i32(&jb, (int32_t)(uint32_t)dst);
                tbc_jb_u8(&jb, 0x02);
                uint32_t m_srs = tbc_jb_jcc32_begin(&jb, 0x85); /* jne .slow */
                tbc_jb_b3(&jb, 0x49, 0x8B, 0x96);               /* mov rdx, [r14 + sroa_vals] */
                tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, sroa_vals));
                if (vty == TBC_TY_F64) {
                    tbc_emit_load_rf_xmm0(&jb, a);
                    tbc_jb_b4(&jb, 0xF2, 0x0F, 0x11, 0x82); /* movsd [rdx + voff], xmm0 */
                    tbc_jb_i32(&jb, (int32_t)voff);
                } else if (vty == TBC_TY_I32 || vty == TBC_TY_BOOL || vty == TBC_TY_CMP_FN) {
                    tbc_emit_load_ri_eax(&jb, a);
                    tbc_jb_b2(&jb, 0x89, 0x82); /* mov [rdx + voff], eax */
                    tbc_jb_i32(&jb, (int32_t)voff);
                } else if (vty == TBC_TY_STR) {
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E); /* mov rcx, [r14 + rst] */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rst));
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 8u));
                    tbc_jb_b3(&jb, 0x48, 0x89, 0x82);
                    tbc_jb_i32(&jb, (int32_t)voff);
                } else {
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x8E); /* mov rcx, [r14 + rv] */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)a * (uint32_t)sizeof(JSValue)));
                    tbc_jb_b3(&jb, 0x48, 0x89, 0x82);
                    tbc_jb_i32(&jb, (int32_t)voff);
                    if (sizeof(JSValue) == 16u) {
                        tbc_jb_b3(&jb, 0x48, 0x8B, 0x81);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + 8u));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x82);
                        tbc_jb_i32(&jb, (int32_t)(voff + 8u));
                    }
                }
                tbc_jb_jmp_patch(&jb, 0u, next_pc);
                tbc_jb_jcc32_end(&jb, m_srs);
            }
            tbc_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_SET_PROP:
#if !defined(JS_NAN_BOXING)
            if ((sub == TBC_TY_I32 || sub == TBC_TY_BOOL) && b < img->n_atoms &&
                !tbc_atom_is_unresolved_priv(img, b) && pc + 1u < w->code_len) {
                uint16_t pic_idx = tbc_ext_u16(&w->code[pc + 1u], 0u);
                if (pic_idx < w->n_pic) {
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, fsp));
                    tbc_jb_b4(&jb, 0x48, 0x0F, 0xBA, 0xA0);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TlrFrameState, prop_write_bloom));
                    tbc_jb_u8(&jb, (uint8_t)((uint32_t)img->atoms[b] & 63u));
                    uint32_t m_sp1 = tbc_jb_jcc32_begin(&jb, 0x82);
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                    tbc_jb_b2(&jb, 0x83, 0xB8);
                    tbc_jb_i32(&jb,
                               (int32_t)((uint32_t)dst * 16u + (uint32_t)offsetof(JSValue, tag)));
                    tbc_jb_u8(&jb, (uint8_t)JS_TAG_OBJECT);
                    tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x88);
                    tbc_jb_i32(&jb,
                               (int32_t)((uint32_t)dst * 16u + (uint32_t)offsetof(JSValue, u)));
                    tbc_jb_b4(&jb, 0xF6, 0x41, 16u, 0x08u);
                    uint32_t m_sp2 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b4(&jb, 0x48, 0x8B, 0x51, (uint8_t)QJS_ABI_OFF_JSObject_shape);
                    tbc_jb_b2(&jb, 0x48, 0xBE);
                    tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&w->pics[pic_idx]);
                    tbc_jb_b3(&jb, 0x48, 0x3B, 0x16);
                    uint32_t m_sp3 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b3(&jb, 0x8B, 0x46, (uint8_t)offsetof(TlrPropIC, slot));
                    tbc_jb_b3(&jb, 0x3B, 0x42, (uint8_t)QJS_ABI_OFF_JSShape_prop_count);
                    uint32_t m_sp4 = tbc_jb_jcc32_begin(&jb, 0x83);
                    tbc_jb_b3(&jb, 0x8B, 0x72, (uint8_t)QJS_ABI_OFF_JSShape_prop_hash_mask);
                    tbc_jb_b4(&jb, 0x48, 0x83, 0xC6, 0x01);
                    tbc_jb_b5(&jb, 0x48, 0x8D, 0x54, 0xB2, (uint8_t)QJS_ABI_OFF_JSShape_hash_table);
                    tbc_jb_b4(&jb, 0x81, 0x7C, 0xC2, 0x04);
                    tbc_jb_i32(&jb, (int32_t)img->atoms[b]);
                    uint32_t m_sp5 = tbc_jb_jcc32_begin(&jb, 0x85);
                    /* Verify normal writable data prop: (flags & 0xC8000000) == 0x08000000 */
                    tbc_jb_b3(&jb, 0x8B, 0x34, 0xC2);
                    tbc_jb_b2(&jb, 0x81, 0xE6);
                    tbc_jb_i32(&jb, (int32_t)0xC8000000u);
                    tbc_jb_b2(&jb, 0x81, 0xFE);
                    tbc_jb_i32(&jb, (int32_t)0x08000000u);
                    uint32_t m_sp6 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b4(&jb, 0x48, 0x8B, 0x71, (uint8_t)QJS_ABI_OFF_JSObject_prop);
                    tbc_jb_b4(&jb, 0x48, 0xC1, 0xE0, 0x04);
                    tbc_jb_b3(&jb, 0x48, 0x01, 0xC6); /* rsi = &props[slot] */
                    tbc_jb_b4(&jb, 0x83, 0x7E, (uint8_t)offsetof(JSValue, tag),
                              (uint8_t)JS_TAG_FIRST);
                    uint32_t m_sp7 = tbc_jb_jcc32_begin(&jb, 0x83);
                    /* 1-entry undo dedup or push */
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x86); /* rax = ef->ts */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, ts));
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x88); /* rcx = ts->undo_top */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x96); /* rdx = ef->fsp */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, fsp));
                    tbc_jb_b3(&jb, 0x48, 0x3B, 0x8A); /* cmp rcx, [rdx + saved_undo_top] */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TlrFrameState, saved_undo_top));
                    uint32_t m_sp_push = tbc_jb_jcc8_begin(&jb, 0x76); /* jbe .push */
                    tbc_jb_b4(&jb, 0x48, 0x8D, 0x51, 0xFF);            /* lea rdx, [rcx - 1] */
                    tbc_jb_b4(&jb, 0x48, 0x6B, 0xD2, (uint8_t)sizeof(TlrUndoEntry));
                    tbc_jb_b3(&jb, 0x48, 0x01, 0xC2);
                    tbc_jb_b3(&jb, 0x48, 0x39, 0xB2); /* cmp [rdx + undo_arena + slot], rsi */
                    tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                              offsetof(TlrUndoEntry, slot)));
                    uint32_t m_sp_wr = tbc_jb_jcc8_begin(&jb, 0x74); /* je .write_now */
                    tbc_jb_jcc8_end(&jb, m_sp_push);
                    tbc_jb_b3(&jb, 0x48, 0x81, 0xF9);
                    tbc_jb_i32(&jb, (int32_t)TLR_UNDO_CAP);
                    uint32_t m_sp8 = tbc_jb_jcc32_begin(&jb, 0x83);
                    tbc_jb_b3(&jb, 0x0F, 0x10, 0x06); /* movups xmm0, [rsi] */
                    tbc_jb_b3(&jb, 0x48, 0x83, 0x80); /* add qword [rax + undo_top], 1 */
                    tbc_jb_i32(&jb, (int32_t)offsetof(TlrThreadState, undo_top));
                    tbc_jb_u8(&jb, 0x01);
                    tbc_jb_b4(&jb, 0x48, 0x6B, 0xC9, (uint8_t)sizeof(TlrUndoEntry));
                    tbc_jb_b3(&jb, 0x48, 0x01, 0xC8);
                    tbc_jb_b3(&jb, 0x48, 0x89, 0xB0);
                    tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                              offsetof(TlrUndoEntry, slot)));
                    tbc_jb_b3(&jb, 0x0F, 0x11, 0x80);
                    tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                              offsetof(TlrUndoEntry, old_val)));
                    tbc_jb_b2(&jb, 0xC6, 0x80);
                    tbc_jb_i32(&jb, (int32_t)(offsetof(TlrThreadState, undo_arena) +
                                              offsetof(TlrUndoEntry, owns_rc)));
                    tbc_jb_u8(&jb, 0x00);
                    tbc_jb_jcc8_end(&jb, m_sp_wr);
                    tbc_emit_load_ri_eax(&jb, a);
                    if (sub == TBC_TY_BOOL) {
                        tbc_jb_b2(&jb, 0x85, 0xC0);
                        tbc_jb_b3(&jb, 0x0F, 0x95, 0xC0);
                        tbc_jb_b3(&jb, 0x0F, 0xB6, 0xC0);
                    }
                    tbc_jb_b3(&jb, 0x48, 0x89, 0x06);
                    tbc_jb_b4(&jb, 0x48, 0xC7, 0x46, (uint8_t)offsetof(JSValue, tag));
                    tbc_jb_i32(&jb, (sub == TBC_TY_BOOL) ? JS_TAG_BOOL : JS_TAG_INT);
                    tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    tbc_jb_jcc32_end(&jb, m_sp8);
                    tbc_jb_jcc32_end(&jb, m_sp7);
                    tbc_jb_jcc32_end(&jb, m_sp6);
                    tbc_jb_jcc32_end(&jb, m_sp5);
                    tbc_jb_jcc32_end(&jb, m_sp4);
                    tbc_jb_jcc32_end(&jb, m_sp3);
                    tbc_jb_jcc32_end(&jb, m_sp2);
                    tbc_jb_jcc32_end(&jb, m_sp1);
                }
            }
#endif
            tbc_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_DYN_PROP:
#if !defined(JS_NAN_BOXING)
            if (sub != 0u && pc + 1u < w->code_len &&
                (sub == TBC_TY_F64 || sub == TBC_TY_I32 || sub == TBC_TY_BOOL ||
                 sub == TBC_TY_PLAIN_OBJ || sub == TBC_TY_BOXED)) {
                uint16_t pic_idx = tbc_ext_u16(&w->code[pc + 1u], 0u);
                uint8_t key_ty = (uint8_t)(tbc_ext_u16(&w->code[pc + 1u], 1u) & 0xFFu);
                if (pic_idx < w->n_pic && (key_ty == TBC_TY_BOXED || key_ty == TBC_TY_PLAIN_OBJ)) {
                    /* 1. Verify fsp->prop_write_count == 0 */
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, fsp));
                    tbc_jb_b2(&jb, 0x83, 0xB8);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TlrFrameState, prop_write_count));
                    tbc_jb_u8(&jb, 0);
                    uint32_t m_dp1 = tbc_jb_jcc32_begin(&jb, 0x85);

                    /* 2. Verify rv[b].tag == JS_TAG_SYMBOL && rv[b].u.ptr == pic->proto_ptr */
                    tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                    tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                    tbc_jb_b2(&jb, 0x83, 0xB8);
                    tbc_jb_i32(&jb,
                               (int32_t)((uint32_t)b * 16u + (uint32_t)offsetof(JSValue, tag)));
                    tbc_jb_u8(&jb, (uint8_t)JS_TAG_SYMBOL);
                    uint32_t m_dp2 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x90); /* rdx = rv[b].u.ptr */
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)b * 16u + (uint32_t)offsetof(JSValue, u)));
                    tbc_jb_b2(&jb, 0x48, 0xBE);
                    tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&w->pics[pic_idx]);
                    tbc_jb_b4(&jb, 0x48, 0x3B, 0x56, (uint8_t)offsetof(TlrPropIC, proto_ptr));
                    uint32_t m_dp3 = tbc_jb_jcc32_begin(&jb, 0x85);

                    /* 3. Verify rv[a].tag == JS_TAG_OBJECT, !(p[16] & 0x08), p->shape == pic->shape, pic->kind == TLR_PIC_OWN */
                    tbc_jb_b2(&jb, 0x83, 0xB8);
                    tbc_jb_i32(&jb,
                               (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, tag)));
                    tbc_jb_u8(&jb, (uint8_t)JS_TAG_OBJECT);
                    uint32_t m_dp4 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b3(&jb, 0x48, 0x8B, 0x88); /* rcx = rv[a].u.ptr */
                    tbc_jb_i32(&jb, (int32_t)((uint32_t)a * 16u + (uint32_t)offsetof(JSValue, u)));
                    tbc_jb_b4(&jb, 0xF6, 0x41, 16u, 0x08u);
                    uint32_t m_dp5 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b4(&jb, 0x48, 0x8B, 0x51, (uint8_t)QJS_ABI_OFF_JSObject_shape);
                    tbc_jb_b4(&jb, 0x80, 0x7E, (uint8_t)offsetof(TlrPropIC, kind),
                              (uint8_t)TLR_PIC_OWN);
                    uint32_t m_dp7 = tbc_jb_jcc32_begin(&jb, 0x85);

                    /* 4. Verify slot < prop_count, sp->atom == pic->target_atom, normal data prop */
                    tbc_jb_b3(&jb, 0x8B, 0x46, (uint8_t)offsetof(TlrPropIC, slot));
                    tbc_jb_b3(&jb, 0x3B, 0x42, (uint8_t)QJS_ABI_OFF_JSShape_prop_count);
                    uint32_t m_dp8 = tbc_jb_jcc32_begin(&jb, 0x83);
                    tbc_jb_b3(&jb, 0x8B, 0x46, (uint8_t)offsetof(TlrPropIC, target_atom));
                    tbc_jb_b3(&jb, 0x8B, 0x76, (uint8_t)offsetof(TlrPropIC, slot));
                    tbc_jb_b4(&jb, 0x48, 0xC1, 0xE6, 0x03);
                    tbc_jb_b3(&jb, 0x48, 0x01, 0xD6);
                    tbc_jb_b3(&jb, 0x8B, 0x52, (uint8_t)QJS_ABI_OFF_JSShape_prop_hash_mask);
                    tbc_jb_b4(&jb, 0x48, 0x83, 0xC2, 0x01);
                    tbc_jb_b5(&jb, 0x48, 0x8D, 0x54, 0x96, (uint8_t)QJS_ABI_OFF_JSShape_hash_table);
                    tbc_jb_b3(&jb, 0x39, 0x42, 0x04);
                    uint32_t m_dp9 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b2(&jb, 0xF7, 0x02);
                    tbc_jb_i32(&jb, (int32_t)0xC0000000u);
                    uint32_t m_dp10 = tbc_jb_jcc32_begin(&jb, 0x85);
                    tbc_jb_b2(&jb, 0x48, 0xBE);
                    tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&w->pics[pic_idx]);
                    tbc_jb_b3(&jb, 0x8B, 0x46, (uint8_t)offsetof(TlrPropIC, slot));

                    /* 5. Load props[slot] & unbox */
                    tbc_jb_b4(&jb, 0x48, 0x8B, 0x49, (uint8_t)QJS_ABI_OFF_JSObject_prop);
                    tbc_jb_b4(&jb, 0x48, 0xC1, 0xE0, 0x04);
                    tbc_jb_b4(&jb, 0x8B, 0x54, 0x01, (uint8_t)offsetof(JSValue, tag));
                    uint32_t m_dp11 = 0;
                    if (sub == TBC_TY_F64) {
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_FLOAT64);
                        uint32_t m_ci = tbc_jb_jcc8_begin(&jb, 0x75);
                        tbc_jb_b5(&jb, 0xF2, 0x0F, 0x10, 0x04, 0x01);
                        tbc_emit_store_rf_xmm0(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                        tbc_jb_jcc8_end(&jb, m_ci);
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_INT);
                        tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                        tbc_jb_b3(&jb, 0x0F, 0x57, 0xC0);
                        tbc_jb_b5(&jb, 0xF2, 0x0F, 0x2A, 0x04, 0x01);
                        tbc_emit_store_rf_xmm0(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    } else if (sub == TBC_TY_I32) {
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_INT);
                        m_dp11 = tbc_jb_jcc32_begin(&jb, 0x85);
                        tbc_jb_b3(&jb, 0x8B, 0x04, 0x01);
                        tbc_emit_store_ri_eax(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    } else if (sub == TBC_TY_BOOL) {
                        tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_BOOL);
                        tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                        tbc_jb_b3(&jb, 0x8B, 0x04, 0x01);
                        tbc_emit_store_ri_eax(&jb, dst);
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    } else {
                        if (sub != TBC_TY_BOXED) {
                            tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_OBJECT);
                            uint32_t m_oo = tbc_jb_jcc8_begin(&jb, 0x74);
                            tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_NULL);
                            uint32_t m_on = tbc_jb_jcc8_begin(&jb, 0x74);
                            tbc_jb_b3(&jb, 0x83, 0xFA, (uint8_t)JS_TAG_UNDEFINED);
                            tbc_jb_jcc_patch(&jb, 0x85, 1u, 0u);
                            tbc_jb_jcc8_end(&jb, m_on);
                            tbc_jb_jcc8_end(&jb, m_oo);
                        }
                        tbc_jb_b4(&jb, 0x48, 0x8B, 0x34, 0x01);
                        tbc_jb_b5(&jb, 0x48, 0x8B, 0x54, 0x01, 0x08);
                        tbc_jb_b3(&jb, 0x49, 0x8B, 0x86);
                        tbc_jb_i32(&jb, (int32_t)offsetof(TbcExecFrame, rv));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0xB0);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u));
                        tbc_jb_b3(&jb, 0x48, 0x89, 0x90);
                        tbc_jb_i32(&jb, (int32_t)((uint32_t)dst * 16u + 8u));
                        tbc_jb_jmp_patch(&jb, 0u, next_pc);
                    }
                    if (m_dp11)
                        tbc_jb_jcc32_end(&jb, m_dp11);
                    tbc_jb_jcc32_end(&jb, m_dp10);
                    tbc_jb_jcc32_end(&jb, m_dp9);
                    tbc_jb_jcc32_end(&jb, m_dp8);
                    tbc_jb_jcc32_end(&jb, m_dp7);
                    tbc_jb_jcc32_end(&jb, m_dp5);
                    tbc_jb_jcc32_end(&jb, m_dp4);
                    tbc_jb_jcc32_end(&jb, m_dp3);
                    tbc_jb_jcc32_end(&jb, m_dp2);
                    tbc_jb_jcc32_end(&jb, m_dp1);
                }
            }
#endif
            tbc_emit_helper_call(&jb, pc, false);
            break;

        case TBC_OP_CALL_WORKER:
            tbc_emit_spill_pinned(&jb);
#if TBC_X64_MS_ABI
            tbc_jb_b3(&jb, 0x4C, 0x89, 0xF1);
            tbc_jb_u8(&jb, 0xBA);
#else
            tbc_jb_b3(&jb, 0x4C, 0x89, 0xF7);
            tbc_jb_u8(&jb, 0xBE);
#endif
            tbc_jb_i32(&jb, (int32_t)pc);
            tbc_jb_b2(&jb, 0x48, 0xB8);
            tbc_jb_u64(&jb, (uint64_t)(uintptr_t)&tbc_jit_call_worker_fast);
            tbc_jb_b2(&jb, 0xFF, 0xD0);
            tbc_jb_b2(&jb, 0x85, 0xC0);
            tbc_jb_jcc_patch(&jb, 0x88, 1u, 0u);
            tbc_jb_jcc_patch(&jb, 0x8F, 2u, 0u);
            tbc_emit_reload_pinned(&jb);
            break;

        default:
            tbc_emit_helper_call(&jb, pc, false);
            break;
        }

        pc = next_pc;
    }
    pc_offs[w->code_len] = jb.len;

    uint32_t off_ret_ok = jb.len;
    tbc_jb_b2(&jb, 0x31, 0xC0); /* xor eax, eax */
    uint32_t m_ret = tbc_jb_jcc8_begin(&jb, 0xEB);

    uint32_t off_exc = jb.len;
    tbc_jb_u8(&jb, 0xB8); /* mov eax, 1 */
    tbc_jb_i32(&jb, 1);
    uint32_t m_exc = tbc_jb_jcc8_begin(&jb, 0xEB);

    uint32_t off_deopt = jb.len;
    tbc_jb_u8(&jb, 0xB8); /* mov eax, -1 */
    tbc_jb_i32(&jb, -1);

    tbc_jb_jcc8_end(&jb, m_ret);
    tbc_jb_jcc8_end(&jb, m_exc);
#if TBC_X64_MS_ABI
    for (uint8_t k = 4u; k < jb.n_pin_f; k++) {
        int32_t xoff = 32 + (int32_t)(k - 4u) * 16;
        if (k < 6u) {
            tbc_jb_b4(&jb, 0x0F, 0x28, (uint8_t)(0x84u | ((k + 2u) << 3)), 0x24);
        } else {
            tbc_jb_b5(&jb, 0x44, 0x0F, 0x28, (uint8_t)(0x84u | ((k - 6u) << 3)), 0x24);
        }
        tbc_jb_i32(&jb, xoff);
    }
    tbc_jb_b3(&jb, 0x48, 0x81, 0xC4); /* add rsp, 200 */
    tbc_jb_i32(&jb, 200);
    tbc_jb_b2(&jb, 0x41, 0x5F); /* pop r15 */
    tbc_jb_b2(&jb, 0x41, 0x5E); /* pop r14 */
    tbc_jb_b2(&jb, 0x41, 0x5D); /* pop r13 */
    tbc_jb_b2(&jb, 0x41, 0x5C); /* pop r12 */
    tbc_jb_u8(&jb, 0x5E);       /* pop rsi */
    tbc_jb_u8(&jb, 0x5F);       /* pop rdi */
    tbc_jb_u8(&jb, 0x5B);       /* pop rbx */
    tbc_jb_u8(&jb, 0x5D);       /* pop rbp */
    tbc_jb_u8(&jb, 0xC3);       /* ret */
#else
    tbc_jb_b4(&jb, 0x48, 0x83, 0xC4, 0x08); /* add rsp, 8 */
    tbc_jb_b2(&jb, 0x41, 0x5F);             /* pop r15 */
    tbc_jb_b2(&jb, 0x41, 0x5E);             /* pop r14 */
    tbc_jb_b2(&jb, 0x41, 0x5D);             /* pop r13 */
    tbc_jb_b2(&jb, 0x41, 0x5C);             /* pop r12 */
    tbc_jb_u8(&jb, 0x5B);                   /* pop rbx */
    tbc_jb_u8(&jb, 0x5D);                   /* pop rbp */
    tbc_jb_u8(&jb, 0xC3);                   /* ret */
#endif

    free(jmp_tgt);
    free(ri_defs);
    free(entry_const_ok);
    free(is_const_i32);
    free(const_i32_val);

    if (jb.oom || jb.len == 0u) {
        free(jb.buf);
        free(jb.patches);
        free(pc_offs);
        return false;
    }

    for (uint32_t i = 0; i < jb.patch_cnt; i++) {
        const TbcJitPatch *p = &jb.patches[i];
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
        int32_t rel = (int32_t)dst_off - (int32_t)(p->code_pos + 4u);
        memcpy(jb.buf + p->code_pos, &rel, 4u);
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

#endif /* TBC_HAS_NATIVE_JIT && (__x86_64__ || _M_X64) */
