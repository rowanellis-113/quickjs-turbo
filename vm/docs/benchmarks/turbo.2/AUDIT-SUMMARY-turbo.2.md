# v0.18.0-turbo.2 Audit & Verification Summary

This document summarizes the independent audit closures and CI / Stability / Debugger / Test262 / Fuzzing verification matrix for `v0.18.0-turbo.2` (release commit `4581f664`, aligned to official QuickJS-NG `v0.18.0` @ `d7215b0ad3`). Historical `v0.18.0-turbo.1` and `v0.17.0-turbo.13` audit closures remain archived at [AUDIT-SUMMARY-turbo.1.md](../turbo.1/AUDIT-SUMMARY-turbo.1.md) and [AUDIT-SUMMARY-turbo.13.md](../turbo.13/AUDIT-SUMMARY-turbo.13.md).

## Verification Matrix (`v0.18.0-turbo.2`, `4581f664`)

| Workflow | Scope | Result |
| --- | --- | --- |
| **CI** (`ci.yml`) | All 8 platforms + `manylinux_2_28`/`musl` Linux SDKs + `contracts.py` (515 receipts) + `check_release_peers.py` (including Node-rendered `perf-site` DOM verification) | **PASS (15/15)** |
| **Debugger & CDP** (`debugger.yml`) | Linux x86-64/ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, WASI serverless CDP, `PORTABLE` (Debug, ASan+UBSan+LSan, TSan) | **PASS (9/9)** |
| **Test262** (`test262.yml`) | `82,220` cases across all 7 native platforms (`0` regressions; inherited upstream failures unchanged) | **PASS (7/7)** |
| **Stability & Fuzzing** (`stability.yml`, `optimization.yml`) | 8-platform L1/L2 memory torture & OOM-fuzz suite + Wave G1/G1.5 sanitizer coverage (14/14 PASS) + ASan/UBSan libFuzzer harnesses | **PASS (14/14)** |

## Pre-Release External Audit Closures (`4581f664`)

1. **Hybrid GC Wave G1 (#37 `0c7c1676`) & Wave G1.5 GUI Frame Scheduler (#38 `d444d275`)**: Independently audited across 5 build modes (ASan+ArenaPoison, GC-stress, Debugger, C++11 header strict, 32-bit Wasm saturation); closed Gate A-1 (`defer_full` near-limit clamp + 32-bit saturating `emergency_cap`), Gate A-2 (`JS_ComputeMemoryUsage` deferred-stack accounting parity), and Gate B-1 (re-entrant C finalizer scheduler toggle guard).
2. **Multi-Platform Sanitizer CI Coverage (#39 `c74a1926`)**: Wired `interpreter-test-hybrid_gc_wave1` and `interpreter-test-gc_frame_scheduler` into all 6 sanitizer jobs in `stability.yml` + regression gate in `vm/ci/test_ci_helpers.py` (live `workflow_dispatch` 14/14 PASS).
3. **2026-12-15 Security, CMake SDK & GC Audit Closures (`QJT-1215-01`..`QJT-1215-04` + PR #40 Gates A-1 / B-1)**: Fixed `QJS_DebugRegexMatch` capture buffer sizing (`lre_get_alloc_count`), shipped `quickjs-turboConfigVersion.cmake` / `qjsConfigVersion.cmake` (`SameMajorVersion`, `0.18.0`) + transitive `Threads::Threads`, added post-Full-GC zero-reclaim OOM-retry backoff (`514 -> 3..6` Full GCs) & Partial Hybrid GC ablation guards, deduplicated Arena fallback debug hooks, and enforced `0.18.0` doc-pin validation in `vm/ci/release_version.py`.

## Benchmark & Receipt Index

- [v0.18.0-turbo.2 Release Benchmarks](BENCHMARK-turbo.2.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Product Baseline & Target Matrix](../../architecture/common/PRODUCT-BASELINE.md)
- [Release Notes (`v0.18.0-turbo.2`)](../../releases/v0.18.0-turbo.2.md)
- [Historical `v0.18.0-turbo.1` Audit Summary](../turbo.1/AUDIT-SUMMARY-turbo.1.md)
