/* QuickJS-Turbo TJIT Submodule: Prototype Watchpoints, Blueprint Ctor Inlining, Acyclic Inliner & SRO */
static int tc_try_emit_inline_bp_ctor(TJitCompiler *ptc, JSContext *ctx, const TJitCtorCache *cc,
                                      uint32_t argc, int32_t done_lbl, int32_t miss_lbl)
{
    if (!tc_can_inline_bp_ctor(ctx, cc, argc))
        return 0;
    TJitBuf *c = &ptc->code;
    JSShape *fsh = cc->final_shapes[0];
    uint32_t pslot = cc->final_proto_slots[0];
    uint32_t need_cap =
        cc->final_caps[0] > (uint32_t)fsh->prop_size ? cc->final_caps[0] : (uint32_t)fsh->prop_size;
    int bkt = (need_cap <= 2u)    ? 0
              : (need_cap <= 4u)  ? 1
              : (need_cap <= 8u)  ? 2
              : (need_cap <= 16u) ? 3
                                  : 4;
    int32_t fn_off = -((int32_t)argc + 2) * 16;
    int32_t nt_off = -((int32_t)argc + 1) * 16;

    uint8_t arg_uses[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint8_t arg_shape_checked[4] = {0, 0, 0, 0};
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        if (cc->bp_ops[k].kind == TJIT_BP_ARG && (uint32_t)cc->bp_ops[k].imm < argc)
            arg_uses[cc->bp_ops[k].imm]++;
    }
    uint32_t unused_cnt = 0;
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0)
            unused_cnt++;
    }

    /* 1. Guard func_obj & new_target (supporting both direct `new C()` and derived `super()` where nt != fn)! */
    {
        size_t ic_off = tjit_bf_layout()->obj_ctor_off, ex_off = tjit_bf_layout()->obj_exotic_off;
        uint8_t ic_mask = tjit_bf_layout()->obj_ctor_mask,
                ex_mask = tjit_bf_layout()->obj_exotic_mask;
        int32_t nt_diff = tb_new_label(c), nt_ok = tb_new_label(c);
        x_cmp32_mi(c, X_R13, fn_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_cmp32_mi(c, X_R13, nt_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R10, X_R13, fn_off);
        x_mov_rm(c, X_R8, X_R13, nt_off);
        x_cmp64_rr(c, X_R8, X_R10);
        x_jcc(c, X_CC_NE, nt_diff);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, (int32_t)(2u + unused_cnt));
        x_jcc(c, X_CC_LE, miss_lbl);
        x_jmp(c, nt_ok);
        tb_bind(c, nt_diff);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, (int32_t)(1u + unused_cnt));
        x_jcc(c, X_CC_LE, miss_lbl);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, (int32_t)(1u + unused_cnt));
        x_jcc(c, X_CC_LE, miss_lbl);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test8_mi(c, X_R10, (int32_t)ic_off, ic_mask);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)ic_off, ic_mask);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)ex_off, ex_mask);
        x_jcc(c, X_CC_NE, miss_lbl);
        tb_bind(c, nt_ok);
    }
    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)cc);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RCX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(TJitCtorCache, final_epoch), X_RCX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RSI, X_R11, offsetof(TJitCtorCache, final_shapes[0]));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm(c, X_RAX, X_R11, offsetof(TJitCtorCache, final_nt_shapes[0]));
    x_cmp64_mr(c, X_R8, offsetof(JSObject, shape), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)cc->bp_cb);
    x_cmp64_mr(c, X_R10, offsetof(JSObject, u.func.function_bytecode), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    if (cc->bp_has_field_init_vref) {
        x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov_rm(c, X_RAX, X_RAX, 0);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov_rm(c, X_RAX, X_RAX, offsetof(JSVarRef, pvalue));
        x_cmp32_mi(c, X_RAX, 8, JS_TAG_UNDEFINED);
        x_jcc(c, X_CC_NE, miss_lbl);
    }
    /* Verify pslot < nt_sh->prop_count & nt_obj->prop[pslot] == cc->final_protos[0] dynamically! */
    x_movzx16_rm(c, X_RCX, X_R11, offsetof(TJitCtorCache, final_proto_slots[0]));
    x_cmp32_ri(c, X_RCX, (int32_t)pslot);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_cmp32_mi(c, X_R9, (int32_t)(pslot * 16u + 8u), JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RAX, X_R11, offsetof(TJitCtorCache, final_protos[0]));
    x_cmp64_mr(c, X_R9, (int32_t)(pslot * 16u), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* 2. Guard any TJIT_BP_ARG_PROP argument shapes dynamically from `cc->bp_arg_shapes[aidx]` & arg_mega_epoch! */
    {
        int has_bp_ap = 0;
        for (uint32_t k = 0; k < cc->bp_count; k++) {
            if (cc->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
                has_bp_ap = 1;
                break;
            }
        }
        if (has_bp_ap) {
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RCX, X_RAX, offsetof(JSRuntime, property_ic_mega_epoch));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, miss_lbl);
            x_cmp64_mr(c, X_R11, offsetof(TJitCtorCache, arg_mega_epoch), X_RCX);
            x_jcc(c, X_CC_NE, miss_lbl);
        }
    }
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        if (cc->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
            uint8_t aidx = cc->bp_ops[k].arg_idx;
            int32_t a_off = -((int32_t)(argc - aidx)) * 16;
            if (!arg_shape_checked[aidx]) {
                arg_shape_checked[aidx] = 1;
                x_cmp32_mi(c, X_R13, a_off + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, miss_lbl);
                x_mov_rm(c, X_R8, X_R13, a_off);
                x_mov_rm(
                    c, X_RAX, X_R11,
                    (int32_t)(offsetof(TJitCtorCache, bp_arg_shapes) + aidx * sizeof(JSShape *)));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, miss_lbl);
                x_cmp64_mr(c, X_R8, offsetof(JSObject, shape), X_RAX);
                x_jcc(c, X_CC_NE, miss_lbl);
            } else {
                x_mov_rm(c, X_R8, X_R13, a_off);
            }
            x_movzx16_rm(c, X_RCX, X_R11,
                         (int32_t)(offsetof(TJitCtorCache, bp_ops) + k * sizeof(TJitBpOp) +
                                   offsetof(TJitBpOp, cached_slot)));
            x_cmp32_ri(c, X_RCX, (int32_t)cc->bp_ops[k].cached_slot);
            x_jcc(c, X_CC_NE, miss_lbl);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_cmp32_mi(c, X_R9, (int32_t)(cc->bp_ops[k].cached_slot * 16u + 8u),
                       JS_TAG_UNINITIALIZED);
            x_jcc(c, X_CC_E, miss_lbl);
        }
    }
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0) {
            int32_t a_off = -((int32_t)(argc - a)) * 16;
            int32_t non_ref = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, a_off + 8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NS, non_ref);
            x_mov_rm(c, X_RAX, X_R13, a_off);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, (int32_t)(unused_cnt + 2u));
            x_jcc(c, X_CC_LE, miss_lbl);
            tb_bind(c, non_ref);
        }
    }

    /* 3. Pop pooled JSObject via leaf helper `tjit_fast_pop_bp_obj(R12, RSI = cc->final_shapes[0], bkt_flags)`! */
    x_mov_rr(c, X_RDI, X_R12);
    {
        int can_acyc = (cc->bp_count >= 1u && cc->bp_count == (uint32_t)fsh->prop_count);
        for (uint32_t k = 0; k < cc->bp_count && can_acyc; k++) {
            uint8_t kd = cc->bp_ops[k].kind;
            if (kd == TJIT_BP_UNDEF || kd == TJIT_BP_NULL || kd == TJIT_BP_ARG_PROP) {
                can_acyc = 0;
            } else if (kd == TJIT_BP_CONST) {
                int ctg = JS_VALUE_GET_TAG(cc->bp_cb->cpool[cc->bp_ops[k].imm]);
                if (ctg == JS_TAG_NULL || ctg == JS_TAG_UNDEFINED ||
                    (uint32_t)(ctg - JS_TAG_FUNCTION_BYTECODE) <= 1u)
                    can_acyc = 0;
            } else if (kd == TJIT_BP_ARG && (uint32_t)cc->bp_ops[k].imm >= argc) {
                can_acyc = 0;
            }
        }
        if (can_acyc) {
            int32_t not_acyc_lbl = tb_new_label(c);
            x_mov_ri32(c, X_RDX, bkt | 8);
            for (uint32_t k = 0; k < cc->bp_count; k++) {
                if (cc->bp_ops[k].kind == TJIT_BP_ARG) {
                    int32_t a_off = -((int32_t)(argc - (uint32_t)cc->bp_ops[k].imm)) * 16;
                    x_mov32_rm(c, X_RAX, X_R13, a_off + 8);
                    x_cmp32_ri(c, X_RAX, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_E, not_acyc_lbl);
                    x_cmp32_ri(c, X_RAX, JS_TAG_FUNCTION_BYTECODE);
                    x_jcc(c, X_CC_E, not_acyc_lbl);
                    x_cmp32_ri(c, X_RAX, JS_TAG_NULL);
                    x_jcc(c, X_CC_E, not_acyc_lbl);
                    x_cmp32_ri(c, X_RAX, JS_TAG_UNDEFINED);
                    x_jcc(c, X_CC_E, not_acyc_lbl);
                }
            }
            int32_t do_pop_lbl = tb_new_label(c);
            x_jmp(c, do_pop_lbl);
            tb_bind(c, not_acyc_lbl);
            x_mov_ri32(c, X_RDX, bkt);
            tb_bind(c, do_pop_lbl);
        } else {
            x_mov_ri32(c, X_RDX, bkt);
        }
    }
#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(ENABLE_DUMPS) &&    \
    !defined(QJS_DEBUGGER)
    {
        int32_t bp_c_pop = tb_new_label(c), bp_pop_done = tb_new_label(c),
                bp_link_tail = tb_new_label(c), bp_linked = tb_new_label(c);
        JSMallocBlockHeader dh;
        memset(&dh, 0, sizeof(dh));
        dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
        int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                              (int32_t)offsetof(JSMallocBlockHeader, user_data);
        uint8_t gc_byte_val =
            ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];
        size_t ext_boff = tjit_bf_layout()->obj_ext_off,
               f32_boff = tjit_bf_layout()->obj_tflags32_off;
        uint8_t ext_bval = tjit_bf_layout()->obj_ext_mask,
                f32_bmask = tjit_bf_layout()->obj_tflags32_mask;

        /* R12 = ctx, RSI = fsh, EDX = bkt | (acyc ? 8 : 0). Pop inline from jrt->obj_pool[bkt] without clobbering XMMs! */
        x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
        x_cmp64_mi32(c, X_R9, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
        x_jcc(c, X_CC_NE, bp_c_pop);
        x_mov_rm(c, X_R11, X_R9, offsetof(JSRuntime, tjit_rt));
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_E, bp_c_pop);
        x_mov32_rm(c, X_RCX, X_R11,
                   (int32_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, bp_c_pop);
        x_sub32_ri(c, X_RCX, 1);
        x_mov32_mr(c, X_R11, (int32_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u),
                   X_RCX);
        x_mov_rm_idx(c, X_R8, X_R11, X_RCX, 3,
                     (int32_t)(offsetof(TJitRuntime, obj_pool) + (size_t)bkt * 2048u * 8u));

        x_mov8_mi(c, X_R8, gc_byte_off, gc_byte_val);
        x_mov32_mi32(c, X_R8, TJIT_RC_OFF, 1);
        x_mov8_mi(c, X_R8, (int32_t)ext_boff, ext_bval);
        x_and8_mi(c, X_R8, (int32_t)f32_boff, f32_bmask);
        x_mov16_mi(c, X_R8, offsetof(JSObject, class_id), JS_CLASS_OBJECT);
#ifdef QJS_PROPERTY_IC
        {
            int32_t pw_ok = tb_new_label(c);
            x_test8_mi(c, X_RSI, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
            x_jcc(c, X_CC_E, pw_ok);
            x_and8_mi(c, X_RSI, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
            x_mov_rm(c, X_RCX, X_RSI, offsetof(JSShape, proto));
            x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            tb_bind(c, pw_ok);
        }
#endif
        x_add32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_RSI);
        x_mov_mi32(c, X_R8, offsetof(JSObject, first_weak_ref), 0);
        x_mov_mi32(c, X_R8, offsetof(JSObject, u.opaque), 0);
        for (uint32_t k = cc->bp_count; k < (uint32_t)fsh->prop_count; k++) {
            /* Zero any trailing unpopulated shape slots if ever present */
            x_mov_rm(c, X_RAX, X_R8, offsetof(JSObject, prop));
            x_mov_mi32(c, X_RAX, (int32_t)(k * 16u), 0);
            x_mov_mi32(c, X_RAX, (int32_t)(k * 16u + 8u), JS_TAG_UNDEFINED);
        }

        (void)bp_link_tail;
        (void)bp_linked;
        x_lea(c, X_RDI, X_R9, offsetof(JSRuntime, gc_obj_list));
        x_mov_rm(c, X_RCX, X_RDI, offsetof(struct list_head, prev));
        x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_RDI);
        x_mov_mr(c, X_R8, offsetof(struct list_head, prev), X_RCX);
        x_mov_mr(c, X_RCX, offsetof(struct list_head, next), X_R8);
        x_mov_mr(c, X_RDI, offsetof(struct list_head, prev), X_R8);
        x_jmp(c, bp_pop_done);

        tb_bind(c, bp_c_pop);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_pop_bp_obj);
        x_call_c_reg(c, X_RAX);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov_rr(c, X_R8, X_RAX);
        tb_bind(c, bp_pop_done);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    }
#else
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_pop_bp_obj);
    x_call_c_reg(c, X_RAX);
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rr(c, X_R8, X_RAX);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
#endif

    /* 4. Unrolled field stores into obj->prop[0..prop_count-1] with direct ownership transfer! */
    JSFunctionBytecode *cb = cc->bp_cb;
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        int32_t pd = (int32_t)(k * 16u);
        uint8_t kd = cc->bp_ops[k].kind;
        int32_t imm = cc->bp_ops[k].imm;
        if (kd == TJIT_BP_UNDEF) {
            x_mov_mi32(c, X_R9, pd, 0);
            x_mov_mi32(c, X_R9, pd + 8, JS_TAG_UNDEFINED);
        } else if (kd == TJIT_BP_NULL) {
            x_mov_mi32(c, X_R9, pd, 0);
            x_mov_mi32(c, X_R9, pd + 8, JS_TAG_NULL);
        } else if (kd == TJIT_BP_BOOL) {
            x_mov_mi32(c, X_R9, pd, imm ? 1 : 0);
            x_mov_mi32(c, X_R9, pd + 8, JS_TAG_BOOL);
        } else if (kd == TJIT_BP_INT32) {
            x_mov_mi32(c, X_R9, pd, imm);
            x_mov_mi32(c, X_R9, pd + 8, JS_TAG_INT);
        } else if (kd == TJIT_BP_EMPTY_STR) {
            JSValue es = js_empty_string(ctx->rt);
            void *sptr = JS_VALUE_GET_PTR(es);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)sptr);
            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_R9, pd, X_RAX);
            x_mov_mi32(c, X_R9, pd + 8, JS_TAG_STRING);
            JS_FreeValue(ctx, es);
        } else if (kd == TJIT_BP_CONST) {
            JSValue cv = cb->cpool[imm];
            int ctg = JS_VALUE_GET_TAG(cv);
            if (ctg == JS_TAG_STRING) {
                void *sptr = JS_VALUE_GET_PTR(cv);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)sptr);
                x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_mov_mr(c, X_R9, pd, X_RAX);
                x_mov_mi32(c, X_R9, pd + 8, JS_TAG_STRING);
            } else if (ctg == JS_TAG_FLOAT64) {
                union {
                    double d;
                    uint64_t u;
                } u64;
                u64.d = JS_VALUE_GET_FLOAT64(cv);
                x_mov_ri64(c, X_RAX, u64.u);
                x_mov_mr(c, X_R9, pd, X_RAX);
                x_mov_mi32(c, X_R9, pd + 8, JS_TAG_FLOAT64);
            } else {
                x_mov_mi32(c, X_R9, pd, JS_VALUE_GET_INT(cv));
                x_mov_mi32(c, X_R9, pd + 8, ctg);
            }
        } else if (kd == TJIT_BP_ARG) {
            if ((uint32_t)imm >= argc) {
                x_mov_mi32(c, X_R9, pd, 0);
                x_mov_mi32(c, X_R9, pd + 8, JS_TAG_UNDEFINED);
            } else {
                int32_t a_off = -((int32_t)(argc - (uint32_t)imm)) * 16;
                x_load_jsval(c, X_RAX, X_RDX, X_R13, a_off);
                if (arg_uses[imm] > 1) {
                    /* Duplicate only for the first (arg_uses - 1) copies; the last copy transfers ownership! */
                    arg_uses[imm]--;
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                }
                x_store_jsval(c, X_R9, pd, X_RAX, X_RDX);
            }
        } else { /* TJIT_BP_ARG_PROP */
            uint8_t aidx = cc->bp_ops[k].arg_idx;
            int32_t a_off = -((int32_t)(argc - aidx)) * 16;
            x_mov_rm(c, X_R10, X_R13, a_off);
            x_mov_rm(c, X_R10, X_R10, offsetof(JSObject, prop));
            x_load_jsval(c, X_RAX, X_RDX, X_R10, (int32_t)(cc->bp_ops[k].cached_slot * 16u));
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R9, pd, X_RAX, X_RDX);
        }
    }
    for (uint32_t k = cc->bp_count; k < (uint32_t)fsh->prop_count; k++) {
        int32_t pd = (int32_t)(k * 16u);
        x_mov_mi32(c, X_R9, pd, 0);
        x_mov_mi32(c, X_R9, pd + 8, JS_TAG_UNDEFINED);
    }

    /* 5. Release unconsumed args (already guarded rc > 1!) and func_obj + new_target (rc -= 2)! */
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0) {
            int32_t a_off = -((int32_t)(argc - a)) * 16;
            int32_t nr = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, a_off + 8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NS, nr);
            x_mov_rm(c, X_RAX, X_R13, a_off);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            tb_bind(c, nr);
        }
    }
    x_mov_rm(c, X_R10, X_R13, fn_off);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_rm(c, X_R10, X_R13, nt_off);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R13, fn_off, X_R8);
    x_mov_mi32(c, X_R13, fn_off + 8, JS_TAG_OBJECT);
    if (argc + 1u > 0)
        x_sub64_ri(c, X_R13, (int32_t)(argc + 1u) * 16);
    x_jmp(c, done_lbl);
    return 1;
}

static int tc_is_single_fwd_method_callee(const uint8_t *cbc, uint32_t clen)
{
    uint32_t end_p = (clen >= 9u && clen <= 24u && cbc[clen - 3u] == OP_tail_call_method)
                         ? (clen - 3u)
                     : (clen >= 10u && clen <= 24u && cbc[clen - 1u] == OP_return &&
                        cbc[clen - 4u] == OP_call_method)
                         ? (clen - 4u)
                         : 0u;
    if (!end_p)
        return 0;
    for (uint32_t q = 0; q < end_p;) {
        int qop = cbc[q], qsz = tc_opcode_size(qop);
        if (qsz <= 0 || tc_branch_target(cbc, q, qop) >= 0 || qop == OP_call_method ||
            qop == OP_tail_call_method || qop == OP_call || (qop >= OP_call0 && qop <= OP_call3))
            return 0;
        q += (uint32_t)qsz;
    }
    return 1;
}

static int tc_inl_check_common_op(JSContext *ctx, JSFunctionBytecode *cb, JSVarRef **cb_vrefs,
                                  const uint8_t *cbc, uint32_t clen, uint32_t p, int op,
                                  int is_method, int *p_uses_th, uint32_t *p_inner_calls)
{
    switch (op) {
    case OP_nop:
#ifdef QJS_DEBUGGER
        return 0;
#endif
        /* fallthrough */
    case OP_drop:
    case OP_dup:
    case OP_swap:
    case OP_nip:
    case OP_insert2:
    case OP_perm3:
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
    case OP_push_bigint_i32:
    case OP_push_false:
    case OP_push_true:
    case OP_null:
    case OP_undefined:
    case OP_push_empty_string:
    case OP_push_atom_value:
    case OP_get_arg0:
    case OP_get_arg1:
    case OP_get_arg2:
    case OP_get_arg3:
    case OP_get_arg:
    case OP_put_arg0:
    case OP_put_arg1:
    case OP_put_arg2:
    case OP_put_arg3:
    case OP_put_arg:
    case OP_set_arg0:
    case OP_set_arg1:
    case OP_set_arg2:
    case OP_set_arg3:
    case OP_set_arg:
    case OP_get_loc0:
    case OP_get_loc1:
    case OP_get_loc2:
    case OP_get_loc3:
    case OP_get_loc8:
    case OP_get_loc:
    case OP_get_loc_check:
    case OP_get_loc0_loc1:
    case OP_put_loc0:
    case OP_put_loc1:
    case OP_put_loc2:
    case OP_put_loc3:
    case OP_put_loc8:
    case OP_put_loc:
    case OP_put_loc_check:
    case OP_put_loc_check_init:
    case OP_set_loc0:
    case OP_set_loc1:
    case OP_set_loc2:
    case OP_set_loc3:
    case OP_set_loc8:
    case OP_set_loc:
    case OP_set_loc_uninitialized:
    case OP_inc_loc:
    case OP_dec_loc:
    case OP_add_loc:
    case OP_get_var:
    case OP_get_var_undef:
    case OP_get_var_ref0:
    case OP_get_var_ref1:
    case OP_get_var_ref2:
    case OP_get_var_ref3:
    case OP_get_var_ref:
    case OP_get_var_ref_check:
    case OP_get_field:
    case OP_put_field:
    case OP_get_array_el:
    case OP_put_array_el:
    case OP_get_length:
    case OP_is_undefined:
    case OP_is_null:
    case OP_is_undefined_or_null:
    case OP_typeof_is_undefined:
    case OP_typeof_is_function:
    case OP_typeof:
    case OP_instanceof:
    case OP_lnot:
    case OP_not:
    case OP_neg:
    case OP_plus:
    case OP_inc:
    case OP_dec:
    case OP_post_inc:
    case OP_post_dec:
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
    case OP_xor:
    case OP_or:
    case OP_lt:
    case OP_lte:
    case OP_gt:
    case OP_gte:
    case OP_eq:
    case OP_neq:
    case OP_strict_eq:
    case OP_strict_neq:
        return 1;
    case OP_array_from:
        return get_u16(cbc + p + 1) <= 8u;
    case OP_push_const8:
    case OP_push_const: {
        uint32_t cidx = (op == OP_push_const8) ? cbc[p + 1] : get_u32(cbc + p + 1);
        if (!cb->cpool || cidx >= (uint32_t)cb->cpool_count)
            return 0;
        int ctag = JS_VALUE_GET_TAG(cb->cpool[cidx]);
        return (ctag == JS_TAG_INT || ctag == JS_TAG_BOOL || ctag == JS_TAG_NULL ||
                ctag == JS_TAG_UNDEFINED || ctag == JS_TAG_FLOAT64 || ctag == JS_TAG_STRING ||
                ctag == JS_TAG_SHORT_BIG_INT || ctag == JS_TAG_BIG_INT);
    }
    case OP_push_this:
        if (!is_method && !cb->is_strict_mode)
            return 0;
        *p_uses_th = 1;
        return 1;
    case OP_get_field2: {
        uint32_t f2_atom = get_u32(cbc + p + 1);
        if (!ctx->rt->tjit_rt)
            return 0;
        if (tc_is_single_fwd_method_callee(cbc, clen))
            return 1;
        JSAtom min_a = JS_NewAtom(ctx, "min"), max_a = JS_NewAtom(ctx, "max");
        int is_minmax = ((JSAtom)f2_atom == min_a || (JSAtom)f2_atom == max_a);
        JS_FreeAtom(ctx, min_a);
        JS_FreeAtom(ctx, max_a);
        (void)tc_try_prepare_cca_stub(ctx, ctx->rt->tjit_rt, f2_atom);
        return is_minmax || clen <= 72u || tc_get_str_locale_compare_fn(ctx, f2_atom) != NULL;
    }
    case OP_call0:
    case OP_call1:
    case OP_call2:
    case OP_call3:
    case OP_call: {
        if (is_method == 2)
            return 0;
        uint32_t ic_argc =
            (op == OP_call) ? (uint32_t)get_u16(cbc + p + 1) : (uint32_t)(op - OP_call0);
        TJitRuntime *jrt_i = ctx->rt->tjit_rt;
        if (ic_argc > 3u || !jrt_i)
            return 0;
        if (!jrt_i->call_ic_pool || !cb->tjit_code || cb->tjit_code->call_ic_cnt == 0u)
            return 0;
        const TJitCallICSite *cpool = (const TJitCallICSite *)jrt_i->call_ic_pool;
        for (uint32_t ci = 0; ci < cb->tjit_code->call_ic_cnt; ci++) {
            const TJitCallICSite *cs = &cpool[cb->tjit_code->call_ic_base + ci];
            if (cs->pc_off == p) {
                if (!cs->megamorphic && cs->count == 1u && cs->epoch == jrt_i->bc_free_epoch) {
                    if (tjit_cic_target_is_cfunc(cs->targets[0])) {
                        uint64_t rcf = tjit_cic_target_cfunc(cs->targets[0]);
                        const TJitCFuncDispSlot *csl = tjit_lookup_dcs_cfunc_slot(jrt_i, rcf);
                        if (csl && csl->target && csl->target != jrt_i->dcs_cf_reentrant_c)
                            return (++(*p_inner_calls) <= 2u);
                    }
                }
                break;
            }
        }
        return 0;
    }
    case OP_call_method:
    case OP_tail_call_method: {
        if (is_method == 2 && op == OP_tail_call_method)
            return 0;
        uint32_t ic_argc = (uint32_t)get_u16(cbc + p + 1);
        if (is_method == 2 && op == OP_call_method && ic_argc == 0u && p >= 8u &&
            cbc[p - 8u] == OP_get_var_ref_check && get_u16(cbc + p - 7u) == 0u &&
            cbc[p - 5u] == OP_dup && cbc[p - 4u] == OP_if_false8 && cbc[p - 3u] == 6u)
            return 1;
        int is_fwd_m = (is_method != 2 && tc_is_single_fwd_method_callee(cbc, clen));
        return ((is_fwd_m ? (ic_argc <= 2u)
                          : (op == OP_call_method && ic_argc >= 1u && ic_argc <= 2u)) &&
                ctx->rt->tjit_rt && ++(*p_inner_calls) <= 2u);
    }
    case OP_call_constructor:
        return get_u16(cbc + p + 1) <= 8u;
    case OP_goto8:
    case OP_goto16:
    case OP_goto:
    case OP_if_false8:
    case OP_if_false:
    case OP_if_true8:
    case OP_if_true: {
        int32_t tgt = tc_branch_target(cbc, p, op);
        return (tgt > (int32_t)p && (uint32_t)tgt < clen);
    }
    default:
        return 0;
    }
}

