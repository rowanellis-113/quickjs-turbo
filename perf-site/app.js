const HERO_CMD_MODES = [
  { id: "docker", label: "Docker" },
  { id: "nojit", label: "--no-jit" },
  { id: "debug", label: "Debug" },
  { id: "sdk", label: "SDK" },
];

const SDK_DOWNLOAD_TARGETS = [
  { id: "linux-x86_64", title: "Linux x86-64 (glibc)", ext: ".tar.gz", filename: (tag) => `quickjs-turbo-${tag}-linux-x86_64-sdk.tar.gz` },
  { id: "linux-aarch64", title: "Linux ARM64 (glibc)", ext: ".tar.gz", filename: (tag) => `quickjs-turbo-${tag}-linux-aarch64-sdk.tar.gz` },
  { id: "linux-x86_64-musl", title: "Linux x86-64 (musl)", ext: ".tar.gz", filename: (tag) => `quickjs-turbo-${tag}-linux-x86_64-musl-sdk.tar.gz` },
  { id: "linux-aarch64-musl", title: "Linux ARM64 (musl)", ext: ".tar.gz", filename: (tag) => `quickjs-turbo-${tag}-linux-aarch64-musl-sdk.tar.gz` },
  { id: "macos-arm64", title: "macOS Apple Silicon", ext: ".tar.gz", filename: (tag) => `quickjs-turbo-${tag}-macos-arm64-sdk.tar.gz` },
  { id: "macos-x86_64", title: "macOS Intel", ext: ".tar.gz", filename: (tag) => `quickjs-turbo-${tag}-macos-x86_64-sdk.tar.gz` },
  { id: "windows-msvc-mt", title: "Windows x64 (/MT)", ext: ".zip", filename: (tag) => `quickjs-turbo-${tag}-windows-x86_64-msvc-mt-sdk.zip` },
  { id: "windows-msvc-md", title: "Windows x64 (/MD)", ext: ".zip", filename: (tag) => `quickjs-turbo-${tag}-windows-x86_64-msvc-md-sdk.zip` },
  { id: "windows-mingw", title: "Windows x64 (MinGW)", ext: ".zip", filename: (tag) => `quickjs-turbo-${tag}-windows-x86_64-mingw-sdk.zip` },
  { id: "android-ndk", title: "Android NDK", ext: ".tar.gz", filename: (tag) => `quickjs-turbo-${tag}-android-ndk-sdk.tar.gz` },
];

const QUICKSTART_SNIPPETS = [
  {
    id: "cmake",
    label: "CMake + SDK",
    lang: "cmake",
    filename: "CMakeLists.txt",
    code: `# Point CMAKE_PREFIX_PATH at the unpacked QuickJS-Turbo SDK.
find_package(quickjs-turbo CONFIG REQUIRED)
# Or vendor the repository and use:
# add_subdirectory(vendor/quickjs-turbo/vm)

target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)`,
  },
  {
    id: "capi",
    label: "C API + --no-jit",
    lang: "c",
    filename: "embed.c",
    code: `#include "quickjs.h"
#include "quickjs-turbo.h"

int main(void) {
    /* Optional: disable JIT per process or per runtime without rebuilding */
    /* QJS_SetTurboDefaults(QJS_TURBO_OPT_JIT_OFF); */
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return 1;
    JS_SetMemoryLimit(rt, 16 * 1024 * 1024);

    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    const char src[] = "6 * 7";
    JSValue result = JS_Eval(ctx, src, sizeof(src) - 1, "app.js", JS_EVAL_TYPE_GLOBAL);
    int failed = JS_IsException(result);
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return failed;
}`,
  },
  {
    id: "docker",
    label: "Docker",
    lang: "sh",
    filename: "run-docker.sh",
    code: `# Run local JS / ES module files via multi-arch GHCR image (amd64 + arm64)
docker run --rm -v "\${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -v "\${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo --no-jit app.js

# Built-in Chrome DevTools debugger (loopback-only -> open chrome://inspect)
docker run --rm -p 127.0.0.1:9229:9229 -v "\${PWD}:/work" \\
  ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js`,
  },
  {
    id: "build",
    label: "Build",
    lang: "sh",
    filename: "build.sh",
    code: `# Configure and build native backend automatically (AUTO)
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/release --parallel

# Omit native JIT at compile time (strict W^X hosts):
# add -DQJS_BASELINE_JIT=OFF`,
  },
  {
    id: "wasm",
    label: "WASM32",
    lang: "sh",
    filename: "build-wasi.sh",
    code: `# WASI Release build (AUTO selects WASM32_TURBO)
cmake -S . -B build/wasi -G Ninja \\
  -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" \\
  -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel

# Standalone Wasmtime runs Tier-0 under AUTO; bind a Layer 2 host compiler
# via QJS_WasmJitBindHost or force Layer 1 with QJS_WASM_JIT=1.`,
  },
  {
    id: "bench",
    label: "Reproduce",
    lang: "sh",
    filename: "reproduce-bench.sh",
    code: `# One-command Docker benchmark (V8-v7, Micro 56, JetStream & 100 npm offline)
docker run --rm --cpuset-cpus=2 -v "\${PWD}:/src" -v qjs-bench-cache:/cache \\
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite micro56 --mode native --ng-src /src

# Or run natively on Linux / macOS / Windows:
python3 vm/tools/common/bench/bootstrap.py --suite v8,micro56,jetstream --mode native --ng-src .`,
  },
];

const NATIVE_ORDER = [
  "macos-arm64",
  "linux-x86_64",
  "win64-mingw",
  "win64-msvc",
  "android-x86_64",
  "macos-x86_64",
  "linux-arm64",
  "android-arm64",
];

const WASI_ORDER = ["wasm-wasmtime", "wasm-node"];

const TARGET_SHORT = {
  "linux-x86_64": "Linux x64",
  "linux-arm64": "Linux ARM64",
  "macos-arm64": "macOS M1",
  "macos-x86_64": "macOS x64",
  "win64-msvc": "Win MSVC",
  "win64-mingw": "Win MinGW",
  "android-x86_64": "Android x64",
  "android-arm64": "Android ARM64",
  "wasm-wasmtime": "Wasmtime 48",
  "wasm-node": "Node.js 24 WASI",
};

const PLATFORM_SHORT_LABELS = {
  "linux-x86_64": "Linux x86-64",
  "linux-aarch64": "Linux ARM64",
  "android-arm64": "Android arm64",
  "win64-msvc": "Win64 MSVC",
  "win64-mingw": "Win64 MinGW",
  "macos-x86_64": "macOS x86-64",
  "macos-arm64": "macOS ARM64",
  "wasm32-wasi": "WASM32 (WASI)",
};

const ENGINE_NAMES = {
  turbo: "Default",
  nojit: "JIT off",
  ng: "NG 0.18.0",
  bellard: "Bellard",
  portable: "Turbo Portable",
};

const CALL_CASE_NAMES = {
  js_loop_closure_leaf: "JS loop (excluded)",
  closure_leaf: "Captured add",
  leaf_floor: "Leaf",
  prop_getter_thunk: "Property getter",
  reactive_thunk: "Reactive thunk",
  mount_component: "Mount component",
};

let DATA = null;
let WORKLOADS = null;
let RW_DATA = null;

let activeSuiteKey = "linux-x86_64";
let activeCaseMetric = "v8";
let activeCasePeer = "ng";
let activeCaseSort = "default";
let activePkgHost = "linux-x86_64";
let activePkgPeer = "ng";
let activePkgCat = "";
let activePkgSort = "ratio-desc";
let activePkgQuery = "";
let activeModeTarget = "linux";

let selectedHeroMetric = "v8v7";
let selectedPlatform = "linux-x86_64";
let selectedPeer = "node";
let selectedRwPeer = "ng";
let selectedRwCategory = "all";
let rwSearch = "";
let rwSort = "vs_ng";
let selectedVersionIdx = 0;
let selectedQs = "cmake";
let selectedHeroCmd = "docker";
let selectedSdkTarget = "linux-x86_64";
let LIVE_RELEASE = null;

const REPO = "https://github.com/rowanellis-113/quickjs-turbo";

function escapeHtml(text) {
  return String(text)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;");
}

function modeNumber(value, digits = 1) {
  return value.toLocaleString("en-US", {
    minimumFractionDigits: digits,
    maximumFractionDigits: digits,
  });
}

function formatRatio(val) {
  if (val == null || !Number.isFinite(val)) return "—";
  const precision = Math.abs(val - 1) < 0.01 ? 3 : 2;
  return `${val.toFixed(precision)}×`;
}

function suiteReport(row) {
  const path = DATA.releaseComparison.report.replace(/[^/]+$/, row.report);
  return `${REPO}/blob/${DATA.sourceRef}/${path}`;
}

function numericTable(title, columns, rows) {
  const headers = columns.map((label) => `<th scope="col" class="num">${label}</th>`).join("");
  const body = rows
    .map(
      ([label, ...cells]) =>
        `<tr><th scope="row">${label}</th>${cells.map((v) => `<td class="num">${v}</td>`).join("")}</tr>`,
    )
    .join("");
  return `<table><thead><tr><th scope="col">${title}</th>${headers}</tr></thead><tbody>${body}</tbody></table>`;
}

/* Theme */
function getTheme() {
  return document.documentElement.getAttribute("data-theme") === "light" ? "light" : "dark";
}

function setTheme(theme) {
  document.documentElement.setAttribute("data-theme", theme);
  localStorage.setItem("qjs-turbo-theme", theme);
  updateThemeButton();
}

function updateThemeButton() {
  const btn = document.getElementById("theme-toggle");
  if (!btn) return;
  const light = getTheme() === "light";
  btn.textContent = light ? "☾ Dark" : "☀ Light";
  btn.setAttribute("aria-label", light ? "Switch to dark theme" : "Switch to light theme");
}

/* URL state sync */
function syncUrlState() {
  if (typeof window === "undefined" || !window.history?.replaceState || !window.location?.href) return;
  try {
    const url = new URL(window.location.href);
    url.searchParams.set("target", activeSuiteKey);
    url.searchParams.set("suite", activeCaseMetric);
    url.searchParams.set("peer", activeCasePeer);
    window.history.replaceState(null, "", url);
  } catch {
    // Ignore on file:// or restricted origins
  }
}

function readInitialUrlState() {
  if (typeof window === "undefined" || !window.location?.search) return;
  try {
    const params = new URLSearchParams(window.location.search);
    const t = params.get("target");
    if (t && DATA.releaseSuite[t]) activeSuiteKey = t;
    const s = params.get("suite");
    if (s && ["v8", "micro", "jet", "calls"].includes(s)) activeCaseMetric = s;
    const p = params.get("peer");
    if (p && ENGINE_NAMES[p]) activeCasePeer = p;
  } catch {
    // Ignore invalid query strings
  }
}

