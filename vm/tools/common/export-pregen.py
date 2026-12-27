"""Export a deterministic, SHA256-verified pre-generated assembly bundle.

Snapshots generated native assembly/C/header artifacts from a completed build
directory into <output>/<backend_slug>/ along with PREGEN-MANIFEST.json so
downstream offline/cross/embedded builds can enable -DQJS_USE_PREGEN_ASM=ON
without invoking Python generators at build time.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys

INCLUDED_SUFFIXES = frozenset({".S", ".asm", ".c", ".h", ".inc", ".json"})
EXCLUDED_NAMES = frozenset({"layout-probe.c", "compile.stdout", "compile.stderr", "COMMANDS.json"})


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def parse_upstream_pin(source_root: Path) -> str:
    pin = (source_root / "cmake/QuickJSUpstreamPin.cmake").read_text(encoding="utf-8")
    m = re.search(r'set\(QJS_UPSTREAM_REVISION\s+"([0-9a-f]{40})"\)', pin)
    if not m:
        raise RuntimeError("Cannot find QJS_UPSTREAM_REVISION in cmake/QuickJSUpstreamPin.cmake")
    return m.group(1)


def find_cmake_cache(build_dir: Path) -> Path | None:
    """Locate CMakeCache.txt in build_dir or an ancestor root build directory."""
    for candidate in (build_dir, *build_dir.parents):
        cache = candidate / "CMakeCache.txt"
        if cache.is_file():
            return cache
    return None


def detect_core_option(build_dir: Path, field: str) -> str:
    receipt = build_dir / "generated/backports/BACKPORTS.json"
    if receipt.is_file():
        options = json.loads(receipt.read_text(encoding="utf-8"))
        return "ON" if options.get(field) else "OFF"
    cache = find_cmake_cache(build_dir)
    if (
        cache is not None
        and f"QJS_{field.upper()}:BOOL=ON" in cache.read_text(encoding="utf-8").splitlines()
    ):
        return "ON"
    return "OFF"


def detect_abi_layout(generated_dir: Path) -> tuple[int, int] | None:
    """Return (pointer_size, sizeof_JSString) from generated backend ABI receipts."""
    for layout_path in sorted(generated_dir.rglob("layout.json")):
        data = json.loads(layout_path.read_text(encoding="utf-8"))
        sizes = data.get("sizes")
        if isinstance(sizes, dict) and isinstance(sizes.get("JSString"), int):
            ptr_size = data.get("pointer_size")
            if not isinstance(ptr_size, int):
                ptr_size = 4 if sizes.get("JSValue") == 8 else 8
            return ptr_size, sizes["JSString"]
    for abi_hdr in sorted(generated_dir.rglob("interpreter-private-abi.h")):
        text = abi_hdr.read_text(encoding="utf-8")
        m = re.search(r"#define\s+QJS_ABI_SIZE_JSString\s+\(?(\d+)\)?", text)
        if m:
            pm = re.search(r"#define\s+QJS_ABI_POINTER_SIZE\s+\(?(\d+)\)?", text)
            ptr_size = int(pm.group(1)) if pm else 8
            return ptr_size, int(m.group(1))
    return None


def detect_debug_build(build_dir: Path) -> str:
    """Detect effective Debug (ENABLE_DUMPS) vs Release (NDEBUG) JSString layout."""
    generated_dir = build_dir / "generated"
    if generated_dir.is_dir():
        abi_layout = detect_abi_layout(generated_dir)
        if abi_layout is not None:
            ptr_size, js_string_size = abi_layout
            release_size, debug_size = (16, 24) if ptr_size == 4 else (24, 40)
            if js_string_size == debug_size:
                return "ON"
            if js_string_size == release_size:
                return "OFF"
            raise RuntimeError(
                f"Unexpected measured sizeof(JSString)={js_string_size} "
                f"(pointer_size={ptr_size}) under {generated_dir}; "
                f"expected {release_size} (Release/NDEBUG) or {debug_size} (Debug/ENABLE_DUMPS)"
            )
    cache = find_cmake_cache(build_dir)
    if cache is not None:
        for line in cache.read_text(encoding="utf-8").splitlines():
            if line.startswith("CMAKE_BUILD_TYPE:STRING="):
                val = line.split("=", 1)[1].strip().lower()
                return "ON" if val == "debug" else "OFF"
    return "OFF"


def _load_macos_adapt_filter(
    effective: str, generated_dir: Path
) -> tuple[str, set[str], dict[str, str], set[str]] | None:
    """Return allowed (subdir, root_files, adapted_include_hashes, foreign_subdirs) for effective."""
    if effective.startswith("MACOS_"):
        expected_target = effective.lower().replace("_", "-", 1) + "-macho"
        receipt_glob = "*/MACOS-ADAPT.json"
        inc_prefix = "macos-inc/"
    elif effective == "ANDROID_X86_64" and any(generated_dir.glob("*/ANDROID-ADAPT.json")):
        expected_target = effective.lower().replace("_", "-", 1) + "-elf"
        receipt_glob = "*/ANDROID-ADAPT.json"
        inc_prefix = "android-inc/"
    else:
        return None
    matches = []
    foreign_subdirs: set[str] = set()
    for candidate in sorted(generated_dir.glob(receipt_glob)):
        data = json.loads(candidate.read_text(encoding="utf-8"))
        if data.get("target") == expected_target:
            matches.append((candidate, data))
        else:
            foreign_subdirs.add(candidate.parent.name)
    if len(matches) != 1:
        raise FileNotFoundError(
            f"Expected unique generated/{receipt_glob} with target={expected_target!r} "
            f"for {effective}, found {len(matches)}"
        )
    adapt_path, adapt = matches[0]
    subdir = adapt_path.parent.name
    if effective.startswith("MACOS_") and subdir != "macos-native":
        foreign_subdirs.add("macos-abi")
    for field, expected_type in (
        ("c_files", dict),
        ("asm_files", dict),
        ("adapted_includes", list),
        ("adapted_include_files", dict),
    ):
        if field not in adapt or not isinstance(adapt[field], expected_type):
            raise ValueError(f"Missing or invalid {field} in {adapt_path}")
    expected_inc = {inc_prefix + rel for rel in adapt["adapted_includes"]}
    actual_inc = set(adapt["adapted_include_files"].keys())
    if actual_inc != expected_inc:
        raise ValueError(
            f"adapted_include_files mismatch in {adapt_path}: "
            f"missing={sorted(expected_inc - actual_inc)[:5]}, "
            f"extra={sorted(actual_inc - expected_inc)[:5]}"
        )
    allowed_root = set(adapt["c_files"].keys()) | set(adapt["asm_files"].keys())
    expected_hashes = {
        **adapt["c_files"],
        **adapt["asm_files"],
        **adapt["adapted_include_files"],
    }
    return subdir, allowed_root, expected_hashes, foreign_subdirs


def export_bundle(source_root: Path, build_dir: Path, out_root: Path) -> Path:
    source_root = source_root.resolve()
    build_dir = build_dir.resolve()
    out_root = out_root.resolve()

    backend_json = build_dir / "interpreter-backend.json"
    if not backend_json.is_file():
        raise FileNotFoundError(f"Missing {backend_json}; configure and build first")
    backend_info = json.loads(backend_json.read_text(encoding="utf-8"))
    effective = backend_info.get("effective", "")
    if not effective or effective == "PORTABLE":
        requested = backend_info.get("requested", "") or "<unknown>"
        reason = backend_info.get("fallback_reason", "")
        detail = f" (requested={requested}, effective={effective or '<empty>'}"
        if reason:
            detail += f", fallback_reason={reason}"
        detail += ")"
        raise RuntimeError(
            f"Cannot export pregen bundle from non-native backend{detail}. "
            "Configure with a native backend (e.g. -G Ninja -DCMAKE_BUILD_TYPE=Release "
            "-DQJS_FRAME_BACKEND=AUTO on a supported toolchain with Python 3.10+) and rebuild first."
        )

    slug = effective.lower()
    generated_dir = build_dir / "generated"
    if not generated_dir.is_dir():
        raise FileNotFoundError(f"Missing generated directory: {generated_dir}")

    macos_filter = _load_macos_adapt_filter(effective, generated_dir)

    bundle_dir = out_root / slug
    if bundle_dir.exists():
        shutil.rmtree(bundle_dir)
    bundle_dir.mkdir(parents=True, exist_ok=True)

    files_manifest: dict[str, str] = {}
    for src in sorted(generated_dir.rglob("*")):
        if not src.is_file():
            continue
        if src.name in EXCLUDED_NAMES or src.name.endswith("-probe.c"):
            continue
        if src.suffix not in INCLUDED_SUFFIXES:
            continue
        rel = src.relative_to(build_dir).as_posix()
        if rel.startswith(
            ("generated/test-qjsc-e/", "generated/talaria/", "generated/talaria-tests/")
        ):
            continue
        if macos_filter is not None:
            subdir, allowed_root, expected_hashes, foreign_subdirs = macos_filter
            gen_parts = rel.split("/")
            if len(gen_parts) >= 2 and gen_parts[1] in foreign_subdirs:
                continue
            if rel.startswith(f"generated/{subdir}/"):
                sub_rel = rel[len(f"generated/{subdir}/") :]
                if sub_rel.startswith(("macos-inc/", "android-inc/")):
                    if sub_rel not in expected_hashes:
                        continue
                elif "/" not in sub_rel and src.suffix != ".json":
                    if sub_rel not in allowed_root:
                        continue
        dst = bundle_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        raw = src.read_bytes()
        # Normalize CRLF -> LF for deterministic cross-platform manifests.
        if b"\r\n" in raw:
            raw = raw.replace(b"\r\n", b"\n")
        dst.write_bytes(raw)
        files_manifest[rel] = hashlib.sha256(raw).hexdigest()

    if macos_filter is not None:
        subdir, _, expected_hashes, _ = macos_filter
        for sub_rel, expected_sha in sorted(expected_hashes.items()):
            manifest_key = f"generated/{subdir}/" + sub_rel
            actual_sha = files_manifest.get(manifest_key)
            if actual_sha != expected_sha:
                raise RuntimeError(
                    f"macOS pregen receipt mismatch for {manifest_key}: "
                    f"expected {expected_sha}, got {actual_sha}"
                )

    if not files_manifest:
        raise RuntimeError(f"No generated assembly/C artifacts found under {generated_dir}")

    manifest = {
        "schema": 1,
        "backend": effective,
        "slug": slug,
        "upstream_revision": parse_upstream_pin(source_root),
        "property_ic": detect_core_option(build_dir, "property_ic"),
        "debugger": detect_core_option(build_dir, "debugger"),
        "realm_isolation": detect_core_option(build_dir, "realm_isolation"),
        "baseline_jit": detect_core_option(build_dir, "baseline_jit"),
        "debug_build": detect_debug_build(build_dir),
        "file_count": len(files_manifest),
        "files": files_manifest,
    }
    manifest_path = bundle_dir / "PREGEN-MANIFEST.json"
    with manifest_path.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(json.dumps(manifest, indent=2, sort_keys=False) + "\n")
    print(f"PREGEN EXPORTED: {bundle_dir} ({len(files_manifest)} files, backend={effective})")
    return bundle_dir


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True, help="Path to vm/ directory")
    ap.add_argument("--build", type=Path, required=True, help="Path to completed CMake build dir")
    ap.add_argument("--output", type=Path, required=True, help="Output pregen root directory")
    args = ap.parse_args()
    try:
        export_bundle(args.source, args.build, args.output)
    except (FileNotFoundError, RuntimeError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