static int tc_is_general_inlineable_callee_vrefs(JSContext *ctx, JSFunctionBytecode *caller_b,
                                                 JSFunctionBytecode *cb, JSVarRef **cb_vrefs,
                                                 int is_method, uint32_t argc, int32_t sp_after_pop,
                                                 uint32_t max_bc_len, uint8_t *out_uses_this)
{
    if (!cb || cb == caller_b || cb->realm != ctx || cb->func_kind != JS_FUNC_NORMAL)
        return 0;
    if (cb->is_derived_class_constructor || cb->need_home_object)
        return 0;
    if (!cb->byte_code_buf || cb->byte_code_len <= 0 || (uint32_t)cb->byte_code_len > max_bc_len ||
        cb->byte_code_len > 140)
        return 0;
    if (cb->arg_count > 6 || cb->var_count > 6 || cb->var_ref_count != 0 ||
        cb->closure_var_count > 6)
        return 0;
    int32_t eff_caller_stk =
        (caller_b->func_kind == JS_FUNC_NORMAL && (int32_t)caller_b->stack_size < 16)
            ? 16
            : (int32_t)caller_b->stack_size;
    if (sp_after_pop < 0 || sp_after_pop + (int32_t)cb->stack_size > eff_caller_stk)
        return 0;

    const uint8_t *cbc = cb->byte_code_buf;
    uint32_t clen = (uint32_t)cb->byte_code_len;
    int uses_th = (is_method == 2) ? 1 : 0;
    uint32_t inner_calls = 0;
    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p];
        if (op == OP_put_array_el && cb->is_strict_mode != caller_b->is_strict_mode)
            return 0;
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > clen)
            return 0;
        if (op == OP_return_undef) {
            /* ok */
        } else if (op == OP_return) {
            if (is_method == 2)
                return 0;
        } else if (op == OP_check_ctor) {
            if (is_method != 2)
                return 0;
        } else if (!tc_inl_check_common_op(ctx, cb, cb_vrefs, cbc, clen, p, op, is_method, &uses_th,
                                           &inner_calls)) {
            return 0;
        }
        (void)argc;
        p += (uint32_t)sz;
    }
    uint32_t total_slots = (uint32_t)cb->arg_count + (uint32_t)cb->var_count + (uses_th ? 1u : 0u) +
                           (cb->closure_var_count > 0 ? 1u : 0u);
    if (total_slots > 12u)
        return 0;

    /* Verify exact stack discipline across all paths and exact depth 1/0 at every return (rejects switch leftover stack items!) */
    int16_t csp[144];
    for (uint32_t i = 0; i <= clen && i < 144u; i++)
        csp[i] = -1;
    csp[0] = 0;
    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p];
        int sz = tc_opcode_size(op);
        int16_t cur = csp[p];
        if (cur >= 0) {
            if (op == OP_return) {
                if (cur != 1)
                    return 0;
            } else if (op == OP_return_undef) {
                if (cur != 0)
                    return 0;
            } else if (op == OP_tail_call) {
                if (cur != (int16_t)(1 + get_u16(cbc + p + 1)))
                    return 0;
            } else if (op == OP_tail_call_method) {
                if (cur != (int16_t)(2 + get_u16(cbc + p + 1)))
                    return 0;
            } else {
                int16_t pop_n = (int16_t)tc_op_npop[op];
                if (op >= OP_call0 && op <= OP_call3)
                    pop_n = (int16_t)(1 + (op - OP_call0));
                else if (op == OP_call)
                    pop_n = (int16_t)(1 + get_u16(cbc + p + 1));
                else if (op == OP_call_method)
                    pop_n = (int16_t)(2 + get_u16(cbc + p + 1));
                else if (op == OP_call_constructor)
                    pop_n = (int16_t)(2 + get_u16(cbc + p + 1));
                else if (op == OP_array_from)
                    pop_n = (int16_t)get_u16(cbc + p + 1);
                int16_t nxt = (int16_t)(cur - pop_n + (int16_t)tc_op_npush[op]);
                if (nxt < 0 || nxt > (int16_t)cb->stack_size || nxt >= 32)
                    return 0;
                int32_t tgt = tc_branch_target(cbc, p, op);
                if (tgt >= 0) {
                    if (csp[tgt] >= 0 && csp[tgt] != nxt)
                        return 0;
                    csp[tgt] = nxt;
                }
                if (op != OP_goto8 && op != OP_goto16 && op != OP_goto) {
                    uint32_t np = p + (uint32_t)sz;
                    if (np >= clen)
                        return 0;
                    if (csp[np] >= 0 && csp[np] != nxt)
                        return 0;
                    csp[np] = nxt;
                }
            }
        }
        p += (uint32_t)sz;
    }

    *out_uses_this = (uint8_t)uses_th;
    return 1;
}

static int tc_slot_referenced_after(const uint8_t *cbc, uint32_t clen, uint32_t after_pos,
                                    int is_arg, uint32_t idx)
{
    for (uint32_t p = after_pos; p < clen;) {
        int op = cbc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > clen)
            return 1;
        if (is_arg) {
            if (op >= OP_get_arg0 && op <= OP_get_arg3 && (uint32_t)(op - OP_get_arg0) == idx)
                return 1;
            if (op >= OP_put_arg0 && op <= OP_put_arg3 && (uint32_t)(op - OP_put_arg0) == idx)
                return 1;
            if (op >= OP_set_arg0 && op <= OP_set_arg3 && (uint32_t)(op - OP_set_arg0) == idx)
                return 1;
            if ((op == OP_get_arg || op == OP_put_arg || op == OP_set_arg) &&
                get_u16(cbc + p + 1) == idx)
                return 1;
        } else {
            if (op >= OP_get_loc0 && op <= OP_get_loc3 && (uint32_t)(op - OP_get_loc0) == idx)
                return 1;
            if (op >= OP_put_loc0 && op <= OP_put_loc3 && (uint32_t)(op - OP_put_loc0) == idx)
                return 1;
            if (op >= OP_set_loc0 && op <= OP_set_loc3 && (uint32_t)(op - OP_set_loc0) == idx)
                return 1;
            if (op == OP_get_loc0_loc1 && (idx == 0u || idx == 1u))
                return 1;
            if ((op == OP_get_loc8 || op == OP_put_loc8 || op == OP_set_loc8 || op == OP_inc_loc ||
                 op == OP_dec_loc || op == OP_add_loc) &&
                cbc[p + 1] == idx)
                return 1;
            if ((op == OP_get_loc || op == OP_put_loc || op == OP_set_loc ||
                 op == OP_get_loc_check || op == OP_put_loc_check || op == OP_put_loc_check_init ||
                 op == OP_set_loc_uninitialized) &&
                get_u16(cbc + p + 1) == idx)
                return 1;
        }
        p += (uint32_t)sz;
    }
    return 0;
}

/* Emit general acyclic small-callee body into caller!
 * Scratch layout at [RBP - 192 .. RBP - 64) (8 JSValue slots = 128B, pre-initialized to JS_UNDEFINED):
 *   slots [0 .. arg_count-1]                  = callee args (base R15 = RBP - 192)
 *   slots [arg_count .. arg_count+var_count-1]= callee vars (base R14 = RBP - 192 + arg_count*16)
 *   slot  [this_slot]                         = callee receiver (if cb_uses_this)
 *   slot  [keep_fn_slot]                      = callee fn_obj (if closure_var_count > 0) */
static int tc_scan_sro_callee(JSContext *ctx, JSFunctionBytecode *caller_b, JSFunctionBytecode *cb,
                              int is_method, uint32_t argc, int32_t sp_after_pop,
                              uint32_t max_bc_len, TJitInlineWay *out_way)
{
    if (!cb || cb == caller_b || cb->realm != ctx || cb->func_kind != JS_FUNC_NORMAL)
        return 0;
    if (cb->is_derived_class_constructor || cb->need_home_object)
        return 0;
    if (!cb->byte_code_buf || cb->byte_code_len < 7 || (uint32_t)cb->byte_code_len > max_bc_len ||
        cb->byte_code_len > 140)
        return 0;
    if (cb->arg_count > 6 || cb->var_count > 6 || cb->var_ref_count != 0 ||
        cb->closure_var_count > 6)
        return 0;
    int32_t eff_caller_stk =
        (caller_b->func_kind == JS_FUNC_NORMAL && (int32_t)caller_b->stack_size < 16)
            ? 16
            : (int32_t)caller_b->stack_size;
    if (sp_after_pop < 0 || sp_after_pop + (int32_t)cb->stack_size + 4 > eff_caller_stk)
        return 0;

    const uint8_t *cbc = cb->byte_code_buf;
    uint32_t clen = (uint32_t)cb->byte_code_len;
    if (cbc[clen - 1u] != OP_return)
        return 0;

    int uses_th = 0;
    uint32_t inner_calls = 0;
    uint32_t rblk_cnt = 0;
    int32_t rblk_obj[2] = {-1, -1};
    int32_t rblk_ret[2] = {-1, -1};
    uint32_t rblk_dcnt[2] = {0, 0};
    uint16_t rblk_dpos[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
    uint32_t rblk_atoms[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
    int in_rblk = 0;

    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p];
        if (op == OP_put_array_el && cb->is_strict_mode != caller_b->is_strict_mode)
            return 0;
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > clen)
            return 0;
        switch (op) {
        case OP_object:
            if (in_rblk || rblk_cnt >= 2u)
                return 0;
            rblk_obj[rblk_cnt] = (int32_t)p;
            in_rblk = 1;
            break;
        case OP_define_field: {
            if (!in_rblk || rblk_dcnt[rblk_cnt] >= 4u)
                return 0;
            uint32_t fa = get_u32(cbc + p + 1);
            if ((JSAtom)fa == JS_ATOM___proto__)
                return 0;
            uint32_t dc = rblk_dcnt[rblk_cnt];
            for (uint32_t k = 0; k < dc; k++)
                if (rblk_atoms[rblk_cnt][k] == fa)
                    return 0;
            rblk_dpos[rblk_cnt][dc] = (uint16_t)p;
            rblk_atoms[rblk_cnt][dc] = fa;
            rblk_dcnt[rblk_cnt] = dc + 1u;
            break;
        }
        case OP_return:
            if (!in_rblk || rblk_dcnt[rblk_cnt] < 1u)
                return 0;
            if ((uint32_t)rblk_dpos[rblk_cnt][rblk_dcnt[rblk_cnt] - 1u] + 5u != p)
                return 0;
            rblk_ret[rblk_cnt] = (int32_t)p;
            rblk_cnt++;
            in_rblk = 0;
            break;
        case OP_array_from:
        case OP_tail_call_method:
        case OP_call_constructor:
            return 0;
        case OP_goto8:
        case OP_goto16:
        case OP_goto:
        case OP_if_false8:
        case OP_if_false:
        case OP_if_true8:
        case OP_if_true:
            if (in_rblk || !tc_inl_check_common_op(ctx, cb, NULL, cbc, clen, p, op, is_method,
                                                   &uses_th, &inner_calls))
                return 0;
            break;
        default:
            if (!tc_inl_check_common_op(ctx, cb, NULL, cbc, clen, p, op, is_method, &uses_th,
                                        &inner_calls))
                return 0;
            break;
        }
        (void)argc;
        p += (uint32_t)sz;
    }

    if (in_rblk || rblk_cnt < 1u || rblk_cnt > 2u || (uint32_t)rblk_ret[rblk_cnt - 1u] != clen - 1u)
        return 0;
    uint32_t def_cnt = rblk_dcnt[0];
    if (rblk_cnt == 2u) {
        if (rblk_dcnt[1] != def_cnt)
            return 0;
        for (uint32_t k = 0; k < def_cnt; k++) {
            if (rblk_atoms[0][k] != rblk_atoms[1][k])
                return 0;
        }
    }

    /* Verify branches never jump across OP_object or OP_define_field boundaries! */
    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p];
        int sz = tc_opcode_size(op);
        int32_t tgt = tc_branch_target(cbc, p, op);
        if (tgt >= 0) {
            int in_b = -1;
            for (uint32_t bi = 0; bi < rblk_cnt; bi++) {
                if ((int32_t)p >= rblk_obj[bi] && (int32_t)p <= rblk_ret[bi])
                    in_b = (int)bi;
            }
            if (in_b >= 0) {
                int interval_ok = 0;
                for (uint32_t k = 0; k < def_cnt; k++) {
                    uint32_t lo = (k == 0) ? ((uint32_t)rblk_obj[in_b] + 1u)
                                           : ((uint32_t)rblk_dpos[in_b][k - 1u] + 5u);
                    uint32_t hi = (uint32_t)rblk_dpos[in_b][k];
                    if (p >= lo && p < hi && (uint32_t)tgt <= hi) {
                        interval_ok = 1;
                        break;
                    }
                }
                if (!interval_ok)
                    return 0;
            } else {
                for (uint32_t bi = 0; bi < rblk_cnt; bi++) {
                    if (tgt > rblk_obj[bi] && tgt <= rblk_ret[bi])
                        return 0;
                }
            }
        }
        p += (uint32_t)sz;
    }

    uint32_t total_slots = (uint32_t)cb->arg_count + (uint32_t)cb->var_count + (uses_th ? 1u : 0u) +
                           (cb->closure_var_count > 0 ? 1u : 0u);
    if (total_slots > 12u)
        return 0;

    int16_t csp[144];
    for (uint32_t i = 0; i <= clen && i < 144u; i++)
        csp[i] = -1;
    csp[0] = 0;
    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p];
        int sz = tc_opcode_size(op);
        int16_t cur = csp[p];
        if (cur < 0)
            return 0; /* Reject unreachable dead blocks in SRO callee for clean stack discipline */
        if (op == OP_return) {
            if (cur != 1)
                return 0;
        } else {
            int16_t pop_n = (int16_t)tc_op_npop[op];
            if (op >= OP_call0 && op <= OP_call3)
                pop_n = (int16_t)(1 + (op - OP_call0));
            else if (op == OP_call)
                pop_n = (int16_t)(1 + get_u16(cbc + p + 1));
            int16_t nxt = (int16_t)(cur - pop_n + (int16_t)tc_op_npush[op]);
            if (nxt < 0 || nxt > (int16_t)cb->stack_size || nxt >= 28)
                return 0;
            int32_t tgt = tc_branch_target(cbc, p, op);
            if (tgt >= 0) {
                if (csp[tgt] >= 0 && csp[tgt] != nxt)
                    return 0;
                csp[tgt] = nxt;
            }
            if (op != OP_goto8 && op != OP_goto16 && op != OP_goto) {
                uint32_t np = p + (uint32_t)sz;
                if (np >= clen || (csp[np] >= 0 && csp[np] != nxt))
                    return 0;
                csp[np] = nxt;
            }
        }
        p += (uint32_t)sz;
    }
    for (uint32_t bi = 0; bi < rblk_cnt; bi++) {
        if (csp[rblk_obj[bi]] != 0)
            return 0;
        for (uint32_t k = 0; k < def_cnt; k++) {
            if (csp[rblk_dpos[bi][k]] != 2)
                return 0;
        }
    }

    if (out_way) {
        out_way->cb_uses_this = (uint8_t)uses_th;
        out_way->sro_cnt = (uint8_t)def_cnt;
        out_way->sro_obj_pos = (uint16_t)rblk_obj[0];
        for (uint32_t k = 0; k < def_cnt; k++) {
            out_way->sro_def_pos[k] = rblk_dpos[0][k];
            out_way->sro_atoms[k] = rblk_atoms[0][k];
        }
    }
    return 1;
}

static int tc_scan_sro_callee_quick(JSContext *ctx, JSFunctionBytecode *caller_b,
                                    JSFunctionBytecode *cb, int is_method, uint32_t max_bc_len)
{
    return tc_scan_sro_callee(ctx, caller_b, cb, is_method, 0, 0, max_bc_len, NULL);
}

static int tc_parse_destr_put_loc(const uint8_t *bc, uint32_t bc_len, uint32_t *pq,
                                  uint16_t *out_loc, uint8_t *out_tdz)
{
    uint32_t q = *pq;
    if (q >= bc_len)
        return 0;
    uint8_t sop = bc[q];
    if (sop >= OP_put_loc0 && sop <= OP_put_loc3) {
        *out_loc = (uint16_t)(sop - OP_put_loc0);
        *out_tdz = 0;
        *pq = q + 1u;
        return 1;
    }
    if (sop == OP_put_loc8 && q + 2u <= bc_len) {
        *out_loc = (uint16_t)bc[q + 1u];
        *out_tdz = 0;
        *pq = q + 2u;
        return 1;
    }
    if (sop == OP_put_loc && q + 3u <= bc_len) {
        *out_loc = (uint16_t)get_u16(bc + q + 1u);
        *out_tdz = 0;
        *pq = q + 3u;
        return 1;
    }
    if (sop == OP_put_loc_check && q + 3u <= bc_len) {
        *out_loc = (uint16_t)get_u16(bc + q + 1u);
        *out_tdz = 1;
        *pq = q + 3u;
        return 1;
    }
    return 0;
}

/* Match BOTH statement assignment `({ k0: v0, ... } = fn(...));` AND declaration `const/let { k0, ... } = fn(...);`! */
static int tc_is_general_inlineable_callee_ex(JSContext *ctx, JSFunctionBytecode *caller_b,
                                              JSFunctionBytecode *cb, int is_method, uint32_t argc,
                                              int32_t sp_after_pop, uint32_t max_bc_len,
                                              uint8_t *out_uses_this)
{
    return tc_is_general_inlineable_callee_vrefs(ctx, caller_b, cb, NULL, is_method, argc,
                                                 sp_after_pop, max_bc_len, out_uses_this);
}

static int tc_scan_caller_sro_destr(JSFunctionBytecode *caller_b, const uint8_t *bc,
                                    uint32_t bc_len, uint32_t after_call_pos,
                                    TJitInlineSitePlan *pl)
{
    uint32_t q = after_call_pos;
    while (q < bc_len && bc[q] == OP_nop)
        q++;
    if (q >= bc_len)
        return 0;

    int is_assign_form = 0;
    if (bc[q] == OP_goto8 || bc[q] == OP_goto16 || bc[q] == OP_goto) {
        int32_t tgt1 = tc_branch_target(bc, q, bc[q]);
        if (tgt1 < 0 || (uint32_t)tgt1 >= bc_len)
            return 0;
        q = (uint32_t)tgt1;
        while (q < bc_len && bc[q] == OP_nop)
            q++;
        if (q + 2u > bc_len || bc[q] != OP_dup || bc[q + 1u] != OP_to_object)
            return 0;
        q += 2u;
        is_assign_form = 1;
    } else if (bc[q] == OP_to_object) {
        q += 1u;
    } else {
        return 0;
    }

    uint8_t cnt = 0;
    uint8_t tdz[4] = {0, 0, 0, 0};
    uint16_t locs[4] = {0, 0, 0, 0};
    uint32_t atoms[4] = {0, 0, 0, 0};

    while (q < bc_len && cnt < 4u) {
        while (q < bc_len && bc[q] == OP_nop)
            q++;
        if (q >= bc_len || bc[q] == OP_drop)
            break;
        uint32_t fatom = 0;
        if (bc[q] == OP_dup && q + 6u <= bc_len && bc[q + 1u] == OP_get_field) {
            fatom = get_u32(bc + q + 2u);
            q += 6u;
        } else if (bc[q] == OP_get_field2 && q + 5u <= bc_len) {
            fatom = get_u32(bc + q + 1u);
            q += 5u;
        } else {
            return 0;
        }
        uint16_t loc_idx = 0;
        uint8_t need_tdz = 0;
        if (!tc_parse_destr_put_loc(bc, bc_len, &q, &loc_idx, &need_tdz))
            return 0;
        if (loc_idx >= (uint16_t)caller_b->var_count)
            return 0;
        atoms[cnt] = fatom;
        locs[cnt] = loc_idx;
        tdz[cnt] = need_tdz;
        cnt++;
    }

    if (cnt < 1u || cnt > 4u || q >= bc_len || bc[q] != OP_drop)
        return 0;
    q += 1u;

    if (is_assign_form) {
        while (q < bc_len && bc[q] == OP_nop)
            q++;
        if (q >= bc_len || (bc[q] != OP_goto8 && bc[q] != OP_goto16 && bc[q] != OP_goto))
            return 0;
        int32_t tgt2 = tc_branch_target(bc, q, bc[q]);
        if (tgt2 < 0 || (uint32_t)tgt2 >= bc_len)
            return 0;
        q = (uint32_t)tgt2;
        while (q < bc_len && bc[q] == OP_nop)
            q++;
        if (q < bc_len && bc[q] == OP_drop) {
            q += 1u;
        } else if (q < bc_len && bc[q] == OP_return_undef) {
            /* resolve_labels stripped trailing OP_drop before OP_return_undef */
        } else {
            return 0;
        }
    }

    if (q >= bc_len)
        return 0;
    pl->destr_cnt = cnt;
    pl->destr_resume_pc = q;
    for (uint8_t i = 0; i < cnt; i++) {
        pl->destr_atoms[i] = atoms[i];
        pl->destr_locs[i] = locs[i];
        pl->destr_tdz[i] = tdz[i];
    }
    return 1;
}

static void tc_emit_inl_free_scratch_range(TJitCompiler *ptc, TJitRuntime *jrt, uint32_t call_pos,
                                           int32_t scr_base, uint32_t count)
{
    TJitBuf *c = &ptc->code;
    for (uint32_t s = 0; s < count; s++) {
        int32_t off = scr_base + (int32_t)(s * 16);
        x_load_jsval(c, X_RAX, X_RDX, X_RBP, off);
        x_mov_mi32(c, X_RBP, off, 0);
        x_mov_mi32(c, X_RBP, off + 8, JS_TAG_UNDEFINED);
        if (!tc_try_emit_compact_free_rax(ptc, jrt, 1)) {
            int32_t sl_done = tb_new_label(c);
            int32_t sl_free = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, sl_done, -1, 0, 0);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, sl_free);
            tb_bind(c, sl_done);
        }
    }
}

