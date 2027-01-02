"""Verify the release charts and documentation against same-host measurements."""

import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess

from generate_release_suite import build_suite, build_workloads, jit_history


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


PEERS = ("turbo", "node", "bellard", "ng")
ROLES = (*PEERS, "density", "previous")


def check(condition, message):
    if not condition:
        raise ValueError(message)


def summarize(receipt):
    engines = receipt["engines"]
    expected_roles = (*PEERS, "density") if receipt.get("platform") == "macos-arm64" else ROLES
    check(set(expected_roles) <= set(engines), "Incomplete release cohort")
    check("--jitless" in engines["node"]["args"], "Node reference requires --jitless")
    check(engines["bellard"]["version"] == "2026-06-04", "Bellard reference version differs")
    missing = {(e["engine"], e["name"]) for e in receipt.get("compatibility_exceptions", [])}
    return summarize_runs(engines, receipt, set(receipt["jet_checks"]["compatibility"]), missing)


def summarize_runs(engines, receipt, expected, missing, micro_blocks=6):
    summaries = {}
    for name in engines:
        result = {}
        for suite, count, size in (("v8", 4, 8), ("micro", micro_blocks, 57)):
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
        check(len(expected) == 17, "JetStream requires all 17 workloads")
        times, cold, memory = {}, {}, {}
        for case in sorted(expected):
            rows = [r for r in receipt["jet"] if r["engine"] == name and r["name"] == case]
            if (name, case) in missing:
                check(not rows, f"Unexpected timing for incomplete case {name}/{case}")
                times[case] = None
                continue
            check([r["block"] for r in rows] == [1, 2], f"JetStream: {name}/{case} blocks")
            check(
                all(len(r["body_ms"]) == 2 for r in rows), f"JetStream: {name}/{case} measurements"
            )
            times[case] = statistics.median(statistics.mean(r["body_ms"]) for r in rows)
            cold[case] = statistics.median(r["cold_ms"] for r in rows)
            memory[case] = statistics.median(r["rss_kib"] for r in rows) / 1024
        complete = len(cold) == len(expected)
        result.update(
            jet_cases=times,
            js17=statistics.geometric_mean(times.values()) if complete else None,
            jet_cold=statistics.geometric_mean(cold.values()) if complete else None,
            jet_rss=statistics.median(memory.values()) if complete else None,
            rss=result["v8_rss"],
        )
        summaries[name] = result
    return summaries


def summarize_m1(raw):
    """Recompute the three-engine Apple M1 comparison from its process records."""
    engines = raw["metadata"]["engines"]
    check(set(engines) == {"turbo", "previous", "ng"}, "M1 engine set")
    check(raw["metadata"]["host"] == "Apple M1", "M1 host")
    runs = raw["samples"]
    check(all(r["rc"] == 0 for r in runs), "M1 failed process")
    suites = {
        k: [r for r in runs if r["suite"] == k] for k in ("v8", "micro", "jet", "jet_compatibility")
    }
    cases = {r["name"] for r in suites["jet_compatibility"]}
    check(len(cases) == 17, "M1 JetStream case count")
    for phase, blocks in (("jet_compatibility", (0,)), ("jet", (1, 2))):
        rows = suites[phase]
        expected = {(k, c, b) for k in engines for c in cases for b in blocks}
        actual = [(r["engine"], r["name"], r["block"]) for r in rows]
        check(len(actual) == len(expected) and set(actual) == expected, f"M1 {phase} coverage")
        for case in cases:
            checks = [r["payload"]["checks"] for r in rows if r["name"] == case]
            check(
                checks[0] and all(c == checks[0] for c in checks), f"M1 {phase} checks for {case}"
            )
    totals = summarize_runs(engines, suites, cases, set(), micro_blocks=2)
    for suite, key in (("v8", "v8v7"), ("micro", "micro56"), ("jet", "js17")):
        for role, values in totals.items():
            recorded = raw["summary"][suite]["values"][role]
            check(math.isclose(values[key], recorded), f"M1 {suite} mismatch for {role}")
    return totals


def verify_calls(root, platform, panel, commit):
    receipt = Path(panel["receipt"])
    path = receipt.with_name(f"nsh-jscall-{receipt.name}")
    raw = read(root / path)
    calls = panel["calls"]
    check(raw["platform"] == platform, f"{platform}: wrong C→JS receipt")
    source = raw.get("source_commit") or raw["source_commits"]["main"]
    check(source[:8] == commit[:8], f"{platform}: wrong C→JS build")
    report = path.with_suffix(".md")
    check(
        calls["report"] == report.as_posix() and (root / report).is_file(),
        f"{platform}: wrong C→JS report",
    )
    # The macOS receipts store one list of runs. Other hosts group runs by engine.
    groups = raw.get("raw_runs")
    if groups is None:
        groups = {}
        for row in raw.get("runs") or raw["nsh_jscall"]:
            groups.setdefault(row["engine"], []).append(row)
    cases = ("leaf_floor", "closure_leaf", "reactive_thunk", "prop_getter_thunk", "mount_component")
    for role in ("turbo", "previous", "ng"):
        key = "android" if platform == "android-arm64" and role == "turbo" else role
        blocks = [
            statistics.geometric_mean(row["cases"][case] for case in cases) for row in groups[key]
        ]
        check(len(blocks) == calls["blocks"], f"{platform}: {role} C→JS block count")
        check(
            math.isclose(statistics.median(blocks), calls[role]),
            f"{platform}: {role} C→JS median mismatch",
        )


def verify_npm(root, rw, cohort_dir):
    report = cohort_dir / "realworld-npm100.md"
    check(rw["reportDoc"] == report.as_posix() and (root / report).is_file(), "Wrong npm100 report")
    raw = read(root / cohort_dir / "raw/realworld-npm100-raw.json")
    packages = {(p["name"], p["version"]): p for p in raw["packages"]}
    check(
        len(packages) == len(rw["packages"]) == rw["totalPackages"] == 100
        and rw["verifiedCount"] == rw["wasm"]["verifiedCount"] == raw["verified_count"] == 100,
        "Incomplete npm100 results",
    )
    runtimes = rw["wasm"]["runtimes"]
    hosts = {"": rw["overall"], "wasm_wt": runtimes["wasmtime_48"], "wasm_nv": runtimes["node_v24"]}
    for engine, value in raw["overall"]["body_ms_geomean"].items():
        host, _, role = engine.rpartition("_")
        check(hosts[host][role + "_ms"] == value, f"npm100: {engine} geomean mismatch")
    for row in rw["packages"]:
        package = packages.pop((row["name"], row["version"]))
        check(package["digest_match"], f"npm100: digest mismatch for {row['name']}")
        for engine in raw["engine_order"]:
            # Bellard did not complete p-queue. Keep that cell empty.
            result = package["medians"].get(engine)
            expected = result["body_ms"] if result else None
            check(
                row[engine + "_ms"] == expected, f"npm100: {row['name']} {engine} median mismatch"
            )


