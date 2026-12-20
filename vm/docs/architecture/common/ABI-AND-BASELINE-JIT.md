# QuickJS-Turbo ABI Contract & Proposed Baseline JIT Architecture

> **`v0.18.0-turbo.4` on QuickJS-NG `0.18.0`**
>
> QuickJS-Turbo uses ahead-of-time assembly on native backends (`LINUX_X86_64`, `LINUX_AARCH64`, `ANDROID_ARM64`, `ANDROID_X86_64`, `WIN_X86_64`, `MACOS_X86_64`, `MACOS_ARM64`), a Hot-Core Split-Loop C/Wasm backend (`WASM32_TURBO`), and a C interpreter on `PORTABLE`. Native TVM backends (`LINUX_X86_64`, `LINUX_AARCH64`, `ANDROID_ARM64`, `ANDROID_X86_64`, and Darwin `MACOS_X86_64`/`MACOS_ARM64`) optionally layer the TVM-linked three-tier Baseline JIT (`QJS_BASELINE_JIT=AUTO|ON|OFF`, strict W^X / Darwin `MAP_JIT` APRR), while `QJS_BASELINE_JIT=OFF`, iOS/tvOS/visionOS, `WIN_X86_64`, and `PORTABLE` execute bytecode with **zero JIT and `0 RWX`**. Section 1 describes the shipping ABI. Section 2 describes the Baseline JIT architecture.

## 1. Two-Layer ABI Contract (Shipping Production Invariant)

QuickJS-Turbo enforces a strict separation between the public embedder ABI and the internal register-frame execution ABI.

### 1.1 Public C ABI and Bytecode Interchange

