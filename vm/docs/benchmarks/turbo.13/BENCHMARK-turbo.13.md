# v0.17.0-turbo.13 release benchmarks

Measured December 12, 2026 on `v0.17.0-turbo.13` (`4f390cbd` / Intel macOS `d5c5e44f`, identical VM code) across all **eight** platforms — Linux x86-64, AWS Graviton2 Linux ARM64, Android `arm64-v8a` static Bionic (16 KiB `PT_LOAD`), Windows x64 MSVC `/MT`, Windows x64 MinGW GCC 13.1, Intel macOS x86-64, Apple Silicon macOS ARM64 (M1), and WebAssembly `wasm32-wasi` (Node.js v24 WASI & Wasmtime v48.0.11) — plus the full 100-package Real-World npm corpus (Native Linux + WASI) and the full 8-platform `nsh_jscall` C→JS root `JS_Call` microbenchmark. Whole-bundle compiler memory and Web Frameworks Orders carry forward their verified `v0.17.0-turbo.9` receipts under [`../turbo.9/`](../turbo.9/). All newly measured cohorts ran strictly sequentially on dedicated pinned CPU cores with zero concurrent build or benchmark contention. See [Audit & verification summary](AUDIT-SUMMARY-turbo.13.md) for the `v0.17.0-turbo.13` verification matrix.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`4f390cbd`) | 2,430.4 | 35.30 | 125.45 | 172.0 |
| Linux ARM64 (`4f390cbd`) | 1,371.9 | 56.09 | 202.77 | 171.7 |
| Android `arm64-v8a` *(`4f390cbd`, Graviton2 static Bionic)* | 1,332.5 | 50.40 | 223.77 | 173.1 |
| Windows x64 MSVC `/MT` (`4f390cbd`) | 2,255.8 | 38.33 | 133.16 | 205.4 |
| Windows x64 MinGW (`4f390cbd`) | 2,338.6 | 36.17 | 128.58 | 205.5 |
| macOS x86-64 (i5-7360U, `d5c5e44f`) | 2,106.5 | 44.44 | 146.72 | 185.6 |
| macOS ARM64 (Apple M1, `4f390cbd`) | 3,468.0 | 21.40 | 78.46 | 163.3 |
| WebAssembly `wasm32` *(`4f390cbd`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,264.0 | 8,370.8 *(total)* | 162.48 *(JS-11)* | 95.2 *(linear)* |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 2,430.4 | 35.30 | 125.45 | 172.0 |
| Node v24.13.0 --jitless | 2,335.8 | 38.50 | 117.04 | 463.0 |
| Bellard QuickJS 2026-06-04 | 1,447.7 | 55.59 | 190.25 | 146.0 |
| QuickJS-NG 0.17.0 | 1,167.5 | 61.63 | 221.26 | 154.6 |
| QuickJS-Turbo (turbo.13 density) | 2,432.2 | 35.34 | 124.72 | 171.9 |
| QuickJS-Turbo (turbo.12) | 2,387.8 | 35.30 | 128.70 | 172.0 |

On Linux x86-64 (`4f390cbd`), `turbo.13` scored **2,430.4** on V8-v7 (**104.0% of Node v24.13.0 --jitless**, **1.68× Bellard QuickJS 2026-06-04**, **2.08× Stock QuickJS-NG 0.17.0**), led Node `--jitless` on micro56 (**35.30** vs **38.50 ns/op**, **1.091×**), and cut JetStream-17 body time **-2.53%** vs `turbo.12` (**125.45** vs **128.70 ms**, **7/17** workloads faster than Node `--jitless`).

## Change since v0.17.0-turbo.12

Same-session comparisons against `v0.17.0-turbo.12`. Positive V8-v7 changes and negative latency/time changes indicate improvements (`-2.53% to +0.22% JetStream-17 across all 5 same-host cohorts`):

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream wins vs t.12 |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`4f390cbd`) | +1.79% | +0.00% | -2.53% | 11/17 |
| Linux ARM64 (`4f390cbd`) | +1.02% | +0.00% | -2.44% | 11/17 |
| Windows x64 MSVC `/MT` (`4f390cbd`) | +0.58% | +0.02% | +0.11% | 7/17 |
| Windows x64 MinGW (`4f390cbd`) | +0.29% | +0.44% | +0.22% | 11/17 |
| macOS x86-64 (`d5c5e44f`) | +0.18% | +0.31% | -1.01% | 11/17 |

## C→JS Root `JS_Call` Microbenchmark (`nsh_jscall`, All 8 Platforms)

Measures fine-grained reactive JSX / host-driven `JS_Call` hotspots (`leaf_floor`, `closure_leaf`, `js_loop_closure_leaf`, `reactive_thunk`, `prop_getter_thunk`, `mount_component`) introduced in PR #27 and extended in PR #29:

