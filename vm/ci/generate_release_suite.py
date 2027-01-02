"""Build the performance site's releaseSuite from the release benchmark files."""

import json
import re
from pathlib import Path
from statistics import geometric_mean, mean, median


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def mac_metrics(receipt, engine):
    v8 = [x for x in receipt["v8"] if x["engine"] == engine]
    micro = [x["cases"] for x in receipt["micro"] if x["engine"] == engine]
    jet = [x for x in receipt["jet"] if x["engine"] == engine and x["phase"] == "bench"]
    names = {x["name"] for x in jet}
    cases = set(micro[0]) - {"sort_bench"}
    if len(names) != 17 or len(cases) != 56 or len(v8) != 4:
        raise ValueError(f"Incomplete macOS suite for {engine}")
    body = [median(mean(x["body_ms"]) for x in jet if x["name"] == name) for name in names]
    return {
        "score": round(median(x["score"] for x in v8), 1),
        "peakMiB": round(median(x["rss_kib"] for x in v8) / 1024, 1),
        "micro": round(geometric_mean(median(x[k] for x in micro) for k in cases), 2),
        "jet": round(geometric_mean(body), 2),
    }


def build_suite(folder, tag):
    summary = read(folder / "multiplatform-summary.json")
    if summary["version"] != tag:
        raise ValueError("Release suite does not match vm/VERSION")
    rows = {}
    for key, target in summary["targets"].items():
        jet = target.get("jetstream17_ms") or target["jetstream11_ms"]
        npm = target["npm100_ms"]
        hashes = target.get("sha256")
        if hashes and hashes["qjs_turbo"] != hashes["qjs_nojit"]:
            raise ValueError(f"{key} uses different binaries in each mode")
        rows[key] = {
            "label": {"wasm-wasmtime": "WASI · Wasmtime 48", "wasm-node": "WASI · Node.js 24"}.get(
                key, target["label"].split(" (")[0]
            ),
            "host": target["host"],
            "commit": summary["commit"],
            "report": f"MULTIPLATFORM-{folder.name}.md",
            "wins": npm["wins_vs_ng"],
            "engines": {
                k: {
                    "score": target["v8"][k]["median"],
                    "peakMiB": target["v8"][k].get("peak_rss_mib"),
                    "micro": target["micro56_ns"][k],
                    "jet": jet[k]["geomean_ms"],
                    "packages": npm[k]["n"],
                    "npm": npm[k]["gm"],
                }
                for k in ("turbo", "nojit", "ng", "bellard")
            },
        }
    for arch, cpu in (("arm64", "Apple M1"), ("x86_64", "Intel Core i5-7360U")):
        key = f"macos-{arch}"
        receipt = read(folder / f"{key}.json")
        engines = receipt["engines"]
        if (
            engines["turbo-tjit"]["sha256"] != engines["turbo-tvm"]["sha256"]
            or receipt["tag"] != tag
        ):
            raise ValueError(f"Check {key} build and version")
        rows[key] = {
            "label": "macOS ARM64" if arch == "arm64" else "macOS x86-64",
            "host": cpu,
            "commit": receipt["source_commits"]["main"],
            "report": f"{key}.md",
            "engines": {
                name: mac_metrics(receipt, source)
                for name, source in (
                    ("turbo", "turbo-tjit"),
                    ("nojit", "turbo-tvm"),
                    ("ng", "ng"),
                    ("bellard", "bellard"),
                    ("portable", "portable"),
                )
            },
        }
    return rows


def case_medians(runs):
    return {name: median(row["cases"][name] for row in runs) for name in runs[0]["cases"]}


def call_summary(blocks):
    # The third measurement loops inside JS and never crosses the C boundary per iteration.
    five = [geometric_mean(row[:2] + row[3:]) for row in blocks]
    return round(median(five), 2)


