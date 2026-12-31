/* QuickJS-Turbo x86-64 TJIT IC Stubs (Part 2: StrKey, Getter, PolyMega, In, ForIn) */
static __maybe_unused uint8_t *tjit_ensure_str_key_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->str_key_get_stub)
        return jrt->str_key_get_stub;
    uint8_t *mg_stub = tjit_ensure_mega_get_stub(jrt);
    if (!mg_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t atom_loop = tb_new_label(c);
    int32_t atom_found = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    JSString ds_mask, ds_val;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    uint32_t at_mask = 0, at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);

    int32_t sym_key_lbl = tb_new_label(c), hash_lookup_lbl = tb_new_label(c);
    int32_t sym_istr_miss_lbl = tb_new_label(c);
    JSString ds_sym, ds_gsym;
    memset(&ds_sym, 0, sizeof(ds_sym));
    ds_sym.atom_type = JS_ATOM_TYPE_SYMBOL;
    memset(&ds_gsym, 0, sizeof(ds_gsym));
    ds_gsym.atom_type = JS_ATOM_TYPE_GLOBAL_SYMBOL;
    uint32_t sym_at_val = 0, gsym_at_val = 0;
    memcpy(&sym_at_val, (const uint8_t *)&ds_sym + 4, 4);
    memcpy(&gsym_at_val, (const uint8_t *)&ds_gsym + 4, 4);
    x_arch_entry(c);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_STRING);
    x_jcc(c, X_CC_NE, sym_key_lbl);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);

    uint8_t *rec_obj_st = tjit_ensure_recycle_rc1_obj_stub(jrt);
    if (rec_obj_st && !tjit_ptr_in_arena_res(jrt, rec_obj_st))
        rec_obj_st = NULL;
    x_mov_rm(c, X_R8, X_R13, -32);  /* JSObject *obj */
    x_mov_rm(c, X_RSI, X_R13, -16); /* JSString *str */
    int32_t at0_lbl = tb_new_label(c);
    int32_t exotic_str_lbl = tb_new_label(c);
    int32_t c_at0_lbl = tb_new_label(c);
    int32_t drop_obj1_istr = tb_new_label(c);
    /* Check str->atom_type: atom_type == 0 always takes pure-ASM sk_cache (at0_lbl, including rc == 1)! */
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, (int32_t)at_mask);
    x_jcc(c, X_CC_E, at0_lbl);
    x_cmp32_ri(c, X_RDX, (int32_t)at_val);
    x_jcc(c, X_CC_NE, miss_lbl);
    /* Interned JS_ATOM_TYPE_STRING: probe 64KB zero-GC (JSShape*, JSString*) istr_cache first (OWN & UNSET in 0 calls)! */
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    size_t exo_top_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_top_m = tjit_bf_layout()->obj_exotic_mask;
    const int32_t istr_ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    int32_t interned_verified_lbl = tb_new_label(c);
    int32_t probe_istr_lbl = tb_new_label(c);
    int32_t istr_chk_digit_lbl = tb_new_label(c);
    int32_t istr_commit_lbl = tb_new_label(c);

    x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, at0_lbl);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_jmp(c, interned_verified_lbl);

    tb_bind(c, exotic_str_lbl);
    {
        /* Pure-ASM canonical 1-2 digit ASCII string index fast path for dense fast_array (`r[i]` in array for..in) */
        int32_t not_fast_arr = tb_new_label(c), arr_idx_ok = tb_new_label(c);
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

        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, not_fast_arr);
        x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
        x_jcc(c, X_CC_E, not_fast_arr);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, not_fast_arr);
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, not_fast_arr);
        x_mov32_rm(c, X_RAX, X_RSI, 0);
        x_lea(c, X_RCX, X_RAX, -1);
        x_cmp32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_A, not_fast_arr);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_and32_ri(c, X_RAX, (int32_t)km_ma);
        x_cmp32_ri(c, X_RAX, (int32_t)kn_va);
        x_jcc(c, X_CC_NE, not_fast_arr);
        x_movzx8_rm(c, X_RDX, X_RSI, (int32_t)sizeof(JSString));
        x_sub32_ri(c, X_RDX, '0');
        x_cmp32_ri(c, X_RDX, 9);
        x_jcc(c, X_CC_A, not_fast_arr);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, arr_idx_ok);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, not_fast_arr);
        x_movzx8_rm(c, X_RAX, X_RSI, (int32_t)sizeof(JSString) + 1);
        x_sub32_ri(c, X_RAX, '0');
        x_cmp32_ri(c, X_RAX, 9);
        x_jcc(c, X_CC_A, not_fast_arr);
        x_mov32_rr(c, X_R9, X_RDX);
        x_shl32_ri(c, X_RDX, 3);
        x_add32_rr(c, X_RDX, X_R9);
        x_add32_rr(c, X_RDX, X_R9);
        x_add32_rr(c, X_RDX, X_RAX);

        tb_bind(c, arr_idx_ok);
        x_cmp32_rm(c, X_RDX, X_R8, offsetof(JSObject, u.array.count));
        x_jcc(c, X_CC_AE, not_fast_arr);
        x_shl64_ri(c, X_RDX, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_RCX, X_RDX);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, not_fast_arr);
    }
    x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, c_at0_lbl);
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, (int32_t)at_mask);
    x_cmp32_ri(c, X_RDX, (int32_t)at_val);
    x_jcc(c, X_CC_NE, c_at0_lbl);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_jmp(c, istr_chk_digit_lbl);

    /* X3: Probe istr_cache FIRST for non-exotic plain objects (handles non-index digit-leading atoms + O(1) UNSET!) */
    tb_bind(c, interned_verified_lbl);
    tb_bind(c, probe_istr_lbl);
    if (icache) {
        int32_t istr_have_atom = tb_new_label(c), istr_chk_unset = tb_new_label(c);
        int32_t istr_have_ksh = tb_new_label(c);
        const int32_t oproto_off = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
        x_test8_mi(c, X_R8, (int32_t)exo_top_o, exo_top_m);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_mov_rr(c, X_R11, X_R10);
        x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, istr_have_ksh);
        x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, class_proto));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, istr_have_ksh);
        x_cmp32_mi(c, X_RCX, oproto_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, istr_have_ksh);
        x_mov_rm(c, X_RCX, X_RCX, oproto_off);
        x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RCX);
        x_jcc(c, X_CC_NE, istr_have_ksh);
        x_mov_rr(c, X_R11, X_RCX);
        x_or64_ri(c, X_R11, 1);
        tb_bind(c, istr_have_ksh);
        x_mov_rr(c, X_RCX, X_R11);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_rr(c, X_RDX, X_RSI);
        x_shr64_ri(c, X_RDX, 4);
        x_xor32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R11);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RAX, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, istr_chk_digit_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RCX, X_RCX, X_R9, 3, 0);
        x_cmp64_rr(c, X_RCX, X_RSI);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
        x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, istr_chk_unset);
        x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_ri(c, X_RCX, istr_ht_off4_plus1);
        x_shl64_ri(c, X_RCX, 2);
        x_add64_rr(c, X_RCX, X_R10);
        x_cmp32_rm(c, X_R9, X_RCX, 4);
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_test32_mi(c, X_RCX, 0, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, miss_lbl);
        x_shl64_ri(c, X_RDX, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RCX, X_RDX);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, istr_commit_lbl);

        /* X3: Direct O(1) negative UNSET hit in istr_cache (RAX = rt, RDI = ie) -> 0 calls to mega_get_stub! */
        tb_bind(c, istr_chk_unset);
        x_cmp32_ri(c, X_RDX, (int32_t)TJIT_ISTR_SLOT_UNSET);
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_mega_epoch));
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, istr_have_atom);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RAX);
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
        x_jmp(c, istr_commit_lbl);

        tb_bind(c, istr_have_atom);
        x_mov32_rr(c, X_RCX, X_R9);
        x_jmp(c, atom_found);
    }

    /* Leading ASCII digit '0'..'9' on istr_cache miss routes to C numeric/non-index classifier */
    tb_bind(c, istr_chk_digit_lbl);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_SYMBOL);
    x_jcc(c, X_CC_E, sym_istr_miss_lbl);
    x_mov32_rm(c, X_RDX, X_RSI, 0);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_LE, hash_lookup_lbl);
    x_movzx8_rm(c, X_RDX, X_RSI, (int32_t)sizeof(JSString));
    x_sub32_ri(c, X_RDX, '0');
    x_cmp32_ri(c, X_RDX, 9);
    x_jcc(c, X_CC_BE, c_at0_lbl);

    /* Resolve JSAtom index via rt->atom_hash[str->hash & (rt->atom_hash_size - 1)] */
    tb_bind(c, hash_lookup_lbl);
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_and32_ri(c, X_RAX, JS_ATOM_HASH_MASK);
    if (jrt->owner_rt)
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
    x_mov32_rm(c, X_RDX, X_RDI, offsetof(JSRuntime, atom_hash_size));
    x_sub32_ri(c, X_RDX, 1);
    x_and32_rr(c, X_RAX, X_RDX);
    x_mov_rm(c, X_RCX, X_RDI, offsetof(JSRuntime, atom_hash));
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RCX, X_RAX);
    x_mov32_rm(c, X_RCX, X_RCX, 0);
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSRuntime, atom_array));

    tb_bind(c, atom_loop);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm_idx(c, X_RAX, X_RDI, X_RCX, 3, 0);
    x_cmp64_rr(c, X_RAX, X_RSI);
    x_jcc(c, X_CC_E, atom_found);
    x_mov32_rm(c, X_RCX, X_RAX, offsetof(JSString, hash_next));
    x_jmp(c, atom_loop);

    tb_bind(c, atom_found);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_S, miss_lbl);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_sub64_ri(c, X_RSP, 8);
    x_call_stub(c, jrt, mg_stub);
    x_add64_ri(c, X_RSP, 8);
    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_jcc(c, X_CC_E, miss_lbl);

    /* Hit! Reload str from [R13 - 16]; populate istr_cache on OWN (slot=EDI), UNSET (slot=0xFFFFFFFE + mega_epoch) & PROTO (0xFFFFFFFF) */
    x_mov_rm(c, X_RSI, X_R13, -16);
    if (icache) {
        int32_t skip_istr_fill = tb_new_label(c), istr_try_unset = tb_new_label(c);
        int32_t istr_proto_fill = tb_new_label(c), istr_write_hm = tb_new_label(c);
        x_mov32_rm(c, X_RCX, X_R13, -8);
        x_add32_ri(c, X_RCX, 8); /* JS_TAG_SYMBOL(-8) -> 0, JS_TAG_STRING(-7) -> 1 */
        x_cmp32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_A, skip_istr_fill);
        x_test8_mi(c, X_R8, (int32_t)exo_top_o, exo_top_m);
        x_jcc(c, X_CC_NE, skip_istr_fill);
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_RCX, X_R10);
        x_shr64_ri(c, X_RCX, 5);
        x_cmp32_ri(c, X_R11, (int32_t)0xFFFE0000u);
        x_jcc(c, X_CC_AE, istr_try_unset);
        x_mov32_rr(c, X_R11, X_RDI);
        x_jmp(c, istr_write_hm);

        tb_bind(c, istr_try_unset);
        {
            int32_t istr_unset_ksh_ok = tb_new_label(c);
            int32_t istr_unset_chk_hashed = tb_new_label(c);
            const int32_t oproto_off2 = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
            x_cmp32_ri(c, X_R11, (int32_t)0xFFFF0000u);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
            x_jcc(c, X_CC_NE, istr_unset_chk_hashed);
            x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, class_proto));
            x_test64_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_E, istr_unset_chk_hashed);
            x_cmp32_mi(c, X_RDI, oproto_off2 + 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, istr_unset_chk_hashed);
            x_mov_rm(c, X_RDI, X_RDI, oproto_off2);
            x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RDI);
            x_jcc(c, X_CC_NE, istr_unset_chk_hashed);
            const TJitBitfieldLayout *bf_u = tjit_bf_layout();
            x_test8_mi(c, X_RDI, (int32_t)bf_u->obj_exotic_off, bf_u->obj_exotic_mask);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            x_test8_mi(c, X_RDI, (int32_t)bf_u->obj_proto_off, bf_u->obj_proto_mask);
            x_jcc(c, X_CC_E, istr_proto_fill);
            x_mov_rm(c, X_RCX, X_RDI, offsetof(JSObject, shape));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, istr_proto_fill);
            x_cmp64_mi32(c, X_RCX, offsetof(JSShape, proto), 0);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            x_mov_rr(c, X_R10, X_RDI);
            x_or64_ri(c, X_R10, 1);
            x_mov_rr(c, X_RCX, X_R10);
            x_shr64_ri(c, X_RCX, 5);
            x_jmp(c, istr_unset_ksh_ok);
            tb_bind(c, istr_unset_chk_hashed);
            x_movzx8_rm(c, X_RDI, X_R10, offsetof(JSShape, is_hashed));
            x_and32_ri(c, X_RDI, 1 | JS_IC_MEGA_CACHED | JS_IC_PROTO_WEAK);
            x_cmp32_ri(c, X_RDI, 1 | JS_IC_MEGA_CACHED);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            tb_bind(c, istr_unset_ksh_ok);
        }
        x_mov_rr(c, X_RDI, X_RSI);
        x_shr64_ri(c, X_RDI, 4);
        x_xor32_rr(c, X_RCX, X_RDI);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RCX, X_RCX, offsetof(JSRuntime, property_ic_mega_epoch));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, skip_istr_fill);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, atom), X_R9);
        x_mov32_mi32(c, X_RDI, offsetof(TJitIStrPropEntry, slot), (int32_t)TJIT_ISTR_SLOT_UNSET);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RCX);
        x_jmp(c, skip_istr_fill);

        tb_bind(c, istr_proto_fill);
        x_mov_rr(c, X_RCX, X_R10);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_ri32(c, X_R11, -1);

        tb_bind(c, istr_write_hm);
        x_mov_rr(c, X_RDI, X_RSI);
        x_shr64_ri(c, X_RDI, 4);
        x_xor32_rr(c, X_RCX, X_RDI);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        /* Avoid redundant L1 cache-line dirtying on repeated PROTO hits */
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        int32_t do_istr_wr = tb_new_label(c);
        x_jcc(c, X_CC_NE, do_istr_wr);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_jcc(c, X_CC_NE, do_istr_wr);
        x_cmp32_rm(c, X_R11, X_RDI, offsetof(TJitIStrPropEntry, slot));
        x_jcc(c, X_CC_E, skip_istr_fill);
        tb_bind(c, do_istr_wr);
        x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, atom), X_R9);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, slot), X_R11);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, hash_mask), X_RCX);
        tb_bind(c, skip_istr_fill);
    }
    tb_bind(c, istr_commit_lbl);
    x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
    x_sub64_ri(c, X_R13, 16);
    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, drop_obj1_istr);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, drop_obj1_istr);
    if (rec_obj_st) {
        int32_t obj1_c = tb_new_label(c);
        x_push(c, X_R8);
        x_mov_rr(c, X_RAX, X_R8);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_obj_st);
        x_pop(c, X_R8);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, obj1_c);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
        tb_bind(c, obj1_c);
    }
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R8);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, at0_lbl);
    {
        /* X3: Pure-ASM unified (`atom_type == 0` OR `JS_ATOM_TYPE_STRING`, NORMAL / SLICE / INDIRECT, len <= 32,
         * RC(obj) >= 1, RC(str) >= 1) sk_cache lookup! Covers sliced GraphQL / lexer tokens in ~20 instructions! */
        int32_t sl_k_lbl = tb_new_label(c), ind_k_lbl = tb_new_label(c),
                have_sbytes = tb_new_label(c);
        int32_t hash_ready = tb_new_label(c), hash_lp = tb_new_label(c), hash_xor = tb_new_label(c);
        int32_t chk_le16 = tb_new_label(c), chk_lt8 = tb_new_label(c), chk_lt4 = tb_new_label(c),
                bytes_ok = tb_new_label(c);
        int32_t neg_hit_chk = tb_new_label(c), commit_at0 = tb_new_label(c),
                drop_str1_lbl = tb_new_label(c);
        int32_t drop_obj1_at0 = tb_new_label(c), after_obj_at0 = tb_new_label(c);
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
        size_t exo_o = tjit_bf_layout()->obj_exotic_off;
        uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;

        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, exotic_str_lbl);

        /* AJ4b: Empty plain `{}` (`prop_count == 0`, `proto == Object.prototype`) short-key miss in ~12 ASM instructions! */
        {
            int32_t non_empty_obj = tb_new_label(c);
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
            x_jcc(c, X_CC_NE, non_empty_obj);
            x_mov32_rm(c, X_R9, X_RSI, 0);
            x_and32_ri(c, X_R9, 0x7fffffff);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt);
            x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitRuntime, obj_proto_min_plen));
            x_jcc(c, X_CC_AE, non_empty_obj);
            x_mov_rm(c, X_RAX, X_R10, offsetof(JSShape, proto));
            x_cmp64_rm(c, X_RAX, X_RDI, offsetof(TJitRuntime, obj_proto_min_plen_ptr));
            x_jcc(c, X_CC_NE, non_empty_obj);
            if (jrt->prop_ic_epoch_ptr) {
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
                x_mov_rm(c, X_RAX, X_RAX, 0);
            } else {
                x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
            }
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, non_empty_obj);
            x_cmp64_rm(c, X_RAX, X_RDI, offsetof(TJitRuntime, obj_proto_min_plen_epoch));
            x_jcc(c, X_CC_NE, non_empty_obj);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
            x_jmp(c, commit_at0);
            tb_bind(c, non_empty_obj);
        }

        /* Check !is_wide_char && len <= 32 in one unsigned compare (bit 31 is is_wide_char) */
        x_mov32_rm(c, X_R9, X_RSI, 0);
        x_cmp32_ri(c, X_R9, (int32_t)TJIT_SK_INLINE_MAX);
        x_jcc(c, X_CC_A, c_at0_lbl);

        /* Check (atom_type == 0 || atom_type == JS_ATOM_TYPE_STRING) and resolve sbytes into R11 */
        x_mov32_rm(c, X_RDX, X_RSI, 4);
        x_test32_ri(c, X_RDX, (int32_t)at2_m);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)km_m);
        x_cmp32_ri(c, X_RCX, (int32_t)kn_v);
        x_jcc(c, X_CC_NE, sl_k_lbl);
        x_lea(c, X_R11, X_RSI, (int32_t)sizeof(JSString));
        x_jmp(c, have_sbytes);

        tb_bind(c, sl_k_lbl);
        x_cmp32_ri(c, X_RCX, (int32_t)ks_v);
        x_jcc(c, X_CC_NE, ind_k_lbl);
        x_mov_rm(c, X_R11, X_RSI, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
        x_mov32_rm(c, X_RAX, X_R11, 4);
        x_and32_ri(c, X_RAX, (int32_t)km_m);
        x_cmp32_ri(c, X_RAX, (int32_t)kn_v);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RCX, X_RSI, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
        x_lea(c, X_R11, X_R11, (int32_t)sizeof(JSString));
        x_add64_rr(c, X_R11, X_RCX);
        x_jmp(c, have_sbytes);

        tb_bind(c, ind_k_lbl);
        x_cmp32_ri(c, X_RCX, (int32_t)ki_v);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rm(c, X_R11, X_RSI, (int32_t)sizeof(JSString));

        tb_bind(c, have_sbytes);
        /* Load cached str->hash or compute exact hash_string8(sbytes=R11, len=R9d, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK */
        x_and32_ri(c, X_RDX, JS_ATOM_HASH_MASK);
        x_jcc(c, X_CC_NE, hash_ready);
        x_mov_ri32(c, X_RDX, JS_ATOM_TYPE_STRING);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, hash_xor);
        x_mov_rr(c, X_RDI, X_R11);
        x_mov32_rr(c, X_RCX, X_R9);
        x_mov_ri32(c, X_R10, 263);
        tb_bind(c, hash_lp);
        x_imul32_rr(c, X_RDX, X_R10);
        x_movzx8_rm(c, X_RAX, X_RDI, 0);
        x_add32_rr(c, X_RDX, X_RAX);
        x_add64_ri(c, X_RDI, 1);
        x_sub32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_NE, hash_lp);
        tb_bind(c, hash_xor);
        x_mov_ri32(c, X_RAX, (int32_t)0x61c88647u);
        x_imul32_rr(c, X_RAX, X_R9);
        x_xor32_rr(c, X_RDX, X_RAX);
        x_and32_ri(c, X_RDX, JS_ATOM_HASH_MASK);
        x_mov32_rr(c, X_RAX, X_RDX);
        x_or32_rm(c, X_RAX, X_RSI, 4);
        x_mov32_mr(c, X_RSI, 4, X_RAX);

        tb_bind(c, hash_ready);
        /* Probe jrt->sk_cache[(((uintptr_t)sh >> 5) ^ h ^ (h >> 11)) & (TJIT_SK_CACHE_SIZE - 1)] (80B stride) */
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt);
        x_mov_rm(c, X_RDI, X_RDI, offsetof(TJitRuntime, sk_cache));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_RAX, X_R10);
        x_shr64_ri(c, X_RAX, 5);
        x_xor32_rr(c, X_RAX, X_RDX);
        x_mov32_rr(c, X_RCX, X_RDX);
        x_shr32_ri(c, X_RCX, 11);
        x_xor32_rr(c, X_RAX, X_RCX);
        x_and32_ri(c, X_RAX, (int32_t)(TJIT_SK_CACHE_SIZE - 1u));
        x_mov32_rr(c, X_RCX, X_RAX);
        x_shl64_ri(c, X_RAX, 6);
        x_shl64_ri(c, X_RCX, 4);
        x_add64_rr(c, X_RAX, X_RCX); /* * 80 */
        x_add64_rr(c, X_RDI, X_RAX); /* RDI = se */

        x_cmp64_mr(c, X_RDI, offsetof(TJitStrKeyEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_cmp32_rm(c, X_RDX, X_RDI, offsetof(TJitStrKeyEntry, hash));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_movzx16_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, len));
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_movzx16_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, has_inline_key));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_at0_lbl);

        /* Exact 0-OOB inline byte comparison for len in 0..32 (sbytes = R11, se = RDI) */
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, bytes_ok);
        x_mov_rr(c, X_RDX, X_R11);
        x_cmp32_ri(c, X_R9, 16);
        x_jcc(c, X_CC_BE, chk_le16);
        x_mov_rm(c, X_RCX, X_RDX, 0);
        x_cmp64_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rm(c, X_RCX, X_RDX, 8);
        x_cmp64_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) + 8);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_add64_rr(c, X_RDX, X_R9);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_mov_rm(c, X_RCX, X_RDX, -16);
        x_cmp64_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 16);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rm(c, X_RCX, X_RDX, -8);
        x_cmp64_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 8);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_jmp(c, bytes_ok);

        tb_bind(c, chk_le16);
        x_cmp32_ri(c, X_R9, 8);
        x_jcc(c, X_CC_B, chk_lt8);
        x_mov_rm(c, X_RCX, X_RDX, 0);
        x_cmp64_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_R9);
        x_mov_rm(c, X_RCX, X_RCX, -8);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_cmp64_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 8);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_jmp(c, bytes_ok);

        tb_bind(c, chk_lt8);
        x_cmp32_ri(c, X_R9, 4);
        x_jcc(c, X_CC_B, chk_lt4);
        x_mov32_rm(c, X_RCX, X_RDX, 0);
        x_cmp32_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_R9);
        x_mov32_rm(c, X_RCX, X_RCX, -4);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_cmp32_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 4);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_jmp(c, bytes_ok);

        tb_bind(c, chk_lt4);
        x_movzx8_rm(c, X_RCX, X_RDX, 0);
        x_movzx8_rm(c, X_RAX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_cmp32_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_R9);
        x_movzx8_rm(c, X_RCX, X_RCX, -1);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_movzx8_rm(c, X_RAX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 1);
        x_cmp32_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_shr32_ri(c, X_R9, 1);
        x_add64_rr(c, X_RDX, X_R9);
        x_movzx8_rm(c, X_RCX, X_RDX, 0);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_movzx8_rm(c, X_RAX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_cmp32_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);

        int32_t proto_hit_chk = tb_new_label(c);
        tb_bind(c, bytes_ok);
        x_mov32_rm(c, X_RCX, X_RDI, offsetof(TJitStrKeyEntry, slot));
        x_cmp32_ri(c, X_RCX, -1);
        x_jcc(c, X_CC_E, neg_hit_chk);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_S, proto_hit_chk);

        /* Positive hit: verify slot < sh->prop_count, prs[slot].atom == se->atom, normal data prop */
        x_cmp32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, c_at0_lbl);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_add32_ri(c, X_RAX, 1);
        x_shl64_ri(c, X_RAX, 2);
        x_add64_rr(c, X_RAX, X_R10);
        x_lea(c, X_RAX, X_RAX, (int32_t)offsetof(JSShape, hash_table));
        x_mov32_rr(c, X_RDX, X_RCX);
        x_shl64_ri(c, X_RDX, 3);
        x_add64_rr(c, X_RAX, X_RDX);
        x_mov32_rm(c, X_RDX, X_RAX, 4);
        x_cmp32_rm(c, X_RDX, X_RDI, offsetof(TJitStrKeyEntry, atom));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RDX, X_RAX, 0);
        x_shr32_ri(c, X_RDX, 26);
        x_and32_ri(c, X_RDX, JS_PROP_TMASK);
        x_jcc(c, X_CC_NE, c_at0_lbl);

        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, commit_at0);

        /* Prototype normal-data hit: verify mega_epoch and load holder->prop[slot & 0x7fffffff] */
        tb_bind(c, proto_hit_chk);
        if (jrt->prop_ic_epoch_ptr) {
            x_mov_ri64(c, X_RAX,
                       (uint64_t)(uintptr_t)((uint8_t *)jrt->prop_ic_epoch_ptr +
                                             (offsetof(JSRuntime, property_ic_mega_epoch) -
                                              offsetof(JSRuntime, property_ic_epoch))));
            x_mov_rm(c, X_RAX, X_RAX, 0);
        } else {
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_mega_epoch));
        }
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitStrKeyEntry, epoch), X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitStrKeyEntry, neg_prop_cnt));
        x_mov32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, neg_del_cnt));
        x_shl64_ri(c, X_RAX, 32);
        x_or64_rr(c, X_R9, X_RAX);
        x_and32_ri(c, X_RCX, 0x7fffffff);
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, commit_at0);

        /* Negative hit: verify epoch + neg_prop_cnt + neg_del_cnt (safe for dictionary unhashed shapes too!) */
        tb_bind(c, neg_hit_chk);
        if (jrt->prop_ic_epoch_ptr) {
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
            x_mov_rm(c, X_RAX, X_RAX, 0);
        } else {
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
        }
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitStrKeyEntry, epoch), X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
        x_cmp32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, neg_prop_cnt));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, deleted_prop_count));
        x_cmp32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, neg_del_cnt));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        {
            int32_t neg_empty_ok = tb_new_label(c);
            x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_count));
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, neg_empty_ok);
            x_sub32_ri(c, X_RCX, 1);
            x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
            x_shl64_ri(c, X_RAX, 2);
            x_add64_rr(c, X_RAX, X_R10);
            x_mov_rm_idx(c, X_RAX, X_RAX, X_RCX, 3, (int32_t)offsetof(JSShape, hash_table) + 4);
            x_shr64_ri(c, X_RAX, 32);
            x_cmp32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, atom));
            x_jcc(c, X_CC_NE, c_at0_lbl);
            tb_bind(c, neg_empty_ok);
        }
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);

        tb_bind(c, commit_at0);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_sub64_ri(c, X_R13, 16);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, drop_obj1_at0);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        tb_bind(c, after_obj_at0);
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, drop_str1_lbl);
        x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, drop_obj1_at0);
        if (rec_obj_st) {
            int32_t ao_c = tb_new_label(c);
            x_push(c, X_RSI);
            x_push(c, X_R8);
            x_sub64_ri(c, X_RSP, 8);
            x_mov_rr(c, X_RAX, X_R8);
            x_mov_rr(c, X_RDI, X_R12);
            x_call_stub(c, jrt, rec_obj_st);
            x_add64_ri(c, X_RSP, 8);
            x_pop(c, X_R8);
            x_pop(c, X_RSI);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, after_obj_at0);
            tb_bind(c, ao_c);
        }
        x_push(c, X_RSI);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rr(c, X_RSI, X_R8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        x_call_c_reg(c, X_RAX);
        x_pop(c, X_RSI);
        x_jmp(c, after_obj_at0);

        tb_bind(c, drop_str1_lbl);
        x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
        x_xor32_rr(c, X_RDX, X_RDX);
        x_sub64_ri(c, X_RSP, 8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_hybrid_drop_string1);
        x_call_c_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 8);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, c_at0_lbl);
    }
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_str_key_at0);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_sub64_ri(c, X_R13, 16);
    x_ret(c);

    int32_t try_sbi_key = tb_new_label(c);
    tb_bind(c, sym_key_lbl);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_SYMBOL);
    x_jcc(c, X_CC_NE, try_sbi_key);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R8, X_R13, -32);
    x_mov_rm(c, X_RSI, X_R13, -16);
    /* AC3: istr_commit_lbl recycles RC(R8) == 1 via drop_obj1_istr! Do not bail on RC(R8) == 1! */
    x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    if (icache) {
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_jmp(c, probe_istr_lbl);
    }
    tb_bind(c, sym_istr_miss_lbl);
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, (int32_t)at_mask);
    x_cmp32_ri(c, X_RDX, (int32_t)gsym_at_val);
    x_jcc(c, X_CC_E, hash_lookup_lbl);
    x_cmp32_ri(c, X_RDX, (int32_t)sym_at_val);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RCX, X_RSI, offsetof(JSString, hash_next));
    x_jmp(c, atom_found);

    tb_bind(c, try_sbi_key);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_SHORT_BIG_INT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_E, c_at0_lbl);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "str_key_get_stub");
    tb_free(&buf);
    jrt->str_key_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_bric_get_stub(TJitRuntime *jrt)
{
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->bric_get_stub)
        return jrt->bric_get_stub;
    uint8_t *mg_stub = tjit_ensure_mega_get_stub(jrt);
    if (!mg_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t skip_learn = tb_new_label(c), set_poly_own = tb_new_label(c);

    x_arch_entry(c);
    /* RSP % 16 == 8 on entry -> push R11 (8B) aligns RSP % 16 == 0 before call mg_stub! */
    x_push(c, X_R11);
    x_call_stub(c, jrt, mg_stub);
    x_pop(c, X_RCX); /* RCX = bric; RAX:RDX = val, R11D = kind_slot, EDI = slot */
    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_jcc(c, X_CC_E, skip_learn);
    x_cmp32_ri(c, X_R11, (int32_t)0xFFFE0000u);
    x_jcc(c, X_CC_AE, skip_learn);
    x_cmp32_ri(c, X_RDI, 65533);
    x_jcc(c, X_CC_A, skip_learn);
    x_movzx16_rm(c, X_RSI, X_RCX, offsetof(TJitBracketICSite, own_slot));
    x_cmp32_ri(c, X_RSI, 0xFFFF);
    x_jcc(c, X_CC_NE, set_poly_own);
    x_mov16_mr(c, X_RCX, offsetof(TJitBracketICSite, own_slot), X_RDI);
    x_ret(c);

    tb_bind(c, set_poly_own);
    x_cmp32_rr(c, X_RSI, X_RDI);
    x_jcc(c, X_CC_E, skip_learn);
    x_cmp32_ri(c, X_RSI, 0xFFFE);
    x_jcc(c, X_CC_E, skip_learn);
    x_mov_ri32(c, X_RSI, 0xFFFE);
    x_mov16_mr(c, X_RCX, offsetof(TJitBracketICSite, own_slot), X_RSI);

    tb_bind(c, skip_learn);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "bric_get_stub");
    tb_free(&buf);
    jrt->bric_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_getter_call_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->getter_call_stub)
        return jrt->getter_call_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t miss_lbl = tb_new_label(c);
    int32_t vrc_zero = tb_new_label(c), stack_ok = tb_new_label(c);
    int32_t init_var_loop = tb_new_label(c), init_var_done = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);
    int32_t sf_unl = tb_new_label(c), sf_done = tb_new_label(c);
    int32_t vrc_scan = tb_new_label(c), vrc_call = tb_new_label(c);
    int32_t fv_loop = tb_new_label(c), fv_next = tb_new_label(c), free_var_done = tb_new_label(c),
            free_var_c = tb_new_label(c);
    int32_t unroot_g_slow = tb_new_label(c), unroot_g_done = tb_new_label(c);
    int32_t unroot_r8_slow = tb_new_label(c), unroot_r8_done = tb_new_label(c);

    const int32_t OFF_STACK = 0; /* stack_buf[20] = 320B */
    const int32_t OFF_VAR = 320; /* var_buf[16] = 256B */
    /* [576..639] = 64B lazy var_refs[8], [640..735] = 96B reserved lazy JSStackFrame */
    const int32_t OFF_CST = 736; /* TJitState = 160B */
    const int32_t OFF_SAVE_R8 = 896;
    const int32_t OFF_SAVE_GETTER = 904;
    const int32_t OFF_CALLER_ST = 920; /* OFF_CST + 184 */
    const int32_t OFF_CALLER_PC = 928; /* OFF_CST + 192 */
    const int32_t GETTER_FRAME = 936;  /* 936 + 8 ret = 944B (16B aligned) */

    x_arch_entry(c);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, tjit_code));
    x_test64_rr(c, X_R9, X_R9);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R9, offsetof(TJitCode, flags));
    x_and32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    x_cmp32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_cmp32_ri(c, X_RDI, 16);
    x_jcc(c, X_CC_A, miss_lbl);

    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_ref_count));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, vrc_zero);
    x_cmp32_ri(c, X_RAX, 8);
    x_jcc(c, X_CC_A, miss_lbl);
    x_test32_mi(c, X_R9, offsetof(TJitCode, flags), TJIT_FLAG_LAZY_VREFS);
    x_jcc(c, X_CC_E, miss_lbl);
    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, stack_size));
    x_cmp32_ri(c, X_RAX, 20);
    x_jcc(c, X_CC_A, miss_lbl);
    x_jmp(c, stack_ok);

    tb_bind(c, vrc_zero);
    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, stack_size));
    x_cmp32_ri(c, X_RAX, 20);
    x_jcc(c, X_CC_A, miss_lbl);
    tb_bind(c, stack_ok);

    x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* Stack overflow guard */
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_lea(c, X_RDI, X_RSP, -3584 * TJIT_STACK_MARGIN_SCALE);
    x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
    x_jcc(c, X_CC_B, miss_lbl);

    /* Zero-JSStackFrame lazy protocol: record caller_st & caller_pc without calling tjit_lazy_init_leaf_sf! */
    x_lea(c, X_RCX, X_RSI, -5);
    x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
    {
        int32_t c_sf_null = tb_new_label(c);
        x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, c_sf_null);
        x_mov_mr(c, X_RDI, offsetof(JSStackFrame, cur_pc), X_RSI);
        tb_bind(c, c_sf_null);
    }

    x_sub64_ri(c, X_RSP, GETTER_FRAME);
    x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_add32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_RSP, OFF_SAVE_R8, X_R8);
    x_mov_mr(c, X_RSP, OFF_SAVE_GETTER, X_R10);
    x_mov_mr(c, X_RSP, OFF_CALLER_ST, X_RBX);
    x_mov_mr(c, X_RSP, OFF_CALLER_PC, X_RCX);

    /* Init var_buf[0..var_count-1] to JS_UNDEFINED */
    x_lea(c, X_RDI, X_RSP, OFF_VAR);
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

    /* Populate TJitState cst with lazy sf = NULL */
    x_lea(c, X_RSI, X_RSP, OFF_STACK);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, arg_buf), X_RSI);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, sp), X_RSI);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, stack_buf), X_RSI);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, argv), X_RSI);
    x_mov32_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, argc), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, pc), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, result), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, result) + 8, JS_TAG_UNDEFINED);
    x_mov32_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, exit_kind), 0);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, ctx), X_R12);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, b), X_R11);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, sf), 0);
    x_mov_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, cpool));
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, cpool), X_RAX);
    x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_refs), X_RAX);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj), X_R8);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj), X_R10);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);

    /* Direct call to getter JIT entry! */
    x_lea(c, X_RDI, X_RSP, OFF_CST);
    x_mov_rm(c, X_RAX, X_R9, offsetof(TJitCode, entry));
    x_call_reg(c, X_RAX);

    x_cmp32_mi(c, X_RSP, OFF_CST + offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
    x_jcc(c, X_CC_NE, exc_lbl);

    /* Unlink lazy sf only if materialized during getter execution */
    x_mov_rm(c, X_RSI, X_RSP, OFF_CST + offsetof(TJitState, sf));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, sf_done);
    x_movzx16_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, var_ref_count));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, sf_unl);
    x_mov_rm(c, X_RDI, X_RSI, offsetof(JSStackFrame, var_refs));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, sf_unl);
    x_lea(c, X_RAX, X_RSI, -64);
    x_cmp64_rr(c, X_RDI, X_RAX);
    x_jcc(c, X_CC_NE, vrc_call);
    tb_bind(c, vrc_scan);
    x_cmp64_mi32(c, X_RDI, 0, 0);
    x_jcc(c, X_CC_NE, vrc_call);
    x_add64_ri(c, X_RDI, 8);
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, vrc_scan);
    x_jmp(c, sf_unl);
    tb_bind(c, vrc_call);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_RSI, X_RSP, OFF_CST + offsetof(TJitState, sf));
    tb_bind(c, sf_unl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDI, X_RSI, offsetof(JSStackFrame, prev_frame));
    x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);
    tb_bind(c, sf_done);

    /* Free var_buf[0..var_count-1] */
    x_mov_rm(c, X_R11, X_RSP, OFF_CST + offsetof(TJitState, b));
    x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, free_var_done);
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
    tb_bind(c, free_var_done);

    /* Release getter (+1) */
    x_mov_rm(c, X_R10, X_RSP, OFF_SAVE_GETTER);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, unroot_g_slow);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jmp(c, unroot_g_done);
    tb_bind(c, unroot_g_slow);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R10);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    tb_bind(c, unroot_g_done);

    /* Release receiver (+1) while preserving R8 */
    x_mov_rm(c, X_R8, X_RSP, OFF_SAVE_R8);
    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, unroot_r8_slow);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jmp(c, unroot_r8_done);
    tb_bind(c, unroot_r8_slow);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_xor32_rr(c, X_R8, X_R8);
    tb_bind(c, unroot_r8_done);

    x_load_jsval(c, X_RAX, X_RCX, X_RSP, OFF_CST + offsetof(TJitState, result));
    x_mov32_rr(c, X_RDX, X_RCX);
    x_add64_ri(c, X_RSP, GETTER_FRAME);
    x_ret(c);

    tb_bind(c, free_var_c);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov32_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_jmp(c, free_var_done);

    tb_bind(c, exc_lbl);
    x_lea(c, X_RDI, X_RSP, OFF_CST);
    x_lea(c, X_RSI, X_RSP, OFF_STACK);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rm(c, X_RSI, X_RSP, OFF_SAVE_GETTER);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rm(c, X_RSI, X_RSP, OFF_SAVE_R8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_EXC_TAG);
    x_add64_ri(c, X_RSP, GETTER_FRAME);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "getter_call_stub");
    tb_free(&buf);
    jrt->getter_call_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_ic_way_ext_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ic_way_ext_stub)
        return jrt->ic_way_ext_stub;
    uint8_t *gcall_stub = tjit_ensure_getter_call_stub(jrt);
    if (!gcall_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t chk_unset = tb_new_label(c);
    int32_t chk_gfield = tb_new_label(c);
    int32_t chk_gbool = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    size_t exo_off = 0;
    uint8_t exo_mask = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        exo_off = _bf->obj_exotic_off;
        exo_mask = _bf->obj_exotic_mask;
    }
    int allow_inline_getter = js_ic_inline_getter_enabled() ? 1 : 0;

    x_arch_entry(c);
    x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* R9 = ctx->rt; verify property_ic_epoch != 0 && way->epoch == property_ic_epoch */
    x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* 1. JS_IC_PROTO */
    x_cmp32_ri(c, X_RCX, JS_IC_PROTO);
    x_jcc(c, X_CC_NE, chk_unset);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, holder));
    x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    /* 2. JS_IC_UNSET */
    tb_bind(c, chk_unset);
    x_cmp32_ri(c, X_RCX, JS_IC_UNSET);
    x_jcc(c, X_CC_NE, allow_inline_getter ? chk_gfield : miss_lbl);
    x_mov_ri32(c, X_RAX, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    if (allow_inline_getter) {
        /* 3. JS_IC_GETTER_FIELD & JS_IC_GETTER_BOOL */
        tb_bind(c, chk_gfield);
#ifdef ENABLE_DUMPS
        {
            JSRuntime drt;
            memset(&drt, 0, sizeof(drt));
            drt.dump_flags = 0xffffffu;
            size_t df_off = 0;
            uint32_t df_m = 0;
            for (size_t k = 0; k + 4 <= sizeof(drt); k += 4) {
                uint32_t w;
                memcpy(&w, (const uint8_t *)&drt + k, 4);
                if (w) {
                    df_off = k;
                    df_m = w;
                    break;
                }
            }
            if (df_m) {
                x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
                x_test32_mi(c, X_R9, (int32_t)df_off, (int32_t)df_m);
                x_jcc(c, X_CC_NE, miss_lbl);
            }
        }
#endif
        x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 2);
        x_jcc(c, X_CC_LE, miss_lbl);

        x_cmp32_ri(c, X_RCX, JS_IC_GETTER_FIELD);
        x_jcc(c, X_CC_NE, chk_gbool);
        x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);

        int32_t chk_getter = tb_new_label(c);
        int32_t have_gh = tb_new_label(c);
        int32_t try_jit_getter = tb_new_label(c);
        int32_t ret_undef_g = tb_new_label(c);
        tb_bind(c, chk_gbool);
        x_cmp32_ri(c, X_RCX, JS_IC_GETTER_BOOL);
        x_jcc(c, X_CC_NE, chk_getter);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_mov32_rm(c, X_RAX, X_R11, offsetof(JSPropertyICWay, slot));
        x_test32_rr(c, X_RAX, X_RAX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_BOOL);
        x_ret(c);

        /* 4. JS_IC_GETTER: inline 2B closure var_ref getter + shared pure-ASM getter_call_stub! */
        tb_bind(c, chk_getter);
        x_cmp32_ri(c, X_RCX, JS_IC_GETTER);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, holder));
        x_test64_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_NE, have_gh);
        x_mov_rr(c, X_R9, X_R8);
        tb_bind(c, have_gh);
        x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_mov_rm(c, X_R10, X_R9, offsetof(JSProperty, u.getset.getter));
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, ret_undef_g);
        int32_t try_ext_c_or_prop = tb_new_label(c), ext_g_exc = tb_new_label(c),
                chk_bc_len = tb_new_label(c);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_E, try_ext_c_or_prop);
        x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
        x_mov32_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, byte_code_len));
        x_cmp32_ri(c, X_RAX, 7);
        if (1) {
            /* F3-5: Pure-ASM 7B `return this.<field>` JS getter via callee's JS_IC_OWN site (0 C calls!) */
            int32_t not_7b = tb_new_label(c);
            x_jcc(c, X_CC_NE, not_7b);
#ifdef QJS_PROPERTY_IC
            x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, byte_code_buf));
            x_cmp8_mi(c, X_R9, 0, OP_push_this);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_cmp8_mi(c, X_R9, 1, OP_get_field);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_cmp8_mi(c, X_R9, 6, OP_return);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, property_ic));
            x_cmp64_ri(c, X_R9, (int32_t)JS_IC_TAG_MAX);
            x_jcc(c, X_CC_BE, try_ext_c_or_prop);
            x_cmp32_mi(c, X_R9, offsetof(JSPropertyIC, map_count), 0);
            x_jcc(c, X_CC_E, try_ext_c_or_prop);
            x_mov_rm(c, X_R9, X_R9,
                     offsetof(JSPropertyIC, map)); /* ic->map[0] (offset 1 >> 2 == 0) */
            x_cmp64_ri(c, X_R9, 8);
            x_jcc(c, X_CC_BE, try_ext_c_or_prop);
            x_test32_ri(c, X_R9, 3);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, shape));
            x_cmp64_mr(c, X_R9, offsetof(JSPropertyICSite, primary.shape), X_RCX);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_cmp32_mi(c, X_R9, offsetof(JSPropertyICSite, primary.kind), JS_IC_OWN);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov32_rm(c, X_RCX, X_R9, offsetof(JSPropertyICSite, primary.slot));
            x_shl64_ri(c, X_RCX, 4);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_add64_rr(c, X_R9, X_RCX);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
            x_ret(c);