/* 1. Hero 10-Target Executive Matrix */
function renderOverviewMatrix() {
  const el = document.getElementById("overview-matrix");
  if (!el) return;
  const ordered = [...NATIVE_ORDER, ...WASI_ORDER].filter((k) => DATA.releaseSuite[k]);
  const maxRatio = Math.max(
    4.2,
    ...ordered.map((k) => DATA.releaseSuite[k].engines.turbo.score / DATA.releaseSuite[k].engines.ng.score),
  );
  const refPct = (1 / maxRatio) * 100;

  const renderGroup = (title, keys) => {
    const rows = keys
      .filter((k) => DATA.releaseSuite[k])
      .map((key) => {
        const row = DATA.releaseSuite[key];
        const { turbo, nojit, ng } = row.engines;
        const rJit = turbo.score / ng.score;
        const rOff = nojit.score / ng.score;
        const active = key === activeSuiteKey;
        return `<button type="button" class="ov-row${active ? " active" : ""}" data-ov-target="${key}">
          <span class="ov-name">${escapeHtml(row.label)}<span class="ov-sub">${escapeHtml(row.host)}</span></span>
          <span class="ov-bars" aria-hidden="true">
            <span class="ov-ref-line" style="left:${refPct.toFixed(1)}%"></span>
            <span class="ov-track"><span class="ov-fill-jit" style="display:block;width:${((rJit / maxRatio) * 100).toFixed(1)}%"></span></span>
            <span class="ov-track"><span class="ov-fill-off" style="display:block;width:${((rOff / maxRatio) * 100).toFixed(1)}%"></span></span>
          </span>
          <span class="ov-ratios"><strong>${rJit.toFixed(2)}×</strong><span>${rOff.toFixed(2)}× off</span></span>
        </button>`;
      })
      .join("");
    return `<div class="overview-group-title">${title}</div>${rows}`;
  };

  el.innerHTML =
    renderGroup("Native backends · 8 targets (V8-v7 speedup vs QuickJS-NG)", NATIVE_ORDER) +
    renderGroup("WebAssembly · WASM32_TURBO (Wasmtime AUTO Tier-0 · Node.js 24 Layer 2)", WASI_ORDER);

  const reportLink = document.getElementById("overview-report-link");
  if (reportLink && DATA.releaseSuite["linux-x86_64"]) {
    reportLink.href = suiteReport(DATA.releaseSuite["linux-x86_64"]);
  }
}

/* 2. Target Pills & Live turbo.6 Benchmark Stage */
function renderTargetPills() {
  const bar = document.getElementById("target-pills");
  if (!bar) return;
  const pill = (key, isWasi) => {
    const active = key === activeSuiteKey;
    return `<button type="button" role="tab" aria-selected="${active}" data-pill-target="${key}"
      class="target-pill${isWasi ? " wasi-pill" : ""}${active ? " active" : ""}">${escapeHtml(TARGET_SHORT[key] || DATA.releaseSuite[key].label)}</button>`;
  };
  bar.innerHTML =
    `<span class="pill-sep">Native</span>` +
    NATIVE_ORDER.filter((k) => DATA.releaseSuite[k]).map((k) => pill(k, false)).join("") +
    `<span class="pill-sep">WASI</span>` +
    WASI_ORDER.filter((k) => DATA.releaseSuite[k]).map((k) => pill(k, true)).join("");
}

function modeChart(rows, labels, field, title, caption, digits = 1) {
  const max = Math.max(...Object.values(rows).map((row) => row[field] || 0));
  const bars = Object.entries(rows)
    .filter(([, row]) => row[field] != null)
    .map(([key, row]) => {
      const n = row[field];
      const color = { turbo: "default", nojit: "off" }[key] || key;
      return `<div class="mode-row mode-${color}">
        <span>${labels[key]}</span>
        <span class="mode-track" aria-hidden="true"><span style="width:${max ? (100 * n) / max : 0}%"></span></span>
        <b class="mono">${modeNumber(n, digits)}</b>
      </div>`;
    })
    .join("");
  return `<div class="mode-chart"><h3>${title}</h3>${bars}<p>${caption}</p></div>`;
}

function buildLiveScatterSvg(engines, labels, wasm) {
  const pts = Object.entries(engines)
    .map(([id, e]) => ({
      id,
      label: labels[id],
      score: e.score,
      xVal: wasm ? e.micro : e.peakMiB,
    }))
    .filter((p) => p.score != null && p.xVal != null);

  const w = 420;
  const h = 236;
  const padL = 48;
  const padR = 24;
  const padT = 22;
  const padB = 34;
  const xs = pts.map((p) => p.xVal);
  const ys = pts.map((p) => p.score);
  const minX = Math.min(...xs) * 0.88;
  const maxX = Math.max(...xs) * 1.1;
  const minY = Math.min(...ys) * 0.72;
  const maxY = Math.max(...ys) * 1.12;
  const xOf = (v) => padL + ((v - minX) / Math.max(1e-6, maxX - minX)) * (w - padL - padR);
  const yOf = (v) => h - padB - ((v - minY) / Math.max(1e-6, maxY - minY)) * (h - padT - padB);

  const colors = {
    turbo: "var(--accent)",
    nojit: "var(--cyan)",
    ng: "var(--bar-peer)",
    bellard: "var(--bar-bellard)",
    portable: "var(--violet)",
  };

  const yTicks = [minY, (minY + maxY) / 2, maxY];
  const grid = yTicks
    .map((t) => {
      const y = yOf(t);
      return `<line x1="${padL}" y1="${y.toFixed(1)}" x2="${w - padR}" y2="${y.toFixed(1)}" stroke="var(--chart-grid)" />
        <text x="${padL - 7}" y="${(y + 3.5).toFixed(1)}" text-anchor="end" fill="var(--text-dim)" font-size="10" font-family="var(--font-mono)">${Math.round(t).toLocaleString("en-US")}</text>`;
    })
    .join("");

  const xTicks = [minX, (minX + maxX) / 2, maxX];
  const xAxis = xTicks
    .map((t) => {
      const x = xOf(t);
      return `<text x="${x.toFixed(1)}" y="${h - 14}" text-anchor="middle" fill="var(--text-dim)" font-size="10" font-family="var(--font-mono)">${t.toFixed(wasm ? 0 : 0)}${wasm ? " ns" : " MiB"}</text>`;
    })
    .join("");

  const turboPt = pts.find((p) => p.id === "turbo");
  const offPt = pts.find((p) => p.id === "nojit");
  const connector =
    turboPt && offPt
      ? `<line x1="${xOf(offPt.xVal).toFixed(1)}" y1="${yOf(offPt.score).toFixed(1)}" x2="${xOf(turboPt.xVal).toFixed(1)}" y2="${yOf(turboPt.score).toFixed(1)}" stroke="var(--accent)" stroke-width="1.5" stroke-dasharray="3 3" stroke-opacity="0.7" />`
      : "";

  const circles = pts
    .map((p) => {
      const cx = xOf(p.xVal);
      const cy = yOf(p.score);
      const isTurbo = p.id === "turbo";
      const anchor = cx > w * 0.68 ? "end" : "start";
      const dx = anchor === "end" ? -10 : 10;
      return `<g>
        ${isTurbo ? `<circle cx="${cx.toFixed(1)}" cy="${cy.toFixed(1)}" r="13" fill="var(--accent-soft)" />` : ""}
        <circle cx="${cx.toFixed(1)}" cy="${cy.toFixed(1)}" r="${isTurbo ? 6.5 : 5}" fill="${colors[p.id] || "var(--bar-peer)"}" stroke="var(--bg-card)" stroke-width="2" />
        <text x="${(cx + dx).toFixed(1)}" y="${(cy + (isTurbo ? -4 : 3.5)).toFixed(1)}" text-anchor="${anchor}" fill="${isTurbo ? "var(--accent-bright)" : "var(--text-muted)"}" font-size="10.5" font-weight="${isTurbo ? 700 : 500}" font-family="var(--font-mono)">${escapeHtml(p.label)}</text>
      </g>`;
    })
    .join("");

  return `<div class="scatter-box">
    <div>
      <div class="scatter-title">${wasm ? "V8-v7 ↑ vs Micro 56 ↓" : "V8-v7 ↑ vs Peak RSS ↓"}</div>
      <div class="scatter-sub">${wasm ? "Upper-left is faster" : "Upper-left is faster with lower memory"}</div>
    </div>
    <svg class="scatter-svg" viewBox="0 0 ${w} ${h}" role="img" aria-label="Performance scatter plot">
      ${grid}
      <line x1="${padL}" y1="${padT}" x2="${padL}" y2="${h - padB}" stroke="var(--border-strong)" />
      <line x1="${padL}" y1="${h - padB}" x2="${w - padR}" y2="${h - padB}" stroke="var(--border-strong)" />
      ${xAxis}
      ${connector}
      ${circles}
    </svg>
  </div>`;
}

function renderSuite(key) {
  const row = DATA.releaseSuite[key];
  const { engines } = row;
  const { turbo, nojit, ng } = engines;
  const wasm = key.startsWith("wasm-");
  const labels = {
    turbo: { "wasm-wasmtime": "AUTO (Tier-0)", "wasm-node": "Layer 2" }[key] || "TJIT + RJIT",
    nojit: "JIT off",
    ng: `NG ${DATA.upstream.version}`,
    bellard: "Bellard QuickJS",
    portable: "Turbo Portable",
  };
  const notes = {
    "wasm-wasmtime": "Without a host compiler bridge, both modes run Tier-0. See the receipt below for host RSS.",
    "wasm-node": "Node.js hosts the WASI guest. Layer 2 cut Micro 56 time (1.30×), but added compile time on short packages.",
    "win64-msvc": "NG completed 16 of 17 JetStream cases. Bellard used MinGW on the same host.",
  };
  const note =
    notes[key] ||
    (key.startsWith("android-")
      ? "Static Bionic binaries ran on Linux hosts. Peak RSS covers the full process."
      : "Default and JIT off run the same binary. Peak RSS covers the whole process during V8-v7.");

  const ratio = turbo.score / nojit.score;
  const scoreChart = modeChart(
    engines,
    labels,
    "score",
    "Median V8-v7 score ↑",
    `<strong>${formatRatio(ratio)}</strong> vs JIT off · ${(turbo.score / ng.score).toFixed(2)}× vs NG`,
  );
  const delta = turbo.peakMiB != null ? turbo.peakMiB - nojit.peakMiB : null;
  const secondaryChart = wasm
    ? modeChart(
        engines,
        labels,
        "micro",
        "Micro 56 · ns/op ↓",
        `<strong>${(nojit.micro / turbo.micro).toFixed(2)}×</strong> throughput vs JIT off · ${(ng.micro / turbo.micro).toFixed(2)}× vs NG`,
        2,
      )
    : modeChart(
        engines,
        labels,
        "peakMiB",
        "Peak RSS · MiB ↓",
        `<strong>${delta > 0 ? "+" : ""}${modeNumber(delta)} MiB</strong> over JIT off`,
      );

  const metrics = [
    ["Micro 56 · ns/op ↓", "micro"],
    [`JetStream-${wasm ? 11 : 17} · ms ↓`, "jet"],
  ];
  if (turbo.packages) metrics.push(["100 npm packages · ms ↓", "npm"], ["Valid timings", "packages"]);
  const tableRows = Object.entries(engines)
    .map(([id, values]) => {
      const cells = metrics
        .map(([, field]) => {
          const v = values[field];
          const text = v == null ? "—" : field === "packages" ? `${v}/100` : v.toFixed(2);
          return `<td class="num">${text}</td>`;
        })
        .join("");
      return `<tr><th scope="row">${labels[id]}</th>${cells}</tr>`;
    })
    .join("");

  const kpis = [
    { val: `${(turbo.score / ng.score).toFixed(2)}×`, title: "V8-v7 vs NG", sub: `${modeNumber(turbo.score)} vs ${modeNumber(ng.score)}` },
    { val: `${(ng.micro / turbo.micro).toFixed(2)}×`, title: "Micro 56 vs NG", sub: `${turbo.micro.toFixed(2)} ns/op` },
    {
      val: ng.jet ? `${(ng.jet / turbo.jet).toFixed(2)}×` : `${(nojit.jet / turbo.jet).toFixed(2)}×`,
      title: ng.jet ? `JetStream-${wasm ? 11 : 17} vs NG` : "JetStream-17 vs off",
      sub: `${turbo.jet.toFixed(2)} ms`,
    },
    turbo.packages
      ? { val: row.wins, title: "npm100 wins vs NG", sub: `${turbo.npm.toFixed(2)} ms geomean` }
      : { val: `${delta > 0 ? "+" : ""}${modeNumber(delta)} MiB`, title: "JIT Peak RSS Δ", sub: `${modeNumber(turbo.peakMiB)} vs ${modeNumber(nojit.peakMiB)} MiB` },
  ]
    .map(
      (k) => `<div class="kpi-card">
        <div class="kpi-value accent">${k.val}</div>
        <div class="kpi-title">${k.title}</div>
        <div class="kpi-label mono">${k.sub}</div>
      </div>`,
    )
    .join("");

  document.getElementById("suite-build").textContent = `${DATA.latestVersion} · ${row.commit.slice(0, 8)} · ${DATA.updatedAt}`;
  document.getElementById("suite-host").textContent = `${row.label} · ${row.host} · ${wasm ? 3 : 4} V8-v7 runs per mode`;
  document.getElementById("suite-report").href = suiteReport(row);
  document.getElementById("suite-results").innerHTML = `
    <div class="lab-grid">
      ${buildLiveScatterSvg(engines, labels, wasm)}
      <div>
        <div class="mode-charts">${scoreChart}${secondaryChart}</div>
        <div class="kpi-strip">${kpis}</div>
      </div>
    </div>
    <div class="mode-note"><span>${escapeHtml(note)}</span><code>qjs --no-jit</code></div>
    <div class="table-wrap" style="margin-top: 12px">
      <table>
        <thead><tr><th scope="col">Engine</th>${metrics.map(([name]) => `<th class="num" scope="col">${name}</th>`).join("")}</tr></thead>
        <tbody>${tableRows}</tbody>
      </table>
    </div>`;
}

