"""Generate the isolated qjs CLI inspector overlay (generated/cli/qjs.c) without editing qjs.c."""

import argparse
import hashlib
import json
from pathlib import Path

SOURCE_SHA256 = "ed4ad1b1cff7411f73c98855bddf383bf040bcf79dc950b32b17c1a8edda3a7c"


def _replace_once(text, old, new, label):
    if text.count(old) != 1:
        raise ValueError(f"upstream qjs.c changed: review {label} anchor (count={text.count(old)})")
    return text.replace(old, new, 1)


def compiler_input(root, build):
    root, build = Path(root), Path(build)
    original = root / "qjs.c"
    if not original.is_file() and (root.parent / "qjs.c").is_file():
        original = root.parent / "qjs.c"
    raw = original.read_bytes()
    data = raw.replace(b"\r\n", b"\n")
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError("upstream qjs.c changed: review the CLI inspector overlay")
    text = data.decode("utf-8")

    # 1. Include quickjs-turbo.h, debugger header (when enabled), and CLI inspector helpers.
    text = _replace_once(
        text,
        '#include "quickjs-libc.h"\n',
        '#include "quickjs-libc.h"\n'
        '#include "quickjs-turbo.h"\n'
        "#ifdef QJS_DEBUGGER\n"
        '#include "quickjs-turbo-debug.h"\n'
        "#endif\n"
        '#include "src/common/debug/qjs-cli-inspect.inc"\n',
        "qjs.c header includes",
    )

    # 2. Document --no-jit and --inspect / --inspect-brk / --inspect-wait in help().
    text = _replace_once(
        text,
        "    printf(\"    --memory-limit n       limit the memory usage to 'n' Kbytes\\n\"\n"
        "           \"    --stack-size n         limit the stack size to 'n' Kbytes\\n\"\n"
        '           "-q  --quit         just instantiate the interpreter and quit\\n");\n',
        "    printf(\"    --memory-limit n       limit the memory usage to 'n' Kbytes\\n\"\n"
        "           \"    --stack-size n         limit the stack size to 'n' Kbytes\\n\"\n"
        '           "    --no-jit               disable JIT compilation (use interpreter only)\\n"\n'
        "#ifdef QJS_DEBUGGER\n"
        '           "    --inspect[=[host:]port]      activate CDP inspector server\\n"\n'
        '           "    --inspect-brk[=[host:]port]  activate inspector and break on start\\n"\n'
        '           "    --inspect-wait[=[host:]port] activate inspector and wait until disconnect\\n"\n'
        "#endif\n"
        '           "-q  --quit         just instantiate the interpreter and quit\\n");\n',
        "qjs.c help()",
    )

    # 3. Declare CLI turbo/inspector options & session handle in main().
    text = _replace_once(
        text,
        "    int64_t memory_limit = -1;\n    int64_t stack_size = -1;\n",
        "    int64_t memory_limit = -1;\n"
        "    int64_t stack_size = -1;\n"
        "    int no_jit = 0;\n"
        "    int inspect_mode = 0;\n"
        "    int inspect_brk = 0;\n"
        "    int inspect_wait = 0;\n"
        "    const char *inspect_spec = NULL;\n"
        "#ifdef QJS_DEBUGGER\n"
        "    QJSCdpSession *cdp_session = NULL;\n"
        "#else\n"
        "    void *cdp_session = NULL;\n"
        "#endif\n",
        "qjs.c main() locals",
    )

    # 4. Parse --no-jit and --inspect / --inspect-brk / --inspect-wait (optional =addr only, never eat filename).
    text = _replace_once(
        text,
        '            if (!strcmp(longopt, "std")) {\n'
        "                load_std = 1;\n"
        "                continue;\n"
        "            }\n",
        '            if (!strcmp(longopt, "std")) {\n'
        "                load_std = 1;\n"
        "                continue;\n"
        "            }\n"
        '            if (!strcmp(longopt, "no-jit")) {\n'
        "                no_jit = 1;\n"
        "                continue;\n"
        "            }\n"
        "#ifndef QJS_DEBUGGER\n"
        '            if (!strcmp(longopt, "inspect") || !strcmp(longopt, "inspect-brk") ||\n'
        '                !strcmp(longopt, "inspect-wait")) {\n'
        "                fprintf(stderr,\n"
        "                        \"qjs: '--%s' requires a build configured with -DQJS_DEBUGGER=ON\\n\",\n"
        "                        longopt);\n"
        "                return 1;\n"
        "            }\n"
        "#else\n"
        '            if (!strcmp(longopt, "inspect")) {\n'
        "                inspect_mode = 1;\n"
        "                if (optarg)\n"
        "                    inspect_spec = optarg;\n"
        "                continue;\n"
        "            }\n"
        '            if (!strcmp(longopt, "inspect-brk")) {\n'
        "                inspect_mode = 1;\n"
        "                inspect_brk = 1;\n"
        "                if (optarg)\n"
        "                    inspect_spec = optarg;\n"
        "                continue;\n"
        "            }\n"
        '            if (!strcmp(longopt, "inspect-wait")) {\n'
        "                inspect_mode = 1;\n"
        "                inspect_wait = 1;\n"
        "                if (optarg)\n"
        "                    inspect_spec = optarg;\n"
        "                continue;\n"
        "            }\n"
        "#endif\n",
        "qjs.c option parsing",
    )

    # 4b. Apply --no-jit before JS_NewRuntime() so no JIT runtime or W^X pages are allocated.
    text = _replace_once(
        text,
        "start:\n\n    if (trace_memory) {\n",
        "start:\n\n"
        "    if (no_jit) {\n"
        "        QJSTurboOptions turbo_opts;\n"
        "        QJS_TurboOptionsInit(&turbo_opts);\n"
        "        turbo_opts.flags = QJS_TURBO_OPT_JIT_OFF;\n"
        "        (void)QJS_SetTurboDefaults(&turbo_opts);\n"
        "    }\n\n"
        "    if (trace_memory) {\n",
        "qjs.c --no-jit startup",
    )

    # 5. Start CDP inspector after --std stub and before user includes/scripts/REPL.
    text = _replace_once(
        text,
        "        for(i = 0; i < include_count; i++) {\n",
        "        if (!standalone && !compile_file) {\n"
        '            const char *cli_title = (optind < argc) ? argv[optind] : (expr ? "<cmdline>" : "qjs");\n'
        '            const char *cli_url = (optind < argc) ? argv[optind] : "";\n'
        "            if (qjs_cli_inspect_start(rt, ctx, inspect_mode, inspect_brk, inspect_wait,\n"
        "                                      inspect_spec, cli_title, cli_url, &cdp_session) < 0)\n"
        "                goto fail;\n"
        "        }\n\n"
        "        for(i = 0; i < include_count; i++) {\n",
        "qjs.c inspector startup",
    )

    # 6. Stop CDP inspector cleanly before js_std_free_handlers on BOTH normal & fail paths.
    text = _replace_once(
        text,
        "    js_std_free_handlers(rt);\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "\n"
        "    if (empty_run && dump_memory) {",
        "    qjs_cli_inspect_stop(rt, &cdp_session);\n"
        "    js_std_free_handlers(rt);\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "\n"
        "    if (empty_run && dump_memory) {",
        "qjs.c normal shutdown",
    )
    text = _replace_once(
        text,
        " fail:\n"
        "    js_std_free_handlers(rt);\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "    return 1;",
        " fail:\n"
        "    qjs_cli_inspect_stop(rt, &cdp_session);\n"
        "    js_std_free_handlers(rt);\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "    return 1;",
        "qjs.c fail shutdown",
    )

    content = ('#line 1 "' + original.as_posix() + '"\n' + text).encode("utf-8")
    # Keep isolated from generated/backports/ so private value64 quickjs.h never leaks to CLI.
    directory = build.resolve() / "generated/cli"
    directory.mkdir(parents=True, exist_ok=True)
    target = directory / "qjs.c"
    if not target.exists() or target.read_bytes() != content:
        target.write_bytes(content)

    inc = root / "src/common/debug/qjs-cli-inspect.inc"
    receipt = dict(
        schema=1,
        upstream_source=str(original),
        upstream_source_sha256=SOURCE_SHA256,
        upstream_checkout_sha256=hashlib.sha256(raw).hexdigest(),
        original_file_modified=False,
        shared_source=str(inc),
        shared_source_sha256=hashlib.sha256(inc.read_bytes()).hexdigest(),
        compiler_input=str(target),
        compiler_input_sha256=hashlib.sha256(content).hexdigest(),
        mechanism="Isolated CLI overlay for --no-jit and --inspect / --inspect-brk / --inspect-wait",
        scope=(
            "qjs_exe target (--no-jit process JIT default, QJS_DEBUGGER=ON debugger "
            "integration, and QJS_DEBUGGER=OFF diagnostic guard); pinned qjs.c unchanged"
        ),
    )
    (directory / "QJS-CLI.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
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
