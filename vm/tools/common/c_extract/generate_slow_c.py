"""Generate the one-step C boundary from the experimental frame executor.

There is a single source for ownership, validation, arity growth, unwind and
all C opcode semantics. The native VM calls this step directly and keeps its
own nonvolatile register activation alive across the slow call.
"""

import sys as _frame_sys
from pathlib import Path as _FramePath

_frame_tools_root = str(_FramePath(__file__).resolve().parents[2])
if _frame_tools_root not in _frame_sys.path:
    _frame_sys.path.insert(0, _frame_tools_root)
from common.paths import (
    activate_tools as _frame_activate_tools,
    tool_path as _frame_tool_path,
    source_file as _frame_source_file,
    source_text as _frame_source_text,
    generated_file as _frame_generated_file,
    project_root as _frame_project_root,
    build_file as _frame_build_file,
)

_frame_activate_tools()
import argparse
import re
from pathlib import Path

COUNTERS = """pushes arities cache_hits cache_misses bridges borrowed_values
copied_values windows window_fallbacks window_bytes shallow_values cross_windows
window_helpers peak_bytes depth max_depth""".split()

NUMERIC_OPS = (
    "add",
    "sub",
    "mul",
    "div",
    "mod",
    "lt",
    "lte",
    "gt",
    "gte",
    "eq",
    "neq",
    "strict_eq",
    "strict_neq",
)


def numeric_bodies(source):
    """Isolate the existing opcode text; do not reimplement its coercion rules."""
    text = _frame_source_text(source, "quickjs-interpreter-ops.h")
    matches = list(re.finditer(r"^        CASE\(OP_(\w+)\):\n", text, re.M))
    blocks = {
        m[1]: text[m.end() : matches[i + 1].start() if i + 1 < len(matches) else len(text)]
        for i, m in enumerate(matches)
    }
    shared = blocks["pow"]
    assert shared.lstrip().startswith("binary_arith_slow:")
    bodies = {
        name: blocks[name] + (shared if name != "add" else "")
        for name in ("add", "sub", "mul", "div", "mod")
    }
    start = text.index("#define OP_CMP(")
    end = text.index("\n\n", start)
    macro = text[start:end].splitlines()
    assert "CASE(opcode)" in macro[1] and "BREAK" in macro[-1]
    comparison = "\n".join(line.rstrip().removesuffix("\\").rstrip() for line in macro[2:]) + ";\n"
    for name in NUMERIC_OPS[5:]:
        call = re.search(r"OP_CMP\(OP_" + name + r",\s*([^,]+),\s*(.*?)\);", text)
        assert call, name
        bodies[name] = comparison.replace("binary_op", call[1]).replace("slow_call", call[2])
    assert set(bodies) == set(NUMERIC_OPS)
    return bodies


def numeric_boundaries(source):
    output = []
    for name, body in numeric_bodies(source).items():
        output.append(
            """
/* One opcode, original ownership/coercion body, no interpreter-allocation switch. */
FRAME_OPCODE_CODE int JS_FrameInterpOp_"""
            + name
            + """(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSStackFrame *sf = &frame->sf;
    JSContext *ctx = frame->bytecode->realm;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc + 1;
"""
        )
        if name not in ("add", "eq", "neq", "strict_eq", "strict_neq"):
            output.append("    const int opcode = OP_" + name + ";\n")
        output.append("""#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY
    js_frame_begin_c(state);
#endif
    sf->cur_pc = pc;
    /* Ordinary frame values are owned references, as in the original VM.
     * Publish SP in state; cur_sp remains the suspended-frame cursor. */
""")
        output.append(body.replace("BREAK", "goto numeric_done"))
        output.append("""numeric_done:
    state->pc = pc;
    state->sp = sp;
#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY
    js_frame_finish_c(state);
#endif
    return 0;
exception:
    state->pc = pc;
    state->sp = sp;
    state->exception_pending = true;
#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY
    /* Commit before the generic unwind begins another C boundary. */
    js_frame_finish_c(state);
#endif
    return JS_FrameInterpSlow(state);
}
""")
    return "".join(output)


