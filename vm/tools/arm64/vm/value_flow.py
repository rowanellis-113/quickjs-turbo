"""Opcode-owned value flow, with the original final-release continuation.

Widths, keep/pop, TDZ checks and ownership are properties of each opcode.
Immediate, Dup and nonlast replacement stay in that opcode's continuation.
The last release still publishes through the inherited typed C owner.
"""

import re


def _rename(text, prefix, name):
    label = prefix + name
    old = prefix + "valueflow_original_" + name
    needle = label + ":\n"
    if text.count(needle) == 1:
        return text.replace(needle, old + ":\n", 1), old
    if prefix != ".L" or text.count(needle):
        raise ValueError("Review original value-flow entry: " + label)
    pattern = re.compile(r"(?m)^(    ARM_(?:SLOT_STORE|REF_SLOT|CHECKED_LOCAL) )" + name + r"(,)")
    text, count = pattern.subn(r"\g<1>valueflow_original_" + name + r"\2", text)
    if count != 1:
        raise ValueError("Review exact original macro entry: " + label)
    return text, old


def _local(base, first=None, operand=None):
    if first is not None:
        return f"    sub w10, w9, #ARM_OP_{first}\n    add x12, {base}, x10, lsl #4\n"
    load = "ldrb" if operand == 1 else "ldurh"
    return f"    {load} w10, [x20, #1]\n    add x12, {base}, x10, lsl #4\n"


def _capture(prefix, site, first=None):
    index = f"    sub w10, w9, #ARM_OP_{first}\n" if first else "    ldurh w10, [x20, #1]\n"
    ready = prefix + "valueflow_capture_enabled_" + site
    return (
        "    ldr w14, [sp, #ARM_VM_POLICY_OFF]\n"
        f"    tbnz w14, #3, {ready}\n"
        f"    b {prefix}slow\n"
        f"{ready}:\n" + index + "    ldr x12, [x22, #ARM_OFF_JSStackFrame_cur_func]\n"
        "    ldr x12, [x12, #ARM_OFF_JSObject_u_func_var_refs]\n"
        "    ldr x12, [x12, x10, lsl #3]\n"
        "    ldr x12, [x12, #ARM_OFF_JSVarRef_pvalue]\n"
    )


def _constant(operand):
    load = "ldrb" if operand == 1 else "ldur"
    return (
        f"    {load} w10, [x20, #1]\n"
        "    ldr x12, [x22, #ARM_OFF_JSFrame_bytecode]\n"
        "    ldr x12, [x12, #ARM_OFF_JSFunctionBytecode_cpool]\n"
        "    add x12, x12, x10, lsl #4\n"
    )


def _check(prefix, check):
    if not check:
        return ""
    condition = "eq" if check == 1 else "ne"
    return (
        "    ldr x15, [x12, #8]\n"
        "    cmp x15, #ARM_CONST_JS_TAG_UNINITIALIZED\n"
        f"    b.{condition} {prefix}slow\n"
    )


def _read_reference(prefix, name, width, commit, borrow):
    stem = prefix + "valueflow_reference_" + name
    text = stem + ":\n"
    if borrow:
        text += f"""#if ARM_HAS_PROPERTY_IC
    cmp x11, #ARM_CONST_JS_TAG_OBJECT
    b.ne {stem}_dup
    ldrb w14, [x20, #{width}]
    cmp w14, #ARM_OP_get_field
    b.ne {stem}_dup
    add x20, x20, #{width}
    add x26, x26, #1
    mov x0, x10
    mov x1, x11
    b {prefix}property_borrow_entry
#endif
{stem}_dup:
"""
    return (
        text
        + f"""    ldur w14, [x10, #ARM_REF_COUNT_OFFSET]
    add w14, w14, #1
    stur w14, [x10, #ARM_REF_COUNT_OFFSET]
    b {commit}
"""
    )


