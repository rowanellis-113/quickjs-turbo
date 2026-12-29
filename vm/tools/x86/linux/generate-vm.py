import sys as _x86_sys
from pathlib import Path as _X86Path

_x86_sys.path.insert(0, str(_X86Path(__file__).resolve().parents[2]))
from x86.common.paths_x86 import activate_tools as _act_x86

_act_x86()

"""Render the shared VM instruction stream as real ELF/CFI, not COFF.

The development private VM convention retains its existing register protocol.
Public entry and C semantic bridges are compiler-checked SysV boundaries; the
initial private bridge implementation is explicit in the generated manifest.
"""

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import sys
from control_flow import property_note


def apply_hybrid_gc_native(stream, handlers, layout):
    offs = layout["offsets"]
    prefix_rc = layout["reference_count_model"] == "allocator-prefix"
    rc_off = (
        offs["JSMallocBlockHeader.ref_count"] - offs["JSMallocBlockHeader.user_data"]
        if prefix_rc
        else offs.get("JSGCObjectHeader.ref_count")
    )
    if "JSRuntime.drc_ok" not in offs or rc_off is None or (not prefix_rc and rc_off != 0):
        return [], []
    if (
        layout["constants"].get("JS_TAG_STRING") != -7
        or layout["constants"].get("JS_TAG_STRING_ROPE") != -6
    ):
        raise ValueError("Unexpected string tag encoding for fast drop")
    ids = {name: i for i, name in enumerate(stream["opcodes"])}
    code = stream["code"]
    fast_arr_byte, fast_arr_mask = layout["bits"]["JSObject.fast_array"][0]
    cls_array = layout["constants"]["JS_CLASS_ARRAY"]

    # Pillar 4a: Keep interp_drop in hot .text; splice ref_count > 1 inline fast-dec
    # and ref_count == 1 string/rope non-reloading leaf release into interp_property_slow_drop.
    if handlers.get("drop") != "interp_drop":
        raise ValueError("Unexpected drop handler: " + repr(handlers.get("drop")))
    cold_code = stream["cold_code"]
    slow_drop_idx = cold_code.index("interp_property_slow_drop:")
    cold_code[slow_drop_idx + 1 : slow_drop_idx + 1] = [
        "mov rax, QWORD PTR [r13-16]",
        "mov r10, QWORD PTR [rbx+56]",
        f"cmp BYTE PTR [r10+{offs['JSRuntime.drc_ok']}], 1",
        "jne interp_property_slow_drop_c",
        f"cmp DWORD PTR [rax{rc_off:+d}], 1",
        "je interp_property_slow_drop_rc1",
        "jl interp_property_slow_drop_c",
        f"dec DWORD PTR [rax{rc_off:+d}]",
        "sub r13, 16",
        "add r12, 1",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "interp_property_slow_drop_rc1:",
        "mov edx, DWORD PTR [r13-8]",
        "sub edx, -7",
        "cmp edx, 1",
        "ja interp_property_slow_drop_c",
        "call JS_LinuxHybridDropString1",
        "sub r13, 16",
        "add r12, 1",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "interp_property_slow_drop_c:",
    ]

    # Pillar 4b: Borrowed Dense-Array DRC on interp_get_loc0_loc1 with 0-mod-64 dead-shadow NOP alignment
    loc01_idx = code.index("interp_get_loc0_loc1:")
    code[loc01_idx + 1 : loc01_idx + 1] = [
        f"cmp BYTE PTR [r12+1], {ids['get_array_el']}",
        "je JS_LinuxBorrowedLoc01ArrayGet",
        "interp_get_loc0_loc1_fallback:",
    ]
    loc01_end = code.index("jmp QWORD PTR [rdi+rax*8]", loc01_idx)
    code[loc01_end + 1 : loc01_end + 1] = [".fill 52, 1, 0x90"]
    borrowed_loc01 = [
        "mov r10, QWORD PTR [rbx+56]",
        f"cmp BYTE PTR [r10+{offs['JSRuntime.drc_ok']}], 1",
        "jne interp_get_loc0_loc1_fallback",
        f"cmp WORD PTR [rbp+{offs['JSStackFrame.var_ref_count']}], 0",
        "jne interp_get_loc0_loc1_fallback",
        "cmp DWORD PTR [r14+8], -1",
        "jne interp_get_loc0_loc1_fallback",
        "cmp DWORD PTR [r14+24], 0",
        "jne interp_get_loc0_loc1_fallback",
        "mov r8, QWORD PTR [r14+0]",
        f"cmp WORD PTR [r8+{offs['JSObject.class_id']}], {cls_array}",
        "jne interp_get_loc0_loc1_fallback",
        f"test BYTE PTR [r8+{fast_arr_byte}], {fast_arr_mask}",
        "jz interp_get_loc0_loc1_fallback",
        "mov ecx, DWORD PTR [r14+16]",
        "test ecx, ecx",
        "js interp_get_loc0_loc1_fallback",
        f"cmp ecx, DWORD PTR [r8+{offs['JSObject.u.array.count']}]",
        "jae interp_get_loc0_loc1_fallback",
        f"mov r9, QWORD PTR [r8+{offs['JSObject.u.array.u.values']}]",
        "shl rcx, 4",
        "mov rax, QWORD PTR [r9+rcx]",
        "mov rdx, QWORD PTR [r9+rcx+8]",
        "test edx, edx",
        "jns borrowed_loc01_push",
        f"inc DWORD PTR [rax{rc_off:+d}]",
        "borrowed_loc01_push:",
        "mov QWORD PTR [r13], rax",
        "mov QWORD PTR [r13+8], rdx",
        "add r13, 16",
        "add r12, 2",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
    ]

    drop_str1_leaf = [
        "push rdi",
        ".cfi_adjust_cfa_offset 8",
        ".cfi_offset rdi, -16",
        "push rsi",
        ".cfi_adjust_cfa_offset 8",
        ".cfi_offset rsi, -24",
        "sub rsp, 8",
        ".cfi_adjust_cfa_offset 8",
        "mov rdi, r10",
        "mov rsi, rax",
        "call js_hybrid_drop_string1",
        "add rsp, 8",
        ".cfi_adjust_cfa_offset -8",
        "pop rsi",
        ".cfi_restore rsi",
        ".cfi_adjust_cfa_offset -8",
        "pop rdi",
        ".cfi_restore rdi",
        ".cfi_adjust_cfa_offset -8",
        "ret",
    ]

    return [
        ("JS_LinuxBorrowedLoc01ArrayGet", borrowed_loc01),
    ], [
        ("JS_LinuxHybridDropString1", drop_str1_leaf),
    ]


