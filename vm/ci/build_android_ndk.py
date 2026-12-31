#!/usr/bin/env python3
"""Build, package, and verify QuickJS-Turbo Android NDK multi-ABI SDKs.

64-bit arm64-v8a and x86_64 select the native ANDROID_ARM64 and ANDROID_X86_64
register-frame ASM VMs (with optional three-tier QJS_BASELINE_JIT TJIT+RJIT)
under QJS_FRAME_BACKEND=AUTO (for static qjs without sanitizers); 32-bit
armeabi-v7a and x86 automatically select PORTABLE C with the full Turbo overlay
(Property IC, Hybrid GC, Coroutine Segments, Portable RegExp, Realm Isolation,
Hard Unwind, and optional Debugger/CDP).
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys

ABI_METADATA = {
    "arm64-v8a": {
        "expected_backend": "ANDROID_ARM64",
        "elf_machine": "AArch64",
        "is_64bit": True,
        "triple_prefix": "aarch64-linux-android",
    },
    "armeabi-v7a": {
        "expected_backend": "PORTABLE",
        "elf_machine": "ARM",
        "is_64bit": False,
        "triple_prefix": "armv7a-linux-androideabi",
    },
    "x86_64": {
        "expected_backend": "ANDROID_X86_64",
        "elf_machine": "Advanced Micro Devices X86-64",
        "is_64bit": True,
        "triple_prefix": "x86_64-linux-android",
    },
    "x86": {
        "expected_backend": "PORTABLE",
        "elf_machine": "Intel 80386",
        "is_64bit": False,
        "triple_prefix": "i686-linux-android",
    },
}

NATIVE_ANDROID_BACKENDS = frozenset({"ANDROID_ARM64", "ANDROID_X86_64"})
BACKEND_ENUM_MAP = {
    "ANDROID_ARM64": "QJS_TURBO_BACKEND_ANDROID_ARM64",
    "ANDROID_X86_64": "QJS_TURBO_BACKEND_ANDROID_X86_64",
    "PORTABLE": "QJS_TURBO_BACKEND_C_FALLBACK",
}
FORBIDDEN_X86_64_RELOC_RE = re.compile(
    r"\b(R_X86_64_TPOFF32|R_X86_64_TPOFF64|R_X86_64_GOTTPOFF|R_X86_64_32|R_X86_64_32S)\b"
)

ALLOWED_BIONIC_NEEDED = frozenset({"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so"})
FORBIDDEN_CDP_CORE_EXACT = frozenset({"socket", "listen", "bind", "setsockopt", "accept"})
FORBIDDEN_CDP_CORE_PREFIXES = (
    "pthread_",
    "cdp_server",
    "QJS_CdpStart",
    "QJS_CdpStop",
    "QJS_CdpPoll",
    "QJS_CdpWaitForAttach",
)


def run(cmd: list[str | Path], *, env: dict[str, str] | None = None, capture: bool = False) -> str:
    argv = [str(c) for c in cmd]
    print(">>>", " ".join(argv), flush=True)
    if capture:
        return subprocess.check_output(argv, env=env, text=True)
    subprocess.run(argv, env=env, check=True)
    return ""


def find_ndk(explicit: Path | None) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if (resolved / "build/cmake/android.toolchain.cmake").is_file():
            return resolved
        raise FileNotFoundError(
            f"Android NDK toolchain not found under explicit --ndk path: {resolved}"
        )
    candidates = []
    for var in ("ANDROID_NDK_HOME", "ANDROID_NDK_LATEST_HOME", "ANDROID_NDK_ROOT", "ANDROID_NDK"):
        val = os.environ.get(var)
        if val:
            candidates.append(Path(val))
    for cand in candidates:
        resolved = cand.resolve()
        if (resolved / "build/cmake/android.toolchain.cmake").is_file():
            return resolved
    raise FileNotFoundError(
        "Android NDK not found. Pass --ndk or set ANDROID_NDK_HOME / ANDROID_NDK_LATEST_HOME."
    )


def find_ndk_llvm_bin(ndk: Path) -> Path:
    prebuilt = ndk / "toolchains/llvm/prebuilt"
    host_tag = {
        ("Linux", "x86_64"): "linux-x86_64",
        ("Darwin", "x86_64"): "darwin-x86_64",
        ("Darwin", "arm64"): "darwin-x86_64",
        ("Windows", "AMD64"): "windows-x86_64",
    }.get((platform.system(), platform.machine()))
    if host_tag and (prebuilt / host_tag / "bin").is_dir():
        return prebuilt / host_tag / "bin"
    for child in sorted(prebuilt.iterdir()):
        if (child / "bin").is_dir():
            return child / "bin"
    raise FileNotFoundError(f"Cannot locate NDK LLVM prebuilt bin under {prebuilt}")


def _qemu_for_abi(abi: str) -> str:
    if abi == "arm64-v8a":
        qemu = shutil.which("qemu-aarch64") or shutil.which("qemu-aarch64-static")
        if not qemu:
            raise FileNotFoundError("qemu-aarch64 is required for arm64-v8a --verify-qemu")
        return qemu
    if abi == "x86_64":
        qemu = shutil.which("qemu-x86_64") or shutil.which("qemu-x86_64-static")
        if not qemu:
            raise FileNotFoundError("qemu-x86_64 is required for x86_64 --verify-qemu")
        return qemu
    raise ValueError(f"--verify-qemu unsupported for ABI: {abi}")


def _clang_for_abi(llvm_bin: Path, abi: str, api: int) -> Path:
    prefix = ABI_METADATA[abi]["triple_prefix"]
    suffix = ".cmd" if os.name == "nt" else ""
    return llvm_bin / f"{prefix}{api}-clang{suffix}"


def verify_elf_image(
    llvm_bin: Path,
    image: Path,
    abi: str,
    *,
    expect_16kb: bool = True,
    require_bionic_only: bool = True,
    is_shared_lib: bool = False,
) -> None:
    meta = ABI_METADATA[abi]
    readelf = llvm_bin / ("llvm-readelf.exe" if os.name == "nt" else "llvm-readelf")

    hdr = run([readelf, "-h", image], capture=True)
    if meta["elf_machine"] not in hdr:
        raise RuntimeError(f"Unexpected ELF machine in {image} for {abi}:\n{hdr}")

    phdrs = run([readelf, "-lW", image], capture=True)
    load_aligns = []
    tls_aligns = []
    for line in phdrs.splitlines():
        stripped = line.strip()
        if stripped.startswith("LOAD"):
            load_aligns.append(int(stripped.split()[-1], 0))
        elif stripped.startswith("TLS"):
            tls_aligns.append(int(stripped.split()[-1], 0))
    if not load_aligns:
        raise RuntimeError(f"No PT_LOAD segments found in {image}")
    if expect_16kb and meta["is_64bit"]:
        bad_align = [hex(a) for a in load_aligns if a < 0x4000 or (a % 0x4000) != 0]
        if bad_align:
            raise RuntimeError(
                f"Expected 16 KB (0x4000) PT_LOAD alignment in {image}, got {[hex(a) for a in load_aligns]}"
            )
    # Bionic enforces >= 64 B static TLS alignment for main ARM64 executables and >= 8 B
    # for main x86_64 executables (not DSOs); standalone x86_64 binaries without libqjs.a
    # TLS references carry Bionic's native 8 B PT_TLS alignment.
    if meta["is_64bit"] and not is_shared_lib and tls_aligns:
        min_tls_align = 0x40 if abi == "arm64-v8a" else 0x8
        if any(a < min_tls_align for a in tls_aligns):
            raise RuntimeError(
                f"{abi} Bionic executable requires PT_TLS alignment >= {min_tls_align} in {image}, got {tls_aligns}"
            )

    dyn = run([readelf, "-dW", image], capture=True)
    if "TEXTREL" in dyn:
        raise RuntimeError(f"Forbidden TEXTREL found in {image}")
    if require_bionic_only:
        needed = re.findall(r"Shared library:\s+\[([^\]]+)\]", dyn)
        bad_needed = [lib for lib in needed if lib not in ALLOWED_BIONIC_NEEDED]
        if bad_needed:
            raise RuntimeError(f"Non-Bionic DT_NEEDED in {image}: {bad_needed} (all={needed})")
    print(
        f"ELF_OK {image.name}: abi={abi} machine={meta['elf_machine']} "
        f"load_align={[hex(a) for a in load_aligns]} tls_align={[hex(a) for a in tls_aligns]}"
    )


def verify_arm64_archive(llvm_bin: Path, archive: Path) -> None:
    readelf = llvm_bin / ("llvm-readelf.exe" if os.name == "nt" else "llvm-readelf")
    relocs = run([readelf, "-rW", archive], capture=True)
    if "R_AARCH64_TLSLE_" in relocs:
        raise RuntimeError(f"Forbidden local-exec TLS relocation (R_AARCH64_TLSLE_*) in {archive}")
    print(f"ARCHIVE_TLS_OK {archive.name}: 0 local-exec TLS relocations")


def find_forbidden_x86_64_relocs(readelf_output: str) -> list[str]:
    """Return sorted forbidden non-PIC or static-TLS x86-64 relocations in loadable sections."""
    bad: set[str] = set()
    in_debug_section = False
    for line in readelf_output.splitlines():
        m = re.match(r"^Relocation section '([^']+)'", line.strip())
        if m:
            sec = m.group(1)
            in_debug_section = sec.startswith(".rela.debug") or sec.startswith(".rel.debug")
            continue
        if in_debug_section:
            continue
        bad.update(FORBIDDEN_X86_64_RELOC_RE.findall(line))
    return sorted(bad)


def verify_x86_64_archive(llvm_bin: Path, archive: Path) -> None:
    readelf = llvm_bin / ("llvm-readelf.exe" if os.name == "nt" else "llvm-readelf")
    relocs = run([readelf, "-rW", archive], capture=True)
    bad_relocs = find_forbidden_x86_64_relocs(relocs)
    if bad_relocs:
        raise RuntimeError(
            f"Forbidden non-PIC / static-TLS x86_64 relocations in {archive}: {bad_relocs}"
        )
    if "__cpu_model" in relocs:
        raise RuntimeError(f"Forbidden __cpu_model symbol relocation in {archive}")
    print(f"ARCHIVE_X86_64_PIC_OK {archive.name}: 0 non-PIC/static-TLS/__cpu_model relocations")


def find_forbidden_cdp_core_symbols(nm_output: str) -> list[str]:
    """Return sorted forbidden undefined symbols from `llvm-nm -u` output."""
    bad: set[str] = set()
    for line in nm_output.splitlines():
        stripped = line.strip()
        if not stripped or stripped.endswith(":"):
            continue
        parts = stripped.split()
        if len(parts) >= 2 and parts[-2] in {"U", "u", "w"}:
            sym = parts[-1].split("@", 1)[0]
        elif len(parts) == 1:
            sym = parts[0].split("@", 1)[0]
        else:
            continue
        if sym in FORBIDDEN_CDP_CORE_EXACT or any(
            sym.startswith(prefix) for prefix in FORBIDDEN_CDP_CORE_PREFIXES
        ):
            bad.add(sym)
    return sorted(bad)


def verify_cdp_core_archive(llvm_bin: Path, archive: Path) -> None:
    nm = llvm_bin / ("llvm-nm.exe" if os.name == "nt" else "llvm-nm")
    out = run([nm, "-u", archive], capture=True)
    bad = find_forbidden_cdp_core_symbols(out)
    if bad:
        raise RuntimeError(f"Forbidden transport/thread symbols in {archive}: {bad}")
    print(f"CDP_CORE_OK {archive.name}: 0 forbidden symbols")


def verify_jni_consumer(
    *,
    ndk: Path,
    llvm_bin: Path,
    vm_root: Path,
    abi: str,
    api: int,
    sdk_dir: Path,
    work_dir: Path,
    debugger: bool,
    jobs: int,
    expected_backend: str,
    backend_arg: str = "AUTO",
    baseline_jit: bool = False,
    use_subdirectory: bool = False,
    verify_qemu: bool = False,
) -> Path:
    mode = "subdir" if use_subdirectory else "installed"
    src_dir = work_dir / f"jni-consumer-src-{abi}-{mode}"
    bld_dir = work_dir / f"jni-consumer-bld-{abi}-{mode}"
    if bld_dir.exists():
        shutil.rmtree(bld_dir)
    src_dir.mkdir(parents=True, exist_ok=True)

    expect_enum = BACKEND_ENUM_MAP.get(expected_backend, "QJS_TURBO_BACKEND_C_FALLBACK")
    cdp_check = (
        """
    QJSCdpSession *cdp = QJS_CdpCreate(ctx, NULL, NULL, NULL);
    if (!cdp) {
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return -2;
    }
    QJS_CdpDestroy(cdp);
