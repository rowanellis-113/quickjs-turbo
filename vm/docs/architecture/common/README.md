# QuickJS-Turbo documentation

Build instructions, ABI contracts and measurements for the backends under `vm/docs/architecture/`.

## 1. Getting Started & Integration

| Document | Summary |
| --- | --- |
| [Release Guide](../../../../docs/docs/quickjs-turbo.md) | SDKs, runtime APIs and migration to `v0.18.0-turbo.6` |
| [Build & Embed Guide](BUILDING.md) | Platform builds, `quickjs-turbo::qjs`, `quickjs-turbo.h`, `QJS_USE_PREGEN_ASM` and Test262 |
| [Chrome DevTools / CDP Inspector](CDP-DEBUGGING.md) | `qjs --inspect-brk`, source maps, CPU profiles, heap snapshots and the CDP API |
| [Apple CMake Integration](APPLE-CMAKE.md) | Mach-O builds and XCFrameworks for macOS, iOS, iPadOS, tvOS and visionOS |
| [Android NDK Guide](ANDROID-NDK.md) | Gradle/CMake, `ANDROID_ARM64` (`arm64-v8a`), `ANDROID_X86_64` (`x86_64`), `PORTABLE` ABIs, 16 KiB ELF alignment and offline builds |
| [WebAssembly (`WASM32_TURBO`)](../wasm/WASM32-TURBO.md) | WASI and Emscripten builds, split dispatch loop, 256 KiB arena and `PORTABLE` fallback |
| [Upstream QuickJS-NG Manual](../../../../docs/docs/intro.md) | QuickJS-NG `0.18.0` C API, CLI and standard library |

## 2. Core Architecture & Internals

| Document | Summary |
| --- | --- |
| [Optimizations](OPTIMIZATIONS.md) | Fast paths, eligibility checks and runtime switches by backend |
| [Hybrid GC & Memory](HYBRID-GC.md) | Reference counting, cycle collection, frame budgets and ablation controls |
| [ABI & Baseline JIT](ABI-AND-BASELINE-JIT.md) | Public C ABI, internal register layout, three-tier Baseline JIT (`TJIT+RJIT`), and adaptive `WASM-JIT` |
| [Directory Layout](DIRECTORY-LAYOUT.md) | Sources, generators, CMake files and tests under `vm/` |

## 3. Shared Subsystem Notes (`subsystems/`)

| Document | Summary |
| --- | --- |
| [Array Sort](subsystems/ARRAY-SORT.md) | Default primitive-string 257-bucket MSD radix sorter and safety bounds |
| [Async Generators](subsystems/ASYNC-GENERATORS.md) | Async-generator output-Promise capability elision and ablation controls |
| [Compiler Plan](subsystems/COMPILER-PLAN.md) | How the compiler checks lexical initialization before removing TDZ checks |
| [Coroutines](subsystems/COROUTINES.md) | Persistent coroutine resume segments (`JS_CVMRunFastSegment`) on `WIN_X86_64` |
| [RegExp Flags](subsystems/REGEXP.md) | Guarded RegExp flags batching and upstream upgrade checklist |
| [Symbol Conditions](subsystems/SYMBOL-CONDITIONS.md) | Resolved Symbol condition folding and presence controls |

## 4. Platform Backends

### x86-64 (`x86/`)

- [Windows x86-64 (`WIN_X86_64`)](../x86/win64/WIN-X86-64.md) · `MSVC`, `clang-cl`, `MinGW`, SEH and the `KERNEL32.dll`-only `/MT` import check.
- [macOS x86-64 (`MACOS_X86_64`)](../x86/macos/MACOS-X86-64.md) · `adapt_macho.py`, Clang `indirectbr` spills, DWARF CFI and Intel Mac results.
- [Linux x86-64 Port Scope](../x86/linux/LINUX-PORT.md) & [Linux Release Qualification](../x86/linux/LINUX-RELEASE.md) · Six porting checks and qualification history.
- Internal x86-64 references · [Final Review](../x86/linux/LINUX-FINAL-REVIEW.md), [Mechanism Coverage](../x86/linux/LINUX-MECHANISM-COVERAGE.md) ([JSON](../x86/linux/LINUX-MECHANISMS.json)), and 29 per-worker ABI notes in `../x86/linux/workers/LINUX-*.md`.

### ARM64 (`arm64/`)

- [macOS ARM64 (`MACOS_ARM64`)](../arm64/MACOS-ARM64-RELEASE.md) · Mach-O, generated assembly checks and M1 results.
- [Linux ARM64 Release](../arm64/LINUX-AARCH64-RELEASE.md) & [Hardware Notes](../arm64/LINUX-AARCH64-HARDWARE.md) · AArch64 dispatch, Graviton2 results and CI history.
- [Android NDK (`ANDROID_ARM64`, `ANDROID_X86_64`)](ANDROID-NDK.md) · Bionic `arm64-v8a` / `x86_64` native ASM VMs + default-on `TJIT+RJIT` and multi-ABI Gradle/CMake builds.
- Internal ARM64 references · [Portable C Bring-up](../arm64/LINUX-AARCH64.md), [Mechanism Inventory](../arm64/LINUX-AARCH64-MECHANISMS.json), and 27 per-worker ABI notes in `../arm64/workers/LINUX-AARCH64-*.md`.

### WebAssembly (`wasm/`)

- [WebAssembly `wasm32` (`WASM32_TURBO`)](../wasm/WASM32-TURBO.md) · The interpreter keeps a 256 KiB arena in BSS, avoids shadow-stack traffic in the hot loop and supports `PORTABLE` builds.

## 5. Benchmarks, Quality & Engineering Policy

| Document | Summary |
| --- | --- |
| [v0.18.0-turbo.6 benchmarks](../../benchmarks/turbo.6/BENCHMARK-turbo.6.md) | Default execution vs runtime opt-out, stock NG, C → JS calls and reproducibility |
| [v0.18.0-turbo.5 benchmarks](../../benchmarks/turbo.5/BENCHMARK-turbo.5.md) | Previous release execution-mode comparison and PR #64 development builds |
| [v0.18.0-turbo.4 benchmarks](../../benchmarks/turbo.4/BENCHMARK-turbo.4.md) | Eight platforms, [measurement checks](../../benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) and same-host comparisons with turbo.3. |
| [`v0.18.0-turbo.3` benchmark archive](../../benchmarks/turbo.3/BENCHMARK-turbo.3.md) | `nsh_jscall`, npm100, Node `--jitless`, Bellard and raw measurements for eight targets |
| [`v0.18.0-turbo.3` audit archive](../../benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md) | Release checks and earlier audit results for `turbo.13` and `turbo.12` |
| [Product Baseline](PRODUCT-BASELINE.md) | SDK links, compiler heap and dated Linux results |
| [Optimization Fuzzing & Tests](OPTIMIZATION-TESTS.md) | Seeded differential tests, assembly label tracing and C coverage |
| [Formatting & Source Contracts](FORMAT.md) | Pinned formatters (`clang-format`, Ruff, `cmakelang`, Prettier, `shfmt`, PowerShell, Meson) and frozen input rules |
| [Engineering Policy](../../../AGENTS.md) | Upstream pins, architecture dependencies, qualification and review |
| [Security Policy](../../../../SECURITY.md) | Vulnerability reporting and security boundaries |
