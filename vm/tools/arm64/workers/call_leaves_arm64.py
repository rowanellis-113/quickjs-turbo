"""Minimal call-entry helpers for ARM64 Fast VM (OP_rest guard, callee label, pop tail).

Exact bytecode-length frameless leaf templates were retired in Phase 2B; hot short
functions are compiled natively by TJIT (T=16).
"""

from arm64.vm.specialize import _replace_exact


def _specialize_call_leaves(text):
    islands = []
    for p in ("", "pub_"):
        old_arg_pref = f""".L{p}arguments_prefix:
    cmp x13, x14
    b.hs .L{p}arguments_negative
    ldrb w12, [x13], #1
    cmp w12, #ARM_OP_push_this"""
        new_arg_pref = f""".L{p}arguments_prefix:
    cmp x13, x14
    b.hs .L{p}arguments_negative
    ldrb w12, [x13], #1
#ifndef QJS_AARCH64_VM_INSTRUMENT
    cmp w12, #ARM_OP_rest
    b.eq .L{p}arguments_cold
#endif
    cmp w12, #ARM_OP_push_this"""
        text = _replace_exact(text, old_arg_pref, new_arg_pref, 1, f"{p}arguments_prefix OP_rest")

        old_have = f"""    cmn x4, #1
    b.ne .L{p}slow
    ldrh w12, [x3, #ARM_OFF_JSObject_class_id]"""
        new_have = f"""    cmn x4, #1
    b.ne .L{p}slow
.L{p}call_have_callee:
    ldrh w12, [x3, #ARM_OFF_JSObject_class_id]"""
        text = _replace_exact(text, old_have, new_have, 1, f"{p}call_have_callee")

        old_quota = f""".L{p}call_quota_ready:
#ifdef QJS_AARCH64_CALL_LEAVES
    // x28 is the existing VM scratch register,not a data-frame field.
    // A decline restarts ordinary admission with original PC/SP/arguments.
    tbnz x28, #62, .L{p}call_leaf_original"""
        new_quota = f""".L{p}call_quota_ready:
#ifdef QJS_AARCH64_CALL_LEAVES
    // w17 bit 3 records leaf decline because x28 is pinned to realm.
    tbnz w17, #3, .L{p}call_leaf_original"""
        text = _replace_exact(text, old_quota, new_quota, 1, f"{p}call_quota_ready")
        text = _replace_exact(
            text,
            f".L{p}call_leaf_original:\n\n#endif\n",
            f".L{p}call_leaf_original:\n    bic w17, w17, #8\n#endif\n",
            1,
            f"{p}call_leaf_original clear w17 bit 3",
        )

    islands.append("""
#ifndef QJS_AARCH64_VM_INSTRUMENT
.Lrel_fast_leaf_pop_entry:
    tbnz w17, #1, .Lrel_fast_leaf_tail_ret
    cmp w9, #1
    b.eq .Lrel_fast_leaf_pop1
    cmp w9, #2
    b.eq .Lrel_fast_leaf_pop2
    cmp w9, #8
    b.hi .Lrel_fast_leaf_host_return
    sub x12, x21, x9, lsl #4
    mov x13, x12
.Lrel_fast_leaf_guard_loop:
    cmp x13, x21
    b.eq .Lrel_fast_leaf_release_start
    ldp x10, x11, [x13], #16
    tbz x11, #63, .Lrel_fast_leaf_guard_loop
    ldur w14, [x10, #ARM_REF_COUNT_OFFSET]
    cmp w14, w9
    b.le .Lrel_fast_leaf_host_return
    b .Lrel_fast_leaf_guard_loop
.Lrel_fast_leaf_release_start:
    mov x13, x12
.Lrel_fast_leaf_release_loop:
    cmp x13, x21
    b.eq .Lrel_fast_leaf_popped
    ldp x10, x11, [x13], #16
    tbz x11, #63, .Lrel_fast_leaf_release_loop
    ldur w14, [x10, #ARM_REF_COUNT_OFFSET]
    sub w14, w14, #1
    stur w14, [x10, #ARM_REF_COUNT_OFFSET]
    b .Lrel_fast_leaf_release_loop
.Lrel_fast_leaf_popped:
    stp x5, x6, [x12]
    add x21, x12, #16
    mov x20, x1
    ARM_DISPATCH_NEXT 1
.Lrel_fast_leaf_pop1:
    sub x12, x21, #16
    ldp x10, x11, [x12]
    tbz x11, #63, .Lrel_fast_leaf_pop1_done
    ldur w14, [x10, #ARM_REF_COUNT_OFFSET]
    cmp w14, #1
    b.le .Lrel_fast_leaf_host_return
    sub w14, w14, #1
    stur w14, [x10, #ARM_REF_COUNT_OFFSET]
.Lrel_fast_leaf_pop1_done:
    stp x5, x6, [x12]
    mov x20, x1
    ARM_DISPATCH_NEXT 1
.Lrel_fast_leaf_pop2:
    sub x12, x21, #32
    ldp x10, x11, [x12]
    ldp x13, x14, [x12, #16]
    tbz x11, #63, .Lrel_fast_leaf_pop2_chk1
    ldur w8, [x10, #ARM_REF_COUNT_OFFSET]
    cmp w8, #2
    b.le .Lrel_fast_leaf_host_return
.Lrel_fast_leaf_pop2_chk1:
    tbz x14, #63, .Lrel_fast_leaf_pop2_rel0
    ldur w15, [x13, #ARM_REF_COUNT_OFFSET]
    cmp w15, #2
    b.le .Lrel_fast_leaf_host_return
.Lrel_fast_leaf_pop2_rel0:
    tbz x11, #63, .Lrel_fast_leaf_pop2_rel1
    sub w8, w8, #1
    stur w8, [x10, #ARM_REF_COUNT_OFFSET]
.Lrel_fast_leaf_pop2_rel1:
    tbz x14, #63, .Lrel_fast_leaf_pop2_done
    ldur w15, [x13, #ARM_REF_COUNT_OFFSET]
    sub w15, w15, #1
    stur w15, [x13, #ARM_REF_COUNT_OFFSET]
.Lrel_fast_leaf_pop2_done:
    stp x5, x6, [x12]
    add x21, x12, #16
    mov x20, x1
    ARM_DISPATCH_NEXT 1
.Lrel_fast_leaf_tail_ret:
    orr w9, w9, #0x8000
.Lrel_fast_leaf_host_return:
    mov x20, x1
    str x20, [x22, #ARM_OFF_JSStackFrame_cur_pc]
    str x21, [x22, #ARM_OFF_JSFrame_saved_sp]
    strh w9, [x22, #ARM_OFF_JSFrame_pending]
    str x20, [x19, #ARM_OFF_JSFrameRegisterState_pc]
    str x21, [x19, #ARM_OFF_JSFrameRegisterState_sp]
    mov x0, x5
    mov x1, x6
    tst w17, #4
    b.ne .Lpub_host_return
    b .Lhost_return
#endif
""")

    return text, "\n".join(islands)
