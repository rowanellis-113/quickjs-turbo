/* QuickJS-Turbo WASM32_TURBO Layer 2 Single-Pass Dynamic `.wasm` Binary Emitter
 * & Zero-Extra-Import Host Bridge (`QJS_WasmJitBindHost`).
 *
 * Compiles verified Pass-0 64-bit Register-IR (`QJSWjitFunc`) directly into a
 * self-contained WebAssembly 1.0 binary module sharing linear `memory` (`e.m`)
 * and `__indirect_function_table` (`e.t`):
 *   - Every JS argument, local, and virtual stack slot lives in a true Wasm
 *     `(local $rK i64)` hardware register (zero stack_buf / var_buf memory traffic)
 *   - Structured Wasm `loop` + forward `block` tree for single-entry nested loops
 *     (zero `br_table` dispatch overhead!) + universal `br_table` state-machine
 *     fallback for irreducible CFGs
 *   - Inline NaN-boxed `i32` / `f64` arithmetic, `(a op b) | 0` wraparound `i32`,
 *     inline non-zero refcount inc/dec, inline Property IC (`JS_IC_OWN`),
 *     Global Binding Cells, Dense `Array`, `Int32Array`, `Uint8Array`,
 *     `Uint8ClampedArray`, `Float64Array`, and `String.length` / `Array.length`
 *   - Exact bytecode-PC deoptimization & OSR entry into top-level loops.
 */

enum {
    WJIT_H_IDX_POLL = 0,
    WJIT_H_IDX_CLOSE_LOC = 1,
    WJIT_H_IDX_FREE_SLOW = 2,
    WJIT_H_IDX_BINOP = 3,
    WJIT_H_IDX_UNOP = 4,
    WJIT_H_IDX_GET_FIELD = 5,
    WJIT_H_IDX_PUT_FIELD = 6,
    WJIT_H_IDX_ARRAY_GET = 7,
    WJIT_H_IDX_ARRAY_PUT = 8,
    WJIT_H_IDX_GLOBAL_OP = 9,
    WJIT_H_IDX_CALL = 10,
    WJIT_H_IDX_COUNT = 11,
};

/* Taking the address of every C runtime helper places them in `elem` of
 * `__indirect_function_table`, so `(uint32_t)qjs_wjit_abi_helpers[k]` is its
 * exact WebAssembly `funcref` table index for `call_indirect`! */
static const uintptr_t qjs_wjit_abi_helpers[WJIT_H_IDX_COUNT] = {
    [WJIT_H_IDX_POLL] = (uintptr_t)&qjs_wjit_h_poll,
    [WJIT_H_IDX_CLOSE_LOC] = (uintptr_t)&qjs_wjit_h_close_loc,
    [WJIT_H_IDX_FREE_SLOW] = (uintptr_t)&qjs_wjit_h_free_slow,
    [WJIT_H_IDX_BINOP] = (uintptr_t)&qjs_wjit_h_binop,
    [WJIT_H_IDX_UNOP] = (uintptr_t)&qjs_wjit_h_unop,
    [WJIT_H_IDX_GET_FIELD] = (uintptr_t)&qjs_wjit_h_get_field,
    [WJIT_H_IDX_PUT_FIELD] = (uintptr_t)&qjs_wjit_h_put_field,
    [WJIT_H_IDX_ARRAY_GET] = (uintptr_t)&qjs_wjit_h_array_get,
    [WJIT_H_IDX_ARRAY_PUT] = (uintptr_t)&qjs_wjit_h_array_put,
    [WJIT_H_IDX_GLOBAL_OP] = (uintptr_t)&qjs_wjit_h_global_op,
    [WJIT_H_IDX_CALL] = (uintptr_t)&qjs_wjit_h_call,
};

static const QJSWasmJitAbiTable qjs_wjit_abi_table = {
    .magic = QJS_WASM_JIT_ABI_MAGIC,
    .version = QJS_WASM_JIT_ABI_VERSION,
    .flags = 1u,
    .helper_count = WJIT_H_IDX_COUNT,
    .helpers = qjs_wjit_abi_helpers,
};

/* Runtime-probed bitfield offsets inside JSObject (immune to compiler bitfield order). */
typedef struct QJSWjitObjLayout {
    uint8_t ready;
    uint8_t exotic_off;
    uint8_t exotic_mask;
    uint8_t htmldda_off;
    uint8_t htmldda_mask;
    int8_t rc_off;
} QJSWjitObjLayout;

static QJS_WASM_TLS QJSWjitObjLayout qjs_wjit_layout = {0};

static void qjs_wjit_init_layout(void)
{
    JSObject dummy;
    const uint8_t *bytes = (const uint8_t *)&dummy;

    memset(&dummy, 0, sizeof(dummy));
    dummy.is_exotic = 1;
    for (size_t i = 0; i < sizeof(dummy); i++) {
        if (bytes[i] != 0) {
            qjs_wjit_layout.exotic_off = (uint8_t)i;
            qjs_wjit_layout.exotic_mask = bytes[i];
            break;
        }
    }

    memset(&dummy, 0, sizeof(dummy));
    dummy.is_HTMLDDA = 1;
    for (size_t i = 0; i < sizeof(dummy); i++) {
        if (bytes[i] != 0) {
            qjs_wjit_layout.htmldda_off = (uint8_t)i;
            qjs_wjit_layout.htmldda_mask = bytes[i];
            break;
        }
    }

    uintptr_t fake_p = 64u;
    intptr_t rco = (intptr_t)(uintptr_t)&JS_REF_COUNT((JSObject *)fake_p) - (intptr_t)fake_p;
    qjs_wjit_layout.rc_off = (int8_t)rco;
    {
        JSString ds;
        memset(&ds, 0, sizeof(ds));
        ds.len = 0x12345678u;
        uint32_t w0 = 0;
        memcpy(&w0, &ds, sizeof(w0));
        assert((w0 & 0x7fffffffu) == 0x12345678u);
    }
    qjs_wjit_layout.ready = 1u;
}

/* ============================================================================
 * WebAssembly 1.0 Binary Encoding Primitives
 * ============================================================================ */

typedef struct QJSWasmEmitBuf {
    JSRuntime *rt;
    uint8_t *buf;
    uint32_t len;
    uint32_t cap;
    bool oom;
} QJSWasmEmitBuf;

static bool qjs_wb_reserve(QJSWasmEmitBuf *eb, uint32_t add)
{
    if (unlikely(eb->oom))
        return false;
    if (likely(eb->len + add <= eb->cap))
        return true;
    uint32_t ncap = eb->cap ? eb->cap * 2u : 1024u;
    while (ncap < eb->len + add)
        ncap *= 2u;
    uint8_t *nb = (uint8_t *)realloc(eb->buf, ncap);
    if (!nb) {
        eb->oom = true;
        return false;
    }
    eb->buf = nb;
    eb->cap = ncap;
    return true;
}

static inline void qjs_wb_u8(QJSWasmEmitBuf *eb, uint8_t b)
{
    if (likely(qjs_wb_reserve(eb, 1u)))
        eb->buf[eb->len++] = b;
}

static inline void qjs_wb_bytes(QJSWasmEmitBuf *eb, const void *src, uint32_t n)
{
    if (likely(qjs_wb_reserve(eb, n))) {
        memcpy(eb->buf + eb->len, src, n);
        eb->len += n;
    }
}

static inline void qjs_wb_uleb32(QJSWasmEmitBuf *eb, uint32_t v)
{
    if (unlikely(!qjs_wb_reserve(eb, 5u)))
        return;
    do {
        uint8_t byte = (uint8_t)(v & 0x7fu);
        v >>= 7;
        if (v != 0)
            byte |= 0x80u;
        eb->buf[eb->len++] = byte;
    } while (v != 0);
}

static inline void qjs_wb_sleb32(QJSWasmEmitBuf *eb, int32_t v)
{
    if (unlikely(!qjs_wb_reserve(eb, 5u)))
        return;
    bool more = true;
    while (more) {
        uint8_t byte = (uint8_t)(v & 0x7f);
        v >>= 7;
        if ((v == 0 && (byte & 0x40u) == 0) || (v == -1 && (byte & 0x40u) != 0))
            more = false;
        else
            byte |= 0x80u;
        eb->buf[eb->len++] = byte;
    }
}

static inline void qjs_wb_sleb64(QJSWasmEmitBuf *eb, int64_t v)
{
    if (unlikely(!qjs_wb_reserve(eb, 10u)))
        return;
    bool more = true;
    while (more) {
        uint8_t byte = (uint8_t)(v & 0x7f);
        v >>= 7;
        if ((v == 0 && (byte & 0x40u) == 0) || (v == -1 && (byte & 0x40u) != 0))
            more = false;
        else
            byte |= 0x80u;
        eb->buf[eb->len++] = byte;
    }
}

/* Reserve a 5-byte patched ULEB128 length slot for single-pass section/body sizing. */
static inline uint32_t qjs_wb_begin_len5(QJSWasmEmitBuf *eb)
{
    if (unlikely(!qjs_wb_reserve(eb, 5u)))
        return 0;
    uint32_t pos = eb->len;
    eb->len += 5u;
    return pos;
}

static inline void qjs_wb_patch_len5(QJSWasmEmitBuf *eb, uint32_t pos)
{
    if (unlikely(eb->oom))
        return;
    uint32_t payload = eb->len - (pos + 5u);
    for (uint32_t i = 0; i < 5u; i++) {
        uint8_t b = (uint8_t)(payload & 0x7fu);
        payload >>= 7;
        if (i < 4u)
            b |= 0x80u;
        eb->buf[pos + i] = b;
    }
}

/* Fixed local indices in generated Layer 2 Wasm function:
 *   0: $wf (i32)       1: $entry_pc (i32)
 *   2: $ctx (i32)      3: $rt (i32)       4: $b (i32)
 *   5: $t0 (i32)       6: $t1 (i32)       7: $t2 (i32)
 *   8: $v0 (i64)       9: $v1 (i64)      10: $v2 (i64)
 *  11: $d0 (f64)      12: $d1 (f64)
 *  13 + r: JS register r (i64)
 */
#define W2_L_WF 0u
#define W2_L_ENTRY_PC 1u
#define W2_L_CTX 2u
#define W2_L_RT 3u
#define W2_L_B 4u
#define W2_L_T0 5u
#define W2_L_T1 6u
#define W2_L_T2 7u
#define W2_L_V0 8u
#define W2_L_V1 9u
#define W2_L_V2 10u
#define W2_L_D0 11u
#define W2_L_D1 12u
#define W2_L_REG(r_) (13u + ((uint32_t)(r_) & QJS_WJIT_REG_MASK))

/* Wasm function type indices in Section 1 */
#define W2_TY_I32_I32_TO_I32 0u  /* (i32, i32) -> i32 */
#define W2_TY_I32_I64_TO_VOID 1u /* (i32, i64) -> void */
#define W2_TY_H5_TO_I64 2u       /* (i32, i32, i32, i64, i64) -> i64 */
#define W2_TY_H6_TO_I32 3u       /* (i32, i32, i32, i64, i64, i64) -> i32 */

/* Instruction helpers */
static inline void w2_local_get(QJSWasmEmitBuf *eb, uint32_t idx)
{
    qjs_wb_u8(eb, 0x20);
    qjs_wb_uleb32(eb, idx);
}
static inline void w2_local_set(QJSWasmEmitBuf *eb, uint32_t idx)
{
    qjs_wb_u8(eb, 0x21);
    qjs_wb_uleb32(eb, idx);
}
static inline void w2_local_tee(QJSWasmEmitBuf *eb, uint32_t idx)
{
    qjs_wb_u8(eb, 0x22);
    qjs_wb_uleb32(eb, idx);
}
static inline void w2_i32_const(QJSWasmEmitBuf *eb, int32_t v)
{
    qjs_wb_u8(eb, 0x41);
    qjs_wb_sleb32(eb, v);
}
static inline void w2_i64_const(QJSWasmEmitBuf *eb, int64_t v)
{
    qjs_wb_u8(eb, 0x42);
    qjs_wb_sleb64(eb, v);
}
static inline void w2_f64_const(QJSWasmEmitBuf *eb, double d)
{
    qjs_wb_u8(eb, 0x44);
    qjs_wb_bytes(eb, &d, 8u);
}
static inline void w2_memop(QJSWasmEmitBuf *eb, uint8_t op, uint32_t align_log2, uint32_t off)
{
    qjs_wb_u8(eb, op);
    qjs_wb_uleb32(eb, align_log2);
    qjs_wb_uleb32(eb, off);
}
static inline void w2_i32_load(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x28, 2u, off);
}
static inline void w2_i64_load(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x29, 3u, off);
}
static inline void w2_f64_load(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x2b, 3u, off);
}
static inline void w2_i32_load8u(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x2d, 0u, off);
}
static inline void w2_i32_load16u(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x2f, 1u, off);
}
static inline void w2_i32_store(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x36, 2u, off);
}
static inline void w2_i64_store(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x37, 3u, off);
}
static inline void w2_f64_store(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x39, 3u, off);
}
static inline void w2_i32_store8(QJSWasmEmitBuf *eb, uint32_t off)
{
    w2_memop(eb, 0x3a, 0u, off);
}

static inline void w2_if_void(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x04);
    qjs_wb_u8(eb, 0x40);
}
static inline void w2_if_i64(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x04);
    qjs_wb_u8(eb, 0x7e);
}
static inline void w2_if_i32(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x04);
    qjs_wb_u8(eb, 0x7f);
}
static inline void w2_else(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x05);
}
static inline void w2_end(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x0b);
}
static inline void w2_block_void(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x02);
    qjs_wb_u8(eb, 0x40);
}
static inline void w2_loop_void(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x03);
    qjs_wb_u8(eb, 0x40);
}
static inline void w2_br(QJSWasmEmitBuf *eb, uint32_t depth)
{
    qjs_wb_u8(eb, 0x0c);
    qjs_wb_uleb32(eb, depth);
}
static inline void w2_br_if(QJSWasmEmitBuf *eb, uint32_t depth)
{
    qjs_wb_u8(eb, 0x0d);
    qjs_wb_uleb32(eb, depth);
}
static inline void w2_return(QJSWasmEmitBuf *eb)
{
    qjs_wb_u8(eb, 0x0f);
}
static inline void w2_call_helper(QJSWasmEmitBuf *eb, uint32_t helper_id, uint32_t ty_idx)
{
    w2_i32_const(eb, (int32_t)(uint32_t)qjs_wjit_abi_helpers[helper_id]);
    qjs_wb_u8(eb, 0x11); /* call_indirect */
    qjs_wb_uleb32(eb, ty_idx);
    qjs_wb_u8(eb, 0x00); /* table 0 */
}

/* Flush JS argument & local variable Wasm registers back to wf->arg_buf & wf->var_buf. */
static void w2_emit_sync_locals(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn)
{
    if (fn->arg_count > 0) {
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, arg_buf));
        w2_local_set(eb, W2_L_T0);
        for (uint8_t i = 0; i < fn->arg_count; i++) {
            w2_local_get(eb, W2_L_T0);
            w2_local_get(eb, W2_L_REG(i));
            w2_i64_store(eb, (uint32_t)i * 8u);
        }
    }
    if (fn->var_count > 0) {
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, var_buf));
        w2_local_set(eb, W2_L_T0);
        for (uint8_t i = 0; i < fn->var_count; i++) {
            if (fn->elide_args_loc >= 0 && i == (uint8_t)fn->elide_args_loc)
                continue;
            w2_local_get(eb, W2_L_T0);
            w2_local_get(eb, W2_L_REG(fn->arg_count + i));
            w2_i64_store(eb, (uint32_t)i * 8u);
        }
    }
}

/* Reload JS argument & local variable Wasm registers from wf->arg_buf & wf->var_buf. */
static void w2_emit_load_locals(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn)
{
    if (fn->arg_count > 0) {
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, arg_buf));
        w2_local_set(eb, W2_L_T0);
        for (uint8_t i = 0; i < fn->arg_count; i++) {
            w2_local_get(eb, W2_L_T0);
            w2_i64_load(eb, (uint32_t)i * 8u);
            w2_local_set(eb, W2_L_REG(i));
        }
    }
    if (fn->var_count > 0) {
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, var_buf));
        w2_local_set(eb, W2_L_T0);
        for (uint8_t i = 0; i < fn->var_count; i++) {
            w2_local_get(eb, W2_L_T0);
            w2_i64_load(eb, (uint32_t)i * 8u);
            w2_local_set(eb, W2_L_REG(fn->arg_count + i));
        }
    }
}

