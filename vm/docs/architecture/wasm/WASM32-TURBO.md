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

## Resuming methods that use `super`

When a generator, async method or async generator resumes, the call argument can carry the saved async state. The Wasm frame and the cold opcode handler read the current function from `sf->cur_func` to resolve the method's home object. This fix for `super` access landed on `main` in [#50](https://github.com/rowanellis-113/quickjs-turbo/pull/50) after the `turbo.3` release. The weekly WASI Test262 job uses WASI Preview 1 with a single worker.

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

## Benchmark Results (wasi-sdk-34, Clang 23.1.0 `-O3 -DNDEBUG`, 1 MiB WASI Stack, commit `80f3ca32`)

Evaluated across 4 engines (`qjs-ng` 0.17.0, Bellard `qjs-260604`, Turbo `PORTABLE`, Turbo `WASM32_TURBO`), 2 runtimes (Wasmtime 48 Cranelift and Node.js v24.13.0 V8 TurboFan with zero CLI flags), and 3 suites (`micro56`, `V8-v7`, `JetStream 11` pure-JS workloads).

### Wasmtime 48 (Cranelift)

| Suite | `qjs-ng` 0.17.0 | `qjs-260604` | `PORTABLE` | `WASM32_TURBO` | vs `PORTABLE` | vs `260604` | vs `qjs-ng` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `micro56` (ns, ↓) | `12,790.0` | `15,747.3` | `10,883.9` | **`9,139.5`** | **1.19×** | **1.72×** | **1.40×** |
| `V8-v7` (score, ↑, 3-run median) | `753.8` | `790.5` | `923.6` | **`1,073.4`** | **1.16×** | **1.36×** | **1.42×** |
| `JetStream 11` GM (ms, ↓) | `259.83` | `244.27` | `194.04` | **`177.14`** | **1.10×** | **1.38×** | **1.47×** |

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags)

| Suite | `qjs-ng` 0.17.0 | `qjs-260604` | `PORTABLE` | `WASM32_TURBO` | vs `PORTABLE` | vs `260604` | vs `qjs-ng` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `micro56` (ns, ↓) | `11,133.8` | `15,007.6` | `9,545.4` | **`8,521.5`** | **1.12×** | **1.76×** | **1.31×** |
| `V8-v7` (score, ↑, 3-run median) | `911.4` | `926.8` | `1,197.3` | **`1,322.0`** | **1.10×** | **1.43×** | **1.45×** |
| `JetStream 11` GM (ms, ↓) | `229.99` | `215.92` | `169.91` | **`160.70`** | **1.06×** | **1.34×** | **1.43×** |

## Binary Size & Memory Footprint

### WASM Binary Size (`wasi-sdk-34`, Clang 23.1.0 `-O3 -DNDEBUG`, 1 MiB WASI Stack)

| Engine | Raw `.wasm` | `llvm-strip` | `code` / `data` | `gzip -9` | `wasm-opt -Oz` | `-Oz` + `gzip -9` | Initial Linear Memory |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `qjs-ng` 0.17.0 | `1,572.4 KiB` | `1,151.9 KiB` | `1,015.8 / 131.6 KiB` | `399.7 KiB` | `1,039.8 KiB` | `381.8 KiB` | `35 pages (2,240 KiB)` |
| `qjs-260604` *(minimal runner)* | `1,339.5 KiB` | `973.4 KiB` | `878.0 / 92.0 KiB` | `330.2 KiB` | `887.4 KiB` | `317.7 KiB` | `18 pages (1,152 KiB)` |
| `qjs-portable` | `1,870.5 KiB` | `1,444.1 KiB` | `1,234.4 / 204.9 KiB` | `510.3 KiB` | `1,316.3 KiB` | `491.2 KiB` | `20 pages (1,280 KiB)` |
| **`qjs-turbo` (`WASM32_TURBO`)** | **`1,950.5 KiB`** | **`1,522.9 KiB`** | **`1,313.1 / 205.0 KiB`** | **`526.9 KiB`** | **`1,389.8 KiB`** | **`505.9 KiB`** | **`24 pages (1,536 KiB)`** |

