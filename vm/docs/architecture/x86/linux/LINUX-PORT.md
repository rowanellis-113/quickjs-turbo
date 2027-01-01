# Linux x86-64 (`LINUX_X86_64`) Port Scope & Completion Gates

QuickJS-Turbo `v0.18.0-turbo.6` uses QuickJS-NG `0.18.0` at `d7215b0ad3fc2c562e8317fd9bca058fd4863804`.

## Build Wrapper

```sh
bash vm/tools/x86/linux/build/product-linux.sh build/linux-native out/sdk-linux-native
QJS_EXPERIMENT_ALLOCATOR=512 ./out/sdk-linux-native/bin/qjs -e 'print(1 + 2)'
```

## Qualification Status & Boundaries

- [LINUX-RELEASE.md](LINUX-RELEASE.md) links the current release and records the `turbo.4` qualification matrix.
- [turbo.6 Linux measurements](../../../benchmarks/turbo.6/BENCHMARK-turbo.6.md) compare the same native executable with and without JIT, including peak RSS and calls from C.
- [linux-x86_64.md](../../../benchmarks/turbo.4/linux-x86_64.md) reports V8-v7, `micro56`, sorting, `JetStream`, and peak RSS for the `turbo.4` benchmark cohort.
- Detailed mechanism inventory and explicit GNU boundaries live in [LINUX-MECHANISM-COVERAGE.md](LINUX-MECHANISM-COVERAGE.md) and [LINUX-MECHANISMS.json](LINUX-MECHANISMS.json); per-worker ABI notes live in `workers/LINUX-*.md`.
- Strict `LINUX_X86_64` rejects missing GNU binutils or unsupported build flags; `AUTO` and `PORTABLE` fall back safely to C execution. No PGO or fixed base address is used; default `QJS_BASELINE_JIT=AUTO` enables the strict-W^X three-tier Baseline JIT (`TJIT+RJIT`) on top of the Tier-0 native ASM VM (pass `-DQJS_BASELINE_JIT=OFF` or set `QJS_BASELINE_JIT=0` at runtime for zero runtime codegen, matching the Tier-0 `v0.18.0-turbo.4` Release SDKs).

## Six Release Completion Gates (Release Audit Contract)

1. **Build and packaging**:
   A documented Linux product command builds the real native backend with GCC, binutils, Python, CMake, and Ninja. CMake reports `LINUX_X86_64` only when that backend is actually linked. Runtime/generated inputs carry source-bound catalogues and receipts; PIE/ASLR stays enabled.

2. **Actual native execution**:
   Public entry and return obey SysV ABI, including the 16-byte `JSValue` aggregate. The measured private VM register convention supports JS-to-JS calls, returns, tail calls, and C helpers without per-call C recursion. Frame ownership, quotas, interrupts, GC publication, exceptions, and reentry remain tested (`JS_FrameInterp` + ELF CFI).

3. **Mechanism coverage**:
   Every active call, property/IC, compiler, string/JSON, RegExp, array, closure, and async component has an explicit Linux route ([LINUX-MECHANISMS.json](LINUX-MECHANISMS.json)) or a documented architectural boundary. Platform ABI, ELF, CFI, and relocation handling remain under `src/x86/linux`, `asm/x86/linux`, and `tools/x86/linux`.

4. **Correctness and compatibility**:
   Native regression, API/ABI, GC/OOM/interrupt/realm, and relocated SDK consumer tests pass. Full Test262 matches pinned stock QuickJS-NG `0.18.0` failure identities (`39/82,220`, `0` new). ELF checks verify PIE/PIC, `PT_GNU_STACK` NX, no TEXTREL, no engine `JUMP_SLOT`, and FDE unwinds.

5. **Performance verification**:
   Run the 5-way Native benchmark cohort (`turbo-tjit`, `turbo-tvm`, `portable`, Bellard QuickJS latest, and stock QuickJS-NG latest) in alternating forward and reverse order. Report V8-v7, `micro56`, `sort_bench`, `JetStream`, and process peak RSS.

6. **Reviewable delivery**:
   Clean LF source tree, installable SDK with runnable C/C++ consumers, `QJS_USE_PREGEN_ASM` offline bundle support, and passing `format:check` / `test_arch_boundaries.py` / `validate_layout.py`.
