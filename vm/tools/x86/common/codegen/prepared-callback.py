"""Scoped callback wrapper routing and private Win64 prepared entry. MIT."""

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
from native_abi import current as current_abi, source_abi
from abi_layout import constants as abi_constants
import argparse, hashlib, importlib.util, json, re, struct
from pathlib import Path

HERE = Path(__file__).resolve().parent


def module(name, file):
    sp = importlib.util.spec_from_file_location(name, _frame_tool_path(file))
    m = importlib.util.module_from_spec(sp)
    sp.loader.exec_module(m)
    return m


sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()


def append(masm, gas, diagnostics, native_slice):
    # General/public calls keep the accepted f95j path. Only selected original
    # array loop relocations can enter the prepared selector.
    abi_layout = current_abi()
    abi_fields, abi_bits = abi_layout["offsets"], abi_layout["bits"]
    state = 112
    data = 2560 if diagnostics else 288
    committed = 2304 if diagnostics else 64
    limit = 2312 if diagnostics else 72
    shared = 2320 if diagnostics else 80
    exception = 2296 if diagnostics else 160
    owner = 2416 if diagnostics else 96
    checkpoint = 2300 if diagnostics else 164
    fallback = "JS_FrameDispatchInternal"
    select = "JS_FramePreparedCallbackSelect"
    body = "JS_FramePreparedCallbackTrampoline"
    guard = [
        "mov r11, QWORD PTR [rsp+72]",
        "test r11, r11",
        "jz " + fallback,
        "cmp QWORD PTR [r11], rdx",
        "jne " + fallback,
        "cmp QWORD PTR [r8+8], -1",
        "jne " + fallback,
        "mov rax, QWORD PTR [r8]",
        "cmp QWORD PTR [r11+8], rax",
        "jne " + fallback,
        "mov eax, DWORD PTR [rsp+64]",
        "test eax, 4294967293",
        "jnz " + fallback,
        "mov eax, DWORD PTR [r11+48]",
        "cmp DWORD PTR [rsp+48], eax",
        "jne " + fallback,
        "mov QWORD PTR [rsp+8], r11",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSContext.rt']}]",
        "cmp BYTE PTR [JS_FrameSharedCallBypassControl], 1",
        "jne " + fallback,
        f"test BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 5}], 4",
        "jz " + fallback,
        f"cmp BYTE PTR [rax+{abi_fields['JSRuntime.module_normalize_has_attr'] + 3}], 1",
        "jne " + fallback,
        f"movzx r10d, BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 5}]",
        "and r10d, 3",
        "cmp r10d, 1",
        "jne " + fallback,
        f"cmp BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 1}], 1",
        "jne " + fallback,
        f"cmp BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 3}], 1",
        "jne " + fallback,
        f"test BYTE PTR [rax+{abi_bits['JSRuntime.dump_flags'][0][0]}], 128",
        "jnz " + fallback,
        "CALLBACK_TLS_HOST",
        "mov r11, QWORD PTR [rsp+8]",
        "mov r10, QWORD PTR [r10]",
        "cmp QWORD PTR [r11+40], r10",
        "jne " + fallback,
        "test r10, r10",
        "jz " + fallback,
        "cmp DWORD PTR [r10+16], 0",
        "jne " + fallback,
        "mov r10, QWORD PTR [r10+8]",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSContext.rt']}]",
        "cmp QWORD PTR [r10+56], rax",
        "jne " + fallback,
        "mov r10, QWORD PTR [r10+32]",
        "mov rax, QWORD PTR [r11+40]",
        "mov rax, QWORD PTR [rax+8]",
        f"cmp r10, QWORD PTR [rax+{committed}]",
        "jne " + fallback,
        "mov rax, QWORD PTR [r11+24]",
        f"movzx r10d, BYTE PTR [rax+{abi_fields['JSFunctionBytecode.byte_code_buf'] - 1}]",
        "and r10d, 7",
        "cmp r10d, 3",
        "jne " + fallback,
        "cmp QWORD PTR [r11+80], 0",
        "jne " + fallback,
        "cmp QWORD PTR [r11+96], 0",
        "jne " + fallback,
        f"cmp QWORD PTR [r11+{state}], 0",
        "jne " + fallback,
        "mov r10, rsp",
        "sub r10, 4344",
        "sub r10, QWORD PTR [r11+32]",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSContext.rt']}]",
        f"cmp r10, QWORD PTR [rax+{abi_fields['JSRuntime.stack_limit']}]",
        "jb " + fallback,
        f"cmp DWORD PTR [rdx+{abi_fields['JSContext.interrupt_counter']}], 1",
        "jle " + fallback,
        "jmp " + body,
    ]
    code = [
        "sub rsp, 56",
        "callback_scope_alloc:",
        "mov QWORD PTR [rsp+32], rcx",
        "mov r11, QWORD PTR [rsp+64]",
        "mov QWORD PTR [rsp+40], r11",
        f"dec DWORD PTR [rdx+{abi_fields['JSContext.interrupt_counter']}]",
        f"lea r8, [r11+{data}]",
        f"lea r10, [r11+{state}]",
        "movdqu xmm1, XMMWORD PTR [r9]",
        "movdqu XMMWORD PTR [r8+88], xmm1",
        "mov rax, QWORD PTR [rsp+112]",
        "mov QWORD PTR [r8+24], rax",
        "mov rax, QWORD PTR [r10+56]",
        f"mov rax, QWORD PTR [rax+{abi_fields['JSRuntime.current_stack_frame']}]",
        "mov QWORD PTR [r8], rax",
        "mov QWORD PTR [r8+48], 0",
        "mov QWORD PTR [r8+64], 0",
        "mov QWORD PTR [r8+72], 0",
        "mov BYTE PTR [r8+63], 0",
        "mov QWORD PTR [r8+104], 0",
        "mov DWORD PTR [r8+124], 0",
        "mov QWORD PTR [r8+40], 0",
        "mov WORD PTR [r8+56], 0",
        "mov rax, QWORD PTR [r11+24]",
        f"movzx ecx, WORD PTR [rax+{abi_fields['JSFunctionBytecode.arg_count']}]",
        "cmp ecx, DWORD PTR [r11+48]",
        "jbe callback_scope_args_ready",
        # Native loop retains ownership of each actual value through return.
        # Admission excludes parameter writes, arguments/eval and captures.
        "mov rdx, QWORD PTR [rsp+112]",
        "lea r9, [r8+128]",
        "movdqu xmm1, XMMWORD PTR [rdx]",
        "movdqu XMMWORD PTR [r9], xmm1",
        f"movdqu xmm1, XMMWORD PTR [rdx+{abi_layout['sizes']['JSValue']}]",
        "movdqu XMMWORD PTR [r9+16], xmm1",
        "movdqu xmm1, XMMWORD PTR [rdx+32]",
        "movdqu XMMWORD PTR [r9+32], xmm1",
        "cmp DWORD PTR [r11+48], 3",
        "je callback_scope_args_copied",
        "movdqu xmm1, XMMWORD PTR [rdx+48]",
        "movdqu XMMWORD PTR [r9+48], xmm1",
        "callback_scope_args_copied:",
        "mov QWORD PTR [r8+24], r9",
        "callback_scope_args_ready:",
        f"movzx ecx, WORD PTR [rax+{abi_fields['JSFunctionBytecode.var_count']}]",
        "mov r9, QWORD PTR [r8+32]",
        "test ecx, ecx",
        "jz callback_scope_vars_ready",
        "callback_scope_init_vars:",
        "mov QWORD PTR [r9], 0",
        "mov QWORD PTR [r9+8], 3",
        "add r9, 16",
        "dec ecx",
        "jnz callback_scope_init_vars",
        "callback_scope_vars_ready:",
        "mov QWORD PTR [r10], r8",
        "lea rdx, [r11+80]",
        "mov QWORD PTR [r10+8], rdx",
        "mov QWORD PTR [r10+24], r9",
        f"mov rax, QWORD PTR [rax+{abi_fields['JSFunctionBytecode.byte_code_buf']}]",
        "mov QWORD PTR [r10+16], rax",
        "mov QWORD PTR [r10+48], 3",
        f"mov BYTE PTR [r10+{exception}], 0",
        f"mov QWORD PTR [r10+{owner}], 0",
        f"mov DWORD PTR [r10+{checkpoint}], 0",
        "mov r9, QWORD PTR [r11+32]",
        "mov DWORD PTR [r8+120], r9d",
        "mov QWORD PTR [rdx+16], r9",
        "mov QWORD PTR [r10+32], r9",
        f"mov QWORD PTR [r10+{committed}], r9",
    ]
    if diagnostics:
        code += ["mov DWORD PTR [r10+128], 1"]
    code += [
        "mov rdx, QWORD PTR [r10+56]",
        f"add QWORD PTR [rdx+{abi_fields['JSRuntime.stack_top']}], r9",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}]",
        "test rax, rax",
        "jz callback_scope_unlimited",
        "add rax, r9",
        f"mov QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}], rax",
        "callback_scope_unlimited:",
        f"mov QWORD PTR [r10+{shared}], rax",
        "test rax, rax",
        "jz callback_scope_limit_ready",
        "sub rax, r9",
        "callback_scope_limit_ready:",
        f"mov QWORD PTR [r10+{limit}], rax",
        f"mov QWORD PTR [rdx+{abi_fields['JSRuntime.current_stack_frame']}], r8",
        "CALLBACK_TLS_PUBLISH",
        "mov QWORD PTR [rsp+48], rdx",
        "mov rax, QWORD PTR [rdx]",
        "mov QWORD PTR [r11+56], rax",
        "lea rax, [r11+56]",
        "mov QWORD PTR [rdx], rax",
        "mov rcx, r10",
        "callback_scope_enter:",
        "call JS_FrameInterp",
        "mov r11, QWORD PTR [rsp+40]",
        f"lea r10, [r11+{state}]",
        "mov rdx, QWORD PTR [r10+56]",
        "mov r9, QWORD PTR [r10+32]",
        f"sub r9, QWORD PTR [r10+{committed}]",
        "jz callback_scope_charged",
        f"add QWORD PTR [rdx+{abi_fields['JSRuntime.stack_top']}], r9",
        f"cmp QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}], 0",
        "je callback_scope_charged",
        f"add QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}], r9",
        "callback_scope_charged:",
        "mov rax, QWORD PTR [rsp+48]",
        "mov rdx, QWORD PTR [r11+56]",
        "mov QWORD PTR [rax], rdx",
        "mov rax, QWORD PTR [rsp+32]",
        "movdqu xmm0, XMMWORD PTR [r10+40]",
        "movdqu XMMWORD PTR [rax], xmm0",
        "callback_scope_epilogue:",
        "add rsp, 56",
        "ret",
    ]

    def tls(which, symbol, target):
        if which == "masm":
            return [
                "mov " + target + ", QWORD PTR gs:[88]",
                "mov eax, DWORD PTR [_tls_index]",
                "mov " + target + ", QWORD PTR [" + target + "+rax*8]",
                "mov eax, SECTIONREL " + symbol,
                "add " + target + ", rax",
            ]
        symbol = "JS_FrameSharedTop" if symbol == "js_frame_shared_top" else symbol
        return [
            "mov " + target + ", QWORD PTR gs:[88]",
            "mov eax, DWORD PTR [rip+_tls_index]",
            "mov " + target + ", QWORD PTR [" + target + "+rax*8]",
            "lea rax, [rip+" + symbol + "]",
            "lea " + ("r11" if target == "r10" else "r8") + ", [rip+_tls_start]",
            "sub rax, " + ("r11" if target == "r10" else "r8"),
            "add " + target + ", rax",
        ]

    assert masm.pop() == "END"
    masm[3:3] = ["EXTERN JS_FrameDispatchInternal:PROC"]
    mssection = ".qjszzcf$a"
    masm += [mssection + " SEGMENT ALIGN(16) 'CODE'"]
    gas += ['.section .qjscbck$A,"xr"', ".p2align 4"]
    for name, stream in ((select, guard), (body, code)):
        masm += ["ALIGN 16", "PUBLIC " + name + ", " + name + "_end", name + " PROC"]
        gas += [
            ".p2align 4",
            ".globl " + name + ", " + name + "_end",
            ".def " + name + "; .scl 2; .type 32; .endef",
            name + ":",
        ]
        for line in stream:
            if line.startswith("CALLBACK_TLS_"):
                symbol = (
                    "JS_FrameCallbackScopeTop"
                    if line == "CALLBACK_TLS_SCOPE"
                    else "js_frame_shared_top"
                )
                target = "rdx" if line == "CALLBACK_TLS_PUBLISH" else "r10"
                masm += tls("masm", symbol, target)
                gas += tls("gas", symbol, target)
            elif line.endswith(":"):
                masm += ["PUBLIC " + line[:-1], line[:-1] + "::"]
                gas += [".globl " + line[:-1], line]
            else:
                m = line
                for dest in (fallback, body):
                    if (
                        m.split(" ", 1)[0] in ("jmp", "jz", "jne", "jb", "jle")
                        and m.split(" ", 1)[1] == dest
                    ):
                        m = m.split(" ", 1)[0] + " NEAR PTR " + dest
                masm += [m]
                gas += [
                    line.replace(
                        "[JS_FrameSharedCallBypassControl]", "[rip+JS_FrameSharedCallBypassControl]"
                    )
                ]
        masm += [name + "_end LABEL BYTE", name + " ENDP"]
        gas += [name + "_end:"]
    masm += [
        "ALIGN 4",
        select + "_unwind LABEL BYTE",
        "DB 1,0,0,0",
        body + "_unwind LABEL BYTE",
        "DB 1,callback_scope_alloc-" + body + ",1,0",
        "DB callback_scope_alloc-" + body + ",062h",
        "DB 0,0",
        mssection + " ENDS",
        ".pdata$zzqjscallback SEGMENT ALIGN(4) READONLY 'DATA'",
    ]
    gas += [
        ".p2align 2",
        select + "_unwind:",
        ".byte 1,0,0,0",
        body + "_unwind:",
        ".byte 1,callback_scope_alloc-" + body + ",1,0",
        ".byte callback_scope_alloc-" + body + ",0x62",
        ".short 0",
        '.section .pdata$zzqjscallback,"dr"',
        ".p2align 2",
    ]
    for name in (select, body):
        masm += ["DD IMAGEREL " + name + ",IMAGEREL " + name + "_end,IMAGEREL " + name + "_unwind"]
        gas += [".rva " + name + "," + name + "_end," + name + "_unwind"]
    masm += [
        ".pdata$zzqjscallback ENDS",
        ".qjszzcm SEGMENT ALIGN(1) 'DATA'",
        "PUBLIC JS_FrameCallbackControl, JS_FrameCallbackArityControl",
        "JS_FrameCallbackControl DB 0",
        "JS_FrameCallbackArityControl DB 0",
        ".qjszzcm ENDS",
        "END",
    ]
    gas += [
        '.section .qjscbmt,"dw"',
        ".globl JS_FrameCallbackControl",
        "JS_FrameCallbackControl:",
        ".byte 0",
        ".globl JS_FrameCallbackArityControl",
        "JS_FrameCallbackArityControl:",
        ".byte 0",
    ]
    append_write(masm, gas, diagnostics, native_slice)


