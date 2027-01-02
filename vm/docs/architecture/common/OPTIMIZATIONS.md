# Integrated Optimization Components

Use [BUILDING.md](BUILDING.md) to build the product configuration on the pinned QuickJS-NG `0.18.0` (`d7215b0ad3`) public API. Sources are organized strictly under `vm/{src,asm,tools,cmake,tests}/{common,arm64,x86,wasm}`. See [ABI-AND-BASELINE-JIT.md](ABI-AND-BASELINE-JIT.md) for the shipping register-frame ABI contracts, three-tier Baseline JIT (`TJIT+RJIT`), and adaptive `WASM-JIT`.

## Component Map

| Component | Main Owner / Documentation |
| --- | --- |
| Call frames and dispatch | `src/common/call/{fast-root-leaf,core-spread-call}.inc`, `src/x86/win64/`, `tools/x86/{linux,macos,win64}/`, `asm/{x86,arm64}/` |
| Native CVM coroutine executors | `tools/x86/common/codegen/cvm_fast_native.py` (Linux CET-IBT `endbr64`, macOS full DWARF CFI, Win64 SEH), `tools/arm64/workers/cvm_fast_arm64.py`; [COROUTINES.md](subsystems/COROUTINES.md) |
| Tier-5 VA constructor compiler | `src/common/kernel/fast-construct.inc` (`LINUX_X86_64`, `MACOS_X86_64`, `ANDROID_X86_64`, `WIN_X86_64`, `LINUX_AARCH64`, `MACOS_ARM64`, `ANDROID_ARM64`) |
| Three-tier Baseline JIT & RegExp JIT | `src/common/jit/{tjit_*,rjit.inc}`, `src/arm64/common/jit/`, `src/x86/common/jit/` (default-ON `QJS_BASELINE_JIT=AUTO` across all 7 native TVM targets; compiled out on iOS/iPadOS/tvOS/watchOS/visionOS/Mac Catalyst); [ABI-AND-BASELINE-JIT.md](ABI-AND-BASELINE-JIT.md) |
| Property get/set and method caches | `src/common/property/{property-ic,property-ic-getter,string-key-lookup}.inc` (5–16 way native PIC + runtime MSC, tagged warmup, `JS_PurgePropertyIC`) |
| Native slow-opcode fast paths | `src/common/kernel/fast-slow-ops.inc` (`put_var`, `in`, `for_in_start/next`, `for_of_start/next`, `define_field`, `#private`/brand, `fclosure`/`fclosure8`, `delete`, `array_from`, `rest`/`append`/`apply`, dynamic string-key `get/put/define_array_el`) |
| Web framework & modern-JS fast paths | `src/common/internal/framework-fastpaths.inc` (shape-cached `JSON.stringify` + ISO-8601 `Date`, URI single-pass codecs, `parseInt`, ASCII case, `split`, `Object.assign`/spread shape-clone, `Object.keys`, `Reflect.apply`, `BoundFunction`, `Array.prototype.find`) |
| Runtime config, safety & diagnostics API | `quickjs-turbo.h`, `src/common/internal/turbo-config.{h,c}`, `turbo-runtime.inc` (`QJS_SetAllowDynamicCode`, `QJS_GetErrorSourceLocation`, `QJS_DefineLazyGlobal`, `JS_ConsumeHardUnwindException`, GUI GC scheduler, cold-start GC windows) |
| Unified QBC v2 lazy bytecode | `src/common/wire/lazy-qbc.inc`, `quickjs-turbo.h`, `tools/common/backports/qjsc_cli.py` (`QBC\0` v2 zero-copy `mmap`/`.rodata` container for scripts, closures, bundles & ES modules, `qjsc` default output with `--legacy-bytecode` fallback, `QJS_READ_OBJ_LAZY_METHODS`, `QJS_READ_OBJ_STATIC_BUF`, 8,192-atom prealloc cap, 1,024-atom paged cache, zero-copy `pc2line` + `col_num` parity, multi-entry `QJS_WriteLazyBytecodeEntries` / `QJS_NewLazyClosure`, bidirectional `JS_ReadObject` interop) |
| Chrome DevTools / CDP inspector | `quickjs-turbo-debug.h`, `src/common/{debug,cdp}/`, `quickjs-turbo::qjs-cdp-core` (serverless) / `quickjs-turbo::qjs-cdp` (built-in server), [CDP-DEBUGGING.md](CDP-DEBUGGING.md) (off by default; zero-compile overlay contract via `test_debugger_overlay_contract.py`) |
| Win64 source-level native ASM VM | `tools/x86/win64/`, `src/x86/win64/internal/win64-native-supplements.inc` (native PE TLS on MinGW); [WIN-X86-64.md](../x86/win64/WIN-X86-64.md) |
| macOS x86-64 Mach-O ASM VM | `tools/x86/macos/{adapt_macho,macho64,prepare-native,record-native}.py`; [MACOS-X86-64.md](../x86/macos/MACOS-X86-64.md) |
| macOS / iOS ARM64 Mach-O ASM VM | `tools/arm64/macos/`, `cmake/arm64/`; [APPLE-CMAKE.md](APPLE-CMAKE.md), [MACOS-ARM64-RELEASE.md](../arm64/MACOS-ARM64-RELEASE.md) |
| Android ARM64 & x86-64 NDK ASM VMs | `tools/arm64/android/`, `tools/x86/android/`, `ci/build_android_ndk.py`; [ANDROID-NDK.md](ANDROID-NDK.md) |
| WebAssembly `WASM32_TURBO` & `WASM-JIT` | `src/wasm/{wasm32-hot-ops,wasm32-runtime,wjit-*}.inc`, `tools/wasm/prepare_wasm32.py`, `cmake/wasm/PortableWjit.cmake` (default-ON `QJS_WASM_JIT=AUTO` dual-layer WJIT); [WASM32-TURBO.md](../wasm/WASM32-TURBO.md) |
| Pre-generated assembly bundles | `tools/common/export-pregen.py`, `cmake/common/Pregen.cmake` |
| Strings, slice, rope & JSArena append | `src/common/string/locale-compare.inc`, `src/common/kernel/slice-native.inc`, `src/common/linux/interpreter-string.inc`, `asm/arm64/common/register-string-append.inc` |
| Fast numeric `dtoa` / `atod` | `src/common/value/dtoa-fast.inc`, `tools/common/elf/json_workers.py` (`JS_FrameAtod`) |
| JSON parse/stringify | `src/common/json/`, `src/common/internal/framework-fastpaths.inc`, `tools/common/elf/json_workers.py` |
| RegExp and Unicode | `src/common/regexp/{exec,regexp-vm,test}.inc`, `libregexp.c` (zero-JIT range/sticky/greedy scan), `src/common/wire/`; [REGEXP.md](subsystems/REGEXP.md) |
| Arrays, splice & sort | `src/common/array/` (copy-grow splice, DataView, iterator-result shape); [ARRAY-SORT.md](subsystems/ARRAY-SORT.md) |
| Async generator & async output | `src/common/promise/` (zero-alloc ready await, pending-promise direct await); [ASYNC-GENERATORS.md](subsystems/ASYNC-GENERATORS.md) |
| Ordinary literal capacity reserve | `src/common/kernel/{ordinary-literal.c,literal-field-scan.h}`; [LINUX-AARCH64-LITERALS.md](../arm64/workers/LINUX-AARCH64-LITERALS.md) |
| Map/Set string-key fast paths | `src/common/value/map-string-keys.inc`, `tools/common/backports/keyed_async.py` |
| Compiler lexical planning | `src/common/bytecode/`; [COMPILER-PLAN.md](subsystems/COMPILER-PLAN.md) |
| Resolved Symbol conditions | [SYMBOL-CONDITIONS.md](subsystems/SYMBOL-CONDITIONS.md) |
| Memory, Hybrid RC & Shared Source | `src/common/memory/{hybrid-gc.{h,inc},shared-source.inc}` (AVL + O(G log M) GC shrink, multi-span immutable `.rodata` `QJS_SetImmutableSource`, inline `pc2line_buf` & `JSArrayIteratorData`, cold-start GC windows, 96B MinGW arena bucket, 64 KiB `malloc_trim` gate); [HYBRID-GC.md](HYBRID-GC.md) |