def apply_regression_fast_paths(stream, handlers, layout, slot_blocks=()):
    """Add shared cold-section fast paths for dup2, put_var, and float-tagged int inc/dec."""
    offs = layout["offsets"]
    consts = layout["constants"]
    prefix_rc = layout["reference_count_model"] == "allocator-prefix"
    rc_off = (
        offs["JSMallocBlockHeader.ref_count"] - offs["JSMallocBlockHeader.user_data"]
        if prefix_rc
        else offs.get("JSGCObjectHeader.ref_count")
    )
    if (
        consts.get("JS_TAG_INT") != 0
        or consts.get("JS_TAG_FLOAT64") != 8
        or consts.get("JS_PROP_WRITABLE") != 2
        or consts.get("JS_PROP_LENGTH") != 8
        or consts.get("JS_PROP_TMASK") != 48
        or rc_off is None
        or (not prefix_rc and rc_off != 0)
        or offs.get("JSShapeProperty.atom") != 4
    ):
        raise ValueError("Unexpected layout constants for native regression fast paths")

    extra_blocks = []
    opt_blocks = []

    # 1. OP_dup2: duplicates top two stack slots (used heavily by compound array/indexed updates).
    if handlers.get("dup2", "interp_slow") == "interp_slow":
        dup2_rows = [
            "mov rax, QWORD PTR [r13-32]",
            "mov rdx, QWORD PTR [r13-24]",
            "test edx, edx",
            "jns linux_dup2_first_ready",
            f"inc DWORD PTR [rax{rc_off:+d}]",
            "linux_dup2_first_ready:",
            "mov QWORD PTR [r13], rax",
            "mov QWORD PTR [r13+8], rdx",
            "mov rax, QWORD PTR [r13-16]",
            "mov rdx, QWORD PTR [r13-8]",
            "test edx, edx",
            "jns linux_dup2_second_ready",
            f"inc DWORD PTR [rax{rc_off:+d}]",
            "linux_dup2_second_ready:",
            "mov QWORD PTR [r13+16], rax",
            "mov QWORD PTR [r13+24], rdx",
            "add r13, 32",
            "inc r12",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]
        extra_blocks.append(("JS_LinuxDup2", dup2_rows))
        handlers["dup2"] = "JS_LinuxDup2"

    # 2. OP_put_var: Global-Cell Write IC + hash-probe fallback + rc > 1 inline dec +
    # rc == 1 string/rope leaf drop + rc == 1 object JS_FrameInterpFree (no interp_slow/reload).
    if handlers.get("put_var", "interp_slow") == "interp_slow":
        gvar_off = offs["JSContext.global_var_obj"]
        gobj_off = offs["JSContext.global_obj"]
        shape_off = offs["JSObject.shape"]
        prop_off = offs["JSObject.prop"]
        mask_off = offs["JSShape.prop_hash_mask"]
        cur_pc_off = offs["JSStackFrame.cur_pc"]
        cur_sp_off = offs["JSStackFrame.cur_sp"]
        bc_code_off_pv = offs["JSFunctionBytecode.byte_code_buf"]
        flags_mask = consts["JS_PROP_TMASK"] | consts["JS_PROP_LENGTH"] | consts["JS_PROP_WRITABLE"]
        flags_writable = consts["JS_PROP_WRITABLE"]
        drc_off_pv = offs.get("JSRuntime.drc_ok")

        def put_var_hash(obj_off):
            if prefix_rc:
                return [
                    f"mov r8, QWORD PTR [rsi+{obj_off}]",
                    f"mov r10, QWORD PTR [r8+{shape_off}]",
                    "mov eax, r9d",
                    "mov rcx, 7046029254386353131",
                    "imul rax, rcx",
                    "shr rax, 32",
                    f"mov ecx, DWORD PTR [r10+{mask_off}]",
                    f"lea r11, [r10+rcx*4+{offs['JSShape.hash_table'] + 4}]",
                    "inc ecx",
                    "imul rax, rcx",
                    "shr rax, 32",
                    "neg rax",
                    "mov ecx, DWORD PTR [r11+rax*4-4]",
                ]
            return [
                f"mov r8, QWORD PTR [rsi+{obj_off}]",
                f"mov r10, QWORD PTR [r8+{shape_off}]",
                f"mov ecx, DWORD PTR [r10+{mask_off}]",
                "mov edx, r9d",
                "and edx, ecx",
                "neg rdx",
                "mov ecx, DWORD PTR [r10+rdx*4-4]",
                f"lea r11, [r10+{offs['JSShape.prop']}]",
            ]

        ic_probe_rows = []
        if layout.get("property_ic") and "JSFunctionBytecode.property_ic" in offs:
            bc_ic = offs["JSFunctionBytecode.property_ic"]
            ic_realm = offs["JSPropertyIC.binding_realm"]
            ic_map = offs["JSPropertyIC.map"]
            ic_probe_rows = [
                "mov r11, QWORD PTR [rbp+80]",
                f"mov r10, QWORD PTR [r11+{bc_ic}]",
                "cmp r10, 4095",
                "jbe linux_put_var_ic_unready",
                f"cmp QWORD PTR [r10+{ic_realm}], rsi",
                "jne linux_put_var_hash_path",
                "mov rcx, r12",
                f"sub rcx, QWORD PTR [r11+{bc_code_off_pv}]",
                "shr rcx, 2",
                f"mov r10, QWORD PTR [r10+rcx*8+{ic_map}]",
                "test r10b, 1",
                "jz linux_put_var_hash_path",
                "mov ecx, r10d",
                "and r10, -4",
                "test ecx, 2",
                "jnz linux_put_var_cell_check_rc",
                "cmp DWORD PTR [r10+8], 4",
                "je interp_slow",
                "linux_put_var_cell_check_rc:",
                "mov edx, DWORD PTR [r10+8]",
                "test edx, edx",
                "js linux_put_var_old_ref",
                "jmp linux_put_var_store",
                "linux_put_var_ic_unready:",
                "cmp r10, 1",
                "je linux_put_var_hash_path",
                "mov r10, QWORD PTR [rbx+56]",
                f"cmp DWORD PTR [r10+{offs['JSRuntime.property_ic_mode']}], 1",
                "jne linux_put_var_hash_path",
                "mov QWORD PTR [rbx], rbp",
                "mov QWORD PTR [rbx+16], r12",
                "mov QWORD PTR [rbx+24], r13",
                "mov rcx, rbx",
                "call JS_FastPutVarInitCell",
                "mov r11, QWORD PTR [rbp+80]",
                f"mov r10, QWORD PTR [r11+{bc_ic}]",
                "cmp r10, 4095",
                "jbe linux_put_var_hash_path",
                f"cmp QWORD PTR [r10+{ic_realm}], rsi",
                "jne linux_put_var_hash_path",
                "mov rcx, r12",
                f"sub rcx, QWORD PTR [r11+{bc_code_off_pv}]",
                "shr rcx, 2",
                f"mov r10, QWORD PTR [r10+rcx*8+{ic_map}]",
                "test r10b, 1",
                "jnz linux_put_var_cell_hit_after_init",
                "jmp linux_put_var_hash_path",
                "linux_put_var_cell_hit_after_init:",
                "mov ecx, r10d",
                "and r10, -4",
                "test ecx, 2",
                "jnz linux_put_var_cell_check_rc",
                "cmp DWORD PTR [r10+8], 4",
                "je interp_slow",
                "jmp linux_put_var_cell_check_rc",
                "linux_put_var_hash_path:",
            ]

        rc1_str_drop_rows = (
            [
                "mov r10, QWORD PTR [rbx+56]",
                f"cmp BYTE PTR [r10+{drc_off_pv}], 1",
                "jne linux_put_var_free_c",
                "sub edx, -7",
                "cmp edx, 1",
                "ja linux_put_var_free_c",
                "call JS_LinuxHybridDropString1",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ]
            if drc_off_pv is not None
            else []
        )

        put_var_rows = [
            *ic_probe_rows,
            "mov r9d, DWORD PTR [r12+1]",
            *put_var_hash(gvar_off),
            "linux_put_var_lex_probe:",
            "test ecx, ecx",
            "jz linux_put_var_global",
            "lea rax, [r11+rcx*8-8]",
            "cmp DWORD PTR [rax+4], r9d",
            "je linux_put_var_lex_found",
            "mov ecx, DWORD PTR [rax]",
            "and ecx, 67108863",
            "jmp linux_put_var_lex_probe",
            "linux_put_var_lex_found:",
            "mov edx, DWORD PTR [rax]",
            "shr edx, 26",
            f"and edx, {flags_mask}",
            f"cmp edx, {flags_writable}",
            "jne interp_slow",
            "dec ecx",
            "shl rcx, 4",
            f"mov r10, QWORD PTR [r8+{prop_off}]",
            "add r10, rcx",
            "mov edx, DWORD PTR [r10+8]",
            "cmp edx, 4",
            "je interp_slow",
            "test edx, edx",
            "js linux_put_var_old_ref",
            "jmp linux_put_var_store",
            "linux_put_var_global:",
            *put_var_hash(gobj_off),
            "linux_put_var_obj_probe:",
            "test ecx, ecx",
            "jz interp_slow",
            "lea rax, [r11+rcx*8-8]",
            "cmp DWORD PTR [rax+4], r9d",
            "je linux_put_var_obj_found",
            "mov ecx, DWORD PTR [rax]",
            "and ecx, 67108863",
            "jmp linux_put_var_obj_probe",
            "linux_put_var_obj_found:",
            "mov edx, DWORD PTR [rax]",
            "shr edx, 26",
            f"and edx, {flags_mask}",
            f"cmp edx, {flags_writable}",
            "jne interp_slow",
            "dec ecx",
            "shl rcx, 4",
            f"mov r10, QWORD PTR [r8+{prop_off}]",
            "add r10, rcx",
            "mov edx, DWORD PTR [r10+8]",
            "test edx, edx",
            "js linux_put_var_old_ref",
            "linux_put_var_store:",
            "mov rax, QWORD PTR [r13-16]",
            "mov rdx, QWORD PTR [r13-8]",
            "mov QWORD PTR [r10], rax",
            "mov QWORD PTR [r10+8], rdx",
            "sub r13, 16",
            "add r12, 5",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
            "linux_put_var_old_ref:",
            "mov rax, QWORD PTR [r10]",
            f"cmp DWORD PTR [rax{rc_off:+d}], 1",
            "je linux_put_var_old_rc1",
            "jl interp_slow",
            f"dec DWORD PTR [rax{rc_off:+d}]",
            "jmp linux_put_var_store",
            "linux_put_var_old_rc1:",
            "mov rcx, QWORD PTR [r13-16]",
            "mov r11, QWORD PTR [r13-8]",
            "movdqu xmm0, XMMWORD PTR [r10]",
            "mov QWORD PTR [r10], rcx",
            "mov QWORD PTR [r10+8], r11",
            "sub r13, 16",
            "add r12, 5",
            *rc1_str_drop_rows,
            "linux_put_var_free_c:",
            "movdqu XMMWORD PTR [rsp+32], xmm0",
            f"mov QWORD PTR [rbp+{cur_pc_off}], r12",
            f"mov QWORD PTR [rbp+{cur_sp_off}], r13",
            "mov rcx, rbx",
            "mov rdx, rsi",
            "lea r8, [rsp+32]",
            "call JS_FrameInterpFree",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]
        opt_blocks.append(("JS_LinuxPutVar", put_var_rows))
        handlers["put_var"] = "JS_LinuxPutVar"

    # 3. Normalize exact int32 FLOAT64 operands to JS_TAG_INT on cold inc/dec branches
    # (zero hot-path overhead; prevents downward loops initialized from float64 ints from trapping in slow path).
    code = stream["code"]

    def patch_cold_jne(label, expected_cmp, target):
        idx = code.index(label)
        if (
            code[idx + expected_cmp[0]] != expected_cmp[1]
            or code[idx + expected_cmp[0] + 1] != "jne interp_slow"
        ):
            raise ValueError("Review inc/dec handler shape for " + label)
        code[idx + expected_cmp[0] + 1] = "jne " + target

    patch_cold_jne("interp_inc_loc:", (4, "cmp DWORD PTR [r8+8], 0"), "JS_LinuxFloatIncLoc")
    patch_cold_jne("interp_dec_loc:", (4, "cmp DWORD PTR [r8+8], 0"), "JS_LinuxFloatDecLoc")
    patch_cold_jne("interp_inc:", (1, "cmp DWORD PTR [r13-8], 0"), "JS_LinuxFloatInc")
    patch_cold_jne("interp_dec:", (1, "cmp DWORD PTR [r13-8], 0"), "JS_LinuxFloatDec")
    patch_cold_jne("interp_post_inc:", (1, "cmp DWORD PTR [r13-8], 0"), "JS_LinuxFloatPostInc")
    patch_cold_jne("interp_post_dec:", (1, "cmp DWORD PTR [r13-8], 0"), "JS_LinuxFloatPostDec")

    def float_loc_stub(op_instr):
        return [
            "cmp DWORD PTR [r8+8], 8",
            "jne linux_float_incdec_slow",
            "movsd xmm0, QWORD PTR [r8]",
            "cvttsd2si eax, xmm0",
            "cvtsi2sd xmm1, eax",
            "ucomisd xmm0, xmm1",
            "jne linux_float_incdec_slow",
            "jp linux_float_incdec_slow",
            op_instr,
            "jo linux_float_incdec_slow",
            "mov QWORD PTR [r8], rax",
            "mov QWORD PTR [r8+8], 0",
            "add r12, 2",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]

    def float_tos_stub(op_instr):
        return [
            "cmp DWORD PTR [r13-8], 8",
            "jne linux_float_incdec_slow",
            "movsd xmm0, QWORD PTR [r13-16]",
            "cvttsd2si eax, xmm0",
            "cvtsi2sd xmm1, eax",
            "ucomisd xmm0, xmm1",
            "jne linux_float_incdec_slow",
            "jp linux_float_incdec_slow",
            op_instr,
            "jo linux_float_incdec_slow",
            "mov QWORD PTR [r13-16], rax",
            "mov QWORD PTR [r13-8], 0",
            "add r12, 1",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]

    def float_post_stub(op_instr, include_slow=False):
        rows = [
            "cmp DWORD PTR [r13-8], 8",
            "jne linux_float_incdec_slow",
            "movsd xmm0, QWORD PTR [r13-16]",
            "cvttsd2si eax, xmm0",
            "cvtsi2sd xmm1, eax",
            "ucomisd xmm0, xmm1",
            "jne linux_float_incdec_slow",
            "jp linux_float_incdec_slow",
            op_instr,
            "jo linux_float_incdec_slow",
            "xor edx, edx",
            "inc r12",
            "mov QWORD PTR [r13], rax",
            "mov QWORD PTR [r13+8], rdx",
            "add r13, 16",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]
        if include_slow:
            rows += [
                "linux_float_incdec_slow:",
                "lea rax, [rip+JS_FramePublishDirtyTable]",
                "cmp rdi, rax",
                "je dirty_interp_slow",
                "jmp interp_slow",
            ]
        return rows

    extra_blocks += [
        ("JS_LinuxFloatIncLoc", float_loc_stub("add eax, 1")),
        ("JS_LinuxFloatDecLoc", float_loc_stub("sub eax, 1")),
        ("JS_LinuxFloatInc", float_tos_stub("add eax, 1")),
        ("JS_LinuxFloatDec", float_tos_stub("sub eax, 1")),
        ("JS_LinuxFloatPostInc", float_post_stub("add eax, 1")),
        ("JS_LinuxFloatPostDec", float_post_stub("sub eax, 1", include_slow=True)),
    ]

    # 4. OP_push_bigint_i32: push 32-bit immediate as JS_TAG_SHORT_BIG_INT (tag 7).
    if handlers.get("push_bigint_i32", "interp_slow") == "interp_slow":
        push_bigint_rows = [
            "mov eax, DWORD PTR [r12+1]",
            "mov QWORD PTR [r13], rax",
            "mov QWORD PTR [r13+8], 7",
            "add r13, 16",
            "add r12, 5",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]
        extra_blocks.append(("JS_LinuxPushBigIntI32", push_bigint_rows))
        handlers["push_bigint_i32"] = "JS_LinuxPushBigIntI32"

    # 5. Route already-rejected bytecode functions (FRAME_KIND == 2, declined by arguments guard)
    # directly to the fast host call bridge instead of exiting through the 7-layer interp_slow chain.
    call_code = stream["call_code"]
    unready_idx = call_code.index("interp_meta_unready:")
    if call_code[unready_idx + 1 : unready_idx + 3] != ["test eax, 1", "jz interp_slow"]:
        raise ValueError("Review interp_meta_unready shape")
    kind_off = offs["JSFunctionBytecode.byte_code_buf"] - 1
    call_code[unready_idx + 1 : unready_idx + 3] = [
        "test eax, 1",
        "jnz interp_meta_supported_unready",
        f"cmp BYTE PTR [r9+{kind_off}], 2",
        "je linux_forward_original_host",
        *(
            [
                f"cmp BYTE PTR [r9+{kind_off}], 128",
                "je linux_forward_original_host",
            ]
            if "JSRuntime.tjit_rt" in offs
            else []
        ),
        "interp_meta_bail:",
        "jmp interp_slow",
        "interp_meta_supported_unready:",
    ]
    if call_code[-2:] == ["interp_meta_bail:", "jmp interp_slow"]:
        del call_code[-2:]
    if "JSRuntime.tjit_rt" in offs:
        fk_load = f"movzx eax, BYTE PTR [r9+{kind_off}]"
        fk_idx = call_code.index(fk_load)
        call_code[fk_idx + 1 : fk_idx + 1] = [
            "cmp eax, 128",
            "je linux_forward_original_host",
        ]
        ready_idx = call_code.index("interp_meta_ready:")
        call_code[ready_idx + 1 : ready_idx + 1] = [
            "mov r10, QWORD PTR [rbx+56]",
            f"mov r10, QWORD PTR [r10+{offs['JSRuntime.tjit_rt']}]",
            "test r10, r10",
            "jz linux_tjit_meta_done",
            *(
                [
                    f"cmp BYTE PTR [r10+{offs['TJitRuntime.enabled']}], 0",
                    "je linux_tjit_meta_done",
                ]
                if "TJitRuntime.enabled" in offs
                else []
            ),
            f"cmp QWORD PTR [r9+{offs['JSFunctionBytecode.tjit_code']}], 0",
            "jne linux_tjit_meta_done",
            f"mov eax, DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}]",
            "cmp eax, -1",
            "je linux_tjit_meta_done",
            "inc eax",
            f"cmp eax, DWORD PTR [r10+{offs['TJitRuntime.threshold']}]",
            "jae linux_forward_original_host",
            "cmp eax, 3",
            "jne linux_tjit_store_hotness",
            f"cmp BYTE PTR [r10+{offs['TJitRuntime.threshold_custom']}], 0",
            "jne linux_tjit_store_hotness",
            f"cmp DWORD PTR [r9+{offs['JSFunctionBytecode.byte_code_len']}], 24",
            "jae linux_forward_original_host",
            "linux_tjit_store_hotness:",
            f"mov DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}], eax",
            "mov r10, QWORD PTR [rbx+56]",
            f"cmp QWORD PTR [r10+{offs['JSRuntime.interrupt_handler']}], 0",
            "jne linux_tjit_meta_done",
            f"mov r10, QWORD PTR [r9+{offs['JSFunctionBytecode.realm']}]",
            f"cmp DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531",
            "jle linux_tjit_meta_done",
            f"mov DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531",
            "linux_tjit_meta_done:",
        ]

    # 6. OP_set_loc_uninitialized: handle refcounted locals (rc > 1 inline dec, rc == 1 string/rope
    # leaf drop) in cold block instead of falling through the 7-layer interp_slow chain.
    if "JSRuntime.drc_ok" in offs:
        drc_off = offs["JSRuntime.drc_ok"]
        uninit_idx = code.index("interp_set_loc_uninitialized:")
        if code[uninit_idx + 4 : uninit_idx + 6] != ["cmp DWORD PTR [r8+8], 0", "jl interp_slow"]:
            raise ValueError("Review interp_set_loc_uninitialized shape")
        code[uninit_idx + 5] = "jl JS_LinuxSetLocUninitRef"
        extra_blocks.append(
            (
                "JS_LinuxSetLocUninitRef",
                [
                    "mov rax, QWORD PTR [r8]",
                    "mov r10, QWORD PTR [rbx+56]",
                    f"cmp BYTE PTR [r10+{drc_off}], 1",
                    "jne linux_set_loc_uninit_slow",
                    f"cmp DWORD PTR [rax{rc_off:+d}], 1",
                    "je linux_set_loc_uninit_rc1",
                    "jl linux_set_loc_uninit_slow",
                    f"dec DWORD PTR [rax{rc_off:+d}]",
                    "mov QWORD PTR [r8], 0",
                    "mov QWORD PTR [r8+8], 4",
                    "add r12, 3",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_set_loc_uninit_rc1:",
                    "mov edx, DWORD PTR [r8+8]",
                    "sub edx, -7",
                    "cmp edx, 1",
                    "ja linux_set_loc_uninit_slow",
                    "mov QWORD PTR [r8], 0",
                    "mov QWORD PTR [r8+8], 4",
                    "call JS_LinuxHybridDropString1",
                    "add r12, 3",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_set_loc_uninit_slow:",
                    "lea rax, [rip+JS_FramePublishDirtyTable]",
                    "cmp rdi, rax",
                    "je dirty_interp_slow",
                    "jmp interp_slow",
                ],
            )
        )

        # 7. slot_store_last: bypass JS_FrameInterpFree bridge for rc == 1 string/rope overwrites.
        for sname, srows in slot_blocks:
            if sname == "JS_LinuxSlotCold":
                idx = srows.index("slot_store_last_ready:")
                if srows[idx + 1 : idx + 6] != [
                    "and r9d, 127",
                    "add r12, r9",
                    "movdqu xmm0, XMMWORD PTR [r8]",
                    "mov QWORD PTR [r8], rax",
                    "mov QWORD PTR [r8+8], rdx",
                ]:
                    raise ValueError("Review slot_store_last_ready shape")
                srows[idx + 3 : idx + 6] = [
                    "movdqu xmm0, XMMWORD PTR [r8]",
                    "mov rcx, QWORD PTR [r8]",
                    "mov r11d, DWORD PTR [r8+8]",
                    "mov QWORD PTR [r8], rax",
                    "mov QWORD PTR [r8+8], rdx",
                    f"cmp BYTE PTR [r10+{drc_off}], 1",
                    "jne slot_store_last_bridge",
                    f"cmp DWORD PTR [rcx{rc_off:+d}], 1",
                    "jne slot_store_last_bridge",
                    "sub r11d, -7",
                    "cmp r11d, 1",
                    "ja slot_store_last_bridge",
                    "mov edx, r11d",
                    "mov rax, rcx",
                    "call JS_LinuxHybridDropString1",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "slot_store_last_bridge:",
                ]
    # 8. Native zero-exit handlers for catch / nip_catch / gosub / ret / check_object
    # (eliminates VM-exit + TLS-anchor + full-reload overhead in try/catch/finally & for..of).
    bc_code_off = offs["JSFunctionBytecode.byte_code_buf"]
    bc_len_off = offs["JSFunctionBytecode.byte_code_len"]
    if handlers.get("catch") == "JS_LinuxIteratorOpcode_catch":
        extra_blocks.append(
            (
                "JS_LinuxCatch",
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
            )
        )
        handlers["catch"] = "JS_LinuxCatch"
    if handlers.get("nip_catch") == "JS_LinuxIteratorOpcode_nip_catch":
        extra_blocks.append(
            (
                "JS_LinuxNipCatch",
                [
                    "cmp DWORD PTR [r13-24], 5",
                    "jne linux_iter_native_slow",
                    "movdqu xmm0, XMMWORD PTR [r13-16]",
                    "movdqu XMMWORD PTR [r13-32], xmm0",
                    "sub r13, 16",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["nip_catch"] = "JS_LinuxNipCatch"
    if handlers.get("gosub") == "JS_LinuxIteratorOpcode_gosub":
        extra_blocks.append(
            (
                "JS_LinuxGosub",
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
            )
        )
        handlers["gosub"] = "JS_LinuxGosub"
    if handlers.get("ret") == "JS_LinuxIteratorOpcode_ret":
        extra_blocks.append(
            (
                "JS_LinuxRet",
                [
                    "cmp DWORD PTR [r13-8], 0",
                    "jne linux_iter_native_slow",
                    "mov eax, DWORD PTR [r13-16]",
                    "mov rcx, QWORD PTR [rbp+80]",
                    f"cmp eax, DWORD PTR [rcx+{bc_len_off}]",
                    "jae linux_iter_native_slow",
                    "sub r13, 16",
                    f"add rax, QWORD PTR [rcx+{bc_code_off}]",
                    "mov r12, rax",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["ret"] = "JS_LinuxRet"
    if handlers.get("check_object") == "JS_LinuxIteratorOpcode_check_object":
        extra_blocks.append(
            (
                "JS_LinuxCheckObject",
                [
                    "cmp DWORD PTR [r13-8], -1",
                    "jne linux_iter_native_slow",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_iter_native_slow:",
                    "lea rax, [rip+JS_FramePublishDirtyTable]",
                    "cmp rdi, rax",
                    "je dirty_interp_slow",
                    "jmp interp_slow",
                ],
            )
        )
        handlers["check_object"] = "JS_LinuxCheckObject"

    # 9. Native zero-exit handlers for to_object, plus, and stack permute/dup/nip opcodes
    # (eliminates VM-exit + TLS-anchor + reload overhead in ES6 destructuring, for..of, and compound ops).
    rc_disp = f"{rc_off:+d}" if rc_off else ""
    if handlers.get("to_object", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxToObject",
                [
                    "cmp DWORD PTR [r13-8], -1",
                    "jne linux_stack_native_slow",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_stack_native_slow:",
                    "lea rax, [rip+JS_FramePublishDirtyTable]",
                    "cmp rdi, rax",
                    "je dirty_interp_slow",
                    "jmp interp_slow",
                ],
            )
        )
        handlers["to_object"] = "JS_LinuxToObject"
    if handlers.get("plus", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxPlus",
                [
                    "mov eax, DWORD PTR [r13-8]",
                    "test eax, eax",
                    "jz linux_plus_ok",
                    "cmp eax, 8",
                    "jne linux_stack_native_slow",
                    "linux_plus_ok:",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["plus"] = "JS_LinuxPlus"
    if handlers.get("nip", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxNip",
                [
                    "cmp DWORD PTR [r13-24], 0",
                    "jge linux_nip_move",
                    "mov rax, QWORD PTR [r13-32]",
                    f"cmp DWORD PTR [rax{rc_disp}], 1",
                    "jle linux_stack_native_slow",
                    f"dec DWORD PTR [rax{rc_disp}]",
                    "linux_nip_move:",
                    "movdqu xmm0, XMMWORD PTR [r13-16]",
                    "movdqu XMMWORD PTR [r13-32], xmm0",
                    "sub r13, 16",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["nip"] = "JS_LinuxNip"
    if handlers.get("nip1", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxNip1",
                [
                    "cmp DWORD PTR [r13-40], 0",
                    "jge linux_nip1_move",
                    "mov rax, QWORD PTR [r13-48]",
                    f"cmp DWORD PTR [rax{rc_disp}], 1",
                    "jle linux_stack_native_slow",
                    f"dec DWORD PTR [rax{rc_disp}]",
                    "linux_nip1_move:",
                    "movdqu xmm0, XMMWORD PTR [r13-32]",
                    "movdqu xmm1, XMMWORD PTR [r13-16]",
                    "movdqu XMMWORD PTR [r13-48], xmm0",
                    "movdqu XMMWORD PTR [r13-32], xmm1",
                    "sub r13, 16",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["nip1"] = "JS_LinuxNip1"
    if handlers.get("dup1", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxDup1",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-16]",
                    "movdqu XMMWORD PTR [r13], xmm0",
                    "mov rax, QWORD PTR [r13-32]",
                    "mov rdx, QWORD PTR [r13-24]",
                    "test edx, edx",
                    "jns linux_dup1_done",
                    f"inc DWORD PTR [rax{rc_disp}]",
                    "linux_dup1_done:",
                    "mov QWORD PTR [r13-16], rax",
                    "mov QWORD PTR [r13-8], rdx",
                    "add r13, 16",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["dup1"] = "JS_LinuxDup1"
    if handlers.get("dup3", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxDup3",
                [
                    "mov rax, QWORD PTR [r13-48]",
                    "mov rdx, QWORD PTR [r13-40]",
                    "test edx, edx",
                    "jns linux_dup3_1",
                    f"inc DWORD PTR [rax{rc_disp}]",
                    "linux_dup3_1:",
                    "mov QWORD PTR [r13], rax",
                    "mov QWORD PTR [r13+8], rdx",
                    "mov rax, QWORD PTR [r13-32]",
                    "mov rdx, QWORD PTR [r13-24]",
                    "test edx, edx",
                    "jns linux_dup3_2",
                    f"inc DWORD PTR [rax{rc_disp}]",
                    "linux_dup3_2:",
                    "mov QWORD PTR [r13+16], rax",
                    "mov QWORD PTR [r13+24], rdx",
                    "mov rax, QWORD PTR [r13-16]",
                    "mov rdx, QWORD PTR [r13-8]",
                    "test edx, edx",
                    "jns linux_dup3_3",
                    f"inc DWORD PTR [rax{rc_disp}]",
                    "linux_dup3_3:",
                    "mov QWORD PTR [r13+32], rax",
                    "mov QWORD PTR [r13+40], rdx",
                    "add r13, 48",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["dup3"] = "JS_LinuxDup3"
    if handlers.get("insert4", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxInsert4",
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
                    "jns linux_ins4_done",
                    f"inc DWORD PTR [rax{rc_disp}]",
                    "linux_ins4_done:",
                    "mov QWORD PTR [r13-64], rax",
                    "mov QWORD PTR [r13-56], rdx",
                    "add r13, 16",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["insert4"] = "JS_LinuxInsert4"
    if handlers.get("perm3", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxPerm3",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-32]",
                    "movdqu xmm1, XMMWORD PTR [r13-48]",
                    "movdqu XMMWORD PTR [r13-48], xmm0",
                    "movdqu XMMWORD PTR [r13-32], xmm1",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["perm3"] = "JS_LinuxPerm3"
    if handlers.get("perm4", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxPerm4",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-32]",
                    "movdqu xmm1, XMMWORD PTR [r13-48]",
                    "movdqu xmm2, XMMWORD PTR [r13-64]",
                    "movdqu XMMWORD PTR [r13-32], xmm1",
                    "movdqu XMMWORD PTR [r13-48], xmm2",
                    "movdqu XMMWORD PTR [r13-64], xmm0",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["perm4"] = "JS_LinuxPerm4"
    if handlers.get("perm5", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxPerm5",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-32]",
                    "movdqu xmm1, XMMWORD PTR [r13-48]",
                    "movdqu XMMWORD PTR [r13-32], xmm1",
                    "movdqu xmm1, XMMWORD PTR [r13-64]",
                    "movdqu XMMWORD PTR [r13-48], xmm1",
                    "movdqu xmm1, XMMWORD PTR [r13-80]",
                    "movdqu XMMWORD PTR [r13-64], xmm1",
                    "movdqu XMMWORD PTR [r13-80], xmm0",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["perm5"] = "JS_LinuxPerm5"
    if handlers.get("swap2", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxSwap2",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-64]",
                    "movdqu xmm1, XMMWORD PTR [r13-48]",
                    "movdqu xmm2, XMMWORD PTR [r13-32]",
                    "movdqu xmm3, XMMWORD PTR [r13-16]",
                    "movdqu XMMWORD PTR [r13-64], xmm2",
                    "movdqu XMMWORD PTR [r13-48], xmm3",
                    "movdqu XMMWORD PTR [r13-32], xmm0",
                    "movdqu XMMWORD PTR [r13-16], xmm1",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["swap2"] = "JS_LinuxSwap2"
    if handlers.get("rot3l", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxRot3l",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-48]",
                    "movdqu xmm1, XMMWORD PTR [r13-32]",
                    "movdqu xmm2, XMMWORD PTR [r13-16]",
                    "movdqu XMMWORD PTR [r13-48], xmm1",
                    "movdqu XMMWORD PTR [r13-32], xmm2",
                    "movdqu XMMWORD PTR [r13-16], xmm0",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["rot3l"] = "JS_LinuxRot3l"
    if handlers.get("rot3r", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxRot3r",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-16]",
                    "movdqu xmm1, XMMWORD PTR [r13-32]",
                    "movdqu xmm2, XMMWORD PTR [r13-48]",
                    "movdqu XMMWORD PTR [r13-16], xmm1",
                    "movdqu XMMWORD PTR [r13-32], xmm2",
                    "movdqu XMMWORD PTR [r13-48], xmm0",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["rot3r"] = "JS_LinuxRot3r"
    if handlers.get("rot4l", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxRot4l",
                [
                    "movdqu xmm0, XMMWORD PTR [r13-64]",
                    "movdqu xmm1, XMMWORD PTR [r13-48]",
                    "movdqu xmm2, XMMWORD PTR [r13-32]",
                    "movdqu xmm3, XMMWORD PTR [r13-16]",
                    "movdqu XMMWORD PTR [r13-64], xmm1",
                    "movdqu XMMWORD PTR [r13-48], xmm2",
                    "movdqu XMMWORD PTR [r13-32], xmm3",
                    "movdqu XMMWORD PTR [r13-16], xmm0",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["rot4l"] = "JS_LinuxRot4l"
    if handlers.get("rot5l", "interp_slow") == "interp_slow":
        extra_blocks.append(
            (
                "JS_LinuxRot5l",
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
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["rot5l"] = "JS_LinuxRot5l"

    # 10. Wave 2 Slow-Opcode Ping-Pong Elimination (isolated in .text.qjs_linux_opt so
    # hot VM blocks keep exact cache-line / 4K-page alignments).
    ids = {name: i for i, name in enumerate(stream["opcodes"])}
    obj_class_off = offs["JSObject.class_id"]
    obj_shape_off = offs["JSObject.shape"]
    obj_prop_off = offs["JSObject.prop"]
    obj_size_off = offs["JSObject.u.array.u1"]
    obj_values_off = offs["JSObject.u.array.u.values"]
    obj_count_off = offs["JSObject.u.array.count"]
    cproto_off = offs["JSObject.u.cfunc.cproto"]
    cfunc_fn_off = offs["JSObject.u.cfunc.c_function"]
    ctx_poll_off = offs["JSContext.interrupt_counter"]
    fast_arr_byte, fast_arr_mask = layout["bits"]["JSObject.fast_array"][0]
    ext_byte, ext_mask = layout["bits"]["JSObject.extensible"][0]
    str_data_off = layout["sizes"]["JSString"]
    drc_off_w2 = offs.get("JSRuntime.drc_ok")

    def fast_c_leaf_stub(prefix, helper, fallback):
        return [
            "mov QWORD PTR [rbx], rbp",
            "mov QWORD PTR [rbx+16], r12",
            "mov QWORD PTR [rbx+24], r13",
            "mov rcx, rbx",
            "call " + helper,
            "cmp eax, 2",
            "je " + prefix + "_resume",
            "cmp eax, 3",
            "je " + fallback,
            "test eax, eax",
            "jz interp_reload",
            "mov rbp, QWORD PTR [rbx]",
            "mov r12, QWORD PTR [rbx+16]",
            "mov r13, QWORD PTR [rbx+24]",
            "jmp interp_exit",
            prefix + "_resume:",
            "mov r12, QWORD PTR [rbx+16]",
            "mov r13, QWORD PTR [rbx+24]",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
        ]

    # 10a. OP_get_array_el numeric-ASCII string key dense-array fast path (array_for_in).
    if "interp_get_array_el:" in code and drc_off_w2 is not None:
        ga_idx = code.index("interp_get_array_el:")
        if code[ga_idx + 1 : ga_idx + 3] == ["cmp DWORD PTR [r13-8], 0", "jne interp_slow"]:
            code[ga_idx + 2] = "jne JS_LinuxGetArrayElStrKey"
            opt_blocks.append(
                (
                    "JS_LinuxGetArrayElStrKey",
                    [
                        "cmp DWORD PTR [r13-8], -7",
                        "jne interp_slow",
                        "cmp DWORD PTR [r13-24], -1",
                        "jne interp_slow",
                        "mov r8, QWORD PTR [r13-32]",
                        f"cmp WORD PTR [r8+{obj_class_off}], 1",
                        "je JS_LinuxGetArrayElStrObj",
                        f"cmp DWORD PTR [r8{rc_off:+d}], 1",
                        "jle interp_slow",
                        f"cmp WORD PTR [r8+{obj_class_off}], 2",
                        "jne interp_slow",
                        f"test BYTE PTR [r8+{fast_arr_byte}], {fast_arr_mask}",
                        "jz interp_slow",
                        "mov r9, QWORD PTR [r13-16]",
                        "mov edx, DWORD PTR [r9]",
                        "test edx, edx",
                        "js interp_slow",
                        "jz interp_slow",
                        "cmp edx, 9",
                        "ja interp_slow",
                        "test BYTE PTR [r9+7], 48",
                        "jnz interp_slow",
                        f"movzx eax, BYTE PTR [r9+{str_data_off}]",
                        "sub eax, 48",
                        "cmp eax, 9",
                        "ja interp_slow",
                        "cmp edx, 1",
                        "je linux_get_el_str_parsed",
                        "test eax, eax",
                        "jz interp_slow",
                        "mov ecx, 1",
                        "linux_get_el_str_loop:",
                        f"movzx r11d, BYTE PTR [r9+rcx+{str_data_off}]",
                        "sub r11d, 48",
                        "cmp r11d, 9",
                        "ja interp_slow",
                        "lea eax, [rax+rax*4]",
                        "lea eax, [r11+rax*2]",
                        "inc ecx",
                        "cmp ecx, edx",
                        "jb linux_get_el_str_loop",
                        "linux_get_el_str_parsed:",
                        f"cmp eax, DWORD PTR [r8+{obj_count_off}]",
                        "jae interp_slow",
                        f"mov r11d, DWORD PTR [r9{rc_off:+d}]",
                        "cmp r11d, 1",
                        "jg linux_get_el_str_load",
                        "jl interp_slow",
                        "mov r10, QWORD PTR [rbx+56]",
                        f"cmp BYTE PTR [r10+{drc_off_w2}], 1",
                        "jne interp_slow",
                        "linux_get_el_str_load:",
                        f"mov r10, QWORD PTR [r8+{obj_values_off}]",
                        "shl rax, 4",
                        "mov rcx, QWORD PTR [r10+rax]",
                        "mov rdx, QWORD PTR [r10+rax+8]",
                        "test edx, edx",
                        "jns linux_get_el_str_no_inc",
                        f"inc DWORD PTR [rcx{rc_off:+d}]",
                        "linux_get_el_str_no_inc:",
                        f"dec DWORD PTR [r8{rc_off:+d}]",
                        "mov QWORD PTR [r13-32], rcx",
                        "mov QWORD PTR [r13-24], rdx",
                        "sub r13, 16",
                        "cmp r11d, 1",
                        "je linux_get_el_str_drop1",
                        f"dec DWORD PTR [r9{rc_off:+d}]",
                        "inc r12",
                        "movzx eax, BYTE PTR [r12]",
                        "jmp QWORD PTR [rdi+rax*8]",
                        "linux_get_el_str_drop1:",
                        "mov rax, r9",
                        "mov r10, QWORD PTR [rbx+56]",
                        "xor edx, edx",
                        "call JS_LinuxHybridDropString1",
                        "inc r12",
                        "movzx eax, BYTE PTR [r12]",
                        "jmp QWORD PTR [rdi+rax*8]",
                    ],
                )
            )

    # 10b. OP_put_array_el miss on JS_CLASS_OBJECT + int key (prop_delete) and string key.
    if "interp_put_array_el:" in code:
        pa_idx = code.index("interp_put_array_el:")
        if code[pa_idx + 1 : pa_idx + 3] == ["cmp DWORD PTR [r13-24], 0", "jne interp_slow"]:
            code[pa_idx + 2] = "jne JS_LinuxPutArrayElStrKey"
            opt_blocks.append(
                (
                    "JS_LinuxGetArrayElStrObj",
                    fast_c_leaf_stub("linux_get_obj_str", "JS_FastGetArrayElStrObj", "interp_slow"),
                )
            )
            opt_blocks.append(
                (
                    "JS_LinuxPutArrayElStrKey",
                    [
                        "cmp DWORD PTR [r13-24], -7",
                        "jne interp_slow",
                        "cmp DWORD PTR [r13-40], -1",
                        "jne interp_slow",
                        "mov r8, QWORD PTR [r13-48]",
                        f"cmp WORD PTR [r8+{obj_class_off}], 1",
                        "jne interp_slow",
                        *fast_c_leaf_stub(
                            "linux_put_obj_str", "JS_FastPutArrayElStrObj", "interp_slow"
                        ),
                    ],
                )
            )
    eq_code = stream["eq_code"]
    if "interp_put_array_el_rc_free:" in eq_code:
        rcf_idx = eq_code.index("interp_put_array_el_rc_free:")
        assert eq_code[rcf_idx + 1] == "jmp interp_slow", eq_code[rcf_idx + 1]
        eq_code[rcf_idx + 1] = "jmp JS_LinuxPutArrayElRcFree"
        opt_blocks.append(
            (
                "JS_LinuxPutArrayElRcFree",
                fast_c_leaf_stub("linux_put_arr_rc_free", "JS_FastPutArrayElRcFree", "interp_slow"),
            )
        )
    elif "interp_put_array_el_rc_old:" in eq_code:
        raise ValueError("Missing interp_put_array_el_rc_free label in eq_code")
    if "interp_put_array_el_typed:" in code:
        pat_idx = code.index("interp_put_array_el_typed:")
        pat_next = code.index("interp_put_array_el_typed_int32:", pat_idx)
        pat_jmp_idx = pat_next - 1
        assert code[pat_jmp_idx].startswith("jmp "), code[pat_jmp_idx]
        pat_old_target = code[pat_jmp_idx].split(" ", 1)[1]
        code[pat_jmp_idx] = "jmp JS_LinuxPutArrayElObjInt"
        opt_blocks.append(
            (
                "JS_LinuxPutArrayElObjInt",
                [
                    f"cmp WORD PTR [r8+{obj_class_off}], 1",
                    "jne " + pat_old_target,
                    *fast_c_leaf_stub("linux_put_obj_int", "JS_FastPutObjectIntEl", "interp_slow"),
                ],
            )
        )

    # 10c. OP_for_in_next & #private field fast-resume C leaves.
    if handlers.get("for_in_next", "interp_slow") == "interp_slow":
        opt_blocks.append(
            (
                "JS_LinuxForInNext",
                fast_c_leaf_stub("linux_for_in_next", "JS_FastForInNext", "interp_slow"),
            )
        )
        handlers["for_in_next"] = "JS_LinuxForInNext"
    if handlers.get("define_field") == "JS_FrameOrdinaryLiteralOpClean":
        opt_blocks.append(
            (
                "JS_LinuxDefineField",
                fast_c_leaf_stub(
                    "linux_def_field", "JS_FastDefineField", "JS_FrameOrdinaryLiteralOpClean"
                ),
            )
        )
        handlers["define_field"] = "JS_LinuxDefineField"
    for op_name, lbl, tag, cfn in (
        ("fclosure", "JS_LinuxFClosure", "linux_fclosure", "JS_FastFClosure8"),
        ("fclosure8", "JS_LinuxFClosure8", "linux_fclosure8", "JS_FastFClosure8"),
        ("add_brand", "JS_LinuxAddBrand", "linux_add_brand", "JS_FastAddBrand"),
        ("in", "JS_LinuxIn", "linux_in", "JS_FastIn"),
        ("for_in_start", "JS_LinuxForInStart", "linux_for_in_start", "JS_FastForInStart"),
        ("rest", "JS_LinuxRest", "linux_rest", "JS_FastRest"),
        ("append", "JS_LinuxAppend", "linux_append", "JS_FastAppend"),
        ("apply", "JS_LinuxApply", "linux_apply", "JS_FastApply"),
        (
            "copy_data_properties",
            "JS_LinuxCopyDataProperties",
            "linux_copy_data_props",
            "JS_FastCopyDataProperties",
        ),
        (
            "define_private_field",
            "JS_LinuxDefinePrivateField",
            "linux_def_priv",
            "JS_FastDefinePrivateField",
        ),
    ):
        if handlers.get(op_name, "interp_slow") == "interp_slow":
            opt_blocks.append((lbl, fast_c_leaf_stub(tag, cfn, "interp_slow")))
            handlers[op_name] = lbl

    if handlers.get("close_loc", "interp_slow") == "interp_slow":
        opt_blocks.append(
            (
                "JS_LinuxCloseLoc",
                [
                    f"mov rax, QWORD PTR [rbp+{offs['JSStackFrame.var_refs']}]",
                    "test rax, rax",
                    "jz linux_close_loc_ok",
                    f"movzx ecx, WORD PTR [rbp+{offs['JSStackFrame.var_ref_count']}]",
                    "test ecx, ecx",
                    "jz linux_close_loc_ok",
                    "cmp ecx, 4",
                    "ja interp_slow",
                    "linux_close_loc_scan:",
                    "cmp QWORD PTR [rax], 0",
                    "jne interp_slow",
                    "add rax, 8",
                    "dec ecx",
                    "jnz linux_close_loc_scan",
                    "linux_close_loc_ok:",
                    "add r12, 3",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["close_loc"] = "JS_LinuxCloseLoc"

    # Inline x86-64 ASM shape-probe fast paths for #private fields & brand checks (0.17 layout).
    str_hash_next_off = offs["JSString.hash_next"]
    func_home_off = offs["JSObject.u.func.home_object"]
    has_shape_prefix = (
        offs.get("JSShape.prop_hash_mask") == 24 and offs.get("JSShape.hash_table") == 56
    )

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

    if handlers.get("get_private_field", "interp_slow") == "interp_slow":
        if has_shape_prefix:
            opt_blocks.append(
                (
                    "JS_LinuxGetPrivateField",
                    [
                        "cmp DWORD PTR [r13-24], -1",
                        "jne linux_get_priv_c",
                        "cmp DWORD PTR [r13-8], -8",
                        "jne linux_get_priv_c",
                        "mov r8, QWORD PTR [r13-32]",
                        f"cmp DWORD PTR [r8{rc_off:+d}], 1",
                        "jle linux_get_priv_c",
                        "mov r10, QWORD PTR [r13-16]",
                        f"cmp DWORD PTR [r10{rc_off:+d}], 1",
                        "jle linux_get_priv_c",
                        "mov eax, DWORD PTR [r10+4]",
                        "shr eax, 30",
                        "cmp eax, 3",
                        "jne linux_get_priv_c",
                        f"mov r9d, DWORD PTR [r10+{str_hash_next_off}]",
                        *shape_probe_asm("linux_get_priv", "linux_get_priv_c"),
                        "test DWORD PTR [rax], 3221225472",
                        "jnz linux_get_priv_c",
                        "dec ecx",
                        "shl rcx, 4",
                        f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                        "mov rax, QWORD PTR [r10+rcx]",
                        "mov rdx, QWORD PTR [r10+rcx+8]",
                        "test edx, edx",
                        "jns linux_get_priv_noref",
                        f"inc DWORD PTR [rax{rc_off:+d}]",
                        "linux_get_priv_noref:",
                        f"dec DWORD PTR [r8{rc_off:+d}]",
                        "mov r10, QWORD PTR [r13-16]",
                        f"dec DWORD PTR [r10{rc_off:+d}]",
                        "mov QWORD PTR [r13-32], rax",
                        "mov QWORD PTR [r13-24], rdx",
                        "sub r13, 16",
                        "inc r12",
                        "movzx eax, BYTE PTR [r12]",
                        "jmp QWORD PTR [rdi+rax*8]",
                        "linux_get_priv_c:",
                        *fast_c_leaf_stub(
                            "linux_get_priv", "JS_FastGetPrivateField", "interp_slow"
                        ),
                    ],
                )
            )
        else:
            opt_blocks.append(
                (
                    "JS_LinuxGetPrivateField",
                    fast_c_leaf_stub("linux_get_priv", "JS_FastGetPrivateField", "interp_slow"),
                )
            )
        handlers["get_private_field"] = "JS_LinuxGetPrivateField"

    if handlers.get("put_private_field", "interp_slow") == "interp_slow":
        if has_shape_prefix:
            opt_blocks.append(
                (
                    "JS_LinuxPutPrivateField",
                    [
                        "cmp DWORD PTR [r13-40], -1",
                        "jne linux_put_priv_c",
                        "cmp DWORD PTR [r13-8], -8",
                        "jne linux_put_priv_c",
                        "mov r8, QWORD PTR [r13-48]",
                        f"cmp DWORD PTR [r8{rc_off:+d}], 1",
                        "jle linux_put_priv_c",
                        "mov r10, QWORD PTR [r13-16]",
                        f"cmp DWORD PTR [r10{rc_off:+d}], 1",
                        "jle linux_put_priv_c",
                        "mov eax, DWORD PTR [r10+4]",
                        "shr eax, 30",
                        "cmp eax, 3",
                        "jne linux_put_priv_c",
                        f"mov r9d, DWORD PTR [r10+{str_hash_next_off}]",
                        *shape_probe_asm("linux_put_priv", "linux_put_priv_c"),
                        "test DWORD PTR [rax], 3221225472",
                        "jnz linux_put_priv_c",
                        "dec ecx",
                        "shl rcx, 4",
                        f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                        "add r10, rcx",
                        "cmp DWORD PTR [r10+8], 0",
                        "jns linux_put_priv_store",
                        "mov rax, QWORD PTR [r10]",
                        f"cmp DWORD PTR [rax{rc_off:+d}], 1",
                        "jle linux_put_priv_c",
                        f"dec DWORD PTR [rax{rc_off:+d}]",
                        "linux_put_priv_store:",
                        "mov rax, QWORD PTR [r13-32]",
                        "mov rdx, QWORD PTR [r13-24]",
                        "mov QWORD PTR [r10], rax",
                        "mov QWORD PTR [r10+8], rdx",
                        f"dec DWORD PTR [r8{rc_off:+d}]",
                        "mov r10, QWORD PTR [r13-16]",
                        f"dec DWORD PTR [r10{rc_off:+d}]",
                        "sub r13, 48",
                        "inc r12",
                        "movzx eax, BYTE PTR [r12]",
                        "jmp QWORD PTR [rdi+rax*8]",
                        "linux_put_priv_c:",
                        *fast_c_leaf_stub(
                            "linux_put_priv", "JS_FastPutPrivateField", "interp_slow"
                        ),
                    ],
                )
            )
        else:
            opt_blocks.append(
                (
                    "JS_LinuxPutPrivateField",
                    fast_c_leaf_stub("linux_put_priv", "JS_FastPutPrivateField", "interp_slow"),
                )
            )
        handlers["put_private_field"] = "JS_LinuxPutPrivateField"

    if handlers.get("check_brand", "interp_slow") == "interp_slow":
        if has_shape_prefix:
            opt_blocks.append(
                (
                    "JS_LinuxCheckBrand",
                    [
                        "cmp DWORD PTR [r13-24], -1",
                        "jne linux_chk_brand_c",
                        "cmp DWORD PTR [r13-8], -1",
                        "jne linux_chk_brand_c",
                        "mov r8, QWORD PTR [r13-16]",
                        f"cmp WORD PTR [r8+{obj_class_off}], {layout['constants']['JS_CLASS_BYTECODE_FUNCTION']}",
                        "jne linux_chk_brand_c",
                        f"mov r8, QWORD PTR [r8+{func_home_off}]",
                        "test r8, r8",
                        "jz linux_chk_brand_c",
                        "mov r9d, 225",
                        *shape_probe_asm("linux_chk_brand_home", "linux_chk_brand_c"),
                        "test DWORD PTR [rax], 3221225472",
                        "jnz linux_chk_brand_c",
                        "dec ecx",
                        "shl rcx, 4",
                        f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                        "cmp DWORD PTR [r10+rcx+8], -8",
                        "jne linux_chk_brand_c",
                        "mov r10, QWORD PTR [r10+rcx]",
                        "mov eax, DWORD PTR [r10+4]",
                        "shr eax, 30",
                        "cmp eax, 3",
                        "jne linux_chk_brand_c",
                        f"mov r9d, DWORD PTR [r10+{str_hash_next_off}]",
                        "mov r8, QWORD PTR [r13-32]",
                        *shape_probe_asm("linux_chk_brand_obj", "linux_chk_brand_c"),
                        "inc r12",
                        "movzx eax, BYTE PTR [r12]",
                        "jmp QWORD PTR [rdi+rax*8]",
                        "linux_chk_brand_c:",
                        *fast_c_leaf_stub("linux_chk_brand", "JS_FastCheckBrand", "interp_slow"),
                    ],
                )
            )
        else:
            opt_blocks.append(
                (
                    "JS_LinuxCheckBrand",
                    fast_c_leaf_stub("linux_chk_brand", "JS_FastCheckBrand", "interp_slow"),
                )
            )
        handlers["check_brand"] = "JS_LinuxCheckBrand"

    # 10d. OP_for_of_start fast-resume C leaf for standard dense arrays (local/global_destruct).
    if handlers.get("for_of_start") == "JS_LinuxIteratorOpcode_for_of_start":
        opt_blocks.append(
            (
                "JS_LinuxForOfStart",
                fast_c_leaf_stub(
                    "linux_for_of_start", "JS_FastForOfStart", "JS_LinuxIteratorOpcode_for_of_start"
                ),
            )
        )
        handlers["for_of_start"] = "JS_LinuxForOfStart"

    # 10e. OP_for_of_next inline ASM dense-array step + exhaustion fast leaf + drop/if_true8 fusion.
    if handlers.get("for_of_next") == "JS_LinuxIteratorOpcode_for_of_next":
        opt_blocks.append(
            (
                "JS_LinuxForOfNext",
                [
                    "movzx eax, BYTE PTR [r12+1]",
                    "add eax, 3",
                    "neg rax",
                    "shl rax, 4",
                    "lea r9, [r13+rax]",
                    "mov edx, DWORD PTR [r9+8]",
                    "cmp edx, 3",
                    "je linux_for_of_already_done",
                    "cmp edx, -1",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "cmp DWORD PTR [r9+24], -1",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "mov rcx, QWORD PTR [rbp+80]",
                    f"test BYTE PTR [rcx+{bc_code_off - 2}], 4",
                    "jz JS_LinuxIteratorOpcode_for_of_next",
                    "mov r10, QWORD PTR [r9+16]",
                    f"cmp WORD PTR [r10+{obj_class_off}], 12",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    f"cmp BYTE PTR [r10+{cproto_off}], 12",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "mov rax, QWORD PTR [rip+qjs_native_array_iterator_next_fn]",
                    f"cmp QWORD PTR [r10+{cfunc_fn_off}], rax",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "mov r8, QWORD PTR [r9]",
                    f"cmp WORD PTR [r8+{obj_class_off}], 46",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "mov r10, QWORD PTR [r8+48]",
                    "test r10, r10",
                    "jz JS_LinuxIteratorOpcode_for_of_next",
                    "cmp DWORD PTR [r10+16], 1",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "cmp DWORD PTR [r10+8], -1",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "mov r8, QWORD PTR [r10]",
                    f"cmp WORD PTR [r8+{obj_class_off}], 2",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    f"test BYTE PTR [r8+{fast_arr_byte}], {fast_arr_mask}",
                    "jz JS_LinuxIteratorOpcode_for_of_next",
                    f"mov rcx, QWORD PTR [r8+{obj_prop_off}]",
                    "cmp DWORD PTR [rcx+8], 0",
                    "jne JS_LinuxIteratorOpcode_for_of_next",
                    "mov edx, DWORD PTR [rcx]",
                    "test edx, edx",
                    "js JS_LinuxIteratorOpcode_for_of_next",
                    "mov eax, DWORD PTR [r10+20]",
                    "cmp eax, edx",
                    "jae linux_for_of_exhaust",
                    f"cmp eax, DWORD PTR [r8+{obj_count_off}]",
                    "jae JS_LinuxIteratorOpcode_for_of_next",
                    "lea ecx, [rax+1]",
                    "mov DWORD PTR [r10+20], ecx",
                    f"mov r11, QWORD PTR [r8+{obj_values_off}]",
                    "shl rax, 4",
                    "mov rcx, QWORD PTR [r11+rax]",
                    "mov rdx, QWORD PTR [r11+rax+8]",
                    "test edx, edx",
                    "jns linux_for_of_push",
                    f"inc DWORD PTR [rcx{rc_off:+d}]",
                    "linux_for_of_push:",
                    "mov QWORD PTR [r13], rcx",
                    "mov QWORD PTR [r13+8], rdx",
                    "movzx eax, BYTE PTR [r12+2]",
                    f"cmp al, {ids['drop']}",
                    "je linux_for_of_fuse_drop",
                    f"cmp al, {ids['if_true8']}",
                    "je linux_for_of_fuse_if_true8",
                    "mov QWORD PTR [r13+16], 0",
                    "mov QWORD PTR [r13+24], 1",
                    "add r13, 32",
                    "add r12, 2",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_for_of_fuse_drop:",
                    "add r13, 16",
                    "add r12, 3",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_for_of_fuse_if_true8:",
                    f"cmp DWORD PTR [rsi+{ctx_poll_off}], 1",
                    "jle linux_for_of_push_false",
                    f"dec DWORD PTR [rsi+{ctx_poll_off}]",
                    "add r13, 16",
                    "add r12, 4",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_for_of_push_false:",
                    "mov QWORD PTR [r13+16], 0",
                    "mov QWORD PTR [r13+24], 1",
                    "add r13, 32",
                    "add r12, 2",
                    f"mov eax, {ids['if_true8']}",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_for_of_already_done:",
                    "mov QWORD PTR [r13], 0",
                    "mov QWORD PTR [r13+8], 3",
                    "mov QWORD PTR [r13+16], 1",
                    "mov QWORD PTR [r13+24], 1",
                    "add r13, 32",
                    "add r12, 2",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_for_of_exhaust:",
                    *fast_c_leaf_stub(
                        "linux_for_of_exhaust",
                        "JS_FastForOfExhaust",
                        "JS_LinuxIteratorOpcode_for_of_next",
                    ),
                ],
            )
        )
        handlers["for_of_next"] = "JS_LinuxForOfNext"

    # 10f. OP_iterator_close inline ASM when iterator is already undefined (exhausted).
    if handlers.get("iterator_close") == "JS_LinuxIteratorOpcode_iterator_close":
        opt_blocks.append(
            (
                "JS_LinuxIteratorClose",
                [
                    "cmp DWORD PTR [r13-40], 3",
                    "jne JS_LinuxIteratorOpcode_iterator_close",
                    "cmp DWORD PTR [r13-8], 0",
                    "jl JS_LinuxIteratorOpcode_iterator_close",
                    "cmp DWORD PTR [r13-24], 0",
                    "jge linux_iter_close_pop",
                    "mov rax, QWORD PTR [r13-32]",
                    f"cmp DWORD PTR [rax{rc_off:+d}], 1",
                    "jle JS_LinuxIteratorOpcode_iterator_close",
                    f"dec DWORD PTR [rax{rc_off:+d}]",
                    "linux_iter_close_pop:",
                    "sub r13, 48",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                ],
            )
        )
        handlers["iterator_close"] = "JS_LinuxIteratorClose"

    # 10g. OP_define_array_el inline ASM in-capacity dense append (rest destructuring / literals).
    if handlers.get("define_array_el", "interp_slow") == "interp_slow":
        sh_prop_check = (
            [
                f"mov rcx, QWORD PTR [r8+{obj_shape_off}]",
                f"mov edx, DWORD PTR [rcx+{offs['JSShape.prop_hash_mask']}]",
                f"mov edx, DWORD PTR [rcx+rdx*4+{offs['JSShape.hash_table'] + 4}]",
                "shr edx, 26",
                f"and edx, {consts['JS_PROP_TMASK'] | consts['JS_PROP_WRITABLE']}",
                f"cmp edx, {consts['JS_PROP_WRITABLE']}",
                "jne interp_slow",
            ]
            if prefix_rc
            else [
                f"mov rcx, QWORD PTR [r8+{obj_shape_off}]",
                f"mov edx, DWORD PTR [rcx+{offs['JSShape.prop']}]",
                "shr edx, 26",
                f"and edx, {consts['JS_PROP_TMASK'] | consts['JS_PROP_WRITABLE']}",
                f"cmp edx, {consts['JS_PROP_WRITABLE']}",
                "jne interp_slow",
            ]
        )
        opt_blocks.append(
            (
                "JS_LinuxDefineArrayEl",
                [
                    "cmp DWORD PTR [r13-40], -1",
                    "jne interp_slow",
                    "cmp DWORD PTR [r13-24], 0",
                    "jne linux_def_array_el_non_int",
                    "mov r8, QWORD PTR [r13-48]",
                    f"cmp WORD PTR [r8+{obj_class_off}], 2",
                    "jne interp_slow",
                    f"test BYTE PTR [r8+{fast_arr_byte}], {fast_arr_mask}",
                    "jz interp_slow",
                    f"test BYTE PTR [r8+{ext_byte}], {ext_mask}",
                    "jz interp_slow",
                    "mov eax, DWORD PTR [r13-32]",
                    f"cmp eax, DWORD PTR [r8+{obj_count_off}]",
                    "jne interp_slow",
                    f"cmp eax, DWORD PTR [r8+{obj_size_off}]",
                    "jae interp_slow",
                    f"mov r10, QWORD PTR [r8+{obj_prop_off}]",
                    "cmp DWORD PTR [r10+8], 0",
                    "jne interp_slow",
                    "cmp DWORD PTR [r10], eax",
                    "jne interp_slow",
                    "cmp eax, 2147483647",
                    "jae interp_slow",
                    *sh_prop_check,
                    f"mov r9, QWORD PTR [r8+{obj_values_off}]",
                    "mov ecx, eax",
                    "shl rcx, 4",
                    "mov r11, QWORD PTR [r13-16]",
                    "mov rdx, QWORD PTR [r13-8]",
                    "mov QWORD PTR [r9+rcx], r11",
                    "mov QWORD PTR [r9+rcx+8], rdx",
                    "inc eax",
                    f"mov DWORD PTR [r8+{obj_count_off}], eax",
                    "mov DWORD PTR [r10], eax",
                    "sub r13, 16",
                    "inc r12",
                    "movzx eax, BYTE PTR [r12]",
                    "jmp QWORD PTR [rdi+rax*8]",
                    "linux_def_array_el_non_int:",
                    "cmp DWORD PTR [r13-24], -7",
                    "jne interp_slow",
                    "mov r8, QWORD PTR [r13-48]",
                    f"cmp WORD PTR [r8+{obj_class_off}], 1",
                    "jne interp_slow",
                    *fast_c_leaf_stub(
                        "linux_def_obj_str", "JS_FastDefineArrayElStrObj", "interp_slow"
                    ),
                ],
            )
        )
        handlers["define_array_el"] = "JS_LinuxDefineArrayEl"

    # 10h. OP_array_from direct return-2 fast leaf (preserving single-spread fusion).
    if handlers.get("array_from", "interp_slow") == "interp_slow":
        opt_blocks.append(
            (
                "JS_LinuxArrayFrom",
                fast_c_leaf_stub("linux_array_from", "JS_FastArrayFromDirect", "interp_slow"),
            )
        )
        handlers["array_from"] = "JS_LinuxArrayFrom"

    # 10i. OP_delete fast-resume C leaf for JS_CLASS_OBJECT + int key (prop_delete).
    if handlers.get("delete", "interp_slow") == "interp_slow":
        opt_blocks.append(
            (
                "JS_LinuxDelete",
                fast_c_leaf_stub("linux_delete", "JS_FastDelete", "interp_slow"),
            )
        )
        handlers["delete"] = "JS_LinuxDelete"

    return extra_blocks, opt_blocks


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--layout", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--property-ic", action="store_true")
    ap.add_argument("--sysv-bridges", action="store_true")
    ap.add_argument("--shared-entry", action="store_true")
    ap.add_argument(
        "--allow-existing", action="store_true", help="Regenerate a CMake-owned output directory"
    )
    ap.add_argument("--numeric-compare", action="store_true")
    ap.add_argument("--disable-global-bindings", action="store_true")
    a = ap.parse_args()
    source, layout_path, output = [p.resolve() for p in (a.source, a.layout, a.output)]
    output.mkdir(parents=True, exist_ok=a.allow_existing)
    sys.path.insert(0, str(source / "tools"))
    from x86.common.paths_x86 import activate_tools

    activate_tools()
    spec = importlib.util.spec_from_file_location(
        "linux_shared_vm_generator", source / "tools/x86/common/codegen/generate-register.py"
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    layout = json.loads(layout_path.read_text())
    cet = layout["compiler_features"]["cet"]
    native_c_invoke = a.sysv_bridges and a.shared_entry
    global_enabled = native_c_invoke and not a.disable_global_bindings

    def render(stream):
        # Reuse the accepted stack kernel, while keeping existing worker
        # placement independent of this optional noncalling continuation.
        stack_insert_blocks = []
        if native_c_invoke:
            rows = stream["short_code"]
            first = rows.index("interp_insert3:")
            kernel = rows[first + 1 :]
            if kernel[:2] != [
                "test BYTE PTR [rip+JS_FrameSlowDirectData], 32",
                "jnz interp_slow",
            ] or kernel[-2:] != ["movzx eax, BYTE PTR [r12]", "jmp QWORD PTR [rdi+rax*8]"]:
                raise ValueError("Review shared native insert3 kernel")
            stream["short_code"] = rows[:first]
            kernel = [
                row.replace("interp_insert3_copy", "linux_stack_insert_copy") for row in kernel
            ]
            kernel[1] = "jnz linux_stack_insert_fallback"
            kernel += [
                "linux_stack_insert_fallback:",
                "lea rax, [rip+JS_FramePublishDirtyTable]",
                "cmp rdi, rax",
                "je dirty_interp_slow",
                "jmp interp_slow",
            ]
            stack_insert_blocks = [("JS_LinuxStackInsert", kernel)]
            stream["handlers"]["insert3"] = "JS_LinuxStackInsert"
        root = "qjs_linux_vm_enter_private"
        if native_c_invoke:
            text = "\n".join(stream["code"])
            original = "call JS_FrameInterpHostDispatch\ntest eax, eax\njnz interp_host_exception\nmovdqu xmm0, XMMWORD PTR [rbx+40]"
            if text.count(original) != 1:
                raise ValueError("Review the shared host result ownership continuation")
            stream["code"] = text.replace(original, original.rsplit("\n", 1)[0], 1).splitlines()
            text = "\n".join(stream["code"])
            old = "call JS_FrameInterpSlow\ntest eax, eax\njz interp_reload"
            if text.count(old) != 1:
                raise ValueError("Review native-window lifetime at the slow/new-frame transition")
            stream["code"] = text.replace(
                old,
                "call JS_FrameInterpSlow\nmov QWORD PTR [rbx+96], 0\ntest eax, eax\njz interp_reload",
                1,
            ).splitlines()
        js_call_blocks, js_call_globals, js_call_contract = [], [], None
        if a.sysv_bridges:
            from js_calls import append as append_js_calls

            js_call_blocks, js_call_globals, js_call_contract = append_js_calls(
                source, stream, layout
            )
        forward_blocks, forward_leaves, forward_globals, forward_contract = [], [], [], None
        if a.sysv_bridges:
            from forwarding import append as append_forwarding

            forward_blocks, forward_leaves, forward_globals, forward_contract = append_forwarding(
                source, stream, layout
            )
        construct_blocks, construct_contract = [], None
        if a.sysv_bridges and a.shared_entry:
            from constructors import append as append_constructors

            construct_blocks, construct_contract = append_constructors(
                source, stream, layout, forward_blocks
            )
        leaf_blocks, leaf_globals, leaf_contract = [], [], None
        if a.sysv_bridges:
            from vm_leaves import append as append_vm_leaves

            leaf_blocks, leaf_globals, leaf_contract = append_vm_leaves(
                source, output, stream, layout, a.property_ic
            )
        native_entries = None
        if a.sysv_bridges and a.shared_entry:
            from native_entries import generate as generate_native_entries

            ids = {name: index for index, name in enumerate(stream["opcodes"])}
            native_entries = generate_native_entries(source, output, layout, ids)
        blocks = (
            [
                ("JS_FrameInterpPropertyCold", stream["cold_code"]),
                ("JS_FrameInterpShortBig", stream["short_code"]),
                ("JS_FrameInterpCallMeta", stream["call_code"]),
                ("JS_FrameInterpPrimitiveEq", stream["eq_code"]),
            ]
            + js_call_blocks
            + forward_blocks
            + construct_blocks
            + leaf_blocks
        )
        handlers = dict(stream["handlers"])
        string_blocks, string_globals, string_contract = [], [], None
        if a.sysv_bridges:
            from string_vm import append as append_strings

            string_blocks, string_globals, string_contract = append_strings(source, stream, layout)
            blocks += string_blocks
        array_blocks, array_globals, array_contract = [], [], None
        if a.sysv_bridges:
            from array_vm import append as append_arrays

            array_blocks, array_globals, array_contract = append_arrays(source, stream, layout)
            blocks += array_blocks
        native_admission = a.sysv_bridges
        if native_admission:
            from admission import vm_block

            blocks.append(("JS_FrameLinuxRegExpOpcode", vm_block()))
            handlers["regexp"] = "JS_FrameLinuxRegExpOpcode"
            blocks.append(
                (
                    "JS_FrameLinuxSetNameOpcode",
                    [
                        s.replace("JS_FrameInterpRegExp", "JS_FrameLinuxSetNameStep")
                        for s in vm_block()
                    ],
                )
            )
            handlers["set_name"] = "JS_FrameLinuxSetNameOpcode"
        global_vm = []
        if a.property_ic and a.sysv_bridges and not global_enabled:
            from x86.common.codegen.property_ic_native import global_cell_probe

            for opcode in ("get_var", "get_var_undef"):
                name = "JS_FrameLinuxGlobal_" + opcode
                rows = global_cell_probe(
                    layout,
                    "linux_global_" + opcode,
                    "interp_" + opcode + "_ready",
                    "interp_slow",
                    measured_tail=True,
                )
                blocks.append((name, rows + ["jmp interp_" + opcode]))
                handlers[opcode] = name
                global_vm.append(name)
        ic_contracts = []
        if a.property_ic:
            if not layout["property_ic"]:
                raise ValueError("Native IC requires the actual property-IC core overlay")
            from x86.common.codegen.property_ic_native import blocks as property_blocks

            generation = dict(aliases=["M"], msvc=False, diagnostics=False)
            extra, _, _, ic_contracts = property_blocks(None, layout, generation)
            blocks += extra
            for kind, name in enumerate(("get_field", "get_field2", "put_field"), 1):
                handlers[name] = "JS_FrameOwnBytecodeM" + str(kind)
        argument_blocks, argument_contract = [], None
        if native_c_invoke:
            from arguments import append as append_arguments

            argument_blocks, argument_contract = append_arguments(
                source, output, stream, blocks, handlers, forward_leaves, layout
            )
            blocks += argument_blocks
        null_blocks, null_contract = [], None
        if native_c_invoke:
            from null_proto import append as append_null_proto

            null_blocks, null_contract = append_null_proto(source, output, blocks, layout)
            blocks += null_blocks
        iterator_contract = None
        if native_c_invoke:
            from iterators import append as append_iterators

            iterator_blocks, iterator_contract = append_iterators(source, output, stream, handlers)
            blocks += iterator_blocks
        varargs_contract = None
        if native_c_invoke:
            from varargs_native import append as append_varargs

            varargs_blocks, varargs_contract = append_varargs(
                source, output, stream, handlers, layout
            )
            blocks += varargs_blocks
        literal_contract = None
        if native_c_invoke:
            from literal_shapes import append as append_literals

            literal_blocks, literal_contract = append_literals(
                source, output, stream, blocks, handlers, layout, leaf_contract
            )
            blocks += literal_blocks
        indexed_contract = None
        if native_c_invoke:
            from indexed_ops import append as append_indexed

            indexed_blocks, indexed_contract = append_indexed(
                source, output, stream, handlers, layout
            )
            blocks += indexed_blocks
        property_contract = None
        property_globals = []
        property_blocks_ = []
        if native_c_invoke and a.property_ic:
            from property_family import append as append_properties

            property_blocks_, property_globals, property_contract = append_properties(
                source,
                output,
                stream,
                blocks,
                handlers,
                forward_leaves,
                layout,
                shared_global=global_enabled,
            )
            blocks += property_blocks_
        comparison_contract = None
        comparison_blocks = []
        if native_c_invoke:
            from comparisons import append as append_comparisons

            comparison_blocks, comparison_contract = append_comparisons(
                source, output, stream, blocks, layout
            )
            blocks += comparison_blocks
        numeric_blocks, numeric_contract = [], None
        if native_c_invoke:
            from numeric import append as append_numeric

            numeric_blocks, numeric_contract = append_numeric(
                source, output, stream, blocks, layout
            )
            blocks += numeric_blocks
        global_blocks, global_contract = [], None
        if global_enabled:
            from global_bindings import append as append_global_bindings

            global_blocks, global_contract = append_global_bindings(
                source, output, stream, handlers, layout
            )
        slot_blocks, slot_contract = [], None
        if native_c_invoke:
            from slot_store import append as append_slots

            slot_blocks, slot_contract = append_slots(source, stream, layout)
            blocks += slot_blocks
        hybrid_blocks, hybrid_leaves = [], []
        extra_fast_blocks, opt_fast_blocks = [], []
        if native_c_invoke:
            hybrid_blocks, hybrid_leaves = apply_hybrid_gc_native(stream, handlers, layout)
            blocks += hybrid_blocks
            forward_leaves += hybrid_leaves
            extra_fast_blocks, opt_fast_blocks = apply_regression_fast_paths(
                stream, handlers, layout, slot_blocks
            )
            blocks += opt_fast_blocks
        opt_block_names = (
            {n for n, _ in opt_fast_blocks}
            | {"dirty_" + n for n, _ in opt_fast_blocks}
            | {"JS_FrameLinuxNullProtoOpcode", "dirty_JS_FrameLinuxNullProtoOpcode"}
        )
        if a.sysv_bridges and a.shared_entry and native_c_invoke:
            cold_code = stream["cold_code"]
            cc_idx = cold_code.index("interp_property_slow_call_constructor:")
            cc_end = cold_code.index("jmp interp_exit", cc_idx)
            cc_window = cold_code[cc_idx : cc_end + 1]
            if cc_window[-2:] != ["mov r13, QWORD PTR [rbx+24]", "jmp interp_exit"]:
                raise ValueError("Review interp_property_slow_call_constructor layout")
            jz_idx = cc_window.index("jz interp_reload")
            cc_window[jz_idx + 1 : jz_idx + 1] = [
                "cmp eax, 2",
                "je interp_fast_resume_call_constructor",
            ]
            cc_window += [
                "interp_fast_resume_call_constructor:",
                "mov r12, QWORD PTR [rbx+16]",
                "mov r13, QWORD PTR [rbx+24]",
                "movzx eax, BYTE PTR [r12]",
                "jmp QWORD PTR [rdi+rax*8]",
            ]
            cold_code[cc_idx : cc_end + 1] = cc_window
        publication = None
        publish_blocks, publish_proxies = [], []
        if native_c_invoke:
            from publication import generate as generate_publication

            publish_blocks, publish_proxies, publication = generate_publication(
                source,
                output,
                stream,
                blocks,
                handlers,
                forward_leaves,
                layout,
                dirty_stats_banks=comparison_contract["dirty_stats_banks"]
                if comparison_contract
                else None,
                shared_blocks=global_blocks + stack_insert_blocks + extra_fast_blocks,
            )
            blocks += publish_blocks
        blocks += global_blocks + stack_insert_blocks + extra_fast_blocks
        returning = forward_leaves + publish_proxies
        defined = {
            "JS_FrameInterp",
            "JS_FrameInterpHostDispatch",
            *(["js_hybrid_drop_string1"] if hybrid_leaves else []),
            *(name for name, _ in blocks + returning),
        }
        for rows in [stream["code"], *(rows for _, rows in blocks + returning)]:
            defined.update(m[1] for row in rows if (m := re.match(r"^(\w+):", row)))
        helpers = set()
        for rows in [stream["code"], *(rows for _, rows in blocks + returning)]:
            for row in rows:
                match = re.fullmatch(r"(?:call|jmp|j\w+) (\w+)", row)
                if match and match[1] not in defined:
                    helpers.add(match[1])
        helpers.update(("JS_FrameInterpHostDirect", "JS_FrameInterpHost"))
        if native_c_invoke:
            helpers.add("JS_LinuxHostExtraFast")
        if native_c_invoke:
            helpers.add("JS_LinuxCInvokeInit")
        if any(not name.startswith("JS_") for name in helpers):
            raise ValueError(
                "Unresolved VM labels must never be treated as C helpers: " + repr(sorted(helpers))
            )
        mapping = {name: "qjs_linux_bridge_" + name for name in helpers}
        mapping["JS_FrameInterp"] = root
        mapping["JS_FrameInterpHostDispatch"] = "qjs_linux_vm_host_dispatch_private"
        pattern = re.compile(
            r"\b(?:" + "|".join(map(re.escape, sorted(mapping, key=len, reverse=True))) + r")\b"
        )

        def rewrite(row):
            return pattern.sub(lambda m: mapping[m[0]], row)

        destinations = {
            handlers.get(stream["opcodes"][i], "interp_slow")
            if i < len(stream["opcodes"])
            else "interp_slow"
            for i in range(256)
        }
        if publication:
            destinations.update(
                publication["clean_destinations"] + publication["dirty_destinations"]
            )
        if not destinations <= defined:
            raise ValueError("Undefined indirect dispatch destination")

        def body(rows, allow_slot_getenv=False):
            result = []
            for row in rows:
                if (
                    row.startswith(("jmp ", "call "))
                    and not re.fullmatch(r"(?:jmp|call) \w+", row)
                    and not (allow_slot_getenv and row == "call getenv@PLT")
                    and row not in ("jmp QWORD PTR [rdi+rax*8]", "jmp QWORD PTR [rdi+rcx*8]")
                ):
                    raise ValueError("Review new indirect VM transfer before CET admission: " + row)
                result.append(rewrite(row))
                if cet & 1 and row.endswith(":") and row[:-1] in destinations:
                    result.append("endbr64")
            return result

        lines = [
            "/* Generated real Linux ELF; development VM foundation. */",
            ".intel_syntax noprefix",
            *([".hidden qjs_native_array_iterator_next_fn"] if opt_fast_blocks else []),
            '.section .text.qjs_linux_vm,"ax",@progbits',
            ".p2align 12" if (hybrid_blocks or publication) else ".p2align 4",
            *([".fill 16, 1, 0x90"] if (hybrid_blocks or publication) else []),
            ".globl " + root,
            ".hidden " + root,
            ".type " + root + ",@function",
            root + ":",
            ".cfi_startproc",
            "endbr64",
        ]
        cfa = 8
        for reg in stream["saved_registers"]:
            lines += ["push " + reg, ".cfi_adjust_cfa_offset 8"]
            cfa += 8
            lines += [".cfi_offset " + reg + ", -" + str(cfa)]
        if native_c_invoke:
            # The inherited stream owns scratch32..63. The canonical anchor
            # leases0..23 and the TLS cache leases64..71; check operand widths
            # as well as their starts, and reject unreviewed dynamic addressing.
            for rows in [stream["code"], *(rows for _, rows in blocks)]:
                for row in rows:
                    # Shared compound quota guard computes a lower address;
                    # LEA neither accesses scratch nor aliases the TLS anchor.
                    if row == "lea r11, [rsp-272]":
                        continue
                    # Exact16byte old-value lease32..47 is consumed by the
                    # existing typed free helper;it cannot alias anchor/TLS.
                    if row == "lea r8, [rsp+32]":
                        continue
                    for operand in re.finditer(r"\[[^\]]*\brsp\b[^\]]*\]", row):
                        memory = re.fullmatch(r"\[rsp\+(\d+)\]", operand[0])
                        width = re.search(
                            r"\b(XMMWORD|QWORD|DWORD|WORD|BYTE) PTR $", row[: operand.start()]
                        )
                        if not memory or not width:
                            raise ValueError("Review new VM stack addressing: " + row)
                        start = int(memory[1])
                        size = dict(XMMWORD=16, QWORD=8, DWORD=4, WORD=2, BYTE=1)[width[1]]
                        if not 32 <= start < start + size <= 64:
                            raise ValueError(
                                "Shared VM overlaps native C activation scratch: " + row
                            )
        lines += ["sub rsp, 72", ".cfi_adjust_cfa_offset 72"]
        if native_c_invoke:
            lines += ["mov QWORD PTR [rsp+64], 0"]
        lines += ["mov rbx, " + ("rdi" if a.sysv_bridges else "rcx")]
        if native_c_invoke:
            lines += ["mov QWORD PTR [rbx+96], 0"]
        lines += ["jmp " + publication["entry"]] if publication else ["lea rdi, [rip+interp_table]"]
        lines += body(stream["code"])
        if native_c_invoke:
            lines += [
                "mov r10, QWORD PTR [rsp+64]",
                "cmp r10, 1",
                "jbe qjs_linux_scope_restored",
                "mov r11, QWORD PTR [rsp]",
                "mov QWORD PTR [r10], r11",
                "qjs_linux_scope_restored:",
            ]
        lines += ["add rsp, 72", ".cfi_adjust_cfa_offset -72"]
        for reg in reversed(stream["saved_registers"]):
            lines += ["pop " + reg, ".cfi_restore " + reg, ".cfi_adjust_cfa_offset -8"]
        lines += ["ret", ".cfi_endproc", ".size " + root + ", .-" + root]
        # Cold blocks are JMP continuations inside the live VM activation.
        # Each FDE describes that same CFA and saved-register state.
        for name, rows in blocks:
            section = (
                ".qjs_linux_slots"
                if name in ("JS_LinuxSlotCold", "dirty_JS_LinuxSlotCold")
                else (
                    ".qjs_linux_stack"
                    if name == "JS_LinuxStackInsert"
                    else (
                        ".text.qjs_linux_ic_ext"
                        if name.endswith("Ext")
                        else (
                            ".qjs_linux_opt" if name in opt_block_names else ".text.qjs_linux_cold"
                        )
                    )
                )
            )
            align_lines = [".p2align 4"]
            if name == "JS_FrameLinuxPublishDirtyVM":
                align_lines = [".p2align 12", ".fill 1040, 1, 0x90"]
            elif name in (
                "JS_FrameOwnBytecodeM1",
                "JS_FrameOwnBytecodeM2",
                "JS_FrameBorrowedField",
                "dirty_JS_FrameOwnBytecodeM1",
                "dirty_JS_FrameOwnBytecodeM2",
                "dirty_JS_FrameBorrowedField",
            ):
                align_lines = [".p2align 6", ".fill 16, 1, 0x90"]
            elif name in (
                "JS_FrameOwnBytecodeM3",
                "dirty_JS_FrameOwnBytecodeM3",
                "JS_LinuxBorrowedLoc01ArrayGet",
                "dirty_JS_LinuxBorrowedLoc01ArrayGet",
            ):
                align_lines = [".p2align 6"]
            lines += [
                ".section " + section + ',"ax",@progbits',
                *align_lines,
                ".hidden " + name,
                ".type " + name + ",@function",
                name + ":",
                ".cfi_startproc simple",
                ".cfi_def_cfa rsp, 144",
                ".cfi_offset rip, -8",
            ]
            offset = 16
            for reg in stream["saved_registers"]:
                lines += [".cfi_offset " + reg + ", -" + str(offset)]
                offset += 8
            if cet & 1 and name in destinations:
                lines += ["endbr64"]
            lines += body(
                rows, allow_slot_getenv=name in ("JS_LinuxSlotCold", "dirty_JS_LinuxSlotCold")
            )
            lines += [".cfi_endproc", ".size " + name + ", .-" + name]
        # Returning probes have a real CALL return address and their own32-byte
        # incoming scratch reservation in ForwardEnter. Cold JMP continuations
        # above retain the live VM CFA; these leaf functions use ordinary CFA8.
        for name, rows in returning:
            section = (
                ".text.qjs_linux_publish_proxy"
                if name in {n for n, _ in publish_proxies}
                else ".text.qjs_linux_forward"
            )
            lines += [
                ".section " + section + ',"ax",@progbits',
                ".p2align 4",
                ".hidden " + name,
                ".type " + name + ",@function",
                name + ":",
                ".cfi_startproc",
                "endbr64",
                *body(rows),
                ".cfi_endproc",
                ".size " + name + ", .-" + name,
            ]
        host = mapping["JS_FrameInterpHostDispatch"]
        lines += [
            '.section .text.qjs_linux_host,"ax",@progbits',
            ".p2align 4",
            ".hidden " + host,
            ".type " + host + ",@function",
            host + ":",
            ".cfi_startproc",
            "cmp BYTE PTR [rcx+161], 0",
            "je qjs_linux_host_legacy",
            "cmp QWORD PTR [rdx-8], -1",
            "jne qjs_linux_host_legacy",
            "mov rax, QWORD PTR [rdx-16]",
            "cmp WORD PTR [rax+" + str(layout["offsets"]["JSObject.class_id"]) + "], 12",
            *(
                [
                    "je qjs_linux_host_c_func",
                    "cmp WORD PTR [rax+" + str(layout["offsets"]["JSObject.class_id"]) + "], 14",
                    "je " + mapping["JS_LinuxHostExtraFast"],
                    "jmp qjs_linux_host_legacy",
                    "qjs_linux_host_c_func:",
                ]
                if native_c_invoke
                else ["jne qjs_linux_host_legacy"]
            ),
            "cmp BYTE PTR [rax+" + str(layout["offsets"]["JSObject.u.cfunc.cproto"]) + "], 1",
            *(
                [
                    "jbe qjs_linux_host_c_ready",
                    "cmp BYTE PTR [rax+"
                    + str(layout["offsets"]["JSObject.u.cfunc.cproto"])
                    + "], 6",
                    "je qjs_linux_host_c_ready",
                    "cmp BYTE PTR [rax+"
                    + str(layout["offsets"]["JSObject.u.cfunc.cproto"])
                    + "], 7",
                    "je qjs_linux_host_c_ready",
                    "cmp BYTE PTR [rax+"
                    + str(layout["offsets"]["JSObject.u.cfunc.cproto"])
                    + "], 4",
                    "je " + mapping["JS_LinuxHostExtraFast"],
                    "jmp qjs_linux_host_legacy",
                    "qjs_linux_host_c_ready:",
                ]
                if native_c_invoke
                else ["ja qjs_linux_host_legacy"]
            ),
            "jmp "
            + (
                "qjs_linux_c_invoke_private"
                if native_c_invoke
                else mapping["JS_FrameInterpHostDirect"]
            ),
            "qjs_linux_host_legacy:",
            "jmp " + mapping["JS_FrameInterpHost"],
            ".cfi_endproc",
            ".size " + host + ", .-" + host,
            '.section .data.rel.ro.local.qjs_linux_dispatch,"aw",@progbits',
            ".p2align 3",
            "interp_table:",
        ]
        for index in range(256):
            dest = (
                handlers.get(stream["opcodes"][index], "interp_slow")
                if index < len(stream["opcodes"])
                else "interp_slow"
            )
            lines += [".quad " + rewrite(dest)]
        lines += [".quad 0, 3"]
        if publication:
            for name, targets in (
                (publication["clean_table"], publication["clean_destinations"]),
                (publication["dirty_table"], publication["dirty_destinations"]),
            ):
                lines += [
                    '.section .data.rel.ro.local.qjs_linux_publish,"aw",@progbits',
                    ".p2align 3",
                    ".hidden " + name,
                    ".type " + name + ",@object",
                    name + ":",
                ]
                lines += [".quad " + rewrite(target) for target in targets]
                lines += [".quad 0, 3", ".size " + name + ",.-" + name]
        if native_c_invoke:
            from c_invoke import render as render_c_invoke

            lines += render_c_invoke(source, layout, mapping)
        if comparison_contract:
            from comparisons import render_native as render_comparison_native

            lines += render_comparison_native(source, layout)
        if numeric_contract:
            from numeric import render_native as render_numeric_native

            lines += render_numeric_native(source, layout)
        if indexed_contract:
            from indexed_ops import render_native as render_indexed_native

            lines += render_indexed_native(source, layout)
        if global_contract:
            from global_bindings import render_native as render_global_bindings

            lines += render_global_bindings()
        if indexed_contract and literal_contract and iterator_contract:
            from indexed_ops import render_slow_selector

            lines += render_slow_selector(
                {name: index for index, name in enumerate(stream["opcodes"])}
            )
            indexed_contract["unified_slow_selector"] = dict(
                entry="JS_LinuxUnifiedSlowSelect",
                mode_owner="JS_FrameSlowDirectData",
                disabled_or_observed="original selector",
                target="complete JS_FrameVarargsSlow",
                frame_growth=0,
                state_growth=0,
            )
            (output / "INDEXED-VM.json").write_text(json.dumps(indexed_contract, indent=2) + "\n")
        if slot_contract:
            from slot_store import readonly as slot_readonly

            lines += slot_readonly()
        from x86.common.codegen.cvm_fast_native import emit_linux_elf as emit_cvm_fast_linux

        lines += emit_cvm_fast_linux(
            source, layout, bool(layout.get("property_ic")), cet=bool(cet & 1)
        )
        lines += [*property_note(cet), '.section .note.GNU-stack,"",@progbits']
        for target in sorted(mapping.values()):
            if target.startswith("qjs_linux_bridge_"):
                lines.insert(2, ".hidden " + target)
        for target in (
            string_globals
            + array_globals
            + js_call_globals
            + forward_globals
            + leaf_globals
            + property_globals
            + (["JS_FramePublishControl"] if publication else [])
            + (
                [
                    "JS_FrameArgumentsMode",
                    "JS_FrameArgumentsStats",
                    "JS_FrameArgumentsAccessStats",
                    "JS_FrameArgumentsForwardStats",
                    "JS_LinuxArgumentsLengthControl",
                ]
                if argument_contract
                else []
            )
            + (
                ["qjs_linux_core_js_function_apply", "JS_FrameApplyForwardStats"]
                if varargs_contract
                else []
            )
            + (
                ["JS_FrameOrdinaryLiteralMode", "JS_FrameOrdinaryLiteralStats"]
                if literal_contract
                else []
            )
            + (["JS_FrameSlowDirectData"] if indexed_contract else [])
            + (["js_hybrid_drop_string1"] if hybrid_leaves else [])
        ):
            lines.insert(2, ".hidden " + target)
        for target in comparison_contract["globals"] if comparison_contract else []:
            lines.insert(2, ".hidden " + target)
        text = "\n".join(lines) + "\n"
        (output / "quickjs-linux-vm.S").write_text(text)
        record = dict(
            status="generated-development-ELF-VM-instruction-stream",
            handlers=len(handlers),
            helpers=sorted(helpers),
            helper_mapping={n: mapping[n] for n in sorted(helpers)},
            private_entry=root,
            layout_sha256=hashlib.sha256(layout_path.read_bytes()).hexdigest(),
            entry_protocol="SysV" if a.sysv_bridges else "development-ms-abi",
            shared_entry=a.shared_entry,
            compiler_cet=cet,
            native_c_invoke=native_c_invoke,
            host_result_protocol="XMM0 with exception spill" if native_c_invoke else "state-result",
            native_c_scope="activation-owned blocked anchor; coherent only inside checked C calls"
            if native_c_invoke
            else None,
            extra_native_functions=[
                "qjs_linux_c_invoke_private",
                "qjs_linux_numeric_invoke_private",
                "qjs_linux_dense_pop_private",
                "qjs_linux_dense_push_private",
                "qjs_linux_math_imul_private",
                "qjs_linux_math_minmax_private",
                "qjs_linux_builtin_prepare_private",
                "qjs_linux_builtin_window_private",
                "qjs_linux_builtin_stack_private",
            ]
            + [name for name, _ in publish_proxies]
            + ([comparison_contract["sysv_leaf"]] if comparison_contract else [])
            + (["JS_FrameBigIntRelease"] if numeric_contract else [])
            + (["JS_LinuxFastArrayOwnGet"] if indexed_contract else [])
            if native_c_invoke
            else [],
            native_builtin_view=dict(
                bytes=128,
                window_owner=96,
                window_marker=63,
                modes=[
                    "lifetime-window",
                    "disabled",
                    "C-stack",
                    "transient-arena",
                    "geometry-recheck",
                ],
                publication="typed SF/TLS/coherent anchor; charged window/transient ownership",
                private_nonvolatile_resaves=0,
            )
            if native_c_invoke
            else None,
            native_admission=native_admission,
            native_strings=a.sysv_bridges,
            string_contract=string_contract,
            native_arrays=a.sysv_bridges,
            array_contract=array_contract,
            native_js_calls=a.sysv_bridges,
            js_call_contract=js_call_contract,
            native_forwarding=a.sysv_bridges,
            forwarding_contract=forward_contract,
            native_entries=native_entries,
            native_vm_leaves=leaf_contract,
            native_construct=construct_contract,
            native_publication=publication,
            native_arguments=argument_contract,
            native_null_proto=null_contract,
            native_iterators=iterator_contract,
            native_varargs=varargs_contract,
            native_literals=literal_contract,
            native_indexed=indexed_contract,
            native_properties=property_contract,
            native_comparisons=comparison_contract,
            native_stack_insert=dict(
                function="JS_LinuxStackInsert",
                section=".qjs_linux_stack",
                shared_publication_token=True,
                fallback="incoming Clean/Dirty C owner",
                frame_growth=0,
                state_growth=0,
            )
            if native_c_invoke
            else None,
            native_slots=slot_contract,
            native_numeric=numeric_contract,
            native_global_bindings=global_contract,
            returning_forward_functions=[name for name, _ in forward_leaves],
            native_global_cells=dict(
                bytecode_ic=layout["offsets"]["JSFunctionBytecode.property_ic"],
                runtime_mode=layout["offsets"]["JSRuntime.property_ic_mode"],
                map=layout["offsets"]["JSPropertyIC.map"],
            )
            if a.property_ic and a.sysv_bridges
            else None,
            extra_vm_functions=(
                ["JS_FrameLinuxRegExpOpcode", "JS_FrameLinuxSetNameOpcode"]
                if native_admission
                else []
            )
            + global_vm
            + [
                name
                for name, _ in string_blocks
                + array_blocks
                + js_call_blocks
                + forward_blocks
                + construct_blocks
                + leaf_blocks
                + argument_blocks
                + null_blocks
                + property_blocks_
                + comparison_blocks
                + numeric_blocks
                + publish_blocks
                + global_blocks
                + stack_insert_blocks
                + extra_fast_blocks
                + slot_blocks
                + hybrid_blocks
            ],
            direct_only_vm_functions=[
                name
                for name, _ in string_blocks
                + array_blocks
                + js_call_blocks
                + forward_blocks
                + construct_blocks
                + leaf_blocks
                + argument_blocks
                + null_blocks
                + property_blocks_
                + comparison_blocks
                + numeric_blocks
                + publish_blocks
                + global_blocks
                + stack_insert_blocks
                + extra_fast_blocks
                + slot_blocks
                + hybrid_blocks
                if name not in destinations
            ],
            indirect_destinations=sorted(rewrite(name) for name in destinations),
            helper_protocol="audited-sysv-assembly" if a.sysv_bridges else "typed-ms-abi-C",
            property_ic=a.property_ic,
            property_ic_contracts=ic_contracts,
            numeric_compare=a.numeric_compare,
            assembly_sha256=hashlib.sha256(text.encode()).hexdigest(),
            scope="Register VM development stage, supplements not ported; private bridges still need compilation and runtime proof",
        )
        (output / "VM.json").write_text(json.dumps(record, indent=2) + "\n")
        print(
            "LINUX ELF VM STREAM", record["handlers"], "handlers;", len(helpers), "C bridge targets"
        )

    module.generate(
        source,
        output,
        internal_entry=True,
        foundation_only=True,
        layout_override=layout,
        instruction_stream=render,
        numeric_compare=a.numeric_compare,
        linux_borrowed_field=a.property_ic and a.sysv_bridges and a.shared_entry,
        linux_stack_insert=native_c_invoke,
        linux_reference_stores=native_c_invoke,
    )


if __name__ == "__main__":
    main()
