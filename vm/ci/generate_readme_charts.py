"""Generate dark/light GitHub README benchmark SVG charts from perf-site receipts.

Reads ``perf-site/data/benchmarks.json`` and the active ``wasm32-wasi`` receipt
directly so README visuals stay 100% synchronized with verified release receipts.
"""

from __future__ import annotations

import argparse
from html import escape
import json
from pathlib import Path
import re
import sys

REPO_ROOT = Path(__file__).resolve().parents[2]
BENCH_JSON = REPO_ROOT / "perf-site/data/benchmarks.json"
REALWORLD_JSON = REPO_ROOT / "perf-site/data/realworld-npm100.json"
OUT_DIR = REPO_ROOT / "vm/docs/architecture/common/assets"

THEMES = {
    "dark": {
        "bg": "#0d1117",
        "card": "#161b22",
        "border": "#30363d",
        "text": "#e6edf3",
        "muted": "#8b949e",
        "track": "#21262d",
        "turbo": "#f59e0b",
        "turbo_text": "#fbbf24",
        "node": "#58a6ff",
        "portable": "#38bdf8",
        "wasm_text": "#38bdf8",
        "bellard": "#8b949e",
        "ng": "#6e7681",
        "pill_bg": "#1f2937",
        "pill_border": "#374151",
        "pill_fg": "#34d399",
    },
    "light": {
        "bg": "#ffffff",
        "card": "#f6f8fa",
        "border": "#d0d7de",
        "text": "#1f2328",
        "muted": "#59636e",
        "track": "#eaeef2",
        "turbo": "#d97706",
        "turbo_text": "#b45309",
        "node": "#0969da",
        "portable": "#0284c7",
        "wasm_text": "#0284c7",
        "bellard": "#6e7781",
        "ng": "#8c959f",
        "pill_bg": "#dafbe1",
        "pill_border": "#aceebb",
        "pill_fg": "#116329",
    },
}

FONT_SANS = "-apple-system,BlinkMacSystemFont,'Segoe UI',Helvetica,Arial,sans-serif"
FONT_MONO = "ui-monospace,SFMono-Regular,SF Mono,Menlo,Consolas,monospace"


def _bar_rows(
    x: float,
    y: float,
    w: float,
    rows: list[tuple[str, float, str, str, bool]],
    max_val: float,
    t: dict[str, str],
    row_h: float = 25.0,
    val_w: float = 88.0,
) -> list[str]:
    label_w = 108.0
    bar_x = x + label_w
    bar_max = w - label_w - val_w - 8.0
    parts: list[str] = []
    for idx, (label, val, val_str, color_key, bold) in enumerate(rows):
        ry = y + idx * row_h
        bw = max(6.0, (val / max_val) * bar_max) if max_val > 0 else 6.0
        fw = "700" if bold else "500"
        lc = t["text"] if bold else t["muted"]
        vc = (
            (t["wasm_text"] if color_key == "portable" else t["turbo_text"]) if bold else t["muted"]
        )
        parts.append(
            f'  <text x="{x:.1f}" y="{ry + 12:.1f}" fill="{lc}" font-family="{FONT_SANS}" '
            f'font-size="11.5" font-weight="{fw}">{escape(label)}</text>'
        )
        parts.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 2:.1f}" width="{bar_max:.1f}" height="12" '
            f'rx="4" fill="{t["track"]}"/>'
        )
        parts.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 2:.1f}" width="{bw:.1f}" height="12" '
            f'rx="4" fill="{t[color_key]}"/>'
        )
        parts.append(
            f'  <text x="{x + w:.1f}" y="{ry + 12:.1f}" fill="{vc}" font-family="{FONT_MONO}" '
            f'font-size="11" font-weight="{fw}" text-anchor="end">{escape(val_str)}</text>'
        )
    return parts


def _card(
    x: float,
    y: float,
    w: float,
    h: float,
    title: str,
    subtitle: str,
    badge: str,
    t: dict[str, str],
) -> list[str]:
    badge_w = max(72.0, len(badge) * 6.5 + 16.0)
    bx = x + w - 14.0 - badge_w
    return [
        f'  <rect x="{x:.1f}" y="{y:.1f}" width="{w:.1f}" height="{h:.1f}" rx="10" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1"/>',
        f'  <text x="{x + 14:.1f}" y="{y + 23:.1f}" fill="{t["text"]}" '
        f'font-family="{FONT_SANS}" font-size="13" font-weight="700">{escape(title)}</text>',
        f'  <text x="{x + 14:.1f}" y="{y + 39:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_SANS}" font-size="10.5">{escape(subtitle)}</text>',
        f'  <rect x="{bx:.1f}" y="{y + 11:.1f}" width="{badge_w:.1f}" height="20" rx="10" '
        f'fill="{t["pill_bg"]}" stroke="{t["pill_border"]}" stroke-width="1"/>',
        f'  <text x="{bx + badge_w / 2:.1f}" y="{y + 24.5:.1f}" fill="{t["pill_fg"]}" '
        f'font-family="{FONT_MONO}" font-size="10.5" font-weight="700" '
        f'text-anchor="middle">{escape(badge)}</text>',
    ]


def _short_version(ver: str | None, fallback: str = "0.18") -> str:
    if not ver:
        return fallback
    parts = [p for p in str(ver).lstrip("v").split("-")[0].split(".") if p]
    return ".".join(parts[:2]) if len(parts) >= 2 else fallback


