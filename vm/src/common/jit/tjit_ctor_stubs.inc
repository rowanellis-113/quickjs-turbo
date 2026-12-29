/* QuickJS-Turbo TJIT Submodule: Constructor Boilerplate Analysis, Shape Allocation & Direct Ctor RX Stub */

void tjit_flush_ctor_final_shapes(JSRuntime *rt, TJitRuntime *jrt)
{
    if (!jrt || !jrt->ctor_pool)
        return;
    TJitCtorCache *cp = (TJitCtorCache *)jrt->ctor_pool;
    for (uint32_t i = 0; i < jrt->ctor_pool_next; i++) {
        for (uint32_t w = 0; w < cp[i].final_cnt; w++) {
            if (cp[i].final_shapes[w]) {
                JSShape *fs = cp[i].final_shapes[w];
                cp[i].final_shapes[w] = NULL;
                js_free_shape(rt, fs);
            }
            if (cp[i].empty_shapes[w]) {
                JSShape *es = cp[i].empty_shapes[w];
                cp[i].empty_shapes[w] = NULL;
                js_free_shape(rt, es);
            }
            cp[i].final_protos[w] = NULL;
            cp[i].final_nt_shapes[w] = NULL;
        }
        if (cp[i].mono_empty_shape) {
            JSShape *ms = cp[i].mono_empty_shape;
            cp[i].mono_empty_shape = NULL;
            cp[i].mono_nt_shape = NULL;
            cp[i].mono_proto = NULL;
            cp[i].mono_epoch = 0;
            js_free_shape(rt, ms);
        }
        cp[i].final_cnt = 0;
        cp[i].final_epoch = 0;
        cp[i].bp_cb = NULL;
        cp[i].bp_complete = 0;
        if (cp[i].bp_state == 1)
            cp[i].bp_state = -1;
        cp[i].bp_ext_shape = NULL;
        memset(cp[i].bp_arg_shapes, 0, sizeof(cp[i].bp_arg_shapes));
    }
}

static inline int tjit_decode_ctor_rhs_op(JSFunctionBytecode *cb, int op, const uint8_t *bc_at_rop,
                                          TJitBpOp *out_op, int *p_can_complete)
{
    if (op >= OP_push_minus1 && op <= OP_push_7) {
        out_op->kind = TJIT_BP_INT32;
        out_op->imm = op - OP_push_0;
        return 1;
    }
    if (op == OP_push_i8) {
        out_op->kind = TJIT_BP_INT32;
        out_op->imm = (int8_t)bc_at_rop[1];
        return 1;
    }
    if (op == OP_push_i16) {
        out_op->kind = TJIT_BP_INT32;
        out_op->imm = (int16_t)get_u16(bc_at_rop + 1);
        return 1;
    }
    if (op == OP_push_i32) {
        out_op->kind = TJIT_BP_INT32;
        out_op->imm = (int32_t)get_u32(bc_at_rop + 1);
        return 1;
    }
    if (op == OP_push_false || op == OP_push_true) {
        out_op->kind = TJIT_BP_BOOL;
        out_op->imm = (op == OP_push_true);
        return 1;
    }
    if (op == OP_null) {
        out_op->kind = TJIT_BP_NULL;
        out_op->imm = 0;
        return 1;
    }
    if (op == OP_undefined || ((op == OP_get_var || op == OP_get_var_undef) &&
                               get_u32(bc_at_rop + 1) == JS_ATOM_undefined)) {
        out_op->kind = TJIT_BP_UNDEF;
        out_op->imm = 0;
        return 1;
    }
    if (op == OP_push_empty_string) {
        out_op->kind = TJIT_BP_EMPTY_STR;
        out_op->imm = 0;
        return 1;
    }
    if (op == OP_array_from && get_u16(bc_at_rop + 1) == 0) {
        out_op->kind = TJIT_BP_EMPTY_ARR;
        out_op->imm = 0;
        return 1;
    }
    if (op >= OP_get_arg0 && op <= OP_get_arg3) {
        out_op->kind = TJIT_BP_ARG;
        out_op->imm = op - OP_get_arg0;
        return 1;
    }
    if (op == OP_get_arg) {
        out_op->kind = TJIT_BP_ARG;
        out_op->imm = (int32_t)get_u16(bc_at_rop + 1);
        return 1;
    }
    if (op == OP_push_const8 || op == OP_push_const) {
        uint32_t cidx = (op == OP_push_const8) ? bc_at_rop[1] : get_u32(bc_at_rop + 1);
        if (cidx < (uint32_t)cb->cpool_count) {
            int ctag = JS_VALUE_GET_TAG(cb->cpool[cidx]);
            if (ctag == JS_TAG_INT || ctag == JS_TAG_FLOAT64 || ctag == JS_TAG_BOOL ||
                ctag == JS_TAG_NULL || ctag == JS_TAG_UNDEFINED || ctag == JS_TAG_STRING) {
                out_op->kind = TJIT_BP_CONST;
                out_op->imm = (int32_t)cidx;
                return 1;
            }
        }
        *p_can_complete = 0;
        out_op->kind = TJIT_BP_UNDEF;
        out_op->imm = 0;
        return 1;
    }
    if (op == OP_push_atom_value || (op >= OP_get_loc0 && op <= OP_get_loc3) || op == OP_get_loc8 ||
        op == OP_get_loc) {
        *p_can_complete = 0;
        out_op->kind = TJIT_BP_UNDEF;
        out_op->imm = 0;
        return 1;
    }
    return 0;
}

