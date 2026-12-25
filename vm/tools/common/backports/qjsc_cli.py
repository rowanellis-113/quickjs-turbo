"""Generate the isolated qjsc CLI overlay (generated/cli/qjsc.c) without editing qjsc.c.

Enables unified QBC v2 lazy bytecode output by default (with --legacy-bytecode
fallback to stock QuickJS-NG v29 eager bytecode), zero-copy .rodata loading
(QJS_READ_OBJ_STATIC_BUF = 1 << 17) in generated OUTPUT_C_MAIN executables,
and Pure-C whole-unit QBC-AOT optimization (`--aot` and `--aot-stats`, when
built with QJS_HAS_TALARIA_AOT=1).
"""

import argparse
import hashlib
import json
from pathlib import Path

SOURCE_SHA256 = "0d8ce14fce606a87bbdf9521badd2147c12a1ad5961510fec9e69a3292e59a47"

QBC_AOT_HELPERS_C = r"""static int strip;
static bool legacy_bytecode = false;
static bool aot_mode = false;
#ifdef QJS_HAS_TALARIA_AOT
static bool aot_stats = false;
#endif
#if !defined(__SANITIZE_ADDRESS__) && defined(__has_feature)
#if __has_feature(address_sanitizer)
#define __SANITIZE_ADDRESS__ 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) && (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)
__attribute__((weak, visibility("default"))) const char *__asan_default_options(void)
{
    return "detect_stack_use_after_return=0";
}
#endif

#ifdef QJS_HAS_TALARIA_AOT
#define QJS_WRITE_OBJ_LAZY_INLINE_SOURCE_CLI (1 << 18)
#define QJS_WRITE_OBJ_AOT_CLI                (1 << 19)
#define QJS_WRITE_OBJ_AOT_STATS_CLI          (1 << 20)

JS_EXTERN uint8_t *QJS_WriteLazyBytecodeBundle(JSContext *ctx, size_t *psize, uint32_t count,
                                               const JSValueConst *objs, const uint8_t *load_only,
                                               int flags);

static JSValue *aot_objs = NULL;
static uint8_t *aot_load_only = NULL;
static size_t aot_obj_count = 0;
static size_t aot_obj_cap = 0;
static char aot_root_cname[1024];

static void dump_hex(FILE *f, const uint8_t *buf, size_t len);
void namelist_add(namelist_t *lp, const char *name, const char *short_name, int flags);

static void qbc_aot_record_entry(JSContext *ctx, JSValueConst obj, const char *c_name,
                                 bool load_only)
{
    if (!load_only || aot_root_cname[0] == '\0')
        js__pstrcpy(aot_root_cname, sizeof(aot_root_cname), c_name);
    if (aot_obj_count >= aot_obj_cap) {
        size_t ncap = aot_obj_cap ? aot_obj_cap * 2u : 8u;
        JSValue *no = realloc(aot_objs, ncap * sizeof(*no));
        uint8_t *nl = realloc(aot_load_only, ncap * sizeof(*nl));
        if (!no || !nl) {
            fprintf(stderr, "qjsc: out of memory\n");
            exit(1);
        }
        aot_objs = no;
        aot_load_only = nl;
        aot_obj_cap = ncap;
    }
    aot_objs[aot_obj_count] = JS_DupValue(ctx, obj);
    aot_load_only[aot_obj_count] = load_only ? 1u : 0u;
    aot_obj_count++;
}

static void qbc_aot_free_entries(JSContext *ctx)
{
    for (size_t i = 0; i < aot_obj_count; i++)
        JS_FreeValue(ctx, aot_objs[i]);
    free(aot_objs);
    free(aot_load_only);
    aot_objs = NULL;
    aot_load_only = NULL;
    aot_obj_count = 0;
    aot_obj_cap = 0;
}

static void qbc_aot_emit_output(JSContext *ctx, FILE *fo)
{
    if (aot_obj_count == 0)
        return;
    int lflags = QJS_WRITE_OBJ_AOT_CLI;
    if (aot_stats)
        lflags |= QJS_WRITE_OBJ_AOT_STATS_CLI;
    if (strip) {
        lflags |= JS_WRITE_OBJ_STRIP_SOURCE;
        if (strip > 1)
            lflags |= JS_WRITE_OBJ_STRIP_DEBUG;
    } else {
        lflags |= QJS_WRITE_OBJ_LAZY_INLINE_SOURCE_CLI;
    }
    size_t final_len = 0;
    uint8_t *final_buf = QJS_WriteLazyBytecodeBundle(
        ctx, &final_len, (uint32_t)aot_obj_count, (const JSValueConst *)aot_objs,
        aot_load_only, lflags);
    if (!final_buf) {
        qbc_aot_free_entries(ctx);
        js_std_dump_error(ctx);
        exit(1);
    }
    if (output_type == OUTPUT_RAW) {
        fwrite(final_buf, 1, final_len, fo);
    } else {
        const char *cname = aot_root_cname[0] ? aot_root_cname : "qjsc_aot_bundle";
        fprintf(fo, "const uint32_t %s_size = %u;\n\n", cname, (unsigned int)final_len);
        fprintf(fo, "const uint8_t %s[%u] = {\n", cname, (unsigned int)final_len);
        dump_hex(fo, final_buf, final_len);
        fprintf(fo, "};\n\n");
        namelist_add(&cname_list, cname, NULL, 0);
    }
    js_free(ctx, final_buf);
    qbc_aot_free_entries(ctx);
}
#endif
"""


