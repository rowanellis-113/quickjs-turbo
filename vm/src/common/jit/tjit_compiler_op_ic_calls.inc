/* QuickJS-Turbo TJIT Submodule: Pass-1 DataIC Property/Element, Calls/Ctors, Closures, Coroutines & Iterators */

typedef struct TJitX64PolyCallWay {
    uint8_t is_cfunc;
    uint8_t use_direct_ptr;
    uint8_t dcs_lane;
    uint8_t need_dbg_guard;
    JSFunctionBytecode *cb;
    uint8_t *js_target;
    uint64_t raw_cfunc;
    const TJitCFuncDispSlot *cslot;
} TJitX64PolyCallWay;

static int tc_emit_x64_tier2_call_dispatch(TJitCompileCtx *cu, uint32_t pos, uint32_t argc,
                                           int call_mode, const TJitCallICSite *t2_cic,
                                           uint8_t *dcs)
{
    JSContext *ctx = cu->ctx;
    TJitRuntime *jrt = cu->jrt;
    const uint8_t *bc = cu->bc;
    TJitBuf *c = &cu->tc.code;
    if (cu->tier < 2 || argc > 8u || !jrt || !tjit_ensure_light_call_stub(jrt))
        return 0;

    TJitX64PolyCallWay ways[4];
    uint32_t n_js = 0, n_cf = 0, n_ways = 0;
    if (t2_cic && !t2_cic->megamorphic && t2_cic->count >= 1u && t2_cic->count <= 4u &&
        t2_cic->epoch == jrt->bc_free_epoch) {
        uint32_t ord[4] = {0, 1, 2, 3};
        for (uint32_t a = 0; a < t2_cic->count; a++) {
            for (uint32_t b2 = a + 1u; b2 < t2_cic->count; b2++) {
                if (t2_cic->hits[ord[b2]] > t2_cic->hits[ord[a]]) {
                    uint32_t tmp = ord[a];
                    ord[a] = ord[b2];
                    ord[b2] = tmp;
                }
            }
        }
        for (uint32_t a = 0; a < t2_cic->count; a++) {
            JSFunctionBytecode *raw_t = t2_cic->targets[ord[a]];
            if (tjit_cic_target_is_cfunc(raw_t)) {
                uint64_t cf = tjit_cic_target_cfunc(raw_t);
                const TJitCFuncDispSlot *cslot = tjit_lookup_dcs_cfunc_slot(jrt, cf);
                if (cslot && cslot->target) {
                    ways[n_ways].is_cfunc = 1;
                    ways[n_ways].use_direct_ptr = 0;
                    ways[n_ways].dcs_lane = 0;
                    ways[n_ways].need_dbg_guard = 0;
                    ways[n_ways].cb = NULL;
                    ways[n_ways].js_target = NULL;
                    ways[n_ways].raw_cfunc = cf;
                    ways[n_ways].cslot = cslot;
                    n_ways++;
                    n_cf++;
                } else if (jrt->dcs_cf_reentrant_c != NULL) {
                    ways[n_ways].is_cfunc = 2;
                    ways[n_ways].use_direct_ptr = 0;
                    ways[n_ways].dcs_lane = 0;
                    ways[n_ways].need_dbg_guard = 0;
                    ways[n_ways].cb = NULL;
                    ways[n_ways].js_target = NULL;
                    ways[n_ways].raw_cfunc = cf;
                    ways[n_ways].cslot = NULL;
                    n_ways++;
                    n_cf++;
                }
                continue;
            }
            JSFunctionBytecode *tcb = tjit_cic_target_bc(raw_t);
            if (!tcb || tcb->realm != ctx || !tcb->tjit_code || tcb->tjit_code->disabled)
                continue;
            const TJitCode *tjc = (const TJitCode *)tcb->tjit_code;
            int need_bmat = ((call_mode & 14) != 0 && !(tjc->flags & TJIT_FLAG_BORROW_DCS));
            if (need_bmat && !jrt->dcs_bmat_tramp)
                continue;
            if (need_bmat || tjc->folded_entry_off > 0u || tjc->folded_bkt > 0u ||
                argc >= (uint32_t)tcb->arg_count) {
                ways[n_ways].is_cfunc = 0;
                ways[n_ways].use_direct_ptr = 1;
                ways[n_ways].dcs_lane = 0;
                ways[n_ways].need_dbg_guard = 0;
                ways[n_ways].cb = tcb;
                ways[n_ways].js_target = NULL;
                ways[n_ways].raw_cfunc = 0;
                ways[n_ways].cslot = NULL;
                n_ways++;
                n_js++;
                continue;
            }
            int lc = tjit_code_lc_lane_idx(tcb, tjc);
            if (lc < 0)
                continue;
            uint8_t *jtgt = NULL;
            uint8_t need_dbg_guard = 0;
            if (lc == 8) {
                if ((uint32_t)tcb->arg_count + (uint32_t)tcb->var_count <= 64u)
                    jtgt = jrt->light_call_lanes[8];
            } else {
                if ((tjc->flags & (TJIT_FLAG_COMPACT_CALL | TJIT_FLAG_NO_PUT_ARG)) ==
                        (TJIT_FLAG_COMPACT_CALL | TJIT_FLAG_NO_PUT_ARG) &&
                    tcb->stack_size <= 12) {
                    jtgt = jrt->dcs_lanes[2];
                    need_dbg_guard = 1;
                } else if ((uint32_t)tcb->arg_count + (uint32_t)tcb->var_count <= 64u) {
                    jtgt = jrt->dcs_lanes[3];
                    need_dbg_guard = 1;
                }
            }
            if (!jtgt)
                continue;
            ways[n_ways].is_cfunc = 0;
            ways[n_ways].use_direct_ptr = 0;
            ways[n_ways].dcs_lane = tjc->dcs_lane_idx;
            ways[n_ways].need_dbg_guard = need_dbg_guard;
            ways[n_ways].cb = tcb;
            ways[n_ways].js_target = jtgt;
            ways[n_ways].raw_cfunc = 0;
            ways[n_ways].cslot = NULL;
            n_ways++;
            n_js++;
        }
    }

    uint8_t *dyn_stub = tjit_ensure_dyn_call_stub(jrt);
    TJitT2DynCallSite *ds = dyn_stub ? tjit_alloc_dyn_call_site(jrt) : NULL;
    if (n_ways == 0 && !ds)
        return 0;

    int32_t poly_miss = tb_new_label(c);
    int32_t bc_miss = ds ? tb_new_label(c) : poly_miss;
    int32_t call_ok = tb_new_label(c);
    int32_t done_all = tb_new_label(c);
    int32_t cf_declined = -1;
    const int32_t de_off =
        (int32_t)(((call_mode & 14) != 0) ? offsetof(TJitCode, direct_borrow_entry)
                                          : offsetof(TJitCode, direct_entry));

    if (argc == 0u)
        x_mov_rr(c, X_R9, X_R13);
    else
        x_lea(c, X_R9, X_R13, -(int32_t)(argc * 16u));
    x_cmp32_mi(c, X_R9, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, poly_miss);
    x_mov_rm(c, X_R10, X_R9, -16);
    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));

    int32_t try_cf_lbl = (n_cf > 0 || ds != NULL) ? tb_new_label(c) : poly_miss;
    if (n_js > 0 || ds) {
        x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
        x_jcc(c, X_CC_NE, try_cf_lbl);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
        if (n_js > 0) {
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
            x_mov_ri64(c, X_RCX, jrt->bc_free_epoch);
            x_cmp64_mr(c, X_RAX, 0, X_RCX);
            x_jcc(c, X_CC_NE, bc_miss);
        }
        uint32_t js_seen = 0;
        for (uint32_t w = 0; w < n_ways; w++) {
            if (ways[w].is_cfunc)
                continue;
            js_seen++;
            int32_t next_js =
                (js_seen < n_js) ? tb_new_label(c) : (ds ? tb_new_label(c) : poly_miss);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)ways[w].cb);
            x_cmp64_rr(c, X_R11, X_RAX);
            x_jcc(c, X_CC_NE, next_js);
            x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
            x_test64_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_E, poly_miss);
            if (ways[w].use_direct_ptr) {
                if (argc == 0u)
                    x_xor32_rr(c, X_RSI, X_RSI);
                else
                    x_mov_ri32(c, X_RSI, (int32_t)argc);
                if (call_mode == 0)
                    x_xor32_rr(c, X_RDX, X_RDX);
                else
                    x_mov_ri32(c, X_RDX, call_mode);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                x_mov_rm(c, X_RAX, X_R8, de_off);
                x_call_reg(c, X_RAX);
                x_jmp(c, call_ok);
            } else {
                x_cmp32_mi(c, X_R8, offsetof(TJitCode, tier2_countdown), 0);
                x_jcc(c, X_CC_NE, poly_miss);
                x_cmp8_mi(c, X_R8, offsetof(TJitCode, dcs_lane_idx), ways[w].dcs_lane);
                x_jcc(c, X_CC_NE, poly_miss);
                if ((call_mode & 14) != 0) {
                    x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_DCS);
                    x_jcc(c, X_CC_E, poly_miss);
                }
#ifdef QJS_DEBUGGER
                if (ways[w].need_dbg_guard) {
                    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
                    x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
                    x_jcc(c, X_CC_NE, poly_miss);
                }
#endif
                if (argc == 0u)
                    x_xor32_rr(c, X_RSI, X_RSI);
                else
                    x_mov_ri32(c, X_RSI, (int32_t)argc);
                if (call_mode == 0)
                    x_xor32_rr(c, X_RDX, X_RDX);
                else
                    x_mov_ri32(c, X_RDX, call_mode);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                x_call_stub(c, jrt, ways[w].js_target);
                x_jmp(c, call_ok);
            }
            tb_bind(c, next_js);
        }
        if (ds) {
            int32_t ds_js_w1 = tb_new_label(c), ds_js_chk = tb_new_label(c);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)ds);
            x_cmp64_mr(c, X_RDI, offsetof(TJitT2DynCallWay, target_cb), X_R11);
            x_jcc(c, X_CC_E, ds_js_chk);
            tb_bind(c, ds_js_w1);
            x_add64_ri(c, X_RDI, (int32_t)sizeof(TJitT2DynCallWay));
            x_cmp64_mr(c, X_RDI, offsetof(TJitT2DynCallWay, target_cb), X_R11);
            x_jcc(c, X_CC_NE, bc_miss);
            tb_bind(c, ds_js_chk);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
            x_mov_rm(c, X_RAX, X_RAX, 0);
            x_cmp64_mr(c, X_RDI, offsetof(TJitT2DynCallWay, epoch), X_RAX);
            x_jcc(c, X_CC_NE, bc_miss);
            x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
            x_cmp64_mr(c, X_RDI, offsetof(TJitT2DynCallWay, target_jc), X_R8);
            x_jcc(c, X_CC_NE, bc_miss);
            x_cmp8_mi(c, X_R8, offsetof(TJitCode, disabled), 0);
            x_jcc(c, X_CC_NE, bc_miss);
#ifdef QJS_DEBUGGER
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
            x_jcc(c, X_CC_NE, bc_miss);
#endif
            if (argc == 0u)
                x_xor32_rr(c, X_RSI, X_RSI);
            else
                x_mov_ri32(c, X_RSI, (int32_t)argc);
            if (call_mode == 0)
                x_xor32_rr(c, X_RDX, X_RDX);
            else
                x_mov_ri32(c, X_RDX, call_mode);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
            x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitT2DynCallWay, lane_entry));
            x_call_reg(c, X_RAX);
            x_jmp(c, call_ok);
        }
    }

    if (n_cf > 0 || ds != NULL) {
        if (n_js > 0 || ds != NULL)
            tb_bind(c, try_cf_lbl);
#ifdef QJS_DEBUGGER
        x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, rt));
        x_cmp64_mi32(c, X_RCX, offsetof(JSRuntime, debugger), 0);
        x_jcc(c, X_CC_NE, poly_miss);
#endif
        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_NE, poly_miss);
        x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.realm), X_R12);
        x_jcc(c, X_CC_NE, poly_miss);
        if ((call_mode & 4) == 0) {
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, poly_miss);
        }
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
        uint32_t cf_seen = 0;
        for (uint32_t w = 0; w < n_ways; w++) {
            if (!ways[w].is_cfunc)
                continue;
            cf_seen++;
            int32_t next_cf = (cf_seen < n_cf || ds != NULL) ? tb_new_label(c) : poly_miss;
            x_mov_ri64(c, X_RAX, ways[w].raw_cfunc);
            x_cmp64_rr(c, X_R11, X_RAX);
            x_jcc(c, X_CC_NE, next_cf);
            if (ways[w].is_cfunc == 2) {
                int32_t gen_ok = tb_new_label(c);
                x_movzx8_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.cproto));
                x_cmp32_ri(c, X_RAX, JS_CFUNC_generic);
                x_jcc(c, X_CC_E, gen_ok);
                x_cmp32_ri(c, X_RAX, JS_CFUNC_generic_magic);
                x_jcc(c, X_CC_E, gen_ok);
                x_cmp32_ri(c, X_RAX, JS_CFUNC_f_f);
                x_jcc(c, X_CC_E, gen_ok);
                x_cmp32_ri(c, X_RAX, JS_CFUNC_f_f_f);
                x_jcc(c, X_CC_E, gen_ok);
                x_cmp32_ri(c, X_RAX, JS_CFUNC_constructor_or_func);
                x_jcc(c, X_CC_NE, poly_miss);
                tb_bind(c, gen_ok);
                if (argc == 0u)
                    x_xor32_rr(c, X_RSI, X_RSI);
                else
                    x_mov_ri32(c, X_RSI, (int32_t)argc);
                if (call_mode == 0)
                    x_xor32_rr(c, X_RDX, X_RDX);
                else
                    x_mov_ri32(c, X_RDX, call_mode);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
                x_call_stub(c, jrt, jrt->dcs_cf_reentrant_c);
                x_jmp(c, call_ok);
            } else {
                const TJitCFuncDispSlot *cslot = ways[w].cslot;
                if (cslot->target == jrt->dcs_cf_direct_c && cslot->c_handler != NULL) {
                    if (cf_declined < 0 && jrt->dcs_lanes[5] != NULL)
                        cf_declined = tb_new_label(c);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                    x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
                    x_mov_rr(c, X_RDI, X_RBX);
                    x_mov_rr(c, X_RSI, X_R9);
                    if (argc == 0u)
                        x_xor32_rr(c, X_RDX, X_RDX);
                    else
                        x_mov_ri32(c, X_RDX, (int32_t)argc);
                    if (call_mode == 0)
                        x_xor32_rr(c, X_RCX, X_RCX);
                    else
                        x_mov_ri32(c, X_RCX, call_mode);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)cslot->c_handler);
                    x_call_c_reg(c, X_RAX);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_S, (cf_declined >= 0) ? cf_declined : poly_miss);
                    x_jcc(c, X_CC_G, cu->tc.exit_exception_lbl);
                    if ((call_mode & 1) != 0)
                        x_sub64_ri(c, X_R13, (int32_t)(argc * 16u + 16u));
                    else if (argc != 0u)
                        x_sub64_ri(c, X_R13, (int32_t)(argc * 16u));
                    x_jmp(c, done_all);
                } else {
                    if (argc == 0u)
                        x_xor32_rr(c, X_RSI, X_RSI);
                    else
                        x_mov_ri32(c, X_RSI, (int32_t)argc);
                    if (call_mode == 0)
                        x_xor32_rr(c, X_RDX, X_RDX);
                    else
                        x_mov_ri32(c, X_RDX, call_mode);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)cslot->c_handler);
                    x_call_stub(c, jrt, cslot->target);
                    x_jmp(c, call_ok);
                }
            }
            tb_bind(c, next_cf);
        }
        if (ds != NULL) {
            int32_t ds_cf_w1 = tb_new_label(c), ds_cf_chk = tb_new_label(c),
                    ds_cf_asm = tb_new_label(c);
            if (cf_declined < 0 && jrt->dcs_lanes[5] != NULL)
                cf_declined = tb_new_label(c);
            x_mov_rr(c, X_RAX, X_R11);
            x_or64_ri(c, X_RAX, 1);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)ds);
            x_cmp64_mr(c, X_RDI, offsetof(TJitT2DynCallWay, target_cb), X_RAX);
            x_jcc(c, X_CC_E, ds_cf_chk);
            tb_bind(c, ds_cf_w1);
            x_add64_ri(c, X_RDI, (int32_t)sizeof(TJitT2DynCallWay));
            x_cmp64_mr(c, X_RDI, offsetof(TJitT2DynCallWay, target_cb), X_RAX);
            x_jcc(c, X_CC_NE, bc_miss);
            tb_bind(c, ds_cf_chk);
            x_cmp64_mi32(c, X_RDI, offsetof(TJitT2DynCallWay, epoch), 1);
            x_jcc(c, X_CC_NE, ds_cf_asm);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
            x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
            x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitT2DynCallWay, target_jc));
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rr(c, X_RSI, X_R9);
            if (argc == 0u)
                x_xor32_rr(c, X_RDX, X_RDX);
            else
                x_mov_ri32(c, X_RDX, (int32_t)argc);
            if (call_mode == 0)
                x_xor32_rr(c, X_RCX, X_RCX);
            else
                x_mov_ri32(c, X_RCX, call_mode);
            x_call_c_reg(c, X_RAX);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_S, (cf_declined >= 0) ? cf_declined : poly_miss);
            x_jcc(c, X_CC_G, cu->tc.exit_exception_lbl);
            if ((call_mode & 1) != 0)
                x_sub64_ri(c, X_R13, (int32_t)(argc * 16u + 16u));
            else if (argc != 0u)
                x_sub64_ri(c, X_R13, (int32_t)(argc * 16u));
            x_jmp(c, done_all);

            tb_bind(c, ds_cf_asm);
            if (argc == 0u)
                x_xor32_rr(c, X_RSI, X_RSI);
            else
                x_mov_ri32(c, X_RSI, (int32_t)argc);
            if (call_mode == 0)
                x_xor32_rr(c, X_RDX, X_RDX);
            else
                x_mov_ri32(c, X_RDX, call_mode);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
            x_mov_rm(c, X_R8, X_RDI, offsetof(TJitT2DynCallWay, target_jc));
            x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitT2DynCallWay, lane_entry));
            x_call_reg(c, X_RAX);
            x_jmp(c, call_ok);
        }
    }

    if (ds) {
        tb_bind(c, bc_miss);
        x_mov_ri32(c, X_RSI, (int32_t)argc);
        x_mov_ri32(c, X_RDX, call_mode);
        x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)ds);
        x_call_stub(c, jrt, dyn_stub);
        x_jmp(c, call_ok);
    }

    if (cf_declined >= 0) {
        tb_bind(c, cf_declined);
        x_mov_ri32(c, X_RSI, (int32_t)argc);
        x_mov_ri32(c, X_RDX, call_mode);
        x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
        x_call_stub(c, jrt, jrt->dcs_lanes[5]);
        x_jmp(c, call_ok);
    }

    tb_bind(c, poly_miss);
    x_mov_ri32(c, X_RSI, (int32_t)argc);
    x_mov_ri32(c, X_RDX, call_mode);
    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
    x_call_stub(c, jrt, dcs);

    tb_bind(c, call_ok);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
    tb_bind(c, done_all);
    return 1;
}

static inline void tc_emit_ic_call_and_misc_opcode(TJitCompileCtx *cu, uint32_t pos, int op, int sz,
                                                   uint32_t *p_next_pos)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    uint32_t next_pos = *p_next_pos;
    (void)ctx;
    (void)rt;
    (void)jrt;
    (void)b;
    (void)bc;
    (void)bc_len;
    (void)c;
    (void)sz;
    switch (op) {
    /* DataIC Property Access (G4-2 register/borrow chain + G4-3 inline PROTO & 2..4-way secondary IC!) */
    case OP_get_field:
    case OP_get_field2: {
        uint32_t atom = get_u32(bc + pos + 1);
        int is_f2 = (op == OP_get_field2);
#ifdef QJS_PROPERTY_IC
        /* G6-1b: Universal `<expr>.<field>++ / -- / ++<expr>.<field> / --<expr>.<field>` in-place Int32 mutator
             * (covers 2-level `++this.state.pos` when `this.state` is in `vs[0] == VAL_REG` or `BORROW`!) */
        if (is_f2 && cu->tc.vs_depth == 1 &&
            (cu->tc.vs[0].kind == TJIT_VS_VAL_REG || cu->tc.vs[0].kind == TJIT_VS_BORROW) &&
            next_pos + 2 <= cu->emit_range_hi && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
            ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED) {
            int uop2 = bc[next_pos];
            int idelta2 = (uop2 == OP_inc || uop2 == OP_post_inc)
                              ? 1
                              : ((uop2 == OP_dec || uop2 == OP_post_dec) ? -1 : 0);
            uint32_t ppf2 = 0, ainc2 = 0;
            int kval2 = 0, ipost2 = 0;
            if ((uop2 == OP_inc || uop2 == OP_dec) && next_pos + 6 <= cu->emit_range_hi &&
                !tc_is_boundary(cu->tc.boundaries, next_pos + 1) &&
                bc[next_pos + 1] == OP_put_field) {
                ppf2 = next_pos + 1;
                ainc2 = ppf2 + 5;
                kval2 = 0;
            } else if ((uop2 == OP_post_inc || uop2 == OP_post_dec) &&
                       next_pos + 7 <= cu->emit_range_hi &&
                       !tc_is_boundary(cu->tc.boundaries, next_pos + 1) &&
                       bc[next_pos + 1] == OP_perm3 &&
                       !tc_is_boundary(cu->tc.boundaries, next_pos + 2) &&
                       bc[next_pos + 2] == OP_put_field) {
                ppf2 = next_pos + 2;
                ipost2 = 1;
                if (ppf2 + 6 <= cu->emit_range_hi && !tc_is_boundary(cu->tc.boundaries, ppf2 + 5) &&
                    bc[ppf2 + 5] == OP_drop) {
                    ainc2 = ppf2 + 6;
                    kval2 = 0;
                } else {
                    ainc2 = ppf2 + 5;
                    kval2 = 1;
                }
            }
            if (idelta2 != 0 && ppf2 != 0 && get_u32(bc + ppf2 + 1) == atom) {
                JSPropertyICSite *spf2 = (cu->ic_slab && (ppf2 >> 2) < cu->ic_slab->map_count)
                                             ? cu->ic_slab->map[ppf2 >> 2]
                                             : NULL;
                if (!spf2) {
                    spf2 = tc_compile_ic_site(ctx, b, bc + ppf2);
                    if (js_property_ic_is_ptr(b->property_ic))
                        cu->ic_slab = b->property_ic;
                }
                if (spf2 && ((uintptr_t)spf2 & 1u) == 0 && !spf2->megamorphic) {
                    int is_vr2 = (cu->tc.vs[0].kind == TJIT_VS_VAL_REG);
                    int32_t m2_miss = tb_new_label(c);
                    if (cu->tc.pc_labels[ainc2] < 0)
                        cu->tc.pc_labels[ainc2] = tb_new_label(c);
                    cu->tc.boundaries[ainc2 >> 3] |= (uint8_t)(1u << (ainc2 & 7));
                    if (is_vr2) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, m2_miss);
                        x_mov_rr(c, X_R8, X_RAX);
                        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_jcc(c, X_CC_LE, m2_miss);
                    } else {
                        x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, m2_miss);
                        x_mov_rm(c, X_R8, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    }
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)spf2);
                    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
                    x_jcc(c, X_CC_NE, m2_miss);
                    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_REPLACE);
                    x_jcc(c, X_CC_NE, m2_miss);
                    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
                    x_shl64_ri(c, X_RCX, 4);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, m2_miss);
                    /* Preserve RAX:RDX until overflow check passes! */
                    x_mov32_rm(c, X_RCX, X_R9, 0);
                    x_mov32_rr(c, X_R10, X_RCX);
                    if (idelta2 > 0)
                        x_add32_ri(c, X_R10, 1);
                    else
                        x_sub32_ri(c, X_R10, 1);
                    x_jcc(c, X_CC_O, m2_miss);
                    x_mov32_mr(c, X_R9, 0, X_R10);
                    if (is_vr2)
                        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    if (kval2) {
                        x_mov32_mr(c, X_R13, 0, ipost2 ? X_RCX : X_R10);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                        x_add64_ri(c, X_R13, 16);
                    }
                    x_jmp(c, cu->tc.pc_labels[ainc2]);
                    tb_bind(c, m2_miss);
                }
            }
        }
#endif
        if (is_f2) {
            tc_flush_tos(&cu->tc);
        } else if (cu->tc.vs_depth == 2 && tc_vs_uses_rax(cu->tc.vs[0].kind)) {
            tc_vs_flush_bottom(&cu->tc);
        }
