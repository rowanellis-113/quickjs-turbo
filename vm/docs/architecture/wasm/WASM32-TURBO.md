# WASM32_TURBO Backend Architecture

`WASM32_TURBO` (`QJS_TURBO_BACKEND_WASM32_TURBO = 7`) is QuickJS-Turbo's dedicated 32-bit WebAssembly interpreter backend for WASI (`wasm32-wasip1`) and Emscripten (`wasm32-emscripten`) targets.

## Design Summary

QuickJS-Turbo targets WebAssembly JIT hosts (V8 TurboFan in browsers/Node.js/Workers and Wasmtime Cranelift on servers/edge) rather than hand-written machine code. Empirical benchmarking on Wasmtime 48 and Node.js v24 showed that Wasm tail-call threaded dispatch (`return_call_indirect`) loses to `br_table` (~40 host instructions per indirect tail-call boundary for stack limit, callee-saved spills, and funcref table checks). `WASM32_TURBO` therefore uses a **Hot-Core Split-Loop** architecture:

1. **Hot-Core Split-Loop (`vm/src/wasm/wasm32-hot-ops.inc`)**
   - Isolates the ~100 hottest QuickJS opcodes into a compact, zero-shadow-stack (`0 __stack_pointer` refs) `noinline` `qjs_wasm_hot_loop()` function with pinned scalar register locals (`rt`, `ctx`, `b`, `var_buf`, `arg_buf`, `var_refs`, `pc`, `sp`, `wf`).
   - Consolidates all rare slow paths (`do_binary_arith_slow`, `do_binary_logic_slow`, `do_unary_arith_slow`, `do_post_inc_slow`, `do_relational_slow`, `do_eq_slow`, `do_strict_eq_slow`, `do_cold_op`, `do_cold_exc`, `do_cold_done`) into single shared tail blocks to minimize call-site register pressure and I-cache footprint.
   - Outlines all remaining cold opcodes into a single `noinline` `qjs_wasm_cold_step()` generated verbatim from the overlaid `JS_CallInternal` switch body by `vm/tools/wasm/prepare_wasm32.py`, plus `noinline` `qjs_wasm_{get,put,define}_field_miss()` helpers for megamorphic/exotic property accesses.
   - Preserves all QuickJS-Turbo overlays (Property IC, Global Binding Cell, Hybrid GC, Closure Templates, RegExp, Spread Calls, Realm Isolation, Debugger) without modifying any pinned upstream QuickJS-NG source file.

2. **In-Loop Arena JS->JS Calls & Unwind (`vm/src/wasm/wasm32-runtime.inc`)**
   - Allocates ordinary `JS_FUNC_NORMAL` call frames in a 256 KiB linear-memory BSS arena (`qjs_wasm_arena_buf`) and switches `ctx`/`b`/`var_buf`/`arg_buf`/`var_refs`/`pc`/`sp`/`wf` in registers inside the same Wasm loop — eliminating Wasm call-frame overhead and protecting against WASI's small default C shadow stack on deep JS recursion (`EarleyBoyer`, `wasi-stack-limit.js`).
   - Dispatches `JS_CLASS_C_FUNCTION` builtins (`Math.*`, `Array.prototype.*`, `Map.*`, `String.*`, etc.) directly inside `do_arena_call:` without touching `qjs_wasm_cold_step()`.
   - Enforces `rt->stack_size` directly on the arena and unwinds frames cleanly with zero leaks on exceptions.

3. **Zero-Flag Automatic V8 TurboFan OSR**
   - V8 WebAssembly dynamic tiering compiles hot functions from Liftoff to TurboFan in the background without mid-loop OSR; a long-running interpreter loop that never exits stays in Liftoff.
   - `qjs_wasm_run_loop()` piggybacks on QuickJS's existing `interrupt_counter` poll (once per 10,000 backedges during initial warm-up, then once per 160,000 backedges) to return `JS_UNINITIALIZED` and immediately re-enter `qjs_wasm_hot_loop()`, swapping into V8 TurboFan automatically with zero CLI flags and negligible overhead on AOT Cranelift hosts.

