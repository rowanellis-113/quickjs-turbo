/* QuickJS-Turbo x86-64 TJIT Submodule: Arena-Relative Stub Call/Free Helpers */

static inline __maybe_unused void tjit_emit_call_free_vals(TJitBuf *c, TJitRuntime *jrt)
{
    uint8_t *st = jrt ? tjit_ensure_free_vals_stub(jrt) : NULL;
    if (st) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)st);
        x_call_reg(c, X_RAX);
    } else {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
        x_call_c_reg(c, X_RAX);
    }
}

static inline void x_call_stub(TJitBuf *b, const TJitRuntime *jrt, const uint8_t *stub)
{
    if (tjit_ptr_in_arena_res(jrt, stub)) {
        x_call_rel32_ext(b, (uint64_t)(uintptr_t)stub);
    } else {
        x_mov_ri64(b, X_RAX, (uint64_t)(uintptr_t)stub);
        x_call_reg(b, X_RAX);
    }
}

static inline void x_call_stub_r11(TJitBuf *b, const TJitRuntime *jrt, const uint8_t *stub)
{
    if (tjit_ptr_in_arena_res(jrt, stub)) {
        x_call_rel32_ext(b, (uint64_t)(uintptr_t)stub);
    } else {
        x_mov_ri64(b, X_R11, (uint64_t)(uintptr_t)stub);
        x_call_reg(b, X_R11);
    }
}

static inline void x_jmp_stub(TJitBuf *b, const TJitRuntime *jrt, const uint8_t *stub)
{
    if (tjit_ptr_in_arena_res(jrt, stub)) {
        x_jmp_rel32_ext(b, (uint64_t)(uintptr_t)stub);
    } else {
        x_mov_ri64(b, X_RAX, (uint64_t)(uintptr_t)stub);
        x_jmp_reg(b, X_RAX);
    }
}
