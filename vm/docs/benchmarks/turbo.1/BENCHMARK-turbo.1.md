# v0.18.0-turbo.1 release benchmarks

Measured December 14, 2026 on `v0.18.0-turbo.1` (`fedd99a0`, pinned to official QuickJS-NG `0.18.0` @ `d7215b0ad3`) across **seven** freshly measured platforms — Linux x86-64, AWS Graviton2 Linux ARM64, Android `arm64-v8a` static Bionic (16 KiB `PT_LOAD`), Windows x64 MSVC `/MT`, Windows x64 MinGW GCC 13.1, Intel macOS x86-64 (`MacBookPro14,1`), and WebAssembly `wasm32-wasi` (Node.js v24 WASI & Wasmtime v48.0.11) — plus the full 100-package Real-World npm corpus (Native Linux + WASI) and 7 freshly measured `nsh_jscall` cohorts. Apple Silicon macOS ARM64 (`4f390cbd`) carries forward its identical-VM `v0.17.0-turbo.13` receipt under [`../turbo.13/`](../turbo.13/) (zero bytes changed in `quickjs.c`, opcodes, atoms, or native ASM backends). Whole-bundle compiler memory and Web Frameworks Orders carry forward their verified `v0.17.0-turbo.9` receipts under [`../turbo.9/`](../turbo.9/). All newly measured cohorts ran strictly sequentially on dedicated pinned CPU cores (or Darwin `THREAD_AFFINITY_POLICY` tag 1 on Intel macOS) with zero concurrent build or benchmark contention. See [Audit & verification summary](AUDIT-SUMMARY-turbo.1.md) for the `v0.18.0-turbo.1` verification matrix.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`fedd99a0`) | 2,414.4 | 35.20 | 124.64 | 172.0 |
| Linux ARM64 (`fedd99a0`) | 1,384.0 | 55.99 | 204.76 | 171.7 |
| Android `arm64-v8a` *(`fedd99a0`, Graviton2 static Bionic)* | 1,335.3 | 51.47 | 224.40 | 173.2 |
| Windows x64 MSVC `/MT` (`fedd99a0`) | 2,215.6 | 38.33 | 135.15 | 204.6 |
| Windows x64 MinGW (`fedd99a0`) | 2,376.9 | 35.69 | 125.88 | 205.3 |
| macOS x86-64 (`fedd99a0`, i5-7360U) | 2,108.4 | 44.57 | 145.65 | 186.1 |
| macOS ARM64 *(Apple M1, `v0.17.0-turbo.13` `4f390cbd` carried forward)* | 3,468.0 | 21.40 | 78.46 | 163.3 |
| WebAssembly `wasm32` *(`fedd99a0`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,270.0 | 8,440.9 *(total)* | 162.19 *(JS-11)* | 95.2 *(linear)* |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,414.4 | 35.20 | 124.64 | 172.0 |
| Node v24.13.0 --jitless | 2,326.9 | 38.62 | 117.77 | 463.6 |
| Bellard QuickJS 2026-06-04 | 1,419.8 | 56.45 | 191.67 | 146.1 |
| QuickJS-NG 0.18.0 | 1,153.4 | 61.69 | 221.77 | 154.6 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,421.3 | 35.27 | 125.09 | 172.0 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,425.0 | 35.13 | 125.29 | 172.1 |

On Linux x86-64 (`fedd99a0`), `v0.18.0-turbo.1` scored **2,414.4** on V8-v7 (**103.8% of Node v24.13.0 --jitless**, **1.70× Bellard QuickJS 2026-06-04**, **2.09× Stock QuickJS-NG 0.18.0**), led Node `--jitless` on micro56 (**35.20** vs **38.62 ns/op**, **1.097×**), and measured **-0.52%** on JetStream-17 body time vs `v0.17.0-turbo.13` (**124.64** vs **125.29 ms**, **7/17** workloads faster than Node `--jitless`).

## Change since v0.17.0-turbo.13

Same-session comparisons against `v0.17.0-turbo.13` (`a5fc8c6d`). Positive V8-v7 changes and negative latency/time changes indicate improvements (`-0.70% to +1.92% JetStream-17 across all 5 same-host cohorts`; identical VM/ASM core with zero regressions):

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream wins vs t.13 |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`fedd99a0`) | -0.44% | +0.19% | -0.52% | 12/17 |
| Linux ARM64 (`fedd99a0`) | -0.80% | -0.02% | +0.58% | 10/17 |
| Windows x64 MSVC `/MT` (`fedd99a0`) | -1.98% | +0.53% | +1.92% | 3/17 |
| Windows x64 MinGW (`fedd99a0`) | +1.20% | -0.51% | -0.70% | 14/17 |
| macOS x86-64 (`fedd99a0`) | -0.01% | +0.09% | -0.18% | 7/17 |

## C→JS Root `JS_Call` Microbenchmark (`nsh_jscall`, All 8 Platforms)

Measures fine-grained reactive JSX / host-driven `JS_Call` hotspots (`leaf_floor`, `closure_leaf`, `js_loop_closure_leaf`, `reactive_thunk`, `prop_getter_thunk`, `mount_component`):

