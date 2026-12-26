#!/usr/bin/env python3
"""Build matched WASI (wasm32-wasip1) peer binaries for reproducible WASM benchmarking.

Builds all requested engines with the identical WASI SDK toolchain, ``-O3 -DNDEBUG``,
and 2 MiB WASI linear stack (``-Wl,-z,stack-size=2097152``, matching upstream CMakeLists.txt).
Wasm32 enables adaptive WJIT by default on both TVM and PORTABLE builds:
  - ``qjs-wasm-turbo-tjit.wasm`` (QuickJS-Turbo ``WASM32_TURBO`` TVM + WJIT)
  - ``qjs-wasm-portable.wasm``   (QuickJS-Turbo ``PORTABLE`` + WJIT)
  - ``qjs-wasm-ng.wasm``         (QuickJS-NG latest from ``--ng-src`` or repo root fallback)
  - ``qjs-wasm-bellard.wasm``    (Bellard QuickJS latest from ``--bellard-src`` with minimal WASI host)
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
VM_ROOT = HERE.parents[1]
REPO_ROOT = VM_ROOT.parent

WASI_BELLARD_SETJMP_H = """\
#ifndef WASI_SHIM_SETJMP_H
#define WASI_SHIM_SETJMP_H
typedef int jmp_buf[1];
#define setjmp(e) 0
#define longjmp(e, v) __builtin_trap()
#endif
"""

WASI_BELLARD_PRE_H = """\
#include <stddef.h>
static inline size_t qjs_wasi_malloc_usable_size(const void *p) { (void)p; return 0; }
#define malloc_usable_size(p) qjs_wasi_malloc_usable_size(p)
"""

WASI_BELLARD_MAIN_C = """\
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "quickjs.h"

static JSValue js_print(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    for (int i = 0; i < argc; i++) {
        if (i != 0) putchar(' ');
        const char *str = JS_ToCString(ctx, argv[i]);
        if (!str) return JS_EXCEPTION;
        fputs(str, stdout);
        JS_FreeCString(ctx, str);
    }
    putchar('\\n');
    return JS_UNDEFINED;
}

static void dump_exception(JSContext *ctx)
{
    JSValue exc = JS_GetException(ctx);
    const char *str = JS_ToCString(ctx, exc);
    if (str) {
        fprintf(stderr, "%s\\n", str);
        JS_FreeCString(ctx, str);
    }
    if (JS_IsError(ctx, exc)) {
        JSValue stack = JS_GetPropertyStr(ctx, exc, "stack");
        if (!JS_IsUndefined(stack)) {
            const char *st = JS_ToCString(ctx, stack);
            if (st) {
                fprintf(stderr, "%s\\n", st);
                JS_FreeCString(ctx, st);
            }
        }
        JS_FreeValue(ctx, stack);
    }
    JS_FreeValue(ctx, exc);
}

static char *read_file_all(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = '\\0';
    *out_len = n;
    return buf;
}

static JSValue js_std_load_script(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "std.loadScript requires a path");
    const char *filename = JS_ToCString(ctx, argv[0]);
    if (!filename) return JS_EXCEPTION;
    size_t len = 0;
    char *buf = read_file_all(filename, &len);
    if (!buf) {
        JSValue err = JS_ThrowReferenceError(ctx, "could not load '%s'", filename);
        JS_FreeCString(ctx, filename);
        return err;
    }
    JSValue ret = JS_Eval(ctx, buf, len, filename, JS_EVAL_TYPE_GLOBAL);
    free(buf);
    JS_FreeCString(ctx, filename);
    return ret;
}

static JSValue js_std_load_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "std.loadFile requires a path");
    const char *filename = JS_ToCString(ctx, argv[0]);
    if (!filename) return JS_EXCEPTION;
    size_t len = 0;
    char *buf = read_file_all(filename, &len);
    JS_FreeCString(ctx, filename);
    if (!buf) return JS_NULL;
    JSValue ret = JS_NewStringLen(ctx, buf, len);
    free(buf);
    return ret;
}

static JSValue js_std_out_flush(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    fflush(stdout);
    return JS_UNDEFINED;
}

static JSValue js_std_exit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    int32_t status = 0;
    if (argc > 0 && JS_ToInt32(ctx, &status, argv[0])) return JS_EXCEPTION;
    exit(status);
    return JS_UNDEFINED;
}

static JSValue js_os_now(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return JS_NewInt64(ctx, 0);
    return JS_NewInt64(ctx, (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000));
}

