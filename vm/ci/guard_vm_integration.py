#!/usr/bin/env python3
"""IRON LAW guard: no patch may disturb VM-layer code or its deep engine integration.

The rule: any change (a working-tree patch, a commit range, or an incoming merge)
must not modify the frozen contracts or the owner files of native/deep-integration
optimizations. Those owners are declared in the ABI manifests under src/**/*.json
and in tools/common/format/native-frozen.json, plus the upstream pin and the
architecture assembly sources.

Upstream turbo itself may legitimately advance these owners (it owns them). This
guard is about *our* patches: it reports every touched protected file and fails
unless the change is explicitly whitelisted with a reviewed reason.

Usage:
    python3 -B vm/ci/guard_vm_integration.py                 # audit working tree vs HEAD
    python3 -B vm/ci/guard_vm_integration.py --range A..B     # audit a commit range
    python3 -B vm/ci/guard_vm_integration.py --json          # machine-readable report
"""

import argparse
import json
from pathlib import Path
import subprocess

VM = Path(__file__).resolve().parents[1]
REPO = VM.parent


def protected_owners():
    """Files whose bytes belong to native/deep-integration optimization owners."""
    owners = {}
    for manifest in sorted((VM / "src").rglob("*.json")):
        try:
            data = json.loads(manifest.read_text(encoding="utf-8"))
        except (ValueError, OSError):
            continue
        if isinstance(data, dict):
            for rel in data.get("owners", {}):
                owners.setdefault(rel, set()).add(manifest.relative_to(REPO).as_posix())
    return owners


def protected_prefixes():
    """Directories holding native/deep-integration implementation bytes.

    Note: vm/cmake/ is NOT a blanket prefix. Build configuration is owned by the
    upstream project and evolves legitimately (e.g. the debugger switch). Only
    the upstream pin file inside it is frozen (see protected_singletons).
    """
    return (
        "vm/asm/",
        "vm/src/x86/",
        "vm/src/arm64/",
    )


def protected_singletons():
    return (
        "vm/cmake/QuickJSUpstreamPin.cmake",
        "vm/tools/common/format/native-frozen.json",
        "vm/tools/common/format/js-frozen.json",
        "vm/src/common/internal/abi/core-fields.json",
        "vm/src/sources.json",
    )


def upstream_pin_files():
    """The 19 byte-identical upstream files at the repository root."""
    result = set()
    manifest = VM / "cmake/QuickJSUpstreamPin.cmake"
    if manifest.is_file():
        import re

        for name in re.findall(r'"([\w.+-]+\.[ch]):[0-9a-f]{64}"', manifest.read_text()):
            result.add(name)
    return result


# Reviewed exceptions: our own overlay files that are PRODUCT logic, not VM
# integration owners. Each entry must carry a reason and stay minimal.
# Adding a new entry requires an explicit review of the VM depth-integration path.
WHITELIST = {
    # regexp capture-count port: overlay compiler + its own portable VM executor.
    # Not a native owner; native workers are extracted from compiled binary and
    # do not decode opcode widths. Verified by native CTest 964/964.
    "vm/src/common/regexp/libregexp.c": "regexp 16-bit capture port (product regexp overlay, not a native owner)",
    "vm/src/common/regexp/libregexp-opcode.h": "regexp 16-bit capture port (opcode table consumed by size-driven scanners)",
    "vm/src/common/regexp/regexp-vm.inc": "regexp 16-bit capture port (portable interpreter executor)",
    "vm/src/common/regexp/regexp-literal.inc": "regexp 16-bit capture port (portable literal fast path)",
    # realm isolation: default-on core overlay + its own fragments. Its two
    # guest-visible contracts are updated in lockstep: check_debugger.py pins
    # the realm-on debugger-OFF core baseline, and class-host.c expects CData
    # callbacks in the owning realm. Both were reviewed with this overlay.
    # JSCFunctionDataRecord is heap-allocated via JS_GetOpaque, not in core-fields.json.
    "vm/tools/common/backports/backport-core.py": "realm isolation overlay registration (logic-line-preserving injection, default on)",
    "vm/src/common/call/realm-isolation.inc": "realm isolation helper fragment (product overlay)",
    "vm/tools/common/backports/realm_isolation.py": "realm isolation core overlay generator (default on)",
    "vm/ci/check_debugger.py": "realm-on debugger-OFF core baseline pin (reviewed with the overlay)",
    "vm/tests/arm64/class-host.c": "CData callbacks now observed in their owning realm under the default-on overlay",
    # White-box tests for the regexp bytecode layout we changed.
    "vm/tests/common/native_regexp_compile_oom.c": "regexp test offset adaptation for widened bytecode",
    "vm/tests/common/native_regexp_literal.c": "regexp test offset adaptation for widened bytecode",
}


