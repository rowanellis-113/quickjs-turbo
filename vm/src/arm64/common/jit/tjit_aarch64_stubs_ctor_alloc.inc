/* QuickJS-Turbo AArch64 Stubs: Constructor, Object Literal & Array Alloc */
static uint8_t *tjit_a64_ensure_direct_ctor_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->direct_ctor_stub)
        return jrt->direct_ctor_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    const int32_t CTOR_FRAME = 1024;
    const int32_t OFF_STACK = 16;      /* 16 slots = 256B */
    const int32_t OFF_VAR = 272;       /* 24 slots = 384B */
    const int32_t OFF_CST = 752;       /* [656..751] = 96B reserved lazy JSStackFrame */
    const int32_t OFF_ARGC = 912;      /* OFF_CST + 160 */
    const int32_t OFF_ARGV = 920;      /* OFF_CST + 168 */
    const int32_t OFF_P = 928;         /* OFF_CST + 176 */
    const int32_t OFF_CALLER_ST = 936; /* OFF_CST + 184 (mandatory for tjit_lazy_init_leaf_sf) */
    const int32_t OFF_CALLER_PC = 944; /* OFF_CST + 192 (mandatory for tjit_lazy_init_leaf_sf) */
    const int32_t OFF_CB = 952;
    const int32_t OFF_JC = 960;
    const int32_t OFF_THIS = 968;
    const int32_t OFF_CALLEE = 976;
    const int32_t OFF_IS_WRAP = 984;    /* uint32_t */
    const int32_t OFF_IS_DERIVED = 988; /* uint32_t */
    const int32_t OFF_CACHE = 992;
    const int32_t OFF_NT = 1000;
    const int32_t OFF_NDEC = 1008; /* uint32_t slots in OFF_VAR to decref */

    int32_t try_wrap_lbl = tb_new_label(c);
    int32_t common_chk_lbl = tb_new_label(c);
    int32_t free_var_done = tb_new_label(c);
    int32_t free_var_cold = tb_new_label(c);
    int32_t free_args_done = tb_new_label(c);
    int32_t free_args_cold = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);
    int32_t alloc_exc_lbl = tb_new_label(c);
    int32_t slow_lbl = tb_new_label(c);
    int32_t ctor_after_t2 = tb_new_label(c);
    int32_t ctor_t2_tramp = tb_new_label(c);
    int32_t wrap_after_t2 = tb_new_label(c);
    int32_t wrap_t2_tramp = tb_new_label(c);

    a64_bti_c(c);
    /* X9 = call_argv = X21 - (W1 << 4), X5 = caller_pc = X25 + W3 */
    a64_uxtw(c, A64_X9, A64_X1);
    a64_lsl_ri(c, 1, A64_X9, A64_X9, 4);
    a64_sub_rr(c, 1, A64_X9, A64_TJIT_SP, A64_X9);
    a64_uxtw(c, A64_X5, A64_X3);
    a64_add_rr(c, 1, A64_X5, A64_TJIT_BC, A64_X5);