#else
            x_jmp(c, try_ext_c_or_prop);
#endif
            tb_bind(c, not_7b);
        }
        x_cmp32_ri(c, X_RAX, 9);
        x_jcc(c, X_CC_E, try_ext_c_or_prop);
        x_jmp(c, chk_bc_len);

        tb_bind(c, try_ext_c_or_prop);
        /* Save R8 (receiver), RSI (caller pc+5), R10 (gfn) + 16B JSValue out slot: 40B -> RSP 16B-aligned! */
        x_sub64_ri(c, X_RSP, 40);
        x_mov_mr(c, X_RSP, 16, X_R8);
        x_mov_mr(c, X_RSP, 24, X_RSI);
        x_mov_mr(c, X_RSP, 32, X_R10);
        /* Pass (RBX=st, RSI=caller pc+5, RDX=recv, RCX=gfn, R8=out_res); lazy sf init happens only inside opaque C getters */
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_rr(c, X_RDX, X_R8);
        x_mov_rr(c, X_RCX, X_R10);
        x_mov_rr(c, X_R8, X_RSP);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_ext_getter);
        x_call_c_reg(c, X_RAX);
        x_mov_rm(c, X_R8, X_RSP, 16);
        x_mov_rm(c, X_RSI, X_RSP, 24);
        x_mov_rm(c, X_R10, X_RSP, 32);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_G, ext_g_exc);
        if (1) {
            int32_t ext_g_miss = tb_new_label(c);
            x_jcc(c, X_CC_S, ext_g_miss);
            x_load_jsval(c, X_RAX, X_RDX, X_RSP, 0);
            x_add64_ri(c, X_RSP, 40);
            x_ret(c);
            tb_bind(c, ext_g_exc);
            x_add64_ri(c, X_RSP, 40);
            x_mov_ri32(c, X_RDX, TJIT_MEGA_EXC_TAG);
            x_ret(c);
            tb_bind(c, ext_g_miss);
            x_add64_ri(c, X_RSP, 40);
            x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
            x_jcc(c, X_CC_NE, miss_lbl);
            x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
            x_jmp(c, try_jit_getter);
        }

        /* B1: 2-byte Rollup/ESM closure export getter (OP_get_var_ref0..3 + OP_return) -> 0-frame load! */
        tb_bind(c, chk_bc_len);
        x_cmp32_mi(c, X_R11, offsetof(JSFunctionBytecode, byte_code_len), 2);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, byte_code_buf));
        x_movzx16_rm(c, X_RAX, X_R9, 0);
        x_mov32_rr(c, X_RCX, X_RAX);
        x_shr32_ri(c, X_RCX, 8);
        x_cmp32_ri(c, X_RCX, OP_return);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_and32_ri(c, X_RAX, 0xff);
        x_sub32_ri(c, X_RAX, OP_get_var_ref0);
        x_cmp32_ri(c, X_RAX, 3);
        x_jcc(c, X_CC_A, try_jit_getter);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, closure_var_count));
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_AE, try_jit_getter);
        x_mov_rm(c, X_R9, X_R10, offsetof(JSObject, u.func.var_refs));
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_R9, X_RAX);
        x_mov_rm(c, X_R9, X_R9, 0);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);

        /* B2: Delegate compiled FAST_CALL JS getter to shared getter_call_stub */
        tb_bind(c, try_jit_getter);
        x_jmp_stub(c, jrt, gcall_stub);

        tb_bind(c, ret_undef_g);
        x_mov_ri32(c, X_RAX, 0);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
        x_ret(c);
    }

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ic_way_ext_stub");
    tb_free(&buf);
    jrt->ic_way_ext_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_ic_poly_mega_get_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ic_poly_mega_get_stub)
        return jrt->ic_poly_mega_get_stub;
    uint8_t *ext_stub = tjit_ensure_ic_way_ext_stub(jrt);
    uint8_t *mg_stub = tjit_ensure_mega_get_stub(jrt);
    if (!ext_stub || !mg_stub)
        return NULL;

    size_t exo_off = 0;
    uint8_t exo_mask = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        exo_off = _bf->obj_exotic_off;
        exo_mask = _bf->obj_exotic_mask;
    }

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    _Static_assert(
        sizeof(JSPropertyICWay) == 40 && offsetof(JSPropertyICWay, slot) == 8 &&
            offsetof(JSPropertyICWay, kind) == 12 && offsetof(JSPropertyICWay, holder) == 16 &&
            offsetof(JSPropertyICWay, epoch) == 24 && offsetof(JSPropertyICWay, transition) == 32,
        "JSPropertyICWay layout invariant for Q1 MRU swap");
    int32_t sec_lp = tb_new_label(c);
    int32_t sec_hit = tb_new_label(c);
    int32_t sec_hit0 = tb_new_label(c);
    int32_t sec_hit1 = tb_new_label(c);
    int32_t sec_hit2 = tb_new_label(c);
    int32_t mru_chk = tb_new_label(c);
    int32_t mru_same_k = tb_new_label(c);
    int32_t way_non_own = tb_new_label(c);
    int32_t way_chk_unset = tb_new_label(c);
    int32_t go_ext = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);
    int32_t fast_mega = tb_new_label(c);
    int32_t chk_unhashed_mega = tb_new_label(c);
    int32_t do_mega = tb_new_label(c);
    int32_t probe_sec_ways = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rr(c, X_R9, X_RCX); /* R9d = atom across all paths */
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_NE, fast_mega);
    /* 1. Did primary.shape match (handles OWN if inline checked PROTO, plus PROTO/UNSET/GETTER)? */
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
    x_jcc(c, X_CC_E, sec_hit);

    /* 2. P3: Unroll secondary[0..2] with zero extra branches for 2..4-way sites, then probe O(1) homomorphic
     * own slot in RDI (preserving RSI = after_pc!) before 5..16-way sec_lp (dead 175B PM4 removed)! */
    int32_t chk_c01_mega = tb_new_label(c);
    x_mov_rr(c, X_RAX,
             X_R11); /* RAX preserves JSPropertyICSite* across secondary probe & unhashed mega! */
    x_movzx8_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, count));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_LE, chk_c01_mega);
    x_movzx16_rm(c, X_RDI, X_R11, TJIT_IC_HOMO_HINT_OFF);
    x_mov_rm(c, X_R11, X_R11, offsetof(JSPropertyICSite, secondary));
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, chk_unhashed_mega);

    int32_t chk_homo_unh = tb_new_label(c);
    x_cmp64_mr(c, X_R11, 0, X_R10);
    x_jcc(c, X_CC_E, sec_hit0);
    x_cmp32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_E, chk_homo_unh);

    x_cmp64_mr(c, X_R11, (int32_t)sizeof(JSPropertyICWay), X_R10);
    x_jcc(c, X_CC_E, sec_hit1);
    x_cmp32_ri(c, X_RCX, 2);
    x_jcc(c, X_CC_E, chk_homo_unh);

    x_cmp64_mr(c, X_R11, (int32_t)(2 * sizeof(JSPropertyICWay)), X_R10);
    x_jcc(c, X_CC_E, sec_hit2);
    x_sub32_ri(c, X_RCX, 3);
    x_jcc(c, X_CC_E, chk_homo_unh);
    x_add64_ri(c, X_R11, (int32_t)(3 * sizeof(JSPropertyICWay)));
    x_jmp(c, probe_sec_ways);

    tb_bind(c, chk_homo_unh);
    x_xor32_rr(c, X_RCX, X_RCX);

    tb_bind(c, probe_sec_ways);
    {
        int32_t homo_skip = tb_new_label(c);
        x_sub32_ri(c, X_RDI, 1);
        x_cmp32_ri(c, X_RDI, 254);
        x_jcc(c, X_CC_AE, homo_skip);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, homo_skip);
        x_cmp32_rm(c, X_RDI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, homo_skip);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_add64_rr(c, X_RDX, X_R10);
        x_mov_rm_idx(c, X_RDX, X_RDX, X_RDI, 3, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, homo_skip);
        x_shr64_ri(c, X_RDX, 32);
        x_cmp32_rr(c, X_RDX, X_R9);
        x_jcc(c, X_CC_NE, homo_skip);
        x_shl64_ri(c, X_RDI, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RCX, X_RDI);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);

        tb_bind(c, homo_skip);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, chk_unhashed_mega);
    }

    tb_bind(c, sec_lp);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, shape), X_R10);
    x_jcc(c, X_CC_E, sec_hit);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, sec_lp);
    x_jmp(c, chk_unhashed_mega);

    tb_bind(c, sec_hit0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_jmp(c, mru_chk);

    tb_bind(c, sec_hit1);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_mov_ri32(c, X_RDX, 1 << 6);
    x_jmp(c, mru_chk);

    tb_bind(c, sec_hit2);
    x_add64_ri(c, X_R11, (int32_t)(2 * sizeof(JSPropertyICWay)));
    x_mov_ri32(c, X_RDX, 2 << 6);

    /* Q1: Hysteresis-guarded (streak >= 8) MRU swap of secondary[0..2] <-> primary when
     * (slot, kind, holder) match identically; preserves R8, R9d(atom), R10, RSI(after_pc), R12! */
    tb_bind(c, mru_chk);
    x_mov_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_cmp64_mr(c, X_RAX, offsetof(JSPropertyICWay, slot), X_RCX);
    x_jcc(c, X_CC_NE, sec_hit);
    x_mov_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, holder));
    x_cmp64_mr(c, X_RAX, offsetof(JSPropertyICWay, holder), X_RCX);
    x_jcc(c, X_CC_NE, sec_hit);
    x_movzx8_rm(c, X_RCX, X_RAX, TJIT_IC_MRU_STREAK_OFF);
    x_mov32_rr(c, X_RDI, X_RCX);
    x_and32_ri(c, X_RDI, 0xc0);
    x_cmp32_rr(c, X_RDI, X_RDX);
    x_jcc(c, X_CC_E, mru_same_k);
    x_or32_ri(c, X_RDX, 1);
    x_mov8_mr(c, X_RAX, TJIT_IC_MRU_STREAK_OFF, X_RDX);
    x_jmp(c, sec_hit);

    tb_bind(c, mru_same_k);
    x_add32_ri(c, X_RCX, 1);
    x_mov8_mr(c, X_RAX, TJIT_IC_MRU_STREAK_OFF, X_RCX);
    x_and32_ri(c, X_RCX, 0x3f);
    x_cmp32_ri(c, X_RCX, 8);
    x_jcc(c, X_CC_B, sec_hit);
    x_mov8_mi(c, X_RAX, TJIT_IC_MRU_STREAK_OFF, 0);
    {
        static const int32_t swap_offs[3] = {
            (int32_t)offsetof(JSPropertyICWay, shape),
            (int32_t)offsetof(JSPropertyICWay, epoch),
            (int32_t)offsetof(JSPropertyICWay, transition),
        };
        for (int sq = 0; sq < 3; sq++) {
            int32_t qoff = swap_offs[sq];
            x_mov_rm(c, X_RCX, X_RAX, qoff);
            x_mov_rm(c, X_RDX, X_R11, qoff);
            x_mov_mr(c, X_RAX, qoff, X_RDX);
            x_mov_mr(c, X_R11, qoff, X_RCX);
        }
    }
    x_mov_rr(c, X_R11, X_RAX);

    tb_bind(c, sec_hit);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, kind));
    x_cmp32_ri(c, X_RCX, JS_IC_OWN);
    x_jcc(c, X_CC_NE, way_non_own);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    /* G4-3 + P1 + P2: Inline JS_IC_PROTO & JS_IC_UNSET (admits non-index JS_CLASS_ARRAY + direct epoch_ptr load) */
    tb_bind(c, way_non_own);
    x_cmp32_ri(c, X_RCX, JS_IC_PROTO);
    x_jcc(c, X_CC_NE, way_chk_unset);
    {
        int32_t wp_exo_ok = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, wp_exo_ok);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        tb_bind(c, wp_exo_ok);
    }
    if (jrt->prop_ic_epoch_ptr) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
        x_mov_rm(c, X_RAX, X_RAX, 0);
    } else {
        x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_R9, offsetof(JSRuntime, property_ic_epoch));
    }
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, holder));
    x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, way_chk_unset);
    x_cmp32_ri(c, X_RCX, JS_IC_UNSET);
    x_jcc(c, X_CC_NE, go_ext);
    {
        int32_t wu_exo_ok = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, wu_exo_ok);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        tb_bind(c, wu_exo_ok);
    }
    if (jrt->prop_ic_epoch_ptr) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
        x_mov_rm(c, X_RAX, X_RAX, 0);
    } else {
        x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_R9, offsetof(JSRuntime, property_ic_epoch));
    }
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_ri32(c, X_RAX, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    tb_bind(c, go_ext);
    x_jmp_stub(c, jrt, ext_stub);

    tb_bind(c, chk_c01_mega);
    /* Probe O(1) homomorphic own-slot hint on count<=1 unhashed dictionary shapes before full mega_get_stub! */
    {
        int32_t c01_skip = tb_new_label(c);
        x_movzx16_rm(c, X_RDI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_sub32_ri(c, X_RDI, 1);
        x_cmp32_ri(c, X_RDI, 254);
        x_jcc(c, X_CC_AE, c01_skip);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, c01_skip);
        x_cmp32_rm(c, X_RDI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, c01_skip);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_add64_rr(c, X_RDX, X_R10);
        x_mov_rm_idx(c, X_RDX, X_RDX, X_RDI, 3, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_mov_rr(c, X_RCX, X_RDX);
        x_shr64_ri(c, X_RCX, 32);
        x_cmp32_rr(c, X_RCX, X_R9);
        x_jcc(c, X_CC_NE, c01_skip);
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, c01_skip);
        x_shl64_ri(c, X_RDI, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RCX, X_RDI);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);
        tb_bind(c, c01_skip);
        x_mov_rr(c, X_RAX, X_R11);
    }
    /* Unhashed dictionary shapes & exotic Array/TypedArray non-index properties cannot install in JSPropertyICSite -> delegate to mega_get_stub! */
    tb_bind(c, chk_unhashed_mega);
    x_mov_rr(c, X_R11, X_RAX); /* restore R11 = JSPropertyICSite* */
    {
        int32_t chk_ta_mega = tb_new_label(c);
        x_test8_mi(c, X_R10, offsetof(JSShape, is_hashed), 1);
        x_jcc(c, X_CC_NE, chk_ta_mega);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, do_mega);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, chk_ta_mega);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        x_jmp(c, do_mega);

        tb_bind(c, chk_ta_mega);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, do_mega);
        x_sub32_ri(c, X_RAX, JS_CLASS_UINT8C_ARRAY);
        x_cmp32_ri(c, X_RAX, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_A, miss_lbl);
    }
    int32_t mg_tail_only = tb_new_label(c);
    int32_t mg_call_learn = tb_new_label(c);
    tb_bind(c, do_mega);
    x_mov32_rr(c, X_RCX, X_R9);
    x_jmp(c, mg_call_learn);

    tb_bind(c, fast_mega);
    {
        int32_t fm_go_mg = tb_new_label(c);
        x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_sub32_ri(c, X_RSI, 1);
        x_cmp32_ri(c, X_RSI, 254);
        x_jcc(c, X_CC_AE, fm_go_mg);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, fm_go_mg);
        x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, fm_go_mg);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, X_RDI, X_RDX);
        x_mov_rm_idx(c, X_RDX, X_RDI, X_RSI, 3, 0);
        x_mov_rr(c, X_RAX, X_RDX);
        x_shr64_ri(c, X_RAX, 32);
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_NE, fm_go_mg);
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, miss_lbl);
        x_shl64_ri(c, X_RSI, 4);
        x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RDI, X_RSI);
        x_load_jsval(c, X_RAX, X_RDX, X_RDI, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);
        tb_bind(c, fm_go_mg);
    }
    /* One-shot learning/poisoning state machine (0 -> slot+1 -> 0xFFFF):
     * once poisoned (0xFFFF) or exotic, zero-frame tail-jump directly to mega_get_stub! */
    tb_bind(c, mg_call_learn);
    {
        int32_t lrn_poison = tb_new_label(c), lrn_done = tb_new_label(c),
                lrn_chk_eq = tb_new_label(c);
        x_cmp64_ri(c, X_R11, (int32_t)JS_IC_TAG_MAX);
        x_jcc(c, X_CC_BE, mg_tail_only);
        x_test32_ri(c, X_R11, 3);
        x_jcc(c, X_CC_NE, mg_tail_only);
        x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_cmp32_ri(c, X_RSI, 0xFFFF);
        x_jcc(c, X_CC_E, mg_tail_only);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, mg_tail_only);
        /* Entry RSP % 16 == 8 -> sub 24 makes RSP % 16 == 0 before call so mg_stub sees RSP % 16 == 8! */
        x_sub64_ri(c, X_RSP, 24);
        x_mov_mr(c, X_RSP, 0, X_R11);
        x_mov_mr(c, X_RSP, 8, X_R8);
        x_call_stub(c, jrt, mg_stub);
        x_mov_rm(c, X_R8, X_RSP, 8);
        x_mov_rm(c, X_RSI, X_RSP, 0);
        x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
        x_jcc(c, X_CC_E, lrn_done);
        x_shr32_ri(c, X_R11, 16);
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, lrn_poison);
        x_cmp32_ri(c, X_RDI, 254);
        x_jcc(c, X_CC_AE, lrn_poison);
        x_add32_ri(c, X_RDI, 1);
        x_movzx16_rm(c, X_RCX, X_RSI, TJIT_IC_HOMO_HINT_OFF);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_NE, lrn_chk_eq);
        x_mov16_mr(c, X_RSI, TJIT_IC_HOMO_HINT_OFF, X_RDI);
        x_jmp(c, lrn_done);
        tb_bind(c, lrn_chk_eq);
        x_cmp32_rr(c, X_RCX, X_RDI);
        x_jcc(c, X_CC_E, lrn_done);
        tb_bind(c, lrn_poison);
        x_mov16_mi(c, X_RSI, TJIT_IC_HOMO_HINT_OFF, 0xFFFFu);
        tb_bind(c, lrn_done);
        x_add64_ri(c, X_RSP, 24);
        x_ret(c);
    }
    tb_bind(c, mg_tail_only);
    x_jmp_stub(c, jrt, mg_stub);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ic_poly_mega_get_stub");
    tb_free(&buf);
    jrt->ic_poly_mega_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_ic_poly_mega_put_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ic_poly_mega_put_stub)
        return jrt->ic_poly_mega_put_stub;
    uint8_t *pt_stub = tjit_ensure_put_trans_stub(jrt);
    uint8_t *mp_stub = tjit_ensure_mega_put_stub(jrt);
    if (!pt_stub || !mp_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t not_prim = tb_new_label(c);
    int32_t sec_lp = tb_new_label(c);
    int32_t sec_hit = tb_new_label(c);
    int32_t old_ok = tb_new_label(c);
    int32_t go_trans = tb_new_label(c);
    int32_t try_mega = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    size_t p_eo_off = 0, p_pr_off = 0;
    uint8_t p_eo_m = 0, p_pr_m = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        p_eo_off = _bf->obj_exotic_off;
        p_eo_m = _bf->obj_exotic_mask;
        p_pr_off = _bf->obj_proto_off;
        p_pr_m = _bf->obj_proto_mask;
    }
    const int32_t p_wr_mask =
        (int32_t)((uint32_t)(JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH) << 26);
    const int32_t p_wr_expect = (int32_t)((uint32_t)JS_PROP_WRITABLE << 26);
    int32_t fast_mega_put = tb_new_label(c), homo_put_store = tb_new_label(c);
    x_arch_entry(c);
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_NE, fast_mega_put);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
    x_jcc(c, X_CC_E, go_trans);

    tb_bind(c, not_prim);
    x_mov32_rr(c, X_R9, X_RCX);
    x_movzx8_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, count));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_E, miss_lbl);
    x_jcc(c, X_CC_L, try_mega);
    x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
    x_mov_rm(c, X_R11, X_R11, offsetof(JSPropertyICSite, secondary));
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, miss_lbl);
    {
        int32_t p_sec_go = tb_new_label(c);
        x_cmp32_ri(c, X_RCX, 3);
        x_jcc(c, X_CC_BE, p_sec_go);
        x_sub32_ri(c, X_RSI, 1);
        x_cmp32_ri(c, X_RSI, 254);
        x_jcc(c, X_CC_AE, p_sec_go);
        x_test8_mi(c, X_R8, (int32_t)p_eo_off, p_eo_m);
        x_jcc(c, X_CC_NE, p_sec_go);
        x_test8_mi(c, X_R8, (int32_t)p_pr_off, p_pr_m);
        x_jcc(c, X_CC_NE, p_sec_go);
        x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, p_sec_go);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, X_RDI, X_RDX);
        x_mov_rm_idx(c, X_RDX, X_RDI, X_RSI, 3, 0);
        x_mov_rr(c, X_RAX, X_RDX);
        x_shr64_ri(c, X_RAX, 32);
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_NE, p_sec_go);
        x_and32_ri(c, X_RDX, p_wr_mask);
        x_cmp32_ri(c, X_RDX, p_wr_expect);
        x_jcc(c, X_CC_E, homo_put_store);
        tb_bind(c, p_sec_go);
    }

    tb_bind(c, sec_lp);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, shape), X_R10);
    x_jcc(c, X_CC_E, sec_hit);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, sec_lp);
    x_jmp(c, miss_lbl);

    tb_bind(c, sec_hit);
    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICWay, kind), JS_IC_REPLACE);
    x_jcc(c, X_CC_NE, go_trans);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, old_ok);
    x_cmp64_rr(c, X_RAX, X_R8);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, old_ok);
    x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
    x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 32);
    x_mov_ri32(c, X_RAX, 0);
    x_ret(c);

    tb_bind(c, go_trans);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)pt_stub);
    x_jmp_reg(c, X_RAX);

    tb_bind(c, try_mega);
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov32_rr(c, X_RCX, X_R9);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mp_stub);
    x_jmp_reg(c, X_RAX);

    tb_bind(c, fast_mega_put);
    {
        int32_t fmp_go = tb_new_label(c);
        x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_sub32_ri(c, X_RSI, 1);
        x_cmp32_ri(c, X_RSI, 254);
        x_jcc(c, X_CC_AE, fmp_go);
        x_test8_mi(c, X_R8, (int32_t)p_eo_off, p_eo_m);
        x_jcc(c, X_CC_NE, fmp_go);
        x_test8_mi(c, X_R8, (int32_t)p_pr_off, p_pr_m);
        x_jcc(c, X_CC_NE, fmp_go);
        x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, fmp_go);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, X_RDI, X_RDX);
        x_mov_rm_idx(c, X_RDX, X_RDI, X_RSI, 3, 0);
        x_mov_rr(c, X_RAX, X_RDX);
        x_shr64_ri(c, X_RAX, 32);
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_NE, fmp_go);
        x_and32_ri(c, X_RDX, p_wr_mask);
        x_cmp32_ri(c, X_RDX, p_wr_expect);
        x_jcc(c, X_CC_NE, miss_lbl);
        tb_bind(c, homo_put_store);
        x_shl64_ri(c, X_RSI, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RSI);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, old_ok);
        x_cmp64_rr(c, X_RAX, X_R8);
        x_jcc(c, X_CC_E, miss_lbl);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jmp(c, old_ok);
        tb_bind(c, fmp_go);
    }
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mp_stub);
    x_jmp_reg(c, X_RAX);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ic_poly_mega_put_stub");
    tb_free(&buf);
    jrt->ic_poly_mega_put_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_str_key_put_stub(TJitRuntime *jrt)
{
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->str_key_put_stub)
        return jrt->str_key_put_stub;
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    TJitMegaTransEntry *tcache = tjit_ensure_mega_trans_cache(jrt);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t c_fast_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);
    const int32_t istr_ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
    size_t prt_o = tjit_bf_layout()->obj_proto_off;
    uint8_t prt_m = tjit_bf_layout()->obj_proto_mask;

    JSString ds_mask, ds_val;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    uint32_t at_mask = 0, at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);

    x_arch_entry(c);
    /* Inputs: R8 = JSObject *p (rc > 1), R12 = ctx, R13 = sp ([R13-48]=obj, [R13-32]=key, [R13-16]=val) */
    if (icache) {
        int32_t old_ok = tb_new_label(c);
        int32_t sym_chk_lbl = tb_new_label(c);
        int32_t probe_lbl = tb_new_label(c);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, sym_chk_lbl);
        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_test8_mi(c, X_R8, (int32_t)prt_o, prt_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSString *str */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, c_fast_lbl);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_and32_ri(c, X_RAX, (int32_t)at_mask);
        x_cmp32_ri(c, X_RAX, (int32_t)at_val);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_jmp(c, probe_lbl);

        tb_bind(c, sym_chk_lbl);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_SYMBOL);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_test8_mi(c, X_R8, (int32_t)prt_o, prt_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSAtomStruct *sym */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, c_fast_lbl);

        tb_bind(c, probe_lbl);
        /* Probe istr_cache[(sh >> 5) ^ (str >> 4)] for O(1) pure-ASM writable JS_PROP_NORMAL replace! */
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_RCX, X_R10);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_rr(c, X_RDX, X_RSI);
        x_shr64_ri(c, X_RDX, 4);
        x_xor32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RAX, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, c_fast_lbl);
        x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RAX, X_RAX, X_R9, 3, 0);
        x_cmp64_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        int32_t try_istr_trans = tb_new_label(c);
        x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
        if (tcache) {
            x_cmp32_ri(c, X_RDX, -2);
            x_jcc(c, X_CC_AE, try_istr_trans);
        }
        x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, c_fast_lbl);
        x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_ri(c, X_RCX, istr_ht_off4_plus1);
        x_shl64_ri(c, X_RCX, 2);
        x_add64_rr(c, X_RCX, X_R10);
        x_cmp32_rm(c, X_R9, X_RCX, 4);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        /* Verify (flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) == JS_PROP_WRITABLE */
        x_mov32_rm(c, X_RAX, X_RCX, 0);
        x_shr32_ri(c, X_RAX, 26);
        x_and32_ri(c, X_RAX, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
        x_cmp32_ri(c, X_RAX, JS_PROP_WRITABLE);
        x_jcc(c, X_CC_NE, c_fast_lbl);

        x_shl64_ri(c, X_RDX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RDX);
        x_load_jsval(c, X_RAX, X_RCX, X_R9, 0);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_NS, old_ok);
        x_cmp64_rr(c, X_RAX, X_R8);
        x_jcc(c, X_CC_E, c_fast_lbl);
        x_cmp64_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_E, c_fast_lbl);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, c_fast_lbl);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        tb_bind(c, old_ok);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 48);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        if (tcache) {
            int32_t st_cap_ok = tb_new_label(c), st_chk_bsi = tb_new_label(c),
                    st_chk_c64 = tb_new_label(c);
            const TJitBitfieldLayout *_bf = tjit_bf_layout();
            int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                              (int32_t)offsetof(JSMallocBlockHeader, user_data);
            int32_t inl_prop_off =
                (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
            tb_bind(c, try_istr_trans);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_ext_off, _bf->obj_ext_mask);
            x_jcc(c, X_CC_E, c_fast_lbl);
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
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaTransEntry, atom));
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, c_fast_lbl);
            x_cmp64_mr(c, X_RDI, offsetof(TJitMegaTransEntry, epoch), X_RAX);
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, c_fast_lbl);
            x_movzx16_rm(c, X_R9, X_RDI, offsetof(TJitMegaTransEntry, new_size));
            x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_size));
            x_cmp32_rr(c, X_R9, X_RAX);
            x_jcc(c, X_CC_E, st_cap_ok);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_tflags32_off, _bf->obj_tflags32_mask);
            x_jcc(c, X_CC_E, st_chk_bsi);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_tflags64_off, _bf->obj_tflags64_mask);
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_lea(c, X_RAX, X_R8, inl_prop_off);
            x_cmp64_rr(c, X_RCX, X_RAX);
            x_jcc(c, X_CC_NE, st_chk_bsi);
            x_mov32_rm(c, X_RAX, X_RCX, -4);
            x_cmp32_rr(c, X_RAX, X_R9);
            x_jcc(c, X_CC_AE, st_cap_ok);
            x_jmp(c, c_fast_lbl);

            tb_bind(c, st_chk_bsi);
            x_movzx8_rm(c, X_RDX, X_RCX, bsi_off);
            x_cmp32_ri(c, X_RDX, JS_ARENA_BLOCK_SIZE_COUNT);
            x_jcc(c, X_CC_AE, st_chk_c64);
            x_shl64_ri(c, X_RDX, 1);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
            x_add64_rr(c, X_RAX, X_RDX);
            x_movzx16_rm(c, X_RDX, X_RAX, 0);
            x_sub32_ri(c, X_RDX, (int32_t)sizeof(JSMallocBlockHeader));
            x_shl64_ri(c, X_R9, 4);
            x_cmp64_rr(c, X_RDX, X_R9);
            x_jcc(c, X_CC_AE, st_cap_ok);
            x_jmp(c, c_fast_lbl);

            tb_bind(c, st_chk_c64);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_tcap64_off, _bf->obj_tcap64_mask);
            x_jcc(c, X_CC_E, c_fast_lbl);
            x_cmp32_ri(c, X_R9, 32);
            x_jcc(c, X_CC_A, c_fast_lbl);

            tb_bind(c, st_cap_ok);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, c_fast_lbl);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitMegaTransEntry, new_shape));
