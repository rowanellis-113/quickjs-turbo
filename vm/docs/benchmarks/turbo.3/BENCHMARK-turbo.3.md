# v0.18.0-turbo.3 release benchmarks

Measured December 16–17, 2026 on `v0.18.0-turbo.3` (`60cf9195` / `0a7deeb4` / `b4f21ad4`, pinned to official QuickJS-NG `0.18.0` @ `d7215b0ad3`) across all **eight** platforms — Linux x86-64, AWS Graviton2 Linux ARM64, Android `arm64-v8a` static Bionic (16 KiB `PT_LOAD`), Windows x64 MSVC `/MT`, Windows x64 MinGW GCC 13.1, Intel macOS x86-64, Apple Silicon macOS ARM64 (Apple M1), and WebAssembly `wasm32-wasi` (Node.js v24 WASI & Wasmtime v48.0.11) — plus the full 100-package Real-World npm corpus (Native Linux + WASI) and all 8 `nsh_jscall` cohorts. Whole-bundle compiler memory and Web Frameworks Orders carry forward their verified `v0.17.0-turbo.9` receipts under [`../turbo.9/`](../turbo.9/). All eight platform cohorts ran strictly sequentially on dedicated pinned CPU cores with zero concurrent build or benchmark contention. See [Audit & verification summary](AUDIT-SUMMARY-turbo.3.md) for the `v0.18.0-turbo.3` verification matrix.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`60cf9195`) | 2,433.0 | 35.54 | 124.08 | 172.1 |
| Linux ARM64 (`60cf9195`) | 1,368.3 | 55.65 | 203.86 | 171.8 |
| Android `arm64-v8a` *(`60cf9195`, Graviton2 static Bionic)* | 1,317.5 | 51.27 | 219.82 | 173.2 |
| Windows x64 MSVC `/MT` (`60cf9195`) | 2,244.1 | 38.05 | 134.63 | 205.0 |
| Windows x64 MinGW (`60cf9195`) | 2,321.8 | 36.24 | 127.93 | 205.6 |
| macOS x86-64 *(`0a7deeb4`, Intel i5-7360U)* | 2,104.0 | 44.48 | 145.77 | 184.0 |
| macOS ARM64 *(`b4f21ad4`, Apple M1)* | 3,537.5 | 21.40 | 77.98 | 163.5 |
| WebAssembly `wasm32` *(`60cf9195`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,295.0 | 8,461.4 *(total)* | 163.85 *(JS-11)* | 95.2 *(linear)* |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,433.0 | 35.54 | 124.08 | 172.1 |
| Node v24.13.0 --jitless | 2,307.4 | 38.58 | 118.13 | 463.1 |
| Bellard QuickJS 2026-06-04 | 1,430.1 | 55.74 | 191.16 | 146.0 |
| QuickJS-NG 0.18.0 | 1,164.5 | 61.56 | 222.86 | 154.6 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,431.5 | 35.46 | 124.46 | 172.2 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,433.1 | 35.40 | 124.82 | 172.1 |

On Linux x86-64 (`60cf9195`), `v0.18.0-turbo.3` scored **2,433.0** on V8-v7 (**105.4% of Node v24.13.0 --jitless**, **1.70× Bellard QuickJS 2026-06-04**, **2.09× Stock QuickJS-NG 0.18.0**), led Node `--jitless` on micro56 (**35.54** vs **38.58 ns/op**, **1.086×**), and measured **-0.60%** on JetStream-17 body time vs `v0.18.0-turbo.2` (**124.08** vs **124.82 ms**, **7/17** workloads faster than Node `--jitless`).

## Change since v0.18.0-turbo.2

Same-session comparisons against `v0.18.0-turbo.2` (`4581f664` / `04dc9686`). Positive V8-v7 changes and negative latency/time changes indicate improvements (`-0.95% to +0.98%` JetStream-17 across all 6 freshly measured desktop/server cohorts at `60cf9195` / `0a7deeb4` / `b4f21ad4`; Android JetStream-17 `-2.74%` and `WASM32_TURBO` V8-v7 `+1.57% / +1.63%`):

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream wins vs t.2 |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`60cf9195`) | -0.00% | +0.40% | -0.60% | 8/17 |
| Linux ARM64 (`60cf9195`) | -1.25% | -0.70% | -0.57% | 11/17 |
| Windows x64 MSVC `/MT` (`60cf9195`) | -0.90% | -0.19% | +0.98% | 3/17 |
| Windows x64 MinGW (`60cf9195`) | -0.31% | -0.13% | +0.33% | 8/17 |
| macOS x86-64 (`0a7deeb4`, Intel i5-7360U) | -0.24% | +0.25% | -0.05% | 7/17 |
| macOS ARM64 (`b4f21ad4`, Apple M1) | +2.08% | -0.67% | -0.95% | 12/17 |

## C→JS Root `JS_Call` Microbenchmark (`nsh_jscall`, All 8 Platforms)

Measures fine-grained reactive JSX / host-driven `JS_Call` hotspots (`leaf_floor`, `closure_leaf`, `js_loop_closure_leaf`, `reactive_thunk`, `prop_getter_thunk`, `mount_component`):