"""
        if debugger
        else ""
    )
    (src_dir / "jni_bridge.cc").write_text(
        f"""#include <cstdint>
#include "quickjs.h"
#include "quickjs-turbo.h"
#include "quickjs-turbo-debug.h"

extern "C" __attribute__((visibility("default")))
int Java_com_quickjsturbo_Bridge_smoke(void)
{{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return -1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {{ JS_FreeRuntime(rt); return -1; }}
    QJSTurboInfo info = {{}};
    info.struct_size = static_cast<uint32_t>(sizeof(info));
    if (QJS_GetTurboInfo(rt, &info) != 0 || info.backend != {expect_enum}) {{
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return -3;
    }}
    JSValue val = JS_Eval(ctx, "20 + 22", 7, "jni.js", JS_EVAL_TYPE_GLOBAL);
    int32_t out = 0;
    JS_ToInt32(ctx, &out, val);
    JS_FreeValue(ctx, val);{cdp_check}
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return out;
}}
""",
        encoding="utf-8",
        newline="\n",
    )

    if use_subdirectory:
        setup_block = f'add_subdirectory("{vm_root.as_posix()}" qjs-turbo-sub)'
    else:
        setup_block = (
            f'list(APPEND CMAKE_FIND_ROOT_PATH "{sdk_dir.as_posix()}")\n'
            "find_package(quickjs-turbo CONFIG REQUIRED)"
        )
    link_target = "quickjs-turbo::qjs-cdp-core" if debugger else "quickjs-turbo::qjs"
    (src_dir / "CMakeLists.txt").write_text(
        f"""cmake_minimum_required(VERSION 3.20)