/* 3. Per-Workload Case Explorer */
function renderTargetCases(key, metric, peer) {
  const source = DATA.releaseSuite[key];
  const cases = WORKLOADS.targets[key];
  const engines = Object.keys(source.engines);
  const tabs = {
    v8: "V8-v7",
    micro: "Micro 56",
    jet: key.startsWith("wasm-") ? "JetStream-11" : "JetStream-17",
    calls: "C → JS",
  };
  const supported = Object.keys(tabs).filter((k) => Object.keys(cases[k]).length);
  if (!supported.includes(metric)) metric = "v8";
  activeCaseMetric = metric;

  const table = cases[metric];
  const peers = engines.filter((id, i) => i && Object.values(table).some((v) => v[i] != null));
  if (!peers.includes(peer)) peer = peers.includes("ng") ? "ng" : "nojit";
  activeCasePeer = peer;

  const select = document.getElementById("case-peer");
  select.innerHTML = peers.map((id) => `<option value="${id}">${ENGINE_NAMES[id]}</option>`).join("");
  select.value = peer;

  const buttons = document.getElementById("case-tabs");
  buttons.dataset.current = metric;
  buttons.innerHTML = supported
    .map(
      (k) =>
        `<button type="button" role="tab" data-metric="${k}" aria-selected="${k === metric}" aria-pressed="${k === metric}"
          class="seg-btn ${k === metric ? "active" : ""}">${tabs[k]}</button>`,
    )
    .join("");

  const index = engines.indexOf(peer);
  const unit = { v8: "score ↑", jet: "ms ↓", micro: "ns/op ↓", calls: "ns/call ↓" }[metric];
  const decimals = metric === "v8" ? 1 : metric === "micro" ? 3 : 2;
  let entries = Object.entries(table).map(([name, values]) => {
    const a = values[0];
    const b = values[index];
    const ratio = a && b ? (metric === "v8" ? a / b : b / a) : null;
    return { name, a, b, ratio };
  });

  if (activeCaseSort === "ratio-desc") {
    entries = [...entries].sort((x, y) => (y.ratio ?? -1) - (x.ratio ?? -1));
  } else if (activeCaseSort === "ratio-asc") {
    entries = [...entries].sort((x, y) => (x.ratio ?? 999) - (y.ratio ?? 999));
  }

  const max = Math.max(...entries.flatMap((e) => [e.a || 0, e.b || 0]));
  const fmt = (n) => (n == null ? "—" : modeNumber(n, decimals));
  const rows = entries.map(({ name, a, b, ratio }) => {
    const bar = (n, kind) =>
      `<div class="dual-track"><div class="dual-fill-${kind}" style="width:${max ? (100 * n) / max : 0}%"></div></div>`;
    const bars = b == null ? "" : `<div class="speedup-dual">${bar(a, "turbo")}${bar(b, "base")}</div>`;
    const badge =
      ratio != null
        ? `<span class="speedup-ratio ${ratio < 1 ? "below" : ""}">${ratio.toFixed(2)}×</span>`
        : "—";
    return [escapeHtml(CALL_CASE_NAMES[name] || name), bars, fmt(a), fmt(b), badge];
  });

  let note = `${source.host} · ${source.commit.slice(0, 8)}`;
  if (metric === "calls") note += ` · ${cases.blocks} blocks. Five-call geomean excludes the pure JS loop.`;
  if (metric === "jet" && key === "win64-msvc" && peer === "ng") note += " · NG hit its stack limit on prettier-wtb.";
  if (key.startsWith("android-")) note += " · Static Bionic on Linux host";

  document.getElementById("case-source").href = suiteReport(source);
  document.getElementById("case-results").innerHTML =
    `<div class="table-wrap" tabindex="0" aria-label="Workload comparison">${numericTable(
      `${tabs[metric]} · ${unit}`,
      ["", '<span class="accent">Default</span>', ENGINE_NAMES[peer], "Ratio"],
      rows,
    )}</div><p class="suite-footnote">${escapeHtml(note)}</p>`;
}

/* 4. Separate Same-Binary Session Receipt (#mode-study) */
function renderReleaseComparison(target) {
  const release = DATA.releaseComparison;
  const rows = release[target];
  const isWasm = target === "wasm";
  const ng = `NG ${release.ngVersion}`;
  const labels = {
    default: isWasm ? "AUTO (Tier-0)" : "TJIT + RJIT",
    off: "JIT off",
    ng,
  };
  const ratio = rows.default.score / rows.off.score;
  const delta = rows.default.peakMiB - rows.off.peakMiB;
  const flag = isWasm ? "QJS_WASM_JIT=0" : "QJS_BASELINE_JIT=0";
  const note = isWasm
    ? "Standalone Wasmtime runs Tier-0 under AUTO. Peak RSS includes the Wasmtime host."
    : "Both runs execute the same binary. Peak RSS covers the entire process during V8-v7.";

  const scoreChart = modeChart(
    rows,
    labels,
    "score",
    "Median V8-v7 score ↑",
    `<strong>${formatRatio(ratio)}</strong> vs JIT off · ${(rows.default.score / rows.ng.score).toFixed(2)}× vs ${ng}`,
  );
  const rssChart = modeChart(
    rows,
    labels,
    "peakMiB",
    "Peak RSS · MiB ↓",
    `<strong>${delta > 0 ? "+" : ""}${modeNumber(delta)} MiB</strong> vs JIT off`,
  );

  let extra = "";
  if (!isWasm && release.calls) {
    const callRows = [
      ["Leaf", release.calls.leaf],
      ["Captured add", release.calls.captured],
      ["Reactive thunk", release.calls.reactive],
      ["Property getter", release.calls.getter],
      ["Mount component", release.calls.mount],
      ["<strong>Five C → JS geomean</strong>", release.calls.aggregate],
    ].map(([name, [d, o, s]]) => [name, d.toFixed(2), o.toFixed(2), s.toFixed(2), `${(s / d).toFixed(2)}×`]);
    extra = `<div class="table-wrap" style="margin-top:12px">${numericTable(
      "Linux C → JS · 32 blocks (ns/call ↓)",
      ["Default", "JIT off", ng, "vs NG"],
      callRows,
    )}</div>`;
  }

  document.getElementById("release-build").textContent = `${release.version} · ${release.commit.slice(0, 8)} · ${release.date}`;
  document.getElementById("release-report").href = `${REPO}/blob/${DATA.sourceRef}/${release.report}`;
  const linuxBtn = document.getElementById("release-linux");
  const wasmBtn = document.getElementById("release-wasm");
  linuxBtn.classList?.toggle("active", !isWasm);
  wasmBtn.classList?.toggle("active", isWasm);
  linuxBtn.setAttribute("aria-pressed", String(!isWasm));
  wasmBtn.setAttribute("aria-pressed", String(isWasm));
  document.getElementById("release-results").innerHTML = `
    <div class="mode-charts">${scoreChart}${rssChart}</div>
    <div class="mode-note"><span>${note}</span><code>${flag}</code></div>
    ${extra}`;
}

/* 5. WASI Visual Spotlight & Peak Memory Stacked Bars */
function renderReleaseTables() {
  const wasiRows = [];
  for (const key of WASI_ORDER) {
    const row = DATA.releaseSuite[key];
    for (const [id, engine] of Object.entries(row.engines)) {
      const mode = id === "turbo" ? (key === "wasm-node" ? "Layer 2" : "AUTO (Tier-0)") : ENGINE_NAMES[id];
      wasiRows.push([
        `${row.label.replace("WASI · ", "")} · ${mode}`,
        modeNumber(engine.score),
        engine.micro.toFixed(2),
        engine.jet.toFixed(2),
        engine.npm.toFixed(2),
      ]);
    }
  }
  document.getElementById("current-wasi").innerHTML = numericTable(
    "Host · mode",
    ["V8-v7 ↑", "Micro 56 ns/op ↓", "JetStream-11 ms ↓", "Packages ms ↓"],
    wasiRows,
  );

  // Visual WASI 4-suite comparison
  const wt = DATA.releaseSuite["wasm-wasmtime"].engines;
  const nv = DATA.releaseSuite["wasm-node"].engines;
  const wasiMetrics = [
    { name: "V8-v7 speedup vs NG ↑", wt: wt.turbo.score / wt.ng.score, nv: nv.turbo.score / nv.ng.score, nvOff: nv.nojit.score / nv.ng.score },
    { name: "Micro 56 speedup vs NG ↑", wt: wt.ng.micro / wt.turbo.micro, nv: nv.ng.micro / nv.turbo.micro, nvOff: nv.ng.micro / nv.nojit.micro },
    { name: "JetStream-11 speedup vs NG ↑", wt: wt.ng.jet / wt.turbo.jet, nv: nv.ng.jet / nv.turbo.jet, nvOff: nv.ng.jet / nv.nojit.jet },
    { name: "100 npm packages speedup vs NG ↑", wt: wt.ng.npm / wt.turbo.npm, nv: nv.ng.npm / nv.turbo.npm, nvOff: nv.ng.npm / nv.nojit.npm },
  ];
  const wMax = Math.max(1.8, ...wasiMetrics.flatMap((m) => [m.wt, m.nv, m.nvOff]));
  const wasiVisual = document.getElementById("wasi-visual");
  if (wasiVisual) {
    wasiVisual.innerHTML =
      `<div class="panel-header compact">
        <div>
          <h3 class="panel-title">Speedup vs WASI QuickJS-NG 0.18.0</h3>
          <p class="panel-subtitle">Amber = Node 24 Layer 2 · Cyan = Node 24 JIT off · Slate = Wasmtime AUTO</p>
        </div>
      </div>` +
      wasiMetrics
        .map(
          (m) => `<div class="wasi-suite-block">
            <div class="wasi-suite-head"><span>${m.name}</span><span class="mono accent">Node L2 ${m.nv.toFixed(2)}×</span></div>
            <div class="mode-row mode-default"><span>Node L2</span><span class="mode-track"><span style="width:${((m.nv / wMax) * 100).toFixed(1)}%"></span></span><b class="mono">${m.nv.toFixed(2)}×</b></div>
            <div class="mode-row mode-off"><span>Node JIT off</span><span class="mode-track"><span style="width:${((m.nvOff / wMax) * 100).toFixed(1)}%"></span></span><b class="mono">${m.nvOff.toFixed(2)}×</b></div>
            <div class="mode-row mode-ng"><span>Wasmtime</span><span class="mode-track"><span style="width:${((m.wt / wMax) * 100).toFixed(1)}%"></span></span><b class="mono">${m.wt.toFixed(2)}×</b></div>
          </div>`,
        )
        .join("");
  }

  // Native Peak Memory Table + Stacked Bar Visual
  const nativeWithMem = NATIVE_ORDER.map((k) => DATA.releaseSuite[k]).filter((r) => r?.engines?.turbo?.peakMiB != null);
  const memRows = nativeWithMem.map(({ label, engines }) => {
    const d = engines.turbo.peakMiB - engines.nojit.peakMiB;
    return [
      label,
      ...["turbo", "nojit", "ng", "bellard"].map((id) => modeNumber(engines[id].peakMiB)),
      `${d > 0 ? "+" : ""}${modeNumber(d)}`,
    ];
  });
  document.getElementById("current-memory").innerHTML = numericTable(
    "Target · MiB ↓",
    ["Default", "JIT off", "NG", "Bellard", "JIT Δ"],
    memRows,
  );

  const maxMem = Math.max(...nativeWithMem.map((r) => r.engines.turbo.peakMiB)) * 1.05;
  const memVisual = document.getElementById("memory-visual");
  if (memVisual) {
    memVisual.innerHTML = nativeWithMem
      .map(({ label, engines }) => {
        const base = engines.nojit.peakMiB;
        const delta = Math.max(0, engines.turbo.peakMiB - base);
        return `<div class="mem-bar-row">
          <span>${escapeHtml(label)}</span>
          <span class="mem-stack-track" title="JIT off ${base.toFixed(1)} MiB + JIT ${delta.toFixed(1)} MiB = ${engines.turbo.peakMiB.toFixed(1)} MiB">
            <span class="mem-seg-base" style="width:${((base / maxMem) * 100).toFixed(1)}%"></span>
            <span class="mem-seg-delta" style="width:${((delta / maxMem) * 100).toFixed(1)}%"></span>
          </span>
          <span class="mem-delta-txt">+${delta.toFixed(1)} MiB</span>
        </div>`;
      })
      .join("");
  }
}

