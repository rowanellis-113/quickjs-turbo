/*
 * Talaria TBC v1 WebAssembly 1.0 Dynamic Tier-B Bytecode Compiler
 *
 * Lowers hot TBC v1 64-bit register workers directly into zero-import-overhead
 * WebAssembly 1.0 binary modules at runtime via QJS_WasmJitBindHost:
 *   (import "e" "m" (memory 0))
 *   (import "e" "t" (table 0 funcref))
 *   (func (export "f") (param $ef i32) (result i32))
 *
 * Preserves 0 non-WASI imports on the main qjs.wasm binary; activates
 * dynamically when a WebAssembly host binds QJS_WasmJitBindHost, and falls
 * back seamlessly to Tier-A computed-goto execution on standalone WASI CLIs.
 */

#if TBC_HAS_NATIVE_JIT && defined(TBC_WASM32_DYNAMIC_JIT)

#define TBC_WJIT_MAX_PIN_I32 16u
#define TBC_WJIT_MAX_PIN_F64 16u

typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    bool oom;
} TbcWasmBuf;

static inline void tbc_wb_init(TbcWasmBuf *b, uint32_t init_cap)
{
    b->cap = init_cap ? init_cap : 1024u;
    b->data = (uint8_t *)malloc(b->cap);
    b->len = 0u;
    b->oom = (b->data == NULL);
}

static inline void tbc_wb_free(TbcWasmBuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0u;
    b->cap = 0u;
}

static inline bool tbc_wb_reserve(TbcWasmBuf *b, uint32_t extra)
{
    if (TLR_UNLIKELY(b->oom))
        return false;
    if (TLR_LIKELY(b->len + extra <= b->cap))
        return true;
    uint32_t ncap = b->cap ? b->cap : 1024u;
    while (ncap < b->len + extra) {
        if (ncap > (1u << 24)) {
            b->oom = true;
            return false;
        }
        ncap <<= 1;
    }
    uint8_t *nd = (uint8_t *)realloc(b->data, ncap);
    if (!nd) {
        b->oom = true;
        return false;
    }
    b->data = nd;
    b->cap = ncap;
    return true;
}

static inline void tbc_wb_u8(TbcWasmBuf *b, uint8_t v)
{
    if (tbc_wb_reserve(b, 1u))
        b->data[b->len++] = v;
}

static inline void tbc_wb_bytes(TbcWasmBuf *b, const void *src, uint32_t n)
{
    if (n > 0u && tbc_wb_reserve(b, n)) {
        memcpy(b->data + b->len, src, n);
        b->len += n;
    }
}

static inline void tbc_wb_uleb(TbcWasmBuf *b, uint32_t v)
{
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v != 0u)
            byte |= 0x80u;
        tbc_wb_u8(b, byte);
    } while (v != 0u);
}

static inline void tbc_wb_sleb32(TbcWasmBuf *b, int32_t v)
{
    bool more = true;
    while (more) {
        uint8_t byte = (uint8_t)((uint32_t)v & 0x7Fu);
        v >>= 7;
        if ((v == 0 && (byte & 0x40u) == 0u) || (v == -1 && (byte & 0x40u) != 0u))
            more = false;
        else
            byte |= 0x80u;
        tbc_wb_u8(b, byte);
    }
}

static inline void tbc_wb_f64_const(TbcWasmBuf *b, double d)
{
    tbc_wb_u8(b, 0x44u);
    tbc_wb_bytes(b, &d, 8u);
}

static inline void tbc_wb_i32_const(TbcWasmBuf *b, int32_t v)
{
    tbc_wb_u8(b, 0x41u);
    tbc_wb_sleb32(b, v);
}

static inline void tbc_wb_local_get(TbcWasmBuf *b, uint32_t idx)
{
    tbc_wb_u8(b, 0x20u);
    tbc_wb_uleb(b, idx);
}

static inline void tbc_wb_local_set(TbcWasmBuf *b, uint32_t idx)
{
    tbc_wb_u8(b, 0x21u);
    tbc_wb_uleb(b, idx);
}

static inline void tbc_wb_local_tee(TbcWasmBuf *b, uint32_t idx)
{
    tbc_wb_u8(b, 0x22u);
    tbc_wb_uleb(b, idx);
}

static inline void tbc_wb_mem_op(TbcWasmBuf *b, uint8_t op, uint32_t align_log2, uint32_t offset)
{
    tbc_wb_u8(b, op);
    tbc_wb_uleb(b, align_log2);
    tbc_wb_uleb(b, offset);
}

static inline void tbc_wb_section(TbcWasmBuf *out, uint8_t sec_id, const TbcWasmBuf *payload)
{
    tbc_wb_u8(out, sec_id);
    tbc_wb_uleb(out, payload->len);
    tbc_wb_bytes(out, payload->data, payload->len);
}

/* Fixed local indices in emitted worker `(param $ef i32) (result i32)` */
enum {
    L_EF = 0u,
    L_BB = 1u,
    L_RI_BASE = 2u,
    L_RF_BASE = 3u,
    L_RS_BASE = 4u,
    L_RST_BASE = 5u,
    L_ITERS_PTR = 6u,
    L_F64_POOL = 7u,
    L_TI0 = 8u,
    L_TI1 = 9u,
    L_TL0 = 10u,
    L_TL1 = 11u,
    L_TF0 = 12u,
    L_TF1 = 13u,
    L_PIN_BASE = 14u
};

typedef struct {
    uint32_t n_pin_i32;
    uint32_t n_pin_f64;
    uint32_t n_bbs;
    uint32_t fn_poll_idx;
    uint32_t fn_helper_idx;
    uint32_t fn_call_fast_idx;
} TbcWasmEmitCtx;

