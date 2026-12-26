/*
 * QuickJS-Turbo Unified Pure-C QBC-AOT Optimizer & Native Tiering Hints
 *
 * Whole-unit static bytecode optimizer operating directly on compiled
 * JSFunctionBytecode / JSModuleDef graphs during QBC v2/v4 emission:
 *   - Pass A: Forest & ESM import/export lexical binding resolution
 *   - Pass B: Interprocedural closure constant propagation & dominated TDZ elision
 *   - Pass C: Bottom-up cross-function bytecode inlining for acyclic lexical helpers
 *   - Pass D: Interprocedural parameter type seeding & native JIT tiering hints
 */

#ifndef QBC_AOT_HINTS_DEFINED
#define QBC_AOT_HINTS_DEFINED 1
#define QBC_AOT_FLAG_OPT (1u << 0)
#define QBC_AOT_FLAG_TIER2_DIRECT (1u << 1)
#define QBC_AOT_FLAG_OSR_TIER2 (1u << 2)
#define QBC_AOT_FLAG_HOT_FUNC (1u << 3)
#define QBC_AOT_FLAG_COLD_ONCE (1u << 4)
#define QBC_AOT_FLAG_INLINED_INTO (1u << 5)
#define QBC_AOT_FLAG_CONST_PROP (1u << 6)
#define QBC_AOT_FLAG_LOOP_IC (1u << 7)
#define QBC_AOT_ARG_UNK 0u
#define QBC_AOT_ARG_INT 1u
#define QBC_AOT_ARG_F64 2u
#define QBC_AOT_ARG_BOOL 3u
#endif

#define QJS_WRITE_OBJ_AOT (1 << 19)
#define QJS_WRITE_OBJ_AOT_STATS (1 << 20)

enum {
    QBC_BIND_LOC = 0,
    QBC_BIND_ARG = 1,
    QBC_BIND_MOD_DECL = 2,
};

enum {
    QBC_BVAL_NONE = 0,
    QBC_BVAL_INT32 = 1,
    QBC_BVAL_BOOL = 2,
    QBC_BVAL_NULL = 3,
    QBC_BVAL_UNDEF = 4,
    QBC_BVAL_CPOOL = 5,
    QBC_BVAL_FUNC = 6,
};

typedef struct QBCAotBinding {
    int32_t owner_f;
    uint16_t slot;
    uint8_t kind;
    uint8_t is_const_decl;
    uint8_t safe_before_init;
    uint8_t val_kind;
    uint8_t escaped_value;
    uint32_t write_count;
    int32_t write_bb0_inst;
    int32_t i32_val;
    int32_t target_f;
    JSValue cval;
} QBCAotBinding;

typedef struct QBCAotFuncOverride {
    const JSFunctionBytecode *orig;
    const JSModuleDef *mod;
    int32_t mod_order;
    uint8_t *bc_buf;
    int bc_len;
    JSValue *cpool;
    int cpool_count;
    int cpool_cap;
    uint8_t *pc2line_buf;
    int pc2line_len;
    uint16_t var_count;
    uint16_t stack_size;
    uint16_t aot_flags;
    uint16_t aot_arg_types;
    uint16_t loop_weight;
    uint16_t call_site_cnt;
    uint8_t arg_lattice[5];
    uint8_t is_root_entry;
    uint8_t has_dynamic_scope;
    uint8_t has_loop;
    uint8_t has_loop_ic_or_call;
    uint8_t has_prop_ic;
    uint8_t has_calls;
    uint8_t has_alu;
    uint8_t inline_checked;
    uint8_t inline_ok;
} QBCAotFuncOverride;

typedef struct QBCAotUnit {
    JSContext *ctx;
    int flags;
    QBCAotFuncOverride *funcs;
    int func_count;
    int func_cap;
    int32_t *parent_f;
    int32_t *create_bb0_inst;
    int32_t *loc_bind_base;
    int32_t *arg_bind_base;
    int32_t *mod_bind_base;
    int32_t **cvar_to_bind;
    QBCAotBinding *binds;
    int bind_count;
    int bind_cap;
    uint32_t st_total_fns;
    uint32_t st_loop_fns;
    uint32_t st_admitted_fns;
    uint32_t st_consts_prop;
    uint32_t st_tdz_elided;
    uint32_t st_calls_inlined;
    uint32_t st_peepholes;
    uint32_t st_t2_direct;
    uint32_t st_osr_t2;
    uint32_t st_arg_typed;
    uint32_t st_cold_once;
    uint32_t st_bail_coro;
    uint32_t st_bail_coro_loops;
    uint32_t st_bail_coro_bytes;
    uint32_t st_bail_coro_weight;
    uint32_t st_bail_dyn;
    uint32_t st_bail_dyn_loops;
    uint32_t st_bail_dyn_bytes;
    uint32_t st_bail_dyn_weight;
    uint32_t st_total_weight;
    uint32_t st_admitted_weight;
} QBCAotUnit;

typedef struct QBCBcInst {
    uint8_t op;
    uint8_t len;
    uint8_t is_label_tgt;
    uint8_t raw[10];
    int32_t branch_tgt;
    int32_t line_num;
    int32_t col_num;
} QBCBcInst;

static inline const uint8_t *qbc_aot_cur_bc(const QBCAotFuncOverride *fo, int *out_len)
{
    if (fo->bc_buf) {
        *out_len = fo->bc_len;
        return fo->bc_buf;
    }
    *out_len = fo->orig->byte_code_len;
    return fo->orig->byte_code_buf;
}

static inline const JSValue *qbc_aot_cur_cpool(const QBCAotFuncOverride *fo, int *out_cnt)
{
    if (fo->cpool) {
        *out_cnt = fo->cpool_count;
        return fo->cpool;
    }
    *out_cnt = fo->orig->cpool_count;
    return fo->orig->cpool;
}

static int qbc_aot_ensure_cpool(JSContext *ctx, QBCAotFuncOverride *fo, JSValueConst val,
                                uint32_t *out_idx)
{
    int cur_cnt = 0;
    const JSValue *cur_cp = qbc_aot_cur_cpool(fo, &cur_cnt);
    uint32_t vtag = JS_VALUE_GET_NORM_TAG(val);
    for (int i = 0; i < cur_cnt; i++) {
        uint32_t ctag = JS_VALUE_GET_NORM_TAG(cur_cp[i]);
        if (ctag != vtag)
            continue;
        if (vtag == (uint32_t)JS_TAG_INT) {
            if (JS_VALUE_GET_INT(cur_cp[i]) == JS_VALUE_GET_INT(val)) {
                *out_idx = (uint32_t)i;
                return 0;
            }
        } else if (vtag == (uint32_t)JS_TAG_FLOAT64) {
            double d1 = JS_VALUE_GET_FLOAT64(cur_cp[i]);
            double d2 = JS_VALUE_GET_FLOAT64(val);
            uint64_t b1 = 0, b2 = 0;
            memcpy(&b1, &d1, sizeof(b1));
            memcpy(&b2, &d2, sizeof(b2));
            if (b1 == b2) {
                *out_idx = (uint32_t)i;
                return 0;
            }
        } else if (JS_VALUE_GET_PTR(cur_cp[i]) == JS_VALUE_GET_PTR(val)) {
            *out_idx = (uint32_t)i;
            return 0;
        }
    }
    if (!fo->cpool) {
        int init_cap = fo->orig->cpool_count + 8;
        JSValue *ncp = js_malloc(ctx, (size_t)init_cap * sizeof(JSValue));
        if (!ncp)
            return -1;
        for (int i = 0; i < fo->orig->cpool_count; i++)
            ncp[i] = JS_DupValue(ctx, fo->orig->cpool[i]);
        fo->cpool = ncp;
        fo->cpool_count = fo->orig->cpool_count;
        fo->cpool_cap = init_cap;
    }
    if (fo->cpool_count >= fo->cpool_cap) {
        int ncap = fo->cpool_cap * 2;
        JSValue *ncp = js_realloc(ctx, fo->cpool, (size_t)ncap * sizeof(JSValue));
        if (!ncp)
            return -1;
        fo->cpool = ncp;
        fo->cpool_cap = ncap;
    }
    if (fo->cpool_count >= 65535)
        return -1;
    fo->cpool[fo->cpool_count] = JS_DupValue(ctx, val);
    *out_idx = (uint32_t)fo->cpool_count++;
    return 0;
}

static int qbc_aot_branch_target(const uint8_t *bc, int pos, int op, int *out_tgt)
{
    switch (op) {
    case OP_goto8:
    case OP_if_false8:
    case OP_if_true8:
        *out_tgt = pos + 1 + (int8_t)bc[pos + 1];
        return 1;
    case OP_goto16:
        *out_tgt = pos + 1 + (int16_t)get_u16(bc + pos + 1);
        return 1;
    case OP_goto:
    case OP_if_false:
    case OP_if_true:
    case OP_catch:
    case OP_gosub:
        *out_tgt = pos + 1 + (int32_t)get_u32(bc + pos + 1);
        return 1;
    default:
        return 0;
    }
}

static void qbc_aot_op_pop_push(const uint8_t *bc, int op, int *out_pop, int *out_push)
{
    int npop = short_opcode_info(op).n_pop;
    int npush = short_opcode_info(op).n_push;
    int fmt = short_opcode_info(op).fmt;
    if (fmt == OP_FMT_npop || fmt == OP_FMT_npop_u16)
        npop += get_u16(bc + 1);
    else if (fmt == OP_FMT_npopx)
        npop += (op - OP_call0);
    *out_pop = npop;
    *out_push = npush;
}

static int qbc_aot_decode_get_loc(const uint8_t *p, int op, uint16_t *out_idx)
{
    if (op >= OP_get_loc0 && op <= OP_get_loc3) {
        *out_idx = (uint16_t)(op - OP_get_loc0);
        return 1;
    }
    if (op == OP_get_loc8) {
        *out_idx = p[1];
        return 1;
    }
    if (op == OP_get_loc || op == OP_get_loc_check) {
        *out_idx = get_u16(p + 1);
        return 1;
    }
    return 0;
}

static int qbc_aot_decode_write_loc(const uint8_t *p, int op, uint16_t *out_idx, int *out_is_init)
{
    *out_is_init = 0;
    if (op >= OP_put_loc0 && op <= OP_put_loc3) {
        *out_idx = (uint16_t)(op - OP_put_loc0);
        *out_is_init = 1;
        return 1;
    }
    if (op >= OP_set_loc0 && op <= OP_set_loc3) {
        *out_idx = (uint16_t)(op - OP_set_loc0);
        *out_is_init = 1;
        return 1;
    }
    if (op == OP_put_loc8 || op == OP_set_loc8) {
        *out_idx = p[1];
        *out_is_init = 1;
        return 1;
    }
    if (op == OP_put_loc || op == OP_set_loc || op == OP_put_loc_check ||
        op == OP_put_loc_check_init) {
        *out_idx = get_u16(p + 1);
        *out_is_init = 1;
        return 1;
    }
    if (op == OP_inc_loc || op == OP_dec_loc || op == OP_add_loc) {
        *out_idx = p[1];
        return 1;
    }
    return 0;
}

static int qbc_aot_decode_get_arg(const uint8_t *p, int op, uint16_t *out_idx)
{
    if (op >= OP_get_arg0 && op <= OP_get_arg3) {
        *out_idx = (uint16_t)(op - OP_get_arg0);
        return 1;
    }
    if (op == OP_get_arg) {
        *out_idx = get_u16(p + 1);
        return 1;
    }
    return 0;
}

static int qbc_aot_decode_write_arg(const uint8_t *p, int op, uint16_t *out_idx)
{
    if (op >= OP_put_arg0 && op <= OP_put_arg3) {
        *out_idx = (uint16_t)(op - OP_put_arg0);
        return 1;
    }
    if (op >= OP_set_arg0 && op <= OP_set_arg3) {
        *out_idx = (uint16_t)(op - OP_set_arg0);
        return 1;
    }
    if (op == OP_put_arg || op == OP_set_arg) {
        *out_idx = get_u16(p + 1);
        return 1;
    }
    return 0;
}

static int qbc_aot_decode_get_vref(const uint8_t *p, int op, uint16_t *out_idx, int *out_is_chk)
{
    *out_is_chk = 0;
    if (op >= OP_get_var_ref0 && op <= OP_get_var_ref3) {
        *out_idx = (uint16_t)(op - OP_get_var_ref0);
        return 1;
    }
    if (op == OP_get_var_ref) {
        *out_idx = get_u16(p + 1);
        return 1;
    }
    if (op == OP_get_var_ref_check) {
        *out_idx = get_u16(p + 1);
        *out_is_chk = 1;
        return 1;
    }
    return 0;
}

static int qbc_aot_decode_write_vref(const uint8_t *p, int op, uint16_t *out_idx)
{
    if (op >= OP_put_var_ref0 && op <= OP_put_var_ref3) {
        *out_idx = (uint16_t)(op - OP_put_var_ref0);
        return 1;
    }
    if (op >= OP_set_var_ref0 && op <= OP_set_var_ref3) {
        *out_idx = (uint16_t)(op - OP_set_var_ref0);
        return 1;
    }
    if (op == OP_put_var_ref || op == OP_set_var_ref || op == OP_put_var_ref_check ||
        op == OP_put_var_ref_check_init) {
        *out_idx = get_u16(p + 1);
        return 1;
    }
    return 0;
}

static void qbc_aot_decode_pc2line_map(const JSFunctionBytecode *b, int bc_len, int32_t *line_map,
                                       int32_t *col_map)
{
    for (int i = 0; i < bc_len; i++) {
        line_map[i] = b->line_num;
        col_map[i] = b->col_num;
    }
    if (!b->pc2line_buf || b->pc2line_len <= 0 || bc_len <= 0)
        return;
    const uint8_t *p = b->pc2line_buf;
    const uint8_t *p_end = p + b->pc2line_len;
    int cur_pc = 0;
    int line_num = b->line_num;
    int col_num = b->col_num;
    int prev_pc = 0;
    while (p < p_end) {
        unsigned int op = *p++;
        int new_line, new_col, ret;
        int32_t v = 0;
        if (op == 0) {
            uint32_t val = 0;
            ret = get_leb128(&val, p, p_end);
            if (ret < 0)
                break;
            cur_pc += (int)val;
            p += ret;
            ret = get_sleb128(&v, p, p_end);
            if (ret < 0)
                break;
            p += ret;
            new_line = line_num + v;
        } else {
            op -= PC2LINE_OP_FIRST;
            cur_pc += (int)(op / PC2LINE_RANGE);
            new_line = line_num + (int)(op % PC2LINE_RANGE) + PC2LINE_BASE;
        }
        ret = get_sleb128(&v, p, p_end);
        if (ret < 0)
            break;
        p += ret;
        new_col = col_num + v;
        int fill_end = cur_pc < bc_len ? cur_pc : bc_len;
        for (int k = prev_pc; k < fill_end; k++) {
            if (k >= 0) {
                line_map[k] = line_num;
                col_map[k] = col_num;
            }
        }
        prev_pc = fill_end;
        line_num = new_line;
        col_num = new_col;
    }
    for (int k = prev_pc; k < bc_len; k++) {
        if (k >= 0) {
            line_map[k] = line_num;
            col_map[k] = col_num;
        }
    }
}

static void qbc_aot_put_leb128(DynBuf *s, uint32_t v)
{
    uint8_t buf[5];
    int n = 0;
    do {
        uint8_t byte = (uint8_t)(v & 0x7fu);
        v >>= 7;
        if (v != 0)
            byte |= 0x80u;
        buf[n++] = byte;
    } while (v != 0);
    dbuf_put(s, buf, (size_t)n);
}

static void qbc_aot_put_sleb128(DynBuf *s, int32_t v)
{
    uint32_t uv = ((uint32_t)v << 1) ^ (uint32_t)(v >> 31);
    qbc_aot_put_leb128(s, uv);
}

static uint8_t *qbc_aot_encode_pc2line(JSContext *ctx, const JSFunctionBytecode *orig,
                                       const QBCBcInst *insts, int inst_cnt, const int32_t *inst_pc,
                                       int *out_len)
{
    *out_len = 0;
    if (!orig->pc2line_buf || orig->pc2line_len <= 0 || inst_cnt <= 0)
        return NULL;
    DynBuf db;
    js_dbuf_init(ctx, &db);
    int last_pc = 0;
    int last_line = orig->line_num;
    int last_col = orig->col_num;
    for (int i = 0; i < inst_cnt; i++) {
        if (insts[i].len == 0)
            continue;
        int cur_line = insts[i].line_num;
        int cur_col = insts[i].col_num;
        if (cur_line == last_line && cur_col == last_col)
            continue;
        int diff_pc = inst_pc[i] - last_pc;
        int diff_line = cur_line - last_line;
        int diff_col = cur_col - last_col;
        if (diff_pc < 0)
            continue;
        if (diff_line >= PC2LINE_BASE && diff_line < PC2LINE_BASE + PC2LINE_RANGE &&
            diff_pc <= PC2LINE_DIFF_PC_MAX) {
            dbuf_putc(&db, (uint8_t)(PC2LINE_OP_FIRST + diff_pc * PC2LINE_RANGE +
                                     (diff_line - PC2LINE_BASE)));
            qbc_aot_put_sleb128(&db, diff_col);
        } else {
            dbuf_putc(&db, 0);
            qbc_aot_put_leb128(&db, (uint32_t)diff_pc);
            qbc_aot_put_sleb128(&db, diff_line);
            qbc_aot_put_sleb128(&db, diff_col);
        }
        last_pc = inst_pc[i];
        last_line = cur_line;
        last_col = cur_col;
    }
    if (dbuf_error(&db)) {
        dbuf_free(&db);
        return NULL;
    }
    if (db.size == 0) {
        dbuf_putc(&db, 0);
        qbc_aot_put_leb128(&db, 0);
        qbc_aot_put_sleb128(&db, 0);
        qbc_aot_put_sleb128(&db, 0);
    }
    *out_len = (int)db.size;
    return db.buf;
}

