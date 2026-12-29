"""Generate the isolated qjsc CLI overlay (generated/cli/qjsc.c) without editing qjsc.c.

Enables unified QBC v2 lazy bytecode output by default (with --legacy-bytecode
fallback to stock QuickJS-NG v29 eager bytecode) and zero-copy .rodata loading
(QJS_READ_OBJ_STATIC_BUF = 1 << 17) in generated OUTPUT_C_MAIN executables.
"""

import argparse
import hashlib
import json
from pathlib import Path

SOURCE_SHA256 = "0d8ce14fce606a87bbdf9521badd2147c12a1ad5961510fec9e69a3292e59a47"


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

    # 1. Add legacy_bytecode toggle (default false -> emit unified QBC v2).
    text = _replace_once(
        text,
        "static int strip;\n",
        "static int strip;\nstatic bool legacy_bytecode = false;\n",
        "qjsc.c globals",
    )

    # 2. Emit unified QBC v2 (QJS_WRITE_OBJ_LAZY = 1 << 16) unless --legacy-bytecode is passed.
    #    When built with QJS_ENABLE_TURBO_CORE_OVERLAY=OFF, JS_WriteObject ignores bit 16
    #    and produces standard QuickJS-NG v29 bytecode cleanly.
    text = _replace_once(
        text,
        "    int flags = JS_WRITE_OBJ_BYTECODE;\n",
        "    int flags = JS_WRITE_OBJ_BYTECODE;\n"
        "    if (!legacy_bytecode)\n"
        "        flags |= (1 << 16); /* QJS_WRITE_OBJ_LAZY: unified QBC v2 */\n",
        "qjsc.c output_object_code flags",
    )

    # 3. Document --legacy-bytecode in help().
    text = _replace_once(
        text,
        "           \"-S n        set the maximum stack size to 'n' bytes (default=%d)\\n\",\n",
        "           \"-S n        set the maximum stack size to 'n' bytes (default=%d)\\n\"\n"
        '           "--legacy-bytecode  emit QuickJS-NG v29 eager bytecode instead of lazy QBC v2\\n",\n',
        "qjsc.c help()",
    )

    # 4. Parse --legacy-bytecode in main().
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
        '            if (!strcmp(longopt, "legacy-bytecode")) {\n'
        "                legacy_bytecode = true;\n"
        "                continue;\n"
        "            }\n",
        "qjsc.c longopt parsing",
    )

    # 5. Emit a self-contained static zero-copy evaluator (QJS_READ_OBJ_STATIC_BUF = 1 << 17)
    #    for OUTPUT_C_MAIN when emitting unified QBC v2; keep stock js_std_eval_binary() when
    #    --legacy-bytecode is requested so generated C stays 100% stock QuickJS-NG compatible.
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
        mechanism="Isolated qjsc overlay for default unified QBC v2, --legacy-bytecode, and .rodata zero-copy",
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