/* 6. Real-World 100 npm Packages Explorer (turbo.6 8 hosts) */
function buildRwDistSvg(packages, peer, highlight = "all") {
  const pts = packages.filter((p) => p[peer.ratioKey] != null && p[peer.ratioKey] > 0);
  const ratios = pts.map((p) => p[peer.ratioKey]).sort((a, b) => a - b);
  const minR = ratios[0] || 1;
  const maxR = ratios[ratios.length - 1] || 1;
  const midR = ratios[Math.floor(ratios.length / 2)] || 1;
  const lo = Math.min(0.65, minR * 0.92);
  const hi = Math.max(2.2, maxR * 1.08);
  const logLo = Math.log(lo);
  const logHi = Math.log(hi);

  const w = 520;
  const h = 152;
  const padL = 22;
  const padR = 22;
  const padT = 18;
  const padB = 30;
  const xOf = (r) => padL + ((Math.log(r) - logLo) / Math.max(1e-6, logHi - logLo)) * (w - padL - padR);
  const x1 = xOf(1);
  const xMid = xOf(midR);

  const ticks = [0.75, 1, 1.5, 2, 3, 4, 6].filter((t) => t >= lo && t <= hi);
  const grid = ticks
    .map(
      (t) => `<line x1="${xOf(t).toFixed(1)}" y1="${padT}" x2="${xOf(t).toFixed(1)}" y2="${h - padB}" stroke="var(--chart-grid)" ${t === 1 ? 'stroke-dasharray="3 3"' : ""} />
        <text x="${xOf(t).toFixed(1)}" y="${h - 10}" text-anchor="middle" fill="var(--text-dim)" font-size="10" font-family="var(--font-mono)">${t}×</text>`,
    )
    .join("");

  const dots = pts
    .map((p, idx) => {
      const r = p[peer.ratioKey];
      const cx = xOf(r);
      const cy = padT + 14 + ((idx * 37) % Math.max(20, h - padT - padB - 28));
      const matched = highlight === "all" || p.category === highlight;
      const fill = r >= 1 ? (matched ? "var(--accent)" : "var(--bar-peer)") : "var(--coral)";
      return `<circle cx="${cx.toFixed(1)}" cy="${cy.toFixed(1)}" r="${matched ? 3.8 : 2.5}" fill="${fill}" fill-opacity="${matched ? 0.88 : 0.3}">
        <title>${escapeHtml(p.name)}: ${r.toFixed(2)}× (${p.turbo_ms?.toFixed(2) ?? "—"} ms)</title></circle>`;
    })
    .join("");

  const svg = `<svg class="rw-dist-svg" viewBox="0 0 ${w} ${h}" role="img" aria-label="Package speedup distribution">
    ${grid}
    <line x1="${x1.toFixed(1)}" y1="${padT}" x2="${x1.toFixed(1)}" y2="${h - padB}" stroke="var(--text-dim)" stroke-width="1.2" stroke-dasharray="3 3" />
    <line x1="${xMid.toFixed(1)}" y1="${padT}" x2="${xMid.toFixed(1)}" y2="${h - padB}" stroke="var(--accent-bright)" stroke-width="1.5" />
    <text x="${xMid.toFixed(1)}" y="12" text-anchor="middle" fill="var(--accent-bright)" font-size="10" font-weight="700" font-family="var(--font-mono)">Median ${midR.toFixed(2)}×</text>
    ${dots}
  </svg>`;
  return { svg, minR, midR, maxR };
}

function renderHostPackageOverview() {
  const hostEntries = [...NATIVE_ORDER, ...WASI_ORDER]
    .filter((k) => DATA.releaseSuite[k]?.engines?.turbo?.packages)
    .map((k) => [k, DATA.releaseSuite[k]]);

  const body = hostEntries
    .map(([key, row]) => {
      const { turbo, nojit, ng } = row.engines;
      const [w, tot] = (row.wins || "0/100").split("/").map(Number);
      const pct = tot ? (100 * w) / tot : 0;
      const cells = [turbo, nojit, ng]
        .map((e) => `<td class="num">${e.npm.toFixed(2)} <small>(${e.packages})</small></td>`)
        .join("");
      return `<tr class="host-row-click${key === activePkgHost ? " active-host" : ""}" data-pkg-host="${key}">
        <th scope="row">${escapeHtml(row.label)}</th>
        ${cells}
        <td class="num"><span class="win-bar-cell"><span class="win-bar-track"><span class="win-bar-fill" style="display:block;width:${pct.toFixed(1)}%"></span></span><span>${row.wins}</span></span></td>
      </tr>`;
    })
    .join("");

  document.getElementById("suite-packages").innerHTML = `<table>
    <thead><tr><th scope="col">Host</th><th scope="col" class="num">Default ms (n) ↓</th>
    <th scope="col" class="num">JIT off ms (n) ↓</th><th scope="col" class="num">NG ms (n) ↓</th>
    <th scope="col" class="num">Faster than NG</th></tr></thead>
    <tbody>${body}</tbody></table>`;

  if (hostEntries.length) {
    document.getElementById("suite-package-report").href = `${suiteReport(hostEntries[0][1])}#100-npm-packages`;
  }
}

function renderPackageCases(key, category, query) {
  const values = WORKLOADS.targets[key].packages;
  const peerIdx = { nojit: 1, ng: 2, bellard: 3 }[activePkgPeer] ?? 2;
  const peerLabel = { nojit: "JIT off", ng: "NG", bellard: "Bellard" }[activePkgPeer] || "NG";

  const items = [];
  let wins = 0;
  let shared = 0;
  const points = [];
  const groups = new Map();
  const q = query.trim().toLowerCase();

  WORKLOADS.packages.forEach(([name, version, group], i) => {
    if (q && !name.toLowerCase().includes(q) && !group.toLowerCase().includes(q)) return;
    const times = values[i];
    const turbo = times[0];
    const ref = times[peerIdx];
    const ratio = turbo > 0 && ref > 0 ? ref / turbo : null;
    if (ratio != null) {
      if (!groups.has(group)) groups.set(group, []);
      groups.get(group).push(ratio);
    }
    if (category && category !== group) return;
    if (ratio != null) {
      points.push({ name, category: group, turbo_ms: turbo, ratio });
      shared++;
      if (turbo < ref) wins++;
    }
    items.push({ name, version, group, times, turbo, ratio });
  });

  if (activePkgSort === "ratio-desc") {
    items.sort((a, b) => (b.ratio ?? -1) - (a.ratio ?? -1));
  } else if (activePkgSort === "ratio-asc") {
    items.sort((a, b) => (a.ratio ?? 999) - (b.ratio ?? 999));
  } else if (activePkgSort === "turbo-asc") {
    items.sort((a, b) => (a.turbo ?? 999999) - (b.turbo ?? 999999));
  } else {
    items.sort((a, b) => a.name.localeCompare(b.name));
  }

  const distTitle = document.getElementById("package-dist-title");
  if (distTitle) distTitle.textContent = `${peerLabel} time / Default time`;

  document.getElementById("package-count").textContent =
    `${items.length} packages · Default faster than ${peerLabel} on ${wins} of ${shared} shared timings`;

  const dist = buildRwDistSvg(points, { ratioKey: "ratio" }, "all");
  document.getElementById("package-distribution").innerHTML = shared
    ? `${dist.svg}<div class="rw-dist-stats">Min ${dist.minR.toFixed(2)}× · Median ${dist.midR.toFixed(2)}× · Max ${dist.maxR.toFixed(2)}×</div>`
    : "No shared timings.";

  document.getElementById("package-groups").innerHTML = Array.from(groups, ([group, ratios]) => {
    const gm = Math.exp(ratios.reduce((sum, n) => sum + Math.log(n), 0) / ratios.length);
    return `<button type="button" aria-pressed="${group === category}" data-group="${escapeHtml(group)}"
      class="package-group ${group === category ? "active" : ""}">${escapeHtml(group)} <b>${gm.toFixed(2)}×</b></button>`;
  }).join("");

  const rows = items.map(({ name, version, times, ratio }) => [
    `${escapeHtml(name)} <small>${escapeHtml(version)}</small>`,
    ...times.map((ms) => (ms == null ? "—" : ms.toFixed(3))),
    ratio != null ? `<span class="speedup-ratio ${ratio < 1 ? "below" : ""}">${ratio.toFixed(2)}×</span>` : "—",
  ]);

  const panel = document.getElementById("package-cases");
  panel.innerHTML = rows.length
    ? numericTable("Package · ms ↓", ["Default", "JIT off", "NG", "Bellard", `${peerLabel} / default`], rows)
    : '<p class="mode-note">No matching packages.</p>';
  panel.scrollTop = 0;
}

