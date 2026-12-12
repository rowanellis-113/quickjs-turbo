"""Native property hits using the same bytecode-owned proof as the C VM.

No C ABI, allocation, GC or last release on a hit. Misses use the established
property boundary with its publication/unwind protocol. All old handlers are
retained for unsupported shapes and same-image policy OFF.
"""


def enabled(build):
    if hasattr(build, "resolve"):
        build = build.resolve()
        cache = next(
            (
                d / "CMakeCache.txt"
                for d in (build, *build.parents)
                if (d / "CMakeCache.txt").is_file()
            ),
            build / "CMakeCache.txt",
        )
        return "QJS_PROPERTY_IC:BOOL=ON" in cache.read_text(encoding="utf-8")
    return "QJS_PROPERTY_IC:BOOL=ON" in (build / "CMakeCache.txt").read_text(encoding="utf-8")


def blocks(build, abi, generation, fallbacks=None, method_learning=False):
    from abi_layout import constants as abi_constants

    fields = abi["offsets"]
    assert abi["reference_count_model"] in ("inline-header", "allocator-prefix")
    rc = abi_constants(abi)["QJS_ABI_REF_COUNT_OFFSET"]
    # Windows profiles describe the original core followed by owned tails.
    # Linux measures the complete overlaid types, including those fields.
    bc_extra = fields.get("JSFunctionBytecode.property_ic", abi["sizes"]["JSFunctionBytecode"])
    rt_extra = fields.get("JSRuntime.property_ic_epoch", abi["sizes"]["JSRuntime"])
    exotic_byte, exotic_mask = abi["bits"]["JSObject.is_exotic"][0]
    proto_byte, proto_mask = abi["bits"]["JSObject.is_prototype"][0]
    ext_byte, ext_mask = abi["bits"]["JSObject.extensible"][0]
    html_byte, html_mask = abi["bits"]["JSObject.is_HTMLDDA"][0]
    assert html_mask == 1
    inline_prop_off = (abi["sizes"]["JSObject"] + 8 + 15) & ~15
    inline_cap_off = inline_prop_off - 4
    shape_prop_size_off = fields["JSShape.prop_size"]
    from pathlib import Path
    import re
    from common.paths import source_file

    opcodes = re.findall(
        r"^\s*DEF\(\s*(\w+)",
        source_file(Path(__file__).resolve().parents[4], "quickjs-opcode.h").read_text(
            encoding="utf-8"
        ),
        re.M,
    )
    get_field_op = opcodes.index("get_field")
    get_field2_op = opcodes.index("get_field2")
    call_method_op = opcodes.index("call_method")
    null_op = opcodes.index("null")
    eq_op = opcodes.index("eq")
    if_false8_op = opcodes.index("if_false8")
    assert (
        opcodes[eq_op + 1] == "neq"
        and opcodes[eq_op + 2] == "strict_eq"
        and opcodes[eq_op + 3] == "strict_neq"
        and opcodes[if_false8_op + 1] == "if_true8"
    )
    ctx_poll = fields["JSContext.interrupt_counter"]
    win64_m2_direct_call = bool(
        generation.get("borrowed_field") and "P" not in generation["aliases"]
    )
    entries, ext_entries, external, contracts = [], [], {"JS_FrameInterpPropertyCold_unwind"}, []
    for family in generation["aliases"]:
        original_prefix = "" if family == "M" else "dirty_"
        for kind, op in ((1, "get_field"), (2, "get_field2"), (3, "put_field")):
            name = "JS_FrameOwnBytecode" + family + str(kind)
            original = original_prefix + "interp_" + op
            slow = original_prefix + "interp_property_slow_" + op
            external.update((original, slow))
            p = "property_ic_" + family + str(kind)
            miss, legacy, ready = p + "_miss", p + "_legacy", p + "_ready"
            receiver_slot = 32 if kind == 3 else 16
            g = [
                "cmp DWORD PTR [r13-" + str(receiver_slot - 8) + "], -1",
                "jne " + p + "_primitive",
                "mov r8, QWORD PTR [r13-" + str(receiver_slot) + "]",
            ]
            if kind != 2:
                g += [f"cmp DWORD PTR [r8{rc:+d}], 1", "jle " + slow]
            # Arrays/typed arrays and other exotic receivers retain the R9
            # dispatch before metadata lookup. They cannot learn prototype or
            # transition ways; routing every method/length miss through the IC
            # adds an otherwise unproductive C boundary on every operation.
            g += [
                f"test BYTE PTR [r8+{exotic_byte}], {exotic_mask}",
                "jnz " + legacy,
                "mov r11, QWORD PTR [rbp+80]",
                f"mov r9, QWORD PTR [r11+{bc_extra}]",
                "cmp r9, 4095",
                "jbe " + p + "_ic_unready",
                # Code buffers are 4-aligned. Hoist obj->shape in parallel with
                # the IC map index and slot load to hide memory latency.
                *([] if kind != 2 else [p + "_probe:"]),
                f"mov r10, QWORD PTR [r8+{fields['JSObject.shape']}]",
                "mov rcx, r12",
                f"sub rcx, QWORD PTR [r11+{fields['JSFunctionBytecode.byte_code_buf']}]",
                "shr rcx, 2",
                "mov r11, QWORD PTR [r9+rcx*8+56]",
                "test r11, r11",
                "jz " + legacy,
                "cmp QWORD PTR [r11], r10",
                "jne " + p + "_site_miss",
                p + "_matched:",
            ]
            if kind == 3:
                g += [
                    "cmp DWORD PTR [r11+12], 4",
                    "jne " + p + "_transition",
                    "mov ecx, DWORD PTR [r11+8]",
                    p + "_replace_slot:",
                    "shl rcx, 4",
                    f"add rcx, QWORD PTR [r8+{fields['JSObject.prop']}]",
                    "cmp DWORD PTR [rcx+8], 0",
                    "jge " + p + "_store_at",
                    "mov rax, QWORD PTR [rcx]",
                    f"cmp DWORD PTR [rax{rc:+d}], 1",
                    "jle " + slow,
                    # Replacing obj.value===obj also consumes the receiver
                    # operand. Two references would BOTH be released here;
                    # defer the final release to the published C boundary.
                    "cmp rax, r8",
                    "je " + p + "_self_alias",
                    p + "_old_ref_safe:",
                    f"dec DWORD PTR [rax{rc:+d}]",
                    p + "_store_at:",
                    "mov rax, QWORD PTR [r13-16]",
                    "mov rdx, QWORD PTR [r13-8]",
                    "mov QWORD PTR [rcx], rax",
                    "mov QWORD PTR [rcx+8], rdx",
                    f"dec DWORD PTR [r8{rc:+d}]",
                    "sub r13, 32",
                    "add r12, 5",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    p + "_self_alias:",
                    f"cmp DWORD PTR [rax{rc:+d}], 2",
                    "jle " + slow,
                    "jmp " + p + "_old_ref_safe",
                    p + "_transition:",
                    "cmp DWORD PTR [r11+12], 5",
                    "jne " + p + "_kind6_cold",
                    p + "_transition_ready:",
                    f"test BYTE PTR [r8+{ext_byte}], {ext_mask}",
                    "jz " + slow,
                    f"test BYTE PTR [r8+{proto_byte}], {proto_mask}",
                    "jnz " + slow,
                    "mov rdx, QWORD PTR [rbx+56]",
                    f"mov rax, QWORD PTR [rdx+{rt_extra}]",
                    "test rax, rax",
                    "jz " + slow,
                    "cmp QWORD PTR [r11+24], rax",
                    "jne " + miss,
                    "mov rax, QWORD PTR [r11+32]",
                    f"test BYTE PTR [rax+{fields['JSShape.is_hashed']}], 64",
                    "jz " + p + "_target_active",
                    f"and BYTE PTR [rax+{fields['JSShape.is_hashed']}], 191",
                    f"mov rcx, QWORD PTR [rax+{fields['JSShape.proto']}]",
                    f"inc DWORD PTR [rcx{rc:+d}]",
                    p + "_target_active:",
                    f"inc DWORD PTR [rax{rc:+d}]",
                    f"mov QWORD PTR [r8+{fields['JSObject.shape']}], rax",
                    f"dec DWORD PTR [r10{rc:+d}]",
                    f"test DWORD PTR [rdx+{rt_extra + 12}], 4",
                    "jnz " + p + "_store",
                    f"mov ecx, DWORD PTR [r10+{fields['JSShape.is_hashed']}]",
                    "shr ecx, 8",
                    f"cmp DWORD PTR [r10{rc:+d}], ecx",
                    "jne " + p + "_store",
                    f"mov rcx, QWORD PTR [r10+{fields['JSShape.proto']}]",
                    "test rcx, rcx",
                    "jz " + p + "_store",
                    f"or BYTE PTR [r10+{fields['JSShape.is_hashed']}], 64",
                    # Successor owns the same prototype before this decref;
                    # it cannot be a last release or require a C boundary.
                    f"dec DWORD PTR [rcx{rc:+d}]",
                    p + "_store:",
                    "mov ecx, DWORD PTR [r11+8]",
                    "shl rcx, 4",
                    f"add rcx, QWORD PTR [r8+{fields['JSObject.prop']}]",
                    "jmp " + p + "_store_at",
                ]
            elif kind == 1:
                g += [
                    "cmp DWORD PTR [r11+12], 1",
                    "jne " + p + "_non_own",
                    "mov ecx, DWORD PTR [r11+8]",
                    "shl rcx, 4",
                    f"mov rdx, QWORD PTR [r8+{fields['JSObject.prop']}]",
                    p + "_load:",
                    "mov rax, QWORD PTR [rdx+rcx]",
                    "mov rdx, QWORD PTR [rdx+rcx+8]",
                    "test edx, edx",
                    "jns " + ready,
                    f"inc DWORD PTR [rax{rc:+d}]",
                    ready + ":",
                    f"dec DWORD PTR [r8{rc:+d}]",
                    "mov QWORD PTR [r13-16], rax",
                    "mov QWORD PTR [r13-8], rdx",
                    "add r12, 5",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    p + "_non_own:",
                    "mov rax, QWORD PTR [rbx+56]",
                    f"mov rax, QWORD PTR [rax+{rt_extra}]",
                    "test rax, rax",
                    "jz " + miss,
                    "cmp QWORD PTR [r11+24], rax",
                    "jne " + miss,
                    "cmp DWORD PTR [r11+12], 2",
                    "jne " + p + "_check_unset",
                    "mov r10, QWORD PTR [r11+16]",
                    "mov ecx, DWORD PTR [r11+8]",
                    "shl rcx, 4",
                    f"mov rdx, QWORD PTR [r10+{fields['JSObject.prop']}]",
                    "jmp " + p + "_load",
                    p + "_check_unset:",
                    "cmp DWORD PTR [r11+12], 3",
                    "jne " + p + "_check_getter",
                    "xor eax, eax",
                    "mov edx, 3",
                    "jmp " + ready,
                    p + "_check_getter:",
                    "mov r10, QWORD PTR [rbp+80]",
                    f"mov r10, QWORD PTR [r10+{fields['JSFunctionBytecode.realm']}]",
                    f"cmp DWORD PTR [r10+{fields['JSContext.interrupt_counter']}], 2",
                    "jle " + miss,
                    "cmp DWORD PTR [r11+12], 7",
                    "jne " + p + "_check_getter_bool",
                    f"dec DWORD PTR [r10+{fields['JSContext.interrupt_counter']}]",
                    "mov ecx, DWORD PTR [r11+8]",
                    "shl rcx, 4",
                    f"mov rdx, QWORD PTR [r8+{fields['JSObject.prop']}]",
                    "jmp " + p + "_load",
                    p + "_check_getter_bool:",
                    "cmp DWORD PTR [r11+12], 8",
                    "jne " + miss,
                    f"dec DWORD PTR [r10+{fields['JSContext.interrupt_counter']}]",
                    "mov eax, DWORD PTR [r11+8]",
                    "mov edx, 1",
                    "jmp " + ready,
                ]
            else:
                g += [
                    "cmp DWORD PTR [r11+12], 2",
                    "jne " + p + "_non_proto",
                    "mov rax, QWORD PTR [rbx+56]",
                    f"mov rax, QWORD PTR [rax+{rt_extra}]",
                    "test rax, rax",
                    "jz " + miss,
                    "cmp QWORD PTR [r11+24], rax",
                    "jne " + miss,
                    "mov r10, QWORD PTR [r11+16]",
                    "mov ecx, DWORD PTR [r11+8]",
                    "shl rcx, 4",
                    f"mov rdx, QWORD PTR [r10+{fields['JSObject.prop']}]",
                    p + "_load:",
                    "mov rax, QWORD PTR [rdx+rcx]",
                    "mov rdx, QWORD PTR [rdx+rcx+8]",
                    "test edx, edx",
                    "jns " + ready,
                    f"inc DWORD PTR [rax{rc:+d}]",
                    ready + ":",
                    "mov QWORD PTR [r13], rax",
                    "mov QWORD PTR [r13+8], rdx",
                    "add r13, 16",
                    "add r12, 5",
                    "movzx eax, BYTE PTR [r12]",
                    *(
                        [f"cmp al, {call_method_op}", "je interp_call_method"]
                        if win64_m2_direct_call
                        else []
                    ),
                    "jmp QWORD PTR [rdi+rax*8]",
                    p + "_non_proto:",
                    "cmp DWORD PTR [r11+12], 1",
                    "jne " + p + "_check_unset",
                    "mov ecx, DWORD PTR [r11+8]",
                    "shl rcx, 4",
                    f"mov rdx, QWORD PTR [r8+{fields['JSObject.prop']}]",
                    "jmp " + p + "_load",
                    p + "_check_unset:",
                    "cmp DWORD PTR [r11+12], 3",
                    "jne " + miss,
                    "mov rax, QWORD PTR [rbx+56]",
                    f"mov rax, QWORD PTR [rax+{rt_extra}]",
                    "test rax, rax",
                    "jz " + miss,
                    "cmp QWORD PTR [r11+24], rax",
                    "jne " + miss,
                    "xor eax, eax",
                    "mov edx, 3",
                    "jmp " + ready,
                ]
            # All ways (up to 16) are native hits; megamorphic sites probe the
            # bounded runtime stub cache directly without leaving native ASM.
            mega_dispatch = (
                [
                    "cmp al, 4",
                    "jne " + miss,
                    "jmp " + p + "_replace_slot",
                ]
                if kind == 3
                else (
                    [
                        "cmp al, 2",
                        "je " + p + "_mega_proto",
                        "cmp al, 1",
                        "je " + p + "_mega_own",
                        "cmp al, 4",
                        "je " + p + "_mega_own",
                        "cmp al, 3",
                        "jne " + miss,
                        "xor eax, eax",
                        "mov edx, 3",
                        "jmp " + ready,
                        p + "_mega_own:",
                        "shl rcx, 4",
                        f"mov rdx, QWORD PTR [r8+{fields['JSObject.prop']}]",
                        "jmp " + p + "_load",
                        p + "_mega_proto:",
                        "mov r10, QWORD PTR [r11+8]",
                        "shl rcx, 4",
                        f"mov rdx, QWORD PTR [r10+{fields['JSObject.prop']}]",
                        "jmp " + p + "_load",
                    ]
                    if kind == 2
                    else [
                        "cmp al, 1",
                        "je " + p + "_mega_own",
                        "cmp al, 4",
                        "je " + p + "_mega_own",
                        "cmp al, 2",
                        "je " + p + "_mega_proto",
                        "cmp al, 3",
                        "jne " + miss,
                        "xor eax, eax",
                        "mov edx, 3",
                        "jmp " + ready,
                        p + "_mega_own:",
                        "shl rcx, 4",
                        f"mov rdx, QWORD PTR [r8+{fields['JSObject.prop']}]",
                        "jmp " + p + "_load",
                        p + "_mega_proto:",
                        "mov r10, QWORD PTR [r11+8]",
                        "shl rcx, 4",
                        f"mov rdx, QWORD PTR [r10+{fields['JSObject.prop']}]",
                        "jmp " + p + "_load",
                    ]
                )
            )
            g += [
                p + "_site_miss:",
                "mov rax, QWORD PTR [r11+40]",
                "test rax, rax",
                "jz " + p + "_mega_cold",
                "cmp QWORD PTR [rax], r10",
                "je " + p + "_secondary0",
                "cmp QWORD PTR [rax+40], r10",
                "je " + p + "_secondary1",
                "cmp QWORD PTR [rax+80], r10",
                "je " + p + "_secondary2",
                "jmp " + p + "_ext_cold",
                p + "_secondary2:",
                "lea r11, [rax+80]",
                "jmp " + p + "_matched",
                p + "_secondary1:",
                "lea r11, [rax+40]",
                "jmp " + p + "_matched",
                p + "_secondary0:",
                "mov r11, rax",
                "jmp " + p + "_matched",
                miss + ":",
                "mov r10, QWORD PTR [rbx+56]",
                f"cmp DWORD PTR [r10+{rt_extra + 8}], 1",
                "jne " + legacy,
                f"mov r10, QWORD PTR [r8+{fields['JSObject.shape']}]",
                f"cmp BYTE PTR [r10+{abi['sizes']['JSGCObjectHeader']}], 0",
                "je " + legacy,
                "jmp " + ("JS_FrameMethodICMiss" if method_learning and kind == 2 else slow),
                legacy + ":",
            ]
            if kind != 3 and fallbacks:
                external.add("JS_FrameOwnBytecodeData")
                g += [
                    "cmp BYTE PTR [rip+JS_FrameOwnBytecodeData], 1",
                    "jne " + p + "_primitive",
                    # IC hit/map capacity is independent of the old tail.
                    "mov r11, QWORD PTR [rbp+80]",
                    f"cmp DWORD PTR [r11+{fields['JSFunctionBytecode.byte_code_len']}], 2048",
                    "ja " + p + "_primitive",
                    "jmp " + fallbacks[original],
                ]
            else:
                g += ["jmp " + original]
            g += [
                p + "_primitive:",
                "jmp " + original,
                p + "_ic_unready:",
                "cmp r9, 1",
                "je " + legacy,
                "jmp " + miss,
            ]
            ext_name = name + "Ext"
            ext_body = [
                p + "_ext_cold:",
                "movzx ecx, BYTE PTR [r11+52]",
                "cmp ecx, 4",
                "jbe " + miss,
                "lea rdx, [rax+120]",
                "sub ecx, 4",
                p + "_ext_loop:",
                "cmp QWORD PTR [rdx], r10",
                "je " + p + "_ext_hit",
                "add rdx, 40",
                "dec ecx",
                "jnz " + p + "_ext_loop",
                "jmp " + miss,
                p + "_ext_hit:",
                "mov r11, rdx",
                "jmp " + p + "_matched",
                p + "_mega_cold:",
                "cmp BYTE PTR [r11+54], 0",
                "je " + miss,
                "mov rax, QWORD PTR [rbx+56]",
                f"mov r11, QWORD PTR [rax+{rt_extra + 32}]",
                "test r11, r11",
                "jz " + miss,
                f"cmp QWORD PTR [rax+{rt_extra + 40}], 0",
                "jz " + legacy,
                "mov ecx, DWORD PTR [r12+1]",
                "mov rax, r10",
                "shr rax, 6",
                "xor eax, ecx",
                "mov edx, ecx",
                "shr edx, 10",
                "xor eax, edx",
                "and eax, 1023",
                "shl rax, 5",
                "add r11, rax",
                "cmp QWORD PTR [r11], r10",
                "jne " + miss,
                "cmp DWORD PTR [r11+24], ecx",
                "jne " + miss,
                "mov rax, QWORD PTR [rbx+56]",
                f"mov rdx, QWORD PTR [rax+{rt_extra + 40}]",
                "cmp QWORD PTR [r11+16], rdx",
                "jne " + miss,
                "mov ecx, DWORD PTR [r11+28]",
                "movzx eax, cl",
                "shr ecx, 8",
                *mega_dispatch,
            ]
            if kind == 3:
                ext_body += [
                    p + "_kind6_cold:",
                    "cmp DWORD PTR [r11+12], 6",
                    "jne " + miss,
                    f"mov al, BYTE PTR [r8+{html_byte}]",
                    "and al, 192",
                    "cmp al, 64",
                    "jne " + miss,
                    f"lea rcx, [r8+{inline_prop_off}]",
                    f"cmp QWORD PTR [r8+{fields['JSObject.prop']}], rcx",
                    "jne " + miss,
                    "mov rcx, QWORD PTR [r11+32]",
                    f"mov eax, DWORD PTR [rcx+{shape_prop_size_off}]",
                    f"cmp eax, DWORD PTR [r8+{inline_cap_off}]",
                    "ja " + miss,
                    "jmp " + p + "_transition_ready",
                ]
            local = {line[:-1] for line in g + ext_body if line.endswith(":")}
            for line in g + ext_body:
                assert not line.startswith(("call ", "ret", "push ", "pop ")) and "rsp" not in line
                if line.startswith(("j",)):
                    target = line.split(" ", 1)[1]
                    if target not in local and not target.startswith("QWORD "):
                        external.add(target)
            entries.append((name, g))
            ext_entries.append((ext_name, ext_body))
            contracts.append(
                dict(
                    family=family,
                    kind=kind,
                    entry=name,
                    original_entry=original,
                    miss=slow,
                    cache="bytecode-owned C/native IC; retained immutable hashed shapes, prototype epoch, all four ways checked natively",
                    ownership="Get duplicates before receiver decref; replace declines before any last release; transition activates the successor prototype edge before weakening an IC-only predecessor of exactly the same prototype; no last release",
                    ABI="Original PC/SP/frame/table registers; volatile GPRs only; no call or RSP access; existing root-VM CFI",
                    status="unqualified candidate",
                )
            )
    if method_learning:
        # A legacy prototype hit used to complete an IC miss before the C
        # learner could fill this site. Enter the original published C path
        # only for cacheable M2 misses; mega/dictionary/OFF stay on old tails.
        assert (
            generation["msvc"]
            and set(generation["aliases"]) == {"M"}
            and not generation["diagnostics"]
        )
        assert abi["reference_count_model"] == "inline-header"
        external.update(
            (
                "JS_FrameOwnBytecodeData",
                "interp_property_slow_get_field2",
                "JS_FrameStringProtoFallback",
            )
        )
        publication = [
            "mov QWORD PTR [rbx], rbp",
            "mov QWORD PTR [rbx+16], r12",
            "mov QWORD PTR [rbx+24], r13",
            "mov rcx, rbx",
        ]
        body = [
            "cmp BYTE PTR [rip+JS_FrameOwnBytecodeData+4], 1",
            "jne interp_property_slow_get_field2",
            *publication,
            "jmp JS_FrameStringProtoFallback",
        ]
        assert all(
            not line.startswith(("call ", "ret", "push ", "pop ")) and "rsp" not in line
            for line in body
        )
        entries.append(("JS_FrameMethodICMiss", body))
        contracts.append(
            dict(
                entry="JS_FrameMethodICMiss",
                family="M",
                kind=2,
                publication=publication,
                ownership="Original owned receiver and complete C getter/IC learner; no partial result or new owner before publication",
                ABI="Original full slow publication and StringProto C fallback/return, unchanged root VM CFI",
                policy="MSVC normal inline-header only; reserved[2] presence-disable policy; no extra checks on IC hits",
                status="isolated candidate, not qualified",
            )
        )
    # Whole-suite net supports the GNU backend and Win64 source-level native VM.
    if "P" not in generation["aliases"] and not generation.get("borrowed_field"):
        return entries + ext_entries, external, generation, contracts
    # A live local/argument/closure slot already owns the receiver. Between
    # this load and a proven data-property hit there is no call or safepoint.
    # Reuse exactly the ordinary PIC proof, but materialize only its result.
    # Chained object loads (a.b.c) stay borrowed across consecutive OP_get_field
    # instructions without intermediate refcount traffic or operand pushes.
    # Any unsupported/missing proof first reconstructs the original owned
    # operand and dispatches the unchanged get_field at the unchanged PC.
    ordinary = next(body for name, body in entries if name == "JS_FrameOwnBytecodeM1")
    start = ordinary.index("mov r11, QWORD PTR [rbp+80]")
    stop = ordinary.index("property_ic_M1_miss:")
    fallback = "property_ic_borrowed_fallback"
    shape_load = f"mov r10, QWORD PTR [r8+{fields['JSObject.shape']}]"
    inc_line = f"inc DWORD PTR [rax{rc:+d}]"
    body = [
        "mov r8, rax",
        "cmp BYTE PTR [rip+JS_FrameOwnBytecodeData+3], 1",
        "jne " + fallback,
        f"test BYTE PTR [r8+{exotic_byte}], {exotic_mask}",
        "jnz " + fallback,
    ]
    replacements = {
        "property_ic_M1_miss": fallback,
        "property_ic_M1_legacy": fallback,
        "property_ic_M1_ic_unready": fallback,
        "interp_property_slow_get_field": fallback,
    }

    replaced_inc = 0
    for line in ordinary[start:stop]:
        line = re.sub(r"\b\w+\b", lambda m: replacements.get(m[0], m[0]), line)
        line = line.replace("property_ic_M1_", "property_ic_borrowed_")
        if line == f"dec DWORD PTR [r8{rc:+d}]":
            continue
        if line == shape_load:
            body.append("property_ic_borrowed_probe:")
        if line == inc_line:
            replaced_inc += 1
            body += [
                "cmp edx, -1",
                "jne property_ic_borrowed_inc",
                "movzx ecx, BYTE PTR [r12+5]",
                f"cmp cl, {get_field_op}",
                "je property_ic_borrowed_chain_step",
                f"cmp cl, {get_field2_op}",
                "je property_ic_borrowed_to_m2",
                f"cmp cl, {null_op}",
                "je property_ic_borrowed_chk_null_obj",
                f"sub ecx, {if_false8_op}",
                "cmp ecx, 1",
                "jbe property_ic_borrowed_br_obj",
                "property_ic_borrowed_inc:",
            ]
        line = line.replace("[r13-16]", "[r13]").replace("[r13-8]", "[r13+8]")
        if line == "add r12, 5":
            body.append("add r13, 16")
        body.append(line)
    assert replaced_inc == 1
    body += [
        "property_ic_borrowed_chk_null_obj:",
        "movzx ecx, BYTE PTR [r12+6]",
        f"sub ecx, {eq_op}",
        "cmp ecx, 3",
        "ja property_ic_borrowed_inc",
        "movzx r9d, BYTE PTR [r12+7]",
        f"sub r9d, {if_false8_op}",
        "cmp r9d, 1",
        "ja property_ic_borrowed_inc",
        f"test BYTE PTR [rax+{html_byte}], {html_mask}",
        "jnz property_ic_borrowed_inc",
        f"cmp DWORD PTR [rsi+{ctx_poll}], 1",
        "jle property_ic_borrowed_inc",
        f"dec DWORD PTR [rsi+{ctx_poll}]",
        "and ecx, 1",
        "cmp ecx, r9d",
        "je property_ic_borrowed_null_taken",
        "add r12, 9",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "property_ic_borrowed_null_taken:",
        "movsx rax, BYTE PTR [r12+8]",
        "lea r12, [r12+rax+8]",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "property_ic_borrowed_br_obj:",
        f"test BYTE PTR [rax+{html_byte}], {html_mask}",
        "jnz property_ic_borrowed_inc",
        f"cmp DWORD PTR [rsi+{ctx_poll}], 1",
        "jle property_ic_borrowed_inc",
        f"dec DWORD PTR [rsi+{ctx_poll}]",
        "test ecx, ecx",
        "jnz property_ic_borrowed_br_taken",
        "add r12, 7",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "property_ic_borrowed_br_taken:",
        "movsx rax, BYTE PTR [r12+6]",
        "lea r12, [r12+rax+6]",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "property_ic_borrowed_chain_step:",
        "add r12, 5",
        "mov r8, rax",
        f"test BYTE PTR [r8+{exotic_byte}], {exotic_mask}",
        "jnz " + fallback,
        "mov r11, QWORD PTR [rbp+80]",
        "jmp property_ic_borrowed_probe",
        "property_ic_borrowed_to_m2:",
        "cmp BYTE PTR [rip+JS_FrameOwnBytecodeData+5], 1",
        "jne property_ic_borrowed_inc",
        f"inc DWORD PTR [rax{rc:+d}]",
        "mov QWORD PTR [r13], rax",
        "mov QWORD PTR [r13+8], rdx",
        "add r13, 16",
        "add r12, 5",
        "mov r8, rax",
        f"test BYTE PTR [r8+{exotic_byte}], {exotic_mask}",
        "jnz property_ic_M2_legacy",
        "mov r11, QWORD PTR [rbp+80]",
        "jmp property_ic_M2_probe",
        fallback + ":",
        f"inc DWORD PTR [r8{rc:+d}]",
        "mov QWORD PTR [r13], r8",
        "mov QWORD PTR [r13+8], -1",
        "add r13, 16",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
    ]
    local = {line[:-1] for line in body if line.endswith(":")}
    allowed_external = {
        "property_ic_M2_probe",
        "property_ic_M2_legacy",
        "property_ic_borrowed_ext_cold",
        "property_ic_borrowed_mega_cold",
    }
    assert all(
        not line.startswith(("call ", "ret", "push ", "pop ")) and "rsp" not in line
        for line in body
    )
    assert all(
        line.split(" ", 1)[1] in (local | allowed_external) or line.startswith("jmp QWORD ")
        for line in body
        if line.startswith("j")
    )
    ordinary_ext = next(b for name, b in ext_entries if name == "JS_FrameOwnBytecodeM1Ext")
    borrowed_ext = []
    for line in ordinary_ext:
        line = re.sub(r"\b\w+\b", lambda m: replacements.get(m[0], m[0]), line)
        line = line.replace("property_ic_M1_", "property_ic_borrowed_")
        borrowed_ext.append(line)
    entries.append(("JS_FrameBorrowedField", body))
    ext_entries.append(("JS_FrameBorrowedFieldExt", borrowed_ext))
    external.add("JS_FrameOwnBytecodeData")
    external.update(allowed_external)
    contracts.append(
        dict(
            entry="JS_FrameBorrowedField",
            cache="Identical existing four-way own/prototype/unset PIC guards; no new metadata/owners",
            ownership="Live slot borrows receiver without a safepoint; duplicate result before publishing; every miss reconstructs original owned operand before original dispatch",
            ABI="Same PC/frame/table/VM stack registers, volatile GPRs only; no CALL/RSP; existing root unwind",
            status="unqualified experiment",
        )
    )
    return entries + ext_entries, external, generation, contracts


