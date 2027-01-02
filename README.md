<div align="center">

# ⚡ QuickJS-Turbo

**High-performance JavaScript for embedded runtimes.**

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Stability](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/stability.yml?branch=main&label=stability)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/stability.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Start](#quick-start "Quick Start") · [SDKs](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6) · [Benchmarks](#benchmarks) · [Docs](docs/docs/quickjs-turbo.md)

</div>

QuickJS-Turbo keeps the public C ABI of QuickJS-NG `0.18.0`. The host controls memory limits, allocation, runtime JIT policy (`--no-jit` / `QJS_TURBO_OPT_JIT_OFF`) and lazy bytecode loading. Supported native builds enable TJIT and RJIT by default; Wasm32 builds enable WJIT.

## Benchmarks

On Linux x86-64, enabling JIT in the same `turbo.6` binary raised the median V8-v7 score from 2,318.5 to 3,784.5 (**1.63×**, **3.30×** NG `0.18.0`). Median peak RSS rose from **182.6 to 208.5 MiB**.

| V8-v7 ↑ | Turbo default | Turbo JIT off | NG 0.18.0 | Default / off | Default / NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 3,784.5 | 2,318.5 | 1,146.5 | 1.63× | 3.30× |
| macOS ARM64 | 5,251.7 | 2,860.9 | 1,562.4 | 1.84× | 3.36× |
| macOS x86-64 | 3,260.1 | 2,075.9 | 1,017.8 | 1.57× | 3.20× |
| WASI · Wasmtime 48 | 1,027.0 | 1,041.0 | 747.0 | 0.99× | 1.37× |

We ran [`61fc72b1`](https://github.com/rowanellis-113/quickjs-turbo/commit/61fc72b19f715a79bb5ea832dac1a67f8a9b288c) on a Ryzen 3 3300X under WSL2, pinned to CPU 2, and [`f74ea02a`](https://github.com/rowanellis-113/quickjs-turbo/commit/f74ea02a0301e764e0e3998b09ede3cf0a86de79) on an Apple M1 iMac (`MACOS_ARM64`, [5-engine report](vm/docs/benchmarks/turbo.6/macos-arm64.md)) and an Intel Core i5-7360U MacBook Pro (`MACOS_X86_64`, [5-engine report](vm/docs/benchmarks/turbo.6/macos-x86_64.md)). The table shows medians of four alternating runs. On standalone Wasmtime 48 without an L2 host bridge, default `QJS_WASM_JIT=AUTO` stays on the `WASM32_TURBO` Tier-0 interpreter; see the [turbo.6 report](vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) for the Node.js 24 WASI Layer-2 comparison.

[Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/) · [turbo.6 report](vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) · [7-platform full suite](vm/docs/benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md) · [C → JS calls](vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md#calls-from-c-into-javascript) · [Reproduce](#reproduce-benchmarks)

<details>
<summary>Archive · turbo.4 interpreter and Node.js 24 --jitless</summary>

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-17 ms ↓ | Peak RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,397.2 | 35.15 | 126.13 | 172.1 |
| Node v24.13.0 --jitless | 2,285.6 | 38.59 | 120.19 | 463.3 |
| Bellard QuickJS 2026-06-04 | 1,419.7 | 56.70 | 194.11 | 146.1 |
| QuickJS-NG 0.18.0 | 1,151.6 | 62.42 | 227.14 | 154.7 |

Peak RSS covers the whole process during V8-v7. V8-v7 scores and peak RSS are medians of four runs on a Ryzen 3 3300X (WSL2, CPU 2). All four engines ran without a JIT.

[turbo.4 report](vm/docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [Earlier PR #64 JIT builds](vm/docs/benchmarks/turbo.5/BENCHMARK-turbo.5.md#development-builds-from-pr-64)

</details>

<a id="highlights"></a>

## Embedding

- **Many runtimes.** Set a budget with `JS_SetMemoryLimit`. With a custom allocator (`JS_NewRuntime2`), opt in to fast pools with `QJS_TURBO_OPT_FAST_POOLS_ON`. A nonzero limit stops pool growth. Call `JS_PurgePropertyIC` to release idle pools between requests.
- **Short-lived workers.** QBC v2 loads functions on demand. In a [turbo.3 cold-start test](vm/docs/releases/v0.18.0-turbo.3.md), the workload touched 5% of a 1,000-module bundle. Boot heap fell from 3.76 to 1.45 MiB and load time from 2.88 to 0.57 ms compared with legacy bytecode.
- **Restricted hosts.** Native JIT pages switch between writable and executable access. To avoid executable allocations, pass `QJS_TURBO_OPT_JIT_OFF` via `QJS_SetTurboDefaults` / `JS_SetRuntimeTurboOptions`, run `qjs --no-jit`, build with `-DQJS_BASELINE_JIT=OFF`, or launch with `QJS_BASELINE_JIT=0`. On Wasm32, set `QJS_WASM_JIT=0` or `QJS_TURBO_OPT_JIT_OFF` in the guest.

<details>
<summary>Archive · compiler heap in v0.17.0-turbo.9</summary>

Retained heap on Linux x86-64 after compilation and `std.gc()`.

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 0.73 MiB | 1.35 MiB | 1.47 MiB | −45.8% / −50.4% |
| `prettier.bundle.js` | 2.45 MiB | 4.82 MiB | 5.28 MiB | −49.2% / −53.6% |
| `typescript-compiler.js` | 2.60 MiB | 5.66 MiB | 5.97 MiB | −54.0% / −56.4% |

</details>

## Quick Start

Download a [v0.18.0-turbo.6 SDK](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6) for Linux, macOS, Windows or Android. Each SDK includes `libqjs`, `qjs` and `qjsc`.

`qjsc` now emits QBC v2 for scripts and ES modules. Use `--legacy-bytecode` for readers that expect QuickJS-NG v29.

Point `CMAKE_PREFIX_PATH` at the unpacked SDK and link your application.

```cmake
find_package(quickjs-turbo CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

<details>
<summary>Run a script with a 16 MiB runtime limit in C</summary>

```c
#include "quickjs.h"

int main(void) {
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    JS_SetMemoryLimit(rt, 16 * 1024 * 1024);

    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    const char src[] = "6 * 7";
    JSValue result = JS_Eval(ctx, src, sizeof(src) - 1, "app.js", JS_EVAL_TYPE_GLOBAL);
    int failed = JS_IsException(result);
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return failed;
}
```

[Complete CMake consumer](vm/tests/common/consumer) · [Build and embed](vm/docs/architecture/common/BUILDING.md)

</details>

<details>
<summary>Build from source</summary>

Build from the repository root with CMake `3.20+`, Ninja and Python `3.9+` (`3.10+` on Linux/Windows/Android). A matching assembly bundle with `QJS_USE_PREGEN_ASM=ON` lets you omit Python.

```sh
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/release --parallel
```

To build as a subproject, use `add_subdirectory(vendor/quickjs-turbo/vm)` in place of `find_package`. The target name stays the same.

Check `backend_name` with `QJS_GetTurboInfo(rt, &info)` or inspect `interpreter-backend.json`. `AUTO` selects `PORTABLE` for shared builds, Debug builds without `NDEBUG` and non-Ninja generators without `QJS_USE_PREGEN_ASM=ON`.

</details>

<details>
<summary>Docker · run a script, start a REPL or attach a debugger</summary>

```sh
# Execute a local JS or ES module file from disk (POSIX shells & Windows PowerShell)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -m app.mjs -- arg1

# Read-only mount without networking or interactive REPL
docker run --rm --network=none -v "${PWD}:/work:ro" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -it -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo

# Built-in Chrome DevTools debugger (loopback only, open chrome://inspect -> localhost:9229)
docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" \
  ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js
```

> On Linux, add `-u "$(id -u):$(id -g)"` when writing files to `/work`. The image has no C compiler. Use `qjsc` with `-o` to emit bytecode as C source (`docker run --rm --entrypoint /usr/local/bin/qjsc -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -o /work/app.c /work/app.js`).

</details>

## Chrome DevTools Inspector

Build with `-DQJS_DEBUGGER=ON`, run `qjs --inspect-brk app.js` and open `chrome://inspect`. WASI and browser hosts forward CDP messages through a host bridge.

[Native debugger](vm/docs/architecture/common/CDP-DEBUGGING.md) · [WASI bridge](vm/docs/architecture/wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration) · [Screenshot](vm/docs/architecture/common/assets/cdp-inspector.webp)

## How it works

Native builds start in the interpreter. TJIT compiles hot JavaScript functions and loops. RJIT handles eligible regular expressions. Linux x86-64 supports CET-IBT.

`quickjs.h` defines the upstream API. `quickjs-turbo.h` adds runtime controls. [Execution tiers and ABI](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Memory management](vm/docs/architecture/common/HYBRID-GC.md)

## Platforms

<details>
<summary>Native backends, toolchains and portable fallback</summary>

| Target | Arch | Backend | Toolchains |
| --- | --- | --- | --- |
| Linux | `x86-64` | `LINUX_X86_64` | GCC 13+ (`manylinux_2_28` glibc, Alpine `musl`, `-fPIC`) |
| Linux | `ARM64` | `LINUX_AARCH64` | GCC 13+ (`manylinux_2_28` glibc, Alpine `musl`, `-fPIC`) |
| Android | `arm64-v8a` | `ANDROID_ARM64` | NDK r26+ (CI: r29, Clang) |
| Android | `x86_64` | `ANDROID_X86_64` | NDK r26+ (CI: r29, Clang) |
| Windows | `x64` | `WIN_X86_64` | MSVC (`/MD`, `/MT`), MinGW |
| macOS | `x86-64` | `MACOS_X86_64` | Apple Clang |
| macOS | `ARM64` | `MACOS_ARM64` | Apple Clang |
| WebAssembly | `wasm32` | `WASM32_TURBO` | WASI SDK, Emscripten |
| Other / Fallback | Any | `PORTABLE` | Auto-fallback (other ABIs, shared, TSan/MSan, GC stress) |

> Native builds support ASan/UBSan and arena poisoning with `-DQJS_SANITIZE_NATIVE_VM=ON`. `WASM32_TURBO` supports UBSan-trap under `AUTO`. TSan/MSan and `FORCE_GC_AT_MALLOC` select `PORTABLE` ([STABILITY-TESTING.md](vm/docs/architecture/common/STABILITY-TESTING.md)).

</details>

## WebAssembly · `WASM32_TURBO`

Both `WASM32_TURBO` and Wasm32 `PORTABLE` support WJIT. Under default `QJS_WASM_JIT=AUTO`, standalone `WASM32_TURBO` stays on the zero-overhead Tier-0 split-loop interpreter until a host binds a Layer-2 compiler callback (`QJS_WasmJitBindHost`) to emit WebAssembly modules; passing `QJS_WASM_JIT=1` or running on Wasm32 `PORTABLE` activates the Layer-1 register IR.

[WASI and browser builds](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI measurements](vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md)

<a id="real-world-js--100-npm-packages"></a>

<a id="npm100"></a>

## 100 npm packages

In the [turbo.4 interpreter run](vm/docs/benchmarks/turbo.4/realworld-npm100.md), all 100 digests matched Node.js on Linux x86-64 and both WASI hosts. Times are geometric means of package medians from two blocks in opposite order. NG is QuickJS-NG 0.18.0.

| Host | Turbo ms ↓ | Portable ms ↓ | NG ms ↓ | vs NG ↑ | Faster than NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 32.345 | 33.269 | 45.581 | 1.41× | 97/100 |
| Wasmtime 48 | 57.450 | 62.117 | 73.433 | 1.28× | 93/100 |
| Node.js 24 WASI | 92.932 | 115.914 | 122.286 | 1.32× | 85/100 |

[Package timings and output checks](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

## Reproduce Benchmarks

Repeat the [same-binary test](vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md#reproduce-the-measurements) to measure the runtime switch. For separate JIT and interpreter builds, run the following from the repository root. `--ng-src .` selects the bundled NG 0.18.0. The runner defaults to NG 0.19.0.

```sh
python3 vm/tools/common/bench/bootstrap.py --suite v8,micro56,jetstream --mode native --ng-src .
```

For a quick Micro 56 run with Docker, choose an available CPU on your host.

```sh
docker run --rm --cpuset-cpus=2 -v "${PWD}:/src" -v qjs-bench-cache:/cache \
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite micro56 --mode native --ng-src /src
```

[Runner options](vm/tools/common/bench/README.md) · [Linux samples](vm/docs/benchmarks/turbo.6/linux.json) · [WASI samples](vm/docs/benchmarks/turbo.6/wasm.json) · [macOS ARM64 samples](vm/docs/benchmarks/turbo.6/macos-arm64.json) · [macOS x86-64 samples](vm/docs/benchmarks/turbo.6/macos-x86_64.json)

## Documentation

[Release notes](vm/docs/releases/v0.18.0-turbo.6.md) · [Production and security](vm/docs/architecture/common/PRODUCTION.md) · [Architecture index](vm/docs/architecture/common/README.md) · [Upstream manual](docs/docs/intro.md)

---

MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)). Based on [QuickJS-NG](https://github.com/quickjs-ng/quickjs) and QuickJS by Fabrice Bellard and Charlie Gordon.