PROPERTY_OPS = ("get_field", "get_field2", "put_field", "drop", "call_constructor")


def property_bodies(source):
    text = _frame_source_text(source, "quickjs-interpreter-ops.h")
    matches = list(re.finditer(r"^        CASE\(OP_(\w+)\):\n", text, re.M))
    blocks = {
        m[1]: text[m.end() : matches[i + 1].start() if i + 1 < len(matches) else len(text)]
        for i, m in enumerate(matches)
    }
    return {name: blocks[name] for name in PROPERTY_OPS}


ACCESSOR_FASTPATH_C = r"""
#if (defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)) && \
    defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) && defined(QJS_PROPERTY_IC) && \
    !defined(QJS_INTERP_FRAME_DIAGNOSTICS)
/* Zero-TLS Direct Child JSFrame Push for non-trivial JS_IC_GETTER sites.
 * Reuses the existing per-callsite JSPropertyICSite (preserving JS_IC_GETTER_FIELD/BOOL
 * and adding zero prototype walks on ordinary data properties). */
static inline int qjs_fast_get_field_accessor(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    JSPropertyIC *pic = b->property_ic;
    if (unlikely(!js_property_ic_is_ptr(pic)))
        return 0;
    uint32_t idx = (uint32_t)(state->pc - b->byte_code_buf) >> 2;
    if (unlikely(idx >= pic->map_count))
        return 0;
    JSPropertyICSite *site = pic->map[idx];
    if (unlikely(!site || ((uintptr_t)site & 1u) || site->megamorphic || site->count == 0))
        return 0;
    if (likely(site->primary.kind != JS_IC_GETTER && site->count == 1))
        return 0;

    JSValue *sp = state->sp;
    JSValue obj_val = sp[-1];
    if (unlikely(JS_VALUE_GET_TAG(obj_val) != JS_TAG_OBJECT))
        return 0;
    JSObject *obj = JS_VALUE_GET_OBJ(obj_val);
    JSRuntime *rt = state->rt;
    JSContext *ctx = b->realm;
    uint64_t epoch = rt->property_ic_epoch;
    if (unlikely(obj->is_exotic || !epoch || rt->property_ic_mode != 1 ||
                 ctx->interrupt_counter <= 2 || rt->dump_flags || FRAME_CHECKPOINT(frame)))
        return 0;

    JSPropertyICWay *way = NULL;
    if (site->primary.shape == obj->shape) {
        if (site->primary.kind == JS_IC_GETTER && site->primary.epoch == epoch)
            way = &site->primary;
    } else if (site->count > 1 && site->secondary) {
        for (unsigned i = 0; i + 1 < site->count; i++) {
            JSPropertyICWay *w = &site->secondary[i];
            if (w->shape == obj->shape) {
                if (w->kind == JS_IC_GETTER && w->epoch == epoch)
                    way = w;
                break;
            }
        }
    }
    if (!way)
        return 0;

    JSObject *gh = way->holder ? way->holder : obj;
    JSObject *g = gh->prop[way->slot].u.getset.getter;
    if (unlikely(!g)) {
        sp[-1] = JS_UNDEFINED;
        JS_FreeValue(ctx, obj_val);
        state->pc += 5;
        ctx->interrupt_counter--;
        return 1;
    }
    if (unlikely(g->class_id != JS_CLASS_BYTECODE_FUNCTION || g->is_exotic))
        return 0;
    JSFunctionBytecode *gb = g->u.func.function_bytecode;
    if (unlikely(gb->realm != ctx || gb->func_kind != JS_FUNC_NORMAL ||
                 gb->is_derived_class_constructor || gb->arg_count != 0 ||
                 FRAME_CAPTURED_ARGS(gb) || !FRAME_SUPPORTED(gb)))
        return 0;

    JSValue *caller_limit =
        (JSValue *)((uint8_t *)frame + frame->frame_bytes - FRAME_CAPTURE_BYTES(b));
    if (unlikely(sp + 1 > caller_limit))
        return 0;

    size_t child_bytes = FRAME_HEADER_BYTES +
                         sizeof(JSValue) * ((size_t)gb->var_count + (size_t)gb->stack_size) +
                         FRAME_CAPTURE_BYTES(gb);
    JSFrameSegment *seg = state->segment;
    if (unlikely(child_bytes > seg->capacity - seg->used))
        return 0;
    if (unlikely(rt->stack_limit)) {
        size_t next_used = state->used_bytes + child_bytes;
        size_t extra = next_used > state->committed_bytes ? next_used - state->committed_bytes : 0;
        if (unlikely(js_check_stack_overflow(rt, extra + 4096)))
            return 0;
    }

    /* Push getter directly as a child JSFrame on the active register VM arena. */
    sp[0] = js_dup(JS_MKPTR(JS_TAG_OBJECT, g));
    sp += 1;
    frame->sf.cur_pc = state->pc + 5;
    frame->saved_sp = sp;
    frame->pending = 2;

    JSFrame *child = (JSFrame *)(seg->data + seg->used);
    seg->used += child_bytes;
    state->used_bytes += child_bytes;
    child->segment = seg;
    child->frame_bytes = (uint32_t)child_bytes;
    child->bytecode = gb;
    child->this_value = sp[-2];
    child->owned_args = 0;
    child->pending = 0;

    JSValue *cvars = (JSValue *)((uint8_t *)child + FRAME_HEADER_BYTES);
    for (int vi = 0; vi < gb->var_count; vi++)
        cvars[vi] = JS_UNDEFINED;
    JSValue *cstack = cvars + gb->var_count;

    JSStackFrame *csf = &child->sf;
    csf->prev_frame = &frame->sf;
    csf->cur_func = sp[-1];
    csf->arg_buf = sp;
    csf->var_buf = cvars;
    csf->arg_count = 0;
    csf->is_strict_mode = gb->is_strict_mode;
    csf->cur_pc = NULL;
    csf->cur_sp = NULL;
    FRAME_CLEAR_STACK_AUX(csf);
    FRAME_FLAGS(child) = 0;
    FRAME_ROOT(child) = 0;
    if (gb->var_ref_count) {
        csf->var_refs = (JSVarRef **)(cstack + gb->stack_size);
        csf->var_ref_count = gb->var_ref_count;
        for (int ri = 0; ri < gb->var_ref_count; ri++)
            csf->var_refs[ri] = NULL;
    } else {
        csf->var_refs = NULL;
        csf->var_ref_count = 0;
    }

    state->arities = 0;
    state->frame = child;
    state->pc = gb->byte_code_buf;
    state->sp = cstack;
    rt->current_stack_frame = csf;
    ctx->interrupt_counter--;
    return 1;
}
#endif
"""


