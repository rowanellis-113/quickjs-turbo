"""Observe named VM assembly entries in a local qjs image while checking its JS results."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from optimization_programs import program


DISPATCH = "JS_FrameCallEntryDispatch"
SEGMENT = "JS_CVMRunFastSegment"
REQUIRED_CVM = {
    "cvm_op_add",
    "cvm_op_mul",
    "cvm_op_mod",
    "cvm_op_sar",
    "cvm_op_strict_neq",
    "cvm_op_get_arg3",
    "cvm_op_put_arg3",
    "cvm_op_get_field",
    "cvm_bail",
}
LABEL = re.compile(
    r"^\s*_?(JS_FrameCallEntryDispatch|JS_FrameInterp|JS_CVMRunFastSegment|(?:\.L|L_?)?cvm_(?:op_\w+|bail))"
    r"\s*(?::|\s+PROC\b)",
    re.MULTILINE | re.ASCII,
)


def elf_segment_offsets(exe, symbols):
    # GDB omits ELF .L names from its minimal-symbol index. Use the final image's
    # text symbols and check that every requested address is within the segment.
    listing = subprocess.check_output(["nm", "-S", "--defined-only", str(exe)], text=True)
    match = re.search(rf"^(\w+) (\w+) [tT] {SEGMENT}$", listing, re.MULTILINE)
    if not match:
        return {}
    start, size = (int(v, 16) for v in match.groups())
    offsets = {}
    for addr, name in re.findall(r"^(\w+) [tT] (\.Lcvm_\w+)$", listing, re.MULTILINE):
        offset = int(addr, 16) - start
        if name in symbols and 0 <= offset < size:
            offsets[name] = offset
    return offsets


def trace(exe, symbols, offsets, directory, kind, tool, disabled):
    commands = []
    if kind == "gdb":
        commands += [
            "set confirm off",
            "set pagination off",
            "set disable-randomization off",
            "set breakpoint pending on",
        ]
        for symbol in symbols:
            location = f"*('{SEGMENT}'+{offsets[symbol]})" if symbol in offsets else f"'{symbol}'"
            commands += [
                f"tbreak {location}",
                "commands",
                "silent",
                f'printf "QJS_ASM_HIT {symbol}\\n"',
                "continue",
                "end",
            ]
        commands += ["run", "if $_exitcode != 0", "quit 1", "end"]
        args = [tool, "-nx", "--batch", "-x", "commands", "--args", str(exe), "program.js"]
    else:
        commands += ["settings set target.disable-aslr false"]
        for symbol in symbols:
            commands.append(
                f"""breakpoint set --name '{symbol}' --one-shot true --auto-continue true --command "script print('QJS_ASM_HIT {symbol}')" """
            )
        # Some LLDB hosts send inferior stdout to a separate console.
        (directory / "js-stdout.txt").unlink(missing_ok=True)
        commands += ["process launch --stdout js-stdout.txt", "process status"]
        args = [tool, "--no-lldbinit", "--batch", "-s", "commands", "--", str(exe), "program.js"]
    (directory / "commands").write_text("\n".join(commands) + "\n", encoding="utf-8")
    env = {k: v for k, v in os.environ.items() if not k.startswith("QJS_")}
    # Observe the native interpreter & CVM assembly segments directly; otherwise
    # default-on Baseline JIT (TJIT) tiers up hot loops before CVM opcodes run.
    env["QJS_BASELINE_JIT"] = "0"
    if disabled:
        env["QJS_DISABLE_CVM_NATIVE_SEGMENTS"] = "1"
    result = subprocess.run(
        args,
        cwd=directory,
        env=env,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=120,
    )
    if result.returncode or (
        kind == "lldb" and not re.search(r"exited with status = 0\b", result.stdout)
    ):
        raise RuntimeError((result.stdout + result.stderr)[-4000:])
    stdout = (
        (directory / "js-stdout.txt").read_text(encoding="utf-8")
        if kind == "lldb"
        else result.stdout
    )
    rows = [json.loads(s) for s in stdout.splitlines() if s.startswith("[[")]
    hits = set(re.findall(r"^QJS_ASM_HIT ([.\w]+)\s*$", result.stdout, re.MULTILINE))
    return rows, hits


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--kind", choices=("gdb", "lldb"), required=True)
    parser.add_argument("--tool", help="Debugger path, defaults to --kind")
    parser.add_argument("--seed", default=17000, type=int)
    parser.add_argument("--count", default=1, type=int)
    parser.add_argument("--require-cvm-detail", action="store_true")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    exe = args.exe.resolve(strict=True)
    files = [p for p in (args.build / "generated").rglob("*") if p.suffix.lower() in (".s", ".asm")]
    symbols = sorted({s for p in files for s in LABEL.findall(p.read_text(encoding="utf-8"))})
    dispatch = DISPATCH if DISPATCH in symbols else "JS_FrameInterp"
    if dispatch not in symbols:
        parser.error("Native dispatch entry missing from generated assembly")
    if dispatch == DISPATCH and "JS_FrameInterp" in symbols:
        symbols.remove("JS_FrameInterp")
    if args.count < 1:
        parser.error("--count must be positive")
    backend = json.loads((args.build / "interpreter-backend.json").read_text())["effective"]
    offsets = (
        elf_segment_offsets(exe, symbols)
        if backend == "LINUX_AARCH64" and args.kind == "gdb"
        else {}
    )
    report = {
        "backend": backend,
        "image_sha256": hashlib.sha256(exe.read_bytes()).hexdigest(),
        "debugger": args.kind,
        "symbols": symbols,
        "linked_segment_offsets": offsets,
        "cases": [],
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    seen = set()
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        for seed in range(args.seed, args.seed + args.count):
            source, expected = program(seed)
            (directory / "program.js").write_bytes(source.encode())
            case = {
                "seed": seed,
                "source_sha256": hashlib.sha256(source.encode()).hexdigest(),
                "runs": {},
            }
            report["cases"].append(case)
            try:
                for mode in ["default", "segments-off"] if SEGMENT in symbols else ["default"]:
                    rows, hits = trace(
                        exe,
                        symbols,
                        offsets,
                        directory,
                        args.kind,
                        args.tool or args.kind,
                        mode == "segments-off",
                    )
                    case["runs"][mode] = sorted(hits)
                    ok = json.dumps(rows) == json.dumps([expected]) and dispatch in hits
                    if SEGMENT in symbols:
                        ok = ok and ((SEGMENT in hits) == (mode == "default"))
                    if (args.require_cvm_detail or backend == "LINUX_X86_64") and mode == "default":
                        opcodes = {s[s.index("cvm_") :] for s in hits if "cvm_" in s}
                        missing = REQUIRED_CVM - opcodes
                        if missing:
                            raise ValueError(
                                f"Seed {seed} missed required CVM labels: {sorted(missing)}"
                            )
                    if mode == "segments-off":
                        ok = ok and not any("cvm_" in s for s in hits)
                    if not ok:
                        raise ValueError(f"Native route or JS result mismatch: {mode}, seed {seed}")
                new = set(case["runs"]["default"]) - seen
                if new:
                    case["newly_observed"] = sorted(new)
                    corpus = args.output.parent / (args.output.stem + "-corpus")
                    corpus.mkdir(exist_ok=True)
                    (corpus / f"{seed}.js").write_bytes(source.encode())
                    seen.update(new)
                case["passed"] = True
            except Exception:
                case["passed"] = False
                args.output.with_suffix(".failed.js").write_bytes(source.encode())
                raise
            finally:
                report["unobserved"] = sorted(set(symbols) - seen)
                args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Observed {len(seen)} of {len(symbols)} named assembly entries over {args.count} seeds")


if __name__ == "__main__":
    main()