/* Shared [R13]-stack-mode bytecode emitter for pure/common opcodes across main compiler & inliner */
static int tc_emit_stack_common_op(TJitCompiler *ptc, JSContext *ctx, TJitRuntime *jrt, int op,
                                   uint32_t imm_arg, uint32_t pc_for_slow)
{
    TJitBuf *c = &ptc->code;
    switch (op) {
    case OP_push_empty_string: {
        void *es = ctx->rt->atom_array[JS_ATOM_empty_string];
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)es);
        x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_mov_mr(c, X_R13, 0, X_RAX);
        x_mov_mi32(c, X_R13, 8, JS_TAG_STRING);
        x_add64_ri(c, X_R13, 16);
        return 1;
    }
    case OP_push_atom_value: {
        if (!__JS_AtomIsTaggedInt(imm_arg) && imm_arg < (uint32_t)ctx->rt->atom_size &&
            ctx->rt->atom_array[imm_arg] != NULL) {
            JSAtomStruct *aptr = ctx->rt->atom_array[imm_arg];
            int32_t atag = (aptr->atom_type == JS_ATOM_TYPE_STRING) ? JS_TAG_STRING : JS_TAG_SYMBOL;
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)aptr);
            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_R13, 0, X_RAX);
            x_mov_mi32(c, X_R13, 8, atag);
            x_add64_ri(c, X_R13, 16);
            return 1;
        }
        int32_t cont = tb_new_label(c);
        int32_t slow =
            tc_add_slow(ptc, TJIT_SLOW_PUSH_ATOM_VALUE, pc_for_slow, cont, -1, imm_arg, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        return 1;
    }
    case OP_perm3:
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -48);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        return 1;
    case OP_typeof: {
        int32_t to_ok = tb_new_label(c);
        int32_t to_sl = tc_add_slow(ptc, TJIT_SLOW_TYPEOF, pc_for_slow, to_ok, -1, 0, 0);
        x_jmp(c, to_sl);
        tb_bind(c, to_ok);
        return 1;
    }
    case OP_instanceof: {
        int32_t io_ok = tb_new_label(c);
        int32_t io_sl = tc_add_slow(ptc, TJIT_SLOW_INSTANCEOF, pc_for_slow, io_ok, -1, 0, 0);
#ifdef QJS_PROPERTY_IC
        if (!jrt->io_pool)
            jrt->io_pool = calloc(1024, sizeof(TJitInstanceOfCache));
        if (jrt->io_pool && jrt->io_pool_next < 1024 && ptc->stub_cnt > 0) {
            TJitInstanceOfCache *io_c = &((TJitInstanceOfCache *)jrt->io_pool)[jrt->io_pool_next++];
            ptc->stubs[ptc->stub_cnt - 1].ptr_arg = io_c;
            int32_t lhs_nu = tb_new_label(c), res_f = tb_new_label(c);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, io_sl);
            x_mov_rm(c, X_R9, X_R13, -16);
            x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, io_sl);
            x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)io_c);
            x_cmp64_mr(c, X_R11, offsetof(TJitInstanceOfCache, rhs_obj), X_R9);
            x_jcc(c, X_CC_NE, io_sl);
            x_mov_rm(c, X_RAX, X_R9, offsetof(JSObject, shape));
            x_cmp64_mr(c, X_R11, offsetof(TJitInstanceOfCache, rhs_shape), X_RAX);
            x_jcc(c, X_CC_NE, io_sl);
            x_movzx16_rm(c, X_RAX, X_R9, offsetof(JSObject, class_id));
            x_movzx16_rm(c, X_RCX, X_R11, offsetof(TJitInstanceOfCache, rhs_class_id));
            x_cmp32_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_NE, io_sl);
            x_mov_ri64(c, X_R10, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
            x_mov_rm(c, X_R10, X_R10, 0);
            x_test64_rr(c, X_R10, X_R10);
            x_jcc(c, X_CC_E, io_sl);
            x_cmp64_mr(c, X_R11, offsetof(TJitInstanceOfCache, epoch), X_R10);
            x_jcc(c, X_CC_NE, io_sl);
            x_mov_rm(c, X_R10, X_R9, offsetof(JSObject, prop));
            x_mov32_rm(c, X_RAX, X_R11, offsetof(TJitInstanceOfCache, proto_slot));
            x_shl64_ri(c, X_RAX, 4);
            x_add64_rr(c, X_R10, X_RAX);
            x_cmp32_mi(c, X_R10, 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, io_sl);
            x_mov_rm(c, X_R10, X_R10, 0);
            int32_t io_t = tb_new_label(c), io_f0 = tb_new_label(c);
            int32_t io_f0_dec = tb_new_label(c), lhs_not_str = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NS, lhs_nu);
            x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
            x_jcc(c, X_CC_NE, lhs_not_str);
            x_mov_rm(c, X_R8, X_R13, -32);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, io_sl);
            x_jmp(c, io_f0_dec);
            tb_bind(c, lhs_not_str);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, io_sl);
            x_mov_rm(c, X_R8, X_R13, -32);
            x_cmp64_rr(c, X_R8, X_R9);
            x_jcc(c, X_CC_E, io_sl);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, io_sl);
            x_mov_rr(c, X_RDX, X_R8);
            x_mov_rm(c, X_RAX, X_RDX, offsetof(JSObject, shape));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSShape, proto));
            x_cmp64_rr(c, X_RAX, X_R10);
            x_jcc(c, X_CC_NE, res_f);
            tb_bind(c, io_t);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
            x_mov_mi32(c, X_R13, -32, 1);
            x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, io_ok);
            tb_bind(c, res_f);
            for (int hp = 0; hp < 4; hp++) {
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, io_f0);
                x_mov_rr(c, X_RDX, X_RAX);
                x_mov_rm(c, X_RAX, X_RDX, offsetof(JSObject, shape));
                x_mov_rm(c, X_RAX, X_RAX, offsetof(JSShape, proto));
                x_cmp64_rr(c, X_RAX, X_R10);
                x_jcc(c, X_CC_E, io_t);
            }
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, io_sl);
            tb_bind(c, io_f0);
            x_movzx16_rm(c, X_RAX, X_RDX, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_PROXY);
            x_jcc(c, X_CC_E, io_sl);
            tb_bind(c, io_f0_dec);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            tb_bind(c, lhs_nu);
            x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
            x_mov_mi32(c, X_R13, -32, 0);
            x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, io_ok);
            return 1;
        }
#endif
        x_jmp(c, io_sl);
        tb_bind(c, io_ok);
        return 1;
    }
    case OP_is_undefined:
    case OP_is_null: {
        int want_tag = (op == OP_is_undefined) ? JS_TAG_UNDEFINED : JS_TAG_NULL;
        int32_t iu_ok = tb_new_label(c);
        int32_t iu_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, pc_for_slow, iu_ok, -1, 0, 0);
        x_cmp32_mi(c, X_R13, -8, want_tag);
        x_setcc(c, X_CC_E, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_load_jsval(c, X_RCX, X_RDX, X_R13, -16);
        x_mov32_mr(c, X_R13, -16, X_RAX);
        x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
        x_mov_rr(c, X_RAX, X_RCX);
        x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, iu_sl);
        tb_bind(c, iu_ok);
        return 1;
    }
    case OP_typeof_is_undefined: {
        int32_t ti_ok = tb_new_label(c), ti_f = tb_new_label(c), ti_chk = tb_new_label(c);
        int32_t ti_sl = tc_add_slow(ptc, TJIT_SLOW_TYPEOF_IS, pc_for_slow, ti_ok, -1, 0, 0);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
        x_jcc(c, X_CC_NE, ti_chk);
        x_mov_mi32(c, X_R13, -16, 1);
        x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
        x_jmp(c, ti_ok);
        tb_bind(c, ti_chk);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, ti_f);
        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_NE, ti_sl);
        tb_bind(c, ti_f);
        x_mov_mi32(c, X_R13, -16, 0);
        x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
        tb_bind(c, ti_ok);
        return 1;
    }
    case OP_typeof_is_function: {
        int32_t cont = tb_new_label(c), set_false = tb_new_label(c), is_fn = tb_new_label(c);
        int32_t slow = tc_add_slow(ptc, TJIT_SLOW_TYPEOF_IS, pc_for_slow, cont, -1, 1, 0);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, set_false);
        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_E, set_false);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, slow);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        {
            size_t hd_off = tjit_bf_layout()->obj_htmldda_off;
            uint8_t hd_mask = tjit_bf_layout()->obj_htmldda_mask;
            x_test8_mi(c, X_RAX, (int32_t)hd_off, hd_mask);
            x_jcc(c, X_CC_NE, slow);
        }
        x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RCX, JS_CLASS_BYTECODE_FUNCTION);
        x_jcc(c, X_CC_E, is_fn);
        x_cmp32_ri(c, X_RCX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_E, is_fn);
        x_cmp32_ri(c, X_RCX, JS_CLASS_OBJECT);
        x_jcc(c, X_CC_NE, slow);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        tb_bind(c, set_false);
        x_mov_mi32(c, X_R13, -16, 0);
        x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
        x_jmp(c, cont);
        tb_bind(c, is_fn);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_R13, -16, 1);
        x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
        tb_bind(c, cont);
        return 1;
    }
    default:
        return 0;
    }
}

static int tc_emit_inlined_callee_way(TJitCompiler *ptc, JSContext *ctx, TJitRuntime *jrt,
                                      JSFunctionBytecode *caller_b, uint32_t call_pos,
                                      uint32_t inl_idx, uint32_t way_idx, uint32_t call_sz,
                                      uint32_t argc, int is_method, const TJitInlineSitePlan *plan,
                                      const TJitInlineWay *way, int32_t next_way_lbl,
                                      int32_t fallback_dcs_lbl, int32_t after_call_lbl)
{
    TJitBuf *c = &ptc->code;
    JSFunctionBytecode *cb = way->cb;
    const uint8_t *cbc = cb->byte_code_buf;
    uint32_t clen = (uint32_t)cb->byte_code_len;
    const int32_t SCR_BASE = -256;
    uint32_t packed_site_way = ((inl_idx & 0x3fu) << 10) | ((way_idx & 3u) << 8);

    int32_t lbls[144];
    for (uint32_t i = 0; i < clen; i++)
        lbls[i] = -1;
    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p];
        int sz = tc_opcode_size(op);
        int32_t tgt = tc_branch_target(cbc, p, op);
        if (tgt >= 0 && (uint32_t)tgt < clen && lbls[tgt] < 0)
            lbls[tgt] = tb_new_label(c);
        p += (uint32_t)sz;
    }
    int32_t inl_ret_lbl = tb_new_label(c);
    int32_t sro_ret_lbl = (way->sro_cnt > 0 && plan && plan->destr_cnt > 0) ? tb_new_label(c) : -1;
    uint32_t inl_ctor_idx = 0;
    int32_t fn_off = (is_method == 2) ? -((int32_t)argc + 2) * 16 : -((int32_t)argc + 1) * 16;
    int32_t th_off = -((int32_t)argc + 2) * 16;

    /* R10 = fn_obj, R11 = fn_obj->u.func.function_bytecode already loaded by site header (unless elided IIFE)! */
    if (!(plan && plan->is_iife_elided)) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)cb);
        x_cmp64_rr(c, X_R11, X_RAX);
        x_jcc(c, X_CC_NE, next_way_lbl);
    }
    if (is_method == 2) {
        /* C2a: Guard new_target == func_obj, rc > 2, epoch & prototype watchpoint, and pop pooled this_obj! */
        const TJitCtorCache *cc = (const TJitCtorCache *)plan->ctor_cc;
        JSShape *fsh = cc->final_shapes[0];
        uint32_t pslot = cc->final_proto_slots[0];
        uint32_t need_cap = cc->final_caps[0] > (uint32_t)fsh->prop_size ? cc->final_caps[0]
                                                                         : (uint32_t)fsh->prop_size;
        int bkt = (need_cap <= 2u)    ? 0
                  : (need_cap <= 4u)  ? 1
                  : (need_cap <= 8u)  ? 2
                  : (need_cap <= 16u) ? 3
                                      : 4;
        int32_t nt_off = -((int32_t)argc + 1) * 16;
        x_cmp32_mi(c, X_R13, nt_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_cmp64_mr(c, X_R13, nt_off, X_R10);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_LE, fallback_dcs_lbl);
        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)cc);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, fallback_dcs_lbl);
        x_cmp64_mr(c, X_R11, offsetof(TJitCtorCache, final_epoch), X_RCX);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_mov_rm(c, X_RSI, X_R11, offsetof(TJitCtorCache, final_shapes[0]));
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, fallback_dcs_lbl);
        x_mov_rm(c, X_RAX, X_R11, offsetof(TJitCtorCache, final_nt_shapes[0]));
        x_cmp64_mr(c, X_R10, offsetof(JSObject, shape), X_RAX);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        if (cc->bp_has_field_init_vref) {
            x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, fallback_dcs_lbl);
            x_mov_rm(c, X_RAX, X_RAX, 0);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, fallback_dcs_lbl);
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSVarRef, pvalue));
            x_cmp32_mi(c, X_RAX, 8, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        }
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(TJitCtorCache, final_proto_slots[0]));
        x_cmp32_ri(c, X_RCX, (int32_t)pslot);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_mov_rm(c, X_R9, X_R10, offsetof(JSObject, prop));
        x_cmp32_mi(c, X_R9, (int32_t)(pslot * 16u + 8u), JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_mov_rm(c, X_RAX, X_R11, offsetof(TJitCtorCache, final_protos[0]));
        x_cmp64_mr(c, X_R9, (int32_t)(pslot * 16u), X_RAX);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);

#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(ENABLE_DUMPS) &&    \
    !defined(QJS_DEBUGGER)
        {
            int32_t c2_cpop = tb_new_label(c), c2_pdone = tb_new_label(c);
            JSMallocBlockHeader dh;
            memset(&dh, 0, sizeof(dh));
            dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
            int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                                  (int32_t)offsetof(JSMallocBlockHeader, user_data);
            uint8_t gc_byte_val =
                ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];
            size_t ext_boff = tjit_bf_layout()->obj_ext_off,
                   f32_boff = tjit_bf_layout()->obj_tflags32_off;
            uint8_t ext_bval = tjit_bf_layout()->obj_ext_mask,
                    f32_bmask = tjit_bf_layout()->obj_tflags32_mask;
            x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
            x_cmp64_mi32(c, X_R9, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
            x_jcc(c, X_CC_NE, c2_cpop);
            x_mov_rm(c, X_R11, X_R9, offsetof(JSRuntime, tjit_rt));
            x_test64_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_E, c2_cpop);
            x_mov32_rm(c, X_RCX, X_R11,
                       (int32_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u));
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, c2_cpop);
            x_sub32_ri(c, X_RCX, 1);
            x_mov32_mr(c, X_R11, (int32_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u),
                       X_RCX);
            x_mov_rm_idx(c, X_R8, X_R11, X_RCX, 3,
                         (int32_t)(offsetof(TJitRuntime, obj_pool) + (size_t)bkt * 2048u * 8u));

            x_mov8_mi(c, X_R8, gc_byte_off, gc_byte_val);
            x_mov32_mi32(c, X_R8, TJIT_RC_OFF, 1);
            x_mov8_mi(c, X_R8, (int32_t)ext_boff, ext_bval);
            x_and8_mi(c, X_R8, (int32_t)f32_boff, f32_bmask);
            x_mov16_mi(c, X_R8, offsetof(JSObject, class_id), JS_CLASS_OBJECT);
#ifdef QJS_PROPERTY_IC
            {
                int32_t pw_ok = tb_new_label(c);
                x_test8_mi(c, X_RSI, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
                x_jcc(c, X_CC_E, pw_ok);
                x_and8_mi(c, X_RSI, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
                x_mov_rm(c, X_RCX, X_RSI, offsetof(JSShape, proto));
                x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                tb_bind(c, pw_ok);
            }
#endif
            x_add32_mi(c, X_RSI, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_RSI);
            x_mov_mi32(c, X_R8, offsetof(JSObject, first_weak_ref), 0);
            x_mov_mi32(c, X_R8, offsetof(JSObject, u.opaque), 0);
            if (fsh->prop_count > 0) {
                x_mov_rm(c, X_RAX, X_R8, offsetof(JSObject, prop));
                for (int k = 0; k < fsh->prop_count; k++) {
                    x_mov_mi32(c, X_RAX, k * 16, 0);
                    x_mov_mi32(c, X_RAX, k * 16 + 8, JS_TAG_UNDEFINED);
                }
            }
            x_lea(c, X_RDI, X_R9, offsetof(JSRuntime, gc_obj_list));
            x_mov_rm(c, X_RCX, X_RDI, offsetof(struct list_head, prev));
            x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_RDI);
            x_mov_mr(c, X_R8, offsetof(struct list_head, prev), X_RCX);
            x_mov_mr(c, X_RCX, offsetof(struct list_head, next), X_R8);
            x_mov_mr(c, X_RDI, offsetof(struct list_head, prev), X_R8);
            x_jmp(c, c2_pdone);

            tb_bind(c, c2_cpop);
            x_mov_rr(c, X_RDI, X_R12);
            x_mov_ri32(c, X_RDX, bkt | 16);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_pop_bp_obj);
            x_call_c_reg(c, X_RAX);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, fallback_dcs_lbl);
            x_mov_rr(c, X_R8, X_RAX);
            tb_bind(c, c2_pdone);
        }
#else
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_ri32(c, X_RDX, bkt | 16);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_pop_bp_obj);
        x_call_c_reg(c, X_RAX);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, fallback_dcs_lbl);
        x_mov_rr(c, X_R8, X_RAX);
