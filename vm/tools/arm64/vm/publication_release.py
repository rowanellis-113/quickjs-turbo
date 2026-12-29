"""Publication release unification helpers for ARM64 Fast VM."""

import re
from arm64.vm.specialize import _replace_exact


def _unify_publication_release(text, output, op_ids, has_property_ic=True):
    # 1. Proxy x25 == dirty guard (sp-independent)
    proxies_path = output / "interpreter-aarch64-publication-proxies.inc"
    proxies_text = proxies_path.read_text()
    proxy_stems = re.findall(r"qjs_aarch64_publish_before_([A-Za-z0-9_]+):", proxies_text)
    if len(proxy_stems) != 29:
        raise ValueError(f"Expected 29 publication proxies, got {len(proxy_stems)}")
    proxies_new, n_prox = re.subn(
        r"(    adrp x10, qjs_aarch64_publish_clean\n"
        r"    add x10, x10, :lo12:qjs_aarch64_publish_clean\n"
        r"    cmp x25, x10\n"
        r"    b\.eq \.Lproxy_(\d+)_clean\n"
        r"    mov x25, x10\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        r"\1"
        r"#else\n"
        r"    tbz x25, #11, .Lproxy_\2_clean\n"
        r"    bic x25, x25, #0x800\n"
        r"#endif\n",
        proxies_text,
    )
    if n_prox != 29:
        raise ValueError(f"Expected 29 proxy guards inserted, got {n_prox}")
    proxies_new = _replace_exact(
        proxies_new,
        "    b JS_FrameInterpProperty_call_constructor\n",
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        "    b JS_FrameInterpProperty_call_constructor\n"
        "#else\n"
        "    b JS_FastConstructCall\n"
        "#endif\n",
        1,
        "construct proxy fast target",
    )
    proxies_path.write_text(proxies_new)

    # 2. Release dirty table unification (keep only the 11 publication-mutating slots)
    ptab_path = output / "interpreter-aarch64-publication-tables.inc"
    ptab_lines = ptab_path.read_text().splitlines()
    clean_idx = ptab_lines.index("qjs_aarch64_publish_clean:")
    dirty_idx = ptab_lines.index("qjs_aarch64_publish_dirty:")
    clean_words = ptab_lines[clean_idx + 1 : clean_idx + 257]
    dirty_words = ptab_lines[dirty_idx + 1 : dirty_idx + 257]
    keep_slots = {
        op_ids[k]
        for k in (
            "call_constructor",
            "call",
            "call_method",
            "tail_call",
            "tail_call_method",
            "return",
            "return_undef",
            "call0",
            "call1",
            "call2",
            "call3",
        )
    }
    rel_dirty_words = []
    for i in range(256):
        if i in keep_slots:
            rel_dirty_words.append(dirty_words[i])
        else:
            lbl = clean_words[i].strip()
            if not lbl.startswith(".word ") or " - qjs_aarch64_publish_clean" not in lbl:
                raise ValueError(f"Unexpected clean table line {i}: {lbl}")
            rel_dirty_words.append(
                "    " + lbl.replace(" - qjs_aarch64_publish_clean", " - qjs_aarch64_publish_dirty")
            )
    typeof_slot = op_ids["typeof"]
    pbi_slot = op_ids["push_bigint_i32"]
    def_field_slot = op_ids["define_field"]
    dirty_words[typeof_slot] = "    .word .Lpub_literal_typeof - qjs_aarch64_publish_dirty"
    dirty_words[pbi_slot] = "    .word .Lpub_slow - qjs_aarch64_publish_dirty"
    clean_prefix = list(ptab_lines[: dirty_idx + 1])
    if (
        ".Lliteral_define_field - qjs_aarch64_publish_clean"
        in clean_prefix[clean_idx + 1 + def_field_slot]
    ):
        clean_prefix[clean_idx + 1 + def_field_slot] = (
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "    .word .Lliteral_define_field - qjs_aarch64_publish_clean\n"
            "#else\n"
            "    .word .Lfast_define_field - qjs_aarch64_publish_clean\n"
            "#endif"
        )
        rel_dirty_words[def_field_slot] = (
            "    .word .Lfast_define_field - qjs_aarch64_publish_dirty"
        )
    clean_prefix[clean_idx + 1 + typeof_slot] = (
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        "    .word .Lliteral_typeof - qjs_aarch64_publish_clean\n"
        "#else\n"
        "    .word .Lfast_typeof - qjs_aarch64_publish_clean\n"
        "#endif"
    )
    clean_prefix[clean_idx + 1 + pbi_slot] = (
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        "    .word .Lslow - qjs_aarch64_publish_clean\n"
        "#else\n"
        "    .word .Lfast_push_bigint_i32 - qjs_aarch64_publish_clean\n"
        "#endif"
    )
    iter_fast_ops = (
        ("catch", ".Lfast_iter_catch"),
        ("gosub", ".Lfast_iter_gosub"),
        ("ret", ".Lfast_iter_ret"),
        ("nip_catch", ".Lfast_iter_nip_catch"),
        ("check_object", ".Lfast_iter_check_object"),
        ("for_of_start", ".Lfast_for_of_start"),
        ("for_of_next", ".Lfast_for_of_next"),
        ("iterator_close", ".Lfast_iterator_close"),
    )
    for op_name, fast_lbl in iter_fast_ops:
        slot = op_ids[op_name]
        if (
            f".Literator_{op_name} - qjs_aarch64_publish_clean"
            in clean_prefix[clean_idx + 1 + slot]
        ):
            clean_prefix[clean_idx + 1 + slot] = (
                "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                f"    .word .Literator_{op_name} - qjs_aarch64_publish_clean\n"
                "#else\n"
                f"    .word {fast_lbl} - qjs_aarch64_publish_clean\n"
                "#endif"
            )
            rel_dirty_words[slot] = f"    .word {fast_lbl} - qjs_aarch64_publish_dirty"
    slow_direct_ops = (
        ("rest", ".Lfast_rest"),
        ("append", ".Lfast_append"),
        ("apply", ".Lfast_apply"),
        ("array_from", ".Lfast_array_from"),
        ("define_array_el", ".Lfast_define_array_el"),
        ("for_in_start", ".Lfast_for_in_start"),
        ("for_in_next", ".Lfast_for_in_next"),
        ("copy_data_properties", ".Lfast_copy_data_properties"),
        ("delete", ".Lfast_delete"),
        ("in", ".Lfast_in"),
        ("fclosure", ".Lfast_fclosure8"),
        ("fclosure8", ".Lfast_fclosure8"),
        ("check_brand", ".Lfast_check_brand"),
        ("add_brand", ".Lfast_add_brand"),
        ("get_private_field", ".Lfast_get_private_field"),
        ("put_private_field", ".Lfast_put_private_field"),
        ("define_private_field", ".Lfast_define_private_field"),
        ("plus", ".Lfast_plus"),
        ("close_loc", ".Lfast_close_loc"),
        ("pow", ".Lfast_pow"),
        ("nip1", ".Lfast_nip1"),
        ("dup3", ".Lfast_dup3"),
        ("insert4", ".Lfast_insert4"),
        ("perm4", ".Lfast_perm4"),
        ("perm5", ".Lfast_perm5"),
        ("swap2", ".Lfast_swap2"),
        ("rot3l", ".Lfast_rot3l"),
        ("rot4l", ".Lfast_rot4l"),
        ("rot5l", ".Lfast_rot5l"),
    )
    for op_name, fast_lbl in slow_direct_ops:
        slot = op_ids[op_name]
        if ".Lslow - qjs_aarch64_publish_clean" in clean_prefix[clean_idx + 1 + slot]:
            clean_prefix[clean_idx + 1 + slot] = (
                "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                "    .word .Lslow - qjs_aarch64_publish_clean\n"
                "#else\n"
                f"    .word {fast_lbl} - qjs_aarch64_publish_clean\n"
                "#endif"
            )
            rel_dirty_words[slot] = f"    .word {fast_lbl} - qjs_aarch64_publish_dirty"
    short_fast_ops = [
        ("push_0", ".Lpush_small", ".Lfast_push_0"),
        ("push_1", ".Lpush_small", ".Lfast_push_1"),
        ("push_i8", ".Lpush_i8", ".Lfast_push_i8"),
        ("push_i16", ".Lpush_i16", ".Lfast_push_i16"),
    ]
    for idx in range(4):
        short_fast_ops.extend(
            [
                (f"get_loc{idx}", ".Lget_loc_short", f".Lfast_get_loc{idx}"),
                (f"get_arg{idx}", ".Lget_arg_short", f".Lfast_get_arg{idx}"),
                (f"put_loc{idx}", ".Lput_loc_short", f".Lfast_put_loc{idx}"),
                (f"set_loc{idx}", ".Lset_loc_short", f".Lfast_set_loc{idx}"),
            ]
        )
    for op_name, old_lbl, fast_lbl in short_fast_ops:
        slot = op_ids[op_name]
        if f"{old_lbl} - qjs_aarch64_publish_clean" not in clean_prefix[clean_idx + 1 + slot]:
            raise ValueError(
                f"Unexpected clean slot for {op_name}: {clean_prefix[clean_idx + 1 + slot]}"
            )
        clean_prefix[clean_idx + 1 + slot] = (
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            f"    .word {old_lbl} - qjs_aarch64_publish_clean\n"
            "#else\n"
            f"    .word {fast_lbl} - qjs_aarch64_publish_clean\n"
            "#endif"
        )
        rel_dirty_words[slot] = f"    .word {fast_lbl} - qjs_aarch64_publish_dirty"
    new_ptab = (
        clean_prefix
        + ["#ifdef QJS_AARCH64_VM_INSTRUMENT"]
        + dirty_words
        + ["#else"]
        + rel_dirty_words
        + ["#endif"]
        + ptab_lines[dirty_idx + 257 :]
    )
    ptab_path.write_text("\n".join(new_ptab) + "\n")
    disp_path = output / "interpreter-aarch64-dispatch.inc"
    disp_lines = disp_path.read_text().splitlines()
    if len(disp_lines) != 256:
        raise ValueError("Unexpected line count in interpreter-aarch64-dispatch.inc")
    if disp_lines[def_field_slot].strip() == ".word .Lliteral_define_field - .Ldispatch_table":
        disp_lines[def_field_slot] = (
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            ".word .Lliteral_define_field - .Ldispatch_table\n"
            "#else\n"
            ".word .Lfast_define_field - .Ldispatch_table\n"
            "#endif"
        )
    for op_name, fast_lbl in slow_direct_ops:
        slot = op_ids[op_name]
        if disp_lines[slot].strip() == ".word .Lslow - .Ldispatch_table":
            disp_lines[slot] = (
                "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                ".word .Lslow - .Ldispatch_table\n"
                "#else\n"
                f".word {fast_lbl} - .Ldispatch_table\n"
                "#endif"
            )
    for op_name, old_lbl, fast_lbl in short_fast_ops:
        slot = op_ids[op_name]
        if disp_lines[slot].strip() != f".word {old_lbl} - .Ldispatch_table":
            raise ValueError(f"Unexpected dispatch slot for {op_name}: {disp_lines[slot]}")
        disp_lines[slot] = (
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            f".word {old_lbl} - .Ldispatch_table\n"
            "#else\n"
            f".word {fast_lbl} - .Ldispatch_table\n"
            "#endif"
        )
    disp_text = "\n".join(disp_lines) + "\n"
    disp_text = _replace_exact(
        disp_text,
        ".word .Lfast_typeof - .Ldispatch_table",
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        ".word .Lliteral_typeof - .Ldispatch_table\n"
        "#else\n"
        ".word .Lfast_typeof - .Ldispatch_table\n"
        "#endif",
        1,
        "typeof instrument dispatch",
    )
    disp_text = _replace_exact(
        disp_text,
        ".word .Lfast_push_bigint_i32 - .Ldispatch_table",
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        ".word .Lslow - .Ldispatch_table\n"
        "#else\n"
        ".word .Lfast_push_bigint_i32 - .Ldispatch_table\n"
        "#endif",
        1,
        "push_bigint_i32 instrument dispatch",
    )
    for op_name, fast_lbl in iter_fast_ops:
        old_disp = f".word .Literator_{op_name} - .Ldispatch_table"
        if old_disp in disp_text:
            disp_text = _replace_exact(
                disp_text,
                old_disp,
                "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                f"{old_disp}\n"
                "#else\n"
                f".word {fast_lbl} - .Ldispatch_table\n"
                "#endif",
                1,
                f"{op_name} fast dispatch",
            )
    disp_path.write_text(disp_text)

    # 3. Rewrite non-pub_ `bl JS_<stem>` (for 29 proxy stems) after `.Lpublication_selected:`
    #    Skip lines inside existing #ifdef QJS_AARCH64_VM_INSTRUMENT blocks or inside .Lpub_ handlers.
    stem_set = set(proxy_stems)
    out_lines = []
    after_sel = False
    cond_stack = []
    in_pub_handler = False
    for line in text.splitlines():
        s = line.strip()
        if s == ".Lpublication_selected:":
            after_sel = True
        if s.startswith("#ifdef ") or s.startswith("#ifndef ") or s.startswith("#if "):
            cond_stack.append(s)
        elif s == "#else":
            if cond_stack:
                cond_stack[-1] = "ELSE:" + cond_stack[-1]
        elif s == "#endif":
            if cond_stack:
                cond_stack.pop()
        if re.match(r"^\.[A-Za-z0-9_]+:$", s):
            if (
                s.startswith(".Lpub_fast_")
                or s.startswith(".Lpub_")
                and not s.startswith(".Lpub_call")
                and not s.startswith(".Lpub_return")
            ):
                in_pub_handler = True
            else:
                in_pub_handler = s.startswith(".Lpub_") or s.startswith(".Lknown_")
        in_inst_only = any(c == "#ifdef QJS_AARCH64_VM_INSTRUMENT" for c in cond_stack)
        if after_sel and not in_inst_only and not in_pub_handler:
            m = re.match(r"^    bl JS_([A-Za-z0-9_]+)$", line)
            if m and m.group(1) in stem_set:
                st = m.group(1)
                out_lines.append("#ifdef QJS_AARCH64_VM_INSTRUMENT")
                out_lines.append(f"    bl JS_{st}")
                out_lines.append("#else")
                out_lines.append(f"    bl qjs_aarch64_publish_before_{st}")
                out_lines.append("#endif")
                continue
        out_lines.append(line)
    text = "\n".join(out_lines) + "\n"

    # 4. Wrap dead .Lpub_* and superseded original ranges inside #ifdef QJS_AARCH64_VM_INSTRUMENT ... #endif
    dead_ranges = [
        (
            "dead vf original gets",
            "\n.Lvalueflow_original_get_loc_short:\n",
            "\n.Lcopy_value:\n",
            1,
            1,
        ),
        (
            "dead vf original dup",
            "\n.Lvalueflow_original_dup:\n",
            "\n.Ldrop:\n",
            1,
            1,
        ),
        (
            "dead vf original slot_store",
            "\n.macro ARM_SLOT_STORE ",
            "\n.Linc_loc:\n",
            1,
            1,
        ),
        (
            "dead vf original ref/checked/const",
            "\n.macro ARM_REF_SLOT ",
            "\n.Lpush_this:\n",
            1,
            1,
        ),
        (
            "dead iterator_catch_gosub",
            "\n.Literator_catch:\n",
            "\n.Literator_ret:\n",
            1,
            1,
        ),
        (
            "dead linear_return original",
            "\n.Llinear_return_original_prepare:\n",
            "\n.Lreturn_fallback:\n",
            1,
            1,
        ),
        (
            "dead arguments_length",
            "\n.Larguments_length:\n",
            "\n.Larguments_length_class:\n",
            1,
            1,
        ),
        (
            "dead literal_typeof",
            "\n.Lliteral_typeof:\n",
            "\n.Lliteral_typeof_is_function:\n",
            1,
            1,
        ),
        (
            "pub range 1 (push_i8 .. call_forward_guard)",
            "\n.Lpub_push_i8:\n",
            "\n/* Genuine original Function.prototype.call gate.",
            1,
            1,
        ),
        (
            "pub range 2 (iterator_for_of_start .. call_short)",
            "\n/* Accepted typed synchronous iterator/checkpoint boundaries. MIT. */\n#if ARM_HAS_ITERATORS\n.Lpub_iterator_for_of_start:",
            "\n/* Native prepared child frames,",
            1,
            1,
        ),
        (
            "dead pub linear_return original",
            "\n.Lpub_linear_return_original_prepare:\n",
            "\n.Lpub_return_fallback:\n",
            1,
            1,
        ),
        (
            "pub range 3 (regexp .. arguments_guard)",
            "\n/* Complete source-owned regexp opcode bridge;MIT. No immediate operands. */\n.Lpub_regexp:",
            "\n/* Original arguments prefix admission and typed same-activation builder. MIT. */\n#if ARM_HAS_ARGUMENTS\n.Lpub_arguments_guard:",
            1,
            1,
        ),
        (
            "pub range 4 (pub_get_array_el .. pub_arguments_length)",
            "\n.Lpub_get_array_el:\n",
            "\n#endif\n\n/* Original intrinsic apply guard",
            1,
            1,
        ),
        (
            "pub range 5 (indexed_get_array_el .. AAPCS64 result)",
            "\n/* Original indexed-storage algorithms; actual measured AAPCS64 VM. MIT. */\n#if ARM_HAS_INDEXED\n.Lpub_indexed_get_array_el:",
            "\n/* Standard AAPCS64 JSValue result x0/x1.",
            1,
            2,
        ),
        (
            "pub range 6 (property_ic .. known_return)",
            "\n/* Bytecode-owned by-id PIC hits over actual target types. MIT.",
            "\n.Lknown_return:\n",
            2,
            1,
        ),
        (
            "dead known linear_return original",
            "\n.Lknown_linear_return_original_prepare:\n",
            "\n.Lknown_return_fallback:\n",
            1,
            1,
        ),
        (
            "dead known_construct_call",
            "\n.Lknown_construct_call:\n",
            "\n.Lknown_construct_return:\n",
            1,
            1,
        ),
        (
            "pub range 7a (number_local_1_overflow .. add)",
            "\n.Lnumber_local_1_overflow:\n",
            "\n.Ladd:\n",
            1,
            1,
        ),
        (
            "pub range 7b (pub_add .. valueflow_nonnumber_add)",
            "\n.Lpub_add:\n",
            "\n.Lvalueflow_nonnumber_add:\n",
            1,
            1,
        ),
        (
            "pub range 7b (pub_valueflow_nonnumber_add .. get_loc_short)",
            "\n.Lpub_valueflow_nonnumber_add:\n",
            "\n.Lget_loc_short:\n",
            1,
            1,
        ),
        (
            "pub range 7c (pub_get_loc_short .. return_prepare)",
            "\n.Lpub_get_loc_short:\n",
            "\n.Lreturn_prepare:\n",
            1,
            1,
        ),
    ]

    def find_nth(hay, sub, n):
        pos = -1
        for _ in range(n):
            pos = hay.find(sub, pos + 1)
            if pos < 0:
                return -1
        return pos

    for desc, s_mark, e_mark, s_nth, e_nth in dead_ranges:
        s_idx = find_nth(text, s_mark, s_nth)
        if s_idx < 0:
            raise ValueError(f"Missing start marker for {desc}")
        e_idx = (
            text.find(e_mark, s_idx + len(s_mark)) if e_nth == 1 else find_nth(text, e_mark, e_nth)
        )
        if e_idx < 0 or e_idx <= s_idx:
            raise ValueError(f"Missing/invalid end marker for {desc}")
        body = text[s_idx:e_idx]
        text = (
            text[:s_idx]
            + "\n#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            + body
            + "\n#endif\n"
            + text[e_idx:]
        )

    # 4b. Wave 3 Release optimizations:
    #     - 8 KB-aligned bit-11 publication checks in ARM_COMPARE_STAT & inline syncs
    #     - Strip per-opcode policy loads covered by init-time table patching (bits 16, 3, 1)
    #     - Relocate remaining inherited x28/w28 scratch uses to [sp, #104] / w14 / w15 / w17 bit 3
    text = _replace_exact(
        text,
        "    adrp x15, qjs_aarch64_publish_dirty\n"
        "    add x15, x15, :lo12:qjs_aarch64_publish_dirty\n"
        "    cmp x25, x15\n"
        "    b.ne .Lcmp_stat_retry\\@\n",
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        "    adrp x15, qjs_aarch64_publish_dirty\n"
        "    add x15, x15, :lo12:qjs_aarch64_publish_dirty\n"
        "    cmp x25, x15\n"
        "    b.ne .Lcmp_stat_retry\\@\n"
        "#else\n"
        "    tbz x25, #11, .Lcmp_stat_retry\\@\n"
        "#endif\n",
        1,
        "ARM_COMPARE_STAT bit-11 dirty check",
    )
    text = _replace_exact(
        text,
        ".macro ARM_IF name, width, want\n"
        ".L\\name:\n"
        "    ldr w14, [sp, #ARM_VM_POLICY_OFF]\n"
        "    tbz w14, #1, .Lslow\n",
        ".macro ARM_IF name, width, want\n"
        ".L\\name:\n"
        "#if defined(QJS_AARCH64_VM_INSTRUMENT) || !ARM_HAS_LITERALS\n"
        "    ldr w14, [sp, #ARM_VM_POLICY_OFF]\n"
        "    tbz w14, #1, .Lslow\n"
        "#endif\n",
        1,
        "ARM_IF init-time policy bit 1",
    )
    text, n_pol16 = re.subn(
        r"(?m)^(\.Lscalar_[A-Za-z0-9_]+:\n)(    ldr w12, \[sp, #ARM_VM_POLICY_OFF\]\n    tbz w12, #16, \.Lslow\n)",
        r"\1#ifdef QJS_AARCH64_VM_INSTRUMENT\n\2#endif\n",
        text,
    )
    if n_pol16 != 22:
        raise ValueError(f"Expected 22 scalar_ops policy checks stripped, got {n_pol16}")
    text, n_pol3 = re.subn(
        r"(?m)^(    ldr w14, \[sp, #ARM_VM_POLICY_OFF\]\n"
        r"    tbnz w14, #3, \.Lvalueflow_capture_enabled_[A-Za-z0-9_]+\n"
        r"    b \.Lslow\n"
        r"\.Lvalueflow_capture_enabled_[A-Za-z0-9_]+:\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#endif\n",
        text,
    )
    if n_pol3 != 9:
        raise ValueError(f"Expected 9 capture policy checks stripped, got {n_pol3}")

    # Relocate inherited x28/w28 scratch uses in Release so x28 stays pinned to frame->bytecode->realm.
    # Keep prologue `mov x28, #0` (first occurrence before .Lreload) untouched.
    sel_pos = text.index(".Lpublication_selected:")
    head_pro, body_vm = text[:sel_pos], text[sel_pos:]
    # Prologue mov x28, #0 is right after .Lpublication_selected: (first 10 lines); skip past .Lreload:
    reload_pos = body_vm.index(".Lreload:")
    head_all = head_pro + body_vm[:reload_pos]
    body_vm = body_vm[reload_pos:]

    body_vm, _ = re.subn(
        r"(?m)^(    mov x28, #0\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    mov w28, #0\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n    str wzr, [sp, #104]\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    mov w28, #1\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n    mov w14, #1\n    str w14, [sp, #104]\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    cbnz w28, \.L[A-Za-z0-9_]*counted\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    cbz w28, (\.L[A-Za-z0-9_]*slow)\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n    ldr w14, [sp, #104]\n    cbz w14, \2\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    ldrh w28, \[x22, #ARM_OFF_JSFrame_pending\]\n    and w9, w28, #0x7fff\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n    ldrh w14, [x22, #ARM_OFF_JSFrame_pending]\n    and w9, w14, #0x7fff\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    and w9, w28, #0x7fff\n"
        r"    sub x21, x24, x9, lsl #4\n"
        r"    strh wzr, \[x22, #ARM_OFF_JSFrame_pending\]\n"
        r"    ldr x23, \[x22, #ARM_OFF_JSStackFrame_var_buf\]\n"
        r"    ldr x24, \[x22, #ARM_OFF_JSStackFrame_arg_buf\]\n"
        r"    tbnz w28, #15, (\.L[A-Za-z0-9_]+_tail_parent)\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n"
        r"    ldrh w14, [x22, #ARM_OFF_JSFrame_pending]\n"
        r"    and w9, w14, #0x7fff\n"
        r"    sub x21, x24, x9, lsl #4\n"
        r"    strh wzr, [x22, #ARM_OFF_JSFrame_pending]\n"
        r"    ldr x23, [x22, #ARM_OFF_JSStackFrame_var_buf]\n"
        r"    ldr x24, [x22, #ARM_OFF_JSStackFrame_arg_buf]\n"
        r"    tbnz w14, #15, \2\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    strh wzr, \[x22, #ARM_OFF_JSFrame_pending\]\n"
        r"    ldr x23, \[x22, #ARM_OFF_JSStackFrame_var_buf\]\n"
        r"    ldr x24, \[x22, #ARM_OFF_JSStackFrame_arg_buf\]\n"
        r"    tbnz w28, #15, (\.L[A-Za-z0-9_]*host_return_tail)\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n"
        r"    ldrh w14, [x22, #ARM_OFF_JSFrame_pending]\n"
        r"    strh wzr, [x22, #ARM_OFF_JSFrame_pending]\n"
        r"    ldr x23, [x22, #ARM_OFF_JSStackFrame_var_buf]\n"
        r"    ldr x24, [x22, #ARM_OFF_JSStackFrame_arg_buf]\n"
        r"    tbnz w14, #15, \2\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    mov w28, w0\n"
        r"    orr w28, w28, w17, lsl #16\n"
        r"    sub x14, x1, x20\n"
        r"    orr w28, w28, w14, lsl #24\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n"
        r"    mov w15, w0\n"
        r"    orr w15, w15, w17, lsl #16\n"
        r"    sub x14, x1, x20\n"
        r"    orr w15, w15, w14, lsl #24\n"
        r"    str w15, [sp, #104]\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    uxth w0, w28\n"
        r"    ubfx w17, w28, #16, #2\n"
        r"    lsr w14, w28, #24\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n"
        r"    ldr w15, [sp, #104]\n"
        r"    uxth w0, w15\n"
        r"    ubfx w17, w15, #16, #2\n"
        r"    lsr w14, w15, #24\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    lsl x28, x17, #32\n"
        r"    orr x28, x28, x0\n"
        r"    ldr x0, \[x26, #ARM_OFF_JSFunctionBytecode_realm\]\n"
        r"    mov w5, w28\n"
        r"    mov x6, x2\n"
        r"    mov x1, x3\n"
        r"    mov x2, x4\n"
        r"    mov x3, #0\n"
        r"    mov x4, #ARM_CONST_JS_TAG_UNDEFINED\n"
        r"    tbz x28, #32, (\.L[A-Za-z0-9_]*call_leaf_this_ready)\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n"
        r"    lsl x14, x17, #32\n"
        r"    orr x14, x14, x0\n"
        r"    str x14, [sp, #104]\n"
        r"    mov x0, x28\n"
        r"    mov w5, w14\n"
        r"    mov x6, x2\n"
        r"    mov x1, x3\n"
        r"    mov x2, x4\n"
        r"    mov x3, #0\n"
        r"    mov x4, #ARM_CONST_JS_TAG_UNDEFINED\n"
        r"    tbz x14, #32, \2\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    lsr x17, x28, #32\n"
        r"    and w9, w17, #1\n"
        r"    add w9, w9, w28\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n"
        r"    ldr x14, [sp, #104]\n"
        r"    lsr x17, x14, #32\n"
        r"    and w9, w17, #1\n"
        r"    add w9, w9, w14\n#endif\n",
        body_vm,
    )
    body_vm, _ = re.subn(
        r"(?m)^(    mov w0, w28\n"
        r"    lsr x17, x28, #32\n"
        r"    orr x28, x28, #0x4000000000000000\n)",
        r"#ifdef QJS_AARCH64_VM_INSTRUMENT\n\1#else\n"
        r"    ldr x14, [sp, #104]\n"
        r"    mov w0, w14\n"
        r"    lsr x17, x14, #32\n"
        r"    orr w17, w17, #8\n#endif\n",
        body_vm,
    )
    text = head_all + body_vm

    # 4c. Streamline Known linear_return non-root pop (drop taken `b pop_ready` + redundant `cbz x4`)
    old_kpop = (
        "    cbz x4, .Lknown_linear_return_pop_publish_root_pop\n"
        "    b .Lknown_linear_return_pop_publish_pop_ready\n"
        ".Lknown_linear_return_pop_publish_root_pop:\n"
        "    ldr x11, [x19, #ARM_OFF_JSFrameRegisterState_rt]\n"
        "    ldr x12, [x22, #ARM_OFF_JSStackFrame_prev_frame]\n"
        "    str x12, [x11, #ARM_OFF_JSRuntime_current_stack_frame]\n"
        "    adrp x25, qjs_aarch64_publish_clean\n"
        "    add x25, x25, :lo12:qjs_aarch64_publish_clean\n"
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        "    mrs x9, tpidr_el0\n"
        "    add x9, x9, :tprel_hi12:qjs_aarch64_publish_counters\n"
        "    add x9, x9, :tprel_lo12_nc:qjs_aarch64_publish_counters\n"
        "    ldr x10, [x9, #72]\n"
        "    add x10, x10, #1\n"
        "    str x10, [x9, #72]\n"
        "#endif\n"
        ".Lknown_linear_return_pop_publish_pop_ready:\n"
        "    str x4, [x19, #ARM_OFF_JSFrameRegisterState_frame]\n"
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
        "    ldr x10, [sp, #104]\n"
        "    add x10, x10, #1\n"
        "    str x10, [sp, #104]\n"
        "#endif\n"
        "    cbz x4, .Lknown_linear_return_root\n"
    )
    new_kpop = (
        "#ifdef QJS_AARCH64_VM_INSTRUMENT\n" + old_kpop + "#else\n"
        "    cbz x4, .Lknown_linear_return_pop_publish_root_pop\n"
        "    str x4, [x19, #ARM_OFF_JSFrameRegisterState_frame]\n"
        "#endif\n"
    )
    text = _replace_exact(text, old_kpop, new_kpop, 1, "known linear_return non-root fallthrough")
    text = _replace_exact(
        text,
        ".Lknown_linear_return_root:\n",
        "#ifndef QJS_AARCH64_VM_INSTRUMENT\n"
        ".Lknown_linear_return_pop_publish_root_pop:\n"
        "    ldr x11, [x19, #ARM_OFF_JSFrameRegisterState_rt]\n"
        "    ldr x12, [x22, #ARM_OFF_JSStackFrame_prev_frame]\n"
        "    str x12, [x11, #ARM_OFF_JSRuntime_current_stack_frame]\n"
        "    bic x25, x25, #0x800\n"
        "    str xzr, [x19, #ARM_OFF_JSFrameRegisterState_frame]\n"
        "#endif\n"
        ".Lknown_linear_return_root:\n",
        1,
        "known linear_return root_pop fallthrough",
    )

    # 5. Rewrite Release-active relative dispatch/publication table loads into 8-byte .Lfast_*_ptrs,
    #    collapse inline 8 KB-aligned dirty syncs & dirty sets, fold x28 = ctx loads, and apply
    #    automated Release AArch64 ISA peepholes (pre-indexed dispatch, literal pool, ldp/stp, fallthrough b)!
    lines = text.splitlines()
    rewritten_lines = []
    cond_stack = []
    in_env_init = False
    in_macro = False
    past_vm_end = False
    i = 0
    while i < len(lines):
        ln = lines[i]
        st = ln.strip()
        if st == ".Lfast_vm_leaf_env_init:":
            in_env_init = True
        elif st == "b .Lfast_vm_leaf_env_ready":
            in_env_init = False
        if st.startswith(".macro "):
            in_macro = True
        elif st == ".endm":
            in_macro = False
        if st == "qjs_aarch64_vm_end:":
            past_vm_end = True
        if st.startswith("#ifdef ") or st.startswith("#ifndef ") or st.startswith("#if "):
            if "QJS_AARCH64_VM_INSTRUMENT" in st:
                if "!defined(QJS_AARCH64_VM_INSTRUMENT)" in st or st.startswith("#ifndef "):
                    kind = "inst_false"
                else:
                    kind = "inst_true"
            else:
                kind = "other"
            cond_stack.append(kind)
        elif st == "#else":
            if cond_stack:
                if cond_stack[-1] == "inst_true":
                    cond_stack[-1] = "inst_false"
                elif cond_stack[-1] == "inst_false":
                    cond_stack[-1] = "inst_true"
        elif st == "#endif":
            if cond_stack:
                cond_stack.pop()

        in_inst = any(c == "inst_true" for c in cond_stack)
        rel_only = any(c == "inst_false" for c in cond_stack)
        if not in_inst and not in_env_init and not in_macro and not past_vm_end:
            # 5a. Collapse 9-insn inline publish-sync to 2 insns (bit-11 aligned tables)
            if (
                i + 8 < len(lines)
                and ln == "    adrp x10, qjs_aarch64_publish_clean"
                and lines[i + 1] == "    add x10, x10, :lo12:qjs_aarch64_publish_clean"
                and lines[i + 2] == "    cmp x25, x10"
                and lines[i + 3] == "    b.eq 1f"
                and lines[i + 4] == "    adrp x11, qjs_aarch64_publish_dirty"
                and lines[i + 5] == "    add x11, x11, :lo12:qjs_aarch64_publish_dirty"
                and lines[i + 6] == "    cmp x25, x11"
                and lines[i + 7] == "    b.ne 1f"
                and lines[i + 8] == "    mov x25, x10"
            ):
                fast_sync = ["    tbz x25, #11, 1f", "    bic x25, x25, #0x800"]
                if rel_only:
                    rewritten_lines.extend(fast_sync)
                else:
                    rewritten_lines.extend(
                        [
                            "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                            *lines[i : i + 9],
                            "#else",
                            *fast_sync,
                            "#endif",
                        ]
                    )
                i += 9
                continue
            # 5b. Collapse 6-insn dirty->clean sync (.Lfast_cfunc_for_of_next)
            if (
                i + 5 < len(lines)
                and ln == "    adrp x10, qjs_aarch64_publish_dirty"
                and lines[i + 1] == "    add x10, x10, :lo12:qjs_aarch64_publish_dirty"
                and lines[i + 2] == "    cmp x25, x10"
                and lines[i + 3].startswith("    b.ne ")
                and lines[i + 4] == "    adrp x25, qjs_aarch64_publish_clean"
                and lines[i + 5] == "    add x25, x25, :lo12:qjs_aarch64_publish_clean"
            ):
                lbl = lines[i + 3].split()[1]
                fast_sync = [f"    tbz x25, #11, {lbl}", "    bic x25, x25, #0x800"]
                if rel_only:
                    rewritten_lines.extend(fast_sync)
                else:
                    rewritten_lines.extend(
                        [
                            "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                            *lines[i : i + 6],
                            "#else",
                            *fast_sync,
                            "#endif",
                        ]
                    )
                i += 6
                continue
            # 5c. Fold Release `ldr xR, [x26, #ARM_OFF_JSFunctionBytecode_realm]` -> x28
            m_ctx = re.match(r"^    ldr x(\d+), \[x26, #ARM_OFF_JSFunctionBytecode_realm\]$", ln)
            if m_ctx and m_ctx.group(1) != "28":
                r = m_ctx.group(1)
                # Rule A: self-overwriting `ldr xR, [x26, #realm]; ldr [xw]R, [xR, #off]` -> `ldr [xw]R, [x28, #off]`
                if i + 1 < len(lines):
                    m_self = re.match(
                        rf"^    (ldr[hb]?\s+[xw]{r}), \[x{r}, (#[^\]]+)\]$", lines[i + 1]
                    )
                    if m_self:
                        folded_ln = f"    {m_self.group(1)}, [x28, {m_self.group(2)}]"
                        if rel_only:
                            rewritten_lines.append(folded_ln)
                        else:
                            rewritten_lines.extend(
                                [
                                    "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                                    ln,
                                    lines[i + 1],
                                    "#else",
                                    folded_ln,
                                    "#endif",
                                ]
                            )
                        i += 2
                        continue
                # Rule C: single-use interrupt_counter sequence
                if i + 4 < len(lines):
                    m_ic = re.match(
                        rf"^    ldr w(\d+), \[x{r}, #ARM_OFF_JSContext_interrupt_counter\]$",
                        lines[i + 1],
                    )
                    if m_ic:
                        mr = m_ic.group(1)
                        if (
                            lines[i + 2] == f"    subs w{mr}, w{mr}, #1"
                            and lines[i + 3].startswith("    b.le ")
                            and lines[i + 4]
                            == f"    str w{mr}, [x{r}, #ARM_OFF_JSContext_interrupt_counter]"
                            and (
                                i + 5 >= len(lines) or not re.search(rf"\b[xw]{r}\b", lines[i + 5])
                            )
                        ):
                            ic_fast = [
                                f"    ldr w{mr}, [x28, #ARM_OFF_JSContext_interrupt_counter]",
                                lines[i + 2],
                                lines[i + 3],
                                f"    str w{mr}, [x28, #ARM_OFF_JSContext_interrupt_counter]",
                            ]
                            if rel_only:
                                rewritten_lines.extend(ic_fast)
                            else:
                                rewritten_lines.extend(
                                    [
                                        "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                                        *lines[i : i + 5],
                                        "#else",
                                        *ic_fast,
                                        "#endif",
                                    ]
                                )
                            i += 5
                            continue
                # Rule B: zero-cycle register move `mov xR, x28`
                mv_ln = f"    mov x{r}, x28"
                if rel_only:
                    rewritten_lines.append(mv_ln)
                else:
                    rewritten_lines.extend(
                        ["#ifdef QJS_AARCH64_VM_INSTRUMENT", ln, "#else", mv_ln, "#endif"]
                    )
                i += 1
                continue
            # 5d. PC-relative literal pool for 0x61c8864680b583eb (4 insns -> 1 insn)
            m_hash = re.match(r"^    movz x(\d+), #0x83eb$", ln)
            if (
                m_hash
                and i + 3 < len(lines)
                and lines[i + 1] == f"    movk x{m_hash.group(1)}, #0x80b5, lsl #16"
                and lines[i + 2] == f"    movk x{m_hash.group(1)}, #0x8646, lsl #32"
                and lines[i + 3] == f"    movk x{m_hash.group(1)}, #0x61c8, lsl #48"
            ):
                h_ldr = f"    ldr x{m_hash.group(1)}, .Lfast_hash_mul_const"
                if rel_only:
                    rewritten_lines.append(h_ldr)
                else:
                    rewritten_lines.extend(
                        [
                            "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                            *lines[i : i + 4],
                            "#else",
                            h_ldr,
                            "#endif",
                        ]
                    )
                i += 4
                continue
            if i + 1 < len(lines):
                ln1 = lines[i + 1]
                # 5e. Pre-indexed dispatch fusion: `add x20, x20, #K` + `ARM_DISPATCH_NEXT N` -> `ldrb w9, [x20, #K]!`
                m_add_pc = re.match(r"^    add x20, x20, #(\d+)$", ln)
                if (
                    m_add_pc
                    and 1 <= int(m_add_pc.group(1)) <= 255
                    and re.match(r"^    ARM_DISPATCH_NEXT \d+$", ln1)
                ):
                    k_imm = m_add_pc.group(1)
                    fused_disp = [
                        f"    ldrb w9, [x20, #{k_imm}]!",
                        "    ldr x10, [x25, x9, lsl #3]",
                        "    br x10",
                    ]
                    if rel_only:
                        rewritten_lines.extend(fused_disp)
                    else:
                        rewritten_lines.extend(
                            [
                                "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                                ln,
                                ln1,
                                "#else",
                                *fused_disp,
                                "#endif",
                            ]
                        )
                    i += 2
                    continue
                # 5f. Adjacent stp/ldp pairing for verified consecutive struct fields
                paired_ins = None
                if (
                    ln == "    str x20, [x19, #ARM_OFF_JSFrameRegisterState_pc]"
                    and ln1 == "    str x21, [x19, #ARM_OFF_JSFrameRegisterState_sp]"
                ):
                    paired_ins = "    stp x20, x21, [x19, #ARM_OFF_JSFrameRegisterState_pc]"
                elif (
                    ln == "    ldr x20, [x19, #ARM_OFF_JSFrameRegisterState_pc]"
                    and ln1 == "    ldr x21, [x19, #ARM_OFF_JSFrameRegisterState_sp]"
                ):
                    paired_ins = "    ldp x20, x21, [x19, #ARM_OFF_JSFrameRegisterState_pc]"
                elif (
                    ln == "    ldr x23, [x22, #ARM_OFF_JSStackFrame_var_buf]"
                    and ln1 == "    ldr x24, [x22, #ARM_OFF_JSStackFrame_arg_buf]"
                ):
                    paired_ins = "    ldp x24, x23, [x22, #ARM_OFF_JSStackFrame_arg_buf]"
                elif (
                    ln == "    ldr x10, [x8, #ARM_OFF_JSFrameSegment_used]"
                    and ln1 == "    ldr x12, [x8, #ARM_OFF_JSFrameSegment_capacity]"
                ):
                    paired_ins = "    ldp x12, x10, [x8, #ARM_OFF_JSFrameSegment_capacity]"
                if paired_ins is not None:
                    if rel_only:
                        rewritten_lines.append(paired_ins)
                    else:
                        rewritten_lines.extend(
                            [
                                "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                                ln,
                                ln1,
                                "#else",
                                paired_ins,
                                "#endif",
                            ]
                        )
                    i += 2
                    continue
                # 5g. Drop empty fall-through `b .Lfoo` immediately followed by `.Lfoo:`
                m_fb = re.match(r"^    b (\.L[A-Za-z0-9_]+)$", ln)
                if m_fb and ln1 == f"{m_fb.group(1)}:":
                    if not rel_only:
                        rewritten_lines.extend(["#ifdef QJS_AARCH64_VM_INSTRUMENT", ln, "#endif"])
                    i += 1
                    continue
                if ln == "    ldrsw x10, [x25, x9, lsl #2]" and ln1 == "    add x10, x25, x10":
                    if rel_only:
                        rewritten_lines.append("    ldr x10, [x25, x9, lsl #3]")
                    else:
                        rewritten_lines.extend(
                            [
                                "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                                ln,
                                ln1,
                                "#else",
                                "    ldr x10, [x25, x9, lsl #3]",
                                "#endif",
                            ]
                        )
                    i += 2
                    continue
                m_ptab = re.match(
                    r"^    adrp ([A-Za-z0-9_]+), qjs_aarch64_publish_(clean|dirty)$", ln
                )
                if m_ptab:
                    reg, pkind = m_ptab.group(1), m_ptab.group(2)
                    expected_next = f"    add {reg}, {reg}, :lo12:qjs_aarch64_publish_{pkind}"
                    if ln1 != expected_next:
                        raise ValueError(f"Expected `{expected_next}` after `{ln}`, got `{ln1}`")
                    if reg == "x25" and pkind == "dirty":
                        new_pair = ["    orr x25, x25, #0x800"]
                    elif reg == "x25" and pkind == "clean":
                        new_pair = ["    bic x25, x25, #0x800"]
                    else:
                        fast_sym = f".Lfast_{pkind}_ptrs"
                        new_pair = [
                            f"    adrp {reg}, {fast_sym}",
                            f"    add {reg}, {reg}, :lo12:{fast_sym}",
                        ]
                    if rel_only:
                        rewritten_lines.extend(new_pair)
                    else:
                        rewritten_lines.extend(
                            [
                                "#ifdef QJS_AARCH64_VM_INSTRUMENT",
                                ln,
                                ln1,
                                "#else",
                                *new_pair,
                                "#endif",
                            ]
                        )
                    i += 2
                    continue
        rewritten_lines.append(ln)
        i += 1
    text = "\n".join(rewritten_lines) + "\n"
    text = _replace_exact(
        text,
        "qjs_aarch64_vm_end:\n",
        "qjs_aarch64_vm_end:\n"
        "#ifndef QJS_AARCH64_VM_INSTRUMENT\n"
        ".p2align 3\n"
        ".Lfast_hash_mul_const:\n"
        "    .quad 0x61c8864680b583eb\n"
        "#endif\n",
        1,
        "hash multiplier literal pool",
    )

    # 6. Safe line-based preprocessor check verifying ALL Release label refs exist & ZERO x26/x27 corruption!
    rel_asm = []
    stack = []

    def is_active():
        return all(st[1] for st in stack)

    in_env_init_chk = False
    in_macro_chk = False
    past_vm_end_chk = False
    for ln in text.splitlines():
        st = ln.strip()
        if st == "#ifdef QJS_AARCH64_VM_INSTRUMENT":
            stack.append(("inst", False))
        elif st == "#ifndef QJS_AARCH64_VM_INSTRUMENT":
            stack.append(("rel", True))
        elif st.startswith("#if ") or st.startswith("#ifdef ") or st.startswith("#ifndef "):
            # Treat ARM_HAS_* / QJS_AARCH64_* (except _INSTRUMENT) as enabled in Release check
            cond_true = (
                "QJS_AARCH64_VM_INSTRUMENT" not in st or "!defined(QJS_AARCH64_VM_INSTRUMENT)" in st
            )
            if not has_property_ic and "ARM_HAS_PROPERTY_IC" in st:
                cond_true = False
            stack.append(("other", cond_true))
        elif st == "#else":
            kind, cur = stack[-1]
            stack[-1] = (kind, not cur)
        elif st == "#endif":
            stack.pop()
        elif is_active():
            rel_asm.append(ln)
            if st == ".Lfast_vm_leaf_env_init:":
                in_env_init_chk = True
            elif st == "b .Lfast_vm_leaf_env_ready":
                in_env_init_chk = False
            if st.startswith(".macro "):
                in_macro_chk = True
            elif st == ".endm":
                in_macro_chk = False
            if st == "qjs_aarch64_vm_end:":
                past_vm_end_chk = True
            if not in_env_init_chk and not in_macro_chk and not past_vm_end_chk:
                for forbidden in (
                    "qjs_aarch64_publish_clean",
                    "qjs_aarch64_publish_dirty",
                    ".Ldispatch_table",
                ):
                    if forbidden in st:
                        raise ValueError(f"Stale relative table ref in Release code: {st}")
                if re.search(r"\bldrsw\b[^\n]*\[x25\b", st):
                    raise ValueError(f"Stale 4-byte ldrsw dispatch in Release code: {st}")
    if stack:
        raise ValueError(f"Unbalanced #if/#endif stack after Release unification: {stack}")
    # Strip comments and collect GAS macro definitions to avoid false positives on \.L\name templates
    no_macro_lines = []
    macro_defs = {}
    cur_macro = None
    for ln in rel_asm:
        st = ln.strip()
        if cur_macro is not None:
            if st == ".endm":
                cur_macro = None
            else:
                macro_defs[cur_macro][1].append(ln)
            continue
        m_mac = re.match(r"^\.macro\s+([A-Za-z0-9_]+)(.*)$", st)
        if m_mac:
            mname = m_mac.group(1)
            params = [x.strip() for x in m_mac.group(2).split(",") if x.strip()]
            macro_defs[mname] = (params, [])
            cur_macro = mname
            continue
        # Expand simple top-level macro invocations in-place so their defined/referenced .L labels are exact
        parts = re.split(r"\s+", st, maxsplit=1)
        if parts and parts[0] in macro_defs:
            mparams, mbody = macro_defs[parts[0]]
            margs = [x.strip() for x in parts[1].split(",")] if len(parts) > 1 else []
            for ml in mbody:
                exp = ml.replace("\\@", "0")
                for pn, pa in zip(mparams, margs):
                    exp = exp.replace("\\" + pn, pa)
                no_macro_lines.append(exp)
        else:
            no_macro_lines.append(ln)
    rel_exp = "\n".join(no_macro_lines)
    defined_lbls = set(re.findall(r"(?m)^(\.L[A-Za-z0-9_]+):$", rel_exp))

    def _release_words(lines_iter):
        words = []
        stk = []
        for line in lines_iter:
            s = line.strip()
            if s == "#ifdef QJS_AARCH64_VM_INSTRUMENT":
                stk.append(False)
            elif s == "#ifndef QJS_AARCH64_VM_INSTRUMENT":
                stk.append(True)
            elif s.startswith("#if ") or s.startswith("#ifdef ") or s.startswith("#ifndef "):
                stk.append(
                    ("QJS_AARCH64_VM_INSTRUMENT" not in s)
                    and (has_property_ic or "ARM_HAS_PROPERTY_IC" not in s)
                )
            elif s == "#else":
                stk[-1] = not stk[-1]
            elif s == "#endif":
                stk.pop()
            elif all(stk) and s.startswith(".word .L"):
                words.append(s.split()[1])
        return words

    rel_ptab_words = _release_words(ptab_path.read_text().splitlines())
    disp_words = _release_words(disp_path.read_text().splitlines())
    ref_lbls = set(re.findall(r"(?<![A-Za-z0-9_])(\.L[A-Za-z0-9_]+)(?![A-Za-z0-9_:])", rel_exp))
    ref_lbls.update(rel_ptab_words)
    ref_lbls.update(disp_words)
    missing = sorted(lbl for lbl in ref_lbls if lbl not in defined_lbls)
    if missing:
        raise ValueError(f"Unresolved Release .L labels ({len(missing)}): {missing}")
    for idx_r, ln in enumerate(rel_asm):
        s = ln.strip()
        if s == "qjs_aarch64_vm_end:":
            break
        if re.match(r"^(add|sub|orr|and|eor|mov|ldr\w*|ubfx|uxth|lsr|lsl|bic)\s+[xw]2[678]\b", s):
            if s not in (
                "mov x26, #0",
                "mov x27, #0",
                "mov x28, #0",
                "ldr x26, [x22, #ARM_OFF_JSFrame_bytecode]",
                "ldr x28, [x26, #ARM_OFF_JSFunctionBytecode_realm]",
                "mov x26, x7",
                "mov x27, #1",
                "sub x27, x3, x9, lsl #3",
                "sub x27, x5, x9, lsl #3",
            ):
                raise ValueError(f"Unexpected write to x26/x27/x28 in Release .S: {s}")
        if re.search(r"\bw28\b", s):
            raise ValueError(f"Unexpected w28 reference in Release .S: {s}")
        if re.match(r"^(mov|ldr)\s+x22,", s) and "sp, #" not in s:
            window = [x.strip() for x in rel_asm[idx_r + 1 : idx_r + 6]]
            if "ldr x28, [x26, #ARM_OFF_JSFunctionBytecode_realm]" not in window:
                raise ValueError(f"Frame transition missing x28 realm reload: {s} -> {window}")
    return text