/* 7. Release History Trajectory */
function renderHistoryChart() {
  const chart = document.getElementById("history-chart");
  if (!chart) return;
  const items = DATA.versionHistory;
  const hadFocus = chart.contains(document.activeElement);
  const height = 252;
  const left = 40;
  const right = chart.clientWidth < 400 ? 14 : 26;
  const top = 30;
  const bottom = height - 52;
  const width = Math.max(chart.clientWidth || 600, left + right + 30 * (items.length - 1));
  const step = (width - left - right) / Math.max(1, items.length - 1);
  const xAt = (i) => left + i * step;
  const ceiling = 500 * Math.ceil(Math.max(...items.map((item) => item.v8Score)) / 500);
  const yAt = (score) => bottom - ((score - 800) / (ceiling - 800)) * (bottom - top);

  const grid = Array.from({ length: Math.floor(ceiling / 1000) }, (_, i) => (i + 1) * 1000)
    .map(
      (score) => `<line x1="${left}" y1="${yAt(score)}" x2="${width - right}" y2="${yAt(score)}" stroke="var(--chart-grid)" />
        <text x="${left - 8}" y="${yAt(score) + 4}" text-anchor="end" fill="var(--text-dim)" font-size="11" font-family="var(--font-mono)">${score}</text>`,
    )
    .join("");

  const stockScore = (item) => item.baselineV8Score || items[0].v8Score;
  const line = items
    .map((d, i) => `${i && !!d.offScore === !!items[i - 1].offScore ? "L" : "M"}${xAt(i)},${yAt(d.v8Score)}`)
    .join(" ");
  const stock = items.map((d, i) => `${i ? "L" : "M"}${xAt(i)},${yAt(stockScore(d))}`).join(" ");

  const firstJitIdx = items.findIndex((d) => !!d.offScore);
  const regimeSplit =
    firstJitIdx > 0
      ? (() => {
          const sx = (xAt(firstJitIdx - 1) + xAt(firstJitIdx)) / 2;
          return `<line x1="${sx}" y1="${top - 6}" x2="${sx}" y2="${bottom}" stroke="var(--accent-border)" stroke-width="1.2" stroke-dasharray="4 3" />
            <text x="${sx + 5}" y="${top + 4}" fill="var(--accent-bright)" font-size="10" font-weight="700" font-family="var(--font-mono)">JIT default</text>`;
        })()
      : "";

  const groups = [];
  for (let first = 0; first < items.length; ) {
    const version = items[first].baselineVersion;
    let last = first;
    while (last + 1 < items.length && items[last + 1].baselineVersion === version) last++;
    const x1 = Math.max(4, xAt(first) - step / 2 + 4);
    const x2 = Math.min(width - 4, xAt(last) + step / 2 - 4);
    groups.push(
      `<path d="M${x1},${height - 22}v3H${x2}v-3" fill="none" stroke="var(--chart-grid)" />
       <text x="${(x1 + x2) / 2}" y="${height - 4}" text-anchor="middle" fill="var(--text-muted)" font-size="11">${version}</text>`,
    );
    first = last + 1;
  }

  const nodes = items
    .map((d, i) => {
      const x = xAt(i);
      const y = yAt(d.v8Score);
      const active = i === selectedVersionIdx;
      const release = d.shortLabel.replace(/^(?:turbo|[\d.]+-t)\./, "");
      const tick = d.isBaseline ? "NG" : (step >= 64 ? "turbo." : ".") + release;
      const score = d.v8Score.toLocaleString("en-US", { maximumFractionDigits: 1 });
      const fill = d.isBaseline ? "var(--chart-base-dot)" : active ? "var(--accent-bright)" : "var(--accent)";
      return `<g class="chart-node" data-idx="${i}" role="radio" aria-checked="${active}" tabindex="${active ? 0 : -1}" aria-label="${d.version}, ${score} points">
        <title>${d.version} · ${score} points</title>
        <circle cx="${x}" cy="${y}" r="11" fill="${active ? "var(--accent-soft)" : "transparent"}" />
        <circle cx="${x}" cy="${y}" r="${active ? 5.5 : 4}" fill="${fill}" stroke="var(--bg-card)" stroke-width="2" />
        ${active ? `<text x="${x}" y="${y - 14}" text-anchor="${i === items.length - 1 ? "end" : "middle"}" fill="var(--accent-bright)" font-size="12" font-weight="700" font-family="var(--font-mono)">${score}</text>` : ""}
        <text x="${x}" y="${height - 29}" text-anchor="middle" fill="${active ? "var(--text)" : "var(--text-muted)"}" font-size="11" font-weight="${active ? 700 : 400}">${tick}</text>
      </g>`;
    })
    .join("");

  chart.innerHTML = `<svg class="chart-svg" width="${width}" height="${height}" role="radiogroup" aria-label="Release to inspect">
    ${grid}${regimeSplit}
    <path d="${stock}" fill="none" stroke="var(--chart-base-dot)" stroke-width="1.5" stroke-dasharray="4 4" />
    <text x="${xAt(items.length - 1)}" y="${yAt(stockScore(items[items.length - 1])) - 6}" text-anchor="end" fill="var(--chart-base-dot)" font-size="11">Stock NG</text>
    <path d="${line}" fill="none" stroke="var(--accent)" stroke-width="2.5" stroke-linejoin="round" />
    ${nodes}${groups.join("")}
  </svg>`;

  if (selectedVersionIdx === items.length - 1) chart.scrollLeft = chart.scrollWidth;
  if (hadFocus) chart.querySelector('[aria-checked="true"]')?.focus({ preventScroll: true });
}

function renderHistory() {
  renderHistoryChart();
  const baseline = DATA.versionHistory[0];
  const current = DATA.versionHistory[selectedVersionIdx];
  const baseVer = current.baselineVersion || "0.15.1";
  const baseV8Score = current.baselineV8Score || baseline.v8Score;
  const pctGain = (((current.v8Score - baseV8Score) / baseV8Score) * 100).toFixed(1);
  document.getElementById("history-gain-badge").textContent = current.isBaseline
    ? `Baseline (NG ${baseVer})`
    : `+${pctGain}% vs NG ${baseVer}`;

  const rssLine = current.peakRssKiB ? `${(current.peakRssKiB / 1024).toFixed(1)} MiB` : "—";
  const baseSubtests = current.baselineSubtests || baseline.subtests;
  const subtestPills = Object.entries(current.subtests)
    .map(([name, val]) => {
      const ratio = (val / baseSubtests[name]).toFixed(2);
      return `<div class="subtest-pill"><span>${name}</span><span>${Math.round(val).toLocaleString("en-US")} (${ratio}×)</span></div>`;
    })
    .join("");

  document.getElementById("version-inspector").innerHTML = `
    <div class="panel-header compact">
      <div>
        <h3 class="panel-title mono">${current.version}</h3>
        <p class="panel-subtitle">${current.date} · ${current.measurement || current.pool}</p>
      </div>
      <span class="badge ${current.isBaseline ? "" : "badge-green"}">${current.ratioVsNg.toFixed(2)}× NG</span>
    </div>
    <p style="margin:0 0 10px;font-size:13px;color:var(--text-muted)">${current.summary}</p>
    <div class="inspector-kpis">
      <div class="mini-tile"><div class="mini-tile-name">V8-v7</div><div class="mini-tile-val accent">${modeNumber(current.v8Score)}</div></div>
      <div class="mini-tile"><div class="mini-tile-name">${current.offScore ? "JIT off" : "vs Node"}</div><div class="mini-tile-val">${current.offScore ? modeNumber(current.offScore) : `${current.ratioVsV8.toFixed(1)}%`}</div></div>
      <div class="mini-tile"><div class="mini-tile-name">Peak RSS</div><div class="mini-tile-val">${rssLine}</div></div>
    </div>
    <div class="subtest-pills">${subtestPills}</div>`;
}

/* 8. Syntax Highlighter & Quick Start */
function span(cls, text) {
  return `<span class="tok-${cls}">${escapeHtml(text)}</span>`;
}

function highlightCode(code, lang) {
  const tokenizers = {
    cmake: /(#[^\n]*)|(\b[a-z_][a-z0-9_]*)(?=\s*\()|\b(PRIVATE|PUBLIC|INTERFACE|CONFIG|REQUIRED)\b|([A-Za-z0-9_-]+::[A-Za-z0-9_-]+)|([A-Za-z0-9_.-]+\/[A-Za-z0-9_./-]+)/g,
    sh: /(#[^\n]*)|(^|\n)(cmake|docker|python3|ninja)\b|(-D)([A-Z0-9_]+)(=)([^\s]+)|(\s)(--?[A-Za-z][A-Za-z0-9-]*)|([A-Za-z0-9_.-]+\/[A-Za-z0-9_./-]+)/g,
    c: /(\/\*[\s\S]*?\*\/|\/\/[^\n]*)|(#[a-z]+)|("(?:[^"\\]|\\.)*")|\b(void|const|return|int|static|struct|if|else)\b|\b(QJSTurboOptions|JSRuntime|JSContext|JSValue)\b|\b(QJS_TURBO_OPT_JIT_OFF|QJS_TURBO_OFF|QJS_TURBO_ON|NULL)\b|\b([A-Za-z_][A-Za-z0-9_]*)(?=\s*\()|(\.)([A-Za-z_][A-Za-z0-9_]*)|\b(\d+)\b/g,
  };
  const re = tokenizers[lang];
  if (!re) return escapeHtml(code);
  let out = "";
  let last = 0;
  for (const m of code.matchAll(re)) {
    if (m.index > last) out += escapeHtml(code.slice(last, m.index));
    if (lang === "cmake") {
      if (m[1]) out += span("comment", m[1]);
      else if (m[2]) out += span("fn", m[2]);
      else if (m[3]) out += span("kw", m[3]);
      else if (m[4]) out += span("type", m[4]);
      else if (m[5]) out += span("str", m[5]);
    } else if (lang === "sh") {
      if (m[1]) out += span("comment", m[1]);
      else if (m[3]) out += escapeHtml(m[2]) + span("fn", m[3]);
      else if (m[4]) out += span("kw", m[4]) + span("type", m[5]) + escapeHtml(m[6]) + span("str", m[7]);
      else if (m[9]) out += escapeHtml(m[8]) + span("kw", m[9]);
      else if (m[10]) out += span("str", m[10]);
    } else if (lang === "c") {
      if (m[1]) out += span("comment", m[1]);
      else if (m[2] || m[4]) out += span("kw", m[2] || m[4]);
      else if (m[3]) out += span("str", m[3]);
      else if (m[5]) out += span("type", m[5]);
      else if (m[6] || m[10]) out += span("num", m[6] || m[10]);
      else if (m[7]) out += span("fn", m[7]);
      else if (m[8]) out += escapeHtml(m[8]) + span("prop", m[9]);
    }
    last = m.index + m[0].length;
  }
  if (last < code.length) out += escapeHtml(code.slice(last));
  return out;
}

function renderQuickStart() {
  const tabs = document.getElementById("qs-tabs");
  tabs.innerHTML = QUICKSTART_SNIPPETS.map(
    (s) =>
      `<button type="button" role="tab" aria-selected="${s.id === selectedQs}" class="seg-btn sm ${s.id === selectedQs ? "active" : ""}" data-qs="${s.id}">${s.label}</button>`,
  ).join("");
  tabs.querySelectorAll(".seg-btn").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedQs = btn.dataset.qs;
      renderQuickStart();
    });
  });
  const active = QUICKSTART_SNIPPETS.find((s) => s.id === selectedQs) || QUICKSTART_SNIPPETS[0];
  document.getElementById("qs-filename").textContent = active.filename;
  document.getElementById("qs-code").innerHTML = highlightCode(active.code, active.lang);
}

/* 9. Hero Command / SDK Downloader */
function detectDefaultSdkTarget() {
  const ua = (typeof navigator !== "undefined" && navigator.userAgent) || "";
  if (/Windows/i.test(ua)) return "windows-msvc-mt";
  if (/Mac OS X|Macintosh/i.test(ua)) return "macos-arm64";
  if (/Android/i.test(ua)) return "android-ndk";
  if (/aarch64|arm64/i.test(ua)) return "linux-aarch64";
  return "linux-x86_64";
}

