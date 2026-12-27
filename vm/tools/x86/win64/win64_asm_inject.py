"""Win64 MASM/GAS assembly verification and native Property IC / fast-op injection."""

from pathlib import Path
import re
import sys

_TOOLS_ROOT = Path(__file__).resolve().parents[2]
if str(_TOOLS_ROOT) not in sys.path:
    sys.path.insert(0, str(_TOOLS_ROOT))

from common.backports.bellard_backports import replace_once
from x86.win64.win64_workers import _load_module


def _verify_win64_abi(asm_text, label):
    """Static verification of Win64 x64 ABI invariants."""
    # 1. Callee-saved XMM6-XMM15 must never be modified without save/restore.
    xmm_hi = re.findall(r"\bxmm(?:[6-9]|1[0-5])\b", asm_text, re.I)
    if xmm_hi:
        raise ValueError(f"{label}: Win64 callee-saved XMM register touched: {set(xmm_hi)}")
    # 2. Prologue must save all 8 callee-saved GPRs and allocate >= 32-byte shadow space.
    for reg in ("rbx", "rbp", "rsi", "rdi", "r12", "r13", "r14", "r15"):
        if f"push {reg}" not in asm_text:
            raise ValueError(f"{label}: Missing Win64 callee-saved prologue push {reg}")
    if "sub rsp, 72" not in asm_text:
        raise ValueError(f"{label}: Missing Win64 shadow-space + alignment sub rsp, 72")
    # 3. Complete SEH .pdata + .xdata unwind metadata must exist.
    if (
        "JS_FrameInterp_unwind" not in asm_text
        or "JS_FrameInterpPropertyCold_unwind" not in asm_text
    ):
        raise ValueError(f"{label}: Missing Win64 SEH unwind descriptors")


def _inject_property_ic_win64(masm_lines, gas_lines, build, layout, source):
    """Append native Property IC handlers (JS_FrameOwnBytecodeM1/M2/M3) for Win64."""
    pic_mod = _load_module(
        "qjs_pic_native", source / "tools/x86/common/codegen/property_ic_native.py"
    )
    entries, _external, _gen, _contracts = pic_mod.blocks(
        build,
        layout,
        {"aliases": ["M"], "borrowed_field": True},
        fallbacks=None,
        method_learning=False,
    )

    # Expose target labels inside JS_FrameInterp PROC for MASM cross-section jumps.
    exposed_labels = {
        "interp_get_field",
        "interp_get_field2",
        "interp_put_field",
        "interp_call_method",
        "interp_property_slow_get_field",
        "interp_property_slow_get_field2",
        "interp_property_slow_put_field",
    }
    new_masm = []
    for line in masm_lines:
        stripped = line.strip()
        if (
            stripped.endswith(":")
            and not stripped.endswith("::")
            and stripped[:-1] in exposed_labels
        ):
            new_masm.append(stripped[:-1] + "::")
        else:
            new_masm.append(line)
    masm_lines = new_masm

    # Redirect interp_table slots for get_field / get_field2 / put_field to M1 / M2 / M3.
    slot_map = {
        "interp_get_field": "JS_FrameOwnBytecodeM1",
        "interp_get_field2": "JS_FrameOwnBytecodeM2",
        "interp_put_field": "JS_FrameOwnBytecodeM3",
    }
    masm_lines = [
        f"DQ {slot_map[line.strip()[3:].strip()]}"
        if line.strip().startswith("DQ ") and line.strip()[3:].strip() in slot_map
        else line
        for line in masm_lines
    ]
    gas_lines = [
        f".quad {slot_map[line.strip()[6:].strip()]}"
        if line.strip().startswith(".quad ") and line.strip()[6:].strip() in slot_map
        else line
        for line in gas_lines
    ]

    # Add EXTERN JS_FrameOwnBytecodeData:BYTE in MASM header.
    masm_lines.insert(3, "EXTERN JS_FrameOwnBytecodeData:BYTE")

    assert masm_lines[-1].strip() == "END", "Unexpected MASM trailer"
    masm_lines.pop()

    # GAS short-jumps in PropertyCold/PrimitiveEq widen by +4B each when routed to .qjscold helpers;
    # pad GAS only so M1/M2/M3/BorrowedField preserve exact 64B alignment (MASM forward jumps are already 6B NEAR).
    pic_pad = 48 if layout["offsets"].get("JSRuntime.drc_ok") is not None else 52
    masm_pic = [".qjscold SEGMENT ALIGN(16) 'CODE'"]
    masm_pdata = [".pdata$zzqjscold SEGMENT ALIGN(4) READONLY 'DATA'"]
    gas_pic = ['.section .qjscold,"xr"', f".fill {pic_pad}, 1, 0x90"]
    gas_pdata = ['.section .pdata$zzqjscold,"dr"', ".p2align 2"]

    orig_for_entry = {
        "JS_FrameOwnBytecodeM1": "interp_get_field",
        "JS_FrameOwnBytecodeM2": "interp_get_field2",
        "JS_FrameOwnBytecodeM3": "interp_put_field",
    }
    text_targets = set(orig_for_entry.values()) | {"interp_call_method"}
    pic_exposed_labels = {
        "property_ic_M2_probe",
        "property_ic_M2_legacy",
        "property_ic_borrowed_fallback",
        "property_ic_borrowed_matched",
        "property_ic_borrowed_load",
        "property_ic_borrowed_ready",
        "property_ic_borrowed_ext_cold",
        "property_ic_borrowed_mega_cold",
        "property_ic_M1_matched",
        "property_ic_M1_miss",
        "property_ic_M1_legacy",
        "property_ic_M1_load",
        "property_ic_M1_ready",
        "property_ic_M1_ext_cold",
        "property_ic_M1_mega_cold",
        "property_ic_M2_matched",
        "property_ic_M2_miss",
        "property_ic_M2_load",
        "property_ic_M2_ready",
        "property_ic_M2_ext_cold",
        "property_ic_M2_mega_cold",
        "property_ic_M3_matched",
        "property_ic_M3_miss",
        "property_ic_M3_legacy",
        "property_ic_M3_replace_slot",
        "property_ic_M3_transition_ready",
        "property_ic_M3_ext_cold",
        "property_ic_M3_mega_cold",
        "property_ic_M3_kind6_cold",
    }

    def masm_inst(inst):
        out = re.sub(r"\[rip\+([^\]]+)\]", r"[\1]", inst)
        if out.endswith(":") and not out.endswith("::") and out[:-1] in pic_exposed_labels:
            return out[:-1] + "::"
        m = re.match(r"^(j\w+)\s+(\w+)$", out)
        if m and m.group(2) in text_targets:
            return f"{m.group(1)} NEAR PTR {m.group(2)}"
        return out

    for name, body in entries:
        orig = orig_for_entry.get(name)
        if orig is not None:
            # Runtime gate checking JS_FrameOwnBytecodeData.reserved[3] (offset +5).
            masm_gate = [
                "cmp BYTE PTR [JS_FrameOwnBytecodeData+5], 1",
                f"jne NEAR PTR {orig}",
            ]
            gas_gate = [
                "cmp BYTE PTR [rip+JS_FrameOwnBytecodeData+5], 1",
                f"jne {orig}",
            ]
        else:
            # JS_FrameBorrowedField already gates itself via JS_FrameOwnBytecodeData+3.
            masm_gate = []
            gas_gate = []
        masm_body = [masm_inst(inst) for inst in body]
        masm_pic += [
            f"PUBLIC {name}",
            f"PUBLIC {name}_end",
            f"{name} PROC",
            *masm_gate,
            *masm_body,
            f"{name}_end LABEL BYTE",
            f"{name} ENDP",
        ]
        masm_pdata.append(
            f"DD IMAGEREL {name}, IMAGEREL {name}_end, IMAGEREL JS_FrameInterpPropertyCold_unwind"
        )
        gas_pic += [
            f".globl {name}, {name}_end",
            f".def {name}; .scl 2; .type 32; .endef",
            f"{name}:",
            *gas_gate,
            *body,
            f"{name}_end:",
        ]
        gas_pdata.append(f".rva {name}, {name}_end, JS_FrameInterpPropertyCold_unwind")

    masm_pic.append(".qjscold ENDS")
    masm_pdata.append(".pdata$zzqjscold ENDS")
    masm_lines += masm_pic + masm_pdata + ["END"]
    gas_lines += gas_pic + gas_pdata
    return masm_lines, gas_lines


