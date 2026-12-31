"""Native .call admission/primitive leaves; the retained H C unit is unchanged."""

# Shared source/tool/artifact addressing for the x86 backend package.
import sys as _frame_sys
from pathlib import Path as _FramePath

_frame_tools_root = str(_FramePath(__file__).resolve().parents[3])
if _frame_tools_root not in _frame_sys.path:
    _frame_sys.path.insert(0, _frame_tools_root)
from x86.common.paths_x86 import (
    activate_tools as _frame_activate_tools,
    tool_path as _frame_tool_path,
    source_file as _frame_source_file,
    source_text as _frame_source_text,
    generated_file as _frame_generated_file,
    project_root as _frame_project_root,
    build_file as _frame_build_file,
)

_frame_activate_tools()
from x86.common.build_tools import source_digest, find_objdump
from native_abi import current_or_load as load_layout, source_abi
from pathlib import Path
import hashlib, importlib.util, json, re, struct, subprocess, time

sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()


def module(source, name):
    sp = importlib.util.spec_from_file_location(
        "forward_native_" + name.replace("-", "_"), _frame_tool_path(name + ".py")
    )
    m = importlib.util.module_from_spec(sp)
    sp.loader.exec_module(m)
    return m


def lines(source, diagnostics, layout_override=None):
    fields = (layout_override if layout_override is not None else load_layout(source))["offsets"]
    forward = fields["JSFunctionBytecode.pc2line_len"] + 7
    kind = fields["JSFunctionBytecode.byte_code_buf"] - 1
    ids = module(source, "leaf-entry").checked_opcodes(source)
    old = "JS_FrameVarargsForwardTry"
    # Ordinary one-argument Win64 leaf ABI: no native RSP/nonvolatile write.
    # Incoming home space at rsp8/rsp16 is private scratch. The VM's saved
    # fallback/argc at caller rsp32/rsp40 remain outside that home space.
    g = [
        "lea r9, [rip+JS_FrameCallForwardNativeControl]",
        "cmp BYTE PTR [r9], 1",
        "jne native_probe_control",
        "mov r9, QWORD PTR [rcx]",
        "mov r9, QWORD PTR [r9+80]",
        f"movzx eax, BYTE PTR [r9+{forward}]",
        "cmp eax, 1",
        "je native_probe_warm",
        "cmp eax, 5",
        "jne " + old,
        "native_probe_warm:",
        "mov r9, QWORD PTR [rcx+16]",
        "movzx eax, BYTE PTR [r9]",
        f"cmp eax, {ids['call_method']}",
        "je native_probe_method",
        f"cmp eax, {ids['tail_call_method']}",
        "jne " + old,
        "native_probe_method:",
        "movzx r11d, WORD PTR [r9+1]",
        # Original method argc+2 must fit the 15-bit pending operand count.
        "cmp r11d, 32765",
        "ja " + old,
        "mov r8, r11",
        "shl r8, 4",
        "neg r8",
        "add r8, QWORD PTR [rcx+24]",
        "cmp DWORD PTR [r8-24], -1",
        "jne native_probe_reject",
        "mov rdx, QWORD PTR [r8-32]",
        f"cmp WORD PTR [rdx+{fields['JSObject.class_id']}], 13",
        "je native_probe_js",
        # A genuine nested .call wrapper is itself a C function. Keep the
        # complete H normalizer for every C target; other classes cannot be
        # admitted by it and retain the original native fallback.
        f"cmp WORD PTR [rdx+{fields['JSObject.class_id']}], 12",
        "je " + old,
        "jmp native_probe_reject",
        "native_probe_js:",
        f"mov rdx, QWORD PTR [rdx+{fields['JSObject.u.func.function_bytecode']}]",
        f"cmp BYTE PTR [rdx+{kind}], 2",
        "je native_probe_reject",
        f"test BYTE PTR [rdx+{kind}], 1",
        "je " + old,
        "mov r9, QWORD PTR [rcx]",
        "mov r9, QWORD PTR [r9+80]",
        f"cmp BYTE PTR [r9+{forward}], 1",
        "jne " + old,
        f"mov eax, DWORD PTR [rdx+{fields['JSFunctionBytecode.byte_code_len']}]",
        "cmp eax, 2",
        "je native_probe_shape",
        "cmp eax, 4",
        "jne " + old,
        "native_probe_shape:",
        f"cmp WORD PTR [rdx+{fields['JSFunctionBytecode.var_count']}], 0",
        "jne " + old,
        f"cmp WORD PTR [rdx+{fields['JSFunctionBytecode.var_ref_count']}], 0",
        "jne " + old,
        f"cmp WORD PTR [rdx+{fields['JSFunctionBytecode.closure_var_count']}], 0",
        "jne " + old,
        f"cmp WORD PTR [rdx+{fields['JSFunctionBytecode.stack_size']}], 2",
        "ja " + old,
        f"mov r10, QWORD PTR [rdx+{fields['JSFunctionBytecode.byte_code_buf']}]",
        "cmp eax, 2",
        "je native_probe_constant",
        "mov eax, DWORD PTR [r10]",
        "and eax, 4294902015",
        f"cmp eax, {ids['get_arg0'] | (ids['add'] << 16) | (ids['return'] << 24)}",
        "jne " + old,
        "cmp r11d, 2",
        "jb " + old,
        "cmp DWORD PTR [r8+24], 0",
        "jne " + old,
        "movzx eax, BYTE PTR [r10+1]",
        f"sub eax, {ids['push_minus1']}",
        "cmp eax, 8",
        "ja " + old,
        "dec eax",
        "add eax, DWORD PTR [r8+16]",
        "jo " + old,
        "jmp native_probe_value",
        "native_probe_constant:",
        f"cmp BYTE PTR [r10+1], {ids['return']}",
        "jne " + old,
        "movzx eax, BYTE PTR [r10]",
        f"sub eax, {ids['push_minus1']}",
        "cmp eax, 8",
        "ja " + old,
        "dec eax",
        "native_probe_value:",
        "mov QWORD PTR [rsp+8], rax",
        # Same available-window geometry as H: ordinary owned child plus
        # exactly one80-byte logical native tail, though neither is allocated.
        "xor eax, eax",
        "test r11d, r11d",
        "jz native_probe_actual",
        "lea eax, [r11-1]",
        "native_probe_actual:",
        f"movzx r9d, WORD PTR [rdx+{fields['JSFunctionBytecode.arg_count']}]",
        "cmp eax, r9d",
        "cmovb eax, r9d",
        f"movzx r9d, WORD PTR [rdx+{fields['JSFunctionBytecode.stack_size']}]",
        "add eax, r9d",
        "shl rax, 4",
        "add rax, 208",
        "mov r9, QWORD PTR [rcx+8]",
        "mov r10, QWORD PTR [r9+8]",
        "sub r10, QWORD PTR [r9+16]",
        "cmp rax, r10",
        "ja " + old,
        # Conservative existing leaf reserve. Accepted code performs no C
        # call, allocation, throw or poll handler; every failure retains H.
        "add rax, QWORD PTR [rcx+32]",
        "add rax, 5280",
        "mov r10, rsp",
        "sub r10, rax",
        f"cmp r10, QWORD PTR [rcx+{2312 if diagnostics else 72}]",
        "jb " + old,
        "mov r9, QWORD PTR [rcx]",
        "mov r9, QWORD PTR [r9+80]",
        f"mov r9, QWORD PTR [r9+{fields['JSFunctionBytecode.realm']}]",
        "mov r10, QWORD PTR [r8-16]",
        f"mov r10, QWORD PTR [r10+{fields['JSObject.u.cfunc.realm']}]",
        "cmp r9, r10",
        "jne native_probe_two_realms",
        f"cmp DWORD PTR [r9+{fields['JSContext.interrupt_counter']}], 2",
        "jle " + old,
        "jmp native_probe_commit",
        "native_probe_two_realms:",
        f"cmp DWORD PTR [r9+{fields['JSContext.interrupt_counter']}], 1",
        "jle " + old,
        f"cmp DWORD PTR [r10+{fields['JSContext.interrupt_counter']}], 1",
        "jle " + old,
        "native_probe_commit:",
        # No failure/observer from this point until the old return consumer.
        f"dec DWORD PTR [r9+{fields['JSContext.interrupt_counter']}]",
        f"dec DWORD PTR [r10+{fields['JSContext.interrupt_counter']}]",
        "mov r9, QWORD PTR [rcx]",
        "mov r10, QWORD PTR [rcx+16]",
        "lea eax, [r11+2]",
        f"cmp BYTE PTR [r10], {ids['tail_call_method']}",
        "jne native_probe_not_tail",
        "or eax, 32768",
        "native_probe_not_tail:",
        "mov WORD PTR [r9+126], ax",
        "add r10, 3",
        "mov QWORD PTR [rcx+16], r10",
        "mov QWORD PTR [r9+48], r10",
        "mov r8, QWORD PTR [rcx+24]",
        "mov QWORD PTR [r9+64], r8",
        "mov QWORD PTR [r9+104], r8",
        "mov rax, QWORD PTR [rsp+8]",
        "mov QWORD PTR [rcx+40], rax",
        "mov QWORD PTR [rcx+48], 0",
        "mov eax, 2",
        "ret",
        "native_probe_reject:",
        "xor eax, eax",
        "ret",
        "native_probe_control:",
        "cmp BYTE PTR [r9], 2",
        "je " + old,
        "jmp JS_FrameCallForwardNativeCold",
    ]
    assert ids["push_7"] - ids["push_minus1"] == 8
    return g
