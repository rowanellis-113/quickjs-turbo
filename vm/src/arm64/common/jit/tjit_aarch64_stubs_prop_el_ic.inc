/* QuickJS-Turbo AArch64 Stubs: String-Key, Property/Element IC, Closure & CmpBr */
static uint8_t *tjit_a64_build_str_key_get_stub_common(TJitRuntime *jrt, int is_el2)
{
    if (!jrt)
        return NULL;
    if (!is_el2 && jrt->a64_str_key_get_stub)
        return jrt->a64_str_key_get_stub;
    if (is_el2 && jrt->a64_get_el2_stub)
        return jrt->a64_get_el2_stub;
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);

    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_sym = tb_new_label(c), try_sbi = tb_new_label(c), call_c = tb_new_label(c);
    int32_t dict_int_try = tb_new_label(c);
    int32_t commit_all = tb_new_label(c), miss_lbl = tb_new_label(c);
    const int64_t ht_off4_p1 = (int64_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    JSString ds_mask, ds_val, ds_sym, ds_gsym;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    memset(&ds_sym, 0, sizeof(ds_sym));
    ds_sym.atom_type = JS_ATOM_TYPE_SYMBOL;
    memset(&ds_gsym, 0, sizeof(ds_gsym));
    ds_gsym.atom_type = JS_ATOM_TYPE_GLOBAL_SYMBOL;
    uint32_t at_mask = 0, at_val = 0, sym_at_val = 0, gsym_at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);
    memcpy(&sym_at_val, (const uint8_t *)&ds_sym + 4, 4);
    memcpy(&gsym_at_val, (const uint8_t *)&ds_gsym + 4, 4);

    a64_bti_c(c);
    a64_ldp_jsval(c, A64_X9, A64_X1, A64_TJIT_SP, -16);
    a64_cbz_lbl(c, 0, A64_X1,
                dict_int_try); /* JS_TAG_INT == 0: fast dict-int / sparse-array path */
    a64_mov_ri32(c, A64_X2, JS_TAG_STRING);
    a64_cmp_rr(c, 0, A64_X1, A64_X2);
    a64_b_cond_lbl(c, A64_CC_NE, try_sym);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
    a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    {
        int32_t try_sk = tb_new_label(c);
        int32_t drop_obj1 = tb_new_label(c), after_obj = tb_new_label(c),
                drop_str1 = tb_new_label(c);
        uint8_t *rec_obj_st = tjit_a64_ensure_recycle_rc1_obj_stub(jrt);

        int32_t exotic_arr_lbl = !is_el2 ? tb_new_label(c) : call_c;
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)tjit_bf_layout()->obj_exotic_off);
        a64_mov_ri32(c, A64_X5, tjit_bf_layout()->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X5);
        a64_b_cond_lbl(c, A64_CC_NE, exotic_arr_lbl);
        if (!is_el2) {
            int32_t arr_idx_ok = tb_new_label(c);
            int32_t after_exotic_arr = tb_new_label(c);
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            JSString d_km_a, d_kn_a;
            memset(&d_km_a, 0, sizeof(d_km_a));
            d_km_a.kind = 3;
            memset(&d_kn_a, 0, sizeof(d_kn_a));
            d_kn_a.kind = JS_STRING_KIND_NORMAL;
            uint32_t km_ma = 0, kn_va = 0;
            memcpy(&km_ma, (const uint8_t *)&d_km_a + 4, 4);
            memcpy(&kn_va, (const uint8_t *)&d_kn_a + 4, 4);

            a64_b_lbl(c, after_exotic_arr);
            tb_bind_label(c, exotic_arr_lbl);
            a64_ldrh(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrb(c, A64_X4, A64_X8, (int64_t)fa_o);
            a64_mov_ri32(c, A64_X5, (int32_t)fa_m);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_ldr32(c, A64_X6, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X6, 1);
            a64_b_cond_lbl(c, A64_CC_LE, call_c);
            a64_ldr32(c, A64_X7, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X7, 1);
            a64_b_cond_lbl(c, A64_CC_LE, call_c);
            a64_ldr32(c, A64_X4, A64_X9, 0);
            a64_sub_ri(c, 0, A64_X5, A64_X4, 1);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);
            a64_ldr32(c, A64_X4, A64_X9, 4);
            a64_mov_ri32(c, A64_X3, (int32_t)km_ma);
            a64_and_rr(c, 0, A64_X4, A64_X4, A64_X3);
            a64_mov_ri32(c, A64_X3, (int32_t)kn_va);
            a64_cmp_rr(c, 0, A64_X4, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrb(c, A64_X2, A64_X9, (int64_t)sizeof(JSString));
            a64_sub_ri(c, 0, A64_X2, A64_X2, '0');
            a64_cmp_ri(c, 0, A64_X2, 9);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);
            a64_cbz_lbl(c, 0, A64_X5, arr_idx_ok);
            a64_cbz_lbl(c, 0, A64_X2, call_c);
            a64_ldrb(c, A64_X4, A64_X9, (int64_t)sizeof(JSString) + 1);
            a64_sub_ri(c, 0, A64_X4, A64_X4, '0');
            a64_cmp_ri(c, 0, A64_X4, 9);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);
            a64_mov_ri32(c, A64_X3, 10);
            a64_mul_rr(c, 0, A64_X2, A64_X2, A64_X3);
            a64_add_rr(c, 0, A64_X2, A64_X2, A64_X4);

            tb_bind_label(c, arr_idx_ok);
            a64_ldr32(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, call_c);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X2, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_ldr32(c, A64_X7, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X7, A64_X7, 1);
            a64_str32(c, A64_X7, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_ldr32(c, A64_X6, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X6, A64_X6, 1);
            a64_str32(c, A64_X6, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
            tb_bind_label(c, after_exotic_arr);
        }
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));

        if (icache) {
            int32_t ic_unset = tb_new_label(c);
            a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X3, 1);
            a64_b_cond_lbl(c, A64_CC_LE, try_sk);
            a64_ldr32(c, A64_X4, A64_X9, 4);
            a64_mov_ri32(c, A64_X5, (int32_t)at_mask);
            a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
            a64_mov_ri32(c, A64_X5, (int32_t)at_val);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);

            int32_t ic_have_ksh = tb_new_label(c);
            const int32_t oproto_off_a64 = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
            a64_mov_rr(c, 1, A64_X3, A64_X10);
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cbnz_lbl(c, 0, A64_X4, ic_have_ksh);
            a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
            a64_cbz_lbl(c, 1, A64_X4, ic_have_ksh);
            a64_ldp_jsval(c, A64_X4, A64_X5, A64_X4, oproto_off_a64);
            a64_cmn_ri(c, 0, A64_X5, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, ic_have_ksh);
            a64_ldr64(c, A64_X5, A64_X10, (int64_t)offsetof(JSShape, proto));
            a64_cmp_rr(c, 1, A64_X5, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, ic_have_ksh);
            a64_add_ri(c, 1, A64_X3, A64_X4, 1);
            tb_bind_label(c, ic_have_ksh);

            a64_lsr_ri(c, 1, A64_X11, A64_X3, 5);
            a64_lsr_ri(c, 1, A64_X12, A64_X9, 4);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
            a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
            a64_cmp_rr(c, 1, A64_X11, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
            a64_cmp_rr(c, 1, A64_X11, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
            a64_cmp_rr(c, 0, A64_X14, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, try_sk);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
            a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
            a64_ldr64(c, A64_X4, A64_X4, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X12, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, ic_unset);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
            a64_cmp_rr(c, 0, A64_X15, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_cmp_rr(c, 0, A64_X4, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr32(c, A64_X4, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
            a64_mov_ri32(c, A64_X5, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);

            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, ic_unset);
            a64_cmn_ri(c, 0, A64_X12, 2); /* 0xFFFFFFFEu */
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X4, try_sk);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, mega_epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, try_sk);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_b_lbl(c, commit_all);
        }

        /* X3: Pure-ASM AArch64 sk_cache lookup for NORMAL / SLICE / INDIRECT (len <= 32, OWN / PROTO / UNSET) */
        tb_bind_label(c, try_sk);
        {
            int32_t sl_k = tb_new_label(c), ind_k = tb_new_label(c), have_sb = tb_new_label(c);
            int32_t h_rdy = tb_new_label(c), h_lp = tb_new_label(c), h_xor = tb_new_label(c);
            int32_t le16 = tb_new_label(c), lt8 = tb_new_label(c), lt4 = tb_new_label(c),
                    b_ok = tb_new_label(c);
            int32_t neg_chk = tb_new_label(c), proto_chk = tb_new_label(c),
                    neg_emp = tb_new_label(c);
            JSString d_at2, d_km, d_kn, d_ks, d_ki;
            memset(&d_at2, 0, sizeof(d_at2));
            d_at2.atom_type = 2;
            memset(&d_km, 0, sizeof(d_km));
            d_km.kind = 3;
            memset(&d_kn, 0, sizeof(d_kn));
            d_kn.kind = JS_STRING_KIND_NORMAL;
            memset(&d_ks, 0, sizeof(d_ks));
            d_ks.kind = JS_STRING_KIND_SLICE;
            memset(&d_ki, 0, sizeof(d_ki));
            d_ki.kind = JS_STRING_KIND_INDIRECT;
            uint32_t at2_m = 0, km_m = 0, kn_v = 0, ks_v = 0, ki_v = 0;
            memcpy(&at2_m, (const uint8_t *)&d_at2 + 4, 4);
            memcpy(&km_m, (const uint8_t *)&d_km + 4, 4);
            memcpy(&kn_v, (const uint8_t *)&d_kn + 4, 4);
            memcpy(&ks_v, (const uint8_t *)&d_ks + 4, 4);
            memcpy(&ki_v, (const uint8_t *)&d_ki + 4, 4);

            a64_ldr32(c, A64_X2, A64_X9, 0);
            a64_cmp_ri(c, 0, A64_X2, (int32_t)TJIT_SK_INLINE_MAX);
            a64_b_cond_lbl(c, A64_CC_HI, call_c);

            a64_ldr32(c, A64_X3, A64_X9, 4);
            a64_mov_ri32(c, A64_X4, (int32_t)at2_m);
            a64_tst_rr(c, 0, A64_X3, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_mov_ri32(c, A64_X4, (int32_t)km_m);
            a64_and_rr(c, 0, A64_X5, A64_X3, A64_X4);
            a64_mov_ri32(c, A64_X6, (int32_t)kn_v);
            a64_cmp_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, sl_k);
            a64_add_ri(c, 1, A64_X7, A64_X9, (int64_t)sizeof(JSString));
            a64_b_lbl(c, have_sb);

            tb_bind_label(c, sl_k);
            a64_mov_ri32(c, A64_X6, (int32_t)ks_v);
            a64_cmp_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, ind_k);
            a64_ldr64(c, A64_X7, A64_X9,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
            a64_ldr32(c, A64_X11, A64_X7, 4);
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X4);
            a64_mov_ri32(c, A64_X6, (int32_t)kn_v);
            a64_cmp_rr(c, 0, A64_X11, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X11, A64_X9,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
            a64_add_ri(c, 1, A64_X7, A64_X7, (int64_t)sizeof(JSString));
            a64_add_rr(c, 1, A64_X7, A64_X7, A64_X11);
            a64_b_lbl(c, have_sb);

            tb_bind_label(c, ind_k);
            a64_mov_ri32(c, A64_X6, (int32_t)ki_v);
            a64_cmp_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X7, A64_X9, (int64_t)sizeof(JSString));

            tb_bind_label(c, have_sb);
            a64_mov_ri32(c, A64_X4, JS_ATOM_HASH_MASK);
            a64_and_rr(c, 0, A64_X3, A64_X3, A64_X4);
            a64_cbnz_lbl(c, 0, A64_X3, h_rdy);
            a64_mov_ri32(c, A64_X3, JS_ATOM_TYPE_STRING);
            a64_cbz_lbl(c, 0, A64_X2, h_xor);
            a64_mov_rr(c, 1, A64_X11, A64_X7);
            a64_mov_rr(c, 0, A64_X12, A64_X2);
            a64_mov_ri32(c, A64_X13, 263);
            tb_bind_label(c, h_lp);
            a64_mul_rr(c, 0, A64_X3, A64_X3, A64_X13);
            a64_ldrb(c, A64_X14, A64_X11, 0);
            a64_add_rr(c, 0, A64_X3, A64_X3, A64_X14);
            a64_add_ri(c, 1, A64_X11, A64_X11, 1);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, h_lp);
            tb_bind_label(c, h_xor);
            a64_mov_ri32(c, A64_X11, (int32_t)0x61c88647u);
            a64_mul_rr(c, 0, A64_X11, A64_X11, A64_X2);
            a64_eor_rr(c, 0, A64_X3, A64_X3, A64_X11);
            a64_and_rr(c, 0, A64_X3, A64_X3, A64_X4);
            a64_ldr32(c, A64_X11, A64_X9, 4);
            a64_orr_rr(c, 0, A64_X11, A64_X11, A64_X3);
            a64_str32(c, A64_X11, A64_X9, 4);

            tb_bind_label(c, h_rdy);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)jrt);
            a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(TJitRuntime, sk_cache));
            a64_cbz_lbl(c, 1, A64_X13, call_c);
            a64_lsr_ri(c, 1, A64_X11, A64_X10, 5);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X3);
            a64_lsr_ri(c, 0, A64_X12, A64_X3, 11);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_SK_CACHE_SIZE - 1u));
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_addsub_sreg(c, 1, 0, 0, A64_X11, A64_X11, A64_X11, 0, 2); /* * 5 */
            a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 4); /* * 80 -> X13 = se */

            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, shape));
            a64_cmp_rr(c, 1, A64_X11, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, hash));
            a64_cmp_rr(c, 0, A64_X11, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrh(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, len));
            a64_cmp_rr(c, 0, A64_X11, A64_X2);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldrh(c, A64_X11, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, has_inline_key));
            a64_cbz_lbl(c, 0, A64_X11, call_c);

            a64_cbz_lbl(c, 0, A64_X2, b_ok);
            a64_add_ri(c, 1, A64_X14, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, key_bytes));
            a64_cmp_ri(c, 0, A64_X2, 16);
            a64_b_cond_lbl(c, A64_CC_LS, le16);
            a64_ldr64(c, A64_X4, A64_X7, 0);
            a64_ldr64(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X4, A64_X7, 8);
            a64_ldr64(c, A64_X5, A64_X14, 8);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldr64(c, A64_X4, A64_X11, -16);
            a64_ldr64(c, A64_X5, A64_X12, -16);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X4, A64_X11, -8);
            a64_ldr64(c, A64_X5, A64_X12, -8);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_b_lbl(c, b_ok);

            tb_bind_label(c, le16);
            a64_cmp_ri(c, 0, A64_X2, 8);
            a64_b_cond_lbl(c, A64_CC_LO, lt8);
            a64_ldr64(c, A64_X4, A64_X7, 0);
            a64_ldr64(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldr64(c, A64_X4, A64_X11, -8);
            a64_ldr64(c, A64_X5, A64_X12, -8);
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_b_lbl(c, b_ok);

            tb_bind_label(c, lt8);
            a64_cmp_ri(c, 0, A64_X2, 4);
            a64_b_cond_lbl(c, A64_CC_LO, lt4);
            a64_ldr32(c, A64_X4, A64_X7, 0);
            a64_ldr32(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldr32(c, A64_X4, A64_X11, -4);
            a64_ldr32(c, A64_X5, A64_X12, -4);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_b_lbl(c, b_ok);

            tb_bind_label(c, lt4);
            a64_ldrb(c, A64_X4, A64_X7, 0);
            a64_ldrb(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_add_rr(c, 1, A64_X11, A64_X7, A64_X2);
            a64_add_rr(c, 1, A64_X12, A64_X14, A64_X2);
            a64_ldrb(c, A64_X4, A64_X11, -1);
            a64_ldrb(c, A64_X5, A64_X12, -1);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_lsr_ri(c, 0, A64_X11, A64_X2, 1);
            a64_add_rr(c, 1, A64_X7, A64_X7, A64_X11);
            a64_add_rr(c, 1, A64_X14, A64_X14, A64_X11);
            a64_ldrb(c, A64_X4, A64_X7, 0);
            a64_ldrb(c, A64_X5, A64_X14, 0);
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);

            tb_bind_label(c, b_ok);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, slot));
            a64_cmn_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_EQ, neg_chk);
            a64_tbnz_lbl(c, A64_X12, 31, proto_chk);

            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X12, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, call_c);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, atom));
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X4, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
            a64_mov_ri32(c, A64_X5, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, proto_chk);
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X4, call_c);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_prop_cnt));
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_del_cnt));
            a64_lsl_ri(c, 1, A64_X5, A64_X5, 32);
            a64_orr_rr(c, 1, A64_X4, A64_X4, A64_X5);
            a64_ubfm(c, 0, A64_X12, A64_X12, 0, 30);
            a64_ldr64(c, A64_X15, A64_X4, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, call_c);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, neg_chk);
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_epoch));
            a64_cbz_lbl(c, 1, A64_X4, call_c);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_prop_cnt));
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, deleted_prop_count));
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, neg_del_cnt));
            a64_cmp_rr(c, 0, A64_X11, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            a64_cbz_lbl(c, 0, A64_X4, neg_emp);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X4);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X4);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitStrKeyEntry, atom));
            a64_cmp_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, call_c);
            tb_bind_label(c, neg_emp);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
        }

        tb_bind_label(c, commit_all);
        if (is_el2) {
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_b_lbl(c, after_obj);
        } else {
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LE, drop_obj1);
            a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
            a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
        }
        tb_bind_label(c, after_obj);
        a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X3, 1);
        a64_b_cond_lbl(c, A64_CC_LE, drop_str1);
        a64_sub_ri(c, 0, A64_X3, A64_X3, 1);
        a64_str32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);

        tb_bind_label(c, drop_obj1);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 32);
        a64_stp64(c, A64_X8, A64_X9, A64_SP, 0);
        a64_str64(c, A64_X30, A64_SP, 16);
        if (rec_obj_st) {
            int32_t obj_c = tb_new_label(c);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X3, A64_X8);
            a64_call_stub_ptr(c, jrt, rec_obj_st);
            a64_cbz_lbl(c, 0, A64_X3, obj_c);
            a64_ldr64(c, A64_X9, A64_SP, 8);
            a64_ldr64(c, A64_X30, A64_SP, 16);
            a64_add_ri(c, 1, A64_SP, A64_SP, 32);
            a64_b_lbl(c, after_obj);
            tb_bind_label(c, obj_c);
            a64_ldr64(c, A64_X8, A64_SP, 0);
        }
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X8);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        a64_ldr64(c, A64_X9, A64_SP, 8);
        a64_ldr64(c, A64_X30, A64_SP, 16);
        a64_add_ri(c, 1, A64_SP, A64_SP, 32);
        a64_b_lbl(c, after_obj);

        tb_bind_label(c, drop_str1);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 16);
        a64_stp64(c, A64_X9, A64_X30, A64_SP, 0);
        a64_ldr64(c, A64_X0, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_movz(c, 0, A64_X2, 0, 0);
        a64_call_abs(c, (uint64_t)(uintptr_t)js_hybrid_drop_string1);
        a64_ldr64(c, A64_X30, A64_SP, 8);
        a64_add_ri(c, 1, A64_SP, A64_SP, 16);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
    }

    /* AC3: Pure-ASM AArch64 JS_TAG_SYMBOL bracket lookup (OWN + Array/Object PROTO + UNSET via 4-way mega_cache) */
    tb_bind_label(c, try_sym);
    {
        int32_t sym_gsym_lk = tb_new_label(c), sym_at_lp = tb_new_label(c),
                sym_at_ok = tb_new_label(c);
        int32_t sm_w1 = tb_new_label(c), sm_w2 = tb_new_label(c), sm_w3 = tb_new_label(c);
        int32_t sm_hit = tb_new_label(c), sm_pu = tb_new_label(c), sm_cold = tb_new_label(c),
                sm_cold_miss = tb_new_label(c);
        size_t exo_off = tjit_bf_layout()->obj_exotic_off;
        uint8_t exo_mask = tjit_bf_layout()->obj_exotic_mask;

        a64_mov_ri32(c, A64_X2, JS_TAG_SYMBOL);
        a64_cmp_rr(c, 0, A64_X1, A64_X2);
        a64_b_cond_lbl(c, A64_CC_NE, try_sbi);
        a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -32);
        a64_cmn_ri(c, 0, A64_X2, 1); /* JS_TAG_OBJECT == -1 */
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr32(c, A64_X2, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);

        /* P1a: O(1) 1-probe (JSShape*, Symbol*) istr_cache lookup before 4-way mega_cache! */
        if (icache) {
            int32_t sym_ic_miss = tb_new_label(c), sym_ic_unset = tb_new_label(c);
            a64_ldrb(c, A64_X4, A64_X8, (int64_t)exo_off);
            a64_mov_ri32(c, A64_X5, exo_mask);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
            int32_t sym_ic_have_ksh = tb_new_label(c);
            const int32_t sym_oproto_off_a64 = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
            a64_mov_rr(c, 1, A64_X3, A64_X10);
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cbnz_lbl(c, 0, A64_X4, sym_ic_have_ksh);
            a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
            a64_cbz_lbl(c, 1, A64_X4, sym_ic_have_ksh);
            a64_ldp_jsval(c, A64_X4, A64_X5, A64_X4, sym_oproto_off_a64);
            a64_cmn_ri(c, 0, A64_X5, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_have_ksh);
            a64_ldr64(c, A64_X5, A64_X10, (int64_t)offsetof(JSShape, proto));
            a64_cmp_rr(c, 1, A64_X5, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_have_ksh);
            a64_add_ri(c, 1, A64_X3, A64_X4, 1);
            tb_bind_label(c, sym_ic_have_ksh);

            a64_lsr_ri(c, 1, A64_X11, A64_X3, 5);
            a64_lsr_ri(c, 1, A64_X12, A64_X9, 4);
            a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
            a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
            a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
            a64_cmp_rr(c, 1, A64_X11, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
            a64_cmp_rr(c, 1, A64_X11, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
            a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
            a64_cmp_rr(c, 0, A64_X14, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, sym_ic_miss);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
            a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
            a64_ldr64(c, A64_X4, A64_X4, 0);
            a64_cmp_rr(c, 1, A64_X4, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
            a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X12, A64_X4);
            a64_b_cond_lbl(c, A64_CC_HS, sym_ic_unset);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
            a64_cmp_rr(c, 0, A64_X15, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
            a64_ldr32(c, A64_X4, A64_X15, 4);
            a64_cmp_rr(c, 0, A64_X4, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr32(c, A64_X4, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
            a64_mov_ri32(c, A64_X5, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, sym_ic_unset);
            a64_cmn_ri(c, 0, A64_X12, 2); /* 0xFFFFFFFEu */
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X4, sym_ic_miss);
            a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, mega_epoch));
            a64_cmp_rr(c, 1, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, sym_ic_miss);
            a64_movz(c, 1, A64_X0, 0, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, sym_ic_miss);
        }

        a64_ldr32(c, A64_X4, A64_X9, 4);
        a64_mov_ri32(c, A64_X5, (int32_t)at_mask);
        a64_and_rr(c, 0, A64_X5, A64_X4, A64_X5);
        a64_mov_ri32(c, A64_X6, (int32_t)gsym_at_val);
        a64_cmp_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_EQ, sym_gsym_lk);
        a64_mov_ri32(c, A64_X6, (int32_t)sym_at_val);
        a64_cmp_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldr32(c, A64_X3, A64_X9, (int64_t)offsetof(JSString, hash_next));
        a64_b_lbl(c, sym_at_ok);

        tb_bind_label(c, sym_gsym_lk);
        a64_mov_ri32(c, A64_X5, JS_ATOM_HASH_MASK);
        a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
        a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr32(c, A64_X5, A64_X15, (int64_t)offsetof(JSRuntime, atom_hash_size));
        a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
        a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
        a64_ldr64(c, A64_X6, A64_X15, (int64_t)offsetof(JSRuntime, atom_hash));
        a64_add_ext64(c, A64_X6, A64_X6, A64_X4, 2);
        a64_ldr32(c, A64_X3, A64_X6, 0);
        a64_ldr64(c, A64_X7, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
        tb_bind_label(c, sym_at_lp);
        a64_cbz_lbl(c, 0, A64_X3, miss_lbl);
        a64_add_ext64(c, A64_X6, A64_X7, A64_X3, 3);
        a64_ldr64(c, A64_X6, A64_X6, 0);
        a64_cmp_rr(c, 1, A64_X6, A64_X9);
        a64_b_cond_lbl(c, A64_CC_EQ, sym_at_ok);
        a64_ldr32(c, A64_X3, A64_X6, (int64_t)offsetof(JSString, hash_next));
        a64_b_lbl(c, sym_at_lp);

        tb_bind_label(c, sym_at_ok);
        a64_tbnz_lbl(c, A64_X3, 31, miss_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
        if (!mcache) {
            a64_b_lbl(c, sm_cold);
        } else {
            a64_lsr_ri(c, 1, A64_X12, A64_X10, 5);
            a64_mov_ri32(c, A64_X13, (int32_t)0x9e3779b1u);
            a64_mul_rr(c, 0, A64_X13, A64_X13, A64_X3);
            a64_eor_rr(c, 0, A64_X12, A64_X12, A64_X13);
            a64_mov_ri32(c, A64_X13, (int32_t)(TJIT_MEGA_CACHE_SIZE - 4u));
            a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)mcache);
            a64_addsub_sreg(c, 1, 0, 0, A64_X12, A64_X14, A64_X12, 0, 5);

            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_w1);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, sm_hit);

            tb_bind_label(c, sm_w1);
            a64_add_ri(c, 1, A64_X12, A64_X12, 32);
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_w2);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, sm_hit);

            tb_bind_label(c, sm_w2);
            a64_add_ri(c, 1, A64_X12, A64_X12, 32);
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_w3);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, sm_hit);

            tb_bind_label(c, sm_w3);
            a64_add_ri(c, 1, A64_X12, A64_X12, 32);
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, shape));
            a64_cmp_rr(c, 1, A64_X14, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, sm_cold);
            a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, atom));
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, sm_cold);

            tb_bind_label(c, sm_hit);
            a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(TJitMegaEntry, slot));
            a64_ldrh(c, A64_X14, A64_X12, (int64_t)offsetof(TJitMegaEntry, prs_off4));
            a64_cmp_ri(c, 0, A64_X14, (int64_t)TJIT_MEGA_KIND_PROTO);
            a64_b_cond_lbl(c, A64_CC_HS, sm_pu);

            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X13, A64_X15);
            a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
            a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X13);
            a64_add_rr(c, 1, A64_X15, A64_X15, A64_X13);
            a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
            a64_cmp_rr(c, 1, A64_X14, A64_X15);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_add_ext64(c, A64_X15, A64_X10, A64_X14, 2);
            a64_ldr32(c, A64_X5, A64_X15, 4);
            a64_cmp_rr(c, 0, A64_X5, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr32(c, A64_X5, A64_X15, 0);
            a64_lsr_ri(c, 0, A64_X5, A64_X5, 26);
            a64_mov_ri32(c, A64_X6, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X15, A64_X15, A64_X13, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_b_lbl(c, commit_all);

            tb_bind_label(c, sm_pu);
            {
                int32_t sm_exo_ok = tb_new_label(c), sm_unset = tb_new_label(c);
                a64_ldrb(c, A64_X5, A64_X8, (int64_t)exo_off);
                a64_mov_ri32(c, A64_X6, exo_mask);
                a64_tst_rr(c, 0, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_EQ, sm_exo_ok);
                a64_tbnz_lbl(c, A64_X3, 31, miss_lbl);
                a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, sm_exo_ok);
                a64_sub_ri(c, 0, A64_X5, A64_X5, JS_CLASS_UINT8C_ARRAY);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
                a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
                a64_ldr64(c, A64_X5, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr32(c, A64_X6, A64_X5, (int64_t)offsetof(JSRuntime, atom_size));
                a64_cmp_rr(c, 0, A64_X3, A64_X6);
                a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
                a64_ldr64(c, A64_X5, A64_X5, (int64_t)offsetof(JSRuntime, atom_array));
                a64_add_ext64(c, A64_X5, A64_X5, A64_X3, 3);
                a64_ldr64(c, A64_X5, A64_X5, 0);
                a64_cbz_lbl(c, 1, A64_X5, miss_lbl);
                a64_tbnz_lbl(c, A64_X5, 0, miss_lbl);
                a64_ldr32(c, A64_X6, A64_X5, 0);
                a64_cmp_ri(c, 0, A64_X6, 0);
                a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
                a64_ldrb(c, A64_X6, A64_X5, (int64_t)sizeof(JSString));
                a64_cmp_ri(c, 0, A64_X6, '_');
                a64_b_cond_lbl(c, A64_CC_EQ, sm_exo_ok);
                a64_sub_ri(c, 0, A64_X6, A64_X6, 'a');
                a64_cmp_ri(c, 0, A64_X6, 25);
                a64_b_cond_lbl(c, A64_CC_HI, miss_lbl);
                tb_bind_label(c, sm_exo_ok);

                a64_ldr64(c, A64_X5, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X5, A64_X5, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
                a64_cbz_lbl(c, 1, A64_X5, miss_lbl);
                a64_ldr64(c, A64_X6, A64_X12, (int64_t)offsetof(TJitMegaEntry, epoch));
                a64_cmp_rr(c, 1, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
                a64_cmp_ri(c, 0, A64_X14, (int64_t)TJIT_MEGA_KIND_UNSET);
                a64_b_cond_lbl(c, A64_CC_EQ, sm_unset);
                a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(TJitMegaEntry, holder));
                a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSObject, prop));
                a64_add_ext64(c, A64_X15, A64_X15, A64_X13, 4);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
                a64_b_lbl(c, commit_all);

                tb_bind_label(c, sm_unset);
                a64_movz(c, 1, A64_X0, 0, 0);
                a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
                a64_b_lbl(c, commit_all);
            }
        }

        tb_bind_label(c, sm_cold);
        a64_sub_ri(c, 1, A64_SP, A64_SP, 48);
        a64_stp64(c, A64_X8, A64_X9, A64_SP, 0);
        a64_str64(c, A64_X30, A64_SP, 16);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X8);
        a64_mov_rr(c, 0, A64_X2, A64_X3);
        a64_movz(c, 1, A64_X3, 0, 0);
        a64_movz(c, 0, A64_X4, 0, 0);
        a64_add_ri(c, 1, A64_X5, A64_SP, 32);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_portable_mega_bric_get);
        a64_ldp64(c, A64_X8, A64_X9, A64_SP, 0);
        a64_ldr64(c, A64_X30, A64_SP, 16);
        a64_cbnz_lbl(c, 0, A64_X0, sm_cold_miss);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, 32);
        a64_add_ri(c, 1, A64_SP, A64_SP, 48);
        a64_b_lbl(c, commit_all);

        tb_bind_label(c, sm_cold_miss);
        a64_add_ri(c, 1, A64_SP, A64_SP, 48);
        a64_b_lbl(c, miss_lbl);
    }

    int32_t sbi_chk_obj = tb_new_label(c);
    tb_bind_label(c, try_sbi);
    a64_cbz_lbl(c, 0, A64_X1, dict_int_try); /* JS_TAG_INT == 0 */
    a64_cmp_ri(c, 0, A64_X1, JS_TAG_SHORT_BIG_INT);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    tb_bind_label(c, sbi_chk_obj);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
    a64_cmn_ri(c, 0, A64_X1, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_b_lbl(c, call_c);

    /* Pure-ASM AArch64 dict-int probe for sparse JS_CLASS_ARRAY (!fast_array) & plain JS_CLASS_OBJECT */
    tb_bind_label(c, dict_int_try);
    {
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t di_cls_ok = tb_new_label(c);
        a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
        a64_cmn_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        if (!is_el2) {
            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LE, call_c);
        }
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_fast_arr_off);
        a64_mov_ri32(c, A64_X6, bf->obj_fast_arr_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldrh(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, di_cls_ok);
        a64_cmp_ri(c, 0, A64_X4, JS_CLASS_OBJECT);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X6, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        tb_bind_label(c, di_cls_ok);
        a64_mov_rr(c, 0, A64_X5, A64_X9); /* W5 = int32 key */
        a64_tbnz_lbl(c, A64_X5, 31, call_c);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, call_c);
        a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_cbz_lbl(c, 0, A64_X11, call_c);
        a64_mov_ri32(c, A64_X9, (int32_t)0x80000000u);
        a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X5);
        a64_add_ri(c, 0, A64_X11, A64_X11, 1);
        a64_clz64(c, A64_X13, A64_X11);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_mov_ri64(c, A64_X12, 0x61c8864680b583ebULL);
        a64_mul_rr(c, 1, A64_X12, A64_X12, A64_X9);
        a64_lsrv64(c, A64_X12, A64_X12, A64_X13);
        a64_add_ri(c, 1, A64_X14, A64_X10, (int64_t)offsetof(JSShape, hash_table));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X11, 2);
        a64_add_ri(c, 1, A64_X12, A64_X12, 1);
        a64_addsub_sreg(c, 1, 1, 0, A64_X15, A64_X14, A64_X12, 0, 2);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_cbz_lbl(c, 0, A64_X12, call_c);
        a64_mov_ri32(c, A64_X11, 0x03ffffff);
        int32_t di_lp = tb_new_label(c), di_nxt = tb_new_label(c);
        tb_bind_label(c, di_lp);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_add_ext64(c, A64_X15, A64_X14, A64_X12, 3);
        a64_ldr32(c, A64_X13, A64_X15, 4);
        a64_cmp_rr(c, 0, A64_X13, A64_X9);
        a64_b_cond_lbl(c, A64_CC_NE, di_nxt);
        a64_ldr32(c, A64_X13, A64_X15, 0);
        a64_lsr_ri(c, 0, A64_X13, A64_X13, 26);
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK);
        a64_tst_rr(c, 0, A64_X13, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
        a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
        if (is_el2) {
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
        } else {
            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
            a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        }
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
        tb_bind_label(c, di_nxt);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X11);
        a64_cbnz_lbl(c, 0, A64_X12, di_lp);
    }

    tb_bind_label(c, call_c);
    a64_sub_ri(c, 1, A64_SP, A64_SP, 16);
    a64_str64(c, A64_X30, A64_SP, 0);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_SP);
    a64_mov_ri32(c, A64_X2, is_el2);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_str_key_at0_ex);
    a64_ldr64(c, A64_X30, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, 16);
    a64_cbnz_lbl(c, 0, A64_X0, miss_lbl);
    if (!is_el2)
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx =
        tjit_arena_publish_stub(jrt, &buf, is_el2 ? "a64_get_el2_stub" : "a64_str_key_get_stub");
    tb_free(&buf);
    if (rx) {
        if (is_el2)
            jrt->a64_get_el2_stub = rx;
        else
            jrt->a64_str_key_get_stub = rx;
    }
    return rx;
}