typedef struct {
    uint8_t has_ext, is_vref;
    uint32_t base, prop;
} TJitBpExt;
static inline int tjit_verify_ctor_ext_read(JSContext *ctx, JSObject *p_fn, TJitCtorCache *cc,
                                            JSValue *out_val)
{
    JSValue bval = JS_UNINITIALIZED;
    if (cc->bp_ext_is_vref) {
        if (!p_fn || p_fn->class_id != JS_CLASS_BYTECODE_FUNCTION ||
            !p_fn->u.func.function_bytecode || !p_fn->u.func.var_refs ||
            cc->bp_ext_base >= (uint32_t)p_fn->u.func.function_bytecode->closure_var_count)
            return 0;
        JSVarRef *vr = p_fn->u.func.var_refs[cc->bp_ext_base];
        if (!vr || !vr->pvalue)
            return 0;
        bval = *vr->pvalue;
    } else {
        int found = 0;
        JSProperty *gpr = NULL;
        if (JS_IsObject(ctx->global_var_obj)) {
            JSObject *gv = JS_VALUE_GET_OBJ(ctx->global_var_obj);
            if (unlikely(gv->is_exotic))
                return 0;
            JSShapeProperty *gprs = find_own_property(&gpr, gv, (JSAtom)cc->bp_ext_base);
            if (gprs) {
                uint32_t gt = gprs->flags & JS_PROP_TMASK;
                if (gt == JS_PROP_NORMAL)
                    bval = gpr->u.value;
                else if (gt == JS_PROP_VARREF && gpr->u.var_ref && gpr->u.var_ref->pvalue)
                    bval = *gpr->u.var_ref->pvalue;
                else
                    return 0;
                found = 1;
            }
        }
        if (!found && JS_IsObject(ctx->global_obj)) {
            JSObject *go = JS_VALUE_GET_OBJ(ctx->global_obj);
            if (unlikely(go->is_exotic))
                return 0;
            JSShapeProperty *gprs = find_own_property(&gpr, go, (JSAtom)cc->bp_ext_base);
            if (gprs && (gprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)
                bval = gpr->u.value;
        }
    }
    if (unlikely(JS_VALUE_GET_TAG(bval) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(bval)->is_exotic))
        return 0;
    JSObject *eo = JS_VALUE_GET_OBJ(bval);
    JSShape *esh = eo->shape;
    if (likely(esh == cc->bp_ext_shape && cc->bp_ext_slot < (uint32_t)esh->prop_count)) {
        JSShapeProperty *eprs = &get_shape_prop(esh)[cc->bp_ext_slot];
        if (likely(eprs->atom == (JSAtom)cc->bp_ext_prop &&
                   (eprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                   !JS_IsUninitialized(eo->prop[cc->bp_ext_slot].u.value))) {
            *out_val = eo->prop[cc->bp_ext_slot].u.value;
            return 1;
        }
    }
    JSProperty *epr = NULL;
    JSShapeProperty *eprs = find_own_property(&epr, eo, (JSAtom)cc->bp_ext_prop);
    if (!eprs || (eprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        JS_IsUninitialized(epr->u.value))
        return 0;
    cc->bp_ext_shape = esh;
    cc->bp_ext_slot = (uint16_t)(epr - eo->prop);
    *out_val = epr->u.value;
    return 1;
}

static __maybe_unused int tjit_scan_ctor_boilerplate(JSFunctionBytecode *cb, uint32_t *out_atoms,
                                                     TJitBpOp *out_ops, uint8_t *out_complete,
                                                     uint8_t *out_has_vref0, TJitBpExt *out_ext,
                                                     uint32_t *out_end_pos)
{
    *out_complete = 0;
    *out_has_vref0 = 0;
    if (out_ext)
        memset(out_ext, 0, sizeof(*out_ext));
    if (out_end_pos)
        *out_end_pos = 0;
    if (!cb || cb->is_derived_class_constructor || cb->func_kind != JS_FUNC_NORMAL ||
        !cb->byte_code_buf || cb->byte_code_len <= 0 || cb->byte_code_len > 512)
        return -1;
    const uint8_t *bc = cb->byte_code_buf;
    uint32_t len = (uint32_t)cb->byte_code_len;
    uint32_t pos = 0;
    int cnt = 0;
    int this_op = OP_push_this;
    int can_complete = 1;
    int this_loc_idx = -1;
    if (pos + 2 <= len && bc[pos] == OP_push_this && bc[pos + 1] >= OP_put_loc0 &&
        bc[pos + 1] <= OP_put_loc3) {
        this_loc_idx = bc[pos + 1] - OP_put_loc0;
        this_op = OP_get_loc0 + this_loc_idx;
        pos += 2;
    } else if (pos + 3 <= len && bc[pos] == OP_push_this && bc[pos + 1] == OP_put_loc8) {
        this_loc_idx = bc[pos + 2];
        this_op = OP_get_loc8;
        pos += 3;
    }
    if (pos < len && bc[pos] == OP_check_ctor)
        pos += 1;
    if (pos + 12 <= len && bc[pos] == OP_get_var_ref_check && get_u16(bc + pos + 1) == 0 &&
        bc[pos + 3] == OP_dup && bc[pos + 4] == OP_if_false8 && bc[pos + 5] == 6 &&
        (bc[pos + 6] == OP_push_this || (this_op != OP_get_loc8 && bc[pos + 6] == this_op)) &&
        bc[pos + 7] == OP_swap && bc[pos + 8] == OP_call_method && get_u16(bc + pos + 9) == 0 &&
        bc[pos + 11] == OP_drop) {
        *out_has_vref0 = 1;
        pos += 12;
    }
    while (pos < len) {
        if (out_end_pos)
            *out_end_pos = pos;
        int op = bc[pos];
        if (op == OP_return_undef && pos + 1 == len) {
            if (cnt >= 0 && cnt <= 28) {
                *out_complete = (uint8_t)can_complete;
                return cnt;
            }
            return -1;
        }
        uint32_t chain_m = 0;
        while (pos < len && chain_m < 16u) {
            int cop = bc[pos];
            if (this_op == OP_get_loc8) {
                if (cop == OP_push_this) {
                    pos += 1;
                    chain_m++;
                    continue;
                }
                if (cop == OP_get_loc8 && pos + 2 <= len && bc[pos + 1] == this_loc_idx) {
                    pos += 2;
                    chain_m++;
                    continue;
                }
                break;
            } else {
                if (cop == OP_push_this || cop == this_op) {
                    pos += 1;
                    chain_m++;
                    continue;
                }
                break;
            }
        }
        if (chain_m == 0u) {
            return (cnt >= 2 && cnt <= 28) ? cnt : -1;
        }
        if (pos >= len)
            return -1;
        int rop = bc[pos];
        int rsz = tc_opcode_size(rop);
        if (rsz <= 0 || pos + (uint32_t)rsz >= len)
            return -1;
        TJitBpOp cur_op = {0, 0, 0, 0};
        int is_gv_ext = (rop == OP_get_var || rop == OP_get_var_undef) &&
                        get_u32(bc + pos + 1) != JS_ATOM_undefined;
        int is_vr_ext = ((rop >= OP_get_var_ref0 && rop <= OP_get_var_ref3) ||
                         rop == OP_get_var_ref || rop == OP_get_var_ref_check);
        int try_pure_tail = 0, pure_sd = 0;
        if (chain_m == 1u && can_complete && out_ext && (is_gv_ext || is_vr_ext) &&
            pos + (uint32_t)rsz + 10u <= len && bc[pos + rsz] == OP_get_field &&
            bc[pos + rsz + 5u] == OP_put_field) {
            uint32_t ebase = is_gv_ext
                                 ? get_u32(bc + pos + 1)
                                 : ((rop <= OP_get_var_ref3) ? (uint32_t)(rop - OP_get_var_ref0)
                                                             : get_u16(bc + pos + 1));
            uint32_t eprop = get_u32(bc + pos + rsz + 1u);
            if (__JS_AtomIsTaggedInt((JSAtom)eprop) ||
                (is_vr_ext &&
                 (ebase >= (uint32_t)cb->closure_var_count || (*out_has_vref0 && ebase == 0))) ||
                (out_ext->has_ext && (out_ext->is_vref != (uint8_t)is_vr_ext ||
                                      out_ext->base != ebase || out_ext->prop != eprop)))
                return (cnt >= 2 && cnt <= 28) ? cnt : -1;
            out_ext->has_ext = 1;
            out_ext->is_vref = (uint8_t)is_vr_ext;
            out_ext->base = ebase;
            out_ext->prop = eprop;
            cur_op.kind = TJIT_BP_EXT;
            pos += (uint32_t)rsz + 5u;
        } else if (tjit_decode_ctor_rhs_op(cb, rop, bc + pos, &cur_op, &can_complete)) {
            if ((this_op != OP_push_this && this_op != OP_get_loc8 && rop == this_op) ||
                (this_op == OP_get_loc8 && rop == OP_get_loc8 && bc[pos + 1] == this_loc_idx))
                return (cnt >= 2 && cnt <= 28) ? cnt : -1;
            if (chain_m > 1u && (!can_complete || cur_op.kind == TJIT_BP_EMPTY_ARR))
                return (cnt >= 2 && cnt <= 28) ? cnt : -1;
            pos += (uint32_t)rsz;
            /* G6-5a: Support `this.field = arg.prop` (e.g. `new Token(state)`, `new SourceLocation(...)`)! */
            if (chain_m == 1u && cur_op.kind == TJIT_BP_ARG && cur_op.imm >= 0 && cur_op.imm < 4 &&
                pos + 5 <= len && bc[pos] == OP_get_field) {
                uint32_t gatom = get_u32(bc + pos + 1);
                if (!__JS_AtomIsTaggedInt((JSAtom)gatom)) {
                    cur_op.kind = TJIT_BP_ARG_PROP;
                    cur_op.arg_idx = (uint8_t)cur_op.imm;
                    cur_op.cached_slot = 0xffffu;
                    cur_op.imm = (int32_t)gatom;
                    pos += 5;
                }
            }
            if (chain_m > 1u) {
                /* AO4b: Chained `this.f1 = this.f2 = ... = this.fM = <pure_rhs>` (e.g. acorn DestructuringErrors) */
                if (cnt + (int)chain_m > 28)
                    return -1;
                int drop_done = 0;
                for (uint32_t cj = 0; cj < chain_m; cj++) {
                    int ld = (cj + 1u == chain_m);
                    if (ld && !(pos + 7u <= len && bc[pos] == OP_insert2 &&
                                bc[pos + 1u] == OP_put_field && bc[pos + 6u] == OP_drop))
                        break;
                    if (!ld &&
                        (pos + 6u > len || bc[pos] != OP_insert2 || bc[pos + 1u] != OP_put_field))
                        return -1;
                    uint32_t catom = get_u32(bc + pos + 2u);
                    if (__JS_AtomIsTaggedInt((JSAtom)catom) || catom == JS_ATOM___proto__)
                        return -1;
                    for (int k = 0; k < cnt; k++)
                        if (out_atoms[k] == catom)
                            return -1;
                    out_ops[cnt] = cur_op;
                    out_atoms[cnt++] = catom;
                    pos += ld ? 7u : 6u;
                    drop_done = ld;
                }
                if (drop_done)
                    continue;
            } else if ((pos + 5 > len || bc[pos] != OP_put_field) &&
                       cur_op.kind != TJIT_BP_ARG_PROP &&
                       !(rop == OP_array_from && get_u16(bc + pos - rsz + 1) != 0)) {
                try_pure_tail = 1;
                pure_sd = 1;
            }
        } else if (chain_m == 1u) {
            try_pure_tail = 1;
            pure_sd = 0;
        } else
            return (cnt >= 2 && cnt <= 28) ? cnt : -1;
        if (try_pure_tail) {
            uint32_t q = pos;
            for (int stp = 0; stp < 16 && q < len && !(pure_sd == 1 && bc[q] == OP_put_field);
                 stp++) {
                int xop = bc[q], xsz = tc_opcode_size(xop), xcc = 1;
                TJitBpOp xdm;
                if (xsz <= 0 || q + (uint32_t)xsz >= len ||
                    (this_op != OP_push_this && this_op != OP_get_loc8 && xop == this_op) ||
                    (this_op == OP_get_loc8 && xop == OP_get_loc8 && bc[q + 1] == this_loc_idx)) {
                    pure_sd = -1;
                    break;
                }
                if (xop == OP_array_from) {
                    int ac = (int)get_u16(bc + q + 1);
                    pure_sd = (pure_sd >= ac) ? (pure_sd - ac + 1) : -1;
                } else if (tjit_decode_ctor_rhs_op(cb, xop, bc + q, &xdm, &xcc) ||
                           xop == OP_object || xop == OP_fclosure8 || xop == OP_fclosure)
                    pure_sd++;
                else if ((xop == OP_define_field || xop == OP_strict_eq || xop == OP_strict_neq) &&
                         pure_sd >= 2)
                    pure_sd--;
                else if (!((xop == OP_lnot || xop == OP_typeof || xop == OP_is_undefined ||
                            xop == OP_is_null) &&
                           pure_sd >= 1))
                    pure_sd = -1;
                if (pure_sd < 0)
                    break;
                q += (uint32_t)xsz;
            }
            if (pure_sd == 1 && q + 5 <= len && bc[q] == OP_put_field) {
                can_complete = 0;
                cur_op.kind = TJIT_BP_UNDEF;
                pos = q;
            }
        }
        if (pos + 5 > len || bc[pos] != OP_put_field)
            return (cnt >= 2 && cnt <= 28) ? cnt : -1;
        uint32_t atom = get_u32(bc + pos + 1);
        if (__JS_AtomIsTaggedInt((JSAtom)atom) || atom == JS_ATOM___proto__ || cnt >= 28)
            return -1;
        for (int k = 0; k < cnt; k++) {
            if (out_atoms[k] == atom)
                return -1;
        }
        out_ops[cnt] = cur_op;
        out_atoms[cnt++] = atom;
        pos += 5;
    }
    return -1;
}

static inline uint16_t tjit_estimate_ctor_prop_cap(JSObject *ctor_fn, JSObject *nt_obj)
{
    uint32_t puts = 0;
    JSObject *cur = nt_obj;
    for (int hop = 0; hop < 5 && cur; hop++) {
        if (cur->class_id == JS_CLASS_BYTECODE_FUNCTION) {
            JSFunctionBytecode *cb = cur->u.func.function_bytecode;
            const uint8_t *bc = cb->byte_code_buf;
            uint32_t len = (uint32_t)cb->byte_code_len;
            int has_br = 0;
            for (uint32_t pos = 0; pos < len;) {
                int op = bc[pos];
                int sz = tc_opcode_size(op);
                if (sz <= 0 || pos + (uint32_t)sz > len)
                    break;
                if (op == OP_return || op == OP_return_undef)
                    break;
                if (op == OP_put_field || op == OP_define_field)
                    puts++;
                if (tc_branch_target(bc, pos, op) >= 0)
                    has_br = 1;
                pos += (uint32_t)sz;
            }
            if (cb->closure_var_count > 0 && cur->u.func.var_refs && cur->u.func.var_refs[0] &&
                cur->u.func.var_refs[0]->pvalue &&
                JS_VALUE_GET_TAG(*cur->u.func.var_refs[0]->pvalue) == JS_TAG_OBJECT) {
                JSObject *fi = JS_VALUE_GET_OBJ(*cur->u.func.var_refs[0]->pvalue);
                if (fi->class_id == JS_CLASS_BYTECODE_FUNCTION && fi->u.func.function_bytecode) {
                    JSFunctionBytecode *fcb = fi->u.func.function_bytecode;
                    const uint8_t *fbc = fcb->byte_code_buf;
                    uint32_t flen = (uint32_t)fcb->byte_code_len;
                    for (uint32_t fp = 0; fbc && fp < flen;) {
                        int fop = fbc[fp], fsz = tc_opcode_size(fop);
                        if (fsz <= 0 || fp + (uint32_t)fsz > flen)
                            break;
                        if (fop == OP_put_field || fop == OP_define_field)
                            puts++;
                        fp += (uint32_t)fsz;
                    }
                    if (has_br && puts >= 3 && puts < 16)
                        puts = 16;
                }
            }
        }
        if (cur == ctor_fn || cur->is_exotic)
            break;
        cur = cur->shape ? cur->shape->proto : NULL;
    }
    if (puts > 28)
        return 32;
    if (puts > 16)
        return 28;
    if (puts > 8)
        return 16;
    if (puts > 4)
        return 8;
    return 4;
}

static __maybe_unused int tjit_revalidate_ctor_final_epoch(JSContext *ctx, JSObject *p_fn,
                                                           TJitCtorCache *cache, uint64_t ep)
{
    JSRuntime *rt = ctx->rt;
    JSProperty *upr = NULL;
    if (!ep || rt->in_free || rt->gc_phase != JS_GC_PHASE_NONE || rt->malloc_state.malloc_limit ||
        cache->bp_state != 1 || !cache->final_cnt || !cache->bp_cb || cache->bp_cb->realm != ctx ||
        (p_fn && (p_fn->class_id != JS_CLASS_BYTECODE_FUNCTION ||
                  p_fn->u.func.function_bytecode != cache->bp_cb)))
        return 0;
    if (JS_IsObject(ctx->global_obj)) {
        JSShapeProperty *uprs =
            find_own_property(&upr, JS_VALUE_GET_OBJ(ctx->global_obj), JS_ATOM_undefined);
        if (!uprs ||
            (uprs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE)) != 0 ||
            !JS_IsUndefined(upr->u.value))
            return 0;
    }
    if (JS_IsObject(ctx->global_var_obj) && !JS_VALUE_GET_OBJ(ctx->global_var_obj)->is_exotic &&
        find_own_property(&upr, JS_VALUE_GET_OBJ(ctx->global_var_obj), JS_ATOM_undefined))
        return 0;
    for (uint32_t w = 0; w < cache->final_cnt; w++) {
        JSShape *fsh = cache->final_shapes[w];
        JSObject *pr = cache->final_protos[w];
        if (!pr)
            return 0;
        if (!fsh) {
            if (cache->empty_shapes[w] &&
                (cache->empty_shapes[w]->proto != pr || !(cache->empty_shapes[w]->is_hashed & 1) ||
                 cache->empty_shapes[w]->prop_count != 0))
                return 0;
            continue;
        }
        if (fsh->proto != pr || fsh->prop_count < (int)cache->bp_count)
            return 0;
        JSShapeProperty *fprs = get_shape_prop(fsh);
        unsigned pdepth = 0;
        for (JSObject *cur = pr; cur; cur = cur->shape->proto) {
            if (unlikely(cur->is_exotic || ++pdepth > 32u))
                return 0;
            cur->is_prototype = true;
            for (int k = 0; k < fsh->prop_count; k++) {
                JSShapeProperty *cprs = find_own_property(&upr, cur, fprs[k].atom);
                if (unlikely(cprs &&
                             ((cprs->flags & JS_PROP_TMASK) || !(cprs->flags & JS_PROP_WRITABLE))))
                    return 0;
            }
        }
    }
    if (!rt->property_ic_mega_epoch || cache->arg_mega_epoch != rt->property_ic_mega_epoch) {
        memset(cache->bp_arg_shapes, 0, sizeof(cache->bp_arg_shapes));
        cache->arg_mega_epoch = 0;
    }
    cache->final_epoch = ep;
    return 1;
}

static inline __attribute__((always_inline)) JSValue tjit_ctor_alloc_this(JSContext *ctx,
                                                                          JSValueConst new_target,
                                                                          JSObject *p,
                                                                          TJitCtorCache *cache,
                                                                          int allow_fallback_create)
{
    JSObject *nt_obj =
        (JS_VALUE_GET_TAG(new_target) == JS_TAG_OBJECT) ? JS_VALUE_GET_OBJ(new_target) : p;
    if (likely(cache && !nt_obj->is_exotic)) {
        JSRuntime *rt = ctx->rt;
        uint64_t ep = rt->property_ic_epoch;
        JSShape *csh = nt_obj->shape;
        /* Fast 16-way polymorphic (nt_obj->shape -> proto -> final_shape or negative proto_clean==0) hit with 0 find_own_property! */
        if (likely(ep != 0 && cache->bp_state == 1 && cache->final_cnt > 0 &&
                   p->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                   p->u.func.function_bytecode == cache->bp_cb && cache->bp_cb->realm == ctx &&
                   (cache->final_epoch == ep ||
                    tjit_revalidate_ctor_final_epoch(ctx, p, cache, ep)))) {
            JSValue ext_tmp;
            int vref_ok =
                !cache->bp_has_field_init_vref ||
                (p->u.func.var_refs && p->u.func.var_refs[0] && p->u.func.var_refs[0]->pvalue &&
                 JS_IsUndefined(*p->u.func.var_refs[0]->pvalue));
            int ext_ok = !cache->bp_has_ext || tjit_verify_ctor_ext_read(ctx, p, cache, &ext_tmp);
            if (likely(vref_ok)) {
                for (uint32_t w = 0; w < cache->final_cnt; w++) {
                    if (cache->final_nt_shapes[w] == csh) {
                        uint32_t ps = cache->final_proto_slots[w];
                        if (likely(ps < (uint32_t)csh->prop_count)) {
                            JSValue pv = nt_obj->prop[ps].u.value;
                            if (likely(JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                                       JS_VALUE_GET_OBJ(pv) == cache->final_protos[w])) {
                                if (likely(ext_ok && cache->final_shapes[w] != NULL))
                                    return tjit_alloc_object_with_cap(
                                        ctx, js_dup_shape(cache->final_shapes[w]),
                                        cache->final_caps[w]);
                                if (likely(cache->empty_shapes[w] != NULL))
                                    return tjit_alloc_object_with_cap(
                                        ctx, js_dup_shape(cache->empty_shapes[w]),
                                        cache->final_caps[w]);
                                JSShape *esh = find_hashed_shape_proto(rt, cache->final_protos[w]);
                                if (likely(esh)) {
                                    cache->empty_shapes[w] = js_dup_shape(esh);
                                    return tjit_alloc_object_with_cap(ctx, js_dup_shape(esh),
                                                                      cache->final_caps[w]);
                                }
                            }
                        }
                    }
                }
            }
        } else if (ep != 0 && cache->bp_state < 0 && cache->mono_nt_shape == csh &&
                   cache->mono_empty_shape != NULL &&
                   cache->mono_proto_slot < (uint32_t)csh->prop_count &&
                   (cache->mono_epoch == ep ||
                    ((cache->mono_empty_shape->is_hashed & 1) &&
                     cache->mono_empty_shape->prop_count == 0 &&
                     cache->mono_empty_shape->proto == cache->mono_proto))) {
            JSValue mpv = nt_obj->prop[cache->mono_proto_slot].u.value;
            if (likely(JS_VALUE_GET_TAG(mpv) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_OBJ(mpv) == cache->mono_proto)) {
                cache->mono_epoch = ep;
                return tjit_alloc_object_with_cap(ctx, js_dup_shape(cache->mono_empty_shape),
                                                  cache->init_prop_cap);
            }
        }
        JSObject *proto = NULL;
        uint32_t found_pslot = 0;
        if (likely(cache->ctor_shape == csh && cache->proto_slot < (uint32_t)csh->prop_count &&
                   get_shape_prop(csh)[cache->proto_slot].atom == JS_ATOM_prototype &&
                   (get_shape_prop(csh)[cache->proto_slot].flags & JS_PROP_TMASK) ==
                       JS_PROP_NORMAL)) {
            JSValue pval = nt_obj->prop[cache->proto_slot].u.value;
            if (likely(JS_VALUE_GET_TAG(pval) == JS_TAG_OBJECT)) {
                proto = JS_VALUE_GET_OBJ(pval);
                found_pslot = cache->proto_slot;
            }
        } else {
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, nt_obj, JS_ATOM_prototype);
            if (prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT) {
                found_pslot = (uint32_t)(pr - nt_obj->prop);
                cache->ctor_shape = csh;
                cache->proto_slot = found_pslot;
                uint16_t est = tjit_estimate_ctor_prop_cap(p, nt_obj);
                if (est > cache->init_prop_cap)
                    cache->init_prop_cap = est;
                proto = JS_VALUE_GET_OBJ(pr->u.value);
            }
        }
        if (likely(proto != NULL)) {
            if (likely(ep != 0 && cache->bp_state >= 0 &&
                       p->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                       p->u.func.function_bytecode->realm == ctx && !rt->in_free &&
                       rt->gc_phase == JS_GC_PHASE_NONE && !rt->malloc_state.malloc_limit)) {
                JSFunctionBytecode *cur_cb = p->u.func.function_bytecode;
                if (cache->bp_cb != NULL && cache->bp_cb != cur_cb) {
                    cache->bp_state = -2;
                } else if (cache->final_epoch != ep && cache->final_cnt > 0 &&
                           !tjit_revalidate_ctor_final_epoch(ctx, p, cache, ep)) {
                    for (uint32_t w = 0; w < cache->final_cnt; w++) {
                        if (cache->final_shapes[w]) {
                            JSShape *old_s = cache->final_shapes[w];
                            cache->final_shapes[w] = NULL;
                            js_free_shape(rt, old_s);
                        }
                        if (cache->empty_shapes[w]) {
                            JSShape *old_es = cache->empty_shapes[w];
                            cache->empty_shapes[w] = NULL;
                            js_free_shape(rt, old_es);
                        }
                        cache->final_protos[w] = NULL;
                        cache->final_nt_shapes[w] = NULL;
                    }
                    cache->final_cnt = 0;
                    cache->bp_ext_shape = NULL;
                    memset(cache->bp_arg_shapes, 0, sizeof(cache->bp_arg_shapes));
                    if (++cache->bp_epoch_resets > 2)
                        cache->bp_state = -2;
                }
                uint32_t bp_atoms[28], end_pos = 0;
                TJitBpOp bp_ops_tmp[28];
                TJitBpExt ext_info = {0, 0, 0, 0};
                uint8_t is_comp = 0, has_vr0 = 0;
                int kcnt = (cache->bp_state >= 0)
                               ? tjit_scan_ctor_boilerplate(cur_cb, bp_atoms, bp_ops_tmp, &is_comp,
                                                            &has_vr0, &ext_info, &end_pos)
                               : -1;
                if (kcnt < 0) {
                    if (cache->bp_state >= 0) {
                        cache->bp_cb = cur_cb;
                        cache->bp_state = -1;
                    }
                } else {
                    int vref_ok = !has_vr0 || (p->u.func.var_refs && p->u.func.var_refs[0] &&
                                               p->u.func.var_refs[0]->pvalue &&
                                               JS_IsUndefined(*p->u.func.var_refs[0]->pvalue));
                    cache->bp_cb = cur_cb;
                    if (!vref_ok) {
                        cache->bp_state = -1;
                        uint16_t est = tjit_estimate_ctor_prop_cap(p, nt_obj);
                        if (est > cache->init_prop_cap)
                            cache->init_prop_cap = est;
                    } else {
                        cache->bp_state = 1;
                        cache->bp_count = (uint8_t)kcnt;
                        cache->bp_complete = is_comp;
                        cache->bp_has_ext = ext_info.has_ext;
                        if (ext_info.has_ext) {
                            if (!cache->final_cnt)
                                cache->bp_ext_shape = NULL;
                            cache->bp_ext_is_vref = ext_info.is_vref;
                            cache->bp_ext_base = ext_info.base;
                            cache->bp_ext_prop = ext_info.prop;
                        }
                        if (is_comp)
                            memcpy(cache->bp_ops, bp_ops_tmp, (size_t)kcnt * sizeof(TJitBpOp));
                        cache->bp_has_field_init_vref = has_vr0;
                    }
                    int g_undef_ok = 1;
                    if (JS_IsObject(ctx->global_obj)) {
                        JSProperty *upr = NULL;
                        JSShapeProperty *uprs = find_own_property(
                            &upr, JS_VALUE_GET_OBJ(ctx->global_obj), JS_ATOM_undefined);
                        if (!uprs ||
                            (uprs->flags &
                             (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE)) != 0 ||
                            !JS_IsUndefined(upr->u.value))
                            g_undef_ok = 0;
                    }
                    if (JS_IsObject(ctx->global_var_obj) &&
                        !JS_VALUE_GET_OBJ(ctx->global_var_obj)->is_exotic) {
                        JSProperty *lvpr = NULL;
                        if (find_own_property(&lvpr, JS_VALUE_GET_OBJ(ctx->global_var_obj),
                                              JS_ATOM_undefined))
                            g_undef_ok = 0;
                    }
                    JSValue ext_init_val;
                    if (vref_ok && g_undef_ok &&
                        (!cache->bp_has_ext ||
                         tjit_verify_ctor_ext_read(ctx, p, cache, &ext_init_val)) &&
                        cache->final_cnt < TJIT_CTOR_FINAL_WAYS) {
                        int proto_clean = 1;
                        unsigned pdepth = 0;
                        for (JSObject *cur = proto; cur; cur = cur->shape->proto) {
                            if (unlikely(cur->is_exotic || ++pdepth > 32u)) {
                                proto_clean = 0;
                                break;
                            }
                            cur->is_prototype = true;
                            for (int k = 0; k < kcnt; k++) {
                                JSProperty *cpr = NULL;
                                JSShapeProperty *cprs =
                                    find_own_property(&cpr, cur, (JSAtom)bp_atoms[k]);
                                if (unlikely(cprs && ((cprs->flags & JS_PROP_TMASK) ||
                                                      !(cprs->flags & JS_PROP_WRITABLE)))) {
                                    proto_clean = 0;
                                    break;
                                }
                            }
                            if (!proto_clean)
                                break;
                        }
                        /* G7-4b: Recognize unconditional BB0 `this.<sub_atom> = new [<ns>.]<SubCtor>(<no-this args>)`
                         * even when followed by guarded `if (...)` blocks (e.g. Babylon `Node`:
                         * `this.type = ""; this.start = pos; this.end = 0; this.loc = new utilLocationJS.SourceLocation(loc); if (...)`)! */
                        if (!is_comp && kcnt >= 2 && kcnt < 28) {
                            const uint8_t *pbc = cur_cb->byte_code_buf;
                            uint32_t plen = (uint32_t)cur_cb->byte_code_len;
                            if (plen >= 12 && pbc[plen - 1] == OP_return_undef) {
                                uint32_t q = end_pos;
                                int tloc = (pbc[0] == OP_push_this && pbc[1] >= OP_put_loc0 &&
                                            pbc[1] <= OP_put_loc3)
                                               ? (pbc[1] - OP_put_loc0)
                                               : -1;
                                int tloc8 =
                                    (plen >= 3 && pbc[0] == OP_push_this && pbc[1] == OP_put_loc8)
                                        ? (int)pbc[2]
                                        : -1;
                                int top_op = (tloc >= 0) ? (OP_get_loc0 + tloc) : OP_push_this;
                                while (kcnt < 28 && q + 9 < plen &&
                                       (pbc[q] == OP_push_this || pbc[q] == top_op ||
                                        (tloc8 >= 0 && pbc[q] == OP_get_loc8 &&
                                         pbc[q + 1] == tloc8))) {
                                    int step_ok = 0;
                                    q += (pbc[q] == OP_get_loc8) ? 2u : 1u;
                                    JSObject *sub_fn = NULL;
                                    int cop0 = pbc[q], csz0 = tc_opcode_size(cop0);
                                    if (csz0 > 0 && q + (uint32_t)csz0 < plen) {
                                        if ((cop0 >= OP_get_var_ref0 && cop0 <= OP_get_var_ref3) ||
                                            cop0 == OP_get_var_ref ||
                                            cop0 == OP_get_var_ref_check) {
                                            uint32_t svr =
                                                (cop0 >= OP_get_var_ref0 && cop0 <= OP_get_var_ref3)
                                                    ? (uint32_t)(cop0 - OP_get_var_ref0)
                                                    : get_u16(pbc + q + 1);
                                            if (p->u.func.var_refs &&
                                                svr < (uint32_t)cur_cb->closure_var_count &&
                                                p->u.func.var_refs[svr] &&
                                                p->u.func.var_refs[svr]->pvalue &&
                                                JS_VALUE_GET_TAG(
                                                    *p->u.func.var_refs[svr]->pvalue) ==
                                                    JS_TAG_OBJECT)
                                                sub_fn = JS_VALUE_GET_OBJ(
                                                    *p->u.func.var_refs[svr]->pvalue);
                                            q += (uint32_t)csz0;
                                        } else if (cop0 == OP_get_var || cop0 == OP_get_var_undef) {
                                            JSAtom sat = (JSAtom)get_u32(pbc + q + 1);
                                            if (JS_IsObject(ctx->global_var_obj) &&
                                                !JS_VALUE_GET_OBJ(ctx->global_var_obj)->is_exotic) {
                                                JSProperty *spr = NULL;
                                                JSShapeProperty *sprs = find_own_property(
                                                    &spr, JS_VALUE_GET_OBJ(ctx->global_var_obj),
                                                    sat);
                                                if (sprs &&
                                                    (sprs->flags & JS_PROP_TMASK) ==
                                                        JS_PROP_NORMAL &&
                                                    JS_VALUE_GET_TAG(spr->u.value) == JS_TAG_OBJECT)
                                                    sub_fn = JS_VALUE_GET_OBJ(spr->u.value);
                                            }
                                            q += (uint32_t)csz0;
                                        }
                                        if (sub_fn && sub_fn->class_id == JS_CLASS_OBJECT &&
                                            !sub_fn->is_exotic && q + 5 < plen &&
                                            pbc[q] == OP_get_field) {
                                            JSAtom ns_at = (JSAtom)get_u32(pbc + q + 1);
                                            JSProperty *npr = NULL;
                                            JSShapeProperty *nprs =
                                                find_own_property(&npr, sub_fn, ns_at);
                                            if (nprs &&
                                                (nprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                                JS_VALUE_GET_TAG(npr->u.value) == JS_TAG_OBJECT)
                                                sub_fn = JS_VALUE_GET_OBJ(npr->u.value);
                                            else
                                                sub_fn = NULL;
                                            q += 5;
                                        }
                                    }
                                    if (sub_fn && sub_fn->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                                        sub_fn->is_constructor && !sub_fn->is_exotic &&
                                        sub_fn->u.func.function_bytecode->realm == ctx &&
                                        q + 8 < plen && pbc[q] == OP_dup) {
                                        q++;
                                        int args_clean = 1;
                                        while (q + 8 <= plen && pbc[q] != OP_call_constructor) {
                                            int aop = pbc[q], asz = tc_opcode_size(aop);
                                            if (asz <= 0 || q + (uint32_t)asz + 8 > plen ||
                                                aop == OP_push_this ||
                                                (tloc >= 0 && aop == top_op) ||
                                                (tloc8 >= 0 && aop == OP_get_loc8 &&
                                                 pbc[q + 1] == tloc8) ||
                                                tc_branch_target(pbc, q, aop) >= 0) {
                                                args_clean = 0;
                                                break;
                                            }
                                            TJitBpOp dummy_ao;
                                            int dummy_cc = 1;
                                            if (!tjit_decode_ctor_rhs_op(cur_cb, aop, pbc + q,
                                                                         &dummy_ao, &dummy_cc)) {
                                                args_clean = 0;
                                                break;
                                            }
                                            q += (uint32_t)asz;
                                        }
                                        if (args_clean && q + 8 < plen &&
                                            pbc[q] == OP_call_constructor &&
                                            pbc[q + 3] == OP_put_field) {
                                            uint32_t tr_atom = get_u32(pbc + q + 4);
                                            int dup_tr = (__JS_AtomIsTaggedInt((JSAtom)tr_atom) ||
                                                          tr_atom == JS_ATOM___proto__);
                                            for (int k = 0; k < kcnt; k++)
                                                if (bp_atoms[k] == tr_atom)
                                                    dup_tr = 1;
                                            if (!dup_tr) {
                                                uint32_t sub_at[28];
                                                TJitBpOp sub_ops[28];
                                                TJitBpExt sub_ext;
                                                uint8_t sub_comp = 0, sub_vr0 = 0;
                                                int scnt = tjit_scan_ctor_boilerplate(
                                                    sub_fn->u.func.function_bytecode, sub_at,
                                                    sub_ops, &sub_comp, &sub_vr0, &sub_ext, NULL);
                                                JSProperty *sppr = NULL;
                                                JSShapeProperty *spprs = find_own_property(
                                                    &sppr, sub_fn, JS_ATOM_prototype);
                                                int sub_ok = (scnt >= 0 && sub_comp && !sub_vr0 &&
                                                              !sub_ext.has_ext && spprs &&
                                                              (spprs->flags & JS_PROP_TMASK) ==
                                                                  JS_PROP_NORMAL &&
                                                              JS_VALUE_GET_TAG(sppr->u.value) ==
                                                                  JS_TAG_OBJECT);
                                                for (int sk = 0; sub_ok && sk < scnt; sk++)
                                                    if (sub_ops[sk].kind == TJIT_BP_ARG_PROP)
                                                        sub_ok = 0;
                                                unsigned sdep = 0;
                                                for (JSObject *spc =
                                                         sub_ok ? JS_VALUE_GET_OBJ(sppr->u.value)
                                                                : NULL;
                                                     spc && sub_ok; spc = spc->shape->proto) {
                                                    if (spc->is_exotic || ++sdep > 32u) {
                                                        sub_ok = 0;
                                                        break;
                                                    }
                                                    for (int sk = 0; sk < scnt; sk++) {
                                                        JSProperty *scpr = NULL;
                                                        JSShapeProperty *scprs = find_own_property(
                                                            &scpr, spc, (JSAtom)sub_at[sk]);
                                                        if (scprs &&
                                                            ((scprs->flags & JS_PROP_TMASK) ||
                                                             !(scprs->flags & JS_PROP_WRITABLE))) {
                                                            sub_ok = 0;
                                                            break;
                                                        }
                                                    }
                                                }
                                                if (sub_ok) {
                                                    for (JSObject *pc = proto; pc && proto_clean;
                                                         pc = pc->shape->proto) {
                                                        JSProperty *cpr = NULL;
                                                        JSShapeProperty *cprs = find_own_property(
                                                            &cpr, pc, (JSAtom)tr_atom);
                                                        if (unlikely(cprs && ((cprs->flags &
                                                                               JS_PROP_TMASK) ||
                                                                              !(cprs->flags &
                                                                                JS_PROP_WRITABLE))))
                                                            proto_clean = 0;
                                                    }
                                                    if (proto_clean) {
                                                        bp_atoms[kcnt++] = tr_atom;
                                                        cache->bp_count = (uint8_t)kcnt;
                                                        q += 8u;
                                                        step_ok = 1;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    if (!step_ok)
                                        break;
                                }
                            }
                        }
                        uint16_t est_cap = tjit_estimate_ctor_prop_cap(p, nt_obj);
                        if (cache->init_prop_cap > est_cap)
                            est_cap = cache->init_prop_cap;
                        /* G7-4: Pre-size non-complete prefix constructors (AST Node, Token, etc.) to 16-slot bucket 3
                         * so post-constructor finishNode / parser mutations never hit TRANSITION_RESIZE! */
                        if (!is_comp && kcnt >= 3 && est_cap < 16u)
                            est_cap = 16u;
                        if (proto_clean) {
                            JSShape *wsh = find_hashed_shape_proto(rt, proto);
                            for (int k = 0; k < kcnt && wsh; k++)
                                wsh = find_hashed_shape_prop(rt, wsh, (JSAtom)bp_atoms[k],
                                                             JS_PROP_C_W_E);
                            if (wsh && (wsh->is_hashed & 1) && wsh->prop_count == kcnt &&
                                !wsh->deleted_prop_count) {
                                if ((uint16_t)wsh->prop_size > est_cap)
                                    est_cap = (uint16_t)wsh->prop_size;
                                uint32_t wi = cache->final_cnt++;
                                cache->final_nt_shapes[wi] = csh;
                                cache->final_proto_slots[wi] = (uint16_t)found_pslot;
                                cache->final_caps[wi] = est_cap;
                                cache->final_bkts[wi] = (est_cap <= 2u)    ? 0u
                                                        : (est_cap <= 4u)  ? 1u
                                                        : (est_cap <= 8u)  ? 2u
                                                        : (est_cap <= 16u) ? 3u
                                                        : (est_cap <= 28u) ? 4u
                                                                           : 0xffu;
                                cache->final_protos[wi] = proto;
                                cache->final_shapes[wi] = js_dup_shape(wsh);
                                cache->final_epoch = rt->property_ic_epoch;
                                return tjit_alloc_object_with_cap(ctx, js_dup_shape(wsh), est_cap);
                            }
                        } else {
                            /* Negative cache entry (final_shapes[wi] = NULL, empty_shapes[wi] cached) so subclasses overriding a prop hit ASM pool pop too! */
                            uint32_t wi = cache->final_cnt++;
                            JSShape *esh = find_hashed_shape_proto(rt, proto);
                            cache->final_nt_shapes[wi] = csh;
                            cache->final_proto_slots[wi] = (uint16_t)found_pslot;
                            cache->final_caps[wi] = est_cap;
                            cache->final_bkts[wi] = (est_cap <= 2u)    ? 0u
                                                    : (est_cap <= 4u)  ? 1u
                                                    : (est_cap <= 8u)  ? 2u
                                                    : (est_cap <= 16u) ? 3u
                                                    : (est_cap <= 28u) ? 4u
                                                                       : 0xffu;
                            cache->final_protos[wi] = proto;
                            cache->final_shapes[wi] = NULL;
                            cache->empty_shapes[wi] = esh ? js_dup_shape(esh) : NULL;
                            cache->final_epoch = rt->property_ic_epoch;
                        }
                    }
                }
            }
            JSShape *sh = find_hashed_shape_proto(ctx->rt, proto);
            if (likely(sh)) {
                sh = js_dup_shape(sh);
            } else {
                sh = js_new_shape(ctx, proto);
                if (unlikely(!sh))
                    return JS_EXCEPTION;
            }
            if (ep != 0 && cache->bp_state < 0 && (sh->is_hashed & 1) && sh->prop_count == 0 &&
                !rt->in_free && rt->gc_phase == JS_GC_PHASE_NONE &&
                !rt->malloc_state.malloc_limit) {
                if (cache->mono_empty_shape)
                    js_free_shape(rt, cache->mono_empty_shape);
                cache->mono_nt_shape = csh;
                cache->mono_proto = proto;
                cache->mono_proto_slot = (uint16_t)found_pslot;
                cache->mono_empty_shape = js_dup_shape(sh);
                cache->mono_epoch = ep;
            }
            return tjit_alloc_object_with_cap(ctx, sh, cache->init_prop_cap);
        }
    }
    return allow_fallback_create ? js_create_from_ctor(ctx, new_target, JS_CLASS_OBJECT)
                                 : JS_UNDEFINED;
}

static inline JSValue tjit_alloc_pooled_map_set_obj(JSContext *ctx, int magic)
{
    int class_id = JS_CLASS_MAP + magic;
    bool is_weak = ((magic & 2) != 0);
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely((unsigned)magic <= 3u && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && JS_IsObject(ctx->class_proto[class_id]) &&
               TJIT_NO_DUMP_FREE(rt))) {
        JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[class_id]);
        JSShape *sh = (JSShape *)jrt->coll_empty_shape[magic];
        if (unlikely(!sh || jrt->coll_empty_proto[magic] != (void *)proto || sh->proto != proto ||
                     sh->prop_count != 0 || sh->prop_size != 0)) {
            if (sh) {
                jrt->coll_empty_shape[magic] = NULL;
                jrt->coll_empty_proto[magic] = NULL;
                js_free_shape(rt, sh);
            }
            sh = find_hashed_shape_proto(rt, proto);
            if (sh && sh->prop_count == 0 && sh->prop_size == 0) {
                jrt->coll_empty_shape[magic] = js_dup_shape(sh);
                jrt->coll_empty_proto[magic] = proto;
            }
        }
        if (likely(sh && sh->prop_count == 0 && sh->prop_size == 0 && jrt->prom_obj_pool_n > 0 &&
                   (jrt->coll_state_pool_n > 0 ||
                    rt->malloc_state.malloc_size + sizeof(JSMapState) + 64u <=
                        rt->malloc_gc_threshold))) {
            JSMapState *s;
            if (likely(jrt->coll_state_pool_n > 0)) {
                s = (JSMapState *)jrt->coll_state_pool[--jrt->coll_state_pool_n];
                TJIT_ASAN_UNPOISON(s, sizeof(JSMapState));
                memset(s, 0, sizeof(JSMapState));
            } else {
                s = (JSMapState *)js_mallocz(ctx, sizeof(*s));
                if (unlikely(!s))
                    return JS_EXCEPTION;
            }
            init_list_head(&s->records);
            s->is_weak = is_weak;
#ifdef QJS_BASELINE_JIT
            s->hash_size = 2;
            s->hash_table = s->inline_buckets;
            init_list_head(&s->inline_buckets[0]);
            init_list_head(&s->inline_buckets[1]);
#else
            s->hash_size = 1;
            s->hash_table = (struct list_head *)js_malloc(ctx, sizeof(s->hash_table[0]));
            if (unlikely(!s->hash_table)) {
                js_free(ctx, s);
                return JS_EXCEPTION;
            }
            init_list_head(&s->hash_table[0]);
#endif
            s->record_count_threshold = 4;

            JSObject *p = (JSObject *)jrt->prom_obj_pool[--jrt->prom_obj_pool_n];
            p->class_id = (uint16_t)class_id;
            p->extensible = true;
            p->free_mark = 0;
            p->is_exotic = 0;
            p->fast_array = 0;
            p->is_constructor = 0;
            p->is_uncatchable_error = 0;
            p->tmp_mark = 0;
            p->is_HTMLDDA = 0;
            p->is_prototype = 0;
            p->turbo_obj_flags = 0;
            p->first_weak_ref = NULL;
            p->prop = NULL;
            p->u.map_state = s;
            p->shape = js_dup_shape(sh);
            JS_REF_COUNT(p) = 1;
            add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
            return JS_MKPTR(JS_TAG_OBJECT, p);
        }
    }
#endif
    return qjs_map_new_empty_fast(ctx, JS_UNDEFINED, class_id, is_weak);
}

static __maybe_unused int tjit_try_fast_new_map_set(JSContext *ctx, JSObject *ctor_p, int argc,
                                                    JSValue *call_argv, JSValue *out_rv)
{
    if (unlikely(ctor_p->u.cfunc.cproto != JS_CFUNC_constructor_magic ||
                 ctor_p->u.cfunc.c_function.constructor_magic != js_map_constructor ||
                 ctor_p->u.cfunc.realm != ctx || argc > 1))
        return 0;
    int magic = ctor_p->u.cfunc.magic;
    if (unlikely((unsigned)magic > 3u || !JS_IsObject(ctx->class_proto[JS_CLASS_MAP + magic])))
        return 0;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSObject *cproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_MAP + magic]);
    if (likely(jrt && rt->property_ic_epoch != 0 &&
               jrt->coll_ctor_epoch[magic] == rt->property_ic_epoch &&
               jrt->coll_ctor_cached[magic] == (void *)ctor_p &&
               jrt->coll_ctor_shape[magic] == (void *)ctor_p->shape &&
               jrt->coll_empty_proto[magic] == (void *)cproto)) {
        /* Epoch-verified collection constructor prototype intact */
    } else {
        JSProperty *pr = NULL;
        JSShapeProperty *prs = find_own_property(&pr, ctor_p, JS_ATOM_prototype);
        if (unlikely(!prs || (prs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                     JS_VALUE_GET_TAG(pr->u.value) != JS_TAG_OBJECT ||
                     JS_VALUE_GET_OBJ(pr->u.value) != cproto))
            return 0;
        if (jrt && rt->property_ic_epoch != 0) {
            ctor_p->is_prototype = true;
            jrt->coll_ctor_cached[magic] = ctor_p;
            jrt->coll_ctor_shape[magic] = ctor_p->shape;
            jrt->coll_empty_proto[magic] = cproto;
            jrt->coll_ctor_epoch[magic] = rt->property_ic_epoch;
        }
    }

    if (argc == 0 || JS_IsUndefined(call_argv[0]) || JS_IsNull(call_argv[0])) {
        JSValue rv = tjit_alloc_pooled_map_set_obj(ctx, magic);
        if (unlikely(JS_IsException(rv))) {
            *out_rv = JS_EXCEPTION;
            return -1;
        }
        *out_rv = rv;
        return 1;
    }

    /* Fast new Set(fast_array_or_set) when Set.prototype.add & iterator protocols are unmodified */
    if (magic == 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_OBJECT && !cproto->is_exotic) {
        JSProperty *apr = NULL;
        JSShapeProperty *aprs = find_own_property(&apr, cproto, JS_ATOM_add);
        if (likely(aprs && (aprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                   JS_VALUE_GET_TAG(apr->u.value) == JS_TAG_OBJECT)) {
            JSObject *add_fn = JS_VALUE_GET_OBJ(apr->u.value);
            if (likely(add_fn->class_id == JS_CLASS_C_FUNCTION &&
                       add_fn->u.cfunc.cproto == JS_CFUNC_generic_magic &&
                       add_fn->u.cfunc.c_function.generic_magic == js_map_set &&
                       add_fn->u.cfunc.magic == 1 && add_fn->u.cfunc.realm == ctx)) {
                JSObject *src = JS_VALUE_GET_OBJ(call_argv[0]);
                if (src->class_id == JS_CLASS_ARRAY && src->fast_array &&
                    src->shape == ctx->array_shape &&
                    JS_VALUE_GET_TAG(src->prop[0].u.value) == JS_TAG_INT &&
                    (uint32_t)JS_VALUE_GET_INT(src->prop[0].u.value) == src->u.array.count &&
                    src->u.array.count <= 64u && tjit_array_iter_intact(ctx, jrt) &&
                    tjit_iter_proto_no_return(ctx, jrt)) {
                    uint32_t n = src->u.array.count;
                    JSValue *vals = src->u.array.u.values;
                    /* Pre-validate that every element is fast-hashable without JS coercion side effects */
                    for (uint32_t i = 0; i < n; i++) {
                        int et = JS_VALUE_GET_TAG(vals[i]);
                        if (et != JS_TAG_INT && et != JS_TAG_STRING && et != JS_TAG_OBJECT &&
                            et != JS_TAG_BOOL && et != JS_TAG_NULL && et != JS_TAG_UNDEFINED &&
                            et != JS_TAG_SYMBOL && !JS_TAG_IS_FLOAT64(et))
                            return 0;
                    }
                    JSValue rv = tjit_alloc_pooled_map_set_obj(ctx, 1);
                    if (unlikely(JS_IsException(rv))) {
                        *out_rv = JS_EXCEPTION;
                        return -1;
                    }
                    JSMapState *s = JS_VALUE_GET_OBJ(rv)->u.map_state;
                    for (uint32_t i = 0; i < n; i++) {
                        JSValue k = vals[i];
                        if (JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(k)) &&
                            JS_VALUE_GET_FLOAT64(k) == 0.0)
                            k = js_int32(0);
                        int handled = 0;
                        JSMapRecord *mr = tjit_map_find_fast(ctx, s, k, &handled);
                        if (unlikely(!handled)) {
                            JS_FreeValue(ctx, rv);
                            return 0;
                        }
                        if (!mr) {
                            mr = map_add_record(ctx, s, k);
                            if (unlikely(!mr)) {
                                JS_FreeValue(ctx, rv);
                                *out_rv = JS_EXCEPTION;
                                return -1;
                            }
                            mr->value = JS_UNDEFINED;
                        }
                    }
                    *out_rv = rv;
                    return 1;
                }
                if (src->class_id == JS_CLASS_SET && !src->is_exotic &&
                    src->shape->prop_count == 0 && src->shape->proto == cproto &&
                    src->u.map_state != NULL && src->u.map_state->record_count <= 64u &&
                    tjit_set_iter_intact(ctx, jrt) && tjit_iter_proto_no_return(ctx, jrt)) {
                    JSMapState *src_s = src->u.map_state;
                    struct list_head *el;
                    list_for_each(el, &src_s->records)
                    {
                        JSMapRecord *smr = list_entry(el, JSMapRecord, link);
                        if (!smr->empty) {
                            int et = JS_VALUE_GET_TAG(smr->key);
                            if (et != JS_TAG_INT && et != JS_TAG_STRING && et != JS_TAG_OBJECT &&
                                et != JS_TAG_BOOL && et != JS_TAG_NULL && et != JS_TAG_UNDEFINED &&
                                et != JS_TAG_SYMBOL && !JS_TAG_IS_FLOAT64(et))
                                return 0;
                        }
                    }
                    JSValue rv = tjit_alloc_pooled_map_set_obj(ctx, 1);
                    if (unlikely(JS_IsException(rv))) {
                        *out_rv = JS_EXCEPTION;
                        return -1;
                    }
                    JSMapState *dst_s = JS_VALUE_GET_OBJ(rv)->u.map_state;
                    list_for_each(el, &src_s->records)
                    {
                        JSMapRecord *smr = list_entry(el, JSMapRecord, link);
                        if (!smr->empty) {
                            int handled = 0;
                            JSMapRecord *mr = tjit_map_find_fast(ctx, dst_s, smr->key, &handled);
                            if (unlikely(!handled)) {
                                JS_FreeValue(ctx, rv);
                                return 0;
                            }
                            if (!mr) {
                                mr = map_add_record(ctx, dst_s, smr->key);
                                if (unlikely(!mr)) {
                                    JS_FreeValue(ctx, rv);
                                    *out_rv = JS_EXCEPTION;
                                    return -1;
                                }
                                mr->value = JS_UNDEFINED;
                            }
                        }
                    }
                    *out_rv = rv;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static __maybe_unused int tjit_asm_new_map_set(TJitState *st, JSValue *call_argv, int argc)
{
    if (unlikely(argc > 1 || JS_VALUE_GET_TAG(call_argv[-2]) != JS_TAG_OBJECT))
        return -1;
    JSContext *ctx = st->ctx;
    JSObject *ctor_p = JS_VALUE_GET_OBJ(call_argv[-2]);
    JSValue rv = JS_UNDEFINED;
    int rc = tjit_try_fast_new_map_set(ctx, ctor_p, argc, call_argv, &rv);
    if (rc == 0)
        return -1;
    if (unlikely(rc < 0)) {
        if (st->sf == NULL)
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    if (argc == 1)
        tjit_dec_or_free_val(ctx, call_argv[0]);
    JS_REF_COUNT(ctor_p) -= 2;
    tjit_copy_jsval_gpr(&call_argv[-2], &rv);
    return 0;
}

static __maybe_unused int tjit_asm_complete_ctor(TJitState *st, JSValue *call_argv, int argc,
                                                 TJitCtorCache *cache);

static __maybe_unused int tjit_slow_call_ctor(TJitState *st, int argc, TJitCtorCache *cache)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (unlikely(st->sf == NULL))
        tjit_lazy_init_leaf_sf(st);
    st->sf->cur_pc = st->pc + 1;
    JSValue *call_argv = sp - argc;
    JSValue func_obj = call_argv[-2];
    JSValue new_target = call_argv[-1];
    JSValue ret = JS_UNDEFINED;
    int handled = 0;

    if (likely(JS_VALUE_GET_TAG(func_obj) == JS_TAG_OBJECT &&
               JS_VALUE_GET_TAG(new_target) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(func_obj);
        JSObject *nt_p = JS_VALUE_GET_OBJ(new_target);
        if (p == nt_p && p->class_id == JS_CLASS_C_FUNCTION && p->is_constructor) {
            if (tjit_try_fast_new_map_set(ctx, p, argc, call_argv, &ret) != 0)
                handled = 1;
        }
        if (!handled && likely(p->class_id == JS_CLASS_BYTECODE_FUNCTION && p->is_constructor &&
                               nt_p->is_constructor)) {
            JSFunctionBytecode *cb = p->u.func.function_bytecode;
            if (cb->is_derived_class_constructor) {
                int drc = tjit_direct_call_js_nt(ctx, func_obj, JS_UNDEFINED, new_target, argc,
                                                 call_argv, &ret, 1);
                if (drc == 0) {
                    handled = 1;
                } else if (drc > 0) {
                    return 1;
                }
            } else {
                if (p == nt_p && cb->func_kind == JS_FUNC_NORMAL && cb->byte_code_len == 21 &&
                    cb->arg_count == 0 && cb->var_count == 2 && cb->var_ref_count == 0 &&
                    cb->realm == ctx && cb->byte_code_buf) {
                    /* Cut J: zero-copy forwarding for `function() { this.<init>.apply(this, arguments); }`.
                     * Must run BEFORE the generic `cb->tjit_code` check so compiling the wrapper under
                     * `TJIT_FLAG_NEEDS_FULL_STATE` never shadows Cut J or wastes a `this_obj` alloc. */
                    const uint8_t *wbc = cb->byte_code_buf;
                    if (wbc[0] == OP_push_this && wbc[1] == OP_put_loc0 &&
                        wbc[2] == OP_special_object &&
                        (wbc[3] == OP_SPECIAL_OBJECT_ARGUMENTS ||
                         wbc[3] == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) &&
                        wbc[4] == OP_put_loc1 && wbc[5] == OP_get_loc0 && wbc[6] == OP_get_field &&
                        wbc[11] == OP_get_field2 && get_u32(wbc + 12) == JS_ATOM_apply &&
                        wbc[16] == OP_get_loc0_loc1 && wbc[17] == OP_call_method &&
                        get_u16(wbc + 18) == 2 && wbc[20] == OP_return_undef) {
                        JSValue this_obj = tjit_ctor_alloc_this(ctx, new_target, p, cache, 1);
                        if (unlikely(JS_IsException(this_obj)))
                            return 1;
                        JSObject *proto0 = JS_VALUE_GET_OBJ(this_obj)->shape->proto;
                        JSObject *fproto = JS_VALUE_GET_OBJ(ctx->function_proto);
                        JSValue init_fn_val = JS_UNDEFINED;
                        int verified_apply = 0;
                        if (likely(cache && cache->wrap_cb == cb && cache->init_epoch &&
                                   cache->init_epoch == ctx->rt->property_ic_epoch &&
                                   cache->ctor_shape == p->shape && proto0 &&
                                   proto0->shape == cache->proto_shape && fproto &&
                                   fproto->shape == cache->fproto_shape)) {
                            JSValue iv = proto0->prop[cache->init_slot].u.value;
                            JSValue av = fproto->prop[cache->apply_slot].u.value;
                            if (likely(JS_VALUE_GET_TAG(iv) == JS_TAG_OBJECT &&
                                       JS_VALUE_GET_OBJ(iv)->shape == cache->init_fn_shape &&
                                       JS_VALUE_GET_OBJ(iv)->class_id ==
                                           JS_CLASS_BYTECODE_FUNCTION &&
                                       JS_VALUE_GET_TAG(av) == JS_TAG_OBJECT &&
                                       JS_VALUE_GET_OBJ(av) == cache->cached_apply_fn)) {
                                init_fn_val = iv;
                                verified_apply = 1;
                            }
                        }
                        if (!verified_apply) {
                            JSAtom init_atom = (JSAtom)get_u32(wbc + 7);
                            JSObject *cur = proto0;
                            JSProperty *init_pr = NULL;
                            int init_hop = -1;
                            for (int hop = 0; hop < 4 && cur; hop++) {
                                if (cur->is_exotic)
                                    break;
                                JSProperty *pr = NULL;
                                JSShapeProperty *prs = find_own_property(&pr, cur, init_atom);
                                if (prs) {
                                    if ((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
                                        init_fn_val = pr->u.value;
                                        init_pr = pr;
                                        init_hop = hop;
                                    }
                                    break;
                                }
                                cur = cur->shape->proto;
                            }
                            if (JS_VALUE_GET_TAG(init_fn_val) == JS_TAG_OBJECT) {
                                JSObject *ifo = JS_VALUE_GET_OBJ(init_fn_val);
                                if (ifo->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                                    !ifo->is_exotic && ifo->shape->proto == fproto) {
                                    JSProperty *apr = NULL;
                                    if (!find_own_property(&apr, ifo, JS_ATOM_apply)) {
                                        JSShapeProperty *aprs =
                                            find_own_property(&apr, fproto, JS_ATOM_apply);
                                        if (aprs &&
                                            (aprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                            JS_VALUE_GET_TAG(apr->u.value) == JS_TAG_OBJECT &&
                                            JS_VALUE_GET_OBJ(apr->u.value)->class_id ==
                                                JS_CLASS_C_FUNCTION &&
                                            JS_VALUE_GET_OBJ(apr->u.value)
                                                    ->u.cfunc.c_function.generic_magic ==
                                                js_function_apply) {
                                            verified_apply = 1;
                                            if (cache && init_hop == 0 && proto0 &&
                                                !proto0->is_exotic &&
                                                cache->ctor_shape == p->shape &&
                                                ctx->rt->property_ic_epoch) {
                                                p->is_prototype = true;
                                                proto0->is_prototype = true;
                                                fproto->is_prototype = true;
                                                cache->wrap_cb = cb;
                                                cache->proto_shape = proto0->shape;
                                                cache->init_slot =
                                                    (uint32_t)(init_pr - proto0->prop);
                                                cache->init_fn_shape = ifo->shape;
                                                cache->fproto_shape = fproto->shape;
                                                cache->apply_slot = (uint32_t)(apr - fproto->prop);
                                                cache->cached_apply_fn =
                                                    JS_VALUE_GET_OBJ(apr->u.value);
                                                cache->init_epoch = ctx->rt->property_ic_epoch;
                                                uint16_t init_est =
                                                    tjit_estimate_ctor_prop_cap(ifo, ifo);
                                                if (init_est > cache->init_prop_cap)
                                                    cache->init_prop_cap = init_est;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        if (verified_apply) {
                            JSFunctionBytecode *icb =
                                JS_VALUE_GET_OBJ(init_fn_val)->u.func.function_bytecode;
                            int drc = -1;
                            JSValue init_ret = JS_UNDEFINED;
                            if (!icb->tjit_code && ctx->rt->tjit_rt && ctx->rt->tjit_rt->enabled &&
                                icb->tjit_hotness != UINT32_MAX) {
                                TJitCode *ijc = tjit_compile_function_ex(
                                    icb->realm, icb,
                                    JS_VALUE_GET_OBJ(init_fn_val)->u.func.var_refs);
                                if (ijc)
                                    tjit_bind_code(icb, ijc);
                                else
                                    icb->tjit_hotness = UINT32_MAX;
                            }
                            if (icb->tjit_code && !icb->tjit_code->disabled &&
                                (icb->tjit_code->flags & TJIT_FLAG_FAST_CALL) &&
                                !((icb->tjit_code->flags & TJIT_FLAG_NEEDS_FULL_STATE) &&
                                  !(icb->tjit_code->flags & TJIT_FLAG_HAS_LOOP))) {
                                if (icb->tjit_code->flags & TJIT_FLAG_NO_PUT_ARG) {
                                    drc = tjit_direct_call_js(ctx, init_fn_val, this_obj, argc,
                                                              call_argv, &init_ret);
                                } else if (argc <= 16) {
                                    JSValue tmp_argv[16];
                                    for (int i = 0; i < argc; i++)
                                        tmp_argv[i] = JS_DupValue(ctx, call_argv[i]);
                                    drc = tjit_direct_call_js(ctx, init_fn_val, this_obj, argc,
                                                              tmp_argv, &init_ret);
                                    for (int i = 0; i < argc; i++)
                                        JS_FreeValue(ctx, tmp_argv[i]);
                                }
                            }
                            if (drc == 0) {
                                if (unlikely(JS_VALUE_HAS_REF_COUNT(init_ret)))
                                    JS_FreeValue(ctx, init_ret);
                                ret = this_obj;
                                handled = 1;
                            } else if (drc > 0) {
                                JS_FreeValue(ctx, this_obj);
                                return 1;
                            }
                        }
                        if (!handled)
                            JS_FreeValue(ctx, this_obj);
                    }
                }
                if (!handled) {
                    JSValue bp_this = JS_UNDEFINED;
                    int bp_dbg_ok = 1;
#ifdef QJS_DEBUGGER
                    if (unlikely(ctx->rt->debugger != NULL)) {
                        const QJSDebugHostHead *dh = (const QJSDebugHostHead *)ctx->rt->debugger;
                        if (dh->eval_top != NULL ||
                            (dh->active_session != NULL && dh->debug_interp_enabled))
                            bp_dbg_ok = 0;
                    }
#endif
                    /* Warm boilerplate cache (bp_complete / final_shapes) even for ES6 class
                     * constructors with OP_check_ctor (TJIT_FLAG_NEEDS_FULL_STATE && !HAS_LOOP)
                     * so direct_ctor_stub's zero-frame tjit_asm_complete_ctor activates. */
                    if (bp_dbg_ok && cache && cache->bp_state >= 0 && !nt_p->is_exotic &&
                        cb->realm == ctx && cb->byte_code_buf) {
                        if (cache->bp_state == 1 && cache->bp_complete && cache->bp_cb == cb) {
                            int brc = tjit_asm_complete_ctor(st, call_argv, argc, cache);
                            if (brc == 0) {
                                st->sp = call_argv - 1;
                                return 0;
                            }
                            if (unlikely(brc > 0))
                                return 1;
                        } else if (cache->bp_state == 0) {
                            bp_this = tjit_ctor_alloc_this(ctx, new_target, p, cache, 0);
                            if (unlikely(JS_IsException(bp_this)))
                                return 1;
                            if (cache->bp_state == 1 && cache->bp_complete && cache->bp_cb == cb) {
                                if (!JS_IsUndefined(bp_this)) {
                                    JS_FreeValue(ctx, bp_this);
                                    bp_this = JS_UNDEFINED;
                                }
                                int brc = tjit_asm_complete_ctor(st, call_argv, argc, cache);
                                if (brc == 0) {
                                    st->sp = call_argv - 1;
                                    return 0;
                                }
                                if (unlikely(brc > 0))
                                    return 1;
                            }
                        }
                    }
                    if (!cb->tjit_code && cb->tjit_hotness != UINT32_MAX && ctx->rt->tjit_rt &&
                        ctx->rt->tjit_rt->enabled && cb->byte_code_buf) {
                        uint32_t ch = cb->tjit_hotness + 1u;
                        if (tjit_should_compile_hot(ctx->rt->tjit_rt, cb, ch)) {
                            cb->tjit_hotness = ch;
                            TJitCode *cjc =
                                tjit_compile_function_ex(cb->realm, cb, p->u.func.var_refs);
                            if (cjc)
                                tjit_bind_code(cb, cjc);
                            else
                                cb->tjit_hotness = UINT32_MAX;
                        }
                    }
                    if (cb->tjit_code && !cb->tjit_code->disabled &&
                        (cb->tjit_code->flags & TJIT_FLAG_FAST_CALL) &&
                        !((cb->tjit_code->flags & TJIT_FLAG_NEEDS_FULL_STATE) &&
                          !(cb->tjit_code->flags & TJIT_FLAG_HAS_LOOP))) {
                        JSValue this_obj = JS_IsUndefined(bp_this)
                                               ? tjit_ctor_alloc_this(ctx, new_target, p, cache, 1)
                                               : bp_this;
                        bp_this = JS_UNDEFINED;
                        if (unlikely(JS_IsException(this_obj)))
                            return 1;
                        int drc = tjit_direct_call_js_nt(ctx, func_obj, this_obj, new_target, argc,
                                                         call_argv, &ret, 1);
                        if (drc == 0) {
                            if (JS_IsObject(ret)) {
                                JS_FreeValue(ctx, this_obj);
                            } else {
                                JS_FreeValue(ctx, ret);
                                ret = this_obj;
                            }
                            handled = 1;
                        } else if (drc > 0) {
                            JS_FreeValue(ctx, this_obj);
                            return 1;
                        } else {
                            JS_FreeValue(ctx, this_obj);
                        }
                    }
                    if (!JS_IsUndefined(bp_this))
                        JS_FreeValue(ctx, bp_this);
                }
            }
        }
    }

    if (handled && cache && JS_VALUE_GET_TAG(ret) == JS_TAG_OBJECT) {
        uint32_t ps = (uint32_t)JS_VALUE_GET_OBJ(ret)->shape->prop_size;
        if (ps > cache->init_prop_cap && ps <= 32)
            cache->init_prop_cap = (uint16_t)ps;
    }
    if (!handled) {
        ret = JS_CallConstructorInternal(ctx, func_obj, new_target, argc, call_argv, 0);
        if (unlikely(JS_IsException(ret)))
            return 1;
    }
    for (int i = -2; i < argc; i++) {
        if (JS_VALUE_HAS_REF_COUNT(call_argv[i]))
            JS_FreeValue(ctx, call_argv[i]);
    }
    call_argv[-2] = ret;
    st->sp = call_argv - 1;
    return 0;
}

static __maybe_unused int tjit_asm_complete_ctor(TJitState *st, JSValue *call_argv, int argc,
                                                 TJitCtorCache *cache)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    uint64_t ep = rt->property_ic_epoch;
    if (unlikely(
            !ep || !qjs_tjit_pools_allowed(rt) || cache->bp_state != 1 || !cache->bp_complete ||
            !cache->final_cnt || rt->malloc_state.malloc_limit ||
            (cache->final_epoch != ep &&
             !tjit_revalidate_ctor_final_epoch(ctx, JS_VALUE_GET_OBJ(call_argv[-2]), cache, ep))))
        return -1;
    JSObject *p_fn = JS_VALUE_GET_OBJ(call_argv[-2]);
    JSObject *nt_obj = JS_VALUE_GET_OBJ(call_argv[-1]);
    JSFunctionBytecode *cb = p_fn->u.func.function_bytecode;
    if (unlikely(cb != cache->bp_cb || cb->realm != ctx))
        return -1;
    if (cache->bp_has_field_init_vref &&
        unlikely(!p_fn->u.func.var_refs || !p_fn->u.func.var_refs[0] ||
                 !p_fn->u.func.var_refs[0]->pvalue ||
                 !JS_IsUndefined(*p_fn->u.func.var_refs[0]->pvalue)))
        return -1;
    JSShape *csh = nt_obj->shape;
    JSShape *fsh = NULL;
    uint32_t need_cap = 0;
    for (uint32_t w = 0; w < cache->final_cnt; w++) {
        if (cache->final_nt_shapes[w] == csh) {
            uint32_t ps = cache->final_proto_slots[w];
            if (likely(ps < (uint32_t)csh->prop_count)) {
                JSValue pv = nt_obj->prop[ps].u.value;
                if (likely(JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(pv) == cache->final_protos[w])) {
                    fsh = cache->final_shapes[w];
                    need_cap = cache->final_caps[w];
                }
            }
            break;
        }
    }
    if (unlikely(!fsh))
        return -1;
    uint32_t kcnt = cache->bp_count;
    if ((uint32_t)fsh->prop_size > need_cap)
        need_cap = (uint32_t)fsh->prop_size;

    /* G6-5a: Pre-verify all TJIT_BP_ARG_PROP reads BEFORE allocating `obj` so any getter/non-obj/shape miss
     * cleanly returns -1 to the standard constructor call path with 0 allocations or side effects! */
    JSValue arg_prop_vals[28], ext_val = JS_UNDEFINED;
    if (cache->bp_has_ext && unlikely(!tjit_verify_ctor_ext_read(ctx, p_fn, cache, &ext_val)))
        return -1;
    for (uint32_t k = 0; k < kcnt; k++) {
        if (cache->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
            uint32_t aidx = cache->bp_ops[k].arg_idx;
            if (unlikely(aidx >= (uint32_t)argc ||
                         JS_VALUE_GET_TAG(call_argv[aidx]) != JS_TAG_OBJECT))
                return -1;
            JSObject *ao = JS_VALUE_GET_OBJ(call_argv[aidx]);
            if (unlikely(ao->is_exotic))
                return -1;
            JSShape *ash = ao->shape;
            uint16_t cslot = cache->bp_ops[k].cached_slot;
            if (likely(cache->bp_arg_shapes[aidx] == ash && cslot < (uint32_t)ash->prop_count)) {
                JSShapeProperty *aprs = &get_shape_prop(ash)[cslot];
                if (likely(aprs->atom == (JSAtom)cache->bp_ops[k].imm &&
                           (aprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                    JSValue av = ao->prop[cslot].u.value;
                    if (likely(!JS_IsUninitialized(av))) {
                        arg_prop_vals[k] = av;
                        continue;
                    }
                }
            }
            JSProperty *apr = NULL;
            JSShapeProperty *aprs = find_own_property(&apr, ao, (JSAtom)cache->bp_ops[k].imm);
            if (!aprs || (aprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                JS_IsUninitialized(apr->u.value))
                return -1;
            if (cache->bp_arg_shapes[aidx] != ash) {
                for (uint32_t m = 0; m < kcnt; m++) {
                    if (cache->bp_ops[m].kind == TJIT_BP_ARG_PROP &&
                        cache->bp_ops[m].arg_idx == aidx)
                        cache->bp_ops[m].cached_slot = 0xffffu;
                }
                if (ash->is_hashed) {
                    ash->is_hashed |= JS_IC_MEGA_CACHED;
                    if (rt->property_ic_mega_epoch == 0)
                        rt->property_ic_mega_epoch = 1;
                }
                cache->bp_arg_shapes[aidx] = ash;
            }
            cache->bp_ops[k].cached_slot = (uint16_t)(apr - ao->prop);
            arg_prop_vals[k] = apr->u.value;
        }
    }
    {
        int has_ap = 0, all_ap_hashed = 1;
        for (uint32_t k = 0; k < kcnt; k++) {
            if (cache->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
                has_ap = 1;
                JSShape *ash2 = cache->bp_arg_shapes[cache->bp_ops[k].arg_idx];
                if (!ash2 || !ash2->is_hashed) {
                    all_ap_hashed = 0;
                    break;
                }
                if (!(ash2->is_hashed & JS_IC_MEGA_CACHED)) {
                    ash2->is_hashed |= JS_IC_MEGA_CACHED;
                    if (rt->property_ic_mega_epoch == 0)
                        rt->property_ic_mega_epoch = 1;
                }
            }
        }
        if (has_ap)
            cache->arg_mega_epoch =
                (all_ap_hashed && rt->property_ic_mega_epoch != 0) ? rt->property_ic_mega_epoch : 0;
    }

    /* AO4b: Pre-check pooled empty array availability when constructor initializes `this.x = []` */
    TJitRuntime *jrt = rt->tjit_rt;
    uint32_t need_empty_arrs = 0;
    for (uint32_t k = 0; k < kcnt; k++) {
        if (cache->bp_ops[k].kind == TJIT_BP_EMPTY_ARR)
            need_empty_arrs++;
    }
    if (need_empty_arrs > 0u) {
        JSShape *ash_e = ctx->array_shape;
        if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) ||
                     rt->malloc_state.malloc_limit || TJIT_DUMP_FREE(rt) || !ash_e ||
                     !ash_e->is_hashed || ash_e->prop_count != 1 ||
                     get_shape_prop(ash_e)[0].atom != JS_ATOM_length ||
                     (get_shape_prop(ash_e)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) !=
                         JS_PROP_WRITABLE ||
                     jrt->arr_pool_ctx != (void *)ctx || jrt->arr_pool_n < need_empty_arrs))
            return -1;
    }

    /* Allocate object directly from pool (without zeroing props twice!) or GC-safe heap fallback */
    JSObject *obj = NULL;
    if (likely(jrt != NULL && cache->final_cnt >= 1u && cache->final_shapes[0] != NULL)) {
        uint32_t cbi = (uint32_t)((((uintptr_t)cb >> 4) ^ ((uintptr_t)cb >> 13)) & 15u);
        jrt->ctor_bc_cache[cbi].bp_cb = cb;
        jrt->ctor_bc_cache[cbi].cc = cache;
    }
    if (likely(need_cap <= 28u && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               TJIT_NO_DUMP_FREE(rt))) {
        int bkt = (need_cap <= 2u)    ? 0
                  : (need_cap <= 4u)  ? 1
                  : (need_cap <= 8u)  ? 2
                  : (need_cap <= 16u) ? 3
                                      : 4;
        if (likely(jrt->obj_pool_n[bkt] > 0 || jrt->obj_pool_ext_n[bkt] > 0)) {
            obj = (jrt->obj_pool_n[bkt] > 0)
                      ? (JSObject *)jrt->obj_pool[bkt][--jrt->obj_pool_n[bkt]]
                      : (JSObject *)jrt->obj_pool_ext[bkt][--jrt->obj_pool_ext_n[bkt]];
            TJIT_ASAN_UNPOISON(obj, sizeof(JSObject));
            obj->class_id = JS_CLASS_OBJECT;
            obj->extensible = true;
            obj->free_mark = 0;
            obj->is_exotic = 0;
            obj->fast_array = 0;
            obj->is_constructor = 0;
            obj->is_uncatchable_error = 0;
            obj->tmp_mark = 0;
            obj->is_HTMLDDA = 0;
            obj->is_prototype = 0;
            obj->turbo_obj_flags &= 32u;
            obj->first_weak_ref = NULL;
            obj->u.opaque = NULL;
            obj->shape = js_dup_shape(fsh);
            JS_REF_COUNT(obj) = 1;
            add_gc_object(rt, &obj->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        }
    }
    if (unlikely(!obj)) {
        if (st->sf == NULL)
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        st->sf->cur_sp = call_argv + argc;
        JSValue ov = tjit_alloc_object_with_cap(ctx, js_dup_shape(fsh), need_cap);
        st->sf->cur_sp = NULL;
        if (unlikely(JS_IsException(ov))) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        obj = JS_VALUE_GET_OBJ(ov);
    }

    JSProperty *restrict props = obj->prop;
    const TJitBpOp *restrict ops = cache->bp_ops;
    JSValue *restrict cpool = cb->cpool;
    int all_acyclic_val = (kcnt >= 1u && kcnt == (uint32_t)fsh->prop_count);
    for (uint32_t k = 0; k < kcnt; k++) {
        JSValue v;
        switch (ops[k].kind) {
        case TJIT_BP_UNDEF:
            v = JS_UNDEFINED;
            all_acyclic_val = 0;
            break;
        case TJIT_BP_NULL:
            v = JS_NULL;
            all_acyclic_val = 0;
            break;
        case TJIT_BP_BOOL:
            v = JS_NewBool(ctx, ops[k].imm);
            break;
        case TJIT_BP_INT32:
            v = JS_NewInt32(ctx, ops[k].imm);
            break;
        case TJIT_BP_EMPTY_STR:
            v = js_empty_string(rt);
            break;
        case TJIT_BP_CONST:
            v = js_dup(cpool[ops[k].imm]);
            break;
        case TJIT_BP_EXT:
            v = js_dup(ext_val);
            break;
        case TJIT_BP_ARG:
            v = ((uint32_t)ops[k].imm < (uint32_t)argc) ? js_dup(call_argv[ops[k].imm])
                                                        : JS_UNDEFINED;
            break;
        case TJIT_BP_ARG_PROP:
            v = js_dup(arg_prop_vals[k]);
            break;
        case TJIT_BP_EMPTY_ARR: {
            if (likely(jrt && jrt->arr_pool_ctx == (void *)ctx && jrt->arr_pool_n > 0 &&
                       ctx->array_shape)) {
                JSObject *ap = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
                ap->shape = js_dup_shape(ctx->array_shape);
                ap->class_id = JS_CLASS_ARRAY;
                ap->extensible = true;
                ap->free_mark = 0;
                ap->is_exotic = 1;
                ap->fast_array = 1;
                ap->is_constructor = 0;
                ap->is_uncatchable_error = 0;
                ap->tmp_mark = 0;
                ap->is_HTMLDDA = 0;
                ap->is_prototype = 0;
                ap->turbo_obj_flags &= 32u;
                ap->first_weak_ref = NULL;
                ap->u.array.count = 0;
                ap->prop[0].u.value = js_int32(0);
                JS_REF_COUNT(ap) = 1;
                add_gc_object(rt, &ap->header, JS_GC_OBJ_TYPE_JS_OBJECT);
                v = JS_MKPTR(JS_TAG_OBJECT, ap);
            } else {
                v = JS_NewArray(ctx);
                if (unlikely(JS_IsException(v))) {
                    for (uint32_t j = k; j < kcnt; j++)
                        props[j].u.value = JS_UNDEFINED;
                    JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, obj));
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
            }
            all_acyclic_val = 0;
            break;
        }
        default:
            v = JS_UNDEFINED;
            break;
        }
        uint32_t vt = (uint32_t)JS_VALUE_GET_TAG(v);
        if (vt == (uint32_t)JS_TAG_NULL || vt == (uint32_t)JS_TAG_UNDEFINED ||
            (uint32_t)(vt - (uint32_t)JS_TAG_FUNCTION_BYTECODE) <= 1u)
            all_acyclic_val = 0;
        props[k].u.value = v;
    }
    (void)all_acyclic_val;

    /* Release arguments, func_obj, and new_target cleanly */
    for (int i = 0; i < argc; i++) {
        JSValue av = call_argv[i];
        if ((uint32_t)JS_VALUE_GET_TAG(av) >= (uint32_t)JS_TAG_FIRST) {
            void *aptr = JS_VALUE_GET_PTR(av);
            if (likely(JS_REF_COUNT(aptr) > 1))
                JS_REF_COUNT(aptr)--;
            else
                JS_FreeValue(ctx, av);
        }
    }
    if (likely(p_fn == nt_obj && JS_REF_COUNT(p_fn) > 2)) {
        JS_REF_COUNT(p_fn) -= 2;
    } else if (likely(p_fn != nt_obj && JS_REF_COUNT(p_fn) > 1 && JS_REF_COUNT(nt_obj) > 1)) {
        JS_REF_COUNT(p_fn)--;
        JS_REF_COUNT(nt_obj)--;
    } else {
        JS_FreeValue(ctx, call_argv[-2]);
        JS_FreeValue(ctx, call_argv[-1]);
    }
    call_argv[-2] = JS_MKPTR(JS_TAG_OBJECT, obj);
    return 0;
}

static __maybe_unused __attribute__((hot)) JSObject *
tjit_asm_ctor_alloc_this(TJitState *st, JSObject *nt_obj, JSObject *p, TJitCtorCache *cache)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    if (st->sf != NULL) {
        st->sf->cur_pc = st->pc + 1;
    } else if (unlikely(!cache || nt_obj->is_exotic || rt->malloc_state.malloc_limit != 0 ||
                        rt->malloc_state.malloc_size + 4096u > rt->malloc_gc_threshold ||
                        (cache->bp_state == 0) || (cache->bp_state == 1 && cache->final_cnt == 0) ||
                        (cache->bp_state < 0 && cache->mono_empty_shape == NULL))) {
        tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
    }
    JSValue v = tjit_ctor_alloc_this(ctx, JS_MKPTR(JS_TAG_OBJECT, nt_obj), p, cache, 1);
    if (unlikely(JS_IsException(v)))
        return NULL;
    return JS_VALUE_GET_OBJ(v);
}

static __maybe_unused void tjit_asm_free_obj(JSContext *ctx, JSObject *obj)
{
    if (JS_REF_COUNT(obj) > 1) {
        JS_REF_COUNT(obj)--;
        return;
    }
    if (likely(tjit_try_fast_free_leaf_obj(ctx->rt, obj)))
        return;
    JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, obj));
}

/* TS2-5b: Pooled fast `new Array()` / `new Array(len)` / `new Array(a, b, ...)` constructor!
 * Preserves exact ECMAScript hole semantics (`0 in new Array(4) === false`, `count = 0, prop[0] = 4`)
 * while reusing jrt->arr_pool (capacity 8) in 0 js_mallocs!
 * Returns: 0 = handled (call_argv[-2] = new array), 1 = exception, -1 = fallback to slow_lbl */
static __maybe_unused int tjit_asm_new_promise(TJitState *st, JSValue *call_argv, int argc);
static __maybe_unused int tjit_asm_new_array(TJitState *st, JSValue *call_argv, int argc)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSShape *ash = ctx->array_shape;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) ||
                 rt->malloc_state.malloc_limit != 0 || TJIT_DUMP_FREE(rt) || !ash ||
                 !ash->is_hashed || ash->prop_count != 1 ||
                 JS_VALUE_GET_TAG(ctx->array_ctor) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_OBJ(call_argv[-2]) != JS_VALUE_GET_OBJ(ctx->array_ctor) ||
                 get_shape_prop(ash)[0].atom != JS_ATOM_length ||
                 (get_shape_prop(ash)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) !=
                     JS_PROP_WRITABLE))
        return -1;

    uint32_t init_count = 0;
    int32_t init_len = 0;
    if (argc == 0) {
        init_count = 0;
        init_len = 0;
    } else if (argc == 1) {
        int tag0 = JS_VALUE_GET_TAG(call_argv[0]);
        if (tag0 == JS_TAG_INT) {
            int32_t n = JS_VALUE_GET_INT(call_argv[0]);
            if (unlikely(n < 0))
                return -1; /* negative -> RangeError via slow path */
            init_count = 0;
            init_len = n;
        } else if (tag0 == JS_TAG_FLOAT64) {
            return -1; /* float -> exact ToArrayLength validation via slow path */
        } else {
            init_count = 1;
            init_len = 1;
        }
    } else if (argc <= 8) {
        init_count = (uint32_t)argc;
        init_len = argc;
    } else {
        return -1;
    }

    if (unlikely(jrt->arr_pool_ctx != (void *)ctx)) {
        while (jrt->arr_pool_n > 0) {
            JSObject *oldp = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
            js_free_rt(rt, oldp->u.array.u.values);
            if (!tjit_obj_inline_prop_current(oldp))
                js_free_rt(rt, oldp->prop);
            js_free_rt(rt, oldp);
        }
        jrt->arr_pool_ctx = ctx;
        jrt->arr_pool_ash = NULL;
    }

    JSObject *p = NULL;
    int from_arr_pool = 0;
    if (likely(jrt->arr_pool_n > 0)) {
        p = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
        p->shape = js_dup_shape(ash);
        from_arr_pool = 1;
    } else {
        if (st->sf == NULL)
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        js_trigger_gc(rt, sizeof(JSObject) + sizeof(JSProperty) + 8u * sizeof(JSValue));
        p = (JSObject *)js_malloc(ctx, sizeof(JSObject));
        if (unlikely(!p)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        p->prop = (JSProperty *)js_malloc(ctx, sizeof(JSProperty) *
                                                   (ash->prop_size ? ash->prop_size : 1));
        if (unlikely(!p->prop)) {
            js_free(ctx, p);
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        p->u.array.u.values = (JSValue *)js_malloc(ctx, 8u * sizeof(JSValue));
        if (unlikely(!p->u.array.u.values)) {
            js_free(ctx, p->prop);
            js_free(ctx, p);
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        p->shape = js_dup_shape(ash);
    }
    p->class_id = JS_CLASS_ARRAY;
    p->extensible = true;
    p->free_mark = 0;
    p->is_exotic = 1;
    p->fast_array = 1;
    p->is_constructor = 0;
    p->is_uncatchable_error = 0;
    p->tmp_mark = 0;
    p->is_HTMLDDA = 0;
    p->is_prototype = 0;
    p->turbo_obj_flags = from_arr_pool ? (p->turbo_obj_flags & 32u) : 0;
    p->first_weak_ref = NULL;
    p->u.array.u1.size = 8;
    p->u.array.count = init_count;
    p->prop[0].u.value = js_int32(init_len);
    if (init_count > 0)
        memcpy(p->u.array.u.values, call_argv, (size_t)init_count * sizeof(JSValue));
    JS_REF_COUNT(p) = 1;
    add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    /* Release func_obj (call_argv[-2]) & new_target (call_argv[-1]); p == both & p->rc > 2 verified! */
    JSObject *ctor_p = JS_VALUE_GET_OBJ(call_argv[-2]);
    JS_REF_COUNT(ctor_p) -= 2;
    call_argv[-2] = JS_MKPTR(JS_TAG_OBJECT, p);
    return 0;
}

/* Shared Pure-ASM Direct JIT-to-JIT Constructor Stub (Cut F):
 * Inputs: RBX = st, R12 = ctx, R13 = sp, RSI = argc, RDX = TJitCtorCache*, RCX = cur_pc
 * Outputs: RAX = 0 (ok, R13 = call_argv - 1), RAX = 1 (exception), RAX = -1 (fallback to C) */
static __maybe_unused uint8_t *tjit_ensure_direct_ctor_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#ifdef __x86_64__
    if (jrt->direct_ctor_stub)
        return jrt->direct_ctor_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t slow_lbl = tb_new_label(c);
    int32_t init_var_done = tb_new_label(c);
    int32_t init_var_loop = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);
    int32_t free_var_done = tb_new_label(c);
    int32_t free_var_c = tb_new_label(c);
    int32_t free_args_loop = tb_new_label(c);
    int32_t free_args_next = tb_new_label(c);
    int32_t free_args_done = tb_new_label(c);
    int32_t free_args_c = tb_new_label(c);
    int32_t alloc_exc_lbl = tb_new_label(c);
    int32_t try_wrap_lbl = tb_new_label(c);
    int32_t common_check_lbl = tb_new_label(c);

    const int32_t OFF_STACK = 0;
    const int32_t OFF_VAR = 256; /* 24 slots = 384B (supports under-arg pad + var_buf up to 24!) */
    const int32_t OFF_SF = 640;  /* 736 - 96: lazy JSStackFrame */
    const int32_t OFF_CST = 736; /* 160B TJitState */
    const int32_t OFF_ARGC = 896;
    const int32_t OFF_ARGV = 904;
    const int32_t OFF_P = 912;
    const int32_t OFF_CALLER_ST = 920; /* 736 + 184 */
    const int32_t OFF_CALLER_PC = 928; /* 736 + 192 */
    const int32_t OFF_CB = 936;
    const int32_t OFF_JC = 944;
    const int32_t OFF_THIS = 952;
    const int32_t OFF_CALLEE = 960;
    const int32_t OFF_IS_WRAP = 968;
    const int32_t OFF_CACHE = 976;
    const int32_t OFF_NT = 984;
    const int32_t OFF_IS_DERIVED = 992;
    const int32_t CTOR_FRAME_SZ = 1000;
    /* sub rsp, 1000 (1000 + 8 ret = 1008 = 63 * 16, 16B aligned) */

    x_arch_entry(c);
#ifdef QJS_DEBUGGER
    int32_t dctor_dbg_ok = tb_new_label(c), dctor_dbg_chk = tb_new_label(c);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
    x_jcc(c, X_CC_NE, dctor_dbg_chk);
    tb_bind(c, dctor_dbg_ok);
#endif
    /* 1. R9 = call_argv = R13 - RSI * 16 */
    x_mov32_rr(c, X_RAX, X_RSI);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rr(c, X_R9, X_R13);
    x_sub64_rr(c, X_R9, X_RAX);

    /* 2. Check both func_obj & new_target are JS_TAG_OBJECT */
    x_cmp32_mi(c, X_R9, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_cmp32_mi(c, X_R9, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_R10, X_R9, -32); /* JSObject *p = func_obj */

    /* 3. Check class_id == JS_CLASS_BYTECODE_FUNCTION (or TS2-5b: JS_CLASS_C_FUNCTION == Array when func_obj == new_target!) */
    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    {
        int32_t not_c_ctor = tb_new_label(c), na_exc = tb_new_label(c);
        x_cmp64_mr(c, X_R9, -16, X_R10);
        x_jcc(c, X_CC_NE, not_c_ctor);
        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_NE, not_c_ctor);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_LE, slow_lbl);
        int32_t c_try_prom = tb_new_label(c);
        int32_t c_try_map = tb_new_label(c), c_do_call = tb_new_label(c);
        x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.c_function));
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)js_array_constructor);
        x_cmp64_rr(c, X_RAX, X_RDI);
        x_jcc(c, X_CC_NE, c_try_prom);
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_asm_new_array);
        x_jmp(c, c_do_call);

        tb_bind(c, c_try_prom);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)js_promise_constructor);
        x_cmp64_rr(c, X_RAX, X_RDI);
        x_jcc(c, X_CC_NE, c_try_map);
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_asm_new_promise);
        x_jmp(c, c_do_call);

        tb_bind(c, c_try_map);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)js_map_constructor);
        x_cmp64_rr(c, X_RAX, X_RDI);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_asm_new_map_set);

        tb_bind(c, c_do_call);
        x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.realm), X_R12);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
        x_push(c, X_RSI);
        x_push(c, X_RDX);
        x_push(c, X_RCX);
        x_push(c, X_R9);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov32_rr(c, X_RDX, X_RSI);
        x_mov_rr(c, X_RSI, X_R9);
        x_sub64_ri(c, X_RSP, 8);
        x_call_c_reg(c, X_R8);
        x_add64_ri(c, X_RSP, 8);
        x_pop(c, X_R9);
        x_pop(c, X_RCX);
        x_pop(c, X_RDX);
        x_pop(c, X_RSI);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, slow_lbl);
        x_jcc(c, X_CC_G, na_exc);
        x_lea(c, X_R13, X_R9, -16);
        x_ret(c);
        tb_bind(c, na_exc);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
        tb_bind(c, not_c_ctor);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    }
    x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
    x_jcc(c, X_CC_NE, slow_lbl);
    {
        size_t ic_off = tjit_bf_layout()->obj_ctor_off, ex_off = tjit_bf_layout()->obj_exotic_off;
        uint8_t ic_mask = tjit_bf_layout()->obj_ctor_mask,
                ex_mask = tjit_bf_layout()->obj_exotic_mask;
        int32_t nt_diff_chk = tb_new_label(c), nt_chk_done = tb_new_label(c);
        x_test8_mi(c, X_R10, (int32_t)ic_off, ic_mask);
        x_jcc(c, X_CC_E, slow_lbl);
        x_mov_rm(c, X_RAX, X_R9, -16); /* nt_obj */
        x_cmp64_rr(c, X_RAX, X_R10);
        x_jcc(c, X_CC_NE, nt_diff_chk);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_LE, slow_lbl);
        x_jmp(c, nt_chk_done);

        tb_bind(c, nt_diff_chk);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow_lbl);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow_lbl);
        x_test8_mi(c, X_RAX, (int32_t)ic_off, ic_mask);
        x_jcc(c, X_CC_E, slow_lbl);
        x_test8_mi(c, X_RAX, (int32_t)ex_off, ex_mask);
        x_jcc(c, X_CC_NE, slow_lbl);
        tb_bind(c, nt_chk_done);
    }

    /* 4. Fast 0-frame shot for verified complete boilerplate constructors (GeoLocation, Leg, Arg, etc.)! */
    x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode)); /* cb */
    {
        int32_t not_bp_comp = tb_new_label(c), bp_exc = tb_new_label(c);
        x_test64_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, not_bp_comp);
        x_cmp8_mi(c, X_RDX, offsetof(TJitCtorCache, bp_complete), 1);
        x_jcc(c, X_CC_NE, not_bp_comp);
        x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, bp_cb), X_R11);
        x_jcc(c, X_CC_NE, not_bp_comp);
        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
        x_push(c, X_RSI);
        x_push(c, X_RDX);
        x_push(c, X_RCX);
        x_push(c, X_R9);
        x_push(c, X_R10);
        x_push(c, X_R11);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_rr(c, X_RCX, X_RDX);
        x_mov32_rr(c, X_RDX, X_RSI);
        x_mov_rr(c, X_RSI, X_R9);
        x_sub64_ri(c, X_RSP, 8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_complete_ctor);
        x_call_c_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 8);
        x_pop(c, X_R11);
        x_pop(c, X_R10);
        x_pop(c, X_R9);
        x_pop(c, X_RCX);
        x_pop(c, X_RDX);
        x_pop(c, X_RSI);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, not_bp_comp);
        x_jcc(c, X_CC_G, bp_exc);
        x_lea(c, X_R13, X_R9, -16);
        x_ret(c);
        tb_bind(c, bp_exc);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
        tb_bind(c, not_bp_comp);
    }
    int32_t ctor_after_t2 = tb_new_label(c), ctor_t2_tramp = tb_new_label(c);
    x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code)); /* jc */
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, try_wrap_lbl);
    x_cmp32_mi(c, X_R8, offsetof(TJitCode, tier2_countdown), 0);
    x_jcc(c, X_CC_NE, ctor_t2_tramp);
    tb_bind(c, ctor_after_t2);
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, try_wrap_lbl);
    x_cmp8_mi(c, X_R8, offsetof(TJitCode, disabled), 0);
    x_jcc(c, X_CC_NE, try_wrap_lbl);
    x_mov32_rm(c, X_RAX, X_R8, offsetof(TJitCode, flags));
    x_and32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    x_cmp32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL);
    x_jcc(c, X_CC_NE, try_wrap_lbl);
    x_mov_rr(c, X_RDI, X_R10);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_jmp(c, common_check_lbl);

    /* 4b. Cached 21-byte Class.create() wrapper forwarding -> pure-ASM direct init call! */
    tb_bind(c, try_wrap_lbl);
    x_cmp64_mr(c, X_R9, -16, X_R10);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_test64_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, slow_lbl);
    x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, wrap_cb), X_R11);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_R8, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, slow_lbl);
    x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, init_epoch), X_R8);
    x_jcc(c, X_CC_NE, slow_lbl);
    /* Verify p->shape == cache->ctor_shape */
    x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, ctor_shape), X_RAX);
    x_jcc(c, X_CC_NE, slow_lbl);
    /* Load proto = p->prop[proto_slot] */
    x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RDI, X_RDX, offsetof(TJitCtorCache, proto_slot));
    x_shl64_ri(c, X_RDI, 4);
    x_add64_rr(c, X_RAX, X_RDI);
    x_cmp32_mi(c, X_RAX, 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_RDI, X_RAX, 0); /* proto */
    x_mov_rm(c, X_RAX, X_RDI, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, proto_shape), X_RAX);
    x_jcc(c, X_CC_NE, slow_lbl);
    /* Load ifo = proto->prop[init_slot] */
    x_mov_rm(c, X_RAX, X_RDI, offsetof(JSObject, prop));
    x_mov32_rm(c, X_R8, X_RDX, offsetof(TJitCtorCache, init_slot));
    x_shl64_ri(c, X_R8, 4);
    x_add64_rr(c, X_RAX, X_R8);
    x_cmp32_mi(c, X_RAX, 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_R8, X_RAX, 0); /* ifo */
    x_mov_rm(c, X_RAX, X_R8, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, init_fn_shape), X_RAX);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
    x_jcc(c, X_CC_NE, slow_lbl);
    /* Verify fproto->shape & apply_fn unchanged */
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, function_proto)); /* fproto */
    x_mov_rm(c, X_RDI, X_RAX, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, fproto_shape), X_RDI);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_RDI, X_RAX, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RAX, X_RDX, offsetof(TJitCtorCache, apply_slot));
    x_shl64_ri(c, X_RAX, 4);
    x_add64_rr(c, X_RDI, X_RAX);
    x_cmp32_mi(c, X_RDI, 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_RAX, X_RDI, 0);
    x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, cached_apply_fn), X_RAX);
    x_jcc(c, X_CC_NE, slow_lbl);
    /* Resolve ifo's cb & tjit_code: RDI = ifo (callee), R11 = cb, R8 = jc */
    int32_t wrap_after_t2 = tb_new_label(c), wrap_t2_tramp = tb_new_label(c);
    x_mov_rr(c, X_RDI, X_R8); /* callee = ifo */
    x_mov_rm(c, X_R11, X_RDI, offsetof(JSObject, u.func.function_bytecode));
    x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, slow_lbl);
    x_cmp32_mi(c, X_R8, offsetof(TJitCode, tier2_countdown), 0);
    x_jcc(c, X_CC_NE, wrap_t2_tramp);
    tb_bind(c, wrap_after_t2);
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, slow_lbl);
    x_cmp8_mi(c, X_R8, offsetof(TJitCode, disabled), 0);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov32_rm(c, X_RAX, X_R8, offsetof(TJitCode, flags));
    x_and32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    x_cmp32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_ri32(c, X_RAX, 1); /* is_wrap = 1 */

    tb_bind(c, common_check_lbl);
    /* Inputs here: R10 = p (ctor), RDI = callee (p or ifo), R11 = cb, R8 = jc, EAX = is_wrap */
    /* 5. Check var_count <= 8, stack_size <= 16, argc >= arg_count, realm == ctx */
    /* Preserve RAX (is_wrap) in RSP? Not sub'd yet; test limits using RAX only after saving?
     * Even simpler: check limits BEFORE sub rsp, then re-derive is_wrap = (RDI != R10)! */
    {
        int32_t ctor_vrc_ok = tb_new_label(c);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_ref_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, ctor_vrc_ok);
        x_mov32_rm(c, X_RAX, X_R8, offsetof(TJitCode, flags));
        x_and32_ri(c, X_RAX, TJIT_FLAG_HAS_FCLOSURE);
        x_jcc(c, X_CC_NE, slow_lbl);
        tb_bind(c, ctor_vrc_ok);
    }
    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_cmp32_ri(c, X_RAX, 24);
    x_jcc(c, X_CC_A, slow_lbl);
    {
        int32_t c_need_copy = tb_new_label(c), c_under_ok = tb_new_label(c);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_B, c_need_copy);
        x_cmp64_rr(c, X_RDI, X_R10);
        x_jcc(c, X_CC_E, c_under_ok);
        x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_PUT_ARG);
        x_jcc(c, X_CC_NE, c_under_ok);
        tb_bind(c, c_need_copy);
        x_push(c, X_RCX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_add32_rr(c, X_RAX, X_RCX);
        x_pop(c, X_RCX);
        x_cmp32_ri(c, X_RAX, 24);
        x_jcc(c, X_CC_A, slow_lbl);
        tb_bind(c, c_under_ok);
    }
    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, stack_size));
    x_cmp32_ri(c, X_RAX, 16);
    x_jcc(c, X_CC_A, slow_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
    x_jcc(c, X_CC_NE, slow_lbl);

    /* 6. Stack overflow guard (3072B margin) */
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_lea(c, X_RAX, X_RAX, 0); /* RAX = rt */
    /* Compare (RSP - 3072) < rt->stack_limit without clobbering RDI (callee) */
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
    x_add64_ri(c, X_RAX, 3072 * TJIT_STACK_MARGIN_SCALE);
    x_cmp64_rr(c, X_RSP, X_RAX);
    x_jcc(c, X_CC_B, slow_lbl);

    /* === PURE-ASM ZERO-SF CONSTRUCTOR FAST HIT! === */
    x_sub64_ri(c, X_RSP, CTOR_FRAME_SZ);
    x_mov_mr(c, X_RSP, OFF_ARGC, X_RSI);
    x_mov_mr(c, X_RSP, OFF_ARGV, X_R9);
    x_mov_mr(c, X_RSP, OFF_P, X_R10);
    x_mov_mr(c, X_RSP, OFF_CALLER_ST, X_RBX);
    x_mov_mr(c, X_RSP, OFF_CALLER_PC, X_RCX);
    x_mov_rm(c, X_RAX, X_R9, -16);
    x_mov_mr(c, X_RSP, OFF_NT, X_RAX);
    x_mov_mr(c, X_RSP, OFF_CALLEE, X_RDI);
    x_cmp64_rr(c, X_RDI, X_R10);
    x_setcc(c, X_CC_NE, X_RAX);
    x_movzx8_rr(c, X_RAX, X_RAX);
    x_mov_mr(c, X_RSP, OFF_IS_WRAP, X_RAX);
    x_mov_mr(c, X_RSP, OFF_CB, X_R11);
    x_mov_mr(c, X_RSP, OFF_JC, X_R8);
    x_mov_mr(c, X_RSP, OFF_CACHE, X_RDX);

    /* Derived constructor skips this_obj allocation (OFF_THIS = NULL, cst.this_obj = JS_UNDEFINED) */
    {
        size_t dc_off = tjit_bf_layout()->fb_derived_off;
        uint8_t dc_mask = tjit_bf_layout()->fb_derived_mask;
        int32_t do_base_alloc = tb_new_label(c), alloc_done = tb_new_label(c);
        x_test8_mi(c, X_R11, (int32_t)dc_off, dc_mask);
        x_jcc(c, X_CC_E, do_base_alloc);
        x_mov_mi32(c, X_RSP, OFF_IS_DERIVED, 1);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_mr(c, X_RSP, OFF_THIS, X_RAX);
        x_jmp(c, alloc_done);

        tb_bind(c, do_base_alloc);
        x_mov_mi32(c, X_RSP, OFF_IS_DERIVED, 0);
#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(ENABLE_DUMPS) &&    \
    !defined(QJS_DEBUGGER)
        {
            int32_t c_alloc_lbl = tb_new_label(c), way_loop_lbl = tb_new_label(c),
                    way_hit_lbl = tb_new_label(c), have_fsh_lbl = tb_new_label(c);
            int32_t try_ext_pool = tb_new_label(c), obj_popped = tb_new_label(c);
            int32_t p_clr_lp = tb_new_label(c), p_clr_dn = tb_new_label(c);

            int32_t try_mono_empty = tb_new_label(c), pop_bkt_lbl = tb_new_label(c);
            /* Verify cache != NULL; support BOTH bp_state == 1 (final_shapes) AND bp_state < 0 (mono_empty_shape)! */
            x_test64_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_E, c_alloc_lbl);
            x_cmp8_mi(c, X_RDX, offsetof(TJitCtorCache, bp_state), 1);
            x_jcc(c, X_CC_NE, try_mono_empty);
            {
                int32_t vr0_ok = tb_new_label(c);
                x_cmp8_mi(c, X_RDX, offsetof(TJitCtorCache, bp_has_field_init_vref), 0);
                x_jcc(c, X_CC_E, vr0_ok);
                x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, c_alloc_lbl);
                x_mov_rm(c, X_RAX, X_RAX, 0);
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, c_alloc_lbl);
                x_mov_rm(c, X_RAX, X_RAX, offsetof(JSVarRef, pvalue));
                x_cmp32_mi(c, X_RAX, 8, JS_TAG_UNDEFINED);
                x_jcc(c, X_CC_NE, c_alloc_lbl);
                tb_bind(c, vr0_ok);
            }
            x_cmp8_mi(c, X_RDX, offsetof(TJitCtorCache, bp_has_ext), 0);
            x_jcc(c, X_CC_NE, c_alloc_lbl);
            x_cmp8_mi(c, X_RDX, offsetof(TJitCtorCache, final_cnt), 0);
            x_jcc(c, X_CC_E, c_alloc_lbl);
            x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, bp_cb), X_R11);
            x_jcc(c, X_CC_NE, c_alloc_lbl);

            /* Verify rt->malloc_state.malloc_limit == 0 and final_epoch == rt->property_ic_epoch != 0 */
            x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, c_alloc_lbl);
            x_mov_rm(c, X_RAX, X_R8, offsetof(JSRuntime, property_ic_epoch));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, c_alloc_lbl);
            x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, final_epoch), X_RAX);
            x_jcc(c, X_CC_NE, c_alloc_lbl);

            /* H4: Match nt_obj->shape across all final_cnt (<= 16) polymorphic subclass ways in pure ASM! */
            x_mov_rm(c, X_RSI, X_RSP, OFF_NT);
            x_mov_rm(c, X_RCX, X_RSI, offsetof(JSObject, shape));
            x_movzx8_rm(c, X_R9, X_RDX, offsetof(TJitCtorCache, final_cnt));
            x_xor32_rr(c, X_RDI, X_RDI);
            tb_bind(c, way_loop_lbl);
            x_mov_rm_idx(c, X_RAX, X_RDX, X_RDI, 3, offsetof(TJitCtorCache, final_nt_shapes));
            x_cmp64_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_E, way_hit_lbl);
            x_add32_ri(c, X_RDI, 1);
            x_cmp32_rr(c, X_RDI, X_R9);
            x_jcc(c, X_CC_B, way_loop_lbl);
            x_jmp(c, c_alloc_lbl);

            tb_bind(c, way_hit_lbl);
            /* Verify final_proto_slots[RDI] < csh->prop_count & nt_obj->prop[ps] == final_protos[RDI] */
            x_mov_rr(c, X_R9, X_RDI);
            x_shl64_ri(c, X_R9, 1);
            x_add64_rr(c, X_R9, X_RDX);
            x_movzx16_rm(c, X_RAX, X_R9, offsetof(TJitCtorCache, final_proto_slots));
            x_cmp32_rm(c, X_RAX, X_RCX, offsetof(JSShape, prop_count));
            x_jcc(c, X_CC_AE, c_alloc_lbl);
            x_mov_rm(c, X_R9, X_RSI, offsetof(JSObject, prop));
            x_shl64_ri(c, X_RAX, 4);
            x_add64_rr(c, X_R9, X_RAX);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, c_alloc_lbl);
            x_mov_rm(c, X_RAX, X_R9, 0);
            x_mov_rm_idx(c, X_R9, X_RDX, X_RDI, 3, offsetof(TJitCtorCache, final_protos));
            x_cmp64_rr(c, X_RAX, X_R9);
            x_jcc(c, X_CC_NE, c_alloc_lbl);

            /* Load RCX = final_shapes[RDI] (or empty_shapes[RDI] for negative subclass ways) and EAX = final_bkts[RDI] < 5 */
            x_mov_rm_idx(c, X_RCX, X_RDX, X_RDI, 3, offsetof(TJitCtorCache, final_shapes));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_NE, have_fsh_lbl);
            x_mov_rm_idx(c, X_RCX, X_RDX, X_RDI, 3, offsetof(TJitCtorCache, empty_shapes));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, c_alloc_lbl);
            tb_bind(c, have_fsh_lbl);
            x_mov_rr(c, X_R9, X_RDX);
            x_add64_rr(c, X_R9, X_RDI);
            x_movzx8_rm(c, X_RAX, X_R9, offsetof(TJitCtorCache, final_bkts));
            x_cmp32_ri(c, X_RAX, 5);
            x_jcc(c, X_CC_AE, c_alloc_lbl);

            /* Pop JSObject* from jrt->obj_pool[bkt..min(bkt+2,4)] (or obj_pool_ext[..])! */
            tb_bind(c, pop_bkt_lbl);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSRuntime, tjit_rt));
            x_test64_rr(c, X_R9, X_R9);
            x_jcc(c, X_CC_E, c_alloc_lbl);
            {
                int32_t try_bkt_loop = tb_new_label(c);
                int32_t next_bkt_lbl = tb_new_label(c);
                int32_t max_ok_lbl = tb_new_label(c);
                /* RDX = max_sb = min(bkt + 2, 4) (cache already saved in OFF_CACHE) */
                x_mov32_rr(c, X_RDX, X_RAX);
                x_add32_ri(c, X_RDX, 2);
                x_cmp32_ri(c, X_RDX, 4);
                x_jcc(c, X_CC_BE, max_ok_lbl);
                x_mov_ri32(c, X_RDX, 4);
                tb_bind(c, max_ok_lbl);

                tb_bind(c, try_bkt_loop);
                x_mov32_rr(c, X_R10, X_RAX);
                x_shl64_ri(c, X_R10, 2);
                x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool_n));
                x_add64_rr(c, X_R11, X_R10);
                x_mov32_rm(c, X_RDI, X_R11, 0);
                x_test32_rr(c, X_RDI, X_RDI);
                x_jcc(c, X_CC_E, try_ext_pool);
                x_sub32_ri(c, X_RDI, 1);
                x_mov32_mr(c, X_R11, 0, X_RDI);
                x_shl64_ri(c, X_RAX, 14); /* bkt * 2048 * 8 == bkt << 14 */
                x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool));
                x_add64_rr(c, X_R11, X_RAX);
                x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);
                {
                    int32_t no_pf0 = tb_new_label(c);
                    x_test32_rr(c, X_RDI, X_RDI);
                    x_jcc(c, X_CC_E, no_pf0);
                    x_mov_rm_idx(c, X_RSI, X_R11, X_RDI, 3, -8);
                    x_prefetchw_m(c, X_RSI, -8);
                    tb_bind(c, no_pf0);
                }
                x_jmp(c, obj_popped);

                tb_bind(c, try_ext_pool);
                x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool_ext_n));
                x_add64_rr(c, X_R11, X_R10);
                x_mov32_rm(c, X_RDI, X_R11, 0);
                x_test32_rr(c, X_RDI, X_RDI);
                x_jcc(c, X_CC_E, next_bkt_lbl);
                x_sub32_ri(c, X_RDI, 1);
                x_mov32_mr(c, X_R11, 0, X_RDI);
                x_mov_rm_idx(c, X_R11, X_R9, X_RAX, 3, offsetof(TJitRuntime, obj_pool_ext));
                x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);
                {
                    int32_t no_pf1 = tb_new_label(c);
                    x_test32_rr(c, X_RDI, X_RDI);
                    x_jcc(c, X_CC_E, no_pf1);
                    x_mov_rm_idx(c, X_RSI, X_R11, X_RDI, 3, -8);
                    x_prefetchw_m(c, X_RSI, -8);
                    tb_bind(c, no_pf1);
                }
                x_jmp(c, obj_popped);

                tb_bind(c, next_bkt_lbl);
                x_add32_ri(c, X_RAX, 1);
                x_cmp32_rr(c, X_RAX, X_RDX);
                x_jcc(c, X_CC_BE, try_bkt_loop);
                x_jmp(c, c_alloc_lbl);
            }

            /* Initialize pre-normalized RAX (JSObject*) with RCX (JSShape*) & link onto rt->gc_obj_list! */
            tb_bind(c, obj_popped);
