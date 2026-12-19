---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.18.0-turbo.3

Native assembly register VMs (no JIT required, `0 RWX` by default) for Linux (`x86-64`, `ARM64`), Android (`arm64-v8a`), Windows (`x64`), macOS (`x86-64`, `ARM64`), and WebAssembly (`WASM32_TURBO`), with automatic `PORTABLE` C fallback. Built on unmodified QuickJS-NG `0.18.0` (`d7215b0ad3`).

[Release SDKs (`v0.18.0-turbo.3`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3) · [Release Notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.18.0-turbo.3.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/)

## Quick Start

```sh
# Multi-arch Docker image (linux/amd64 & linux/arm64, built-in Chrome DevTools)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js

# Build from source (CMake 3.20+, Ninja; exports quickjs-turbo::qjs)
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo --parallel
```

[Building](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/BUILDING.md) · [Apple CMake](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [CDP Inspector](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md) · [Docs Index](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/README.md)

## What's New in `v0.18.0-turbo.3`

- **Unified QBC v2 Lazy Bytecode & 8-Backend React/RN Fast Paths (#41, #45)**: Introduces bidirectional `QBC\0` v2 lazy `mmap`-friendly containers (`QJS_WRITE_OBJ_LAZY`, `QJS_WriteLazyBytecode`, `QJS_WriteLazyBytecodeEntries`, `QJS_ReadLazyBytecode`, `QJS_RetainLazyImage`, `QJS_ReleaseLazyImage`, `QJS_NewLazyClosure`, `QJS_GetLazyBytecodeStats`) with 8,192-atom cold-start prealloc caps, on-demand 1,024-atom pages, zero-copy `pc2line` + `col_num` stack parity, cold-start GC windows (`QJS_BeginStartupGCWindow` / `QJS_EndStartupGCWindow`), and 8-backend alignment of React/RN hot paths (`OP_in`, array iteration/spread/`Array.from`, `Array.prototype.find`, `dtoa-fast`, Apple Clang `always_inline` teardown helpers). On a 1,000-module / 33k-atom bundle (5% boot working set, Linux x86-64 CPU 2), QBC v2 cuts cold start to **0.57 ms** (**5.0×** faster than legacy `.qbc`, **41.3×** vs `JS_Eval`) and boot heap by **-61.3%** (`1.45` vs `3.76 MiB`).
- **Capsid `v0.6.1` Memory Density & Embedder Safety Absorption (#44)**: Adds multi-span immutable `.rodata`/`mmap` source retention (`QJS_SetImmutableSource`, `JS_WRITE_OBJ_SOURCE_OFFSETS`), 4-byte-aligned inline `pc2line_buf` (`JS_WRITE_OBJ_INLINE_PC2LINE`), inline `JSArrayIteratorData`, dynamic code-generation locks (`QJS_SetAllowDynamicCode` / `QJS_GetAllowDynamicCode`), and tamper-proof `QJS_GetErrorSourceLocation`.
- **2026-12-16 Audit Closures (`QJT-1216-01..04`, #43)**: Enforces `hybrid_max_deferred_objs` under wide fan-out drains, rejects `QJS_SetGCScheduler(sync_free_budget > 0)` when Hybrid GC or Fast RC is inactive, adds conditional ARMv8.5 BTI/PAC support to ARM64 ABI verification assembly, and fixes Docker `qjsc` / `HYBRID-GC.md` documentation.

### Previous Milestone (`v0.18.0-turbo.2`)

- **Hybrid GC Wave G1 (#37)**: 512 KiB / 256 KiB Zeno-safe threshold floors with `JS_SetMemoryLimit` clamping, Property IC prune epoch gating, inline closure/`VAR_REF` walking, and batched cycle teardown (`EarleyBoyer` **+3.83%**, `closure_varref_cycles` **-11.36%**, `small_heap_cyclic_churn` **-14.58%** on Linux x86-64).
- **Opt-in GUI Frame-Budget GC Scheduler · Wave G1.5 (#38)**: Four additive C APIs (`QJS_GCSchedulerConfigInit`, `QJS_SetGCScheduler`, `QJS_SetGCFrameMode`, `QJS_RunGCIdle`) with zero default-OFF overhead; cuts 54k-node UI subtree unmount P50 **377×** (`7,161 → 19 µs`) and 150k-node resident frame P99 **28.2×** (`15,424 → 547 µs`).
- **2026-12-15 Audit Closures & CMake Export Parity (`QJT-1215-01..04`, #39)**: Fixed `QJS_DebugRegexMatch` `lre_get_alloc_count` buffer sizing, added `*ConfigVersion.cmake` and transitive `Threads::Threads` to CMake exports (`quickjs-turbo` & `qjs`), tightened Hybrid GC `(after + 32 KiB, 1.5 * after]` limit clamping and Arena debug-hook deduplication, synced `0.18.0` doc pins, and wired Wave G1/G1.5 into all 6 multi-platform sanitizer CI suites.

### Previous Milestone (`v0.18.0-turbo.1`)

- **Official QuickJS-NG `v0.18.0` Base Alignment (`d7215b0ad3`)**: Aligns pinned upstream headers, `JS_GetVersion()` (`"0.18.0"`), CDP `/json/version` (`quickjs-turbo/0.18.0`), and all 515 source/ABI SHA-256 receipts onto the official QuickJS-NG `v0.18.0` tag with zero VM/opcode/ASM delta.
- **Post-`turbo.13` Audit & CDP Hardening (#32, #33, #34, #35)**: Reclaims lazy `fast_cache_slots` in `JS_PurgePropertyIC`, fixes `QJS_PROPERTY_IC_WARMUP` negative wrap and `property_ic_warmup < -1` validation, adds real-world embedder benchmark documentation, and closes all 2026-12-14 CDP audit findings (side-effect-free `Console.messageAdded` / `Symbol` formatting without phantom `Debugger.paused`, `uint64_t` handle/callFrameId overflow guards, idempotent `Runtime.enable`/`Console.enable` replay isolation, unified `CdpStrBuf` OOM guards, and fail-closed interrupt method parsing).

### Previous Milestone (`v0.17.0-turbo.13`)

- **Dual-Delimiter Greedy RegExp & Borrowed Property Null/Branch Fusion (#25)**: Contributed by **@wangcch** and aligned across all 8 targets (`ARM64`, `x86-64`, `WASM32_TURBO`) to speed up narrow RegExp two-delimiter greedy scans and eliminate redundant null checks on borrowed property reads.
- **O(1) IC Invalidation/Eviction, Cold Slab Gating & Compiler/GC Scaling (#26)**: Eliminated quadratic global binding-cell invalidation and prototype-free IC eviction scans, gated cold binding/eval slabs, added minor-GC escalation backoff, and switched TDZ leader planning to binary search.
- **Cold-Root Straightline Bypass, Small-Heap GC Skip & `js_array_find` Fix (#27, #29)**: Fixed `js_array_find` mid-loop interrupt double-free, added `FRAME_ROOT_SL_BIT` direct tail-call bypass across all 6 native backends for zero-loop C→JS reactive closures/getters/helpers, skipped wasted minor-GC probes below 1 MiB old-gen, guarded debugger interrupts in borrowed leaves, and integrated the `nsh_jscall` microbenchmark.
- **2026-12-12 Audit Closures & `QJS_DEBUGGER=OFF` CLI Guidance (#28)**: Hardened `QJS_DebugSetFrameVar` global-scope exception/re-entry isolation, eliminated `cdp_json_get_i64` float-cast UB, guarded heap-snapshot table growth overflows, preserved JSON `-0`, added friendly `-DQJS_DEBUGGER=ON` CLI hints on `QJS_DEBUGGER=OFF` builds, and synced `BUILDING.md` audit checks.
- **Linux `manylinux_2_28`, `-fPIC` (+ ARM64 PIC TLS) & Standalone `musl` SDKs (#31)**: Upgraded Linux glibc SDKs to `manylinux_2_28` (`GLIBC <= 2.28`), enabled `-fPIC` by default (including PIC/TLSDESC-safe `LINUX_AARCH64` fast-VM TLS storage verified via `.so` `dlopen()` + host TLS canary), and added standalone Alpine `musl` SDK archives for `x86_64` and `aarch64`.

## Performance of the turbo.4 candidate

We measured the **turbo.4 candidate** on December 19, 2026. The two Macs ran [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c). The other six targets ran [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4). The [published turbo.3 SDKs](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3) remain the current downloads.

JetStream-17 body time fell by 0.23% to 1.07% across the seven native and Android targets. On Linux x86-64, latency across five C→JS cases rose 3.54% in 32 paired runs. On Linux ARM64 and Android, the initial Micro 56 slowdowns did not recur in 12-block repeats.

| Target | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream ms ↓ | JetStream vs turbo.3 | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/linux-x86_64.md) | 2,397.2 | 35.15 | 126.13 | -0.23% | 172.1 |
| [Linux ARM64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/linux-aarch64.md) | 1,359.8 | 56.50 | 202.77 | -0.92% | 171.9 |
| [Android ARM64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/android-arm64.md) | 1,286.2 | 51.19 | 219.26 | -1.07% | 173.1 |
| [Windows x64 MSVC](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/win64-msvc.md) | 2,173.0 | 38.73 | 138.16 | -0.44% | 205.0 |
| [Windows x64 MinGW](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/win64-mingw.md) | 2,328.1 | 36.27 | 125.75 | -0.93% | 205.1 |
| [macOS x86-64 (Intel)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/macos-x86_64-pr56.md) | 2,087.1 | 44.43 | 143.27 | -0.90% | 184.5 |
| [macOS ARM64 (M1)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/macos-arm64-pr56.md) | 3,496.8 | 21.48 | 77.91 | -0.28% | 163.3 |
| [WASI (Node.js)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/wasm32-wasi.md) | 1,292.0 | 63.00 | 161.57 | -2.72% | — |
| [WASI (Wasmtime)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/wasm32-wasi.md) | 1,021.0 | 72.07 | 181.05 | -1.74% | — |

JetStream uses 17 workloads on native targets and Android, and 11 on WASI. The percentage compares body time with turbo.3 on the same host. Micro 56 excludes `sort_bench`. Android ran static Bionic executables on Graviton2 under Linux. The two WASI rows use one module. Its linear memory and host RSS are reported separately.

[Eight-platform turbo.4 report](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [Measurement checks](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## Calls from C into JavaScript

Each block contributes the geometric mean of five C→JS cases. The table shows the median in ns/call across the main blocks. It excludes `js_loop_closure_leaf`, which measures a loop inside JavaScript. The linked reports also show other aggregates. The three reactive cases in the Mac reports are a subset of those five cases.

| Target | Blocks | Turbo.3 | Candidate | Time change | NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-linux-x86_64.md) | 5 | 94.29 | 99.11 | +5.11% | 125.56 |
| [Linux ARM64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-linux-aarch64.md) | 5 | 168.33 | 167.98 | -0.21% | 205.63 |
| [Android ARM64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-android-arm64.md) | 5 | 166.41 | 165.03 | -0.83% | 205.76 |
| [Windows x64 MSVC](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-win64-msvc.md) | 5 | 165.84 | 167.36 | +0.91% | 184.54 |
| [Windows x64 MinGW](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-win64-mingw.md) | 5 | 115.77 | 115.97 | +0.18% | 153.34 |
| [macOS x86-64 (Intel)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-macos-x86_64-pr56.md) | 6 | 126.04 | 123.80 | -1.78% | 160.58 |
| [macOS ARM64 (M1)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-macos-arm64-pr56.md) | 30 | 95.41 | 94.92 | -0.51% | 110.34 |
| [WASI (Wasmtime)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-wasm32-wasi.md) | 5 | 189.87 | 187.94 | -1.02% | 194.99 |

## WebAssembly (`WASM32_TURBO`)

Each pair lists Node.js 24 WASI first and Wasmtime 48 second. The candidate module is 533.9 KiB after `wasm-opt -Oz` and gzip, 15.2 KiB (2.9%) larger than Portable. The timings use the original modules.

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-11 ms ↓ | -Oz + gzip KiB ↓ | V8 linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Turbo.4 candidate | 1,292.0 / 1,021.0 | 63.00 / 72.07 | 161.57 / 181.05 | 533.9 | 95.25 |
| Portable | 1,188.0 / 923.0 | 73.50 / 89.01 | 170.33 / 196.47 | 518.7 | 95.00 |
| QuickJS-NG 0.18.0 | 924.0 / 743.0 | 84.44 / 104.81 | 232.22 / 260.36 | 381.8 | 94.81 |
| Bellard 2026-06-04 | 923.0 / 795.0 | 91.40 / 109.28 | 215.22 / 245.74 | 316.9 | 127.81 |

- **Downgrade**: `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DQJS_WASM_TAILCALL=0` (C macro) → `PORTABLE` (`*` minimal runner)

[Architecture Guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/wasm32-wasi.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

## npm100

All 100 package digests matched the Node.js reference on Linux x86-64, Wasmtime and Node WASI. The table shows geometric mean body times across two blocks in opposite order. Stock NG is QuickJS-NG 0.18.0. This run did not include turbo.3.

| Host | Turbo ms ↓ | Portable ms ↓ | NG ms ↓ | vs NG ↑ | Faster than NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 32.345 | 33.269 | 45.581 | 1.41× | 97/100 |
| Wasmtime 48 | 57.450 | 62.117 | 73.433 | 1.28× | 93/100 |
| Node.js 24 WASI | 92.932 | 115.914 | 122.286 | 1.32× | 85/100 |

[Package results](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/realworld-npm100.md)
