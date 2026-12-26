"""Layer 1 Engine Debug Core overlay and isolated debug interpreter generator.

Preserves every pinned upstream file byte-for-byte and preserves exact logical
source line counts in generated/backports/quickjs.c so native layout/line proofs
stay invariant. When QJS_DEBUGGER=OFF, this module is never invoked.
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import re


def _replace_exact_lines(text: str, old: str, new: str, label: str) -> str:
    if text.count(old) != 1:
        raise ValueError(f"Debugger overlay anchor changed ({label}): {old[:120]!r}")
    diff = old.count("\n") - new.count("\n")
    if diff < 0:
        raise ValueError(f"Debugger overlay expanded line count ({label}): diff={diff}")
    if diff > 0:
        new += "\n" * diff
    return text.replace(old, new, 1)


def _patch_branch_poll_pcs(text: str, label: str) -> str:
    old = (
        "        CASE(OP_goto):\n"
        "            pc += (int32_t)get_u32(pc);\n"
        "            if (unlikely(js_poll_interrupts(ctx)))\n"
        "                goto exception;\n"
        "            BREAK;\n"
        "        CASE(OP_goto16):\n"
        "            pc += (int16_t)get_u16(pc);\n"
        "            if (unlikely(js_poll_interrupts(ctx)))\n"
        "                goto exception;\n"
        "            BREAK;\n"
        "        CASE(OP_goto8):\n"
        "            pc += (int8_t)pc[0];\n"
        "            if (unlikely(js_poll_interrupts(ctx)))\n"
        "                goto exception;\n"
        "            BREAK;\n"
        "        CASE(OP_if_true):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "\n"
        "                op1 = sp[-1];\n"
        "                pc += 4;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (res) {\n"
        "                    pc += (int32_t)get_u32(pc - 4) - 4;\n"
        "                }\n"
        "                if (unlikely(js_poll_interrupts(ctx)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;\n"
        "        CASE(OP_if_false):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "\n"
        "                op1 = sp[-1];\n"
        "                pc += 4;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (!res) {\n"
        "                    pc += (int32_t)get_u32(pc - 4) - 4;\n"
        "                }\n"
        "                if (unlikely(js_poll_interrupts(ctx)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;\n"
        "        CASE(OP_if_true8):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "\n"
        "                op1 = sp[-1];\n"
        "                pc += 1;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (res) {\n"
        "                    pc += (int8_t)pc[-1] - 1;\n"
        "                }\n"
        "                if (unlikely(js_poll_interrupts(ctx)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;\n"
        "        CASE(OP_if_false8):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "\n"
        "                op1 = sp[-1];\n"
        "                pc += 1;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (!res) {\n"
        "                    pc += (int8_t)pc[-1] - 1;\n"
        "                }\n"
        "                if (unlikely(js_poll_interrupts(ctx)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;"
    )
    new = (
        "        CASE(OP_goto):\n"
        "            { const uint8_t *dbg_pc_ = pc; pc += (int32_t)get_u32(pc);\n"
        "            if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n"
        "                goto exception; }\n"
        "            BREAK;\n"
        "        CASE(OP_goto16):\n"
        "            { const uint8_t *dbg_pc_ = pc; pc += (int16_t)get_u16(pc);\n"
        "            if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n"
        "                goto exception; }\n"
        "            BREAK;\n"
        "        CASE(OP_goto8):\n"
        "            { const uint8_t *dbg_pc_ = pc; pc += (int8_t)pc[0];\n"
        "            if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n"
        "                goto exception; }\n"
        "            BREAK;\n"
        "        CASE(OP_if_true):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "                const uint8_t *dbg_pc_ = pc;\n"
        "                op1 = sp[-1];\n"
        "                pc += 4;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (res) {\n"
        "                    pc += (int32_t)get_u32(pc - 4) - 4;\n"
        "                }\n"
        "                if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;\n"
        "        CASE(OP_if_false):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "                const uint8_t *dbg_pc_ = pc;\n"
        "                op1 = sp[-1];\n"
        "                pc += 4;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (!res) {\n"
        "                    pc += (int32_t)get_u32(pc - 4) - 4;\n"
        "                }\n"
        "                if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;\n"
        "        CASE(OP_if_true8):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "                const uint8_t *dbg_pc_ = pc;\n"
        "                op1 = sp[-1];\n"
        "                pc += 1;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (res) {\n"
        "                    pc += (int8_t)pc[-1] - 1;\n"
        "                }\n"
        "                if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;\n"
        "        CASE(OP_if_false8):\n"
        "            {\n"
        "                int res;\n"
        "                JSValue op1;\n"
        "                const uint8_t *dbg_pc_ = pc;\n"
        "                op1 = sp[-1];\n"
        "                pc += 1;\n"
        "                if ((uint32_t)JS_VALUE_GET_TAG(op1) <= JS_TAG_UNDEFINED) {\n"
        "                    res = JS_VALUE_GET_INT(op1);\n"
        "                } else {\n"
        "                    res = JS_ToBoolFree(ctx, op1);\n"
        "                }\n"
        "                sp--;\n"
        "                if (!res) {\n"
        "                    pc += (int8_t)pc[-1] - 1;\n"
        "                }\n"
        "                if (unlikely(qjs_debug_poll_interrupts_at(ctx, sf, dbg_pc_)))\n"
        "                    goto exception;\n"
        "            }\n"
        "            BREAK;"
    )
    return _replace_exact_lines(text, old, new, label)


def _generate_debug_interp(patched: str, build_root: Path) -> Path:
    sig = "static JSValue JS_CallInternal(JSContext *caller_ctx, JSValueConst func_obj,\n"
    start = patched.index(sig)
    end = patched.index("\n}\n", start) + 3
    body = patched[start:end]

    # Rename function to JS_CallInternalDebug.
    dbg = body.replace(
        sig,
        "static JSValue JS_CallInternalDebug(JSContext *caller_ctx, JSValueConst func_obj,\n",
        1,
    )
    getter_ic_fast = (
        "if ((_k == JS_IC_GETTER_FIELD || _k == JS_IC_GETTER_BOOL) && ctx->interrupt_counter > 2) {"
    )
    if getter_ic_fast in dbg:
        dbg = dbg.replace(
            getter_ic_fast,
            "if (0 && (_k == JS_IC_GETTER_FIELD || _k == JS_IC_GETTER_BOOL) && ctx->interrupt_counter > 2) {",
        )

    # Initialize opcode = 0 and declare QJSDebugFrame + explicit async-return exit flag.
    if dbg.count("    int opcode, arg_allocated_size, i;\n") != 1:
        raise ValueError("Debugger interpreter opcode declaration anchor changed")
    dbg = dbg.replace(
        "    int opcode, arg_allocated_size, i;\n",
        "    int opcode = 0, arg_allocated_size, i;\n",
        1,
    )
    dbg = dbg.replace(
        "    size_t alloca_size;\n",
        "    size_t alloca_size;\n    QJSDebugFrame dbg_frame;\n    QJSDebugResumeState *dbg_resume = NULL;\n    bool dbg_pushed = false;\n    uint8_t dbg_exit_async_ret = 0;\n",
        1,
    )

    # Inject QJS_DEBUG_BEFORE_OP macro into SWITCH / SWITCH_DIRECT (both direct and switch dispatch).
    before_op_macro = (
        "#undef SWITCH\n"
        "#undef CASE\n"
        "#undef DEFAULT\n"
        "#undef BREAK\n"
        "#undef DUMP_BYTECODE_OR_DONT\n"
        "#define QJS_DEBUG_BEFORE_OP(pc_) \\\n"
        "    do { \\\n"
        "        if (unlikely(qjs_debug_before_op(ctx, &dbg_frame, (pc_)) < 0)) \\\n"
        "            goto exception; \\\n"
        "    } while (0)\n"
    )
    dbg = dbg.replace(
        "#ifdef ENABLE_DUMPS // JS_DUMP_BYTECODE_STEP\n",
        before_op_macro + "#ifdef ENABLE_DUMPS // JS_DUMP_BYTECODE_STEP\n",
        1,
    )
    sw_switch = "#define SWITCH(pc)      DUMP_BYTECODE_OR_DONT(pc) switch (opcode = *pc++)"
    sw_direct = "#define SWITCH(pc)      DUMP_BYTECODE_OR_DONT(pc) __extension__ ({ goto *dispatch_table[opcode = *pc++]; });"
    if dbg.count(sw_switch) != 1 or dbg.count(sw_direct) != 1:
        raise ValueError("Debugger interpreter SWITCH macros changed")
    dbg = dbg.replace(
        sw_switch,
        "#define SWITCH(pc)      QJS_DEBUG_BEFORE_OP(pc); DUMP_BYTECODE_OR_DONT(pc) switch (opcode = *pc++)",
        1,
    )
    dbg = dbg.replace(
        sw_direct,
        "#define SWITCH(pc)      QJS_DEBUG_BEFORE_OP(pc); DUMP_BYTECODE_OR_DONT(pc) __extension__ ({ goto *dispatch_table[opcode = *pc++]; });",
        1,
    )

    # Push QJSDebugFrame immediately after both rt->current_stack_frame = sf; sites.
    # For generator/async resume with throw_flag, evaluate throw hook AFTER frame push so
    # is_caught inspects the resumed continuation's live catch/finally stack!
    gen_push_old = (
        "            sf->prev_frame = rt->current_stack_frame;\n"
        "            rt->current_stack_frame = sf;\n"
        "            if (s->throw_flag)\n"
        "                goto exception;"
    )
    gen_push_new = (
        "            sf->prev_frame = rt->current_stack_frame;\n"
        "            rt->current_stack_frame = sf;\n"
        "            qjs_debug_push_frame(rt, &dbg_frame, sf, b, stack_buf, &sp, &pc, this_obj, 0);\n"
        "            dbg_pushed = true;\n"
        "            if (s->throw_flag) {\n"
        "                qjs_debug_on_resume_throw(ctx, rt->current_exception);\n"
        "                goto exception;\n"
        "            }"
    )
    if dbg.count(gen_push_old) != 1:
        raise ValueError("Debugger interpreter generator push anchor changed")
    dbg = dbg.replace(gen_push_old, gen_push_new, 1)

    norm_push_old = (
        "    sf->prev_frame = rt->current_stack_frame;\n"
        "    rt->current_stack_frame = sf;\n"
        "    ctx = b->realm; /* set the current realm */"
    )
    norm_push_new = (
        "    sf->prev_frame = rt->current_stack_frame;\n"
        "    rt->current_stack_frame = sf;\n"
        "    ctx = b->realm; /* set the current realm */\n"
        "    qjs_debug_push_frame(rt, &dbg_frame, sf, b, stack_buf, &sp, &pc, this_obj, 0);\n"
        "    dbg_pushed = true;"
    )
    if dbg.count(norm_push_old) != 1:
        raise ValueError("Debugger interpreter normal push anchor changed")
    dbg = dbg.replace(norm_push_old, norm_push_new, 1)

    # Hook OP_throw to detect synthetic finally rethrow before calling JS_Throw.
    op_throw_old = (
        "        CASE(OP_throw):\n            JS_Throw(ctx, *--sp);\n            goto exception;"
    )
    op_throw_new = (
        "        CASE(OP_throw):\n"
        "            qjs_debug_before_op_throw(ctx, &dbg_frame, pc - 1, (uint32_t)((sp - 1) - stack_buf));\n"
        "            JS_Throw(ctx, *--sp);\n"
        "            goto exception;"
    )
    if dbg.count(op_throw_old) != 1:
        raise ValueError("Debugger interpreter OP_throw anchor changed")
    dbg = dbg.replace(op_throw_old, op_throw_new, 1)

    # Hook exception unwind & catch/finally dispatch.
    exc_unwind_old = (
        "        while (sp > stack_buf) {\n"
        "            JSValue val = *--sp;\n"
        "            JS_FreeValue(ctx, val);\n"
        "            if (JS_VALUE_GET_TAG(val) == JS_TAG_CATCH_OFFSET) {\n"
        "                int pos = JS_VALUE_GET_INT(val);\n"
        "                if (pos == 0) {\n"
        "                    /* enumerator: close it with a throw */\n"
        "                    JS_FreeValue(ctx, sp[-1]); /* drop the next method */\n"
        "                    sp--;\n"
        "                    JS_IteratorClose(ctx, sp[-1], true); if (unlikely(JS_IsUncatchableError(rt->current_exception))) break;\n"
        "                } else {\n"
        "                    *sp++ = rt->current_exception;\n"
        "                    rt->current_exception = JS_UNINITIALIZED;\n"
        "                    JS_FreeValueRT(rt, ctx->error_back_trace);\n"
        "                    ctx->error_back_trace = JS_UNDEFINED;\n"
        "                    pc = b->byte_code_buf + pos;\n"
        "                    goto restart;\n"
        "                }\n"
        "            }\n"
        "        }"
    )
    exc_unwind_new = (
        "        while (sp > stack_buf) {\n"
        "            JSValue val = *--sp;\n"
        "            JS_FreeValue(ctx, val);\n"
        "            if (JS_VALUE_GET_TAG(val) == JS_TAG_CATCH_OFFSET) {\n"
        "                int pos = JS_VALUE_GET_INT(val);\n"
        "                if (pos == 0) {\n"
        "                    /* enumerator: close it with a throw */\n"
        "                    JS_FreeValue(ctx, sp[-1]); /* drop the next method */\n"
        "                    sp--;\n"
        "                    JS_IteratorClose(ctx, sp[-1], true); if (unlikely(JS_IsUncatchableError(rt->current_exception))) break;\n"
        "                } else {\n"
        "                    uint32_t exc_slot = (uint32_t)(sp - stack_buf);\n"
        "                    *sp++ = rt->current_exception;\n"
        "                    rt->current_exception = JS_UNINITIALIZED;\n"
        "                    JS_FreeValueRT(rt, ctx->error_back_trace);\n"
        "                    ctx->error_back_trace = JS_UNDEFINED;\n"
        "                    qjs_debug_on_catch_dispatch(ctx, &dbg_frame, (uint32_t)pos, exc_slot);\n"
        "                    pc = b->byte_code_buf + pos;\n"
        "                    goto restart;\n"
        "                }\n"
        "            }\n"
        "            qjs_debug_on_unwind_slot(rt, sf, (uint32_t)(sp - stack_buf));\n"
        "        }"
    )
    if dbg.count(exc_unwind_old) != 1:
        raise ValueError("Debugger interpreter exception unwind anchor changed")
    dbg = dbg.replace(exc_unwind_old, exc_unwind_new, 1)

    # Mark explicit normal OP_return_async completion (distinct from OP_initial_yield / exception).
    ret_async_old = (
        "        CASE(OP_return_async):\n"
        "        CASE(OP_initial_yield):\n"
        "            ret_val = JS_UNDEFINED;\n"
        "            goto done_generator;"
    )
    ret_async_new = (
        "        CASE(OP_return_async):\n"
        "            dbg_exit_async_ret = 1;\n"
        "            ret_val = JS_UNDEFINED;\n"
        "            goto done_generator;\n"
        "        CASE(OP_initial_yield):\n"
        "            ret_val = JS_UNDEFINED;\n"
        "            goto done_generator;"
    )
    if dbg.count(ret_async_old) != 1:
        raise ValueError("Debugger interpreter OP_return_async anchor changed")
    dbg = dbg.replace(ret_async_old, ret_async_new, 1)

    # Support mid-frame handoff from TJIT debug bailout (preserves caller's sf/var_buf/arg_buf/stack_buf).
    resume_poll_old = "    if (js_poll_interrupts(caller_ctx))\n        return JS_EXCEPTION;"
    resume_poll_new = (
        "    if (unlikely(flags & QJS_DEBUG_CALL_FLAG_RESUME)) {\n"
        "        dbg_resume = (QJSDebugResumeState *)JS_VALUE_GET_PTR(func_obj);\n"
        "        sf = dbg_resume->sf;\n"
        "        p = JS_VALUE_GET_OBJ(sf->cur_func);\n"
        "        b = dbg_resume->b;\n"
        "        ctx = b->realm;\n"
        "        var_refs = dbg_resume->var_refs;\n"
        "        local_buf = arg_buf = dbg_resume->arg_buf;\n"
        "        var_buf = dbg_resume->var_buf;\n"
        "        stack_buf = dbg_resume->stack_buf;\n"
        "        sp = dbg_resume->sp;\n"
        "        pc = dbg_resume->pc;\n"
        "        this_obj = dbg_resume->this_obj;\n"
        "        func_obj = dbg_resume->func_obj;\n"
        "        new_target = dbg_resume->new_target;\n"
        "        argc = dbg_resume->argc;\n"
        "        argv = dbg_resume->argv;\n"
        "        qjs_debug_push_frame(rt, &dbg_frame, sf, b, stack_buf, &sp, &pc, this_obj, dbg_resume->is_readonly_args);\n"
        "        dbg_pushed = true;\n"
        "        goto restart;\n"
        "    }\n"
        "    if (js_poll_interrupts(caller_ctx))\n"
        "        return JS_EXCEPTION;"
    )
    if dbg.count(resume_poll_old) != 1:
        raise ValueError("Debugger interpreter resume poll anchor changed")
    dbg = dbg.replace(resume_poll_old, resume_poll_new, 1)

    # Skip frame teardown on normal done: when resuming a caller-owned frame.
    done_old = "    done:\n        if (unlikely(sf->var_ref_count != 0)) {"
    done_new = (
        "    done:\n"
        "        if (unlikely(dbg_resume != NULL)) {\n"
        "            dbg_resume->sp = sp;\n"
        "            dbg_resume->pc = pc;\n"
        "            goto dbg_resume_exit;\n"
        "        }\n"
        "        if (unlikely(sf->var_ref_count != 0)) {"
    )
    if dbg.count(done_old) != 1:
        raise ValueError("Debugger interpreter done anchor changed")
    dbg = dbg.replace(done_old, done_new, 1)

    # Capture return value for STEP_OUT (only on normal completion) and pop QJSDebugFrame.
    ret_pop_old = "    rt->current_stack_frame = sf->prev_frame;\n    return ret_val;"
    ret_pop_new = (
        " dbg_resume_exit:\n"
        "    if (dbg_pushed) {\n"
        "        bool dbg_is_exc = JS_IsException(ret_val);\n"
        "        bool dbg_is_suspended = (b->func_kind != JS_FUNC_NORMAL && !dbg_is_exc && !dbg_exit_async_ret);\n"
        "        if (!dbg_is_exc) {\n"
        "            if (b->func_kind == JS_FUNC_NORMAL)\n"
        "                qjs_debug_on_frame_return(ctx, &dbg_frame, ret_val);\n"
        "            else if (dbg_exit_async_ret && sp > stack_buf)\n"
        "                qjs_debug_on_frame_return(ctx, &dbg_frame, sp[-1]);\n"
        "        }\n"
        "        qjs_debug_pop_frame(rt, &dbg_frame, dbg_is_exc, dbg_is_suspended);\n"
        "    }\n"
        "    if (unlikely(dbg_resume != NULL)) {\n"
        "        dbg_resume->sp = sp;\n"
        "        dbg_resume->pc = pc;\n"
        "        return ret_val;\n"
        "    }\n"
        "    rt->current_stack_frame = sf->prev_frame;\n"
        "    return ret_val;"
    )
    if dbg.count(ret_pop_old) != 1:
        raise ValueError("Debugger interpreter unified exit anchor changed")
    dbg = dbg.replace(ret_pop_old, ret_pop_new, 1)

    header = "/* Generated isolated debug interpreter loop (from overlaid JS_CallInternal). */\n"
    footer = (
        "\n#undef QJS_DEBUG_BEFORE_OP\n"
        "#undef SWITCH\n"
        "#undef CASE\n"
        "#undef DEFAULT\n"
        "#undef BREAK\n"
        "#undef DUMP_BYTECODE_OR_DONT\n"
    )
    content = (header + dbg + footer).encode("utf-8")
    out_dir = build_root.resolve() / "generated/backports"
    out_dir.mkdir(parents=True, exist_ok=True)
    target = out_dir / "quickjs-debug-interp.inc"
    if not target.exists() or target.read_bytes() != content:
        target.write_bytes(content)
    receipt = dict(
        schema=1,
        generated=str(target),
        generated_sha256=hashlib.sha256(content).hexdigest(),
    )
    (out_dir / "DEBUG-INTERP.json").write_text(
        json.dumps(receipt, indent=2) + "\n", encoding="utf-8"
    )
    return target


def core_overlay(patched: str, raw: str, root: Path, build_root: Path) -> str:
    del raw, root
    before_lines = patched.count("\n")

    # 1. Append single pointer at end of struct JSRuntime (zero offset drift on all fields).
    rt_final_re = re.compile(r"(    JSRuntimeFinalizerState \*finalizers;[^\n]*)\n(\};)")
    matches = list(rt_final_re.finditer(patched))
    if len(matches) != 1:
        raise ValueError("Debugger overlay JSRuntime finalizers anchor missing or ambiguous")
    patched = rt_final_re.sub(r"\1 struct QJSDebugHost *debugger;\n\2", patched, count=1)

    # 2. Inject debug-hooks.h by replacing a 3-line comment strictly AFTER core prelude &
    #    numeric contract functions (double_is_int32/js_float64/js_number) and BEFORE
    #    JS_FreeRuntime, leaving EVERY function definition byte-for-byte untouched.
    hook_hdr_old = (
        "/* If v is a number (int or float64), store it as a double and return true.\n"
        "   Used by the interpreter arithmetic fast paths to handle mixed int/float\n"
        "   operands inline instead of falling back to the slow path. */"
    )
    hook_hdr_new = '/* mixed int/float helper */\n#include "src/common/debug/debug-hooks.h"\n'
    patched = _replace_exact_lines(patched, hook_hdr_old, hook_hdr_new, "debug-hooks.h include")

    # 3. Lifecycle hooks: JS_FreeRuntime (before JS_FreeValueRT(rt, rt->current_exception) & JS_RunGC),
    #    JS_NewContextRaw (after JS_AddIntrinsicBasicObjects succeeds), and
    #    JS_FreeContext (strictly AFTER assert(JS_REF_COUNT(ctx) == 0)).
    patched = _replace_exact_lines(
        patched,
        "    if (JS_AddIntrinsicBasicObjects(ctx) || qjs_hard_unwind_ensure_resident(ctx) < 0) {\n"
        "        JS_FreeContext(ctx);\n"
        "        return NULL;\n"
        "    }\n"
        "    return ctx;",
        "    if (JS_AddIntrinsicBasicObjects(ctx) || qjs_hard_unwind_ensure_resident(ctx) < 0) {\n"
        "        JS_FreeContext(ctx);\n"
        "        return NULL;\n"
        "    }\n"
        "    qjs_debug_on_context_created(ctx); return ctx;",
        "JS_NewContextRaw created hook",
    )
    patched = _replace_exact_lines(
        patched,
        "    qjs_hard_unwind_free_runtime(rt); JS_FreeValueRT(rt, rt->current_exception);",
        "    qjs_debug_on_runtime_free(rt); qjs_hard_unwind_free_runtime(rt); JS_FreeValueRT(rt, rt->current_exception);",
        "JS_FreeRuntime hook",
    )
    patched = _replace_exact_lines(
        patched,
        "    js_free_modules(ctx, JS_FREE_MODULE_ALL);",
        "    qjs_debug_on_context_final_free(ctx); js_free_modules(ctx, JS_FREE_MODULE_ALL);",
        "JS_FreeContext final free hook",
    )

    # 4. Throw hook (single point of throw_seq allocation), internal exception-restore
    #    suppression (JS_IteratorClose & promise_reaction_job pass-through), & interrupt hook.
    patched = _replace_exact_lines(
        patched,
        "    rt->current_exception = obj;\n    return JS_EXCEPTION;",
        "    rt->current_exception = obj; qjs_debug_on_throw(ctx, rt->current_exception);\n    return JS_EXCEPTION;",
        "JS_Throw hook",
    )
    patched = _replace_exact_lines(
        patched,
        "    JSValue method, ret, ex_obj;\n"
        "    int res;\n\n"
        "    if (is_exception_pending) {\n"
        "        if (unlikely(ctx->rt->hard_unwind_active)) return -1;\n"
        "        ex_obj = ctx->rt->current_exception; ctx->rt->current_exception = JS_UNINITIALIZED;\n"
        "        res = -1;\n"
        "    } else {",
        "    JSValue method, ret, ex_obj;\n"
        "    int res; uint64_t dbg_seq_ = 0; uint8_t dbg_rep_ = 0;\n\n"
        "    if (is_exception_pending) {\n"
        "        if (unlikely(ctx->rt->hard_unwind_active)) return -1;\n"
        "        ex_obj = ctx->rt->current_exception; ctx->rt->current_exception = JS_UNINITIALIZED;\n"
        "        qjs_debug_save_pending_throw(ctx, &dbg_seq_, &dbg_rep_); res = -1;\n"
        "    } else {",
        "JS_IteratorClose save pending throw",
    )
    patched = _replace_exact_lines(
        patched,
        " done:\n"
        "    if (is_exception_pending) {\n"
        "        if (unlikely(ctx->rt->hard_unwind_active)) JS_FreeValue(ctx, ex_obj); else JS_Throw(ctx, ex_obj);\n"
        "    }\n"
        "    return res;",
        " done:\n"
        "    if (is_exception_pending) {\n"
        "        if (unlikely(ctx->rt->hard_unwind_active)) JS_FreeValue(ctx, ex_obj); else { qjs_debug_restore_pending_throw(ctx, dbg_seq_, dbg_rep_); JS_Throw(ctx, ex_obj); }\n"
        "    }\n"
        "    return res;",
        "JS_IteratorClose restore pending throw",
    )
    patched = _replace_exact_lines(
        patched,
        "    if (JS_IsUndefined(handler)) {\n"
        "        if (is_reject) {\n"
        "            res = JS_Throw(ctx, js_dup(arg));\n"
        "        } else {\n"
        "            res = js_dup(arg);\n"
        "        }\n"
        "    } else {\n"
        "        res = JS_Call(ctx, handler, JS_UNDEFINED, 1, &arg);\n"
        "    }",
        "    if (JS_IsUndefined(handler)) {\n"
        "        if (is_reject) {\n"
        "            qjs_debug_suppress_next_throw(ctx); res = JS_Throw(ctx, js_dup(arg));\n"
        "        } else {\n"
        "            res = js_dup(arg);\n"
        "        }\n"
        "    } else {\n"
        "        { bool dbg_pre_ = qjs_debug_promise_reaction_enter(ctx, argv[0], handler); if (is_reject) qjs_debug_maybe_defer_ag_reject(ctx, handler); res = JS_Call(ctx, handler, JS_UNDEFINED, 1, &arg); qjs_debug_promise_reaction_leave(ctx, dbg_pre_); }\n"
        "    }",
        "promise_reaction_job pass-through suppress & async-gen defer",
    )
    patched = _replace_exact_lines(
        patched,
        "void JS_SetPromiseHook(JSRuntime *rt, JSPromiseHook promise_hook, void *opaque)\n"
        "{\n"
        "    rt->promise_hook = promise_hook;\n"
        "    rt->promise_hook_opaque = opaque;\n"
        "}",
        "void JS_SetPromiseHook(JSRuntime *rt, JSPromiseHook promise_hook, void *opaque)\n"
        "{\n"
        "    qjs_debug_intercept_set_promise_hook(rt, promise_hook, opaque);\n"
        "}",
        "JS_SetPromiseHook chain intercept",
    )
    # Defer coroutine pre-resume JS_Throw checks until JS_CallInternalDebug has pushed
    # the resumed continuation's live frame onto rt->current_stack_frame.
    # (Leave js_async_generator_resume_next & js_async_generator_resolve_function untouched
    #  to preserve cross-architecture c-workers / async-generator SHA-256 contracts.)
    patched = _replace_exact_lines(
        patched,
        "        if (magic == GEN_MAGIC_THROW &&\n"
        "            s->state == JS_GENERATOR_STATE_SUSPENDED_YIELD) {\n"
        "            JS_Throw(ctx, ret);\n"
        "            s->func_state.throw_flag = true;",
        "        if (magic == GEN_MAGIC_THROW &&\n"
        "            s->state == JS_GENERATOR_STATE_SUSPENDED_YIELD) {\n"
        "            qjs_debug_defer_resume_throw(ctx); JS_Throw(ctx, ret);\n"
        "            s->func_state.throw_flag = true;",
        "js_generator_next pre-resume throw defer",
    )
    patched = _replace_exact_lines(
        patched,
        "    s->func_state.throw_flag = is_reject;\n"
        "    if (is_reject) {\n"
        "        JS_Throw(ctx, js_dup(arg));\n"
        "    } else {\n"
        "        /* return value of await */\n"
        "        s->func_state.frame.cur_sp[-1] = js_dup(arg);\n"
        "    }\n"
        "    if (!js_async_function_resume(ctx, s))",
        "    s->func_state.throw_flag = is_reject;\n"
        "    if (is_reject) {\n"
        "        qjs_debug_defer_resume_throw(ctx); JS_Throw(ctx, js_dup(arg));\n"
        "    } else {\n"
        "        /* return value of await */\n"
        "        s->func_state.frame.cur_sp[-1] = js_dup(arg);\n"
        "    }\n"
        "    if (!js_async_function_resume(ctx, s))",
        "js_async_function_resolve_call pre-resume throw defer",
    )
    patched = _replace_exact_lines(
        patched,
        "    if (rt->interrupt_handler) {\n"
        "        if (rt->interrupt_handler(ctx, rt->interrupt_opaque)) {\n"
        "            JS_ThrowInterrupted(ctx);\n"
        "            return -1;\n"
        "        }\n"
        "    }\n"
        "    return 0;",
        "    if (rt->interrupt_handler) {\n"
        "        if (rt->interrupt_handler(ctx, rt->interrupt_opaque)) {\n"
        "            JS_ThrowInterrupted(ctx);\n"
        "            return -1;\n"
        "        }\n"
        "    }\n"
        "    if (unlikely(qjs_debug_on_interrupt(ctx))) { JS_ThrowInterrupted(ctx); return -1; } return 0;",
        "__js_poll_interrupts hook",
    )

    # 5. Generate isolated JS_CallInternalDebug BEFORE patching JS_CallInternal's entry redirect,
    #    then insert the entry redirect, exact-PC branch poll hooks, and #include "quickjs-debug-interp.inc".
    _generate_debug_interp(patched, build_root)
    getter_ic_fast = (
        "if ((_k == JS_IC_GETTER_FIELD || _k == JS_IC_GETTER_BOOL) && ctx->interrupt_counter > 2) {"
    )
    getter_ic_guarded = "if ((_k == JS_IC_GETTER_FIELD || _k == JS_IC_GETTER_BOOL) && ctx->interrupt_counter > 2 && !qjs_debug_use_debug_interp(ctx->rt)) {"
    if getter_ic_fast in patched:
        patched = patched.replace(getter_ic_fast, getter_ic_guarded)
    patched = _patch_branch_poll_pcs(patched, "JS_CallInternal branch interrupt PCs")
    cvm_inc = build_root.resolve() / "generated/backports/quickjs-coroutine-resume.inc"
    if cvm_inc.exists():
        cvm_src = cvm_inc.read_text(encoding="utf-8")
        cvm_patched = _patch_branch_poll_pcs(cvm_src, "JS_CVMResumeInternal branch interrupt PCs")
        if getter_ic_fast in cvm_patched:
            cvm_patched = cvm_patched.replace(getter_ic_fast, getter_ic_guarded)
        cvm_bytes = cvm_patched.encode("utf-8")
        if cvm_inc.read_bytes() != cvm_bytes:
            cvm_inc.write_bytes(cvm_bytes)
    patched = _replace_exact_lines(
        patched,
        "    if (js_poll_interrupts(caller_ctx))\n        return JS_EXCEPTION;",
        "    if (unlikely(qjs_debug_use_debug_interp(rt))) return JS_CallInternalDebug(caller_ctx, func_obj, this_obj, new_target, argc, argv, flags);\n"
        "    if (js_poll_interrupts(caller_ctx)) return JS_EXCEPTION;",
        "JS_CallInternal debug redirect",
    )
    # 5b. Heap entity ID free/relocation invalidation hooks (O(1) inline-gated on has_heap_ids).
    hybrid_free_anchor = "void js_free_rt(JSRuntime *rt, void *ptr)\n{   if (!ptr) return;"
    if hybrid_free_anchor in patched:
        patched = _replace_exact_lines(
            patched,
            hybrid_free_anchor,
            "void js_free_rt(JSRuntime *rt, void *ptr)\n{   if (!ptr) return; qjs_debug_on_heap_entity_free(rt, ptr);",
            "js_free_rt hybrid heap ID invalidation",
        )
    else:
        patched = _replace_exact_lines(
            patched,
            "void js_free_rt(JSRuntime *rt, void *ptr)\n"
            "{\n"
            "    JSMallocState *s;\n\n"
            "    if (!ptr)\n"
            "        return;",
            "void js_free_rt(JSRuntime *rt, void *ptr)\n"
            "{\n"
            "    JSMallocState *s;\n\n"
            "    if (!ptr) return;\n"
            "    qjs_debug_on_heap_entity_free(rt, ptr);",
            "js_free_rt standard heap ID invalidation",
        )
    patched = _replace_exact_lines(
        patched,
        "    ptr = js_arena_realloc(rt, ptr, size);\n    if (!ptr)\n        return NULL;",
        "    { void *dbg_old_ = ptr; ptr = js_arena_realloc(rt, ptr, size);\n"
        "    if (!ptr) return NULL;\n"
        "    if (ptr != dbg_old_) qjs_debug_on_heap_entity_free(rt, dbg_old_); }",
        "js_realloc_rt move heap ID invalidation",
    )
    patched = _replace_exact_lines(
        patched,
        "        { uint8_t _sh = abuf->shared, *_dt = abuf->data; JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func; void *_op = abuf->opaque;\n"
        "          p->u.array_buffer = NULL; abuf->data = NULL; abuf->byte_length = 0; abuf->detached = true; abuf->realloc_func = NULL; abuf->opaque = NULL;\n"
        "          if (_sh && rt->sab_funcs.sab_free) rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, _dt);\n"
        "          else if (_rf) { abuf->in_realloc = 1; _rf(rt, _op, _dt, 0); abuf->in_realloc = 0; }\n"
        "          (void)0;\n"
        "        }",
        "        if (abuf->data) qjs_debug_on_array_buffer_free(rt, p, abuf);\n"
        "        { uint8_t _sh = abuf->shared, *_dt = abuf->data; JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func; void *_op = abuf->opaque;\n"
        "          p->u.array_buffer = NULL; abuf->data = NULL; abuf->byte_length = 0; abuf->detached = true; abuf->realloc_func = NULL; abuf->opaque = NULL;\n"
        "          if (_sh && rt->sab_funcs.sab_free) rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, _dt);\n"
        "          else if (_rf) { abuf->in_realloc = 1; _rf(rt, _op, _dt, 0); abuf->in_realloc = 0; }\n"
        "        }",
        "js_array_buffer_finalizer backing store invalidation",
    )
    patched = _replace_exact_lines(
        patched,
        "    if (!abuf || abuf->detached || abuf->in_realloc)\n"
        "        return;\n"
        "    { JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func;",
        "    if (!abuf || abuf->detached || abuf->in_realloc) return;\n"
        "    if (abuf->data) qjs_debug_on_array_buffer_free(ctx->rt, JS_VALUE_GET_OBJ(obj), abuf);\n"
        "    { JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func;",
        "JS_DetachArrayBuffer backing store invalidation",
    )
    patched = _replace_exact_lines(
        patched,
        '        if (unlikely(abuf->in_realloc)) return JS_ThrowTypeError(ctx, "ArrayBuffer resize is not reentrant");\n'
        "        abuf->in_realloc = 1; data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, max_int(len, 1)); abuf->in_realloc = 0;\n"
        "        if (!data)\n"
        "            return JS_ThrowOutOfMemory(ctx);\n"
        "        if (len > abuf->byte_length)\n"
        "            memset(&data[abuf->byte_length], 0, len - abuf->byte_length);\n"
        "        abuf->byte_length = len;\n"
        "        abuf->data = data;",
        '        { if (unlikely(abuf->in_realloc)) return JS_ThrowTypeError(ctx, "ArrayBuffer resize is not reentrant"); uint8_t *dbg_old_ = abuf->data;\n'
        "        abuf->in_realloc = 1; data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, max_int(len, 1)); abuf->in_realloc = 0;\n"
        "        if (!data) return JS_ThrowOutOfMemory(ctx);\n"
        "        if (dbg_old_ && data != dbg_old_) qjs_debug_on_heap_entity_free(ctx->rt, dbg_old_);\n"
        "        if (len > abuf->byte_length)\n"
        "            memset(&data[abuf->byte_length], 0, len - abuf->byte_length);\n"
        "        abuf->byte_length = len;\n"
        "        abuf->data = data; }",
        "js_array_buffer_resize backing store invalidation",
    )
    patched = _replace_exact_lines(
        patched,
        "    rt->current_stack_frame = sf->prev_frame;\n"
        "    return ret_val;\n"
        "}\n\n"
        "JSValue JS_Call(JSContext *ctx,",
        "    rt->current_stack_frame = sf->prev_frame;\n"
        "    return ret_val;\n"
        "}\n"
        '#include "quickjs-debug-interp.inc"\n'
        "JSValue JS_Call(JSContext *ctx,",
        "quickjs-debug-interp.inc include",
    )

    # 6. Lexer real `//` line-comment hook for //# sourceURL & //# sourceMappingURL (ignores
    #    strings, template literals, regexes, block comments & HTML comments), plus TOK_DEBUGGER.
    patched = _replace_exact_lines(
        patched,
        "        } else if (p[1] == '/') {\n"
        "            /* line comment */\n"
        "            p += 2;\n"
        "        skip_line_comment:\n"
        "            for(;;) {\n"
        "                if (*p == '\\0' && p >= s->buf_end)\n"
        "                    break;\n"
        "                if (*p == '\\r' || *p == '\\n')\n"
        "                    break;\n"
        "                if (*p >= 0x80) {\n"
        "                    c = utf8_decode(p, &p);\n"
        "                    /* ignore invalid UTF-8 in comments */\n"
        "                    /* LS or PS are considered as line terminator */\n"
        "                    if (c == CP_LS || c == CP_PS) {\n"
        "                        break;\n"
        "                    }\n"
        "                } else {\n"
        "                    p++;\n"
        "                }\n"
        "            }\n"
        "            s->mark = p;\n"
        "            goto redo;",
        "        } else if (p[1] == '/') {\n"
        "            p += 2;\n"
        "            { const uint8_t *dbg_cs_ = p, *dbg_ce_ = p; for(;;) { dbg_ce_ = p; if (*p == '\\0' && p >= s->buf_end) break; if (*p == '\\r' || *p == '\\n') break; if (*p >= 0x80) { c = utf8_decode(p, &p); if (c == CP_LS || c == CP_PS) break; } else { p++; } } if (unlikely(qjs_debug_script_registry(s->ctx->rt) && !qjs_debug_in_eval(s->ctx->rt))) qjs_debug_on_line_comment(s->ctx, (const char *)dbg_cs_, (size_t)(dbg_ce_ - dbg_cs_)); }\n"
        "            s->mark = p; goto redo;\n"
        "        skip_line_comment:\n"
        "            for(;;) {\n"
        "                if (*p == '\\0' && p >= s->buf_end) break;\n"
        "                if (*p == '\\r' || *p == '\\n') break;\n"
        "                if (*p >= 0x80) { c = utf8_decode(p, &p); if (c == CP_LS || c == CP_PS) break; } else { p++; }\n"
        "            }\n"
        "            s->mark = p; goto redo;",
        "lexer line comment sourceURL hook",
    )
    patched = _replace_exact_lines(
        patched,
        "    case TOK_DEBUGGER:\n"
        "        /* currently no debugger, so just skip the keyword */\n"
        "        if (next_token(s))\n"
        "            goto fail;",
        "    case TOK_DEBUGGER:\n"
        "        if (unlikely(qjs_debug_script_registry(s->ctx->rt) && !qjs_debug_in_eval(s->ctx->rt))) { emit_source_loc(s); emit_op(s, OP_set_class_name); emit_u32(s, 0xFFFFFFFFu); s->cur_func->last_opcode_pos = -1; }\n"
        "        if (next_token(s))\n"
        "            goto fail;",
        "TOK_DEBUGGER parse hook",
    )

    # 7. Dead-code scope tracking in skip_dead_code (for leave_scope after throw/return).
    patched = _replace_exact_lines(
        patched,
        "            default:\n"
        "                break;\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return pos;",
        "            default:\n"
        "                if (unlikely(op == OP_leave_scope && qjs_debug_script_registry(s->ctx->rt))) { int sc_ = get_u16(bc_buf + pos + 1); int pf_ = (s->scopes[sc_].parent >= 0) ? s->scopes[s->scopes[sc_].parent].first : -1; qjs_dbg_on_dead_scope_change(s->ctx, pf_); } else if (unlikely(op == OP_enter_scope && qjs_debug_script_registry(s->ctx->rt))) { int sc_ = get_u16(bc_buf + pos + 1); qjs_dbg_on_dead_scope_change(s->ctx, s->scopes[sc_].first); } break;\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return pos;",
        "skip_dead_code scope tracking",
    )

    # 8. Pass-2 (resolve_variables):
    #    - OP_label flushes any dead-code scope transition into bc_out right after the label.
    #    - OP_enter_scope / OP_leave_scope emit 0-runtime-byte OP_set_class_name scope markers.
    #    - OP_set_class_name(0xFFFFFFFFu) lowers to 1-byte OP_nop for pass-3.
    patched = _replace_exact_lines(
        patched,
        "                ls->pos2 = bc_out.size + opcode_info[op].size;\n"
        "            }\n"
        "            goto no_change;",
        "                ls->pos2 = bc_out.size + opcode_info[op].size; { int dsf_; if (unlikely(qjs_dbg_consume_dead_scope(ctx, &dsf_))) { dbuf_put(&bc_out, bc_buf + pos, len); dbuf_putc(&bc_out, OP_set_class_name); dbuf_put_u32(&bc_out, 0x80000000u | (uint32_t)(dsf_ + 2)); break; } }\n"
        "            }\n"
        "            goto no_change;",
        "resolve_variables OP_label dead scope flush",
    )
    patched = _replace_exact_lines(
        patched,
        "                        break;\n"
        "                    }\n"
        "                }\n"
        "            }\n"
        "            break;\n\n"
        "        case OP_leave_scope:",
        "                        break;\n"
        "                    }\n"
        "                }\n"
        "                if (unlikely(qjs_debug_script_registry(ctx->rt) && !qjs_debug_in_eval(ctx->rt))) { dbuf_putc(&bc_out, OP_set_class_name); dbuf_put_u32(&bc_out, 0x80000000u | (uint32_t)(s->scopes[scope].first + 2)); }\n"
        "            }\n"
        "            break;\n"
        "        case OP_leave_scope:",
        "resolve_variables OP_enter_scope marker",
    )
    patched = _replace_exact_lines(
        patched,
        "                        break;\n"
        "                    }\n"
        "                }\n"
        "            }\n"
        "            break;\n\n"
        "        case OP_dispose_scope:",
        "                        break;\n"
        "                    }\n"
        "                }\n"
        "                if (unlikely(qjs_debug_script_registry(ctx->rt) && !qjs_debug_in_eval(ctx->rt))) { int pf_ = (s->scopes[scope].parent >= 0) ? s->scopes[s->scopes[scope].parent].first : -1; dbuf_putc(&bc_out, OP_set_class_name); dbuf_put_u32(&bc_out, 0x80000000u | (uint32_t)(pf_ + 2)); }\n"
        "            }\n"
        "            break;\n"
        "        case OP_dispose_scope:",
        "resolve_variables OP_leave_scope marker",
    )
    patched = _replace_exact_lines(
        patched,
        "        case OP_set_class_name:\n"
        "            /* only used during parsing */\n"
        "            break;",
        "        case OP_set_class_name:\n"
        "            if (unlikely(get_u32(bc_buf + pos + 1) == 0xFFFFFFFFu)) dbuf_putc(&bc_out, OP_nop);\n"
        "            break;",
        "resolve_variables OP_set_class_name debugger lowering",
    )

    # 9. Pass-3 (resolve_labels):
    #    - Clear stale pending lists at start of resolve_labels.
    #    - Handle OP_nop (record BOTH pc2line and pending_debugger_pc at the SAME start nop_pc
    #      BEFORE emitting OP_nop) and OP_set_class_name (emit 0 bytes, record scope event).
    #    - Adjust pending PCs during jump shrinking.
    patched = _replace_exact_lines(
        patched,
        "    for (pos = 0; pos < bc_len; pos = pos_next) {\n"
        "        int val;\n"
        "        op = bc_buf[pos];",
        "    qjs_debug_clear_pending_compile(ctx); for (pos = 0; pos < bc_len; pos = pos_next) {\n"
        "        int val;\n"
        "        op = bc_buf[pos];",
        "resolve_labels clear pending",
    )
    patched = _replace_exact_lines(
        patched,
        "        case OP_source_loc:\n"
        "            /* line number info (for debug). We put it in a separate\n"
        "               compressed table to reduce memory usage and get better\n"
        "               performance */\n"
        "            line_num = get_u32(bc_buf + pos + 1);\n"
        "            col_num = get_u32(bc_buf + pos + 5);\n"
        "            break;",
        "        case OP_nop:\n"
        "            { int nop_pc = bc_out.size; add_pc2line_info(s, nop_pc, line_num, col_num); qjs_debug_record_pending_debugger_pc(ctx, nop_pc); dbuf_putc(&bc_out, OP_nop); } break;\n"
        "        case OP_set_class_name:\n"
        "            { uint32_t dtag_ = get_u32(bc_buf + pos + 1); if ((dtag_ & 0x80000000u) && dtag_ != 0xFFFFFFFFu) qjs_debug_record_pending_scope_event(ctx, bc_out.size, (int)(dtag_ & 0x7FFFFFFFu) - 2); } break;\n"
        "        case OP_source_loc:\n"
        "            line_num = get_u32(bc_buf + pos + 1); col_num = get_u32(bc_buf + pos + 5);\n"
        "            break;",
        "resolve_labels OP_nop and scope events",
    )
    patched = _replace_exact_lines(
        patched,
        "                for (j = 0; j < s->source_loc_count; j++) {\n"
        "                    if (s->source_loc_slots[j].pc > pos)\n"
        "                        s->source_loc_slots[j].pc -= delta;\n"
        "                }",
        "                for (j = 0; j < s->source_loc_count; j++) {\n"
        "                    if (s->source_loc_slots[j].pc > pos)\n"
        "                        s->source_loc_slots[j].pc -= delta;\n"
        "                } qjs_debug_adjust_pending_pcs(ctx, pos, delta);",
        "resolve_labels jump shrink adjustment",
    )

    # 10. Bytecode registration (js_create_function) & cleanup (free_function_bytecode).
    patched = _replace_exact_lines(
        patched,
        "    add_gc_object(ctx->rt, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);",
        "    add_gc_object(ctx->rt, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE); qjs_debug_register_bytecode(ctx, b);",
        "js_create_function register bytecode",
    )
    patched = _replace_exact_lines(
        patched,
        " fail:\n    js_free_function_def(ctx, fd);\n    return JS_EXCEPTION;",
        " fail:\n    qjs_debug_clear_pending_compile(ctx); js_free_function_def(ctx, fd);\n    return JS_EXCEPTION;",
        "js_create_function fail cleanup",
    )
    patched = _replace_exact_lines(
        patched,
        "    if (b->byte_code_buf)\n        free_bytecode_atoms(rt, b->byte_code_buf, b->byte_code_len, true);",
        "    qjs_debug_unregister_bytecode(rt, b); if (b->byte_code_buf)\n        free_bytecode_atoms(rt, b->byte_code_buf, b->byte_code_len, true);",
        "free_function_bytecode unregister",
    )

    # 11. Re-entrant script source registration strictly scoped around js_create_function,
    #     plus debug-eval `this` synthesis in __JS_EvalInternal.
    patched = _replace_exact_lines(
        patched,
        "    fd->has_this_binding = (eval_type != JS_EVAL_TYPE_DIRECT);",
        "    fd->has_this_binding = (eval_type != JS_EVAL_TYPE_DIRECT) || qjs_debug_eval_force_this(ctx->rt);",
        "__JS_EvalInternal debug eval this synthesis",
    )
    patched = _replace_exact_lines(
        patched,
        "    err = js_parse_program(s);\n"
        "    if (err) {\n"
        "    fail:\n"
        "        free_token(s, &s->token);\n"
        "        js_free_function_def(ctx, fd);\n"
        "        goto fail1;\n"
        "    }",
        "    qjs_debug_reset_parsed_directives(ctx); err = js_parse_program(s);\n"
        "    if (err) {\n"
        "    fail:\n"
        "        qjs_debug_reset_parsed_directives(ctx); free_token(s, &s->token);\n"
        "        js_free_function_def(ctx, fd);\n"
        "        goto fail1;\n"
        "    }",
        "__JS_EvalInternal reset parsed comment directives",
    )
    patched = _replace_exact_lines(
        patched,
        "    /* create the function object and all the enclosed functions */\n"
        "    fun_obj = js_create_function(ctx, fd);\n"
        "    if (JS_IsException(fun_obj))\n"
        "        goto fail1;",
        "    { uint32_t dbg_saved_sid_ = 0, dbg_sid_ = qjs_debug_begin_script_compile(ctx, input, input_len, filename, line, flags, &dbg_saved_sid_);\n"
        "    fun_obj = js_create_function(ctx, fd);\n"
        "    qjs_debug_end_script_compile(ctx, dbg_sid_, dbg_saved_sid_, !JS_IsException(fun_obj));\n"
        "    if (JS_IsException(fun_obj)) goto fail1; }",
        "__JS_EvalInternal script compile hook",
    )

    # 12. Chained Promise rejection tracker (preserves host's tracker unconditionally)
    #     and Promise finalizer hook to prune abandoned/handled async dedup entries.
    patched = _replace_exact_lines(
        patched,
        "    if (s && s->promise_state == JS_PROMISE_REJECTED && !s->is_handled &&\n"
        "        rt->host_promise_rejection_tracker) {\n"
        "        rt->host_promise_rejection_tracker(ctx, promise, s->promise_result,\n"
        "                                           is_handled, rt->host_promise_rejection_tracker_opaque);\n"
        "    }",
        "    if (s && s->promise_state == JS_PROMISE_REJECTED && !s->is_handled) {\n"
        "        if (rt->host_promise_rejection_tracker) rt->host_promise_rejection_tracker(ctx, promise, s->promise_result, is_handled, rt->host_promise_rejection_tracker_opaque);\n"
        "        qjs_debug_on_promise_rejection(ctx, promise, s->promise_result, is_handled);\n"
        "    }",
        "call_promise_rejection_tracker chain hook",
    )
    patched = _replace_exact_lines(
        patched,
        "    else { args[0] = promise; args[1] = resolution; args[2] = then; JS_EnqueueJob(ctx, js_promise_resolve_thenable_job, 3, args); JS_FreeValue(ctx, then); }\n"
        "    return JS_UNDEFINED;\n"
        "}",
        "    else { args[0] = promise; args[1] = resolution; args[2] = then; JS_EnqueueJob(ctx, js_promise_resolve_thenable_job, 3, args); JS_FreeValue(ctx, then); }\n"
        "    return unlikely(ctx->rt->hard_unwind_active) ? JS_EXCEPTION : JS_UNDEFINED;\n"
        "}",
        "js_promise_settle hard unwind return hook",
    )
    patched = _replace_exact_lines(
        patched,
        "static void async_func_free(JSRuntime *rt, JSAsyncFunctionState *s)\n"
        "{\n"
        "    JSStackFrame *sf;\n"
        "    JSValue *sp;\n\n"
        "    sf = &s->frame;",
        "static void async_func_free(JSRuntime *rt, JSAsyncFunctionState *s)\n"
        "{\n"
        "    JSStackFrame *sf;\n"
        "    JSValue *sp;\n\n"
        "    sf = &s->frame; qjs_debug_on_async_func_free(rt, sf);",
        "async_func_free throw_stack cleanup hook",
    )
    patched = _replace_exact_lines(
        patched,
        "static void js_promise_finalizer(JSRuntime *rt, JSValueConst val)\n"
        "{\n"
        "    JSPromiseData *s = JS_GetOpaque(val, JS_CLASS_PROMISE);\n"
        "    struct list_head *el, *el1;\n"
        "    int i;\n\n"
        "    if (!s)\n"
        "        return;",
        "static void js_promise_finalizer(JSRuntime *rt, JSValueConst val)\n"
        "{\n"
        "    JSPromiseData *s = JS_GetOpaque(val, JS_CLASS_PROMISE);\n"
        "    struct list_head *el, *el1;\n"
        "    int i;\n\n"
        "    qjs_debug_on_promise_free(rt, val); if (!s)\n"
        "        return;",
        "js_promise_finalizer dedup cleanup hook",
    )

    # 13. Include debug-core.inc AFTER #undef malloc/free/realloc at the end of quickjs.c.
    tail_old = (
        "    va_end(ap);\n\n"
        "    return rv;\n"
        "}\n"
        '#include "src/common/internal/turbo-runtime.inc"\n'
        "#undef malloc\n"
        "#undef free\n"
        "#undef realloc"
    )
    tail_new = (
        "    va_end(ap); return rv; }\n\n\n"
        '#include "src/common/internal/turbo-runtime.inc"\n'
        "#undef malloc\n"
        "#undef free\n"
        "#undef realloc\n"
        '#include "src/common/debug/debug-core.inc"'
    )
    patched = _replace_exact_lines(patched, tail_old, tail_new, "debug-core.inc tail include")

    if patched.count("\n") != before_lines:
        raise ValueError(
            f"Debugger overlay changed logical line count: {before_lines} -> {patched.count(chr(10))}"
        )
    return patched
