# QuickJS-Turbo Production Operations & Security Guide

Concise checklist for teams embedding QuickJS-Turbo in multi-tenant services, AI/plugin sandboxes, mobile apps, or WebAssembly workers.

---

## 1. Threading & Multi-Tenant Hard-Quota Baseline

- **One `JSRuntime` per OS thread**: Like upstream QuickJS-NG, a `JSRuntime` (and all `JSContext`s created from it) must only be accessed by one thread at a time. Run independent `JSRuntime` instances across threads freely — all per-runtime variable-size hot caches live in `JSRuntime->fast_cache_slots[8]` and are allocated through the runtime's `JSMallocFunctions` allocator (verified under 32 KiB hard caps, ASan/LSan/UBSan, and TSan). Small fixed-size auxiliary caches (`~416 B` of `_Thread_local` validation stamps/slots for `for..in`, `Array.slice`, `Date`, and empty `RegExp.replace`, plus a `24 KiB` static `.bss` RegExp compile cache in `qjs_lre_compile_cached` that is automatically bypassed whenever `JS_SetMemoryLimit(rt, limit)` is non-zero) do not dynamically allocate outside `JSMallocFunctions`; when `JS_SetMemoryLimit` is enabled, RegExp compilation never shares or reads the process-level `.bss` cache across runtimes.
- **Always enforce three hard limits for untrusted JS**:

```c
#include "quickjs.h"
#include "quickjs-turbo.h"

JSRuntime *rt = JS_NewRuntime();
JS_SetMemoryLimit(rt, 32 * 1024 * 1024);     /* Hard heap cap (includes IC & fast caches) */
JS_SetMaxStackSize(rt, 512 * 1024);          /* Linear C/VM stack guard */
JS_SetInterruptHandler(rt, my_timeout_cb, &deadline);
```

- **High-density / idle worker reclamation**: Call `JS_PurgePropertyIC(rt)` (or configure `QJS_SetTurboDefaults()` with `own_bytecode_tail = QJS_TURBO_OFF` and `property_ic_warmup = 16`) to minimize per-worker memory across hundreds of concurrent runtimes.
- **Custom allocators (`JS_NewRuntime2`, e.g., `snmalloc`, `mimalloc`, `jemalloc`)**: By default, `QJSFastValuePools`, warm empty-arena retention, and pre-sized string/array/JSON buffers are enabled for `JS_NewRuntime()` and left off for `JS_NewRuntime2()` so strict OOM/accounting harnesses stay deterministic. Production embedders using a custom allocator can opt in via `QJS_SetTurboDefaults()` or `JS_SetRuntimeTurboOptions()` with `opts.flags = QJS_TURBO_OPT_FAST_POOLS_ON` (glibc `malloc_trim(0)` remains strictly gated on the default libc allocator and is never invoked on custom allocators).
- **Dynamic code-generation lock & hard-unwind hygiene**: For untrusted JS sandboxes that prohibit runtime code generation, call `QJS_SetAllowDynamicCode(ctx, false)` and verify `!QJS_GetAllowDynamicCode(ctx)` (e.g., `if (QJS_GetAllowDynamicCode(ctx)) abort();` — disabling dynamic code requires `QJS_ENABLE_TURBO_CORE_OVERLAY=ON`, the default; under `QJS_TURBO_NO_CORE_OVERLAY`, `QJS_SetAllowDynamicCode(ctx, false)` throws an `InternalError` and leaves `QJS_GetAllowDynamicCode(ctx) == true`) to reject `eval`, `Function`, and async/generator constructors with `EvalError`. After catching an OOM/interrupt unwind from `JS_Eval` or `JS_Call`, inspect `JS_IsHardUnwindActive(rt)` / clear via `JS_ConsumeHardUnwindException(ctx, &diag)` before reusing the runtime.

---

## 2. Hardened Production Build Checklist

| Setting | Production Recommendation | Notes |
|---|---|---|
| **Backend** | `-DQJS_FRAME_BACKEND=AUTO` (with `-S vm`) | Automatically selects native zero-JIT AOT assembly (`LINUX_X86_64`, `LINUX_AARCH64`, `WIN_X86_64`, `MACOS_ARM64`, `MACOS_X86_64`, `ANDROID_ARM64`, `WASM32_TURBO`) or safe `PORTABLE` fallback. |
| **Debugger / CDP** | `-DQJS_DEBUGGER=OFF` (default) | Mandatory for untrusted production workloads: zero debugger overhead, byte-identical core (`OFF_CORE_SHA256`), no TCP/CDP surface. Enable `-DQJS_DEBUGGER=ON` only in staging/dev builds or host-bridged debug sessions. |
| **Memory Protection** | Zero JIT, `0 RWX`, NX stack, PIE/PIC | Native backends ship with full DWARF CFI / Win64 SEH unwind tables and Linux CET-IBT (`endbr64`). |
| **Linux Distro & `.so` Portability** | `manylinux_2_28` (`glibc <= 2.28`), `-fPIC`, standalone `musl` SDKs | Linux static SDKs are built with `-DCMAKE_POSITION_INDEPENDENT_CODE=ON` and CI-verified via `dlopen()` `.so` linking (`0 TEXTREL`, `0 STATIC_TLS`) and `vm/ci/verify_elf_sdk.py`. |
| **Windows Static CRT** | `-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` | Links cleanly against `KERNEL32.dll` only (CI-enforced PE import gate). |
| **Offline / Python-Free Builds** | `-DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=<sdk>/share/quickjs-turbo/pregen` | Every Release SDK ships pre-generated native/WASM sources so airgapped CI needs zero Python. |
| **Non-CMake Consumers** | `pkg-config --cflags --libs quickjs-turbo` | Installed at `<prefix>/<libdir>/pkgconfig/quickjs-turbo.pc` alongside `quickjs-turboConfig.cmake` (static SDKs include platform link libs directly in `Libs:`; `--static` also works). Builds with `-DQJS_DEBUGGER=ON` also emit `-DQJS_DEBUGGER` / `-lpthread` and install `quickjs-turbo-cdp.pc`. |