#ifdef QJS_DEBUGGER
    {
        int32_t dbg_ok = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
        a64_cbz_lbl(c, 1, A64_X12, dbg_ok);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
        a64_cbnz_lbl(c, 1, A64_X13, slow_lbl);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
        a64_cbz_lbl(c, 1, A64_X13, dbg_ok);
        a64_ldrb(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
        a64_cbnz_lbl(c, 0, A64_X13, slow_lbl);
        tb_bind_label(c, dbg_ok);
    }
#endif

    /* Verify call_argv[-2] (func_obj) and call_argv[-1] (new_target) are JS_TAG_OBJECT */
    a64_ldp_jsval(c, A64_X10, A64_X12, A64_X9, -32); /* X10 = p */
    a64_cmn_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldp_jsval(c, A64_X6, A64_X13, A64_X9, -16); /* X6 = nt_obj */
    a64_cmn_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));

    /* Fast Path A: Pooled `new Array(...)` when func_obj == new_target == Array */
    {
        int32_t not_c_ctor = tb_new_label(c);
        int32_t na_exc = tb_new_label(c);
        int32_t na_miss = tb_new_label(c);
        a64_cmp_rr(c, 1, A64_X6, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, not_c_ctor);
        a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, not_c_ctor);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        int32_t c_try_prom = tb_new_label(c);
        int32_t c_try_map = tb_new_label(c), c_do_call = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)js_array_constructor);
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, c_try_prom);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)tjit_asm_new_array);
        a64_b_lbl(c, c_do_call);

        tb_bind_label(c, c_try_prom);
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)js_promise_constructor);
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, c_try_map);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)tjit_asm_new_promise);
        a64_b_lbl(c, c_do_call);

        tb_bind_label(c, c_try_map);
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)js_map_constructor);
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)tjit_asm_new_map_set);

        tb_bind_label(c, c_do_call);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -48);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str64(c, A64_X2, A64_SP, 24);
        a64_stp64(c, A64_X5, A64_X9, A64_SP, 32);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_mov_rr(c, 0, A64_X2, A64_X1);
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_blr(c, A64_X14);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr64(c, A64_X2, A64_SP, 24);
        a64_ldp64(c, A64_X5, A64_X9, A64_SP, 32);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 48);

        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, na_miss);
        a64_b_cond_lbl(c, A64_CC_GT, na_exc);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
        a64_ret(c);
        tb_bind_label(c, na_exc);
        a64_mov_ri32(c, A64_X0, 1);
        a64_ret(c);
        tb_bind_label(c, na_miss);
        a64_b_lbl(c, slow_lbl);

        tb_bind_label(c, not_c_ctor);
    }

    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    {
        int32_t nt_diff = tb_new_label(c), nt_ok = tb_new_label(c);
        a64_ldrb(c, A64_X12, A64_X10, (int64_t)bf->obj_ctor_off);
        a64_mov_ri32(c, A64_X13, bf->obj_ctor_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
        a64_cmp_rr(c, 1, A64_X6, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_b_lbl(c, nt_ok);

        tb_bind_label(c, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_ldr32(c, A64_X12, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_ldrb(c, A64_X12, A64_X6, (int64_t)bf->obj_ctor_off);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
        a64_ldrb(c, A64_X12, A64_X6, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X13, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        tb_bind_label(c, nt_ok);
    }

    /* X11 = cb = p->u.func.function_bytecode */
    a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));

    /* Fast Path B: Zero-frame complete boilerplate constructor (cache->bp_complete == 1) */
    {
        int32_t not_bp_comp = tb_new_label(c);
        int32_t bp_exc = tb_new_label(c);
        a64_cbz_lbl(c, 1, A64_X2, not_bp_comp);
        a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_complete));
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_NE, not_bp_comp);
        a64_ldr64(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_cb));
        a64_cmp_rr(c, 1, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_NE, not_bp_comp);

        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -80);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str64(c, A64_X2, A64_SP, 24);
        a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_str64(c, A64_X11, A64_SP, 64);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_mov_rr(c, 1, A64_X3, A64_X2);
        a64_mov_rr(c, 0, A64_X2, A64_X1);
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_complete_ctor);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr64(c, A64_X2, A64_SP, 24);
        a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_ldr64(c, A64_X11, A64_SP, 64);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 80);

        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, not_bp_comp);
        a64_b_cond_lbl(c, A64_CC_GT, bp_exc);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
        a64_ret(c);
        tb_bind_label(c, bp_exc);
        a64_mov_ri32(c, A64_X0, 1);
        a64_ret(c);

        tb_bind_label(c, not_bp_comp);
    }

    /* Fast Path C: Direct BLR into compiled constructor jc->entry (or 21B Class.create wrapper) */
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, try_wrap_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, try_wrap_lbl);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, ctor_t2_tramp);
    tb_bind_label(c, ctor_after_t2);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_mov_ri32(c, A64_X13, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_cmp_ri(c, 0, A64_X12, TJIT_FLAG_FAST_CALL);
    a64_b_cond_lbl(c, A64_CC_NE, try_wrap_lbl);
    a64_mov_rr(c, 1, A64_X7, A64_X10); /* X7 = callee = p */
    a64_b_lbl(c, common_chk_lbl);

    /* 21-byte Class.create() wrapper forwarding */
    tb_bind_label(c, try_wrap_lbl);
    a64_cmp_rr(c, 1, A64_X6, A64_X10);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_cbz_lbl(c, 1, A64_X2, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, wrap_cb));
    a64_cmp_rr(c, 1, A64_X12, A64_X11);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, property_ic_epoch));
    a64_cbz_lbl(c, 1, A64_X12, slow_lbl);
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_epoch));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, ctor_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    /* proto = p->prop[cache->proto_slot] */
    a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, proto_slot));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X13, 4);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X12, 0);
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, proto_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    /* ifo = proto->prop[cache->init_slot] */
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_slot));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X13, 4);
    a64_ldp_jsval(c, A64_X7, A64_X15, A64_X12, 0); /* X7 = ifo */
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_fn_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldrh(c, A64_X12, A64_X7, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X12, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    /* Verify Function.prototype.apply unchanged */
    a64_ldr64(c, A64_X14, A64_TJIT_CTX, (int64_t)offsetof(JSContext, function_proto));
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, fproto_shape));
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, apply_slot));
    a64_add_ext64(c, A64_X12, A64_X12, A64_X13, 4);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X12, 0);
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, cached_apply_fn));
    a64_cmp_rr(c, 1, A64_X14, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldr64(c, A64_X11, A64_X7, (int64_t)offsetof(JSObject, u.func.function_bytecode));
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, wrap_t2_tramp);
    tb_bind_label(c, wrap_after_t2);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_mov_ri32(c, A64_X13, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_cmp_ri(c, 0, A64_X12, TJIT_FLAG_FAST_CALL);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

    /* Common eligibility checks: X10 = p, X6 = nt_obj, X7 = callee (p or ifo), X11 = cb, X8 = jc */
    tb_bind_label(c, common_chk_lbl);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_tbnz_lbl(c, A64_X12, 3, slow_lbl); /* TJIT_FLAG_HAS_FCLOSURE == 8 (bit 3) */
    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
    a64_cmp_ri(c, 0, A64_X13, 24);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    {
        int32_t need_copy = tb_new_label(c), copy_ok = tb_new_label(c);
        a64_ldrh(c, A64_X14, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X14);
        a64_b_cond_lbl(c, A64_CC_LO, need_copy);
        a64_cmp_rr(c, 1, A64_X7, A64_X10);
        a64_b_cond_lbl(c, A64_CC_EQ, copy_ok);
        a64_tbnz_lbl(c, A64_X12, 4, copy_ok); /* TJIT_FLAG_NO_PUT_ARG == 16 (bit 4) */
        tb_bind_label(c, need_copy);
        a64_add_rr(c, 0, A64_X15, A64_X13, A64_X14);
        a64_cmp_ri(c, 0, A64_X15, 24);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
        tb_bind_label(c, copy_ok);
    }
    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, stack_size));
    a64_cmp_ri(c, 0, A64_X13, 16);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
    a64_cmp_rr(c, 1, A64_X13, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

    /* Stack limit + interrupt_counter check */
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_add_ri(c, 1, A64_X12, A64_X12, 3072 * TJIT_STACK_MARGIN_SCALE);
    a64_mov_sp(c, A64_X13, A64_SP);
    a64_cmp_rr(c, 1, A64_X13, A64_X12);
    a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

    /* Allocate 1024B constructor frame */
    a64_sub_ri(c, 1, A64_SP, A64_SP, CTOR_FRAME);
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_mov_sp(c, A64_FP, A64_SP);

    a64_str64(c, A64_X1, A64_SP, OFF_ARGC);
    a64_str64(c, A64_X9, A64_SP, OFF_ARGV);
    a64_str64(c, A64_X10, A64_SP, OFF_P);
    a64_str64(c, A64_TJIT_ST, A64_SP, OFF_CALLER_ST);
    a64_str64(c, A64_X5, A64_SP, OFF_CALLER_PC);
    a64_str64(c, A64_X11, A64_SP, OFF_CB);
    a64_str64(c, A64_X8, A64_SP, OFF_JC);
    a64_str64(c, A64_X7, A64_SP, OFF_CALLEE);
    a64_cmp_rr(c, 1, A64_X7, A64_X10);
    a64_cset(c, 0, A64_X12, A64_CC_NE);
    a64_str32(c, A64_X12, A64_SP, OFF_IS_WRAP);
    a64_str64(c, A64_X2, A64_SP, OFF_CACHE);
    a64_str64(c, A64_X6, A64_SP, OFF_NT);

    /* Allocate `this_obj` (skipped for derived constructors!) */
    {
        int32_t do_base_alloc = tb_new_label(c);
        int32_t alloc_done = tb_new_label(c);
        a64_ldrb(c, A64_X12, A64_X11, (int64_t)bf->fb_derived_off);
        a64_mov_ri32(c, A64_X13, bf->fb_derived_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, do_base_alloc);
        a64_mov_ri32(c, A64_X12, 1);
        a64_str32(c, A64_X12, A64_SP, OFF_IS_DERIVED);
        a64_str64(c, A64_XZR, A64_SP, OFF_THIS);
        a64_b_lbl(c, alloc_done);

        tb_bind_label(c, do_base_alloc);
        a64_str32(c, A64_XZR, A64_SP, OFF_IS_DERIVED);

#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(ENABLE_DUMPS) &&    \
    !defined(QJS_DEBUGGER)
        {
            int32_t c_alloc_lbl = tb_new_label(c);
            int32_t try_mono_empty = tb_new_label(c);
            int32_t way_loop_lbl = tb_new_label(c);
            int32_t way_hit_lbl = tb_new_label(c);
            int32_t have_fsh_lbl = tb_new_label(c);
            int32_t pop_bkt_lbl = tb_new_label(c);
            int32_t try_ext_pool = tb_new_label(c);
            int32_t obj_popped = tb_new_label(c);
            int32_t p_clr_lp = tb_new_label(c);
            int32_t p_clr_dn = tb_new_label(c);

            a64_cbz_lbl(c, 1, A64_X2, c_alloc_lbl);
            a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_state));
            a64_sxtb(c, 0, A64_X12, A64_X12);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, try_mono_empty);

            {
                int32_t vr0_ok = tb_new_label(c);
                a64_ldrb(c, A64_X12, A64_X2,
                         (int64_t)offsetof(TJitCtorCache, bp_has_field_init_vref));
                a64_cbz_lbl(c, 0, A64_X12, vr0_ok);
                a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
                a64_cbz_lbl(c, 1, A64_X12, c_alloc_lbl);
                a64_ldr64(c, A64_X12, A64_X12, 0);
                a64_cbz_lbl(c, 1, A64_X12, c_alloc_lbl);
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSVarRef, pvalue));
                a64_ldr32(c, A64_X12, A64_X12, 8);
                a64_cmp_ri(c, 0, A64_X12, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
                tb_bind_label(c, vr0_ok);
            }
            a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_has_ext));
            a64_cbnz_lbl(c, 0, A64_X12, c_alloc_lbl);
            a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, final_cnt));
            a64_cbz_lbl(c, 0, A64_X12, c_alloc_lbl);
            a64_ldr64(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, bp_cb));
            a64_cmp_rr(c, 1, A64_X13, A64_X11);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

            /* X3 = rt; verify malloc_limit == 0 && final_epoch == property_ic_epoch != 0 */
            a64_ldr64(c, A64_X3, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
            a64_cbnz_lbl(c, 1, A64_X13, c_alloc_lbl);
            a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(JSRuntime, property_ic_epoch));
            a64_cbz_lbl(c, 1, A64_X13, c_alloc_lbl);
            a64_ldr64(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, final_epoch));
            a64_cmp_rr(c, 1, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

            /* Match nt_obj->shape across final_nt_shapes[0 .. final_cnt - 1] */
            a64_ldr64(c, A64_X13, A64_X6, (int64_t)offsetof(JSObject, shape));
            a64_movz(c, 0, A64_X14, 0, 0); /* w = 0 */
            tb_bind_label(c, way_loop_lbl);
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 3);
            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(TJitCtorCache, final_nt_shapes));
            a64_cmp_rr(c, 1, A64_X15, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, way_hit_lbl);
            a64_add_ri(c, 0, A64_X14, A64_X14, 1);
            a64_cmp_rr(c, 0, A64_X14, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, way_loop_lbl);
            a64_b_lbl(c, c_alloc_lbl);

            tb_bind_label(c, way_hit_lbl);
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 1);
            a64_ldrh(c, A64_X15, A64_X15, (int64_t)offsetof(TJitCtorCache, final_proto_slots));
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X15, A64_X12);
            a64_b_cond_lbl(c, A64_CC_HS, c_alloc_lbl);
            a64_ldr64(c, A64_X12, A64_X6, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X12, A64_X12, A64_X15, 4);
            a64_ldp_jsval(c, A64_X0, A64_X15, A64_X12, 0);
            a64_cmn_ri(c, 0, A64_X15, 1);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 3);
            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(TJitCtorCache, final_protos));
            a64_cmp_rr(c, 1, A64_X0, A64_X15);
            a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

            /* X4 = target JSShape*, W0 = bkt (< 5) */
            a64_add_ext64(c, A64_X15, A64_X2, A64_X14, 3);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(TJitCtorCache, final_shapes));
            a64_cbnz_lbl(c, 1, A64_X4, have_fsh_lbl);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(TJitCtorCache, empty_shapes));
            a64_cbz_lbl(c, 1, A64_X4, c_alloc_lbl);
            tb_bind_label(c, have_fsh_lbl);
            a64_add_rr(c, 1, A64_X15, A64_X2, A64_X14);
            a64_ldrb(c, A64_X0, A64_X15, (int64_t)offsetof(TJitCtorCache, final_bkts));
            a64_cmp_ri(c, 0, A64_X0, 5);
            a64_b_cond_lbl(c, A64_CC_HS, c_alloc_lbl);

            /* Pop JSObject* from jrt->obj_pool[bkt..min(bkt+2,4)] or jrt->obj_pool_ext[..] (X3 = rt, X4 = shape, W0 = bkt) */
            tb_bind_label(c, pop_bkt_lbl);
            a64_ldr64(c, A64_X12, A64_X3, (int64_t)offsetof(JSRuntime, tjit_rt));
            a64_cbz_lbl(c, 1, A64_X12, c_alloc_lbl);
            {
                int32_t try_bkt_loop = tb_new_label(c);
                int32_t next_bkt_lbl = tb_new_label(c);
                /* W5 = max_sb = min(bkt + 2, 4) (X5 already saved in OFF_CALLER_PC) */
                a64_add_ri(c, 0, A64_X5, A64_X0, 2);
                a64_mov_ri32(c, A64_X13, 4);
                a64_cmp_ri(c, 0, A64_X5, 4);
                a64_csel(c, 0, A64_X5, A64_X13, A64_X5, A64_CC_HI);

                tb_bind_label(c, try_bkt_loop);
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool_n));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X0, 2);
                a64_ldr32(c, A64_X14, A64_X13, 0);
                a64_cbz_lbl(c, 0, A64_X14, try_ext_pool);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X13, 0);
                a64_lsl_ri(c, 1, A64_X15, A64_X0, 14); /* bkt * 2048 * 8 */
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool));
                a64_add_rr(c, 1, A64_X13, A64_X13, A64_X15);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X14, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_b_lbl(c, obj_popped);

                tb_bind_label(c, try_ext_pool);
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool_ext_n));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X0, 2);
                a64_ldr32(c, A64_X14, A64_X13, 0);
                a64_cbz_lbl(c, 0, A64_X14, next_bkt_lbl);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X13, 0);
                a64_add_ri(c, 1, A64_X13, A64_X12, (int64_t)offsetof(TJitRuntime, obj_pool_ext));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X0, 3);
                a64_ldr64(c, A64_X13, A64_X13, 0);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X14, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_b_lbl(c, obj_popped);

                tb_bind_label(c, next_bkt_lbl);
                a64_add_ri(c, 0, A64_X0, A64_X0, 1);
                a64_cmp_rr(c, 0, A64_X0, A64_X5);
                a64_b_cond_lbl(c, A64_CC_LS, try_bkt_loop);
                a64_b_lbl(c, c_alloc_lbl);
            }

            /* Initialize X0 (JSObject*) with X4 (JSShape*) and link onto rt->gc_obj_list */
            tb_bind_label(c, obj_popped);
