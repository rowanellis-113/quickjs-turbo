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

    # 1. Include debugger header (when enabled), zero-copy mmap QBC loader, and CLI inspector helpers.
    text = _replace_once(
        text,
        '#include "quickjs-libc.h"\n',
        '#include "quickjs-libc.h"\n'
        "#if !defined(_WIN32) && !defined(EMSCRIPTEN) && !defined(__wasi__)\n"
        "#include <sys/mman.h>\n"
        "#include <sys/stat.h>\n"
        "#include <unistd.h>\n"
        "#endif\n"
        "#ifdef QJS_DEBUGGER\n"
        '#include "quickjs-turbo-debug.h"\n'
        "#endif\n"
        '#include "src/common/debug/qjs-cli-inspect.inc"\n'
        "JS_EXTERN JSValue QJS_ReadLazyBytecode(JSContext *ctx, const uint8_t *buf, size_t buf_len,\n"
        "                                       void (*release_fn)(void *, const uint8_t *, size_t),\n"
        "                                       void *opaque, int flags);\n"
        "static void qjs_cli_free_qbc_buf(void *opaque, const uint8_t *b, size_t len)\n"
        "{\n"
        "    (void)len;\n"
        "    js_free_rt((JSRuntime *)opaque, (void *)b);\n"
        "}\n"
        "#if !defined(_WIN32) && !defined(EMSCRIPTEN) && !defined(__wasi__)\n"
        "static void qjs_cli_munmap_qbc_buf(void *opaque, const uint8_t *b, size_t len)\n"
        "{\n"
        "    (void)opaque;\n"
        "    if (b && len > 0)\n"
        "        munmap((void *)b, len);\n"
        "}\n"
        "static int qjs_cli_try_mmap_qbc(const char *filename, const uint8_t **out_buf, size_t *out_len)\n"
        "{\n"
        "    int fd;\n"
        "    struct stat st;\n"
        "    uint8_t hdr[4];\n"
        "    void *m;\n"
        "    int is_qbc_ext;\n"
        "    if (!filename)\n"
        "        return 0;\n"
        '    is_qbc_ext = js__has_suffix(filename, ".qbc") || js__has_suffix(filename, ".hbc");\n'
        "    fd = open(filename, O_RDONLY);\n"
        "    if (fd < 0)\n"
        "        return 0;\n"
        "    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 32) {\n"
        "        close(fd);\n"
        "        return 0;\n"
        "    }\n"
        "    if (!is_qbc_ext) {\n"
        "        if (read(fd, hdr, 4) != 4 ||\n"
        "            hdr[0] != 'Q' || hdr[1] != 'B' || hdr[2] != 'C' || hdr[3] != '\\0') {\n"
        "            close(fd);\n"
        "            return 0;\n"
        "        }\n"
        "    }\n"
        "    m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);\n"
        "    close(fd);\n"
        "    if (m == MAP_FAILED)\n"
        "        return 0;\n"
        "    *out_buf = (const uint8_t *)m;\n"
        "    *out_len = (size_t)st.st_size;\n"
        "    return 1;\n"
        "}\n"
        "#endif\n"
        "static int qjs_cli_qbc_read_flags(void)\n"
        "{\n"
        '    const char *dlm = getenv("QJS_DISABLE_LAZY_METHODS");\n'
        "    if (dlm && dlm[0] != '\\0' && dlm[0] != '0')\n"
        "        return 0;\n"
        "    return (1 << 16); /* QJS_READ_OBJ_LAZY_METHODS */\n"
        "}\n"
        "static int qjs_cli_exec_qbc_obj(JSContext *ctx, JSValue qobj)\n"
        "{\n"
        "    JSValue qval;\n"
        "    int ret;\n"
        "    if (JS_IsException(qobj)) {\n"
        "        js_std_dump_error(ctx);\n"
        "        return -1;\n"
        "    }\n"
        "    if (JS_VALUE_GET_TAG(qobj) == JS_TAG_MODULE) {\n"
        "        if (JS_ResolveModule(ctx, qobj) < 0) {\n"
        "            JS_FreeValue(ctx, qobj);\n"
        "            js_std_dump_error(ctx);\n"
        "            return -1;\n"
        "        }\n"
        "        if (js_module_set_import_meta(ctx, qobj, false, true) < 0) {\n"
        "            JS_FreeValue(ctx, qobj);\n"
        "            js_std_dump_error(ctx);\n"
        "            return -1;\n"
        "        }\n"
        "        qval = JS_EvalFunction(ctx, qobj);\n"
        "        qval = js_std_await(ctx, qval);\n"
        "    } else {\n"
        "        qval = JS_EvalFunction(ctx, qobj);\n"
        "    }\n"
        "    if (JS_IsException(qval)) {\n"
        "        js_std_dump_error(ctx);\n"
        "        ret = -1;\n"
        "    } else {\n"
        "        ret = 0;\n"
        "    }\n"
        "    JS_FreeValue(ctx, qval);\n"
        "    return ret;\n"
        "}\n",
        "qjs.c header includes",
    )

    # 1b. Zero-copy mmap .qbc when available on POSIX, with fallback to heap buffer QBC execution.
    text = _replace_once(
        text,
        "    buf = js_load_file(ctx, &buf_len, filename);\n",
        "#if !defined(_WIN32) && !defined(EMSCRIPTEN) && !defined(__wasi__)\n"
        "    {\n"
        "        const uint8_t *mm_buf = NULL;\n"
        "        size_t mm_len = 0;\n"
        "        if (qjs_cli_try_mmap_qbc(filename, &mm_buf, &mm_len)) {\n"
        "            JSValue qobj = QJS_ReadLazyBytecode(\n"
        "                ctx, mm_buf, mm_len, qjs_cli_munmap_qbc_buf, NULL, qjs_cli_qbc_read_flags());\n"
        "            return qjs_cli_exec_qbc_obj(ctx, qobj);\n"
        "        }\n"
        "    }\n"
        "#endif\n"
        "    buf = js_load_file(ctx, &buf_len, filename);\n",
        "qjs.c eval_file mmap QBC fastpath",
    )

    text = _replace_once(
        text,
        "    if (module < 0) {\n"
        '        module = (js__has_suffix(filename, ".mjs") ||\n'
        "                  JS_DetectModule((const char *)buf, buf_len));\n"
        "    }\n",
        "    if ((buf_len >= 4 && buf[0] == 'Q' && buf[1] == 'B' && buf[2] == 'C' && buf[3] == '\\0') ||\n"
        '        js__has_suffix(filename, ".qbc") || js__has_suffix(filename, ".hbc")) {\n'
        "        JSValue qobj = QJS_ReadLazyBytecode(\n"
        "            ctx, buf, buf_len, qjs_cli_free_qbc_buf, JS_GetRuntime(ctx), qjs_cli_qbc_read_flags());\n"
        "        return qjs_cli_exec_qbc_obj(ctx, qobj);\n"
        "    }\n"
        "    if (module < 0) {\n"
        '        module = (js__has_suffix(filename, ".mjs") ||\n'
        "                  JS_DetectModule((const char *)buf, buf_len));\n"
        "    }\n",
        "qjs.c eval_file QBC direct execution",
    )

    # 2. Document --inspect / --inspect-brk / --inspect-wait in help() when QJS_DEBUGGER=ON.
    text = _replace_once(
        text,
        "    printf(\"    --memory-limit n       limit the memory usage to 'n' Kbytes\\n\"\n"
        "           \"    --stack-size n         limit the stack size to 'n' Kbytes\\n\"\n"
        '           "-q  --quit         just instantiate the interpreter and quit\\n");\n',
        "    printf(\"    --memory-limit n       limit the memory usage to 'n' Kbytes\\n\"\n"
        "           \"    --stack-size n         limit the stack size to 'n' Kbytes\\n\"\n"
        "#ifdef QJS_DEBUGGER\n"
        '           "    --inspect[=[host:]port]      activate CDP inspector server\\n"\n'
        '           "    --inspect-brk[=[host:]port]  activate inspector and break on start\\n"\n'
        '           "    --inspect-wait[=[host:]port] activate inspector and wait until disconnect\\n"\n'
        "#endif\n"
        '           "-q  --quit         just instantiate the interpreter and quit\\n");\n',
        "qjs.c help()",
    )

    # 3. Declare inspector options & session handle in main().
    text = _replace_once(
        text,
        "    int64_t memory_limit = -1;\n    int64_t stack_size = -1;\n",
        "    int64_t memory_limit = -1;\n"
        "    int64_t stack_size = -1;\n"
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

    # 4. Parse --inspect / --inspect-brk / --inspect-wait (optional =addr only, never eat filename).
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
        mechanism="Isolated CLI overlay for --inspect / --inspect-brk / --inspect-wait",
        scope=(
            "qjs_exe target (QJS_DEBUGGER=ON debugger integration and "
            "QJS_DEBUGGER=OFF diagnostic guard); pinned qjs.c unchanged"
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