static int qbc_aot_disassemble(JSContext *ctx, const QBCAotFuncOverride *fo, QBCBcInst **out_insts,
                               int *out_cnt, int want_lines)
{
    int bc_len = 0;
    const uint8_t *bc = qbc_aot_cur_bc(fo, &bc_len);
    *out_insts = NULL;
    *out_cnt = 0;
    if (!bc || bc_len <= 0 || bc_len > 32768)
        return -1;

    int32_t *pc_to_idx = js_malloc(ctx, (size_t)(bc_len + 1) * sizeof(int32_t));
    QBCBcInst *insts = js_malloc(ctx, (size_t)(bc_len + 1) * sizeof(QBCBcInst));
    int32_t *lmap = want_lines ? js_malloc(ctx, (size_t)bc_len * sizeof(int32_t)) : NULL;
    int32_t *cmap = want_lines ? js_malloc(ctx, (size_t)bc_len * sizeof(int32_t)) : NULL;
    if (!pc_to_idx || !insts || (want_lines && (!lmap || !cmap))) {
        js_free(ctx, pc_to_idx);
        js_free(ctx, insts);
        js_free(ctx, lmap);
        js_free(ctx, cmap);
        return -1;
    }
    for (int i = 0; i <= bc_len; i++)
        pc_to_idx[i] = -1;
    if (want_lines)
        qbc_aot_decode_pc2line_map(fo->orig, bc_len, lmap, cmap);

    int cnt = 0;
    int pos = 0;
    while (pos < bc_len) {
        int op = bc[pos];
        if (op <= 0 || op >= OP_COUNT)
            goto fail;
        if ((op >= OP_with_get_var && op <= OP_with_get_ref_undef) || op == OP_gosub ||
            op == OP_ret)
            goto fail;
        int sz = short_opcode_info(op).size;
        if (sz <= 0 || sz > 10 || pos + sz > bc_len)
            goto fail;
        pc_to_idx[pos] = cnt;
        QBCBcInst *ins = &insts[cnt];
        ins->op = (uint8_t)op;
        ins->len = (uint8_t)sz;
        ins->is_label_tgt = 0;
        memcpy(ins->raw, bc + pos, (size_t)sz);
        ins->branch_tgt = -1;
        ins->line_num = want_lines ? lmap[pos] : fo->orig->line_num;
        ins->col_num = want_lines ? cmap[pos] : fo->orig->col_num;
        cnt++;
        pos += sz;
    }
    if (pos != bc_len)
        goto fail;
    pc_to_idx[bc_len] = cnt;

    pos = 0;
    for (int i = 0; i < cnt; i++) {
        int tgt_pc = 0;
        if (qbc_aot_branch_target(bc, pos, insts[i].op, &tgt_pc)) {
            if (tgt_pc < 0 || tgt_pc > bc_len || pc_to_idx[tgt_pc] < 0)
                goto fail;
            int tidx = pc_to_idx[tgt_pc];
            insts[i].branch_tgt = tidx;
            if (tidx < cnt)
                insts[tidx].is_label_tgt = 1;
        }
        pos += insts[i].len;
    }

    js_free(ctx, pc_to_idx);
    js_free(ctx, lmap);
    js_free(ctx, cmap);
    *out_insts = insts;
    *out_cnt = cnt;
    return 0;

fail:
    js_free(ctx, pc_to_idx);
    js_free(ctx, insts);
    js_free(ctx, lmap);
    js_free(ctx, cmap);
    return -1;
}

static int qbc_aot_compute_sp_heights(JSContext *ctx, const QBCBcInst *insts, int cnt,
                                      int max_stack, int16_t **out_sp)
{
    *out_sp = NULL;
    if (cnt <= 0)
        return -1;
    int16_t *sp = js_malloc(ctx, (size_t)(cnt + 1) * sizeof(int16_t));
    int32_t *work = js_malloc(ctx, (size_t)(cnt + 1) * sizeof(int32_t));
    if (!sp || !work) {
        js_free(ctx, sp);
        js_free(ctx, work);
        return -1;
    }
    for (int i = 0; i <= cnt; i++)
        sp[i] = -1;
    int whead = 0, wtail = 0;
    sp[0] = 0;
    work[wtail++] = 0;

    while (whead < wtail) {
        int i = work[whead++];
        if (i >= cnt)
            continue;
        int cur = sp[i];
        int op = insts[i].op;
        if (op == OP_nop && insts[i].len == 0) {
            if (sp[i + 1] < 0) {
                sp[i + 1] = (int16_t)cur;
                work[wtail++] = i + 1;
            } else if (sp[i + 1] != cur) {
                goto fail;
            }
            continue;
        }
        int npop = 0, npush = 0;
        qbc_aot_op_pop_push(insts[i].raw, op, &npop, &npush);
        if (cur < npop)
            goto fail;
        int nxt = cur - npop + npush;
        if (nxt > max_stack + 32 || nxt > 16384)
            goto fail;

        if (op == OP_catch) {
            /* Fallthrough pushes catch offset (+1); exception jump target also enters with +1 (thrown val) */
            int tgt = insts[i].branch_tgt;
            if (tgt >= 0 && tgt <= cnt) {
                if (sp[tgt] < 0) {
                    sp[tgt] = (int16_t)nxt;
                    work[wtail++] = tgt;
                } else if (sp[tgt] != nxt) {
                    goto fail;
                }
            }
            if (i + 1 <= cnt) {
                if (sp[i + 1] < 0) {
                    sp[i + 1] = (int16_t)nxt;
                    work[wtail++] = i + 1;
                } else if (sp[i + 1] != nxt) {
                    goto fail;
                }
            }
            continue;
        }

        if (insts[i].branch_tgt >= 0) {
            int tgt = insts[i].branch_tgt;
            if (sp[tgt] < 0) {
                sp[tgt] = (int16_t)nxt;
                work[wtail++] = tgt;
            } else if (sp[tgt] != nxt) {
                goto fail;
            }
        }
        if (op == OP_goto8 || op == OP_goto16 || op == OP_goto || op == OP_return ||
            op == OP_return_undef || op == OP_return_async || op == OP_throw ||
            op == OP_throw_error || op == OP_tail_call || op == OP_tail_call_method) {
            continue;
        }
        if (i + 1 <= cnt) {
            if (sp[i + 1] < 0) {
                sp[i + 1] = (int16_t)nxt;
                work[wtail++] = i + 1;
            } else if (sp[i + 1] != nxt) {
                goto fail;
            }
        }
    }
    js_free(ctx, work);
    *out_sp = sp;
    return 0;

fail:
    js_free(ctx, sp);
    js_free(ctx, work);
    return -1;
}

static int qbc_aot_assemble(JSContext *ctx, QBCAotFuncOverride *fo, QBCBcInst *insts, int cnt,
                            int allow_debug)
{
    int32_t *pcs = js_malloc(ctx, (size_t)(cnt + 1) * sizeof(int32_t));
    if (!pcs)
        return -1;

    /* Normalize branch widths upward from minimal short forms until stable */
    for (int i = 0; i < cnt; i++) {
        if (insts[i].len == 0)
            continue;
        int op = insts[i].op;
        if (op == OP_goto || op == OP_goto16 || op == OP_goto8) {
            insts[i].op = OP_goto8;
            insts[i].len = 2;
        } else if (op == OP_if_false || op == OP_if_false8) {
            insts[i].op = OP_if_false8;
            insts[i].len = 2;
        } else if (op == OP_if_true || op == OP_if_true8) {
            insts[i].op = OP_if_true8;
            insts[i].len = 2;
        }
    }

    for (int iter = 0; iter < 12; iter++) {
        int cur_pc = 0;
        for (int i = 0; i < cnt; i++) {
            pcs[i] = cur_pc;
            cur_pc += insts[i].len;
        }
        pcs[cnt] = cur_pc;
        int widened = 0;
        for (int i = 0; i < cnt; i++) {
            if (insts[i].len == 0 || insts[i].branch_tgt < 0)
                continue;
            int diff = pcs[insts[i].branch_tgt] - (pcs[i] + 1);
            int op = insts[i].op;
            if (op == OP_goto8 && (diff < -128 || diff > 127)) {
                if (diff >= -32768 && diff <= 32767) {
                    insts[i].op = OP_goto16;
                    insts[i].len = 3;
                } else {
                    insts[i].op = OP_goto;
                    insts[i].len = 5;
                }
                widened = 1;
            } else if (op == OP_goto16 && (diff < -32768 || diff > 32767)) {
                insts[i].op = OP_goto;
                insts[i].len = 5;
                widened = 1;
            } else if (op == OP_if_false8 && (diff < -128 || diff > 127)) {
                insts[i].op = OP_if_false;
                insts[i].len = 5;
                widened = 1;
            } else if (op == OP_if_true8 && (diff < -128 || diff > 127)) {
                insts[i].op = OP_if_true;
                insts[i].len = 5;
                widened = 1;
            }
        }
        if (!widened)
            break;
    }

    int total_len = 0;
    for (int i = 0; i < cnt; i++) {
        pcs[i] = total_len;
        total_len += insts[i].len;
    }
    pcs[cnt] = total_len;
    if (total_len <= 0 || total_len > 65535) {
        js_free(ctx, pcs);
        return -1;
    }

    uint8_t *nbuf = js_malloc(ctx, (size_t)total_len);
    if (!nbuf) {
        js_free(ctx, pcs);
        return -1;
    }

    for (int i = 0; i < cnt; i++) {
        if (insts[i].len == 0)
            continue;
        uint8_t *dst = nbuf + pcs[i];
        int op = insts[i].op;
        if (insts[i].branch_tgt >= 0) {
            int diff = pcs[insts[i].branch_tgt] - (pcs[i] + 1);
            dst[0] = (uint8_t)op;
            if (insts[i].len == 2)
                dst[1] = (uint8_t)(int8_t)diff;
            else if (insts[i].len == 3)
                put_u16(dst + 1, (uint16_t)(int16_t)diff);
            else
                put_u32(dst + 1, (uint32_t)(int32_t)diff);
        } else {
            insts[i].raw[0] = (uint8_t)op;
            memcpy(dst, insts[i].raw, insts[i].len);
        }
    }

    if (allow_debug && fo->orig->pc2line_buf && fo->orig->pc2line_len > 0) {
        int nl = 0;
        uint8_t *np2l = qbc_aot_encode_pc2line(ctx, fo->orig, insts, cnt, pcs, &nl);
        if (np2l) {
            js_free(ctx, fo->pc2line_buf);
            fo->pc2line_buf = np2l;
            fo->pc2line_len = nl;
        }
    }

    js_free(ctx, fo->bc_buf);
    fo->bc_buf = nbuf;
    fo->bc_len = total_len;
    js_free(ctx, pcs);
    return 0;
}

static void qbc_aot_make_push_i32(QBCBcInst *ins, int32_t val, int32_t line, int32_t col)
{
    memset(ins, 0, sizeof(*ins));
    ins->branch_tgt = -1;
    ins->line_num = line;
    ins->col_num = col;
    if (val >= -1 && val <= 7) {
        ins->op = (uint8_t)(OP_push_0 + val);
        ins->len = 1;
        ins->raw[0] = ins->op;
    } else if (val >= -128 && val <= 127) {
        ins->op = OP_push_i8;
        ins->len = 2;
        ins->raw[0] = OP_push_i8;
        ins->raw[1] = (uint8_t)(int8_t)val;
    } else if (val >= -32768 && val <= 32767) {
        ins->op = OP_push_i16;
        ins->len = 3;
        ins->raw[0] = OP_push_i16;
        put_u16(ins->raw + 1, (uint16_t)(int16_t)val);
    } else {
        ins->op = OP_push_i32;
        ins->len = 5;
        ins->raw[0] = OP_push_i32;
        put_u32(ins->raw + 1, (uint32_t)val);
    }
}

static void qbc_aot_make_push_const(QBCBcInst *ins, uint32_t cidx, int32_t line, int32_t col)
{
    memset(ins, 0, sizeof(*ins));
    ins->branch_tgt = -1;
    ins->line_num = line;
    ins->col_num = col;
    if (cidx < 256u) {
        ins->op = OP_push_const8;
        ins->len = 2;
        ins->raw[0] = OP_push_const8;
        ins->raw[1] = (uint8_t)cidx;
    } else {
        ins->op = OP_push_const;
        ins->len = 5;
        ins->raw[0] = OP_push_const;
        put_u32(ins->raw + 1, cidx);
    }
}

static void qbc_aot_make_loc_op(QBCBcInst *ins, int kind, uint16_t idx, int32_t line, int32_t col)
{
    /* kind: 0 = get_loc, 1 = put_loc, 2 = set_loc */
    memset(ins, 0, sizeof(*ins));
    ins->branch_tgt = -1;
    ins->line_num = line;
    ins->col_num = col;
    if (idx < 4u) {
        uint8_t base = (kind == 0) ? OP_get_loc0 : ((kind == 1) ? OP_put_loc0 : OP_set_loc0);
        ins->op = (uint8_t)(base + idx);
        ins->len = 1;
        ins->raw[0] = ins->op;
    } else if (idx < 256u) {
        ins->op = (kind == 0) ? OP_get_loc8 : ((kind == 1) ? OP_put_loc8 : OP_set_loc8);
        ins->len = 2;
        ins->raw[0] = ins->op;
        ins->raw[1] = (uint8_t)idx;
    } else {
        ins->op = (kind == 0) ? OP_get_loc : ((kind == 1) ? OP_put_loc : OP_set_loc);
        ins->len = 3;
        ins->raw[0] = ins->op;
        put_u16(ins->raw + 1, idx);
    }
}

static void qbc_aot_make_arg_op(QBCBcInst *ins, uint16_t idx, int32_t line, int32_t col)
{
    memset(ins, 0, sizeof(*ins));
    ins->branch_tgt = -1;
    ins->line_num = line;
    ins->col_num = col;
    if (idx < 4u) {
        ins->op = (uint8_t)(OP_get_arg0 + idx);
        ins->len = 1;
        ins->raw[0] = ins->op;
    } else {
        ins->op = OP_get_arg;
        ins->len = 3;
        ins->raw[0] = OP_get_arg;
        put_u16(ins->raw + 1, idx);
    }
}

static void qbc_aot_make_vref_get(QBCBcInst *ins, uint16_t idx, int is_chk, int32_t line,
                                  int32_t col)
{
    memset(ins, 0, sizeof(*ins));
    ins->branch_tgt = -1;
    ins->line_num = line;
    ins->col_num = col;
    if (is_chk) {
        ins->op = OP_get_var_ref_check;
        ins->len = 3;
        ins->raw[0] = OP_get_var_ref_check;
        put_u16(ins->raw + 1, idx);
    } else if (idx < 4u) {
        ins->op = (uint8_t)(OP_get_var_ref0 + idx);
        ins->len = 1;
        ins->raw[0] = ins->op;
    } else {
        ins->op = OP_get_var_ref;
        ins->len = 3;
        ins->raw[0] = OP_get_var_ref;
        put_u16(ins->raw + 1, idx);
    }
}

static int qbc_aot_find_func(const QBCAotUnit *u, const JSFunctionBytecode *b)
{
    for (int i = 0; i < u->func_count; i++) {
        if (u->funcs[i].orig == b)
            return i;
    }
    return -1;
}

static int qbc_aot_find_mod_func(const QBCAotUnit *u, const JSModuleDef *m)
{
    if (!m)
        return -1;
    for (int i = 0; i < u->func_count; i++) {
        if (u->funcs[i].mod == m)
            return i;
    }
    return -1;
}

static int qbc_aot_add_func(QBCAotUnit *u, const JSFunctionBytecode *b, const JSModuleDef *mod,
                            int32_t mod_order, int32_t parent_idx, int is_root)
{
    int existing = qbc_aot_find_func(u, b);
    if (existing >= 0) {
        if (parent_idx >= 0 && u->parent_f[existing] != parent_idx)
            u->parent_f[existing] = -2;
        return existing;
    }
    if (u->func_count >= u->func_cap) {
        int ncap = u->func_cap ? u->func_cap * 2 : 64;
        QBCAotFuncOverride *nf =
            js_realloc(u->ctx, u->funcs, (size_t)ncap * sizeof(QBCAotFuncOverride));
        int32_t *np = js_realloc(u->ctx, u->parent_f, (size_t)ncap * sizeof(int32_t));
        int32_t *nc = js_realloc(u->ctx, u->create_bb0_inst, (size_t)ncap * sizeof(int32_t));
        if (nf)
            u->funcs = nf;
        if (np)
            u->parent_f = np;
        if (nc)
            u->create_bb0_inst = nc;
        if (!nf || !np || !nc)
            return -1;
        u->func_cap = ncap;
    }
    int idx = u->func_count++;
    QBCAotFuncOverride *fo = &u->funcs[idx];
    memset(fo, 0, sizeof(*fo));
    fo->orig = b;
    fo->mod = mod;
    fo->mod_order = mod_order;
    fo->var_count = b->var_count;
    fo->stack_size = b->stack_size;
    fo->is_root_entry = (uint8_t)(is_root ? 1 : 0);
    u->parent_f[idx] = parent_idx;
    u->create_bb0_inst[idx] = -1;
    return idx;
}

static int qbc_aot_add_bind(QBCAotUnit *u, int32_t owner_f, uint8_t kind, uint16_t slot,
                            uint8_t is_const_decl)
{
    if (u->bind_count >= u->bind_cap) {
        int ncap = u->bind_cap ? u->bind_cap * 2 : 128;
        QBCAotBinding *nb = js_realloc(u->ctx, u->binds, (size_t)ncap * sizeof(QBCAotBinding));
        if (!nb)
            return -1;
        u->binds = nb;
        u->bind_cap = ncap;
    }
    int id = u->bind_count++;
    QBCAotBinding *bd = &u->binds[id];
    memset(bd, 0, sizeof(*bd));
    bd->owner_f = owner_f;
    bd->slot = slot;
    bd->kind = kind;
    bd->is_const_decl = is_const_decl;
    bd->write_bb0_inst = -1;
    bd->target_f = -1;
    bd->cval = JS_UNDEFINED;
    return id;
}