#ifdef QJS_PROPERTY_IC
            {
                int32_t pw_ok = tb_new_label(c);
                a64_ldrb(c, A64_X12, A64_X4, (int64_t)offsetof(JSShape, is_hashed));
                a64_tbz_lbl(c, A64_X12, 6, pw_ok);
                a64_mov_ri32(c, A64_X13, (int32_t)(uint8_t)~JS_IC_PROTO_WEAK);
                a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
                a64_strb(c, A64_X12, A64_X4, (int64_t)offsetof(JSShape, is_hashed));
                a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(JSShape, proto));
                a64_ldr32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X12, A64_X12, 1);
                a64_str32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, pw_ok);
            }
#endif
            a64_mov_ri32(c, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_ldr32(c, A64_X12, A64_X4, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X4, A64_QJS_REF_COUNT_OFF);
            a64_str64(c, A64_X4, A64_X0, (int64_t)offsetof(JSObject, shape));

            a64_ldr32(c, A64_X12, A64_X4, (int64_t)offsetof(JSShape, prop_count));
            a64_cbz_lbl(c, 0, A64_X12, p_clr_dn);
            a64_ldr64(c, A64_X13, A64_X0, (int64_t)offsetof(JSObject, prop));
            a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
            tb_bind_label(c, p_clr_lp);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, p_clr_lp);
            tb_bind_label(c, p_clr_dn);

            a64_add_ri(c, 1, A64_X12, A64_X3, (int64_t)offsetof(JSRuntime, gc_obj_list));
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(struct list_head, prev));
            a64_str64(c, A64_X12, A64_X0, (int64_t)offsetof(struct list_head, next));
            a64_str64(c, A64_X13, A64_X0, (int64_t)offsetof(struct list_head, prev));
            a64_str64(c, A64_X0, A64_X13, (int64_t)offsetof(struct list_head, next));
            a64_str64(c, A64_X0, A64_X12, (int64_t)offsetof(struct list_head, prev));
            a64_str64(c, A64_X0, A64_SP, OFF_THIS);
            a64_b_lbl(c, alloc_done);

            /* Dynamic constructor mono_empty_shape + init_prop_cap pool pop (bp_state < 0) */
            tb_bind_label(c, try_mono_empty);
            {
                int32_t mb0 = tb_new_label(c), mb1 = tb_new_label(c);
                int32_t mb2 = tb_new_label(c), mb3 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, 0);
                a64_b_cond_lbl(c, A64_CC_GE, c_alloc_lbl);
                a64_ldr64(c, A64_X4, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_empty_shape));
                a64_cbz_lbl(c, 1, A64_X4, c_alloc_lbl);
                a64_ldr64(c, A64_X3, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X13, A64_X3,
                          (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
                a64_cbnz_lbl(c, 1, A64_X13, c_alloc_lbl);
                a64_ldr64(c, A64_X13, A64_X3, (int64_t)offsetof(JSRuntime, property_ic_epoch));
                a64_cbz_lbl(c, 1, A64_X13, c_alloc_lbl);
                a64_ldr64(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_epoch));
                a64_cmp_rr(c, 1, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

                a64_ldr64(c, A64_X13, A64_X6, (int64_t)offsetof(JSObject, shape));
                a64_ldr64(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_nt_shape));
                a64_cmp_rr(c, 1, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
                a64_ldrh(c, A64_X14, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_proto_slot));
                a64_ldr32(c, A64_X15, A64_X13, (int64_t)offsetof(JSShape, prop_count));
                a64_cmp_rr(c, 0, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_HS, c_alloc_lbl);
                a64_ldr64(c, A64_X13, A64_X6, (int64_t)offsetof(JSObject, prop));
                a64_add_ext64(c, A64_X13, A64_X13, A64_X14, 4);
                a64_ldp_jsval(c, A64_X14, A64_X15, A64_X13, 0);
                a64_cmn_ri(c, 0, A64_X15, 1);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);
                a64_ldr64(c, A64_X15, A64_X2, (int64_t)offsetof(TJitCtorCache, mono_proto));
                a64_cmp_rr(c, 1, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, c_alloc_lbl);

                a64_ldrh(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_prop_cap));
                a64_cmp_ri(c, 0, A64_X13, 28);
                a64_b_cond_lbl(c, A64_CC_HI, c_alloc_lbl);
                a64_cmp_ri(c, 0, A64_X13, 2);
                a64_b_cond_lbl(c, A64_CC_LS, mb0);
                a64_cmp_ri(c, 0, A64_X13, 4);
                a64_b_cond_lbl(c, A64_CC_LS, mb1);
                a64_cmp_ri(c, 0, A64_X13, 8);
                a64_b_cond_lbl(c, A64_CC_LS, mb2);
                a64_cmp_ri(c, 0, A64_X13, 16);
                a64_b_cond_lbl(c, A64_CC_LS, mb3);
                a64_mov_ri32(c, A64_X0, 4);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb0);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb1);
                a64_mov_ri32(c, A64_X0, 1);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb2);
                a64_mov_ri32(c, A64_X0, 2);
                a64_b_lbl(c, pop_bkt_lbl);
                tb_bind_label(c, mb3);
                a64_mov_ri32(c, A64_X0, 3);
                a64_b_lbl(c, pop_bkt_lbl);
            }

            tb_bind_label(c, c_alloc_lbl);
        }
