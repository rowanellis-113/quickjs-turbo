# v0.17.0-turbo.13 Audit & Verification Summary

This document summarizes the independent audit closures and CI / Stability / Debugger / Test262 / Fuzzing verification matrix for `v0.17.0-turbo.13` (release commit `4f390cbd`). Historical `v0.17.0-turbo.12` and `v0.17.0-turbo.11` audit closures remain archived at [AUDIT-SUMMARY-turbo.12.md](../turbo.12/AUDIT-SUMMARY-turbo.12.md) and [AUDIT-SUMMARY-turbo.11.md](../turbo.11/AUDIT-SUMMARY-turbo.11.md).

## Verification Matrix (`v0.17.0-turbo.13`, `4f390cbd`)

| Workflow | Scope | Result |
| --- | --- | --- |
| **CI** (`ci.yml`) | All 8 platforms + `contracts.py` (515 receipts) + `check_release_peers.py` (including Node-rendered `perf-site` DOM verification) | **PASS** |
| **Debugger & CDP** (`debugger.yml`) | Linux x86-64/ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, WASI serverless CDP, `PORTABLE` (Debug, ASan+UBSan+LSan, TSan) | **PASS** |
| **Stability** (`stability.yml`) | 8-platform L1/L2 memory torture & OOM-fuzz suite + GC graph fuzzing (`ASan`/`UBSan`/release across native, Android Bionic, Wasmtime 48) | **PASS** |
| **Test262** (`test262.yml`) | `82,220` cases across all 7 native platforms (`0` regressions; inherited upstream failures unchanged) | **PASS** |
| **Continuous Fuzzing** (`fuzz.yml`) | ASan+UBSan libFuzzer harnesses (`fuzz_eval`, `fuzz_bytecode_read`, `fuzz_regexp`, `fuzz_json`) | **PASS** |

## Pre-Release External Audit Closures (`4f390cbd`)

1. **Dual-Delimiter Greedy RegExp & Borrowed Property Null/Branch Fusion (#25, `ac35fbf4`)**: narrow RegExp two-delimiter greedy scan with interrupt budget accounting, plus borrowed property null-check/conditional-jump fusion across ARM64, x86-64, and `WASM32_TURBO`.
2. **O(1) IC Invalidation/Eviction, Cold Slab Gating & Compiler/GC Scaling (#26, `d4291e72`)**: eliminated quadratic binding-cell invalidation and prototype-free IC eviction scans, gated cold slabs, added minor-GC escalation backoff, and switched TDZ planning to binary search.
3. **`js_array_find` Double-Free Fix & Cold-Root Straightline Bypass (#27 `7924b36a`, #29 `d5c5e44f`)**: fixed mid-loop interrupt double-free in `js_array_find`; introduced `FRAME_ROOT_SL_BIT` (`byte_code_buf - 7` bit 7) without polluting `FRAME_KIND(b)`, guarded debugger async interrupts in borrowed leaves (`rt->debugger != NULL`), aligned ARM64/x86-64 `JS_LinuxArgumentsCandidate` prologue prechecks, skipped wasted minor-GC probes below 1 MiB old-gen, and added `test_turbo_api.c` + `test_debugger_core.c` regression coverage.
4. **2026-12-12 Daily Audit Closures (#28, `43b9151f`)**: 6/6 verified findings (`QJT-1212-01`..`QJT-1212-06`) + `cdp_take_heap_snapshot_common` null-check ordering closed, with `test_debugger_core.c`, `test_cdp_protocol.c`, and `test_cli_inspect.py --off-exe` regression coverage verified under ASan+UBSan+LSan (`-Werror`) and byte-identical zero-Python WASI Pregen CLI.
5. **Linux SDK `manylinux_2_28`, `-fPIC` (+ ARM64 PIC TLS) & Standalone `musl` Packaging (#31, `0304aeb9`)**: eliminated all 36 `LINUX_AARCH64` local-exec (`:tprel_*`) fast-VM IC relocations in favor of PIC/TLSDESC-safe `_Thread_local` storage (`linux-aarch64-tls-ic.c` cached at `[x29, #112]`), enabled `-DCMAKE_POSITION_INDEPENDENT_CODE=ON` across all Linux SDKs, enforced `GLIBC <= 2.28` / musl purity / zero non-PIC relocs / `0 TEXTREL` / `0 STATIC_TLS` via `vm/ci/verify_elf_sdk.py` and a live `.so` `dlopen()` + 32 KiB host TLS canary consumer test (`31/31` CI passing: [CI Run 48958277926](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48958277926)).

## Benchmark & Receipt Index

- [v0.17.0-turbo.13 Release Benchmarks](BENCHMARK-turbo.13.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Product Baseline & Target Matrix](../../architecture/common/PRODUCT-BASELINE.md)
- [Release Notes (`v0.17.0-turbo.13`)](../../releases/v0.17.0-turbo.13.md)
- [Historical `v0.17.0-turbo.12` Audit Summary](../turbo.12/AUDIT-SUMMARY-turbo.12.md)
