"""Verify the BUILD.json shipped in extracted native release SDKs."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import re
import sys


def _verify_pregen_manifest(
    manifest: Path, *, expected_slug: str | None = None, expected_debugger: str | None = None
) -> dict[str, object]:
    data = json.loads(manifest.read_text(encoding="utf-8"))
    files = data["files"]
    if not files or data.get("file_count") != len(files):
        raise ValueError(f"{manifest}: invalid pregen file_count")
    if data.get("baseline_jit") != "ON":
        raise ValueError(f"{manifest}: expected baseline_jit=ON")
    if expected_slug is not None and data.get("slug") != expected_slug:
        raise ValueError(f"{manifest}: expected slug={expected_slug}, got {data.get('slug')}")
    if expected_debugger is not None and data.get("debugger") != expected_debugger:
        raise ValueError(
            f"{manifest}: expected debugger={expected_debugger}, got {data.get('debugger')}"
        )
    for rel, expected in files.items():
        if hashlib.sha256((manifest.parent / rel).read_bytes()).hexdigest() != expected:
            raise ValueError(f"{manifest}: hash mismatch for {rel}")
    return data


def _require_nonempty(sdk: Path, rel: str) -> None:
    p = sdk / rel
    if not p.is_file() or p.stat().st_size == 0:
        raise ValueError(f"{sdk}: missing or empty required artifact {rel}")


def verify(sdk: Path, platform: str, commit: str) -> None:
    meta = json.loads((sdk / "quickjs-turbo-version.json").read_text(encoding="utf-8"))
    if meta["platform"] != platform or meta["git_sha"] != commit:
        raise ValueError(f"{sdk}: unexpected SDK platform or revision")

    if platform.startswith("linux-aarch64"):
        _require_nonempty(sdk, "bin/qjs")
        _require_nonempty(sdk, "lib/libqjs.a")
        root = sdk / "share/quickjs-turbo/pregen"
        manifests = sorted(root.rglob("PREGEN-MANIFEST.json"))
        expected = [root / "linux_aarch64/PREGEN-MANIFEST.json"]
        if manifests != expected:
            raise ValueError(f"{sdk}: expected single linux_aarch64 pregen bundle, got {manifests}")
        _verify_pregen_manifest(manifests[0], expected_slug="linux_aarch64")
        print(f"Verified {platform} SDK at {commit}")
        return

    if platform.startswith("windows-x86_64-"):
        _require_nonempty(sdk, "bin/qjs.exe")
        _require_nonempty(sdk, "lib/libqjs.a" if platform.endswith("-mingw") else "lib/qjs.lib")
        root = sdk / "share/quickjs-turbo/pregen"
        manifests = sorted(root.rglob("PREGEN-MANIFEST.json"))
        expected = [root / "win_x86_64/PREGEN-MANIFEST.json"]
        if manifests != expected:
            raise ValueError(f"{sdk}: expected single win_x86_64 pregen bundle, got {manifests}")
        _verify_pregen_manifest(manifests[0], expected_slug="win_x86_64")
        print(f"Verified {platform} SDK at {commit}")
        return

    if platform == "android-ndk":
        _require_nonempty(sdk, "android-ndk-manifest.json")
        for abi in ("arm64-v8a", "x86_64", "armeabi-v7a", "x86"):
            _require_nonempty(sdk, f"{abi}/lib/libqjs.a")
        root = sdk / "pregen"
        manifests = sorted(root.rglob("PREGEN-MANIFEST.json"))
        expected = [
            root / "android_arm64/PREGEN-MANIFEST.json",
            root / "android_x86_64/PREGEN-MANIFEST.json",
        ]
        if manifests != expected:
            raise ValueError(
                f"{sdk}: expected android_arm64 & android_x86_64 pregen bundles, got {manifests}"
            )
        for m, slug in zip(manifests, ("android_arm64", "android_x86_64")):
            _verify_pregen_manifest(m, expected_slug=slug, expected_debugger="OFF")
        print(f"Verified {platform} SDK at {commit}")
        return

    receipt = json.loads((sdk / "share/doc/quickjs/BUILD.json").read_text(encoding="utf-8"))
    if receipt["source_commit"] != commit or receipt["source_dirty"]:
        raise ValueError(f"{sdk}: expected clean source at {commit}")
    if receipt.get("baseline_jit") is not True:
        raise ValueError(f"{sdk}: expected BUILD.json baseline_jit=true")
    for key, path in (("binary_sha256", "bin/qjs"), ("archive_sha256", "lib/libqjs.a")):
        if hashlib.sha256((sdk / path).read_bytes()).hexdigest() != receipt[key]:
            raise ValueError(f"{sdk}: {key} does not match installed {path}")
    root = sdk / "share/quickjs-turbo/pregen"
    manifests = sorted(root.rglob("PREGEN-MANIFEST.json"))
    if not manifests:
        raise ValueError(f"{sdk}: missing PREGEN-MANIFEST.json under {root}")
    if platform.startswith("macos-"):
        if not re.fullmatch(r"[0-9a-f]{64}", receipt["build_archive_sha256"]):
            raise ValueError(f"{sdk}: missing original build archive hash")
        expected_slug = platform.replace("-", "_")
        if manifests != [root / expected_slug / "PREGEN-MANIFEST.json"]:
            raise ValueError(
                f"{sdk}: expected single pregen bundle {expected_slug}, got {manifests}"
            )
        _verify_pregen_manifest(manifests[0], expected_slug=expected_slug)
    else:
        profiles = set()
        for manifest in manifests:
            _verify_pregen_manifest(manifest)
            layout = manifest.parent / "generated/linux-abi/layout.json"
            bits = json.loads(layout.read_text(encoding="utf-8"))["compiler_features"]["cet"]
            if manifest.parent not in (root / "linux_x86_64", root / f"cet{bits}/linux_x86_64"):
                raise ValueError(f"{manifest}: wrong location for CET {bits}")
            profiles.add(bits)
        if profiles != {0, 3}:
            raise ValueError(f"{sdk}: expected CET 0 and 3, found {profiles}")
    print(f"Verified {platform} SDK at {commit}")


if __name__ == "__main__":
    verify(Path(sys.argv[1]), sys.argv[2], sys.argv[3])