#endif
        /* Heap / cold allocation fallback: tjit_asm_ctor_alloc_this(st, nt_obj, p, cache) */
        a64_ldr64(c, A64_X5, A64_SP, OFF_CALLER_PC);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_ldr64(c, A64_X1, A64_SP, OFF_NT);
        a64_ldr64(c, A64_X2, A64_SP, OFF_P);
        a64_ldr64(c, A64_X3, A64_SP, OFF_CACHE);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_ctor_alloc_this);
        a64_cbz_lbl(c, 1, A64_X0, alloc_exc_lbl);
        a64_str64(c, A64_X0, A64_SP, OFF_THIS);

        tb_bind_label(c, alloc_done);
    }

    /* Reload saved registers & root wrapper callee if needed */
    a64_ldr64(c, A64_X1, A64_SP, OFF_ARGC);
    a64_ldr64(c, A64_X9, A64_SP, OFF_ARGV);
    a64_ldr64(c, A64_X10, A64_SP, OFF_CALLEE);
    a64_ldr64(c, A64_X11, A64_SP, OFF_CB);
    a64_ldr64(c, A64_X8, A64_SP, OFF_JC);
    {
        int32_t no_root = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X12, no_root);
        a64_ldr32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, no_root);
    }

    /* Set up arg_buf & var_buf (including under-applied pad_args or mutable-arg wrapper copy) */
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    {
        int32_t c_under_init = tb_new_label(c);
        int32_t c_no_copy = tb_new_label(c);
        int32_t c_ptrs_done = tb_new_label(c);

        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, c_under_init);
        a64_ldr32(c, A64_X15, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X15, c_no_copy);
        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 4, c_under_init); /* !TJIT_FLAG_NO_PUT_ARG */

        tb_bind_label(c, c_no_copy);
        a64_str32(c, A64_X13, A64_SP, OFF_NDEC);
        a64_add_ri(c, 1, A64_X6, A64_SP, OFF_VAR);
        a64_str64(c, A64_X6, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X9, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, arg_buf));
        a64_cbz_lbl(c, 0, A64_X13, c_ptrs_done);
        {
            int32_t vlp = tb_new_label(c);
            tb_bind_label(c, vlp);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X6, 0);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X13, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_NE, vlp);
        }
        a64_b_lbl(c, c_ptrs_done);

        tb_bind_label(c, c_under_init);
        {
            int32_t cp_min_ok = tb_new_label(c);
            int32_t cp_pad = tb_new_label(c);
            int32_t cp_lp = tb_new_label(c);
            int32_t pad_lp = tb_new_label(c);

            a64_add_rr(c, 0, A64_X15, A64_X12, A64_X13); /* total = arg_count + var_count */
            a64_str32(c, A64_X15, A64_SP, OFF_NDEC);
            a64_add_ri(c, 1, A64_X6, A64_SP, OFF_VAR);
            a64_str64(c, A64_X6, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, arg_buf));
            a64_add_ext64(c, A64_X7, A64_X6, A64_X12, 4);
            a64_str64(c, A64_X7, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, var_buf));

            /* copy_n = min(argc, arg_count) */
            a64_mov_rr(c, 0, A64_X5, A64_X1);
            a64_cmp_rr(c, 0, A64_X5, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LS, cp_min_ok);
            a64_mov_rr(c, 0, A64_X5, A64_X12);
            tb_bind_label(c, cp_min_ok);

            a64_sub_rr(c, 0, A64_X15, A64_X15, A64_X5);
            a64_cbz_lbl(c, 0, A64_X5, cp_pad);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            tb_bind_label(c, cp_lp);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X5, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cp_lp);

            tb_bind_label(c, cp_pad);
            a64_cbz_lbl(c, 0, A64_X15, c_ptrs_done);
            tb_bind_label(c, pad_lp);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X6, 0);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X15, A64_X15, 1);
            a64_b_cond_lbl(c, A64_CC_NE, pad_lp);
        }
        tb_bind_label(c, c_ptrs_done);
    }

    /* Populate zero-JSStackFrame TJitState cst */
    a64_str64(c, A64_XZR, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, sf));
    a64_emit_populate_cst_core(c, OFF_CST, OFF_STACK, 0);
    {
        int32_t th_obj = tb_new_label(c), th_done = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_SP, OFF_THIS);
        a64_cbnz_lbl(c, 1, A64_X12, th_obj);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, this_obj));
        a64_b_lbl(c, th_done);
        tb_bind_label(c, th_obj);
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, this_obj));
        tb_bind_label(c, th_done);
    }
    {
        int32_t nt_wrap = tb_new_label(c), nt_done = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbnz_lbl(c, 0, A64_X12, nt_wrap);
        a64_ldr64(c, A64_X12, A64_SP, OFF_NT);
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, new_target));
        a64_b_lbl(c, nt_done);
        tb_bind_label(c, nt_wrap);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                      OFF_CST + (int32_t)offsetof(TJitState, new_target));
        tb_bind_label(c, nt_done);
    }

    /* Direct call into constructor compiled entry */
    a64_add_ri(c, 1, A64_X0, A64_SP, OFF_CST);
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
    a64_blr(c, A64_X15);

    a64_ldr32(c, A64_X12, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, exit_kind));
    a64_cbnz_lbl(c, 0, A64_X12, exc_lbl);

    a64_emit_unlink_lazy_sf(c, OFF_CST);

    /* Unroot wrapper callee if OFF_IS_WRAP != 0 */
    {
        int32_t no_unroot = tb_new_label(c), unroot_slow = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X12, no_unroot);
        a64_ldr64(c, A64_X10, A64_SP, OFF_CALLEE);
        a64_ldr32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_LE, unroot_slow);
        a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, no_unroot);
        tb_bind_label(c, unroot_slow);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X10);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        tb_bind_label(c, no_unroot);
    }

    /* Decref var_buf (and padded arg_buf if copied) */
    a64_ldr32(c, A64_X13, A64_SP, OFF_NDEC);
    a64_cbz_lbl(c, 0, A64_X13, free_var_done);
    a64_add_ri(c, 1, A64_X12, A64_SP, OFF_VAR);
    a64_emit_stub_decref_loop(c, free_var_cold);
    tb_bind_label(c, free_var_done);

    /* ECMAScript constructor return value resolution */
    {
        int32_t ret_derived = tb_new_label(c);
        int32_t ret_is_obj = tb_new_label(c);
        int32_t ret_discard = tb_new_label(c);
        int32_t ret_done = tb_new_label(c);

        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_DERIVED);
        a64_cbnz_lbl(c, 0, A64_X12, ret_derived);
        a64_ldr32(c, A64_X13, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, result) + 8);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbnz_lbl(c, 0, A64_X12, ret_discard);
        a64_cmn_ri(c, 0, A64_X13, 1); /* JS_TAG_OBJECT */
        a64_b_cond_lbl(c, A64_CC_EQ, ret_is_obj);

        tb_bind_label(c, ret_discard);
        a64_cmn_ri(c, 0, A64_X13, 9);
        a64_b_cond_lbl(c, A64_CC_LO, ret_done);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_add_ri(c, 1, A64_X1, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, result));
        a64_mov_ri32(c, A64_X2, 1);
        a64_call_abs(c, a64_free_vals_fn_addr(jrt));
        a64_b_lbl(c, ret_done);

        tb_bind_label(c, ret_is_obj);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_ldr64(c, A64_X1, A64_SP, OFF_THIS);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        tb_bind_label(c, ret_derived);
        a64_ldr64(c, A64_X12, A64_SP, OFF_CST + (int64_t)offsetof(TJitState, result));
        a64_str64(c, A64_X12, A64_SP, OFF_THIS);

        tb_bind_label(c, ret_done);
    }

    /* Release func_obj (OFF_P) + new_target (OFF_NT) */
    {
        int32_t p_diff = tb_new_label(c), p_slow = tb_new_label(c), p_done = tb_new_label(c);
        a64_ldr64(c, A64_X10, A64_SP, OFF_P);
        a64_ldr64(c, A64_X6, A64_SP, OFF_NT);
        a64_cmp_rr(c, 1, A64_X10, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, p_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 2);
        a64_b_cond_lbl(c, A64_CC_LE, p_slow);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 2);
        a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, p_done);

        tb_bind_label(c, p_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, p_slow);
        a64_ldr32(c, A64_X13, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_LE, p_slow);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_b_lbl(c, p_done);

        tb_bind_label(c, p_slow);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_ldr64(c, A64_X1, A64_SP, OFF_ARGV);
        a64_sub_ri(c, 1, A64_X1, A64_X1, 32);
        a64_mov_ri32(c, A64_X2, 2);
        a64_call_abs(c, a64_free_vals_fn_addr(jrt));
        tb_bind_label(c, p_done);
    }

    /* Release call_argv[0 .. argc - 1] */
    a64_ldr32(c, A64_X13, A64_SP, OFF_ARGC);
    a64_cbz_lbl(c, 0, A64_X13, free_args_done);
    a64_ldr64(c, A64_X12, A64_SP, OFF_ARGV);
    a64_emit_stub_decref_loop(c, free_args_cold);
    tb_bind_label(c, free_args_done);

    /* Learn cache->init_prop_cap from final this_obj->shape->prop_size (<= 32) */
    a64_ldr64(c, A64_X0, A64_SP, OFF_THIS);
    {
        int32_t skip_cap = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_DERIVED);
        a64_cbnz_lbl(c, 0, A64_X12, skip_cap);
        a64_ldr64(c, A64_X2, A64_SP, OFF_CACHE);
        a64_cbz_lbl(c, 1, A64_X2, skip_cap);
        a64_ldr64(c, A64_X12, A64_X0, (int64_t)offsetof(JSObject, shape));
        a64_ldr32(c, A64_X12, A64_X12, (int64_t)offsetof(JSShape, prop_size));
        a64_cmp_ri(c, 0, A64_X12, 32);
        a64_b_cond_lbl(c, A64_CC_HI, skip_cap);
        a64_ldrh(c, A64_X13, A64_X2, (int64_t)offsetof(TJitCtorCache, init_prop_cap));
        a64_cmp_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_LS, skip_cap);
        a64_strh(c, A64_X12, A64_X2, (int64_t)offsetof(TJitCtorCache, init_prop_cap));
        tb_bind_label(c, skip_cap);
    }

    /* Store final object at call_argv[-2], update X21 = call_argv - 16 */
    a64_ldr64(c, A64_X9, A64_SP, OFF_ARGV);
    a64_mov_ri64(c, A64_X1, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, CTOR_FRAME);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    /* Cold out-of-line C frees */
    tb_bind_label(c, free_var_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_b_lbl(c, free_var_done);

    tb_bind_label(c, free_args_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_b_lbl(c, free_args_done);

    /* Exception unwind */
    tb_bind_label(c, exc_lbl);
    a64_add_ri(c, 1, A64_X0, A64_SP, OFF_CST);
    a64_add_ri(c, 1, A64_X1, A64_SP, OFF_STACK);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    {
        int32_t exc_no_wrap = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_SP, OFF_IS_WRAP);
        a64_cbz_lbl(c, 0, A64_X12, exc_no_wrap);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_ldr64(c, A64_X1, A64_SP, OFF_CALLEE);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        tb_bind_label(c, exc_no_wrap);
    }
    a64_ldr64(c, A64_X1, A64_SP, OFF_THIS);
    a64_cbz_lbl(c, 1, A64_X1, alloc_exc_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    tb_bind_label(c, alloc_exc_lbl);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, CTOR_FRAME);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    /* Cold Tier-2 upgrade trampoline for direct_ctor_stub */
    tb_bind_label(c, ctor_t2_tramp);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, ctor_after_t2);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -80);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_stp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_str64(c, A64_X11, A64_SP, 64);
    a64_mov_rr(c, 1, A64_X0, A64_X10);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
    a64_mov_rr(c, 1, A64_X8, A64_X0);
    a64_ldp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_ldr64(c, A64_X11, A64_SP, 64);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 80);
    a64_cbz_lbl(c, 1, A64_X8, try_wrap_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, try_wrap_lbl);
    a64_b_lbl(c, ctor_after_t2);

    /* Cold Tier-2 upgrade trampoline for Class.create() wrapper's initialize() */
    tb_bind_label(c, wrap_t2_tramp);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
    a64_cbnz_lbl(c, 0, A64_X12, wrap_after_t2);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -80);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_stp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_stp64(c, A64_X11, A64_X7, A64_SP, 64);
    a64_mov_rr(c, 1, A64_X0, A64_X7);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
    a64_mov_rr(c, 1, A64_X8, A64_X0);
    a64_ldp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
    a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
    a64_ldp64(c, A64_X11, A64_X7, A64_SP, 64);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 80);
    a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
    a64_b_lbl(c, wrap_after_t2);

    /* Slow Fallback: sync st->sp & st->pc, lazy-init st->sf, call tjit_slow_call_ctor */
    tb_bind_label(c, slow_lbl);
    {
        int32_t sf_ok_lbl = tb_new_label(c);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -32);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbnz_lbl(c, 1, A64_X12, sf_ok_lbl);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str64(c, A64_X2, A64_SP, 24);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr64(c, A64_X2, A64_SP, 24);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_ldr64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        tb_bind_label(c, sf_ok_lbl);
        a64_add_ri(c, 1, A64_X13, A64_X5, 1);
        a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_slow_call_ctor);
        a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
        a64_ret(c);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_direct_ctor_stub");
    tb_free(&buf);
    if (rx)
        jrt->direct_ctor_stub = rx;
    return rx;
}

