"""Build peer binaries outside the repository on 64-bit Linux hosts.

Assembles a SHA-256 pinned engines.json manifest for tools/common/bench/linux-peers.py covering
the 5-way QuickJS comparison (turbo-tjit, turbo-tvm, turbo-portable, bellard, ng) plus optional
Android static Bionic, PrimJS, and Hermes peers. Node --jitless is excluded.
Strictly scoped to 64-bit Linux hosts (ELF e_machine 62 and 183).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

PRIMJS_REPO = "https://github.com/lynx-family/primjs.git"
PRIMJS_REV = "ae19f3f"
HERMES_REPO = "https://github.com/facebook/hermes.git"
HERMES_REV = "64d47e2"
SUPPORTED_LINUX_MACHINES = {62, 183}
VM_ROOT = Path(__file__).resolve().parents[3]


def host_elf_machine() -> int:
    if sys.platform != "linux":
        raise SystemExit(
            f"linux-build-peers.py only supports 64-bit Linux hosts (got {sys.platform})"
        )
    hdr = Path("/proc/self/exe").read_bytes()[:20]
    if hdr[:4] != b"\x7fELF" or hdr[4] != 2:
        raise SystemExit("linux-build-peers.py requires a 64-bit Linux ELF host")
    e_machine = struct.unpack("<H", hdr[18:20])[0]
    if e_machine not in SUPPORTED_LINUX_MACHINES:
        raise SystemExit(f"Unsupported Linux ELF e_machine={e_machine}; expected 62 or 183")
    return e_machine


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(cmd: list[str], cwd: Path | None = None) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, check=True)


def fetch_commit(repo_url: str, rev: str, dest: Path) -> None:
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True, exist_ok=True)
    run(["git", "init", "-q"], cwd=dest)
    run(["git", "remote", "add", "origin", repo_url], cwd=dest)
    run(["git", "fetch", "--depth=1", "origin", rev], cwd=dest)
    run(["git", "checkout", "-q", "FETCH_HEAD"], cwd=dest)


def build_primjs(work: Path, out_bin: Path, e_machine: int, cc: str, cxx: str, jobs: int) -> None:
    src = work / "primjs-src"
    bld = work / "primjs-build"
    fetch_commit(PRIMJS_REPO, PRIMJS_REV, src)

    cmake_path = src / "CMakeLists.txt"
    txt = cmake_path.read_text(encoding="utf-8")
    txt = (
        txt.replace("-faddrsig", "")
        .replace("-fno-sanitize=safe-stack", "")
        .replace("-Os", "-O3")
        .replace("add_definitions(-DEMSCRIPTEN)", "")
    )
    if "-fno-semantic-interposition" not in txt:
        txt = txt.replace("-fPIC", "-fPIC -fno-semantic-interposition")
    cmake_path.write_text(txt, encoding="utf-8")

    libc_path = src / "src/interpreter/quickjs/source/quickjs-libc.cc"
    libc_txt = libc_path.read_text(encoding="utf-8")
    libc_txt = libc_txt.replace(
        "if (__builtin_available(iOS 10.0, *)) {\n"
        "    clock_gettime(CLOCK_MONOTONIC, &ts);\n"
        "  } else {\n"
        "    // Fallback on earlier versions\n"
        "  }",
        "clock_gettime(CLOCK_MONOTONIC, &ts);",
    )
    libc_path.write_text(libc_txt, encoding="utf-8")

    inner_path = src / "src/interpreter/quickjs/include/quickjs-inner.h"
    inner_path.write_text(
        inner_path.read_text(encoding="utf-8").replace("__attribute__((always_inline))", ""),
        encoding="utf-8",
    )

    cfg_args = [
        "cmake",
        "-S",
        str(src),
        "-B",
        str(bld),
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_C_COMPILER={cc}",
        f"-DCMAKE_CXX_COMPILER={cxx}",
        "-DCMAKE_CXX_FLAGS=-include cstring -include functional -include cstdint",
        "-DENABLE_UNITTESTS=ON",
        "-DENABLE_LEPUSNG=ON",
    ]

    if e_machine == 183:
        # Enable PrimJS pre-generated 64-bit ELF template interpreter + compatible MM + tracing GC.
        interp_cmake = src / "src/interpreter/primjs/interp/CMakeLists.txt"
        interp_cmake.write_text(
            interp_cmake.read_text(encoding="utf-8").replace("quick_static", "quickjs"),
            encoding="utf-8",
        )
        abi_tag = "".join(("ar", "m", "64"))
        cfg_args.extend(
            [
                "-DENABLE_COMPATIBLE_MM=ON",
                "-DENABLE_PRIMJS_SNAPSHOT=ON",
                f"-DPLATFORM_ABI={abi_tag}",
            ]
        )
    else:
        qjs_h = src / "src/interpreter/quickjs/include/quickjs.h"
        qt = qjs_h.read_text(encoding="utf-8")
        qt = (
            qt.replace(
                "#define LEPUS_MKVAL(tag, val) \\\n  (LEPUSValue) { .u.int32 = val, tag }",
                "static inline LEPUSValue LEPUS_MKVAL(int64_t tag, int32_t val) "
                "{ LEPUSValue v; v.u.int32 = val; v.tag = tag; return v; }",
            )
            .replace(
                "#define LEPUS_MKPTR(tag, p) \\\n  (LEPUSValue) { .u.ptr = p, tag }",
                "static inline LEPUSValue LEPUS_MKPTR(int64_t tag, void *p) "
                "{ LEPUSValue v; v.u.ptr = p; v.tag = tag; return v; }",
            )
            .replace(
                "#define LEPUS_NAN \\\n"
                "  (LEPUSValue) { .u.float64 = LEPUS_FLOAT64_NAN, LEPUS_TAG_FLOAT64 }",
                "static inline LEPUSValue __lepus_nan(void) "
                "{ LEPUSValue v; v.u.float64 = LEPUS_FLOAT64_NAN; "
                "v.tag = LEPUS_TAG_FLOAT64; return v; }\n"
                "#define LEPUS_NAN __lepus_nan()",
            )
        )
        qjs_h.write_text(qt, encoding="utf-8")

    run(cfg_args)
    run(["cmake", "--build", str(bld), "--target", "qjs", f"-j{jobs}"])
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(bld / "qjs", out_bin)
    shutil.rmtree(bld)
    shutil.rmtree(src)


def build_hermes(work: Path, out_bin: Path, cc: str, cxx: str, jobs: int) -> None:
    src = work / "hermes-src"
    bld = work / "hermes-build"
    fetch_commit(HERMES_REPO, HERMES_REV, src)
    run(
        [
            "cmake",
            "-S",
            str(src),
            "-B",
            str(bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            f"-DCMAKE_C_COMPILER={cc}",
            f"-DCMAKE_CXX_COMPILER={cxx}",
            "-DCMAKE_C_FLAGS_RELEASE=-O3 -DNDEBUG -g0",
            "-DCMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG -g0",
            "-DHERMES_ENABLE_INTL=OFF",
            "-DHERMES_ENABLE_DEBUGGER=OFF",
            "-DHERMES_BUILD_APPLE_FRAMEWORK=OFF",
        ]
    )
    run(["cmake", "--build", str(bld), "--target", "hermes", f"-j{jobs}"])
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(bld / "bin/hermes", out_bin)
    shutil.rmtree(bld)
    shutil.rmtree(src)


def build_android_bionic_qjs(
    work: Path,
    out_bin: Path,
    ndk: Path | None,
    api: int,
    backend: str,
    jobs: int,
) -> Path:
    """Build a static Bionic 64-bit Android qjs CLI for native execution on ELF machine 183 Linux."""
    if api < 29:
        raise SystemExit(
            f"Android static Bionic benchmarking requires --android-api >= 29 (got {api})"
        )
    abi_64 = "".join(("ar", "m", "64")) + "-v8a"
    slug = backend.lower()
    bld = work / f"android-{slug}-build"
    sdk = work / f"android-{slug}-sdk"
    cmd = [
        sys.executable,
        "-B",
        str(VM_ROOT / "ci/build_android_ndk.py"),
        "--build",
        str(bld),
        "--out",
        str(sdk),
        "--abis",
        abi_64,
        "--api",
        str(api),
        "--backend",
        backend,
        "--debugger",
        "OFF",
        "--build-static-bench-cli",
        "--jobs",
        str(jobs),
    ]
    if ndk is not None:
        cmd.extend(["--ndk", str(ndk.resolve())])
    run(cmd)
    built = sdk / abi_64 / "bin/qjs-static-bionic"
    if not built.is_file():
        raise FileNotFoundError(f"Expected Android static Bionic CLI missing: {built}")
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(built, out_bin)
    shutil.rmtree(bld, ignore_errors=True)
    shutil.rmtree(sdk, ignore_errors=True)
    return out_bin


def build_manifest(
    *,
    qjs_tjit: Path | None = None,
    qjs_tvm: Path | None = None,
    qjs_portable: Path | None = None,
    qjs_bellard: Path | None = None,
    qjs_ng: Path | None = None,
    qjs_android: Path | None = None,
    qjs_android_portable: Path | None = None,
    primjs_bin: Path | None = None,
    hermes_bin: Path | None = None,
) -> list[dict]:
    """Assemble a SHA-256 pinned engines.json manifest for linux-peers.py."""
    manifest: list[dict] = []
    if qjs_tjit and qjs_tjit.is_file():
        p = qjs_tjit.resolve()
        manifest.append(
            {
                "name": "turbo-tjit",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if qjs_tvm and qjs_tvm.is_file():
        p = qjs_tvm.resolve()
        manifest.append(
            {
                "name": "turbo-tvm",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if qjs_portable and qjs_portable.is_file():
        p = qjs_portable.resolve()
        manifest.append(
            {
                "name": "portable",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if qjs_bellard and qjs_bellard.is_file():
        p = qjs_bellard.resolve()
        manifest.append(
            {
                "name": "bellard",
                "engine": "bellard",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if qjs_ng and qjs_ng.is_file():
        p = qjs_ng.resolve()
        manifest.append(
            {
                "name": "ng",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if qjs_android and qjs_android.is_file():
        p = qjs_android.resolve()
        manifest.append(
            {
                "name": "android",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if qjs_android_portable and qjs_android_portable.is_file():
        p = qjs_android_portable.resolve()
        manifest.append(
            {
                "name": "android-portable",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if primjs_bin and primjs_bin.is_file():
        p = primjs_bin.resolve()
        manifest.append(
            {
                "name": "primjs",
                "engine": "primjs",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": [],
            }
        )
    if hermes_bin and hermes_bin.is_file():
        p = hermes_bin.resolve()
        manifest.append(
            {
                "name": "hermes",
                "engine": "hermes",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["-O"],
            }
        )
    return manifest


def main(argv: list[str] | None = None) -> int:
    e_machine = host_elf_machine()
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--output", type=Path, required=True, help="External directory for peer bins")
    ap.add_argument("--cc", default="gcc-13")
    ap.add_argument("--cxx", default="g++-13")
    ap.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 2))
    ap.add_argument(
        "--qjs-tjit",
        "--qjs",
        dest="qjs_tjit",
        type=Path,
        help="Optional QuickJS-Turbo TJIT binary for engines.json",
    )
    ap.add_argument(
        "--qjs-tvm",
        "--qjs-base",
        dest="qjs_tvm",
        type=Path,
        help="Optional QuickJS-Turbo TVM (no JIT) binary for engines.json",
    )
    ap.add_argument(
        "--qjs-portable", type=Path, help="Optional QuickJS-Turbo PORTABLE binary for engines.json"
    )
    ap.add_argument(
        "--qjs-bellard", type=Path, help="Optional Bellard QuickJS latest binary for engines.json"
    )
    ap.add_argument(
        "--qjs-ng", type=Path, help="Optional QuickJS-NG latest binary for engines.json"
    )
    ap.add_argument(
        "--qjs-android",
        type=Path,
        help="Existing static Bionic Android 64-bit qjs CLI binary (ELF machine 183 hosts only)",
    )
    ap.add_argument(
        "--android-ndk",
        type=Path,
        help="Build static Bionic Android 64-bit qjs CLI using this Android NDK root (ELF machine 183 hosts only)",
    )
    ap.add_argument(
        "--android-api",
        type=int,
        default=29,
        help="Android API level for static Bionic benchmark CLI (default: 29; must be >= 29)",
    )
    ap.add_argument(
        "--android-portable",
        action="store_true",
        help="Also build a static Bionic Android PORTABLE baseline for same-host native vs portable comparison",
    )
    ap.add_argument(
        "--android-cohort",
        action="store_true",
        help="Linux ELF machine 183 Android benchmark preset (includes Android static Bionic target)",
    )
    ap.add_argument("--skip-primjs", action="store_true")
    ap.add_argument("--skip-hermes", action="store_true")
    a = ap.parse_args(argv)

    want_android = bool(a.android_cohort or a.android_ndk or a.qjs_android or a.android_portable)
    if want_android and e_machine != 183:
        raise SystemExit(
            f"Android static Bionic native benchmarking requires a Linux ELF machine 183 host (got {e_machine})"
        )

    for flag, explicit_path in (
        ("--qjs-tjit", a.qjs_tjit),
        ("--qjs-tvm", a.qjs_tvm),
        ("--qjs-portable", a.qjs_portable),
        ("--qjs-bellard", a.qjs_bellard),
        ("--qjs-ng", a.qjs_ng),
        ("--qjs-android", a.qjs_android),
    ):
        if explicit_path is not None and not explicit_path.resolve().is_file():
            raise SystemExit(f"Missing binary for {flag}: {explicit_path}")

    out = a.output.resolve()
    if out.is_relative_to(VM_ROOT.parent):
        raise SystemExit(f"--output must be outside the repository tree: {out}")
    out.mkdir(parents=True, exist_ok=True)
    work = out / "work"
    work.mkdir(exist_ok=True)

    primjs_bin = out / "primjs"
    hermes_bin = out / "hermes"
    if not a.skip_primjs and not primjs_bin.is_file():
        build_primjs(work, primjs_bin, e_machine, a.cc, a.cxx, a.jobs)
    if not a.skip_hermes and not hermes_bin.is_file():
        build_hermes(work, hermes_bin, a.cc, a.cxx, a.jobs)

    android_bin = a.qjs_android.resolve() if a.qjs_android else None
    if android_bin is None and (a.android_cohort or a.android_ndk):
        android_bin = out / "qjs-android-static-bionic"
        if not android_bin.is_file():
            build_android_bionic_qjs(
                work, android_bin, a.android_ndk, a.android_api, "AUTO", a.jobs
            )

    android_portable_bin = None
    if a.android_portable:
        android_portable_bin = out / "qjs-android-portable-static-bionic"
        if not android_portable_bin.is_file():
            build_android_bionic_qjs(
                work, android_portable_bin, a.android_ndk, a.android_api, "PORTABLE", a.jobs
            )

    manifest = build_manifest(
        qjs_tjit=a.qjs_tjit,
        qjs_tvm=a.qjs_tvm,
        qjs_portable=a.qjs_portable,
        qjs_bellard=a.qjs_bellard,
        qjs_ng=a.qjs_ng,
        qjs_android=android_bin,
        qjs_android_portable=android_portable_bin,
        primjs_bin=primjs_bin if primjs_bin.is_file() else None,
        hermes_bin=hermes_bin if hermes_bin.is_file() else None,
    )
    if not manifest:
        raise SystemExit(
            "No benchmark engines selected for engines.json; specify at least one engine binary or peer"
        )

    manifest_path = out / "engines.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    shutil.rmtree(work, ignore_errors=True)
    print("LINUX_PEERS_READY", manifest_path, flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