#ifdef QJS_PROPERTY_IC
        if (is_f2 && next_pos < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos)) {
            uint8_t *cca_stub = tc_try_prepare_cca_stub(ctx, jrt, atom);
            if (cca_stub) {
                cu->tc.fn_has_cca_get = 1;
                int ibase = 0;
                uint32_t iloc = 0, isz = 0;
                if (tc_decode_get_slot(bc, next_pos, &ibase, &iloc, &isz)) {
                    uint32_t p_cm = next_pos + isz;
                    if (p_cm + 3 < bc_len && !tc_is_boundary(cu->tc.boundaries, p_cm) &&
                        bc[p_cm] == OP_call_method && get_u16(bc + p_cm + 1) == 1) {
                        uint32_t after_cm = p_cm + 3;
                        if (cu->tc.pc_labels[after_cm] < 0)
                            cu->tc.pc_labels[after_cm] = tb_new_label(c);
                        cu->tc.boundaries[after_cm >> 3] |= (uint8_t)(1u << (after_cm & 7));
                        int32_t cca_miss = tb_new_label(c);
                        x_cmp32_mi(c, X_R13, -8, JS_TAG_STRING);
                        x_jcc(c, X_CC_NE, cca_miss);
                        x_cmp32_mi(c, ibase, (int32_t)(iloc * 16 + 8), JS_TAG_INT);
                        x_jcc(c, X_CC_NE, cca_miss);
                        x_mov_rm(c, X_R8, X_R13, -16);
                        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_jcc(c, X_CC_LE, cca_miss);
                        x_mov32_rm(c, X_RCX, ibase, (int32_t)(iloc * 16));
                        x_call_stub(c, jrt, cca_stub);
                        x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                        x_jcc(c, X_CC_E, cca_miss);
                        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
                        x_jmp(c, cu->tc.pc_labels[after_cm]);
                        tb_bind(c, cca_miss);
                    }
                }
            }
        }
#endif
#ifdef QJS_PROPERTY_IC
        JSPropertyICSite *site = NULL;
        if (ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED) {
            if (cu->ic_slab && (pos >> 2) < cu->ic_slab->map_count)
                site = cu->ic_slab->map[pos >> 2];
            if (!site) {
                site = tc_compile_ic_site(ctx, b, bc + pos);
                if (js_property_ic_is_ptr(b->property_ic))
                    cu->ic_slab = b->property_ic;
            }
        }
        int has_homo_mega = (tjit_ic_is_site_ptr(site) && site->megamorphic &&
                             (tjit_ic_has_homo_mega(site, JS_IC_OWN) > 0 ||
                              (cu->tier == 1 && tjit_ic_get_homo_hint(site) != 0xFFFFu)));
        int use_mega_direct =
            (ctx->rt->property_ic_mode == 1 && b->property_ic == JS_IC_DISABLED) ||
            (site && ((uintptr_t)site & 1u) == 0 && site->megamorphic && !has_homo_mega);
        uint8_t *mg_stub = (use_mega_direct && jrt) ? tjit_ensure_mega_get_stub(jrt) : NULL;
        uint8_t *pm_stub = (!use_mega_direct && site && ((uintptr_t)site & 1u) == 0 && jrt)
                               ? tjit_ensure_ic_poly_mega_get_stub(jrt)
                               : NULL;

        if (use_mega_direct || has_homo_mega || tc_pic_site_has_getter(site))
            tc_sc_clear_xmm_unpinned(&cu->tc);
        /* G4-2a + G6-1a: Zero-stack chained OP_get_field at vs_depth == 1 OR 2 (`this.state.start = this.state.pos`)! */
        if (cu->dfg.valid && !is_f2 && cu->tc.vs_depth >= 1 &&
            cu->tc.vs[cu->tc.vs_depth - 1].kind == TJIT_VS_BORROW && site &&
            ((uintptr_t)site & 1u) == 0 && !site->megamorphic && site->count == 1 &&
            site->primary.kind == JS_IC_OWN && site->primary.slot <= 4096u) {
            int ti_k = cu->tc.vs_depth - 1;
            uint8_t br_k = cu->tc.vs[ti_k].base_reg;
            int32_t bd_k = cu->tc.vs[ti_k].disp;
            int sid_k =
                (br_k == X_RBX && bd_k == (int32_t)offsetof(TJitState, this_obj))
                    ? TJIT_SC_MAX
                    : ((br_k == X_R14 && bd_k >= 0 && (uint32_t)(bd_k >> 4) < TJIT_DFG_LOC_MAX)
                           ? (bd_k >> 4)
                           : ((br_k == X_R15 && bd_k >= 0 &&
                               (uint32_t)(bd_k >> 4) < TJIT_DFG_ARG_MAX)
                                  ? ((int)TJIT_DFG_LOC_MAX + (bd_k >> 4))
                                  : -1));
            uint8_t sh_k =
                (sid_k >= 0 && cu->dfg.dfg_sh && cu->dfg.reached[pos])
                    ? cu->dfg.dfg_sh[(size_t)pos * (size_t)TJIT_DFG_SH_STRIDE + (size_t)sid_k]
                    : 0u;
            if (sh_k > 0u && sh_k < 64u && cu->dfg.shapes[sh_k].shape == site->primary.shape) {
                x_mov_rm(c, X_R8, br_k, bd_k);
                x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                x_load_jsval(c, X_RAX, X_RDX, X_R9, (int32_t)(site->primary.slot * 16u));
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                cu->tc.vs[ti_k].kind = TJIT_VS_VAL_REG;
                break;
            }
        }
        if (!is_f2 && cu->tc.vs_depth >= 1 &&
            (cu->tc.vs[cu->tc.vs_depth - 1].kind == TJIT_VS_BORROW ||
             cu->tc.vs[cu->tc.vs_depth - 1].kind == TJIT_VS_VAL_REG) &&
            ((use_mega_direct && mg_stub) || (site && ((uintptr_t)site & 1u) == 0 && pm_stub))) {
            int ti = cu->tc.vs_depth - 1;
            int is_vreg = (cu->tc.vs[ti].kind == TJIT_VS_VAL_REG);
            uint8_t sp_x3 = (ti == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind)) ? cu->tc.vs[0].kind : 0;
            uint8_t breg = cu->tc.vs[ti].base_reg;
            int32_t bdisp = cu->tc.vs[ti].disp;
            int32_t cont = tb_new_label(c), slow_res = tb_new_label(c), fb_push = tb_new_label(c);
            int32_t fin_v = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, pos, slow_res, -1, atom, 0);
            if (is_vreg) {
                x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, fb_push);
                x_mov_rr(c, X_R8, X_RAX);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, fb_push);
            } else {
                x_cmp32_mi(c, breg, bdisp + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, fb_push);
                x_mov_rm(c, X_R8, breg, bdisp);
            }
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            int32_t miss_unsp = tb_new_label(c), miss_spilled = tb_new_label(c);
            int32_t exc_vr = is_vreg ? tb_new_label(c) : cu->tc.exit_exception_lbl;
            if (use_mega_direct) {
                if (sp_x3)
                    tc_emit_push_vslot_code(c, sp_x3, 0, 0, 0, 0);
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, mg_stub);
                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                x_jcc(c, X_CC_E, sp_x3 ? miss_spilled : miss_unsp);
                if (sp_x3) {
                    x_sub64_ri(c, X_R13, 16);
                    tc_emit_reload_xmm3_from_r13(c, sp_x3);
                }
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
            } else {
                tc_emit_pic_get_fast_ex(c, &cu->tc, ctx, jrt, site, atom, bc + pos + 5,
                                        (cu->tier >= 2 ? 2 : (bc_len <= 512u ? 16 : 0)), fin_v,
                                        miss_unsp, exc_vr, pm_stub, sp_x3, miss_spilled);
            }
            tb_bind(c, fin_v);
            if (is_vreg)
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            {
                struct TJitColdGf cg;
                memset(&cg, 0, sizeof(cg));
                cg.kind = 4;
                cg.is_vreg = (uint8_t)is_vreg;
                cg.sp_x3 = sp_x3;
                cg.base_reg = breg;
                cg.disp = bdisp;
                cg.fb_lbl = miss_unsp;
                cg.fb_spilled = miss_spilled;
                cg.fb_push = fb_push;
                cg.exc_vr = exc_vr;
                cg.slow_res = slow_res;
                cg.slow_gf = slow;
                cg.cont = cont;
                tc_add_cold_gf(&cu->tc, cg);
            }
            tb_bind(c, cont);
            cu->tc.vs[ti].kind = TJIT_VS_VAL_REG;
            break;
        }
        tc_flush_tos(&cu->tc);
        int32_t cont = tb_new_label(c);
        int32_t slow =
            tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, pos, cont, -1, atom, (uint32_t)is_f2);
        if ((use_mega_direct && mg_stub) || (site && ((uintptr_t)site & 1u) == 0 && pm_stub)) {
            int32_t finish_val = tb_new_label(c);
            TJitStrProtoInfo gf_sp;
            memset(&gf_sp, 0, sizeof(gf_sp));
            if (is_f2 || !(cu->tier >= 2 && site && ((uintptr_t)site & 1u) == 0 &&
                           site->count >= 1 && !site->megamorphic)) {
                tc_classify_str_proto(ctx, atom, &gf_sp);
            }
            int32_t try_str_proto = (atom == JS_ATOM_length || gf_sp.mode) ? tb_new_label(c) : slow;

            x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, try_str_proto);
            x_mov_rm(c, X_R8, X_R13, -16);
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            if (use_mega_direct) {
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, mg_stub);
                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                x_jcc(c, X_CC_E, slow);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                if (atom == JS_ATOM_length || gf_sp.mode)
                    x_jmp(c, finish_val);
            } else {
                tc_emit_pic_get_fast(c, &cu->tc, ctx, jrt, site, atom, bc + pos + 5,
                                     is_f2 | (cu->tier >= 2 ? 2 : (bc_len <= 512u ? 16 : 0)),
                                     finish_val, slow, cu->tc.exit_exception_lbl, pm_stub);
                if (atom == JS_ATOM_length || gf_sp.mode)
                    x_jmp(c, finish_val);
            }

            if (atom == JS_ATOM_length) {
                int32_t try_rope = tb_new_label(c);
                tb_bind(c, try_str_proto);
                x_mov32_rm(c, X_RDX, X_R13, -8);
                x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                x_jcc(c, X_CC_NE, try_rope);
                x_mov_rm(c, X_R8, X_R13, -16);
                x_mov32_rm(c, X_RAX, X_R8, 0);
                x_and32_ri(c, X_RAX, 0x7FFFFFFF);
                x_mov_ri32(c, X_RDX, JS_TAG_INT);
                x_jmp(c, finish_val);

                tb_bind(c, try_rope);
                x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                x_jcc(c, X_CC_NE, slow);
                x_mov_rm(c, X_R8, X_R13, -16);
                x_mov32_rm(c, X_RAX, X_R8, offsetof(JSStringRope, len));
                x_mov_ri32(c, X_RDX, JS_TAG_INT);
            } else if (gf_sp.mode) {
                tb_bind(c, try_str_proto);
                x_mov32_rm(c, X_RCX, X_R13, -8);
                x_lea(c, X_RAX, X_RCX, 7);
                x_cmp32_ri(c, X_RAX, 1);
                x_jcc(c, X_CC_A, slow);
                tc_emit_str_proto_guard_load(c, &gf_sp, atom, slow);
            }

            tb_bind(c, finish_val);
            if (is_f2) {
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
            } else {
                int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
                x_load_jsval(c, X_RCX, X_R9, X_R13, -16);
                x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
                x_mov_rr(c, X_RAX, X_RCX);
                x_mov32_rr(c, X_RDX, X_R9);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, slow_fr);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            }
            tb_bind(c, cont);
            break;
        }
#else
        tc_flush_tos(&cu->tc);
        int32_t cont = tb_new_label(c);
        int32_t slow =
            tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, pos, cont, -1, atom, (uint32_t)is_f2);
#endif
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_put_field: {
        uint32_t atom = get_u32(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_PUT_FIELD, pos, cont, -1, atom, 0);
#ifdef QJS_PROPERTY_IC
        JSPropertyICSite *site = NULL;
        if (ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED) {
            if (cu->ic_slab && (pos >> 2) < cu->ic_slab->map_count)
                site = cu->ic_slab->map[pos >> 2];
            if (!site) {
                site = tc_compile_ic_site(ctx, b, bc + pos);
                if (js_property_ic_is_ptr(b->property_ic))
                    cu->ic_slab = b->property_ic;
            }
        }
        int use_mega_put = (ctx->rt->property_ic_mode == 1 && b->property_ic == JS_IC_DISABLED) ||
                           (site && ((uintptr_t)site & 1u) == 0 && site->megamorphic);
        uint8_t *mp_stub = (use_mega_put && jrt) ? tjit_ensure_mega_put_stub(jrt) : NULL;
        uint8_t *pmp_stub = (!use_mega_put && site && ((uintptr_t)site & 1u) == 0 && jrt)
                                ? tjit_ensure_ic_poly_mega_put_stub(jrt)
                                : NULL;
        /* Zero-stack, zero-obj-RC fast path when vs[0] is TJIT_VS_BORROW (obj.prop = expr)!
             * Uses ONLY R8, R9, R10, R11, RCX before commit so RAX/RDX/XMM0 in vs[1] stay 100% intact on miss! */
        if (cu->tc.lbbv_active && !cu->tc.lbbv_is_str && cu->tc.lbbv_shape &&
            cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_BORROW) {
            uint8_t br_l = cu->tc.vs[0].base_reg;
            int32_t bd_l = cu->tc.vs[0].disp;
            int sid_l =
                (br_l == X_RBX && bd_l == (int32_t)offsetof(TJitState, this_obj))
                    ? 12
                    : ((br_l == X_R14 && bd_l >= 0 && (bd_l >> 4) < 8)
                           ? (bd_l >> 4)
                           : ((br_l == X_R15 && bd_l >= 0 && (bd_l >> 4) < 4) ? (8 + (bd_l >> 4))
                                                                              : -1));
            uint32_t lslot_p = 0;
            if (sid_l == (int)cu->tc.lbbv_sid &&
                tc_lbbv_resolve_shape_put(cu->tc.lbbv_shape, atom, &lslot_p) == TJIT_LBBV_REPLACE) {
                tc_emit_known_replace_store(&cu->tc, br_l, bd_l, lslot_p, cont, slow);
                break;
            }
        }
        if (!cu->tc.lbbv_active && cu->dfg.valid && !use_mega_put && site &&
            ((uintptr_t)site & 1u) == 0 && !site->megamorphic && site->count == 1 &&
            site->primary.kind == JS_IC_REPLACE && site->primary.slot <= 4096u &&
            cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_BORROW) {
            uint8_t br_p = cu->tc.vs[0].base_reg;
            int32_t bd_p = cu->tc.vs[0].disp;
            int sid_p =
                (br_p == X_RBX && bd_p == (int32_t)offsetof(TJitState, this_obj))
                    ? TJIT_SC_MAX
                    : ((br_p == X_R14 && bd_p >= 0 && (uint32_t)(bd_p >> 4) < TJIT_DFG_LOC_MAX)
                           ? (bd_p >> 4)
                           : ((br_p == X_R15 && bd_p >= 0 &&
                               (uint32_t)(bd_p >> 4) < TJIT_DFG_ARG_MAX)
                                  ? ((int)TJIT_DFG_LOC_MAX + (bd_p >> 4))
                                  : -1));
            uint8_t sh_p =
                (sid_p >= 0 && cu->dfg.dfg_sh && cu->dfg.reached[pos])
                    ? cu->dfg.dfg_sh[(size_t)pos * (size_t)TJIT_DFG_SH_STRIDE + (size_t)sid_p]
                    : 0u;
            if (sh_p > 0u && sh_p < 64u && cu->dfg.shapes[sh_p].shape == site->primary.shape) {
                tc_emit_known_replace_store(&cu->tc, br_p, bd_p, site->primary.slot, cont, slow);
                break;
            }
        }
        int had_vs_put_fast = 0;
        if (!use_mega_put && site && ((uintptr_t)site & 1u) == 0 &&
            !(cu->tier >= 2 && site->count == 0) && cu->tc.vs_depth == 2 &&
            (cu->tc.vs[0].kind == TJIT_VS_BORROW || cu->tc.vs[0].kind == TJIT_VS_VAL_XMM3)) {
            had_vs_put_fast = 1;
            int obj_x3 = (cu->tc.vs[0].kind == TJIT_VS_VAL_XMM3);
            uint8_t *pt_vs_st = (!obj_x3 && jrt && cu->tc.vs[1].kind != TJIT_VS_VAL_REG)
                                    ? tjit_ensure_put_this_trans_stub(jrt)
                                    : NULL;
            int32_t vs_fb = tb_new_label(c), vs_sec = tb_new_label(c),
                    vs_slot_hit = tb_new_label(c), vs_st_ok = tb_new_label(c);
            int32_t vs_try_tr = pt_vs_st ? tb_new_label(c) : vs_fb;
            uint8_t breg0 = cu->tc.vs[0].base_reg;
            int32_t disp0 = cu->tc.vs[0].disp;
            if (obj_x3) {
                x_pshufd(c, 2, 3, 0xEE);
                x_movd_rx(c, X_R10, 2);
                x_cmp32_ri(c, X_R10, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, vs_fb);
                x_movq_rx(c, X_R8, 3);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, vs_fb);
            } else {
                x_cmp32_mi(c, breg0, disp0 + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, vs_fb);
                x_mov_rm(c, X_R8, breg0, disp0);
            }
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
            int nsec_p = (!site->megamorphic && site->count >= 2 && site->count <= 8 &&
                          site->secondary != NULL)
                             ? (int)(site->count - 1)
                             : 0;
            x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
            x_jcc(c, X_CC_NE, nsec_p > 0 ? vs_sec : vs_try_tr);
            x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_REPLACE);
            x_jcc(c, X_CC_NE, vs_try_tr);
            x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
            if (nsec_p > 0) {
                x_jmp(c, vs_slot_hit);
                tb_bind(c, vs_sec);
                x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICSite, secondary));
                x_test64_rr(c, X_R9, X_R9);
                x_jcc(c, X_CC_E, vs_fb);
                for (int wi = 0; wi < nsec_p; wi++) {
                    int32_t nx_w = (wi + 1 < nsec_p) ? tb_new_label(c) : vs_try_tr;
                    int32_t woff = (int32_t)(wi * sizeof(JSPropertyICWay));
                    x_cmp8_mi(c, X_R11, offsetof(JSPropertyICSite, count), (uint8_t)(wi + 1));
                    x_jcc(c, X_CC_BE, vs_fb);
                    x_cmp64_mr(c, X_R9, woff + (int32_t)offsetof(JSPropertyICWay, shape), X_R10);
                    x_jcc(c, X_CC_NE, nx_w);
                    x_cmp32_mi(c, X_R9, woff + (int32_t)offsetof(JSPropertyICWay, kind),
                               JS_IC_REPLACE);
                    x_jcc(c, X_CC_NE, vs_try_tr);
                    x_mov32_rm(c, X_RCX, X_R9, woff + (int32_t)offsetof(JSPropertyICWay, slot));
                    x_jmp(c, vs_slot_hit);
                    if (wi + 1 < nsec_p)
                        tb_bind(c, nx_w);
                }
                tb_bind(c, vs_slot_hit);
            }
            x_shl64_ri(c, X_RCX, 4);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_add64_rr(c, X_R9, X_RCX);
            x_mov32_rm(c, X_RCX, X_R9, 8);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_NS, vs_st_ok);
            x_mov_rm(c, X_R10, X_R9, 0);
            if (obj_x3) {
                x_cmp64_rr(c, X_R10, X_R8);
                x_jcc(c, X_CC_E, vs_fb);
            }
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, vs_fb);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, vs_st_ok);
            /* Committed! Store vs[1] directly into [R9]! */
            if (cu->tc.vs[1].kind == TJIT_VS_CONST_IMM) {
                x_mov_mi32(c, X_R9, 0, cu->tc.vs[1].imm);
                x_mov_mi32(c, X_R9, 4, cu->tc.vs[1].imm < 0 ? -1 : 0);
                x_mov_mi32(c, X_R9, 8, cu->tc.vs[1].tag);
            } else if (cu->tc.vs[1].kind == TJIT_VS_INT_RAX ||
                       cu->tc.vs[1].kind == TJIT_VS_BOOL_RAX) {
                x_mov32_mr(c, X_R9, 0, X_RAX);
                x_mov_mi32(c, X_R9, 8,
                           cu->tc.vs[1].kind == TJIT_VS_BOOL_RAX ? JS_TAG_BOOL : JS_TAG_INT);
            } else if (cu->tc.vs[1].kind == TJIT_VS_F64_XMM0) {
                x_movq_rx(c, X_RAX, 0);
                x_mov_mr(c, X_R9, 0, X_RAX);
                x_mov_mi32(c, X_R9, 8, JS_TAG_FLOAT64);
            } else if (cu->tc.vs[1].kind == TJIT_VS_VAL_REG) {
                x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
            } else {
                x_load_jsval(c, X_RAX, X_RDX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
            }
            if (obj_x3)
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jmp(c, cont);

            /* G6-5b: Zero-stack, zero-obj-RC JS_IC_TRANSITION / RESIZE on borrowed receiver (`node.left = expr`)! */
            if (pt_vs_st) {
                int32_t tr_miss_restore = tb_new_label(c);
                tb_bind(c, vs_try_tr);
                /* Save RAX / XMM0 if vs[1] uses them across put_this_trans_stub (pure ASM stub, XMM0 untouched!) */
                if (cu->tc.vs[1].kind == TJIT_VS_INT_RAX || cu->tc.vs[1].kind == TJIT_VS_BOOL_RAX) {
                    x_movsxd(c, X_RSI, X_RAX);
                    x_mov_ri32(c, X_RDI,
                               cu->tc.vs[1].kind == TJIT_VS_BOOL_RAX ? JS_TAG_BOOL : JS_TAG_INT);
                    x_movd_xr(c, 2, X_RAX);
                } else if (cu->tc.vs[1].kind == TJIT_VS_F64_XMM0) {
                    x_movq_rx(c, X_RSI, 0);
                    x_mov_ri32(c, X_RDI, JS_TAG_FLOAT64);
                } else if (cu->tc.vs[1].kind == TJIT_VS_CONST_IMM) {
                    if (cu->tc.vs[1].imm == 0)
                        x_xor32_rr(c, X_RSI, X_RSI);
                    else
                        x_mov_ri32(c, X_RSI, cu->tc.vs[1].imm);
                    x_movsxd(c, X_RSI, X_RSI);
                    x_mov_ri32(c, X_RDI, cu->tc.vs[1].tag);
                } else {
                    x_load_jsval(c, X_RSI, X_RDI, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                }
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, pt_vs_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, tr_miss_restore);
                x_jmp(c, cont);
                tb_bind(c, tr_miss_restore);
                if (cu->tc.vs[1].kind == TJIT_VS_INT_RAX || cu->tc.vs[1].kind == TJIT_VS_BOOL_RAX)
                    x_movd_rx(c, X_RAX, 2);
            }
            tb_bind(c, vs_fb);
        }
        tc_flush_tos(&cu->tc);
        if ((use_mega_put && mp_stub) || (site && ((uintptr_t)site & 1u) == 0 && pmp_stub)) {
            x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_R8, X_R13, -32);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow);
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            if (use_mega_put) {
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, mp_stub);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, slow);
            } else if (had_vs_put_fast || (cu->tier >= 2 && site->count == 0)) {
                /* G7-1: vs fast path already tested primary + secondary + put_this_trans_stub -> call pmp_stub directly! */
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, pmp_stub);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, slow);
            } else {
                int32_t poly_put = tb_new_label(c);
                int32_t try_trans = tb_new_label(c);
                int32_t store_ok = tb_new_label(c);
                uint8_t *pt_stub = tjit_ensure_put_trans_stub(jrt);
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
                x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
                x_jcc(c, X_CC_NE, poly_put);
                x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_REPLACE);
                x_jcc(c, X_CC_NE, pt_stub ? try_trans : poly_put);
                x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
                x_shl64_ri(c, X_RCX, 4);
                x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                x_add64_rr(c, X_R9, X_RCX);
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, store_ok);
                x_cmp64_rr(c, X_RAX, X_R8);
                x_jcc(c, X_CC_E, slow);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, slow);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                tb_bind(c, store_ok);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
                x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_sub64_ri(c, X_R13, 32);
                x_jmp(c, cont);

                if (pt_stub) {
                    tb_bind(c, try_trans);
                    x_add64_ri(c, X_R11, offsetof(JSPropertyICSite, primary));
                    x_call_stub(c, jrt, pt_stub);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_E, cont);
                    x_jmp(c, slow);
                }
                tb_bind(c, poly_put);
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, pmp_stub);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, slow);
            }
            tb_bind(c, cont);
            break;
        }
#else
        tc_flush_tos(&cu->tc);