static __maybe_unused uint8_t *tjit_a64_ensure_str_key_get_stub(TJitRuntime *jrt)
{
    return tjit_a64_build_str_key_get_stub_common(jrt, 0);
}

static __maybe_unused uint8_t *tjit_a64_ensure_get_el2_stub(TJitRuntime *jrt)
{
    return tjit_a64_build_str_key_get_stub_common(jrt, 1);
}

/* Pure-ASM AArch64 OP_in fast stub (interned String & Symbol OWN + UNSET via istr_cache):
 * Inputs:  X20 = JSContext *ctx, X21 = sp ([X21-32] = key, [X21-16] = obj)
 * Clobbers: X0..X15 only (preserves X19..X28 & D8..D15; never touches var_buf/arg_buf)
 * Outputs: W0 = 0 on hit (decrefs key & obj, writes JS_TRUE/JS_FALSE at [X21-32], X21 -= 16)
 *          W0 = 1 on miss (zero side effects; caller falls back to tjit_slow_in) */
static __maybe_unused uint8_t *tjit_a64_ensure_in_fast_stub(TJitRuntime *jrt)
{
#ifdef QJS_PROPERTY_IC
    if (!jrt)
        return NULL;
    if (jrt->in_fast_stub)
        return jrt->in_fast_stub;
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    if (!icache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t unset_lbl = tb_new_label(c);
    int32_t try_sym = tb_new_label(c);
    int32_t key_ok = tb_new_label(c);
    int32_t have_ksh = tb_new_label(c);
    const int64_t ht_off4_p1 = (int64_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    const int32_t oproto_off = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;

    JSString ds_mask, ds_val;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    uint32_t at_mask = 0, at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);

    a64_bti_c(c);
    /* Validate obj ([SP-16]) is JS_TAG_OBJECT, !is_exotic, RC > 1 */
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -16);
    a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrb(c, A64_X4, A64_X8, (int64_t)exo_o);
    a64_mov_ri32(c, A64_X5, exo_m);
    a64_tst_rr(c, 0, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);

    /* Validate key ([SP-32]) is interned JS_TAG_STRING (RC > 1) or JS_TAG_SYMBOL (RC > 1) */
    a64_ldp_jsval(c, A64_X9, A64_X1, A64_TJIT_SP, -32);
    a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
    a64_cmp_rr(c, 0, A64_X1, A64_X4);
    a64_b_cond_lbl(c, A64_CC_NE, try_sym);
    a64_ldr32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
    a64_ldr32(c, A64_X4, A64_X9, 4);
    a64_mov_ri32(c, A64_X5, (int32_t)at_mask);
    a64_and_rr(c, 0, A64_X4, A64_X4, A64_X5);
    a64_mov_ri32(c, A64_X5, (int32_t)at_val);
    a64_cmp_rr(c, 0, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_b_lbl(c, key_ok);

    tb_bind_label(c, try_sym);
    a64_mov_ri32(c, A64_X4, JS_TAG_SYMBOL);
    a64_cmp_rr(c, 0, A64_X1, A64_X4);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);

    tb_bind_label(c, key_ok);
    /* X10 = sh = p->shape; normalize empty Object.prototype shape to (Object.prototype | 1) in X3 */
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
    a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
    a64_mov_rr(c, 1, A64_X3, A64_X10);
    a64_ldr32(c, A64_X7, A64_X10, (int64_t)offsetof(JSShape, prop_count));
    a64_cbnz_lbl(c, 0, A64_X7, have_ksh);
    a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
    a64_cbz_lbl(c, 1, A64_X4, have_ksh);
    a64_ldp_jsval(c, A64_X4, A64_X5, A64_X4, oproto_off);
    a64_cmn_ri(c, 0, A64_X5, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, have_ksh);
    a64_ldr64(c, A64_X5, A64_X10, (int64_t)offsetof(JSShape, proto));
    a64_cmp_rr(c, 1, A64_X5, A64_X4);
    a64_b_cond_lbl(c, A64_CC_NE, have_ksh);
    a64_add_ri(c, 1, A64_X3, A64_X4, 1);

    tb_bind_label(c, have_ksh);
    /* Probe istr_cache[((ksh >> 5) ^ (key >> 4)) & (TJIT_ISTR_CACHE_SIZE - 1)] */
    a64_lsr_ri(c, 1, A64_X11, A64_X3, 5);
    a64_lsr_ri(c, 1, A64_X12, A64_X9, 4);
    a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
    a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
    a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
    a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);

    a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
    a64_cmp_rr(c, 1, A64_X11, A64_X3);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
    a64_cmp_rr(c, 1, A64_X11, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
    a64_cbz_lbl(c, 0, A64_X14, miss_lbl);
    if (jrt->owner_rt)
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
    a64_cmp_rr(c, 0, A64_X14, A64_X4);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
    a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
    a64_ldr64(c, A64_X4, A64_X4, 0);
    a64_cmp_rr(c, 1, A64_X4, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* X12 = slot; W7 still holds sh->prop_count */
    a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
    a64_cmn_ri(c, 0, A64_X12, 2); /* TJIT_ISTR_SLOT_UNSET == 0xFFFFFFFEu */
    a64_b_cond_lbl(c, A64_CC_EQ, unset_lbl);
    a64_cmp_rr(c, 0, A64_X12, A64_X7);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
    a64_ldr32(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
    a64_cmp_rr(c, 0, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_add_rr(c, 1, A64_X4, A64_X4, A64_X12);
    a64_add_rr(c, 1, A64_X4, A64_X4, A64_X12);
    a64_add_ri(c, 1, A64_X4, A64_X4, ht_off4_p1);
    a64_add_ext64(c, A64_X4, A64_X10, A64_X4, 2);
    a64_ldr32(c, A64_X5, A64_X4, 4);
    a64_cmp_rr(c, 0, A64_X5, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* OWN property hit -> decref key (X9, W6) & obj (X8, W2), push JS_TRUE, SP -= 16 */
    a64_sub_ri(c, 0, A64_X6, A64_X6, 1);
    a64_str32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
    a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_movz(c, 1, A64_X0, 1, 0);
    a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, unset_lbl);
    a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
    a64_cbz_lbl(c, 1, A64_X4, miss_lbl);
    a64_ldr64(c, A64_X5, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, mega_epoch));
    a64_cmp_rr(c, 1, A64_X4, A64_X5);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    /* UNSET hit -> decref key & obj, push JS_FALSE, SP -= 16 */
    a64_sub_ri(c, 0, A64_X6, A64_X6, 1);
    a64_str32(c, A64_X6, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
    a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_movz(c, 1, A64_X0, 0, 0);
    a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_in_fast_stub");
    tb_free(&buf);
    if (rx)
        jrt->in_fast_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_a64_ensure_for_in_next_stub(TJitRuntime *jrt)
{
#if defined(QJS_INT_TO_STRING_FAST_AVAILABLE) && !defined(FORCE_GC_AT_MALLOC)
    if (!jrt)
        return NULL;
    if (jrt->for_in_next_stub)
        return jrt->for_in_next_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t done_lbl = tb_new_label(c);
    int32_t ge10_lbl = tb_new_label(c);
    int32_t have_key_lbl = tb_new_label(c);
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

    a64_bti_c(c);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -16);
    a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrh(c, A64_X2, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X2, JS_CLASS_FOR_IN_ITERATOR);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, u.for_in_iterator));
    a64_ldrb(c, A64_X2, A64_X9, (int64_t)offsetof(JSForInIterator, is_array));
    a64_cbz_lbl(c, 0, A64_X2, miss_lbl);
    a64_ldr32(c, A64_X3, A64_X9, (int64_t)offsetof(JSForInIterator, idx));
    a64_ldr32(c, A64_X4, A64_X9, (int64_t)offsetof(JSForInIterator, array_length));
    a64_cmp_rr(c, 0, A64_X3, A64_X4);
    a64_b_cond_lbl(c, A64_CC_HS, done_lbl);
    a64_cmp_ri(c, 0, A64_X3, 100);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);
    a64_ldp_jsval(c, A64_X10, A64_X1, A64_X9, (int64_t)offsetof(JSForInIterator, obj));
    a64_cmn_ri(c, 0, A64_X1, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrh(c, A64_X2, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X2, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldrb(c, A64_X2, A64_X10, (int64_t)fa_o);
    a64_mov_ri32(c, A64_X4, (int32_t)fa_m);
    a64_tst_rr(c, 0, A64_X2, A64_X4);
    a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
    a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSObject, u.array.count));
    a64_cmp_rr(c, 0, A64_X3, A64_X4);
    a64_b_cond_lbl(c, A64_CC_HS, miss_lbl);

    if (jrt->owner_rt)
        a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        a64_ldr64(c, A64_X11, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSRuntime, fast_pools));
    a64_cbz_lbl(c, 1, A64_X11, miss_lbl);

    a64_cmp_ri(c, 0, A64_X3, 10);
    a64_b_cond_lbl(c, A64_CC_HS, ge10_lbl);
    a64_mov_ri32(c, A64_X12,
                 (int32_t)(offsetof(QJSFastValuePools, ascii_chars) + 48 * sizeof(JSString *)));
    a64_add_rr(c, 1, A64_X12, A64_X11, A64_X12);
    a64_add_ext64(c, A64_X12, A64_X12, A64_X3, 3);
    a64_ldr64(c, A64_X0, A64_X12, 0);
    a64_b_lbl(c, have_key_lbl);

    tb_bind_label(c, ge10_lbl);
    a64_sub_ri(c, 0, A64_X4, A64_X3, 10);
    a64_mov_ri32(c, A64_X12, (int32_t)offsetof(QJSFastValuePools, small_int_strings));
    a64_add_rr(c, 1, A64_X12, A64_X11, A64_X12);
    a64_add_ext64(c, A64_X12, A64_X12, A64_X4, 3);
    a64_ldr64(c, A64_X0, A64_X12, 0);

    tb_bind_label(c, have_key_lbl);
    a64_cbz_lbl(c, 1, A64_X0, miss_lbl);
    a64_ldr32(c, A64_X5, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X9, (int64_t)offsetof(JSForInIterator, idx));
    a64_mov_ri64(c, A64_X1, JS_TAG_STRING);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_mov_ri64(c, A64_X2, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_XZR, A64_X2, A64_TJIT_SP, 16);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, done_lbl);
    a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
    a64_stp_jsval(c, A64_XZR, A64_X1, A64_TJIT_SP, 0);
    a64_movz(c, 1, A64_X4, 1, 0);
    a64_mov_ri64(c, A64_X2, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X4, A64_X2, A64_TJIT_SP, 16);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_for_in_next_stub");
    tb_free(&buf);
    if (rx)
        jrt->for_in_next_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_a64_ensure_put_el_tail_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->a64_put_el_tail_stub)
        return jrt->a64_put_el_tail_stub;

    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    const int32_t ht_off4_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t call_c = tb_new_label(c), miss_lbl = tb_new_label(c);
    int32_t f32_f64 = tb_new_label(c), f32_store = tb_new_label(c);
    int32_t try_dict_put = tb_new_label(c);
    int32_t try_istr_put = icache ? tb_new_label(c) : call_c;

    a64_bti_c(c);
    a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -48);
    a64_cmn_ri(c, 0, A64_X1, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* Pure-ASM Float32Array, dict-int & Symbol/Interned-String istr_cache write fast paths */
    a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_LE, call_c);
    a64_ldp_jsval(c, A64_X5, A64_X3, A64_TJIT_SP, -32);
    a64_cbnz_lbl(c, 0, A64_X3, try_istr_put);
    a64_ldrh(c, A64_X4, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_EQ, try_dict_put);
    a64_cmp_ri(c, 0, A64_X4, JS_CLASS_OBJECT);
    a64_b_cond_lbl(c, A64_CC_EQ, try_dict_put);
    a64_cmp_ri(c, 0, A64_X4, JS_CLASS_FLOAT32_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, call_c);
    a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
    a64_cbz_lbl(c, 1, A64_X14, call_c);
    a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
    a64_cbnz_lbl(c, 0, A64_X15, call_c);
    a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSTypedArray, buffer));
    a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, u.array_buffer));
    a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSArrayBuffer, immutable));
    a64_cbnz_lbl(c, 0, A64_X15, call_c);
    a64_ldr32(c, A64_X6, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
    a64_cmp_rr(c, 0, A64_X5, A64_X6);
    a64_b_cond_lbl(c, A64_CC_HS, call_c);
    a64_uxtw(c, A64_X5, A64_X5);
    a64_ldp_jsval(c, A64_X7, A64_X6, A64_TJIT_SP, -16);
    a64_cbnz_lbl(c, 0, A64_X6, f32_f64);
    a64_scvtf_sx32(c, A64_D0, A64_X7);
    a64_b_lbl(c, f32_store);
    tb_bind_label(c, f32_f64);
    a64_cmp_ri(c, 0, A64_X6, JS_TAG_FLOAT64);
    a64_b_cond_lbl(c, A64_CC_NE, call_c);
    a64_fmov_dx(c, A64_D0, A64_X7);
    a64_fcvt_sd(c, A64_D0, A64_D0);
    tb_bind_label(c, f32_store);
    a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, u.array.u.ptr));
    a64_add_ext64(c, A64_X9, A64_X9, A64_X5, 2);
    a64_fstr32(c, A64_D0, A64_X9, 0);
    a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
    a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    /* Pure-ASM dict-int in-place write for sparse JS_CLASS_ARRAY (!fast_array) & plain JS_CLASS_OBJECT */
    tb_bind_label(c, try_dict_put);
    {
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t dp_cls_ok = tb_new_label(c);
        a64_tbnz_lbl(c, A64_X5, 31, call_c);
        a64_ldrb(c, A64_X6, A64_X8, (int64_t)bf->obj_fast_arr_off);
        a64_mov_ri32(c, A64_X7, bf->obj_fast_arr_mask);
        a64_tst_rr(c, 0, A64_X6, A64_X7);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_cmp_ri(c, 0, A64_X4, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, dp_cls_ok);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X6, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        tb_bind_label(c, dp_cls_ok);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X6, bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, call_c);
        a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_cbz_lbl(c, 0, A64_X11, call_c);
        a64_mov_ri32(c, A64_X9, (int32_t)0x80000000u);
        a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X5);
        a64_add_ri(c, 0, A64_X11, A64_X11, 1);
        a64_clz64(c, A64_X13, A64_X11);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_mov_ri64(c, A64_X12, 0x61c8864680b583ebULL);
        a64_mul_rr(c, 1, A64_X12, A64_X12, A64_X9);
        a64_lsrv64(c, A64_X12, A64_X12, A64_X13);
        a64_add_ri(c, 1, A64_X14, A64_X10, (int64_t)offsetof(JSShape, hash_table));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X11, 2);
        a64_add_ri(c, 1, A64_X12, A64_X12, 1);
        a64_addsub_sreg(c, 1, 1, 0, A64_X15, A64_X14, A64_X12, 0, 2);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_cbz_lbl(c, 0, A64_X12, call_c);
        a64_mov_ri32(c, A64_X11, 0x03ffffff);
        int32_t dp_lp = tb_new_label(c), dp_nxt = tb_new_label(c), dp_old_ok = tb_new_label(c);
        tb_bind_label(c, dp_lp);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_add_ext64(c, A64_X15, A64_X14, A64_X12, 3);
        a64_ldr32(c, A64_X13, A64_X15, 4);
        a64_cmp_rr(c, 0, A64_X13, A64_X9);
        a64_b_cond_lbl(c, A64_CC_NE, dp_nxt);
        a64_ldr32(c, A64_X13, A64_X15, 0);
        a64_lsr_ri(c, 0, A64_X13, A64_X13, 26);
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK | JS_PROP_WRITABLE);
        a64_and_rr(c, 0, A64_X13, A64_X13, A64_X10);
        a64_cmp_ri(c, 0, A64_X13, JS_PROP_WRITABLE);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_cmn_ri(c, 0, A64_X7, 9);
        a64_b_cond_lbl(c, A64_CC_LO, dp_old_ok);
        a64_cmp_rr(c, 1, A64_X6, A64_X8);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_ldr32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_LE, call_c);
        a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, dp_old_ok);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_TJIT_SP, -16);
        a64_stp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
        a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
        tb_bind_label(c, dp_nxt);
        a64_ldr32(c, A64_X12, A64_X15, 0);
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X11);
        a64_cbnz_lbl(c, 0, A64_X12, dp_lp);
    }

    /* P1b: Pure-ASM O(1) in-place JS_TAG_SYMBOL / interned JS_TAG_STRING write via istr_cache! */
    if (icache) {
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t ip_k_ok = tb_new_label(c), ip_old_ok = tb_new_label(c);
        tb_bind_label(c, try_istr_put);
        a64_mov_ri32(c, A64_X4, JS_TAG_SYMBOL);
        a64_cmp_rr(c, 0, A64_X3, A64_X4);
        a64_b_cond_lbl(c, A64_CC_EQ, ip_k_ok);
        a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
        a64_cmp_rr(c, 0, A64_X3, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);

        tb_bind_label(c, ip_k_ok);
        a64_ldr32(c, A64_X9, A64_X5, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X9, 1);
        a64_b_cond_lbl(c, A64_CC_LE, call_c);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X6, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldrb(c, A64_X4, A64_X8, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X6, bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X4, A64_X6);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, call_c);

        a64_lsr_ri(c, 1, A64_X11, A64_X10, 5);
        a64_lsr_ri(c, 1, A64_X12, A64_X5, 4);
        a64_eor_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_mov_ri32(c, A64_X12, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        a64_and_rr(c, 0, A64_X11, A64_X11, A64_X12);
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)icache);
        a64_addsub_sreg(c, 1, 0, 0, A64_X13, A64_X13, A64_X11, 0, 5);
        a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, shape));
        a64_cmp_rr(c, 1, A64_X11, A64_X10);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr64(c, A64_X11, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, str));
        a64_cmp_rr(c, 1, A64_X11, A64_X5);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, atom));
        a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr32(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_size));
        a64_cmp_rr(c, 0, A64_X14, A64_X4);
        a64_b_cond_lbl(c, A64_CC_HS, call_c);
        a64_ldr64(c, A64_X4, A64_X15, (int64_t)offsetof(JSRuntime, atom_array));
        a64_add_ext64(c, A64_X4, A64_X4, A64_X14, 3);
        a64_ldr64(c, A64_X4, A64_X4, 0);
        a64_cmp_rr(c, 1, A64_X4, A64_X5);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, slot));
        a64_ldr32(c, A64_X4, A64_X10, (int64_t)offsetof(JSShape, prop_count));
        a64_cmp_rr(c, 0, A64_X12, A64_X4);
        a64_b_cond_lbl(c, A64_CC_HS, call_c);
        a64_ldr32(c, A64_X15, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_ldr32(c, A64_X4, A64_X13, (int64_t)offsetof(TJitIStrPropEntry, hash_mask));
        a64_cmp_rr(c, 0, A64_X15, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
        a64_add_ri(c, 1, A64_X15, A64_X15, ht_off4_p1);
        a64_add_ext64(c, A64_X15, A64_X10, A64_X15, 2);
        a64_ldr32(c, A64_X4, A64_X15, 4);
        a64_cmp_rr(c, 0, A64_X4, A64_X14);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);
        a64_ldr32(c, A64_X4, A64_X15, 0);
        a64_lsr_ri(c, 0, A64_X4, A64_X4, 26);
        a64_mov_ri32(c, A64_X6, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
        a64_and_rr(c, 0, A64_X4, A64_X4, A64_X6);
        a64_cmp_ri(c, 0, A64_X4, JS_PROP_WRITABLE);
        a64_b_cond_lbl(c, A64_CC_NE, call_c);

        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X15, A64_X15, A64_X12, 4);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_cmn_ri(c, 0, A64_X7, 9);
        a64_b_cond_lbl(c, A64_CC_LO, ip_old_ok);
        a64_cmp_rr(c, 1, A64_X6, A64_X8);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_cmp_rr(c, 1, A64_X6, A64_X5);
        a64_b_cond_lbl(c, A64_CC_EQ, call_c);
        a64_ldr32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_LE, call_c);
        a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X6, A64_QJS_REF_COUNT_OFF);

        tb_bind_label(c, ip_old_ok);
        a64_ldp_jsval(c, A64_X6, A64_X7, A64_TJIT_SP, -16);
        a64_stp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
        a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
        a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
        a64_str32(c, A64_X9, A64_X5, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
        a64_movz(c, 0, A64_X0, 0, 0);
        a64_ret(c);
    }

    tb_bind_label(c, call_c);
    a64_sub_ri(c, 1, A64_SP, A64_SP, 16);
    a64_str64(c, A64_X30, A64_SP, 0);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_SP);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_put_el_fast);
    a64_ldr64(c, A64_X30, A64_SP, 0);
    a64_add_ri(c, 1, A64_SP, A64_SP, 16);
    a64_cbnz_lbl(c, 0, A64_X0, miss_lbl);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
    a64_ret(c);

    tb_bind_label(c, miss_lbl);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_put_el_tail_stub");
    tb_free(&buf);
    if (rx)
        jrt->a64_put_el_tail_stub = rx;
    return rx;
}

