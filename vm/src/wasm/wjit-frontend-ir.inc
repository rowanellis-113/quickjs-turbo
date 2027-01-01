/* QuickJS-Turbo WASM-JIT Submodule: Bytecode Frontend & Register-IR Compiler */
static void qjs_wjit_flush_vstack_prefix(QJSWjitBuildCtx *cc, uint8_t limit, uint32_t pc_off);

static inline bool qjs_wjit_emit_inst(QJSWjitBuildCtx *cc, uint8_t op, uint8_t dst, uint8_t s1,
                                      uint8_t s2, uint32_t imm, uint32_t pc_off, uint8_t depth,
                                      uint8_t flags, uint16_t target_bb_plus1)
{
    if (depth > 0 && op != WJIT_OP_NOP && op != WJIT_OP_MOV && op != WJIT_OP_MOV_DUP &&
        op != WJIT_OP_FREE_REG && op != WJIT_OP_CONST_I32 && op != WJIT_OP_CONST_TAG &&
        op != WJIT_OP_CONST_CPOOL) {
        uint8_t lim = depth < cc->cur_sp ? depth : cc->cur_sp;
        qjs_wjit_flush_vstack_prefix(cc, lim, pc_off);
    }
    if (unlikely(cc->ir_count >= QJS_WJIT_MAX_IR)) {
        cc->overflow = true;
        return false;
    }
    uint16_t idx = cc->ir_count++;
    cc->ir[idx].op = op;
    cc->ir[idx].dst = dst;
    cc->ir[idx].s1 = s1;
    cc->ir[idx].s2 = s2;
    cc->ir[idx].imm = imm;
    cc->pc_map[idx] = QJS_WJIT_PCMAP_PACK(pc_off, depth, flags);
    cc->bb_jump_fix[idx] = target_bb_plus1;
    return true;
}

static uint16_t qjs_wjit_intern_imm64(QJSWjitBuildCtx *cc, uint64_t val)
{
    for (uint16_t i = 0; i < cc->imm64_count; i++) {
        if (cc->imm64_pool[i] == val)
            return i;
    }
    if (cc->imm64_count >= 256u) {
        cc->overflow = true;
        return 0;
    }
    uint16_t idx = cc->imm64_count++;
    cc->imm64_pool[idx] = val;
    return idx;
}

/* Materialize any deferred borrowed reference to `target_reg` currently sitting
 * on the symbolic stack BEFORE `target_reg` is mutated. */
static void qjs_wjit_spill_aliases(QJSWjitBuildCtx *cc, uint8_t target_reg, uint32_t pc_off)
{
    for (uint8_t k = 0; k < cc->cur_sp; k++) {
        if (cc->vstack[k].reg == target_reg) {
            uint8_t sreg = cc->stack_base + k;
            if (cc->vstack[k].is_borrowed) {
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, target_reg, 0, 0, pc_off, k, 0, 0);
            } else if (sreg != target_reg) {
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, target_reg, 0, 0, pc_off, k, 0, 0);
            }
            cc->vstack[k].reg = sreg;
            cc->vstack[k].is_borrowed = 0;
        }
    }
}

/* Canonicalize all live symbolic stack slots `0 .. cur_sp-1` into owned stack
 * registers `REG_STACK(0) .. REG_STACK(cur_sp-1)` (used before basic-block
 * exits, calls, and deopts). */
static void qjs_wjit_flush_vstack_prefix(QJSWjitBuildCtx *cc, uint8_t limit, uint32_t pc_off)
{
    for (uint8_t k = 0; k < limit; k++) {
        uint8_t sreg = cc->stack_base + k;
        uint8_t cur = cc->vstack[k].reg;
        if (cc->vstack[k].is_borrowed == 2u) {
            if (cur != sreg) {
                qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, sreg, 0, 0, JS_TAG_UNDEFINED, pc_off, 0,
                                   0, 0);
                cc->vstack[k].reg = sreg;
            }
        } else if (cc->vstack[k].is_borrowed) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, cur, 0, 0, pc_off, 0, 0, 0);
            cc->vstack[k].reg = sreg;
            cc->vstack[k].is_borrowed = 0;
        } else if (cur != sreg) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, cur, 0, 0, pc_off, 0, 0, 0);
            cc->vstack[k].reg = sreg;
        }
    }
}

static void qjs_wjit_flush_vstack(QJSWjitBuildCtx *cc, uint32_t pc_off)
{
    qjs_wjit_flush_vstack_prefix(cc, cc->cur_sp, pc_off);
}
#if 0
static void qjs_wjit_flush_vstack_dead(QJSWjitBuildCtx *cc, uint32_t pc_off)
{
    for (uint8_t k = 0; k < cc->cur_sp; k++) {
        uint8_t sreg = cc->stack_base + k;
        uint8_t cur = cc->vstack[k].reg;
        if (cc->vstack[k].is_borrowed) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, cur, 0, 0, pc_off, k, 0, 0);
            cc->vstack[k].reg = sreg;
            cc->vstack[k].is_borrowed = 0;
        } else if (cur != sreg) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, cur, 0, 0, pc_off, k, 0, 0);
            cc->vstack[k].reg = sreg;
        }
    }
}
#endif

static inline uint8_t qjs_wjit_pop_owned(QJSWjitBuildCtx *cc, uint32_t pc_off)
{
    uint8_t k = --cc->cur_sp;
    uint8_t r = cc->vstack[k].reg;
    if (cc->vstack[k].is_borrowed) {
        uint8_t sreg = cc->stack_base + k;
        qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, r, 0, 0, pc_off, k, 0, 0);
        return sreg;
    }
    return r;
}

static inline uint8_t qjs_wjit_pop_borrow_ok(QJSWjitBuildCtx *cc, uint8_t *out_flag)
{
    uint8_t k = --cc->cur_sp;
    uint8_t r = cc->vstack[k].reg;
    if (cc->vstack[k].is_borrowed) {
        *out_flag = 1u;
        return (uint8_t)(r | QJS_WJIT_REG_BORROW);
    }
    *out_flag = 0u;
    return r;
}

static inline void qjs_wjit_push_owned(QJSWjitBuildCtx *cc, uint8_t reg)
{
    uint8_t k = cc->cur_sp++;
    cc->vstack[k].reg = reg;
    cc->vstack[k].is_borrowed = 0;
}

static inline void qjs_wjit_push_borrowed(QJSWjitBuildCtx *cc, uint8_t loc_or_arg_reg)
{
    uint8_t k = cc->cur_sp++;
    cc->vstack[k].reg = loc_or_arg_reg;
    cc->vstack[k].is_borrowed = 1;
}

/* Decode branch target byte offset if `op` at `pos` is a jump/conditional branch. */
static inline bool qjs_wjit_branch_target(const uint8_t *bc, uint32_t pos, uint32_t len,
                                          int32_t *out_tgt, bool *out_uncond)
{
    uint8_t op = bc[pos];
    *out_uncond = false;
    switch (op) {
    case OP_goto8:
        *out_uncond = true;
        /* fall through */
    case OP_if_false8:
    case OP_if_true8:
        *out_tgt = (int32_t)(pos + 1) + (int32_t)(int8_t)bc[pos + 1];
        return (*out_tgt >= 0 && (uint32_t)*out_tgt < len);
    case OP_goto16:
        *out_uncond = true;
        *out_tgt = (int32_t)(pos + 1) + (int32_t)(int16_t)get_u16(bc + pos + 1);
        return (*out_tgt >= 0 && (uint32_t)*out_tgt < len);
    case OP_goto:
        *out_uncond = true;
        /* fall through */
    case OP_if_false:
    case OP_if_true:
        *out_tgt = (int32_t)(pos + 1) + (int32_t)get_u32(bc + pos + 1);
        return (*out_tgt >= 0 && (uint32_t)*out_tgt < len);
    default:
        return false;
    }
}

static bool qjs_wjit_is_declined_op(const uint8_t *bc, uint32_t pos)
{
    switch (bc[pos]) {
    case OP_invalid:
    case OP_eval:
    case OP_apply_eval:
    case OP_catch:
    case OP_gosub:
    case OP_ret:
    case OP_nip_catch:
    case OP_with_get_var:
    case OP_with_put_var:
    case OP_with_delete_var:
    case OP_with_make_ref:
    case OP_with_get_ref:
    case OP_with_get_ref_undef:
    case OP_make_loc_ref:
    case OP_make_arg_ref:
    case OP_make_var_ref_ref:
    case OP_make_var_ref:
    case OP_for_await_of_start:
    case OP_initial_yield:
    case OP_yield:
    case OP_yield_star:
    case OP_async_yield_star:
    case OP_await:
    case OP_return_async:
    case OP_using_dispose_init:
    case OP_using_dispose:
    case OP_using_dispose_async:
    case OP_using_dispose_merge:
    case OP_using_dispose_end:
    case OP_using_check:
        return true;
    default:
        return false;
    }
}

