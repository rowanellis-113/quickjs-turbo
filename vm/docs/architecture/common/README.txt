Product documentation
=====================

1. Core guides, baselines & formatting
-------------------------------------
ANDROID-NDK.md: Android NDK build & Gradle/CMake integration (ANDROID_ARM64 native ASM VM on arm64-v8a, PORTABLE on other ABIs, 16 KB page alignment, offline pregen).
BUILDING.txt: configuration, native/portable builds, Test262, installation, and embedding.
CDP-DEBUGGING.md: connect Chrome DevTools to qjs, debug source, record CPU profiles, take heap snapshots, and embed the inspector.
DIRECTORY-LAYOUT.txt: owned sources, generators, backends, and test directories under vm/.
FORMAT.txt: pinned formatters (clang-format, Ruff, cmakelang, Prettier, shfmt, PSScriptAnalyzer, Meson) and frozen input rules.
../../benchmarks/turbo.9/BENCHMARK-turbo.9.md: four native release cohorts, whole-bundle compiler memory, Node --jitless and Bellard comparisons, per-workload tables, audit summary, and raw measurements.
PRODUCT-BASELINE.txt: turbo.9 figures, compiler-memory baseline, SDK release link and dated qualification records.
ABI-AND-BASELINE-JIT.txt: public/internal register-frame ABI contracts and optional bytecode-driven Baseline JIT design.
OPTIMIZATIONS.txt: integrated cross-architecture optimization components, controls, and boundaries.
OPTIMIZATION-TESTS.md: seeded cross-backend optimization fuzzing, ASM label tracing, and C coverage methodology.
HYBRID-GC.txt: Hybrid Reference Counting, generational partial cycle GC, synchronous Fast RC, and ablation controls.

2. Shared subsystem notes
-------------------------
subsystems/ARRAY-SORT.txt: default primitive-string MSD radix sorter and bounds.
subsystems/ASYNC-GENERATORS.txt: async-generator output-Promise capability elision and controls.
subsystems/COMPILER-PLAN.txt: bounded lexical TDZ planning and private projection.
subsystems/COROUTINES.txt: persistent coroutine resume segments on MSVC WIN_X86_64.
subsystems/REGEXP.txt: guarded RegExp flags batching and upgrade checklist.
subsystems/SYMBOL-CONDITIONS.txt: resolved Symbol condition folding and controls.

3. x86-64 backends (`x86/`)
---------------------------
../x86/win64/WIN-X86-64.txt: Windows x86-64 native VM (`MSVC` / `clang-cl` / `MinGW`), SEH unwind, `/MT`, and turbo.4 benchmarks.
../x86/macos/MACOS-X86-64.txt: macOS x86-64 native Mach-O ASM VM, SDK verification, and turbo.5 Intel Mac benchmarks.
../x86/linux/LINUX-PORT.txt: Linux x86-64 native port scope, build command, and six completion gates.
../x86/linux/LINUX-RELEASE.txt: turbo.9 Linux x86-64 measurements and prior CI references, followed by the turbo.4 qualification matrix.
../x86/linux/LINUX-FINAL-REVIEW.txt: archived turbo.4 Linux x86-64 six-engine benchmark and hotspots.
../x86/linux/LINUX-MECHANISMS.json and ../x86/linux/LINUX-MECHANISM-COVERAGE.txt: mechanism inventory and GNU coverage boundaries.
../x86/linux/workers/LINUX-*.txt: 29 per-worker Linux x86-64 bring-up and ABI notes.

4. ARM64 backend (`arm64/`)
---------------------------
../arm64/LINUX-AARCH64.txt: Linux AArch64 portable C cross/native build and ABI foundation checks.
../arm64/LINUX-AARCH64-RELEASE.txt: turbo.9 Graviton2 measurements, native VM design and dated CI qualification.
../arm64/LINUX-AARCH64-HARDWARE.txt: turbo.4 AWS Graviton2 V8-v7, micro57 and JetStream-17 measurements.
../arm64/LINUX-AARCH64-MECHANISMS.json: AArch64 GNU mechanism inventory and test mapping.
../arm64/workers/LINUX-AARCH64-*.txt: 27 per-worker AArch64 ABI and codegen notes.

5. WebAssembly backend (`wasm/`)
--------------------------------
../wasm/WASM32-TURBO.md: WASM32_TURBO Hot-Core Split-Loop + 256 KiB In-Loop Arena architecture, zero-flag V8 TurboFan OSR, compile-time PORTABLE downgrade (-DQJS_WASM_TAILCALL=OFF / -DQJS_WASM_TAILCALL=0), offline Pregen, and dual-runtime size/memory/speed benchmarks.