def _inject_fast_ops_win64(masm_lines, gas_lines, upstream, layout):
    """Inject Win64 zero-exit native opcodes and fast C-host dispatch routing."""
    opcodes = re.findall(
        r"^DEF\(\s*(\w+)\s*,", (upstream / "quickjs-opcode.h").read_text(encoding="utf-8"), re.M
    )
    atoms = re.findall(
        r"^DEF\(\s*(\w+)\s*,", (upstream / "quickjs-atom.h").read_text(encoding="utf-8"), re.M
    )
    atom_id = {name: i + 1 for i, name in enumerate(atoms)}
    if (
        atom_id["length"] != layout["constants"]["JS_ATOM_length"]
        or atom_id["bigint"] != layout["constants"]["JS_ATOM_bigint"]
    ):
        raise ValueError("Win64 quickjs-atom.h enum mismatch against measured layout constants")

    prefix_rc = layout["reference_count_model"] == "allocator-prefix"
    rc_off = (
        layout["offsets"]["JSMallocBlockHeader.ref_count"]
        - layout["offsets"]["JSMallocBlockHeader.user_data"]
        if prefix_rc
        else layout["offsets"]["JSGCObjectHeader.ref_count"]
    )
    rc_disp = f"{rc_off:+d}" if rc_off else ""
    rt_atom_off = layout["offsets"]["JSRuntime.atom_array"]
    rt_csf_off = layout["offsets"]["JSRuntime.current_stack_frame"]
    obj_class_off = layout["offsets"]["JSObject.class_id"]
    obj_shape_off = layout["offsets"]["JSObject.shape"]
    obj_prop_off = layout["offsets"]["JSObject.prop"]
    bc_code_off = layout["offsets"]["JSFunctionBytecode.byte_code_buf"]
    bc_len_off = layout["offsets"]["JSFunctionBytecode.byte_code_len"]
    bc_pic_off = layout["offsets"].get("JSFunctionBytecode.property_ic")
    gvar_off = layout["offsets"]["JSContext.global_var_obj"]
    gobj_off = layout["offsets"]["JSContext.global_obj"]
    mask_off = layout["offsets"]["JSShape.prop_hash_mask"]
    shape_hash_off = layout["offsets"]["JSShape.hash_table"] if prefix_rc else 0
    arr_size_off = layout["offsets"]["JSObject.u.array.u1"]
    arr_values_off = layout["offsets"]["JSObject.u.array.u.values"]
    arr_count_off = layout["offsets"]["JSObject.u.array.count"]
    obj_fast_byte, obj_fast_mask = layout["bits"]["JSObject.fast_array"][0]
    obj_ext_byte, obj_ext_mask = layout["bits"]["JSObject.extensible"][0]
    obj_exotic_byte, obj_exotic_mask = layout["bits"]["JSObject.is_exotic"][0]
    ctx_cproto_off = layout["offsets"]["JSContext.class_proto"]
    tag_str = layout["constants"]["JS_TAG_STRING"]
    tag_rope = layout["constants"]["JS_TAG_STRING_ROPE"]
    tag_f64 = layout["constants"]["JS_TAG_FLOAT64"]
    cls_str = layout["constants"]["JS_CLASS_STRING"]
    cls_str_off = cls_str * 16
    cls_num_off = (cls_str - 1) * 16
    call_method_op = opcodes.index("call_method")
    js_prop_length = layout["constants"]["JS_PROP_LENGTH"]
    js_atom_length = layout["constants"]["JS_ATOM_length"]
    str_len_byte = layout["bits"]["JSString.len"][0][0]
    str_size = layout["sizes"]["JSString"]
    str_kind_byte, str_kind_mask = layout["bits"]["JSString.kind"][0]
    str_kind_mask3 = str_kind_mask * 3
    str_hash_next_off = layout["offsets"]["JSString.hash_next"]
    func_home_off = layout["offsets"]["JSObject.u.func.home_object"]
    cls_bc_func = layout["constants"]["JS_CLASS_BYTECODE_FUNCTION"]
    js_atom_private_brand = atom_id["Private_brand"]
    has_shape_prefix = prefix_rc and mask_off == 24 and shape_hash_off == 56
    drc_off = layout["offsets"].get("JSRuntime.drc_ok")
    html_byte, html_mask = layout["bits"]["JSObject.is_HTMLDDA"][0]
    cproto_off = layout["offsets"]["JSObject.u.cfunc.cproto"]
    cfunc_off = layout["offsets"]["JSObject.u.cfunc.c_function"]
    ctx_ic_off = layout["offsets"]["JSContext.interrupt_counter"]
    dump_byte = layout["bits"]["JSRuntime.dump_flags"][0][0]
    rt_pic_mode_off = layout["offsets"].get("JSRuntime.property_ic_mode")
    rc_fmt = f"{rc_off:+d}"
    cproto_magic = layout["constants"]["JS_CFUNC_generic_magic"]
    cproto_ff = layout["constants"]["JS_CFUNC_f_f"]
    cproto_fff = layout["constants"]["JS_CFUNC_f_f_f"]
    cproto_ctor_func = layout["constants"].get("JS_CFUNC_constructor_or_func", cproto_ff - 2)
    flags_mask = (
        layout["constants"]["JS_PROP_TMASK"]
        | layout["constants"]["JS_PROP_LENGTH"]
        | layout["constants"]["JS_PROP_WRITABLE"]
    )
    flags_writable = layout["constants"]["JS_PROP_WRITABLE"]
    flags_len_writable = flags_writable | js_prop_length

    # 1. Wire JS_FrameInterpHostDispatch -> JS_Win64HostDirectFast / JS_Win64HostNumericFast / Shared.
    # Also route OP_add slow boundary -> JS_Win64AddSlow, OP_add_loc string edges -> JS_Win64AddLocalStringCold,
    # OP_get_array_el/el2 string edges -> JS_Win64StringIndexCold, float inc/dec, and caught host exceptions.
    masm_ext_idx = masm_lines.index("EXTERN JS_FrameInterpHostDirectScoped:PROC")
    masm_lines[masm_ext_idx + 1 : masm_ext_idx + 1] = [
        "EXTERN JS_Win64HostDirectFast:PROC",
        "EXTERN JS_Win64HostNumericFast:PROC",
        "EXTERN JS_Win64HostCtorFuncFast:PROC",
        "EXTERN JS_Win64HostBoundFast:PROC",
        "EXTERN JS_Win64HostLeafTable:QWORD",
        "EXTERN JS_Win64AddSlow:PROC",
        "EXTERN JS_Win64AddLocalString:PROC",
        "EXTERN JS_Win64StringIndexStep:PROC",
        "EXTERN JS_Win64ForOfNext:PROC",
        "EXTERN JS_Win64ArrayFrom:PROC",
        "EXTERN JS_Win64Object:PROC",
        "EXTERN JS_Win64DefineField:PROC",
        "EXTERN JS_Win64InstanceOf:PROC",
        "EXTERN JS_Win64GetPrivateField:PROC",
        "EXTERN JS_Win64PutPrivateField:PROC",
        "EXTERN JS_Win64DefinePrivateField:PROC",
        "EXTERN JS_Win64GetArrayElStrObj:PROC",
        "EXTERN JS_Win64PutArrayElStrObj:PROC",
        "EXTERN JS_FastArrayFromDirect:PROC",
        "EXTERN JS_FastAppend:PROC",
        "EXTERN JS_FastApply:PROC",
        "EXTERN JS_FastPutArrayElStrObj:PROC",
        "EXTERN JS_FastDefineArrayElStrObj:PROC",
        "EXTERN JS_FastForInNext:PROC",
        "EXTERN JS_FastForInStart:PROC",
        "EXTERN JS_FastForOfStart:PROC",
        "EXTERN JS_FastCopyDataProperties:PROC",
        "EXTERN JS_FastIn:PROC",
        "EXTERN JS_FastFClosure8:PROC",
        "EXTERN JS_FastCheckBrand:PROC",
        "EXTERN JS_FastAddBrand:PROC",
        "EXTERN JS_FastPutArrayElRcFree:PROC",
        "EXTERN JS_FastDelete:PROC",
        "EXTERN JS_FastPutObjectIntEl:PROC",
        "EXTERN JS_FastNullProto:PROC",
        *(["EXTERN JS_FastPutVarInitCell:PROC"] if bc_pic_off is not None else []),
        "JS_Win64HostExceptionResume PROTO",
        "JS_Win64AddLocalStringCold PROTO",
        "JS_Win64StringIndexCold PROTO",
        "JS_Win64GetArrayElStrKey PROTO",
        "JS_Win64PutArrayElObjInt PROTO",
        "JS_Win64PutArrayElStrKey PROTO",
        "JS_Win64PutArrayElRcFree PROTO",
        "JS_Win64GetField2Prim PROTO",
        *(["JS_Win64GetLengthObjCache PROTO"] if rt_pic_mode_off is not None else []),
        "JS_Win64HostLeafAsm PROTO",
        "JS_Win64FloatIncLoc PROTO",
        "JS_Win64FloatDecLoc PROTO",
        "JS_Win64FloatInc PROTO",
        "JS_Win64FloatDec PROTO",
        "JS_Win64FloatPostInc PROTO",
        "JS_Win64FloatPostDec PROTO",
        "JS_Win64StrictEqString PROTO",
        *(
            ["EXTERN js_hybrid_drop_string1:PROC", "JS_Win64SlowDropRc1 PROTO"]
            if drc_off is not None
            else []
        ),
    ]
    masm_text_tmp = "\n".join(masm_lines)
    masm_text_tmp = replace_once(
        masm_text_tmp,
        "call JS_FrameInterpBig_add",
        "call JS_Win64AddSlow",
        "Win64 MASM OP_add fast string/rope route",
    )
    masm_text_tmp = replace_once(
        masm_text_tmp,
        "interp_host_exception::\n"
        "mov rcx, rbx\n"
        "call JS_FrameInterpSlow\n"
        "mov rbp, QWORD PTR [rbx]\n"
        "mov r12, QWORD PTR [rbx+16]\n"
        "mov r13, QWORD PTR [rbx+24]\n"
        "jmp interp_exit",
        "interp_host_exception::\n"
        "mov rcx, rbx\n"
        "call JS_FrameInterpSlow\n"
        "mov rbp, QWORD PTR [rbx]\n"
        "mov r12, QWORD PTR [rbx+16]\n"
        "mov r13, QWORD PTR [rbx+24]\n"
        "jmp NEAR PTR JS_Win64HostExceptionResume",
        "Win64 MASM caught host exception continuation",
    )
    for op_arr in ("interp_get_array_el", "interp_get_array_el2"):
        str_key_jmp = (
            "jne NEAR PTR JS_Win64GetArrayElStrKey"
            if op_arr == "interp_get_array_el"
            else "jne interp_slow"
        )
        masm_text_tmp = replace_once(
            masm_text_tmp,
            f"{op_arr}::\ncmp DWORD PTR [r13-8], 0\njne interp_slow\n"
            "cmp DWORD PTR [r13-24], -1\njne interp_slow",
            f"{op_arr}::\ncmp DWORD PTR [r13-8], 0\n{str_key_jmp}\n"
            "cmp DWORD PTR [r13-24], -1\njne NEAR PTR JS_Win64StringIndexCold",
            f"Win64 MASM {op_arr} string-index route",
        )
        masm_text_tmp = replace_once(
            masm_text_tmp,
            f"{op_arr}_indexed_own::\n"
            "test BYTE PTR [JS_FrameSlowDirectData], 16\n"
            "jnz interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            "jne interp_slow",
            f"{op_arr}_indexed_own::\n"
            "test BYTE PTR [JS_FrameSlowDirectData], 16\n"
            "jnz interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            f"je {op_arr}_indexed_own_class_ok\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 1\n"
            "jne interp_slow\n"
            f"test BYTE PTR [r8+{obj_exotic_byte}], {obj_exotic_mask}\n"
            "jnz interp_slow\n"
            f"{op_arr}_indexed_own_class_ok::",
            f"Win64 MASM {op_arr} plain-object indexed own get",
        )
        masm_text_tmp = replace_once(
            masm_text_tmp,
            f"cmp WORD PTR [r8+{obj_class_off}], 32\n"
            f"je NEAR PTR {op_arr}_typed_float32\njmp interp_slow",
            f"cmp WORD PTR [r8+{obj_class_off}], 32\nje NEAR PTR {op_arr}_typed_float32\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 1\nje {op_arr}_indexed_own\njmp interp_slow",
            f"Win64 MASM {op_arr} typed plain-object route",
        )
    if rt_pic_mode_off is not None:
        masm_text_tmp = replace_once(
            masm_text_tmp,
            "interp_win64_get_length_obj::\n"
            "mov r8, QWORD PTR [r13-16]\n"
            f"cmp DWORD PTR [r8{rc_fmt}], 1\n"
            "jle NEAR PTR interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            "jne NEAR PTR interp_slow",
            "interp_win64_get_length_obj::\n"
            "mov r8, QWORD PTR [r13-16]\n"
            f"cmp DWORD PTR [r8{rc_fmt}], 1\n"
            "jle NEAR PTR interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            "jne NEAR PTR JS_Win64GetLengthObjCache",
            "Win64 MASM get_length object getter cache route",
        )
    masm_text_tmp = replace_once(
        masm_text_tmp,
        "interp_host_call::\nmov eax, DWORD PTR [rsp+56]",
        f"interp_host_call::\ncmp WORD PTR [rdx+{obj_class_off}], 12\n"
        "je NEAR PTR JS_Win64HostLeafAsm\n"
        "interp_host_call_slow::\nmov eax, DWORD PTR [rsp+56]",
        "Win64 MASM pure-ASM host leaf route",
    )
    masm_text_tmp = replace_once(
        masm_text_tmp,
        "interp_get_field2::\ncmp DWORD PTR [r13-8], -1\njne interp_property_slow_get_field2",
        "interp_get_field2::\ncmp DWORD PTR [r13-8], -1\njne NEAR PTR JS_Win64GetField2Prim",
        "Win64 MASM get_field2 primitive prototype route",
    )
    if bc_pic_off is not None:
        masm_text_tmp = replace_once(
            masm_text_tmp,
            "property_ic_M2_primitive:\njmp NEAR PTR interp_get_field2",
            "property_ic_M2_primitive:\njmp NEAR PTR JS_Win64GetField2Prim",
            "Win64 MASM M2 PIC primitive prototype route",
        )
    masm_text_tmp = replace_once(
        masm_text_tmp,
        "interp_put_array_el::\ncmp DWORD PTR [r13-24], 0\njne interp_slow",
        "interp_put_array_el::\ncmp DWORD PTR [r13-24], 0\njne NEAR PTR JS_Win64PutArrayElStrKey",
        "Win64 MASM put_array_el string-key route",
    )
    masm_text_tmp = replace_once(
        masm_text_tmp,
        f"cmp WORD PTR [r8+{obj_class_off}], 32\nje NEAR PTR interp_put_array_el_typed_float32\njmp interp_slow",
        f"cmp WORD PTR [r8+{obj_class_off}], 32\nje NEAR PTR interp_put_array_el_typed_float32\njmp NEAR PTR JS_Win64PutArrayElObjInt",
        "Win64 MASM put_array_el object int-key route",
    )
    masm_text_tmp = replace_once(
        masm_text_tmp,
        f"cmp WORD PTR [rax+{obj_class_off}], 12\n"
        "jne interp_host_dispatch_legacy\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_magic}\n"
        "ja interp_host_dispatch_legacy\n"
        "jmp JS_FrameInterpHostDirectScoped\n"
        "interp_host_dispatch_legacy::\n"
        "jmp JS_FrameInterpHostScoped",
        f"cmp WORD PTR [rax+{obj_class_off}], 12\n"
        "jne interp_host_dispatch_non_cfunc\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_magic}\n"
        "jbe interp_host_dispatch_direct\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_ff}\n"
        "je interp_host_dispatch_numeric\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_fff}\n"
        "je interp_host_dispatch_numeric\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_ctor_func}\n"
        "jne interp_host_dispatch_legacy\n"
        "jmp JS_Win64HostCtorFuncFast\n"
        "interp_host_dispatch_numeric::\n"
        "jmp JS_Win64HostNumericFast\n"
        "interp_host_dispatch_direct::\n"
        "jmp JS_Win64HostDirectFast\n"
        "interp_host_dispatch_non_cfunc::\n"
        f"cmp WORD PTR [rax+{obj_class_off}], 14\n"
        "je interp_host_dispatch_bound\n"
        "interp_host_dispatch_legacy::\n"
        "jmp JS_FrameInterpHostShared\n"
        "interp_host_dispatch_bound::\n"
        "jmp JS_Win64HostBoundFast",
        "Win64 MASM fast host dispatch",
    )
    masm_lines = masm_text_tmp.splitlines()

    gas_text_tmp = "\n".join(gas_lines)
    gas_text_tmp = replace_once(
        gas_text_tmp,
        "call JS_FrameInterpBig_add",
        "call JS_Win64AddSlow",
        "Win64 GAS OP_add fast string/rope route",
    )
    gas_text_tmp = replace_once(
        gas_text_tmp,
        "interp_host_exception:\n"
        "mov rcx, rbx\n"
        "call JS_FrameInterpSlow\n"
        "mov rbp, QWORD PTR [rbx]\n"
        "mov r12, QWORD PTR [rbx+16]\n"
        "mov r13, QWORD PTR [rbx+24]\n"
        "jmp interp_exit",
        "interp_host_exception:\n"
        "mov rcx, rbx\n"
        "call JS_FrameInterpSlow\n"
        "mov rbp, QWORD PTR [rbx]\n"
        "mov r12, QWORD PTR [rbx+16]\n"
        "mov r13, QWORD PTR [rbx+24]\n"
        "jmp JS_Win64HostExceptionResume",
        "Win64 GAS caught host exception continuation",
    )
    for op_arr in ("interp_get_array_el", "interp_get_array_el2"):
        str_key_jmp = (
            "jne JS_Win64GetArrayElStrKey" if op_arr == "interp_get_array_el" else "jne interp_slow"
        )
        gas_text_tmp = replace_once(
            gas_text_tmp,
            f"{op_arr}:\ncmp DWORD PTR [r13-8], 0\njne interp_slow\n"
            "cmp DWORD PTR [r13-24], -1\njne interp_slow",
            f"{op_arr}:\ncmp DWORD PTR [r13-8], 0\n{str_key_jmp}\n"
            "cmp DWORD PTR [r13-24], -1\njne JS_Win64StringIndexCold",
            f"Win64 GAS {op_arr} string-index route",
        )
        gas_text_tmp = replace_once(
            gas_text_tmp,
            f"{op_arr}_indexed_own:\n"
            "test BYTE PTR [rip+JS_FrameSlowDirectData], 16\n"
            "jnz interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            "jne interp_slow",
            f"{op_arr}_indexed_own:\n"
            "test BYTE PTR [rip+JS_FrameSlowDirectData], 16\n"
            "jnz interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            f"je {op_arr}_indexed_own_class_ok\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 1\n"
            "jne interp_slow\n"
            f"test BYTE PTR [r8+{obj_exotic_byte}], {obj_exotic_mask}\n"
            "jnz interp_slow\n"
            f"{op_arr}_indexed_own_class_ok:",
            f"Win64 GAS {op_arr} plain-object indexed own get",
        )
        gas_text_tmp = replace_once(
            gas_text_tmp,
            f"cmp WORD PTR [r8+{obj_class_off}], 32\nje {op_arr}_typed_float32\njmp interp_slow",
            f"cmp WORD PTR [r8+{obj_class_off}], 32\nje {op_arr}_typed_float32\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 1\nje {op_arr}_indexed_own\njmp interp_slow",
            f"Win64 GAS {op_arr} typed plain-object route",
        )
    if rt_pic_mode_off is not None:
        gas_text_tmp = replace_once(
            gas_text_tmp,
            "interp_win64_get_length_obj:\n"
            "mov r8, QWORD PTR [r13-16]\n"
            f"cmp DWORD PTR [r8{rc_fmt}], 1\n"
            "jle interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            "jne interp_slow",
            "interp_win64_get_length_obj:\n"
            "mov r8, QWORD PTR [r13-16]\n"
            f"cmp DWORD PTR [r8{rc_fmt}], 1\n"
            "jle interp_slow\n"
            f"cmp WORD PTR [r8+{obj_class_off}], 2\n"
            "jne JS_Win64GetLengthObjCache",
            "Win64 GAS get_length object getter cache route",
        )
    gas_text_tmp = replace_once(
        gas_text_tmp,
        "interp_host_call:\nmov eax, DWORD PTR [rsp+56]",
        f"interp_host_call:\ncmp WORD PTR [rdx+{obj_class_off}], 12\n"
        "je JS_Win64HostLeafAsm\n"
        "interp_host_call_slow:\nmov eax, DWORD PTR [rsp+56]",
        "Win64 GAS pure-ASM host leaf route",
    )
    gas_text_tmp = replace_once(
        gas_text_tmp,
        "interp_get_field2:\ncmp DWORD PTR [r13-8], -1\njne interp_property_slow_get_field2",
        "interp_get_field2:\ncmp DWORD PTR [r13-8], -1\njne JS_Win64GetField2Prim",
        "Win64 GAS get_field2 primitive prototype route",
    )
    if bc_pic_off is not None:
        gas_text_tmp = replace_once(
            gas_text_tmp,
            "property_ic_M2_primitive:\njmp interp_get_field2",
            "property_ic_M2_primitive:\njmp JS_Win64GetField2Prim",
            "Win64 GAS M2 PIC primitive prototype route",
        )
    gas_text_tmp = replace_once(
        gas_text_tmp,
        "interp_put_array_el:\ncmp DWORD PTR [r13-24], 0\njne interp_slow",
        "interp_put_array_el:\ncmp DWORD PTR [r13-24], 0\njne JS_Win64PutArrayElStrKey",
        "Win64 GAS put_array_el string-key route",
    )
    gas_text_tmp = replace_once(
        gas_text_tmp,
        f"cmp WORD PTR [r8+{obj_class_off}], 32\nje interp_put_array_el_typed_float32\njmp interp_slow",
        f"cmp WORD PTR [r8+{obj_class_off}], 32\nje interp_put_array_el_typed_float32\njmp JS_Win64PutArrayElObjInt",
        "Win64 GAS put_array_el object int-key route",
    )
    gas_text_tmp = replace_once(
        gas_text_tmp,
        f"cmp WORD PTR [rax+{obj_class_off}], 12\n"
        "jne interp_host_dispatch_legacy\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_magic}\n"
        "ja interp_host_dispatch_legacy\n"
        "jmp JS_FrameInterpHostDirectScoped\n"
        "interp_host_dispatch_legacy:\n"
        "jmp JS_FrameInterpHostScoped",
        f"cmp WORD PTR [rax+{obj_class_off}], 12\n"
        "jne interp_host_dispatch_non_cfunc\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_magic}\n"
        "jbe interp_host_dispatch_direct\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_ff}\n"
        "je interp_host_dispatch_numeric\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_fff}\n"
        "je interp_host_dispatch_numeric\n"
        f"cmp BYTE PTR [rax+{cproto_off}], {cproto_ctor_func}\n"
        "jne interp_host_dispatch_legacy\n"
        "jmp JS_Win64HostCtorFuncFast\n"
        "interp_host_dispatch_numeric:\n"
        "jmp JS_Win64HostNumericFast\n"
        "interp_host_dispatch_direct:\n"
        "jmp JS_Win64HostDirectFast\n"
        "interp_host_dispatch_non_cfunc:\n"
        f"cmp WORD PTR [rax+{obj_class_off}], 14\n"
        "je interp_host_dispatch_bound\n"
        "interp_host_dispatch_legacy:\n"
        "jmp JS_FrameInterpHostShared\n"
        "interp_host_dispatch_bound:\n"
        "jmp JS_Win64HostBoundFast",
        "Win64 GAS fast host dispatch",
    )
    gas_lines = gas_text_tmp.splitlines()

    # Route the two numeric rejection edges in interp_add_loc_mixed -> JS_Win64AddLocalStringCold.
    for lines_ref, lbl, repl in (
        (masm_lines, "interp_add_loc_mixed::", "jne NEAR PTR JS_Win64AddLocalStringCold"),
        (gas_lines, "interp_add_loc_mixed:", "jne JS_Win64AddLocalStringCold"),
    ):
        begin = lines_ref.index(lbl)
        end = lines_ref.index("jmp QWORD PTR [rdi+rax*8]", begin) + 1
        hits = [i for i in range(begin, end) if lines_ref[i].strip() == "jne interp_slow"]
        if len(hits) != 2:
            raise ValueError(f"Review Win64 add_loc rejection edges ({lbl}: {len(hits)})")
        for idx in hits:
            lines_ref[idx] = repl

    # Route cold non-int inc/dec edges -> JS_Win64Float* normalizers.
    for op_lbl, off_cmp, expected_cmp, target in (
        ("interp_inc_loc", 4, "cmp DWORD PTR [r8+8], 0", "JS_Win64FloatIncLoc"),
        ("interp_dec_loc", 4, "cmp DWORD PTR [r8+8], 0", "JS_Win64FloatDecLoc"),
        ("interp_inc", 1, "cmp DWORD PTR [r13-8], 0", "JS_Win64FloatInc"),
        ("interp_dec", 1, "cmp DWORD PTR [r13-8], 0", "JS_Win64FloatDec"),
        ("interp_post_inc", 1, "cmp DWORD PTR [r13-8], 0", "JS_Win64FloatPostInc"),
        ("interp_post_dec", 1, "cmp DWORD PTR [r13-8], 0", "JS_Win64FloatPostDec"),
    ):
        for lines_ref, suffix, jprefix in (
            (masm_lines, "::", "jne NEAR PTR "),
            (gas_lines, ":", "jne "),
        ):
            idx = lines_ref.index(op_lbl + suffix)
            if (
                lines_ref[idx + off_cmp].strip() != expected_cmp
                or lines_ref[idx + off_cmp + 1].strip() != "jne interp_slow"
            ):
                raise ValueError(f"Review Win64 inc/dec handler shape for {op_lbl}{suffix}")
            lines_ref[idx + off_cmp + 1] = jprefix + target

    # Route strict_eq/strict_neq non-object and ref-vs-ref fallback -> JS_Win64StrictEqString.
    for lines_ref, suffix, jne_prefix, js_prefix in (
        (masm_lines, "::", "jne NEAR PTR ", "js NEAR PTR "),
        (gas_lines, ":", "jne ", "js "),
    ):
        idx_lhs = lines_ref.index("interp_win64_strict_lhs_imm" + suffix)
        if (
            lines_ref[idx_lhs + 1].strip() != "test edx, edx"
            or lines_ref[idx_lhs + 2].strip() != "js interp_win64_strict_c"
        ):
            raise ValueError(f"Review Win64 strict_eq lhs edge ({suffix})")
        lines_ref[idx_lhs + 2] = js_prefix + "JS_Win64StrictEqString"
        idx = lines_ref.index("interp_win64_strict_rhs" + suffix)
        if (
            lines_ref[idx + 1].strip() != "cmp edx, -1"
            or lines_ref[idx + 2].strip() != "jne interp_win64_strict_c"
            or lines_ref[idx + 3].strip() != "test eax, eax"
            or lines_ref[idx + 4].strip() != "js interp_win64_strict_c"
        ):
            raise ValueError(f"Review Win64 strict_eq rhs edge ({suffix})")
        lines_ref[idx + 2] = jne_prefix + "JS_Win64StrictEqString"
        lines_ref[idx + 4] = js_prefix + "JS_Win64StrictEqString"

    # Route dense array overwrite of rc==1 element -> JS_Win64PutArrayElRcFree.
    for lines_ref, jmp_prefix in ((masm_lines, "jmp NEAR PTR "), (gas_lines, "jmp ")):
        idx = next(
            i
            for i, line in enumerate(lines_ref)
            if line.strip() in ("interp_put_array_el_rc_free:", "interp_put_array_el_rc_free::")
        )
        if lines_ref[idx + 1].strip() not in ("jmp interp_slow", "jmp NEAR PTR interp_slow"):
            raise ValueError(
                f"Review Win64 interp_put_array_el_rc_free shape: {lines_ref[idx + 1]}"
            )
        lines_ref[idx + 1] = jmp_prefix + "JS_Win64PutArrayElRcFree"

    # Route rc==1 string/rope OP_drop -> JS_Win64SlowDropRc1 (direct js_hybrid_drop_string1 leaf).
    if drc_off is not None:
        for lines_ref, jprefix in ((masm_lines, "jle NEAR PTR "), (gas_lines, "jle ")):
            idx = next(
                i
                for i, line in enumerate(lines_ref)
                if line.strip() in ("interp_property_slow_drop:", "interp_property_slow_drop::")
            )
            if (
                lines_ref[idx + 1].strip() != "mov rax, QWORD PTR [r13-16]"
                or lines_ref[idx + 2].strip() != f"cmp DWORD PTR [rax{rc_disp}], 1"
                or lines_ref[idx + 3].strip() != "jle interp_property_slow_drop_c"
            ):
                raise ValueError("Review Win64 interp_property_slow_drop shape")
            lines_ref[idx + 3] = jprefix + "JS_Win64SlowDropRc1"

    # Expose labels in MASM so cold .qjscold handlers can branch back into .text / PropertyCold.
    masm_expose = {
        "interp_slow",
        "interp_reload",
        "interp_exit",
        "interp_win64_strict_c",
        "interp_primitive_eq_store",
        "interp_primitive_eq_true",
        "interp_property_slow_drop_c",
    }
    masm_lines = [
        line.strip()[:-1] + "::"
        if line.strip().endswith(":")
        and not line.strip().endswith("::")
        and line.strip()[:-1] in masm_expose
        else line
        for line in masm_lines
    ]

    # 2. Zero-exit native opcode handlers (Win64 ABI safe: only volatile GPRs & xmm0..xmm3).
    dispatch = [
        "inc r12",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
    ]
    extra_ops = [
        (
            "push_bigint_i32",
            "JS_Win64PushBigIntI32",
            [
                "mov eax, DWORD PTR [r12+1]",
                "mov QWORD PTR [r13], rax",
                "mov QWORD PTR [r13+8], 7",
                "add r13, 16",
                "add r12, 5",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
        (
            "check_object",
            "JS_Win64CheckObject",
            [
                "cmp DWORD PTR [r13-8], -1",
                "jne interp_slow",
                *dispatch,
            ],
        ),
        (
            "to_object",
            "JS_Win64ToObject",
            [
                "cmp DWORD PTR [r13-8], -1",
                "jne interp_slow",
                *dispatch,
            ],
        ),
        (
            "plus",
            "JS_Win64Plus",
            [
                "mov eax, DWORD PTR [r13-8]",
                "test eax, eax",
                "jz win64_plus_ok",
                "cmp eax, 8",
                "jne interp_slow",
                "win64_plus_ok:",
                *dispatch,
            ],
        ),
        (
            "nip1",
            "JS_Win64Nip1",
            [
                "cmp DWORD PTR [r13-40], 0",
                "jge win64_nip1_move",
                "mov rax, QWORD PTR [r13-48]",
                f"cmp DWORD PTR [rax{rc_disp}], 1",
                "jle interp_slow",
                f"dec DWORD PTR [rax{rc_disp}]",
                "win64_nip1_move:",
                "movdqu xmm0, XMMWORD PTR [r13-32]",
                "movdqu xmm1, XMMWORD PTR [r13-16]",
                "movdqu XMMWORD PTR [r13-48], xmm0",
                "movdqu XMMWORD PTR [r13-32], xmm1",
                "sub r13, 16",
                *dispatch,
            ],
        ),
        (
            "dup3",
            "JS_Win64Dup3",
            [
                "mov rax, QWORD PTR [r13-48]",
                "mov rdx, QWORD PTR [r13-40]",
                "test edx, edx",
                "jns win64_dup3_1",
                f"inc DWORD PTR [rax{rc_disp}]",
                "win64_dup3_1:",
                "mov QWORD PTR [r13], rax",
                "mov QWORD PTR [r13+8], rdx",
                "mov rax, QWORD PTR [r13-32]",
                "mov rdx, QWORD PTR [r13-24]",
                "test edx, edx",
                "jns win64_dup3_2",
                f"inc DWORD PTR [rax{rc_disp}]",
                "win64_dup3_2:",
                "mov QWORD PTR [r13+16], rax",
                "mov QWORD PTR [r13+24], rdx",
                "mov rax, QWORD PTR [r13-16]",
                "mov rdx, QWORD PTR [r13-8]",
                "test edx, edx",
                "jns win64_dup3_3",
                f"inc DWORD PTR [rax{rc_disp}]",
                "win64_dup3_3:",
                "mov QWORD PTR [r13+32], rax",
                "mov QWORD PTR [r13+40], rdx",
                "add r13, 48",
                *dispatch,
            ],
        ),
        (
            "insert4",
            "JS_Win64Insert4",
            [
                "mov rax, QWORD PTR [r13-16]",
                "mov rdx, QWORD PTR [r13-8]",
                "mov QWORD PTR [r13], rax",
                "mov QWORD PTR [r13+8], rdx",
                "movdqu xmm0, XMMWORD PTR [r13-32]",
                "movdqu XMMWORD PTR [r13-16], xmm0",
                "movdqu xmm0, XMMWORD PTR [r13-48]",
                "movdqu XMMWORD PTR [r13-32], xmm0",
                "movdqu xmm0, XMMWORD PTR [r13-64]",
                "movdqu XMMWORD PTR [r13-48], xmm0",
                "test edx, edx",
                "jns win64_ins4_done",
                f"inc DWORD PTR [rax{rc_disp}]",
                "win64_ins4_done:",
                "mov QWORD PTR [r13-64], rax",
                "mov QWORD PTR [r13-56], rdx",
                "add r13, 16",
                *dispatch,
            ],
        ),
        (
            "perm3",
            "JS_Win64Perm3",
            [
                "movdqu xmm0, XMMWORD PTR [r13-32]",
                "movdqu xmm1, XMMWORD PTR [r13-48]",
                "movdqu XMMWORD PTR [r13-48], xmm0",
                "movdqu XMMWORD PTR [r13-32], xmm1",
                *dispatch,
            ],
        ),
        (
            "perm4",
            "JS_Win64Perm4",
            [
                "movdqu xmm0, XMMWORD PTR [r13-32]",
                "movdqu xmm1, XMMWORD PTR [r13-48]",
                "movdqu xmm2, XMMWORD PTR [r13-64]",
                "movdqu XMMWORD PTR [r13-32], xmm1",
                "movdqu XMMWORD PTR [r13-48], xmm2",
                "movdqu XMMWORD PTR [r13-64], xmm0",
                *dispatch,
            ],
        ),
        (
            "perm5",
            "JS_Win64Perm5",
            [
                "movdqu xmm0, XMMWORD PTR [r13-32]",
                "movdqu xmm1, XMMWORD PTR [r13-48]",
                "movdqu XMMWORD PTR [r13-32], xmm1",
                "movdqu xmm1, XMMWORD PTR [r13-64]",
                "movdqu XMMWORD PTR [r13-48], xmm1",
                "movdqu xmm1, XMMWORD PTR [r13-80]",
                "movdqu XMMWORD PTR [r13-64], xmm1",
                "movdqu XMMWORD PTR [r13-80], xmm0",
                *dispatch,
            ],
        ),
        (
            "swap2",
            "JS_Win64Swap2",
            [
                "movdqu xmm0, XMMWORD PTR [r13-64]",
                "movdqu xmm1, XMMWORD PTR [r13-48]",
                "movdqu xmm2, XMMWORD PTR [r13-32]",
                "movdqu xmm3, XMMWORD PTR [r13-16]",
                "movdqu XMMWORD PTR [r13-64], xmm2",
                "movdqu XMMWORD PTR [r13-48], xmm3",
                "movdqu XMMWORD PTR [r13-32], xmm0",
                "movdqu XMMWORD PTR [r13-16], xmm1",
                *dispatch,
            ],
        ),
        (
            "rot3l",
            "JS_Win64Rot3l",
            [
                "movdqu xmm0, XMMWORD PTR [r13-48]",
                "movdqu xmm1, XMMWORD PTR [r13-32]",
                "movdqu xmm2, XMMWORD PTR [r13-16]",
                "movdqu XMMWORD PTR [r13-48], xmm1",
                "movdqu XMMWORD PTR [r13-32], xmm2",
                "movdqu XMMWORD PTR [r13-16], xmm0",
                *dispatch,
            ],
        ),
        (
            "rot3r",
            "JS_Win64Rot3r",
            [
                "movdqu xmm0, XMMWORD PTR [r13-16]",
                "movdqu xmm1, XMMWORD PTR [r13-32]",
                "movdqu xmm2, XMMWORD PTR [r13-48]",
                "movdqu XMMWORD PTR [r13-16], xmm1",
                "movdqu XMMWORD PTR [r13-32], xmm2",
                "movdqu XMMWORD PTR [r13-48], xmm0",
                *dispatch,
            ],
        ),
        (
            "rot4l",
            "JS_Win64Rot4l",
            [
                "movdqu xmm0, XMMWORD PTR [r13-64]",
                "movdqu xmm1, XMMWORD PTR [r13-48]",
                "movdqu xmm2, XMMWORD PTR [r13-32]",
                "movdqu xmm3, XMMWORD PTR [r13-16]",
                "movdqu XMMWORD PTR [r13-64], xmm1",
                "movdqu XMMWORD PTR [r13-48], xmm2",
                "movdqu XMMWORD PTR [r13-32], xmm3",
                "movdqu XMMWORD PTR [r13-16], xmm0",
                *dispatch,
            ],
        ),
        (
            "rot5l",
            "JS_Win64Rot5l",
            [
                "movdqu xmm0, XMMWORD PTR [r13-80]",
                "movdqu xmm1, XMMWORD PTR [r13-64]",
                "movdqu XMMWORD PTR [r13-80], xmm1",
                "movdqu xmm1, XMMWORD PTR [r13-48]",
                "movdqu XMMWORD PTR [r13-64], xmm1",
                "movdqu xmm1, XMMWORD PTR [r13-32]",
                "movdqu XMMWORD PTR [r13-48], xmm1",
                "movdqu xmm1, XMMWORD PTR [r13-16]",
                "movdqu XMMWORD PTR [r13-32], xmm1",
                "movdqu XMMWORD PTR [r13-16], xmm0",
                *dispatch,
            ],
        ),
        (
            "typeof_is_undefined",
            "JS_Win64TypeofIsUndefined",
            [
                "mov eax, DWORD PTR [r13-8]",
                "cmp eax, -1",
                "je win64_tiu_obj",
                "cmp eax, -6",
                "jg win64_tiu_imm",
                "cmp eax, -9",
                "jl interp_slow",
                "mov r8, QWORD PTR [r13-16]",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_slow",
                f"dec DWORD PTR [r8{rc_disp}]",
                "jmp win64_tiu_false",
                "win64_tiu_obj:",
                "mov r8, QWORD PTR [r13-16]",
                f"test BYTE PTR [r8+{html_byte}], {html_mask}",
                "jnz interp_slow",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_slow",
                f"dec DWORD PTR [r8{rc_disp}]",
                "win64_tiu_false:",
                "mov QWORD PTR [r13-16], 0",
                "mov QWORD PTR [r13-8], 1",
                *dispatch,
                "win64_tiu_imm:",
                "cmp eax, 3",
                "je win64_tiu_true",
                "jb win64_tiu_false",
                "cmp eax, 7",
                "je win64_tiu_false",
                "cmp eax, 8",
                "je win64_tiu_false",
                "jmp interp_slow",
                "win64_tiu_true:",
                "mov QWORD PTR [r13-16], 1",
                "mov QWORD PTR [r13-8], 1",
                *dispatch,
            ],
        ),
        (
            "typeof_is_function",
            "JS_Win64TypeofIsFunction",
            [
                "mov eax, DWORD PTR [r13-8]",
                "cmp eax, -1",
                "je win64_tif_obj",
                "cmp eax, -6",
                "jg win64_tif_imm",
                "cmp eax, -9",
                "jl interp_slow",
                "mov r8, QWORD PTR [r13-16]",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_slow",
                f"dec DWORD PTR [r8{rc_disp}]",
                "win64_tif_false:",
                "mov QWORD PTR [r13-16], 0",
                "mov QWORD PTR [r13-8], 1",
                *dispatch,
                "win64_tif_obj:",
                "mov r8, QWORD PTR [r13-16]",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_slow",
                f"test BYTE PTR [r8+{html_byte}], {html_mask}",
                "jnz win64_tif_obj_false",
                f"movzx ecx, WORD PTR [r8+{obj_class_off}]",
                "cmp ecx, 13",
                "je win64_tif_obj_true",
                "cmp ecx, 12",
                "je win64_tif_obj_true",
                "cmp ecx, 1",
                "je win64_tif_obj_false",
                "cmp ecx, 2",
                "je win64_tif_obj_false",
                "cmp ecx, 5",
                "jne interp_slow",
                "win64_tif_obj_false:",
                f"dec DWORD PTR [r8{rc_disp}]",
                "jmp win64_tif_false",
                "win64_tif_obj_true:",
                f"dec DWORD PTR [r8{rc_disp}]",
                "mov QWORD PTR [r13-16], 1",
                "mov QWORD PTR [r13-8], 1",
                *dispatch,
                "win64_tif_imm:",
                "cmp eax, 3",
                "jbe win64_tif_false",
                "cmp eax, 7",
                "je win64_tif_false",
                "cmp eax, 8",
                "je win64_tif_false",
                "jmp interp_slow",
            ],
        ),
        (
            "typeof",
            "JS_Win64Typeof",
            [
                "mov eax, DWORD PTR [r13-8]",
                "cmp eax, -1",
                "je win64_to_obj",
                "cmp eax, -6",
                "jg win64_to_imm",
                "cmp eax, -9",
                "jl interp_slow",
                "mov r8, QWORD PTR [r13-16]",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_slow",
                f"dec DWORD PTR [r8{rc_disp}]",
                "cmp eax, -7",
                "je win64_to_str",
                "cmp eax, -6",
                "je win64_to_str",
                "cmp eax, -8",
                "je win64_to_sym",
                f"mov ecx, {atom_id['bigint']}",
                "jmp win64_to_ret",
                "win64_to_obj:",
                "mov r8, QWORD PTR [r13-16]",
                f"test BYTE PTR [r8+{html_byte}], {html_mask}",
                "jnz interp_slow",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_slow",
                f"movzx ecx, WORD PTR [r8+{obj_class_off}]",
                "cmp ecx, 1",
                "je win64_to_obj_ok",
                "cmp ecx, 2",
                "je win64_to_obj_ok",
                "cmp ecx, 13",
                "je win64_to_fn_ok",
                "cmp ecx, 12",
                "jne interp_slow",
                "win64_to_fn_ok:",
                f"dec DWORD PTR [r8{rc_disp}]",
                f"mov ecx, {atom_id['function']}",
                "jmp win64_to_ret",
                "win64_to_obj_ok:",
                f"dec DWORD PTR [r8{rc_disp}]",
                f"mov ecx, {atom_id['object']}",
                "jmp win64_to_ret",
                "win64_to_imm:",
                "test eax, eax",
                "jz win64_to_num",
                "cmp eax, 8",
                "je win64_to_num",
                "cmp eax, 3",
                "je win64_to_undef",
                "cmp eax, 1",
                "je win64_to_bool",
                "cmp eax, 2",
                "je win64_to_null",
                "cmp eax, 7",
                "jne interp_slow",
                f"mov ecx, {atom_id['bigint']}",
                "jmp win64_to_ret",
                "win64_to_str:",
                f"mov ecx, {atom_id['string']}",
                "jmp win64_to_ret",
                "win64_to_sym:",
                f"mov ecx, {atom_id['symbol']}",
                "jmp win64_to_ret",
                "win64_to_num:",
                f"mov ecx, {atom_id['number']}",
                "jmp win64_to_ret",
                "win64_to_bool:",
                f"mov ecx, {atom_id['boolean']}",
                "jmp win64_to_ret",
                "win64_to_null:",
                f"mov ecx, {atom_id['object']}",
                "jmp win64_to_ret",
                "win64_to_undef:",
                f"mov ecx, {atom_id['undefined']}",
                "win64_to_ret:",
                "mov r8, QWORD PTR [rbx+56]",
                f"mov r8, QWORD PTR [r8+{rt_atom_off}]",
                "mov r8, QWORD PTR [r8+rcx*8]",
                f"inc DWORD PTR [r8{rc_disp}]",
                "mov QWORD PTR [r13-16], r8",
                "mov QWORD PTR [r13-8], -7",
                *dispatch,
            ],
        ),
        (
            "catch",
            "JS_Win64Catch",
            [
                "movsxd rdx, DWORD PTR [r12+1]",
                "lea rax, [r12+rdx+1]",
                "mov rcx, QWORD PTR [rbp+80]",
                f"sub rax, QWORD PTR [rcx+{bc_code_off}]",
                "mov QWORD PTR [r13], rax",
                "mov QWORD PTR [r13+8], 5",
                "add r13, 16",
                "add r12, 5",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
        (
            "nip_catch",
            "JS_Win64NipCatch",
            [
                "cmp DWORD PTR [r13-24], 5",
                "jne interp_slow",
                "movdqu xmm0, XMMWORD PTR [r13-16]",
                "movdqu XMMWORD PTR [r13-32], xmm0",
                "sub r13, 16",
                *dispatch,
            ],
        ),
        (
            "gosub",
            "JS_Win64Gosub",
            [
                "mov rcx, QWORD PTR [rbp+80]",
                f"mov r8, QWORD PTR [rcx+{bc_code_off}]",
                "lea rax, [r12+5]",
                "sub rax, r8",
                "mov QWORD PTR [r13], rax",
                "mov QWORD PTR [r13+8], 0",
                "add r13, 16",
                "movsxd rdx, DWORD PTR [r12+1]",
                "lea r12, [r12+rdx+1]",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
        (
            "ret",
            "JS_Win64Ret",
            [
                "cmp DWORD PTR [r13-8], 0",
                "jne interp_slow",
                "mov eax, DWORD PTR [r13-16]",
                "mov rcx, QWORD PTR [rbp+80]",
                f"cmp eax, DWORD PTR [rcx+{bc_len_off}]",
                "jae interp_slow",
                "sub r13, 16",
                f"add rax, QWORD PTR [rcx+{bc_code_off}]",
                "mov r12, rax",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
    ]

    def put_var_hash(obj_off):
        if prefix_rc:
            return [
                f"mov r8, QWORD PTR [rsi+{obj_off}]",
                f"mov r10, QWORD PTR [r8+{obj_shape_off}]",
                "mov eax, r9d",
                "mov rcx, 7046029254386353131",
                "imul rax, rcx",
                "shr rax, 32",
                f"mov ecx, DWORD PTR [r10+{mask_off}]",
                f"lea r11, [r10+rcx*4+{layout['offsets']['JSShape.hash_table'] + 4}]",
                "inc ecx",
                "imul rax, rcx",
                "shr rax, 32",
                "neg rax",
                "mov ecx, DWORD PTR [r11+rax*4-4]",
            ]
        return [
            f"mov r8, QWORD PTR [rsi+{obj_off}]",
            f"mov r10, QWORD PTR [r8+{obj_shape_off}]",
            f"mov ecx, DWORD PTR [r10+{mask_off}]",
            "mov edx, r9d",
            "and edx, ecx",
            "neg rdx",
            "mov ecx, DWORD PTR [r10+rdx*4-4]",
            f"lea r11, [r10+{layout['offsets']['JSShape.prop']}]",
        ]

    def fast_c_op(c_target, tag, allow_decline=False):
        decline_lines = ["cmp eax, 3", "je interp_slow"] if allow_decline else []
        return [
            "mov QWORD PTR [rbx], rbp",
            "mov QWORD PTR [rbx+16], r12",
            "mov QWORD PTR [rbx+24], r13",
            "mov r10, QWORD PTR [rbx+56]",
            f"mov QWORD PTR [r10+{rt_csf_off}], rbp",
            "mov rcx, rbx",
            f"call {c_target}",
            "cmp eax, 2",
            f"je win64_{tag}_done",
            *decline_lines,
            "test eax, eax",
            "jz interp_reload",
            "mov rbp, QWORD PTR [rbx]",
            "mov r12, QWORD PTR [rbx+16]",
            "mov r13, QWORD PTR [rbx+24]",
            "jmp interp_exit",
            f"win64_{tag}_done:",
            "mov r12, QWORD PTR [rbx+16]",
            "mov r13, QWORD PTR [rbx+24]",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]

    ic_realm_off = layout["offsets"].get("JSPropertyIC.binding_realm")
    ic_map_off = layout["offsets"].get("JSPropertyIC.map")
    rt_pic_mode_off = layout["offsets"].get("JSRuntime.property_ic_mode")
    put_var_ic_prefix = (
        [
            "mov r11, QWORD PTR [rbp+80]",
            f"mov r10, QWORD PTR [r11+{bc_pic_off}]",
            "cmp r10, 4095",
            "jbe win64_put_var_ic_unready",
            f"cmp QWORD PTR [r10+{ic_realm_off}], rsi",
            "jne win64_put_var_hash",
            "mov rcx, r12",
            f"sub rcx, QWORD PTR [r11+{bc_code_off}]",
            "shr rcx, 2",
            f"mov r10, QWORD PTR [r10+rcx*8+{ic_map_off}]",
            "test r10b, 1",
            "jz win64_put_var_hash",
            "mov ecx, r10d",
            "and r10, -4",
            "test ecx, 2",
            "jnz win64_put_var_cell_check_rc",
            "cmp DWORD PTR [r10+8], 4",
            "je interp_slow",
            "win64_put_var_cell_check_rc:",
            "mov edx, DWORD PTR [r10+8]",
            "test edx, edx",
            "js win64_put_var_drop_old",
            "jmp win64_put_var_store",
            "win64_put_var_ic_unready:",
            "cmp r10, 1",
            "je win64_put_var_hash",
            "mov r10, QWORD PTR [rbx+56]",
            f"cmp DWORD PTR [r10+{rt_pic_mode_off}], 1",
            "jne win64_put_var_hash",
            "mov QWORD PTR [rbx], rbp",
            "mov QWORD PTR [rbx+16], r12",
            "mov QWORD PTR [rbx+24], r13",
            "mov r10, QWORD PTR [rbx+56]",
            f"mov QWORD PTR [r10+{rt_csf_off}], rbp",
            "mov rcx, rbx",
            "call JS_FastPutVarInitCell",
            "mov r11, QWORD PTR [rbp+80]",
            f"mov r10, QWORD PTR [r11+{bc_pic_off}]",
            "cmp r10, 4095",
            "jbe win64_put_var_hash",
            f"cmp QWORD PTR [r10+{ic_realm_off}], rsi",
            "jne win64_put_var_hash",
            "mov rcx, r12",
            f"sub rcx, QWORD PTR [r11+{bc_code_off}]",
            "shr rcx, 2",
            f"mov r10, QWORD PTR [r10+rcx*8+{ic_map_off}]",
            "test r10b, 1",
            "jz win64_put_var_hash",
            "mov ecx, r10d",
            "and r10, -4",
            "test ecx, 2",
            "jnz win64_put_var_cell_check_rc",
            "cmp DWORD PTR [r10+8], 4",
            "je interp_slow",
            "jmp win64_put_var_cell_check_rc",
            "win64_put_var_hash:",
        ]
        if bc_pic_off is not None
        and ic_realm_off is not None
        and ic_map_off is not None
        and rt_pic_mode_off is not None
        else []
    )
    put_var_drop_rc1 = (
        [
            "jl interp_slow",
            "mov rcx, QWORD PTR [rbx+56]",
            f"cmp BYTE PTR [rcx+{drc_off}], 1",
            "jne win64_put_var_drop_slot_free",
            "mov r9d, edx",
            "sub r9d, -7",
            "cmp r9d, 1",
            "ja win64_put_var_drop_slot_free",
            "mov rax, QWORD PTR [r13-16]",
            "mov rdx, QWORD PTR [r13-8]",
            "mov QWORD PTR [r10], rax",
            "mov QWORD PTR [r10+8], rdx",
            "sub r13, 16",
            "add r12, 5",
            "mov rdx, r8",
            "mov r8d, r9d",
            "call js_hybrid_drop_string1",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
            "win64_put_var_drop_slot_free:",
            "movdqu xmm0, XMMWORD PTR [r10]",
            "mov rax, QWORD PTR [r13-16]",
            "mov rdx, QWORD PTR [r13-8]",
            "mov QWORD PTR [r10], rax",
            "mov QWORD PTR [r10+8], rdx",
            "sub r13, 16",
            "add r12, 5",
            "movdqa XMMWORD PTR [rsp+32], xmm0",
            "lea r8, [rsp+32]",
            "mov QWORD PTR [rbx], rbp",
            "mov QWORD PTR [rbx+16], r12",
            "mov QWORD PTR [rbx+24], r13",
            "mov rcx, rbx",
            "mov rdx, rsi",
            "jmp JS_FrameSlotFreeBorrowed",
        ]
        if drc_off is not None
        else [
            "jl interp_slow",
            "movdqu xmm0, XMMWORD PTR [r10]",
            "mov rax, QWORD PTR [r13-16]",
            "mov rdx, QWORD PTR [r13-8]",
            "mov QWORD PTR [r10], rax",
            "mov QWORD PTR [r10+8], rdx",
            "sub r13, 16",
            "add r12, 5",
            "movdqa XMMWORD PTR [rsp+32], xmm0",
            "lea r8, [rsp+32]",
            "mov QWORD PTR [rbx], rbp",
            "mov QWORD PTR [rbx+16], r12",
            "mov QWORD PTR [rbx+24], r13",
            "mov rcx, rbx",
            "mov rdx, rsi",
            "jmp JS_FrameSlotFreeBorrowed",
        ]
    )
    extra_ops += [
        (
            "put_var",
            "JS_Win64PutVar",
            [
                *put_var_ic_prefix,
                "mov r9d, DWORD PTR [r12+1]",
                *put_var_hash(gvar_off),
                "win64_put_var_lex_probe:",
                "test ecx, ecx",
                "jz win64_put_var_global",
                "lea rax, [r11+rcx*8-8]",
                "cmp DWORD PTR [rax+4], r9d",
                "je win64_put_var_lex_found",
                "mov ecx, DWORD PTR [rax]",
                "and ecx, 67108863",
                "jmp win64_put_var_lex_probe",
                "win64_put_var_lex_found:",
                "mov edx, DWORD PTR [rax]",
                "shr edx, 26",
                f"and edx, {flags_mask}",
                f"cmp edx, {flags_writable}",
                "jne interp_slow",
                "dec ecx",
                "shl rcx, 4",
                f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                "add r10, rcx",
                "mov edx, DWORD PTR [r10+8]",
                "cmp edx, 4",
                "je interp_slow",
                "test edx, edx",
                "js win64_put_var_drop_old",
                "jmp win64_put_var_store",
                "win64_put_var_global:",
                *put_var_hash(gobj_off),
                "win64_put_var_obj_probe:",
                "test ecx, ecx",
                "jz interp_slow",
                "lea rax, [r11+rcx*8-8]",
                "cmp DWORD PTR [rax+4], r9d",
                "je win64_put_var_obj_found",
                "mov ecx, DWORD PTR [rax]",
                "and ecx, 67108863",
                "jmp win64_put_var_obj_probe",
                "win64_put_var_obj_found:",
                "mov edx, DWORD PTR [rax]",
                "shr edx, 26",
                f"and edx, {flags_mask}",
                f"cmp edx, {flags_writable}",
                "jne interp_slow",
                "dec ecx",
                "shl rcx, 4",
                f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                "add r10, rcx",
                "mov edx, DWORD PTR [r10+8]",
                "test edx, edx",
                "jns win64_put_var_store",
                "win64_put_var_drop_old:",
                "mov r8, QWORD PTR [r10]",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle win64_put_var_drop_rc1",
                f"dec DWORD PTR [r8{rc_disp}]",
                "win64_put_var_store:",
                "mov rax, QWORD PTR [r13-16]",
                "mov rdx, QWORD PTR [r13-8]",
                "mov QWORD PTR [r10], rax",
                "mov QWORD PTR [r10+8], rdx",
                "sub r13, 16",
                "add r12, 5",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
                "win64_put_var_drop_rc1:",
                *put_var_drop_rc1,
            ],
        ),
        ("for_in_next", "JS_Win64ForInNextEntry", fast_c_op("JS_FastForInNext", "forin", True)),
        (
            "for_of_start",
            "JS_Win64ForOfStartEntry",
            fast_c_op("JS_FastForOfStart", "forofstart", True),
        ),
        ("for_of_next", "JS_Win64ForOfNextEntry", fast_c_op("JS_Win64ForOfNext", "forof")),
        (
            "iterator_close",
            "JS_Win64IteratorClose",
            [
                "cmp DWORD PTR [r13-40], 3",
                "jne interp_slow",
                "cmp DWORD PTR [r13-8], 0",
                "jl interp_slow",
                "cmp DWORD PTR [r13-24], 0",
                "jge win64_ic_pop",
                "mov rax, QWORD PTR [r13-32]",
                f"cmp DWORD PTR [rax{rc_disp}], 1",
                "jle interp_slow",
                f"dec DWORD PTR [rax{rc_disp}]",
                "win64_ic_pop:",
                "sub r13, 48",
                *dispatch,
            ],
        ),
        (
            "define_array_el",
            "JS_Win64DefineArrayEl",
            [
                "cmp DWORD PTR [r13-24], 0",
                "jne win64_def_array_el_str",
                "cmp DWORD PTR [r13-40], -1",
                "jne interp_slow",
                "mov r8, QWORD PTR [r13-48]",
                f"cmp WORD PTR [r8+{obj_class_off}], 2",
                "jne interp_slow",
                f"test BYTE PTR [r8+{obj_fast_byte}], {obj_fast_mask}",
                "jz interp_slow",
                f"test BYTE PTR [r8+{obj_ext_byte}], {obj_ext_mask}",
                "jz interp_slow",
                "mov ecx, DWORD PTR [r13-32]",
                "test ecx, ecx",
                "js interp_slow",
                f"cmp ecx, DWORD PTR [r8+{arr_count_off}]",
                "jne interp_slow",
                f"cmp ecx, DWORD PTR [r8+{arr_size_off}]",
                "jae interp_slow",
                "cmp ecx, 2147483647",
                "jae interp_slow",
                f"mov r10, QWORD PTR [r8+{obj_shape_off}]",
                *(
                    [
                        f"mov eax, DWORD PTR [r10+{mask_off}]",
                        f"lea r11, [r10+rax*4+{shape_hash_off + 4}]",
                    ]
                    if prefix_rc
                    else [f"lea r11, [r10+{layout['offsets']['JSShape.prop']}]"]
                ),
                f"cmp DWORD PTR [r11+4], {js_atom_length}",
                "jne interp_slow",
                "mov eax, DWORD PTR [r11]",
                "shr eax, 26",
                f"and eax, {flags_mask}",
                f"cmp eax, {flags_len_writable}",
                "jne interp_slow",
                f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                "cmp DWORD PTR [r10+8], 0",
                "jne interp_slow",
                "cmp DWORD PTR [r10], ecx",
                "jne interp_slow",
                f"mov r11, QWORD PTR [r8+{arr_values_off}]",
                "mov rax, rcx",
                "shl rax, 4",
                "mov r9, QWORD PTR [r13-16]",
                "mov rdx, QWORD PTR [r13-8]",
                "mov QWORD PTR [r11+rax], r9",
                "mov QWORD PTR [r11+rax+8], rdx",
                "inc ecx",
                f"mov DWORD PTR [r8+{arr_count_off}], ecx",
                "mov QWORD PTR [r10], rcx",
                "sub r13, 16",
                *dispatch,
                "win64_def_array_el_str:",
                "cmp DWORD PTR [r13-24], -7",
                "jne interp_slow",
                "cmp DWORD PTR [r13-40], -1",
                "jne interp_slow",
                "mov r8, QWORD PTR [r13-48]",
                f"cmp WORD PTR [r8+{obj_class_off}], 1",
                "jne interp_slow",
                *fast_c_op("JS_FastDefineArrayElStrObj", "daeskobj", True),
            ],
        ),
        ("delete", "JS_Win64DeleteEntry", fast_c_op("JS_FastDelete", "del", True)),
        (
            "special_object",
            "JS_Win64SpecialObject",
            [
                "cmp BYTE PTR [r12+1], 7",
                "jne interp_slow",
                *fast_c_op("JS_FastNullProto", "nullproto", True),
            ],
        ),
        (
            "array_from",
            "JS_Win64ArrayFromEntry",
            fast_c_op("JS_FastArrayFromDirect", "arrfrom", True),
        ),
        ("object", "JS_Win64ObjectEntry", fast_c_op("JS_Win64Object", "obj")),
        ("define_field", "JS_Win64DefineFieldEntry", fast_c_op("JS_Win64DefineField", "deffield")),
        ("instanceof", "JS_Win64InstanceOfEntry", fast_c_op("JS_Win64InstanceOf", "instof", True)),
        (
            "close_loc",
            "JS_Win64CloseLoc",
            [
                f"mov rax, QWORD PTR [rbp+{layout['offsets']['JSStackFrame.var_refs']}]",
                "test rax, rax",
                "jz win64_close_loc_ok",
                f"movzx ecx, WORD PTR [rbp+{layout['offsets']['JSStackFrame.var_ref_count']}]",
                "test ecx, ecx",
                "jz win64_close_loc_ok",
                "cmp ecx, 4",
                "ja interp_slow",
                "win64_close_loc_scan:",
                "cmp QWORD PTR [rax], 0",
                "jne interp_slow",
                "add rax, 8",
                "dec ecx",
                "jnz win64_close_loc_scan",
                "win64_close_loc_ok:",
                "add r12, 3",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
    ]

    def shape_probe_asm(prefix, miss_lbl):
        return [
            f"mov r10, QWORD PTR [r8+{obj_shape_off}]",
            "mov ecx, DWORD PTR [r10+24]",
            "lea r11, [r10+rcx*4+60]",
            "inc ecx",
            "mov edx, r9d",
            "mov rax, 7046029254386353131",
            "imul rdx, rax",
            "shr rdx, 32",
            "imul rdx, rcx",
            "shr rdx, 32",
            "neg rdx",
            "mov ecx, DWORD PTR [r11+rdx*4-4]",
            prefix + "_probe:",
            "test ecx, ecx",
            "jz " + miss_lbl,
            "lea rax, [r11+rcx*8-8]",
            "cmp DWORD PTR [rax+4], r9d",
            "je " + prefix + "_found",
            "mov ecx, DWORD PTR [rax]",
            "and ecx, 67108863",
            "jmp " + prefix + "_probe",
            prefix + "_found:",
        ]

    get_priv_body = (
        [
            "cmp DWORD PTR [r13-24], -1",
            "jne win64_get_priv_c",
            "cmp DWORD PTR [r13-8], -8",
            "jne win64_get_priv_c",
            "mov r8, QWORD PTR [r13-32]",
            f"cmp DWORD PTR [r8{rc_disp}], 1",
            "jle win64_get_priv_c",
            "mov r10, QWORD PTR [r13-16]",
            f"cmp DWORD PTR [r10{rc_disp}], 1",
            "jle win64_get_priv_c",
            "mov eax, DWORD PTR [r10+4]",
            "shr eax, 30",
            "cmp eax, 3",
            "jne win64_get_priv_c",
            f"mov r9d, DWORD PTR [r10+{str_hash_next_off}]",
            *shape_probe_asm("win64_get_priv", "win64_get_priv_c"),
            "test DWORD PTR [rax], 3221225472",
            "jnz win64_get_priv_c",
            "dec ecx",
            "shl rcx, 4",
            f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
            "mov rax, QWORD PTR [r10+rcx]",
            "mov rdx, QWORD PTR [r10+rcx+8]",
            "test edx, edx",
            "jns win64_get_priv_noref",
            f"inc DWORD PTR [rax{rc_disp}]",
            "win64_get_priv_noref:",
            f"dec DWORD PTR [r8{rc_disp}]",
            "mov r10, QWORD PTR [r13-16]",
            f"dec DWORD PTR [r10{rc_disp}]",
            "mov QWORD PTR [r13-32], rax",
            "mov QWORD PTR [r13-24], rdx",
            "sub r13, 16",
            *dispatch,
            "win64_get_priv_c:",
            *fast_c_op("JS_Win64GetPrivateField", "getpriv"),
        ]
        if has_shape_prefix
        else fast_c_op("JS_Win64GetPrivateField", "getpriv")
    )

    put_priv_body = (
        [
            "cmp DWORD PTR [r13-40], -1",
            "jne win64_put_priv_c",
            "cmp DWORD PTR [r13-8], -8",
            "jne win64_put_priv_c",
            "mov r8, QWORD PTR [r13-48]",
            f"cmp DWORD PTR [r8{rc_disp}], 1",
            "jle win64_put_priv_c",
            "mov r10, QWORD PTR [r13-16]",
            f"cmp DWORD PTR [r10{rc_disp}], 1",
            "jle win64_put_priv_c",
            "mov eax, DWORD PTR [r10+4]",
            "shr eax, 30",
            "cmp eax, 3",
            "jne win64_put_priv_c",
            f"mov r9d, DWORD PTR [r10+{str_hash_next_off}]",
            *shape_probe_asm("win64_put_priv", "win64_put_priv_c"),
            "test DWORD PTR [rax], 3221225472",
            "jnz win64_put_priv_c",
            "dec ecx",
            "shl rcx, 4",
            f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
            "add r10, rcx",
            "cmp DWORD PTR [r10+8], 0",
            "jns win64_put_priv_store",
            "mov rax, QWORD PTR [r10]",
            "cmp rax, r8",
            "je win64_put_priv_c",
            f"cmp DWORD PTR [rax{rc_disp}], 1",
            "jle win64_put_priv_c",
            f"dec DWORD PTR [rax{rc_disp}]",
            "win64_put_priv_store:",
            "mov rax, QWORD PTR [r13-32]",
            "mov rdx, QWORD PTR [r13-24]",
            "mov QWORD PTR [r10], rax",
            "mov QWORD PTR [r10+8], rdx",
            f"dec DWORD PTR [r8{rc_disp}]",
            "mov r10, QWORD PTR [r13-16]",
            f"dec DWORD PTR [r10{rc_disp}]",
            "sub r13, 48",
            *dispatch,
            "win64_put_priv_c:",
            *fast_c_op("JS_Win64PutPrivateField", "putpriv"),
        ]
        if has_shape_prefix
        else fast_c_op("JS_Win64PutPrivateField", "putpriv")
    )

    chk_brand_body = (
        [
            "cmp DWORD PTR [r13-24], -1",
            "jne win64_chk_brand_c",
            "cmp DWORD PTR [r13-8], -1",
            "jne win64_chk_brand_c",
            "mov r8, QWORD PTR [r13-16]",
            f"cmp WORD PTR [r8+{obj_class_off}], {cls_bc_func}",
            "jne win64_chk_brand_c",
            f"mov r8, QWORD PTR [r8+{func_home_off}]",
            "test r8, r8",
            "jz win64_chk_brand_c",
            f"mov r9d, {js_atom_private_brand}",
            *shape_probe_asm("win64_chk_brand_home", "win64_chk_brand_c"),
            "test DWORD PTR [rax], 3221225472",
            "jnz win64_chk_brand_c",
            "dec ecx",
            "shl rcx, 4",
            f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
            "cmp DWORD PTR [r10+rcx+8], -8",
            "jne win64_chk_brand_c",
            "mov r10, QWORD PTR [r10+rcx]",
            "mov eax, DWORD PTR [r10+4]",
            "shr eax, 30",
            "cmp eax, 3",
            "jne win64_chk_brand_c",
            f"mov r9d, DWORD PTR [r10+{str_hash_next_off}]",
            "mov r8, QWORD PTR [r13-32]",
            *shape_probe_asm("win64_chk_brand_obj", "win64_chk_brand_c"),
            *dispatch,
            "win64_chk_brand_c:",
            *fast_c_op("JS_FastCheckBrand", "chkbrand", True),
        ]
        if has_shape_prefix
        else fast_c_op("JS_FastCheckBrand", "chkbrand", True)
    )

    extra_ops += [
        (
            "for_in_start",
            "JS_Win64ForInStartEntry",
            fast_c_op("JS_FastForInStart", "forinstart", True),
        ),
        (
            "copy_data_properties",
            "JS_Win64CopyDataPropertiesEntry",
            fast_c_op("JS_FastCopyDataProperties", "copydataprops", True),
        ),
        ("in", "JS_Win64InEntry", fast_c_op("JS_FastIn", "in", True)),
        ("append", "JS_Win64AppendEntry", fast_c_op("JS_FastAppend", "append", True)),
        ("apply", "JS_Win64ApplyEntry", fast_c_op("JS_FastApply", "apply", True)),
        ("fclosure", "JS_Win64FClosureEntry", fast_c_op("JS_FastFClosure8", "fclosure", True)),
        ("fclosure8", "JS_Win64FClosure8Entry", fast_c_op("JS_FastFClosure8", "fclosure8", True)),
        ("add_brand", "JS_Win64AddBrandEntry", fast_c_op("JS_FastAddBrand", "addbrand", True)),
        ("check_brand", "JS_Win64CheckBrandEntry", chk_brand_body),
        ("get_private_field", "JS_Win64GetPrivateFieldEntry", get_priv_body),
        ("put_private_field", "JS_Win64PutPrivateFieldEntry", put_priv_body),
        (
            "define_private_field",
            "JS_Win64DefinePrivateFieldEntry",
            fast_c_op("JS_Win64DefinePrivateField", "defpriv"),
        ),
    ]

    masm_tbl = masm_lines.index("interp_table LABEL QWORD") + 1
    gas_tbl = gas_lines.index("interp_table:") + 1
    for op_name, fn_name, _ in extra_ops:
        op_idx = opcodes.index(op_name)
        if masm_lines[masm_tbl + op_idx].strip() != "DQ interp_slow":
            raise ValueError(f"Unexpected MASM {op_name} slot: {masm_lines[masm_tbl + op_idx]}")
        masm_lines[masm_tbl + op_idx] = f"DQ {fn_name}"
        if gas_lines[gas_tbl + op_idx].strip() != ".quad interp_slow":
            raise ValueError(f"Unexpected GAS {op_name} slot: {gas_lines[gas_tbl + op_idx]}")
        gas_lines[gas_tbl + op_idx] = f".quad {fn_name}"

    def masm_inst(inst):
        out = re.sub(r"\[rip\+([^\]]+)\]", r"[\1]", inst)
        m = re.match(
            r"^(j\w+)\s+(interp_slow|interp_exit|interp_reload|interp_win64_strict_c|"
            r"interp_primitive_eq_store|interp_primitive_eq_true|interp_property_slow_drop_c|"
            r"interp_host_call_slow|interp_property_slow_get_field2|interp_call_method|"
            r"JS_FrameSlotFreeBorrowed)$",
            out,
        )
        if m:
            return f"{m.group(1)} NEAR PTR {m.group(2)}"
        return out

    def float_loc_stub(op_instr):
        return [
            "cmp DWORD PTR [r8+8], 8",
            "jne interp_slow",
            "movsd xmm0, QWORD PTR [r8]",
            "cvttsd2si eax, xmm0",
            "cvtsi2sd xmm1, eax",
            "ucomisd xmm0, xmm1",
            "jne interp_slow",
            "jp interp_slow",
            op_instr,
            "jo interp_slow",
            "mov QWORD PTR [r8], rax",
            "mov QWORD PTR [r8+8], 0",
            "add r12, 2",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]

    def float_tos_stub(op_instr):
        return [
            "cmp DWORD PTR [r13-8], 8",
            "jne interp_slow",
            "movsd xmm0, QWORD PTR [r13-16]",
            "cvttsd2si eax, xmm0",
            "cvtsi2sd xmm1, eax",
            "ucomisd xmm0, xmm1",
            "jne interp_slow",
            "jp interp_slow",
            op_instr,
            "jo interp_slow",
            "mov QWORD PTR [r13-16], rax",
            "mov QWORD PTR [r13-8], 0",
            "add r12, 1",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]

    def float_post_stub(op_instr):
        return [
            "cmp DWORD PTR [r13-8], 8",
            "jne interp_slow",
            "movsd xmm0, QWORD PTR [r13-16]",
            "cvttsd2si eax, xmm0",
            "cvtsi2sd xmm1, eax",
            "ucomisd xmm0, xmm1",
            "jne interp_slow",
            "jp interp_slow",
            op_instr,
            "jo interp_slow",
            "xor edx, edx",
            "inc r12",
            "mov QWORD PTR [r13], rax",
            "mov QWORD PTR [r13+8], rdx",
            "add r13, 16",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]

    cold_helpers = [
        (
            "JS_Win64HostExceptionResume",
            [
                "test eax, eax",
                "jz interp_reload",
                "jmp interp_exit",
            ],
        ),
        (
            "JS_Win64AddLocalStringCold",
            [
                "mov eax, DWORD PTR [r8+8]",
                "sub eax, -7",
                "cmp eax, 1",
                "ja interp_slow",
                "mov eax, DWORD PTR [r13-8]",
                "sub eax, -7",
                "cmp eax, 1",
                "ja interp_slow",
                "mov QWORD PTR [rbx], rbp",
                "mov QWORD PTR [rbx+16], r12",
                "mov QWORD PTR [rbx+24], r13",
                "mov rcx, rbx",
                "call JS_Win64AddLocalString",
                "cmp eax, 2",
                "je win64_add_local_done",
                "test eax, eax",
                "jz interp_reload",
                "mov rbp, QWORD PTR [rbx]",
                "mov r12, QWORD PTR [rbx+16]",
                "mov r13, QWORD PTR [rbx+24]",
                "jmp interp_exit",
                "win64_add_local_done:",
                "mov r12, QWORD PTR [rbx+16]",
                "mov r13, QWORD PTR [rbx+24]",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
        (
            "JS_Win64StringIndexCold",
            [
                "cmp DWORD PTR [r13-24], -7",
                "jne interp_slow",
                "mov r10, QWORD PTR [r13-32]",
                f"mov eax, DWORD PTR [r10+{str_len_byte}]",
                "and eax, 2147483647",
                "cmp DWORD PTR [r13-16], eax",
                "jae interp_slow",
                *fast_c_op("JS_Win64StringIndexStep", "stridx"),
            ],
        ),
        (
            "JS_Win64GetArrayElStrKey",
            [
                "cmp DWORD PTR [r13-8], -7",
                "jne interp_slow",
                "cmp DWORD PTR [r13-24], -1",
                "jne interp_slow",
                "mov r8, QWORD PTR [r13-32]",
                f"cmp WORD PTR [r8+{obj_class_off}], 2",
                "jne win64_gaesk_check_obj",
                f"test BYTE PTR [r8+{obj_fast_byte}], {obj_fast_mask}",
                "jz interp_slow",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_slow",
                "mov r9, QWORD PTR [r13-16]",
                f"cmp DWORD PTR [r9{rc_disp}], 1",
                "jle interp_slow",
                f"mov eax, DWORD PTR [r9+{str_len_byte}]",
                "test eax, eax",
                "jle interp_slow",
                f"test BYTE PTR [r9+{str_kind_byte}], {str_kind_mask3}",
                "jnz interp_slow",
                "cmp eax, 9",
                "ja interp_slow",
                f"movzx ecx, BYTE PTR [r9+{str_size}]",
                "sub ecx, 48",
                "cmp ecx, 9",
                "ja interp_slow",
                "cmp eax, 1",
                "je win64_gaesk_idx_ok",
                "test ecx, ecx",
                "jz interp_slow",
                "mov r10d, 1",
                "win64_gaesk_loop:",
                f"movzx edx, BYTE PTR [r9+r10+{str_size}]",
                "sub edx, 48",
                "cmp edx, 9",
                "ja interp_slow",
                "lea ecx, [rcx+rcx*4]",
                "lea ecx, [rdx+rcx*2]",
                "inc r10d",
                "cmp r10d, eax",
                "jb win64_gaesk_loop",
                "win64_gaesk_idx_ok:",
                f"cmp ecx, DWORD PTR [r8+{arr_count_off}]",
                "jae interp_slow",
                "shl rcx, 4",
                f"mov r10, QWORD PTR [r8+{arr_values_off}]",
                "mov rax, QWORD PTR [r10+rcx]",
                "mov rdx, QWORD PTR [r10+rcx+8]",
                "test edx, edx",
                "jns win64_gaesk_done",
                f"inc DWORD PTR [rax{rc_disp}]",
                "win64_gaesk_done:",
                f"dec DWORD PTR [r9{rc_disp}]",
                f"dec DWORD PTR [r8{rc_disp}]",
                "mov QWORD PTR [r13-32], rax",
                "mov QWORD PTR [r13-24], rdx",
                "sub r13, 16",
                *dispatch,
                "win64_gaesk_check_obj:",
                f"cmp WORD PTR [r8+{obj_class_off}], 1",
                "jne interp_slow",
                *fast_c_op("JS_Win64GetArrayElStrObj", "gaeskobj", True),
            ],
        ),
        (
            "JS_Win64PutArrayElObjInt",
            [
                f"cmp WORD PTR [r8+{obj_class_off}], 1",
                "jne interp_slow",
                *fast_c_op("JS_FastPutObjectIntEl", "putobjint", True),
            ],
        ),
        (
            "JS_Win64PutArrayElStrKey",
            [
                "cmp DWORD PTR [r13-24], -7",
                "jne interp_slow",
                "cmp DWORD PTR [r13-40], -1",
                "jne interp_slow",
                "mov r8, QWORD PTR [r13-48]",
                f"cmp WORD PTR [r8+{obj_class_off}], 1",
                "jne interp_slow",
                *fast_c_op("JS_FastPutArrayElStrObj", "paeskobj", True),
            ],
        ),
        (
            "JS_Win64PutArrayElRcFree",
            fast_c_op("JS_FastPutArrayElRcFree", "putarrrcfree", True),
        ),
        (
            "JS_Win64GetField2Prim",
            [
                "mov eax, DWORD PTR [r13-8]",
                f"cmp eax, {tag_str}",
                "je win64_gf2p_str",
                f"cmp eax, {tag_rope}",
                "je win64_gf2p_str",
                "test eax, eax",
                "jz win64_gf2p_num",
                f"cmp eax, {tag_f64}",
                "jne interp_property_slow_get_field2",
                "win64_gf2p_num:",
                "mov r9d, DWORD PTR [r12+1]",
                f"mov rax, QWORD PTR [rsi+{ctx_cproto_off}]",
                f"cmp DWORD PTR [rax+{cls_num_off + 8}], -1",
                "jne interp_property_slow_get_field2",
                f"mov r8, QWORD PTR [rax+{cls_num_off}]",
                f"test BYTE PTR [r8+{obj_exotic_byte}], {obj_exotic_mask}",
                "jnz interp_property_slow_get_field2",
                "jmp win64_gf2p_probe_start",
                "win64_gf2p_str:",
                "mov r9d, DWORD PTR [r12+1]",
                "test r9d, r9d",
                "js interp_property_slow_get_field2",
                f"cmp r9d, {js_atom_length}",
                "je interp_property_slow_get_field2",
                f"mov rax, QWORD PTR [rsi+{ctx_cproto_off}]",
                f"cmp DWORD PTR [rax+{cls_str_off + 8}], -1",
                "jne interp_property_slow_get_field2",
                f"mov r8, QWORD PTR [rax+{cls_str_off}]",
                f"cmp WORD PTR [r8+{obj_class_off}], {cls_str}",
                "je win64_gf2p_probe_start",
                f"test BYTE PTR [r8+{obj_exotic_byte}], {obj_exotic_mask}",
                "jnz interp_property_slow_get_field2",
                "win64_gf2p_probe_start:",
                f"mov r10, QWORD PTR [r8+{obj_shape_off}]",
                f"mov ecx, DWORD PTR [r10+{mask_off}]",
                *(
                    [f"lea r11, [r10+rcx*4+{shape_hash_off + 4}]"]
                    if prefix_rc
                    else [f"lea r11, [r10+{layout['offsets']['JSShape.prop']}]"]
                ),
                "inc ecx",
                "mov edx, r9d",
                "mov rax, 7046029254386353131",
                "imul rdx, rax",
                "shr rdx, 32",
                "imul rdx, rcx",
                "shr rdx, 32",
                "neg rdx",
                "mov ecx, DWORD PTR [r11+rdx*4-4]",
                "win64_gf2p_loop:",
                "test ecx, ecx",
                "jz interp_property_slow_get_field2",
                "lea rax, [r11+rcx*8-8]",
                "cmp DWORD PTR [rax+4], r9d",
                "je win64_gf2p_found",
                "mov ecx, DWORD PTR [rax]",
                "and ecx, 67108863",
                "jmp win64_gf2p_loop",
                "win64_gf2p_found:",
                "test DWORD PTR [rax], 3221225472",
                "jnz interp_property_slow_get_field2",
                "dec ecx",
                "shl rcx, 4",
                f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                "add r10, rcx",
                "mov rax, QWORD PTR [r10]",
                "mov rdx, QWORD PTR [r10+8]",
                "test edx, edx",
                "jns win64_gf2p_noref",
                f"inc DWORD PTR [rax{rc_disp}]",
                "win64_gf2p_noref:",
                "add r12, 5",
                "mov QWORD PTR [r13], rax",
                "mov QWORD PTR [r13+8], rdx",
                "add r13, 16",
                "movzx eax, BYTE PTR [r12]",
                f"cmp al, {call_method_op}",
                "je interp_call_method",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
        (
            "JS_Win64HostLeafAsm",
            [
                f"cmp BYTE PTR [rdx+{cproto_off}], 0",
                "jne interp_host_call_slow",
                "cmp DWORD PTR [rsp+52], 0",
                "jne interp_host_call_slow",
                f"mov rax, QWORD PTR [rdx+{cfunc_off}]",
                "cmp rax, QWORD PTR [rip+JS_Win64HostLeafTable]",
                "je win64_leaf_charcodeat",
                "cmp rax, QWORD PTR [rip+JS_Win64HostLeafTable+8]",
                "jne interp_host_call_slow",
                "cmp ecx, 2",
                "jne interp_host_call_slow",
                "mov eax, DWORD PTR [r8+8]",
                "or eax, DWORD PTR [r8+24]",
                "jnz interp_host_call_slow",
                f"cmp DWORD PTR [rsi+{ctx_ic_off}], 1",
                "jle interp_host_call_slow",
                "cmp rsp, QWORD PTR [rbx+72]",
                "jb interp_host_call_slow",
                "mov r10, QWORD PTR [rbx+56]",
                f"test BYTE PTR [r10+{dump_byte}], 128",
                "jnz interp_host_call_slow",
                f"cmp DWORD PTR [rdx{rc_disp}], 1",
                "jle interp_host_call_slow",
                "mov eax, DWORD PTR [r8]",
                "imul eax, DWORD PTR [r8+16]",
                "cmp DWORD PTR [rsp+48], 0",
                "je win64_leaf_imul_nomethod",
                "cmp DWORD PTR [r8-24], 0",
                "jge win64_leaf_imul_m_store",
                "mov r9, QWORD PTR [r8-32]",
                f"cmp DWORD PTR [r9{rc_disp}], 1",
                "jle interp_host_call_slow",
                f"dec DWORD PTR [r9{rc_disp}]",
                "win64_leaf_imul_m_store:",
                f"dec DWORD PTR [rdx{rc_disp}]",
                f"dec DWORD PTR [rsi+{ctx_ic_off}]",
                "mov QWORD PTR [r8-32], rax",
                "mov QWORD PTR [r8-24], 0",
                "lea r13, [r8-16]",
                "mov eax, DWORD PTR [rsp+56]",
                "add r12, rax",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
                "win64_leaf_imul_nomethod:",
                f"dec DWORD PTR [rdx{rc_disp}]",
                f"dec DWORD PTR [rsi+{ctx_ic_off}]",
                "mov QWORD PTR [r8-16], rax",
                "mov QWORD PTR [r8-8], 0",
                "mov r13, r8",
                "mov eax, DWORD PTR [rsp+56]",
                "add r12, rax",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
                "win64_leaf_charcodeat:",
                "cmp DWORD PTR [rsp+48], 1",
                "jne interp_host_call_slow",
                "cmp ecx, 1",
                "jne interp_host_call_slow",
                f"cmp DWORD PTR [r8-24], {tag_str}",
                "jne interp_host_call_slow",
                "cmp DWORD PTR [r8+8], 0",
                "jne interp_host_call_slow",
                f"cmp DWORD PTR [rsi+{ctx_ic_off}], 1",
                "jle interp_host_call_slow",
                "cmp rsp, QWORD PTR [rbx+72]",
                "jb interp_host_call_slow",
                "mov r10, QWORD PTR [rbx+56]",
                f"test BYTE PTR [r10+{dump_byte}], 128",
                "jnz interp_host_call_slow",
                f"cmp DWORD PTR [rdx{rc_disp}], 1",
                "jle interp_host_call_slow",
                "mov r9, QWORD PTR [r8-32]",
                f"cmp DWORD PTR [r9{rc_disp}], 1",
                "jle interp_host_call_slow",
                f"test BYTE PTR [r9+{str_kind_byte}], {str_kind_mask3}",
                "jnz interp_host_call_slow",
                f"mov r10d, DWORD PTR [r9+{str_len_byte}]",
                "test r10d, r10d",
                "js interp_host_call_slow",
                "mov eax, DWORD PTR [r8]",
                "cmp eax, r10d",
                "jae interp_host_call_slow",
                f"movzx eax, BYTE PTR [r9+rax+{str_size}]",
                f"dec DWORD PTR [rdx{rc_disp}]",
                f"dec DWORD PTR [r9{rc_disp}]",
                f"dec DWORD PTR [rsi+{ctx_ic_off}]",
                "mov QWORD PTR [r8-32], rax",
                "mov QWORD PTR [r8-24], 0",
                "lea r13, [r8-16]",
                "mov eax, DWORD PTR [rsp+56]",
                "add r12, rax",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ],
        ),
        ("JS_Win64FloatIncLoc", float_loc_stub("add eax, 1")),
        ("JS_Win64FloatDecLoc", float_loc_stub("sub eax, 1")),
        ("JS_Win64FloatInc", float_tos_stub("add eax, 1")),
        ("JS_Win64FloatDec", float_tos_stub("sub eax, 1")),
        ("JS_Win64FloatPostInc", float_post_stub("add eax, 1")),
        ("JS_Win64FloatPostDec", float_post_stub("sub eax, 1")),
        (
            "JS_Win64StrictEqString",
            [
                "cmp eax, -7",
                "jne win64_seq_check_rhs",
                "cmp edx, -7",
                "jne win64_seq_lhs_str_other",
                "mov r8, QWORD PTR [r13-32]",
                "mov r9, QWORD PTR [r13-16]",
                "cmp r8, r9",
                "jne win64_seq_str_diff_ptr",
                f"cmp DWORD PTR [r8{rc_disp}], 2",
                "jle interp_win64_strict_c",
                f"sub DWORD PTR [r8{rc_disp}], 2",
                "jmp interp_primitive_eq_true",
                "win64_seq_str_diff_ptr:",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_win64_strict_c",
                f"cmp DWORD PTR [r9{rc_disp}], 1",
                "jle interp_win64_strict_c",
                f"mov r10d, DWORD PTR [r8+{str_len_byte}]",
                f"mov r11d, DWORD PTR [r9+{str_len_byte}]",
                "mov eax, r10d",
                "and eax, 2147483647",
                "mov edx, r11d",
                "and edx, 2147483647",
                "cmp eax, edx",
                "jne win64_seq_str_ne",
                "or r10d, r11d",
                "js interp_win64_strict_c",
                f"test BYTE PTR [r8+{str_kind_byte}], {str_kind_mask3}",
                "jnz interp_win64_strict_c",
                f"test BYTE PTR [r9+{str_kind_byte}], {str_kind_mask3}",
                "jnz interp_win64_strict_c",
                "test eax, eax",
                "jz win64_seq_str_eq",
                "cmp eax, 4096",
                "ja interp_win64_strict_c",
                "xor r10d, r10d",
                "cmp eax, 8",
                "jb win64_seq_str_loop",
                "win64_seq_str_qloop:",
                f"mov r11, QWORD PTR [r8+r10+{str_size}]",
                f"cmp QWORD PTR [r9+r10+{str_size}], r11",
                "jne win64_seq_str_ne",
                "add r10d, 8",
                "lea edx, [r10+8]",
                "cmp edx, eax",
                "jbe win64_seq_str_qloop",
                "mov r10d, eax",
                "sub r10d, 8",
                f"mov r11, QWORD PTR [r8+r10+{str_size}]",
                f"cmp QWORD PTR [r9+r10+{str_size}], r11",
                "jne win64_seq_str_ne",
                "jmp win64_seq_str_eq",
                "win64_seq_str_loop:",
                f"movzx r11d, BYTE PTR [r8+r10+{str_size}]",
                f"cmp BYTE PTR [r9+r10+{str_size}], r11b",
                "jne win64_seq_str_ne",
                "inc r10d",
                "cmp r10d, eax",
                "jb win64_seq_str_loop",
                "win64_seq_str_eq:",
                f"dec DWORD PTR [r8{rc_disp}]",
                f"dec DWORD PTR [r9{rc_disp}]",
                "jmp interp_primitive_eq_true",
                "win64_seq_str_ne:",
                f"dec DWORD PTR [r8{rc_disp}]",
                f"dec DWORD PTR [r9{rc_disp}]",
                "xor eax, eax",
                "jmp interp_primitive_eq_store",
                "win64_seq_lhs_str_other:",
                "test edx, edx",
                "js win64_seq_diff_ref",
                "mov r8, QWORD PTR [r13-32]",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_win64_strict_c",
                f"dec DWORD PTR [r8{rc_disp}]",
                "xor eax, eax",
                "jmp interp_primitive_eq_store",
                "win64_seq_check_rhs:",
                "cmp eax, -8",
                "jne win64_seq_check_rhs_str",
                "cmp edx, -8",
                "jne win64_seq_diff_ref",
                "mov r8, QWORD PTR [r13-32]",
                "mov r9, QWORD PTR [r13-16]",
                "cmp r8, r9",
                "jne win64_seq_sym_diff",
                f"cmp DWORD PTR [r8{rc_disp}], 2",
                "jle interp_win64_strict_c",
                f"sub DWORD PTR [r8{rc_disp}], 2",
                "jmp interp_primitive_eq_true",
                "win64_seq_sym_diff:",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_win64_strict_c",
                f"cmp DWORD PTR [r9{rc_disp}], 1",
                "jle interp_win64_strict_c",
                f"dec DWORD PTR [r8{rc_disp}]",
                f"dec DWORD PTR [r9{rc_disp}]",
                "xor eax, eax",
                "jmp interp_primitive_eq_store",
                "win64_seq_check_rhs_str:",
                "cmp edx, -7",
                "jne win64_seq_diff_ref",
                "test eax, eax",
                "js win64_seq_diff_ref",
                "mov r9, QWORD PTR [r13-16]",
                f"cmp DWORD PTR [r9{rc_disp}], 1",
                "jle interp_win64_strict_c",
                f"dec DWORD PTR [r9{rc_disp}]",
                "xor eax, eax",
                "jmp interp_primitive_eq_store",
                "win64_seq_diff_ref:",
                "cmp eax, edx",
                "je interp_win64_strict_c",
                "test eax, eax",
                "jns win64_seq_diff_chk_r",
                "cmp eax, -1",
                "je win64_seq_diff_l_rc",
                "cmp eax, -7",
                "je win64_seq_diff_l_rc",
                "cmp eax, -8",
                "jne interp_win64_strict_c",
                "win64_seq_diff_l_rc:",
                "mov r8, QWORD PTR [r13-32]",
                f"cmp DWORD PTR [r8{rc_disp}], 1",
                "jle interp_win64_strict_c",
                "win64_seq_diff_chk_r:",
                "test edx, edx",
                "jns win64_seq_diff_commit",
                "cmp edx, -1",
                "je win64_seq_diff_r_rc",
                "cmp edx, -7",
                "je win64_seq_diff_r_rc",
                "cmp edx, -8",
                "jne interp_win64_strict_c",
                "win64_seq_diff_r_rc:",
                "mov r9, QWORD PTR [r13-16]",
                f"cmp DWORD PTR [r9{rc_disp}], 1",
                "jle interp_win64_strict_c",
                "win64_seq_diff_commit:",
                "test eax, eax",
                "jns win64_seq_diff_rel_r",
                f"dec DWORD PTR [r8{rc_disp}]",
                "win64_seq_diff_rel_r:",
                "test edx, edx",
                "jns win64_seq_diff_false",
                f"dec DWORD PTR [r9{rc_disp}]",
                "win64_seq_diff_false:",
                "xor eax, eax",
                "jmp interp_primitive_eq_store",
            ],
        ),
        *(
            [
                (
                    "JS_Win64GetLengthObjCache",
                    [
                        f"test BYTE PTR [r8+{obj_exotic_byte}], {obj_exotic_mask}",
                        "jnz interp_slow",
                        "mov r9, QWORD PTR [rbx+56]",
                        f"mov r11, QWORD PTR [r9+{rt_pic_mode_off + 80}]",
                        "test r11, r11",
                        "jz interp_slow",
                        f"cmp DWORD PTR [r9+{rt_pic_mode_off}], 1",
                        "jne interp_slow",
                        f"test DWORD PTR [r9+{dump_byte}], 16777215",
                        "jnz interp_slow",
                        f"mov r10, QWORD PTR [r8+{obj_shape_off}]",
                        "mov rcx, r10",
                        "shr rcx, 6",
                        "and ecx, 63",
                        "shl rcx, 5",
                        "add r11, rcx",
                        "cmp QWORD PTR [r11], r10",
                        "jne interp_slow",
                        f"mov rcx, QWORD PTR [r9+{rt_pic_mode_off + 32}]",
                        "test rcx, rcx",
                        "jz interp_slow",
                        "cmp QWORD PTR [r11+8], rcx",
                        "jne interp_slow",
                        "cmp QWORD PTR [r11+16], rsi",
                        "jne interp_slow",
                        f"cmp DWORD PTR [rsi+{ctx_ic_off}], 2",
                        "jle interp_slow",
                        "mov eax, DWORD PTR [r11+28]",
                        "cmp eax, 3",
                        "je win64_len_const",
                        "cmp eax, 2",
                        "jne interp_slow",
                        "movsxd rdx, DWORD PTR [r11+24]",
                        f"mov r9, QWORD PTR [r8+{obj_prop_off}]",
                        "mov rax, QWORD PTR [r9+rdx]",
                        "mov rdx, QWORD PTR [r9+rdx+8]",
                        "test edx, edx",
                        "jz win64_len_commit",
                        f"cmp edx, {tag_f64}",
                        "jne interp_slow",
                        "win64_len_commit:",
                        f"dec DWORD PTR [rsi+{ctx_ic_off}]",
                        f"dec DWORD PTR [r8{rc_disp}]",
                        "mov QWORD PTR [r13-16], rax",
                        "mov QWORD PTR [r13-8], rdx",
                        *dispatch,
                        "win64_len_const:",
                        "mov eax, DWORD PTR [r11+24]",
                        "xor edx, edx",
                        "jmp win64_len_commit",
                    ],
                )
            ]
            if rt_pic_mode_off is not None
            else []
        ),
        *(
            [
                (
                    "JS_Win64SlowDropRc1",
                    [
                        "jl interp_property_slow_drop_c",
                        "mov rcx, QWORD PTR [rbx+56]",
                        f"cmp BYTE PTR [rcx+{drc_off}], 1",
                        "jne interp_property_slow_drop_c",
                        "mov r8d, DWORD PTR [r13-8]",
                        "sub r8d, -7",
                        "cmp r8d, 1",
                        "ja interp_property_slow_drop_c",
                        "mov rdx, rax",
                        "call js_hybrid_drop_string1",
                        "sub r13, 16",
                        "add r12, 1",
                        "movzx eax, BYTE PTR [r12]",
                        "jmp QWORD PTR [rdi+rax*8]",
                    ],
                )
            ]
            if drc_off is not None
            else []
        ),
    ]

    assert masm_lines[-1].strip() == "END", "Unexpected MASM trailer"
    masm_lines.pop()
    masm_code = [".qjscold SEGMENT ALIGN(16) 'CODE'"]
    masm_pdata = [".pdata$zzqjscold SEGMENT ALIGN(4) READONLY 'DATA'"]
    gas_code = ['.section .qjscold,"xr"']
    gas_pdata = ['.section .pdata$zzqjscold,"dr"', ".p2align 2"]
    for fn_name, body in [(fn, b) for _, fn, b in extra_ops] + cold_helpers:
        masm_code += [
            f"PUBLIC {fn_name}",
            f"PUBLIC {fn_name}_end",
            f"{fn_name} PROC",
            *(masm_inst(inst) for inst in body),
            f"{fn_name}_end LABEL BYTE",
            f"{fn_name} ENDP",
        ]
        masm_pdata.append(
            f"DD IMAGEREL {fn_name}, IMAGEREL {fn_name}_end, IMAGEREL JS_FrameInterpPropertyCold_unwind"
        )
        gas_code += [
            f".globl {fn_name}, {fn_name}_end",
            f".def {fn_name}; .scl 2; .type 32; .endef",
            f"{fn_name}:",
            *body,
            f"{fn_name}_end:",
        ]
        gas_pdata.append(f".rva {fn_name}, {fn_name}_end, JS_FrameInterpPropertyCold_unwind")
    masm_code.append(".qjscold ENDS")
    masm_pdata.append(".pdata$zzqjscold ENDS")
    masm_lines += masm_code + masm_pdata + ["END"]
    gas_lines += gas_code + gas_pdata
    return masm_lines, gas_lines