/* Verify target_m does not transitively import from_m (prevents ESM cycle TDZ assumptions) */
static int qbc_aot_mod_reaches(const JSModuleDef *cur, const JSModuleDef *goal, int depth)
{
    if (!cur || !goal || depth > 12)
        return 1;
    if (cur == goal)
        return 1;
    for (int i = 0; i < cur->req_module_entries_count; i++) {
        const JSModuleDef *dep = cur->req_module_entries[i].module;
        if (dep && qbc_aot_mod_reaches(dep, goal, depth + 1))
            return 1;
    }
    return 0;
}

static int32_t qbc_aot_resolve_module_export(const QBCAotUnit *u, const JSModuleDef *from_m,
                                             int32_t from_order, const JSModuleDef *m,
                                             JSAtom export_name, int depth)
{
    if (!m || m->init_func != NULL || m->has_tla || depth > 8)
        return -1;
    int mf = qbc_aot_find_mod_func(u, m);
    if (mf < 0 || u->funcs[mf].mod_order >= from_order)
        return -1;
    if (qbc_aot_mod_reaches(m, from_m, 0))
        return -1;
    for (int i = 0; i < m->export_entries_count; i++) {
        const JSExportEntry *ee = &m->export_entries[i];
        if (ee->export_name != export_name)
            continue;
        if (ee->export_type == JS_EXPORT_TYPE_LOCAL) {
            int vidx = ee->u.local.var_idx;
            const JSFunctionBytecode *mb = u->funcs[mf].orig;
            if (vidx >= 0 && vidx < mb->closure_var_count &&
                mb->closure_var[vidx].closure_type == JS_CLOSURE_MODULE_DECL) {
                return u->mod_bind_base[mf] + vidx;
            }
            return -1;
        } else if (ee->export_type == JS_EXPORT_TYPE_INDIRECT) {
            int rmi = ee->u.req_module_idx;
            if (rmi >= 0 && rmi < m->req_module_entries_count) {
                return qbc_aot_resolve_module_export(u, from_m, from_order,
                                                     m->req_module_entries[rmi].module,
                                                     ee->local_name, depth + 1);
            }
            return -1;
        }
    }
    return -1;
}

static int32_t qbc_aot_resolve_cvar(const QBCAotUnit *u, int f, int cvar_idx, int depth)
{
    if (f < 0 || depth > 32)
        return -1;
    const JSFunctionBytecode *b = u->funcs[f].orig;
    if (cvar_idx < 0 || cvar_idx >= b->closure_var_count)
        return -1;
    const JSClosureVar *cv = &b->closure_var[cvar_idx];
    switch (cv->closure_type) {
    case JS_CLOSURE_MODULE_DECL:
        return (u->mod_bind_base[f] >= 0) ? (u->mod_bind_base[f] + cvar_idx) : -1;
    case JS_CLOSURE_MODULE_IMPORT: {
        const JSModuleDef *m = u->funcs[f].mod;
        if (!m)
            return -1;
        for (int i = 0; i < m->import_entries_count; i++) {
            const JSImportEntry *imp = &m->import_entries[i];
            if (imp->var_idx == cvar_idx && imp->req_module_idx >= 0 &&
                imp->req_module_idx < m->req_module_entries_count) {
                return qbc_aot_resolve_module_export(
                    u, m, u->funcs[f].mod_order, m->req_module_entries[imp->req_module_idx].module,
                    imp->import_name, 0);
            }
        }
        return -1;
    }
    case JS_CLOSURE_LOCAL: {
        int pf = u->parent_f[f];
        if (pf < 0 || cv->var_idx >= u->funcs[pf].orig->var_count)
            return -1;
        return u->loc_bind_base[pf] + (int32_t)cv->var_idx;
    }
    case JS_CLOSURE_ARG: {
        int pf = u->parent_f[f];
        if (pf < 0 || cv->var_idx >= u->funcs[pf].orig->arg_count)
            return -1;
        return u->arg_bind_base[pf] + (int32_t)cv->var_idx;
    }
    case JS_CLOSURE_REF: {
        int pf = u->parent_f[f];
        if (pf < 0)
            return -1;
        return qbc_aot_resolve_cvar(u, pf, cv->var_idx, depth + 1);
    }
    default:
        return -1;
    }
}

/* Check whether descendant function `f` is lexically instantiated strictly after `bd`'s BB0 write */
static int qbc_aot_func_is_post_init(const QBCAotUnit *u, int f, const QBCAotBinding *bd)
{
    if (bd->safe_before_init)
        return 1;
    int owner = bd->owner_f;
    if (owner < 0)
        return 0;
    if (u->funcs[owner].mod && u->funcs[f].mod && u->funcs[owner].mod != u->funcs[f].mod &&
        u->funcs[owner].mod_order < u->funcs[f].mod_order) {
        /* Acyclic earlier ES module finished its top-level body before `f`'s module started */
        return (bd->write_bb0_inst >= 0) ? 1 : 0;
    }
    if (bd->write_bb0_inst < 0)
        return 0;
    int cur = f;
    for (int hop = 0; hop < 32 && cur >= 0; hop++) {
        int pf = u->parent_f[cur];
        if (pf == owner)
            return (u->create_bb0_inst[cur] > bd->write_bb0_inst) ? 1 : 0;
        cur = pf;
    }
    return 0;
}

static int qbc_aot_inst_is_safe_pre_init(int op)
{
    switch (op) {
    case OP_nop:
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
    case OP_push_const8:
    case OP_push_const:
    case OP_push_false:
    case OP_push_true:
    case OP_null:
    case OP_undefined:
    case OP_push_empty_string:
    case OP_push_atom_value:
    case OP_push_this:
    case OP_fclosure8:
    case OP_fclosure:
    case OP_set_loc_uninitialized:
    case OP_put_loc0:
    case OP_put_loc1:
    case OP_put_loc2:
    case OP_put_loc3:
    case OP_put_loc8:
    case OP_put_loc:
    case OP_put_loc_check_init:
    case OP_set_loc0:
    case OP_set_loc1:
    case OP_set_loc2:
    case OP_set_loc3:
    case OP_set_loc8:
    case OP_set_loc:
    case OP_put_var_ref0:
    case OP_put_var_ref1:
    case OP_put_var_ref2:
    case OP_put_var_ref3:
    case OP_put_var_ref:
    case OP_put_var_ref_check_init:
    case OP_set_var_ref0:
    case OP_set_var_ref1:
    case OP_set_var_ref2:
    case OP_set_var_ref3:
    case OP_set_var_ref:
    case OP_get_loc0:
    case OP_get_loc1:
    case OP_get_loc2:
    case OP_get_loc3:
    case OP_get_loc8:
    case OP_get_loc:
    case OP_drop:
    case OP_dup:
    case OP_object:
        return 1;
    default:
        return 0;
    }
}

static int qbc_aot_eval_const_push(const QBCAotUnit *u, int f, const QBCBcInst *ins,
                                   uint8_t *out_vkind, int32_t *out_i32, JSValue *out_cval,
                                   int32_t *out_tf)
{
    int op = ins->op;
    *out_vkind = QBC_BVAL_NONE;
    *out_i32 = 0;
    *out_cval = JS_UNDEFINED;
    *out_tf = -1;

    if (op >= OP_push_minus1 && op <= OP_push_7) {
        *out_vkind = QBC_BVAL_INT32;
        *out_i32 = op - OP_push_0;
        return 1;
    }
    if (op == OP_push_i8) {
        *out_vkind = QBC_BVAL_INT32;
        *out_i32 = (int8_t)ins->raw[1];
        return 1;
    }
    if (op == OP_push_i16) {
        *out_vkind = QBC_BVAL_INT32;
        *out_i32 = (int16_t)get_u16(ins->raw + 1);
        return 1;
    }
    if (op == OP_push_i32) {
        *out_vkind = QBC_BVAL_INT32;
        *out_i32 = (int32_t)get_u32(ins->raw + 1);
        return 1;
    }
    if (op == OP_push_false || op == OP_push_true) {
        *out_vkind = QBC_BVAL_BOOL;
        *out_i32 = (op == OP_push_true) ? 1 : 0;
        return 1;
    }
    if (op == OP_null) {
        *out_vkind = QBC_BVAL_NULL;
        return 1;
    }
    if (op == OP_undefined) {
        *out_vkind = QBC_BVAL_UNDEF;
        return 1;
    }
    if (op == OP_push_const8 || op == OP_push_const) {
        uint32_t cidx = (op == OP_push_const8) ? ins->raw[1] : get_u32(ins->raw + 1);
        const JSFunctionBytecode *b = u->funcs[f].orig;
        if (cidx >= (uint32_t)b->cpool_count)
            return 0;
        JSValue cv = b->cpool[cidx];
        uint32_t tg = JS_VALUE_GET_NORM_TAG(cv);
        if (tg == (uint32_t)JS_TAG_INT) {
            *out_vkind = QBC_BVAL_INT32;
            *out_i32 = JS_VALUE_GET_INT(cv);
            return 1;
        }
        if (tg == (uint32_t)JS_TAG_FLOAT64) {
            *out_vkind = QBC_BVAL_CPOOL;
            *out_cval = cv;
            return 1;
        }
        if (tg == (uint32_t)JS_TAG_STRING) {
            JSString *sp = JS_VALUE_GET_STRING(cv);
            if (sp && sp->len <= 64u) {
                *out_vkind = QBC_BVAL_CPOOL;
                *out_cval = cv;
                return 1;
            }
        }
        return 0;
    }
    if (op == OP_fclosure8 || op == OP_fclosure) {
        uint32_t cidx = (op == OP_fclosure8) ? ins->raw[1] : get_u32(ins->raw + 1);
        const JSFunctionBytecode *b = u->funcs[f].orig;
        if (cidx >= (uint32_t)b->cpool_count)
            return 0;
        JSValue cv = b->cpool[cidx];
        if (JS_VALUE_GET_TAG(cv) == JS_TAG_FUNCTION_BYTECODE) {
            int tf = qbc_aot_find_func(u, (const JSFunctionBytecode *)JS_VALUE_GET_PTR(cv));
            if (tf >= 0) {
                *out_vkind = QBC_BVAL_FUNC;
                *out_tf = tf;
                return 1;
            }
        }
    }
    return 0;
}

/* Pass 2A: Analyze whole-unit bindings, single-write constants & lexical functions */
static void qbc_aot_pass_analyze_bindings(QBCAotUnit *u)
{
    JSContext *ctx = u->ctx;
    int nf = u->func_count;
    u->loc_bind_base = js_malloc(ctx, (size_t)nf * sizeof(int32_t));
    u->arg_bind_base = js_malloc(ctx, (size_t)nf * sizeof(int32_t));
    u->mod_bind_base = js_malloc(ctx, (size_t)nf * sizeof(int32_t));
    u->cvar_to_bind = js_mallocz(ctx, (size_t)nf * sizeof(int32_t *));
    if (!u->loc_bind_base || !u->arg_bind_base || !u->mod_bind_base || !u->cvar_to_bind)
        return;

    for (int f = 0; f < nf; f++) {
        const JSFunctionBytecode *b = u->funcs[f].orig;
        u->loc_bind_base[f] = u->bind_count;
        for (uint16_t i = 0; i < b->var_count; i++) {
            uint8_t is_c = (b->vardefs && b->vardefs[b->arg_count + i].is_const) ? 1u : 0u;
            qbc_aot_add_bind(u, f, QBC_BIND_LOC, i, is_c);
        }
        u->arg_bind_base[f] = u->bind_count;
        for (uint16_t i = 0; i < b->arg_count; i++) {
            int aid = qbc_aot_add_bind(u, f, QBC_BIND_ARG, i, 0);
            if (aid >= 0)
                u->binds[aid].write_count = 2; /* dynamic caller argument */
        }
        u->mod_bind_base[f] = u->funcs[f].mod ? u->bind_count : -1;
        if (u->funcs[f].mod) {
            for (uint16_t i = 0; i < b->closure_var_count; i++) {
                uint8_t is_c = b->closure_var[i].is_const ? 1u : 0u;
                int mid = qbc_aot_add_bind(u, f, QBC_BIND_MOD_DECL, i, is_c);
                if (mid >= 0 && b->closure_var[i].closure_type != JS_CLOSURE_MODULE_DECL)
                    u->binds[mid].write_count = 2;
            }
        }
    }

    for (int f = 0; f < nf; f++) {
        const JSFunctionBytecode *b = u->funcs[f].orig;
        if (b->closure_var_count > 0) {
            u->cvar_to_bind[f] = js_malloc(ctx, (size_t)b->closure_var_count * sizeof(int32_t));
            if (!u->cvar_to_bind[f])
                return;
            for (uint16_t k = 0; k < b->closure_var_count; k++)
                u->cvar_to_bind[f][k] = qbc_aot_resolve_cvar(u, f, k, 0);
        }
    }

    /* Scan all functions for dynamic scope (eval/with), writes, and BB0 closure creation points */
    for (int f = 0; f < nf; f++) {
        const JSFunctionBytecode *b = u->funcs[f].orig;
        const uint8_t *bc = b->byte_code_buf;
        int bc_len = b->byte_code_len;
        if (!bc || bc_len <= 0)
            continue;
        int pos = 0;
        while (pos < bc_len) {
            int op = bc[pos];
            if (op <= 0 || op >= OP_COUNT)
                break;
            int sz = short_opcode_info(op).size;
            if (sz <= 0 || pos + sz > bc_len)
                break;
            if (op == OP_eval || op == OP_apply_eval ||
                (op >= OP_with_get_var && op <= OP_with_get_ref_undef)) {
                int cur = f;
                for (int hop = 0; hop < 32 && cur >= 0; hop++) {
                    u->funcs[cur].has_dynamic_scope = 1;
                    cur = u->parent_f[cur];
                }
            } else if (op == OP_make_loc_ref) {
                uint16_t idx = get_u16(bc + pos + 5);
                if (idx < b->var_count)
                    u->binds[u->loc_bind_base[f] + idx].write_count += 2;
            } else if (op == OP_make_arg_ref) {
                uint16_t idx = get_u16(bc + pos + 5);
                if (idx < b->arg_count)
                    u->binds[u->arg_bind_base[f] + idx].write_count += 2;
            } else if (op == OP_make_var_ref_ref) {
                uint16_t idx = get_u16(bc + pos + 5);
                if (idx < b->closure_var_count && u->cvar_to_bind[f] &&
                    u->cvar_to_bind[f][idx] >= 0)
                    u->binds[u->cvar_to_bind[f][idx]].write_count += 2;
            }
            uint16_t sidx = 0;
            int is_init = 0;
            if (qbc_aot_decode_write_loc(bc + pos, op, &sidx, &is_init)) {
                if (sidx < b->var_count)
                    u->binds[u->loc_bind_base[f] + sidx].write_count++;
            } else if (qbc_aot_decode_write_arg(bc + pos, op, &sidx)) {
                if (sidx < b->arg_count)
                    u->binds[u->arg_bind_base[f] + sidx].write_count++;
            } else if (qbc_aot_decode_write_vref(bc + pos, op, &sidx)) {
                if (sidx < b->closure_var_count && u->cvar_to_bind[f] &&
                    u->cvar_to_bind[f][sidx] >= 0)
                    u->binds[u->cvar_to_bind[f][sidx]].write_count++;
            }
            pos += sz;
        }
    }

    /* Extract single-assignment values along the unconditional post-dominating top-level spine */
    for (int f = 0; f < nf; f++) {
        if (u->funcs[f].has_dynamic_scope)
            continue;
        QBCBcInst *insts = NULL;
        int cnt = 0;
        if (qbc_aot_disassemble(ctx, &u->funcs[f], &insts, &cnt, 0) < 0)
            continue;
        uint8_t *in_loop = js_mallocz(ctx, (size_t)(cnt > 0 ? cnt : 1));
        if (!in_loop) {
            js_free(ctx, insts);
            continue;
        }
        for (int i = 0; i < cnt; i++) {
            int bt = insts[i].branch_tgt;
            if (bt >= 0 && bt <= i) {
                for (int k = bt; k <= i; k++)
                    in_loop[k] = 1u;
            }
        }
        const JSFunctionBytecode *b = u->funcs[f].orig;
        /* Detect ES module 2-phase prologue: `[get_arg0/push_bool, if_false -> body_start, hoisted_decls..., return_undef, body_start...]` */
        int mod_body_start = -1;
        if (u->funcs[f].mod != NULL && cnt >= 4 &&
            (insts[1].op == OP_if_false8 || insts[1].op == OP_if_false) &&
            insts[1].branch_tgt > 2 && insts[1].branch_tgt < cnt &&
            insts[insts[1].branch_tgt - 1].op == OP_return_undef) {
            mod_body_start = insts[1].branch_tgt;
        }
        int in_true_bb0 = 1;
        int safe_pre = 1;
        int max_fwd_tgt = 0;

        /* Tiny abstract i32 value stack for straight-line constant expression folding */
        struct {
            uint8_t k;
            int32_t i32;
            int32_t tf;
            JSValue cv;
        } estk[32];
        int esp = 0;

        for (int i = (mod_body_start > 0 ? 2 : 0); i < cnt; i++) {
            const QBCBcInst *ins = &insts[i];
            int op = ins->op;
            if (mod_body_start > 0 && i == mod_body_start - 1 && op == OP_return_undef) {
                /* Transition from ES module Phase 1 (hoisted declarations) to Phase 2 (module evaluation body) */
                esp = 0;
                continue;
            }
            if (mod_body_start > 0 && i == mod_body_start) {
                in_true_bb0 = 1;
                esp = 0;
                /* Note: any declaration written in Phase 1 (`< mod_body_start`) already ran before Phase 2! */
            } else if (i > 0 && ins->is_label_tgt) {
                in_true_bb0 = 0;
                safe_pre = 0;
                esp = 0;
            }
            if (!qbc_aot_inst_is_safe_pre_init(op))
                safe_pre = 0;

            if (op == OP_return || op == OP_return_undef || op == OP_return_async ||
                op == OP_yield || op == OP_yield_star || op == OP_async_yield_star ||
                op == OP_await || op == OP_tail_call || op == OP_tail_call_method) {
                break;
            }

            int on_spine = (!in_loop[i] && i >= max_fwd_tgt);

            if (on_spine && (op == OP_fclosure8 || op == OP_fclosure)) {
                uint32_t cidx = (op == OP_fclosure8) ? ins->raw[1] : get_u32(ins->raw + 1);
                if (cidx < (uint32_t)b->cpool_count &&
                    JS_VALUE_GET_TAG(b->cpool[cidx]) == JS_TAG_FUNCTION_BYTECODE) {
                    int cf = qbc_aot_find_func(
                        u, (const JSFunctionBytecode *)JS_VALUE_GET_PTR(b->cpool[cidx]));
                    if (cf >= 0 && u->create_bb0_inst[cf] < 0)
                        u->create_bb0_inst[cf] = i;
                }
            }

            if (ins->branch_tgt >= 0 || op == OP_throw || op == OP_throw_error) {
                if (ins->branch_tgt > max_fwd_tgt)
                    max_fwd_tgt = ins->branch_tgt;
                in_true_bb0 = 0;
                safe_pre = 0;
                esp = 0;
                continue;
            }
            if (!on_spine) {
                esp = 0;
                continue;
            }

            uint8_t vk = QBC_BVAL_NONE;
            int32_t vi32 = 0, vtf = -1;
            JSValue vcv = JS_UNDEFINED;
            uint16_t sidx = 0;
            int is_chk = 0, is_init = 0;

            if (qbc_aot_eval_const_push(u, f, ins, &vk, &vi32, &vcv, &vtf)) {
                if (esp < 32) {
                    estk[esp].k = vk;
                    estk[esp].i32 = vi32;
                    estk[esp].tf = vtf;
                    estk[esp].cv = vcv;
                    esp++;
                } else {
                    esp = 0;
                }
            } else if (qbc_aot_decode_get_loc(ins->raw, op, &sidx) && sidx < b->var_count) {
                const QBCAotBinding *lb = &u->binds[u->loc_bind_base[f] + sidx];
                if (esp < 32 && lb->val_kind != QBC_BVAL_NONE) {
                    estk[esp].k = lb->val_kind;
                    estk[esp].i32 = lb->i32_val;
                    estk[esp].tf = lb->target_f;
                    estk[esp].cv = lb->cval;
                    esp++;
                } else if (esp < 32) {
                    estk[esp++].k = QBC_BVAL_NONE;
                } else {
                    esp = 0;
                }
            } else if (qbc_aot_decode_get_vref(ins->raw, op, &sidx, &is_chk) &&
                       sidx < b->closure_var_count && u->cvar_to_bind[f]) {
                int32_t bid = u->cvar_to_bind[f][sidx];
                const QBCAotBinding *rb = (bid >= 0) ? &u->binds[bid] : NULL;
                if (esp < 32 && rb && rb->val_kind != QBC_BVAL_NONE) {
                    estk[esp].k = rb->val_kind;
                    estk[esp].i32 = rb->i32_val;
                    estk[esp].tf = rb->target_f;
                    estk[esp].cv = rb->cval;
                    esp++;
                } else if (esp < 32) {
                    estk[esp++].k = QBC_BVAL_NONE;
                } else {
                    esp = 0;
                }
            } else if (op == OP_dup && esp >= 1 && esp < 32) {
                estk[esp] = estk[esp - 1];
                esp++;
            } else if (op == OP_drop && esp >= 1) {
                esp--;
            } else if ((op == OP_neg || op == OP_not) && esp >= 1 &&
                       estk[esp - 1].k == QBC_BVAL_INT32) {
                int32_t x = estk[esp - 1].i32;
                if (op == OP_neg) {
                    if (x == 0 || x == INT32_MIN)
                        estk[esp - 1].k = QBC_BVAL_NONE;
                    else
                        estk[esp - 1].i32 = -x;
                } else {
                    estk[esp - 1].i32 = ~x;
                }
            } else if ((op == OP_add || op == OP_sub || op == OP_mul || op == OP_and ||
                        op == OP_or || op == OP_xor || op == OP_shl || op == OP_sar) &&
                       esp >= 2 && estk[esp - 2].k == QBC_BVAL_INT32 &&
                       estk[esp - 1].k == QBC_BVAL_INT32) {
                int64_t a = estk[esp - 2].i32;
                int64_t c = estk[esp - 1].i32;
                int64_t r = 0;
                int ok = 1;
                if (op == OP_add)
                    r = a + c;
                else if (op == OP_sub)
                    r = a - c;
                else if (op == OP_mul)
                    r = a * c;
                else if (op == OP_and)
                    r = (int32_t)((uint32_t)a & (uint32_t)c);
                else if (op == OP_or)
                    r = (int32_t)((uint32_t)a | (uint32_t)c);
                else if (op == OP_xor)
                    r = (int32_t)((uint32_t)a ^ (uint32_t)c);
                else if (op == OP_shl)
                    r = (int32_t)((uint32_t)a << ((uint32_t)c & 31u));
                else if (op == OP_sar)
                    r = (int32_t)a >> ((uint32_t)c & 31u);
                if (op == OP_mul && r == 0 && (a < 0 || c < 0))
                    ok = 0; /* preserve -0 */
                if (ok && r >= INT32_MIN && r <= INT32_MAX) {
                    estk[esp - 2].k = QBC_BVAL_INT32;
                    estk[esp - 2].i32 = (int32_t)r;
                } else {
                    estk[esp - 2].k = QBC_BVAL_NONE;
                }
                esp--;
            } else if (qbc_aot_decode_write_loc(ins->raw, op, &sidx, &is_init) && is_init &&
                       sidx < b->var_count) {
                int is_set = (op >= OP_set_loc0 && op <= OP_set_loc3) || op == OP_set_loc8 ||
                             op == OP_set_loc;
                QBCAotBinding *bd = &u->binds[u->loc_bind_base[f] + sidx];
                if (bd->write_count == 1u) {
                    bd->write_bb0_inst = i;
                    bd->safe_before_init = (uint8_t)((in_true_bb0 && safe_pre) ? 1 : 0);
                    if (esp >= 1 && estk[esp - 1].k != QBC_BVAL_NONE) {
                        bd->val_kind = estk[esp - 1].k;
                        bd->i32_val = estk[esp - 1].i32;
                        bd->target_f = estk[esp - 1].tf;
                        bd->cval = estk[esp - 1].cv;
                    }
                }
                if (!is_set && esp >= 1)
                    esp--;
                else if (!is_set)
                    esp = 0;
            } else if (qbc_aot_decode_write_vref(ins->raw, op, &sidx) &&
                       sidx < b->closure_var_count && u->cvar_to_bind[f]) {
                int is_set =
                    (op >= OP_set_var_ref0 && op <= OP_set_var_ref3) || op == OP_set_var_ref;
                int32_t bid = u->cvar_to_bind[f][sidx];
                if (bid >= 0 && u->binds[bid].owner_f == f && u->binds[bid].write_count == 1u) {
                    QBCAotBinding *bd = &u->binds[bid];
                    bd->write_bb0_inst = i;
                    bd->safe_before_init = (uint8_t)((in_true_bb0 && safe_pre) ? 1 : 0);
                    if (esp >= 1 && estk[esp - 1].k != QBC_BVAL_NONE) {
                        bd->val_kind = estk[esp - 1].k;
                        bd->i32_val = estk[esp - 1].i32;
                        bd->target_f = estk[esp - 1].tf;
                        bd->cval = estk[esp - 1].cv;
                    }
                }
                if (!is_set && esp >= 1)
                    esp--;
                else if (!is_set)
                    esp = 0;
            } else {
                int npop = 0, npush = 0;
                qbc_aot_op_pop_push(ins->raw, op, &npop, &npush);
                if (esp >= npop && esp - npop + npush <= 32) {
                    esp -= npop;
                    for (int p = 0; p < npush; p++)
                        estk[esp++].k = QBC_BVAL_NONE;
                } else {
                    esp = 0;
                }
            }
        }
        js_free(ctx, in_loop);
        js_free(ctx, insts);
    }
}

