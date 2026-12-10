"""Rebuild the retained serializer from this checkout's original engine."""

import argparse
import hashlib
import importlib.util
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from common.paths import activate_tools, source_file, tool_path

activate_tools()
spec = importlib.util.spec_from_file_location("wire_source_parser", tool_path("object-adapter-c"))
adapter = importlib.util.module_from_spec(spec)
spec.loader.exec_module(adapter)


def replace_once(text, before, after):
    if text.count(before) != 1:
        raise ValueError("Review upstream wire change near: " + before[:100])
    return text.replace(before, after, 1)


def generate(source):
    core = source_file(source, "quickjs.c").read_text(encoding="utf-8")
    legacy_regexp = (
        hashlib.sha256(core.encode()).hexdigest()
        == "ddab054455e43cfafbe5c0671fa38acd9f3a1eac4ce2a49a97dfec6437701ebe"
    )
    functions = {match[2]: match for match in adapter.FUNCTION.finditer(core)}
    first = core.index("/* object list */")
    first = core.rfind(
        "/*******************************************************************/", 0, first
    )
    body = core[first : functions["JS_ReadObject"].end()] + "\n\n"
    body += re.search(r"^#define MAGIC_SET[^\n]*", core, re.M)[0] + "\n"
    body += (
        "\n\n".join(
            functions[name][0]
            for name in (
                "js_map_read",
                "js_map_write",
                "JS_ReadMap",
                "JS_ReadSet",
                "JS_WriteMap",
                "JS_WriteSet",
            )
        )
        + "\n"
    )
    body = replace_once(
        body,
        "    bool allow_debug;\n",
        "    bool allow_debug;\n#ifdef QJS_FRAME_REGEXP_LEGACY_WIRE\n    bool extended_regexp;\n#endif\n",
    )

    def edit(name, changes):
        nonlocal body
        original = functions[name][0]
        modified = original
        for before, after in changes:
            modified = replace_once(modified, before, after)
        body = replace_once(body, original, modified)

    edit(
        "bc_put_atom",
        [
            (
                "        if (bc_atom_to_idx(s, &v, atom))\n            return -1;",
                "        if (bc_atom_to_idx(s, &v, atom)) {\n"
                "            /* Some writer callers only observe the sticky buffer error. */\n"
                "            dbuf_set_error(&s->dbuf);\n            return -1;\n        }",
            )
        ],
    )
    edit(
        "JS_WriteFunctionTag",
        [
            (
                "    int idx, i;\n",
                "    int idx, i;\n    FrameRegExpConstant *regexp_cpool = NULL;\n",
            ),
            (
                "    for(i = 0; i < b->cpool_count; i++) {\n        if (JS_WriteObjectRec(s, b->cpool[i]))\n            goto fail;\n    }",
                "    if (JS_RegExpConstantMask(s->ctx, b, &regexp_cpool))\n        goto fail;\n"
                "    for(i = 0; i < b->cpool_count; i++) {\n"
                "#ifdef QJS_FRAME_REGEXP_LEGACY_WIRE\n"
                "        if (regexp_cpool && regexp_cpool[i]) {\n"
                "            bc_put_u8(s, BC_TAG_STRING);\n"
                "            if (JS_WritePortableRegExpBytecode(s,\n"
                "                JS_VALUE_GET_STRING(b->cpool[regexp_cpool[i] - 1]),\n"
                "                JS_VALUE_GET_STRING(b->cpool[i])))\n                goto fail;\n"
                "        } else\n#endif\n        {\n"
                "            if (JS_WriteObjectRec(s, b->cpool[i]))\n                goto fail;\n"
                "#ifndef QJS_FRAME_REGEXP_LEGACY_WIRE\n"
                "            if (regexp_cpool && regexp_cpool[i] &&\n"
                "                JS_FinishWriteRegExpBytecode(s, JS_VALUE_GET_STRING(b->cpool[i])))\n                goto fail;\n"
                "#endif\n        }\n    }",
            ),
            (
                "    return 0;\n fail:\n    return -1;",
                "    js_free(s->ctx, regexp_cpool);\n    return 0;\n fail:\n    js_free(s->ctx, regexp_cpool);\n    return -1;",
            ),
        ],
    )
    edit(
        "JS_WriteRegExp",
        [
            (
                "    JS_WriteString(s, bc);\n    return 0;",
                "#ifdef QJS_FRAME_REGEXP_LEGACY_WIRE\n"
                "    return JS_WritePortableRegExpBytecode(s, regexp.pattern, bc);\n"
                "#else\n    JS_WriteString(s, bc);\n"
                "    /* Canonicalize the output copy, never the shared live RegExp string. */\n"
                "    return JS_FinishWriteRegExpBytecode(s, bc);\n#endif",
            )
        ],
    )
    edit(
        "JS_WriteObjectAtoms",
        [
            (
                "    dbuf1 = s->dbuf;",
                "    if (dbuf_error(&s->dbuf))\n        return -1;\n    dbuf1 = s->dbuf;",
            ),
            (
                "    /* XXX: should check for OOM in above phase */",
                "    if (dbuf_error(&s->dbuf))\n        goto fail;",
            ),
            (
                "    bc_put_u8(s, BC_VERSION);",
                "#ifdef QJS_FRAME_REGEXP_LEGACY_WIRE\n"
                "    bc_put_u8(s, s->extended_regexp ? FRAME_REGEXP_WIRE_VERSION : BC_VERSION);\n"
                "#else\n    bc_put_u8(s, BC_VERSION);\n#endif",
            ),
        ],
    )
    edit(
        "bc_get_leb128_int",
        [
            (
                "    return bc_get_leb128(s, (uint32_t *)pval);",
                "    uint32_t v = 0;\n"
                "    if (bc_get_leb128(s, &v))\n"
                "        return -1;\n"
                "    if (unlikely(v > (uint32_t)INT32_MAX)) {\n"
                '        JS_ThrowSyntaxError(s->ctx, "leb128 integer overflow");\n'
                "        return s->error_state = -1;\n"
                "    }\n"
                "    *pval = (int)v;\n"
                "    return 0;",
            )
        ],
    )
    edit(
        "JS_ReadFunctionBytecode",
        [
            (
                "    pos = 0;\n"
                "    while (pos < bc_len) {\n"
                "        op = bc_buf[pos];\n"
                "        len = short_opcode_info(op).size;",
                "    pos = 0;\n"
                "    while ((uint32_t)pos < bc_len) {\n"
                "        op = bc_buf[pos];\n"
                "        if (unlikely(op == 0 || op >= OP_COUNT)) {\n"
                "            b->byte_code_len = pos;\n"
                '            JS_ThrowSyntaxError(s->ctx, "invalid bytecode opcode (%d)", op);\n'
                "            return -1;\n"
                "        }\n"
                "        len = short_opcode_info(op).size;\n"
                "        if (unlikely(len <= 0 || (uint32_t)len > bc_len - (uint32_t)pos)) {\n"
                "            b->byte_code_len = pos;\n"
                '            JS_ThrowSyntaxError(s->ctx, "truncated bytecode instruction (op=%d)", op);\n'
                "            return -1;\n"
                "        }",
            )
        ],
    )
    edit(
        "JS_ReadFunctionTag",
        [
            (
                "    function_size = sizeof(*b);\n"
                "    cpool_offset = (function_size + 7) & ~7;\n"
                "    function_size = cpool_offset + bc.cpool_count * sizeof(*bc.cpool);\n"
                "    vardefs_offset = function_size;\n"
                "    function_size += local_count * sizeof(*bc.vardefs);\n"
                "    closure_var_offset = function_size;\n"
                "    function_size += bc.closure_var_count * sizeof(*bc.closure_var);\n"
                "    byte_code_offset = function_size;\n"
                "    function_size += bc.byte_code_len;\n\n"
                "    b = js_mallocz(ctx, function_size);",
                "    {\n"
                "        size_t expected_locals = (size_t)bc.arg_count + (size_t)bc.var_count;\n"
                "        size_t function_size_sz, cpool_offset_sz, vardefs_offset_sz;\n"
                "        size_t closure_var_offset_sz, byte_code_offset_sz;\n"
                "        if (local_count != 0 && (size_t)local_count != expected_locals) {\n"
                '            JS_ThrowSyntaxError(ctx, "invalid vardef local_count");\n'
                "            goto fail;\n"
                "        }\n"
                "        function_size_sz = sizeof(*b);\n"
                "        cpool_offset_sz = (function_size_sz + 7u) & ~(size_t)7u;\n"
                "        if ((size_t)bc.cpool_count > ((size_t)INT32_MAX - cpool_offset_sz) / sizeof(*bc.cpool)) {\n"
                '            JS_ThrowSyntaxError(ctx, "function bytecode size overflow");\n'
                "            goto fail;\n"
                "        }\n"
                "        function_size_sz = cpool_offset_sz + (size_t)bc.cpool_count * sizeof(*bc.cpool);\n"
                "        vardefs_offset_sz = function_size_sz;\n"
                "        if ((size_t)local_count > ((size_t)INT32_MAX - function_size_sz) / sizeof(*bc.vardefs)) {\n"
                '            JS_ThrowSyntaxError(ctx, "function bytecode size overflow");\n'
                "            goto fail;\n"
                "        }\n"
                "        function_size_sz += (size_t)local_count * sizeof(*bc.vardefs);\n"
                "        closure_var_offset_sz = function_size_sz;\n"
                "        if ((size_t)bc.closure_var_count > ((size_t)INT32_MAX - function_size_sz) / sizeof(*bc.closure_var)) {\n"
                '            JS_ThrowSyntaxError(ctx, "function bytecode size overflow");\n'
                "            goto fail;\n"
                "        }\n"
                "        function_size_sz += (size_t)bc.closure_var_count * sizeof(*bc.closure_var);\n"
                "        byte_code_offset_sz = function_size_sz;\n"
                "        if ((size_t)bc.byte_code_len > (size_t)INT32_MAX - function_size_sz) {\n"
                '            JS_ThrowSyntaxError(ctx, "function bytecode size overflow");\n'
                "            goto fail;\n"
                "        }\n"
                "        function_size_sz += (size_t)bc.byte_code_len;\n"
                "        function_size = (int)function_size_sz;\n"
                "        cpool_offset = (int)cpool_offset_sz;\n"
                "        vardefs_offset = (int)vardefs_offset_sz;\n"
                "        closure_var_offset = (int)closure_var_offset_sz;\n"
                "        byte_code_offset = (int)byte_code_offset_sz;\n"
                "    }\n\n"
                "    b = JS_FrameOwnBytecodeAllocateContext(ctx, function_size);",
            ),
            (
                "            if (bc_get_leb128_int(s, &vd->scope_next))\n"
                "                goto fail;\n"
                "            vd->scope_next--;",
                "            {\n"
                "                uint32_t scope_next_u32;\n"
                "                if (bc_get_leb128(s, &scope_next_u32))\n"
                "                    goto fail;\n"
                "                if (scope_next_u32 == UINT32_MAX)\n"
                "                    vd->scope_next = ARG_SCOPE_END;\n"
                "                else if (unlikely(scope_next_u32 > (uint32_t)INT32_MAX)) {\n"
                '                    JS_ThrowSyntaxError(ctx, "invalid vardef scope_next");\n'
                "                    goto fail;\n"
                "                } else {\n"
                "                    vd->scope_next = (int)scope_next_u32 - 1;\n"
                "                }\n"
                "            }",
            ),
            (
                "        b->source = js_mallocz(ctx, b->source_len + 1);",
                "        b->source = js_mallocz(ctx, (size_t)b->source_len + 1u);",
            ),
            (
                "        if (JS_ReadFunctionBytecode(s, b, byte_code_offset, b->byte_code_len))\n            goto fail;",
                "        if (JS_ReadFunctionBytecode(s, b, byte_code_offset, b->byte_code_len))\n            goto fail;\n"
                "        if (JS_PrepareFunctionRegExp(ctx, b))\n            goto fail;",
            ),
        ],
    )
    edit(
        "JS_ReadModule",
        [
            (
                "    JSContext *ctx = s->ctx;\n    JSValue obj;\n    JSModuleDef *m = NULL;",
                "    JSContext *ctx = s->ctx;\n    int count;\n    JSModuleDef *m = NULL;",
            ),
            (
                "    obj = js_dup(JS_MKPTR(JS_TAG_MODULE, m));\n"
                "    if (bc_get_leb128_int(s, &m->req_module_entries_count))\n"
                "        goto fail;\n"
                "    obj = JS_NewModuleValue(ctx, m);\n"
                "    if (m->req_module_entries_count != 0) {\n"
                "        m->req_module_entries_size = m->req_module_entries_count;\n"
                "        m->req_module_entries = js_mallocz(ctx, sizeof(m->req_module_entries[0]) * m->req_module_entries_size);\n"
                "        if (!m->req_module_entries)\n"
                "            goto fail;",
                "    if (bc_get_leb128_int(s, &count))\n"
                "        goto fail;\n"
                "    if (count != 0) {\n"
                "        if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->req_module_entries[0]))\n"
                "            goto fail;\n"
                "        m->req_module_entries = js_mallocz(ctx, sizeof(m->req_module_entries[0]) * (size_t)count);\n"
                "        if (!m->req_module_entries)\n"
                "            goto fail;\n"
                "        m->req_module_entries_size = count;\n"
                "        m->req_module_entries_count = count;",
            ),
            (
                "    if (bc_get_leb128_int(s, &m->export_entries_count))\n"
                "        goto fail;\n"
                "    if (m->export_entries_count != 0) {\n"
                "        m->export_entries_size = m->export_entries_count;\n"
                "        m->export_entries = js_mallocz(ctx, sizeof(m->export_entries[0]) * m->export_entries_size);\n"
                "        if (!m->export_entries)\n"
                "            goto fail;",
                "    if (bc_get_leb128_int(s, &count))\n"
                "        goto fail;\n"
                "    if (count != 0) {\n"
                "        if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->export_entries[0]))\n"
                "            goto fail;\n"
                "        m->export_entries = js_mallocz(ctx, sizeof(m->export_entries[0]) * (size_t)count);\n"
                "        if (!m->export_entries)\n"
                "            goto fail;\n"
                "        m->export_entries_size = count;\n"
                "        m->export_entries_count = count;",
            ),
            (
                "    if (bc_get_leb128_int(s, &m->star_export_entries_count))\n"
                "        goto fail;\n"
                "    if (m->star_export_entries_count != 0) {\n"
                "        m->star_export_entries_size = m->star_export_entries_count;\n"
                "        m->star_export_entries = js_mallocz(ctx, sizeof(m->star_export_entries[0]) * m->star_export_entries_size);\n"
                "        if (!m->star_export_entries)\n"
                "            goto fail;",
                "    if (bc_get_leb128_int(s, &count))\n"
                "        goto fail;\n"
                "    if (count != 0) {\n"
                "        if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->star_export_entries[0]))\n"
                "            goto fail;\n"
                "        m->star_export_entries = js_mallocz(ctx, sizeof(m->star_export_entries[0]) * (size_t)count);\n"
                "        if (!m->star_export_entries)\n"
                "            goto fail;\n"
                "        m->star_export_entries_size = count;\n"
                "        m->star_export_entries_count = count;",
            ),
            (
                "    if (bc_get_leb128_int(s, &m->import_entries_count))\n"
                "        goto fail;\n"
                "    if (m->import_entries_count != 0) {\n"
                "        m->import_entries_size = m->import_entries_count;\n"
                "        m->import_entries = js_mallocz(ctx, sizeof(m->import_entries[0]) * m->import_entries_size);\n"
                "        if (!m->import_entries)\n"
                "            goto fail;",
                "    if (bc_get_leb128_int(s, &count))\n"
                "        goto fail;\n"
                "    if (count != 0) {\n"
                "        if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->import_entries[0]))\n"
                "            goto fail;\n"
                "        m->import_entries = js_mallocz(ctx, sizeof(m->import_entries[0]) * (size_t)count);\n"
                "        if (!m->import_entries)\n"
                "            goto fail;\n"
                "        m->import_entries_size = count;\n"
                "        m->import_entries_count = count;",
            ),
            (
                "    return obj;\n fail:",
                "    return JS_NewModuleValue(ctx, m);\n fail:",
            ),
        ],
    )
    edit(
        "JS_ReadRegExp",
        [
            (
                "    if (bc->is_wide_char ||\n        lre_check_bytecode(str8(bc), bc->len) != 0) {",
                "#ifdef QJS_FRAME_REGEXP_LEGACY_WIRE\n"
                "    {\n        JSString *runtime = JS_CompileImportedRegExp(ctx, pattern, bc);\n"
                "        if (!runtime) {\n            js_free_string(ctx->rt, pattern);\n"
                "            js_free_string(ctx->rt, bc);\n            return JS_EXCEPTION;\n        }\n"
                "        JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, bc));\n        bc = runtime;\n    }\n"
                "#else\n    /* Restore runtime opcodes only on this private imported copy. */\n"
                "    if (bc->is_wide_char ||\n        lre_prepare_bytecode(str8(bc), bc->len, true) != 0) {",
            ),
            (
                "    return js_regexp_constructor_internal(",
                "#endif\n    return js_regexp_constructor_internal(",
            ),
        ],
    )
    edit(
        "JS_ReadObjectRec",
        [
            (
                "    case BC_TAG_SYMBOL:\n"
                "        {\n"
                "            JSAtom atom;\n"
                "            if (bc_get_atom(s, &atom))\n"
                "                return JS_EXCEPTION;\n"
                "            if (__JS_AtomIsConst(atom)) {\n"
                "                obj = JS_AtomToValue(s->ctx, atom);\n"
                "            } else {\n"
                "                JSAtomStruct *p = s->ctx->rt->atom_array[atom];\n"
                "                obj = JS_NewSymbolFromAtom(s->ctx, atom, p->atom_type);\n"
                "            }\n"
                "        }\n"
                "        break;",
                "    case BC_TAG_SYMBOL:\n"
                "        {\n"
                "            JSAtom atom;\n"
                "            if (bc_get_atom(s, &atom))\n"
                "                return JS_EXCEPTION;\n"
                "            if (unlikely(__JS_AtomIsTaggedInt(atom))) {\n"
                '                return JS_ThrowSyntaxError(ctx, "invalid symbol atom");\n'
                "            }\n"
                "            if (__JS_AtomIsConst(atom)) {\n"
                "                if (unlikely(atom < JS_ATOM_Symbol_toPrimitive || atom >= JS_ATOM_END)) {\n"
                '                    return JS_ThrowSyntaxError(ctx, "invalid const symbol atom");\n'
                "                }\n"
                "                obj = JS_AtomToValue(s->ctx, atom);\n"
                "            } else {\n"
                "                JSAtomStruct *p = s->ctx->rt->atom_array[atom];\n"
                "                if (unlikely(!p || (p->atom_type != JS_ATOM_TYPE_SYMBOL &&\n"
                "                                    p->atom_type != JS_ATOM_TYPE_GLOBAL_SYMBOL))) {\n"
                "                    JS_FreeAtom(s->ctx, atom);\n"
                '                    return JS_ThrowSyntaxError(ctx, "invalid symbol atom");\n'
                "                }\n"
                "                obj = JS_NewSymbolFromAtom(s->ctx, atom, p->atom_type);\n"
                "                JS_FreeAtom(s->ctx, atom);\n"
                "            }\n"
                "        }\n"
                "        break;",
            )
        ],
    )
    edit(
        "JS_ReadObjectAtoms",
        [
            (
                "    if (v8 != BC_VERSION) {",
                "    if (v8 != BC_VERSION\n"
                "#ifdef QJS_FRAME_REGEXP_LEGACY_WIRE\n        && v8 != FRAME_REGEXP_WIRE_VERSION\n"
                "#endif\n       ) {",
            )
        ],
    )
    at = body.index("static int JS_WriteFunctionTag(")
    body = body[:at] + '#include "src/common/wire/regexp_wire.inc"\n\n' + body[at:]
    return (
        "/* Generated from quickjs.c SHA256 "
        + hashlib.sha256(core.encode()).hexdigest()
        + "; do not edit. */\n"
        + ("#define QJS_FRAME_REGEXP_LEGACY_WIRE 1\n" if legacy_regexp else "")
        + '#include "src/common/regexp/libregexp.h"\n#include "interpreter-wire-private.h"\n'
        "extern void *JS_FrameOwnBytecodeAllocateContext(JSContext *,size_t);\n" + body
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    body = generate(args.source.resolve())
    if args.check:
        if not args.output.is_file() or args.output.read_text(encoding="utf-8") != body:
            raise SystemExit(
                "Wire source is stale; regenerate it and review the upstream serializer changes"
            )
    else:
        args.output.write_text(body, encoding="utf-8", newline="\n")
    print("Wire: current upstream format plus retained RegExp/ownership/OOM behavior verified")


if __name__ == "__main__":
    main()
