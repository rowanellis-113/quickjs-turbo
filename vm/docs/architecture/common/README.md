# QuickJS-Turbo Documentation Index

Complete index of QuickJS-Turbo build guides, platform architecture documents, subsystem design notes, benchmarks, and engineering contracts under `vm/docs/`.

## 1. Getting Started & Integration

| Document | Summary |
| --- | --- |
| [Release Guide](../../../../docs/docs/quickjs-turbo.md) | Release overview (`v0.18.0-turbo.3`), runtime highlights, SDK links, and cross-platform summary |
| [Build & Embed Guide](BUILDING.md) | Prerequisites, per-platform build commands, `quickjs-turbo::qjs` embedding, `quickjs-turbo.h`, offline `QJS_USE_PREGEN_ASM`, and Test262 |
| [Chrome DevTools / CDP Inspector](CDP-DEBUGGING.md) | Attach Chrome DevTools to `qjs --inspect-brk`, debug TypeScript/SourceMaps, CPU profiles, heap snapshots, and embedder CDP APIs |
| [Apple CMake Integration](APPLE-CMAKE.md) | macOS, iOS, iPadOS, tvOS, and visionOS native Mach-O VM integration and XCFramework builds |
| [Android NDK Guide](ANDROID-NDK.md) | Gradle/CMake integration, `ANDROID_ARM64` (`arm64-v8a`), `PORTABLE` fallback ABIs, 16 KB ELF page alignment, and offline pregen |
| [WebAssembly (`WASM32_TURBO`)](../wasm/WASM32-TURBO.md) | Hot-Core Split-Loop + 256 KiB arena architecture, WASI / Emscripten builds, compile-time `PORTABLE` downgrade, and dual-runtime benchmarks |
| [Upstream QuickJS-NG Manual](../../../../docs/docs/intro.md) | Upstream QuickJS-NG `0.18.0` C API, CLI, and standard library documentation |

## 2. Core Architecture & Internals

| Document | Summary |
| --- | --- |
| [Optimizations](OPTIMIZATIONS.md) | Cross-architecture optimization components, fast-path matrix, runtime controls, and boundaries |
| [Hybrid GC & Memory](HYBRID-GC.md) | Hybrid Reference Counting, generational partial cycle GC, opt-in GUI frame-budget scheduler, synchronous Fast RC, and ablation controls |
| [ABI & Proposed Baseline JIT](ABI-AND-BASELINE-JIT.md) | Shipping public/internal register-frame ABI contracts and optional bytecode-driven Baseline JIT roadmap |
| [Directory Layout](DIRECTORY-LAYOUT.md) | Owned sources, generators, backends, CMake modules, and test layout under `vm/` |

## 3. Shared Subsystem Notes (`subsystems/`)

| Document | Summary |
| --- | --- |
| [Array Sort](subsystems/ARRAY-SORT.md) | Default primitive-string 257-bucket MSD radix sorter and safety bounds |
| [Async Generators](subsystems/ASYNC-GENERATORS.md) | Async-generator output-Promise capability elision and ablation controls |
| [Compiler Plan](subsystems/COMPILER-PLAN.md) | Bounded lexical TDZ must-initialized analysis and private projection |
| [Coroutines](subsystems/COROUTINES.md) | Persistent coroutine resume segments (`JS_CVMRunFastSegment`) on `WIN_X86_64` |
| [RegExp Flags](subsystems/REGEXP.md) | Guarded RegExp flags batching and upstream upgrade checklist |
| [Symbol Conditions](subsystems/SYMBOL-CONDITIONS.md) | Resolved Symbol condition folding and presence controls |

## 4. Platform Backends

### x86-64 (`x86/`)

