/* QuickJS-Turbo WASM-JIT Submodule: Layer-1 Interpreter & Host Bridge Entry */
typedef struct QJSWjitL1State {
    uint32_t ir_pc;
    uint32_t action;
    uint32_t aux0;
    uint32_t aux1;
    JSValue val0;
    JSValue val1;
    JSValue val2;
    uint8_t dst_reg;
    uint8_t dst_overwr;
    JSValue regs[QJS_WJIT_MAX_REGS];
} QJSWjitL1State;

/* Leaf execution loop: ZERO `call` / `call_indirect` instructions, ZERO address-taken
 * local variables -> Cranelift & TurboFan keep all pointers/counters in hardware GPRs
 * with zero Wasm shadow-stack frame! */
static __attribute__((noinline)) int qjs_wjit_exec_l1(QJSWasmFrame *wf, const QJSWjitFunc *fn,
                                                      QJSWjitL1State *st)
{
    JSRuntime *rt = wf->rt;
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    const QJSWjitInst *ir = fn->ir;
    const uint32_t *pc_map = fn->pc_map;
    const uint64_t *imm64_pool = fn->imm64_pool;
    JSValue *regs = st->regs;
    JSVarRef **var_refs = wf->var_refs;
    uint32_t pc = st->ir_pc;

#define L1_DEC_OR_YIELD_FREE(v_, next_pc_)                                                         \
    do {                                                                                           \
        JSValue _fv = (v_);                                                                        \
        if (_fv >= QJS_WASM_RC_MIN_VAL) {                                                          \
            void *_fp = JS_VALUE_GET_PTR(_fv);                                                     \
            if (unlikely(--JS_REF_COUNT(_fp) <= 0)) {                                              \
                st->ir_pc = (next_pc_);                                                            \
                st->action = WJIT_L1_ACT_FREE_REG_AND_CONT;                                        \
                st->val0 = _fv;                                                                    \
                return QJS_WJIT_RET_HELPER;                                                        \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define L1_STORE_DST(raw_dst_, new_v_, next_pc_)                                                   \
    do {                                                                                           \
        uint32_t _d = (raw_dst_);                                                                  \
        JSValue _nv = (new_v_);                                                                    \
        uint32_t _di = _d & QJS_WJIT_REG_MASK;                                                     \
        if (_d & QJS_WJIT_REG_OVERWR) {                                                            \
            JSValue _old = regs[_di];                                                              \
            regs[_di] = _nv;                                                                       \
            if (_old >= QJS_WASM_RC_MIN_VAL) {                                                     \
                void *_op = JS_VALUE_GET_PTR(_old);                                                \
                if (unlikely(--JS_REF_COUNT(_op) <= 0)) {                                          \
                    st->ir_pc = (next_pc_);                                                        \
                    st->action = WJIT_L1_ACT_FREE_OLD_AND_CONT;                                    \
                    st->val0 = _old;                                                               \
                    return QJS_WJIT_RET_HELPER;                                                    \
                }                                                                                  \
            }                                                                                      \
        } else {                                                                                   \
            regs[_di] = _nv;                                                                       \
        }                                                                                          \
    } while (0)

    for (;;) {
        QJSWjitInst ins = ir[pc];
        uint32_t next_pc = pc + 1u;
        switch (ins.op) {
        case WJIT_OP_NOP:
            pc = next_pc;
            continue;
        case WJIT_OP_MOV: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_MOV_DUP: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_FREE_REG: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            L1_DEC_OR_YIELD_FREE(v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CONST_I32: {
            JSValue v = (JSValue)(uint32_t)ins.imm;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CONST_TAG: {
            JSValue v = JS_MKVAL((int32_t)ins.imm, (int32_t)ins.s2);
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CONST_CPOOL: {
            JSValue v = ins.s1 ? imm64_pool[ins.imm] : b->cpool[ins.imm];
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_PUSH_THIS: {
            JSValue tv = wf->this_obj;
            if (likely(b->is_strict_mode || JS_VALUE_GET_TAG(tv) == JS_TAG_OBJECT)) {
                if (tv >= QJS_WASM_RC_MIN_VAL)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(tv))++;
                regs[ins.dst & QJS_WJIT_REG_MASK] = tv;
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            return QJS_WJIT_RET_DEOPT;
        }
        case WJIT_OP_GET_LOC_CHK: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (unlikely(JS_IsUninitialized(v)))
                goto yield_unop;
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            regs[ins.dst & QJS_WJIT_REG_MASK] = v;
            pc = next_pc;
            continue;
        }
        case WJIT_OP_PUT_LOC_CHK: {
            uint32_t di = ins.dst & QJS_WJIT_REG_MASK;
            if (unlikely(JS_IsUninitialized(regs[di]))) {
                /* Free incoming value before throwing TDZ ReferenceError */
                JSValue nv = regs[ins.s1 & QJS_WJIT_REG_MASK];
                regs[ins.s1 & QJS_WJIT_REG_MASK] = JS_UNDEFINED;
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_UNOP;
                st->aux0 = WJIT_OP_PUT_LOC_CHK;
                st->aux1 = ins.imm;
                st->val0 = nv;
                st->dst_reg = 0xffu;
                return QJS_WJIT_RET_HELPER;
            }
            JSValue nv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            L1_STORE_DST(ins.dst, nv, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_GET_VAR_REF: {
            JSValue v = *var_refs[ins.imm]->pvalue;
            if (unlikely(ins.s2 && JS_IsUninitialized(v)))
                goto yield_unop;
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_PUT_VAR_REF: {
            JSValue *pv = var_refs[ins.imm]->pvalue;
            JSValue old_v = *pv;
            if (unlikely((ins.s2 & 1u) && JS_IsUninitialized(old_v)))
                goto yield_unop;
            JSValue nv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (ins.s2 & 2u) {
                if (nv >= QJS_WASM_RC_MIN_VAL)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(nv))++;
            }
            *pv = nv;
            L1_DEC_OR_YIELD_FREE(old_v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CLOSE_LOC: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_CLOSE_LOC;
            st->aux0 = ins.imm;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_INC_LOC: {
            uint32_t di = ins.dst & QJS_WJIT_REG_MASK;
            JSValue v = regs[di];
            if (likely((v >> 32) == 0 && (int32_t)v != INT32_MAX)) {
                regs[di] = (JSValue)(uint32_t)((int32_t)v + 1);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_UNOP;
            st->aux0 = WJIT_OP_INC | (QJS_WJIT_F_BORROW_S1 << 8);
            st->aux1 = 0;
            st->val0 = v;
            st->dst_reg = (uint8_t)di;
            st->dst_overwr = 1;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_DEC_LOC: {
            uint32_t di = ins.dst & QJS_WJIT_REG_MASK;
            JSValue v = regs[di];
            if (likely((v >> 32) == 0 && (int32_t)v != INT32_MIN)) {
                regs[di] = (JSValue)(uint32_t)((int32_t)v - 1);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_UNOP;
            st->aux0 = WJIT_OP_DEC | (QJS_WJIT_F_BORROW_S1 << 8);
            st->aux1 = 0;
            st->val0 = v;
            st->dst_reg = (uint8_t)di;
            st->dst_overwr = 1;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_ADD: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t r = (int64_t)(int32_t)a + (int64_t)(int32_t)bv;
                JSValue rv = likely(r == (int32_t)r) ? (JSValue)(uint32_t)(int32_t)r
                                                     : __JS_NewFloat64((double)r);
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = __JS_NewFloat64(qjs_wasm_num_to_f64(a) + qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_SUB: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t r = (int64_t)(int32_t)a - (int64_t)(int32_t)bv;
                JSValue rv = likely(r == (int32_t)r) ? (JSValue)(uint32_t)(int32_t)r
                                                     : __JS_NewFloat64((double)r);
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = __JS_NewFloat64(qjs_wasm_num_to_f64(a) - qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_MUL: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t r = (int64_t)(int32_t)a * (int64_t)(int32_t)bv;
                if (likely(r == (int32_t)r && (r != 0 || ((int32_t)a | (int32_t)bv) >= 0))) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)r, next_pc);
                    pc = next_pc;
                    continue;
                }
                JSValue rv = __JS_NewFloat64((double)(int32_t)a * (double)(int32_t)bv);
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = __JS_NewFloat64(qjs_wasm_num_to_f64(a) * qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_DIV: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = js_number(qjs_wasm_num_to_f64(a) / qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_MOD: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0 && (int32_t)a >= 0 && (int32_t)bv > 0)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)((int32_t)a % (int32_t)bv), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_ADD_I32_WRAP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                L1_STORE_DST(ins.dst, (JSValue)((uint32_t)a + (uint32_t)bv), next_pc);
                pc = next_pc;
                continue;
            }
            if (qjs_wasm_is_num(a) && qjs_wasm_is_num(bv)) {
                double d = qjs_wasm_num_to_f64(a) + qjs_wasm_num_to_f64(bv);
                if (likely(d >= -2147483648.0 && d <= 2147483647.0)) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)d, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_binop;
        }
        case WJIT_OP_SUB_I32_WRAP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                L1_STORE_DST(ins.dst, (JSValue)((uint32_t)a - (uint32_t)bv), next_pc);
                pc = next_pc;
                continue;
            }
            if (qjs_wasm_is_num(a) && qjs_wasm_is_num(bv)) {
                double d = qjs_wasm_num_to_f64(a) - qjs_wasm_num_to_f64(bv);
                if (likely(d >= -2147483648.0 && d <= 2147483647.0)) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)d, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_binop;
        }
        case WJIT_OP_MUL_I32_WRAP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t p64 = (int64_t)(int32_t)a * (int64_t)(int32_t)bv;
                if (likely((uint64_t)(p64 + (INT64_C(1) << 53)) <= (UINT64_C(1) << 54))) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)p64, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_binop;
        }
        case WJIT_OP_SHL:
        case WJIT_OP_SAR:
        case WJIT_OP_SHR:
        case WJIT_OP_AND:
        case WJIT_OP_OR:
        case WJIT_OP_XOR: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_fast_i32_num(a) && qjs_wasm_is_fast_i32_num(bv))) {
                int32_t ia = qjs_wasm_fast_num_to_i32(a);
                int32_t ib = qjs_wasm_fast_num_to_i32(bv);
                JSValue rv;
                if (ins.op == WJIT_OP_AND)
                    rv = (JSValue)(uint32_t)(ia & ib);
                else if (ins.op == WJIT_OP_OR)
                    rv = (JSValue)(uint32_t)(ia | ib);
                else if (ins.op == WJIT_OP_XOR)
                    rv = (JSValue)(uint32_t)(ia ^ ib);
                else if (ins.op == WJIT_OP_SHL)
                    rv = (JSValue)((uint32_t)ia << ((uint32_t)ib & 31u));
                else if (ins.op == WJIT_OP_SAR)
                    rv = (JSValue)(uint32_t)(ia >> ((uint32_t)ib & 31u));
                else {
                    uint32_t ur = (uint32_t)ia >> ((uint32_t)ib & 31u);
                    rv = likely((int32_t)ur >= 0) ? (JSValue)ur : __JS_NewFloat64((double)ur);
                }
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_POW:
        case WJIT_OP_IN:
        case WJIT_OP_INSTANCEOF:
            goto yield_binop;

        case WJIT_OP_NOT: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_fast_i32_num(a))) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(~qjs_wasm_fast_num_to_i32(a)), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_NEG: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely((a >> 32) == 0 && (int32_t)a != 0 && (int32_t)a != INT32_MIN)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(-(int32_t)a), next_pc);
                pc = next_pc;
                continue;
            }
            if (qjs_wasm_is_float64(a)) {
                L1_STORE_DST(ins.dst, __JS_NewFloat64(-JS_VALUE_GET_FLOAT64(a)), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_PLUS: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_num(a))) {
                L1_STORE_DST(ins.dst, a, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_INC: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely((a >> 32) == 0 && (int32_t)a != INT32_MAX)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)((int32_t)a + 1), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_DEC: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely((a >> 32) == 0 && (int32_t)a != INT32_MIN)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)((int32_t)a - 1), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }

        /* Comparisons */
        case WJIT_OP_LT:
        case WJIT_OP_LTE:
        case WJIT_OP_GT:
        case WJIT_OP_GTE: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            int c;
            if (likely(((a | bv) >> 32) == 0)) {
                int32_t ia = (int32_t)a, ib = (int32_t)bv;
                c = (ins.op == WJIT_OP_LT)    ? (ia < ib)
                    : (ins.op == WJIT_OP_LTE) ? (ia <= ib)
                    : (ins.op == WJIT_OP_GT)  ? (ia > ib)
                                              : (ia >= ib);
            } else if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                double da = qjs_wasm_num_to_f64(a), db = qjs_wasm_num_to_f64(bv);
                c = (ins.op == WJIT_OP_LT)    ? (da < db)
                    : (ins.op == WJIT_OP_LTE) ? (da <= db)
                    : (ins.op == WJIT_OP_GT)  ? (da > db)
                                              : (da >= db);
            } else {
                goto yield_binop;
            }
            L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_STRICT_EQ:
        case WJIT_OP_STRICT_NEQ: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            int c;
            if (likely(((a | bv) >> 32) == 0)) {
                c = ((int32_t)a == (int32_t)bv);
            } else if (qjs_wasm_is_num(a) && qjs_wasm_is_num(bv)) {
                c = (qjs_wasm_num_to_f64(a) == qjs_wasm_num_to_f64(bv));
            } else {
                uint32_t t1 = (uint32_t)JS_VALUE_GET_TAG(a);
                uint32_t t2 = (uint32_t)JS_VALUE_GET_TAG(bv);
                if (t1 == t2 && (t1 == (uint32_t)JS_TAG_OBJECT || t1 == (uint32_t)JS_TAG_BOOL ||
                                 t1 == (uint32_t)JS_TAG_NULL || t1 == (uint32_t)JS_TAG_UNDEFINED ||
                                 t1 == (uint32_t)JS_TAG_SYMBOL)) {
                    c = (a == bv);
                } else if (t1 != t2 && t1 != (uint32_t)JS_TAG_STRING &&
                           t2 != (uint32_t)JS_TAG_STRING && t1 != (uint32_t)JS_TAG_STRING_ROPE &&
                           t2 != (uint32_t)JS_TAG_STRING_ROPE && t1 != (uint32_t)JS_TAG_BIG_INT &&
                           t2 != (uint32_t)JS_TAG_BIG_INT && t1 != (uint32_t)JS_TAG_SHORT_BIG_INT &&
                           t2 != (uint32_t)JS_TAG_SHORT_BIG_INT) {
                    c = 0;
                } else {
                    goto yield_binop;
                }
                if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(a)) <= 0))
                        goto yield_binop_restore_a;
                }
                if (!(ins.s2 & QJS_WJIT_REG_BORROW) && bv >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(bv)) <= 0)) {
                        if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL)
                            JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        JS_REF_COUNT(JS_VALUE_GET_PTR(bv))++;
                        goto yield_binop;
                    }
                }
                if (ins.op == WJIT_OP_STRICT_NEQ)
                    c ^= 1;
                L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
                pc = next_pc;
                continue;
            yield_binop_restore_a:
                JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                goto yield_binop;
            }
            if (ins.op == WJIT_OP_STRICT_NEQ)
                c ^= 1;
            L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_EQ:
        case WJIT_OP_NEQ: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int c = ((int32_t)a == (int32_t)bv) ^ (ins.op == WJIT_OP_NEQ);
                L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }

        case WJIT_OP_LNOT: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t tag = (uint32_t)(a >> 32);
            if (likely(tag <= (uint32_t)JS_TAG_UNDEFINED)) {
                L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, ((int32_t)a != 0) ? 0 : 1), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_IS_UNDEF:
        case WJIT_OP_IS_NULL:
        case WJIT_OP_IS_UNDEF_OR_NULL: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            int res = (ins.op == WJIT_OP_IS_UNDEF)  ? (a == JS_UNDEFINED)
                      : (ins.op == WJIT_OP_IS_NULL) ? (a == JS_NULL)
                                                    : (a == JS_UNDEFINED || a == JS_NULL);
            regs[ins.dst & QJS_WJIT_REG_MASK] = JS_MKVAL(JS_TAG_BOOL, res);
            if (!(ins.s1 & QJS_WJIT_REG_BORROW))
                L1_DEC_OR_YIELD_FREE(a, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_TO_OBJECT: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(a) == JS_TAG_OBJECT)) {
                if (ins.s1 & QJS_WJIT_REG_BORROW)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                regs[ins.dst & QJS_WJIT_REG_MASK] = a;
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_CHECK_OBJ: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(!JS_IsUndefined(a) && !JS_IsNull(a))) {
                if (ins.s1 & QJS_WJIT_REG_BORROW) {
                    if (a >= QJS_WASM_RC_MIN_VAL)
                        JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                }
                regs[ins.dst & QJS_WJIT_REG_MASK] = a;
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_TO_PROPKEY: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t kt = (uint32_t)JS_VALUE_GET_TAG(a);
            if (likely(kt == JS_TAG_INT || kt == JS_TAG_STRING || kt == JS_TAG_SYMBOL)) {
                if ((ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                regs[ins.dst & QJS_WJIT_REG_MASK] = a;
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_TYPEOF:
        case WJIT_OP_TYPEOF_IS_UNDEF:
        case WJIT_OP_TYPEOF_IS_FUNC:
        case WJIT_OP_NEW_OBJECT:
        case WJIT_OP_FCLOSURE:
        case WJIT_OP_SPECIAL_OBJ:
            goto yield_unop;

        /* Globals */
        case WJIT_OP_GET_GLOBAL: {
#ifdef QJS_PROPERTY_IC
            JSPropertyIC *ic = b->property_ic;
            if (likely(js_property_ic_is_ptr(ic) && rt->property_ic_mode == 1)) {
                uint32_t pos = QJS_WJIT_PCMAP_PC(pc_map[pc]) >> 2;
                if (likely(pos < ic->map_count)) {
                    uintptr_t entry = (uintptr_t)ic->map[pos];
                    if (likely(entry & 1u)) {
                        JSValue val = *(JSValue *)(entry & ~(uintptr_t)3u);
                        if (likely(!JS_IsUninitialized(val))) {
                            if (val >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                            L1_STORE_DST(ins.dst, val, next_pc);
                            pc = next_pc;
                            continue;
                        }
                    }
                }
            }
#endif
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GLOBAL;
            st->aux0 = WJIT_OP_GET_GLOBAL | ((uint32_t)ins.s2 << 8);
            st->aux1 = ins.imm;
            st->val0 = JS_UNDEFINED;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_PUT_GLOBAL: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t bfl = (ins.s1 & QJS_WJIT_REG_BORROW) ? (QJS_WJIT_F_BORROW_S1 << 16) : 0u;
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GLOBAL;
            st->aux0 = WJIT_OP_PUT_GLOBAL | ((uint32_t)ins.s2 << 8) | bfl;
            st->aux1 = ins.imm;
            st->val0 = v;
            st->dst_reg = 0xffu;
            return QJS_WJIT_RET_HELPER;
        }

        /* Property IC */
        case WJIT_OP_GET_FIELD:
        case WJIT_OP_GET_FIELD2: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && js_property_ic_is_ptr(ic) &&
                           rt->property_ic_mode == 1)) {
                    uint32_t pos = QJS_WJIT_PCMAP_PC(pc_map[pc]) >> 2;
                    JSPropertyICSite *s = ic->map[pos];
                    if (likely(s != NULL && !s->megamorphic)) {
                        JSPropertyICWay *w = NULL;
                        if (likely(s->primary.shape == r->shape)) {
                            w = &s->primary;
                        } else if (s->count > 1 && s->secondary) {
                            if (s->secondary[0].shape == r->shape)
                                w = &s->secondary[0];
                            else if (s->count > 2 && s->secondary[1].shape == r->shape)
                                w = &s->secondary[1];
                        }
                        if (likely(w != NULL)) {
                            uint32_t k = w->kind;
                            JSValue val;
                            bool hit = false;
                            if (likely(k == JS_IC_OWN)) {
                                val = r->prop[w->slot].u.value;
                                hit = true;
                            } else if (rt->property_ic_epoch && w->epoch == rt->property_ic_epoch &&
                                       (k == JS_IC_PROTO || k == JS_IC_UNSET)) {
                                val = (k == JS_IC_UNSET) ? JS_UNDEFINED
                                                         : w->holder->prop[w->slot].u.value;
                                hit = true;
                            }
                            if (likely(hit)) {
                                if (val >= QJS_WASM_RC_MIN_VAL)
                                    JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                                bool need_free_obj = (ins.op == WJIT_OP_GET_FIELD) &&
                                                     !(ins.s1 & QJS_WJIT_REG_BORROW);
                                if (need_free_obj && unlikely(--JS_REF_COUNT(r) <= 0)) {
                                    /* Store result first, then yield to free `obj`! */
                                    if (ins.dst & QJS_WJIT_REG_OVERWR) {
                                        /* Restore `r` RC and let helper handle rare double-free edge */
                                        JS_REF_COUNT(r)++;
                                        if (val >= QJS_WASM_RC_MIN_VAL)
                                            JS_REF_COUNT(JS_VALUE_GET_PTR(val))--;
                                        goto yield_get_field;
                                    }
                                    regs[ins.dst & QJS_WJIT_REG_MASK] = val;
                                    st->ir_pc = next_pc;
                                    st->action = WJIT_L1_ACT_FREE_REG_AND_CONT;
                                    st->val0 = obj;
                                    return QJS_WJIT_RET_HELPER;
                                }
                                L1_STORE_DST(ins.dst, val, next_pc);
                                pc = next_pc;
                                continue;
                            }
                        }
                    }
                }
            }
#endif
        yield_get_field:
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GET_FIELD;
            st->aux0 = ins.imm;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_PUT_FIELD: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue val = regs[ins.s2 & QJS_WJIT_REG_MASK];
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && js_property_ic_is_ptr(ic) &&
                           rt->property_ic_mode == 1)) {
                    uint32_t pos = QJS_WJIT_PCMAP_PC(pc_map[pc]) >> 2;
                    JSPropertyICSite *s = ic->map[pos];
                    if (likely(s != NULL && !s->megamorphic && s->primary.shape == r->shape &&
                               s->primary.kind == JS_IC_REPLACE)) {
                        JSValue old_v = r->prop[s->primary.slot].u.value;
                        if (!(old_v >= QJS_WASM_RC_MIN_VAL &&
                              JS_REF_COUNT(JS_VALUE_GET_PTR(old_v)) <= 1)) {
                            if (old_v >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(old_v))--;
                            r->prop[s->primary.slot].u.value = val;
                            if (!(ins.s1 & QJS_WJIT_REG_BORROW)) {
                                if (unlikely(--JS_REF_COUNT(r) <= 0)) {
                                    st->ir_pc = next_pc;
                                    st->action = WJIT_L1_ACT_FREE_REG_AND_CONT;
                                    st->val0 = obj;
                                    return QJS_WJIT_RET_HELPER;
                                }
                            }
                            pc = next_pc;
                            continue;
                        }
                    }
                }
            }
