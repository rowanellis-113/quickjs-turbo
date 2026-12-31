/* QuickJS-Turbo x86-64 TJIT Tier-2 Upgrade & CFunc/Value/ALU Stubs */
static __maybe_unused TJitCode *tjit_upgrade_to_tier2(JSContext *ctx, JSFunctionBytecode *b,
                                                      JSVarRef **var_refs)
{
    TJitCode *old_jc = b ? b->tjit_code : NULL;
    if (!old_jc || old_jc->tier >= 2 || old_jc->disabled)
        return old_jc;
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (!jrt || !jrt->enabled) {
        old_jc->tier2_countdown = 1;
        return old_jc;
    }
    old_jc->tier2_countdown = 0;
    tjit_sync_code_call_entries(jrt, old_jc);
    if (jrt->total_bytes >= (jrt->max_bytes * 3u) / 4u) {
        old_jc->tier = 2;
        return old_jc;
    }
    /* G6-2: Trigger Tier-2 recompile when EITHER a CallIC discovered an inlineable callee
     * OR stale uninitialized Tier-1 PropertyIC sites have now matured into monomorphic/polymorphic ICs! */
    int any_gain = 0;
    int has_unwarmed_call_ic = 0, has_proto_wp_cand = 0;
    uint32_t still_uninit_pic = 0;
    const int is_dfg_deferred = ((old_jc->flags & TJIT_FLAG_DFG_DEFERRED) != 0);
    const int allow_deferred_ic = (!is_dfg_deferred || (old_jc->flags & TJIT_FLAG_HAS_LOOP) ||
                                   old_jc->call_ic_cnt >= 4u || b->byte_code_len <= 400u);
    const uint32_t proto_caller_cap =
        ((old_jc->flags & TJIT_FLAG_HAS_LOOP) || old_jc->call_ic_cnt >= 4u) ? 2560u : 320u;
    if (allow_deferred_ic && old_jc->call_ic_cnt > 0 && jrt->call_ic_pool) {
        const TJitCallICSite *pool = (const TJitCallICSite *)jrt->call_ic_pool;
        const uint8_t *bc = b->byte_code_buf;
        for (uint32_t ci = 0; ci < old_jc->call_ic_cnt; ci++) {
            const TJitCallICSite *cs = &pool[old_jc->call_ic_base + ci];
            if (!cs->megamorphic && cs->count == 0u) {
                int proto_warm = 0;
#ifdef QJS_PROPERTY_IC
                int cop0 = bc[cs->pc_off];
                if ((cop0 == OP_call_method || cop0 == OP_tail_call_method) &&
                    (uint32_t)b->byte_code_len <= proto_caller_cap &&
                    js_property_ic_is_ptr(b->property_ic)) {
                    const JSPropertyIC *mpic = b->property_ic;
                    uint32_t last_gf2 = UINT32_MAX;
                    for (uint32_t qp = 0; qp < cs->pc_off;) {
                        int qop = bc[qp], qsz = tc_opcode_size(qop);
                        if (qsz <= 0)
                            break;
                        if (qop == OP_get_field2)
                            last_gf2 = qp;
                        else if ((qop >= OP_call0 && qop <= OP_call3) || qop == OP_call ||
                                 qop == OP_call_method || qop == OP_call_constructor ||
                                 tc_branch_target(bc, qp, qop) >= 0)
                            last_gf2 = UINT32_MAX;
                        qp += (uint32_t)qsz;
                    }
                    if (last_gf2 < cs->pc_off && (last_gf2 >> 2) < mpic->map_count) {
                        const JSPropertyICSite *ms = mpic->map[last_gf2 >> 2];
                        if (tjit_ic_is_site_ptr(ms) && (ms->count > 0u || ms->megamorphic)) {
                            proto_warm = 1;
                            if (!any_gain && !ms->megamorphic && ms->count >= 1u &&
                                ms->count <= 4u && (ms->count == 1u || ms->secondary != NULL)) {
                                uint32_t m_argc = get_u16(bc + cs->pc_off + 1);
                                uint32_t m_max = (ms->count == 1u) ? 140u : 84u;
                                int m_all_ok = 1;
                                for (uint32_t mw = 0; mw < ms->count && m_all_ok; mw++) {
                                    const JSPropertyICWay *wy =
                                        (mw == 0) ? &ms->primary : &ms->secondary[mw - 1u];
                                    JSValue mv = ((wy->kind == JS_IC_PROTO ||
                                                   wy->kind == JS_IC_PROTO_WEAK) &&
                                                  wy->holder)
                                                     ? wy->holder->prop[wy->slot].u.value
                                                     : JS_UNDEFINED;
                                    uint8_t dth = 0;
                                    JSFunctionBytecode *mcb =
                                        (JS_VALUE_GET_TAG(mv) == JS_TAG_OBJECT &&
                                         JS_VALUE_GET_OBJ(mv)->class_id ==
                                             JS_CLASS_BYTECODE_FUNCTION)
                                            ? JS_VALUE_GET_OBJ(mv)->u.func.function_bytecode
                                            : NULL;
                                    if (!mcb ||
                                        (!tc_is_general_inlineable_callee_ex(
                                             b->realm, b, mcb, 1, m_argc, 0, m_max, &dth) &&
                                         !(ms->count == 1u && cop0 == OP_call_method &&
                                           tc_scan_sro_callee_quick(b->realm, b, mcb, 1, 140u))))
                                        m_all_ok = 0;
                                }
                                if (m_all_ok) {
                                    any_gain = 1;
                                } else if (cop0 == OP_call_method && m_argc <= 6u &&
                                           (uint32_t)b->byte_code_len <= proto_caller_cap &&
                                           (ms->primary.kind == JS_IC_PROTO ||
                                            ms->primary.kind == JS_IC_PROTO_WEAK) &&
                                           ms->primary.epoch != 0) {
                                    if (old_jc->t2_retries >=
                                        ((old_jc->flags & TJIT_FLAG_DFG_DEFERRED) ? 2u : 1u))
                                        any_gain = 1;
                                    else
                                        has_proto_wp_cand = 1;
                                }
                            }
                        }
                    }
                }
#endif
                if (!proto_warm)
                    has_unwarmed_call_ic = 1;
            }
            if (!any_gain && !cs->megamorphic && cs->count >= 1u && cs->count <= 4u &&
                cs->epoch == jrt->bc_free_epoch) {
                int cop = bc[cs->pc_off];
                int is_m = (cop == OP_call_method);
                int is_tail = (cop == OP_tail_call || cop == OP_tail_call_method);
                if (cop == OP_tail_call_method)
                    is_m = 1;
                uint32_t argc = (cop == OP_call || is_m || is_tail) ? get_u16(bc + cs->pc_off + 1)
                                                                    : (uint32_t)(cop - OP_call0);
                uint32_t max_len =
                    (cs->count == 1u)
                        ? (((old_jc->flags & TJIT_FLAG_HAS_LOOP) && b->closure_var_count > 0)
                               ? 180u
                               : 140u)
                        : 84u;
                int all_ok = 1;
                uint32_t best_w = 0, best_hits = 0, tot_hits = 0;
                for (uint32_t w = 0; w < cs->count; w++) {
                    tot_hits += cs->hits[w];
                    if (cs->hits[w] >= best_hits) {
                        best_hits = cs->hits[w];
                        best_w = w;
                    }
                    uint8_t dummy_th = 0;
                    JSFunctionBytecode *wcb = tjit_cic_target_bc(cs->targets[w]);
                    if (!is_m && wcb == b && argc == (uint32_t)b->arg_count && b->arg_count <= 4) {
                        any_gain = 1;
                    }
                    if (!wcb || (!tc_is_general_inlineable_callee_ex(b->realm, b, wcb, is_m, argc,
                                                                     0, max_len, &dummy_th) &&
                                 !(cs->count == 1u && !is_tail &&
                                   tc_scan_sro_callee_quick(b->realm, b, wcb, is_m, max_len)))) {
                        all_ok = 0;
                    }
                }
                if (!all_ok &&
                    (b->byte_code_len <= 96u || ((old_jc->flags & TJIT_FLAG_HAS_LOOP) &&
                                                 (uint32_t)b->byte_code_len <= 16384u)) &&
                    best_hits >= 16u && best_hits * 2u >= tot_hits) {
                    uint8_t dummy_th = 0;
                    uint32_t pmax = (cs->count == 2u) ? 84u : (cs->count == 3u) ? 64u : 48u;
                    JSFunctionBytecode *bcb = tjit_cic_target_bc(cs->targets[best_w]);
                    if (bcb && tc_is_general_inlineable_callee_ex(b->realm, b, bcb, is_m, argc, 0,
                                                                  pmax, &dummy_th))
                        all_ok = 1;
                }
                if (all_ok) {
                    any_gain = 1;
                } else if (!is_tail && argc <= 8u &&
                           ((old_jc->flags & TJIT_FLAG_HAS_LOOP)
                                ? ((uint32_t)b->byte_code_len <= 16384u)
                                : ((uint32_t)b->byte_code_len <= 2048u))) {
                    int has_lc = 0, has_cf_lc = 0;
                    for (uint32_t w = 0; w < cs->count; w++) {
                        if (tjit_cic_target_is_cfunc(cs->targets[w])) {
                            if (tjit_lookup_dcs_cfunc_slot(
                                    jrt, tjit_cic_target_cfunc(cs->targets[w])) != NULL) {
                                has_lc = 1;
                                has_cf_lc = 1;
                                break;
                            }
                            continue;
                        }
                        JSFunctionBytecode *tcb = tjit_cic_target_bc(cs->targets[w]);
                        if (tcb && tcb->realm == b->realm &&
                            tjit_code_lc_lane_idx(tcb, (const TJitCode *)tcb->tjit_code) >= 0) {
                            has_lc = 1;
                            break;
                        }
                    }
                    if (has_lc) {
                        uint32_t need_lc_hits =
                            (old_jc->flags & TJIT_FLAG_HAS_LOOP)
                                ? ((has_cf_lc && old_jc->t2_retries >= 1u) ? 24u : 48u)
                                : (((uint32_t)b->byte_code_len <= 320u) ? 32u : 96u);
                        if (tot_hits >= need_lc_hits)
                            any_gain = 1;
                        else if (tot_hits >= ((old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 4u : 16u))
                            has_proto_wp_cand = 1;
                    }
                }
#ifdef QJS_PROPERTY_IC
                if (!any_gain && cop == OP_call_method && argc <= 6u &&
                    (uint32_t)b->byte_code_len <= proto_caller_cap &&
                    js_property_ic_is_ptr(b->property_ic)) {
                    const JSPropertyIC *mpic = b->property_ic;
                    uint32_t lgf2 = UINT32_MAX;
                    for (uint32_t qp = 0; qp < cs->pc_off;) {
                        int qop = bc[qp], qsz = tc_opcode_size(qop);
                        if (qsz <= 0)
                            break;
                        if (qop == OP_get_field2)
                            lgf2 = qp;
                        else if ((qop >= OP_call0 && qop <= OP_call3) || qop == OP_call ||
                                 qop == OP_call_method || qop == OP_call_constructor ||
                                 tc_branch_target(bc, qp, qop) >= 0)
                            lgf2 = UINT32_MAX;
                        qp += (uint32_t)qsz;
                    }
                    const JSPropertyICSite *ms =
                        (lgf2 >= 1u && lgf2 < cs->pc_off && (lgf2 >> 2) < mpic->map_count)
                            ? mpic->map[lgf2 >> 2]
                            : NULL;
                    if (tjit_ic_is_site_ptr(ms) && !ms->megamorphic && ms->count >= 1u &&
                        ms->count <= 4u &&
                        (((ms->primary.kind == JS_IC_PROTO ||
                           ms->primary.kind == JS_IC_PROTO_WEAK) &&
                          ms->primary.epoch != 0) ||
                         (ms->primary.kind == JS_IC_OWN && ms->primary.shape != NULL &&
                          !cs->non_bc_seen))) {
                        uint32_t need_wp_hits =
                            (old_jc->flags & TJIT_FLAG_HAS_LOOP)
                                ? 64u
                                : ((old_jc->call_ic_cnt >= 8u)
                                       ? 16u
                                       : (((old_jc->flags & TJIT_FLAG_DFG_T2_CAND) &&
                                           (uint32_t)b->byte_code_len <= 512u)
                                              ? 64u
                                              : 256u));
                        if (tot_hits >= need_wp_hits)
                            any_gain = 1;
                        else
                            has_proto_wp_cand = 1;
                    }
                }
#endif
            }
        }
    }
    if (allow_deferred_ic && !any_gain && tjit_has_inlineable_ctor_ic(jrt, old_jc))
        any_gain = 1;
    (void)still_uninit_pic;
#ifdef QJS_PROPERTY_IC
    if (!any_gain &&
        (old_jc->uninit_pic_cnt > 0 || b->byte_code_len <= 256u ||
         ((old_jc->flags & TJIT_FLAG_HAS_LOOP) && (uint32_t)b->byte_code_len <= 16384u)) &&
        js_property_ic_is_ptr(b->property_ic)) {
        const JSPropertyIC *pic = b->property_ic;
        uint32_t still_uninit = 0, cur_warm = 0, cur_poly = 0;
        for (uint32_t mi = 0; mi < pic->site_count; mi++) {
            const JSPropertyICSite *s = &pic->sites[mi];
            if (s->count > 0 || s->megamorphic) {
                cur_warm++;
                if (!s->megamorphic && s->count >= 2 && s->count <= 15)
                    cur_poly++;
            } else {
                still_uninit++;
            }
        }
        uint32_t newly_warm = (old_jc->uninit_pic_cnt > still_uninit)
                                  ? (uint32_t)(old_jc->uninit_pic_cnt - still_uninit)
                                  : 0u;
        uint32_t need_warm =
            ((old_jc->flags & TJIT_FLAG_HAS_LOOP) || b->byte_code_len <= 16u) ? 1u : 2u;
        uint32_t poly_lim = is_dfg_deferred ? ((old_jc->call_ic_cnt >= 4u) ? 2560u : 256u) : 1024u;
        if (newly_warm >= need_warm ||
            (cur_poly > old_jc->poly_pic_init_cnt && (uint32_t)b->byte_code_len <= poly_lim) ||
            ((old_jc->flags & TJIT_FLAG_HAS_LOOP) && old_jc->uninit_pic_cnt > 0 && cur_warm >= 2u))
            any_gain = 1;
    }
#endif
    if (!any_gain && (old_jc->flags & TJIT_FLAG_DFG_T2_CAND) &&
        (b->byte_code_len <= 640u ||
         ((old_jc->flags & TJIT_FLAG_DFG_LOOP_ARITH) && (uint32_t)b->byte_code_len <= 16384u))) {
        /* Defer short initial base countdowns (6/20 calls) so lukewarm AST visitors never waste Tier-2 budget */
        if (!is_dfg_deferred && old_jc->t2_retries < 1u &&
            (old_jc->call_ic_cnt > 0 || old_jc->ctor_ic_cnt > 0 || old_jc->uninit_pic_cnt > 0)) {
            old_jc->flags |= TJIT_FLAG_DFG_DEFERRED;
            old_jc->t2_retries = 1u;
            old_jc->tier2_countdown = (old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 42u : 56u;
            tjit_sync_code_call_entries(jrt, old_jc);
            return old_jc;
        }
        uint32_t mono_own = 0, mono_proto = 0, poly_any = 0, uninit_any = 0;
#ifdef QJS_PROPERTY_IC
        if (js_property_ic_is_ptr(b->property_ic)) {
            const JSPropertyIC *pic = b->property_ic;
            for (uint32_t mi = 0; mi < pic->site_count; mi++) {
                const JSPropertyICSite *s = &pic->sites[mi];
                if (s->megamorphic || s->count >= 2u)
                    poly_any++;
                else if (s->count == 0u)
                    uninit_any++;
                else if (s->primary.kind == JS_IC_OWN && s->primary.shape)
                    mono_own++;
                else if ((s->primary.kind == JS_IC_PROTO || s->primary.kind == JS_IC_PROTO_WEAK) &&
                         s->primary.epoch != 0)
                    mono_proto++;
            }
        }
#endif
        int mono_shape_win =
            ((((mono_own >= 2u || ((mono_own + mono_proto) >= 1u && b->byte_code_len <= 192u) ||
                ((old_jc->flags & TJIT_FLAG_DFG_T2_CAND) && b->byte_code_len <= 320u &&
                 old_jc->call_ic_cnt == 0u && old_jc->ctor_ic_cnt == 0u)) &&
               poly_any == 0u) ||
              (mono_own >= 4u && poly_any == 1u && b->byte_code_len <= 200u)) &&
             uninit_any == 0u) ||
            ((mono_own + mono_proto) >= 1u && poly_any == 0u && uninit_any <= 2u &&
             b->byte_code_len <= 192u) ||
            (mono_own >= 6u && poly_any == 0u && uninit_any <= 1u && old_jc->call_ic_cnt <= 1u &&
             b->byte_code_len <= 576u);
        int lbbv_poly_win = 0;
#ifdef QJS_PROPERTY_IC
        if (!mono_shape_win && b->byte_code_len <= 320u && poly_any > 0u && uninit_any == 0u)
            lbbv_poly_win = tc_has_lbbv_candidate_quick(b);
#endif
        if (old_jc->flags & TJIT_FLAG_HAS_LOOP) {
            uint32_t max_loop_poly = 2u;
            if (((old_jc->flags & TJIT_FLAG_DFG_LOOP_ARITH) && poly_any <= max_loop_poly) ||
                mono_shape_win || lbbv_poly_win)
                any_gain = 1;
        } else if (mono_shape_win || lbbv_poly_win) {
            any_gain = 1;
        }
    }
    if (!any_gain) {
        /* G8-1: Defer Tier-2 lock when compact dual-mode combinators (<256B) have unwarmed CallIC sites! */
        uint8_t wp_max_ret = ((old_jc->flags & TJIT_FLAG_DFG_DEFERRED) ? 2u : 1u);
        if ((has_proto_wp_cand && old_jc->t2_retries < wp_max_ret) ||
            (old_jc->t2_retries < 1u && has_unwarmed_call_ic &&
             (b->byte_code_len <= 256u || b->func_kind != JS_FUNC_NORMAL ||
              ((old_jc->flags & TJIT_FLAG_HAS_LOOP) && (uint32_t)b->byte_code_len <= 16384u)))) {
            old_jc->t2_retries = has_proto_wp_cand ? wp_max_ret : 1u;
            old_jc->tier2_countdown = has_proto_wp_cand
                                          ? ((old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 64u : 420u)
                                          : ((old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 24u : 16u);
            tjit_sync_code_call_entries(jrt, old_jc);
            return old_jc;
        }
        if (old_jc->call_ic_cnt > 0 && jrt->call_ic_pool) {
            TJitCallICSite *wpool = (TJitCallICSite *)jrt->call_ic_pool;
            for (uint32_t ci = 0; ci < old_jc->call_ic_cnt; ci++) {
                if (wpool[old_jc->call_ic_base + ci].count == 0u &&
                    !(b->byte_code_len <= 96 && b->var_count == 0))
                    wpool[old_jc->call_ic_base + ci].megamorphic = 2;
            }
        }
        old_jc->tier = 2;
        return old_jc;
    }
    old_jc->tier = 2;
    TJitCode *new_jc = tjit_compile_function_tiered(b->realm, b, var_refs, 2, old_jc);
    if (!new_jc)
        return old_jc;
    /* Detach old_jc from active code_list and keep on retired_code_list so active frames never dangle! */
    if (old_jc->coro_inst_shape && !new_jc->coro_inst_shape) {
        new_jc->coro_inst_shape = old_jc->coro_inst_shape;
        new_jc->coro_fn_shape = old_jc->coro_fn_shape;
        new_jc->coro_inst_proto = old_jc->coro_inst_proto;
        old_jc->coro_inst_shape = NULL;
        old_jc->coro_fn_shape = NULL;
        old_jc->coro_inst_proto = NULL;
    }
    if (old_jc->prev_code || old_jc->next_code || jrt->code_list == old_jc) {
        if (old_jc->prev_code)
            old_jc->prev_code->next_code = old_jc->next_code;
        else
            jrt->code_list = old_jc->next_code;
        if (old_jc->next_code)
            old_jc->next_code->prev_code = old_jc->prev_code;
        old_jc->prev_code = old_jc->next_code = NULL;
    }
    if (old_jc->coro_inst_shape) {
        new_jc->coro_fn_shape = old_jc->coro_fn_shape;
        new_jc->coro_inst_proto = old_jc->coro_inst_proto;
        new_jc->coro_inst_shape = old_jc->coro_inst_shape;
        new_jc->coro_proto_slot = old_jc->coro_proto_slot;
        old_jc->coro_inst_shape = NULL;
        old_jc->coro_fn_shape = NULL;
        old_jc->coro_inst_proto = NULL;
    }
    old_jc->next_retired = jrt->retired_code_list;
    jrt->retired_code_list = old_jc;
    tjit_bind_code(b, new_jc);
    return new_jc;
}

static __maybe_unused void tjit_spec_deopt_continue(TJitState *st, uint32_t resume_pc)
{
    tjit_materialize_thin_self_chain(st);
    JSContext *ctx = st->ctx;
    if (st->stack_buf && st->sp > st->stack_buf) {
        for (JSValue *svp = st->stack_buf; svp < st->sp; svp++) {
            if (unlikely(JS_VALUE_GET_TAG(*svp) == TJIT_TAG_BORROWED_SELF))
                *svp = JS_DupValue(ctx, st->func_obj);
        }
    }
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSFunctionBytecode *b = st->b;
    TJitCode *cur_jc = b->tjit_code;
    TJitCode *ns_jc = (cur_jc && (cur_jc->flags & TJIT_FLAG_NO_SPEC) && cur_jc->osr_entry_off > 0 &&
                       cur_jc->resume_tab)
                          ? cur_jc
                          : NULL;
    if (!ns_jc) {
        size_t saved_max = jrt->max_bytes;
        if (jrt->total_bytes + (size_t)TJIT_CHUNK_SIZE * 2u > jrt->max_bytes)
            jrt->max_bytes = jrt->total_bytes + (size_t)TJIT_CHUNK_SIZE * 2u;
        ns_jc = tjit_compile_function_tiered(b->realm, b, st->var_refs, 3, cur_jc);
        jrt->max_bytes = saved_max;
        if (!ns_jc) {
            if (cur_jc) {
                cur_jc->disabled = 1;
                tjit_unbind_code_frame_kind(b, cur_jc);
                tjit_sync_code_call_entries(jrt, cur_jc);
            }
            if (jrt->top_bailout_st == (void *)st) {
                st->pc = b->byte_code_buf + resume_pc;
                st->exit_kind = TJIT_EXIT_BAILOUT;
                return;
            }
            JS_ThrowOutOfMemory(ctx);
            st->exit_kind = TJIT_EXIT_EXCEPTION;
            return;
        }
        if (cur_jc && cur_jc != ns_jc) {
            if (cur_jc->prev_code || cur_jc->next_code || jrt->code_list == cur_jc) {
                if (cur_jc->prev_code)
                    cur_jc->prev_code->next_code = cur_jc->next_code;
                else
                    jrt->code_list = cur_jc->next_code;
                if (cur_jc->next_code)
                    cur_jc->next_code->prev_code = cur_jc->prev_code;
                cur_jc->prev_code = cur_jc->next_code = NULL;
            }
            if (cur_jc->coro_inst_shape && !ns_jc->coro_inst_shape) {
                ns_jc->coro_fn_shape = cur_jc->coro_fn_shape;
                ns_jc->coro_inst_proto = cur_jc->coro_inst_proto;
                ns_jc->coro_inst_shape = cur_jc->coro_inst_shape;
                ns_jc->coro_proto_slot = cur_jc->coro_proto_slot;
                cur_jc->coro_inst_shape = NULL;
                cur_jc->coro_fn_shape = NULL;
                cur_jc->coro_inst_proto = NULL;
            }
            cur_jc->next_retired = jrt->retired_code_list;
            jrt->retired_code_list = cur_jc;
        }
        tjit_bind_code(b, ns_jc);
    }
    const TJitResumeEntry *rtab = (const TJitResumeEntry *)ns_jc->resume_tab;
    uint32_t lo = 0, hi = ns_jc->resume_cnt;
    uint8_t *target_rip = NULL;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        if (rtab[mid].pc_off == resume_pc) {
            target_rip = ns_jc->entry + rtab[mid].code_off;
            break;
        }
        if (rtab[mid].pc_off < resume_pc)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (unlikely(!target_rip || !ns_jc->osr_entry_off)) {
        JS_ThrowInternalError(ctx, "tjit spec deopt pc %u missing", resume_pc);
        st->exit_kind = TJIT_EXIT_EXCEPTION;
        return;
    }
    st->pc = target_rip;
    tjit_invoke_entry(ns_jc->entry + ns_jc->osr_entry_off, st);
}

static __maybe_unused TJitCode *tjit_asm_tier2_upgrade(JSObject *fn_obj)
{
    JSFunctionBytecode *cb = fn_obj->u.func.function_bytecode;
    return tjit_upgrade_to_tier2(cb->realm, cb, fn_obj->u.func.var_refs);
}

/* N2: Shared Zero-Frame Pure-ASM RC==1 Leaf Plain-Object Pool Recycler Stub.
 * Inputs: RAX = JSObject *p, RDI = JSContext *ctx.
 * Preserves: RDI, RSI, RDX, RBX, RBP, R12, R13, R14, R15, XMM0..XMM15 (0 stack pushes!).
 * Returns: EAX = 1 if unlinked, decref'd & recycled into jrt->obj_pool[bkt]; EAX = 0 (0 side effects) on miss. */
/* V2: Shared Zero-Frame Pure-ASM RC==1 Non-Atom JSString (NORMAL & SLICE) Arena Recycler Stub.
 * Inputs: RAX = JSString *sv, RDI = JSContext *ctx.
 * Preserves: RDI, RSI, RDX, RBX, RBP, R12, R13, R14, R15, XMM0..XMM15 (0 stack pushes!).
 * Returns: EAX = 1 if freed directly into JSArena (and parent RC-- for SLICE); EAX = 0 (0 side effects) on miss. */
static __maybe_unused uint8_t *tjit_ensure_recycle_rc1_obj_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->recycle_rc1_obj_stub)
        return jrt->recycle_rc1_obj_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    _Static_assert(offsetof(JSShape, property_ic_refs) == offsetof(JSShape, is_hashed) + 1,
                   "JSShape is_hashed + property_ic_refs packed 32-bit layout");
    _Static_assert(sizeof(JSShapeProperty) == 8, "JSShapeProperty 8B");
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t bail_lbl = tb_new_label(c), ext_prop_lbl = tb_new_label(c),
            chk_pool_lbl = tb_new_label(c);
    int32_t b1_lbl = tb_new_label(c), b2_lbl = tb_new_label(c), b3_lbl = tb_new_label(c);
    int32_t norm_ok_lbl = tb_new_label(c), norm_miss_obj_lbl = tb_new_label(c);
    int32_t have_min_lbl = tb_new_label(c), sh_guard_ok_lbl = tb_new_label(c);
    int32_t prop_lp_lbl = tb_new_label(c), prop_nx_lbl = tb_new_label(c),
            commit_lbl = tb_new_label(c);
    int32_t no_sr2_lbl = tb_new_label(c), sh_rel_dn_lbl = tb_new_label(c);

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t ob_bidx_off = (int32_t)offsetof(JSMallocBlockHeader, u.block_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    int32_t ob_bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                         (int32_t)offsetof(JSMallocBlockHeader, user_data);
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    JSShapeProperty dp_tm;
    memset(&dp_tm, 0, sizeof(dp_tm));
    dp_tm.flags = JS_PROP_TMASK;
    uint32_t prop_tmask_u32 = 0;
    memcpy(&prop_tmask_u32, &dp_tm, 4);

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    int32_t inl_off =
        (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
    int32_t inl_cap_off = inl_off - (int32_t)sizeof(TJitInlinePropHdr) +
                          (int32_t)offsetof(TJitInlinePropHdr, property_capacity);

    int32_t try_arr_lbl = tb_new_label(c), arr_ext_p_lbl = tb_new_label(c),
            arr_p_ok_lbl = tb_new_label(c);
    int32_t arr_min_lbl = tb_new_label(c), arr_sh_ok_lbl = tb_new_label(c),
            arr_lp_lbl = tb_new_label(c);
    int32_t arr_nx_lbl = tb_new_label(c), arr_commit_lbl = tb_new_label(c),
            arr_nosr_lbl = tb_new_label(c);
    int32_t arr_shdn_lbl = tb_new_label(c);
    int32_t norm_miss_arr_lbl = tb_new_label(c), arr_norm_ok_lbl = tb_new_label(c);
    int32_t prop_rc1_lbl = tb_new_label(c), arr_rc1_lbl = tb_new_label(c);
    int32_t self_entry_lbl = tb_new_label(c);

    x_arch_entry(c);
    tb_bind(c, self_entry_lbl);
    int32_t non_plain_lbl = tb_new_label(c), try_zero_obj_lbl = tb_new_label(c);
    int32_t non_plain_hdr_lbl = tb_new_label(c), plain_hdr_ok_lbl = tb_new_label(c);
    /* 1. Shared header, weakref & arena block checks (RDI=ctx, RSI=vals, EDX=rem_n preserved!) */
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_movzx16_rm(c, X_RCX, X_RAX, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_RAX, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);

    /* 2. JSRuntime & embedded constant TJitRuntime state guards (R8 = rt, R9 = jrt) */
    if (jrt->owner_rt)
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_R8, X_RDI, offsetof(JSContext, rt));
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, bail_lbl);
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, in_free), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_test8_mi(c, X_R8, (int32_t)bf->rt_gc_phase_off, bf->rt_gc_phase_mask);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, hybrid_free_active), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, hybrid_gc_report), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
    x_cmp8_mi(c, X_R9, offsetof(TJitRuntime, enabled), 0);
    x_jcc(c, X_CC_E, bail_lbl);

    int32_t try_arr_fast_hdr_lbl = tb_new_label(c);
    /* AA2a + AF2: Fused 32-bit plain JS_CLASS_OBJECT & fast JS_CLASS_ARRAY header guards */
    if (bf->obj_hdr32_ok) {
        x_mov32_rm(c, X_R10, X_RAX, (int32_t)bf->obj_hdr32_off);
        x_mov32_rr(c, X_RCX, X_R10);
        x_and32_ri(c, X_RCX, (int32_t)bf->obj_plain_hdr32_mask);
        x_cmp32_ri(c, X_RCX, (int32_t)bf->obj_plain_hdr32_val);
        x_jcc(c, X_CC_E, plain_hdr_ok_lbl);
        tb_bind(c, non_plain_hdr_lbl);
        if (bf->obj_arr_hdr32_ok) {
            x_mov32_rr(c, X_RCX, X_R10);
            x_and32_ri(c, X_RCX, (int32_t)bf->obj_arr_hdr32_mask);
            x_cmp32_ri(c, X_RCX, (int32_t)bf->obj_arr_hdr32_val);
            x_jcc(c, X_CC_E, try_arr_fast_hdr_lbl);
        }
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_proto_off, bf->obj_proto_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
        x_jmp(c, non_plain_lbl);
        tb_bind(c, plain_hdr_ok_lbl);
    } else {
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_proto_off, bf->obj_proto_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RCX, JS_CLASS_OBJECT);
        x_jcc(c, X_CC_NE, non_plain_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags_other_off, bf->obj_tflags_other_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_exotic_off, bf->obj_exotic_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
    }

    /* 3. Classify p->prop into bucket R11d (0..4) & verify obj_pool_n[bkt] < 2048 (0-prop -> prom_obj_pool!) */
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, try_zero_obj_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
    x_jcc(c, X_CC_E, ext_prop_lbl);
    x_lea(c, X_RCX, X_RAX, inl_off);
    x_cmp64_rr(c, X_R10, X_RCX);
    x_jcc(c, X_CC_NE, ext_prop_lbl);
    int32_t b4_lbl = tb_new_label(c);
    x_mov32_rm(c, X_RCX, X_RAX, inl_cap_off);
    x_cmp32_ri(c, X_RCX, 28);
    x_jcc(c, X_CC_AE, b4_lbl);
    x_cmp32_ri(c, X_RCX, 16);
    x_jcc(c, X_CC_AE, b3_lbl);
    x_cmp32_ri(c, X_RCX, 8);
    x_jcc(c, X_CC_AE, b2_lbl);
    x_cmp32_ri(c, X_RCX, 4);
    x_jcc(c, X_CC_AE, b1_lbl);
    x_cmp32_ri(c, X_RCX, 2);
    x_jcc(c, X_CC_B, bail_lbl);
    x_xor32_rr(c, X_R11, X_R11);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b4_lbl);
    x_mov_ri32(c, X_R11, 4);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b3_lbl);
    x_mov_ri32(c, X_R11, 3);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b2_lbl);
    x_mov_ri32(c, X_R11, 2);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b1_lbl);
    x_mov_ri32(c, X_R11, 1);
    x_jmp(c, chk_pool_lbl);

    tb_bind(c, ext_prop_lbl);
    x_movzx16_rm(c, X_RCX, X_R10, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_movzx8_rm_idx(c, X_R11, X_R9, X_RCX, 0, (int32_t)offsetof(TJitRuntime, prop_bkt_by_size_idx));
    x_cmp32_ri(c, X_R11, 4);
    x_jcc(c, X_CC_A, bail_lbl);

    tb_bind(c, chk_pool_lbl);
    x_mov32_rr(c, X_RCX, X_R11);
    x_shl64_ri(c, X_RCX, 2);
    x_lea(c, X_R10, X_R9, offsetof(TJitRuntime, obj_pool_n));
    x_add64_rr(c, X_R10, X_RCX);
    x_cmp32_mi(c, X_R10, 0, 2048);
    x_jcc(c, X_CC_AE, bail_lbl);

    /* 4. Shape checks: prop_count <= 28, 1024-way ASM-populated norm_sh_cache, sh_rc >= 2 & TJIT_CAN_FAST_REL_SHAPE */
    x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, prop_count));
    x_cmp32_ri(c, X_R10, 28);
    x_jcc(c, X_CC_A, bail_lbl);
    x_test32_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, norm_ok_lbl);
    x_mov_rr(c, X_R10, X_RCX);
    x_shr64_ri(c, X_R10, 5);
    x_and32_ri(c, X_R10, (int32_t)TJIT_NORM_SH_CACHE_MASK);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
    x_mov_rm_idx(c, X_R8, X_R8, X_R10, 3, 0);
    x_cmp64_rr(c, X_R8, X_RCX);
    x_jcc(c, X_CC_NE, norm_miss_obj_lbl);
    tb_bind(c, norm_ok_lbl);

    x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
    x_cmp32_ri(c, X_R9, 2);
    x_jcc(c, X_CC_L, bail_lbl);
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
    x_mov_ri32(c, X_R8, 1);
    x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
    x_jcc(c, X_CC_E, have_min_lbl);
    x_mov32_rr(c, X_R8, X_R10);
    x_shr32_ri(c, X_R8, 8);
    x_add32_ri(c, X_R8, 1);
    tb_bind(c, have_min_lbl);
    x_cmp32_rr(c, X_R9, X_R8);
    x_jcc(c, X_CC_L, bail_lbl);
    x_jcc(c, X_CC_G, sh_guard_ok_lbl);
    x_or32_ri(c, X_R11, 1024);
    x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_NE, sh_guard_ok_lbl);
    x_mov_rm(c, X_R10, X_RDI, offsetof(JSContext, rt));
    x_test32_mi(c, X_R10, offsetof(JSRuntime, property_ic_gc_mode),
                (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
    x_jcc(c, X_CC_NE, sh_guard_ok_lbl);
    x_mov_rm(c, X_R10, X_RCX, offsetof(JSShape, proto));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, sh_guard_ok_lbl);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, bail_lbl);
    tb_bind(c, sh_guard_ok_lbl);

    /* 5. AA2a: Unrolled 1..4 primitive-property tag-OR fast lane + progressive 2-slot loop (R11d = bkt preserved) */
    int32_t prop_one_lbl = tb_new_label(c), prop_loop_entry_lbl = tb_new_label(c);
    int32_t pf1_lbl = tb_new_label(c), pf2_lbl = tb_new_label(c), pf3_lbl = tb_new_label(c);
    x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, prop_count));
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, commit_lbl);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_cmp32_ri(c, X_R8, 4);
    x_jcc(c, X_CC_A, prop_loop_entry_lbl);
    x_cmp32_ri(c, X_R8, 2);
    x_jcc(c, X_CC_E, pf2_lbl);
    x_jcc(c, X_CC_B, pf1_lbl);
    x_cmp32_ri(c, X_R8, 3);
    x_jcc(c, X_CC_E, pf3_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_or32_rm(c, X_R9, X_R10, 40);
    x_or32_rm(c, X_R9, X_R10, 56);
    x_jcc(c, X_CC_NS, commit_lbl);
    x_jmp(c, prop_loop_entry_lbl);
    tb_bind(c, pf3_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_or32_rm(c, X_R9, X_R10, 40);
    x_jcc(c, X_CC_NS, commit_lbl);
    x_jmp(c, prop_loop_entry_lbl);
    tb_bind(c, pf2_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_jcc(c, X_CC_NS, commit_lbl);
    x_jmp(c, prop_loop_entry_lbl);
    tb_bind(c, pf1_lbl);
    x_cmp32_mi(c, X_R10, 8, 0);
    x_jcc(c, X_CC_GE, commit_lbl);
    tb_bind(c, prop_loop_entry_lbl);
    x_xor32_rr(c, X_RCX, X_RCX);
    tb_bind(c, prop_lp_lbl);
    x_lea(c, X_R9, X_RCX, 2);
    x_cmp32_rr(c, X_R9, X_R8);
    x_jcc(c, X_CC_A, prop_one_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_jcc(c, X_CC_S, prop_one_lbl);
    x_add64_ri(c, X_R10, 32);
    x_add32_ri(c, X_RCX, 2);
    x_cmp32_rr(c, X_RCX, X_R8);
    x_jcc(c, X_CC_B, prop_lp_lbl);
    x_jmp(c, commit_lbl);
    tb_bind(c, prop_one_lbl);
    x_cmp32_mi(c, X_R10, 8, 0);
    x_jcc(c, X_CC_GE, prop_nx_lbl);
    x_mov_rm(c, X_R9, X_R10, 0);
    x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, prop_rc1_lbl);
    x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_R10, 0, 0);
    x_mov_mi32(c, X_R10, 8, JS_TAG_UNDEFINED);
    tb_bind(c, prop_nx_lbl);
    x_add64_ri(c, X_R10, 16);
    x_add32_ri(c, X_RCX, 1);
    x_cmp32_rr(c, X_RCX, X_R8);
    x_jcc(c, X_CC_B, prop_lp_lbl);

    /* 6. Commit: fast non-recursive sh_rc > min_rc path skips 25-insn reload; bit 10 triggers Y1b recheck */
    {
        int32_t commit_slow_lbl = tb_new_label(c), obj_unlink_lbl = tb_new_label(c);
        tb_bind(c, commit_lbl);
        x_test32_ri(c, X_R11, 1024);
        x_jcc(c, X_CC_NE, commit_slow_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_jmp(c, obj_unlink_lbl);

        tb_bind(c, commit_slow_lbl);
        x_and32_ri(c, X_R11, 7);
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
        x_mov32_rr(c, X_R10, X_R11);
        x_shl64_ri(c, X_R10, 2);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
        x_add64_rr(c, X_R8, X_R10);
        x_cmp32_mi(c, X_R8, 0, 2048);
        x_jcc(c, X_CC_AE, bail_lbl);

        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
        x_cmp32_ri(c, X_R9, 2);
        x_jcc(c, X_CC_L, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
        x_xor32_rr(c, X_R8, X_R8);
        x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, no_sr2_lbl);
        x_mov32_rr(c, X_R8, X_R10);
        x_shr32_ri(c, X_R8, 8);
        tb_bind(c, no_sr2_lbl);
        x_sub32_ri(c, X_R9, 1);
        x_cmp32_rr(c, X_R9, X_R8);
        x_jcc(c, X_CC_L, bail_lbl);
        x_jcc(c, X_CC_G, sh_rel_dn_lbl);
        x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
        x_jcc(c, X_CC_NE, sh_rel_dn_lbl);
        x_mov_rm(c, X_R8, X_RDI, offsetof(JSContext, rt));
        x_test32_mi(c, X_R8, offsetof(JSRuntime, property_ic_gc_mode),
                    (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
        x_jcc(c, X_CC_NE, sh_rel_dn_lbl);
        x_mov_rm(c, X_R8, X_RCX, offsetof(JSShape, proto));
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, sh_rel_dn_lbl);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_or8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        tb_bind(c, sh_rel_dn_lbl);
        x_mov32_mr(c, X_RCX, TJIT_RC_OFF, X_R9);
        tb_bind(c, obj_unlink_lbl);
    }

    x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
    x_mov_rm(c, X_R8, X_RAX, offsetof(struct list_head, prev));
    x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R8);
    x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_R10);

    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
    x_mov8_mi(c, X_RAX, (int32_t)bf->obj_ext_off, bf->obj_ext_mask);
    x_and8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);

    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
    x_mov32_rr(c, X_R10, X_R11);
    x_shl64_ri(c, X_R10, 2);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
    x_add64_rr(c, X_R8, X_R10);
    x_mov32_rm(c, X_RCX, X_R8, 0);
    x_lea(c, X_R10, X_RCX, 1);
    x_mov32_mr(c, X_R8, 0, X_R10);
    x_shl64_ri(c, X_R11, 14);
    x_shl64_ri(c, X_RCX, 3);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool));
    x_add64_rr(c, X_R8, X_R11);
    x_add64_rr(c, X_R8, X_RCX);
    x_mov_mr(c, X_R8, 0, X_RAX);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    /* Out-of-line pure-ASM norm_sh_cache miss verifier & populator for JS_CLASS_OBJECT (R9=jrt, RCX=fsh, R10=nslot, R11=bkt) */
    tb_bind(c, norm_miss_obj_lbl);
    {
        int32_t nm_lp = tb_new_label(c), nm_fail = tb_new_label(c);
        x_push(c, X_R11);
        x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, nm_fail);
        x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, prop_hash_mask));
        x_add32_ri(c, X_R8, 1);
        x_shl64_ri(c, X_R8, 2);
        x_add64_rr(c, X_R8, X_RCX);
        x_mov32_rm(c, X_R11, X_RCX, offsetof(JSShape, prop_count));
        tb_bind(c, nm_lp);
        x_test32_mi(c, X_R8, (int32_t)offsetof(JSShape, hash_table), (int32_t)prop_tmask_u32);
        x_jcc(c, X_CC_NE, nm_fail);
        x_add64_ri(c, X_R8, (int32_t)sizeof(JSShapeProperty));
        x_sub32_ri(c, X_R11, 1);
        x_jcc(c, X_CC_NE, nm_lp);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
        x_shl64_ri(c, X_R10, 3);
        x_add64_rr(c, X_R8, X_R10);
        x_mov_mr(c, X_R8, 0, X_RCX);
        x_pop(c, X_R11);
        x_jmp(c, norm_ok_lbl);
        tb_bind(c, nm_fail);
        x_pop(c, X_R11);
        x_jmp(c, bail_lbl);
    }

    /* 7. Fast JS_CLASS_ARRAY -> jrt->arr_pool (prop_count==1) & jrt->re_res_pool (prop_count==3) ASM recycling */
    tb_bind(c, try_arr_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_fast_arr_off, bf->obj_fast_arr_mask);
    x_jcc(c, X_CC_E, bail_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_ext_off, bf->obj_ext_mask);
    x_jcc(c, X_CC_E, bail_lbl);
    tb_bind(c, try_arr_fast_hdr_lbl);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, bail_lbl);
    x_cmp32_mi(c, X_R10, 8, 0);
    x_jcc(c, X_CC_L, bail_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
    x_jcc(c, X_CC_E, arr_ext_p_lbl);
    x_lea(c, X_RCX, X_RAX, inl_off);
    x_cmp64_rr(c, X_R10, X_RCX);
    x_jcc(c, X_CC_NE, arr_ext_p_lbl);
    x_mov32_rm(c, X_R8, X_RAX, inl_cap_off);
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, bail_lbl);
    x_jmp(c, arr_p_ok_lbl);

    tb_bind(c, arr_ext_p_lbl);
    x_movzx16_rm(c, X_RCX, X_R10, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_movzx8_rm_idx(c, X_R8, X_R9, X_RCX, 0,
                    (int32_t)offsetof(TJitRuntime, prop_slots_by_size_idx));
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, bail_lbl);

    int32_t arr_empty_vals_lbl = tb_new_label(c);
    /* R8d = prop_cap_slots; now resolve R11d = val_cap_slots */
    tb_bind(c, arr_p_ok_lbl);
    x_cmp32_mi(c, X_RAX, offsetof(JSObject, u.array.count), 31);
    x_jcc(c, X_CC_A, bail_lbl);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, u.array.u.values));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, arr_empty_vals_lbl);
    x_movzx16_rm(c, X_RCX, X_R10, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_movzx8_rm_idx(c, X_R11, X_R9, X_RCX, 0,
                    (int32_t)offsetof(TJitRuntime, val_slots_by_size_idx));

    x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, prop_count));
    x_cmp32_ri(c, X_R10, 1);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp32_mi(c, X_R9, offsetof(TJitRuntime, arr_pool_n), (int32_t)TJIT_ARR_POOL_MAX);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_lea(c, X_R10, X_R11, -8);
    x_cmp32_ri(c, X_R10, 23);
    x_jcc(c, X_CC_A, bail_lbl);
    x_mov_rr(c, X_R10, X_RCX);
    x_shr64_ri(c, X_R10, 5);
    x_and32_ri(c, X_R10, (int32_t)TJIT_NORM_SH_CACHE_MASK);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
    x_mov_rm_idx(c, X_R8, X_R8, X_R10, 3, 0);
    x_cmp64_rr(c, X_R8, X_RCX);
    x_jcc(c, X_CC_NE, norm_miss_arr_lbl);
    tb_bind(c, arr_norm_ok_lbl);

    x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
    x_cmp32_ri(c, X_R9, 2);
    x_jcc(c, X_CC_L, bail_lbl);
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
    x_mov_ri32(c, X_R8, 1);
    x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
    x_jcc(c, X_CC_E, arr_min_lbl);
    x_mov32_rr(c, X_R8, X_R10);
    x_shr32_ri(c, X_R8, 8);
    x_add32_ri(c, X_R8, 1);
    tb_bind(c, arr_min_lbl);
    x_cmp32_rr(c, X_R9, X_R8);
    x_jcc(c, X_CC_L, bail_lbl);
    x_jcc(c, X_CC_G, arr_sh_ok_lbl);
    x_or32_ri(c, X_R11, 1024);
    x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_NE, arr_sh_ok_lbl);
    x_mov_rm(c, X_R10, X_RDI, offsetof(JSContext, rt));
    x_test32_mi(c, X_R10, offsetof(JSRuntime, property_ic_gc_mode),
                (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
    x_jcc(c, X_CC_NE, arr_sh_ok_lbl);
    x_mov_rm(c, X_R10, X_RCX, offsetof(JSShape, proto));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, arr_sh_ok_lbl);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, bail_lbl);
    tb_bind(c, arr_sh_ok_lbl);

    {
        int32_t af1_lbl = tb_new_label(c), af2_lbl = tb_new_label(c), af3_lbl = tb_new_label(c);
        int32_t arr_loop_entry = tb_new_label(c), arr_one_lbl = tb_new_label(c);
        x_mov32_rm(c, X_R8, X_RAX, offsetof(JSObject, u.array.count));
        x_test32_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, arr_commit_lbl);
        x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, u.array.u.values));
        x_cmp32_ri(c, X_R8, 4);
        x_jcc(c, X_CC_A, arr_loop_entry);
        x_cmp32_ri(c, X_R8, 2);
        x_jcc(c, X_CC_E, af2_lbl);
        x_jcc(c, X_CC_B, af1_lbl);
        x_cmp32_ri(c, X_R8, 3);
        x_jcc(c, X_CC_E, af3_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_or32_rm(c, X_R9, X_R10, 40);
        x_or32_rm(c, X_R9, X_R10, 56);
        x_jcc(c, X_CC_NS, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);
        tb_bind(c, af3_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_or32_rm(c, X_R9, X_R10, 40);
        x_jcc(c, X_CC_NS, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);
        tb_bind(c, af2_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_jcc(c, X_CC_NS, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);
        tb_bind(c, af1_lbl);
        x_cmp32_mi(c, X_R10, 8, 0);
        x_jcc(c, X_CC_GE, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);

        tb_bind(c, arr_loop_entry);
        x_xor32_rr(c, X_RCX, X_RCX);
        tb_bind(c, arr_lp_lbl);
        x_lea(c, X_R9, X_RCX, 2);
        x_cmp32_rr(c, X_R9, X_R8);
        x_jcc(c, X_CC_A, arr_one_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_jcc(c, X_CC_S, arr_one_lbl);
        x_add64_ri(c, X_R10, 32);
        x_add32_ri(c, X_RCX, 2);
        x_cmp32_rr(c, X_RCX, X_R8);
        x_jcc(c, X_CC_B, arr_lp_lbl);
        x_jmp(c, arr_commit_lbl);

        tb_bind(c, arr_one_lbl);
        x_cmp32_mi(c, X_R10, 8, 0);
        x_jcc(c, X_CC_GE, arr_nx_lbl);
        x_mov_rm(c, X_R9, X_R10, 0);
        x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, arr_rc1_lbl);
        x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_R10, 0, 0);
        x_mov_mi32(c, X_R10, 8, JS_TAG_UNDEFINED);
        tb_bind(c, arr_nx_lbl);
        x_add64_ri(c, X_R10, 16);
        x_add32_ri(c, X_RCX, 1);
        x_cmp32_rr(c, X_RCX, X_R8);
        x_jcc(c, X_CC_B, arr_lp_lbl);
    }

    {
        int32_t arr_commit_slow = tb_new_label(c), arr_unlink_lbl = tb_new_label(c);
        tb_bind(c, arr_commit_lbl);
        x_test32_ri(c, X_R11, 1024);
        x_jcc(c, X_CC_NE, arr_commit_slow);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_jmp(c, arr_unlink_lbl);

        tb_bind(c, arr_commit_slow);
        x_and32_ri(c, X_R11, 255);
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_cmp32_mi(c, X_R9, offsetof(TJitRuntime, arr_pool_n), (int32_t)TJIT_ARR_POOL_MAX);
        x_jcc(c, X_CC_AE, bail_lbl);

        x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
        x_cmp32_ri(c, X_R9, 2);
        x_jcc(c, X_CC_L, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
        x_xor32_rr(c, X_R8, X_R8);
        x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, arr_nosr_lbl);
        x_mov32_rr(c, X_R8, X_R10);
        x_shr32_ri(c, X_R8, 8);
        tb_bind(c, arr_nosr_lbl);
        x_sub32_ri(c, X_R9, 1);
        x_cmp32_rr(c, X_R9, X_R8);
        x_jcc(c, X_CC_L, bail_lbl);
        x_jcc(c, X_CC_G, arr_shdn_lbl);
        x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
        x_jcc(c, X_CC_NE, arr_shdn_lbl);
        x_mov_rm(c, X_R8, X_RDI, offsetof(JSContext, rt));
        x_test32_mi(c, X_R8, offsetof(JSRuntime, property_ic_gc_mode),
                    (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
        x_jcc(c, X_CC_NE, arr_shdn_lbl);
        x_mov_rm(c, X_R8, X_RCX, offsetof(JSShape, proto));
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, arr_shdn_lbl);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_or8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        tb_bind(c, arr_shdn_lbl);
        x_mov32_mr(c, X_RCX, TJIT_RC_OFF, X_R9);
        tb_bind(c, arr_unlink_lbl);
    }

    x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
    x_mov_rm(c, X_R8, X_RAX, offsetof(struct list_head, prev));
    x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R8);
    x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_R10);

    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
    x_mov32_rr(c, X_RCX, X_R11);
    x_and32_ri(c, X_RCX, 255);
    x_mov32_mr(c, X_RAX, offsetof(JSObject, u.array.u1.size), X_RCX);
    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
    x_mov32_rm(c, X_RCX, X_R9, offsetof(TJitRuntime, arr_pool_n));
    x_lea(c, X_R10, X_RCX, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_n), X_R10);
    x_shl64_ri(c, X_RCX, 3);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, arr_pool));
    x_add64_rr(c, X_R8, X_RCX);
    x_mov_mr(c, X_R8, 0, X_RAX);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    /* AA2a: Empty JS_NewArray (values == NULL, count == 0, prop_count == 1) -> recycle (p, p->prop) into obj_pool[bkt] */
    tb_bind(c, arr_empty_vals_lbl);
    {
        int32_t ae_min_lbl = tb_new_label(c);
        x_cmp32_mi(c, X_RAX, offsetof(JSObject, u.array.count), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
        x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
        x_movzx8_rm_idx(c, X_R11, X_R9, X_RCX, 0,
                        (int32_t)offsetof(TJitRuntime, prop_bkt_by_size_idx));
        x_cmp32_ri(c, X_R11, 4);
        x_jcc(c, X_CC_A, bail_lbl);
        x_mov32_rr(c, X_RCX, X_R11);
        x_shl64_ri(c, X_RCX, 2);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
        x_add64_rr(c, X_R8, X_RCX);
        x_cmp32_mi(c, X_R8, 0, 2048);
        x_jcc(c, X_CC_AE, bail_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 1);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov_rr(c, X_R10, X_RCX);
        x_shr64_ri(c, X_R10, 5);
        x_and32_ri(c, X_R10, (int32_t)TJIT_NORM_SH_CACHE_MASK);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
        x_mov_rm_idx(c, X_R8, X_R8, X_R10, 3, 0);
        x_cmp64_rr(c, X_R8, X_RCX);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, TJIT_RC_OFF);
        x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, is_hashed));
        x_mov_ri32(c, X_R9, 1);
        x_test32_ri(c, X_R8, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, ae_min_lbl);
        x_mov32_rr(c, X_R9, X_R8);
        x_shr32_ri(c, X_R9, 8);
        x_add32_ri(c, X_R9, 1);
        tb_bind(c, ae_min_lbl);
        x_cmp32_rr(c, X_R10, X_R9);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
        x_mov_rm(c, X_R8, X_RAX, offsetof(struct list_head, prev));
        x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R8);
        x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_R10);
        x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
        x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
        x_mov16_mi(c, X_RAX, offsetof(JSObject, class_id), JS_CLASS_OBJECT);
        x_mov8_mi(c, X_RAX, (int32_t)bf->obj_ext_off, bf->obj_ext_mask);
        if (bf->obj_tflags32_off != bf->obj_ext_off)
            x_mov8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, 0);
        x_mov_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
        x_mov32_rr(c, X_R10, X_R11);
        x_shl64_ri(c, X_R10, 2);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
        x_add64_rr(c, X_R8, X_R10);
        x_mov32_rm(c, X_RCX, X_R8, 0);
        x_lea(c, X_R10, X_RCX, 1);
        x_mov32_mr(c, X_R8, 0, X_R10);
        x_shl64_ri(c, X_R11, 14);
        x_shl64_ri(c, X_RCX, 3);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool));
        x_add64_rr(c, X_R8, X_R11);
        x_add64_rr(c, X_R8, X_RCX);
        x_mov_mr(c, X_R8, 0, X_RAX);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
    }

    tb_bind(c, norm_miss_arr_lbl);
    {
        int32_t nma_lp = tb_new_label(c), nma_fail = tb_new_label(c);
        x_push(c, X_R11);
        x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, nma_fail);
        x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, prop_hash_mask));
        x_add32_ri(c, X_R8, 1);
        x_shl64_ri(c, X_R8, 2);
        x_add64_rr(c, X_R8, X_RCX);
        x_mov32_rm(c, X_R11, X_RCX, offsetof(JSShape, prop_count));
        tb_bind(c, nma_lp);
        x_test32_mi(c, X_R8, (int32_t)offsetof(JSShape, hash_table), (int32_t)prop_tmask_u32);
        x_jcc(c, X_CC_NE, nma_fail);
        x_add64_ri(c, X_R8, (int32_t)sizeof(JSShapeProperty));
        x_sub32_ri(c, X_R11, 1);
        x_jcc(c, X_CC_NE, nma_lp);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
        x_shl64_ri(c, X_R10, 3);
        x_add64_rr(c, X_R8, X_R10);
        x_mov_mr(c, X_R8, 0, X_RCX);
        x_pop(c, X_R11);
        x_jmp(c, arr_norm_ok_lbl);
        tb_bind(c, nma_fail);
        x_pop(c, X_R11);
        x_jmp(c, bail_lbl);
    }

    /* Bounded 2-level RC==1 JSObject/Array self-recursion */
    for (int which = 0; which < 2; which++) {
        int32_t entry_lbl = (which == 0) ? prop_rc1_lbl : arr_rc1_lbl;
        int32_t nx_lbl = (which == 0) ? prop_nx_lbl : arr_nx_lbl;
        int32_t obj_pop_bail = tb_new_label(c);
        tb_bind(c, entry_lbl);
        x_cmp32_mi(c, X_R10, 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_push(c, X_RAX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt);
        x_cmp32_mi(c, X_RAX, offsetof(TJitRuntime, rec_obj_depth), 2);
        x_jcc(c, X_CC_AE, obj_pop_bail);
        x_add32_mi(c, X_RAX, offsetof(TJitRuntime, rec_obj_depth), 1);
        x_push(c, X_RCX);
        x_push(c, X_R8);
        x_push(c, X_R10);
        x_push(c, X_R11);
        x_mov_rr(c, X_RAX, X_R9);
        x_call_lbl(c, self_entry_lbl);
        x_mov32_rr(c, X_R9, X_RAX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt);
        x_sub32_mi(c, X_RAX, offsetof(TJitRuntime, rec_obj_depth), 1);
        x_pop(c, X_R11);
        x_or32_ri(c, X_R11, 1024);
        x_pop(c, X_R10);
        x_pop(c, X_R8);
        x_pop(c, X_RCX);
        x_pop(c, X_RAX);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, bail_lbl);
        x_mov_mi32(c, X_R10, 0, 0);
        x_mov_mi32(c, X_R10, 8, JS_TAG_UNDEFINED);
        x_jmp(c, nx_lbl);
        tb_bind(c, obj_pop_bail);
        x_pop(c, X_RAX);
        x_jmp(c, bail_lbl);
    }

    int32_t try_done_iter_lbl = tb_new_label(c);
    tb_bind(c, non_plain_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags_other_off, bf->obj_tflags_other_mask);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_E, try_arr_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_ARRAY_ITERATOR);
    x_jcc(c, X_CC_E, try_done_iter_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_MAP_ITERATOR);
    x_jcc(c, X_CC_E, try_done_iter_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_SET_ITERATOR);
    x_jcc(c, X_CC_NE, bail_lbl);
    tb_bind(c, try_done_iter_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_exotic_off, bf->obj_exotic_mask);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(JSObject, prop), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_jmp(c, try_zero_obj_lbl);

    /* 0-prop JS_CLASS_OBJECT (RC==1, prop==NULL, prop_count==0) -> prom_obj_pool */
    {
        int32_t dt_min_lbl = tb_new_label(c);
        tb_bind(c, try_zero_obj_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp64_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp32_mi(c, X_R9, offsetof(TJitRuntime, prom_obj_pool_n), 1024);
        x_jcc(c, X_CC_AE, bail_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_size), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, TJIT_RC_OFF);
        x_mov32_rm(c, X_R11, X_RCX, offsetof(JSShape, is_hashed));
        x_mov_ri32(c, X_R8, 1);
        x_test32_ri(c, X_R11, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, dt_min_lbl);
        x_mov32_rr(c, X_R8, X_R11);
        x_shr32_ri(c, X_R8, 8);
        x_add32_ri(c, X_R8, 1);
        tb_bind(c, dt_min_lbl);
        x_cmp32_rr(c, X_R10, X_R8);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
        x_mov_rm(c, X_R11, X_RAX, offsetof(struct list_head, prev));
        x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R11);
        x_mov_mr(c, X_R11, offsetof(struct list_head, next), X_R10);
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_RAX, offsetof(JSObject, shape), 0);
        x_mov_mi32(c, X_RAX, (int32_t)offsetof(JSObject, u.object_data), 0);
        x_mov_mi32(c, X_RAX, (int32_t)offsetof(JSObject, u.object_data) + 8, JS_TAG_UNDEFINED);
        x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
        x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
        x_mov32_rm(c, X_RCX, X_R9, offsetof(TJitRuntime, prom_obj_pool_n));
        x_lea(c, X_R10, X_RCX, 1);
        x_mov32_mr(c, X_R9, offsetof(TJitRuntime, prom_obj_pool_n), X_R10);
        x_shl64_ri(c, X_RCX, 3);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, prom_obj_pool));
        x_add64_rr(c, X_R8, X_RCX);
        x_mov_mr(c, X_R8, 0, X_RAX);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
    }

    tb_bind(c, bail_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->recycle_rc1_obj_stub = tjit_arena_publish_stub(jrt, &buf, "recycle_rc1_obj_stub");
    tb_free(&buf);
    return jrt->recycle_rc1_obj_stub;
#else
    return NULL;
#endif
}