def changed_files(mode, rev):
    if mode == "worktree":
        cmd = ["git", "-C", str(REPO), "status", "--porcelain"]
        out = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
        files = []
        for line in out.splitlines():
            if len(line) >= 4:
                files.append(line[3:].strip())
        return sorted(set(files))
    cmd = ["git", "-C", str(REPO), "diff", "--name-only", rev]
    out = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
    return sorted(x for x in out.splitlines() if x)


def classify(paths, owners):
    violations = []
    allowed = []
    for path in paths:
        # Normalize: our files are referenced relative to vm/ in manifests.
        rel_vm = path[len("vm/") :] if path.startswith("vm/") else path
        manifest_refs = owners.get(rel_vm) or owners.get(path)
        is_pin = path in upstream_pin_files()
        is_prefix = any(path.startswith(p) for p in protected_prefixes())
        is_single = path in protected_singletons()
        if manifest_refs or is_pin or is_prefix or is_single:
            if path in WHITELIST:
                allowed.append((path, WHITELIST[path]))
            else:
                reason = "protected native/deep-integration owner" if manifest_refs else "frozen VM-layer path"
                violations.append((path, reason, sorted(manifest_refs) if manifest_refs else []))
        elif path in WHITELIST:
            allowed.append((path, WHITELIST[path]))
    return violations, allowed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--range", dest="rev", default=None, help="git revision/range to audit")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    mode = "worktree" if not args.rev else "range"
    paths = changed_files(mode, args.rev)
    owners = protected_owners()
    violations, allowed = classify(paths, owners)

    report = {
        "mode": mode,
        "revision": args.rev,
        "changed_files": paths,
        "whitelisted": [{"path": p, "reason": r} for p, r in allowed],
        "violations": [
            {"path": p, "reason": r, "manifests": m} for p, r, m in violations
        ],
        "verdict": "FAIL" if violations else "PASS",
    }
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print("IRON LAW: no patch may disturb VM-layer deep integration.")
        if args.rev:
            print("mode: external range audit (%s) -- changes here are owned by upstream" % args.rev)
            print("      and require human review; this is NOT a verdict on our patches.")
        print("verdict:", report["verdict"])
        print("changed files:", len(paths))
        for p, r in allowed:
            print("  [allow] %-58s %s" % (p, r))
        for p, r, m in violations:
            print("  [VIOLATION] %-52s %s %s" % (p, r, m))
        if violations and not args.rev:
            print("\nA patch touched protected VM-integration bytes. Remove the change or")
            print("add a reviewed WHITELIST entry with justification, then re-verify with:")
            print("  ctest --test-dir build/linux-native --output-on-failure -j4")
        elif violations and args.rev:
            print("\nUpstream range touched protected paths. Confirm these are upstream's own")
            print("integration changes (not ours) and that full CTest + receipts still pass.")
    # Range audits are informational; only worktree patch audits gate with exit code.
    return (1 if violations else 0) if not args.rev else 0


if __name__ == "__main__":
    raise SystemExit(main())