- Measured through the identical pipeline (`wasi-sdk-34` Clang `23.1.0` → `llvm-strip` → `wasm-opt --all-features -Oz` Binaryen 134 → GNU `gzip 1.12 -n -9`; `WASM32_TURBO` raw `1,997,267 B` / `SHA-256 = 5b1dfabc0933…`, `PORTABLE` raw `1,915,428 B` / `SHA-256 = 1a32435acce5…`), `WASM32_TURBO` adds **`+78.9 KiB` (`+5.5%`, `+80,771 B`)** stripped / **`+16.6 KiB` (`+3.3%`, `+17,034 B`)** `gzip -n -9` / **`+14.8 KiB` (`+3.0%`, `+15,121 B`)** after `wasm-opt --all-features -Oz + gzip -n -9` over `PORTABLE`.
- Initial linear memory is `+256 KiB` (`+4` pages for `qjs_wasm_arena_buf`; thread-local per thread when atomics are enabled) vs `PORTABLE`, while staying **`704 KiB` (`-31%`) below `qjs-ng`**.

### Exact Wasm Linear Memory Peak & Wasmtime 48 Peak RSS (MiB ↓)

| Workload | Linear Peak: NG / 260604 / PORT / **TURBO** | TURBO vs PORT | TURBO vs NG | Wasmtime Peak RSS: NG / 260604 / PORT / **TURBO** |
| --- | ---: | ---: | ---: | ---: |
| `startup` (`-e '1+1'`) | `2.31 / 1.25 / 1.38 / 1.62` | `+0.25 MiB` | **`-29.7%`** | `20.25 / 19.88 / 22.00 / 22.00` |
| `V8-v7` | `94.81 / 126.88 / 94.00 / 94.25` | `+0.25 MiB` | **`-0.6%`** | `112.38 / 145.17 / 112.87 / 113.08` |
| `Air` | `4.12 / 4.69 / 3.38 / 3.62` | `+0.25 MiB` | **`-12.1%`** | `21.47 / 22.70 / 22.35 / 22.45` |
| `cdjs` | `4.00 / 57.38 / 3.25 / 3.50` | `+0.25 MiB` | **`-12.5%`** | `21.56 / 75.33 / 22.06 / 22.20` |
| `pdfjs` | `13.19 / 12.00 / 11.81 / 12.06` | `+0.25 MiB` | **`-8.5%`** | `30.47 / 30.04 / 30.73 / 30.86` |
| `typescript-octane` | `65.62 / 128.94 / 74.12 / 74.38` | `+0.25 MiB` | `+13.3%` | `82.94 / 146.62 / 93.24 / 93.46` |
| `json-parse-inspector` | `80.00 / 66.88 / 69.44 / 69.69` | `+0.25 MiB` | **`-12.9%`** | `93.93 / 83.87 / 88.01 / 88.51` |
| `bigint-noble-ed25519` | `8.69 / 8.00 / 6.31 / 6.56` | `+0.25 MiB` | **`-24.5%`** | `26.11 / 25.95 / 25.40 / 25.32` |

Across all 8 single-threaded workloads, `WASM32_TURBO` adds a constant **`+0.25 MiB`** (+4 Wasm pages for the 256 KiB BSS frame arena; thread-local per thread when atomics are enabled) to linear memory peak vs `PORTABLE` and lowers linear memory by **0.6%–29.7%** (computed from exact 64 KiB Wasm page counts) vs `qjs-ng` on 7/8 workloads (`V8-v7` `1,517 → 1,508` pages / `94.81 → 94.25 MiB` / `-0.6%`; `startup` `37 → 26` pages / `-29.7%`; `pdfjs` `211 → 193` pages / `-8.5%`; `typescript-octane` is `1,050 → 1,190` pages / `+13.3%`). Full per-workload receipts: [wasm32-wasi.md](../../benchmarks/turbo.10/wasm32-wasi.md) · [wasm32-wasi.json](../../benchmarks/turbo.10/wasm32-wasi.json).