/* N3: Shared Zero-Frame C-ABI Batch Slot Free Stub `free_vals_stub(JSContext *ctx, JSValue *vals, uint32_t n)`.
 * Recycles RC==1 leaf JS_CLASS_OBJECTs in pure ASM (and decrefs surviving RC > 1 values inline),
 * tail-jumping to C `tjit_asm_free_vals(ctx, cur_vals, rem_n)` only when a non-leaf / array / closure / RC==1 string is hit. */
static __maybe_unused uint8_t *tjit_ensure_free_vals_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->free_vals_stub)
        return jrt->free_vals_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    uint8_t *rec_st = tjit_ensure_recycle_rc1_obj_stub(jrt);
    if (!rec_st || !tjit_ptr_in_arena_res(jrt, rec_st))
        return NULL;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t lp_lbl = tb_new_label(c), nx_lbl = tb_new_label(c), rc1_lbl = tb_new_label(c);
    int32_t ret_lbl = tb_new_label(c), tail_c_lbl = tb_new_label(c);

    x_arch_entry(c);
    /* SysV C ABI: RDI = ctx, RSI = vals, EDX = n (Entry RSP = 16k - 8) */
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, ret_lbl);

    tb_bind(c, lp_lbl);
    x_mov32_rm(c, X_RCX, X_RSI, 8);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, nx_lbl);
    x_mov_rm(c, X_RAX, X_RSI, 0);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, rc1_lbl);
        x_jcc(c, X_CC_G, do_sub);
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, do_sub);
        x_test8_mi(c, X_RAX, (int32_t)bf_d->obj_tflags1_off, bf_d->obj_tflags1_mask);
        x_jcc(c, X_CC_NE, tail_c_lbl);
        tb_bind(c, do_sub);
    }
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);

    tb_bind(c, nx_lbl);
    x_add64_ri(c, X_RSI, 16);
    x_sub32_ri(c, X_RDX, 1);
    x_jcc(c, X_CC_NE, lp_lbl);

    tb_bind(c, ret_lbl);
    x_ret(c);

    tb_bind(c, rc1_lbl);
    x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, tail_c_lbl);
    x_call_stub(c, jrt, rec_st);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, nx_lbl);

    tb_bind(c, tail_c_lbl);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    x_tailcall_c_reg(c, X_RAX);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->free_vals_stub = tjit_arena_publish_stub(jrt, &buf, "free_vals_stub");
    tb_free(&buf);
    return jrt->free_vals_stub;