#endif
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_PUT_FIELD;
            st->aux0 = ins.imm;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->val1 = val;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_DEFINE_FIELD: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_PUT_FIELD;
            st->aux0 = ins.imm;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = regs[ins.s1 & QJS_WJIT_REG_MASK];
            st->val1 = regs[ins.s2 & QJS_WJIT_REG_MASK];
            return QJS_WJIT_RET_HELPER;
        }

        /* Arrays & TypedArrays */
        case WJIT_OP_GET_ARRAY_EL:
        case WJIT_OP_GET_ARRAY_EL2: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue iv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && (iv >> 32) == 0)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                uint32_t idx = (uint32_t)(int32_t)iv;
                uint32_t cid = p->class_id;
                if (likely(idx < p->u.array.count)) {
                    JSValue val;
                    bool hit = false;
                    if (likely(cid == JS_CLASS_ARRAY)) {
                        val = p->u.array.u.values[idx];
                        if (val >= QJS_WASM_RC_MIN_VAL)
                            JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                        hit = true;
                    } else if (cid == JS_CLASS_INT32_ARRAY) {
                        val = (JSValue)(uint32_t)p->u.array.u.int32_ptr[idx];
                        hit = true;
                    } else if (cid == JS_CLASS_UINT8_ARRAY || cid == JS_CLASS_UINT8C_ARRAY) {
                        val = (JSValue)(uint32_t)p->u.array.u.uint8_ptr[idx];
                        hit = true;
                    } else if (cid == JS_CLASS_FLOAT64_ARRAY) {
                        val = __JS_NewFloat64(p->u.array.u.double_ptr[idx]);
                        hit = true;
                    }
                    if (likely(hit)) {
                        bool free_obj =
                            (ins.op == WJIT_OP_GET_ARRAY_EL) && !(ins.s1 & QJS_WJIT_REG_BORROW);
                        if (free_obj && unlikely(--JS_REF_COUNT(p) <= 0)) {
                            JS_REF_COUNT(p)++;
                            if (val >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(val))--;
                            goto yield_array_get;
                        }
                        L1_STORE_DST(ins.dst, val, next_pc);
                        pc = next_pc;
                        continue;
                    }
                }
            }
        yield_array_get:
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_ARRAY_GET;
            st->aux0 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->val1 = iv;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_PUT_ARRAY_EL: {
            JSValue obj = regs[ins.dst & QJS_WJIT_REG_MASK];
            JSValue iv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue val = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely((iv >> 32) == 0 && JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                uint32_t idx = (uint32_t)(int32_t)iv;
                uint32_t cid = p->class_id;
                if (likely(idx < p->u.array.count)) {
                    bool hit = false;
                    if (likely(cid == JS_CLASS_ARRAY)) {
                        JSValue old_v = p->u.array.u.values[idx];
                        if (!(old_v >= QJS_WASM_RC_MIN_VAL &&
                              JS_REF_COUNT(JS_VALUE_GET_PTR(old_v)) <= 1)) {
                            if (old_v >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(old_v))--;
                            p->u.array.u.values[idx] = val;
                            hit = true;
                        }
                    } else if (cid == JS_CLASS_INT32_ARRAY && (val >> 32) == 0 &&
                               !typed_array_is_immutable(p)) {
                        p->u.array.u.int32_ptr[idx] = (int32_t)val;
                        hit = true;
                    } else if (cid == JS_CLASS_UINT8_ARRAY && (val >> 32) == 0 &&
                               !typed_array_is_immutable(p)) {
                        p->u.array.u.uint8_ptr[idx] = (uint8_t)(int32_t)val;
                        hit = true;
                    } else if (cid == JS_CLASS_FLOAT64_ARRAY && qjs_wasm_is_num(val) &&
                               !typed_array_is_immutable(p)) {
                        p->u.array.u.double_ptr[idx] = qjs_wasm_num_to_f64(val);
                        hit = true;
                    }
                    if (likely(hit)) {
                        if (!(ins.dst & QJS_WJIT_REG_BORROW))
                            L1_DEC_OR_YIELD_FREE(obj, next_pc);
                        pc = next_pc;
                        continue;
                    }
                }
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_ARRAY_PUT;
            st->aux0 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->val1 = iv;
            st->val2 = val;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_DEF_ARRAY_EL: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_ARRAY_PUT;
            st->aux0 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = regs[ins.dst & QJS_WJIT_REG_MASK];
            st->val1 = regs[ins.s1 & QJS_WJIT_REG_MASK];
            st->val2 = regs[ins.s2 & QJS_WJIT_REG_MASK];
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_GET_LENGTH: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t tag = (uint32_t)JS_VALUE_GET_TAG(obj);
            if (likely(tag == (uint32_t)JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                if (likely(p->class_id == JS_CLASS_ARRAY &&
                           !(get_shape_prop(p->shape)[0].flags & JS_PROP_TMASK))) {
                    JSValue lv = p->prop[0].u.value;
                    if (lv >= QJS_WASM_RC_MIN_VAL)
                        JS_REF_COUNT(JS_VALUE_GET_PTR(lv))++;
                    regs[ins.dst & QJS_WJIT_REG_MASK] = lv;
                    if (!(ins.s1 & QJS_WJIT_REG_BORROW))
                        L1_DEC_OR_YIELD_FREE(obj, next_pc);
                    pc = next_pc;
                    continue;
                }
            } else if (tag == (uint32_t)JS_TAG_STRING) {
                JSString *s = JS_VALUE_GET_STRING(obj);
                regs[ins.dst & QJS_WJIT_REG_MASK] = (JSValue)(uint32_t)s->len;
                if (!(ins.s1 & QJS_WJIT_REG_BORROW))
                    L1_DEC_OR_YIELD_FREE(obj, next_pc);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GET_FIELD;
            st->aux0 = JS_ATOM_length;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = 0;
            return QJS_WJIT_RET_HELPER;
        }

        case WJIT_OP_ARGS_LENGTH: {
            JSValue aobj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(aobj) != JS_TAG_OBJECT)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)wf->argc, next_pc);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_UNOP;
            st->aux0 = WJIT_OP_ARGS_LENGTH;
            st->aux1 = ins.imm;
            st->val0 = aobj;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_ARGS_GET: {
            JSValue aobj = regs[ins.s2 & QJS_WJIT_REG_MASK];
            JSValue iv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(aobj) != JS_TAG_OBJECT && (iv >> 32) == 0)) {
                uint32_t idx = (uint32_t)(int32_t)iv;
                if (likely(idx < (uint32_t)wf->argc)) {
                    JSValue val = wf->argv[idx];
                    if (val >= QJS_WASM_RC_MIN_VAL)
                        JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                    L1_STORE_DST(ins.dst, val, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_unop;
        }

        /* Calls & Array literal */
        case WJIT_OP_ARRAY_FROM:
        case WJIT_OP_CALL:
        case WJIT_OP_CALL_CTOR:
        case WJIT_OP_APPLY: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_CALL;
            st->aux0 = ins.imm;
            st->aux1 = ins.s1; /* base slot in st->regs */
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            return QJS_WJIT_RET_HELPER;
        }

        /* Control Flow */
        case WJIT_OP_JUMP: {
            uint32_t tpc = ins.imm & 0xffffu;
            if (tpc <= pc && unlikely(--ctx->interrupt_counter <= 0)) {
                st->ir_pc = tpc;
                st->action = WJIT_L1_ACT_POLL;
                st->aux0 = QJS_WJIT_PCMAP_PC(pc_map[tpc]);
                return QJS_WJIT_RET_HELPER;
            }
            pc = tpc;
            continue;
        }
        case WJIT_OP_BR_FALSE:
        case WJIT_OP_BR_TRUE: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t tag = (uint32_t)(a >> 32);
            int truthy;
            if (likely(tag <= (uint32_t)JS_TAG_UNDEFINED)) {
                truthy = ((int32_t)a != 0);
            } else if (tag == (uint32_t)JS_TAG_OBJECT && !JS_VALUE_GET_OBJ(a)->is_HTMLDDA) {
                truthy = 1;
                if (!(ins.s1 & QJS_WJIT_REG_BORROW)) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(a)) <= 0)) {
                        JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        goto yield_br_bool;
                    }
                }
            } else {
            yield_br_bool:
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_BR_BOOL;
                st->aux0 = (ins.op == WJIT_OP_BR_TRUE) ? 1u : 0u;
                st->aux1 = ins.imm & 0xffffu;
                st->val0 = a;
                st->dst_overwr = (ins.s1 & QJS_WJIT_REG_BORROW) ? 1 : 0;
                return QJS_WJIT_RET_HELPER;
            }
            bool take = (ins.op == WJIT_OP_BR_TRUE) ? (truthy != 0) : (truthy == 0);
            if (take) {
                uint32_t tpc = ins.imm & 0xffffu;
                if (tpc <= pc && unlikely(--ctx->interrupt_counter <= 0)) {
                    st->ir_pc = tpc;
                    st->action = WJIT_L1_ACT_POLL;
                    st->aux0 = QJS_WJIT_PCMAP_PC(pc_map[tpc]);
                    return QJS_WJIT_RET_HELPER;
                }
                pc = tpc;
            } else {
                pc = next_pc;
            }
            continue;
        }
        case WJIT_OP_BR_CMP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            uint32_t pm = pc_map[pc];
            int cond;
            if (likely(((a | bv) >> 32) == 0)) {
                int32_t ia = (int32_t)a, ib = (int32_t)bv;
                switch (ins.dst) {
                case WJIT_CMP_LT:
                    cond = ia < ib;
                    break;
                case WJIT_CMP_LTE:
                    cond = ia <= ib;
                    break;
                case WJIT_CMP_GT:
                    cond = ia > ib;
                    break;
                case WJIT_CMP_GTE:
                    cond = ia >= ib;
                    break;
                case WJIT_CMP_SEQ:
                case WJIT_CMP_EQ:
                    cond = ia == ib;
                    break;
                default:
                    cond = ia != ib;
                    break;
                }
            } else if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                double da = qjs_wasm_num_to_f64(a), db = qjs_wasm_num_to_f64(bv);
                switch (ins.dst) {
                case WJIT_CMP_LT:
                    cond = da < db;
                    break;
                case WJIT_CMP_LTE:
                    cond = da <= db;
                    break;
                case WJIT_CMP_GT:
                    cond = da > db;
                    break;
                case WJIT_CMP_GTE:
                    cond = da >= db;
                    break;
                case WJIT_CMP_SEQ:
                case WJIT_CMP_EQ:
                    cond = da == db;
                    break;
                default:
                    cond = da != db;
                    break;
                }
            } else if ((ins.dst == WJIT_CMP_SEQ || ins.dst == WJIT_CMP_SNEQ) &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_STRING &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_STRING &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_STRING_ROPE &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_STRING_ROPE &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_BIG_INT &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_BIG_INT &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_SHORT_BIG_INT &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_SHORT_BIG_INT) {
                if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(a)) <= 0)) {
                        JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        goto yield_brcmp_slow;
                    }
                }
                if (!(ins.s2 & QJS_WJIT_REG_BORROW) && bv >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(bv)) <= 0)) {
                        if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL)
                            JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        JS_REF_COUNT(JS_VALUE_GET_PTR(bv))++;
                        goto yield_brcmp_slow;
                    }
                }
                cond = (ins.dst == WJIT_CMP_SEQ) ? (a == bv) : (a != bv);
            } else {
            yield_brcmp_slow:;
                uint32_t fl = QJS_WJIT_PCMAP_FLAGS(pm);
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_BR_CMP;
                st->aux0 = (ins.imm & 0xffffu); /* target ir_pc */
                st->aux1 = ((uint32_t)b->byte_code_buf[QJS_WJIT_PCMAP_PC(pm)]) | (fl << 8);
                st->val0 = a;
                st->val1 = bv;
                return QJS_WJIT_RET_HELPER;
            }
            if (QJS_WJIT_PCMAP_FLAGS(pm) & QJS_WJIT_F_INVERT)
                cond = !cond;
            if (cond) {
                uint32_t tpc = ins.imm & 0xffffu;
                if (tpc <= pc && unlikely(--ctx->interrupt_counter <= 0)) {
                    st->ir_pc = tpc;
                    st->action = WJIT_L1_ACT_POLL;
                    st->aux0 = QJS_WJIT_PCMAP_PC(pc_map[tpc]);
                    return QJS_WJIT_RET_HELPER;
                }
                pc = tpc;
            } else {
                pc = next_pc;
            }
            continue;
        }
        case WJIT_OP_RET:
            wf->ret_val = regs[ins.s1 & QJS_WJIT_REG_MASK];
            st->ir_pc = pc;
            return QJS_WJIT_RET_DONE;
        case WJIT_OP_RET_UNDEF:
            wf->ret_val = JS_UNDEFINED;
            st->ir_pc = pc;
            return QJS_WJIT_RET_DONE;
        case WJIT_OP_DEBUGGER:
