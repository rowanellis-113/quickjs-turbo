# QuickJS-Turbo ABI Contract & Baseline JIT Architecture

> **`v0.18.0-turbo.5` on QuickJS-NG `0.18.0`**
>
> QuickJS-Turbo uses ahead-of-time assembly on native backends (`LINUX_X86_64`, `LINUX_AARCH64`, `ANDROID_ARM64`, `ANDROID_X86_64`, `WIN_X86_64`, `MACOS_X86_64`, `MACOS_ARM64`), a Hot-Core Split-Loop C/Wasm backend (`WASM32_TURBO`), and a C interpreter on `PORTABLE`. Native TVM backends (`LINUX_X86_64`, `LINUX_AARCH64`, `ANDROID_ARM64`, `ANDROID_X86_64`, `WIN_X86_64`, and Darwin `MACOS_X86_64`/`MACOS_ARM64`) layer the TVM-linked three-tier Baseline JIT (`QJS_BASELINE_JIT=AUTO|ON|OFF`, strict W^X / Darwin `MAP_JIT` APRR), while `QJS_BASELINE_JIT=OFF`, iOS/tvOS/visionOS, `PORTABLE`, and the archived `v0.18.0-turbo.4` Release SDKs execute bytecode with **zero JIT and `0 RWX`**. Section 1 describes the shipping ABI. Section 2 describes the Baseline JIT architecture.

## 1. Two-Layer ABI Contract (Shipping Production Invariant)

QuickJS-Turbo enforces a strict separation between the public embedder ABI and the internal register-frame execution ABI.

### 1.1 Public C ABI and Bytecode Interchange