#else
    return NULL;
#endif
}

/* G4-1 + N2: Shared Free-Value Slow Stub (inline ASM leaf JS_CLASS_OBJECT & BigInt pool push!).
 * Inputs: RAX = ptr, EDX = tag, RBX = st, R12 = ctx, R13 = sp. Clobbers volatile regs. */
static __maybe_unused uint8_t *tjit_ensure_free_val_stub(TJitRuntime *jrt)
{
    if (jrt->free_val_stub)
        return jrt->free_val_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t c_with_rsi_lbl = tb_new_label(c), non_rc1_c_lbl = tb_new_label(c);
    x_arch_entry(c);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_G, non_rc1_c_lbl);
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    uint8_t *rec_st = tjit_ensure_recycle_rc1_obj_stub(jrt);
    if (rec_st && tjit_ptr_in_arena_res(jrt, rec_st)) {
        int32_t not_obj_lbl = tb_new_label(c);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, not_obj_lbl);
        x_mov_rr(c, X_RSI, X_RAX);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_st);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_with_rsi_lbl);
        x_ret(c);
        tb_bind(c, not_obj_lbl);
    }
#endif
#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE)
    int32_t fr_c_lbl = tb_new_label(c);
    x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_mov32_rm(c, X_RCX, X_RAX, offsetof(JSBigInt, len));
    x_lea(c, X_R8, X_RCX, -1);
    x_cmp32_ri(c, X_R8, 18);
    x_jcc(c, X_CC_AE, fr_c_lbl);
    x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_R10, X_R9, offsetof(JSRuntime, fast_pools));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, fr_c_lbl);
    x_cmp8_mi(c, X_R9, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, fr_c_lbl);
    x_cmp8_mi(c, X_R9, offsetof(JSRuntime, in_free), 0);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_cmp64_mi32(c, X_R9, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_lea(c, X_R11, X_R10, (int32_t)offsetof(QJSFastValuePools, bigint_count));
    x_add64_rr(c, X_R11, X_RCX);
    x_movzx8_rm(c, X_R8, X_R11, 0);
    x_cmp32_ri(c, X_R8, 8);
    x_jcc(c, X_CC_AE, fr_c_lbl);
    x_mov_mi32(c, X_RAX, TJIT_RC_OFF, 0);
    x_lea(c, X_R9, X_R8, 1);
    x_mov8_mr(c, X_R11, 0, X_R9);
    x_shl64_ri(c, X_RCX, 6);
    x_shl64_ri(c, X_R8, 3);
    x_add64_rr(c, X_R10, X_RCX);
    x_add64_rr(c, X_R10, X_R8);
    x_mov_mr(c, X_R10, (int32_t)offsetof(QJSFastValuePools, bigint_pool), X_RAX);
    x_ret(c);
    tb_bind(c, fr_c_lbl);
#endif
    /* Entry RSP is 16k - 8; sub rsp, 8 aligns RSP to 16 bytes for SysV C calls.
     * Pass X_R12 (JSContext *ctx) directly so THIN_SELF frames (st->ctx == NULL)
     * can free rc == 1 values without materializing the thin chain! */
    tb_bind(c, non_rc1_c_lbl);
    x_mov_rr(c, X_RSI, X_RAX);
    tb_bind(c, c_with_rsi_lbl);
    x_sub64_ri(c, X_RSP, 8);
    x_mov32_rr(c, X_RDX, X_RDX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_val_ctx);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->free_val_stub = tjit_arena_publish_stub(jrt, &buf, "free_val_stub");
    tb_free(&buf);
    return jrt->free_val_stub;
}