#ifdef QJS_DEBUGGER
            if (unlikely(qjs_debug_session_active(rt))) {
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_DEBUGGER;
                st->aux0 = ins.imm;
                return QJS_WJIT_RET_HELPER;
            }
#endif
            pc = next_pc;
            continue;
        case WJIT_OP_DEOPT:
        default:
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_NONE;
            st->aux0 = 0xffffffffu;
            return QJS_WJIT_RET_DEOPT;
        }

    yield_binop: {
        uint32_t fl = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
        st->ir_pc = pc;
        st->action = WJIT_L1_ACT_BINOP;
        st->aux0 = (ins.imm & 0xffu) | (fl << 8);
        st->val0 = regs[ins.s1 & QJS_WJIT_REG_MASK];
        st->val1 = regs[ins.s2 & QJS_WJIT_REG_MASK];
        st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
        st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
        return QJS_WJIT_RET_HELPER;
    }
    yield_unop: {
        uint32_t fl = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
        st->ir_pc = pc;
        st->action = WJIT_L1_ACT_UNOP;
        st->aux0 = (uint32_t)ins.op | (fl << 8);
        st->aux1 = ins.imm;
        st->val0 = regs[ins.s1 & QJS_WJIT_REG_MASK];
        st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
        st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
        return QJS_WJIT_RET_HELPER;
    }
    }