#endif
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }

    /* Dense Array / TypedArray Indexed Access (G5-2 LICM + G5-3 VS-native!) */
    case OP_get_array_el: {
        int ge_d2 =
            (cu->tc.vs_depth == 2 &&
             (cu->tc.vs[0].kind == TJIT_VS_BORROW || cu->tc.vs[0].kind == TJIT_VS_VAL_REG ||
              cu->tc.vs[0].kind == TJIT_VS_VAL_XMM3) &&
             ((cu->tc.vs[1].kind == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT &&
               cu->tc.vs[1].imm >= 0) ||
              cu->tc.vs[1].kind == TJIT_VS_BORROW || cu->tc.vs[1].kind == TJIT_VS_INT_RAX ||
              (cu->tc.vs[0].kind != TJIT_VS_VAL_REG && cu->tc.vs[1].kind == TJIT_VS_VAL_REG)));
        int ge_d1 = (cu->tc.vs_depth == 1 &&
                     ((cu->tc.vs[0].kind == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT &&
                       cu->tc.vs[0].imm >= 0) ||
                      cu->tc.vs[0].kind == TJIT_VS_BORROW || cu->tc.vs[0].kind == TJIT_VS_INT_RAX ||
                      cu->tc.vs[0].kind == TJIT_VS_VAL_REG));
        if (ge_d2 || ge_d1) {
            int d1 = ge_d1;
            int idx_si = d1 ? 0 : 1;
            uint8_t k_obj = d1 ? 0 : cu->tc.vs[0].kind;
            uint8_t k1 = cu->tc.vs[idx_si].kind;
            int obj_owned = d1 || (k_obj == TJIT_VS_VAL_REG) || (k_obj == TJIT_VS_VAL_XMM3);
            int32_t vs_ge_fb = tb_new_label(c), vs_ge_hit = tb_new_label(c),
                    vs_ge_done = tb_new_label(c), vs_ge_sres = tb_new_label(c);
            int32_t vs_ge_sl = tc_add_slow(&cu->tc, TJIT_SLOW_GET_EL, pos, vs_ge_sres, -1, 0, 0);
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

            /* Load index into ECX WITHOUT clobbering RAX:RDX, XMM3, or [R13-16]! */
            if (k1 == TJIT_VS_CONST_IMM) {
                x_mov_ri32(c, X_RCX, cu->tc.vs[idx_si].imm);
            } else if (k1 == TJIT_VS_INT_RAX) {
                x_mov32_rr(c, X_RCX, X_RAX);
            } else if (k1 == TJIT_VS_VAL_REG) {
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, vs_ge_fb);
                x_mov32_rr(c, X_RCX, X_RAX);
            } else {
                uint8_t ib = cu->tc.vs[idx_si].base_reg;
                int32_t idp = cu->tc.vs[idx_si].disp;
                TJitSlotEntry *ise = (ib == X_R14 || ib == X_R15)
                                         ? tc_sc_find(&cu->tc, ib == X_R15, (uint32_t)idp >> 4)
                                         : NULL;
                if (ise && ise->ktag == TJIT_KTAG_INT) {
                    if (ise->xmm >= 4)
                        x_movd_rx(c, X_RCX, ise->xmm);
                    else
                        x_mov32_rm(c, X_RCX, ib, idp);
                } else {
                    x_cmp32_mi(c, ib, idp + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, vs_ge_fb);
                    x_mov32_rm(c, X_RCX, ib, idp);
                }
            }
            {
                int32_t vs_ge_ta = tb_new_label(c), vs_ge_i32 = tb_new_label(c);
                if (d1) {
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, vs_ge_fb);
                    x_mov_rm(c, X_R8, X_R13, -16);
                    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, vs_ge_fb);
                } else if (k_obj == TJIT_VS_VAL_REG) {
                    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, vs_ge_fb);
                    x_mov_rr(c, X_R8, X_RAX);
                    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, vs_ge_fb);
                } else if (k_obj == TJIT_VS_VAL_XMM3) {
                    x_pshufd(c, 2, 3, 0xEE);
                    x_movd_rx(c, X_R10, 2);
                    x_cmp32_ri(c, X_R10, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, vs_ge_fb);
                    x_movq_rx(c, X_R8, 3);
                    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, vs_ge_fb);
                } else {
                    x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, vs_ge_fb);
                    x_mov_rm(c, X_R8, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                }
                x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
                x_cmp32_rr(c, X_RCX, X_R10);
                x_jcc(c, X_CC_AE, vs_ge_fb);
                int32_t vs_ge_fast = tb_new_label(c);
                x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
                x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
                x_jcc(c, X_CC_E, vs_ge_fast);
                x_cmp32_ri(c, X_R9, JS_CLASS_ARGUMENTS);
                x_jcc(c, X_CC_NE, vs_ge_ta);
                tb_bind(c, vs_ge_fast);
                x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
                x_jcc(c, X_CC_E, vs_ge_fb);

                x_shl64_ri(c, X_RCX, 4);
                x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
                x_add64_rr(c, X_R9, X_RCX);
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_jmp(c, vs_ge_hit);

                tb_bind(c, vs_ge_ta);
                x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
                x_jcc(c, X_CC_B, vs_ge_fb);
                x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
                x_jcc(c, X_CC_A, vs_ge_fb);
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
                x_test64_rr(c, X_R10, X_R10);
                x_jcc(c, X_CC_E, vs_ge_fb);
                x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
                x_jcc(c, X_CC_NE, vs_ge_fb);

                int32_t vs_u8_ok = tb_new_label(c);
                x_cmp32_ri(c, X_R9, JS_CLASS_UINT8_ARRAY);
                x_jcc(c, X_CC_NE, vs_ge_i32);
                tb_bind(c, vs_u8_ok);
                x_mov32_rr(c, X_RCX, X_RCX);
                x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint8_ptr));
                x_movzx8_rm_idx(c, X_RAX, X_R9, X_RCX, 0, 0);
                x_xor32_rr(c, X_RDX, X_RDX);
                x_jmp(c, vs_ge_hit);

                tb_bind(c, vs_ge_i32);
                {
                    int32_t vs_ge_u32 = tb_new_label(c), vs_ge_f64 = tb_new_label(c),
                            vs_ge_f32 = tb_new_label(c), vs_ge_u8c = tb_new_label(c);
                    x_cmp32_ri(c, X_R9, JS_CLASS_INT32_ARRAY);
                    x_jcc(c, X_CC_NE, vs_ge_u32);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    x_shl64_ri(c, X_RCX, 2);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int32_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_mov32_rm(c, X_RAX, X_R9, 0);
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, vs_ge_hit);

                    tb_bind(c, vs_ge_u32);
                    {
                        int32_t vs_u32_hi = tb_new_label(c);
                        x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
                        x_jcc(c, X_CC_NE, vs_ge_f64);
                        x_mov32_rr(c, X_RCX, X_RCX);
                        x_shl64_ri(c, X_RCX, 2);
                        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int32_ptr));
                        x_add64_rr(c, X_R9, X_RCX);
                        x_mov32_rm(c, X_RAX, X_R9, 0);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, vs_u32_hi);
                        x_xor32_rr(c, X_RDX, X_RDX);
                        x_jmp(c, vs_ge_hit);
                        tb_bind(c, vs_u32_hi);
                        x_cvtsi2sd64(c, 1, X_RAX);
                        x_movq_rx(c, X_RAX, 1);
                        x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                        x_jmp(c, vs_ge_hit);
                    }

                    tb_bind(c, vs_ge_f64);
                    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
                    x_jcc(c, X_CC_NE, vs_ge_f32);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    x_shl64_ri(c, X_RCX, 3);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.double_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_mov_rm(c, X_RAX, X_R9, 0);
                    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                    x_jmp(c, vs_ge_hit);

                    tb_bind(c, vs_ge_f32);
                    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
                    x_jcc(c, X_CC_NE, vs_ge_u8c);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    x_shl64_ri(c, X_RCX, 2);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_cvtss2sd_rm(c, 1, X_R9, 0);
                    x_movq_rx(c, X_RAX, 1);
                    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                    x_jmp(c, vs_ge_hit);

                    tb_bind(c, vs_ge_u8c);
                    int32_t vs_ge_u16 = tb_new_label(c), vs_ge_i16 = tb_new_label(c),
                            vs_ge_i8 = tb_new_label(c);
                    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
                    x_jcc(c, X_CC_E, vs_u8_ok);

                    tb_bind(c, vs_ge_u16);
                    x_cmp32_ri(c, X_R9, JS_CLASS_UINT16_ARRAY);
                    x_jcc(c, X_CC_NE, vs_ge_i16);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    x_shl64_ri(c, X_RCX, 1);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint8_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_movzx16_rm(c, X_RAX, X_R9, 0);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, vs_ge_hit);

                    tb_bind(c, vs_ge_i16);
                    x_cmp32_ri(c, X_R9, JS_CLASS_INT16_ARRAY);
                    x_jcc(c, X_CC_NE, vs_ge_i8);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    x_shl64_ri(c, X_RCX, 1);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint8_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_movsx16_rm(c, X_RAX, X_R9, 0);
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, vs_ge_hit);

                    tb_bind(c, vs_ge_i8);
                    x_cmp32_ri(c, X_R9, JS_CLASS_INT8_ARRAY);
                    x_jcc(c, X_CC_NE, vs_ge_fb);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint8_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_movsx8_rm(c, X_RAX, X_R9, 0);
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, vs_ge_hit);
                }
            }

            tb_bind(c, vs_ge_hit);
            if (obj_owned)
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            if (d1)
                x_sub64_ri(c, X_R13, 16);
            x_jmp(c, vs_ge_done);

            tb_bind(c, vs_ge_fb);
            tc_flush_tos(&cu->tc);
            {
                uint8_t *ge_tl_st = jrt ? tjit_ensure_get_el_tail_stub(jrt, 0) : NULL;
                if (ge_tl_st) {
                    x_call_stub(c, jrt, ge_tl_st);
                    tc_sc_emit_reload_live_xmm(c, &cu->tc);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, vs_ge_sl);
                } else {
                    x_jmp(c, vs_ge_sl);
                }
            }
            tb_bind(c, vs_ge_sres);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);

            tb_bind(c, vs_ge_done);
            cu->tc.vs_depth = 1;
            cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
            break;
        }
        tc_flush_tos(&cu->tc);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_EL, pos, cont, -1, 0, 0);
        uint8_t *ge_tail = jrt ? tjit_ensure_get_el_tail_stub(jrt, 0) : NULL;
        int32_t tail_lbl = ge_tail ? tb_new_label(c) : slow;
        x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
        x_jcc(c, X_CC_NE, tail_lbl);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, tail_lbl);
        x_mov_rm(c, X_R8, X_R13, -32);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        x_mov32_rm(c, X_RCX, X_R13, -16);
        x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
        x_cmp32_rr(c, X_RCX, X_R10);
        x_jcc(c, X_CC_AE, tail_lbl);
        int32_t ge_fast_cls = tb_new_label(c);
        x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, ge_fast_cls);
        x_cmp32_ri(c, X_R9, JS_CLASS_ARGUMENTS);
        x_jcc(c, X_CC_NE, tail_lbl);
        tb_bind(c, ge_fast_cls);
        {
            size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
            x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
            x_jcc(c, X_CC_E, tail_lbl);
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
            x_jmp(c, cont);
            tb_bind(c, tail_lbl);
            x_call_stub(c, jrt, ge_tail);
            tc_sc_emit_reload_live_xmm(c, &cu->tc);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, slow);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_put_array_el: {
        int32_t cont = tb_new_label(c);
        /* G5-3: Zero-stack-push OP_put_array_el when vs_depth == 2 ([R13-16]=obj, vs[0]=idx, vs[1]=val)
             * or vs_depth == 1 ([R13-32]=obj, [R13-16]=idx, vs[0]=val) — e.g. `w[j++] = xl & 0xfffffff` in crypto! */
        if (cu->tc.vs_depth == 2 || cu->tc.vs_depth == 1) {
            int d2 = (cu->tc.vs_depth == 2);
            uint8_t ki = d2 ? cu->tc.vs[0].kind : 0;
            uint8_t kv = d2 ? cu->tc.vs[1].kind : cu->tc.vs[0].kind;
            /* Avoid conflict where both vs[0] and vs[1] use RAX (already impossible by VS invariant!) */
            if (!d2 ||
                (ki == TJIT_VS_INT_XMM3 || ki == TJIT_VS_BORROW ||
                 (ki == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT) ||
                 ((ki == TJIT_VS_INT_RAX || ki == TJIT_VS_VAL_REG) && !tc_vs_uses_rax(kv)))) {
                int32_t vs_pe_fb = tb_new_label(c), vs_pe_el_ok = tb_new_label(c);
                int32_t obj_off = d2 ? -16 : -32;
                size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
                uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

                /* Use ONLY R8, R9, R10, R11, RCX before commit so RAX/RDX/XMM0/XMM3 stay intact! */
                x_cmp32_mi(c, X_R13, obj_off + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, vs_pe_fb);
                x_mov_rm(c, X_R8, X_R13, obj_off);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, vs_pe_fb);
                if (d2) {
                    if (ki == TJIT_VS_INT_XMM3) {
                        x_movd_rx(c, X_RCX, 3);
                    } else if (ki == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_RCX, X_RAX);
                    } else if (ki == TJIT_VS_CONST_IMM) {
                        x_mov_ri32(c, X_RCX, cu->tc.vs[0].imm);
                    } else if (ki == TJIT_VS_VAL_REG) {
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vs_pe_fb);
                        x_mov32_rr(c, X_RCX, X_RAX);
                    } else {
                        uint8_t kb = cu->tc.vs[0].base_reg;
                        int32_t kdp = cu->tc.vs[0].disp;
                        TJitSlotEntry *kse =
                            (kb == X_R14 || kb == X_R15)
                                ? tc_sc_find(&cu->tc, kb == X_R15, (uint32_t)kdp >> 4)
                                : NULL;
                        if (kse && kse->ktag == TJIT_KTAG_INT) {
                            if (kse->xmm >= 4)
                                x_movd_rx(c, X_RCX, kse->xmm);
                            else
                                x_mov32_rm(c, X_RCX, kb, kdp);
                        } else {
                            x_cmp32_mi(c, kb, kdp + 8, JS_TAG_INT);
                            x_jcc(c, X_CC_NE, vs_pe_fb);
                            x_mov32_rm(c, X_RCX, kb, kdp);
                        }
                    }
                } else {
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, vs_pe_fb);
                    x_mov32_rm(c, X_RCX, X_R13, -16);
                }
                x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
                x_cmp32_rr(c, X_RCX, X_R10);
                x_jcc(c, X_CC_AE, vs_pe_fb);
                int32_t vs_pe_ta = tb_new_label(c), vs_pe_done_ta = tb_new_label(c);
                x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
                x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
                x_jcc(c, X_CC_NE, vs_pe_ta);
                x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
                x_jcc(c, X_CC_E, vs_pe_fb);

                x_shl64_ri(c, X_RCX, 4);
                x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
                x_add64_rr(c, X_R9, X_RCX);
                x_mov32_rm(c, X_R11, X_R9, 8);
                x_test32_rr(c, X_R11, X_R11);
                x_jcc(c, X_CC_NS, vs_pe_el_ok);
                x_mov_rm(c, X_R10, X_R9, 0);
                x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, vs_pe_fb);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                tb_bind(c, vs_pe_el_ok);

                int vi = d2 ? 1 : 0;
                if (kv == TJIT_VS_INT_RAX || kv == TJIT_VS_BOOL_RAX) {
                    x_mov32_mr(c, X_R9, 0, X_RAX);
                    x_mov_mi32(c, X_R9, 8, kv == TJIT_VS_BOOL_RAX ? JS_TAG_BOOL : JS_TAG_INT);
                } else if (kv == TJIT_VS_F64_XMM0) {
                    x_movsd_mr(c, X_R9, 0, 0);
                    x_mov_mi32(c, X_R9, 8, JS_TAG_FLOAT64);
                } else if (kv == TJIT_VS_CONST_IMM) {
                    x_mov_mi32(c, X_R9, 0, cu->tc.vs[vi].imm);
                    x_mov_mi32(c, X_R9, 8, cu->tc.vs[vi].tag);
                } else if (kv == TJIT_VS_VAL_REG) {
                    x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
                } else {
                    x_load_jsval(c, X_RAX, X_RDX, cu->tc.vs[vi].base_reg, cu->tc.vs[vi].disp);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
                }
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_sub64_ri(c, X_R13, d2 ? 16 : 32);
                x_jmp(c, cont);

                tb_bind(c, vs_pe_ta);
                {
                    int32_t ta_i32 = tb_new_label(c), ta_f64 = tb_new_label(c);
                    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
                    x_jcc(c, X_CC_B, vs_pe_fb);
                    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
                    x_jcc(c, X_CC_A, vs_pe_fb);
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
                    x_test64_rr(c, X_R10, X_R10);
                    x_jcc(c, X_CC_E, vs_pe_fb);
                    x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
                    x_jcc(c, X_CC_NE, vs_pe_fb);
                    x_mov_rm(c, X_R10, X_R10, offsetof(JSTypedArray, buffer));
                    x_mov_rm(c, X_R10, X_R10, offsetof(JSObject, u.array_buffer));
                    x_test8_mi(c, X_R10, (int32_t)offsetof(JSArrayBuffer, immutable), 0xff);
                    x_jcc(c, X_CC_NE, vs_pe_fb);
                    x_mov32_rr(c, X_RCX, X_RCX);
                    int32_t ta_u8_do = tb_new_label(c);
                    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8_ARRAY);
                    x_jcc(c, X_CC_E, ta_u8_do);
                    x_cmp32_ri(c, X_R9, JS_CLASS_INT8_ARRAY);
                    x_jcc(c, X_CC_NE, ta_i32);
                    tb_bind(c, ta_u8_do);
                    /* Extract ToInt32/ToUint32 into R11 using ONLY R9/R10/XMM1 so R8/RCX/RAX/RDX/XMM0/XMM3 stay intact! */
                    if (kv == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_R11, X_RAX);
                    } else if (kv == TJIT_VS_F64_XMM0) {
                        x_cvttsd2si64(c, X_R11, 0);
                        x_mov_rr(c, X_R10, X_R11);
                        x_neg64(c, X_R10);
                        x_jcc(c, X_CC_O, vs_pe_fb);
                    } else if (kv == TJIT_VS_CONST_IMM && cu->tc.vs[vi].tag == JS_TAG_INT) {
                        x_mov_ri32(c, X_R11, cu->tc.vs[vi].imm);
                    } else if (kv == TJIT_VS_VAL_REG) {
                        int32_t vu8_f = tb_new_label(c), vu8_ok = tb_new_label(c);
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vu8_f);
                        x_mov32_rr(c, X_R11, X_RAX);
                        x_jmp(c, vu8_ok);
                        tb_bind(c, vu8_f);
                        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_NE, vs_pe_fb);
                        x_movq_xr(c, 1, X_RAX);
                        x_cvttsd2si64(c, X_R11, 1);
                        x_mov_rr(c, X_R10, X_R11);
                        x_neg64(c, X_R10);
                        x_jcc(c, X_CC_O, vs_pe_fb);
                        tb_bind(c, vu8_ok);
                    } else if (kv == TJIT_VS_BORROW) {
                        uint8_t vb = cu->tc.vs[vi].base_reg;
                        int32_t vdp = cu->tc.vs[vi].disp;
                        TJitSlotEntry *vse =
                            (vb == X_R14 || vb == X_R15)
                                ? tc_sc_find(&cu->tc, vb == X_R15, (uint32_t)vdp >> 4)
                                : NULL;
                        if (vse && vse->ktag == TJIT_KTAG_INT) {
                            if (vse->xmm >= 4)
                                x_movd_rx(c, X_R11, vse->xmm);
                            else
                                x_mov32_rm(c, X_R11, vb, vdp);
                        } else {
                            int32_t bu8_f = tb_new_label(c), bu8_ok = tb_new_label(c);
                            x_mov32_rm(c, X_R10, vb, vdp + 8);
                            x_test32_rr(c, X_R10, X_R10);
                            x_jcc(c, X_CC_NE, bu8_f);
                            x_mov32_rm(c, X_R11, vb, vdp);
                            x_jmp(c, bu8_ok);
                            tb_bind(c, bu8_f);
                            x_cmp32_ri(c, X_R10, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_NE, vs_pe_fb);
                            x_movsd_rm(c, 1, vb, vdp);
                            x_cvttsd2si64(c, X_R11, 1);
                            x_mov_rr(c, X_R10, X_R11);
                            x_neg64(c, X_R10);
                            x_jcc(c, X_CC_O, vs_pe_fb);
                            tb_bind(c, bu8_ok);
                        }
                    } else {
                        x_jmp(c, vs_pe_fb);
                    }
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint8_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_mov8_mr(c, X_R9, 0, X_R11);
                    x_jmp(c, vs_pe_done_ta);

                    int32_t ta_i32_do = tb_new_label(c);
                    tb_bind(c, ta_i32);
                    x_cmp32_ri(c, X_R9, JS_CLASS_INT32_ARRAY);
                    x_jcc(c, X_CC_E, ta_i32_do);
                    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
                    x_jcc(c, X_CC_NE, ta_f64);
                    tb_bind(c, ta_i32_do);
                    if (kv == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_R11, X_RAX);
                    } else if (kv == TJIT_VS_F64_XMM0) {
                        x_cvttsd2si64(c, X_R11, 0);
                        x_mov_rr(c, X_R10, X_R11);
                        x_neg64(c, X_R10);
                        x_jcc(c, X_CC_O, vs_pe_fb);
                    } else if (kv == TJIT_VS_CONST_IMM && cu->tc.vs[vi].tag == JS_TAG_INT) {
                        x_mov_ri32(c, X_R11, cu->tc.vs[vi].imm);
                    } else if (kv == TJIT_VS_VAL_REG) {
                        int32_t vi32_f = tb_new_label(c), vi32_ok = tb_new_label(c);
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vi32_f);
                        x_mov32_rr(c, X_R11, X_RAX);
                        x_jmp(c, vi32_ok);
                        tb_bind(c, vi32_f);
                        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_NE, vs_pe_fb);
                        x_movq_xr(c, 1, X_RAX);
                        x_cvttsd2si64(c, X_R11, 1);
                        x_mov_rr(c, X_R10, X_R11);
                        x_neg64(c, X_R10);
                        x_jcc(c, X_CC_O, vs_pe_fb);
                        tb_bind(c, vi32_ok);
                    } else if (kv == TJIT_VS_BORROW) {
                        uint8_t vb = cu->tc.vs[vi].base_reg;
                        int32_t vdp = cu->tc.vs[vi].disp;
                        TJitSlotEntry *vse =
                            (vb == X_R14 || vb == X_R15)
                                ? tc_sc_find(&cu->tc, vb == X_R15, (uint32_t)vdp >> 4)
                                : NULL;
                        if (vse && vse->ktag == TJIT_KTAG_INT) {
                            if (vse->xmm >= 4)
                                x_movd_rx(c, X_R11, vse->xmm);
                            else
                                x_mov32_rm(c, X_R11, vb, vdp);
                        } else {
                            int32_t bi32_f = tb_new_label(c), bi32_ok = tb_new_label(c);
                            x_mov32_rm(c, X_R10, vb, vdp + 8);
                            x_test32_rr(c, X_R10, X_R10);
                            x_jcc(c, X_CC_NE, bi32_f);
                            x_mov32_rm(c, X_R11, vb, vdp);
                            x_jmp(c, bi32_ok);
                            tb_bind(c, bi32_f);
                            x_cmp32_ri(c, X_R10, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_NE, vs_pe_fb);
                            x_movsd_rm(c, 1, vb, vdp);
                            x_cvttsd2si64(c, X_R11, 1);
                            x_mov_rr(c, X_R10, X_R11);
                            x_neg64(c, X_R10);
                            x_jcc(c, X_CC_O, vs_pe_fb);
                            tb_bind(c, bi32_ok);
                        }
                    } else {
                        x_jmp(c, vs_pe_fb);
                    }
                    x_shl64_ri(c, X_RCX, 2);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int32_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_mov32_mr(c, X_R9, 0, X_R11);
                    x_jmp(c, vs_pe_done_ta);

                    int32_t ta_u16 = tb_new_label(c), ta_u16_do = tb_new_label(c),
                            ta_f32 = tb_new_label(c);
                    tb_bind(c, ta_f64);
                    x_cmp32_ri(c, X_R9, JS_CLASS_UINT16_ARRAY);
                    x_jcc(c, X_CC_E, ta_u16_do);
                    x_cmp32_ri(c, X_R9, JS_CLASS_INT16_ARRAY);
                    x_jcc(c, X_CC_NE, ta_u16);
                    tb_bind(c, ta_u16_do);
                    if (kv == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_R11, X_RAX);
                    } else if (kv == TJIT_VS_F64_XMM0) {
                        x_cvttsd2si64(c, X_R11, 0);
                        x_mov_rr(c, X_R10, X_R11);
                        x_neg64(c, X_R10);
                        x_jcc(c, X_CC_O, vs_pe_fb);
                    } else if (kv == TJIT_VS_CONST_IMM && cu->tc.vs[vi].tag == JS_TAG_INT) {
                        x_mov_ri32(c, X_R11, cu->tc.vs[vi].imm);
                    } else if (kv == TJIT_VS_VAL_REG) {
                        int32_t vu16_f = tb_new_label(c), vu16_ok = tb_new_label(c);
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vu16_f);
                        x_mov32_rr(c, X_R11, X_RAX);
                        x_jmp(c, vu16_ok);
                        tb_bind(c, vu16_f);
                        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_NE, vs_pe_fb);
                        x_movq_xr(c, 1, X_RAX);
                        x_cvttsd2si64(c, X_R11, 1);
                        x_mov_rr(c, X_R10, X_R11);
                        x_neg64(c, X_R10);
                        x_jcc(c, X_CC_O, vs_pe_fb);
                        tb_bind(c, vu16_ok);
                    } else if (kv == TJIT_VS_BORROW) {
                        uint8_t vb = cu->tc.vs[vi].base_reg;
                        int32_t vdp = cu->tc.vs[vi].disp;
                        TJitSlotEntry *vse =
                            (vb == X_R14 || vb == X_R15)
                                ? tc_sc_find(&cu->tc, vb == X_R15, (uint32_t)vdp >> 4)
                                : NULL;
                        if (vse && vse->ktag == TJIT_KTAG_INT) {
                            if (vse->xmm >= 4)
                                x_movd_rx(c, X_R11, vse->xmm);
                            else
                                x_mov32_rm(c, X_R11, vb, vdp);
                        } else {
                            int32_t bu16_f = tb_new_label(c), bu16_ok = tb_new_label(c);
                            x_mov32_rm(c, X_R10, vb, vdp + 8);
                            x_test32_rr(c, X_R10, X_R10);
                            x_jcc(c, X_CC_NE, bu16_f);
                            x_mov32_rm(c, X_R11, vb, vdp);
                            x_jmp(c, bu16_ok);
                            tb_bind(c, bu16_f);
                            x_cmp32_ri(c, X_R10, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_NE, vs_pe_fb);
                            x_movsd_rm(c, 1, vb, vdp);
                            x_cvttsd2si64(c, X_R11, 1);
                            x_mov_rr(c, X_R10, X_R11);
                            x_neg64(c, X_R10);
                            x_jcc(c, X_CC_O, vs_pe_fb);
                            tb_bind(c, bu16_ok);
                        }
                    } else {
                        x_jmp(c, vs_pe_fb);
                    }
                    x_shl64_ri(c, X_RCX, 1);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint8_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_mov16_mr(c, X_R9, 0, X_R11);
                    x_jmp(c, vs_pe_done_ta);

                    tb_bind(c, ta_u16);
                    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
                    x_jcc(c, X_CC_NE, ta_f32);
                    if (kv == TJIT_VS_F64_XMM0) {
                        x_movapd_xx(c, 1, 0);
                    } else if (kv == TJIT_VS_INT_RAX) {
                        x_cvtsi2sd(c, 1, X_RAX);
                    } else if (kv == TJIT_VS_CONST_IMM && cu->tc.vs[vi].tag == JS_TAG_INT) {
                        x_mov_ri32(c, X_R11, cu->tc.vs[vi].imm);
                        x_cvtsi2sd(c, 1, X_R11);
                    } else if (kv == TJIT_VS_VAL_REG) {
                        int32_t vf_f = tb_new_label(c), vf_ok = tb_new_label(c);
                        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, vf_f);
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vs_pe_fb);
                        x_cvtsi2sd(c, 1, X_RAX);
                        x_jmp(c, vf_ok);
                        tb_bind(c, vf_f);
                        x_movq_xr(c, 1, X_RAX);
                        tb_bind(c, vf_ok);
                    } else if (kv == TJIT_VS_BORROW) {
                        uint8_t vb = cu->tc.vs[vi].base_reg;
                        int32_t vdp = cu->tc.vs[vi].disp;
                        TJitSlotEntry *vse =
                            (vb == X_R14 || vb == X_R15)
                                ? tc_sc_find(&cu->tc, vb == X_R15, (uint32_t)vdp >> 4)
                                : NULL;
                        if (vse && vse->ktag == TJIT_KTAG_F64) {
                            if (vse->xmm >= 4)
                                x_movapd_xx(c, 1, vse->xmm);
                            else
                                x_movsd_rm(c, 1, vb, vdp);
                        } else if (vse && vse->ktag == TJIT_KTAG_INT) {
                            if (vse->xmm >= 4) {
                                x_movd_rx(c, X_R11, vse->xmm);
                                x_cvtsi2sd(c, 1, X_R11);
                            } else {
                                x_cvtsi2sd_rm(c, 1, vb, vdp);
                            }
                        } else {
                            int32_t bf64_i = tb_new_label(c), bf64_ok = tb_new_label(c);
                            x_mov32_rm(c, X_R10, vb, vdp + 8);
                            x_cmp32_ri(c, X_R10, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_NE, bf64_i);
                            x_movsd_rm(c, 1, vb, vdp);
                            x_jmp(c, bf64_ok);
                            tb_bind(c, bf64_i);
                            x_test32_rr(c, X_R10, X_R10);
                            x_jcc(c, X_CC_NE, vs_pe_fb);
                            x_cvtsi2sd_rm(c, 1, vb, vdp);
                            tb_bind(c, bf64_ok);
                        }
                    } else {
                        x_jmp(c, vs_pe_fb);
                    }
                    x_shl64_ri(c, X_RCX, 3);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.double_ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_movsd_mr(c, X_R9, 0, 1);
                    x_jmp(c, vs_pe_done_ta);

                    tb_bind(c, ta_f32);
                    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
                    x_jcc(c, X_CC_NE, vs_pe_fb);
                    if (kv == TJIT_VS_F64_XMM0) {
                        x_cvtsd2ss(c, 1, 0);
                    } else if (kv == TJIT_VS_INT_RAX) {
                        x_cvtsi2ss(c, 1, X_RAX);
                    } else if (kv == TJIT_VS_CONST_IMM && cu->tc.vs[vi].tag == JS_TAG_INT) {
                        x_mov_ri32(c, X_R11, cu->tc.vs[vi].imm);
                        x_cvtsi2ss(c, 1, X_R11);
                    } else if (kv == TJIT_VS_VAL_REG) {
                        int32_t vf32_f = tb_new_label(c), vf32_ok = tb_new_label(c);
                        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, vf32_f);
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vs_pe_fb);
                        x_cvtsi2ss(c, 1, X_RAX);
                        x_jmp(c, vf32_ok);
                        tb_bind(c, vf32_f);
                        x_movq_xr(c, 1, X_RAX);
                        x_cvtsd2ss(c, 1, 1);
                        tb_bind(c, vf32_ok);
                    } else if (kv == TJIT_VS_BORROW) {
                        uint8_t vb = cu->tc.vs[vi].base_reg;
                        int32_t vdp = cu->tc.vs[vi].disp;
                        TJitSlotEntry *vse =
                            (vb == X_R14 || vb == X_R15)
                                ? tc_sc_find(&cu->tc, vb == X_R15, (uint32_t)vdp >> 4)
                                : NULL;
                        if (vse && vse->ktag == TJIT_KTAG_F64) {
                            if (vse->xmm >= 4) {
                                x_cvtsd2ss(c, 1, vse->xmm);
                            } else {
                                x_movsd_rm(c, 1, vb, vdp);
                                x_cvtsd2ss(c, 1, 1);
                            }
                        } else if (vse && vse->ktag == TJIT_KTAG_INT) {
                            if (vse->xmm >= 4)
                                x_movd_rx(c, X_R11, vse->xmm);
                            else
                                x_mov32_rm(c, X_R11, vb, vdp);
                            x_cvtsi2ss(c, 1, X_R11);
                        } else {
                            int32_t bf32_i = tb_new_label(c), bf32_ok = tb_new_label(c);
                            x_cmp32_mi(c, vb, vdp + 8, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_NE, bf32_i);
                            x_movsd_rm(c, 1, vb, vdp);
                            x_cvtsd2ss(c, 1, 1);
                            x_jmp(c, bf32_ok);
                            tb_bind(c, bf32_i);
                            x_cmp32_mi(c, vb, vdp + 8, JS_TAG_INT);
                            x_jcc(c, X_CC_NE, vs_pe_fb);
                            x_mov32_rm(c, X_R11, vb, vdp);
                            x_cvtsi2ss(c, 1, X_R11);
                            tb_bind(c, bf32_ok);
                        }
                    } else {
                        x_jmp(c, vs_pe_fb);
                    }
                    x_shl64_ri(c, X_RCX, 2);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.ptr));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_movss_mr(c, X_R9, 0, 1);

                    tb_bind(c, vs_pe_done_ta);
                    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_sub64_ri(c, X_R13, d2 ? 16 : 32);
                    x_jmp(c, cont);
                }
                tb_bind(c, vs_pe_fb);
            }
            tc_flush_tos(&cu->tc);
        }
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_PUT_EL, pos, cont, -1, 0, 0);
        uint8_t *pe_tail = jrt ? tjit_ensure_put_el_tail_stub(jrt) : NULL;
        int32_t tail_lbl = pe_tail ? tb_new_label(c) : slow;
        x_cmp32_mi(c, X_R13, -40, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, slow);
        x_mov_rm(c, X_R8, X_R13, -48);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_INT);
        x_jcc(c, X_CC_NE, tail_lbl);
        x_mov32_rm(c, X_RCX, X_R13, -32);
        x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
        x_cmp32_rr(c, X_RCX, X_R10);
        x_jcc(c, X_CC_AE, tail_lbl);
        x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, tail_lbl);
        {
            size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
            x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
            x_jcc(c, X_CC_E, tail_lbl);
        }
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        int32_t el_ok = tb_new_label(c);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, el_ok);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        tb_bind(c, el_ok);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 48);
        if (pe_tail) {
            x_jmp(c, cont);
            tb_bind(c, tail_lbl);
            x_call_stub(c, jrt, pe_tail);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, slow);
            /* Refresh LICM / pinned=2 XMMs after put_el_tail_stub! */
            tc_sc_emit_reload_live_xmm(c, &cu->tc);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_get_length: {
        int ta_len_armed = jrt ? tjit_ta_proto_intact(ctx, jrt) : 0;
        if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_INT_RAX &&
            cu->tc.vs[1].kind == TJIT_VS_BORROW) {
            x_movd_xr(c, 3, X_RAX);
            cu->tc.vs[0].kind = TJIT_VS_INT_XMM3;
        }
        /* G4-2 + G6-1a: Zero-stack .length on BORROW and VAL_REG at BOTH vs_depth == 1 AND vs_depth == 2! */
        if ((cu->tc.vs_depth == 2 && !tc_vs_uses_rax(cu->tc.vs[0].kind) &&
             (cu->tc.vs[1].kind == TJIT_VS_BORROW || cu->tc.vs[1].kind == TJIT_VS_VAL_REG)) ||
            (cu->tc.vs_depth == 1 &&
             (cu->tc.vs[0].kind == TJIT_VS_BORROW || cu->tc.vs[0].kind == TJIT_VS_VAL_REG))) {
            int ti = cu->tc.vs_depth - 1;
            int is_vreg = (cu->tc.vs[ti].kind == TJIT_VS_VAL_REG);
            uint8_t breg = cu->tc.vs[ti].base_reg;
            int32_t bdisp = cu->tc.vs[ti].disp;
            int32_t gl_str = tb_new_label(c), gl_miss = tb_new_label(c), gl_done = tb_new_label(c);
            size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;

            if (is_vreg) {
                x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, gl_str);
                x_mov_rr(c, X_R8, X_RAX);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, gl_miss);
            } else {
                x_cmp32_mi(c, breg, bdisp + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, gl_str);
                x_mov_rm(c, X_R8, breg, bdisp);
            }
            int32_t gl_try_ta = ta_len_armed ? tb_new_label(c) : gl_miss;
            int32_t gl_arr_ok = tb_new_label(c);
            x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_E, gl_arr_ok);
            x_cmp32_ri(c, X_R9, JS_CLASS_ARGUMENTS);
            x_jcc(c, X_CC_NE, gl_try_ta);
            {
                const int32_t gl_ht_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 1);
                x_jcc(c, X_CC_B, gl_miss);
                x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
                x_add64_ri(c, X_RCX, gl_ht_p1);
                x_shl64_ri(c, X_RCX, 2);
                x_add64_rr(c, X_RCX, X_R10);
                x_cmp32_mi(c, X_RCX, 4, JS_ATOM_length);
                x_jcc(c, X_CC_NE, gl_miss);
                x_test32_mi(c, X_RCX, 0, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
                x_jcc(c, X_CC_NE, gl_miss);
            }
            tb_bind(c, gl_arr_ok);
            x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
            x_jcc(c, X_CC_E, gl_miss);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_cmp32_mi(c, X_R9, offsetof(JSProperty, u.value) + 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, gl_miss);
            x_mov32_rm(c, X_RAX, X_R9, offsetof(JSProperty, u.value));
            x_movsxd(c, X_RAX, X_RAX);
            if (is_vreg)
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_xor32_rr(c, X_RDX, X_RDX);
            x_jmp(c, gl_done);

            if (ta_len_armed) {
                tb_bind(c, gl_try_ta);
                x_mov32_rr(c, X_RCX, X_R9);
                x_sub32_ri(c, X_RCX, JS_CLASS_UINT8C_ARRAY);
                x_cmp32_ri(c, X_RCX, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
                x_jcc(c, X_CC_A, gl_miss);
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
                x_jcc(c, X_CC_NE, gl_miss);
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                x_mov_rm(c, X_R11, X_R11, 0);
                x_mov_ri64(c, X_RCX, jrt->ta_proto_epoch);
                x_cmp64_rr(c, X_R11, X_RCX);
                x_jcc(c, X_CC_NE, gl_miss);
                x_mov_rm(c, X_R11, X_R12, offsetof(JSContext, class_proto));
                x_shl64_ri(c, X_R9, 4);
                x_mov_rm_idx(c, X_R11, X_R11, X_R9, 0, 0);
                x_test64_rr(c, X_R11, X_R11);
                x_jcc(c, X_CC_E, gl_miss);
                x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_R11);
                x_jcc(c, X_CC_NE, gl_miss);
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
                x_test64_rr(c, X_R10, X_R10);
                x_jcc(c, X_CC_E, gl_miss);
                x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
                x_jcc(c, X_CC_NE, gl_miss);
                x_mov_rm(c, X_R10, X_R10, offsetof(JSTypedArray, buffer));
                x_mov_rm(c, X_R10, X_R10, offsetof(JSObject, u.array_buffer));
                x_test8_mi(c, X_R10, (int32_t)offsetof(JSArrayBuffer, detached), 0xff);
                x_jcc(c, X_CC_NE, gl_miss);
                x_cmp32_mi(c, X_R10, offsetof(JSArrayBuffer, max_byte_length), 0);
                x_jcc(c, X_CC_GE, gl_miss);
                x_mov32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_S, gl_miss);
                x_movsxd(c, X_RAX, X_RAX);
                if (is_vreg)
                    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_xor32_rr(c, X_RDX, X_RDX);
                x_jmp(c, gl_done);
            }

            tb_bind(c, gl_str);
            if (is_vreg) {
                x_mov32_rr(c, X_RCX, X_RDX);
                x_add32_ri(c, X_RCX, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
                x_cmp32_ri(c, X_RCX, 1);
                x_jcc(c, X_CC_A, gl_miss);
                x_mov_rr(c, X_R8, X_RAX);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, gl_miss);
            } else {
                x_mov32_rm(c, X_RCX, breg, bdisp + 8);
                x_add32_ri(c, X_RCX, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
                x_cmp32_ri(c, X_RCX, 1);
                x_jcc(c, X_CC_A, gl_miss);
                x_mov_rm(c, X_R8, breg, bdisp);
            }
            x_mov32_rm(c, X_RAX, X_R8, 0);
            x_and32_ri(c, X_RAX, 0x7FFFFFFF);
            if (is_vreg)
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_xor32_rr(c, X_RDX, X_RDX);
            x_jmp(c, gl_done);

            tb_bind(c, gl_miss);
            {
                uint8_t gl_sp_x3 =
                    (ti == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind)) ? cu->tc.vs[0].kind : 0;
                int32_t gl_sres = tb_new_label(c);
                int32_t gl_sl = tc_add_slow(&cu->tc, TJIT_SLOW_GET_LENGTH, pos, gl_sres, -1, 0, 0);
                if (ti == 1 && cu->tc.vs[0].kind == TJIT_VS_F64_XMM0) {
                    /* Push F64_XMM0 onto [R13] across slow_get_length */
                    if (is_vreg) {
                        x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                        tc_emit_push_vslot_code(c, TJIT_VS_F64_XMM0, 0, 0, 0, 0);
                        x_add64_ri(c, X_R13, 16);
                    } else {
                        tc_emit_push_vslot_code(c, TJIT_VS_F64_XMM0, 0, 0, 0, 0);
                        tc_emit_push_vslot_code(c, TJIT_VS_BORROW, breg, bdisp, 0, 0);
                    }
                } else if (is_vreg) {
                    if (gl_sp_x3) {
                        x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                        tc_emit_push_vslot_code(c, gl_sp_x3, 0, 0, 0, 0);
                        x_add64_ri(c, X_R13, 16);
                    } else {
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                    }
                } else {
                    if (gl_sp_x3)
                        tc_emit_push_vslot_code(c, gl_sp_x3, 0, 0, 0, 0);
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, breg, bdisp, 0, 0);
                }
                x_jmp(c, gl_sl);
                tb_bind(c, gl_sres);
                if (cu->dfg.valid && cu->dfg.spec_int_pc[pos] == 1u) {
                    int32_t gl_int_ok = tb_new_label(c);
                    int32_t gl_deopt = tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, next_pos, -1, -1,
                                                   0, next_pos << 4);
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                    x_jcc(c, X_CC_E, gl_int_ok);
                    if (ti == 1 && !gl_sp_x3 && cu->tc.vs[0].kind != TJIT_VS_F64_XMM0) {
                        x_sub64_ri(c, X_R13, 16);
                        x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                        tc_emit_push_vslot_code(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                cu->tc.vs[0].tag);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                    }
                    x_jmp(c, gl_deopt);
                    tb_bind(c, gl_int_ok);
                }
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                if (ti == 1 && cu->tc.vs[0].kind == TJIT_VS_F64_XMM0) {
                    x_sub64_ri(c, X_R13, 16);
                    x_movsd_rm(c, 0, X_R13, 0);
                } else if (gl_sp_x3) {
                    x_sub64_ri(c, X_R13, 16);
                    tc_emit_reload_xmm3_from_r13(c, gl_sp_x3);
                }
            }
            tb_bind(c, gl_done);
            cu->tc.vs[ti].kind = (cu->dfg.valid && cu->dfg.spec_int_pc[pos] == 1u)
                                     ? TJIT_VS_INT_RAX
                                     : TJIT_VS_VAL_REG;
            break;
        }
        tc_flush_tos(&cu->tc);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_LENGTH, pos, cont, -1, 0, 0);
        uint8_t *gl_tail = jrt ? tjit_ensure_get_len_tail_stub(jrt) : NULL;
        int32_t tail_lbl = gl_tail ? tb_new_label(c) : slow;
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, tail_lbl);
        x_mov_rm(c, X_R8, X_R13, -16);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, tail_lbl);
        {
            size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
            x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
            x_jcc(c, X_CC_E, tail_lbl);
        }
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_cmp32_mi(c, X_R9, offsetof(JSProperty, u.value) + 8, JS_TAG_INT);
        x_jcc(c, X_CC_NE, tail_lbl);
        x_mov32_rm(c, X_RAX, X_R9, offsetof(JSProperty, u.value));
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_mov32_mr(c, X_R13, -16, X_RAX);
        x_mov_mi32(c, X_R13, -8, JS_TAG_INT);
        {
            int gl_sp_stk = (cu->dfg.valid && cu->dfg.spec_int_pc[pos] == 1u);
            int32_t gl_chk = gl_sp_stk ? tb_new_label(c) : cont;
            if (gl_sp_stk)
                cu->tc.stubs[cu->tc.stub_cnt - 1].resume_lbl = gl_chk;
            if (gl_tail) {
                x_jmp(c, cont);
                tb_bind(c, tail_lbl);
                x_call_stub(c, jrt, gl_tail);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, slow);
                if (gl_sp_stk)
                    x_jmp(c, gl_chk);
            }
            if (gl_sp_stk) {
                int32_t gl_deopt2 =
                    tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, next_pos, -1, -1, 0, next_pos << 4);
                x_jmp(c, cont);
                tb_bind(c, gl_chk);
                x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, gl_deopt2);
            }
        }
        tb_bind(c, cont);
        break;
    }

    /* Function Calls: Pure-ASM Shared Direct JIT-to-JIT Call Stub (zero C trampoline on hit!) */
    case OP_call0:
    case OP_call1:
    case OP_call2:
    case OP_call3:
    case OP_call:
    case OP_call_method: {
        uint32_t argc = (op == OP_call || op == OP_call_method) ? get_u16(bc + pos + 1)
                                                                : (uint32_t)(op - OP_call0);
        int is_method = (op == OP_call_method);
        int32_t cca_cm_done = -1;
        /* G6-4a: Universal VS-Native `<any_str_expr>.charCodeAt(<any_int_expr>)` Inline Fast Path!
             * Fires whenever `jrt->cca_fn_obj` was prepared by an earlier `OP_get_field2(charCodeAt)`! */
        const TJitInlineSitePlan *ipl = NULL;
        uint32_t ipl_idx = 0;
        for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++) {
            if (cu->inl_plans[ii].call_pos == pos) {
                ipl = &cu->inl_plans[ii];
                ipl_idx = ii;
                break;
            }
        }
        if (!ipl && is_method && argc == 1u &&
            !(cu->borrow_call_modes && cu->borrow_call_modes[pos]) && cu->tc.fn_has_cca_get &&
            jrt && jrt->cca_fn_obj && jrt->cca_fast_stub) {
            /* Ensure at most 1 item (the index argument) is in VS so [R13-32]=str and [R13-16]=fn! */
            if (cu->tc.vs_depth == 2)
                tc_vs_flush_bottom(&cu->tc);
            int has_vs_idx =
                (cu->tc.vs_depth == 1 &&
                 (cu->tc.vs[0].kind == TJIT_VS_INT_RAX || cu->tc.vs[0].kind == TJIT_VS_BORROW ||
                  cu->tc.vs[0].kind == TJIT_VS_VAL_REG ||
                  (cu->tc.vs[0].kind == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT)));
            if (has_vs_idx || cu->tc.vs_depth == 0) {
                int32_t cca_cm_miss = tb_new_label(c), cca_cm_stub = tb_new_label(c);
                int32_t cca_cm_int_ok = tb_new_label(c);
                cca_cm_done = tb_new_label(c);
                int32_t fn_disp = has_vs_idx ? -16 : -32;
                int32_t str_disp = has_vs_idx ? -32 : -48;
                /* Check fn == cca_fn_obj FIRST (1 immediate compare rejects non-charCodeAt calls in 1 cycle!) */
                x_cmp32_mi(c, X_R13, fn_disp + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, cca_cm_miss);
                x_mov_rm(c, X_R9, X_R13, fn_disp);
                x_mov_ri64(c, X_R10, (uint64_t)(uintptr_t)jrt->cca_fn_obj);
                x_cmp64_rr(c, X_R9, X_R10);
                x_jcc(c, X_CC_NE, cca_cm_miss);
                x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, cca_cm_miss);
                /* Check receiver is JS_TAG_STRING with rc > 1 */
                x_cmp32_mi(c, X_R13, str_disp + 8, JS_TAG_STRING);
                x_jcc(c, X_CC_NE, cca_cm_miss);
                x_mov_rm(c, X_R8, X_R13, str_disp);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, cca_cm_miss);
                /* Extract Int32 index into ECX without clobbering RAX:RDX if VAL_REG misses! */
                if (has_vs_idx) {
                    uint8_t ik = cu->tc.vs[0].kind;
                    if (ik == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_RCX, X_RAX);
                    } else if (ik == TJIT_VS_CONST_IMM) {
                        x_mov_ri32(c, X_RCX, cu->tc.vs[0].imm);
                    } else if (ik == TJIT_VS_VAL_REG) {
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, cca_cm_miss);
                        x_mov32_rr(c, X_RCX, X_RAX);
                    } else {
                        x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                        x_jcc(c, X_CC_NE, cca_cm_miss);
                        x_mov32_rm(c, X_RCX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    }
                } else {
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, cca_cm_miss);
                    x_mov32_rm(c, X_RCX, X_R13, -16);
                }
                /* Inline 8-bit NORMAL JSString fast load -> VAL_REG (zero-extended RAX, RDX=0)! */
                x_mov32_rm(c, X_R11, X_R8, 0);
                x_test32_rr(c, X_R11, X_R11);
                x_jcc(c, X_CC_S, cca_cm_stub);
                x_cmp32_rr(c, X_RCX, X_R11);
                x_jcc(c, X_CC_AE, cca_cm_stub);
                x_mov32_rm(c, X_R11, X_R8, 4);
                x_test32_ri(c, X_R11, 0x30000000u);
                x_jcc(c, X_CC_NE, cca_cm_stub);
                x_mov32_rr(c, X_RCX, X_RCX);
                x_movzx8_rm_idx(c, X_RAX, X_R8, X_RCX, 0, (int32_t)sizeof(JSString));
                x_xor32_rr(c, X_RDX, X_RDX);
                x_jmp(c, cca_cm_int_ok);

                tb_bind(c, cca_cm_stub);
                /* Handles 16-bit UTF-16, SLICE, INDIRECT, and OOB -> NaN! */
                if (has_vs_idx && cu->tc.vs[0].kind == TJIT_VS_VAL_REG)
                    x_mov_rr(c, X_R11, X_RAX); /* save RAX in case cca_fast_stub misses */
                x_call_stub(c, jrt, jrt->cca_fast_stub);
                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                if (has_vs_idx && cu->tc.vs[0].kind == TJIT_VS_VAL_REG) {
                    int32_t st_hit = tb_new_label(c);
                    x_jcc(c, X_CC_NE, st_hit);
                    x_mov_rr(c, X_RAX, X_R11);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, cca_cm_miss);
                    tb_bind(c, st_hit);
                } else {
                    x_jcc(c, X_CC_E, cca_cm_miss);
                }
                x_mov_rm(c, X_R8, X_R13, str_disp);
                x_mov_rm(c, X_R9, X_R13, fn_disp);

                tb_bind(c, cca_cm_int_ok);
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
                x_sub64_ri(c, X_R13, has_vs_idx ? 32 : 48);
                x_jmp(c, cca_cm_done);

                tb_bind(c, cca_cm_miss);
                tc_flush_tos(&cu->tc);
            }
        }
        TJitCallICSite *cic_site = NULL;
        if ((!ipl || ipl->from_vref) && cu->tier == 1 && cu->call_ic_cnt > 0 && jrt &&
            jrt->call_ic_pool) {
            TJitCallICSite *pool = (TJitCallICSite *)jrt->call_ic_pool;
            for (uint32_t ci = 0; ci < cu->call_ic_cnt; ci++) {
                if (pool[cu->call_ic_base + ci].pc_off == pos) {
                    cic_site = &pool[cu->call_ic_base + ci];
                    break;
                }
            }
        }
        uint8_t *dcs =
            cic_site ? tjit_ensure_direct_call_stub(jrt) : tjit_ensure_direct_call_t2_stub(jrt);
        int call_mode = is_method;
        const TJitCallICSite *t2_cic = NULL;
        if (dcs && cca_cm_done < 0 && cu->tier >= 2 && cu->prev_jc &&
            cu->prev_jc->call_ic_cnt > 0 && jrt && jrt->call_ic_pool) {
            const TJitCallICSite *pool = (const TJitCallICSite *)jrt->call_ic_pool;
            for (uint32_t ci = 0; ci < cu->prev_jc->call_ic_cnt; ci++) {
                if (pool[cu->prev_jc->call_ic_base + ci].pc_off == pos) {
                    t2_cic = &pool[cu->prev_jc->call_ic_base + ci];
                    break;
                }
            }
        }
        if (!ipl && dcs && cca_cm_done < 0 && cu->borrow_call_modes &&
            cu->borrow_call_modes[pos] != 0) {
            call_mode = (int)cu->borrow_call_modes[pos];
        } else {
            int site_can_borrow =
                (cu->tier >= 2 && !ipl && cca_cm_done < 0 && cu->tc.vs_depth > 0 &&
                 !(cu->tc.fn_has_cca_get && is_method && argc == 1u));
            if (site_can_borrow && t2_cic && t2_cic->epoch == jrt->bc_free_epoch &&
                t2_cic->count >= 1) {
                for (uint32_t tk = 0; tk < t2_cic->count; tk++) {
                    JSFunctionBytecode *tcb = tjit_cic_target_bc(t2_cic->targets[tk]);
                    if (tcb && (!tcb->tjit_code || tcb->tjit_code->disabled ||
                                !(tcb->tjit_code->flags & TJIT_FLAG_BORROW_DCS))) {
                        site_can_borrow = 0;
                        break;
                    }
                }
            }
            if (site_can_borrow) {
                if (!is_method && argc == 0u) {
                    if (cu->tc.vs_depth == 2)
                        tc_vs_flush_bottom(&cu->tc);
                    if (cu->tc.vs[0].kind == TJIT_VS_BORROW) {
                        tc_emit_push_vslot_code_nodup(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                      cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                      cu->tc.vs[0].tag);
                        cu->tc.vs_depth = 0;
                        call_mode = 4;
                    }
                } else if (!is_method && argc == 1u && cu->tc.vs_depth == 2 &&
                           cu->tc.vs[0].kind == TJIT_VS_BORROW) {
                    int hb = 0;
                    if (tc_vs_is_nonref_or_borrow(cu->tc.vs[1].kind, cu->tc.vs[1].tag, &hb)) {
                        tc_emit_push_vslot_code_nodup(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                      cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                      cu->tc.vs[0].tag);
                        tc_emit_push_vslot_code_nodup(c, cu->tc.vs[1].kind, cu->tc.vs[1].base_reg,
                                                      cu->tc.vs[1].disp, cu->tc.vs[1].imm,
                                                      cu->tc.vs[1].tag);
                        cu->tc.vs_depth = 0;
                        call_mode = 4 | 2;
                    } else {
                        tc_emit_push_vslot_code_nodup(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                      cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                      cu->tc.vs[0].tag);
                        tc_emit_push_vslot_code(c, cu->tc.vs[1].kind, cu->tc.vs[1].base_reg,
                                                cu->tc.vs[1].disp, cu->tc.vs[1].imm,
                                                cu->tc.vs[1].tag);
                        cu->tc.vs_depth = 0;
                        call_mode = 4;
                    }
                } else if (argc == 1u) {
                    if (cu->tc.vs_depth == 2)
                        tc_vs_flush_bottom(&cu->tc);
                    int hb = 0;
                    if (tc_vs_is_nonref_or_borrow(cu->tc.vs[0].kind, cu->tc.vs[0].tag, &hb)) {
                        tc_emit_push_vslot_code_nodup(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                      cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                      cu->tc.vs[0].tag);
                        cu->tc.vs_depth = 0;
                        call_mode = is_method | 2;
                    }
                } else if (argc == 2u && cu->tc.vs_depth == 2) {
                    int hb = 0;
                    if (tc_vs_is_nonref_or_borrow(cu->tc.vs[0].kind, cu->tc.vs[0].tag, &hb) &&
                        tc_vs_is_nonref_or_borrow(cu->tc.vs[1].kind, cu->tc.vs[1].tag, &hb)) {
                        tc_emit_push_vslot_code_nodup(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                      cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                      cu->tc.vs[0].tag);
                        tc_emit_push_vslot_code_nodup(c, cu->tc.vs[1].kind, cu->tc.vs[1].base_reg,
                                                      cu->tc.vs[1].disp, cu->tc.vs[1].imm,
                                                      cu->tc.vs[1].tag);
                        cu->tc.vs_depth = 0;
                        call_mode = is_method | 2;
                    }
                }
            }
        }
        if (cu->has_self_fast_entry && cu->self_call_modes && cu->self_call_modes[pos] != 0u &&
            !is_method && !ipl && dcs && cca_cm_done < 0) {
            uint8_t sc_mode = cu->self_call_modes[pos];
            if ((call_mode & 2) != 0)
                sc_mode |= 2u;
            tc_flush_tos(&cu->tc);
            int32_t sc_miss = tb_new_label(c), sc_done = tb_new_label(c);
            if (argc == 0u)
                x_mov_rr(c, X_R9, X_R13);
            else
                x_lea(c, X_R9, X_R13, -(int32_t)(argc * 16u));
            x_cmp32_mi(c, X_R9, -8, TJIT_TAG_BORROWED_SELF);
            x_jcc(c, X_CC_NE, sc_miss);
            x_mov_ri32(c, X_RDX, (int32_t)sc_mode);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
            if (!cu->is_coro && !cu->has_catch_op && cu->self_tco_lbl >= 0 &&
                cu->tc.cur_dfg_lp1 == 0 && cu->sp_valid && cu->sp_h &&
                cu->sp_h[pos] == (int32_t)argc + 1 &&
                tjit_call_is_direct_return_tail(bc, cu->bc_len, pos + (uint32_t)sz)) {
                x_jmp(c, cu->self_tco_lbl);
            } else {
                x_call_lbl(c, cu->self_fast_entry_lbl);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
                x_jmp(c, sc_done);
            }
            tb_bind(c, sc_miss);
            if (cu->thin_mat_lbl >= 0)
                x_call_lbl(c, cu->thin_mat_lbl);
            if (!(!cic_site &&
                  tc_emit_x64_tier2_call_dispatch(cu, pos, argc, call_mode & ~4, t2_cic, dcs))) {
                x_mov_ri32(c, X_RSI, (int32_t)argc);
                x_mov_ri32(c, X_RDX, call_mode & ~4);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                if (cic_site)
                    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)cic_site);
                x_call_stub(c, jrt, dcs);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
            }
            tb_bind(c, sc_done);
            break;
        }
        if (cu->thin_mat_lbl >= 0)
            x_call_lbl(c, cu->thin_mat_lbl);
        tc_flush_tos(&cu->tc);
        if (ipl && dcs) {
            int32_t dcs_fb = tb_new_label(c), call_done = tb_new_label(c);
            tc_emit_inlined_callee(&cu->tc, ctx, jrt, b, pos, ipl_idx, (uint32_t)sz, ipl, dcs_fb,
                                   call_done);
            tb_bind(c, dcs_fb);
            if (!(!cic_site && cu->tier >= 2 &&
                  tc_emit_x64_tier2_call_dispatch(cu, pos, argc, is_method, t2_cic, dcs))) {
                x_mov_ri32(c, X_RSI, (int32_t)argc);
                x_mov_ri32(c, X_RDX, is_method);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                if (cic_site)
                    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)cic_site);
                x_call_stub(c, jrt, dcs);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
            }
            tb_bind(c, call_done);
            break;
        }
        if (dcs) {
            int emitted_poly_ic =
                (!cic_site && cca_cm_done < 0)
                    ? tc_emit_x64_tier2_call_dispatch(cu, pos, argc, call_mode, t2_cic, dcs)
                    : 0;
            if (!emitted_poly_ic) {
                uint8_t *call_target = dcs;
                if ((call_mode & 14) != 0) {
                    uint8_t *b_st =
                        cic_site ? jrt->direct_call_borrow_stub : jrt->direct_call_borrow_t2_stub;
                    if (b_st)
                        call_target = b_st;
                }
#ifndef QJS_DEBUGGER
                int in_lp_t1c = (cu->loop_body_pcs != NULL &&
                                 ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0);
                if (cic_site && argc <= 8u && (in_lp_t1c || cu->bc_len <= 4096u)) {
                    int32_t t1_miss = tb_new_label(c), t1_ok = tb_new_label(c);
                    int32_t t1_try_cf = tb_new_label(c), t1_probe = tb_new_label(c);
                    int32_t t1_w1 = tb_new_label(c), t1_w2 = tb_new_label(c),
                            t1_w3 = tb_new_label(c), t1_hit = tb_new_label(c);
                    int32_t t1_hit_cf = tb_new_label(c), t1_fce = tb_new_label(c),
                            t1_go = tb_new_label(c);
                    if (argc == 0u)
                        x_mov_rr(c, X_R9, X_R13);
                    else
                        x_lea(c, X_R9, X_R13, -(int32_t)(argc * 16u));
                    x_cmp32_mi(c, X_R9, -8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, t1_miss);
                    x_mov_rm(c, X_R10, X_R9, -16);
                    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
                    x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
                    x_jcc(c, X_CC_NE, jrt->dcs_cfunc_fast_entry ? t1_try_cf : t1_miss);
                    x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
                    if (jrt->dcs_cfunc_fast_entry) {
                        x_jmp(c, t1_probe);
                        tb_bind(c, t1_try_cf);
                        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
                        x_jcc(c, X_CC_NE, t1_miss);
                        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
                        x_test64_rr(c, X_R11, X_R11);
                        x_jcc(c, X_CC_E, t1_miss);
                        x_test32_ri(c, X_R11, 1);
                        x_jcc(c, X_CC_NE, t1_miss);
                        x_or64_ri(c, X_R11, 1);
                    }
                    tb_bind(c, t1_probe);
                    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)cic_site);
                    x_cmp8_mi(c, X_RDI, offsetof(TJitCallICSite, megamorphic), 0);
                    x_jcc(c, X_CC_NE, t1_miss);
                    x_movzx16_rm(c, X_RAX, X_RDI, offsetof(TJitCallICSite, count));
                    x_sub32_ri(c, X_RAX, 1);
                    x_cmp32_ri(c, X_RAX, 3);
                    x_jcc(c, X_CC_A, t1_miss);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitCallICSite, targets) + 0, X_R11);
                    x_jcc(c, X_CC_NE, t1_w1);
                    x_cmp32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 0, 2);
                    x_jcc(c, X_CC_B, t1_miss);
                    x_add32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 0, 1);
                    x_jmp(c, t1_hit);

                    tb_bind(c, t1_w1);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_E, t1_miss);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitCallICSite, targets) + 8, X_R11);
                    x_jcc(c, X_CC_NE, t1_w2);
                    x_cmp32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 4, 2);
                    x_jcc(c, X_CC_B, t1_miss);
                    x_add32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 4, 1);
                    x_jmp(c, t1_hit);

                    tb_bind(c, t1_w2);
                    x_cmp32_ri(c, X_RAX, 2);
                    x_jcc(c, X_CC_B, t1_miss);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitCallICSite, targets) + 16, X_R11);
                    x_jcc(c, X_CC_NE, t1_w3);
                    x_cmp32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 8, 2);
                    x_jcc(c, X_CC_B, t1_miss);
                    x_add32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 8, 1);
                    x_jmp(c, t1_hit);

                    tb_bind(c, t1_w3);
                    x_cmp32_ri(c, X_RAX, 3);
                    x_jcc(c, X_CC_B, t1_miss);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitCallICSite, targets) + 24, X_R11);
                    x_jcc(c, X_CC_NE, t1_miss);
                    x_cmp32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 12, 2);
                    x_jcc(c, X_CC_B, t1_miss);
                    x_add32_mi(c, X_RDI, offsetof(TJitCallICSite, hits) + 12, 1);

                    tb_bind(c, t1_hit);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
                    x_mov_rm(c, X_RAX, X_RAX, 0);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitCallICSite, epoch), X_RAX);
                    x_jcc(c, X_CC_NE, t1_miss);
                    if (jrt->dcs_cfunc_fast_entry) {
                        x_test32_ri(c, X_R11, 1);
                        x_jcc(c, X_CC_NE, t1_hit_cf);
                    }
                    x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
                    x_jcc(c, X_CC_NE, t1_miss);
                    x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
                    x_test64_rr(c, X_R8, X_R8);
                    x_jcc(c, X_CC_E, t1_miss);
                    if (argc == 0u)
                        x_xor32_rr(c, X_RSI, X_RSI);
                    else
                        x_mov_ri32(c, X_RSI, (int32_t)argc);
                    if (call_mode == 0)
                        x_xor32_rr(c, X_RDX, X_RDX);
                    else
                        x_mov_ri32(c, X_RDX, call_mode);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                    if ((call_mode & 14) != 0) {
                        int32_t t1_bor_ok = tb_new_label(c);
                        x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_DCS);
                        x_jcc(c, X_CC_NE, t1_bor_ok);
                        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, direct_borrow_entry));
                        x_jmp(c, t1_go);
                        tb_bind(c, t1_bor_ok);
                    }
                    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
                    x_cmp32_ri(c, X_RAX, (int32_t)argc);
                    x_jcc(c, X_CC_A, t1_fce);
                    x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, direct_entry));
                    x_jmp(c, t1_go);
                    tb_bind(c, t1_fce);
                    x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, fast_call_entry));
                    tb_bind(c, t1_go);
                    x_call_reg(c, X_RAX);
                    x_jmp(c, t1_ok);

                    if (jrt->dcs_cfunc_fast_entry) {
                        tb_bind(c, t1_hit_cf);
                        if (argc == 0u)
                            x_xor32_rr(c, X_RSI, X_RSI);
                        else
                            x_mov_ri32(c, X_RSI, (int32_t)argc);
                        if (call_mode == 0)
                            x_xor32_rr(c, X_RDX, X_RDX);
                        else
                            x_mov_ri32(c, X_RDX, call_mode);
                        x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                        x_call_stub(c, jrt, jrt->dcs_cfunc_fast_entry);
                        x_jmp(c, t1_ok);
                    }

                    tb_bind(c, t1_miss);
                    x_mov_ri32(c, X_RSI, (int32_t)argc);
                    x_mov_ri32(c, X_RDX, call_mode);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)cic_site);
                    x_call_stub(c, jrt, call_target);
                    tb_bind(c, t1_ok);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
                } else
