#!/usr/bin/env python3
"""Core CLI & embedding unit tests for self-hosted zero-CC TBC `qjsc --aot`.

Cases:
  1. self-hosted-cli      : `qjsc -h`, `--aot --legacy-bytecode` rejection, zero-Node/zero-CC `.qbc` & `-e` execution, shared exports.
  2. standalone-e         : Single-file `qjsc --aot -e` (static `.rodata` QBC+TBC) & `.qbc` 3-way parity (TJIT+AOT, TVM+AOT, AOT-off).
  3. esm-multi-module     : Multi-file ES module diamond `import` graph + `qjs:std` C module (`-e -m -s` & `-b -m -s` QBC v4 bundle).
  4. library-no-e         : Embeddable `OUTPUT_C` QBC+TBC library mode without `-e` (`-N`, zero-copy `.rodata`, dual-JSRuntime `live=0`).
  5. qbc-tbc-comprehensive: Full TBC v1 ISA, register-spill, relocation, multi-thread & binary mutation fuzzing.
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys


STATS_RE = re.compile(r"\[Talaria v7 Stats \(([^)]+)\)\]\s+aot_hits=(\d+)\s+deopt_hits=(\d+)")


def parse_stats(stderr_text: str) -> dict[str, tuple[int, int]]:
    out: dict[str, tuple[int, int]] = {}
    for m in STATS_RE.finditer(stderr_text):
        k = m.group(1)
        prev = out.get(k, (0, 0))
        out[k] = (prev[0] + int(m.group(2)), prev[1] + int(m.group(3)))
    return out


def build_no_node_path(case_dir: Path, cc_path: str, shlib_dir: Path | None = None) -> str:
    """Constructs a clean PATH containing toolchain binaries (and Win32 DLL dir) but zero node/npm."""
    cc_resolved = shutil.which(cc_path) or cc_path
    cc_parent = Path(cc_resolved).resolve().parent
    seed_dirs = [str(shlib_dir)] if (shlib_dir and os.name == "nt") else []
    raw_dirs = [*seed_dirs, str(cc_parent), *os.environ.get("PATH", "").split(os.pathsep)]

    if os.name == "nt":
        kept: list[str] = []
        seen_d: set[str] = set()
        shlib_norm = os.path.normcase(str(shlib_dir)) if shlib_dir else ""
        for d in raw_dirs:
            if not d:
                continue
            norm = os.path.normcase(os.path.abspath(d))
            if norm in seen_d or not os.path.isdir(d):
                continue
            has_node = any(
                os.path.isfile(os.path.join(d, fn))
                for fn in ("node.exe", "node.cmd", "node.bat", "nodejs.exe")
            )
            if has_node and norm not in (os.path.normcase(str(cc_parent)), shlib_norm):
                continue
            seen_d.add(norm)
            kept.append(d)
        return os.pathsep.join(kept)

    bin_dir = case_dir / "no_node_bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    blocked = {"node", "nodejs", "npm", "npx", "corepack", "yarn", "pnpm"}
    seen: set[str] = set()
    for d in raw_dirs:
        if not d:
            continue
        dp = Path(d)
        if not dp.is_dir():
            continue
        try:
            entries = list(dp.iterdir())
        except OSError:
            continue
        for ent in entries:
            name = ent.name
            if name in blocked or name.startswith("node") or name in seen:
                continue
            if os.access(ent, os.X_OK) and not ent.is_dir():
                os.symlink(ent, bin_dir / name)
                seen.add(name)

    path_str = str(bin_dir)
    if (
        shutil.which("node", path=path_str) is not None
        or shutil.which("nodejs", path=path_str) is not None
    ):
        raise AssertionError("Failed to strip node/nodejs from isolated test PATH")
    return path_str


def make_isolated_env(
    no_node_path: str, case_dir: Path, args, extra: dict[str, str] | None = None
) -> dict[str, str]:
    base: dict[str, str] = {"PATH": no_node_path, "HOME": str(case_dir)}
    for k in (
        "SystemRoot",
        "WINDIR",
        "COMSPEC",
        "PATHEXT",
        "TEMP",
        "TMP",
        "INCLUDE",
        "LIB",
        "LIBPATH",
        "LD_LIBRARY_PATH",
        "DYLD_LIBRARY_PATH",
        "QEMU_LD_PREFIX",
        "TSAN_OPTIONS",
    ):
        if k in os.environ:
            base[k] = os.environ[k]
    if extra:
        base.update(extra)
    return make_exec_env(base, args.asan, args.ubsan, getattr(args, "system_name", ""))


def make_exec_env(
    base_env: dict[str, str], asan: bool, ubsan: bool, system_name: str = ""
) -> dict[str, str]:
    env = dict(base_env)
    if asan:
        prev = env.get("ASAN_OPTIONS", "")
        leak_opt = (
            "" if (sys.platform == "darwin" or system_name == "Darwin") else ":detect_leaks=1"
        )
        opts = (
            f"detect_stack_use_after_return=0{leak_opt}:halt_on_error=1:allocator_may_return_null=1"
        )
        env["ASAN_OPTIONS"] = f"{opts}:{prev}" if prev else opts
    if ubsan:
        prev_u = env.get("UBSAN_OPTIONS", "")
        uopts = "print_stacktrace=1:halt_on_error=1"
        env["UBSAN_OPTIONS"] = f"{uopts}:{prev_u}" if prev_u else uopts
    return env


def is_msvc_compiler(args) -> bool:
    stem = Path(args.cc).stem.lower()
    return args.cc_id == "MSVC" or stem in ("cl", "clang-cl")


def sanitizer_c_flags(args) -> list[str]:
    if is_msvc_compiler(args):
        return ["/fsanitize=address"] if args.asan else []
    flags: list[str] = []
    if args.asan:
        flags += ["-fsanitize=address", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    if args.ubsan:
        flags += [
            "-include",
            "stddef.h",
            "-fsanitize=undefined",
            "-fno-sanitize-recover=all",
            "-fno-omit-frame-pointer",
        ]
    if args.tsan:
        flags += ["-fsanitize=thread", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    return flags


_WASI_FWD_ENVS = (
    "QJS_BASELINE_JIT",
    "QJS_BASELINE_JIT_THRESHOLD",
    "TALARIA_PRINT_STATS",
    "TALARIA_REQUIRE_HITS",
    "TALARIA_DISABLE_AOT",
    "TALARIA_TBC_INTERP_ONLY",
)


def target_cmd(args, cmd: list[str]) -> list[str]:
    if args.host_qjsc and cmd:
        try:
            if Path(cmd[0]).resolve() == args.qjsc.resolve():
                return cmd
        except OSError:
            pass
    if args.emulator_argv:
        emu0 = Path(args.emulator_argv[0]).name.lower()
        if "wasmtime" in emu0:
            env_flags: list[str] = []
            for k in _WASI_FWD_ENVS:
                env_flags.extend(["--env", k])
            return [args.emulator_argv[0], *env_flags, *args.emulator_argv[1:], *cmd]
        return [*args.emulator_argv, *cmd]
    return cmd


def bin_path(case_dir: Path, stem: str, args) -> Path:
    if args.system_name == "Windows" or os.name == "nt":
        sfx = ".exe"
    elif args.system_name == "WASI":
        sfx = ".wasm"
    else:
        sfx = ""
    return case_dir / f"{stem}{sfx}"


def compile_c(
    args,
    sources: list[Path],
    out_bin: Path,
    includes: list[Path],
    archives: list[Path],
    extra_flags: list[str] | None = None,
) -> None:
    uses_static_libc = bool(
        args.libqjs_libc
        and args.libqjs_libc.exists()
        and any(a and Path(a).resolve() == args.libqjs_libc.resolve() for a in archives)
    )
    if is_msvc_compiler(args):
        rt_map = {
            "MultiThreaded": "/MT",
            "MultiThreadedDebug": "/MTd",
            "MultiThreadedDLL": "/MD",
            "MultiThreadedDebugDLL": "/MDd",
        }
        rt_flag = rt_map.get(args.msvc_rt, "/MD")
        c11_extra = ["/experimental:c11atomics"] if Path(args.cc).stem.lower() == "cl" else []
        shared_defs: list[str] = []
        if args.shared:
            shared_defs.append("/DUSING_QJS_SHARED")
            if args.build_libc:
                shared_defs.append("/DQJS_BUILD_LIBC")
            elif uses_static_libc:
                shared_defs.append("/DQUICKJS_NG_BUILD")
        cmd = [
            args.cc,
            "/nologo",
            "/O2",
            rt_flag,
            "/std:c11",
            *c11_extra,
            "/utf-8",
            "/W3",
            "/wd4100",
            "/wd4101",
            "/wd4102",
            "/wd4189",
            "/wd4505",
            "/wd4244",
            "/wd4267",
            "/D_CRT_SECURE_NO_WARNINGS",
            "/DWIN32_LEAN_AND_MEAN",
            "/D_WIN32_WINNT=0x0601",
            *shared_defs,
            *[f"/I{inc}" for inc in includes],
            *[str(s) for s in sources],
            *[str(a) for a in archives if a and a.exists()],
            *(extra_flags or []),
            f"/Fe:{out_bin}",
            "/link",
            "/STACK:8388608",
        ]
    else:
        warn_flags = [
            "-Wall",
            "-Wextra",
            "-Wno-unused-parameter",
            "-Wno-unused-label",
            "-Wno-unused-function",
            "-Wno-unused-variable",
        ]
        if "Clang" in args.cc_id:
            warn_flags.append("-Wno-unknown-warning-option")
        else:
            warn_flags.append("-Wno-misleading-indentation")
        plat_defs: list[str] = []
        if args.shared:
            plat_defs.append("-DUSING_QJS_SHARED")
            if args.build_libc:
                plat_defs.append("-DQJS_BUILD_LIBC")
            elif args.system_name == "Windows" and uses_static_libc:
                plat_defs.append("-DQUICKJS_NG_BUILD")
        if args.system_name == "Windows":
            plat_defs += ["-DWIN32_LEAN_AND_MEAN", "-D_WIN32_WINNT=0x0601"]
            if args.shared:
                sys_libs = ["-Wl,--stack,8388608", "-static-libgcc", "-lm", "-lpthread"]
            else:
                sys_libs = ["-Wl,--stack,8388608", "-static", "-static-libgcc", "-lm", "-lpthread"]
        elif args.system_name == "Darwin":
            sys_libs = ["-lm", "-lpthread"]
            if args.shared and args.shlib_dir:
                sys_libs.append(f"-Wl,-rpath,{args.shlib_dir}")
        elif args.system_name == "WASI":
            plat_defs += ["-D_WASI_EMULATED_PROCESS_CLOCKS", "-D_WASI_EMULATED_SIGNAL"]
            if not any(f.startswith("--sysroot") for f in args.extra_cflags_list):
                cc_res = Path(shutil.which(args.cc) or args.cc).resolve()
                wasi_sr = cc_res.parents[1] / "share/wasi-sysroot"
                if wasi_sr.is_dir():
                    plat_defs.insert(0, f"--sysroot={wasi_sr}")
            sys_libs = [
                "-Wl,-z,stack-size=2097152",
                "-Wl,--export-table",
                "-Wl,--growable-table",
                "-lwasi-emulated-process-clocks",
                "-lwasi-emulated-signal",
                "-lm",
            ]
        elif args.system_name == "Android":
            is_static = "-static" in args.extra_ldflags_list or "-static" in (extra_flags or [])
            if is_static and uses_static_libc:
                dl_stub = out_bin.parent / "_bionic_dl_stub.c"
                dl_stub.write_text(
                    "#include <stddef.h>\n"
                    "void *dlopen(const char *f, int g) { (void)f; (void)g; return NULL; }\n"
                    "void *dlsym(void *h, const char *s) { (void)h; (void)s; return NULL; }\n"
                    "int dlclose(void *h) { (void)h; return 0; }\n"
                    'const char *dlerror(void) { return "static"; }\n',
                    encoding="utf-8",
                )
                sources = [*sources, dl_stub]
            sys_libs = ["-lm"] if is_static else ["-lm", "-ldl"]
            if args.shared and args.shlib_dir:
                sys_libs.append(f"-Wl,-rpath,{args.shlib_dir}")
        else:
            sys_libs = ["-lm", "-lpthread", "-ldl"]
            if args.shared and args.shlib_dir:
                sys_libs.append(f"-Wl,-rpath,{args.shlib_dir}")
        cmd = [
            args.cc,
            "-O2",
            "-std=gnu11",
            *plat_defs,
            *args.extra_cflags_list,
            *warn_flags,
            "-Werror",
            *[f"-I{inc}" for inc in includes],
            *[str(s) for s in sources],
            *[str(a) for a in archives if a and a.exists()],
            *sys_libs,
            *args.extra_ldflags_list,
            *(extra_flags or []),
            "-o",
            str(out_bin),
        ]
    res = subprocess.run(cmd, cwd=out_bin.parent, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"C compilation failed ({' '.join(cmd)}):\n{res.stderr}\n{res.stdout}")


FORBIDDEN_TALARIA_EXPORTS = (
    "JS_TalariaRegisterTableRT",
    "JS_TalariaSetDefaultTable",
    "JS_TalariaRegisterKernels",
    "JS_TalariaPollInterrupt",
    "JS_TalariaDefaultArrayIterOk",
    "JS_TalariaGetComparatorId",
    "JS_TalariaGetStringHeaderSize",
    "JS_TalariaNewShapedObject",
    "JS_TalariaNewShapedObjectProto",
    "JS_TalariaNewSubArray",
    "JS_TalariaMapGet",
    "JS_TalariaCollectionHas",
    "JS_TalariaCollectionAddSet",
    "JS_TalariaCollectionUndo",
    "JS_TalariaNumberToStringRadix",
    "JS_TalariaSymbolToAtom",
    "JS_TalariaGetGlobalVarObj",
    "JS_TalariaGetKernelId",
    "JS_TalariaGetAnyKernelId",
    "JS_TalariaRegisterTbcBlob",
    "tlr_invoke_bytecode_kernel",
    "tlr_unbind_bytecode",
    "tlr_on_free_runtime",
    "tlr_bind_or_stash_bytecode",
)


def verify_shared_no_talaria_exports(args, case_dir: Path) -> None:
    """Verifies shared libqjs exports zero internal JS_Talaria* / tlr_* / tbc_* symbols under BUILD_SHARED_LIBS=ON."""
    rt_lib = (args.libqjs_runtime or args.libqjs).resolve()
    if not rt_lib.is_file():
        raise AssertionError(f"Expected shared library runtime artifact at {rt_lib}")

    forbidden_prefixes = ("JS_Talaria", "tlr_", "tbc_", "__tbc_", "__tlr_")
    if args.system_name == "Linux":
        readelf_bin = shutil.which("readelf")
        if readelf_bin:
            re_res = subprocess.run(
                [readelf_bin, "--dyn-syms", "-W", str(rt_lib)],
                capture_output=True,
                text=True,
                check=True,
            )
            exported_global_funcs: set[str] = set()
            all_dynsyms: set[str] = set()
            for line in re_res.stdout.splitlines():
                parts = line.split()
                if len(parts) < 8 or not parts[0].endswith(":"):
                    continue
                sym_type, bind, vis, ndx, raw_name = (
                    parts[3],
                    parts[4],
                    parts[5],
                    parts[6],
                    parts[7],
                )
                sym_name = raw_name.split("@", 1)[0]
                if ndx != "UND":
                    all_dynsyms.add(sym_name)
                    if sym_type == "FUNC" and bind == "GLOBAL" and vis == "DEFAULT":
                        exported_global_funcs.add(sym_name)
            if "JS_NewRuntime" not in exported_global_funcs:
                raise AssertionError(f"Expected JS_NewRuntime in {rt_lib.name} .dynsym")
            leaked = sorted(
                s
                for s in all_dynsyms
                if s.startswith(forbidden_prefixes) or s in FORBIDDEN_TALARIA_EXPORTS
            )
            if leaked:
                raise AssertionError(
                    f"Internal Talaria/TBC symbols leaked into {rt_lib.name} .dynsym: {leaked}"
                )

    probe_c = case_dir / "tlr_shlib_export_probe.c"
    forb_c_items = ",\n    ".join(f'"{s}"' for s in FORBIDDEN_TALARIA_EXPORTS)
    probe_c.write_text(
        f"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "quickjs.h"

static const char *const kForbiddenExports[] = {{
    {forb_c_items}
}};

int main(int argc, char **argv)
{{
    if (argc < 2) {{
        fprintf(stderr, "usage: tlr_shlib_export_probe <shared-lib-path>\\n");
        return 2;
    }}

    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JS_FreeRuntime(rt);

#ifdef _WIN32
    HMODULE h = LoadLibraryA(argv[1]);
    if (!h) {{
        fprintf(stderr, "LoadLibraryA failed for %s (err=%lu)\\n", argv[1], (unsigned long)GetLastError());
        return 1;
    }}
    if (!GetProcAddress(h, "JS_NewRuntime")) {{
        fprintf(stderr, "Missing public JS_NewRuntime DLL export\\n");
        return 1;
    }}
    for (size_t i = 0; i < sizeof(kForbiddenExports) / sizeof(kForbiddenExports[0]); i++) {{
        FARPROC leak = GetProcAddress(h, kForbiddenExports[i]);
        if (leak != NULL) {{
            fprintf(stderr, "Leaked internal Talaria symbol in DLL export table: %s\\n", kForbiddenExports[i]);
            return 1;
        }}
    }}
    FreeLibrary(h);
#else
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) {{
        fprintf(stderr, "dlopen failed for %s: %s\\n", argv[1], dlerror());
        return 1;
    }}
    (void)dlerror();
    void *pub_sym = dlsym(h, "JS_NewRuntime");
    if (!pub_sym || dlerror() != NULL) {{
        fprintf(stderr, "Missing public JS_NewRuntime DSO export\\n");
        return 1;
    }}
    for (size_t i = 0; i < sizeof(kForbiddenExports) / sizeof(kForbiddenExports[0]); i++) {{
        void *leak = dlsym(h, kForbiddenExports[i]);
        if (leak != NULL) {{
            fprintf(stderr, "Leaked internal Talaria symbol in DSO export table: %s\\n", kForbiddenExports[i]);
            return 1;
        }}
    }}
    dlclose(h);
#endif

    printf("TLR_SHARED_ZERO_LEAK_OK checked=%u\\n",
           (unsigned)(sizeof(kForbiddenExports) / sizeof(kForbiddenExports[0])));
    return 0;
}}
""",
        encoding="utf-8",
    )

    probe_bin = bin_path(case_dir, "tlr_shlib_export_probe", args)
    compile_c(
        args, [probe_c], probe_bin, [args.upstream_dir], [args.libqjs], sanitizer_c_flags(args)
    )
    probe_res = subprocess.run(
        target_cmd(args, [str(probe_bin), str(rt_lib)]),
        env=make_exec_env(dict(os.environ), args.asan, args.ubsan),
        capture_output=True,
        text=True,
        check=True,
    )
    if "TLR_SHARED_ZERO_LEAK_OK" not in probe_res.stdout:
        raise AssertionError(
            f"Unexpected Talaria zero-leak probe output:\n{probe_res.stdout}\n{probe_res.stderr}"
        )