/* Flush stack slots `[0 .. depth)` from Wasm registers into `wf->stack_buf` and set `wf->cur_sp`
 * to `wf->stack_buf + sp_depth * 8`. (`already_flushed_from` allows call sites that already
 * wrote `[bslot .. sp_depth)` to avoid redundant stores!) */
static void w2_emit_flush_stack(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn, uint32_t copy_depth,
                                uint32_t sp_depth)
{
    w2_local_get(eb, W2_L_WF);
    w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, stack_buf));
    w2_local_set(eb, W2_L_T0);
    for (uint32_t k = 0; k < copy_depth; k++) {
        w2_local_get(eb, W2_L_T0);
        w2_local_get(eb, W2_L_REG(fn->stack_base + k));
        w2_i64_store(eb, k * 8u);
    }
    w2_local_get(eb, W2_L_WF);
    w2_local_get(eb, W2_L_T0);
    if (sp_depth > 0) {
        w2_i32_const(eb, (int32_t)(sp_depth * 8u));
        qjs_wb_u8(eb, 0x6a); /* i32.add */
    }
    w2_i32_store(eb, (uint32_t)offsetof(QJSWasmFrame, cur_sp));
}

static void w2_emit_deopt_return(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn, uint32_t bc_pc_off,
                                 uint32_t depth)
{
    w2_emit_sync_locals(eb, fn);
    w2_emit_flush_stack(eb, fn, depth, depth);
    w2_local_get(eb, W2_L_WF);
    w2_local_get(eb, W2_L_B);
    w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, byte_code_buf));
    if (bc_pc_off > 0) {
        w2_i32_const(eb, (int32_t)bc_pc_off);
        qjs_wb_u8(eb, 0x6a); /* i32.add */
    }
    w2_i32_store(eb, (uint32_t)offsetof(QJSWasmFrame, cur_pc));
    w2_i32_const(eb, QJS_WJIT_RET_DEOPT);
    w2_return(eb);
}

static void w2_emit_exc_return(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn, uint32_t copy_depth,
                               uint32_t sp_depth, uint32_t fallback_pc_off)
{
    w2_emit_sync_locals(eb, fn);
    w2_emit_flush_stack(eb, fn, copy_depth, sp_depth);
    /* wf->cur_pc = wf->sf->cur_pc ? wf->sf->cur_pc : (b->byte_code_buf + fallback_pc_off + 1) */
    w2_local_get(eb, W2_L_WF);
    w2_local_get(eb, W2_L_WF);
    w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, sf));
    w2_i32_load(eb, (uint32_t)offsetof(JSStackFrame, cur_pc));
    w2_local_tee(eb, W2_L_T1);
    w2_if_i32(eb);
    w2_local_get(eb, W2_L_T1);
    w2_else(eb);
    w2_local_get(eb, W2_L_B);
    w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, byte_code_buf));
    w2_i32_const(eb, (int32_t)(fallback_pc_off + 1u));
    qjs_wb_u8(eb, 0x6a);
    w2_end(eb);
    w2_i32_store(eb, (uint32_t)offsetof(QJSWasmFrame, cur_pc));
    w2_i32_const(eb, QJS_WJIT_RET_EXC);
    w2_return(eb);
}

/* Inline RC increment on `v_loc` (`i64` local). */
static void w2_emit_rc_inc(QJSWasmEmitBuf *eb, uint32_t v_loc)
{
    w2_local_get(eb, v_loc);
    w2_i64_const(eb, (int64_t)QJS_WASM_RC_MIN_VAL);
    qjs_wb_u8(eb, 0x5a); /* i64.ge_u */
    w2_if_void(eb);
    w2_local_get(eb, v_loc);
    qjs_wb_u8(eb, 0xa7); /* i32.wrap_i64 */
    if (qjs_wjit_layout.rc_off != 0) {
        w2_i32_const(eb, (int32_t)qjs_wjit_layout.rc_off);
        qjs_wb_u8(eb, 0x6a); /* i32.add */
    }
    w2_local_tee(eb, W2_L_T0);
    w2_local_get(eb, W2_L_T0);
    w2_i32_load(eb, 0u);
    w2_i32_const(eb, 1);
    qjs_wb_u8(eb, 0x6a); /* i32.add */
    w2_i32_store(eb, 0u);
    w2_end(eb);
}

/* Inline RC decrement on `v_loc` (`i64` local), calling `qjs_wjit_h_free_slow` only when `<= 0`. */
static void w2_emit_rc_dec(QJSWasmEmitBuf *eb, uint32_t v_loc)
{
    w2_local_get(eb, v_loc);
    w2_i64_const(eb, (int64_t)QJS_WASM_RC_MIN_VAL);
    qjs_wb_u8(eb, 0x5a); /* i64.ge_u */
    w2_if_void(eb);
    w2_local_get(eb, v_loc);
    qjs_wb_u8(eb, 0xa7); /* i32.wrap_i64 */
    if (qjs_wjit_layout.rc_off != 0) {
        w2_i32_const(eb, (int32_t)qjs_wjit_layout.rc_off);
        qjs_wb_u8(eb, 0x6a); /* i32.add */
    }
    w2_local_tee(eb, W2_L_T0);
    w2_local_get(eb, W2_L_T0);
    w2_i32_load(eb, 0u);
    w2_i32_const(eb, 1);
    qjs_wb_u8(eb, 0x6b); /* i32.sub */
    w2_local_tee(eb, W2_L_T1);
    w2_i32_store(eb, 0u);
    w2_local_get(eb, W2_L_T1);
    w2_i32_const(eb, 0);
    qjs_wb_u8(eb, 0x4c); /* i32.le_s */
    w2_if_void(eb);
    w2_local_get(eb, W2_L_WF);
    w2_local_get(eb, v_loc);
    w2_call_helper(eb, WJIT_H_IDX_FREE_SLOW, W2_TY_I32_I64_TO_VOID);
    w2_end(eb);
    w2_end(eb);
}

/* Store `val_loc` (`i64` local) into `raw_dst`, freeing old value of `dst` if `OVERWR` is set.
 * Safe even when `val_loc == W2_L_REG(raw_dst)` if caller writes to `W2_L_V0` first! */
static void w2_emit_store_dst_from_v0(QJSWasmEmitBuf *eb, uint8_t raw_dst)
{
    uint32_t dloc = W2_L_REG(raw_dst);
    if (raw_dst & QJS_WJIT_REG_OVERWR) {
        w2_local_get(eb, dloc);
        w2_local_set(eb, W2_L_V2);
        w2_local_get(eb, W2_L_V0);
        w2_local_set(eb, dloc);
        w2_emit_rc_dec(eb, W2_L_V2);
    } else {
        w2_local_get(eb, W2_L_V0);
        w2_local_set(eb, dloc);
    }
}

/* Push `1` (`i32`) if `v_loc` is `int32` OR `float64`, and convert its numeric value into `d_loc` (`f64`).
 * Leaves `i32` (`1` = numeric, `0` = non-numeric) on Wasm stack! */
static void w2_emit_try_unbox_num(QJSWasmEmitBuf *eb, uint32_t v_loc, uint32_t d_loc)
{
    w2_local_get(eb, v_loc);
    w2_i64_const(eb, 32);
    qjs_wb_u8(eb, 0x88); /* i64.shr_u */
    qjs_wb_u8(eb, 0xa7); /* i32.wrap_i64 -> tag */
    w2_local_tee(eb, W2_L_T0);
    qjs_wb_u8(eb, 0x45); /* i32.eqz (JS_TAG_INT == 0) */
    w2_if_i32(eb);
    w2_local_get(eb, v_loc);
    qjs_wb_u8(eb, 0xa7); /* i32.wrap_i64 */
    qjs_wb_u8(eb, 0xb7); /* f64.convert_i32_s */
    w2_local_set(eb, d_loc);
    w2_i32_const(eb, 1);
    w2_else(eb);
    w2_local_get(eb, W2_L_T0);
    w2_i32_const(eb, 9);
    qjs_wb_u8(eb, 0x6a); /* tag + 9 */
    w2_i32_const(eb, 17);
    qjs_wb_u8(eb, 0x4f); /* i32.ge_u (JS_TAG_IS_FLOAT64) */
    w2_if_i32(eb);
    w2_local_get(eb, v_loc);
    w2_i64_const(eb, (int64_t)((uint64_t)JS_FLOAT64_TAG_ADDEND << 32));
    qjs_wb_u8(eb, 0x7c); /* i64.add */
    qjs_wb_u8(eb, 0xbf); /* f64.reinterpret_i64 */
    w2_local_set(eb, d_loc);
    w2_i32_const(eb, 1);
    w2_else(eb);
    w2_i32_const(eb, 0);
    w2_end(eb);
    w2_end(eb);
}

/* Box `d_loc` (`f64`) into `JSValue` (`i64` left on Wasm stack) matching `__JS_NewFloat64`. */
static void w2_emit_box_f64(QJSWasmEmitBuf *eb, uint32_t d_loc)
{
    w2_local_get(eb, d_loc);
    qjs_wb_u8(eb, 0xbd); /* i64.reinterpret_f64 */
    w2_local_tee(eb, W2_L_V1);
    w2_i64_const(eb, INT64_C(0x7fffffffffffffff));
    qjs_wb_u8(eb, 0x83); /* i64.and */
    w2_i64_const(eb, INT64_C(0x7ff0000000000000));
    qjs_wb_u8(eb, 0x56); /* i64.gt_u (is NaN) */
    w2_if_i64(eb);
    w2_i64_const(eb, (int64_t)JS_NAN);
    w2_else(eb);
    w2_local_get(eb, W2_L_V1);
    w2_i64_const(eb, (int64_t)((uint64_t)JS_FLOAT64_TAG_ADDEND << 32));
    qjs_wb_u8(eb, 0x7d); /* i64.sub */
    w2_end(eb);
}

/* Backedge interrupt poll before jumping to loop header `target_bb`. */
static void w2_emit_backedge_poll(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn, uint16_t target_bb)
{
    uint32_t tgt_pc_off = fn->bbs[target_bb].bc_start;
    uint32_t tgt_depth = fn->bbs[target_bb].entry_depth;
    w2_local_get(eb, W2_L_CTX);
    w2_local_get(eb, W2_L_CTX);
    w2_i32_load(eb, (uint32_t)offsetof(JSContext, interrupt_counter));
    w2_i32_const(eb, 1);
    qjs_wb_u8(eb, 0x6b); /* i32.sub */
    w2_local_tee(eb, W2_L_T0);
    w2_i32_store(eb, (uint32_t)offsetof(JSContext, interrupt_counter));
    w2_local_get(eb, W2_L_T0);
    w2_i32_const(eb, 0);
    qjs_wb_u8(eb, 0x4c); /* i32.le_s */
    w2_if_void(eb);
    w2_emit_sync_locals(eb, fn);
    w2_local_get(eb, W2_L_WF);
    w2_i32_const(eb, (int32_t)tgt_pc_off);
    w2_call_helper(eb, WJIT_H_IDX_POLL, W2_TY_I32_I32_TO_I32);
    w2_local_tee(eb, W2_L_T0);
    w2_if_void(eb);
    w2_local_get(eb, W2_L_T0);
    w2_i32_const(eb, QJS_WJIT_RET_EXC);
    qjs_wb_u8(eb, 0x46); /* i32.eq */
    w2_if_void(eb);
    w2_emit_flush_stack(eb, fn, tgt_depth, tgt_depth);
    w2_i32_const(eb, QJS_WJIT_RET_EXC);
    w2_return(eb);
    w2_end(eb);
    /* Preserve any SetFrameVar edits made in wf->var_buf during on_pause! */
    w2_emit_flush_stack(eb, fn, tgt_depth, tgt_depth);
    w2_local_get(eb, W2_L_WF);
    w2_local_get(eb, W2_L_B);
    w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, byte_code_buf));
    if (tgt_pc_off > 0) {
        w2_i32_const(eb, (int32_t)tgt_pc_off);
        qjs_wb_u8(eb, 0x6a);
    }
    w2_i32_store(eb, (uint32_t)offsetof(QJSWasmFrame, cur_pc));
    w2_i32_const(eb, QJS_WJIT_RET_DEBUG_DEOPT);
    w2_return(eb);
#ifdef QJS_DEBUGGER
    w2_else(eb);
    w2_emit_load_locals(eb, fn);
#endif
    w2_end(eb);
    w2_end(eb);
}

/* Control-flow scope tracker for Mode A (Structured Loop-Tree) and Mode B (br_table fallback). */
typedef struct QJSW2Scope {
    uint8_t is_loop; /* 0 = forward block targeting bb_idx, 1 = backward loop at bb_idx */
    uint16_t bb_idx;
} QJSW2Scope;

typedef struct QJSW2CtrlCtx {
    bool use_dispatch;
    QJSW2Scope stack[QJS_WJIT_MAX_BLOCKS * 2];
    int32_t depth;
    bool failed;
} QJSW2CtrlCtx;

static int32_t w2_find_branch_depth(QJSW2CtrlCtx *cc, uint16_t cur_bb, uint16_t target_bb,
                                    int32_t extra_ifs)
{
    uint8_t want_loop = (target_bb <= cur_bb) ? 1u : 0u;
    for (int32_t i = cc->depth - 1; i >= 0; i--) {
        if (cc->stack[i].is_loop == want_loop && cc->stack[i].bb_idx == target_bb)
            return (cc->depth - 1 - i) + extra_ifs;
    }
    cc->failed = true;
    return 0;
}

static void w2_emit_jump_to_bb(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn, QJSW2CtrlCtx *cc,
                               uint16_t cur_bb, uint16_t target_bb, int32_t extra_ifs)
{
    if (target_bb <= cur_bb)
        w2_emit_backedge_poll(eb, fn, target_bb);
    if (!cc->use_dispatch) {
        int32_t d = w2_find_branch_depth(cc, cur_bb, target_bb, extra_ifs);
        w2_br(eb, (uint32_t)d);
    } else {
        w2_i32_const(eb, (int32_t)target_bb);
        w2_local_set(eb, W2_L_T2);
        /* In Mode B, `(fn->bb_count - 1 - cur_bb)` forward BB blocks remain open inside dispatch loop! */
        w2_br(eb, (uint32_t)(fn->bb_count - 1u - cur_bb) + (uint32_t)extra_ifs);
    }
}

/* Emit one Register-IR instruction into `eb`. */
static void w2_emit_ir_inst(QJSWasmEmitBuf *eb, const QJSWjitFunc *fn, QJSW2CtrlCtx *cc,
                            uint16_t cur_bb, uint16_t ir_idx)
{
    QJSWjitInst ins = fn->ir[ir_idx];
    uint32_t pm = fn->pc_map[ir_idx];
    uint32_t pc_off = QJS_WJIT_PCMAP_PC(pm);
    uint32_t depth = QJS_WJIT_PCMAP_DEPTH(pm);
    uint32_t fl = QJS_WJIT_PCMAP_FLAGS(pm);

    switch (ins.op) {
    case WJIT_OP_NOP:
        break;
    case WJIT_OP_DEBUGGER: {
#ifdef QJS_DEBUGGER
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, rt));
        w2_i32_load(eb, (uint32_t)offsetof(JSRuntime, debugger));
        w2_local_tee(eb, W2_L_T0);
        w2_if_void(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(QJSDebugHostHead, active_session));
        w2_if_void(eb);
        w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)(pc_off | 0x80000000u));
        w2_call_helper(eb, WJIT_H_IDX_POLL, W2_TY_I32_I32_TO_I32);
        w2_local_tee(eb, W2_L_T1);
        w2_if_void(eb);
        w2_local_get(eb, W2_L_T1);
        w2_i32_const(eb, QJS_WJIT_RET_EXC);
        qjs_wb_u8(eb, 0x46);
        w2_if_void(eb);
        w2_emit_flush_stack(eb, fn, depth, depth);
        w2_i32_const(eb, QJS_WJIT_RET_EXC);
        w2_return(eb);
        w2_end(eb);
        w2_emit_flush_stack(eb, fn, depth, depth);
        w2_local_get(eb, W2_L_WF);
        w2_local_get(eb, W2_L_B);
        w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, byte_code_buf));
        w2_i32_const(eb, (int32_t)(pc_off + 1u));
        qjs_wb_u8(eb, 0x6a);
        w2_i32_store(eb, (uint32_t)offsetof(QJSWasmFrame, cur_pc));
        w2_i32_const(eb, QJS_WJIT_RET_DEBUG_DEOPT);
        w2_return(eb);
        w2_else(eb);
        w2_emit_load_locals(eb, fn);
        w2_end(eb);
        w2_end(eb);
        w2_end(eb);