def build_native_svg(bench: dict, theme_name: str, candidate: bool = False) -> str:
    t = THEMES[theme_name]
    hero = {m["id"]: {e["id"]: e["value"] for e in m["engines"]} for m in bench["heroMetrics"]}
    v8 = hero["v8v7"]
    js = hero["js17"]
    rss = hero["rss"]
    ts_bundle = next(
        b for b in bench["compilerMemory"]["bundles"] if b["name"] == "typescript-compiler.js"
    )
    ng_ver = _short_version(bench.get("upstream", {}).get("version"))
    ng_label = f"QuickJS-NG {ng_ver}"
    cm_ng_ver = _short_version(bench["compilerMemory"].get("upstreamVersion"), "0.17")
    cm_ng_label = f"QuickJS-NG {cm_ng_ver}"

    w, h = 840, 344
    pad = 12
    gap = 12
    cw = (w - 2 * pad - gap) / 2
    ch = 148.0
    top_y = 34.0

    cohort_ver = bench.get("benchmarkCohort") or bench["latestVersion"]
    if candidate:
        cohort_ver += " candidate"
    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" '
        f'aria-label="QuickJS-Turbo {escape(cohort_ver)} Linux x86-64 Benchmarks">',
        f'  <rect width="{w}" height="{h}" rx="12" fill="{t["bg"]}"/>',
        f'  <text x="{pad + 2}" y="22" fill="{t["text"]}" font-family="{FONT_SANS}" '
        f'font-size="13" font-weight="700">QuickJS-Turbo ({escape(cohort_ver)}) · Linux x86-64</text>',
        f'  <text x="{w - pad - 2}" y="22" fill="{t["muted"]}" font-family="{FONT_MONO}" '
        f'font-size="10.5" text-anchor="end">Ryzen 3 3300X · GCC 13.3 · CPU 2 · WSL2</text>',
    ]

    # Card 1: V8-v7 Score
    c1x, c1y = pad, top_y
    lines += _card(
        c1x,
        c1y,
        cw,
        ch,
        "V8-v7 Score",
        "Higher is better (↑)",
        f"{v8['turbo'] / v8['ng']:.2f}× NG",
        t,
    )
    lines += _bar_rows(
        c1x + 14,
        c1y + 49,
        cw - 28,
        [
            ("QuickJS-Turbo", v8["turbo"], f"{v8['turbo']:,.1f}", "turbo", True),
            ("Node --jitless", v8["node"], f"{v8['node']:,.1f}", "node", False),
            ("Bellard 260604", v8["bellard"], f"{v8['bellard']:,.1f}", "bellard", False),
            (ng_label, v8["ng"], f"{v8['ng']:,.1f}", "ng", False),
        ],
        max(v8.values()),
        t,
    )

    # Card 2: Peak RSS
    c2x, c2y = pad + cw + gap, top_y
    lines += _card(
        c2x,
        c2y,
        cw,
        ch,
        "V8-v7 Peak RSS",
        "Lower is better (↓ MiB)",
        f"{rss['node'] / rss['turbo']:.1f}× Node/Turbo",
        t,
    )
    lines += _bar_rows(
        c2x + 14,
        c2y + 49,
        cw - 28,
        [
            ("QuickJS-Turbo", rss["turbo"], f"{rss['turbo']:.1f} MiB", "turbo", True),
            ("Node --jitless", rss["node"], f"{rss['node']:.1f} MiB", "node", False),
            ("Bellard 260604", rss["bellard"], f"{rss['bellard']:.1f} MiB", "bellard", False),
            (ng_label, rss["ng"], f"{rss['ng']:.1f} MiB", "ng", False),
        ],
        max(rss.values()),
        t,
    )

    # Card 3: JetStream-17
    c3x, c3y = pad, top_y + ch + gap
    lines += _card(
        c3x,
        c3y,
        cw,
        ch,
        "JetStream-17 Body Time",
        "Lower is better (↓ ms)",
        f"{js['ng'] / js['turbo']:.2f}× NG",
        t,
    )
    lines += _bar_rows(
        c3x + 14,
        c3y + 49,
        cw - 28,
        [
            ("QuickJS-Turbo", js["turbo"], f"{js['turbo']:.1f} ms", "turbo", True),
            ("Node --jitless", js["node"], f"{js['node']:.1f} ms", "node", False),
            ("Bellard 260604", js["bellard"], f"{js['bellard']:.1f} ms", "bellard", False),
            (ng_label, js["ng"], f"{js['ng']:.1f} ms", "ng", False),
        ],
        max(js.values()),
        t,
    )

    # Card 4: Whole-Bundle Compile Heap (typescript-compiler.js)
    c4x, c4y = pad + cw + gap, top_y + ch + gap
    ts_turbo = ts_bundle["turboBytes"] / (1024 * 1024)
    ts_ng = ts_bundle["ngBytes"] / (1024 * 1024)
    ts_bel = ts_bundle["bellardBytes"] / (1024 * 1024)
    lines += _card(
        c4x,
        c4y,
        cw,
        ch,
        "Compile Heap (TS 1.2 MiB)",
        "Archive · turbo.9 · post-compile MiB ↓",
        f"{ts_bundle['deltaVsNgPct']:.1f}% NG",
        t,
    )
    lines += _bar_rows(
        c4x + 14,
        c4y + 58,
        cw - 28,
        [
            ("QuickJS-Turbo", ts_turbo, f"{ts_turbo:.2f} MiB", "turbo", True),
            (cm_ng_label, ts_ng, f"{ts_ng:.2f} MiB", "ng", False),
            ("Bellard 260604", ts_bel, f"{ts_bel:.2f} MiB", "bellard", False),
        ],
        max(ts_turbo, ts_ng, ts_bel),
        t,
        row_h=28.0,
    )

    lines.append("</svg>\n")
    return "\n".join(lines)