def build_workloads(folder, suite):
    samples = read(folder / "workload-samples.json")
    summary = read(folder / "multiplatform-summary.json")
    if any(samples[k] != summary[k] for k in ("version", "commit", "date")):
        raise ValueError("Workload measurements are from a different build")
    order = samples["engines"]
    targets = {}
    for key, row in suite.items():
        engines = list(row["engines"])
        if key in samples["targets"]:
            if order != engines:
                raise ValueError(f"Unexpected engine order for {key}")
            raw = samples["targets"][key]
            source = summary["targets"][key]
            v8 = {k: source["v8"][k]["cases"] for k in engines}
            jet = {
                k: x["cases"]
                for k, x in (source.get("jetstream17_ms") or source["jetstream11_ms"]).items()
            }
            micro = raw.get("micro", {})
            calls = raw.get("callBlocks", {})
            packages = raw["bodyMs"]
            if len(packages) != 100 or any(len(times) != len(order) for times in packages):
                raise ValueError(f"Incomplete npm data for {key}")
            for idx, role in enumerate(order):
                times = [p[idx] for p in packages if p[idx]]
                expected = row["engines"][role]
                if (
                    len(times) != expected["packages"]
                    or abs(geometric_mean(times) - expected["npm"]) > 0.006
                ):
                    raise ValueError(f"Package medians differ for {key}/{role}")
            common = [p for p in packages if p[0] and p[2]]
            if row["wins"] != f"{sum(p[0] < p[2] for p in common)}/{len(common)}":
                raise ValueError(f"Package win count differs for {key}")
        else:
            raw = read(folder / f"{key}.json")
            v8, jet, micro, calls, packages = {}, {}, {}, {}, []
            for role in engines:
                engine = {"turbo": "turbo-tjit", "nojit": "turbo-tvm"}.get(role, role)
                v8[role] = case_medians([x for x in raw["v8"] if x["engine"] == engine])
                for name, value in case_medians(
                    [x for x in raw["micro"] if x["engine"] == engine]
                ).items():
                    if name != "sort_bench":
                        micro.setdefault(name, []).append(value)
                runs = [x for x in raw["jet"] if x["engine"] == engine and x["phase"] == "bench"]
                jet[role] = {
                    name: round(median(mean(x["body_ms"]) for x in runs if x["name"] == name), 2)
                    for name in dict.fromkeys(x["name"] for x in runs)
                }
                blocks = [
                    [x["cases"][name] for name in samples["callCases"]]
                    for x in raw["nsh_jscall"]
                    if x["engine"] == engine
                ]
                if blocks:
                    calls[role] = blocks
        if len(v8["turbo"]) != 8 or len(jet["turbo"]) != (11 if key.startswith("wasm-") else 17):
            raise ValueError(f"Incomplete cases for {key}")
        if not key.startswith("wasm-") and len(micro) != 56:
            raise ValueError(f"Incomplete Micro 56 for {key}")
        matrix = {}
        for name, values in (("v8", v8), ("jet", jet)):
            matrix[name] = {
                case: [values[role].get(case) for role in engines] for case in values["turbo"]
            }
        matrix["micro"] = micro
        matrix["calls"] = {}
        if calls:
            matrix["blocks"] = len(calls["turbo"])
            for i, name in enumerate(samples["callCases"]):
                matrix["calls"][name] = [
                    round(median(x[i] for x in calls[k]), 2) if k in calls else None
                    for k in engines
                ]
            matrix["calls"]["Five C → JS cases"] = [
                call_summary(calls[k]) if k in calls else None for k in engines
            ]
        matrix["packages"] = packages
        targets[key] = matrix
    return {"version": samples["version"], "packages": samples["packages"], "targets": targets}


def jit_history(folder, suite, tag):
    previous = read(folder.parent / "turbo.5" / "linux.json")
    runs = previous["v8"]

    def field(role, key):
        return median(x[key] for x in runs if x["mode"] == role)

    current = suite["linux-x86_64"]
    measurements = read(folder / "multiplatform-summary.json")
    v8 = measurements["targets"]["linux-x86_64"]["v8"]

    def build(version, date, commit, score, off, ng, peak, cases, baseline):
        return {
            "version": version,
            "shortLabel": version[1:].replace(".0-turbo.", "-t."),
            "date": date,
            "measurement": f"Linux x86-64 · TJIT + RJIT ({commit[:8]})",
            "baselineVersion": "0.18.0",
            "v8Score": score,
            "baselineV8Score": ng,
            "ratioVsNg": score / ng,
            "offScore": off,
            "peakRssKiB": peak,
            "summary": f"JIT off scored {off:,.1f} in the same session. Default scored {score / off:.2f}× as high.",
            "subtests": cases,
            "baselineSubtests": baseline,
        }

    return [
        build(
            "v0.18.0-turbo.5",
            "2026-12-31",
            previous["commit"],
            field("default", "score"),
            field("off", "score"),
            field("ng", "score"),
            field("default", "rssKiB"),
            case_medians([x for x in runs if x["mode"] == "default"]),
            case_medians([x for x in runs if x["mode"] == "ng"]),
        ),
        build(
            tag,
            measurements["date"],
            current["commit"],
            v8["turbo"]["median"],
            v8["nojit"]["median"],
            v8["ng"]["median"],
            v8["turbo"]["peak_rss_mib"] * 1024,
            v8["turbo"]["cases"],
            v8["ng"]["cases"],
        ),
    ]


def main():
    root = Path(__file__).resolve().parents[2]
    path = root / "perf-site/data/benchmarks.json"
    site = read(path)
    folder = root / Path(site["releaseComparison"]["report"]).parent
    tag = "v" + (root / "vm/VERSION").read_text(encoding="utf-8").strip()
    site["releaseSuite"] = build_suite(folder, tag)
    suite = site["releaseSuite"]
    workloads = build_workloads(folder, suite)
    text = json.dumps(workloads, ensure_ascii=False, indent=2)
    text = re.sub(
        r"\[[^\[\]{}]+\]", lambda m: json.dumps(json.loads(m[0]), ensure_ascii=False), text
    )
    path.with_name("release-workloads.json").write_bytes((text + "\n").encode("utf-8"))
    archive = [x for x in site["versionHistory"] if "offScore" not in x]
    site["versionHistory"] = archive + jit_history(folder, suite, tag)
    path.write_bytes((json.dumps(site, indent=2, ensure_ascii=False) + "\n").encode("utf-8"))


if __name__ == "__main__":
    main()
