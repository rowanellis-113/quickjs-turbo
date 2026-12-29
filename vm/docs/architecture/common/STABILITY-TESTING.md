# QuickJS-Turbo Stability, Compliance & Fuzzing Architecture

This document defines the production stability verification matrix for QuickJS-Turbo across four pillars: **standard compliance**, **memory stability**, **sandbox fault recovery**, and **continuous fuzzing**.

## 1. Test Suites & Entrypoints

| Pillar | Suite | Path | Gate / Invariant |
| --- | --- | --- | --- |
| Memory Stability | Systematic OOM Sweep | `vm/tests/common/stability/test_oom_sweep.c` | Deterministic `fail_at = 1..K` `malloc`/`realloc` failure sweep across 8 subsystems (compile slab, Property IC, generators/async, JSON/Date, RegExp/Unicode, collections/Proxy, bytecode round-trip, private-brand class init); strictly verifies every target ordinal rejects, `K + 1` succeeds, `max_align_t` allocator alignment, exact `live == 0 && bytes == 0`, and post-OOM recovery |
| Memory Stability | Memory Soak & Drift Gate | `vm/tests/common/stability/test_soak_memory.c` | Multi-tenant `JSContext` churn + single-context IC/cycle-GC/rope/exception torture + `JS_SetGCThreshold(rt, 0)` bursts; strict `drift_pct <= 5.0%` and `peak_drift_pct <= 5.0%` over warmup baseline (no additive byte slack), `property_ic_bytes == 0` after `JS_PurgePropertyIC`, exact `live == 0 && bytes == 0` |
| Fault Isolation | Sandbox Recovery | `vm/tests/common/stability/test_fault_recovery.c` | Clean recovery on the **same live `JSContext`** (verifying preserved global sentinel state) after 5 `JS_SetInterruptHandler` preemptions (including queued Promise microtask execution + healthy follow-up job), 5 `JS_SetMaxStackSize` exhaustions, and 20 verified `JS_SetMemoryLimit` OOM quota hits (with built-in negative controls rejecting `TypeError` and `InternalError: string too long`) |
| Concurrency | Multi-Runtime MT Torture | `vm/tests/common/stability/test_mt_runtime.c` | Concurrent isolated `JSRuntime` workers exercising native VMs, `#private`, JSON/Date, RegExp, `JS_RunGC`, and `JS_PurgePropertyIC` (Release + TSan) |
| Standard Compliance | Bytecode Round-Trip | `vm/tests/common/stability/test_bytecode_roundtrip.c` | Exact output parity between `JS_Eval` and `JS_WriteObject` -> `JS_ReadObject` -> `JS_EvalFunction` across 8 engine-compiled ES2023+ programs + 200 truncated/bit-flipped `JS_ReadObject` resilience cases |
| Standard Compliance | Ecosystem Differential Oracle | `vm/tests/common/stability/test_ecosystem_differential.py` | 12 real-world & spec-edge JS workloads compared bit-for-bit against Stock QuickJS-NG 0.18 (`QJS_ENABLE_TURBO=OFF`); requires both engines to exit `0` with identical non-empty stdout |
| Fuzzing | Bytecode Deserializer Fuzz | `vm/tests/common/fuzzing/fuzz_bytecode_read.c` | LibFuzzer (`LLVMFuzzerTestOneInput`) + standalone smoke (`QJS_FUZZ_STANDALONE=1`) strictly fuzzing untrusted `JS_ReadObject` deserialization and teardown (never executes arbitrary untrusted fuzzer bytes; trusted bytecode execution is covered separately by `stability-bytecode-roundtrip`) |
| Fuzzing | RegExp & JSON Fuzz | `vm/tests/common/fuzzing/fuzz_regexp_json.c` | LibFuzzer + standalone smoke targeting `libregexp` and `JSON.parse`/`JSON.stringify` fast paths |
| Fuzzing | Structured GC Graph Fuzz | `vm/tests/common/fuzzing/fuzz_gc_graph.c` | Public-API (`quickjs.h`) LibFuzzer + standalone smoke (`stability-fuzz-gc-graph`) enforcing a 1,000-op host step cap, 8 MiB per-runtime limit, and cooperative interrupt handler over `Object.create(null)`, IC shape transitions, cycles, closures, `WeakRef`/`FinalizationRegistry`, `Proxy`, and suspended generators |
| Fuzzing | Grammar Differential Fuzz | `vm/tests/common/fuzzing/fuzz_eval_diff.py` | Seeded ES2023+ random program generator comparing QuickJS-Turbo vs Stock QuickJS-NG; requires positive `--count`, both engines exiting `0`, recognizable `FUZZ_RES:` stdout marker, and exact output match |
| Harness | CTest Exit + Marker Wrapper | `vm/tests/common/stability/run_stability_test.py` | Enforces **both** `returncode == 0` and required stdout marker regex for all 7 `stability-*` CTests (preventing `PASS_REGULAR_EXPRESSION` from masking non-zero exit codes) |