| Platform | `turbo.13` Geomean (ns/call ↓) | `turbo.12` Geomean | Stock NG 0.17.0 | vs `turbo.12` | vs Stock NG ↑ | Receipt |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| Linux x86-64 (`LINUX_X86_64`) | **81.36** | 94.56 | 104.71 | **-13.96%** | **1.29×** | [md](nsh-jscall-linux-x86_64.md) · [json](nsh-jscall-linux-x86_64.json) |
| Linux ARM64 (`LINUX_AARCH64`) | **133.95** | 167.01 | 173.68 | **-19.80%** | **1.30×** | [md](nsh-jscall-linux-aarch64.md) · [json](nsh-jscall-linux-aarch64.json) |
| Android `arm64-v8a` (`ANDROID_ARM64`) | **133.25** | — | 173.30 | — | **1.30×** | [md](nsh-jscall-android-arm64.md) · [json](nsh-jscall-android-arm64.json) |
| Windows x64 MSVC `/MT` (`WIN_X86_64`) | **117.38** | 123.36 | 156.53 | **-4.85%** | **1.33×** | [md](nsh-jscall-win64-msvc.md) · [json](nsh-jscall-win64-msvc.json) |
| Windows x64 MinGW (`WIN_X86_64`) | **90.77** | 93.59 | 126.81 | **-3.01%** | **1.40×** | [md](nsh-jscall-win64-mingw.md) · [json](nsh-jscall-win64-mingw.json) |
| WebAssembly WASI (Wasmtime 48, `WASM32_TURBO`) | **150.74** | — | 168.07 | — | **1.11×** | [md](nsh-jscall-wasm32-wasi.md) · [json](nsh-jscall-wasm32-wasi.json) |
| macOS x86-64 (`MACOS_X86_64`, Intel i5-7360U) | **97.65** | 114.20 | 135.13 | **-14.49%** | **1.38×** | [md](macos-x86_64.md) · [json](nsh-jscall-macos-x86_64.json) |
| macOS ARM64 (`MACOS_ARM64`, Apple M1) | **54.13** | — | 65.56 | — | **1.21×** | [md](macos-arm64.md) · [json](nsh-jscall-macos-arm64.json) |

Key drivers of the `v0.17.0-turbo.13` release:
- **Dual-delimiter greedy RegExp scans & borrowed property read null/branch fusion (#25, contributed by @wangcch + x86/WASM32 alignment)**: lifts V8-v7 by **+1.78%** on Linux x86-64 (`2,430.4`, **104.0%** of Node `--jitless`), **+1.02%** on Linux ARM64 (`1,371.9`, **99.7%** of Node `--jitless`), and **+0.39%** on Apple M1 (`3,468.0`, **109.3%** of Node), while cutting JetStream-17 body time by **−2.53%** on Linux x86-64, **−2.44%** on Linux ARM64, **−1.22%** on Apple M1 (`78.46 ms`, beating Node `--jitless` `79.23 ms`), and **−1.01%** on Intel macOS (`146.72 ms`).
- **O(1) IC invalidation/eviction, cold slab gating, Hybrid GC backoff & binary-search TDZ planning (#26)**: eliminates quadratic binding-cell invalidation and prototype-free IC eviction scans.
- **Cold-root straightline bypass (`FRAME_ROOT_SL_BIT`), small-heap (`< 1 MiB`) minor-GC skip & `js_array_find` interrupt double-free fix (#27, #29)**: cuts `nsh_jscall` C→JS reactive root call geomean by **−19.8%** on Linux ARM64, **−14.5%** on macOS x86-64, **−14.0%** on Linux x86-64, **−4.85%** on Win64 MSVC, and **−3.01%** on Win64 MinGW (**1.21×–1.40×** faster than stock QuickJS-NG across all 7 native targets).
- **2026-12-12 daily audit closures & `QJS_DEBUGGER=OFF` CLI diagnostics (#28)**: closes `QJT-1212-01`..`QJT-1212-06` across debugger, CDP JSON/heap snapshot, CLI overlay, and release doc gates.

## Real-world 100 npm Packages (Linux x86-64 Native + WASI)

See [Real-World 100 npm Packages report](realworld-npm100.md) for all 100 verified packages (100/100 exact SHA-256 digest match vs Node.js v24.13.0: Native Turbo **31.67 ms** [`1.40×` NG, `1.18×` Bellard], Wasmtime 48 **55.59 ms** [`1.29×` WASI NG], Node v24 WASI **89.72 ms** [`1.30×` WASI NG]).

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
- [macOS x86-64](macos-x86_64.md) · [raw measurements](macos-x86_64.json) · [nsh_jscall raw](nsh-jscall-macos-x86_64.json)
- [macOS ARM64](macos-arm64.md) · [raw measurements](macos-arm64.json) · [nsh_jscall raw](nsh-jscall-macos-arm64.json)
- [WebAssembly wasm32 (WASI)](wasm32-wasi.md) · [raw measurements](wasm32-wasi.json) · [nsh_jscall](nsh-jscall-wasm32-wasi.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Whole-bundle compiler memory raw measurements (`turbo.9` baseline)](../turbo.9/compiler-memory-bundles.json)
- [Web Frameworks & JSON Date raw measurements (`turbo.9` baseline)](../turbo.9/frameworks-orders.json)
- [Audit & verification summary](AUDIT-SUMMARY-turbo.13.md)

Each freshly measured configuration ran in a dedicated process on a pinned logical CPU (CPU 2 on local Ryzen 3 3300X, CPU 1 on AWS Graviton2, Darwin affinity tag 1 / P-core lock on macOS) with zero concurrent builds or competing benchmarks. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs. JetStream-17 uses the same 103 pinned inputs on all platforms (17/17 pass for Turbo across all platforms; stock QuickJS-NG MSVC raises its known default 1 MiB stack limit error in `prettier-wtb`).