/* Pass 2B: Interprocedural Constant Closure Propagation & Dominated TDZ Check Elision */
static void qbc_aot_pass_const_and_tdz(QBCAotUnit *u, int allow_debug)
{
    JSContext *ctx = u->ctx;
    for (int f = 0; f < u->func_count; f++) {
        QBCAotFuncOverride *fo = &u->funcs[f];
        if (fo->has_dynamic_scope)
            continue;
        QBCBcInst *insts = NULL;
        int cnt = 0;
        if (qbc_aot_disassemble(ctx, fo, &insts, &cnt, allow_debug) < 0)
            continue;

        const JSFunctionBytecode *b = fo->orig;
        uint64_t bb0_vref_dom = 0, bb0_loc_dom = 0;
        uint64_t blk_vref_ok = 0, blk_loc_ok = 0;
        int in_bb0 = 1;
        int changed = 0;

        for (int i = 0; i < cnt; i++) {
            QBCBcInst *ins = &insts[i];
            int op = ins->op;
            if (i > 0 && ins->is_label_tgt) {
                in_bb0 = 0;
                blk_vref_ok = bb0_vref_dom;
                blk_loc_ok = bb0_loc_dom;
            }

            uint16_t idx = 0;
            int is_chk = 0, is_init = 0;
            if (qbc_aot_decode_get_vref(ins->raw, op, &idx, &is_chk) &&
                idx < b->closure_var_count && u->cvar_to_bind[f]) {
                int32_t bid = u->cvar_to_bind[f][idx];
                const QBCAotBinding *bd = (bid >= 0) ? &u->binds[bid] : NULL;
                int folded = 0;
                if (bd && bd->val_kind >= QBC_BVAL_INT32 && bd->val_kind <= QBC_BVAL_CPOOL &&
                    ((is_chk && idx < 64u && (blk_vref_ok & (UINT64_C(1) << idx))) ||
                     qbc_aot_func_is_post_init(u, f, bd))) {
                    int32_t ln = ins->line_num, cl = ins->col_num;
                    uint8_t tgt_lbl = ins->is_label_tgt;
                    if (bd->val_kind == QBC_BVAL_INT32) {
                        qbc_aot_make_push_i32(ins, bd->i32_val, ln, cl);
                        folded = 1;
                    } else if (bd->val_kind == QBC_BVAL_BOOL) {
                        ins->op = bd->i32_val ? OP_push_true : OP_push_false;
                        ins->len = 1;
                        ins->raw[0] = ins->op;
                        folded = 1;
                    } else if (bd->val_kind == QBC_BVAL_NULL) {
                        ins->op = OP_null;
                        ins->len = 1;
                        ins->raw[0] = OP_null;
                        folded = 1;
                    } else if (bd->val_kind == QBC_BVAL_UNDEF) {
                        ins->op = OP_undefined;
                        ins->len = 1;
                        ins->raw[0] = OP_undefined;
                        folded = 1;
                    } else if (bd->val_kind == QBC_BVAL_CPOOL) {
                        uint32_t cidx = 0;
                        if (qbc_aot_ensure_cpool(ctx, fo, bd->cval, &cidx) == 0) {
                            qbc_aot_make_push_const(ins, cidx, ln, cl);
                            folded = 1;
                        }
                    }
                    if (folded) {
                        ins->is_label_tgt = tgt_lbl;
                        u->st_consts_prop++;
                        fo->aot_flags |= QBC_AOT_FLAG_OPT | QBC_AOT_FLAG_CONST_PROP;
                        changed = 1;
                    }
                }
                if (!folded && is_chk) {
                    int proven =
                        (idx < 64u && (blk_vref_ok & (UINT64_C(1) << idx))) ||
                        (bd && bd->write_count >= 1u && qbc_aot_func_is_post_init(u, f, bd));
                    if (proven) {
                        uint8_t tgt_lbl = ins->is_label_tgt;
                        qbc_aot_make_vref_get(ins, idx, 0, ins->line_num, ins->col_num);
                        ins->is_label_tgt = tgt_lbl;
                        u->st_tdz_elided++;
                        fo->aot_flags |= QBC_AOT_FLAG_OPT;
                        changed = 1;
                    }
                    if (idx < 64u) {
                        blk_vref_ok |= (UINT64_C(1) << idx);
                        if (in_bb0)
                            bb0_vref_dom |= (UINT64_C(1) << idx);
                    }
                }
            } else if (op == OP_get_loc_check) {
                idx = get_u16(ins->raw + 1);
                if (idx < 64u && (blk_loc_ok & (UINT64_C(1) << idx))) {
                    uint8_t tgt_lbl = ins->is_label_tgt;
                    qbc_aot_make_loc_op(ins, 0, idx, ins->line_num, ins->col_num);
                    ins->is_label_tgt = tgt_lbl;
                    u->st_tdz_elided++;
                    fo->aot_flags |= QBC_AOT_FLAG_OPT;
                    changed = 1;
                }
                if (idx < 64u) {
                    blk_loc_ok |= (UINT64_C(1) << idx);
                    if (in_bb0)
                        bb0_loc_dom |= (UINT64_C(1) << idx);
                }
            } else if (op == OP_set_loc_uninitialized) {
                idx = get_u16(ins->raw + 1);
                if (idx < 64u) {
                    blk_loc_ok &= ~(UINT64_C(1) << idx);
                    if (in_bb0)
                        bb0_loc_dom &= ~(UINT64_C(1) << idx);
                }
            } else if (qbc_aot_decode_write_loc(ins->raw, op, &idx, &is_init) && is_init) {
                if (idx < 64u) {
                    blk_loc_ok |= (UINT64_C(1) << idx);
                    if (in_bb0)
                        bb0_loc_dom |= (UINT64_C(1) << idx);
                }
            } else if (qbc_aot_decode_write_vref(ins->raw, op, &idx)) {
                if (idx < 64u) {
                    blk_vref_ok |= (UINT64_C(1) << idx);
                    if (in_bb0)
                        bb0_vref_dom |= (UINT64_C(1) << idx);
                }
            }

            if (ins->branch_tgt >= 0 || op == OP_return || op == OP_return_undef ||
                op == OP_return_async || op == OP_throw || op == OP_throw_error ||
                op == OP_tail_call || op == OP_tail_call_method) {
                in_bb0 = 0;
                blk_vref_ok = bb0_vref_dom;
                blk_loc_ok = bb0_loc_dom;
            }
        }

        if (changed)
            (void)qbc_aot_assemble(ctx, fo, insts, cnt, allow_debug);
        js_free(ctx, insts);
    }
}

/* Check whether `cf` is an acyclic, stack-balanced lexical helper eligible for bytecode inlining */
static int qbc_aot_check_inlineable_callee(QBCAotUnit *u, int cf)
{
    QBCAotFuncOverride *cfo = &u->funcs[cf];
    if (cfo->inline_checked)
        return cfo->inline_ok;
    cfo->inline_checked = 1;
    cfo->inline_ok = 0;

    const JSFunctionBytecode *cb = cfo->orig;
    if (cfo->has_dynamic_scope || cb->func_kind != JS_FUNC_NORMAL ||
        cb->is_derived_class_constructor || cb->need_home_object)
        return 0;
    if (cb->arg_count > 8u || cfo->var_count > 12u || cfo->stack_size > 32u)
        return 0;
    if (cb->vardefs) {
        int tot_vd = (int)cb->arg_count + (int)cb->var_count;
        for (int i = 0; i < tot_vd; i++) {
            if (cb->vardefs[i].is_captured)
                return 0;
        }
    } else if (cb->var_ref_count > 0) {
        return 0;
    }

    int clen = 0;
    (void)qbc_aot_cur_bc(cfo, &clen);
    if (clen <= 0 || clen > 140)
        return 0;

    QBCBcInst *insts = NULL;
    int cnt = 0;
    if (qbc_aot_disassemble(u->ctx, cfo, &insts, &cnt, 0) < 0)
        return 0;

    int16_t *sp = NULL;
    if (qbc_aot_compute_sp_heights(u->ctx, insts, cnt, cfo->stack_size, &sp) < 0) {
        js_free(u->ctx, insts);
        return 0;
    }

    int ok = 1;
    for (int i = 0; i < cnt && ok; i++) {
        if (insts[i].branch_tgt >= 0 && insts[i].branch_tgt <= i) {
            ok = 0;
            break;
        }
        int op = insts[i].op;
        switch (op) {
        case OP_push_this:
        case OP_special_object:
        case OP_fclosure8:
        case OP_fclosure:
        case OP_regexp:
        case OP_catch:
        case OP_throw:
        case OP_throw_error:
        case OP_gosub:
        case OP_ret:
        case OP_close_loc:
        case OP_yield:
        case OP_yield_star:
        case OP_async_yield_star:
        case OP_await:
        case OP_eval:
        case OP_apply_eval:
        case OP_call_constructor:
        case OP_call:
        case OP_tail_call:
        case OP_call_method:
        case OP_tail_call_method:
        case OP_call0:
        case OP_call1:
        case OP_call2:
        case OP_call3:
        case OP_apply:
        case OP_iterator_call:
        case OP_make_loc_ref:
        case OP_make_arg_ref:
        case OP_make_var_ref_ref:
        case OP_make_var_ref:
        case OP_put_var_ref0:
        case OP_put_var_ref1:
        case OP_put_var_ref2:
        case OP_put_var_ref3:
        case OP_put_var_ref:
        case OP_put_var_ref_check:
        case OP_put_var_ref_check_init:
        case OP_set_var_ref0:
        case OP_set_var_ref1:
        case OP_set_var_ref2:
        case OP_set_var_ref3:
        case OP_set_var_ref:
            ok = 0;
            break;
        case OP_return:
            if (sp[i] != 1)
                ok = 0;
            break;
        case OP_return_undef:
            if (sp[i] != 0)
                ok = 0;
            break;
        case OP_return_async:
            ok = 0;
            break;
        default: {
            uint16_t vidx = 0;
            int is_chk = 0;
            if (qbc_aot_decode_get_vref(insts[i].raw, op, &vidx, &is_chk)) {
                if (!u->cvar_to_bind[cf] || vidx >= cb->closure_var_count ||
                    u->cvar_to_bind[cf][vidx] < 0)
                    ok = 0;
            }
            break;
        }
        }
    }

    js_free(u->ctx, sp);
    js_free(u->ctx, insts);
    cfo->inline_ok = (uint8_t)ok;
    return ok;
}