def verify_rendered_perf_site(
    app_js_path,
    site_data_path,
    *,
    realworld_data_path,
    release_tag,
    cohort_short,
    wasm_ctx,
    android_ctx,
    history_ctx,
):
    """Execute perf-site/app.js in Node and assert rendered DOM against raw receipts."""
    node = shutil.which("node")
    check(node is not None, "Node.js is required on PATH to verify rendered perf-site DOM")
    driver = r"""
const fs = require("fs");
const vm = require("vm");

const [appJsPath, siteDataPath, realworldDataPath] = process.argv.slice(1);
const appSrc = fs.readFileSync(appJsPath, "utf8");
const siteData = JSON.parse(fs.readFileSync(siteDataPath, "utf8"));
const realworldData = JSON.parse(fs.readFileSync(realworldDataPath, "utf8"));

const workloads = JSON.parse(fs.readFileSync(require("path").join(require("path").dirname(realworldDataPath), "release-workloads.json"), "utf8"));
const elements = new Map();
function makeEl(id) {
  const el = {
    id,
    innerHTML: "",
    textContent: "",
    clientWidth: 800,
    dataset: {},
    attrs: {},
    style: {},
    addEventListener() {},
    setAttribute(k, v) { this.attrs[k] = String(v); },
    getAttribute(k) { return this.attrs[k] ?? null; },
    querySelector() { return null; },
    querySelectorAll() { return []; },
    contains() { return false; },
    closest() { return null; },
    scrollIntoView() {},
    focus() {},
  };
  elements.set(id, el);
  return el;
}

const document = {
  documentElement: makeEl("__html__"),
  activeElement: null,
  getElementById(id) {
    return elements.get(id) || makeEl(id);
  },
  querySelectorAll() { return []; },
};

const ctx = vm.createContext({
  console,
  document,
  window: { matchMedia: () => ({ matches: false }) },
  localStorage: { getItem: () => null, setItem() {} },
  navigator: { clipboard: { writeText: async () => {} } },
  ResizeObserver: class { observe() {} },
  fetch: async (url) => ({
    ok: true,
    status: 200,
    json: async () => String(url).includes("release-workloads") ? workloads :
      (String(url).includes("realworld-npm100") ? realworldData : siteData),
  }),
  setTimeout,
  clearTimeout,
});

(async () => {
  vm.runInContext(appSrc, ctx, { filename: appJsPath });
  // Wait for async init() microtasks to settle.
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));

  const headerVersion = document.getElementById("header-version").textContent;
  const heroReleaseHref = document.getElementById("hero-release-link").href || "";
  const footerAuditHref = document.getElementById("footer-audit-link").href || "";
  const versionInspectorHtml = document.getElementById("version-inspector").innerHTML;
  const wasmSpotlightHtml = document.getElementById("wasm-spotlight").innerHTML;
  const rwKpisHtml = document.getElementById("rw-kpis").innerHTML;
  const rwCategoriesHtml = document.getElementById("rw-categories-panel").innerHTML;
  const rwDistHtml = document.getElementById("rw-dist-panel").innerHTML;
  const rwDrawerBodyHtml = document.getElementById("rw-drawer-body").innerHTML;
  const rwTableBodyHtml = document.getElementById("rw-table-body").innerHTML;
  const heroMetricTabsHtml = document.getElementById("hero-metric-tabs").innerHTML;
  const heroTitleText = document.getElementById("hero-title").textContent;
  const heroBadgeText = document.getElementById("hero-badge").textContent;
  const heroBarsHtml = document.getElementById("hero-bars").innerHTML;

  const packages = document.getElementById("suite-packages").innerHTML;
  for (const [id, target] of Object.entries(siteData.releaseSuite)) {
    ctx.suiteId = id;
    vm.runInContext("renderSuite(suiteId)", ctx);
    const html = document.getElementById("suite-results").innerHTML;
    if (/NaN|undefined|Infinity/.test(html) || html.includes("Peak RSS ·") !== (target.engines.turbo.peakMiB != null)) {
      throw new Error(id + ": invalid suite values");
    }
    if (target.wins && (!packages.includes(target.label) || !packages.includes(target.wins))) {
      throw new Error(id + ": missing package results");
    }
    for (const engine of Object.values(target.engines)) {
      for (const metric of ["score", "peakMiB", "micro", "jet", "npm"]) {
        const value = engine[metric];
        if (value == null) continue;
        const digits = ["score", "peakMiB"].includes(metric) ? 1 : 2;
        const display = digits === 1
          ? value.toLocaleString("en-US", {minimumFractionDigits: 1, maximumFractionDigits: 1})
          : value.toFixed(2);
        if (!html.includes(">" + display + "<")) throw new Error(id + ": missing " + display);
      }
    }
  }

  for (const id of ["linux", "wasm"]) {
    ctx.modeTarget = id;
    vm.runInContext("renderReleaseComparison(modeTarget)", ctx);
    const html = document.getElementById("release-results").innerHTML;
    const flag = id === "linux" ? "QJS_BASELINE_JIT=0" : "QJS_WASM_JIT=0";
    if (!html.includes(flag) || /NaN|undefined|Infinity/.test(html)) {
      throw new Error(id + ": invalid JIT mode or metric");
    }
    for (const row of Object.values(siteData.releaseComparison[id])) {
      for (const value of [row.score, row.peakMiB]) {
        const display = value.toLocaleString("en-US", {minimumFractionDigits: 1, maximumFractionDigits: 1});
        if (!html.includes(">" + display + "<")) throw new Error(id + ": missing " + display);
      }
    }
  }

  const memory = document.getElementById("current-memory").innerHTML;
  const wasi = document.getElementById("current-wasi").innerHTML;
  for (const [id, cases] of Object.entries(workloads.targets)) {
    ctx.suiteId = id;
    for (const metric of ["v8", "micro", "jet", "calls"]) {
      if (!Object.keys(cases[metric]).length) continue;
      ctx.suiteMetric = metric;
      vm.runInContext('renderTargetCases(suiteId, suiteMetric, "ng")', ctx);
      const html = document.getElementById("case-results").innerHTML;
      const count = (html.match(/<tr>/g) || []).length - 1;
      if (count !== Object.keys(cases[metric]).length || /NaN|undefined|Infinity/.test(html)) {
        throw new Error(id + ": invalid " + metric + " cases");
      }
    }
    if (cases.packages.length) {
      vm.runInContext('renderPackageCases(suiteId, "", "")', ctx);
      const html = document.getElementById("package-cases").innerHTML;
      if ((html.match(/<tr>/g) || []).length !== 101 || /NaN|undefined|Infinity/.test(html)) {
        throw new Error(id + ": incomplete package data");
      }
    }
    const engine = siteData.releaseSuite[id].engines.turbo;
    if (engine.peakMiB == null ? !wasi.includes(engine.micro.toFixed(2)) : !memory.includes(engine.peakMiB.toFixed(1))) {
      throw new Error(id + ": stale WASI or memory panel");
    }
  }
  const panels = {};
  for (const [id, data] of Object.entries(siteData.platforms)) {
    ctx.selectedId = id;
    vm.runInContext("selectedPlatform = selectedId; renderPlatformPanel();", ctx);
    const html = document.getElementById("platform-panel").innerHTML;
    if (/NaN|undefined|Infinity/.test(html) || !html.includes(data.calls.report) ||
        !html.includes(data.calls.turbo.toFixed(2))) {
      throw new Error(id + ": invalid platform panel or C→JS results");
    }
    panels[id] = html;
  }
  const wasmPanelHtml = panels["wasm32-wasi"];
  const androidPanelHtml = panels["android-arm64"];

  const heroDocker = vm.runInContext(
    'selectedHeroCmd = "docker"; LIVE_RELEASE = null; getHeroCmdState();',
    ctx
  );
  const heroDebug = vm.runInContext(
    'selectedHeroCmd = "debug"; LIVE_RELEASE = null; getHeroCmdState();',
    ctx
  );
  const heroSdkStaticOverride = vm.runInContext(
    'selectedHeroCmd = "sdk"; selectedSdkTarget = "linux-x86_64"; LIVE_RELEASE = null;'
      + ' const _prevVer = DATA.latestVersion; DATA.latestVersion = "v0.17.0-turbo.99";'
      + ' const _res = getHeroCmdState(); DATA.latestVersion = _prevVer; _res;',
    ctx
  );
  const heroSdkPartialLive = vm.runInContext(
    'selectedHeroCmd = "sdk"; selectedSdkTarget = "linux-x86_64";'
      + ' LIVE_RELEASE = { tag_name: "v0.17.0-turbo.99",'
      + ' html_url: "https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.99",'
      + ' assets: [{ name: "SHA256SUMS.txt", browser_download_url: "https://example.invalid/SHA256SUMS.txt" }] };'
      + ' const _partial = getHeroCmdState(); LIVE_RELEASE = null; _partial;',
    ctx
  );

  // A newer Pages deployment must never offer the previous release's SDK.
  ctx.window.location = { protocol: "https:" };
  let sdkLookup;
  ctx.fetch = async (url) => {
    sdkLookup = url;
    return { ok: true, json: async () => ({ tag_name: "v0.0.0-turbo.1", assets: [] }) };
  };
  await vm.runInContext("hydrateReleaseAssets()", ctx);
  if (!sdkLookup?.endsWith("/releases/tags/" + encodeURIComponent(siteData.latestVersion))) {
    throw new Error("Unexpected SDK lookup: " + sdkLookup);
  }
  const sdkCmd = vm.runInContext("getHeroCmdState().cmd", ctx);
  if (!sdkCmd.includes("/releases/download/" + siteData.latestVersion + "/")) {
    throw new Error("Stale release replaced the configured SDK: " + sdkCmd);
  }
  ctx.fetch = async () => ({ ok: false, status: 404 });
  await vm.runInContext("hydrateReleaseAssets()", ctx);
  const pending = vm.runInContext("getHeroCmdState()", ctx);
  if (pending.cmd.includes("/releases/download/") || !pending.actionLabel.includes("Unavailable")) {
    throw new Error("Missing release must not offer an SDK download");
  }

  process.stdout.write(JSON.stringify({
    headerVersion,
    heroReleaseHref,
    footerAuditHref,
    versionInspectorHtml,
    wasmSpotlightHtml,
    rwKpisHtml,
    rwCategoriesHtml,
    rwDistHtml,
    rwDrawerBodyHtml,
    rwTableBodyHtml,
    heroMetricTabsHtml,
    heroTitleText,
    heroBadgeText,
    heroBarsHtml,
    wasmPanelHtml,
    androidPanelHtml,
    heroDocker,
    heroDebug,
    heroSdkStaticOverride,
    heroSdkPartialLive,
  }));
})().catch((err) => {
  console.error(err);
  process.exit(1);
});
"""
    proc = subprocess.run(
        [node, "-e", driver, str(app_js_path), str(site_data_path), str(realworld_data_path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
    )
    check(
        proc.returncode == 0,
        f"perf-site Node render failed (rc={proc.returncode}): {proc.stderr.strip()}",
    )
    rendered = json.loads(proc.stdout)

    # 0. Release badge, SDK release link, and audit-summary link.
    for key in (
        "headerVersion",
        "versionInspectorHtml",
        "wasmSpotlightHtml",
        "rwKpisHtml",
        "rwCategoriesHtml",
        "rwDistHtml",
        "rwDrawerBodyHtml",
        "rwTableBodyHtml",
        "heroMetricTabsHtml",
        "heroTitleText",
        "heroBadgeText",
        "heroBarsHtml",
        "wasmPanelHtml",
        "androidPanelHtml",
    ):
        val = rendered[key]
        check(
            not re.search(r"\b(?:undefined|NaN|Infinity)\b|\[object Object\]", val),
            f"Rendered {key} contains invalid token: {val[:240]!r}",
        )
    check(
        "Higher is better" in rendered["heroBadgeText"] and "V8-v7" in rendered["heroTitleText"],
        f"Rendered archive V8-v7 hero header mismatch: title={rendered['heroTitleText']!r}, badge={rendered['heroBadgeText']!r}",
    )
    check(
        rendered["headerVersion"] == release_tag,
        f"Rendered headerVersion mismatch: got {rendered['headerVersion']!r}, expected {release_tag!r}",
    )
    check(
        f"/releases/tag/{release_tag}" in rendered["heroReleaseHref"],
        f"Rendered heroReleaseHref mismatch: {rendered['heroReleaseHref']!r}",
    )
    check(
        f"vm/docs/benchmarks/{cohort_short}/AUDIT-SUMMARY-{cohort_short}.md"
        in rendered["footerAuditHref"],
        f"Rendered footerAuditHref mismatch: {rendered['footerAuditHref']!r}",
    )

    # 0b. Hero run/debug commands (loopback-only + PowerShell/POSIX mount) & SDK fallback regressions.
    check(
        '-v "${PWD}:/work"' in rendered["heroDocker"]["cmd"],
        f"Hero Docker command must quote ${{PWD}}:/work: {rendered['heroDocker']['cmd']!r}",
    )
    check(
        '-p 127.0.0.1:9229:9229 -v "${PWD}:/work"' in rendered["heroDebug"]["cmd"],
        f"Hero Debug command must bind 127.0.0.1:9229:9229: {rendered['heroDebug']['cmd']!r}",
    )
    check(
        "v0.17.0-turbo.99" in rendered["heroSdkStaticOverride"]["actionHref"]
        and "v0.17.0-turbo.99" in rendered["heroSdkStaticOverride"]["cmd"],
        "Hero SDK offline fallback must use DATA.latestVersion instead of hardcoded version: "
        f"{rendered['heroSdkStaticOverride']!r}",
    )
    check(
        "/releases/download/" not in rendered["heroSdkPartialLive"]["actionHref"]
        and "/releases/tag/v0.17.0-turbo.99" in rendered["heroSdkPartialLive"]["actionHref"]
        and "Unavailable" in rendered["heroSdkPartialLive"]["actionLabel"],
        "Hero SDK partial-assets live response must not fabricate missing tarball URLs: "
        f"{rendered['heroSdkPartialLive']!r}",
    )

    # 1. Wasm footprint compressed size delta badge & exact per-workload page percentages.
    expected_badge = f"+{wasm_ctx['oz_delta_kib']:.1f} KiB (-Oz+gz) · +{wasm_ctx['page_range']} pages vs Portable"
    for region_name in ("wasmSpotlightHtml", "wasmPanelHtml"):
        html = rendered[region_name]
        marker = "Binary Size &amp; Linear Memory"
        check(marker in html, f"Rendered {region_name}: missing Wasm footprint card")
        card_html = html[html.index(marker) :]
        check(
            expected_badge in card_html,
            f"Rendered {region_name}: Wasm footprint badge mismatch; expected {expected_badge!r}",
        )
        for workload, expected_pct in wasm_ctx["page_pcts"].items():
            m_row = re.search(
                rf"<td class=\"mono\">{re.escape(workload)}</td>(.*?)</tr>",
                card_html,
                re.S,
            )
            check(m_row is not None, f"Rendered {region_name}: missing Wasm memory row {workload}")
            check(
                f">{expected_pct}</span>" in m_row.group(1),
                f"Rendered {region_name}: {workload} % vs NG mismatch; expected {expected_pct!r}",
            )

    # 2. Wasmtime & Android rendered subtitles.
    check(
        wasm_ctx["wt_subtitle_token"] in rendered["wasmPanelHtml"],
        f"Rendered wasmPanelHtml: missing Wasmtime subtitle {wasm_ctx['wt_subtitle_token']!r}",
    )
    check(
        android_ctx["source_commit"] in rendered["androidPanelHtml"]
        and "NDK r27c API 29" in rendered["androidPanelHtml"],
        f"Rendered androidPanelHtml: missing Android commit/toolchain ({android_ctx['source_commit']})",
    )

    # 3. Default-selected latest version history card (#version-inspector).
    inspector = rendered["versionInspectorHtml"]
    for label, token in (
        ("version", history_ctx["version"]),
        ("v8Score", history_ctx["v8_display"]),
        ("JIT off", history_ctx["off_display"]),
        ("summaryRange", history_ctx["summary_range"]),
    ):
        check(
            token in inspector,
            f"Rendered versionInspectorHtml: missing {label} token {token!r}",
        )

    # 4. Real-World npm 100 interactive section (#realworld).
    rw = read(realworld_data_path)
    ov = rw["overall"]
    up = rw["upstream"]
    node_disp = ov.get("vs_node_display", f"~{round(ov['vs_node'] * 100)}%")
    for label, token in (
        ("vsNg", f"{ov['vs_ng']:.2f}×"),
        ("vsBellard", f"{ov['vs_bellard']:.2f}×"),
        ("vsNode", node_disp),
        ("verified", f"{rw['verifiedCount']}/{rw['totalPackages']}"),
        ("upstreamAssertions", f"{up['totalAssertions']:,} PASS"),
    ):
        check(
            token in rendered["rwKpisHtml"],
            f"Rendered rwKpisHtml: missing {label} token {token!r}",
        )
    check(len(rw["categories"]) == 12, "realworld-npm100.json must have 12 categories")
    for cat in rw["categories"]:
        check(
            cat["name"].replace("&", "&amp;") in rendered["rwCategoriesHtml"],
            f"Rendered rwCategoriesHtml: missing category {cat['name']!r}",
        )
    check(
        '<svg class="rw-dist-svg"' in rendered["rwDistHtml"],
        "Rendered rwDistHtml: missing 100-library distribution SVG",
    )
    for hl in rw["highlights"]:
        check(
            hl["name"] in rendered["rwDistHtml"],
            f"Rendered rwDistHtml: missing highlight tile {hl['name']!r}",
        )
    for suite in up["suites"]:
        check(
            suite["name"] in rendered["rwDrawerBodyHtml"],
            f"Rendered rwDrawerBodyHtml: missing upstream suite {suite['name']!r}",
        )
    check(
        rendered["rwTableBodyHtml"].count("<tr>") == rw["totalPackages"],
        f"Rendered rwTableBodyHtml: expected {rw['totalPackages']} rows, "
        f"got {rendered['rwTableBodyHtml'].count('<tr>')}",
    )


def verify_release_modes(root, site, tag):
    """Keep same-binary release measurements separate from archived platform suites."""
    modes = site["releaseComparison"]
    check(modes["version"] == tag, "Wrong release for execution modes")
    check(modes["ngVersion"] == site["upstream"]["version"], "Mismatched NG control")
    report = root / modes["report"]
    folder = report.parent
    report_md = report.read_text(encoding="utf-8")
    documents = [
        root / "README.md",
        root / "docs/docs/quickjs-turbo.md",
        root / "vm/docs/architecture/common/PRODUCT-BASELINE.md",
        root / "vm/docs/releases" / f"{tag}.md",
    ]
    suite = build_suite(folder, tag)
    check(
        site.get("releaseSuite") == suite,
        "Run vm/ci/generate_release_suite.py to refresh the suite",
    )
    check(len(suite) == 10, "Expected ten release configurations")
    texts = {path: path.read_text(encoding="utf-8") for path in [*documents, report]}
    for target, panel in suite.items():
        engines = panel["engines"]
        default, off, stock = [engines[k]["score"] for k in ("turbo", "nojit", "ng")]
        precision = 3 if abs(default / off - 1) < 0.01 else 2
        row = (
            f"| {panel['label']} | {default:,.1f} | {off:,.1f} | {stock:,.1f} | "
            f"{default / off:.{precision}f}× | {default / stock:.2f}× |"
        )
        for path, text in texts.items():
            check(row in text, f"{path.name}: stale {target} release table")
        check((folder / panel["report"]).is_file(), f"{target}: missing report")
    order = ["default", "off", "ng"]
    raw = {}
    for target in ("linux", "wasm"):
        receipt = read(folder / f"{target}.json")
        raw[target] = receipt
        check(receipt["commit"] == modes["commit"], f"{target}: wrong release revision")
        check(
            [row["mode"] for row in receipt["v8"]] == (order + order[::-1]) * 2,
            f"{target}: expected four alternating V8-v7 blocks",
        )
        for mode in order:
            samples = [row for row in receipt["v8"] if row["mode"] == mode]
            values = [row["score"] for row in samples]
            score = statistics.median(values)
            peak = statistics.median(row["rssKiB"] for row in samples) / 1024
            check(
                modes[target][mode] == {"score": score, "peakMiB": peak},
                f"{target}/{mode}: score or RSS differs from raw samples",
            )
            check(
                f"| {score:,.1f} | {min(values):,.0f}–{max(values):,.0f} | {peak:.1f} |"
                in report_md,
                f"{target}/{mode}: stale measurements in report",
            )
            check(
                [block[order.index(mode)] for block in modes["blocks"][target]] == values,
                f"{target}/{mode}: V8-v7 block scores differ",
            )
    check(raw["linux"]["workload"] == raw["wasm"]["workload"], "V8-v7 inputs differ")
    repeat = read(folder / "calls-repeat.json")
    check(repeat["sha256"] == raw["linux"]["sha256"], "Call benchmark binaries changed")
    check(
        [block["mode"] for block in repeat["calls"]] == (order + order[::-1]) * 16,
        "Expected 32 alternating C to JS blocks",
    )
    medians = []
    for mode in order:
        calls = [row["ns"] for row in repeat["calls"] if row["mode"] == mode]
        check(all(len(x) == 6 for x in calls), "Incomplete C to JS block")
        for key, index in (
            ("leaf", 0),
            ("captured", 1),
            ("reactive", 3),
            ("getter", 4),
            ("mount", 5),
        ):
            check(
                modes["calls"][key][order.index(mode)]
                == round(statistics.median(x[index] for x in calls), 2),
                f"{mode}: stale {key} call time",
            )
        # Index 2 measures a JS loop and never crosses the C boundary per iteration.
        medians.append(statistics.median(statistics.geometric_mean(x[:2] + x[3:]) for x in calls))
    check(modes["calls"]["aggregate"] == [round(n, 2) for n in medians], "Stale call aggregate")
    summary = "| Five C → JS cases | " + " | ".join(f"{n:.2f}" for n in medians) + " |"
    check(summary in report_md, "Wrong C to JS aggregate")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    root = Path(__file__).resolve().parents[2]
    parser.add_argument("--site-data", type=Path, default=root / "perf-site/data/benchmarks.json")
    parser.add_argument("--app-js", type=Path, default=root / "perf-site/app.js")
    args = parser.parse_args()
    site = read(args.site_data)
    linux = site["platforms"]["linux-x86_64"]
    receipt = read(root / linux["receipt"])
    tag = "v" + (root / "vm/VERSION").read_text(encoding="utf-8").strip()
    cohort_tag = site.get("benchmarkCohort", tag)
    verify_release_modes(root, site, tag)
    check(tag == site["latestVersion"], "Product and site release tags differ")
    check(cohort_tag == receipt["tag"], "Benchmark cohort and receipt tags differ")
    check(linux["baselineLabel"].split()[0] == receipt["tag"], "Linux cohort and receipt differ")
    results = summarize(receipt)
    history = [row for row in site["versionHistory"] if "offScore" not in row]
    folder = (root / site["releaseComparison"]["report"]).parent
    suite = site["releaseSuite"]
    recent = jit_history(folder, suite, tag)
    check(site["versionHistory"] == history + recent, "History: latest summary mismatch")
    check(
        read(root / "perf-site/data/release-workloads.json") == build_workloads(folder, suite),
        "Release workload data is stale. Run generate_release_suite.py",
    )
    check(
        history[-1]["version"] == receipt["tag"],
        "Interpreter history must end with the archived Linux release",
    )
    history_by_version = {entry["version"]: entry for entry in history}
    for role in ("previous", "turbo"):
        expected = results[role]
        role_ver = receipt["engines"][role]["version"]
        check(role_ver in history_by_version, f"History missing {role} version {role_ver}")
        entry = history_by_version[role_ver]
        check(entry["date"] == receipt["date_started"], "History measurement date differs")
        m_ver = re.match(r"^v(\d+\.\d+)\.\d+-turbo\.(\d+)$", role_ver)
        if m_ver:
            expected_short = f"{m_ver.group(1)}-t.{m_ver.group(2)}"
            check(
                entry.get("shortLabel") == expected_short,
                f"History: {role} shortLabel mismatch: got {entry.get('shortLabel')!r}, "
                f"expected {expected_short!r}",
            )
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
        expected_hl0 = (
            f"V8-v7 {expected['v8v7'] / results['bellard']['v8v7']:.2f}× "
            f"Bellard QuickJS 2026-06-04 "
            f"({100 * expected['v8v7'] / results['node']['v8v7']:.1f}% of Node --jitless)"
        )
        expected_hl1 = (
            f"micro56 {expected['micro56']:.2f} ns/op · JetStream-17 {expected['js17']:.2f} ms"
        )
        check(
            len(entry.get("highlights", [])) >= 2
            and entry["highlights"][0] == expected_hl0
            and entry["highlights"][1] == expected_hl1,
            f"History: {role} highlights mismatch: got {entry.get('highlights')!r}, "
            f"expected [{expected_hl0!r}, {expected_hl1!r}]",
        )
    readme = (root / "README.md").read_text(encoding="utf-8").replace("`", "")
    report_path = site["heroComparison"]["sourceDoc"]
    short_version = cohort_tag.split("-")[-1]
    check(Path(report_path).name == f"BENCHMARK-{short_version}.md", "Wrong release report")
    links = re.findall(r"\[([^\]\n]+)\]\(([^)\n]+)\)", readme)
    version_label = re.compile(rf"\b{re.escape(short_version)}\b")
    check(
        any(target == report_path and version_label.search(label) for label, target in links),
        f"README: missing report link labelled {short_version}",
    )
    report = (root / report_path).read_text(encoding="utf-8").replace("`", "")
    baseline_path = root / "vm/docs/architecture/common/PRODUCT-BASELINE.md"
    baseline = baseline_path.read_text(encoding="utf-8")
    building_path = root / "vm/docs/architecture/common/BUILDING.md"
    building = building_path.read_text(encoding="utf-8")
    expected_building_audit = f"../../benchmarks/{short_version}/AUDIT-SUMMARY-{short_version}.md"
    check(
        expected_building_audit in building,
        f"BUILDING.md: missing audit summary link {expected_building_audit}",
    )
    for peer in results:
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
    platforms = site["platforms"]
    check(
        set(platforms)
        == {
            "linux-x86_64",
            "linux-aarch64",
            "android-arm64",
            "win64-msvc",
            "win64-mingw",
            "macos-x86_64",
            "macos-arm64",
            "wasm32-wasi",
        },
        "Missing measured platform",
    )
    same_host_js17_drops = {}
    wasm_render_ctx = None
    android_render_ctx = None
    for platform, panel in platforms.items():
        raw = read(root / panel["receipt"])
        if platform in ("wasm32-wasi", "android-arm64"):
            check(
                raw["source_commit"] == receipt["source_commits"]["main"],
                f"{platform}: different engine source",
            )
            verify_calls(root, platform, panel, raw["source_commit"])
        if platform == "wasm32-wasi":
            check(
                raw.get("platform") == platform
                and raw.get("tag") == cohort_tag
                and raw.get("cohort") == cohort_tag
                and bool(raw.get("source_commit"))
                and raw["source_commit"] in panel["baselineLabel"],
                f"{platform}: wrong release cohort attribution",
            )
            report_link = os.path.relpath(panel["sourceDoc"], Path(report_path).parent).replace(
                "\\", "/"
            )
            check(f"]({report_link})" in report, f"{platform}: missing platform report link")
            nv = raw["runtimes"]["node_v24"]
            wt = raw["runtimes"]["wasmtime_48"]
            bs = raw["binary_size"]
            lin = raw["memory"]["wasm_linear_peak_mib"]
            stats = {s["label"]: s for s in panel["headlineStats"]}
            check(
                stats["V8-v7 Score (Node v24 / WT48)"]["value"]
                == f"{nv['v8']['scores']['turbo']:,.1f} / {wt['v8']['scores']['turbo']:,.1f}",
                f"{platform}: V8-v7 headlineStat mismatch",
            )
            check(
                stats["JetStream-11 (Node v24 / WT48)"]["value"]
                == f"{nv['jetstream11']['geomean_ms']['turbo']:.2f} / {wt['jetstream11']['geomean_ms']['turbo']:.2f} ms",
                f"{platform}: JetStream-11 headlineStat mismatch",
            )
            check(
                stats["WASM Size (stripped / -Oz+gz)"]["value"]
                == f"{bs['turbo']['stripped_kib']:,.1f} / {bs['turbo']['opt_oz_gzip9_kib']:.1f} KiB",
                f"{platform}: WASM size headlineStat mismatch",
            )
            oz_delta_kib = (
                bs["turbo"]["opt_oz_gzip9_bytes"] - bs["portable"]["opt_oz_gzip9_bytes"]
            ) / 1024.0
            oz_delta_pct = (
                bs["turbo"]["opt_oz_gzip9_bytes"] / bs["portable"]["opt_oz_gzip9_bytes"] - 1.0
            ) * 100.0
            check(
                f"+{oz_delta_kib:.1f} KiB (+{oz_delta_pct:.1f}%)"
                in stats["WASM Size (stripped / -Oz+gz)"]["sub"],
                f"{platform}: WASM size headlineStat sub mismatch",
            )
            check(
                stats["Linear Peak (Startup / V8 / JSON)"]["value"]
                == f"{lin['startup']['turbo']:.2f} / {lin['V8-v7']['turbo']:.1f} / {lin['json-parse-inspector']['turbo']:.1f} MiB",
                f"{platform}: linear peak headlineStat mismatch",
            )
            pages_ref = raw["memory"]["wasm_linear_peak_pages"]
            deltas = [r["turbo"] - r["portable"] for r in pages_ref.values()]
            low, high = min(deltas), max(deltas)
            page_range = str(low) if low == high else f"{low}–{high}"
            lin_sub = stats["Linear Peak (Startup / V8 / JSON)"]["sub"]
            check(
                "zero heap" not in lin_sub.lower() and f"+{page_range} Wasm pages" in lin_sub,
                f"{platform}: linear peak headlineStat sub mismatch: {lin_sub}",
            )
            for row in panel["v8SubtestBars"]:
                name = row["name"]
                check(row["turbo"] == nv["v8"]["cases"]["turbo"][name], f"{platform}: v8/{name}")
                check(
                    row["portable"] == nv["v8"]["cases"]["portable"][name],
                    f"{platform}: v8/portable/{name}",
                )
                check(
                    row["bellard"] == nv["v8"]["cases"]["bellard"][name],
                    f"{platform}: v8/bellard/{name}",
                )
                check(row["stock"] == nv["v8"]["cases"]["ng"][name], f"{platform}: v8/stock/{name}")
            check(len(panel["jetstream17"]["cases"]) == 11, f"{platform}: requires 11 JS cases")
            for row in panel["jetstream17"]["cases"]:
                name = row["name"]
                check(
                    row["turbo"] == nv["jetstream11"]["cases"]["turbo"][name],
                    f"{platform}: jet/{name}",
                )
                check(
                    row["portable"] == nv["jetstream11"]["cases"]["portable"][name],
                    f"{platform}: jet/portable/{name}",
                )
                check(
                    row["bellard"] == nv["jetstream11"]["cases"]["bellard"][name],
                    f"{platform}: jet/bellard/{name}",
                )
                check(
                    row["stock"] == nv["jetstream11"]["cases"]["ng"][name],
                    f"{platform}: jet/stock/{name}",
                )
            check(
                panel["jetstream17"]["summary"]["turboBodyMs"]
                == nv["jetstream11"]["geomean_ms"]["turbo"],
                f"{platform}: turboBodyMs",
            )
            check(
                panel["jetstream17"]["summary"]["stockBodyMs"]
                == nv["jetstream11"]["geomean_ms"]["ng"],
                f"{platform}: stockBodyMs",
            )
            wt_js_turbo = wt["jetstream11"]["geomean_ms"]["turbo"]
            wt_js_ng = wt["jetstream11"]["geomean_ms"]["ng"]
            wt_sub = panel["jetstream17"]["subtitle"]
            check(
                f"{wt_js_turbo:.2f} ms" in wt_sub and f"{wt_js_ng / wt_js_turbo:.2f}× NG" in wt_sub,
                f"{platform}: Wasmtime JetStream subtitle mismatch: {wt_sub}",
            )
            fp = panel["wasmFootprint"]
            for row in fp["binarySize"]:
                ref = bs[row["id"]]
                for key in (
                    "raw_kib",
                    "stripped_kib",
                    "gzip9_kib",
                    "opt_oz_kib",
                    "opt_oz_gzip9_kib",
                    "opt_oz_gzip9_bytes",
                ):
                    check(row[key] == ref[key], f"{platform}: size/{row['id']}/{key}")
            page_pcts = {}
            for row in fp["memoryWorkloads"]:
                w = row["name"]
                check(row["linear"] == lin[w], f"{platform}: linear/{w}")
                check(row["pages"] == pages_ref[w], f"{platform}: pages/{w}")
                delta_pages = row["pages"]["turbo"] - row["pages"]["portable"]
                check(
                    0 <= delta_pages <= 4,
                    f"{platform}: linear/{w} page delta {delta_pages} not in [0, 4]",
                )
                pct = (pages_ref[w]["turbo"] / pages_ref[w]["ng"] - 1.0) * 100.0
                page_pcts[w] = f"+{pct:.1f}%" if pct > 0 else f"{pct:.1f}%"
            check(
                raw["source_commit"][:8] in panel.get("note", ""),
                f"{platform}: note missing source_commit {raw['source_commit'][:8]}",
            )
            wasm_render_ctx = {
                "oz_delta_kib": (
                    bs["turbo"]["opt_oz_gzip9_bytes"] - bs["portable"]["opt_oz_gzip9_bytes"]
                )
                / 1024.0,
                "page_range": page_range,
                "page_pcts": page_pcts,
                "wt_subtitle_token": f"{wt_js_turbo:.2f} ms ({wt_js_ng / wt_js_turbo:.2f}× NG)",
            }
            ts_rows = {r["name"]: r for r in panel["targetedSpeedups"]}
            nv_v8 = nv["v8"]["scores"]
            wt_v8 = wt["v8"]["scores"]
            wt_js = wt["jetstream11"]["geomean_ms"]
            check(
                ts_rows["Node v24 · V8-v7 vs NG"]["after"] == f"{nv_v8['turbo']:,.1f}"
                and ts_rows["Node v24 · V8-v7 vs NG"]["before"] == f"{nv_v8['ng']:,.1f}"
                and ts_rows["WT48 · V8-v7 vs NG"]["after"] == f"{wt_v8['turbo']:,.1f}"
                and ts_rows["WT48 · JS-11 vs Portable"]["after"] == f"{wt_js['turbo']:.1f} ms",
                f"{platform}: targetedSpeedups drift from raw receipt",
            )
            app_js = args.app_js.read_text(encoding="utf-8")
            check(
                "+14.1 KiB" not in app_js, f"{platform}: hardcoded size badge in perf-site/app.js"
            )
            continue
        if platform == "android-arm64":
            check(
                raw.get("platform") == platform
                and raw.get("tag") == cohort_tag
                and raw.get("cohort") == cohort_tag
                and bool(raw.get("source_commit"))
                and raw["source_commit"] in panel["baselineLabel"],
                f"{platform}: wrong release cohort attribution",
            )
            check(
                raw.get("excludes_node_jitless") is True and "node" not in raw["engines"],
                f"{platform}: Android benchmark cohort must exclude Node --jitless",
            )
            report_link = os.path.relpath(panel["sourceDoc"], Path(report_path).parent).replace(
                "\\", "/"
            )
            check(f"]({report_link})" in report, f"{platform}: missing platform report link")
            v8_s = raw["suites"]["v8"]
            micro_s = raw["suites"]["micro"]
            jet_s = raw["suites"]["jetstream17"]
            followup = raw["hybrid_gc_rss_followup"]
            stats = {s["label"]: s for s in panel["headlineStats"]}
            check(
                stats["V8-v7 Score"]["value"] == f"{v8_s['android']['median_score']:,.1f}",
                f"{platform}: V8-v7 headlineStat mismatch",
            )
            check(
                stats["micro56 Geomean"]["value"]
                == f"{micro_s['android']['micro56_geomean_ns']:.2f} ns",
                f"{platform}: micro56 headlineStat mismatch",
            )
            check(
                stats["JetStream-17"]["value"]
                == f"{jet_s['android']['all_cases_geomean_ms']:.2f} ms",
                f"{platform}: JetStream-17 headlineStat mismatch",
            )
            rss_stat = stats["V8 Peak / JS-17 Median RSS"]
            check(
                rss_stat["value"]
                == f"{v8_s['android']['median_rss_mib']:.1f} / {jet_s['android']['median_rss_mib']:.1f} MiB",
                f"{platform}: RSS headlineStat value mismatch",
            )
            check(
                f"{jet_s['android']['max_rss_mib']:.1f} MiB" in rss_stat["sub"]
                and f"{followup['after_peak_rss_mib']:.1f} MiB" in rss_stat["sub"]
                and followup["source_commit"] in rss_stat["sub"],
                f"{platform}: RSS headlineStat batch/followup sub mismatch",
            )
            for row in panel["v8SubtestBars"]:
                name = row["name"]
                check(row["turbo"] == v8_s["android"]["cases"][name], f"{platform}: v8/{name}")
                check(
                    row["portable"] == v8_s["android-portable"]["cases"][name],
                    f"{platform}: v8/portable/{name}",
                )
                check(
                    row["linuxArm64"] == v8_s["linux-aarch64"]["cases"][name],
                    f"{platform}: v8/linuxArm64/{name}",
                )
                check(row["stock"] == v8_s["ng"]["cases"][name], f"{platform}: v8/stock/{name}")
            check(len(panel["jetstream17"]["cases"]) == 17, f"{platform}: requires 17 JS cases")
            for row in panel["jetstream17"]["cases"]:
                name = row["name"]
                check(row["turbo"] == jet_s["android"]["cases"][name], f"{platform}: jet/{name}")
                check(
                    row["portable"] == jet_s["android-portable"]["cases"][name],
                    f"{platform}: jet/portable/{name}",
                )
                check(row["stock"] == jet_s["ng"]["cases"][name], f"{platform}: jet/stock/{name}")
            check(
                panel["jetstream17"]["summary"]["turboBodyMs"]
                == jet_s["android"]["all_cases_geomean_ms"],
                f"{platform}: turboBodyMs",
            )
            check(
                panel["jetstream17"]["summary"]["stockBodyMs"]
                == jet_s["ng"]["all_cases_geomean_ms"],
                f"{platform}: stockBodyMs",
            )
            check(
                raw["source_commit"] in panel["jetstream17"]["subtitle"],
                f"{platform}: jetstream17 subtitle missing source_commit {raw['source_commit']}",
            )
            ts_rows = {r["name"]: r for r in panel["targetedSpeedups"]}
            v8_row = next(v for k, v in ts_rows.items() if k.startswith("V8-v7 vs Stock NG"))
            micro_row = next(v for k, v in ts_rows.items() if k.startswith("micro56 vs Stock NG"))
            jet_row = next(
                v for k, v in ts_rows.items() if k.startswith("JetStream-17 vs Stock NG")
            )
            check(
                v8_row["after"] == f"{v8_s['android']['median_score']:,.1f} pts"
                and v8_row["before"] == f"{v8_s['ng']['median_score']:,.1f} pts"
                and micro_row["after"] == f"{micro_s['android']['micro56_geomean_ns']:.2f} ns/op"
                and jet_row["after"] == f"{jet_s['android']['all_cases_geomean_ms']:.2f} ms",
                f"{platform}: targetedSpeedups drift from raw receipt",
            )
            check(
                raw["source_commit"][:8] in panel.get("note", ""),
                f"{platform}: note missing source_commit {raw['source_commit'][:8]}",
            )
            if "previous" in jet_s:
                same_host_js17_drops[platform] = 100 * (
                    1
                    - jet_s["android"]["all_cases_geomean_ms"]
                    / jet_s["previous"]["all_cases_geomean_ms"]
                )
            android_render_ctx = {"source_commit": raw["source_commit"]}
            continue
        check(raw["platform"] == platform, f"{platform}: wrong platform")
        check(panel["baselineLabel"] == cohort_tag, f"{platform}: wrong cohort label")
        m1 = platform == "macos-arm64" and "samples" in raw
        if m1 or (platform == "macos-x86_64" and raw["tag"].startswith("PR56-")):
            commit = (raw["metadata"]["engines"] if m1 else raw["engines"])["turbo"]["commit"]
            check(cohort_tag == "v0.18.0-turbo.4", f"{platform}: wrong PR #56 cohort")
            check(commit == "803b431c2cbcdfe07cf125e3e3b65827fa5fba29", f"{platform}: wrong build")
            if not m1:
                check(raw["tag"] == "PR56-" + commit[:8], f"{platform}: incorrect receipt tag")
                check(raw["source_commits"]["main"] == commit, f"{platform}: wrong source")
        else:
            check(raw["tag"] == cohort_tag, f"{platform}: wrong release cohort")
            commit = raw["source_commits"]["main"]
            check(
                commit == receipt["source_commits"]["main"], f"{platform}: different engine source"
            )
        verify_calls(root, platform, panel, commit)
        check(commit[:8] in panel["note"], f"{platform}: note missing source commit {commit[:8]}")
        if m1:
            totals = summarize_m1(raw)
        else:
            failed = {(e["engine"], e["name"]) for e in raw.get("compatibility_exceptions", [])}
            expected = {(n, case) for n in raw["engines"] for case in raw["jet_cases"]} - failed
            observed = [(r["engine"], r["name"]) for r in raw["jet_compatibility"]]
            check(
                len(observed) == len(expected) and set(observed) == expected,
                f"{platform}: compatibility ledger",
            )
            for phase, key in (("compatibility", "jet_compatibility"), ("bench", "jet")):
                for run in raw[key]:
                    check(
                        run["payload"]["checks"] == raw["jet_checks"][phase][run["name"]],
                        f"{platform}: {phase} fingerprint for {run['name']}",
                    )
            totals = summarize(raw)
        report_link = os.path.relpath(panel["sourceDoc"], Path(report_path).parent).replace(
            "\\", "/"
        )
        check(f"]({report_link})" in report, f"{platform}: missing platform report link")
        details = (root / panel["sourceDoc"]).read_text(encoding="utf-8")
        if m1:
            for suite, metric, blocks, decimals in (
                ("V8-v7", "v8v7", 4, 1),
                ("micro56", "micro56", 2, 3),
                ("JetStream-17", "js17", 2, 3),
            ):
                row = " | ".join(
                    f"{totals[k][metric]:,.{decimals}f}" for k in ("turbo", "previous", "ng")
                )
                check(
                    any(
                        line.startswith(f"| {suite} ") and f"| {blocks} | {row} |" in line
                        for line in details.splitlines()
                    ),
                    f"M1 {suite} report row",
                )
        else:
            for peer, val in totals.items():
                jet = "—" if val["js17"] is None else f"{val['js17']:.2f}"
                check(
                    f"| {raw['engines'][peer]['label']} | {val['v8v7']:,.1f} | {val['micro56']:.2f} "
                    f"| {jet} | {val['rss']:.1f} |" in details,
                    f"{platform}: {peer} report row",
                )
        for suite, rows, node_field in (
            ("v8_cases", panel["v8SubtestBars"], "node"),
            ("jet_cases", panel["jetstream17"]["cases"], "v8"),
        ):
            if m1:
                check(
                    all(
                        "node" not in row and "v8" not in row and "bellard" not in row
                        for row in rows
                    ),
                    "M1 chart has unmeasured peers",
                )
            for peer in ("turbo", "ng") if m1 else PEERS:
                cases = totals[peer][suite]
                check(
                    len(rows) == len(cases) and {r["name"] for r in rows} == set(cases),
                    f"{platform}: {suite} workloads",
                )
                field = {"ng": "stock", "node": node_field}.get(peer, peer)
                for r in rows:
                    check(r[field] == cases[r["name"]], f"{platform}: {suite}/{peer}/{r['name']}")
        for peer, field in (
            ("turbo", "turboBodyMs"),
            ("ng", "stockBodyMs"),
            ("node", "v8BodyMs"),
            ("bellard", "bellardBodyMs"),
        ):
            if m1 and peer in ("bellard", "node"):
                check(panel["jetstream17"]["summary"].get(field) is None, f"M1: unexpected {peer}")
                continue
            got = panel["jetstream17"]["summary"][field]
            exp = totals[peer]["js17"]
            check(
                got == exp or (got is not None and exp is not None and abs(got - exp) < 1e-9),
                f"{platform}: {field}",
            )
        if "previous" in totals and totals["previous"]["js17"] and totals["turbo"]["js17"]:
            same_host_js17_drops[platform] = 100 * (
                1 - totals["turbo"]["js17"] / totals["previous"]["js17"]
            )
    check(
        len(same_host_js17_drops) >= 5,
        f"Expected >=5 same-host JetStream-17 cohorts, got {same_host_js17_drops}",
    )
    min_drop = min(same_host_js17_drops.values())
    max_drop = max(same_host_js17_drops.values())
    if min_drop >= 0:
        expected_summary_range = (
            f"JetStream-17 body time fell by {min_drop:.2f}% to {max_drop:.2f}% "
            f"across all {len(same_host_js17_drops)} native targets"
        )
    else:
        expected_summary_range = (
            f"{-max_drop:+.2f}% to {-min_drop:+.2f}% JetStream-17 across all "
            f"{len(same_host_js17_drops)} same-host cohorts"
        )
    check(
        expected_summary_range in history[-1]["summary"],
        f"History: latest summary mismatch; expected {expected_summary_range!r} in {history[-1]['summary']!r}",
    )
    cm = site["compilerMemory"]
    cm_receipt_path = cm["receipt"]
    cm_dir_match = re.search(
        r"vm/docs/benchmarks/(turbo\.\d+)/compiler-memory-bundles\.json$", cm_receipt_path
    )
    check(
        cm_dir_match is not None,
        f"Compiler-memory receipt path unexpected: {cm_receipt_path}",
    )
    cm_raw = read(root / cm_receipt_path)
    cm_ng_ver = cm_raw["engines"]["ng"]["version"]
    cm_expected_tag = f"v{cm_ng_ver}-{cm_dir_match.group(1)}"
    check(
        cm_raw["engines"]["turbo"]["version"] == cm_expected_tag
        and cm_raw["engines"]["bellard"]["version"] == "2026-06-04"
        and bool(re.fullmatch(r"\d+\.\d+\.\d+", cm_ng_ver)),
        "Compiler-memory cohort must match receipt directory tag, Bellard 2026-06-04, and upstream NG",
    )
    expected_bundles = ("acorn.bundle.js", "prettier.bundle.js", "typescript-compiler.js")
    check(
        tuple(b["name"] for b in cm["bundles"]) == expected_bundles
        and set(cm_raw["bundles"]) == set(expected_bundles),
        "Compiler-memory bundle set mismatch",
    )
    for b in cm["bundles"]:
        name = b["name"]
        raw_b = cm_raw["bundles"][name]
        for role in ("turbo", "bellard", "ng"):
            runs = [r for r in cm_raw["runs"] if r["bundle"] == name and r["engine"] == role]
            check(
                [r["block"] for r in runs] == list(range(1, cm_raw["blocks"] + 1)),
                f"Compiler-memory: {name}/{role} blocks",
            )
        t_eng = raw_b["engines"]["turbo"]
        n_eng = raw_b["engines"]["ng"]
        bell_eng = raw_b["engines"]["bellard"]
        check(
            b["turboBytes"] == t_eng["memory_allocated"]
            and b["ngBytes"] == n_eng["memory_allocated"]
            and b["bellardBytes"] == bell_eng["memory_allocated"]
            and b["turboRssAnonKiB"] == t_eng["rss_anon_kib"]
            and b["ngRssAnonKiB"] == n_eng["rss_anon_kib"]
            and b["bellardRssAnonKiB"] == bell_eng["rss_anon_kib"]
            and abs(b["turboCompileMs"] - t_eng["compile_ms"]) < 0.001
            and abs(b["ngCompileMs"] - n_eng["compile_ms"]) < 0.001
            and abs(b["bellardCompileMs"] - bell_eng["compile_ms"]) < 0.001
            and b["deltaVsNgPct"] == raw_b["delta_vs_ng"]["memory_allocated_pct"]
            and b["deltaVsBellardPct"] == raw_b["delta_vs_bellard"]["memory_allocated_pct"],
            f"Compiler-memory site values mismatch for {name}",
        )
        t_bytes_str = f"{t_eng['memory_allocated']:,} B"
        n_bytes_str = f"{n_eng['memory_allocated']:,} B"
        bell_bytes_str = f"{bell_eng['memory_allocated']:,} B"
        t_mib_str = f"{t_eng['memory_allocated'] / (1024 * 1024):.2f} MiB"
        n_mib_str = f"{n_eng['memory_allocated'] / (1024 * 1024):.2f} MiB"
        bell_mib_str = f"{bell_eng['memory_allocated'] / (1024 * 1024):.2f} MiB"
        check(
            name in readme
            and (t_mib_str in readme or t_bytes_str in readme)
            and (n_mib_str in readme or n_bytes_str in readme)
            and (bell_mib_str in readme or bell_bytes_str in readme),
            f"README: missing compiler-memory row for {name}",
        )
        for doc_name, doc_text in (
            ("Release report", report),
            ("Product baseline", baseline),
        ):
            check(
                name in doc_text
                and t_bytes_str in doc_text
                and n_bytes_str in doc_text
                and bell_bytes_str in doc_text,
                f"{doc_name}: missing compiler-memory row for {name}",
            )
    realworld_data_path = root / "perf-site/data/realworld-npm100.json"
    rw_raw = read(realworld_data_path)
    check(rw_raw["cohort"] == cohort_tag, "Wrong npm100 benchmark cohort")
    verify_npm(root, rw_raw, Path(linux["receipt"]).parent)
    verify_rendered_perf_site(
        args.app_js,
        args.site_data,
        realworld_data_path=realworld_data_path,
        release_tag=tag,
        cohort_short=short_version,
        wasm_ctx=wasm_render_ctx,
        android_ctx=android_render_ctx,
        history_ctx={
            "version": recent[-1]["version"],
            "v8_display": f"{recent[-1]['v8Score']:,.1f}",
            "off_display": f"{recent[-1]['offScore']:,.1f}",
            "summary_range": recent[-1]["summary"],
        },
    )
    print(
        "Verified release modes, eight archived cohorts, npm 100, peer tables, compiler memory, "
        "history, per-workload charts and rendered perf-site DOM."
    )


if __name__ == "__main__":
    main()
