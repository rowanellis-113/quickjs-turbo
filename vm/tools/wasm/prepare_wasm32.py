"""Generate the WASM32_TURBO Hot-Core Split-Loop interpreter from overlaid quickjs.c.

Transforms the build's fully overlaid JS_CallInternal (preserving Property IC,
Hybrid GC, Closure Templates, Bellard mixed-numbers, RegExp, Realm Isolation,
and Debugger hooks without modifying any pinned upstream source file) into:
  - A compact, zero-shadow-stack register-pinned hot loop (`qjs_wasm_hot_loop`)
    handling the ~80 hottest opcodes with In-Loop Arena Frame JS->JS calls,
    branch/loop fusion, NaN-boxed i64 arithmetic, and inline 32-bit IC/Array/
    TypedArray/GlobalCell fast paths
  - A single `noinline` `qjs_wasm_cold_step()` executing the verbatim overlaid
    JS_CallInternal switch body for all remaining opcodes & slow paths
  - Preserved `JS_CallInternalPortableFallback` for runtime `frame_backend=OFF`
  - Deterministic ABI & VM receipts for pregen and contract verification.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def put_text(path: Path, text: str) -> None:
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        with path.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)


def build_cold_step_function(call_lines: list[str]) -> str:
    """Wrap the verbatim overlaid SWITCH(pc) body inside noinline qjs_wasm_cold_step()."""
    sw_idx = next(
        i
        for i, l in enumerate(call_lines)
        if "SWITCH(pc)" in l and "{" in l and not l.lstrip().startswith("#")
    )
    exc_idx = next(
        i for i in range(sw_idx, len(call_lines)) if re.match(r"^\s*exception:", call_lines[i])
    )
    # Strip the closing `}` of the outer `for(;;)` right before `exception:`
    switch_block_lines = list(call_lines[sw_idx:exc_idx])
    while switch_block_lines and not switch_block_lines[-1].strip():
        switch_block_lines.pop()
    if switch_block_lines and switch_block_lines[-1].strip() == "}":
        switch_block_lines.pop()

    switch_body = "\n".join(switch_block_lines)
    # Replace `goto restart;` inside switch (if any) with BREAK
    switch_body = re.sub(r"\bgoto\s+restart\s*;", "BREAK;", switch_body)

    return (
        "static __attribute__((noinline)) int qjs_wasm_cold_step(QJSWasmFrame *wf, uint32_t op_in)\n"
        "{\n"
        "    JSRuntime *rt = wf->rt;\n"
        "    JSContext *ctx = wf->ctx;\n"
        "    JSContext *caller_ctx = wf->caller_ctx;\n"
        "    JSFunctionBytecode *b = wf->b;\n"
        "    JSStackFrame *sf = wf->sf;\n"
        "    JSValue *local_buf = wf->local_buf;\n"
        "    JSValue *stack_buf = wf->stack_buf;\n"
        "    JSValue *var_buf = wf->var_buf;\n"
        "    JSValue *arg_buf = wf->arg_buf;\n"
        "    JSVarRef **var_refs = wf->var_refs;\n"
        "    JSValueConst *argv = wf->argv;\n"
        "    JSValueConst func_obj = wf->func_obj;\n"
        "    JSValue this_obj = wf->this_obj;\n"
        "    JSValue new_target = wf->new_target;\n"
        "    int argc = wf->argc;\n"
        "    int flags = wf->flags;\n"
        "    JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);\n"
        "    uint8_t *pc = wf->cur_pc;\n"
        "    JSValue *sp = wf->cur_sp;\n"
        "    int opcode = (int)op_in;\n"
        "    int i = 0, call_argc = 0;\n"
        "    JSValue ret_val = JS_UNDEFINED, *pval = NULL, *call_argv = NULL;\n"
        "    (void)rt; (void)ctx; (void)caller_ctx; (void)b; (void)sf;\n"
        "    (void)local_buf; (void)stack_buf; (void)var_buf; (void)arg_buf;\n"
        "    (void)var_refs; (void)argv; (void)func_obj; (void)this_obj;\n"
        "    (void)new_target; (void)argc; (void)flags; (void)p; (void)i;\n"
        "    (void)call_argc; (void)ret_val; (void)pval; (void)call_argv;\n"
        "#undef SWITCH\n"
        "#undef CASE\n"
        "#undef DEFAULT\n"
        "#undef BREAK\n"
        "#define SWITCH(pc_) switch (opcode)\n"
        "#define CASE(op_) case op_\n"
        "#define DEFAULT default\n"
        "#define BREAK do { wf->cur_pc = pc; wf->cur_sp = sp; return QJS_WASM_STEP_CONTINUE; } while (0)\n"
        + switch_body
        + "\n"
        "    wf->cur_pc = pc;\n"
        "    wf->cur_sp = sp;\n"
        "    return QJS_WASM_STEP_CONTINUE;\n"
        "exception:\n"
        "    wf->cur_pc = pc;\n"
        "    wf->cur_sp = sp;\n"
        "    return qjs_wasm_cold_exception(wf);\n"
        "done_generator:\n"
        "    sf->cur_pc = pc;\n"
        "    sf->cur_sp = sp;\n"
        "    rt->current_stack_frame = sf->prev_frame;\n"
        "    wf->ret_val = ret_val;\n"
        "    qjs_wasm_next_wf = wf;\n"
        "    return QJS_WASM_STEP_RETURN;\n"
        "done:\n"
        "    wf->cur_pc = pc;\n"
        "    wf->cur_sp = sp;\n"
        "    return qjs_wasm_cold_done(wf, ret_val);\n"
        "#undef SWITCH\n"
        "#undef CASE\n"
        "#undef DEFAULT\n"
        "#undef BREAK\n"
        "}\n"
    )


def build_portable_wjit_loop(call_lines: list[str]) -> str:
    """Wrap the verbatim overlaid SWITCH(pc) loop as qjs_wasm_hot_loop() with WJIT OSR hooks."""
    sw_idx = next(
        i
        for i, l in enumerate(call_lines)
        if "SWITCH(pc)" in l and "{" in l and not l.lstrip().startswith("#")
    )
    exc_idx = next(
        i for i in range(sw_idx, len(call_lines)) if re.match(r"^\s*exception:", call_lines[i])
    )
    switch_block_lines = list(call_lines[sw_idx:exc_idx])
    while switch_block_lines and not switch_block_lines[-1].strip():
        switch_block_lines.pop()
    if switch_block_lines and switch_block_lines[-1].strip() == "}":
        switch_block_lines.pop()

    switch_body = "\n".join(switch_block_lines)
    poll_re = re.compile(r"if \(unlikely\(js_poll_interrupts\(ctx\)\)\)\s*\n\s*goto exception;")
    poll_replacement = (
        "if (unlikely(--ctx->interrupt_counter <= 0)) {\n"
        "                sf->cur_pc = (pc < b->byte_code_buf + b->byte_code_len) ? pc + 1 : pc;\n"
        "                if (unlikely(__js_poll_interrupts(ctx))) {\n"
        "                    pc = sf->cur_pc;\n"
        "                    goto exception;\n"
        "                }\n"
        "                if (unlikely(b->wjit_state != 1u /* QJS_WJIT_DECLINED */))\n"
        "                    goto do_wjit_osr;\n"
        "            }"
    )
    switch_body, n_polls = poll_re.subn(poll_replacement, switch_body)
    if n_polls == 0:
        dbg_poll_re = re.compile(
            r"if \(unlikely\(qjs_debug_poll_interrupts_at\(ctx, sf, dbg_pc_\)\)\)\s*\n\s*goto exception;"
        )
        dbg_poll_replacement = (
            "if (unlikely(--ctx->interrupt_counter <= 0)) {\n"
            "                uint8_t *_wjit_saved_pc = sf->cur_pc;\n"
            "                uint8_t *_wjit_poll_pc = unlikely(qjs_debug_session_active(rt))\n"
            "                    ? (uint8_t *)(uintptr_t)dbg_pc_\n"
            "                    : ((pc < b->byte_code_buf + b->byte_code_len) ? pc + 1 : pc);\n"
            "                sf->cur_pc = _wjit_poll_pc;\n"
            "                if (unlikely(__js_poll_interrupts(ctx))) {\n"
            "                    pc = sf->cur_pc;\n"
            "                    goto exception;\n"
            "                }\n"
            "                if (sf->cur_pc == _wjit_poll_pc)\n"
            "                    sf->cur_pc = _wjit_saved_pc;\n"
            "                if (unlikely(b->wjit_state != 1u /* QJS_WJIT_DECLINED */ &&\n"
            "                             !qjs_debug_session_active(rt) && !qjs_debug_use_debug_interp(rt)))\n"
            "                    goto do_wjit_osr;\n"
            "            }"
        )
        switch_body, n_polls = dbg_poll_re.subn(dbg_poll_replacement, switch_body)
    if n_polls < 7:
        raise RuntimeError(
            f"prepare_wasm32.py (--portable-wjit): expected >=7 branch poll sites, got {n_polls}"
        )

    return (
        "static __attribute__((noinline)) JSValue qjs_wasm_hot_loop(QJSWasmFrame *wf)\n"
        "{\n"
        "    JSRuntime *rt = wf->rt;\n"
        "    JSContext *ctx = wf->ctx;\n"
        "    JSContext *caller_ctx = wf->caller_ctx;\n"
        "    JSFunctionBytecode *b = wf->b;\n"
        "    JSStackFrame *sf = wf->sf;\n"
        "    JSValue *local_buf = wf->local_buf;\n"
        "    JSValue *stack_buf = wf->stack_buf;\n"
        "    JSValue *var_buf = wf->var_buf;\n"
        "    JSValue *arg_buf = wf->arg_buf;\n"
        "    JSVarRef **var_refs = wf->var_refs;\n"
        "    JSValueConst *argv = wf->argv;\n"
        "    JSValueConst func_obj = wf->func_obj;\n"
        "    JSValue this_obj = wf->this_obj;\n"
        "    JSValue new_target = wf->new_target;\n"
        "    int argc = wf->argc;\n"
        "    int flags = wf->flags;\n"
        "    JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);\n"
        "    uint8_t *pc = wf->cur_pc;\n"
        "    JSValue *sp = wf->cur_sp;\n"
        "    int opcode = 0, i = 0, call_argc = 0;\n"
        "    JSValue ret_val = JS_UNDEFINED, *pval = NULL, *call_argv = NULL;\n"
        "    (void)rt; (void)ctx; (void)caller_ctx; (void)b; (void)sf;\n"
        "    (void)local_buf; (void)stack_buf; (void)var_buf; (void)arg_buf;\n"
        "    (void)var_refs; (void)argv; (void)func_obj; (void)this_obj;\n"
        "    (void)new_target; (void)argc; (void)flags; (void)p; (void)i;\n"
        "    (void)call_argc; (void)ret_val; (void)pval; (void)call_argv;\n"
        "#undef SWITCH\n"
        "#undef CASE\n"
        "#undef DEFAULT\n"
        "#undef BREAK\n"
        "#define SWITCH(pc_) switch (opcode = *(pc_)++)\n"
        "#define CASE(op_) case op_\n"
        "#define DEFAULT default\n"
        "#define BREAK break\n"
        "restart:\n"
        "    for (;;) {\n" + switch_body + "\n"
        "    }\n"
        "do_wjit_osr:\n"
        "    {\n"
        "        wf->cur_pc = pc;\n"
        "        wf->cur_sp = sp;\n"
        "        int _wrc = qjs_wjit_dispatch_cold(wf, (uint32_t)(pc - b->byte_code_buf));\n"
        "        if (_wrc >= 0) {\n"
        "            if (likely(_wrc == 0 /* QJS_WJIT_RET_DONE */)) {\n"
        "                ret_val = wf->ret_val;\n"
        "                sp = wf->cur_sp;\n"
        "                goto done;\n"
        "            }\n"
        "            pc = wf->cur_pc;\n"
        "            sp = wf->cur_sp;\n"
        "            if (unlikely(_wrc == 2 /* QJS_WJIT_RET_EXC */))\n"
        "                goto exception;\n"
        "        }\n"
        "        if (unlikely(b->wjit_state == 0u /* QJS_WJIT_COLD */ && ctx->interrupt_counter > 64))\n"
        "            ctx->interrupt_counter = 64;\n"
        "        goto restart;\n"
        "    }\n"
        "exception:\n"
        "    wf->cur_pc = pc;\n"
        "    wf->cur_sp = sp;\n"
        "    if (qjs_wasm_cold_exception(wf) == QJS_WASM_STEP_RETURN)\n"
        "        return qjs_wasm_next_wf->ret_val;\n"
        "    return JS_UNINITIALIZED;\n"
        "done_generator:\n"
        "    sf->cur_pc = pc;\n"
        "    sf->cur_sp = sp;\n"
        "    rt->current_stack_frame = sf->prev_frame;\n"
        "    wf->ret_val = ret_val;\n"
        "    qjs_wasm_next_wf = wf;\n"
        "    return ret_val;\n"
        "done:\n"
        "    wf->cur_pc = pc;\n"
        "    wf->cur_sp = sp;\n"
        "    if (qjs_wasm_cold_done(wf, ret_val) == QJS_WASM_STEP_RETURN)\n"
        "        return qjs_wasm_next_wf->ret_val;\n"
        "    return JS_UNINITIALIZED;\n"
        "#undef SWITCH\n"
        "#undef CASE\n"
        "#undef DEFAULT\n"
        "#undef BREAK\n"
        "}\n"
    )


def build_wasm_entry_function(prologue_lines: list[str], *, portable_wjit: bool = False) -> str:
    """Build the WASM32_TURBO JS_CallInternal entry wrapper preserving prologue & fallback."""
    body_start = next(
        i
        for i, l in enumerate(prologue_lines)
        if "qjs_debug_use_debug_interp" in l or "js_poll_interrupts(caller_ctx)" in l
    )
    prefix_lines = []
    skip_macro_block = False
    for l in prologue_lines[:body_start]:
        s = l.lstrip()
        if s.startswith("#if !DIRECT_DISPATCH"):
            skip_macro_block = True
            continue
        if skip_macro_block:
            if s.startswith("#endif"):
                skip_macro_block = False
            continue
        if any(
            s.startswith(k)
            for k in (
                "#define DUMP_BYTECODE_OR_DONT",
                "#ifdef ENABLE_DUMPS // JS_DUMP_BYTECODE_STEP",
            )
        ):
            skip_macro_block = s.startswith("#ifdef")
            continue
        prefix_lines.append(l)
    prefix = "\n".join(prefix_lines)

    rest = "\n".join(prologue_lines[body_start:])
    rest = re.sub(r"\n\s*restart:\s*\n\s*for\s*\(\s*;\s*;\s*\)\s*\{[\s\S]*$", "", rest)

    wf_init_gen = """            QJSWasmFrame wf_s;
            wf_s.rt = rt;
            wf_s.ctx = ctx;
            wf_s.caller_ctx = caller_ctx;
            wf_s.b = b;
            wf_s.sf = sf;
            wf_s.local_buf = local_buf;
            wf_s.stack_buf = stack_buf;
            wf_s.var_buf = var_buf;
            wf_s.arg_buf = arg_buf;
            wf_s.var_refs = var_refs;
            wf_s.argv = argv;
            wf_s.cur_pc = pc;
            wf_s.cur_sp = sp;
            wf_s.func_obj = sf->cur_func;
            wf_s.this_obj = unsafe_unconst(this_obj);
            wf_s.new_target = unsafe_unconst(new_target);
            wf_s.ret_val = JS_UNDEFINED;
            wf_s.argc = argc;
            wf_s.flags = flags;
            wf_s.arg_allocated_size = 0;
            wf_s.caller_wf = NULL;
            wf_s.caller_pc = NULL;
            wf_s.caller_sp = NULL;
            wf_s.arena_mark = NULL;
            wf_s.caller_free_count = 0;
            wf_s.caller_is_tail = 0;
            if (s->throw_flag) {
                int rc = qjs_wasm_cold_exception(&wf_s);
                if (rc == QJS_WASM_STEP_RETURN)
                    return wf_s.ret_val;
                return qjs_wasm_run_loop(qjs_wasm_next_wf);
            }
            return qjs_wasm_run_loop(&wf_s);"""

    rest = re.sub(
        r"            if \(s->throw_flag\)\s*\n\s*goto exception;\s*\n\s*else\s*\n\s*goto restart;",
        wf_init_gen,
        rest,
        count=1,
    )

    fallback_guard = (
        ""
        if portable_wjit
        else (
            "    if (unlikely(!qjs_wasm_frame_active(rt)))\n"
            "        return JS_CallInternalPortableFallback(caller_ctx, func_obj, this_obj, "
            "new_target, argc, argv, flags);\n"
        )
    )
    if "qjs_debug_use_debug_interp(rt)" in rest:
        if fallback_guard:
            rest = re.sub(
                r"(if \(unlikely\(qjs_debug_use_debug_interp\(rt\)\)\)[^\n]+\n)",
                r"\1" + fallback_guard,
                rest,
                count=1,
            )
        rest = rest.replace(
            "if (unlikely(argc < b->arg_count || (flags & JS_CALL_FLAG_COPY_ARGV)))",
            "if (unlikely(argc < b->arg_count || (flags & JS_CALL_FLAG_COPY_ARGV) || qjs_debug_session_active(rt)))",
            1,
        )
    elif fallback_guard:
        rest = fallback_guard + rest

    wf_launch = """    (void)opcode;
    (void)ret_val;
    (void)pval;
    QJSWasmFrame wf_s;
    wf_s.rt = rt;
    wf_s.ctx = ctx;
    wf_s.caller_ctx = caller_ctx;
    wf_s.b = b;
    wf_s.sf = sf;
    wf_s.local_buf = local_buf;
    wf_s.stack_buf = stack_buf;
    wf_s.var_buf = var_buf;
    wf_s.arg_buf = arg_buf;
    wf_s.var_refs = var_refs;
    wf_s.argv = argv;
    wf_s.cur_pc = pc;
    wf_s.cur_sp = sp;
    wf_s.func_obj = unsafe_unconst(func_obj);
    wf_s.this_obj = unsafe_unconst(this_obj);
    wf_s.new_target = unsafe_unconst(new_target);
    wf_s.ret_val = JS_UNDEFINED;
    wf_s.argc = argc;
    wf_s.flags = flags;
    wf_s.arg_allocated_size = arg_allocated_size;
    wf_s.caller_wf = NULL;
    wf_s.caller_pc = NULL;
    wf_s.caller_sp = NULL;
    wf_s.arena_mark = NULL;
    wf_s.caller_free_count = 0;
    wf_s.caller_is_tail = 0;
    return qjs_wasm_run_loop(&wf_s);
}
"""
    return prefix + "\n" + rest + "\n" + wf_launch


def generate(
    source_root: Path,
    build_root: Path,
    output_dir: Path,
    *,
    debug_build: bool,
    portable_wjit: bool = False,
) -> dict:
    output_dir.mkdir(parents=True, exist_ok=True)
    backport_core = build_root / "generated/backports/quickjs.c"
    if not backport_core.is_file():
        raise FileNotFoundError(f"Missing backported core input: {backport_core}")

    raw_text = backport_core.read_text(encoding="utf-8")

    if portable_wjit:
        wjit_macro_hdr = (
            "\n#if defined(QJS_WASM_JIT) && QJS_WASM_JIT\n"
            "#define QJS_WASM_JIT_ACTIVE 1\n"
            "#else\n"
            "#define QJS_WASM_JIT_ACTIVE 0\n"
            "#endif\n"
        )
    else:
        wjit_macro_hdr = (
            "\n#if defined(QJS_WASM_JIT) && QJS_WASM_JIT && "
            "!((defined(QJS_WASM_FALLBACK_PORTABLE) && QJS_WASM_FALLBACK_PORTABLE) || "
            "(defined(QJS_WASM_TAILCALL) && !QJS_WASM_TAILCALL))\n"
            "#define QJS_WASM_JIT_ACTIVE 1\n"
            "#else\n"
            "#define QJS_WASM_JIT_ACTIVE 0\n"
            "#endif\n"
        )

    bc_field_old = "    uint8_t backtrace_barrier : 1; /* stop backtrace on this function */"
    bc_field_new = (
        "    uint8_t backtrace_barrier : 1; "
        "uint8_t wjit_state : 4; uint16_t wjit_slot; /* 0-byte padding WJIT slot */"
    )
    if raw_text.count(bc_field_old) != 1:
        raise RuntimeError("prepare_wasm32.py: unexpected JSFunctionBytecode bitfield anchor")
    raw_text = raw_text.replace(bc_field_old, bc_field_new, 1)

    bc_end_old = "} JSFunctionBytecode;"
    bc_end_new = (
        "} JSFunctionBytecode;\n"
        "_Static_assert(offsetof(JSFunctionBytecode, byte_code_buf) == sizeof(JSGCObjectHeader) + 4, "
        '"WASM-JIT bitfield adds 0 bytes to JSFunctionBytecode");'
        + wjit_macro_hdr
        + "#if QJS_WASM_JIT_ACTIVE\n"
        "static void qjs_wjit_free_func(JSRuntime *rt, JSFunctionBytecode *b);\n"
        "static void qjs_wjit_free_runtime(JSRuntime *rt);\n"
        "#endif"
    )
    if raw_text.count(bc_end_old) != 1:
        raise RuntimeError("prepare_wasm32.py: unexpected JSFunctionBytecode end anchor")
    raw_text = raw_text.replace(bc_end_old, bc_end_new, 1)

    free_rt_old = "    qjs_runtime_drain_fast_pools(rt);\n    JS_RunGC(rt);"
    free_rt_new = (
        "    qjs_runtime_drain_fast_pools(rt);\n    JS_RunGC(rt);\n"
        "#if QJS_WASM_JIT_ACTIVE\n"
        "    qjs_wjit_free_runtime(rt);\n"
        "#endif"
    )
    if raw_text.count(free_rt_old) != 1:
        raise RuntimeError("prepare_wasm32.py: unexpected JS_FreeRuntime JS_RunGC anchor")
    raw_text = raw_text.replace(free_rt_old, free_rt_new, 1)

    free_bc_old = "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{"
    free_bc_new = (
        "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n"
        "#if QJS_WASM_JIT_ACTIVE\n"
        "    if (unlikely(b->wjit_state >= 2))\n"
        "        qjs_wjit_free_func(rt, b);\n"
        "#endif"
    )
    if raw_text.count(free_bc_old) != 1:
        raise RuntimeError("prepare_wasm32.py: unexpected free_function_bytecode anchor")
    raw_text = raw_text.replace(free_bc_old, free_bc_new, 1)

    lines = raw_text.splitlines()

    start = next(
        i
        for i, l in enumerate(lines)
        if l.startswith("static JSValue JS_CallInternal(JSContext *caller_ctx")
    )
    end = next(i for i in range(start + 1, len(lines)) if lines[i] == "}")
    call_lines = lines[start : end + 1]

    sw_idx = next(
        i
        for i, l in enumerate(call_lines)
        if "SWITCH(pc)" in l and "{" in l and not l.lstrip().startswith("#")
    )
    prologue = call_lines[:sw_idx]

    if portable_wjit:
        wasm_parts = [
            "/* Generated by vm/tools/wasm/prepare_wasm32.py --portable-wjit; do not edit directly. */",
            '#include "src/wasm/wasm32-runtime.inc"',
            "",
            build_portable_wjit_loop(call_lines),
            "",
            build_wasm_entry_function(prologue, portable_wjit=True),
        ]
        out_core = output_dir / "quickjs-wasm32-portable.c"
        out_text = (
            "\n".join(
                [
                    *lines[:start],
                    "\n".join(wasm_parts),
                    *lines[end + 1 :],
                    "",
                    "#if QJS_WASM_JIT_ACTIVE",
                    '#include "src/wasm/wjit-ir.inc"',
                    '#include "src/wasm/wjit-wasm-emit.inc"',
                    "#endif",
                ]
            )
            + "\n"
        )
        put_text(out_core, out_text)
        tlr_patch = source_root / "src/talaria/vm-bridge/patch_native_zf.py"
        if tlr_patch.is_file():
            subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(tlr_patch),
                    "--backend",
                    "wasm32",
                    "--native-dir",
                    str(output_dir),
                    "--backports-dir",
                    str(backport_core.parent),
                ],
                check=True,
            )
        receipt = {
            "schema": 1,
            "backend": "PORTABLE",
            "architecture": "portable-wjit",
            "backport_core_sha256": sha256_bytes(backport_core.read_bytes()),
            "wasm_core_sha256": sha256_bytes(out_core.read_bytes()),
            "debug_build": debug_build,
        }
        put_text(output_dir / "WASM-PORTABLE-WJIT.json", json.dumps(receipt, indent=2) + "\n")
        print(f"WASM32_PORTABLE_WJIT_GENERATED debug={debug_build}")
        return receipt

    fallback_lines = [
        call_lines[0].replace("JS_CallInternal(", "JS_CallInternalPortableFallback(", 1),
        *call_lines[1:],
    ]

    portable_guard_open = (
        "#if (defined(QJS_WASM_FALLBACK_PORTABLE) && QJS_WASM_FALLBACK_PORTABLE) || "
        "(defined(QJS_WASM_TAILCALL) && !QJS_WASM_TAILCALL)"
    )
    wasm_parts = [
        portable_guard_open,
        "\n".join(call_lines),
        "#else",
        "\n".join(fallback_lines),
        "",
        "/* Generated by vm/tools/wasm/prepare_wasm32.py; do not edit directly. */",
        '#include "interpreter-private-abi.h"',
        '#include "src/wasm/wasm32-runtime.inc"',
        "",
        build_cold_step_function(call_lines),
        "",
        build_wasm_entry_function(prologue),
        "#endif",
    ]

    out_core = output_dir / "quickjs-wasm32.c"
    out_text = (
        "\n".join(
            [
                *lines[:start],
                "\n".join(wasm_parts),
                *lines[end + 1 :],
                "",
                "#if !((defined(QJS_WASM_FALLBACK_PORTABLE) && QJS_WASM_FALLBACK_PORTABLE) || "
                "(defined(QJS_WASM_TAILCALL) && !QJS_WASM_TAILCALL))",
                "#if QJS_WASM_JIT_ACTIVE",
                '#include "src/wasm/wjit-ir.inc"',
                '#include "src/wasm/wjit-wasm-emit.inc"',
                "#endif",
                '#include "src/wasm/wasm32-hot-ops.inc"',
                "#endif",
            ]
        )
        + "\n"
    )
    put_text(out_core, out_text)
    tlr_patch = source_root / "src/talaria/vm-bridge/patch_native_zf.py"
    if tlr_patch.is_file():
        subprocess.run(
            [
                sys.executable,
                "-B",
                str(tlr_patch),
                "--backend",
                "wasm32",
                "--native-dir",
                str(output_dir),
                "--backports-dir",
                str(backport_core.parent),
            ],
            check=True,
        )

    js_string_size = 24 if debug_build else 16
    abi_h = output_dir / "interpreter-private-abi.h"
    abi_h_text = (
        "/* Generated WASM32_TURBO private ABI contract; do not edit. */\n"
        "#ifndef QJS_WASM32_PRIVATE_ABI_H\n"
        "#define QJS_WASM32_PRIVATE_ABI_H\n"
        "#define QJS_ABI_POINTER_SIZE (4)\n"
        "#define QJS_ABI_SIZE_JSValue (8)\n"
        f"#define QJS_ABI_SIZE_JSString ({js_string_size})\n"
        '_Static_assert(sizeof(void *) == QJS_ABI_POINTER_SIZE, "WASM32 pointer size");\n'
        '_Static_assert(sizeof(JSValue) == QJS_ABI_SIZE_JSValue, "WASM32 JSValue size");\n'
        '_Static_assert(sizeof(JSString) == QJS_ABI_SIZE_JSString, "WASM32 JSString layout");\n'
        "#endif\n"
    )
    put_text(abi_h, abi_h_text)

    layout = {
        "schema": 1,
        "backend": "WASM32_TURBO",
        "pointer_size": 4,
        "debug_build": debug_build,
        "sizes": {
            "JSValue": 8,
            "JSString": js_string_size,
        },
    }
    layout_path = output_dir / "layout.json"
    put_text(layout_path, json.dumps(layout, indent=2) + "\n")

    receipt = {
        "schema": 1,
        "backend": "WASM32_TURBO",
        "architecture": "hot-core-split-loop-in-loop-arena",
        "backport_core_sha256": sha256_bytes(backport_core.read_bytes()),
        "wasm_core_sha256": sha256_bytes(out_core.read_bytes()),
        "abi_header_sha256": sha256_bytes(abi_h.read_bytes()),
        "layout_sha256": sha256_bytes(layout_path.read_bytes()),
        "debug_build": debug_build,
    }
    put_text(output_dir / "WASM-VM.json", json.dumps(receipt, indent=2) + "\n")
    print(f"WASM32_TURBO_GENERATED arch=hot-core-split-loop debug={debug_build}")
    return receipt


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True, help="Path to vm/ directory")
    ap.add_argument("--build", type=Path, required=True, help="Path to CMake build directory")
    ap.add_argument("--output", type=Path, required=True, help="Output generated/wasm32-vm dir")
    ap.add_argument("--debug-build", action="store_true", help="Emit Debug (24 B JSString) ABI")
    ap.add_argument(
        "--portable-wjit",
        action="store_true",
        help="Emit PORTABLE WASM32 core with adaptive L1+L2 WJIT hooks (no WASM32_TURBO TVM)",
    )
    args = ap.parse_args()
    generate(
        args.source.resolve(),
        args.build.resolve(),
        args.output.resolve(),
        debug_build=args.debug_build,
        portable_wjit=args.portable_wjit,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