static inline void tbc_wjit_get_ri(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint16_t reg)
{
    if (reg < ec->n_pin_i32) {
        tbc_wb_local_get(b, L_PIN_BASE + reg);
    } else {
        tbc_wb_local_get(b, L_RI_BASE);
        tbc_wb_mem_op(b, 0x28u, 2u, (uint32_t)reg * 4u); /* i32.load */
    }
}

static inline void tbc_wjit_prep_set_ri(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint16_t reg)
{
    if (reg >= ec->n_pin_i32)
        tbc_wb_local_get(b, L_RI_BASE);
}

static inline void tbc_wjit_finish_set_ri(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint16_t reg)
{
    if (reg < ec->n_pin_i32)
        tbc_wb_local_set(b, L_PIN_BASE + reg);
    else
        tbc_wb_mem_op(b, 0x36u, 2u, (uint32_t)reg * 4u); /* i32.store */
}

static inline void tbc_wjit_get_rf(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint16_t reg)
{
    if (reg < ec->n_pin_f64) {
        tbc_wb_local_get(b, L_PIN_BASE + ec->n_pin_i32 + reg);
    } else {
        tbc_wb_local_get(b, L_RF_BASE);
        tbc_wb_mem_op(b, 0x2bu, 2u, (uint32_t)reg * 8u); /* f64.load */
    }
}

static inline void tbc_wjit_prep_set_rf(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint16_t reg)
{
    if (reg >= ec->n_pin_f64)
        tbc_wb_local_get(b, L_RF_BASE);
}

static inline void tbc_wjit_finish_set_rf(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint16_t reg)
{
    if (reg < ec->n_pin_f64)
        tbc_wb_local_set(b, L_PIN_BASE + ec->n_pin_i32 + reg);
    else
        tbc_wb_mem_op(b, 0x39u, 2u, (uint32_t)reg * 8u); /* f64.store */
}

static void tbc_wjit_flush_pins(TbcWasmBuf *b, const TbcWasmEmitCtx *ec)
{
    for (uint32_t i = 0u; i < ec->n_pin_i32; i++) {
        tbc_wb_local_get(b, L_RI_BASE);
        tbc_wb_local_get(b, L_PIN_BASE + i);
        tbc_wb_mem_op(b, 0x36u, 2u, i * 4u);
    }
    for (uint32_t i = 0u; i < ec->n_pin_f64; i++) {
        tbc_wb_local_get(b, L_RF_BASE);
        tbc_wb_local_get(b, L_PIN_BASE + ec->n_pin_i32 + i);
        tbc_wb_mem_op(b, 0x39u, 2u, i * 8u);
    }
}

static void tbc_wjit_reload_pins(TbcWasmBuf *b, const TbcWasmEmitCtx *ec)
{
    for (uint32_t i = 0u; i < ec->n_pin_i32; i++) {
        tbc_wb_local_get(b, L_RI_BASE);
        tbc_wb_mem_op(b, 0x28u, 2u, i * 4u);
        tbc_wb_local_set(b, L_PIN_BASE + i);
    }
    for (uint32_t i = 0u; i < ec->n_pin_f64; i++) {
        tbc_wb_local_get(b, L_RF_BASE);
        tbc_wb_mem_op(b, 0x2bu, 2u, i * 8u);
        tbc_wb_local_set(b, L_PIN_BASE + ec->n_pin_i32 + i);
    }
}

/* Emit branch from inside BB `cur_bb` (wrapped in `$self_k` loop) at extra block nesting `extra_d` to target `tgt_bb` */
static inline void tbc_wjit_emit_jump_bb(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint32_t cur_bb,
                                         uint32_t tgt_bb, uint32_t extra_d)
{
    if (tgt_bb == cur_bb) {
        tbc_wb_u8(b, 0x0cu); /* br $self_k */
        tbc_wb_uleb(b, extra_d);
    } else if (tgt_bb > cur_bb) {
        tbc_wb_u8(b, 0x0cu); /* br $b_{tgt_bb} */
        tbc_wb_uleb(b, extra_d + (tgt_bb - cur_bb));
    } else {
        tbc_wb_i32_const(b, (int32_t)tgt_bb);
        tbc_wb_local_set(b, L_BB);
        tbc_wb_u8(b, 0x0cu); /* br $dispatch */
        tbc_wb_uleb(b, extra_d + (ec->n_bbs - cur_bb));
    }
}

static void tbc_wjit_emit_helper_call(TbcWasmBuf *b, const TbcWasmEmitCtx *ec, uint32_t pc,
                                      uint32_t fn_table_idx, bool reload_after)
{
    tbc_wjit_flush_pins(b, ec);
    tbc_wb_local_get(b, L_EF);
    tbc_wb_i32_const(b, (int32_t)pc);
    tbc_wb_i32_const(b, (int32_t)fn_table_idx);
    tbc_wb_u8(b, 0x11u); /* call_indirect (type 1: (i32, i32) -> i32), table 0 */
    tbc_wb_uleb(b, 1u);
    tbc_wb_u8(b, 0x00u);
    /* rc == 0 => continue; rc == 2 => return 0 (RETURN completed); else return rc (1=exc, -1=deopt) */
    tbc_wb_local_tee(b, L_TI0);
    tbc_wb_u8(b, 0x04u);
    tbc_wb_u8(b, 0x40u); /* if (rc != 0) */
    tbc_wb_i32_const(b, 0);
    tbc_wb_local_get(b, L_TI0);
    tbc_wb_local_get(b, L_TI0);
    tbc_wb_i32_const(b, 2);
    tbc_wb_u8(b, 0x46u); /* i32.eq */
    tbc_wb_u8(b, 0x1bu); /* select (rc==2 ? 0 : rc) */
    tbc_wb_u8(b, 0x0fu); /* return */
    tbc_wb_u8(b, 0x0bu); /* end if */
    if (reload_after)
        tbc_wjit_reload_pins(b, ec);
}

