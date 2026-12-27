#!/usr/bin/env python3
"""One-command cross-platform benchmark bootstrapper for QuickJS-Turbo (Native & Docker).

Works identically on bare-metal Linux, macOS, Windows, and inside the prebuilt Docker
container / Dev Container:
  - Native (``--mode native``): builds matched Release binaries for the 5-way comparison:
    ``QuickJS-Turbo TJIT`` (``turbo-tjit``), ``QuickJS-Turbo TVM`` (``turbo-tvm``, zero JIT),
    ``QuickJS-Turbo PORTABLE`` (``portable``), ``Bellard QuickJS`` latest (``bellard``,
    pinned ``2026-06-04`` archive or ``--bellard-ref master``), and ``QuickJS-NG`` latest
    (``ng``, pinned ``v0.19.0`` release or ``--ng-ref master``).
  - WebAssembly WASI (``--mode wasm``): uses installed ``$WASI_SDK`` / ``$WASMTIME`` or
    automatically downloads & caches matching OS/arch releases into ``<cache>/toolchains/``,
    then builds matched WASI peer binaries via ``vm/tools/wasm/build_wasi_peers.py``.
  - Suites: ``micro56`` (default, ~30s, zero Node/network required), ``v8`` (official
    V8-v7 8-case suite, SHA-256 verified), ``jetstream`` (pinned JetStream 3.0 subset:
    Native JetStream-10 via ``jetstream10.py`` and WASI JetStream-11 via
    ``bench_wasm32.py``), ``npm100`` (100 real-world npm packages with 100/100 Node
    oracle verification), or ``all`` (all four suites).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
import zlib

ALL_PEERS = ("turbo-tjit", "turbo-tvm", "portable", "bellard", "ng")
PEER_ALIASES: dict[str, str] = {
    "turbo": "turbo-tjit",
    "tjit": "turbo-tjit",
    "tvm": "turbo-tvm",
}
ALL_SUITES = ("v8", "micro56", "nsh_jscall", "jetstream", "npm100", "all")
SUITE_SUPPORTED_PEERS: dict[tuple[str, str], tuple[str, ...]] = {
    ("v8", "native"): ("turbo-tjit", "turbo-tvm", "portable", "bellard", "ng"),
    ("v8", "wasm"): ("turbo-tjit", "portable", "bellard", "ng"),
    ("jetstream", "native"): ("turbo-tjit", "turbo-tvm", "portable", "ng"),
    ("jetstream", "wasm"): ("turbo-tjit", "portable", "bellard", "ng"),
    ("micro56", "native"): ("turbo-tjit", "turbo-tvm", "portable", "ng"),
    ("micro56", "wasm"): ("turbo-tjit", "portable", "ng"),
    ("nsh_jscall", "native"): ("turbo-tjit", "turbo-tvm", "portable", "ng"),
    ("nsh_jscall", "wasm"): ("turbo-tjit", "portable", "ng"),
    ("npm100", "native"): ("turbo-tjit", "turbo-tvm", "portable", "bellard", "ng"),
    ("npm100", "wasm"): ("turbo-tjit", "portable", "bellard", "ng"),
}
BUILD_ENV_VARS = (
    "CC",
    "CXX",
    "CFLAGS",
    "CXXFLAGS",
    "LDFLAGS",
    "CMAKE_C_FLAGS",
    "CMAKE_CXX_FLAGS",
    "CMAKE_EXE_LINKER_FLAGS",
    "CMAKE_GENERATOR",
    "CMAKE_TOOLCHAIN_FILE",
    "CMAKE_MSVC_RUNTIME_LIBRARY",
    "CMAKE_BUILD_TYPE",
)
DEFAULT_PREBAKED_NPM100 = Path("/opt/qjs-bench/realworld-npm100")
DEFAULT_PREBAKED_V8 = Path("/opt/qjs-bench/v8-v7")
DEFAULT_PREBAKED_JETSTREAM = Path("/opt/qjs-bench/JetStream")

WASI_SDK_MAJOR = "34"
WASI_SDK_VERSION = "34.0"
WASMTIME_VERSION = "48.0.11"
NG_VERSION = "0.19.0"
NG_REPO = "https://github.com/quickjs-ng/quickjs.git"
NG_URL = f"https://github.com/quickjs-ng/quickjs/archive/refs/tags/v{NG_VERSION}.tar.gz"
NG_SHA256 = "99e20b45dc75293abad3a795957de1a5302e16bdbc707c93550aaf20c9891baf"
BELLARD_VERSION = "2026-06-04"
BELLARD_REPO = "https://github.com/bellard/quickjs.git"
BELLARD_URL = f"https://bellard.org/quickjs/quickjs-{BELLARD_VERSION}.tar.xz"
BELLARD_SHA256 = "b376e839b322978313d929fd20663b11ba58b75df5a46c126dd19ea2fa70ad2a"

V8_V7_TAG = "3.14.5.10"
V8_V7_BASE_URL = f"https://raw.githubusercontent.com/v8/v8/{V8_V7_TAG}/benchmarks"
V8_V7_FILES: dict[str, str] = {
    "base.js": "ac383759c3cbf5f3a499ade526a4e296f7925733d8c3889b6d5840ce6867ff51",
    "richards.js": "d86eac4108343a54ba6e10621a77b46f82f554c3b0a46e8fb4032d5cf65a2a11",
    "deltablue.js": "74b5a95f4877701073c6efef08e4ae306562747067e292925b69cbd629a511b9",
    "crypto.js": "d8b885eadc8be11c28f79543876beaa85bd70c71cfd5265c020005f43b59f48a",
    "raytrace.js": "d52183ca324cdb88d9ee3e78326433fe2ca28d6436f0a6c3ec013ab67cb798eb",
    "earley-boyer.js": "7bfa888839dee0939798d0f5da251f0ecb30fc5ea2ee52747b4adc5b0386e6ad",
    "regexp.js": "f04a1b4817e5d687363e99d941cc78de9b29b722b46cc034d877f59a269bdfdf",
    "splay.js": "1f875cec579d03af40d256ceaeb6823f3ef16c883652650ca51d183472a8185d",
    "navier-stokes.js": "ce241465ffeee77b5c4f7119f522aa971fe1fe92c3aed76f7514ea43e07fec84",
    "run.js": "11ef403ccc064bccf8230542510fdf2fce0bf09379e05badf5e01663b3d2a576",
}

JETSTREAM_REPO = "https://github.com/WebKit/JetStream.git"
JETSTREAM_BRANCH = "JetStream3.0"
JETSTREAM_REVISION = "06785cf861ac44855f168cbbe829278c2802e6de"
JETSTREAM_SPARSE_DIRS = (
    "ARES-6",
    "cdjs",
    "Octane",
    "RexBench",
    "SeaMonster",
    "bigint",
    "generators",
    "web-tooling-benchmark",
)


def _host_os_arch() -> tuple[str, str]:
    plat = sys.platform
    if plat.startswith("win"):
        host_os = "windows"
    elif plat == "darwin":
        host_os = "macos"
    else:
        host_os = "linux"
    mach = platform.machine().lower()
    if mach in {"amd64", "x86_64", "x64"}:
        arch = "x86_64"
    elif mach in {"arm64", "aarch64"}:
        arch = "arm64"
    else:
        arch = mach
    return host_os, arch


def toolchain_download_spec(
    tool: str, host_os: str | None = None, arch: str | None = None
) -> tuple[str, str, str]:
    """Return ``(url, archive_kind, sha256)`` for WASI SDK or Wasmtime on the given host."""
    if host_os is None or arch is None:
        host_os, arch = _host_os_arch()
    if tool == "wasi-sdk":
        key = (host_os, arch)
        table = {
            ("linux", "x86_64"): (
                f"wasi-sdk-{WASI_SDK_VERSION}-x86_64-linux.tar.gz",
                "b761e3a0721dbae9c09a0059e5fdb2bf917d1b4a8a7b430fb3b5aafb0984b2c4",
            ),
            ("linux", "arm64"): (
                f"wasi-sdk-{WASI_SDK_VERSION}-arm64-linux.tar.gz",
                "f7e243dff54d60bcc576e94d6166b69f410f2500ae4a9ceef34315be10e77971",
            ),
            ("macos", "arm64"): (
                f"wasi-sdk-{WASI_SDK_VERSION}-arm64-macos.tar.gz",
                "9c59398106b417f8f14913380fdf0097a8cc0ff4af9eb3ce0065a859e88d49e9",
            ),
            ("macos", "x86_64"): (
                f"wasi-sdk-{WASI_SDK_VERSION}-x86_64-macos.tar.gz",
                "87d27fa8adc68dee59bfbf2e22a6d34ef717c34d6bf1d8af2a56fc929d9ce0eb",
            ),
            ("windows", "x86_64"): (
                f"wasi-sdk-{WASI_SDK_VERSION}-x86_64-windows.tar.gz",
                "cccb5c323a9b34f0349a9b09e8804a0a7632c68c3310f4b5f437ed57d7e71d8f",
            ),
        }
        if key not in table:
            raise SystemExit(f"No official WASI SDK {WASI_SDK_VERSION} archive for {key}")
        fname, digest = table[key]
        url = (
            f"https://github.com/WebAssembly/wasi-sdk/releases/download/"
            f"wasi-sdk-{WASI_SDK_MAJOR}/{fname}"
        )
        return url, "tar.gz", digest
    if tool == "wasmtime":
        key = (host_os, arch)
        table = {
            ("linux", "x86_64"): (
                f"wasmtime-v{WASMTIME_VERSION}-x86_64-linux.tar.xz",
                "tar.xz",
                "662d75719d9619feb70f4b365592c195dc9f62adf9707d4c7f10b0feac938192",
            ),
            ("linux", "arm64"): (
                f"wasmtime-v{WASMTIME_VERSION}-aarch64-linux.tar.xz",
                "tar.xz",
                "b849d6f371f4affed3e2ad81183dfa0ce15db71e6fdf5f1c0c65f46cd0854ec7",
            ),
            ("macos", "arm64"): (
                f"wasmtime-v{WASMTIME_VERSION}-aarch64-macos.tar.xz",
                "tar.xz",
                "1fe542a81cdcd4e5fb48304142c04fede010d18e5a337111c6ba30594f477f18",
            ),
            ("macos", "x86_64"): (
                f"wasmtime-v{WASMTIME_VERSION}-x86_64-macos.tar.xz",
                "tar.xz",
                "6973c3a0e37c70ad83b454f33d257b768bf57604459ecaf106eed01d78efc5c9",
            ),
            ("windows", "x86_64"): (
                f"wasmtime-v{WASMTIME_VERSION}-x86_64-windows.zip",
                "zip",
                "b4bc72cdbf04e8feee4ea0c16f4bd83fc46ce2136b7c77c99a7c6534b771d12a",
            ),
        }
        if key not in table:
            raise SystemExit(f"No official Wasmtime {WASMTIME_VERSION} archive for {key}")
        fname, kind, digest = table[key]
        url = (
            f"https://github.com/bytecodealliance/wasmtime/releases/download/"
            f"v{WASMTIME_VERSION}/{fname}"
        )
        return url, kind, digest
    raise ValueError(f"Unsupported tool: {tool}")


def _extract_strip_top(archive: Path, kind: str, dest: Path) -> None:
    tmp_dir = dest.parent / (dest.name + ".tmp")
    if tmp_dir.exists():
        shutil.rmtree(tmp_dir)
    tmp_dir.mkdir(parents=True, exist_ok=True)
    if kind == "zip":
        with zipfile.ZipFile(archive) as zf:
            zf.extractall(tmp_dir)
    else:
        mode = "r:gz" if kind == "tar.gz" else "r:xz"
        with tarfile.open(archive, mode) as tf:
            try:
                tf.extractall(tmp_dir, filter="data")
            except TypeError:
                tf.extractall(tmp_dir)
    entries = list(tmp_dir.iterdir())
    src_root = entries[0] if len(entries) == 1 and entries[0].is_dir() else tmp_dir
    if dest.exists():
        shutil.rmtree(dest)
    shutil.move(str(src_root), str(dest))
    if tmp_dir.exists():
        shutil.rmtree(tmp_dir)


def _download_and_extract(
    url: str, kind: str, dest: Path, marker_rel: str, expected_sha256: str
) -> Path:
    marker = dest / marker_rel
    if marker.exists():
        return dest
    dest.parent.mkdir(parents=True, exist_ok=True)
    archive = dest.parent / f"{dest.name}.{kind}"
    print(f"[bootstrap] Downloading {url}", flush=True)
    urllib.request.urlretrieve(url, archive)
    try:
        actual_sha256 = _sha256_file(archive)
        if actual_sha256 != expected_sha256:
            raise RuntimeError(
                f"SHA-256 mismatch for {url}: got {actual_sha256}, expected {expected_sha256}"
            )
        _extract_strip_top(archive, kind, dest)
    finally:
        if archive.exists():
            archive.unlink()
    if not marker.exists():
        raise RuntimeError(f"Extracted {url} into {dest}, but expected {marker} is missing")
    return dest


def ensure_wasi_sdk(explicit: Path | None, cache_dir: Path, allow_download: bool) -> Path:
    if explicit and explicit.is_dir():
        return explicit.resolve()
    env_sdk = os.environ.get("WASI_SDK")
    if env_sdk and Path(env_sdk).is_dir():
        return Path(env_sdk).resolve()
    host_os, arch = _host_os_arch()
    dest = cache_dir / "toolchains" / f"wasi-sdk-{WASI_SDK_VERSION}-{host_os}-{arch}"
    clang_rel = "bin/clang.exe" if host_os == "windows" else "bin/clang"
    if (dest / clang_rel).is_file():
        return dest
    if not allow_download:
        raise SystemExit("--mode wasm requires WASI SDK ($WASI_SDK, --wasi-sdk, or auto-download)")
    url, kind, digest = toolchain_download_spec("wasi-sdk", host_os, arch)
    return _download_and_extract(url, kind, dest, clang_rel, digest)


def ensure_wasmtime(explicit: str | None, cache_dir: Path, allow_download: bool) -> str:
    if explicit and Path(explicit).is_file():
        return str(Path(explicit).resolve())
    for candidate in (os.environ.get("WASMTIME"), shutil.which("wasmtime")):
        if candidate and Path(candidate).is_file():
            return str(Path(candidate).resolve())
    host_os, arch = _host_os_arch()
    dest = cache_dir / "toolchains" / f"wasmtime-{WASMTIME_VERSION}-{host_os}-{arch}"
    bin_rel = "wasmtime.exe" if host_os == "windows" else "wasmtime"
    if (dest / bin_rel).is_file():
        return str((dest / bin_rel).resolve())
    if not allow_download:
        raise SystemExit("--mode wasm requires Wasmtime ($WASMTIME, --wasmtime, or auto-download)")
    url, kind, digest = toolchain_download_spec("wasmtime", host_os, arch)
    _download_and_extract(url, kind, dest, bin_rel, digest)
    exe = dest / bin_rel
    if host_os != "windows":
        exe.chmod(exe.stat().st_mode | 0o111)
    return str(exe.resolve())


def _clone_or_update_git_ref(
    repo_url: str, ref: str, dest: Path, marker_rel: str, allow_download: bool
) -> Path:
    marker = dest / marker_rel
    if not allow_download:
        if marker.is_file():
            return dest
        raise SystemExit(
            f"Git ref {ref!r} from {repo_url} is not cached at {dest} and --no-download is set"
        )
    if (dest / ".git").is_dir():
        _run(["git", "-C", str(dest), "fetch", "--depth", "1", "origin", ref])
        _run(["git", "-C", str(dest), "checkout", "--detach", "FETCH_HEAD"])
    else:
        if dest.exists():
            shutil.rmtree(dest)
        dest.parent.mkdir(parents=True, exist_ok=True)
        _run(["git", "init", "-q", str(dest)])
        _run(["git", "-C", str(dest), "remote", "add", "origin", repo_url])
        _run(["git", "-C", str(dest), "fetch", "--depth", "1", "origin", ref])
        _run(["git", "-C", str(dest), "checkout", "--detach", "FETCH_HEAD"])
    if not marker.is_file():
        raise RuntimeError(f"Checked out {repo_url}@{ref} into {dest}, but {marker} is missing")
    return dest


def ensure_ng_src(
    explicit: Path | None,
    cache_dir: Path,
    ng_ref: str | None,
    allow_download: bool,
) -> Path | None:
    if explicit and explicit.is_dir():
        return explicit.resolve()
    if ng_ref:
        safe_ref = re.sub(r"[^A-Za-z0-9._-]+", "_", ng_ref)
        dest = cache_dir / "toolchains" / f"quickjs-ng-git-{safe_ref}"
        return _clone_or_update_git_ref(NG_REPO, ng_ref, dest, "quickjs.c", allow_download)
    env_src = os.environ.get("NG_SRC")
    if env_src and Path(env_src).is_dir():
        return Path(env_src).resolve()
    dest = cache_dir / "toolchains" / f"quickjs-ng-v{NG_VERSION}"
    if (dest / "quickjs.c").is_file():
        return dest
    if not allow_download:
        return None
    return _download_and_extract(NG_URL, "tar.gz", dest, "quickjs.c", NG_SHA256)


def ensure_bellard_src(
    explicit: Path | None,
    cache_dir: Path,
    bellard_ref: str | None,
    allow_download: bool,
) -> Path | None:
    if explicit and explicit.is_dir():
        return explicit.resolve()
    if bellard_ref:
        safe_ref = re.sub(r"[^A-Za-z0-9._-]+", "_", bellard_ref)
        dest = cache_dir / "toolchains" / f"bellard-quickjs-git-{safe_ref}"
        return _clone_or_update_git_ref(
            BELLARD_REPO, bellard_ref, dest, "quickjs.c", allow_download
        )
    env_src = os.environ.get("BELLARD_SRC")
    if env_src and Path(env_src).is_dir():
        return Path(env_src).resolve()
    dest = cache_dir / "toolchains" / f"bellard-quickjs-{BELLARD_VERSION}"
    if (dest / "quickjs.c").is_file():
        return dest
    if not allow_download:
        return None
    return _download_and_extract(BELLARD_URL, "tar.xz", dest, "quickjs.c", BELLARD_SHA256)


def _sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_v8_dir(v8_dir: Path) -> bool:
    """Return True if v8_dir contains all 10 official V8-v7 files with exact SHA-256."""
    return find_v8_dir_mismatch(v8_dir) is None


def find_v8_dir_mismatch(v8_dir: Path) -> str | None:
    """Return the first missing/corrupt V8-v7 file name, or None when all 10 match SHA-256."""
    if not v8_dir.is_dir():
        return "<directory missing>"
    for name, expected_sha in V8_V7_FILES.items():
        p = v8_dir / name
        if not p.is_file() or _sha256_file(p) != expected_sha:
            return name
    return None


def ensure_v8_corpus(
    explicit: Path | None,
    cache_dir: Path,
    allow_download: bool,
    prebaked_dir: Path | None = None,
) -> Path:
    """Resolve or download the 10 official V8-v7 benchmark files (SHA-256 verified)."""
    if explicit is not None:
        resolved = explicit.resolve()
        bad = find_v8_dir_mismatch(resolved)
        if bad is not None:
            raise SystemExit(f"Invalid --v8-dir (SHA-256 mismatch or missing {bad}): {resolved}")
        return resolved

    if prebaked_dir is not None and verify_v8_dir(prebaked_dir):
        print(f"[v8] Using pre-baked offline V8-v7 corpus: {prebaked_dir}", flush=True)
        return prebaked_dir

    cached = cache_dir / "corpus/v8-v7"
    if verify_v8_dir(cached):
        print(f"[v8] Using cached V8-v7 corpus: {cached}", flush=True)
        return cached

    if not allow_download:
        raise SystemExit(
            f"--suite v8 requires V8-v7 corpus (--v8-dir, pre-baked {DEFAULT_PREBAKED_V8}, or auto-download)"
        )

    cached.mkdir(parents=True, exist_ok=True)
    print(f"[v8] Downloading official V8-v7 ({V8_V7_TAG}) into {cached}", flush=True)
    for name, expected_sha in V8_V7_FILES.items():
        dest = cached / name
        if dest.is_file() and _sha256_file(dest) == expected_sha:
            continue
        url = f"{V8_V7_BASE_URL}/{name}"
        with urllib.request.urlopen(url, timeout=30) as resp:
            data = resp.read()
        actual_sha = hashlib.sha256(data).hexdigest()
        if actual_sha != expected_sha:
            raise RuntimeError(
                f"SHA-256 mismatch for {url}: got {actual_sha}, expected {expected_sha}"
            )
        dest.write_bytes(data)
    return cached


def _jetstream_head_matches(corpus_dir: Path) -> bool:
    if not (corpus_dir / "JetStreamDriver.js").is_file():
        return False
    try:
        head = subprocess.check_output(
            ["git", "-C", str(corpus_dir), "rev-parse", "HEAD"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        return head == JETSTREAM_REVISION
    except Exception:
        return False


def ensure_jetstream_corpus(
    explicit: Path | None,
    cache_dir: Path,
    allow_download: bool,
    prebaked_dir: Path | None = None,
) -> Path:
    """Resolve or sparse-clone pinned JetStream 3.0 corpus (WebKit/JetStream)."""
    if explicit is not None:
        resolved = explicit.resolve()
        if not (resolved / "JetStreamDriver.js").is_file():
            raise SystemExit(f"Invalid --jetstream-dir (missing JetStreamDriver.js): {resolved}")
        return resolved

    if prebaked_dir is not None and _jetstream_head_matches(prebaked_dir):
        print(f"[jetstream] Using pre-baked offline JetStream corpus: {prebaked_dir}", flush=True)
        return prebaked_dir

    cached = cache_dir / "corpus/JetStream"
    if _jetstream_head_matches(cached):
        print(f"[jetstream] Using cached JetStream corpus: {cached}", flush=True)
        return cached

    if not allow_download:
        raise SystemExit(
            f"--suite jetstream requires JetStream 3.0 corpus (--jetstream-dir, pre-baked {DEFAULT_PREBAKED_JETSTREAM}, or auto-download)"
        )

    if cached.exists():
        shutil.rmtree(cached)
    cached.parent.mkdir(parents=True, exist_ok=True)
    _run(
        [
            "git",
            "-c",
            "core.autocrlf=true",
            "clone",
            "--filter=blob:none",
            "--no-checkout",
            "--sparse",
            "--branch",
            JETSTREAM_BRANCH,
            JETSTREAM_REPO,
            str(cached),
        ]
    )
    _run(["git", "-C", str(cached), "config", "core.autocrlf", "true"])
    _run(["git", "-C", str(cached), "fetch", "--depth", "1", "origin", JETSTREAM_REVISION])
    _run(["git", "-C", str(cached), "sparse-checkout", "set", *JETSTREAM_SPARSE_DIRS])
    _run(["git", "-C", str(cached), "checkout", "--detach", JETSTREAM_REVISION])
    return cached


def prepare_jetstream_wasi_dir(repo: Path, corpus_dir: Path, cache_dir: Path) -> Path:
    """Build a flat prepared-jet directory for bench_wasm32.py JetStream-11 runs."""
    prep_root = cache_dir / "corpus/prepared-jet"
    stamp = prep_root / ".revision"
    if stamp.is_file() and stamp.read_text(encoding="utf-8").strip() == JETSTREAM_REVISION:
        if (prep_root / "deterministic-random.js").is_file():
            return prep_root

    bench_dir = repo / "vm/tools/common/bench"
    prep_root.mkdir(parents=True, exist_ok=True)
    for manifest_name in ("jetstream10.json", "jetstream-extra8.json"):
        manifest = json.loads((bench_dir / manifest_name).read_text(encoding="utf-8-sig"))
        for rel, expected_sha in manifest["files"].items():
            src = corpus_dir / rel
            if not src.is_file():
                raise RuntimeError(f"Missing JetStream file {rel} in {corpus_dir}")
            if _sha256_file(src) != expected_sha:
                raise RuntimeError(f"JetStream SHA-256 mismatch for {rel} in {corpus_dir}")
            if rel.endswith(".z"):
                dest = prep_root / rel[:-2]
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(zlib.decompress(src.read_bytes()))
            else:
                dest = prep_root / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dest)

    driver = (corpus_dir / "JetStreamDriver.js").read_text(encoding="utf-8")
    m = re.search(r"addDeterministicRandom\(\) \{\s*this\.add\(`(.*?)`\);", driver, re.S)
    if not m:
        raise RuntimeError("Failed to extract addDeterministicRandom() from JetStreamDriver.js")
    header = driver[: driver.index("*/") + 2]
    with (prep_root / "deterministic-random.js").open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(header + "\n" + m.group(1))
    with stamp.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(JETSTREAM_REVISION + "\n")
    return prep_root


def _default_repo() -> Path:
    docker_src = Path("/src")
    if (docker_src / "vm/CMakeLists.txt").is_file():
        return docker_src
    here = Path(__file__).resolve()
    for parent in here.parents:
        if (parent / "vm/CMakeLists.txt").is_file() and (parent / "quickjs.c").is_file():
            return parent
    return Path.cwd()


def _default_cache(repo: Path) -> Path:
    env_cache = os.environ.get("QJS_BENCH_CACHE")
    if env_cache:
        return Path(env_cache)
    docker_cache = Path("/cache")
    if docker_cache.is_dir() and os.access(docker_cache, os.W_OK):
        return docker_cache
    return repo / "build/bench-cache"


def _default_out(repo: Path) -> Path:
    docker_out = Path("/out")
    if docker_out.is_dir() and os.access(docker_out, os.W_OK):
        try:
            if docker_out.is_mount() or not os.access(repo, os.W_OK):
                return docker_out
        except OSError:
            pass
    return repo / "build/bench-out"


def _select_suite_peers(suite: str, mode: str, available: dict[str, Path]) -> list[str]:
    supported = SUITE_SUPPORTED_PEERS[(suite, mode)]
    selected = [p for p in supported if p in available]
    skipped = [p for p in available if p not in supported]
    if skipped:
        print(
            f"[{suite}/{mode}] Skipping unsupported peer(s) {', '.join(skipped)} "
            f"(supported for {suite}/{mode}: {', '.join(supported)})",
            file=sys.stderr,
            flush=True,
        )
    return selected


def _maybe_wrap_cpu_pin(cmd: list[str], cpu_pin: int | None) -> list[str]:
    if cpu_pin is not None and sys.platform.startswith("linux") and shutil.which("taskset"):
        return ["taskset", "-c", str(cpu_pin), *cmd]
    return cmd


def _run(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print("+", " ".join(shlex.quote(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def parse_csv_choices(
    raw: str,
    allowed: tuple[str, ...],
    flag: str,
    aliases: dict[str, str] | None = None,
) -> list[str]:
    items = [s.strip() for s in raw.split(",") if s.strip()]
    if aliases:
        items = [aliases.get(x, x) for x in items]
    if not items:
        raise SystemExit(f"{flag} requires at least one value from: {', '.join(allowed)}")
    if "all" in items and "all" in allowed:
        return [x for x in allowed if x != "all"]
    bad = [x for x in items if x not in allowed]
    if bad:
        raise SystemExit(
            f"Invalid {flag} value(s): {', '.join(bad)} (allowed: {', '.join(allowed)})"
        )
    seen: set[str] = set()
    out: list[str] = []
    for item in items:
        if item not in seen:
            seen.add(item)
            out.append(item)
    return out


def resolve_cpu_pin(requested: int | None) -> int | None:
    """Resolve a valid CPU core within the process/container affinity mask."""
    if not hasattr(os, "sched_getaffinity"):
        return requested
    try:
        allowed = sorted(os.sched_getaffinity(0))
    except OSError:
        return requested
    if not allowed:
        return requested
    if requested is not None:
        if requested in allowed:
            return requested
        print(
            f"[qjs-bench] Requested --cpu {requested} is outside allowed cpuset {allowed}; using CPU {allowed[0]}",
            file=sys.stderr,
            flush=True,
        )
        return allowed[0]
    return 2 if 2 in allowed else allowed[0]


def corpus_fingerprint(npm100_src: Path) -> str:
    """Compute a deterministic SHA-256 stamp for the pinned realworld-npm100 corpus and bundler."""
    rel_files = ["build_bundles.mjs", "manifest.json", "shim.mjs"] + sorted(
        f"workloads/{p.name}" for p in (npm100_src / "workloads").glob("*.mjs")
    )
    lines = []
    for rel in rel_files:
        data = (npm100_src / rel).read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        lines.append(f"{digest}  {rel}\n")
    return hashlib.sha256("".join(lines).encode("utf-8")).hexdigest()


def build_env_fingerprint(env: dict[str, str] | None = None) -> str:
    """Compute a deterministic SHA-256 digest of compiler/build-flag environment variables."""
    src_env = os.environ if env is None else env
    items: list[tuple[str, str]] = [(k, src_env.get(k, "")) for k in BUILD_ENV_VARS]
    for k in sorted(src_env):
        if k.startswith("QJS_") and not k.startswith(("QJS_BENCH_", "QJS_PREBAKED_")):
            items.append((k, src_env[k]))
    payload = json.dumps(items, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(payload).hexdigest()


def repo_has_verified_vcs(repo: Path) -> bool:
    """Return True iff repo is a valid Git worktree whose HEAD and status can be fingerprinted."""
    try:
        top = subprocess.check_output(
            ["git", "-C", str(repo), "rev-parse", "--show-toplevel"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        if not top or Path(top).resolve() != repo.resolve():
            return False
        subprocess.check_output(
            ["git", "-C", str(repo), "rev-parse", "--verify", "HEAD"],
            stderr=subprocess.DEVNULL,
            text=True,
        )
        return True
    except Exception:
        return False


def resolve_repo_build_key(repo: Path, env: dict[str, str] | None = None) -> tuple[str, bool]:
    """Return ``(build_key, cacheable)`` for built binaries.

    ``cacheable`` is ``True`` only when the repository is a verified Git worktree AND
    every tracked diff and untracked file was hashed without error. When ``False``
    (non-Git archive or unreadable file), callers must disable cross-run binary cache reuse.
    """
    host_os, arch = _host_os_arch()
    src_env = os.environ if env is None else env
    cc = src_env.get("CC", "default")
    cc_tag = Path(cc).stem
    env_tag = build_env_fingerprint(src_env)[:8]
    if repo_has_verified_vcs(repo):
        try:
            head = subprocess.check_output(
                ["git", "-C", str(repo), "rev-parse", "--short=12", "HEAD"],
                stderr=subprocess.DEVNULL,
                text=True,
            ).strip()
            status_raw = subprocess.check_output(
                ["git", "-C", str(repo), "status", "--porcelain=v1", "-uall", "-z"],
                stderr=subprocess.DEVNULL,
            )
            dirty_tag = ""
            if status_raw:
                diff = subprocess.check_output(
                    ["git", "-C", str(repo), "diff", "HEAD"],
                    stderr=subprocess.DEVNULL,
                )
                h = hashlib.sha256()
                h.update(status_raw)
                h.update(diff)
                tokens = status_raw.split(b"\0")
                idx = 0
                while idx < len(tokens):
                    entry = tokens[idx]
                    idx += 1
                    if not entry:
                        continue
                    code = entry[:2]
                    rel = entry[3:].decode("utf-8", errors="surrogateescape")
                    if code[:1] in {b"R", b"C"} or code[1:2] in {b"R", b"C"}:
                        idx += 1
                    if code == b"??":
                        untracked = repo / rel
                        if untracked.is_file():
                            h.update(b"U\0" + rel.encode("utf-8", errors="surrogateescape") + b"\0")
                            h.update(untracked.read_bytes())
                dirty_tag = "-d" + h.hexdigest()[:8]
            return f"{host_os}-{arch}-{cc_tag}-e{env_tag}-{head}{dirty_tag}", True
        except Exception:
            return f"{host_os}-{arch}-{cc_tag}-e{env_tag}-unverified", False
    return f"{host_os}-{arch}-{cc_tag}-e{env_tag}-nogit", False


def repo_build_key(repo: Path, env: dict[str, str] | None = None) -> str:
    """Compute a short cache key for built binaries based on git revision, dirty state, and build env."""
    return resolve_repo_build_key(repo, env)[0]


def resolve_npm100_work_dir(
    repo: Path,
    cache_dir: Path,
    node_bin: str,
    prebaked_dir: Path | None = None,
    only_slugs: str | None = None,
    rebuild_bundles: bool = False,
) -> Path:
    """Return a ready realworld-npm100 work dir (pre-baked -> cached -> freshly bundled)."""
    npm100_src = repo / "vm/tools/common/bench/realworld-npm100"
    want_fp = corpus_fingerprint(npm100_src)

    if not rebuild_bundles and prebaked_dir is not None:
        stamp = prebaked_dir / "corpus.sha256"
        if (prebaked_dir / "dist").is_dir() and stamp.is_file():
            if stamp.read_text(encoding="utf-8").strip() == want_fp:
                print(f"[npm100] Using pre-baked offline bundles: {prebaked_dir}", flush=True)
                return prebaked_dir

    cached = cache_dir / "realworld-npm100"
    stamp = cached / "corpus.sha256"
    if not rebuild_bundles and (cached / "dist").is_dir() and stamp.is_file():
        if stamp.read_text(encoding="utf-8").strip() == want_fp and not only_slugs:
            print(f"[npm100] Using cached bundles: {cached}", flush=True)
            return cached

    cmd = [
        node_bin,
        str(npm100_src / "build_bundles.mjs"),
        "--work-dir",
        str(cached),
        "--install",
    ]
    if only_slugs:
        cmd += ["--only", only_slugs]
    _run(cmd, cwd=repo)
    if not only_slugs:
        with stamp.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(want_fp + "\n")
    return cached


def _artifact_stamp_path(artifact: Path) -> Path:
    return artifact.with_name(artifact.name + ".build-key")


def _stamp_matches(artifact: Path, expected_key: str) -> bool:
    stamp = _artifact_stamp_path(artifact)
    return (
        artifact.is_file()
        and stamp.is_file()
        and stamp.read_text(encoding="utf-8").strip() == expected_key
    )


def _write_stamp(artifact: Path, expected_key: str) -> None:
    with _artifact_stamp_path(artifact).open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(expected_key + "\n")


def _build_cmake_native(
    src_dir: Path,
    build_dir: Path,
    extra_args: list[str],
    target: str,
    out_bin: Path,
    jobs: int,
    rebuild: bool,
    *,
    expect_native_backend: bool = False,
    expect_baseline_jit: bool | None = None,
) -> Path:
    host_os, _ = _host_os_arch()
    env = os.environ.copy()
    if host_os == "linux":
        env.setdefault("CC", shutil.which("gcc-13") or shutil.which("cc") or "cc")
        env.setdefault("CXX", shutil.which("g++-13") or shutil.which("c++") or "c++")

    use_ninja = bool(shutil.which("ninja")) and (
        host_os != "windows"
        or bool(shutil.which("cl") or shutil.which("gcc") or shutil.which("clang"))
    )
    cfg_payload = {
        "src_dir": str(src_dir.resolve()),
        "target": target,
        "extra_args": list(extra_args),
        "use_ninja": use_ninja,
        "expect_native_backend": expect_native_backend,
        "expect_baseline_jit": expect_baseline_jit,
        "env_fp": build_env_fingerprint(env),
    }
    want_key = hashlib.sha256(
        json.dumps(cfg_payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
    ).hexdigest()

    if not rebuild and _stamp_matches(out_bin, want_key):
        return out_bin
    if build_dir.exists() and (rebuild or not _stamp_matches(out_bin, want_key)):
        shutil.rmtree(build_dir)
    build_dir.mkdir(parents=True, exist_ok=True)
    cfg_cmd = [
        "cmake",
        "-S",
        str(src_dir),
        "-B",
        str(build_dir),
        f"-DPython3_EXECUTABLE={sys.executable}",
    ]
    if use_ninja:
        cfg_cmd += ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"]
    elif host_os != "windows":
        cfg_cmd += ["-DCMAKE_BUILD_TYPE=Release"]
    cfg_cmd += ["-DQJS_BUILD_CLI=ON", *extra_args]
    _run(cfg_cmd, env=env)

    if expect_native_backend:
        backend_json = build_dir / "interpreter-backend.json"
        if backend_json.is_file():
            binfo = json.loads(backend_json.read_text(encoding="utf-8"))
            if binfo.get("effective") == "PORTABLE":
                raise RuntimeError(
                    f"Native Turbo peer build unexpectedly fell back to PORTABLE "
                    f"(reason: {binfo.get('fallback_reason')!r}; ensure Ninja is installed)"
                )
    if expect_baseline_jit is not None:
        bp_json = build_dir / "generated/backports/BACKPORTS.json"
        if bp_json.is_file():
            bp_info = json.loads(bp_json.read_text(encoding="utf-8"))
            if bool(bp_info.get("baseline_jit")) != expect_baseline_jit:
                raise RuntimeError(
                    f"Expected baseline_jit={expect_baseline_jit} in {bp_json}, got {bp_info}"
                )

    bld_cmd = ["cmake", "--build", str(build_dir), "--parallel", str(jobs), "--target", target]
    if not use_ninja and host_os == "windows":
        bld_cmd += ["--config", "Release"]
    _run(bld_cmd, env=env)

    exe_name = "qjs.exe" if host_os == "windows" else "qjs"
    candidates = [build_dir / exe_name, build_dir / "Release" / exe_name]
    built = next((p for p in candidates if p.is_file()), None)
    if built is None:
        raise RuntimeError(f"Expected native binary not found in {[str(p) for p in candidates]}")
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(built, out_bin)
    _write_stamp(out_bin, want_key)
    return out_bin


def build_native_peers(
    repo: Path,
    cache_dir: Path,
    build_key: str,
    peers: list[str],
    jobs: int,
    rebuild: bool,
    bellard_bin: Path | None,
    bellard_src: Path | None,
    ng_bin: Path | None = None,
    ng_src: Path | None = None,
    force_ng_src_build: bool = False,
    force_bellard_src_build: bool = False,
) -> dict[str, Path]:
    """Build or reuse matched Release native peer binaries for the 5-way comparison."""
    host_os, _ = _host_os_arch()
    ext = ".exe" if host_os == "windows" else ""
    root = cache_dir / "builds" / build_key / "native"
    bin_dir = root / "bin"
    built: dict[str, Path] = {}

    if "turbo-tjit" in peers:
        built["turbo-tjit"] = _build_cmake_native(
            repo / "vm",
            root / "turbo-tjit",
            ["-DQJS_FRAME_BACKEND=AUTO", "-DQJS_BASELINE_JIT=ON", "-DQJS_FRAME_BUILD_TESTS=OFF"],
            "qjs_exe",
            bin_dir / f"qjs-turbo-tjit{ext}",
            jobs,
            rebuild,
            expect_native_backend=True,
            expect_baseline_jit=True,
        )

    if "turbo-tvm" in peers:
        built["turbo-tvm"] = _build_cmake_native(
            repo / "vm",
            root / "turbo-tvm",
            ["-DQJS_FRAME_BACKEND=AUTO", "-DQJS_BASELINE_JIT=OFF", "-DQJS_FRAME_BUILD_TESTS=OFF"],
            "qjs_exe",
            bin_dir / f"qjs-turbo-tvm{ext}",
            jobs,
            rebuild,
            expect_native_backend=True,
            expect_baseline_jit=False,
        )

    if "portable" in peers:
        built["portable"] = _build_cmake_native(
            repo / "vm",
            root / "portable",
            [
                "-DQJS_FRAME_BACKEND=PORTABLE",
                "-DQJS_BASELINE_JIT=OFF",
                "-DQJS_FRAME_BUILD_TESTS=OFF",
            ],
            "qjs_exe",
            bin_dir / f"qjs-portable{ext}",
            jobs,
            rebuild,
        )

    if "ng" in peers:
        if not force_ng_src_build and ng_bin and ng_bin.is_file():
            built["ng"] = ng_bin
        elif ng_src and ng_src.is_dir():
            extra_ng = ["-DQJS_BUILD_EXAMPLES=OFF"]
            if (ng_src / "vm/CMakeLists.txt").is_file() and (ng_src / "quickjs.c").is_file():
                extra_ng.append("-DQJS_ENABLE_TURBO=OFF")
            built["ng"] = _build_cmake_native(
                ng_src,
                root / "ng",
                extra_ng,
                "qjs_exe",
                bin_dir / f"qjs-ng{ext}",
                jobs,
                rebuild,
            )
        else:
            print(
                "[native] QuickJS-NG latest source unavailable (--no-download); "
                "falling back to in-tree stock QuickJS-NG (-DQJS_ENABLE_TURBO=OFF)",
                file=sys.stderr,
                flush=True,
            )
            built["ng"] = _build_cmake_native(
                repo,
                root / "ng",
                ["-DQJS_ENABLE_TURBO=OFF", "-DQJS_BUILD_EXAMPLES=OFF"],
                "qjs_exe",
                bin_dir / f"qjs-ng{ext}",
                jobs,
                rebuild,
            )

    if "bellard" in peers:
        if not force_bellard_src_build and bellard_bin and bellard_bin.is_file():
            built["bellard"] = bellard_bin
        elif bellard_src and bellard_src.is_dir() and host_os != "windows":
            dst = bin_dir / "qjs-bellard"
            cc = (
                os.environ.get("CC")
                or (shutil.which("gcc-13") if host_os == "linux" else shutil.which("cc"))
                or "cc"
            )
            bellard_key = hashlib.sha256(
                json.dumps(
                    {
                        "cc": cc,
                        "bellard_src": str(bellard_src.resolve()),
                        "env_fp": build_env_fingerprint(),
                    },
                    sort_keys=True,
                ).encode("utf-8")
            ).hexdigest()
            if rebuild or not _stamp_matches(dst, bellard_key):
                _run(["make", "-C", str(bellard_src), "clean"])
                _run(
                    [
                        "make",
                        "-C",
                        str(bellard_src),
                        f"-j{jobs}",
                        f"CC={cc}",
                        "CONFIG_LTO=",
                        "CFLAGS_OPT=$(CFLAGS) -O3 -DNDEBUG",
                        "qjs",
                    ]
                )
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(bellard_src / "qjs", dst)
                _write_stamp(dst, bellard_key)
            built["bellard"] = dst
        else:
            print(
                "[native] Skipping 'bellard' peer (Bellard source unavailable or unsupported on Windows MSVC)",
                file=sys.stderr,
                flush=True,
            )

    return built


def build_wasi_peers(
    repo: Path,
    cache_dir: Path,
    build_key: str,
    peers: list[str],
    wasi_sdk: Path,
    bellard_src: Path | None,
    jobs: int,
    rebuild: bool,
    ng_src: Path | None = None,
) -> dict[str, Path]:
    """Build or reuse matched WASI peer binaries via vm/tools/wasm/build_wasi_peers.py."""
    root = cache_dir / "builds" / build_key / "wasi"
    out_dir = root / "bin"
    # On Wasm32, WJIT is enabled by default for both WASM32_TURBO (TVM) and PORTABLE;
    # keep the 4-way WASI cohort: turbo-tjit (TVM+WJIT), portable (PORTABLE+WJIT), bellard, ng.
    wasi_eligible = [p for p in peers if p != "turbo-tvm"]
    wanted = [p for p in wasi_eligible if p != "bellard" or (bellard_src and bellard_src.is_dir())]
    if "bellard" in peers and "bellard" not in wanted:
        print(
            "[wasi] Skipping 'bellard' peer (pass --bellard-src or allow download to include it)",
            file=sys.stderr,
            flush=True,
        )

    expected = {p: out_dir / f"qjs-wasm-{p}.wasm" for p in wanted}
    wasi_builder = repo / "vm/tools/wasm/build_wasi_peers.py"
    wasi_builder_sha = _sha256_file(wasi_builder) if wasi_builder.is_file() else ""
    peer_keys = {
        p: hashlib.sha256(
            json.dumps(
                {
                    "peer": p,
                    "wasi_sdk": str(wasi_sdk.resolve()),
                    "builder_sha": wasi_builder_sha,
                    "ng_src": str(ng_src.resolve()) if (p == "ng" and ng_src) else "",
                    "bellard_src": str(bellard_src.resolve())
                    if (p == "bellard" and bellard_src)
                    else "",
                    "env_fp": build_env_fingerprint(),
                },
                sort_keys=True,
            ).encode("utf-8")
        ).hexdigest()
        for p in wanted
    }
    stale = [p for p in wanted if rebuild or not _stamp_matches(expected[p], peer_keys[p])]
    if not stale:
        return expected

    for p in stale:
        peer_build = root / "build" / p
        if peer_build.exists():
            shutil.rmtree(peer_build)

    cmd = [
        sys.executable,
        "-B",
        str(wasi_builder),
        "--wasi-sdk",
        str(wasi_sdk),
        "--build-root",
        str(root / "build"),
        "--out-dir",
        str(out_dir),
        "--only",
        ",".join(stale),
        "--jobs",
        str(jobs),
    ]
    if ng_src and ng_src.is_dir() and "ng" in stale:
        cmd += ["--ng-src", str(ng_src)]
    if bellard_src and bellard_src.is_dir() and "bellard" in stale:
        cmd += ["--bellard-src", str(bellard_src)]
    _run(cmd, cwd=repo)
    for p in stale:
        _write_stamp(expected[p], peer_keys[p])
    return expected


def _find_peer_static_lib(peer_build_dir: Path) -> Path:
    """Locate built libqjs.a or qjs.lib inside a peer CMake build tree."""
    for rel in (
        "libqjs.a",
        "qjs.lib",
        "Release/qjs.lib",
        "vm/libqjs.a",
        "vm/qjs.lib",
        "vm/Release/qjs.lib",
    ):
        cand = peer_build_dir / rel
        if cand.is_file():
            return cand
    raise FileNotFoundError(f"Expected static library libqjs.a/qjs.lib in {peer_build_dir}")


def build_nsh_jscall_native_peers(
    repo: Path,
    cache_dir: Path,
    build_key: str,
    peers: list[str],
    jobs: int,
    rebuild: bool,
    ng_src: Path | None = None,
) -> dict[str, Path]:
    """Compile nsh_root_jscall_microbench.c against each built native peer's libqjs."""
    host_os, _ = _host_os_arch()
    ext = ".exe" if host_os == "windows" else ""
    env = os.environ.copy()
    if host_os == "linux":
        env.setdefault("CC", shutil.which("gcc-13") or shutil.which("cc") or "cc")
        env.setdefault("CXX", shutil.which("g++-13") or shutil.which("c++") or "c++")
    use_ninja = bool(shutil.which("ninja")) and (
        host_os != "windows"
        or bool(shutil.which("cl") or shutil.which("gcc") or shutil.which("clang"))
    )
    root = cache_dir / "builds" / build_key / "native"
    bin_dir = root / "bin"
    bench_src = repo / "vm/tools/common/bench/nsh_root_jscall_microbench.c"
    bench_sha = _sha256_file(bench_src)
    built: dict[str, Path] = {}

    for peer in peers:
        try:
            peer_lib = _find_peer_static_lib(root / peer)
        except FileNotFoundError:
            if peer == "ng":
                src = ng_src if (ng_src and ng_src.is_dir()) else repo
                extra_ng = ["-DQJS_BUILD_EXAMPLES=OFF"]
                if (src / "vm/CMakeLists.txt").is_file() and (src / "quickjs.c").is_file():
                    extra_ng.append("-DQJS_ENABLE_TURBO=OFF")
                _build_cmake_native(
                    src,
                    root / "ng",
                    extra_ng,
                    "qjs_exe",
                    bin_dir / f"qjs-ng{ext}",
                    jobs,
                    rebuild,
                )
                peer_lib = _find_peer_static_lib(root / "ng")
            else:
                raise
        lib_sha = _sha256_file(peer_lib)
        out_bin = bin_dir / f"nsh-jscall-{peer}{ext}"
        want_key = hashlib.sha256(
            json.dumps(
                {
                    "peer": peer,
                    "bench_sha": bench_sha,
                    "lib_sha": lib_sha,
                    "use_ninja": use_ninja,
                    "env_fp": build_env_fingerprint(env),
                },
                sort_keys=True,
                separators=(",", ":"),
            ).encode("utf-8")
        ).hexdigest()
        if not rebuild and _stamp_matches(out_bin, want_key):
            built[peer] = out_bin
            continue
        wrap_src = root / f"nsh-jscall-src-{peer}"
        wrap_bld = root / f"nsh-jscall-bld-{peer}"
        if wrap_bld.exists():
            shutil.rmtree(wrap_bld)
        wrap_src.mkdir(parents=True, exist_ok=True)
        wrap_bld.mkdir(parents=True, exist_ok=True)
        cmake_txt = (
            "cmake_minimum_required(VERSION 3.16)\n"
            "project(qjs_nsh_jscall_bench C)\n"
            f'add_executable(nsh_bench "{bench_src.resolve().as_posix()}")\n'
            "target_compile_features(nsh_bench PRIVATE c_std_11)\n"
            f'target_include_directories(nsh_bench PRIVATE "{repo.resolve().as_posix()}")\n'
            f'target_link_libraries(nsh_bench PRIVATE "{peer_lib.resolve().as_posix()}")\n'
            "if(UNIX AND NOT APPLE)\n"
            "  target_link_libraries(nsh_bench PRIVATE m dl pthread)\n"
            "elseif(APPLE)\n"
            "  target_link_libraries(nsh_bench PRIVATE m)\n"
            "endif()\n"
        )
        with (wrap_src / "CMakeLists.txt").open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(cmake_txt)
        cfg_cmd = ["cmake", "-S", str(wrap_src), "-B", str(wrap_bld)]
        if use_ninja:
            cfg_cmd += ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"]
        elif host_os != "windows":
            cfg_cmd += ["-DCMAKE_BUILD_TYPE=Release"]
        _run(cfg_cmd, env=env)
        bld_cmd = ["cmake", "--build", str(wrap_bld), "--parallel", str(jobs)]
        if not use_ninja and host_os == "windows":
            bld_cmd += ["--config", "Release"]
        _run(bld_cmd, env=env)
        exe_name = f"nsh_bench{ext}"
        candidates = [wrap_bld / exe_name, wrap_bld / "Release" / exe_name]
        produced = next((p for p in candidates if p.is_file()), None)
        if produced is None:
            raise RuntimeError(f"Expected nsh_bench binary not found in {candidates}")
        out_bin.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(produced, out_bin)
        _write_stamp(out_bin, want_key)
        built[peer] = out_bin
    return built