def property_boundaries(
    source,
    *,
    arg_construct_condition="#if defined(QJS_FRAME_ARGUMENTS_CONSTRUCT_GUARD)",
):
    output = [ACCESSOR_FASTPATH_C]
    for name, body in property_bodies(source).items():
        output.append(
            "\n/* Original opcode body; no allocation/call switch on success. */\n"
            "FRAME_PROPERTY_CODE int JS_FrameInterpProperty_"
            + name
            + "(JSFrameRegisterState *state)\n{\n"
            "    JSFrame *frame = state->frame;\n"
            "    JSContext *ctx = frame->bytecode->realm;\n"
            "    JSValue *sp = state->sp;\n"
            "    uint8_t *pc = state->pc + 1;\n"
        )
        if name == "get_field":
            output.append(
                "#if (defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)) && "
                "defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) && "
                "defined(QJS_PROPERTY_IC) && !defined(QJS_INTERP_FRAME_DIAGNOSTICS)\n"
                "    if (qjs_fast_get_field_accessor(state))\n"
                "        return 0;\n"
                "#endif\n"
            )
        if name != "drop":
            output.append("    JSStackFrame *sf = &frame->sf;\n")
        if name in ("get_field", "get_field2", "put_field"):
            output.append(
                "#ifdef QJS_PROPERTY_IC\n    JSFunctionBytecode *b = frame->bytecode;\n#endif\n"
            )
        if name == "call_constructor":
            output.append(
                "    int call_argc, i;\n    JSValue *call_argv;\n"
                "    JSValue ret_val = JS_UNDEFINED;\n"
            )
        if name == "call_constructor":
            output.append(
                "#ifndef QJS_LINUX_REGISTER_FOUNDATION\n"
                "    extern int JS_FrameVarargsConstructCall(JSFrameRegisterState *);\n"
                "    int construct_event=JS_FrameVarargsConstructCall(state);\n"
                "    if (construct_event>=0)return construct_event;\n"
            )
            output.append(
                arg_construct_condition + "\n"
                "    extern int JS_FrameArgumentsConstructCall(JSFrameRegisterState *);\n"
                "    construct_event=JS_FrameArgumentsConstructCall(state);\n"
                "    if (construct_event>=0)return construct_event;\n#endif\n#endif\n"
            )
        output.append(
            "#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY\n    js_frame_begin_c(state);\n#endif\n"
        )
        output.append(body.replace("BREAK", "goto opcode_done"))
        output.append(
            "opcode_done:\n    state->pc = pc;\n    state->sp = sp;\n"
            "#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY\n    js_frame_finish_c(state);\n#endif\n    return 0;\n"
        )
        if name != "drop":
            output.append(
                "exception:\n    state->pc = pc;\n    state->sp = sp;\n"
                "    state->exception_pending = true;\n"
                "#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY\n    js_frame_finish_c(state);\n#endif\n"
                "    return JS_FrameInterpSlow(state);\n"
            )
        output.append("}\n")
    return "".join(output)


