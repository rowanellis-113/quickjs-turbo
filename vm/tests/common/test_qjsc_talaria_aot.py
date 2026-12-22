#!/usr/bin/env python3
"""Core CLI & C-embedding unit tests for self-hosted `qjsc --aot` (analogous to tjit-test-unit).

Cases:
  1. self-hosted-cli  : `qjsc -h`, `--aot -b` rejection, zero-Node PATH self-hosted execution, shared exports.
  2. standalone-e     : Single-file `qjsc --aot -e` compilation & 3-way parity (TJIT+AOT, TVM+AOT, AOT-off).
  3. esm-multi-module : Multi-file ES module diamond `import` graph + `qjs:std` C module (`-e -m -s`).
  4. library-no-e     : Embeddable `OUTPUT_C` library mode without `-e` (`-p/-N`, dual-JSRuntime `live=0`).
"""

import argparse
import json
import os
from pathlib import Path
import re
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
    return make_exec_env(base, args.asan, args.ubsan)


def make_exec_env(base_env: dict[str, str], asan: bool, ubsan: bool) -> dict[str, str]:
    env = dict(base_env)
    if asan:
        prev = env.get("ASAN_OPTIONS", "")
        opts = "detect_stack_use_after_return=0:detect_leaks=1:halt_on_error=1:allocator_may_return_null=1"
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


def target_cmd(args, cmd: list[str]) -> list[str]:
    if args.emulator_argv:
        return [*args.emulator_argv, *cmd]
    return cmd


def bin_path(case_dir: Path, stem: str, args) -> Path:
    sfx = ".exe" if (args.system_name == "Windows" or os.name == "nt") else ""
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
        else:
            sys_libs = ["-lm", "-lpthread", "-ldl"]
            if args.shared and args.shlib_dir:
                sys_libs.append(f"-Wl,-rpath,{args.shlib_dir}")
        cmd = [
            args.cc,
            "-O2",
            "-std=gnu11",
            *plat_defs,
            *warn_flags,
            "-Werror",
            *[f"-I{inc}" for inc in includes],
            *[str(s) for s in sources],
            *[str(a) for a in archives if a and a.exists()],
            *sys_libs,
            *(extra_flags or []),
            "-o",
            str(out_bin),
        ]
    res = subprocess.run(cmd, cwd=out_bin.parent, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"C compilation failed ({' '.join(cmd)}):\n{res.stderr}\n{res.stdout}")


REQUIRED_TLR_EXPORTS = (
    "JS_TalariaRegisterTableRT",
    "JS_TalariaSetDefaultTable",
    "JS_TalariaRegisterKernels",
    "JS_TalariaPollInterrupt",
    "JS_TalariaDefaultArrayIterOk",
    "JS_TalariaGetComparatorId",
    "JS_TalariaGetStringHeaderSize",
)

PRIVATE_TLR_INTERNALS = (
    "tlr_invoke_bytecode_kernel",
    "tlr_unbind_bytecode",
    "tlr_on_free_runtime",
    "tlr_bind_or_stash_bytecode",
)


def verify_shared_tlr_api_exports(args, case_dir: Path) -> None:
    """Verifies TLR_API dynamic symbol exports & hidden internal symbol isolation under BUILD_SHARED_LIBS=ON."""
    rt_lib = (args.libqjs_runtime or args.libqjs).resolve()
    if not rt_lib.is_file():
        raise AssertionError(f"Expected shared library runtime artifact at {rt_lib}")

    # 1. Static ELF .dynsym check via readelf when targeting Linux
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
            missing = [s for s in REQUIRED_TLR_EXPORTS if s not in exported_global_funcs]
            if missing:
                raise AssertionError(
                    f"Missing TLR_API FUNC GLOBAL DEFAULT exports in {rt_lib.name} .dynsym: {missing}"
                )
            leaked = [s for s in PRIVATE_TLR_INTERNALS if s in all_dynsyms]
            if leaked:
                raise AssertionError(
                    f"Private Talaria symbols leaked into {rt_lib.name} .dynsym: {leaked}"
                )

    # 2. Target-native C probe: verifies both JS_EXTERN compile-time import linkage (PLT / __declspec(dllimport))
    #    and runtime dynamic symbol resolution (dlopen+dlsym / Win32 module export table) across all 7 TLR_API APIs.
    probe_c = case_dir / "tlr_shlib_export_probe.c"
    req_c_items = ",\n    ".join(f'"{s}"' for s in REQUIRED_TLR_EXPORTS)
    priv_c_items = ",\n    ".join(f'"{s}"' for s in PRIVATE_TLR_INTERNALS)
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