#ifdef QJS_PROPERTY_IC
            {
                int32_t pw_ok = tb_new_label(c);
                x_test8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
                x_jcc(c, X_CC_E, pw_ok);
                x_and8_mi(c, X_RCX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
                x_mov_rm(c, X_RDI, X_RCX, offsetof(JSShape, proto));
                x_add32_mi(c, X_RDI, TJIT_RC_OFF, 1);
                tb_bind(c, pw_ok);
            }
#endif
            x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 1);
            x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_RAX, offsetof(JSObject, shape), X_RCX);

            x_mov32_rm(c, X_RDI, X_RCX, offsetof(JSShape, prop_count));
            x_test32_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_E, p_clr_dn);
            x_mov_rm(c, X_RSI, X_RAX, offsetof(JSObject, prop));
            tb_bind(c, p_clr_lp);
            x_mov_mi32(c, X_RSI, 0, 0);
            x_mov_mi32(c, X_RSI, 8, JS_TAG_UNDEFINED);
            x_add64_ri(c, X_RSI, 16);
            x_sub32_ri(c, X_RDI, 1);
            x_jcc(c, X_CC_NE, p_clr_lp);
            tb_bind(c, p_clr_dn);

            x_lea(c, X_RDI, X_R8, offsetof(JSRuntime, gc_obj_list));
            x_mov_rm(c, X_RSI, X_RDI, offsetof(struct list_head, prev));
            x_mov_mr(c, X_RAX, offsetof(struct list_head, next), X_RDI);
            x_mov_mr(c, X_RAX, offsetof(struct list_head, prev), X_RSI);
            x_mov_mr(c, X_RSI, offsetof(struct list_head, next), X_RAX);
            x_mov_mr(c, X_RDI, offsetof(struct list_head, prev), X_RAX);
            x_mov_mr(c, X_RSP, OFF_THIS, X_RAX);
            x_jmp(c, alloc_done);

            /* Wave-2: Pure-ASM mono_empty_shape + init_prop_cap pool pop for dynamic constructors (e.g. Babylon Node)! */
            tb_bind(c, try_mono_empty);
            {
                int32_t mb0 = tb_new_label(c), mb1 = tb_new_label(c), mb2 = tb_new_label(c),
                        mb3 = tb_new_label(c), mb_go = tb_new_label(c);
                x_cmp8_mi(c, X_RDX, offsetof(TJitCtorCache, bp_state), 0);
                x_jcc(c, X_CC_GE, c_alloc_lbl);
                x_mov_rm(c, X_RCX, X_RDX, offsetof(TJitCtorCache, mono_empty_shape));
                x_test64_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_E, c_alloc_lbl);
                x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_RAX, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, c_alloc_lbl);
                x_mov_rm(c, X_RAX, X_R8, offsetof(JSRuntime, property_ic_epoch));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, c_alloc_lbl);
                x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, mono_epoch), X_RAX);
                x_jcc(c, X_CC_NE, c_alloc_lbl);

                x_mov_rm(c, X_RSI, X_RSP, OFF_NT);
                x_mov_rm(c, X_R9, X_RSI, offsetof(JSObject, shape));
                x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, mono_nt_shape), X_R9);
                x_jcc(c, X_CC_NE, c_alloc_lbl);
                x_movzx16_rm(c, X_RAX, X_RDX, offsetof(TJitCtorCache, mono_proto_slot));
                x_cmp32_rm(c, X_RAX, X_R9, offsetof(JSShape, prop_count));
                x_jcc(c, X_CC_AE, c_alloc_lbl);
                x_mov_rm(c, X_R9, X_RSI, offsetof(JSObject, prop));
                x_shl64_ri(c, X_RAX, 4);
                x_add64_rr(c, X_R9, X_RAX);
                x_cmp32_mi(c, X_R9, 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, c_alloc_lbl);
                x_mov_rm(c, X_RAX, X_R9, 0);
                x_cmp64_mr(c, X_RDX, offsetof(TJitCtorCache, mono_proto), X_RAX);
                x_jcc(c, X_CC_NE, c_alloc_lbl);

                x_movzx16_rm(c, X_RDI, X_RDX, offsetof(TJitCtorCache, init_prop_cap));
                x_cmp32_ri(c, X_RDI, 28);
                x_jcc(c, X_CC_A, c_alloc_lbl);
                x_cmp32_ri(c, X_RDI, 2);
                x_jcc(c, X_CC_BE, mb0);
                x_cmp32_ri(c, X_RDI, 4);
                x_jcc(c, X_CC_BE, mb1);
                x_cmp32_ri(c, X_RDI, 8);
                x_jcc(c, X_CC_BE, mb2);
                x_cmp32_ri(c, X_RDI, 16);
                x_jcc(c, X_CC_BE, mb3);
                x_mov_ri32(c, X_RAX, 4);
                x_jmp(c, mb_go);
                tb_bind(c, mb0);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_jmp(c, mb_go);
                tb_bind(c, mb1);
                x_mov_ri32(c, X_RAX, 1);
                x_jmp(c, mb_go);
                tb_bind(c, mb2);
                x_mov_ri32(c, X_RAX, 2);
                x_jmp(c, mb_go);
                tb_bind(c, mb3);
                x_mov_ri32(c, X_RAX, 3);
                tb_bind(c, mb_go);
                x_jmp(c, pop_bkt_lbl);
            }

            tb_bind(c, c_alloc_lbl);
            x_mov_rm(c, X_RDX, X_RSP, OFF_CACHE);
            x_mov_rm(c, X_R10, X_RSP, OFF_P);
        }