static bool qjs_wjit_is_pure_ea_index_op(uint8_t op)
{
    if (op >= OP_push_minus1 && op <= OP_push_7)
        return true;
    if ((op >= OP_get_loc0 && op <= OP_get_loc3) || op == OP_get_loc8 || op == OP_get_loc ||
        (op >= OP_put_loc0 && op <= OP_put_loc3) || op == OP_put_loc8 || op == OP_put_loc ||
        (op >= OP_set_loc0 && op <= OP_set_loc3) || op == OP_set_loc8 || op == OP_set_loc ||
        (op >= OP_get_arg0 && op <= OP_get_arg3) || op == OP_get_arg || op == OP_get_loc_check ||
        op == OP_inc_loc || op == OP_dec_loc || op == OP_add_loc)
        return true;
    switch (op) {
    case OP_undefined:
    case OP_null:
    case OP_push_false:
    case OP_push_true:
    case OP_push_i8:
    case OP_push_i16:
    case OP_push_i32:
    case OP_push_const8:
    case OP_push_const:
    case OP_plus:
    case OP_neg:
    case OP_inc:
    case OP_dec:
    case OP_post_inc:
    case OP_post_dec:
    case OP_not:
    case OP_add:
    case OP_sub:
    case OP_mul:
    case OP_div:
    case OP_mod:
    case OP_shl:
    case OP_sar:
    case OP_shr:
    case OP_and:
    case OP_or:
    case OP_xor:
    case OP_get_length:
    case OP_get_field:
    case OP_get_array_el:
    case OP_dup:
    case OP_drop:
    case OP_swap:
        return true;
    default:
        return false;
    }
}

/* Detect non-escaping read-only `arguments` (both strict and mapped) that only flows into
 * `arguments.length` and `arguments[idx]` within the same basic block. */
