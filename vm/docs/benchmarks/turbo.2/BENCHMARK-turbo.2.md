# v0.18.0-turbo.2 release benchmarks

Measured December 15, 2026 on `v0.18.0-turbo.2` (`4581f664`, pinned to official QuickJS-NG `0.18.0` @ `d7215b0ad3`) across all **eight** platforms — Linux x86-64, AWS Graviton2 Linux ARM64, Android `arm64-v8a` static Bionic (16 KiB `PT_LOAD`), Windows x64 MSVC `/MT`, Windows x64 MinGW GCC 13.1, Intel macOS x86-64, Apple Silicon macOS ARM64 (Apple M1), and WebAssembly `wasm32-wasi` (Node.js v24 WASI & Wasmtime v48.0.11) — plus the full 100-package Real-World npm corpus (Native Linux + WASI) and all 8 `nsh_jscall` cohorts. Whole-bundle compiler memory and Web Frameworks Orders carry forward their verified `v0.17.0-turbo.9` receipts under [`../turbo.9/`](../turbo.9/). All newly measured cohorts ran strictly sequentially on dedicated pinned CPU cores with zero concurrent build or benchmark contention. See [Audit & verification summary](AUDIT-SUMMARY-turbo.2.md) for the `v0.18.0-turbo.2` verification matrix.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`4581f664`) | 2,428.1 | 35.35 | 123.63 | 172.1 |
| Linux ARM64 (`4581f664`) | 1,385.6 | 56.74 | 203.74 | 171.8 |
| Android `arm64-v8a` *(`4581f664`, Graviton2 static Bionic)* | 1,355.7 | 50.23 | 226.02 | 173.3 |
| Windows x64 MSVC `/MT` (`4581f664`) | 2,228.9 | 38.08 | 132.46 | 205.4 |
| Windows x64 MinGW (`4581f664`) | 2,375.9 | 36.45 | 125.48 | 205.2 |
| macOS x86-64 (`4581f664`) | +0.10% | -0.40% | +0.43% | 7/17 |
| macOS ARM64 (`4581f664`) | -0.15% | +0.82% | +0.29% | 5/17 |
| macOS x86-64 *(`4581f664`, Intel i5-7360U)* | 2,091.7 | 44.47 | 148.43 | 182.4 |
| macOS ARM64 *(`4581f664`, Apple M1)* | 3,462.1 | 21.57 | 78.74 | 163.5 |
| WebAssembly `wasm32` *(`4581f664`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,275.0 | 8,484.2 *(total)* | 163.56 *(JS-11)* | 95.2 *(linear)* |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,428.1 | 35.35 | 123.63 | 172.1 |
| Node v24.13.0 --jitless | 2,346.2 | 38.69 | 117.60 | 463.2 |
| Bellard QuickJS 2026-06-04 | 1,452.6 | 55.65 | 189.52 | 146.1 |
| QuickJS-NG 0.18.0 | 1,172.0 | 61.89 | 222.05 | 154.7 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 2,456.9 | 35.36 | 123.63 | 172.1 |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,434.3 | 35.06 | 125.18 | 172.0 |

On Linux x86-64 (`4581f664`), `v0.18.0-turbo.2` scored **2,428.1** on V8-v7 (**103.5% of Node v24.13.0 --jitless**, **1.67× Bellard QuickJS 2026-06-04**, **2.07× Stock QuickJS-NG 0.18.0**), led Node `--jitless` on micro56 (**35.35** vs **38.69 ns/op**, **1.094×**), and measured **-1.23%** on JetStream-17 body time vs `v0.18.0-turbo.1` (**123.63** vs **125.18 ms**, **7/17** workloads faster than Node `--jitless`).

## Change since v0.18.0-turbo.1

Same-session comparisons against `v0.18.0-turbo.1` (`c77992bd`). Positive V8-v7 changes and negative latency/time changes indicate improvements (`-1.23% to +0.72% JetStream-17 across all 6 same-host cohorts`; identical VM/ASM core with zero regressions):

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream wins vs t.1 |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`4581f664`) | -0.26% | +0.82% | -1.23% | 14/17 |
| Linux ARM64 (`4581f664`) | -0.17% | +1.11% | -0.34% | 10/17 |
| Windows x64 MSVC `/MT` (`4581f664`) | -0.13% | -0.94% | -1.12% | 11/17 |
| Windows x64 MinGW (`4581f664`) | -0.62% | +2.18% | +0.72% | 5/17 |
| macOS x86-64 (`4581f664`) | +0.10% | -0.40% | +0.43% | 7/17 |
| macOS ARM64 (`4581f664`) | -0.15% | +0.82% | +0.29% | 5/17 |