#endif
        break;
    }
    case WJIT_OP_MOV: {
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        break;
    }
    case WJIT_OP_MOV_DUP: {
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_local_set(eb, W2_L_V0);
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        break;
    }
    case WJIT_OP_FREE_REG: {
        w2_emit_rc_dec(eb, W2_L_REG(ins.s1));
        break;
    }
    case WJIT_OP_CONST_I32: {
        w2_i64_const(eb, (int64_t)(uint64_t)(uint32_t)ins.imm);
        if (ins.dst & QJS_WJIT_REG_OVERWR) {
            w2_local_set(eb, W2_L_V0);
            w2_emit_store_dst_from_v0(eb, ins.dst);
        } else {
            w2_local_set(eb, W2_L_REG(ins.dst));
        }
        break;
    }
    case WJIT_OP_CONST_TAG: {
        uint64_t cval = (uint64_t)JS_MKVAL((int32_t)ins.imm, (int32_t)ins.s2);
        w2_i64_const(eb, (int64_t)cval);
        if (ins.dst & QJS_WJIT_REG_OVERWR) {
            w2_local_set(eb, W2_L_V0);
            w2_emit_store_dst_from_v0(eb, ins.dst);
        } else {
            w2_local_set(eb, W2_L_REG(ins.dst));
        }
        break;
    }
    case WJIT_OP_CONST_CPOOL: {
        if (ins.s1) {
            w2_i64_const(eb, (int64_t)fn->imm64_pool[ins.imm]);
            w2_local_set(eb, W2_L_V0);
        } else {
            w2_local_get(eb, W2_L_B);
            w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, cpool));
            w2_i64_load(eb, ins.imm * 8u);
            w2_local_set(eb, W2_L_V0);
            w2_emit_rc_inc(eb, W2_L_V0);
        }
        w2_emit_store_dst_from_v0(eb, ins.dst);
        break;
    }
    case WJIT_OP_PUSH_THIS: {
        w2_local_get(eb, W2_L_WF);
        w2_i64_load(eb, (uint32_t)offsetof(QJSWasmFrame, this_obj));
        w2_local_set(eb, W2_L_V0);
        if (!fn->b->is_strict_mode) {
            w2_local_get(eb, W2_L_V0);
            w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
            qjs_wb_u8(eb, 0x54); /* i64.lt_u (not JS_TAG_OBJECT) */
            w2_if_void(eb);
            w2_emit_deopt_return(eb, fn, pc_off, depth);
            w2_end(eb);
        }
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_local_get(eb, W2_L_V0);
        w2_local_set(eb, W2_L_REG(ins.dst));
        break;
    }
    case WJIT_OP_GET_LOC_CHK: {
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_local_tee(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_UNINITIALIZED);
        qjs_wb_u8(eb, 0x51); /* i64.eq */
        w2_if_void(eb);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)WJIT_OP_GET_LOC_CHK);
        w2_i64_const(eb, 0);
        w2_i64_const(eb, (int64_t)ins.imm);
        w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
        qjs_wb_u8(eb, 0x1a); /* drop */
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_local_get(eb, W2_L_V0);
        w2_local_set(eb, W2_L_REG(ins.dst));
        break;
    }
    case WJIT_OP_PUT_LOC_CHK: {
        w2_local_get(eb, W2_L_REG(ins.dst));
        w2_i64_const(eb, (int64_t)JS_UNINITIALIZED);
        qjs_wb_u8(eb, 0x51); /* i64.eq */
        w2_if_void(eb);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)WJIT_OP_PUT_LOC_CHK);
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_i64_const(eb, (int64_t)ins.imm);
        w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
        qjs_wb_u8(eb, 0x1a); /* drop */
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        break;
    }
    case WJIT_OP_GET_VAR_REF: {
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, var_refs));
        w2_i32_load(eb, ins.imm * 4u);
        w2_i32_load(eb, (uint32_t)offsetof(JSVarRef, pvalue));
        w2_i64_load(eb, 0u);
        w2_local_set(eb, W2_L_V0);
        if (ins.s2) {
            w2_local_get(eb, W2_L_V0);
            w2_i64_const(eb, (int64_t)JS_UNINITIALIZED);
            qjs_wb_u8(eb, 0x51);
            w2_if_void(eb);
            w2_local_get(eb, W2_L_WF);
            w2_i32_const(eb, (int32_t)pc_off);
            w2_i32_const(eb, (int32_t)WJIT_OP_GET_VAR_REF);
            w2_i64_const(eb, 0);
            w2_i64_const(eb, (int64_t)ins.imm);
            w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
            qjs_wb_u8(eb, 0x1a);
            w2_emit_exc_return(eb, fn, depth, depth, pc_off);
            w2_end(eb);
        }
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        break;
    }
    case WJIT_OP_PUT_VAR_REF: {
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, var_refs));
        w2_i32_load(eb, ins.imm * 4u);
        w2_i32_load(eb, (uint32_t)offsetof(JSVarRef, pvalue));
        w2_local_tee(eb, W2_L_T2);
        w2_i64_load(eb, 0u);
        w2_local_set(eb, W2_L_V2); /* old_v */
        if (ins.s2 & 1u) {
            w2_local_get(eb, W2_L_V2);
            w2_i64_const(eb, (int64_t)JS_UNINITIALIZED);
            qjs_wb_u8(eb, 0x51);
            w2_if_void(eb);
            w2_local_get(eb, W2_L_WF);
            w2_i32_const(eb, (int32_t)pc_off);
            w2_i32_const(eb, (int32_t)WJIT_OP_PUT_VAR_REF);
            w2_local_get(eb, W2_L_REG(ins.s1));
            w2_i64_const(eb, (int64_t)ins.imm);
            w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
            qjs_wb_u8(eb, 0x1a);
            w2_emit_exc_return(eb, fn, depth, depth, pc_off);
            w2_end(eb);
        }
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_local_set(eb, W2_L_V0);
        if (ins.s2 & 2u)
            w2_emit_rc_inc(eb, W2_L_V0);
        w2_local_get(eb, W2_L_T2);
        w2_local_get(eb, W2_L_V0);
        w2_i64_store(eb, 0u);
        w2_emit_rc_dec(eb, W2_L_V2);
        break;
    }
    case WJIT_OP_CLOSE_LOC: {
        w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)ins.imm);
        w2_call_helper(eb, WJIT_H_IDX_CLOSE_LOC, W2_TY_I32_I32_TO_I32);
        qjs_wb_u8(eb, 0x1a);
        w2_emit_load_locals(eb, fn);
        break;
    }

    /* Fast in-register local increment / decrement */
    case WJIT_OP_INC_LOC:
    case WJIT_OP_DEC_LOC: {
        uint32_t lreg = W2_L_REG(ins.dst);
        int32_t bound = (ins.op == WJIT_OP_INC_LOC) ? INT32_MAX : INT32_MIN;
        w2_local_get(eb, lreg);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54); /* i64.lt_u (is_int) */
        w2_local_get(eb, lreg);
        qjs_wb_u8(eb, 0xa7); /* i32.wrap_i64 */
        w2_local_tee(eb, W2_L_T0);
        w2_i32_const(eb, bound);
        qjs_wb_u8(eb, 0x47); /* i32.ne */
        qjs_wb_u8(eb, 0x71); /* i32.and */
        w2_if_void(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_const(eb, 1);
        qjs_wb_u8(eb, (ins.op == WJIT_OP_INC_LOC) ? 0x6a : 0x6b);
        qjs_wb_u8(eb, 0xad); /* i64.extend_i32_u */
        w2_local_set(eb, lreg);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)(((ins.op == WJIT_OP_INC_LOC) ? WJIT_OP_INC : WJIT_OP_DEC) |
                                   (QJS_WJIT_F_BORROW_S1 << 8)));
        w2_local_get(eb, lreg);
        w2_i64_const(eb, 0);
        w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }

    /* Binary arithmetic: ADD, SUB, MUL, DIV, MOD */
    case WJIT_OP_ADD:
    case WJIT_OP_SUB:
    case WJIT_OP_MUL: {
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0x84); /* i64.or */
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54); /* i64.lt_u (is_both_int) */
        w2_if_void(eb);
        /* Both operands are int32! Extend signed to i64 and check 32-bit range */
        w2_local_get(eb, r1);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T0);
        qjs_wb_u8(eb, 0xac); /* i64.extend_i32_s */
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T1);
        qjs_wb_u8(eb, 0xac); /* i64.extend_i32_s */
        qjs_wb_u8(eb, (ins.op == WJIT_OP_ADD) ? 0x7c : (ins.op == WJIT_OP_SUB) ? 0x7d : 0x7e);
        w2_local_tee(eb, W2_L_V1);
        /* Check (int64_t)(int32_t)v1 == v1 (and for MUL: !(v1 == 0 && (t0 | t1) < 0)) */
        w2_local_get(eb, W2_L_V1);
        qjs_wb_u8(eb, 0xa7);
        qjs_wb_u8(eb, 0xac);
        qjs_wb_u8(eb, 0x51); /* i64.eq */
        if (ins.op == WJIT_OP_MUL) {
            w2_local_get(eb, W2_L_V1);
            w2_i64_const(eb, 0);
            qjs_wb_u8(eb, 0x52); /* v1 != 0 */
            w2_local_get(eb, W2_L_T0);
            w2_local_get(eb, W2_L_T1);
            qjs_wb_u8(eb, 0x72); /* t0 | t1 */
            w2_i32_const(eb, 0);
            qjs_wb_u8(eb, 0x4e); /* >= 0 */
            qjs_wb_u8(eb, 0x72); /* i32.or */
            qjs_wb_u8(eb, 0x71); /* i32.and */
        }
        w2_if_i64(eb);
        w2_local_get(eb, W2_L_V1);
        qjs_wb_u8(eb, 0xa7);
        qjs_wb_u8(eb, 0xad); /* i64.extend_i32_u */
        w2_else(eb);
        if (ins.op == WJIT_OP_MUL) {
            w2_local_get(eb, W2_L_T0);
            qjs_wb_u8(eb, 0xb7);
            w2_local_get(eb, W2_L_T1);
            qjs_wb_u8(eb, 0xb7);
            qjs_wb_u8(eb, 0xa2); /* f64.mul (preserves -0.0!) */
        } else {
            w2_local_get(eb, W2_L_V1);
            qjs_wb_u8(eb, 0xb9); /* f64.convert_i64_s */
        }
        w2_local_set(eb, W2_L_D0);
        w2_emit_box_f64(eb, W2_L_D0);
        w2_end(eb);
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        /* Try float64 / mixed int+float64 fast path */
        w2_emit_try_unbox_num(eb, r1, W2_L_D0);
        w2_if_i32(eb);
        w2_emit_try_unbox_num(eb, r2, W2_L_D1);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_if_void(eb);
        w2_local_get(eb, W2_L_D0);
        w2_local_get(eb, W2_L_D1);
        qjs_wb_u8(eb, (ins.op == WJIT_OP_ADD) ? 0xa0 : (ins.op == WJIT_OP_SUB) ? 0xa1 : 0xa2);
        w2_local_set(eb, W2_L_D0);
        w2_emit_box_f64(eb, W2_L_D0);
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        /* Slow path (string concat / BigInt / valueOf) */
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((ins.imm & 0xffu) | (fl << 8)));
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        w2_end(eb);
        break;
    }

    case WJIT_OP_ADD_I32_WRAP:
    case WJIT_OP_SUB_I32_WRAP:
    case WJIT_OP_MUL_I32_WRAP: {
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0x84);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54);
        w2_if_i32(eb);
        if (ins.op != WJIT_OP_MUL_I32_WRAP) {
            w2_local_get(eb, r1);
            qjs_wb_u8(eb, 0xa7);
            w2_local_get(eb, r2);
            qjs_wb_u8(eb, 0xa7);
            qjs_wb_u8(eb, (ins.op == WJIT_OP_ADD_I32_WRAP) ? 0x6a : 0x6b);
            qjs_wb_u8(eb, 0xad);
            w2_local_set(eb, W2_L_V0);
            w2_i32_const(eb, 1);
        } else {
            w2_local_get(eb, r1);
            qjs_wb_u8(eb, 0xa7);
            qjs_wb_u8(eb, 0xac);
            w2_local_get(eb, r2);
            qjs_wb_u8(eb, 0xa7);
            qjs_wb_u8(eb, 0xac);
            qjs_wb_u8(eb, 0x7e); /* i64.mul */
            w2_local_tee(eb, W2_L_V1);
            w2_i64_const(eb, INT64_C(1) << 53);
            qjs_wb_u8(eb, 0x7c);
            w2_i64_const(eb, INT64_C(1) << 54);
            qjs_wb_u8(eb, 0x58); /* i64.le_u */
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_V1);
            qjs_wb_u8(eb, 0xa7);
            qjs_wb_u8(eb, 0xad);
            w2_local_set(eb, W2_L_V0);
            w2_i32_const(eb, 1);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
        }
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);

        w2_if_void(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((ins.imm & 0xffu) | (fl << 8)));
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }

    case WJIT_OP_DIV: {
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        w2_emit_try_unbox_num(eb, r1, W2_L_D0);
        w2_if_i32(eb);
        w2_emit_try_unbox_num(eb, r2, W2_L_D1);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_if_void(eb);
        w2_local_get(eb, W2_L_D0);
        w2_local_get(eb, W2_L_D1);
        qjs_wb_u8(eb, 0xa3); /* f64.div */
        w2_local_tee(eb, W2_L_D0);
        /* Fast exact int32 canonicalization (`js_number`): -2^31 <= d0 <= 2^31-1 && non-(-0.0) */
        w2_f64_const(eb, -2147483648.0);
        qjs_wb_u8(eb, 0x66); /* f64.ge */
        w2_local_get(eb, W2_L_D0);
        w2_f64_const(eb, 2147483647.0);
        qjs_wb_u8(eb, 0x65); /* f64.le */
        qjs_wb_u8(eb, 0x71); /* i32.and */
        w2_if_i64(eb);
        w2_local_get(eb, W2_L_D0);
        qjs_wb_u8(eb, 0xaa); /* i32.trunc_f64_s */
        w2_local_tee(eb, W2_L_T0);
        qjs_wb_u8(eb, 0xb7); /* f64.convert_i32_s */
        w2_local_get(eb, W2_L_D0);
        qjs_wb_u8(eb, 0x61); /* f64.eq */
        w2_local_get(eb, W2_L_T0);
        w2_i32_const(eb, 0);
        qjs_wb_u8(eb, 0x47); /* t0 != 0 */
        w2_local_get(eb, W2_L_D0);
        qjs_wb_u8(eb, 0xbd);
        w2_i64_const(eb, 0);
        qjs_wb_u8(eb, 0x59); /* i64.ge_s (not -0.0) */
        qjs_wb_u8(eb, 0x72); /* i32.or */
        qjs_wb_u8(eb, 0x71); /* i32.and */
        w2_if_i64(eb);
        w2_local_get(eb, W2_L_T0);
        qjs_wb_u8(eb, 0xad); /* i64.extend_i32_u */
        w2_else(eb);
        w2_emit_box_f64(eb, W2_L_D0);
        w2_end(eb);
        w2_else(eb);
        w2_emit_box_f64(eb, W2_L_D0);
        w2_end(eb);
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((ins.imm & 0xffu) | (fl << 8)));
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }

    case WJIT_OP_MOD: {
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0x84);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54);
        w2_if_i32(eb);
        w2_local_get(eb, r1);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T0);
        w2_i32_const(eb, 0);
        qjs_wb_u8(eb, 0x4e); /* t0 >= 0 */
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T1);
        w2_i32_const(eb, 0);
        qjs_wb_u8(eb, 0x4a); /* t1 > 0 */
        qjs_wb_u8(eb, 0x71);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_if_void(eb);
        w2_local_get(eb, W2_L_T0);
        w2_local_get(eb, W2_L_T1);
        qjs_wb_u8(eb, 0x6f); /* i32.rem_s */
        qjs_wb_u8(eb, 0xad);
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((ins.imm & 0xffu) | (fl << 8)));
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }

    /* Bitwise & shifts */
    case WJIT_OP_AND:
    case WJIT_OP_OR:
    case WJIT_OP_XOR:
    case WJIT_OP_SHL:
    case WJIT_OP_SAR:
    case WJIT_OP_SHR: {
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0x84);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54); /* is_both_int */
        w2_if_void(eb);
        w2_local_get(eb, r1);
        qjs_wb_u8(eb, 0xa7);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0xa7);
        if (ins.op == WJIT_OP_SHL || ins.op == WJIT_OP_SAR || ins.op == WJIT_OP_SHR) {
            w2_i32_const(eb, 31);
            qjs_wb_u8(eb, 0x71);
        }
        if (ins.op == WJIT_OP_SHR) {
            qjs_wb_u8(eb, 0x76); /* i32.shr_u */
            w2_local_tee(eb, W2_L_T0);
            w2_i32_const(eb, 0);
            qjs_wb_u8(eb, 0x4e); /* >= 0 */
            w2_if_i64(eb);
            w2_local_get(eb, W2_L_T0);
            qjs_wb_u8(eb, 0xad);
            w2_else(eb);
            w2_local_get(eb, W2_L_T0);
            qjs_wb_u8(eb, 0xb8); /* f64.convert_i32_u */
            w2_local_set(eb, W2_L_D0);
            w2_emit_box_f64(eb, W2_L_D0);
            w2_end(eb);
        } else {
            uint8_t bop = (ins.op == WJIT_OP_AND)   ? 0x71
                          : (ins.op == WJIT_OP_OR)  ? 0x72
                          : (ins.op == WJIT_OP_XOR) ? 0x73
                          : (ins.op == WJIT_OP_SHL) ? 0x74
                                                    : 0x75;
            qjs_wb_u8(eb, bop);
            qjs_wb_u8(eb, 0xad);
        }
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((ins.imm & 0xffu) | (fl << 8)));
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }

    case WJIT_OP_POW:
    case WJIT_OP_IN:
    case WJIT_OP_INSTANCEOF:
    case WJIT_OP_EQ:
    case WJIT_OP_NEQ: {
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        if (ins.op == WJIT_OP_EQ || ins.op == WJIT_OP_NEQ) {
            w2_local_get(eb, r1);
            w2_local_get(eb, r2);
            qjs_wb_u8(eb, 0x84);
            w2_i64_const(eb, INT64_C(0x100000000));
            qjs_wb_u8(eb, 0x54);
            w2_if_void(eb);
            w2_i64_const(eb, (int64_t)JS_MKVAL(JS_TAG_BOOL, 0));
            w2_local_get(eb, r1);
            qjs_wb_u8(eb, 0xa7);
            w2_local_get(eb, r2);
            qjs_wb_u8(eb, 0xa7);
            qjs_wb_u8(eb, (ins.op == WJIT_OP_EQ) ? 0x46 : 0x47);
            qjs_wb_u8(eb, 0xad);
            qjs_wb_u8(eb, 0x84); /* JS_MKVAL(JS_TAG_BOOL, cond) */
            w2_local_set(eb, W2_L_V0);
            w2_emit_store_dst_from_v0(eb, ins.dst);
            w2_else(eb);
        }
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((ins.imm & 0xffu) | (fl << 8)));
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        if (ins.op == WJIT_OP_EQ || ins.op == WJIT_OP_NEQ)
            w2_end(eb);
        break;
    }

    /* Value comparisons */
    case WJIT_OP_LT:
    case WJIT_OP_LTE:
    case WJIT_OP_GT:
    case WJIT_OP_GTE:
    case WJIT_OP_STRICT_EQ:
    case WJIT_OP_STRICT_NEQ: {
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        uint8_t icop = (ins.op == WJIT_OP_LT)          ? 0x48
                       : (ins.op == WJIT_OP_LTE)       ? 0x4c
                       : (ins.op == WJIT_OP_GT)        ? 0x4a
                       : (ins.op == WJIT_OP_GTE)       ? 0x4e
                       : (ins.op == WJIT_OP_STRICT_EQ) ? 0x46
                                                       : 0x47;
        uint8_t fcop = (ins.op == WJIT_OP_LT)          ? 0x63
                       : (ins.op == WJIT_OP_LTE)       ? 0x65
                       : (ins.op == WJIT_OP_GT)        ? 0x64
                       : (ins.op == WJIT_OP_GTE)       ? 0x66
                       : (ins.op == WJIT_OP_STRICT_EQ) ? 0x61
                                                       : 0x62;
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0x84);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54);
        w2_if_void(eb);
        w2_i64_const(eb, (int64_t)JS_MKVAL(JS_TAG_BOOL, 0));
        w2_local_get(eb, r1);
        qjs_wb_u8(eb, 0xa7);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0xa7);
        qjs_wb_u8(eb, icop);
        qjs_wb_u8(eb, 0xad);
        qjs_wb_u8(eb, 0x84);
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        w2_emit_try_unbox_num(eb, r1, W2_L_D0);
        w2_if_i32(eb);
        w2_emit_try_unbox_num(eb, r2, W2_L_D1);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_if_void(eb);
        w2_i64_const(eb, (int64_t)JS_MKVAL(JS_TAG_BOOL, 0));
        w2_local_get(eb, W2_L_D0);
        w2_local_get(eb, W2_L_D1);
        qjs_wb_u8(eb, fcop);
        qjs_wb_u8(eb, 0xad);
        qjs_wb_u8(eb, 0x84);
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((ins.imm & 0xffu) | (fl << 8)));
        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        w2_end(eb);
        break;
    }

    /* Unary operations & predicates */
    case WJIT_OP_NOT:
    case WJIT_OP_NEG:
    case WJIT_OP_PLUS:
    case WJIT_OP_INC:
    case WJIT_OP_DEC:
    case WJIT_OP_LNOT:
    case WJIT_OP_TYPEOF:
    case WJIT_OP_TYPEOF_IS_UNDEF:
    case WJIT_OP_TYPEOF_IS_FUNC:
    case WJIT_OP_TO_OBJECT:
    case WJIT_OP_CHECK_OBJ:
    case WJIT_OP_TO_PROPKEY:
    case WJIT_OP_NEW_OBJECT:
    case WJIT_OP_FCLOSURE:
    case WJIT_OP_SPECIAL_OBJ: {
        uint32_t r1 = W2_L_REG(ins.s1);
        bool has_fast = (ins.op == WJIT_OP_NOT || ins.op == WJIT_OP_NEG || ins.op == WJIT_OP_LNOT);
        if (ins.op == WJIT_OP_NOT) {
            w2_local_get(eb, r1);
            w2_i64_const(eb, INT64_C(0x100000000));
            qjs_wb_u8(eb, 0x54);
            w2_if_void(eb);
            w2_local_get(eb, r1);
            qjs_wb_u8(eb, 0xa7);
            w2_i32_const(eb, -1);
            qjs_wb_u8(eb, 0x73); /* ~x */
            qjs_wb_u8(eb, 0xad);
            w2_local_set(eb, W2_L_V0);
            w2_emit_store_dst_from_v0(eb, ins.dst);
            w2_else(eb);
        } else if (ins.op == WJIT_OP_NEG) {
            w2_local_get(eb, r1);
            w2_i64_const(eb, INT64_C(0x100000000));
            qjs_wb_u8(eb, 0x54);
            w2_local_get(eb, r1);
            qjs_wb_u8(eb, 0xa7);
            w2_local_tee(eb, W2_L_T0);
            w2_i32_const(eb, 0);
            qjs_wb_u8(eb, 0x47);
            qjs_wb_u8(eb, 0x71);
            w2_local_get(eb, W2_L_T0);
            w2_i32_const(eb, INT32_MIN);
            qjs_wb_u8(eb, 0x47);
            qjs_wb_u8(eb, 0x71);
            w2_if_void(eb);
            w2_i32_const(eb, 0);
            w2_local_get(eb, W2_L_T0);
            qjs_wb_u8(eb, 0x6b);
            qjs_wb_u8(eb, 0xad);
            w2_local_set(eb, W2_L_V0);
            w2_emit_store_dst_from_v0(eb, ins.dst);
            w2_else(eb);
        } else if (ins.op == WJIT_OP_LNOT) {
            w2_local_get(eb, r1);
            w2_i64_const(eb, 32);
            qjs_wb_u8(eb, 0x88);
            qjs_wb_u8(eb, 0xa7);
            w2_i32_const(eb, JS_TAG_UNDEFINED);
            qjs_wb_u8(eb, 0x4d); /* tag <= JS_TAG_UNDEFINED (unsigned) */
            w2_if_void(eb);
            w2_i64_const(eb, (int64_t)JS_MKVAL(JS_TAG_BOOL, 0));
            w2_local_get(eb, r1);
            qjs_wb_u8(eb, 0xa7);
            qjs_wb_u8(eb, 0x45); /* i32.eqz */
            qjs_wb_u8(eb, 0xad);
            qjs_wb_u8(eb, 0x84);
            w2_local_set(eb, W2_L_V0);
            w2_emit_store_dst_from_v0(eb, ins.dst);
            w2_else(eb);
        }
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((uint32_t)ins.op | (fl << 8)));
        if (ins.op == WJIT_OP_NEW_OBJECT || ins.op == WJIT_OP_FCLOSURE ||
            ins.op == WJIT_OP_SPECIAL_OBJ)
            w2_i64_const(eb, 0);
        else
            w2_local_get(eb, r1);
        w2_i64_const(eb, (int64_t)ins.imm);
        w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        if (has_fast)
            w2_end(eb);
        break;
    }

    case WJIT_OP_IS_UNDEF:
    case WJIT_OP_IS_NULL:
    case WJIT_OP_IS_UNDEF_OR_NULL: {
        uint32_t r1 = W2_L_REG(ins.s1);
        w2_i64_const(eb, (int64_t)JS_MKVAL(JS_TAG_BOOL, 0));
        if (ins.op == WJIT_OP_IS_UNDEF) {
            w2_local_get(eb, r1);
            w2_i64_const(eb, (int64_t)JS_UNDEFINED);
            qjs_wb_u8(eb, 0x51);
        } else if (ins.op == WJIT_OP_IS_NULL) {
            w2_local_get(eb, r1);
            w2_i64_const(eb, (int64_t)JS_NULL);
            qjs_wb_u8(eb, 0x51);
        } else {
            w2_local_get(eb, r1);
            w2_i64_const(eb, (int64_t)JS_UNDEFINED);
            qjs_wb_u8(eb, 0x51);
            w2_local_get(eb, r1);
            w2_i64_const(eb, (int64_t)JS_NULL);
            qjs_wb_u8(eb, 0x51);
            qjs_wb_u8(eb, 0x72);
        }
        qjs_wb_u8(eb, 0xad);
        qjs_wb_u8(eb, 0x84);
        w2_local_set(eb, W2_L_V0);
        if (!(ins.s1 & QJS_WJIT_REG_BORROW))
            w2_emit_rc_dec(eb, r1);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        break;
    }

    /* Inline Global Binding Cell + Helper Fallback */
    case WJIT_OP_GET_GLOBAL: {
#ifdef QJS_PROPERTY_IC
        uint32_t map_off = (uint32_t)offsetof(JSPropertyIC, map) + ((pc_off >> 2) * 4u);
        w2_local_get(eb, W2_L_B);
        w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, property_ic));
        w2_local_tee(eb, W2_L_T0);
        w2_i32_const(eb, 4095);
        qjs_wb_u8(eb, 0x4b); /* ic > 4095 */
        w2_local_get(eb, W2_L_RT);
        w2_i32_load(eb, (uint32_t)offsetof(JSRuntime, property_ic_mode));
        w2_i32_const(eb, 1);
        qjs_wb_u8(eb, 0x46);
        qjs_wb_u8(eb, 0x71);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, map_off);
        w2_local_tee(eb, W2_L_T1);
        w2_i32_const(eb, 1);
        qjs_wb_u8(eb, 0x71); /* entry & 1 */
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T1);
        w2_i32_const(eb, ~3);
        qjs_wb_u8(eb, 0x71);
        w2_i64_load(eb, 0u);
        w2_local_tee(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_UNINITIALIZED);
        qjs_wb_u8(eb, 0x52); /* != JS_UNINITIALIZED */
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_if_void(eb);
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
#endif
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)(WJIT_OP_GET_GLOBAL | ((uint32_t)ins.s2 << 8)));
        w2_i64_const(eb, (int64_t)ins.imm);
        w2_i64_const(eb, 0);
        w2_call_helper(eb, WJIT_H_IDX_GLOBAL_OP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
#ifdef QJS_PROPERTY_IC
        w2_end(eb);
#endif
        break;
    }

    case WJIT_OP_PUT_GLOBAL: {
        uint32_t bfl = (ins.s1 & QJS_WJIT_REG_BORROW) ? (QJS_WJIT_F_BORROW_S1 << 16) : 0u;
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)(WJIT_OP_PUT_GLOBAL | ((uint32_t)ins.s2 << 8) | bfl));
        w2_i64_const(eb, (int64_t)ins.imm);
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_call_helper(eb, WJIT_H_IDX_GLOBAL_OP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        break;
    }

    /* Inline Property IC (`JS_IC_OWN`) + Miss Helper */
    case WJIT_OP_GET_FIELD:
    case WJIT_OP_GET_FIELD2: {
        uint32_t oreg = W2_L_REG(ins.s1);
#ifdef QJS_PROPERTY_IC
        uint32_t map_off = (uint32_t)offsetof(JSPropertyIC, map) + ((pc_off >> 2) * 4u);
        /* Fast path guard: is_object(obj) && !r->is_exotic && js_property_ic_is_ptr(b->property_ic)
         * && rt->property_ic_mode == 1 && (s = ic->map[pos]) != NULL && !s->megamorphic
         * && s->primary.shape == r->shape && s->primary.kind == JS_IC_OWN */
        w2_local_get(eb, oreg);
        w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
        qjs_wb_u8(eb, 0x5a); /* i64.ge_u (is_object) */
        w2_if_i32(eb);
        w2_local_get(eb, oreg);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T0); /* r */
        w2_i32_load8u(eb, qjs_wjit_layout.exotic_off);
        w2_i32_const(eb, qjs_wjit_layout.exotic_mask);
        qjs_wb_u8(eb, 0x71);
        qjs_wb_u8(eb, 0x45); /* !r->is_exotic */
        w2_local_get(eb, W2_L_B);
        w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, property_ic));
        w2_local_tee(eb, W2_L_T1);
        w2_i32_const(eb, 4095);
        qjs_wb_u8(eb, 0x4b); /* ic > 4095 */
        qjs_wb_u8(eb, 0x71);
        w2_local_get(eb, W2_L_RT);
        w2_i32_load(eb, (uint32_t)offsetof(JSRuntime, property_ic_mode));
        w2_i32_const(eb, 1);
        qjs_wb_u8(eb, 0x46);
        qjs_wb_u8(eb, 0x71);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T1);
        w2_i32_load(eb, map_off);
        w2_local_tee(eb, W2_L_T1); /* s */
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T1);
        w2_i32_load8u(eb, (uint32_t)offsetof(JSPropertyICSite, megamorphic));
        qjs_wb_u8(eb, 0x45);
        w2_local_get(eb, W2_L_T1);
        w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.shape));
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, shape));
        qjs_wb_u8(eb, 0x46);
        qjs_wb_u8(eb, 0x71);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T1);
        w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.kind));
        w2_local_tee(eb, W2_L_T2);
        w2_i32_const(eb, JS_IC_OWN);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, prop));
        w2_local_get(eb, W2_L_T1);
        w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.slot));
        w2_i32_const(eb, 3);
        qjs_wb_u8(eb, 0x74);
        qjs_wb_u8(eb, 0x6a);
        w2_i64_load(eb, 0u);
        w2_local_set(eb, W2_L_V0);
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        /* JS_IC_PROTO / JS_IC_UNSET with 64-bit property_ic_epoch validation */
        w2_local_get(eb, W2_L_RT);
        w2_i64_load(eb, (uint32_t)offsetof(JSRuntime, property_ic_epoch));
        w2_local_tee(eb, W2_L_V2);
        w2_i64_const(eb, 0);
        qjs_wb_u8(eb, 0x52); /* epoch != 0 */
        w2_local_get(eb, W2_L_T1);
        w2_i64_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.epoch));
        w2_local_get(eb, W2_L_V2);
        qjs_wb_u8(eb, 0x51); /* primary.epoch == rt->property_ic_epoch */
        qjs_wb_u8(eb, 0x71);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T2);
        w2_i32_const(eb, JS_IC_PROTO);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T1);
        w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.holder));
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, prop));
        w2_local_get(eb, W2_L_T1);
        w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.slot));
        w2_i32_const(eb, 3);
        qjs_wb_u8(eb, 0x74);
        qjs_wb_u8(eb, 0x6a);
        w2_i64_load(eb, 0u);
        w2_local_set(eb, W2_L_V0);
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        w2_local_get(eb, W2_L_T2);
        w2_i32_const(eb, JS_IC_UNSET);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_i64_const(eb, (int64_t)JS_UNDEFINED);
        w2_local_set(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);

        w2_if_void(eb);
        if (ins.op == WJIT_OP_GET_FIELD && !(ins.s1 & QJS_WJIT_REG_BORROW)) {
            w2_local_get(eb, oreg);
            w2_local_set(eb, W2_L_V1);
            w2_emit_store_dst_from_v0(eb, ins.dst);
            w2_emit_rc_dec(eb, W2_L_V1);
        } else {
            w2_emit_store_dst_from_v0(eb, ins.dst);
        }
        w2_else(eb);