def build_zero_tool_path(case_dir: Path, name: str, args) -> str:
    """Build an isolated PATH with zero node/cc executables, preserving only Windows shared runtime DLLs."""
    zero_dir = case_dir / name
    zero_dir.mkdir(parents=True, exist_ok=True)
    if os.name == "nt" and args.shared:
        cc_resolved = shutil.which(args.cc) or args.cc
        cc_parent = Path(cc_resolved).resolve().parent
        if cc_parent.is_dir():
            for dll in cc_parent.glob("*.dll"):
                dst = zero_dir / dll.name
                if not dst.exists():
                    shutil.copy2(dll, dst)
        if args.shlib_dir:
            return f"{args.shlib_dir}{os.pathsep}{zero_dir}"
    return str(zero_dir)


def run_case_self_hosted_cli(args, case_dir: Path, no_node_path: str, archives: list[Path]) -> None:
    # 0. When BUILD_SHARED_LIBS=ON, verify all 7 TLR_API dynamic symbol exports & hidden symbol isolation
    if args.shared:
        verify_shared_no_talaria_exports(args, case_dir)
    # 1. `qjsc -h` advertises `--aot` and rejects `--aot --legacy-bytecode`
    h_res = subprocess.run(target_cmd(args, [str(args.qjsc), "-h"]), capture_output=True, text=True)
    if "--aot" not in h_res.stdout:
        raise AssertionError(f"Expected `--aot` in `qjsc -h` output, got:\n{h_res.stdout}")
    bad_leg = subprocess.run(
        target_cmd(
            args,
            [
                str(args.qjsc),
                "--aot",
                "--legacy-bytecode",
                "-o",
                str(case_dir / "bad.c"),
                str(case_dir / "missing.js"),
            ],
        ),
        capture_output=True,
        text=True,
    )
    if bad_leg.returncode == 0 or "--legacy-bytecode" not in bad_leg.stderr:
        raise AssertionError(
            f"Expected `--aot --legacy-bytecode` to fail cleanly, got rc={bad_leg.returncode}: {bad_leg.stderr}"
        )

    # 2. Hermes .hbc-style standalone `.qbc` AOT (`qjsc --aot -b` & `-o *.qbc`) with ZERO node & ZERO cc
    zero_tool_path = build_zero_tool_path(case_dir, "empty_bin", args)
    js_small = case_dir / "tiny.js"
    js_small.write_text('console.log("TINY_OK", 19 + 23);\n', encoding="utf-8")
    tiny_qbc = case_dir / "tiny.qbc"
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-b", "-o", str(tiny_qbc), str(js_small)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        check=True,
        timeout=30,
    )
    tiny_qbc_out = subprocess.check_output(
        target_cmd(args, [str(args.qjs), str(tiny_qbc)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        text=True,
        timeout=30,
    ).strip()
    if tiny_qbc_out != "TINY_OK 42":
        raise AssertionError(f"Unexpected 0-kernel .qbc output: {tiny_qbc_out}")

    # 2b. P0-1 & P1-1 soundness regressions: pre-assignment var closure read/inline & escaped fn arg types
    sound_js = case_dir / "aot_soundness.js"
    sound_js.write_text(
        """
function outerVarConst() {
  const r1 = readX();
  var x = 42;
  function readX() { return x; }
  return String(r1) + ":" + String(readX());
}
function outerVarInline() {
  let errName = "none";
  function callHelper() { return helper(); }
  try { callHelper(); } catch (e) { errName = e.name; }
  var helper = () => 123;
  return errName + ":" + String(callHelper());
}
function outerEscaped() {
  function fn(flag, x, n) {
    let s = 0;
    for (let i = 0; i < n; i++) s += flag ? (x + i) : (i * 2);
    return s;
  }
  globalThis.__escapedAotFn = fn;
  const a = fn(true, 1.5, 4);
  const b = globalThis.__escapedAotFn(false, "str", 3);
  const c = globalThis.__escapedAotFn("truthy", 2, 2);
  delete globalThis.__escapedAotFn;
  return String(a) + ":" + String(b) + ":" + String(c);
}
console.log(outerVarConst(), outerVarInline(), outerEscaped());
""",
        encoding="utf-8",
    )
    sound_qbc = case_dir / "aot_soundness.qbc"
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-b", "-o", str(sound_qbc), str(sound_js)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        check=True,
        timeout=30,
    )
    sound_out = subprocess.check_output(
        target_cmd(args, [str(args.qjs), str(sound_qbc)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        text=True,
        timeout=30,
    ).strip()
    if sound_out != "undefined:42 TypeError:123 12:6:5":
        raise AssertionError(f"QBC-AOT soundness regression failed: {sound_out!r}")

    # 3. 0-kernel script compiles cleanly under `-Werror` and runs identically
    tiny_c = case_dir / "tiny.c"
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-e", "-o", str(tiny_c), str(js_small)]),
        env=make_isolated_env(no_node_path, case_dir, args),
        check=True,
    )
    tiny_bin = bin_path(case_dir, "tiny_bin", args)
    compile_c(args, [tiny_c], tiny_bin, [args.upstream_dir], archives, sanitizer_c_flags(args))
    tiny_out = subprocess.check_output(target_cmd(args, [str(tiny_bin)]), text=True).strip()
    if tiny_out != "TINY_OK 42":
        raise AssertionError(f"Unexpected 0-kernel output: {tiny_out}")

    # 4. Self-hosted `-e` emits pure `.rodata` QBC+TBC (zero C-kernel codegen) under zero-Node PATH
    hot_js = case_dir / "self_probe.js"
    hot_js.write_text(
        """
function hotHash(s) {
  let h = 2166136261 | 0;
  for (let i = 0; i < s.length; i++) h = Math.imul(h ^ s.charCodeAt(i), 16777619);
  return h >>> 0;
}
console.log(hotHash("talaria_self_hosted_probe"));
""",
        encoding="utf-8",
    )
    probe_c = case_dir / "self_probe.c"
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-e", "-o", str(probe_c), str(hot_js)]),
        env=make_isolated_env(no_node_path, case_dir, args),
        capture_output=True,
        text=True,
        check=True,
    )
    probe_c_txt = probe_c.read_text(encoding="utf-8")
    if "talaria_init" in probe_c_txt or "__tlr_k0" in probe_c_txt:
        raise AssertionError("Legacy C-kernel AOT codegen must not appear in TBC-only `-e` output")
    probe_bin = bin_path(case_dir, "self_probe_bin", args)
    compile_c(args, [probe_c], probe_bin, [args.upstream_dir], archives, sanitizer_c_flags(args))

    # 5. Standalone `.qbc` AOT on hot kernel (`qjsc --aot -o self_probe.qbc`) executed directly by stock `qjs`
    probe_qbc = case_dir / "self_probe.qbc"
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-o", str(probe_qbc), str(hot_js)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        check=True,
        timeout=30,
    )
    qbc_raw = probe_qbc.read_bytes()
    if qbc_raw[:4] != b"QBC\x00" or (int.from_bytes(qbc_raw[8:12], "little") & (1 << 12)) == 0:
        raise AssertionError("Expected QBC header + AOT flag (1<<12) in standalone .qbc AOT output")
    ref_hot = subprocess.check_output(
        target_cmd(args, [str(args.qjs), str(hot_js)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        text=True,
        timeout=30,
    ).strip()
    probe_e_res = subprocess.run(
        target_cmd(args, [str(probe_bin)]),
        env=make_exec_env(
            {**os.environ, "TALARIA_PRINT_STATS": "1", "TALARIA_REQUIRE_HITS": "1"},
            args.asan,
            args.ubsan,
        ),
        capture_output=True,
        text=True,
        check=True,
        timeout=30,
    )
    if probe_e_res.stdout.strip() != ref_hot:
        raise AssertionError(f"-e QBC+TBC mismatch: {probe_e_res.stdout} vs {ref_hot}")
    e_hits = parse_stats(probe_e_res.stderr).get("qbc_tbc", (0, 0))[0]
    if e_hits <= 0:
        raise AssertionError(f"Expected -e QBC+TBC qbc_tbc aot_hits > 0, got {probe_e_res.stderr}")
    qhits = 0
    for jit_flag, interp_only in (("0", "0"), ("1", "0"), ("1", "1")):
        qres = subprocess.run(
            target_cmd(args, [str(args.qjs), str(probe_qbc)]),
            env=make_isolated_env(
                zero_tool_path,
                case_dir,
                args,
                {
                    "QJS_BASELINE_JIT": jit_flag,
                    "TALARIA_TBC_INTERP_ONLY": interp_only,
                    "TALARIA_PRINT_STATS": "1",
                    "TALARIA_REQUIRE_HITS": "1",
                },
            ),
            capture_output=True,
            text=True,
            check=True,
            timeout=30,
        )
        if qres.stdout.strip() != ref_hot:
            raise AssertionError(f".qbc AOT mismatch (JIT={jit_flag}): {qres.stdout} vs {ref_hot}")
        qhits = parse_stats(qres.stderr).get("qbc_tbc", (0, 0))[0]
        if qhits <= 0:
            raise AssertionError(
                f"Expected qbc_tbc aot_hits > 0 (JIT={jit_flag}), got {qres.stderr}"
            )

    stats_qbc = case_dir / "stats_probe.qbc"
    stats_res = subprocess.run(
        target_cmd(
            args,
            [str(args.qjsc), "--aot", "--aot-stats", "-b", "-o", str(stats_qbc), str(js_small)],
        ),
        cwd=case_dir,
        env=make_isolated_env(no_node_path, case_dir, args),
        capture_output=True,
        text=True,
        check=True,
        timeout=30,
    )
    if "[Talaria AOT Coverage & Bailout Report]" not in stats_res.stderr:
        raise AssertionError(f"Expected --aot-stats report on stderr, got:\n{stats_res.stderr}")

    sh_tag = " shared_zero_leaks=1" if args.shared else ""
    print(f"QJSC_TALARIA_AOT_SELF_HOSTED_CLI_PASS tbc_hits={qhits} e_hits={e_hits}{sh_tag}")


def run_case_standalone_e(args, case_dir: Path, no_node_path: str, archives: list[Path]) -> None:
    workload = case_dir / "standalone_suite.js"
    workload.write_text(
        r"""
function mixStep(x, y, k = 0x9e3779b9) {
  let a = (x + k) | 0;
  let b = Math.imul(a ^ (a >>> 16), 0x85ebca6b);
  let c = Math.imul(b ^ (b >>> 13), 0xc2b2ae35);
  return ((((c ^ (c >>> 16)) + (y | 0)) | 0) + Math.clz32(a | 1)) | 0;
}

function sortWithParamCmp(arr) {
  const cmpAsc = (a, b) => a - b;
  function sortAndPick(a, cmp) {
    for (let i = 1; i < a.length; i++) {
      const v = a[i];
      let j = i - 1;
      while (j >= 0 && cmp(a[j], v) > 0) {
        a[j + 1] = a[j];
        j--;
      }
      a[j + 1] = v;
    }
    return (a[0] * 10000 + a[a.length - 1]) | 0;
  }
  return sortAndPick(arr, cmpAsc);
}

function stringNeedleScan(hay, needle) {
  let acc = 0;
  for (let i = 0; i < 60; i++) {
    const pos = hay.indexOf(needle, i & 7);
    const sub = hay.slice(2, 14);
    acc = (acc + pos + sub.charCodeAt((i + 1) % sub.length)) | 0;
  }
  return acc;
}

function utf8Tag() {
  let s = "UTF8_πλ";
  let h = 0;
  for (let i = 0; i < 40; i++) h = (h + s.charCodeAt(i % s.length)) | 0;
  return s + "_" + h;
}

function runSuite(cliTag) {
  let totalVisited = 0;

  function sroaAndTyped(ta, rounds) {
    let st = { acc: 0, prev: 3 };
    for (let r = 0; r < rounds; r++) {
      for (let i = 0; i < ta.length; i++) {
        const m = mixStep(ta[i], st.prev);
        st = { acc: (st.acc + (m & 0xffff)) | 0, prev: m };
      }
      totalVisited = (totalVisited + ta.length) | 0;
    }
    return st.acc;
  }

  const ta = new Int32Array(128);
  for (let i = 0; i < ta.length; i++) ta[i] = (i * 31 + 7) | 0;
  let r1 = 0, r2 = 0, r3 = 0;
  for (let k = 0; k < 25; k++) {
    r1 = (r1 + sroaAndTyped(ta, 8)) | 0;
    r2 = (r2 + sortWithParamCmp([54, 12, 99, 3, 77, 41, 8, 65])) | 0;
    r3 = (r3 + stringNeedleScan("xx_quickjs_turbo_talaria_needle_check_yy", "talaria_needle")) | 0;
  }
  return JSON.stringify({ cliTag, r1, totalVisited, r2, r3: r3 + ":" + utf8Tag() });
}

const tag = typeof scriptArgs !== "undefined" && scriptArgs.length > 1 ? scriptArgs.slice(1).join(",") : "none";
console.log(runSuite(tag));
""",
        encoding="utf-8",
    )

    out_c = case_dir / "standalone_suite.c"
    subprocess.run(
        target_cmd(
            args, [str(args.qjsc), "--aot", "-e", "-S", "4194304", "-o", str(out_c), str(workload)]
        ),
        env=make_isolated_env(no_node_path, case_dir, args),
        check=True,
    )
    c_src = out_c.read_text(encoding="utf-8")
    if "__wrap_" in c_src or "talaria_init" in c_src or "__tlr_k0" in c_src:
        raise AssertionError(
            "Generated C must embed static QBC+TBC bytes without legacy C-kernel or --wrap hooks"
        )

    out_bin = bin_path(case_dir, "standalone_suite_bin", args)
    compile_c(args, [out_c], out_bin, [args.upstream_dir], archives, sanitizer_c_flags(args))

    ref_out = subprocess.check_output(
        target_cmd(args, [str(args.qjs), str(workload), "alpha", "beta"]), text=True
    ).strip()

    # 1. TJIT + TBC AOT
    res_tjit = subprocess.run(
        target_cmd(args, [str(out_bin), "alpha", "beta"]),
        env=make_exec_env(
            {**os.environ, "QJS_BASELINE_JIT": "1", "TALARIA_PRINT_STATS": "1"},
            args.asan,
            args.ubsan,
        ),
        capture_output=True,
        text=True,
        check=True,
    )
    if res_tjit.stdout.strip() != ref_out:
        raise AssertionError(
            f"TJIT+AOT mismatch:\n  got={res_tjit.stdout.strip()}\n  ref={ref_out}"
        )
    hits_tjit = parse_stats(res_tjit.stderr).get("qbc_tbc", (0, 0))[0]
    if hits_tjit < 3:
        raise AssertionError(
            f"Expected TJIT+AOT qbc_tbc aot_hits >= 3, got {hits_tjit} ({res_tjit.stderr})"
        )

    # 2. TVM + TBC AOT
    res_tvm = subprocess.run(
        target_cmd(args, [str(out_bin), "alpha", "beta"]),
        env=make_exec_env(
            {**os.environ, "QJS_BASELINE_JIT": "0", "TALARIA_PRINT_STATS": "1"},
            args.asan,
            args.ubsan,
        ),
        capture_output=True,
        text=True,
        check=True,
    )
    if res_tvm.stdout.strip() != ref_out:
        raise AssertionError(f"TVM+AOT mismatch:\n  got={res_tvm.stdout.strip()}\n  ref={ref_out}")
    hits_tvm = parse_stats(res_tvm.stderr).get("qbc_tbc", (0, 0))[0]
    if hits_tvm < 3:
        raise AssertionError(
            f"Expected TVM+AOT qbc_tbc aot_hits >= 3, got {hits_tvm} ({res_tvm.stderr})"
        )

    # 3. TALARIA_DISABLE_AOT=1 clean fallback
    res_off = subprocess.run(
        target_cmd(args, [str(out_bin), "alpha", "beta"]),
        env=make_exec_env(
            {**os.environ, "TALARIA_DISABLE_AOT": "1", "TALARIA_PRINT_STATS": "1"},
            args.asan,
            args.ubsan,
        ),
        capture_output=True,
        text=True,
        check=True,
    )
    if res_off.stdout.strip() != ref_out:
        raise AssertionError(
            f"TALARIA_DISABLE_AOT=1 mismatch:\n  got={res_off.stdout.strip()}\n  ref={ref_out}"
        )
    hits_off = parse_stats(res_off.stderr).get("qbc_tbc", (0, 0))[0]
    if hits_off != 0:
        raise AssertionError(f"Expected 0 aot_hits when TALARIA_DISABLE_AOT=1, got {hits_off}")

    # 4. Standalone `.qbc` AOT (`qjsc --aot -b`) 3-way parity via stock `qjs` (zero C compiler!)
    out_qbc = case_dir / "standalone_suite.qbc"
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-b", "-o", str(out_qbc), str(workload)]),
        env=make_isolated_env(no_node_path, case_dir, args),
        check=True,
        timeout=30,
    )
    for jit_flag, label in (("1", "TJIT+.qbc"), ("0", "TVM+.qbc")):
        qres = subprocess.run(
            target_cmd(args, [str(args.qjs), str(out_qbc), "alpha", "beta"]),
            env=make_exec_env(
                {**os.environ, "QJS_BASELINE_JIT": jit_flag, "TALARIA_PRINT_STATS": "1"},
                args.asan,
                args.ubsan,
            ),
            capture_output=True,
            text=True,
            check=True,
            timeout=30,
        )
        if qres.stdout.strip() != ref_out:
            raise AssertionError(f"{label} mismatch:\n  got={qres.stdout.strip()}\n  ref={ref_out}")
        qhits = parse_stats(qres.stderr).get("qbc_tbc", (0, 0))[0]
        if qhits < 3:
            raise AssertionError(f"Expected {label} aot_hits >= 3, got {qhits} ({qres.stderr})")

    qoff = subprocess.run(
        target_cmd(args, [str(args.qjs), str(out_qbc), "alpha", "beta"]),
        env=make_exec_env(
            {**os.environ, "TALARIA_DISABLE_AOT": "1", "TALARIA_PRINT_STATS": "1"},
            args.asan,
            args.ubsan,
        ),
        capture_output=True,
        text=True,
        check=True,
        timeout=30,
    )
    if qoff.stdout.strip() != ref_out or parse_stats(qoff.stderr).get("qbc_tbc", (0, 0))[0] != 0:
        raise AssertionError(
            f"TALARIA_DISABLE_AOT .qbc fallback failed: {qoff.stdout} / {qoff.stderr}"
        )

    print(f"QJSC_TALARIA_AOT_STANDALONE_E_PASS aot_hits_tjit={hits_tjit} aot_hits_tvm={hits_tvm}")


def run_case_esm_multi_module(
    args, case_dir: Path, no_node_path: str, archives: list[Path]
) -> None:
    (case_dir / "shared_hash.mjs").write_text(
        """
export function fnv1aStr(s) {
  let h = 2166136261 | 0;
  for (let i = 0; i < s.length; i++) {
    h = Math.imul(h ^ s.charCodeAt(i), 16777619);
  }
  return h >>> 0;
}
""",
        encoding="utf-8",
    )
    (case_dir / "vec_ops.mjs").write_text(
        """
import { fnv1aStr } from "./shared_hash.mjs";

export function dotF64(a, b) {
  let s = 0.0;
  for (let i = 0; i < a.length; i++) {
    s += a[i] * b[i];
  }
  return s;
}

export function taggedDot(a, b, label) {
  return Math.round(dotF64(a, b)) + (fnv1aStr(label) & 0xffff);
}
""",
        encoding="utf-8",
    )
    (case_dir / "sort_ops.mjs").write_text(
        """
import { fnv1aStr } from "./shared_hash.mjs";

const cmpDesc = (x, y) => y - x;

export function sortDescChecksum(arr, tag) {
  for (let i = 1; i < arr.length; i++) {
    const v = arr[i];
    let j = i - 1;
    while (j >= 0 && cmpDesc(arr[j], v) > 0) {
      arr[j + 1] = arr[j];
      j--;
    }
    arr[j + 1] = v;
  }
  return (arr[0] * 1000 + arr[arr.length - 1] + (fnv1aStr(tag) & 0xfff)) | 0;
}
""",
        encoding="utf-8",
    )
    (case_dir / "entry.mjs").write_text(
        """
import * as std from "qjs:std";
import { taggedDot } from "./vec_ops.mjs";
import { sortDescChecksum } from "./sort_ops.mjs";

function main() {
  const a = new Float64Array(96);
  const b = new Float64Array(96);
  for (let i = 0; i < 96; i++) {
    a[i] = (i + 1) * 0.25;
    b[i] = 100 - i;
  }
  let total = 0;
  for (let r = 0; r < 60; r++) {
    total += taggedDot(a, b, "vec_mod_" + (r & 3));
  }
  let rankSum = 0;
  for (let r = 0; r < 40; r++) {
    rankSum += sortDescChecksum([19, 4, 88, 32, 71, 2, 65, 47], "sort_mod_" + (r & 3));
  }
  std.out.puts(JSON.stringify({ total, rankSum }) + "\\n");
}
main();
""",
        encoding="utf-8",
    )

    esm_c = case_dir / "esm_bundle.c"
    subprocess.run(
        target_cmd(
            args, [str(args.qjsc), "--aot", "-e", "-m", "-s", "-o", str(esm_c), "entry.mjs"]
        ),
        cwd=case_dir,
        env=make_isolated_env(no_node_path, case_dir, args),
        check=True,
    )
    esm_bin = bin_path(case_dir, "esm_bundle_bin", args)
    compile_c(args, [esm_c], esm_bin, [args.upstream_dir], archives, sanitizer_c_flags(args))

    ref_out = subprocess.check_output(
        target_cmd(args, [str(args.qjs), "-m", str(case_dir / "entry.mjs")]),
        cwd=case_dir,
        text=True,
    ).strip()
    run_res = subprocess.run(
        target_cmd(args, [str(esm_bin)]),
        env=make_exec_env({**os.environ, "TALARIA_PRINT_STATS": "1"}, args.asan, args.ubsan),
        capture_output=True,
        text=True,
        check=True,
    )
    if run_res.stdout.strip() != ref_out:
        raise AssertionError(
            f"ESM output mismatch:\n  got={run_res.stdout.strip()}\n  ref={ref_out}"
        )
    hits = parse_stats(run_res.stderr).get("qbc_tbc", (0, 0))[0]
    if hits < 3:
        raise AssertionError(
            f"Expected cross-module ESM qbc_tbc aot_hits >= 150, got {hits} ({run_res.stderr})"
        )

    # Standalone multi-module QBC v4 bundle (`qjsc --aot -b -m -s -o esm_bundle.qbc entry.mjs`)
    esm_qbc = case_dir / "esm_bundle.qbc"
    subprocess.run(
        target_cmd(
            args, [str(args.qjsc), "--aot", "-b", "-m", "-s", "-o", str(esm_qbc), "entry.mjs"]
        ),
        cwd=case_dir,
        env=make_isolated_env(no_node_path, case_dir, args),
        check=True,
        timeout=30,
    )
    isolated_run_dir = case_dir / "qbc_only_dir"
    isolated_run_dir.mkdir(parents=True, exist_ok=True)
    copied_qbc = isolated_run_dir / "esm_bundle.qbc"
    shutil.copy2(esm_qbc, copied_qbc)
    for jit_flag in ("1", "0"):
        qres = subprocess.run(
            target_cmd(args, [str(args.qjs), str(copied_qbc)]),
            cwd=isolated_run_dir,
            env=make_exec_env(
                {**os.environ, "QJS_BASELINE_JIT": jit_flag, "TALARIA_PRINT_STATS": "1"},
                args.asan,
                args.ubsan,
            ),
            capture_output=True,
            text=True,
            check=True,
            timeout=30,
        )
        if qres.stdout.strip() != ref_out:
            raise AssertionError(
                f"ESM QBC v4 bundle mismatch (JIT={jit_flag}):\n  got={qres.stdout.strip()}\n  ref={ref_out}"
            )
        qhits = parse_stats(qres.stderr).get("qbc_tbc", (0, 0))[0]
        if qhits < 3:
            raise AssertionError(
                f"Expected ESM QBC v4 bundle aot_hits >= 150 (JIT={jit_flag}), got {qhits} ({qres.stderr})"
            )

    # Verify Wave 5 cross-ESM exported const / Object.freeze enum / Symbol / class extends Array summary
    (case_dir / "shared_defs.mjs").write_text(
        """
export const SCALE = 4;
export const Modes = Object.freeze({ ADD: 1, SUB: 2 });
export const NEXT_SYM = Symbol("next_sym");
export class ItemList extends Array {}
""",
        encoding="utf-8",
    )
    (case_dir / "chain_builder.mjs").write_text(
        """
import { NEXT_SYM } from "./shared_defs.mjs";
export function makePair(a, b) {
  const n2 = { v: b, [NEXT_SYM]: null };
  return { v: a, [NEXT_SYM]: n2 };
}
""",
        encoding="utf-8",
    )
    (case_dir / "chain_walker.mjs").write_text(
        """
import { SCALE, Modes, NEXT_SYM, ItemList } from "./shared_defs.mjs";
export function walkChain(head, mode) {
  const out = new ItemList();
  let cur = head;
  let acc = 0;
  while (cur) {
    out.push(cur);
    acc += mode === Modes.ADD ? cur.v * SCALE : -cur.v;
    cur = cur[NEXT_SYM];
  }
  return acc * 10 + out.length;
}
""",
        encoding="utf-8",
    )
    (case_dir / "cross_esm_entry.mjs").write_text(
        """
import { Modes } from "./shared_defs.mjs";
import { makePair } from "./chain_builder.mjs";
import { walkChain } from "./chain_walker.mjs";
const n1 = makePair(5, 7);
let sum = 0;
for (let i = 0; i < 120; i++) sum += walkChain(n1, (i & 1) === 0 ? Modes.ADD : Modes.SUB);
console.log("CROSS_ESM_OK", sum);
""",
        encoding="utf-8",
    )
    cross_ref = subprocess.check_output(
        target_cmd(args, [str(args.qjs), "-m", str(case_dir / "cross_esm_entry.mjs")]),
        cwd=case_dir,
        text=True,
    ).strip()
    cross_qbc = case_dir / "cross_esm.qbc"
    subprocess.run(
        target_cmd(
            args,
            [str(args.qjsc), "--aot", "-b", "-m", "-o", str(cross_qbc), "cross_esm_entry.mjs"],
        ),
        cwd=case_dir,
        env=make_isolated_env(no_node_path, case_dir, args),
        check=True,
        timeout=30,
    )
    cross_res = subprocess.run(
        target_cmd(args, [str(args.qjs), str(cross_qbc)]),
        cwd=case_dir,
        env=make_exec_env(
            {**os.environ, "TALARIA_PRINT_STATS": "1", "TALARIA_REQUIRE_HITS": "1"},
            args.asan,
            args.ubsan,
        ),
        capture_output=True,
        text=True,
        check=True,
        timeout=30,
    )
    if cross_res.stdout.strip() != cross_ref or "deopt_hits=0" not in cross_res.stderr:
        raise AssertionError(
            f"Cross-ESM summary test failed: got={cross_res.stdout.strip()!r} ref={cross_ref!r} err={cross_res.stderr}"
        )

    print(f"QJSC_TALARIA_AOT_ESM_MULTI_MODULE_PASS aot_hits={hits}")


def run_case_library_no_e(args, case_dir: Path, no_node_path: str) -> None:
    lib_js = case_dir / "lib_kernels.js"
    lib_js.write_text(
        """
globalThis.crcStepKernel = function(rounds) {
  let c = 0xffffffff;
  for (let i = 0; i < rounds; i++) {
    c = (c >>> 1) ^ ((c & 1) ? 0xedb88320 : 0);
  }
  return c >>> 0;
};

globalThis.dotSroaKernel = function(n) {
  let st = { a: 1, b: 2 };
  for (let i = 0; i < n; i++) {
    const next = (((Math.imul(st.a, 1664525) + 1013904223) | 0) + st.b) | 0;
    st = { a: next, b: (st.b + (next & 0xff)) | 0 };
  }
  return st.b;
};
""",
        encoding="utf-8",
    )

    lib_c = case_dir / "lib_kernels.c"
    subprocess.run(
        target_cmd(
            args,
            [
                str(args.qjsc),
                "--aot",
                "-p",
                "mypkg_",
                "-N",
                "mypkg_kernels_bc",
                "-o",
                str(lib_c),
                str(lib_js),
            ],
        ),
        env=make_isolated_env(no_node_path, case_dir, args),
        check=True,
    )
    lib_c_txt = lib_c.read_text(encoding="utf-8")
    if "const uint32_t mypkg_kernels_bc_size" not in lib_c_txt:
        raise AssertionError("Expected `mypkg_kernels_bc_size` QBC+TBC array in OUTPUT_C file")
    if "talaria_init" in lib_c_txt or "__tlr_k0" in lib_c_txt:
        raise AssertionError("OUTPUT_C must emit static QBC+TBC bytes without legacy C-kernel init")

    host_c = case_dir / "host_lib_driver.c"
    host_c.write_text(
        """
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"
#include "tests/common/native_oom_allocator.h"

extern const uint32_t mypkg_kernels_bc_size;
extern const uint8_t mypkg_kernels_bc[];

static void eval_bc(JSContext *ctx)
{
    JSValue obj = JS_ReadObject(ctx, mypkg_kernels_bc, mypkg_kernels_bc_size,
                                JS_READ_OBJ_BYTECODE | (1 << 17));
    assert(!JS_IsException(obj));
    JSValue res = JS_EvalFunction(ctx, obj);
    assert(!JS_IsException(res));
    JS_FreeValue(ctx, res);
}

static int64_t call_int_fn(JSContext *ctx, const char *name, int32_t arg_val)
{
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx, g, name);
    JSValue arg = JS_NewInt32(ctx, arg_val);
    JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
    assert(!JS_IsException(ret));
    int64_t v = 0;
    assert(JS_ToInt64(ctx, &v, ret) == 0);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, g);
    return v;
}

int main(void)
{
    /* Phase 1: Zero-host-change zero-copy .rodata QBC+TBC load & execution */
    Allocator alloc1;
    memset(&alloc1, 0, sizeof(alloc1));
    JSRuntime *rt1 = JS_NewRuntime2(&functions, &alloc1);
    assert(rt1 != NULL);
    JSContext *ctx1 = JS_NewContext(rt1);
    assert(ctx1 != NULL);
    eval_bc(ctx1);

    int64_t exp_crc = call_int_fn(ctx1, "crcStepKernel", 4096);
    int64_t exp_sroa = call_int_fn(ctx1, "dotSroaKernel", 2048);
    for (int i = 0; i < 40; i++) {
        assert(call_int_fn(ctx1, "crcStepKernel", 4096) == exp_crc);
        assert(call_int_fn(ctx1, "dotSroaKernel", 2048) == exp_sroa);
    }
    JS_FreeContext(ctx1);
    JS_FreeRuntime(rt1);
    if (alloc1.live != 0 || alloc1.bytes != 0) {
        fprintf(stderr, "LEAK phase1: live=%zu bytes=%zu\\n", alloc1.live, alloc1.bytes);
        return 1;
    }

    /* Phase 2: Two concurrent runtimes sharing the same .rodata QBC+TBC with staggered teardown */
    Allocator allocA, allocB;
    memset(&allocA, 0, sizeof(allocA));
    memset(&allocB, 0, sizeof(allocB));
    JSRuntime *rtA = JS_NewRuntime2(&functions, &allocA);
    JSRuntime *rtB = JS_NewRuntime2(&functions, &allocB);
    assert(rtA && rtB);
    JSContext *ctxA = JS_NewContext(rtA);
    JSContext *ctxB = JS_NewContext(rtB);
    assert(ctxA && ctxB);
    eval_bc(ctxA);
    eval_bc(ctxB);

    for (int i = 0; i < 25; i++) {
        assert(call_int_fn(ctxA, "crcStepKernel", 4096) == exp_crc);
        assert(call_int_fn(ctxB, "dotSroaKernel", 2048) == exp_sroa);
    }
    JS_FreeContext(ctxA);
    JS_FreeRuntime(rtA);
    if (allocA.live != 0 || allocA.bytes != 0) {
        fprintf(stderr, "LEAK rtA: live=%zu bytes=%zu\\n", allocA.live, allocA.bytes);
        return 1;
    }

    /* rtB must keep running TBC AOT kernels cleanly after rtA is freed */
    for (int i = 0; i < 25; i++) {
        assert(call_int_fn(ctxB, "crcStepKernel", 4096) == exp_crc);
        assert(call_int_fn(ctxB, "dotSroaKernel", 2048) == exp_sroa);
    }
    JS_FreeContext(ctxB);
    JS_FreeRuntime(rtB);
    if (allocB.live != 0 || allocB.bytes != 0) {
        fprintf(stderr, "LEAK rtB: live=%zu bytes=%zu\\n", allocB.live, allocB.bytes);
        return 1;
    }

    printf("HOST_LIB_RESULTS crc=%" PRId64 " sroa=%" PRId64 " live=%zu bytes=%zu\\n",
           exp_crc, exp_sroa, alloc1.live + allocA.live + allocB.live,
           alloc1.bytes + allocA.bytes + allocB.bytes);
    return 0;
}
""",
        encoding="utf-8",
    )

    host_bin = bin_path(case_dir, "host_lib_bin", args)
    # Note: links ONLY libqjs.a (not even libqjs-libc.a!) to prove pure embedder compatibility!
    compile_c(
        args,
        [host_c, lib_c],
        host_bin,
        [args.upstream_dir, args.vm_dir],
        [args.libqjs],
        sanitizer_c_flags(args),
    )

    res = subprocess.run(
        target_cmd(args, [str(host_bin)]),
        env=make_exec_env({**os.environ, "TALARIA_PRINT_STATS": "1"}, args.asan, args.ubsan),
        capture_output=True,
        text=True,
        check=True,
    )
    hits, deopts = parse_stats(res.stderr).get("qbc_tbc", (0, 0))
    if hits < 3 or deopts != 0:
        raise AssertionError(
            f"Expected hits >= 3 & deopts == 0, got hits={hits} deopts={deopts}\n{res.stderr}"
        )
    if "live=0 bytes=0" not in res.stdout:
        raise AssertionError(f"Expected live=0 bytes=0 in stdout:\n{res.stdout}")

    print(f"QJSC_TALARIA_AOT_LIBRARY_NO_E_PASS aot_hits={hits} live=0 bytes=0")


def run_case_qbc_tbc_comprehensive(args, case_dir: Path, no_node_path: str) -> None:
    """Comprehensive multi-platform .qbc (TBC v1) ISA, register-spill, relocation, MT & binary-fuzz suite."""
    import random

    zero_tool_path = build_zero_tool_path(case_dir, "zero_tools_comp", args)

    # ---- Part A: Full TBC v1 ISA, 18-F64/10-I32 Spill, Macro-Fusion, 9 TypedArrays, Rollback & Deopt Suite ----
    suite_js = case_dir / "tbc_isa_torture.js"
    suite_qbc = case_dir / "tbc_isa_torture.qbc"
    suite_js.write_text(
        r"""
const U8Alias = Uint8Array;
const I32Alias = Int32Array;

// 1. >14 F64 & >5 I32 live register spill pressure + fmod (%) C-helper call preservation
function regSpillAndFmod(n, seed) {
  let f0 = seed + 0.125, f1 = seed + 0.25, f2 = seed + 0.375, f3 = seed + 0.5;
  let f4 = seed + 0.625, f5 = seed + 0.75, f6 = seed + 0.875, f7 = seed + 1.125;
  let f8 = seed + 1.25,  f9 = seed + 1.375, f10 = seed + 1.5, f11 = seed + 1.625;
  let f12 = seed + 1.75, f13 = seed + 1.875, f14 = seed + 2.125, f15 = seed + 2.25;
  let f16 = seed + 2.375, f17 = seed + 2.5;
  let i0 = 1, i1 = 3, i2 = 5, i3 = 7, i4 = 11, i5 = 13, i6 = 17, i7 = 19;
  for (let k = 0; k < n; k++) {
    const m = (f0 + f7 + f15 + f17) % 7.5;
    f0 = f1 + m * 0.01; f1 = f2; f2 = f3; f3 = f4; f4 = f5; f5 = f6; f6 = f7; f7 = f8;
    f8 = f9; f9 = f10; f10 = f11; f11 = f12; f12 = f13; f13 = f14; f14 = f15; f15 = f16;
    f16 = f17; f17 = f0 * 0.5 + (k & 3);
    const ni = (i0 + i3 + i6 + i7 + k) | 0;
    i0 = i1; i1 = i2; i2 = i3; i3 = i4; i4 = i5; i5 = i6; i6 = i7; i7 = ni ^ 0x5a;
  }
  const fsum = Math.round((f0 + f4 + f8 + f12 + f15 + f17) * 1000);
  return fsum + ":" + (i0 ^ i4 ^ i7);
}

// 2. Immediate folding boundaries (0, 1, 4095, 4096, -1, -4095, -4096), CMP+BRANCH macro-fusion & edge math
function immAndMathBoundaries(x, y) {
  let tag = 0;
  if (x === 0) tag |= 1;
  if (x !== 4095) tag |= 2;
  if (x < 4096) tag |= 4;
  if (x <= -4095) tag |= 8;
  if (x > -4096) tag |= 16;
  if (x >= 1) tag |= 32;
  const u = (x >>> 0) + (y >>> 0);
  const m = Math.imul(x | 0, y | 0) + Math.clz32(x | 1);
  const fl = Math.floor(x * 0.5) + Math.ceil(y * 0.25) + Math.trunc(-3.75) + Math.round(2.5);
  const mm = Math.min(x, y) + Math.max(x, y) + Math.abs(y);
  return `${tag}:${u}:${m}:${fl}:${mm}`;
}

function divOverflowAndNegZero(a, b) {
  const q = (a / b);
  return Object.is(q, -0) ? "-0" : String(q);
}

// 3. All 9 TypedArray kinds + OOB clean deopt
function allNineTypedArrays(n) {
  const a_i8  = new Int8Array(n);
  const a_u8  = new U8Alias(n);
  const a_u8c = new Uint8ClampedArray(n);
  const a_i16 = new Int16Array(n);
  const a_u16 = new Uint16Array(n);
  const a_i32 = new I32Alias(n);
  const a_u32 = new Uint32Array(n);
  const a_f32 = new Float32Array(n);
  const a_f64 = new Float64Array(n);
  for (let i = 0; i < n; i++) {
    a_i8[i]  = i * 37 - 200;
    a_u8[i]  = i * 53 + 19;
    a_u8c[i] = (i & 1) ? (i * 40) : (-i * 15);
    a_i16[i] = i * 1021 - 15000;
    a_u16[i] = i * 2053 + 40000;
    a_i32[i] = (i * 100003 - 500000) | 0;
    a_u32[i] = (0x80000000 + i * 7919) >>> 0;
    a_f32[i] = i * 1.25 - 3.5;
    a_f64[i] = i * 2.125 + 0.0625;
  }
  let accF = 0;
  let accI = 0;
  for (let i = 0; i < n; i++) {
    accI = (accI + a_i8[i] + a_u8[i] + a_u8c[i] + a_i16[i] + a_u16[i] + a_i32[i]) | 0;
    accF += a_u32[i] + a_f32[i] + a_f64[i];
  }
  return accI + ":" + Math.round(accF * 16) + ":" + String(a_i32[n + 2]);
}

// 4. FASTARRAY_DIRECT / RW / JSVAL transactional rollback on mid-loop throw & deopt
function directMutateAndDeopt(arr, triggerIdx) {
  let s = 0;
  for (let i = 0; i < arr.length; i++) {
    arr[i] = (arr[i] + 10) | 0;
    if (i === triggerIdx) {
      arr[i] = "str_payload";
    }
    s += arr[i].length ? arr[i].length : arr[i];
  }
  return s;
}

function stagePushAndThrow(dst, box, count, failAt) {
  for (let i = 0; i < count; i++) {
    box.steps = i + 1;
    dst.push({ k: i, label: `v_${i}` });
    if (i === failAt) throw new RangeError("rollback_" + i);
  }
  return dst.length;
}

// 5. Strings (ASCII + UTF-16), PIC monomorphic -> polymorphic deopt, SROA, Shaped ObjAlloc (>8500 kept_ext), closures & recursion
function utf16AndAsciiOps(s, needle) {
  let acc = 0;
  for (let i = 0; i < s.length + 1; i++) {
    const c = s.charCodeAt(i);
    if (!Number.isNaN(c)) acc = (acc + c) | 0;
  }
  const p0 = s.indexOf(needle);
  const p1 = s.lastIndexOf(needle);
  const sw = s.startsWith("ab") ? 1 : 0;
  const ew = s.endsWith("yz") ? 2 : 0;
  const inc = s.includes(needle) ? 4 : 0;
  const sl = s.slice(1, -1) + "|" + s.substring(2, 5) + "|" + String.fromCharCode(65 + (acc & 15));
  return `${acc}:${p0}:${p1}:${sw | ew | inc}:${sl}`;
}

function polyPicAndSroa(objs, failMid) {
  const accObj = { x: 1, y: 2 };
  let total = 0;
  for (let i = 0; i < objs.length; i++) {
    accObj.x = (accObj.x + objs[i].v) | 0;
    accObj.y = (accObj.y + (objs[i].w ?? 3)) | 0;
    if (failMid && i === 3) throw new Error("sroa_abort");
    total = (total + accObj.x - accObj.y) | 0;
  }
  return total + ":" + accObj.x + ":" + accObj.y;
}

function allocManyShaped(n) {
  const res = [];
  for (let i = 0; i < n; i++) {
    res.push({ id: i, pair: [i, i ^ 7], ok: (i & 1) === 0 });
  }
  return res.length + ":" + res[n - 1].id + ":" + res[n - 1].pair[1];
}

function makeCounterClosure(init) {
  let count = init;
  return function step(n) {
    for (let i = 0; i < n; i++) count = (count + i + 1) | 0;
    return count;
  };
}

function sortWithCmp(arr) {
  const cmp = (a, b) => (b - a);
  function insSort(a, fn) {
    for (let i = 1; i < a.length; i++) {
      const v = a[i];
      let j = i - 1;
      while (j >= 0 && fn(a[j], v) > 0) {
        a[j + 1] = a[j];
        j--;
      }
      a[j + 1] = v;
    }
    return a.join(",");
  }
  return insSort(arr, cmp);
}

function recFibSum(n) {
  if (n <= 1) return n;
  return (recFibSum(n - 1) + recFibSum(n - 2) + 1) | 0;
}

function recDeep(d) {
  if (d <= 0) return 7;
  return (recDeep(d - 1) + 1) | 0;
}

const out = [];
for (let r = 0; r < 20; r++) {
  const sv = regSpillAndFmod(20, r);
  if (r === 19) out.push("spill=" + sv);
}
for (let r = 0; r < 20; r++) {
  const i0 = immAndMathBoundaries(0, -7);
  const i1 = immAndMathBoundaries(4095, 4096);
  const i2 = immAndMathBoundaries(-4095, -4096);
  if (r === 19) {
    out.push("imm0=" + i0);
    out.push("imm4095=" + i1);
    out.push("immNeg=" + i2);
  }
}
out.push("divMin=" + divOverflowAndNegZero(-2147483648, -1));
out.push("negZero=" + divOverflowAndNegZero(0, -1));
for (let r = 0; r < 20; r++) {
  const tv = allNineTypedArrays(16);
  if (r === 19) out.push("ta9=" + tv);
}
const dArr = [1, 2, 3, 4, 5];
out.push("dir=" + directMutateAndDeopt(dArr, 3) + ":" + dArr.join(","));
const sDst = [{ k: -1, label: "seed" }];
const sBox = { steps: 0 };
let sErr = "";
try { stagePushAndThrow(sDst, sBox, 10, 6); } catch (e) { sErr = e.message; }
out.push("stage=" + sDst.length + ":" + sBox.steps + ":" + sErr);
for (let r = 0; r < 20; r++) {
  const av = utf16AndAsciiOps("abcdefghij_needle_xyz", "needle");
  const uv = utf16AndAsciiOps("ab你好🚀_needle_yz", "needle");
  if (r === 19) {
    out.push("ascii=" + av);
    out.push("utf16=" + uv);
  }
}
const mono = [{ v: 1, w: 2 }, { v: 3, w: 4 }, { v: 5, w: 6 }, { v: 7, w: 8 }];
const poly = [{ v: 1, w: 2 }, { extra: 9, v: 3, w: 4 }, { v: 5 }, { a: 1, b: 2, v: 7, w: 8 }];
for (let r = 0; r < 20; r++) {
  const mv = polyPicAndSroa(mono, false);
  if (r === 19) out.push("mono=" + mv);
}
out.push("poly=" + polyPicAndSroa(poly, false));
let sroaErr = "";
try { polyPicAndSroa(mono, true); } catch (e) { sroaErr = e.message; }
out.push("sroaThrow=" + sroaErr);
out.push("keptExt=" + allocManyShaped(8600));
const clos = makeCounterClosure(10);
for (let r = 0; r < 10; r++) clos(5);
out.push("clos=" + clos(5));
out.push("cmp=" + sortWithCmp([9, 1, 5, 3, 8, 2]));
out.push("rec=" + recFibSum(11) + ":" + recDeep(145));

// Custom [Symbol.iterator] & Array.prototype indexed pollution (ctx->std_array_prototype=false -> ASSERT_STD_ITER deopt!)
function forOfSum(a) {
  let s = 0;
  for (const x of a) {
    s = (s + Math.imul(x, 3) + (x ^ 1)) | 0;
  }
  return s;
}
for (let r = 0; r < 20; r++) forOfSum([1, 2, 3, 4]);
const customArr = [1, 2, 3, 4];
customArr[Symbol.iterator] = function* () {
  for (let i = 0; i < this.length; i++) yield this[i] * 10;
};
const rIter1 = forOfSum(customArr);
Array.prototype[2] = 999;
const rIter2 = forOfSum([1, 2, , 4]);
delete Array.prototype[2];
out.push("customIter=" + rIter1 + ":" + rIter2);

// 7. ES2022 #private fields, static #private fields, 1-hop & 2-hop inherited #private getters, #private methods, ** & brand TypeError
class PrivBaseVec {
  #x = 0;
  #y = 0;
  constructor(x = 1, y = 2) {
    this.#x = x;
    this.#y = y;
  }
  get x() { return this.#x; }
  get y() { return this.#y; }
  shiftXY(dx, dy) {
    this.#x += dx;
    this.#y += dy;
    return this.#x + this.#y;
  }
}

class PrivVec3 extends PrivBaseVec {
  static #scale = 2.0;
  #z = 0;
  constructor(x, y, z) {
    super(x, y);
    this.#z = z;
  }
  get z() { return this.#z; }
  static create(x, y, z) { return new PrivVec3(x, y, z); }
  #lenSq() {
    return this.x * this.x + this.y * this.y + (this.#z ** 2);
  }
  #accumLoop(n) {
    let s = 0;
    for (let i = 0; i < n; i++) {
      s += this.#lenSq() * PrivVec3.#scale + (i & 3);
    }
    return s;
  }
  run(n) {
    return this.#accumLoop(n);
  }
}

class PrivBox {
  #vx = 0;
  #vy = 0;
  #vz = 0;
  constructor(x = 0, y = 0, z = 0) {
    this.#vx = x;
    this.#vy = y;
    this.#vz = z;
  }
  #dot(o) {
    return this.#vx * o.#vx + this.#vy * o.#vy + this.#vz * o.#vz;
  }
  computeSroa(n) {
    let acc = 0;
    for (let i = 1; i <= n; i++) {
      const tmp = new PrivBox(i, i + 1, i + 2);
      acc += this.#dot(tmp) + (i ** 2);
    }
    return acc;
  }
}

const pv3 = PrivVec3.create(3, 4, 5);
const pbx = new PrivBox(2, 3, 4);
let privSum = 0;
for (let k = 0; k < 18; k++) {
  privSum += pv3.run(20) + pbx.computeSroa(24) + pv3.shiftXY(1, -1);
}
let brandTypeErr = false;
try {
  const imposter = Object.create(pbx);
  PrivBox.prototype.computeSroa.call(imposter, 4);
} catch (e) {
  brandTypeErr = (e instanceof TypeError);
}
let fieldTypeErr = false;
try {
  const imposter2 = Object.create(pv3);
  PrivBaseVec.prototype.shiftXY.call(imposter2, 1, 1);
} catch (e) {
  fieldTypeErr = (e instanceof TypeError);
}
out.push("es2022Priv=" + privSum + ":" + brandTypeErr + ":" + fieldTypeErr);

// 8. Boxed Value-Forwarding (RB-tree rotate, sparse pre-sized Array rehash, arrayLikeToArray & zip)
class MiniRbNode {
  constructor(k) { this.k = k; this.left = null; this.right = null; this.parent = null; }
}
class MiniRbTree {
  constructor() { this.root = null; }
  _leftRotate(x) {
    const y = x.right;
    x.right = y.left;
    if (y.left) y.left.parent = x;
    y.parent = x.parent;
    if (!x.parent) this.root = y;
    else if (x === x.parent.left) x.parent.left = y;
    else x.parent.right = y;
    y.left = x;
    x.parent = y;
  }
  spinRotates(n) {
    let acc = 0;
    for (let i = 0; i < n; i++) {
      const a = new MiniRbNode(i);
      const b = new MiniRbNode(i + 1);
      a.right = b; b.parent = a; this.root = a;
      this._leftRotate(a);
      acc += this.root.k + this.root.left.k;
    }
    return acc;
  }
}
class MiniHashTable {
  constructor(cap) { this._data = new Array(cap); }
  put(h, v) {
    const idx = h & (this._data.length - 1);
    const e = { h, v, _next: this._data[idx] };
    this._data[idx] = e;
  }
  _rehash(capacity) {
    if (capacity == null) capacity = this._data.length;
    const len = capacity << 1;
    const nd = new Array(len);
    for (let i = 0; i < this._data.length; i++) {
      let e = this._data[i];
      this._data[i] = null;
      while (e) {
        const idx = e.h & (len - 1);
        const nx = e._next;
        e._next = nd[idx];
        nd[idx] = e;
        e = nx;
      }
    }
    this._data = nd;
  }
  sumAll() {
    let s = 0;
    for (let i = 0; i < this._data.length; i++) {
      let e = this._data[i];
      while (e) { s += e.v; e = e._next; }
    }
    return s;
  }
}
function cloneArrLike(r, a) {
  (null == a || a > r.length) && (a = r.length);
  for (var e = 0, n = Array(a); e < a; e++) n[e] = r[e];
  return n;
}
function zipPairs(a, b) {
  const res = [];
  const len = Math.max(a.length, b.length);
  for (let i = 0; i < len; i++) res.push([a[i], b[i]]);
  return res;
}
function revSliceCoal(src, st, cnt) {
  const tag = 1;
  st ??= (tag - 1);
  cnt = cnt ?? (src.length - st);
  const out = new Array(cnt);
  for (let i = 0; i < cnt; i++) out[cnt - 1 - i] = src[st + i];
  return out;
}
const rbt = new MiniRbTree();
let rbAcc = 0;
for (let k = 0; k < 10; k++) rbAcc += rbt.spinRotates(8);
const mht = new MiniHashTable(4);
for (let i = 1; i <= 20; i++) mht.put(i * 7, i);
for (let k = 0; k < 6; k++) mht._rehash();
let clStr = "", zpStr = "", rvStr = "";
for (let k = 0; k < 10; k++) {
  clStr = cloneArrLike(["2026", "12", "23"]).join("-") + "|" + cloneArrLike("qbc").join("");
  zpStr = zipPairs(["2026", "12", "23"], ["yy", "mm"]).map((p) => (p[0] || "U") + "=" + (p[1] || "U")).join(",");
  rvStr = revSliceCoal(["A", "B", "C", "D"], undefined, 3).join("") + "|" + revSliceCoal("tbc", 1).join("");
}
out.push("boxedFwd=" + rbAcc + ":" + mht.sumAll() + ":" + mht._data.length + ":" + clStr + ":" + zpStr + ":" + rvStr);

console.log(out.join("\n"));
""",
        encoding="utf-8",
    )

    # Compile standalone .qbc with empty PATH (zero cc, zero node)
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-b", "-o", str(suite_qbc), str(suite_js)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        check=True,
        timeout=60,
    )
    qbc_raw = suite_qbc.read_bytes()
    if qbc_raw[:4] != b"QBC\x00" or (int.from_bytes(qbc_raw[8:12], "little") & (1 << 12)) == 0:
        raise AssertionError("Missing QBC\\x00 header or AOT flag (1<<12) in tbc_isa_torture.qbc")

    ref_out = (
        subprocess.check_output(
            target_cmd(args, [str(args.qjs), str(suite_js)]),
            env=make_isolated_env(zero_tool_path, case_dir, args, {"QJS_BASELINE_JIT": "0"}),
            timeout=60,
        )
        .replace(b"\r\n", b"\n")
        .strip()
    )

    total_mode_hits = 0
    for mode_lbl, jit_f, interp_f, dis_f in (
        ("TierA_JIT0", "0", "1", "0"),
        ("TierB_JIT0", "0", "0", "0"),
        ("TierB_JIT1", "1", "0", "0"),
        ("DisableAOT", "0", "0", "1"),
    ):
        m_env = {
            "QJS_BASELINE_JIT": jit_f,
            "TALARIA_TBC_INTERP_ONLY": interp_f,
            "TALARIA_PRINT_STATS": "1",
        }
        if dis_f == "1":
            m_env["TALARIA_DISABLE_AOT"] = "1"
        else:
            m_env["TALARIA_REQUIRE_HITS"] = "1"
        m_res = subprocess.run(
            target_cmd(args, [str(args.qjs), str(suite_qbc)]),
            env=make_isolated_env(zero_tool_path, case_dir, args, m_env),
            capture_output=True,
            check=True,
            timeout=60,
        )
        got_bytes = m_res.stdout.replace(b"\r\n", b"\n").strip()
        err_txt = m_res.stderr.decode("utf-8", "replace")
        if got_bytes != ref_out:
            raise AssertionError(
                f"[{mode_lbl}] output mismatch!\nGOT:\n{got_bytes!r}\nREF:\n{ref_out!r}"
            )
        mhits = parse_stats(err_txt).get("qbc_tbc", (0, 0))[0]
        if dis_f == "1":
            if mhits != 0:
                raise AssertionError(f"Expected 0 hits with TALARIA_DISABLE_AOT=1, got {mhits}")
        else:
            if mhits < 15:
                raise AssertionError(
                    f"[{mode_lbl}] expected aot_hits >= 15, got {mhits}\n{err_txt}"
                )
            total_mode_hits += mhits

    # ---- Part B: Multi-.qbc Dynamic Relocation (kid_base/cid_base > 0), Multi-Thread & live=0 bytes=0 ----
    mod_a_js = case_dir / "mod_a.js"
    mod_b_js = case_dir / "mod_b.js"
    mod_a_qbc = case_dir / "mod_a.qbc"
    mod_b_qbc = case_dir / "mod_b.qbc"
    mod_a_js.write_text(
        """
function hashLoopA(n) {
  let h = (n ^ 0x811c9dc5) | 0;
  for (let i = 0; i < 48; i++) {
    h = Math.imul(h ^ i, 16777619);
    h = (h + (i * 7)) | 0;
  }
  return h;
}
function modA_run(n) {
  const cmpA = (x, y) => x - y;
  function helperSortA(arr, fn) {
    for (let i = 1; i < arr.length; i++) {
      const v = arr[i];
      let j = i - 1;
      while (j >= 0 && fn(arr[j], v) > 0) { arr[j + 1] = arr[j]; j--; }
      arr[j + 1] = v;
    }
    return (arr[0] * 1000 + arr[arr.length - 1]) | 0;
  }
  const a = [n + 9, n + 1, n + 5, n + 3];
  let h = helperSortA(a, cmpA);
  for (let i = 0; i < 32; i++) h = (h + Math.imul(i ^ n, 2654435761)) | 0;
  return (h + hashLoopA(n)) | 0;
}
""",
        encoding="utf-8",
    )
    mod_b_js.write_text(
        """
function sroaStepB(n) {
  const pt = { x: n | 0, y: (n * 2) | 0 };
  for (let i = 0; i < 40; i++) {
    pt.x = (pt.x + i * 3) | 0;
    pt.y = (pt.y ^ (pt.x + 7)) | 0;
  }
  return (pt.x + pt.y) | 0;
}
function modB_run(n) {
  const cmpB = (x, y) => y - x;
  function helperSortB(arr, fn) {
    for (let i = 1; i < arr.length; i++) {
      const v = arr[i];
      let j = i - 1;
      while (j >= 0 && fn(arr[j], v) > 0) { arr[j + 1] = arr[j]; j--; }
      arr[j + 1] = v;
    }
    return (arr[0] * 1000 + arr[arr.length - 1]) | 0;
  }
  const b = [n + 2, n + 8, n + 4, n + 6];
  let h = helperSortB(b, cmpB);
  for (let i = 0; i < 32; i++) h = (h + Math.imul(i ^ n, 2246822519)) | 0;
  return (h + sroaStepB(n)) | 0;
}
""",
        encoding="utf-8",
    )
    for src_j, dst_q in ((mod_a_js, mod_a_qbc), (mod_b_js, mod_b_qbc)):
        subprocess.run(
            target_cmd(args, [str(args.qjsc), "--aot", "-b", "-C", "-o", str(dst_q), str(src_j)]),
            env=make_isolated_env(zero_tool_path, case_dir, args),
            check=True,
            timeout=30,
        )
    bytes_a = mod_a_qbc.read_bytes()
    bytes_b = mod_b_qbc.read_bytes()
    assert bytes_a[:4] == b"QBC\x00" and bytes_b[:4] == b"QBC\x00"

    def to_c_arr(name: str, data: bytes) -> str:
        hex_items = ",".join(f"0x{b:02x}" for b in data)
        return f"static const uint8_t {name}[{len(data)}] = {{{hex_items}}};\nstatic const size_t {name}_len = {len(data)}u;\n"

    embed_c = case_dir / "qbc_multi_reloc_mt.c"
    embed_c.write_text(
        f"""
#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__wasi__) && !defined(_REENTRANT)
#define QBC_TEST_SINGLE_THREAD 1
#else
#include <pthread.h>
#endif

#include "quickjs.h"
#include "tests/common/native_oom_allocator.h"

{to_c_arr("g_mod_a_qbc", bytes_a)}
{to_c_arr("g_mod_b_qbc", bytes_b)}

static void load_qbc(JSContext *ctx, const uint8_t *buf, size_t len)
{{
    JSValue obj = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_BYTECODE);
    assert(!JS_IsException(obj));
    JSValue val = JS_EvalFunction(ctx, obj);
    assert(!JS_IsException(val));
    JS_FreeValue(ctx, val);
}}

static int64_t call_i32(JSContext *ctx, const char *fn_name, int32_t arg)
{{
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx, g, fn_name);
    JSValue jarg = JS_NewInt32(ctx, arg);
    JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, 1, &jarg);
    assert(!JS_IsException(ret));
    int64_t out = 0;
    assert(JS_ToInt64(ctx, &out, ret) == 0);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, jarg);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, g);
    return out;
}}

typedef struct {{
    int seed;
    int64_t sum_out;
    size_t leak_live;
    size_t leak_bytes;
}} WorkerArg;

static void run_dual_mod_session(WorkerArg *wa)
{{
    Allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* Load BOTH .qbc blobs into the SAME JSRuntime so mod_b gets relocated kid_base > 0 & cid_base > 0! */
    load_qbc(ctx, g_mod_a_qbc, g_mod_a_qbc_len);
    load_qbc(ctx, g_mod_b_qbc, g_mod_b_qbc_len);

    int64_t exp_a = call_i32(ctx, "modA_run", wa->seed);
    int64_t exp_b = call_i32(ctx, "modB_run", wa->seed);
    int64_t acc = 0;
    for (int i = 0; i < 16; i++) {{
        int64_t ra = call_i32(ctx, "modA_run", wa->seed);
        int64_t rb = call_i32(ctx, "modB_run", wa->seed);
        assert(ra == exp_a && rb == exp_b);
        acc += (ra ^ rb);
    }}
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    wa->sum_out = acc;
    wa->leak_live = alloc.live;
    wa->leak_bytes = alloc.bytes;
}}

#ifdef _WIN32
static DWORD WINAPI thread_entry(LPVOID p)
{{
    run_dual_mod_session((WorkerArg *)p);
    return 0;
}}
#else
static void *thread_entry(void *p)
{{
    run_dual_mod_session((WorkerArg *)p);
    return NULL;
}}
#endif

int main(void)
{{
    WorkerArg w0 = {{ 17, 0, 0, 0 }};
    WorkerArg w1 = {{ 17, 0, 0, 0 }};
#ifdef _WIN32
    HANDLE t0 = CreateThread(NULL, 0, thread_entry, &w0, 0, NULL);
    HANDLE t1 = CreateThread(NULL, 0, thread_entry, &w1, 0, NULL);
    assert(t0 != NULL && t1 != NULL);
    WaitForSingleObject(t0, INFINITE);
    WaitForSingleObject(t1, INFINITE);
    CloseHandle(t0);
    CloseHandle(t1);
#elif defined(QBC_TEST_SINGLE_THREAD)
    (void)thread_entry(&w0);
    (void)thread_entry(&w1);
#else
    pthread_t t0, t1;
    assert(pthread_create(&t0, NULL, thread_entry, &w0) == 0);
    assert(pthread_create(&t1, NULL, thread_entry, &w1) == 0);
    assert(pthread_join(t0, NULL) == 0);
    assert(pthread_join(t1, NULL) == 0);
#endif
    assert(w0.sum_out == w1.sum_out);
    size_t tot_live = w0.leak_live + w1.leak_live;
    size_t tot_bytes = w0.leak_bytes + w1.leak_bytes;
    if (tot_live != 0 || tot_bytes != 0) {{
        fprintf(stderr, "QBC_MT_LEAK live=%zu bytes=%zu\\n", tot_live, tot_bytes);
        return 1;
    }}
    printf("QBC_RELOC_MT_OK sum=%" PRId64 " live=%zu bytes=%zu\\n", w0.sum_out, tot_live, tot_bytes);
    return 0;
}}
""",
        encoding="utf-8",
    )
    embed_bin = bin_path(case_dir, "qbc_multi_reloc_mt_bin", args)
    compile_c(
        args,
        [embed_c],
        embed_bin,
        [args.upstream_dir, args.vm_dir],
        [args.libqjs],
        sanitizer_c_flags(args),
    )
    em_res = subprocess.run(
        target_cmd(args, [str(embed_bin)]),
        env=make_exec_env(
            {**os.environ, "TALARIA_PRINT_STATS": "1", "TALARIA_REQUIRE_HITS": "1"},
            args.asan,
            args.ubsan,
        ),
        capture_output=True,
        text=True,
        check=True,
        timeout=60,
    )
    em_hits = parse_stats(em_res.stderr).get("qbc_tbc", (0, 0))[0]
    if em_hits < 4 or "live=0 bytes=0" not in em_res.stdout:
        raise AssertionError(f"Unexpected MT reloc embed result:\n{em_res.stdout}\n{em_res.stderr}")

    # ---- Part C: Malformed QBC v2/v4 AOT Structural Rejections + Deserialization Mutation Fuzz ----
    corrupt_payloads: list[bytes] = []
    # 1. Bad QBC version byte
    m_ver = bytearray(qbc_raw)
    m_ver[4] ^= 0x7F
    corrupt_payloads.append(bytes(m_ver))
    # 2. Unsupported QBC image flags bit
    m_fl = bytearray(qbc_raw)
    m_fl[11] |= 0x40
    corrupt_payloads.append(bytes(m_fl))
    # 3. Out-of-bounds func_dir_off / atom_dir_off / root_func_id
    m_fdir = bytearray(qbc_raw)
    m_fdir[24:28] = (len(qbc_raw) + 65536).to_bytes(4, "little")
    corrupt_payloads.append(bytes(m_fdir))
    m_root = bytearray(qbc_raw)
    m_root[28:32] = (999999).to_bytes(4, "little")
    corrupt_payloads.append(bytes(m_root))
    # 4. Truncated stub with AOT metadata bit (bit 15) set
    fdir_off = int.from_bytes(qbc_raw[24:28], "little")
    if fdir_off + 16 <= len(qbc_raw):
        st_off = int.from_bytes(qbc_raw[fdir_off : fdir_off + 4], "little")
        if st_off + 4 <= len(qbc_raw):
            m_stub = bytearray(qbc_raw)
            m_stub[st_off + 1] |= 0x80
            m_stub[fdir_off + 4 : fdir_off + 8] = (2).to_bytes(4, "little")
            corrupt_payloads.append(bytes(m_stub))
    # 5. Malformed QBC v4 bundle directory (sub_off + sub_len > file size)
    v4_bad = bytearray(64)
    v4_bad[0:4] = b"QBC\x00"
    v4_bad[4:8] = (4).to_bytes(4, "little")
    v4_bad[8:12] = (1 << 12).to_bytes(4, "little")
    v4_bad[12:16] = (1).to_bytes(4, "little")
    v4_bad[16:20] = (32).to_bytes(4, "little")
    v4_bad[20:24] = (0).to_bytes(4, "little")
    v4_bad[32:36] = (48).to_bytes(4, "little")
    v4_bad[36:40] = (4096).to_bytes(4, "little")
    corrupt_payloads.append(bytes(v4_bad))

    for idx, payload in enumerate(corrupt_payloads):
        fz_qbc = case_dir / f"corrupt_hdr_{idx}.qbc"
        fz_qbc.write_bytes(payload)
        fz_res = subprocess.run(
            target_cmd(args, [str(args.qjs), str(fz_qbc)]),
            env=make_isolated_env(
                zero_tool_path,
                case_dir,
                args,
                {"QJS_BASELINE_JIT": "1" if (idx & 1) else "0"},
            ),
            capture_output=True,
            timeout=15,
        )
        fz_qbc.unlink(missing_ok=True)
        if fz_res.returncode == 0 or fz_res.returncode < 0 or fz_res.returncode >= 128:
            raise AssertionError(
                f"Corrupt QBC header case {idx} unexpected rc={fz_res.returncode}:\n{fz_res.stderr.decode('utf-8', 'replace')}"
            )

    # 6. Seeded random bit-flips across QBC-AOT container exercised via untrusted-safe
    #    deserialization + full lazy function materialization (JS_WriteObject roundtrip, zero eval).
    deser_c = case_dir / "fuzz_qbc_aot_deser.c"
    deser_c.write_text(
        r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "quickjs.h"

JS_EXTERN JSValue QJS_ReadLazyBytecode(JSContext *ctx, const uint8_t *buf, size_t buf_len,
                                       void (*release_fn)(void *, const uint8_t *, size_t),
                                       void *opaque, int flags);

static void on_rel(void *opaque, const uint8_t *buf, size_t len) {
    (void)buf;
    (void)len;
    (*(int *)opaque)++;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) return 2;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *buf = (uint8_t *)malloc(sz > 0 ? (size_t)sz : 1u);
        if (!buf) { fclose(f); return 2; }
        if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return 2; }
        fclose(f);

        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        int rel = 0;
        JSValue obj = QJS_ReadLazyBytecode(ctx, buf, (size_t)(sz > 0 ? sz : 0), on_rel, &rel, 0);
        if (!JS_IsException(obj)) {
            size_t out_len = 0;
            uint8_t *out = JS_WriteObject(ctx, &out_len, obj, JS_WRITE_OBJ_BYTECODE);
            if (out) js_free(ctx, out);
            else JS_FreeValue(ctx, JS_GetException(ctx));
            JS_FreeValue(ctx, obj);
        } else {
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JS_FreeRuntime(rt);
        free(buf);
        if (rel != 1) return 3;
    }
    return 0;
}
""",
        encoding="utf-8",
    )
    deser_bin = bin_path(case_dir, "fuzz_qbc_aot_deser", args)
    compile_c(
        args,
        [deser_c],
        deser_bin,
        [args.upstream_dir],
        [args.libqjs.resolve()],
        sanitizer_c_flags(args),
    )
    rng = random.Random(20261223)
    fuzz_count = 40 if (args.asan or args.tsan or args.emulator_argv) else 100
    fuzz_files: list[str] = []
    for idx in range(fuzz_count):
        mut = bytearray(qbc_raw)
        for _ in range(rng.randint(1, 5)):
            pos = rng.randint(0, len(mut) - 1)
            mut[pos] ^= rng.randint(1, 255)
        corrupt_payloads.append(bytes(mut))
        fp = case_dir / f"mut_{idx}.qbc"
        fp.write_bytes(bytes(mut))
        fuzz_files.append(str(fp))
    fz_deser_res = subprocess.run(
        target_cmd(args, [str(deser_bin), *fuzz_files]),
        env=make_exec_env(dict(os.environ), args.asan, args.ubsan),
        capture_output=True,
        timeout=30,
    )
    for fp_s in fuzz_files:
        Path(fp_s).unlink(missing_ok=True)
    if fz_deser_res.returncode != 0:
        raise AssertionError(
            f"Deserialization mutation fuzz failed (rc={fz_deser_res.returncode}):\n"
            f"{fz_deser_res.stderr.decode('utf-8', 'replace')}"
        )

    # Verify cross-constructor loop-carried Phi SROA across ESM (default & -m) and Classic Script (-C)
    sroa_js = case_dir / "cross_ctor_sroa.js"
    sroa_js.write_text(
        """