#endif
                {
                    x_mov_ri32(c, X_RSI, (int32_t)argc);
                    x_mov_ri32(c, X_RDX, call_mode);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                    if (cic_site)
                        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)cic_site);
                    x_call_stub(c, jrt, call_target);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
                }
            }
        } else {
            int32_t cont = tb_new_label(c);
            int32_t slow =
                tc_add_slow(&cu->tc, TJIT_SLOW_CALL, pos, cont, -1, argc, (uint32_t)is_method);
            x_jmp(c, slow);
            tb_bind(c, cont);
        }

        if (cca_cm_done >= 0) {
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
            tb_bind(c, cca_cm_done);
            cu->tc.vs_depth = 1;
            cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
        }
        break;
    }
    case OP_tail_call:
    case OP_tail_call_method: {
        uint32_t argc = get_u16(bc + pos + 1);
        int is_method = (op == OP_tail_call_method);
        const TJitInlineSitePlan *ipl = NULL;
        uint32_t ipl_idx = 0;
        for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++) {
            if (cu->inl_plans[ii].call_pos == pos) {
                ipl = &cu->inl_plans[ii];
                ipl_idx = ii;
                break;
            }
        }
        TJitCallICSite *cic_site = NULL;
        if ((!ipl || ipl->from_vref) && cu->tier == 1 && cu->call_ic_cnt > 0 && jrt &&
            jrt->call_ic_pool) {
            TJitCallICSite *pool = (TJitCallICSite *)jrt->call_ic_pool;
            for (uint32_t ci = 0; ci < cu->call_ic_cnt; ci++) {
                if (pool[cu->call_ic_base + ci].pc_off == pos) {
                    cic_site = &pool[cu->call_ic_base + ci];
                    break;
                }
            }
        }
        uint8_t *dcs =
            cic_site ? tjit_ensure_direct_call_stub(jrt) : tjit_ensure_direct_call_t2_stub(jrt);
        const TJitCallICSite *t2_cic = NULL;
        if (!cic_site && dcs && cu->tier >= 2 && cu->prev_jc && cu->prev_jc->call_ic_cnt > 0 &&
            jrt && jrt->call_ic_pool) {
            const TJitCallICSite *pool = (const TJitCallICSite *)jrt->call_ic_pool;
            for (uint32_t ci = 0; ci < cu->prev_jc->call_ic_cnt; ci++) {
                if (pool[cu->prev_jc->call_ic_base + ci].pc_off == pos) {
                    t2_cic = &pool[cu->prev_jc->call_ic_base + ci];
                    break;
                }
            }
        }
        const int can_direct_ret = (!cu->is_coro && !cu->has_catch_op && cu->sp_valid && cu->sp_h &&
                                    cu->sp_h[pos] == (int32_t)argc + 1 + is_method);
        int call_mode = (!ipl && dcs && cu->borrow_call_modes && cu->borrow_call_modes[pos] != 0)
                            ? (int)cu->borrow_call_modes[pos]
                            : is_method;
        if (!ipl && dcs && call_mode == is_method && cu->tc.vs_depth > 0 &&
            (argc == 1u || argc == 2u)) {
            int hb = 0;
            if (argc == 1u) {
                if (cu->tc.vs_depth == 2)
                    tc_vs_flush_bottom(&cu->tc);
                if (tc_vs_is_nonref_or_borrow(cu->tc.vs[0].kind, cu->tc.vs[0].tag, &hb)) {
                    tc_emit_push_vslot_code_nodup(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                  cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                  cu->tc.vs[0].tag);
                    cu->tc.vs_depth = 0;
                    call_mode = is_method | 2;
                }
            } else if (argc == 2u && cu->tc.vs_depth == 2) {
                if (tc_vs_is_nonref_or_borrow(cu->tc.vs[0].kind, cu->tc.vs[0].tag, &hb) &&
                    tc_vs_is_nonref_or_borrow(cu->tc.vs[1].kind, cu->tc.vs[1].tag, &hb)) {
                    tc_emit_push_vslot_code_nodup(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                  cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                  cu->tc.vs[0].tag);
                    tc_emit_push_vslot_code_nodup(c, cu->tc.vs[1].kind, cu->tc.vs[1].base_reg,
                                                  cu->tc.vs[1].disp, cu->tc.vs[1].imm,
                                                  cu->tc.vs[1].tag);
                    cu->tc.vs_depth = 0;
                    call_mode = is_method | 2;
                }
            }
        }
        tc_flush_tos(&cu->tc);
        if (dcs) {
            int32_t tc_done = tb_new_label(c);
            if (cu->has_self_fast_entry && cu->self_call_modes && cu->self_call_modes[pos] != 0u &&
                !is_method && !ipl) {
                uint8_t sc_mode = cu->self_call_modes[pos];
                if ((call_mode & 2) != 0)
                    sc_mode |= 2u;
                int32_t sc_miss = tb_new_label(c);
                if (argc == 0u)
                    x_mov_rr(c, X_R9, X_R13);
                else
                    x_lea(c, X_R9, X_R13, -(int32_t)(argc * 16u));
                x_cmp32_mi(c, X_R9, -8, TJIT_TAG_BORROWED_SELF);
                x_jcc(c, X_CC_NE, sc_miss);
                x_mov_ri32(c, X_RDX, (int32_t)sc_mode);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                if (can_direct_ret && cu->self_tco_lbl >= 0) {
                    x_jmp(c, cu->self_tco_lbl);
                } else {
                    x_call_lbl(c, cu->self_fast_entry_lbl);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
                    x_jmp(c, tc_done);
                }
                tb_bind(c, sc_miss);
                call_mode &= ~4;
            }
            if (cu->thin_mat_lbl >= 0)
                x_call_lbl(c, cu->thin_mat_lbl);
            if (ipl) {
                int32_t tc_fb = tb_new_label(c);
                tc_emit_inlined_callee(&cu->tc, ctx, jrt, b, pos, ipl_idx, (uint32_t)sz, ipl, tc_fb,
                                       tc_done);
                tb_bind(c, tc_fb);
            }
            int emitted_tc_poly =
                (!cic_site && cu->tier >= 2)
                    ? tc_emit_x64_tier2_call_dispatch(cu, pos, argc, call_mode, t2_cic, dcs)
                    : 0;
            if (!emitted_tc_poly) {
                x_mov_ri32(c, X_RSI, (int32_t)argc);
                x_mov_ri32(c, X_RDX, call_mode);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos));
                if (cic_site)
                    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)cic_site);
                x_call_stub(c, jrt, dcs);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
            }
            tb_bind(c, tc_done);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
            if (can_direct_ret) {
                x_jmp(c, cu->fast_ret_dispatch_lbl);
            } else {
                if (cu->thin_mat_lbl >= 0)
                    x_call_lbl(c, cu->thin_mat_lbl);
                x_store_jsval(c, X_RBX, offsetof(TJitState, result), X_RAX, X_RDX);
                x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
                x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
                x_jmp(c, cu->exit_return_clean_lbl);
            }
        } else {
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CALL_TAIL, pos, cu->tc.exit_return_lbl,
                                       -1, argc, (uint32_t)is_method);
            x_jmp(c, slow);
        }
        break;
    }
    case OP_call_constructor: {
        tc_flush_tos(&cu->tc);
        uint32_t argc = get_u16(bc + pos + 1);
        (void)cu->pass1_ctor_seen;
        TJitCtorCache *cc = NULL;
        if (cu->tier >= 2 && cu->prev_jc && cu->prev_jc->ctor_ic_cnt > 0 && jrt && jrt->ctor_pool) {
            TJitCtorCache *cpool = (TJitCtorCache *)jrt->ctor_pool;
            if (cu->ctor_ic_cnt == 0) {
                cu->ctor_ic_base = cu->prev_jc->ctor_ic_base;
                cu->ctor_ic_cnt = cu->prev_jc->ctor_ic_cnt;
            }
            for (uint32_t ck = 0; ck < cu->prev_jc->ctor_ic_cnt; ck++) {
                if (cpool[cu->prev_jc->ctor_ic_base + ck].pc_off == pos) {
                    cc = &cpool[cu->prev_jc->ctor_ic_base + ck];
                    break;
                }
            }
        }
        if (!cc && jrt && jrt->ctor_pool_next < 32768u) {
            if (!jrt->ctor_pool)
                jrt->ctor_pool = tjit_vm_zalloc(32768u * sizeof(TJitCtorCache));
            if (jrt->ctor_pool) {
                uint32_t cidx = jrt->ctor_pool_next++;
                cc = &((TJitCtorCache *)jrt->ctor_pool)[cidx];
                cc->pc_off = pos;
                if (!(cu->tier >= 2 && cu->prev_jc && cu->prev_jc->ctor_ic_cnt > 0) &&
                    cu->ctor_ic_cnt < 0xffffu) {
                    if (cu->ctor_ic_cnt == 0)
                        cu->ctor_ic_base = cidx;
                    cu->ctor_ic_cnt++;
                }
            }
        }
        uint8_t *ctor_stub = jrt ? tjit_ensure_direct_ctor_stub(jrt) : NULL;
        if (ctor_stub) {
            int32_t cont = tb_new_label(c), stub_fb = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CALL_CTOR, pos, cont, -1, argc, 0);
            cu->tc.stubs[cu->tc.stub_cnt - 1].ptr_arg = cc;
            if (cu->tier >= 2) {
                tc_try_preseed_ctor_cache(ctx, bc, pos, argc, cu->live_var_refs,
                                          (uint32_t)b->closure_var_count, cc);
                if (!tc_try_emit_inline_bp_ctor(&cu->tc, ctx, cc, argc, cont, stub_fb)) {
                    const TJitInlineSitePlan *ctor_ipl = NULL;
                    uint32_t ctor_ipl_idx = 0;
                    for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++) {
                        if (cu->inl_plans[ii].call_pos == pos && cu->inl_plans[ii].is_method == 2) {
                            ctor_ipl = &cu->inl_plans[ii];
                            ctor_ipl_idx = ii;
                            break;
                        }
                    }
                    if (ctor_ipl)
                        tc_emit_inlined_callee(&cu->tc, ctx, jrt, b, pos, ctor_ipl_idx,
                                               (uint32_t)sz, ctor_ipl, stub_fb, cont);
                }
            }
            tb_bind(c, stub_fb);
            x_mov_ri32(c, X_RSI, (int32_t)argc);
            x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)cc);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(b->byte_code_buf + pos));
            x_call_stub(c, jrt, ctor_stub);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, cont);
            x_jcc(c, X_CC_S, slow);
            x_jmp(c, cu->tc.exit_exception_lbl);
            tb_bind(c, cont);
        } else {
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CALL_CTOR, pos, cont, -1, argc, 0);
            cu->tc.stubs[cu->tc.stub_cnt - 1].ptr_arg = cc;
            x_jmp(c, slow);
            tb_bind(c, cont);
        }
        break;
    }
    case OP_get_array_el2: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_EL2, pos, cont, -1, 0, 0);
        uint8_t *ge2_tail = jrt ? tjit_ensure_get_el_tail_stub(jrt, 1) : NULL;
        int32_t tail_lbl = ge2_tail ? tb_new_label(c) : slow;
        x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
        x_jcc(c, X_CC_NE, tail_lbl);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, tail_lbl);
        x_mov_rm(c, X_R8, X_R13, -32);
        x_mov32_rm(c, X_RCX, X_R13, -16);
        x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
        x_cmp32_rr(c, X_RCX, X_R10);
        x_jcc(c, X_CC_AE, tail_lbl);
        int32_t ge2_fast_cls = tb_new_label(c);
        x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, ge2_fast_cls);
        x_cmp32_ri(c, X_R9, JS_CLASS_ARGUMENTS);
        x_jcc(c, X_CC_NE, tail_lbl);
        tb_bind(c, ge2_fast_cls);
        {
            size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
            x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
            x_jcc(c, X_CC_E, tail_lbl);
        }
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        if (ge2_tail) {
            x_jmp(c, cont);
            tb_bind(c, tail_lbl);
            x_call_stub(c, jrt, ge2_tail);
            tc_sc_emit_reload_live_xmm(c, &cu->tc);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, slow);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_post_inc:
    case OP_post_dec: {
        /* Covers `while (power-- > _0n)` in pow2 (57,465 calls/iter)! */
        int32_t cont = tb_new_label(c), do_pid = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_POST_INC_DEC, pos, cont, -1, (uint32_t)op, 0);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, do_pid);
        x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, slow);
        tb_bind(c, do_pid);
        x_mov32_rm(c, X_RAX, X_R13, -16);
        if (op == OP_post_inc)
            x_add32_ri(c, X_RAX, 1);
        else
            x_sub32_ri(c, X_RAX, 1);
        x_jcc(c, X_CC_O, slow);
        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
        x_add64_ri(c, X_R13, 16);
        tb_bind(c, cont);
        break;
    }
    case OP_plus: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_PLUS, pos, cont, -1, 0, 0);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
        x_jcc(c, X_CC_E, cont);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_E, cont);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_typeof:
    case OP_instanceof:
        (void)tc_emit_stack_common_op(&cu->tc, ctx, jrt, op, 0, pos);
        break;
    case OP_in: {
        tc_flush_tos(&cu->tc);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_IN, pos, cont, -1, 0, 0);
        uint8_t *in_st = jrt ? tjit_ensure_in_fast_stub(jrt) : NULL;
        if (in_st) {
            x_call_stub(c, jrt, in_st);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, slow);
        } else {
            x_jmp(c, slow);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_is_undefined_or_null: {
        if (cu->tc.vs_depth > 0) {
            int ti = cu->tc.vs_depth - 1;
            uint8_t vk = cu->tc.vs[ti].kind;
            if (vk == TJIT_VS_CONST_IMM) {
                cu->tc.vs[ti].imm =
                    (cu->tc.vs[ti].tag == JS_TAG_UNDEFINED || cu->tc.vs[ti].tag == JS_TAG_NULL) ? 1
                                                                                                : 0;
                cu->tc.vs[ti].tag = JS_TAG_BOOL;
                break;
            }
            if (vk == TJIT_VS_INT_RAX || vk == TJIT_VS_BOOL_RAX || vk == TJIT_VS_F64_XMM0) {
                cu->tc.vs[ti].kind = TJIT_VS_CONST_IMM;
                cu->tc.vs[ti].imm = 0;
                cu->tc.vs[ti].tag = JS_TAG_BOOL;
                break;
            }
            if (vk == TJIT_VS_BORROW && (ti == 0 || !tc_vs_uses_rax(cu->tc.vs[0].kind))) {
                x_mov32_rm(c, X_RDX, cu->tc.vs[ti].base_reg, cu->tc.vs[ti].disp + 8);
                x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                x_setcc(c, X_CC_E, X_RAX);
                x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                x_setcc(c, X_CC_E, X_R8);
                x_or32_rr(c, X_RAX, X_R8);
                x_movzx8_rr(c, X_RAX, X_RAX);
                cu->tc.vs[ti].kind = TJIT_VS_BOOL_RAX;
                break;
            }
            tc_flush_tos(&cu->tc);
        }
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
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
        x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
        tb_bind(c, cont);
        break;
    }

    /* Returns */
    case OP_return: {
        int can_direct_ret =
            (!cu->is_coro && !cu->has_catch_op && cu->sp_valid && cu->sp_h && cu->sp_h[pos] == 1);
        if (cu->tc.vs_depth == 2)
            tc_vs_flush_bottom(&cu->tc);
        if (cu->tc.vs_depth == 1) {
            uint8_t vk = cu->tc.vs[0].kind;
            if (can_direct_ret) {
                if (vk == TJIT_VS_CONST_IMM) {
                    x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
                    x_mov_ri32(c, X_RDX, cu->tc.vs[0].tag);
                } else if (vk == TJIT_VS_INT_RAX || vk == TJIT_VS_BOOL_RAX) {
                    x_mov32_rr(c, X_RAX, X_RAX);
                    if (vk == TJIT_VS_BOOL_RAX)
                        x_mov_ri32(c, X_RDX, JS_TAG_BOOL);
                    else
                        x_xor32_rr(c, X_RDX, X_RDX);
                } else if (vk == TJIT_VS_F64_XMM0) {
                    x_movq_rx(c, X_RAX, 0);
                    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                } else if (vk != TJIT_VS_VAL_REG) {
                    x_load_jsval(c, X_RAX, X_RDX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                }
                cu->tc.vs_depth = 0;
                x_jmp(c, cu->fast_ret_dispatch_lbl);
                break;
            }
            if (cu->thin_mat_lbl >= 0)
                x_call_lbl(c, cu->thin_mat_lbl);
            if (vk == TJIT_VS_CONST_IMM) {
                x_mov_mi32(c, X_RBX, offsetof(TJitState, result), cu->tc.vs[0].imm);
                x_mov_mi32(c, X_RBX, offsetof(TJitState, result) + 8, cu->tc.vs[0].tag);
            } else if (vk == TJIT_VS_INT_RAX || vk == TJIT_VS_BOOL_RAX) {
                x_store_u32_payload_consume(c, X_RBX, offsetof(TJitState, result), X_RAX);
                x_mov_mi32(c, X_RBX, offsetof(TJitState, result) + 8,
                           vk == TJIT_VS_BOOL_RAX ? JS_TAG_BOOL : JS_TAG_INT);
            } else if (vk == TJIT_VS_F64_XMM0) {
                x_movq_rx(c, X_RAX, 0);
                x_mov_mr(c, X_RBX, offsetof(TJitState, result), X_RAX);
                x_mov_mi32(c, X_RBX, offsetof(TJitState, result) + 8, JS_TAG_FLOAT64);
            } else if (vk == TJIT_VS_VAL_REG) {
                x_store_jsval(c, X_RBX, offsetof(TJitState, result), X_RAX, X_RDX);
            } else {
                x_load_jsval(c, X_RAX, X_RDX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_store_jsval(c, X_RBX, offsetof(TJitState, result), X_RAX, X_RDX);
            }
            x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
            x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
            x_jmp(c, cu->exit_return_clean_lbl);
            cu->tc.vs_depth = 0;
            break;
        }
        x_sub64_ri(c, X_R13, 16);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
        if (can_direct_ret) {
            x_jmp(c, cu->fast_ret_dispatch_lbl);
            break;
        }
        if (cu->thin_mat_lbl >= 0)
            x_call_lbl(c, cu->thin_mat_lbl);
        x_store_jsval(c, X_RBX, offsetof(TJitState, result), X_RAX, X_RDX);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jmp(c, cu->exit_return_clean_lbl);
        break;
    }
    case OP_return_undef:
        if (!cu->is_coro && !cu->has_catch_op && cu->sp_valid && cu->sp_h && cu->sp_h[pos] == 0) {
            x_xor32_rr(c, X_RAX, X_RAX);
            x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
            x_jmp(c, cu->fast_ret_dispatch_lbl);
            break;
        }
        if (cu->thin_mat_lbl >= 0)
            x_call_lbl(c, cu->thin_mat_lbl);
        x_mov_mi32(c, X_RBX, offsetof(TJitState, result), 0);
        x_mov_mi32(c, X_RBX, offsetof(TJitState, result) + 8, JS_TAG_UNDEFINED);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jmp(c, cu->exit_return_clean_lbl);
        break;

    case OP_regexp: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_REGEXP, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_object: {
        TJitObjLitSite *matched_site = NULL;
        const TJitObjLitPlan *matched_plan = NULL;
        for (uint32_t i = 0; i < cu->obj_plan_cnt; i++) {
            if (cu->obj_plans[i].obj_pos == pos) {
                matched_site = &cu->obj_sites[i];
                matched_plan = &cu->obj_plans[i];
                break;
            }
        }
        if (matched_site) {
            TJitObjLitFieldSpec fspecs[12];
            int can_fuse_all = 0;
#ifndef QJS_DEBUGGER
            if (matched_plan && matched_plan->count >= 1u && matched_plan->count <= 12u) {
                can_fuse_all = 1;
                for (uint32_t fk = 0; fk < matched_plan->count; fk++) {
                    uint32_t fs = (fk == 0u) ? (pos + 1u) : (matched_plan->def_pos[fk - 1u] + 5u);
                    uint32_t fe = matched_plan->def_pos[fk];
                    if (tc_is_boundary(cu->tc.boundaries, fs) ||
                        tc_is_boundary(cu->tc.boundaries, fe) ||
                        !tjit_decode_objlit_pure_push(b, bc, fs, fe, &fspecs[fk])) {
                        can_fuse_all = 0;
                        break;
                    }
                    if (fspecs[fk].kind == 1 || fspecs[fk].kind == 2) {
                        if (tc_sc_find(&cu->tc, fspecs[fk].kind == 2, fspecs[fk].slot) != NULL) {
                            can_fuse_all = 0;
                            break;
                        }
                    }
                }
            }
#endif
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_OBJLIT_ALLOC, pos, cont, -1, 0, 0);
            cu->tc.stubs[cu->tc.stub_cnt - 1].ptr_arg = matched_site;
            uint8_t *ol_st = jrt ? tjit_ensure_objlit_alloc_stub(jrt) : NULL;
            if (can_fuse_all) {
                matched_site->fused_all_pure = 1u;
                uint8_t *ol_nz = (ol_st && jrt) ? jrt->objlit_alloc_nozero_stub : NULL;
                if (ol_nz) {
                    x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)matched_site);
                    x_call_stub(c, jrt, ol_nz);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, slow);
                    for (uint32_t fk = 0; fk < matched_plan->count; fk++) {
                        int32_t pdst =
                            (int32_t)(fk * sizeof(JSProperty) + offsetof(JSProperty, u.value));
                        const TJitObjLitFieldSpec *fs = &fspecs[fk];
                        if (fs->kind == 1 || fs->kind == 2) {
                            int breg = (fs->kind == 2) ? X_R15 : X_R14;
                            x_load_jsval(c, X_RAX, X_RDX, breg, (int32_t)(fs->slot * 16u));
                            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                            x_store_jsval(c, X_R8, pdst, X_RAX, X_RDX);
                        } else if (fs->is_ref) {
                            x_mov_ri64(c, X_RAX, fs->bits);
                            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                            x_mov_mr(c, X_R8, pdst, X_RAX);
                            x_mov_mi32(c, X_R8, pdst + 8, JS_TAG_STRING);
                        } else if (fs->tag == JS_TAG_FLOAT64) {
                            if (fs->bits == 0ULL)
                                x_mov_mi32(c, X_R8, pdst, 0);
                            else {
                                x_mov_ri64(c, X_RAX, fs->bits);
                                x_mov_mr(c, X_R8, pdst, X_RAX);
                            }
                            x_mov_mi32(c, X_R8, pdst + 8, JS_TAG_FLOAT64);
                        } else {
                            x_mov_mi32(c, X_R8, pdst, (int32_t)fs->bits);
                            x_mov_mi32(c, X_R8, pdst + 8, fs->tag);
                        }
                    }
                } else {
                    x_jmp(c, slow);
                }
                tb_bind(c, cont);
                next_pos = matched_plan->def_pos[matched_plan->count - 1u] + 5u;
                break;
            }
            if (ol_st) {
                x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)matched_site);
                x_call_stub(c, jrt, ol_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, slow);
            } else {
                x_jmp(c, slow);
            }
            tb_bind(c, cont);
            break;
        }
        uint32_t def_cnt = 0;
        for (uint32_t scan = next_pos; scan < bc_len;) {
            if (tc_is_boundary(cu->tc.boundaries, scan))
                break;
            int sop = bc[scan];
            int ssz = tc_opcode_size(sop);
            if (ssz <= 0 || scan + (uint32_t)ssz > bc_len)
                break;
            if (sop == OP_object || sop == OP_array_from || sop == OP_return ||
                sop == OP_return_undef || tc_branch_target(bc, scan, sop) >= 0)
                break;
            if (sop == OP_define_field)
                def_cnt++;
            scan += (uint32_t)ssz;
        }
        uint32_t pre_cap =
            (def_cnt == 0) ? 0u
                           : (def_cnt <= 4 ? 4u : (def_cnt <= 6 ? 6u : (def_cnt <= 9 ? 9u : 0u)));
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_OBJECT, pos, cont, -1, pre_cap, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_define_field: {
        uint32_t atom = get_u32(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_DEFINE_FIELD, pos, cont, -1, atom, 0);
        TJitObjLitSite *def_site = NULL;
        uint32_t def_slot = 0;
        for (uint32_t i = 0; i < cu->obj_plan_cnt && !def_site; i++) {
            for (uint32_t k = 0; k < cu->obj_plans[i].count; k++) {
                if (cu->obj_plans[i].def_pos[k] == pos) {
                    def_site = &cu->obj_sites[i];
                    def_slot = k;
                    break;
                }
            }
        }
        if (def_site) {
            x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_R8, X_R13, -32); /* JSObject *p */
            x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)def_site);
            x_mov_rm(c, X_R9, X_R9, offsetof(TJitObjLitSite, shape));
            x_test64_rr(c, X_R9, X_R9);
            x_jcc(c, X_CC_E, slow);
            x_cmp64_mr(c, X_R8, offsetof(JSObject, shape), X_R9);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_store_jsval(c, X_R9,
                          (int32_t)(def_slot * sizeof(JSProperty) + offsetof(JSProperty, u.value)),
                          X_RAX, X_RDX);
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, cont);
            break;
        }
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_array_from: {
        uint32_t argc = get_u16(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_ARRAY_FROM, pos, cont, -1, argc, 0);
        tc_flush_tos(&cu->tc);
        uint8_t *af_st = (argc <= 4u && jrt) ? tjit_ensure_array_from_small_stub(jrt) : NULL;
        if (af_st) {
            if (argc == 0u)
                x_xor32_rr(c, X_RSI, X_RSI);
            else
                x_mov_ri32(c, X_RSI, (int32_t)argc);
            x_call_stub(c, jrt, af_st);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, slow);
        } else {
            x_jmp(c, slow);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_get_var:
    case OP_get_var_undef: {
        uint32_t atom = get_u32(bc + pos + 1);
        if (ctx == b->realm && JS_IsObject(ctx->global_var_obj)) {
            JSObject *gvobj = JS_VALUE_GET_OBJ(ctx->global_var_obj);
            JSProperty *gvpr = NULL;
            JSShapeProperty *gvprs =
                gvobj->is_exotic ? NULL : find_own_property(&gvpr, gvobj, (JSAtom)atom);
            if (gvprs && (gvprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                !(gvprs->flags & JS_PROP_WRITABLE) && !JS_IsUninitialized(gvpr->u.value)) {
                JSValue gvv = gvpr->u.value;
                int gvtag = JS_VALUE_GET_TAG(gvv);
                if (gvtag == JS_TAG_INT || gvtag == JS_TAG_BOOL || gvtag == JS_TAG_NULL ||
                    gvtag == JS_TAG_UNDEFINED || gvtag == JS_TAG_SHORT_BIG_INT) {
                    tc_vs_push_imm(&cu->tc, JS_VALUE_GET_INT(gvv), gvtag);
                    break;
                }
                if (gvtag == JS_TAG_FLOAT64) {
                    uint64_t fbits = 0;
                    double dv = JS_VALUE_GET_FLOAT64(gvv);
                    memcpy(&fbits, &dv, 8);
                    tc_vs_prepare_push_xmm0(&cu->tc);
                    x_mov_ri64(c, X_RCX, fbits);
                    x_movq_xr(c, 0, X_RCX);
                    tc_vs_push_reg(&cu->tc, TJIT_VS_F64_XMM0);
                    break;
                }
                if (gvtag == JS_TAG_OBJECT || gvtag == JS_TAG_SYMBOL || gvtag == JS_TAG_STRING ||
                    gvtag == JS_TAG_BIG_INT) {
                    if (gvtag == JS_TAG_OBJECT && tc_is_self_callee_push_pc(cu, pos)) {
                        tc_flush_tos(&cu->tc);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)JS_VALUE_GET_PTR(gvv));
                        x_mov_ri32(c, X_RDX, JS_TAG_OBJECT);
                        tc_emit_self_callee_push_rax_rdx(cu);
                        break;
                    }
                    tc_vs_prepare_push_rax(&cu->tc);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)JS_VALUE_GET_PTR(gvv));
                    x_mov_ri32(c, X_RDX, gvtag);
                    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
                    break;
                }
            }
        }
        tc_flush_tos(&cu->tc);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_VAR, pos, cont, -1, atom,
                                   (uint32_t)(op == OP_get_var_undef));