| Platform | `0.18.0-turbo.3` Geomean (ns/call ↓) | `0.18.0-turbo.2` Geomean | Stock NG 0.18.0 | vs `t.2` | vs Stock NG ↑ | Receipt |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| Linux x86-64 (`LINUX_X86_64`) | **73.29** | 70.93 | 104.24 | **+3.33%** | **1.42×** | [md](nsh-jscall-linux-x86_64.md) · [json](nsh-jscall-linux-x86_64.json) |
| Linux ARM64 (`LINUX_AARCH64`) | **134.24** | 134.51 | 173.71 | **-0.20%** | **1.29×** | [md](nsh-jscall-linux-aarch64.md) · [json](nsh-jscall-linux-aarch64.json) |
| Android `arm64-v8a` (`ANDROID_ARM64`) | **133.94** | — | 173.81 | — | **1.30×** | [md](nsh-jscall-android-arm64.md) · [json](nsh-jscall-android-arm64.json) |
| Windows x64 MSVC `/MT` (`WIN_X86_64`) | **118.87** | 118.25 | 155.76 | **+0.52%** | **1.31×** | [md](nsh-jscall-win64-msvc.md) · [json](nsh-jscall-win64-msvc.json) |
| Windows x64 MinGW (`WIN_X86_64`) | **87.99** | 88.46 | 125.14 | **-0.53%** | **1.42×** | [md](nsh-jscall-win64-mingw.md) · [json](nsh-jscall-win64-mingw.json) |
| WebAssembly WASI (Wasmtime 48, `WASM32_TURBO`) | **155.16** | — | 162.39 | — | **1.05×** | [md](nsh-jscall-wasm32-wasi.md) · [json](nsh-jscall-wasm32-wasi.json) |
| macOS x86-64 (`MACOS_X86_64`, Intel i5-7360U, `0a7deeb4`) | **98.01** | 98.87 | 135.33 | **-0.87%** | **1.38×** | [md](nsh-jscall-macos-x86_64.md) · [json](nsh-jscall-macos-x86_64.json) |
| macOS ARM64 (`MACOS_ARM64`, Apple M1, `b4f21ad4`) | **54.33** | 53.86 | 65.71 | **+0.87%** | **1.21×** | [md](nsh-jscall-macos-arm64.md) · [json](nsh-jscall-macos-arm64.json) |

Key drivers of the `v0.18.0-turbo.3` release:
- **Unified QBC v2 Lazy Bytecode & 8-Backend React/RN Fast Paths (#41, #45)**: Bidirectional `QBC\0` v2 container (`QJS_WriteLazyBytecode`, `QJS_WriteLazyBytecodeEntries`, `QJS_ReadLazyBytecode`, `QJS_RetainLazyImage`, `QJS_ReleaseLazyImage`, `QJS_NewLazyClosure`), 8,192-atom prealloc cap, 1,024-atom paged `atom_pages`, zero-copy `pc2line` + `col_num` stack parity (`0.57 ms` vs `2.88 ms` legacy `.qbc` [**5.03×**] & `-61.3%` boot heap on a 1,000-module / 33k-atom bundle), cold-start GC windows, and 8-backend alignment (`WASM32_TURBO` V8-v7 **+1.57% / +1.63%**, Android JetStream-17 **-2.74%**, Linux x86-64/ARM64 JetStream-17 **-0.60% / -0.57%**, Apple M1 V8-v7 **+2.08%** & JetStream-17 **-0.95%**).
- **Capsid `v0.6.1` Memory Density & Embedder Safety Absorption (#44)**: Multi-span immutable `.rodata`/`mmap` source retention (`QJS_SetImmutableSource`, `JS_WRITE_OBJ_SOURCE_OFFSETS`), 4B-aligned inline `pc2line_buf` (`JS_WRITE_OBJ_INLINE_PC2LINE`), zero-extra-malloc inline `JSArrayIteratorData`, dynamic code-generation lock (`QJS_SetAllowDynamicCode`), and tamper-proof `QJS_GetErrorSourceLocation`.
- **2026-12-16 Audit Closures (`QJT-1216-01..04`, #43) & PR #46 Deep-Audit Hardening (`5ea84067`, `0a7deeb4`, `d1e626fd`)**: Bounded wide fan-out deferred-free drain, strict `QJS_SetGCScheduler` gating, conditional ARMv8.5 BTI/PAC in `call-abi.S` & `callee-saved.S`, `-DQJS_DISABLE_PARSER=ON` native CLI verification, `WIN_X86_64` lazy `prototype.initialize` guard, `WASM32_TURBO` backedge interrupt `cur_pc` line attribution, and `QBC v2` fuzz/stability/C++11 consumer coverage.

## Real-world 100 npm Packages (Linux x86-64 Native + WASI)

See [Real-World 100 npm Packages report](realworld-npm100.md) for all 100 verified packages (100/100 exact SHA-256 digest match vs Node.js v24.13.0: Native Turbo **31.75 ms** [`1.40×` NG, `1.18×` Bellard], Wasmtime 48 **55.75 ms** [`1.28×` WASI NG], Node v24 WASI **89.85 ms** [`1.30×` WASI NG]).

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
- [Audit & verification summary](AUDIT-SUMMARY-turbo.3.md)

Each freshly measured configuration ran in a dedicated process on a pinned logical CPU (CPU 2 on local Ryzen 3 3300X, CPU 1 on AWS Graviton2) with zero concurrent builds or competing benchmarks. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs. JetStream-17 uses the same 103 pinned inputs on all platforms (17/17 pass for Turbo across all platforms; stock QuickJS-NG MSVC raises its known default 1 MiB stack limit error in `prettier-wtb`).