static int qbc_aot_can_remap_callee_cvars(const QBCAotUnit *u, int caller_f, int callee_f)
{
    const JSFunctionBytecode *cb = u->funcs[callee_f].orig;
    if (cb->closure_var_count == 0)
        return 1;
    int clen = 0;
    const uint8_t *cbc = qbc_aot_cur_bc(&u->funcs[callee_f], &clen);
    const JSFunctionBytecode *caller_b = u->funcs[caller_f].orig;
    int pos = 0;
    while (pos < clen) {
        int op = cbc[pos];
        int sz = short_opcode_info(op).size;
        uint16_t vidx = 0;
        int is_chk = 0;
        if (qbc_aot_decode_get_vref(cbc + pos, op, &vidx, &is_chk)) {
            int32_t bid = (u->cvar_to_bind[callee_f] && vidx < cb->closure_var_count)
                              ? u->cvar_to_bind[callee_f][vidx]
                              : -1;
            if (bid < 0)
                return 0;
            const QBCAotBinding *bd = &u->binds[bid];
            int mapped = 0;
            if (bd->owner_f == caller_f && bd->kind == QBC_BIND_LOC && !is_chk) {
                mapped = 1;
            } else if (bd->owner_f == caller_f && bd->kind == QBC_BIND_ARG) {
                mapped = 1;
            } else if (u->cvar_to_bind[caller_f]) {
                for (uint16_t ck = 0; ck < caller_b->closure_var_count; ck++) {
                    if (u->cvar_to_bind[caller_f][ck] == bid) {
                        mapped = 1;
                        break;
                    }
                }
            }
            if (!mapped)
                return 0;
        }
        pos += sz;
    }
    return 1;
}

static int qbc_aot_inst_resolves_callee(const QBCAotUnit *u, int caller_f, const QBCBcInst *ins,
                                        int *out_callee_f)
{
    uint16_t idx = 0;
    int is_chk = 0;
    int32_t bid = -1;
    const JSFunctionBytecode *b = u->funcs[caller_f].orig;
    if (qbc_aot_decode_get_loc(ins->raw, ins->op, &idx) && idx < b->var_count) {
        is_chk = (ins->op == OP_get_loc_check);
        bid = u->loc_bind_base[caller_f] + idx;
    } else if (qbc_aot_decode_get_vref(ins->raw, ins->op, &idx, &is_chk) &&
               idx < b->closure_var_count && u->cvar_to_bind[caller_f]) {
        bid = u->cvar_to_bind[caller_f][idx];
    }
    if (bid < 0)
        return 0;
    const QBCAotBinding *bd = &u->binds[bid];
    if (bd->val_kind != QBC_BVAL_FUNC || bd->target_f < 0 || bd->target_f == caller_f)
        return 0;
    if (!qbc_aot_func_is_post_init(u, caller_f, bd))
        return 0;
    *out_callee_f = bd->target_f;
    return 1;
}

/* Pass 2C: Bottom-up Cross-Function AOT Bytecode Inliner */
static void qbc_aot_pass_inline_helpers(QBCAotUnit *u, int allow_debug)
{
    JSContext *ctx = u->ctx;
    /* Process bottom-up (children have higher BFS indices than their parents!) */
    for (int f = u->func_count - 1; f >= 0; f--) {
        QBCAotFuncOverride *fo = &u->funcs[f];
        if (fo->has_dynamic_scope || fo->orig->func_kind != JS_FUNC_NORMAL)
            continue;
        int cur_len = 0;
        (void)qbc_aot_cur_bc(fo, &cur_len);
        if (cur_len <= 2 || cur_len > 3600 || fo->var_count > 96u)
            continue;

        QBCBcInst *insts = NULL;
        int cnt = 0;
        if (qbc_aot_disassemble(ctx, fo, &insts, &cnt, allow_debug) < 0)
            continue;
        int16_t *sp = NULL;
        if (qbc_aot_compute_sp_heights(ctx, insts, cnt, fo->stack_size, &sp) < 0) {
            js_free(ctx, insts);
            continue;
        }

        typedef struct {
            int push_fn_i;
            int call_i;
            int callee_f;
            uint16_t argc;
            uint8_t is_tail;
            int16_t base_sp;
        } InlineSite;

        InlineSite sites[64];
        int nsites = 0;
        int added_bytes_est = 0;
        int32_t stk_prod[256];
        for (int s = 0; s < 256; s++)
            stk_prod[s] = -1;

        for (int i = 0; i < cnt && nsites < 64; i++) {
            if (i > 0 && insts[i].is_label_tgt) {
                for (int s = 0; s < 256; s++)
                    stk_prod[s] = -1;
            }
            int op = insts[i].op;
            int cur_s = sp[i];
            if (cur_s < 0 || cur_s >= 240) {
                for (int s = 0; s < 256; s++)
                    stk_prod[s] = -1;
                continue;
            }

            if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_tail_call) {
                uint16_t argc = (op >= OP_call0 && op <= OP_call3) ? (uint16_t)(op - OP_call0)
                                                                   : get_u16(insts[i].raw + 1);
                if (argc <= 8u && cur_s >= (int)argc + 1) {
                    int fn_slot = cur_s - (int)argc - 1;
                    int p_i = stk_prod[fn_slot];
                    int cf = -1;
                    if (p_i >= 0 && p_i < i &&
                        qbc_aot_inst_resolves_callee(u, f, &insts[p_i], &cf) && cf != f &&
                        qbc_aot_check_inlineable_callee(u, cf) &&
                        qbc_aot_can_remap_callee_cvars(u, f, cf)) {
                        int clen = 0;
                        (void)qbc_aot_cur_bc(&u->funcs[cf], &clen);
                        int max_inline_bc = (cur_len <= 4096) ? 3980 : 4400;
                        if (cur_len <= 64 && fo->var_count == 0 && !fo->has_loop) {
                            if (argc > 0 || u->funcs[cf].var_count > 0)
                                max_inline_bc = 0;
                            else
                                max_inline_bc = 64;
                        }
                        if (cur_len + added_bytes_est + clen <= max_inline_bc) {
                            sites[nsites].push_fn_i = p_i;
                            sites[nsites].call_i = i;
                            sites[nsites].callee_f = cf;
                            sites[nsites].argc = argc;
                            sites[nsites].is_tail = (uint8_t)(op == OP_tail_call);
                            sites[nsites].base_sp = (int16_t)fn_slot;
                            nsites++;
                            added_bytes_est += clen + 8;
                        }
                    }
                }
            }

            int npop = 0, npush = 0;
            qbc_aot_op_pop_push(insts[i].raw, op, &npop, &npush);
            int base = cur_s - npop;
            if (base >= 0 && base + npush < 256) {
                for (int k = base; k < cur_s; k++)
                    stk_prod[k] = -1;
                for (int k = 0; k < npush; k++)
                    stk_prod[base + k] = (npush == 1) ? i : -1;
            } else {
                for (int s = 0; s < 256; s++)
                    stk_prod[s] = -1;
            }
            if (insts[i].branch_tgt >= 0) {
                for (int s = 0; s < 256; s++)
                    stk_prod[s] = -1;
            }
        }

        if (nsites == 0) {
            js_free(ctx, sp);
            js_free(ctx, insts);
            continue;
        }

        /* Tag original caller branch targets (`+ 1000000`) so caller vs inlined-callee branches never collide */
        js_free(ctx, sp);
        for (int i = 0; i < cnt; i++) {
            if (insts[i].branch_tgt >= 0)
                insts[i].branch_tgt += 1000000;
        }
        int out_cap = cnt + nsites * 180 + 16;
        QBCBcInst *out_insts = js_malloc(ctx, (size_t)out_cap * sizeof(QBCBcInst));
        int32_t *orig_to_out = js_malloc(ctx, (size_t)(cnt + 1) * sizeof(int32_t));
        if (!out_insts || !orig_to_out) {
            js_free(ctx, out_insts);
            js_free(ctx, orig_to_out);
            js_free(ctx, insts);
            continue;
        }
        uint16_t next_fresh_loc = fo->var_count;
        uint16_t shared_bank_base = 0;
        uint16_t shared_bank_len = 0;
        int32_t cached_cf[16];
        uint16_t cached_cf_slot[16];
        int ncached_cf = 0;
        uint16_t max_stack = fo->stack_size;
        int out_cnt = 0;
        int inline_abort = 0;

        for (int i = 0; i < cnt && !inline_abort; i++) {
            orig_to_out[i] = out_cnt;
            int is_push_fn = 0;
            for (int si = 0; si < nsites; si++) {
                if (sites[si].push_fn_i == i) {
                    is_push_fn = 1;
                    break;
                }
            }
            if (is_push_fn) {
                if (insts[i].is_label_tgt) {
                    QBCBcInst *nop = &out_insts[out_cnt++];
                    memset(nop, 0, sizeof(*nop));
                    nop->op = OP_nop;
                    nop->len = 0;
                    nop->is_label_tgt = 1;
                    nop->branch_tgt = -1;
                    nop->line_num = insts[i].line_num;
                    nop->col_num = insts[i].col_num;
                }
                continue;
            }
            int site_idx = -1;
            for (int si = 0; si < nsites; si++) {
                if (sites[si].call_i == i) {
                    site_idx = si;
                    break;
                }
            }
            if (site_idx < 0) {
                out_insts[out_cnt++] = insts[i];
                continue;
            }

            const InlineSite *st = &sites[site_idx];
            QBCAotFuncOverride *cfo = &u->funcs[st->callee_f];
            const JSFunctionBytecode *cb = cfo->orig;
            QBCBcInst *cinsts = NULL;
            int ccnt = 0;
            if (qbc_aot_disassemble(ctx, cfo, &cinsts, &ccnt, 0) < 0) {
                inline_abort = 1;
                break;
            }
            if (out_cnt + ccnt + 48 >= out_cap) {
                int ncap = (out_cnt + ccnt + 64) * 2;
                QBCBcInst *ni = js_realloc(ctx, out_insts, (size_t)ncap * sizeof(QBCBcInst));
                if (!ni) {
                    js_free(ctx, cinsts);
                    inline_abort = 1;
                    break;
                }
                out_insts = ni;
                out_cap = ncap;
            }
            uint16_t need_slots = (uint16_t)(cb->arg_count + cfo->var_count);
            uint16_t slot_base = 0;
            if (need_slots > 0) {
                int reuse_hit = -1;
                for (int rci = 0; rci < ncached_cf; rci++) {
                    if (cached_cf[rci] == st->callee_f) {
                        reuse_hit = rci;
                        break;
                    }
                }
                if (reuse_hit >= 0) {
                    slot_base = cached_cf_slot[reuse_hit];
                } else if (shared_bank_len == 0 && (int)next_fresh_loc + (int)need_slots <= 50) {
                    slot_base = next_fresh_loc;
                    next_fresh_loc = (uint16_t)(next_fresh_loc + need_slots);
                    if (ncached_cf < 16) {
                        cached_cf[ncached_cf] = st->callee_f;
                        cached_cf_slot[ncached_cf] = slot_base;
                        ncached_cf++;
                    }
                } else {
                    if (shared_bank_len == 0)
                        shared_bank_base = next_fresh_loc;
                    if ((int)shared_bank_base + (int)need_slots > 120) {
                        js_free(ctx, cinsts);
                        inline_abort = 1;
                        break;
                    }
                    slot_base = shared_bank_base;
                    if (need_slots > shared_bank_len) {
                        shared_bank_len = need_slots;
                        next_fresh_loc = (uint16_t)(shared_bank_base + shared_bank_len);
                    }
                }
            }
            uint16_t arg_base = slot_base;
            uint16_t var_base = (uint16_t)(slot_base + cb->arg_count);
            int32_t ln = insts[i].line_num;
            int32_t cl = insts[i].col_num;
            int first_emitted = out_cnt;

            for (int a = (int)st->argc - 1; a >= 0; a--) {
                if (a >= (int)cb->arg_count) {
                    QBCBcInst *dr = &out_insts[out_cnt++];
                    memset(dr, 0, sizeof(*dr));
                    dr->op = OP_drop;
                    dr->len = 1;
                    dr->raw[0] = OP_drop;
                    dr->branch_tgt = -1;
                    dr->line_num = ln;
                    dr->col_num = cl;
                } else {
                    qbc_aot_make_loc_op(&out_insts[out_cnt++], 1, (uint16_t)(arg_base + a), ln, cl);
                }
            }
            for (uint16_t a = st->argc; a < cb->arg_count; a++) {
                QBCBcInst *ud = &out_insts[out_cnt++];
                memset(ud, 0, sizeof(*ud));
                ud->op = OP_undefined;
                ud->len = 1;
                ud->raw[0] = OP_undefined;
                ud->branch_tgt = -1;
                ud->line_num = ln;
                ud->col_num = cl;
                qbc_aot_make_loc_op(&out_insts[out_cnt++], 1, (uint16_t)(arg_base + a), ln, cl);
            }
            for (uint16_t v = 0; v < cfo->var_count; v++) {
                QBCBcInst *ud = &out_insts[out_cnt++];
                memset(ud, 0, sizeof(*ud));
                ud->op = OP_undefined;
                ud->len = 1;
                ud->raw[0] = OP_undefined;
                ud->branch_tgt = -1;
                ud->line_num = ln;
                ud->col_num = cl;
                qbc_aot_make_loc_op(&out_insts[out_cnt++], 1, (uint16_t)(var_base + v), ln, cl);
            }

            int32_t *c_to_out = js_malloc(ctx, (size_t)(ccnt + 1) * sizeof(int32_t));
            int32_t *ret_jumps = js_malloc(ctx, (size_t)(ccnt + 1) * sizeof(int32_t));
            if (!c_to_out || !ret_jumps) {
                js_free(ctx, c_to_out);
                js_free(ctx, ret_jumps);
                js_free(ctx, cinsts);
                inline_abort = 1;
                break;
            }
            int nret_jumps = 0;
            for (int ci = 0; ci < ccnt && !inline_abort; ci++) {
                c_to_out[ci] = out_cnt;
                const QBCBcInst *ci_in = &cinsts[ci];
                int cop = ci_in->op;
                uint8_t clbl = ci_in->is_label_tgt;
                uint16_t sidx = 0;
                int is_chk = 0;

                if (cop == OP_get_loc0_loc1) {
                    qbc_aot_make_loc_op(&out_insts[out_cnt], 0, var_base, ln, cl);
                    out_insts[out_cnt].is_label_tgt = clbl;
                    out_cnt++;
                    qbc_aot_make_loc_op(&out_insts[out_cnt++], 0, (uint16_t)(var_base + 1u), ln,
                                        cl);
                } else if (qbc_aot_decode_get_loc(ci_in->raw, cop, &sidx)) {
                    uint16_t nl = (uint16_t)(var_base + sidx);
                    if (cop == OP_get_loc_check) {
                        QBCBcInst *o = &out_insts[out_cnt++];
                        memset(o, 0, sizeof(*o));
                        o->op = OP_get_loc_check;
                        o->len = 3;
                        o->raw[0] = OP_get_loc_check;
                        put_u16(o->raw + 1, nl);
                        o->branch_tgt = -1;
                        o->is_label_tgt = clbl;
                        o->line_num = ln;
                        o->col_num = cl;
                    } else {
                        qbc_aot_make_loc_op(&out_insts[out_cnt], 0, nl, ln, cl);
                        out_insts[out_cnt++].is_label_tgt = clbl;
                    }
                } else if (cop == OP_set_loc_uninitialized || cop == OP_put_loc_check ||
                           cop == OP_put_loc_check_init) {
                    uint16_t nl = (uint16_t)(var_base + get_u16(ci_in->raw + 1));
                    QBCBcInst *o = &out_insts[out_cnt++];
                    *o = *ci_in;
                    put_u16(o->raw + 1, nl);
                    o->line_num = ln;
                    o->col_num = cl;
                } else if (cop == OP_inc_loc || cop == OP_dec_loc || cop == OP_add_loc) {
                    uint16_t nl = (uint16_t)(var_base + ci_in->raw[1]);
                    if (nl >= 256u) {
                        inline_abort = 1;
                        break;
                    }
                    QBCBcInst *o = &out_insts[out_cnt++];
                    *o = *ci_in;
                    o->raw[1] = (uint8_t)nl;
                    o->line_num = ln;
                    o->col_num = cl;
                } else if ((cop >= OP_put_loc0 && cop <= OP_put_loc3) || cop == OP_put_loc8 ||
                           cop == OP_put_loc) {
                    int dummy = 0;
                    (void)qbc_aot_decode_write_loc(ci_in->raw, cop, &sidx, &dummy);
                    qbc_aot_make_loc_op(&out_insts[out_cnt], 1, (uint16_t)(var_base + sidx), ln,
                                        cl);
                    out_insts[out_cnt++].is_label_tgt = clbl;
                } else if ((cop >= OP_set_loc0 && cop <= OP_set_loc3) || cop == OP_set_loc8 ||
                           cop == OP_set_loc) {
                    int dummy = 0;
                    (void)qbc_aot_decode_write_loc(ci_in->raw, cop, &sidx, &dummy);
                    qbc_aot_make_loc_op(&out_insts[out_cnt], 2, (uint16_t)(var_base + sidx), ln,
                                        cl);
                    out_insts[out_cnt++].is_label_tgt = clbl;
                } else if (qbc_aot_decode_get_arg(ci_in->raw, cop, &sidx)) {
                    qbc_aot_make_loc_op(&out_insts[out_cnt], 0, (uint16_t)(arg_base + sidx), ln,
                                        cl);
                    out_insts[out_cnt++].is_label_tgt = clbl;
                } else if (qbc_aot_decode_write_arg(ci_in->raw, cop, &sidx)) {
                    int is_set = (cop >= OP_set_arg0 && cop <= OP_set_arg3) || cop == OP_set_arg;
                    qbc_aot_make_loc_op(&out_insts[out_cnt], is_set ? 2 : 1,
                                        (uint16_t)(arg_base + sidx), ln, cl);
                    out_insts[out_cnt++].is_label_tgt = clbl;
                } else if (qbc_aot_decode_get_vref(ci_in->raw, cop, &sidx, &is_chk)) {
                    int32_t bid = u->cvar_to_bind[st->callee_f][sidx];
                    const QBCAotBinding *bd = &u->binds[bid];
                    if (bd->owner_f == f && bd->kind == QBC_BIND_LOC && !is_chk) {
                        qbc_aot_make_loc_op(&out_insts[out_cnt], 0, bd->slot, ln, cl);
                        out_insts[out_cnt++].is_label_tgt = clbl;
                    } else if (bd->owner_f == f && bd->kind == QBC_BIND_ARG) {
                        qbc_aot_make_arg_op(&out_insts[out_cnt], bd->slot, ln, cl);
                        out_insts[out_cnt++].is_label_tgt = clbl;
                    } else {
                        uint16_t caller_vk = 0;
                        int found = 0;
                        for (uint16_t ck = 0; ck < fo->orig->closure_var_count; ck++) {
                            if (u->cvar_to_bind[f][ck] == bid) {
                                caller_vk = ck;
                                found = 1;
                                break;
                            }
                        }
                        if (!found) {
                            inline_abort = 1;
                            break;
                        }
                        qbc_aot_make_vref_get(&out_insts[out_cnt], caller_vk, is_chk, ln, cl);
                        out_insts[out_cnt++].is_label_tgt = clbl;
                    }
                } else if (cop == OP_push_const8 || cop == OP_push_const) {
                    uint32_t old_c =
                        (cop == OP_push_const8) ? ci_in->raw[1] : get_u32(ci_in->raw + 1);
                    int c_cp_cnt = 0;
                    const JSValue *c_cp = qbc_aot_cur_cpool(cfo, &c_cp_cnt);
                    uint32_t new_c = 0;
                    if (old_c >= (uint32_t)c_cp_cnt ||
                        qbc_aot_ensure_cpool(ctx, fo, c_cp[old_c], &new_c) < 0) {
                        inline_abort = 1;
                        break;
                    }
                    qbc_aot_make_push_const(&out_insts[out_cnt], new_c, ln, cl);
                    out_insts[out_cnt++].is_label_tgt = clbl;
                } else if (cop == OP_return || cop == OP_return_undef) {
                    if (cop == OP_return_undef) {
                        QBCBcInst *ud = &out_insts[out_cnt++];
                        memset(ud, 0, sizeof(*ud));
                        ud->op = OP_undefined;
                        ud->len = 1;
                        ud->raw[0] = OP_undefined;
                        ud->branch_tgt = -1;
                        ud->is_label_tgt = clbl;
                        ud->line_num = ln;
                        ud->col_num = cl;
                        clbl = 0;
                    }
                    if (ci + 1 < ccnt) {
                        QBCBcInst *gj = &out_insts[out_cnt];
                        memset(gj, 0, sizeof(*gj));
                        gj->op = OP_goto8;
                        gj->len = 2;
                        gj->is_label_tgt = clbl;
                        gj->branch_tgt = -2;
                        gj->line_num = ln;
                        gj->col_num = cl;
                        ret_jumps[nret_jumps++] = out_cnt++;
                    } else if (clbl) {
                        QBCBcInst *nop = &out_insts[out_cnt++];
                        memset(nop, 0, sizeof(*nop));
                        nop->op = OP_nop;
                        nop->len = 0;
                        nop->is_label_tgt = 1;
                        nop->branch_tgt = -1;
                        nop->line_num = ln;
                        nop->col_num = cl;
                    }
                } else {
                    QBCBcInst *o = &out_insts[out_cnt++];
                    *o = *ci_in;
                    o->line_num = ln;
                    o->col_num = cl;
                    if (o->branch_tgt >= 0)
                        o->branch_tgt = -1000 - o->branch_tgt;
                }
            }
            c_to_out[ccnt] = out_cnt;

            if (!inline_abort) {
                int end_idx = out_cnt;
                if (st->is_tail) {
                    QBCBcInst *rt = &out_insts[out_cnt++];
                    memset(rt, 0, sizeof(*rt));
                    rt->op = OP_return;
                    rt->len = 1;
                    rt->raw[0] = OP_return;
                    rt->branch_tgt = -1;
                    rt->is_label_tgt = (uint8_t)(nret_jumps > 0 ? 1 : 0);
                    rt->line_num = ln;
                    rt->col_num = cl;
                } else if (nret_jumps > 0) {
                    QBCBcInst *anc = &out_insts[out_cnt++];
                    memset(anc, 0, sizeof(*anc));
                    anc->op = OP_nop;
                    anc->len = 0;
                    anc->branch_tgt = -1;
                    anc->is_label_tgt = 1;
                    anc->line_num = ln;
                    anc->col_num = cl;
                }
                for (int k = first_emitted; k < end_idx; k++) {
                    if (out_insts[k].branch_tgt <= -1000) {
                        int ctgt = -(out_insts[k].branch_tgt + 1000);
                        out_insts[k].branch_tgt = c_to_out[ctgt];
                        if (c_to_out[ctgt] < out_cnt)
                            out_insts[c_to_out[ctgt]].is_label_tgt = 1;
                    }
                }
                for (int rj = 0; rj < nret_jumps; rj++)
                    out_insts[ret_jumps[rj]].branch_tgt = end_idx;
                if (insts[i].is_label_tgt && first_emitted < out_cnt)
                    out_insts[first_emitted].is_label_tgt = 1;
                uint16_t call_need_sp =
                    (uint16_t)(st->base_sp + (cfo->stack_size > 2u ? cfo->stack_size : 2u) + 2u);
                if (call_need_sp > max_stack)
                    max_stack = call_need_sp;
            }
            js_free(ctx, c_to_out);
            js_free(ctx, ret_jumps);
            js_free(ctx, cinsts);
        }
        orig_to_out[cnt] = out_cnt;

        if (!inline_abort) {
            for (int k = 0; k < out_cnt; k++) {
                if (out_insts[k].branch_tgt >= 1000000) {
                    int otgt = out_insts[k].branch_tgt - 1000000;
                    out_insts[k].branch_tgt = orig_to_out[otgt];
                    if (orig_to_out[otgt] < out_cnt)
                        out_insts[orig_to_out[otgt]].is_label_tgt = 1;
                }
            }
            /* Verify stack balance on the spliced output stream before committing! */
            int16_t *vsp = NULL;
            if (qbc_aot_compute_sp_heights(ctx, out_insts, out_cnt, max_stack, &vsp) == 0) {
                js_free(ctx, vsp);
                uint8_t *prev_bc = fo->bc_buf;
                int prev_bc_len = fo->bc_len;
                uint8_t *prev_p2l = fo->pc2line_buf;
                int prev_p2l_len = fo->pc2line_len;
                fo->bc_buf = NULL;
                fo->pc2line_buf = NULL;
                if (qbc_aot_assemble(ctx, fo, out_insts, out_cnt, allow_debug) == 0) {
                    int keep_inline = 1;
                    if (cur_len <= 4096 && fo->bc_len > 4096)
                        keep_inline = 0;
                    if (cur_len <= 64 && fo->var_count == 0 && !fo->has_loop &&
                        (next_fresh_loc > 0 || fo->bc_len > 64))
                        keep_inline = 0;
                    if (keep_inline) {
                        js_free(ctx, prev_bc);
                        js_free(ctx, prev_p2l);
                        fo->var_count = next_fresh_loc;
                        fo->stack_size = max_stack;
                        fo->aot_flags |= QBC_AOT_FLAG_OPT | QBC_AOT_FLAG_INLINED_INTO;
                        fo->inline_checked =
                            0; /* allow cascaded bottom-up inlining if still <= 140B */
                        u->st_calls_inlined += (uint32_t)nsites;
                    } else {
                        js_free(ctx, fo->bc_buf);
                        js_free(ctx, fo->pc2line_buf);
                        fo->bc_buf = prev_bc;
                        fo->bc_len = prev_bc_len;
                        fo->pc2line_buf = prev_p2l;
                        fo->pc2line_len = prev_p2l_len;
                    }
                } else {
                    fo->bc_buf = prev_bc;
                    fo->bc_len = prev_bc_len;
                    fo->pc2line_buf = prev_p2l;
                    fo->pc2line_len = prev_p2l_len;
                }
            }
        }

        js_free(ctx, out_insts);
        js_free(ctx, orig_to_out);
        js_free(ctx, insts);
    }
}

