/* QuickJS-Turbo WASM-JIT Submodule: Slow-Path C Runtime Helpers */
static __attribute__((noinline)) int32_t qjs_wjit_h_poll(QJSWasmFrame *wf, uint32_t pc_off)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    int32_t rc = 0;
#ifdef QJS_DEBUGGER
    QJSDebugFrame tmp_df;
    bool pushed_df = false;
    if (unlikely(qjs_debug_session_active(wf->rt))) {
        QJSWasmJitRuntime *djrt = qjs_wjit_find_rt(wf->rt);
        if (djrt && b->wjit_state >= QJS_WJIT_L1 && b->wjit_slot < djrt->funcs_used) {
            const QJSWjitFunc *dfn = djrt->funcs[b->wjit_slot];
            if (dfn && dfn->elide_args_loc >= 0) {
                if (!qjs_wjit_materialize_elided_args(wf, dfn, pc_off & 0x7fffffffu)) {
                    wf->cur_pc = b->byte_code_buf + (pc_off & 0x7fffffffu);
                    return QJS_WJIT_RET_EXC;
                }
            }
        }
    }
    if (unlikely(qjs_debug_session_active(wf->rt)) &&
        qjs_dbg_find_debug_frame(wf->rt, wf->sf) == NULL) {
        uint8_t ro =
            (wf->caller_wf == NULL && wf->arg_allocated_size == 0 && b->arg_count > 0) ? 1u : 0u;
        qjs_debug_push_frame(wf->rt, &tmp_df, wf->sf, b, wf->stack_buf, &wf->cur_sp, &wf->cur_pc,
                             wf->this_obj, ro);
        pushed_df = true;
    }
    if (unlikely((pc_off & 0x80000000u) != 0u)) {
        uint32_t nop_off = pc_off & 0x7fffffffu;
        uint8_t *next_pc = b->byte_code_buf + nop_off + 1u;
        wf->sf->cur_pc = next_pc;
        if (unlikely(qjs_debug_on_fast_debugger_stmt(ctx, wf->sf, b, nop_off) != 0)) {
            wf->cur_pc = next_pc;
            rc = QJS_WJIT_RET_EXC;
        } else if (unlikely(!qjs_wasm_debug_inactive(wf->rt))) {
            rc = QJS_WJIT_RET_DEBUG_DEOPT;
        }
        if (pushed_df)
            qjs_debug_pop_frame(wf->rt, &tmp_df, rc == QJS_WJIT_RET_EXC, false);
        return rc;
    }
#endif
    uint8_t *poll_pc = b->byte_code_buf + pc_off;
    if (poll_pc < b->byte_code_buf + b->byte_code_len)
        poll_pc++;
    wf->sf->cur_pc = poll_pc;
    if (unlikely(js_poll_interrupts(ctx) != 0)) {
        wf->cur_pc = poll_pc;
        rc = QJS_WJIT_RET_EXC;
    } else if (unlikely(!qjs_wasm_debug_inactive(wf->rt))) {
        rc = QJS_WJIT_RET_DEBUG_DEOPT;
    }
#ifdef QJS_DEBUGGER
    if (pushed_df)
        qjs_debug_pop_frame(wf->rt, &tmp_df, rc == QJS_WJIT_RET_EXC, false);
#endif
    return rc;
}

static __attribute__((noinline)) int32_t qjs_wjit_h_close_loc(QJSWasmFrame *wf, uint32_t loc_idx)
{
    if (wf->sf->var_ref_count != 0 && wf->sf->var_refs && wf->b->vardefs)
        close_lexical_var(wf->ctx, wf->b, wf->sf, (int)loc_idx);
    return 0;
}

static __attribute__((noinline)) void qjs_wjit_h_free_slow(QJSWasmFrame *wf, JSValue val)
{
    js_free_value_rt(wf->rt, val);
}