JS_EXTERN void JS_TalariaRegisterTableRT(JSRuntime *rt, const void *table);
JS_EXTERN void JS_TalariaSetDefaultTable(const void *table);
JS_EXTERN void JS_TalariaRegisterKernels(const void *table, uint32_t count);
JS_EXTERN int JS_TalariaPollInterrupt(JSContext *ctx);
JS_EXTERN int JS_TalariaDefaultArrayIterOk(JSContext *ctx);
JS_EXTERN int32_t JS_TalariaGetComparatorId(const void *bc_ptr);
JS_EXTERN uint32_t JS_TalariaGetStringHeaderSize(void);

static const char *const kRequiredExports[] = {{
    {req_c_items}
}};

static const char *const kPrivateInternals[] = {{
    {priv_c_items}
}};

int main(int argc, char **argv)
{{
    if (argc < 2) {{
        fprintf(stderr, "usage: tlr_shlib_export_probe <shared-lib-path>\\n");
        return 2;
    }}

    /* A. Direct JS_EXTERN compile-time import call verification across all 7 TLR_API symbols */
    uint32_t hdr_direct = JS_TalariaGetStringHeaderSize();
    assert(hdr_direct >= 16u && hdr_direct <= 64u);
    assert(JS_TalariaGetComparatorId(NULL) == 0);
    assert(JS_TalariaPollInterrupt(NULL) == 0);
    assert(JS_TalariaDefaultArrayIterOk(NULL) == 0);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JS_TalariaSetDefaultTable(NULL);
    JS_TalariaRegisterKernels(NULL, 0u);
    JS_TalariaRegisterTableRT(rt, NULL);
    JS_FreeRuntime(rt);

    /* B. Dynamic loader export table verification */
#ifdef _WIN32
    HMODULE h = LoadLibraryA(argv[1]);
    if (!h) {{
        fprintf(stderr, "LoadLibraryA failed for %s (err=%lu)\\n", argv[1], (unsigned long)GetLastError());
        return 1;
    }}
    for (size_t i = 0; i < sizeof(kRequiredExports) / sizeof(kRequiredExports[0]); i++) {{
        FARPROC sym = GetProcAddress(h, kRequiredExports[i]);
        if (!sym) {{
            fprintf(stderr, "Missing DLL export: %s\\n", kRequiredExports[i]);
            return 1;
        }}
    }}
    for (size_t i = 0; i < sizeof(kPrivateInternals) / sizeof(kPrivateInternals[0]); i++) {{
        FARPROC leak = GetProcAddress(h, kPrivateInternals[i]);
        if (leak != NULL) {{
            fprintf(stderr, "Leaked private symbol in DLL export table: %s\\n", kPrivateInternals[i]);
            return 1;
        }}
    }}
    uint32_t (*fn_hdr)(void) = (uint32_t (*)(void))(uintptr_t)GetProcAddress(h, "JS_TalariaGetStringHeaderSize");
    assert(fn_hdr != NULL && fn_hdr() == hdr_direct);
    FreeLibrary(h);
#else
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) {{
        fprintf(stderr, "dlopen failed for %s: %s\\n", argv[1], dlerror());
        return 1;
    }}
    for (size_t i = 0; i < sizeof(kRequiredExports) / sizeof(kRequiredExports[0]); i++) {{
        (void)dlerror();
        void *sym = dlsym(h, kRequiredExports[i]);
        const char *err = dlerror();
        if (!sym || err != NULL) {{
            fprintf(stderr, "Missing DSO export %s: %s\\n", kRequiredExports[i], err ? err : "NULL");
            return 1;
        }}
    }}
    for (size_t i = 0; i < sizeof(kPrivateInternals) / sizeof(kPrivateInternals[0]); i++) {{
        void *leak = dlsym(h, kPrivateInternals[i]);
        if (leak != NULL) {{
            fprintf(stderr, "Leaked private symbol in DSO export table: %s\\n", kPrivateInternals[i]);
            return 1;
        }}
    }}
    uint32_t (*fn_hdr)(void) = NULL;
    *(void **)(&fn_hdr) = dlsym(h, "JS_TalariaGetStringHeaderSize");
    assert(fn_hdr != NULL && fn_hdr() == hdr_direct);
    dlclose(h);
#endif

    printf("TLR_SHARED_EXPORTS_OK exported=7 hidden_private=4 str_hdr=%u\\n", (unsigned)hdr_direct);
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
    if "TLR_SHARED_EXPORTS_OK exported=7 hidden_private=4" not in probe_res.stdout:
        raise AssertionError(
            f"Unexpected TLR_API export probe output:\n{probe_res.stdout}\n{probe_res.stderr}"
        )


def run_case_self_hosted_cli(args, case_dir: Path, no_node_path: str, archives: list[Path]) -> None:
    # 0. When BUILD_SHARED_LIBS=ON, verify all 7 TLR_API dynamic symbol exports & hidden symbol isolation
    if args.shared:
        verify_shared_tlr_api_exports(args, case_dir)
    # 1. `qjsc -h` advertises `--aot`
    h_res = subprocess.run(target_cmd(args, [str(args.qjsc), "-h"]), capture_output=True, text=True)
    if "--aot" not in h_res.stdout:
        raise AssertionError(f"Expected `--aot` in `qjsc -h` output, got:\n{h_res.stdout}")

    # 2. `qjsc --aot -b` is rejected cleanly
    js_small = case_dir / "tiny.js"
    js_small.write_text('console.log("TINY_OK", 19 + 23);\n', encoding="utf-8")
    bad_res = subprocess.run(
        target_cmd(
            args, [str(args.qjsc), "--aot", "-b", "-o", str(case_dir / "bad.qbc"), str(js_small)]
        ),
        env=make_isolated_env(no_node_path, case_dir, args),
        capture_output=True,
        text=True,
    )
    if bad_res.returncode == 0 or "cannot be combined with -b" not in bad_res.stderr:
        raise AssertionError(
            f"Expected `--aot -b` failure, got rc={bad_res.returncode} stderr={bad_res.stderr}"
        )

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

    # 4. Self-hosted execution with `TALARIA_PRINT_STATS=2` under zero-Node PATH hits self-AOT C kernels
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
    self_res = subprocess.run(
        target_cmd(args, [str(args.qjsc), "--aot", "-e", "-o", str(probe_c), str(hot_js)]),
        env=make_isolated_env(no_node_path, case_dir, args, {"TALARIA_PRINT_STATS": "2"}),
        capture_output=True,
        text=True,
        check=True,
    )
    stats = parse_stats(self_res.stderr)
    if "talaria_self_init" not in stats or stats["talaria_self_init"][0] <= 0:
        raise AssertionError(
            f"Expected self-hosted talaria_self_init aot_hits > 0, got stderr:\n{self_res.stderr}"
        )
    self_hits = stats["talaria_self_init"][0]
    sh_tag = " shared_tlr_exports=7" if args.shared else ""
    print(f"QJSC_TALARIA_AOT_SELF_HOSTED_CLI_PASS self_aot_hits={self_hits}{sh_tag}")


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
    if "__wrap_" in c_src:
        raise AssertionError("Generated C must not rely on linker --wrap hooks")

    out_bin = bin_path(case_dir, "standalone_suite_bin", args)
    compile_c(args, [out_c], out_bin, [args.upstream_dir], archives, sanitizer_c_flags(args))

    ref_out = subprocess.check_output(
        target_cmd(args, [str(args.qjs), str(workload), "alpha", "beta"]), text=True
    ).strip()

    # 1. TJIT + Zero-Frame AOT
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
    hits_tjit = parse_stats(res_tjit.stderr).get("qjsc_talaria_init", (0, 0))[0]
    if hits_tjit < 50:
        raise AssertionError(
            f"Expected TJIT+AOT aot_hits >= 50, got {hits_tjit} ({res_tjit.stderr})"
        )

    # 2. TVM + Zero-Frame AOT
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
    hits_tvm = parse_stats(res_tvm.stderr).get("qjsc_talaria_init", (0, 0))[0]
    if hits_tvm < 50:
        raise AssertionError(f"Expected TVM+AOT aot_hits >= 50, got {hits_tvm} ({res_tvm.stderr})")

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
    hits_off = parse_stats(res_off.stderr).get("qjsc_talaria_init", (0, 0))[0]
    if hits_off != 0:
        raise AssertionError(f"Expected 0 aot_hits when TALARIA_DISABLE_AOT=1, got {hits_off}")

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
        target_cmd(args, [str(args.qjs), "-m", "entry.mjs"]), cwd=case_dir, text=True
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
    hits = parse_stats(run_res.stderr).get("qjsc_talaria_init", (0, 0))[0]
    if hits < 150:
        raise AssertionError(
            f"Expected cross-module ESM aot_hits >= 150, got {hits} ({run_res.stderr})"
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
    if "void mypkg_talaria_init(JSContext *ctx)" not in lib_c_txt:
        raise AssertionError("Expected prefix-scoped `mypkg_talaria_init` in OUTPUT_C file")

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
extern void mypkg_talaria_init(JSContext *ctx);

static void eval_bc(JSContext *ctx)
{
    JSValue obj = JS_ReadObject(ctx, mypkg_kernels_bc, mypkg_kernels_bc_size, JS_READ_OBJ_BYTECODE);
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
    /* Phase 1: Zero-host-change auto-bind via constructor default table */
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

    /* Phase 2: Two concurrent runtimes with explicit mypkg_talaria_init & staggered teardown */
    Allocator allocA, allocB;
    memset(&allocA, 0, sizeof(allocA));
    memset(&allocB, 0, sizeof(allocB));
    JSRuntime *rtA = JS_NewRuntime2(&functions, &allocA);
    JSRuntime *rtB = JS_NewRuntime2(&functions, &allocB);
    assert(rtA && rtB);
    JSContext *ctxA = JS_NewContext(rtA);
    JSContext *ctxB = JS_NewContext(rtB);
    assert(ctxA && ctxB);
    mypkg_talaria_init(ctxA);
    mypkg_talaria_init(ctxB);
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

    /* rtB must keep running AOT kernels cleanly after rtA is freed */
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
    hits, deopts = parse_stats(res.stderr).get("mypkg_talaria_init", (0, 0))
    if hits < 150 or deopts != 0:
        raise AssertionError(
            f"Expected hits >= 150 & deopts == 0, got hits={hits} deopts={deopts}\n{res.stderr}"
        )
    if "live=0 bytes=0" not in res.stdout:
        raise AssertionError(f"Expected live=0 bytes=0 in stdout:\n{res.stdout}")

    print(f"QJSC_TALARIA_AOT_LIBRARY_NO_E_PASS aot_hits={hits} live=0 bytes=0")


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
    ap.add_argument(
        "--case",
        choices=["self-hosted-cli", "standalone-e", "esm-multi-module", "library-no-e"],
        required=True,
    )
    args = ap.parse_args()
    _sep = "|" if "|" in args.emulator else ";"
    args.emulator_argv = [x for x in args.emulator.split(_sep) if x] if args.emulator else []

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

    shutil.rmtree(case_dir, ignore_errors=True)


if __name__ == "__main__":
    main()