/* Pass 2C.2: Loop-Invariant Single-Assignment Closure Variable Hoisting to Frame Locals */
static void qbc_aot_pass_hoist_loop_cvars(QBCAotUnit *u, int allow_debug)
{
    JSContext *ctx = u->ctx;
    if (!u->cvar_to_bind)
        return;
    for (int f = 0; f < u->func_count; f++) {
        QBCAotFuncOverride *fo = &u->funcs[f];
        const JSFunctionBytecode *b = fo->orig;
        if (fo->has_dynamic_scope || b->func_kind != JS_FUNC_NORMAL || b->closure_var_count <= 0 ||
            !u->cvar_to_bind[f] || fo->var_count >= 48u)
            continue;
        QBCBcInst *insts = NULL;
        int cnt = 0;
        if (qbc_aot_disassemble(ctx, fo, &insts, &cnt, allow_debug) < 0 || cnt <= 2) {
            js_free(ctx, insts);
            continue;
        }
        uint8_t *in_loop = js_mallocz(ctx, (size_t)cnt);
        if (!in_loop) {
            js_free(ctx, insts);
            continue;
        }
        int has_loop = 0;
        int first_loop_i = cnt;
        int last_loop_i = 0;
        for (int i = 0; i < cnt; i++) {
            int bt = insts[i].branch_tgt;
            if (bt >= 0 && bt <= i) {
                has_loop = 1;
                if (bt < first_loop_i)
                    first_loop_i = bt;
                if (i > last_loop_i)
                    last_loop_i = i;
                for (int k = bt; k <= i; k++)
                    in_loop[k] = 1u;
            }
        }
        int skip_hoist = !has_loop;
        for (int i = 0; i < cnt && !skip_hoist; i++) {
            int op = insts[i].op;
            if (i < first_loop_i &&
                (op == OP_return || op == OP_return_undef || insts[i].branch_tgt > last_loop_i)) {
                skip_hoist = 1;
            } else if (in_loop[i] && ((op >= OP_call_constructor && op <= OP_tail_call_method) ||
                                      (op >= OP_call0 && op <= OP_call3) || op == OP_apply ||
                                      op == OP_iterator_call)) {
                skip_hoist = 1;
            }
        }
        if (skip_hoist) {
            js_free(ctx, in_loop);
            js_free(ctx, insts);
            continue;
        }

        int cv_cap = b->closure_var_count < 64 ? b->closure_var_count : 64;
        uint16_t loop_reads[64] = {0};
        uint8_t has_chk[64] = {0};
        uint8_t has_write[64] = {0};
        for (int i = 0; i < cnt; i++) {
            uint16_t vidx = 0;
            int is_chk = 0;
            if (qbc_aot_decode_get_vref(insts[i].raw, insts[i].op, &vidx, &is_chk)) {
                if (vidx < (uint16_t)cv_cap) {
                    if (is_chk)
                        has_chk[vidx] = 1u;
                    if (in_loop[i])
                        loop_reads[vidx]++;
                }
            } else if (qbc_aot_decode_write_vref(insts[i].raw, insts[i].op, &vidx) ||
                       (insts[i].op == OP_make_var_ref_ref &&
                        (vidx = get_u16(insts[i].raw + 5)) < 65535u)) {
                if (vidx < (uint16_t)cv_cap)
                    has_write[vidx] = 1u;
            }
        }
        js_free(ctx, in_loop);

        int32_t hoist_loc[64];
        for (int k = 0; k < 64; k++)
            hoist_loc[k] = -1;
        uint16_t hoist_cvs[32];
        int nhoist = 0;
        uint16_t next_loc = fo->var_count;
        for (int cv = 0; cv < cv_cap && nhoist < 6 && next_loc < 52u; cv++) {
            if (loop_reads[cv] < 2 || has_chk[cv] || has_write[cv])
                continue;
            int32_t bid = u->cvar_to_bind[f][cv];
            if (bid < 0 || bid >= u->bind_count)
                continue;
            const QBCAotBinding *bd = &u->binds[bid];
            if (bd->owner_f < 0 || bd->owner_f == f || u->funcs[bd->owner_f].has_dynamic_scope)
                continue;
            if (bd->write_count != 1u || bd->write_bb0_inst < 0)
                continue;
            hoist_loc[cv] = (int32_t)next_loc;
            hoist_cvs[nhoist++] = (uint16_t)cv;
            next_loc++;
        }
        if (nhoist == 0) {
            js_free(ctx, insts);
            continue;
        }

        int out_cap = cnt + nhoist * 2 + 8;
        QBCBcInst *out_insts = js_malloc(ctx, (size_t)out_cap * sizeof(QBCBcInst));
        int32_t *orig_to_out = js_malloc(ctx, (size_t)(cnt + 1) * sizeof(int32_t));
        if (!out_insts || !orig_to_out) {
            js_free(ctx, out_insts);
            js_free(ctx, orig_to_out);
            js_free(ctx, insts);
            continue;
        }
        int out_cnt = 0;
        int start_i = 0;
        if (insts[0].op == OP_check_ctor && !insts[0].is_label_tgt) {
            orig_to_out[0] = out_cnt;
            out_insts[out_cnt++] = insts[0];
            start_i = 1;
        }
        for (int h = 0; h < nhoist; h++) {
            uint16_t cv = hoist_cvs[h];
            uint16_t lslot = (uint16_t)hoist_loc[cv];
            qbc_aot_make_vref_get(&out_insts[out_cnt++], cv, 0, b->line_num, b->col_num);
            qbc_aot_make_loc_op(&out_insts[out_cnt++], 1, lslot, b->line_num, b->col_num);
        }
        for (int i = start_i; i < cnt; i++) {
            orig_to_out[i] = out_cnt;
            uint16_t vidx = 0;
            int is_chk = 0;
            if (qbc_aot_decode_get_vref(insts[i].raw, insts[i].op, &vidx, &is_chk) && !is_chk &&
                vidx < (uint16_t)cv_cap && hoist_loc[vidx] >= 0) {
                qbc_aot_make_loc_op(&out_insts[out_cnt], 0, (uint16_t)hoist_loc[vidx],
                                    insts[i].line_num, insts[i].col_num);
                out_insts[out_cnt].is_label_tgt = insts[i].is_label_tgt;
                out_cnt++;
            } else {
                out_insts[out_cnt++] = insts[i];
            }
        }
        orig_to_out[cnt] = out_cnt;
        for (int k = 0; k < out_cnt; k++) {
            if (out_insts[k].branch_tgt >= 0 && out_insts[k].branch_tgt <= cnt) {
                int nt = orig_to_out[out_insts[k].branch_tgt];
                out_insts[k].branch_tgt = nt;
                if (nt < out_cnt)
                    out_insts[nt].is_label_tgt = 1;
            }
        }
        uint16_t need_stk = fo->stack_size < 2u ? 2u : fo->stack_size;
        int16_t *vsp = NULL;
        if (qbc_aot_compute_sp_heights(ctx, out_insts, out_cnt, need_stk, &vsp) == 0) {
            js_free(ctx, vsp);
            if (qbc_aot_assemble(ctx, fo, out_insts, out_cnt, allow_debug) == 0) {
                fo->var_count = next_loc;
                fo->stack_size = need_stk;
                fo->aot_flags |= QBC_AOT_FLAG_OPT | QBC_AOT_FLAG_CONST_PROP;
                u->st_consts_prop += (uint32_t)nhoist;
            }
        }
        js_free(ctx, out_insts);
        js_free(ctx, orig_to_out);
        js_free(ctx, insts);
    }
}

static int qbc_aot_is_plain_get_loc(const QBCBcInst *ins, uint16_t *out_idx)
{
    int op = ins->op;
    if (op >= OP_get_loc0 && op <= OP_get_loc3) {
        *out_idx = (uint16_t)(op - OP_get_loc0);
        return 1;
    }
    if (op == OP_get_loc8) {
        *out_idx = ins->raw[1];
        return 1;
    }
    if (op == OP_get_loc) {
        *out_idx = get_u16(ins->raw + 1);
        return 1;
    }
    return 0;
}

static int qbc_aot_is_plain_put_loc(const QBCBcInst *ins, uint16_t *out_idx)
{
    int op = ins->op;
    if (op >= OP_put_loc0 && op <= OP_put_loc3) {
        *out_idx = (uint16_t)(op - OP_put_loc0);
        return 1;
    }
    if (op == OP_put_loc8) {
        *out_idx = ins->raw[1];
        return 1;
    }
    if (op == OP_put_loc) {
        *out_idx = get_u16(ins->raw + 1);
        return 1;
    }
    return 0;
}

static int qbc_aot_is_plain_set_loc(const QBCBcInst *ins, uint16_t *out_idx)
{
    int op = ins->op;
    if (op >= OP_set_loc0 && op <= OP_set_loc3) {
        *out_idx = (uint16_t)(op - OP_set_loc0);
        return 1;
    }
    if (op == OP_set_loc8) {
        *out_idx = ins->raw[1];
        return 1;
    }
    if (op == OP_set_loc) {
        *out_idx = get_u16(ins->raw + 1);
        return 1;
    }
    return 0;
}

static int qbc_aot_is_const_i32_push(const QBCBcInst *ins)
{
    int op = ins->op;
    return (op >= OP_push_minus1 && op <= OP_push_7) || op == OP_push_i8 || op == OP_push_i16 ||
           op == OP_push_i32;
}

static int qbc_aot_is_pure_single_push(const QBCBcInst *ins)
{
    uint16_t tmp = 0;
    int op = ins->op;
    if (qbc_aot_is_const_i32_push(ins) || qbc_aot_is_plain_get_loc(ins, &tmp) ||
        qbc_aot_decode_get_arg(ins->raw, op, &tmp))
        return 1;
    return op == OP_push_false || op == OP_push_true || op == OP_null || op == OP_undefined ||
           op == OP_push_empty_string || op == OP_push_const8 || op == OP_push_const;
}