def build_wasm_svg(wasm: dict, theme_name: str, candidate: bool = False) -> str:
    t = THEMES[theme_name]
    nv_v8 = wasm["runtimes"]["node_v24"]["v8"]["scores"]
    wt_v8 = wasm["runtimes"]["wasmtime_48"]["v8"]["scores"]
    nv_js = wasm["runtimes"]["node_v24"]["jetstream11"]["geomean_ms"]
    bs = wasm["binary_size"]
    ng_label = f"QuickJS-NG {_short_version(wasm.get('tag'))}"
    oz_delta_kib = (bs["turbo"]["opt_oz_gzip9_bytes"] - bs["portable"]["opt_oz_gzip9_bytes"]) / 1024
    oz_delta_pct = (
        bs["turbo"]["opt_oz_gzip9_bytes"] / bs["portable"]["opt_oz_gzip9_bytes"] - 1.0
    ) * 100.0

    w, h = 840, 224
    pad = 12
    gap = 12
    cw = (w - 2 * pad - gap) / 2
    ch = 152.0
    top_y = 34.0

    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" '
        f'aria-label="QuickJS-Turbo WASM32_TURBO WebAssembly Benchmarks">',
        f'  <rect width="{w}" height="{h}" rx="12" fill="{t["bg"]}"/>',
        f'  <text x="{pad + 2}" y="22" fill="{t["text"]}" font-family="{FONT_SANS}" '
        f'font-size="13" font-weight="700">WebAssembly · WASM32_TURBO · {escape(wasm["tag"])}{" candidate" if candidate else ""}</text>',
        f'  <text x="{w - pad - 2}" y="22" fill="{t["muted"]}" font-family="{FONT_MONO}" '
        f'font-size="10.5" text-anchor="end">wasi-sdk-34 · 0 $__stack_pointer · 256 KiB arena</text>',
    ]

    # Card 1: Node v24 V8-v7
    c1x, c1y = pad, top_y
    lines += _card(
        c1x,
        c1y,
        cw,
        ch,
        "V8-v7 Score (Node v24 / WT48)",
        "Higher is better (↑ default flags)",
        f"{nv_v8['turbo'] / nv_v8['ng']:.2f}× NG",
        t,
    )
    lines += _bar_rows(
        c1x + 14,
        c1y + 50,
        cw - 28,
        [
            (
                "WASM32_TURBO",
                nv_v8["turbo"],
                f"{nv_v8['turbo']:,.1f} / {wt_v8['turbo']:,.1f}",
                "turbo",
                True,
            ),
            (
                "PORTABLE",
                nv_v8["portable"],
                f"{nv_v8['portable']:,.1f} / {wt_v8['portable']:,.1f}",
                "portable",
                False,
            ),
            (
                "Bellard 260604",
                nv_v8["bellard"],
                f"{nv_v8['bellard']:,.1f} / {wt_v8['bellard']:,.1f}",
                "bellard",
                False,
            ),
            (
                ng_label,
                nv_v8["ng"],
                f"{nv_v8['ng']:,.1f} / {wt_v8['ng']:,.1f}",
                "ng",
                False,
            ),
        ],
        max(nv_v8.values()),
        t,
        val_w=122.0,
    )

    # Card 2: JetStream-11 Node v24
    c2x, c2y = pad + cw + gap, top_y
    wt_js = wasm["runtimes"]["wasmtime_48"]["jetstream11"]["geomean_ms"]
    lines += _card(
        c2x,
        c2y,
        cw,
        ch,
        "JetStream-11 ms (Node / WT48)",
        "Lower is better (↓ 11-case geomean)",
        f"{nv_js['ng'] / nv_js['turbo']:.2f}× NG",
        t,
    )
    lines += _bar_rows(
        c2x + 14,
        c2y + 50,
        cw - 28,
        [
            (
                "WASM32_TURBO",
                nv_js["turbo"],
                f"{nv_js['turbo']:.1f} / {wt_js['turbo']:.1f}",
                "turbo",
                True,
            ),
            (
                "PORTABLE",
                nv_js["portable"],
                f"{nv_js['portable']:.1f} / {wt_js['portable']:.1f}",
                "portable",
                False,
            ),
            (
                "Bellard 260604",
                nv_js["bellard"],
                f"{nv_js['bellard']:.1f} / {wt_js['bellard']:.1f}",
                "bellard",
                False,
            ),
            (ng_label, nv_js["ng"], f"{nv_js['ng']:.1f} / {wt_js['ng']:.1f}", "ng", False),
        ],
        max(nv_js.values()),
        t,
        val_w=108.0,
    )

    # Compact footer strip for binary size & linear memory
    fy = top_y + ch + 10
    mem = wasm["memory"]["wasm_linear_peak_mib"]
    v8_mem = mem["V8-v7"]["turbo"]
    json_t = mem["json-parse-inspector"]["turbo"]
    json_ng = mem["json-parse-inspector"]["ng"]
    json_delta = (1.0 - json_t / json_ng) * 100.0
    page_deltas = [
        p["turbo"] - p["portable"] for p in wasm["memory"]["wasm_linear_peak_pages"].values()
    ]
    low, high = min(page_deltas), max(page_deltas)
    page_range = str(low) if low == high else f"{low}–{high}"
    strip_text = (
        f"-Oz+gz: {bs['turbo']['opt_oz_gzip9_kib']:.1f} KiB "
        f"(+{oz_delta_kib:.1f} KiB / +{oz_delta_pct:.1f}% vs PORT)  ·  "
        f"Linear peak +{page_range} pages vs PORT  ·  "
        f"V8 {v8_mem:.1f} MiB · JSON -{json_delta:.1f}% vs NG"
    )
    lines += [
        f'  <rect x="{pad}" y="{fy:.1f}" width="{w - 2 * pad}" height="24" rx="6" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1"/>',
        f'  <text x="{w / 2:.1f}" y="{fy + 15.5:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="10.5" text-anchor="middle">{escape(strip_text)}</text>',
    ]
    lines.append("</svg>\n")
    return "\n".join(lines)