#endif
        x_mov_mr(c, X_RBP, SCR_BASE + (int32_t)(way->this_slot * 16), X_R8);
        x_mov_mi32(c, X_RBP, SCR_BASE + (int32_t)(way->this_slot * 16) + 8, JS_TAG_OBJECT);
        x_mov_rm(c, X_R10, X_R13, fn_off);
    } else if (way->cb_uses_this && is_method && !cb->is_strict_mode) {
        x_cmp32_mi(c, X_R13, th_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
    }

    /* Transfer arguments & receiver into [RBP - 256 ..), zero rc++ on transferred args! */
    uint32_t copy_n = (argc < (uint32_t)cb->arg_count) ? argc : (uint32_t)cb->arg_count;
    for (uint32_t i = 0; i < copy_n; i++) {
        int32_t a_off = -((int32_t)(argc - i)) * 16;
        x_load_jsval(c, X_RAX, X_RDX, X_R13, a_off);
        x_store_jsval(c, X_RBP, SCR_BASE + (int32_t)(i * 16), X_RAX, X_RDX);
    }
    for (uint32_t i = copy_n; i < (uint32_t)cb->arg_count + (uint32_t)cb->var_count; i++) {
        x_mov_mi32(c, X_RBP, SCR_BASE + (int32_t)(i * 16), 0);
        x_mov_mi32(c, X_RBP, SCR_BASE + (int32_t)(i * 16 + 8), JS_TAG_UNDEFINED);
    }
    for (uint32_t i = copy_n; i < argc; i++) {
        int32_t a_off = -((int32_t)(argc - i)) * 16;
        int32_t ov_done = tb_new_label(c);
        int32_t ov_slow = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, ov_done, -1, 0, 0);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, a_off);
        x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, ov_slow);
        tb_bind(c, ov_done);
        if (i == argc - 1 && !(plan && plan->is_iife_elided))
            x_mov_rm(c, X_R10, X_R13, fn_off);
    }
    if (copy_n < argc && !(plan && plan->is_iife_elided))
        x_mov_rm(c, X_R10, X_R13, fn_off);

    if (plan && plan->is_iife_elided) {
        /* fn_off slot holds JS_UNDEFINED (0 alloc, 0 decref needed!) */
    } else if (is_method == 2) {
        if (cb->closure_var_count > 0) {
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_RBP, SCR_BASE + (int32_t)(way->keep_fn_slot * 16), X_R10);
            x_mov_mi32(c, X_RBP, SCR_BASE + (int32_t)(way->keep_fn_slot * 16) + 8, JS_TAG_OBJECT);
        } else {
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 2);
        }
    } else if (cb->closure_var_count > 0) {
        x_mov_mr(c, X_RBP, SCR_BASE + (int32_t)(way->keep_fn_slot * 16), X_R10);
        x_mov_mi32(c, X_RBP, SCR_BASE + (int32_t)(way->keep_fn_slot * 16) + 8, JS_TAG_OBJECT);
    } else {
        x_mov_rr(c, X_RAX, X_R10);
        x_mov_ri32(c, X_RDX, JS_TAG_OBJECT);
        if (!tc_try_emit_compact_free_rax(ptc, jrt, 1)) {
            int32_t fn_rel_ok = tb_new_label(c);
            int32_t fn_rel_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, fn_rel_ok, -1, 0, 0);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, fn_rel_sl);
            tb_bind(c, fn_rel_ok);
        }
    }

    if (is_method == 1) {
        if (way->cb_uses_this) {
            x_load_jsval(c, X_RAX, X_RDX, X_R13, th_off);
            x_store_jsval(c, X_RBP, SCR_BASE + (int32_t)(way->this_slot * 16), X_RAX, X_RDX);
        } else {
            x_load_jsval(c, X_RAX, X_RDX, X_R13, th_off);
            if (!tc_try_emit_compact_free_rax(ptc, jrt, 1)) {
                int32_t th_rel_ok = tb_new_label(c);
                int32_t th_rel_sl =
                    tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, th_rel_ok, -1, 0, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, th_rel_sl);
                tb_bind(c, th_rel_ok);
            }
        }
    }

    x_mov_mi32(c, X_RBP, -64, (int32_t)way->nslots);
    x_sub64_ri(c, X_R13, (int32_t)((argc + 1u + (is_method ? 1u : 0u)) * 16u));
    x_lea(c, X_R15, X_RBP, SCR_BASE);
    x_lea(c, X_R14, X_RBP, SCR_BASE + (int32_t)(cb->arg_count * 16));

    /* 3. Emit cb's acyclic bytecodes */
    for (uint32_t p = 0; p < clen;) {
        if (lbls[p] >= 0)
            tb_bind(c, lbls[p]);
        int op = cbc[p];
        int sz = tc_opcode_size(op);
        uint32_t np = p + (uint32_t)sz;

        switch (op) {
        case OP_check_ctor:
            /* Elide 12-byte ES6 <class_fields_init> sequence when var_refs[0] == undefined was already guarded! */
            if (is_method == 2 && np + 12u <= clen && cbc[np] == OP_get_var_ref_check &&
                get_u16(cbc + np + 1u) == 0u && cbc[np + 3u] == OP_dup &&
                cbc[np + 4u] == OP_if_false8 && cbc[np + 5u] == 6u && cbc[np + 7u] == OP_swap &&
                cbc[np + 8u] == OP_call_method && get_u16(cbc + np + 9u) == 0u &&
                cbc[np + 11u] == OP_drop && lbls[np + 11u] >= 0) {
                /* Do not skip past external jump target if any other branch targeted inside; bind lbls[np+11] cleanly */
                np += 12u;
                if (lbls[np - 1u] >= 0)
                    tb_bind(c, lbls[np - 1u]);
            }
            break;
        case OP_array_from: {
            uint32_t af_argc = get_u16(cbc + p + 1);
            int32_t af_ok = tb_new_label(c);
            int32_t af_sl = tc_add_slow(ptc, TJIT_SLOW_ARRAY_FROM, call_pos, af_ok, -1, af_argc, 0);
            uint8_t *af_st = (af_argc <= 4u && jrt) ? tjit_ensure_array_from_small_stub(jrt) : NULL;
            if (af_st) {
                if (af_argc == 0u)
                    x_xor32_rr(c, X_RSI, X_RSI);
                else
                    x_mov_ri32(c, X_RSI, (int32_t)af_argc);
                x_call_stub(c, jrt, af_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, af_sl);
            } else {
                x_jmp(c, af_sl);
            }
            tb_bind(c, af_ok);
            break;
        }
        case OP_nop:
        case OP_set_loc_uninitialized:
            /* Note: slots are already JS_UNDEFINED; TDZ cannot trigger in validated simple functions unless uninit read */
            if (op == OP_set_loc_uninitialized) {
                uint32_t idx = get_u16(cbc + p + 1);
                x_mov_mi32(c, X_R14, (int32_t)(idx * 16), 0);
                x_mov_mi32(c, X_R14, (int32_t)(idx * 16 + 8), JS_TAG_UNINITIALIZED);
            }
            break;
        case OP_drop: {
            int32_t d_ok = tb_new_label(c);
            int32_t d_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, d_ok, -1, 0, 0);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, d_sl);
            tb_bind(c, d_ok);
            break;
        }
        case OP_dup:
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_swap:
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
            x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
            x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
            x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
            break;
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
            int32_t iv = (op >= OP_push_minus1 && op <= OP_push_7) ? (op - OP_push_0)
                         : (op == OP_push_i8)                      ? (int8_t)cbc[p + 1]
                         : (op == OP_push_i16)                     ? (int16_t)get_u16(cbc + p + 1)
                                                                   : (int32_t)get_u32(cbc + p + 1);
            if (np < clen && lbls[np] < 0) {
                int bop = cbc[np];
                if (bop == OP_shl || bop == OP_sar || bop == OP_shr || bop == OP_and ||
                    bop == OP_xor || bop == OP_or) {
                    int32_t bwi_ok = tb_new_label(c), bwi_f64 = tb_new_label(c);
                    int32_t bwi_alu = tb_new_label(c), bwi_push_sl = tb_new_label(c);
                    int need_shr0_f64 = (bop == OP_shr && (iv & 31) == 0);
                    int32_t bwi_shr_f64 = need_shr0_f64 ? tb_new_label(c) : -1;
                    int32_t bwi_sl =
                        tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, bwi_ok, -1, (uint32_t)bop, 0);
                    int is_nop_i32 = ((bop == OP_or || bop == OP_xor) && iv == 0) ||
                                     (bop == OP_and && iv == -1) ||
                                     ((bop == OP_shl || bop == OP_sar) && (iv & 31) == 0);
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, bwi_f64);
                    if (is_nop_i32) {
                        x_jmp(c, bwi_ok);
                    } else {
                        x_mov32_rm(c, X_RAX, X_R13, -16);
                    }
                    tb_bind(c, bwi_alu);
                    if (bop == OP_and) {
                        if (iv != -1)
                            x_and32_ri(c, X_RAX, iv);
                    } else if (bop == OP_or) {
                        if (iv != 0)
                            x_or32_ri(c, X_RAX, iv);
                    } else if (bop == OP_xor) {
                        if (iv != 0)
                            x_xor32_ri(c, X_RAX, iv);
                    } else if (bop == OP_shl) {
                        if (iv & 31)
                            x_shl32_ri(c, X_RAX, (uint8_t)(iv & 31));
                    } else if (bop == OP_sar) {
                        if (iv & 31)
                            x_sar32_ri(c, X_RAX, (uint8_t)(iv & 31));
                    } else if (need_shr0_f64) {
                        x_mov32_rr(c, X_RAX, X_RAX);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, bwi_shr_f64);
                    } else {
                        x_shr32_ri(c, X_RAX, (uint8_t)(iv & 31));
                    }
                    x_store_u32_payload_consume(c, X_R13, -16, X_RAX);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_INT);
                    x_jmp(c, bwi_ok);
                    if (need_shr0_f64) {
                        tb_bind(c, bwi_shr_f64);
                        x_cvtsi2sd64(c, 1, X_RAX);
                        x_movq_rx(c, X_RAX, 1);
                        x_mov_mr(c, X_R13, -16, X_RAX);
                        x_mov_mi32(c, X_R13, -8, JS_TAG_FLOAT64);
                        x_jmp(c, bwi_ok);
                    }
                    tb_bind(c, bwi_f64);
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_FLOAT64);
                    x_jcc(c, X_CC_NE, bwi_push_sl);
                    x_mov_rm(c, X_RAX, X_R13, -16);
                    x_movq_xr(c, 1, X_RAX);
                    x_cvttsd2si64(c, X_RAX, 1);
                    x_mov_rr(c, X_R9, X_RAX);
                    x_neg64(c, X_R9);
                    x_jcc(c, X_CC_NO, bwi_alu);
                    tb_bind(c, bwi_push_sl);
                    x_mov_ri32(c, X_RAX, iv);
                    x_mov_mr(c, X_R13, 0, X_RAX);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, bwi_sl);
                    tb_bind(c, bwi_ok);
                    np += 1u;
                    break;
                }
            }
            x_mov_ri32(c, X_RAX, iv);
            x_mov_mr(c, X_R13, 0, X_RAX);
            x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
            x_add64_ri(c, X_R13, 16);
            break;
        }
        case OP_push_bigint_i32: {
            int32_t biv = (int32_t)get_u32(cbc + p + 1);
            x_mov_mi32(c, X_R13, 0, biv);
            x_mov_mi32(c, X_R13, 8, JS_TAG_SHORT_BIG_INT);
            x_add64_ri(c, X_R13, 16);
            break;
        }
        case OP_push_false:
        case OP_push_true:
            x_mov_mi32(c, X_R13, 0, op == OP_push_true ? 1 : 0);
            x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_null:
        case OP_undefined:
            x_mov_mi32(c, X_R13, 0, 0);
            x_mov_mi32(c, X_R13, 8, op == OP_null ? JS_TAG_NULL : JS_TAG_UNDEFINED);
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_push_empty_string: {
            JSValue es = js_empty_string(ctx->rt);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)JS_VALUE_GET_PTR(es));
            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_R13, 0, X_RAX);
            x_mov_mi32(c, X_R13, 8, JS_TAG_STRING);
            x_add64_ri(c, X_R13, 16);
            JS_FreeValue(ctx, es);
            break;
        }
        case OP_push_atom_value: {
            uint32_t atom = get_u32(cbc + p + 1);
            if (np < clen && lbls[np] < 0 && cbc[np] == OP_get_array_el &&
                tc_atom_can_lower_bracket_to_field(ctx, atom)) {
                TJitBracketICSite *bric = tjit_alloc_bric_site(jrt, atom);
                uint8_t *bg_stub = bric ? tjit_ensure_bric_get_stub(jrt) : NULL;
                if (bric && bg_stub) {
                    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
                    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
                    int32_t bg_ok = tb_new_label(c), bg_call = tb_new_label(c),
                            bg_fin = tb_new_label(c);
                    int32_t bg_miss = tb_new_label(c);
                    int32_t bg_sl = tc_add_slow(ptc, TJIT_SLOW_GET_EL, call_pos, bg_ok, -1, 0, 0);
                    int32_t bg_fr = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, bg_ok, -1, 0, 0);
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, bg_miss);
                    x_mov_rm(c, X_R8, X_R13, -16);
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)bric);
                    x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
                    x_jcc(c, X_CC_NE, bg_call);
                    x_movzx16_rm(c, X_RSI, X_R11, offsetof(TJitBracketICSite, own_slot));
                    x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
                    x_jcc(c, X_CC_AE, bg_call);
                    x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
                    x_shl64_ri(c, X_RCX, 2);
                    x_add64_rr(c, X_RCX, X_R10);
                    x_mov_rm_idx(c, X_RCX, X_RCX, X_RSI, 3,
                                 (int32_t)offsetof(JSShape, hash_table) + 4);
                    x_mov_rr(c, X_RAX, X_RCX);
                    x_shr64_ri(c, X_RAX, 32);
                    x_cmp32_ri(c, X_RAX, (int32_t)atom);
                    x_jcc(c, X_CC_NE, bg_call);
                    x_test32_ri(c, X_RCX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
                    x_jcc(c, X_CC_NE, bg_miss);
                    x_shl64_ri(c, X_RSI, 4);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                    x_add64_rr(c, X_R9, X_RSI);
                    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_jmp(c, bg_fin);

                    tb_bind(c, bg_call);
                    x_mov_ri32(c, X_RCX, (int32_t)atom);
                    x_call_stub(c, jrt, bg_stub);
                    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                    x_jcc(c, X_CC_E, bg_miss);
                    tc_sc_emit_reload_live_xmm(c, ptc);

                    tb_bind(c, bg_fin);
                    x_load_jsval(c, X_RCX, X_R9, X_R13, -16);
                    x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
                    x_mov_rr(c, X_RAX, X_RCX);
                    x_mov32_rr(c, X_RDX, X_R9);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, bg_fr);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jmp(c, bg_ok);

                    tb_bind(c, bg_miss);
                    (void)tc_emit_stack_common_op(ptc, ctx, jrt, OP_push_atom_value, atom,
                                                  call_pos);
                    x_jmp(c, bg_sl);
                    tb_bind(c, bg_ok);
                    np += 1u;
                    break;
                }
            }
            (void)tc_emit_stack_common_op(ptc, ctx, jrt, OP_push_atom_value, atom, call_pos);
            break;
        }
        case OP_nip: {
            int32_t np_ok = tb_new_label(c);
            int32_t np_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, np_ok, -1, 0, 0);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
            x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
            x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
            x_sub64_ri(c, X_R13, 16);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, np_sl);
            tb_bind(c, np_ok);
            break;
        }
        case OP_insert2:
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_store_jsval(c, X_R13, -16, X_RCX, X_R8);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_perm3:
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -48);
            x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
            x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
            x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
            break;
        case OP_push_const8:
        case OP_push_const: {
            uint32_t cidx = (op == OP_push_const8) ? cbc[p + 1] : get_u32(cbc + p + 1);
            JSValue cv = cb->cpool[cidx];
            int ctag = JS_VALUE_GET_TAG(cv);
            if (ctag == JS_TAG_INT || ctag == JS_TAG_BOOL || ctag == JS_TAG_NULL ||
                ctag == JS_TAG_UNDEFINED || ctag == JS_TAG_SHORT_BIG_INT) {
                x_mov_mi32(c, X_R13, 0, JS_VALUE_GET_INT(cv));
                x_mov_mi32(c, X_R13, 8, ctag);
            } else if (ctag == JS_TAG_FLOAT64) {
                uint64_t fbits = 0;
                double dv = JS_VALUE_GET_FLOAT64(cv);
                memcpy(&fbits, &dv, 8);
                x_mov_ri64(c, X_RAX, fbits);
                x_mov_mr(c, X_R13, 0, X_RAX);
                x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
            } else {
                void *sptr = JS_VALUE_GET_PTR(cv);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)sptr);
                x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_mov_mr(c, X_R13, 0, X_RAX);
                x_mov_mi32(c, X_R13, 8, ctag);
            }
            x_add64_ri(c, X_R13, 16);
            break;
        }
        case OP_push_this:
            if (is_method) {
                x_load_jsval(c, X_RAX, X_RDX, X_RBP, SCR_BASE + (int32_t)(way->this_slot * 16));
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            } else {
                x_mov_mi32(c, X_R13, 0, 0);
                x_mov_mi32(c, X_R13, 8, JS_TAG_UNDEFINED);
            }
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_get_arg0:
        case OP_get_arg1:
        case OP_get_arg2:
        case OP_get_arg3:
        case OP_get_arg: {
            uint32_t idx = (op == OP_get_arg) ? get_u16(cbc + p + 1) : (uint32_t)(op - OP_get_arg0);
            /* General dead-shadow-local store elision (e.g. ES6 default-param prologue `get_arg K; put_loc L`
             * where shadow local `L` is never read or written later in the acyclic body): elide both ops
             * so `arg[K]` keeps ref_count == 1 for downstream zero-alloc in-place reuse! */
            if (np < clen && lbls[np] < 0) {
                int nop2 = cbc[np];
                if ((nop2 >= OP_put_loc0 && nop2 <= OP_put_loc3) || nop2 == OP_put_loc8 ||
                    nop2 == OP_put_loc) {
                    uint32_t lidx = (nop2 >= OP_put_loc0 && nop2 <= OP_put_loc3)
                                        ? (uint32_t)(nop2 - OP_put_loc0)
                                    : (nop2 == OP_put_loc8) ? cbc[np + 1]
                                                            : get_u16(cbc + np + 1);
                    uint32_t np2 = np + (uint32_t)tc_opcode_size(nop2);
                    if (!tc_slot_referenced_after(cbc, clen, np2, 0, lidx)) {
                        np = np2;
                        break;
                    }
                }
            }
            int can_move = (np < clen && cbc[np] == OP_return) ||
                           !tc_slot_referenced_after(cbc, clen, np, 1, idx);
            x_load_jsval(c, X_RAX, X_RDX, X_R15, (int32_t)(idx * 16));
            if (can_move) {
                x_mov_mi32(c, X_R15, (int32_t)(idx * 16), 0);
                x_mov_mi32(c, X_R15, (int32_t)(idx * 16 + 8), JS_TAG_UNDEFINED);
            } else {
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            }
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        }
        case OP_get_loc0:
        case OP_get_loc1:
        case OP_get_loc2:
        case OP_get_loc3:
        case OP_get_loc8:
        case OP_get_loc:
        case OP_get_loc_check: {
            uint32_t idx = (op >= OP_get_loc0 && op <= OP_get_loc3) ? (uint32_t)(op - OP_get_loc0)
                           : (op == OP_get_loc8)                    ? cbc[p + 1]
                                                                    : get_u16(cbc + p + 1);
            if (op == OP_get_loc_check) {
                int32_t glc_ok = tb_new_label(c);
                int32_t glc_sl =
                    tc_add_slow(ptc, TJIT_SLOW_INLINE_TDZ, call_pos, glc_ok, -1, idx, 0);
                x_cmp32_mi(c, X_R14, (int32_t)(idx * 16 + 8), JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_E, glc_sl);
                tb_bind(c, glc_ok);
            }
            /* Acyclic body + TDZ already checked above: safe to move on last use! */
            int can_move = (np < clen && cbc[np] == OP_return) ||
                           !tc_slot_referenced_after(cbc, clen, np, 0, idx);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
            if (can_move) {
                x_mov_mi32(c, X_R14, (int32_t)(idx * 16), 0);
                x_mov_mi32(c, X_R14, (int32_t)(idx * 16 + 8), JS_TAG_UNDEFINED);
            } else {
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            }
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        }
        case OP_get_loc0_loc1: {
            int m0 = !tc_slot_referenced_after(cbc, clen, np, 0, 0);
            int m1 = !tc_slot_referenced_after(cbc, clen, np, 0, 1);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, 0);
            if (m0) {
                x_mov_mi32(c, X_R14, 0, 0);
                x_mov_mi32(c, X_R14, 8, JS_TAG_UNDEFINED);
            } else {
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            }
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, 16);
            if (m1) {
                x_mov_mi32(c, X_R14, 16, 0);
                x_mov_mi32(c, X_R14, 24, JS_TAG_UNDEFINED);
            } else {
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            }
            x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 32);
            break;
        }
        case OP_put_arg0:
        case OP_put_arg1:
        case OP_put_arg2:
        case OP_put_arg3:
        case OP_put_arg:
        case OP_set_arg0:
        case OP_set_arg1:
        case OP_set_arg2:
        case OP_set_arg3:
        case OP_set_arg: {
            int is_set = (op >= OP_set_arg0 && op <= OP_set_arg3) || op == OP_set_arg;
            uint32_t idx = (op == OP_put_arg || op == OP_set_arg)
                               ? get_u16(cbc + p + 1)
                               : (uint32_t)(op - (is_set ? OP_set_arg0 : OP_put_arg0));
            int32_t pa_ok = tb_new_label(c);
            int32_t pa_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, pa_ok, -1, 0, 0);
            x_load_jsval(c, X_RCX, X_R8, X_R15, (int32_t)(idx * 16));
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            if (is_set)
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            else
                x_sub64_ri(c, X_R13, 16);
            x_store_jsval(c, X_R15, (int32_t)(idx * 16), X_RAX, X_RDX);
            x_mov_rr(c, X_RAX, X_RCX);
            x_mov32_rr(c, X_RDX, X_R8);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, pa_sl);
            tb_bind(c, pa_ok);
            break;
        }
        case OP_put_loc0:
        case OP_put_loc1:
        case OP_put_loc2:
        case OP_put_loc3:
        case OP_put_loc8:
        case OP_put_loc:
        case OP_put_loc_check:
        case OP_put_loc_check_init:
        case OP_set_loc0:
        case OP_set_loc1:
        case OP_set_loc2:
        case OP_set_loc3:
        case OP_set_loc8:
        case OP_set_loc: {
            int is_set =
                (op >= OP_set_loc0 && op <= OP_set_loc3) || op == OP_set_loc8 || op == OP_set_loc;
            uint32_t idx = (op >= OP_put_loc0 && op <= OP_put_loc3)   ? (uint32_t)(op - OP_put_loc0)
                           : (op >= OP_set_loc0 && op <= OP_set_loc3) ? (uint32_t)(op - OP_set_loc0)
                           : (op == OP_put_loc8 || op == OP_set_loc8) ? cbc[p + 1]
                                                                      : get_u16(cbc + p + 1);
            if (op == OP_put_loc_check) {
                int32_t plc_ok = tb_new_label(c);
                int32_t plc_sl =
                    tc_add_slow(ptc, TJIT_SLOW_INLINE_TDZ, call_pos, plc_ok, -1, idx, 0);
                x_cmp32_mi(c, X_R14, (int32_t)(idx * 16 + 8), JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_E, plc_sl);
                tb_bind(c, plc_ok);
            }
            if (!is_set && !tc_slot_referenced_after(cbc, clen, np, 0, idx)) {
                int32_t dl_ok = tb_new_label(c);
                int32_t dl_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, dl_ok, -1, 0, 0);
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, dl_sl);
                tb_bind(c, dl_ok);
                break;
            }
            int32_t pl_ok = tb_new_label(c);
            int32_t pl_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, pl_ok, -1, 0, 0);
            x_load_jsval(c, X_RCX, X_R8, X_R14, (int32_t)(idx * 16));
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            if (is_set)
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            else
                x_sub64_ri(c, X_R13, 16);
            x_store_jsval(c, X_R14, (int32_t)(idx * 16), X_RAX, X_RDX);
            x_mov_rr(c, X_RAX, X_RCX);
            x_mov32_rr(c, X_RDX, X_R8);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, pl_sl);
            tb_bind(c, pl_ok);
            break;
        }
        case OP_get_var_ref0:
        case OP_get_var_ref1:
        case OP_get_var_ref2:
        case OP_get_var_ref3:
        case OP_get_var_ref:
        case OP_get_var_ref_check: {
            uint32_t vidx = (op >= OP_get_var_ref0 && op <= OP_get_var_ref3)
                                ? (uint32_t)(op - OP_get_var_ref0)
                                : get_u16(cbc + p + 1);
            if (plan && plan->is_iife_elided) {
                uint32_t pvidx = (uint32_t)cb->closure_var[vidx].var_idx;
                x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
                x_mov_rm(c, X_R9, X_R9, (int32_t)(pvidx * sizeof(JSVarRef *)));
            } else {
                x_mov_rm(c, X_R9, X_RBP, SCR_BASE + (int32_t)(way->keep_fn_slot * 16));
                x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, u.func.var_refs));
                x_mov_rm(c, X_R9, X_R9, (int32_t)(vidx * sizeof(JSVarRef *)));
            }
            x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            if (op == OP_get_var_ref_check) {
                int32_t vrc_ok = tb_new_label(c);
                int32_t vrc_sl =
                    tc_add_slow(ptc, TJIT_SLOW_INLINE_TDZ, call_pos, vrc_ok, -1, vidx, 1);
                x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_E, vrc_sl);
                tb_bind(c, vrc_ok);
            }
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        }
        case OP_add_loc: {
            uint32_t idx = cbc[p + 1];
            int32_t al_ok = tb_new_label(c), al_sl_in = tb_new_label(c),
                    al_sl_res = tb_new_label(c);
            int32_t al_bin =
                tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, al_sl_res, -1, (uint32_t)OP_add, 0);
            int32_t al_fr = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, al_ok, -1, 0, 0);
            x_cmp32_mi(c, X_R14, (int32_t)(idx * 16 + 8), JS_TAG_INT);
            x_jcc(c, X_CC_NE, al_sl_in);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, al_sl_in);
            x_mov32_rm(c, X_RAX, X_R14, (int32_t)(idx * 16));
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_add32_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_O, al_sl_in);
            x_mov32_mr(c, X_R14, (int32_t)(idx * 16), X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, al_ok);

            tb_bind(c, al_sl_in);
            /* Stack has [rhs] at [R13-16]; OP_add expects [lhs, rhs]! */
            x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
            x_store_jsval(c, X_R13, 0, X_RCX, X_R8);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, al_bin);
            tb_bind(c, al_sl_res);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
            x_store_jsval(c, X_R14, (int32_t)(idx * 16), X_RCX, X_R8);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, al_fr);
            tb_bind(c, al_ok);
            break;
        }
        case OP_call_constructor: {
            uint32_t c_argc = get_u16(cbc + p + 1);
            int32_t cc_done = tb_new_label(c), cc_stub_lbl = tb_new_label(c);
            (void)inl_ctor_idx;
            TJitCtorCache *callee_cc = NULL;
            if (cb->tjit_code && cb->tjit_code->ctor_ic_cnt > 0 && jrt && jrt->ctor_pool) {
                TJitCtorCache *cpool = (TJitCtorCache *)jrt->ctor_pool;
                for (uint32_t ck = 0; ck < cb->tjit_code->ctor_ic_cnt; ck++) {
                    if (cpool[cb->tjit_code->ctor_ic_base + ck].pc_off == p) {
                        callee_cc = &cpool[cb->tjit_code->ctor_ic_base + ck];
                        break;
                    }
                }
            }
            if (!callee_cc && jrt && jrt->ctor_pool_next < 32768u) {
                if (!jrt->ctor_pool)
                    jrt->ctor_pool = calloc(32768, sizeof(TJitCtorCache));
                if (jrt->ctor_pool) {
                    callee_cc = &((TJitCtorCache *)jrt->ctor_pool)[jrt->ctor_pool_next++];
                    callee_cc->pc_off = p;
                }
            }
            tc_try_preseed_ctor_cache(ctx, cbc, p, c_argc, way->cb_vrefs,
                                      way->cb_vrefs ? (uint32_t)cb->closure_var_count : 0u,
                                      callee_cc);
            (void)tc_try_emit_inline_bp_ctor(ptc, ctx, callee_cc, c_argc, cc_done, cc_stub_lbl);
            tb_bind(c, cc_stub_lbl);
            uint8_t *ctor_st = jrt ? tjit_ensure_direct_ctor_stub(jrt) : NULL;
            int32_t cc_sl = tc_add_slow(ptc, TJIT_SLOW_CALL_CTOR, call_pos, cc_done, -1, c_argc, 0);
            ptc->stubs[ptc->stub_cnt - 1].ptr_arg = callee_cc;
            if (ctor_st) {
                x_mov_ri32(c, X_RSI, (int32_t)c_argc);
                x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)callee_cc);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(caller_b->byte_code_buf + call_pos));
                x_call_stub(c, jrt, ctor_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, cc_done);
                x_jcc(c, X_CC_S, cc_sl);
                x_jmp(c, ptc->exit_exception_lbl);
            } else {
                x_jmp(c, cc_sl);
            }
            tb_bind(c, cc_done);
            break;
        }
        case OP_inc_loc:
        case OP_dec_loc: {
            uint32_t idx = cbc[p + 1];
            int32_t il_ok = tb_new_label(c), il_do = tb_new_label(c), il_sl_in = tb_new_label(c),
                    il_sl_res = tb_new_label(c);
            int32_t il_sl_fr = tb_new_label(c);
            int32_t il_bin = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, il_sl_res, -1,
                                         (uint32_t)(op == OP_inc_loc ? OP_inc : OP_dec), 0);
            int32_t il_fr = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, il_ok, -1, 0, 0);
            x_mov32_rm(c, X_RDX, X_R14, (int32_t)(idx * 16 + 8));
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_E, il_do);
            x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
            x_jcc(c, X_CC_NE, il_sl_in);
            tb_bind(c, il_do);
            x_mov32_rm(c, X_RAX, X_R14, (int32_t)(idx * 16));
            if (op == OP_inc_loc)
                x_add32_ri(c, X_RAX, 1);
            else
                x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_O, il_sl_in);
            x_mov32_mr(c, X_R14, (int32_t)(idx * 16), X_RAX);
            x_jmp(c, il_ok);
            tb_bind(c, il_sl_in);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, il_bin);
            tb_bind(c, il_sl_res);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
            x_store_jsval(c, X_R14, (int32_t)(idx * 16), X_RCX, X_R8);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, il_fr);
            (void)il_sl_fr;
            tb_bind(c, il_ok);
            break;
        }
        case OP_get_var:
        case OP_get_var_undef: {
            uint32_t gv_atom = get_u32(cbc + p + 1);
            int32_t gv_ok = tb_new_label(c);
            int32_t gv_sl = tc_add_slow(ptc, TJIT_SLOW_GET_VAR, call_pos, gv_ok, -1, gv_atom,
                                        (uint32_t)(op == OP_get_var_undef));
#ifdef QJS_PROPERTY_IC
            if (ctx == cb->realm) {
                if (!jrt->gcell_pool)
                    jrt->gcell_pool = calloc(32768, sizeof(TJitGlobalCell));
                if (jrt->gcell_pool && jrt->gcell_pool_next < 32768 && ptc->stub_cnt > 0) {
                    TJitGlobalCell *gc =
                        &((TJitGlobalCell *)jrt->gcell_pool)[jrt->gcell_pool_next++];
                    ptc->stubs[ptc->stub_cnt - 1].ptr_arg = gc;
                    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)gc);
                    x_mov_ri64(c, X_R10, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                    x_mov_rm(c, X_R10, X_R10, 0);
                    x_test64_rr(c, X_R10, X_R10);
                    x_jcc(c, X_CC_E, gv_sl);
                    x_cmp64_mr(c, X_R11, offsetof(TJitGlobalCell, epoch), X_R10);
                    x_jcc(c, X_CC_NE, gv_sl);
                    x_mov_rm(c, X_R9, X_R11, offsetof(TJitGlobalCell, slot));
                    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                    x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                    x_jcc(c, X_CC_E, gv_sl);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    tb_bind(c, gv_ok);
                    break;
                }
            }