/* Wave-4b: Shared Zero-Frame RC-Decrement Stub (shrinks 28..36B inline+slow free sites to 5B `call rel32` in large functions!)
 * Inputs: RAX = ptr, EDX = tag, RBX = st, R12 = ctx, R13 = sp.
 * Fast paths (tag >= 0 or rc > 1): clobbers ONLY RFLAGS (ALL GPRs & XMM0..XMM15 preserved!).
 * Slow path (tag < 0 && rc <= 1): tail-jumps to free_val_stub with Entry RSP = 16k - 8! */
static __maybe_unused uint8_t *tjit_ensure_dec_rc_rax_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->dec_rc_rax_stub)
        return jrt->dec_rc_rax_stub;
    uint8_t *fv = tjit_ensure_free_val_stub(jrt);
    if (!fv || !tjit_ptr_in_arena_res(jrt, fv))
        return NULL;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t done = tb_new_label(c), slow = tb_new_label(c), do_sub = tb_new_label(c);
    const TJitBitfieldLayout *bf_dr = tjit_bf_layout();
    x_arch_entry(c);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, done);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
    x_jcc(c, X_CC_L, slow);
    x_jcc(c, X_CC_G, do_sub);
    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, do_sub);
    x_test8_mi(c, X_RAX, (int32_t)bf_dr->obj_tflags1_off, bf_dr->obj_tflags1_mask);
    x_jcc(c, X_CC_NE, slow);
    tb_bind(c, do_sub);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, done);
    x_ret(c);
    tb_bind(c, slow);
    x_jmp_stub(c, jrt, fv);
    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->dec_rc_rax_stub = tjit_arena_publish_stub(jrt, &buf, "dec_rc_rax_stub");
    tb_free(&buf);
    if (!tjit_ptr_in_arena_res(jrt, jrt->dec_rc_rax_stub))
        return NULL;
    return jrt->dec_rc_rax_stub;
}

