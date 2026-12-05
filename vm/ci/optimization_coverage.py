"""Inventory Turbo source owners and report measured C lines and branch outcomes per image."""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import subprocess


VM = Path(__file__).resolve().parents[1]
SUFFIXES = {".c", ".h", ".inc", ".S", ".s", ".asm", ".py"}
TARGETS = ("qjs-core", "qjs", "qjs-libc", "qjs-cdp-core", "qjs-cdp")


def inventory():
    owners = {}
    for directory in ("src", "asm", "tools"):
        for path in sorted((VM / directory).rglob("*")):
            if path.is_file() and path.suffix in SUFFIXES:
                owners[path.relative_to(VM).as_posix()] = {"status": "unmeasured"}
    return owners


def collect(build, gcov, owners):
    # Include compiled units with no .gcda so an unexecuted unit contributes zeros.
    notes = sorted(
        path
        for target in TARGETS
        for path in (build / "CMakeFiles" / (target + ".dir")).rglob("*.gcno")
    )
    if not notes or not any(path.with_suffix(".gcda").exists() for path in notes):
        raise ValueError(
            "No executed GCC coverage build found. Build with --coverage and run tests first."
        )
    measured = {}
    units = {}
    generated = (build / "generated").resolve()
    for note in notes:
        output = subprocess.run(
            [gcov, "--json-format", "--branch-probabilities", "--stdout", str(note)],
            capture_output=True,
            check=True,
        )
        data = json.loads(output.stdout)
        units[note.relative_to(build).as_posix()] = {
            "notes_sha256": hashlib.sha256(note.read_bytes()).hexdigest(),
            "executed": note.with_suffix(".gcda").exists(),
        }
        for file in data["files"]:
            path = (Path(data["current_working_directory"]) / file["file"]).resolve()
            if path.is_relative_to(generated):
                name = "generated/" + path.relative_to(generated).as_posix()
            elif path.is_relative_to(VM) and path.relative_to(VM).as_posix() in owners:
                name = path.relative_to(VM).as_posix()
            else:
                continue
            record = measured.setdefault(
                name, {"lines": {}, "branches": 0, "taken": 0, "missing": set()}
            )
            for line in file["lines"]:
                n = line["line_number"]
                record["lines"][n] = record["lines"].get(n, False) or line["count"] > 0
                for edge in line["branches"]:
                    record["branches"] += 1
                    if edge["count"] > 0:
                        record["taken"] += 1
                    else:
                        record["missing"].add(n)
    for name, record in measured.items():
        lines = record["lines"]
        hit = sum(lines.values())
        owners[name] = {
            "status": "executed" if hit else "compiled-unhit",
            "lines": len(lines),
            "hit_lines": hit,
            "unhit_lines": sorted(n for n in lines if not lines[n]),
            "branch_outcomes": record["branches"],
            "taken_outcomes": record["taken"],
            "lines_with_untaken_outcomes": sorted(record["missing"]),
        }
    return units


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--gcov", help="Matching GCC gcov executable for an instrumented build")
    parser.add_argument(
        "--baseline", type=Path, help="Earlier report from the same instrumented objects"
    )
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    build = args.build.resolve()
    owners = inventory()
    units = collect(build, args.gcov, owners) if args.gcov else {}
    mechanism_index = json.loads(
        (VM / "docs/architecture/x86/linux/LINUX-MECHANISMS.json").read_text()
    )
    summary = {}
    for layer in ("src", "asm", "tools", "generated"):
        rows = [v for k, v in owners.items() if k.startswith(layer + "/")]
        summary[layer] = {
            "files": dict(Counter(row["status"] for row in rows)),
            **{
                field: sum(row.get(field, 0) for row in rows)
                for field in ("hit_lines", "lines", "taken_outcomes", "branch_outcomes")
            },
        }
    report = {
        "backend": json.loads((build / "interpreter-backend.json").read_text())["effective"],
        "gcov": subprocess.check_output([args.gcov, "--version"], text=True).splitlines()[0]
        if args.gcov
        else None,
        "mechanism_index": [row["family"] for row in mechanism_index["execution_families"]],
        "bundle_index": [row["id"] for row in mechanism_index["declared_bundle"]],
        "summary": summary,
        "objects": units,
        "sources": owners,
    }
    if args.baseline:
        previous = json.loads(args.baseline.read_text(encoding="utf-8"))
        if not units or {k: v["notes_sha256"] for k, v in units.items()} != {
            k: v["notes_sha256"] for k, v in previous["objects"].items()
        }:
            raise ValueError("Coverage comparison requires the same instrumented object files")
        changes = {}
        for name, row in owners.items():
            if "lines" not in row:
                continue
            before = previous["sources"][name]
            new_lines = sorted(set(before["unhit_lines"]) - set(row["unhit_lines"]))
            delta = row["taken_outcomes"] - before["taken_outcomes"]
            if new_lines or delta:
                changes[name] = {"newly_hit_lines": new_lines, "net_taken_outcomes": delta}
        report["change_from"] = {
            "baseline_sha256": hashlib.sha256(args.baseline.read_bytes()).hexdigest(),
            "sources": changes,
        }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(json.dumps(summary, sort_keys=True))


if __name__ == "__main__":
    main()