#endif
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)ins.imm);
        w2_local_get(eb, oreg);
        w2_i64_const(eb, (int64_t)fl);
        w2_call_helper(eb, WJIT_H_IDX_GET_FIELD, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
#ifdef QJS_PROPERTY_IC
        w2_end(eb);
#endif
        break;
    }

    case WJIT_OP_PUT_FIELD:
    case WJIT_OP_DEFINE_FIELD: {
        uint32_t oreg = W2_L_REG(ins.s1);
        uint32_t vreg = W2_L_REG(ins.s2);
#ifdef QJS_PROPERTY_IC
        if (ins.op == WJIT_OP_PUT_FIELD) {
            uint32_t map_off = (uint32_t)offsetof(JSPropertyIC, map) + ((pc_off >> 2) * 4u);
            w2_local_get(eb, oreg);
            w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
            qjs_wb_u8(eb, 0x5a);
            w2_if_i32(eb);
            w2_local_get(eb, oreg);
            qjs_wb_u8(eb, 0xa7);
            w2_local_tee(eb, W2_L_T0);
            w2_i32_load8u(eb, qjs_wjit_layout.exotic_off);
            w2_i32_const(eb, qjs_wjit_layout.exotic_mask);
            qjs_wb_u8(eb, 0x71);
            qjs_wb_u8(eb, 0x45);
            w2_local_get(eb, W2_L_B);
            w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, property_ic));
            w2_local_tee(eb, W2_L_T1);
            w2_i32_const(eb, 4095);
            qjs_wb_u8(eb, 0x4b);
            qjs_wb_u8(eb, 0x71);
            w2_local_get(eb, W2_L_RT);
            w2_i32_load(eb, (uint32_t)offsetof(JSRuntime, property_ic_mode));
            w2_i32_const(eb, 1);
            qjs_wb_u8(eb, 0x46);
            qjs_wb_u8(eb, 0x71);
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T1);
            w2_i32_load(eb, map_off);
            w2_local_tee(eb, W2_L_T1);
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T1);
            w2_i32_load8u(eb, (uint32_t)offsetof(JSPropertyICSite, megamorphic));
            qjs_wb_u8(eb, 0x45);
            w2_local_get(eb, W2_L_T1);
            w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.shape));
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, shape));
            qjs_wb_u8(eb, 0x46);
            qjs_wb_u8(eb, 0x71);
            w2_local_get(eb, W2_L_T1);
            w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.kind));
            w2_i32_const(eb, JS_IC_REPLACE);
            qjs_wb_u8(eb, 0x46);
            qjs_wb_u8(eb, 0x71);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);

            w2_if_void(eb);
            /* IC REPLACE HIT: r->prop[slot].u.value = vreg; free(old); free(obj if owned) */
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, prop));
            w2_local_get(eb, W2_L_T1);
            w2_i32_load(eb, (uint32_t)offsetof(JSPropertyICSite, primary.slot));
            w2_i32_const(eb, 3);
            qjs_wb_u8(eb, 0x74);
            qjs_wb_u8(eb, 0x6a);
            w2_local_tee(eb, W2_L_T1);
            w2_i64_load(eb, 0u);
            w2_local_set(eb, W2_L_V2); /* old_val */
            w2_local_get(eb, W2_L_T1);
            w2_local_get(eb, vreg);
            w2_i64_store(eb, 0u);
            if (!(ins.s1 & QJS_WJIT_REG_BORROW)) {
                w2_local_get(eb, oreg);
                w2_local_set(eb, W2_L_V1);
                w2_emit_rc_dec(eb, W2_L_V2);
                w2_emit_rc_dec(eb, W2_L_V1);
            } else {
                w2_emit_rc_dec(eb, W2_L_V2);
            }
            w2_else(eb);
        }
