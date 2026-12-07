# v0.17.0-turbo.9 release benchmarks

Refreshed December 6–7, 2026 on `80f3ca32` (pinned tag [`bench-src-80f3ca32`](https://github.com/rowanellis-113/quickjs-turbo/tree/bench-src-80f3ca32), full SHA `80f3ca3284ca5b9d684c04f51ea38d948d74c0de`, covering Linux x86-64, AWS Graviton2 Linux ARM64, Android `arm64-v8a` static Bionic with 16 KiB `PT_LOAD` & integrated Hybrid GC RSS fix, Windows x64 MinGW, and WebAssembly `wasm32-wasi`; Windows x64 MSVC `/MT` retains `ff322850`, Darwin affinity-pinned Intel macOS x86-64 uses `3081acec`, and Apple Silicon macOS ARM64 retains the P-core locked Apple M1 cohort `098a4183`). All eight cohorts ran on clean hosts with zero cross-platform CPU contention. The hashes in the receipts identify the measured executables. See [Audit & verification summary](AUDIT-SUMMARY-turbo.9.md) for the multi-round external audit closures and full 21/21 CI / Debugger / Test262 verification matrix.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`80f3ca32`) | 2,374.4 | 35.99 | 128.66 | 172.0 |
| Linux ARM64 (`80f3ca32`) | 1,352.2 | 57.52 | 205.29 | 173.0 |
| Android `arm64-v8a` *(post-`turbo.9` dev `80f3ca32`, Graviton2 static Bionic)* | 1,301.5 | 58.72 | 226.74 | 173.1 |
| Windows x64 MSVC (`ff322850`) | 2,208.7 | 38.72 | 137.31 | 204.5 |
| Windows x64 MinGW (`80f3ca32`) | 2,300.8 | 37.32 | 129.77 | 204.7 |
| macOS x86-64 (i5-7360U, `3081acec`) | 2,035.9 | 43.58 | 153.20 | 186.4 |
| macOS ARM64 (Apple M1) | 3,439.9 | 21.60 | 79.91 | 178.9 |
| WebAssembly `wasm32` *(post-`turbo.9` dev `80f3ca32`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,322.0 | 8,521.5 *(total)* | 160.70 *(JS-11)* | 94.2 *(linear)* |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.9) | 2,374.4 | 35.99 | 128.66 | 172.0 |
| Node v24.13.0 --jitless | 2,341.4 | 38.51 | 117.03 | 463.8 |
| Bellard QuickJS 2026-06-04 | 1,440.1 | 55.72 | 190.60 | 146.0 |
| QuickJS-NG 0.17.0 | 1,176.0 | 62.75 | 220.62 | 154.6 |
| QuickJS-Turbo (turbo.9 density) | 2,376.8 | 36.00 | 128.25 | 171.9 |
| QuickJS-Turbo (turbo.8) | 2,382.7 | 35.84 | 132.11 | 156.2 |

On Linux x86-64 (`80f3ca32`), turbo.9 scored **2,374.4** on V8-v7 (**+1.41% vs Node v24.13.0 --jitless**, **1.65× Bellard QuickJS 2026-06-04**), led Node `--jitless` on micro56 (**35.99** vs **38.51 ns/op**, **1.070×**), and cut JetStream-17 body time **2.61%** vs `turbo.8` (**128.66** vs **132.11 ms**, **7/17** workloads faster than Node `--jitless`).

## Change since v0.17.0-turbo.8

Same-session comparisons against `v0.17.0-turbo.8` (`16cf76ea+turbo.8`; macOS against `47c53749+macos-align`). Positive V8-v7 changes and negative latency/time changes indicate improvements. Every platform improved substantially on **JetStream-17** (`-2.44%` to `-4.83%`):

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream wins vs t.8 |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | -0.35% | +0.43% | -2.61% | 9/17 |
| Linux ARM64 | -1.13% | -0.14% | -2.50% | 11/17 |
| Windows x64 MSVC | +0.72% | -2.14% | -4.83% | 12/17 |
| Windows x64 MinGW | -1.09% | +0.18% | -2.44% | 10/17 |
| macOS x86-64 | -2.30% | +0.03% | -4.05% | 11/17 |

Key drivers of the `turbo.9` release:
- **Cross-platform Web Framework & Modern-JS Fast-Path Parity (Waves F1–F11 + Waves L1–L3)**:
  - **JSON Date & shape-cached serializer**: direct ISO-8601 `Date` serialization with per-object prototype & `toJSON` validation and single-attempt decline token (`10.75×–15.11×` faster on mixed-Date payloads vs `turbo.8`, `3.42×–4.32×` faster than `Node v24.13.0 --jitless`; JetStream `json-stringify-inspector` drops `-11.5%` on ARM64 and `-17.5%` on Win64 MinGW).
  - **Native `#private` / brand / `OP_define_field` / `OP_fclosure` & dynamic string-key ops**: O(1) `JS_IC_TRANSITION` field definition, 5-byte `u32` `OP_fclosure` & 2-byte `OP_fclosure8` fast leaves, `#private` field & brand fast-resume leaves, and dynamic string-key `get/put_array_el` across `WIN_X86_64`, `LINUX_X86_64`, `MACOS_X86_64`, `LINUX_AARCH64`, `MACOS_ARM64`, and `ANDROID_ARM64`.
  - **Host & constructor fast lanes**: pure-ASM zero-C-call `String.prototype.charCodeAt` & `Math.imul`, `new Array(n)` / `new Map()` / `new Set()` / `new Proxy()`, bytecode `for..of` next fusion, `Reflect.apply` (with observable `arguments.length` check & unconditional `JS_CALL_FLAG_COPY_ARGV`), `BoundFunction`, `String`/`Number`/`Boolean` calls, exact-int64 `Number.prototype.toString`, and `Object.create(null)` 4-slot inline allocation gated on `rt->fast_pool_ok && !rt->malloc_state.malloc_limit` (preserving strict embedder custom-allocator quotas).
  - **Template/rope pre-growth & primitive rope property access**: 128 B / 256 B pre-growth on owned string/rope appends (quota-gated) and `JS_TAG_STRING_ROPE` support in native prototype property fast paths; plus URI single-pass codecs, `parseInt`, `Array.indexOf`/`includes` (mixed-width safe), `String.slice`/`substring`/`split`/ASCII case, `Object.keys`/`assign`/spread shape-clone, pending-promise direct `await`, and Capsid Stage 1 embedder APIs (`JS_NewArrayBuffer` safety & runtime guards).

## Real-world Web Frameworks & JSON Date (6 balanced CPU-2 blocks)

Six-endpoint Web Framework Orders API bundle (`Direct`, `Hono 4.13.23`, `H3 2.0.8`, `itty-router AutoRouter`, `itty-router Router`, `Elysia 1.4.32 AOT`) and 8-order mixed-`Date` `JSON.stringify` measured on Ryzen 3 3300X CPU 2 in alternating forward/reverse order ([raw measurements](frameworks-orders.json)):

| Platform | Orders Geomean QPS vs t.8 ↑ | Orders vs Stock NG ↑ | Direct Orders µs ↓ | Hono µs ↓ | JSON `lastDate` µs ↓ (vs t.8 / Node) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | **+35.39%** | **1.73×** | 28.60 | 65.60 | **1.84** (10.75× t.8 / 3.42× Node) |
| Windows x64 MSVC `/MT` | **+61.33%** | **2.62×** | 23.70 | 57.70 | **1.62** (15.11× t.8 / 4.32× Node) |
| Windows x64 MinGW | **+52.48%** | **2.32×** | 22.30 | 54.30 | **1.76** (12.94× t.8 / 3.98× Node) |

## Whole-bundle compiler memory (Linux x86-64)

Four alternating blocks (`v0.17.0-turbo.9`, `Bellard QuickJS 2026-06-04`, stock `QuickJS-NG 0.17.0`) compiling real-world bundles via `new Function(src)` followed by `std.gc()` on Ryzen 3 3300X CPU 2. Post-compile heap drops **45.8%–54.0% vs QuickJS-NG 0.17.0** and **50.4%–56.4% vs Bellard QuickJS 2026-06-04** (`RssAnon` **−33.5% to −51.1% vs NG**, **−31.1% to −56.7% vs Bellard**), while compiling **8.0%–19.8% faster than Bellard**:

| Bundle | Source | `turbo.9` Heap ↓ | QuickJS-NG 0.17.0 Heap | Bellard 2026-06-04 Heap | RssAnon (t.9 / NG / Bellard) | Compile ms (t.9 / NG / Bellard) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 252.5 KiB | **766,840 B** (-45.8% NG / -50.4% Bellard) | 1,414,400 B | 1,545,920 B | 1,500 / 2,256 / 2,178 KiB | 18.82 / 19.76 / 22.22 |
| `prettier.bundle.js` | 597.3 KiB | **2,568,544 B** (-49.2% NG / -53.6% Bellard) | 5,052,696 B | 5,537,056 B | 4,220 / 7,768 / 8,280 KiB | 77.99 / 76.46 / 84.78 |
| `typescript-compiler.js` | 1,228.6 KiB | **2,726,872 B** (-54.0% NG / -56.4% Bellard) | 5,932,392 B | 6,259,424 B | 3,992 / 8,160 / 9,228 KiB | 54.17 / 59.32 / 67.53 |

[Raw compiler-memory measurements](compiler-memory-bundles.json)

## Workloads, configurations and hashes

- [Linux x86-64](linux-x86_64.md) · [raw measurements](linux-x86_64.json)
- [Linux ARM64](linux-aarch64.md) · [raw measurements](linux-aarch64.json)
- [Android arm64-v8a](android-arm64.md) · [raw measurements](android-arm64.json)
- [Windows x64 MSVC](win64-msvc.md) · [raw measurements](win64-msvc.json) · [2 MiB matched-stack supplement](win64-msvc-stack2m.json)
- [Windows x64 MinGW](win64-mingw.md) · [raw measurements](win64-mingw.json)
- [macOS x86-64](macos-x86_64.md) · [raw measurements](macos-x86_64.json)
- [macOS ARM64](macos-arm64.md) · [raw measurements](macos-arm64.json)
- [WebAssembly wasm32 (WASI)](wasm32-wasi.md) · [raw measurements](wasm32-wasi.json)
- [Whole-bundle compiler memory raw measurements](compiler-memory-bundles.json)
- [Web Frameworks & JSON Date raw measurements](frameworks-orders.json)
- [Audit & verification summary](AUDIT-SUMMARY-turbo.9.md)

Each configuration ran in a fresh process on the indicated logical CPU with normal ASLR. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs; sorting uses a separate `sum_us` unit. JetStream-17 uses the same 103 pinned inputs on all platforms. Each of two measured blocks ran one cold iteration, one warmup and two timed body iterations per case. The suite is the geometric mean of the 17 per-case medians of block means. Memory is the median peak resident set (`VmHWM`) on Linux or peak working set on Windows, read at the measurement barrier. All timings exclude result validation.

Turbo ran in native Release mode with the inspector off. Density reuses the default executable with `QJS_DISABLE_OWN_BYTECODE_TAIL=1` and `QJS_PROPERTY_IC_WARMUP=16`. Windows MSVC and MinGW each used a matching stock NG build. Linux and Windows Node launches used the official v24.13.0 binary with `--jitless`; Intel macOS (`MacBookPro14,1`, Core i5-7360U, Apple Clang 15.0, `main` `3081acec`) ran on bare metal under `caffeinate -ims` with Darwin `THREAD_AFFINITY_POLICY` core pinning (tag 1) against Node `v26.4.0 --jitless`, Bellard QuickJS `2026-06-04` (`-O3 -DNDEBUG`), stock QuickJS-NG `0.17.0`, and `v0.17.0-turbo.8`, cutting JetStream-17 body time `-4.05%` (`153.20` vs `159.66 ms`, `11/17` wins vs `turbo.8`, `4/17` faster than Node `--jitless`, `17/17` sweep vs stock NG at `1.72×`, `5.61×` lower median peak RSS than Node, and `typescript-octane` peak RSS down `-29.6%` from `230.6` to `162.2 MiB`). Apple Silicon macOS (`iMac21,2`, Apple M1, Apple Clang 14.0.3, `main` `098a4183`) ran five roles under `caffeinate -ims` locked to Performance cores (`taskpolicy -a -t 0 -l 0`) against Node `v20.10.0 --jitless`, Bellard QuickJS `2026-06-04` (`-O3 -DNDEBUG`), and stock QuickJS-NG `0.17.0` (`+8.2%` V8-v7, `1.40×` micro56, `8/17` JetStream-17 wins, `7.4×` lower median peak RSS vs Node, and `9.96 MiB` median JetStream peak RSS below stock NG's `10.20 MiB`). Android `arm64-v8a` ran static Bionic NDK r27c (API 29, 16 KiB `PT_LOAD`) executables directly on AWS Graviton2 CPU 1 (4 roles, no Node). WebAssembly `wasm32` ran `wasi-sdk-34` (`Clang 23.1.0 -O3 -DNDEBUG`, 1 MiB WASI stack) across Node.js `v24.13.0` (`node:wasi`, zero CLI flags) and Wasmtime 48 Cranelift on `micro56` (total sum), `V8-v7`, and `JetStream-11`.

MSVC stock QuickJS-NG raised a stack-limit error in `prettier-wtb` on its default-stack compatibility run. Its other 16 workloads passed. With the same 2 MiB stack limit (`--stack-size 2048`) on both engines, all 17 passed at **137.49 ms** for Turbo and **286.50 ms** for stock NG. [Matched-stack measurements](win64-msvc-stack2m.json)
