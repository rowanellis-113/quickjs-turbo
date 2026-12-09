# v0.17.0-turbo.11 release benchmarks

Measured December 9, 2026 on the `v0.17.0-turbo.11` codebase (`6508eeea`, full SHA `6508eeea8d90cb7bc00a2d40ec361bf78b126e7d`) across seven freshly benchmarked platforms (Linux x86-64, AWS Graviton2 Linux ARM64, Android `arm64-v8a` static Bionic with 16 KiB `PT_LOAD`, Windows x64 MSVC `/MT`, Windows x64 MinGW GCC 13.1, Intel macOS x86-64, and WebAssembly `wasm32-wasi` across Node.js v24 WASI & Wasmtime v48.0.11) plus the full 100-package Real-World npm corpus (Native Linux + macOS x86-64 + WASI). Apple Silicon macOS ARM64 (`098a4183`) carries forward its verified `v0.17.0-turbo.10` receipt under [`../turbo.10/`](../turbo.10/); whole-bundle compiler memory and Web Frameworks Orders carry forward their verified `v0.17.0-turbo.9` receipts under [`../turbo.9/`](../turbo.9/). All newly measured cohorts ran strictly sequentially on dedicated pinned CPU cores with zero concurrent build or benchmark contention. See [Audit & verification summary](AUDIT-SUMMARY-turbo.11.md) for the `v0.17.0-turbo.11` verification matrix.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`6508eeea`) | 2,425.6 | 35.25 | 124.74 | 172.0 |
| Linux ARM64 (`6508eeea`) | 1,359.0 | 55.23 | 206.54 | 171.7 |
| Android `arm64-v8a` *(`6508eeea`, Graviton2 static Bionic)* | 1,322.6 | 50.45 | 224.87 | 173.2 |
| Windows x64 MSVC `/MT` (`6508eeea`) | 2,253.0 | 38.29 | 132.83 | 204.6 |
| Windows x64 MinGW (`6508eeea`) | 2,336.6 | 36.57 | 127.10 | 205.3 |
| macOS x86-64 (i5-7360U, `6508eeea`) | 2,060.6 | 44.52 | 148.57 | 179.5 |
| macOS ARM64 *(`turbo.10` `098a4183` baseline)* | 3,439.9 | 21.60 | 79.91 | 178.9 |
| WebAssembly `wasm32` *(`6508eeea`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,298.0 | 8,341.4 *(total)* | 158.30 *(JS-11)* | 95.2 *(linear)* |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 2,425.6 | 35.25 | 124.74 | 172.0 |
| Node v24.13.0 --jitless | 2,375.1 | 38.45 | 115.65 | 463.5 |
| Bellard QuickJS 2026-06-04 | 1,455.8 | 55.42 | 188.95 | 146.1 |
| QuickJS-NG 0.17.0 | 1,193.7 | 61.38 | 219.78 | 154.6 |
| QuickJS-Turbo (turbo.11 density) | 2,416.5 | 35.21 | 124.90 | 172.0 |
| QuickJS-Turbo (turbo.10) | 2,395.4 | 34.95 | 127.18 | 171.9 |

On Linux x86-64 (`6508eeea`), `turbo.11` scored **2,425.6** on V8-v7 (**102.1% of Node v24.13.0 --jitless**, **1.67× Bellard QuickJS 2026-06-04**, **2.03× Stock QuickJS-NG 0.17.0**), led Node `--jitless` on micro56 (**35.25** vs **38.45 ns/op**, **1.091×**), and cut JetStream-17 body time **1.92%** vs `turbo.10` (**124.74** vs **127.18 ms**, **7/17** workloads faster than Node `--jitless`).

## Change since v0.17.0-turbo.10

Same-session comparisons against `v0.17.0-turbo.10` (`428dd30a`; Intel macOS against `3081acec`). Positive V8-v7 changes and negative latency/time changes indicate improvements. All five same-host cohorts improved on **JetStream-17** (`-0.47%` to `-3.58%`):

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream wins vs t.10 |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`6508eeea`) | +1.26% | +0.88% | -1.92% | 11/17 |
| Linux ARM64 (`6508eeea`) | +0.86% | -2.87% | -1.79% | 13/17 |
| Windows x64 MSVC `/MT` (`6508eeea`) | +1.99% | -2.09% | -3.58% | 12/17 |
| Windows x64 MinGW (`6508eeea`) | -0.87% | -0.81% | -0.47% | 8/17 |
| macOS x86-64 (`6508eeea`) | +0.70% | +2.31% | -1.70% | 10/17 |

Key drivers of the `v0.17.0-turbo.11` release:
- **Sanitizer coverage across native Turbo VM, `WASM32_TURBO`, and GC/JSArena**: ASan/UBSan/LSan/TSan & Valgrind coverage across all assembly VM & allocator hot paths, plus continuous libFuzzer (`fuzz_bytecode_read` OOB read hardening in `JS_ReadFunctionBytecode`).
- **Audit & security closures**: CDP session lifecycle ownership fixes, module bytecode reader leak & OOM table cleanup fixes, `WASM32_TURBO` accessor fast-frame arena fallback, ARM64 BTI/PAC assembly annotations, and GHCR loopback-bound multi-arch runtime Docker image (`ghcr.io/rowanellis-113/quickjs-turbo`).
- **RegExp 8-bit atom-run specialization**: restored V8-v7 RegExp throughput while retaining strict `-Werror` compatibility with `QJS_REGEXP_NO_WIDTH8`.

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
- [macOS x86-64](macos-x86_64.md) · [raw measurements](macos-x86_64.json) · [macOS 100 npm report](macos-x86_64-realworld-npm100.md)
- [macOS ARM64 (`turbo.10` baseline)](../turbo.10/macos-arm64.md) · [raw measurements](../turbo.10/macos-arm64.json)
- [WebAssembly wasm32 (WASI)](wasm32-wasi.md) · [raw measurements](wasm32-wasi.json)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Whole-bundle compiler memory raw measurements (`turbo.9` baseline)](../turbo.9/compiler-memory-bundles.json)
- [Web Frameworks & JSON Date raw measurements (`turbo.9` baseline)](../turbo.9/frameworks-orders.json)
- [Audit & verification summary](AUDIT-SUMMARY-turbo.11.md)

Each freshly measured configuration ran in a dedicated process on a pinned logical CPU (CPU 2 on local Ryzen 3 3300X, CPU 1 on AWS Graviton2) with zero concurrent builds or competing benchmarks. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs. JetStream-17 uses the same 103 pinned inputs on all platforms (17/17 pass for Turbo across all platforms; stock QuickJS-NG MSVC raises its known default 1 MiB stack limit error in `prettier-wtb`).
