---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.18.0-turbo.4

Native assembly register VMs (no JIT required, `0 RWX` by default) for Linux (`x86-64`, `ARM64`), Android (`arm64-v8a`), Windows (`x64`), macOS (`x86-64`, `ARM64`), and WebAssembly (`WASM32_TURBO`), with automatic `PORTABLE` C fallback. Built on unmodified QuickJS-NG `0.18.0` (`d7215b0ad3`).

[Release SDKs (`v0.18.0-turbo.4`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.4) · [Release Notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.18.0-turbo.4.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/)

## Quick Start

```sh
# Multi-arch Docker image (linux/amd64 & linux/arm64, built-in Chrome DevTools)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js

# Build from source (CMake 3.20+, Ninja; exports quickjs-turbo::qjs)
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo --parallel
```

[Building](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/BUILDING.md) · [Apple CMake](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [CDP Inspector](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md) · [Docs Index](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/README.md)

## What's new in `v0.18.0-turbo.4`

If your host uses `JS_NewRuntime2()`, you can now opt in to fast value pools with `QJS_TURBO_OPT_FAST_POOLS_ON`. They stay off by default for custom allocators. A nonzero memory limit suspends new cache entries. On an idle worker, `JS_PurgePropertyIC(rt)` releases cached values while preserving the configured policy.

This release also fixes `super` in WASM32 generator and async methods, preserves source locations for lazy functions, and rejects malformed bytecode records. Hosts that disable dynamic code should check `QJS_GetAllowDynamicCode(ctx)` before running scripts. See the [upgrade notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.18.0-turbo.4.md) for details.

### Previous Milestone (`v0.18.0-turbo.3`)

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

## Performance (`v0.18.0-turbo.3` · All 8 Platforms)

| Platform | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 Peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`60cf9195`) | 2,433.0 | 35.54 | 124.08 | 172.1 |
| Linux ARM64 (`60cf9195`) | 1,368.3 | 55.65 | 203.86 | 171.8 |
| Android `arm64-v8a` *(`60cf9195`, NDK r27c, no Node)* | 1,317.5 | 51.27 | 219.82 | 173.2 |
| Windows x64 MSVC `/MT` (`60cf9195`) | 2,244.1 | 38.05 | 134.63 | 205.0 |
| Windows x64 MinGW (`60cf9195`) | 2,321.8 | 36.24 | 127.93 | 205.6 |
| macOS x86-64 *(`0a7deeb4`, Intel i5-7360U)* | 2,104.0 | 44.48 | 145.77 | 184.0 |
| macOS ARM64 *(`b4f21ad4`, Apple M1)* | 3,537.5 | 21.40 | 77.98 | 163.5 |
| WebAssembly `wasm32` *(`60cf9195`, Node v24 WASI)* | 1,295.0 | 8,461.4 *(total)* | 163.85 *(JS-11)* | 95.2 *(linear)* |

Measured Dec 16–17, 2026 on pinned CPUs across all 8 platforms (`60cf9195` / `0a7deeb4` / `b4f21ad4`): Apple M1 macOS ARM64 V8-v7 hits **3,537.5** (**111.5%** of Node `--jitless`, **1.91×** NG `0.18.0`, JetStream-17 **77.98 ms** vs Node `79.45 ms`); Linux x86-64 reaches **2,433.0** (**105.4%** of Node, **2.09×** NG) and JetStream-17 **124.08 ms**; Linux ARM64 hits **1,368.3** (**99.6%** of Node); Windows x64 MinGW reaches **2,321.8** (**97.4%** of Node); `WASM32_TURBO` hits **1,295.0 / 1,059.0** (Node v24 / Wasmtime 48, `1.41×` NG); and Real-World 100 npm hits **31.75 ms** native (**1.40×** NG, 100/100 verified).

## WebAssembly (`WASM32_TURBO`)

Dedicated Hot-Core Split-Loop Wasm interpreter (`0 $__stack_pointer`, 256 KiB arena, `wasi-sdk-34`, `60cf9195`):

| Engine | V8-v7 (Node/WT) ↑ | JS-11 ms (Node/WT) ↓ | `-Oz`+gz ↓ | Linear Peak (V8/JSON) ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,295.0 / 1,059.0** | **163.85 / 181.97** | **535.6 KiB** | **95.25 / 70.88 MiB** |
| PORTABLE | 1,187.0 / 929.0 | 169.10 / 194.31 | 520.1 KiB | 95.00 / 70.62 MiB |
| Bellard 260604 | 922.0 / 804.0 | 215.76 / 244.59 | 316.9 KiB\* | 127.81 / 67.88 MiB |
| QuickJS-NG 0.18 | 920.0 / 756.0 | 230.69 / 260.14 | 381.8 KiB | 94.81 / 80.00 MiB |

- **Speed**: **1.40×–1.43×** vs NG · **1.32×–1.40×** vs Bellard · **1.03×–1.14×** vs `PORTABLE`
- **Footprint**: **`+15.6 KiB` (`+3.0%`)** `-Oz`+gz · **`+4` pages (`+0.25 MiB`)** linear peak vs `PORTABLE`
- **Downgrade**: `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DQJS_WASM_TAILCALL=0` (C macro) → `PORTABLE` (`*` minimal runner)

[Architecture Guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.3/wasm32-wasi.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#wasm)