## C→JS Root `JS_Call` Microbenchmark (`nsh_jscall`, All 8 Platforms)

Measures fine-grained reactive JSX / host-driven `JS_Call` hotspots (`leaf_floor`, `closure_leaf`, `js_loop_closure_leaf`, `reactive_thunk`, `prop_getter_thunk`, `mount_component`):

| Platform | `0.18.0-turbo.2` Geomean (ns/call ↓) | `0.18.0-turbo.1` Geomean | Stock NG 0.18.0 | vs `t.13` | vs Stock NG ↑ | Receipt |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| Linux x86-64 (`LINUX_X86_64`) | **70.50** | 74.01 | 104.55 | **-4.74%** | **1.48×** | [md](nsh-jscall-linux-x86_64.md) · [json](nsh-jscall-linux-x86_64.json) |
| Linux ARM64 (`LINUX_AARCH64`) | **134.93** | 134.97 | 174.95 | **-0.03%** | **1.30×** | [md](nsh-jscall-linux-aarch64.md) · [json](nsh-jscall-linux-aarch64.json) |
| Android `arm64-v8a` (`ANDROID_ARM64`) | **133.13** | — | 173.03 | — | **1.30×** | [md](nsh-jscall-android-arm64.md) · [json](nsh-jscall-android-arm64.json) |
| Windows x64 MSVC `/MT` (`WIN_X86_64`) | **118.30** | 117.72 | 155.19 | **+0.49%** | **1.31×** | [md](nsh-jscall-win64-msvc.md) · [json](nsh-jscall-win64-msvc.json) |
| Windows x64 MinGW (`WIN_X86_64`) | **88.37** | 96.58 | 125.08 | **-8.50%** | **1.42×** | [md](nsh-jscall-win64-mingw.md) · [json](nsh-jscall-win64-mingw.json) |
| WebAssembly WASI (Wasmtime 48, `WASM32_TURBO`) | **151.76** | — | 163.30 | — | **1.08×** | [md](nsh-jscall-wasm32-wasi.md) · [json](nsh-jscall-wasm32-wasi.json) |
| macOS x86-64 (`MACOS_X86_64`, Intel i5-7360U) | **98.58** | 98.73 | 136.22 | **-0.15%** | **1.38×** | [md](nsh-jscall-macos-x86_64.md) · [json](nsh-jscall-macos-x86_64.json) |
| macOS ARM64 (`MACOS_ARM64`, Apple M1) | **53.80** | 54.15 | 65.88 | **-0.65%** | **1.22×** | [md](nsh-jscall-macos-arm64.md) · [json](nsh-jscall-macos-arm64.json) |