/* V3-V4: Shared Zero-Frame Pure-ASM Closure Allocation & Precompiled VarRef Capture Stub.
 * Inputs: R12 = JSContext *ctx, RBX = TJitState *st, R13 = JSValue *sp, RDX = const TJitClosSite *site.
 * Entry RSP = 16k - 8 (standard C ABI entry alignment, allowing direct JMP tail-call to C cold helper!).
 * Returns: RAX = JSObject *p (on pooled hit or cold C refill) or NULL (fallback to tjit_slow_fclosure). */
static __maybe_unused uint8_t *tjit_ensure_fclosure_fast_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->fclosure_fast_stub)
        return jrt->fclosure_fast_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    _Static_assert(sizeof(JSGCObjectHeader) == 16 && offsetof(JSObject, shape) == 24,
                   "JSObject packed flags + class_id at +16");
    _Static_assert(offsetof(JSVarRef, is_coro) == offsetof(JSVarRef, is_detached) + 3,
                   "JSVarRef 4-byte packed flags");

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    JSObject d_np, d_hp;
    memset(&d_np, 0, sizeof(d_np));
    d_np.extensible = 1;
    d_np.turbo_obj_flags = TJIT_TURBO_FAST_CLOS;
    d_np.class_id = JS_CLASS_BYTECODE_FUNCTION;
    d_hp = d_np;
    d_hp.is_constructor = 1;
    uint32_t clos_flags_np = 0, clos_flags_hp = 0;
    memcpy(&clos_flags_np, (const uint8_t *)&d_np + 16, 4);
    memcpy(&clos_flags_hp, (const uint8_t *)&d_hp + 16, 4);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    int32_t cold_lbl = tb_new_label(c), sf_ok_lbl = tb_new_label(c);
    int32_t lazy_sf_lbl = tb_new_label(c), sf_have_lbl = tb_new_label(c);
    int32_t hp_lbl = tb_new_label(c), popped_lbl = tb_new_label(c);
    int32_t cap_lp = tb_new_label(c), loc_cap = tb_new_label(c);
    int32_t alloc_vr = tb_new_label(c), store_vr = tb_new_label(c), done_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_movzx8_rm(c, X_RCX, X_R12, offsetof(JSContext, closure_template_mode));
    x_and32_ri(c, X_RCX, 5);
    x_cmp32_ri(c, X_RCX, 5);
    x_jcc(c, X_CC_NE, cold_lbl);

    x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, cold_lbl);
    x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSRuntime, tjit_rt));
    x_test64_rr(c, X_R9, X_R9);
    x_jcc(c, X_CC_E, cold_lbl);

    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, class_proto));
    x_cmp32_mi(c, X_RAX, (int32_t)(JS_CLASS_BYTECODE_FUNCTION * sizeof(JSValue) + 8),
               JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov_rm(c, X_RAX, X_RAX, (int32_t)(JS_CLASS_BYTECODE_FUNCTION * sizeof(JSValue)));

    x_cmp8_mi(c, X_RDX, offsetof(TJitClosSite, need_sf), 0);
    x_jcc(c, X_CC_E, sf_ok_lbl);
    x_mov_rm(c, X_RSI, X_RBX, offsetof(TJitState, sf));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, lazy_sf_lbl);
    x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, cur_gc_obj), 0);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, var_refs), 0);
    x_jcc(c, X_CC_E, cold_lbl);
    tb_bind(c, sf_have_lbl);
    x_movzx8_rm(c, X_R10, X_RDX, offsetof(TJitClosSite, cvc));
    x_cmp32_rm(c, X_R10, X_R9, offsetof(TJitRuntime, vref_pool_n));
    x_jcc(c, X_CC_A, cold_lbl);
    tb_bind(c, sf_ok_lbl);

    x_cmp8_mi(c, X_RDX, offsetof(TJitClosSite, has_proto), 0);
    x_jcc(c, X_CC_NE, hp_lbl);

    /* Non-prototype closure -> jrt->clos_pool */
    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, closure_template_shapes));
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, cold_lbl);
    x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 2);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_RCX, offsetof(JSShape, proto), X_RAX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_tmpl_shape), X_RCX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_tmpl_ctx), X_R12);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov32_rm(c, X_R11, X_R9, offsetof(TJitRuntime, clos_pool_n));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, cold_lbl);
    x_sub32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, clos_pool_n), X_R11);
    x_lea(c, X_R10, X_R9, offsetof(TJitRuntime, clos_pool));
    x_mov_rm_idx(c, X_RAX, X_R10, X_R11, 3, 0);
    x_mov32_mi32(c, X_RAX, 16, (int32_t)clos_flags_np);
    x_jmp(c, popped_lbl);

    /* Prototype closure -> jrt->clos_proto_pool */
    tb_bind(c, hp_lbl);
    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, closure_template_shapes) + 8);
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, cold_lbl);
    x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 3);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_RCX, offsetof(JSShape, proto), X_RAX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_proto_tmpl_shape), X_RCX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_proto_tmpl_ctx), X_R12);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov32_rm(c, X_R11, X_R9, offsetof(TJitRuntime, clos_proto_pool_n));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, cold_lbl);
    x_sub32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, clos_proto_pool_n), X_R11);
    x_lea(c, X_R10, X_R9, offsetof(TJitRuntime, clos_proto_pool));
    x_mov_rm_idx(c, X_RAX, X_R10, X_R11, 3, 0);
    x_mov32_mi32(c, X_RAX, 16, (int32_t)clos_flags_hp);
    x_add32_mi(c, X_R12, TJIT_RC_OFF, 1);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_mov_rr(c, X_R11, X_R12);
    x_or64_ri(c, X_R11, JS_AUTOINIT_ID_PROTOTYPE);
    x_mov_mr(c, X_R10, 32, X_R11);
    x_mov_mi32(c, X_R10, 40, 0);

    tb_bind(c, popped_lbl);
    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
    x_mov_rm(c, X_RCX, X_RDX, offsetof(TJitClosSite, ccb));
    x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_RAX, offsetof(JSObject, u.func.function_bytecode), X_RCX);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, u.func.home_object), 0);
    x_lea(c, X_RDI, X_RAX, (int32_t)sizeof(JSObject));
    x_mov_mr(c, X_RAX, offsetof(JSObject, u.func.var_refs), X_RDI);

    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RCX, X_RDX, offsetof(TJitClosSite, def_argc));
    x_store_u32_payload_consume(c, X_R10, 0, X_RCX);
    x_mov_mi32(c, X_R10, 8, JS_TAG_INT);
    x_mov_rm(c, X_RCX, X_RDX, offsetof(TJitClosSite, nm_s));
    x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R10, 16, X_RCX);
    x_mov_mi32(c, X_R10, 24, JS_TAG_STRING);

    x_lea(c, X_R10, X_R8, offsetof(JSRuntime, gc_obj_list));
    x_mov_rm(c, X_R11, X_R10, offsetof(struct list_head, prev));
    x_mov_mr(c, X_RAX, offsetof(struct list_head, next), X_R10);
    x_mov_mr(c, X_RAX, offsetof(struct list_head, prev), X_R11);
    x_mov_mr(c, X_R11, offsetof(struct list_head, next), X_RAX);
    x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_RAX);

    x_movzx8_rm(c, X_R8, X_RDX, offsetof(TJitClosSite, cvc));
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, done_lbl);
    x_lea(c, X_RDX, X_RDX, (int32_t)offsetof(TJitClosSite, caps));

    tb_bind(c, cap_lp);
    x_movzx8_rm(c, X_RCX, X_RDX, offsetof(TJitClosCapOp, kind));
    x_movzx16_rm(c, X_R10, X_RDX, offsetof(TJitClosCapOp, src_idx));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NE, loc_cap);

    /* OUTER_REF: vr = st->var_refs[src_idx], vr->ref_count++ */
    x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, var_refs));
    x_mov_rm_idx(c, X_R11, X_R11, X_R10, 3, 0);
    x_add32_mi(c, X_R11, TJIT_RC_OFF, 1);
    x_jmp(c, store_vr);

    /* LOCAL (1) or ARG (2): sf->var_refs[vri] */
    tb_bind(c, loc_cap);
    x_mov_rm(c, X_RSI, X_RBX, offsetof(TJitState, sf));
    x_movzx16_rm(c, X_R11, X_RDX, offsetof(TJitClosCapOp, vri));
    x_mov_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, var_refs));
    x_mov_rm_idx(c, X_R11, X_RCX, X_R11, 3, 0);
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, alloc_vr);
    x_add32_mi(c, X_R11, TJIT_RC_OFF, 1);
    x_jmp(c, store_vr);

    tb_bind(c, alloc_vr);
    x_mov32_rm(c, X_R11, X_R9, offsetof(TJitRuntime, vref_pool_n));
    x_sub32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, vref_pool_n), X_R11);
    x_shl64_ri(c, X_R11, 3);
    x_add64_rr(c, X_R11, X_R9);
    x_mov_rm(c, X_R11, X_R11, (int32_t)offsetof(TJitRuntime, vref_pool));
    x_mov32_mi32(c, X_R11, TJIT_RC_OFF, 1);
    x_mov32_mi32(c, X_R11, offsetof(JSVarRef, is_detached), 0);
    x_movzx16_rm(c, X_RCX, X_RDX, offsetof(TJitClosCapOp, vri));
    x_mov16_mr(c, X_R11, offsetof(JSVarRef, var_ref_idx), X_RCX);
    x_mov_mr(c, X_R11, offsetof(JSVarRef, stack_frame), X_RSI);
    {
        int32_t is_a = tb_new_label(c), pv_ok = tb_new_label(c);
        x_shl64_ri(c, X_R10, 4);
        x_cmp8_mi(c, X_RDX, offsetof(TJitClosCapOp, kind), 2);
        x_jcc(c, X_CC_E, is_a);
        x_push(c, X_RCX);
        x_mov_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, var_buf));
        x_add64_rr(c, X_R10, X_RCX);
        x_pop(c, X_RCX);
        x_jmp(c, pv_ok);
        tb_bind(c, is_a);
        x_push(c, X_RCX);
        x_mov_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, arg_buf));
        x_add64_rr(c, X_R10, X_RCX);
        x_pop(c, X_RCX);
        tb_bind(c, pv_ok);
        x_mov_mr(c, X_R11, offsetof(JSVarRef, pvalue), X_R10);
        x_mov_rm(c, X_R10, X_RSI, offsetof(JSStackFrame, var_refs));
        x_shl64_ri(c, X_RCX, 3);
        x_add64_rr(c, X_R10, X_RCX);
        x_mov_mr(c, X_R10, 0, X_R11);
    }

    tb_bind(c, store_vr);
    x_mov_mr(c, X_RDI, 0, X_R11);
    x_add64_ri(c, X_RDI, 8);
    x_add64_ri(c, X_RDX, (int32_t)sizeof(TJitClosCapOp));
    x_sub32_ri(c, X_R8, 1);
    x_jcc(c, X_CC_NE, cap_lp);

    tb_bind(c, done_lbl);
    x_ret(c);

    /* Pure-ASM zero-C JSStackFrame + vrefs[0..7] materialization for TJIT_FLAG_LAZY_VREFS frames
     * Preserves: X_RAX (func_proto), X_RDX (site), X_R8 (rt), X_R9 (jrt), X_RBX (st), X_R12 (ctx), X_R13 (sp). */
    tb_bind(c, lazy_sf_lbl);
    {
        int32_t no_caller_lbl = tb_new_label(c), pc_ok_lbl = tb_new_label(c);
        int32_t ac_ok_lbl = tb_new_label(c), call_c_sf_lbl = tb_new_label(c);
        x_mov_rm(c, X_R10, X_RBX, 184);
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, no_caller_lbl);
        x_test32_ri(c, X_R10, 1);
        x_jcc(c, X_CC_NE, call_c_sf_lbl);
        x_mov_rm(c, X_R11, X_RBX, 192);
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_E, no_caller_lbl);
        x_mov_rm(c, X_RDI, X_R10, offsetof(TJitState, sf));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, call_c_sf_lbl);
        x_mov_mr(c, X_R10, offsetof(TJitState, pc), X_R11);
        x_lea(c, X_R11, X_R11, 1);
        x_mov_mr(c, X_RDI, offsetof(JSStackFrame, cur_pc), X_R11);
        tb_bind(c, no_caller_lbl);

        x_mov_rm(c, X_RCX, X_RBX, offsetof(TJitState, b));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, cold_lbl);
        x_mov_rm(c, X_R10, X_RCX, offsetof(JSFunctionBytecode, tjit_code));
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, cold_lbl);
        x_test32_mi(c, X_R10, offsetof(TJitCode, flags), TJIT_FLAG_LAZY_VREFS);
        x_jcc(c, X_CC_E, cold_lbl);
        x_movzx16_rm(c, X_R10, X_RCX, offsetof(JSFunctionBytecode, var_ref_count));
        x_test32_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, cold_lbl);
        x_cmp32_ri(c, X_R10, 8);
        x_jcc(c, X_CC_A, cold_lbl);

        x_lea(c, X_RSI, X_RBX, -(int32_t)sizeof(JSStackFrame));
        x_lea(c, X_RDI, X_RBX, -(int32_t)(sizeof(JSStackFrame) + 8 * sizeof(JSVarRef *)));
        for (int vi = 0; vi < 8; vi++)
            x_mov_mi32(c, X_RDI, vi * 8, 0);

        x_mov_rm(c, X_R11, X_R8, offsetof(JSRuntime, current_stack_frame));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, prev_frame), X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, func_obj));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, cur_func), X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, func_obj) + 8);
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, cur_func) + 8, X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, arg_buf));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, arg_buf), X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, var_buf));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, var_buf), X_R11);
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, var_refs), X_RDI);

        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, pc));
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_NE, pc_ok_lbl);
        x_mov_rm(c, X_R11, X_RCX, offsetof(JSFunctionBytecode, byte_code_buf));
        tb_bind(c, pc_ok_lbl);
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, cur_pc), X_R11);

        x_mov16_mr(c, X_RSI, offsetof(JSStackFrame, var_ref_count), X_R10);
        x_mov32_rm(c, X_R10, X_RBX, offsetof(TJitState, argc));
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, arg_buf));
        x_cmp64_mr(c, X_RBX, offsetof(TJitState, argv), X_R11);
        x_jcc(c, X_CC_E, ac_ok_lbl);
        x_movzx16_rm(c, X_R11, X_RCX, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_R11, X_R10);
        x_jcc(c, X_CC_LE, ac_ok_lbl);
        x_mov32_rr(c, X_R10, X_R11);
        tb_bind(c, ac_ok_lbl);
        x_mov16_mr(c, X_RSI, offsetof(JSStackFrame, arg_count), X_R10);

        x_test8_mi(c, X_RCX, (int32_t)bf->fb_strict_off, bf->fb_strict_mask);
        x_setcc(c, X_CC_NE, X_R10);
        x_mov8_mr(c, X_RSI, offsetof(JSStackFrame, is_strict_mode), X_R10);
        x_cmp32_mi(c, X_RBX, offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
        x_setcc(c, X_CC_NE, X_R10);
        x_mov8_mr(c, X_RSI, offsetof(JSStackFrame, is_constructor), X_R10);
        x_mov_mi32(c, X_RSI, offsetof(JSStackFrame, cur_sp), 0);
        x_mov_mi32(c, X_RSI, offsetof(JSStackFrame, cur_gc_obj), 0);

        x_mov_mr(c, X_R8, offsetof(JSRuntime, current_stack_frame), X_RSI);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sf), X_RSI);
        x_jmp(c, sf_have_lbl);

        /* AF4: Materialize multi-level lazy caller/HOF chain via tjit_lazy_init_leaf_sf(st) and stay in ASM clos_pool! */
        tb_bind(c, call_c_sf_lbl);
        x_push(c, X_RAX);
        x_push(c, X_RDX);
        x_push(c, X_R8);
        x_push(c, X_R9);
        x_sub64_ri(c, X_RSP, 8);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        x_call_c_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 8);
        x_pop(c, X_R9);
        x_pop(c, X_R8);
        x_pop(c, X_RDX);
        x_pop(c, X_RAX);
        x_mov_rm(c, X_RSI, X_RBX, offsetof(TJitState, sf));
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, cold_lbl);
        x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, cur_gc_obj), 0);
        x_jcc(c, X_CC_NE, cold_lbl);
        x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, var_refs), 0);
        x_jcc(c, X_CC_E, cold_lbl);
        x_jmp(c, sf_have_lbl);
    }

    tb_bind(c, cold_lbl);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_fclosure_site_cold);
    x_tailcall_c_reg(c, X_RAX);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->fclosure_fast_stub = tjit_arena_publish_stub(jrt, &buf, "fclosure_fast_stub");
    tb_free(&buf);
    if (!tjit_ptr_in_arena_res(jrt, jrt->fclosure_fast_stub))
        return NULL;
    return jrt->fclosure_fast_stub;
