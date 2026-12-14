# v0.18.0-turbo.1 Audit & Verification Summary

This document summarizes the independent audit closures and CI / Stability / Debugger / Test262 / Fuzzing verification matrix for `v0.18.0-turbo.1` (release cohort `fedd99a0` / `f2187e99`, aligned to official QuickJS-NG `v0.18.0` @ `d7215b0ad3`, all 8 platforms freshly measured). Historical `v0.17.0-turbo.13` and `v0.17.0-turbo.12` audit closures remain archived at [AUDIT-SUMMARY-turbo.13.md](../turbo.13/AUDIT-SUMMARY-turbo.13.md) and [AUDIT-SUMMARY-turbo.12.md](../turbo.12/AUDIT-SUMMARY-turbo.12.md).

## Verification Matrix (`v0.18.0-turbo.1`, `fedd99a0` / `f2187e99`)

| Workflow | Scope | Result |
| --- | --- | --- |
| **CI** (`ci.yml`) | All 8 platforms + `manylinux_2_28`/`musl` Linux SDKs + `contracts.py` (515 receipts) + `check_release_peers.py` (including Node-rendered `perf-site` DOM verification) | **PASS (15/15)** |
| **Debugger & CDP** (`debugger.yml`) | Linux x86-64/ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, WASI serverless CDP, `PORTABLE` (Debug, ASan+UBSan+LSan, TSan) | **PASS (9/9)** |
| **Test262** (`test262.yml`) | `82,220` cases across all 7 native platforms (`0` regressions; inherited upstream failures unchanged) | **PASS (7/7)** |
| **Stability & Fuzzing** (`stability.yml`, `optimization.yml`) | 8-platform L1/L2 memory torture & OOM-fuzz suite + ASan/UBSan libFuzzer harnesses | **PASS** |

## Pre-Release External Audit Closures (`fedd99a0`)

1. **Official QuickJS-NG `v0.18.0` Alignment (`d7215b0ad3`)**: Pure 2-line upstream version bump (`QJS_VERSION_MINOR 17 -> 18`, `meson.build` `0.17.0 -> 0.18.0`) with zero bytes changed in `quickjs.c`, opcodes, atoms, or native ASM backends; all 515 source/ABI SHA-256 receipts (`QuickJSUpstreamPin.cmake`, `native-frozen.json`, ARM64 ABI manifests, `quickjs-018.json`, `bellard_backports.py`) and `perf-site` release-link hydration gates verified.
2. **`JS_PurgePropertyIC` Lazy Slot Reclamation & 2026-12-13 Audit Closures (#32 `a5fc8c6d`, #33 `7fad9b25`)**: Reclaims lazy `fast_cache_slots` when megamorphic cache is absent; fixes `QJS_PROPERTY_IC_WARMUP` negative wrap and `property_ic_warmup < -1` validation (`QJT-1213-01`..`QJT-1213-05`).
3. **2026-12-14 CDP Audit Closures & Hardening Gates (#35 `fdfd5ded`)**: Closed all 5 findings (`QJT-1214-01`..`QJT-1214-05`) plus external audit Gates `A-1`, `A-2`, `A-3`, `B-1`, and `B-2` — zero-side-effect `Console.messageAdded` / `Symbol` formatting without phantom `Debugger.paused` exceptions, `UINT64_MAX` overflow guards on `obj:<id>` & `cf:<sid>:<idx>`, idempotent `Runtime.enable`/`Console.enable` ring replay isolation, unified `cdp_send_result_sb`/`cdp_send_event_sb` OOM guards, and fail-closed interrupt method parsing, verified under ASan+UBSan+LSan, TSan, WASI Wasmtime, and 5-OS `interpreter-cli-inspect`.

## Benchmark & Receipt Index

- [v0.18.0-turbo.1 Release Benchmarks](BENCHMARK-turbo.1.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Product Baseline & Target Matrix](../../architecture/common/PRODUCT-BASELINE.md)
- [Release Notes (`v0.18.0-turbo.1`)](../../releases/v0.18.0-turbo.1.md)
- [Historical `v0.17.0-turbo.13` Audit Summary](../turbo.13/AUDIT-SUMMARY-turbo.13.md)