---

## 3. Zero-Recompile Production Escape Hatches

If an unforeseen edge case appears in production, you can disable individual Turbo tiers via environment variables **without rebuilding or redeploying**:

| Environment Variable | Effect |
|---|---|
| `QJS_DISABLE_PROPERTY_IC=1` | Disables Property Inline Caches (falls back to upstream QuickJS property lookup). |
| `QJS_DISABLE_INTERP_FRAME=1` | Disables native ASM / `WASM32_TURBO` frame interpreter (falls back to portable C interpreter). |
| `QJS_DISABLE_INTERNAL_INTERP=1` | Disables internal register/bytecode dispatch shortcuts. |
| `QJS_DISABLE_OWN_BYTECODE_TAIL=1` | Disables per-function bytecode tail copy for lower idle RSS. |
| `QJS_DISABLE_FAST_VALUE_POOLS=1` | Disables fast value pools, warm empty-arena retention, and pre-sized string/array/JSON buffers even on `JS_NewRuntime()`. |
| `QJS_ENABLE_CUSTOM_ALLOC_FAST_POOLS=1` | Opts `JS_NewRuntime2()` custom allocators in to fast value pools without calling glibc `malloc_trim(0)`. |

---

## 4. Known Host & Platform Boundaries

- **WebAssembly (`WASM32_TURBO`) stack budget**:
  - `qjs_exe` links with `-Wl,-z,stack-size=2097152` (`2 MiB`, matching upstream root `CMakeLists.txt`) so `rt->stack_top > JS_DEFAULT_STACK_SIZE (1 MiB)` keeps QuickJS's linear-memory stack guard active (`+1 MiB` initial linear memory per WASI instance compared to a 1 MiB stack).
  - Under default `WASM32_TURBO`, hot calls run on the linear-memory 256 KiB arena (`0 $__stack_pointer` refs in `qjs_wasm_hot_loop`). When `QJS_DISABLE_PROPERTY_IC=1` or `QJS_DISABLE_INTERP_FRAME=1` forces recursive C calls, very shallow frames (e.g., <128 locals) can still exhaust Wasmtime's independent host call stack before QuickJS's linear-memory guard trips — the same upstream WASI limitation documented in `tests/wasi-stack-limit.js`.
- **WASI timezone**: WASI Preview 1 does not expose host tzdata; date-formatting workloads run in `UTC` unless your host supplies `TZ`.

---

## 5. Versioning, ABI & Bytecode Compatibility

- **Release scheme**: `v<upstream>-turbo.<N>` (e.g., `v0.18.0-turbo.3`). `<upstream>` pins the exact byte-identical QuickJS-NG release (`vm/cmake/QuickJSUpstreamPin.cmake`); `<N>` increments for Turbo releases on that upstream pin.
- **C ABI**: 100% drop-in compatible with unmodified upstream `quickjs.h`; Turbo tuning APIs are additive in `quickjs-turbo.h`.
- **Bytecode trust boundary**: Tracks QuickJS-NG v29 bytecode (`JS_WriteObject` / `JS_ReadObject`) and the unified lazy **QBC v2** (`QBC\0`) container (`QJS_WRITE_OBJ_LAZY` / `QJS_WriteLazyBytecode` / `QJS_WriteLazyBytecodeEntries` / `QJS_ReadLazyBytecode`; supports compiled classic scripts and non-capturing closures — `JS_TAG_MODULE` is rejected by `QJS_WriteLazyBytecode*` and transparently falls back to standard `.qbc` in `JS_WriteObject(..., QJS_WRITE_OBJ_LAZY)`). Buffers returned by `QJS_WriteLazyBytecode*` must be freed via `js_free(ctx, buf)` / `js_free_rt(rt, buf)`. **Only load precompiled bytecode produced by a trusted, integrity-verified writer matching the same engine build** — never deserialize untrusted or externally supplied bytecode directly. `JS_SetMemoryLimit`, `JS_SetMaxStackSize`, and `JS_SetInterruptHandler` bound runtime resource consumption only; they do **not** verify bytecode origin, authenticity, or integrity (matching upstream QuickJS-NG guidance). Both legacy v29 and QBC v2 bytecode decoding are additionally fuzzed under ASan+UBSan (`fuzz-continuous.yml`) as defense-in-depth.

---

## 6. Verifying Official Release Artifacts

Every GitHub Release publishes `SHA256SUMS.txt` and SLSA Build Provenance attestations:

```sh
# 1. Verify archive integrity
sha256sum -c SHA256SUMS.txt --ignore-missing

# 2. Verify GitHub SLSA Build Provenance (requires GitHub CLI `gh`)
gh attestation verify quickjs-turbo-v0.18.0-turbo.3-linux-x86_64-sdk.tar.gz \
  --repo rowanellis-113/quickjs-turbo
```