static __attribute__((noinline)) JSValue qjs_wjit_h_binop(QJSWasmFrame *wf, uint32_t pc_off,
                                                          uint32_t op_and_flags, JSValue a,
                                                          JSValue b_val)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    uint32_t js_op = op_and_flags & 0xffu;
    uint32_t flags = (op_and_flags >> 8) & 0xffu;
    wf->sf->cur_pc =
        b->byte_code_buf + (pc_off < (uint32_t)b->byte_code_len ? pc_off + 1u : pc_off);

    if (js_op == OP_add && JS_VALUE_GET_TAG(a) == JS_TAG_STRING &&
        JS_VALUE_GET_TAG(b_val) == JS_TAG_STRING) {
        JSValue lhs = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        JSValue rhs = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(b_val) : b_val;
        JSValue res = JS_ConcatString(ctx, lhs, rhs);
        return res;
    }

    JSValue tmp[2];
    tmp[0] = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
    tmp[1] = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(b_val) : b_val;

    switch (js_op) {
    case 0xf1u:
    case 0xf2u:
    case 0xf3u: {
        OPCodeEnum base_op = (js_op == 0xf1u) ? OP_add : (js_op == 0xf2u) ? OP_sub : OP_mul;
        if (base_op == OP_add) {
            if (unlikely(js_add_slow(ctx, tmp + 2) != 0))
                return JS_EXCEPTION;
        } else {
            if (unlikely(js_binary_arith_slow(ctx, tmp + 2, base_op) != 0))
                return JS_EXCEPTION;
        }
        int32_t r32 = 0;
        if (unlikely(JS_ToInt32Free(ctx, &r32, tmp[0]) != 0))
            return JS_EXCEPTION;
        return (JSValue)(uint32_t)r32;
    }
    case OP_add:
        if (unlikely(js_add_slow(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_sub:
    case OP_mul:
    case OP_div:
    case OP_mod:
    case OP_pow:
        if (unlikely(js_binary_arith_slow(ctx, tmp + 2, (OPCodeEnum)js_op) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_shl:
    case OP_sar:
    case OP_and:
    case OP_or:
    case OP_xor:
        if (unlikely(js_binary_logic_slow(ctx, tmp + 2, (OPCodeEnum)js_op) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_shr:
        if (unlikely(js_shr_slow(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_lt:
    case OP_lte:
    case OP_gt:
    case OP_gte:
        if (unlikely(js_relational_slow(ctx, tmp + 2, (OPCodeEnum)js_op) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_eq:
    case OP_neq:
        if (unlikely(js_eq_slow(ctx, tmp + 2, js_op == OP_neq) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_strict_eq:
    case OP_strict_neq:
        js_strict_eq_slow(ctx, tmp + 2, js_op == OP_strict_neq);
        return tmp[0];
    case OP_in:
        if (unlikely(js_operator_in(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_instanceof:
        if (unlikely(js_operator_instanceof(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    default:
        qjs_wasm_free_fast(ctx, tmp[0]);
        qjs_wasm_free_fast(ctx, tmp[1]);
        return JS_ThrowInternalError(ctx, "wjit binop %u", js_op);
    }
}

static __attribute__((noinline)) JSValue qjs_wjit_h_unop(QJSWasmFrame *wf, uint32_t pc_off,
                                                         uint32_t op_and_flags, JSValue a,
                                                         JSValue imm_val)
{
    JSContext *ctx = wf->ctx;
    JSRuntime *rt = wf->rt;
    JSFunctionBytecode *b = wf->b;
    uint32_t wop = op_and_flags & 0xffu;
    uint32_t flags = (op_and_flags >> 8) & 0xffu;
    uint32_t imm = (uint32_t)imm_val;
    wf->sf->cur_pc =
        b->byte_code_buf + (pc_off < (uint32_t)b->byte_code_len ? pc_off + 1u : pc_off);

    switch (wop) {
    case WJIT_OP_NEW_OBJECT:
        return JS_NewObject(ctx);
    case WJIT_OP_FCLOSURE: {
        if (imm >= (uint32_t)b->cpool_count)
            return JS_EXCEPTION;
        return js_closure(ctx, qjs_wasm_dup_fast(b->cpool[imm]), wf->var_refs, wf->sf);
    }
    case WJIT_OP_SPECIAL_OBJ: {
        if (imm == OP_SPECIAL_OBJECT_THIS_FUNC)
            return qjs_wasm_dup_fast(wf->sf->cur_func);
        if (imm == OP_SPECIAL_OBJECT_NEW_TARGET)
            return qjs_wasm_dup_fast(wf->new_target);
        if (imm == OP_SPECIAL_OBJECT_ARGUMENTS)
            return js_build_arguments(ctx, wf->argc, wf->argv);
        if (imm == OP_SPECIAL_OBJECT_HOME_OBJECT) {
            JSObject *ho = JS_VALUE_GET_OBJ(wf->func_obj)->u.func.home_object;
            return ho ? qjs_wasm_dup_fast(JS_MKPTR(JS_TAG_OBJECT, ho)) : JS_UNDEFINED;
        }
        return JS_ThrowInternalError(ctx, "unsupported special_object %u", imm);
    }
    case WJIT_OP_ARGS_LENGTH: {
        if (likely(JS_VALUE_GET_TAG(a) == JS_TAG_OBJECT))
            return JS_GetProperty(ctx, a, JS_ATOM_length);
        return qjs_wasm_box_int(wf->argc);
    }
    case WJIT_OP_ARGS_GET: {
        uint32_t aloc = imm & 0xffffu;
        bool is_mapped = ((imm >> 16) & 1u) != 0;
        bool borrowed = (flags & QJS_WJIT_F_BORROW_S1) != 0;
        bool has_cached = (aloc < (uint32_t)b->var_count && wf->var_buf &&
                           JS_VALUE_GET_TAG(wf->var_buf[aloc]) == JS_TAG_OBJECT);
        if (!has_cached) {
            if (JS_VALUE_GET_TAG(a) == JS_TAG_INT) {
                int32_t k = JS_VALUE_GET_INT(a);
                if ((uint32_t)k < (uint32_t)wf->argc)
                    return qjs_wasm_dup_fast(wf->argv[k]);
            }
            JSAtom atom = JS_ValueToAtom(ctx, a);
            if (!borrowed)
                qjs_wasm_free_fast(ctx, a);
            if (unlikely(atom == JS_ATOM_NULL))
                return JS_EXCEPTION;
            if (likely(qjs_wjit_object_proto_has_no_user_accessors(ctx))) {
                JSValue res = JS_UNDEFINED;
                if (__JS_AtomIsTaggedInt(atom)) {
                    uint32_t k = __JS_AtomToUInt32(atom);
                    if (k < (uint32_t)wf->argc) {
                        res = qjs_wasm_dup_fast(wf->argv[k]);
                        JS_FreeAtom(ctx, atom);
                        return res;
                    }
                } else if (atom == JS_ATOM_length) {
                    JS_FreeAtom(ctx, atom);
                    return qjs_wasm_box_int(wf->argc);
                } else if (atom == JS_ATOM_callee) {
                    JS_FreeAtom(ctx, atom);
                    if (is_mapped)
                        return qjs_wasm_dup_fast(wf->func_obj);
                    return JS_ThrowTypeError(ctx, "invalid property access");
                } else if (atom == JS_ATOM_Symbol_iterator) {
                    JS_FreeAtom(ctx, atom);
                    return qjs_wasm_dup_fast(ctx->array_proto_values);
                }
                JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, op, atom);
                if (prs) {
                    uint8_t tm = prs->flags & JS_PROP_TMASK;
                    if (tm == JS_PROP_GETSET) {
                        res = pr->u.getset.getter
                                  ? qjs_wasm_dup_fast(ctx->class_proto[JS_CLASS_OBJECT])
                                  : JS_UNDEFINED;
                    } else if (tm == JS_PROP_AUTOINIT) {
                        res = JS_GetProperty(ctx, ctx->class_proto[JS_CLASS_OBJECT], atom);
                        JS_FreeAtom(ctx, atom);
                        return res;
                    } else {
                        res = qjs_wasm_dup_fast(pr->u.value);
                    }
                }
                JS_FreeAtom(ctx, atom);
                return res;
            }
            if (JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]))
                qjs_wjit_invalidate_elided_args(
                    ctx, JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]));
            JSValue aobj = is_mapped ? js_build_mapped_arguments(ctx, wf->argc, wf->argv, wf->sf,
                                                                 min_int(wf->argc, b->arg_count))
                                     : js_build_arguments(ctx, wf->argc, wf->argv);
            if (unlikely(JS_IsException(aobj))) {
                JS_FreeAtom(ctx, atom);
                return JS_EXCEPTION;
            }
            bool cached = false;
            if (aloc < (uint32_t)b->var_count && wf->var_buf) {
                qjs_wasm_free_fast(ctx, wf->var_buf[aloc]);
                wf->var_buf[aloc] = aobj;
                cached = true;
            }
            JSValue res = JS_GetProperty(ctx, aobj, atom);
            JS_FreeAtom(ctx, atom);
            if (!cached)
                qjs_wasm_free_fast(ctx, aobj);
            return res;
        }
        JSValue aobj = wf->var_buf[aloc];
        JSAtom atom = JS_ValueToAtom(ctx, a);
        if (!borrowed)
            qjs_wasm_free_fast(ctx, a);
        if (unlikely(atom == JS_ATOM_NULL))
            return JS_EXCEPTION;
        JSValue res = JS_GetProperty(ctx, aobj, atom);
        JS_FreeAtom(ctx, atom);
        return res;
    }
    case WJIT_OP_PUT_LOC_CHK:
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        /* fall through */
    case WJIT_OP_GET_LOC_CHK:
        return JS_ThrowReferenceErrorUninitialized(
            ctx, b->vardefs ? b->vardefs[b->arg_count + imm].var_name : JS_ATOM_empty_string);
    case WJIT_OP_PUT_VAR_REF:
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        /* fall through */
    case WJIT_OP_GET_VAR_REF:
        return JS_ThrowReferenceErrorUninitialized(
            ctx, b->closure_var ? b->closure_var[imm].var_name : JS_ATOM_empty_string);
    case WJIT_OP_TYPEOF: {
        JSAtom atom = js_operator_typeof(ctx, a);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        JSAtomStruct *ap = rt->atom_array[atom];
        JS_REF_COUNT(ap)++;
        return JS_MKPTR(JS_TAG_STRING, ap);
    }
    case WJIT_OP_TYPEOF_IS_UNDEF: {
        int res = (js_operator_typeof(ctx, a) == JS_ATOM_undefined);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return JS_MKVAL(JS_TAG_BOOL, res);
    }
    case WJIT_OP_TYPEOF_IS_FUNC: {
        int res = (js_operator_typeof(ctx, a) == JS_ATOM_function);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return JS_MKVAL(JS_TAG_BOOL, res);
    }
    case WJIT_OP_LNOT: {
        JSValue v = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        int res = qjs_wasm_to_bool_free(ctx, v);
        return JS_MKVAL(JS_TAG_BOOL, res ? 0 : 1);
    }
    case WJIT_OP_BR_TRUE: {
        JSValue v = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        int res = qjs_wasm_to_bool_free(ctx, v);
        return JS_MKVAL(JS_TAG_BOOL, res ? 1 : 0);
    }
    case WJIT_OP_TO_OBJECT: {
        JSValue v = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        return JS_ToObjectFree(ctx, v);
    }
    case WJIT_OP_CHECK_OBJ: {
        if (unlikely(JS_IsUndefined(a) || JS_IsNull(a))) {
            if (!(flags & QJS_WJIT_F_BORROW_S1))
                qjs_wasm_free_fast(ctx, a);
            return JS_ThrowTypeError(ctx, "cannot convert null or undefined to object");
        }
        return (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
    }
    case WJIT_OP_TO_PROPKEY: {
        uint32_t kt = (uint32_t)JS_VALUE_GET_TAG(a);
        if (kt == JS_TAG_INT || kt == JS_TAG_STRING || kt == JS_TAG_SYMBOL)
            return (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        JSValue res = JS_ToPropertyKey(ctx, a);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return res;
    }
    case WJIT_OP_NOT: {
        JSValue tmp = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        if (unlikely(js_not_slow(ctx, &tmp + 1) != 0))
            return JS_EXCEPTION;
        return tmp;
    }
    case WJIT_OP_PLUS: {
        JSValue tmp = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        if (imm == OP_post_inc || imm == OP_post_dec)
            return JS_ToNumericFree(ctx, tmp);
        if (unlikely(js_unary_arith_slow(ctx, &tmp + 1, OP_plus) != 0))
            return JS_EXCEPTION;
        return tmp;
    }
    case WJIT_OP_NEG:
    case WJIT_OP_INC:
    case WJIT_OP_DEC: {
        OPCodeEnum jop = (wop == WJIT_OP_NEG) ? OP_neg : (wop == WJIT_OP_INC) ? OP_inc : OP_dec;
        JSValue tmp = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        if (unlikely(js_unary_arith_slow(ctx, &tmp + 1, jop) != 0))
            return JS_EXCEPTION;
        return tmp;
    }
    default:
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return JS_EXCEPTION;
    }
}

static __attribute__((noinline)) JSValue qjs_wjit_h_get_field(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t atom, JSValue obj,
                                                              JSValue flags_u64)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    uint32_t flags = (uint32_t)flags_u64;
    if (atom == JS_ATOM_length && !(flags & QJS_WJIT_F_KEEP_OBJ) &&
        b->byte_code_buf[pc_off] == OP_get_length) {
        wf->sf->cur_pc = b->byte_code_buf + pc_off + 1;
        JSValue val = JS_GetProperty(ctx, obj, JS_ATOM_length);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, obj);
        return val;
    }
    JSValue val = qjs_wasm_get_field_miss(ctx, b, wf->sf, b->byte_code_buf + pc_off, obj, atom);
    if (!(flags & (QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_KEEP_OBJ)))
        qjs_wasm_free_fast(ctx, obj);
    return val;
}

static __attribute__((noinline)) JSValue qjs_wjit_h_put_field(QJSWasmFrame *wf,
                                                              uint32_t pc_and_flags, uint32_t atom,
                                                              JSValue obj, JSValue val)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    uint32_t pc_off = pc_and_flags & 0xffffu;
    uint32_t flags = (pc_and_flags >> 16) & 0xffu;
    int ret;
    if (flags & QJS_WJIT_F_KEEP_OBJ) {
        ret = qjs_wasm_define_field_miss(ctx, b, wf->sf, b->byte_code_buf + pc_off, obj, atom, val);
    } else {
        ret = qjs_wasm_put_field_miss(ctx, b, wf->sf, b->byte_code_buf + pc_off, obj, atom, val);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, obj);
    }
    return (ret < 0) ? JS_EXCEPTION : JS_UNDEFINED;
}

static __attribute__((noinline)) JSValue qjs_wjit_h_array_get(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t flags, JSValue obj,
                                                              JSValue idx_val)
{
    JSContext *ctx = wf->ctx;
    wf->sf->cur_pc = wf->b->byte_code_buf + pc_off + 1;
    JSValue iv = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(idx_val) : idx_val;
    JSValue val = JS_GetPropertyValue(ctx, obj, iv);
    if (!(flags & (QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_KEEP_OBJ)))
        qjs_wasm_free_fast(ctx, obj);
    return val;
}

static __attribute__((noinline)) int32_t qjs_wjit_h_array_put(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t flags, JSValue obj,
                                                              JSValue idx_val, JSValue val)
{
    JSContext *ctx = wf->ctx;
    wf->sf->cur_pc = wf->b->byte_code_buf + pc_off + 1;
    if (flags & QJS_WJIT_F_KEEP_OBJ) {
        JSValue iv = qjs_wasm_dup_fast(idx_val);
        int ret = JS_DefinePropertyValueValue(ctx, obj, iv, val, JS_PROP_C_W_E | JS_PROP_THROW);
        if (!(flags & QJS_WJIT_F_BORROW_S2))
            qjs_wasm_free_fast(ctx, idx_val);
#ifdef QJS_HAS_DYN_TRANS_SHAPE_CACHE
        if (ret >= 0 && JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
            JS_VALUE_GET_OBJ(obj)->class_id == JS_CLASS_OBJECT)
            qjs_retain_dyn_trans_shape(ctx, JS_VALUE_GET_OBJ(obj)->shape);
#endif
        return (ret < 0) ? -1 : 0;
    }
    JSValue iv = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(idx_val) : idx_val;
    int ret = JS_SetPropertyValue(ctx, obj, iv, val, JS_PROP_THROW_STRICT);
    if (!(flags & QJS_WJIT_F_BORROW_S1))
        qjs_wasm_free_fast(ctx, obj);
    return (ret < 0) ? -1 : 0;
}

static __attribute__((noinline)) JSValue qjs_wjit_h_global_op(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t op_and_flags,
                                                              JSValue atom_u64, JSValue val)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    JSAtom atom = (JSAtom)atom_u64;
    uint32_t wop = op_and_flags & 0xffu;
    uint32_t sub = (op_and_flags >> 8) & 0xffu;
    const uint8_t *op_pc = b->byte_code_buf + pc_off;
    wf->sf->cur_pc = (uint8_t *)(op_pc + 5);

    if (wop == WJIT_OP_GET_GLOBAL) {
#ifdef QJS_PROPERTY_IC
        return js_global_binding_cell_get(ctx, b, op_pc + 1, atom, sub == 0);
#else
        return JS_GetGlobalVar(ctx, atom, sub == 0);
#endif
    }
    /* WJIT_OP_PUT_GLOBAL: consumes `val` (or dups if borrowed) */
    JSValue v_owned = (op_and_flags & (QJS_WJIT_F_BORROW_S1 << 16)) ? qjs_wasm_dup_fast(val) : val;
    int r = JS_SetGlobalVar(ctx, atom, v_owned, (int)sub);
    return (r < 0) ? JS_EXCEPTION : JS_UNDEFINED;
}

/* Execute a single JS/C function call, constructor call, apply, or array_from.
 * `base_ptr` points to contiguous owned JSValues `[ (this_obj,) fn, arg0..arg_{argc-1} ]`
 * in either Layer 1's `regs[]` or Layer 2's `wf->stack_buf[]`.
 * On success: frees all `total_slots` in `base_ptr` and returns owned `ret_val`.
 * On exception: leaves `base_ptr[0..total_slots-1]` intact so exception unwinding frees them
 * once (except `OP_array_from` where `JS_NewArrayFrom` already freed `base_ptr[0..argc-1]`,
 * in which case `base_ptr` slots are cleared to `JS_UNDEFINED`!).
 */
static __attribute__((noinline)) int qjs_wjit_enter(QJSWasmFrame *wf, uint32_t entry_pc_off);

static __attribute__((noinline)) JSValue qjs_wjit_h_call(QJSWasmFrame *wf, uint32_t pc_off,
                                                         uint32_t desc, JSValue base_ptr_u64,
                                                         JSValue extra_u64)
{
    (void)extra_u64;
    JSRuntime *rt = wf->rt;
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    JSValue *slots = (JSValue *)(uintptr_t)(uint32_t)base_ptr_u64;
    uint32_t kind = desc & 0xffu;
    uint32_t call_argc = (desc >> 8) & 0xffffu;
    uint32_t resume_len = (desc >> 24) & 0xffu;
    wf->sf->cur_pc = b->byte_code_buf + pc_off + resume_len;

    if (kind == WJIT_OP_ARRAY_FROM) {
        JSValue arr = JS_NewArrayFrom(ctx, (int)call_argc, slots);
        /* JS_NewArrayFrom always takes ownership of slots[0..call_argc-1]. */
        for (uint32_t i = 0; i < call_argc; i++)
            slots[i] = JS_UNDEFINED;
        return arr;
    }

    if (kind == WJIT_OP_CALL_CTOR) {
        JSValue *cargv = slots + 2;
        JSValue rv = JS_CallConstructorInternal(ctx, slots[0], slots[1], (int)call_argc,
                                                call_argc ? vc(cargv) : NULL, 0);
        if (unlikely(JS_IsException(rv)))
            return JS_EXCEPTION;
        uint32_t tot = call_argc + 2u;
        for (uint32_t i = 0; i < tot; i++)
            qjs_wasm_free_fast(ctx, slots[i]);
        return rv;
    }

    if (kind == WJIT_OP_APPLY) {
        /* slots[0] = func, slots[1] = this_arg, slots[2] = array_arg, call_argc = magic */
        JSValue rv = js_function_apply(ctx, slots[0], 2, vc(slots + 1), (int)call_argc);
        if (unlikely(JS_IsException(rv)))
            return JS_EXCEPTION;
        qjs_wasm_free_fast(ctx, slots[0]);
        qjs_wasm_free_fast(ctx, slots[1]);
        qjs_wasm_free_fast(ctx, slots[2]);
        return rv;
    }

    /* WJIT_OP_CALL (normal or method) */
    bool is_method = (desc & 0x80u) != 0;
    JSValue call_this = is_method ? slots[0] : JS_UNDEFINED;
    JSValue fn = is_method ? slots[1] : slots[0];
    JSValue *cargv = slots + (is_method ? 2u : 1u);
    uint32_t free_count = call_argc + (is_method ? 2u : 1u);
    JSValue rv;

    if (likely(JS_VALUE_GET_TAG(fn) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(fn);
        uint32_t cid = p->class_id;
        if (cid == JS_CLASS_C_FUNCTION && likely(ctx->interrupt_counter > 1)) {
            if (p->u.cfunc.cproto == JS_CFUNC_generic &&
                p->u.cfunc.c_function.generic == js_function_call &&
                JS_VALUE_GET_TAG(call_this) == JS_TAG_OBJECT && qjs_wasm_debug_inactive(rt)) {
                JSObject *tp = JS_VALUE_GET_OBJ(call_this);
                if (likely(tp->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                    JSFunctionBytecode *tcb = tp->u.func.function_bytecode;
                    if (likely(tcb->func_kind == JS_FUNC_NORMAL)) {
                        fn = call_this;
                        p = tp;
                        cid = JS_CLASS_BYTECODE_FUNCTION;
                        if (call_argc > 0) {
                            call_this = cargv[0];
                            cargv++;
                            call_argc--;
                        } else {
                            call_this = JS_UNDEFINED;
                        }
                        goto wjit_call_bc_fn;
                    }
                }
            }
            ctx->interrupt_counter--;
            rv = js_call_c_function(ctx, fn, call_this, (int)call_argc,
                                    call_argc ? vc(cargv) : NULL, 0);
            goto finish_call;
        }
        if (likely(cid == JS_CLASS_BYTECODE_FUNCTION)) {
        wjit_call_bc_fn:;
            JSFunctionBytecode *cb = p->u.func.function_bytecode;
            if (unlikely(!cb->byte_code_buf && cb->lazy_state)) {
                if (unlikely(qjs_lazy_materialize_func(ctx, cb) < 0))
                    return JS_EXCEPTION;
            }
            if (likely(cb->func_kind == JS_FUNC_NORMAL && cb->byte_code_buf != NULL &&
                       ctx->interrupt_counter > 1 && qjs_wasm_debug_inactive(rt)
#ifdef QJS_DEBUGGER
                       && !qjs_debug_session_active(rt)
#endif
                           )) {
                if (unlikely(qjs_wasm_arena_ptr == NULL))
                    qjs_wasm_arena_ptr = qjs_wasm_arena_buf;
#ifdef QJS_DEBUGGER
                int arg_alloc =
                    ((int)call_argc < cb->arg_count || unlikely(qjs_debug_session_active(rt)))
                        ? max_int((int)call_argc, cb->arg_count)
                        : 0;
#else
                int arg_alloc = ((int)call_argc < cb->arg_count) ? cb->arg_count : 0;
#endif
                size_t wf_b = (sizeof(QJSWasmFrame) + 7u) & ~7u;
                size_t sf_b = (sizeof(JSStackFrame) + 7u) & ~7u;
                size_t vl_b =
                    sizeof(JSValue) * (size_t)(arg_alloc + cb->var_count + cb->stack_size);
                size_t rf_b = ((sizeof(JSVarRef *) * (size_t)cb->var_ref_count) + 7u) & ~7u;
                size_t tot = wf_b + sf_b + vl_b + rf_b;
                uint8_t *mark = qjs_wasm_arena_ptr;
                size_t arena_used = (size_t)(mark - qjs_wasm_arena_buf) + tot;
                if (unlikely(js_check_stack_overflow(rt, 4096) ||
                             (rt->stack_size != 0 && arena_used > rt->stack_size))) {
                    return JS_ThrowStackOverflow(ctx);
                }
                if (likely(tot <= (size_t)((qjs_wasm_arena_buf + QJS_WASM_ARENA_BYTES) - mark))) {
                    ctx->interrupt_counter--;
                    qjs_wasm_arena_ptr = mark + tot;
                    QJSWasmFrame *cwf = (QJSWasmFrame *)mark;
                    JSStackFrame *csf = (JSStackFrame *)(mark + wf_b);
                    JSValue *lbuf = (JSValue *)(mark + wf_b + sf_b);
                    JSValue *abuf = cargv;
                    if (unlikely(arg_alloc != 0)) {
                        int k;
                        abuf = lbuf;
                        for (k = 0; k < (int)call_argc; k++)
                            abuf[k] = qjs_wasm_dup_fast(cargv[k]);
                        for (; k < arg_alloc; k++)
                            abuf[k] = JS_UNDEFINED;
                    }
                    JSValue *vbuf = lbuf + arg_alloc;
                    for (int k = 0; k < cb->var_count; k++)
                        vbuf[k] = JS_UNDEFINED;
                    JSValue *sbuf = vbuf + cb->var_count;
                    JSVarRef **vrefs = (JSVarRef **)(sbuf + cb->stack_size);
                    for (int k = 0; k < cb->var_ref_count; k++)
                        vrefs[k] = NULL;

                    csf->prev_frame = rt->current_stack_frame;
                    csf->cur_func = unsafe_unconst(fn);
                    csf->arg_buf = abuf;
                    csf->var_buf = vbuf;
                    csf->var_refs = vrefs;
                    csf->cur_pc = NULL;
                    csf->cur_sp = NULL;
                    csf->cur_gc_obj = NULL;
                    csf->arg_count = arg_alloc ? arg_alloc : (int)call_argc;
                    csf->var_ref_count = cb->var_ref_count;
                    csf->is_strict_mode = cb->is_strict_mode;
                    csf->is_constructor = 0;
                    rt->current_stack_frame = csf;

                    cwf->rt = rt;
                    cwf->ctx = cb->realm;
                    cwf->caller_ctx = ctx;
                    cwf->b = cb;
                    cwf->sf = csf;
                    cwf->local_buf = lbuf;
                    cwf->stack_buf = sbuf;
                    cwf->var_buf = vbuf;
                    cwf->arg_buf = abuf;
                    cwf->var_refs = p->u.func.var_refs;
                    cwf->argv = call_argc ? vc(cargv) : NULL;
                    cwf->func_obj = fn;
                    cwf->this_obj = call_this;
                    cwf->new_target = JS_UNDEFINED;
                    cwf->ret_val = JS_UNDEFINED;
                    cwf->argc = (int)call_argc;
                    cwf->flags = 0;
                    cwf->arg_allocated_size = arg_alloc;
                    cwf->cur_pc = cb->byte_code_buf;
                    cwf->cur_sp = sbuf;
                    cwf->caller_wf = NULL;
                    cwf->caller_pc = NULL;
                    cwf->caller_sp = NULL;
                    cwf->arena_mark = NULL;
                    cwf->caller_free_count = 0;
                    cwf->caller_is_tail = 0;

                    if (cb->wjit_state >= QJS_WJIT_L1) {
                        int wrc = qjs_wjit_enter(cwf, 0);
                        if (likely(wrc == QJS_WJIT_RET_DONE)) {
                            rv = cwf->ret_val;
                            if (unlikely(csf->var_ref_count != 0))
                                close_var_refs(rt, csf);
                            for (JSValue *pval = cwf->local_buf; pval < cwf->cur_sp; pval++)
                                qjs_wasm_free_fast(cwf->ctx, *pval);
                            rt->current_stack_frame = csf->prev_frame;
                            qjs_wasm_arena_ptr = mark;
                            goto finish_call;
                        }
                        if (wrc >= 0) {
                            if (unlikely(wrc == QJS_WJIT_RET_EXC)) {
                                int erc = qjs_wasm_cold_exception(cwf);
                                if (erc == QJS_WASM_STEP_RETURN) {
                                    rv = qjs_wasm_next_wf->ret_val;
                                    qjs_wasm_arena_ptr = mark;
                                    goto finish_call;
                                }
                                cwf = qjs_wasm_next_wf;
                            }
                            for (;;) {
                                JSValue hret = qjs_wasm_hot_loop(cwf);
                                if (likely(hret != JS_UNINITIALIZED)) {
                                    rv = hret;
                                    break;
                                }
                                cwf = qjs_wasm_next_wf;
                            }
                            qjs_wasm_arena_ptr = mark;
                            goto finish_call;
                        }
                    }
                    rv = qjs_wasm_run_loop(cwf);
                    qjs_wasm_arena_ptr = mark;
                    goto finish_call;
                }
            }
        }
    }

#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_session_active(rt)) && qjs_dbg_find_debug_frame(rt, wf->sf) == NULL) {
        QJSDebugFrame _cdf;
        uint8_t _ro =
            (wf->caller_wf == NULL && wf->arg_allocated_size == 0 && b->arg_count > 0) ? 1u : 0u;
        qjs_debug_push_frame(rt, &_cdf, wf->sf, b, wf->stack_buf, &wf->cur_sp, &wf->cur_pc,
                             wf->this_obj, _ro);
        rv = JS_CallInternal(ctx, fn, call_this, JS_UNDEFINED, (int)call_argc,
                             call_argc ? vc(cargv) : NULL, 0);
        qjs_debug_pop_frame(rt, &_cdf, JS_IsException(rv), false);
    } else
#endif
    {
        rv = JS_CallInternal(ctx, fn, call_this, JS_UNDEFINED, (int)call_argc,
                             call_argc ? vc(cargv) : NULL, 0);
    }

finish_call:
    if (unlikely(JS_IsException(rv)))
        return JS_EXCEPTION;
    for (uint32_t i = 0; i < free_count; i++)
        qjs_wasm_free_fast(ctx, slots[i]);
    return rv;
}

/* ============================================================================
 * Pass-0: Bytecode Verifier, CFG / Loop-Tree Builder & Symbolic Stack Folder
 * ============================================================================ */

typedef struct QJSWjitSymSlot {
    uint8_t reg;
    uint8_t is_borrowed;
} QJSWjitSymSlot;

typedef struct QJSWjitBuildCtx {
    JSFunctionBytecode *b;
    const uint8_t *bc;
    uint32_t bc_len;
    uint8_t arg_count;
    uint8_t var_count;
    uint8_t stack_base;
    uint8_t total_regs;
    uint8_t has_var_refs;
    int16_t elide_args_loc;
    uint16_t elide_args_start;
    uint16_t elide_args_end;
    uint8_t elide_args_mapped;

    int16_t pc_to_bb[QJS_WJIT_MAX_BC_LEN + 1];
    int16_t pc_depth[QJS_WJIT_MAX_BC_LEN + 1];
    QJSWjitBB bbs[QJS_WJIT_MAX_BLOCKS];
    uint16_t bb_count;

    QJSWjitInst ir[QJS_WJIT_MAX_IR];
    uint32_t pc_map[QJS_WJIT_MAX_IR];
    uint16_t
        bb_jump_fix[QJS_WJIT_MAX_IR]; /* 1-based target BB index + 1 if imm needs BB->ir_start */
    uint16_t ir_count;

    uint64_t imm64_pool[256];
    uint16_t imm64_count;

    uint8_t is_leader[QJS_WJIT_MAX_BC_LEN + 1];
    uint8_t is_insn_start[QJS_WJIT_MAX_BC_LEN + 1];
    QJSWjitSymSlot vstack[QJS_WJIT_MAX_REGS];
    uint8_t cur_sp;
    bool overflow;
} QJSWjitBuildCtx;