def _replace_once(text, old, new, label):
    if text.count(old) != 1:
        raise ValueError(
            f"upstream qjsc.c changed: review {label} anchor (count={text.count(old)})"
        )
    return text.replace(old, new, 1)


def compiler_input(root, build):
    root, build = Path(root), Path(build)
    original = root / "qjsc.c"
    if not original.is_file() and (root.parent / "qjsc.c").is_file():
        original = root.parent / "qjsc.c"
    raw = original.read_bytes()
    data = raw.replace(b"\r\n", b"\n")
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError("upstream qjsc.c changed: review the qjsc CLI overlay")
    text = data.decode("utf-8")

    # 1. Add legacy_bytecode toggle + Pure-C whole-unit QBC-AOT helpers.
    text = _replace_once(
        text,
        "static int strip;\n",
        QBC_AOT_HELPERS_C,
        "qjsc.c globals",
    )

    # 2. Handle Windows path separators in get_c_name().
    text = _replace_once(
        text,
        "    p = strrchr(file, '/');\n",
        "    p = strrchr(file, '/');\n"
        "#ifdef _WIN32\n"
        "    {\n"
        "        const char *p_bs = strrchr(file, '\\\\');\n"
        "        if (p_bs && (!p || p_bs > p))\n"
        "            p = p_bs;\n"
        "    }\n"
        "#endif\n",
        "qjsc.c get_c_name win32 sep",
    )

    # 3. Buffer compiled JSFunctionBytecode / JSModuleDef entries when --aot is active
    #    for whole-unit C optimization & emission; otherwise emit unified QBC v2 unless
    #    --legacy-bytecode is requested.
    text = _replace_once(
        text,
        "    int flags = JS_WRITE_OBJ_BYTECODE;\n",
        "    int flags = JS_WRITE_OBJ_BYTECODE;\n"
        "    if (!legacy_bytecode)\n"
        "        flags |= (1 << 16); /* QJS_WRITE_OBJ_LAZY: unified QBC v2 */\n",
        "qjsc.c output_object_code flags",
    )
    text = _replace_once(
        text,
        "    out_buf = JS_WriteObject(ctx, &out_buf_len, obj, flags);\n",
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "    if (aot_mode) {\n"
        "        qbc_aot_record_entry(ctx, obj, c_name, load_only);\n"
        "        return;\n"
        "    }\n"
        "#endif\n"
        "    out_buf = JS_WriteObject(ctx, &out_buf_len, obj, flags);\n",
        "qjsc.c output_object_code aot",
    )

    # 4. Document --aot, --aot-stats, and --legacy-bytecode in help().
    text = _replace_once(
        text,
        '           "-b          output raw bytecode instead of C code\\n"\n',
        '           "-b          output raw bytecode instead of C code\\n"\n'
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        '           "--aot       optimize & emit unified QBC-AOT bytecode (.qbc or static C QBC)\\n"\n'
        '           "--aot-stats print loop-weighted QBC-AOT coverage & diagnostic summary to stderr\\n"\n'
        "#endif\n",
        "qjsc.c help() aot",
    )
    text = _replace_once(
        text,
        "           \"-S n        set the maximum stack size to 'n' bytes (default=%d)\\n\",\n",
        "           \"-S n        set the maximum stack size to 'n' bytes (default=%d)\\n\"\n"
        '           "--legacy-bytecode  emit QuickJS-NG v29 eager bytecode instead of lazy QBC v2\\n",\n',
        "qjsc.c help() legacy",
    )

    # 5. Parse --aot, --aot-stats, and --legacy-bytecode in main().
    text = _replace_once(
        text,
        "            if (opt == 'h' || opt == '?' || !strcmp(longopt, \"help\")) {\n"
        "                help();\n"
        "                continue;\n"
        "            }\n",
        "            if (opt == 'h' || opt == '?' || !strcmp(longopt, \"help\")) {\n"
        "                help();\n"
        "                continue;\n"
        "            }\n"
        '            if (!strcmp(longopt, "aot")) {\n'
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "                aot_mode = true;\n"
        "                continue;\n"
        "#else\n"
        '                fprintf(stderr, "qjsc: --aot support was not enabled in this build\\n");\n'
        "                exit(1);\n"
        "#endif\n"
        "            }\n"
        '            if (!strcmp(longopt, "aot-stats")) {\n'
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "                aot_stats = true;\n"
        "                continue;\n"
        "#else\n"
        '                fprintf(stderr, "qjsc: --aot-stats support was not enabled in this build\\n");\n'
        "                exit(1);\n"
        "#endif\n"
        "            }\n"
        '            if (!strcmp(longopt, "legacy-bytecode")) {\n'
        "                legacy_bytecode = true;\n"
        "                continue;\n"
        "            }\n",
        "qjsc.c longopt parsing",
    )

    # 6. Auto-select OUTPUT_RAW for --aot -o *.qbc/*.hbc, reject --aot --legacy-bytecode,
    #    and default output filename to out.qbc when emitting raw AOT bytecode.
    text = _replace_once(
        text,
        "    if (load_system_modules) {\n",
        "    if (aot_mode && legacy_bytecode) {\n"
        '        fprintf(stderr, "qjsc: --aot requires QBC v2 output and cannot be combined with --legacy-bytecode\\n");\n'
        "        exit(1);\n"
        "    }\n"
        "    if (aot_mode && output_type == OUTPUT_C && out_filename &&\n"
        '        (js__has_suffix(out_filename, ".qbc") || js__has_suffix(out_filename, ".hbc"))) {\n'
        "        output_type = OUTPUT_RAW;\n"
        "    }\n\n"
        "    if (load_system_modules) {\n",
        "qjsc.c aot output_type inference",
    )
    text = _replace_once(
        text,
        '    if (!out_filename)\n        out_filename = "out.c";\n',
        "    if (!out_filename)\n"
        '        out_filename = (aot_mode && output_type == OUTPUT_RAW) ? "out.qbc" : "out.c";\n',
        "qjsc.c default out_filename",
    )

    # 7. Emit a self-contained static zero-copy evaluator (QJS_READ_OBJ_STATIC_BUF = 1 << 17)
    #    for OUTPUT_C_MAIN when emitting unified QBC v2 (including --aot QBC-AOT); keep stock
    #    js_std_eval_binary() when --legacy-bytecode is requested.
    text = _replace_once(
        text,
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        '        fprintf(fo, "#include \\"quickjs-libc.h\\"\\n"\n'
        '                "\\n"\n'
        "                );\n",
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        '        fprintf(fo, "#include \\"quickjs-libc.h\\"\\n");\n'
        "        if (!legacy_bytecode) {\n"
        "            fprintf(fo,\n"
        '                    "#include <stdlib.h>\\n\\n"\n'
        '                    "static void qjsc_eval_binary(JSContext *ctx, const uint8_t *buf,\\n"\n'
        '                    "                             size_t buf_len, int load_only)\\n"\n'
        '                    "{\\n"\n'
        '                    "  JSValue obj, val;\\n"\n'
        '                    "  obj = JS_ReadObject(ctx, buf, buf_len, JS_READ_OBJ_BYTECODE | (1 << 17));\\n"\n'
        '                    "  if (JS_IsException(obj))\\n"\n'
        '                    "    goto exception;\\n"\n'
        '                    "  if (load_only) {\\n"\n'
        '                    "    if (JS_VALUE_GET_TAG(obj) == JS_TAG_MODULE) {\\n"\n'
        '                    "      if (js_module_set_import_meta(ctx, obj, false, false) < 0) {\\n"\n'
        '                    "        JS_FreeValue(ctx, obj);\\n"\n'
        '                    "        goto exception;\\n"\n'
        '                    "      }\\n"\n'
        '                    "    }\\n"\n'
        '                    "    JS_FreeValue(ctx, obj);\\n"\n'
        '                    "  } else {\\n"\n'
        '                    "    if (JS_VALUE_GET_TAG(obj) == JS_TAG_MODULE) {\\n"\n'
        '                    "      if (JS_ResolveModule(ctx, obj) < 0) {\\n"\n'
        '                    "        JS_FreeValue(ctx, obj);\\n"\n'
        '                    "        goto exception;\\n"\n'
        '                    "      }\\n"\n'
        '                    "      if (js_module_set_import_meta(ctx, obj, false, true) < 0) {\\n"\n'
        '                    "        JS_FreeValue(ctx, obj);\\n"\n'
        '                    "        goto exception;\\n"\n'
        '                    "      }\\n"\n'
        '                    "      val = JS_EvalFunction(ctx, obj);\\n"\n'
        '                    "      val = js_std_await(ctx, val);\\n"\n'
        '                    "    } else {\\n"\n'
        '                    "      val = JS_EvalFunction(ctx, obj);\\n"\n'
        '                    "    }\\n"\n'
        '                    "    if (JS_IsException(val)) {\\n"\n'
        '                    "    exception:\\n"\n'
        '                    "      js_std_dump_error(ctx);\\n"\n'
        '                    "      exit(1);\\n"\n'
        '                    "    }\\n"\n'
        '                    "    JS_FreeValue(ctx, val);\\n"\n'
        '                    "  }\\n"\n'
        '                    "}\\n\\n");\n'
        "        } else {\n"
        '            fprintf(fo, "\\n");\n'
        "        }\n",
        "qjsc.c OUTPUT_C_MAIN header",
    )

    # 8. Run whole-unit Pure-C QBC-AOT optimization and emit unified QBC v2/v4 payload.
    text = _replace_once(
        text,
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        "        fprintf(fo,\n"
        '                "static JSContext *JS_NewCustomContext(JSRuntime *rt)\\n"\n',
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "    if (aot_mode) {\n"
        "        qbc_aot_emit_output(ctx, fo);\n"
        "    }\n"
        "#endif\n\n"
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        "        fprintf(fo,\n"
        '                "static JSContext *JS_NewCustomContext(JSRuntime *rt)\\n"\n',
        "qjsc.c emit aot qbc output",
    )

    text = _replace_once(
        text,
        '                fprintf(fo, "  js_std_eval_binary(ctx, %s, %s_size, 1);\\n",\n'
        "                        e->name, e->name);\n",
        '                fprintf(fo, "  %s(ctx, %s, %s_size, 1);\\n",\n'
        '                        legacy_bytecode ? "js_std_eval_binary" : "qjsc_eval_binary",\n'
        "                        e->name, e->name);\n",
        "qjsc.c OUTPUT_C_MAIN load_only call",
    )

    text = _replace_once(
        text,
        '                fprintf(fo, "  js_std_eval_binary(ctx, %s, %s_size, 0);\\n",\n'
        "                        e->name, e->name);\n",
        '                fprintf(fo, "  %s(ctx, %s, %s_size, 0);\\n",\n'
        '                        legacy_bytecode ? "js_std_eval_binary" : "qjsc_eval_binary",\n'
        "                        e->name, e->name);\n",
        "qjsc.c OUTPUT_C_MAIN eval call",
    )

    text = _replace_once(
        text,
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "\n"
        "    fclose(fo);\n"
        "\n"
        "    namelist_free(&cname_list);\n"
        "    namelist_free(&cmodule_list);\n"
        "    namelist_free(&init_module_list);\n"
        "    return 0;\n",
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "    qbc_aot_free_entries(ctx);\n"
        "#endif\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "\n"
        "    fclose(fo);\n"
        "\n"
        "    namelist_free(&cname_list);\n"
        "    namelist_free(&cmodule_list);\n"
        "    namelist_free(&init_module_list);\n"
        "    namelist_free(&dynamic_module_list);\n"
        "    return 0;\n",
        "qjsc.c teardown",
    )

    content = ('#line 1 "' + original.as_posix() + '"\n' + text).encode("utf-8")
    directory = build.resolve() / "generated/cli"
    directory.mkdir(parents=True, exist_ok=True)
    target = directory / "qjsc.c"
    if not target.exists() or target.read_bytes() != content:
        target.write_bytes(content)

    receipt = dict(
        schema=1,
        upstream_source=str(original),
        upstream_source_sha256=SOURCE_SHA256,
        upstream_checkout_sha256=hashlib.sha256(raw).hexdigest(),
        original_file_modified=False,
        compiler_input=str(target),
        compiler_input_sha256=hashlib.sha256(content).hexdigest(),
        mechanism="Isolated qjsc overlay for unified QBC v2, --legacy-bytecode, .rodata zero-copy, and Pure-C QBC-AOT --aot",
        scope="qjsc target; pinned qjsc.c unchanged",
    )
    (directory / "QJSC-CLI.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--build-root", type=Path, required=True)
    args = parser.parse_args()
    compiler_input(args.source_root, args.build_root)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