#endif
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)(pc_off | (fl << 16)));
        w2_i32_const(eb, (int32_t)ins.imm);
        w2_local_get(eb, oreg);
        w2_local_get(eb, vreg);
        w2_call_helper(eb, WJIT_H_IDX_PUT_FIELD, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
#ifdef QJS_PROPERTY_IC
        if (ins.op == WJIT_OP_PUT_FIELD)
            w2_end(eb);
#endif
        break;
    }

    /* Inline Dense Array & TypedArray (`Int32`, `Uint8`, `Uint8C`, `Float64`) Read */
    case WJIT_OP_GET_ARRAY_EL:
    case WJIT_OP_GET_ARRAY_EL2: {
        uint32_t oreg = W2_L_REG(ins.s1);
        uint32_t ireg = W2_L_REG(ins.s2);
        w2_local_get(eb, oreg);
        w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
        qjs_wb_u8(eb, 0x5a); /* is_object(obj) */
        w2_local_get(eb, ireg);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54); /* is_int(idx) */
        qjs_wb_u8(eb, 0x71);
        w2_if_i32(eb);
        w2_local_get(eb, oreg);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T0); /* p */
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.count));
        w2_local_get(eb, ireg);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T1); /* idx */
        qjs_wb_u8(eb, 0x4b);       /* count >u idx */
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load16u(eb, (uint32_t)offsetof(JSObject, class_id));
        w2_local_tee(eb, W2_L_T2); /* cid */
        w2_i32_const(eb, JS_CLASS_ARRAY);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.values));
        w2_local_get(eb, W2_L_T1);
        w2_i32_const(eb, 3);
        qjs_wb_u8(eb, 0x74);
        qjs_wb_u8(eb, 0x6a);
        w2_i64_load(eb, 0u);
        w2_local_set(eb, W2_L_V0);
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        w2_local_get(eb, W2_L_T2);
        w2_i32_const(eb, JS_CLASS_INT32_ARRAY);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.int32_ptr));
        w2_local_get(eb, W2_L_T1);
        w2_i32_const(eb, 2);
        qjs_wb_u8(eb, 0x74);
        qjs_wb_u8(eb, 0x6a);
        w2_i32_load(eb, 0u);
        qjs_wb_u8(eb, 0xad);
        w2_local_set(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        w2_local_get(eb, W2_L_T2);
        w2_i32_const(eb, JS_CLASS_UINT8_ARRAY);
        qjs_wb_u8(eb, 0x46);
        w2_local_get(eb, W2_L_T2);
        w2_i32_const(eb, JS_CLASS_UINT8C_ARRAY);
        qjs_wb_u8(eb, 0x46);
        qjs_wb_u8(eb, 0x72);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.uint8_ptr));
        w2_local_get(eb, W2_L_T1);
        qjs_wb_u8(eb, 0x6a);
        w2_i32_load8u(eb, 0u);
        qjs_wb_u8(eb, 0xad);
        w2_local_set(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        w2_local_get(eb, W2_L_T2);
        w2_i32_const(eb, JS_CLASS_FLOAT64_ARRAY);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.double_ptr));
        w2_local_get(eb, W2_L_T1);
        w2_i32_const(eb, 3);
        qjs_wb_u8(eb, 0x74);
        qjs_wb_u8(eb, 0x6a);
        w2_f64_load(eb, 0u);
        w2_local_set(eb, W2_L_D0);
        w2_emit_box_f64(eb, W2_L_D0);
        w2_local_set(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_end(eb);
        w2_end(eb);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);

        w2_if_void(eb);
        if (ins.op == WJIT_OP_GET_ARRAY_EL && !(ins.s1 & QJS_WJIT_REG_BORROW)) {
            w2_local_get(eb, oreg);
            w2_local_set(eb, W2_L_V1);
            w2_emit_store_dst_from_v0(eb, ins.dst);
            w2_emit_rc_dec(eb, W2_L_V1);
        } else {
            w2_emit_store_dst_from_v0(eb, ins.dst);
        }
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)fl);
        w2_local_get(eb, oreg);
        w2_local_get(eb, ireg);
        w2_call_helper(eb, WJIT_H_IDX_ARRAY_GET, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }

    /* Inline Dense Array & TypedArray Write */
    case WJIT_OP_PUT_ARRAY_EL:
    case WJIT_OP_DEF_ARRAY_EL: {
        uint32_t oreg = W2_L_REG(ins.dst);
        uint32_t ireg = W2_L_REG(ins.s1);
        uint32_t vreg = W2_L_REG(ins.s2);
        if (ins.op == WJIT_OP_PUT_ARRAY_EL) {
            w2_local_get(eb, oreg);
            w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
            qjs_wb_u8(eb, 0x5a);
            w2_local_get(eb, ireg);
            w2_i64_const(eb, INT64_C(0x100000000));
            qjs_wb_u8(eb, 0x54);
            qjs_wb_u8(eb, 0x71);
            w2_if_i32(eb);
            w2_local_get(eb, oreg);
            qjs_wb_u8(eb, 0xa7);
            w2_local_tee(eb, W2_L_T0); /* p */
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.count));
            w2_local_get(eb, ireg);
            qjs_wb_u8(eb, 0xa7);
            w2_local_tee(eb, W2_L_T1); /* idx */
            qjs_wb_u8(eb, 0x4b);       /* count >u idx */
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T0);
            w2_i32_load16u(eb, (uint32_t)offsetof(JSObject, class_id));
            w2_local_tee(eb, W2_L_T2); /* cid */
            w2_i32_const(eb, JS_CLASS_ARRAY);
            qjs_wb_u8(eb, 0x46);
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.values));
            w2_local_get(eb, W2_L_T1);
            w2_i32_const(eb, 3);
            qjs_wb_u8(eb, 0x74);
            qjs_wb_u8(eb, 0x6a);
            w2_local_tee(eb, W2_L_T2);
            w2_i64_load(eb, 0u);
            w2_local_set(eb, W2_L_V2);
            w2_local_get(eb, W2_L_T2);
            w2_local_get(eb, vreg);
            w2_i64_store(eb, 0u);
            if (!(ins.dst & QJS_WJIT_REG_BORROW)) {
                w2_local_get(eb, oreg);
                w2_local_set(eb, W2_L_V1);
                w2_emit_rc_dec(eb, W2_L_V2);
                w2_emit_rc_dec(eb, W2_L_V1);
            } else {
                w2_emit_rc_dec(eb, W2_L_V2);
            }
            w2_i32_const(eb, 1);
            w2_else(eb);
            /* TypedArray fast write: Int32Array / Uint8Array / Float64Array (!abuf->immutable) */
            w2_local_get(eb, W2_L_T2);
            w2_i32_const(eb, JS_CLASS_INT32_ARRAY);
            qjs_wb_u8(eb, 0x46);
            w2_local_get(eb, W2_L_T2);
            w2_i32_const(eb, JS_CLASS_UINT8_ARRAY);
            qjs_wb_u8(eb, 0x46);
            qjs_wb_u8(eb, 0x72);
            w2_local_get(eb, W2_L_T2);
            w2_i32_const(eb, JS_CLASS_FLOAT64_ARRAY);
            qjs_wb_u8(eb, 0x46);
            qjs_wb_u8(eb, 0x72);
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.typed_array));
            w2_i32_load(eb, (uint32_t)offsetof(JSTypedArray, buffer));
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array_buffer));
            w2_i32_load8u(eb, (uint32_t)offsetof(JSArrayBuffer, immutable));
            qjs_wb_u8(eb, 0x45); /* immutable == 0 */
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T2);
            w2_i32_const(eb, JS_CLASS_INT32_ARRAY);
            qjs_wb_u8(eb, 0x46);
            w2_local_get(eb, vreg);
            w2_i64_const(eb, INT64_C(0x100000000));
            qjs_wb_u8(eb, 0x54); /* is_int(val) */
            qjs_wb_u8(eb, 0x71);
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.int32_ptr));
            w2_local_get(eb, W2_L_T1);
            w2_i32_const(eb, 2);
            qjs_wb_u8(eb, 0x74);
            qjs_wb_u8(eb, 0x6a);
            w2_local_get(eb, vreg);
            qjs_wb_u8(eb, 0xa7);
            w2_i32_store(eb, 0u);
            if (!(ins.dst & QJS_WJIT_REG_BORROW))
                w2_emit_rc_dec(eb, oreg);
            w2_i32_const(eb, 1);
            w2_else(eb);
            w2_local_get(eb, W2_L_T2);
            w2_i32_const(eb, JS_CLASS_UINT8_ARRAY);
            qjs_wb_u8(eb, 0x46);
            w2_local_get(eb, vreg);
            w2_i64_const(eb, INT64_C(0x100000000));
            qjs_wb_u8(eb, 0x54);
            qjs_wb_u8(eb, 0x71);
            w2_if_i32(eb);
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.uint8_ptr));
            w2_local_get(eb, W2_L_T1);
            qjs_wb_u8(eb, 0x6a);
            w2_local_get(eb, vreg);
            qjs_wb_u8(eb, 0xa7);
            w2_i32_store8(eb, 0u);
            if (!(ins.dst & QJS_WJIT_REG_BORROW))
                w2_emit_rc_dec(eb, oreg);
            w2_i32_const(eb, 1);
            w2_else(eb);
            w2_local_get(eb, W2_L_T2);
            w2_i32_const(eb, JS_CLASS_FLOAT64_ARRAY);
            qjs_wb_u8(eb, 0x46);
            w2_if_i32(eb);
            w2_emit_try_unbox_num(eb, vreg, W2_L_D0);
            w2_if_i32(eb);
            w2_local_get(eb, oreg);
            qjs_wb_u8(eb, 0xa7);
            w2_i32_load(eb, (uint32_t)offsetof(JSObject, u.array.u.double_ptr));
            w2_local_get(eb, W2_L_T1);
            w2_i32_const(eb, 3);
            qjs_wb_u8(eb, 0x74);
            qjs_wb_u8(eb, 0x6a);
            w2_local_get(eb, W2_L_D0);
            w2_f64_store(eb, 0u);
            if (!(ins.dst & QJS_WJIT_REG_BORROW))
                w2_emit_rc_dec(eb, oreg);
            w2_i32_const(eb, 1);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_end(eb);
            w2_end(eb);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_end(eb);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_else(eb);
            w2_i32_const(eb, 0);
            w2_end(eb);
            w2_if_void(eb);
            w2_else(eb);
        }
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)fl);
        w2_local_get(eb, oreg);
        w2_local_get(eb, ireg);
        w2_local_get(eb, vreg);
        w2_call_helper(eb, WJIT_H_IDX_ARRAY_PUT, W2_TY_H6_TO_I32);
        w2_local_set(eb, W2_L_T0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_T0);
        w2_i32_const(eb, 0);
        qjs_wb_u8(eb, 0x48); /* < 0 */
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        if (ins.op == WJIT_OP_PUT_ARRAY_EL)
            w2_end(eb);
        break;
    }

    /* Inline fast Array.length & String.length */
    case WJIT_OP_GET_LENGTH: {
        uint32_t oreg = W2_L_REG(ins.s1);
        w2_local_get(eb, oreg);
        w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
        qjs_wb_u8(eb, 0x5a); /* is_object(obj) */
        w2_if_i32(eb);
        w2_local_get(eb, oreg);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T0);
        w2_i32_load16u(eb, (uint32_t)offsetof(JSObject, class_id));
        w2_i32_const(eb, JS_CLASS_ARRAY);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_load(eb, (uint32_t)offsetof(JSObject, prop));
        w2_local_tee(eb, W2_L_T1);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_T1);
        w2_i64_load(eb, (uint32_t)offsetof(JSProperty, u.value));
        w2_local_tee(eb, W2_L_V0);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54); /* is_int(length) */
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_else(eb);
        w2_local_get(eb, oreg);
        w2_i64_const(eb, 32);
        qjs_wb_u8(eb, 0x88);
        qjs_wb_u8(eb, 0xa7);
        w2_i32_const(eb, JS_TAG_STRING);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, oreg);
        qjs_wb_u8(eb, 0xa7);
        w2_i32_load(eb, 0u);
        w2_i32_const(eb, 0x7fffffff);
        qjs_wb_u8(eb, 0x71); /* mask 31-bit JSString.len */
        qjs_wb_u8(eb, 0xad);
        w2_local_set(eb, W2_L_V0);
        w2_i32_const(eb, 1);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_end(eb);

        w2_if_void(eb);
        if (!(ins.s1 & QJS_WJIT_REG_BORROW))
            w2_emit_rc_dec(eb, oreg);
        w2_local_get(eb, W2_L_V0);
        w2_local_set(eb, W2_L_REG(ins.dst));
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)JS_ATOM_length);
        w2_local_get(eb, oreg);
        w2_i64_const(eb, (int64_t)fl);
        w2_call_helper(eb, WJIT_H_IDX_GET_FIELD, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_local_get(eb, W2_L_V0);
        w2_local_set(eb, W2_L_REG(ins.dst));
        w2_end(eb);
        break;
    }

    /* Zero-allocation elided `arguments.length` & `arguments[idx]` */
    case WJIT_OP_ARGS_LENGTH: {
        uint32_t areg = W2_L_REG(ins.s1);
        w2_local_get(eb, areg);
        w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
        qjs_wb_u8(eb, 0x54); /* i64.lt_u (not materialized JS_TAG_OBJECT) */
        w2_if_void(eb);
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, argc));
        qjs_wb_u8(eb, 0xad); /* i64.extend_i32_u -> box_int(wf->argc) */
        w2_local_set(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)WJIT_OP_ARGS_LENGTH);
        w2_local_get(eb, areg);
        w2_i64_const(eb, (int64_t)ins.imm);
        w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }
    case WJIT_OP_ARGS_GET: {
        uint32_t ireg = W2_L_REG(ins.s1);
        uint32_t areg = W2_L_REG(ins.s2);
        uint32_t aloc = ins.imm & 0xffffu;
        w2_local_get(eb, areg);
        w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
        qjs_wb_u8(eb, 0x54); /* i64.lt_u (not materialized) */
        w2_local_get(eb, ireg);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54); /* i64.lt_u (JS_TAG_INT) */
        qjs_wb_u8(eb, 0x71); /* i32.and */
        w2_local_get(eb, ireg);
        qjs_wb_u8(eb, 0xa7); /* i32.wrap_i64 */
        w2_local_tee(eb, W2_L_T1);
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, argc));
        qjs_wb_u8(eb, 0x49); /* i32.lt_u */
        qjs_wb_u8(eb, 0x71); /* i32.and */
        w2_if_void(eb);
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, argv));
        w2_local_get(eb, W2_L_T1);
        w2_i32_const(eb, 3);
        qjs_wb_u8(eb, 0x74); /* idx * 8 */
        qjs_wb_u8(eb, 0x6a);
        w2_i64_load(eb, 0u);
        w2_local_set(eb, W2_L_V0);
        w2_emit_rc_inc(eb, W2_L_V0);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)((uint32_t)WJIT_OP_ARGS_GET | (fl << 8)));
        w2_local_get(eb, ireg);
        w2_i64_const(eb, (int64_t)ins.imm);
        w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs) {
            w2_emit_load_locals(eb, fn);
        } else {
            w2_local_get(eb, W2_L_WF);
            w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, var_buf));
            w2_i64_load(eb, aloc * 8u);
            w2_local_set(eb, areg);
        }
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_emit_store_dst_from_v0(eb, ins.dst);
        w2_end(eb);
        break;
    }

    /* Function calls & array literals */
    case WJIT_OP_ARRAY_FROM:
    case WJIT_OP_CALL:
    case WJIT_OP_CALL_CTOR:
    case WJIT_OP_APPLY: {
        uint8_t bslot = ins.s1 - fn->stack_base;
        uint8_t tot_slots = ins.s2;
#ifdef QJS_DEBUGGER
        if (fn->has_var_refs || ins.op != WJIT_OP_ARRAY_FROM)
#else
        if (fn->has_var_refs)
#endif
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, stack_buf));
        w2_local_set(eb, W2_L_T0);
        for (uint8_t k = 0; k < tot_slots; k++) {
            w2_local_get(eb, W2_L_T0);
            w2_local_get(eb, W2_L_REG(ins.s1 + k));
            w2_i64_store(eb, (uint32_t)(bslot + k) * 8u);
        }
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)ins.imm);
        w2_local_get(eb, W2_L_T0);
        if (bslot > 0) {
            w2_i32_const(eb, (int32_t)((uint32_t)bslot * 8u));
            qjs_wb_u8(eb, 0x6a);
        }
        qjs_wb_u8(eb, 0xad); /* extend ptr to i64 arg */
        w2_i64_const(eb, 0);
        w2_call_helper(eb, WJIT_H_IDX_CALL, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
#ifdef QJS_DEBUGGER
        if (fn->has_var_refs || ins.op != WJIT_OP_ARRAY_FROM)
#else
        if (fn->has_var_refs)
#endif
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        /* Note: `[bslot .. bslot + tot_slots)` are ALREADY in wf->stack_buf!
         * Flush `[0 .. bslot)` and set cur_sp = stack_buf + (bslot + tot_slots)! */
        w2_emit_exc_return(eb, fn, bslot, (uint32_t)bslot + (uint32_t)tot_slots, pc_off);
        w2_end(eb);
        w2_local_get(eb, W2_L_V0);
        w2_local_set(eb, W2_L_REG(ins.dst));
#ifdef QJS_DEBUGGER
        if (ins.op != WJIT_OP_ARRAY_FROM) {
            uint32_t next_bc = pc_off + ((ins.imm >> 24) & 0xffu);
            uint32_t next_d = (uint32_t)bslot + 1u;
            w2_local_get(eb, W2_L_WF);
            w2_i32_load(eb, (uint32_t)offsetof(QJSWasmFrame, rt));
            w2_i32_load(eb, (uint32_t)offsetof(JSRuntime, debugger));
            w2_local_tee(eb, W2_L_T0);
            w2_if_void(eb);
            /* Deopt if (active_session != 0 && debug_interp_enabled != 0) || eval_top != 0 */
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(QJSDebugHostHead, active_session));
            w2_i32_const(eb, 0);
            qjs_wb_u8(eb, 0x47); /* i32.ne */
            w2_local_get(eb, W2_L_T0);
            w2_i32_load8u(eb, (uint32_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
            w2_i32_const(eb, 0);
            qjs_wb_u8(eb, 0x47); /* i32.ne */
            qjs_wb_u8(eb, 0x71); /* i32.and */
            w2_local_get(eb, W2_L_T0);
            w2_i32_load(eb, (uint32_t)offsetof(QJSDebugHostHead, eval_top));
            w2_i32_const(eb, 0);
            qjs_wb_u8(eb, 0x47); /* i32.ne */
            qjs_wb_u8(eb, 0x72); /* i32.or */
            w2_if_void(eb);
            w2_emit_sync_locals(eb, fn);
            w2_emit_flush_stack(eb, fn, next_d, next_d);
            w2_local_get(eb, W2_L_WF);
            w2_local_get(eb, W2_L_B);
            w2_i32_load(eb, (uint32_t)offsetof(JSFunctionBytecode, byte_code_buf));
            w2_i32_const(eb, (int32_t)next_bc);
            qjs_wb_u8(eb, 0x6a);
            w2_i32_store(eb, (uint32_t)offsetof(QJSWasmFrame, cur_pc));
            w2_i32_const(eb, QJS_WJIT_RET_DEBUG_DEOPT);
            w2_return(eb);
            w2_end(eb);
            w2_end(eb);
        }
#endif
        break;
    }

    /* Control flow: unconditional jump, boolean branch, fused compare+branch */
    case WJIT_OP_JUMP: {
        uint16_t tbb = (uint16_t)(ins.imm >> 16);
        if (!cc->use_dispatch && tbb == cur_bb + 1u)
            break; /* zero-byte fallthrough! */
        w2_emit_jump_to_bb(eb, fn, cc, cur_bb, tbb, 0);
        break;
    }
    case WJIT_OP_BR_FALSE:
    case WJIT_OP_BR_TRUE: {
        uint16_t tbb = (uint16_t)(ins.imm >> 16);
        uint32_t r1 = W2_L_REG(ins.s1);
        bool want_true = (ins.op == WJIT_OP_BR_TRUE);

        w2_local_get(eb, r1);
        w2_i64_const(eb, 32);
        qjs_wb_u8(eb, 0x88);
        qjs_wb_u8(eb, 0xa7);
        w2_local_tee(eb, W2_L_T0);
        w2_i32_const(eb, JS_TAG_UNDEFINED);
        qjs_wb_u8(eb, 0x4d); /* tag <=u JS_TAG_UNDEFINED */
        w2_if_i32(eb);
        w2_local_get(eb, r1);
        qjs_wb_u8(eb, 0xa7);
        if (!want_true)
            qjs_wb_u8(eb, 0x45); /* eqz */
        w2_else(eb);
        w2_local_get(eb, W2_L_T0);
        w2_i32_const(eb, JS_TAG_OBJECT);
        qjs_wb_u8(eb, 0x46);
        w2_if_i32(eb);
        w2_local_get(eb, r1);
        qjs_wb_u8(eb, 0xa7);
        w2_i32_load8u(eb, qjs_wjit_layout.htmldda_off);
        w2_i32_const(eb, qjs_wjit_layout.htmldda_mask);
        qjs_wb_u8(eb, 0x71);
        if (want_true)
            qjs_wb_u8(eb, 0x45); /* !is_HTMLDDA -> truthy */
        if (!(ins.s1 & QJS_WJIT_REG_BORROW))
            w2_emit_rc_dec(eb, r1);
        w2_else(eb);
        if (fn->has_var_refs)
            w2_emit_sync_locals(eb, fn);
        w2_local_get(eb, W2_L_WF);
        w2_i32_const(eb, (int32_t)pc_off);
        w2_i32_const(eb, (int32_t)(WJIT_OP_BR_TRUE | (fl << 8)));
        w2_local_get(eb, r1);
        w2_i64_const(eb, 0);
        w2_call_helper(eb, WJIT_H_IDX_UNOP, W2_TY_H5_TO_I64);
        w2_local_set(eb, W2_L_V0);
        if (fn->has_var_refs)
            w2_emit_load_locals(eb, fn);
        w2_local_get(eb, W2_L_V0);
        w2_i64_const(eb, (int64_t)JS_EXCEPTION);
        qjs_wb_u8(eb, 0x51);
        w2_if_void(eb);
        w2_emit_exc_return(eb, fn, depth, depth, pc_off);
        w2_end(eb);
        w2_local_get(eb, W2_L_V0);
        qjs_wb_u8(eb, 0xa7);
        if (!want_true)
            qjs_wb_u8(eb, 0x45);
        w2_end(eb);
        w2_end(eb);

        w2_if_void(eb);
        w2_emit_jump_to_bb(eb, fn, cc, cur_bb, tbb, 1 /* inside w2_if_void */);
        w2_end(eb);
        break;
    }

    case WJIT_OP_BR_CMP: {
        uint16_t tbb = (uint16_t)(ins.imm >> 16);
        uint32_t r1 = W2_L_REG(ins.s1);
        uint32_t r2 = W2_L_REG(ins.s2);
        bool inv = (fl & QJS_WJIT_F_INVERT) != 0;
        uint8_t icop, fcop;
        switch (ins.dst) {
        case WJIT_CMP_LT:
            icop = inv ? 0x4e : 0x48; /* ge_s : lt_s */
            fcop = 0x63;
            break;
        case WJIT_CMP_LTE:
            icop = inv ? 0x4a : 0x4c; /* gt_s : le_s */
            fcop = 0x65;
            break;
        case WJIT_CMP_GT:
            icop = inv ? 0x4c : 0x4a; /* le_s : gt_s */
            fcop = 0x64;
            break;
        case WJIT_CMP_GTE:
            icop = inv ? 0x48 : 0x4e; /* lt_s : ge_s */
            fcop = 0x66;
            break;
        case WJIT_CMP_SEQ:
        case WJIT_CMP_EQ:
            icop = inv ? 0x47 : 0x46; /* ne : eq */
            fcop = 0x61;
            break;
        default:
            icop = inv ? 0x46 : 0x47; /* eq : ne */
            fcop = 0x62;
            break;
        }

        w2_local_get(eb, r1);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0x84);
        w2_i64_const(eb, INT64_C(0x100000000));
        qjs_wb_u8(eb, 0x54); /* is_both_int */
        w2_if_i32(eb);
        w2_local_get(eb, r1);
        qjs_wb_u8(eb, 0xa7);
        w2_local_get(eb, r2);
        qjs_wb_u8(eb, 0xa7);
        qjs_wb_u8(eb, icop);
        w2_else(eb);
        /* Note: for float64, !(a < b) is NOT (a >= b) when NaN! Use fcop then eqz if inv! */
        w2_emit_try_unbox_num(eb, r1, W2_L_D0);
        w2_if_i32(eb);
        w2_emit_try_unbox_num(eb, r2, W2_L_D1);
        w2_else(eb);
        w2_i32_const(eb, 0);
        w2_end(eb);
        w2_if_i32(eb);
        w2_local_get(eb, W2_L_D0);
        w2_local_get(eb, W2_L_D1);
        qjs_wb_u8(eb, fcop);
        if (inv)
            qjs_wb_u8(eb, 0x45); /* i32.eqz preserves NaN semantics! */
        w2_else(eb);
        /* Fast inline Object / Null / Undefined / Bool `===` & `!==` (e.g. `node !== null`)! */
        if ((ins.dst == WJIT_CMP_SEQ || ins.dst == WJIT_CMP_SNEQ) &&
            (fl & (QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_BORROW_S2)) ==
                (QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_BORROW_S2)) {
            /* If either side is null/undefined/bool (`tag in 1..3`), `===` is exact i64 equality! */
            w2_local_get(eb, r1);
            w2_i64_const(eb, 32);
            qjs_wb_u8(eb, 0x88);
            qjs_wb_u8(eb, 0xa7);
            w2_i32_const(eb, 1);
            qjs_wb_u8(eb, 0x6b);
            w2_i32_const(eb, 3);
            qjs_wb_u8(eb, 0x49); /* (tag1 - 1) <u 3 => bool/null/undefined */
            w2_local_get(eb, r2);
            w2_i64_const(eb, 32);
            qjs_wb_u8(eb, 0x88);
            qjs_wb_u8(eb, 0xa7);
            w2_i32_const(eb, 1);
            qjs_wb_u8(eb, 0x6b);
            w2_i32_const(eb, 3);
            qjs_wb_u8(eb, 0x49); /* (tag2 - 1) <u 3 => bool/null/undefined */
            qjs_wb_u8(eb, 0x72); /* either is bool/null/undefined */
            w2_local_get(eb, r1);
            w2_local_get(eb, r2);
            qjs_wb_u8(eb, 0x83); /* r1 & r2 */
            w2_i64_const(eb, (int64_t)UINT64_C(0xffffffff00000000));
            qjs_wb_u8(eb, 0x5a); /* both are JS_TAG_OBJECT */
            qjs_wb_u8(eb, 0x72);
            w2_if_i32(eb);
            w2_local_get(eb, r1);
            w2_local_get(eb, r2);
            qjs_wb_u8(eb, ((ins.dst == WJIT_CMP_SEQ) ^ inv) ? 0x51 : 0x52); /* i64.eq / i64.ne */
            w2_else(eb);
            if (fn->has_var_refs)
                w2_emit_sync_locals(eb, fn);
            w2_local_get(eb, W2_L_WF);
            w2_i32_const(eb, (int32_t)pc_off);
            w2_i32_const(eb, (int32_t)(((uint32_t)fn->b->byte_code_buf[pc_off]) | (fl << 8)));
            w2_local_get(eb, r1);
            w2_local_get(eb, r2);
            w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
            w2_local_set(eb, W2_L_V0);
            if (fn->has_var_refs)
                w2_emit_load_locals(eb, fn);
            w2_local_get(eb, W2_L_V0);
            w2_i64_const(eb, (int64_t)JS_EXCEPTION);
            qjs_wb_u8(eb, 0x51);
            w2_if_void(eb);
            w2_emit_exc_return(eb, fn, depth, depth, pc_off);
            w2_end(eb);
            w2_local_get(eb, W2_L_V0);
            qjs_wb_u8(eb, 0xa7);
            if (inv)
                qjs_wb_u8(eb, 0x45);
            w2_end(eb);
        } else {
            if (fn->has_var_refs)
                w2_emit_sync_locals(eb, fn);
            w2_local_get(eb, W2_L_WF);
            w2_i32_const(eb, (int32_t)pc_off);
            w2_i32_const(eb, (int32_t)(((uint32_t)fn->b->byte_code_buf[pc_off]) | (fl << 8)));
            w2_local_get(eb, r1);
            w2_local_get(eb, r2);
            w2_call_helper(eb, WJIT_H_IDX_BINOP, W2_TY_H5_TO_I64);
            w2_local_set(eb, W2_L_V0);
            if (fn->has_var_refs)
                w2_emit_load_locals(eb, fn);
            w2_local_get(eb, W2_L_V0);
            w2_i64_const(eb, (int64_t)JS_EXCEPTION);
            qjs_wb_u8(eb, 0x51);
            w2_if_void(eb);
            w2_emit_exc_return(eb, fn, depth, depth, pc_off);
            w2_end(eb);
            w2_local_get(eb, W2_L_V0);
            qjs_wb_u8(eb, 0xa7);
            if (inv)
                qjs_wb_u8(eb, 0x45);
        }
        w2_end(eb);
        w2_end(eb);

        w2_if_void(eb);
        w2_emit_jump_to_bb(eb, fn, cc, cur_bb, tbb, 1);
        w2_end(eb);
        break;
    }

    case WJIT_OP_RET: {
        w2_local_get(eb, W2_L_WF);
        w2_local_get(eb, W2_L_REG(ins.s1));
        w2_i64_store(eb, (uint32_t)offsetof(QJSWasmFrame, ret_val));
        w2_emit_sync_locals(eb, fn);
        w2_emit_flush_stack(eb, fn, depth, depth);
        w2_i32_const(eb, QJS_WJIT_RET_DONE);
        w2_return(eb);
        break;
    }
    case WJIT_OP_RET_UNDEF: {
        w2_local_get(eb, W2_L_WF);
        w2_i64_const(eb, (int64_t)JS_UNDEFINED);
        w2_i64_store(eb, (uint32_t)offsetof(QJSWasmFrame, ret_val));
        w2_emit_sync_locals(eb, fn);
        w2_emit_flush_stack(eb, fn, depth, depth);
        w2_i32_const(eb, QJS_WJIT_RET_DONE);
        w2_return(eb);
        break;
    }
    case WJIT_OP_DEOPT:
    default:
        w2_emit_deopt_return(eb, fn, pc_off, depth);
        break;
    }
}

