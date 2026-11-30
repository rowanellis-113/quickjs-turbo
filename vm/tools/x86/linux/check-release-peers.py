"""Verify the Linux release charts against the raw same-host peer measurements."""

import argparse
import json
import math
from pathlib import Path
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
    check(linux["baselineLabel"].split()[0] == receipt["tag"], "Linux cohort and receipt differ")
    results = summarize(receipt)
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
    print("Release peer comparison verified (4 charts, 17 workloads).")


if __name__ == "__main__":
    main()
