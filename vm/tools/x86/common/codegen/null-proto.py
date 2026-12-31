"""Native-only NULL_PROTO qualification and opcode, preserving old C bodies.

The validator hook is reached only on the first bytecode eligibility scan.
Its ABI thunk preserves ALL Win64 volatile argument/SIMD registers, because
the compiler may specialize the clobber set of the original static validator.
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
from native_abi import current_or_load as load_layout
import argparse, ctypes, hashlib, importlib.util, json, re, struct, subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()


def generate(source, out):
    frame = _frame_source_text(source, "quickjs-interpreter-loop.h")
    start = frame.index("static FRAME_CODE bool js_frame_validate(")
    end = frame.index("\nstatic FRAME_INLINE JSFunctionBytecode *js_frame_target", start)
    prefix = frame[:start]
    table_start = prefix.index("static const uint8_t js_frame_opcode_sizes[]")
    prefix = (
        prefix[:table_start]
        + """extern const uint8_t JS_FrameOpcodeSizesOriginal[OP_COUNT];
#if defined(_MSC_VER)
#define js_frame_opcode_sizes JS_FrameOpcodeSizesOriginal
#else
static FRAME_INLINE const uint8_t *js_frame_null_sizes(void)
{
    const uint8_t *p;
    __asm__("lea JS_FrameOpcodeSizesOriginal(%%rip), %0" : "=r"(p));
    return p;
}
#define js_frame_opcode_sizes (js_frame_null_sizes())
#endif
"""
    )
    validator = frame[start:end].replace(
        "static FRAME_CODE bool js_frame_validate(",
        "static FRAME_NULL_CODE bool js_frame_validate_null(",
    )
    assert validator.count("bool captured_args = false;") == 1
    validator = validator.replace(
        "bool captured_args = false;", "bool captured_args = false;\n    bool seen_null = false;"
    )
    needle = """            break;
        default:
            return false;
"""
    assert validator.count(needle) == 1
    validator = validator.replace(
        needle,
        """            break;
        case OP_special_object:
            if (code[pos + 1] != 7) return false;
            seen_null = true;
            break;
        default:
            return false;
""",
    )
    validator = validator.replace(
        "    FRAME_KIND(b) = (captured_args",
        "    if (!seen_null) return false;\n    FRAME_KIND(b) = (captured_args",
    )
    validator = validator.replace("(b->var_ref_count ? 8 : 0);", "(b->var_ref_count ? 8 : 0) | 32;")
    validator = validator.replace("countof(js_frame_opcode_sizes)", "OP_COUNT")
    text = _frame_source_file(source, "quickjs.c").read_text()
    enum = text[
        text.index("/* argument of OP_special_object */") : text.index("} OPSpecialObjectEnum;")
    ]
    assert (
        re.findall(r"^\s*(OP_SPECIAL_OBJECT_\w+),", enum, re.M).index(
            "OP_SPECIAL_OBJECT_NULL_PROTO"
        )
        == 7
    )
    code = (
        """/* Generated from the retained validator, only NULL_PROTO is added. */
#include "quickjs-interpreter-private.h"
#if defined(_MSC_VER)
#define FRAME_NULL_CODE __declspec(code_seg(".qjscold")) no_inline
#else
#define FRAME_NULL_CODE __attribute__((section(".qjsleaf"), noipa))
#endif
"""
        + prefix
        + validator
        + """
extern bool JS_FrameValidateOriginal(JSFunctionBytecode *b);
extern void JS_FrameCapturedReadonlyClassify(JSFunctionBytecode *b);
extern const char JS_FrameNullProtoDisable[];
_Static_assert(sizeof(((JSRuntime *)0)->module_loader_has_attr)==1 &&
               offsetof(JSRuntime, module_loader_has_attr)==QJS_ABI_OFF_JSRuntime_module_loader_has_attr &&
               offsetof(JSRuntime, u)==QJS_ABI_OFF_JSRuntime_u, "null mode uses measured runtime padding");