/* ============================================================================
 * 6. Object-Literal Pre-Scanner, Pooled Object-Literal Allocator RX Stub,
 *    Zero-C-Frame Sync Generator OP_for_of_next Resume RX Stub & BP Ctor Helpers
 * ============================================================================ */

typedef TJitObjLitPlan A64ObjLitPlan;

static void a64_prescan_objlit_sites(const uint8_t *bc, uint32_t bc_len, const uint8_t *boundaries,
                                     A64ObjLitPlan **out_plans, TJitObjLitSite **out_sites,
                                     uint32_t *out_cnt)
{
    *out_plans = NULL;
    *out_sites = NULL;
    *out_cnt = 0;
#ifdef QJS_PROPERTY_IC
    uint32_t cap = 0;
    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            break;
        if (op == OP_object)
            cap++;
        p += (uint32_t)sz;
    }
    if (cap == 0 || cap > 512u)
        return;

    A64ObjLitPlan *plans = (A64ObjLitPlan *)malloc(cap * sizeof(A64ObjLitPlan));
    uint8_t *acyc = (uint8_t *)calloc(cap, 1);
    if (!plans || !acyc) {
        free(plans);
        free(acyc);
        return;
    }

    uint32_t cnt = 0;
    for (uint32_t p = 0; p < bc_len && cnt < cap;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            break;
        uint8_t is_acyc = 0;
        if (op == OP_object &&
            tjit_scan_objlit_ex(bc, bc_len, boundaries, p, &plans[cnt], &is_acyc)) {
            int overlap = 0;
            for (uint32_t prev = 0; prev < cnt && !overlap; prev++) {
                for (uint32_t a = 0; a < plans[prev].count && !overlap; a++) {
                    for (uint32_t b2 = 0; b2 < plans[cnt].count; b2++) {
                        if (plans[prev].def_pos[a] == plans[cnt].def_pos[b2]) {
                            overlap = 1;
                            break;
                        }
                    }
                }
            }
            if (!overlap) {
                acyc[cnt] = is_acyc;
                cnt++;
            }
        }
        p += (uint32_t)sz;
    }

    if (cnt == 0) {
        free(plans);
        free(acyc);
        return;
    }

    TJitObjLitSite *sites = (TJitObjLitSite *)calloc(cnt, sizeof(TJitObjLitSite));
    if (!sites) {
        free(plans);
        free(acyc);
        return;
    }
    for (uint32_t i = 0; i < cnt; i++) {
        sites[i].count = plans[i].count;
        sites[i].is_acyclic = acyc[i];
        for (uint32_t k = 0; k < plans[i].count; k++)
            sites[i].atoms[k] = plans[i].atoms[k];
        if (plans[i].count == 0u) {
            uint32_t np = plans[i].obj_pos + 1u;
            if (np < bc_len && !(boundaries[np >> 3] & (uint8_t)(1u << (np & 7u)))) {
                int nop = bc[np];
                int nsz = tc_opcode_size(nop);
                int32_t loc_idx = -1;
                if (nop >= OP_put_loc0 && nop <= OP_put_loc3)
                    loc_idx = nop - OP_put_loc0;
                else if (nop == OP_put_loc8)
                    loc_idx = bc[np + 1u];
                else if (nop == OP_put_loc)
                    loc_idx = (int32_t)get_u16(bc + np + 1u);
                else if (nop >= OP_set_loc0 && nop <= OP_set_loc3)
                    loc_idx = nop - OP_set_loc0;
                else if (nop == OP_set_loc8)
                    loc_idx = bc[np + 1u];
                else if (nop == OP_set_loc)
                    loc_idx = (int32_t)get_u16(bc + np + 1u);
                if (loc_idx >= 0 && nsz > 0) {
                    uint32_t reads = 0u, puts = 0u, pel = 0u;
                    for (uint32_t spc = np + (uint32_t)nsz; spc < bc_len;) {
                        int sop = bc[spc];
                        int ssz = tc_opcode_size(sop);
                        if (ssz <= 0 || spc + (uint32_t)ssz > bc_len)
                            break;
                        int32_t gidx = -1, widx = -1;
                        if (sop >= OP_get_loc0 && sop <= OP_get_loc3)
                            gidx = sop - OP_get_loc0;
                        else if (sop == OP_get_loc8)
                            gidx = bc[spc + 1u];
                        else if (sop == OP_get_loc)
                            gidx = (int32_t)get_u16(bc + spc + 1u);
                        else if (sop >= OP_put_loc0 && sop <= OP_put_loc3)
                            widx = sop - OP_put_loc0;
                        else if (sop == OP_put_loc8)
                            widx = bc[spc + 1u];
                        else if (sop == OP_put_loc)
                            widx = (int32_t)get_u16(bc + spc + 1u);
                        else if (sop == OP_put_field)
                            puts++;
                        else if (sop == OP_put_array_el)
                            pel++;
                        if (gidx == loc_idx)
                            reads++;
                        if (widx == loc_idx)
                            break;
                        spc += (uint32_t)ssz;
                    }
                    if (reads > 0u && (puts > 0u || pel > 0u)) {
                        uint32_t est = (reads > 1u) ? (reads - 1u) : 1u;
                        if (pel > 0u && est < 4u)
                            est = 4u;
                        sites[i].pool_bkt = (est <= 2u)   ? 1u
                                            : (est <= 4u) ? 2u
                                            : (est <= 8u) ? 3u
                                                          : 4u;
                    }
                } else if (nop == OP_put_field && nsz > 0) {
                    for (uint32_t spc = np + (uint32_t)nsz; spc < bc_len;) {
                        int sop = bc[spc];
                        int ssz = tc_opcode_size(sop);
                        if (ssz <= 0 || spc + (uint32_t)ssz > bc_len)
                            break;
                        if (sop == OP_put_array_el) {
                            sites[i].pool_bkt = 2u;
                            break;
                        }
                        spc += (uint32_t)ssz;
                    }
                }
            }
        }
    }
    free(acyc);
    *out_plans = plans;
    *out_sites = sites;
    *out_cnt = cnt;
