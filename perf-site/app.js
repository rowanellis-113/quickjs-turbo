const QUICKSTART_SNIPPETS = [
  {
    id: "cmake",
    label: "CMake",
    lang: "cmake",
    filename: "CMakeLists.txt",
    code: `# Vendor directly or link a prebuilt SDK
add_subdirectory(vendor/quickjs-turbo/vm)
# find_package(quickjs-turbo CONFIG REQUIRED)

target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)`,
  },
  {
    id: "build",
    label: "Build",
    lang: "sh",
    filename: "build.sh",
    code: `# Configure and build native backend automatically (AUTO)
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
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
#include "quickjs-turbo.h"

void init_worker(void) {
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.own_bytecode_tail = QJS_TURBO_OFF; /* zero tail copy */
    opts.property_ic_warmup = 16;           /* lazy IC warmup */
    QJS_SetTurboDefaults(&opts);

    JSRuntime *rt = JS_NewRuntime();
    JS_PurgePropertyIC(rt);                 /* reclaim idle slabs */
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
];

const PLATFORM_SHORT_LABELS = {
  "linux-x86_64": "Linux x86-64",
  "linux-aarch64": "Linux ARM64",
  "android-arm64": "Android arm64",
  "win64-msvc": "Win64 MSVC",
  "win64-mingw": "Win64 MinGW",
  "macos-x86_64": "macOS x86-64",
  "wasm32-wasi": "WASM32 (WASI)",
};

let DATA = null;
let selectedHeroMetric = "v8v7";
let selectedPlatform = "linux-x86_64";
let selectedPeer = "node";
let selectedVersionIdx = 0;
let selectedQs = "cmake";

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

function renderPeerSummary() {
  const measurements = (id) =>
    Object.fromEntries(
      DATA.heroMetrics
        .find((m) => m.id === id)
        .engines.map((e) => [e.id, e.value]),
    );
  const scores = measurements("v8v7");
  const micro = measurements("micro56");
  const rss = measurements("rss");

  document.getElementById("kpi-node-v8").textContent =
    ((100 * scores.turbo) / scores.node).toFixed(1) + "%";
  document.getElementById("kpi-node-scores").textContent =
    `${scores.turbo.toLocaleString("en-US", { maximumFractionDigits: 1 })} vs ${scores.node.toLocaleString("en-US", { maximumFractionDigits: 1 })} pts`;

  document.getElementById("kpi-node-micro").textContent =
    (micro.node / micro.turbo).toFixed(2) + "×";
  document.getElementById("kpi-node-micro-sub").textContent =
    `${micro.turbo.toFixed(2)} vs ${micro.node.toFixed(2)} ns/op`;

  document.getElementById("kpi-turbo-rss").textContent =
    rss.turbo.toFixed(1) + " MiB";
  document.getElementById("kpi-node-rss").textContent =
    `${(rss.node / rss.turbo).toFixed(1)}× lower than Node (${rss.node.toFixed(0)} MiB)`;

  const cm = DATA.compilerMemory;
  if (cm && cm.bundles.length) {
    const pcts = cm.bundles.map((b) => Math.abs(b.deltaVsNgPct));
    const lo = Math.min(...pcts).toFixed(0);
    const hi = Math.max(...pcts).toFixed(0);
    document.getElementById("kpi-compile-heap").textContent =
      `−${lo}% to −${hi}%`;
    document.getElementById("kpi-compile-sub").textContent =
      "vs QuickJS-NG 0.17 · 0 RWX";
  } else {
    document.getElementById("kpi-compile-heap").textContent = "0 RWX";
  }
}

function renderHero() {
  const ref = DATA.sourceRef || DATA.latestVersion;
  const shortVer = DATA.latestVersion.split("-").pop();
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
    abiDocLink.href = `https://github.com/rowanellis-113/quickjs-turbo/blob/${ref}/vm/docs/architecture/common/ABI-AND-BASELINE-JIT.txt`;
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
          tag = `${(nodeVal / e.value).toFixed(1)}× smaller`;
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
          <p class="panel-subtitle">Turbo vs ${labels[activePeer]} · higher is faster</p>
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

  return `
    <div class="panel-card js17-card">
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">${js.title}</h3>
          <p class="panel-subtitle">${js.subtitle}</p>
        </div>
        <div class="js17-summary">
          <span class="badge badge-green">${s.turboBodyMs.toFixed(1)} ms (${s.vsStock === null ? "" : s.vsStock.toFixed(2) + "× NG"}${badgePeer ? " · " + badgePeer : ""})</span>
          <span class="badge">${s.rssNote}</span>
        </div>
      </div>
      <div class="js17-highlights">${highlightTiles}</div>
      <details class="compact-details">
        <summary>
          <span>All ${caseCount} JetStream workloads (geomean ${s.turboBodyMs.toFixed(1)} ms vs ${s.stockBodyMs === null ? "incomplete NG cohort" : s.stockBodyMs.toFixed(1) + " ms NG"})</span>
          <span class="mono details-hint">Expand ▾</span>
        </summary>
        <div class="table-wrap" style="border:none; border-radius:0; box-shadow:none">
          <table>
            <thead>
              <tr>
                <th>Workload (ms ↓)</th>
                <th class="num">NG 0.17</th>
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

  const memRows = fp.memoryWorkloads
    .map((w) => {
      const l = w.linear;
      const vsNgPct = ((l.turbo / l.ng - 1) * 100).toFixed(1);
      const deltaPages = Math.round(l.turbo * 16) - Math.round(l.portable * 16);
      const deltaPort = (deltaPages / 16).toFixed(2);
      return `
      <tr>
        <td class="mono">${w.name}</td>
        <td class="num">${l.ng.toFixed(2)}</td>
        <td class="num">${l.bellard.toFixed(2)}</td>
        <td class="num">${l.portable.toFixed(2)}</td>
        <td class="num"><strong>${l.turbo.toFixed(2)}</strong></td>
        <td class="num">+${deltaPort}</td>
        <td class="num"><span class="pill-speed ${l.turbo > l.ng ? "pill-neutral" : ""}">${vsNgPct > 0 ? "+" : ""}${vsNgPct}%</span></td>
        <td class="num">${w.wasmtimeRss.turbo.toFixed(1)}</td>
      </tr>`;
    })
    .join("");

  return `
    <div class="panel-card" style="margin-top: 14px">
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">WASM Binary Size &amp; Runtime Memory Footprint</h3>
          <p class="panel-subtitle">wasi-sdk-34 Clang 23.1.0 -O3 -DNDEBUG · 1 MiB stack · exact linear peak (64 KiB pages) &amp; Wasmtime 48 warm Peak RSS</p>
        </div>
        <span class="badge badge-green">+14.1 KiB (-Oz+gz) · +4 pages (+0.25 MiB) linear peak vs Portable</span>
      </div>
      <div class="two-col">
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

  const speedupRows = p.targetedSpeedups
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

  host.innerHTML = `
    <div class="kpi-strip" style="margin-top: 0">${statsHtml}</div>
    <div class="panel-card" style="margin-top: 14px">
      <div class="panel-header compact">
        <div>
          <h3 class="panel-title">Dual-Runtime 4-Engine Speedups (Node v24 V8 TurboFan &amp; Wasmtime 48)</h3>
          <p class="panel-subtitle">${p.backend} · ${p.toolchain}</p>
        </div>
        <span class="badge">${p.baselineLabel}</span>
      </div>
      <div class="table-wrap" style="border:none; border-radius:0; box-shadow:none">
        <table>
          <thead>
            <tr>
              <th>Comparison</th>
              <th class="num">Baseline</th>
              <th class="num">WASM32_TURBO</th>
              <th class="num">Speedup</th>
            </tr>
          </thead>
          <tbody>${speedupRows}</tbody>
        </table>
      </div>
    </div>
    ${renderWasmFootprintCard(p.wasmFootprint)}
    <div class="feature-grid" style="margin-top: 14px">
      <article class="feature-card">
        <span class="feature-tag">WASM · DISPATCH</span>
        <h3>Hot-Core Split-Loop</h3>
        <p>Isolates ~100 hot opcodes into register-pinned <code>qjs_wasm_hot_loop</code> with a single <code>noinline</code> cold step and Property IC miss helpers.</p>
        <div class="feature-metric">18,714 WAT lines · 0 $__stack_pointer · 158+1 calls</div>
      </article>
      <article class="feature-card">
        <span class="feature-tag">WASM · CALLS &amp; OSR</span>
        <h3>256 KiB BSS Arena + Auto OSR</h3>
        <p>In-loop arena frames execute ordinary JS→JS calls in linear memory (<code>_Thread_local</code> under atomics) while piggybacking on <code>interrupt_counter</code> for zero-flag V8 TurboFan tier-up.</p>
        <div class="feature-metric">+4 Wasm pages (+0.25 MiB) linear peak vs Portable</div>
      </article>
      <article class="feature-card">
        <span class="feature-tag">WASM · EMBEDDING</span>
        <h3>Zero-Python Pregen &amp; Downgrade</h3>
        <p>Export byte-identical offline Pregen bundles, or downgrade to <code>PORTABLE</code> at configure time (<code>-DQJS_WASM_TAILCALL=OFF</code>) or C compile time (<code>-DQJS_WASM_TAILCALL=0</code>).</p>
        <div class="feature-metric">WASI CI 4/4 CTest · Emscripten -pthread verified</div>
      </article>
    </div>`;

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

    <div class="platform-stats">${statsHtml}</div>

    <div class="two-col">
      ${renderV8SubtestChart(p, selectedPeer)}

      <div class="table-wrap">
        <table>
          <thead>
            <tr>
              <th>Suite Comparison</th>
              <th class="num">Reference</th>
              <th class="num">Turbo</th>
              <th class="num">Speedup</th>
            </tr>
          </thead>
          <tbody>${targetedRows}</tbody>
        </table>
      </div>
    </div>

    ${renderJetStreamCard(p.jetstream17)}

    ${renderWasmFootprintCard(p.wasmFootprint)}

    ${
      p.note
        ? `<details class="compact-details" style="margin-top: 14px">
             <summary>
               <span>Measurement methodology &amp; binary SHA-256 receipts</span>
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

  const shortVer = DATA.latestVersion.split("-").pop();
  const ngVer = DATA.upstream?.version || "0.17.0";

  document.getElementById("cm-subtitle").textContent =
    `${cm.platform}. Post-compile heap vs QuickJS-NG ${ngVer} & Bellard QuickJS 2026-06-04 after new Function(src) + std.gc().`;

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
        <div class="mini-tile-val" style="color:var(--accent-bright)">${current.v8Score.toLocaleString("en-US", { maximumFractionDigits: 1 })}</div>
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

async function init() {
  updateThemeButton();
  document.getElementById("theme-toggle").addEventListener("click", () => {
    setTheme(getTheme() === "light" ? "dark" : "light");
  });

  const res = await fetch("./data/benchmarks.json", { cache: "no-cache" });
  if (!res.ok) throw new Error("Failed to load benchmarks.json: " + res.status);
  DATA = await res.json();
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

  renderPeerSummary();
  renderHero();
  renderPlatformTabs();
  renderPlatformPanel();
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

  const linux = DATA.platforms["linux-x86_64"];
  const regexp = linux.v8SubtestBars.find((row) => row.name === "RegExp");
  document.getElementById("feature-regexp").textContent =
    `${linux.baselineLabel} · V8-v7 RegExp · ${(regexp.turbo / regexp.stock).toFixed(2)}× stock NG`;
  const cmBundles = DATA.compilerMemory?.bundles || [];
  if (cmBundles.length) {
    const ngPcts = cmBundles.map((b) => Math.abs(b.deltaVsNgPct));
    document.getElementById("feature-memory").textContent =
      `${linux.baselineLabel} · −${Math.min(...ngPcts).toFixed(1)}% to −${Math.max(...ngPcts).toFixed(1)}% compile heap vs NG`;
  } else {
    document.getElementById("feature-memory").textContent =
      `${linux.baselineLabel} · 0 RWX`;
  }

  renderQuickStart();
}

init().catch((err) => {
  console.error(err);
});