def global_cell_probe(abi, prefix, ready, relink, *, measured_tail=False):
    """An armed borrowed value cell;no per-hit name/descriptor/slot lookup."""
    f = abi["offsets"]
    miss = prefix + "_binding_cell_miss"
    if measured_tail:
        bc_ic = f["JSFunctionBytecode.property_ic"]
        rt_mode = f["JSRuntime.property_ic_mode"]
        ic_map = f["JSPropertyIC.map"]
        if not (
            0 <= bc_ic <= abi["sizes"]["JSFunctionBytecode"] - 8
            and 0 <= rt_mode <= abi["sizes"]["JSRuntime"] - 4
            and ic_map == abi["sizes"]["JSPropertyIC"]
        ):
            raise ValueError("Review measured global-cell private field extents")
    else:
        # The inherited Win64 package binds its original pre-overlay types.
        bc_ic = abi["sizes"]["JSFunctionBytecode"]
        rt_mode = abi["sizes"]["JSRuntime"] + 8
        ic_map = 56
    return [
        "mov r11, QWORD PTR [rbp+80]",
        f"mov r10, QWORD PTR [r11+{bc_ic}]",
        "cmp r10, 4095",
        "ja " + prefix + "_binding_cell_metadata",
        "cmp r10, 1",
        "je " + miss,
        "mov rcx, QWORD PTR [rbx+56]",
        f"cmp DWORD PTR [rcx+{rt_mode}], 1",
        "jne " + miss,
        "jmp " + relink,
        prefix + "_binding_cell_metadata:",
        "mov rcx, r12",
        f"sub rcx, QWORD PTR [r11+{f['JSFunctionBytecode.byte_code_buf']}]",
        "shr rcx, 2",
        f"mov rcx, QWORD PTR [r10+rcx*8+{ic_map}]",
        "test cl, 1",
        "jnz " + prefix + "_binding_cell_hit",
        "test rcx, rcx",
        "jz " + relink,
        "jmp " + miss,
        prefix + "_binding_cell_hit:",
        "mov r9, rcx",
        "and rcx, -4",
        "mov rax, QWORD PTR [rcx]",
        "mov rdx, QWORD PTR [rcx+8]",
        "cmp edx, 4",
        "jne " + ready,
        "test r9b, 2",
        "jz " + miss,
        "jmp " + ready,
        miss + ":",
    ]
