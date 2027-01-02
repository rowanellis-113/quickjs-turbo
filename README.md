<div align="center">

# ⚡ QuickJS-Turbo

**JavaScript engine for embedded runtimes.**

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Stability](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/stability.yml?branch=main&label=stability)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/stability.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Quick Start](#quick-start) · [Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/) · [SDKs](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6) · [WebAssembly](#webassembly-wasm32_turbo) · [Docs](docs/docs/quickjs-turbo.md)

</div>

## Why QuickJS-Turbo

Stock QuickJS is small and easy to embed, but slow on hot code. V8 is fast, but brings a large build and high baseline memory. QuickJS-Turbo sits between them:

- **QuickJS-NG `0.18.0` C ABI at 3–4× the speed:** Link `libqjs` against existing `quickjs.h` hosts on Linux, macOS, Windows, Android, and WASI.
- **Host-controlled memory and cold start:** Cap heap per runtime with `JS_SetMemoryLimit`, plug in custom allocators (`JS_NewRuntime2`), and load QBC v2 bytecode on demand.
- **One binary for JIT and no-JIT hosts:** Run `TJIT + RJIT` by default, or switch to the Tier-0 register interpreter via `--no-jit` / `QJS_TURBO_OPT_JIT_OFF` where executable pages are disallowed (still 1.7–2.5× faster than NG).

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-overview-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-overview-light.svg" />
  <img alt="QuickJS-Turbo v0.18.0-turbo.6 benchmark overview" src="vm/docs/architecture/common/assets/bench-overview-dark.svg" width="880" />
</picture>
</div>

## Benchmarks

On Linux x86-64, JIT raises the median V8-v7 score from 2,291.3 to **3,839.8** (`1.68×`) and peak process RSS from **182.6 to 208.5 MiB**. With `--no-jit`, the same binary scores **1.97×** QuickJS-NG `0.18.0`.

### Native targets

| V8-v7 ↑ | Default | JIT off | NG 0.18.0 | Default / off | Default / NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 3,839.8 | 2,291.3 | 1,160.6 | 1.68× | 3.31× |
| Linux ARM64 | 2,288.0 | 1,292.7 | 712.4 | 1.77× | 3.21× |
| macOS ARM64 | 5,251.7 | 2,860.9 | 1,562.4 | 1.84× | 3.36× |
| macOS x86-64 | 3,260.1 | 2,075.9 | 1,017.8 | 1.57× | 3.20× |
| Windows x64 MSVC | 3,558.2 | 2,179.7 | 883.4 | 1.63× | 4.03× |
| Windows x64 MinGW | 3,841.8 | 2,294.4 | 1,071.2 | 1.67× | 3.59× |
| Android x86-64 | 3,764.5 | 2,336.0 | 1,180.5 | 1.61× | 3.19× |
| Android ARM64 | 2,252.8 | 1,280.0 | 751.3 | 1.76× | 3.00× |

### WebAssembly (`WASM32_TURBO`)

| V8-v7 ↑ | Default | JIT off | NG 0.18.0 | Default / off | Default / NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| WASI · Wasmtime 48 | 1,052.0 | 1,055.0 | 752.0 | 0.997× | 1.40× |
| WASI · Node.js 24 | 1,319.0 | 1,272.0 | 943.0 | 1.04× | 1.40× |

Standalone `WASM32_TURBO` runs Tier-0 under `AUTO`. A host can bind a Layer 2 compiler via `QJS_WasmJitBindHost` (used by Node.js 24 above: `Micro 56` drops from 60.30 to 46.42 ns/op, `1.30×` vs JIT off). Without a bridge, set `QJS_WASM_JIT=1` to run the Layer 1 register interpreter.

Native medians use four runs per mode and WASI medians use three. Android binaries ran on Linux with static Bionic.

<a id="real-world-js--100-npm-packages"></a>
<a id="npm100"></a>

### 100 npm packages

Geometric mean runtime across packages whose output digest matched Node.js. On Node.js WASI, JIT off was faster on this short-lived suite. Windows CRLF line endings changed the `ini` digest on Windows and Node.js WASI, leaving 99 matches.

| Host | Default ms ↓ | JIT off ms ↓ | NG ms ↓ | Faster than NG |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 21.09 | 33.36 | 45.22 | 95/100 |
| Linux ARM64 | 38.03 | 52.97 | 65.70 | 90/100 |
| Wasmtime 48 | 55.42 | 55.52 | 71.54 | 96/100 |
| Node.js 24 WASI | 79.05 | 72.67 | 96.84 | 69/99 |

[Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#benchmarks) · [Package timings](https://rowanellis-113.github.io/quickjs-turbo/#packages) · [All 8 npm hosts](vm/docs/benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md#100-npm-packages) · [turbo.6 report & C → JS calls](vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) · [Reproduce](#reproduce)

## Quick Start

Run a script via Docker (POSIX shells and PowerShell):

```sh
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo --no-jit app.js
```

Or download a [v0.18.0-turbo.6 SDK](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6) for Linux, macOS, Windows, or Android (`libqjs`, `qjs`, `qjsc`, headers, and CMake config), set `CMAKE_PREFIX_PATH`, and link:

```cmake
find_package(quickjs-turbo CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

```c
#include "quickjs.h"
#include "quickjs-turbo.h"

int main(void) {
    /* Optional: QJS_SetTurboDefaults(QJS_TURBO_OPT_JIT_OFF); */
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

`qjsc` emits QBC v2 for scripts and ES modules by default; pass `--legacy-bytecode` for QuickJS-NG v29 readers. [CMake consumer example](vm/tests/common/consumer) · [Build and embed guide](vm/docs/architecture/common/BUILDING.md)

<details>
<summary>Build from source</summary>

Requires CMake `3.20+`, Ninja, and Python `3.9+` (`3.10+` on Linux, Windows, and Android). Pass `-DQJS_USE_PREGEN_ASM=ON` with a matching assembly bundle to build without Python.

```sh
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/release --parallel
```

To build as a subproject, replace `find_package` with `add_subdirectory(vendor/quickjs-turbo/vm)`. Check `backend_name` via `QJS_GetTurboInfo(rt, &info)` or `interpreter-backend.json`. `AUTO` selects `PORTABLE` for shared builds, Debug builds without `NDEBUG`, and non-Ninja generators without `QJS_USE_PREGEN_ASM=ON`.

</details>

<details>
<summary>Docker REPL and Chrome DevTools debugger</summary>

```sh
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -m app.mjs -- arg1
docker run --rm --network=none -v "${PWD}:/work:ro" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -it -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo

# Loopback-only inspector (open chrome://inspect -> localhost:9229)
docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" \
  ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js
```

On Linux, add `-u "$(id -u):$(id -g)"` when writing files to `/work`. The image has no C compiler; use `qjsc -o` to emit bytecode as C source (`docker run --rm --entrypoint /usr/local/bin/qjsc -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -o /work/app.c /work/app.js`).

</details>

<a id="highlights"></a>

## How it works

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/how-it-works-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/how-it-works-light.svg" />
  <img alt="QuickJS-Turbo architecture: quickjs.h and QBC v2, Tier-0 register VM, TJIT and RJIT, and WASM32_TURBO" src="vm/docs/architecture/common/assets/how-it-works-dark.svg" width="880" />
</picture>
</div>

- **Memory limits:** Set a per-runtime cap with `JS_SetMemoryLimit`. Custom allocators (`JS_NewRuntime2`) can opt in to fast pools with `QJS_TURBO_OPT_FAST_POOLS_ON`; a nonzero limit caps pool growth. Call `JS_PurgePropertyIC` to release idle pools between requests.
- **Cold start (QBC v2):** Functions load from bytecode on first call. In a [turbo.3 test](vm/docs/releases/v0.18.0-turbo.3.md) touching 5% of a 1,000-module bundle, boot heap dropped from 3.76 to 1.45 MiB and load time from 2.88 to 0.57 ms compared with legacy bytecode.
- **W^X hosts:** Native JIT pages switch between writable and executable access (Linux x86-64 supports CET-IBT). If your host forbids executable allocations, [disable JIT before runtime creation](docs/docs/quickjs-turbo.md#upgrading-from-turbo4--turbo5) or build with `-DQJS_BASELINE_JIT=OFF`.
- **Chrome DevTools:** Build with `-DQJS_DEBUGGER=ON`, run `qjs --inspect-brk app.js`, and open `chrome://inspect`. WASI and browser hosts forward CDP frames over a host bridge. ([Native guide](vm/docs/architecture/common/CDP-DEBUGGING.md) · [WASI bridge](vm/docs/architecture/wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration) · [Screenshot](vm/docs/architecture/common/assets/cdp-inspector.webp))

[Execution tiers and ABI](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Memory management](vm/docs/architecture/common/HYBRID-GC.md) · [WASI and browser builds](vm/docs/architecture/wasm/WASM32-TURBO.md)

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

Native builds support ASan/UBSan and arena poisoning with `-DQJS_SANITIZE_NATIVE_VM=ON`. `WASM32_TURBO` supports UBSan-trap under `AUTO`. TSan/MSan and `FORCE_GC_AT_MALLOC` select `PORTABLE` ([STABILITY-TESTING.md](vm/docs/architecture/common/STABILITY-TESTING.md)).

</details>

<a id="reproduce-benchmarks"></a>

## Reproduce

Repeat the [same-binary test](vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md#reproduce-the-measurements) or run the multi-suite harness from the repository root (`--ng-src .` selects bundled NG `0.18.0`; the runner defaults to NG `0.19.0`):

```sh
python3 vm/tools/common/bench/bootstrap.py --suite v8,micro56,jetstream --mode native --ng-src .
```

Quick Micro 56 run in Docker (choose a free CPU on your host):

```sh
docker run --rm --cpuset-cpus=2 -v "${PWD}:/src" -v qjs-bench-cache:/cache \
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite micro56 --mode native --ng-src /src
```

[Runner options](vm/tools/common/bench/README.md) · [Multiplatform JSON](vm/docs/benchmarks/turbo.6/multiplatform-summary.json) · [Linux mode JSON](vm/docs/benchmarks/turbo.6/linux.json) · [Wasmtime mode JSON](vm/docs/benchmarks/turbo.6/wasm.json) · [macOS ARM64](vm/docs/benchmarks/turbo.6/macos-arm64.json) · [macOS x86-64](vm/docs/benchmarks/turbo.6/macos-x86_64.json)

## Documentation

[Release notes](vm/docs/releases/v0.18.0-turbo.6.md) · [Production and security](vm/docs/architecture/common/PRODUCTION.md) · [Architecture index](vm/docs/architecture/common/README.md) · [Upstream manual](docs/docs/intro.md)

<details>
<summary>Archived benchmarks (turbo.4 interpreter and Node --jitless · turbo.9 compiler heap)</summary>

#### `v0.18.0-turbo.4` interpreter vs Node.js 24 `--jitless` (Linux x86-64, Ryzen 3 3300X, CPU 2)

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-17 ms ↓ | Peak RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,397.2 | 35.15 | 126.13 | 172.1 |
| Node v24.13.0 --jitless | 2,285.6 | 38.59 | 120.19 | 463.3 |
| Bellard QuickJS 2026-06-04 | 1,419.7 | 56.70 | 194.11 | 146.1 |
| QuickJS-NG 0.18.0 | 1,151.6 | 62.42 | 227.14 | 154.7 |

All four engines ran without a JIT. [turbo.4 report](vm/docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [turbo.4 npm100 archive](vm/docs/benchmarks/turbo.4/realworld-npm100.md) · [Earlier PR #64 JIT builds](vm/docs/benchmarks/turbo.5/BENCHMARK-turbo.5.md#development-builds-from-pr-64)

#### `v0.17.0-turbo.9` retained heap after compilation and `std.gc()`

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 0.73 MiB | 1.35 MiB | 1.47 MiB | −45.8% / −50.4% |
| `prettier.bundle.js` | 2.45 MiB | 4.82 MiB | 5.28 MiB | −49.2% / −53.6% |
| `typescript-compiler.js` | 2.60 MiB | 5.66 MiB | 5.97 MiB | −54.0% / −56.4% |

</details>

---

MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)). Based on [QuickJS-NG](https://github.com/quickjs-ng/quickjs) and QuickJS by Fabrice Bellard and Charlie Gordon.
