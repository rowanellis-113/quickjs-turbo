"""General Tier-0 call-entry fast path and C call-leaf negative-cache helpers for ARM64 Fast VM.

Exact bytecode-length ASM frameless leaf templates were retired in Phase 2B; hot short
functions are compiled natively by TJIT (T=16), while general Tier-0 frame admission
retains precomputed frame-size metadata, negative-cache bit #64, and fast frame setup.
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

        old_arity = f""".L{p}call_arity_ready:
    ldrh w13, [x7, #ARM_OFF_JSFunctionBytecode_var_count]
    ldrh w14, [x7, #ARM_OFF_JSFunctionBytecode_stack_size]
    add x9, x13, x14
    add x9, x9, x16
    lsl x9, x9, #4
    add x9, x9, #ARM_FRAME_HEADER_BYTES
// The actual C builder places an align16 local pointer table after the
// declared operand area. Reserve it before any quota/capacity commitment.
    ldrh w12, [x7, #ARM_OFF_JSFunctionBytecode_var_ref_count]
    mov x15, #ARM_VAR_REF_POINTER_BYTES
    mul x12, x12, x15
    add x12, x12, #15
    and x12, x12, #-16
    add x9, x9, x12"""
        new_arity = f""".L{p}call_arity_ready:
#ifndef QJS_AARCH64_VM_INSTRUMENT
    ldrh w13, [x7, #ARM_OFF_JSFunctionBytecode_var_count]
    ldrh w12, [x7, #ARM_OFF_JSFunctionBytecode_var_ref_count]
    cbnz w12, .L{p}call_bytes_slow
    ldrh w9, [x7, #ARM_FRAME_CALL_META_OFFSET]
    cbnz w9, .L{p}call_add_owned
    ldrh w14, [x7, #ARM_OFF_JSFunctionBytecode_stack_size]
    add x9, x13, x14
    lsl x9, x9, #4
    add x9, x9, #ARM_FRAME_HEADER_BYTES
    cmp x9, #65536
    b.hs .L{p}call_add_owned
    ldrb w15, [x7, #ARM_FRAME_KIND_OFFSET]
    and w14, w15, #0x0f
    bic w14, w14, #0x02
    cmp w14, #1
    b.ne .L{p}call_add_owned
    cmp w13, #255
    b.hi .L{p}call_add_owned
    ldrh w14, [x7, #ARM_OFF_JSFunctionBytecode_arg_count]
    cmp w14, #255
    b.hi .L{p}call_add_owned
    strb w13, [x7, #ARM_FRAME_CALL_LOCALS_OFFSET]
    strb w14, [x7, #ARM_FRAME_CALL_FORMALS_OFFSET]
    strh w9, [x7, #ARM_FRAME_CALL_META_OFFSET]
    ldr w14, [x7, #ARM_OFF_JSFunctionBytecode_byte_code_len]
    cmp w14, #30
    b.ls .L{p}call_add_owned
    orr w15, w15, #64
    strb w15, [x7, #ARM_FRAME_KIND_OFFSET]
.L{p}call_add_owned:
    add x9, x9, w16, uxtw #4
    b .L{p}call_bytes_ready
.L{p}call_bytes_slow:
#endif
    ldrh w13, [x7, #ARM_OFF_JSFunctionBytecode_var_count]
    ldrh w14, [x7, #ARM_OFF_JSFunctionBytecode_stack_size]
    add x9, x13, x14
    add x9, x9, x16
    lsl x9, x9, #4
    add x9, x9, #ARM_FRAME_HEADER_BYTES
// The actual C builder places an align16 local pointer table after the
// declared operand area. Reserve it before any quota/capacity commitment.
    ldrh w12, [x7, #ARM_OFF_JSFunctionBytecode_var_ref_count]
    mov x15, #ARM_VAR_REF_POINTER_BYTES
    mul x12, x12, x15
    add x12, x12, #15
    and x12, x12, #-16
    add x9, x9, x12
#ifndef QJS_AARCH64_VM_INSTRUMENT
.L{p}call_bytes_ready:
#endif"""
        text = _replace_exact(text, old_arity, new_arity, 1, f"{p}call_arity_ready")

        old_vars = f""".L{p}call_owned_ready:
    mov x12, x23
    mov x14, #ARM_CONST_JS_TAG_UNDEFINED
    cbz w13, .L{p}call_locals_ready
.L{p}call_init_locals:"""
        new_vars = f""".L{p}call_owned_ready:
    mov x12, x23
    mov x14, #ARM_CONST_JS_TAG_UNDEFINED
    cbz w13, .L{p}call_locals_ready
#ifndef QJS_AARCH64_VM_INSTRUMENT
    cmp w13, #1
    b.ne .L{p}call_chk_var2
    stp xzr, x14, [x12], #16
    b .L{p}call_locals_ready
.L{p}call_chk_var2:
    cmp w13, #2
    b.ne .L{p}call_init_locals
    stp xzr, x14, [x12], #16
    stp xzr, x14, [x12], #16
    b .L{p}call_locals_ready
#endif
.L{p}call_init_locals:"""
        text = _replace_exact(text, old_vars, new_vars, 1, f"{p}call_owned_ready")

        old_prep = f"""    ldr x7, [x3, #ARM_OFF_JSObject_u_func_function_bytecode]
#if ARM_HAS_ARGUMENTS
    b .L{p}arguments_guard
#endif
.L{p}call_original_kind:
    ldrb w12, [x7, #ARM_FRAME_KIND_OFFSET]"""
        fast_ready_tgt = ".Lrel_fast_call_ready" if not p else ".Lpub_fast_call_ready_tramp"
        new_prep = f"""    ldr x7, [x3, #ARM_OFF_JSObject_u_func_function_bytecode]
    ldrb w12, [x7, #ARM_FRAME_KIND_OFFSET]
#ifndef QJS_AARCH64_VM_INSTRUMENT
    tbz w17, #3, .L{p}call_prep_not_dec
    tbz w12, #4, .L{p}call_prep_not_dec
    orr w12, w12, #64
    strb w12, [x7, #ARM_FRAME_KIND_OFFSET]
.L{p}call_prep_not_dec:
    bic w14, w12, #0x10
    bic w14, w14, #0x02
    cmp w14, #0x41
    b.eq {fast_ready_tgt}
#endif
    tst w12, #1
#if ARM_HAS_ARGUMENTS
    b.eq .L{p}arguments_guard
#else
    b.eq .L{p}slow
#endif
    b .L{p}call_admitted_kind
.L{p}call_original_kind:
    ldrb w12, [x7, #ARM_FRAME_KIND_OFFSET]
.L{p}call_admitted_kind:"""
        text = _replace_exact(text, old_prep, new_prep, 1, f"{p}call_prepare")

        old_quota = f""".L{p}call_quota_ready:
#ifdef QJS_AARCH64_CALL_LEAVES
    // x28 is the existing VM scratch register,not a data-frame field.
    // A decline restarts ordinary admission with original PC/SP/arguments.
    tbnz x28, #62, .L{p}call_leaf_original"""
        new_quota = f""".L{p}call_quota_ready:
#ifdef QJS_AARCH64_CALL_LEAVES
    // w17 bit 3 records leaf decline because x28 is pinned to realm;
    // FRAME_KIND bit 6 (#64) caches verified non-leaf functions (leaving bit 7 0x80 to TJIT).
    tbnz w17, #3, .L{p}call_leaf_original
    ldrb w12, [x7, #ARM_FRAME_KIND_OFFSET]
    tbnz w12, #6, .L{p}call_leaf_original"""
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
.Lpub_fast_call_ready_tramp:
    orr w17, w17, #4
    b .Lrel_fast_call_ready
.Lrel_call_admitted_back:
    tst w17, #4
    b.eq .Lcall_admitted_kind
    bic w17, w17, #4
    b .Lpub_call_admitted_kind
.Lrel_call_slow_back:
    tst w17, #4
    b.eq .Lslow
    bic w17, w17, #4
    b .Lpub_slow

.Lrel_fast_call_ready:
    ldrh w9, [x7, #ARM_FRAME_CALL_META_OFFSET]
    cbz w9, .Lrel_call_admitted_back
    ldrb w14, [x7, #ARM_FRAME_CALL_FORMALS_OFFSET]
    cmp w0, w14
    b.lo .Lrel_call_admitted_back
    mov w16, #0
    tbnz w12, #1, .Lrel_fcr_kind_ok
    ldr w15, [sp, #ARM_VM_POLICY_OFF]
    tbz w15, #4, .Lrel_call_admitted_back
    mov w16, w14
    add x9, x9, w16, uxtw #4
.Lrel_fcr_kind_ok:
    ldrb w13, [x7, #ARM_FRAME_CALL_LOCALS_OFFSET]
    ldr x8, [x19, #ARM_OFF_JSFrameRegisterState_segment]
    ldr x10, [x8, #ARM_OFF_JSFrameSegment_used]
    ldr x12, [x8, #ARM_OFF_JSFrameSegment_capacity]
    subs x12, x12, x10
    b.lo .Lrel_call_slow_back
    cmp x12, x9
    b.lo .Lrel_call_slow_back
    ldr x12, [x19, #ARM_OFF_JSFrameRegisterState_native_stack_limit]
    cbz x12, .Lrel_fcr_quota_ok
    ldr x15, [x19, #ARM_OFF_JSFrameRegisterState_used_bytes]
    adds x15, x15, x9
    b.cs .Lrel_call_slow_back
    adds x12, x12, x15
    b.cs .Lrel_call_slow_back
    adds x12, x12, #4096
    b.cs .Lrel_call_slow_back
    mov x15, sp
    cmp x15, x12
    b.lo .Lrel_call_slow_back
.Lrel_fcr_quota_ok:
    ldr x15, [x26, #ARM_OFF_JSFunctionBytecode_realm]
    ldr w12, [x15, #ARM_OFF_JSContext_interrupt_counter]
    subs w12, w12, #1
    b.le .Lrel_call_slow_back
    str w12, [x15, #ARM_OFF_JSContext_interrupt_counter]
    str x1, [x22, #ARM_OFF_JSStackFrame_cur_pc]
    str x21, [x22, #ARM_OFF_JSFrame_saved_sp]
    and w12, w17, #1
    add w12, w12, w0
    add w12, w12, #1
    tbz w17, #1, .Lrel_fcr_pending
    orr w12, w12, #0x8000
.Lrel_fcr_pending:
    strh w12, [x22, #ARM_OFF_JSFrame_pending]
    add x14, x10, x9
    str x14, [x8, #ARM_OFF_JSFrameSegment_used]
    ldr x12, [x8, #ARM_OFF_JSFrameSegment_data]
    add x10, x10, x12
    add x23, x10, #ARM_FRAME_HEADER_BYTES
    mov x24, x2
    mov w15, w0
    cbz w16, .Lrel_fcr_args_hdr_ready
    mov x24, x23
    add x23, x23, w16, uxtw #4
    mov w15, w16
.Lrel_fcr_args_hdr_ready:
    stp x22, x3, [x10]
    stp x4, x24, [x10, #16]
    stp x23, xzr, [x10, #32]
    str xzr, [x10, #48]
    strh wzr, [x10, #56]
    strh w15, [x10, #58]
    ldrb w12, [x7, #ARM_STRICT_BYTE]
    and w12, w12, #ARM_STRICT_MASK
    lsr w12, w12, #ARM_STRICT_SHIFT
    str w12, [x10, #60]
    stp xzr, xzr, [x10, #64]
    str x7, [x10, #80]
    mov x5, #0
    mov x6, #ARM_CONST_JS_TAG_UNDEFINED
    tbz w17, #0, .Lrel_fcr_this
    ldp x5, x6, [x2, #-32]
.Lrel_fcr_this:
    stp x5, x6, [x10, #88]
    stp xzr, x8, [x10, #104]
    str x9, [x10, #120]
    cbz w16, .Lrel_fcr_owned_ready
    strh w16, [x10, #ARM_OFF_JSFrame_owned_args]
    mov x12, x24
    mov x14, x2
.Lrel_fcr_copy_owned:
    ldp x5, x6, [x14], #16
    tbz x6, #63, .Lrel_fcr_copy_store
    ldur w11, [x5, #ARM_REF_COUNT_OFFSET]
    add w11, w11, #1
    stur w11, [x5, #ARM_REF_COUNT_OFFSET]
.Lrel_fcr_copy_store:
    stp x5, x6, [x12], #16
    subs w16, w16, #1
    b.ne .Lrel_fcr_copy_owned
.Lrel_fcr_owned_ready:
    mov x12, x23
    mov x14, #ARM_CONST_JS_TAG_UNDEFINED
    cbz w13, .Lrel_fcr_locals_done
    cmp w13, #1
    b.ne .Lrel_fcr_chk_var2
    stp xzr, x14, [x12], #16
    b .Lrel_fcr_locals_done
.Lrel_fcr_chk_var2:
    cmp w13, #2
    b.ne .Lrel_fcr_vloop
    stp xzr, x14, [x12], #16
    stp xzr, x14, [x12], #16
    b .Lrel_fcr_locals_done
.Lrel_fcr_vloop:
    stp xzr, x14, [x12], #16
    subs w13, w13, #1
    b.ne .Lrel_fcr_vloop
.Lrel_fcr_locals_done:
    mov x21, x12
    ldr x20, [x7, #ARM_OFF_JSFunctionBytecode_byte_code_buf]
    ldr x12, [x19, #ARM_OFF_JSFrameRegisterState_used_bytes]
    add x12, x12, x9
    str x12, [x19, #ARM_OFF_JSFrameRegisterState_used_bytes]
    str x10, [x19, #ARM_OFF_JSFrameRegisterState_frame]
    tbnz w17, #2, .Lrel_fcr_pub
    ldr x11, [x19, #ARM_OFF_JSFrameRegisterState_rt]
    str x10, [x11, #ARM_OFF_JSRuntime_current_stack_frame]
    b .Lrel_fcr_frame_set
.Lrel_fcr_pub:
    adrp x25, qjs_aarch64_publish_dirty
    add x25, x25, :lo12:qjs_aarch64_publish_dirty
.Lrel_fcr_frame_set:
    mov x22, x10
    mov x26, x7
    mov x27, #0
    ldr x28, [x26, #ARM_OFF_JSFunctionBytecode_realm]
#if ARM_HAS_PROPERTY_IC
    ldr x3, [x7, #ARM_OFF_JSFunctionBytecode_property_ic]
    cmp x3, #4095
    b.ls .Lrel_fcr_ic_done
    ldr x4, [x7, #ARM_OFF_JSFunctionBytecode_byte_code_buf]
    add x3, x3, #ARM_OFF_JSPropertyIC_map
    lsr x9, x4, #2
    sub x27, x3, x9, lsl #3
.Lrel_fcr_ic_done:
#endif
    ARM_DISPATCH_NEXT 1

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