#undef L1_DEC_OR_YIELD_FREE
#undef L1_STORE_DST
}

static inline void qjs_wjit_sync_to_frame(QJSWasmFrame *wf, const QJSWjitFunc *fn,
                                          const JSValue *regs)
{
    for (uint8_t i = 0; i < fn->arg_count; i++)
        wf->arg_buf[i] = regs[i];
    for (uint8_t i = 0; i < fn->var_count; i++) {
        if (fn->elide_args_loc >= 0 && i == (uint8_t)fn->elide_args_loc &&
            JS_VALUE_GET_TAG(regs[fn->arg_count + i]) != JS_TAG_OBJECT)
            continue;
        wf->var_buf[i] = regs[fn->arg_count + i];
    }
}

static inline void qjs_wjit_load_from_frame(QJSWasmFrame *wf, const QJSWjitFunc *fn, JSValue *regs)
{
    for (uint8_t i = 0; i < fn->arg_count; i++)
        regs[i] = wf->arg_buf[i];
    for (uint8_t i = 0; i < fn->var_count; i++)
        regs[fn->arg_count + i] = wf->var_buf[i];
}

static __attribute__((noinline)) int qjs_wjit_run_l1(QJSWasmFrame *wf, QJSWjitFunc *fn,
                                                     uint32_t entry_pc_off)
{
    uint32_t start_ir = 0;
    uint32_t entry_depth = 0;
    if (unlikely(entry_pc_off != 0)) {
        bool found = false;
        for (uint16_t bi = 0; bi < fn->bb_count; bi++) {
            if (fn->bbs[bi].bc_start == entry_pc_off) {
                start_ir = fn->bbs[bi].ir_start;
                entry_depth = fn->bbs[bi].entry_depth;
                found = true;
                break;
            }
        }
        if (!found || (uint32_t)(wf->cur_sp - wf->stack_buf) != entry_depth)
            return -1;
        qjs_wjit_stat_osr_entries++;
    }
    qjs_wjit_stat_l1_entries++;

    QJSWjitL1State st;
    st.ir_pc = start_ir;
    st.action = WJIT_L1_ACT_NONE;
    st.aux0 = 0;
    qjs_wjit_load_from_frame(wf, fn, st.regs);
    for (uint32_t k = 0; k < entry_depth; k++)
        st.regs[fn->stack_base + k] = wf->stack_buf[k];

    for (;;) {
        int32_t ic_start = wf->ctx->interrupt_counter;
        int rc = qjs_wjit_exec_l1(wf, fn, &st);
        int32_t ic_delta = ic_start - wf->ctx->interrupt_counter;
        if (ic_delta > 0)
            fn->l1_work += (uint32_t)ic_delta;
        if (likely(rc == QJS_WJIT_RET_DONE)) {
            fn->l1_work += 8u;
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            uint32_t rem = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[st.ir_pc]);
            for (uint32_t k = 0; k < rem; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + rem;
            return QJS_WJIT_RET_DONE;
        }
        if (rc == QJS_WJIT_RET_DEOPT) {
            qjs_wjit_stat_deopts++;
            bool retire = unlikely(++fn->deopt_count > 64u && !qjs_wjit_is_force_all());
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            uint32_t pm = fn->pc_map[st.ir_pc];
            uint32_t d = (st.aux0 != 0xffffffffu && st.action == WJIT_L1_ACT_NONE && st.aux0 > 0)
                             ? st.aux0
                             : QJS_WJIT_PCMAP_DEPTH(pm);
            for (uint32_t k = 0; k < d; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + d;
            uint32_t dpc = QJS_WJIT_PCMAP_PC(pm);
            wf->cur_pc = wf->b->byte_code_buf + dpc;
            bool mat_ok = qjs_wjit_materialize_elided_args(wf, fn, dpc);
            if (unlikely(retire))
                qjs_wjit_retire_func(wf->rt, wf->b);
            return mat_ok ? QJS_WJIT_RET_DEOPT : QJS_WJIT_RET_EXC;
        }

        /* Handle helper call outside leaf loop */
        uint32_t ir_idx = st.ir_pc;
        if (st.action == WJIT_L1_ACT_FREE_OLD_AND_CONT ||
            st.action == WJIT_L1_ACT_FREE_REG_AND_CONT) {
            qjs_wjit_h_free_slow(wf, st.val0);
            continue;
        }
        if (st.action == WJIT_L1_ACT_POLL) {
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            int32_t prc = qjs_wjit_h_poll(wf, st.aux0);
            if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                uint32_t d = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[ir_idx]);
                for (uint32_t k = 0; k < d; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d;
                return QJS_WJIT_RET_EXC;
            }
            if (unlikely(prc == QJS_WJIT_RET_DEOPT || prc == QJS_WJIT_RET_DEBUG_DEOPT)) {
                qjs_wjit_stat_deopts++;
                bool retire = (prc == QJS_WJIT_RET_DEOPT &&
                               unlikely(++fn->deopt_count > 64u && !qjs_wjit_is_force_all()));
                uint32_t pm = fn->pc_map[ir_idx];
                uint32_t d = QJS_WJIT_PCMAP_DEPTH(pm);
                for (uint32_t k = 0; k < d; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d;
                uint32_t dpc = QJS_WJIT_PCMAP_PC(pm);
                wf->cur_pc = wf->b->byte_code_buf + dpc;
                bool mat_ok = qjs_wjit_materialize_elided_args(wf, fn, dpc);
                if (unlikely(retire))
                    qjs_wjit_retire_func(wf->rt, wf->b);
                return mat_ok ? (int)prc : QJS_WJIT_RET_EXC;
            }
#ifdef QJS_DEBUGGER
            qjs_wjit_load_from_frame(wf, fn, st.regs);
#endif
            continue;
        }

#ifdef QJS_DEBUGGER
        if (st.action == WJIT_L1_ACT_DEBUGGER) {
            uint32_t pm_dbg = fn->pc_map[ir_idx];
            uint32_t d_dbg = QJS_WJIT_PCMAP_DEPTH(pm_dbg);
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            int32_t prc = qjs_wjit_h_poll(wf, st.aux0 | 0x80000000u);
            if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                for (uint32_t k = 0; k < d_dbg; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d_dbg;
                return QJS_WJIT_RET_EXC;
            }
            if (unlikely(prc == QJS_WJIT_RET_DEBUG_DEOPT || prc == QJS_WJIT_RET_DEOPT)) {
                qjs_wjit_stat_deopts++;
                for (uint32_t k = 0; k < d_dbg; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d_dbg;
                wf->cur_pc = wf->b->byte_code_buf + st.aux0 + 1u;
                if (!qjs_wjit_materialize_elided_args(wf, fn, st.aux0 + 1u))
                    return QJS_WJIT_RET_EXC;
                return QJS_WJIT_RET_DEBUG_DEOPT;
            }
            qjs_wjit_load_from_frame(wf, fn, st.regs);
            st.ir_pc = ir_idx + 1u;
            continue;
        }
#endif

        uint32_t pm = fn->pc_map[ir_idx];
        uint32_t pc_off = QJS_WJIT_PCMAP_PC(pm);
#ifdef QJS_DEBUGGER
        if (fn->has_var_refs || st.action == WJIT_L1_ACT_CALL)
#else
        if (fn->has_var_refs)
#endif
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
        else if (fn->elide_args_loc >= 0 && st.action == WJIT_L1_ACT_UNOP &&
                 (st.aux0 & 0xffu) == WJIT_OP_ARGS_GET &&
                 JS_VALUE_GET_TAG(st.regs[fn->arg_count + fn->elide_args_loc]) == JS_TAG_OBJECT)
            wf->var_buf[fn->elide_args_loc] = st.regs[fn->arg_count + fn->elide_args_loc];

        if (st.action == WJIT_L1_ACT_CLOSE_LOC) {
            qjs_wjit_h_close_loc(wf, st.aux0);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            st.ir_pc = ir_idx + 1u;
            continue;
        }

        if (st.action == WJIT_L1_ACT_BR_CMP) {
            JSValue cv = qjs_wjit_h_binop(wf, pc_off, st.aux1, st.val0, st.val1);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(cv)))
                goto l1_exc;
            int cond = JS_VALUE_GET_INT(cv);
            if ((st.aux1 >> 8) & QJS_WJIT_F_INVERT)
                cond = !cond;
            if (cond) {
                uint32_t tpc = st.aux0;
                if (tpc <= ir_idx && unlikely(--wf->ctx->interrupt_counter <= 0)) {
                    qjs_wjit_sync_to_frame(wf, fn, st.regs);
                    int32_t prc = qjs_wjit_h_poll(wf, QJS_WJIT_PCMAP_PC(fn->pc_map[tpc]));
                    if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[tpc]);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        return QJS_WJIT_RET_EXC;
                    }
                    if (unlikely(prc == QJS_WJIT_RET_DEOPT || prc == QJS_WJIT_RET_DEBUG_DEOPT)) {
                        qjs_wjit_stat_deopts++;
                        uint32_t pm_t = fn->pc_map[tpc];
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(pm_t);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        uint32_t dpc_t = QJS_WJIT_PCMAP_PC(pm_t);
                        wf->cur_pc = wf->b->byte_code_buf + dpc_t;
                        if (!qjs_wjit_materialize_elided_args(wf, fn, dpc_t))
                            return QJS_WJIT_RET_EXC;
                        return (int)prc;
                    }
#ifdef QJS_DEBUGGER
                    qjs_wjit_load_from_frame(wf, fn, st.regs);
#endif
                }
                st.ir_pc = tpc;
            } else {
                st.ir_pc = ir_idx + 1u;
            }
            continue;
        }

        if (st.action == WJIT_L1_ACT_BR_BOOL) {
            uint32_t fl = st.dst_overwr ? (QJS_WJIT_F_BORROW_S1 << 8) : 0u;
            JSValue bv = qjs_wjit_h_unop(wf, pc_off, WJIT_OP_BR_TRUE | fl, st.val0, 0);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(bv)))
                goto l1_exc;
            int cond = JS_VALUE_GET_INT(bv);
            bool take = st.aux0 ? (cond != 0) : (cond == 0);
            if (take) {
                uint32_t tpc = st.aux1;
                if (tpc <= ir_idx && unlikely(--wf->ctx->interrupt_counter <= 0)) {
                    qjs_wjit_sync_to_frame(wf, fn, st.regs);
                    int32_t prc = qjs_wjit_h_poll(wf, QJS_WJIT_PCMAP_PC(fn->pc_map[tpc]));
                    if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[tpc]);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        return QJS_WJIT_RET_EXC;
                    }
                    if (unlikely(prc == QJS_WJIT_RET_DEOPT || prc == QJS_WJIT_RET_DEBUG_DEOPT)) {
                        qjs_wjit_stat_deopts++;
                        uint32_t pm_t = fn->pc_map[tpc];
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(pm_t);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        uint32_t dpc_t = QJS_WJIT_PCMAP_PC(pm_t);
                        wf->cur_pc = wf->b->byte_code_buf + dpc_t;
                        if (!qjs_wjit_materialize_elided_args(wf, fn, dpc_t))
                            return QJS_WJIT_RET_EXC;
                        return (int)prc;
                    }
