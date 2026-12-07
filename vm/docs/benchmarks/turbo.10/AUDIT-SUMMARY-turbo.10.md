# v0.17.0-turbo.10 Audit & Verification Summary

This document summarizes the independent audit closures and CI / Release / Stability / Debugger / Test262 verification matrix for `v0.17.0-turbo.10` (release tag [`v0.17.0-turbo.10`](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.10), commit `428dd30a`). Historical `v0.17.0-turbo.9` multi-round audit closures remain archived at [AUDIT-SUMMARY-turbo.9.md](../turbo.9/AUDIT-SUMMARY-turbo.9.md).

## Release Verification Matrix (`v0.17.0-turbo.10`, `428dd30a`)

| Workflow | Scope | Result |
| --- | --- | --- |
| **Release** (`release.yml`) | 8 prebuilt SDKs (`linux-x64`, `linux-arm64`, `android-ndk`, `win64-msvc`, `win64-mingw`, `macos-x64`, `macos-arm64`, `wasm32-wasi`) + `SHA256SUMS.txt` | **10/10 PASS** |
| **CI** (`ci.yml`) | All 8 platforms + `contracts.py` (515 receipts) + `check_release_peers.py` (including Node-rendered `perf-site` DOM verification) | **PASS** |
| **Debugger & CDP** (`debugger.yml`) | Linux x86-64/ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, Android NDK, `PORTABLE` | **8/8 PASS** |
| **Stability** (`stability.yml`) | 8-platform L1/L2 memory torture & OOM-fuzz suite (`ASan`/`UBSan`/release across native, Android Bionic, Wasmtime 48) | **PASS** |
| **Test262** (`test262.yml`) | `82,220` cases across Linux x86-64/ARM64, Windows MSVC/MinGW, `PORTABLE` (`0` regressions; `40` inherited upstream failures) | **PASS** |
| **GitHub Pages** (`pages.yml`) | `check_release_peers.py` + static `perf-site` deployment | **2/2 PASS** |

## Pre-Release External Audit Closures (`1f0c3e7a` & `924d2343`)

1. **P1 — WASI L2 environment & backend gate**: tightened `wasmtime` / `WASM32_TURBO` stability runner env propagation and backend assertions so WASI L2 runs fail closed if the target backend or runtime is misconfigured.
2. **P2 — Perf-site rendered DOM verification**: added Node.js execution of `perf-site/app.js` inside `vm/ci/check_release_peers.py` (enforced in both `ci.yml` and `pages.yml`), asserting rendered release tags, Wasm `-Oz+gz` byte deltas, per-workload linear page percentages, Wasmtime/Android subtitles, and the default Version History inspector card.
3. **P2 — Cohort provenance & receipt integrity**: restored authentic `v0.17.0-turbo.9` (`ff322850`) receipts under [`../turbo.9/`](../turbo.9/) and indexed the Dec 6–7 `80f3ca32` / `098a4183` / `3081acec` 7-platform cohort under [`turbo.10/`](BENCHMARK-turbo.10.md) without altering any raw measurement, timestamp, commit, or SHA-256 hash.

## Benchmark & Receipt Index

- [v0.17.0-turbo.10 Release Benchmarks](BENCHMARK-turbo.10.md)
- [Product Baseline & Target Matrix](../../architecture/common/PRODUCT-BASELINE.md)
- [Release Notes (`v0.17.0-turbo.10`)](../../releases/v0.17.0-turbo.10.md)
- [Historical `v0.17.0-turbo.9` Audit Summary](../turbo.9/AUDIT-SUMMARY-turbo.9.md)