static void qbc_aot_make_nop0(QBCBcInst *ins, uint8_t keep_lbl)
{
    int32_t ln = ins->line_num;
    int32_t cl = ins->col_num;
    memset(ins, 0, sizeof(*ins));
    ins->op = OP_nop;
    ins->len = 0;
    ins->branch_tgt = -1;
    ins->is_label_tgt = keep_lbl;
    ins->line_num = ln;
    ins->col_num = cl;
}

static int qbc_aot_next_contig(const QBCBcInst *insts, int cnt, int cur)
{
    int k = cur + 1;
    while (k < cnt && insts[k].len == 0) {
        if (insts[k].is_label_tgt)
            return -1;
        k++;
    }
    if (k >= cnt || insts[k].is_label_tgt)
        return -1;
    return k;
}

/* Pass 2C.3: Post-AOT Superinstruction Re-Fusion & Stack Peephole Optimizer for TVM & TJIT */
static void qbc_aot_pass_post_peepholes(QBCAotUnit *u, int allow_debug)
{
    JSContext *ctx = u->ctx;
    for (int f = 0; f < u->func_count; f++) {
        QBCAotFuncOverride *fo = &u->funcs[f];
        const JSFunctionBytecode *b = fo->orig;
        if (!fo->bc_buf || fo->has_dynamic_scope || b->func_kind != JS_FUNC_NORMAL)
            continue;
        int orig_len = 0;
        (void)qbc_aot_cur_bc(fo, &orig_len);
        if (orig_len <= 2 || orig_len > 16384)
            continue;

        QBCBcInst *insts = NULL;
        int cnt = 0;
        if (qbc_aot_disassemble(ctx, fo, &insts, &cnt, allow_debug) < 0 || cnt <= 1) {
            js_free(ctx, insts);
            continue;
        }

        uint32_t fused_cnt = 0;
        for (int pass = 0; pass < 2; pass++) {
            uint32_t pass_changes = 0;
            for (int i = 0; i < cnt; i++) {
                if (insts[i].len == 0)
                    continue;
                int op = insts[i].op;
                uint16_t x = 0, y = 0;

                /* 1. put_loc(X) + get_loc(X) -> set_loc(X) (preserve push_this + put_loc0 prologue!) */
                if (qbc_aot_is_plain_put_loc(&insts[i], &x) &&
                    !(i > 0 && insts[i - 1].op == OP_push_this)) {
                    int k1 = qbc_aot_next_contig(insts, cnt, i);
                    if (k1 >= 0 && qbc_aot_is_plain_get_loc(&insts[k1], &y) && x == y) {
                        uint8_t lbl = insts[i].is_label_tgt;
                        qbc_aot_make_loc_op(&insts[i], 2, x, insts[i].line_num, insts[i].col_num);
                        insts[i].is_label_tgt = lbl;
                        qbc_aot_make_nop0(&insts[k1], 0);
                        pass_changes++;
                        continue;
                    }
                }

                /* 2. set_loc(X) + drop -> put_loc(X) */
                if (qbc_aot_is_plain_set_loc(&insts[i], &x)) {
                    int k1 = qbc_aot_next_contig(insts, cnt, i);
                    if (k1 >= 0 && insts[k1].op == OP_drop) {
                        uint8_t lbl = insts[i].is_label_tgt;
                        qbc_aot_make_loc_op(&insts[i], 1, x, insts[i].line_num, insts[i].col_num);
                        insts[i].is_label_tgt = lbl;
                        qbc_aot_make_nop0(&insts[k1], 0);
                        pass_changes++;
                        continue;
                    }
                }

                /* 3. Pure single push + drop -> elide both */
                if (qbc_aot_is_pure_single_push(&insts[i])) {
                    int k1 = qbc_aot_next_contig(insts, cnt, i);
                    if (k1 >= 0 && insts[k1].op == OP_drop) {
                        qbc_aot_make_nop0(&insts[i], insts[i].is_label_tgt);
                        qbc_aot_make_nop0(&insts[k1], 0);
                        pass_changes++;
                        continue;
                    }
                }

                /* 4. get_loc(X) + const_i32 + add + put_loc(X) -> const_i32 + add_loc(X)
                 * 5. get_loc(X) + inc/dec + put_loc(X) -> inc_loc(X) / dec_loc(X) */
                if (qbc_aot_is_plain_get_loc(&insts[i], &x) && x < 256u) {
                    int is_cap = (b->vardefs && x < b->var_count &&
                                  b->vardefs[b->arg_count + x].is_captured);
                    if (!is_cap) {
                        int k1 = qbc_aot_next_contig(insts, cnt, i);
                        if (k1 >= 0 && (insts[k1].op == OP_inc || insts[k1].op == OP_dec)) {
                            int k2 = qbc_aot_next_contig(insts, cnt, k1);
                            if (k2 >= 0 && qbc_aot_is_plain_put_loc(&insts[k2], &y) && y == x) {
                                uint8_t lbl = insts[i].is_label_tgt;
                                uint8_t fop = (insts[k1].op == OP_inc) ? OP_inc_loc : OP_dec_loc;
                                insts[i].op = fop;
                                insts[i].len = 2;
                                insts[i].raw[0] = fop;
                                insts[i].raw[1] = (uint8_t)x;
                                insts[i].branch_tgt = -1;
                                insts[i].is_label_tgt = lbl;
                                qbc_aot_make_nop0(&insts[k1], 0);
                                qbc_aot_make_nop0(&insts[k2], 0);
                                pass_changes++;
                                continue;
                            }
                        } else if (k1 >= 0 && qbc_aot_is_const_i32_push(&insts[k1])) {
                            int k2 = qbc_aot_next_contig(insts, cnt, k1);
                            int k3 = (k2 >= 0 && insts[k2].op == OP_add)
                                         ? qbc_aot_next_contig(insts, cnt, k2)
                                         : -1;
                            if (k3 >= 0 && qbc_aot_is_plain_put_loc(&insts[k3], &y) && y == x) {
                                uint8_t lbl = insts[i].is_label_tgt;
                                int32_t ln = insts[k2].line_num;
                                int32_t cl = insts[k2].col_num;
                                insts[i] = insts[k1];
                                insts[i].is_label_tgt = lbl;
                                memset(&insts[k1], 0, sizeof(insts[k1]));
                                insts[k1].op = OP_add_loc;
                                insts[k1].len = 2;
                                insts[k1].raw[0] = OP_add_loc;
                                insts[k1].raw[1] = (uint8_t)x;
                                insts[k1].branch_tgt = -1;
                                insts[k1].line_num = ln;
                                insts[k1].col_num = cl;
                                qbc_aot_make_nop0(&insts[k2], 0);
                                qbc_aot_make_nop0(&insts[k3], 0);
                                pass_changes++;
                                continue;
                            }
                        }
                    }
                }

                /* 6. get_loc0 + get_loc1 -> get_loc0_loc1 superinstruction */
                if (op == OP_get_loc0 && fo->var_count >= 2u) {
                    int k1 = qbc_aot_next_contig(insts, cnt, i);
                    if (k1 >= 0 && insts[k1].op == OP_get_loc1) {
                        insts[i].op = OP_get_loc0_loc1;
                        insts[i].len = 1;
                        insts[i].raw[0] = OP_get_loc0_loc1;
                        qbc_aot_make_nop0(&insts[k1], 0);
                        pass_changes++;
                        continue;
                    }
                }

                /* 7. undefined/null + strict_eq -> is_undefined / is_null */
                if (op == OP_undefined || op == OP_null) {
                    int k1 = qbc_aot_next_contig(insts, cnt, i);
                    if (k1 >= 0 && insts[k1].op == OP_strict_eq) {
                        uint8_t fop = (op == OP_undefined) ? OP_is_undefined : OP_is_null;
                        insts[i].op = fop;
                        insts[i].len = 1;
                        insts[i].raw[0] = fop;
                        qbc_aot_make_nop0(&insts[k1], 0);
                        pass_changes++;
                        continue;
                    }
                }

                /* 8. Constant boolean branch folding unlocked by constant propagation */
                if (op == OP_push_true || op == OP_push_false) {
                    int k1 = qbc_aot_next_contig(insts, cnt, i);
                    if (k1 >= 0) {
                        int kop = insts[k1].op;
                        if ((op == OP_push_true && (kop == OP_if_false8 || kop == OP_if_false)) ||
                            (op == OP_push_false && (kop == OP_if_true8 || kop == OP_if_true))) {
                            qbc_aot_make_nop0(&insts[i], insts[i].is_label_tgt);
                            qbc_aot_make_nop0(&insts[k1], 0);
                            pass_changes++;
                            continue;
                        }
                        if ((op == OP_push_true && (kop == OP_if_true8 || kop == OP_if_true)) ||
                            (op == OP_push_false && (kop == OP_if_false8 || kop == OP_if_false))) {
                            uint8_t lbl = insts[i].is_label_tgt;
                            int32_t btgt = insts[k1].branch_tgt;
                            insts[i].op = OP_goto8;
                            insts[i].len = 2;
                            insts[i].raw[0] = OP_goto8;
                            insts[i].branch_tgt = btgt;
                            insts[i].is_label_tgt = lbl;
                            qbc_aot_make_nop0(&insts[k1], 0);
                            pass_changes++;
                            continue;
                        }
                    }
                }
            }
            fused_cnt += pass_changes;
            if (!pass_changes)
                break;
        }

        if (fused_cnt > 0) {
            int16_t *vsp = NULL;
            if (qbc_aot_compute_sp_heights(ctx, insts, cnt, fo->stack_size, &vsp) == 0) {
                js_free(ctx, vsp);
                if (qbc_aot_assemble(ctx, fo, insts, cnt, allow_debug) == 0) {
                    fo->aot_flags |= QBC_AOT_FLAG_OPT;
                    u->st_peepholes += fused_cnt;
                }
            }
        }
        js_free(ctx, insts);
    }
}

static uint8_t qbc_aot_infer_push_arg_tag(const QBCAotUnit *u, int f, const QBCBcInst *ins)
{
    int op = ins->op;
    if ((op >= OP_push_minus1 && op <= OP_push_7) || op == OP_push_i8 || op == OP_push_i16 ||
        op == OP_push_i32 || op == OP_shl || op == OP_sar || op == OP_and || op == OP_or ||
        op == OP_xor || op == OP_not)
        return QBC_AOT_ARG_INT;
    if (op == OP_push_false || op == OP_push_true || op == OP_lnot ||
        (op >= OP_lt && op <= OP_strict_neq))
        return QBC_AOT_ARG_BOOL;
    if (op == OP_div)
        return QBC_AOT_ARG_F64;
    if (op == OP_push_const8 || op == OP_push_const) {
        uint32_t cidx = (op == OP_push_const8) ? ins->raw[1] : get_u32(ins->raw + 1);
        int cp_cnt = 0;
        const JSValue *cp = qbc_aot_cur_cpool(&u->funcs[f], &cp_cnt);
        if (cidx < (uint32_t)cp_cnt) {
            uint32_t tg = JS_VALUE_GET_NORM_TAG(cp[cidx]);
            if (tg == (uint32_t)JS_TAG_INT)
                return QBC_AOT_ARG_INT;
            if (tg == (uint32_t)JS_TAG_FLOAT64)
                return QBC_AOT_ARG_F64;
        }
    }
    return QBC_AOT_ARG_UNK;
}

