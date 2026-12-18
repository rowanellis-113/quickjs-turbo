"""Verify the BUILD.json shipped in extracted native release SDKs."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import re
import sys


def verify(sdk: Path, platform: str, commit: str) -> None:
    meta = json.loads((sdk / "quickjs-turbo-version.json").read_text(encoding="utf-8"))
    receipt = json.loads((sdk / "share/doc/quickjs/BUILD.json").read_text(encoding="utf-8"))
    if meta["platform"] != platform or meta["git_sha"] != commit:
        raise ValueError(f"{sdk}: unexpected SDK platform or revision")
    if receipt["source_commit"] != commit or receipt["source_dirty"]:
        raise ValueError(f"{sdk}: expected clean source at {commit}")
    for key, path in (("binary_sha256", "bin/qjs"), ("archive_sha256", "lib/libqjs.a")):
        if hashlib.sha256((sdk / path).read_bytes()).hexdigest() != receipt[key]:
            raise ValueError(f"{sdk}: {key} does not match installed {path}")
    if platform.startswith("macos-"):
        if not re.fullmatch(r"[0-9a-f]{64}", receipt["build_archive_sha256"]):
            raise ValueError(f"{sdk}: missing original build archive hash")
    else:
        root = sdk / "share/quickjs-turbo/pregen"
        profiles = set()
        for manifest in root.rglob("PREGEN-MANIFEST.json"):
            files = json.loads(manifest.read_text(encoding="utf-8"))["files"]
            for rel, expected in files.items():
                if hashlib.sha256((manifest.parent / rel).read_bytes()).hexdigest() != expected:
                    raise ValueError(f"{manifest}: hash mismatch for {rel}")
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
