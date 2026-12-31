"""Native preparation of a general single .call owned child. MIT.

Only N's supported-bytecode misses enter: RCX=state, RDX=target bytecode,
R8=original argv, R11D=native argc. All observable/failing work retains H.
"""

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
from abi_layout import constants as abi_constants
from native_abi import current as current_abi, current_or_load as load_layout
from pathlib import Path
import hashlib, importlib.util, json, re, subprocess

# Same exact C proof is compiled below and extracted by the bounded-work test.
CAPTURED_PROOF = r"""
/* MIT. Cold proof only; no allocation, GC or recursive C calls.
 * Parameters remain owned by the paused caller/logical native view. Borrowing
 * is valid only while no descendant can replace a binding before detach.
 * Reject unrelated writes too: this deliberately favors a small sound proof.
 * `sizes` is the complete upstream table, passed explicitly so extracted
 * validators can share their existing original-table adapter.
 */
static FRAME_CODE bool js_frame_captured_readonly(
    const JSFunctionBytecode *root, const uint8_t *sizes)
{
    const JSFunctionBytecode *work[64];
    unsigned count = 1, cursor, i, j, code_budget = 65536, pool_budget = 4096;
    work[0] = root;
    for (cursor = 0; cursor < count; cursor++) {
        const JSFunctionBytecode *b = work[cursor];
        const uint8_t *code = b->byte_code_buf;
        int pos, size, op;
        if (b->func_kind != JS_FUNC_NORMAL || b->is_derived_class_constructor ||
            !code || b->byte_code_len <= 0 ||
            (unsigned)b->byte_code_len > code_budget ||
            b->cpool_count < 0 || (unsigned)b->cpool_count > pool_budget ||
            (b->cpool_count && !b->cpool))
            return false;
        code_budget -= b->byte_code_len;
        pool_budget -= b->cpool_count;
        for (pos = 0; pos < b->byte_code_len; pos += size) {
            op = code[pos];
            if (op >= OP_COUNT || !(size = sizes[op]) ||
                size > b->byte_code_len - pos)
                return false;
            if (op == OP_put_arg || op == OP_set_arg ||
                (op >= OP_put_arg0 && op <= OP_put_arg3) ||
                (op >= OP_set_arg0 && op <= OP_set_arg3) ||
                op == OP_put_var_ref || op == OP_set_var_ref ||
                op == OP_put_var_ref_check || op == OP_put_var_ref_check_init ||
                (op >= OP_put_var_ref0 && op <= OP_put_var_ref3) ||
                (op >= OP_set_var_ref0 && op <= OP_set_var_ref3))
                return false;
            /* Positive whitelist: eval/apply_eval, arguments/rest exposure,
             * with and all make/put reference forms are absent. New unknown
             * upstream opcodes cannot silently widen this proof.
             */
            switch (op) {
#define FRAME_OP(id) case OP_##id:
#include "src/common/call/quickjs-interpreter-opcodes.h"
#undef FRAME_OP
            case OP_for_of_start: case OP_for_of_next: case OP_iterator_close:
            case OP_catch: case OP_gosub: case OP_ret: case OP_nip_catch:
            case OP_check_object: case OP_set_name:
                break;
            default:
                return false;
            }
        }
        /* All bytecode constants, including constructors and descendants
         * never executed on the current path, participate in the proof.
         */
        for (i = 0; i < (unsigned)b->cpool_count; i++) {
            const JSFunctionBytecode *child;
            if (JS_VALUE_GET_TAG(b->cpool[i]) != JS_TAG_FUNCTION_BYTECODE)
                continue;
            child = (JSFunctionBytecode *)JS_VALUE_GET_PTR(b->cpool[i]);
            if (!child) return false;
            for (j = 0; j < count && work[j] != child; j++) {}
            if (j != count) continue;
            if (count == countof(work)) return false;
            work[count++] = child;
        }
    }
    return true;
}
"""

sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()
NAME = "JS_FrameCallForwardOwnedTry"
GENERAL = "JS_FrameCallForwardOwnedGeneral"
PUBLISH = "JS_FrameCallForwardOwnedPublish"
OLD = "JS_FrameVarargsForwardTry"


def module(source, name):
    spec = importlib.util.spec_from_file_location(
        "forward_owned_" + name.replace("-", "_"), _frame_tool_path(name + ".py")
    )
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