#ifdef QJS_PROPERTY_IC
        if (ctx == b->realm) {
            if (!jrt->gcell_pool)
                jrt->gcell_pool = tjit_vm_zalloc(32768u * sizeof(TJitGlobalCell));
            if (jrt->gcell_pool && jrt->gcell_pool_next < 32768 && cu->tc.stub_cnt > 0) {
                TJitGlobalCell *gc = &((TJitGlobalCell *)jrt->gcell_pool)[jrt->gcell_pool_next++];
                cu->tc.stubs[cu->tc.stub_cnt - 1].ptr_arg = gc;
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)gc);
                x_mov_ri64(c, X_R10, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                x_mov_rm(c, X_R10, X_R10, 0);
                x_test64_rr(c, X_R10, X_R10);
                x_jcc(c, X_CC_E, slow);
                x_cmp64_mr(c, X_R11, offsetof(TJitGlobalCell, epoch), X_R10);
                x_jcc(c, X_CC_NE, slow);
                x_mov_rm(c, X_R9, X_R11, offsetof(TJitGlobalCell, slot));
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_E, slow);
                if (tc_is_self_callee_push_pc(cu, pos)) {
                    tc_emit_self_callee_push_rax_rdx(cu);
                } else {
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                }
                tb_bind(c, cont);
                break;
            }
        }
