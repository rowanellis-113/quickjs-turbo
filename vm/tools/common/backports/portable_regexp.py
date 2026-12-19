"""Reuse the accepted C RegExp/wire semantics without the native frame ABI."""

import hashlib
import importlib.util
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from paths import source_file


def _module(source, name, path):
    spec = importlib.util.spec_from_file_location(name, source / path)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


def apply_wire_source_offsets_and_inline_pc2line(body, preserve_lines=False):
    """Overlay opt-in JS_WRITE_OBJ_SOURCE_OFFSETS & inline pc2line on standard wire functions.

    Default JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE) remains 100% QuickJS-NG 0.18.0
    wire-compatible; inline pc2line header & immutable source offsets are emitted only
    when explicitly requested via JS_WRITE_OBJ_SOURCE_OFFSETS or JS_WRITE_OBJ_INLINE_PC2LINE.
    JS_ReadFunctionTag accepts both upstream and extended formats, preserving exact
    js_mallocz call count (3) for native own-bytecode verification.
    """
    edits = [
        # QBC v3 reuses the standard module descriptor. Its entry lives in the
        # function directory, never in a second copy of the bytecode tree.
        (
            "static int JS_WriteModule(BCWriterState *s, JSValueConst obj)",
            "static int JS_WriteModule(BCWriterState *s, JSValueConst obj, bool with_function)",
            "JS_WriteModule descriptor mode",
        ),
        (
            "    if (JS_WriteObjectRec(s, m->func_obj))",
            "    if (with_function && JS_WriteObjectRec(s, m->func_obj))",
            "JS_WriteModule optional entry",
        ),
        (
            "        if (JS_WriteModule(s, obj))",
            "        if (JS_WriteModule(s, obj, true))",
            "JS_WriteObjectRec standard module entry",
        ),
        (
            "static JSValue JS_ReadModule(BCReaderState *s)",
            "static JSValue JS_ReadModule(BCReaderState *s, JSValueConst lazy_root)",
            "JS_ReadModule descriptor mode",
        ),
        (
            "/* object list */\n",
            "/* object list */\n"
            "#ifndef JS_WRITE_OBJ_SOURCE_OFFSETS\n"
            "#define JS_WRITE_OBJ_SOURCE_OFFSETS (1 << 6)\n"
            "#endif\n"
            "#ifndef JS_WRITE_OBJ_INLINE_PC2LINE\n"
            "#define JS_WRITE_OBJ_INLINE_PC2LINE (1 << 7)\n"
            "#endif\n",
            "wire flag defines",
        ),
        (
            "    bool allow_debug;\n",
            "    bool allow_debug; bool allow_source_offsets; bool allow_inline_pc2line;\n",
            "BCWriterState flags",
        ),
        (
            "    s->allow_debug = ((flags & JS_WRITE_OBJ_STRIP_DEBUG) == 0);\n",
            "    s->allow_debug = ((flags & JS_WRITE_OBJ_STRIP_DEBUG) == 0); "
            "s->allow_source_offsets = ((flags & (1 << 6)) != 0); "
            "s->allow_inline_pc2line = ((flags & ((1 << 6) | (1 << 7))) != 0);\n",
            "JS_WriteObject2 flag init",
        ),
        (
            "    int idx, i;\n",
            "    int idx, i; int emit_source_offset, emit_header_pc2line_len;\n",
            "JS_WriteFunctionTag locals",
        ),
        (
            "    bc_set_flags(&flags, &idx, s->allow_debug, 1);\n",
            "    bc_set_flags(&flags, &idx, s->allow_debug, 1); "
            "emit_source_offset = (s->allow_debug && s->allow_source && s->allow_source_offsets && b->source && b->source_len > 0 && "
            "js_source_slice_is_immutable(s->ctx->rt, b->source, (size_t)b->source_len)); "
            "emit_header_pc2line_len = (s->allow_debug && s->allow_inline_pc2line && b->pc2line_len > 0); "
            "bc_set_flags(&flags, &idx, emit_source_offset, 1); "
            "bc_set_flags(&flags, &idx, emit_header_pc2line_len, 1);\n",
            "JS_WriteFunctionTag ext flags",
        ),
        (
            "    bc_put_leb128(s, b->byte_code_len);\n",
            "    bc_put_leb128(s, b->byte_code_len); "
            "if (emit_header_pc2line_len) bc_put_leb128(s, b->pc2line_len);\n",
            "JS_WriteFunctionTag header pc2line_len",
        ),
        (
            "        bc_put_leb128(s, b->pc2line_len);\n"
            "        dbuf_put(&s->dbuf, b->pc2line_buf, b->pc2line_len);\n"
            "        if (s->allow_source && b->source) {\n"
            "            bc_put_leb128(s, b->source_len);\n"
            "            dbuf_put(&s->dbuf, b->source, b->source_len);\n"
            "        } else {\n"
            "            bc_put_leb128(s, 0);\n"
            "        }",
            "        if (!emit_header_pc2line_len) bc_put_leb128(s, b->pc2line_len);\n"
            "        if (b->pc2line_len) dbuf_put(&s->dbuf, b->pc2line_buf, b->pc2line_len);\n"
            "        if (emit_source_offset) {\n"
            "            bc_put_leb128(s, b->source_len);\n"
            "            bc_put_leb128(s, (uint32_t)(b->source - s->ctx->rt->ro_source_base));\n"
            "        } else if (s->allow_source && b->source) {\n"
            "            bc_put_leb128(s, b->source_len); dbuf_put(&s->dbuf, b->source, b->source_len);\n"
            "        } else { bc_put_leb128(s, 0); }",
            "JS_WriteFunctionTag debug tail",
        ),
        (
            "    int idx, i, local_count, has_debug_info;\n",
            "    int idx, i, local_count, has_debug_info, has_source_offset, has_header_pc2line_len;\n",
            "JS_ReadFunctionTag locals",
        ),
        (
            "    has_debug_info = bc_get_flags(v16, &idx, 1);\n",
            "    has_debug_info = bc_get_flags(v16, &idx, 1); "
            "has_source_offset = bc_get_flags(v16, &idx, 1); "
            "has_header_pc2line_len = bc_get_flags(v16, &idx, 1); "
            'if ((has_source_offset || has_header_pc2line_len) && !has_debug_info) { JS_ThrowSyntaxError(ctx, "invalid function debug flags"); goto fail; }\n',
            "JS_ReadFunctionTag ext flags",
        ),
        (
            "    if (bc_get_leb128_int(s, &bc.byte_code_len))\n        goto fail;\n",
            "    if (bc_get_leb128_int(s, &bc.byte_code_len) || bc.byte_code_len < 0)\n"
            '        goto fail; if (has_header_pc2line_len) { if (bc_get_leb128_int(s, &bc.pc2line_len) || bc.pc2line_len <= 0 || (size_t)bc.pc2line_len > (size_t)(s->buf_end - s->ptr)) { if (!JS_HasException(ctx)) JS_ThrowSyntaxError(ctx, "invalid inline pc2line length"); goto fail; } }\n',
            "JS_ReadFunctionTag header pc2line_len",
        ),
        (
            "        if (bc_get_leb128_int(s, &b->pc2line_len))\n"
            "            goto fail;\n"
            "        if (b->pc2line_len) {\n"
            '            bc_read_trace(s, "positions: %d bytes\\n", b->pc2line_len);\n'
            "            b->pc2line_buf = js_mallocz(ctx, b->pc2line_len);\n"
            "            if (!b->pc2line_buf)\n"
            "                goto fail;\n"
            "            if (bc_get_buf(s, b->pc2line_buf, b->pc2line_len))\n"
            "                goto fail;\n"
            "        }\n"
            "        if (bc_get_leb128_int(s, &b->source_len))\n"
            "            goto fail;\n"
            "        if (b->source_len) {",
            "        if (has_header_pc2line_len) {\n"
            '            bc_read_trace(s, "positions: %d bytes\\n", b->pc2line_len);\n'
            "            b->pc2line_buf = b->byte_code_buf - b->pc2line_len;\n"
            "            if (bc_get_buf(s, b->pc2line_buf, b->pc2line_len)) goto fail;\n"
            "        } else {\n"
            "            if (bc_get_leb128_int(s, &b->pc2line_len) || b->pc2line_len < 0) goto fail;\n"
            "            if (b->pc2line_len) {\n"
            '                bc_read_trace(s, "positions: %d bytes\\n", b->pc2line_len);\n'
            "                b->pc2line_buf = js_mallocz(ctx, b->pc2line_len);\n"
            "                if (!b->pc2line_buf) goto fail;\n"
            "                if (bc_get_buf(s, b->pc2line_buf, b->pc2line_len)) goto fail;\n"
            "            } }\n"
            '        if (bc_get_leb128_int(s, &b->source_len) || b->source_len < 0) goto fail; if (has_source_offset) { uint32_t src_off = 0; size_t ro_len; if (b->source_len <= 0 || !ctx->rt->ro_source_base || bc_get_leb128(s, &src_off)) { if (!JS_HasException(ctx)) JS_ThrowSyntaxError(ctx, "invalid immutable source offset"); goto fail; } ro_len = (size_t)(ctx->rt->ro_source_end - ctx->rt->ro_source_base); if ((size_t)src_off > ro_len || (size_t)b->source_len > ro_len - (size_t)src_off) { JS_ThrowSyntaxError(ctx, "immutable source offset out of range"); goto fail; } b->source = (char *)(ctx->rt->ro_source_base + src_off); } else if (b->source_len) {',
            "JS_ReadFunctionTag debug tail (4-space)",
        ),
        (
            "    bool allow_bytecode;\n    bool allow_reference;",
            "    bool allow_bytecode; uint8_t bc_pos;\n    bool allow_reference;",
            "BCReaderState bc_pos context mask",
        ),
        (
            "    if (JS_ReadObjectAtoms(s)) {\n"
            "        obj = JS_EXCEPTION;\n"
            "    } else {\n"
            "        obj = JS_ReadObjectRec(s);\n"
            "    }",
            "    if (JS_ReadObjectAtoms(s)) {\n"
            "        obj = JS_EXCEPTION;\n"
            "    } else {\n"
            "        s->bc_pos = s->allow_bytecode ? 3u : 0u; obj = JS_ReadObjectRec(s);\n"
            "    }",
            "JS_ReadObject2 root bc_pos",
        ),
        (
            "static JSValue JS_ReadObjectRec(BCReaderState *s)\n"
            "{\n"
            "    JSContext *ctx = s->ctx;\n"
            "    uint8_t tag;",
            "static JSValue JS_ReadObjectRec(BCReaderState *s)\n"
            "{\n"
            "    JSContext *ctx = s->ctx; uint8_t bc_pos = s->bc_pos; s->bc_pos = 0;\n"
            "    uint8_t tag;",
            "JS_ReadObjectRec consume bc_pos",
        ),
        (
            "    case BC_TAG_FUNCTION_BYTECODE:\n"
            "        if (!s->allow_bytecode)\n"
            "            goto no_allow_bytecode;\n"
            "        obj = JS_ReadFunctionTag(s);\n"
            "        break;\n"
            "    case BC_TAG_MODULE:\n"
            "        if (!s->allow_bytecode) {\n"
            "        no_allow_bytecode:\n"
            '            return JS_ThrowSyntaxError(ctx, "no bytecode allowed");\n'
            "        }\n"
            "        obj = JS_ReadModule(s);\n"
            "        break;",
            "    case BC_TAG_FUNCTION_BYTECODE:\n"
            "        if (!(bc_pos & 2u))\n"
            "            goto no_allow_bytecode;\n"
            "        obj = JS_ReadFunctionTag(s);\n"
            "        break;\n"
            "    case BC_TAG_MODULE:\n"
            "        if (!(bc_pos & 1u)) {\n"
            "        no_allow_bytecode:\n"
            '            return JS_ThrowSyntaxError(ctx, "no bytecode allowed");\n'
            "        }\n"
            "        obj = JS_ReadModule(s, JS_UNDEFINED);\n"
            "        break;",
            "JS_ReadObjectRec enforce bc_pos on FUNCTION_BYTECODE and MODULE",
        ),
        (
            "        for(i = 0; i < b->cpool_count; i++) {\n"
            "            JSValue val;\n"
            "            val = JS_ReadObjectRec(s);",
            "        for(i = 0; i < b->cpool_count; i++) {\n"
            "            JSValue val;\n"
            "            s->bc_pos = s->allow_bytecode ? 2u : 0u; val = JS_ReadObjectRec(s);",
            "JS_ReadFunctionTag cpool allow nested FUNCTION_BYTECODE",
        ),
        (
            "    for(i = 0; i < prop_count; i++) {\n"
            "        if (bc_get_atom(s, &atom))\n"
            "            goto fail;",
            "    for(i = 0; i < prop_count; i++) {\n"
            '        if (bc_get_atom(s, &atom) || (unlikely(atom == JS_ATOM_NULL) && (JS_ThrowSyntaxError(ctx, "invalid property atom"), 1)))\n'
            "            goto fail;",
            "JS_ReadObjectTag reject JS_ATOM_NULL property key",
        ),
        (
            "    if (bc_get_atom(s, &module_name))\n        goto fail;",
            '    if (bc_get_atom(s, &module_name) || (unlikely(module_name == JS_ATOM_NULL) && (JS_ThrowSyntaxError(ctx, "invalid module atom"), 1)))\n        goto fail;',
            "JS_ReadModule reject JS_ATOM_NULL module_name",
        ),
        (
            "            if (bc_get_atom(s, &rme->module_name))\n                goto fail;",
            '            if (bc_get_atom(s, &rme->module_name) || (unlikely(rme->module_name == JS_ATOM_NULL) && (JS_ThrowSyntaxError(ctx, "invalid module atom"), 1)))\n                goto fail;',
            "JS_ReadModule reject JS_ATOM_NULL req module_name",
        ),
        (
            "                if (bc_get_atom(s, &me->local_name))\n                    goto fail;",
            '                if (bc_get_atom(s, &me->local_name) || (unlikely(me->local_name == JS_ATOM_NULL) && (JS_ThrowSyntaxError(ctx, "invalid module atom"), 1)))\n                    goto fail;',
            "JS_ReadModule reject JS_ATOM_NULL export local_name",
        ),
        (
            "            if (bc_get_atom(s, &me->export_name))\n                goto fail;",
            '            if (bc_get_atom(s, &me->export_name) || (unlikely(me->export_name == JS_ATOM_NULL) && (JS_ThrowSyntaxError(ctx, "invalid module atom"), 1)))\n                goto fail;',
            "JS_ReadModule reject JS_ATOM_NULL export_name",
        ),
        (
            "            if (bc_get_atom(s, &mi->import_name))\n                goto fail;",
            '            if (bc_get_atom(s, &mi->import_name) || (unlikely(mi->import_name == JS_ATOM_NULL) && (JS_ThrowSyntaxError(ctx, "invalid module atom"), 1)))\n                goto fail;',
            "JS_ReadModule reject JS_ATOM_NULL import_name",
        ),
        (
            "    m->func_obj = JS_ReadObjectRec(s);\n"
            "    if (JS_IsException(m->func_obj))\n"
            "        goto fail;",
            "    s->bc_pos = s->allow_bytecode ? 2u : 0u; "
            'if (!JS_IsUndefined(lazy_root) && s->ptr != s->buf_end) { JS_ThrowSyntaxError(ctx, "trailing module descriptor data"); goto fail; } '
            "m->func_obj = JS_IsUndefined(lazy_root) ? JS_ReadObjectRec(s) : js_dup(lazy_root);\n"
            '    if (JS_IsException(m->func_obj) || (unlikely(JS_VALUE_GET_TAG(m->func_obj) != JS_TAG_FUNCTION_BYTECODE) && (JS_ThrowSyntaxError(ctx, "invalid module function bytecode"), 1)))\n'
            "        goto fail;",
            "JS_ReadModule require JS_TAG_FUNCTION_BYTECODE func_obj",
        ),
    ]
    # Handle both wire.c (4-space indent in JS_ReadFunctionTag debug block + size_t overflow check)
    # and raw quickjs.c (8-space indent when portable_regexp=OFF).
    for old, new, label in edits:
        if label == "wire flag defines" and preserve_lines:
            new = "/* object list */ /* JS_WRITE_OBJ_SOURCE_OFFSETS=(1<<6), INLINE_PC2LINE=(1<<7) */\n"
        if label == "JS_ReadFunctionTag debug tail (4-space)" and body.count(old) == 0:
            old = "\n".join(
                line[4:] if line.startswith("        ") else line for line in old.splitlines()
            )
            new = "\n".join(
                line[4:] if line.startswith("        ") else line for line in new.splitlines()
            )
        if preserve_lines:
            assert old.count("\n") == new.count("\n"), f"line count mismatch in {label}"
        assert body.count(old) == 1, f"expected 1 site for {label}, got {body.count(old)}"
        body = body.replace(old, new, 1)

    sz_old = (
        "        byte_code_offset_sz = function_size_sz;\n"
        "        if ((size_t)bc.byte_code_len > (size_t)INT32_MAX - function_size_sz) {\n"
        '            JS_ThrowSyntaxError(ctx, "function bytecode size overflow");\n'
        "            goto fail;\n"
        "        }\n"
        "        function_size_sz += (size_t)bc.byte_code_len;"
    )
    sz_new = (
        '        if ((size_t)bc.pc2line_len + 3u > (size_t)INT32_MAX - function_size_sz) { JS_ThrowSyntaxError(ctx, "function bytecode size overflow"); goto fail; } byte_code_offset_sz = (function_size_sz + (size_t)bc.pc2line_len + 3u) & ~(size_t)3u;\n'
        "        if ((size_t)bc.byte_code_len > (size_t)INT32_MAX - byte_code_offset_sz) {\n"
        '            JS_ThrowSyntaxError(ctx, "function bytecode size overflow");\n'
        "            goto fail;\n"
        "        }\n"
        "        function_size_sz = byte_code_offset_sz + (size_t)bc.byte_code_len;"
    )
    raw_old = "    byte_code_offset = function_size;\n    function_size += bc.byte_code_len;"
    raw_new = (
        '    if ((size_t)bc.pc2line_len + 3u > (size_t)INT32_MAX - (size_t)function_size || (size_t)bc.byte_code_len > (size_t)INT32_MAX - (size_t)(((size_t)function_size + (size_t)bc.pc2line_len + 3u) & ~(size_t)3u)) { JS_ThrowSyntaxError(ctx, "function bytecode size overflow"); goto fail; } byte_code_offset = (function_size + bc.pc2line_len + 3) & ~3;\n'
        "    function_size = byte_code_offset + bc.byte_code_len;"
    )
    if body.count(sz_old) == 1:
        if preserve_lines:
            assert sz_old.count("\n") == sz_new.count("\n")
        body = body.replace(sz_old, sz_new, 1)
    else:
        assert body.count(raw_old) == 1, "JS_ReadFunctionTag byte_code_offset anchor changed"
        if preserve_lines:
            assert raw_old.count("\n") == raw_new.count("\n")
        body = body.replace(raw_old, raw_new, 1)
    return body