#endif
            x_jmp(c, gv_sl);
            tb_bind(c, gv_ok);
            break;
        }
        case OP_post_inc:
        case OP_post_dec: {
            int32_t pi_ok = tb_new_label(c), pi_do = tb_new_label(c);
            int32_t pi_sl =
                tc_add_slow(ptc, TJIT_SLOW_POST_INC_DEC, call_pos, pi_ok, -1, (uint32_t)op, 0);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_E, pi_do);
            x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
            x_jcc(c, X_CC_NE, pi_sl);
            tb_bind(c, pi_do);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            if (op == OP_post_inc)
                x_add32_ri(c, X_RAX, 1);
            else
                x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_O, pi_sl);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            tb_bind(c, pi_ok);
            break;
        }
        case OP_put_array_el: {
            int32_t pe_ok = tb_new_label(c);
            int32_t pe_sl = tc_add_slow(ptc, TJIT_SLOW_PUT_EL, call_pos, pe_ok, -1, 0, 0);
            uint8_t *pe_tail = jrt ? tjit_ensure_put_el_tail_stub(jrt) : NULL;
            int32_t pe_tl = pe_tail ? tb_new_label(c) : pe_sl;
            x_cmp32_mi(c, X_R13, -40, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, pe_sl);
            x_mov_rm(c, X_R8, X_R13, -48);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, pe_sl);
            x_cmp32_mi(c, X_R13, -24, JS_TAG_INT);
            x_jcc(c, X_CC_NE, pe_tl);
            x_mov32_rm(c, X_RCX, X_R13, -32);
            x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
            x_cmp32_rr(c, X_RCX, X_R10);
            x_jcc(c, X_CC_AE, pe_tl);
            x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_NE, pe_tl);
            {
                size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
                uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
                x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
                x_jcc(c, X_CC_E, pe_tl);
            }
            x_shl64_ri(c, X_RCX, 4);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
            x_add64_rr(c, X_R9, X_RCX);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            {
                int32_t el_ok = tb_new_label(c);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, el_ok);
                x_cmp64_rr(c, X_RAX, X_R8);
                x_jcc(c, X_CC_E, pe_sl);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, pe_sl);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                tb_bind(c, el_ok);
            }
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 48);
            if (pe_tail) {
                x_jmp(c, pe_ok);
                tb_bind(c, pe_tl);
                x_call_stub(c, jrt, pe_tail);
                tc_sc_emit_reload_live_xmm(c, ptc);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, pe_sl);
            }
            tb_bind(c, pe_ok);
            break;
        }
        case OP_inc:
        case OP_dec: {
            int32_t id_ok = tb_new_label(c), id_do = tb_new_label(c);
            int32_t id_sl = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, id_ok, -1, (uint32_t)op, 0);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_E, id_do);
            x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
            x_jcc(c, X_CC_NE, id_sl);
            tb_bind(c, id_do);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            if (op == OP_inc)
                x_add32_ri(c, X_RAX, 1);
            else
                x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_O, id_sl);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            tb_bind(c, id_ok);
            break;
        }
        case OP_get_field2: {
            uint32_t gf2_atom = get_u32(cbc + p + 1);
            int32_t gf2_ok = tb_new_label(c);
            int32_t gf2_sl = tc_add_slow(ptc, TJIT_SLOW_INLINE_GET_FIELD2, call_pos, gf2_ok, -1,
                                         (packed_site_way | (p & 0xffu)), call_sz);
            TJitStrProtoInfo sp_f2;
            tc_classify_str_proto(ctx, gf2_atom, &sp_f2);
#ifdef QJS_PROPERTY_IC
            JSPropertyICSite *isite2 = tc_compile_ic_site(ctx, cb, cbc + p);
            uint8_t *pm_st2 = tjit_ensure_ic_poly_mega_get_stub(jrt);
            int32_t gf2_try_str = (sp_f2.mode == 1) ? tb_new_label(c) : gf2_sl;
            int32_t gf2_fin = tb_new_label(c);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, gf2_try_str);
            x_mov_rm(c, X_R8, X_R13, -16);
            if (isite2 && ((uintptr_t)isite2 & 1u) == 0 && pm_st2) {
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                tc_emit_pic_get_fast(c, ptc, ctx, jrt, isite2, gf2_atom,
                                     caller_b->byte_code_buf + call_pos + call_sz, 1, gf2_fin,
                                     gf2_sl, ptc->exit_exception_lbl, pm_st2);
                tb_bind(c, gf2_fin);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, gf2_ok);
            } else {
                x_jmp(c, gf2_sl);
            }
            if (sp_f2.mode == 1) {
                tb_bind(c, gf2_try_str);
                x_cmp32_mi(c, X_R13, -8, JS_TAG_STRING);
                x_jcc(c, X_CC_NE, gf2_sl);
                tc_emit_str_proto_guard_load(c, &sp_f2, gf2_atom, gf2_sl);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, gf2_ok);
            }
#else
            if (sp_f2.mode == 1) {
                x_cmp32_mi(c, X_R13, -8, JS_TAG_STRING);
                x_jcc(c, X_CC_NE, gf2_sl);
                tc_emit_str_proto_guard_load(c, &sp_f2, gf2_atom, gf2_sl);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, gf2_ok);
            } else {
                x_jmp(c, gf2_sl);
            }
#endif
            tb_bind(c, gf2_ok);
            break;
        }
        case OP_call0:
        case OP_call1:
        case OP_call2:
        case OP_call3:
        case OP_call:
        case OP_call_method: {
            if (op == OP_call_method && p + 4u == clen && cbc[clen - 1u] == OP_return &&
                tc_is_single_fwd_method_callee(cbc, clen))
                goto emit_inl_tail_call_m;
            int cm_is_m = (op == OP_call_method);
            uint32_t cm_argc =
                (op == OP_call || cm_is_m) ? get_u16(cbc + p + 1) : (uint32_t)(op - OP_call0);
            int32_t cm_ok = tb_new_label(c), cm_dcs = tb_new_label(c);
            if (cm_is_m && cm_argc == 2u) {
                /* G8-1: Inline Math.min(a, b) / Math.max(a, b) inside inlined callees (e.g. `clamp`!) */
                int32_t mm_a_f = tb_new_label(c), mm_a_ok = tb_new_label(c);
                int32_t mm_b_f = tb_new_label(c), mm_b_ok = tb_new_label(c);
                int32_t mm_max = tb_new_label(c), mm_p1 = tb_new_label(c), mm_w = tb_new_label(c);
                x_cmp32_mi(c, X_R13, -40, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, cm_dcs);
                x_cmp32_mi(c, X_R13, -56, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, cm_dcs);
                x_mov_rm(c, X_R9, X_R13, -48); /* fn_obj */
                x_movzx16_rm(c, X_RAX, X_R9, offsetof(JSObject, class_id));
                x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
                x_jcc(c, X_CC_NE, cm_dcs);
                x_mov_rm(c, X_RAX, X_R9, offsetof(JSObject, u.cfunc.c_function));
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)js_math_min_max);
                x_cmp64_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_NE, cm_dcs);
                x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, cm_dcs);
                x_mov_rm(c, X_R8, X_R13, -64); /* receiver (Math) */
                x_cmp64_rr(c, X_R8, X_R9);
                x_jcc(c, X_CC_E, cm_dcs);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, cm_dcs);

                x_mov32_rm(c, X_RAX, X_R13, -24);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, mm_a_f);
                x_mov32_rm(c, X_RAX, X_R13, -32);
                x_cvtsi2sd(c, 0, X_RAX);
                x_jmp(c, mm_a_ok);
                tb_bind(c, mm_a_f);
                x_cmp32_ri(c, X_RAX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, cm_dcs);
                x_movsd_rm(c, 0, X_R13, -32);
                tb_bind(c, mm_a_ok);

                x_mov32_rm(c, X_RAX, X_R13, -8);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, mm_b_f);
                x_mov32_rm(c, X_RAX, X_R13, -16);
                x_cvtsi2sd(c, 1, X_RAX);
                x_jmp(c, mm_b_ok);
                tb_bind(c, mm_b_f);
                x_cmp32_ri(c, X_RAX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, cm_dcs);
                x_movsd_rm(c, 1, X_R13, -16);
                tb_bind(c, mm_b_ok);

                x_ucomisd(c, 0, 1);
                x_jcc(c, TJIT_CC_FP_NAN, cm_dcs);
                x_jcc(c, X_CC_E, cm_dcs);
                x_movsx16_rm(c, X_RCX, X_R9, offsetof(JSObject, u.cfunc.magic));
                x_test32_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_NE, mm_max);
                x_ucomisd(c, 0, 1);
                x_jcc(c, X_CC_A, mm_p1);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
                x_jmp(c, mm_w);
                tb_bind(c, mm_max);
                x_ucomisd(c, 0, 1);
                x_jcc(c, X_CC_B, mm_p1);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
                x_jmp(c, mm_w);
                tb_bind(c, mm_p1);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
                tb_bind(c, mm_w);
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
                x_store_jsval(c, X_R13, -64, X_RAX, X_RDX);
                x_sub64_ri(c, X_R13, 48);
                x_jmp(c, cm_ok);
            }
            if (cm_is_m && cm_argc == 1u) {
                uint8_t *cca_st = jrt ? jrt->cca_fast_stub : NULL;
                void *cca_fn = jrt ? jrt->cca_fn_obj : NULL;
                if (cca_st && cca_fn) {
                    int32_t cm_use_stub = tb_new_label(c), cm_have_res = tb_new_label(c);
                    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, cm_dcs);
                    x_mov_rm(c, X_R9, X_R13, -32);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)cca_fn);
                    x_cmp64_rr(c, X_R9, X_RAX);
                    x_jcc(c, X_CC_NE, cm_dcs);
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, cm_dcs);
                    x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, cm_dcs);
                    x_cmp32_mi(c, X_R13, -40, JS_TAG_STRING);
                    x_jcc(c, X_CC_NE, cm_dcs);
                    x_mov_rm(c, X_R8, X_R13, -48);
                    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, cm_dcs);
                    x_mov32_rm(c, X_RCX, X_R13, -16);
                    x_mov32_rm(c, X_RAX, X_R8, 0);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_S, cm_use_stub);
                    x_cmp32_rr(c, X_RCX, X_RAX);
                    x_jcc(c, X_CC_AE, cm_use_stub);
                    x_mov32_rm(c, X_RDX, X_R8, 4);
                    x_test32_ri(c, X_RDX, 0x30000000u);
                    x_jcc(c, X_CC_NE, cm_use_stub);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    x_movzx8_rm_idx(c, X_RAX, X_R8, X_RCX, 0, (int32_t)sizeof(JSString));
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, cm_have_res);

                    tb_bind(c, cm_use_stub);
                    x_call_stub(c, jrt, cca_st);
                    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                    x_jcc(c, X_CC_E, cm_dcs);
                    x_mov_rm(c, X_R8, X_R13, -48);
                    x_mov_rm(c, X_R9, X_R13, -32);

                    tb_bind(c, cm_have_res);
                    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
                    x_store_jsval(c, X_R13, -48, X_RAX, X_RDX);
                    x_sub64_ri(c, X_R13, 32);
                    x_jmp(c, cm_ok);
                }
            }
            tb_bind(c, cm_dcs);
            {
#ifndef QJS_DEBUGGER
                /* AL2a + AE4c: Inline 1-arg pure predicate JS leaves (`isObjectLike`, `isUppercaseLetter`,
                 * `isLowercaseLetter`, `isDigit`) & direct monomorphic C-builtin dispatch inside inlined Tier-2 callees! */
                const TJitCFuncDispSlot *inl_cslot = NULL;
                uint64_t inl_raw_cf = 0;
                if (cm_argc <= 8u && jrt && jrt->call_ic_pool && cb->tjit_code &&
                    cb->tjit_code->call_ic_cnt > 0) {
                    const TJitCallICSite *cpool = (const TJitCallICSite *)jrt->call_ic_pool;
                    for (uint32_t ci = 0; ci < cb->tjit_code->call_ic_cnt; ci++) {
                        const TJitCallICSite *cs = &cpool[cb->tjit_code->call_ic_base + ci];
                        if (cs->pc_off == p) {
                            if (!cs->megamorphic && cs->count == 1u &&
                                cs->epoch == jrt->bc_free_epoch &&
                                tjit_cic_target_is_cfunc(cs->targets[0])) {
                                inl_raw_cf = tjit_cic_target_cfunc(cs->targets[0]);
                                inl_cslot = tjit_lookup_dcs_cfunc_slot(jrt, inl_raw_cf);
                            }
                            break;
                        }
                    }
                }
                int32_t cm_dcs_fb = tb_new_label(c);
                if (inl_cslot && inl_cslot->target) {
                    if (cm_argc == 0u)
                        x_mov_rr(c, X_R9, X_R13);
                    else
                        x_lea(c, X_R9, X_R13, -(int32_t)(cm_argc * 16u));
                    x_cmp32_mi(c, X_R9, -8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, cm_dcs_fb);
                    x_mov_rm(c, X_R10, X_R9, -16);
                    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
                    x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
                    x_jcc(c, X_CC_NE, cm_dcs_fb);
                    x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.realm), X_R12);
                    x_jcc(c, X_CC_NE, cm_dcs_fb);
                    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, cm_dcs_fb);
                    x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
                    x_mov_ri64(c, X_RAX, inl_raw_cf);
                    x_cmp64_rr(c, X_R11, X_RAX);
                    x_jcc(c, X_CC_NE, cm_dcs_fb);
                    if (inl_cslot->target == jrt->dcs_cf_direct_c && inl_cslot->c_handler != NULL) {
                        x_mov_ri64(c, X_RCX,
                                   (uint64_t)(uintptr_t)(caller_b->byte_code_buf + call_pos));
                        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
                        x_mov_rr(c, X_RDI, X_RBX);
                        x_mov_rr(c, X_RSI, X_R9);
                        if (cm_argc == 0u)
                            x_xor32_rr(c, X_RDX, X_RDX);
                        else
                            x_mov_ri32(c, X_RDX, (int32_t)cm_argc);
                        if (cm_is_m == 0)
                            x_xor32_rr(c, X_RCX, X_RCX);
                        else
                            x_mov_ri32(c, X_RCX, cm_is_m);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)inl_cslot->c_handler);
                        x_call_c_reg(c, X_RAX);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, cm_dcs_fb);
                        x_jcc(c, X_CC_G, ptc->exit_exception_lbl);
                        if (cm_is_m != 0)
                            x_sub64_ri(c, X_R13, (int32_t)(cm_argc * 16u + 16u));
                        else if (cm_argc != 0u)
                            x_sub64_ri(c, X_R13, (int32_t)(cm_argc * 16u));
                        x_jmp(c, cm_ok);
                    } else {
                        if (cm_argc == 0u)
                            x_xor32_rr(c, X_RSI, X_RSI);
                        else
                            x_mov_ri32(c, X_RSI, (int32_t)cm_argc);
                        if (cm_is_m == 0)
                            x_xor32_rr(c, X_RDX, X_RDX);
                        else
                            x_mov_ri32(c, X_RDX, cm_is_m);
                        x_mov_ri64(c, X_RCX,
                                   (uint64_t)(uintptr_t)(caller_b->byte_code_buf + call_pos));
                        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)inl_cslot->c_handler);
                        x_call_stub(c, jrt, inl_cslot->target);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
                        x_jmp(c, cm_ok);
                    }
                }
                tb_bind(c, cm_dcs_fb);
#endif
                uint16_t ic_dbg_id = 0;
                if (ptc->inl_call_cnt < 64u) {
                    TJitInlineCallSite *ics = &ptc->inl_calls[ptc->inl_call_cnt++];
                    ics->callee_b = cb;
                    ics->caller_call_pos = call_pos;
                    ics->callee_call_pos = p;
                    ic_dbg_id = ptc->inl_call_cnt;
                }
                uint8_t *ic_dcs = tjit_ensure_direct_call_t2_stub(jrt);
                if (ic_dcs) {
#ifdef QJS_DEBUGGER
                    if (ic_dbg_id > 0 && ptc->jc) {
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&ptc->jc->active_inl_call);
                        x_mov16_mi(c, X_RAX, 0, ic_dbg_id);
                    }
#else
                    (void)ic_dbg_id;
#endif
                    x_mov_ri32(c, X_RSI, (int32_t)cm_argc);
                    x_mov_ri32(c, X_RDX, cm_is_m);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(caller_b->byte_code_buf + call_pos));
                    x_call_stub(c, jrt, ic_dcs);
#ifdef QJS_DEBUGGER
                    if (ic_dbg_id > 0 && ptc->jc) {
                        x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)&ptc->jc->active_inl_call);
                        x_mov16_mi(c, X_RCX, 0, 0);
                    }
#endif
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
                } else {
                    int32_t ic_sl = tc_add_slow(ptc, TJIT_SLOW_CALL, call_pos, cm_ok, -1, cm_argc,
                                                (uint32_t)cm_is_m);
                    x_jmp(c, ic_sl);
                }
            }
            tb_bind(c, cm_ok);
            break;
        }
        case OP_tail_call:
        case OP_tail_call_method: {
        emit_inl_tail_call_m:;
            int tc_is_m = (op == OP_tail_call_method || op == OP_call_method);
            uint32_t tc_argc = get_u16(cbc + p + 1);
            int32_t tc_do_call = tb_new_label(c);
            /* Fast inline charCodeAt path for `return str.charCodeAt(idx)` (`fullCharCodeAtPos`)! */
            if (tc_is_m && tc_argc == 1u && jrt && jrt->cca_fast_stub && jrt->cca_fn_obj) {
                int32_t tcc_stub = tb_new_label(c), tcc_res = tb_new_label(c);
                x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, tc_do_call);
                x_mov_rm(c, X_R9, X_R13, -32);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->cca_fn_obj);
                x_cmp64_rr(c, X_R9, X_RAX);
                x_jcc(c, X_CC_NE, tc_do_call);
                x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, tc_do_call);
                x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, tc_do_call);
                x_cmp32_mi(c, X_R13, -40, JS_TAG_STRING);
                x_jcc(c, X_CC_NE, tc_do_call);
                x_mov_rm(c, X_R8, X_R13, -48);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, tc_do_call);
                x_mov32_rm(c, X_RCX, X_R13, -16);
                x_mov32_rm(c, X_RAX, X_R8, 0);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_S, tcc_stub);
                x_cmp32_rr(c, X_RCX, X_RAX);
                x_jcc(c, X_CC_AE, tcc_stub);
                x_mov32_rm(c, X_RDX, X_R8, 4);
                x_test32_ri(c, X_RDX, 0x30000000u);
                x_jcc(c, X_CC_NE, tcc_stub);
                x_mov32_rr(c, X_RCX, X_RCX);
                x_movzx8_rm_idx(c, X_RAX, X_R8, X_RCX, 0, (int32_t)sizeof(JSString));
                x_xor32_rr(c, X_RDX, X_RDX);
                x_jmp(c, tcc_res);

                tb_bind(c, tcc_stub);
                x_call_stub(c, jrt, jrt->cca_fast_stub);
                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                x_jcc(c, X_CC_E, tc_do_call);
                x_mov_rm(c, X_R8, X_R13, -48);
                x_mov_rm(c, X_R9, X_R13, -32);

                tb_bind(c, tcc_res);
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
                x_sub64_ri(c, X_R13, 48);
                x_mov_rr(c, X_R9, X_RAX);
                x_mov32_rr(c, X_R10, X_RDX);
                x_jmp(c, inl_ret_lbl);
            }
#ifdef QJS_PROPERTY_IC
            if (tc_is_m && tc_argc <= 1u && js_property_ic_is_ptr(cb->property_ic)) {
                uint32_t gf2_p =
                    (tc_argc == 0u && p >= 5u && cbc[p - 5u] == OP_get_field2)   ? (p - 5u)
                    : (tc_argc == 1u && p >= 6u && cbc[p - 6u] == OP_get_field2) ? (p - 6u)
                                                                                 : UINT32_MAX;
                const JSPropertyIC *cpic = cb->property_ic;
                const JSPropertyICSite *ms2 =
                    (gf2_p < p && (gf2_p >> 2) < cpic->map_count) ? cpic->map[gf2_p >> 2] : NULL;
                JSFunctionBytecode *mcb = NULL;
                if (tjit_ic_is_site_ptr(ms2) && !ms2->megamorphic && ms2->count == 1u &&
                    ms2->primary.kind == JS_IC_PROTO && ms2->primary.holder) {
                    JSValue mv = ms2->primary.holder->prop[ms2->primary.slot].u.value;
                    if (JS_VALUE_GET_TAG(mv) == JS_TAG_OBJECT &&
                        JS_VALUE_GET_OBJ(mv)->class_id == JS_CLASS_BYTECODE_FUNCTION)
                        mcb = JS_VALUE_GET_OBJ(mv)->u.func.function_bytecode;
                }
                if (mcb && mcb->realm == ctx && mcb->byte_code_len >= 8 &&
                    mcb->byte_code_len <= 12 && js_property_ic_is_ptr(mcb->property_ic)) {
                    const uint8_t *mbc = mcb->byte_code_buf;
                    uint32_t mlen = (uint32_t)mcb->byte_code_len;
                    uint32_t gfp =
                        (mlen >= 8u && mbc[0] == OP_push_this && mbc[1] == OP_get_field) ? 1u
                        : (mlen >= 10u && mbc[0] == OP_push_this && mbc[1] == OP_put_loc0 &&
                           mbc[2] == OP_get_loc0 && mbc[3] == OP_get_field)
                            ? 3u
                            : 0u;
                    int acc_k = (gfp && tc_argc == 0u && gfp + 7u == mlen &&
                                 mbc[gfp + 5u] == OP_get_length && mbc[gfp + 6u] == OP_return)
                                    ? 1
                                : (gfp && tc_argc == 1u && gfp + 8u == mlen &&
                                   mbc[gfp + 5u] == OP_get_arg0 &&
                                   mbc[gfp + 6u] == OP_get_array_el && mbc[gfp + 7u] == OP_return)
                                    ? 2
                                    : 0;
                    const JSPropertyIC *mpic = mcb->property_ic;
                    const JSPropertyICSite *fs =
                        (acc_k && (gfp >> 2) < mpic->map_count) ? mpic->map[gfp >> 2] : NULL;
                    if (acc_k && tjit_ic_is_site_ptr(fs) && !fs->megamorphic && fs->count == 1u &&
                        fs->primary.kind == JS_IC_OWN && fs->primary.shape) {
                        tjit_record_compile_pic_dep(ctx->rt, mcb);
                        size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
                        uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
                        int32_t f_off = -((int32_t)tc_argc + 1) * 16,
                                r_off = -((int32_t)tc_argc + 2) * 16;
                        x_cmp32_mi(c, X_R13, f_off + 8, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_mov_rm(c, X_R9, X_R13, f_off);
                        x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
                        x_jcc(c, X_CC_LE, tc_do_call);
                        x_movzx16_rm(c, X_RAX, X_R9, offsetof(JSObject, class_id));
                        x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mcb);
                        x_cmp64_mr(c, X_R9, offsetof(JSObject, u.func.function_bytecode), X_RAX);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)mpic);
                        x_cmp64_mr(c, X_RAX, offsetof(JSFunctionBytecode, property_ic), X_RCX);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_cmp32_mi(c, X_R13, r_off + 8, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_mov_rm(c, X_R8, X_R13, r_off);
                        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_jcc(c, X_CC_LE, tc_do_call);
                        x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)fs);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)fs->primary.shape);
                        x_cmp64_mr(c, X_RCX, offsetof(JSPropertyICSite, primary.shape), X_RAX);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_cmp64_mr(c, X_R8, offsetof(JSObject, shape), X_RAX);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        int32_t pdisp = (int32_t)(fs->primary.slot * 16u);
                        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
                        x_cmp32_mi(c, X_RCX, pdisp + 8, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_mov_rm(c, X_RCX, X_RCX, pdisp);
                        x_movzx16_rm(c, X_RAX, X_RCX, offsetof(JSObject, class_id));
                        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
                        x_jcc(c, X_CC_NE, tc_do_call);
                        x_test8_mi(c, X_RCX, (int32_t)fa_o, fa_m);
                        x_jcc(c, X_CC_E, tc_do_call);
                        if (acc_k == 1) {
                            x_mov32_rm(c, X_RAX, X_RCX, offsetof(JSObject, u.array.count));
                            x_xor32_rr(c, X_RDX, X_RDX);
                        } else {
                            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                            x_jcc(c, X_CC_NE, tc_do_call);
                            x_mov32_rm(c, X_RDI, X_R13, -16);
                            x_cmp32_rm(c, X_RDI, X_RCX, offsetof(JSObject, u.array.count));
                            x_jcc(c, X_CC_AE, tc_do_call);
                            x_shl64_ri(c, X_RDI, 4);
                            x_mov_rm(c, X_RCX, X_RCX, offsetof(JSObject, u.array.u.values));
                            x_add64_rr(c, X_RCX, X_RDI);
                            x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
                            x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                            x_jcc(c, X_CC_E, tc_do_call);
                            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                        }
                        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
                        x_sub64_ri(c, X_R13, -r_off);
                        x_mov_rr(c, X_R9, X_RAX);
                        x_mov32_rr(c, X_R10, X_RDX);
                        x_jmp(c, inl_ret_lbl);
                    }
                }
            }