def _store_reference(prefix, name, width, keep, commit):
    stem = prefix + "valueflow_reference_" + name
    dup_incoming = bool(keep and name != "set_loc_uninitialized")
    if not dup_incoming:
        return f"""{stem}:
    ldr w16, [sp, #ARM_VM_POLICY_OFF]
    tbnz w16, #0, {stem}_policy_ready
    b {prefix}slow
{stem}_policy_ready:
    ldr x14, [x12]
    ldur w16, [x14, #ARM_REF_COUNT_OFFSET]
    cmp w16, #1
    b.le {stem}_last
#ifdef QJS_AARCH64_VM_INSTRUMENT
    mrs x4, tpidr_el0
    add x4, x4, :tprel_hi12:qjs_aarch64_store_counters
    add x4, x4, :tprel_lo12_nc:qjs_aarch64_store_counters
    ldr x5, [x4]
    add x5, x5, #1
    str x5, [x4]
#endif
    sub w16, w16, #1
    stur w16, [x14, #ARM_REF_COUNT_OFFSET]
    b {commit}
{stem}_last:
    mov x13, #{width}
    mov w17, #{keep}
    b {prefix}slot_last
"""
    text = f"""{stem}:
    ldr w16, [sp, #ARM_VM_POLICY_OFF]
    tbnz w16, #0, {stem}_policy_ready
    b {prefix}slow
{stem}_policy_ready:
    tbz x15, #63, {stem}_old_ready
    ldr x14, [x12]
    ldur w16, [x14, #ARM_REF_COUNT_OFFSET]
    cmp w16, #1
    b.le {stem}_last
#ifdef QJS_AARCH64_VM_INSTRUMENT
    mrs x4, tpidr_el0
    add x4, x4, :tprel_hi12:qjs_aarch64_store_counters
    add x4, x4, :tprel_lo12_nc:qjs_aarch64_store_counters
    ldr x5, [x4]
    add x5, x5, #1
    str x5, [x4]
#endif
{stem}_old_ready:
    tbz x11, #63, {stem}_new_ready
    ldur w16, [x10, #ARM_REF_COUNT_OFFSET]
    add w16, w16, #1
    stur w16, [x10, #ARM_REF_COUNT_OFFSET]
{stem}_new_ready:
    tbz x15, #63, {stem}_release_ready
// Reload after Dup because old and incoming can alias.
    ldur w16, [x14, #ARM_REF_COUNT_OFFSET]
    sub w16, w16, #1
    stur w16, [x14, #ARM_REF_COUNT_OFFSET]
{stem}_release_ready:
    b {commit}
{stem}_last:
    mov x13, #{width}
    mov w17, #{keep}
    b {prefix}slot_last
"""
    return text


