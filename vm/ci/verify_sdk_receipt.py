"""Verify the BUILD.json shipped in extracted native release SDKs."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import re
import sys


def _verify_pregen_manifest(manifest: Path) -> dict[str, object]:
    data = json.loads(manifest.read_text(encoding="utf-8"))
    files = data["files"]
    if not files or data.get("file_count") != len(files):
        raise ValueError(f"{manifest}: invalid pregen file_count")
    if data.get("baseline_jit") != "ON":
        raise ValueError(f"{manifest}: expected baseline_jit=ON")
    for rel, expected in files.items():
        if hashlib.sha256((manifest.parent / rel).read_bytes()).hexdigest() != expected:
            raise ValueError(f"{manifest}: hash mismatch for {rel}")
    return data


def verify(sdk: Path, platform: str, commit: str) -> None:
    meta = json.loads((sdk / "quickjs-turbo-version.json").read_text(encoding="utf-8"))
    receipt = json.loads((sdk / "share/doc/quickjs/BUILD.json").read_text(encoding="utf-8"))
    if meta["platform"] != platform or meta["git_sha"] != commit:
        raise ValueError(f"{sdk}: unexpected SDK platform or revision")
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
        data = _verify_pregen_manifest(manifests[0])
        if data.get("slug") != expected_slug:
            raise ValueError(f"{manifests[0]}: expected slug={expected_slug}")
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