#ifdef QJS_DEBUGGER
                    qjs_wjit_load_from_frame(wf, fn, st.regs);
#endif
                }
                st.ir_pc = tpc;
            } else {
                st.ir_pc = ir_idx + 1u;
            }
            continue;
        }

        if (st.action == WJIT_L1_ACT_PUT_FIELD) {
            JSValue rv =
                qjs_wjit_h_put_field(wf, pc_off | (st.aux1 << 16), st.aux0, st.val0, st.val1);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(rv)))
                goto l1_exc;
            st.ir_pc = ir_idx + 1u;
            continue;
        }

        if (st.action == WJIT_L1_ACT_ARRAY_PUT) {
            int32_t arc = qjs_wjit_h_array_put(wf, pc_off, st.aux0, st.val0, st.val1, st.val2);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(arc < 0))
                goto l1_exc;
            st.ir_pc = ir_idx + 1u;
            continue;
        }

        JSValue res;
        if (st.action == WJIT_L1_ACT_BINOP) {
            res = qjs_wjit_h_binop(wf, pc_off, st.aux0, st.val0, st.val1);
        } else if (st.action == WJIT_L1_ACT_UNOP) {
            res = qjs_wjit_h_unop(wf, pc_off, st.aux0, st.val0, (JSValue)st.aux1);
        } else if (st.action == WJIT_L1_ACT_GET_FIELD) {
            res = qjs_wjit_h_get_field(wf, pc_off, st.aux0, st.val0, (JSValue)st.aux1);
        } else if (st.action == WJIT_L1_ACT_ARRAY_GET) {
            res = qjs_wjit_h_array_get(wf, pc_off, st.aux0, st.val0, st.val1);
        } else if (st.action == WJIT_L1_ACT_GLOBAL) {
            res = qjs_wjit_h_global_op(wf, pc_off, st.aux0, (JSValue)st.aux1, st.val0);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(res)))
                goto l1_exc;
            if (st.dst_reg != 0xffu) {
                if (st.dst_overwr) {
                    JSValue old_v = st.regs[st.dst_reg];
                    st.regs[st.dst_reg] = res;
                    qjs_wasm_free_fast(wf->ctx, old_v);
                } else {
                    st.regs[st.dst_reg] = res;
                }
            }
            st.ir_pc = ir_idx + 1u;
            continue;
        } else {
            /* WJIT_L1_ACT_CALL */
            res = qjs_wjit_h_call(wf, pc_off, st.aux0, (JSValue)(uintptr_t)(&st.regs[st.aux1]), 0);
        }