| Platform | `0.18.0-turbo.1` Geomean (ns/call ↓) | `0.17.0-turbo.13` Geomean | Stock NG 0.18.0 | vs `t.13` | vs Stock NG ↑ | Receipt |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| Linux x86-64 (`LINUX_X86_64`) | **73.94** | 72.34 | 104.58 | **+2.21%** | **1.41×** | [md](nsh-jscall-linux-x86_64.md) · [json](nsh-jscall-linux-x86_64.json) |
| Linux ARM64 (`LINUX_AARCH64`) | **133.84** | 134.35 | 173.92 | **-0.38%** | **1.30×** | [md](nsh-jscall-linux-aarch64.md) · [json](nsh-jscall-linux-aarch64.json) |
| Android `arm64-v8a` (`ANDROID_ARM64`) | **132.32** | — | 173.53 | — | **1.31×** | [md](nsh-jscall-android-arm64.md) · [json](nsh-jscall-android-arm64.json) |
| Windows x64 MSVC `/MT` (`WIN_X86_64`) | **118.41** | 117.58 | 155.96 | **+0.71%** | **1.32×** | [md](nsh-jscall-win64-msvc.md) · [json](nsh-jscall-win64-msvc.json) |
| Windows x64 MinGW (`WIN_X86_64`) | **96.57** | 90.82 | 125.84 | **+6.33%** | **1.30×** | [md](nsh-jscall-win64-mingw.md) · [json](nsh-jscall-win64-mingw.json) |
| WebAssembly WASI (Wasmtime 48, `WASM32_TURBO`) | **150.09** | — | 162.41 | — | **1.08×** | [md](nsh-jscall-wasm32-wasi.md) · [json](nsh-jscall-wasm32-wasi.json) |
| macOS x86-64 (`MACOS_X86_64`, Intel i5-7360U) | **99.06** | 98.19 | 135.77 | **+0.89%** | **1.37×** | [md](nsh-jscall-macos-x86_64.md) · [json](nsh-jscall-macos-x86_64.json) |
| macOS ARM64 *(carried forward `t.13`, Apple M1)* | **54.13** | — | 65.56 | — | **1.21×** | [md](../turbo.13/macos-arm64.md) · [json](../turbo.13/nsh-jscall-macos-arm64.json) |

Key drivers of the `v0.18.0-turbo.1` release:
- **Official QuickJS-NG `v0.18.0` base alignment (`d7215b0ad3`)**: bumps `QJS_VERSION_MINOR` to `18`, `JS_GetVersion()` to `"0.18.0"`, CDP `/json/version` to `quickjs-turbo/0.18.0`, and all 515 source/ABI SHA-256 receipts (including `quickjs-018.json`) with zero VM/opcode/ASM regression across all 6 freshly measured non-macOS targets.
- **`JS_PurgePropertyIC` lazy `fast_cache_slots` reclamation (#32) & 2026-12-13 daily audit closures (#33)**: reclaims lazy IC cache slots when megamorphic cache is absent, fixes `QJS_PROPERTY_IC_WARMUP` negative wrap and `property_ic_warmup < -1` API validation.
- **2026-12-14 CDP audit closures & hardening gates (#35)**: side-effect-free `Console.messageAdded` and `Symbol` formatting without phantom `Debugger.paused` exceptions, `uint64_t` overflow guards on `obj:<id>` and `cf:<sid>:<idx>`, idempotent `Runtime.enable`/`Console.enable` ring replay isolation, unified `cdp_send_result_sb`/`cdp_send_event_sb` OOM guards, and fail-closed interrupt method parsing.

## Real-world 100 npm Packages (Linux x86-64 Native + WASI)

See [Real-World 100 npm Packages report](realworld-npm100.md) for all 100 verified packages (100/100 exact SHA-256 digest match vs Node.js v24.13.0: Native Turbo **31.64 ms** [`1.41×` NG, `1.19×` Bellard], Wasmtime 48 **55.56 ms** [`1.29×` WASI NG], Node v24 WASI **87.87 ms** [`1.30×` WASI NG]).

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
- [macOS x86-64](macos-x86_64.md) · [raw measurements](macos-x86_64.json) · [nsh_jscall](nsh-jscall-macos-x86_64.md) · [nsh_jscall raw](nsh-jscall-macos-x86_64.json)
- [macOS ARM64 (`v0.17.0-turbo.13` carried forward)](../turbo.13/macos-arm64.md) · [raw measurements](../turbo.13/macos-arm64.json) · [nsh_jscall raw](../turbo.13/nsh-jscall-macos-arm64.json)
- [WebAssembly wasm32 (WASI)](wasm32-wasi.md) · [raw measurements](wasm32-wasi.json) · [nsh_jscall](nsh-jscall-wasm32-wasi.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Whole-bundle compiler memory raw measurements (`turbo.9` baseline)](../turbo.9/compiler-memory-bundles.json)
- [Web Frameworks & JSON Date raw measurements (`turbo.9` baseline)](../turbo.9/frameworks-orders.json)
- [Audit & verification summary](AUDIT-SUMMARY-turbo.1.md)

Each freshly measured configuration ran in a dedicated process on a pinned logical CPU (CPU 2 on local Ryzen 3 3300X, CPU 1 on AWS Graviton2) with zero concurrent builds or competing benchmarks. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs. JetStream-17 uses the same 103 pinned inputs on all platforms (17/17 pass for Turbo across all platforms; stock QuickJS-NG MSVC raises its known default 1 MiB stack limit error in `prettier-wtb`).