#else
    (void)bc;
    (void)bc_len;
    (void)boundaries;
#endif
}

/* Pooled Object-Literal Allocator RX Stub:
 *   Inputs:
 *     X1  = TJitObjLitSite *site
 *     X20 = JSContext *ctx (A64_TJIT_CTX)
 *     X21 = JSValue *sp    (A64_TJIT_SP)
 *   Outputs:
 *     W0 = 0 : Hit (allocated & initialized JSObject pushed at [X21], X21 += 16)
 *     W0 = 1 : Miss (zero side effects; caller invokes tjit_fast_objlit_alloc) */
static uint8_t *tjit_a64_ensure_objlit_alloc_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->objlit_alloc_stub)
        return jrt->objlit_alloc_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t nozero_entry_lbl = tb_new_label(c), common_entry_lbl = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);
    int32_t b0_lbl = tb_new_label(c);
    int32_t have_bkt_lbl = tb_new_label(c), try_ext_lbl = tb_new_label(c);
    int32_t popped_lbl = tb_new_label(c), clr_lp_lbl = tb_new_label(c),
            clr_dn_lbl = tb_new_label(c);

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    size_t ext_boff = bf->obj_ext_off, f32_boff = bf->obj_tflags32_off;
    uint8_t ext_bval = bf->obj_ext_mask, f32_bmask = bf->obj_tflags32_mask;

    /* Entry 1 (`objlit_alloc_stub`): W3 = 0 (zero-clear prop[0..prop_count-1]) */
    a64_bti_c(c);
    a64_movz(c, 0, A64_X3, 0, 0);
    a64_b_lbl(c, common_entry_lbl);

    /* Entry 2 (`objlit_alloc_nozero_stub`): W3 = 1 (caller fills all prop[0..count-1] via returned X2 = p->prop) */
    tb_bind_label(c, nozero_entry_lbl);
    a64_bti_c(c);
    a64_mov_ri32(c, A64_X3, 1);

    tb_bind_label(c, common_entry_lbl);
    /* 1. Validate site->shape, site->realm == ctx, ctx->class_proto[OBJECT] == site->proto, !PROTO_WEAK */
    a64_ldr64(c, A64_X10, A64_X1, (int64_t)offsetof(TJitObjLitSite, shape));
    a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
    a64_ldr64(c, A64_X11, A64_X1, (int64_t)offsetof(TJitObjLitSite, realm));
    a64_cmp_rr(c, 1, A64_X11, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X11, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
    a64_ldp_jsval(c, A64_X11, A64_X12, A64_X11, (int32_t)(JS_CLASS_OBJECT * sizeof(JSValue)));
    a64_cmn_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X13, A64_X1, (int64_t)offsetof(TJitObjLitSite, proto));
    a64_cmp_rr(c, 1, A64_X11, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* 2. Check rt->fast_pool_ok && rt->malloc_state.malloc_limit == 0, O(1) site->pool_bkt lookup */
    if (jrt->owner_rt)
        a64_mov_ri64(c, A64_X8, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        a64_ldr64(c, A64_X8, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(JSRuntime, fast_pool_ok));
    a64_cbz_lbl(c, 0, A64_X12, miss_lbl);
    a64_ldr64(c, A64_X12, A64_X8, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
    a64_cbnz_lbl(c, 1, A64_X12, miss_lbl);
    a64_mov_ri64(c, A64_X9, (uint64_t)(uintptr_t)jrt);

    int32_t popped_zero_lbl = tb_new_label(c), not_zero_lbl = tb_new_label(c);
    a64_ldrb(c, A64_X12, A64_X1, (int64_t)offsetof(TJitObjLitSite, pool_bkt));
    a64_cbnz_lbl(c, 0, A64_X12, not_zero_lbl);
    a64_ldr32(c, A64_X15, A64_X9, (int64_t)offsetof(TJitRuntime, prom_obj_pool_n));
    a64_cbz_lbl(c, 0, A64_X15, b0_lbl);
    a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
    a64_str32(c, A64_X15, A64_X9, (int64_t)offsetof(TJitRuntime, prom_obj_pool_n));
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, prom_obj_pool));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X15, 3);
    a64_ldr64(c, A64_X0, A64_X14, 0);
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_b_lbl(c, popped_zero_lbl);

    tb_bind_label(c, not_zero_lbl);
    a64_cmp_ri(c, 0, A64_X12, 5);
    a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
    a64_sub_ri(c, 0, A64_X13, A64_X12, 1);
    a64_b_lbl(c, have_bkt_lbl);
    tb_bind_label(c, b0_lbl);
    a64_movz(c, 0, A64_X13, 0, 0);
    tb_bind_label(c, have_bkt_lbl);

    /* 3. Pop JSObject* from jrt->obj_pool[bkt] or jrt->obj_pool_ext[bkt] (with bucket-stealing) into X0 */
    int32_t pop_bkt_lp = tb_new_label(c), got_ext_lbl = tb_new_label(c);
    a64_movz(c, 0, A64_X11, 0, 0);
    tb_bind_label(c, pop_bkt_lp);
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool_n));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X13, 2);
    a64_ldr32(c, A64_X15, A64_X14, 0);
    a64_cbz_lbl(c, 0, A64_X15, try_ext_lbl);
    a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
    a64_str32(c, A64_X15, A64_X14, 0);
    a64_lsl_ri(c, 1, A64_X12, A64_X13, 14); /* bkt * 2048 * 8 */
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool));
    a64_add_rr(c, 1, A64_X14, A64_X14, A64_X12);
    a64_add_ext64(c, A64_X14, A64_X14, A64_X15, 3);
    a64_ldr64(c, A64_X0, A64_X14, 0);
    a64_b_lbl(c, popped_lbl);

    tb_bind_label(c, try_ext_lbl);
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool_ext_n));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X13, 2);
    a64_ldr32(c, A64_X15, A64_X14, 0);
    a64_cbnz_lbl(c, 0, A64_X15, got_ext_lbl);
    a64_cmp_ri(c, 0, A64_X13, 4);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_cmp_ri(c, 0, A64_X11, 2);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
    a64_add_ri(c, 0, A64_X11, A64_X11, 1);
    a64_b_lbl(c, pop_bkt_lp);
    tb_bind_label(c, got_ext_lbl);
    a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
    a64_str32(c, A64_X15, A64_X14, 0);
    a64_add_ri(c, 1, A64_X14, A64_X9, (int64_t)offsetof(TJitRuntime, obj_pool_ext));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X13, 3);
    a64_ldr64(c, A64_X14, A64_X14, 0);
    a64_add_ext64(c, A64_X14, A64_X14, A64_X15, 3);
    a64_ldr64(c, A64_X0, A64_X14, 0);

    /* 4. Initialize JSObject header, flags, shape & prop[0..prop_count-1], link into GC list */
    int32_t fix_pw_lbl = tb_new_label(c), pw_done_lbl = tb_new_label(c);
    int32_t clr_many_lbl = tb_new_label(c), clr_tail_lbl = tb_new_label(c);
    tb_bind_label(c, popped_lbl);
    tb_bind_label(c, popped_zero_lbl);
    a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, is_hashed));
    a64_tbnz_lbl(c, A64_X12, 6, fix_pw_lbl); /* JS_IC_PROTO_WEAK == 0x40 (bit 6) */
    tb_bind_label(c, pw_done_lbl);
    a64_mov_ri32(c, A64_X12, gc_byte_val);
    a64_strb(c, A64_X12, A64_X0, gc_byte_off);
    a64_mov_ri32(c, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_mov_ri32(c, A64_X12, ext_bval);
    a64_strb(c, A64_X12, A64_X0, (int64_t)ext_boff);
    a64_ldrb(c, A64_X12, A64_X0, (int64_t)f32_boff);
    a64_mov_ri32(c, A64_X13, f32_bmask);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_strb(c, A64_X12, A64_X0, (int64_t)f32_boff);
    a64_mov_ri32(c, A64_X12, JS_CLASS_OBJECT);
    a64_strh(c, A64_X12, A64_X0, (int64_t)offsetof(JSObject, class_id));

    a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_str64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, shape));
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, first_weak_ref));
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, u.opaque));

    a64_ldr64(c, A64_X2, A64_X0, (int64_t)offsetof(JSObject, prop)); /* Return X2 = p->prop */
    a64_cbnz_lbl(c, 0, A64_X3, clr_dn_lbl);
    a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, prop_count));
    a64_cbz_lbl(c, 0, A64_X12, clr_dn_lbl);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    a64_cmp_ri(c, 0, A64_X12, 4);
    a64_b_cond_lbl(c, A64_CC_HI, clr_many_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 0);
    a64_cmp_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_EQ, clr_dn_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 16);
    a64_cmp_ri(c, 0, A64_X12, 2);
    a64_b_cond_lbl(c, A64_CC_EQ, clr_dn_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 32);
    a64_cmp_ri(c, 0, A64_X12, 3);
    a64_b_cond_lbl(c, A64_CC_EQ, clr_dn_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 48);
    tb_bind_label(c, clr_dn_lbl);

    a64_add_ri(c, 1, A64_X12, A64_X8, (int64_t)offsetof(JSRuntime, gc_obj_list));
    a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X12, A64_X0, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X13, A64_X0, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X0, A64_X13, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X0, A64_X12, (int64_t)offsetof(struct list_head, prev));

    a64_mov_ri64(c, A64_X12, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X0, A64_X12, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, fix_pw_lbl);
    a64_mov_ri32(c, A64_X13, (int32_t)(uint8_t)~JS_IC_PROTO_WEAK);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
    a64_strb(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, is_hashed));
    a64_ldr64(c, A64_X13, A64_X10, (int64_t)offsetof(JSShape, proto));
    a64_ldr32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(c, pw_done_lbl);

    tb_bind_label(c, clr_many_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 0);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 16);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 32);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X2, 48);
    a64_add_ri(c, 1, A64_X13, A64_X2, 64);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 4);
    a64_cmp_ri(c, 0, A64_X12, 2);
    a64_b_cond_lbl(c, A64_CC_LO, clr_tail_lbl);
    tb_bind_label(c, clr_lp_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 0);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 16);
    a64_add_ri(c, 1, A64_X13, A64_X13, 32);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 2);
    a64_cmp_ri(c, 0, A64_X12, 2);
    a64_b_cond_lbl(c, A64_CC_HS, clr_lp_lbl);
    a64_cbz_lbl(c, 0, A64_X12, clr_dn_lbl);
    tb_bind_label(c, clr_tail_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 0);
    a64_b_lbl(c, clr_dn_lbl);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_objlit_alloc_stub");
    if (rx) {
        jrt->objlit_alloc_stub = rx;
        jrt->objlit_alloc_nozero_stub = rx + buf.labels[nozero_entry_lbl];
    }
    tb_free(&buf);
    return rx;
