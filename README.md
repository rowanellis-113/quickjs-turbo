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
    <img alt="QuickJS-Turbo v0.18.0-turbo.3 Linux x86-64 Benchmarks" src="vm/docs/architecture/common/assets/bench-native-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Full benchmark numbers (Linux x86-64, all 8 platforms &amp; whole-bundle compile memory)</summary>

**Linux x86-64 (v0.18.0-turbo.3 · `60cf9195`, Ryzen 3 3300X, GCC 13)**

| Engine | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,433.0 | 35.54 | 124.08 | 172.1 |
| `Node v24.13.0 --jitless` | 2,307.4 | 38.58 | 118.13 | 463.1 |
| Bellard QuickJS 2026-06-04 | 1,430.1 | 55.74 | 191.16 | 146.0 |
| QuickJS-NG 0.18.0 | 1,164.5 | 61.56 | 222.86 | 154.6 |

**x86-64 — AMD Ryzen 3 3300X (CPU 2)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 (GCC 13) | 2,433.0 | 35.54 | 124.08 | 172.1 | 105.4% |
| Windows x64 MinGW (GCC 13.1) | 2,321.8 | 36.24 | 127.93 | 205.6 | 97.4% |
| Windows x64 MSVC (19.50 `/MT`) | 2,244.1 | 38.05 | 134.63 | 205.0 | 94.1% |

**ARM64 — AWS Graviton2 (CPU 1)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Peer |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 (GCC 13) | 1,368.3 | 55.65 | 203.86 | 171.8 | 99.6% Node |
| Android arm64-v8a\* (Bionic) | 1,317.5 | 51.27 | 219.82 | 173.2 | 1.86× NG |

**macOS x86-64 — Intel Core i5-7360U (MacBookPro14,1, `v0.18.0-turbo.2` · `4581f664`, carried forward)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS x86-64 (Clang 15.0) | 2,091.7 | 44.47 | 148.43 | 182.4 | 95.6% |

**macOS ARM64 — Apple M1 (iMac21,2, `v0.18.0-turbo.2` · `4581f664`, carried forward)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 (Clang 14.0) | 3,462.1 | 21.57 | 78.74 | 163.5 | 109.0% |

<sub>\* `60cf9195` static Bionic on Graviton2 (16 KiB `PT_LOAD`, `typescript-octane` peak RSS `149.9 MiB`) · WebAssembly (`wasm32`) numbers are in the WebAssembly section below.</sub>

**Whole-bundle compile heap (Linux x86-64, post-`std.gc()`)**

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

</details>

