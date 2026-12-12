# v0.17.0-turbo.12 release benchmarks

Measured December 11, 2026 on the `v0.17.0-turbo.12` engine commit (`fac9250c`, full SHA `fac9250c14874cd33670b9d9c681eac4f0efcf5f`) across all **eight** platforms — Linux x86-64, AWS Graviton2 Linux ARM64, Android `arm64-v8a` static Bionic (16 KiB `PT_LOAD`), Windows x64 MSVC `/MT`, Windows x64 MinGW GCC 13.1, Intel macOS x86-64, Apple Silicon macOS ARM64 (M1), and WebAssembly `wasm32-wasi` (Node.js v24 WASI & Wasmtime v48.0.11) — plus the full 100-package Real-World npm corpus (Native Linux + WASI). Whole-bundle compiler memory and Web Frameworks Orders carry forward their verified `v0.17.0-turbo.9` receipts under [`../turbo.9/`](../turbo.9/). All newly measured cohorts ran strictly sequentially on dedicated pinned CPU cores with zero concurrent build or benchmark contention. See [Audit & verification summary](AUDIT-SUMMARY-turbo.12.md) for the `v0.17.0-turbo.12` verification matrix.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`fac9250c`) | 2,388.2 | 35.35 | 126.41 | 172.1 |
| Linux ARM64 (`fac9250c`) | 1,354.6 | 55.61 | 207.65 | 171.7 |
| Android `arm64-v8a` *(`fac9250c`, Graviton2 static Bionic)* | 1,327.4 | 49.92 | 221.07 | 173.3 |
| Windows x64 MSVC `/MT` (`fac9250c`) | 2,245.0 | 38.26 | 133.34 | 204.7 |
| Windows x64 MinGW (`fac9250c`) | 2,395.7 | 35.65 | 123.83 | 205.5 |
| macOS x86-64 (i5-7360U, `fac9250c`) | 2,093.3 | 44.28 | 148.54 | 188.8 |
| macOS ARM64 (Apple M1, `fac9250c`) | 3,454.5 | 21.38 | 79.43 | 163.3 |
| WebAssembly `wasm32` *(`fac9250c`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,279.0 | 8,476.0 *(total)* | 162.30 *(JS-11)* | 95.2 *(linear)* |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 2,388.2 | 35.35 | 126.41 | 172.1 |
| Node v24.13.0 --jitless | 2,362.9 | 36.58 | 115.46 | 462.8 |
| Bellard QuickJS 2026-06-04 | 1,444.0 | 55.86 | 190.70 | 146.1 |
| QuickJS-NG 0.17.0 | 1,163.0 | 61.68 | 221.88 | 154.6 |
| QuickJS-Turbo (turbo.12 density) | 2,379.6 | 35.46 | 126.48 | 172.0 |
| QuickJS-Turbo (turbo.11) | 2,379.2 | 36.06 | 127.09 | 172.1 |

On Linux x86-64 (`fac9250c`), `turbo.12` scored **2,388.2** on V8-v7 (**101.1% of Node v24.13.0 --jitless**, **1.65× Bellard QuickJS 2026-06-04**, **2.05× Stock QuickJS-NG 0.17.0**), led Node `--jitless` on micro56 (**35.35** vs **36.58 ns/op**, **1.035×**), and improved JetStream-17 body time **-0.54%** vs `turbo.11` (**126.41** vs **127.09 ms**, **7/17** workloads faster than Node `--jitless`).

## Change since v0.17.0-turbo.11

Same-session comparisons against `v0.17.0-turbo.11` (`0d86ced6`). Positive V8-v7 changes and negative latency/time changes indicate improvements (`-2.26% to +1.32% JetStream-17 across all 5 same-host cohorts`):

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream wins vs t.11 |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`fac9250c`) | +0.38% | -1.95% | -0.54% | 11/17 |
| Linux ARM64 (`fac9250c`) | -0.67% | -0.84% | +1.32% | 4/17 |
| Windows x64 MSVC `/MT` (`fac9250c`) | -0.24% | -0.55% | +0.14% | 6/17 |
| Windows x64 MinGW (`fac9250c`) | +2.67% | -2.51% | -2.26% | 17/17 |
| macOS x86-64 (`fac9250c`) | +0.51% | -0.65% | -0.76% | 10/17 |