#else
    return NULL;
#endif
}

/* Pure-ASM Sync Generator OP_for_of_next Resume RX Stub (0 C frames on steady yield!):
 *   Inputs:
 *     X0  = JSObject *go (class_id == JS_CLASS_GENERATOR verified)
 *     X1  = JSValue *(sp + off_b)
 *     W2  = int offset (-3 - (int32_t)depth)
 *     X3  = const uint8_t *after_pc (bc + pos + 2)
 *     X19 = caller TJitState *st, X20 = JSContext *ctx, X21 = caller sp
 *   Outputs:
 *     W0 =  0 : Yielded/completed (sp[0] = val, sp[1] = done; caller advances X21)
 *     W0 =  1 : Slow fallback (caller invokes tjit_slow_for_of_next)
 *     W0 = -1 : Exception thrown */
static uint8_t *tjit_a64_ensure_gen_for_of_next_stub(TJitRuntime *jrt);

/* Blueprint Constructor Helpers for AArch64 Tier-2 Inline Boilerplate Constructors */
static JSObject *a64_fast_pop_bp_obj(JSContext *ctx, JSShape *fsh, int bkt_flags)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return NULL;
#endif
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) ||
                 rt->malloc_state.malloc_limit != 0))
        return NULL;
    int acyclic_old = (bkt_flags >> 3) & 1;
    int bkt = bkt_flags & 7;
    static const uint8_t bkt_caps[5] = {2u, 4u, 8u, 16u, 28u};
    uint32_t acap = bkt_caps[bkt];
    if (unlikely((uint32_t)fsh->prop_size > acap))
        return NULL;
    JSObject *obj;
    if (likely(jrt->obj_pool_n[bkt] > 0)) {
        obj = (JSObject *)jrt->obj_pool[bkt][--jrt->obj_pool_n[bkt]];
        TJIT_ASAN_UNPOISON(obj, sizeof(JSObject));
    } else if (jrt->obj_pool_ext_n[bkt] > 0) {
        uint32_t ext_n = jrt->obj_pool_ext_n[bkt];
        uint32_t batch = ext_n > 2048u ? 2048u : ext_n;
        memcpy(jrt->obj_pool[bkt], &jrt->obj_pool_ext[bkt][ext_n - batch], batch * sizeof(void *));
        jrt->obj_pool_ext_n[bkt] = ext_n - batch;
        jrt->obj_pool_n[bkt] = batch - 1u;
        obj = (JSObject *)jrt->obj_pool[bkt][batch - 1u];
        TJIT_ASAN_UNPOISON(obj, sizeof(JSObject));
    } else {
        uint8_t init_tflags = 0;
        size_t need_bytes = sizeof(JSObject) + sizeof(JSProperty) * acap + 256u;
        if (unlikely(rt->malloc_state.malloc_size + need_bytes > rt->malloc_gc_threshold))
            return NULL;
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
        if (acap <= 16u) {
            size_t inl_bytes = qjs_inline_property_offset(0) + (size_t)acap * sizeof(JSProperty);
            obj = (JSObject *)js_malloc_rt(rt, inl_bytes);
            if (unlikely(!obj))
                return NULL;
            obj->turbo_obj_flags = 0;
            obj->prop = qjs_inline_property_initialize(obj, fsh, 0, inl_bytes);
            init_tflags = 32u;
        } else
#endif
        {
            obj = (JSObject *)js_malloc_rt(rt, sizeof(JSObject));
            if (unlikely(!obj))
                return NULL;
            obj->prop = (JSProperty *)js_malloc_rt(rt, sizeof(JSProperty) * acap);
            if (unlikely(!obj->prop)) {
                js_free_rt(rt, obj);
                return NULL;
            }
        }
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
        obj->turbo_obj_flags = init_tflags;
        obj->first_weak_ref = NULL;
        obj->u.opaque = NULL;
    }
    obj->shape = js_dup_shape(fsh);
    JS_REF_COUNT(obj) = 1;
    if (bkt_flags & 16) {
        for (int k = 0; k < fsh->prop_count; k++)
            obj->prop[k].u.value = JS_UNDEFINED;
    }
    add_gc_object(rt, &obj->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    (void)acyclic_old;
    return obj;
}