#endif
            tb_bind(c, tc_do_call);
            /* Release inline scratch slots & restore caller R14/R15 BEFORE tail call! */
            x_mov_mi32(c, X_RBP, -64, 0);
            for (uint32_t s = 0; s < way->nslots; s++) {
                int32_t sl_done = tb_new_label(c);
                int32_t sl_free = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, sl_done, -1, 0, 0);
                int32_t off = SCR_BASE + (int32_t)(s * 16);
                x_load_jsval(c, X_RAX, X_RDX, X_RBP, off);
                x_mov_mi32(c, X_RBP, off, 0);
                x_mov_mi32(c, X_RBP, off + 8, JS_TAG_UNDEFINED);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, sl_free);
                tb_bind(c, sl_done);
            }
            x_mov_rm(c, X_R14, X_RBX, offsetof(TJitState, var_buf));
            x_mov_rm(c, X_R15, X_RBX, offsetof(TJitState, arg_buf));
            {
                uint8_t *tc_dcs = tjit_ensure_direct_call_t2_stub(jrt);
                if (tc_dcs) {
                    x_mov_ri32(c, X_RSI, (int32_t)tc_argc);
                    x_mov_ri32(c, X_RDX, tc_is_m);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(caller_b->byte_code_buf + call_pos));
                    x_call_stub(c, jrt, tc_dcs);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
                    x_jmp(c, after_call_lbl);
                } else {
                    int32_t tc_sl = tc_add_slow(ptc, TJIT_SLOW_CALL, call_pos, after_call_lbl, -1,
                                                tc_argc, (uint32_t)tc_is_m);
                    x_jmp(c, tc_sl);
                }
            }
            if (op == OP_call_method)
                p = clen;
            break;
        }
        case OP_typeof: {
            if (np + 5u < clen && lbls[np] < 0 && cbc[np] == OP_push_atom_value &&
                lbls[np + 5u] < 0) {
                int cop2 = cbc[np + 5u];
                uint32_t t_atom = get_u32(cbc + np + 1u);
                if ((cop2 == OP_strict_eq || cop2 == OP_strict_neq || cop2 == OP_eq ||
                     cop2 == OP_neq) &&
                    (t_atom == JS_ATOM_string || t_atom == JS_ATOM_number ||
                     t_atom == JS_ATOM_boolean || t_atom == JS_ATOM_symbol ||
                     t_atom == JS_ATOM_bigint || t_atom == JS_ATOM_undefined ||
                     t_atom == JS_ATOM_object || t_atom == JS_ATOM_function)) {
                    int is_neq = (cop2 == OP_strict_neq || cop2 == OP_neq);
                    size_t hdda_o = tjit_bf_layout()->obj_htmldda_off;
                    uint8_t hdda_m = tjit_bf_layout()->obj_htmldda_mask;
                    int32_t tf_done = tb_new_label(c), tf_miss = tb_new_label(c);
                    int32_t tf_t = tb_new_label(c), tf_f = tb_new_label(c);
                    int32_t tf_rt = tb_new_label(c), tf_rf = tb_new_label(c);
                    x_mov32_rm(c, X_RDX, X_R13, -8);
                    if (t_atom == JS_ATOM_string) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                        x_jcc(c, X_CC_E, tf_rt);
                        x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                        x_jcc(c, X_CC_E, tf_rt);
                        x_jmp(c, tf_rf);
                    } else if (t_atom == JS_ATOM_number) {
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_E, tf_t);
                        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, tf_t);
                        x_jmp(c, tf_rf);
                    } else if (t_atom == JS_ATOM_boolean) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
                        x_jcc(c, X_CC_E, tf_t);
                        x_jmp(c, tf_rf);
                    } else if (t_atom == JS_ATOM_symbol) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
                        x_jcc(c, X_CC_E, tf_rt);
                        x_jmp(c, tf_rf);
                    } else if (t_atom == JS_ATOM_bigint) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
                        x_jcc(c, X_CC_E, tf_t);
                        x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
                        x_jcc(c, X_CC_E, tf_rt);
                        x_jmp(c, tf_rf);
                    } else if (t_atom == JS_ATOM_undefined) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                        x_jcc(c, X_CC_E, tf_t);
                        if (hdda_m) {
                            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                            x_jcc(c, X_CC_NE, tf_rf);
                            x_mov_rm(c, X_RAX, X_R13, -16);
                            x_test8_mi(c, X_RAX, (int32_t)hdda_o, hdda_m);
                            x_jcc(c, X_CC_NE, tf_rt);
                        }
                        x_jmp(c, tf_rf);
                    } else {
                        int want_fn = (t_atom == JS_ATOM_function);
                        int32_t chk_o = tb_new_label(c);
                        if (!want_fn) {
                            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                            x_jcc(c, X_CC_E, tf_t);
                        }
                        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_E, chk_o);
                        x_jmp(c, tf_rf);
                        tb_bind(c, chk_o);
                        x_mov_rm(c, X_RAX, X_R13, -16);
                        if (hdda_m) {
                            x_test8_mi(c, X_RAX, (int32_t)hdda_o, hdda_m);
                            x_jcc(c, X_CC_NE, tf_rf);
                        }
                        x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
                        x_cmp32_ri(c, X_RCX, JS_CLASS_OBJECT);
                        x_jcc(c, X_CC_E, want_fn ? tf_rf : tf_rt);
                        x_cmp32_ri(c, X_RCX, JS_CLASS_ARRAY);
                        x_jcc(c, X_CC_E, want_fn ? tf_rf : tf_rt);
                        x_cmp32_ri(c, X_RCX, JS_CLASS_BYTECODE_FUNCTION);
                        x_jcc(c, X_CC_E, want_fn ? tf_rt : tf_rf);
                        x_cmp32_ri(c, X_RCX, JS_CLASS_C_FUNCTION);
                        x_jcc(c, X_CC_E, want_fn ? tf_rt : tf_rf);
                        x_cmp32_ri(c, X_RCX, JS_CLASS_DATE);
                        x_jcc(c, X_CC_E, want_fn ? tf_rf : tf_rt);
                        x_cmp32_ri(c, X_RCX, JS_CLASS_REGEXP);
                        x_jcc(c, X_CC_E, want_fn ? tf_rf : tf_rt);
                        x_cmp32_ri(c, X_RCX, JS_CLASS_MAP);
                        x_jcc(c, X_CC_E, want_fn ? tf_rf : tf_rt);
                        x_cmp32_ri(c, X_RCX, JS_CLASS_SET);
                        x_jcc(c, X_CC_E, want_fn ? tf_rf : tf_rt);
                        x_jmp(c, tf_miss);
                    }
                    tb_bind(c, tf_rt);
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NS, tf_t);
                    x_mov_rm(c, X_RAX, X_R13, -16);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, tf_miss);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    tb_bind(c, tf_t);
                    x_mov_mi32(c, X_R13, -16, is_neq ? 0 : 1);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                    x_jmp(c, tf_done);

                    tb_bind(c, tf_rf);
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NS, tf_f);
                    x_mov_rm(c, X_RAX, X_R13, -16);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, tf_miss);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    tb_bind(c, tf_f);
                    x_mov_mi32(c, X_R13, -16, is_neq ? 1 : 0);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                    x_jmp(c, tf_done);

                    tb_bind(c, tf_miss);
                    (void)tc_emit_stack_common_op(ptc, ctx, jrt, OP_typeof, 0, call_pos);
                    {
                        JSAtomStruct *aptr_t = ctx->rt->atom_array[t_atom];
                        int32_t tf_m_eq = tb_new_label(c), tf_m_fr = tb_new_label(c);
                        int32_t tf_fr_sl =
                            tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, tf_done, -1, 0, 0);
                        x_mov_rm(c, X_RAX, X_R13, -16);
                        x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)aptr_t);
                        x_cmp64_rr(c, X_RAX, X_RCX);
                        x_jcc(c, X_CC_E, tf_m_eq);
                        x_mov_mi32(c, X_R13, -16, is_neq ? 1 : 0);
                        x_jmp(c, tf_m_fr);
                        tb_bind(c, tf_m_eq);
                        x_mov_mi32(c, X_R13, -16, is_neq ? 0 : 1);
                        tb_bind(c, tf_m_fr);
                        x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                        x_mov_ri32(c, X_RDX, JS_TAG_STRING);
                        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                        x_jcc(c, X_CC_LE, tf_fr_sl);
                        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    }
                    tb_bind(c, tf_done);
                    np += 6u;
                    break;
                }
            }
            (void)tc_emit_stack_common_op(ptc, ctx, jrt, op, 0, call_pos);
            break;
        }
        case OP_instanceof:
            (void)tc_emit_stack_common_op(ptc, ctx, jrt, op, 0, call_pos);
            break;
        case OP_get_field: {
            uint32_t gf_atom = get_u32(cbc + p + 1);
            int32_t gf_ok = tb_new_label(c);
            int32_t gf_sl = tc_add_slow(ptc, TJIT_SLOW_INLINE_GET_FIELD, call_pos, gf_ok, -1,
                                        (packed_site_way | (p & 0xffu)), call_sz);
#ifdef QJS_PROPERTY_IC
            JSPropertyICSite *isite = tc_compile_ic_site(ctx, cb, cbc + p);
            uint8_t *pm_st = tjit_ensure_ic_poly_mega_get_stub(jrt);
            int32_t gf_fin = tb_new_label(c);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, gf_sl);
            x_mov_rm(c, X_R8, X_R13, -16);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, gf_sl);
            if (isite && ((uintptr_t)isite & 1u) == 0 && pm_st) {
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                tc_emit_pic_get_fast(c, ptc, ctx, jrt, isite, gf_atom,
                                     caller_b->byte_code_buf + call_pos + call_sz, 2, gf_fin, gf_sl,
                                     ptc->exit_exception_lbl, pm_st);
            } else {
                x_jmp(c, gf_sl);
            }
            tb_bind(c, gf_fin);
            x_mov_rm(c, X_R8, X_R13, -16);
            {
                int32_t gf_fr_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, gf_ok, -1, 0, 0);
                x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
                x_mov_rr(c, X_RAX, X_R8);
                x_mov_ri32(c, X_RDX, JS_TAG_OBJECT);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, gf_fr_sl);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            }
            tb_bind(c, gf_ok);
            break;
#else
            (void)gf_atom;
            x_jmp(c, gf_sl);
            tb_bind(c, gf_ok);
            break;
#endif
        }
        case OP_put_field: {
            uint32_t pf_atom = get_u32(cbc + p + 1);
            int32_t pf_ok = tb_new_label(c);
            int32_t pf_sl = tc_add_slow(ptc, TJIT_SLOW_INLINE_PUT_FIELD, call_pos, pf_ok, -1,
                                        (packed_site_way | (p & 0xffu)), call_sz);
#ifdef QJS_PROPERTY_IC
            (void)tc_compile_ic_site(ctx, cb, cbc + p);
            uint8_t *pmp_st = tjit_ensure_ic_poly_mega_put_stub(jrt);
            uint8_t *ptr_st = tjit_ensure_put_trans_stub(jrt);
            int32_t pf_poly = tb_new_label(c), pf_trans = tb_new_label(c),
                    pf_st_ok = tb_new_label(c);
            x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, pf_sl);
            x_mov_rm(c, X_R8, X_R13, -32);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, pf_sl);
            x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)cb);
            x_mov_rm(c, X_R11, X_R11, offsetof(JSFunctionBytecode, property_ic));
            x_cmp64_ri(c, X_R11, (int32_t)JS_IC_TAG_MAX);
            x_jcc(c, X_CC_BE, pf_sl);
            x_cmp32_mi(c, X_R11, offsetof(JSPropertyIC, map_count), (int32_t)(p >> 2));
            x_jcc(c, X_CC_BE, pf_sl);
            x_mov_rm(
                c, X_R11, X_R11,
                (int32_t)(offsetof(JSPropertyIC, map) + (p >> 2) * sizeof(JSPropertyICSite *)));
            x_cmp64_ri(c, X_R11, 8);
            x_jcc(c, X_CC_BE, pf_sl);
            x_test32_ri(c, X_R11, 3);
            x_jcc(c, X_CC_NE, pf_sl);
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
            x_jcc(c, X_CC_NE, pmp_st ? pf_poly : pf_sl);
            x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_REPLACE);
            x_jcc(c, X_CC_NE, ptr_st ? pf_trans : (pmp_st ? pf_poly : pf_sl));
            x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
            x_shl64_ri(c, X_RCX, 4);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_add64_rr(c, X_R9, X_RCX);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NS, pf_st_ok);
            x_cmp64_rr(c, X_RAX, X_R8);
            x_jcc(c, X_CC_E, pf_sl);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, pf_sl);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            tb_bind(c, pf_st_ok);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 32);
            x_jmp(c, pf_ok);
            if (ptr_st) {
                tb_bind(c, pf_trans);
                x_call_stub(c, jrt, ptr_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, pf_ok);
                x_jmp(c, pf_sl);
            }
            if (pmp_st) {
                tb_bind(c, pf_poly);
                x_mov_ri32(c, X_RCX, (int32_t)pf_atom);
                x_call_stub(c, jrt, pmp_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, pf_sl);
            }
            tb_bind(c, pf_ok);
            break;
#else
            (void)pf_atom;
            x_jmp(c, pf_sl);
            tb_bind(c, pf_ok);
            break;
