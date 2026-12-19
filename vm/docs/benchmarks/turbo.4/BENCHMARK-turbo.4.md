# QuickJS-Turbo 0.18.0-turbo.4 candidate benchmarks

We measured the **turbo.4 candidate** on December 19, 2026. The two Macs ran [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c). The other six targets ran [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4). The [published turbo.3 SDKs](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.3) remain the current downloads.

[Measurement checks](AUDIT-SUMMARY-turbo.4.md) · [Non-macOS report](BENCHMARK-turbo.4-non-macOS.md) · [Per-case repeats](repeats-by-case.csv) · [Published turbo.3 report](../turbo.3/BENCHMARK-turbo.3.md)

## Eight targets

JetStream-17 body time fell by 0.23% to 1.07% across the seven native and Android targets. On Linux x86-64, latency across five C→JS cases rose 3.54% in 32 paired runs. On Linux ARM64 and Android, the initial Micro 56 slowdowns did not recur in 12-block repeats.

| Target | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream ms ↓ | JetStream vs turbo.3 | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](linux-x86_64.md) | 2,397.2 | 35.15 | 126.13 | -0.23% | 172.1 |
| [Linux ARM64](linux-aarch64.md) | 1,359.8 | 56.50 | 202.77 | -0.92% | 171.9 |
| [Android ARM64](android-arm64.md) | 1,286.2 | 51.19 | 219.26 | -1.07% | 173.1 |
| [Windows x64 MSVC](win64-msvc.md) | 2,173.0 | 38.73 | 138.16 | -0.44% | 205.0 |
| [Windows x64 MinGW](win64-mingw.md) | 2,328.1 | 36.27 | 125.75 | -0.93% | 205.1 |
| [macOS x86-64 (Intel)](macos-x86_64-pr56.md) | 2,087.1 | 44.43 | 143.27 | -0.90% | 184.5 |
| [macOS ARM64 (M1)](macos-arm64-pr56.md) | 3,496.8 | 21.48 | 77.91 | -0.28% | 163.3 |
| [WASI (Node.js)](wasm32-wasi.md) | 1,292.0 | 63.00 | 161.57 | -2.72% | — |
| [WASI (Wasmtime)](wasm32-wasi.md) | 1,021.0 | 72.07 | 181.05 | -1.74% | — |

JetStream uses 17 workloads on native targets and Android, and 11 on WASI. The percentage compares body time with turbo.3 on the same host. Micro 56 excludes `sort_bench`. Android ran static Bionic executables on Graviton2 under Linux. The two WASI rows use one module. Its linear memory and host RSS are reported separately.

Android V8-v7 was 2.75% lower in the main comparison and 0.43% lower in eight alternating pairs. Wasmtime V8-v7 was 3.31% lower in the first run and 1.29% lower in six pairs. The main table keeps the original results.

## Linux x86-64 controls

Ryzen 3 3300X · WSL2 · GCC 13.3 · CPU 2. The density configuration uses the same binary with `QJS_DISABLE_OWN_BYTECODE_TAIL=1` and `QJS_PROPERTY_IC_WARMUP=16`.

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-17 ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,397.2 | 35.15 | 126.13 | 172.1 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,387.9 | 35.24 | 126.42 | 172.1 |
| Node v24.13.0 --jitless | 2,285.6 | 38.59 | 120.19 | 463.3 |
| Bellard QuickJS 2026-06-04 | 1,419.7 | 56.70 | 194.11 | 146.1 |
| QuickJS-NG 0.18.0 | 1,151.6 | 62.42 | 227.14 | 154.7 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 2,391.8 | 35.21 | 126.70 | 172.2 |

## Calls from C into JavaScript

Each block contributes the geometric mean of five C→JS cases. The table shows the median in ns/call across the main blocks. It excludes `js_loop_closure_leaf`, which measures a loop inside JavaScript. The linked reports also show other aggregates. The three reactive cases in the Mac reports are a subset of those five cases.

| Target | Blocks | Turbo.3 | Candidate | Time change | NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](nsh-jscall-linux-x86_64.md) | 5 | 94.29 | 99.11 | +5.11% | 125.56 |
| [Linux ARM64](nsh-jscall-linux-aarch64.md) | 5 | 168.33 | 167.98 | -0.21% | 205.63 |
| [Android ARM64](nsh-jscall-android-arm64.md) | 5 | 166.41 | 165.03 | -0.83% | 205.76 |
| [Windows x64 MSVC](nsh-jscall-win64-msvc.md) | 5 | 165.84 | 167.36 | +0.91% | 184.54 |
| [Windows x64 MinGW](nsh-jscall-win64-mingw.md) | 5 | 115.77 | 115.97 | +0.18% | 153.34 |
| [macOS x86-64 (Intel)](nsh-jscall-macos-x86_64-pr56.md) | 6 | 126.04 | 123.80 | -1.78% | 160.58 |
| [macOS ARM64 (M1)](nsh-jscall-macos-arm64-pr56.md) | 30 | 95.41 | 94.92 | -0.51% | 110.34 |
| [WASI (Wasmtime)](nsh-jscall-wasm32-wasi.md) | 5 | 189.87 | 187.94 | -1.02% | 194.99 |

