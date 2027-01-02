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

When a generator, async method or async generator resumes, the call argument can carry the saved async state. The Wasm frame and the cold opcode handler read the current function from `sf->cur_func` to resolve the method's home object. This fix for `super` access ships in `turbo.4` via [#50](https://github.com/rowanellis-113/quickjs-turbo/pull/50). The weekly WASI Test262 job uses WASI Preview 1 with a single worker.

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
- **Adaptive WJIT.** `QJS_WASM_JIT=AUTO` compiles WJIT into both `WASM32_TURBO` and Wasm32 `PORTABLE`. Under `WASM32_TURBO` default `AUTO`, standalone guests without a bound Layer-2 host bridge (`QJS_WasmJitBindHost`) stay on Tier-0 `qjs_wasm_hot_loop` with zero JIT overhead; binding the host bridge automatically activates Layer-1 -> Layer-2 tiering, while `QJS_WASM_JIT=1`, `QJS_WASM_JIT_LAYER=1`, or `QJS_TURBO_OPT_JIT_ON` explicitly opts into standalone Layer-1. Wasm32 `PORTABLE` activates Layer-1 by default. Pass `--no-jit` to the CLI, set `QJS_TURBO_OPT_JIT_OFF` via `QJS_SetTurboDefaults` / `JS_SetRuntimeTurboOptions`, or set `QJS_WASM_JIT=0` inside the guest to disable WJIT unconditionally. The default hotness threshold is 24 (`QJS_WJIT_DEFAULT_HOT` in [wjit-lifecycle.inc](../../../src/wasm/wjit-lifecycle.inc)); `QJS_WASM_JIT_HOT` overrides it.
- **Runtime Fallback**:
  Set `QJS_DISABLE_INTERP_FRAME=1` (or `QJS_SetTurboDefaults`) to dispatch through the preserved `JS_CallInternalPortableFallback` without rebuilding.

## WASI benchmarks for turbo.6

The [cross-platform test](../../benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md) ran the guest on two hosts. Standalone Wasmtime 48 used Tier-0 in both modes. Node.js 24 bound the [Layer 2 compiler](../../../src/wasm/wasi-jit-bridge.h) with `QJS_WasmJitBindHost`.

| Host | Mode | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-11 ms ↓ | 100 npm packages ms ↓ |
| --- | --- | ---: | ---: | ---: | ---: |
| Wasmtime | AUTO | 1,052 | 68.18 | 162.65 | 55.42 |
| Wasmtime | JIT off | 1,055 | 68.17 | 163.59 | 55.52 |
| Node.js WASI | Layer 2 | 1,319 | 46.42 | 144.23 | 79.05 |
| Node.js WASI | JIT off | 1,272 | 60.30 | 142.77 | 72.67 |

The Node.js WASI run used Windows. Its `ini` output differed from the reference by line endings, so package times cover 99 matches. Wasmtime matched all 100. Compare modes on the same host.

```sh
wasmtime --dir=. qjs.wasm --std app.js
wasmtime --dir=. qjs.wasm --no-jit --std app.js
wasmtime --dir=. --env=QJS_WASM_JIT=0 qjs.wasm --std app.js
```

Wasmtime can compile the guest in all three runs. Its process RSS includes the host engine. Compare the linear memory figures separately.

## WASI benchmarks for turbo.4

We measured [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4) on Linux x86-64 under WSL2 using Clang 23.1.0 from wasi-sdk 34, `-O3 -DNDEBUG` and a 2 MiB stack. Each pair lists Node.js 24 WASI first and Wasmtime 48 second. The turbo.4 module is 533.9 KiB after `wasm-opt -Oz` and gzip, 15.2 KiB (2.9%) larger than Portable. The timings use the original modules.

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-11 ms ↓ | -Oz + gzip KiB ↓ | V8 linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Turbo.4 | 1,292.0 / 1,021.0 | 63.00 / 72.07 | 161.57 / 181.05 | 533.9 | 95.25 |
| Portable | 1,188.0 / 923.0 | 73.50 / 89.01 | 170.33 / 196.47 | 518.7 | 95.00 |
| QuickJS-NG 0.18.0 | 924.0 / 743.0 | 84.44 / 104.81 | 232.22 / 260.36 | 381.8 | 94.81 |
| Bellard 2026-06-04 | 923.0 / 795.0 | 91.40 / 109.28 | 215.22 / 245.74 | 316.9 | 127.81 |

The [raw samples](../../benchmarks/turbo.4/raw/wasm32-wasi-samples.json) cover three runs per host and engine. Micro 56 excludes `sort_bench`. The [WASI report](../../benchmarks/turbo.4/wasm32-wasi.md) includes the original 57-case result.

<a id="binary-size--memory-footprint"></a>

## Binary Size & Memory Footprint · turbo.4

| Engine | Raw | Stripped | Stripped + gzip | Optimized | Optimized + gzip |
| --- | ---: | ---: | ---: | ---: | ---: |
| Turbo.4 | 2,095,234 | 1,652,708 | 570,721 | 1,509,835 | 546,703 |
| Turbo.3 | 2,104,463 | 1,662,090 | 573,719 | 1,518,754 | 548,496 |
| Portable | 2,008,324 | 1,566,971 | 552,902 | 1,429,569 | 531,157 |
| QuickJS-NG 0.18.0 | 1,610,107 | 1,179,501 | 409,267 | 1,064,743 | 390,993 |
| Bellard 2026-06-04 | 1,368,814 | 994,132 | 337,588 | 907,407 | 324,543 |

Clang used `-O3 -DNDEBUG` and a 2 MiB stack. The size pipeline used `llvm-strip`, Binaryen 134 `wasm-opt --all-features -Oz` and `gzip -n -9`. Timings use the raw modules.

<a id="peak-memory-in-mib"></a>

## Peak memory in MiB · turbo.4

| Workload | Turbo.4 linear | Turbo.3 linear | Turbo.4 RSS | Turbo.3 RSS |
| --- | ---: | ---: | ---: | ---: |
| startup | 2.62 | 2.62 | 23.86 | 23.75 |
| V8-v7 | 95.25 | 95.25 | 113.55 | 113.16 |
| Air | 5.00 | 5.00 | 22.75 | 23.50 |
| cdjs | 4.56 | 4.56 | 22.66 | 23.88 |
| pdfjs | 13.06 | 13.06 | 30.90 | 31.13 |
| typescript-octane | 72.69 | 72.69 | 90.80 | 90.97 |
| json-parse-inspector | 70.88 | 70.88 | 88.39 | 88.55 |
| bigint-noble-ed25519 | 6.88 | 6.88 | 25.12 | 24.96 |

Node.js reports the size of linear memory. Wasmtime RSS includes the host runtime.

The Turbo module used three more 64 KiB pages than Portable for `typescript-octane` and four more for each of the other seven workloads. The [binary record](../../benchmarks/turbo.4/wasm32-wasi.json) includes the module hashes and page counts.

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