def build_realworld_native_svg(rw: dict, theme_name: str, candidate: bool = False) -> str:
    t = THEMES[theme_name]
    ov = rw["overall"]
    cats = rw["categories"]
    ng_label = f"QuickJS-NG {_short_version(rw.get('cohort'))}"

    w, h = 840, 396
    pad = 12
    gap = 10
    left_w = 376.0
    right_w = w - 2 * pad - gap - left_w
    top_y = 34.0
    c1_h = 156.0
    c2_h = 156.0
    right_h = c1_h + gap + c2_h

    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" '
        f'aria-label="QuickJS-Turbo npm100 · Linux x86-64">',
        f'  <rect width="{w}" height="{h}" rx="12" fill="{t["bg"]}"/>',
        f'  <text x="{pad + 2}" y="22" fill="{t["text"]}" font-family="{FONT_SANS}" '
        f'font-size="13" font-weight="700">npm100 · Linux x86-64</text>',
        f'  <text x="{w - pad - 2}" y="22" fill="{t["muted"]}" font-family="{FONT_MONO}" '
        f'font-size="10.2" text-anchor="end">Linux x86-64 · GCC 13.3 · 100/100 verified · {escape(rw["cohort"])}{" candidate" if candidate else ""}</text>',
    ]

    # Left Card 1: Native 100-Lib Geomean body_ms
    lines += _card(
        pad,
        top_y,
        left_w,
        c1_h,
        "Geometric mean time (ms)",
        "Package body only · 2 blocks ↓",
        f"{ov['vs_ng']:.2f}× NG · {ov['wins_vs_ng']}/100",
        t,
    )
    lines += _bar_rows(
        pad + 14,
        top_y + 52,
        left_w - 28,
        [
            ("QuickJS-Turbo", ov["turbo_ms"], f"{ov['turbo_ms']:.1f} ms", "turbo", True),
            ("PORTABLE", ov["portable_ms"], f"{ov['portable_ms']:.1f} ms", "portable", False),
            ("Bellard 260604*", ov["bellard_ms"], f"{ov['bellard_ms']:.1f} ms", "bellard", False),
            (ng_label, ov["ng_ms"], f"{ov['ng_ms']:.1f} ms", "ng", False),
        ],
        max(ov["turbo_ms"], ov["portable_ms"], ov["bellard_ms"], ov["ng_ms"]),
        t,
        row_h=24.0,
        val_w=64.0,
    )

    # Left Card 2: Native Median Peak RSS
    c2_y = top_y + c1_h + gap
    lines += _card(
        pad,
        c2_y,
        left_w,
        c2_h,
        "Median Peak RSS · Native (MiB)",
        "Lower is better (↓ 100-lib median)",
        f"{ov['turbo_rss_mib']:.1f} MiB · parity",
        t,
    )
    lines += _bar_rows(
        pad + 14,
        c2_y + 52,
        left_w - 28,
        [
            (
                "QuickJS-Turbo",
                ov["turbo_rss_mib"],
                f"{ov['turbo_rss_mib']:.1f} MiB",
                "turbo",
                True,
            ),
            (
                "PORTABLE",
                ov["portable_rss_mib"],
                f"{ov['portable_rss_mib']:.1f} MiB",
                "portable",
                False,
            ),
            (
                "Bellard 260604*",
                ov["bellard_rss_mib"],
                f"{ov['bellard_rss_mib']:.1f} MiB",
                "bellard",
                False,
            ),
            (ng_label, ov["ng_rss_mib"], f"{ov['ng_rss_mib']:.1f} MiB", "ng", False),
        ],
        max(
            ov["turbo_rss_mib"],
            ov["portable_rss_mib"],
            ov["bellard_rss_mib"],
            ov["ng_rss_mib"],
        ),
        t,
        row_h=24.0,
        val_w=64.0,
    )

    # Right Card: 12 Categories Native Turbo vs NG
    rx = pad + left_w + gap
    lines += _card(
        rx,
        top_y,
        right_w,
        right_h,
        "12 Categories · Turbo vs NG (× ↑)",
        "Time ratios vs NG and Bellard",
        f"{ov['wins_vs_ng']}/100 NG · {ov['wins_vs_bellard']}/99 Bel",
        t,
    )
    cat_label_w = 138.0
    cat_val_w = 96.0
    bar_x = rx + 14 + cat_label_w
    bar_max = right_w - 28 - cat_label_w - cat_val_w - 6.0
    max_ratio = max(c["vs_ng"] for c in cats)
    row_y0 = top_y + 51.0
    row_h = 20.6
    x_1x = bar_x + (1.0 / max_ratio) * bar_max
    for idx, c in enumerate(cats):
        ry = row_y0 + idx * row_h
        bw = max(6.0, (c["vs_ng"] / max_ratio) * bar_max)
        lines.append(
            f'  <text x="{rx + 14:.1f}" y="{ry + 11.5:.1f}" fill="{t["text"]}" '
            f'font-family="{FONT_SANS}" font-size="10.4" font-weight="500">{escape(c["name"])}</text>'
        )
        lines.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 3.0:.1f}" width="{bar_max:.1f}" height="10.0" '
            f'rx="4" fill="{t["track"]}"/>'
        )
        lines.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 3.0:.1f}" width="{bw:.1f}" height="10.0" '
            f'rx="4" fill="{t["turbo"]}"/>'
        )
        lines.append(
            f'  <text x="{rx + right_w - 56:.1f}" y="{ry + 11.5:.1f}" fill="{t["turbo_text"]}" '
            f'font-family="{FONT_MONO}" font-size="10.2" font-weight="700" text-anchor="end">'
            f"{c['vs_ng']:.2f}×</text>"
        )
        lines.append(
            f'  <text x="{rx + right_w - 12:.1f}" y="{ry + 11.5:.1f}" fill="{t["muted"]}" '
            f'font-family="{FONT_MONO}" font-size="9.6" font-weight="600" text-anchor="end">'
            f"{c['vs_bellard']:.2f}×B</text>"
        )
    ref_y1 = row_y0 + len(cats) * row_h - 3.0
    lines.append(
        f'  <line x1="{x_1x:.1f}" y1="{row_y0 - 1:.1f}" x2="{x_1x:.1f}" y2="{ref_y1:.1f}" '
        f'stroke="{t["text"]}" stroke-opacity="0.35" stroke-width="1" stroke-dasharray="2,2"/>'
    )
    lines.append(
        f'  <text x="{x_1x:.1f}" y="{ref_y1 + 11.5:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="9" text-anchor="middle">1.0× NG</text>'
    )

    fy = top_y + right_h + 10
    strip_text = (
        f"100/100 verified vs Node oracle  ·  "
        f"{ov['vs_ng']:.2f}× NG ({ov['wins_vs_ng']}/100)  ·  "
        f"{ov['vs_bellard']:.2f}× Bellard ({ov['wins_vs_bellard']}/99*)  ·  "
        f"{ov['vs_portable']:.2f}× PORTABLE  ·  *Bellard lacks DOMException (p-queue)"
    )
    lines += [
        f'  <rect x="{pad}" y="{fy:.1f}" width="{w - 2 * pad}" height="24" rx="6" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1"/>',
        f'  <text x="{w / 2:.1f}" y="{fy + 15.5:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="9.8" text-anchor="middle">{escape(strip_text)}</text>',
    ]
    lines.append("</svg>\n")
    return "\n".join(lines)