def build_nsh_jscall_wasi_peers(
    repo: Path,
    cache_dir: Path,
    build_key: str,
    peers: list[str],
    wasi_sdk: Path,
    rebuild: bool,
) -> dict[str, Path]:
    """Compile nsh_root_jscall_microbench.c against each built WASI peer's libqjs.a."""
    root = cache_dir / "builds" / build_key / "wasi"
    out_dir = root / "bin"
    bench_src = repo / "vm/tools/common/bench/nsh_root_jscall_microbench.c"
    bench_sha = _sha256_file(bench_src)
    clang = wasi_sdk / ("bin/clang.exe" if sys.platform.startswith("win") else "bin/clang")
    sysroot = wasi_sdk / "share/wasi-sysroot"
    built: dict[str, Path] = {}

    for peer in peers:
        peer_lib = _find_peer_static_lib(root / "build" / peer)
        lib_sha = _sha256_file(peer_lib)
        out_wasm = out_dir / f"nsh-jscall-wasm-{peer}.wasm"
        want_key = hashlib.sha256(
            json.dumps(
                {
                    "peer": peer,
                    "bench_sha": bench_sha,
                    "lib_sha": lib_sha,
                    "wasi_sdk": str(wasi_sdk.resolve()),
                },
                sort_keys=True,
                separators=(",", ":"),
            ).encode("utf-8")
        ).hexdigest()
        if not rebuild and _stamp_matches(out_wasm, want_key):
            built[peer] = out_wasm
            continue
        out_wasm.parent.mkdir(parents=True, exist_ok=True)
        _run(
            [
                str(clang),
                f"--sysroot={sysroot}",
                "-std=c11",
                "-O3",
                "-DNDEBUG",
                f"-I{repo}",
                str(bench_src),
                str(peer_lib),
                "-Wl,-z,stack-size=2097152",
                "-lm",
                "-o",
                str(out_wasm),
            ]
        )
        _write_stamp(out_wasm, want_key)
        built[peer] = out_wasm
    return built


