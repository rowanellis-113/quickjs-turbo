const HERO_CMD_MODES = [
  { id: "docker", label: "Docker" },
  { id: "debug", label: "Debug" },
  { id: "sdk", label: "SDK" },
];

const SDK_DOWNLOAD_TARGETS = [
  {
    id: "linux-x86_64",
    title: "Linux x86-64 (glibc)",
    ext: ".tar.gz",
    filename: (tag) => `quickjs-turbo-${tag}-linux-x86_64-sdk.tar.gz`,
  },
  {
    id: "linux-aarch64",
    title: "Linux ARM64 (glibc)",
    ext: ".tar.gz",
    filename: (tag) => `quickjs-turbo-${tag}-linux-aarch64-sdk.tar.gz`,
  },
  {
    id: "linux-x86_64-musl",
    title: "Linux x86-64 (musl)",
    ext: ".tar.gz",
    filename: (tag) => `quickjs-turbo-${tag}-linux-x86_64-musl-sdk.tar.gz`,
  },
  {
    id: "linux-aarch64-musl",
    title: "Linux ARM64 (musl)",
    ext: ".tar.gz",
    filename: (tag) => `quickjs-turbo-${tag}-linux-aarch64-musl-sdk.tar.gz`,
  },
  {
    id: "macos-arm64",
    title: "macOS Apple Silicon",
    ext: ".tar.gz",
    filename: (tag) => `quickjs-turbo-${tag}-macos-arm64-sdk.tar.gz`,
  },
  {
    id: "macos-x86_64",
    title: "macOS Intel",
    ext: ".tar.gz",
    filename: (tag) => `quickjs-turbo-${tag}-macos-x86_64-sdk.tar.gz`,
  },
  {
    id: "windows-msvc-mt",
    title: "Windows x64 (/MT)",
    ext: ".zip",
    filename: (tag) => `quickjs-turbo-${tag}-windows-x86_64-msvc-mt-sdk.zip`,
  },
  {
    id: "windows-msvc-md",
    title: "Windows x64 (/MD)",
    ext: ".zip",
    filename: (tag) => `quickjs-turbo-${tag}-windows-x86_64-msvc-md-sdk.zip`,
  },
  {
    id: "windows-mingw",
    title: "Windows x64 (MinGW)",
    ext: ".zip",
    filename: (tag) => `quickjs-turbo-${tag}-windows-x86_64-mingw-sdk.zip`,
  },
  {
    id: "android-ndk",
    title: "Android NDK",
    ext: ".tar.gz",
    filename: (tag) => `quickjs-turbo-${tag}-android-ndk-sdk.tar.gz`,
  },
];

const QUICKSTART_SNIPPETS = [
  {
    id: "docker",
    label: "Docker",
    lang: "sh",
    filename: "run-docker.sh",
    code: `# Run local JS / ESM files directly via multi-arch GHCR image (amd64 + arm64)
docker run --rm -v "\${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -v "\${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -m app.mjs

# Debug with built-in Chrome DevTools inspector (loopback-only; open chrome://inspect)
docker run --rm -p 127.0.0.1:9229:9229 -v "\${PWD}:/work" \\
  ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js`,
  },
  {
    id: "cmake",
    label: "CMake",
    lang: "cmake",
    filename: "CMakeLists.txt",
    code: `# Set CMAKE_PREFIX_PATH to the unpacked SDK.
find_package(quickjs-turbo CONFIG REQUIRED)
# For vendored sources, replace find_package with
# add_subdirectory(vendor/quickjs-turbo/vm)

target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)`,
  },
  {
    id: "build",
    label: "Build",
    lang: "sh",
    filename: "build.sh",
    code: `# Configure and build native backend automatically (AUTO)
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/release --parallel

# Windows static CRT (/MT, KERNEL32.dll only):
# add -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`,
  },
  {
    id: "capi",
    label: "C API",
    lang: "c",
    filename: "embed.c",
    code: `#include "quickjs.h"

int main(void) {
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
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
    id: "wasm",
    label: "WASM32",
    lang: "sh",
    filename: "build-wasi.sh",
    code: `# WASI Release build (AUTO selects WASM32_TURBO)
cmake -S . -B build/wasi -G Ninja \\
  -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" \\
  -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel

# Compile-time downgrade to PORTABLE (CMake or C macro):
#   -DQJS_WASM_TAILCALL=OFF  or  -DCMAKE_C_FLAGS="-DQJS_WASM_TAILCALL=0"`,
  },
  {
    id: "bench",
    label: "Bench (Docker)",
    lang: "sh",
    filename: "reproduce-bench.sh",
    code: `# One-command Docker benchmark (V8-v7, micro56, JetStream & 100 npm pre-baked offline)
docker run --rm --cpuset-cpus=2 -v "\${PWD}:/src" -v qjs-bench-cache:/cache -v "\${PWD}/bench-out:/out" \\
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite all --mode all

# Or run natively on Linux / macOS / Windows:
python3 vm/tools/common/bench/bootstrap.py --suite v8,micro56 --mode native`,
  },
];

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

let DATA = null;
let RW_DATA = null;
let selectedHeroMetric = "v8v7";
let selectedPlatform = "linux-x86_64";
let selectedPeer = "node";
let selectedRwPeer = "ng";
let selectedRwCategory = "all";
let rwSearch = "";
let rwSort = "vs_ng";
let selectedVersionIdx = 0;
let selectedQs = "cmake";
let selectedHeroCmd = "sdk";
let selectedSdkTarget = "linux-x86_64";
let LIVE_RELEASE = null;

function getTheme() {
  return document.documentElement.getAttribute("data-theme") === "light"
    ? "light"
    : "dark";
}

function setTheme(theme) {
  document.documentElement.setAttribute("data-theme", theme);
  localStorage.setItem("qjs-turbo-theme", theme);
  updateThemeButton();
}

function updateThemeButton() {
  const btn = document.getElementById("theme-toggle");
  if (!btn) return;
  const isLight = getTheme() === "light";
  btn.textContent = isLight ? "☾ Dark" : "☀ Light";
  btn.setAttribute("aria-pressed", String(isLight));
}

function renderReleaseComparison(target) {
  const release = DATA.releaseComparison;
  const wasm = target === "wasm";
  const rows = release[target];
  const primary = rows.default;
  const baseline = rows.off;
  const labels = {
    default: wasm ? "AUTO (Tier-0)" : "TJIT + RJIT",
    off: wasm ? "JIT off" : "JIT off",
    ng: `QuickJS-NG ${release.ngVersion}`,
  };

  document.getElementById("release-build").textContent =
    `${release.version} · ${release.commit.slice(0, 8)} · ${release.date}`;
  document.getElementById("release-report").href =
    `https://github.com/rowanellis-113/quickjs-turbo/blob/${DATA.sourceRef}/${release.report}`;
  for (const key of ["linux", "wasm"]) {
    document.getElementById("release-" + key).setAttribute("aria-pressed", String(target === key));
  }

  const format = (n) => n.toLocaleString("en-US", {
    minimumFractionDigits: 1, maximumFractionDigits: 1,
  });
  function chart(field, title, caption) {
    const max = Math.max(...Object.values(rows).map((r) => r[field]));
    const bars = ["default", "off", "ng"].map((key) => {
      const n = rows[key][field];
      return `<div class="mode-row mode-${key}">
        <span>${labels[key]}</span>
        <span class="mode-track" aria-hidden="true"><span style="width:${100 * n / max}%"></span></span>
        <b class="mono">${format(n)}</b>
      </div>`;
    }).join("");
    return `<div class="mode-chart">
      <h3>${title}</h3>
      ${bars}
      <p>${caption}</p>
    </div>`;
  }

  const rss = primary.peakMiB - baseline.peakMiB;
  const setting = wasm ? "QJS_WASM_JIT=0" : "QJS_BASELINE_JIT=0";
  const note = wasm
    ? "Standalone AUTO stays on Tier-0 until a host binds L2 (QJS_WasmJitBindHost). RSS includes Wasmtime. We calculate differences before rounding."
    : "Peak RSS covers the whole CLI process. TJIT and RJIT are on by default.";
  const ratio = (peer) => {
    const value = primary.score / peer.score;
    return value.toFixed(Math.abs(value - 1) < 0.01 ? 3 : 2) + "×";
  };
  const memoryChange = (rss > 0 ? "+" : rss < 0 ? "−" : "") + format(Math.abs(rss));
  const keys = ["default", "off", "ng"];
  const scores = release.blocks[target];
  const headings = keys.map((key) => `<th scope="col" class="num">${labels[key]}</th>`).join("");
  const table = (title, cases, digits) => `
    <div class="table-wrap"><table>
      <thead><tr><th scope="col">${title}</th>${headings}</tr></thead>
      <tbody>${cases.map(([name, values]) =>
        `<tr><th scope="row">${name}</th>${values.map((v) =>
          `<td class="num">${v.toFixed(digits)}</td>`).join("")}</tr>`
      ).join("")}</tbody>
    </table></div>`;
  const samples = table("V8-v7 score ↑", scores.map((values, i) => [`Block ${i + 1}`, values]), 0);
  const calls = wasm ? "" : table("C → JS · ns/call ↓", [
    ["Leaf", release.calls.leaf],
    ["Captured add", release.calls.captured],
    ["Reactive thunk", release.calls.reactive],
    ["Property getter", release.calls.getter],
    ["Mount component", release.calls.mount],
    ["Five-case aggregate", release.calls.aggregate],
  ], 2);
  document.getElementById("release-results").innerHTML = `
    <div class="mode-charts">
      ${chart("score", "Median V8-v7 score ↑",
        `<strong>${ratio(baseline)}</strong> vs JIT off · ${ratio(rows.ng)} vs QuickJS-NG`)}
      ${chart("peakMiB", "Peak RSS in MiB ↓",
        `<strong>${memoryChange} MiB</strong> vs JIT off`)}
    </div>
    <div class="mode-note">
      <span>${note}</span>
      <code>${setting}</code>
    </div>
    <details class="compact-details mode-details">
      <summary>
        <span>Individual V8-v7 runs${wasm ? "" : " and C → JS calls"}</span>
        <span class="mono details-hint">Data ▾</span>
      </summary>
      <div class="details-body">
        <p>Each configuration starts in a fresh process. The order reverses after each block.</p>
        ${samples}
        ${wasm ? "" : `<p>Call times are medians of 32 blocks. The aggregate takes the geometric mean of five cases per block and excludes the JavaScript loop.</p>${calls}`}
      </div>
    </details>`;
}