/* Assemble full `.wasm` binary module into `jrt->emit_buf` in `mode_dispatch` (false = Mode A
 * zero-br_table structured CFG; true = Mode B universal br_table dispatcher). */
/* Layer 2 emitted `.wasm` bytecode size thresholds:
 *  - `<= 16 KiB` (`QJS_WJIT_L2_EAGER_MAX_BYTES`): compile immediately on warmup.
 *    Loop-free (`backedges == 0`) functions exceeding 16 KiB stay permanently in Layer 1.
 *  - `16 KiB .. 64 KiB` (`QJS_WJIT_L2_HARD_MAX_BYTES`, loops only): execute immediately in
 *    zero-compile-latency Layer 1 and promote lazily to Layer 2 once `l1_work >= 131072`
 *    amortizes synchronous host `WebAssembly.Module` compilation.
 *  - `> 64 KiB`: retain permanently in Layer 1 (unless `QJS_WASM_JIT_ALL=1`). */
#define QJS_WJIT_L2_EAGER_MAX_BYTES 6144u
#define QJS_WJIT_L2_LOOPFREE_MAX_BYTES 8192u
#define QJS_WJIT_L2_HARD_MAX_BYTES 65536u

static bool qjs_wjit_build_wasm_bytes(QJSWasmJitRuntime *jrt, const QJSWjitFunc *fn,
                                      bool mode_dispatch, uint32_t max_bytes, bool *out_oversize,
                                      uint32_t *out_len)
{
    if (unlikely(!qjs_wjit_layout.ready))
        qjs_wjit_init_layout();

    QJSWasmEmitBuf eb;
    eb.rt = jrt->rt;
    eb.buf = jrt->emit_buf;
    eb.len = 0;
    eb.cap = jrt->emit_cap;
    eb.oom = false;

    /* 1. Magic + Version 1 */
    static const uint8_t hdr[8] = {0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00};
    qjs_wb_bytes(&eb, hdr, 8u);

    /* 2. Type Section (id = 1): 4 function types */
    qjs_wb_u8(&eb, 1u);
    uint32_t sec_ty = qjs_wb_begin_len5(&eb);
    qjs_wb_uleb32(&eb, 4u);
    /* Type 0: (i32, i32) -> i32 */
    static const uint8_t ty0[] = {0x60, 2, 0x7f, 0x7f, 1, 0x7f};
    /* Type 1: (i32, i64) -> void */
    static const uint8_t ty1[] = {0x60, 2, 0x7f, 0x7e, 0};
    /* Type 2: (i32, i32, i32, i64, i64) -> i64 */
    static const uint8_t ty2[] = {0x60, 5, 0x7f, 0x7f, 0x7f, 0x7e, 0x7e, 1, 0x7e};
    /* Type 3: (i32, i32, i32, i64, i64, i64) -> i32 */
    static const uint8_t ty3[] = {0x60, 6, 0x7f, 0x7f, 0x7f, 0x7e, 0x7e, 0x7e, 1, 0x7f};
    qjs_wb_bytes(&eb, ty0, sizeof(ty0));
    qjs_wb_bytes(&eb, ty1, sizeof(ty1));
    qjs_wb_bytes(&eb, ty2, sizeof(ty2));
    qjs_wb_bytes(&eb, ty3, sizeof(ty3));
    qjs_wb_patch_len5(&eb, sec_ty);

    /* 3. Import Section (id = 2): "e"."m" memory(0), "e"."t" table(funcref, 0) */
    static const uint8_t imp_sec[] = {
        2, 16, 2, 1, 'e', 1, 'm', 0x02, 0x00, 0x00, 1, 'e', 1, 't', 0x01, 0x70, 0x00, 0x00,
    };
    qjs_wb_bytes(&eb, imp_sec, sizeof(imp_sec));

    /* 4. Function Section (id = 3): 1 function of Type 0 */
    static const uint8_t fn_sec[] = {3, 2, 1, 0};
    qjs_wb_bytes(&eb, fn_sec, sizeof(fn_sec));

    /* 5. Export Section (id = 7): export "f" -> func 0 */
    static const uint8_t exp_sec[] = {7, 5, 1, 1, 'f', 0x00, 0};
    qjs_wb_bytes(&eb, exp_sec, sizeof(exp_sec));

    /* 6. Code Section (id = 10) */
    qjs_wb_u8(&eb, 10u);
    uint32_t sec_code = qjs_wb_begin_len5(&eb);
    qjs_wb_uleb32(&eb, 1u); /* 1 function body */
    uint32_t body_pos = qjs_wb_begin_len5(&eb);

    /* Local declarations:
     *   6 x i32 ($ctx, $rt, $b, $t0, $t1, $t2)
     *   (3 + fn->total_regs) x i64 ($v0..$v2, $r0..$r_{N-1})
     *   2 x f64 ($d0, $d1)
     * Wait: keep fixed indices 2..7 = i32, 8..10 = i64, 11..12 = f64, 13.. = i64!
     * So 4 local groups: (6, i32), (3, i64), (2, f64), (total_regs, i64) (or 3 if total_regs==0)! */
    qjs_wb_uleb32(&eb, fn->total_regs > 0 ? 4u : 3u);
    qjs_wb_uleb32(&eb, 6u);
    qjs_wb_u8(&eb, 0x7f); /* i32: locals 2..7 */
    qjs_wb_uleb32(&eb, 3u);
    qjs_wb_u8(&eb, 0x7e); /* i64: locals 8..10 */
    qjs_wb_uleb32(&eb, 2u);
    qjs_wb_u8(&eb, 0x7c); /* f64: locals 11..12 */
    if (fn->total_regs > 0) {
        qjs_wb_uleb32(&eb, fn->total_regs);
        qjs_wb_u8(&eb, 0x7e); /* i64: locals 13.. */
    }

    /* Function Prologue: cache $rt, $ctx, $b and load arg_buf/var_buf into Wasm registers */
    w2_local_get(&eb, W2_L_WF);
    w2_i32_load(&eb, (uint32_t)offsetof(QJSWasmFrame, ctx));
    w2_local_set(&eb, W2_L_CTX);
    w2_local_get(&eb, W2_L_WF);
    w2_i32_load(&eb, (uint32_t)offsetof(QJSWasmFrame, rt));
    w2_local_set(&eb, W2_L_RT);
    w2_local_get(&eb, W2_L_WF);
    w2_i32_load(&eb, (uint32_t)offsetof(QJSWasmFrame, b));
    w2_local_set(&eb, W2_L_B);
    w2_emit_load_locals(&eb, fn);

    uint16_t bb_n = fn->bb_count;
    QJSW2CtrlCtx cc;
    memset(&cc, 0, sizeof(cc));
    cc.use_dispatch = mode_dispatch;

    if (!mode_dispatch) {
        /* Compute `open_at[v]` for each forward-target basic block `v` (`1 <= v < bb_n`),
         * plus promote top-level OSR loop headers (`h > 0`, `entry_depth == 0`, not inside an
         * outer loop) as forward targets from prologue! */
        int16_t open_at[QJS_WJIT_MAX_BLOCKS];
        uint8_t is_fwd[QJS_WJIT_MAX_BLOCKS];
        for (uint16_t v = 0; v < bb_n; v++) {
            open_at[v] = -1;
            is_fwd[v] = fn->bbs[v].is_fwd_target;
            if (v > 0) {
                for (uint16_t h = 0; h < v; h++) {
                    if (fn->bbs[h].loop_end_bb >= (int16_t)v)
                        open_at[v] = (int16_t)h; /* last (innermost) h < v <= L_h */
                }
                if (fn->bbs[v].loop_end_bb >= (int16_t)v && open_at[v] == -1 &&
                    fn->bbs[v].entry_depth == 0) {
                    is_fwd[v] = 1u; /* Top-level OSR entry target! */
                }
            }
        }

        /* Open all top-level (`open_at == -1`) forward blocks in reverse order `bb_n-1 .. 1` */
        for (int32_t v = (int32_t)bb_n - 1; v >= 1; v--) {
            if (is_fwd[v] && open_at[v] == -1) {
                w2_block_void(&eb);
                cc.stack[cc.depth].is_loop = 0;
                cc.stack[cc.depth].bb_idx = (uint16_t)v;
                cc.depth++;
            }
        }

        /* OSR entry check when `$entry_pc != 0` */
        w2_local_get(&eb, W2_L_ENTRY_PC);
        w2_if_void(&eb);
        for (uint16_t v = 1; v < bb_n; v++) {
            if (fn->bbs[v].loop_end_bb >= (int16_t)v && open_at[v] == -1 &&
                fn->bbs[v].entry_depth == 0) {
                /* Verify wf->cur_sp == wf->stack_buf before jumping directly to loop header v! */
                w2_local_get(&eb, W2_L_ENTRY_PC);
                w2_i32_const(&eb, (int32_t)fn->bbs[v].bc_start);
                qjs_wb_u8(&eb, 0x46);
                w2_local_get(&eb, W2_L_WF);
                w2_i32_load(&eb, (uint32_t)offsetof(QJSWasmFrame, cur_sp));
                w2_local_get(&eb, W2_L_WF);
                w2_i32_load(&eb, (uint32_t)offsetof(QJSWasmFrame, stack_buf));
                qjs_wb_u8(&eb, 0x46);
                qjs_wb_u8(&eb, 0x71);
                int32_t br_d = w2_find_branch_depth(&cc, 0, v, 1 /* inside if */);
                w2_br_if(&eb, (uint32_t)br_d);
            }
        }
        /* Non-top-level OSR PC -> decline OSR back to caller cleanly without mutating frame */
        w2_i32_const(&eb, -1);
        w2_return(&eb);
        w2_end(&eb);

        for (uint16_t bi = 0; bi < bb_n && !cc.failed && !eb.oom; bi++) {
            /* 1. Close forward block(s) targeting `bi` */
            while (cc.depth > 0 && cc.stack[cc.depth - 1].is_loop == 0 &&
                   cc.stack[cc.depth - 1].bb_idx == bi) {
                w2_end(&eb);
                cc.depth--;
            }
            /* 2. Open loop if `bi` is a loop header, then open inner forward blocks `open_at == bi` */
            if (fn->bbs[bi].loop_end_bb >= (int16_t)bi) {
                w2_loop_void(&eb);
                cc.stack[cc.depth].is_loop = 1;
                cc.stack[cc.depth].bb_idx = bi;
                cc.depth++;
                for (int32_t v = (int32_t)bb_n - 1; v > (int32_t)bi; v--) {
                    if (is_fwd[v] && open_at[v] == (int16_t)bi) {
                        w2_block_void(&eb);
                        cc.stack[cc.depth].is_loop = 0;
                        cc.stack[cc.depth].bb_idx = (uint16_t)v;
                        cc.depth++;
                    }
                }
            }
            /* 3. Emit instructions of BB[bi] */
            for (uint16_t ii = fn->bbs[bi].ir_start; ii < fn->bbs[bi].ir_end; ii++) {
                w2_emit_ir_inst(&eb, fn, &cc, bi, ii);
                if (unlikely(eb.len > max_bytes)) {
                    *out_oversize = true;
                    cc.failed = true;
                    break;
                }
            }

            /* 4. Close any loop(s) whose latch `loop_end_bb` is `bi` (innermost first) */
            while (cc.depth > 0 && cc.stack[cc.depth - 1].is_loop == 1 &&
                   fn->bbs[cc.stack[cc.depth - 1].bb_idx].loop_end_bb == (int16_t)bi) {
                w2_end(&eb);
                cc.depth--;
            }
        }
        if (cc.depth != 0)
            cc.failed = true;
    } else {
        /* Mode B: Universal `loop + br_table` state-machine dispatcher (also supports any OSR BB!) */
        w2_i32_const(&eb, 0);
        w2_local_set(&eb, W2_L_T2);
        w2_local_get(&eb, W2_L_ENTRY_PC);
        w2_if_void(&eb);
        w2_i32_const(&eb, -1);
        w2_local_set(&eb, W2_L_T2);
        for (uint16_t bi = 0; bi < bb_n; bi++) {
            if (fn->bbs[bi].entry_depth == 0) {
                w2_local_get(&eb, W2_L_ENTRY_PC);
                w2_i32_const(&eb, (int32_t)fn->bbs[bi].bc_start);
                qjs_wb_u8(&eb, 0x46);
                w2_if_void(&eb);
                w2_i32_const(&eb, (int32_t)bi);
                w2_local_set(&eb, W2_L_T2);
                w2_end(&eb);
            }
        }
        w2_local_get(&eb, W2_L_T2);
        w2_i32_const(&eb, 0);
        qjs_wb_u8(&eb, 0x48); /* < 0 */
        w2_local_get(&eb, W2_L_WF);
        w2_i32_load(&eb, (uint32_t)offsetof(QJSWasmFrame, cur_sp));
        w2_local_get(&eb, W2_L_WF);
        w2_i32_load(&eb, (uint32_t)offsetof(QJSWasmFrame, stack_buf));
        qjs_wb_u8(&eb, 0x47); /* != */
        qjs_wb_u8(&eb, 0x72);
        w2_if_void(&eb);
        w2_i32_const(&eb, -1);
        w2_return(&eb);
        w2_end(&eb);
        w2_end(&eb);

        w2_loop_void(&eb); /* dispatch loop */
        for (uint16_t k = 0; k < bb_n; k++)
            w2_block_void(&eb);
        w2_local_get(&eb, W2_L_T2);
        qjs_wb_u8(&eb, 0x0e); /* br_table */
        qjs_wb_uleb32(&eb, bb_n);
        for (uint16_t k = 0; k < bb_n; k++)
            qjs_wb_uleb32(&eb, k);
        qjs_wb_uleb32(&eb, bb_n - 1u);

        for (uint16_t bi = 0; bi < bb_n && !eb.oom; bi++) {
            w2_end(&eb); /* close block for BB[bi] */
            for (uint16_t ii = fn->bbs[bi].ir_start; ii < fn->bbs[bi].ir_end; ii++) {
                w2_emit_ir_inst(&eb, fn, &cc, bi, ii);
                if (unlikely(eb.len > max_bytes)) {
                    *out_oversize = true;
                    break;
                }
            }
            if (unlikely(*out_oversize))
                break;
            /* Fallthrough to BB[bi + 1] if block didn't end in unconditional jump/ret/deopt */
            if (bi + 1u < bb_n) {
                uint8_t last_op = (fn->bbs[bi].ir_end > fn->bbs[bi].ir_start)
                                      ? fn->ir[fn->bbs[bi].ir_end - 1u].op
                                      : WJIT_OP_NOP;
                if (last_op != WJIT_OP_JUMP && last_op != WJIT_OP_RET &&
                    last_op != WJIT_OP_RET_UNDEF && last_op != WJIT_OP_DEOPT) {
                    w2_i32_const(&eb, (int32_t)(bi + 1u));
                    w2_local_set(&eb, W2_L_T2);
                    w2_br(&eb, (uint32_t)(bb_n - 1u - bi));
                }
            }
        }
        w2_end(&eb); /* end dispatch loop */
    }

    /* Function safety epilogue (unreachable in well-formed JS bytecode, required by Wasm typecheck) */
    w2_i32_const(&eb, QJS_WJIT_RET_DEOPT);
    w2_end(&eb); /* end func 0 */

    qjs_wb_patch_len5(&eb, body_pos);
    qjs_wb_patch_len5(&eb, sec_code);

    jrt->emit_buf = eb.buf;
    jrt->emit_cap = eb.cap;
    if (eb.len > max_bytes)
        *out_oversize = true;
    if (eb.oom || cc.failed || *out_oversize)
        return false;
    *out_len = eb.len;
    return true;
}