#endif
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_put_var:
    case OP_put_var_init: {
        uint32_t atom = get_u32(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_PUT_VAR, pos, cont, -1, atom,
                                   (uint32_t)(op - OP_put_var));
#ifdef QJS_PROPERTY_IC
        if (op == OP_put_var && ctx == b->realm) {
            if (!jrt->gcell_pool)
                jrt->gcell_pool = tjit_vm_zalloc(32768u * sizeof(TJitGlobalCell));
            if (jrt->gcell_pool && jrt->gcell_pool_next < 32768 && cu->tc.stub_cnt > 0) {
                TJitGlobalCell *gc = &((TJitGlobalCell *)jrt->gcell_pool)[jrt->gcell_pool_next++];
                cu->tc.stubs[cu->tc.stub_cnt - 1].ptr_arg = gc;
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)gc);
                x_mov_ri64(c, X_R10, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                x_mov_rm(c, X_R10, X_R10, 0);
                x_test64_rr(c, X_R10, X_R10);
                x_jcc(c, X_CC_E, slow);
                x_cmp64_mr(c, X_R11, offsetof(TJitGlobalCell, epoch), X_R10);
                x_jcc(c, X_CC_NE, slow);
                x_test8_mi(c, X_R11, offsetof(TJitGlobalCell, writable), 1);
                x_jcc(c, X_CC_E, slow);
                x_mov_rm(c, X_R9, X_R11, offsetof(TJitGlobalCell, slot));
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_E, slow);
                {
                    int32_t w_ok = tb_new_label(c);
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NS, w_ok);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, slow);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    tb_bind(c, w_ok);
                }
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
                tb_bind(c, cont);
                break;
            }
        }