project(qjs_android_jni_consumer LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
{setup_block}
add_library(qjs_jni_consumer SHARED jni_bridge.cc)
target_link_libraries(qjs_jni_consumer PRIVATE {link_target})
""",
        encoding="utf-8",
        newline="\n",
    )

    cmake_args = [
        "cmake",
        "-S",
        src_dir,
        "-B",
        bld_dir,
        "-G",
        "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={ndk / 'build/cmake/android.toolchain.cmake'}",
        f"-DANDROID_ABI={abi}",
        f"-DANDROID_PLATFORM=android-{api}",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DQJS_FRAME_BACKEND={backend_arg}",
    ]
    if use_subdirectory:
        cmake_args.append(f"-DQJS_DEBUGGER={'ON' if debugger else 'OFF'}")
        cmake_args.append(f"-DQJS_BASELINE_JIT={'ON' if baseline_jit else 'OFF'}")
    else:
        cmake_args.append(f"-DCMAKE_PREFIX_PATH={sdk_dir}")
    run(cmake_args)
    run(["cmake", "--build", bld_dir, "--parallel", str(jobs)])
    so_path = bld_dir / "libqjs_jni_consumer.so"
    if not so_path.is_file():
        raise FileNotFoundError(f"Expected JNI consumer shared library missing: {so_path}")
    verify_elf_image(
        llvm_bin,
        so_path,
        abi,
        expect_16kb=True,
        require_bionic_only=True,
        is_shared_lib=True,
    )
    if verify_qemu and abi in ("arm64-v8a", "x86_64") and api >= 21 and not use_subdirectory:
        qemu = _qemu_for_abi(abi)
        clang = _clang_for_abi(llvm_bin, abi, api)
        driver_c = bld_dir / "jni_smoke_driver.c"
        driver_c.write_text(
            """#include <stdio.h>
_Alignas(64) static _Thread_local unsigned char qjs_bionic_tls_pad[64];
extern int Java_com_quickjsturbo_Bridge_smoke(void);
int main(void) {
    qjs_bionic_tls_pad[0] = 1;
    int rc = Java_com_quickjsturbo_Bridge_smoke();
    printf("JNI_BRIDGE_SMOKE_RC=%d\\n", rc);
    return rc == 42 ? 0 : 1;
}
""",
            encoding="utf-8",
            newline="\n",
        )
        bridge_obj = bld_dir / "CMakeFiles/qjs_jni_consumer.dir/jni_bridge.cc.o"
        libs = [sdk_dir / "lib/libqjs.a"]
        if debugger:
            libs = [sdk_dir / "lib/libqjs-cdp-core.a", sdk_dir / "lib/libqjs.a"]
        smoke_exe = bld_dir / "jni_smoke_static"
        run(
            [
                clang,
                "-O2",
                "-static",
                "-Wl,-z,max-page-size=16384",
                driver_c,
                bridge_obj,
                *libs,
                "-lm",
                "-o",
                smoke_exe,
            ]
        )
        out = run([qemu, smoke_exe], capture=True)
        if "JNI_BRIDGE_SMOKE_RC=42" not in out:
            raise RuntimeError(f"Unexpected JNI bridge smoke result: {out!r}")
        print(f"JNI_BRIDGE_QEMU_OK abi={abi} backend={expected_backend}: {out.strip()}")
    return so_path


STABILITY_SUITES: tuple[tuple[str, str, str], ...] = (
    (
        "stability-oom-sweep",
        "CMakeFiles/stability-oom-sweep.dir/tests/common/stability/test_oom_sweep.c.o",
        r"STABILITY_OOM_SWEEP_OK.*live=0 bytes=0",
    ),
    (
        "stability-soak-memory",
        "CMakeFiles/stability-soak-memory.dir/tests/common/stability/test_soak_memory.c.o",
        r"STABILITY_SOAK_MEMORY_OK.*drift_pct=.*live=0 bytes=0",
    ),
    (
        "stability-fault-recovery",
        "CMakeFiles/stability-fault-recovery.dir/tests/common/stability/test_fault_recovery.c.o",
        r"STABILITY_FAULT_RECOVERY_OK.*live=0 bytes=0",
    ),
    (
        "stability-mt-runtime",
        "CMakeFiles/stability-mt-runtime.dir/tests/common/stability/test_mt_runtime.c.o",
        r"STABILITY_MT_RUNTIME_OK.*live=0 bytes=0",
    ),
    (
        "stability-bytecode-roundtrip",
        "CMakeFiles/stability-bytecode-roundtrip.dir/tests/common/stability/test_bytecode_roundtrip.c.o",
        r"STABILITY_BYTECODE_ROUNDTRIP_OK.*live=0 bytes=0",
    ),
    (
        "stability-fuzz-bytecode-read",
        "CMakeFiles/stability-fuzz-bytecode-read.dir/tests/common/fuzzing/fuzz_bytecode_read.c.o",
        r"FUZZ_BYTECODE_READ_OK.*live=0 bytes=0",
    ),
    (
        "stability-fuzz-regexp-json",
        "CMakeFiles/stability-fuzz-regexp-json.dir/tests/common/fuzzing/fuzz_regexp_json.c.o",
        r"FUZZ_REGEXP_JSON_OK.*live=0 bytes=0",
    ),
    (
        "stability-fuzz-gc-graph",
        "CMakeFiles/stability-fuzz-gc-graph.dir/tests/common/fuzzing/fuzz_gc_graph.c.o",
        r"FUZZ_GC_GRAPH_OK runs=132 curated_steps=24 total_steps=[1-9][0-9]* op_mask=0xffff .*live=0 bytes=0",
    ),
)


def verify_qemu_bionic(
    *,
    llvm_bin: Path,
    build_dir: Path,
    api: int,
    debugger: bool,
    work_dir: Path,
    abi: str = "arm64-v8a",
    vm_root: Path | None = None,
    include_stability: bool = False,
    include_hybrid_gc: bool = False,
    baseline_jit: bool = False,
    baseline_jit_smoke_only: bool = False,
) -> None:
    if api < 21:
        raise RuntimeError(
            f"--verify-qemu requires --api >= 21 (64-bit Android Bionic); got API {api}"
        )
    qemu = _qemu_for_abi(abi)
    clang = _clang_for_abi(llvm_bin, abi, api)
    suites = [
        (
            "turbo_api",
            build_dir / "CMakeFiles/interpreter-test-turbo_api.dir/tests/common/test_turbo_api.c.o",
            [build_dir / "libqjs.a"],
        ),
    ]
    if include_hybrid_gc:
        suites.extend(
            [
                (
                    "hybrid_gc_wave1",
                    build_dir
                    / "CMakeFiles/interpreter-test-hybrid_gc_wave1.dir/tests/common/test_hybrid_gc_wave1.c.o",
                    [build_dir / "libqjs.a"],
                ),
                (
                    "gc_frame_scheduler",
                    build_dir
                    / "CMakeFiles/interpreter-test-gc_frame_scheduler.dir/tests/common/test_gc_frame_scheduler.c.o",
                    [build_dir / "libqjs.a"],
                ),
                (
                    "no_core_overlay",
                    build_dir
                    / "CMakeFiles/interpreter-test-no_core_overlay.dir/tests/common/test_no_core_overlay.c.o",
                    [build_dir / "libqjs.a"],
                ),
            ]
        )
    if debugger:
        suites.extend(
            [
                (
                    "debugger_core",
                    build_dir
                    / "CMakeFiles/interpreter-test-debugger_core.dir/tests/common/test_debugger_core.c.o",
                    [build_dir / "libqjs.a"],
                ),
                (
                    "cdp_protocol",
                    build_dir
                    / "CMakeFiles/interpreter-test-cdp_protocol.dir/tests/common/test_cdp_protocol.c.o",
                    [
                        build_dir / "libqjs-cdp.a",
                        build_dir / "libqjs-cdp-core.a",
                        build_dir / "libqjs.a",
                    ],
                ),
            ]
        )
    out_dir = work_dir / "qemu-static"
    out_dir.mkdir(parents=True, exist_ok=True)
    for name, obj, libs in suites:
        exe = out_dir / f"android_{name}_static"
        run([clang, "-O2", "-static", "-Wl,-z,max-page-size=16384", obj, *libs, "-lm", "-o", exe])
        verify_elf_image(
            llvm_bin, exe, abi, expect_16kb=True, require_bionic_only=False, is_shared_lib=False
        )
        run([qemu, exe])
    if baseline_jit:
        emitter_rel = (
            "CMakeFiles/tjit-test-aarch64-emitter-wx.dir/tests/arm64/linux/test_tjit_emitter_wx.c.o"
            if abi == "arm64-v8a"
            else "CMakeFiles/tjit-test-emitter-wx.dir/tests/x86/linux/test_tjit_emitter_wx.c.o"
        )
        jit_suites: list[tuple[str, Path, list[str], list[Path], list[dict[str, str]]]] = [
            ("tjit_emitter_wx", build_dir / emitter_rel, [], [], [{}]),
        ]
        if not baseline_jit_smoke_only:
            jit_suites.extend(
                [
                    (
                        "tjit_unit",
                        build_dir / "CMakeFiles/tjit-test-unit.dir/tests/common/test_tjit_unit.c.o",
                        [],
                        [],
                        [
                            {"QJS_BASELINE_JIT_THRESHOLD": "16"},
                            {"QJS_BASELINE_JIT_THRESHOLD": "1"},
                        ],
                    ),
                    (
                        "tjit_fuzz_diff",
                        build_dir
                        / "CMakeFiles/tjit-test-fuzz-diff.dir/tests/common/fuzz_tjit_diff.c.o",
                        ["300"],
                        [],
                        [{}],
                    ),
                    (
                        "tjit_jit_gcstress",
                        build_dir
                        / "CMakeFiles/tjit-test-jit-gcstress.dir/tests/common/test_jit_gcstress.c.o",
                        [],
                        [],
                        [{}],
                    ),
                ]
            )
        if debugger:
            jit_suites.append(
                (
                    "tjit_debug_cdp",
                    build_dir
                    / "CMakeFiles/tjit-test-debug-cdp.dir/tests/common/test_tjit_debug_cdp.c.o",
                    [],
                    [build_dir / "libqjs-cdp.a", build_dir / "libqjs-cdp-core.a"],
                    [{}],
                )
            )
        for jname, jobj, jargs, jlibs, jenv_list in jit_suites:
            if not jobj.is_file():
                raise FileNotFoundError(
                    f"Missing Android {abi} TJIT test object for {jname}: {jobj}"
                )
            jexe = out_dir / f"android_{jname}_static"
            extra_inputs: list[Path] = []
            if jname == "tjit_unit":
                probe_lib = build_dir / "libqjs-test-p0_p2_probe_lib.a"
                if probe_lib.is_file():
                    extra_inputs.append(probe_lib)
                else:
                    for probe_dir_name in (
                        "qjs-test-p0_p2_probe_core.dir",
                        "qjs-test-p0_p2_probe_cfg.dir",
                        "qjs-test-p0_p2_probe_re.dir",
                    ):
                        pdir = build_dir / "CMakeFiles" / probe_dir_name
                        if pdir.is_dir():
                            extra_inputs.extend(sorted(pdir.rglob("*.o")))
            run(
                [
                    clang,
                    "-O2",
                    "-static",
                    "-Wl,-z,max-page-size=16384",
                    jobj,
                    *extra_inputs,
                    *jlibs,
                    build_dir / "libqjs.a",
                    "-lm",
                    "-o",
                    jexe,
                ]
            )
            verify_elf_image(
                llvm_bin,
                jexe,
                abi,
                expect_16kb=True,
                require_bionic_only=False,
                is_shared_lib=False,
            )

            # Verify on both 4 KB and Android 15+ 16 KB page-size configurations!
            # Disable host ASLR under `-p 16384` to avoid QEMU 8.2.x linux-user/mmap.c
            # 16 KB VMA collisions during Bionic static TLS init on 4 KB Linux hosts.
            def _disable_aslr_preexec() -> None:
                libc = ctypes.CDLL(None)
                libc.personality.argtypes = [ctypes.c_ulong]
                libc.personality.restype = ctypes.c_int
                cur = libc.personality(0xFFFFFFFF)
                if cur != -1:
                    libc.personality(cur | 0x0040000)

            for extra_env in jenv_list:
                jit_env = dict(os.environ, QJS_BASELINE_JIT="1", **extra_env)
                for page_args in ([], ["-p", "16384"]):
                    preexec = (
                        _disable_aslr_preexec
                        if (page_args and sys.platform.startswith("linux"))
                        else None
                    )
                    subprocess.run(
                        [qemu, *page_args, jexe, *jargs],
                        env=jit_env,
                        preexec_fn=preexec,
                        check=True,
                    )
        print(
            f"ANDROID_BASELINE_JIT_QEMU_OK abi={abi} suites={len(jit_suites)} pages=4K,16K api={api}"
        )
    if include_stability:
        runner = (
            vm_root or Path(__file__).resolve().parents[1]
        ) / "tests/common/stability/run_stability_test.py"
        for st_name, rel_obj, expect_regex in STABILITY_SUITES:
            obj = build_dir / rel_obj
            if not obj.is_file():
                raise FileNotFoundError(f"Missing stability object for {st_name}: {obj}")
            exe = out_dir / f"android_{st_name}_static"
            run(
                [
                    clang,
                    "-O2",
                    "-static",
                    "-Wl,-z,max-page-size=16384",
                    obj,
                    build_dir / "libqjs.a",
                    "-lm",
                    "-o",
                    exe,
                ]
            )
            run([sys.executable, "-B", runner, "--expect-regex", expect_regex, "--", qemu, exe])
        print(f"ANDROID_STABILITY_QEMU_OK abi={abi} suites={len(STABILITY_SUITES)} api={api}")


def build_static_bionic_cli(
    *,
    llvm_bin: Path,
    build_dir: Path,
    api: int,
    debugger: bool,
    out_exe: Path,
    work_dir: Path,
    abi: str = "arm64-v8a",
    verify_qemu: bool = False,
) -> Path:
    """Link a standalone static Bionic qjs CLI for native Linux benchmarking."""
    if api < 29:
        raise RuntimeError(
            f"--build-static-bench-cli requires --api >= 29 (native Bionic static ELF TLS); got API {api}"
        )
    clang = _clang_for_abi(llvm_bin, abi, api)
    stub_dir = work_dir / "static-cli"
    stub_dir.mkdir(parents=True, exist_ok=True)
    stub_c = stub_dir / "bionic_dl_stub.c"
    stub_c.write_text(
        """#include <stddef.h>
void *dlopen(const char *filename, int flags) { (void)filename; (void)flags; return NULL; }
void *dlsym(void *handle, const char *symbol) { (void)handle; (void)symbol; return NULL; }
int dlclose(void *handle) { (void)handle; return 0; }
const char *dlerror(void) { return "dlopen is unavailable in static Bionic bench CLI"; }
""",
        encoding="utf-8",
        newline="\n",
    )
    qjs_objs = sorted((build_dir / "CMakeFiles/qjs_exe.dir").rglob("*.o"))
    if not qjs_objs:
        raise FileNotFoundError(
            f"Missing qjs_exe object files under {build_dir / 'CMakeFiles/qjs_exe.dir'}"
        )
    libs = [build_dir / "libqjs-libc.a", build_dir / "libqjs.a"]
    if debugger:
        libs = [
            build_dir / "libqjs-libc.a",
            build_dir / "libqjs-cdp.a",
            build_dir / "libqjs-cdp-core.a",
            build_dir / "libqjs.a",
        ]
    out_exe.parent.mkdir(parents=True, exist_ok=True)
    run(
        [
            clang,
            "-O2",
            "-static",
            "-Wl,-z,max-page-size=16384",
            *qjs_objs,
            stub_c,
            *libs,
            "-lm",
            "-o",
            out_exe,
        ]
    )
    phdrs = run([llvm_bin / "llvm-readelf", "-lW", out_exe], capture=True)
    if "INTERP" in phdrs:
        raise RuntimeError(f"Expected static ELF without PT_INTERP: {out_exe}")
    verify_elf_image(
        llvm_bin,
        out_exe,
        abi,
        expect_16kb=True,
        require_bionic_only=False,
        is_shared_lib=False,
    )
    print(f"STATIC_BIONIC_CLI_OK {out_exe}")
    if verify_qemu:
        qemu = _qemu_for_abi(abi)
        out = run(
            [
                qemu,
                out_exe,
                "--std",
                "-e",
                'print("ANDROID_BENCH_CLI_OK", 20 + 22, typeof os.now === "function")',
            ],
            capture=True,
        )
        if "ANDROID_BENCH_CLI_OK 42 true" not in out:
            raise RuntimeError(f"Unexpected static Bionic CLI output: {out!r}")
        print(out.strip())
    return out_exe


def main(argv: list[str] | None = None) -> int:
    vm_root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ndk", type=Path, help="Path to Android NDK root")
    parser.add_argument("--build", type=Path, required=True, help="Root build directory")
    parser.add_argument("--out", type=Path, required=True, help="Root SDK install directory")
    parser.add_argument(
        "--abis",
        default="arm64-v8a,armeabi-v7a,x86_64",
        help="Comma-separated Android ABIs (default: arm64-v8a,armeabi-v7a,x86_64)",
    )
    parser.add_argument("--api", type=int, default=24, help="Android API level (default: 24)")
    parser.add_argument(
        "--debugger",
        choices=("OFF", "ON"),
        default="OFF",
        help="Build QJS_DEBUGGER + qjs-cdp-core / qjs-cdp (default: OFF)",
    )
    parser.add_argument(
        "--baseline-jit",
        choices=("AUTO", "OFF", "ON"),
        default="AUTO",
        help="Native three-tier TJIT+RJIT on ANDROID_ARM64 / ANDROID_X86_64: AUTO (follows TVM), ON, or OFF (default: AUTO)",
    )
    parser.add_argument(
        "--baseline-jit-smoke-only",
        action="store_true",
        help="Under --verify-qemu, run only the fast W^X emitter JIT smoke test (for release packaging)",
    )
    parser.add_argument(
        "--backend",
        choices=("AUTO", "ANDROID_ARM64", "ANDROID_X86_64", "PORTABLE"),
        default="AUTO",
        help="Override QJS_FRAME_BACKEND (default: AUTO)",
    )
    parser.add_argument(
        "--build-cli", action="store_true", help="Also build Android CLI/test binaries"
    )
    parser.add_argument(
        "--build-static-bench-cli",
        action="store_true",
        help="Build static Bionic arm64-v8a / x86_64 qjs-static-bionic CLI for native Linux benchmarking (requires --api >= 29)",
    )
    parser.add_argument("--build-tests", action="store_true", help="Build test targets")
    parser.add_argument(
        "--export-pregen",
        action="store_true",
        help="Export android_arm64 / android_x86_64 pregen bundles",
    )
    parser.add_argument(
        "--verify-pregen",
        action="store_true",
        help="Rebuild native 64-bit Android ABIs offline with QJS_USE_PREGEN_ASM=ON and verify",
    )
    parser.add_argument(
        "--verify-consumer",
        action="store_true",
        help="Build & ELF-verify installed-SDK and add_subdirectory Android JNI .so consumers",
    )
    parser.add_argument(
        "--verify-elf", action="store_true", help="Verify ELF, 16KB align, TLS & symbols"
    )
    parser.add_argument(
        "--verify-qemu",
        action="store_true",
        help="Link static Bionic 64-bit test suites and execute under qemu-aarch64 / qemu-x86_64 (requires --api >= 21)",
    )
    parser.add_argument("--jobs", type=int, default=4, help="Parallel ninja jobs (default: 4)")
    args = parser.parse_args(argv)

    abis = [a.strip() for a in args.abis.split(",") if a.strip()]
    for abi in abis:
        if abi not in ABI_METADATA:
            parser.error(f"Unsupported Android ABI: {abi} (supported: {', '.join(ABI_METADATA)})")

    ndk = find_ndk(args.ndk)
    llvm_bin = find_ndk_llvm_bin(ndk)
    build_root = args.build.resolve()
    out_root = args.out.resolve()
    debugger_on = args.debugger == "ON"
    baseline_jit_mode = args.baseline_jit
    if baseline_jit_mode == "ON":
        has_native_jit = any(
            (ABI_METADATA[a]["expected_backend"] if args.backend == "AUTO" else args.backend)
            in NATIVE_ANDROID_BACKENDS
            for a in abis
        )
        if not has_native_jit:
            print(
                "WARNING: --baseline-jit=ON requested, but selected Android ABIs/backend do not enable "
                "ANDROID_ARM64 or ANDROID_X86_64 native TVM; TJIT+RJIT will be disabled.",
                file=sys.stderr,
            )
    need_tests = args.build_tests or args.verify_qemu
    need_cli = args.build_cli or args.build_static_bench_cli or need_tests

    summary: dict[str, dict] = {}
    for abi in abis:
        meta = ABI_METADATA[abi]
        abi_build = build_root / abi
        abi_sdk = out_root / abi
        expected_backend = meta["expected_backend"] if args.backend == "AUTO" else args.backend
        abi_jit_on = (
            baseline_jit_mode in ("AUTO", "ON") and expected_backend in NATIVE_ANDROID_BACKENDS
        )
        cmake_args = [
            "cmake",
            "-S",
            vm_root,
            "-B",
            abi_build,
            "-G",
            "Ninja",
            f"-DCMAKE_TOOLCHAIN_FILE={ndk / 'build/cmake/android.toolchain.cmake'}",
            f"-DANDROID_ABI={abi}",
            f"-DANDROID_PLATFORM=android-{args.api}",
            "-DCMAKE_BUILD_TYPE=Release",
            f"-DQJS_FRAME_BACKEND={args.backend}",
            "-DQJS_PROPERTY_IC=ON",
            f"-DQJS_DEBUGGER={args.debugger}",
            f"-DQJS_BASELINE_JIT={'ON' if abi_jit_on else 'OFF'}",
            f"-DQJS_BUILD_CLI={'ON' if need_cli else 'OFF'}",
            f"-DQJS_FRAME_BUILD_TESTS={'ON' if need_tests else 'OFF'}",
            "-DQJS_ENABLE_INSTALL=ON",
            f"-DCMAKE_INSTALL_PREFIX={abi_sdk}",
        ]
        run(cmake_args)

        backend_info = json.loads(
            (abi_build / "interpreter-backend.json").read_text(encoding="utf-8")
        )
        if backend_info.get("effective") != expected_backend:
            raise RuntimeError(
                f"ABI {abi}: expected effective backend {expected_backend}, got {backend_info}"
            )
        print(f"BACKEND_OK {abi}: effective={backend_info['effective']} api={args.api}")

        targets = ["qjs"]
        if debugger_on:
            targets.extend(["qjs-cdp-core", "qjs-cdp"])
        if need_cli:
            targets.extend(["qjs_exe", "qjsc"])
        if need_tests:
            targets.extend(
                [
                    "interpreter-test-turbo_api",
                    "interpreter-test-hybrid_gc_wave1",
                    "interpreter-test-gc_frame_scheduler",
                    "interpreter-test-no_core_overlay",
                ]
            )
            if debugger_on:
                targets.extend(["interpreter-test-debugger_core", "interpreter-test-cdp_protocol"])
            if abi in ("arm64-v8a", "x86_64"):
                if args.api >= 29 or not args.baseline_jit_smoke_only:
                    targets.extend(st_name for st_name, _, _ in STABILITY_SUITES)
                if abi_jit_on:
                    emitter_tgt = (
                        "tjit-test-aarch64-emitter-wx"
                        if abi == "arm64-v8a"
                        else "tjit-test-emitter-wx"
                    )
                    targets.append(emitter_tgt)
                    if not args.baseline_jit_smoke_only:
                        targets.extend(
                            [
                                "tjit-test-unit",
                                "tjit-test-fuzz-diff",
                                "tjit-test-jit-gcstress",
                            ]
                        )
                    if debugger_on:
                        targets.append("tjit-test-debug-cdp")
        run(["cmake", "--build", abi_build, "--parallel", str(args.jobs), "--target", *targets])
        run(["cmake", "--install", abi_build])

        if args.verify_elf or args.verify_consumer:
            if abi == "arm64-v8a":
                verify_arm64_archive(llvm_bin, abi_sdk / "lib/libqjs.a")
            elif abi == "x86_64":
                verify_x86_64_archive(llvm_bin, abi_sdk / "lib/libqjs.a")
            if debugger_on:
                verify_cdp_core_archive(llvm_bin, abi_sdk / "lib/libqjs-cdp-core.a")
            if need_cli:
                verify_elf_image(llvm_bin, abi_build / "qjs", abi, expect_16kb=True)

        if args.verify_consumer:
            verify_jni_consumer(
                ndk=ndk,
                llvm_bin=llvm_bin,
                vm_root=vm_root,
                abi=abi,
                api=args.api,
                sdk_dir=abi_sdk,
                work_dir=build_root / "consumers",
                debugger=debugger_on,
                jobs=args.jobs,
                expected_backend=backend_info["effective"],
                backend_arg=args.backend,
                baseline_jit=abi_jit_on,
                use_subdirectory=False,
                verify_qemu=args.verify_qemu,
            )
            if abi in ("arm64-v8a", "x86_64"):
                verify_jni_consumer(
                    ndk=ndk,
                    llvm_bin=llvm_bin,
                    vm_root=vm_root,
                    abi=abi,
                    api=args.api,
                    sdk_dir=abi_sdk,
                    work_dir=build_root / "consumers",
                    debugger=debugger_on,
                    jobs=args.jobs,
                    expected_backend=backend_info["effective"],
                    backend_arg=args.backend,
                    baseline_jit=abi_jit_on,
                    use_subdirectory=True,
                    verify_qemu=False,
                )

        if args.verify_qemu and abi in ("arm64-v8a", "x86_64"):
            verify_qemu_bionic(
                llvm_bin=llvm_bin,
                build_dir=abi_build,
                api=args.api,
                debugger=debugger_on,
                work_dir=build_root / f"qemu-{abi}",
                abi=abi,
                vm_root=vm_root,
                include_stability=(args.api >= 29 or not args.baseline_jit_smoke_only),
                include_hybrid_gc=True,
                baseline_jit=abi_jit_on,
                baseline_jit_smoke_only=args.baseline_jit_smoke_only,
            )

        static_cli_path = None
        if args.build_static_bench_cli and abi in ("arm64-v8a", "x86_64"):
            static_cli_path = build_static_bionic_cli(
                llvm_bin=llvm_bin,
                build_dir=abi_build,
                api=args.api,
                debugger=debugger_on,
                out_exe=abi_sdk / "bin/qjs-static-bionic",
                work_dir=build_root / f"static-cli-{abi}",
                abi=abi,
                verify_qemu=args.verify_qemu,
            )

        summary[abi] = {
            "effective_backend": backend_info["effective"],
            "api": args.api,
            "debugger": args.debugger,
            "baseline_jit": "ON" if abi_jit_on else "OFF",
            "sdk_dir": str(abi_sdk),
            **({"static_bench_cli": str(static_cli_path)} if static_cli_path else {}),
        }

    if args.export_pregen or args.verify_pregen:
        pregen_root = out_root / "pregen"
        for abi, native_backend, ok_tag in (
            ("arm64-v8a", "ANDROID_ARM64", "PREGEN_ANDROID_ARM64_OK"),
            ("x86_64", "ANDROID_X86_64", "PREGEN_ANDROID_X86_64_OK"),
        ):
            if abi not in abis:
                continue
            if summary[abi]["effective_backend"] != native_backend:
                continue
            run(
                [
                    sys.executable,
                    "-B",
                    vm_root / "tools/common/export-pregen.py",
                    "--source",
                    vm_root,
                    "--build",
                    build_root / abi,
                    "--output",
                    pregen_root,
                ]
            )
            if args.verify_pregen:
                pregen_build = build_root / f"{abi}-pregen"
                if pregen_build.exists():
                    shutil.rmtree(pregen_build)
                run(
                    [
                        "cmake",
                        "-S",
                        vm_root,
                        "-B",
                        pregen_build,
                        "-G",
                        "Ninja",
                        f"-DCMAKE_TOOLCHAIN_FILE={ndk / 'build/cmake/android.toolchain.cmake'}",
                        f"-DANDROID_ABI={abi}",
                        f"-DANDROID_PLATFORM=android-{args.api}",
                        "-DCMAKE_BUILD_TYPE=Release",
                        f"-DQJS_FRAME_BACKEND={native_backend}",
                        "-DQJS_PROPERTY_IC=ON",
                        f"-DQJS_DEBUGGER={args.debugger}",
                        f"-DQJS_BASELINE_JIT={summary[abi]['baseline_jit']}",
                        "-DQJS_USE_PREGEN_ASM=ON",
                        f"-DQJS_PREGEN_DIR={pregen_root}",
                        "-DCMAKE_DISABLE_FIND_PACKAGE_Python3=ON",
                        f"-DQJS_BUILD_CLI={'ON' if args.verify_qemu else 'OFF'}",
                        f"-DQJS_FRAME_BUILD_TESTS={'ON' if args.verify_qemu else 'OFF'}",
                        "-DQJS_ENABLE_INSTALL=OFF",
                    ]
                )
                p_targets = ["qjs"] + (["interpreter-test-turbo_api"] if args.verify_qemu else [])
                if args.verify_qemu and summary[abi]["baseline_jit"] == "ON":
                    p_targets.append(
                        "tjit-test-aarch64-emitter-wx"
                        if abi == "arm64-v8a"
                        else "tjit-test-emitter-wx"
                    )
                run(
                    [
                        "cmake",
                        "--build",
                        pregen_build,
                        "--parallel",
                        str(args.jobs),
                        "--target",
                        *p_targets,
                    ]
                )
                if abi == "arm64-v8a":
                    verify_arm64_archive(llvm_bin, pregen_build / "libqjs.a")
                else:
                    verify_x86_64_archive(llvm_bin, pregen_build / "libqjs.a")
                if args.verify_qemu:
                    verify_qemu_bionic(
                        llvm_bin=llvm_bin,
                        build_dir=pregen_build,
                        api=args.api,
                        debugger=False,
                        work_dir=build_root / f"qemu-{abi}-pregen",
                        abi=abi,
                        baseline_jit=(summary[abi]["baseline_jit"] == "ON"),
                        baseline_jit_smoke_only=True,
                    )
                print(ok_tag)

    out_root.mkdir(parents=True, exist_ok=True)
    (out_root / "android-ndk-manifest.json").write_text(
        json.dumps(
            {
                "schema": 1,
                "ndk": ndk.name,
                "api": args.api,
                "debugger": args.debugger,
                "baseline_jit": args.baseline_jit,
                "abis": summary,
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
        newline="\n",
    )
    print(f"ANDROID_NDK_ALL_PASS abis={','.join(abis)} api={args.api} debugger={args.debugger}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
