/* QuickJS-Turbo x86-64 TJIT IC Stubs (Part 1: TypedArray, Transitions, StrIdx, Mega) */
static __maybe_unused uint8_t *tjit_ensure_ta_get_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ta_get_stub)
        return (uint8_t *)jrt->ta_get_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_u32 = tb_new_label(c), u32_f64 = tb_new_label(c);
    int32_t try_u8c = tb_new_label(c), load_u8 = tb_new_label(c);
    int32_t try_i8 = tb_new_label(c), try_u16 = tb_new_label(c);
    int32_t try_i16 = tb_new_label(c), try_f32 = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_B, miss_lbl);
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_A, miss_lbl);

    /* Guard !ta->track_rab so resizable ArrayBuffer OOB falls back cleanly */
    x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_RDI, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, u.array.u.ptr));

    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8_ARRAY);
    x_jcc(c, X_CC_NE, try_u32);
    tb_bind(c, load_u8);
    x_add64_rr(c, X_RSI, X_RCX);
    x_movzx8_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_u32);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
    x_jcc(c, X_CC_NE, try_u8c);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RSI, X_RAX);
    x_mov32_rm(c, X_RAX, X_RSI, 0); /* zero-extends uint32 into RAX! */
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_S, u32_f64);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);
    tb_bind(c, u32_f64);
    x_cvtsi2sd64(c, 1, X_RAX);
    x_movq_rx(c, X_RAX, 1);
    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
    x_ret(c);

    tb_bind(c, try_u8c);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_E, load_u8);

    tb_bind(c, try_i8);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT8_ARRAY);
    x_jcc(c, X_CC_NE, try_u16);
    x_add64_rr(c, X_RSI, X_RCX);
    x_movsx8_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_u16);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT16_ARRAY);
    x_jcc(c, X_CC_NE, try_i16);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 1);
    x_add64_rr(c, X_RSI, X_RAX);
    x_movzx16_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_i16);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT16_ARRAY);
    x_jcc(c, X_CC_NE, try_f32);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 1);
    x_add64_rr(c, X_RSI, X_RAX);
    x_movsx16_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_f32);
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RSI, X_RAX);
    x_cvtss2sd_rm(c, 1, X_RSI, 0);
    x_movq_rx(c, X_RAX, 1);
    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, -1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ta_get_stub");
    tb_free(&buf);
    jrt->ta_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_ta_put_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ta_put_stub)
        return (uint8_t *)jrt->ta_put_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_u8c = tb_new_label(c), u8c_pos = tb_new_label(c), u8c_ok = tb_new_label(c);
    int32_t val_f64 = tb_new_label(c), val_ready = tb_new_label(c);
    int32_t try_16 = tb_new_label(c), store_16 = tb_new_label(c);
    int32_t try_u32 = tb_new_label(c), commit_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);

    int32_t try_f32_put = tb_new_label(c), f32_int = tb_new_label(c), f32_store = tb_new_label(c);
    x_arch_entry(c);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_B, miss_lbl);
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_A, miss_lbl);

    /* Guard !ta->track_rab && !ta->buffer->u.array_buffer->immutable */
    x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_RDI, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSTypedArray, buffer));
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSObject, u.array_buffer));
    x_test8_mi(c, X_RDI, (int32_t)offsetof(JSArrayBuffer, immutable), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, u.array.u.ptr));

    /* Float32Array fast path (gl-matrix mat4/vec3/quat): supports FLOAT64 (incl. NaN/+-Inf) and INT32 */
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_NE, try_f32_put);
    x_mov32_rm(c, X_RDX, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_NE, f32_int);
    x_movsd_rm(c, 1, X_R13, -16);
    x_cvtsd2ss(c, 1, 1);
    x_jmp(c, f32_store);
    tb_bind(c, f32_int);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_cvtsi2ss(c, 1, X_RAX);
    tb_bind(c, f32_store);
    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RSI, X_RCX);
    x_movss_mr(c, X_RSI, 0, 1);
    x_jmp(c, commit_lbl);

    tb_bind(c, try_f32_put);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
    x_jcc(c, X_CC_A, miss_lbl);

    /* Special clamp semantics for JS_CLASS_UINT8C_ARRAY (INT32 fast path) */
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_NE, try_u8c);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NS, u8c_pos);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_jmp(c, u8c_ok);
    tb_bind(c, u8c_pos);
    x_cmp32_ri(c, X_RAX, 255);
    x_jcc(c, X_CC_BE, u8c_ok);
    x_mov_ri32(c, X_RAX, 255);
    tb_bind(c, u8c_ok);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov8_mr(c, X_RSI, 0, X_RAX);
    x_jmp(c, commit_lbl);

    /* Non-clamped integer TypedArrays (INT8, UINT8, INT16, UINT16, UINT32): accept INT32 or in-range FLOAT64 */
    tb_bind(c, try_u8c);
    x_mov32_rm(c, X_RDX, X_R13, -8);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, val_f64);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_jmp(c, val_ready);

    tb_bind(c, val_f64);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RAX, X_R13, -16);
    x_movq_xr(c, 1, X_RAX);
    x_cvttsd2si64(c, X_RAX, 1);
    x_mov_rr(c, X_RDI, X_RAX);
    x_neg64(c, X_RDI);
    x_jcc(c, X_CC_O, miss_lbl); /* NaN / Inf / |d| >= 2^63 */

    int32_t store_8 = tb_new_label(c);
    tb_bind(c, val_ready);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8_ARRAY);
    x_jcc(c, X_CC_E, store_8);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT8_ARRAY);
    x_jcc(c, X_CC_NE, try_16);
    tb_bind(c, store_8);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov8_mr(c, X_RSI, 0, X_RAX);
    x_jmp(c, commit_lbl);

    tb_bind(c, try_16);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT16_ARRAY);
    x_jcc(c, X_CC_E, store_16);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT16_ARRAY);
    x_jcc(c, X_CC_NE, try_u32);
    tb_bind(c, store_16);
    x_shl64_ri(c, X_RCX, 1);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov16_mr(c, X_RSI, 0, X_RAX);
    x_jmp(c, commit_lbl);

    tb_bind(c, try_u32);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov32_mr(c, X_RSI, 0, X_RAX);

    tb_bind(c, commit_lbl);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 48);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ta_put_stub");
    tb_free(&buf);
    jrt->ta_put_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_put_this_trans_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->put_this_trans_stub)
        return jrt->put_this_trans_stub;
    uint8_t *mtp_stub = tjit_ensure_mega_this_put_stub(jrt);
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c), trans_ready = tb_new_label(c), cap_ok = tb_new_label(c),
            not_weak = tb_new_label(c);
    int32_t way_matched = tb_new_label(c), sec_loop = tb_new_label(c), do_replace = tb_new_label(c),
            rep_old_ok = tb_new_label(c);
    int32_t go_mega_this = tb_new_label(c);
    x_arch_entry(c);
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_NE, mtp_stub ? go_mega_this : miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
    x_jcc(c, X_CC_E, way_matched);
    x_movzx8_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, count));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov_rm(c, X_R11, X_R11, offsetof(JSPropertyICSite, secondary));
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, miss_lbl);
    tb_bind(c, sec_loop);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, shape), X_R10);
    x_jcc(c, X_CC_E, way_matched);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, sec_loop);
    x_jmp(c, miss_lbl);

    tb_bind(c, way_matched);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, kind));
    x_cmp32_ri(c, X_RCX, JS_IC_REPLACE);
    x_jcc(c, X_CC_E, do_replace);
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, trans_ready);
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION_RESIZE);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_jmp(c, trans_ready);

    tb_bind(c, do_replace);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, rep_old_ok);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, rep_old_ok);
    x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
    x_store_jsval(c, X_R9, 0, X_RSI, X_RDI);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (mtp_stub) {
        tb_bind(c, go_mega_this);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mtp_stub);
        x_jmp_reg(c, X_RAX);
    }

    tb_bind(c, trans_ready);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t ex_off = _bf->obj_ext_off, eo_off = _bf->obj_exotic_off, pr_off = _bf->obj_proto_off;
        uint8_t ex_m = _bf->obj_ext_mask, eo_m = _bf->obj_exotic_mask, pr_m = _bf->obj_proto_mask;
        x_test8_mi(c, X_R8, (int32_t)ex_off, ex_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)eo_off, eo_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)pr_off, pr_m);
        x_jcc(c, X_CC_NE, miss_lbl);
    }
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, transition));
    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICWay, kind), JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, cap_ok);
    x_mov_rm(c, X_RAX, X_R8, offsetof(JSObject, prop));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    {
        int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
        int32_t inl_prop_off =
            (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
        int32_t chk_bsi = tb_new_label(c), chk_cap64 = tb_new_label(c);
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t c64_off = _bf->obj_tcap64_off, tf32_off = _bf->obj_tflags32_off,
               tf64_off = _bf->obj_tflags64_off;
        uint8_t c64_m = _bf->obj_tcap64_mask, tf32_m = _bf->obj_tflags32_mask,
                tf64_m = _bf->obj_tflags64_mask;
        x_test8_mi(c, X_R8, (int32_t)tf32_off, tf32_m);
        x_jcc(c, X_CC_E, chk_bsi);
        x_test8_mi(c, X_R8, (int32_t)tf64_off, tf64_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_lea(c, X_RCX, X_R8, inl_prop_off);
        x_cmp64_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_NE, chk_bsi);
        x_mov32_rm(c, X_RCX, X_RAX, -4);
        x_cmp32_rm(c, X_RCX, X_R9, offsetof(JSShape, prop_size));
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_bsi);
        x_movzx8_rm(c, X_RCX, X_RAX, bsi_off);
        x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
        x_jcc(c, X_CC_AE, chk_cap64);
        x_shl64_ri(c, X_RCX, 1);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
        x_add64_rr(c, X_RAX, X_RCX);
        x_movzx16_rm(c, X_RCX, X_RAX, 0);
        x_sub32_ri(c, X_RCX, (int32_t)sizeof(JSMallocBlockHeader));
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_shl64_ri(c, X_RDX, 4);
        x_cmp64_rr(c, X_RCX, X_RDX);
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_cap64);
        x_test8_mi(c, X_R8, (int32_t)c64_off, c64_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_cmp32_ri(c, X_RDX, 32);
        x_jcc(c, X_CC_A, miss_lbl);
    }
    tb_bind(c, cap_ok);
    x_test8_mi(c, X_R9, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_E, not_weak);
    x_and8_mi(c, X_R9, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSShape, proto));
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, not_weak);
    x_add32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_R9);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
    x_store_jsval(c, X_R9, 0, X_RSI, X_RDI);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);
    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);
    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "put_this_trans_stub");
    tb_free(&buf);
    jrt->put_this_trans_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_put_trans_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->put_trans_stub)
        return jrt->put_trans_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t check_resize = tb_new_label(c);
    int32_t trans_ready = tb_new_label(c);
    int32_t cap_ok = tb_new_label(c);
    int32_t not_weak = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, kind));
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, trans_ready);
    tb_bind(c, check_resize);
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION_RESIZE);
    x_jcc(c, X_CC_NE, miss_lbl);

    tb_bind(c, trans_ready);
    /* Verify rt->property_ic_epoch */
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* Verify extensible && !is_exotic && !is_prototype */
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t ex_off = _bf->obj_ext_off, eo_off = _bf->obj_exotic_off, pr_off = _bf->obj_proto_off;
        uint8_t ex_m = _bf->obj_ext_mask, eo_m = _bf->obj_exotic_mask, pr_m = _bf->obj_proto_mask;
        x_test8_mi(c, X_R8, (int32_t)ex_off, ex_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)eo_off, eo_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)pr_off, pr_m);
        x_jcc(c, X_CC_NE, miss_lbl);
    }

    /* Verify old shape rc > 1 and load new shape R9 = way->transition */
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, transition));

    /* If JS_IC_TRANSITION_RESIZE, check p->prop arena block capacity >= R9->prop_size * 16 */
    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICWay, kind), JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, cap_ok);
    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, prop));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, miss_lbl);
    {
        int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
        int32_t inl_prop_off =
            (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
        int32_t chk_bsi = tb_new_label(c), chk_cap64 = tb_new_label(c);
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t c64_off = _bf->obj_tcap64_off, tf32_off = _bf->obj_tflags32_off,
               tf64_off = _bf->obj_tflags64_off;
        uint8_t c64_m = _bf->obj_tcap64_mask, tf32_m = _bf->obj_tflags32_mask,
                tf64_m = _bf->obj_tflags64_mask;
        x_test8_mi(c, X_R8, (int32_t)tf32_off, tf32_m);
        x_jcc(c, X_CC_E, chk_bsi);
        x_test8_mi(c, X_R8, (int32_t)tf64_off, tf64_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_lea(c, X_RAX, X_R8, inl_prop_off);
        x_cmp64_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_NE, chk_bsi);
        x_mov32_rm(c, X_RCX, X_RSI, -4);
        x_cmp32_rm(c, X_RCX, X_R9, offsetof(JSShape, prop_size));
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_bsi);
        x_movzx8_rm(c, X_RCX, X_RSI, bsi_off);
        x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
        x_jcc(c, X_CC_AE, chk_cap64);
        x_shl64_ri(c, X_RCX, 1);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
        x_add64_rr(c, X_RAX, X_RCX);
        x_movzx16_rm(c, X_RCX, X_RAX, 0);
        x_sub32_ri(c, X_RCX, (int32_t)sizeof(JSMallocBlockHeader));
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_shl64_ri(c, X_RDX, 4);
        x_cmp64_rr(c, X_RCX, X_RDX);
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_cap64);
        x_test8_mi(c, X_R8, (int32_t)c64_off, c64_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_cmp32_ri(c, X_RDX, 32);
        x_jcc(c, X_CC_A, miss_lbl);
    }

    tb_bind(c, cap_ok);
    x_test8_mi(c, X_R9, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_E, not_weak);
    x_and8_mi(c, X_R9, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSShape, proto));
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, not_weak);

    x_add32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_R9);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
    x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 32);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "put_trans_stub");
    tb_free(&buf);
    jrt->put_trans_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_str_idx_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->str_idx_stub)
        return jrt->str_idx_stub;
    void **lc = tjit_ensure_latin1_chars(jrt);
    if (!lc)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t sl_lbl = tb_new_label(c), ind_lbl = tb_new_label(c);
    int32_t have_ptr = tb_new_label(c), wide_lbl = tb_new_label(c);
    int32_t lookup_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rr(c, X_RCX, X_RCX);
    x_mov32_rm(c, X_RAX, X_R8, 0);
    x_mov32_rr(c, X_RDI, X_RAX);
    x_and32_ri(c, X_RDI, 0x7fffffff);
    x_cmp32_rr(c, X_RCX, X_RDI);
    x_jcc(c, X_CC_AE, miss_lbl);

    x_mov32_rm(c, X_RDX, X_R8, 4);
    x_shr32_ri(c, X_RDX, 28);
    x_and32_ri(c, X_RDX, 3);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_NORMAL);
    x_jcc(c, X_CC_NE, sl_lbl);
    x_lea(c, X_RDI, X_R8, (int32_t)sizeof(JSString));
    x_jmp(c, have_ptr);

    tb_bind(c, sl_lbl);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_SLICE);
    x_jcc(c, X_CC_NE, ind_lbl);
    x_mov_rm(c, X_RSI, X_R8, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
    x_mov32_rm(c, X_RDX, X_R8, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
    x_lea(c, X_RDI, X_RSI, (int32_t)sizeof(JSString));
    x_add64_rr(c, X_RDI, X_RDX);
    x_jmp(c, have_ptr);

    tb_bind(c, ind_lbl);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_INDIRECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RDI, X_R8, (int32_t)sizeof(JSString));

    tb_bind(c, have_ptr);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_S, wide_lbl);
    x_add64_rr(c, X_RDI, X_RCX);
    x_movzx8_rm(c, X_RAX, X_RDI, 0);
    x_jmp(c, lookup_lbl);

    tb_bind(c, wide_lbl);
    x_shl64_ri(c, X_RCX, 1);
    x_add64_rr(c, X_RDI, X_RCX);
    x_movzx16_rm(c, X_RAX, X_RDI, 0);
    x_cmp32_ri(c, X_RAX, 256);
    x_jcc(c, X_CC_AE, miss_lbl);

    tb_bind(c, lookup_lbl);
    x_shl64_ri(c, X_RAX, 3);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)lc);
    x_add64_rr(c, X_RDI, X_RAX);
    x_mov_rm(c, X_RAX, X_RDI, 0);
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov_ri32(c, X_RDX, JS_TAG_STRING);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "str_idx_stub");
    tb_free(&buf);
    jrt->str_idx_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_mega_get_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->mega_get_stub)
        return jrt->mega_get_stub;
    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);
    if (!mcache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t probe_own = tb_new_label(c);
    int32_t chk_proto_unset = tb_new_label(c);
    int32_t hit_unset_cached = tb_new_label(c);
    int32_t own_loop = tb_new_label(c);
    int32_t own_next = tb_new_label(c);
    int32_t skip_fill = tb_new_label(c);
    int32_t try_proto = tb_new_label(c);
    int32_t proto_loop = tb_new_label(c);
    int32_t proto_chain = tb_new_label(c);
    int32_t proto_cnext = tb_new_label(c);
    int32_t proto_next = tb_new_label(c);
    int32_t ret_undef = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    size_t exo_off = 0;
    uint8_t exo_mask = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        exo_off = _bf->obj_exotic_off;
        exo_mask = _bf->obj_exotic_mask;
    }
    const int32_t ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    x_arch_entry(c);
    x_mov32_rr(c, X_R9, X_RCX); /* R9 = zero-extended atom */

    /* 1. R1: Cache-first 4-way set-associative 128B lookup: idx0 = ((sh >> 5) ^ (atom * 0x9e3779b1u)) & (SIZE - 4) */
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_RDX, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_RDX, X_R9);
    x_xor32_rr(c, X_RAX, X_RDX);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 4u));
    x_shl64_ri(c, X_RAX, 5); /* * 32B */
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, X_RDI, X_RAX); /* RDI = &mcache[idx0] */
    {
        int32_t mg_try_w1 = tb_new_label(c), mg_try_w2 = tb_new_label(c);
        int32_t mg_try_w3 = tb_new_label(c), mg_hit_w = tb_new_label(c);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mg_try_w1);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_E, mg_hit_w);
        tb_bind(c, mg_try_w1);
        x_add64_ri(c, X_RDI, 32);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mg_try_w2);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_E, mg_hit_w);
        tb_bind(c, mg_try_w2);
        x_add64_ri(c, X_RDI, 32);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mg_try_w3);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_E, mg_hit_w);
        tb_bind(c, mg_try_w3);
        x_add64_ri(c, X_RDI, 32);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, probe_own);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_NE, probe_own);
        tb_bind(c, mg_hit_w);
    }

    x_mov32_rm(c, X_R11, X_RDI, offsetof(TJitMegaEntry, slot)); /* R11D = (prs_off4 << 16) | slot */
    x_mov32_rr(c, X_RCX, X_R11);
    x_shr32_ri(c, X_RCX, 16);
    x_cmp32_ri(c, X_RCX, (int32_t)TJIT_MEGA_KIND_PROTO);
    x_jcc(c, X_CC_AE, chk_proto_unset);

    /* 1a. Cached OWN entry: zero-GC ABA verification against live R10 */
    x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaEntry, slot));
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
    x_cmp32_rr(c, X_RSI, X_RAX);
    x_jcc(c, X_CC_AE, probe_own);
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
    x_add64_rr(c, X_RAX, X_RSI);
    x_add64_rr(c, X_RAX, X_RSI);
    x_add64_ri(c, X_RAX, ht_off4_plus1);
    x_cmp64_rr(c, X_RCX, X_RAX);
    x_jcc(c, X_CC_NE, probe_own);

    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RCX, X_R10);
    x_mov32_rm(c, X_RAX, X_RCX, 4);
    x_cmp32_rr(c, X_RAX, X_R9);
    x_jcc(c, X_CC_NE, probe_own);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_shr32_ri(c, X_RAX, 26);
    x_and32_ri(c, X_RAX, JS_PROP_TMASK);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov32_rr(c, X_RDI, X_RSI);
    x_shl64_ri(c, X_RSI, 4);
    x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RSI);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    /* 1b. Cached PROTO / UNSET entry (JS_IC_MEGA_CACHED + property_ic_mega_epoch -> zero-refcount ABA-proof) */
    tb_bind(c, chk_proto_unset);
    {
        int32_t pu_r8_ok = tb_new_label(c), pu_chk_ta = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, pu_r8_ok);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, probe_own);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, pu_r8_ok);
        x_sub32_ri(c, X_RAX, JS_CLASS_UINT8C_ARRAY);
        x_cmp32_ri(c, X_RAX, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_A, probe_own);
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RSI, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, probe_own);
        x_mov_rm(c, X_RSI, X_RSI, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RSI, X_RSI, X_R9, 3, 0);
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, probe_own);
        x_mov32_rm(c, X_RAX, X_RSI, 0);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_LE, probe_own); /* wide_char (bit 31) or len == 0 -> check symbol/slow */
        x_movzx8_rm(c, X_RAX, X_RSI, (int32_t)sizeof(JSString));
        x_cmp32_ri(c, X_RAX, '_');
        x_jcc(c, X_CC_E, pu_r8_ok);
        x_sub32_ri(c, X_RAX, 'a');
        x_cmp32_ri(c, X_RAX, 25);
        x_jcc(c, X_CC_A, pu_chk_ta);
        x_jmp(c, pu_r8_ok);
        tb_bind(c, pu_chk_ta);
        x_jmp(c, probe_own);
        tb_bind(c, pu_r8_ok);
    }
    if (jrt->prop_ic_epoch_ptr) {
        x_mov_ri64(c, X_RAX,
                   (uint64_t)(uintptr_t)((uint8_t *)jrt->prop_ic_epoch_ptr +
                                         (offsetof(JSRuntime, property_ic_mega_epoch) -
                                          offsetof(JSRuntime, property_ic_epoch))));
        x_mov_rm(c, X_RAX, X_RAX, 0);
    } else {
        x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_RSI, offsetof(JSRuntime, property_ic_mega_epoch));
    }
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, probe_own);
    x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, epoch), X_RAX);
    x_jcc(c, X_CC_NE, probe_own);
    x_cmp32_ri(c, X_RCX, (int32_t)TJIT_MEGA_KIND_UNSET);
    x_jcc(c, X_CC_E, hit_unset_cached);
    /* Cached PROTO hit! Load holder->prop[slot] */
    x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaEntry, slot));
    x_shl64_ri(c, X_RSI, 4);
    x_mov_rm(c, X_RCX, X_RDI, offsetof(TJitMegaEntry, holder));
    x_mov_rm(c, X_RCX, X_RCX, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RSI);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, hit_unset_cached);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    /* 2. Cache miss: probe receiver->shape (R10) hash table directly in ASM */
    int32_t own_mask_zero = tb_new_label(c);
    tb_bind(c, probe_own);
    x_mov32_rm(c, X_R11, X_R10, offsetof(JSShape, prop_hash_mask));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, own_mask_zero);
    x_add32_ri(c, X_R11, 1);
    x_bsr64_rr(c, X_RDX, X_R11);
    x_mov_ri32(c, X_RCX, 64);
    x_sub32_rr(c, X_RCX, X_RDX);
    x_mov_ri64(c, X_RAX, 0x61c8864680b583ebULL);
    x_imul64_rr(c, X_RAX, X_R9);
    x_shr64_cl(c, X_RAX);

    x_mov_rr(c, X_RDI, X_R11);
    x_shl64_ri(c, X_RDI, 2);
    x_lea(c, X_RSI, X_R10, (int32_t)offsetof(JSShape, hash_table));
    x_add64_rr(c, X_RDI, X_RSI);

    x_neg64(c, X_RAX);
    x_sub64_ri(c, X_RAX, 1);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RAX, X_RDI);
    x_mov32_rm(c, X_RAX, X_RAX, 0);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, try_proto);

    tb_bind(c, own_loop);
    x_sub32_ri(c, X_RAX, 1);
    x_mov_rr(c, X_RSI, X_RAX);
    x_shl64_ri(c, X_RSI, 3);
    x_add64_rr(c, X_RSI, X_RDI);
    x_mov32_rm(c, X_RDX, X_RSI, 4);
    x_cmp32_rr(c, X_RDX, X_R9);
    x_jcc(c, X_CC_NE, own_next);

    x_mov32_rm(c, X_RDX, X_RSI, 0);
    x_shr32_ri(c, X_RDX, 26);
    x_and32_ri(c, X_RDX, JS_PROP_TMASK);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* Populate OWN mcache entry if slot < 65534 and prs_off4 < 0xFFFE (and don't clobber a pinned entry without freeing) */
    x_cmp32_ri(c, X_RAX, 65533);
    x_jcc(c, X_CC_A, skip_fill);
    x_mov_rr(c, X_RDX, X_RSI);
    x_sub64_rr(c, X_RDX, X_R10);
    x_shr64_ri(c, X_RDX, 2);
    x_cmp64_ri(c, X_RDX, (int32_t)(TJIT_MEGA_KIND_PROTO - 1u));
    x_jcc(c, X_CC_A, skip_fill);
    x_mov_rr(c, X_RCX, X_R10);
    x_shr64_ri(c, X_RCX, 5);
    x_mov_ri32(c, X_R11, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_R11, X_R9);
    x_xor32_rr(c, X_RCX, X_R11);
    x_and32_ri(c, X_RCX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 4u));
    x_shl64_ri(c, X_RCX, 5);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, X_RCX, X_RDI);
    {
        /* R1: Scan 4-way set for empty way, else pseudo-random unpinned way! */
        int32_t w_sel_done = tb_new_label(c), find_vic = tb_new_label(c);
        int32_t chk_e1 = tb_new_label(c), chk_e2 = tb_new_label(c), chk_e3 = tb_new_label(c);
        x_cmp64_mi32(c, X_RCX, offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_E, w_sel_done);
        x_cmp64_mi32(c, X_RCX, 32 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, chk_e2);
        x_add64_ri(c, X_RCX, 32);
        x_jmp(c, w_sel_done);
        tb_bind(c, chk_e2);
        x_cmp64_mi32(c, X_RCX, 64 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, chk_e3);
        x_add64_ri(c, X_RCX, 64);
        x_jmp(c, w_sel_done);
        tb_bind(c, chk_e3);
        x_cmp64_mi32(c, X_RCX, 96 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, find_vic);
        x_add64_ri(c, X_RCX, 96);
        x_jmp(c, w_sel_done);
        tb_bind(c, find_vic);
        x_mov_rr(c, X_RDI, X_R10);
        x_shr64_ri(c, X_RDI, 12);
        x_xor32_rr(c, X_RDI, X_R9);
        x_and32_ri(c, X_RDI, 3);
        x_shl64_ri(c, X_RDI, 5);
        x_add64_rr(c, X_RCX, X_RDI);
        x_movzx16_rm(c, X_R11, X_RCX, offsetof(TJitMegaEntry, prs_off4));
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, chk_e1);
        x_jmp(c, w_sel_done);
        tb_bind(c, chk_e1);
        x_jmp(c, skip_fill);
        tb_bind(c, w_sel_done);
    }
    x_mov_mr(c, X_RCX, offsetof(TJitMegaEntry, shape), X_R10);
    x_mov_mi32(c, X_RCX, offsetof(TJitMegaEntry, holder), 0);
    x_mov_mi32(c, X_RCX, offsetof(TJitMegaEntry, holder) + 4, 0);
    x_mov32_mr(c, X_RCX, offsetof(TJitMegaEntry, atom), X_R9);
    x_mov16_mr(c, X_RCX, offsetof(TJitMegaEntry, slot), X_RAX);
    x_mov16_mr(c, X_RCX, offsetof(TJitMegaEntry, prs_off4), X_RDX);
    x_mov32_rm(c, X_R11, X_RCX, offsetof(TJitMegaEntry, slot));
    {
        int32_t have_r11_own = tb_new_label(c);
        x_jmp(c, have_r11_own);
        tb_bind(c, skip_fill);
        x_xor32_rr(c, X_R11, X_R11);
        tb_bind(c, have_r11_own);
    }
    x_mov32_rr(c, X_RDI, X_RAX);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RAX);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, own_next);
    x_mov32_rm(c, X_RAX, X_RSI, 0);
    x_and32_ri(c, X_RAX, 0x03ffffff);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, own_loop);
    x_jmp(c, try_proto);

    tb_bind(c, own_mask_zero);
    x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
    x_mov32_rm(c, X_RAX, X_R10, (int32_t)offsetof(JSShape, hash_table));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, own_loop);

    /* 3. Not own on receiver: handle TypedArray builtin getters + walk up to 4 prototypes! */
    tb_bind(c, try_proto);
    {
        int32_t r8_ok = tb_new_label(c), ta_walk_chk = tb_new_label(c);
        int32_t ta_try_bl = tb_new_label(c), ta_try_bo = tb_new_label(c),
                ta_try_buf = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, r8_ok);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, r8_ok);
        x_mov32_rr(c, X_RCX, X_RAX);
        x_sub32_ri(c, X_RCX, JS_CLASS_UINT8C_ARRAY);
        x_cmp32_ri(c, X_RCX, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_A, miss_lbl);
        /* TypedArray fast builtin getters (.length / .byteLength / .byteOffset / .buffer) when ta_proto_epoch matches! */
        x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt);
        x_cmp64_mr(c, X_RDI, offsetof(TJitRuntime, ta_proto_ctx), X_R12);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        if (jrt->prop_ic_epoch_ptr) {
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
            x_mov_rm(c, X_RSI, X_RSI, 0);
        } else {
            x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RSI, X_RSI, offsetof(JSRuntime, property_ic_epoch));
        }
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, ta_walk_chk);
        x_cmp64_mr(c, X_RDI, offsetof(TJitRuntime, ta_proto_epoch), X_RSI);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, class_proto));
        x_mov32_rr(c, X_RCX, X_RAX);
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm_idx(c, X_RSI, X_RSI, X_RCX, 0, 0);
        x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RSI);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, u.typed_array));
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_RSI, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_RDI, X_RSI, offsetof(JSTypedArray, buffer));
        x_mov_rm(c, X_RDI, X_RDI, offsetof(JSObject, u.array_buffer));
        x_test8_mi(c, X_RDI, (int32_t)offsetof(JSArrayBuffer, detached), 0xff);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_cmp32_mi(c, X_RDI, offsetof(JSArrayBuffer, max_byte_length), 0);
        x_jcc(c, X_CC_GE, miss_lbl);
        x_cmp32_ri(c, X_R9, JS_ATOM_length);
        x_jcc(c, X_CC_NE, ta_try_bl);
        x_mov32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);
        tb_bind(c, ta_try_bl);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)&jrt->ta_atom_byteLength);
        x_cmp32_rm(c, X_R9, X_RDI, 0);
        x_jcc(c, X_CC_NE, ta_try_bo);
        x_mov32_rm(c, X_RAX, X_RSI, offsetof(JSTypedArray, length));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);
        tb_bind(c, ta_try_bo);
        x_cmp32_rm(c, X_R9, X_RDI,
                   (int32_t)(offsetof(TJitRuntime, ta_atom_byteOffset) -
                             offsetof(TJitRuntime, ta_atom_byteLength)));
        x_jcc(c, X_CC_NE, ta_try_buf);
        x_mov32_rm(c, X_RAX, X_RSI, offsetof(JSTypedArray, offset));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);
        tb_bind(c, ta_try_buf);
        x_cmp32_rm(c, X_R9, X_RDI,
                   (int32_t)(offsetof(TJitRuntime, ta_atom_buffer) -
                             offsetof(TJitRuntime, ta_atom_byteLength)));
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_rm(c, X_RAX, X_RSI, offsetof(JSTypedArray, buffer));
        x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_mov_ri32(c, X_RDX, JS_TAG_OBJECT);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);

        /* Non-numeric identifier atom ('a'..'z' or '_') on TypedArray walks prototype chain & fills mcache! */
        tb_bind(c, ta_walk_chk);
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RSI, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, miss_lbl);
        x_mov_rm(c, X_RSI, X_RSI, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RSI, X_RSI, X_R9, 3, 0);
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov32_rm(c, X_RAX, X_RSI, 0);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_movzx8_rm(c, X_RAX, X_RSI, (int32_t)sizeof(JSString));
        x_cmp32_ri(c, X_RAX, '_');
        x_jcc(c, X_CC_E, r8_ok);
        x_sub32_ri(c, X_RAX, 'a');
        x_cmp32_ri(c, X_RAX, 25);
        x_jcc(c, X_CC_A, miss_lbl);
        tb_bind(c, r8_ok);
    }
    x_mov_ri32(c, X_RSI, 4);
    x_mov_rm(c, X_R10, X_R10, offsetof(JSShape, proto));

    tb_bind(c, proto_loop);
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, ret_undef);
    {
        int32_t r10_ok = tb_new_label(c);
        x_test8_mi(c, X_R10, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, r10_ok);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        tb_bind(c, r10_ok);
    }
    int32_t proto_mask_zero = tb_new_label(c);
    x_mov_rm(c, X_RDI, X_R10, offsetof(JSObject, shape));
    x_mov32_rm(c, X_R11, X_RDI, offsetof(JSShape, prop_hash_mask));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, proto_mask_zero);
    x_add32_ri(c, X_R11, 1);
    x_bsr64_rr(c, X_RDX, X_R11);
    x_mov_ri32(c, X_RCX, 64);
    x_sub32_rr(c, X_RCX, X_RDX);
    x_mov_ri64(c, X_RAX, 0x61c8864680b583ebULL);
    x_imul64_rr(c, X_RAX, X_R9);
    x_shr64_cl(c, X_RAX);

    x_shl64_ri(c, X_R11, 2);
    x_lea(c, X_RCX, X_RDI, (int32_t)offsetof(JSShape, hash_table));
    x_add64_rr(c, X_R11, X_RCX);

    x_neg64(c, X_RAX);
    x_sub64_ri(c, X_RAX, 1);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RAX, X_R11);
    x_mov32_rm(c, X_RAX, X_RAX, 0);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, proto_next);

    tb_bind(c, proto_chain);
    x_sub32_ri(c, X_RAX, 1);
    x_mov_rr(c, X_RCX, X_RAX);
    x_shl64_ri(c, X_RCX, 3);
    x_add64_rr(c, X_RCX, X_R11);
    x_mov32_rm(c, X_RDX, X_RCX, 4);
    x_cmp32_rr(c, X_RDX, X_R9);
    x_jcc(c, X_CC_NE, proto_cnext);

    /* Found on prototype R10 at slot EAX! Verify normal data property */
    x_mov32_rm(c, X_RDX, X_RCX, 0);
    x_shr32_ri(c, X_RDX, 26);
    x_and32_ri(c, X_RDX, JS_PROP_TMASK);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);
    /* Cache PROTO hit: RSP % 16 == 8 on entry -> 4 pushes + 8B sub (40B) make RSP % 16 == 0 and preserve R9! */
    x_push(c, X_R8);
    x_push(c, X_R9);
    x_push(c, X_R10);
    x_push(c, X_RAX);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_rr(c, X_RDI, X_R12);                           /* arg1: ctx */
    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, shape)); /* arg2: rec_sh */
    x_mov32_rr(c, X_RDX, X_R9);                          /* arg3: atom */
    x_mov_rr(c, X_RCX, X_R10);                           /* arg4: holder */
    x_mov32_rr(c, X_R8, X_RAX);                          /* arg5: slot */
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_mega_cache_fill);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_pop(c, X_RAX);
    x_pop(c, X_R10);
    x_pop(c, X_R9);
    x_pop(c, X_R8);
    x_mov_ri32(c, X_R11, (int32_t)0xFFFE0000u);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rm(c, X_RCX, X_R10, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RAX);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, proto_cnext);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_and32_ri(c, X_RAX, 0x03ffffff);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, proto_chain);
    x_jmp(c, proto_next);

    tb_bind(c, proto_mask_zero);
    x_lea(c, X_R11, X_RDI, (int32_t)offsetof(JSShape, hash_table) + 4);
    x_mov32_rm(c, X_RAX, X_RDI, (int32_t)offsetof(JSShape, hash_table));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, proto_chain);

    tb_bind(c, proto_next);
    x_sub32_ri(c, X_RSI, 1);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm(c, X_R10, X_RDI, offsetof(JSShape, proto));
    x_jmp(c, proto_loop);

    /* Cache UNSET (undefined) hit: RSP % 16 == 8 -> 2 pushes + 8B sub (24B) aligns RSP % 16 == 0 and preserves R9! */
    tb_bind(c, ret_undef);
    x_push(c, X_R8);
    x_push(c, X_R9);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_rr(c, X_RDI, X_R12);                           /* arg1: ctx */
    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, shape)); /* arg2: rec_sh */
    x_mov32_rr(c, X_RDX, X_R9);                          /* arg3: atom */
    x_xor32_rr(c, X_RCX, X_RCX);                         /* arg4: holder = NULL */
    x_xor32_rr(c, X_R8, X_R8);                           /* arg5: slot = 0 */
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_mega_cache_fill);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_pop(c, X_R9);
    x_pop(c, X_R8);
    x_mov_ri32(c, X_R11, (int32_t)0xFFFF0000u);
    x_mov_ri32(c, X_RAX, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "mega_get_stub");
    tb_free(&buf);
    jrt->mega_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_build_mega_put_stub_common(TJitRuntime *jrt, int is_this_put)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    uint8_t *cached = is_this_put ? jrt->mega_this_put_stub : jrt->mega_put_stub;
    if (cached)
        return cached;
    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);
    TJitMegaTransEntry *tcache = tjit_ensure_mega_trans_cache(jrt);
    if (!mcache || !tcache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t probe_own = tb_new_label(c), own_loop = tb_new_label(c), own_next = tb_new_label(c);
    int32_t do_store = tb_new_label(c), old_ok = tb_new_label(c);
    int32_t try_trans_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);
    int32_t pop_do_store = is_this_put ? tb_new_label(c) : do_store;
    int32_t pop_miss_lbl = is_this_put ? tb_new_label(c) : miss_lbl;
    const int ptr_reg = is_this_put ? X_R11 : X_RDI;
    const int slot_reg = is_this_put ? X_RDX : X_RSI;

    size_t eo_off = 0, pr_off = 0, ex_off = 0, tf_off = 0;
    uint8_t eo_m = 0, pr_m = 0, ex_m = 0, tf_m = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        eo_off = _bf->obj_exotic_off;
        eo_m = _bf->obj_exotic_mask;
        pr_off = _bf->obj_proto_off;
        pr_m = _bf->obj_proto_mask;
        ex_off = _bf->obj_ext_off;
        ex_m = _bf->obj_ext_mask;
        tf_off = _bf->obj_tflags32_off;
        tf_m = _bf->obj_tflags32_mask;
    }
    const int32_t ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    x_arch_entry(c);
    x_test8_mi(c, X_R8, (int32_t)eo_off, eo_m);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_test8_mi(c, X_R8, (int32_t)pr_off, pr_m);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rr(c, X_R9, X_RCX);

    /* 1. 4-Slot L1d Shape-Header Fast Scan */
    {
        int32_t mp_mcache = tb_new_label(c), mp_fs[4];
        const int32_t wr_mask =
            (int32_t)((uint32_t)(JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH) << 26);
        const int32_t wr_expect = (int32_t)((uint32_t)JS_PROP_WRITABLE << 26);
        for (int k = 0; k < 4; k++)
            mp_fs[k] = tb_new_label(c);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, mp_mcache);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, ptr_reg, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, ptr_reg, X_RDX);
        for (int k = 0; k < 4; k++) {
            if (k > 0) {
                x_cmp32_ri(c, X_RAX, k);
                x_jcc(c, X_CC_BE, mp_mcache);
            }
            x_mov32_rm(c, X_RDX, ptr_reg, k * 8 + 4);
            x_cmp32_rr(c, X_RDX, X_R9);
            x_jcc(c, X_CC_E, mp_fs[k]);
        }
        x_jmp(c, mp_mcache);
        for (int k = 0; k < 4; k++) {
            tb_bind(c, mp_fs[k]);
            x_mov32_rm(c, X_RAX, ptr_reg, k * 8);
            x_and32_ri(c, X_RAX, wr_mask);
            x_cmp32_ri(c, X_RAX, wr_expect);
            x_jcc(c, X_CC_NE, miss_lbl);
            if (k == 0)
                x_xor32_rr(c, slot_reg, slot_reg);
            else
                x_mov_ri32(c, slot_reg, k);
            x_jmp(c, do_store);
        }
        tb_bind(c, mp_mcache);
    }

    /* 2. 2-way 64B megamorphic cache lookup */
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_RDX, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_RDX, X_R9);
    x_xor32_rr(c, X_RAX, X_RDX);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 2u));
    x_shl64_ri(c, X_RAX, 5);
    x_mov_ri64(c, ptr_reg, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, ptr_reg, X_RAX);
    {
        int32_t mp_w1 = tb_new_label(c), mp_wh = tb_new_label(c);
        x_cmp64_mr(c, ptr_reg, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mp_w1);
        x_mov32_rm(c, X_RAX, ptr_reg, offsetof(TJitMegaEntry, atom));
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_E, mp_wh);
        tb_bind(c, mp_w1);
        x_add64_ri(c, ptr_reg, 32);
        x_cmp64_mr(c, ptr_reg, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, probe_own);
        x_mov32_rm(c, X_RAX, ptr_reg, offsetof(TJitMegaEntry, atom));
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_NE, probe_own);
        tb_bind(c, mp_wh);
    }

    x_movzx16_rm(c, X_RCX, ptr_reg, offsetof(TJitMegaEntry, prs_off4));
    x_cmp32_ri(c, X_RCX, (int32_t)TJIT_MEGA_KIND_PROTO);
    x_jcc(c, X_CC_AE, probe_own);
    x_movzx16_rm(c, slot_reg, ptr_reg, offsetof(TJitMegaEntry, slot));
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
    x_cmp32_rr(c, slot_reg, X_RAX);
    x_jcc(c, X_CC_AE, probe_own);
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
    x_add64_rr(c, X_RAX, slot_reg);
    x_add64_rr(c, X_RAX, slot_reg);
    x_add64_ri(c, X_RAX, ht_off4_plus1);
    x_cmp64_rr(c, X_RCX, X_RAX);
    x_jcc(c, X_CC_NE, probe_own);

    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RCX, X_R10);
    x_mov32_rm(c, X_RAX, X_RCX, 4);
    x_cmp32_rr(c, X_RAX, X_R9);
    x_jcc(c, X_CC_NE, probe_own);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_shr32_ri(c, X_RAX, 26);
    x_and32_ri(c, X_RAX, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
    x_cmp32_ri(c, X_RAX, JS_PROP_WRITABLE);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_jmp(c, do_store);

    /* 3. Probe receiver->shape hash table */
    tb_bind(c, probe_own);
    if (is_this_put) {
        x_push(c, X_RSI);
        x_push(c, X_RDI);
    }
    x_mov32_rm(c, X_R11, X_R10, offsetof(JSShape, prop_hash_mask));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, try_trans_lbl);
    x_add32_ri(c, X_R11, 1);
    x_bsr64_rr(c, X_RDX, X_R11);
    x_mov_ri32(c, X_RCX, 64);
    x_sub32_rr(c, X_RCX, X_RDX);
    x_mov_ri64(c, X_RAX, 0x61c8864680b583ebULL);
    x_imul64_rr(c, X_RAX, X_R9);
    x_shr64_cl(c, X_RAX);

    x_mov_rr(c, X_RDI, X_R11);
    x_shl64_ri(c, X_RDI, 2);
    x_lea(c, X_RSI, X_R10, (int32_t)offsetof(JSShape, hash_table));
    x_add64_rr(c, X_RDI, X_RSI);

    x_neg64(c, X_RAX);
    x_sub64_ri(c, X_RAX, 1);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RAX, X_RDI);
    x_mov32_rm(c, X_RAX, X_RAX, 0);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, try_trans_lbl);

    tb_bind(c, own_loop);
    x_sub32_ri(c, X_RAX, 1);
    x_mov_rr(c, X_RCX, X_RAX);
    x_shl64_ri(c, X_RCX, 3);
    x_add64_rr(c, X_RCX, X_RDI);
    x_mov32_rm(c, X_RDX, X_RCX, 4);
    x_cmp32_rr(c, X_RDX, X_R9);
    x_jcc(c, X_CC_NE, own_next);

    x_mov32_rm(c, X_RDX, X_RCX, 0);
    x_shr32_ri(c, X_RDX, 26);
    x_and32_ri(c, X_RDX, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
    x_cmp32_ri(c, X_RDX, JS_PROP_WRITABLE);
    x_jcc(c, X_CC_NE, pop_miss_lbl);

    x_mov_rr(c, X_RSI, X_RAX);
    x_cmp32_ri(c, X_RSI, 65533);
    x_jcc(c, X_CC_A, pop_do_store);
    x_mov_rr(c, X_RDX, X_RCX);
    x_sub64_rr(c, X_RDX, X_R10);
    x_shr64_ri(c, X_RDX, 2);
    x_cmp64_ri(c, X_RDX, (int32_t)(TJIT_MEGA_KIND_PROTO - 1u));
    x_jcc(c, X_CC_A, pop_do_store);
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_R11, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_R11, X_R9);
    x_xor32_rr(c, X_RAX, X_R11);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 2u));
    x_shl64_ri(c, X_RAX, 5);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, X_RAX, X_RDI);
    {
        int32_t mp_fw1 = tb_new_label(c), mp_fok = tb_new_label(c);
        x_movzx16_rm(c, X_R11, X_RAX, offsetof(TJitMegaEntry, prs_off4));
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, mp_fw1);
        x_cmp64_mr(c, X_RAX, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_E, mp_fok);
        x_cmp64_mi32(c, X_RAX, offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_E, mp_fok);
        x_cmp64_mi32(c, X_RAX, 32 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, mp_fok);
        tb_bind(c, mp_fw1);
        x_add64_ri(c, X_RAX, 32);
        x_movzx16_rm(c, X_R11, X_RAX, offsetof(TJitMegaEntry, prs_off4));
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, pop_do_store);
        tb_bind(c, mp_fok);
    }
    x_mov_mr(c, X_RAX, offsetof(TJitMegaEntry, shape), X_R10);
    x_mov_mi32(c, X_RAX, offsetof(TJitMegaEntry, holder), 0);
    x_mov_mi32(c, X_RAX, offsetof(TJitMegaEntry, holder) + 4, 0);
    x_mov32_mr(c, X_RAX, offsetof(TJitMegaEntry, atom), X_R9);
    x_mov16_mr(c, X_RAX, offsetof(TJitMegaEntry, slot), X_RSI);
    x_mov16_mr(c, X_RAX, offsetof(TJitMegaEntry, prs_off4), X_RDX);
    x_jmp(c, pop_do_store);

    tb_bind(c, own_next);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_and32_ri(c, X_RAX, 0x03ffffff);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, own_loop);

    /* 4. Resize-aware megamorphic ADD transition via pinned mega_trans_cache */
    tb_bind(c, try_trans_lbl);
    x_test8_mi(c, X_R8, (int32_t)ex_off, ex_m);
    x_jcc(c, X_CC_E, pop_miss_lbl);
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_RDX, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_RDX, X_R9);
    x_xor32_rr(c, X_RAX, X_RDX);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_TRANS_SIZE - 1u));
    x_shl64_ri(c, X_RAX, 5);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)tcache);
    x_add64_rr(c, X_RDI, X_RAX);
    x_cmp64_mr(c, X_RDI, offsetof(TJitMegaTransEntry, old_shape), X_R10);
    x_jcc(c, X_CC_NE, pop_miss_lbl);
    x_mov32_rm(c, X_RAX, X_RDI, offsetof(TJitMegaTransEntry, atom));
    x_cmp32_rr(c, X_RAX, X_R9);
    x_jcc(c, X_CC_NE, pop_miss_lbl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, pop_miss_lbl);
    x_cmp64_mr(c, X_RDI, offsetof(TJitMegaTransEntry, epoch), X_RAX);
    x_jcc(c, X_CC_NE, pop_miss_lbl);
    {
        int32_t mp_cap_ok = tb_new_label(c), mp_chk_bsi = tb_new_label(c),
                mp_chk_cap64 = tb_new_label(c);
        int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
        int32_t inl_prop_off =
            (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
        size_t c64_off = tjit_bf_layout()->obj_tcap64_off,
               tf64_off = tjit_bf_layout()->obj_tflags64_off;
        uint8_t c64_m = tjit_bf_layout()->obj_tcap64_mask,
                tf64_m = tjit_bf_layout()->obj_tflags64_mask;

        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, pop_miss_lbl);
        x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaTransEntry, new_size));
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_size));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_E, mp_cap_ok);

        x_test8_mi(c, X_R8, (int32_t)tf_off, tf_m);
        x_jcc(c, X_CC_E, mp_chk_bsi);
        x_test8_mi(c, X_R8, (int32_t)tf64_off, tf64_m);
        x_jcc(c, X_CC_NE, pop_miss_lbl);
        x_lea(c, X_RAX, X_R8, inl_prop_off);
        x_cmp64_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, mp_chk_bsi);
        x_mov32_rm(c, X_RAX, X_RCX, -4);
        x_cmp32_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_AE, mp_cap_ok);
        x_jmp(c, pop_miss_lbl);

        tb_bind(c, mp_chk_bsi);
        x_movzx8_rm(c, X_RDX, X_RCX, bsi_off);
        x_cmp32_ri(c, X_RDX, JS_ARENA_BLOCK_SIZE_COUNT);
        x_jcc(c, X_CC_AE, mp_chk_cap64);
        x_shl64_ri(c, X_RDX, 1);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
        x_add64_rr(c, X_RAX, X_RDX);
        x_movzx16_rm(c, X_RDX, X_RAX, 0);
        x_sub32_ri(c, X_RDX, (int32_t)sizeof(JSMallocBlockHeader));
        x_shl64_ri(c, X_RSI, 4);
        x_cmp64_rr(c, X_RDX, X_RSI);
        x_jcc(c, X_CC_AE, mp_cap_ok);
        x_jmp(c, pop_miss_lbl);

        tb_bind(c, mp_chk_cap64);
        x_test8_mi(c, X_R8, (int32_t)c64_off, c64_m);
        x_jcc(c, X_CC_E, pop_miss_lbl);
        x_cmp32_ri(c, X_RSI, 32);
        x_jcc(c, X_CC_A, pop_miss_lbl);

        tb_bind(c, mp_cap_ok);
    }
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, pop_miss_lbl);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitMegaTransEntry, new_shape));
#ifdef QJS_PROPERTY_IC
    {
        int32_t pw_ok = tb_new_label(c);
        x_test8_mi(c, X_RAX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
        x_jcc(c, X_CC_E, pw_ok);
        x_and8_mi(c, X_RAX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
        x_mov_rm(c, X_RSI, X_RAX, offsetof(JSShape, proto));
        x_add32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        tb_bind(c, pw_ok);
    }
#endif
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_RAX);
    x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaTransEntry, slot));
    x_shl64_ri(c, X_RSI, 4);
    x_add64_rr(c, X_RCX, X_RSI);
    if (is_this_put) {
        x_pop(c, X_RDI);
        x_pop(c, X_RSI);
        x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
        x_store_jsval(c, X_RCX, 0, X_RSI, X_RDI);
    } else {
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_RCX, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 32);
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (is_this_put) {
        tb_bind(c, pop_miss_lbl);
        x_pop(c, X_RDI);
        x_pop(c, X_RSI);
        x_jmp(c, miss_lbl);

        tb_bind(c, pop_do_store);
        x_mov32_rr(c, X_RDX, X_RSI);
        x_pop(c, X_RDI);
        x_pop(c, X_RSI);
    }

    tb_bind(c, do_store);
    x_shl64_ri(c, slot_reg, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, slot_reg);
    x_load_jsval(c, X_RAX, X_RCX, X_R9, 0);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, old_ok);
    if (!is_this_put) {
        x_cmp64_rr(c, X_RAX, X_R8);
        x_jcc(c, X_CC_E, miss_lbl);
    }
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, old_ok);
    if (is_this_put) {
        x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
        x_store_jsval(c, X_R9, 0, X_RSI, X_RDI);
    } else {
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 32);
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx =
        tjit_arena_publish_stub(jrt, &buf, is_this_put ? "mega_this_put_stub" : "mega_put_stub");
    tb_free(&buf);
    if (is_this_put)
        jrt->mega_this_put_stub = rx;
    else
        jrt->mega_put_stub = rx;
    return rx;
#else
    (void)jrt;
    (void)is_this_put;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_mega_put_stub(TJitRuntime *jrt)
{
    return tjit_build_mega_put_stub_common(jrt, 0);
}

static __maybe_unused uint8_t *tjit_ensure_mega_this_put_stub(TJitRuntime *jrt)
{
    return tjit_build_mega_put_stub_common(jrt, 1);
}