def print_v8_summary(title: str, json_path: Path) -> None:
    data = json.loads(json_path.read_text(encoding="utf-8"))
    v8 = data.get("suites", {}).get("v8", {})
    if not v8:
        return
    ng_score = None
    for k, v in v8.items():
        if k.endswith("ng") and isinstance(v, dict):
            ng_score = v.get("median_score")
            break
    print(f"\n=== {title} (V8-v7, higher score is better) ===")
    print(f"{'Engine':<22} {'Score':>10} {'Peak RSS MiB':>13} {'vs NG':>8}")
    print("-" * 57)
    for name, row in v8.items():
        sc = row.get("median_score")
        rss = row.get("peak_rss_mib")
        ratio = f"{(sc / ng_score):.2f}x" if (ng_score and sc) else "-"
        rss_s = f"{rss:.1f}" if isinstance(rss, (int, float)) else "-"
        print(f"{name:<22} {sc:>10.1f} {rss_s:>13} {ratio:>8}")
    print()


def print_jetstream10_summary(title: str, report_path: Path) -> None:
    data = json.loads(report_path.read_text(encoding="utf-8"))
    summary = data.get("summary", {})
    cases = data.get("cases", [])
    if not summary or not cases:
        return
    geomeans: dict[str, float] = {}
    for img, per_case in summary.items():
        vals = [per_case[c]["ms"] for c in cases if c in per_case and per_case[c]["ms"] > 0]
        if len(vals) == len(cases):
            geomeans[img] = math.exp(sum(math.log(v) for v in vals) / len(vals))
    ng_gm = geomeans.get("ng")
    print(f"\n=== {title} ({len(cases)} workloads, lower ms is better) ===")
    print(f"{'Engine':<22} {'Geomean ms':>12} {'Cases':>8} {'vs NG':>8}")
    print("-" * 54)
    for img in summary:
        gm = geomeans.get(img)
        n_ok = len(summary[img])
        gm_s = f"{gm:.2f}" if gm is not None else "-"
        ratio = f"{(ng_gm / gm):.2f}x" if (ng_gm and gm) else "-"
        print(f"{img:<22} {gm_s:>12} {f'{n_ok}/{len(cases)}':>8} {ratio:>8}")
    print()