Key drivers of the `v0.18.0-turbo.2` release:
- **Hybrid GC Wave G1 (#37)**: `512 KiB` Full / `256 KiB` Minor threshold floor with Zeno-safe clamping + `JS_SetMemoryLimit` hook + zero-reclaim OOM-retry backoff (`514 -> 3..6` Full GCs), Property IC prune epoch gating, inline closure/`VAR_REF` walking, and batched cycle teardown (`EarleyBoyer` **+1.35%..+3.25%** across all 4 native desktop/server targets, Android V8-v7 **+1.53%**, Linux `nsh_jscall` `mount_component` **-24.5%**).
- **Opt-in GUI Frame-Budget GC Scheduler · Wave G1.5 (#38)**: 4 additive C APIs (`QJS_GCSchedulerConfigInit`, `QJS_SetGCScheduler`, `QJS_SetGCFrameMode`, `QJS_RunGCIdle`) with zero default-OFF overhead; 54k-node UI subtree unmount P50 **377× lower** (`7,161 -> 19 µs`), 150k-node resident tree P99 **28.2× lower** (`15,424 -> 547 µs`); end-to-end `nsh-engine` integration (~30 LOC in `drive()`) cuts 100k-row cyclic scroll max frame **32.46 -> 1.31 ms (24.8×, 0 drops)** and standalone C 60 FPS loop **40.73 -> 0.17 ms (244× vs Stock, 0 drops at 120 FPS, -31.6% peak RSS)**.
- **Multi-Platform Sanitizer CI Coverage (#39) & 2026-12-15 Audit Closures (`QJT-1215-01..04`)**: Wired Wave G1/G1.5 tests into all 6 `stability.yml` sanitizer jobs (14/14 PASS); fixed `QJS_DebugRegexMatch` capture buffer sizing (`lre_get_alloc_count`), added CMake `*ConfigVersion.cmake` + transitive `Threads::Threads`, hardened tight-limit Hybrid GC clamping & Arena debug-hook dedup, and synced all `0.18.0` architecture baseline pins.

## Real-world 100 npm Packages (Linux x86-64 Native + WASI)

See [Real-World 100 npm Packages report](realworld-npm100.md) for all 100 verified packages (100/100 exact SHA-256 digest match vs Node.js v24.13.0: Native Turbo **31.47 ms** [`1.42×` NG, `1.19×` Bellard], Wasmtime 48 **55.41 ms** [`1.30×` WASI NG], Node v24 WASI **87.19 ms** [`1.32×` WASI NG]).

## Whole-bundle compiler memory (Linux x86-64, `turbo.9` baseline)

Four alternating blocks (`v0.17.0-turbo.9`, `Bellard QuickJS 2026-06-04`, stock `QuickJS-NG 0.17.0`) compiling real-world bundles via `new Function(src)` followed by `std.gc()` on Ryzen 3 3300X CPU 2:

| Bundle | Source | Turbo Heap ↓ | QuickJS-NG 0.17.0 Heap | Bellard 2026-06-04 Heap | RssAnon (Turbo / NG / Bellard) | Compile ms (Turbo / NG / Bellard) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 252.5 KiB | **766,840 B** (-45.8% NG / -50.4% Bellard) | 1,414,400 B | 1,545,920 B | 1,500 / 2,256 / 2,178 KiB | 18.82 / 19.76 / 22.22 |
| `prettier.bundle.js` | 597.3 KiB | **2,568,544 B** (-49.2% NG / -53.6% Bellard) | 5,052,696 B | 5,537,056 B | 4,220 / 7,768 / 8,280 KiB | 77.99 / 76.46 / 84.78 |
| `typescript-compiler.js` | 1,228.6 KiB | **2,726,872 B** (-54.0% NG / -56.4% Bellard) | 5,932,392 B | 6,259,424 B | 3,992 / 8,160 / 9,228 KiB | 54.17 / 59.32 / 67.53 |

[Raw compiler-memory measurements](../turbo.9/compiler-memory-bundles.json)

## Workloads, configurations and hashes

- [Linux x86-64](linux-x86_64.md) · [raw measurements](linux-x86_64.json) · [nsh_jscall](nsh-jscall-linux-x86_64.md)
- [Linux ARM64](linux-aarch64.md) · [raw measurements](linux-aarch64.json) · [nsh_jscall](nsh-jscall-linux-aarch64.md)
- [Android arm64-v8a](android-arm64.md) · [raw measurements](android-arm64.json) · [nsh_jscall](nsh-jscall-android-arm64.md)
- [Windows x64 MSVC `/MT`](win64-msvc.md) · [raw measurements](win64-msvc.json) · [nsh_jscall](nsh-jscall-win64-msvc.md) · [2 MiB matched-stack supplement (`turbo.9`)](../turbo.9/win64-msvc-stack2m.json)
- [Windows x64 MinGW](win64-mingw.md) · [raw measurements](win64-mingw.json) · [nsh_jscall](nsh-jscall-win64-mingw.md)
- [macOS x86-64](macos-x86_64.md) · [raw measurements](macos-x86_64.json) · [nsh_jscall](nsh-jscall-macos-x86_64.md)
- [macOS ARM64](macos-arm64.md) · [raw measurements](macos-arm64.json) · [nsh_jscall](nsh-jscall-macos-arm64.md)
- [WebAssembly wasm32 (WASI)](wasm32-wasi.md) · [raw measurements](wasm32-wasi.json) · [nsh_jscall](nsh-jscall-wasm32-wasi.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Whole-bundle compiler memory raw measurements (`turbo.9` baseline)](../turbo.9/compiler-memory-bundles.json)
- [Web Frameworks & JSON Date raw measurements (`turbo.9` baseline)](../turbo.9/frameworks-orders.json)
- [Audit & verification summary](AUDIT-SUMMARY-turbo.2.md)

Each freshly measured configuration ran in a dedicated process on a pinned logical CPU (CPU 2 on local Ryzen 3 3300X, CPU 1 on AWS Graviton2) with zero concurrent builds or competing benchmarks. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs. JetStream-17 uses the same 103 pinned inputs on all platforms (17/17 pass for Turbo across all platforms; stock QuickJS-NG MSVC raises its known default 1 MiB stack limit error in `prettier-wtb`).