function renderPeerSummary() {
  const metric = (id) => DATA.heroMetrics.find((m) => m.id === id).engines;
  const scores = metric("v8v7");
  const rss = new Map(metric("rss").map((e) => [e.id, e.value]));
  const times = new Map(metric("js17").map((e) => [e.id, e.value]));
  const turbo = scores.find((e) => e.id === "turbo");
  const peers = scores.filter((e) => e !== turbo);
  const names = {
    node: "Node.js --jitless",
    ng: "QuickJS-NG",
    bellard: "Bellard QuickJS",
    turbo: "QuickJS-Turbo",
  };
  const points = (n) => n.toLocaleString("en-US", {
    minimumFractionDigits: 1, maximumFractionDigits: 1,
  });
  const xMax = Math.ceil(Math.max(...rss.values()) / 100) * 100;
  const yMax = Math.ceil(Math.max(...scores.map((e) => e.value)) / 1000) * 1000;
  const ticks = (limit, count, axis) =>
    Array.from({ length: count + 1 }, (_, i) =>
      `<span class="tick tick-${axis}" style="--pos:${100 * i / count}%">${limit * i / count}</span>`
    ).join("");

  document.getElementById("comparison-build").textContent =
    `${DATA.benchmarkCohort} · ${DATA.executionMode} · Linux x86-64`;
  const select = document.getElementById("peer-select");
  select.innerHTML = peers.map((e) =>
    `<option value="${e.id}">${escapeHtml(e.label)}</option>`
  ).join("");

  const plot = document.getElementById("plot");
  plot.innerHTML = ticks(xMax, 5, "x") + ticks(yMax, 6, "y") +
    scores.map(({ id, value, label }) => {
      const desc = escapeHtml(`${label}, ${points(value)} points, ${rss.get(id).toFixed(1)} MiB`);
      const tag = id === "turbo" ? "span" : "button";
      const attrs = id === "turbo" ? 'role="img"' : `type="button" data-engine="${id}"`;
      return `<${tag} ${attrs} class="dot dot-${id}" title="${desc}" aria-label="${desc}"
        style="left:${100 * rss.get(id) / xMax}%; bottom:${100 * value / yMax}%">
        <span>${names[id]}</span>
      </${tag}>`;
    }).join("");

  const buttons = plot.querySelectorAll("button");
  function compare(id) {
    select.value = id;
    buttons.forEach((btn) =>
      btn.setAttribute("aria-pressed", String(btn.dataset.engine === id))
    );
    const peer = peers.find((e) => e.id === id);
    const ratio = turbo.value / peer.value;
    const delta = rss.get("turbo") - rss.get(id);
    const time = times.get("turbo");
    const otherTime = times.get(id);
    document.getElementById("peer-summary").innerHTML = `
      <div class="pair">
        <strong>${ratio.toFixed(2)}×</strong>
        <div>V8-v7 score<span>${points(turbo.value)} vs ${points(peer.value)}</span></div>
      </div>
      <div class="pair">
        <strong>${delta < 0 ? "−" : "+"}${Math.abs(100 * delta / rss.get(id)).toFixed(1)}%</strong>
        <div>Peak RSS<span>${rss.get("turbo").toFixed(1)} vs ${rss.get(id).toFixed(1)} MiB</span></div>
      </div>
      <p>JetStream-17 took <b>${time.toFixed(2)} ms</b> on Turbo and
        ${otherTime.toFixed(2)} ms on ${names[id]}.</p>`;
  }

  buttons.forEach((btn) =>
    btn.addEventListener("click", () => compare(btn.dataset.engine))
  );
  select.addEventListener("change", () => compare(select.value));
  compare("node");
}