def append_write(masm, gas, diagnostics, native_slice):
    # General/public calls keep the accepted f95j path. Only selected original
    # array loop relocations can enter the prepared selector.
    abi_layout = current_abi()
    abi_fields, abi_bits = abi_layout["offsets"], abi_layout["bits"]
    state = 112
    data = 2560 if diagnostics else 288
    committed = 2304 if diagnostics else 64
    limit = 2312 if diagnostics else 72
    shared = 2320 if diagnostics else 80
    exception = 2296 if diagnostics else 160
    owner = 2416 if diagnostics else 96
    checkpoint = 2300 if diagnostics else 164
    fallback = "JS_FrameDispatchInternal"
    select = "JS_FramePreparedCallbackWriteSelect"
    body = "JS_FramePreparedCallbackTrampoline"
    write_body = "JS_FramePreparedCallbackWriteTrampoline"
    guard = [
        "mov r11, QWORD PTR [rsp+72]",
        "test r11, r11",
        "jz " + fallback,
        "cmp QWORD PTR [r11], rdx",
        "jne " + fallback,
        "cmp QWORD PTR [r8+8], -1",
        "jne " + fallback,
        "mov rax, QWORD PTR [r8]",
        "cmp QWORD PTR [r11+8], rax",
        "jne " + fallback,
        "mov eax, DWORD PTR [rsp+64]",
        "test eax, 4294967293",
        "jnz " + fallback,
        "mov eax, DWORD PTR [r11+48]",
        "cmp DWORD PTR [rsp+48], eax",
        "jne " + fallback,
        "mov QWORD PTR [rsp+8], r11",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSContext.rt']}]",
        "cmp BYTE PTR [JS_FrameSharedCallBypassControl], 1",
        "jne " + fallback,
        f"test BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 5}], 4",
        "jz " + fallback,
        f"cmp BYTE PTR [rax+{abi_fields['JSRuntime.module_normalize_has_attr'] + 3}], 1",
        "jne " + fallback,
        f"movzx r10d, BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 5}]",
        "and r10d, 3",
        "cmp r10d, 1",
        "jne " + fallback,
        f"cmp BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 1}], 1",
        "jne " + fallback,
        f"cmp BYTE PTR [rax+{abi_fields['JSRuntime.current_stack_frame'] - 3}], 1",
        "jne " + fallback,
        f"test BYTE PTR [rax+{abi_bits['JSRuntime.dump_flags'][0][0]}], 128",
        "jnz " + fallback,
        "CALLBACK_TLS_HOST",
        "mov r11, QWORD PTR [rsp+8]",
        "mov r10, QWORD PTR [r10]",
        "cmp QWORD PTR [r11+40], r10",
        "jne " + fallback,
        "test r10, r10",
        "jz " + fallback,
        "cmp DWORD PTR [r10+16], 0",
        "jne " + fallback,
        "mov r10, QWORD PTR [r10+8]",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSContext.rt']}]",
        "cmp QWORD PTR [r10+56], rax",
        "jne " + fallback,
        "mov r10, QWORD PTR [r10+32]",
        "mov rax, QWORD PTR [r11+40]",
        "mov rax, QWORD PTR [rax+8]",
        f"cmp r10, QWORD PTR [rax+{committed}]",
        "jne " + fallback,
        "mov rax, QWORD PTR [r11+24]",
        f"movzx r10d, BYTE PTR [rax+{abi_fields['JSFunctionBytecode.byte_code_buf'] - 1}]",
        "and r10d, 7",
        "cmp r10d, 1",
        "jne " + fallback,
        "cmp DWORD PTR [r11+52], 1",
        "jne " + fallback,
        "cmp QWORD PTR [r11+80], 0",
        "jne " + fallback,
        "cmp QWORD PTR [r11+96], 0",
        "jne " + fallback,
        f"cmp QWORD PTR [r11+{state}], 0",
        "jne " + fallback,
        "mov r10, rsp",
        "sub r10, 4344",
        "sub r10, QWORD PTR [r11+32]",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSContext.rt']}]",
        f"cmp r10, QWORD PTR [rax+{abi_fields['JSRuntime.stack_limit']}]",
        "jb " + fallback,
        f"cmp DWORD PTR [rdx+{abi_fields['JSContext.interrupt_counter']}], 1",
        "jle " + fallback,
        "jmp " + write_body,
    ]
    code = [
        "sub rsp, 56",
        "callback_scope_alloc:",
        "mov QWORD PTR [rsp+32], rcx",
        "mov r11, QWORD PTR [rsp+64]",
        "mov QWORD PTR [rsp+40], r11",
        f"dec DWORD PTR [rdx+{abi_fields['JSContext.interrupt_counter']}]",
        f"lea r8, [r11+{data}]",
        f"lea r10, [r11+{state}]",
        "movdqu xmm1, XMMWORD PTR [r9]",
        "movdqu XMMWORD PTR [r8+88], xmm1",
        "mov rax, QWORD PTR [rsp+112]",
        "mov QWORD PTR [r8+24], rax",
        "mov rax, QWORD PTR [r10+56]",
        f"mov rax, QWORD PTR [rax+{abi_fields['JSRuntime.current_stack_frame']}]",
        "mov QWORD PTR [r8], rax",
        "mov QWORD PTR [r8+48], 0",
        "mov QWORD PTR [r8+64], 0",
        "mov QWORD PTR [r8+72], 0",
        "mov BYTE PTR [r8+63], 0",
        "mov QWORD PTR [r8+104], 0",
        "mov DWORD PTR [r8+124], 0",
        "mov QWORD PTR [r8+40], 0",
        "mov WORD PTR [r8+56], 0",
        "mov rax, QWORD PTR [r11+24]",
        f"movzx ecx, WORD PTR [rax+{abi_fields['JSFunctionBytecode.arg_count']}]",
        "cmp ecx, DWORD PTR [r11+48]",
        "jbe callback_scope_args_ready",
        # Native loop retains ownership of each actual value through return.
        # Admission excludes parameter writes, arguments/eval and captures.
        "mov rdx, QWORD PTR [rsp+112]",
        "lea r9, [r8+128]",
        "movdqu xmm1, XMMWORD PTR [rdx]",
        "movdqu XMMWORD PTR [r9], xmm1",
        f"movdqu xmm1, XMMWORD PTR [rdx+{abi_layout['sizes']['JSValue']}]",
        "movdqu XMMWORD PTR [r9+16], xmm1",
        "movdqu xmm1, XMMWORD PTR [rdx+32]",
        "movdqu XMMWORD PTR [r9+32], xmm1",
        "cmp DWORD PTR [r11+48], 3",
        "je callback_scope_args_copied",
        "movdqu xmm1, XMMWORD PTR [rdx+48]",
        "movdqu XMMWORD PTR [r9+48], xmm1",
        "callback_scope_args_copied:",
        "mov QWORD PTR [r8+24], r9",
        "callback_scope_args_ready:",
        f"movzx ecx, WORD PTR [rax+{abi_fields['JSFunctionBytecode.var_count']}]",
        "mov r9, QWORD PTR [r8+32]",
        "test ecx, ecx",
        "jz callback_scope_vars_ready",
        "callback_scope_init_vars:",
        "mov QWORD PTR [r9], 0",
        "mov QWORD PTR [r9+8], 3",
        "add r9, 16",
        "dec ecx",
        "jnz callback_scope_init_vars",
        "callback_scope_vars_ready:",
        "mov QWORD PTR [r10], r8",
        "lea rdx, [r11+80]",
        "mov QWORD PTR [r10+8], rdx",
        "mov QWORD PTR [r10+24], r9",
        f"mov rax, QWORD PTR [rax+{abi_fields['JSFunctionBytecode.byte_code_buf']}]",
        "mov QWORD PTR [r10+16], rax",
        "mov QWORD PTR [r10+48], 3",
        f"mov BYTE PTR [r10+{exception}], 0",
        f"mov QWORD PTR [r10+{owner}], 0",
        f"mov DWORD PTR [r10+{checkpoint}], 0",
        "mov r9, QWORD PTR [r11+32]",
        "mov DWORD PTR [r8+120], r9d",
        "mov QWORD PTR [rdx+16], r9",
        "mov QWORD PTR [r10+32], r9",
        f"mov QWORD PTR [r10+{committed}], r9",
    ]
    if diagnostics:
        code += ["mov DWORD PTR [r10+128], 1"]
    code += [
        "mov rdx, QWORD PTR [r10+56]",
        f"add QWORD PTR [rdx+{abi_fields['JSRuntime.stack_top']}], r9",
        f"mov rax, QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}]",
        "test rax, rax",
        "jz callback_scope_unlimited",
        "add rax, r9",
        f"mov QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}], rax",
        "callback_scope_unlimited:",
        f"mov QWORD PTR [r10+{shared}], rax",
        "test rax, rax",
        "jz callback_scope_limit_ready",
        "sub rax, r9",
        "callback_scope_limit_ready:",
        f"mov QWORD PTR [r10+{limit}], rax",
        f"mov QWORD PTR [rdx+{abi_fields['JSRuntime.current_stack_frame']}], r8",
        "CALLBACK_TLS_PUBLISH",
        "mov QWORD PTR [rsp+48], rdx",
        "mov rax, QWORD PTR [rdx]",
        "mov QWORD PTR [r11+56], rax",
        "lea rax, [r11+56]",
        "mov QWORD PTR [rdx], rax",
        "mov rcx, r10",
        "callback_scope_enter:",
        "call JS_FrameInterp",
        "mov r11, QWORD PTR [rsp+40]",
        f"lea r10, [r11+{state}]",
        "mov rdx, QWORD PTR [r10+56]",
        "mov r9, QWORD PTR [r10+32]",
        f"sub r9, QWORD PTR [r10+{committed}]",
        "jz callback_scope_charged",
        f"add QWORD PTR [rdx+{abi_fields['JSRuntime.stack_top']}], r9",
        f"cmp QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}], 0",
        "je callback_scope_charged",
        f"add QWORD PTR [rdx+{abi_fields['JSRuntime.stack_limit']}], r9",
        "callback_scope_charged:",
        "mov rax, QWORD PTR [rsp+48]",
        "mov rdx, QWORD PTR [r11+56]",
        "mov QWORD PTR [rax], rdx",
        "mov rax, QWORD PTR [rsp+32]",
        "movdqu xmm0, XMMWORD PTR [r10+40]",
        "movdqu XMMWORD PTR [rax], xmm0",
        "callback_scope_epilogue:",
        "add rsp, 56",
        "ret",
    ]
    # Preserve the accepted readonly body byte-for-byte. The writable entry
    # owns all formal slots; the existing Interp return/unwind releases them.
    write_code = [x.replace("callback_scope_", "callback_write_") for x in code]
    first = write_code.index("cmp ecx, DWORD PTR [r11+48]")
    last = write_code.index("callback_write_args_ready:") + 1
    write_code[first:last] = [
        "mov WORD PTR [r8+124], cx",
        "lea r9, [r8+128]",
        "mov QWORD PTR [r8+24], r9",
        "mov rdx, QWORD PTR [rsp+112]",
        "cmp ecx, DWORD PTR [r11+48]",
        "jbe callback_write_copy_count",
        "mov ecx, DWORD PTR [r11+48]",
        "callback_write_copy_count:",
        "test ecx, ecx",
        "jz callback_write_tail",
        "callback_write_copy:",
        "movdqu xmm1, XMMWORD PTR [rdx]",
        "movdqu XMMWORD PTR [r9], xmm1",
        "cmp DWORD PTR [rdx+8], 0",
        "jge callback_write_copy_next",
        "mov r10, QWORD PTR [rdx]",
        f"inc DWORD PTR [r10{abi_constants(abi_layout)['QJS_ABI_REF_COUNT_OFFSET']:+d}]",
        "callback_write_copy_next:",
        "add rdx, 16",
        "add r9, 16",
        "dec ecx",
        "jnz callback_write_copy",
        "callback_write_tail:",
        f"movzx ecx, WORD PTR [rax+{abi_fields['JSFunctionBytecode.arg_count']}]",
        "sub ecx, DWORD PTR [r11+48]",
        "jbe callback_write_args_ready",
        "callback_write_init_tail:",
        "mov QWORD PTR [r9], 0",
        "mov QWORD PTR [r9+8], 3",
        "add r9, 16",
        "dec ecx",
        "jnz callback_write_init_tail",
        "callback_write_args_ready:",
        f"lea r10, [r11+{state}]",
    ]

    def tls(which, symbol, target):
        if which == "masm":
            return [
                "mov " + target + ", QWORD PTR gs:[88]",
                "mov eax, DWORD PTR [_tls_index]",
                "mov " + target + ", QWORD PTR [" + target + "+rax*8]",
                "mov eax, SECTIONREL " + symbol,
                "add " + target + ", rax",
            ]
        symbol = "JS_FrameSharedTop" if symbol == "js_frame_shared_top" else symbol
        return [
            "mov " + target + ", QWORD PTR gs:[88]",
            "mov eax, DWORD PTR [rip+_tls_index]",
            "mov " + target + ", QWORD PTR [" + target + "+rax*8]",
            "lea rax, [rip+" + symbol + "]",
            "lea " + ("r11" if target == "r10" else "r8") + ", [rip+_tls_start]",
            "sub rax, " + ("r11" if target == "r10" else "r8"),
            "add " + target + ", rax",
        ]

    masm = []
    masm = []
    mssection = ".qjszzzz$a"
    masm += [mssection + " SEGMENT ALIGN(16) 'CODE'"]
    gas += ['.section .qjscbwr$A,"xr"', ".p2align 4"]
    for name, stream in ((select, guard), (write_body, write_code)):
        masm += ["ALIGN 16", "PUBLIC " + name + ", " + name + "_end", name + " PROC"]
        gas += [
            ".p2align 4",
            ".globl " + name + ", " + name + "_end",
            ".def " + name + "; .scl 2; .type 32; .endef",
            name + ":",
        ]
        for line in stream:
            if line.startswith("CALLBACK_TLS_"):
                symbol = (
                    "JS_FrameCallbackScopeTop"
                    if line == "CALLBACK_TLS_SCOPE"
                    else "js_frame_shared_top"
                )
                target = "rdx" if line == "CALLBACK_TLS_PUBLISH" else "r10"
                masm += tls("masm", symbol, target)
                gas += tls("gas", symbol, target)
            elif line.endswith(":"):
                masm += ["PUBLIC " + line[:-1], line[:-1] + "::"]
                gas += [".globl " + line[:-1], line]
            else:
                m = line
                for dest in (fallback, body, write_body):
                    if (
                        m.split(" ", 1)[0] in ("jmp", "jz", "jne", "jb", "jle")
                        and m.split(" ", 1)[1] == dest
                    ):
                        m = m.split(" ", 1)[0] + " NEAR PTR " + dest
                masm += [m]
                gas += [
                    line.replace(
                        "[JS_FrameSharedCallBypassControl]", "[rip+JS_FrameSharedCallBypassControl]"
                    )
                ]
        masm += [name + "_end LABEL BYTE", name + " ENDP"]
        gas += [name + "_end:"]
    masm += [
        "ALIGN 4",
        select + "_unwind LABEL BYTE",
        "DB 1,0,0,0",
        write_body + "_unwind LABEL BYTE",
        "DB 1,callback_write_alloc-" + write_body + ",1,0",
        "DB callback_write_alloc-" + write_body + ",062h",
        "DB 0,0",
        mssection + " ENDS",
        ".qjszzzz$p SEGMENT ALIGN(4) READONLY 'DATA'",
        'DB "QJSCW_UNWIND_v1!"',
        "DD 0,1,0,0",
        ".qjszzzz$p ENDS",
        ".qjszzzz$q SEGMENT ALIGN(4) READONLY 'DATA'",
    ]
    gas += [
        ".p2align 2",
        select + "_unwind:",
        ".byte 1,0,0,0",
        write_body + "_unwind:",
        ".byte 1,callback_write_alloc-" + write_body + ",1,0",
        ".byte callback_write_alloc-" + write_body + ",0x62",
        ".short 0",
        '.section .qjscwfn$0,"dr"',
        ".p2align 2",
        '.ascii "QJSCW_UNWIND_v1!"',
        ".long 0,1,0,0",
        '.section .qjscwfn$A,"dr"',
        ".p2align 2",
    ]
    for name in (select, write_body):
        masm += ["DD IMAGEREL " + name + ",IMAGEREL " + name + "_end,IMAGEREL " + name + "_unwind"]
        gas += [".rva " + name + "," + name + "_end," + name + "_unwind"]
    masm += [
        ".qjszzzz$q ENDS",
        ".qjszzzz$s SEGMENT ALIGN(4) READONLY 'DATA'",
        'DB "QJSCW_END_v1!!!!"',
        "DD 0,1",
        ".qjszzzz$s ENDS",
        ".qjszzzv SEGMENT ALIGN(1) 'DATA'",
        "PUBLIC JS_FrameCallbackWriteControl",
        "JS_FrameCallbackWriteControl DB 0",
        ".qjszzzv ENDS",
        "END",
    ]
    gas += [
        '.section .qjscwfn$Z,"dr"',
        ".p2align 2",
        '.ascii "QJSCW_END_v1!!!!"',
        '.section .qjscbwm,"dw"',
        ".globl JS_FrameCallbackWriteControl",
        "JS_FrameCallbackWriteControl:",
        ".byte 0",
    ]
    return masm
