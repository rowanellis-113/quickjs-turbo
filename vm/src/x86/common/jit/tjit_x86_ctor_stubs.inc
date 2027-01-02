/* QuickJS-Turbo x86-64 TJIT Constructor Direct Allocation Stub */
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
    uint8_t ic_mask = tjit_bf_layout()->obj_ctor_mask, ex_mask = tjit_bf_layout()->obj_exotic_mask;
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
x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, pc), 0);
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

/* Unlink sf (and close lazy mapped-arguments var_refs if materialized) */
tjit_emit_unlink_lazy_sf(c, OFF_CST);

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
    int32_t ret_is_obj = tb_new_label(c), ret_done = tb_new_label(c), ret_discard = tb_new_label(c);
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