#else
    return NULL;
#endif
}

/* General Shared Numeric SSE2 Stub for Inlined OP_add(0) / OP_sub(1) / OP_mul(2) / OP_div(3).
 * Operands at [R13 - 32] (lhs) and [R13 - 16] (rhs), each Int32 or Float64.
 * On numeric hit: computes IEEE-754 double result into [R13 - 32], R13 -= 16, returns EAX = 0.
 * On non-numeric tag (String, BigInt, Object, Symbol, etc.): leaves stack intact, returns EAX = 1. */
/* Shared Fast BigInt ALU Stub for OP_add(0) / OP_sub(1) / OP_mul(2) / OP_mod(3):
 * Skips st->pc / st->sp / st->sf->cur_pc / R14 / R15 reloads on BigInt pairs!
 * Returns: EAX = 1 (handled: result at [entry_R13 - 32], R13 -= 16), EAX = 0 (miss), EAX = -1 (OOM). */
static __maybe_unused uint8_t *tjit_ensure_bi_alu_stub(TJitRuntime *jrt, int kind)
{
    if (!jrt || kind < 0 || kind > 3)
        return NULL;
    if (jrt->bi_alu_stub[kind])
        return jrt->bi_alu_stub[kind];
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t do_bi = tb_new_label(c), miss = tb_new_label(c), non_hit = tb_new_label(c);
    x_arch_entry(c);
    x_mov32_rm(c, X_RDX, X_R13, -24);
    x_mov32_rm(c, X_R8, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
    x_jcc(c, X_CC_E, do_bi);
    x_cmp32_ri(c, X_R8, JS_TAG_BIG_INT);
    x_jcc(c, X_CC_E, do_bi);
    x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
    x_jcc(c, X_CC_NE, miss);
    x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
    x_jcc(c, X_CC_NE, miss);

    tb_bind(c, do_bi);
    x_sub64_ri(c, X_RSP, 8);
    void *bi_cfn = (kind == 0)   ? (void *)tjit_bi_stub_add
                   : (kind == 1) ? (void *)tjit_bi_stub_sub
                   : (kind == 2) ? (void *)tjit_bi_stub_mul
                                 : (void *)tjit_bi_stub_mod;
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)bi_cfn);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_LE, non_hit);
    x_sub64_ri(c, X_R13, 16);
    x_ret(c);

    tb_bind(c, miss);
    x_xor32_rr(c, X_RAX, X_RAX);
    tb_bind(c, non_hit);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->bi_alu_stub[kind] = tjit_arena_publish_stub(jrt, &buf, "bi_alu_stub");
    tb_free(&buf);
    return jrt->bi_alu_stub[kind];
}

