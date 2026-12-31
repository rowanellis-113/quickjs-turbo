/* QuickJS-Turbo x86-64 TJIT Object Literal Alloc Stub */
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
int32_t b0 = tb_new_label(c), have_bkt = tb_new_label(c);
int32_t try_ext = tb_new_label(c), popped = tb_new_label(c), clr_lp = tb_new_label(c),
        clr_dn = tb_new_label(c);

JSMallocBlockHeader dh;
memset(&dh, 0, sizeof(dh));
dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                      (int32_t)offsetof(JSMallocBlockHeader, user_data);
uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

size_t ext_boff = tjit_bf_layout()->obj_ext_off, f32_boff = tjit_bf_layout()->obj_tflags32_off;
uint8_t ext_bval = tjit_bf_layout()->obj_ext_mask, f32_bmask = tjit_bf_layout()->obj_tflags32_mask;

/* Entry 1 (`objlit_alloc_stub`): clears prop[0..prop_count-1] to JS_UNDEFINED */
x_arch_entry(c);
x_xor32_rr(c, X_RDX, X_RDX);
x_jmp(c, common_entry_lbl);

/* Entry 2 (`objlit_alloc_nozero_stub`): caller atomically fills all prop[0..count-1] via returned R8 = p->prop */
tb_bind(c, nozero_entry_lbl);
x_arch_entry(c);
x_mov_ri32(c, X_RDX, 2);

tb_bind(c, common_entry_lbl);
/* Inputs: R12 = ctx, R13 = sp, RSI = TJitObjLitSite *site, EDX = 0 or 2 */
x_mov_rm(c, X_RCX, X_RSI, offsetof(TJitObjLitSite, shape));
x_test64_rr(c, X_RCX, X_RCX);
x_jcc(c, X_CC_E, miss_lbl);
x_cmp64_mr(c, X_RSI, offsetof(TJitObjLitSite, realm), X_R12);
x_jcc(c, X_CC_NE, miss_lbl);
x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, class_proto));
x_cmp32_mi(c, X_RAX, (int32_t)(JS_CLASS_OBJECT * sizeof(JSValue) + 8), JS_TAG_OBJECT);
x_jcc(c, X_CC_NE, miss_lbl);
x_mov_rm(c, X_RAX, X_RAX, (int32_t)(JS_CLASS_OBJECT * sizeof(JSValue)));
x_cmp64_mr(c, X_RSI, offsetof(TJitObjLitSite, proto), X_RAX);
x_jcc(c, X_CC_NE, miss_lbl);
if (jrt->owner_rt)
    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)jrt->owner_rt);
else
    x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
x_jcc(c, X_CC_E, miss_lbl);
x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
x_jcc(c, X_CC_NE, miss_lbl);
x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);

/* AD3: O(1) precomputed site->pool_bkt (0=prom_obj_pool, 1..5=obj_pool[0..4]); pack (nozero|is_acyclic) into ESI */
int32_t popped_zero_lbl = tb_new_label(c), not_zero_lbl = tb_new_label(c);
x_movzx8_rm(c, X_RDI, X_RSI, offsetof(TJitObjLitSite, pool_bkt));
x_movzx8_rm(c, X_RSI, X_RSI, offsetof(TJitObjLitSite, is_acyclic));
x_or32_rr(c, X_RSI, X_RDX);
x_test32_rr(c, X_RDI, X_RDI);
x_jcc(c, X_CC_NE, not_zero_lbl);
x_mov32_rm(c, X_RDX, X_R9, offsetof(TJitRuntime, prom_obj_pool_n));
x_test32_rr(c, X_RDX, X_RDX);
x_jcc(c, X_CC_E, b0);
x_sub32_ri(c, X_RDX, 1);
x_mov32_mr(c, X_R9, offsetof(TJitRuntime, prom_obj_pool_n), X_RDX);
x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, prom_obj_pool));
x_mov_rm_idx(c, X_RAX, X_R11, X_RDX, 3, 0);
x_mov_mi32(c, X_RAX, offsetof(JSObject, prop), 0);
x_jmp(c, popped_zero_lbl);

tb_bind(c, not_zero_lbl);
x_cmp32_ri(c, X_RDI, 5);
x_jcc(c, X_CC_A, miss_lbl);
x_lea(c, X_RAX, X_RDI, -1);
x_jmp(c, have_bkt);
tb_bind(c, b0);
x_xor32_rr(c, X_RAX, X_RAX);
tb_bind(c, have_bkt);
int32_t pop_bkt_lp = tb_new_label(c);
x_xor32_rr(c, X_RDX, X_RDX);
tb_bind(c, pop_bkt_lp);
x_mov32_rr(c, X_R10, X_RAX);
x_shl64_ri(c, X_R10, 2);
x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool_n));
x_add64_rr(c, X_R11, X_R10);
x_mov32_rm(c, X_RDI, X_R11, 0);
x_test32_rr(c, X_RDI, X_RDI);
x_jcc(c, X_CC_E, try_ext);
x_sub32_ri(c, X_RDI, 1);
x_mov32_mr(c, X_R11, 0, X_RDI);
x_shl64_ri(c, X_RAX, 14);
x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool));
x_add64_rr(c, X_R11, X_RAX);
x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);
x_jmp(c, popped);

