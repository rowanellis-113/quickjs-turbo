---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.17.0-turbo.8

QuickJS-Turbo ships native interpreter backends for Linux x86-64, Linux ARM64, Windows x64 and Intel macOS, plus a portable interpreter for Apple Silicon. The public C API uses QuickJS-NG 0.17.0 at revision `7b5f588e0f`. [Release SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.8)

## Build and embed

Build from the `vm` directory with CMake 3.20 or later. Installed SDKs export the CMake target `quickjs-turbo::qjs`. The Chrome DevTools inspector is optional and defaults to off.

```sh
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo
```

[Build and embedding guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.8/vm/docs/architecture/common/BUILDING.txt) · [Inspector guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.8/vm/docs/architecture/common/CDP-DEBUGGING.md)

## Runtime and memory changes in turbo.8

- **Shared-source & compiler-memory reductions**: immutable shared source slabs with single-pass `O(G log M)` atomic GC shrink for escaping leaf closures, AVL-indexed block lookup, exact `6 + code_len` `OWN_BYTECODE_TAIL` reservation, 64 KiB delta-gated glibc `malloc_trim(0)`, full `HeapProfiler` shared-source accounting, and bounded Debug bytecode dumps. Post-compile heap drops **51.5%–58.7%** vs `turbo.7` (**45.8%–54.0%** below stock QuickJS-NG) on `acorn.bundle.js`, `prettier.bundle.js`, and `typescript-compiler.js`.
- **Multi-platform interpreter, MinGW arena & debugger guards**: 5–16 way native PIC with a runtime Megamorphic Stub Cache (MSC), Wave 2 native slow-opcode fast paths, and expanded CVM fast segments cut `micro56` latency **8.5%–16.9%** across all four native cohorts. MinGW's 96 B arena bucket retains one empty page for the default CLI allocator while preserving immediate release for custom `JS_NewRuntime2` allocators. Permanent contract tests (`interpreter-debugger-overlay-contract` and the Turbo fast-path attach/detach matrix) guard debugger isolation with zero compile overhead when `QJS_DEBUGGER=OFF`.
- **Realm & RegExp policy** (retained from `turbo.7`): Promise reaction jobs use the handler's Realm and `JS_NewCFunctionData` callbacks use their creation context (`-DQJS_REALM_ISOLATION=OFF` restores caller-context behavior). RegExp literals with up to 254 explicit captures keep their v29 encoding; 255–65,535 captures use the extended format.

## Performance

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,400.8 | 35.70 | 129.88 | 156.3 |
| Linux ARM64 | 1,368.6 | 57.62 | 210.49 | 157.5 |
| Windows x64 MSVC | 2,208.0 | 39.53 | 142.97 | 185.7 |
| Windows x64 MinGW | 2,335.5 | 37.26 | 133.28 | 185.9 |

The December 3, 2026 measurements compare six configurations on each host (`turbo.8` default and density, `turbo.7`, stock QuickJS-NG `0.17.0`, Bellard QuickJS `2026-06-04`, and Node `24.13.0 --jitless`). On Windows MSVC, stock NG completed 16 of 17 JetStream cases at its default stack limit; the report includes a separate 2 MiB comparison (Turbo 143.54 ms vs NG 285.00 ms). [Per-workload results, methods and binary hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.8/vm/docs/benchmarks/turbo.8/BENCHMARK-turbo.8.md) · [Audit summary](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.8/vm/docs/benchmarks/turbo.8/AUDIT-SUMMARY-turbo.8.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)
