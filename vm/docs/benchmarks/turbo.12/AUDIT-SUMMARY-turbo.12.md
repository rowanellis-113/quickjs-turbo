# v0.17.0-turbo.12 Audit & Verification Summary

This document summarizes the independent audit closures and CI / Stability / Debugger / Test262 / Fuzzing / Docker verification matrix for `v0.17.0-turbo.12` (engine commit `fac9250c`). Historical `v0.17.0-turbo.11` and `v0.17.0-turbo.10` audit closures remain archived at [AUDIT-SUMMARY-turbo.11.md](../turbo.11/AUDIT-SUMMARY-turbo.11.md) and [AUDIT-SUMMARY-turbo.10.md](../turbo.10/AUDIT-SUMMARY-turbo.10.md).

## Verification Matrix (`v0.17.0-turbo.12`, `fac9250c`)

| Workflow | Scope | Result |
| --- | --- | --- |
| **CI** (`ci.yml`) | All 8 platforms + `contracts.py` (515 receipts) + `check_release_peers.py` (including Node-rendered `perf-site` DOM verification) | **11/11 PASS** |
| **Debugger & CDP** (`debugger.yml`) | Linux x86-64/ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, Android NDK, WASI serverless CDP, `PORTABLE` (ASan+UBSan+LSan & TSan verified) | **9/9 PASS** |
| **Stability** (`stability.yml`) | 8-platform L1/L2 memory torture & OOM-fuzz suite + GC graph fuzzing (`ASan`/`UBSan`/release across native, Android Bionic, Wasmtime 48) | **PASS** |
| **Test262** (`test262.yml`) | `82,220` cases across all 7 native platforms (`0` regressions; `39` inherited upstream failures) | **PASS** |
| **Continuous Fuzzing** (`fuzz.yml`) | ASan+UBSan libFuzzer harnesses (`fuzz_eval`, `fuzz_bytecode_read`, `fuzz_regexp`, `fuzz_json`) | **PASS** |

## Pre-Release External Audit Closures (`fac9250c`)

1. **Prototype `length` Getter Cache & Plain-Object Indexed Get (#21, `e535fe06`)**: independently audited Gate A & Gate B closures (`p != receiver_obj` own-getter isolation, exotic prototype check before `find_own_property`, slot 7 / Win64 slot 5 zero-ABI-impact placement, `0 $__stack_pointer` refs in `qjs_wasm_hot_loop`, read-only zero-throw `js_try_fast_borrowed_leaf` alignment across all 8 platforms, and `test_length_cache_and_plain_indexed_get()` zero-leak regression suite).
2. **CDP Security & Quality Audit (#23, `fac9250c`)**: 7/7 verified findings + sibling paths closed (`SEC-1` embedded NUL / duplicate `Host` rejection, `SEC-2` 5s HTTP slowloris idle reaper, `SEC-3` `SIZE_MAX` guards & WS TX rollback, `BUG-1` closer data property shadowing inherited prototype accessors, `BUG-2` `INT_MAX` 0-based line/column overflow checks, `BUG-3` exception hygiene in collection entries & console hooks, `DOC-1` `QJS_INSPECT` & `pkg-config` docs), verified under WSL ASan+UBSan+LSan (`-Werror`), TSan (`-Werror`), MSVC 19.50, and Wasmtime 48.

## Benchmark & Receipt Index

- [v0.17.0-turbo.12 Release Benchmarks](BENCHMARK-turbo.12.md)
- [Real-World 100 npm Packages (Native + WASI)](realworld-npm100.md)
- [Product Baseline & Target Matrix](../../architecture/common/PRODUCT-BASELINE.md)
- [Release Notes (`v0.17.0-turbo.12`)](../../releases/v0.17.0-turbo.12.md)
- [Historical `v0.17.0-turbo.11` Audit Summary](../turbo.11/AUDIT-SUMMARY-turbo.11.md)