def specialize(text):
    blocks, sites = [], []
    hooked_reads = {"get_loc_short", "get_arg_short", "get_loc8"}
    for prefix in [".L", ".Lpub_"]:
        for owner in ["slow", "slot_last", "property_borrow_entry"]:
            if text.count(prefix + owner + ":\n") != 1:
                raise ValueError("Review inherited observing/reference owner: " + owner)
        hot_blocks, cold_blocks = [], []
        rel_shared = prefix == ".L"
        reads = [
            ("get_loc_short", 1, _local("x23", first="get_loc0"), 0),
            ("get_arg_short", 1, _local("x24", first="get_arg0"), 0),
            ("get_loc8", 2, _local("x23", operand=1), 0),
            ("get_loc", 3, _local("x23", operand=2), 0),
            ("get_arg", 3, _local("x24", operand=2), 0),
            (
                "get_var_ref_short",
                1,
                _capture(prefix, "get_var_ref_short", "get_var_ref0"),
                0,
            ),
            ("get_var_ref", 3, _capture(prefix, "get_var_ref"), 0),
            ("push_const8", 2, _constant(1), 0),
            ("push_const", 5, _constant(4), 0),
            ("get_loc_check", 3, _local("x23", operand=2), 1),
            ("get_var_ref_check", 3, _capture(prefix, "get_var_ref_check"), 1),
        ]
        for name, width, address, check in reads:
            text, original = _rename(text, prefix, name)
            label = prefix + name
            cold = prefix + "valueflow_reference_" + name
            commit = prefix + "valueflow_commit_" + name
            if check == 1:
                load_and_check = (
                    "    ldp x10, x11, [x12]\n"
                    "    cmp x11, #ARM_CONST_JS_TAG_UNINITIALIZED\n"
                    f"    b.eq {prefix}slow\n"
                )
            else:
                load_and_check = f"{_check(prefix, check)}    ldp x10, x11, [x12]\n"
            use_shared = rel_shared and name not in hooked_reads and name != "get_arg"
            if use_shared:
                branch_ref = (
                    "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                    f"    tbnz x11, #63, {cold}\n"
                    "#else\n"
                    f"    tbnz x11, #63, .Lvf_rel_read_w{width}\n"
                    "#endif\n"
                )
            else:
                branch_ref = f"    tbnz x11, #63, {cold}\n"
            hot_blocks.append(
                f"""{label}:
{address}{load_and_check}{branch_ref}{commit}:
    stp x10, x11, [x21], #16
    add x20, x20, #{width}
    ARM_DISPATCH_NEXT 1
"""
            )
            ref_body = _read_reference(prefix, name, width, commit, True)
            if use_shared or (rel_shared and name == "get_arg"):
                cold_blocks.append(f"#ifdef QJS_AARCH64_VM_INSTRUMENT\n{ref_body}#endif\n")
            else:
                cold_blocks.append(ref_body)
            sites.append(
                dict(
                    entry=label,
                    original_entry=original,
                    width=width,
                    check=check,
                    kind="owned-read",
                    reference="original borrow/Dup with opcode-local continuation",
                )
            )
        text, original = _rename(text, prefix, "dup")
        hot_blocks.append(
            f"""{prefix}dup:
    ldp x10, x11, [x21, #-16]
    tbnz x11, #63, {prefix}valueflow_reference_dup
{prefix}valueflow_commit_dup:
    stp x10, x11, [x21], #16
    add x20, x20, #1
    ARM_DISPATCH_NEXT 1
"""
        )
        cold_blocks.append(
            _read_reference(prefix, "dup", 1, prefix + "valueflow_commit_dup", False)
        )
        sites.append(dict(entry=prefix + "dup", original_entry=original, kind="owned-dup"))
        writes = [
            ("put_loc_short", 1, 0, _local("x23", first="put_loc0"), 0),
            ("set_loc_short", 1, 1, _local("x23", first="set_loc0"), 0),
            ("put_arg_short", 1, 0, _local("x24", first="put_arg0"), 0),
            ("set_arg_short", 1, 1, _local("x24", first="set_arg0"), 0),
            ("put_loc8", 2, 0, _local("x23", operand=1), 0),
            ("set_loc8", 2, 1, _local("x23", operand=1), 0),
            ("put_loc", 3, 0, _local("x23", operand=2), 0),
            ("set_loc", 3, 1, _local("x23", operand=2), 0),
            ("put_arg", 3, 0, _local("x24", operand=2), 0),
            ("set_arg", 3, 1, _local("x24", operand=2), 0),
            (
                "put_var_ref_short",
                1,
                0,
                _capture(prefix, "put_var_ref_short", "put_var_ref0"),
                0,
            ),
            (
                "set_var_ref_short",
                1,
                1,
                _capture(prefix, "set_var_ref_short", "set_var_ref0"),
                0,
            ),
            ("put_var_ref", 3, 0, _capture(prefix, "put_var_ref"), 0),
            ("set_var_ref", 3, 1, _capture(prefix, "set_var_ref"), 0),
            ("put_loc_check", 3, 0, _local("x23", operand=2), 1),
            ("put_loc_check_init", 3, 0, _local("x23", operand=2), 2),
            ("put_var_ref_check", 3, 0, _capture(prefix, "put_var_ref_check"), 1),
            (
                "put_var_ref_check_init",
                3,
                0,
                _capture(prefix, "put_var_ref_check_init"),
                2,
            ),
            ("set_loc_uninitialized", 3, 1, _local("x23", operand=2), 0),
        ]
        for name, width, keep, address, check in writes:
            text, original = _rename(text, prefix, name)
            label = prefix + name
            cold = prefix + "valueflow_reference_" + name
            commit = prefix + "valueflow_commit_" + name
            pop = "" if keep else "    sub x21, x21, #16\n"
            incoming = (
                "    mov x10, #0\n    mov x11, #ARM_CONST_JS_TAG_UNINITIALIZED\n"
                if name == "set_loc_uninitialized"
                else "    ldp x10, x11, [x21, #-16]\n"
            )
            dup_incoming = bool(keep and name != "set_loc_uninitialized")
            if check == 2 and not dup_incoming:
                hot_blocks.append(
                    f"""{label}:
{address}{_check(prefix, check)}{incoming}{commit}:
    stp x10, x11, [x12]
{pop}    add x20, x20, #{width}
    ARM_DISPATCH_NEXT 1
"""
                )
            else:
                load_old_tag = "" if check == 1 else "    ldr x15, [x12, #8]\n"
                use_shared_wr = rel_shared and name != "set_loc_uninitialized"
                if use_shared_wr:
                    sh_tgt = f".Lvf_rel_{'set' if dup_incoming else 'put'}_w{width}"
                    if dup_incoming:
                        ref_guard = (
                            f"{load_old_tag}    orr x16, x11, x15\n"
                            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                            f"    tbnz x16, #63, {cold}\n"
                            "#else\n"
                            f"    tbnz x16, #63, {sh_tgt}\n"
                            "#endif\n"
                        )
                    else:
                        ref_guard = (
                            f"{load_old_tag}"
                            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                            f"    tbnz x15, #63, {cold}\n"
                            "#else\n"
                            f"    tbnz x15, #63, {sh_tgt}\n"
                            "#endif\n"
                        )
                else:
                    ref_guard = (
                        f"{load_old_tag}    orr x16, x11, x15\n    tbnz x16, #63, {cold}\n"
                        if dup_incoming
                        else f"{load_old_tag}    tbnz x15, #63, {cold}\n"
                    )
                hot_blocks.append(
                    f"""{label}:
{address}{_check(prefix, check)}{incoming}{ref_guard}{commit}:
    stp x10, x11, [x12]
{pop}    add x20, x20, #{width}
    ARM_DISPATCH_NEXT 1
"""
                )
                wr_body = _store_reference(prefix, name, width, keep, commit)
                if use_shared_wr:
                    cold_blocks.append(f"#ifdef QJS_AARCH64_VM_INSTRUMENT\n{wr_body}#endif\n")
                else:
                    cold_blocks.append(wr_body)
            sites.append(
                dict(
                    entry=label,
                    original_entry=original,
                    last_owner=prefix + "slot_last",
                    width=width,
                    keep=keep,
                    check=check,
                    kind="owned-slot-replacement",
                )
            )
        if rel_shared:
            shared_rel = ["#ifndef QJS_AARCH64_VM_INSTRUMENT\n"]
            for w in (1, 2, 3, 5):
                extra_lbl = ".Lvalueflow_reference_get_arg:\n" if w == 3 else ""
                shared_rel.append(
                    f"""{extra_lbl}.Lvf_rel_read_w{w}:
#if ARM_HAS_PROPERTY_IC
    cmp x11, #ARM_CONST_JS_TAG_OBJECT
    b.ne .Lvf_rel_read_w{w}_dup
    ldrb w14, [x20, #{w}]
    cmp w14, #ARM_OP_get_field
    b.ne .Lvf_rel_read_w{w}_dup
    add x20, x20, #{w}
    mov x0, x10
    mov x1, x11
    b .Lproperty_borrow_entry
#endif
.Lvf_rel_read_w{w}_dup:
    ldur w14, [x10, #ARM_REF_COUNT_OFFSET]
    add w14, w14, #1
    stur w14, [x10, #ARM_REF_COUNT_OFFSET]
    stp x10, x11, [x21], #16
    add x20, x20, #{w}
    ARM_DISPATCH_NEXT 1
"""
                )
            for w in (1, 2, 3):
                shared_rel.append(
                    f""".Lvf_rel_put_w{w}:
    ldr w16, [sp, #ARM_VM_POLICY_OFF]
    tbnz w16, #0, .Lvf_rel_put_w{w}_pol
    b .Lslow
.Lvf_rel_put_w{w}_pol:
    ldr x14, [x12]
    ldur w16, [x14, #ARM_REF_COUNT_OFFSET]
    cmp w16, #1
    b.le .Lvf_rel_put_w{w}_last
    sub w16, w16, #1
    stur w16, [x14, #ARM_REF_COUNT_OFFSET]
    stp x10, x11, [x12]
    sub x21, x21, #16
    add x20, x20, #{w}
    ARM_DISPATCH_NEXT 1
.Lvf_rel_put_w{w}_last:
    mov x13, #{w}
    mov w17, #0
    b .Lslot_last
.Lvf_rel_set_w{w}:
    ldr w16, [sp, #ARM_VM_POLICY_OFF]
    tbnz w16, #0, .Lvf_rel_set_w{w}_pol
    b .Lslow
.Lvf_rel_set_w{w}_pol:
    tbz x15, #63, .Lvf_rel_set_w{w}_old
    ldr x14, [x12]
    ldur w16, [x14, #ARM_REF_COUNT_OFFSET]
    cmp w16, #1
    b.le .Lvf_rel_set_w{w}_last
.Lvf_rel_set_w{w}_old:
    tbz x11, #63, .Lvf_rel_set_w{w}_new
    ldur w16, [x10, #ARM_REF_COUNT_OFFSET]
    add w16, w16, #1
    stur w16, [x10, #ARM_REF_COUNT_OFFSET]
.Lvf_rel_set_w{w}_new:
    tbz x15, #63, .Lvf_rel_set_w{w}_rel
    ldur w16, [x14, #ARM_REF_COUNT_OFFSET]
    sub w16, w16, #1
    stur w16, [x14, #ARM_REF_COUNT_OFFSET]
.Lvf_rel_set_w{w}_rel:
    stp x10, x11, [x12]
    add x20, x20, #{w}
    ARM_DISPATCH_NEXT 1
.Lvf_rel_set_w{w}_last:
    mov x13, #{w}
    mov w17, #1
    b .Lslot_last
"""
                )
            for idx in range(4):
                off = idx * 16
                hot_blocks.append(
                    f"""#ifndef QJS_AARCH64_VM_INSTRUMENT
.Lfast_get_loc{idx}:
    ldp x10, x11, [x23, #{off}]
    tbnz x11, #63, .Lvalueflow_reference_get_loc_short
    stp x10, x11, [x21], #16
    add x20, x20, #1
    ARM_DISPATCH_NEXT 1
.Lfast_get_arg{idx}:
    ldp x10, x11, [x24, #{off}]
    tbnz x11, #63, .Lvalueflow_reference_get_arg_short
    stp x10, x11, [x21], #16
    add x20, x20, #1
    ARM_DISPATCH_NEXT 1
.Lfast_put_loc{idx}:
    ldp x10, x11, [x21, #-16]
    ldr x15, [x23, #{off + 8}]
    tbnz x15, #63, .Lvf_rel_put_loc{idx}
    stp x10, x11, [x23, #{off}]
    sub x21, x21, #16
    add x20, x20, #1
    ARM_DISPATCH_NEXT 1
.Lfast_set_loc{idx}:
    ldp x10, x11, [x21, #-16]
    ldr x15, [x23, #{off + 8}]
    orr x16, x11, x15
    tbnz x16, #63, .Lvf_rel_set_loc{idx}
    stp x10, x11, [x23, #{off}]
    add x20, x20, #1
    ARM_DISPATCH_NEXT 1
#endif
"""
                )
                addr_ins = "    mov x12, x23" if idx == 0 else f"    add x12, x23, #{off}"
                shared_rel.append(
                    f""".Lvf_rel_put_loc{idx}:
{addr_ins}
    b .Lvf_rel_put_w1
.Lvf_rel_set_loc{idx}:
{addr_ins}
    b .Lvf_rel_set_w1
"""
                )
            hot_blocks.append(
                """#ifndef QJS_AARCH64_VM_INSTRUMENT
.Lfast_push_0:
    stp xzr, xzr, [x21], #16
    add x20, x20, #1
    ARM_DISPATCH_NEXT 1
.Lfast_push_1:
    mov x10, #1
    stp x10, xzr, [x21], #16
    add x20, x20, #1
    ARM_DISPATCH_NEXT 1
#endif
"""
            )
            shared_rel.append("#endif\n")
            cold_blocks.extend(shared_rel)
        blocks.extend(hot_blocks)
        blocks.extend(cold_blocks)
    if len(sites) != 62:
        raise ValueError("Review complete ordinary/published value-flow family")
    return text, "\n".join(blocks), sites


def cold_operator_modes(operators):
    """Keep operation selection out of already proven numeric success paths."""
    exits = []
    for prefix in [".L", ".Lpub_"]:
        for op, mode in [("add", 0), ("sub", 1), ("mul", 2), ("div", 3)]:
            entry = f"{prefix}{op}:\n    mov w17, #{mode}\n"
            if operators.count(entry) != 1:
                raise ValueError("Review operator-local mode")
            operators = operators.replace(entry, f"{prefix}{op}:\n", 1)
            first = operators.index(prefix + op + ":\n")
            target = f"    b.ne {prefix}binary_float\n"
            at = operators.index(target, first)
            cold = prefix + "valueflow_nonnumber_" + op
            operators = operators[:at] + operators[at:].replace(target, f"    b.ne {cold}\n", 1)
            exits.append(f"{cold}:\n    mov w17, #{mode}\n    b {prefix}binary_float\n")
    return operators + "\n".join(exits)