/* V3-V4: Shared Zero-Frame Pure-ASM Closure Allocation & Precompiled VarRef Capture Stub.
 * Inputs: X20 = JSContext *ctx, X19 = TJitState *st, X2 = const TJitClosSite *site, LR = return addr.
 * Outputs: X0 = JSObject *p (on pooled hit or cold tail-call) or NULL (fallback to tjit_slow_fclosure). */
static uint8_t *tjit_a64_ensure_fclosure_fast_stub(TJitRuntime *jrt)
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

    a64_bti_c(c);
    a64_ldrb(c, A64_X3, A64_TJIT_CTX, (int64_t)offsetof(JSContext, closure_template_mode));
    a64_mov_ri32(c, A64_X4, 5);
    a64_and_rr(c, 0, A64_X3, A64_X3, A64_X4);
    a64_cmp_ri(c, 0, A64_X3, 5);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);

    a64_ldr64(c, A64_X4, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldrb(c, A64_X3, A64_X4, (int64_t)offsetof(JSRuntime, fast_pool_ok));
    a64_cbz_lbl(c, 0, A64_X3, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X4, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
    a64_cbnz_lbl(c, 1, A64_X3, cold_lbl);
    a64_ldr64(c, A64_X5, A64_X4, (int64_t)offsetof(JSRuntime, tjit_rt));
    a64_cbz_lbl(c, 1, A64_X5, cold_lbl);

    a64_ldr64(c, A64_X6, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
    a64_cbz_lbl(c, 1, A64_X6, cold_lbl);
    a64_ldp_jsval(c, A64_X6, A64_X7, A64_X6,
                  (int32_t)(JS_CLASS_BYTECODE_FUNCTION * sizeof(JSValue)));
    a64_cmn_ri(c, 0, A64_X7, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);

    a64_ldrb(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, need_sf));
    a64_cbz_lbl(c, 0, A64_X3, sf_ok_lbl);
    a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_cbz_lbl(c, 1, A64_X8, lazy_sf_lbl);
    a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, cur_gc_obj));
    a64_cbnz_lbl(c, 1, A64_X3, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));
    a64_cbz_lbl(c, 1, A64_X3, cold_lbl);
    tb_bind_label(c, sf_have_lbl);
    a64_ldrb(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, cvc));
    a64_ldr32(c, A64_X7, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool_n));
    a64_cmp_rr(c, 0, A64_X7, A64_X3);
    a64_b_cond_lbl(c, A64_CC_LO, cold_lbl);
    tb_bind_label(c, sf_ok_lbl);

    a64_ldrb(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, has_proto));
    a64_cbnz_lbl(c, 0, A64_X3, hp_lbl);

    /* Non-prototype closure -> jrt->clos_pool */
    a64_ldr64(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, closure_template_shapes));
    a64_cbz_lbl(c, 1, A64_X7, cold_lbl);
    a64_ldr32(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, prop_count));
    a64_cmp_ri(c, 0, A64_X3, 2);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, proto));
    a64_cmp_rr(c, 1, A64_X3, A64_X6);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_tmpl_shape));
    a64_cmp_rr(c, 1, A64_X3, A64_X7);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_tmpl_ctx));
    a64_cmp_rr(c, 1, A64_X3, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_pool_n));
    a64_cbz_lbl(c, 0, A64_X9, cold_lbl);
    a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
    a64_str32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_pool_n));
    a64_add_ri(c, 1, A64_X10, A64_X5, (int64_t)offsetof(TJitRuntime, clos_pool));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
    a64_ldr64(c, A64_X0, A64_X10, 0);
    a64_mov_ri32(c, A64_X3, (int32_t)clos_flags_np);
    a64_str32(c, A64_X3, A64_X0, 16);
    a64_b_lbl(c, popped_lbl);

    /* Prototype closure -> jrt->clos_proto_pool */
    tb_bind_label(c, hp_lbl);
    a64_ldr64(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, closure_template_shapes) + 8);
    a64_cbz_lbl(c, 1, A64_X7, cold_lbl);
    a64_ldr32(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, prop_count));
    a64_cmp_ri(c, 0, A64_X3, 3);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X7, (int64_t)offsetof(JSShape, proto));
    a64_cmp_rr(c, 1, A64_X3, A64_X6);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_tmpl_shape));
    a64_cmp_rr(c, 1, A64_X3, A64_X7);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr64(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_tmpl_ctx));
    a64_cmp_rr(c, 1, A64_X3, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, cold_lbl);
    a64_ldr32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_pool_n));
    a64_cbz_lbl(c, 0, A64_X9, cold_lbl);
    a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
    a64_str32(c, A64_X9, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_pool_n));
    a64_add_ri(c, 1, A64_X10, A64_X5, (int64_t)offsetof(TJitRuntime, clos_proto_pool));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
    a64_ldr64(c, A64_X0, A64_X10, 0);
    a64_mov_ri32(c, A64_X3, (int32_t)clos_flags_hp);
    a64_str32(c, A64_X3, A64_X0, 16);
    a64_ldr32(c, A64_X3, A64_TJIT_CTX, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_TJIT_CTX, A64_QJS_REF_COUNT_OFF);
    a64_ldr64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_mov_ri32(c, A64_X3, JS_AUTOINIT_ID_PROTOTYPE);
    a64_orr_rr(c, 1, A64_X3, A64_TJIT_CTX, A64_X3);
    a64_stp64(c, A64_X3, A64_XZR, A64_X10, 32);

    tb_bind_label(c, popped_lbl);
    a64_mov_ri32(c, A64_X3, gc_byte_val);
    a64_strb(c, A64_X3, A64_X0, gc_byte_off);
    a64_mov_ri32(c, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X0, A64_QJS_REF_COUNT_OFF);
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, first_weak_ref));
    a64_ldr64(c, A64_X9, A64_X2, (int64_t)offsetof(TJitClosSite, ccb));
    a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_str64(c, A64_X9, A64_X0, (int64_t)offsetof(JSObject, u.func.function_bytecode));
    a64_str64(c, A64_XZR, A64_X0, (int64_t)offsetof(JSObject, u.func.home_object));
    a64_add_ri(c, 1, A64_X11, A64_X0, (int64_t)sizeof(JSObject)); /* X11 = var_refs */
    a64_str64(c, A64_X11, A64_X0, (int64_t)offsetof(JSObject, u.func.var_refs));

    a64_ldr64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X3, A64_X2, (int64_t)offsetof(TJitClosSite, def_argc));
    a64_mov_ri64(c, A64_X6, (uint64_t)(int64_t)JS_TAG_INT);
    a64_stp_jsval(c, A64_X3, A64_X6, A64_X10, 0);
    a64_ldr64(c, A64_X9, A64_X2, (int64_t)offsetof(TJitClosSite, nm_s));
    a64_ldr32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_mov_ri64(c, A64_X6, (uint64_t)(int64_t)JS_TAG_STRING);
    a64_stp_jsval(c, A64_X9, A64_X6, A64_X10, 16);

    /* list_add_tail(&p->header.link, &rt->gc_obj_list) */
    a64_add_ri(c, 1, A64_X6, A64_X4, (int64_t)offsetof(JSRuntime, gc_obj_list));
    a64_ldr64(c, A64_X7, A64_X6, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X6, A64_X0, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X7, A64_X0, (int64_t)offsetof(struct list_head, prev));
    a64_str64(c, A64_X0, A64_X7, (int64_t)offsetof(struct list_head, next));
    a64_str64(c, A64_X0, A64_X6, (int64_t)offsetof(struct list_head, prev));

    a64_ldrb(c, A64_X12, A64_X2, (int64_t)offsetof(TJitClosSite, cvc));
    a64_cbz_lbl(c, 0, A64_X12, done_lbl);
    a64_add_ri(c, 1, A64_X2, A64_X2, (int64_t)offsetof(TJitClosSite, caps));

    tb_bind_label(c, cap_lp);
    a64_ldrb(c, A64_X6, A64_X2, (int64_t)offsetof(TJitClosCapOp, kind));
    a64_ldrh(c, A64_X7, A64_X2, (int64_t)offsetof(TJitClosCapOp, src_idx));
    a64_cbnz_lbl(c, 0, A64_X6, loc_cap);

    /* OUTER_REF: vr = st->var_refs[src_idx], vr->ref_count++ */
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
    a64_add_ext64(c, A64_X9, A64_X9, A64_X7, 3);
    a64_ldr64(c, A64_X13, A64_X9, 0);
    a64_ldr32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(c, store_vr);

    /* LOCAL (1) or ARG (2): sf->var_refs[vri] */
    tb_bind_label(c, loc_cap);
    a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_ldrh(c, A64_X9, A64_X2, (int64_t)offsetof(TJitClosCapOp, vri));
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));
    a64_add_ext64(c, A64_X14, A64_X10, A64_X9, 3);
    a64_ldr64(c, A64_X13, A64_X14, 0);
    a64_cbz_lbl(c, 1, A64_X13, alloc_vr);
    a64_ldr32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_add_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(c, store_vr);

    tb_bind_label(c, alloc_vr);
    a64_ldr32(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool_n));
    a64_sub_ri(c, 0, A64_X3, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool_n));
    a64_add_ri(c, 1, A64_X15, A64_X5, (int64_t)offsetof(TJitRuntime, vref_pool));
    a64_add_ext64(c, A64_X15, A64_X15, A64_X3, 3);
    a64_ldr64(c, A64_X13, A64_X15, 0);
    a64_mov_ri32(c, A64_X3, 1);
    a64_str32(c, A64_X3, A64_X13, A64_QJS_REF_COUNT_OFF);
    a64_str32(c, A64_XZR, A64_X13, (int64_t)offsetof(JSVarRef, is_detached));
    a64_strh(c, A64_X9, A64_X13, (int64_t)offsetof(JSVarRef, var_ref_idx));
    a64_str64(c, A64_X8, A64_X13, (int64_t)offsetof(JSVarRef, stack_frame));
    {
        int32_t is_a = tb_new_label(c), pv_ok = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X6, 2);
        a64_b_cond_lbl(c, A64_CC_EQ, is_a);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSStackFrame, var_buf));
        a64_b_lbl(c, pv_ok);
        tb_bind_label(c, is_a);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSStackFrame, arg_buf));
        tb_bind_label(c, pv_ok);
        a64_add_ext64(c, A64_X15, A64_X15, A64_X7, 4);
        a64_str64(c, A64_X15, A64_X13, (int64_t)offsetof(JSVarRef, pvalue));
    }
    a64_str64(c, A64_X13, A64_X14, 0);

    tb_bind_label(c, store_vr);
    a64_str64(c, A64_X13, A64_X11, 0);
    a64_add_ri(c, 1, A64_X11, A64_X11, 8);
    a64_add_ri(c, 1, A64_X2, A64_X2, (int64_t)sizeof(TJitClosCapOp));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_NE, cap_lp);

    tb_bind_label(c, done_lbl);
    a64_ret(c);

    /* Pure-ASM zero-C JSStackFrame + vrefs[0..7] materialization for TJIT_FLAG_LAZY_VREFS frames
     * Preserves: A64_X2 (site), A64_X4 (rt), A64_X5 (jrt), A64_X6 (func_proto), X19..X30. */
    tb_bind_label(c, lazy_sf_lbl);
    {
        int32_t no_caller_lbl = tb_new_label(c), pc_ok_lbl = tb_new_label(c);
        int32_t ac_ok_lbl = tb_new_label(c), call_c_sf_lbl = tb_new_label(c);
        a64_ldr64(c, A64_X10, A64_TJIT_ST, 184);
        a64_cbz_lbl(c, 1, A64_X10, no_caller_lbl);
        a64_tbnz_lbl(c, A64_X10, 0, call_c_sf_lbl);
        a64_ldr64(c, A64_X11, A64_TJIT_ST, 192);
        a64_cbz_lbl(c, 1, A64_X11, no_caller_lbl);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(TJitState, sf));
        a64_cbz_lbl(c, 1, A64_X12, call_c_sf_lbl);
        a64_str64(c, A64_X11, A64_X10, (int64_t)offsetof(TJitState, pc));
        a64_add_ri(c, 1, A64_X11, A64_X11, 1);
        a64_str64(c, A64_X11, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));
        tb_bind_label(c, no_caller_lbl);

        a64_ldr64(c, A64_X7, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
        a64_cbz_lbl(c, 1, A64_X7, cold_lbl);
        a64_ldr64(c, A64_X10, A64_X7, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
        a64_cbz_lbl(c, 1, A64_X10, cold_lbl);
        a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X11, 21, cold_lbl); /* TJIT_FLAG_LAZY_VREFS == bit 21 */
        a64_ldrh(c, A64_X10, A64_X7, (int64_t)offsetof(JSFunctionBytecode, var_ref_count));
        a64_cbz_lbl(c, 0, A64_X10, cold_lbl);
        a64_cmp_ri(c, 0, A64_X10, 8);
        a64_b_cond_lbl(c, A64_CC_HI, cold_lbl);

        a64_sub_ri(c, 1, A64_X8, A64_TJIT_ST, (int64_t)sizeof(JSStackFrame));
        a64_sub_ri(c, 1, A64_X9, A64_TJIT_ST,
                   (int64_t)(sizeof(JSStackFrame) + 8 * sizeof(JSVarRef *)));
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 0);
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 16);
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 32);
        a64_stp64(c, A64_XZR, A64_XZR, A64_X9, 48);

        a64_ldr64(c, A64_X11, A64_X4, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, prev_frame));
        a64_ldp_jsval(c, A64_X11, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, func_obj));
        a64_stp_jsval(c, A64_X11, A64_X12, A64_X8, (int32_t)offsetof(JSStackFrame, cur_func));
        a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        a64_str64(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, arg_buf));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X12, A64_X8, (int64_t)offsetof(JSStackFrame, var_buf));
        a64_str64(c, A64_X9, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));

        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_cbnz_lbl(c, 1, A64_X12, pc_ok_lbl);
        a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        tb_bind_label(c, pc_ok_lbl);
        a64_str64(c, A64_X12, A64_X8, (int64_t)offsetof(JSStackFrame, cur_pc));

        a64_strh(c, A64_X10, A64_X8, (int64_t)offsetof(JSStackFrame, var_ref_count));
        a64_ldr32(c, A64_X10, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_cmp_rr(c, 1, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_EQ, ac_ok_lbl);
        a64_ldrh(c, A64_X13, A64_X7, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X13, A64_X10);
        a64_b_cond_lbl(c, A64_CC_LE, ac_ok_lbl);
        a64_mov_rr(c, 0, A64_X10, A64_X13);
        tb_bind_label(c, ac_ok_lbl);
        a64_strh(c, A64_X10, A64_X8, (int64_t)offsetof(JSStackFrame, arg_count));

        a64_ldrb(c, A64_X11, A64_X7, (int64_t)bf->fb_strict_off);
        a64_mov_ri32(c, A64_X12, (int32_t)bf->fb_strict_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_cset(c, 0, A64_X11, A64_CC_NE);
        a64_strb(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, is_strict_mode));

        a64_ldr32(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, new_target) + 8);
        a64_cmp_ri(c, 0, A64_X11, JS_TAG_UNDEFINED);
        a64_cset(c, 0, A64_X11, A64_CC_NE);
        a64_strb(c, A64_X11, A64_X8, (int64_t)offsetof(JSStackFrame, is_constructor));

        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSStackFrame, cur_sp));
        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSStackFrame, cur_gc_obj));

        a64_str64(c, A64_X8, A64_X4, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_b_lbl(c, sf_have_lbl);

        /* AF4: Materialize multi-level lazy caller/HOF chain via tjit_lazy_init_leaf_sf(st) and stay in ASM clos_pool! */
        tb_bind_label(c, call_c_sf_lbl);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -48);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_stp64(c, A64_X2, A64_X4, A64_SP, 16);
        a64_stp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldp64(c, A64_X2, A64_X4, A64_SP, 16);
        a64_ldp64(c, A64_X5, A64_X6, A64_SP, 32);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 48);
        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbz_lbl(c, 1, A64_X8, cold_lbl);
        a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, cur_gc_obj));
        a64_cbnz_lbl(c, 1, A64_X3, cold_lbl);
        a64_ldr64(c, A64_X3, A64_X8, (int64_t)offsetof(JSStackFrame, var_refs));
        a64_cbz_lbl(c, 1, A64_X3, cold_lbl);
        a64_b_lbl(c, sf_have_lbl);
    }

    tb_bind_label(c, cold_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_ST);
    a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)tjit_fast_fclosure_site_cold);
    a64_br(c, A64_IP0);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_fclosure_fast_stub");
    tb_free(&buf);
    if (rx)
        jrt->fclosure_fast_stub = rx;
    return rx;