def without_register_blocks(text):
    lines, output, depth, skip = text.splitlines(), [], 0, None
    for line in lines:
        directive = line.strip()
        if directive.startswith("#if"):
            if directive == "#ifdef QJS_INTERP_FRAME_REGISTER_ABI":
                assert skip is None
                skip = depth
            depth += 1
        if skip is None:
            output.append(line)
        if directive.startswith("#endif"):
            depth -= 1
            if skip == depth:
                skip = None
    assert depth == 0 and skip is None
    return "\n".join(output) + "\n"


def generate(
    source,
    output,
    *,
    interpreter_text=None,
    arg_construct_condition="#if defined(QJS_FRAME_ARGUMENTS_CONSTRUCT_GUARD)",
):
    text = (
        _frame_source_text(source, "quickjs-interpreter-loop.h")
        if interpreter_text is None
        else interpreter_text
    )
    start = text.index("enter_frame:\n")
    end = text.index("exit_activation:\n", start)
    body = without_register_blocks(text[start:end])
    assert body.count("dispatch:\n") == 1
    body = body.replace(
        "dispatch:\n",
        "dispatch:\n"
        "#ifdef QJS_DEBUGGER\n"
        "    if (unlikely(dbg_saved_sf != NULL && sf == dbg_saved_sf && sf->cur_pc == dbg_set_pc))\n"
        "        sf->cur_pc=dbg_saved_pc;\n"
        "#endif\n"
        "    goto slow_step_done;\n"
        "execute_opcode:\n",
    )
    declarations = """/* Generated by tools/generate-slow.py; do not edit. */
FRAME_CODE int JS_FrameInterpSlow(JSFrameRegisterState *state)
{
    JSFrame *frame=state->frame, *parent;
    JSFrameSegment *segment=state->segment;
    JSRuntime *rt=state->rt;
    JSContext *caller_ctx=state->caller_ctx;
    JSStackFrame *sf=&frame->sf;
    JSFunctionBytecode *b=frame->bytecode;
    JSContext *ctx=b->realm;
#if defined(_MSC_VER)
    JSObject *p=JS_VALUE_GET_OBJ(sf->cur_func);
    JSVarRef **var_refs=p->u.func.var_refs;
#endif
    JSValue this_obj=frame->this_value, func_obj=sf->cur_func;
    JSValue *sp=state->sp, *arg_buf=sf->arg_buf, *var_buf=sf->var_buf;
    JSValue *stack_buf=var_buf+b->var_count, *local_buf, *pval, *call_argv;
    JSValue ret_val=JS_UNDEFINED;
    JSValueConst *incoming_argv;
    uint8_t *pc=state->pc;
    int incoming_argc, incoming_copy, opcode, i, call_argc, owned_args;
    int event=0;
#ifdef QJS_DEBUGGER
    uint8_t *dbg_saved_pc=NULL, *dbg_set_pc=NULL;
    JSStackFrame *dbg_saved_sf=NULL;
#endif
    size_t frame_size, used_bytes=state->used_bytes;
    JSFrameCallSite *sites=state->sites;
    uint8_t *cache_next=state->cache_next;
#undef CASE
#undef BREAK
#undef FRAME_NEXT
#if DIRECT_DISPATCH
    __extension__ static const void *const frame_dispatch_table[256] = {
#define FRAME_TARGET(id, label) &&frame_##label,
#include "src/common/call/quickjs-interpreter-dispatch.inc"
#undef FRAME_TARGET
        [OP_COUNT ... 255] = &&frame_invalid
    };
#define FRAME_NEXT() __extension__ ({ goto *frame_dispatch_table[opcode = *pc++]; });
#define CASE(op) frame_##op
#else
#define FRAME_NEXT() switch (opcode = *pc++)
#define CASE(op) case op
#endif
#define BREAK goto dispatch
"""
    declarations += "#ifdef QJS_INTERP_FRAME_DIAGNOSTICS\n"
    for name in COUNTERS:
        ctype = (
            "unsigned"
            if name in ("depth", "max_depth")
            else ("size_t" if name == "peak_bytes" else "uint64_t")
        )
        declarations += f"    {ctype} {name}=state->{name};\n"
    declarations += """#endif
#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY
    js_frame_begin_c(state);
#endif
    if (state->exception_pending) {
        state->exception_pending=false;
        goto exception;
    }
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_session_active(rt))) {
        dbg_saved_sf=sf;
        dbg_saved_pc=sf->cur_pc;
        dbg_set_pc=pc+1;
        sf->cur_pc=dbg_set_pc;
    }
#endif
    goto execute_opcode;
"""
    footer = """exit_activation:
    event=1;
slow_step_done:
    state->frame=frame;
    state->segment=segment;
    state->pc=pc;
    state->sp=sp;
    state->used_bytes=used_bytes;
    if (event) state->result=ret_val;
#ifdef QJS_INTERP_FRAME_DIAGNOSTICS
"""
    footer += "".join(f"    state->{name}={name};\n" for name in COUNTERS)
    footer += """#endif
#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY
    /* C kept the full quota exact, even when it pushed/unwound frames. Keep
     * that updated snapshot until native execution next crosses into C. */
    js_frame_finish_c(state);
#endif
    return event;
}
#undef CASE
#undef BREAK
#undef FRAME_NEXT
"""
    output.write_text(
        declarations
        + body
        + footer
        + numeric_boundaries(source)
        + property_boundaries(source, arg_construct_condition=arg_construct_condition)
    )
    print("Register Interp: generated C slow step from the single frame/semantic source")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    generate(args.source, args.output)
