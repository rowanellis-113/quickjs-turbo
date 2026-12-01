---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.17.0-turbo.7

QuickJS-Turbo ships native interpreter backends for Linux x86-64, Linux ARM64, Windows x64 and Intel macOS, plus a portable interpreter for Apple Silicon. The public C API uses QuickJS-NG 0.17.0 at revision 7b5f588e0f. [Release SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.7)

## Build and embed

Build from the vm directory with CMake 3.20 or later. Installed SDKs export the CMake target `quickjs-turbo::qjs`. The Chrome DevTools inspector is optional and defaults to off.

```sh
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo
```

[Build and embedding guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.7/vm/docs/architecture/common/BUILDING.txt) · [Inspector guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.7/vm/docs/architecture/common/CDP-DEBUGGING.md)

## Runtime changes

Promise reaction jobs use the handler's Realm, and callbacks created by JS_NewCFunctionData use their creation context. Embedders can select the earlier caller-context behavior with `-DQJS_REALM_ISOLATION=OFF`. Use the same setting when generating and consuming a pre-generated SDK.

RegExp literals with up to 254 explicit captures keep their v29 encoding. Patterns with 255–65,535 captures use an extended representation and require a reader that supports it.

## Performance

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,375.2 | 39.06 | 131.37 | 156.7 |
| Linux ARM64 | 1,336.4 | 69.40 | 219.46 | 157.5 |
| Windows x64 · MSVC /MT | 2,166.2 | 43.64 | 146.11 | 185.6 |
| Windows x64 · MinGW | 2,320.2 | 41.54 | 135.58 | 185.9 |

The December 1 measurements compare seven configurations on each host, including Node 24.13.0 with `--jitless` and Bellard QuickJS 2026-06-04. On Windows MSVC, stock NG completed 16 of 17 JetStream cases at its default stack limit. The report includes a separate 2 MiB comparison. [Per-workload results, methods and binary hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.7/vm/docs/benchmarks/turbo.7/BENCHMARK-turbo.7.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)