#ifdef QJS_PROPERTY_IC
            {
                int32_t pw_ok = tb_new_label(c);
                x_test8_mi(c, X_RAX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
                x_jcc(c, X_CC_E, pw_ok);
                x_and8_mi(c, X_RAX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
                x_mov_rm(c, X_RDX, X_RAX, offsetof(JSShape, proto));
                x_add32_mi(c, X_RDX, TJIT_RC_OFF, 1);
                tb_bind(c, pw_ok);
            }
#endif
            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_RAX);
            x_movzx16_rm(c, X_RDX, X_RDI, offsetof(TJitMegaTransEntry, slot));
            x_shl64_ri(c, X_RDX, 4);
            x_add64_rr(c, X_RCX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_store_jsval(c, X_RCX, 0, X_RAX, X_RDX);
            x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 48);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
        }
    }

    tb_bind(c, c_fast_lbl);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_STRING);
    {
        int32_t do_c = tb_new_label(c);
        x_jcc(c, X_CC_E, do_c);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, miss_lbl);
        tb_bind(c, do_c);
    }
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_put_el_fast);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_sub64_ri(c, X_R13, 48);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "str_key_put_stub");
    tb_free(&buf);
    jrt->str_key_put_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_in_fast_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#if defined(__x86_64__) && defined(QJS_PROPERTY_IC)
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
    const int32_t istr_ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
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

    x_arch_entry(c);
    /* Inputs: R12 = ctx, R13 = sp ([R13-32]=key, [R13-16]=obj) */
    x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    {
        int32_t in_try_sym = tb_new_label(c), in_key_ok = tb_new_label(c);
        int32_t in_have_ksh = tb_new_label(c);
        const int32_t in_oproto_off = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
        x_mov32_rm(c, X_RAX, X_R13, -24);
        x_cmp32_ri(c, X_RAX, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, in_try_sym);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSString *str */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_and32_ri(c, X_RAX, (int32_t)at_mask);
        x_cmp32_ri(c, X_RAX, (int32_t)at_val);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_jmp(c, in_key_ok);
        tb_bind(c, in_try_sym);
        x_cmp32_ri(c, X_RAX, JS_TAG_SYMBOL);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSString *sym */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        tb_bind(c, in_key_ok);
        x_mov_rm(c, X_R8, X_R13, -16); /* JSObject *p */
        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);

        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_R11, X_R10);
        x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, in_have_ksh);
        x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, class_proto));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, in_have_ksh);
        x_cmp32_mi(c, X_RCX, in_oproto_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, in_have_ksh);
        x_mov_rm(c, X_RCX, X_RCX, in_oproto_off);
        x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RCX);
        x_jcc(c, X_CC_NE, in_have_ksh);
        x_mov_rr(c, X_R11, X_RCX);
        x_or64_ri(c, X_R11, 1);
        tb_bind(c, in_have_ksh);

        /* Probe istr_cache[(ksh >> 5) ^ (key >> 4)] */
        x_mov_rr(c, X_RCX, X_R11);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_rr(c, X_RDX, X_RSI);
        x_shr64_ri(c, X_RDX, 4);
        x_xor32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R11);
        x_jcc(c, X_CC_NE, miss_lbl);
    }
    x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
    x_test32_rr(c, X_R9, X_R9);
    x_jcc(c, X_CC_E, miss_lbl);
    if (jrt->owner_rt)
        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_R11, X_R12, offsetof(JSContext, rt));
    x_cmp32_rm(c, X_R9, X_R11, offsetof(JSRuntime, atom_size));
    x_jcc(c, X_CC_AE, miss_lbl);
    x_mov_rm(c, X_RAX, X_R11, offsetof(JSRuntime, atom_array));
    x_mov_rm_idx(c, X_RAX, X_RAX, X_R9, 3, 0);
    x_cmp64_rr(c, X_RAX, X_RSI);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
    x_cmp32_ri(c, X_RDX, (int32_t)TJIT_ISTR_SLOT_UNSET);
    x_jcc(c, X_CC_E, unset_lbl);
    x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
    x_jcc(c, X_CC_AE, miss_lbl);
    x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
    x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
    x_jcc(c, X_CC_NE, miss_lbl);
    x_add64_rr(c, X_RCX, X_RDX);
    x_add64_rr(c, X_RCX, X_RDX);
    x_add64_ri(c, X_RCX, istr_ht_off4_plus1);
    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RCX, X_R10);
    x_cmp32_rm(c, X_R9, X_RCX, 4);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_R13, -32, 1);
    x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
    x_sub64_ri(c, X_R13, 16);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, unset_lbl);
    x_mov_rm(c, X_RCX, X_R11, offsetof(JSRuntime, property_ic_mega_epoch));
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RCX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_R13, -32, 0);
    x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
    x_sub64_ri(c, X_R13, 16);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "in_fast_stub");
    tb_free(&buf);
    jrt->in_fast_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_for_in_next_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#if defined(__x86_64__) && defined(QJS_INT_TO_STRING_FAST_AVAILABLE) && !defined(FORCE_GC_AT_MALLOC)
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

    x_arch_entry(c);
    /* Inputs: R12 = ctx, R13 = sp ([R13-16] = enum_obj) */
    x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R8, X_R13, -16);
    x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_FOR_IN_ITERATOR);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.for_in_iterator));
    x_cmp8_mi(c, X_R9, (int32_t)offsetof(JSForInIterator, is_array), 0);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov32_rm(c, X_RCX, X_R9, (int32_t)offsetof(JSForInIterator, idx));
    x_cmp32_rm(c, X_RCX, X_R9, (int32_t)offsetof(JSForInIterator, array_length));
    x_jcc(c, X_CC_AE, done_lbl);
    x_cmp32_ri(c, X_RCX, 100);
    x_jcc(c, X_CC_AE, miss_lbl);
    x_cmp32_mi(c, X_R9, (int32_t)offsetof(JSForInIterator, obj) + 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R10, X_R9, (int32_t)offsetof(JSForInIterator, obj));
    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_test8_mi(c, X_R10, (int32_t)fa_o, fa_m);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp32_rm(c, X_RCX, X_R10, offsetof(JSObject, u.array.count));
    x_jcc(c, X_CC_AE, miss_lbl);

    if (jrt->owner_rt)
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSRuntime, fast_pools));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, miss_lbl);

    x_mov32_rr(c, X_R11, X_RCX);
    x_cmp32_ri(c, X_RCX, 10);
    x_jcc(c, X_CC_AE, ge10_lbl);
    x_mov_rm_idx(
        c, X_RAX, X_RDI, X_RCX, 3,
        (int32_t)(offsetof(QJSFastValuePools, ascii_chars) + 48 * (int)sizeof(JSString *)));
    x_jmp(c, have_key_lbl);

    tb_bind(c, ge10_lbl);
    x_sub32_ri(c, X_RCX, 10);
    x_mov_rm_idx(c, X_RAX, X_RDI, X_RCX, 3,
                 (int32_t)offsetof(QJSFastValuePools, small_int_strings));

    tb_bind(c, have_key_lbl);
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_add32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, (int32_t)offsetof(JSForInIterator, idx), X_R11);
    x_mov_mr(c, X_R13, 0, X_RAX);
    x_mov_mi32(c, X_R13, 8, JS_TAG_STRING);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_mov_mr(c, X_R13, 16, X_RAX);
    x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
    x_add64_ri(c, X_R13, 32);
    x_ret(c);

    tb_bind(c, done_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_mov_mr(c, X_R13, 0, X_RAX);
    x_mov_mi32(c, X_R13, 8, JS_TAG_UNDEFINED);
    x_mov_ri32(c, X_RDX, 1);
    x_mov_mr(c, X_R13, 16, X_RDX);
    x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
    x_add64_ri(c, X_R13, 32);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "for_in_next_stub");
    tb_free(&buf);
    jrt->for_in_next_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}