def print_wasm_bench_summary(title: str, json_path: Path) -> None:
    data = json.loads(json_path.read_text(encoding="utf-8"))
    runtimes = data.get("runtimes", {})
    if not runtimes:
        return
    print(f"\n=== {title} ===")
    for rt_name, suites in runtimes.items():
        if "v8" in suites:
            ng_sc = suites["v8"].get("ng", {}).get("median_score")
            print(f"  [{rt_name}] V8-v7 (higher is better):")
            for eng, row in suites["v8"].items():
                sc = row.get("median_score")
                ratio = f" ({sc / ng_sc:.2f}x NG)" if (ng_sc and sc) else ""
                print(f"    {eng:<12} {sc:>8.1f}{ratio}")
        if "jetstream11" in suites:
            js = suites["jetstream11"]
            gms: dict[str, float] = {}
            for eng, row in js.items():
                if not isinstance(row, dict):
                    continue
                gm = row.get("geomean_ms")
                if not isinstance(gm, (int, float)):
                    cases = row.get("cases")
                    if isinstance(cases, dict):
                        vals = [v for v in cases.values() if isinstance(v, (int, float)) and v > 0]
                        if vals:
                            gm = math.exp(sum(math.log(v) for v in vals) / len(vals))
                if isinstance(gm, (int, float)) and gm > 0:
                    gms[eng] = float(gm)
            ng_gm = gms.get("ng")
            print(f"  [{rt_name}] JetStream-11 geomean ms (lower is better):")
            for eng, gm in gms.items():
                ratio = f" ({ng_gm / gm:.2f}x NG)" if ng_gm else ""
                print(f"    {eng:<12} {gm:>8.2f} ms{ratio}")
    print()