## Cross-Architecture Fast-Path Matrix

> `MACOS_X86_64` and `ANDROID_X86_64` adapt `LINUX_X86_64` (`adapt_macho.py` with DWARF CFI on macOS; `-fPIC` + 4-slot `%fs:0` TLS on Android); `MACOS_ARM64` and `ANDROID_ARM64` share the `LINUX_AARCH64` 161-opcode VM/CVM foundation with Darwin Mach-O / Bionic ELF adaptations. `WASM32_TURBO` uses a dedicated zero-shadow-stack Hot-Core Split-Loop C/Wasm backend + adaptive `WASM-JIT` (`QJS_WASM_JIT=AUTO`) + all `src/common/` overlays.

| Optimization | ARM64 (Linux / macOS / Android) | x86-64 (Linux / macOS / Android) | x86-64 (Win64) | WebAssembly (`WASM32_TURBO`) |
| --- | --- | --- | --- | --- |
| Native VM / CVM executor | `cvm_fast_arm64` (`161` ops) | `cvm_fast_native` (CET / DWARF / Bionic PIC) | `cvm_fast_native` (MSVC / MinGW) | Hot-Core Split-Loop + 256 KiB arena |
| Three-tier Baseline JIT / WJIT | `TJIT+RJIT` (`QJS_BASELINE_JIT=AUTO`; off on iOS/Catalyst) | `TJIT+RJIT` (`QJS_BASELINE_JIT=AUTO`) | `TJIT+RJIT` (`QJS_BASELINE_JIT=AUTO`) | Dual-layer `WASM-JIT` (`QJS_WASM_JIT=AUTO`) |
| Tier-5 VA constructor compiler | `fast-construct.inc` | `fast-construct.inc` | `fast-construct.inc` | `fast-construct.inc` (common C) |
| Fused cmp-branch / pre-dec loops | Native AArch64 ASM | Fused x86-64 ASM | Fused ASM (MinGW PE TLS) | Split-loop direct C dispatch |
| Hybrid RC & partial cycle GC | `common/memory` | `common/memory` | `common/memory` (+ large-heap tuning) | `common/memory` |
| Float32Array / Float64Array / DV | `tools/arm64` | `tools/x86/linux` | `eq_code` split + DataView | Common C |
| Flat Latin-1 relational compare | `eq_code` split | `eq_code` split | Shared C | Shared C |
| Epoch IC `instanceof` leaf | `instanceof-fast.inc` | `instanceof-fast.inc` | `instanceof-fast.inc` | `instanceof-fast.inc` |
| Fast `dtoa` / `atod` & JSON Date | `dtoa-fast` + `JS_FrameAtod` + shape-cached JSON | `dtoa-fast` + `JS_FrameAtod` + shape-cached JSON | `dtoa-fast` + shape-cached JSON | `dtoa-fast` + shape-cached JSON |
| Zero-JIT RegExp range/sticky/tail | `common/regexp` | `common/regexp` | `common/regexp` (+ owned replace/flags) | `common/regexp` |
| Native `String.prototype.slice` & `charCodeAt` | `slice-native.inc` + AArch64 leaf | `slice-native.inc` + pure-ASM `charCodeAt` / `Math.imul` | `slice-native.inc` + pure-ASM `charCodeAt` / `Math.imul` | Common C |
| `for..of` / `OP_in` / `OP_define_field` / `#private` / `OP_fclosure` | `fast-for-of-next.inc` + `fast-slow-ops.inc` (`__qjs_opt`) | `fast-for-of-next.inc` + `fast-slow-ops.inc` (`__qjs_opt`) | Win64 native + `fast-slow-ops.inc` | Common C |
| Unified QBC v2 lazy `mmap` bytecode & inline `pc2line` | `lazy-qbc.inc` + zero-copy `pc2line` | `lazy-qbc.inc` + zero-copy `pc2line` | `lazy-qbc.inc` + zero-copy `pc2line` | `lazy-qbc.inc` + zero-copy `pc2line` |
| Inline property storage & Property IC / MSC | `inline-*.{h,inc}` + `property-ic*` | `inline-*.{h,inc}` + `property-ic*` | `property-ic*` | `property-ic*` |
| Prototype `length` getter cache & plain-object indexed get | `length-cache.h` + `indexed_arm64.py` + `fast-root-leaf.inc` | `length-cache.h` + `property_family.py` / `indexed_ops.py` + `fast-root-leaf.inc` | `length-cache.h` (slot 5) + `prepare_win64_native.py` + `fast-root-leaf.inc` | `length-cache.h` + `wasm32-hot-ops.inc` |
| Ordinary literal capacity reserve | `ordinary-literal.c` | `ordinary-literal.c` | `ordinary-literal.c` (MinGW / MSVC) | `ordinary-literal.c` |
| Map/Set string-key hash & flatten | `map-string-keys.inc` | `map-string-keys.inc` | `map-string-keys.inc` | `map-string-keys.inc` |
| Zero-alloc ready & pending `await` | `async-output.inc` | `async-output.inc` | `async-output.inc` | `async-output.inc` |
| 256-bit / Curve25519 BigInt | `bigint-divrem-fast.inc` + `OP_push_bigint_i32` | `bigint-divrem-fast.inc` | `bigint-divrem-fast.inc` | `bigint-divrem-fast.inc` |

