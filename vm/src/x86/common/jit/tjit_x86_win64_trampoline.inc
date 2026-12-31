/* QuickJS-Turbo x86-64 TJIT Submodule: Windows 64-bit C-to-JIT ABI Entry Trampoline */

/* Single C-to-JIT ABI entry trampoline on Windows 64-bit:
 * Preserves callee-saved RDI, RSI, and XMM6..XMM11 once at the C boundary so all
 * compiled functions and internal JIT-to-JIT stubs keep compact internal register conventions.
 * Signature: void abi_enter_tramp(const uint8_t *code [RCX], TJitState *st [RDX]) */
static uint8_t *tjit_ensure_abi_enter_tramp(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->abi_enter_tramp)
        return jrt->abi_enter_tramp;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    x_arch_entry(c);
    x_push(c, X_RBP);
    x_mov_rr(c, X_RBP, X_RSP);
    x_push(c, X_RDI);
    x_push(c, X_RSI);
    /* Entry RSP%16==8; +3 pushes (24B) => RSP%16==0; -96B => RSP%16==0 before CALL.
     * Baseline/Tier-2 JIT allocates at most XMM6..XMM11 (XMM12..XMM15 are never modified). */
    x_sub64_ri(c, X_RSP, 96);
    for (int xr = 6; xr <= 11; xr++)
        x_movdqu_mr(c, X_RSP, (xr - 6) * 16, xr);
    x_mov_rr(c, X_RAX, X_RCX);
    x_mov_rr(c, X_RDI, X_RDX);
    x_call_reg(c, X_RAX);
    for (int xr = 6; xr <= 11; xr++)
        x_movdqu_rm(c, xr, X_RSP, (xr - 6) * 16);
    x_add64_ri(c, X_RSP, 96);
    x_pop(c, X_RSI);
    x_pop(c, X_RDI);
    x_pop(c, X_RBP);
    x_ret(c);
    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->abi_enter_tramp = tjit_arena_publish_buf_ex(jrt, &buf, 0);
    tb_free(&buf);
    return jrt->abi_enter_tramp;
}
