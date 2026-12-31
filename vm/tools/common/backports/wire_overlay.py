"""Wire format overlay for optional QBC v2 source offsets and inline pc2line."""


def apply_wire_source_offsets_and_inline_pc2line(body, preserve_lines=False):
    """Overlay opt-in JS_WRITE_OBJ_SOURCE_OFFSETS & inline pc2line on standard wire functions.

    Default JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE) remains 100% QuickJS-NG 0.18.0
    wire-compatible; inline pc2line header & immutable source offsets are emitted only
    when explicitly requested via JS_WRITE_OBJ_SOURCE_OFFSETS or JS_WRITE_OBJ_INLINE_PC2LINE.
    JS_ReadFunctionTag accepts both upstream and extended formats, preserving exact
    js_mallocz call count (3) for native own-bytecode verification.
    """
    edits = [
        # QBC v2 modules reuse the standard module descriptor. Its entry lives in the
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