#endif
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_get_var_ref0:
    case OP_get_var_ref1:
    case OP_get_var_ref2:
    case OP_get_var_ref3:
    case OP_get_var_ref: {
        uint32_t idx =
            (op == OP_get_var_ref) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_get_var_ref0);
        TJitSlotEntry *ve = tc_sc_find_vref(&cu->tc, idx);
        if (ve && ve->xmm >= 4 && ve->ktag == TJIT_KTAG_F64) {
            tc_vs_prepare_push_xmm0(&cu->tc);
            x_movapd_xx(c, 0, ve->xmm);
            tc_vs_push_reg(&cu->tc, TJIT_VS_F64_XMM0);
            break;
        }
        if (ve && ve->xmm >= 4 && ve->ktag == TJIT_KTAG_INT) {
            tc_vs_prepare_push_rax(&cu->tc);
            x_movd_rx(c, X_RAX, ve->xmm);
            tc_vs_push_reg(&cu->tc, TJIT_VS_INT_RAX);
            break;
        }
        if (tc_is_self_callee_push_pc(cu, pos)) {
            tc_flush_tos(&cu->tc);
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
            x_mov_rm(c, X_R9, X_R9, (int32_t)(idx * 8));
            x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            tc_emit_self_callee_push_rax_rdx(cu);
            break;
        }
        if (tc_is_borrow_push_pc(cu, pos)) {
            tc_flush_tos(&cu->tc);
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
            x_mov_rm(c, X_R9, X_R9, (int32_t)(idx * 8));
            x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        }
        tc_vs_prepare_push_rax(&cu->tc);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
        x_mov_rm(c, X_R9, X_R9, (int32_t)(idx * 8));
        x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
        break;
    }
    case OP_get_var_ref_check: {
        uint32_t idx = get_u16(bc + pos + 1);
        TJitSlotEntry *ve = tc_sc_find_vref(&cu->tc, idx);
        if (ve && ve->xmm >= 4 && ve->ktag == TJIT_KTAG_F64) {
            tc_vs_prepare_push_xmm0(&cu->tc);
            x_movapd_xx(c, 0, ve->xmm);
            tc_vs_push_reg(&cu->tc, TJIT_VS_F64_XMM0);
            break;
        }
        if (ve && ve->xmm >= 4 && ve->ktag == TJIT_KTAG_INT) {
            tc_vs_prepare_push_rax(&cu->tc);
            x_movd_rx(c, X_RAX, ve->xmm);
            tc_vs_push_reg(&cu->tc, TJIT_VS_INT_RAX);
            break;
        }
        tc_vs_prepare_push_no_reg(&cu->tc);
        if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_BOOL_RAX)
            tc_vs_flush_bottom(&cu->tc);
        int32_t tdz_fail = tb_new_label(c), cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_VAR_REF_TDZ, pos, cont, -1, idx, 0);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
        x_mov_rm(c, X_R9, X_R9, (int32_t)(idx * 8));
        x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
        x_cmp32_mi(c, X_R9, 8, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, tdz_fail);
        {
            uint8_t pre_d = (uint8_t)cu->tc.vs_depth;
            uint8_t pre_k = cu->tc.vs[0].kind, pre_br = cu->tc.vs[0].base_reg;
            int32_t pre_dp = cu->tc.vs[0].disp, pre_im = cu->tc.vs[0].imm,
                    pre_tg = cu->tc.vs[0].tag;
            tc_vs_prepare_push_rax(&cu->tc);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
            x_jmp(c, cont);
            tb_bind(c, tdz_fail);
            if (pre_d == 1)
                tc_emit_push_vslot_code(c, pre_k, pre_br, pre_dp, pre_im, pre_tg);
            x_jmp(c, slow);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_put_var_ref_check:
    case OP_put_var_ref_check_init: {
        uint32_t idx = get_u16(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow_tdz = tc_add_slow(&cu->tc, TJIT_SLOW_VAR_REF_TDZ, pos, cont, -1, idx, 0);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
        x_mov_rm(c, X_R9, X_R9, (int32_t)(idx * 8));
        x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        if (op == OP_put_var_ref_check) {
            int in_lp_vrc = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
            x_jcc(c, X_CC_E, slow_tdz);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
            x_store_jsval(c, X_R9, 0, X_RCX, X_R8);
            if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_vrc)) {
                int32_t slow_free = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_free);
            }
        } else {
            x_jcc(c, X_CC_NE, slow_tdz);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
            x_store_jsval(c, X_R9, 0, X_RCX, X_R8);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_put_var_ref0:
    case OP_put_var_ref1:
    case OP_put_var_ref2:
    case OP_put_var_ref3:
    case OP_put_var_ref:
    case OP_set_var_ref0:
    case OP_set_var_ref1:
    case OP_set_var_ref2:
    case OP_set_var_ref3:
    case OP_set_var_ref: {
        int is_set = (op == OP_set_var_ref || (op >= OP_set_var_ref0 && op <= OP_set_var_ref3));
        uint32_t idx = (op == OP_put_var_ref || op == OP_set_var_ref) ? get_u16(bc + pos + 1)
                       : is_set ? (uint32_t)(op - OP_set_var_ref0)
                                : (uint32_t)(op - OP_put_var_ref0);
        int in_lp_vr = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
        x_mov_rm(c, X_R9, X_R9, (int32_t)(idx * 8));
        x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
        if (is_set) {
            x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
            x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
        } else {
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
        }
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_store_jsval(c, X_R9, 0, X_RCX, X_R8);
        if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_vr)) {
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
            tb_bind(c, cont);
        }
        break;
    }
    case OP_lnot: {
        if (cu->tc.vs_depth > 0) {
            int ti = cu->tc.vs_depth - 1;
            uint8_t vk = cu->tc.vs[ti].kind;
            if (vk == TJIT_VS_CONST_IMM) {
                int truthy = (cu->tc.vs[ti].tag == JS_TAG_INT || cu->tc.vs[ti].tag == JS_TAG_BOOL ||
                              cu->tc.vs[ti].tag == JS_TAG_SHORT_BIG_INT)
                                 ? (cu->tc.vs[ti].imm != 0)
                                 : 0;
                cu->tc.vs[ti].imm = !truthy;
                cu->tc.vs[ti].tag = JS_TAG_BOOL;
                break;
            }
            if (vk == TJIT_VS_BOOL_RAX) {
                x_xor32_ri(c, X_RAX, 1);
                break;
            }
            if (vk == TJIT_VS_INT_RAX) {
                x_test32_rr(c, X_RAX, X_RAX);
                x_setcc(c, X_CC_E, X_RAX);
                x_movzx8_rr(c, X_RAX, X_RAX);
                cu->tc.vs[ti].kind = TJIT_VS_BOOL_RAX;
                break;
            }
            tc_flush_tos(&cu->tc);
        }
        {
            int32_t cont = tb_new_label(c), sres = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_LNOT, pos, sres, -1, 0, 0);
            int32_t push_true_lbl = tb_new_label(c), lnot_obj = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_E, push_true_lbl);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_jcc(c, X_CC_E, push_true_lbl);
            x_mov32_rr(c, X_R8, X_RDX);
            x_and32_ri(c, X_R8, ~1);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_NE, lnot_obj);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_test32_rr(c, X_RAX, X_RAX);
            x_setcc(c, X_CC_E, X_RAX);
            x_movzx8_rr(c, X_RAX, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, lnot_obj);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_RAX, X_R13, -16);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, push_true_lbl);
            x_mov_ri32(c, X_RAX, 1);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, sres);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, cont);
            tc_vs_push_reg(&cu->tc, TJIT_VS_BOOL_RAX);
        }
        break;
    }
    case OP_perm3:
        (void)tc_emit_stack_common_op(&cu->tc, ctx, jrt, op, 0, pos);
        break;
    case OP_rot3l: /* x a b -> a b x */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -48);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        break;
    case OP_rot3r: /* a b x -> x a b */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -16, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -48);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -48, X_RAX, X_RDX);
        break;
    case OP_rot4l: /* x a b c -> a b c x */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -64);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -48);
        x_store_jsval(c, X_R13, -64, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        break;
    case OP_rot5l: /* x a b c d -> a b c d x (emitted by yield*) */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -80);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -64);
        x_store_jsval(c, X_R13, -80, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -48);
        x_store_jsval(c, X_R13, -64, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        break;
    case OP_swap2: /* a b c d -> c d a b */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -64);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -64, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -48);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        break;
    case OP_perm4: /* obj prop a b -> a obj prop b */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -48);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -64);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -64, X_RAX, X_RDX);
        break;
    case OP_perm5: /* this obj prop a b -> a this obj prop b */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -48);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -64);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -80);
        x_store_jsval(c, X_R13, -64, X_RCX, X_R8);
        x_store_jsval(c, X_R13, -80, X_RAX, X_RDX);
        break;
    case OP_insert4: /* this obj prop a -> a this obj prop a */
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -16, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -48);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -64);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_store_jsval(c, X_R13, -64, X_RAX, X_RDX);
        x_add64_ri(c, X_R13, 16);
        break;
    case OP_push_bigint_i32: {
        int32_t bimm = (int32_t)get_u32(bc + pos + 1);
        tc_vs_push_imm(&cu->tc, bimm, JS_TAG_SHORT_BIG_INT);
        break;
    }
    case OP_special_object: {
        uint32_t arg = bc[pos + 1];
        cu->uses_this = 1; /* skip LEAF_SIMPLE so normal fast lane initializes cst.func_obj */
        if (arg == OP_SPECIAL_OBJECT_HOME_OBJECT) {
            int32_t ho_undef = tb_new_label(c), ho_done = tb_new_label(c);
            x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, func_obj));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSObject, u.func.home_object));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, ho_undef);
            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_R13, 0, X_RAX);
            x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, ho_done);
            tb_bind(c, ho_undef);
            x_mov_mi32(c, X_R13, 0, 0);
            x_mov_mi32(c, X_R13, 8, JS_TAG_UNDEFINED);
            x_add64_ri(c, X_R13, 16);
            tb_bind(c, ho_done);
            break;
        }
        if (arg == OP_SPECIAL_OBJECT_THIS_FUNC && !cu->is_coro) {
            x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, func_obj));
            if (tc_is_self_callee_push_pc(cu, pos)) {
                x_mov_mr(c, X_R13, 0, X_RAX);
                x_mov_mi32(c, X_R13, 8, TJIT_TAG_BORROWED_SELF);
            } else {
                x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_mov_mr(c, X_R13, 0, X_RAX);
                x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
            }
            x_add64_ri(c, X_R13, 16);
            break;
        }
        if (arg == OP_SPECIAL_OBJECT_NEW_TARGET && !cu->is_coro) {
            x_load_jsval(c, X_RAX, X_RDX, X_RBX, offsetof(TJitState, new_target));
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        }
        if (arg == OP_SPECIAL_OBJECT_ARGUMENTS || arg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS ||
            arg == OP_SPECIAL_OBJECT_NEW_TARGET || arg == OP_SPECIAL_OBJECT_IMPORT_META) {
            cu->has_special_obj = 1;
        }
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_SPECIAL_OBJECT, pos, cont, -1, arg, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_to_propkey2: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_TO_PROPKEY2, pos, cont, -1, 0, 0);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, slow);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
        x_jcc(c, X_CC_NE, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_push_atom_value: {
        uint32_t atom = get_u32(bc + pos + 1);
        if (next_pos < cu->emit_range_hi && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
            (bc[next_pos] == OP_get_array_el || bc[next_pos] == OP_get_array_el2) &&
            tc_atom_can_lower_bracket_to_field(ctx, atom)) {
            int is_f2 = (bc[next_pos] == OP_get_array_el2);
            TJitBracketICSite *bric = tjit_alloc_bric_site(jrt, atom);
            uint8_t *bg_stub = bric ? tjit_ensure_bric_get_stub(jrt) : NULL;
            size_t exo_o = tjit_bf_layout()->obj_exotic_off;
            uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
            if (bric && bg_stub) {
                tc_sc_clear_xmm_unpinned(&cu->tc);
                /* Zero-stack VS-native bracket property read (e.g. value['id'], this['n'], P['n'])! */
                if (!is_f2 && cu->tc.vs_depth >= 1 &&
                    (cu->tc.vs[cu->tc.vs_depth - 1].kind == TJIT_VS_BORROW ||
                     cu->tc.vs[cu->tc.vs_depth - 1].kind == TJIT_VS_VAL_REG)) {
                    int ti = cu->tc.vs_depth - 1;
                    int is_vreg = (cu->tc.vs[ti].kind == TJIT_VS_VAL_REG);
                    uint8_t sp_x3 =
                        (ti == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind)) ? cu->tc.vs[0].kind : 0;
                    uint8_t breg = cu->tc.vs[ti].base_reg;
                    int32_t bdisp = cu->tc.vs[ti].disp;
                    int32_t cont = tb_new_label(c), slow_res = tb_new_label(c),
                            fb_push = tb_new_label(c);
                    int32_t fin_v = tb_new_label(c), call_bg = tb_new_label(c);
                    int32_t miss_unsp = tb_new_label(c), miss_spilled = tb_new_label(c);
                    int32_t exc_vr = is_vreg ? tb_new_label(c) : cu->tc.exit_exception_lbl;
                    int32_t slow =
                        tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, pos, slow_res, -1, atom, 2u);
                    if (is_vreg) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, fb_push);
                        x_mov_rr(c, X_R8, X_RAX);
                        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_jcc(c, X_CC_LE, fb_push);
                    } else {
                        x_cmp32_mi(c, breg, bdisp + 8, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, fb_push);
                        x_mov_rm(c, X_R8, breg, bdisp);
                    }
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)bric);
                    x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
                    x_jcc(c, X_CC_NE, call_bg);
                    x_movzx16_rm(c, X_RSI, X_R11, offsetof(TJitBracketICSite, own_slot));
                    x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
                    x_jcc(c, X_CC_AE, call_bg);
                    x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
                    x_shl64_ri(c, X_RCX, 2);
                    x_add64_rr(c, X_RCX, X_R10);
                    x_mov_rm_idx(c, X_RCX, X_RCX, X_RSI, 3,
                                 (int32_t)offsetof(JSShape, hash_table) + 4);
                    x_mov_rr(c, X_RAX, X_RCX);
                    x_shr64_ri(c, X_RAX, 32);
                    x_cmp32_ri(c, X_RAX, (int32_t)atom);
                    x_jcc(c, X_CC_NE, call_bg);
                    x_test32_ri(c, X_RCX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
                    x_jcc(c, X_CC_NE, miss_unsp);
                    x_shl64_ri(c, X_RSI, 4);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                    x_add64_rr(c, X_R9, X_RSI);
                    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_jmp(c, fin_v);

                    tb_bind(c, call_bg);
                    if (sp_x3)
                        tc_emit_push_vslot_code(c, sp_x3, 0, 0, 0, 0);
                    x_mov_ri32(c, X_RCX, (int32_t)atom);
                    x_call_stub(c, jrt, bg_stub);
                    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                    x_jcc(c, X_CC_E, sp_x3 ? miss_spilled : miss_unsp);
                    if (sp_x3) {
                        x_sub64_ri(c, X_R13, 16);
                        tc_emit_reload_xmm3_from_r13(c, sp_x3);
                    }
                    tc_sc_emit_reload_live_xmm(c, &cu->tc);

                    tb_bind(c, fin_v);
                    if (is_vreg)
                        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    {
                        struct TJitColdGf cg;
                        memset(&cg, 0, sizeof(cg));
                        cg.kind = 4;
                        cg.is_vreg = (uint8_t)is_vreg;
                        cg.sp_x3 = sp_x3;
                        cg.base_reg = breg;
                        cg.disp = bdisp;
                        cg.fb_lbl = miss_unsp;
                        cg.fb_spilled = miss_spilled;
                        cg.fb_push = fb_push;
                        cg.exc_vr = exc_vr;
                        cg.slow_res = slow_res;
                        cg.slow_gf = slow;
                        cg.cont = cont;
                        tc_add_cold_gf(&cu->tc, cg);
                    }
                    tb_bind(c, cont);
                    cu->tc.vs[ti].kind = TJIT_VS_VAL_REG;
                    next_pos += 1u;
                    break;
                }
                /* Flushed TOS path (incl. OP_get_array_el2 like `item["~run"](dataset)` in valibot!) */
                tc_flush_tos(&cu->tc);
                int32_t cont = tb_new_label(c), call_bg = tb_new_label(c), fin_v = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, pos, cont, -1, atom,
                                           (uint32_t)is_f2 | 2u);
                x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, slow);
                x_mov_rm(c, X_R8, X_R13, -16);
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)bric);
                x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
                x_jcc(c, X_CC_NE, call_bg);
                x_movzx16_rm(c, X_RSI, X_R11, offsetof(TJitBracketICSite, own_slot));
                x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
                x_jcc(c, X_CC_AE, call_bg);
                x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
                x_shl64_ri(c, X_RCX, 2);
                x_add64_rr(c, X_RCX, X_R10);
                x_mov_rm_idx(c, X_RCX, X_RCX, X_RSI, 3, (int32_t)offsetof(JSShape, hash_table) + 4);
                x_mov_rr(c, X_RAX, X_RCX);
                x_shr64_ri(c, X_RAX, 32);
                x_cmp32_ri(c, X_RAX, (int32_t)atom);
                x_jcc(c, X_CC_NE, call_bg);
                x_test32_ri(c, X_RCX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
                x_jcc(c, X_CC_NE, slow);
                x_shl64_ri(c, X_RSI, 4);
                x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                x_add64_rr(c, X_R9, X_RSI);
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_jmp(c, fin_v);

                tb_bind(c, call_bg);
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, bg_stub);
                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                x_jcc(c, X_CC_E, slow);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);

                tb_bind(c, fin_v);
                if (is_f2) {
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                } else {
                    int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
                    x_load_jsval(c, X_RCX, X_R9, X_R13, -16);
                    x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
                    x_mov_rr(c, X_RAX, X_RCX);
                    x_mov32_rr(c, X_RDX, X_R9);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, slow_fr);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                }
                tb_bind(c, cont);
                next_pos += 1u;
                break;
            }
        }
        (void)tc_emit_stack_common_op(&cu->tc, ctx, jrt, op, atom, pos);
        break;
    }
    case OP_set_loc_uninitialized: {
        uint32_t idx = get_u16(bc + pos + 1);
        int in_lp_slu = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
        if (idx < 64u)
            cu->tdz_checked_mask &= ~(UINT64_C(1) << idx);
        TJitSlotEntry *es = tc_sc_get_or_alloc(&cu->tc, 0, idx);
        int slu_old_nonref = (es && tc_sc_ktag_is_nonref(es->ktag));
        if (es && !es->pinned) {
            es->ktag = TJIT_KTAG_NONREF;
            es->xmm = -1;
        }
        if (!slu_old_nonref)
            x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
        x_mov_mi32(c, X_R14, (int32_t)(idx * 16), 0);
        x_mov_mi32(c, X_R14, (int32_t)(idx * 16 + 8), JS_TAG_UNINITIALIZED);
        if (!slu_old_nonref) {
            if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_slu)) {
                int32_t cont = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, pos, cont, -1, idx, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                tb_bind(c, cont);
            }
        }
        break;
    }
    case OP_set_name: {
        uint32_t atom = get_u32(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_SET_NAME, pos, cont, -1, atom, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_fclosure8:
    case OP_fclosure: {
        {
            int elide_fc = 0;
            for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++) {
                if (cu->inl_plans[ii].is_iife_elided && cu->inl_plans[ii].fclosure_pos == pos) {
                    elide_fc = 1;
                    break;
                }
            }
            if (elide_fc) {
                tc_flush_tos(&cu->tc);
                x_mov_mi32(c, X_R13, 0, 0);
                x_mov_mi32(c, X_R13, 8, JS_TAG_UNDEFINED);
                x_add64_ri(c, X_R13, 16);
                break;
            }
        }
        uint32_t idx = (op == OP_fclosure8) ? bc[pos + 1] : get_u32(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FCLOSURE, pos, cont, -1, idx, 0);
        JSValue bval = (idx < (uint32_t)b->cpool_count) ? b->cpool[idx] : JS_UNDEFINED;
        if (JS_VALUE_GET_TAG(bval) == JS_TAG_FUNCTION_BYTECODE) {
            JSFunctionBytecode *ccb = (JSFunctionBytecode *)JS_VALUE_GET_PTR(bval);
            if (tc_can_fast_fclosure_refs(ccb)) {
                if (b->var_ref_count > 0)
                    cu->has_fclosure = 1;
                TJitClosSite *csite =
                    (!cu->is_coro && jrt) ? tjit_alloc_clos_site(jrt, b, ccb) : NULL;
                uint8_t *fc_st = (csite && jrt) ? tjit_ensure_fclosure_fast_stub(jrt) : NULL;
                if (csite && fc_st) {
                    x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)csite);
                    x_call_stub(c, jrt, fc_st);
                } else if (csite) {
                    x_mov_rr(c, X_RDI, X_R12);
                    x_mov_rr(c, X_RSI, X_RBX);
                    x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)csite);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_fclosure_site_cold);
                    x_call_c_reg(c, X_RAX);
                } else {
                    x_mov_rr(c, X_RDI, X_R12);
                    if (ccb->closure_var_count == 0) {
                        x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)ccb);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_fclosure0);
                    } else {
                        x_mov_rr(c, X_RSI, X_RBX);
                        x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)ccb);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_fclosure_refs);
                    }
                    x_call_c_reg(c, X_RAX);
                }
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, slow);
                x_mov_mr(c, X_R13, 0, X_RAX);
                x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, cont);
                tb_bind(c, cont);
                break;
            }
        }
        if (b->var_ref_count > 0)
            cu->has_fclosure = 1;
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_initial_yield:
    case OP_return_async:
    case OP_yield:
    case OP_yield_star:
    case OP_async_yield_star:
    case OP_await: {
        cu->tdz_checked_mask = 0;
        if (!cu->is_coro) {
            cu->has_bailout = 1;
            tc_emit_bailout(c, b, pos, cu->tc.exit_return_lbl);
            break;
        }
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)(bc + next_pos));
        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
        if (op == OP_initial_yield || op == OP_return_async) {
            x_mov_mi32(c, X_RBX, offsetof(TJitState, result), 0);
            x_mov_mi32(c, X_RBX, offsetof(TJitState, result) + 8, JS_TAG_UNDEFINED);
        } else {
            int32_t y_code = (op == OP_yield)   ? FUNC_RET_YIELD
                             : (op == OP_await) ? FUNC_RET_AWAIT
                                                : FUNC_RET_YIELD_STAR;
            x_mov_mi32(c, X_RBX, offsetof(TJitState, result), y_code);
            x_mov_mi32(c, X_RBX, offsetof(TJitState, result) + 8, JS_TAG_INT);
        }
        x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_YIELD);
        x_jmp(c, cu->tc.exit_return_lbl);
        break;
    }
    case OP_is_undefined:
    case OP_is_null: {
        int want_tag = (op == OP_is_undefined) ? JS_TAG_UNDEFINED : JS_TAG_NULL;
        if (cu->tc.vs_depth > 0) {
            int ti = cu->tc.vs_depth - 1;
            uint8_t vk = cu->tc.vs[ti].kind;
            if (vk == TJIT_VS_CONST_IMM) {
                cu->tc.vs[ti].imm = (cu->tc.vs[ti].tag == want_tag) ? 1 : 0;
                cu->tc.vs[ti].tag = JS_TAG_BOOL;
                break;
            }
            if (vk == TJIT_VS_INT_RAX || vk == TJIT_VS_BOOL_RAX || vk == TJIT_VS_F64_XMM0) {
                cu->tc.vs[ti].kind = TJIT_VS_CONST_IMM;
                cu->tc.vs[ti].imm = 0;
                cu->tc.vs[ti].tag = JS_TAG_BOOL;
                break;
            }
            if (vk == TJIT_VS_BORROW && (ti == 0 || !tc_vs_uses_rax(cu->tc.vs[0].kind))) {
                x_cmp32_mi(c, cu->tc.vs[ti].base_reg, cu->tc.vs[ti].disp + 8, want_tag);
                x_setcc(c, X_CC_E, X_RAX);
                x_movzx8_rr(c, X_RAX, X_RAX);
                cu->tc.vs[ti].kind = TJIT_VS_BOOL_RAX;
                break;
            }
            tc_flush_tos(&cu->tc);
        }
        (void)tc_emit_stack_common_op(&cu->tc, ctx, jrt, op, 0, pos);
        break;
    }
    case OP_push_empty_string:
        (void)tc_emit_stack_common_op(&cu->tc, ctx, jrt, op, 0, pos);
        break;
    case OP_typeof_is_undefined: {
        if (cu->tc.vs_depth >= 1) {
            int ti = cu->tc.vs_depth - 1;
            uint8_t tk = cu->tc.vs[ti].kind;
            if (tk == TJIT_VS_INT_RAX || tk == TJIT_VS_BOOL_RAX || tk == TJIT_VS_F64_XMM0) {
                if (ti == 1 && tc_vs_uses_rax(cu->tc.vs[0].kind))
                    tc_vs_flush_bottom(&cu->tc);
                ti = cu->tc.vs_depth - 1;
                x_xor32_rr(c, X_RAX, X_RAX);
                cu->tc.vs[ti].kind = TJIT_VS_BOOL_RAX;
                break;
            } else if (tk == TJIT_VS_CONST_IMM) {
                cu->tc.vs[ti].imm = (cu->tc.vs[ti].tag == JS_TAG_UNDEFINED) ? 1 : 0;
                cu->tc.vs[ti].tag = JS_TAG_BOOL;
                break;
            } else if (tk == TJIT_VS_BORROW && !(ti == 1 && tc_vs_uses_rax(cu->tc.vs[0].kind))) {
                uint8_t breg = cu->tc.vs[ti].base_reg;
                int32_t bdisp = cu->tc.vs[ti].disp;
                int32_t tu_f = tb_new_label(c), tu_chk = tb_new_label(c),
                        tu_sl_res = tb_new_label(c), tu_dn = tb_new_label(c);
                uint8_t sp_x3 =
                    (ti == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind)) ? cu->tc.vs[0].kind : 0;
                int32_t tu_sl = tc_add_slow(&cu->tc, TJIT_SLOW_TYPEOF_IS, pos, tu_sl_res, -1, 0, 0);
                x_mov32_rm(c, X_RDX, breg, bdisp + 8);
                x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                x_jcc(c, X_CC_NE, tu_chk);
                x_mov_ri32(c, X_RAX, 1);
                x_jmp(c, tu_dn);
                tb_bind(c, tu_chk);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, tu_f);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, tu_f);
                /* Slow path for JSObject (checks is_HTMLDDA) / String / Symbol / BigInt */
                if (sp_x3)
                    tc_emit_push_vslot_code(c, sp_x3, 0, 0, 0, 0);
                tc_emit_push_vslot_code(c, TJIT_VS_BORROW, breg, bdisp, 0, 0);
                x_jmp(c, tu_sl);
                tb_bind(c, tu_sl_res);
                x_sub64_ri(c, X_R13, 16);
                x_mov32_rm(c, X_RAX, X_R13, 0);
                if (sp_x3) {
                    x_sub64_ri(c, X_R13, 16);
                    tc_emit_reload_xmm3_from_r13(c, sp_x3);
                }
                x_jmp(c, tu_dn);
                tb_bind(c, tu_f);
                x_xor32_rr(c, X_RAX, X_RAX);
                tb_bind(c, tu_dn);
                cu->tc.vs[ti].kind = TJIT_VS_BOOL_RAX;
                break;
            }
            tc_flush_tos(&cu->tc);
        }
        (void)tc_emit_stack_common_op(&cu->tc, ctx, jrt, op, 0, pos);
        break;
    }
    case OP_typeof_is_function:
        (void)tc_emit_stack_common_op(&cu->tc, ctx, jrt, op, 0, pos);
        break;
    case OP_nip1: { /* a b c -> b c */
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -48);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -32);
        x_store_jsval(c, X_R13, -48, X_RCX, X_R8);
        x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
        x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
        x_sub64_ri(c, X_R13, 16);
        x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_dup3: /* a b c -> a b c a b c (+ G8-4j fused 7B `for await` loop header!) */
        if (cu->is_coro && pos + 7u < bc_len && bc[pos + 1u] == OP_drop &&
            bc[pos + 2u] == OP_call_method && get_u16(bc + pos + 3u) == 0u &&
            bc[pos + 5u] == OP_await && bc[pos + 6u] == OP_iterator_get_value_done &&
            cu->tc.pc_labels[pos + 2u] >= 0 && cu->tc.pc_labels[pos + 5u] >= 0 &&
            cu->tc.pc_labels[pos + 7u] >= 0) {
            int32_t fa_chk3 = tb_new_label(c), fa_chk0 = tb_new_label(c);
            x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)(bc + pos));
            x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_for_await_loop_step);
            x_call_c_reg(c, X_RAX);
            tc_sc_reset_all(&cu->tc);
            x_cmp32_ri(c, X_RAX, 2);
            x_jcc(c, X_CC_NE, fa_chk3);
            x_add64_ri(c, X_R13, 32);
            x_jmp(c, cu->tc.pc_labels[pos + 7u]);
            tb_bind(c, fa_chk3);
            x_cmp32_ri(c, X_RAX, 3);
            x_jcc(c, X_CC_NE, fa_chk0);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, cu->tc.pc_labels[pos + 5u]);
            tb_bind(c, fa_chk0);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
            x_add64_ri(c, X_R13, 32);
            x_jmp(c, cu->tc.pc_labels[pos + 2u]);
            break;
        }
        for (int k = 0; k < 3; k++) {
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -48 + k * 16);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, k * 16, X_RAX, X_RDX);
        }
        x_add64_ri(c, X_R13, 48);
        break;
    case OP_throw: {
        int32_t slow =
            tc_add_slow(&cu->tc, TJIT_SLOW_THROW, pos, cu->tc.exit_exception_lbl, -1, 0, 0);
        x_jmp(c, slow);
        break;
    }
    case OP_to_object: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_TO_OBJECT, pos, cont, -1, 0, 0);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_to_propkey: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_TO_PROPKEY, pos, cont, -1, 0, 0);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, cont);
        x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
        x_jcc(c, X_CC_E, cont);
        x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
        x_jcc(c, X_CC_NE, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_check_ctor: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CHECK_CTOR, pos, cont, -1, 0, 0);
        x_cmp32_mi(c, X_RBX, offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
        x_jcc(c, X_CC_E, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_init_ctor: {
        cu->has_special_obj = 1;
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_INIT_CTOR, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_rest: {
        uint32_t first = get_u16(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_REST, pos, cont, -1, first, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_pow: {
        if (cu->tc.vs_depth == 2)
            tc_vs_flush_bottom(&cu->tc);
        if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_CONST_IMM &&
            cu->tc.vs[0].tag == JS_TAG_INT) {
            x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
            cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
        } else if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind != TJIT_VS_INT_RAX) {
            tc_flush_tos(&cu->tc);
        }
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, (uint32_t)OP_pow, 0);
        if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_INT_RAX) {
            int32_t flush_slow = tb_new_label(c), pow_f64 = tb_new_label(c);
            int32_t tos_exp2 = tb_new_label(c), tos_exp2_f64 = tb_new_label(c),
                    tos_base_f64 = tb_new_label(c);
            x_mov32_rr(c, X_RCX, X_RAX); /* exp */
            x_cmp32_ri(c, X_RCX, 2);
            x_jcc(c, X_CC_E, tos_exp2);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, flush_slow);
            x_cmp32_mi(c, X_R13, -16, 2);
            x_jcc(c, X_CC_NE, flush_slow);
            x_cmp32_ri(c, X_RCX, 53);
            x_jcc(c, X_CC_A, flush_slow);
            x_cmp32_ri(c, X_RCX, 31);
            x_jcc(c, X_CC_AE, pow_f64);
            x_mov_ri32(c, X_RAX, 1);
            x_shl32_cl(c, X_RAX);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            x_jmp(c, cont);
            tb_bind(c, pow_f64);
            x_lea(c, X_RAX, X_RCX, 1023);
            x_shl64_ri(c, X_RAX, 52);
            x_mov_mr(c, X_R13, -16, X_RAX);
            x_mov_mi32(c, X_R13, -8, JS_TAG_FLOAT64);
            x_jmp(c, cont);
            tb_bind(c, tos_exp2);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, tos_base_f64);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_imul32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_O, tos_exp2_f64);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            x_jmp(c, cont);
            tb_bind(c, tos_exp2_f64);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_cvtsi2sd(c, 0, X_RAX);
            x_mulsd(c, 0, 0);
            x_movq_rx(c, X_RAX, 0);
            x_mov_mr(c, X_R13, -16, X_RAX);
            x_mov_mi32(c, X_R13, -8, JS_TAG_FLOAT64);
            x_jmp(c, cont);
            tb_bind(c, tos_base_f64);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, flush_slow);
            x_mov_rm(c, X_RAX, X_R13, -16);
            x_movq_xr(c, 0, X_RAX);
            x_mulsd(c, 0, 0);
            x_movq_rx(c, X_RAX, 0);
            x_mov_mr(c, X_R13, -16, X_RAX);
            x_jmp(c, cont);
            tb_bind(c, flush_slow);
            x_mov32_mr(c, X_R13, 0, X_RCX);
            x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, slow);
            tb_bind(c, cont);
            cu->tc.vs_depth = 0;
            break;
        }
        {
            int32_t pow_f64 = tb_new_label(c), st_exp2 = tb_new_label(c),
                    st_exp2_f64 = tb_new_label(c), st_base_f64 = tb_new_label(c);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, slow);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_cmp32_ri(c, X_RCX, 2);
            x_jcc(c, X_CC_E, st_exp2);
            x_cmp32_mi(c, X_R13, -24, JS_TAG_INT);
            x_jcc(c, X_CC_NE, slow);
            x_cmp32_mi(c, X_R13, -32, 2);
            x_jcc(c, X_CC_NE, slow);
            x_cmp32_ri(c, X_RCX, 53);
            x_jcc(c, X_CC_A, slow);
            x_cmp32_ri(c, X_RCX, 31);
            x_jcc(c, X_CC_AE, pow_f64);
            x_mov_ri32(c, X_RAX, 1);
            x_shl32_cl(c, X_RAX);
            x_mov32_mr(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, pow_f64);
            x_lea(c, X_RAX, X_RCX, 1023);
            x_shl64_ri(c, X_RAX, 52);
            x_mov_mr(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, st_exp2);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, st_base_f64);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_imul32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_O, st_exp2_f64);
            x_mov32_mr(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, st_exp2_f64);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_cvtsi2sd(c, 0, X_RAX);
            x_mulsd(c, 0, 0);
            x_movq_rx(c, X_RAX, 0);
            x_mov_mr(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, st_base_f64);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_RAX, X_R13, -32);
            x_movq_xr(c, 0, X_RAX);
            x_mulsd(c, 0, 0);
            x_movq_rx(c, X_RAX, 0);
            x_mov_mr(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_get_super: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_SUPER, pos, cont, -1, 0, 0);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, slow);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RCX, JS_CLASS_PROXY);
        x_jcc(c, X_CC_E, slow);
        x_mov_rm(c, X_RDX, X_RAX, offsetof(JSObject, shape));
        x_mov_rm(c, X_RDX, X_RDX, offsetof(JSShape, proto));
        x_test64_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, slow);
        x_add32_mi(c, X_RDX, TJIT_RC_OFF, 1);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_mov_mr(c, X_R13, -16, X_RDX);
        tb_bind(c, cont);
        break;
    }
    case OP_get_super_value: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_SUPER_VALUE, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_check_ctor_return: {
        int32_t cont = tb_new_label(c);
        int32_t push_true = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CHECK_CTOR_RET, pos, cont, -1, 0, 0);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, push_true);
        x_mov_mi32(c, X_R13, 0, 0);
        x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
        x_add64_ri(c, X_R13, 16);
        x_jmp(c, cont);
        tb_bind(c, push_true);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
        x_jcc(c, X_CC_NE, slow);
        x_mov_mi32(c, X_R13, 0, 1);
        x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
        x_add64_ri(c, X_R13, 16);
        tb_bind(c, cont);
        break;
    }
    case OP_append: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_APPEND, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_apply: {
        uint32_t magic = get_u16(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_APPLY, pos, cont, -1, magic, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_for_of_start: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FOR_OF_START, pos, cont, -1, 0, 0);
        if (jrt && ctx == b->realm && !(next_pos < bc_len && bc[next_pos] == OP_drop)) {
            /* F3-5: Inline fast-array iterator setup when Array.prototype & IteratorPrototype epochs match! */
            size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
            x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow);
            /* Decline zero-alloc elision when an active finite JS_SetMemoryLimit quota is installed */
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&ctx->rt->malloc_state.malloc_limit);
            x_mov_rm(c, X_RAX, X_RAX, 0);
            x_add64_ri(c, X_RAX, 1);
            x_mov_ri64(c, X_RCX, ~(uint64_t)1);
            x_test64_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_NE, slow);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
            x_mov_rm(c, X_RAX, X_RAX, 0);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, slow);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)&jrt->arr_iter_epoch);
            x_cmp64_mr(c, X_RCX, 0, X_RAX);
            x_jcc(c, X_CC_NE, slow);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)&jrt->no_ret_epoch);
            x_cmp64_mr(c, X_RCX, 0, X_RAX);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_R8, X_R13, -16); /* JSObject *arr */
            x_movzx16_rm(c, X_RCX, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RCX, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_NE, slow);
            x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
            x_jcc(c, X_CC_E, slow);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, shape));
            x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, array_shape));
            x_cmp64_rr(c, X_R9, X_RCX);
            {
                int32_t sh_ok = tb_new_label(c);
                x_jcc(c, X_CC_E, sh_ok);
                x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, regexp_result_shape));
                x_cmp64_rr(c, X_R9, X_RCX);
                x_jcc(c, X_CC_NE, slow);
                tb_bind(c, sh_ok);
            }
            /* Verify arr.length == arr->u.array.count (no trailing holes) */
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, slow);
            x_mov32_rm(c, X_RAX, X_R9, 0);
            x_cmp32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
            x_jcc(c, X_CC_NE, slow);
            /* Verify Array.prototype & ArrayIteratorPrototype shapes still match cached shapes! */
            x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, class_proto));
            x_mov_rm(c, X_R9, X_R9, JS_CLASS_ARRAY * (int)sizeof(JSValue));
            x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, shape));
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)&jrt->arr_proto_shape);
            x_cmp64_mr(c, X_RCX, 0, X_R9);
            x_jcc(c, X_CC_NE, slow);
            x_mov_mi32(c, X_R13, 0, 0);
            x_mov_mi32(c, X_R13, 8, TJIT_TAG_FAST_ARR_ITER);
            x_mov_mi32(c, X_R13, 16, 0);
            x_mov_mi32(c, X_R13, 24, JS_TAG_CATCH_OFFSET);
            x_add64_ri(c, X_R13, 32);
            tb_bind(c, cont);
            break;
        }
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_for_await_of_start: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FOR_AWAIT_OF_START, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_iterator_next: {
        if (cu->is_coro && pos + 3u < bc_len && bc[pos + 1u] == OP_await &&
            bc[pos + 2u] == OP_iterator_get_value_done &&
            !tc_is_boundary(cu->tc.boundaries, pos + 1u) &&
            !tc_is_boundary(cu->tc.boundaries, pos + 2u) && cu->tc.pc_labels[pos + 3u] >= 0) {
            int32_t cont = tb_new_label(c), in_exc = tb_new_label(c);
            x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)(bc + pos));
            x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_for_await_fused);
            x_call_c_reg(c, X_RAX);
            tc_sc_reset_all(&cu->tc);
            x_cmp32_ri(c, X_RAX, 2);
            if (1) {
                int32_t not_unboxed = tb_new_label(c);
                x_jcc(c, X_CC_NE, not_unboxed);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, cu->tc.pc_labels[pos + 3u]);
                tb_bind(c, not_unboxed);
            }
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, in_exc);
            x_jmp(c, cont);
            tb_bind(c, in_exc);
            x_jmp(c, cu->tc.exit_exception_lbl);
            tb_bind(c, cont);
            break;
        }
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_ITERATOR_NEXT, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_iterator_get_value_done: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_ITERATOR_GET_VALUE_DONE, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_iterator_call: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_ITERATOR_CALL, pos, cont, -1, bc[pos + 1], 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_for_of_next: {
        uint32_t depth = bc[pos + 1];
        int32_t off_b = (-3 - (int32_t)depth) * 16;
        int32_t cont = tb_new_label(c);
        int32_t check_done = tb_new_label(c);
        int32_t already_done = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FOR_OF_NEXT, pos, cont, -1, depth, 0);
        int32_t fused_body_lbl = -1;
        if (next_pos < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
            (bc[next_pos] == OP_if_false8 || bc[next_pos] == OP_if_false)) {
            int32_t btgt = tc_branch_target(bc, next_pos, bc[next_pos]);
            if (btgt >= 0 && (uint32_t)btgt < bc_len && cu->tc.pc_labels[btgt] >= 0)
                fused_body_lbl = cu->tc.pc_labels[btgt];
        }

        int32_t try_gen_iter = tb_new_label(c);
        x_cmp32_mi(c, X_R13, off_b + 24, TJIT_TAG_FAST_ARR_ITER);
        x_jcc(c, X_CC_NE, try_gen_iter);
        x_cmp32_mi(c, X_R13, off_b + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, already_done);

        x_mov_rm(c, X_R8, X_R13, off_b);
        {
            size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
            x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
            x_jcc(c, X_CC_E, slow);
        }
        x_mov32_rm(c, X_RCX, X_R13, off_b + 16);
        x_mov32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
        x_cmp32_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_AE, check_done);

        /* Hot dense element step: idx < count */
        x_add32_mi(c, X_R13, off_b + 16, 1);
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
        if (fused_body_lbl >= 0) {
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, fused_body_lbl);
        } else {
            x_mov_mi32(c, X_R13, 16, 0);
            x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
            x_add64_ri(c, X_R13, 32);
            x_jmp(c, cont);
        }

        /* End of array: verify length == count (no sparse tail) and arr->rc > 1 */
        tb_bind(c, check_done);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
        x_jcc(c, X_CC_NE, slow);
        x_mov32_rm(c, X_RDX, X_R9, 0);
        x_cmp32_rr(c, X_RAX, X_RDX);
        x_jcc(c, X_CC_NE, slow);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_R13, off_b, 0);
        x_mov_mi32(c, X_R13, off_b + 8, JS_TAG_UNDEFINED);

        tb_bind(c, already_done);
        x_mov_mi32(c, X_R13, 0, 0);
        x_mov_mi32(c, X_R13, 8, JS_TAG_UNDEFINED);
        x_mov_mi32(c, X_R13, 16, 1);
        x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
        x_add64_ri(c, X_R13, 32);

        if (1) {
            int32_t gen_done_true = tb_new_label(c), stub_gen_exc = tb_new_label(c);
            x_jmp(c, cont);
            int32_t try_ms_iter = tb_new_label(c), ms_done_lbl = tb_new_label(c);
            tb_bind(c, try_gen_iter);
            x_cmp32_mi(c, X_R13, off_b + 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_RAX, X_R13, off_b);
            x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RCX, JS_CLASS_GENERATOR);
            x_jcc(c, X_CC_NE, try_ms_iter);
            /* G8-3: Dispatch via pure-ASM jrt->gen_for_of_next_stub (0 C frames on steady yield!) */
            uint8_t *gf_stub = jrt ? tjit_ensure_gen_for_of_next_stub(jrt) : NULL;
            if (gf_stub) {
                x_lea(c, X_RSI, X_R13, off_b);
                x_mov_ri32(c, X_RDX, -3 - (int32_t)depth);
                x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)(bc + pos + 2));
                x_call_stub(c, jrt, gf_stub);
            } else {
                int32_t fo_sf_ok = tb_new_label(c);
                x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
                x_mov_rm(c, X_RCX, X_RBX, offsetof(TJitState, sf));
                x_test64_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_NE, fo_sf_ok);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)(bc + pos));
                x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
                x_mov_rr(c, X_RDI, X_RBX);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
                x_call_c_reg(c, X_RAX);
                x_mov_rm(c, X_RCX, X_RBX, offsetof(TJitState, sf));
                tb_bind(c, fo_sf_ok);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)(bc + pos + 2));
                x_mov_mr(c, X_RCX, offsetof(JSStackFrame, cur_pc), X_RAX);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_rr(c, X_RSI, X_R13);
                x_mov_ri32(c, X_RDX, -3 - (int32_t)depth);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_for_of_next_gen_direct);
                x_call_c_reg(c, X_RAX);
            }
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_G, slow);
            x_jcc(c, X_CC_S, stub_gen_exc);
            if (fused_body_lbl >= 0) {
                x_cmp32_mi(c, X_R13, 16, 0);
                x_jcc(c, X_CC_NE, gen_done_true);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, fused_body_lbl);
                tb_bind(c, gen_done_true);
            }
            x_add64_ri(c, X_R13, 32);
            x_jmp(c, cont);

            /* AH2: Zero-JSStackFrame Map/Set iterator step with fused_body_lbl branch fusion! */
            tb_bind(c, try_ms_iter);
            x_sub32_ri(c, X_RCX, JS_CLASS_MAP_ITERATOR);
            x_cmp32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_A, slow);
            x_mov_rr(c, X_RDI, X_R12);
            x_lea(c, X_RSI, X_R13, off_b);
            x_mov_rr(c, X_RDX, X_R13);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_for_of_next_map_set_direct);
            x_call_c_reg(c, X_RAX);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_S, stub_gen_exc);
            x_jcc(c, X_CC_NE, ms_done_lbl);
            if (fused_body_lbl >= 0) {
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, fused_body_lbl);
            } else {
                x_add64_ri(c, X_R13, 32);
                x_jmp(c, cont);
            }
            tb_bind(c, ms_done_lbl);
            x_cmp32_ri(c, X_RAX, 2);
            x_jcc(c, X_CC_NE, slow);
            x_add64_ri(c, X_R13, 32);
            x_jmp(c, cont);

            tb_bind(c, stub_gen_exc);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)(bc + pos));
            x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
            x_jmp(c, cu->tc.exit_exception_lbl);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_iterator_close: {
        int32_t cont = tb_new_label(c);
        int32_t drop_done = tb_new_label(c);
        int32_t chk_fast_arr = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_ITERATOR_CLOSE, pos, cont, -1, 0, 0);
        x_cmp32_mi(c, X_R13, -40, JS_TAG_UNDEFINED);
        x_jcc(c, X_CC_NE, chk_fast_arr);
        x_mov32_rm(c, X_RDX, X_R13, -24);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, drop_done);
        x_mov_rm(c, X_RAX, X_R13, -32);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jmp(c, drop_done);
        tb_bind(c, chk_fast_arr);
        if (jrt && ctx == b->realm) {
            x_cmp32_mi(c, X_R13, -24, TJIT_TAG_FAST_ARR_ITER);
            x_jcc(c, X_CC_NE, slow);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
            x_mov_rm(c, X_RAX, X_RAX, 0);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, slow);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)&jrt->no_ret_epoch);
            x_cmp64_mr(c, X_RCX, 0, X_RAX);
            x_jcc(c, X_CC_NE, slow);
            x_cmp32_mi(c, X_R13, -40, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_RAX, X_R13, -48);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        } else {
            x_jmp(c, slow);
        }
        tb_bind(c, drop_done);
        x_sub64_ri(c, X_R13, 48);
        tb_bind(c, cont);
        break;
    }
    case OP_nip_catch: {
        int32_t cont = tb_new_label(c), do_nip = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_NIP_CATCH, pos, cont, -1, 0, 0);
        x_mov32_rm(c, X_RDX, X_R13, -24);
        x_mov32_rr(c, X_RAX, X_RDX);
        x_and32_ri(c, X_RAX, (int32_t)~0x1ffffu);
        x_cmp32_ri(c, X_RAX, (int32_t)TJIT_TAG_CATCH_BASE);
        x_jcc(c, X_CC_E, do_nip);
        x_cmp32_ri(c, X_RDX, JS_TAG_CATCH_OFFSET);
        x_jcc(c, X_CC_NE, slow);
        tb_bind(c, do_nip);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_sub64_ri(c, X_R13, 16);
        tb_bind(c, cont);
        break;
    }
    case OP_define_array_el: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_DEFINE_ARRAY_EL, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_check_object: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CHECK_OBJECT, pos, cont, -1, 0, 0);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_copy_data_properties: {
        uint32_t mask = bc[pos + 1];
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_COPY_DATA_PROPS, pos, cont, -1, mask, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_define_method: {
        uint32_t atom = get_u32(bc + pos + 1);
        uint32_t op_flags = bc[pos + 5];
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_DEFINE_METHOD, pos, cont, -1, atom, op_flags);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_define_method_computed: {
        uint32_t op_flags = bc[pos + 1] | 0x100u;
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_DEFINE_METHOD, pos, cont, -1, 0, op_flags);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_define_class:
    case OP_define_class_computed: {
        cu->has_fclosure = 1;
        cu->has_define_class = 1;
        uint32_t atom = get_u32(bc + pos + 1);
        uint32_t cflags = bc[pos + 5] | (op == OP_define_class_computed ? 0x100u : 0u);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_DEFINE_CLASS, pos, cont, -1, atom, cflags);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_close_loc: {
        cu->has_fclosure = 1;
        uint32_t idx = get_u16(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CLOSE_LOC, pos, cont, -1, idx, 0);
        int vri = (b->vardefs && idx < (uint32_t)b->var_count)
                      ? b->vardefs[b->arg_count + idx].var_ref_idx
                      : -1;
        if (vri >= 0 && vri < b->var_ref_count) {
            x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, sf));
            x_test64_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_E, cont);
            x_mov_rm(c, X_R8, X_R8, offsetof(JSStackFrame, var_refs));
            x_test64_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_E, cont);
            x_cmp64_mi32(c, X_R8, (int32_t)(vri * (int)sizeof(JSVarRef *)), 0);
            x_jcc(c, X_CC_NE, slow);
        } else {
            x_jmp(c, slow);
        }
        tb_bind(c, cont);
        break;
    }
    case OP_catch: {
        cu->has_catch = 1;
        cu->has_catch_op = 1;
        int32_t catch_tgt = (int32_t)pos + 1 + (int32_t)get_u32(bc + pos + 1);
        x_lea_rip_label(c, X_RAX, cu->tc.pc_labels[catch_tgt]);
        x_mov_mr(c, X_R13, 0, X_RAX);
        x_mov_mi32(c, X_R13, 8, (int32_t)(TJIT_TAG_CATCH_BASE | (uint32_t)catch_tgt));
        x_add64_ri(c, X_R13, 16);
        break;
    }
    case OP_gosub: {
        cu->has_catch = 1;
        int32_t tgt = (int32_t)pos + 1 + (int32_t)get_u32(bc + pos + 1);
        x_lea_rip_label(c, X_RAX, cu->tc.pc_labels[next_pos]);
        x_mov_mr(c, X_R13, 0, X_RAX);
        x_mov_mi32(c, X_R13, 8, (int32_t)(TJIT_TAG_GOSUB_BASE | next_pos));
        x_add64_ri(c, X_R13, 16);
        x_jmp(c, cu->tc.pc_labels[tgt]);
        break;
    }
    case OP_ret: {
        cu->has_catch = 1;
        int32_t slow_bo = tb_new_label(c);
        int32_t ok_lbl = tb_new_label(c);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_and32_ri(c, X_RDX, (int32_t)~0x1ffffu);
        x_cmp32_ri(c, X_RDX, (int32_t)TJIT_TAG_GOSUB_BASE);
        x_jcc(c, X_CC_E, ok_lbl);
        tb_bind(c, slow_bo);
        tc_emit_bailout(c, b, pos, cu->tc.exit_return_lbl);
        tb_bind(c, ok_lbl);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_sub64_ri(c, X_R13, 16);
        x_jmp_reg(c, X_RAX);
        break;
    }
    case OP_for_in_start: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FOR_IN_START, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_for_in_next: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FOR_IN_NEXT, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_delete: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_DELETE, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_throw_error: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_THROW_ERROR, pos, cont, -1, 0, 0);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_private_symbol: {
        uint32_t patom = get_u32(bc + pos + 1);
        int32_t cont = tb_new_label(c);
        int32_t slow =
            tc_add_slow(&cu->tc, TJIT_SLOW_PRIVATE_OP, pos, cont, -1, (uint32_t)op, patom);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }
    case OP_get_private_field:
    case OP_put_private_field:
    case OP_check_brand:
    case OP_define_private_field:
    case OP_private_in:
    case OP_add_brand:
    case OP_set_proto:
    case OP_set_name_computed:
    case OP_set_home_object: {
        int32_t cont = tb_new_label(c);
        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_PRIVATE_OP, pos, cont, -1, (uint32_t)op, 0u);
        x_jmp(c, slow);
        tb_bind(c, cont);
        break;
    }

    /* Any other opcode: exact bailout to JS_CallInternal at pc_off */
    default:
        cu->has_bailout = 1;
        tc_emit_bailout(c, b, pos, cu->tc.exit_return_lbl);
        break;
    }
    *p_next_pos = next_pos;
}