int main(int argc, char **argv)
{
    int eval_flags = JS_EVAL_TYPE_GLOBAL;
    const char *expr = NULL;
    const char *file = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-m") == 0) {
            eval_flags = JS_EVAL_TYPE_MODULE;
        } else if (strcmp(argv[i], "--std") == 0) {
            /* std and os globals are installed below */
        } else if (strcmp(argv[i], "-e") == 0 && i + 1 < argc) {
            expr = argv[++i];
        } else {
            file = argv[i];
        }
    }
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return 2;
    JS_SetMaxStackSize(rt, 768 * 1024);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 2;

    JSValue global = JS_GetGlobalObject(ctx);
    JSValue print_fn = JS_NewCFunction(ctx, js_print, "print", 1);
    JS_SetPropertyStr(ctx, global, "print", JS_DupValue(ctx, print_fn));
    JSValue console = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, console, "log", print_fn);
    JS_SetPropertyStr(ctx, global, "console", console);

    JSValue std_obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, std_obj, "loadScript", JS_NewCFunction(ctx, js_std_load_script, "loadScript", 1));
    JS_SetPropertyStr(ctx, std_obj, "loadFile", JS_NewCFunction(ctx, js_std_load_file, "loadFile", 1));
    JS_SetPropertyStr(ctx, std_obj, "exit", JS_NewCFunction(ctx, js_std_exit, "exit", 1));
    JSValue std_out = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, std_out, "flush", JS_NewCFunction(ctx, js_std_out_flush, "flush", 0));
    JS_SetPropertyStr(ctx, std_obj, "out", std_out);
    JS_SetPropertyStr(ctx, global, "std", std_obj);

    JSValue os_obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, os_obj, "now", JS_NewCFunction(ctx, js_os_now, "now", 0));
    JS_SetPropertyStr(ctx, global, "os", os_obj);
    JS_FreeValue(ctx, global);

    int rc = 0;
    JSValue val;
    if (expr) {
        val = JS_Eval(ctx, expr, strlen(expr), "<eval>", eval_flags);
    } else if (file) {
        size_t len = 0;
        char *buf = read_file_all(file, &len);
        if (!buf) {
            fprintf(stderr, "cannot read %s\\n", file);
            return 1;
        }
        val = JS_Eval(ctx, buf, len, file, eval_flags);
        free(buf);
    } else {
        return 1;
    }

    if (JS_IsException(val)) {
        dump_exception(ctx);
        rc = 1;
    } else {
        JS_FreeValue(ctx, val);
        JSContext *jctx = NULL;
        int err;
        while ((err = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        if (err < 0) {
            dump_exception(jctx);
            rc = 1;
        }
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return rc;
}
"""


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _run(cmd: list[str]) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True)


def build_cmake_wasi(
    src_dir: Path,
    build_dir: Path,
    wasi_sdk: Path,
    extra_defs: list[str],
    jobs: int,
    out_wasm: Path,
    binary_rel: str,
) -> Path:
    toolchain = wasi_sdk / "share/cmake/wasi-sdk-p1.cmake"
    if not toolchain.is_file():
        raise FileNotFoundError(f"WASI SDK toolchain file not found: {toolchain}")
    cfg = [
        "cmake",
        "-S",
        str(src_dir),
        "-B",
        str(build_dir),
        "-G",
        "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        f"-DWASI_SDK_PREFIX={wasi_sdk}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DQJS_BUILD_CLI=ON",
        *extra_defs,
    ]
    _run(cfg)
    _run(["cmake", "--build", str(build_dir), "--parallel", str(jobs), "--target", "qjs_exe"])
    built = build_dir / binary_rel
    if not built.is_file():
        raise FileNotFoundError(f"Expected built WASI binary not found: {built}")
    out_wasm.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(built, out_wasm)
    return out_wasm


def build_bellard_wasi(bellard_src: Path, build_dir: Path, wasi_sdk: Path, out_wasm: Path) -> Path:
    clang = wasi_sdk / "bin/clang"
    if not clang.is_file():
        raise FileNotFoundError(f"WASI clang not found: {clang}")
    version_file = bellard_src / "VERSION"
    version = (
        version_file.read_text(encoding="utf-8").strip() if version_file.is_file() else "bellard"
    )
    shim_dir = build_dir / "shim"
    shim_dir.mkdir(parents=True, exist_ok=True)
    with (shim_dir / "setjmp.h").open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(WASI_BELLARD_SETJMP_H)
    pre_h = shim_dir / "wasi_bellard_pre.h"
    with pre_h.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(WASI_BELLARD_PRE_H)
    main_c = build_dir / "wasi_bellard_main.c"
    with main_c.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(WASI_BELLARD_MAIN_C)
    out_wasm.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        str(clang),
        "-O3",
        "-DNDEBUG",
        "-D_GNU_SOURCE",
        f'-DCONFIG_VERSION="{version}"',
        f"-I{shim_dir}",
        f"-I{bellard_src}",
        "-include",
        str(pre_h),
        str(bellard_src / "quickjs.c"),
        str(bellard_src / "dtoa.c"),
        str(bellard_src / "libregexp.c"),
        str(bellard_src / "libunicode.c"),
        str(bellard_src / "cutils.c"),
        str(main_c),
        "-Wl,-z,stack-size=2097152",
        "-lm",
        "-o",
        str(out_wasm),
    ]
    _run(cmd)
    return out_wasm


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--wasi-sdk", type=Path, required=True, help="Path to wasi-sdk root directory")
    ap.add_argument(
        "--build-root",
        type=Path,
        default=REPO_ROOT / "build/wasi-peers",
        help="Scratch CMake/compile build root",
    )
    ap.add_argument(
        "--out-dir",
        type=Path,
        default=REPO_ROOT / "build/wasi-peers/bin",
        help="Output directory for matched .wasm binaries & manifest",
    )
    ap.add_argument(
        "--ng-src",
        type=Path,
        default=REPO_ROOT,
        help="Path to unmodified QuickJS-NG source tree (default: pinned upstream repo root)",
    )
    ap.add_argument(
        "--bellard-src",
        type=Path,
        default=None,
        help="Optional path to Bellard QuickJS source tree",
    )
    ap.add_argument(
        "--only",
        default="turbo-tjit,portable,ng,bellard",
        help="Comma subset of peers to build: turbo-tjit,portable,ng,bellard (alias: turbo=turbo-tjit)",
    )
    ap.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 4))
    args = ap.parse_args(argv)

    wasi_sdk = args.wasi_sdk.resolve()
    build_root = args.build_root.resolve()
    out_dir = args.out_dir.resolve()
    alias_map = {"turbo": "turbo-tjit", "tjit": "turbo-tjit"}
    selected = {alias_map.get(s.strip(), s.strip()) for s in args.only.split(",") if s.strip()}

    built: dict[str, dict[str, object]] = {}

    if "turbo-tjit" in selected:
        p = build_cmake_wasi(
            REPO_ROOT,
            build_root / "turbo-tjit",
            wasi_sdk,
            ["-DQJS_FRAME_BACKEND=WASM32_TURBO", "-DQJS_FRAME_BUILD_TESTS=OFF"],
            args.jobs,
            out_dir / "qjs-wasm-turbo-tjit.wasm",
            "vm/qjs",
        )
        built["turbo-tjit"] = {"path": str(p), "bytes": p.stat().st_size, "sha256": _sha256(p)}

    if "portable" in selected:
        p = build_cmake_wasi(
            REPO_ROOT,
            build_root / "portable",
            wasi_sdk,
            ["-DQJS_FRAME_BACKEND=PORTABLE", "-DQJS_FRAME_BUILD_TESTS=OFF"],
            args.jobs,
            out_dir / "qjs-wasm-portable.wasm",
            "vm/qjs",
        )
        built["portable"] = {"path": str(p), "bytes": p.stat().st_size, "sha256": _sha256(p)}

    if "ng" in selected:
        ng_src = args.ng_src.resolve()
        extra_ng = [
            "-DCMAKE_EXE_LINKER_FLAGS=-Wl,-z,stack-size=2097152",
            "-DQJS_BUILD_EXAMPLES=OFF",
        ]
        # When building directly from our repo root, disable vm/ subdir so stock QuickJS-NG is built.
        binary_rel = "qjs"
        if (ng_src / "vm/CMakeLists.txt").is_file() and (ng_src / "quickjs.c").is_file():
            extra_ng.append("-DQJS_ENABLE_TURBO=OFF")
        p = build_cmake_wasi(
            ng_src,
            build_root / "ng",
            wasi_sdk,
            extra_ng,
            args.jobs,
            out_dir / "qjs-wasm-ng.wasm",
            binary_rel,
        )
        built["ng"] = {"path": str(p), "bytes": p.stat().st_size, "sha256": _sha256(p)}

    if "bellard" in selected and args.bellard_src is not None:
        p = build_bellard_wasi(
            args.bellard_src.resolve(),
            build_root / "bellard",
            wasi_sdk,
            out_dir / "qjs-wasm-bellard.wasm",
        )
        built["bellard"] = {"path": str(p), "bytes": p.stat().st_size, "sha256": _sha256(p)}

    manifest_path = out_dir / "wasi-peers.json"
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    manifest = {"schema": 1, "wasi_sdk": str(wasi_sdk), "engines": built}
    with manifest_path.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(json.dumps(manifest, indent=2) + "\n")
    print(f"WASI_PEERS_READY {manifest_path} count={len(built)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