def build_realworld_wasm_svg(rw: dict, theme_name: str, candidate: bool = False) -> str:
    t = THEMES[theme_name]
    cats = rw["categories"]
    wt = rw["wasm"]["runtimes"]["wasmtime_48"]
    nv = rw["wasm"]["runtimes"]["node_v24"]
    wasi_ng_label = f"WASI NG {_short_version(rw.get('cohort'))}"

    w, h = 840, 396
    pad = 12
    gap = 10
    left_w = 376.0
    right_w = w - 2 * pad - gap - left_w
    top_y = 34.0
    c1_h = 156.0
    c2_h = 156.0
    right_h = c1_h + gap + c2_h

    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" '
        f'aria-label="QuickJS-Turbo npm100 · WASM32_TURBO">',
        f'  <rect width="{w}" height="{h}" rx="12" fill="{t["bg"]}"/>',
        f'  <text x="{pad + 2}" y="22" fill="{t["text"]}" font-family="{FONT_SANS}" '
        f'font-size="13" font-weight="700">npm100 · WASM32 · {escape(rw["cohort"])}{" candidate" if candidate else ""}</text>',
        f'  <text x="{w - pad - 2}" y="22" fill="{t["muted"]}" font-family="{FONT_MONO}" '
        f'font-size="10.2" text-anchor="end">wasi-sdk-34 -O3 · 100/100 verified (TZ=UTC) · {wt["turbo_rss_mib"]:.1f} MiB WT48 RSS</text>',
    ]

    # Left Card 1: Wasmtime 48 100-Lib Geomean
    lines += _card(
        pad,
        top_y,
        left_w,
        c1_h,
        "Wasmtime 48 · Geomean (ms)",
        "Lower is better (↓ 100-lib · Cranelift)",
        f"{wt['vs_wasm_ng']:.2f}× NG · {wt['wins_vs_wasm_ng']}/100",
        t,
    )
    lines += _bar_rows(
        pad + 14,
        top_y + 52,
        left_w - 28,
        [
            ("WASM32_TURBO", wt["turbo_ms"], f"{wt['turbo_ms']:.1f} ms", "turbo", True),
            ("PORTABLE", wt["portable_ms"], f"{wt['portable_ms']:.1f} ms", "portable", False),
            ("Bellard 260604*", wt["bellard_ms"], f"{wt['bellard_ms']:.1f} ms", "bellard", False),
            (wasi_ng_label, wt["ng_ms"], f"{wt['ng_ms']:.1f} ms", "ng", False),
        ],
        max(wt["turbo_ms"], wt["portable_ms"], wt["bellard_ms"], wt["ng_ms"]),
        t,
        row_h=24.0,
        val_w=64.0,
    )

    # Left Card 2: Node v24 WASI 100-Lib Geomean
    c2_y = top_y + c1_h + gap
    lines += _card(
        pad,
        c2_y,
        left_w,
        c2_h,
        "Node v24 WASI · Geomean (ms)",
        "Lower is better (↓ default flags)",
        f"{nv['vs_wasm_ng']:.2f}× NG · {nv['wins_vs_wasm_ng']}/100",
        t,
    )
    lines += _bar_rows(
        pad + 14,
        c2_y + 52,
        left_w - 28,
        [
            ("WASM32_TURBO", nv["turbo_ms"], f"{nv['turbo_ms']:.1f} ms", "turbo", True),
            ("Bellard 260604*", nv["bellard_ms"], f"{nv['bellard_ms']:.1f} ms", "bellard", False),
            ("PORTABLE", nv["portable_ms"], f"{nv['portable_ms']:.1f} ms", "portable", False),
            (wasi_ng_label, nv["ng_ms"], f"{nv['ng_ms']:.1f} ms", "ng", False),
        ],
        max(nv["turbo_ms"], nv["portable_ms"], nv["bellard_ms"], nv["ng_ms"]),
        t,
        row_h=24.0,
        val_w=64.0,
    )

    # Right Card: 12 Categories WASM32_TURBO vs WASI NG (WT48 + Node v24)
    rx = pad + left_w + gap
    lines += _card(
        rx,
        top_y,
        right_w,
        right_h,
        "12 Categories · WASM32 vs WASI NG (× ↑)",
        "amber: Wasmtime 48 · cyan: Node v24 WASI",
        f"{wt['vs_wasm_portable']:.2f}× / {nv['vs_wasm_portable']:.2f}× PORT",
        t,
    )
    cat_label_w = 138.0
    cat_val_w = 98.0
    bar_x = rx + 14 + cat_label_w
    bar_max = right_w - 28 - cat_label_w - cat_val_w - 6.0
    max_ratio = max(max(c["wasm_wt_vs_ng"] for c in cats), max(c["wasm_nv_vs_ng"] for c in cats))
    row_y0 = top_y + 51.0
    row_h = 20.6
    x_1x = bar_x + (1.0 / max_ratio) * bar_max
    for idx, c in enumerate(cats):
        ry = row_y0 + idx * row_h
        bw_wt = max(6.0, (c["wasm_wt_vs_ng"] / max_ratio) * bar_max)
        bw_nv = max(6.0, (c["wasm_nv_vs_ng"] / max_ratio) * bar_max)
        lines.append(
            f'  <text x="{rx + 14:.1f}" y="{ry + 12.0:.1f}" fill="{t["text"]}" '
            f'font-family="{FONT_SANS}" font-size="10.4" font-weight="500">{escape(c["name"])}</text>'
        )
        # Wasmtime 48 bar (top)
        lines.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 2.0:.1f}" width="{bar_max:.1f}" height="6.5" '
            f'rx="2.5" fill="{t["track"]}"/>'
        )
        lines.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 2.0:.1f}" width="{bw_wt:.1f}" height="6.5" '
            f'rx="2.5" fill="{t["turbo"]}"/>'
        )
        # Node v24 WASI bar (bottom)
        lines.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 10.0:.1f}" width="{bar_max:.1f}" height="6.0" '
            f'rx="2.5" fill="{t["track"]}"/>'
        )
        lines.append(
            f'  <rect x="{bar_x:.1f}" y="{ry + 10.0:.1f}" width="{bw_nv:.1f}" height="6.0" '
            f'rx="2.5" fill="{t["portable"]}"/>'
        )
        lines.append(
            f'  <text x="{rx + right_w - 58:.1f}" y="{ry + 12.0:.1f}" fill="{t["turbo_text"]}" '
            f'font-family="{FONT_MONO}" font-size="10.0" font-weight="700" text-anchor="end">'
            f"{c['wasm_wt_vs_ng']:.2f}×</text>"
        )
        lines.append(
            f'  <text x="{rx + right_w - 12:.1f}" y="{ry + 12.0:.1f}" fill="{t["wasm_text"]}" '
            f'font-family="{FONT_MONO}" font-size="9.6" font-weight="700" text-anchor="end">'
            f"{c['wasm_nv_vs_ng']:.2f}×N</text>"
        )
    ref_y1 = row_y0 + len(cats) * row_h - 3.0
    lines.append(
        f'  <line x1="{x_1x:.1f}" y1="{row_y0 - 1:.1f}" x2="{x_1x:.1f}" y2="{ref_y1:.1f}" '
        f'stroke="{t["text"]}" stroke-opacity="0.35" stroke-width="1" stroke-dasharray="2,2"/>'
    )
    lines.append(
        f'  <text x="{x_1x:.1f}" y="{ref_y1 + 11.5:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="9" text-anchor="middle">1.0× NG</text>'
    )

    fy = top_y + right_h + 10
    strip_text = (
        f"WT48: {wt['vs_wasm_ng']:.2f}× NG ({wt['wins_vs_wasm_ng']}/100) · "
        f"{wt['vs_wasm_bellard']:.2f}× Bel ({wt['wins_vs_wasm_bellard']}/99*) · "
        f"{wt['vs_wasm_portable']:.2f}× PORT ({wt['wins_vs_wasm_portable']}/100)  |  "
        f"Node v24: {nv['vs_wasm_ng']:.2f}× NG · {nv['vs_wasm_bellard']:.2f}× Bel · {nv['vs_wasm_portable']:.2f}× PORT"
    )
    lines += [
        f'  <rect x="{pad}" y="{fy:.1f}" width="{w - 2 * pad}" height="24" rx="6" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1"/>',
        f'  <text x="{w / 2:.1f}" y="{fy + 15.5:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="9.5" text-anchor="middle">{escape(strip_text)}</text>',
    ]
    lines.append("</svg>\n")
    return "\n".join(lines)