Cold-opcode profiler (`-DQJS_WASM_PROFILE_COLD=1`, opt-in with zero overhead when unset; atomic under `__wasm_atomics__`) confirms `0.00%` cold ops on `NavierStokes` and `pdfjs`, `0.02%` on `bigint-noble-ed25519`, `0.03%` on `V8-v7` (`call_misses = 9,036 / 90.53M calls = 0.010%`, `99.99%` fast-path hit rate), `0.24%` on `lazy-collections`, and `0.38%` on `Air` (`qjs_wasm_hot_loop` = `18,714` WAT lines, `0 $__stack_pointer` refs, `158` direct `call` + `1` `call_indirect`). Note: `micro56` reports the `tests/microbench.js` total sum (`ns`), distinct from the per-case geometric mean (`ns/op`) in native release tables.

## Chrome DevTools Protocol (CDP) & `quickjs-wasi` Integration

`WASM32_TURBO` and `PORTABLE` builds on WASI / Emscripten support the **Layer 1 engine debug core (`libqjs`)** and **Layer 2 serverless CDP protocol core (`quickjs-turbo::qjs-cdp-core`)** when configured with `-DQJS_DEBUGGER=ON` (default `OFF`). When no debugger session is active, `qjs_wasm_debug_inactive()` keeps the `WASM32_TURBO` hot core at zero overhead; attaching a CDP session automatically routes execution into the debugger-instrumented path for line breakpoints, stepping, `evaluateOnCallFrame`, `setVariableValue`, CPU profiling, heap snapshots, and OOM-proof host termination.

> [!NOTE]
> **Why Layer 3 (`quickjs-turbo::qjs-cdp` / `qjs --inspect-brk`) is stubbed on WASI & Emscripten:** WASI Preview 1 (`wasm32-wasip1`) and browser WebAssembly sandboxes do not provide `socket()` / `bind()` / `listen()` system calls or background listener threads. `cdp-server.c` therefore compiles as a no-op stub under `__wasi__` / `__EMSCRIPTEN__`, and the **host** owns the WebSocket / IPC transport while forwarding CDP JSON payloads into the guest via `qjs-cdp-core` or the flat `qjs-wasi-cdp` bridge.

### 1. Build with Serverless CDP & WASI Reactor Bridge

```sh
cmake -S . -B build/wasi-cdp -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DQJS_DEBUGGER=ON \
  -DQJS_WASI_REACTOR=ON \
  -DQJS_BUILD_CLI=ON \
  -DQJS_FRAME_BUILD_TESTS=ON
cmake --build build/wasi-cdp --parallel --target \
  qjs-wasi-cdp qjs_wasi interpreter-test-debugger_core \
  interpreter-test-cdp_protocol interpreter-test-wasi_cdp_reactor
```

Linking **`quickjs-turbo::qjs-wasi-cdp`** ([`wasi-cdp-bridge.h`](../../../src/wasm/wasi-cdp-bridge.h) / [`wasi-cdp-bridge.c`](../../../src/wasm/wasi-cdp-bridge.c), ~123 KiB `libqjs-cdp-core.a`) exposes a flat, pointer/length C & Wasm ABI tailored for `quickjs-wasi`, WASI Reactor (`-mexec-model=reactor`), and Emscripten embedders without modifying upstream `qjs-wasi-reactor.c`:

| Direction | Symbol | Purpose |
| --- | --- | --- |
| **Host import** (`env`) | `qjs_cdp_host_send(ptr, len)` | Guest delivers one UTF-8 CDP JSON response/event (`Debugger.paused`, `HeapProfiler.addHeapSnapshotChunk`, etc.) to the host. |
| **Host import** (`env`) | `qjs_cdp_host_pump(wait_ms)` | Invoked synchronously while paused at a breakpoint; host waits up to `wait_ms` for the next CDP JSON command, re-enters `QJS_WasmCdpDispatch`, and returns `>= 0` (or `< 0` on disconnect). |
| **Wasm export** | `QJS_WasmCdpAttach(ctx, break_on_start)` | Creates a `QJSCdpSession *`, installs `console.*` hooks, and configures pause-on-start. |
| **Wasm export** | `QJS_WasmCdpOnConnected(session)` / `QJS_WasmCdpOnDisconnected(session)` | Signals DevTools client connect / disconnect lifecycle. |
| **Wasm export** | `QJS_WasmCdpDispatch(session, ptr, len)` | Feeds one complete UTF-8 CDP JSON command into the session. |
| **Wasm export** | `QJS_WasmCdpIsWaiting(session)` / `QJS_WasmCdpIsPaused(session)` | Queries handshake wait state (`Runtime.runIfWaitingForDebugger`) and pause state. |
| **Wasm export** | `QJS_WasmCdpRequestPause(session)` / `QJS_WasmCdpTerminateFromPause(session)` | Requests asynchronous pause or zero-alloc hard-unwind termination. |
| **Wasm export** | `QJS_WasmCdpDetach(session)` | Detaches and destroys the session cleanly. |

