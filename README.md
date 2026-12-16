<div align="center">

# ⚡ QuickJS-Turbo

**Still QuickJS-NG. V8 jitless-class speed. QuickJS-class memory footprint.**<br>
<sub>Focused on performance &amp; developer experience; ECMAScript standards &amp; compatibility track upstream QuickJS-NG directly.</sub>

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Stability](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/stability.yml?branch=main&label=stability)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/stability.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[App Benchmarks](#real-world-app-benchmarks) · [Quick Start](#quick-start) · [Reproduce Benchmarks](#reproduce-benchmarks) · [CDP &amp; Debugger](#chrome-devtools-inspector) · [Docs](docs/docs/quickjs-turbo.md) · [SDKs (`v0.18.0-turbo.3`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3)

</div>

---

## How it works

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/how-it-works-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/how-it-works-light.svg" />
  <img alt="How QuickJS-Turbo works: QuickJS-NG VM fast path to QuickJS-Turbo VM and future Baseline JIT" src="vm/docs/architecture/common/assets/how-it-works-dark.svg" width="100%" />
</picture>

- **Build on QuickJS-NG** — Keeps its compact layout and grafts a JIT-inspired register VM onto it.
- **Zero ABI break** — Keeping the original VM as fallback preserves 100% QuickJS-NG ABI compatibility.
- **JIT-ready** — Lays a clean foundation for a future Baseline JIT (`TJIT + RJIT`).

## Benchmarks

Same-host release comparison against `Node --jitless`, Bellard QuickJS, and stock QuickJS-NG.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#platforms">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-native-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-native-light.svg" />
    <img alt="QuickJS-Turbo v0.18.0-turbo.2 Linux x86-64 Benchmarks" src="vm/docs/architecture/common/assets/bench-native-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Full benchmark numbers (Linux x86-64, all 8 platforms &amp; whole-bundle compile memory)</summary>

**Linux x86-64 (v0.18.0-turbo.2 · `4581f664`, Ryzen 3 3300X, GCC 13)**

| Engine | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,428.1 | 35.35 | 123.63 | 172.1 |
| `Node v24.13.0 --jitless` | 2,346.2 | 38.69 | 117.60 | 463.2 |
| Bellard QuickJS 2026-06-04 | 1,452.6 | 55.65 | 189.52 | 146.1 |
| QuickJS-NG 0.18.0 | 1,172.0 | 61.89 | 222.05 | 154.7 |

**x86-64 — AMD Ryzen 3 3300X (CPU 2)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 (GCC 13) | 2,428.1 | 35.35 | 123.63 | 172.1 | 103.5% |
| Windows x64 MinGW (GCC 13.1) | 2,375.9 | 36.45 | 125.48 | 205.2 | 99.5% |
| Windows x64 MSVC (19.50 `/MT`) | 2,228.9 | 38.08 | 132.46 | 205.4 | 93.7% |

**ARM64 — AWS Graviton2 (CPU 1)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Peer |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 (GCC 13) | 1,385.6 | 56.74 | 203.74 | 171.8 | 100.5% Node |
| Android arm64-v8a\* (Bionic) | 1,355.7 | 50.23 | 226.02 | 173.3 | 1.91× NG |

**macOS x86-64 — Intel Core i5-7360U (MacBookPro14,1, `v0.18.0-turbo.2` · `4581f664`)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS x86-64 (Clang 15.0) | 2,091.7 | 44.47 | 148.43 | 182.4 | 95.6% |

**macOS ARM64 — Apple M1 (iMac21,2, `v0.18.0-turbo.2` · `4581f664`)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 (Clang 14.0) | 3,462.1 | 21.57 | 78.74 | 163.5 | 109.0% |

<sub>\* `4581f664` static Bionic on Graviton2 (16 KiB `PT_LOAD`, `typescript-octane` peak RSS `136.8 MiB`) · WebAssembly (`wasm32`) numbers are in the WebAssembly section below.</sub>

**Whole-bundle compile heap (Linux x86-64, post-`std.gc()`)**

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

</details>

[Full turbo.2 report & hashes](vm/docs/benchmarks/turbo.2/BENCHMARK-turbo.2.md) · [Audit & CI summary](vm/docs/benchmarks/turbo.2/AUDIT-SUMMARY-turbo.2.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly · `WASM32_TURBO`

Run QuickJS inside Wasmtime, Node WASI, or browser sandboxes with a dedicated WebAssembly interpreter — fast out of the box with zero runtime flags.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#wasm">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-wasm-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-wasm-light.svg" />
    <img alt="QuickJS-Turbo WASM32_TURBO WebAssembly Benchmarks" src="vm/docs/architecture/common/assets/bench-wasm-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Full WebAssembly numbers &amp; WASI build commands</summary>

**AMD Ryzen 3 3300X (`4581f664`) · Node v24 / Wasmtime 48 · Size: `-Oz`+gz · Linear peak: V8 / JSON**

| Engine | V8-v7 ↑ | JS-11 ms ↓ | Size KiB ↓ | Linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,275.0 / 1,042.0** | **163.56 / 179.36** | **522.6** | **95.25 / 70.88** |
| PORTABLE | 1,200.0 / 947.0 | 169.90 / 193.53 | 507.4 | 95.00 / 70.62 |
| Bellard 260604 | 919.0 / 798.0 | 215.09 / 244.95 | 316.9\* | 127.81 / 67.88 |
| QuickJS-NG 0.18 | 916.0 / 754.0 | 229.68 / 259.67 | 381.8 | 94.81 / 80.00 |

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
# Disable tail-call hot core: -DQJS_WASM_TAILCALL=OFF (CMake) or -DQJS_WASM_TAILCALL=0 (C macro)
```

</details>

[Architecture & build](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](vm/docs/benchmarks/turbo.2/wasm32-wasi.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

## Real-World JS · 100 npm Packages

**100 popular pure-JS/TS npm libraries** verified bit-for-bit against Node.js — Native Linux:

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (Native)" src="vm/docs/architecture/common/assets/bench-realworld-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Native 12-category breakdown (Turbo / PORTABLE / Bellard / NG) &amp; 9 upstream suites (55,133 PASS)</summary>

**Native (Linux x86-64, GCC 13, CPU 2, `4581f664`) · 100 npm libraries · 100/100 match vs Node · `17.1 MiB` median peak RSS**

| Category | N | Turbo ms ↓ | PORTABLE ms ↓ | Bellard ms ↓ | NG ms ↓ | Turbo vs NG ↑ | Turbo vs Bel ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **48.8** | 46.7 | 68.3 | 89.7 | **1.84×** | **1.40×** |
| Crypto & IDs | 9 | **30.8** | 38.7 | 40.1 | 49.7 | **1.61×** | **1.30×** |
| Web & Routing | 8 | **22.1** | 21.4 | 28.2 | 32.8 | **1.48×** | **1.28×** |
| Binary & Compression | 7 | **34.8** | 40.3 | 39.8 | 50.3 | **1.45×** | **1.15×** |
| Utilities & Algorithms | 8 | **31.6** | 32.5 | 35.3 | 44.1 | **1.39×** | **1.11×** |
| Schema & Validation | 9 | **11.3** | 10.7 | 12.8 | 15.4 | **1.36×** | **1.14×** |
| Parsers & AST | 10 | **90.4** | 96.0 | 104.0 | 122.9 | **1.36×** | **1.15×** |
| Math & Geometry | 8 | **26.7** | 29.1 | 30.6 | 36.2 | **1.36×** | **1.15×** |
| Data Formats | 10 | **61.8** | 60.4 | 70.0 | 82.3 | **1.33×** | **1.13×** |
| Markdown & Templates | 7 | **32.7** | 30.7 | 38.3 | 43.2 | **1.32×** | **1.17×** |
| Date & Time | 6 | **13.8** | 12.9 | 15.2 | 17.9 | **1.29×** | **1.10×** |
| State & Reactivity | 9 | **20.8** | 19.0 | 28.0 | 26.1 | **1.26×** | **1.15×** |
| **Native 100-Lib Geomean** | **100** | **31.5** | 31.9 | 38.0\* | 44.6 | **1.42× (97/100)** | **1.19× (86/99\*)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`).</sub>

Unmodified Tier-1 upstream test suites: **9/9 PASS** (`55,133` assertions across `decimal.js`, `bignumber.js`, `ms`, `smol-toml`, `big.js`, `clsx`, `dequal`, `picomatch`, `colord`).

</details>

<br />

Same 100 libraries on WebAssembly (`WASI`, Wasmtime 48 & Node v24):

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (WebAssembly WASM32_TURBO)" src="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>WebAssembly 12-category breakdown (Wasmtime 48 &amp; Node v24 WASI · Turbo / PORTABLE / Bellard / NG)</summary>

**WebAssembly (`wasi-sdk-34 -O3`, CPU 2, `TZ=UTC`, `4581f664`) · 100/100 digest match vs Node oracle · `22.4 MiB` median WT48 peak RSS**

| Category | N | WT48 Turbo / PORT / Bel / NG (ms ↓) | WT48 vs NG ↑ | Node v24 Turbo / PORT / Bel / NG (ms ↓) | Node vs NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **88.5** / 92.9 / 117.6 / 146.8 | **1.66×** | **110.6** / 141.8 / 147.5 / 167.3 | **1.51×** |
| Web & Routing | 8 | **39.5** / 42.0 / 50.9 / 55.4 | **1.40×** | **93.0** / 93.2 / 90.8 / 101.8 | **1.09×** |
| Markdown & Templates | 7 | **51.9** / 55.0 / 63.3 / 70.0 | **1.35×** | **102.2** / 131.1 / 118.5 / 136.1 | **1.33×** |
| Date & Time | 6 | **21.3** / 23.0 / 25.7 / 27.8 | **1.30×** | **42.7** / 54.4 / 52.3 / 67.7 | **1.59×** |
| Data Formats | 10 | **102.0** / 110.9 / 122.7 / 132.6 | **1.30×** | **130.5** / 164.7 / 153.7 / 170.1 | **1.30×** |
| Schema & Validation | 9 | **19.1** / 20.9 / 23.1 / 24.7 | **1.29×** | **40.8** / 58.0 / 53.2 / 60.0 | **1.47×** |
| Parsers & AST | 10 | **150.7** / 168.5 / 185.1 / 190.3 | **1.26×** | **157.3** / 176.7 / 174.9 / 184.6 | **1.17×** |
| State & Reactivity | 9 | **32.7** / 34.1 / 48.2 / 41.2 | **1.26×** | **82.0** / 90.9 / 98.9 / 92.8 | **1.13×** |
| Crypto & IDs | 9 | **64.1** / 70.3 / 80.2 / 79.9 | **1.25×** | **102.3** / 118.0 / 117.7 / 122.5 | **1.20×** |
| Math & Geometry | 8 | **48.9** / 56.1 / 59.7 / 58.6 | **1.20×** | **68.1** / 95.6 / 85.5 / 92.8 | **1.36×** |
| Utilities & Algorithms | 8 | **60.3** / 62.8 / 69.1 / 72.0 | **1.19×** | **76.2** / 112.7 / 105.3 / 114.2 | **1.50×** |
| Binary & Compression | 7 | **72.7** / 80.0 / 83.8 / 82.3 | **1.13×** | **82.3** / 125.5 / 108.2 / 120.8 | **1.47×** |
| **WASM 100-Lib Geomean** | **100** | **55.4** / 59.9 / 69.2\* / 71.9 | **1.30× (95/100)** | **87.2** / 109.9 / 105.5\* / 115.5 | **1.32× (90/100)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`). `WASM32_TURBO` beats `PORTABLE` by `1.08×` (`85/100`) on Wasmtime 48 and `1.26×` (`79/100`) on Node v24 WASI, and beats `Bellard` by `1.23×` (`93/99`) / `1.20×` (`83/99`).</sub>

</details>

[Full 100-library report](vm/docs/benchmarks/turbo.2/realworld-npm100.md) · [Benchmark harness](vm/tools/common/bench/realworld-npm100/README.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive explorer ↗](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

## Real-World App Benchmarks

Independent drop-in benchmarks on **5 open-source Rust + QuickJS projects** (proposals only, not official integrations · `v0.17.0-turbo.13`, `0 RWX`, `+0.73–1.8 MiB`, **0 regressions**). Each issue includes 2–3 min local repro steps.

| Project | Platforms | Speedup (vs Stock) | Parity &amp; Size Δ | Proposal |
| --- | --- | --- | --- | :---: |
| **[AWS LLRT](https://github.com/awslabs/llrt)**<br><sub>Serverless</sub> | Linux x64<br>macOS M1 | **1.83× / 1.41×** JS geomean<br>**1.18×–1.57×** Hono QPS\* | `1,117` tests · SHA-256<br>`+0.77–1.37 MiB` | [#1997](https://github.com/awslabs/llrt/issues/1997) |
| **[Parcel 3](https://github.com/parcel-bundler/parcel)**<br><sub>Web bundler</sub> | Linux x64<br>macOS M1 | **1.43×** cold builds (peak **3.71×**)<br>**1.33×–1.44×** warm `watch` | `121` tests · `9/9` SHA-256<br>`+0.77–1.54 MiB` | [#10418](https://github.com/parcel-bundler/parcel/issues/10418) |
| **[TinyBrowser](https://github.com/tinybrowser-dev/tinybrowser)**<br><sub>Browser engine</sub> | Linux x64<br>macOS M1 | **2.80× / 2.65×** #439 WPT (peak **4.91×**)<br>**1.75× / 1.68×** WebDriver | `56,632` WPT (0 reg.)<br>`+0.73 MiB` | [#629](https://github.com/tinybrowser-dev/tinybrowser/issues/629) |
| **[Fresh](https://github.com/sinelaw/fresh)**<br><sub>Terminal editor</sub> | Linux x64<br>macOS M2 | **1.81× / 1.68×** Markdown scroll<br>**3.38× / 3.33×** w/ CDP-found [#3981](https://github.com/sinelaw/fresh/pull/3981) | `155` tests · exact output<br>`+1.2–1.8 MiB` | [#3983](https://github.com/sinelaw/fresh/issues/3983) |
| **[`nsh`](https://github.com/longbridge/nsh)**<br><sub>Mobile UI</sub> | Android<br>macOS M1 | **1.15× / 1.17×** JS calls (peak **1.90×**)<br>**1.01×–1.04×** FFI TSX (peak **1.62×**) | `409` `nsh-js` · 0 dropped frames<br>`+0.80–0.87 MiB` | [#5888](https://github.com/longbridge/nsh/issues/5888) |

<details>
<summary>Benchmark details &amp; reproduction notes</summary>

- **AWS LLRT**: Zero Rust edits via [DelSkayn/rquickjs#828](https://github.com/DelSkayn/rquickjs/pull/828). \*Hono `app.fetch` QPS is **1.18×–1.31×** drop-in and **1.45×–1.57×** using Turbo's native `JSON.stringify`, at ~`50 MiB` RSS (vs `100–112 MiB` Node) and `+0.29–0.40 ms` cold start.
- **Parcel 3**: Zero lines changed in `parcel-quickjs.c`. Same-baseline `rquickjs 0.15` A/B across 9 cold builds (`1.43×` MT on both Linux 8T &amp; M1 3C; `1.41× / 1.36×` 1T) and warm 15-file `watch` rebuilds (`1.00×` on pure-Rust SWC/LightningCSS control).
- **TinyBrowser**: Overlaid host hooks via [tinybrowser-dev/rquickjs#1](https://github.com/tinybrowser-dev/rquickjs/pull/1); cuts all three `NodeList` WPT files from `6.1–9.2 s` to `1.7–2.5 s` (`3.17×–4.91×`) and speeds up the 288-file WPT sweep by **1.23× / 1.11×** (`56,632 / 57,682` passing, 0 regressions).
- **Fresh**: Built-in [CDP profiler](vm/docs/architecture/common/CDP-DEBUGGING.md) exposed redundant `refreshLines()` in `markdown_compose.ts` ([#3981](https://github.com/sinelaw/fresh/pull/3981)); on top of `#3981`, Turbo still cuts remaining JS time by **2.60×–2.83×**. Unmodified plugins: 52-plugin cold load **1.25× / 1.43×**, `audit_mode` **1.22×–1.33×**, `vi_mode` **1.14×–1.19×**.
- **`nsh`**: Zero `nsh` edits; validated on Android NDK r30 `arm64-v8a` (16 KiB `PT_LOAD`) and Apple M1 FatLTO. `gc_bench` (150k rows / 300k objects @ 60 FPS) hits **0 missed frames / 0 idle pauses** (`1.15×` faster post-animation GC on Android).

</details>

## Highlights

- **No JIT required, `0 RWX` by default** — Native assembly register VMs with DWARF CFI, Win64 SEH, and CET-IBT.
- **Lean Memory & Smooth GUI GC** — Shared/immutable `.rodata` source slabs, unified **QBC v2** lazy `mmap` bytecode (`5×` faster cold load, `-61%` boot heap), Hybrid GC, and opt-in GUI frame-budget GC scheduling keep peak memory ~3× below Node with 0 dropped frames.
- **Developer Experience** — Drop-in `quickjs.h` ABI, built-in Chrome DevTools (CDP), and 10 prebuilt SDKs.
- **Low-Coupling Upstream Sync** — All Turbo code stays in `vm/` over unmodified QuickJS-NG root files.

## Platforms

| Target | Arch | Backend | Toolchains |
| --- | --- | --- | --- |
| Linux | `x86-64` | `LINUX_X86_64` | GCC 13+ (`manylinux_2_28` glibc, Alpine `musl`, `-fPIC`) |
| Linux | `ARM64` | `LINUX_AARCH64` | GCC 13+ (`manylinux_2_28` glibc, Alpine `musl`, `-fPIC`) |
| Android | `arm64-v8a` | `ANDROID_ARM64` | NDK r26+ (CI: r29, Clang) |
| Windows | `x64` | `WIN_X86_64` | MSVC (`/MD`, `/MT`), MinGW |
| macOS | `x86-64` | `MACOS_X86_64` | Apple Clang |
| macOS | `ARM64` | `MACOS_ARM64` | Apple Clang |
| WebAssembly | `wasm32` | `WASM32_TURBO` | WASI SDK, Emscripten |
| Other / Fallback | Any | `PORTABLE` | Auto-fallback (other ABIs, shared, TSan/MSan, GC stress) |

> **Sanitizers**: Native ASM VMs support ASan/UBSan + arena poisoning via `-DQJS_SANITIZE_NATIVE_VM=ON` (`WASM32_TURBO` supports UBSan-trap under `AUTO`); TSan/MSan and `FORCE_GC_AT_MALLOC` auto-route to `PORTABLE` ([STABILITY-TESTING.md](vm/docs/architecture/common/STABILITY-TESTING.md)).

## Quick Start

### Run via Docker (Zero Setup · `linux/amd64` &amp; `linux/arm64`)

Mount your project directory to `/work` and run scripts directly with the native ASM VM (`QJS_DEBUGGER=ON` built in):

```sh
# Execute a local JS or ES module file from disk (POSIX shells & Windows PowerShell)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -m app.mjs -- arg1

# Read-only offline sandbox or interactive REPL
docker run --rm --network=none -v "${PWD}:/work:ro" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -it -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo

# Built-in Chrome DevTools debugger (loopback-only; open chrome://inspect -> localhost:9229)
docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" \
  ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js
```

> **Tip**: On Linux, add `-u "$(id -u):$(id -g)"` when writing files to `/work`. The distroless image omits a C compiler, so invoke `qjsc` with `-o` to emit C bytecode (`docker run --rm --entrypoint /usr/local/bin/qjsc -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -o /work/app.c /work/app.js`).

### Prebuilt SDKs &amp; Build from Source

Download prebuilt SDKs (`libqjs`, `qjs`, `qjsc` — Linux `manylinux_2_28` glibc &amp; standalone Alpine `musl`, `-fPIC`-ready for `.so`/`.node`/`cdylib`, macOS, Windows, Android NDK) from **[v0.18.0-turbo.3 Release](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3)**, or build from source (CMake `3.20+`, Ninja, Python `3.10+`; zero Python with `QJS_USE_PREGEN_ASM=ON`):

```sh
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/release --parallel
```

Embed via `add_subdirectory(vendor/quickjs-turbo/vm)` or `find_package(quickjs-turbo CONFIG REQUIRED)`:

```cmake
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

> **Backend check**: `AUTO` falls back to `PORTABLE` for shared builds, Debug builds (no `NDEBUG`), or non-Ninja generators without `QJS_USE_PREGEN_ASM=ON`. Verify `backend_name` via `QJS_GetTurboInfo(rt, &info)` or `interpreter-backend.json`.

<details>
<summary>Platform wrappers, static CRT (/MT), density API &amp; offline Pregen builds</summary>

```sh
# Full SDK wrappers
bash vm/tools/x86/linux/build/product-linux.sh build/linux out/sdk
bash vm/tools/arm64/build/product-linux-aarch64.sh build/arm64 out/sdk
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk
bash vm/tools/arm64/build/product-macos-arm64.sh build/macos-arm64 out/sdk

# Windows static CRT (/MT, KERNEL32.dll only)
cmake -S vm -B build/mt -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded

# Export Python-free offline assembly bundle
python3 vm/tools/common/export-pregen.py --source vm --build build/release --output pregen
cmake -S vm -B build/offline -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=pregen
```

```c
#include "quickjs.h"
#include "quickjs-turbo.h"

QJSTurboOptions opts;
QJS_TurboOptionsInit(&opts);
opts.own_bytecode_tail = QJS_TURBO_OFF;
opts.property_ic_warmup = 16;
QJS_SetTurboDefaults(&opts);
```

</details>

## Reproduce Benchmarks

Reproduce locally via Docker (toolchains + offline corpora pre-installed) or the Python bootstrapper:

```sh
# Docker — zero local setup (quick micro56 ~30s, or full V8-v7 + JetStream + 100 npm Native & WASI)
docker run --rm --cpuset-cpus=2 -v "${PWD}:/src" -v qjs-bench-cache:/cache \
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite micro56 --mode native

docker run --rm --cpuset-cpus=2 -v "${PWD}:/src" -v qjs-bench-cache:/cache -v "${PWD}/bench-out:/out" \
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite v8,micro56,jetstream,npm100 --mode all

# Native host — Linux / macOS / Windows (auto-caches corpora, WASI SDK & Wasmtime on demand)
python3 vm/tools/common/bench/bootstrap.py --suite v8,micro56 --mode native
python3 vm/tools/common/bench/bootstrap.py --suite all --mode all
```

<details>
<summary>Local container build, offline smoke test &amp; Dev Containers / GitHub Codespaces</summary>

```sh
# Build the benchmark container locally
docker build -f vm/tools/common/bench/docker/Dockerfile -t quickjs-turbo-bench .

# Fast 2-package offline smoke test (Native + WASI, zero network)
docker run --rm --network=none --cpuset-cpus=2 -v "${PWD}:/src:ro" -v qjs-bench-cache:/cache -v "${PWD}/bench-out:/out" \
  quickjs-turbo-bench --suite npm100 --mode all --only acorn,marked --blocks 1

# Interactive shell with all toolchains pre-configured
docker run --rm -it -v "${PWD}:/src" -v qjs-bench-cache:/cache quickjs-turbo-bench --shell
```

Also ships [`.devcontainer/devcontainer.json`](.devcontainer/devcontainer.json) for one-click **GitHub Codespaces** / VS Code **Reopen in Container**. Full CLI flags (`--fetch-bellard`, `--no-download`, `--verify-only`, `--with-node-jitless`) are documented in [vm/tools/common/bench/README.md](vm/tools/common/bench/README.md).

</details>

## Chrome DevTools Inspector

Built into the GHCR Docker image (`-p 127.0.0.1:9229:9229 ... --inspect-brk=0.0.0.0:9229 app.js`), and opt-in for source/SDK builds via `-DQJS_DEBUGGER=ON` (`qjs --inspect-brk app.js`). See [CDP guide](vm/docs/architecture/common/CDP-DEBUGGING.md) · [WASI CDP guide](vm/docs/architecture/wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration).

| Target | Serverless `qjs-cdp-core` | Built-in `qjs-cdp` (`--inspect`) | Notes |
| --- | :---: | :---: | --- |
| **Linux / Windows / macOS** (`x86-64`, `ARM64`, `PORTABLE`) | ✅ | ✅ | Verified with Chrome DevTools (`debugger.yml`); Windows dynamically loads `ws2_32` |
| **Android NDK / iOS** (`ANDROID_ARM64`, Apple `ARM64`, `PORTABLE`) | ✅ | ✅ | Opt-in via `-DQJS_DEBUGGER=ON` |
| **WebAssembly** (`WASM32_TURBO` / `PORTABLE`, WASI & Emscripten) | ✅ | ⚠️ Host-bridged\* | Includes `qjs-wasi-cdp`; verified on Wasmtime 48 + Node WASI |

<sub>\* WASI/browser guests cannot open `listen()` sockets; hosts bridge WebSocket messages into `quickjs-turbo::qjs-wasi-cdp` / `qjs-cdp-core` for full breakpoints, stepping, eval, and heap snapshots.</sub>

![Chrome DevTools Inspector](vm/docs/architecture/common/assets/cdp-inspector.webp)

## Documentation

| Category | Guides |
| --- | --- |
| **Getting Started** | [Release Guide](docs/docs/quickjs-turbo.md) · [Production & Security Guide](vm/docs/architecture/common/PRODUCTION.md) · [v0.18.0-turbo.3 Notes](vm/docs/releases/v0.18.0-turbo.3.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.md) · [Chrome DevTools / CDP](vm/docs/architecture/common/CDP-DEBUGGING.md) · [Upstream Manual](docs/docs/intro.md) |
| **Platform Backends** | [Linux x86-64](vm/docs/architecture/x86/linux/LINUX-PORT.md) · [Linux ARM64](vm/docs/architecture/arm64/LINUX-AARCH64-RELEASE.md) · [Windows x64](vm/docs/architecture/x86/win64/WIN-X86-64.md) · [Apple CMake (macOS / iOS)](vm/docs/architecture/common/APPLE-CMAKE.md) · [macOS ARM64](vm/docs/architecture/arm64/MACOS-ARM64-RELEASE.md) · [macOS x86-64](vm/docs/architecture/x86/macos/MACOS-X86-64.md) · [Android NDK](vm/docs/architecture/common/ANDROID-NDK.md) · [WebAssembly (`WASM32_TURBO`)](vm/docs/architecture/wasm/WASM32-TURBO.md) |
| **Architecture & Internals** | [Documentation Index](vm/docs/architecture/common/README.md) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.md) · [Hybrid GC & Memory](vm/docs/architecture/common/HYBRID-GC.md) · [ABI & Baseline JIT](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Directory Layout](vm/docs/architecture/common/DIRECTORY-LAYOUT.md) |
| **Quality & Benchmarks** | [Benchmarks (`turbo.2`)](vm/docs/benchmarks/turbo.2/BENCHMARK-turbo.2.md) · [Audit Summary](vm/docs/benchmarks/turbo.2/AUDIT-SUMMARY-turbo.2.md) · [Product Baseline](vm/docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](vm/docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](vm/docs/architecture/common/FORMAT.md) · [Engineering Policy](vm/AGENTS.md) |

---

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