#endif
        }
        case OP_get_array_el: {
            int32_t ge_ok = tb_new_label(c);
            int32_t ge_sl = tc_add_slow(ptc, TJIT_SLOW_GET_EL, call_pos, ge_ok, -1, 0, 0);
            uint8_t *ge_tail = jrt ? tjit_ensure_get_el_tail_stub(jrt, 0) : NULL;
            int32_t ge_tl = ge_tail ? tb_new_label(c) : ge_sl;
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, ge_tl);
            x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, ge_tl);
            x_mov_rm(c, X_R8, X_R13, -32);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, ge_sl);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
            x_cmp32_rr(c, X_RCX, X_R10);
            x_jcc(c, X_CC_AE, ge_tl);
            int32_t inl_ge_fast = tb_new_label(c);
            x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_E, inl_ge_fast);
            x_cmp32_ri(c, X_R9, JS_CLASS_ARGUMENTS);
            x_jcc(c, X_CC_NE, ge_tl);
            tb_bind(c, inl_ge_fast);
            {
                size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
                uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
                x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
                x_jcc(c, X_CC_E, ge_tl);
            }
            x_shl64_ri(c, X_RCX, 4);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
            x_add64_rr(c, X_R9, X_RCX);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
            x_sub64_ri(c, X_R13, 16);
            if (ge_tail) {
                x_jmp(c, ge_ok);
                tb_bind(c, ge_tl);
                x_call_stub(c, jrt, ge_tail);
                tc_sc_emit_reload_live_xmm(c, ptc);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ge_sl);
            }
            tb_bind(c, ge_ok);
            break;
        }
        case OP_get_length: {
            if (jrt)
                (void)tjit_ta_proto_intact(ctx, jrt);
            int32_t gl_ok = tb_new_label(c);
            int32_t gl_sl = tc_add_slow(ptc, TJIT_SLOW_GET_LENGTH, call_pos, gl_ok, -1, 0, 0);
            uint8_t *gl_tail = jrt ? tjit_ensure_get_len_tail_stub(jrt) : NULL;
            int32_t gl_tl = gl_tail ? tb_new_label(c) : gl_sl;
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, gl_tl);
            x_mov_rm(c, X_R8, X_R13, -16);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, gl_sl);
            x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_NE, gl_tl);
            {
                size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
                uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
                x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
                x_jcc(c, X_CC_E, gl_tl);
            }
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_cmp32_mi(c, X_R9, offsetof(JSProperty, u.value) + 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, gl_tl);
            x_mov32_rm(c, X_RAX, X_R9, offsetof(JSProperty, u.value));
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            x_mov_mi32(c, X_R13, -8, JS_TAG_INT);
            if (gl_tail) {
                x_jmp(c, gl_ok);
                tb_bind(c, gl_tl);
                x_call_stub(c, jrt, gl_tail);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, gl_sl);
                tc_sc_emit_reload_live_xmm(c, ptc);
            }
            tb_bind(c, gl_ok);
            break;
        }
        case OP_is_undefined_or_null: {
            int32_t uo_ok = tb_new_label(c);
            int32_t uo_sl = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, uo_ok, -1, 0, 0);
            x_load_jsval(c, X_RCX, X_RDX, X_R13, -16);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_setcc(c, X_CC_E, X_RAX);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_setcc(c, X_CC_E, X_R8);
            x_or32_rr(c, X_RAX, X_R8);
            x_movzx8_rr(c, X_RAX, X_RAX);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
            x_mov_rr(c, X_RAX, X_RCX);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, uo_sl);
            tb_bind(c, uo_ok);
            break;
        }
        case OP_typeof_is_undefined:
        case OP_typeof_is_function:
        case OP_is_undefined:
        case OP_is_null:
            (void)tc_emit_stack_common_op(ptc, ctx, jrt, op, 0, call_pos);
            break;
        case OP_lnot: {
            int32_t ln_ok = tb_new_label(c),
                    ln_sl = tc_add_slow(ptc, TJIT_SLOW_LNOT, call_pos, ln_ok, -1, 0, 0);
            int32_t ln_b = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, ln_b);
            x_cmp32_mi(c, X_R13, -16, 0);
            x_setcc(c, X_CC_E, X_RAX);
            x_movzx8_rr(c, X_RAX, X_RAX);
            x_store_u32_payload(c, X_R13, -16, X_RAX);
            x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
            x_jmp(c, ln_ok);
            tb_bind(c, ln_b);
            x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
            x_jcc(c, X_CC_NE, ln_sl);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_xor32_ri(c, X_RAX, 1);
            x_store_u32_payload(c, X_R13, -16, X_RAX);
            tb_bind(c, ln_ok);
            break;
        }
        case OP_not: {
            int32_t nt_ok = tb_new_label(c),
                    nt_sl = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, nt_ok, -1, OP_not, 0);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, nt_sl);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_not32(c, X_RAX);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            tb_bind(c, nt_ok);
            break;
        }
        case OP_neg: {
            int32_t un_ok = tb_new_label(c),
                    un_sl = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, un_ok, -1, (uint32_t)op, 0);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, un_sl);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, un_sl); /* -0.0 */
            x_neg32(c, X_RAX);
            x_jcc(c, X_CC_O, un_sl);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            tb_bind(c, un_ok);
            break;
        }
        case OP_plus: {
            int32_t un_ok = tb_new_label(c),
                    un_sl = tc_add_slow(ptc, TJIT_SLOW_PLUS, call_pos, un_ok, -1, 0, 0);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_E, un_ok);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, un_sl);
            tb_bind(c, un_ok);
            break;
        }
        case OP_add:
        case OP_sub:
        case OP_mul: {
            int32_t al_ok = tb_new_label(c);
            int skind =
                (op == OP_add) ? TJIT_SLOW_ADD : (op == OP_sub ? TJIT_SLOW_SUB : TJIT_SLOW_MUL);
            int32_t al_sl = tc_add_slow(ptc, skind, call_pos, al_ok, -1, 1, 0);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_or32_rm(c, X_RDX, X_R13, -8);
            x_jcc(c, X_CC_NE, al_sl);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            if (op == OP_add) {
                x_add32_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_O, al_sl);
            } else if (op == OP_sub) {
                x_sub32_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_O, al_sl);
            } else {
                int32_t m_nz = tb_new_label(c);
                x_mov32_rr(c, X_R8, X_RAX);
                x_or32_rr(c, X_R8, X_RCX);
                x_imul32_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_O, al_sl);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, m_nz);
                x_test32_rr(c, X_R8, X_R8);
                x_jcc(c, X_CC_S, al_sl);
                tb_bind(c, m_nz);
            }
            x_store_u32_payload_consume(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, al_ok);
            break;
        }
        case OP_div: {
            int32_t dv_ok = tb_new_label(c);
            int32_t dv_sl = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, dv_ok, -1, OP_div, 0);
            uint8_t *dv_st = tjit_ensure_num_binop_stub(jrt, 3);
            if (dv_st) {
                x_mov32_rm(c, X_RDX, X_R13, -24);
                x_or32_rm(c, X_RDX, X_R13, -8);
                x_jcc(c, X_CC_S, dv_sl);
                x_call_stub(c, jrt, dv_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, dv_sl);
            } else {
                x_jmp(c, dv_sl);
            }
            tb_bind(c, dv_ok);
            break;
        }
        case OP_pow: {
            int32_t pw_ok = tb_new_label(c), pw_f64 = tb_new_label(c), pw_x_f64 = tb_new_label(c);
            int32_t pw_chk_b2 = tb_new_label(c), pw_b2_f64 = tb_new_label(c);
            int32_t pw_sl = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, pw_ok, -1, OP_pow, 0);
            /* General strength reduction: x ** 2 === x * x, plus exact IEEE-754 2 ** k (0 <= k <= 1023)! */
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, pw_sl);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_cmp32_ri(c, X_RCX, 2);
            x_jcc(c, X_CC_NE, pw_chk_b2);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, pw_x_f64);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_imul32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_O, pw_f64);
            x_mov32_mr(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, pw_ok);
            tb_bind(c, pw_f64);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_cvtsi2sd(c, 0, X_RAX);
            x_mulsd(c, 0, 0);
            x_movq_rx(c, X_RAX, 0);
            x_mov_mr(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, pw_ok);
            tb_bind(c, pw_x_f64);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, pw_sl);
            x_mov_rm(c, X_RAX, X_R13, -32);
            x_movq_xr(c, 0, X_RAX);
            x_mulsd(c, 0, 0);
            x_movq_rx(c, X_RAX, 0);
            x_mov_mr(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, pw_ok);

            tb_bind(c, pw_chk_b2);
            x_cmp32_mi(c, X_R13, -24, JS_TAG_INT);
            x_jcc(c, X_CC_NE, pw_sl);
            x_cmp32_mi(c, X_R13, -32, 2);
            x_jcc(c, X_CC_NE, pw_sl);
            x_cmp32_ri(c, X_RCX, 30);
            x_jcc(c, X_CC_A, pw_b2_f64);
            x_mov_ri32(c, X_RAX, 1);
            x_shl32_cl(c, X_RAX);
            x_mov32_mr(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, pw_ok);
            tb_bind(c, pw_b2_f64);
            x_cmp32_ri(c, X_RCX, 1023);
            x_jcc(c, X_CC_A, pw_sl);
            x_add32_ri(c, X_RCX, 1023);
            x_shl64_ri(c, X_RCX, 52);
            x_mov_mr(c, X_R13, -32, X_RCX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, pw_ok);
            break;
        }
        case OP_mod: {
            int32_t md_ok = tb_new_label(c), md_nz = tb_new_label(c);
            int32_t md_sl = tc_add_slow(ptc, TJIT_SLOW_MOD, call_pos, md_ok, -1, 0, 0);
            uint8_t *bi_md = tjit_ensure_bi_alu_stub(jrt, 3);
            int32_t md_try_bi = bi_md ? tb_new_label(c) : md_sl;
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_or32_rm(c, X_RDX, X_R13, -8);
            x_jcc(c, X_CC_NE, md_try_bi);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, md_sl);
            x_cmp32_ri(c, X_RCX, -1);
            x_jcc(c, X_CC_E, md_sl);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_mov32_rr(c, X_R8, X_RAX);
            x_cdq(c);
            x_idiv32(c, X_RCX);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, md_nz);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_S, md_sl);
            tb_bind(c, md_nz);
            x_store_u32_payload(c, X_R13, -32, X_RDX);
            x_sub64_ri(c, X_R13, 16);
            if (bi_md) {
                x_jmp(c, md_ok);
                tb_bind(c, md_try_bi);
                x_call_stub(c, jrt, bi_md);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_LE, md_sl);
            }
            tb_bind(c, md_ok);
            break;
        }
        case OP_shl:
        case OP_sar:
        case OP_shr:
        case OP_and:
        case OP_xor:
        case OP_or: {
            int32_t bw_ok = tb_new_label(c), bw_f64 = tb_new_label(c), bw_alu = tb_new_label(c);
            int32_t bw_sl = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, bw_ok, -1, (uint32_t)op, 0);
            int32_t bw_shr_f64 = (op == OP_shr) ? tb_new_label(c) : -1;
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_mov32_rm(c, X_R8, X_R13, -8);
            x_mov32_rr(c, X_R9, X_RDX);
            x_or32_rr(c, X_R9, X_R8);
            x_jcc(c, X_CC_NE, bw_f64);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            tb_bind(c, bw_alu);
            if (op == OP_and)
                x_and32_rr(c, X_RAX, X_RCX);
            else if (op == OP_or)
                x_or32_rr(c, X_RAX, X_RCX);
            else if (op == OP_xor)
                x_xor32_rr(c, X_RAX, X_RCX);
            else if (op == OP_shl)
                x_shl32_cl(c, X_RAX);
            else if (op == OP_sar)
                x_sar32_cl(c, X_RAX);
            else {
                x_mov32_rr(c, X_RAX, X_RAX);
                x_shr32_cl(c, X_RAX);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_S, bw_shr_f64);
            }
            x_store_u32_payload_consume(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_INT);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, bw_ok);
            if (op == OP_shr) {
                tb_bind(c, bw_shr_f64);
                x_cvtsi2sd64(c, 1, X_RAX);
                x_movq_rx(c, X_RAX, 1);
                x_mov_mr(c, X_R13, -32, X_RAX);
                x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
                x_sub64_ri(c, X_R13, 16);
                x_jmp(c, bw_ok);
            }
            tb_bind(c, bw_f64);
            /* Handle Float64/Int32 (e.g. SHA-512 Uint32 >= 2^31 shifts/ors in rotrSH/add5H!) */
            {
                int32_t l_f64 = tb_new_label(c), r_chk = tb_new_label(c), r_f64 = tb_new_label(c);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, l_f64);
                x_mov32_rm(c, X_RAX, X_R13, -32);
                x_jmp(c, r_chk);
                tb_bind(c, l_f64);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, bw_sl);
                x_mov_rm(c, X_RAX, X_R13, -32);
                x_movq_xr(c, 1, X_RAX);
                x_cvttsd2si64(c, X_RAX, 1);
                x_mov_rr(c, X_R9, X_RAX);
                x_neg64(c, X_R9);
                x_jcc(c, X_CC_O, bw_sl);
                tb_bind(c, r_chk);
                x_test32_rr(c, X_R8, X_R8);
                x_jcc(c, X_CC_NE, r_f64);
                x_mov32_rm(c, X_RCX, X_R13, -16);
                x_jmp(c, bw_alu);
                tb_bind(c, r_f64);
                x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, bw_sl);
                x_mov_rm(c, X_RCX, X_R13, -16);
                x_movq_xr(c, 1, X_RCX);
                x_cvttsd2si64(c, X_RCX, 1);
                x_mov_rr(c, X_R9, X_RCX);
                x_neg64(c, X_R9);
                x_jcc(c, X_CC_O, bw_sl);
                x_jmp(c, bw_alu);
            }
            tb_bind(c, bw_ok);
            break;
        }
        case OP_lt:
        case OP_lte:
        case OP_gt:
        case OP_gte:
        case OP_eq:
        case OP_neq:
        case OP_strict_eq:
        case OP_strict_neq: {
            /* Fused compare + branch if immediately followed by non-boundary OP_if_false* / OP_if_true* */
            if (np < clen && lbls[np] < 0 &&
                (cbc[np] == OP_if_false8 || cbc[np] == OP_if_false || cbc[np] == OP_if_true8 ||
                 cbc[np] == OP_if_true)) {
                int br_op = cbc[np];
                int br_true = (br_op == OP_if_true8 || br_op == OP_if_true);
                int32_t btgt = tc_branch_target(cbc, np, br_op);
                uint8_t *br_stub = tjit_ensure_cmp_br_stub(jrt, op);
                int32_t cb_cont = tb_new_label(c), cb_non_i32 = tb_new_label(c);
                int32_t cb_sl = tc_add_slow(ptc, TJIT_SLOW_CMP_BRANCH, call_pos, cb_cont,
                                            lbls[btgt], (uint32_t)op, (uint32_t)(!br_true));
                int xcc = tc_cmp_to_x86_cc(op);
                if (!br_true)
                    xcc ^= 1;
                x_mov32_rm(c, X_RDX, X_R13, -24);
                x_mov32_rm(c, X_R8, X_R13, -8);
                x_mov32_rr(c, X_R9, X_RDX);
                x_or32_rr(c, X_R9, X_R8);
                x_jcc(c, X_CC_NE, br_stub ? cb_non_i32 : cb_sl);
                x_mov32_rm(c, X_RAX, X_R13, -32);
                x_lea(c, X_R13, X_R13, -32);
                x_cmp32_rm(c, X_RAX, X_R13, 16);
                x_jcc(c, xcc, lbls[btgt]);
                x_jmp(c, cb_cont);
                if (br_stub) {
                    tb_bind(c, cb_non_i32);
                    x_call_stub(c, jrt, br_stub);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_S, cb_sl);
                    x_jcc(c, br_true ? X_CC_NE : X_CC_E, lbls[btgt]);
                }
                tb_bind(c, cb_cont);
                np += (uint32_t)tc_opcode_size(br_op);
                break;
            }
            uint8_t *val_stub = tjit_ensure_cmp_val_stub(jrt, op);
            int32_t cv_ok = tb_new_label(c), cv_non_i32 = tb_new_label(c);
            int32_t cv_sl = tc_add_slow(ptc, TJIT_SLOW_BINOP, call_pos, cv_ok, -1, (uint32_t)op, 0);
            int xcc = tc_cmp_to_x86_cc(op);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_mov32_rm(c, X_R8, X_R13, -8);
            x_mov32_rr(c, X_R9, X_RDX);
            x_or32_rr(c, X_R9, X_R8);
            x_jcc(c, X_CC_NE, val_stub ? cv_non_i32 : cv_sl);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_cmp32_rm(c, X_RAX, X_R13, -16);
            x_setcc(c, xcc, X_RAX);
            x_movzx8_rr(c, X_RAX, X_RAX);
            x_store_u32_payload(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cv_ok);
            if (val_stub) {
                tb_bind(c, cv_non_i32);
                x_call_stub(c, jrt, val_stub);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, cv_sl);
            }
            tb_bind(c, cv_ok);
            break;
        }
        case OP_goto8:
        case OP_goto16:
        case OP_goto: {
            int32_t tgt = tc_branch_target(cbc, p, op);
            x_jmp(c, lbls[tgt]);
            break;
        }
        case OP_if_false8:
        case OP_if_false:
        case OP_if_true8:
        case OP_if_true: {
            int br_true = (op == OP_if_true8 || op == OP_if_true);
            int32_t tgt = tc_branch_target(cbc, p, op);
            int32_t br_cont = tb_new_label(c), br_chk_b = tb_new_label(c);
            int32_t br_falsy = tb_new_label(c), br_try_str = tb_new_label(c);
            int32_t br_sl = tc_add_slow(ptc, TJIT_SLOW_TO_BOOL_BRANCH, call_pos, br_cont, lbls[tgt],
                                        (uint32_t)(!br_true), 0);
            size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
            uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
            x_jcc(c, X_CC_E, br_chk_b);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_E, br_chk_b);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_jcc(c, X_CC_E, br_falsy);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_E, br_falsy);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, br_try_str);
            x_mov_rm(c, X_R8, X_R13, -16);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, br_sl);
            x_test8_mi(c, X_R8, (int32_t)hdda_off, hdda_mask);
            x_jcc(c, X_CC_NE, br_sl);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 16);
            if (br_true)
                x_jmp(c, lbls[tgt]);
            x_jmp(c, br_cont);

            tb_bind(c, br_try_str);
            x_add32_ri(c, X_RDX, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
            x_cmp32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_A, br_sl);
            x_mov_rm(c, X_R8, X_R13, -16);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, br_sl);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_mov32_rm(c, X_RAX, X_R8, 0);
            x_and32_ri(c, X_RAX, 0x7FFFFFFF);
            x_sub64_ri(c, X_R13, 16);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, br_true ? X_CC_NE : X_CC_E, lbls[tgt]);
            x_jmp(c, br_cont);

            tb_bind(c, br_falsy);
            x_sub64_ri(c, X_R13, 16);
            if (!br_true)
                x_jmp(c, lbls[tgt]);
            x_jmp(c, br_cont);

            tb_bind(c, br_chk_b);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_sub64_ri(c, X_R13, 16);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, br_true ? X_CC_NE : X_CC_E, lbls[tgt]);
            tb_bind(c, br_cont);
            break;
        }
        case OP_object:
        case OP_define_field:
            /* Zero-allocation scalar replacement: elide OP_object and OP_define_field completely! */
            break;
        case OP_return:
            if (sro_ret_lbl >= 0) {
                x_jmp(c, sro_ret_lbl);
                break;
            }
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_R9, X_R10, X_R13,
                         0); /* hold return value in R9/R10 across slot cleanup */
            x_jmp(c, inl_ret_lbl);
            break;
        case OP_return_undef:
            if (is_method == 2) {
                int32_t th_scr = SCR_BASE + (int32_t)(way->this_slot * 16);
                x_load_jsval(c, X_R9, X_R10, X_RBP, th_scr);
                x_mov_mi32(c, X_RBP, th_scr, 0);
                x_mov_mi32(c, X_RBP, th_scr + 8, JS_TAG_UNDEFINED);
                x_jmp(c, inl_ret_lbl);
                break;
            }
            x_xor32_rr(c, X_R9, X_R9);
            x_mov_ri32(c, X_R10, JS_TAG_UNDEFINED);
            x_jmp(c, inl_ret_lbl);
            break;
        default:
            break;
        }
        p = np;
    }

    /* 4. Inline epilogue: clean scratch slots [0..nslots-1], restore R14/R15, push return value! */
    tb_bind(c, inl_ret_lbl);
    x_mov_mi32(c, X_RBP, -64, 0);
    x_store_jsval(c, X_R13, 0, X_R9, X_R10);
    x_add64_ri(c, X_R13, 16);
    tc_emit_inl_free_scratch_range(ptc, jrt, call_pos, SCR_BASE, way->nslots);
    x_mov_rm(c, X_R14, X_RBX, offsetof(TJitState, var_buf));
    x_mov_rm(c, X_R15, X_RBX, offsetof(TJitState, arg_buf));
    x_jmp(c, after_call_lbl);

    if (sro_ret_lbl >= 0) {
        uint32_t K = (uint32_t)way->sro_cnt;
        uint8_t rem_uses[4] = {0, 0, 0, 0};
        uint8_t init_uses[4] = {0, 0, 0, 0};
        for (uint8_t m = 0; m < plan->destr_cnt; m++) {
            for (uint32_t k = 0; k < K; k++) {
                if (way->sro_atoms[k] == plan->destr_atoms[m]) {
                    rem_uses[k]++;
                    init_uses[k]++;
                    break;
                }
            }
        }
        tb_bind(c, sro_ret_lbl);
        /* 1. Release callee arg/var scratch slots [0..nslots-1] while K field values sit safely on [R13 - K*16..R13) */
        tc_emit_inl_free_scratch_range(ptc, jrt, call_pos, SCR_BASE, way->nslots);
        /* 2. Move K field values from [R13 - K*16..R13) into [RBP + SCR_BASE + 0..(K-1)*16] protected by [RBP - 64] = K */
        for (uint32_t k = 0; k < K; k++) {
            int32_t src_disp = -((int32_t)(K - k)) * 16;
            int32_t dst_off = SCR_BASE + (int32_t)(k * 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, src_disp);
            x_store_jsval(c, X_RBP, dst_off, X_RAX, X_RDX);
        }
        x_mov_mi32(c, X_RBP, -64, (int32_t)K);
        x_sub64_ri(c, X_R13, (int32_t)(K * 16u));
        x_mov_rm(c, X_R14, X_RBX, offsetof(TJitState, var_buf));
        x_mov_rm(c, X_R15, X_RBX, offsetof(TJitState, arg_buf));

        /* 3. Store destructured fields directly into caller locals in exact JS order */
        for (uint8_t m = 0; m < plan->destr_cnt; m++) {
            uint32_t src_k = 0;
            for (uint32_t k = 0; k < K; k++) {
                if (way->sro_atoms[k] == plan->destr_atoms[m]) {
                    src_k = k;
                    break;
                }
            }
            uint32_t loc = (uint32_t)plan->destr_locs[m];
            int32_t loc_off = (int32_t)(loc * 16u);
            int32_t scr_off = SCR_BASE + (int32_t)(src_k * 16u);
            if (plan->destr_tdz[m]) {
                int32_t tdz_ok = tb_new_label(c);
                int32_t tdz_sl =
                    tc_add_slow(ptc, TJIT_SLOW_LOC_CHECK, call_pos, tdz_ok, -1, loc, 0);
                x_cmp32_mi(c, X_R14, loc_off + 8, JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_E, tdz_sl);
                tb_bind(c, tdz_ok);
            }
            x_load_jsval(c, X_RCX, X_R8, X_R14, loc_off);
            x_load_jsval(c, X_RAX, X_RDX, X_RBP, scr_off);
            rem_uses[src_k]--;
            if (rem_uses[src_k] == 0) {
                x_mov_mi32(c, X_RBP, scr_off, 0);
                x_mov_mi32(c, X_RBP, scr_off + 8, JS_TAG_UNDEFINED);
            } else {
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            }
            x_store_jsval(c, X_R14, loc_off, X_RAX, X_RDX);
            x_mov_rr(c, X_RAX, X_RCX);
            x_mov32_rr(c, X_RDX, X_R8);
            if (!tc_try_emit_compact_free_rax(ptc, jrt, 1)) {
                int32_t st_done = tb_new_label(c);
                int32_t st_free = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, st_done, -1, 0, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, st_free);
                tb_bind(c, st_done);
            }
        }
        /* 4. Release any unconsumed fields (e.g. `const { value } = invertSqrt(...)`) */
        for (uint32_t k = 0; k < K; k++) {
            if (init_uses[k] > 0)
                continue;
            int32_t scr_off = SCR_BASE + (int32_t)(k * 16u);
            x_load_jsval(c, X_RAX, X_RDX, X_RBP, scr_off);
            x_mov_mi32(c, X_RBP, scr_off, 0);
            x_mov_mi32(c, X_RBP, scr_off + 8, JS_TAG_UNDEFINED);
            if (!tc_try_emit_compact_free_rax(ptc, jrt, 1)) {
                int32_t un_done = tb_new_label(c);
                int32_t un_free = tc_add_slow(ptc, TJIT_SLOW_FREE_TOP, call_pos, un_done, -1, 0, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, un_free);
                tb_bind(c, un_done);
            }
        }
        x_mov_mi32(c, X_RBP, -64, 0);
        x_jmp(c, ptc->pc_labels[plan->destr_resume_pc]);
    }
    return 1;
}

/* Emit 1..4-way polymorphic conditional inline dispatch tree at call_pos! */
static int tc_emit_inlined_callee(TJitCompiler *ptc, JSContext *ctx, TJitRuntime *jrt,
                                  JSFunctionBytecode *caller_b, uint32_t call_pos, uint32_t inl_idx,
                                  uint32_t call_sz, const TJitInlineSitePlan *plan,
                                  int32_t fallback_dcs_lbl, int32_t after_call_lbl)
{
    TJitBuf *c = &ptc->code;
    int32_t fn_off =
        (plan->is_method == 2) ? -((int32_t)plan->argc + 2) * 16 : -((int32_t)plan->argc + 1) * 16;
    if (!plan->is_iife_elided) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        x_mov_ri64(c, X_RCX, jrt->bc_free_epoch);
        x_cmp64_mr(c, X_RAX, 0, X_RCX);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_cmp32_mi(c, X_R13, fn_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_mov_rm(c, X_R10, X_R13, fn_off);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
        x_jcc(c, X_CC_NE, fallback_dcs_lbl);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
    }

    for (uint32_t w = 0; w < plan->way_cnt; w++) {
        int32_t next_w = (w + 1 < plan->way_cnt) ? tb_new_label(c) : fallback_dcs_lbl;
        tc_emit_inlined_callee_way(ptc, ctx, jrt, caller_b, call_pos, inl_idx, w, call_sz,
                                   plan->argc, plan->is_method, plan, &plan->ways[w], next_w,
                                   fallback_dcs_lbl, after_call_lbl);
        if (w + 1 < plan->way_cnt)
            tb_bind(c, next_w);
    }
    return 1;
}