The [20- and 32-pair comparisons](calls.csv) alternate the two versions. On Linux x86-64, the candidate took longer in 27 of 32 pairs. On MSVC, `mount_component` took 3.96% longer in the repeat. Both ARM targets ran the mount case faster in all 20 pairs.

## npm100

All 100 package digests matched the Node.js reference on Linux x86-64, Wasmtime and Node WASI. The table shows geometric mean body times across two blocks in opposite order. Stock NG is QuickJS-NG 0.18.0. This run did not include turbo.3.

| Host | Turbo ms ↓ | Portable ms ↓ | NG ms ↓ | vs NG ↑ | Faster than NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 32.345 | 33.269 | 45.581 | 1.41× | 97/100 |
| Wasmtime 48 | 57.450 | 62.117 | 73.433 | 1.28× | 93/100 |
| Node.js 24 WASI | 92.932 | 115.914 | 122.286 | 1.32× | 85/100 |

[Linux and WASI package results](realworld-npm100.md) · [Per-package medians](raw/realworld-npm100-raw.json). The separate [Apple M1 run](macos-arm64-pr56.md) also matched all 100 digests. It measured 19.080 ms for the candidate and 19.091 ms for turbo.3. Intel macOS did not run npm100.

## WebAssembly

Each pair lists Node.js 24 WASI first and Wasmtime 48 second. The candidate module is 533.9 KiB after `wasm-opt -Oz` and gzip, 15.2 KiB (2.9%) larger than Portable. The timings use the original modules.

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-11 ms ↓ | -Oz + gzip KiB ↓ | V8 linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Turbo.4 candidate | 1,292.0 / 1,021.0 | 63.00 / 72.07 | 161.57 / 181.05 | 533.9 | 95.25 |
| Portable | 1,188.0 / 923.0 | 73.50 / 89.01 | 170.33 / 196.47 | 518.7 | 95.00 |
| QuickJS-NG 0.18.0 | 924.0 / 743.0 | 84.44 / 104.81 | 232.22 / 260.36 | 381.8 | 94.81 |
| Bellard 2026-06-04 | 923.0 / 795.0 | 91.40 / 109.28 | 215.22 / 245.74 | 316.9 | 127.81 |

[Module hashes, linear memory and Wasmtime RSS](wasm32-wasi.md) · [Individual runs](raw/wasm32-wasi-samples.json)

## Historical comparisons

The following measurements come from [the turbo.9 archive](../turbo.9/). We did not rerun them for this candidate.

### Real-World Web Frameworks & JSON Date (6 Balanced CPU-2 Blocks)

| Platform | Orders Geomean QPS vs t.8 ↑ | Orders vs Stock NG ↑ | Direct Orders µs ↓ | Hono µs ↓ | JSON `lastDate` µs ↓ (vs t.8 / Node) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | **+35.39%** | **1.73×** | 28.60 | 65.60 | **1.84** (10.75× t.8 / 3.42× Node) |
| Windows x64 MSVC `/MT` | **+61.33%** | **2.62×** | 23.70 | 57.70 | **1.62** (15.11× t.8 / 4.32× Node) |
| Windows x64 MinGW | **+52.48%** | **2.32×** | 22.30 | 54.30 | **1.76** (12.94× t.8 / 3.98× Node) |

### Whole-Bundle Compiler Memory (Linux x86-64, 4 Alternating Blocks)

| Bundle | Source | turbo.9 Heap ↓ | QuickJS-NG 0.17.0 Heap | Bellard 2026-06-04 Heap | RssAnon (t.9 / NG / Bellard) | Compile ms (t.9 / NG / Bellard) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 252.5 KiB | 766,840 B (-45.8% NG / -50.4% Bellard) | 1,414,400 B | 1,545,920 B | 1,500 / 2,256 / 2,178 KiB | 18.82 / 19.76 / 22.22 |
| `prettier.bundle.js` | 597.3 KiB | 2,568,544 B (-49.2% NG / -53.6% Bellard) | 5,052,696 B | 5,537,056 B | 4,220 / 7,768 / 8,280 KiB | 77.99 / 76.46 / 84.78 |
| `typescript-compiler.js` | 1,228.6 KiB | 2,726,872 B (-54.0% NG / -56.4% Bellard) | 5,932,392 B | 6,259,424 B | 3,992 / 8,160 / 9,228 KiB | 54.17 / 59.32 / 67.53 |
