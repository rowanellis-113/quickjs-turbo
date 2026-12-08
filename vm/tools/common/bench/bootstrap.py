#!/usr/bin/env python3
"""One-command cross-platform benchmark bootstrapper for QuickJS-Turbo (Native & Docker).

Works identically on bare-metal Linux, macOS, Windows, and inside the prebuilt Docker
container / Dev Container:
  - Native (``--mode native``): builds matched Release binaries from the current checkout
    for ``QuickJS-Turbo``, ``PORTABLE``, and stock pinned ``QuickJS-NG 0.17.0``
    (``-DQJS_ENABLE_TURBO=OFF``) with zero external downloads; optionally includes
    ``Bellard QuickJS 2026-06-04`` (prebuilt in Docker or via ``--fetch-bellard``).
  - WebAssembly WASI (``--mode wasm``): uses installed ``$WASI_SDK`` / ``$WASMTIME`` or
    automatically downloads & caches matching OS/arch releases into ``<cache>/toolchains/``,
    then builds matched WASI peer binaries via ``vm/tools/wasm/build_wasi_peers.py``.
  - Suites: ``micro56`` (default, ~30s, zero Node/network required), ``npm100`` (100 real-world
    npm packages with 100/100 Node oracle verification, reusing pre-baked offline Docker
    bundles when available), or ``all``.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

ALL_PEERS = ("turbo", "portable", "bellard", "ng")
DEFAULT_PREBAKED_NPM100 = Path("/opt/qjs-bench/realworld-npm100")

WASI_SDK_MAJOR = "34"
WASI_SDK_VERSION = "34.0"
WASMTIME_VERSION = "48.0.11"
BELLARD_VERSION = "2026-06-04"
BELLARD_URL = f"https://bellard.org/quickjs/quickjs-{BELLARD_VERSION}.tar.xz"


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
) -> tuple[str, str]:
    """Return ``(url, archive_kind)`` for WASI SDK or Wasmtime on the given host."""
    if host_os is None or arch is None:
        host_os, arch = _host_os_arch()
    if tool == "wasi-sdk":
        key = (host_os, arch)
        table = {
            ("linux", "x86_64"): f"wasi-sdk-{WASI_SDK_VERSION}-x86_64-linux.tar.gz",
            ("linux", "arm64"): f"wasi-sdk-{WASI_SDK_VERSION}-arm64-linux.tar.gz",
            ("macos", "arm64"): f"wasi-sdk-{WASI_SDK_VERSION}-arm64-macos.tar.gz",
            ("macos", "x86_64"): f"wasi-sdk-{WASI_SDK_VERSION}-x86_64-macos.tar.gz",
            ("windows", "x86_64"): f"wasi-sdk-{WASI_SDK_VERSION}-x86_64-windows.tar.gz",
        }
        if key not in table:
            raise SystemExit(f"No official WASI SDK {WASI_SDK_VERSION} archive for {key}")
        fname = table[key]
        url = (
            f"https://github.com/WebAssembly/wasi-sdk/releases/download/"
            f"wasi-sdk-{WASI_SDK_MAJOR}/{fname}"
        )
        return url, "tar.gz"
    if tool == "wasmtime":
        key = (host_os, arch)
        table = {
            ("linux", "x86_64"): (f"wasmtime-v{WASMTIME_VERSION}-x86_64-linux.tar.xz", "tar.xz"),
            ("linux", "arm64"): (f"wasmtime-v{WASMTIME_VERSION}-aarch64-linux.tar.xz", "tar.xz"),
            ("macos", "arm64"): (f"wasmtime-v{WASMTIME_VERSION}-aarch64-macos.tar.xz", "tar.xz"),
            ("macos", "x86_64"): (f"wasmtime-v{WASMTIME_VERSION}-x86_64-macos.tar.xz", "tar.xz"),
            ("windows", "x86_64"): (f"wasmtime-v{WASMTIME_VERSION}-x86_64-windows.zip", "zip"),
        }
        if key not in table:
            raise SystemExit(f"No official Wasmtime {WASMTIME_VERSION} archive for {key}")
        fname, kind = table[key]
        url = (
            f"https://github.com/bytecodealliance/wasmtime/releases/download/"
            f"v{WASMTIME_VERSION}/{fname}"
        )
        return url, kind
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


def _download_and_extract(url: str, kind: str, dest: Path, marker_rel: str) -> Path:
    marker = dest / marker_rel
    if marker.exists():
        return dest
    dest.parent.mkdir(parents=True, exist_ok=True)
    archive = dest.parent / f"{dest.name}.{kind}"
    print(f"[bootstrap] Downloading {url}", flush=True)
    urllib.request.urlretrieve(url, archive)
    try:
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
    url, kind = toolchain_download_spec("wasi-sdk", host_os, arch)
    return _download_and_extract(url, kind, dest, clang_rel)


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
    url, kind = toolchain_download_spec("wasmtime", host_os, arch)
    _download_and_extract(url, kind, dest, bin_rel)
    exe = dest / bin_rel
    if host_os != "windows":
        exe.chmod(exe.stat().st_mode | 0o111)
    return str(exe.resolve())


def ensure_bellard_src(
    explicit: Path | None, cache_dir: Path, fetch_bellard: bool, allow_download: bool
) -> Path | None:
    if explicit and explicit.is_dir():
        return explicit.resolve()
    env_src = os.environ.get("BELLARD_SRC")
    if env_src and Path(env_src).is_dir():
        return Path(env_src).resolve()
    dest = cache_dir / "toolchains" / f"bellard-quickjs-{BELLARD_VERSION}"
    if (dest / "quickjs.c").is_file():
        return dest
    if not (fetch_bellard and allow_download):
        return None
    return _download_and_extract(BELLARD_URL, "tar.xz", dest, "quickjs.c")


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


def _run(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print("+", " ".join(shlex.quote(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def parse_csv_choices(raw: str, allowed: tuple[str, ...], flag: str) -> list[str]:
    items = [s.strip() for s in raw.split(",") if s.strip()]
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
    """Compute a deterministic SHA-256 stamp for the pinned realworld-npm100 corpus."""
    rel_files = ["manifest.json", "shim.mjs"] + sorted(
        f"workloads/{p.name}" for p in (npm100_src / "workloads").glob("*.mjs")
    )
    lines = []
    for rel in rel_files:
        data = (npm100_src / rel).read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        lines.append(f"{digest}  {rel}\n")
    return hashlib.sha256("".join(lines).encode("utf-8")).hexdigest()


def repo_build_key(repo: Path) -> str:
    """Compute a short cache key for built binaries based on git revision + dirty state."""
    host_os, arch = _host_os_arch()
    cc = os.environ.get("CC", "default")
    cc_tag = Path(cc).stem
    try:
        head = subprocess.check_output(
            ["git", "-C", str(repo), "rev-parse", "--short=12", "HEAD"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        status = subprocess.check_output(
            ["git", "-C", str(repo), "status", "--porcelain"],
            stderr=subprocess.DEVNULL,
            text=True,
        )
        dirty_tag = ""
        if status.strip():
            diff = subprocess.check_output(
                ["git", "-C", str(repo), "diff", "HEAD"],
                stderr=subprocess.DEVNULL,
            )
            dirty_tag = "-d" + hashlib.sha256(status.encode("utf-8") + diff).hexdigest()[:8]
        return f"{host_os}-{arch}-{cc_tag}-{head}{dirty_tag}"
    except Exception:
        return f"{host_os}-{arch}-{cc_tag}-local"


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
        stamp.write_text(want_fp + "\n", encoding="utf-8", newline="\n")
    return cached


def _build_cmake_native(
    src_dir: Path,
    build_dir: Path,
    extra_args: list[str],
    target: str,
    out_bin: Path,
    jobs: int,
    rebuild: bool,
) -> Path:
    if out_bin.is_file() and not rebuild:
        return out_bin
    if rebuild and build_dir.exists():
        shutil.rmtree(build_dir)
    build_dir.mkdir(parents=True, exist_ok=True)
    host_os, _ = _host_os_arch()
    env = os.environ.copy()
    if host_os == "linux":
        env.setdefault("CC", shutil.which("gcc-13") or shutil.which("cc") or "cc")
        env.setdefault("CXX", shutil.which("g++-13") or shutil.which("c++") or "c++")

    use_ninja = bool(shutil.which("ninja")) and (
        host_os != "windows"
        or bool(shutil.which("cl") or shutil.which("gcc") or shutil.which("clang"))
    )
    cfg_cmd = ["cmake", "-S", str(src_dir), "-B", str(build_dir)]
    if use_ninja:
        cfg_cmd += ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"]
    elif host_os != "windows":
        cfg_cmd += ["-DCMAKE_BUILD_TYPE=Release"]
    cfg_cmd += ["-DQJS_BUILD_CLI=ON", *extra_args]
    _run(cfg_cmd, env=env)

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
) -> dict[str, Path]:
    """Build or reuse matched Release native peer binaries."""
    host_os, _ = _host_os_arch()
    ext = ".exe" if host_os == "windows" else ""
    root = cache_dir / "builds" / build_key / "native"
    bin_dir = root / "bin"
    built: dict[str, Path] = {}

    if "turbo" in peers:
        built["turbo"] = _build_cmake_native(
            repo / "vm",
            root / "turbo",
            ["-DQJS_FRAME_BACKEND=AUTO", "-DQJS_FRAME_BUILD_TESTS=OFF"],
            "qjs_exe",
            bin_dir / f"qjs-turbo{ext}",
            jobs,
            rebuild,
        )

    if "portable" in peers:
        built["portable"] = _build_cmake_native(
            repo / "vm",
            root / "portable",
            ["-DQJS_FRAME_BACKEND=PORTABLE", "-DQJS_FRAME_BUILD_TESTS=OFF"],
            "qjs_exe",
            bin_dir / f"qjs-portable{ext}",
            jobs,
            rebuild,
        )

    if "ng" in peers:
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
        if bellard_bin and bellard_bin.is_file():
            built["bellard"] = bellard_bin
        elif bellard_src and bellard_src.is_dir() and host_os != "windows":
            dst = bin_dir / "qjs-bellard"
            if not dst.is_file() or rebuild:
                cc = (
                    os.environ.get("CC")
                    or (shutil.which("gcc-13") if host_os == "linux" else shutil.which("cc"))
                    or "cc"
                )
                _run(
                    [
                        "make",
                        "-C",
                        str(bellard_src),
                        f"-j{jobs}",
                        f"CC={cc}",
                        "CFLAGS_OPT=-O3 -DNDEBUG",
                        "qjs",
                    ]
                )
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(bellard_src / "qjs", dst)
            built["bellard"] = dst
        else:
            print(
                "[native] Skipping 'bellard' peer (pass --fetch-bellard or --bellard-src to include it)",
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
) -> dict[str, Path]:
    """Build or reuse matched WASI peer binaries via vm/tools/wasm/build_wasi_peers.py."""
    root = cache_dir / "builds" / build_key / "wasi"
    out_dir = root / "bin"
    wanted = [p for p in peers if p != "bellard" or (bellard_src and bellard_src.is_dir())]
    if "bellard" in peers and "bellard" not in wanted:
        print(
            "[wasi] Skipping 'bellard' peer (pass --fetch-bellard or --bellard-src to include it)",
            file=sys.stderr,
            flush=True,
        )

    expected = {p: out_dir / f"qjs-wasm-{p}.wasm" for p in wanted}
    if not rebuild and all(path.is_file() for path in expected.values()):
        return expected

    cmd = [
        sys.executable,
        "-B",
        str(repo / "vm/tools/wasm/build_wasi_peers.py"),
        "--wasi-sdk",
        str(wasi_sdk),
        "--build-root",
        str(root / "build"),
        "--out-dir",
        str(out_dir),
        "--only",
        ",".join(wanted),
        "--jobs",
        str(jobs),
    ]
    if bellard_src and bellard_src.is_dir() and "bellard" in wanted:
        cmd += ["--bellard-src", str(bellard_src)]
    _run(cmd, cwd=repo)
    return expected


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
        help="Comma list of suites to run: micro56, npm100, all (default: micro56)",
    )
    ap.add_argument(
        "--mode",
        default="native",
        help="Comma list of execution modes: native, wasm, all (default: native)",
    )
    ap.add_argument(
        "--peers",
        default="turbo,portable,bellard,ng",
        help="Comma list of peers: turbo,portable,bellard,ng (default: all four)",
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
        "--with-node-jitless",
        action="store_true",
        help="Also include Node.js --jitless in timed runs",
    )
    ap.add_argument(
        "--fetch-bellard",
        action="store_true",
        help=f"Automatically download & cache Bellard QuickJS {BELLARD_VERSION} if not pre-installed",
    )
    ap.add_argument(
        "--no-download",
        action="store_true",
        help="Disable automatic toolchain downloads (WASI SDK / Wasmtime / Bellard)",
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
        "--bellard-src",
        type=Path,
        default=None,
        help="Path to Bellard QuickJS source tree (default: $BELLARD_SRC)",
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

    suites = parse_csv_choices(args.suite, ("micro56", "npm100", "all"), "--suite")
    modes = parse_csv_choices(args.mode, ("native", "wasm", "all"), "--mode")
    peers = parse_csv_choices(args.peers, ALL_PEERS, "--peers")
    cpu_pin = resolve_cpu_pin(args.cpu)
    allow_download = not args.no_download

    build_key = repo_build_key(repo)
    run_bench = repo / "vm/tools/common/bench/run_bench.py"
    bellard_src = ensure_bellard_src(
        args.bellard_src, cache_dir, args.fetch_bellard, allow_download
    )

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
            args.rebuild,
            args.bellard_bin,
            bellard_src,
        )

    wasi_bins: dict[str, Path] = {}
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
            args.rebuild,
        )

    host_os, _ = _host_os_arch()
    native_target = (
        "windows" if host_os == "windows" else ("macos" if host_os == "macos" else "linux")
    )

    if "micro56" in suites:
        if "native" in modes:
            engine_specs = [
                f"{name}={native_bins[name]}"
                for name in ("turbo", "portable", "ng")
                if name in native_bins
            ]
            if args.with_node_jitless and args.node:
                engine_specs.append(f"node-jitless={args.node} --jitless")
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
            engine_specs = [
                f"wasm-{name}={wasmtime_bin} --dir=.::. --dir={tests_dir}::{tests_dir} {wasi_bins[name]}"
                for name in ("turbo", "portable", "ng")
                if name in wasi_bins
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
        if not args.with_node_jitless:
            cmd.append("--no-node-jitless")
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