4. **32-bit NaN-Boxed Fast Paths**
   - Uses WASM32's native `JS_NAN_BOXING=1` (`sizeof(JSValue) == 8`, `sizeof(void*) == 4`, `sizeof(JSString) == 16` Release / `24` Debug) for single-register `i64` int32 checks (`((a | b) >> 32) == 0`), direct `JS_VALUE_IS_BOTH_FLOAT(op1, op2)` float64 arithmetic/comparisons, `float64 | int32` bitwise fast paths (`x | 0`), single-compare RC checks (`v >= 0xfffffff700000000ULL`), branch/loop fusion (`lt/lte/gt/gte/eq/neq/strict_eq/strict_neq` + `if_false8/if_true8/if_false`, `inc_loc/dec_loc` + `goto8/goto16`), inline 3-way Property IC (`JS_IC_OWN`, `JS_IC_PROTO`, `JS_IC_UNSET`, `JS_IC_REPLACE`, `JS_IC_TRANSITION`), inline `JS_CLASS_ARRAY_ITERATOR` `for..of`, direct `js_core_spread_call` + `OP_rest`, inline generator `OP_yield`/`OP_yield_star`, dense/sparse array length, TypedArrays (`Int32Array`, `Uint8Array`, `Uint8ClampedArray`, `Float64Array`), and in-place local string append.

## Build, Downgrade & Pregen

- **WASI (default `AUTO` -> `WASM32_TURBO`)**:
  `cmake -S . -B build-wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK/share/cmake/wasi-sdk-p1.cmake -DCMAKE_BUILD_TYPE=Release`
- **Emscripten**:
  `emcmake cmake -S . -B build-em -G Ninja -DCMAKE_BUILD_TYPE=Release`
- **Compile-Time Downgrade to `PORTABLE` (CMake)**:
  Pass `-DQJS_WASM_TAILCALL=OFF` (or `-DQJS_FRAME_BACKEND=PORTABLE`) to cleanly downgrade `AUTO` or explicit `WASM32_TURBO` to `PORTABLE` at configure time (`interpreter-backend.json` records `effective: "PORTABLE"`).
- **Compile-Time Downgrade to `PORTABLE` (C Preprocessor / Pregen Bundles)**:
  Pass `-DQJS_WASM_TAILCALL=0` or `-DQJS_WASM_FALLBACK_PORTABLE=1` in `CMAKE_C_FLAGS` when compiling generated `quickjs-wasm32.c` (including from an exported Pregen bundle). All `WASM32_TURBO` hot/cold/arena symbols (`qjs_wasm_hot_loop`, `qjs_wasm_cold_step`, `qjs_wasm_arena_buf`) are completely compiled out, leaving pure `PORTABLE` `JS_CallInternal`, and `QJS_GetTurboInfo()` truthfully reports `C_FALLBACK` (`backend=0`, `native_vm_compiled=0`, `native_vm_active=0`).
- **Pregen (zero Python at consumer build time)**:
  Export with `python3 vm/tools/common/export-pregen.py --source vm --build build-wasi/vm --output pregen`, then build consumers with `-DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=pregen -DCMAKE_DISABLE_FIND_PACKAGE_Python3=ON`.
- **Unified Benchmark, Size & Memory Runner**:
  Run performance (`V8-v7`, `micro56`, `JetStream-11` on Wasmtime + Node `node:wasi`), binary size (`llvm-strip` → `wasm-opt --all-features -Oz` → GNU `gzip -n -9` + `qjs_wasm_hot_loop` WAT audit), and runtime memory (exact Wasm linear memory peak in 64 KiB pages + Wasmtime Peak RSS) in a single command:
  `python3 vm/tools/wasm/bench_wasm32.py --wasi-sdk "$WASI_SDK" --wasmtime "$WASMTIME" --binaryen "$BINARYEN/bin" --v8-dir /path/to/v8 --jetstream-dir /path/to/prepared-jet --out /tmp/wasm32-bench.json`
- **Runtime Fallback**:
  Set `QJS_DISABLE_INTERP_FRAME=1` (or `QJS_SetTurboDefaults`) to dispatch through the preserved `JS_CallInternalPortableFallback` without rebuilding.