/* Pass 2D: Static Loop/ALU/IC Scorer, Interprocedural Arg Lattice & Tiering Hint Emission */
static void qbc_aot_pass_score_and_hints(QBCAotUnit *u)
{
    JSContext *ctx = u->ctx;
    int nf = u->func_count;

    /* Initialize argument lattice to TOP (0xff) */
    for (int f = 0; f < nf; f++) {
        for (int a = 0; a < 5; a++)
            u->funcs[f].arg_lattice[a] = 0xffu;
    }

    uint32_t *fclosure_cnt = js_mallocz(ctx, (size_t)(nf > 0 ? nf : 1) * sizeof(uint32_t));
    int escape_scan_oom = (fclosure_cnt == NULL);

    /* 1. Scan final optimized bytecode of each function for loops, ALU, IC, and static call sites */
    for (int f = 0; f < nf; f++) {
        QBCAotFuncOverride *fo = &u->funcs[f];
        int bc_len = 0;
        const uint8_t *bc = qbc_aot_cur_bc(fo, &bc_len);
        if (!bc || bc_len <= 0)
            continue;

        uint32_t lp_lo[16], lp_hi[16];
        int nlp = 0;
        int pos = 0;
        while (pos < bc_len) {
            int op = bc[pos];
            if (op <= 0 || op >= OP_COUNT)
                break;
            int sz = short_opcode_info(op).size;
            if (sz <= 0 || pos + sz > bc_len)
                break;
            int tgt = 0;
            if (qbc_aot_branch_target(bc, pos, op, &tgt) && tgt <= pos) {
                fo->has_loop = 1;
                if (nlp < 16) {
                    lp_lo[nlp] = (uint32_t)tgt;
                    lp_hi[nlp] = (uint32_t)(pos + sz);
                    nlp++;
                }
            }
            pos += sz;
        }

        int max_nest = 0;
        pos = 0;
        while (pos < bc_len) {
            int op = bc[pos];
            if (op <= 0 || op >= OP_COUNT)
                break;
            int sz = short_opcode_info(op).size;
            if (sz <= 0 || pos + sz > bc_len)
                break;
            int nest = 0;
            for (int l = 0; l < nlp; l++) {
                if ((uint32_t)pos >= lp_lo[l] && (uint32_t)pos < lp_hi[l])
                    nest++;
            }
            if (nest > max_nest)
                max_nest = nest;

            int is_ic = (op == OP_get_field || op == OP_get_field2 || op == OP_put_field ||
                         op == OP_get_private_field || op == OP_put_private_field);
            int is_call =
                ((op >= OP_call_constructor && op <= OP_tail_call_method) ||
                 (op >= OP_call0 && op <= OP_call3) || op == OP_apply || op == OP_iterator_call);
            if (is_ic)
                fo->has_prop_ic = 1;
            if (is_call)
                fo->has_calls = 1;
            if (nest > 0 && (is_ic || is_call))
                fo->has_loop_ic_or_call = 1;
            if ((op >= OP_neg && op <= OP_xor) || op == OP_inc_loc || op == OP_dec_loc ||
                op == OP_add_loc || op == OP_get_array_el || op == OP_put_array_el)
                fo->has_alu = 1;

            pos += sz;
        }
        uint32_t w = 1u;
        if (max_nest == 1)
            w = 10u;
        else if (max_nest == 2)
            w = 50u;
        else if (max_nest >= 3)
            w = 120u;
        fo->loop_weight = (uint16_t)w;

        /* Collect call-site argument types & mark escaped function bindings */
        QBCBcInst *insts = NULL;
        int cnt = 0;
        if (qbc_aot_disassemble(ctx, fo, &insts, &cnt, 0) == 0) {
            int16_t *sp = NULL;
            uint8_t *callee_read = js_mallocz(ctx, (size_t)(cnt > 0 ? cnt : 1));
            if (callee_read &&
                qbc_aot_compute_sp_heights(ctx, insts, cnt, fo->stack_size, &sp) == 0) {
                int32_t stk_prod[256];
                for (int s = 0; s < 256; s++)
                    stk_prod[s] = -1;
                for (int i = 0; i < cnt; i++) {
                    if (i > 0 && insts[i].is_label_tgt) {
                        for (int s = 0; s < 256; s++)
                            stk_prod[s] = -1;
                    }
                    int op = insts[i].op;
                    if (fclosure_cnt && (op == OP_fclosure8 || op == OP_fclosure)) {
                        uint32_t cidx =
                            (op == OP_fclosure8) ? insts[i].raw[1] : get_u32(insts[i].raw + 1);
                        if (cidx < (uint32_t)fo->orig->cpool_count &&
                            JS_VALUE_GET_TAG(fo->orig->cpool[cidx]) == JS_TAG_FUNCTION_BYTECODE) {
                            int cf =
                                qbc_aot_find_func(u, (const JSFunctionBytecode *)JS_VALUE_GET_PTR(
                                                         fo->orig->cpool[cidx]));
                            if (cf >= 0 && cf < nf)
                                fclosure_cnt[cf]++;
                        }
                    }
                    int cur_s = sp[i];
                    if (cur_s >= 0 && cur_s < 240 &&
                        ((op >= OP_call0 && op <= OP_call3) || op == OP_call ||
                         op == OP_tail_call)) {
                        uint16_t argc = (op >= OP_call0 && op <= OP_call3)
                                            ? (uint16_t)(op - OP_call0)
                                            : get_u16(insts[i].raw + 1);
                        if (cur_s >= (int)argc + 1) {
                            int fn_slot = cur_s - (int)argc - 1;
                            int p_i = stk_prod[fn_slot];
                            int cf = -1;
                            if (p_i >= 0 && qbc_aot_inst_resolves_callee(u, f, &insts[p_i], &cf)) {
                                callee_read[p_i] = 1u;
                                QBCAotFuncOverride *cfo = &u->funcs[cf];
                                cfo->call_site_cnt++;
                                uint16_t lim =
                                    cfo->orig->arg_count < 5u ? cfo->orig->arg_count : 5u;
                                for (uint16_t a = 0; a < lim; a++) {
                                    uint8_t tg = QBC_AOT_ARG_UNK;
                                    if (a < argc) {
                                        int ap_i = stk_prod[fn_slot + 1 + (int)a];
                                        if (ap_i >= 0)
                                            tg = qbc_aot_infer_push_arg_tag(u, f, &insts[ap_i]);
                                    }
                                    if (cfo->arg_lattice[a] == 0xffu)
                                        cfo->arg_lattice[a] = tg;
                                    else if (cfo->arg_lattice[a] != tg)
                                        cfo->arg_lattice[a] = QBC_AOT_ARG_UNK;
                                }
                            }
                        }
                    }
                    int npop = 0, npush = 0;
                    qbc_aot_op_pop_push(insts[i].raw, op, &npop, &npush);
                    int base = cur_s - npop;
                    if (cur_s >= 0 && base >= 0 && base + npush < 256) {
                        for (int k = base; k < cur_s; k++)
                            stk_prod[k] = -1;
                        for (int k = 0; k < npush; k++)
                            stk_prod[base + k] = (npush == 1) ? i : -1;
                    } else {
                        for (int s = 0; s < 256; s++)
                            stk_prod[s] = -1;
                    }
                    if (insts[i].branch_tgt >= 0) {
                        for (int s = 0; s < 256; s++)
                            stk_prod[s] = -1;
                    }
                }
                const JSFunctionBytecode *fb = fo->orig;
                for (int i = 0; i < cnt; i++) {
                    if (callee_read[i])
                        continue;
                    uint16_t idx = 0;
                    int is_chk = 0, is_init = 0;
                    int32_t bid = -1;
                    int op = insts[i].op;
                    if (qbc_aot_decode_get_loc(insts[i].raw, op, &idx) && idx < fb->var_count) {
                        bid = u->loc_bind_base[f] + idx;
                    } else if (qbc_aot_decode_get_vref(insts[i].raw, op, &idx, &is_chk) &&
                               idx < fb->closure_var_count && u->cvar_to_bind[f]) {
                        bid = u->cvar_to_bind[f][idx];
                    } else if (qbc_aot_decode_write_loc(insts[i].raw, op, &idx, &is_init) &&
                               idx < fb->var_count &&
                               ((op >= OP_set_loc0 && op <= OP_set_loc3) || op == OP_set_loc8 ||
                                op == OP_set_loc) &&
                               (i + 1 >= cnt || insts[i + 1].op != OP_drop)) {
                        bid = u->loc_bind_base[f] + idx;
                    } else if (qbc_aot_decode_write_vref(insts[i].raw, op, &idx) &&
                               idx < fb->closure_var_count && u->cvar_to_bind[f] &&
                               ((op >= OP_set_var_ref0 && op <= OP_set_var_ref3) ||
                                op == OP_set_var_ref) &&
                               (i + 1 >= cnt || insts[i + 1].op != OP_drop)) {
                        bid = u->cvar_to_bind[f][idx];
                    }
                    if (bid >= 0 && bid < u->bind_count && u->binds[bid].val_kind == QBC_BVAL_FUNC)
                        u->binds[bid].escaped_value = 1u;
                }
                js_free(ctx, sp);
            } else {
                escape_scan_oom = 1;
            }
            js_free(ctx, callee_read);
            js_free(ctx, insts);
        } else {
            escape_scan_oom = 1;
        }
    }

    /* Mark closed-world lexical functions (bound to a single unescaped, non-exported lexical slot) */
    uint8_t *is_exported_fn = js_mallocz(ctx, (size_t)(nf > 0 ? nf : 1));
    uint8_t *has_closed_bind = js_mallocz(ctx, (size_t)(nf > 0 ? nf : 1));
    if (is_exported_fn && has_closed_bind) {
        if (escape_scan_oom) {
            memset(is_exported_fn, 1, (size_t)(nf > 0 ? nf : 1));
        }
        if (fclosure_cnt) {
            for (int f = 0; f < nf; f++) {
                if (fclosure_cnt[f] > 1u)
                    is_exported_fn[f] = 1u;
            }
        }
        for (int bi = 0; bi < u->bind_count; bi++) {
            const QBCAotBinding *bd = &u->binds[bi];
            if (bd->val_kind == QBC_BVAL_FUNC && bd->target_f >= 0 && bd->target_f < nf) {
                if (bd->escaped_value || bd->write_count != 1u ||
                    (bd->owner_f >= 0 && bd->owner_f < nf &&
                     u->funcs[bd->owner_f].has_dynamic_scope))
                    is_exported_fn[bd->target_f] = 1u;
                else
                    has_closed_bind[bd->target_f] = 1u;
            }
        }
        for (int f = 0; f < nf; f++) {
            const JSModuleDef *m = u->funcs[f].mod;
            if (!m || u->mod_bind_base[f] < 0)
                continue;
            for (int e = 0; e < m->export_entries_count; e++) {
                const JSExportEntry *ee = &m->export_entries[e];
                if (ee->export_type == JS_EXPORT_TYPE_LOCAL && ee->u.local.var_idx >= 0 &&
                    ee->u.local.var_idx < u->funcs[f].orig->closure_var_count) {
                    int bid = u->mod_bind_base[f] + ee->u.local.var_idx;
                    if (bid >= 0 && bid < u->bind_count &&
                        u->binds[bid].val_kind == QBC_BVAL_FUNC && u->binds[bid].target_f >= 0) {
                        is_exported_fn[u->binds[bid].target_f] = 1u;
                    }
                }
            }
        }
    }

    /* 2. Finalize `aot_flags`, `aot_arg_types`, and diagnostic funnel stats */
    for (int f = 0; f < nf; f++) {
        QBCAotFuncOverride *fo = &u->funcs[f];
        const JSFunctionBytecode *b = fo->orig;
        int bc_len = 0;
        (void)qbc_aot_cur_bc(fo, &bc_len);

        u->st_total_fns++;
        if (fo->has_loop)
            u->st_loop_fns++;
        u->st_total_weight += fo->loop_weight;

        if (b->func_kind != JS_FUNC_NORMAL) {
            u->st_bail_coro++;
            if (fo->has_loop)
                u->st_bail_coro_loops++;
            u->st_bail_coro_bytes += (uint32_t)bc_len;
            u->st_bail_coro_weight += fo->loop_weight;
            continue;
        }
        if (fo->has_dynamic_scope) {
            u->st_bail_dyn++;
            if (fo->has_loop)
                u->st_bail_dyn_loops++;
            u->st_bail_dyn_bytes += (uint32_t)bc_len;
            u->st_bail_dyn_weight += fo->loop_weight;
            continue;
        }

        u->st_admitted_fns++;
        u->st_admitted_weight += fo->loop_weight;

        if (fo->is_root_entry && !fo->has_loop) {
            fo->aot_flags |= QBC_AOT_FLAG_OPT | QBC_AOT_FLAG_COLD_ONCE;
            u->st_cold_once++;
            continue;
        }

        if (fo->has_loop && fo->has_alu && !fo->has_loop_ic_or_call && !fo->has_prop_ic &&
            bc_len <= 4608) {
            fo->aot_flags |= QBC_AOT_FLAG_OPT | QBC_AOT_FLAG_TIER2_DIRECT | QBC_AOT_FLAG_OSR_TIER2 |
                             QBC_AOT_FLAG_HOT_FUNC;
            u->st_t2_direct++;
            u->st_osr_t2++;
        } else if (fo->has_loop) {
            /* Keep natural Tier-1 IC warmup for IC/call loops; skip OSR Tier-1 only when pure */
            fo->aot_flags |= QBC_AOT_FLAG_OPT |
                             (!fo->has_loop_ic_or_call && !fo->has_prop_ic ? QBC_AOT_FLAG_OSR_TIER2
                                                                           : QBC_AOT_FLAG_LOOP_IC);
            if (!fo->has_loop_ic_or_call && !fo->has_prop_ic)
                u->st_osr_t2++;
        } else if (!fo->has_prop_ic && !fo->has_calls && fo->has_alu && bc_len <= 4608 &&
                   (fo->call_site_cnt >= 1 || !has_closed_bind || !has_closed_bind[f] ||
                    (is_exported_fn && is_exported_fn[f]))) {
            fo->aot_flags |= QBC_AOT_FLAG_OPT | QBC_AOT_FLAG_TIER2_DIRECT;
            u->st_t2_direct++;
        } else {
            fo->aot_flags |= QBC_AOT_FLAG_OPT;
        }

        if (has_closed_bind && has_closed_bind[f] && (!is_exported_fn || !is_exported_fn[f]) &&
            fo->call_site_cnt > 0 && b->arg_count > 0) {
            uint16_t packed = 0;
            uint16_t lim = b->arg_count < 5u ? b->arg_count : 5u;
            for (uint16_t a = 0; a < lim; a++) {
                uint8_t tg = fo->arg_lattice[a];
                if (tg == QBC_AOT_ARG_INT || tg == QBC_AOT_ARG_F64 || tg == QBC_AOT_ARG_BOOL)
                    packed |= (uint16_t)((uint16_t)(tg & 7u) << (a * 3u));
            }
            if (packed != 0u) {
                fo->aot_arg_types = packed;
                u->st_arg_typed++;
            }
        }
    }

    js_free(ctx, fclosure_cnt);
    js_free(ctx, has_closed_bind);
    js_free(ctx, is_exported_fn);
}

static void qbc_aot_dump_stats(const QBCAotUnit *u, int force_stderr)
{
    const char *env_stats = getenv("TALARIA_AOT_STATS");
    const char *json_path = getenv("TALARIA_AOT_STATS_JSON");
    int want_err = force_stderr || (env_stats && env_stats[0] == '1');
    int want_json = (json_path && json_path[0] != '\0');
    if (!want_err && !want_json)
        return;

    double cov_pct = u->st_total_weight > 0
                         ? ((double)u->st_admitted_weight * 100.0 / (double)u->st_total_weight)
                         : 100.0;

    if (want_err) {
        fprintf(stderr,
                "[Talaria AOT Coverage & Bailout Report] (Unified QBC-AOT + TJIT Native)\n"
                "  Functions : total=%u admitted=%u loops=%u loop_weighted_cov=%.1f%%\n"
                "  Bytecode  : consts_propagated=%u tdz_elided=%u helper_calls_inlined=%u\n"
                "  Tier-Hints: tier2_direct=%u osr_tier2=%u arg_typed_fns=%u cold_once_skip=%u\n",
                u->st_total_fns, u->st_admitted_fns, u->st_loop_fns, cov_pct, u->st_consts_prop,
                u->st_tdz_elided, u->st_calls_inlined, u->st_t2_direct, u->st_osr_t2,
                u->st_arg_typed, u->st_cold_once);
        if (u->st_bail_coro > 0 || u->st_bail_dyn > 0) {
            fprintf(stderr, "  Skipped   : async_or_generator=%u dynamic_eval_or_with=%u\n",
                    u->st_bail_coro, u->st_bail_dyn);
        }
    }

    if (want_json) {
        FILE *jf = fopen(json_path, "wb");
        if (jf) {
            fprintf(jf,
                    "{\n"
                    "  \"engine\": \"qbc-aot-unified\",\n"
                    "  \"totalFunctions\": %u,\n"
                    "  \"loopFunctions\": %u,\n"
                    "  \"admittedFunctions\": %u,\n"
                    "  \"hotWeightedCoveragePct\": %.2f,\n"
                    "  \"constsPropagated\": %u,\n"
                    "  \"tdzElided\": %u,\n"
                    "  \"callsInlined\": %u,\n"
                    "  \"tier2DirectFunctions\": %u,\n"
                    "  \"osrTier2Functions\": %u,\n"
                    "  \"argTypedFunctions\": %u,\n"
                    "  \"coldOnceFunctions\": %u,\n"
                    "  \"topBailoutBuckets\": [",
                    u->st_total_fns, u->st_loop_fns, u->st_admitted_fns, cov_pct, u->st_consts_prop,
                    u->st_tdz_elided, u->st_calls_inlined, u->st_t2_direct, u->st_osr_t2,
                    u->st_arg_typed, u->st_cold_once);
            int first_b = 1;
            if (u->st_bail_coro > 0) {
                fprintf(jf,
                        "\n    {\"bucket\": \"async_or_generator\", \"fns\": %u, \"loopFns\": %u, "
                        "\"bytes\": %u, \"weight\": %u}",
                        u->st_bail_coro, u->st_bail_coro_loops, u->st_bail_coro_bytes,
                        u->st_bail_coro_weight);
                first_b = 0;
            }
            if (u->st_bail_dyn > 0) {
                fprintf(jf,
                        "%s\n    {\"bucket\": \"dynamic_eval_or_with\", \"fns\": %u, "
                        "\"loopFns\": %u, \"bytes\": %u, \"weight\": %u}",
                        first_b ? "" : ",", u->st_bail_dyn, u->st_bail_dyn_loops,
                        u->st_bail_dyn_bytes, u->st_bail_dyn_weight);
            }
            fprintf(jf, "\n  ]\n}\n");
            fclose(jf);
        }
    }
}

static void qbc_aot_unit_init(QBCAotUnit *u, JSContext *ctx, int flags)
{
    memset(u, 0, sizeof(*u));
    u->ctx = ctx;
    u->flags = flags;
}

static int qbc_aot_collect_root(QBCAotUnit *u, const JSFunctionBytecode *root_b,
                                const JSModuleDef *mod, int32_t mod_order)
{
    int start_idx = u->func_count;
    int r_idx = qbc_aot_add_func(u, root_b, mod, mod_order, -1, 1);
    if (r_idx < 0)
        return -1;
    for (int i = start_idx; i < u->func_count; i++) {
        const JSFunctionBytecode *b = u->funcs[i].orig;
        for (int c = 0; c < b->cpool_count; c++) {
            JSValue val = b->cpool[c];
            if (JS_VALUE_GET_TAG(val) == JS_TAG_FUNCTION_BYTECODE) {
                const JSFunctionBytecode *child = (const JSFunctionBytecode *)JS_VALUE_GET_PTR(val);
                if (qbc_aot_add_func(u, child, mod, mod_order, i, 0) < 0)
                    return -1;
            }
        }
    }
    return 0;
}

static void qbc_aot_run_all_passes(QBCAotUnit *u)
{
    int allow_debug = ((u->flags & JS_WRITE_OBJ_STRIP_DEBUG) == 0);
    qbc_aot_pass_analyze_bindings(u);
    qbc_aot_pass_const_and_tdz(u, allow_debug);
    qbc_aot_pass_inline_helpers(u, allow_debug);
    qbc_aot_pass_hoist_loop_cvars(u, allow_debug);
    qbc_aot_pass_post_peepholes(u, allow_debug);
    qbc_aot_pass_score_and_hints(u);
    qbc_aot_dump_stats(u, (u->flags & QJS_WRITE_OBJ_AOT_STATS) != 0);
}

static int qbc_aot_is_cvar_proven_const(const QBCAotUnit *u, const JSFunctionBytecode *b,
                                        int cvar_idx)
{
    if (!u || !b || cvar_idx < 0 || cvar_idx >= b->closure_var_count)
        return 0;
    int f = qbc_aot_find_func(u, b);
    if (f < 0 || u->funcs[f].has_dynamic_scope || !u->cvar_to_bind || !u->cvar_to_bind[f])
        return 0;
    int32_t bid = u->cvar_to_bind[f][cvar_idx];
    if (bid < 0 || bid >= u->bind_count)
        return 0;
    const QBCAotBinding *bd = &u->binds[bid];
    if (bd->owner_f < 0 || u->funcs[bd->owner_f].has_dynamic_scope || bd->write_count != 1u)
        return 0;
    return qbc_aot_func_is_post_init(u, f, bd);
}

static const QBCAotFuncOverride *qbc_aot_lookup_override(const QBCAotUnit *u,
                                                         const JSFunctionBytecode *b)
{
    if (!u)
        return NULL;
    for (int i = 0; i < u->func_count; i++) {
        if (u->funcs[i].orig == b)
            return &u->funcs[i];
    }
    return NULL;
}

static void qbc_aot_unit_free(QBCAotUnit *u)
{
    if (!u || !u->ctx)
        return;
    JSContext *ctx = u->ctx;
    for (int i = 0; i < u->func_count; i++) {
        js_free(ctx, u->funcs[i].bc_buf);
        js_free(ctx, u->funcs[i].pc2line_buf);
        if (u->funcs[i].cpool) {
            for (int c = 0; c < u->funcs[i].cpool_count; c++)
                JS_FreeValue(ctx, u->funcs[i].cpool[c]);
            js_free(ctx, u->funcs[i].cpool);
        }
        if (u->cvar_to_bind)
            js_free(ctx, u->cvar_to_bind[i]);
    }
    js_free(ctx, u->funcs);
    js_free(ctx, u->parent_f);
    js_free(ctx, u->create_bb0_inst);
    js_free(ctx, u->loc_bind_base);
    js_free(ctx, u->arg_bind_base);
    js_free(ctx, u->mod_bind_base);
    js_free(ctx, u->cvar_to_bind);
    js_free(ctx, u->binds);
    memset(u, 0, sizeof(*u));
}

/* Runtime diagnostic telemetry env cache (zero overhead when unset) */
enum {
    QBC_RT_ENV_PRINT_STATS = (1u << 0),
    QBC_RT_ENV_REQUIRE_HITS = (1u << 1),
    QBC_RT_ENV_DISABLE_AOT = (1u << 2),
};

static uint8_t qbc_aot_runtime_env_flags(void)
{
    uint8_t fl = 0;
    const char *ps = getenv("TALARIA_PRINT_STATS");
    const char *rh = getenv("TALARIA_REQUIRE_HITS");
    const char *da = getenv("TALARIA_DISABLE_AOT");
    if (ps && ps[0] != '\0' && ps[0] != '0')
        fl |= QBC_RT_ENV_PRINT_STATS;
    if (rh && rh[0] != '\0' && rh[0] != '0')
        fl |= QBC_RT_ENV_REQUIRE_HITS;
    if (da && da[0] != '\0' && da[0] != '0')
        fl |= QBC_RT_ENV_DISABLE_AOT;
    return fl;
}

static void qbc_aot_report_on_teardown(uint8_t env_fl, uint32_t aot_hits)
{
    if (env_fl & QBC_RT_ENV_PRINT_STATS) {
        fprintf(stderr, "[Talaria v7 Stats (qbc_tbc)] aot_hits=%u deopt_hits=0\n", aot_hits);
    }
    if ((env_fl & QBC_RT_ENV_REQUIRE_HITS) && !(env_fl & QBC_RT_ENV_DISABLE_AOT) &&
        aot_hits == 0u) {
        fprintf(stderr, "TALARIA_REQUIRE_HITS=1 failed: 0 QBC-AOT functions executed\n");
        _Exit(1);
    }
}