static __maybe_unused uint8_t *tjit_ensure_num_binop_stub(TJitRuntime *jrt, int kind)
{
    if (!jrt || kind < 0 || kind > 3)
        return NULL;
    if (jrt->num_binop_stubs[kind])
        return jrt->num_binop_stubs[kind];
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t a_f64 = tb_new_label(c), a_ok = tb_new_label(c);
    int32_t b_f64 = tb_new_label(c), b_ok = tb_new_label(c);
    int32_t miss = tb_new_label(c);
    x_arch_entry(c);
    x_mov32_rm(c, X_RDX, X_R13, -24);
    x_mov32_rm(c, X_R8, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_E, a_f64);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss);
    x_mov32_rm(c, X_RAX, X_R13, -32);
    x_cvtsi2sd(c, 1, X_RAX);
    x_jmp(c, a_ok);
    tb_bind(c, a_f64);
    x_mov_rm(c, X_RAX, X_R13, -32);
    x_movq_xr(c, 1, X_RAX);
    tb_bind(c, a_ok);

    x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_E, b_f64);
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_NE, miss);
    x_mov32_rm(c, X_RCX, X_R13, -16);
    x_cvtsi2sd(c, 2, X_RCX);
    x_jmp(c, b_ok);
    tb_bind(c, b_f64);
    x_mov_rm(c, X_RCX, X_R13, -16);
    x_movq_xr(c, 2, X_RCX);
    tb_bind(c, b_ok);

    if (kind == 0)
        x_addsd(c, 1, 2);
    else if (kind == 1)
        x_subsd(c, 1, 2);
    else if (kind == 2)
        x_mulsd(c, 1, 2);
    else
        x_divsd(c, 1, 2);

    {
        /* Canonicalize exact non-(-0.0) int32 doubles back to JS_TAG_INT (100% __JS_NewFloat64 parity!) */
        int32_t st_f64 = tb_new_label(c), st_i32 = tb_new_label(c);
        x_cvttsd2si(c, X_RAX, 1);
        x_cvtsi2sd(c, 2, X_RAX);
        x_ucomisd(c, 1, 2);
        x_jcc(c, X_CC_NE, st_f64);
        x_jcc(c, TJIT_CC_FP_NAN, st_f64);
        x_movq_rx(c, X_RCX, 1);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, st_i32);
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_S, st_f64);
        tb_bind(c, st_i32);
        x_mov32_mr(c, X_R13, -32, X_RAX);
        x_mov_mi32(c, X_R13, -24, JS_TAG_INT);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, st_f64);
        x_movq_rx(c, X_RAX, 1);
        x_mov_mr(c, X_R13, -32, X_RAX);
        x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
    }

    tb_bind(c, miss);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);
    if (tb_link(c) != 0) {
        tb_free(&buf);
        return NULL;
    }
    jrt->num_binop_stubs[kind] = tjit_arena_publish_stub(jrt, &buf, "num_binop_stub");
    tb_free(&buf);
    return jrt->num_binop_stubs[kind];
}