def build_overview_svg(bench: dict, theme_name: str) -> str:
    """Build the v0.18.0-turbo.6+ cross-platform overview SVG from releaseSuite."""
    t = THEMES[theme_name]
    suite = bench["releaseSuite"]
    calls = bench["releaseComparison"]["calls"]["aggregate"]
    ver = bench["latestVersion"]
    ng_ver = _short_version(bench.get("upstream", {}).get("version"))

    native_order = [
        ("win64-msvc", "Win64 MSVC"),
        ("win64-mingw", "Win64 MinGW"),
        ("macos-arm64", "macOS ARM64"),
        ("linux-x86_64", "Linux x86-64"),
        ("linux-arm64", "Linux ARM64"),
        ("macos-x86_64", "macOS x86-64"),
        ("android-x86_64", "Android x64"),
        ("android-arm64", "Android ARM64"),
    ]
    native_rows = []
    for key, short_label in native_order:
        eng = suite[key]["engines"]
        r_jit = eng["turbo"]["score"] / eng["ng"]["score"]
        r_off = eng["nojit"]["score"] / eng["ng"]["score"]
        native_rows.append((short_label, r_jit, r_off))

    lx = suite["linux-x86_64"]["engines"]
    linux_suites = [
        ("V8-v7", lx["turbo"]["score"] / lx["ng"]["score"], f"{lx['turbo']['score']:,.0f} pts"),
        ("Micro 56", lx["ng"]["micro"] / lx["turbo"]["micro"], f"{lx['turbo']['micro']:.1f} ns"),
        ("JetStream-17", lx["ng"]["jet"] / lx["turbo"]["jet"], f"{lx['turbo']['jet']:.1f} ms"),
        ("100 npm pkgs", lx["ng"]["npm"] / lx["turbo"]["npm"], suite["linux-x86_64"]["wins"]),
        ("C → JS (5)", calls[2] / calls[0], f"{calls[0]:.1f} ns"),
    ]

    wt = suite["wasm-wasmtime"]["engines"]
    nv = suite["wasm-node"]["engines"]

    w, h = 880, 396
    pad = 12
    gap = 12
    top_y = 38.0
    left_w = 516.0
    right_w = w - 2 * pad - gap - left_w
    left_h = 314.0
    r1_h = 186.0
    r2_h = left_h - r1_h - gap

    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" '
        f'role="img" aria-label="QuickJS-Turbo {escape(ver)} benchmark overview">',
        f'  <rect width="{w}" height="{h}" rx="12" fill="{t["bg"]}"/>',
        f'  <text x="{pad + 2}" y="24" fill="{t["text"]}" font-family="{FONT_SANS}" '
        f'font-size="13.5" font-weight="700">QuickJS-Turbo {escape(ver)} · V8-v7 and suites</text>',
        # Legend dots in top right
        f'  <rect x="536" y="14" width="10" height="10" rx="2.5" fill="{t["turbo"]}"/>',
        f'  <text x="551" y="23" fill="{t["muted"]}" font-family="{FONT_SANS}" font-size="10.5" font-weight="600">Default (JIT)</text>',
        f'  <rect x="640" y="14" width="10" height="10" rx="2.5" fill="{t["portable"]}"/>',
        f'  <text x="655" y="23" fill="{t["muted"]}" font-family="{FONT_SANS}" font-size="10.5" font-weight="600">JIT off (--no-jit)</text>',
        f'  <line x1="764" y1="14" x2="764" y2="24" stroke="{t["text"]}" stroke-opacity="0.45" stroke-width="1.4" stroke-dasharray="2,2"/>',
        f'  <text x="771" y="23" fill="{t["muted"]}" font-family="{FONT_SANS}" font-size="10.5">1.0× NG {escape(ng_ver)}</text>',
    ]

    # Left Card: 8 Native Targets V8-v7 Speedup vs NG
    min_r = min(r for _, r, _ in native_rows)
    max_r = max(r for _, r, _ in native_rows)
    lines += _card(
        pad,
        top_y,
        left_w,
        left_h,
        "Native V8-v7 vs QuickJS-NG",
        "Same-host median · amber: default · cyan: same binary --no-jit",
        f"{min_r:.2f}× – {max_r:.2f}× NG",
        t,
    )
    lbl_w = 104.0
    val_w = 96.0
    bx = pad + 14.0 + lbl_w
    bmax = left_w - 28.0 - lbl_w - val_w - 8.0
    scale_max = max(4.2, max_r * 1.05)
    row_y0 = top_y + 54.0
    row_h = 30.0
    x_1x = bx + (1.0 / scale_max) * bmax

    for idx, (label, r_jit, r_off) in enumerate(native_rows):
        ry = row_y0 + idx * row_h
        w_jit = max(6.0, (r_jit / scale_max) * bmax)
        w_off = max(6.0, (r_off / scale_max) * bmax)
        lines.append(
            f'  <text x="{pad + 14:.1f}" y="{ry + 14:.1f}" fill="{t["text"]}" '
            f'font-family="{FONT_SANS}" font-size="11.2" font-weight="600">{escape(label)}</text>'
        )
        lines.append(
            f'  <rect x="{bx:.1f}" y="{ry + 1:.1f}" width="{bmax:.1f}" height="8.5" rx="3" fill="{t["track"]}"/>'
        )
        lines.append(
            f'  <rect x="{bx:.1f}" y="{ry + 1:.1f}" width="{w_jit:.1f}" height="8.5" rx="3" fill="{t["turbo"]}"/>'
        )
        lines.append(
            f'  <rect x="{bx:.1f}" y="{ry + 11.5:.1f}" width="{bmax:.1f}" height="7.0" rx="2.5" fill="{t["track"]}"/>'
        )
        lines.append(
            f'  <rect x="{bx:.1f}" y="{ry + 11.5:.1f}" width="{w_off:.1f}" height="7.0" rx="2.5" fill="{t["portable"]}"/>'
        )
        lines.append(
            f'  <text x="{pad + left_w - 54:.1f}" y="{ry + 13.5:.1f}" fill="{t["turbo_text"]}" '
            f'font-family="{FONT_MONO}" font-size="11" font-weight="700" text-anchor="end">{r_jit:.2f}×</text>'
        )
        lines.append(
            f'  <text x="{pad + left_w - 14:.1f}" y="{ry + 13.5:.1f}" fill="{t["wasm_text"]}" '
            f'font-family="{FONT_MONO}" font-size="10" font-weight="600" text-anchor="end">{r_off:.2f}×</text>'
        )
    ref_y1 = row_y0 + len(native_rows) * row_h - 6.0
    lines.append(
        f'  <line x1="{x_1x:.1f}" y1="{row_y0 - 2:.1f}" x2="{x_1x:.1f}" y2="{ref_y1:.1f}" '
        f'stroke="{t["text"]}" stroke-opacity="0.38" stroke-width="1.1" stroke-dasharray="2.5,2.5"/>'
    )
    lines.append(
        f'  <text x="{x_1x:.1f}" y="{ref_y1 + 12:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="9.2" text-anchor="middle">1.0× NG</text>'
    )

    # Right Top Card: Linux x86-64 5-Suite Breakdown
    rx = pad + left_w + gap
    lines += _card(
        rx,
        top_y,
        right_w,
        r1_h,
        "Linux x86-64 · five suites",
        "Ratio vs NG 0.18.0 (higher is faster ↑)",
        f"{suite['linux-x86_64']['wins']} npm",
        t,
    )
    s_lbl_w = 88.0
    s_val_w = 46.0
    sbx = rx + 14.0 + s_lbl_w
    sbmax = right_w - 28.0 - s_lbl_w - s_val_w - 6.0
    s_max = max(r for _, r, _ in linux_suites) * 1.08
    sy0 = top_y + 52.0
    for idx, (name, ratio, note_val) in enumerate(linux_suites):
        sy = sy0 + idx * 25.0
        bw = max(6.0, (ratio / s_max) * sbmax)
        lines.append(
            f'  <text x="{rx + 14:.1f}" y="{sy + 12:.1f}" fill="{t["text"]}" '
            f'font-family="{FONT_SANS}" font-size="11" font-weight="600">{escape(name)}</text>'
        )
        lines.append(
            f'  <rect x="{sbx:.1f}" y="{sy + 2.5:.1f}" width="{sbmax:.1f}" height="10" rx="3.5" fill="{t["track"]}"/>'
        )
        lines.append(
            f'  <rect x="{sbx:.1f}" y="{sy + 2.5:.1f}" width="{bw:.1f}" height="10" rx="3.5" fill="{t["turbo"]}"/>'
        )
        lines.append(
            f'  <text x="{rx + right_w - 14:.1f}" y="{sy + 11.5:.1f}" fill="{t["turbo_text"]}" '
            f'font-family="{FONT_MONO}" font-size="10.8" font-weight="700" text-anchor="end">{ratio:.2f}×</text>'
        )

    # Right Bottom Card: WebAssembly / WASI Dual Mode
    r2_y = top_y + r1_h + gap
    lines += _card(
        rx,
        r2_y,
        right_w,
        r2_h,
        "WebAssembly · WASM32_TURBO",
        "Wasmtime AUTO (Tier-0) · Node 24 (Layer 2)",
        f"{wt['turbo']['score'] / wt['ng']['score']:.2f}× NG",
        t,
    )
    wt_v8 = wt["turbo"]["score"] / wt["ng"]["score"]
    nv_micro = nv["ng"]["micro"] / nv["turbo"]["micro"]
    wt_npm = wt["ng"]["npm"] / wt["turbo"]["npm"]
    wasi_rows = [
        ("Wasmtime V8-v7", wt_v8, f"{wt_v8:.2f}×", "portable", True),
        ("Node L2 Micro56", nv_micro, f"{nv_micro:.2f}×", "turbo", True),
        ("Wasmtime npm100", wt_npm, f"{wt_npm:.2f}×", "portable", False),
    ]
    w_max = max(r for _, r, _, _, _ in wasi_rows) * 1.12
    wy0 = r2_y + 50.0
    for idx, (label, val, vstr, ckey, bold) in enumerate(wasi_rows):
        wy = wy0 + idx * 21.0
        wbx = rx + 14.0 + 104.0
        wbmax = right_w - 28.0 - 104.0 - 46.0 - 4.0
        bw = max(6.0, (val / w_max) * wbmax)
        vc = t["turbo_text"] if ckey == "turbo" else t["wasm_text"]
        lines.append(
            f'  <text x="{rx + 14:.1f}" y="{wy + 11:.1f}" fill="{t["text"] if bold else t["muted"]}" '
            f'font-family="{FONT_SANS}" font-size="10.5" font-weight="{"600" if bold else "500"}">{escape(label)}</text>'
        )
        lines.append(
            f'  <rect x="{wbx:.1f}" y="{wy + 2.5:.1f}" width="{wbmax:.1f}" height="8.5" rx="3" fill="{t["track"]}"/>'
        )
        lines.append(
            f'  <rect x="{wbx:.1f}" y="{wy + 2.5:.1f}" width="{bw:.1f}" height="8.5" rx="3" fill="{t[ckey]}"/>'
        )
        lines.append(
            f'  <text x="{rx + right_w - 14:.1f}" y="{wy + 11:.1f}" fill="{vc}" '
            f'font-family="{FONT_MONO}" font-size="10.4" font-weight="700" text-anchor="end">{escape(vstr)}</text>'
        )

    # Bottom footer strip
    fy = top_y + left_h + 10.0
    rss_deltas = [
        suite[k]["engines"]["turbo"]["peakMiB"] - suite[k]["engines"]["nojit"]["peakMiB"]
        for k, _ in native_order
    ]
    strip = (
        f"QuickJS-NG {ng_ver} C ABI  ·  same binary with --no-jit  ·  "
        f"native JIT RSS delta +{min(rss_deltas):.1f} to +{max(rss_deltas):.1f} MiB  ·  "
        f"Wasmtime npm100 {suite['wasm-wasmtime']['wins']}"
    )
    lines += [
        f'  <rect x="{pad}" y="{fy:.1f}" width="{w - 2 * pad}" height="24" rx="6" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1"/>',
        f'  <text x="{w / 2:.1f}" y="{fy + 15.5:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="9.6" text-anchor="middle">{escape(strip)}</text>',
        "</svg>",
        "",
    ]
    return "\n".join(lines)