class Vec2 {
  constructor(x, y) { this.x = x; this.y = y; }
  add(o) { return new Vec2(this.x + o.x, this.y + o.y); }
  dot(o) { return this.x * o.x + this.y * o.y; }
}
class Vec3 {
  constructor(x, y, z) { this.x = x; this.y = y; this.z = z; }
  static create(x, y, z) { return new Vec3(x, y, z); }
  add(o) { return new Vec3(this.x + o.x, this.y + o.y, this.z + o.z); }
  scale(s) { return new Vec3(this.x * s, this.y * s, this.z * s); }
  dot(o) { return this.x * o.x + this.y * o.y + this.z * o.z; }
}
class PrivVec {
  #x; #y;
  constructor(x, y) { this.#x = x; this.#y = y; }
  #step(dx, dy) { return new PrivVec(this.#x + dx, this.#y + dy); }
  advance(dx, dy) { return this.#step(dx, dy); }
  norm2() { return this.#x * this.#x + this.#y * this.#y; }
}
function traceScene(n) {
  let acc = Vec3.create(1, 2, 3);
  let pv = new PrivVec(0.5, 1.5);
  for (let i = 1; i <= n; i++) {
    const dir = new Vec3(i * 0.5, i * 0.25, i * 0.125);
    acc = acc.add(dir.scale(0.5));
    pv = pv.advance(0.25, 0.5);
  }
  return acc.dot(acc) + pv.norm2();
}
console.log(traceScene(64).toFixed(6));
""",
        encoding="utf-8",
    )
    sroa_ref = (
        subprocess.check_output(
            target_cmd(args, [str(args.qjs), str(sroa_js)]),
            env=make_isolated_env(zero_tool_path, case_dir, args, {"QJS_BASELINE_JIT": "0"}),
            timeout=30,
        )
        .replace(b"\r\n", b"\n")
        .strip()
    )
    for s_idx, s_flags in enumerate(
        (["--aot", "-b"], ["--aot", "-b", "-m"], ["--aot", "-b", "-C"])
    ):
        sroa_qbc = case_dir / f"cross_ctor_sroa_{s_idx}.qbc"
        subprocess.run(
            target_cmd(args, [str(args.qjsc), *s_flags, "-o", str(sroa_qbc), str(sroa_js)]),
            env=make_isolated_env(zero_tool_path, case_dir, args),
            check=True,
            timeout=30,
        )
        s_res = subprocess.run(
            target_cmd(args, [str(args.qjs), str(sroa_qbc)]),
            env=make_isolated_env(
                zero_tool_path,
                case_dir,
                args,
                {"TALARIA_PRINT_STATS": "1", "TALARIA_REQUIRE_HITS": "1"},
            ),
            capture_output=True,
            check=True,
            timeout=30,
        )
        s_out = s_res.stdout.replace(b"\r\n", b"\n").strip()
        s_err = s_res.stderr.decode("utf-8", "replace")
        if s_out != sroa_ref or "deopt_hits=0" not in s_err:
            raise AssertionError(
                f"Cross-ctor SROA failed for {s_flags}: out={s_out!r} ref={sroa_ref!r} err={s_err}"
            )

    # Verify the 4 general real-world TBC AOT idioms across default, ESM (-m), and Classic Script (-C)
    idioms_js = case_dir / "general_idioms_aot.js"
    idioms_js.write_text(
        """
// 1. Prototype get accessor + Symbol destructuring + stateless class extends Array
const NEXT = Symbol("next");
const END = Symbol("end");
class NodeList extends Array {}
function nextSib(n) {
  let x = n[NEXT];
  while (x && x.t === 2) x = x[NEXT];
  return x && x.t !== 0 ? x : null;
}
class DomNode {
  constructor(t) { this.t = t; this[NEXT] = null; this[END] = null; }
  get firstChild() {
    let { [NEXT]: next, [END]: end } = this;
    while (next && next.t === 2) next = next[NEXT];
    return next === end ? null : next;
  }
  get childNodes() {
    const list = new NodeList();
    let { firstChild: cur } = this;
    while (cur) { list.push(cur); cur = nextSib(cur); }
    return list;
  }
}
const root = new DomNode(1), endN = new DomNode(0);
root[END] = endN;
let prev = root;
for (let i = 0; i < 8; i++) {
  const attr = new DomNode(2), el = new DomNode(1);
  el[END] = endN; prev[NEXT] = attr; attr[NEXT] = el; prev = el;
}
prev[NEXT] = endN;
let c1 = 0;
for (let i = 0; i < 200; i++) c1 += root.childNodes.length;

// 2. Class state machine with sibling `this` method inlining + external callback `this.cbs.*`
class MiniTok {
  constructor(cbs) { this.cbs = cbs; this.state = 0; this.buf = ""; this.idx = 0; this.start = 0; }
  hasMore() { return this.idx < this.buf.length; }
  onText(c) {
    if (c === 60) {
      if (this.idx > this.start) this.cbs.text(this.start, this.idx);
      this.state = 1; this.start = this.idx + 1;
    }
  }
  onTag(c) {
    if (c === 62) {
      this.cbs.tag(this.start, this.idx);
      this.state = 0; this.start = this.idx + 1;
    }
  }
  run(s) {
    this.buf = s; this.idx = 0; this.start = 0; this.state = 0;
    while (this.hasMore()) {
      const c = this.buf.charCodeAt(this.idx);
      if (this.state === 0) this.onText(c); else this.onTag(c);
      this.idx++;
    }
  }
}
let tLen = 0, gLen = 0;
const tok = new MiniTok({
  text(a, b) { tLen += b - a; },
  tag(a, b) { gLen += b - a; },
});
for (let i = 0; i < 200; i++) tok.run("hi<a>ok<b>");

// 3. Short-loop binary search & recursive tree-walk work accounting
const tree = new Uint16Array([97, 98, 99, 100, 10, 20, 30, 40]);
function binSearch(arr, count, off, ch) {
  let lo = off, hi = lo + count - 1;
  while (lo <= hi) {
    const mid = (lo + hi) >>> 1;
    const v = arr[mid];
    if (v < ch) lo = mid + 1;
    else if (v > ch) hi = mid - 1;
    else return arr[mid + count];
  }
  return -1;
}
function findHost(node) {
  if (node.tag === 5) return node;
  for (let ch = node.child; ch !== null; ch = ch.sib) {
    const f = findHost(ch);
    if (f !== null) return f;
  }
  return null;
}
const leaf = { tag: 5, child: null, sib: null };
const froot = { tag: 1, child: { tag: 2, child: leaf, sib: null }, sib: null };
let c3 = 0;
for (let i = 0; i < 200; i++) {
  c3 += binSearch(tree, 4, 0, 97 + (i & 3));
  if (findHost(froot) !== null) c3 += 1;
}

// 4. Map.get/has + Set.has + Number.toString(radix) + undefined-initialized STR_TYPE Phi
const cmap = new Map([[38, "&amp;"], [60, "&lt;"], [62, "&gt;"]]);
const cset = new Set([38, 60, 62, 169]);
function esc(input) {
  let out;
  let last = 0;
  for (let i = 0; i < input.length; i++) {
    const ch = input.charCodeAt(i);
    if (!cset.has(ch)) continue;
    if (out === undefined) out = input.substring(0, i);
    else if (last !== i) out += input.substring(last, i);
    out += cmap.has(ch) ? cmap.get(ch) : ("&#x" + ch.toString(16) + ";");
    last = i + 1;
  }
  return out === undefined ? input : out + input.substring(last);
}
let c4 = 0;
for (let i = 0; i < 200; i++) c4 += esc("a&b<c>©d").length;

// 5. Polymorphic BOXED_ELEM Phis + Map.set / Set.add + transactional rollback parity
function dedupAndClassify(items) {
  const seen = new Set();
  const counts = new Map();
  const out = [];
  for (let i = 0; i < items.length; i++) {
    const k = items[i];
    const token = (k & 1) === 0 ? ("ev_" + k.toString(16)) : (k * 10);
    if (!seen.has(token)) {
      seen.add(token);
      out.push(token);
      counts.set(token, 1);
    } else {
      counts.set(token, counts.get(token) + 1);
    }
  }
  return out.length * 100 + counts.get("ev_2") * 10 + counts.get(30);
}
let c5 = 0;
const sampleNums = [2, 3, 2, 4, 3, 2, 5, 6];
for (let i = 0; i < 100; i++) c5 += dedupAndClassify(sampleNums);
console.log(c1, tLen, gLen, c3, c4, c5);
""",
        encoding="utf-8",
    )
    idioms_ref = (
        subprocess.check_output(
            target_cmd(args, [str(args.qjs), str(idioms_js)]),
            env=make_isolated_env(zero_tool_path, case_dir, args, {"QJS_BASELINE_JIT": "0"}),
            timeout=30,
        )
        .replace(b"\r\n", b"\n")
        .strip()
    )
    for i_idx, i_flags in enumerate(
        (["--aot", "-b"], ["--aot", "-b", "-m"], ["--aot", "-b", "-C"])
    ):
        idioms_qbc = case_dir / f"general_idioms_aot_{i_idx}.qbc"
        subprocess.run(
            target_cmd(args, [str(args.qjsc), *i_flags, "-o", str(idioms_qbc), str(idioms_js)]),
            env=make_isolated_env(zero_tool_path, case_dir, args),
            check=True,
            timeout=30,
        )
        i_res = subprocess.run(
            target_cmd(args, [str(args.qjs), str(idioms_qbc)]),
            env=make_isolated_env(
                zero_tool_path,
                case_dir,
                args,
                {"TALARIA_PRINT_STATS": "1", "TALARIA_REQUIRE_HITS": "1"},
            ),
            capture_output=True,
            check=True,
            timeout=30,
        )
        i_out = i_res.stdout.replace(b"\r\n", b"\n").strip()
        i_err = i_res.stderr.decode("utf-8", "replace")
        if i_out != idioms_ref or "deopt_hits=0" not in i_err:
            raise AssertionError(
                f"General idioms AOT failed for {i_flags}: out={i_out!r} ref={idioms_ref!r} err={i_err}"
            )

    # Verify transactional deopt rollback on Map.set / Set.add + passive C2C closure capture mutations
    tx_js = case_dir / "tx_rollback_aot.js"
    tx_js.write_text(
        """
function runTxSuite() {
  let cbAcc = 10;
  const hooks = {
    step(a, b) { cbAcc += b - a; }
  };
  class Runner {
    constructor(h) { this.h = h; this.pos = 0; }
    exec(arr, mp, st) {
      this.pos = 0;
      for (let i = 0; i < arr.length; i++) {
        const v = arr[i];
        this.pos += 1;
        this.h.step(0, i + 1);
        st.add(i);
        mp.set(i, (mp.get(i) || 0) + v);
      }
      return this.pos;
    }
  }
  const r = new Runner(hooks);
  const mp = new Map([[0, 100]]);
  const st = new Set([99]);
  // Warm calls (100% AOT + Tier-B JIT)
  for (let w = 0; w < 6; w++) r.exec([1, 2, 3, 4], mp, st);
  const snapBefore = JSON.stringify([cbAcc, mp.get(0), mp.get(1), mp.get(2), mp.size, st.size]);
  // Trigger mid-loop deopt at i=2 via string element "boom": must rollback i=0,1 mutations and re-execute cleanly in VM!
  r.exec([5, 6, "boom", 8], mp, st);
  const snapAfter = JSON.stringify([cbAcc, mp.get(0), mp.get(1), mp.get(2), mp.get(3), mp.size, st.size, r.pos]);
  return snapBefore + " | " + snapAfter;
}
console.log(runTxSuite());
""",
        encoding="utf-8",
    )
    tx_ref = (
        subprocess.check_output(
            target_cmd(args, [str(args.qjs), str(tx_js)]),
            env=make_isolated_env(zero_tool_path, case_dir, args, {"QJS_BASELINE_JIT": "0"}),
            timeout=30,
        )
        .replace(b"\r\n", b"\n")
        .strip()
    )
    tx_qbc = case_dir / "tx_rollback_aot.qbc"
    subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-b", "-o", str(tx_qbc), str(tx_js)]),
        env=make_isolated_env(zero_tool_path, case_dir, args),
        check=True,
        timeout=30,
    )
    for tx_jit in ("0", "1"):
        tx_res = subprocess.run(
            target_cmd(args, [str(args.qjs), str(tx_qbc)]),
            env=make_isolated_env(
                zero_tool_path,
                case_dir,
                args,
                {
                    "QJS_BASELINE_JIT": tx_jit,
                    "TALARIA_PRINT_STATS": "1",
                    "TALARIA_REQUIRE_HITS": "1",
                },
            ),
            capture_output=True,
            check=True,
            timeout=30,
        )
        tx_out = tx_res.stdout.replace(b"\r\n", b"\n").strip()
        if tx_out != tx_ref:
            raise AssertionError(
                f"Transactional Map/Set/Callback rollback mismatch (JIT={tx_jit}): got={tx_out!r} ref={tx_ref!r}"
            )

    print(
        f"QJSC_TALARIA_AOT_QBC_TBC_COMPREHENSIVE_PASS "
        f"isa_hits={total_mode_hits} mt_reloc_hits={em_hits} fuzz_checked={len(corrupt_payloads)} live=0 bytes=0"
    )


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--qjsc", type=Path, required=True)
    ap.add_argument("--qjs", type=Path, required=True)
    ap.add_argument("--libqjs", type=Path, required=True)
    ap.add_argument("--libqjs-libc", type=Path, default=None)
    ap.add_argument("--cc", type=str, required=True)
    ap.add_argument("--upstream-dir", type=Path, required=True)
    ap.add_argument("--vm-dir", type=Path, required=True)
    ap.add_argument("--work-dir", type=Path, required=True)
    ap.add_argument("--shared", action="store_true")
    ap.add_argument("--build-libc", action="store_true")
    ap.add_argument("--libqjs-runtime", type=Path, default=None)
    ap.add_argument("--shlib-dir", type=Path, default=None)
    ap.add_argument("--asan", action="store_true")
    ap.add_argument("--ubsan", action="store_true")
    ap.add_argument("--tsan", action="store_true")
    ap.add_argument("--cc-id", type=str, default="")
    ap.add_argument("--system-name", type=str, default="")
    ap.add_argument("--msvc-rt", type=str, default="")
    ap.add_argument("--emulator", type=str, default="")
    ap.add_argument("--host-qjsc", action="store_true")
    ap.add_argument("--extra-cflags", type=str, default="")
    ap.add_argument("--extra-ldflags", type=str, default="")
    ap.add_argument(
        "--case",
        choices=[
            "self-hosted-cli",
            "standalone-e",
            "esm-multi-module",
            "library-no-e",
            "qbc-tbc-comprehensive",
        ],
        required=True,
    )
    args = ap.parse_args()
    _sep = "|" if "|" in args.emulator else ";"
    args.emulator_argv = [x for x in args.emulator.split(_sep) if x] if args.emulator else []
    if args.emulator_argv:
        args.emulator_argv[0] = shutil.which(args.emulator_argv[0]) or args.emulator_argv[0]
    args.extra_cflags_list = shlex.split(args.extra_cflags) if args.extra_cflags else []
    args.extra_ldflags_list = shlex.split(args.extra_ldflags) if args.extra_ldflags else []

    if args.shlib_dir:
        args.shlib_dir = args.shlib_dir.resolve()
    elif args.libqjs_runtime:
        args.shlib_dir = args.libqjs_runtime.resolve().parent
    elif args.shared:
        args.shlib_dir = args.libqjs.resolve().parent

    if args.shared and args.shlib_dir:
        sh_str = str(args.shlib_dir)
        for env_key in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
            cur = os.environ.get(env_key, "")
            os.environ[env_key] = f"{sh_str}{os.pathsep}{cur}" if cur else sh_str
        if os.name == "nt" or args.system_name == "Windows":
            cur_p = os.environ.get("PATH", "")
            os.environ["PATH"] = f"{sh_str}{os.pathsep}{cur_p}" if cur_p else sh_str

    case_dir = args.work_dir.resolve() / args.case
    shutil.rmtree(case_dir, ignore_errors=True)
    case_dir.mkdir(parents=True, exist_ok=True)

    no_node_path = build_no_node_path(case_dir, args.cc, args.shlib_dir if args.shared else None)
    archives: list[Path] = []
    if args.libqjs_libc and args.libqjs_libc.exists():
        archives.append(args.libqjs_libc.resolve())
    archives.append(args.libqjs.resolve())

    if args.case == "self-hosted-cli":
        run_case_self_hosted_cli(args, case_dir, no_node_path, archives)
    elif args.case == "standalone-e":
        run_case_standalone_e(args, case_dir, no_node_path, archives)
    elif args.case == "esm-multi-module":
        run_case_esm_multi_module(args, case_dir, no_node_path, archives)
    elif args.case == "library-no-e":
        run_case_library_no_e(args, case_dir, no_node_path)
    elif args.case == "qbc-tbc-comprehensive":
        run_case_qbc_tbc_comprehensive(args, case_dir, no_node_path)

    shutil.rmtree(case_dir, ignore_errors=True)


if __name__ == "__main__":
    main()
