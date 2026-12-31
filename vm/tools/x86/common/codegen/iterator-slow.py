"""Reuse the dense-array guard at the inherited C slow-dispatch call site.

The caller owns SF/PC/SP publication and its C quota boundary. This helper
commits only idx/value/done on a hit; completion and every miss use the exact
original helper selected by the extracted private header, with its typed ABI.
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
from pathlib import Path
import argparse, hashlib, json, struct

sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()


def module(source, name):
    import importlib.util

    sp = importlib.util.spec_from_file_location(
        "iterator_slow_" + name.replace("-", "_"), _frame_tool_path(name + ".py")
    )
    m = importlib.util.module_from_spec(sp)
    sp.loader.exec_module(m)
    return m


def generate(source, build, out):
    inherited = _frame_generated_file(build, "quickjs-interpreter-iterator-fast.c")
    text = inherited.read_text(encoding="utf-8")
    prefix = text[: text.index("#define ITERATOR_KIND(b)")].replace(
        'section(".qjsitfa")', 'section(".qjsitsl")'
    )
    start = text.index("    JSObject *method,*iterator,*array;")
    end = text.index("    frame->saved_sp=sp;", start)
    guard = text[start:end]
    declaration = guard[: guard.index("    if (!(ITERATOR_KIND(b)&2)")]
    checks = guard[len(declaration) :]
    body = r"""
#define ITERATOR_KIND(b) (((unsigned char *)(b))[offsetof(JSFunctionBytecode,byte_code_buf)-2])
_Static_assert(sizeof(JSGCObjectHeader)==QJS_ABI_SIZE_JSGCObjectHeader &&
               offsetof(JSFunctionBytecode,byte_code_buf)==QJS_ABI_OFF_JSFunctionBytecode_byte_code_buf,
               "slow iterator controls occupy measured bytecode padding");
extern int qjs_frame_iterator_legacy_next(JSContext *ctx,JSValue *sp,int offset);
FRAME_CODE int JS_FrameIteratorSlowNext(JSContext *ctx,JSValue *sp,int offset)
{
    JSStackFrame *sf=ctx->rt->current_stack_frame;
    JSFunctionBytecode *b;
    JSObject *function;
DECLARATION
    /* No upcast of an arbitrary public stack frame to the private frame ABI.
       The active function is a strong root and supplies its live bytecode. */
    if (!sf || !JS_IsObject(sf->cur_func))goto slow;
    function=JS_VALUE_GET_OBJ(sf->cur_func);
    if (function->class_id!=JS_CLASS_BYTECODE_FUNCTION)goto slow;
    b=function->u.func.function_bytecode;
    if ((ITERATOR_KIND(b)&3)!=3)goto slow;
    /* Scope the ablation to bytecodes that actually reach this call site.
       Ordinary roots and inherited validation entries remain untouched. */
    if (!(ITERATOR_KIND(b)&16)) {
        ITERATOR_KIND(b)|=16;
        if (!getenv("QJS_DISABLE_FRAME_ARRAY_ITERATOR_SLOW"))ITERATOR_KIND(b)|=8;
    }
    if (!(ITERATOR_KIND(b)&8))goto slow;
CHECKS
    it->idx=idx+1;
    sp[0]=js_dup(array->u.array.u.values[idx]);
    sp[1]=js_bool(false);
    return 0;
slow:
    return qjs_frame_iterator_legacy_next(ctx,sp,offset);
}
""".replace("DECLARATION", declaration.rstrip()).replace("CHECKS", checks.rstrip())
    legacy_target = expose_legacy(source, build)
    body = body.replace("qjs_frame_iterator_legacy_next", legacy_target)
    out.write_text(prefix + body, encoding="utf-8")
    (_frame_generated_file(build, "quickjs-interpreter-iterator-slow-source.json")).write_text(
        json.dumps(
            dict(
                generated_sha256=sha(out),
                inherited_fast_source_sha256=sha(inherited),
                guard_source_sha256=hashlib.sha256(guard.encode()).hexdigest(),
                guard_policy="Byte-for-byte inherited live array guards, plus independent C-slow ablation.",
                configuration_bits=dict(
                    inherited_extended=1,
                    inherited_array_enabled=2,
                    inherited_initialized=4,
                    slow_enabled=8,
                    slow_initialized=16,
                ),
                ownership="Commit idx and two existing stack slots only; original caller owns publication, quota, completion and exceptions.",
                legacy_alias=legacy_target,
                legacy_provider="Verified exact original core helper or the inherited private js_for_of_next copy; unchanged typed ABI.",
            ),
            indent=2,
        )
        + "\n"
    )