#endif
        x_mov_rm(c, X_RCX, X_RSP, OFF_CALLER_PC);
        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_rm(c, X_RSI, X_RSP, OFF_NT);
        x_mov_rr(c, X_RCX, X_RDX);
        x_mov_rr(c, X_RDX, X_R10);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_ctor_alloc_this);
        x_call_c_reg(c, X_RAX);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, alloc_exc_lbl);
        x_mov_mr(c, X_RSP, OFF_THIS, X_RAX);
        tb_bind(c, alloc_done);
    }
    /* Reload saved registers (R10 = OFF_CALLEE = ifo or p) */
    x_mov_rm(c, X_RSI, X_RSP, OFF_ARGC);
    x_mov_rm(c, X_R9, X_RSP, OFF_ARGV);
    x_mov_rm(c, X_R10, X_RSP, OFF_CALLEE);
    x_mov_rm(c, X_R11, X_RSP, OFF_CB);
    x_mov_rm(c, X_R8, X_RSP, OFF_JC);
    /* If wrapper call, root ifo (rc++) across call */
    {
        int32_t no_root = tb_new_label(c);
        x_cmp32_mi(c, X_RSP, OFF_IS_WRAP, 0);
        x_jcc(c, X_CC_E, no_root);
        x_add32_mi(c, X_R10, TJIT_RC_OFF, 1);
        tb_bind(c, no_root);
    }

    /* Fast common path vs local-copy path (argc < arg_count or wrap_cb with !NO_PUT_ARG) */
    {
        int32_t c_under_init = tb_new_label(c), c_no_copy = tb_new_label(c),
                c_ptrs_done = tb_new_label(c);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RCX);
        x_jcc(c, X_CC_B, c_under_init);
        x_cmp32_mi(c, X_RSP, OFF_IS_WRAP, 0);
        x_jcc(c, X_CC_E, c_no_copy);
        x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_PUT_ARG);
        x_jcc(c, X_CC_E, c_under_init);
        tb_bind(c, c_no_copy);

        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_buf), X_R9);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, arg_buf), X_R9);
        x_mov16_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_count), X_RSI);
        x_lea(c, X_RDI, X_RSP, OFF_VAR);
        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_buf), X_RDI);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_buf), X_RDI);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, init_var_done);
        tb_bind(c, init_var_loop);
        x_mov_mi32(c, X_RDI, 0, 0);
        x_mov_mi32(c, X_RDI, 8, JS_TAG_UNDEFINED);
        x_add64_ri(c, X_RDI, 16);
        x_sub32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_NE, init_var_loop);
        tb_bind(c, init_var_done);
        x_jmp(c, c_ptrs_done);

        tb_bind(c, c_under_init);
        int32_t cp_u = tb_new_label(c), cp_lp = tb_new_label(c), cp_ul = tb_new_label(c);
        x_lea(c, X_RDI, X_RSP, OFF_VAR);
        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_buf), X_RDI);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, arg_buf), X_RDI);
        x_mov16_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_count), X_RCX);
        x_mov_rr(c, X_RAX, X_RCX);
        x_shl64_ri(c, X_RAX, 4);
        x_add64_rr(c, X_RAX, X_RDI);
        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_buf), X_RAX);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_buf), X_RAX);
        x_mov32_rr(c, X_RAX, X_RSI);
        {
            int32_t cp_min_ok = tb_new_label(c);
            x_cmp32_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_BE, cp_min_ok);
            x_mov32_rr(c, X_RAX, X_RCX);
            tb_bind(c, cp_min_ok);
        }
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, cp_u);
        x_mov_rr(c, X_RDX, X_R9);
        tb_bind(c, cp_lp);
        x_mov_rm(c, X_RCX, X_RDX, 0);
        x_mov_mr(c, X_RDI, 0, X_RCX);
        x_mov32_rm(c, X_RCX, X_RDX, 8);
        x_mov32_mr(c, X_RDI, 8, X_RCX);
        {
            int32_t c_nd = tb_new_label(c);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_NS, c_nd);
            x_mov_rm(c, X_RCX, X_RDX, 0);
            x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            tb_bind(c, c_nd);
        }
        x_add64_ri(c, X_RDX, 16);
        x_add64_ri(c, X_RDI, 16);
        x_sub32_ri(c, X_RAX, 1);
        x_jcc(c, X_CC_NE, cp_lp);
        tb_bind(c, cp_u);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_mov32_rr(c, X_RAX, X_RSI);
        {
            int32_t rem_min_ok = tb_new_label(c);
            x_cmp32_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_BE, rem_min_ok);
            x_mov32_rr(c, X_RAX, X_RCX);
            tb_bind(c, rem_min_ok);
        }
        x_sub32_rr(c, X_RCX, X_RAX);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_add32_rr(c, X_RCX, X_RAX);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, c_ptrs_done);
        x_mov_ri32(c, X_RAX, JS_TAG_UNDEFINED);
        x_movd_xr(c, 0, X_RAX);
        x_pshufd(c, 0, 0, 0xcf);
        tb_bind(c, cp_ul);
        x_movdqu_mr(c, X_RDI, 0, 0);
        x_add64_ri(c, X_RDI, 16);
        x_sub32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_NE, cp_ul);
        tb_bind(c, c_ptrs_done);
    }

    /* Populate zero-JSStackFrame TJitState cst (lazy sf @ OFF_SF materialized only on cold/throw paths!) */
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, ctx), X_R12);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, b), X_R11);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, sf), 0);
    /* cst.var_buf and cst.arg_buf already set above! */
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, argv), X_R9);
    x_mov32_mr(c, X_RSP, OFF_CST + offsetof(TJitState, argc), X_RSI);
    x_lea(c, X_RAX, X_RSP, OFF_STACK);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, sp), X_RAX);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, stack_buf), X_RAX);
    x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_refs), X_RAX);
    x_mov_rm(c, X_RAX, X_RSP, OFF_THIS);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj), X_RAX);
    {
        int32_t th_obj = tb_new_label(c), th_done = tb_new_label(c);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, th_obj);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj) + 8, JS_TAG_UNDEFINED);
        x_jmp(c, th_done);
        tb_bind(c, th_obj);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
        tb_bind(c, th_done);
    }
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj), X_R10);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
    {
        int32_t nt_wrap = tb_new_label(c), nt_done = tb_new_label(c);
        x_cmp32_mi(c, X_RSP, OFF_IS_WRAP, 0);
        x_jcc(c, X_CC_NE, nt_wrap);
        x_mov_rm(c, X_RAX, X_RSP, OFF_NT);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, new_target), X_RAX);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target) + 8, JS_TAG_OBJECT);
        x_jmp(c, nt_done);
        tb_bind(c, nt_wrap);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target), 0);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
        tb_bind(c, nt_done);
    }

    /* DIRECT CALL TO CONSTRUCTOR JIT ENTRY! */
    x_lea(c, X_RDI, X_RSP, OFF_CST);
    x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
    x_call_reg(c, X_RAX);

    x_cmp32_mi(c, X_RSP, OFF_CST + offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
    x_jcc(c, X_CC_NE, exc_lbl);

    /* Unlink sf ONLY if lazily materialized! */
    {
        int32_t ctor_su = tb_new_label(c);
        x_mov_rm(c, X_RDI, X_RSP, OFF_CST + offsetof(TJitState, sf));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, ctor_su);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RDI, X_RDI, offsetof(JSStackFrame, prev_frame));
        x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);
        tb_bind(c, ctor_su);
    }

    /* If wrapper call, release rooted ifo (rc--) */
    {
        int32_t no_unroot = tb_new_label(c), unroot_slow = tb_new_label(c);
        x_cmp32_mi(c, X_RSP, OFF_IS_WRAP, 0);
        x_jcc(c, X_CC_E, no_unroot);
        x_mov_rm(c, X_R10, X_RSP, OFF_CALLEE);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, unroot_slow);
        x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jmp(c, no_unroot);
        tb_bind(c, unroot_slow);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rr(c, X_RSI, X_R10);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, no_unroot);
    }

    /* Free var_buf (or pad_args + var_buf when under-applied) */
    x_mov_rm(c, X_R11, X_RSP, OFF_CB);
    x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
    {
        int32_t c_no_pad = tb_new_label(c);
        x_mov_rm(c, X_RDI, X_RSP, OFF_CST + offsetof(TJitState, arg_buf));
        x_cmp64_mr(c, X_RSP, OFF_ARGV, X_RDI);
        x_jcc(c, X_CC_E, c_no_pad);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_add32_rr(c, X_RCX, X_RAX);
        tb_bind(c, c_no_pad);
    }
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, free_var_done);
    {
        int32_t fv_loop = tb_new_label(c), fv_next = tb_new_label(c);
        x_lea(c, X_RDI, X_RSP, OFF_VAR);
        tb_bind(c, fv_loop);
        x_mov32_rm(c, X_RDX, X_RDI, 8);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, fv_next);
        x_mov_rm(c, X_RAX, X_RDI, 0);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, free_var_c);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        tb_bind(c, fv_next);
        x_add64_ri(c, X_RDI, 16);
        x_sub32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_NE, fv_loop);
    }
    tb_bind(c, free_var_done);

    /* Resolve constructor return value */
    {
        int32_t ret_is_obj = tb_new_label(c), ret_done = tb_new_label(c),
                ret_discard = tb_new_label(c);
        int32_t ret_derived = tb_new_label(c);
        x_cmp32_mi(c, X_RSP, OFF_IS_DERIVED, 0);
        x_jcc(c, X_CC_NE, ret_derived);
        x_mov32_rm(c, X_RDX, X_RSP, OFF_CST + offsetof(TJitState, result) + 8);
        x_cmp32_mi(c, X_RSP, OFF_IS_WRAP, 0);
        x_jcc(c, X_CC_NE, ret_discard);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_E, ret_is_obj);
        tb_bind(c, ret_discard);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, ret_done);
        x_mov_rr(c, X_RDI, X_R12);
        x_lea(c, X_RSI, X_RSP, OFF_CST + offsetof(TJitState, result));
        x_mov_ri32(c, X_RDX, 1);
        tjit_emit_call_free_vals(c, jrt);
        x_jmp(c, ret_done);

        tb_bind(c, ret_is_obj);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rm(c, X_RSI, X_RSP, OFF_THIS);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, ret_derived);
        x_mov_rm(c, X_RAX, X_RSP, OFF_CST + offsetof(TJitState, result));
        x_mov_mr(c, X_RSP, OFF_THIS, X_RAX);

        tb_bind(c, ret_done);
    }

    /* Release func_obj (OFF_P) + new_target (OFF_NT) */
    {
        int32_t p_diff = tb_new_label(c), p_slow = tb_new_label(c), p_done = tb_new_label(c);
        x_mov_rm(c, X_R10, X_RSP, OFF_P);
        x_mov_rm(c, X_RDI, X_RSP, OFF_NT);
        x_cmp64_rr(c, X_R10, X_RDI);
        x_jcc(c, X_CC_NE, p_diff);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_LE, p_slow);
        x_sub32_mi(c, X_R10, TJIT_RC_OFF, 2);
        x_jmp(c, p_done);

        tb_bind(c, p_diff);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, p_slow);
        x_cmp32_mi(c, X_RDI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, p_slow);
        x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_sub32_mi(c, X_RDI, TJIT_RC_OFF, 1);
        x_jmp(c, p_done);

        tb_bind(c, p_slow);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rm(c, X_RSI, X_RSP, OFF_ARGV);
        x_sub64_ri(c, X_RSI, 32);
        x_mov_ri32(c, X_RDX, 2);
        tjit_emit_call_free_vals(c, jrt);
        tb_bind(c, p_done);
    }

    /* Release call_argv[0..argc-1] */
    x_mov_rm(c, X_RCX, X_RSP, OFF_ARGC);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, free_args_done);
    x_mov_rm(c, X_RDI, X_RSP, OFF_ARGV);
    tb_bind(c, free_args_loop);
    x_mov32_rm(c, X_RDX, X_RDI, 8);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, free_args_next);
    x_mov_rm(c, X_RAX, X_RDI, 0);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, free_args_c);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, free_args_next);
    x_add64_ri(c, X_RDI, 16);
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, free_args_loop);
    tb_bind(c, free_args_done);

    /* Learn cache->init_prop_cap from final this_obj->shape->prop_size (<= 32) */
    x_mov_rm(c, X_RAX, X_RSP, OFF_THIS);
    {
        int32_t skip_cap = tb_new_label(c);
        x_cmp32_mi(c, X_RSP, OFF_IS_DERIVED, 0);
        x_jcc(c, X_CC_NE, skip_cap);
        x_mov_rm(c, X_RDX, X_RSP, OFF_CACHE);
        x_test64_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, skip_cap);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_mov32_rm(c, X_RCX, X_RCX, offsetof(JSShape, prop_size));
        x_cmp32_ri(c, X_RCX, 32);
        x_jcc(c, X_CC_A, skip_cap);
        x_movzx16_rm(c, X_RDI, X_RDX, offsetof(TJitCtorCache, init_prop_cap));
        x_cmp32_rr(c, X_RCX, X_RDI);
        x_jcc(c, X_CC_BE, skip_cap);
        x_mov16_mr(c, X_RDX, offsetof(TJitCtorCache, init_prop_cap), X_RCX);
        tb_bind(c, skip_cap);
    }
    /* Write final object result to call_argv[-2], set R13 = call_argv - 1 */
    x_mov_rm(c, X_R9, X_RSP, OFF_ARGV);
    x_mov_mr(c, X_R9, -32, X_RAX);
    x_mov_mi32(c, X_R9, -24, JS_TAG_OBJECT);
    x_lea(c, X_R13, X_R9, -16);
    x_add64_ri(c, X_RSP, CTOR_FRAME_SZ);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    /* Cold helper: free remaining var_buf via C */
    tb_bind(c, free_var_c);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_jmp(c, free_var_done);

    /* Cold helper: free remaining args via C */
    tb_bind(c, free_args_c);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_jmp(c, free_args_done);

    /* Cold helper: exception unwind (capture backtrace + unlink sf FIRST, then unroot ifo & free this_obj) */
    tb_bind(c, exc_lbl);
    x_lea(c, X_RDI, X_RSP, OFF_CST);
    x_lea(c, X_RSI, X_RSP, OFF_STACK);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    x_call_c_reg(c, X_RAX);
    {
        int32_t exc_no_wrap = tb_new_label(c);
        x_cmp32_mi(c, X_RSP, OFF_IS_WRAP, 0);
        x_jcc(c, X_CC_E, exc_no_wrap);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rm(c, X_RSI, X_RSP, OFF_CALLEE);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, exc_no_wrap);
    }
    x_mov_rm(c, X_RSI, X_RSP, OFF_THIS);
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, alloc_exc_lbl);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    tb_bind(c, alloc_exc_lbl);
    x_add64_ri(c, X_RSP, CTOR_FRAME_SZ);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    /* Cold Tier-2 upgrade trampoline for direct_ctor_stub */
    tb_bind(c, ctor_t2_tramp);
    x_sub32_mi(c, X_R8, offsetof(TJitCode, tier2_countdown), 1);
    x_jcc(c, X_CC_NE, ctor_after_t2);
    x_sub64_ri(c, X_RSP, 56);
    x_mov_mr(c, X_RSP, 0, X_RSI);
    x_mov_mr(c, X_RSP, 8, X_RDX);
    x_mov_mr(c, X_RSP, 16, X_RCX);
    x_mov_mr(c, X_RSP, 24, X_R9);
    x_mov_mr(c, X_RSP, 32, X_R10);
    x_mov_mr(c, X_RSP, 40, X_R11);
    x_mov_rr(c, X_RDI, X_R10);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_R8, X_RAX);
    x_mov_rm(c, X_RSI, X_RSP, 0);
    x_mov_rm(c, X_RDX, X_RSP, 8);
    x_mov_rm(c, X_RCX, X_RSP, 16);
    x_mov_rm(c, X_R9, X_RSP, 24);
    x_mov_rm(c, X_R10, X_RSP, 32);
    x_mov_rm(c, X_R11, X_RSP, 40);
    x_add64_ri(c, X_RSP, 56);
    x_jmp(c, ctor_after_t2);

    /* Cold Tier-2 upgrade trampoline for Class.create() wrapper's initialize() */
    tb_bind(c, wrap_t2_tramp);
    x_sub32_mi(c, X_R8, offsetof(TJitCode, tier2_countdown), 1);
    x_jcc(c, X_CC_NE, wrap_after_t2);
    x_sub64_ri(c, X_RSP, 56);
    x_mov_mr(c, X_RSP, 0, X_RSI);
    x_mov_mr(c, X_RSP, 8, X_RDX);
    x_mov_mr(c, X_RSP, 16, X_RCX);
    x_mov_mr(c, X_RSP, 24, X_R9);
    x_mov_mr(c, X_RSP, 32, X_R10);
    x_mov_mr(c, X_RSP, 40, X_R11);
    x_mov_mr(c, X_RSP, 48, X_RDI);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_R8, X_RAX);
    x_mov_rm(c, X_RSI, X_RSP, 0);
    x_mov_rm(c, X_RDX, X_RSP, 8);
    x_mov_rm(c, X_RCX, X_RSP, 16);
    x_mov_rm(c, X_R9, X_RSP, 24);
    x_mov_rm(c, X_R10, X_RSP, 32);
    x_mov_rm(c, X_R11, X_RSP, 40);
    x_mov_rm(c, X_RDI, X_RSP, 48);
    x_add64_ri(c, X_RSP, 56);
    x_jmp(c, wrap_after_t2);

    /* Cold fallback: return -1 */
    tb_bind(c, slow_lbl);
    x_mov_ri32(c, X_RAX, -1);
    x_ret(c);
