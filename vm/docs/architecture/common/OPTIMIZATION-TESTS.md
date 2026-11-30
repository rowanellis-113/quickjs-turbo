# Optimization stability tests

The same integer seed generates the same JavaScript and expected observations on all backends. Families exercise arithmetic, property transitions, constructors (including a forwarding constructor whose initializer is replaced after warmup), calls, collections, buffer views, strings, BigInt, iteration, async jobs, and arithmetic across generator suspensions. Each family has an independent seed stream so a family can be replayed alone. A normal test build registers `interpreter-optimization-fuzz`.

```sh
ctest --test-dir build -R '^interpreter-optimization-fuzz$' --no-tests=error --output-on-failure
```

The default run uses seeds 17000 through 17003. Set `QJS_OPT_TEST_SEED` and `QJS_OPT_TEST_COUNT` for another batch. Set `QJS_OPT_TEST_REFERENCE` to a matching-platform upstream or portable qjs executable for an additional comparison. Each seed runs as source with default settings and four individual optimization controls, then as bytecode produced by the matching qjsc. Every execution must return the complete independently modeled observation sequence.

Reports under `build/optimization-fuzz/run-*/` record the image digests, effective backend, compiler, seed, source digest, and completed modes. A failure retains the generated JS, bytecode if produced, and any differing observations in `replay/`. To isolate one family, run `vm/tests/common/test_optimization_fuzz.py` with the original binary, `--seed N --count 1 --family NAME --output DIR` and the original reference, observer, qjsc or emulator arguments as applicable.

## Path evidence

* In static builds with the private property IC inspector, a second seeded program checks constructor fields and reads the number of installed transition entries. Disabling the IC must give zero. This measures cache state. A cache-hit count would require a separate observation.
* Builds with the arguments-constructor counter check both the JS result and the exact number of optimized calls. Disabling that optimization must give zero. Each control runs in a fresh process.
* For native assembly, run the trace helper on a build with symbols. It sets one-shot debugger breakpoints at named entries in the emitted VM, validates the JS output, and repeats with native coroutine segments disabled when the emitter provides that entry. Linux x86-64 automatically requires arithmetic, comparison, argument, property and bailout labels. Sources reaching additional labels within the batch are retained next to the report.

```sh
python3 -B vm/tests/common/trace_optimization_asm.py --kind gdb --build build \
  --exe build/qjs --seed 17000 --count 4 --output results/asm.json
```

Use `--kind lldb` with LLDB, and `--tool` to select a debugger executable. Unobserved labels include local labels unavailable in the linked image. The denominator is the dispatch entry and named CVM entries identified in the generated assembly. Raw instruction coverage, other VM handlers, and register preservation have separate scopes. Continue running the backend ABI fixtures.

On Linux AArch64, configure the observation build with `-DCMAKE_ASM_FLAGS=-Wa,-L -DCMAKE_EXE_LINKER_FLAGS=-Wl,--discard-none` to retain local opcode labels. The GDB helper resolves their offsets from the linked ELF symbol table and checks that they lie inside `JS_CVMRunFastSegment`. Add `--require-cvm-detail` to enforce the same opcode checks. For an existing release build, check that the extracted `.text` bytes match your symbol-retaining image before transferring conclusions between images. On Windows, MinGW with GDB can resolve opcode labels. MSVC and clang-cl images with only public procedure names can still verify the segment and normal interpreter entries.

## C coverage baseline

Use a fresh GCC build with `-DCMAKE_C_FLAGS="--coverage -fprofile-update=atomic"` and the intended backend. Build all targets, run existing CTest cases and the pinned Test262 suite, then take a snapshot before adding the seeded suite. The scheduled workflow includes the complete commands.

```sh
python3 -B vm/ci/optimization_coverage.py --build build --gcov gcov-13 --output results/before.json
ctest --test-dir build -R '^interpreter-optimization-fuzz$' --no-tests=error --output-on-failure
python3 -B vm/ci/optimization_coverage.py --build build --gcov gcov-13 \
  --baseline results/before.json --output results/after.json
```

The inventory enumerates C, headers, include fragments, assembler and Python owners under `vm/src`, `vm/asm` and `vm/tools`, and references the existing 22-family Linux index and its component list. Some owners are platform-specific, build tools, or diagnostic support. The C report takes line numbers from the compiler and merges repeated source lines. It counts emitted branch outcomes per translation unit, including inline copies. Generated C is reported separately. A file with no attributable compiler record is marked `unmeasured`. Test success, input receipt hashes, and generating an assembler file each leave its runtime coverage unresolved.

Read `change_from.sources` for newly exercised lines and net branch gains on identical instrumented objects. Pick a missing outcome, extend a bounded program family, and require its independent semantic check on every backend. For an assembly case, retain the source that also reaches the missing label. Keep timing benchmarks on ordinary release images.