static bool tbc_compile_worker_native(TbcImage *img, TbcWorker *w)
{
    (void)img;
    if (!w)
        return false;
    if (w->jit_fn != NULL)
        return true;
    if (w->jit_attempted)
        return false;
    w->jit_attempted = true;
    if (!tbc_native_jit_ready() || w->code_len == 0u || w->code_len > 16384u)
        return false;

    const uint64_t *code = w->code;
    uint32_t n = w->code_len;
    int32_t *pc_to_bb = (int32_t *)malloc((size_t)(n + 1u) * sizeof(int32_t));
    uint8_t *is_leader = (uint8_t *)calloc((size_t)(n + 1u), 1u);
    if (!pc_to_bb || !is_leader) {
        free(pc_to_bb);
        free(is_leader);
        return false;
    }

    is_leader[0] = 1u;
    for (uint32_t pc = 0u; pc < n;) {
        uint64_t inst = code[pc];
        uint8_t op = TBC_INST_OP(inst);
        uint32_t step = 1u + tbc_inst_ext_words(inst);
        if (pc + step > n) {
            free(pc_to_bb);
            free(is_leader);
            return false;
        }
        if (op == TBC_OP_JUMP) {
            uint16_t tgt = TBC_INST_DST(inst);
            if (tgt >= n) {
                free(pc_to_bb);
                free(is_leader);
                return false;
            }
            is_leader[tgt] = 1u;
            is_leader[pc + step] = 1u;
        } else if (op == TBC_OP_BRANCH) {
            uint16_t ta = TBC_INST_A(inst);
            uint16_t tb = TBC_INST_B(inst);
            if (ta >= n || tb >= n) {
                free(pc_to_bb);
                free(is_leader);
                return false;
            }
            is_leader[ta] = 1u;
            is_leader[tb] = 1u;
            is_leader[pc + step] = 1u;
        } else if (op == TBC_OP_RETURN || op == TBC_OP_RETURN_AGG || op == TBC_OP_DEOPT) {
            is_leader[pc + step] = 1u;
        }
        pc += step;
    }

    for (uint32_t i = 0u; i <= n; i++)
        pc_to_bb[i] = -1;
    uint32_t n_bbs = 0u;
    for (uint32_t pc = 0u; pc < n;) {
        if (is_leader[pc])
            pc_to_bb[pc] = (int32_t)(n_bbs++);
        pc += 1u + tbc_inst_ext_words(code[pc]);
    }
    if (n_bbs == 0u || n_bbs > 1024u) {
        free(pc_to_bb);
        free(is_leader);
        return false;
    }

    uint32_t *bb_start = (uint32_t *)malloc((size_t)(n_bbs + 1u) * sizeof(uint32_t));
    if (!bb_start) {
        free(pc_to_bb);
        free(is_leader);
        return false;
    }
    for (uint32_t pc = 0u; pc < n;) {
        if (pc_to_bb[pc] >= 0)
            bb_start[pc_to_bb[pc]] = pc;
        pc += 1u + tbc_inst_ext_words(code[pc]);
    }
    bb_start[n_bbs] = n;

    TbcWasmEmitCtx ec;
    ec.n_pin_i32 = (w->n_i32 <= TBC_WJIT_MAX_PIN_I32) ? (uint32_t)w->n_i32 : TBC_WJIT_MAX_PIN_I32;
    ec.n_pin_f64 = (w->n_f64 <= TBC_WJIT_MAX_PIN_F64) ? (uint32_t)w->n_f64 : TBC_WJIT_MAX_PIN_F64;
    ec.n_bbs = n_bbs;
    ec.fn_poll_idx = (uint32_t)(uintptr_t)&tbc_jit_poll_interrupt;
    ec.fn_helper_idx = (uint32_t)(uintptr_t)&tbc_jit_helper_op;
    ec.fn_call_fast_idx = (uint32_t)(uintptr_t)&tbc_jit_call_worker_fast;

    TbcWasmBuf body;
    tbc_wb_init(&body, n * 14u + 256u);

    /* Local declarations matching exact enum indices:
     * Group 1: 9 x i32       (L_BB=1 .. L_TI1=9)
     * Group 2: 2 x i64       (L_TL0=10, L_TL1=11)
     * Group 3: 2 x f64       (L_TF0=12, L_TF1=13)
     * Group 4: n_pin_i32 i32 (L_PIN_BASE=14 .. 14+n_pin_i32-1)
     * Group 5: n_pin_f64 f64 (14+n_pin_i32 .. 14+n_pin_i32+n_pin_f64-1)
     */
    uint32_t n_groups = 3u + (ec.n_pin_i32 > 0u ? 1u : 0u) + (ec.n_pin_f64 > 0u ? 1u : 0u);
    tbc_wb_uleb(&body, n_groups);
    tbc_wb_uleb(&body, 9u);
    tbc_wb_u8(&body, 0x7fu);
    tbc_wb_uleb(&body, 2u);
    tbc_wb_u8(&body, 0x7eu);
    tbc_wb_uleb(&body, 2u);
    tbc_wb_u8(&body, 0x7cu);
    if (ec.n_pin_i32 > 0u) {
        tbc_wb_uleb(&body, ec.n_pin_i32);
        tbc_wb_u8(&body, 0x7fu);
    }
    if (ec.n_pin_f64 > 0u) {
        tbc_wb_uleb(&body, ec.n_pin_f64);
        tbc_wb_u8(&body, 0x7cu);
    }

    /* Prologue: cache hot frame pointers & load pinned registers */
    tbc_wb_local_get(&body, L_EF);
    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, ri));
    tbc_wb_local_set(&body, L_RI_BASE);

    tbc_wb_local_get(&body, L_EF);
    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, rf));
    tbc_wb_local_set(&body, L_RF_BASE);

    tbc_wb_local_get(&body, L_EF);
    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, rs));
    tbc_wb_local_set(&body, L_RS_BASE);

    tbc_wb_local_get(&body, L_EF);
    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, rst));
    tbc_wb_local_set(&body, L_RST_BASE);

    tbc_wb_local_get(&body, L_EF);
    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, iters_acc));
    tbc_wb_local_set(&body, L_ITERS_PTR);

    tbc_wb_local_get(&body, L_EF);
    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, f64_pool));
    tbc_wb_local_set(&body, L_F64_POOL);

    tbc_wjit_reload_pins(&body, &ec);

    /* Structured CFG dispatch loop */
    tbc_wb_i32_const(&body, 0);
    tbc_wb_local_set(&body, L_BB);
    tbc_wb_u8(&body, 0x03u);
    tbc_wb_u8(&body, 0x40u); /* loop $dispatch */
    for (uint32_t k = 0u; k < n_bbs; k++) {
        tbc_wb_u8(&body, 0x02u);
        tbc_wb_u8(&body, 0x40u); /* block $b_{n_bbs - 1 - k} */
    }
    tbc_wb_local_get(&body, L_BB);
    tbc_wb_u8(&body, 0x0eu); /* br_table */
    tbc_wb_uleb(&body, n_bbs);
    for (uint32_t k = 0u; k < n_bbs; k++)
        tbc_wb_uleb(&body, k);
    tbc_wb_uleb(&body, 0u);

    for (uint32_t bbi = 0u; bbi < n_bbs; bbi++) {
        tbc_wb_u8(&body, 0x0bu); /* end $b_{bbi} */
        tbc_wb_u8(&body, 0x03u);
        tbc_wb_u8(&body, 0x40u); /* loop $self_{bbi} */

        uint32_t pc = bb_start[bbi];
        uint32_t pc_end = bb_start[bbi + 1u];
        while (pc < pc_end) {
            uint64_t inst = code[pc];
            uint8_t op = TBC_INST_OP(inst);
            uint8_t sub = TBC_INST_SUB(inst);
            uint16_t dst = TBC_INST_DST(inst);
            uint16_t a = TBC_INST_A(inst);
            uint16_t b_arg = TBC_INST_B(inst);
            uint32_t step = 1u + tbc_inst_ext_words(inst);

            switch (op) {
            case TBC_OP_NOP:
                break;

            case TBC_OP_LOOP_TICK:
                tbc_wb_local_get(&body, L_ITERS_PTR);
                tbc_wb_local_get(&body, L_ITERS_PTR);
                tbc_wb_mem_op(&body, 0x28u, 2u, 0u);
                tbc_wb_i32_const(&body, 1);
                tbc_wb_u8(&body, 0x6au);
                tbc_wb_local_tee(&body, L_TI0);
                tbc_wb_mem_op(&body, 0x36u, 2u, 0u);
                tbc_wb_local_get(&body, L_TI0);
                tbc_wb_i32_const(&body, 63);
                tbc_wb_u8(&body, 0x71u);
                tbc_wb_u8(&body, 0x45u);
                tbc_wb_u8(&body, 0x04u);
                tbc_wb_u8(&body, 0x40u);
                tbc_wb_local_get(&body, L_EF);
                tbc_wb_i32_const(&body, (int32_t)ec.fn_poll_idx);
                tbc_wb_u8(&body, 0x11u);
                tbc_wb_uleb(&body, 0u);
                tbc_wb_u8(&body, 0x00u);
                tbc_wb_u8(&body, 0x04u);
                tbc_wb_u8(&body, 0x40u);
                tbc_wb_i32_const(&body, 1);
                tbc_wb_u8(&body, 0x0fu);
                tbc_wb_u8(&body, 0x0bu);
                tbc_wb_u8(&body, 0x0bu);
                break;

            case TBC_OP_DEOPT:
                tbc_wb_i32_const(&body, -1);
                tbc_wb_u8(&body, 0x0fu);
                break;

            case TBC_OP_JUMP:
                tbc_wjit_emit_jump_bb(&body, &ec, bbi, (uint32_t)pc_to_bb[dst], 0u);
                break;

            case TBC_OP_BRANCH:
                tbc_wjit_get_ri(&body, &ec, dst);
                tbc_wb_u8(&body, 0x04u);
                tbc_wb_u8(&body, 0x40u);
                tbc_wjit_emit_jump_bb(&body, &ec, bbi, (uint32_t)pc_to_bb[a], 1u);
                tbc_wb_u8(&body, 0x05u);
                tbc_wjit_emit_jump_bb(&body, &ec, bbi, (uint32_t)pc_to_bb[b_arg], 1u);
                tbc_wb_u8(&body, 0x0bu);
                break;

            case TBC_OP_MOV_I32:
                if (dst != a) {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                }
                break;

            case TBC_OP_MOV_F64:
                if (sub == 0u) {
                    if (dst != a) {
                        tbc_wjit_prep_set_rf(&body, &ec, dst);
                        tbc_wjit_get_rf(&body, &ec, a);
                        tbc_wjit_finish_set_rf(&body, &ec, dst);
                    }
                } else {
                    tbc_wjit_prep_set_rf(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_u8(&body, 0xb7u); /* f64.convert_i32_s */
                    tbc_wjit_finish_set_rf(&body, &ec, dst);
                }
                break;

            case TBC_OP_CONST_I32:
                if (sub == 0u) {
                    int32_t imm = (int32_t)((uint32_t)a | ((uint32_t)b_arg << 16));
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_i32_const(&body, imm);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_CONST_F64:
                tbc_wjit_prep_set_rf(&body, &ec, dst);
                tbc_wb_local_get(&body, L_F64_POOL);
                tbc_wb_mem_op(&body, 0x2bu, 2u, (uint32_t)a * 8u);
                tbc_wjit_finish_set_rf(&body, &ec, dst);
                break;

            case TBC_OP_TO_BOOL:
                if (sub == 0u) {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wb_u8(&body, 0x47u);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else if (sub == 1u) {
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wb_local_tee(&body, L_TF0);
                    tbc_wb_f64_const(&body, 0.0);
                    tbc_wb_u8(&body, 0x62u);
                    tbc_wb_local_get(&body, L_TF0);
                    tbc_wb_local_get(&body, L_TF0);
                    tbc_wb_u8(&body, 0x61u);
                    tbc_wb_u8(&body, 0x71u);
                    tbc_wb_local_set(&body, L_TI0);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_F64_TO_I32:
                if (sub == 0u) {
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wb_local_tee(&body, L_TF0);
                    tbc_wb_f64_const(&body, -2147483649.0);
                    tbc_wb_u8(&body, 0x64u);
                    tbc_wb_local_get(&body, L_TF0);
                    tbc_wb_f64_const(&body, 2147483648.0);
                    tbc_wb_u8(&body, 0x63u);
                    tbc_wb_u8(&body, 0x71u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TF0);
                    tbc_wb_u8(&body, 0xaau); /* i32.trunc_f64_s */
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                    tbc_wb_u8(&body, 0x0bu);
                } else {
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wb_local_tee(&body, L_TF0);
                    tbc_wb_f64_const(&body, 0.0);
                    tbc_wb_u8(&body, 0x66u);
                    tbc_wb_local_get(&body, L_TF0);
                    tbc_wb_f64_const(&body, 2147483647.0);
                    tbc_wb_u8(&body, 0x65u);
                    tbc_wb_u8(&body, 0x71u);
                    tbc_wb_u8(&body, 0x45u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wb_local_get(&body, L_TF0);
                    tbc_wb_u8(&body, 0xaau);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_u8(&body, 0xb7u);
                    tbc_wb_local_get(&body, L_TF0);
                    tbc_wb_u8(&body, 0x62u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                }
                break;

            case TBC_OP_UNARY_I32:
                if (sub == 0u) {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_u8(&body, 0x45u);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else if (sub == 1u) {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x73u);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else if (sub == 2u) {
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_u8(&body, 0x45u);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_i32_const(&body, (-2147483647 - 1));
                    tbc_wb_u8(&body, 0x46u);
                    tbc_wb_u8(&body, 0x72u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_u8(&body, 0x6bu);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_u8(&body, 0x6bu);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                }
                break;

            case TBC_OP_UNARY_F64:
                tbc_wjit_prep_set_rf(&body, &ec, dst);
                tbc_wjit_get_rf(&body, &ec, a);
                tbc_wb_u8(&body, 0x9au);
                tbc_wjit_finish_set_rf(&body, &ec, dst);
                break;

            case TBC_OP_I32_WRAP:
                tbc_wjit_prep_set_ri(&body, &ec, dst);
                tbc_wjit_get_ri(&body, &ec, a);
                tbc_wjit_get_ri(&body, &ec, b_arg);
                tbc_wb_u8(&body, (sub == 0u) ? 0x6au : (sub == 1u) ? 0x6bu : 0x6cu);
                tbc_wjit_finish_set_ri(&body, &ec, dst);
                break;

            case TBC_OP_I32_OVF:
                if (sub <= 2u) {
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_u8(&body, 0xacu);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_local_tee(&body, L_TI1);
                    tbc_wb_u8(&body, 0xacu);
                    tbc_wb_u8(&body, (sub == 0u) ? 0x7cu : (sub == 1u) ? 0x7du : 0x7eu);
                    tbc_wb_local_tee(&body, L_TL0);
                    tbc_wb_u8(&body, 0xa7u);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_u8(&body, 0xacu);
                    tbc_wb_local_get(&body, L_TL0);
                    tbc_wb_u8(&body, 0x52u);
                    if (sub == 2u) {
                        tbc_wb_local_get(&body, L_TI0);
                        tbc_wb_u8(&body, 0x45u);
                        tbc_wjit_get_ri(&body, &ec, a);
                        tbc_wb_local_get(&body, L_TI1);
                        tbc_wb_u8(&body, 0x73u);
                        tbc_wb_i32_const(&body, 0);
                        tbc_wb_u8(&body, 0x48u);
                        tbc_wb_u8(&body, 0x71u);
                        tbc_wb_u8(&body, 0x72u);
                    }
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_BIT_OP:
                if (sub == 0u || sub == 1u) {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_u8(&body, (sub == 0u) ? 0x74u : 0x75u);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else if (sub == 2u) {
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_u8(&body, 0x76u);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wb_u8(&body, 0x48u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else if (sub >= 3u && sub <= 5u) {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_u8(&body, (sub == 3u) ? 0x72u : (sub == 4u) ? 0x71u : 0x73u);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_prep_set_rf(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_u8(&body, 0x76u);
                    tbc_wb_u8(&body, 0xb8u);
                    tbc_wjit_finish_set_rf(&body, &ec, dst);
                }
                break;

            case TBC_OP_F64_BIN:
                if (sub <= 3u) {
                    tbc_wjit_prep_set_rf(&body, &ec, dst);
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wjit_get_rf(&body, &ec, b_arg);
                    tbc_wb_u8(&body, (uint8_t)(0xa0u + sub));
                    tbc_wjit_finish_set_rf(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_MATH:
                if (sub == TBC_MATH_CLZ32) {
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_u8(&body, 0x67u);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else if (sub == TBC_MATH_ABS || sub == TBC_MATH_FLOOR || sub == TBC_MATH_CEIL ||
                           sub == TBC_MATH_TRUNC || sub == TBC_MATH_SQRT) {
                    tbc_wjit_prep_set_rf(&body, &ec, dst);
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wb_u8(&body, (sub == TBC_MATH_ABS)     ? 0x99u
                                     : (sub == TBC_MATH_FLOOR) ? 0x9cu
                                     : (sub == TBC_MATH_CEIL)  ? 0x9bu
                                     : (sub == TBC_MATH_TRUNC) ? 0x9du
                                                               : 0x9fu);
                    tbc_wjit_finish_set_rf(&body, &ec, dst);
                } else if (sub == TBC_MATH_FROUND) {
                    tbc_wjit_prep_set_rf(&body, &ec, dst);
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wb_u8(&body, 0xb6u);
                    tbc_wb_u8(&body, 0xbbu);
                    tbc_wjit_finish_set_rf(&body, &ec, dst);
                } else if (sub == TBC_MATH_MIN || sub == TBC_MATH_MAX) {
                    tbc_wjit_prep_set_rf(&body, &ec, dst);
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wjit_get_rf(&body, &ec, b_arg);
                    tbc_wb_u8(&body, (sub == TBC_MATH_MIN) ? 0xa4u : 0xa5u);
                    tbc_wjit_finish_set_rf(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_CMP_I32:
                if (sub <= 5u) {
                    static const uint8_t kI32CmpOps[6] = {0x46u, 0x47u, 0x48u, 0x4cu, 0x4au, 0x4eu};
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_u8(&body, kI32CmpOps[sub]);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_CMP_F64:
                if (sub <= 5u) {
                    static const uint8_t kF64CmpOps[6] = {0x61u, 0x62u, 0x63u, 0x65u, 0x64u, 0x66u};
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wjit_get_rf(&body, &ec, a);
                    tbc_wjit_get_rf(&body, &ec, b_arg);
                    tbc_wb_u8(&body, kF64CmpOps[sub]);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_GET_LEN:
                tbc_wb_local_get(&body, (sub == 0u) ? L_RS_BASE : L_RST_BASE);
                tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)a * 4u);
                tbc_wb_local_tee(&body, L_TI0);
                tbc_wb_u8(&body, 0x45u); /* !ptr => deopt */
                tbc_wb_u8(&body, 0x04u);
                tbc_wb_u8(&body, 0x40u);
                tbc_wb_i32_const(&body, -1);
                tbc_wb_u8(&body, 0x0fu);
                tbc_wb_u8(&body, 0x0bu);
                if (sub != 0u) {
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x2du, 0u,
                                  (uint32_t)offsetof(TlrStrDesc, is_wide)); /* i32.load8_u */
                    tbc_wb_i32_const(&body, 0xFF);
                    tbc_wb_u8(&body, 0x46u); /* i32.eq */
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                }
                tbc_wjit_prep_set_ri(&body, &ec, dst);
                tbc_wb_local_get(&body, L_TI0);
                tbc_wb_mem_op(&body, 0x28u, 2u,
                              (sub == 0u) ? (uint32_t)offsetof(TlrSeqDesc, cur_len)
                                          : (uint32_t)offsetof(TlrStrDesc, len));
                tbc_wjit_finish_set_ri(&body, &ec, dst);
                break;

            case TBC_OP_SEQ_GET:
                if (sub == 1u) {
                    /* Fast Float64Array read; cold fallback to helper for other sequence kinds */
                    tbc_wb_local_get(&body, L_RS_BASE);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)a * 4u);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wb_u8(&body, 0x47u); /* s != NULL */
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_local_tee(&body, L_TI1);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, cur_len));
                    tbc_wb_u8(&body, 0x49u); /* u <_u cur_len */
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, kind));
                    tbc_wb_i32_const(&body, (int32_t)TLR_CLS_FLOAT64_ARRAY);
                    tbc_wb_u8(&body, 0x46u); /* kind == FLOAT64_ARRAY */
                    tbc_wb_u8(&body, 0x71u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wjit_prep_set_rf(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, raw_ptr));
                    tbc_wb_local_get(&body, L_TI1);
                    tbc_wb_i32_const(&body, 3);
                    tbc_wb_u8(&body, 0x74u); /* u << 3 */
                    tbc_wb_u8(&body, 0x6au);
                    tbc_wb_mem_op(&body, 0x2bu, 2u, 0u); /* f64.load */
                    tbc_wjit_finish_set_rf(&body, &ec, dst);
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                } else if (sub == 0u) {
                    /* Fast Int32Array / Uint32Array read; cold fallback to helper */
                    tbc_wb_local_get(&body, L_RS_BASE);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)a * 4u);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wb_u8(&body, 0x47u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_local_tee(&body, L_TI1);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, cur_len));
                    tbc_wb_u8(&body, 0x49u);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, kind));
                    tbc_wb_i32_const(&body, (int32_t)TLR_CLS_INT32_ARRAY);
                    tbc_wb_u8(&body, 0x46u);
                    tbc_wb_u8(&body, 0x71u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, raw_ptr));
                    tbc_wb_local_get(&body, L_TI1);
                    tbc_wb_i32_const(&body, 2);
                    tbc_wb_u8(&body, 0x74u);
                    tbc_wb_u8(&body, 0x6au);
                    tbc_wb_mem_op(&body, 0x28u, 2u, 0u);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_SEQ_SET:
                if (sub == 1u) {
                    /* Fast Float64Array write; cold fallback to helper */
                    tbc_wb_local_get(&body, L_RS_BASE);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)dst * 4u);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wb_u8(&body, 0x47u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_local_tee(&body, L_TI1);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, cur_len));
                    tbc_wb_u8(&body, 0x49u);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, kind));
                    tbc_wb_i32_const(&body, (int32_t)TLR_CLS_FLOAT64_ARRAY);
                    tbc_wb_u8(&body, 0x46u);
                    tbc_wb_u8(&body, 0x71u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, raw_ptr));
                    tbc_wb_local_get(&body, L_TI1);
                    tbc_wb_i32_const(&body, 3);
                    tbc_wb_u8(&body, 0x74u);
                    tbc_wb_u8(&body, 0x6au);
                    tbc_wjit_get_rf(&body, &ec, b_arg);
                    tbc_wb_mem_op(&body, 0x39u, 2u, 0u); /* f64.store */
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                } else if (sub == 0u) {
                    /* Fast Int32Array write; cold fallback to helper */
                    tbc_wb_local_get(&body, L_RS_BASE);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)dst * 4u);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_i32_const(&body, 0);
                    tbc_wb_u8(&body, 0x47u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wjit_get_ri(&body, &ec, a);
                    tbc_wb_local_tee(&body, L_TI1);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, cur_len));
                    tbc_wb_u8(&body, 0x49u);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, kind));
                    tbc_wb_i32_const(&body, (int32_t)TLR_CLS_INT32_ARRAY);
                    tbc_wb_u8(&body, 0x46u);
                    tbc_wb_u8(&body, 0x71u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrSeqDesc, raw_ptr));
                    tbc_wb_local_get(&body, L_TI1);
                    tbc_wb_i32_const(&body, 2);
                    tbc_wb_u8(&body, 0x74u);
                    tbc_wb_u8(&body, 0x6au);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_mem_op(&body, 0x36u, 2u, 0u); /* i32.store */
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_STR_OP:
                if (sub == TBC_STR_CHAR_CODE_I32) {
                    tbc_wb_local_get(&body, L_RST_BASE);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)a * 4u);
                    tbc_wb_local_tee(&body, L_TI0);
                    tbc_wb_u8(&body, 0x45u); /* d == NULL */
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wjit_get_ri(&body, &ec, b_arg);
                    tbc_wb_local_tee(&body, L_TI1);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrStrDesc, len));
                    tbc_wb_u8(
                        &body,
                        0x4bu); /* idx >=_u d->len (also catches is_wide==0xFF where len==0) */
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_i32_const(&body, -1);
                    tbc_wb_u8(&body, 0x0fu);
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wjit_prep_set_ri(&body, &ec, dst);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x2du, 0u, (uint32_t)offsetof(TlrStrDesc, is_wide));
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x7fu); /* if (result i32) */
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrStrDesc, raw));
                    tbc_wb_local_get(&body, L_TI1);
                    tbc_wb_i32_const(&body, 1);
                    tbc_wb_u8(&body, 0x74u);
                    tbc_wb_u8(&body, 0x6au);
                    tbc_wb_mem_op(&body, 0x2fu, 1u, 0u); /* i32.load16_u */
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wb_local_get(&body, L_TI0);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TlrStrDesc, raw));
                    tbc_wb_local_get(&body, L_TI1);
                    tbc_wb_u8(&body, 0x6au);
                    tbc_wb_mem_op(&body, 0x2du, 0u, 0u); /* i32.load8_u */
                    tbc_wb_u8(&body, 0x0bu);
                    tbc_wjit_finish_set_ri(&body, &ec, dst);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_SROA_LOAD:
                if (a < w->n_sroa && (w->sroa_descs[a].val_ty == TBC_TY_F64 ||
                                      w->sroa_descs[a].val_ty == TBC_TY_I32 ||
                                      w->sroa_descs[a].val_ty == TBC_TY_BOOL ||
                                      w->sroa_descs[a].val_ty == TBC_TY_CMP_FN)) {
                    uint8_t vty = w->sroa_descs[a].val_ty;
                    uint32_t voff = (uint32_t)a * (uint32_t)sizeof(TbcAnyVal);
                    tbc_wb_local_get(&body, L_EF);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, sroa_st));
                    tbc_wb_mem_op(&body, 0x2du, 0u, (uint32_t)a);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    if (vty == TBC_TY_F64) {
                        tbc_wjit_prep_set_rf(&body, &ec, dst);
                        tbc_wb_local_get(&body, L_EF);
                        tbc_wb_mem_op(&body, 0x28u, 2u,
                                      (uint32_t)offsetof(TbcExecFrame, sroa_vals));
                        tbc_wb_mem_op(&body, 0x2bu, 2u, voff);
                        tbc_wjit_finish_set_rf(&body, &ec, dst);
                    } else {
                        tbc_wjit_prep_set_ri(&body, &ec, dst);
                        tbc_wb_local_get(&body, L_EF);
                        tbc_wb_mem_op(&body, 0x28u, 2u,
                                      (uint32_t)offsetof(TbcExecFrame, sroa_vals));
                        tbc_wb_mem_op(&body, 0x28u, 2u, voff);
                        tbc_wjit_finish_set_ri(&body, &ec, dst);
                    }
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                    tbc_wb_u8(&body, 0x0bu);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_SROA_STORE:
                if (dst < w->n_sroa && (w->sroa_descs[dst].val_ty == TBC_TY_F64 ||
                                        w->sroa_descs[dst].val_ty == TBC_TY_I32 ||
                                        w->sroa_descs[dst].val_ty == TBC_TY_BOOL ||
                                        w->sroa_descs[dst].val_ty == TBC_TY_CMP_FN)) {
                    uint8_t vty = w->sroa_descs[dst].val_ty;
                    uint32_t voff = (uint32_t)dst * (uint32_t)sizeof(TbcAnyVal);
                    tbc_wb_local_get(&body, L_EF);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, sroa_st));
                    tbc_wb_mem_op(&body, 0x2du, 0u, (uint32_t)dst);
                    tbc_wb_i32_const(&body, 2);
                    tbc_wb_u8(&body, 0x46u);
                    tbc_wb_u8(&body, 0x04u);
                    tbc_wb_u8(&body, 0x40u);
                    tbc_wb_local_get(&body, L_EF);
                    tbc_wb_mem_op(&body, 0x28u, 2u, (uint32_t)offsetof(TbcExecFrame, sroa_vals));
                    if (vty == TBC_TY_F64) {
                        tbc_wjit_get_rf(&body, &ec, a);
                        tbc_wb_mem_op(&body, 0x39u, 2u, voff);
                    } else {
                        tbc_wjit_get_ri(&body, &ec, a);
                        tbc_wb_mem_op(&body, 0x36u, 2u, voff);
                    }
                    tbc_wb_u8(&body, 0x05u);
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                    tbc_wb_u8(&body, 0x0bu);
                } else {
                    tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx, true);
                }
                break;

            case TBC_OP_CALL_WORKER:
                tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_call_fast_idx, true);
                break;

            default:
                tbc_wjit_emit_helper_call(&body, &ec, pc, ec.fn_helper_idx,
                                          (op != TBC_OP_RETURN && op != TBC_OP_RETURN_AGG));
                break;
            }
            pc += step;
        }
        tbc_wb_u8(&body, 0x0bu); /* end loop $self_{bbi} */
    }

    tbc_wb_u8(&body, 0x0bu); /* end loop $dispatch */
    tbc_wb_i32_const(&body, -1);
    tbc_wb_u8(&body, 0x0bu); /* end func */

    free(bb_start);
    free(pc_to_bb);
    free(is_leader);

    if (body.oom) {
        tbc_wb_free(&body);
        return false;
    }

    TbcWasmBuf mod, sec;
    tbc_wb_init(&mod, body.len + 128u);
    tbc_wb_init(&sec, 64u);

    static const uint8_t kWasmHdr[8] = {0x00u, 0x61u, 0x73u, 0x6du, 0x01u, 0x00u, 0x00u, 0x00u};
    tbc_wb_bytes(&mod, kWasmHdr, 8u);

    static const uint8_t kTypeSec[] = {2u,    0x60u, 1u,    0x7fu, 1u, 0x7fu,
                                       0x60u, 2u,    0x7fu, 0x7fu, 1u, 0x7fu};
    sec.len = 0u;
    tbc_wb_bytes(&sec, kTypeSec, (uint32_t)sizeof(kTypeSec));
    tbc_wb_section(&mod, 1u, &sec);

    static const uint8_t kImpSec[] = {2u, 1u,  'e', 1u,  'm',   0x02u, 0x00u, 0u,
                                      1u, 'e', 1u,  't', 0x01u, 0x70u, 0x00u, 0u};
    sec.len = 0u;
    tbc_wb_bytes(&sec, kImpSec, (uint32_t)sizeof(kImpSec));
    tbc_wb_section(&mod, 2u, &sec);

    static const uint8_t kFuncSec[] = {1u, 0u};
    sec.len = 0u;
    tbc_wb_bytes(&sec, kFuncSec, (uint32_t)sizeof(kFuncSec));
    tbc_wb_section(&mod, 3u, &sec);

    static const uint8_t kExpSec[] = {1u, 1u, 'f', 0x00u, 0u};
    sec.len = 0u;
    tbc_wb_bytes(&sec, kExpSec, (uint32_t)sizeof(kExpSec));
    tbc_wb_section(&mod, 7u, &sec);

    tbc_wb_u8(&mod, 10u);
    TbcWasmBuf len_prefix;
    tbc_wb_init(&len_prefix, 16u);
    tbc_wb_uleb(&len_prefix, 1u);
    tbc_wb_uleb(&len_prefix, body.len);
    tbc_wb_uleb(&mod, len_prefix.len + body.len);
    tbc_wb_bytes(&mod, len_prefix.data, len_prefix.len);
    tbc_wb_bytes(&mod, body.data, body.len);
    tbc_wb_free(&len_prefix);
    tbc_wb_free(&sec);
    tbc_wb_free(&body);

    if (mod.oom) {
        tbc_wb_free(&mod);
        return false;
    }

    int32_t slot = JS_TalariaWasmJitCompile(mod.data, mod.len, 0u);
    tbc_wb_free(&mod);
    if (slot <= 0) {
        return false;
    }

    w->jit_map_len = (size_t)(uint32_t)slot;
    w->jit_fn = (TbcJitEntryFn)(uintptr_t)(uint32_t)slot;
    return true;
}

#endif /* TBC_HAS_NATIVE_JIT && defined(TBC_WASM32_DYNAMIC_JIT) */