## 2. CI Execution Tiers (All 9 Targets)

- **L1 (Every Push & PR — `ci.yml` + `test262.yml`)**:
  - All 7 C stability & fuzz-smoke targets run via `run_stability_test.py` across **all 9 targets** (native + Wasm32 + `PORTABLE`):
    1. Linux x86-64 (`LINUX_X86_64`)
    2. Linux ARM64 (`LINUX_AARCH64`, QEMU)
    3. Android `arm64-v8a` & `x86_64` (`ANDROID_ARM64`, `ANDROID_X86_64`, static Bionic under QEMU via `build_android_ndk.py --verify-qemu`)
    4. Windows x64 MSVC (`/MT` & `/MD`, `WIN_X86_64`)
    5. Windows x64 MinGW GCC 13.1 (`WIN_X86_64`)
    6. macOS x86-64 (`MACOS_X86_64`)
    7. macOS ARM64 (`MACOS_ARM64`)
    8. WebAssembly `wasm32` (`WASM32_TURBO` + `PORTABLE` `WJIT`, Wasmtime `--no-tests=error`)
    - Plus Linux `PORTABLE` ASan+UBSan.
  - Full Test262 on 7 native/portable targets (`linux-x86_64`, `linux-aarch64`, `macos-x86_64`, `macos-arm64`, `windows-msvc`, `windows-mingw`, `portable`) plus WASI (`wasm32-wasi` & `wasm32-wasi-wjit-t1`).
- **L2 (Nightly & Manual — `stability.yml` + `test262.yml`)**:
  - **All 9 native/Wasm backends** run exhaustive OOM sweep (`QJS_OOM_SWEEP_FULL=1`, every allocation ordinal `1..K`) and scaled memory soak:
    - Linux x86-64 (`LINUX_X86_64`), Linux ARM64 (`LINUX_AARCH64` native `ubuntu-24.04-arm`), Portable Debug Zero-Leak (`DUMP_LEAKS`)
    - Windows x64 MSVC `/MT` & Windows x64 MinGW GCC 13.1 (`WIN_X86_64`)
    - macOS x86-64 (`MACOS_X86_64` on `macos-15-intel`) & macOS ARM64 (`MACOS_ARM64` on `macos-15`)
    - Android `arm64-v8a` (`ANDROID_ARM64`) & `x86_64` (`ANDROID_X86_64`) static Bionic under QEMU
    - WebAssembly `wasm32` (`WASM32_TURBO` on Wasmtime)
  - `PORTABLE` ASan + LSan (`detect_leaks=1`) + UBSan + `QJS_HYBRID_GC=ON` + `QJS_ASAN_POISON_ARENA=ON` (manual ASan poisoning of freed `JSArena` small blocks + double-free detection, verified by `interpreter-arena-asan-{poison,poison-trap,hybrid-gc-trap,double-free-trap}`) with `QJS_OOM_SWEEP_FULL=1`, Clang TSan (`--threads 8 --rounds 80`), and `QJS_ENABLE_GC_STRESS=ON` (`FORCE_GC_AT_MALLOC`) with Hybrid GC active. Note: `QJS_ASAN_POISON_ARENA=ON` preserves LIFO `JSArena` recycling (zero OOM-ordinal drift or per-runtime ring overhead), whereas default ASan (`QJS_ASAN_POISON_ARENA=OFF`, locked by `interpreter-arena-asan-default-bypass` on GCC & Clang) routes every small block individually through host `malloc`/ASan quarantine for temporal reuse detection.
  - Native Turbo VM hybrid sanitizer coverage (`QJS_SANITIZE_NATIVE_VM=ON`, mutually exclusive with `QJS_USE_PREGEN_ASM=ON`):
    - `LINUX_X86_64`, `LINUX_AARCH64` (`ubuntu-24.04-arm`), `MACOS_X86_64`, and `MACOS_ARM64` (`macos-15`): ASan + UBSan + `QJS_HYBRID_GC=ON` + `QJS_ASAN_POISON_ARENA=ON` (`ASAN_OPTIONS=detect_stack_use_after_return=0:...`, auto-prepended by CTest on CMake 3.22+).
    - `LINUX_X86_64` Valgrind Memcheck nightly smoke (`valgrind-native-x64`, default `JSArena`, covering hand-written `.S` assembly instructions via DBI).
    - `ANDROID_ARM64` & `ANDROID_X86_64` (`QJS_SANITIZE_NATIVE_VM=ON` + `QJS_ENABLE_UBSAN=ON`, UBSan-trap under QEMU) and `WASM32_TURBO` UBSan-trap (`-fsanitize=undefined -fsanitize-trap=undefined` + pinned 14-script `verify_wasi_ubsan_subset.py` under Wasmtime).
    - Windows `WIN_X86_64` MSVC `/fsanitize=address` (supported on both `/MD` and `/MT` with the ASan runtime DLL) remains on-demand rather than default nightly CI.
  - Turbo (`IC=ON` & `QJS_DISABLE_PROPERTY_IC=1`) vs Stock QuickJS-NG differential ecosystem oracle + grammar fuzzer.
  - Clang libFuzzer (`-fsanitize=fuzzer,address,undefined` with `QJS_HYBRID_GC=ON` + `QJS_ASAN_POISON_ARENA=ON`) smoke on `fuzz_bytecode_read`, `fuzz_regexp_json`, and `fuzz_gc_graph`.
  - Scheduled Test262 variants: `linux-x86_64-ic-off` (`--extra-env QJS_DISABLE_PROPERTY_IC=1`), `linux-gc-stress` (`QJS_ENABLE_GC_STRESS=ON`), and `linux-x86_64-asan-ubsan` (`LINUX_X86_64` + `QJS_SANITIZE_NATIVE_VM=ON` + ASan + UBSan + `QJS_ASAN_POISON_ARENA=ON`).