### 2. Host Transport Patterns (`quickjs-wasi` / Node / Browser)

| Host Runtime | Recommended Transport Wiring for `qjs_cdp_host_pump` | Supported Capabilities |
| --- | --- | --- |
| **Native WASI hosts** (`quickjs-wasi` on Wasmtime / Wasmer / wazero / Rust / Go) | Host opens a loopback HTTP `/json/list` + WebSocket server (`127.0.0.1:9229`). Inside `qjs_cdp_host_pump`, block on the native channel/socket for the next WebSocket text frame and re-enter `QJS_WasmCdpDispatch`. | Full CDP: line breakpoints, stepping, `evaluateOnCallFrame`, `setVariableValue`, cooperative safepoint CPU profiling (`Profiler.start`/`stop`), heap snapshot, console. |
| **Node.js / Browser Web Worker** (`quickjs-emscripten`, Worker WASI) | Run the Wasm instance inside a `Worker` thread; main thread owns the WebSocket and passes messages through a `SharedArrayBuffer` mailbox woken by `Atomics.wait()` / `Atomics.notify()` (or WebAssembly JSPI / Asyncify). | Full CDP (requires COOP/COEP headers for `SharedArrayBuffer` in browsers). |
| **Single-threaded Browser Main Thread** (no Worker / no SAB / no JSPI) | The pause loop retries synchronously while `qjs_cdp_host_pump` returns `>= 0` (microtasks cannot run while paused on the main thread). Run in **non-pausing inspection mode**: send `Debugger.setSkipAllPauses({ skip: true })` immediately on attach and return `-1` from `qjs_cdp_host_pump` as a safety guard against accidental pauses. | Non-pausing subset: `Runtime.evaluate`, `Console`, cooperative safepoint CPU `Profiler`, `HeapProfiler.takeHeapSnapshot` (no synchronous breakpoint pause; move to a Worker + SAB for breakpoints). |

### 3. Reference Tests & Dual-Runtime CI Verification

See the self-contained WASI Reactor harnesses and Node WASI host drivers:
- Guest reactor harness: [`vm/tests/wasm/test_wasi_cdp_reactor.c`](../../../tests/wasm/test_wasi_cdp_reactor.c)
- Reactor end-to-end host driver (breakpoints, `evaluateOnCallFrame`, `setVariableValue`, full heap-snapshot JSON validation, and cooperative CPU `Profiler` sampling): [`vm/tests/wasm/test_wasi_cdp_host.mjs`](../../../tests/wasm/test_wasi_cdp_host.mjs)
- Shipped `qjs.wasm` Reactor smoke test (verifies all 9 `QJS_WasmCdp*` exports + 2 `env.qjs_cdp_host_*` imports on `QJS_DEBUGGER=ON`, and 0 CDP exports/imports on `QJS_DEBUGGER=OFF`): [`vm/tests/wasm/test_wasi_cdp_shipped.mjs`](../../../tests/wasm/test_wasi_cdp_shipped.mjs)

The `wasm32-wasi-debugger` job in [`.github/workflows/debugger.yml`](../../../../.github/workflows/debugger.yml) verifies all 4 WASI debugger CTests are registered (`interpreter-debugger-core`, `interpreter-cdp-protocol`, `interpreter-wasi-cdp-reactor`, `interpreter-wasi-cdp-shipped`), executes `debugger_core` and `cdp_protocol` on **both Wasmtime 48 and Node WASI**, validates the shipped `qjs.wasm` Reactor on both `QJS_DEBUGGER=ON` and `QJS_DEBUGGER=OFF`, and runs on every push, PR, and `v*-turbo.*` release tag.