## Runtime Controls & Diagnostic Environment Switches

For production embedders, prefer the structured C API in [`vm/quickjs-turbo.h`](../../../quickjs-turbo.h) (`QJS_SetTurboDefaults()` / `JS_SetRuntimeTurboOptions()`), which uses explicit tri-state values (`QJS_TURBO_DEFAULT = -1`, `QJS_TURBO_OFF = 0`, `QJS_TURBO_ON = 1`) and rejects invalid negative warmup values (`property_ic_warmup < -1`).

The `QJS_DISABLE_*` environment variables below are **diagnostic/ablation switches with presence-based semantics (`getenv(name) != NULL`)**: setting any value (including `0`, `false`, or `""`) disables the corresponding optimization, and leaving the variable **unset** keeps it enabled. This intentionally differs from CLI debugger flags (`QJS_INSPECT*`), which parse truthy/falsy values (`0`/`false`/`""` = inactive).

| Environment Variable | Semantics | Purpose |
| --- | --- | --- |
| `QJS_BASELINE_JIT` | `0` / `1` (default `1` when built with `QJS_BASELINE_JIT=AUTO\|ON`) | Runtime toggle for native three-tier Baseline JIT + RegExp JIT (`QJS_BASELINE_JIT=0`, CLI `qjs --no-jit`, or C API `opts.flags = QJS_TURBO_OPT_JIT_OFF` keeps Tier-0 native ASM VM with zero `PROT_EXEC` / `RWX` allocation; `QJS_TURBO_OPT_JIT_*` takes precedence and is observable via `QJSTurboInfo.{jit_compiled,jit_enabled}`) |
| `QJS_WASM_JIT` | `0` / `1` (default `AUTO` when built with `QJS_WASM_JIT=AUTO\|ON`) | Runtime toggle for dual-layer adaptive `WASM-JIT` on `WASM32_TURBO` / `PORTABLE` Wasm32 (`AUTO` keeps standalone `WASM32_TURBO` on Tier-0 `qjs_wasm_hot_loop` until `QJS_WasmJitBindHost` activates L1→L2, enables L1 on `PORTABLE`, and honors explicit `QJS_WASM_JIT=1` / `0`; CLI `qjs --no-jit` and C API `QJS_TURBO_OPT_JIT_*` take precedence) |
| `QJS_PROPERTY_IC_WARMUP` | Unsigned decimal `0..2047` (default `0`; values `> 2047` clamp to `2047`; negative or non-numeric values fall back to `0`) | Number of executions before a Property IC site lazily allocates its slab entry (`QJS_SetTurboDefaults` / `JS_SetRuntimeTurboOptions` take precedence) |
| `QJS_DISABLE_PROPERTY_IC` | Presence disables | Disable Property IC lookup/learning and fall back to upstream property access |
| `QJS_DISABLE_HYBRID_GC` | Presence disables | Disable Hybrid GC allocation/reclaim fast paths |
| `QJS_DISABLE_OWN_BYTECODE_TAIL` | Presence disables | Disable `own_bytecode` tail allocation (PIC-only / minimal bytecode footprint) |
| `QJS_DISABLE_FRAME_BINDING_CELL` | Presence disables | Disable global/module binding-cell fast path (`JS_IC_DISABLE_BINDING_CELL`) |
| `QJS_DISABLE_STRAIGHTLINE_FILTER` | Presence disables | Disable cold-root straight-line closure/getter bypass (`FRAME_ROOT_SL_BIT`) in `fast-root-leaf.inc` |
| `QJS_DISABLE_FILE_LOAD_GROWTH` | Presence disables | Fall back to upstream `js_load_file` 8 KiB reallocation loop in `file-load.inc` |
| `QJS_DISABLE_FILE_LOAD_COMPACT` | Presence disables | Retain geometric spare capacity instead of compacting the loaded buffer in `file-load.inc` |
| `QJS_DISABLE_FAST_VALUE_POOLS` | Presence disables | Disable `QJSFastValuePools`, warm empty-arena retention, and pre-sized string/array/JSON buffers (even on `JS_NewRuntime()`; C API `QJS_TURBO_OPT_FAST_POOLS_*` takes precedence) |
| `QJS_ENABLE_CUSTOM_ALLOC_FAST_POOLS` | Presence enables | Opt in `JS_NewRuntime2()` custom allocators (e.g., `snmalloc`, `mimalloc`, `jemalloc`) to fast value pools without calling glibc `malloc_trim(0)` (prefer C API `opts.flags = QJS_TURBO_OPT_FAST_POOLS_ON`) |
| `QJS_DISABLE_INTERP_FRAME` / `QJS_DISABLE_REGISTER_INTERP` | Presence disables | Bypass native register-frame interpreter and run on the upstream QuickJS-NG C VM |

Component controls (`QJS_DISABLE_*`, `quickjs-turbo.h`) and automatic `PORTABLE` fallbacks support diagnostics, sanitizers, and high-density multi-tenant hosts.
