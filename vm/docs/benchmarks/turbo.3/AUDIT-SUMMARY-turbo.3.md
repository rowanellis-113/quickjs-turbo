# v0.18.0-turbo.3 Audit & Verification Summary

This document summarizes the independent audit closures and CI / Stability / Debugger / Test262 / Fuzzing verification matrix for `v0.18.0-turbo.3` (release cohorts `60cf9195` / `0a7deeb4` / `b4f21ad4` with WASI backedge fix `d1e626fd`, aligned to official QuickJS-NG `v0.18.0` @ `d7215b0ad3`). Historical `v0.18.0-turbo.2` and `v0.17.0-turbo.13` audit closures remain archived at [AUDIT-SUMMARY-turbo.2.md](../turbo.2/AUDIT-SUMMARY-turbo.2.md) and [AUDIT-SUMMARY-turbo.13.md](../turbo.13/AUDIT-SUMMARY-turbo.13.md).

## Verification Matrix (`v0.18.0-turbo.3`, `60cf9195`..`20af5885`)

| Workflow | Scope | Result |
| --- | --- | --- |
| **CI** (`ci.yml`) | All 8 platforms + `manylinux_2_28`/`musl` Linux SDKs + `contracts.py` (515 receipts) + `check_release_peers.py` (including Node-rendered `perf-site` DOM verification) | **PASS (15/15)** |
| **Debugger & CDP** (`debugger.yml`) | Linux x86-64/ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, WASI serverless CDP, `PORTABLE` (Debug, ASan+UBSan+LSan, TSan) | **PASS (9/9)** |
| **Test262** (`test262.yml`) | `82,220` cases across all 7 native platforms (`0` regressions; inherited upstream failures unchanged) | **PASS (7/7)** |
| **Stability & Fuzzing** (`stability.yml`, `optimization.yml`) | 8-platform L1/L2 memory torture & OOM-fuzz suite + Wave G1/G1.5 sanitizer coverage (14/14 PASS) + ASan/UBSan libFuzzer harnesses | **PASS (14/14)** |

## Pre-Release External Audit Closures (`60cf9195` + `0a7deeb4` + `d1e626fd`)

1. **2026-12-16 Audit Closures (#43 `0ed9fec3`, `QJT-1216-01..04`)**: Bounded `js_hybrid_drain_deferred_free` against `hybrid_max_deferred_objs`, gated `QJS_SetGCScheduler` when Hybrid GC / Fast RC is inactive, added conditional ARMv8.5 BTI/PAC to `call-abi.S` & `callee-saved.S` (verified under QEMU ARMv8.5), and fixed Docker `qjsc` & `HYBRID-GC.md` docs.
2. **Unified QBC v2 Lazy Bytecode & 8-Backend Alignment (#41 `a9755f2e`, #45 `c05060af`)**: Audited under ASan+UBSan+LSan+ArenaPoison, Debug (`ENABLE_DUMPS`), `PORTABLE_REGEXP=OFF`, and `CORE_OVERLAY=OFF`; closed all Gate A/B/C items including `JS_ComputeMemoryUsage` borrowed-`pc2line` parity, non-capturing root validation, `NULL ctx` guards, `JS_ReadObject` inline-payload fallback (zero heap pinning), and `QJS_TURBO_NO_CORE_OVERLAY` stubs.
3. **Capsid `v0.6.1` Density Absorption (#44 `af242224`) & PR #46 Deep-Audit Closures (`60cf9195`, `5ea84067`, `0a7deeb4`, `d1e626fd`, `b4f21ad4`)**: Multi-span immutable source retention, non-inline `p->prop` fallback under `QJS_AARCH64_VM_INSTRUMENT=ON`, `-DQJS_DISABLE_PARSER=ON` `-Werror` + native post-link receipt gating, `WIN_X86_64` unmaterialized `prototype.initialize` guard, `WASM32_TURBO` backedge interrupt `cur_pc` line attribution, `QBC v2` fuzz/stability/C++11 consumer coverage, full 8-platform receipts (including Intel macOS `0a7deeb4` & Apple M1 `b4f21ad4`), and deep-audit P0–P3 hardening.

## Benchmark & Receipt Index

- [v0.18.0-turbo.3 Release Benchmarks](BENCHMARK-turbo.3.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Product Baseline & Target Matrix](../../architecture/common/PRODUCT-BASELINE.md)
- [Release Notes (`v0.18.0-turbo.3`)](../../releases/v0.18.0-turbo.3.md)
- [Historical `v0.18.0-turbo.2` Audit Summary](../turbo.2/AUDIT-SUMMARY-turbo.2.md)