- Upstream QuickJS-NG `0.18.0` (`quickjs.h`, `quickjs-libc.h`, `BC_VERSION 29`) remains byte-for-byte unmodified at the repository root.
- Public struct sizes and the 16-byte `JSValue` representation (tag offset `8`) are unchanged.
- RegExp literals with up to 254 explicit capture groups retain the existing `v29` encoding. The extended representation for 255–65,535 groups requires an updated reader.
- With `QJS_REALM_ISOLATION` enabled (the default), Promise reactions use the handler Realm, and `JS_NewCFunctionData` callbacks use their creation context. The `OFF` setting retains the previous caller-context behavior.
- The [seven Test262 configurations](BUILDING.md#full-test262-verification) each ran 82,220 cases with 39 known failures and one passing case on the upstream failure list. No failures changed from `turbo.3`. The earlier `txiki.js v26.11.0` host check (`5133e8a`) is recorded in [PRODUCT-BASELINE.md](PRODUCT-BASELINE.md).
- All Turbo-specific controls and embedder helpers (`quickjs-turbo.h`: `QJS_TurboOptionsInit`, `QJS_SetTurboDefaults`, `QJS_GetTurboDefaults`, `JS_SetRuntimeTurboOptions`, `JS_PurgePropertyIC`, `QJS_GetTurboInfo`, `QJS_GetDateValue`, `QJS_NewArrayBufferAlias`, `JS_IsHardUnwindActive`, `JS_ConsumeHardUnwindException`, `QJS_GCSchedulerConfigInit`, `QJS_SetGCScheduler`, `QJS_SetGCFrameMode`, `QJS_RunGCIdle`, `JS_WRITE_OBJ_SOURCE_OFFSETS`, `JS_WRITE_OBJ_INLINE_PC2LINE`, `QJS_SetImmutableSource`, `QJS_SetAllowDynamicCode`, `QJS_GetAllowDynamicCode`, `QJS_GetErrorSourceLocation`, `QJS_DefineLazyGlobal`, `QJS_WRITE_OBJ_LAZY`, `QJS_READ_OBJ_LAZY_METHODS`, `QJS_READ_OBJ_STATIC_BUF`, `QJS_WriteLazyBytecode`, `QJS_WriteLazyBytecodeEntries`, `QJS_ReadLazyBytecode`, `QJS_RetainLazyImage`, `QJS_ReleaseLazyImage`, `QJS_NewLazyClosure`, `QJS_GetLazyBytecodeStats`, `QJS_BeginStartupGCWindow`, `QJS_EndStartupGCWindow`) are strictly additive.

### 1.2 Internal Native Register-Frame & CVM ABI (Shipping Execution Substrate)

- **Pinned hardware register contracts across tier-1 native backends**:
  - **ARM64** (`LINUX_AARCH64` / `MACOS_ARM64` / `ANDROID_ARM64` — `vm/asm/arm64/linux/interpreter.S` + `cvm_fast_arm64.py`):
    `x19` `JSFrameRegisterState*`, `x20` bytecode `pc`, `x21` operand `sp`, `x22` `JSStackFrame*`, `x23` `var_buf` (locals), `x24` `arg_buf` (args), `x25` relative dispatch table; `JS_FrameInterp` strictly 64B/128B-aligned (`161` native opcodes, zero-spill native `JS_CVMRunFastSegment` coroutine executor, Tier-5 VA constructor compiler, PIE, NX stack, `0 RWX`, full DWARF FDE coverage; zero `x18` use on Darwin & Android).
  - **x86-64** (`LINUX_X86_64` / `ANDROID_X86_64` / `MACOS_X86_64` / `WIN_X86_64`):
    Equivalent callee-saved register pinning over the shared `JSFrame` segment arena and native `JS_CVMRunFastSegment` coroutine executors, with SysV/Mach-O DWARF CFI, Linux CET-IBT `endbr64` on all `139/139` CVM indirect jump targets, native PE TLS on Win64 MinGW, and Win64 SEH `.pdata`/`.xdata` unwind metadata.
- **Bounded bytecode admission (`FRAME_KIND(b)` + jump-target `boundaries` bitmap)**:
  Pre-validates stack bounds, arity, and branch targets per `JSFunctionBytecode` before entering native execution.
- **Clean/Dirty lazy stack-frame publication (`publication_release.py`)**:
  Fast-path instructions execute without committing `cur_pc`/`cur_sp` until an observing boundary (C helper, JS call, GC safepoint, exception, or finalizer).
- **Build-time ABI verification**:
  `core-fields.json` and SHA-256 source/ABI receipts (`contracts.py`, `test_arch_boundaries.py`, `validate_layout.py`, `check_vm.py`, `record-native.py`) fail closed on any offset or layout drift.

## 2. TVM-Linked Bytecode-Driven Baseline JIT (`TJIT` + `RJIT`) & Adaptive `WJIT`

Symbol-level hardware sampling (`perf` on AWS Graviton2 Neoverse-N1 and Linux x86-64) records `53%–98%` of self-samples inside `JS_FrameInterp` across compute and object workloads (`crypto`, `richards`, `delta-blue`, `acorn-wtb`, `Babylon`). QuickJS-Turbo layers a three-tier bytecode-driven Baseline JIT (`QJS_BASELINE_JIT=AUTO|ON|OFF`) directly over native TVM backends (`LINUX_X86_64`, `LINUX_AARCH64`, `ANDROID_ARM64`, `ANDROID_X86_64`, `WIN_X86_64`, and Darwin `MACOS_X86_64`/`MACOS_ARM64`) and an adaptive two-layer WebAssembly JIT (`QJS_WASM_JIT=AUTO|ON|OFF`) over `WASM32_TURBO` and `WASM32 PORTABLE`, targeting three interpreter costs:

1. Per-opcode indirect branch dispatch (`ldrb + ldrsw + add + br` / `jmp *table`);
2. Dynamic bytecode operand fetch/decode and `pc` register increments;
3. Stack-machine `[sp]` memory traffic (`16 B` `JSValue` push/pop & repeated tag checks within basic blocks).

### 2.1 Why No AST Is Added

- QuickJS is a single-pass bytecode compiler (`quickjs.c` → `JSFunctionBytecode` + `compiler-plan.c` TDZ compaction). Introducing an AST would break the `96.29 KiB` (`98,600 B`) initial runtime+context heap invariant and sub-ms parse latency.
- Compiling directly from QuickJS bytecode keeps lexical scopes, captured `JSVarRef`s, TDZ, jump labels, and exception tables already lowered, while preserving 1:1 `pc` alignment for OSR, bailout, `pc2line`, debugger stepping, and IC indexing.

### 2.2 Shipping Architecture Over the Register-Frame ABI

- **Compilation Tiers**:
  - **x86-64 (`LINUX_X86_64` / `ANDROID_X86_64` / `MACOS_X86_64` / `WIN_X86_64`)**: Direct bytecode emitter with basic-block virtual operand stack, DFG-Lite / LBBV loop specialization, monomorphic/polymorphic property IC fast paths, inline closure/constructor/SRO optimizations, and SIMD-accelerated RegExp JIT (`RJIT`).
  - **AArch64 (`LINUX_AARCH64` / `ANDROID_ARM64` / `MACOS_ARM64`)**: Tier-1 fast baseline compiler + Tier-2 8-slot virtual register allocator (`x19`–`x28` / `d8`–`d15`, `BTI c` landing pads, `HWCAP_JSCVT` `FJCVTZS`, `FSQRT`) + NEON/SWAR `RJIT`.
  - **WebAssembly (`WASM32_TURBO` / `WASM32 PORTABLE`)**: Adaptive Layer-1 compact IR + Layer-2 dynamic WebAssembly module emitter (`WJIT`).
- **TVM-Linked Governance & Strict `W^X`**:
  - Under default `QJS_BASELINE_JIT=AUTO`, `TJIT` + `RJIT` follow native TVM (enabled whenever a supported native TVM backend is active, and disabled automatically when TVM is off at build time or runtime via `QJSTurboOptions.frame_backend = QJS_TURBO_OFF` / `QJS_DISABLE_INTERP_FRAME=1`). Pass `qjs --no-jit`, `opts.flags = QJS_TURBO_OPT_JIT_OFF` (process-wide via `QJS_SetTurboDefaults()` or per-runtime via `JS_SetRuntimeTurboOptions()`), or `QJS_BASELINE_JIT=0` / `QJS_WASM_JIT=0` to stay on the active Tier-0 TVM / `WASM32_TURBO` interpreter with **zero JIT and `0 RWX`** (observable via `QJS_GetTurboInfo(rt, &info)` fields `jit_compiled` and `jit_enabled`). `QJS_BASELINE_JIT=OFF`, iOS/tvOS/visionOS, and `PORTABLE` remain strictly **Zero JIT / `0 RWX`**.
  - Per-`JSFunctionBytecode` hotness counters keep cold startup code at `0 B` JIT memory, while bounded per-`JSRuntime` code arenas enforce strict `W^X` (`PROT_READ|PROT_WRITE` during emit → `PROT_READ|PROT_EXEC` on publish, Win32 `VirtualAlloc(MEM_COMMIT, PAGE_READWRITE)` → `VirtualProtect(PAGE_EXECUTE_READ)`, or Darwin `MAP_JIT` APRR; never simultaneous `RWX`) with graceful SELinux `EACCES`/`EPERM` and Windows ACG `ERROR_ACCESS_DENIED` fallback to Tier-0.
- **Verification**:
  - Architecture boundary DAG checks (`test_arch_boundaries.py`), `W^X` `/proc/self/maps` enforcement tests, unit/fuzz-differential/GC-stress suites (`tjit-test-unit` at `T=16` & `T=1`, `tjit-test-fuzz-diff`, `tjit-test-jit-gcstress`), debugger overlay parity, and full `82,220`-case Test262 parity.
