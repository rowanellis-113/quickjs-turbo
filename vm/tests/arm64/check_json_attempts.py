"""Verify ARM64 JSON.stringify enters qjs_json_stringify_fast once per JS call."""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

FIXTURE_JS = """\
let calls = 0;
const record = { a: 1, b: 2, c: 3, d: 4, e: 5 };
if (scriptArgs[1] === "getter") {
  Object.defineProperty(record, "e", {
    enumerable: true,
    get() {
      calls++;
      return 5;
    },
  });
}
function encode(o) {
  let size = 0;
  for (let i = 0; i < 24; i++) size += JSON.stringify(o).length;
  return size;
}
print(encode(record), calls);
"""

EDGE_JS = """\
let nestedCalls = 0;
const reentrant = { a: 1 };
Object.defineProperty(reentrant, "b", {
  enumerable: true,
  get() {
    nestedCalls++;
    if (nestedCalls === 1) return JSON.stringify(reentrant);
    return 2;
  },
});
const nestedOut = JSON.stringify(reentrant);
const expectedNested = JSON.stringify({ a: 1, b: '{"a":1,"b":2}' });
if (nestedOut !== expectedNested || nestedCalls !== 2) {
  throw new Error("reentrant mismatch: " + nestedOut + " calls=" + nestedCalls);
}

let threw = false;
const throwing = { a: 1 };
Object.defineProperty(throwing, "b", {
  enumerable: true,
  get() {
    throw new Error("boom");
  },
});
try {
  JSON.stringify(throwing);
} catch (e) {
  threw = e.message === "boom";
}
if (!threw) throw new Error("throwing getter did not propagate");
const afterThrow = JSON.stringify({ a: 1, b: 2 });
if (afterThrow !== '{"a":1,"b":2}') throw new Error("post-throw mismatch: " + afterThrow);
print("AARCH64_JSON_EDGES_OK");
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--exe", type=Path, required=True)
    ap.add_argument("--runner", nargs=argparse.REMAINDER, required=True)
    args = ap.parse_args()

    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
    from common.paths import activate_tools

    activate_tools()
    from elf64 import Elf64

    symbols = {
        s["name"]: s
        for s in Elf64.read(args.exe, expected_machine=183).symbols()
        if s["type"] == 2 and s["size"]
    }
    if "qjs_json_stringify_fast" not in symbols:
        raise SystemExit("Missing qjs_json_stringify_fast symbol in ARM64 image")
    if not args.runner or "qemu" not in Path(args.runner[0]).name.lower():
        raise SystemExit(f"Expected QEMU runner for unchained entry tracing, got: {args.runner!r}")

    tmp = Path(tempfile.mkdtemp(prefix="qjs-arm64-json-attempts-"))
    try:
        fixture = tmp / "json_attempts.mjs"
        fixture.write_text(FIXTURE_JS, encoding="utf-8", newline="\n")
        counts = {}
        for case, expected_out in (("plain", "744 0"), ("getter", "744 24")):
            log = tmp / f"qemu-{case}.log"
            cmd = [
                *args.runner,
                "-d",
                "in_asm,exec,nochain",
                "-D",
                str(log),
                str(args.exe),
                str(fixture),
                case,
            ]
            proc = subprocess.run(cmd, check=True, capture_output=True, text=True)
            actual_out = proc.stdout.strip()
            if actual_out != expected_out:
                raise SystemExit(
                    f"Case {case}: expected output {expected_out!r}, got {actual_out!r}"
                )
            data = log.read_bytes()
            targets = set(
                re.findall(rb"^IN: qjs_json_stringify_fast\r?\n0x([0-9a-f]+):", data, re.M)
            )
            if not targets:
                raise SystemExit(f"Case {case}: qjs_json_stringify_fast never entered")
            entry = min(int(t, 16) for t in targets)
            pat = (
                rb"^Trace \d+: \S+ \[[^/]+/0*"
                + format(entry, "x").encode()
                + rb"/[^\]]+\] qjs_json_stringify_fast$"
            )
            entries = len(re.findall(pat, data, re.M))
            if entries != 24:
                raise SystemExit(
                    f"Case {case}: expected 24 qjs_json_stringify_fast entries, got {entries}"
                )
            counts[case] = entries

        edge_js = tmp / "json_edges.mjs"
        edge_js.write_text(EDGE_JS, encoding="utf-8", newline="\n")
        edge_proc = subprocess.run(
            [*args.runner, str(args.exe), str(edge_js)], check=True, capture_output=True, text=True
        )
        if "AARCH64_JSON_EDGES_OK" not in edge_proc.stdout:
            raise SystemExit(f"Unexpected edge output: {edge_proc.stdout!r}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    print(f"AARCH64_JSON_ATTEMPTS_OK plain={counts['plain']} getter={counts['getter']}")


if __name__ == "__main__":
    main()
