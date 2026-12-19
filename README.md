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

We measured the **turbo.4 candidate** on December 19, 2026. The two Macs ran [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c). The other six targets ran [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4). The [published turbo.3 SDKs](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3) remain the current downloads.

On Linux x86-64, the candidate scored **2,397.2** on V8-v7, 2.08× stock QuickJS-NG and 104.9% of Node.js 24 with `--jitless`. Micro 56 took 35.15 ns/op and JetStream-17 took 126.13 ms.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#platforms">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-native-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-native-light.svg" />
    <img alt="QuickJS-Turbo turbo.4 candidate Linux x86-64 Benchmarks" src="vm/docs/architecture/common/assets/bench-native-dark.svg" width="100%" />
  </picture>
</a>

JetStream-17 body time fell by 0.23% to 1.07% across the seven native and Android targets. On Linux x86-64, latency across five C→JS cases rose 3.54% in 32 paired runs. On Linux ARM64 and Android, the initial Micro 56 slowdowns did not recur in 12-block repeats.

[Eight-platform turbo.4 report](vm/docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [Measurement checks](vm/docs/benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [Reproduce locally](#reproduce-benchmarks)

<details>
<summary>Eight targets, Linux peers and compiler memory</summary>

| Target | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream ms ↓ | JetStream vs turbo.3 | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](vm/docs/benchmarks/turbo.4/linux-x86_64.md) | 2,397.2 | 35.15 | 126.13 | -0.23% | 172.1 |
| [Linux ARM64](vm/docs/benchmarks/turbo.4/linux-aarch64.md) | 1,359.8 | 56.50 | 202.77 | -0.92% | 171.9 |
| [Android ARM64](vm/docs/benchmarks/turbo.4/android-arm64.md) | 1,286.2 | 51.19 | 219.26 | -1.07% | 173.1 |
| [Windows x64 MSVC](vm/docs/benchmarks/turbo.4/win64-msvc.md) | 2,173.0 | 38.73 | 138.16 | -0.44% | 205.0 |
| [Windows x64 MinGW](vm/docs/benchmarks/turbo.4/win64-mingw.md) | 2,328.1 | 36.27 | 125.75 | -0.93% | 205.1 |
| [macOS x86-64 (Intel)](vm/docs/benchmarks/turbo.4/macos-x86_64-pr56.md) | 2,087.1 | 44.43 | 143.27 | -0.90% | 184.5 |
| [macOS ARM64 (M1)](vm/docs/benchmarks/turbo.4/macos-arm64-pr56.md) | 3,496.8 | 21.48 | 77.91 | -0.28% | 163.3 |
| [WASI (Node.js)](vm/docs/benchmarks/turbo.4/wasm32-wasi.md) | 1,292.0 | 63.00 | 161.57 | -2.72% | — |
| [WASI (Wasmtime)](vm/docs/benchmarks/turbo.4/wasm32-wasi.md) | 1,021.0 | 72.07 | 181.05 | -1.74% | — |

JetStream uses 17 workloads on native targets and Android, and 11 on WASI. The percentage compares body time with turbo.3 on the same host. Micro 56 excludes `sort_bench`. Android ran static Bionic executables on Graviton2 under Linux. The two WASI rows use one module. Its linear memory and host RSS are reported separately.

**Linux x86-64 controls** · Ryzen 3 3300X · WSL2 · GCC 13.3 · CPU 2

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-17 ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,397.2 | 35.15 | 126.13 | 172.1 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,387.9 | 35.24 | 126.42 | 172.1 |
| Node v24.13.0 --jitless | 2,285.6 | 38.59 | 120.19 | 463.3 |
| Bellard QuickJS 2026-06-04 | 1,419.7 | 56.70 | 194.11 | 146.1 |
| QuickJS-NG 0.18.0 | 1,151.6 | 62.42 | 227.14 | 154.7 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 2,391.8 | 35.21 | 126.70 | 172.2 |

[C→JS results by platform](vm/docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md#calls-from-c-into-javascript) · [Individual repeats](vm/docs/benchmarks/turbo.4/repeats-by-case.csv)

**Archived turbo.9 compile heap (Linux x86-64, post-`std.gc()`)**

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

</details>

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

Each pair lists Node.js 24 WASI first and Wasmtime 48 second. The candidate module is 533.9 KiB after `wasm-opt -Oz` and gzip, 15.2 KiB (2.9%) larger than Portable. The timings use the original modules.

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-11 ms ↓ | -Oz + gzip KiB ↓ | V8 linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Turbo.4 candidate | 1,292.0 / 1,021.0 | 63.00 / 72.07 | 161.57 / 181.05 | 533.9 | 95.25 |
| Portable | 1,188.0 / 923.0 | 73.50 / 89.01 | 170.33 / 196.47 | 518.7 | 95.00 |
| QuickJS-NG 0.18.0 | 924.0 / 743.0 | 84.44 / 104.81 | 232.22 / 260.36 | 381.8 | 94.81 |
| Bellard 2026-06-04 | 923.0 / 795.0 | 91.40 / 109.28 | 215.22 / 245.74 | 316.9 | 127.81 |

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
# Disable tail-call hot core: -DQJS_WASM_TAILCALL=OFF (CMake) or -DQJS_WASM_TAILCALL=0 (C macro)
```

</details>

[Architecture & build](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](vm/docs/benchmarks/turbo.4/wasm32-wasi.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

## Real-World JS · 100 npm Packages

All 100 package digests matched the Node.js reference on Linux x86-64, Wasmtime and Node WASI. The table shows geometric mean body times across two blocks in opposite order. Stock NG is QuickJS-NG 0.18.0. This run did not include turbo.3.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (Native)" src="vm/docs/architecture/common/assets/bench-realworld-dark.svg" width="100%" />
  </picture>
</a>

| Host | Turbo ms ↓ | Portable ms ↓ | NG ms ↓ | vs NG ↑ | Faster than NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 32.345 | 33.269 | 45.581 | 1.41× | 97/100 |
| Wasmtime 48 | 57.450 | 62.117 | 73.433 | 1.28× | 93/100 |
| Node.js 24 WASI | 92.932 | 115.914 | 122.286 | 1.32× | 85/100 |

<details>
<summary>Linux x86-64 by category</summary>

| Category | Packages | Turbo ms | Portable ms | Bellard ms | NG ms | vs NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | 49.77 | 48.72 | 70.13 | 91.77 | 1.84× |
| Crypto & IDs | 9 | 31.79 | 39.88 | 41.23 | 49.85 | 1.57× |
| Web & Routing | 8 | 22.98 | 22.29 | 29.20 | 33.70 | 1.47× |
| Binary & Compression | 7 | 35.41 | 41.38 | 40.57 | 50.96 | 1.44× |
| Utilities & Algorithms | 8 | 32.14 | 33.41 | 36.20 | 44.99 | 1.40× |
| Schema & Validation | 9 | 11.75 | 11.25 | 13.23 | 16.08 | 1.37× |
| Math & Geometry | 8 | 27.65 | 30.06 | 31.04 | 37.16 | 1.34× |
| Markdown & Templates | 7 | 33.45 | 32.39 | 39.75 | 44.67 | 1.34× |
| Data Formats | 10 | 63.72 | 62.88 | 72.36 | 84.53 | 1.33× |
| Parsers & AST | 10 | 94.80 | 100.62 | 107.30 | 125.06 | 1.32× |
| Date & Time | 6 | 13.94 | 13.29 | 15.60 | 18.10 | 1.30× |
| State & Reactivity | 9 | 20.94 | 19.97 | 28.08 | 26.32 | 1.26× |

Bellard completed 99 packages. Its native build lacked `DOMException` for `p-queue`. The [turbo.3 archive](vm/docs/benchmarks/turbo.3/realworld-npm100.md) also records nine upstream test suites, which were outside this run.

</details>

**WASI** · Wasmtime 48 and Node.js 24 · `TZ=UTC`

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (WebAssembly WASM32_TURBO)" src="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>WASI by category</summary>

| Category | Packages | Wasmtime ms | vs NG ↑ | Node WASI ms | vs NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | 90.54 | 1.63× | 111.33 | 1.57× |
| Crypto & IDs | 9 | 63.87 | 1.27× | 103.24 | 1.27× |
| Web & Routing | 8 | 40.76 | 1.39× | 101.27 | 1.05× |
| Binary & Compression | 7 | 73.18 | 1.14× | 86.95 | 1.43× |
| Utilities & Algorithms | 8 | 62.53 | 1.18× | 77.68 | 1.53× |
| Schema & Validation | 9 | 20.66 | 1.22× | 43.21 | 1.57× |
| Math & Geometry | 8 | 50.40 | 1.19× | 71.63 | 1.40× |
| Markdown & Templates | 7 | 54.55 | 1.34× | 106.95 | 1.36× |
| Data Formats | 10 | 106.52 | 1.35× | 139.91 | 1.28× |
| Parsers & AST | 10 | 158.76 | 1.19× | 162.38 | 1.18× |
| Date & Time | 6 | 22.37 | 1.26× | 62.60 | 1.20× |
| State & Reactivity | 9 | 33.93 | 1.22× | 86.26 | 1.11× |

Bellard returned no result marker for `p-queue` on either WASI host. See the [full package table](vm/docs/benchmarks/turbo.4/realworld-npm100.md) for all measured peers.

</details>

[Full 100-library report](vm/docs/benchmarks/turbo.4/realworld-npm100.md) · [Benchmark harness](vm/tools/common/bench/realworld-npm100/README.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive explorer ↗](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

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
| **Quality & Benchmarks** | [Eight-platform turbo.4 report](vm/docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [Measurement checks](vm/docs/benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) · [Product Baseline](vm/docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](vm/docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](vm/docs/architecture/common/FORMAT.md) · [Engineering Policy](vm/AGENTS.md) |

---

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