def build_how_it_works_svg(theme: str) -> str:
    t = THEMES[theme]
    lines = [
        '<svg xmlns="http://www.w3.org/2000/svg" width="880" height="176" '
        'viewBox="0 0 880 176" role="img" '
        'aria-label="QuickJS-Turbo execution architecture: QuickJS-NG ABI, QBC v2, Tier-0 TVM, TJIT+RJIT, and WASM32_TURBO.">',
        f'  <rect x="0.5" y="0.5" width="879" height="175" rx="12" '
        f'fill="{t["bg"]}" stroke="{t["border"]}"/>',
        # Card 1: ABI & Bytecode
        f'  <rect x="24" y="22" width="232" height="92" rx="10" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1.2"/>',
        f'  <text x="140" y="50" text-anchor="middle" font-family="{FONT_MONO}" '
        f'font-size="10.5" font-weight="700" fill="{t["muted"]}">ABI &amp; BYTECODE</text>',
        f'  <text x="140" y="74" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="15.5" font-weight="700" fill="{t["text"]}">quickjs.h + QBC v2</text>',
        f'  <text x="140" y="96" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="11.5" fill="{t["muted"]}">NG 0.18.0 ABI · On-demand load</text>',
        # Card 2: Tier-0 TVM
        f'  <rect x="324" y="22" width="232" height="92" rx="10" '
        f'fill="{t["card"]}" stroke="{t["portable"]}" stroke-width="1.7"/>',
        f'  <text x="440" y="50" text-anchor="middle" font-family="{FONT_MONO}" '
        f'font-size="10.5" font-weight="700" fill="{t["wasm_text"]}">TIER-0 INTERPRETER (--no-jit)</text>',
        f'  <text x="440" y="74" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="15.5" font-weight="700" fill="{t["text"]}">Turbo Register VM</text>',
        f'  <text x="440" y="96" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="11.5" fill="{t["muted"]}">Native register frames · No W^X</text>',
        # Card 3: Tier-1/2 TJIT + RJIT
        f'  <rect x="624" y="22" width="232" height="92" rx="10" '
        f'fill="{t["card"]}" stroke="{t["turbo"]}" stroke-width="1.8"/>',
        f'  <text x="740" y="50" text-anchor="middle" font-family="{FONT_MONO}" '
        f'font-size="10.5" font-weight="700" fill="{t["turbo_text"]}">DEFAULT NATIVE JIT</text>',
        f'  <text x="740" y="74" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="15.5" font-weight="700" fill="{t["turbo_text"]}">TJIT + RJIT</text>',
        f'  <text x="740" y="96" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="11.5" fill="{t["muted"]}">Strict W^X · CET-IBT · OSR</text>',
        # Arrows 1 <-> 2
        f'  <line x1="256" y1="56" x2="315" y2="56" stroke="{t["portable"]}" stroke-width="1.8"/>',
        f'  <polygon points="323,56 313,51 313,61" fill="{t["portable"]}"/>',
        f'  <text x="290" y="47" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="11" font-weight="600" fill="{t["wasm_text"]}">Eligible</text>',
        f'  <line x1="324" y1="84" x2="265" y2="84" stroke="{t["muted"]}" stroke-width="1.5"/>',
        f'  <polygon points="257,84 267,79 267,89" fill="{t["muted"]}"/>',
        f'  <text x="290" y="101" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="10.5" fill="{t["muted"]}">Fallback</text>',
        # Arrows 2 <-> 3
        f'  <line x1="556" y1="56" x2="615" y2="56" stroke="{t["turbo"]}" stroke-width="1.8"/>',
        f'  <polygon points="623,56 613,51 613,61" fill="{t["turbo"]}"/>',
        f'  <text x="590" y="47" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="11" font-weight="600" fill="{t["turbo_text"]}">Hot / OSR</text>',
        f'  <line x1="624" y1="84" x2="565" y2="84" stroke="{t["muted"]}" stroke-width="1.5"/>',
        f'  <polygon points="557,84 567,79 567,89" fill="{t["muted"]}"/>',
        f'  <text x="590" y="101" text-anchor="middle" font-family="{FONT_SANS}" '
        f'font-size="10.5" fill="{t["muted"]}">Deopt</text>',
        # Bottom strip: Runtime controls & WASI
        f'  <rect x="24" y="128" width="832" height="28" rx="7" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1"/>',
        f'  <text x="440" y="146" text-anchor="middle" font-family="{FONT_MONO}" '
        f'font-size="10.4" fill="{t["muted"]}">'
        "Disable JIT: qjs --no-jit or QJS_TURBO_OPT_JIT_OFF  ·  "
        "WASI: WASM32_TURBO Tier-0 AUTO + optional Layer 2 bridge (QJS_WasmJitBindHost)</text>",
        "</svg>",
        "",
    ]
    return "\n".join(lines)