#ifdef QJS_DEBUGGER
        if (fn->has_var_refs || st.action == WJIT_L1_ACT_CALL)
#else
        if (fn->has_var_refs)
#endif
            qjs_wjit_load_from_frame(wf, fn, st.regs);
        else if (fn->elide_args_loc >= 0 && st.action == WJIT_L1_ACT_UNOP &&
                 (st.aux0 & 0xffu) == WJIT_OP_ARGS_GET)
            st.regs[fn->arg_count + fn->elide_args_loc] = wf->var_buf[fn->elide_args_loc];
        if (unlikely(JS_IsException(res)))
            goto l1_exc;
        if (st.dst_reg != 0xffu) {
            if (st.action != WJIT_L1_ACT_CALL && st.dst_overwr) {
                JSValue old_v = st.regs[st.dst_reg];
                st.regs[st.dst_reg] = res;
                qjs_wasm_free_fast(wf->ctx, old_v);
            } else {
                st.regs[st.dst_reg] = res;
            }
        }
#ifdef QJS_DEBUGGER
        if (st.action == WJIT_L1_ACT_CALL && unlikely(!qjs_wasm_debug_inactive(wf->rt))) {
            uint32_t next_bc = pc_off + ((st.aux0 >> 24) & 0xffu);
            uint32_t next_d = (st.aux1 - fn->stack_base) + 1u;
            qjs_wjit_stat_deopts++;
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            for (uint32_t k = 0; k < next_d; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + next_d;
            wf->cur_pc = wf->b->byte_code_buf + next_bc;
            if (!qjs_wjit_materialize_elided_args(wf, fn, next_bc))
                return QJS_WJIT_RET_EXC;
            return QJS_WJIT_RET_DEBUG_DEOPT;
        }
#endif
        st.ir_pc = ir_idx + 1u;
        continue;

    l1_exc:
        qjs_wjit_sync_to_frame(wf, fn, st.regs);
        {
            uint32_t d = QJS_WJIT_PCMAP_DEPTH(pm);
            for (uint32_t k = 0; k < d; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + d;
            wf->cur_pc = wf->sf->cur_pc ? wf->sf->cur_pc : (wf->b->byte_code_buf + pc_off + 1);
            return QJS_WJIT_RET_EXC;
        }
    }
}