function renderHero() {
  const ref = DATA.sourceRef || DATA.latestVersion;
  const shortVer = (DATA.benchmarkCohort || DATA.latestVersion).split("-").pop();
  document.getElementById("header-version").textContent = DATA.latestVersion;
  const releaseUrl = `https://github.com/rowanellis-113/quickjs-turbo/releases/tag/${DATA.latestVersion}`;
  const heroReleaseLink = document.getElementById("hero-release-link");
  if (heroReleaseLink) {
    heroReleaseLink.href = releaseUrl;
  }
  const footerReleaseLink = document.getElementById("footer-release-link");
  if (footerReleaseLink) {
    footerReleaseLink.href = releaseUrl;
    footerReleaseLink.textContent = `Release ${DATA.latestVersion}`;
  }
  const abiDocLink = document.getElementById("abi-doc-link");
  if (abiDocLink) {
    abiDocLink.href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${ref}/vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md`;
  }
  const footerAuditLink = document.getElementById("footer-audit-link");
  if (footerAuditLink) {
    footerAuditLink.href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${ref}/vm/docs/benchmarks/${shortVer}/AUDIT-SUMMARY-${shortVer}.md`;
  }
  const cmReceiptLink = document.getElementById("cm-receipt-link");
  if (cmReceiptLink && DATA.compilerMemory?.receipt) {
    cmReceiptLink.href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${ref}/${DATA.compilerMemory.receipt}`;
  }
  const reportLink = document.getElementById("hero-report-link");
  if (reportLink && DATA.heroComparison?.sourceDoc) {
    reportLink.href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${ref}/${DATA.heroComparison.sourceDoc}`;
  }
  const wasmReportLink = document.getElementById("wasm-report-link");
  if (wasmReportLink && DATA.platforms?.["wasm32-wasi"]?.sourceDoc) {
    wasmReportLink.href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${ref}/${DATA.platforms["wasm32-wasi"].sourceDoc}`;
  }

  const metrics = DATA.heroMetrics;
  const active = metrics.find((m) => m.id === selectedHeroMetric) || metrics[0];

  const tabsEl = document.getElementById("hero-metric-tabs");
  tabsEl.innerHTML = metrics
    .map(
      (m) => `
      <button type="button" role="tab" aria-selected="${m.id === active.id}"
        class="seg-btn sm ${m.id === active.id ? "active" : ""}" data-metric="${m.id}">
        ${m.tab}
      </button>`,
    )
    .join("");
  tabsEl.querySelectorAll(".seg-btn").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedHeroMetric = btn.dataset.metric;
      renderHero();
    });
  });

  document.getElementById("hero-title").textContent = active.title;
  document.getElementById("hero-cohort").textContent = active.subtitle;
  document.getElementById("hero-badge").textContent = active.badge;
  document.getElementById("hero-footnote").textContent = active.footnote;

  const maxVal = Math.max(...active.engines.map((e) => e.value));
  const nodeVal = active.engines.find((e) => e.id === "node")?.value;
  document.getElementById("hero-bars").innerHTML = active.engines
    .map((e) => {
      const pct = ((e.value / maxVal) * 100).toFixed(1);
      const cls =
        e.role === "turbo"
          ? "is-turbo"
          : e.role === "reference"
            ? "is-ref"
            : "";
      const formatted = e.value.toLocaleString("en-US", {
        maximumFractionDigits: e.value < 100 ? 2 : 1,
      });
      let tag = "";
      if (e.id === "turbo" && nodeVal) {
        if (active.id === "v8v7") {
          const diff = ((e.value / nodeVal - 1) * 100).toFixed(1);
          tag = `${diff >= 0 ? "+" : ""}${diff}% vs Node`;
        } else if (active.id === "micro56") {
          tag = `${(nodeVal / e.value).toFixed(2)}× vs Node`;
        } else if (active.id === "rss") {
          tag = `${(nodeVal / e.value).toFixed(1)}× Node/Turbo`;
        }
      }
      return `
        <div class="bar-row ${cls}">
          <div class="bar-meta">
            <span class="bar-name">${e.label}</span>
            <span class="bar-score">${formatted}${active.unit}${tag ? `<span class="bar-tag">${tag}</span>` : ""}</span>
          </div>
          <div class="bar-track">
            <div class="bar-fill" style="width: ${pct}%"></div>
          </div>
        </div>`;
    })
    .join("");
}

function renderPlatformTabs() {
  const wrap = document.getElementById("platform-tabs");
  wrap.innerHTML = Object.entries(DATA.platforms)
    .map(
      ([id, data]) => `
      <button type="button" role="tab" aria-selected="${id === selectedPlatform}"
        class="seg-btn ${id === selectedPlatform ? "active" : ""}" data-plat="${id}">
        ${PLATFORM_SHORT_LABELS[id] || data.title}
      </button>`,
    )
    .join("");
  wrap.querySelectorAll(".seg-btn").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedPlatform = btn.dataset.plat;
      renderPlatformTabs();
      renderPlatformPanel();
    });
  });
}

function renderV8SubtestChart(p, peer) {
  const allLabels = {
    node: "Node --jitless",
    bellard: "Bellard",
    portable: p.portableLabel || "Android Portable",
    linuxArm64: "Linux ARM64",
    stock: "Stock NG",
  };
  const sample = p.v8SubtestBars[0] || {};
  const labels = Object.fromEntries(
    Object.entries(allLabels).filter(([id]) => Number.isFinite(sample[id])),
  );
  const activePeer = labels[peer] ? peer : Object.keys(labels)[0];
  const bars = [...p.v8SubtestBars].sort(
    (a, b) => b.turbo / b[activePeer] - a.turbo / a[activePeer],
  );
  const maxScore = Math.max(...bars.map((b) => Math.max(b.turbo, b[activePeer])));
  const ahead = bars.filter((b) => b.turbo > b[activePeer]).length;

  const rowsHtml = bars
    .map((b) => {
      const turboPct = ((b.turbo / maxScore) * 100).toFixed(1);
      const peerPct = ((b[activePeer] / maxScore) * 100).toFixed(1);
      const ratio = b.turbo / b[activePeer];
      return `
        <div class="speedup-row">
          <span class="speedup-name" title="${b.name}">${b.name}</span>
          <div class="speedup-dual">
            <div class="dual-track"><div class="dual-fill-turbo" style="width:${turboPct}%"></div></div>
            <div class="dual-track"><div class="dual-fill-base" style="width:${peerPct}%"></div></div>
          </div>
          <span class="speedup-ratio ${ratio < 1 ? "below" : ""}">${ratio.toFixed(2)}×</span>
        </div>`;
    })
    .join("");

  return `
    <div class="panel-card">
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">V8-v7 Subtests</h3>
          <p class="panel-subtitle">Turbo vs ${labels[activePeer]} · higher scores are better</p>
        </div>
        <span class="badge ${ahead >= 4 ? "badge-green" : ""}">${ahead}/${bars.length} ahead</span>
      </div>
      <div class="segmented-tabs" role="tablist" aria-label="Reference engine">
        ${Object.entries(labels)
          .map(
            ([id, label]) => `
            <button type="button" role="tab" aria-selected="${activePeer === id}"
              class="seg-btn sm ${activePeer === id ? "active" : ""}" data-subtest-peer="${id}">
              ${label}
            </button>`,
          )
          .join("")}
      </div>
      <div class="speedup-bars">${rowsHtml}</div>
      <div class="legend-inline">
        <span><span class="legend-dot" style="background:var(--accent)"></span>QuickJS-Turbo</span>
        <span><span class="legend-dot" style="background:var(--bar-peer)"></span>${labels[activePeer]}</span>
      </div>
    </div>`;
}

function renderJetStreamCard(js) {
  if (!js) return "";
  const s = js.summary;
  const hasV8 = Number.isFinite(s.v8BodyMs);
  const hasBellard = Number.isFinite(s.bellardBodyMs);
  const hasPortable = Number.isFinite(s.portableBodyMs);
  const portableLabel = js.portableLabel || "Android Portable";
  const caseCount = js.cases.length;

  const topCases = js.cases
    .filter((c) => Number.isFinite(c.stock))
    .sort((a, b) => b.stock / b.turbo - a.stock / a.turbo)
    .slice(0, 6);

  const highlightTiles = topCases
    .map((c) => {
      const ratio = c.stock / c.turbo;
      return `
        <div class="js17-tile">
          <div class="js17-tile-name" title="${c.name}">${c.name}</div>
          <div class="js17-tile-row">
            <span class="js17-tile-ms">${c.turbo.toFixed(1)} ms</span>
            <span class="pill-speed">${ratio.toFixed(2)}× NG</span>
          </div>
        </div>`;
    })
    .join("");

  const rows = js.cases
    .map((c) => {
      const vsStock = Number.isFinite(c.stock) ? c.stock / c.turbo : null;
      const vsBel = hasBellard && Number.isFinite(c.bellard) ? c.bellard / c.turbo : null;
      const vsPort = hasPortable && Number.isFinite(c.portable) ? c.portable / c.turbo : null;
      const rowHasV8 = hasV8 && Number.isFinite(c.v8);
      const vsV8 = rowHasV8 ? c.v8 / c.turbo : null;
      return `
        <tr>
          <td class="mono">${c.name}</td>
          <td class="num">${c.stock?.toFixed(1) ?? "—"}</td>
          ${hasBellard ? `<td class="num">${c.bellard.toFixed(1)}</td>` : ""}
          ${hasPortable ? `<td class="num">${c.portable.toFixed(1)}</td>` : ""}
          <td class="num"><strong>${c.turbo.toFixed(1)}</strong></td>
          ${hasV8 ? `<td class="num">${rowHasV8 ? c.v8.toFixed(1) : "—"}</td>` : ""}
          <td class="num"><span class="pill-speed ${vsStock !== null && vsStock < 1.01 ? "pill-neutral" : ""}">${vsStock === null ? "—" : vsStock.toFixed(2) + "×"}</span></td>
          ${hasBellard ? `<td class="num"><span class="pill-speed ${vsBel < 1.01 ? "pill-neutral" : ""}">${vsBel.toFixed(2)}×</span></td>` : ""}
          ${hasPortable ? `<td class="num"><span class="pill-speed ${vsPort < 1.01 ? "pill-neutral" : ""}">${vsPort.toFixed(2)}×</span></td>` : ""}
          ${hasV8 ? `<td class="num"><span class="pill-speed ${vsV8 !== null && vsV8 < 1.0 ? "pill-neutral" : ""}">${vsV8 === null ? "—" : vsV8.toFixed(2) + "×"}</span></td>` : ""}
        </tr>`;
    })
    .join("");

  const badgePeer = hasBellard
    ? `${s.vsBellard.toFixed(2)}× Bel`
    : hasPortable
      ? `${s.vsPortable.toFixed(2)}× Portable`
      : "";

  const ratios = [s.vsStock === null ? "" : s.vsStock.toFixed(2) + "× NG", badgePeer]
    .filter(Boolean)
    .join(" · ");
  return `
    <div class="panel-card js17-card">
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">${js.title}</h3>
          <p class="panel-subtitle">${js.subtitle}</p>
        </div>
        <div class="js17-summary">
          <span class="badge badge-green">${s.turboBodyMs.toFixed(1)} ms (${ratios})</span>
          <span class="badge">${s.rssNote}</span>
        </div>
      </div>
      <div class="js17-highlights">${highlightTiles}</div>
      <details class="compact-details">
        <summary>
          <span>${caseCount} JetStream workloads (geomean ${s.turboBodyMs.toFixed(1)} ms vs ${s.stockBodyMs === null ? "incomplete NG cohort" : s.stockBodyMs.toFixed(1) + " ms NG"})</span>
          <span class="mono details-hint">Expand ▾</span>
        </summary>
        <div class="table-wrap" style="border:none; border-radius:0; box-shadow:none">
          <table>
            <thead>
              <tr>
                <th>Workload (ms ↓)</th>
                <th class="num">NG ${(DATA.upstream?.version || "0.18.0").split(".").slice(0, 2).join(".")}</th>
                ${hasBellard ? `<th class="num">Bellard</th>` : ""}
                ${hasPortable ? `<th class="num">${portableLabel}</th>` : ""}
                <th class="num">Turbo</th>
                ${hasV8 ? `<th class="num">Node --jitless</th>` : ""}
                <th class="num">vs NG</th>
                ${hasBellard ? `<th class="num">vs Bel</th>` : ""}
                ${hasPortable ? `<th class="num">vs Portable</th>` : ""}
                ${hasV8 ? `<th class="num">vs Node</th>` : ""}
              </tr>
            </thead>
            <tbody>
              ${rows}
              <tr class="js17-geomean-row">
                <td><strong>${caseCount}-Case Geomean</strong></td>
                <td class="num"><strong>${s.stockBodyMs?.toFixed(1) ?? "—"}</strong></td>
                ${hasBellard ? `<td class="num"><strong>${s.bellardBodyMs.toFixed(1)}</strong></td>` : ""}
                ${hasPortable ? `<td class="num"><strong>${s.portableBodyMs.toFixed(1)}</strong></td>` : ""}
                <td class="num"><strong style="color:var(--accent-bright)">${s.turboBodyMs.toFixed(1)}</strong></td>
                ${hasV8 ? `<td class="num"><strong>${s.v8BodyMs.toFixed(1)}</strong></td>` : ""}
                <td class="num"><span class="pill-speed">${s.vsStock === null ? "—" : s.vsStock.toFixed(2) + "×"}</span></td>
                ${hasBellard ? `<td class="num"><span class="pill-speed">${s.vsBellard.toFixed(2)}×</span></td>` : ""}
                ${hasPortable ? `<td class="num"><span class="pill-speed">${s.vsPortable.toFixed(2)}×</span></td>` : ""}
                ${hasV8 ? `<td class="num"><span class="pill-speed pill-neutral">${s.vsV8Pct.toFixed(1)}%</span></td>` : ""}
              </tr>
            </tbody>
          </table>
        </div>
      </details>
    </div>`;
}

function renderWasmFootprintCard(fp) {
  if (!fp) return "";
  const sizeRows = fp.binarySize
    .map(
      (r) => `
      <tr>
        <td>${r.id === "turbo" ? `<strong>${r.engine}</strong>` : r.engine}</td>
        <td class="num">${r.stripped_kib.toFixed(1)}</td>
        <td class="num">${r.gzip9_kib.toFixed(1)}</td>
        <td class="num">${r.id === "turbo" ? `<strong style="color:var(--accent-bright)">${r.opt_oz_gzip9_kib.toFixed(1)}</strong>` : r.opt_oz_gzip9_kib.toFixed(1)}</td>
        <td class="num">${r.init_pages}p (${r.init_kib})</td>
      </tr>`,
    )
    .join("");

  const turboSize = fp.binarySize.find((r) => r.id === "turbo");
  const portSize = fp.binarySize.find((r) => r.id === "portable");
  const ozDeltaKiB =
    turboSize && portSize
      ? typeof turboSize.opt_oz_gzip9_bytes === "number" &&
        typeof portSize.opt_oz_gzip9_bytes === "number"
        ? ((turboSize.opt_oz_gzip9_bytes - portSize.opt_oz_gzip9_bytes) / 1024).toFixed(1)
        : (turboSize.opt_oz_gzip9_kib - portSize.opt_oz_gzip9_kib).toFixed(1)
      : "0.0";

  const differences = fp.memoryWorkloads.map((row) => row.pages.turbo - row.pages.portable);
  const low = Math.min(...differences);
  const high = Math.max(...differences);
  const pageRange = low === high ? String(low) : `${low}–${high}`;
  const memRows = fp.memoryWorkloads
    .map((w) => {
      const l = w.linear;
      const p = w.pages;
      const turboPages = p ? p.turbo : Math.round(l.turbo * 16);
      const portPages = p ? p.portable : Math.round(l.portable * 16);
      const ngPages = p ? p.ng : Math.round(l.ng * 16);
      const vsNgPct = ((turboPages / ngPages - 1) * 100).toFixed(1);
      const deltaPages = turboPages - portPages;
      const deltaPort = (deltaPages / 16).toFixed(2);
      return `
      <tr>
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

  return `
    <div class="panel-card" style="margin-top: 14px">
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">Binary Size &amp; Linear Memory</h3>
          <p class="panel-subtitle">wasi-sdk-34 Clang 23.1.0 -O3 · 64 KiB pages · Wasmtime 48 peak RSS</p>
        </div>
        <span class="badge badge-green">+${ozDeltaKiB} KiB (-Oz+gz) · +${pageRange} pages vs Portable</span>
      </div>
      <div class="wasm-footprint-stack">
        <div class="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Binary Size (KiB ↓)</th>
                <th class="num">Stripped</th>
                <th class="num">gzip -9</th>
                <th class="num">-Oz + gz</th>
                <th class="num">Init Mem</th>
              </tr>
            </thead>
            <tbody>${sizeRows}</tbody>
          </table>
        </div>
        <div class="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Linear Peak (MiB ↓)</th>
                <th class="num">NG</th>
                <th class="num">Bel</th>
                <th class="num">Port</th>
                <th class="num">Turbo</th>
                <th class="num">vs Port</th>
                <th class="num">vs NG</th>
                <th class="num">WT RSS</th>
              </tr>
            </thead>
            <tbody>${memRows}</tbody>
          </table>
        </div>
      </div>
    </div>`;
}

function renderWasmSpotlight() {
  const host = document.getElementById("wasm-spotlight");
  const p = DATA.platforms["wasm32-wasi"];
  if (!host || !p) return;

  const statsHtml = p.headlineStats
    .map(
      (s) => `
      <div class="kpi-card">
        <div class="kpi-value accent">${s.value}</div>
        <div class="kpi-title">${s.label}</div>
        <div class="kpi-label">${s.sub}</div>
      </div>`,
    )
    .join("");

  host.innerHTML = `
    <div class="kpi-strip kpi-compact" style="margin-top: 0">${statsHtml}</div>
    ${renderWasmFootprintCard(p.wasmFootprint)}`;

  const openTabBtn = document.getElementById("wasm-open-tab");
  if (openTabBtn) {
    openTabBtn.addEventListener("click", () => {
      selectedPlatform = "wasm32-wasi";
      renderPlatformTabs();
      renderPlatformPanel();
      document.getElementById("platforms")?.scrollIntoView({ behavior: "smooth" });
    });
  }
}

function renderCallComparison(p) {
  const c = p.calls;
  if (!c) return "";
  const shortVersion = (tag) => tag.split("-").pop().replace(/^turbo/, "Turbo");
  const current = shortVersion(DATA.benchmarkCohort);
  const previous = shortVersion(DATA.versionHistory.at(-2).version);
  const delta = (c.turbo / c.previous - 1) * 100;
  const change = `${delta > 0 ? "+" : ""}${delta.toFixed(2)}%`;
  const href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${DATA.sourceRef}/${c.report}`;
  return `
    <div class="panel-card call-comparison">
      <div>
        <h3 class="panel-title">C → JS${p.wasmFootprint ? " · Wasmtime" : ""}</h3>
        <p class="panel-subtitle">Five cases · median across ${c.blocks} blocks · ns/call · lower is better</p>
        <a class="link-accent" href="${href}" target="_blank" rel="noopener">Case results ↗</a>
      </div>
      <dl>
        <div><dt>${current}</dt><dd class="accent">${c.turbo.toFixed(2)}</dd></div>
        <div><dt>${previous}</dt><dd>${c.previous.toFixed(2)}</dd></div>
        <div><dt>Time change</dt><dd>${change}</dd></div>
        <div><dt>Stock NG</dt><dd>${c.ng.toFixed(2)}</dd></div>
      </dl>
    </div>`;
}

function renderPlatformPanel() {
  const p = DATA.platforms[selectedPlatform];
  const panel = document.getElementById("platform-panel");

  const statsHtml = p.headlineStats
    .map(
      (s) => `
      <div class="kpi-card">
        <div class="kpi-value accent">${s.value}</div>
        <div class="kpi-title">${s.label}</div>
        <div class="kpi-label">${s.sub}</div>
      </div>`,
    )
    .join("");

  const targetedRows = p.targetedSpeedups
    .map(
      (r) => `
      <tr>
        <td>${r.name}</td>
        <td class="num">${r.before}</td>
        <td class="num"><strong>${r.after}</strong></td>
        <td class="num"><span class="pill-speed ${r.speedup !== null && r.speedup < 1 ? "pill-neutral" : ""}">${r.speedup === null ? "—" : r.speedup.toFixed(2) + "×"}</span></td>
      </tr>`,
    )
    .join("");

  panel.innerHTML = `
    <div class="cohort-bar">
      <div class="cohort-meta">
        <strong class="mono">${p.backend}</strong>
        <span class="cohort-sep">·</span>
        <span style="color:var(--text-muted)">${p.toolchain}</span>
      </div>
      <div class="cohort-meta">
        <span class="badge">${p.baselineLabel}</span>
        <a class="mono link-accent" style="font-size:12px"
           href="https://github.com/rowanellis-113/quickjs-turbo/blob/${p.sourceRef || DATA.sourceRef || DATA.latestVersion}/${p.sourceDoc}"
           target="_blank" rel="noopener">${p.sourceDoc.split("/").pop()} ↗</a>
      </div>
    </div>

    <div class="platform-stats${p.headlineStats.length === 4 ? " cols-4 kpi-compact" : ""}">${statsHtml}</div>

    <div class="two-col">
      ${renderV8SubtestChart(p, selectedPeer)}

      <div class="table-wrap">
        <table>
          <thead>
            <tr>
              <th>Workload</th>
              <th class="num">Reference</th>
              <th class="num">Turbo</th>
              <th class="num">Ratio</th>
            </tr>
          </thead>
          <tbody>${targetedRows}</tbody>
        </table>
      </div>
    </div>

    ${renderCallComparison(p)}

    ${renderJetStreamCard(p.jetstream17)}

    ${renderWasmFootprintCard(p.wasmFootprint)}

    ${
      p.note
        ? `<details class="compact-details" style="margin-top: 14px">
             <summary>
               <span>Method and SHA-256 hashes</span>
               <span class="mono details-hint">Details ▾</span>
             </summary>
             <div class="details-body">${p.note}</div>
           </details>`
        : ""
    }
  `;

  panel.querySelectorAll("[data-subtest-peer]").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedPeer = btn.dataset.subtestPeer;
      renderPlatformPanel();
    });
  });
}

function renderCompilerMemory() {
  const cm = DATA.compilerMemory;
  const grid = document.getElementById("compiler-memory-grid");
  if (!cm || !grid) return;

  const shortVer =
    cm.receipt?.match(/\/(turbo\.\d+)\//)?.[1] ||
    (DATA.benchmarkCohort || DATA.latestVersion).split("-").pop();
  const ngVer =
    cm.upstreamVersion ||
    (DATA.benchmarkCohort || "").replace(/^v/, "").split("-turbo.")[0] ||
    DATA.upstream?.version ||
    "0.17.0";
  const baselineSuffix =
    `v${ngVer}-${shortVer}` !== DATA.latestVersion
      ? ` · ${shortVer} baseline`
      : "";

  document.getElementById("cm-subtitle").textContent =
    `Retained heap after std.gc() · ${cm.platform}${baselineSuffix}`;

  const fmtMiB = (bytes) => (bytes / (1024 * 1024)).toFixed(2) + " MiB";

  grid.innerHTML = cm.bundles
    .map((b) => {
      const maxB = Math.max(b.bellardBytes, b.ngBytes, b.turboBytes);
      const rows = [
        {
          label: `QuickJS-Turbo (${shortVer})`,
          bytes: b.turboBytes,
          cls: "is-turbo",
        },
        { label: `QuickJS-NG ${ngVer}`, bytes: b.ngBytes, cls: "" },
        { label: "Bellard QuickJS 2026-06-04", bytes: b.bellardBytes, cls: "" },
      ];
      const ngRssMiB = (b.ngRssAnonKiB / 1024).toFixed(1);
      const turboRssMiB = (b.turboRssAnonKiB / 1024).toFixed(1);
      return `
        <article class="cm-card">
          <div class="cm-head">
            <div>
              <div class="cm-name">${b.name}</div>
              <div class="cm-src">${b.sourceKiB.toFixed(1)} KiB source</div>
            </div>
            <span class="badge badge-green">${b.deltaVsNgPct.toFixed(1)}% vs NG</span>
          </div>
          <div class="cm-bars">
            ${rows
              .map(
                (r) => `
              <div class="cm-bar-row ${r.cls}">
                <div class="cm-bar-meta">
                  <span>${r.label}</span>
                  <span class="mono cm-val">${fmtMiB(r.bytes)}</span>
                </div>
                <div class="bar-track">
                  <div class="bar-fill" style="width:${((r.bytes / maxB) * 100).toFixed(1)}%"></div>
                </div>
              </div>`,
              )
              .join("")}
          </div>
          <div class="cm-foot">
            <span>RssAnon ${ngRssMiB} → ${turboRssMiB} MiB (NG → ${shortVer})</span>
            <span>${b.turboCompileMs.toFixed(1)} ms</span>
          </div>
        </article>`;
    })
    .join("");
}

function renderHistoryChart() {
  const chart = document.getElementById("history-chart");
  const items = DATA.versionHistory;
  const hadFocus = chart.contains(document.activeElement);
  const height = 244;
  const left = 38;
  const right = chart.clientWidth < 400 ? 12 : 24;
  const top = 28;
  const bottom = height - 52;
  const width = Math.max(
    chart.clientWidth,
    left + right + 28 * (items.length - 1),
  );
  const step = (width - left - right) / Math.max(1, items.length - 1);
  const xAt = (index) => left + index * step;
  const yAt = (score) =>
    bottom - ((score - 800) / (2600 - 800)) * (bottom - top);

  const grid = [1000, 1500, 2000, 2500]
    .map(
      (score) => `
      <line x1="${left}" y1="${yAt(score)}" x2="${width - right}" y2="${yAt(score)}" stroke="var(--chart-grid)" />
      <text x="${left - 8}" y="${yAt(score) + 4}" text-anchor="end" fill="var(--text-dim)" font-size="11">${score}</text>`,
    )
    .join("");

  const stockScore = (item) => item.baselineV8Score || items[0].v8Score;
  const line = items
    .map((d, i) => `${i ? "L" : "M"}${xAt(i)},${yAt(d.v8Score)}`)
    .join(" ");
  const stock = items
    .map((d, i) => `${i ? "L" : "M"}${xAt(i)},${yAt(stockScore(d))}`)
    .join(" ");
  const end = xAt(items.length - 1);

  const groups = [];
  for (let first = 0; first < items.length;) {
    const version = items[first].baselineVersion;
    let last = first;
    while (
      last + 1 < items.length &&
      items[last + 1].baselineVersion === version
    )
      last++;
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
      const tick = d.isBaseline
        ? "NG"
        : (step >= 64 ? "turbo." : ".") + release;
      const score = d.v8Score.toLocaleString("en-US", {
        maximumFractionDigits: 1,
      });
      const fill = d.isBaseline
        ? "var(--chart-base-dot)"
        : active
          ? "var(--accent-bright)"
          : "var(--accent)";
      return `
        <g class="chart-node" data-idx="${i}" role="radio" aria-checked="${active}" tabindex="${active ? 0 : -1}"
          aria-label="${d.version}, ${score} points">
          <title>${d.version} · ${score} points</title>
          <circle class="point-ring" cx="${x}" cy="${y}" r="11" fill="${active ? "var(--accent-soft)" : "transparent"}" />
          <circle cx="${x}" cy="${y}" r="${active ? 5.5 : 4}" fill="${fill}" stroke="var(--bg-card)" stroke-width="2" />
          ${
            active
              ? `<text x="${x}" y="${y - 14}" text-anchor="${i === items.length - 1 ? "end" : "middle"}"
                 fill="var(--accent-bright)" font-size="12" font-weight="700">${score}</text>`
              : ""
          }
          <text x="${x}" y="${height - 29}" text-anchor="middle" fill="${active ? "var(--text)" : "var(--text-muted)"}"
            font-size="11" font-weight="${active ? 700 : 400}">${tick}</text>
        </g>`;
    })
    .join("");

  chart.innerHTML = `
    <svg class="chart-svg" width="${width}" height="${height}" role="radiogroup" aria-label="Release to inspect">
      <defs>
        <linearGradient id="turboArea" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0%" stop-color="#f59e0b" stop-opacity="0.22" />
          <stop offset="100%" stop-color="#f59e0b" stop-opacity="0.0" />
        </linearGradient>
      </defs>
      ${grid}
      <path d="${line} L${end},${bottom} L${left},${bottom} Z" fill="url(#turboArea)" />
      <path d="${stock}" fill="none" stroke="var(--chart-base-dot)" stroke-width="1.5" stroke-dasharray="4 4" />
      <text x="${end}" y="${yAt(stockScore(items[items.length - 1])) - 6}" text-anchor="end"
        fill="var(--chart-base-dot)" font-size="11">Stock NG</text>
      <path d="${line}" fill="none" stroke="var(--accent)" stroke-width="2.5" stroke-linejoin="round" />
      ${nodes}
      ${groups.join("")}
    </svg>`;
  if (hadFocus)
    chart
      .querySelector('[aria-checked="true"]')
      ?.focus({ preventScroll: true });
}

function renderHistory() {
  renderHistoryChart();
  const baseline = DATA.versionHistory[0];
  const current = DATA.versionHistory[selectedVersionIdx];

  const baseVer = current.baselineVersion || "0.15.1";
  const baseV8Score = current.baselineV8Score || baseline.v8Score;
  const pctGain = (
    ((current.v8Score - baseV8Score) / baseV8Score) *
    100
  ).toFixed(1);
  document.getElementById("history-gain-badge").textContent = current.isBaseline
    ? `Baseline (NG ${baseVer})`
    : `+${pctGain}% vs NG ${baseVer}`;

  const rssLine = current.peakRssKiB
    ? `${(current.peakRssKiB / 1024).toFixed(1)} MiB`
    : "—";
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
    <p style="margin: 0 0 10px; font-size: 13px; color: var(--text-muted)">${current.summary}</p>
    <div class="inspector-kpis">
      <div class="mini-tile">
        <div class="mini-tile-name">V8-v7</div>
        <div class="mini-tile-val" style="color:var(--accent-bright)">${current.v8Score.toLocaleString("en-US", { minimumFractionDigits: 1, maximumFractionDigits: 1 })}</div>
      </div>
      <div class="mini-tile">
        <div class="mini-tile-name">vs Node</div>
        <div class="mini-tile-val">${current.ratioVsV8.toFixed(1)}%</div>
      </div>
      <div class="mini-tile">
        <div class="mini-tile-name">Peak RSS</div>
        <div class="mini-tile-val">${rssLine}</div>
      </div>
    </div>
    <div class="subtest-pills">${subtestPills}</div>
  `;
}

function escapeHtml(text) {
  return text
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;");
}

function span(cls, text) {
  return `<span class="tok-${cls}">${escapeHtml(text)}</span>`;
}

function highlightCode(code, lang) {
  const tokenizers = {
    cmake:
      /(#[^\n]*)|(\b[a-z_][a-z0-9_]*)(?=\s*\()|\b(PRIVATE|PUBLIC|INTERFACE|CONFIG|REQUIRED)\b|([A-Za-z0-9_-]+::[A-Za-z0-9_-]+)|([A-Za-z0-9_.-]+\/[A-Za-z0-9_./-]+)/g,
    sh: /(#[^\n]*)|(^|\n)(cmake|bash|python3|ninja)\b|(-D)([A-Z0-9_]+)(=)([^\s]+)|(\s)(--?[A-Za-z][A-Za-z0-9-]*)|([A-Za-z0-9_.-]+\/[A-Za-z0-9_./-]+)/g,
    c: /(\/\*[\s\S]*?\*\/|\/\/[^\n]*)|(#[a-z]+)|("(?:[^"\\]|\\.)*")|\b(void|const|return|int|static|struct|if|else)\b|\b(QJSTurboOptions|JSRuntime|JSContext|JSValue)\b|\b(QJS_TURBO_OFF|QJS_TURBO_ON|NULL)\b|\b([A-Za-z_][A-Za-z0-9_]*)(?=\s*\()|(\.)([A-Za-z_][A-Za-z0-9_]*)|\b(\d+)\b/g,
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
      else if (m[4])
        out +=
          span("kw", m[4]) +
          span("type", m[5]) +
          escapeHtml(m[6]) +
          span("str", m[7]);
      else if (m[9]) out += escapeHtml(m[8]) + span("kw", m[9]);
      else if (m[10]) out += span("str", m[10]);
    } else if (lang === "c") {
      if (m[1]) out += span("comment", m[1]);
      else if (m[2]) out += span("kw", m[2]);
      else if (m[3]) out += span("str", m[3]);
      else if (m[4]) out += span("kw", m[4]);
      else if (m[5]) out += span("type", m[5]);
      else if (m[6]) out += span("num", m[6]);
      else if (m[7]) out += span("fn", m[7]);
      else if (m[8]) out += escapeHtml(m[8]) + span("prop", m[9]);
      else if (m[10]) out += span("num", m[10]);
    }
    last = m.index + m[0].length;
  }
  if (last < code.length) out += escapeHtml(code.slice(last));
  return out;
}

function renderQuickStart() {
  const tabs = document.getElementById("qs-tabs");
  tabs.innerHTML = QUICKSTART_SNIPPETS.map(
    (s) => `
      <button type="button" role="tab" aria-selected="${s.id === selectedQs}"
        class="seg-btn sm ${s.id === selectedQs ? "active" : ""}" data-qs="${s.id}">
        ${s.label}
      </button>`,
  ).join("");
  tabs.querySelectorAll(".seg-btn").forEach((btn) => {
    btn.addEventListener("click", () => {
      selectedQs = btn.dataset.qs;
      renderQuickStart();
    });
  });

  const active =
    QUICKSTART_SNIPPETS.find((s) => s.id === selectedQs) ||
    QUICKSTART_SNIPPETS[0];
  document.getElementById("qs-filename").textContent = active.filename;
  document.getElementById("qs-code").innerHTML = highlightCode(
    active.code,
    active.lang,
  );
}

function getRwNgShort() {
  const fromRw = RW_DATA?.upstream?.quickjs_ng?.match(/(\d+\.\d+)/)?.[1];
  const fromData = DATA?.upstream?.version?.split(".").slice(0, 2).join(".");
  return fromRw || fromData || "0.18";
}

function getRwPeers() {
  const ngShort = getRwNgShort();
  return [
    { id: "ng", label: "vs QuickJS-NG", short: `QuickJS-NG ${ngShort}`, ratioKey: "vs_ng", msKey: "ng_ms" },
    { id: "bellard", label: "vs Bellard", short: "Bellard QuickJS", ratioKey: "vs_bellard", msKey: "bellard_ms" },
    { id: "node", label: "vs Node --jitless", short: "Node --jitless", ratioKey: "vs_node", msKey: "node_ms" },
  ];
}

const RW_SORTS = [
  { id: "vs_ng", label: "vs NG" },
  { id: "vs_bellard", label: "vs Bellard" },
  { id: "vs_node", label: "vs Node" },
  { id: "turbo_ms", label: "Fastest" },
  { id: "name", label: "A–Z" },
];

function formatRatio(val) {
  return val == null ? "—" : `${val.toFixed(2)}×`;
}

function buildRwDistSvg(packages, peer) {
  const isNode = peer.id === "node";
  const minX = isNode ? 0.24 : 0.68;
  const maxX = isNode ? 6.0 : 3.3;
  const ticks = isNode ? [0.25, 0.5, 1.0, 2.0, 4.0] : [0.75, 1.0, 1.5, 2.0, 3.0];
  const W = 460;
  const H = 86;
  const padL = 18;
  const padR = 18;
  const plotW = W - padL - padR;
  const logMin = Math.log2(minX);
  const logSpan = Math.log2(maxX) - logMin;
  const toX = (ratio) => {
    const clamped = Math.max(minX, Math.min(maxX, ratio));
    return padL + ((Math.log2(clamped) - logMin) / logSpan) * plotW;
  };

  const valid = packages
    .map((p, idx) => ({ pkg: p, idx, ratio: p[peer.ratioKey] }))
    .filter((d) => typeof d.ratio === "number" && d.ratio > 0);
  const ratios = valid.map((d) => d.ratio).sort((a, b) => a - b);
  const mid = ratios.length ? ratios[Math.floor(ratios.length / 2)] : 1;
  const minR = ratios.length ? ratios[0] : 1;
  const maxR = ratios.length ? ratios[ratios.length - 1] : 1;
  const x1 = toX(1.0);

  const gridLines = ticks
    .map((tk) => {
      const x = toX(tk);
      const isOne = tk === 1.0;
      const lbl = tk >= 1 ? `${tk.toFixed(tk === 1 ? 1 : 0)}×` : `${tk}×`;
      return `
        <line x1="${x.toFixed(1)}" y1="10" x2="${x.toFixed(1)}" y2="62"
          stroke="${isOne ? "var(--accent-bright)" : "var(--chart-grid)"}"
          stroke-width="${isOne ? 1.25 : 1}"
          ${isOne ? 'stroke-dasharray="3,2" opacity="0.8"' : ""} />
        <text x="${x.toFixed(1)}" y="77" text-anchor="middle" font-size="9.5"
          fill="${isOne ? "var(--accent-bright)" : "var(--text-dim)"}">${lbl}</text>`;
    })
    .join("");

  const dots = valid
    .map(({ pkg, idx, ratio }) => {
      const x = toX(ratio);
      const lane = ((idx * 37) % 11) - 5;
      const y = 36 + lane * 3.8;
      const matchCat =
        selectedRwCategory === "all" || pkg.category === selectedRwCategory;
      const fill =
        ratio >= 1.5
          ? "var(--accent-bright)"
          : ratio >= 1.0
            ? "var(--green)"
            : "var(--bar-peer)";
      const opacity = matchCat ? (ratio >= 1.0 ? 0.92 : 0.72) : 0.16;
      const r = matchCat && selectedRwCategory !== "all" ? 3.8 : 3.0;
      const tip = `${pkg.name} (${pkg.category}) · ${pkg.turbo_ms.toFixed(2)} ms · ${ratio.toFixed(2)}× ${peer.short}`;
      return `<circle cx="${x.toFixed(1)}" cy="${y.toFixed(1)}" r="${r}" fill="${fill}" opacity="${opacity}"${
        matchCat && selectedRwCategory !== "all"
          ? ' stroke="var(--bg-card)" stroke-width="0.9"'
          : ""
      }><title>${escapeHtml(tip)}</title></circle>`;
    })
    .join("");

  return {
    svg: `
      <svg class="rw-dist-svg" viewBox="0 0 ${W} ${H}" role="img"
        aria-label="100-library speedup distribution ${peer.label}">
        ${gridLines}
        <line x1="${padL}" y1="62" x2="${W - padR}" y2="62" stroke="var(--border)" stroke-width="1" />
        <text x="${(x1 + 4).toFixed(1)}" y="17" font-size="9" fill="var(--accent-bright)">faster →</text>
        ${dots}
      </svg>`,
    minR,
    mid,
    maxR,
  };
}

function getFilteredRwPackages() {
  if (!RW_DATA) return [];
  const q = rwSearch.trim().toLowerCase();
  const list = RW_DATA.packages.filter((p) => {
    if (selectedRwCategory !== "all" && p.category !== selectedRwCategory) {
      return false;
    }
    if (
      q &&
      !p.name.toLowerCase().includes(q) &&
      !p.category.toLowerCase().includes(q)
    ) {
      return false;
    }
    return true;
  });
  const numDesc = (a, b, key) => {
    const av = a[key] == null ? -1 : a[key];
    const bv = b[key] == null ? -1 : b[key];
    return bv - av || a.name.localeCompare(b.name);
  };
  if (rwSort === "name") {
    list.sort((a, b) => a.name.localeCompare(b.name));
  } else if (rwSort === "turbo_ms") {
    list.sort((a, b) => a.turbo_ms - b.turbo_ms);
  } else {
    list.sort((a, b) => numDesc(a, b, rwSort));
  }
  return list;
}

function renderRwTableRows() {
  const tbody = document.getElementById("rw-table-body");
  const countEl = document.getElementById("rw-match-count");
  const hintEl = document.getElementById("rw-drawer-hint");
  if (!tbody || !RW_DATA) return;
  const rows = getFilteredRwPackages();
  if (countEl) {
    countEl.textContent = `${rows.length} / ${RW_DATA.totalPackages}`;
  }
  if (hintEl) {
    const scope =
      selectedRwCategory === "all"
        ? `${RW_DATA.totalPackages} libraries`
        : `${selectedRwCategory} (${rows.length})`;
    hintEl.textContent = `${scope} · Expand ▾`;
  }
  tbody.innerHTML = rows
    .map((p) => {
      const pill = (v) => {
        if (v == null) return '<span class="pill-speed pill-neutral">—</span>';
        return `<span class="pill-speed ${v >= 1.0 ? "" : "pill-neutral"}">${v.toFixed(2)}×</span>`;
      };
      return `
        <tr>
          <td class="mono"><strong>${escapeHtml(p.name)}</strong></td>
          <td>${escapeHtml(p.category)}</td>
          <td class="num"><strong>${p.turbo_ms.toFixed(2)}</strong></td>
          <td class="num">${p.ng_ms.toFixed(2)}</td>
          <td class="num">${p.bellard_ms == null ? "—" : p.bellard_ms.toFixed(2)}</td>
          <td class="num">${p.node_ms.toFixed(2)}</td>
          <td class="num">${pill(p.vs_ng)}</td>
          <td class="num">${pill(p.vs_bellard)}</td>
          <td class="num">${pill(p.vs_node)}</td>
        </tr>`;
    })
    .join("");
}

function renderRealWorld() {
  const section = document.getElementById("realworld");
  if (!section || !RW_DATA) return;

  const ov = RW_DATA.overall;
  const up = RW_DATA.upstream;
  const rwPeers = getRwPeers();
  const ngShort = getRwNgShort();
  const peer = rwPeers.find((p) => p.id === selectedRwPeer) || rwPeers[0];
  const nodeDisplay = ov.vs_node_display || `~${Math.round(ov.vs_node * 100)}%`;

  const subtitleEl = document.getElementById("rw-subtitle");
  if (subtitleEl) {
    subtitleEl.textContent = `${RW_DATA.verifiedCount} package digests matched Node.js · ${RW_DATA.platform}. Upstream tests ran on ${RW_DATA.upstream.cohort}.`;
  }

  const ref = DATA?.sourceRef || DATA?.site?.repoRef || "main";
  const reportLink = document.getElementById("rw-report-link");
  if (reportLink && RW_DATA.reportDoc) {
    reportLink.href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${ref}/${RW_DATA.reportDoc}`;
  }

  // Peer tabs
  const tabsEl = document.getElementById("rw-peer-tabs");
  if (tabsEl) {
    tabsEl.innerHTML = rwPeers.map(
      (p) => `
        <button type="button" role="tab" aria-selected="${p.id === peer.id}"
          class="seg-btn sm ${p.id === peer.id ? "active" : ""}" data-rw-peer="${p.id}">
          ${p.label}
        </button>`,
    ).join("");
    tabsEl.querySelectorAll(".seg-btn").forEach((btn) => {
      btn.addEventListener("click", () => {
        selectedRwPeer = btn.dataset.rwPeer;
        rwSort =
          rwPeers.find((p) => p.id === selectedRwPeer)?.ratioKey || "vs_ng";
        renderRealWorld();
      });
    });
  }

  // 4-card KPI strip
  const kpisEl = document.getElementById("rw-kpis");
  if (kpisEl) {
    kpisEl.innerHTML = `
      <div class="kpi-card">
        <div class="kpi-value accent">${ov.vs_ng.toFixed(2)}×</div>
        <div class="kpi-title">vs QuickJS-NG ${ngShort}</div>
        <div class="kpi-label">${ov.wins_vs_ng}/${RW_DATA.totalPackages} faster · ${ov.turbo_ms.toFixed(1)} vs ${ov.ng_ms.toFixed(1)} ms</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-value">${ov.vs_bellard.toFixed(2)}×</div>
        <div class="kpi-title">vs Bellard QuickJS</div>
        <div class="kpi-label" title="${escapeHtml(ov.bellard_skip_reason || "")}">${ov.wins_vs_bellard}/${ov.bellard_completed} faster · 1 failure (<code>p-queue</code>)</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-value">${escapeHtml(nodeDisplay)}</div>
        <div class="kpi-title">of Node --jitless</div>
        <div class="kpi-label">${ov.rss_ratio_vs_node.toFixed(1)}× Node/Turbo RSS · ${ov.turbo_rss_mib.toFixed(1)} vs ${ov.node_rss_mib.toFixed(1)} MiB</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-value green">${RW_DATA.verifiedCount}/${RW_DATA.totalPackages}</div>
        <div class="kpi-title">Digests matching Node v24</div>
        <div class="kpi-label">${up.cohort} · ${up.suiteCount} suites · ${up.totalAssertions.toLocaleString("en-US")} PASS</div>
      </div>`;
  }

  // Left card: 12 Categories sorted by active peer
  const cats = [...RW_DATA.categories].sort(
    (a, b) => b[peer.ratioKey] - a[peer.ratioKey],
  );
  const maxCatRatio = Math.max(1.15, ...cats.map((c) => c[peer.ratioKey]));
  const catWins = cats.filter((c) => c[peer.ratioKey] >= 1.0).length;
  const refPct = ((1.0 / maxCatRatio) * 100).toFixed(1);

  const catsPanel = document.getElementById("rw-categories-panel");
  if (catsPanel) {
    catsPanel.innerHTML = `
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">12 categories ${escapeHtml(peer.label)}</h3>
          <p class="panel-subtitle">Geometric mean of reference time / Turbo time · select to filter</p>
        </div>
        <div style="display:flex; gap:6px; align-items:center">
          ${
            selectedRwCategory !== "all"
              ? '<button type="button" class="rw-clear-btn" id="rw-clear-cat">Clear</button>'
              : ""
          }
          <span class="badge ${catWins === cats.length ? "badge-green" : ""}">${catWins}/${cats.length} ≥ 1.0×</span>
        </div>
      </div>
      <div class="rw-cat-list">
        ${cats
          .map((c) => {
            const ratio = c[peer.ratioKey];
            const turboPct = Math.max(4, (ratio / maxCatRatio) * 100).toFixed(1);
            const active = selectedRwCategory === c.name;
            const below = ratio < 1.0;
            const tip = `${c.name} (${c.count} libs) · Turbo ${c.turbo_ms.toFixed(1)} ms vs ${peer.short} ${c[peer.msKey].toFixed(1)} ms (${ratio.toFixed(2)}×)`;
            return `
              <button type="button" class="rw-cat-row ${active ? "is-active" : ""}"
                data-rw-cat="${escapeHtml(c.name)}" aria-pressed="${active}" title="${escapeHtml(tip)}">
                <span class="rw-cat-label">
                  <span class="rw-cat-name">${escapeHtml(c.name)}</span>
                  <span class="rw-cat-count">${c.count}</span>
                </span>
                <span class="rw-cat-dual">
                  <span class="rw-cat-track">
                    <span class="rw-cat-fill ${below ? "is-below" : ""}" style="width: ${turboPct}%"></span>
                    <span class="rw-cat-ref" style="left: ${refPct}%"></span>
                  </span>
                  <span class="rw-cat-track">
                    <span class="rw-cat-peer-fill" style="width: ${refPct}%"></span>
                  </span>
                </span>
                <span class="rw-cat-ratio ${below ? "is-below" : ""}">${ratio.toFixed(2)}×</span>
              </button>`;
          })
          .join("")}
      </div>
      <div class="legend-inline">
        <span><span class="legend-dot" style="background: var(--accent)"></span>QuickJS-Turbo</span>
        <span><span class="legend-dot" style="background: var(--bar-peer)"></span>${escapeHtml(peer.short)} (1.0×)</span>
        <span style="margin-left:auto">1× = equal time</span>
      </div>`;

    catsPanel.querySelectorAll(".rw-cat-row").forEach((btn) => {
      btn.addEventListener("click", () => {
        const cat = btn.dataset.rwCat;
        selectedRwCategory = selectedRwCategory === cat ? "all" : cat;
        renderRealWorld();
      });
    });
    const clearBtn = catsPanel.querySelector("#rw-clear-cat");
    if (clearBtn) {
      clearBtn.addEventListener("click", () => {
        selectedRwCategory = "all";
        renderRealWorld();
      });
    }
  }

  // Right card: 100-Lib Distribution Strip + 6 Highlight Tiles
  const dist = buildRwDistSvg(RW_DATA.packages, peer);
  const overallGeo = ov[peer.ratioKey];
  const winText =
    peer.id === "ng"
      ? `${ov.wins_vs_ng}/${RW_DATA.totalPackages} faster`
      : peer.id === "bellard"
        ? `${ov.wins_vs_bellard}/${ov.bellard_completed} faster`
        : `${ov.wins_vs_node}/${RW_DATA.totalPackages} ≥ Node`;
  const distPanel = document.getElementById("rw-dist-panel");
  if (distPanel) {
    distPanel.innerHTML = `
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">Package timings</h3>
          <p class="panel-subtitle">Time ratios ${escapeHtml(peer.label)} · logarithmic scale</p>
        </div>
        <span class="badge ${peer.id !== "node" ? "badge-green" : ""}">${escapeHtml(winText)}</span>
      </div>
      <div class="rw-dist-wrap">
        ${dist.svg}
        <div class="rw-dist-stats">
          <span>Min ${dist.minR.toFixed(2)}×</span>
          <span>Median ${dist.mid.toFixed(2)}×</span>
          <span>Geomean <strong>${peer.id === "node" ? escapeHtml(nodeDisplay) : `${overallGeo.toFixed(2)}×`}</strong></span>
          <span>Max ${dist.maxR.toFixed(2)}×</span>
        </div>
      </div>
      <div class="rw-highlights-head">
        <span class="rw-highlights-title">Selected packages</span>
        <span class="rw-highlights-sub">Select a package to filter by category</span>
      </div>
      <div class="js17-highlights" style="margin-bottom: 0">
        ${RW_DATA.highlights
          .map((h) => {
            const ratio = h[peer.ratioKey];
            const win = ratio != null && ratio >= 1.0;
            return `
              <div class="js17-tile rw-tile" data-rw-tile-cat="${escapeHtml(h.category)}">
                <div class="js17-tile-name" title="${escapeHtml(h.name)}">${escapeHtml(h.name)}</div>
                <div class="rw-tile-cat">${escapeHtml(h.category)}</div>
                <div class="js17-tile-row">
                  <span class="js17-tile-ms">${h.turbo_ms.toFixed(1)} ms</span>
                  <span class="pill-speed ${win ? "" : "pill-neutral"}">${formatRatio(ratio)}</span>
                </div>
              </div>`;
          })
          .join("")}
      </div>`;

    distPanel.querySelectorAll(".rw-tile").forEach((tile) => {
      tile.addEventListener("click", () => {
        selectedRwCategory = tile.dataset.rwTileCat;
        const drawer = document.getElementById("rw-drawer");
        if (drawer) drawer.open = true;
        renderRealWorld();
      });
    });
  }

  // Collapsed drawer content: filters + scrollable table + 9 upstream suites
  const drawerTitle = document.getElementById("rw-drawer-title");
  if (drawerTitle) {
    drawerTitle.textContent = `${RW_DATA.totalPackages} packages and ${up.suiteCount} upstream suites from ${up.cohort} (${up.totalAssertions.toLocaleString("en-US")} PASS)`;
  }
  const drawerBody = document.getElementById("rw-drawer-body");
  if (drawerBody) {
    const catOptions = [
      `<option value="all"${selectedRwCategory === "all" ? " selected" : ""}>All 12 categories</option>`,
      ...RW_DATA.categories.map(
        (c) =>
          `<option value="${escapeHtml(c.name)}"${
            selectedRwCategory === c.name ? " selected" : ""
          }>${escapeHtml(c.name)} (${c.count})</option>`,
      ),
    ].join("");
    const sortButtons = RW_SORTS.map(
      (s) => `
        <button type="button" class="seg-btn sm ${rwSort === s.id ? "active" : ""}" data-rw-sort="${s.id}">
          ${s.label}
        </button>`,
    ).join("");
    const suiteChips = up.suites
      .map(
        (s) => `
          <span class="rw-suite-chip" title="${escapeHtml(s.name)}: ${s.passed.toLocaleString("en-US")}/${s.total.toLocaleString("en-US")} PASS (${s.turbo_ms.toFixed(1)} ms)">
            <span>${escapeHtml(s.name)}</span>
            <span class="ok">${s.passed.toLocaleString("en-US")} ✓</span>
          </span>`,
      )
      .join("");

    drawerBody.innerHTML = `
      <div class="rw-toolbar">
        <div class="rw-filter-group">
          <input type="search" id="rw-search" class="rw-input" placeholder="Filter package…" value="${escapeHtml(rwSearch)}" aria-label="Filter packages" />
          <select id="rw-cat-select" class="rw-select" aria-label="Filter category">${catOptions}</select>
          <span class="mono" style="font-size: 11.5px; color: var(--text-dim)" id="rw-match-count"></span>
        </div>
        <div class="segmented-tabs" id="rw-sort-tabs" role="group" aria-label="Sort libraries">
          ${sortButtons}
        </div>
      </div>
      <div class="table-wrap rw-scroll-wrap">
        <table>
          <thead>
            <tr>
              <th>Package</th>
              <th>Category</th>
              <th class="num">Turbo ms ↓</th>
              <th class="num">NG ms</th>
              <th class="num">Bellard ms</th>
              <th class="num">Node ms</th>
              <th class="num">vs NG ↑</th>
              <th class="num">vs Bel ↑</th>
              <th class="num">vs Node ↑</th>
            </tr>
          </thead>
          <tbody id="rw-table-body"></tbody>
        </table>
      </div>
      <div class="rw-upstream-block">
        <div class="rw-upstream-head">
          <span class="details-heading" style="margin:0">Upstream npm test suites</span>
          <span class="badge badge-green">${up.cohort} · ${up.suiteCount}/${up.suiteCount} PASS · ${up.totalAssertions.toLocaleString("en-US")} assertions</span>
        </div>
        <div class="rw-upstream-chips">${suiteChips}</div>
        ${
          ov.bellard_skip_reason
            ? `<p class="panel-subtitle" style="margin-top:8px">Bellard QuickJS completed ${ov.bellard_completed}/${RW_DATA.totalPackages} packages. <code>p-queue</code> failed with <code>ReferenceError: 'DOMException' is not defined</code> (Turbo, QuickJS-NG ${ngShort}, and Node v24 passed 100/100).</p>`
            : ""
        }
      </div>`;

    renderRwTableRows();

    const searchEl = drawerBody.querySelector("#rw-search");
    if (searchEl) {
      searchEl.addEventListener("input", (e) => {
        rwSearch = e.target.value;
        renderRwTableRows();
      });
    }
    const selectEl = drawerBody.querySelector("#rw-cat-select");
    if (selectEl) {
      selectEl.addEventListener("change", (e) => {
        selectedRwCategory = e.target.value;
        renderRealWorld();
      });
    }
    drawerBody.querySelectorAll("[data-rw-sort]").forEach((btn) => {
      btn.addEventListener("click", () => {
        rwSort = btn.dataset.rwSort;
        renderRealWorld();
      });
    });
  }
}

async function init() {
  updateThemeButton();
  document.getElementById("theme-toggle").addEventListener("click", () => {
    setTheme(getTheme() === "light" ? "dark" : "light");
  });

  const [res, rwRes] = await Promise.all([
    fetch("./data/benchmarks.json", { cache: "no-cache" }),
    fetch("./data/realworld-npm100.json", { cache: "no-cache" }).catch(() => null),
  ]);
  if (!res.ok) throw new Error("Failed to load benchmarks.json: " + res.status);
  DATA = await res.json();
  if (rwRes && rwRes.ok) {
    RW_DATA = await rwRes.json();
  }
  selectedVersionIdx = DATA.versionHistory.length - 1;

  document.getElementById("qs-copy").addEventListener("click", async () => {
    const active = QUICKSTART_SNIPPETS.find((s) => s.id === selectedQs);
    if (!active) return;
    try {
      await navigator.clipboard.writeText(active.code);
      const btn = document.getElementById("qs-copy");
      btn.textContent = "Copied!";
      setTimeout(() => {
        btn.textContent = "Copy";
      }, 1500);
    } catch {
      // Clipboard API unavailable on non-HTTPS preview
    }
  });

  for (const target of ["linux", "wasm"]) {
    document.getElementById("release-" + target).addEventListener("click", () => {
      renderReleaseComparison(target);
    });
  }
  renderReleaseComparison("linux");
  renderPeerSummary();
  renderHero();
  renderPlatformTabs();
  renderPlatformPanel();
  renderRealWorld();
  renderCompilerMemory();
  renderWasmSpotlight();

  const chart = document.getElementById("history-chart");
  chart.addEventListener("click", (event) => {
    const node = event.target.closest(".chart-node");
    if (!node) return;
    selectedVersionIdx = Number(node.dataset.idx);
    renderHistory();
  });
  chart.addEventListener("keydown", (event) => {
    if (!event.target.closest(".chart-node")) return;
    const count = DATA.versionHistory.length;
    switch (event.key) {
      case "ArrowLeft":
      case "ArrowUp":
        selectedVersionIdx = (selectedVersionIdx + count - 1) % count;
        break;
      case "ArrowRight":
      case "ArrowDown":
        selectedVersionIdx = (selectedVersionIdx + 1) % count;
        break;
      case "Home":
        selectedVersionIdx = 0;
        break;
      case "End":
        selectedVersionIdx = count - 1;
        break;
      default:
        return;
    }
    event.preventDefault();
    renderHistory();
  });
  renderHistory();
  new ResizeObserver(renderHistoryChart).observe(chart);

  renderQuickStart();
  selectedSdkTarget = detectDefaultSdkTarget();
  renderHeroCmd();
  hydrateReleaseAssets();
}

function detectDefaultSdkTarget() {
  const ua = (typeof navigator !== "undefined" && navigator.userAgent) || "";
  if (/Windows/i.test(ua)) return "windows-msvc-mt";
  if (/Mac OS X|Macintosh/i.test(ua)) return "macos-arm64";
  if (/Android/i.test(ua)) return "android-ndk";
  if (/aarch64|arm64/i.test(ua)) return "linux-aarch64";
  return "linux-x86_64";
}

function getHeroCmdState() {
  const repoBase = "https://github.com/rowanellis-113/quickjs-turbo";
  const tag = LIVE_RELEASE?.tag_name || DATA.latestVersion;
  if (selectedHeroCmd === "docker") {
    return {
      cmd: 'docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js',
      actionLabel: "GHCR ↗",
      actionHref: `${repoBase}/pkgs/container/quickjs-turbo`,
    };
  }
  if (selectedHeroCmd === "debug") {
    return {
      cmd: 'docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js',
      actionLabel: "CDP Guide ↗",
      actionHref: `${repoBase}/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md`,
    };
  }
  const target =
    SDK_DOWNLOAD_TARGETS.find((t) => t.id === selectedSdkTarget) || SDK_DOWNLOAD_TARGETS[0];
  const expectedName = target.filename(tag);
  const releasePageUrl = LIVE_RELEASE?.html_url || `${repoBase}/releases/tag/${tag}`;
  if (LIVE_RELEASE) {
    const liveAsset = (LIVE_RELEASE.assets || []).find(
      (a) =>
        a.name === expectedName ||
        (a.name.includes(`-${target.id}-sdk`) && a.name.endsWith(target.ext))
    );
    if (!liveAsset?.browser_download_url) {
      return {
        cmd: `# ${expectedName} is not available in ${tag} — open ${releasePageUrl}`,
        actionLabel: `Unavailable · View ${tag} ↗`,
        actionHref: releasePageUrl,
      };
    }
    const url = liveAsset.browser_download_url;
    const cmd =
      target.ext === ".zip" ? `curl.exe -fLO ${url}` : `curl -fsSL ${url} | tar -xz`;
    return {
      cmd,
      actionLabel: `Download ${tag} ↓`,
      actionHref: url,
    };
  }
  const url = `${repoBase}/releases/download/${tag}/${expectedName}`;
  const cmd =
    target.ext === ".zip"
      ? `curl.exe -fLO ${url}`
      : `curl -fsSL ${url} | tar -xz`;
  return {
    cmd,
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
      `<button type="button" class="hero-cmd-tab${m.id === selectedHeroCmd ? " active" : ""}" role="tab" aria-selected="${m.id === selectedHeroCmd}" data-hero-cmd="${m.id}">${m.label}</button>`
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
      selectEl.innerHTML = SDK_DOWNLOAD_TARGETS.map(
        (t) => `<option value="${t.id}">${t.title}</option>`
      ).join("");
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
        // Clipboard API unavailable on non-HTTPS preview
      }
    });
  }
}

async function hydrateReleaseAssets() {
  if (typeof window === "undefined" || !window.location || !/^https?:/.test(window.location.protocol)) {
    return;
  }
  const tag = DATA.latestVersion;
  try {
    const r = await fetch(
      `https://api.github.com/repos/rowanellis-113/quickjs-turbo/releases/tags/${encodeURIComponent(tag)}`,
      { headers: { Accept: "application/vnd.github+json" } }
    );
    if (r.status === 404) {
      // Pages can deploy before the release job publishes the SDK archives.
      const releases = "https://github.com/rowanellis-113/quickjs-turbo/releases";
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
    // Keep the versioned static links if the GitHub API is unavailable.
  }
}

init().catch((err) => {
  console.error(err);
});