static int32_t qjs_wjit_compile_l2(QJSWasmJitRuntime *jrt, QJSWjitFunc *fn, bool allow_large)
{
    if (qjs_wjit_host_compile_cb <= 0 || qjs_wjit_mode_rt(jrt->rt) != 1 || fn->l2_state == 2u)
        return 0;
    bool force_all = qjs_wjit_is_force_all();
    uint32_t max_bytes = force_all ? 0xffffffffu
                                   : ((fn->backedges == 0u) ? QJS_WJIT_L2_LOOPFREE_MAX_BYTES
                                                            : QJS_WJIT_L2_HARD_MAX_BYTES);
    uint32_t wasm_len = 0;
    bool oversize = false;
    bool ok = false;
    if (fn->structured_ok && fn->bb_count <= 128u)
        ok = qjs_wjit_build_wasm_bytes(jrt, fn, false, max_bytes, &oversize, &wasm_len);
    if (!ok && !oversize)
        ok = qjs_wjit_build_wasm_bytes(jrt, fn, true, max_bytes, &oversize, &wasm_len);
    if (oversize) {
        fn->l2_state = 2u; /* permanently retain in Layer 1 */
        return 0;
    }
    if (!ok || wasm_len == 0) {
        fn->l2_state = 2u;
        return 0;
    }
    if (!force_all && !allow_large && wasm_len > QJS_WJIT_L2_EAGER_MAX_BYTES) {
        fn->l2_promote_work = wasm_len * 8u;
        fn->l2_state = 1u; /* defer until Layer 1 work amortizes compile cost */
        return 0;
    }

    QJSWasmJitHostCompileFn hfn = (QJSWasmJitHostCompileFn)(uintptr_t)qjs_wjit_host_compile_cb;
    int32_t slot = hfn(jrt->emit_buf, wasm_len, fn->uid);
    if (slot > 0) {
        fn->l2_table_idx = slot;
        fn->l2_state = 0u;
        qjs_wjit_stat_l2_compiled++;
        return slot;
    }
    fn->l2_state = 2u;
    return 0;
}