function getHeroCmdState() {
  const tag = LIVE_RELEASE?.tag_name || DATA.latestVersion;
  if (selectedHeroCmd === "docker") {
    return {
      cmd: 'docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js',
      actionLabel: "GHCR ↗",
      actionHref: `${REPO}/pkgs/container/quickjs-turbo`,
    };
  }
  if (selectedHeroCmd === "nojit") {
    return {
      cmd: 'docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo --no-jit app.js',
      actionLabel: "Upgrade Guide ↗",
      actionHref: `${REPO}/blob/main/docs/docs/quickjs-turbo.md#upgrading-from-turbo4--turbo5`,
    };
  }
  if (selectedHeroCmd === "debug") {
    return {
      cmd: 'docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js',
      actionLabel: "CDP Guide ↗",
      actionHref: `${REPO}/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md`,
    };
  }
  const target = SDK_DOWNLOAD_TARGETS.find((t) => t.id === selectedSdkTarget) || SDK_DOWNLOAD_TARGETS[0];
  const expectedName = target.filename(tag);
  const releasePageUrl = LIVE_RELEASE?.html_url || `${REPO}/releases/tag/${tag}`;
  if (LIVE_RELEASE) {
    const liveAsset = (LIVE_RELEASE.assets || []).find(
      (a) => a.name === expectedName || (a.name.includes(`-${target.id}-sdk`) && a.name.endsWith(target.ext)),
    );
    if (!liveAsset?.browser_download_url) {
      return {
        cmd: `# ${expectedName} is not available in ${tag} — open ${releasePageUrl}`,
        actionLabel: `Unavailable · View ${tag} ↗`,
        actionHref: releasePageUrl,
      };
    }
    const url = liveAsset.browser_download_url;
    return {
      cmd: target.ext === ".zip" ? `curl.exe -fLO ${url}` : `curl -fsSL ${url} | tar -xz`,
      actionLabel: `Download ${tag} ↓`,
      actionHref: url,
    };
  }
  const url = `${REPO}/releases/download/${tag}/${expectedName}`;
  return {
    cmd: target.ext === ".zip" ? `curl.exe -fLO ${url}` : `curl -fsSL ${url} | tar -xz`,
    actionLabel: `Download ${tag} ↓`,
    actionHref: url,
  };
}

function renderHeroCmd() {
  const tabsEl = document.getElementById("hero-cmd-tabs");
  const codeEl = document.getElementById("hero-cmd-code");
  const actionEl = document.getElementById("hero-cmd-action");
  const selectEl = document.getElementById("hero-sdk-select");
  const copyBtn = document.getElementById("hero-cmd-copy");
  if (!tabsEl || !codeEl) return;

  tabsEl.innerHTML = HERO_CMD_MODES.map(
    (m) =>
      `<button type="button" class="hero-cmd-tab${m.id === selectedHeroCmd ? " active" : ""}" role="tab" aria-selected="${m.id === selectedHeroCmd}" data-hero-cmd="${m.id}">${m.label}</button>`,
  ).join("");
  tabsEl.querySelectorAll("[data-hero-cmd]").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedHeroCmd = btn.dataset.heroCmd;
      renderHeroCmd();
    });
  });

  if (selectEl) {
    if (!selectEl.dataset.populated) {
      selectEl.dataset.populated = "1";
      selectEl.innerHTML = SDK_DOWNLOAD_TARGETS.map((t) => `<option value="${t.id}">${t.title}</option>`).join("");
      selectEl.addEventListener("change", (e) => {
        selectedSdkTarget = e.target.value;
        renderHeroCmd();
      });
    }
    selectEl.value = selectedSdkTarget;
    selectEl.hidden = selectedHeroCmd !== "sdk";
  }

  const state = getHeroCmdState();
  codeEl.textContent = state.cmd;
  if (actionEl) {
    actionEl.textContent = state.actionLabel;
    actionEl.href = state.actionHref;
  }

  if (copyBtn && !copyBtn.dataset.bound) {
    copyBtn.dataset.bound = "1";
    copyBtn.addEventListener("click", async () => {
      try {
        await navigator.clipboard.writeText(getHeroCmdState().cmd);
        copyBtn.textContent = "Copied!";
        setTimeout(() => {
          copyBtn.textContent = "Copy";
        }, 1500);
      } catch {
        // Ignore on non-HTTPS preview
      }
    });
  }
}

async function hydrateReleaseAssets() {
  if (typeof window === "undefined" || !window.location || !/^https?:/.test(window.location.protocol)) return;
  const tag = DATA.latestVersion;
  try {
    const r = await fetch(
      `https://api.github.com/repos/rowanellis-113/quickjs-turbo/releases/tags/${encodeURIComponent(tag)}`,
      { headers: { Accept: "application/vnd.github+json" } },
    );
    if (r.status === 404) {
      const releases = `${REPO}/releases`;
      LIVE_RELEASE = { tag_name: tag, html_url: releases, assets: [] };
      for (const id of ["hero-release-link", "footer-release-link"]) {
        const link = document.getElementById(id);
        if (link) {
          link.href = releases;
          link.textContent = `${tag} SDKs pending`;
        }
      }
    } else {
      if (!r.ok) return;
      const rel = await r.json();
      if (rel?.tag_name !== tag || !Array.isArray(rel.assets)) return;
      LIVE_RELEASE = rel;
    }
    renderHeroCmd();
  } catch {
    // Keep versioned static links offline
  }
}

/* 10. Unified Historical Archive Renderers (turbo.4 / turbo.3 / turbo.9) */
function getArchivePeers() {
  const v8 = DATA.heroMetrics.find((m) => m.id === "v8v7")?.engines || [];
  const rss = DATA.heroMetrics.find((m) => m.id === "rss")?.engines || [];
  const rssById = Object.fromEntries(rss.map((e) => [e.id, e.value]));
  return v8.map((e) => ({
    id: e.id,
    label: e.label,
    short: e.label.split(" ")[0] === "QuickJS-Turbo" ? "Turbo .4" : e.label.replace(/QuickJS-/, ""),
    v8v7: e.value,
    rss: rssById[e.id],
  }));
}

function renderPeerSummary() {
  const peers = getArchivePeers();
  const turbo = peers.find((p) => p.id === "turbo");
  const sel = document.getElementById("peer-select");
  const selected = peers.find((p) => p.id === sel.value) || peers.find((p) => p.id !== "turbo");
  if (!turbo || !selected) return;
  const scoreR = turbo.v8v7 / selected.v8v7;
  const memR = selected.rss / turbo.rss;
  document.getElementById("peer-summary").innerHTML = `
    <p style="margin:0;font-size:13px;color:var(--text-muted)">
      <strong class="accent">${scoreR.toFixed(2)}×</strong> V8-v7 (${modeNumber(turbo.v8v7)} vs ${modeNumber(selected.v8v7)}) ·
      Peak RSS <strong>${modeNumber(turbo.rss)} MiB</strong> vs ${modeNumber(selected.rss)} MiB (${memR >= 1 ? `${memR.toFixed(2)}× lower` : `${(1 / memR).toFixed(2)}× higher`}).
    </p>`;
  document.querySelectorAll(".plot-point").forEach((b) => {
    b.classList?.toggle("is-selected", b.dataset.peer === selected.id);
  });
}

function renderArchiveInterpreter() {
  const peers = getArchivePeers();
  document.getElementById("comparison-build").textContent = `${DATA.benchmarkCohort} · ${DATA.executionMode}`;
  const plot = document.getElementById("plot");
  const maxX = Math.max(...peers.map((p) => p.rss)) * 1.1;
  const maxY = Math.max(...peers.map((p) => p.v8v7)) * 1.1;
  plot.innerHTML = peers
    .map((p) => {
      const left = ((p.rss / maxX) * 86 + 6).toFixed(1);
      const bottom = ((p.v8v7 / maxY) * 82 + 8).toFixed(1);
      return `<button type="button" class="plot-point${p.id === "turbo" ? " is-turbo" : ""}" data-peer="${p.id}" style="left:${left}%;bottom:${bottom}%">${escapeHtml(p.short)}</button>`;
    })
    .join("");
  const sel = document.getElementById("peer-select");
  sel.innerHTML = peers
    .filter((p) => p.id !== "turbo")
    .map((p) => `<option value="${p.id}">${escapeHtml(p.label)}</option>`)
    .join("");
  sel.onchange = renderPeerSummary;
  plot.querySelectorAll(".plot-point").forEach((b) => {
    if (b.dataset.peer !== "turbo") {
      b.addEventListener("click", () => {
        sel.value = b.dataset.peer;
        renderPeerSummary();
      });
    }
  });
  renderPeerSummary();

  const tabs = document.getElementById("hero-metric-tabs");
  tabs.innerHTML = DATA.heroMetrics
    .map(
      (m) =>
        `<button type="button" role="tab" aria-selected="${m.id === selectedHeroMetric}" class="seg-btn sm ${m.id === selectedHeroMetric ? "active" : ""}" data-hero-metric="${m.id}">${escapeHtml(m.label)}</button>`,
    )
    .join("");
  tabs.querySelectorAll("[data-hero-metric]").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedHeroMetric = btn.dataset.heroMetric;
      renderArchiveInterpreter();
    });
  });

  const metric = DATA.heroMetrics.find((m) => m.id === selectedHeroMetric) || DATA.heroMetrics[0];
  document.getElementById("hero-title").textContent = metric.label;
  document.getElementById("hero-cohort").textContent = `${DATA.benchmarkCohort} · Linux x86-64 · Ryzen 3 3300X`;
  document.getElementById("hero-badge").textContent = metric.direction === "higher" ? "Higher is better ↑" : "Lower is better ↓";
  document.getElementById("hero-footnote").textContent = metric.footnote || "Median of four runs per engine.";
  const maxV = Math.max(...metric.engines.map((e) => e.value));
  document.getElementById("hero-bars").innerHTML = metric.engines
    .map(
      (e) => `<div class="bar-item">
        <span>${escapeHtml(e.label)}</span>
        <span class="bar-track"><span class="bar-fill${e.id === "turbo" ? " is-turbo" : ""}" style="display:block;width:${((e.value / maxV) * 100).toFixed(1)}%"></span></span>
        <span class="num">${modeNumber(e.value, metric.decimals ?? 1)} ${escapeHtml(metric.unit || "")}</span>
      </div>`,
    )
    .join("");
}