#ifdef QJS_DEBUGGER
    tb_bind(c, dctor_dbg_chk);
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
    x_jcc(c, X_CC_E, dctor_dbg_ok);
    x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_jmp(c, dctor_dbg_ok);
#endif

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *entry = tjit_arena_publish_stub(jrt, &buf, "direct_ctor_stub");
    tb_free(&buf);
    jrt->direct_ctor_stub = entry;
    return entry;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused int tc_can_inline_bp_ctor(JSContext *ctx, const TJitCtorCache *cc,
                                                uint32_t argc)
{
    if (!cc || !ctx || ctx->rt->property_ic_epoch == 0)
        return 0;
    if (cc->bp_state != 1 || !cc->bp_complete)
        return 0;
    if (cc->final_cnt == 0 ||
        (cc->final_epoch != ctx->rt->property_ic_epoch &&
         !(cc->bp_count <= 16u && tjit_revalidate_ctor_final_epoch(ctx, NULL, (TJitCtorCache *)cc,
                                                                   ctx->rt->property_ic_epoch))))
        return 0;
    if (!cc->bp_cb || cc->bp_cb->realm != ctx)
        return 0;
    JSShape *fsh = cc->final_shapes[0];
    if (!fsh || !cc->final_nt_shapes[0] || !cc->final_protos[0])
        return 0;
    uint32_t need_cap =
        cc->final_caps[0] > (uint32_t)fsh->prop_size ? cc->final_caps[0] : (uint32_t)fsh->prop_size;
    if (need_cap > 28u || fsh->prop_count < 0 || fsh->prop_count > 16 || cc->bp_count > 16u ||
        argc > 8u)
        return 0;
    if ((uint32_t)fsh->prop_count < cc->bp_count)
        return 0;
    JSFunctionBytecode *cb = cc->bp_cb;
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        uint8_t kd = cc->bp_ops[k].kind;
        if (kd == TJIT_BP_UNDEF || kd == TJIT_BP_NULL || kd == TJIT_BP_BOOL ||
            kd == TJIT_BP_INT32 || kd == TJIT_BP_EMPTY_STR || kd == TJIT_BP_ARG)
            continue;
        if (kd == TJIT_BP_CONST) {
            int32_t ci = cc->bp_ops[k].imm;
            if (!cb->cpool || ci < 0 || ci >= cb->cpool_count)
                return 0;
            int ctg = JS_VALUE_GET_TAG(cb->cpool[ci]);
            if (ctg != JS_TAG_INT && ctg != JS_TAG_BOOL && ctg != JS_TAG_NULL &&
                ctg != JS_TAG_UNDEFINED && ctg != JS_TAG_FLOAT64 && ctg != JS_TAG_STRING)
                return 0;
            continue;
        }
        if (kd == TJIT_BP_ARG_PROP) {
            uint8_t aidx = cc->bp_ops[k].arg_idx;
            if (aidx >= argc || aidx >= 4u || ctx->rt->property_ic_mega_epoch == 0)
                return 0;
            if (cc->bp_arg_shapes[aidx] == NULL || cc->bp_ops[k].cached_slot >= 1024u)
                return 0;
            continue;
        }
        return 0;
    }
    return 1;
}