- **[Windows x86-64 (`WIN_X86_64`)](../x86/win64/WIN-X86-64.md)** — Unified source-level native ASM VM (`MSVC` / `clang-cl` / `MinGW`), Win64 SEH unwind, `/MT` `KERNEL32.dll`-only PE verification, and benchmarks.
- **[macOS x86-64 (`MACOS_X86_64`)](../x86/macos/MACOS-X86-64.md)** — Mach-O ASM VM adapter (`adapt_macho.py`), Apple Clang `indirectbr` spill mitigation, full DWARF CFI unwind, and Intel Mac benchmarks.
- **[Linux x86-64 Port Scope](../x86/linux/LINUX-PORT.md)** & **[Linux Release Qualification](../x86/linux/LINUX-RELEASE.md)** — Native port scope, six completion gates, and Linux qualification history.
- **Internal x86-64 references**: [Final Review](../x86/linux/LINUX-FINAL-REVIEW.md), [Mechanism Coverage](../x86/linux/LINUX-MECHANISM-COVERAGE.md) ([JSON](../x86/linux/LINUX-MECHANISMS.json)), and 29 per-worker ABI notes in `../x86/linux/workers/LINUX-*.md`.

### ARM64 (`arm64/`)

- **[macOS ARM64 (`MACOS_ARM64`)](../arm64/MACOS-ARM64-RELEASE.md)** — Apple Silicon native Mach-O AArch64 VM, pregen bundle verification, and M1 benchmarks.
- **[Linux ARM64 Release](../arm64/LINUX-AARCH64-RELEASE.md)** & **[Hardware Notes](../arm64/LINUX-AARCH64-HARDWARE.md)** — Graviton2 measurements, native AArch64 VM design, and dated CI qualification.
- **[Android NDK (`ANDROID_ARM64`)](ANDROID-NDK.md)** — Bionic `arm64-v8a` native ASM VM and multi-ABI Gradle/CMake integration.
- **Internal ARM64 references**: [Portable C Bring-up](../arm64/LINUX-AARCH64.md), [Mechanism Inventory](../arm64/LINUX-AARCH64-MECHANISMS.json), and 27 per-worker ABI notes in `../arm64/workers/LINUX-AARCH64-*.md`.

### WebAssembly (`wasm/`)

- **[WebAssembly `wasm32` (`WASM32_TURBO`)](../wasm/WASM32-TURBO.md)** — Zero-shadow-stack Hot-Core Split-Loop, 256 KiB BSS In-Loop Arena, zero-flag V8 TurboFan OSR, and compile-time `PORTABLE` downgrade.

## 5. Benchmarks, Quality & Engineering Policy

| Document | Summary |
| --- | --- |
| [turbo.4 candidate measurements](../../benchmarks/turbo.4/BENCHMARK-turbo.4.md) | Eight platforms, [measurement checks](../../benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) and same-host comparisons with turbo.3. |
| [`v0.18.0-turbo.3` Benchmarks](../../benchmarks/turbo.3/BENCHMARK-turbo.3.md) | Eight-platform release benchmarks, `nsh_jscall` C-to-JS root-call suite, Real-World 100 npm, Node `--jitless` / Bellard comparisons, and raw receipts |
| [`v0.18.0-turbo.3` Audit Summary](../../benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md) | Release verification matrix and pre-release audit closures (links to historical `turbo.13` / `turbo.12` rounds) |
| [Product Baseline](PRODUCT-BASELINE.md) | Current release figures, compiler-memory baseline, SDK release links, and historical qualification ledger |
| [Optimization Fuzzing & Tests](OPTIMIZATION-TESTS.md) | Seeded cross-backend differential optimization fuzzing, ASM label tracing, and C coverage methodology |
| [Formatting & Source Contracts](FORMAT.md) | Pinned formatters (`clang-format`, Ruff, `cmakelang`, Prettier, `shfmt`, PowerShell, Meson) and frozen input rules |
| [Engineering Policy](../../../AGENTS.md) | Upstream pin invariants, architecture DAG rules, qualification requirements, and review standards |
| [Security Policy](../../../../SECURITY.md) | Vulnerability reporting and security boundaries |
