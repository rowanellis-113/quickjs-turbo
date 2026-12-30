"""Release slot values from the borrowed native frame, with exact quota sync.

The caller publishes incoming ownership before releasing the old slot. Its
old CALL becomes an equal-length JMP to this appended island; the original
slot handler envelope and the later existing islands remain at their RVAs.
The off branch calls the retained C wrapper from the same native RSP.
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
    upstream_root as _frame_upstream_root,
)

_frame_activate_tools()
from native_abi import current_or_load as load_layout
import re


def append(masm, gas, diagnostics, source=None):
    layout = load_layout(source or _frame_project_root())
    fields = layout["offsets"]
    mode = fields["JSRuntime.module_loader_has_attr"] + 4
    top, limit = fields["JSRuntime.stack_top"], fields["JSRuntime.stack_limit"]
    assert masm.pop() == "END"
    name = "JS_FrameSlotFreeBorrowed"
    committed, native, shared = (2304, 2312, 2320) if diagnostics else (64, 72, 80)
    # This island can call a reentrant finalizer. Always publish the consumed
    # operand cursor and next PC under both reference-count models.
    body = [
        f"mov QWORD PTR [rbp+{fields['JSStackFrame.cur_pc']}], r12",
        f"mov QWORD PTR [rbp+{fields['JSStackFrame.cur_sp']}], r13",
    ]
    body += [
        "mov r10, QWORD PTR [rbx+56]",
        f"cmp BYTE PTR [r10+{mode}], 0",
        "je slot_free_config",
        f"cmp BYTE PTR [r10+{mode}], 1",
        "jne slot_free_legacy",
        "slot_free_fast:",
        "mov r11, QWORD PTR [rbx+32]",
        f"sub r11, QWORD PTR [rbx+{committed}]",
        "jz slot_free_begin_done",
        f"add QWORD PTR [r10+{top}], r11",
    ]
    if diagnostics:
        body += ["inc QWORD PTR [rbx+2328]"]
    body += [
        f"cmp QWORD PTR [r10+{limit}], 0",
        "je slot_free_begin_done",
        f"add QWORD PTR [r10+{limit}], r11",
        "slot_free_begin_done:",
        "mov rcx, rsi",
        "lea rdx, [rsp+32]",
        "call JS_FreeValue",
        # Native nonvolatiles survive arbitrary finalizer/JS reentry. The
        # root's aligned 72-byte shadow still owns the old JSValue copy.
        "mov r10, QWORD PTR [rbx+56]",
        "mov rax, QWORD PTR [rbx+32]",
        f"mov rdx, QWORD PTR [r10+{limit}]",
        f"cmp rax, QWORD PTR [rbx+{committed}]",
        "jne slot_free_refresh",
        f"cmp rdx, QWORD PTR [rbx+{shared}]",
        "je slot_free_finish_done",
        "slot_free_refresh:",
        f"mov QWORD PTR [rbx+{committed}], rax",
        f"mov QWORD PTR [rbx+{shared}], rdx",
        "test rdx, rdx",
        "jz slot_free_unlimited",
        "sub rdx, rax",
        "slot_free_unlimited:",
        f"mov QWORD PTR [rbx+{native}], rdx",
    ]
    if diagnostics:
        body += ["inc QWORD PTR [rbx+2336]"]
    body += [
        "slot_free_finish_done:",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "slot_free_legacy:",
        "mov rcx, rbx",
        "mov rdx, rsi",
        "lea r8, [rsp+32]",
        "call JS_FrameInterpFree",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "slot_free_config:",
        "lea rcx, JS_FrameSlotFreeDisable",
        "call QWORD PTR [__imp_getenv]",
        "test rax, rax",
        "setne r11b",
        "inc r11b",
        "mov r10, QWORD PTR [rbx+56]",
        f"mov BYTE PTR [r10+{mode}], r11b",
        "jmp " + name,
    ]
    masm += [
        ".qjscold SEGMENT ALIGN(16) 'CODE'",
        "ALIGN 16",
        "PUBLIC " + name + ", " + name + "_end",
        name + " PROC",
    ]
    gas += [
        '.section .qjsleaf,"xr"',
        ".p2align 4",
        ".globl " + name + ", " + name + "_end",
        ".def " + name + "; .scl 2; .type 32; .endef",
        name + ":",
    ]
    for line in body:
        masm += [line[:-1] + "::" if line.endswith(":") else line]
        gas += [
            line.replace(
                "lea rcx, JS_FrameSlotFreeDisable", "lea rcx, [rip+JS_FrameSlotFreeDisable]"
            ).replace("[__imp_getenv]", "[rip+__imp_getenv]")
        ]
    masm += [
        name + "_end LABEL BYTE",
        name + " ENDP",
        "PUBLIC JS_FrameSlotFreeDisable",
        "JS_FrameSlotFreeDisable LABEL BYTE",
        'DB "QJS_DISABLE_BORROWED_SLOT_FREE", 0',
        ".qjscold ENDS",
        ".pdata$zzqjscold SEGMENT ALIGN(4) READONLY 'DATA'",
        "DD IMAGEREL "
        + name
        + ", IMAGEREL "
        + name
        + "_end, IMAGEREL JS_FrameInterpPropertyCold_unwind",
        ".pdata$zzqjscold ENDS",
        "END",
    ]
    gas += [
        name + "_end:",
        ".globl JS_FrameSlotFreeDisable",
        "JS_FrameSlotFreeDisable:",
        '.asciz "QJS_DISABLE_BORROWED_SLOT_FREE"',
        '.section .pdata$zzqjsleaf,"dr"',
        ".p2align 2",
        ".rva " + name + ", " + name + "_end, JS_FrameInterpPropertyCold_unwind",
    ]


BIGINT_RELEASE_BACKEND = r"""
#include <stdatomic.h>
#ifdef _MSC_VER
#define RELEASE_CODE __declspec(code_seg(".qjssrc$C")) __declspec(noinline)
extern unsigned char JS_FrameBigIntReleaseControl;
extern unsigned char JS_FrameJSONLoad8(const unsigned char *);
extern _Bool JS_FrameJSONCAS8(unsigned char *,unsigned char *,unsigned char);
#define RELEASE_LOAD() JS_FrameJSONLoad8(&JS_FrameBigIntReleaseControl)
#define RELEASE_CAS(p,v) JS_FrameJSONCAS8(&JS_FrameBigIntReleaseControl,p,v)
#else
#define RELEASE_CODE __attribute__((section(".qjssrc$C"),noipa))
static _Atomic unsigned char JS_FrameBigIntReleaseControl __attribute__((section(".qjssrm"),used));
#define RELEASE_LOAD() atomic_load_explicit(&JS_FrameBigIntReleaseControl,memory_order_relaxed)
#define RELEASE_CAS(p,v) atomic_compare_exchange_strong_explicit(&JS_FrameBigIntReleaseControl,p,v,memory_order_relaxed,memory_order_relaxed)
#endif
/* First invocation and the disabled path preserve the entire original release. */
RELEASE_CODE void JS_FrameBigIntReleaseSlow(JSContext *ctx,JSValue value)
{
    if (!RELEASE_LOAD()) {
        unsigned char expected=0;
        unsigned char mode=getenv("QJS_DISABLE_BIGINT_RELEASE")?2:1;
        (void)RELEASE_CAS(&expected,mode);
    }
    JS_FreeValue(ctx,value);
}
/* Readonly qualification entry; no counters, roots or per-runtime ownership. */
RELEASE_CODE unsigned JS_FrameBigIntReleaseState(void)
{
    return RELEASE_LOAD();
}
"""