/* AM1c: Dual-ISA Zero-Alloc String Code-Unit & Fast-Array Element Equality Peephole
 * Matches `<slot s1>; <idx1>; OP_get_array_el; <slot s2>; <idx2>; OP_get_array_el; OP_strict_eq/neq [+ OP_if_false/true]`
 * where `<idx>` is `<push_int>`, `<slot>`, `<slot> +- <push_int>`, or `<slot> +- <slot>`. */
static __maybe_unused void tc_try_preseed_ctor_cache(JSContext *ctx, const uint8_t *bc_buf,
                                                     uint32_t ctor_pos, uint32_t argc,
                                                     JSVarRef **vrefs, uint32_t vref_cnt,
                                                     TJitCtorCache *cc)
{
    if (!ctx || !bc_buf || !cc || cc->bp_state != 0 || !ctx->rt->property_ic_epoch ||
        ctx->rt->in_free || ctx->rt->gc_phase != JS_GC_PHASE_NONE ||
        ctx->rt->malloc_state.malloc_limit)
        return;
    uint32_t found_atom = 0;
    uint32_t found_ns_prop = 0;
    int32_t found_vref = -1;
    for (uint32_t p = 0; p < ctor_pos;) {
        int op = bc_buf[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > ctor_pos)
            return;
        int is_gv = (op == OP_get_var || op == OP_get_var_undef);
        int is_vr = ((op >= OP_get_var_ref0 && op <= OP_get_var_ref3) || op == OP_get_var_ref ||
                     op == OP_get_var_ref_check);
        if (is_gv || is_vr) {
            uint32_t dup_off = p + (uint32_t)sz;
            uint32_t cand_ns_prop = 0;
            if (dup_off + 6u <= ctor_pos && bc_buf[dup_off] == OP_get_field &&
                bc_buf[dup_off + 5u] == OP_dup) {
                cand_ns_prop = get_u32(bc_buf + dup_off + 1u);
                dup_off += 5u;
            }
            if (dup_off + 1u <= ctor_pos && bc_buf[dup_off] == OP_dup) {
                int32_t d = 0;
                int ok = 1;
                for (uint32_t q = dup_off + 1u; q < ctor_pos;) {
                    int qop = bc_buf[q];
                    int qsz = tc_opcode_size(qop);
                    if (qsz <= 0 || q + (uint32_t)qsz > ctor_pos ||
                        tc_branch_target(bc_buf, q, qop) >= 0) {
                        ok = 0;
                        break;
                    }
                    int32_t pop_n = (qop == OP_call_method) ? 3
                                    : (qop == OP_call)      ? (1 + (int32_t)get_u16(bc_buf + q + 1))
                                    : (qop >= OP_call0 && qop <= OP_call3) ? (1 + (qop - OP_call0))
                                    : (qop == OP_call_constructor)
                                        ? (2 + (int32_t)get_u16(bc_buf + q + 1))
                                        : (int32_t)tc_op_npop[qop];
                    if (d < pop_n) {
                        ok = 0;
                        break;
                    }
                    d = d - pop_n + (int32_t)tc_op_npush[qop];
                    q += (uint32_t)qsz;
                }
                if (ok && d == (int32_t)argc) {
                    found_ns_prop = cand_ns_prop;
                    if (is_gv) {
                        found_atom = get_u32(bc_buf + p + 1);
                        found_vref = -1;
                    } else {
                        found_vref = (op >= OP_get_var_ref0 && op <= OP_get_var_ref3)
                                         ? (op - OP_get_var_ref0)
                                         : (int32_t)get_u16(bc_buf + p + 1);
                        found_atom = 0;
                    }
                }
            }
        }
        p += (uint32_t)sz;
    }
    JSValue cval = JS_UNINITIALIZED;
    if (found_vref >= 0) {
        if (vrefs && (uint32_t)found_vref < vref_cnt && vrefs[found_vref] &&
            vrefs[found_vref]->pvalue)
            cval = *vrefs[found_vref]->pvalue;
        if (JS_IsUninitialized(cval))
            return;
    } else if (!found_atom) {
        return;
    }
    JSObject *gvar = found_atom && JS_IsObject(ctx->global_var_obj)
                         ? JS_VALUE_GET_OBJ(ctx->global_var_obj)
                         : NULL;
    JSObject *gobj =
        found_atom && JS_IsObject(ctx->global_obj) ? JS_VALUE_GET_OBJ(ctx->global_obj) : NULL;
    if (gvar && !gvar->is_exotic) {
        JSProperty *pr = NULL;
        JSShapeProperty *prs = find_own_property(&pr, gvar, (JSAtom)found_atom);
        if (prs) {
            if ((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)
                cval = pr->u.value;
            else if ((prs->flags & JS_PROP_TMASK) == JS_PROP_VARREF && pr->u.var_ref &&
                     pr->u.var_ref->pvalue)
                cval = *pr->u.var_ref->pvalue;
            else
                return;
        }
    }
    if (JS_IsUninitialized(cval) && gobj && !gobj->is_exotic) {
        JSProperty *pr = NULL;
        JSShapeProperty *prs = find_own_property(&pr, gobj, (JSAtom)found_atom);
        if (prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)
            cval = pr->u.value;
    }
    if (JS_VALUE_GET_TAG(cval) != JS_TAG_OBJECT)
        return;
    JSObject *p = JS_VALUE_GET_OBJ(cval);
    if (found_ns_prop != 0) {
        if (p->is_exotic || p->class_id != JS_CLASS_OBJECT)
            return;
        JSProperty *npr = NULL;
        JSShapeProperty *nprs = find_own_property(&npr, p, (JSAtom)found_ns_prop);
        if (!nprs || (nprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
            JS_VALUE_GET_TAG(npr->u.value) != JS_TAG_OBJECT)
            return;
        p = JS_VALUE_GET_OBJ(npr->u.value);
    }
    if (p->is_exotic || !p->is_constructor || p->class_id != JS_CLASS_BYTECODE_FUNCTION)
        return;
    JSFunctionBytecode *cur_cb = p->u.func.function_bytecode;
    if (!cur_cb || cur_cb->realm != ctx)
        return;
    {
        TJitRuntime *jrt = ctx->rt->tjit_rt;
        if (jrt) {
            uint32_t cbi = (uint32_t)((((uintptr_t)cur_cb >> 4) ^ ((uintptr_t)cur_cb >> 13)) & 15u);
            const TJitCtorCache *src = (jrt->ctor_bc_cache[cbi].bp_cb == (void *)cur_cb)
                                           ? (const TJitCtorCache *)jrt->ctor_bc_cache[cbi].cc
                                           : NULL;
            if (src && src != cc && src->bp_cb == cur_cb && src->bp_state == 1 &&
                src->bp_complete && !src->bp_has_ext && src->final_cnt >= 1u &&
                src->final_nt_shapes[0] == p->shape && src->final_shapes[0] != NULL &&
                src->final_protos[0] != NULL) {
                int vref_ok =
                    !src->bp_has_field_init_vref ||
                    (p->u.func.var_refs && p->u.func.var_refs[0] && p->u.func.var_refs[0]->pvalue &&
                     JS_IsUndefined(*p->u.func.var_refs[0]->pvalue));
                if (vref_ok) {
                    uint32_t saved_pc_off = cc->pc_off;
                    cc->ctor_shape = src->ctor_shape;
                    cc->proto_slot = src->proto_slot;
                    cc->init_prop_cap = src->init_prop_cap;
                    cc->bp_state = 1;
                    cc->bp_count = src->bp_count;
                    cc->bp_complete = 1;
                    cc->bp_has_field_init_vref = src->bp_has_field_init_vref;
                    cc->bp_cb = cur_cb;
                    cc->final_cnt = 1;
                    cc->final_nt_shapes[0] = src->final_nt_shapes[0];
                    cc->final_proto_slots[0] = src->final_proto_slots[0];
                    cc->final_caps[0] = src->final_caps[0];
                    cc->final_bkts[0] = src->final_bkts[0];
                    cc->final_protos[0] = src->final_protos[0];
                    cc->final_shapes[0] = js_dup_shape(src->final_shapes[0]);
                    cc->empty_shapes[0] = NULL;
                    cc->final_epoch = src->final_epoch;
                    memcpy(cc->bp_arg_shapes, src->bp_arg_shapes, sizeof(cc->bp_arg_shapes));
                    cc->arg_mega_epoch = src->arg_mega_epoch;
                    memcpy(cc->bp_ops, src->bp_ops, (size_t)src->bp_count * sizeof(TJitBpOp));
                    cc->pc_off = saved_pc_off;
                    return;
                }
            }
        }
    }
    JSProperty *ppr = NULL;
    JSShapeProperty *pprs = find_own_property(&ppr, p, JS_ATOM_prototype);
    if (!pprs || (pprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        JS_VALUE_GET_TAG(ppr->u.value) != JS_TAG_OBJECT)
        return;
    JSObject *proto = JS_VALUE_GET_OBJ(ppr->u.value);
    uint32_t found_pslot = (uint32_t)(ppr - p->prop);
    uint32_t bp_atoms[28];
    TJitBpOp bp_ops_tmp[28];
    uint8_t is_comp = 0, has_vr0 = 0;
    TJitBpExt pre_ext;
    int kcnt = tjit_scan_ctor_boilerplate(cur_cb, bp_atoms, bp_ops_tmp, &is_comp, &has_vr0,
                                          &pre_ext, NULL);
    if (kcnt < 0 || !is_comp || pre_ext.has_ext)
        return;
    int vref_ok =
        !has_vr0 || (p->u.func.var_refs && p->u.func.var_refs[0] && p->u.func.var_refs[0]->pvalue &&
                     JS_IsUndefined(*p->u.func.var_refs[0]->pvalue));
    if (!vref_ok)
        return;
    for (JSObject *cur = proto; cur; cur = cur->shape->proto) {
        if (cur->is_exotic)
            return;
        cur->is_prototype = true;
        for (int k = 0; k < kcnt; k++) {
            JSProperty *cpr = NULL;
            JSShapeProperty *cprs = find_own_property(&cpr, cur, (JSAtom)bp_atoms[k]);
            if (cprs && ((cprs->flags & JS_PROP_TMASK) || !(cprs->flags & JS_PROP_WRITABLE)))
                return;
        }
    }
    JSRuntime *rt = ctx->rt;
    JSShape *wsh = find_hashed_shape_proto(rt, proto);
    for (int k = 0; k < kcnt && wsh; k++)
        wsh = find_hashed_shape_prop(rt, wsh, (JSAtom)bp_atoms[k], JS_PROP_C_W_E);
    if (!wsh || !(wsh->is_hashed & 1) || wsh->prop_count != kcnt || wsh->deleted_prop_count)
        return;
    uint16_t est_cap = tjit_estimate_ctor_prop_cap(p, p);
    if ((uint16_t)wsh->prop_size > est_cap)
        est_cap = (uint16_t)wsh->prop_size;
    cc->ctor_shape = p->shape;
    cc->proto_slot = found_pslot;
    cc->init_prop_cap = est_cap;
    cc->bp_cb = cur_cb;
    cc->bp_state = 1;
    cc->bp_count = (uint8_t)kcnt;
    cc->bp_complete = 1;
    memcpy(cc->bp_ops, bp_ops_tmp, (size_t)kcnt * sizeof(TJitBpOp));
    cc->bp_has_field_init_vref = has_vr0;
    cc->final_cnt = 1;
    cc->final_nt_shapes[0] = p->shape;
    cc->final_proto_slots[0] = (uint16_t)found_pslot;
    cc->final_caps[0] = est_cap;
    cc->final_protos[0] = proto;
    cc->final_shapes[0] = js_dup_shape(wsh);
    cc->final_epoch = rt->property_ic_epoch;
}