/* ============================================================================
 * Fast Interpreter Hooks (`qjs_wjit_enter` & `qjs_wjit_try_compile_and_enter`)
 * ============================================================================ */

static __attribute__((noinline)) int qjs_wjit_enter(QJSWasmFrame *wf, uint32_t entry_pc_off)
{
    JSRuntime *rt = wf->rt;
    JSFunctionBytecode *b = wf->b;
    if (unlikely(qjs_wjit_call_depth >= 32u || !qjs_wasm_debug_inactive(rt) ||
                 qjs_wjit_mode_rt(rt) == 0))
        return -1;
    QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(rt);
    if (unlikely(!jrt || b->wjit_slot >= jrt->funcs_used))
        return -1;
    QJSWjitFunc *fn = jrt->funcs[b->wjit_slot];
    if (unlikely(!fn))
        return -1;

    /* Lazy upgrade from Layer 1 -> Layer 2 (either host bound after warmup, or deferred large
     * loop reached `QJS_WJIT_L2_LARGE_PROMOTE_WORK` in Layer 1)! */
    if (b->wjit_state == QJS_WJIT_L1 && fn->l2_state != 2u && qjs_wjit_host_compile_cb > 0 &&
        qjs_wjit_mode_rt(rt) == 1) {
        if (fn->l2_state == 0u) {
            if (qjs_wjit_compile_l2(jrt, fn, b->wjit_aot_l2 != 0) > 0)
                b->wjit_state = QJS_WJIT_L2;
        } else if (fn->l1_work >= fn->l2_promote_work || qjs_wjit_is_force_all()) {
            if (qjs_wjit_compile_l2(jrt, fn, true) > 0)
                b->wjit_state = QJS_WJIT_L2;
        }
    }

    qjs_wjit_call_depth++;
#ifdef QJS_DEBUGGER
    if (fn->elide_args_loc >= 0)
        qjs_wjit_dbg_record_elided_argc(jrt, wf->sf, b, wf->var_buf, wf->arg_buf, wf->argc);
#endif
    int res;
    if (b->wjit_state == QJS_WJIT_L2 && fn->l2_table_idx > 0 && qjs_wjit_host_compile_cb > 0 &&
        qjs_wjit_mode_rt(rt) == 1) {
        QJSWjitL2Fn l2fn = (QJSWjitL2Fn)(uintptr_t)fn->l2_table_idx;
        int32_t rc = l2fn(wf, entry_pc_off);
        if (likely(rc >= 0)) {
            qjs_wjit_call_depth--;
            qjs_wjit_stat_l2_entries++;
            if (unlikely(entry_pc_off != 0))
                qjs_wjit_stat_osr_entries++;
            if (unlikely(rc == QJS_WJIT_RET_DEOPT || rc == QJS_WJIT_RET_DEBUG_DEOPT)) {
                qjs_wjit_stat_deopts++;
                uint32_t dpc = (uint32_t)(wf->cur_pc - b->byte_code_buf);
                if (!qjs_wjit_materialize_elided_args(wf, fn, dpc))
                    rc = QJS_WJIT_RET_EXC;
                if (rc == QJS_WJIT_RET_DEOPT && fn->b == b &&
                    unlikely(++fn->deopt_count > 64u && !qjs_wjit_is_force_all()))
                    qjs_wjit_retire_func(wf->rt, b);
            }
            if (unlikely(qjs_wjit_call_depth == 0u && jrt->has_deferred_retire))
                qjs_wjit_sweep_deferred_retires(jrt);
            return (int)rc;
        }
    }
    res = qjs_wjit_run_l1(wf, fn, entry_pc_off);
    qjs_wjit_call_depth--;
    if (unlikely(qjs_wjit_call_depth == 0u && jrt->has_deferred_retire))
        qjs_wjit_sweep_deferred_retires(jrt);
    return res;
}

static __attribute__((noinline)) int qjs_wjit_warmup_and_enter(QJSWasmFrame *wf,
                                                               uint32_t entry_pc_off)
{
    JSRuntime *rt = wf->rt;
    JSFunctionBytecode *b = wf->b;
    if (unlikely(qjs_wjit_env_need_refresh)) {
        qjs_wjit_env_need_refresh = 0;
        qjs_wjit_init_env_slow();
    }
    if (unlikely(qjs_wjit_mode_rt(rt) == 0)) {
        if (rt->jit_policy == 0u)
            b->wjit_state = QJS_WJIT_DECLINED;
        return -1;
    }
    if (unlikely(!qjs_wjit_allow_standalone_l1(rt))) {
        b->wjit_slot = 0;
        return -1;
    }
    if (unlikely(!qjs_wasm_debug_inactive(rt)))
        return -1;

    QJSWasmJitRuntime *jrt = qjs_wjit_ensure_rt(rt);
    if (unlikely(!jrt))
        return -1;

    QJSWjitFunc *fn = qjs_wjit_compile_ir(rt, b);
    if (!fn) {
        b->wjit_state = QJS_WJIT_DECLINED;
        b->wjit_slot = 0;
        qjs_wjit_stat_declined++;
        return -1;
    }

    uint16_t slot;
    if (jrt->free_count > 0) {
        slot = jrt->free_slots[--jrt->free_count];
    } else {
        if (jrt->funcs_used >= 65535u) {
            free(fn);
            b->wjit_state = QJS_WJIT_DECLINED;
            return -1;
        }
        if (jrt->funcs_used >= jrt->funcs_cap) {
            uint32_t ncap = jrt->funcs_cap ? jrt->funcs_cap * 2u : 64u;
            if (ncap > 65535u)
                ncap = 65535u;
            QJSWjitFunc **nf = (QJSWjitFunc **)realloc(jrt->funcs, sizeof(QJSWjitFunc *) * ncap);
            if (!nf) {
                free(fn);
                return -1;
            }
            jrt->funcs = nf;
            uint16_t *ns = (uint16_t *)realloc(jrt->free_slots, sizeof(uint16_t) * ncap);
            if (!ns) {
                free(fn);
                return -1;
            }
            jrt->free_slots = ns;
            jrt->funcs_cap = ncap;
        }
        slot = (uint16_t)jrt->funcs_used++;
    }

    jrt->funcs[slot] = fn;
    b->wjit_slot = slot;
    if (fn->elide_args_loc >= 0)
        jrt->has_elided_args_code = 1u;
    qjs_wjit_stat_l1_compiled++;

    if (qjs_wjit_compile_l2(jrt, fn, b->wjit_aot_l2 != 0) > 0) {
        b->wjit_state = QJS_WJIT_L2;
    } else if (fn->backedges == 0u && fn->l2_state == 2u && !qjs_wjit_is_force_all()) {
        b->wjit_state = QJS_WJIT_DECLINED;
        return -1;
    } else {
        b->wjit_state = QJS_WJIT_L1;
    }

    return qjs_wjit_enter(wf, entry_pc_off);
}

static __attribute__((noinline, cold)) int qjs_wjit_dispatch_cold(QJSWasmFrame *wf,
                                                                  uint32_t entry_pc_off)
{
    JSFunctionBytecode *b = wf->b;
    if (b->wjit_state >= QJS_WJIT_L1)
        return qjs_wjit_enter(wf, entry_pc_off);
    return qjs_wjit_warmup_and_enter(wf, entry_pc_off);
}

static __attribute__((noinline, cold)) int qjs_wjit_top_entry(QJSWasmFrame *wf, JSValue *out_ret)
{
    JSFunctionBytecode *b = wf->b;
    if (unlikely(qjs_wjit_mode_rt(wf->rt) == 0)) {
        if (wf->rt->jit_policy == 0u)
            b->wjit_state = QJS_WJIT_DECLINED;
        qjs_wasm_next_wf = wf;
        return 0;
    }
    if (unlikely(!qjs_wjit_allow_standalone_l1(wf->rt))) {
        qjs_wasm_next_wf = wf;
        return 0;
    }
    if (wf->cur_pc == b->byte_code_buf &&
        (b->wjit_state >= QJS_WJIT_L1 || ++b->wjit_slot >= qjs_wjit_hot_thresh)) {
        int wrc = qjs_wjit_dispatch_cold(wf, 0);
        if (wrc == QJS_WJIT_RET_DONE) {
            int drc = qjs_wasm_cold_done(wf, wf->ret_val);
            if (drc == QJS_WASM_STEP_RETURN) {
                *out_ret = qjs_wasm_next_wf->ret_val;
                return 1;
            }
            return 0;
        }
        if (wrc == QJS_WJIT_RET_EXC) {
            int erc = qjs_wasm_cold_exception(wf);
            if (erc == QJS_WASM_STEP_RETURN) {
                *out_ret = qjs_wasm_next_wf->ret_val;
                return 1;
            }
            return 0;
        }
    }
    /* Restore qjs_wasm_next_wf = wf AFTER nested calls inside qjs_wjit_dispatch_cold! */
    qjs_wasm_next_wf = wf;
    if (b->wjit_state == QJS_WJIT_COLD && wf->ctx->interrupt_counter > 64)
        wf->ctx->interrupt_counter = 64;
    return 0;
}

/* ============================================================================
 * Exported Zero-Import WASI Host Bridge API
 * ============================================================================ */

#if defined(__wasm__) && (defined(__GNUC__) || defined(__clang__))
#define QJS_WJIT_EXPORT(name_) __attribute__((visibility("default"), export_name(name_)))
#else
#define QJS_WJIT_EXPORT(name_)
#endif

/* Note: QJS_WasmJitBindHost and QJS_WasmJitGetStats may be invoked by the JS
 * host BEFORE `wasi.start(instance)` initializes WASI `environ`, so they must
 * NOT call `getenv()` when `qjs_wjit_env_mode < 0`! */
QJS_WJIT_EXPORT("QJS_WasmJitBindHost")
int32_t QJS_WasmJitBindHost(int32_t compile_cb_idx)
{
    int mode = (qjs_wjit_env_mode < 0) ? 1 : (int)qjs_wjit_env_mode;
    int def = qjs_turbo_default_jit_disabled();
    if (def == 1)
        mode = 0;
    else if (def == 0)
        mode = qjs_wjit_env_layer1 ? 2 : 1;
    if (compile_cb_idx > 0) {
        qjs_wjit_host_compile_cb = compile_cb_idx;
        if (qjs_wjit_env_mode >= 0)
            qjs_wjit_sync_proc_gate();
        else if (def != 1)
            qjs_wjit_proc_can_tier = 1u;
        return (mode == 0) ? 0 : (mode == 2) ? 1 : 2;
    }
    qjs_wjit_host_compile_cb = 0;
    if (qjs_wjit_env_mode >= 0) {
        qjs_wjit_sync_proc_gate();
    } else {
#ifdef QJS_WASM_PORTABLE_WJIT
        if (def == 1)
            qjs_wjit_proc_can_tier = 0u;
#else
        if (def != 0)
            qjs_wjit_proc_can_tier = 0u;
#endif
    }
    if (mode == 0)
        return 0;
#ifdef QJS_WASM_PORTABLE_WJIT
    return 1;
#else
    return (mode == 2 || qjs_wjit_env_explicit_on || def == 0) ? 1 : 0;
#endif
}

QJS_WJIT_EXPORT("QJS_WasmJitGetAbiTable")
const QJSWasmJitAbiTable *QJS_WasmJitGetAbiTable(void)
{
    return &qjs_wjit_abi_table;
}

QJS_WJIT_EXPORT("QJS_WasmJitGetStats")
uint32_t QJS_WasmJitGetStats(uint32_t *out_stats8)
{
    int mode = (qjs_wjit_env_mode < 0) ? 1 : (int)qjs_wjit_env_mode;
    int def = qjs_turbo_default_jit_disabled();
    if (def == 1)
        mode = 0;
    else if (def == 0)
        mode = qjs_wjit_env_layer1 ? 2 : 1;
    uint32_t active;
    if (mode == 0) {
        active = 0u;
    } else if (mode == 1 && qjs_wjit_host_compile_cb > 0) {
        active = 2u;
    } else {
#ifdef QJS_WASM_PORTABLE_WJIT
        active = 1u;
#else
        active = 0u;
        if (mode == 2 || qjs_wjit_env_explicit_on || def == 0)
            active = 1u;
#endif
    }
    if (out_stats8) {
        out_stats8[QJS_WJIT_STAT_ACTIVE_LAYER] = active;
        out_stats8[QJS_WJIT_STAT_L1_COMPILED] = qjs_wjit_stat_l1_compiled;
        out_stats8[QJS_WJIT_STAT_L2_COMPILED] = qjs_wjit_stat_l2_compiled;
        out_stats8[QJS_WJIT_STAT_DECLINED] = qjs_wjit_stat_declined;
        out_stats8[QJS_WJIT_STAT_L1_ENTRIES] = qjs_wjit_stat_l1_entries;
        out_stats8[QJS_WJIT_STAT_L2_ENTRIES] = qjs_wjit_stat_l2_entries;
        out_stats8[QJS_WJIT_STAT_OSR_ENTRIES] = qjs_wjit_stat_osr_entries;
        out_stats8[QJS_WJIT_STAT_DEOPTS] = qjs_wjit_stat_deopts;
    }
    return active;
}