static void qjs_wjit_check_elide_args(QJSWjitBuildCtx *cc)
{
#ifndef QJS_PROPERTY_IC
    (void)cc;
    return;
#else
    JSFunctionBytecode *b = cc->b;
    const uint8_t *bc = cc->bc;
    uint32_t bc_len = cc->bc_len;
    if (!qjs_wjit_object_proto_has_no_user_accessors(b->realm))
        return;
    if (cc->bb_count == 0)
        return;

    /* Scan BB 0 prologue for optional leading OP_set_loc_uninitialized followed by
     * OP_special_object(ARGUMENTS | MAPPED_ARGUMENTS) + OP_put_loc*. */
    uint32_t bb0_end = cc->bbs[0].bc_end;
    uint32_t rstart = 0;
    uint32_t uninit_mask = 0;
    bool uninit_hi = false;
    while (rstart < bb0_end) {
        if (rstart > 0 && cc->is_leader[rstart])
            return;
        uint8_t op0 = bc[rstart];
        if (op0 == OP_set_loc_uninitialized && rstart + 3u <= bb0_end) {
            uint16_t uloc = get_u16(bc + rstart + 1);
            if (uloc < 32u)
                uninit_mask |= (1u << uloc);
            else
                uninit_hi = true;
            rstart += 3u;
            continue;
        }
        if (op0 == OP_push_this && rstart + 2u <= bb0_end && !cc->is_leader[rstart + 1u]) {
            uint8_t pl_op = bc[rstart + 1u];
            if (pl_op >= OP_put_loc0 && pl_op <= OP_put_loc3) {
                uninit_mask |= (1u << (uint32_t)(pl_op - OP_put_loc0));
                rstart += 2u;
                continue;
            }
            if (pl_op == OP_put_loc8 && rstart + 3u <= bb0_end) {
                uint32_t uloc = bc[rstart + 2u];
                if (uloc < 32u)
                    uninit_mask |= (1u << uloc);
                else
                    uninit_hi = true;
                rstart += 3u;
                continue;
            }
            if (pl_op == OP_put_loc && rstart + 4u <= bb0_end) {
                uint32_t uloc = get_u16(bc + rstart + 2u);
                if (uloc < 32u)
                    uninit_mask |= (1u << uloc);
                else
                    uninit_hi = true;
                rstart += 4u;
                continue;
            }
        }
        break;
    }
    if (rstart + 3u > bb0_end || bc[rstart] != OP_special_object || cc->is_leader[rstart + 2u])
        return;
    uint8_t sarg = bc[rstart + 1u];
    if (sarg != OP_SPECIAL_OBJECT_ARGUMENTS && sarg != OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
        return;
    bool is_mapped = (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS);
    uint8_t pop0 = bc[rstart + 2u];
    int32_t aloc = -1;
    uint32_t put_end = 0;
    if (pop0 >= OP_put_loc0 && pop0 <= OP_put_loc3) {
        aloc = (int32_t)(pop0 - OP_put_loc0);
        put_end = rstart + 3u;
    } else if (pop0 == OP_put_loc8 && rstart + 4u <= bb0_end) {
        aloc = (int32_t)bc[rstart + 3u];
        put_end = rstart + 4u;
    } else if (pop0 == OP_put_loc && rstart + 5u <= bb0_end) {
        aloc = (int32_t)get_u16(bc + rstart + 3u);
        put_end = rstart + 5u;
    }
    if (aloc < 0 || aloc >= (int32_t)cc->var_count)
        return;
    if (uninit_hi || (aloc < 32 && (uninit_mask & (1u << (uint32_t)aloc))))
        return;
    if (b->vardefs && b->vardefs[b->arg_count + aloc].is_captured)
        return;
    for (uint32_t kb = rstart + 1u; kb < put_end; kb++) {
        if (cc->is_leader[kb])
            return;
    }

    /* Global disqualifier scan across all bytecode. */
    uint32_t args_special_cnt = 0;
    for (uint32_t pos = 0; pos < bc_len;) {
        uint8_t op = bc[pos];
        uint8_t sz = qjs_wjit_bc_size[op];
        if (op == OP_fclosure || op == OP_fclosure8 || op == OP_eval || op == OP_apply_eval ||
            op == OP_rest || op == OP_catch || op == OP_gosub || op == OP_define_class ||
            op == OP_define_class_computed)
            return;
        if (op == OP_special_object) {
            uint8_t sk = bc[pos + 1u];
            if (sk == OP_SPECIAL_OBJECT_ARGUMENTS || sk == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) {
                args_special_cnt++;
                if (args_special_cnt > 1u || pos != rstart)
                    return;
            }
        }
        if (is_mapped && ((op >= OP_put_arg0 && op <= OP_put_arg3) || op == OP_put_arg ||
                          (op >= OP_set_arg0 && op <= OP_set_arg3) || op == OP_set_arg))
            return;
        if (op == OP_get_loc0_loc1 && aloc <= 1)
            return;
        if (pos != rstart + 2u) {
            int32_t wloc = -1;
            if (op >= OP_put_loc0 && op <= OP_put_loc3)
                wloc = op - OP_put_loc0;
            else if (op == OP_put_loc8 || op == OP_set_loc8 || op == OP_inc_loc ||
                     op == OP_dec_loc || op == OP_add_loc)
                wloc = bc[pos + 1u];
            else if (op >= OP_set_loc0 && op <= OP_set_loc3)
                wloc = op - OP_set_loc0;
            else if (op == OP_put_loc || op == OP_set_loc || op == OP_set_loc_uninitialized ||
                     op == OP_close_loc || op == OP_get_loc_check || op == OP_put_loc_check ||
                     op == OP_put_loc_check_init)
                wloc = get_u16(bc + pos + 1u);
            if (wloc == aloc)
                return;
        }
        pos += sz;
    }

    /* Per-BB abstract stack verification: `arguments` local may ONLY flow into
     * `OP_get_length`, `OP_get_field(length)`, or receiver of `OP_get_array_el`
     * within the same basic block, without crossing any deopt/call/debugger op. */
    uint8_t is_ea[QJS_WJIT_MAX_REGS];
    for (uint16_t bi = 0; bi < cc->bb_count; bi++) {
        uint32_t start = cc->bbs[bi].bc_start;
        uint32_t end = cc->bbs[bi].bc_end;
        if (cc->pc_depth[start] < 0)
            continue;
        int32_t sp = cc->bbs[bi].entry_depth;
        if (sp < 0 || sp >= QJS_WJIT_MAX_REGS)
            return;
        memset(is_ea, 0, (size_t)sp);
        uint32_t ea_live = 0;
        for (uint32_t pos = start; pos < end;) {
            if (pos == rstart) {
                pos = put_end;
                continue;
            }
            uint8_t op = bc[pos];
            uint8_t sz = qjs_wjit_bc_size[op];
            int32_t rloc = -1;
            if (op >= OP_get_loc0 && op <= OP_get_loc3)
                rloc = op - OP_get_loc0;
            else if (op == OP_get_loc8)
                rloc = bc[pos + 1u];
            else if (op == OP_get_loc)
                rloc = get_u16(bc + pos + 1u);
            if (rloc == aloc) {
                if (pos < put_end || sp >= QJS_WJIT_MAX_REGS)
                    return;
                is_ea[sp++] = 1u;
                ea_live++;
                pos += sz;
                continue;
            }
            if (op == OP_get_length ||
                (op == OP_get_field && get_u32(bc + pos + 1u) == JS_ATOM_length)) {
                if (sp < 1)
                    return;
                if (is_ea[sp - 1]) {
                    is_ea[sp - 1] = 0u;
                    ea_live--;
                }
                pos += sz;
                continue;
            }
            if (op == OP_get_array_el) {
                if (sp < 2 || is_ea[sp - 1])
                    return;
                if (is_ea[sp - 2]) {
                    is_ea[sp - 2] = 0u;
                    ea_live--;
                }
                sp--;
                pos += sz;
                continue;
            }
            if (ea_live > 0u && !qjs_wjit_is_pure_ea_index_op(op))
                return;
            int32_t np = qjs_wjit_bc_npop[op];
            int32_t nps = qjs_wjit_bc_npush[op];
            uint8_t fmt = qjs_wjit_bc_fmt[op];
            if (fmt == WJIT_FMT_NPOP)
                np += (int32_t)get_u16(bc + pos + 1u);
            else if (fmt == WJIT_FMT_NPOP_U16)
                np += (int32_t)get_u16(bc + pos + 1u);
            else if (fmt == WJIT_FMT_NPOPX)
                np += (int32_t)(op - OP_call0);
            if (sp < np)
                return;
            for (int32_t k = sp - np; k < sp; k++) {
                if (is_ea[k])
                    return;
            }
            sp = sp - np + nps;
            if (sp < 0 || sp > QJS_WJIT_MAX_REGS)
                return;
            for (int32_t k = sp - nps; k < sp; k++)
                is_ea[k] = 0u;
            pos += sz;
        }
        if (ea_live != 0u)
            return;
    }

    cc->elide_args_loc = (int16_t)aloc;
    cc->elide_args_start = (uint16_t)rstart;
    cc->elide_args_end = (uint16_t)put_end;
    cc->elide_args_mapped = is_mapped ? 1u : 0u;
#endif
}

/* Peek if bytecode at `next_pos` (within the same basic block `[pos..bb_end)`)
 * is a simple `put_loc*` (or `put_arg*`) so we can write directly to the local
 * register instead of writing to a stack temp and immediately moving! */
static bool qjs_wjit_try_fuse_put_loc(const QJSWjitBuildCtx *cc, uint32_t next_pos, uint32_t bb_end,
                                      uint8_t *out_reg, uint32_t *out_len)
{
    if (next_pos >= bb_end || cc->has_var_refs)
        return false;
    /* Only fuse when target local is not aliased on active vstack below current op! */
    uint8_t op = cc->bc[next_pos];
    uint8_t reg = 0xffu;
    uint32_t nlen = 0;
    if (op >= OP_put_loc0 && op <= OP_put_loc3) {
        uint16_t idx = (uint16_t)(op - OP_put_loc0);
        if (idx >= cc->var_count)
            return false;
        reg = cc->arg_count + (uint8_t)idx;
        nlen = 1;
    } else if (op == OP_put_loc8) {
        if (next_pos + 2u > bb_end)
            return false;
        uint16_t idx = cc->bc[next_pos + 1];
        if (idx >= cc->var_count)
            return false;
        reg = cc->arg_count + (uint8_t)idx;
        nlen = 2;
    } else if (op == OP_put_loc) {
        if (next_pos + 3u > bb_end)
            return false;
        uint16_t idx = get_u16(cc->bc + next_pos + 1);
        if (idx >= cc->var_count)
            return false;
        reg = cc->arg_count + (uint8_t)idx;
        nlen = 3;
    } else if (op >= OP_put_arg0 && op <= OP_put_arg3) {
        uint16_t idx = (uint16_t)(op - OP_put_arg0);
        if (idx >= cc->arg_count)
            return false;
        reg = (uint8_t)idx;
        nlen = 1;
    } else if (op == OP_put_arg) {
        if (next_pos + 3u > bb_end)
            return false;
        uint16_t idx = get_u16(cc->bc + next_pos + 1);
        if (idx >= cc->arg_count)
            return false;
        reg = (uint8_t)idx;
        nlen = 3;
    } else {
        return false;
    }
    for (uint8_t k = 0; k < cc->cur_sp; k++) {
        if (cc->vstack[k].reg == reg)
            return false;
    }
    *out_reg = reg;
    *out_len = nlen;
    return true;
}

static QJSWjitFunc *qjs_wjit_compile_ir(JSRuntime *rt, JSFunctionBytecode *b)
{
    if (b->func_kind != JS_FUNC_NORMAL || !b->byte_code_buf || b->byte_code_len <= 0 ||
        (uint32_t)b->byte_code_len > QJS_WJIT_MAX_BC_LEN)
        return NULL;
    uint32_t total_regs =
        (uint32_t)b->arg_count + (uint32_t)b->var_count + (uint32_t)b->stack_size + 1u;
    if (total_regs > QJS_WJIT_MAX_REGS)
        return NULL;

    /* Allocate temporary build context on heap (never bloats Wasm linear stack). */
    QJSWjitBuildCtx *cc = (QJSWjitBuildCtx *)calloc(1, sizeof(*cc));
    if (!cc)
        return NULL;
    cc->b = b;
    cc->bc = b->byte_code_buf;
    cc->bc_len = (uint32_t)b->byte_code_len;
    cc->arg_count = (uint8_t)b->arg_count;
    cc->var_count = (uint8_t)b->var_count;
    cc->stack_base = (uint8_t)(b->arg_count + b->var_count);
    cc->total_regs = (uint8_t)total_regs;
    cc->has_var_refs = (b->var_ref_count != 0) ? 1u : 0u;
    cc->elide_args_loc = -1;
    cc->elide_args_start = 0;
    cc->elide_args_end = 0;
    cc->elide_args_mapped = 0;

    for (uint32_t i = 0; i <= cc->bc_len; i++) {
        cc->pc_to_bb[i] = -1;
        cc->pc_depth[i] = -1;
    }

    /* Step 1: Linear scan to validate opcodes & mark basic block leaders. */
    uint8_t *is_leader = cc->is_leader;
    uint8_t *is_insn_start = cc->is_insn_start;
    is_leader[0] = 1;

    uint32_t backedges = 0;
    uint32_t heavy_ops = 0;
    uint32_t insn_count = 0;
    bool has_mapped_args = false;
    for (uint32_t pos = 0; pos < cc->bc_len;) {
        is_insn_start[pos] = 1;
        insn_count++;
        uint8_t op = cc->bc[pos];
        uint8_t sz = qjs_wjit_bc_size[op];
        if (sz == 0 || pos + sz > cc->bc_len || qjs_wjit_is_declined_op(cc->bc, pos)) {
            free(cc);
            return NULL;
        }
        if (op == OP_special_object && cc->bc[pos + 1] == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
            has_mapped_args = true;
        if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_call_method ||
            op == OP_call_constructor || op == OP_apply || op == OP_object || op == OP_array_from ||
            op == OP_fclosure8 || op == OP_fclosure) {
            heavy_ops++;
        }
        int32_t tgt = 0;
        bool uncond = false;
        if (qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &tgt, &uncond)) {
            if (tgt <= (int32_t)pos)
                backedges++;
            is_leader[tgt] = 1;
            if (pos + sz < cc->bc_len)
                is_leader[pos + sz] = 1;
        } else if (op == OP_return || op == OP_return_undef || op == OP_throw ||
                   op == OP_throw_error || op == OP_tail_call || op == OP_tail_call_method) {
            if (pos + sz < cc->bc_len)
                is_leader[pos + sz] = 1;
        }
        pos += sz;
    }

    /* Build sorted basic block table and verify all leaders land on valid instructions. */
    uint16_t bb_n = 0;
    for (uint32_t pos = 0; pos < cc->bc_len; pos++) {
        if (!is_leader[pos])
            continue;
        if (!is_insn_start[pos] || bb_n >= QJS_WJIT_MAX_BLOCKS) {
            free(cc);
            return NULL;
        }
        cc->pc_to_bb[pos] = (int16_t)bb_n;
        if (bb_n > 0)
            cc->bbs[bb_n - 1].bc_end = (uint16_t)pos;
        cc->bbs[bb_n].bc_start = (uint16_t)pos;
        cc->bbs[bb_n].loop_end_bb = -1;
        cc->bbs[bb_n].is_fwd_target = 0;
        bb_n++;
    }
    if (bb_n == 0) {
        free(cc);
        return NULL;
    }
    cc->bbs[bb_n - 1].bc_end = (uint16_t)cc->bc_len;
    cc->bb_count = bb_n;

    /* Step 2: Worklist abstract stack-depth verifier & CFG edge analysis. */
    uint16_t work[QJS_WJIT_MAX_BLOCKS];
    uint16_t whead = 0, wtail = 0;
    cc->pc_depth[0] = 0;
    cc->bbs[0].entry_depth = 0;
    work[wtail++] = 0;

    while (whead < wtail) {
        uint16_t bi = work[whead++];
        uint32_t pos = cc->bbs[bi].bc_start;
        uint32_t end = cc->bbs[bi].bc_end;
        int32_t depth = cc->bbs[bi].entry_depth;
        bool term = false;

        while (pos < end) {
            cc->pc_depth[pos] = (int16_t)depth;
            uint8_t op = cc->bc[pos];
            uint8_t sz = qjs_wjit_bc_size[op];
            int32_t npop = qjs_wjit_bc_npop[op];
            int32_t npush = qjs_wjit_bc_npush[op];
            uint8_t fmt = qjs_wjit_bc_fmt[op];
            if (fmt == WJIT_FMT_NPOP)
                npop += get_u16(cc->bc + pos + 1);
            else if (fmt == WJIT_FMT_NPOPX)
                npop += (int32_t)(op - OP_call0);

            if (depth < npop || depth - npop + npush > (int32_t)b->stack_size) {
                free(cc);
                return NULL;
            }
            depth = depth - npop + npush;

            int32_t tgt = 0;
            bool uncond = false;
            if (qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &tgt, &uncond)) {
                int16_t tbb = cc->pc_to_bb[tgt];
                if (tbb < 0) {
                    free(cc);
                    return NULL;
                }
                if ((uint16_t)tbb <= bi) {
                    if (cc->bbs[tbb].loop_end_bb < (int16_t)bi)
                        cc->bbs[tbb].loop_end_bb = (int16_t)bi;
                } else {
                    cc->bbs[tbb].is_fwd_target = 1;
                }
                if (cc->pc_depth[tgt] < 0) {
                    cc->pc_depth[tgt] = (int16_t)depth;
                    cc->bbs[tbb].entry_depth = (uint8_t)depth;
                    work[wtail++] = (uint16_t)tbb;
                } else if (cc->pc_depth[tgt] != depth) {
                    free(cc);
                    return NULL;
                }
                if (uncond)
                    term = true;
            } else if (op == OP_return || op == OP_return_undef || op == OP_throw ||
                       op == OP_throw_error || op == OP_tail_call || op == OP_tail_call_method) {
                term = true;
            }
            pos += sz;
        }
        if (!term) {
            if (bi + 1 >= bb_n) {
                free(cc);
                return NULL;
            }
            uint32_t nstart = cc->bbs[bi + 1].bc_start;
            if (cc->pc_depth[nstart] < 0) {
                cc->pc_depth[nstart] = (int16_t)depth;
                cc->bbs[bi + 1].entry_depth = (uint8_t)depth;
                work[wtail++] = bi + 1;
            } else if (cc->pc_depth[nstart] != depth) {
                free(cc);
                return NULL;
            }
        }
    }

    /* Step 2.5: Detect zero-allocation read-only `arguments` scalar replacement & profitability. */
    qjs_wjit_check_elide_args(cc);
    if (has_mapped_args && cc->elide_args_loc < 0) {
        free(cc);
        return NULL;
    }

    /* Layer-aware profitability gate:
     * `qjs_wasm_hot_loop` runs call- and allocation-heavy OOP graphs stacklessly with zero Wasm
     * `call`/`call_indirect` transitions. Promote compute/IC/array loop kernels (`backedges > 0`
     * with zero helper-yielding `heavy_ops`, or in Layer 2 high compute-to-call ratio >= 32:1),
     * OR functions where `elide_args` eliminates per-call `arguments` object allocation,
     * while `QJS_WASM_JIT_ALL=1` forces 100% compilation for differential stress verification. */
    bool force_all = qjs_wjit_is_force_all();
    if (!force_all) {
        bool has_l2 = (qjs_wjit_host_compile_cb > 0 && qjs_wjit_mode_rt(rt) == 1);
        bool profitable = false;
        if (cc->elide_args_loc >= 0 && insn_count <= 512u) {
            profitable = true;
        } else if (backedges > 0u) {
            profitable =
                (heavy_ops == 0u) || (has_l2 && backedges >= 2u && insn_count >= heavy_ops * 32u);
        } else if (has_l2 && heavy_ops == 0u && insn_count >= 96u && insn_count <= 220u) {
            profitable = true;
        }
        if (!profitable) {
            free(cc);
            return NULL;
        }
    }

    /* Step 3: Verify structured loop-tree nesting property for Layer 2 zero-br_table codegen.
     * Note: expand outer loop ranges iteratively if an inner branch jumps past outer latch
     * and loops back, then verify single-entry & proper nesting. */
    bool structured_ok = true;
    for (uint16_t h1 = 0; h1 < bb_n && structured_ok; h1++) {
        int16_t l1 = cc->bbs[h1].loop_end_bb;
        if (l1 < 0)
            continue;
        for (uint16_t h2 = h1 + 1; h2 < bb_n; h2++) {
            int16_t l2 = cc->bbs[h2].loop_end_bb;
            if (l2 < 0)
                continue;
            if ((int16_t)h2 <= l1 && l2 > l1) {
                structured_ok = false;
                break;
            }
        }
    }
    if (structured_ok) {
        for (uint16_t bi = 0; bi < bb_n && structured_ok; bi++) {
            if (cc->pc_depth[cc->bbs[bi].bc_start] < 0)
                continue;
            uint32_t pos = cc->bbs[bi].bc_start;
            uint32_t end = cc->bbs[bi].bc_end;
            while (pos < end) {
                uint8_t op = cc->bc[pos];
                uint8_t sz = qjs_wjit_bc_size[op];
                int32_t tgt = 0;
                bool uncond = false;
                if (qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &tgt, &uncond)) {
                    uint16_t tbb = (uint16_t)cc->pc_to_bb[tgt];
                    for (uint16_t h = 0; h < bb_n; h++) {
                        int16_t l = cc->bbs[h].loop_end_bb;
                        if (l >= 0 && tbb > h && (int16_t)tbb <= l && (bi < h || (int16_t)bi > l)) {
                            structured_ok = false;
                            break;
                        }
                    }
                }
                pos += sz;
            }
            /* Also check fallthrough into interior of a loop (impossible unless dead header, check anyway) */
            if (bi + 1 < bb_n) {
                for (uint16_t h = 0; h < bb_n; h++) {
                    int16_t l = cc->bbs[h].loop_end_bb;
                    if (l >= 0 && (bi + 1) > h && (int16_t)(bi + 1) <= l &&
                        (bi < h || (int16_t)bi > l)) {
                        structured_ok = false;
                        break;
                    }
                }
            }
        }
    }

    /* Step 4: Translate each Basic Block into 64-bit 3-address Register-IR. */
    for (uint16_t bi = 0; bi < bb_n && !cc->overflow; bi++) {
        uint32_t start = cc->bbs[bi].bc_start;
        uint32_t end = cc->bbs[bi].bc_end;
        cc->bbs[bi].ir_start = cc->ir_count;
        if (cc->pc_depth[start] < 0) {
            /* Unreachable bytecode block -> emit single DEOPT guard */
            qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, start, start, 0, 0, 0);
            cc->bbs[bi].ir_end = cc->ir_count;
            continue;
        }
        uint8_t ed = cc->bbs[bi].entry_depth;
        cc->cur_sp = ed;
        for (uint8_t k = 0; k < ed; k++) {
            cc->vstack[k].reg = cc->stack_base + k;
            cc->vstack[k].is_borrowed = 0;
        }
        if (cc->bbs[bi].loop_end_bb >= 0 || !structured_ok)
            qjs_wjit_emit_inst(cc, WJIT_OP_NOP, 0, 0, 0, 0, start, ed, 0, 0);

        uint32_t pos = start;
        bool bb_terminated = false;
        while (pos < end && !cc->overflow) {
            if (cc->elide_args_loc >= 0 && pos == cc->elide_args_start) {
                pos = cc->elide_args_end;
                continue;
            }
            uint8_t op = cc->bc[pos];
            uint32_t sz = qjs_wjit_bc_size[op];

            switch (op) {
            case OP_nop:
#ifdef QJS_DEBUGGER
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_DEBUGGER, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
#endif
                pos += sz;
                break;

            /* Constants */
            case OP_undefined:
            case OP_null:
            case OP_push_false:
            case OP_push_true: {
                int32_t tag = (op == OP_undefined) ? JS_TAG_UNDEFINED
                              : (op == OP_null)    ? JS_TAG_NULL
                                                   : JS_TAG_BOOL;
                uint8_t bval = (op == OP_push_true) ? 1u : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint8_t ov = 0;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    ov = QJS_WJIT_REG_OVERWR;
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, (uint8_t)(dreg | ov), 0, bval,
                                       (uint32_t)tag, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, dreg, 0, bval, (uint32_t)tag, pos,
                                       cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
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
            case OP_push_i32: {
                int32_t iv = (op <= OP_push_7 && op >= OP_push_minus1)
                                 ? ((int32_t)op - (int32_t)OP_push_0)
                             : (op == OP_push_i8)  ? (int32_t)(int8_t)cc->bc[pos + 1]
                             : (op == OP_push_i16) ? (int32_t)(int16_t)get_u16(cc->bc + pos + 1)
                                                   : (int32_t)get_u32(cc->bc + pos + 1);
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_I32, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR),
                                       0, 0, (uint32_t)iv, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_I32, dreg, 0, 0, (uint32_t)iv, pos,
                                       cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
            case OP_push_const8:
            case OP_push_const: {
                uint32_t cidx =
                    (op == OP_push_const8) ? cc->bc[pos + 1] : get_u32(cc->bc + pos + 1);
                if (cidx >= (uint32_t)b->cpool_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                JSValue cv = b->cpool[cidx];
                if (!qjs_wasm_has_rc(cv) && qjs_wasm_is_int(cv)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_I32, dreg, 0, 0, (uint32_t)(int32_t)cv,
                                       pos, cc->cur_sp, 0, 0);
                } else if (!qjs_wasm_has_rc(cv)) {
                    /* Fold non-RC float64/primitive cpool constant into imm64_pool! */
                    uint16_t pidx = qjs_wjit_intern_imm64(cc, (uint64_t)cv);
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_CPOOL, dreg, 1u /* is_imm64 */, 0, pidx,
                                       pos, cc->cur_sp, 0, 0);
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_CPOOL, dreg, 0, 0, cidx, pos, cc->cur_sp,
                                       0, 0);
                }
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_push_this: {
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_PUSH_THIS, dreg, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Locals & Arguments */
            case OP_get_loc0_loc1: {
                if (cc->var_count < 2) {
                    free(cc);
                    return NULL;
                }
                uint8_t r0 = cc->arg_count + 0;
                uint8_t r1 = cc->arg_count + 1;
                if (!cc->has_var_refs) {
                    qjs_wjit_push_borrowed(cc, r0);
                    qjs_wjit_push_borrowed(cc, r1);
                } else {
                    uint8_t d0 = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d0, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, d0);
                    uint8_t d1 = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d1, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, d1);
                }
                pos += sz;
                break;
            }
            case OP_get_loc0:
            case OP_get_loc1:
            case OP_get_loc2:
            case OP_get_loc3:
            case OP_get_loc8:
            case OP_get_loc: {
                uint16_t idx = (op >= OP_get_loc0 && op <= OP_get_loc3) ? (op - OP_get_loc0)
                               : (op == OP_get_loc8)                    ? cc->bc[pos + 1]
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                if (cc->elide_args_loc >= 0 && (int32_t)idx == cc->elide_args_loc) {
                    uint8_t k = cc->cur_sp++;
                    cc->vstack[k].reg = lreg;
                    cc->vstack[k].is_borrowed = 2u;
                } else if (!cc->has_var_refs) {
                    qjs_wjit_push_borrowed(cc, lreg);
                } else {
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, dreg, lreg, 0, 0, pos, cc->cur_sp, 0,
                                       0);
                    qjs_wjit_push_owned(cc, dreg);
                }
                pos += sz;
                break;
            }
            case OP_put_loc0:
            case OP_put_loc1:
            case OP_put_loc2:
            case OP_put_loc3:
            case OP_put_loc8:
            case OP_put_loc: {
                uint16_t idx = (op >= OP_put_loc0 && op <= OP_put_loc3) ? (op - OP_put_loc0)
                               : (op == OP_put_loc8)                    ? cc->bc[pos + 1]
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                /* If top of stack is a borrowed ref to the exact same local, `x = x` is a no-op! */
                if (cc->vstack[cc->cur_sp - 1].is_borrowed &&
                    cc->vstack[cc->cur_sp - 1].reg == lreg) {
                    cc->cur_sp--;
                    pos += sz;
                    break;
                }
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), vreg, 0,
                                   0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_set_loc0:
            case OP_set_loc1:
            case OP_set_loc2:
            case OP_set_loc3:
            case OP_set_loc8:
            case OP_set_loc: {
                uint16_t idx = (op >= OP_set_loc0 && op <= OP_set_loc3) ? (op - OP_set_loc0)
                               : (op == OP_set_loc8)                    ? cc->bc[pos + 1]
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (vreg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, vreg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), sreg,
                                   0, 0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }
            case OP_set_loc_uninitialized: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), 0,
                                   0, JS_TAG_UNINITIALIZED, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_get_loc_check: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_LOC_CHK, dreg, lreg, 0, idx, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_loc_check: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_LOC_CHK, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR),
                                   vreg, 0, idx, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_put_loc_check_init: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), vreg, 0,
                                   0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_close_loc: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (cc->has_var_refs && idx < cc->var_count) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CLOSE_LOC, (uint8_t)(cc->arg_count + idx), 0, 0,
                                       idx, pos, cc->cur_sp, 0, 0);
                }
                pos += sz;
                break;
            }
            case OP_get_arg0:
            case OP_get_arg1:
            case OP_get_arg2:
            case OP_get_arg3:
            case OP_get_arg: {
                uint16_t idx = (op >= OP_get_arg0 && op <= OP_get_arg3) ? (op - OP_get_arg0)
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->arg_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t areg = (uint8_t)idx;
                if (!cc->has_var_refs) {
                    qjs_wjit_push_borrowed(cc, areg);
                } else {
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, dreg, areg, 0, 0, pos, cc->cur_sp, 0,
                                       0);
                    qjs_wjit_push_owned(cc, dreg);
                }
                pos += sz;
                break;
            }
            case OP_put_arg0:
            case OP_put_arg1:
            case OP_put_arg2:
            case OP_put_arg3:
            case OP_put_arg: {
                uint16_t idx = (op >= OP_put_arg0 && op <= OP_put_arg3) ? (op - OP_put_arg0)
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->arg_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t areg = (uint8_t)idx;
                if (cc->vstack[cc->cur_sp - 1].is_borrowed &&
                    cc->vstack[cc->cur_sp - 1].reg == areg) {
                    cc->cur_sp--;
                    pos += sz;
                    break;
                }
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, areg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, (uint8_t)(areg | QJS_WJIT_REG_OVERWR), vreg, 0,
                                   0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_set_arg0:
            case OP_set_arg1:
            case OP_set_arg2:
            case OP_set_arg3:
            case OP_set_arg: {
                uint16_t idx = (op >= OP_set_arg0 && op <= OP_set_arg3) ? (op - OP_set_arg0)
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->arg_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t areg = (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (vreg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, vreg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_spill_aliases(cc, areg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, (uint8_t)(areg | QJS_WJIT_REG_OVERWR), sreg,
                                   0, 0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }

            /* Closure var_refs */
            case OP_get_var_ref0:
            case OP_get_var_ref1:
            case OP_get_var_ref2:
            case OP_get_var_ref3:
            case OP_get_var_ref:
            case OP_get_var_ref_check: {
                uint16_t idx = (op >= OP_get_var_ref0 && op <= OP_get_var_ref3)
                                   ? (op - OP_get_var_ref0)
                                   : get_u16(cc->bc + pos + 1);
                if (idx >= b->closure_var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t chk = (op == OP_get_var_ref_check) ? 1u : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_VAR_REF, dreg, 0, chk, idx, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_var_ref0:
            case OP_put_var_ref1:
            case OP_put_var_ref2:
            case OP_put_var_ref3:
            case OP_put_var_ref:
            case OP_put_var_ref_check:
            case OP_put_var_ref_check_init: {
                uint16_t idx = (op >= OP_put_var_ref0 && op <= OP_put_var_ref3)
                                   ? (op - OP_put_var_ref0)
                                   : get_u16(cc->bc + pos + 1);
                if (idx >= b->closure_var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t chk = (op == OP_put_var_ref_check) ? 1u : 0u;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_VAR_REF, 0, vreg, chk, idx, pos, cc->cur_sp, 0,
                                   0);
                pos += sz;
                break;
            }
            case OP_set_var_ref0:
            case OP_set_var_ref1:
            case OP_set_var_ref2:
            case OP_set_var_ref3:
            case OP_set_var_ref: {
                uint16_t idx = (op >= OP_set_var_ref0 && op <= OP_set_var_ref3)
                                   ? (op - OP_set_var_ref0)
                                   : get_u16(cc->bc + pos + 1);
                if (idx >= b->closure_var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (vreg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, vreg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_VAR_REF, 0, sreg, 2u /* dup */, idx, pos,
                                   cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }

            /* Stack manipulations */
            case OP_drop: {
                uint8_t bf = 0;
                uint8_t r = qjs_wjit_pop_borrow_ok(cc, &bf);
                if (!bf)
                    qjs_wjit_emit_inst(cc, WJIT_OP_FREE_REG, 0, r, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_nip: {
                uint8_t b_reg = qjs_wjit_pop_owned(cc, pos);
                uint8_t af = 0;
                uint8_t a_reg = qjs_wjit_pop_borrow_ok(cc, &af);
                if (!af)
                    qjs_wjit_emit_inst(cc, WJIT_OP_FREE_REG, 0, a_reg, 0, 0, pos, cc->cur_sp, 0, 0);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (b_reg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, b_reg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }
            case OP_dup: {
                if (cc->vstack[cc->cur_sp - 1].is_borrowed) {
                    qjs_wjit_push_borrowed(cc, cc->vstack[cc->cur_sp - 1].reg);
                } else {
                    uint8_t top = cc->vstack[cc->cur_sp - 1].reg;
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, dreg, top, 0, 0, pos, cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, dreg);
                }
                pos += sz;
                break;
            }
            case OP_dup2: {
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r_a = cc->stack_base + cc->cur_sp - 2;
                uint8_t r_b = cc->stack_base + cc->cur_sp - 1;
                uint8_t d0 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d0, r_a, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, d0);
                uint8_t d1 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d1, r_b, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, d1);
                pos += sz;
                break;
            }
            case OP_nip1: {
                /* a b c -> b c */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t ra = cc->stack_base + cc->cur_sp - 3;
                uint8_t rb = cc->stack_base + cc->cur_sp - 2;
                uint8_t rc = cc->stack_base + cc->cur_sp - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_FREE_REG, 0, ra, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, ra, rb, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rb, rc, 0, 0, pos, cc->cur_sp, 0, 0);
                cc->cur_sp--;
                pos += sz;
                break;
            }
            case OP_dup1: {
                /* a b -> a a b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t ra = cc->stack_base + cc->cur_sp - 2;
                uint8_t rb = cc->stack_base + cc->cur_sp - 1;
                uint8_t rtop = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rtop, rb, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, rb, ra, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, rtop);
                pos += sz;
                break;
            }
            case OP_swap: {
                /* a b -> b a (preserve canonical REG_STACK positions!) */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t ra = cc->stack_base + cc->cur_sp - 2;
                uint8_t rb = cc->stack_base + cc->cur_sp - 1;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, ra, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, ra, rb, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rb, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_insert2: {
                /* obj a -> a obj a */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 1;
                uint8_t r2 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, r2);
                pos += sz;
                break;
            }
            case OP_insert3: {
                /* obj prop a -> a obj prop a */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 1;
                uint8_t r3 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r3, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r0, r3, 0, 0, pos, cc->cur_sp, 0, 0);
                /* Wait: r3 received dup(old r2), so moving old r2 into r0 without extra dup: */
                cc->ir_count -= 4;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r3, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, r3);
                pos += sz;
                break;
            }
            case OP_perm3: {
                /* obj a b -> a obj b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_perm4: {
                /* obj prop a b -> a obj prop b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 4;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 2;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_rot3l: {
                /* x a b -> a b x */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 1;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_rot3r: {
                /* a b x -> x a b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 1;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }

            /* Local in-place inc/dec/add */
            case OP_inc_loc:
            case OP_dec_loc: {
                uint8_t idx = cc->bc[pos + 1];
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + idx;
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, (op == OP_inc_loc) ? WJIT_OP_INC_LOC : WJIT_OP_DEC_LOC,
                                   (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), lreg, 0, idx, pos,
                                   cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_add_loc: {
                uint8_t idx = cc->bc[pos + 1];
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + idx;
                uint8_t b2 = 0;
                uint8_t s2 = qjs_wjit_pop_borrow_ok(cc, &b2);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                uint8_t fl = (uint8_t)(QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_DST_OLD |
                                       (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                qjs_wjit_emit_inst(cc, WJIT_OP_ADD, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR),
                                   (uint8_t)(lreg | QJS_WJIT_REG_BORROW), s2, OP_add, pos,
                                   cc->cur_sp, fl, 0);
                pos += sz;
                break;
            }

            /* Binary arithmetic, bitwise, and fused `(a op b) | 0` */
            case OP_add:
            case OP_sub:
            case OP_mul:
            case OP_div:
            case OP_mod:
            case OP_pow:
            case OP_shl:
            case OP_sar:
            case OP_shr:
            case OP_and:
            case OP_or:
            case OP_xor:
            case OP_in:
            case OP_instanceof: {
                uint8_t b2 = 0, b1 = 0;
                uint8_t s2 = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t wop = (op == OP_add)   ? WJIT_OP_ADD
                              : (op == OP_sub) ? WJIT_OP_SUB
                              : (op == OP_mul) ? WJIT_OP_MUL
                              : (op == OP_div) ? WJIT_OP_DIV
                              : (op == OP_mod) ? WJIT_OP_MOD
                              : (op == OP_pow) ? WJIT_OP_POW
                              : (op == OP_shl) ? WJIT_OP_SHL
                              : (op == OP_sar) ? WJIT_OP_SAR
                              : (op == OP_shr) ? WJIT_OP_SHR
                              : (op == OP_and) ? WJIT_OP_AND
                              : (op == OP_or)  ? WJIT_OP_OR
                              : (op == OP_xor) ? WJIT_OP_XOR
                              : (op == OP_in)  ? WJIT_OP_IN
                                               : WJIT_OP_INSTANCEOF;
                uint32_t adv = sz;
                /* Peephole: `(a + b) | 0`, `(a - b) | 0`, `(a * b) | 0`! */
                uint32_t bimm = op;
                if ((op == OP_add || op == OP_sub || op == OP_mul) && pos + sz + 2 <= end &&
                    cc->bc[pos + sz] == OP_push_0 && cc->bc[pos + sz + 1] == OP_or) {
                    wop = (op == OP_add)   ? WJIT_OP_ADD_I32_WRAP
                          : (op == OP_sub) ? WJIT_OP_SUB_I32_WRAP
                                           : WJIT_OP_MUL_I32_WRAP;
                    bimm = (op == OP_add) ? 0xf1u : (op == OP_sub) ? 0xf2u : 0xf3u;
                    adv += 2;
                }
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + adv, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, wop, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), s1, s2, bimm,
                                       pos, cc->cur_sp, (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                    pos += adv + flen;
                } else {
                    qjs_wjit_emit_inst(cc, wop, dreg, s1, s2, bimm, pos, cc->cur_sp, fl, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += adv;
                }
                break;
            }

            /* Comparisons (+ immediate branch fusion!) */
            case OP_lt:
            case OP_lte:
            case OP_gt:
            case OP_gte:
            case OP_eq:
            case OP_neq:
            case OP_strict_eq:
            case OP_strict_neq: {
                uint8_t b2 = 0, b1 = 0;
                uint8_t s2 = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));

                int32_t btgt = 0;
                bool buncond = false;
                if (pos + sz < end &&
                    (cc->bc[pos + sz] == OP_if_false8 || cc->bc[pos + sz] == OP_if_true8 ||
                     cc->bc[pos + sz] == OP_if_false || cc->bc[pos + sz] == OP_if_true) &&
                    qjs_wjit_branch_target(cc->bc, pos + sz, cc->bc_len, &btgt, &buncond)) {
                    uint8_t bop = cc->bc[pos + sz];
                    bool inv = (bop == OP_if_false8 || bop == OP_if_false);
                    uint8_t ckind = (op == OP_lt)           ? WJIT_CMP_LT
                                    : (op == OP_lte)        ? WJIT_CMP_LTE
                                    : (op == OP_gt)         ? WJIT_CMP_GT
                                    : (op == OP_gte)        ? WJIT_CMP_GTE
                                    : (op == OP_strict_eq)  ? WJIT_CMP_SEQ
                                    : (op == OP_strict_neq) ? WJIT_CMP_SNEQ
                                    : (op == OP_eq)         ? WJIT_CMP_EQ
                                                            : WJIT_CMP_NEQ;
                    uint16_t tbb = (uint16_t)cc->pc_to_bb[btgt];
                    if (tbb <= bi)
                        fl |= QJS_WJIT_F_BACKEDGE;
                    if (inv)
                        fl |= QJS_WJIT_F_INVERT;
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_BR_CMP, ckind, s1, s2, op, pos, cc->cur_sp, fl,
                                       (uint16_t)(tbb + 1u));
                    pos += sz + qjs_wjit_bc_size[bop];
                    break;
                }

                uint8_t wop = (op == OP_lt)          ? WJIT_OP_LT
                              : (op == OP_lte)       ? WJIT_OP_LTE
                              : (op == OP_gt)        ? WJIT_OP_GT
                              : (op == OP_gte)       ? WJIT_OP_GTE
                              : (op == OP_eq)        ? WJIT_OP_EQ
                              : (op == OP_neq)       ? WJIT_OP_NEQ
                              : (op == OP_strict_eq) ? WJIT_OP_STRICT_EQ
                                                     : WJIT_OP_STRICT_NEQ;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, wop, dreg, s1, s2, op, pos, cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Unary ops & predicates */
            case OP_neg:
            case OP_plus:
            case OP_inc:
            case OP_dec:
            case OP_not:
            case OP_lnot:
            case OP_is_undefined:
            case OP_is_null:
            case OP_is_undefined_or_null:
            case OP_typeof:
            case OP_typeof_is_undefined:
            case OP_typeof_is_function:
            case OP_to_object:
            case OP_check_object:
            case OP_to_propkey: {
                uint8_t b1 = 0;
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t wop = (op == OP_neg)                    ? WJIT_OP_NEG
                              : (op == OP_plus)                 ? WJIT_OP_PLUS
                              : (op == OP_inc)                  ? WJIT_OP_INC
                              : (op == OP_dec)                  ? WJIT_OP_DEC
                              : (op == OP_not)                  ? WJIT_OP_NOT
                              : (op == OP_lnot)                 ? WJIT_OP_LNOT
                              : (op == OP_is_undefined)         ? WJIT_OP_IS_UNDEF
                              : (op == OP_is_null)              ? WJIT_OP_IS_NULL
                              : (op == OP_is_undefined_or_null) ? WJIT_OP_IS_UNDEF_OR_NULL
                              : (op == OP_typeof)               ? WJIT_OP_TYPEOF
                              : (op == OP_typeof_is_undefined)  ? WJIT_OP_TYPEOF_IS_UNDEF
                              : (op == OP_typeof_is_function)   ? WJIT_OP_TYPEOF_IS_FUNC
                              : (op == OP_to_object)            ? WJIT_OP_TO_OBJECT
                              : (op == OP_check_object)         ? WJIT_OP_CHECK_OBJ
                                                                : WJIT_OP_TO_PROPKEY;
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, wop, dreg, s1, 0, op, pos, cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_post_inc:
            case OP_post_dec: {
                /* x -> ToNumeric(x), ToNumeric(x) +/- 1 */
                uint8_t b1 = 0;
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t r_old = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_PLUS, r_old, s1, 0, op, pos, cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, r_old);
                uint8_t r_new = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, (op == OP_post_inc) ? WJIT_OP_INC : WJIT_OP_DEC, r_new,
                                   (uint8_t)(r_old | QJS_WJIT_REG_BORROW), 0, op, pos, cc->cur_sp,
                                   QJS_WJIT_F_BORROW_S1, 0);
                qjs_wjit_push_owned(cc, r_new);
                pos += sz;
                break;
            }

            /* Globals, Properties, Arrays & Objects */
            case OP_get_var:
            case OP_get_var_undef: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t sub = (op == OP_get_var_undef) ? 1u : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_GLOBAL, dreg, 0, sub, atom, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_var:
            case OP_put_var_init: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t sub = (op == OP_put_var_init) ? 2u : 0u;
                uint8_t b1 = 0;
                uint8_t vreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_GLOBAL, 0, vreg, sub, atom, pos, cc->cur_sp, fl,
                                   0);
                pos += sz;
                break;
            }
            case OP_get_field: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                if (cc->elide_args_loc >= 0 && atom == JS_ATOM_length && cc->cur_sp >= 1u &&
                    cc->vstack[cc->cur_sp - 1u].is_borrowed == 2u) {
                    cc->cur_sp--;
                    uint8_t areg = cc->arg_count + (uint8_t)cc->elide_args_loc;
                    uint32_t packed =
                        (uint32_t)cc->elide_args_loc | ((uint32_t)cc->elide_args_mapped << 16);
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    uint32_t flen = 0;
                    if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH,
                                           (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), areg, 0, packed,
                                           pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                        pos += sz + flen;
                    } else {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH, dreg, areg, 0, packed, pos,
                                           cc->cur_sp, 0, 0);
                        qjs_wjit_push_owned(cc, dreg);
                        pos += sz;
                    }
                    break;
                }
                uint8_t b1 = 0;
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_FIELD, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR),
                                       oreg, 0, atom, pos, cc->cur_sp,
                                       (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_FIELD, dreg, oreg, 0, atom, pos, cc->cur_sp,
                                       fl, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
            case OP_get_field2: {
                /* obj -> obj val */
                qjs_wjit_flush_vstack(cc, pos);
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t oreg = cc->vstack[cc->cur_sp - 1].reg;
                if (cc->vstack[cc->cur_sp - 1].is_borrowed)
                    oreg |= QJS_WJIT_REG_BORROW;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_FIELD2, dreg, oreg, 0, atom, pos, cc->cur_sp,
                                   QJS_WJIT_F_KEEP_OBJ, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_field: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t b1 = 0;
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_FIELD, 0, oreg, vreg, atom, pos, cc->cur_sp, fl,
                                   0);
                pos += sz;
                break;
            }
            case OP_define_field: {
                /* obj val -> obj */
                qjs_wjit_flush_vstack(cc, pos);
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t oreg = cc->vstack[cc->cur_sp - 1].reg;
                qjs_wjit_emit_inst(cc, WJIT_OP_DEFINE_FIELD, 0, oreg, vreg, atom, pos, cc->cur_sp,
                                   QJS_WJIT_F_KEEP_OBJ, 0);
                pos += sz;
                break;
            }
            case OP_get_array_el: {
                uint8_t b2 = 0, b1 = 0;
                uint8_t ireg = qjs_wjit_pop_borrow_ok(cc, &b2);
                if (cc->elide_args_loc >= 0 && cc->cur_sp >= 1u &&
                    cc->vstack[cc->cur_sp - 1u].is_borrowed == 2u) {
                    cc->cur_sp--;
                    uint8_t areg = cc->arg_count + (uint8_t)cc->elide_args_loc;
                    uint32_t packed =
                        (uint32_t)cc->elide_args_loc | ((uint32_t)cc->elide_args_mapped << 16);
                    uint8_t fl = b2 ? QJS_WJIT_F_BORROW_S1 : 0u;
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    uint32_t flen = 0;
                    if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                        qjs_wjit_emit_inst(
                            cc, WJIT_OP_ARGS_GET, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), ireg, areg,
                            packed, pos, cc->cur_sp, (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                        pos += sz + flen;
                    } else {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_GET, dreg, ireg, areg, packed, pos,
                                           cc->cur_sp, fl, 0);
                        qjs_wjit_push_owned(cc, dreg);
                        pos += sz;
                    }
                    break;
                }
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_ARRAY_EL,
                                       (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), oreg, ireg, 0, pos,
                                       cc->cur_sp, (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_ARRAY_EL, dreg, oreg, ireg, 0, pos,
                                       cc->cur_sp, fl, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
            case OP_get_array_el2: {
                /* obj idx -> obj val */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t b2 = 0;
                uint8_t ireg = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t oreg = cc->vstack[cc->cur_sp - 1].reg;
                uint8_t fl = (uint8_t)(QJS_WJIT_F_KEEP_OBJ | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_ARRAY_EL2, dreg, oreg, ireg, 0, pos, cc->cur_sp,
                                   fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_array_el: {
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t b2 = 0, b1 = 0;
                uint8_t ireg = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                /* Note: oreg stored in dst (with BORROW in high bit!), ireg in s1, vreg in s2! */
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_ARRAY_EL, oreg, ireg, vreg, 0, pos, cc->cur_sp,
                                   fl, 0);
                pos += sz;
                break;
            }
            case OP_define_array_el: {
                /* obj idx val -> obj idx */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t ireg = cc->vstack[cc->cur_sp - 1].reg | QJS_WJIT_REG_BORROW;
                uint8_t oreg = cc->vstack[cc->cur_sp - 2].reg | QJS_WJIT_REG_BORROW;
                qjs_wjit_emit_inst(cc, WJIT_OP_DEF_ARRAY_EL, oreg, ireg, vreg, 0, pos, cc->cur_sp,
                                   QJS_WJIT_F_KEEP_OBJ | QJS_WJIT_F_BORROW_S2, 0);
                pos += sz;
                break;
            }
            case OP_get_length: {
                if (cc->elide_args_loc >= 0 && cc->cur_sp >= 1u &&
                    cc->vstack[cc->cur_sp - 1u].is_borrowed == 2u) {
                    cc->cur_sp--;
                    uint8_t areg = cc->arg_count + (uint8_t)cc->elide_args_loc;
                    uint32_t packed =
                        (uint32_t)cc->elide_args_loc | ((uint32_t)cc->elide_args_mapped << 16);
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    uint32_t flen = 0;
                    if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH,
                                           (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), areg, 0, packed,
                                           pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                        pos += sz + flen;
                    } else {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH, dreg, areg, 0, packed, pos,
                                           cc->cur_sp, 0, 0);
                        qjs_wjit_push_owned(cc, dreg);
                        pos += sz;
                    }
                    break;
                }
                uint8_t b1 = 0;
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_LENGTH, dreg, oreg, 0, JS_ATOM_length, pos,
                                   cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_object: {
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_NEW_OBJECT, dreg, 0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_fclosure8:
            case OP_fclosure: {
                uint32_t cidx = (op == OP_fclosure8) ? cc->bc[pos + 1] : get_u32(cc->bc + pos + 1);
                if (cidx >= (uint32_t)b->cpool_count) {
                    free(cc);
                    return NULL;
                }
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_FCLOSURE, dreg, 0, 0, cidx, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_special_object: {
                uint8_t kind = cc->bc[pos + 1];
                if (kind != OP_SPECIAL_OBJECT_THIS_FUNC && kind != OP_SPECIAL_OBJECT_NEW_TARGET &&
                    kind != OP_SPECIAL_OBJECT_ARGUMENTS && kind != OP_SPECIAL_OBJECT_HOME_OBJECT) {
                    if (bi == 0 && pos == 0) {
                        free(cc);
                        return NULL;
                    }
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                    bb_terminated = true;
                    pos = end;
                    break;
                }
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_SPECIAL_OBJ, dreg, 0, 0, kind, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_array_from: {
                uint16_t argc_a = get_u16(cc->bc + pos + 1);
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= (uint8_t)argc_a;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc = WJIT_OP_ARRAY_FROM | ((uint32_t)argc_a << 8) | (sz << 24);
                qjs_wjit_emit_inst(cc, WJIT_OP_ARRAY_FROM, dreg, cc->stack_base + bslot,
                                   (uint8_t)argc_a, desc, pos, bslot, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Function Calls */
            case OP_call0:
            case OP_call1:
            case OP_call2:
            case OP_call3:
            case OP_call:
            case OP_call_method: {
                uint16_t argc_c = (op >= OP_call0 && op <= OP_call3) ? (op - OP_call0)
                                                                     : get_u16(cc->bc + pos + 1);
                bool is_method = (op == OP_call_method);
                uint8_t tot_pop = (uint8_t)(argc_c + (is_method ? 2u : 1u));
                if (tot_pop > 64u) {
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                    bb_terminated = true;
                    pos = end;
                    break;
                }
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= tot_pop;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc =
                    WJIT_OP_CALL | (is_method ? 0x80u : 0u) | ((uint32_t)argc_c << 8) | (sz << 24);
                /* Note: pass total_depth = bslot + tot_pop in pc_map so on exception all unfreed
                 * call arguments on stack_buf are properly unwound and freed! */
                qjs_wjit_emit_inst(cc, WJIT_OP_CALL, dreg, cc->stack_base + bslot, tot_pop, desc,
                                   pos, (uint8_t)(bslot + tot_pop),
                                   is_method ? QJS_WJIT_F_METHOD : 0u, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_call_constructor: {
                uint16_t argc_c = get_u16(cc->bc + pos + 1);
                uint8_t tot_pop = (uint8_t)(argc_c + 2u);
                if (tot_pop > 64u) {
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                    bb_terminated = true;
                    pos = end;
                    break;
                }
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= tot_pop;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc = WJIT_OP_CALL_CTOR | ((uint32_t)argc_c << 8) | (sz << 24);
                qjs_wjit_emit_inst(cc, WJIT_OP_CALL_CTOR, dreg, cc->stack_base + bslot, tot_pop,
                                   desc, pos, (uint8_t)(bslot + tot_pop), 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_apply: {
                uint16_t magic = get_u16(cc->bc + pos + 1);
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= 3u;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc = WJIT_OP_APPLY | ((uint32_t)magic << 8) | (sz << 24);
                qjs_wjit_emit_inst(cc, WJIT_OP_APPLY, dreg, cc->stack_base + bslot, 3u, desc, pos,
                                   (uint8_t)(bslot + 3u), 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Branches & Returns */
            case OP_if_false8:
            case OP_if_false:
            case OP_if_true8:
            case OP_if_true: {
                int32_t btgt = 0;
                bool buncond = false;
                if (!qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &btgt, &buncond) || btgt < 0 ||
                    (uint32_t)btgt >= cc->bc_len || cc->pc_to_bb[btgt] < 0) {
                    free(cc);
                    return NULL;
                }
                uint16_t tbb = (uint16_t)cc->pc_to_bb[btgt];
                uint8_t b1 = 0;
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t fl = (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) |
                                       ((tbb <= bi) ? QJS_WJIT_F_BACKEDGE : 0u));
                uint8_t wop =
                    (op == OP_if_false8 || op == OP_if_false) ? WJIT_OP_BR_FALSE : WJIT_OP_BR_TRUE;
                qjs_wjit_emit_inst(cc, wop, 0, s1, 0, 0, pos, cc->cur_sp, fl, (uint16_t)(tbb + 1u));
                pos += sz;
                break;
            }
            case OP_goto8:
            case OP_goto16:
            case OP_goto: {
                int32_t btgt = 0;
                bool buncond = false;
                if (!qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &btgt, &buncond) || btgt < 0 ||
                    (uint32_t)btgt >= cc->bc_len || cc->pc_to_bb[btgt] < 0) {
                    free(cc);
                    return NULL;
                }
                uint16_t tbb = (uint16_t)cc->pc_to_bb[btgt];
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t fl = (tbb <= bi) ? QJS_WJIT_F_BACKEDGE : 0u;
                qjs_wjit_emit_inst(cc, WJIT_OP_JUMP, 0, 0, 0, 0, pos, cc->cur_sp, fl,
                                   (uint16_t)(tbb + 1u));
                bb_terminated = true;
                pos += sz;
                break;
            }
            case OP_return: {
                uint8_t r = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_RET, 0, r, 0, 0, pos, cc->cur_sp, 0, 0);
                bb_terminated = true;
                pos += sz;
                break;
            }
            case OP_return_undef: {
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_RET_UNDEF, 0, 0, 0, 0, pos, cc->cur_sp, 0, 0);
                bb_terminated = true;
                pos += sz;
                break;
            }

            /* Cold or tail-call opcodes: clean deoptimization to qjs_wasm_hot_loop */
            default: {
                if (bi == 0 && pos == 0) {
                    /* Do not compile functions whose very first opcode immediately deopts. */
                    free(cc);
                    return NULL;
                }
                for (uint8_t k = 0; k < cc->cur_sp; k++) {
                    if (cc->vstack[k].is_borrowed == 2u) {
                        free(cc);
                        return NULL;
                    }
                }
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                bb_terminated = true;
                pos = end;
                break;
            }
            }
        }
        if (!bb_terminated)
            qjs_wjit_flush_vstack(cc, end);
        cc->bbs[bi].ir_end = cc->ir_count;
    }

    if (cc->overflow || cc->ir_count == 0) {
        free(cc);
        return NULL;
    }

    /* Resolve BB jump targets to exact IR indices. */
    for (uint16_t i = 0; i < cc->ir_count; i++) {
        uint16_t tbp1 = cc->bb_jump_fix[i];
        if (tbp1 != 0) {
            uint16_t tbb = tbp1 - 1u;
            cc->ir[i].imm = ((uint32_t)tbb << 16) | (uint32_t)cc->bbs[tbb].ir_start;
        }
    }

    /* Pack everything into a single contiguous runtime slab (zero fragmentation). */
    size_t sz_fn = (sizeof(QJSWjitFunc) + 7u) & ~7u;
    size_t sz_ir = (sizeof(QJSWjitInst) * (size_t)cc->ir_count + 7u) & ~7u;
    size_t sz_pm = (sizeof(uint32_t) * (size_t)cc->ir_count + 7u) & ~7u;
    size_t sz_bb = (sizeof(QJSWjitBB) * (size_t)cc->bb_count + 7u) & ~7u;
    size_t sz_i64 = sizeof(uint64_t) * (size_t)cc->imm64_count;
    uint8_t *slab = (uint8_t *)malloc(sz_fn + sz_ir + sz_pm + sz_bb + sz_i64);
    if (!slab) {
        free(cc);
        return NULL;
    }

    QJSWjitFunc *fn = (QJSWjitFunc *)slab;
    fn->b = b;
    fn->ir = (QJSWjitInst *)(slab + sz_fn);
    fn->pc_map = (uint32_t *)(slab + sz_fn + sz_ir);
    fn->bbs = (QJSWjitBB *)(slab + sz_fn + sz_ir + sz_pm);
    fn->imm64_pool = cc->imm64_count ? (uint64_t *)(slab + sz_fn + sz_ir + sz_pm + sz_bb) : NULL;
    fn->ir_count = cc->ir_count;
    fn->bb_count = cc->bb_count;
    fn->imm64_count = cc->imm64_count;
    fn->arg_count = cc->arg_count;
    fn->var_count = cc->var_count;
    fn->stack_base = cc->stack_base;
    fn->total_regs = cc->total_regs;
    fn->structured_ok = structured_ok ? 1u : 0u;
    fn->has_var_refs = cc->has_var_refs;
    fn->backedges = (backedges > 255u) ? 255u : (uint8_t)backedges;
    fn->l2_state = 0;
    fn->elide_args_loc = cc->elide_args_loc;
    fn->elide_args_end = cc->elide_args_end;
    fn->elide_args_mapped = cc->elide_args_mapped;
    fn->deopt_count = 0;
    fn->l1_work = 0;
    fn->l2_promote_work = 131072u;
    fn->l2_table_idx = 0;
    fn->uid = qjs_wjit_next_uid++;

    memcpy(fn->ir, cc->ir, sizeof(QJSWjitInst) * (size_t)cc->ir_count);
    memcpy(fn->pc_map, cc->pc_map, sizeof(uint32_t) * (size_t)cc->ir_count);
    memcpy(fn->bbs, cc->bbs, sizeof(QJSWjitBB) * (size_t)cc->bb_count);
    if (cc->imm64_count)
        memcpy(fn->imm64_pool, cc->imm64_pool, sz_i64);

    free(cc);
    return fn;
}

/* ============================================================================
 * Layer 1: Zero-Call, Zero-Shadow-Stack 64-bit Register-IR Nano-Loop
 * ============================================================================ */

enum {
    WJIT_L1_ACT_NONE = 0,
    WJIT_L1_ACT_FREE_OLD_AND_CONT = 1,
    WJIT_L1_ACT_FREE_REG_AND_CONT = 2,
    WJIT_L1_ACT_POLL = 3,
    WJIT_L1_ACT_CLOSE_LOC = 4,
    WJIT_L1_ACT_BINOP = 5,
    WJIT_L1_ACT_UNOP = 6,
    WJIT_L1_ACT_GET_FIELD = 7,
    WJIT_L1_ACT_PUT_FIELD = 8,
    WJIT_L1_ACT_ARRAY_GET = 9,
    WJIT_L1_ACT_ARRAY_PUT = 10,
    WJIT_L1_ACT_GLOBAL = 11,
    WJIT_L1_ACT_CALL = 12,
    WJIT_L1_ACT_BR_BOOL = 13,
    WJIT_L1_ACT_BR_CMP = 14,
    WJIT_L1_ACT_DEBUGGER = 15,
};