## Benchmark Results (wasi-sdk-34, Clang 23.1.0 `-O3 -DNDEBUG`, 1 MiB WASI Stack)

Evaluated across 4 engines (`qjs-ng` 0.17.0, Bellard `qjs-260604`, Turbo `PORTABLE`, Turbo `WASM32_TURBO`), 2 runtimes (Wasmtime 48 Cranelift and Node.js v24.13.0 V8 TurboFan with zero CLI flags), and 3 suites (`micro56`, `V8-v7`, `JetStream 11` pure-JS workloads).

### Wasmtime 48 (Cranelift)

| Suite | `qjs-ng` 0.17.0 | `qjs-260604` | `PORTABLE` | `WASM32_TURBO` | vs `PORTABLE` | vs `260604` | vs `qjs-ng` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `micro56` (ns, ↓) | `12,661.9` | `15,661.9` | `10,812.7` | **`9,192.4`** | **1.18×** | **1.70×** | **1.38×** |
| `V8-v7` (score, ↑, 3-run median) | `744.6` | `801.1` | `924.3` | **`1,080.2`** | **1.17×** | **1.35×** | **1.45×** |
| `JetStream 11` GM (ms, ↓) | `260.34` | `247.72` | `194.58` | **`176.09`** | **1.11×** | **1.41×** | **1.48×** |

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags)

| Suite | `qjs-ng` 0.17.0 | `qjs-260604` | `PORTABLE` | `WASM32_TURBO` | vs `PORTABLE` | vs `260604` | vs `qjs-ng` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `micro56` (ns, ↓) | `11,227.0` | `14,495.0` | `9,640.2` | **`8,673.6`** | **1.11×** | **1.67×** | **1.29×** |
| `V8-v7` (score, ↑, 3-run median) | `936.4` | `970.5` | `1,193.7` | **`1,342.4`** | **1.12×** | **1.38×** | **1.43×** |
| `JetStream 11` GM (ms, ↓) | `227.50` | `204.20` | `161.98` | **`153.71`** | **1.05×** | **1.33×** | **1.48×** |

## Binary Size & Memory Footprint

### WASM Binary Size (`wasi-sdk-34`, Clang 23.1.0 `-O3 -DNDEBUG`, 1 MiB WASI Stack)

| Engine | Raw `.wasm` | `llvm-strip` | `code` / `data` | `gzip -9` | `wasm-opt -Oz` | `-Oz` + `gzip -9` | Initial Linear Memory |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `qjs-ng` 0.17.0 | `1,572.4 KiB` | `1,151.9 KiB` | `1,015.8 / 131.6 KiB` | `398.7 KiB` | `1,038.8 KiB` | `380.8 KiB` | `35 pages (2,240 KiB)` |
| `qjs-260604` *(minimal runner)* | `1,336.4 KiB` | `970.5 KiB` | `875.2 / 91.9 KiB` | `329.6 KiB` | `885.1 KiB` | `317.0 KiB` | `18 pages (1,152 KiB)` |
| `qjs-portable` | `1,868.5 KiB` | `1,442.1 KiB` | `1,232.4 / 204.9 KiB` | `509.7 KiB` | `1,314.5 KiB` | `491.3 KiB` | `20 pages (1,280 KiB)` |
| **`qjs-turbo` (`WASM32_TURBO`)** | **`1,948.5 KiB`** | **`1,521.0 KiB`** | **`1,311.2 / 205.0 KiB`** | **`526.2 KiB`** | **`1,388.0 KiB`** | **`505.4 KiB`** | **`24 pages (1,536 KiB)`** |