function renderWasmFootprintCard(fp) {
  if (!fp) return "";
  const sizeRows = fp.binarySize
    .map(
      (r) => `<tr>
        <td>${r.id === "turbo" ? `<strong>${r.engine}</strong>` : r.engine}</td>
        <td class="num">${r.stripped_kib.toFixed(1)}</td>
        <td class="num">${r.gzip9_kib.toFixed(1)}</td>
        <td class="num">${r.id === "turbo" ? `<strong class="accent">${r.opt_oz_gzip9_kib.toFixed(1)}</strong>` : r.opt_oz_gzip9_kib.toFixed(1)}</td>
        <td class="num">${r.init_pages}p (${r.init_kib})</td>
      </tr>`,
    )
    .join("");

  const turboSize = fp.binarySize.find((r) => r.id === "turbo");
  const portSize = fp.binarySize.find((r) => r.id === "portable");
  const ozDeltaKiB =
    turboSize && portSize
      ? typeof turboSize.opt_oz_gzip9_bytes === "number" && typeof portSize.opt_oz_gzip9_bytes === "number"
        ? ((turboSize.opt_oz_gzip9_bytes - portSize.opt_oz_gzip9_bytes) / 1024).toFixed(1)
        : (turboSize.opt_oz_gzip9_kib - portSize.opt_oz_gzip9_kib).toFixed(1)
      : "0.0";

  const diffs = fp.memoryWorkloads.map((row) => row.pages.turbo - row.pages.portable);
  const low = Math.min(...diffs);
  const high = Math.max(...diffs);
  const pageRange = low === high ? String(low) : `${low}–${high}`;

  const memRows = fp.memoryWorkloads
    .map((w) => {
      const l = w.linear;
      const p = w.pages;
      const turboPages = p ? p.turbo : Math.round(l.turbo * 16);
      const portPages = p ? p.portable : Math.round(l.portable * 16);
      const ngPages = p ? p.ng : Math.round(l.ng * 16);
      const vsNgPct = ((turboPages / ngPages - 1) * 100).toFixed(1);
      const deltaPort = ((turboPages - portPages) / 16).toFixed(2);
      return `<tr>
        <td class="mono">${w.name}</td>
        <td class="num">${l.ng.toFixed(2)}</td>
        <td class="num">${l.bellard.toFixed(2)}</td>
        <td class="num">${l.portable.toFixed(2)}</td>
        <td class="num"><strong>${l.turbo.toFixed(2)}</strong></td>
        <td class="num">+${deltaPort}</td>
        <td class="num"><span class="pill-speed ${turboPages > ngPages ? "pill-neutral" : ""}">${Number(vsNgPct) > 0 ? "+" : ""}${vsNgPct}%</span></td>
        <td class="num">${w.wasmtimeRss.turbo.toFixed(1)}</td>
      </tr>`;
    })
    .join("");

  return `<div class="panel-card" style="margin-top:14px">
    <div class="panel-header compact">
      <div>
        <h3 class="panel-title">Binary Size &amp; Linear Memory</h3>
        <p class="panel-subtitle">wasi-sdk-34 Clang 23.1.0 -O3 · 64 KiB pages · Wasmtime 48 peak RSS</p>
      </div>
      <span class="badge badge-green">+${ozDeltaKiB} KiB (-Oz+gz) · +${pageRange} pages vs Portable</span>
    </div>
    <div class="wasm-footprint-stack">
      <div class="table-wrap"><table>
        <thead><tr><th>Binary Size (KiB ↓)</th><th class="num">Stripped</th><th class="num">gzip -9</th><th class="num">-Oz + gz</th><th class="num">Init Mem</th></tr></thead>
        <tbody>${sizeRows}</tbody>
      </table></div>
      <div class="table-wrap"><table>
        <thead><tr><th>Linear Peak (MiB ↓)</th><th class="num">NG</th><th class="num">Bel</th><th class="num">Port</th><th class="num">Turbo</th><th class="num">vs Port</th><th class="num">vs NG</th><th class="num">WT RSS</th></tr></thead>
        <tbody>${memRows}</tbody>
      </table></div>
    </div>
  </div>`;
}

function renderWasmSpotlight() {
  const host = document.getElementById("wasm-spotlight");
  const p = DATA.platforms["wasm32-wasi"];
  if (!host || !p) return;
  const stats = p.headlineStats
    .map(
      (s) => `<div class="kpi-card"><div class="kpi-value accent">${s.value}</div><div class="kpi-title">${s.label}</div><div class="kpi-label">${s.sub}</div></div>`,
    )
    .join("");
  host.innerHTML = `<div class="kpi-strip">${stats}</div>${renderWasmFootprintCard(p.wasmFootprint)}`;
}

function renderPlatformTabs() {
  const host = document.getElementById("platform-tabs");
  if (!host) return;
  host.innerHTML = Object.keys(DATA.platforms)
    .map(
      (id) =>
        `<button type="button" role="tab" aria-selected="${id === selectedPlatform}" class="seg-btn sm ${id === selectedPlatform ? "active" : ""}" data-platform="${id}">${PLATFORM_SHORT_LABELS[id] || id}</button>`,
    )
    .join("");
  host.querySelectorAll("[data-platform]").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedPlatform = btn.dataset.platform;
      renderPlatformTabs();
      renderPlatformPanel();
    });
  });
}

function renderCallComparison(p) {
  const c = p.calls;
  if (!c) return "";
  const shortVersion = (tag) => tag.split("-").pop().replace(/^turbo/, "Turbo");
  const current = shortVersion(DATA.benchmarkCohort);
  const idx = DATA.versionHistory.findIndex((x) => x.version === DATA.benchmarkCohort);
  const previous = shortVersion(DATA.versionHistory[Math.max(0, idx - 1)].version);
  const delta = (c.turbo / c.previous - 1) * 100;
  const href = `${REPO}/blob/${DATA.sourceRef}/${c.report}`;
  return `<div class="panel-card call-comparison">
    <div>
      <h3 class="panel-title">C → JS${p.wasmFootprint ? " · Wasmtime" : ""}</h3>
      <p class="panel-subtitle">Five cases · median across ${c.blocks} blocks · ns/call ↓</p>
      <a class="link-accent mono" href="${href}" target="_blank" rel="noopener">Case results ↗</a>
    </div>
    <dl>
      <div><dt>${current}</dt><dd class="accent">${c.turbo.toFixed(2)}</dd></div>
      <div><dt>${previous}</dt><dd>${c.previous.toFixed(2)}</dd></div>
      <div><dt>Delta</dt><dd>${delta > 0 ? "+" : ""}${delta.toFixed(2)}%</dd></div>
      <div><dt>Stock NG</dt><dd>${c.ng.toFixed(2)}</dd></div>
    </dl>
  </div>`;
}

function renderPlatformPanel() {
  const p = DATA.platforms[selectedPlatform];
  const panel = document.getElementById("platform-panel");
  if (!p || !panel) return;
  const stats = p.headlineStats
    .map(
      (s) => `<div class="kpi-card"><div class="kpi-value accent">${s.value}</div><div class="kpi-title">${s.label}</div><div class="kpi-label">${s.sub}</div></div>`,
    )
    .join("");
  const targetedRows = p.targetedSpeedups
    .map(
      (r) => `<tr><td>${r.name}</td><td class="num">${r.before}</td><td class="num"><strong>${r.after}</strong></td>
        <td class="num"><span class="pill-speed ${r.speedup != null && r.speedup < 1 ? "pill-neutral" : ""}">${r.speedup == null ? "—" : `${r.speedup.toFixed(2)}×`}</span></td></tr>`,
    )
    .join("");
  const jsSummary = p.jetstream17
    ? `<div class="panel-card" style="margin-top:14px">
        <div class="panel-header compact"><div><h3 class="panel-title">JetStream (${p.jetstream17.cases.length} cases)</h3>
        <p class="panel-subtitle">${p.jetstream17.subtitle || ""}</p></div>
        <span class="badge badge-green">${(p.jetstream17.summary.stockBodyMs / p.jetstream17.summary.turboBodyMs).toFixed(2)}× vs NG</span></div>
      </div>`
    : "";

  panel.innerHTML = `
    <div class="cohort-bar">
      <div><strong class="mono">${p.backend}</strong> · <span style="color:var(--text-muted)">${p.toolchain}</span></div>
      <div><span class="badge">${p.baselineLabel}</span>
        <a class="mono link-accent" style="margin-left:8px" href="${REPO}/blob/${p.sourceRef || DATA.sourceRef}/${p.sourceDoc}" target="_blank" rel="noopener">${p.sourceDoc.split("/").pop()} ↗</a>
      </div>
    </div>
    <div class="platform-stats${p.headlineStats.length === 4 ? " cols-4" : ""}">${stats}</div>
    <div class="table-wrap"><table>
      <thead><tr><th>Workload</th><th class="num">Reference</th><th class="num">Turbo</th><th class="num">Ratio</th></tr></thead>
      <tbody>${targetedRows}</tbody>
    </table></div>
    ${renderCallComparison(p)}
    ${jsSummary}
    ${renderWasmFootprintCard(p.wasmFootprint)}
    ${p.note ? `<p class="suite-footnote">${p.note}</p>` : ""}`;
}

function renderRealWorld() {
  if (!RW_DATA) return;
  const ov = RW_DATA.overall;
  const up = RW_DATA.upstream;
  const ngShort = RW_DATA.upstream?.quickjs_ng?.match(/(\d+\.\d+)/)?.[1] || "0.18";
  const peers = [
    { id: "ng", label: "vs QuickJS-NG", short: `QuickJS-NG ${ngShort}`, ratioKey: "vs_ng", msKey: "ng_ms" },
    { id: "bellard", label: "vs Bellard", short: "Bellard QuickJS", ratioKey: "vs_bellard", msKey: "bellard_ms" },
    { id: "node", label: "vs Node --jitless", short: "Node --jitless", ratioKey: "vs_node", msKey: "node_ms" },
  ];
  const peer = peers.find((p) => p.id === selectedRwPeer) || peers[0];

  const tabsEl = document.getElementById("rw-peer-tabs");
  tabsEl.innerHTML = peers
    .map(
      (p) =>
        `<button type="button" role="tab" aria-selected="${p.id === peer.id}" class="seg-btn sm ${p.id === peer.id ? "active" : ""}" data-rw-peer="${p.id}">${p.label}</button>`,
    )
    .join("");
  tabsEl.querySelectorAll("[data-rw-peer]").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedRwPeer = btn.dataset.rwPeer;
      renderRealWorld();
    });
  });

  const nodeDisp = ov.vs_node_display || `~${Math.round(ov.vs_node * 100)}%`;
  document.getElementById("rw-kpis").innerHTML = [
    { val: `${ov.vs_ng.toFixed(2)}×`, title: `vs QuickJS-NG ${ngShort}`, sub: `${ov.wins_vs_ng}/${RW_DATA.totalPackages} faster` },
    { val: `${ov.vs_bellard.toFixed(2)}×`, title: "vs Bellard QuickJS", sub: `${ov.wins_vs_bellard}/99 faster` },
    { val: nodeDisp, title: "of Node --jitless", sub: `${ov.turbo_ms.toFixed(2)} vs ${ov.node_ms.toFixed(2)} ms` },
    { val: `${RW_DATA.verifiedCount}/${RW_DATA.totalPackages}`, title: "Exact digest matches", sub: `${up.totalAssertions.toLocaleString("en-US")} PASS upstream` },
  ]
    .map(
      (k) => `<div class="kpi-card"><div class="kpi-value accent">${k.val}</div><div class="kpi-title">${k.title}</div><div class="kpi-label">${k.sub}</div></div>`,
    )
    .join("");

  document.getElementById("rw-categories-panel").innerHTML =
    `<h4 class="panel-title">12 Categories (${peer.label})</h4>` +
    RW_DATA.categories
      .map(
        (c) => `<div class="mode-row mode-default"><span>${escapeHtml(c.name)}</span>
          <span class="mode-track"><span style="width:${Math.min(100, (c[peer.ratioKey] / 3.2) * 100).toFixed(1)}%"></span></span>
          <b class="mono">${c[peer.ratioKey].toFixed(2)}×</b></div>`,
      )
      .join("");

  const dist = buildRwDistSvg(RW_DATA.packages, peer, selectedRwCategory);
  const hlHtml = RW_DATA.highlights
    .map(
      (h) => `<span class="badge" style="margin:4px 4px 0 0">${escapeHtml(h.name)} · ${h[peer.ratioKey] ? `${h[peer.ratioKey].toFixed(2)}×` : `${h.vs_ng.toFixed(2)}×`}</span>`,
    )
    .join("");
  document.getElementById("rw-dist-panel").innerHTML = `
    <h4 class="panel-title">100-Library Speedup Distribution (${peer.label})</h4>
    ${dist.svg}
    <div class="rw-dist-stats">Min ${dist.minR.toFixed(2)}× · Median ${dist.midR.toFixed(2)}× · Max ${dist.maxR.toFixed(2)}×</div>
    <div style="margin-top:8px">${hlHtml}</div>`;

  const suiteBadges = up.suites
    .map((s) => `<span class="badge badge-green" style="margin:0 6px 6px 0">${escapeHtml(s.name)} · ${s.assertions} PASS</span>`)
    .join("");
  const pkgRows = RW_DATA.packages
    .map(
      (p) => `<tr><th scope="row">${escapeHtml(p.name)} <small>${escapeHtml(p.version)}</small></th>
        <td class="num">${p.turbo_ms.toFixed(2)}</td><td class="num">${p.ng_ms.toFixed(2)}</td>
        <td class="num">${p.bellard_ms != null ? p.bellard_ms.toFixed(2) : "—"}</td>
        <td class="num">${p.vs_ng.toFixed(2)}×</td></tr>`,
    )
    .join("");
  document.getElementById("rw-drawer-body").innerHTML = `
    <div style="margin-bottom:10px">${suiteBadges}</div>
    <div class="table-wrap pkg-table-wrap"><table>
      <thead><tr><th>Package</th><th class="num">Turbo ms</th><th class="num">NG ms</th><th class="num">Bellard ms</th><th class="num">vs NG</th></tr></thead>
      <tbody id="rw-table-body"></tbody>
    </table></div>`;
  const rwTbody = document.getElementById("rw-table-body");
  if (rwTbody) rwTbody.innerHTML = pkgRows;
}

