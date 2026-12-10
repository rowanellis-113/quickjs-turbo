# v0.17.0-turbo.11 Audit & Verification Summary

This document summarizes the independent audit closures and CI / Stability / Debugger / Test262 / Fuzzing / Docker verification matrix for `v0.17.0-turbo.11` (pre-release commit `6508eeea`). Historical `v0.17.0-turbo.10` audit closures remain archived at [AUDIT-SUMMARY-turbo.10.md](../turbo.10/AUDIT-SUMMARY-turbo.10.md).

## Verification Matrix (`v0.17.0-turbo.11`, `6508eeea`)

| Workflow | Scope | Result |
| --- | --- | --- |
| **CI** (`ci.yml`) | All 8 platforms + `contracts.py` (515 receipts) + `check_release_peers.py` (including Node-rendered `perf-site` DOM verification) | **11/11 PASS** |
| **Debugger & CDP** (`debugger.yml`) | Linux x86-64/ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, Android NDK, `PORTABLE` | **9/9 PASS** |
| **Stability** (`stability.yml`) | 8-platform L1/L2 memory torture & OOM-fuzz suite + GC graph fuzzing (`ASan`/`UBSan`/release across native, Android Bionic, Wasmtime 48) | **14/14 PASS** |
| **Test262** (`test262.yml`) | `82,220` cases across all 7 native platforms (`0` regressions; `39` inherited upstream failures) | **10/10 PASS** |
| **Continuous Fuzzing** (`fuzz.yml`) | ASan+UBSan libFuzzer harnesses (`fuzz_eval`, `fuzz_bytecode_read`, `fuzz_regexp`, `fuzz_json`) | **4/4 PASS** |
| **Runtime Docker Image** (`docker-image.yml`) | Multi-arch `linux/amd64` + `linux/arm64` GHCR image + loopback WebSocket CDP pause/resume smoke | **3/3 PASS** |
| **GitHub Pages** (`pages.yml`) | `check_release_peers.py` + static `perf-site` deployment | **2/2 PASS** |

## Pre-Release External Audit Closures (`6508eeea`)

1. **Sanitizer & Allocator Coverage (`b187f347`)**: closed Clang ASan JSArena macro detection, WASI 4-mode GC `--env` propagation, CTest exit-code verification, and ThinLTO/incremental WASI receipt provenance binding.
2. **Engine & Runtime Hardening (`9e7a8352` / `b9097c31` / `5f8fcaf4`)**: closed CDP session destroy-time listener allocation & ownership, module bytecode reader double-ref leak & 4-table OOM cleanup, `WASM32_TURBO` accessor fast-frame arena fallback, ARM64 BTI/PAC ASM annotations, and `JS_ReadFunctionBytecode` UBSan OOB read caught by `fuzz_bytecode_read`.
3. **Docker & Distribution Hardening (`a428628f` / `b9a0f49d`)**: restricted Inspector publish commands to loopback (`127.0.0.1:9229:9229`), wired `release.yml` to publish matching GHCR release tags via `workflow_call`, and hardened `perf-site` release fallback & narrow-viewport layouts.

## Benchmark & Receipt Index

- [v0.17.0-turbo.11 Release Benchmarks](BENCHMARK-turbo.11.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Product Baseline & Target Matrix](../../architecture/common/PRODUCT-BASELINE.md)
- [Release Notes (`v0.17.0-turbo.11`)](../../releases/v0.17.0-turbo.11.md)
- [Historical `v0.17.0-turbo.10` Audit Summary](../turbo.10/AUDIT-SUMMARY-turbo.10.md)
