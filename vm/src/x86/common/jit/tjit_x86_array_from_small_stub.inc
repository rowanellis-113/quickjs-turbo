/* QuickJS-Turbo x86-64 TJIT Small Array Literal Stub */
if (!jrt)
    return NULL;
if (jrt->array_from_small_stub)
    return jrt->array_from_small_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
const TJitBitfieldLayout *bf = tjit_bf_layout();
if (bf->obj_exotic_off != bf->obj_ext_off || bf->obj_fast_arr_off != bf->obj_ext_off)
    return NULL;
uint8_t arr_ext_bval = (uint8_t)(bf->obj_ext_mask | bf->obj_exotic_mask | bf->obj_fast_arr_mask);
size_t ext_boff = bf->obj_ext_off;
size_t f32_boff = bf->obj_tflags32_off;
uint8_t f32_bmask = bf->obj_tflags32_mask;

JSMallocBlockHeader dh;
memset(&dh, 0, sizeof(dh));
dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                      (int32_t)offsetof(JSMallocBlockHeader, user_data);
uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

TJitBuf buf;
tb_init(&buf);
TJitBuf *c = &buf;

int32_t miss_lbl = tb_new_label(c);
int32_t fix_pw_lbl = tb_new_label(c), pw_done_lbl = tb_new_label(c);
int32_t push_arr_lbl = tb_new_label(c);

/* Inputs: R12 = ctx, R13 = sp, ESI = argc (0..4) */
x_arch_entry(c);
if (jrt->owner_rt)
    x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)jrt->owner_rt);
else
    x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
x_jcc(c, X_CC_E, miss_lbl);
x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
x_jcc(c, X_CC_NE, miss_lbl);

x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_ctx), X_R12);
x_jcc(c, X_CC_NE, miss_lbl);
x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, array_shape));
x_test64_rr(c, X_RCX, X_RCX);
x_jcc(c, X_CC_E, miss_lbl);
x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_ash), X_RCX);
x_jcc(c, X_CC_NE, miss_lbl);

x_mov32_rm(c, X_RDX, X_R9, offsetof(TJitRuntime, arr_pool_n));
x_test32_rr(c, X_RDX, X_RDX);
x_jcc(c, X_CC_E, miss_lbl);
x_sub32_ri(c, X_RDX, 1);
x_mov32_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_n), X_RDX);
x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, arr_pool));
x_mov_rm_idx(c, X_RAX, X_R11, X_RDX, 3, 0);

x_test8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
x_jcc(c, X_CC_NE, fix_pw_lbl);
tb_bind(c, pw_done_lbl);

x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 1);
x_mov8_mi(c, X_RAX, (int32_t)ext_boff, arr_ext_bval);
x_and8_mi(c, X_RAX, (int32_t)f32_boff, f32_bmask);
x_mov16_mi(c, X_RAX, offsetof(JSObject, class_id), JS_CLASS_ARRAY);
x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
x_mov_mr(c, X_RAX, offsetof(JSObject, shape), X_RCX);
x_mov_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
x_mov32_mr(c, X_RAX, offsetof(JSObject, u.array.count), X_RSI);

/* p->prop[0].u.value = js_int32(argc) */
x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
x_mov_mr(c, X_R10, (int32_t)offsetof(JSProperty, u.value), X_RSI);
x_mov_mi32(c, X_R10, (int32_t)(offsetof(JSProperty, u.value) + 8), JS_TAG_INT);

/* Link into rt->gc_obj_list tail */
x_lea(c, X_RDI, X_R8, offsetof(JSRuntime, gc_obj_list));
x_mov_rm(c, X_RDX, X_RDI, offsetof(struct list_head, prev));
x_mov_mr(c, X_RAX, offsetof(struct list_head, next), X_RDI);
x_mov_mr(c, X_RAX, offsetof(struct list_head, prev), X_RDX);
x_mov_mr(c, X_RDX, offsetof(struct list_head, next), X_RAX);
x_mov_mr(c, X_RDI, offsetof(struct list_head, prev), X_RAX);

/* Copy argc (0..4) elements from [R13 - argc*16] to p->u.array.u.values */
x_test32_rr(c, X_RSI, X_RSI);
x_jcc(c, X_CC_E, push_arr_lbl);
x_mov32_rr(c, X_R10, X_RSI);
x_shl64_ri(c, X_R10, 4);
x_sub64_rr(c, X_R13, X_R10);
x_mov_rm(c, X_R11, X_RAX, offsetof(JSObject, u.array.u.values));
x_movdqu_rm(c, 0, X_R13, 0);
x_movdqu_mr(c, X_R11, 0, 0);
x_cmp32_ri(c, X_RSI, 1);
x_jcc(c, X_CC_E, push_arr_lbl);
x_movdqu_rm(c, 0, X_R13, 16);
x_movdqu_mr(c, X_R11, 16, 0);
x_cmp32_ri(c, X_RSI, 2);
x_jcc(c, X_CC_E, push_arr_lbl);
x_movdqu_rm(c, 0, X_R13, 32);
x_movdqu_mr(c, X_R11, 32, 0);
x_cmp32_ri(c, X_RSI, 3);
x_jcc(c, X_CC_E, push_arr_lbl);
x_movdqu_rm(c, 0, X_R13, 48);
x_movdqu_mr(c, X_R11, 48, 0);

tb_bind(c, push_arr_lbl);
x_mov_mr(c, X_R13, 0, X_RAX);
x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
x_add64_ri(c, X_R13, 16);
x_xor32_rr(c, X_RAX, X_RAX);
x_ret(c);

tb_bind(c, fix_pw_lbl);
x_and8_mi(c, X_RCX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
x_mov_rm(c, X_RDX, X_RCX, offsetof(JSShape, proto));
x_add32_mi(c, X_RDX, TJIT_RC_OFF, 1);
x_jmp(c, pw_done_lbl);

tb_bind(c, miss_lbl);
x_mov_ri32(c, X_RAX, 1);
x_ret(c);

if (!tb_link(c) || c->oom) {
    tb_free(&buf);
    return NULL;
}
uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "array_from_small_stub");
if (rx)
    jrt->array_from_small_stub = rx;
tb_free(&buf);
return rx;
#else
return NULL;
#endif