tb_bind(c, try_ext);
x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool_ext_n));
x_add64_rr(c, X_R11, X_R10);
x_mov32_rm(c, X_RDI, X_R11, 0);
x_test32_rr(c, X_RDI, X_RDI);
int32_t got_ext = tb_new_label(c);
x_jcc(c, X_CC_NE, got_ext);
x_cmp32_ri(c, X_RAX, 4);
x_jcc(c, X_CC_AE, miss_lbl);
x_cmp32_ri(c, X_RDX, 2);
x_jcc(c, X_CC_AE, miss_lbl);
x_add32_ri(c, X_RAX, 1);
x_add32_ri(c, X_RDX, 1);
x_jmp(c, pop_bkt_lp);
tb_bind(c, got_ext);
x_sub32_ri(c, X_RDI, 1);
x_mov32_mr(c, X_R11, 0, X_RDI);
x_mov_rm_idx(c, X_R11, X_R9, X_RAX, 3, offsetof(TJitRuntime, obj_pool_ext));
x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);

int32_t fix_pw_lbl = tb_new_label(c), pw_done_lbl = tb_new_label(c);
int32_t clr_many_lbl = tb_new_label(c), clr_tail = tb_new_label(c);
tb_bind(c, popped);
tb_bind(c, popped_zero_lbl);
x_test8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
x_jcc(c, X_CC_NE, fix_pw_lbl);
tb_bind(c, pw_done_lbl);
x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 1);
x_mov8_mi(c, X_RAX, (int32_t)ext_boff, ext_bval);
x_and8_mi(c, X_RAX, (int32_t)f32_boff, f32_bmask);
x_mov16_mi(c, X_RAX, offsetof(JSObject, class_id), JS_CLASS_OBJECT);
x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
x_mov_mr(c, X_RAX, offsetof(JSObject, shape), X_RCX);
x_mov_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
x_mov_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);

x_mov_rm(c, X_R9, X_RAX, offsetof(JSObject, prop));
x_test32_ri(c, X_RSI, 2);
x_jcc(c, X_CC_NE, clr_dn);
x_mov32_rm(c, X_RDI, X_RCX, offsetof(JSShape, prop_count));
x_test32_rr(c, X_RDI, X_RDI);
x_jcc(c, X_CC_E, clr_dn);
x_mov_ri32(c, X_RCX, JS_TAG_UNDEFINED);
x_movd_xr(c, 0, X_RCX);
x_pshufd(c, 0, 0, 0xcf);
x_cmp32_ri(c, X_RDI, 4);
x_jcc(c, X_CC_A, clr_many_lbl);
x_movdqu_mr(c, X_R9, 0, 0);
x_cmp32_ri(c, X_RDI, 1);
x_jcc(c, X_CC_E, clr_dn);
x_movdqu_mr(c, X_R9, 16, 0);
x_cmp32_ri(c, X_RDI, 2);
x_jcc(c, X_CC_E, clr_dn);
x_movdqu_mr(c, X_R9, 32, 0);
x_cmp32_ri(c, X_RDI, 3);
x_jcc(c, X_CC_E, clr_dn);
x_movdqu_mr(c, X_R9, 48, 0);
tb_bind(c, clr_dn);

x_lea(c, X_RDI, X_R8, offsetof(JSRuntime, gc_obj_list));
x_mov_rm(c, X_RDX, X_RDI, offsetof(struct list_head, prev));
x_mov_mr(c, X_RAX, offsetof(struct list_head, next), X_RDI);
x_mov_mr(c, X_RAX, offsetof(struct list_head, prev), X_RDX);
x_mov_mr(c, X_RDX, offsetof(struct list_head, next), X_RAX);
x_mov_mr(c, X_RDI, offsetof(struct list_head, prev), X_RAX);

x_mov_mr(c, X_R13, 0, X_RAX);
x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
x_add64_ri(c, X_R13, 16);
x_mov_rr(c, X_R8, X_R9); /* Return R8 = p->prop for zero-check fused OP_define_field stores */
x_xor32_rr(c, X_RAX, X_RAX);
x_ret(c);

tb_bind(c, fix_pw_lbl);
x_and8_mi(c, X_RCX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
x_mov_rm(c, X_RDX, X_RCX, offsetof(JSShape, proto));
x_add32_mi(c, X_RDX, TJIT_RC_OFF, 1);
x_jmp(c, pw_done_lbl);

tb_bind(c, clr_many_lbl);
x_movdqu_mr(c, X_R9, 0, 0);
x_movdqu_mr(c, X_R9, 16, 0);
x_movdqu_mr(c, X_R9, 32, 0);
x_movdqu_mr(c, X_R9, 48, 0);
x_lea(c, X_RDX, X_R9, 64);
x_sub32_ri(c, X_RDI, 4);
x_cmp32_ri(c, X_RDI, 2);
x_jcc(c, X_CC_B, clr_tail);
tb_bind(c, clr_lp);
x_movdqu_mr(c, X_RDX, 0, 0);
x_movdqu_mr(c, X_RDX, 16, 0);
x_add64_ri(c, X_RDX, 32);
x_sub32_ri(c, X_RDI, 2);
x_cmp32_ri(c, X_RDI, 2);
x_jcc(c, X_CC_AE, clr_lp);
x_test32_rr(c, X_RDI, X_RDI);
x_jcc(c, X_CC_E, clr_dn);
tb_bind(c, clr_tail);
x_movdqu_mr(c, X_RDX, 0, 0);
x_jmp(c, clr_dn);

tb_bind(c, miss_lbl);
x_mov_ri32(c, X_RAX, 1);
x_ret(c);

if (!tb_link(c) || c->oom) {
    tb_free(&buf);
    return NULL;
}
uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "objlit_alloc_stub");
if (rx) {
    jrt->objlit_alloc_stub = rx;
    jrt->objlit_alloc_nozero_stub = rx + buf.labels[nozero_entry_lbl];
}
tb_free(&buf);
return rx;
#else
return NULL;
#endif