def portable_core(text, source, build):
    source, build = Path(source), Path(build)
    adapter = _module(
        source, "portable_regexp_adapter", "tools/common/c_extract/object_adapter_c.py"
    )
    regexp = _module(source, "portable_regexp_builtins", "tools/common/c_extract/regexp_c.py")
    wire = _module(source, "portable_regexp_wire", "tools/common/backports/generate-wire.py")
    original = source_file(source, "quickjs.c").read_text(encoding="utf-8")
    generated_wire = wire.generate(source)
    common_wire = source / "src/common/wire/wire.c"
    assert generated_wire == common_wire.read_text(encoding="utf-8"), (
        "Regenerate/review common wire source"
    )
    directory = build.resolve() / "generated/backports"
    directory.mkdir(parents=True, exist_ok=True)
    records = []

    def include(before, body, filename):
        nonlocal text
        assert text.count(before) == 1, "Portable RegExp source anchor changed: " + filename
        path = directory / filename
        content = body.encode("utf-8")
        if not path.exists() or path.read_bytes() != content:
            path.write_bytes(content)
        text = text.replace(before, '#include "' + filename + '"' + "\n" * before.count("\n"), 1)
        records.append(dict(path=str(path), sha256=hashlib.sha256(content).hexdigest()))

    # The common exec retains its original static identity on the C backend.
    functions_for_exec = {m[2]: m[0] for m in adapter.FUNCTION.finditer(original)}
    include(
        functions_for_exec["js_regexp_exec"],
        regexp.exec_body(source, original),
        "quickjs-portable-regexp-exec.h",
    )

    # Share the exact accepted Unicode progress correction. Preserve the
    # original portable callback argv/ownership algorithm and observable gets.
    functions = {m[2]: m[0] for m in adapter.FUNCTION.finditer(original)}
    for name in (
        "js_regexp_Symbol_match",
        "js_regexp_Symbol_replace",
        "js_regexp_Symbol_matchAll",
        "js_regexp_Symbol_split",
    ):
        before = functions[name]
        after = regexp.pinned_unicode_body(name, before)
        if name == "js_regexp_Symbol_split":
            after = regexp.split_body(source, after)
        if name == "js_regexp_Symbol_match":
            anchor = "    // [Symbol.match](str)"
            assert after.count(anchor) == 1, "Review pinned @@match entry"
            decl = "static JSValue js_regexp_empty_global_match(JSContext *ctx, JSValueConst receiver, JSValueConst input);\n"
            entry = """    {
        JSValue fast_m = js_regexp_empty_global_match(ctx, this_val, argv[0]);
        if (!JS_IsUninitialized(fast_m))
            return fast_m;
    }
"""
            after = decl + after.replace(anchor, entry + anchor, 1)
        if name == "js_regexp_Symbol_replace":
            common = (source / "src/common/regexp/replace-empty.inc").read_text(encoding="utf-8")
            anchor = "    // [Symbol.replace](str, rep)"
            assert after.count(anchor) == 1, "Review pinned @@replace entry"
            entry = """    int empty_flags;
    JSProperty *empty_index;
    if (js_regexp_empty_guard(ctx, this_val, argv[0], argv[1], &empty_flags, &empty_index))
        return js_regexp_empty_search(ctx, this_val, argv[0], empty_flags, empty_index);
    {
        JSValue fast_lr = js_regexp_empty_literal_replace(ctx, this_val, argv[0], argv[1]);
        if (!JS_IsUninitialized(fast_lr))
            return fast_lr;
    }

"""
            after = common + "\n" + after.replace(anchor, entry + anchor, 1)
        include(before, after, "quickjs-portable-" + name + ".h")

    # Reuse the whole maintained serializer instead of allowing new RegExp
    # bytecode to escape through the old 0.15.1 wire format. Keep its existing
    # old-format compiler/import translation and malformed-bytecode checks.
    # Portable has no native frame allocator: the original reader uses calloc.
    wire_functions = {m[2]: m for m in adapter.FUNCTION.finditer(generated_wire)}
    old_functions = {m[2]: m for m in adapter.FUNCTION.finditer(original)}
    first = original.rfind(
        "/*******************************************************************/",
        0,
        original.index("/* object list */"),
    )
    old_body = original[first : old_functions["JS_ReadObject"].end()]
    new_first = generated_wire.index(
        "/*******************************************************************/"
    )
    new_body = generated_wire[new_first : wire_functions["JS_ReadObject"].end()]
    allocation = "JS_FrameOwnBytecodeAllocateContext(ctx, function_size)"
    assert new_body.count(allocation) == 1
    new_body = new_body.replace(allocation, "js_mallocz(ctx, function_size)")
    wf_old = "    JSFunctionBytecode *b = JS_VALUE_GET_PTR(obj);\n    uint32_t flags;"
    wf_new = (
        "    JSFunctionBytecode *b = JS_VALUE_GET_PTR(obj);\n"
        "    if (unlikely(!b->byte_code_buf && b->lazy_state && "
        "qjs_lazy_materialize_func(s->ctx, b) < 0))\n"
        "        return -1;\n"
        "    uint32_t flags;"
    )
    assert new_body.count(wf_old) == 1
    new_body = new_body.replace(wf_old, wf_new, 1)
    wo_old = (
        "    memset(s, 0, sizeof(*s));\n"
        "    s->ctx = ctx;\n"
        "    s->allow_bytecode = ((flags & JS_WRITE_OBJ_BYTECODE) != 0);"
    )
    wo_new = (
        "    if (unlikely((flags & (JS_WRITE_OBJ_BYTECODE | (1 << 16))) ==\n"
        "                 (JS_WRITE_OBJ_BYTECODE | (1 << 16)) &&\n"
        "                 JS_VALUE_GET_TAG(obj) == JS_TAG_FUNCTION_BYTECODE)) {\n"
        "        if (psab_tab) {\n"
        "            psab_tab->tab = NULL;\n"
        "            psab_tab->len = 0;\n"
        "        }\n"
        "        return qjs_qbc_write_lazy(ctx, psize, obj, flags & ~(1 << 16));\n"
        "    }\n" + wo_old
    )
    assert new_body.count(wo_old) == 1
    new_body = new_body.replace(wo_old, wo_new, 1)
    ro_old = "    ctx->binary_object_count += 1;\n    ctx->binary_object_size += buf_len;"
    ro_new = (
        ro_old + "\n    if (unlikely((flags & JS_READ_OBJ_BYTECODE) && buf && buf_len >= 4u &&\n"
        "                 buf[0] == 'Q' && buf[1] == 'B' && buf[2] == 'C' && buf[3] == '\\0')) {\n"
        "        if (psab_tab) {\n"
        "            psab_tab->tab = NULL;\n"
        "            psab_tab->len = 0;\n"
        "        }\n"
        "        return qjs_qbc_read_owned(ctx, buf, buf_len, flags);\n"
        "    }"
    )
    assert new_body.count(ro_old) == 1
    new_body = new_body.replace(ro_old, ro_new, 1)
    new_body = apply_wire_source_offsets_and_inline_pc2line(new_body, preserve_lines=False)
    include(
        old_body,
        new_body,
        "quickjs-portable-regexp-wire.h",
    )
    for name in (
        "js_map_read",
        "js_map_write",
        "JS_ReadMap",
        "JS_ReadSet",
        "JS_WriteMap",
        "JS_WriteSet",
    ):
        include(functions[name], wire_functions[name][0], "quickjs-portable-" + name + ".h")
    before = '#include "libregexp.h"'
    assert text.count(before) == 1
    include(
        before,
        '#include "src/common/regexp/libregexp.h"\n',
        "quickjs-portable-regexp-api.h",
    )
    return text, dict(
        mechanism="Accepted common RegExp/Unicode builtin progress and wire compatibility on C backend",
        common_wire_sha256=hashlib.sha256(common_wire.read_bytes()).hexdigest(),
        includes=records,
        line_count_preserved=True,
        native_frame_allocator=False,
        core_whitespace_bool_abi_preserved=True,
        scope="No native frame/object adapter or duplicated serializer; original portable allocation/argv paths retained",
    )
