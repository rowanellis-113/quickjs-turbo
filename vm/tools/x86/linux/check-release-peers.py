"""Verify the Linux release charts against the raw same-host peer measurements."""

import argparse
import json
import math
from pathlib import Path
import re
import statistics


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


PEERS = ("turbo", "node", "bellard", "ng")
ROLES = (*PEERS, "density", "previous")


def check(condition, message):
    if not condition:
        raise ValueError(message)


def summarize(receipt):
    engines = receipt["engines"]
    check(set(ROLES) <= set(engines), "Incomplete release cohort")
    check("--jitless" in engines["node"]["args"], "Node reference requires --jitless")
    check(engines["bellard"]["version"] == "2026-06-04", "Bellard reference version differs")
    summaries = {}
    for name in ROLES:
        result = {}
        for suite, count, size in (("v8", 4, 8), ("micro", 6, 57)):
            runs = [r for r in receipt[suite] if r["engine"] == name]
            check(
                [r["block"] for r in runs] == list(range(1, count + 1)), f"{suite}: {name} blocks"
            )
            keys = set(receipt[suite][0]["cases"])
            check(len(keys) == size, f"{suite}: {name} case count")
            check(all(set(r["cases"]) == keys for r in runs), f"{suite}: {name} case names")
            cases = {k: statistics.median(r["cases"][k] for r in runs) for k in runs[0]["cases"]}
            check(
                all(x > 0 and math.isfinite(x) for x in cases.values()),
                f"{suite}: invalid time/score",
            )
            result[suite + "_cases"] = cases
            result[suite + "_rss"] = statistics.median(r["rss_kib"] for r in runs) / 1024
            if suite == "v8":
                result["v8v7"] = statistics.median(r["score"] for r in runs)
            else:
                result["sort"] = cases["sort_bench"]
                result["micro56"] = statistics.geometric_mean(
                    v for k, v in cases.items() if k != "sort_bench"
                )
                result["micro57"] = statistics.geometric_mean(cases.values())
        expected = set(receipt["jet_checks"]["compatibility"])
        check(len(expected) == 17, "JetStream requires all 17 workloads")
        times, cold, memory = {}, {}, {}
        for case in sorted(expected):
            rows = [r for r in receipt["jet"] if r["engine"] == name and r["name"] == case]
            check([r["block"] for r in rows] == [1, 2], f"JetStream: {name}/{case} blocks")
            check(
                all(len(r["body_ms"]) == 2 for r in rows), f"JetStream: {name}/{case} measurements"
            )
            times[case] = statistics.median(statistics.mean(r["body_ms"]) for r in rows)
            cold[case] = statistics.median(r["cold_ms"] for r in rows)
            memory[case] = statistics.median(r["rss_kib"] for r in rows) / 1024
        result.update(
            jet_cases=times,
            js17=statistics.geometric_mean(times.values()),
            jet_cold=statistics.geometric_mean(cold.values()),
            jet_rss=statistics.median(memory.values()),
            rss=result["v8_rss"],
        )
        summaries[name] = result
    return summaries


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    root = Path(__file__).resolve().parents[4]
    parser.add_argument("--site-data", type=Path, default=root / "perf-site/data/benchmarks.json")
    args = parser.parse_args()
    site = read(args.site_data)
    linux = site["platforms"]["linux-x86_64"]
    receipt = read(root / linux["receipt"])
    tag = "v" + (root / "vm/VERSION").read_text(encoding="utf-8").strip()
    check(tag == site["latestVersion"] == receipt["tag"], "Product, site and receipt tags differ")
    check(linux["baselineLabel"].split()[0] == receipt["tag"], "Linux cohort and receipt differ")
    results = summarize(receipt)
    history = site["versionHistory"]
    check(
        history[-1]["version"] == receipt["tag"], "History must end with the measured Linux release"
    )
    for entry, role in zip(history[-2:], ("previous", "turbo")):
        expected = results[role]
        check(
            entry["version"] == receipt["engines"][role]["version"],
            "History control or release differs",
        )
        check(entry["date"] == receipt["date_started"], "History measurement date differs")
        fields = {
            "v8Score": expected["v8v7"],
            "baselineV8Score": results["ng"]["v8v7"],
            "nodeV8Score": results["node"]["v8v7"],
            "ratioVsNg": expected["v8v7"] / results["ng"]["v8v7"],
            "ratioVsV8": 100 * expected["v8v7"] / results["node"]["v8v7"],
            "peakRssKiB": expected["rss"] * 1024,
        }
        for key, value in fields.items():
            check(abs(entry[key] - value) < 0.001, f"History: {role} {key}")
        for field, engine in (("subtests", role), ("baselineSubtests", "ng")):
            cases = results[engine]["v8_cases"]
            check(entry[field].keys() == cases.keys(), f"History: {role} {field} case names")
            for case, value in cases.items():
                check(abs(entry[field][case] - value) < 0.001, f"History: {role} {case}")
    readme = (root / "README.md").read_text(encoding="utf-8").replace("`", "")
    report_path = linux["sourceDoc"]
    short_version = tag.split("-")[-1]
    check(Path(report_path).name == f"BENCHMARK-{short_version}.md", "Wrong release report")
    links = re.findall(r"\[([^\]\n]+)\]\(([^)\n]+)\)", readme)
    version_label = re.compile(rf"\b{re.escape(short_version)}\b")
    check(
        any(target == report_path and version_label.search(label) for label, target in links),
        f"README: missing report link labelled {short_version}",
    )
    report = (root / report_path).read_text(encoding="utf-8").replace("`", "")
    baseline_path = root / "vm/docs/architecture/common/PRODUCT-BASELINE.txt"
    baseline = baseline_path.read_text(encoding="utf-8")
    for peer in ROLES:
        values = results[peer]
        label = receipt["engines"][peer]["label"]
        row = (
            f"| {label} | {values['v8v7']:,.1f} | {values['micro56']:.2f} | "
            f"{values['js17']:.2f} | {values['rss']:.1f} |"
        )
        if peer in PEERS:
            check(row in readme, f"README: {label} release row")
        check(row in report, f"Release report: {label} release row")
        check(row in baseline, f"Product baseline: {label} release row")
    metrics = {m["id"]: m for m in site["heroMetrics"]}
    for key in ("v8v7", "micro56", "js17", "rss"):
        rows = {r["id"]: r for r in metrics[key]["engines"]}
        check(set(PEERS) <= set(rows), f"Missing peer in {key} chart")
        for peer in PEERS:
            check(rows[peer]["label"] == receipt["engines"][peer]["label"], f"{key}: {peer} label")
            check(abs(rows[peer]["value"] - results[peer][key]) < 0.001, f"{key}: {peer} value")
    for suite, rows, node_field in (
        ("v8_cases", linux["v8SubtestBars"], "node"),
        ("jet_cases", linux["jetstream17"]["cases"], "v8"),
    ):
        keys = {r["name"] for r in rows}
        for peer in PEERS:
            cases = results[peer][suite]
            check(len(rows) == len(cases) and keys == set(cases), f"{suite}: chart workloads")
            field = {"ng": "stock", "node": node_field}.get(peer, peer)
            for row in rows:
                check(
                    abs(row[field] - cases[row["name"]]) < 0.001, f"{suite}: {row['name']} {peer}"
                )
    print("Verified release report, baseline, README, history, four charts and 17 workloads.")


if __name__ == "__main__":
    main()
