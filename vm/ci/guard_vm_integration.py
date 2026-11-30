"""List changed paths covered by the native contracts and upstream pin."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess

VM = Path(__file__).resolve().parents[1]
REPO = VM.parent


def protected_files():
    pin = "vm/cmake/QuickJSUpstreamPin.cmake"
    contracts = {pin: {pin}}
    for name in re.findall(r'"([\w.+-]+\.[ch]):[0-9a-f]{64}"', (REPO / pin).read_text()):
        contracts[name] = {pin}
    for manifest in sorted((VM / "src").rglob("*.json")):
        entries = json.loads(manifest.read_text(encoding="utf-8"))
        if isinstance(entries, dict):
            label = manifest.relative_to(REPO).as_posix()
            for field in ("owners", "source_owners"):
                for owner in entries.get(field, {}):
                    contracts.setdefault("vm/" + owner, set()).add(label)
    for name in ("native-frozen.json", "js-frozen.json"):
        path = VM / "tools/common/format" / name
        label = path.relative_to(REPO).as_posix()
        contracts[label] = {label}
        for owner in json.loads(path.read_text(encoding="utf-8"))["files"]:
            # Formatter manifests resolve overlay paths from vm/ and pinned inputs from the root.
            # Track both locations even when this change deletes the frozen file.
            for key in (owner, "vm/" + owner):
                contracts.setdefault(key, set()).add(label)
    for path in ("vm/src/sources.json", "vm/src/common/internal/abi/core-fields.json"):
        contracts[path] = {path}
    return contracts


def changed_paths(revision):
    def paths(*args):
        result = subprocess.check_output(["git", "-C", REPO, *args])
        return {os.fsdecode(p) for p in result.split(b"\0") if p}

    changed = paths("diff", "--no-renames", "--name-only", "-z", revision or "HEAD", "--")
    if revision is None:
        changed.update(paths("ls-files", "--others", "--exclude-standard", "-z"))
    return sorted(changed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--range", dest="revision", help="compare this Git revision or range")
    parser.add_argument("--json", action="store_true", help="emit machine-readable output")
    parser.add_argument("--check", action="store_true", help="fail if protected paths changed")
    args = parser.parse_args()
    owners = protected_files()
    changes = changed_paths(args.revision)
    protected = {}
    for path in changes:
        reasons = sorted(owners.get(path, ()))
        if path.startswith(("vm/asm/", "vm/src/x86/", "vm/src/arm64/")):
            reasons.append("native backend")
        if reasons:
            protected[path] = reasons
    if args.json:
        print(json.dumps({"changed": changes, "protected": protected}, indent=2))
    else:
        for path, reasons in protected.items():
            print(f"{path} ({', '.join(reasons)})")
        print(f"{len(protected)} protected paths among {len(changes)} changed files")
    return int(bool(protected) and (args.check or args.revision is None))


if __name__ == "__main__":
    raise SystemExit(main())