Key drivers of the `v0.17.0-turbo.12` release:
- **Cross-platform prototype `length` getter cache & plain-object indexed get (#21)**: 64-entry `QjsLengthCacheEntry` (`fast_cache_slots[7]` / Win64 slot `5`) + inline non-exotic `JS_CLASS_OBJECT` integer `OP_get_array_el` / `OP_get_array_el2` + `js_try_fast_borrowed_leaf` aligned across all 8 platforms (4×–10.8× on DOM/NodeList-style private `#length` + indexed loops, with −0.55% to −2.49% `micro56` improvements across all five same-host platforms).
- **CDP security & quality audit closures (#23)**: HTTP/WebSocket NUL-truncation & duplicate `Host` rejection, idle slowloris connection reaper, WS buffer overflow rollback, `cdp-remote-object.c` data-shadows-accessor fix, `INT_MAX` line/column guards, and exception hygiene.
- **Architecture overview documentation (#22)**: concise end-to-end "How it works" diagram and design rationale in `README.md`.

## Real-world 100 npm Packages (Linux x86-64 Native + WASI)

See [Real-World 100 npm Packages report](realworld-npm100.md) for all 100 verified packages (100/100 exact SHA-256 digest match vs Node.js v24.13.0 across Native Turbo, Wasmtime 48 `WASM32_TURBO`, and Node v24 WASI `WASM32_TURBO`).

## Whole-bundle compiler memory (Linux x86-64, `turbo.9` baseline)

Four alternating blocks (`v0.17.0-turbo.9`, `Bellard QuickJS 2026-06-04`, stock `QuickJS-NG 0.17.0`) compiling real-world bundles via `new Function(src)` followed by `std.gc()` on Ryzen 3 3300X CPU 2:

| Bundle | Source | Turbo Heap ↓ | QuickJS-NG 0.17.0 Heap | Bellard 2026-06-04 Heap | RssAnon (Turbo / NG / Bellard) | Compile ms (Turbo / NG / Bellard) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 252.5 KiB | **766,840 B** (-45.8% NG / -50.4% Bellard) | 1,414,400 B | 1,545,920 B | 1,500 / 2,256 / 2,178 KiB | 18.82 / 19.76 / 22.22 |
| `prettier.bundle.js` | 597.3 KiB | **2,568,544 B** (-49.2% NG / -53.6% Bellard) | 5,052,696 B | 5,537,056 B | 4,220 / 7,768 / 8,280 KiB | 77.99 / 76.46 / 84.78 |
| `typescript-compiler.js` | 1,228.6 KiB | **2,726,872 B** (-54.0% NG / -56.4% Bellard) | 5,932,392 B | 6,259,424 B | 3,992 / 8,160 / 9,228 KiB | 54.17 / 59.32 / 67.53 |

[Raw compiler-memory measurements](../turbo.9/compiler-memory-bundles.json)

## Workloads, configurations and hashes

- [Linux x86-64](linux-x86_64.md) · [raw measurements](linux-x86_64.json)
- [Linux ARM64](linux-aarch64.md) · [raw measurements](linux-aarch64.json)
- [Android arm64-v8a](android-arm64.md) · [raw measurements](android-arm64.json)
- [Windows x64 MSVC `/MT`](win64-msvc.md) · [raw measurements](win64-msvc.json) · [2 MiB matched-stack supplement (`turbo.9`)](../turbo.9/win64-msvc-stack2m.json)
- [Windows x64 MinGW](win64-mingw.md) · [raw measurements](win64-mingw.json)
- [macOS x86-64 (`turbo.13`)](../turbo.13/macos-x86_64.md) · [raw measurements](../turbo.13/macos-x86_64.json) · [nsh_jscall](../turbo.13/nsh-jscall-macos-x86_64.json) · [previous `turbo.12`](macos-x86_64.md)
- [macOS ARM64 (`turbo.13`)](../turbo.13/macos-arm64.md) · [raw measurements](../turbo.13/macos-arm64.json) · [nsh_jscall](../turbo.13/nsh-jscall-macos-arm64.json) · [previous `turbo.12`](macos-arm64.md)
- [WebAssembly wasm32 (WASI)](wasm32-wasi.md) · [raw measurements](wasm32-wasi.json)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Whole-bundle compiler memory raw measurements (`turbo.9` baseline)](../turbo.9/compiler-memory-bundles.json)
- [Web Frameworks & JSON Date raw measurements (`turbo.9` baseline)](../turbo.9/frameworks-orders.json)
- [Audit & verification summary](AUDIT-SUMMARY-turbo.12.md)

Each freshly measured configuration ran in a dedicated process on a pinned logical CPU (CPU 2 on local Ryzen 3 3300X, CPU 1 on AWS Graviton2, Darwin affinity tag 1 / P-core lock on macOS) with zero concurrent builds or competing benchmarks. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs. JetStream-17 uses the same 103 pinned inputs on all platforms (17/17 pass for Turbo across all platforms; stock QuickJS-NG MSVC raises its known default 1 MiB stack limit error in `prettier-wtb`).