def route_probe(body):
    body = list(body)
    lo = (
        body.index(
            f"test BYTE PTR [rdx+{current_abi()['offsets']['JSFunctionBytecode.byte_code_buf'] - 1}], 1"
        )
        + 2
    )
    hi = body.index("native_probe_value:")
    changed = []
    for i in range(lo, hi):
        if body[i].endswith(" " + OLD):
            nonleaf = body[i].startswith("jo ") or body[i - 1] in (
                "cmp r11d, 2",
                "cmp DWORD PTR [r8+24], 0",
            )
            changed.append(body[i])
            body[i] = body[i][: -len(OLD)] + (GENERAL if nonleaf else NAME)
    assert len(changed) == 13, changed
    assert sum(line.endswith(" " + GENERAL) for line in body) == 3
    assert all(not line.startswith(("call ", "push ", "pop ")) for line in body[lo:hi])
    return body


def lines(source, diagnostics, layout_override=None):
    abi = layout_override if layout_override is not None else load_layout(source)
    fields = abi["offsets"]
    kind = fields["JSFunctionBytecode.byte_code_buf"] - 1
    ((strict_byte, strict_mask),) = abi["bits"]["JSFunctionBytecode.is_strict_mode"]
    assert strict_mask == 1
    ids = module(source, "leaf-entry").checked_opcodes(source)
    limit = 2312 if diagnostics else 72
    g = [
        # A compact candidate may finish without a frame in retained H.
        # Native N's definite argc/type/overflow misses bypass this guard:
        # they have already proved H's same leaf evaluator cannot finish.
        f"cmp DWORD PTR [rdx+{fields['JSFunctionBytecode.byte_code_len']}], 4",
        "ja " + GENERAL,
        f"cmp WORD PTR [rdx+{fields['JSFunctionBytecode.var_count']}], 0",
        "jne " + GENERAL,
        f"cmp DWORD PTR [rdx+{fields['JSFunctionBytecode.var_ref_count']}], 0",
        "jne " + GENERAL,
        f"cmp WORD PTR [rdx+{fields['JSFunctionBytecode.stack_size']}], 2",
        "ja " + GENERAL,
        "jmp JS_FrameCallPrepareOne",
        GENERAL + ":",
        "lea r9, [rip+JS_FrameCallForwardOwnedControl]",
        "cmp BYTE PTR [r9], 1",
        "je owned_enabled",
        "cmp BYTE PTR [r9], 2",
        "je " + OLD,
        "jmp JS_FrameCallForwardOwnedCold",
        "owned_enabled:",
        # N already proved the supported bit. Bit1 is exactly the existing
        # readonly eligibility, including proven kind7 captures; mutable captures remain owned.
        f"test BYTE PTR [rdx+{fields['JSFunctionBytecode.byte_code_buf'] - 1}], 2",
        "jne JS_FrameCallForwardBorrowTry",
        "JS_FrameCallForwardOwnedCopy:",
        "mov QWORD PTR [rsp+8], r8",
        "mov QWORD PTR [rsp+16], r11",
        "mov QWORD PTR [rsp+32], rdx",
        # Own every actual argument, including the extra prefix.
        "xor eax, eax",
        "test r11d, r11d",
        "jz owned_actual",
        "lea eax, [r11-1]",
        "owned_actual:",
        f"movzx r10d, WORD PTR [rdx+{fields['JSFunctionBytecode.arg_count']}]",
        "cmp eax, r10d",
        "cmovb eax, r10d",
        f"movzx r10d, WORD PTR [rdx+{fields['JSFunctionBytecode.var_count']}]",
        "add eax, r10d",
        f"movzx r10d, WORD PTR [rdx+{fields['JSFunctionBytecode.stack_size']}]",
        "add eax, r10d",
        "shl rax, 4",
        "add rax, 128",
        f"movzx r10d, WORD PTR [rdx+{fields['JSFunctionBytecode.var_ref_count']}]",
        "shl r10, 3",
        "add r10, 15",
        "and r10, -16",
        "add rax, r10",
        "mov QWORD PTR [rsp+24], rax",
        "add rax, 80",
        "mov r9, QWORD PTR [rcx+8]",
        "mov r10, QWORD PTR [r9+8]",
        "sub r10, QWORD PTR [r9+16]",
        "cmp rax, r10",
        "ja " + OLD,
        "add rax, QWORD PTR [rcx+32]",
        "jc " + OLD,
        "add rax, 5280",
        "jc " + OLD,
        "mov r10, rsp",
        "sub r10, rax",
        "jc " + OLD,
        f"cmp r10, QWORD PTR [rcx+{limit}]",
        "jb " + OLD,
        # Preserve H's caller and original .call wrapper realm poll order.
        "mov r9, QWORD PTR [rcx]",
        "mov r9, QWORD PTR [r9+80]",
        f"mov r9, QWORD PTR [r9+{fields['JSFunctionBytecode.realm']}]",
        "mov r10, QWORD PTR [r8-16]",
        f"mov r10, QWORD PTR [r10+{fields['JSObject.u.cfunc.realm']}]",
        "cmp r9, r10",
        "jne owned_two_realms",
        f"cmp DWORD PTR [r9+{fields['JSContext.interrupt_counter']}], 2",
        "jle " + OLD,
        "jmp owned_admitted",
        "owned_two_realms:",
        f"cmp DWORD PTR [r9+{fields['JSContext.interrupt_counter']}], 1",
        "jle " + OLD,
        f"cmp DWORD PTR [r10+{fields['JSContext.interrupt_counter']}], 1",
        "jle " + OLD,
        "owned_admitted:",
        # No C, allocation, observer or fallback after admission.
        f"dec DWORD PTR [r9+{fields['JSContext.interrupt_counter']}]",
        f"dec DWORD PTR [r10+{fields['JSContext.interrupt_counter']}]",
        "mov r9, QWORD PTR [rcx+8]",
        "mov r10, QWORD PTR [r9+16]",
        "add r10, QWORD PTR [r9+24]",
        "mov r9, r10",
        "mov rdx, QWORD PTR [rsp+32]",
        "movdqu xmm0, XMMWORD PTR [r8-32]",
        "movdqu XMMWORD PTR [r9+8], xmm0",
        "mov QWORD PTR [r9+80], rdx",
        "mov r10, QWORD PTR [rcx+8]",
        "mov QWORD PTR [r9+112], r10",
        "mov rax, QWORD PTR [rsp+24]",
        "mov DWORD PTR [r9+120], eax",
        "lea r10, [r9+rax]",
        "mov QWORD PTR [r9], r10",
        "xor eax, eax",
        "test r11d, r11d",
        "jz owned_count",
        "lea eax, [r11-1]",
        "owned_count:",
        f"movzx r10d, WORD PTR [rdx+{fields['JSFunctionBytecode.arg_count']}]",
        "cmp eax, r10d",
        "cmovb eax, r10d",
        "mov WORD PTR [r9+58], ax",
        "mov WORD PTR [r9+124], ax",
        "mov WORD PTR [r9+126], 0",
        "shl rax, 4",
        "lea r10, [r9+128]",
        "mov QWORD PTR [r9+24], r10",
        "add rax, r10",
        "mov QWORD PTR [r9+32], rax",
        f"movzx r10d, WORD PTR [rdx+{fields['JSFunctionBytecode.var_count']}]",
        "shl r10, 4",
        "add r10, rax",
        "mov QWORD PTR [r9+64], r10",
        "mov QWORD PTR [r9+104], r10",
        f"movzx eax, WORD PTR [rdx+{fields['JSFunctionBytecode.var_ref_count']}]",
        "mov WORD PTR [r9+56], ax",
        "mov QWORD PTR [r9+40], 0",
        "test eax, eax",
        "jz owned_refs_done",
        f"movzx r11d, WORD PTR [rdx+{fields['JSFunctionBytecode.stack_size']}]",
        "shl r11, 4",
        "add r10, r11",
        "mov QWORD PTR [r9+40], r10",
        "owned_zero_refs:",
        "mov QWORD PTR [r10], 0",
        "add r10, 8",
        "dec eax",
        "jnz owned_zero_refs",
        "owned_refs_done:",
        "mov QWORD PTR [r9+48], 0",
        "mov QWORD PTR [r9+72], 0",
        f"movzx eax, BYTE PTR [rdx+{strict_byte}]",
        "and eax, 1",
        "mov BYTE PTR [r9+60], al",
        "mov BYTE PTR [r9+61], 0",
        "mov WORD PTR [r9+62], 2",
        "mov r11d, DWORD PTR [rsp+16]",
        "test r11d, r11d",
        "jz owned_undefined_this",
        "movdqu xmm0, XMMWORD PTR [r8]",
        "movdqu XMMWORD PTR [r9+88], xmm0",
        "jmp owned_this_done",
        "owned_undefined_this:",
        "mov QWORD PTR [r9+88], 0",
        "mov QWORD PTR [r9+96], 3",
        "owned_this_done:",
        # Exact js_dup: tags -9..-1 and RC at allocator user_data minus4.
        "mov r10, QWORD PTR [r9+24]",
        "test r11d, r11d",
        "jz owned_pad_start",
        "dec r11d",
        "add r8, 16",
        "test r11d, r11d",
        "jz owned_pad_start",
        "owned_copy_args:",
        "movdqu xmm0, XMMWORD PTR [r8]",
        "movdqu XMMWORD PTR [r10], xmm0",
        "cmp DWORD PTR [r8+8], -9",
        "jb owned_no_dup",
        "mov rax, QWORD PTR [r8]",
        f"inc DWORD PTR [rax{abi_constants(abi)['QJS_ABI_REF_COUNT_OFFSET']:+d}]",
        "owned_no_dup:",
        "add r8, 16",
        "add r10, 16",
        "dec r11d",
        "jnz owned_copy_args",
        "owned_pad_start:",
        "cmp r10, QWORD PTR [r9+32]",
        "je owned_vars_start",
        "owned_pad_args:",
        "mov QWORD PTR [r10], 0",
        "mov QWORD PTR [r10+8], 3",
        "add r10, 16",
        "cmp r10, QWORD PTR [r9+32]",
        "jne owned_pad_args",
        "owned_vars_start:",
        "cmp r10, QWORD PTR [r9+64]",
        "je owned_vars_done",
        "owned_zero_vars:",
        "mov QWORD PTR [r10], 0",
        "mov QWORD PTR [r10+8], 3",
        "add r10, 16",
        "cmp r10, QWORD PTR [r9+64]",
        "jne owned_zero_vars",
        "owned_vars_done:",
        # Original80-byte logical C SF; zero argc borrows immutable child.this_value.
        "mov r8, QWORD PTR [rsp+8]",
        "mov r11d, DWORD PTR [rsp+16]",
        "mov r10, QWORD PTR [rsp+24]",
        "add r10, r9",
        "mov rax, QWORD PTR [rcx]",
        "mov QWORD PTR [r10], rax",
        "movdqu xmm0, XMMWORD PTR [r8-16]",
        "movdqu XMMWORD PTR [r10+8], xmm0",
        "mov QWORD PTR [r10+24], r8",
        "test r11d, r11d",
        "jnz owned_logical_argc",
        "lea rax, [r9+88]",
        "mov QWORD PTR [r10+24], rax",
        "inc r11d",
        "owned_logical_argc:",
        "mov WORD PTR [r10+58], r11w",
        "mov WORD PTR [r10+56], 0",
        "mov WORD PTR [r10+60], 0",
        "mov WORD PTR [r10+62], 50944",
        "mov QWORD PTR [r10+32], 0",
        "mov QWORD PTR [r10+40], 0",
        "mov QWORD PTR [r10+48], 0",
        "mov QWORD PTR [r10+64], 0",
        "mov QWORD PTR [r10+72], 0",
        # Complete parent roots/continuation and the whole child before publication.
        "mov r10, QWORD PTR [rcx]",
        "mov r8, QWORD PTR [rcx+24]",
        "mov QWORD PTR [r10+64], r8",
        "mov QWORD PTR [r10+104], r8",
        "mov r8, QWORD PTR [rcx+16]",
        "mov eax, DWORD PTR [rsp+16]",
        "add eax, 2",
        f"cmp BYTE PTR [r8], {ids['tail_call_method']}",
        "jne owned_not_tail",
        "or eax, 32768",
        "owned_not_tail:",
        "mov WORD PTR [r10+126], ax",
        "add r8, 3",
        "mov QWORD PTR [r10+48], r8",
        "mov rax, QWORD PTR [rsp+24]",
        "add rax, 80",
        "mov r10, QWORD PTR [rcx+8]",
        "add QWORD PTR [r10+16], rax",
        "add QWORD PTR [rcx+32], rax",
    ]
    if diagnostics:
        g += [
            "inc QWORD PTR [rcx+88]",
            "mov eax, DWORD PTR [rsp+16]",
            "test eax, eax",
            "jz owned_diag_copied",
            "dec eax",
            "owned_diag_copied:",
            "add QWORD PTR [rcx+2216], rax",
            f"cmp ax, WORD PTR [rdx+{fields['JSFunctionBytecode.arg_count']}]",
            "jae owned_diag_arity",
            "inc QWORD PTR [rcx+96]",
            "owned_diag_arity:",
            "inc DWORD PTR [rcx+128]",
            "mov eax, DWORD PTR [rcx+128]",
            "cmp eax, DWORD PTR [rcx+132]",
            "jbe owned_diag_depth",
            "mov DWORD PTR [rcx+132], eax",
            "owned_diag_depth:",
            "mov rax, QWORD PTR [rcx+32]",
            "cmp rax, QWORD PTR [rcx+120]",
            "jbe owned_diag_peak",
            "mov QWORD PTR [rcx+120], rax",
            "owned_diag_peak:",
        ]
    g += [
        "owned_commit:",
        "mov QWORD PTR [rcx], r9",
        f"mov rax, QWORD PTR [rdx+{fields['JSFunctionBytecode.byte_code_buf']}]",
        "mov QWORD PTR [rcx+16], rax",
        "mov rax, QWORD PTR [r9+64]",
        "mov QWORD PTR [rcx+24], rax",
        "mov r10, QWORD PTR [rcx+56]",
        f"mov QWORD PTR [r10+{fields['JSRuntime.current_stack_frame']}], r9",
        "mov eax, 1",
        "ret",
    ]
    return g