## 3. Local Reproduction Commands

```sh
# 1. Native RelWithDebInfo + exhaustive OOM sweep + scaled soak
CC=gcc-13 cmake -S vm -B build/stab-native -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DQJS_FRAME_BACKEND=LINUX_X86_64 -DQJS_FRAME_BUILD_TESTS=ON -DQJS_BUILD_WERROR=ON
cmake --build build/stab-native --parallel --target \
  stability-oom-sweep stability-soak-memory stability-fault-recovery \
  stability-mt-runtime stability-bytecode-roundtrip \
  stability-fuzz-bytecode-read stability-fuzz-regexp-json \
  stability-fuzz-gc-graph
QJS_OOM_SWEEP_FULL=1 QJS_SOAK_SCALE=4 ctest --test-dir build/stab-native --no-tests=error -R '^stability-' --output-on-failure --verbose

# 2. Native LINUX_X86_64 Turbo VM + ASan + LSan + UBSan + Hybrid GC + JSArena Poison
CC=gcc-13 cmake -S vm -B build/stab-asan-native -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DQJS_FRAME_BACKEND=LINUX_X86_64 -DQJS_SANITIZE_NATIVE_VM=ON \
  -DQJS_ENABLE_ASAN=ON -DQJS_ENABLE_UBSAN=ON \
  -DQJS_HYBRID_GC=ON -DQJS_ASAN_POISON_ARENA=ON -DQJS_FRAME_BUILD_TESTS=ON
cmake --build build/stab-asan-native --parallel --target \
  qjs_exe interpreter-test-arena_asan_poison \
  stability-oom-sweep stability-soak-memory stability-fault-recovery \
  stability-mt-runtime stability-bytecode-roundtrip \
  stability-fuzz-bytecode-read stability-fuzz-regexp-json \
  stability-fuzz-gc-graph
ASAN_OPTIONS=detect_stack_use_after_return=0:detect_leaks=1:halt_on_error=1 QJS_OOM_SWEEP_FULL=1 QJS_SOAK_SCALE=2 \
  ctest --test-dir build/stab-asan-native --no-tests=error \
  -R '^(interpreter-hybrid-gc-|interpreter-arena-asan-|stability-)' --output-on-failure --verbose

# 3. WASM32_TURBO UBSan-trap + Hybrid GC on Wasmtime
cmake -S vm -B build/stab-wasi-ubsan -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="${WASI_SDK}/share/cmake/wasi-sdk-p1.cmake" -DWASI_SDK_PREFIX="${WASI_SDK}" \
  -DCMAKE_CROSSCOMPILING_EMULATOR="wasmtime;run;--dir=${PWD}" \
  -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=WASM32_TURBO \
  -DQJS_ENABLE_UBSAN=ON -DQJS_HYBRID_GC=ON -DQJS_FRAME_BUILD_TESTS=ON
cmake --build build/stab-wasi-ubsan --parallel --target \
  qjs_exe stability-fault-recovery stability-bytecode-roundtrip \
  stability-fuzz-bytecode-read stability-fuzz-regexp-json \
  stability-fuzz-gc-graph
ctest --test-dir build/stab-wasi-ubsan --no-tests=error \
  -R '^(interpreter-hybrid-gc-|stability-(fault-recovery|bytecode-roundtrip|fuzz-))' --output-on-failure

# 4. Differential Ecosystem Oracle & Grammar Fuzzer (Turbo vs Stock NG)
python3 -B vm/tests/common/stability/test_ecosystem_differential.py --candidate build/turbo/qjs --reference build/stock/qjs
python3 -B vm/tests/common/fuzzing/fuzz_eval_diff.py --candidate build/turbo/qjs --reference build/stock/qjs --count 200
```