- Upstream QuickJS-NG `0.18.0` (`quickjs.h`, `quickjs-libc.h`, `BC_VERSION 29`) remains byte-for-byte unmodified at the repository root.
- Public struct sizes and the 16-byte `JSValue` representation (tag offset `8`) are unchanged.
- RegExp literals with up to 254 explicit capture groups retain the existing `v29` encoding. The extended representation for 255–65,535 groups requires an updated reader.
- With `QJS_REALM_ISOLATION` enabled (the default), Promise reactions use the handler Realm, and `JS_NewCFunctionData` callbacks use their creation context. The `OFF` setting retains the previous caller-context behavior.
- The [seven Test262 configurations](BUILDING.md#full-test262-verification) each ran 82,220 cases with 39 known failures and one passing case on the upstream failure list. No failures changed from `turbo.3`. The earlier `txiki.js v26.11.0` host check (`5133e8a`) is recorded in [PRODUCT-BASELINE.md](PRODUCT-BASELINE.md).
- All Turbo-specific controls and embedder helpers (`quickjs-turbo.h`: `QJS_TurboOptionsInit`, `QJS_SetTurboDefaults`, `QJS_GetTurboDefaults`, `JS_SetRuntimeTurboOptions`, `JS_PurgePropertyIC`, `QJS_GetTurboInfo`, `QJS_GetDateValue`, `QJS_NewArrayBufferAlias`, `JS_IsHardUnwindActive`, `JS_ConsumeHardUnwindException`, `QJS_GCSchedulerConfigInit`, `QJS_SetGCScheduler`, `QJS_SetGCFrameMode`, `QJS_RunGCIdle`, `JS_WRITE_OBJ_SOURCE_OFFSETS`, `JS_WRITE_OBJ_INLINE_PC2LINE`, `QJS_SetImmutableSource`, `QJS_SetAllowDynamicCode`, `QJS_GetAllowDynamicCode`, `QJS_GetErrorSourceLocation`, `QJS_WRITE_OBJ_LAZY`, `QJS_WriteLazyBytecode`, `QJS_WriteLazyBytecodeEntries`, `QJS_ReadLazyBytecode`, `QJS_RetainLazyImage`, `QJS_ReleaseLazyImage`, `QJS_NewLazyClosure`, `QJS_GetLazyBytecodeStats`, `QJS_BeginStartupGCWindow`, `QJS_EndStartupGCWindow`) are strictly additive.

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

## 2. Proposed Optional Bytecode-Driven Baseline JIT (Future Roadmap)

Symbol-level hardware sampling (`perf` on AWS Graviton2 Neoverse-N1 and Linux x86-64) records `53%–98%` of self-samples inside `JS_FrameInterp` across compute and object workloads (`crypto`, `richards`, `delta-blue`, `acorn-wtb`, `Babylon`). While symbol-level sampling alone does not separate removable dispatch/decode overhead from intrinsic object/arithmetic work, an optional Baseline JIT tier is designed to directly target three interpreter costs:

1. Per-opcode indirect branch dispatch (`ldrb + ldrsw + add + br` / `jmp *table`);
2. Dynamic bytecode operand fetch/decode and `pc` register increments;
3. Stack-machine `[sp]` memory traffic (`16 B` `JSValue` push/pop & repeated tag checks within basic blocks).

### 2.1 Why No AST Would Be Added

- QuickJS is a single-pass bytecode compiler (`quickjs.c` → `JSFunctionBytecode` + `compiler-plan.c` TDZ compaction). Introducing an AST would break the `96.29 KiB` (`98,600 B`) initial runtime+context heap invariant and sub-ms parse latency.
- Industry Baseline JITs (V8 Sparkplug, JSC Baseline, SpiderMonkey Baseline, CPython Copy-and-Patch) compile directly from bytecode: lexical scopes, captured `JSVarRef`s, TDZ, jump labels, and exception tables are already lowered, and OSR / bailout / `pc2line` / IC indexing all require 1:1 `pc` alignment.

### 2.2 Proposed Architecture Over the Existing Register-Frame ABI

- **Proposed Compilation Backend**: Offline-verified Copy-and-Patch machine-code stencils (reusing the `vm/tools/{x86,arm64}` build/verify pipeline) paired with a **1-pass basic-block virtual operand stack** (2–4 register TOS cache + local tag tracking using the existing `boundaries` bitmap to detect block merges).
- **Proposed Zero-Bridge ABI Sharing**:
  - JIT frames would reuse the exact `JSFrame` arena and callee-saved register contract of `JS_FrameInterp` so `JIT ↔ Interpreter` calls need no adapter frame.
  - Fast paths would free `pc` (`x20`) and `dispatch_table` (`x25`); cold bailout stubs would materialize the compile-time constant `pc` and jump into existing Clean/Dirty slow paths and C helpers.
- **Proposed Direct-Baked Property ICs & Monomorphic Calls**:
  - Per-site IC slot pointers would be encoded PC/RIP-relatively inside JIT code, falling back to `fast-get-field.inc` on miss.
  - Guarded monomorphic `OP_call` / self-recursion direct branches.
- **Proposed Hotness Tier-Up, Loop OSR & Strict `W^X` Governance**:
  - Default production mode remains **Zero JIT / `0 RWX`** (opt-in via compile and runtime switches so iOS, consoles, and `no-WX` sandboxes stay unaffected).
  - Per-`JSFunctionBytecode` hotness counter (entry + backedge, e.g. threshold 64–128) keeps cold scripts and startup code at `0 B` JIT memory.
  - Per-function `{pc_offset -> native_loop_entry}` table would support Loop OSR from the interpreter on long first-run loops.
  - Bounded per-`JSRuntime` Code Arena (e.g. 8 MiB cap) would enforce strict `W^X` (`PROT_READ|PROT_WRITE` during emit → `PROT_READ|PROT_EXEC` on publish; never simultaneous `RWX`), embed no untracked `JSObject*` GC roots (compatible with `hybrid-gc.inc`), and safely evict cold blocks under memory pressure.

### 2.3 Phased Validation & Stopping Criteria

- **Phase 0** (Single-Arch PoC, ~35–45 core arithmetic/local/branch opcodes + OSR):
  Compile time `< 100 µs/fn`; must achieve `>= 1.35×` on compute/branch loops (`crypto`, `navier-stokes`, `bitops`) before expanding opcode coverage.
- **Phase 1** (Direct-Baked Property ICs + Fast Dense/TypedArray + Monomorphic Call):
  Target `>= 30%–60%` V8-v7 uplift and `>= 20%` JetStream-17 body reduction with `<= 1%` cold/first-iteration regression.
- **Phase 2** (Dual-Arch `LINUX_X86_64` + `LINUX_AARCH64` Alignment & Hardening):
  Architecture DAG check (`test_arch_boundaries.py`), `.eh_frame` / `perf.map` registration, OOM/eviction stress, `96.29 KiB` cold-heap parity, and full `82,220`-case Test262 (`0` new regressions under forced `threshold=1` + eviction).