/* G7-1: Shared Pure-ASM ToBoolean Pop Stub (preserves XMM4..XMM15!):
 * Inputs: [R13 - 16] = JSValue. Outputs: EAX = 0 (falsy, popped), 1 (truthy, popped), -1 (slow C fallback, unpopped) */
static __maybe_unused uint8_t *tjit_ensure_to_bool_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->to_bool_stub)
        return jrt->to_bool_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t chk_f64 = tb_new_label(c), chk_str = tb_new_label(c), chk_obj = tb_new_label(c);
    int32_t chk_sbi = tb_new_label(c), ret_false = tb_new_label(c), ret_true = tb_new_label(c),
            miss = tb_new_label(c);
    size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
    uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;

    x_arch_entry(c);
    x_mov32_rm(c, X_RDX, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
    x_jcc(c, X_CC_E, ret_false);
    x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
    x_jcc(c, X_CC_E, ret_false);
    x_mov32_rr(c, X_RCX, X_RDX);
    x_and32_ri(c, X_RCX, ~1);
    x_jcc(c, X_CC_NE, chk_f64);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_sub64_ri(c, X_R13, 16);
    x_test32_rr(c, X_RAX, X_RAX);
    x_setcc(c, X_CC_NE, X_RAX);
    x_movzx8_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, chk_f64);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_NE, chk_obj);
    x_mov_rm(c, X_RAX, X_R13, -16);
    x_sub64_ri(c, X_R13, 16);
    x_movq_xr(c, 1, X_RAX);
    x_pxor(c, 2, 2);
    x_ucomisd(c, 1, 2);
    x_jcc(c, TJIT_CC_FP_NAN, ret_false + 0); /* wait: R13 already popped -> bind pop-free ret_f0 */
    {
        int32_t f_false = tb_new_label(c);
        /* redo cleanly without double-pop: */
        (void)f_false;
    }
    tb_free(&buf);
    tb_init(&buf);
    chk_f64 = tb_new_label(c);
    chk_str = tb_new_label(c);
    chk_obj = tb_new_label(c);
    chk_sbi = tb_new_label(c);
    ret_false = tb_new_label(c);
    ret_true = tb_new_label(c);
    miss = tb_new_label(c);
    {
        int32_t f64_false = tb_new_label(c);
        x_arch_entry(c);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
        x_jcc(c, X_CC_E, ret_false);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
        x_jcc(c, X_CC_E, ret_false);
        x_mov32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, ~1);
        x_jcc(c, X_CC_NE, chk_f64);
        x_mov32_rm(c, X_RAX, X_R13, -16);
        x_sub64_ri(c, X_R13, 16);
        x_test32_rr(c, X_RAX, X_RAX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, chk_f64);
        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_NE, chk_obj);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_sub64_ri(c, X_R13, 16);
        x_movq_xr(c, 1, X_RAX);
        x_pxor(c, 2, 2);
        x_ucomisd(c, 1, 2);
        x_jcc(c, TJIT_CC_FP_NAN, f64_false);
        x_jcc(c, X_CC_E, f64_false);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
        tb_bind(c, f64_false);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, chk_obj);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, chk_str);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
        x_jcc(c, X_CC_NE, miss);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jmp(c, ret_true);

        tb_bind(c, chk_str);
        x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, chk_sbi);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss);
        x_mov32_rm(c, X_RCX, X_RAX, 0);
        x_and32_ri(c, X_RCX, 0x7fffffff);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 16);
        x_test32_rr(c, X_RCX, X_RCX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, chk_sbi);
        x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, miss);
        x_mov32_rm(c, X_RAX, X_R13, -16);
        x_sub64_ri(c, X_R13, 16);
        x_test32_rr(c, X_RAX, X_RAX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, ret_false);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, ret_true);
        x_sub64_ri(c, X_R13, 16);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);

        tb_bind(c, miss);
        x_mov_ri32(c, X_RAX, -1);
        x_ret(c);
    }
    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "to_bool_stub");
    tb_free(&buf);
    jrt->to_bool_stub = rx;
    return rx;
}