_VERSION_RE = re.compile(
    r"^v?(?P<major>\d+)\.(?P<minor>\d+)\.(?P<patch>\d+)-turbo\.(?P<seq>\d+)"
    r"(?:-(?P<pre>(?:alpha|beta|rc)\.\d+))?$"
)


def _is_candidate_cohort(cohort: str | None, latest: str | None) -> bool:
    """Return True only when the measured cohort is a prerelease or newer than latestVersion."""
    if not cohort or not latest or cohort == latest:
        return False
    m_c = _VERSION_RE.match(cohort)
    m_l = _VERSION_RE.match(latest)
    if not m_c or not m_l:
        return False
    if m_c.group("pre"):
        return True
    c_key = tuple(int(m_c.group(k)) for k in ("major", "minor", "patch", "seq"))
    l_key = tuple(int(m_l.group(k)) for k in ("major", "minor", "patch", "seq"))
    return c_key > l_key


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="Fail if SVGs are out of date")
    args = ap.parse_args()

    bench = json.loads(BENCH_JSON.read_text(encoding="utf-8"))
    candidate = _is_candidate_cohort(bench.get("benchmarkCohort"), bench.get("latestVersion"))
    wasm_path = REPO_ROOT / bench["platforms"]["wasm32-wasi"]["receipt"]
    wasm = json.loads(wasm_path.read_text(encoding="utf-8"))
    realworld = json.loads(REALWORLD_JSON.read_text(encoding="utf-8"))
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    outputs = {
        OUT_DIR / "bench-overview-dark.svg": build_overview_svg(bench, "dark"),
        OUT_DIR / "bench-overview-light.svg": build_overview_svg(bench, "light"),
        OUT_DIR / "how-it-works-dark.svg": build_how_it_works_svg("dark"),
        OUT_DIR / "how-it-works-light.svg": build_how_it_works_svg("light"),
        OUT_DIR / "bench-native-dark.svg": build_native_svg(bench, "dark", candidate),
        OUT_DIR / "bench-native-light.svg": build_native_svg(bench, "light", candidate),
        OUT_DIR / "bench-wasm-dark.svg": build_wasm_svg(wasm, "dark", candidate),
        OUT_DIR / "bench-wasm-light.svg": build_wasm_svg(wasm, "light", candidate),
        OUT_DIR / "bench-realworld-dark.svg": build_realworld_native_svg(
            realworld, "dark", candidate
        ),
        OUT_DIR / "bench-realworld-light.svg": build_realworld_native_svg(
            realworld, "light", candidate
        ),
        OUT_DIR / "bench-realworld-wasm-dark.svg": build_realworld_wasm_svg(
            realworld, "dark", candidate
        ),
        OUT_DIR / "bench-realworld-wasm-light.svg": build_realworld_wasm_svg(
            realworld, "light", candidate
        ),
    }
    stale = []
    for path, content in outputs.items():
        if args.check:
            if not path.is_file() or path.read_text(encoding="utf-8") != content:
                stale.append(path.relative_to(REPO_ROOT).as_posix())
        else:
            with path.open("w", encoding="utf-8", newline="\n") as fh:
                fh.write(content)
    if args.check:
        if stale:
            print("README SVG charts out of date:", stale, file=sys.stderr)
            return 1
        print(f"README_CHARTS_OK count={len(outputs)}")
        return 0
    print(f"GENERATED {len(outputs)} README SVG charts under {OUT_DIR.relative_to(REPO_ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
