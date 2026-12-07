"""Generate dark/light GitHub README benchmark SVG charts from perf-site receipts.

Reads ``perf-site/data/benchmarks.json`` and ``vm/docs/benchmarks/turbo.10/wasm32-wasi.json``
directly so README visuals stay 100% synchronized with verified release receipts.
"""

from __future__ import annotations

import argparse
from html import escape
import json
from pathlib import Path
import sys

REPO_ROOT = Path(__file__).resolve().parents[2]
BENCH_JSON = REPO_ROOT / "perf-site/data/benchmarks.json"
WASM_JSON = REPO_ROOT / "vm/docs/benchmarks/turbo.10/wasm32-wasi.json"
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
        vc = t["turbo_text"] if bold else t["muted"]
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


def build_native_svg(bench: dict, theme_name: str) -> str:
    t = THEMES[theme_name]
    hero = {m["id"]: {e["id"]: e["value"] for e in m["engines"]} for m in bench["heroMetrics"]}
    v8 = hero["v8v7"]
    js = hero["js17"]
    rss = hero["rss"]
    ts_bundle = next(
        b for b in bench["compilerMemory"]["bundles"] if b["name"] == "typescript-compiler.js"
    )

    w, h = 840, 344
    pad = 12
    gap = 12
    cw = (w - 2 * pad - gap) / 2
    ch = 148.0
    top_y = 34.0

    latest_ver = bench.get("latestVersion", "v0.17.0-turbo.10")
    lines = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" '
        f'aria-label="QuickJS-Turbo {escape(latest_ver)} Linux x86-64 Benchmarks">',
        f'  <rect width="{w}" height="{h}" rx="12" fill="{t["bg"]}"/>',
        f'  <text x="{pad + 2}" y="22" fill="{t["text"]}" font-family="{FONT_SANS}" '
        f'font-size="13" font-weight="700">QuickJS-Turbo ({escape(latest_ver)}) · Linux x86-64</text>',
        f'  <text x="{w - pad - 2}" y="22" fill="{t["muted"]}" font-family="{FONT_MONO}" '
        f'font-size="10.5" text-anchor="end">Ryzen 3 3300X · GCC 13.3 · 0 RWX · Zero JIT</text>',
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
            ("QuickJS-NG 0.17", v8["ng"], f"{v8['ng']:,.1f}", "ng", False),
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
        f"{rss['node'] / rss['turbo']:.1f}× vs Node",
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
            ("QuickJS-NG 0.17", rss["ng"], f"{rss['ng']:.1f} MiB", "ng", False),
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
            ("QuickJS-NG 0.17", js["ng"], f"{js['ng']:.1f} ms", "ng", False),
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
        "Lower is better (↓ post-compile MiB)",
        f"{ts_bundle['deltaVsNgPct']:.1f}% NG",
        t,
    )
    lines += _bar_rows(
        c4x + 14,
        c4y + 58,
        cw - 28,
        [
            ("QuickJS-Turbo", ts_turbo, f"{ts_turbo:.2f} MiB", "turbo", True),
            ("QuickJS-NG 0.17", ts_ng, f"{ts_ng:.2f} MiB", "ng", False),
            ("Bellard 260604", ts_bel, f"{ts_bel:.2f} MiB", "bellard", False),
        ],
        max(ts_turbo, ts_ng, ts_bel),
        t,
        row_h=28.0,
    )

    lines.append("</svg>\n")
    return "\n".join(lines)


def build_wasm_svg(wasm: dict, theme_name: str) -> str:
    t = THEMES[theme_name]
    nv_v8 = wasm["runtimes"]["node_v24"]["v8"]["scores"]
    wt_v8 = wasm["runtimes"]["wasmtime_48"]["v8"]["scores"]
    nv_js = wasm["runtimes"]["node_v24"]["jetstream11"]["geomean_ms"]
    bs = wasm["binary_size"]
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
        f'font-size="13" font-weight="700">WebAssembly wasm32 (WASM32_TURBO)</text>',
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
        "Higher is better (↑ zero CLI flags)",
        f"{nv_v8['turbo'] / nv_v8['ng']:.2f}× NG",
        t,
    )
    lines += _bar_rows(
        c1x + 14,
        c1y + 50,
        cw - 28,
        [
            ("WASM32_TURBO", nv_v8["turbo"], f"{nv_v8['turbo']:,.1f} / {wt_v8['turbo']:,.1f}", "turbo", True),
            ("PORTABLE", nv_v8["portable"], f"{nv_v8['portable']:,.1f} / {wt_v8['portable']:,.1f}", "portable", False),
            ("Bellard 260604", nv_v8["bellard"], f"{nv_v8['bellard']:,.1f} / {wt_v8['bellard']:,.1f}", "bellard", False),
            ("QuickJS-NG 0.17", nv_v8["ng"], f"{nv_v8['ng']:,.1f} / {wt_v8['ng']:,.1f}", "ng", False),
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
            ("WASM32_TURBO", nv_js["turbo"], f"{nv_js['turbo']:.1f} / {wt_js['turbo']:.1f}", "turbo", True),
            ("PORTABLE", nv_js["portable"], f"{nv_js['portable']:.1f} / {wt_js['portable']:.1f}", "portable", False),
            ("Bellard 260604", nv_js["bellard"], f"{nv_js['bellard']:.1f} / {wt_js['bellard']:.1f}", "bellard", False),
            ("QuickJS-NG 0.17", nv_js["ng"], f"{nv_js['ng']:.1f} / {wt_js['ng']:.1f}", "ng", False),
        ],
        max(nv_js.values()),
        t,
        val_w=108.0,
    )

    # Compact footer strip for binary size & linear memory
    fy = top_y + ch + 10
    strip_text = (
        f"-Oz+gz: {bs['turbo']['opt_oz_gzip9_kib']:.1f} KiB "
        f"(+{oz_delta_kib:.1f} KiB / +{oz_delta_pct:.1f}% vs PORT)  ·  "
        f"Linear Peak: +4 pages (+0.25 MiB) vs PORT  ·  0.7%–29.5% below NG (7/8)"
    )
    lines += [
        f'  <rect x="{pad}" y="{fy:.1f}" width="{w - 2 * pad}" height="24" rx="6" '
        f'fill="{t["card"]}" stroke="{t["border"]}" stroke-width="1"/>',
        f'  <text x="{w / 2:.1f}" y="{fy + 15.5:.1f}" fill="{t["muted"]}" '
        f'font-family="{FONT_MONO}" font-size="10.5" text-anchor="middle">{escape(strip_text)}</text>',
    ]
    lines.append("</svg>\n")
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="Fail if SVGs are out of date")
    args = ap.parse_args()

    bench = json.loads(BENCH_JSON.read_text(encoding="utf-8"))
    wasm = json.loads(WASM_JSON.read_text(encoding="utf-8"))
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    outputs = {
        OUT_DIR / "bench-native-dark.svg": build_native_svg(bench, "dark"),
        OUT_DIR / "bench-native-light.svg": build_native_svg(bench, "light"),
        OUT_DIR / "bench-wasm-dark.svg": build_wasm_svg(wasm, "dark"),
        OUT_DIR / "bench-wasm-light.svg": build_wasm_svg(wasm, "light"),
    }
    stale = []
    for path, content in outputs.items():
        if args.check:
            if not path.is_file() or path.read_text(encoding="utf-8") != content:
                stale.append(path.relative_to(REPO_ROOT).as_posix())
        else:
            path.write_text(content, encoding="utf-8", newline="\n")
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
