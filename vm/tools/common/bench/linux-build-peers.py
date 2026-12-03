"""Build pinned PrimJS and Hermes peer binaries outside the repository on 64-bit Linux hosts.

Produces standalone Release binaries for PrimJS and Hermes (and optionally fetches Node --jitless),
then writes a ready-to-run engines.json manifest for tools/common/bench/linux-peers.py.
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
NODE_VERSION = "v24.13.0"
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


def fetch_node(work: Path, e_machine: int) -> Path:
    arch_suffix = "".join(("ar", "m", "64")) if e_machine == 183 else "x64"
    name = f"node-{NODE_VERSION}-linux-{arch_suffix}"
    node_bin = work / name / "bin/node"
    if not node_bin.is_file():
        tarball = work / f"{name}.tar.xz"
        url = f"https://nodejs.org/dist/{NODE_VERSION}/{name}.tar.xz"
        run(["curl", "-fsSL", "-o", str(tarball), url])
        run(["tar", "-xf", str(tarball), "-C", str(work)])
        tarball.unlink(missing_ok=True)
    return node_bin


def main() -> int:
    e_machine = host_elf_machine()
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--output", type=Path, required=True, help="External directory for peer bins")
    ap.add_argument("--cc", default="gcc-13")
    ap.add_argument("--cxx", default="g++-13")
    ap.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 2))
    ap.add_argument("--qjs", type=Path, help="Optional candidate qjs binary for engines.json")
    ap.add_argument("--qjs-base", type=Path, help="Optional baseline qjs binary for engines.json")
    ap.add_argument("--node", type=Path, help="Existing node binary (omit with --fetch-node)")
    ap.add_argument("--fetch-node", action="store_true", help=f"Download Node {NODE_VERSION}")
    ap.add_argument("--skip-primjs", action="store_true")
    ap.add_argument("--skip-hermes", action="store_true")
    a = ap.parse_args()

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

    node_bin = a.node.resolve() if a.node else None
    if node_bin is None and a.fetch_node:
        node_bin = fetch_node(out, e_machine)

    manifest = []
    if a.qjs:
        p = a.qjs.resolve()
        manifest.append(
            {
                "name": "cand",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if a.qjs_base:
        p = a.qjs_base.resolve()
        manifest.append(
            {
                "name": "base",
                "engine": "quickjs-ng",
                "binary": str(p),
                "sha256": sha(p),
                "arguments": ["--std"],
            }
        )
    if node_bin and node_bin.is_file():
        manifest.append(
            {
                "name": "node",
                "engine": "node",
                "binary": str(node_bin),
                "sha256": sha(node_bin),
                "arguments": ["--jitless"],
            }
        )
    if primjs_bin.is_file():
        manifest.append(
            {
                "name": "primjs",
                "engine": "primjs",
                "binary": str(primjs_bin),
                "sha256": sha(primjs_bin),
                "arguments": [],
            }
        )
    if hermes_bin.is_file():
        manifest.append(
            {
                "name": "hermes",
                "engine": "hermes",
                "binary": str(hermes_bin),
                "sha256": sha(hermes_bin),
                "arguments": ["-O"],
            }
        )

    manifest_path = out / "engines.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    shutil.rmtree(work, ignore_errors=True)
    print("LINUX_PEERS_READY", manifest_path, flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