- Measured through the identical pipeline (`wasi-sdk-34` Clang `23.1.0` → `llvm-strip` → `wasm-opt --all-features -Oz` Binaryen 134 → GNU `gzip 1.12 -n -9`; `WASM32_TURBO` raw `1,995,224 B` / `SHA-256 = 50b54a56565e…`, `PORTABLE` raw `1,913,385 B` / `SHA-256 = 765d162333cd…`), `WASM32_TURBO` adds **`+78.9 KiB` (`+5.5%`, `+80,771 B`)** stripped / **`+16.6 KiB` (`+3.3%`, `+16,971 B`)** `gzip -n -9` / **`+14.1 KiB` (`+2.9%`, `+14,443 B`)** after `wasm-opt --all-features -Oz + gzip -n -9` over `PORTABLE`.
- Initial linear memory is `+256 KiB` (`+4` pages for `qjs_wasm_arena_buf`; thread-local per thread when atomics are enabled) vs `PORTABLE`, while staying **`704 KiB` (`-31%`) below `qjs-ng`**.

### Exact Wasm Linear Memory Peak & Wasmtime 48 Peak RSS (MiB ↓)

| Workload | Linear Peak: NG / 260604 / PORT / **TURBO** | TURBO vs PORT | TURBO vs NG | Wasmtime Peak RSS: NG / 260604 / PORT / **TURBO** |
| --- | ---: | ---: | ---: | ---: |
| `startup` (`-e '1+1'`) | `2.31 / 1.25 / 1.44 / 1.69` | `+0.25 MiB` | **`-26.8%`** | `20.75 / 19.88 / 21.75 / 22.12` |
| `V8-v7` | `94.81 / 127.44 / 93.94 / 94.19` | `+0.25 MiB` | **`-0.7%`** | `112.18 / 144.82 / 113.11 / 113.09` |
| `Air` | `4.25 / 4.75 / 3.38 / 3.62` | `+0.25 MiB` | **`-14.8%`** | `21.49 / 22.65 / 22.04 / 22.39` |
| `cdjs` | `3.94 / 57.44 / 3.31 / 3.56` | `+0.25 MiB` | **`-9.6%`** | `21.14 / 75.05 / 22.05 / 22.25` |
| `pdfjs` | `13.25 / 12.00 / 12.00 / 12.25` | `+0.25 MiB` | **`-7.5%`** | `30.47 / 29.64 / 30.49 / 30.75` |
| `typescript-octane` | `65.88 / 129.00 / 72.31 / 72.56` | `+0.25 MiB` | `+10.1%` | `83.05 / 146.64 / 91.39 / 91.50` |
| `json-parse-inspector` | `76.94 / 58.00 / 54.00 / 54.25` | `+0.25 MiB` | **`-29.5%`** | `90.88 / 74.98 / 72.80 / 73.01` |
| `bigint-noble-ed25519` | `8.69 / 8.00 / 6.31 / 6.56` | `+0.25 MiB` | **`-24.5%`** | `26.21 / 25.58 / 25.12 / 25.66` |

Across all 8 single-threaded workloads, `WASM32_TURBO` adds a constant **`+0.25 MiB`** (+4 Wasm pages for the 256 KiB BSS frame arena; thread-local per thread when atomics are enabled) to linear memory peak vs `PORTABLE` and lowers linear memory by **0.7%–29.5%** vs `qjs-ng` on 7/8 workloads (`V8-v7` `94.81 → 94.19 MiB` / `-0.7%`; `typescript-octane` is `65.88 → 72.56 MiB` / `+10.1%`). Full per-workload receipts: [wasm32-wasi.md](../../benchmarks/turbo.9/wasm32-wasi.md) · [wasm32-wasi.json](../../benchmarks/turbo.9/wasm32-wasi.json).

Cold-opcode profiler (`-DQJS_WASM_PROFILE_COLD=1`, opt-in with zero overhead when unset; atomic under `__wasm_atomics__`) confirms `0.00%` cold ops on `NavierStokes` and `pdfjs`, `0.02%` on `bigint-noble-ed25519`, `0.03%` on `V8-v7` (`call_misses = 9,036 / 90.53M calls = 0.010%`, `99.99%` fast-path hit rate), `0.24%` on `lazy-collections`, and `0.38%` on `Air` (`qjs_wasm_hot_loop` = `18,714` WAT lines, `0 $__stack_pointer` refs, `158` direct `call` + `1` `call_indirect`). Note: `micro56` reports the `tests/microbench.js` total sum (`ns`), distinct from the per-case geometric mean (`ns/op`) in native release tables.