FRAME_NULL_CODE bool JS_FrameValidateNativeNull(JSFunctionBytecode *b)
{
    JSRuntime *rt;
    unsigned char *mode;
    const char *flag;
    if (JS_FrameValidateOriginal(b)) {
        JS_FrameCapturedReadonlyClassify(b);
        return true;
    }
    rt=b->realm->rt;
    if (FRAME_STATE(rt)!=1 || !js_frame_register_enabled(rt)) return false;
#ifdef ENABLE_DUMPS
    if (check_dump_flag(rt,JS_DUMP_BYTECODE_STEP)) return false;
#endif
    mode=(unsigned char *)rt+offsetof(JSRuntime,module_loader_has_attr)+2;
    if (!*mode) {
#if defined(_MSC_VER)
        flag=JS_FrameNullProtoDisable;
#else
        __asm__("lea JS_FrameNullProtoDisable(%%rip), %0" : "=r"(flag));
#endif
        *mode=getenv(flag)==NULL ? 1 : 2;
    }
    if (*mode!=1) return false;
    if (!js_frame_validate_null(b)) return false;
    JS_FrameCapturedReadonlyClassify(b);
    return true;
}
"""
    )
    sp = importlib.util.spec_from_file_location("add_local", _frame_tool_path("add-local"))
    local = importlib.util.module_from_spec(sp)
    sp.loader.exec_module(local)
    code += local.generate(source)
    out.write_text(code)
    out.with_suffix(".source.json").write_text(
        json.dumps(
            {
                "source_sha256": sha(_frame_source_file(source, "quickjs-interpreter-loop.h")),
                "core_sha256": sha(_frame_source_file(source, "quickjs.c")),
                "generated_sha256": sha(out),
                "null_kind": 7,
                "native_only_metadata_bit": 32,
                "mode_padding": load_layout(source)["offsets"]["JSRuntime.module_loader_has_attr"]
                + 2,
            },
            indent=2,
        )
        + "\n"
    )


def win_argv(command):
    import ctypes.wintypes as w

    api = ctypes.windll.shell32.CommandLineToArgvW
    api.argtypes = [w.LPCWSTR, ctypes.POINTER(ctypes.c_int)]
    api.restype = ctypes.POINTER(w.LPWSTR)
    n = ctypes.c_int()
    p = api(command, ctypes.byref(n))
    assert p
    try:
        return [p[i] for i in range(n.value)]
    finally:
        free = ctypes.windll.kernel32.LocalFree
        free.argtypes = [ctypes.c_void_p]
        free.restype = ctypes.c_void_p
        free(p)


def append(masm, gas, diagnostics):
    from native_abi import current as current_abi

    fields = current_abi()["offsets"]
    assert masm.pop() == "END"
    thunk = "JS_FrameValidateNativeNullThunk"
    cold = "JS_FrameNullProtoCold"
    masm[3:3] = ["EXTERN JS_FrameValidateNativeNull:PROC", "EXTERN JS_FrameNewNullObject:PROC"]
    body = ["sub rsp, 184", "null_validate_alloc:"]
    for i, r in enumerate(("rcx", "rdx", "r8", "r9", "r10", "r11")):
        body.append(f"mov QWORD PTR [rsp+{32 + i * 8}], {r}")
    for i in range(6):
        body.append(f"movdqa XMMWORD PTR [rsp+{80 + i * 16}], xmm{i}")
    body.append("call JS_FrameValidateNativeNull")
    for i in range(6):
        body.append(f"movdqa xmm{i}, XMMWORD PTR [rsp+{80 + i * 16}]")
    for i, r in enumerate(("rcx", "rdx", "r8", "r9", "r10", "r11")):
        body.append(f"mov {r}, QWORD PTR [rsp+{32 + i * 8}]")
    body += ["add rsp, 184", "ret"]
    committed, native, shared = (2304, 2312, 2320) if diagnostics else (64, 72, 80)
    pending = 2296 if diagnostics else 160
    null = [
        "mov QWORD PTR [rbx], rbp",
        "mov QWORD PTR [rbx+16], r12",
        "mov QWORD PTR [rbx+24], r13",
    ]
    if diagnostics:
        null += [
            "inc QWORD PTR [rbx+80]",
            "movzx eax, BYTE PTR [r12]",
            "inc QWORD PTR [rbx+rax*8+144]",
        ]
    null += [
        "mov r10, QWORD PTR [rbx+56]",
        "mov r11, QWORD PTR [rbx+32]",
        f"sub r11, QWORD PTR [rbx+{committed}]",
        "jz null_proto_begin_done",
        f"add QWORD PTR [r10+{fields['JSRuntime.stack_top']}], r11",
    ]
    if diagnostics:
        null += ["inc QWORD PTR [rbx+2328]"]
    null += [
        f"cmp QWORD PTR [r10+{fields['JSRuntime.stack_limit']}], 0",
        "je null_proto_begin_done",
        f"add QWORD PTR [r10+{fields['JSRuntime.stack_limit']}], r11",
        "null_proto_begin_done:",
        "lea rax, [r12+2]",
        "mov QWORD PTR [rbp+48], rax",
        "mov QWORD PTR [rsp+48], 0",
        "mov QWORD PTR [rsp+56], 2",
        # A live frame's operand storage never moves during C allocation.
        # Write the hidden JSValue result directly there, avoiding a SIMD
        # reload that overlaps the callee's two scalar return stores.
        "mov rcx, r13",
        "mov rdx, rsi",
        "lea r8, [rsp+48]",
        "mov r9d, 1",
        "call JS_FrameNewNullObject",
        "mov r10, QWORD PTR [rbx+56]",
        "mov rax, QWORD PTR [rbx+32]",
        f"mov rdx, QWORD PTR [r10+{fields['JSRuntime.stack_limit']}]",
        f"cmp rax, QWORD PTR [rbx+{committed}]",
        "jne null_proto_refresh",
        f"cmp rdx, QWORD PTR [rbx+{shared}]",
        "je null_proto_finish_done",
        "null_proto_refresh:",
        f"mov QWORD PTR [rbx+{committed}], rax",
        f"mov QWORD PTR [rbx+{shared}], rdx",
        "test rdx, rdx",
        "jz null_proto_unlimited",
        "sub rdx, rax",
        "null_proto_unlimited:",
        f"mov QWORD PTR [rbx+{native}], rdx",
    ]
    if diagnostics:
        null += ["inc QWORD PTR [rbx+2336]"]
    null += [
        "null_proto_finish_done:",
        "add r12, 2",
        "mov QWORD PTR [rbx+16], r12",
        "cmp QWORD PTR [r13+8], 6",
        "je null_proto_exception",
        "add r13, 16",
        "mov QWORD PTR [rbx+24], r13",
        "movzx eax, BYTE PTR [r12]",
        "jmp QWORD PTR [rdi+rax*8]",
        "null_proto_exception:",
        f"mov BYTE PTR [rbx+{pending}], 1",
        "jmp interp_slow",
    ]
    masm += [".qjscold SEGMENT ALIGN(16) 'CODE'"]
    gas += ['.section .qjsleaf,"xr"']
    for name, lines in ((thunk, body), (cold, null)):
        masm += ["ALIGN 16", "PUBLIC " + name + ", " + name + "_end", name + " PROC"]
        gas += [
            ".p2align 4",
            ".globl " + name + ", " + name + "_end",
            ".def " + name + "; .scl 2; .type 32; .endef",
            name + ":",
        ]
        for line in lines:
            masm += [
                line[:-1] + "::"
                if line.endswith(":")
                else line.replace("jmp interp_slow", "jmp NEAR PTR interp_slow")
            ]
            gas += [line]
        masm += [name + "_end LABEL BYTE", name + " ENDP"]
        gas += [name + "_end:"]
    masm += [
        "ALIGN 4",
        thunk + "_unwind LABEL BYTE",
        "DB 1, null_validate_alloc - " + thunk + ", 2, 0",
        "DB null_validate_alloc - " + thunk + ", 1",
        "DW 23",
        "PUBLIC JS_FrameNullProtoDisable",
        "JS_FrameNullProtoDisable LABEL BYTE",
        'DB "QJS_DISABLE_NATIVE_NULL_PROTO", 0',
        ".qjscold ENDS",
        ".pdata$zzqjscold SEGMENT ALIGN(4) READONLY 'DATA'",
        "DD IMAGEREL " + thunk + ", IMAGEREL " + thunk + "_end, IMAGEREL " + thunk + "_unwind",
        "DD IMAGEREL "
        + cold
        + ", IMAGEREL "
        + cold
        + "_end, IMAGEREL JS_FrameInterpPropertyCold_unwind",
        ".pdata$zzqjscold ENDS",
        "END",
    ]
    gas += [
        ".p2align 2",
        thunk + "_unwind:",
        ".byte 1, null_validate_alloc - " + thunk + ", 2, 0",
        ".byte null_validate_alloc - " + thunk + ", 1",
        ".short 23",
        ".globl JS_FrameNullProtoDisable",
        "JS_FrameNullProtoDisable:",
        '.asciz "QJS_DISABLE_NATIVE_NULL_PROTO"',
        '.section .pdata$zzqjscold,"dr"',
        ".p2align 2",
        ".rva " + thunk + ", " + thunk + "_end, " + thunk + "_unwind",
        ".rva " + cold + ", " + cold + "_end, JS_FrameInterpPropertyCold_unwind",
    ]