#else
    return NULL;
#endif
}

/* AC4: Shared Pure-ASM AArch64 Non-Int32 Compare + Branch Stub (OP_lt .. OP_strict_neq)
 * Inputs:  (X0, W2) = sp[-2] (payload, tag), (X1, W3) = sp[-1] (payload, tag), X21 = sp
 * Outputs: W0 = 1 (TRUE, sp -= 32, refs dec'd), W0 = 0 (FALSE, sp -= 32, refs dec'd),
 *          W0 = -1 (slow fallback required; sp & stack untouched!)
 * 100% C-call-free: touches only X0..X15 and D0..D1; preserves X19..X30 and D8..D15! */
static __maybe_unused uint8_t *tjit_a64_ensure_cmp_br_stub(TJitRuntime *jrt, int op)
{
    int idx = op - OP_lt;
    if (!jrt || idx < 0 || idx >= 10 || idx == 4 || idx == 5)
        return NULL;
    if (jrt->a64_cmp_br_stub[idx])
        return jrt->a64_cmp_br_stub[idx];

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int is_neq = (op == OP_neq || op == OP_strict_neq);
    int32_t ret_true = tb_new_label(c), ret_false = tb_new_label(c), slow_lbl = tb_new_label(c);
    int32_t eq_true_lbl = is_neq ? ret_false : ret_true;
    int32_t eq_false_lbl = is_neq ? ret_true : ret_false;

    JSString ds_atm, ds_atv, d_km, d_kn;
    memset(&ds_atm, 0, sizeof(ds_atm));
    ds_atm.atom_type = 3;
    memset(&ds_atv, 0, sizeof(ds_atv));
    ds_atv.atom_type = JS_ATOM_TYPE_STRING;
    memset(&d_km, 0, sizeof(d_km));
    d_km.kind = 3;
    memset(&d_kn, 0, sizeof(d_kn));
    d_kn.kind = JS_STRING_KIND_NORMAL;
    uint32_t at_m = 0, at_v = 0, km_m = 0, kn_v = 0;
    memcpy(&at_m, (const uint8_t *)&ds_atm + 4, 4);
    memcpy(&at_v, (const uint8_t *)&ds_atv + 4, 4);
    memcpy(&km_m, (const uint8_t *)&d_km + 4, 4);
    memcpy(&kn_v, (const uint8_t *)&d_kn + 4, 4);

    a64_bti_c(c);
    if (op == OP_eq || op == OP_neq || op == OP_strict_eq || op == OP_strict_neq) {
        int is_strict = (op == OP_strict_eq || op == OP_strict_neq);
        int32_t try_num = tb_new_label(c), same_tag = tb_new_label(c);
        a64_cmp_rr(c, 0, A64_X2, A64_X3);
        a64_b_cond_lbl(c, A64_CC_EQ, same_tag);
        if (is_strict) {
            int32_t has_ref_d = tb_new_label(c);
            int32_t chk_b = tb_new_label(c), do_pop = tb_new_label(c), dec_b = tb_new_label(c),
                    done_d = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, try_num);
            a64_cmp_ri(c, 0, A64_X3, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, try_num);
            a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
            a64_tbnz_lbl(c, A64_X4, 31, has_ref_d);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_false_lbl);

            tb_bind_label(c, has_ref_d);
            a64_mov_ri32(c, A64_X4, JS_TAG_STRING_ROPE);
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_cmp_rr(c, 0, A64_X3, A64_X4);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_tbz_lbl(c, A64_X2, 31, chk_b);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, chk_b);
            a64_tbz_lbl(c, A64_X3, 31, do_pop);
            a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, do_pop);
            a64_tbz_lbl(c, A64_X2, 31, dec_b);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, dec_b);
            a64_tbz_lbl(c, A64_X3, 31, done_d);
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, done_d);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_false_lbl);
        } else {
            int32_t b_nu = tb_new_label(c), a_nu = tb_new_label(c);
            size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
            uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
            a64_cmp_ri(c, 0, A64_X3, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, b_nu);
            a64_cmp_ri(c, 0, A64_X3, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_EQ, b_nu);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, a_nu);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_NE, try_num);

            tb_bind_label(c, a_nu);
            {
                int32_t pop_f = tb_new_label(c);
                a64_tbz_lbl(c, A64_X3, 31, pop_f);
                if (hdda_mask) {
                    int32_t nb_o = tb_new_label(c);
                    a64_cmn_ri(c, 0, A64_X3, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, nb_o);
                    a64_ldrb(c, A64_X4, A64_X1, (int64_t)hdda_off);
                    a64_mov_ri32(c, A64_X5, hdda_mask);
                    a64_tst_rr(c, 0, A64_X4, A64_X5);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    tb_bind_label(c, nb_o);
                }
                a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X5, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
                a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, pop_f);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_false_lbl);
            }

            tb_bind_label(c, b_nu);
            {
                int32_t a_also = tb_new_label(c), pop_f2 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X2, JS_TAG_NULL);
                a64_b_cond_lbl(c, A64_CC_EQ, a_also);
                a64_cmp_ri(c, 0, A64_X2, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_EQ, a_also);
                a64_tbz_lbl(c, A64_X2, 31, pop_f2);
                if (hdda_mask) {
                    int32_t na_o = tb_new_label(c);
                    a64_cmn_ri(c, 0, A64_X2, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, na_o);
                    a64_ldrb(c, A64_X4, A64_X0, (int64_t)hdda_off);
                    a64_mov_ri32(c, A64_X5, hdda_mask);
                    a64_tst_rr(c, 0, A64_X4, A64_X5);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    tb_bind_label(c, na_o);
                }
                a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X4, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, pop_f2);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_false_lbl);
                tb_bind_label(c, a_also);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_true_lbl);
            }
        }

        tb_bind_label(c, same_tag);
        {
            /* AG3: Hot-first same-tag dispatch: STRING -> OBJECT -> UNDEFINED/NULL -> FLOAT64 -> BOOL -> SYMBOL */
            int32_t ptr_eq_chk = tb_new_label(c), ptr_diff = tb_new_label(c);
            int32_t chk_val = tb_new_label(c), always_eq = tb_new_label(c), cmp_w = tb_new_label(c),
                    do_str_eq = tb_new_label(c);
            a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_EQ, do_str_eq);
            a64_cmn_ri(c, 0, A64_X2, 1); /* JS_TAG_OBJECT */
            a64_b_cond_lbl(c, A64_CC_EQ, ptr_eq_chk);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_EQ, always_eq);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, always_eq);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, try_num);
            a64_mov_ri32(c, A64_X4, JS_TAG_SYMBOL);
            a64_cmp_rr(c, 0, A64_X2, A64_X4);
            a64_b_cond_lbl(c, A64_CC_NE, chk_val);

            tb_bind_label(c, ptr_eq_chk);
            a64_cmp_rr(c, 1, A64_X0, A64_X1);
            a64_b_cond_lbl(c, A64_CC_NE, ptr_diff);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 2);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 2);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_true_lbl);

            tb_bind_label(c, ptr_diff);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_false_lbl);

            tb_bind_label(c, chk_val);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_BOOL);
            a64_b_cond_lbl(c, A64_CC_EQ, cmp_w);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_SHORT_BIG_INT);
            a64_b_cond_lbl(c, A64_CC_NE, try_num);
            tb_bind_label(c, cmp_w);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_cmp_rr(c, 0, A64_X0, A64_X1);
            a64_b_cond_lbl(c, A64_CC_EQ, eq_true_lbl);
            a64_b_lbl(c, eq_false_lbl);

            tb_bind_label(c, always_eq);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, eq_true_lbl);

            tb_bind_label(c, do_str_eq);
            {

                int32_t s_neq = tb_new_label(c), s_eq = tb_new_label(c), s_bytes = tb_new_label(c);
                int32_t s_lp8 = tb_new_label(c), s_lp1_chk = tb_new_label(c),
                        s_lp1 = tb_new_label(c);
                a64_cmp_rr(c, 1, A64_X0, A64_X1);
                a64_b_cond_lbl(c, A64_CC_EQ, ptr_eq_chk);
                a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X4, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X5, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);

                a64_ldr32(c, A64_X6, A64_X0, 0);
                a64_ldr32(c, A64_X7, A64_X1, 0);
                a64_eor_rr(c, 0, A64_X8, A64_X6, A64_X7);
                a64_ubfm(c, 0, A64_X8, A64_X8, 0, 30);
                a64_cbnz_lbl(c, 0, A64_X8, s_neq);

                a64_ldr32(c, A64_X9, A64_X0, 4);
                a64_ldr32(c, A64_X10, A64_X1, 4);
                a64_mov_ri32(c, A64_X11, (int32_t)at_m);
                a64_mov_ri32(c, A64_X12, (int32_t)at_v);
                a64_and_rr(c, 0, A64_X8, A64_X9, A64_X11);
                a64_cmp_rr(c, 0, A64_X8, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, s_bytes);
                a64_and_rr(c, 0, A64_X8, A64_X10, A64_X11);
                a64_cmp_rr(c, 0, A64_X8, A64_X12);
                a64_b_cond_lbl(c, A64_CC_EQ, s_neq);

                tb_bind_label(c, s_bytes);
                a64_orr_rr(c, 0, A64_X8, A64_X6, A64_X7);
                a64_tbnz_lbl(c, A64_X8, 31, slow_lbl);
                a64_mov_ri32(c, A64_X11, (int32_t)km_m);
                a64_mov_ri32(c, A64_X12, (int32_t)kn_v);
                a64_and_rr(c, 0, A64_X9, A64_X9, A64_X11);
                a64_cmp_rr(c, 0, A64_X9, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_and_rr(c, 0, A64_X10, A64_X10, A64_X11);
                a64_cmp_rr(c, 0, A64_X10, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

                a64_cbz_lbl(c, 0, A64_X6, s_eq);
                a64_add_ri(c, 1, A64_X9, A64_X0, (int64_t)sizeof(JSString));
                a64_add_ri(c, 1, A64_X10, A64_X1, (int64_t)sizeof(JSString));
                tb_bind_label(c, s_lp8);
                a64_cmp_ri(c, 0, A64_X6, 8);
                a64_b_cond_lbl(c, A64_CC_LO, s_lp1_chk);
                a64_ldr64(c, A64_X11, A64_X9, 0);
                a64_ldr64(c, A64_X12, A64_X10, 0);
                a64_cmp_rr(c, 1, A64_X11, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, s_neq);
                a64_add_ri(c, 1, A64_X9, A64_X9, 8);
                a64_add_ri(c, 1, A64_X10, A64_X10, 8);
                a64_subs_ri32(c, A64_X6, A64_X6, 8);
                a64_b_cond_lbl(c, A64_CC_NE, s_lp8);
                a64_b_lbl(c, s_eq);

                tb_bind_label(c, s_lp1_chk);
                a64_cbz_lbl(c, 0, A64_X6, s_eq);
                tb_bind_label(c, s_lp1);
                a64_ldrb(c, A64_X11, A64_X9, 0);
                a64_ldrb(c, A64_X12, A64_X10, 0);
                a64_cmp_rr(c, 0, A64_X11, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, s_neq);
                a64_add_ri(c, 1, A64_X9, A64_X9, 1);
                a64_add_ri(c, 1, A64_X10, A64_X10, 1);
                a64_subs_ri32(c, A64_X6, A64_X6, 1);
                a64_b_cond_lbl(c, A64_CC_NE, s_lp1);

                tb_bind_label(c, s_eq);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
                a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_true_lbl);

                tb_bind_label(c, s_neq);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
                a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, eq_false_lbl);
            }
        }
        tb_bind_label(c, try_num);
    } else {
        uint8_t sbi_cc = (op == OP_lt)    ? A64_CC_LT
                         : (op == OP_lte) ? A64_CC_LE
                         : (op == OP_gt)  ? A64_CC_GT
                                          : A64_CC_GE;
        uint8_t str_ucc = (op == OP_lt)    ? A64_CC_LO
                          : (op == OP_lte) ? A64_CC_LS
                          : (op == OP_gt)  ? A64_CC_HI
                                           : A64_CC_HS;
        int32_t not_str_rel = tb_new_label(c), try_num_rel = tb_new_label(c);

        /* AG3: Pure-ASM 8-bit JS_STRING_KIND_NORMAL relational (<, <=, >, >=) comparison on AArch64 */
        a64_mov_ri32(c, A64_X4, JS_TAG_STRING);
        a64_cmp_rr(c, 0, A64_X2, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, not_str_rel);
        a64_cmp_rr(c, 0, A64_X3, A64_X4);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        {
            int32_t sr_diff_p = tb_new_label(c), sr_min_ok = tb_new_label(c);
            int32_t sr_lp8 = tb_new_label(c), sr_lp1_chk = tb_new_label(c),
                    sr_lp1 = tb_new_label(c);
            int32_t sr_tie = tb_new_label(c), sr_fin = tb_new_label(c);
            a64_cmp_rr(c, 1, A64_X0, A64_X1);
            a64_b_cond_lbl(c, A64_CC_NE, sr_diff_p);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 2);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 2);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_b_lbl(c, (op == OP_lte || op == OP_gte) ? ret_true : ret_false);

            tb_bind_label(c, sr_diff_p);
            a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_ldr32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);

            a64_ldr32(c, A64_X6, A64_X0, 0);
            a64_ldr32(c, A64_X7, A64_X1, 0);
            a64_orr_rr(c, 0, A64_X8, A64_X6, A64_X7);
            a64_tbnz_lbl(c, A64_X8, 31, slow_lbl);

            a64_ldr32(c, A64_X9, A64_X0, 4);
            a64_ldr32(c, A64_X10, A64_X1, 4);
            a64_mov_ri32(c, A64_X11, (int32_t)km_m);
            a64_mov_ri32(c, A64_X12, (int32_t)kn_v);
            a64_and_rr(c, 0, A64_X9, A64_X9, A64_X11);
            a64_cmp_rr(c, 0, A64_X9, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_and_rr(c, 0, A64_X10, A64_X10, A64_X11);
            a64_cmp_rr(c, 0, A64_X10, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

            a64_mov_rr(c, 0, A64_X8, A64_X6);
            a64_cmp_rr(c, 0, A64_X7, A64_X8);
            a64_b_cond_lbl(c, A64_CC_HS, sr_min_ok);
            a64_mov_rr(c, 0, A64_X8, A64_X7);
            tb_bind_label(c, sr_min_ok);
            a64_add_ri(c, 1, A64_X9, A64_X0, (int64_t)sizeof(JSString));
            a64_add_ri(c, 1, A64_X10, A64_X1, (int64_t)sizeof(JSString));

            tb_bind_label(c, sr_lp8);
            a64_cmp_ri(c, 0, A64_X8, 8);
            a64_b_cond_lbl(c, A64_CC_LO, sr_lp1_chk);
            a64_ldr64(c, A64_X11, A64_X9, 0);
            a64_ldr64(c, A64_X12, A64_X10, 0);
            a64_cmp_rr(c, 1, A64_X11, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, sr_lp1);
            a64_add_ri(c, 1, A64_X9, A64_X9, 8);
            a64_add_ri(c, 1, A64_X10, A64_X10, 8);
            a64_subs_ri32(c, A64_X8, A64_X8, 8);
            a64_b_cond_lbl(c, A64_CC_NE, sr_lp8);
            a64_b_lbl(c, sr_tie);

            tb_bind_label(c, sr_lp1_chk);
            a64_cbz_lbl(c, 0, A64_X8, sr_tie);
            tb_bind_label(c, sr_lp1);
            a64_ldrb(c, A64_X11, A64_X9, 0);
            a64_ldrb(c, A64_X12, A64_X10, 0);
            a64_cmp_rr(c, 0, A64_X11, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, sr_fin);
            a64_add_ri(c, 1, A64_X9, A64_X9, 1);
            a64_add_ri(c, 1, A64_X10, A64_X10, 1);
            a64_subs_ri32(c, A64_X8, A64_X8, 1);
            a64_b_cond_lbl(c, A64_CC_NE, sr_lp1);

            tb_bind_label(c, sr_tie);
            a64_mov_rr(c, 0, A64_X11, A64_X6);
            a64_mov_rr(c, 0, A64_X12, A64_X7);

            tb_bind_label(c, sr_fin);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X1, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            a64_cmp_rr(c, 0, A64_X11, A64_X12);
            a64_b_cond_lbl(c, str_ucc, ret_true);
            a64_b_lbl(c, ret_false);
        }

        tb_bind_label(c, not_str_rel);
        a64_cmp_ri(c, 0, A64_X2, JS_TAG_SHORT_BIG_INT);
        a64_b_cond_lbl(c, A64_CC_NE, try_num_rel);
        a64_cmp_ri(c, 0, A64_X3, JS_TAG_SHORT_BIG_INT);
        a64_b_cond_lbl(c, A64_CC_NE, try_num_rel);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
        a64_cmp_rr(c, 0, A64_X0, A64_X1);
        a64_b_cond_lbl(c, sbi_cc, ret_true);
        a64_b_lbl(c, ret_false);
        tb_bind_label(c, try_num_rel);
    }
    {
        int32_t l_nf = tb_new_label(c), chk_r = tb_new_label(c), r_nf = tb_new_label(c),
                do_fc = tb_new_label(c);
        a64_cbnz_lbl(c, 0, A64_X2, l_nf);
        a64_scvtf_dx32(c, A64_D0, A64_X0);
        a64_b_lbl(c, chk_r);
        tb_bind_label(c, l_nf);
        a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_fmov_dx(c, A64_D0, A64_X0);

        tb_bind_label(c, chk_r);
        a64_cbnz_lbl(c, 0, A64_X3, r_nf);
        a64_scvtf_dx32(c, A64_D1, A64_X1);
        a64_b_lbl(c, do_fc);
        tb_bind_label(c, r_nf);
        a64_cmp_ri(c, 0, A64_X3, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_fmov_dx(c, A64_D1, A64_X1);

        tb_bind_label(c, do_fc);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
        a64_fcmp_dd(c, A64_D0, A64_D1);
        a64_b_cond_lbl(c, A64_CC_VS, is_neq ? ret_true : ret_false);
        uint8_t fcc = (op == OP_lt)                         ? A64_CC_MI
                      : (op == OP_lte)                      ? A64_CC_LS
                      : (op == OP_gt)                       ? A64_CC_GT
                      : (op == OP_gte)                      ? A64_CC_GE
                      : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                            : A64_CC_NE;
        a64_b_cond_lbl(c, fcc, ret_true);
    }
    tb_bind_label(c, ret_false);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, ret_true);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    tb_bind_label(c, slow_lbl);
    a64_mov_ri32(c, A64_X0, -1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_cmp_br_stub");
    tb_free(&buf);
    if (rx)
        jrt->a64_cmp_br_stub[idx] = rx;
    return rx;
}