[Full turbo.3 report & hashes](vm/docs/benchmarks/turbo.3/BENCHMARK-turbo.3.md) · [Audit & CI summary](vm/docs/benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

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

**AMD Ryzen 3 3300X (`60cf9195`) · Node v24 / Wasmtime 48 · Size: `-Oz`+gz · Linear peak: V8 / JSON**

| Engine | V8-v7 ↑ | JS-11 ms ↓ | Size KiB ↓ | Linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,295.0 / 1,059.0** | **163.85 / 181.97** | **535.6** | **95.25 / 70.88** |
| PORTABLE | 1,187.0 / 929.0 | 169.10 / 194.31 | 520.1 | 95.00 / 70.62 |
| Bellard 260604 | 922.0 / 804.0 | 215.76 / 244.59 | 316.9\* | 127.81 / 67.88 |
| QuickJS-NG 0.18 | 920.0 / 756.0 | 230.69 / 260.14 | 381.8 | 94.81 / 80.00 |

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
# Disable tail-call hot core: -DQJS_WASM_TAILCALL=OFF (CMake) or -DQJS_WASM_TAILCALL=0 (C macro)
```

</details>

[Architecture & build](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](vm/docs/benchmarks/turbo.3/wasm32-wasi.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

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

**Native (Linux x86-64, GCC 13, CPU 2, `60cf9195`) · 100 npm libraries · 100/100 match vs Node · `17.2 MiB` median peak RSS**

| Category | N | Turbo ms ↓ | PORTABLE ms ↓ | Bellard ms ↓ | NG ms ↓ | Turbo vs NG ↑ | Turbo vs Bel ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **49.0** | 46.8 | 68.2 | 89.1 | **1.82×** | **1.39×** |
| Crypto & IDs | 9 | **31.3** | 43.5 | 41.6 | 49.3 | **1.58×** | **1.33×** |
| Binary & Compression | 7 | **35.1** | 41.3 | 40.1 | 52.0 | **1.48×** | **1.14×** |
| Web & Routing | 8 | **22.5** | 21.7 | 28.2 | 32.5 | **1.45×** | **1.26×** |
| Utilities & Algorithms | 8 | **31.5** | 33.1 | 34.9 | 44.3 | **1.41×** | **1.11×** |
| Math & Geometry | 8 | **26.7** | 29.7 | 30.4 | 36.1 | **1.35×** | **1.14×** |
| Data Formats | 10 | **61.5** | 62.1 | 70.8 | 82.0 | **1.33×** | **1.15×** |
| Schema & Validation | 9 | **11.7** | 10.9 | 12.9 | 15.5 | **1.32×** | **1.11×** |
| Markdown & Templates | 7 | **32.9** | 31.9 | 37.8 | 43.4 | **1.32×** | **1.15×** |
| Parsers & AST | 10 | **92.0** | 97.7 | 103.7 | 121.1 | **1.32×** | **1.13×** |
| Date & Time | 6 | **13.6** | 12.7 | 15.1 | 17.5 | **1.29×** | **1.11×** |
| State & Reactivity | 9 | **21.2** | 20.2 | 28.1 | 25.8 | **1.22×** | **1.14×** |
| **Native 100-Lib Geomean** | **100** | **31.8** | 33.0 | 38.1\* | 44.5 | **1.40× (97/100)** | **1.18× (80/99\*)** |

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

**WebAssembly (`wasi-sdk-34 -O3`, CPU 2, `TZ=UTC`, `60cf9195`) · 100/100 digest match vs Node oracle · `22.7 MiB` median WT48 peak RSS**

| Category | N | WT48 Turbo / PORT / Bel / NG (ms ↓) | WT48 vs NG ↑ | Node v24 Turbo / PORT / Bel / NG (ms ↓) | Node vs NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **88.6** / 92.5 / 116.7 / 145.4 | **1.64×** | **110.4** / 145.2 / 143.2 / 167.4 | **1.52×** |
| Web & Routing | 8 | **40.5** / 43.3 / 50.7 / 54.2 | **1.34×** | **95.1** / 91.3 / 91.6 / 100.8 | **1.06×** |
| Markdown & Templates | 7 | **52.4** / 55.1 / 64.9 / 70.1 | **1.34×** | **100.4** / 124.3 / 119.0 / 141.5 | **1.41×** |
| Data Formats | 10 | **102.7** / 111.2 / 122.1 / 132.3 | **1.29×** | **132.2** / 166.7 / 153.1 / 170.2 | **1.29×** |
| Schema & Validation | 9 | **19.4** / 20.8 / 23.0 / 24.9 | **1.29×** | **47.9** / 61.2 / 55.1 / 61.7 | **1.29×** |
| Date & Time | 6 | **21.4** / 23.0 / 27.1 / 27.5 | **1.28×** | **60.5** / 69.1 / 54.5 / 72.5 | **1.20×** |
| Crypto & IDs | 9 | **63.2** / 72.2 / 79.6 / 79.5 | **1.26×** | **99.7** / 119.9 / 117.9 / 123.9 | **1.24×** |
| State & Reactivity | 9 | **33.3** / 34.5 / 48.7 / 41.1 | **1.23×** | **80.6** / 90.1 / 96.1 / 93.9 | **1.17×** |
| Parsers & AST | 10 | **152.5** / 170.1 / 184.9 / 185.2 | **1.22×** | **155.2** / 175.6 / 173.2 / 185.9 | **1.20×** |
| Math & Geometry | 8 | **48.4** / 55.0 / 58.5 / 58.3 | **1.20×** | **68.1** / 94.1 / 88.4 / 93.9 | **1.38×** |
| Utilities & Algorithms | 8 | **60.6** / 64.0 / 69.7 / 72.1 | **1.19×** | **75.8** / 108.5 / 103.8 / 111.6 | **1.47×** |
| Binary & Compression | 7 | **72.9** / 83.1 / 83.9 / 82.6 | **1.13×** | **80.6** / 126.3 / 109.0 / 118.8 | **1.47×** |
| **WASM 100-Lib Geomean** | **100** | **55.8** / 60.5 / 69.4\* / 71.4 | **1.28× (94/100)** | **89.8** / 111.3 / 105.8\* / 116.5 | **1.30× (87/100)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`). `WASM32_TURBO` beats `PORTABLE` by `1.08×` (`85/100`) on Wasmtime 48 and `1.24×` (`80/100`) on Node v24 WASI, and beats `Bellard` by `1.22×` (`93/99`) / `1.17×` (`77/99`).</sub>

</details>

[Full 100-library report](vm/docs/benchmarks/turbo.3/realworld-npm100.md) · [Benchmark harness](vm/tools/common/bench/realworld-npm100/README.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive explorer ↗](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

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
| **Quality & Benchmarks** | [Benchmarks (`turbo.3`)](vm/docs/benchmarks/turbo.3/BENCHMARK-turbo.3.md) · [Audit Summary](vm/docs/benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md) · [Product Baseline](vm/docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](vm/docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](vm/docs/architecture/common/FORMAT.md) · [Engineering Policy](vm/AGENTS.md) |

---

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