def print_micro56_summary(title: str, json_path: Path) -> None:
    data = json.loads(json_path.read_text(encoding="utf-8"))
    micro = data.get("suites", {}).get("micro56", {})
    if not micro:
        return
    ng_gm = None
    for k, v in micro.items():
        if k.endswith("ng") and isinstance(v, dict):
            ng_gm = v.get("median_geomean_ns")
            break
    print(f"\n=== {title} (micro56, lower ns/op is better) ===")
    print(
        f"{'Engine':<22} {'Geomean ns/op':>14} {'Total ns':>12} {'Peak RSS MiB':>13} {'vs NG':>8}"
    )
    print("-" * 73)
    for name, row in micro.items():
        gm = row.get("median_geomean_ns")
        tot = row.get("median_total_ns")
        rss = row.get("peak_rss_mib")
        ratio = f"{(ng_gm / gm):.2f}x" if (ng_gm and gm) else "-"
        rss_s = f"{rss:.1f}" if isinstance(rss, (int, float)) else "-"
        print(f"{name:<22} {gm:>14.2f} {tot:>12.1f} {rss_s:>13} {ratio:>8}")
    print()


def print_nsh_jscall_summary(title: str, json_path: Path) -> None:
    data = json.loads(json_path.read_text(encoding="utf-8"))
    nsh = data.get("suites", {}).get("nsh_jscall", {})
    if not nsh:
        return
    ng_rgm = None
    for k, v in nsh.items():
        if k.endswith("ng") and isinstance(v, dict):
            ng_rgm = v.get("median_reactive_geomean_ns")
            break
    print(f"\n=== {title} (nsh_jscall, lower ns is better) ===")
    print(
        f"{'Engine':<18} {'All GM':>8} {'React GM':>9} {'leaf(0a)':>9} {'loop(0c)':>9} "
        f"{'thunk(1)':>9} {'get(2)':>8} {'mount(3)':>9} {'vs NG':>7}"
    )
    print("-" * 95)
    for name, row in nsh.items():
        gm = row.get("median_geomean_ns")
        rgm = row.get("median_reactive_geomean_ns")
        c = row.get("cases", {})
        ratio = f"{(ng_rgm / rgm):.2f}x" if (ng_rgm and rgm) else "-"
        print(
            f"{name:<18} {gm:>8.1f} {rgm:>9.1f} {c.get('leaf_floor', 0):>9.1f} "
            f"{c.get('js_loop_closure_leaf', 0):>9.1f} {c.get('reactive_thunk', 0):>9.1f} "
            f"{c.get('prop_getter_thunk', 0):>8.1f} {c.get('mount_component', 0):>9.1f} {ratio:>7}"
        )
    print()


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="One-command QuickJS-Turbo benchmark bootstrapper (Native, WASI, Docker)"
    )
    ap.add_argument(
        "--repo",
        type=Path,
        default=None,
        help="Path to quickjs-turbo checkout (default: /src in Docker or current repo)",
    )
    ap.add_argument(
        "--cache-dir",
        type=Path,
        default=None,
        help="Persistent cache for built engines, downloaded toolchains, and npm100 bundles",
    )
    ap.add_argument(
        "--out-dir",
        type=Path,
        default=None,
        help="Directory for JSON/Markdown reports (default: /out if mounted, else <repo>/build/bench-out)",
    )
    ap.add_argument(
        "--suite",
        default="micro56",
        help="Comma list of suites to run: v8, micro56, nsh_jscall, jetstream, npm100, all (default: micro56)",
    )
    ap.add_argument(
        "--mode",
        default="native",
        help="Comma list of execution modes: native, wasm, all (default: native)",
    )
    ap.add_argument(
        "--peers",
        default="turbo-tjit,turbo-tvm,portable,bellard,ng",
        help="Comma list of peers: turbo-tjit,turbo-tvm,portable,bellard,ng (default: all five; alias: turbo=turbo-tjit)",
    )
    ap.add_argument("--runs", type=int, default=3, help="Median run count for micro56 (default: 3)")
    ap.add_argument(
        "--blocks",
        type=int,
        default=2,
        help="Alternating forward/reverse block count for npm100 (default: 2)",
    )
    ap.add_argument(
        "--cpu",
        type=int,
        default=None,
        help="Optional explicit CPU core pin (defaults to CPU 2 if in affinity mask, else first allowed CPU)",
    )
    ap.add_argument(
        "--wasm-runtimes",
        default="wasmtime,node",
        help="WASI runtimes for npm100 wasm mode: wasmtime,node (default: wasmtime,node)",
    )
    ap.add_argument(
        "--only",
        default=None,
        help="Optional comma-separated npm100 package slugs for fast smoke tests (e.g. acorn,marked)",
    )
    ap.add_argument(
        "--verify-only",
        action="store_true",
        help="For npm100, run 100/100 differential correctness verification without timing blocks",
    )
    ap.add_argument(
        "--fetch-bellard",
        action="store_true",
        help=f"Deprecated no-op: Bellard QuickJS {BELLARD_VERSION} is fetched automatically unless --no-download is set",
    )
    ap.add_argument(
        "--ng-ref",
        default=None,
        help=f"Optional git ref (e.g. master) for quickjs-ng/quickjs (default: pinned v{NG_VERSION})",
    )
    ap.add_argument(
        "--bellard-ref",
        default=None,
        help=f"Optional git ref (e.g. master) for bellard/quickjs (default: official {BELLARD_VERSION} archive)",
    )
    ap.add_argument(
        "--no-download",
        action="store_true",
        help="Disable automatic toolchain and upstream engine downloads (WASI SDK / Wasmtime / QuickJS-NG / Bellard)",
    )
    ap.add_argument(
        "--rebuild",
        action="store_true",
        help="Force rebuilding engine binaries instead of reusing cached builds",
    )
    ap.add_argument(
        "--rebuild-bundles",
        action="store_true",
        help="Force reinstalling/rebundling npm100 packages instead of using pre-baked/cached bundles",
    )
    ap.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 4))
    ap.add_argument(
        "--wasi-sdk",
        type=Path,
        default=None,
        help="Path to WASI SDK root (default: $WASI_SDK or auto-downloaded into cache)",
    )
    ap.add_argument(
        "--wasmtime",
        default=None,
        help="Path to wasmtime executable (default: $WASMTIME, PATH, or auto-downloaded into cache)",
    )
    ap.add_argument(
        "--node",
        default=shutil.which("node"),
        help="Path to Node.js executable (default: PATH)",
    )
    ap.add_argument(
        "--v8-dir",
        type=Path,
        default=None,
        help="Path to V8-v7 benchmark directory (default: pre-baked or auto-downloaded into cache)",
    )
    ap.add_argument(
        "--jetstream-dir",
        type=Path,
        default=None,
        help="Path to JetStream 3.0 git checkout (default: pre-baked or auto-cloned into cache)",
    )
    ap.add_argument(
        "--jetstream-cases",
        default=None,
        help="Optional comma-separated JetStream-10 case subset for fast Native runs (e.g. Air,delta-blue)",
    )
    ap.add_argument(
        "--ng-src",
        type=Path,
        default=None,
        help="Path to QuickJS-NG source tree (default: $NG_SRC or auto-downloaded latest v0.19.0)",
    )
    ap.add_argument(
        "--ng-bin",
        type=Path,
        default=Path(os.environ["NG_BIN"]) if os.environ.get("NG_BIN") else None,
        help="Path to prebuilt native QuickJS-NG binary (default: $NG_BIN)",
    )
    ap.add_argument(
        "--bellard-src",
        type=Path,
        default=None,
        help="Path to Bellard QuickJS source tree (default: $BELLARD_SRC or auto-downloaded latest archive)",
    )
    ap.add_argument(
        "--bellard-bin",
        type=Path,
        default=Path(os.environ["BELLARD_BIN"]) if os.environ.get("BELLARD_BIN") else None,
        help="Path to prebuilt native Bellard QuickJS binary (default: $BELLARD_BIN)",
    )
    ap.add_argument(
        "--shell",
        action="store_true",
        help="Launch an interactive bash shell inside the configured benchmark environment",
    )
    return ap


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if args.shell:
        os.execvp("bash", ["bash"])

    repo = (args.repo or _default_repo()).resolve()
    if not (repo / "vm/CMakeLists.txt").is_file():
        raise SystemExit(
            f'QuickJS-Turbo checkout not found at {repo}. Mount your repo with: -v "$PWD":/src'
        )

    cache_dir = (args.cache_dir or _default_cache(repo)).resolve()
    out_dir = (args.out_dir or _default_out(repo)).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    suites = parse_csv_choices(args.suite, ALL_SUITES, "--suite")
    modes = parse_csv_choices(args.mode, ("native", "wasm", "all"), "--mode")
    peers = parse_csv_choices(args.peers, ALL_PEERS, "--peers", aliases=PEER_ALIASES)
    cpu_pin = resolve_cpu_pin(args.cpu)
    allow_download = not args.no_download

    build_key, cacheable = resolve_repo_build_key(repo)
    effective_rebuild = args.rebuild or not cacheable
    if not cacheable and not args.rebuild:
        print(
            "[qjs-bench] Source tree fingerprint could not be verified (non-Git or unreadable file); "
            "disabling cross-run binary cache reuse",
            file=sys.stderr,
            flush=True,
        )
    run_bench = repo / "vm/tools/common/bench/run_bench.py"
    bench_wasm = repo / "vm/tools/wasm/bench_wasm32.py"
    jetstream10 = repo / "vm/tools/common/bench/jetstream10.py"
    ng_src = (
        ensure_ng_src(args.ng_src, cache_dir, args.ng_ref, allow_download)
        if "ng" in peers
        else None
    )
    bellard_src = (
        ensure_bellard_src(args.bellard_src, cache_dir, args.bellard_ref, allow_download)
        if "bellard" in peers
        else None
    )
    force_ng_src_build = bool(args.ng_src or args.ng_ref)
    force_bellard_src_build = bool(args.bellard_src or args.bellard_ref)

    print(
        f"[qjs-bench] repo={repo} suites={suites} modes={modes} peers={peers} cpu={cpu_pin} build_key={build_key}",
        flush=True,
    )

    native_bins: dict[str, Path] = {}
    if "native" in modes:
        native_bins = build_native_peers(
            repo,
            cache_dir,
            build_key,
            peers,
            args.jobs,
            effective_rebuild,
            args.bellard_bin,
            bellard_src,
            ng_bin=args.ng_bin,
            ng_src=ng_src,
            force_ng_src_build=force_ng_src_build,
            force_bellard_src_build=force_bellard_src_build,
        )

    wasi_bins: dict[str, Path] = {}
    wasi_sdk: Path | None = None
    wasmtime_bin: str | None = None
    if "wasm" in modes:
        wasi_sdk = ensure_wasi_sdk(args.wasi_sdk, cache_dir, allow_download)
        wasmtime_bin = ensure_wasmtime(args.wasmtime, cache_dir, allow_download)
        wasi_bins = build_wasi_peers(
            repo,
            cache_dir,
            build_key,
            peers,
            wasi_sdk,
            bellard_src,
            args.jobs,
            effective_rebuild,
            ng_src=ng_src,
        )

    host_os, _ = _host_os_arch()
    native_target = (
        "windows" if host_os == "windows" else ("macos" if host_os == "macos" else "linux")
    )

    v8_dir: Path | None = None
    if "v8" in suites:
        prebaked_v8_env = os.environ.get("QJS_PREBAKED_V8")
        prebaked_v8 = Path(prebaked_v8_env) if prebaked_v8_env else DEFAULT_PREBAKED_V8
        v8_dir = ensure_v8_corpus(args.v8_dir, cache_dir, allow_download, prebaked_dir=prebaked_v8)

    jet_corpus: Path | None = None
    if "jetstream" in suites:
        prebaked_jet_env = os.environ.get("QJS_PREBAKED_JETSTREAM")
        prebaked_jet = Path(prebaked_jet_env) if prebaked_jet_env else DEFAULT_PREBAKED_JETSTREAM
        jet_corpus = ensure_jetstream_corpus(
            args.jetstream_dir, cache_dir, allow_download, prebaked_dir=prebaked_jet
        )

    if "v8" in suites:
        assert v8_dir is not None
        if "native" in modes:
            v8_native_peers = _select_suite_peers("v8", "native", native_bins)
            engine_specs = [f"{name}={native_bins[name]}" for name in v8_native_peers]
            out_json = out_dir / "v8-native.json"
            cmd = [
                sys.executable,
                "-B",
                str(run_bench),
                "--target",
                native_target,
                "--suites",
                "v8",
                "--v8-dir",
                str(v8_dir),
                "--runs",
                str(args.runs),
                "--out",
                str(out_json),
            ]
            if cpu_pin is not None:
                cmd += ["--cpu", str(cpu_pin)]
            for spec in engine_specs:
                cmd += ["--engine", spec]
            _run(cmd, cwd=repo)
            print_v8_summary("Native V8-v7", out_json)

        if "wasm" in modes:
            assert wasmtime_bin is not None
            out_json = out_dir / "v8-wasm.json"
            wasm_rts = [
                r.strip()
                for r in args.wasm_runtimes.split(",")
                if r.strip() and (r.strip() != "node" or args.node)
            ] or ["wasmtime"]
            v8_wasm_peers = _select_suite_peers("v8", "wasm", wasi_bins)
            cmd = [
                sys.executable,
                "-B",
                str(bench_wasm),
                "--only",
                "perf",
                "--suites",
                "v8",
                "--v8-dir",
                str(v8_dir),
                "--wasmtime",
                wasmtime_bin,
                "--runtimes",
                ",".join(wasm_rts),
                "--runs",
                str(args.runs),
                "--out",
                str(out_json),
            ]
            if args.node and "node" in wasm_rts:
                cmd += ["--node", str(args.node)]
            for name in v8_wasm_peers:
                cmd += [f"--{name}", str(wasi_bins[name])]
            _run(_maybe_wrap_cpu_pin(cmd, cpu_pin), cwd=repo)
            print_wasm_bench_summary("WebAssembly WASI V8-v7", out_json)

    if "jetstream" in suites:
        assert jet_corpus is not None
        if "native" in modes:
            js_work = out_dir / "jetstream10-native"
            js_work.mkdir(parents=True, exist_ok=True)
            jet_native_peers = _select_suite_peers("jetstream", "native", native_bins)
            images_payload = {
                "images": [
                    {
                        "name": name,
                        "toolchain": build_key,
                        "path": str(native_bins[name]),
                        "sha256": _sha256_file(native_bins[name]),
                        "environment": {},
                    }
                    for name in jet_native_peers
                ]
            }
            images_json = js_work / "images.json"
            images_json.write_text(json.dumps(images_payload, indent=2) + "\n", encoding="utf-8")
            phase = "quick" if args.runs <= 1 else "stable"
            cmd = [
                sys.executable,
                "-B",
                str(jetstream10),
                phase,
                "--corpus",
                str(jet_corpus),
                "--output",
                str(js_work),
                "--images",
                str(images_json),
            ]
            if cpu_pin is not None:
                cmd += ["--cpu", str(cpu_pin)]
            if phase == "stable":
                cmd += ["--rounds", str(max(1, args.blocks))]
            if args.jetstream_cases:
                cmd += ["--cases", args.jetstream_cases]
            _run(cmd, cwd=repo)
            latest_meta = json.loads(
                (js_work / f"LATEST-{phase.upper()}.json").read_text(encoding="utf-8")
            )
            report_path = Path(latest_meta["report"])
            shutil.copy2(report_path, out_dir / "jetstream10-native.json")
            print_jetstream10_summary("Native JetStream-10", out_dir / "jetstream10-native.json")

        if "wasm" in modes:
            assert wasmtime_bin is not None
            prep_jet = prepare_jetstream_wasi_dir(repo, jet_corpus, cache_dir)
            out_json = out_dir / "jetstream11-wasm.json"
            wasm_rts = [
                r.strip()
                for r in args.wasm_runtimes.split(",")
                if r.strip() and (r.strip() != "node" or args.node)
            ] or ["wasmtime"]
            jet_wasm_peers = _select_suite_peers("jetstream", "wasm", wasi_bins)
            cmd = [
                sys.executable,
                "-B",
                str(bench_wasm),
                "--only",
                "perf",
                "--suites",
                "jetstream11",
                "--jetstream-dir",
                str(prep_jet),
                "--wasmtime",
                wasmtime_bin,
                "--runtimes",
                ",".join(wasm_rts),
                "--runs",
                str(args.runs),
                "--out",
                str(out_json),
            ]
            if args.node and "node" in wasm_rts:
                cmd += ["--node", str(args.node)]
            for name in jet_wasm_peers:
                cmd += [f"--{name}", str(wasi_bins[name])]
            _run(_maybe_wrap_cpu_pin(cmd, cpu_pin), cwd=repo)
            print_wasm_bench_summary("WebAssembly WASI JetStream-11", out_json)

    if "micro56" in suites:
        if "native" in modes:
            micro_native_peers = _select_suite_peers("micro56", "native", native_bins)
            engine_specs = [f"{name}={native_bins[name]}" for name in micro_native_peers]
            out_json = out_dir / "micro56-native.json"
            cmd = [
                sys.executable,
                "-B",
                str(run_bench),
                "--target",
                native_target,
                "--suites",
                "micro56",
                "--runs",
                str(args.runs),
                "--out",
                str(out_json),
            ]
            if cpu_pin is not None:
                cmd += ["--cpu", str(cpu_pin)]
            for spec in engine_specs:
                cmd += ["--engine", spec]
            _run(cmd, cwd=repo)
            print_micro56_summary("Native micro56", out_json)

        if "wasm" in modes:
            assert wasmtime_bin is not None
            tests_dir = (repo / "tests").resolve()
            micro_wasm_peers = _select_suite_peers("micro56", "wasm", wasi_bins)
            engine_specs = [
                f"wasm-{name}={wasmtime_bin} --dir=.::. --dir={tests_dir}::{tests_dir} {wasi_bins[name]}"
                for name in micro_wasm_peers
            ]
            out_json = out_dir / "micro56-wasm.json"
            cmd = [
                sys.executable,
                "-B",
                str(run_bench),
                "--target",
                native_target,
                "--suites",
                "micro56",
                "--runs",
                str(args.runs),
                "--out",
                str(out_json),
            ]
            if cpu_pin is not None:
                cmd += ["--cpu", str(cpu_pin)]
            for spec in engine_specs:
                cmd += ["--engine", spec]
            _run(cmd, cwd=repo)
            print_micro56_summary("WebAssembly WASI micro56 (Wasmtime)", out_json)

    if "nsh_jscall" in suites:
        if "native" in modes:
            nsh_native_peers = _select_suite_peers("nsh_jscall", "native", native_bins)
            nsh_bins = build_nsh_jscall_native_peers(
                repo,
                cache_dir,
                build_key,
                nsh_native_peers,
                args.jobs,
                effective_rebuild,
                ng_src=ng_src,
            )
            engine_specs = [f"{name}={nsh_bins[name]}" for name in nsh_native_peers]
            out_json = out_dir / "nsh-jscall-native.json"
            cmd = [
                sys.executable,
                "-B",
                str(run_bench),
                "--target",
                native_target,
                "--suites",
                "nsh_jscall",
                "--runs",
                str(args.runs),
                "--out",
                str(out_json),
            ]
            if cpu_pin is not None:
                cmd += ["--cpu", str(cpu_pin)]
            for spec in engine_specs:
                cmd += ["--engine", spec]
            _run(cmd, cwd=repo)
            print_nsh_jscall_summary("Native nsh_jscall", out_json)

        if "wasm" in modes:
            assert wasmtime_bin is not None
            assert wasi_sdk is not None
            nsh_wasm_peers = _select_suite_peers("nsh_jscall", "wasm", wasi_bins)
            nsh_wasm_bins = build_nsh_jscall_wasi_peers(
                repo, cache_dir, build_key, nsh_wasm_peers, wasi_sdk, effective_rebuild
            )
            engine_specs = [
                f"wasm-{name}={wasmtime_bin} {nsh_wasm_bins[name]}" for name in nsh_wasm_peers
            ]
            out_json = out_dir / "nsh-jscall-wasm.json"
            cmd = [
                sys.executable,
                "-B",
                str(run_bench),
                "--target",
                native_target,
                "--suites",
                "nsh_jscall",
                "--runs",
                str(args.runs),
                "--out",
                str(out_json),
            ]
            if cpu_pin is not None:
                cmd += ["--cpu", str(cpu_pin)]
            for spec in engine_specs:
                cmd += ["--engine", spec]
            _run(cmd, cwd=repo)
            print_nsh_jscall_summary("WebAssembly WASI nsh_jscall (Wasmtime)", out_json)

    if "npm100" in suites:
        if not args.node:
            raise SystemExit("--suite npm100 requires Node.js (golden oracle)")
        prebaked_env = os.environ.get("QJS_PREBAKED_NPM100")
        prebaked_dir = Path(prebaked_env) if prebaked_env else DEFAULT_PREBAKED_NPM100
        work_dir = resolve_npm100_work_dir(
            repo,
            cache_dir,
            args.node,
            prebaked_dir=prebaked_dir,
            only_slugs=args.only,
            rebuild_bundles=args.rebuild_bundles,
        )
        mode_tag = "-".join(modes)
        out_json = out_dir / f"npm100-{mode_tag}.json"
        out_md = out_dir / f"npm100-{mode_tag}.md"
        cmd = [
            sys.executable,
            "-B",
            str(run_bench),
            "--target",
            "realworld-npm100",
            "--work-dir",
            str(work_dir),
            "--node",
            str(args.node),
            "--blocks",
            str(args.blocks),
            "--out",
            str(out_json),
            "--out-md",
            str(out_md),
        ]
        if cpu_pin is not None:
            cmd += ["--cpu", str(cpu_pin)]
        if args.only:
            cmd += ["--only", args.only]
        if args.verify_only:
            cmd.append("--verify-only")
        if "native" in modes:
            for name in ALL_PEERS:
                if name in native_bins:
                    cmd += ["--engine", f"{name}={native_bins[name]}"]
        if "wasm" in modes:
            assert wasmtime_bin is not None
            cmd += ["--wasmtime", wasmtime_bin, "--runtimes", args.wasm_runtimes]
            for name in ALL_PEERS:
                if name in wasi_bins:
                    cmd += ["--engine", f"wasm-{name}={wasi_bins[name]}"]
        _run(cmd, cwd=repo)
        if out_md.is_file():
            print(f"\n[qjs-bench] Wrote report: {out_md} & {out_json}", flush=True)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
