---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo (`v0.18.0-turbo.6`)

QuickJS-Turbo keeps the public C ABI of QuickJS-NG `0.18.0`. Supported builds compile hot code by default, `qjsc` writes QBC v2 for both scripts and ES modules, and `v0.18.0-turbo.6` adds explicit runtime JIT opt-out via `qjs --no-jit` and `QJS_TURBO_OPT_JIT_OFF` / `QJS_TURBO_OPT_JIT_ON`.

[Release SDKs (`v0.18.0-turbo.6`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6) · [Release Notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.18.0-turbo.6.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/)

## Quick Start

```sh
# Multi-arch Docker image (linux/amd64 & linux/arm64, built-in Chrome DevTools)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js

# Build from source (CMake 3.20+, Ninja; exports quickjs-turbo::qjs)
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo --parallel
```

Check `interpreter-backend.json` after configuration or call `QJS_GetTurboInfo(rt, &info)` at runtime. Shared builds select `PORTABLE`.

[Building](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/BUILDING.md) · [Apple CMake](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [CDP Inspector](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md) · [Docs Index](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/README.md)

## Embedding `v0.18.0-turbo.6`

The SDK keeps the upstream `quickjs.h` interface. Include `quickjs-turbo.h` for the extensions below.

### Upgrading from `turbo.4` / `turbo.5`

Choose an execution mode before creating the runtime. The SDK can run scripts with the interpreter alone via C API, CLI flag, environment variable, or build flag.

| Target | Default | Interpreter only |
| --- | --- | --- |
| Native 64-bit Linux, Windows, macOS and Android TVM | `QJS_BASELINE_JIT=AUTO` enables TJIT and RJIT | Pass `QJS_TURBO_OPT_JIT_OFF` (`QJS_SetTurboDefaults` / `JS_SetRuntimeTurboOptions`), run `qjs --no-jit`, build with `-DQJS_BASELINE_JIT=OFF`, or set `QJS_BASELINE_JIT=0` |
| Wasm32, including `PORTABLE` | `QJS_WASM_JIT=AUTO` enables adaptive WJIT | Pass `QJS_TURBO_OPT_JIT_OFF`, run `qjs --no-jit`, or set `QJS_WASM_JIT=0` in the guest environment |
| Native `PORTABLE`, iOS devices and simulators | Interpreter | No change needed |

Native JIT pages alternate between writable and executable access. A host that forbids executable allocations should disable the native JIT. On Wasm32, disabling WJIT affects QuickJS-Turbo inside the guest. Under default `QJS_WASM_JIT=AUTO`, standalone `WASM32_TURBO` stays on the Tier-0 split-loop interpreter until a host binds a Layer-2 compiler callback (`QJS_WasmJitBindHost`); explicit `QJS_WASM_JIT=1` or Wasm32 `PORTABLE` activates the Layer-1 register interpreter. The WebAssembly host controls its own compiler.

The Android SDK now includes native TVM for `x86_64` and `arm64-v8a`. The `x86` and `armeabi-v7a` libraries use the C interpreter.

### Bytecode migration

Use `qjsc --legacy-bytecode` if a downstream reader expects eager QuickJS-NG v29 bytecode. With the default QBC v2 format, keep static input buffers alive for the lifetime of the image when using `JS_READ_OBJ_STATIC_BUF`. Only load trusted bytecode from a compatible build.

`QJS_READ_OBJ_LAZY_METHODS` delays eligible class methods until the first property or descriptor access. A `QJS_DefineLazyGlobal` loader can assign, delete or redefine its property. The runtime preserves that change when the callback returns.

### Lazy bytecode

`QBC\0` v2 supports `mmap` and loads functions on demand. The reader caps initial allocation at 8,192 atoms and loads additional atoms in pages of 1,024. Stack traces use `pc2line` and `col_num` from the image.

| Operation | API |
| --- | --- |
| Write a bundle | `QJS_WRITE_OBJ_LAZY`, `QJS_WriteLazyBytecode`, `QJS_WriteLazyBytecodeEntries` |
| Load entries | `QJS_ReadLazyBytecode`, `QJS_NewLazyClosure` |
| Manage image lifetime | `QJS_RetainLazyImage`, `QJS_ReleaseLazyImage` |
| Inspect the working set | `QJS_GetLazyBytecodeStats` |
| Control startup GC | `QJS_BeginStartupGCWindow`, `QJS_EndStartupGCWindow` |

In the [turbo.3 startup test](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.18.0-turbo.3.md), we loaded 5% of a 1,000-module bundle (33k atoms) on Linux x86-64, CPU 2. Mean startup over five runs was 0.57 ms with QBC v2, 2.88 ms with legacy `.qbc` and 23.71 ms with `JS_Eval`. Boot heap fell 61.3%, from `3.76 MiB` to `1.45 MiB`.

### Source storage and runtime controls

With a custom allocator (`JS_NewRuntime2`), opt into fast pools with `QJS_TURBO_OPT_FAST_POOLS_ON`. A nonzero memory limit stops pool growth. Call `JS_PurgePropertyIC` to release idle pools between requests.

- `QJS_SetImmutableSource` and `JS_WRITE_OBJ_SOURCE_OFFSETS` let bytecode refer to immutable `.rodata` or `mmap` spans. `JS_WRITE_OBJ_INLINE_PC2LINE` stores `pc2line_buf` inline with four-byte alignment.
- `QJS_SetAllowDynamicCode` and `QJS_GetAllowDynamicCode` control dynamic compilation. `QJS_GetErrorSourceLocation` reads the engine's error location.
- `QJS_SetGCScheduler(sync_free_budget > 0)` requires both Hybrid GC and Fast RC. `hybrid_max_deferred_objs` also applies when a single object releases many children.

## Performance of turbo.6

We ran [`61fc72b1`](https://github.com/rowanellis-113/quickjs-turbo/commit/61fc72b19f715a79bb5ea832dac1a67f8a9b288c) with the default settings and with the JIT disabled in the same binary. Each score is the median of four alternating V8-v7 runs.

| V8-v7 ↑ | Turbo default | Turbo JIT off | NG 0.18.0 | Default / off | Default / NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 3,784.5 | 2,318.5 | 1,146.5 | 1.63× | 3.30× |
| macOS ARM64 | 5,251.7 | 2,860.9 | 1,562.4 | 1.84× | 3.36× |
| macOS x86-64 | 3,260.1 | 2,075.9 | 1,017.8 | 1.57× | 3.20× |
| WASI · Wasmtime 48 | 1,027.0 | 1,041.0 | 747.0 | 0.99× | 1.37× |

On Linux, peak process RSS was 208.5 MiB with TJIT and RJIT enabled, 182.6 MiB with them disabled and 154.5 MiB for NG. The five C → JS cases took 87.36, 113.75 and 124.97 ns/call respectively across 32 blocks. The JavaScript loop is excluded. On macOS ARM64 ([`f74ea02a`](https://github.com/rowanellis-113/quickjs-turbo/commit/f74ea02a0301e764e0e3998b09ede3cf0a86de79), Apple M1, [5-engine report](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.6/macos-arm64.md)), peak RSS was 210.9, 164.8 and 160.8 MiB, `micro56` reached 13.45 ns/op, `JetStream-17` reached 59.44 ms (17/17 faster than NG and Bellard), and the five C → JS cases took 66.30, 82.16 and 88.12 ns/call across 5 blocks. On macOS x86-64 ([`f74ea02a`](https://github.com/rowanellis-113/quickjs-turbo/commit/f74ea02a0301e764e0e3998b09ede3cf0a86de79), Intel Core i5-7360U, [5-engine report](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.6/macos-x86_64.md)), peak RSS was 205.1, 179.3 and 170.7 MiB, `micro56` reached 26.83 ns/op, `JetStream-17` reached 94.61 ms (17/17 faster than NG and Bellard), and the five C → JS cases took 116.03, 137.91 and 160.96 ns/call across 32 blocks.

On standalone Wasmtime 48 without a host bridge, default `QJS_WASM_JIT=AUTO` stays on the `WASM32_TURBO` Tier-0 split-loop interpreter (matching `--no-jit` within noise). The WASI results include host memory; the [report](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) also adds a Node.js 24 WASI Layer-2 (`wasi-jit-host.mjs`) comparison alongside individual cases, score ranges, build flags and hashes, and the [seven-platform full-suite report](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md) covers Linux x86-64/ARM64, Android x86-64/ARM64, Windows MSVC/MinGW, and WASI across V8-v7, Micro56, JetStream-17/11, C → JS, and npm100 (`default`, `--no-jit`, NG `0.18.0`, and Bellard `2026-06-04`). Earlier [turbo.5 measurements](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.5/BENCHMARK-turbo.5.md) also archive the PR #64 Mac runs.

<a id="performance-of-turbo4"></a>

## Interpreter archive · turbo.4

<details>
<summary>Eight platforms, C → JS calls, WASI and 100 npm packages</summary>

On December 19, 2026, we tested [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c) on macOS and [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4) on the other six targets. We reran [turbo.3](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.3/BENCHMARK-turbo.3.md) on each host as a control.

JetStream-17 body time fell 0.23–1.07% relative to turbo.3 across seven native targets. Linux ARM64 and Android initially took longer on Micro 56. Neither slowdown recurred in 12-block repeats.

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

Percentages compare JetStream body time against turbo.3 on the same host. Native builds ran 17 workloads and WASI ran 11. Micro 56 excludes `sort_bench`. Android used static Bionic binaries on Linux (Graviton2). Both WASI hosts ran the same module. Linear memory and host RSS are separate metrics.

[Eight-platform turbo.4 report](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [Measurement checks](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

### Calls from C into JavaScript

Each value is the median of the per-block geometric means for five C→JS cases (ns/call). We exclude `js_loop_closure_leaf` because the loop runs inside JavaScript. The Mac reports also isolate three reactive cases.

On Linux x86-64, turbo.4 took 5.11% longer in the main run and 3.54% longer in 32 paired repeats.

| Target | Blocks | Turbo.3 | Turbo.4 | Time change | NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-linux-x86_64.md) | 5 | 94.29 | 99.11 | +5.11% | 125.56 |
| [Linux ARM64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-linux-aarch64.md) | 5 | 168.33 | 167.98 | -0.21% | 205.63 |
| [Android ARM64](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-android-arm64.md) | 5 | 166.41 | 165.03 | -0.83% | 205.76 |
| [Windows x64 MSVC](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-win64-msvc.md) | 5 | 165.84 | 167.36 | +0.91% | 184.54 |
| [Windows x64 MinGW](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-win64-mingw.md) | 5 | 115.77 | 115.97 | +0.18% | 153.34 |
| [macOS x86-64 (Intel)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-macos-x86_64-pr56.md) | 6 | 126.04 | 123.80 | -1.78% | 160.58 |
| [macOS ARM64 (M1)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-macos-arm64-pr56.md) | 30 | 95.41 | 94.92 | -0.51% | 110.34 |
| [WASI (Wasmtime)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/nsh-jscall-wasm32-wasi.md) | 5 | 189.87 | 187.94 | -1.02% | 194.99 |

### WebAssembly (`WASM32_TURBO`)

Read each pair as Node.js 24 WASI / Wasmtime 48. We timed the original modules. After `wasm-opt -Oz` and gzip, Turbo occupied 533.9 KiB, 15.2 KiB (2.9%) more than Portable.

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-11 ms ↓ | -Oz + gzip KiB ↓ | V8 linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Turbo.4 | 1,292.0 / 1,021.0 | 63.00 / 72.07 | 161.57 / 181.05 | 533.9 | 95.25 |
| Portable | 1,188.0 / 923.0 | 73.50 / 89.01 | 170.33 / 196.47 | 518.7 | 95.00 |
| QuickJS-NG 0.18.0 | 924.0 / 743.0 | 84.44 / 104.81 | 232.22 / 260.36 | 381.8 | 94.81 |
| Bellard 2026-06-04 | 923.0 / 795.0 | 91.40 / 109.28 | 215.22 / 245.74 | 316.9 | 127.81 |

To select `PORTABLE`, set `-DQJS_WASM_TAILCALL=OFF` in CMake or define `-DQJS_WASM_TAILCALL=0` when compiling the generated C source.

[Architecture Guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/wasm32-wasi.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

### 100 npm packages

Turbo matched all 100 Node.js reference digests on Linux x86-64 and both WASI hosts. Times are geometric means of package medians from two blocks in opposite order. NG denotes QuickJS-NG 0.18.0. This comparison excluded turbo.3.

| Host | Turbo ms ↓ | Portable ms ↓ | NG ms ↓ | vs NG ↑ | Faster than NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 32.345 | 33.269 | 45.581 | 1.41× | 97/100 |
| Wasmtime 48 | 57.450 | 62.117 | 73.433 | 1.28× | 93/100 |
| Node.js 24 WASI | 92.932 | 115.914 | 122.286 | 1.32× | 85/100 |

[Package results](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.4/realworld-npm100.md)

</details>

## Earlier releases

<details>
<summary>Earlier runtime changes in v0.18.0-turbo.3</summary>

The eight backends share changes to `OP_in`, array iteration, spread, `Array.from`, `Array.prototype.find` and `dtoa-fast` (#41, #45). Apple Clang uses `always_inline` teardown helpers. Capsid `v0.6.1` contributed the source storage changes and inline `JSArrayIteratorData` (#44). The December 16 fixes (`QJT-1216-01..04`, #43) also cover ARMv8.5 BTI/PAC verification and the Docker `qjsc` and `HYBRID-GC.md` instructions.

</details>

<details>
<summary>Runtime changes from v0.17.0-turbo.13 through v0.18.0-turbo.2</summary>

### `v0.18.0-turbo.2`

- Hybrid GC clamps the 512 KiB and 256 KiB thresholds to `JS_SetMemoryLimit`, prunes property caches by epoch, walks closure and `VAR_REF` references inline and batches cycle teardown (#37). Linux x86-64 measured `EarleyBoyer` +3.83%, `closure_varref_cycles` −11.36% and `small_heap_cyclic_churn` −14.58%.
- The optional scheduler exposes `QJS_GCSchedulerConfigInit`, `QJS_SetGCScheduler`, `QJS_SetGCFrameMode` and `QJS_RunGCIdle` (#38). The UI tests measured median unmount time at 54k nodes (`7,161 → 19 µs`) and frame P99 at 150k nodes (`15,424 → 547 µs`).
- `QJT-1215-01..04` (#39) corrected `QJS_DebugRegexMatch` buffer sizing for `lre_get_alloc_count`, GC limit clamping `(after + 32 KiB, 1.5 * after]` and arena debug hooks. Both `quickjs-turbo` and `qjs` CMake exports include `*ConfigVersion.cmake` and `Threads::Threads`. Six sanitizer suites cover both GC changes.

### `v0.18.0-turbo.1`

- The headers, `JS_GetVersion()` (`"0.18.0"`), CDP `/json/version` (`quickjs-turbo/0.18.0`) and 515 source and ABI hashes track QuickJS-NG `v0.18.0` (`d7215b0ad3`). The VM, opcodes and assembly stayed unchanged.
- `JS_PurgePropertyIC` reclaims lazy `fast_cache_slots`. The runtime validates negative `QJS_PROPERTY_IC_WARMUP` and `property_ic_warmup < -1`. The December 14 CDP fixes cover `Console.messageAdded` and `Symbol` formatting, spurious `Debugger.paused` events, `uint64_t` handle overflow, `Runtime.enable` and `Console.enable` replay, `CdpStrBuf` allocation failure and interrupt parsing (#32–35).

### `v0.17.0-turbo.13`

- @wangcch contributed the two-delimiter RegExp scan and removal of redundant null checks on borrowed property reads across eight targets (`ARM64`, `x86-64`, `WASM32_TURBO`, #25).
- Binding invalidation and cache eviction no longer require quadratic scans. Cold binding and eval slabs allocate on demand. Minor GC backs off before escalation. TDZ planning uses binary search (#26).
- `FRAME_ROOT_SL_BIT` lets six native backends bypass the general call path for straight-line C→JS calls. The runtime skips minor GC probes below 1 MiB of old-generation data. Other changes fix `js_array_find` cleanup on interrupt, preserve debugger interrupts and add `nsh_jscall` (#27, #29).
- The December 12 fixes cover `QJS_DebugSetFrameVar` reentry, `cdp_json_get_i64` conversions, heap snapshot overflow and JSON `-0`. Builds with `QJS_DEBUGGER=OFF` now suggest `-DQJS_DEBUGGER=ON`. See `BUILDING.md` (#28).
- Linux SDKs for `x86_64` and `aarch64` use `manylinux_2_28` (`GLIBC <= 2.28`) or Alpine `musl` with `-fPIC`. The `LINUX_AARCH64` TLS test loads the `.so` via `dlopen()` and checks host TLS (#31).

</details>