static void tc_prescan_inline_sites(
    JSContext *ctx, JSRuntime *rt, TJitRuntime *jrt, JSFunctionBytecode *b, const uint8_t *bc,
    uint32_t bc_len, int tier, const TJitCode *prev_jc, JSVarRef **live_var_refs, int is_coro,
    int has_loop_backedge, const uint8_t *loop_body_pcs, uint8_t *sw_visited, TJitCompiler *ptc,
    TJitInlineSitePlan *inl_plans, int16_t **p_sp_h, int *p_sp_valid, uint32_t *p_inl_plan_cnt,
    uint32_t *p_max_inl_slots, uint32_t *p_total_inl_bc, uint32_t *p_call_ic_base,
    uint16_t *p_call_ic_cnt, uint32_t *p_ctor_ic_base, uint16_t *p_ctor_ic_cnt)
{
    (void)rt;
    if ((b->func_kind == JS_FUNC_NORMAL || b->func_kind == JS_FUNC_GENERATOR) && ctx == b->realm &&
        b->stack_size <= 128 &&
        bc_len <= (is_coro ? 12288u : (has_loop_backedge ? 16384u : 6144u))) {
        (*p_sp_h) = (int16_t *)malloc(bc_len * sizeof(int16_t));
        if ((*p_sp_h)) {
            (*p_sp_valid) = 1;
            for (uint32_t i = 0; i < bc_len; i++)
                (*p_sp_h)[i] = -1;
            (*p_sp_h)[0] = 0;
            for (int pass = 0, sp_chg = 1; pass < 16 && (*p_sp_valid) && sp_chg; pass++) {
                sp_chg = 0;
                for (uint32_t p = 0; p < bc_len;) {
                    int op = bc[p];
                    int sz = tc_opcode_size(op);
                    if (sz <= 0 || p + (uint32_t)sz > bc_len) {
                        (*p_sp_valid) = 0;
                        break;
                    }
                    int32_t cur = (*p_sp_h)[p];
                    if (cur >= 0) {
                        int npop = tc_op_npop[op], npush = tc_op_npush[op];
                        if (op == OP_call || op == OP_call_constructor || op == OP_call_method ||
                            op == OP_array_from || op == OP_eval)
                            npop += (int)get_u16(bc + p + 1);
                        else if (op >= OP_call0 && op <= OP_call3)
                            npop += (op - OP_call0);
                        else if (op == OP_tail_call || op == OP_tail_call_method)
                            npop += (int)get_u16(bc + p + 1);
                        if (op == OP_gosub || op == OP_catch) {
                            int32_t gt = tc_branch_target(bc, p, op);
                            int16_t th = (int16_t)(cur + 1);
                            int16_t fh = (int16_t)(op == OP_catch ? (cur + 1) : cur);
                            if (gt >= 0 && (uint32_t)gt < bc_len) {
                                if ((*p_sp_h)[gt] < 0) {
                                    (*p_sp_h)[gt] = th;
                                    sp_chg = 1;
                                } else if ((*p_sp_h)[gt] != th) {
                                    (*p_sp_valid) = 0;
                                    break;
                                }
                            }
                            if (p + (uint32_t)sz < bc_len) {
                                if ((*p_sp_h)[p + sz] < 0) {
                                    (*p_sp_h)[p + sz] = fh;
                                    sp_chg = 1;
                                } else if ((*p_sp_h)[p + sz] != fh) {
                                    (*p_sp_valid) = 0;
                                    break;
                                }
                            }
                        } else if (op != OP_return && op != OP_return_undef &&
                                   op != OP_return_async && op != OP_throw &&
                                   op != OP_throw_error && op != OP_ret && op != OP_tail_call &&
                                   op != OP_tail_call_method) {
                            int32_t nxt = cur - npop + npush;
                            if (nxt < 0 || nxt > (int32_t)b->stack_size) {
                                (*p_sp_valid) = 0;
                                break;
                            }
                            int32_t bt = tc_branch_target(bc, p, op);
                            if (bt >= 0 && (uint32_t)bt < bc_len) {
                                if ((*p_sp_h)[bt] < 0) {
                                    (*p_sp_h)[bt] = (int16_t)nxt;
                                    sp_chg = 1;
                                } else if ((*p_sp_h)[bt] != (int16_t)nxt) {
                                    (*p_sp_valid) = 0;
                                    break;
                                }
                            }
                            if (op != OP_goto8 && op != OP_goto16 && op != OP_goto &&
                                p + (uint32_t)sz < bc_len) {
                                if ((*p_sp_h)[p + sz] < 0) {
                                    (*p_sp_h)[p + sz] = (int16_t)nxt;
                                    sp_chg = 1;
                                } else if ((*p_sp_h)[p + sz] != (int16_t)nxt) {
                                    (*p_sp_valid) = 0;
                                    break;
                                }
                            }
                        }
                    }
                    p += (uint32_t)sz;
                }
            }
            /* Scan call & constructor sites within basic blocks (Tier-1 static + Tier-2 1..4-way CallIC + C2a CtorIC) */
            uint32_t bb_start = 0;
            uint32_t ctor_inl_cnt = 0;
            for (uint32_t p = 0; (*p_sp_valid) && p < bc_len;) {
                if (tc_is_boundary(ptc->boundaries, p))
                    bb_start = p;
                int op = bc[p];
                int sz = tc_opcode_size(op);
                if (sz <= 0 || p + (uint32_t)sz > bc_len)
                    break;
                if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_call_method ||
                    op == OP_tail_call || op == OP_tail_call_method) {
                    int is_m = (op == OP_call_method || op == OP_tail_call_method);
                    uint32_t argc = (op == OP_call || is_m || op == OP_tail_call)
                                        ? get_u16(bc + p + 1)
                                        : (uint32_t)(op - OP_call0);
                    int32_t cur = (*p_sp_h)[p];
                    int inlined_here = 0;
                    int site_in_loop = ((loop_body_pcs[p >> 3] >> (p & 7u)) & 1u) != 0;
                    uint32_t site_cic_hits = 0;
                    if ((*p_inl_plan_cnt) < (has_loop_backedge ? 64u : 40u) &&
                        (*p_total_inl_bc) < 2560u && argc <= 6u &&
                        cur >= (int32_t)(argc + 1u + (is_m ? 1u : 0u))) {
                        int32_t sp_after_pop = cur - (int32_t)(argc + 1u + (is_m ? 1u : 0u));
                        JSFunctionBytecode *cands[5] = {NULL, NULL, NULL, NULL, NULL};
                        JSVarRef **cand_vrefs[5] = {NULL, NULL, NULL, NULL, NULL};
                        uint32_t cand_cnt = 0;

                        /* 1) Tier-2 runtime CallIC profile (sorted by descending hit count!) */
                        if (tier >= 2 && prev_jc && prev_jc->call_ic_cnt > 0 && jrt->call_ic_pool) {
                            TJitCallICSite *pool = (TJitCallICSite *)jrt->call_ic_pool;
                            for (uint32_t ci = 0; ci < prev_jc->call_ic_cnt; ci++) {
                                TJitCallICSite *cs = &pool[prev_jc->call_ic_base + ci];
                                if (cs->pc_off == p) {
                                    if (!cs->megamorphic && cs->count >= 1 && cs->count <= 4 &&
                                        cs->epoch == jrt->bc_free_epoch) {
                                        uint32_t idx_ord[4] = {0, 1, 2, 3};
                                        for (uint32_t a = 0; a < cs->count; a++) {
                                            for (uint32_t b2 = a + 1; b2 < cs->count; b2++) {
                                                if (cs->hits[idx_ord[b2]] > cs->hits[idx_ord[a]]) {
                                                    uint32_t t = idx_ord[a];
                                                    idx_ord[a] = idx_ord[b2];
                                                    idx_ord[b2] = t;
                                                }
                                            }
                                        }
                                        (void)site_cic_hits;
                                        int max_clen = (cs->count == 1)   ? 140
                                                       : (cs->count == 2) ? 84
                                                       : (cs->count == 3) ? 64
                                                                          : 48;
                                        for (uint32_t a = 0; a < cs->count; a++) {
                                            JSFunctionBytecode *tcb =
                                                tjit_cic_target_bc(cs->targets[idx_ord[a]]);
                                            if (tcb && tcb->byte_code_len <= max_clen)
                                                cands[cand_cnt++] = tcb;
                                        }
                                    }
                                    break;
                                }
                            }
                        }

                        /* 2) Static intra-BB resolution (works at Tier-1 and merges initial closure target at Tier-2!) */
                        int cand_from_vref = 0;
                        int cand_iife_elide = 0;
                        uint32_t cand_fc_pos = 0;
                        JSVarRef *iife_tmp_vrefs[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
                        if (cand_cnt == 0 || (tier >= 2 && cand_cnt < 4)) {
                            int32_t want_fn_sp = cur - (int32_t)argc - 1;
                            uint32_t fn_push_pos = UINT32_MAX;
                            for (uint32_t q = bb_start; q < p;) {
                                int qop = bc[q], qsz = tc_opcode_size(qop);
                                if (qsz <= 0)
                                    break;
                                if ((*p_sp_h)[q] == want_fn_sp &&
                                    (*p_sp_h)[q + qsz] == want_fn_sp + 1)
                                    fn_push_pos = q;
                                else if ((*p_sp_h)[q + qsz] <= want_fn_sp)
                                    fn_push_pos = UINT32_MAX;
                                q += (uint32_t)qsz;
                            }
                            JSObject *cand_fn = NULL;
                            if (fn_push_pos < p) {
                                int fop = bc[fn_push_pos];
                                if (!is_m &&
                                    ((fop >= OP_get_var_ref0 && fop <= OP_get_var_ref3) ||
                                     fop == OP_get_var_ref || fop == OP_get_var_ref_check)) {
                                    uint32_t vr = (fop >= OP_get_var_ref0 && fop <= OP_get_var_ref3)
                                                      ? (uint32_t)(fop - OP_get_var_ref0)
                                                      : get_u16(bc + fn_push_pos + 1);
                                    if (live_var_refs && vr < (uint32_t)b->closure_var_count &&
                                        live_var_refs[vr]) {
                                        JSValue fv = *live_var_refs[vr]->pvalue;
                                        if (JS_VALUE_GET_TAG(fv) == JS_TAG_OBJECT) {
                                            cand_fn = JS_VALUE_GET_OBJ(fv);
                                            cand_from_vref = 1;
                                        }
                                    }
                                } else if (!is_m &&
                                           (fop == OP_get_var || fop == OP_get_var_undef)) {
                                    JSAtom fn_atom = (JSAtom)get_u32(bc + fn_push_pos + 1);
                                    if (JS_IsObject(ctx->global_var_obj)) {
                                        JSObject *gvobj = JS_VALUE_GET_OBJ(ctx->global_var_obj);
                                        JSProperty *gvpr = NULL;
                                        JSShapeProperty *gvprs =
                                            gvobj->is_exotic
                                                ? NULL
                                                : find_own_property(&gvpr, gvobj, fn_atom);
                                        if (gvprs) {
                                            JSValue fvv =
                                                ((gvprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)
                                                    ? gvpr->u.value
                                                    : (((gvprs->flags & JS_PROP_TMASK) ==
                                                            JS_PROP_VARREF &&
                                                        gvpr->u.var_ref && gvpr->u.var_ref->pvalue)
                                                           ? *gvpr->u.var_ref->pvalue
                                                           : JS_UNINITIALIZED);
                                            if (JS_VALUE_GET_TAG(fvv) == JS_TAG_OBJECT)
                                                cand_fn = JS_VALUE_GET_OBJ(fvv);
                                        }
                                    }
                                    if (!cand_fn && JS_IsObject(ctx->global_obj)) {
                                        JSObject *gobj = JS_VALUE_GET_OBJ(ctx->global_obj);
                                        JSProperty *gpr = NULL;
                                        JSShapeProperty *gprs =
                                            gobj->is_exotic
                                                ? NULL
                                                : find_own_property(&gpr, gobj, fn_atom);
                                        if (gprs &&
                                            (gprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                            JS_VALUE_GET_TAG(gpr->u.value) == JS_TAG_OBJECT)
                                            cand_fn = JS_VALUE_GET_OBJ(gpr->u.value);
                                    }
                                } else if (!is_m && !is_coro && tier >= 2 && op != OP_tail_call &&
                                           op != OP_tail_call_method &&
                                           (fop == OP_fclosure8 || fop == OP_fclosure) &&
                                           b->cpool) {
                                    uint32_t fsz = (fop == OP_fclosure8) ? 2u : 5u;
                                    uint32_t fidx = (fop == OP_fclosure8)
                                                        ? bc[fn_push_pos + 1u]
                                                        : get_u32(bc + fn_push_pos + 1u);
                                    if (fidx < (uint32_t)b->cpool_count &&
                                        JS_VALUE_GET_TAG(b->cpool[fidx]) ==
                                            JS_TAG_FUNCTION_BYTECODE) {
                                        JSFunctionBytecode *icb =
                                            (JSFunctionBytecode *)JS_VALUE_GET_PTR(b->cpool[fidx]);
                                        int vrs_ok = (icb && icb->closure_var_count <= 6 &&
                                                      (cand_cnt == 0u ||
                                                       (cand_cnt == 1u && cands[0] == icb)));
                                        for (int vk = 0; vrs_ok && vk < icb->closure_var_count;
                                             vk++) {
                                            if (icb->closure_var[vk].closure_type !=
                                                    JS_CLOSURE_REF ||
                                                !live_var_refs ||
                                                icb->closure_var[vk].var_idx >=
                                                    b->closure_var_count ||
                                                !live_var_refs[icb->closure_var[vk].var_idx])
                                                vrs_ok = 0;
                                            else
                                                iife_tmp_vrefs[vk] =
                                                    live_var_refs[icb->closure_var[vk].var_idx];
                                        }
                                        if (vrs_ok) {
                                            int pure_span = 1;
                                            int rel_sp = 0;
                                            for (uint32_t q = fn_push_pos + fsz; q < p;) {
                                                if (tc_is_boundary(ptc->boundaries, q)) {
                                                    pure_span = 0;
                                                    break;
                                                }
                                                int qop = bc[q], qsz = tc_opcode_size(qop), dlt = 0;
                                                if (qsz <= 0 ||
                                                    !tc_is_pure_nondeopt_arg_push(qop, &dlt) ||
                                                    (qop == OP_get_field && rel_sp < 1)) {
                                                    pure_span = 0;
                                                    break;
                                                }
                                                rel_sp += dlt;
                                                if (rel_sp < 0 || rel_sp > 6) {
                                                    pure_span = 0;
                                                    break;
                                                }
                                                q += (uint32_t)qsz;
                                            }
                                            if (pure_span && rel_sp == (int)argc) {
                                                for (uint32_t s0 = 0; s0 < bc_len;) {
                                                    int sop = bc[s0], ssz = tc_opcode_size(sop);
                                                    if (ssz <= 0) {
                                                        pure_span = 0;
                                                        break;
                                                    }
                                                    int32_t bt = tc_branch_target(bc, s0, sop);
                                                    if (bt > (int32_t)fn_push_pos &&
                                                        (uint32_t)bt <= p) {
                                                        pure_span = 0;
                                                        break;
                                                    }
                                                    s0 += (uint32_t)ssz;
                                                }
                                            } else {
                                                pure_span = 0;
                                            }
                                            for (uint32_t ei = 0;
                                                 pure_span && ei < (*p_inl_plan_cnt); ei++) {
                                                if ((inl_plans[ei].is_iife_elided &&
                                                     inl_plans[ei].fclosure_pos == fn_push_pos) ||
                                                    (inl_plans[ei].destr_cnt > 0 &&
                                                     inl_plans[ei].destr_resume_pc > fn_push_pos &&
                                                     inl_plans[ei].destr_resume_pc <= p))
                                                    pure_span = 0;
                                            }
                                            if (pure_span) {
                                                cands[0] = icb;
                                                cand_vrefs[0] = iife_tmp_vrefs;
                                                cand_cnt = 1u;
                                                cand_iife_elide = 1;
                                                cand_fc_pos = fn_push_pos;
                                            }
                                        }
                                    }
                                } else if (is_m && fop == OP_get_field2) {
#ifdef QJS_PROPERTY_IC
                                    uint32_t matom = get_u32(bc + fn_push_pos + 1);
                                    JSPropertyIC *pre_ic = js_property_ic_is_ptr(b->property_ic)
                                                               ? b->property_ic
                                                               : NULL;
                                    if (pre_ic && (fn_push_pos >> 2) < pre_ic->map_count) {
                                        JSPropertyICSite *ms = pre_ic->map[fn_push_pos >> 2];
                                        if (tjit_ic_is_site_ptr(ms) && !ms->megamorphic) {
                                            if (ms->primary.kind == JS_IC_PROTO &&
                                                ms->primary.holder) {
                                                JSValue mv =
                                                    ms->primary.holder->prop[ms->primary.slot]
                                                        .u.value;
                                                if (JS_VALUE_GET_TAG(mv) == JS_TAG_OBJECT) {
                                                    JSObject *mo = JS_VALUE_GET_OBJ(mv);
                                                    if (mo->class_id ==
                                                        JS_CLASS_BYTECODE_FUNCTION) {
                                                        JSFunctionBytecode *mcb0 =
                                                            mo->u.func.function_bytecode;
                                                        int dup_cb0 = 0;
                                                        for (uint32_t d = 0; d < cand_cnt; d++) {
                                                            if (cands[d] == mcb0) {
                                                                if (!cand_vrefs[d])
                                                                    cand_vrefs[d] =
                                                                        mo->u.func.var_refs;
                                                                dup_cb0 = 1;
                                                            }
                                                        }
                                                        if (!dup_cb0 && cand_cnt < 5) {
                                                            cand_vrefs[cand_cnt] =
                                                                mo->u.func.var_refs;
                                                            cands[cand_cnt++] = mcb0;
                                                        }
                                                    }
                                                }
                                            }
                                            if (ms->count >= 2 && ms->count <= 4 && ms->secondary) {
                                                for (uint32_t sk = 0;
                                                     sk < (uint32_t)(ms->count - 1) && cand_cnt < 4;
                                                     sk++) {
                                                    if (ms->secondary[sk].kind == JS_IC_PROTO &&
                                                        ms->secondary[sk].holder) {
                                                        JSValue sv =
                                                            ms->secondary[sk]
                                                                .holder
                                                                ->prop[ms->secondary[sk].slot]
                                                                .u.value;
                                                        if (JS_VALUE_GET_TAG(sv) == JS_TAG_OBJECT) {
                                                            JSObject *so = JS_VALUE_GET_OBJ(sv);
                                                            if (so->class_id ==
                                                                JS_CLASS_BYTECODE_FUNCTION) {
                                                                JSFunctionBytecode *scb =
                                                                    so->u.func.function_bytecode;
                                                                int dup_cb = 0;
                                                                for (uint32_t d = 0; d < cand_cnt;
                                                                     d++) {
                                                                    if (cands[d] == scb) {
                                                                        if (!cand_vrefs[d])
                                                                            cand_vrefs[d] =
                                                                                so->u.func.var_refs;
                                                                        dup_cb = 1;
                                                                    }
                                                                }
                                                                if (!dup_cb && cand_cnt < 5) {
                                                                    cand_vrefs[cand_cnt] =
                                                                        so->u.func.var_refs;
                                                                    cands[cand_cnt++] = scb;
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    if (cand_cnt == 0 && !cand_fn && live_var_refs &&
                                        fn_push_pos > bb_start) {
                                        uint32_t rq = bb_start;
                                        JSObject *cur_obj = NULL;
                                        while (rq < fn_push_pos) {
                                            int rop = bc[rq], rsz = tc_opcode_size(rop);
                                            if ((*p_sp_h)[rq] == want_fn_sp - 1 &&
                                                ((rop >= OP_get_var_ref0 &&
                                                  rop <= OP_get_var_ref3) ||
                                                 rop == OP_get_var_ref ||
                                                 rop == OP_get_var_ref_check)) {
                                                uint32_t vr =
                                                    (rop >= OP_get_var_ref0 &&
                                                     rop <= OP_get_var_ref3)
                                                        ? (uint32_t)(rop - OP_get_var_ref0)
                                                        : get_u16(bc + rq + 1);
                                                if (vr < (uint32_t)b->closure_var_count &&
                                                    live_var_refs[vr] &&
                                                    JS_VALUE_GET_TAG(*live_var_refs[vr]->pvalue) ==
                                                        JS_TAG_OBJECT)
                                                    cur_obj = JS_VALUE_GET_OBJ(
                                                        *live_var_refs[vr]->pvalue);
                                                else
                                                    cur_obj = NULL;
                                            } else if (cur_obj && (*p_sp_h)[rq] == want_fn_sp &&
                                                       rop == OP_get_field && !cur_obj->is_exotic) {
                                                JSProperty *pr = NULL;
                                                JSShapeProperty *prs = find_own_property(
                                                    &pr, cur_obj, (JSAtom)get_u32(bc + rq + 1));
                                                if (prs &&
                                                    (prs->flags & JS_PROP_TMASK) ==
                                                        JS_PROP_NORMAL &&
                                                    JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT)
                                                    cur_obj = JS_VALUE_GET_OBJ(pr->u.value);
                                                else
                                                    cur_obj = NULL;
                                            } else if ((*p_sp_h)[rq] < want_fn_sp) {
                                                cur_obj = NULL;
                                            }
                                            rq += (uint32_t)rsz;
                                        }
                                        if (cur_obj && !cur_obj->is_exotic) {
                                            JSProperty *pr = NULL;
                                            JSShapeProperty *prs =
                                                find_own_property(&pr, cur_obj, (JSAtom)matom);
                                            if (prs &&
                                                (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                                JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT)
                                                cand_fn = JS_VALUE_GET_OBJ(pr->u.value);
                                        }
                                    }
#endif
                                }
                            }
                            if (cand_fn && cand_fn->class_id == JS_CLASS_BYTECODE_FUNCTION) {
                                JSFunctionBytecode *scb = cand_fn->u.func.function_bytecode;
                                int found_dup = 0;
                                for (uint32_t d = 0; d < cand_cnt; d++) {
                                    if (cands[d] == scb) {
                                        if (!cand_vrefs[d])
                                            cand_vrefs[d] = cand_fn->u.func.var_refs;
                                        found_dup = 1;
                                    }
                                }
                                if (!found_dup) {
                                    if (cand_cnt == 0) {
                                        cand_vrefs[cand_cnt] = cand_fn->u.func.var_refs;
                                        cands[cand_cnt++] = scb;
                                    } else if (cand_cnt < 5 && cand_from_vref && scb &&
                                               scb->byte_code_len <= 84) {
                                        int all_fit84 = 1;
                                        for (uint32_t d = 0; d < cand_cnt && all_fit84; d++) {
                                            if (!cands[d] || cands[d]->byte_code_len > 84)
                                                all_fit84 = 0;
                                        }
                                        if (all_fit84) {
                                            cand_vrefs[cand_cnt] = cand_fn->u.func.var_refs;
                                            cands[cand_cnt++] = scb;
                                        }
                                    }
                                }
                            }
                        }

                        if (cand_cnt > 0) {
                            TJitInlineSitePlan tmp_pl;
                            memset(&tmp_pl, 0, sizeof(tmp_pl));
                            tmp_pl.call_pos = p;
                            tmp_pl.argc = (uint16_t)argc;
                            tmp_pl.is_method = (uint8_t)is_m;
                            uint32_t added_bc = 0;
                            uint32_t norm_cap = has_loop_backedge ? 2560u : 768u;
                            (void)site_in_loop;
                            for (uint32_t ci = 0; ci < cand_cnt && tmp_pl.way_cnt < 4; ci++) {
                                JSFunctionBytecode *cb = cands[ci];
                                uint8_t cb_uth = 0;
                                uint32_t max_cb_len =
                                    (cand_cnt == 1u)
                                        ? ((site_in_loop && b->closure_var_count > 0) ? 180u : 140u)
                                        : 84u;
                                if ((*p_total_inl_bc) + added_bc + (uint32_t)cb->byte_code_len <=
                                        norm_cap &&
                                    tc_is_general_inlineable_callee_vrefs(
                                        ctx, b, cb, cand_vrefs[ci], is_m, argc, sp_after_pop,
                                        max_cb_len, &cb_uth) &&
                                    (!cand_iife_elide || !cb_uth || cb->is_strict_mode)) {
                                    TJitInlineWay *wy = &tmp_pl.ways[tmp_pl.way_cnt++];
                                    wy->cb = cb;
                                    wy->cb_vrefs = cand_iife_elide ? NULL : cand_vrefs[ci];
                                    wy->cb_uses_this = cb_uth;
                                    uint8_t ns = (uint8_t)(cb->arg_count + cb->var_count);
                                    wy->this_slot = cb_uth ? ns++ : 0;
                                    wy->keep_fn_slot =
                                        (!cand_iife_elide && cb->closure_var_count > 0) ? ns++ : 0;
                                    if (cand_iife_elide) {
                                        tmp_pl.is_iife_elided = 1;
                                        tmp_pl.fclosure_pos = cand_fc_pos;
                                    }
                                    wy->nslots = ns;
                                    if (ns > (*p_max_inl_slots))
                                        (*p_max_inl_slots) = ns;
                                    added_bc += (uint32_t)cb->byte_code_len;
                                }
                            }
                            /* G8-7: Zero-Allocation Scalar-Replaced Object-Literal Return Destructuring! */
                            if (tmp_pl.way_cnt == 0 && cand_cnt == 1u && !cand_iife_elide &&
                                op != OP_tail_call && op != OP_tail_call_method &&
                                !ptc->has_mapped_args && ptc->aliased_loc_mask == 0 &&
                                !ptc->has_high_loc_alias) {
                                JSFunctionBytecode *cb = cands[0];
                                TJitInlineWay sro_wy;
                                memset(&sro_wy, 0, sizeof(sro_wy));
                                if ((*p_total_inl_bc) + (uint32_t)cb->byte_code_len <= 2560u &&
                                    tc_scan_caller_sro_destr(b, bc, bc_len, p + (uint32_t)sz,
                                                             &tmp_pl) &&
                                    tc_scan_sro_callee(ctx, b, cb, is_m, argc, sp_after_pop, 140u,
                                                       &sro_wy)) {
                                    int all_present = 1;
                                    for (uint8_t m = 0; m < tmp_pl.destr_cnt; m++) {
                                        int found_a = 0;
                                        for (uint8_t k = 0; k < sro_wy.sro_cnt; k++) {
                                            if (sro_wy.sro_atoms[k] == tmp_pl.destr_atoms[m]) {
                                                found_a = 1;
                                                break;
                                            }
                                        }
                                        if (!found_a) {
                                            all_present = 0;
                                            break;
                                        }
                                    }
                                    if (all_present) {
                                        sro_wy.cb = cb;
                                        sro_wy.cb_vrefs = cand_vrefs[0];
                                        uint8_t ns = (uint8_t)(cb->arg_count + cb->var_count);
                                        sro_wy.this_slot = sro_wy.cb_uses_this ? ns++ : 0;
                                        sro_wy.keep_fn_slot =
                                            (cb->closure_var_count > 0) ? ns++ : 0;
                                        sro_wy.nslots = ns;
                                        uint8_t need_sl =
                                            (ns > sro_wy.sro_cnt) ? ns : sro_wy.sro_cnt;
                                        if (need_sl > (*p_max_inl_slots))
                                            (*p_max_inl_slots) = need_sl;
                                        uint32_t rpc = tmp_pl.destr_resume_pc;
                                        ptc->boundaries[rpc >> 3] |= (uint8_t)(1u << (rpc & 7u));
                                        if (ptc->pc_labels[rpc] < 0)
                                            ptc->pc_labels[rpc] = tb_new_label(&ptc->code);
                                        tmp_pl.ways[tmp_pl.way_cnt++] = sro_wy;
                                        added_bc = (uint32_t)cb->byte_code_len;
                                    } else {
                                        tmp_pl.destr_cnt = 0;
                                    }
                                } else {
                                    tmp_pl.destr_cnt = 0;
                                }
                            }
                            if (tmp_pl.way_cnt > 0) {
                                tmp_pl.from_vref =
                                    (uint8_t)(tier == 1 && b->byte_code_len <= 96u &&
                                              cand_from_vref && tmp_pl.destr_cnt == 0 &&
                                              (b->func_kind == JS_FUNC_NORMAL ||
                                               b->func_kind == JS_FUNC_GENERATOR));
                                inl_plans[(*p_inl_plan_cnt)++] = tmp_pl;
                                (*p_total_inl_bc) += added_bc;
                                inlined_here = tmp_pl.from_vref ? 2 : 1;
                            }
                        }
                    }
                    /* Tier-1: allocate a runtime CallIC slot for unresolved call sites (and closure-vref fallback)! */
                    if ((inlined_here == 0 || inlined_here == 2) && tier == 1 && argc <= 8u &&
                        (*p_call_ic_cnt) < (has_loop_backedge ? 64u : 32u)) {
                        if (!jrt->call_ic_pool)
                            jrt->call_ic_pool =
                                calloc(TJIT_CALL_IC_POOL_MAX, sizeof(TJitCallICSite));
                        if (jrt->call_ic_pool && jrt->call_ic_pool_next < TJIT_CALL_IC_POOL_MAX) {
                            uint32_t idx_c = jrt->call_ic_pool_next++;
                            if ((*p_call_ic_cnt) == 0)
                                (*p_call_ic_base) = idx_c;
                            TJitCallICSite *cs = &((TJitCallICSite *)jrt->call_ic_pool)[idx_c];
                            cs->pc_off = p;
                            cs->count = 0;
                            cs->megamorphic = 0;
                            cs->epoch = jrt->bc_free_epoch;
                            (*p_call_ic_cnt)++;
                        }
                    }
                } else if (tier >= 2 && op == OP_call_constructor && ctor_inl_cnt < 4u &&
                           (*p_inl_plan_cnt) < (has_loop_backedge ? 64u : 40u) &&
                           (*p_total_inl_bc) < 2560u) {
                    uint32_t argc = get_u16(bc + p + 1);
                    int32_t cur = (*p_sp_h)[p];
                    if (argc <= 6u && cur >= (int32_t)(argc + 2u) && prev_jc &&
                        prev_jc->ctor_ic_cnt > 0 && jrt && jrt->ctor_pool &&
                        ctx->rt->property_ic_epoch != 0) {
                        const TJitCtorCache *cpool = (const TJitCtorCache *)jrt->ctor_pool;
                        const TJitCtorCache *cc = NULL;
                        for (uint32_t ck = 0; ck < prev_jc->ctor_ic_cnt; ck++) {
                            if (cpool[prev_jc->ctor_ic_base + ck].pc_off == p) {
                                cc = &cpool[prev_jc->ctor_ic_base + ck];
                                break;
                            }
                        }
                        if (cc && !tc_can_inline_bp_ctor(ctx, cc, argc) && cc->bp_state == 1 &&
                            !cc->bp_has_ext && cc->final_epoch == ctx->rt->property_ic_epoch &&
                            cc->final_cnt >= 1 && cc->final_shapes[0] != NULL &&
                            cc->final_nt_shapes[0] != NULL && cc->final_protos[0] != NULL &&
                            cc->bp_cb != NULL) {
                            JSShape *fsh = cc->final_shapes[0];
                            uint32_t need_cap = cc->final_caps[0] > (uint32_t)fsh->prop_size
                                                    ? cc->final_caps[0]
                                                    : (uint32_t)fsh->prop_size;
                            uint8_t cb_uth = 0;
                            if (need_cap <= 28u && fsh->prop_count >= 0 && fsh->prop_count <= 16 &&
                                (*p_total_inl_bc) + (uint32_t)cc->bp_cb->byte_code_len <=
                                    (has_loop_backedge ? 2560u : 896u) &&
                                tc_is_general_inlineable_callee_vrefs(
                                    ctx, b, cc->bp_cb, NULL, 2, argc, cur - (int32_t)(argc + 2u),
                                    112u, &cb_uth)) {
                                TJitInlineSitePlan tmp_pl;
                                memset(&tmp_pl, 0, sizeof(tmp_pl));
                                tmp_pl.call_pos = p;
                                tmp_pl.argc = (uint16_t)argc;
                                tmp_pl.is_method = 2;
                                tmp_pl.ctor_cc = cc;
                                JSVarRef **ctor_vrefs = NULL;
                                {
                                    int32_t want_fn_sp = cur - (int32_t)argc - 2;
                                    uint32_t fn_ppos = UINT32_MAX;
                                    for (uint32_t q = bb_start; q < p;) {
                                        int qop = bc[q], qsz = tc_opcode_size(qop);
                                        if (qsz <= 0)
                                            break;
                                        if ((*p_sp_h)[q] == want_fn_sp &&
                                            (*p_sp_h)[q + qsz] == want_fn_sp + 1)
                                            fn_ppos = q;
                                        else if ((*p_sp_h)[q + qsz] <= want_fn_sp)
                                            fn_ppos = UINT32_MAX;
                                        q += (uint32_t)qsz;
                                    }
                                    if (fn_ppos < p && live_var_refs) {
                                        int fop = bc[fn_ppos];
                                        if ((fop >= OP_get_var_ref0 && fop <= OP_get_var_ref3) ||
                                            fop == OP_get_var_ref || fop == OP_get_var_ref_check) {
                                            uint32_t vr =
                                                (fop >= OP_get_var_ref0 && fop <= OP_get_var_ref3)
                                                    ? (uint32_t)(fop - OP_get_var_ref0)
                                                    : get_u16(bc + fn_ppos + 1);
                                            if (vr < (uint32_t)b->closure_var_count &&
                                                live_var_refs[vr] &&
                                                JS_VALUE_GET_TAG(*live_var_refs[vr]->pvalue) ==
                                                    JS_TAG_OBJECT) {
                                                JSObject *cfo =
                                                    JS_VALUE_GET_OBJ(*live_var_refs[vr]->pvalue);
                                                if (cfo->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                                                    cfo->u.func.function_bytecode == cc->bp_cb)
                                                    ctor_vrefs = cfo->u.func.var_refs;
                                            }
                                        }
                                    }
                                }
                                TJitInlineWay *wy = &tmp_pl.ways[tmp_pl.way_cnt++];
                                wy->cb = cc->bp_cb;
                                wy->cb_vrefs = ctor_vrefs;
                                wy->cb_uses_this = 1;
                                uint8_t ns = (uint8_t)(cc->bp_cb->arg_count + cc->bp_cb->var_count);
                                wy->this_slot = ns++;
                                wy->keep_fn_slot = (cc->bp_cb->closure_var_count > 0) ? ns++ : 0;
                                wy->nslots = ns;
                                if (ns > (*p_max_inl_slots))
                                    (*p_max_inl_slots) = ns;
                                inl_plans[(*p_inl_plan_cnt)++] = tmp_pl;
                                (*p_total_inl_bc) += (uint32_t)cc->bp_cb->byte_code_len;
                                ctor_inl_cnt++;
                            }
                        }
                    }
                }
                if (tc_branch_target(bc, p, op) >= 0)
                    bb_start = p + (uint32_t)sz;
                p += (uint32_t)sz;
            }
            /* (*p_sp_h) retained until after ic_slab for DFG-Lite v2 */
        }
    }
}