function renderCompilerMemory() {
  const cm = DATA.compilerMemory;
  const grid = document.getElementById("compiler-memory-grid");
  if (!cm || !grid) return;
  grid.innerHTML = cm.bundles
    .map(
      (b) => `<div class="cm-card">
        <div class="panel-header compact">
          <strong class="mono">${escapeHtml(b.name)}</strong>
          <span class="badge badge-green">${b.deltaVsNgPct.toFixed(1)}% vs NG</span>
        </div>
        <div class="mode-row mode-default"><span>Turbo</span><span class="mode-track"><span style="width:${((b.turboBytes / b.bellardBytes) * 100).toFixed(1)}%"></span></span><b class="mono">${(b.turboBytes / 1048576).toFixed(2)} MiB</b></div>
        <div class="mode-row mode-ng"><span>NG 0.17</span><span class="mode-track"><span style="width:${((b.ngBytes / b.bellardBytes) * 100).toFixed(1)}%"></span></span><b class="mono">${(b.ngBytes / 1048576).toFixed(2)} MiB</b></div>
        <div class="mode-row mode-bellard"><span>Bellard</span><span class="mode-track"><span style="width:100%"></span></span><b class="mono">${(b.bellardBytes / 1048576).toFixed(2)} MiB</b></div>
      </div>`,
    )
    .join("");
}

/* Initialization & Event Wiring */
function changeTarget(key, shouldScroll = false) {
  if (!DATA.releaseSuite[key]) return;
  activeSuiteKey = key;
  const mainSel = document.getElementById("suite-target");
  const caseSel = document.getElementById("case-target");
  if (mainSel) mainSel.value = key;
  if (caseSel) caseSel.value = key;
  renderOverviewMatrix();
  renderTargetPills();
  renderSuite(key);
  renderTargetCases(key, activeCaseMetric, activeCasePeer);
  syncUrlState();
  if (shouldScroll) {
    document.getElementById("benchmarks")?.scrollIntoView({ behavior: "smooth" });
  }
}

function initWorkloads() {
  const ordered = [...NATIVE_ORDER, ...WASI_ORDER].filter((k) => DATA.releaseSuite[k]);
  const options = ordered.map((id) => `<option value="${id}">${escapeHtml(DATA.releaseSuite[id].label)}</option>`).join("");
  const mainSel = document.getElementById("suite-target");
  const caseSel = document.getElementById("case-target");
  mainSel.innerHTML = options;
  caseSel.innerHTML = options;

  mainSel.addEventListener("change", () => changeTarget(mainSel.value));
  caseSel.addEventListener("change", () => changeTarget(caseSel.value));

  document.getElementById("overview-matrix").addEventListener("click", (e) => {
    const btn = e.target.closest("[data-ov-target]");
    if (btn) changeTarget(btn.dataset.ovTarget, true);
  });

  document.getElementById("target-pills").addEventListener("click", (e) => {
    const btn = e.target.closest("[data-pill-target]");
    if (btn) changeTarget(btn.dataset.pillTarget);
  });

  document.getElementById("case-peer").addEventListener("change", (e) => {
    activeCasePeer = e.target.value;
    renderTargetCases(activeSuiteKey, activeCaseMetric, activeCasePeer);
    syncUrlState();
  });

  document.getElementById("case-sort").addEventListener("change", (e) => {
    activeCaseSort = e.target.value;
    renderTargetCases(activeSuiteKey, activeCaseMetric, activeCasePeer);
  });

  document.getElementById("case-tabs").addEventListener("click", (e) => {
    const btn = e.target.closest("button[data-metric]");
    if (!btn) return;
    activeCaseMetric = btn.dataset.metric;
    renderTargetCases(activeSuiteKey, activeCaseMetric, activeCasePeer);
    syncUrlState();
  });

  const shareBtn = document.getElementById("share-view-btn");
  if (shareBtn) {
    shareBtn.addEventListener("click", async () => {
      syncUrlState();
      try {
        await navigator.clipboard.writeText(window.location.href);
        shareBtn.textContent = "Copied";
        setTimeout(() => {
          shareBtn.textContent = "Copy link";
        }, 1500);
      } catch {
        // Ignore on restricted preview
      }
    });
  }

  // Package Explorer controls
  const hostSel = document.getElementById("package-target");
  const peerSel = document.getElementById("package-peer");
  const catSel = document.getElementById("package-category");
  const sortSel = document.getElementById("package-sort");
  const queryInput = document.getElementById("package-query");

  hostSel.innerHTML = ordered
    .filter((k) => DATA.releaseSuite[k].engines.turbo.packages)
    .map((k) => `<option value="${k}">${escapeHtml(DATA.releaseSuite[k].label)}</option>`)
    .join("");
  catSel.innerHTML =
    '<option value="">All categories</option>' +
    [...new Set(WORKLOADS.packages.map((p) => p[2]))]
      .sort()
      .map((s) => `<option>${escapeHtml(s)}</option>`)
      .join("");
  hostSel.value = activePkgHost;

  const refreshPackages = () => {
    renderHostPackageOverview();
    renderPackageCases(activePkgHost, activePkgCat, activePkgQuery);
  };

  hostSel.addEventListener("change", () => {
    activePkgHost = hostSel.value;
    refreshPackages();
  });
  peerSel.addEventListener("change", () => {
    activePkgPeer = peerSel.value;
    refreshPackages();
  });
  catSel.addEventListener("change", () => {
    activePkgCat = catSel.value;
    refreshPackages();
  });
  sortSel.addEventListener("change", () => {
    activePkgSort = sortSel.value;
    refreshPackages();
  });
  queryInput.addEventListener("input", () => {
    activePkgQuery = queryInput.value;
    refreshPackages();
  });
  document.getElementById("suite-packages").addEventListener("click", (e) => {
    const tr = e.target.closest("tr[data-pkg-host]");
    if (!tr) return;
    activePkgHost = tr.dataset.pkgHost;
    hostSel.value = activePkgHost;
    refreshPackages();
  });
  document.getElementById("package-groups").addEventListener("click", (e) => {
    const btn = e.target.closest("button[data-group]");
    if (!btn) return;
    activePkgCat = activePkgCat === btn.dataset.group ? "" : btn.dataset.group;
    catSel.value = activePkgCat;
    refreshPackages();
  });

  // Same-binary receipt buttons & WASI jump
  document.getElementById("release-linux").addEventListener("click", () => {
    activeModeTarget = "linux";
    renderReleaseComparison("linux");
  });
  document.getElementById("release-wasm").addEventListener("click", () => {
    activeModeTarget = "wasm";
    renderReleaseComparison("wasm");
  });
  const wasiJump = document.getElementById("wasi-jump-rss");
  if (wasiJump) {
    wasiJump.addEventListener("click", () => {
      const study = document.getElementById("mode-study");
      if (study) study.open = true;
      activeModeTarget = "wasm";
      renderReleaseComparison("wasm");
    });
  }

  // Unified archive tab switcher
  document.getElementById("archive-tabs").addEventListener("click", (e) => {
    const btn = e.target.closest("[data-archive-tab]");
    if (!btn) return;
    const id = btn.dataset.archiveTab;
    document.querySelectorAll("[data-archive-tab]").forEach((b) => {
      const on = b.dataset.archiveTab === id;
      b.classList.toggle("active", on);
      b.setAttribute("aria-selected", String(on));
    });
    document.querySelectorAll("[data-archive-pane]").forEach((p) => {
      p.hidden = p.dataset.archivePane !== id;
    });
  });

  // Initial renders
  changeTarget(activeSuiteKey);
  renderReleaseComparison(activeModeTarget);
  renderReleaseTables();
  refreshPackages();
}

async function init() {
  updateThemeButton();
  document.getElementById("theme-toggle").addEventListener("click", () => {
    setTheme(getTheme() === "light" ? "dark" : "light");
  });

  const [benchRes, workloadsRes, rwRes] = await Promise.all([
    fetch("./data/benchmarks.json"),
    fetch("./data/release-workloads.json"),
    fetch("./data/realworld-npm100.json"),
  ]);
  DATA = await benchRes.json();
  WORKLOADS = await workloadsRes.json();
  RW_DATA = await rwRes.json();

  const tag = DATA.latestVersion;
  const cohortShort = (DATA.benchmarkCohort || tag).split("-").pop();
  document.getElementById("header-version").textContent = tag;
  document.getElementById("hero-release-link").href = `${REPO}/releases/tag/${tag}`;
  document.getElementById("footer-release-link").href = `${REPO}/releases/tag/${tag}`;
  document.getElementById("footer-release-link").textContent = `Release ${tag}`;
  document.getElementById("footer-audit-link").href = `${REPO}/blob/${DATA.sourceRef}/vm/docs/benchmarks/${cohortShort}/AUDIT-SUMMARY-${cohortShort}.md`;

  readInitialUrlState();
  initWorkloads();

  // History
  selectedVersionIdx = DATA.versionHistory.length - 1;
  renderHistory();
  const chart = document.getElementById("history-chart");
  chart.addEventListener("click", (e) => {
    const g = e.target.closest(".chart-node");
    if (!g) return;
    selectedVersionIdx = Number(g.dataset.idx);
    renderHistory();
  });
  chart.addEventListener("keydown", (e) => {
    if (e.key === "ArrowLeft") {
      selectedVersionIdx = Math.max(0, selectedVersionIdx - 1);
      renderHistory();
    } else if (e.key === "ArrowRight") {
      selectedVersionIdx = Math.min(DATA.versionHistory.length - 1, selectedVersionIdx + 1);
      renderHistory();
    }
  });
  new ResizeObserver(renderHistoryChart).observe(chart);

  // Quick Start & Hero Command
  renderQuickStart();
  document.getElementById("qs-copy").addEventListener("click", async () => {
    const active = QUICKSTART_SNIPPETS.find((s) => s.id === selectedQs) || QUICKSTART_SNIPPETS[0];
    try {
      await navigator.clipboard.writeText(active.code);
      const btn = document.getElementById("qs-copy");
      btn.textContent = "Copied!";
      setTimeout(() => {
        btn.textContent = "Copy";
      }, 1500);
    } catch {
      // Ignore offline
    }
  });

  selectedSdkTarget = detectDefaultSdkTarget();
  renderHeroCmd();
  hydrateReleaseAssets();

  // Render unified historical archive panes
  renderArchiveInterpreter();
  renderPlatformTabs();
  renderPlatformPanel();
  renderWasmSpotlight();
  renderRealWorld();
  renderCompilerMemory();
}

init().catch((err) => {
  console.error(err);
});
