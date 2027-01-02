# QuickJS-Turbo v0.18.0-turbo.6 across Linux, Android, Windows and WASI

On January 2, 2027, we tested [`61fc72b1`](https://github.com/rowanellis-113/quickjs-turbo/commit/61fc72b19f715a79bb5ea832dac1a67f8a9b288c) in six native configurations and two WASI hosts. Each row compares the same Turbo binary with its default settings and with JIT disabled, alongside QuickJS-NG `0.18.0` and Bellard QuickJS `2026-06-04`. The [release report](BENCHMARK-turbo.6.md) also covers macOS and a separate execution-mode test.

[Measurements and native binary hashes](multiplatform-summary.json) · [Workload data](workload-samples.json)

## Test hardware and toolchains

| Target | Backend | Host & CPU | Compiler / Runtime |
| --- | --- | --- | --- |
| Linux x86-64 | `LINUX_X86_64` | AMD Ryzen 3 3300X · WSL2 · CPU 2 | GCC 13.3 (`-O3 -DNDEBUG`) |
| Linux ARM64 | `LINUX_AARCH64` | AWS Graviton2 (`Neoverse-N1`) · CPU 1 | GCC 13 (`-O3 -DNDEBUG`) |
| Android x86-64 | `ANDROID_X86_64` | AMD Ryzen 3 3300X · WSL2 · static Bionic · CPU 2 | Android NDK r27c Clang 18.0.3 (API 29, 16 KB `PT_LOAD`) |
| Android ARM64 | `ANDROID_ARM64` | AWS Graviton2 (`Neoverse-N1`) · static Bionic · CPU 1 | Android NDK r27c Clang 18.0.3 (API 29, 16 KB `PT_LOAD`) |
| Windows x64 MSVC | `WIN_X86_64` | AMD Ryzen 3 3300X · Windows · CPU 2 | MSVC 19.50 (`/O2 /MD`; Bellard uses same-host MinGW peer) |
| Windows x64 MinGW | `WIN_X86_64` | AMD Ryzen 3 3300X · Windows · CPU 2 | MinGW GCC 13.1.0 (`-O3 -DNDEBUG`) |
| WASM · Wasmtime 48 | `WASM32_TURBO` | AMD Ryzen 3 3300X · WSL2 · CPU 2 | WASI SDK 34.0 Clang 23.1 · Wasmtime 48.0.11 (standalone `AUTO` Tier-0) |
| WASM · Node.js 24 L2 | `WASM32_TURBO` | AMD Ryzen 3 3300X · Windows · CPU 2 | WASI SDK 34.0 Clang 23.1 · Node.js `v24.13.0` + `wasi-jit-host.mjs` (Layer-2) |

## How to read the results

| Workload | Native blocks | WASI blocks | Unit |
| --- | ---: | ---: | --- |
| V8-v7 | 4 | 3 | Median score, higher is better |
| Micro 56 | 4 | 3 | ns/op, excluding `sort_bench` |
| JetStream | 2 | 3 | ms, 17 cases on native targets and 11 on WASI |
| Call harness | 8 | 6 on Wasmtime only | ns, including the JS loop |
| 100 npm packages | 2 | 2 | ms, geometric mean over matching outputs |

We alternated engine order on each host. The Android runs used static Bionic binaries on Linux hosts. They measure those builds on the listed CPUs, not performance on a phone. Peak memory covers the whole process during V8-v7. The WASI suite did not record peak memory.

## Default mode versus JIT off

| Target | V8-v7 ↑ | Default / off | Micro 56 ns/op ↓ | JetStream ms ↓ | Peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 3,839.8 | 1.676× | 19.24 | 79.94 | 208.5 |
| Linux ARM64 (Graviton2) | 2,288.0 | 1.770× | 27.31 | 154.27 | 209.3 |
| Android x86-64 | 3,764.5 | 1.612× | 19.94 | 81.95 | 199.1 |
| Android ARM64 (Graviton2) | 2,252.8 | 1.760× | 25.80 | 158.58 | 199.5 |
| Windows x64 MSVC | 3,558.2 | 1.632× | 23.44 | 81.51 | 204.2 |
| Windows x64 MinGW | 3,841.8 | 1.674× | 20.17 | 73.26 | 205.3 |
| WASI · Wasmtime 48 (AUTO Tier-0) | 1,052.0 | 0.997× | 68.18 | 162.65 | — |
| WASI · Node.js 24 (wasi-jit-host L2) | 1,319.0 | 1.037× | 46.42 | 144.23 | — |

Across the six native rows, the default V8-v7 score was 1.61–1.77× the score with JIT off. Peak memory rose by 21.4–27.2 MiB. Within WASI, the effect depended on the host and workload.

On Windows MSVC, NG reached its stack limit on `prettier-wtb`. On the 16 shared JetStream cases, Turbo took 73.93 ms and NG took 264.16 ms. The 17-case Turbo figure includes `prettier-wtb`.

## Results by platform

### Six native and Android targets

| Target | Engine | V8-v7 ↑ (min–max) | Peak RSS MiB ↓ | Micro56 ns/op ↓ | JetStream-17 ms ↓ | Six cases ns ↓ | 100 npm packages ms ↓ (pkgs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | **default (TJIT+RJIT)** | 3,839.8 (3795-3856) | 208.5 | 19.24 | 79.94 | 66.61 | 21.09 (100) |
| Linux x86-64 | `--no-jit` (TVM) | 2,291.3 (2276-2309) | 182.6 | 33.95 | 134.86 | 85.97 | 33.36 (100) |
| Linux x86-64 | QuickJS-NG 0.18.0 | 1,160.6 (1159-1163) | 154.5 | 61.50 | 223.40 | 105.34 | 45.22 (100) |
| Linux x86-64 | Bellard 2026-06-04 | 1,324.2 (1314-1326) | 146.1 | 59.67 | 200.57 | 95.43 | 40.69 (99) |
| Linux ARM64 (Graviton2) | **default (TJIT+RJIT)** | 2,288.0 (2257-2291) | 209.3 | 27.31 | 154.27 | 113.11 | 38.03 (100) |
| Linux ARM64 (Graviton2) | `--no-jit` (TVM) | 1,292.7 (1289-1296) | 182.1 | 53.58 | 216.97 | 148.42 | 52.97 (100) |
| Linux ARM64 (Graviton2) | QuickJS-NG 0.18.0 | 712.4 (711-714) | 155.1 | 103.91 | 345.78 | 173.61 | 65.70 (100) |
| Linux ARM64 (Graviton2) | Bellard 2026-06-04 | 838.2 (836-841) | 147.4 | 96.50 | 300.05 | 158.94 | 57.17 (99) |
| Android x86-64 | **default (TJIT+RJIT)** | 3,764.5 (3748-3772) | 199.1 | 19.94 | 81.95 | 63.76 | 21.39 (100) |
| Android x86-64 | `--no-jit` (TVM) | 2,336.0 (2327-2344) | 177.7 | 32.32 | 137.61 | 80.81 | 32.23 (100) |
| Android x86-64 | QuickJS-NG 0.18.0 | 1,180.5 (1177-1185) | 155.4 | 52.87 | 224.91 | 108.72 | 42.27 (100) |
| Android x86-64 | Bellard 2026-06-04 | 1,370.7 (1365-1377) | 146.6 | 60.84 | 200.71 | 88.93 | 37.64 (99) |
| Android ARM64 (Graviton2) | **default (TJIT+RJIT)** | 2,252.8 (2236-2265) | 199.5 | 25.80 | 158.58 | 117.12 | 38.99 (100) |
| Android ARM64 (Graviton2) | `--no-jit` (TVM) | 1,280.0 (1277-1283) | 177.5 | 51.28 | 224.02 | 154.31 | 52.79 (100) |
| Android ARM64 (Graviton2) | QuickJS-NG 0.18.0 | 751.3 (745-758) | 155.4 | 80.84 | 335.15 | 161.72 | 62.10 (100) |
| Android ARM64 (Graviton2) | Bellard 2026-06-04 | 858.3 (856-860) | 146.5 | 100.82 | 299.63 | 144.32 | 55.30 (99) |
| Windows x64 MSVC | **default (TJIT+RJIT)** | 3,558.2 (3543-3564) | 204.2 | 23.44 | 81.51 | 99.81 | 21.94 (99) |
| Windows x64 MSVC | `--no-jit` (TVM) | 2,179.7 (2176-2184) | 180.6 | 38.61 | 136.24 | 122.10 | 33.77 (99) |
| Windows x64 MSVC | QuickJS-NG 0.18.0 | 883.4 (881-885) | 191.2 | 96.65 | — (16/17) | 156.34 | 59.39 (98) |
| Windows x64 MSVC | Bellard 2026-06-04 | 1,222.9 (1220-1224) | 178.3 | 71.97 | 218.35 | 117.78 | 43.81 (98) |
| Windows x64 MinGW | **default (TJIT+RJIT)** | 3,841.8 (3789-3864) | 205.3 | 20.17 | 73.26 | 75.40 | 19.62 (99) |
| Windows x64 MinGW | `--no-jit` (TVM) | 2,294.4 (2288-2298) | 180.6 | 35.67 | 127.89 | 95.00 | 30.19 (99) |
| Windows x64 MinGW | QuickJS-NG 0.18.0 | 1,071.2 (1071-1073) | 190.4 | 74.31 | 246.62 | 125.48 | 48.30 (99) |
| Windows x64 MinGW | Bellard 2026-06-04 | 1,204.5 (1203-1207) | 178.6 | 72.05 | 219.09 | 118.06 | 43.59 (98) |

### WebAssembly WASI (Wasmtime 48 standalone `AUTO` vs Node.js 24 Layer-2)

| Host | Engine | V8-v7 ↑ | Micro56 ns/op ↓ | JetStream-11 ms ↓ | Six cases ns ↓ | 100 npm packages ms ↓ (pkgs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Wasmtime 48.0.11 | **default (`AUTO` Tier-0)** | 1,052.0 | 68.18 | 162.65 | 158.00 | 55.42 (100) |
| Wasmtime 48.0.11 | `--no-jit` (`QJS_WASM_JIT=0`) | 1,055.0 | 68.17 | 163.59 | 157.23 | 55.52 (100) |
| Wasmtime 48.0.11 | QuickJS-NG 0.18.0 | 752.0 | 98.91 | 259.92 | 164.27 | 71.54 (100) |
| Wasmtime 48.0.11 | Bellard 2026-06-04 | 798.0 | 102.87 | 244.87 | 146.70 | 69.07 (99) |
| Node.js v24.13.0 | **default (`wasi-jit-host` L2)** | 1,319.0 | 46.42 | 144.23 | — | 79.05 (99) |
| Node.js v24.13.0 | `--no-jit` (`QJS_WASM_JIT=0`) | 1,272.0 | 60.30 | 142.77 | — | 72.67 (99) |
| Node.js v24.13.0 | QuickJS-NG 0.18.0 | 943.0 | 79.50 | 218.78 | — | 96.84 (99) |
| Node.js v24.13.0 | Bellard 2026-06-04 | 979.0 | 82.55 | 202.19 | — | 91.64 (97) |

## V8-v7 subtest breakdown (Turbo `default` / `--no-jit` / NG `0.18.0`)

| Target | Richards | DeltaBlue | Crypto | RayTrace | EarleyBoyer | RegExp | Splay | NavierStokes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Linux x86-64** | 2,690 / 1,324 / 745 | 2,401 / 1,237 / 793 | 3,631 / 1,645 / 907 | 4,404 / 3,257 / 1,350 | 3,438 / 2,716 / 1,889 | 4,636 / 2,288 / 377 | 5,842 / 4,196 / 3,098 | 4,980 / 3,408 / 2,050 |
| **Linux ARM64 (Graviton2)** | 1,124 / 720 / 461 | 1,014 / 700 / 478 | 2,840 / 856 / 501 | 2,842 / 2,244 / 1,003 | 1,867 / 1,610 / 1,184 | 2,358 / 1,348 / 219 | 3,321 / 2,566 / 2,158 | 5,508 / 1,448 / 1,068 |
| **Android x86-64** | 2,647 / 1,530 / 828 | 2,314 / 1,348 / 750 | 3,528 / 1,692 / 953 | 4,258 / 3,112 / 1,470 | 3,296 / 2,668 / 1,752 | 4,530 / 2,232 / 365 | 5,919 / 4,079 / 3,172 | 4,949 / 3,374 / 2,150 |
| **Android ARM64 (Graviton2)** | 1,136 / 720 / 579 | 1,014 / 701 / 552 | 2,835 / 838 / 538 | 2,699 / 2,115 / 1,028 | 1,784 / 1,574 / 1,114 | 2,346 / 1,364 / 213 | 3,332 / 2,626 / 2,064 | 5,475 / 1,434 / 1,162 |
| **Windows x64 MSVC** | 2,540 / 1,490 / 586 | 2,508 / 1,258 / 664 | 3,240 / 1,792 / 596 | 4,345 / 2,381 / 1,141 | 2,874 / 2,672 / 1,556 | 3,560 / 1,739 / 293 | 5,528 / 3,906 / 2,549 | 5,068 / 3,499 / 1,202 |
| **Windows x64 MinGW** | 2,540 / 1,462 / 659 | 2,562 / 1,299 / 638 | 3,246 / 1,656 / 872 | 4,524 / 2,580 / 1,358 | 3,351 / 2,872 / 1,764 | 4,463 / 2,112 / 353 | 6,638 / 4,548 / 2,891 | 5,068 / 3,445 / 1,944 |
| **WASM · Wasmtime 48** | 540 / 539 / 544 | 605 / 603 / 647 | 579 / 579 / 488 | 960 / 971 / 951 | 1,691 / 1,690 / 1,367 | 1,254 / 1,264 / 216 | 3,126 / 3,134 / 2,314 | 1,248 / 1,259 / 969 |
| **WASM · Node 24 L2** | 746 / 774 / 665 | 771 / 798 / 701 | 786 / 645 / 639 | 1,181 / 1,155 / 1,074 | 2,069 / 1,984 / 1,570 | 1,430 / 1,404 / 323 | 3,463 / 3,512 / 2,692 | 1,614 / 1,611 / 1,483 |

## JetStream-17 case medians (ms ↓, `default` / `--no-jit` / NG `0.18.0`)

| Case (ms ↓) | Linux x86-64 | Linux ARM64 (Graviton2) | Android x86-64 | Android ARM64 (Graviton2) | Windows x64 MinGW |
| --- | ---: | ---: | ---: | ---: | ---: |
| `Air` | 31.45 / 35.38 / 61.59 | 71.68 / 65.62 / 102.38 | 32.46 / 36.17 / 58.86 | 71.04 / 66.23 / 94.35 | 27.90 / 40.23 / 66.14 |
| `Babylon` | 49.01 / 77.77 / 95.10 | 115.93 / 97.78 / 124.52 | 49.68 / 74.20 / 95.74 | 114.62 / 98.39 / 120.85 | 47.48 / 65.45 / 99.31 |
| `FlightPlanner` | 21.00 / 36.71 / 62.86 | 38.15 / 56.22 / 84.70 | 21.56 / 35.47 / 59.24 | 37.76 / 57.69 / 86.19 | 18.10 / 34.20 / 62.51 |
| `acorn-wtb` | 1002.86 / 1875.73 / 2701.44 | 2225.02 / 2455.53 / 3888.20 | 997.61 / 1770.34 / 2693.82 | 2311.26 / 2470.57 / 3789.69 | 936.95 / 1566.24 / 2868.11 |
| `async-fs` | 58.07 / 105.24 / 228.72 | 139.86 / 179.31 / 357.73 | 62.63 / 111.28 / 212.60 | 146.64 / 186.64 / 344.13 | 60.63 / 112.36 / 249.07 |
| `bigint-noble-ed25519` | 92.59 / 157.73 / 247.80 | 180.68 / 251.74 / 363.69 | 96.01 / 156.75 / 234.30 | 186.76 / 259.92 / 363.59 | 90.47 / 152.70 / 253.69 |
| `cdjs` | 155.23 / 291.35 / 496.78 | 320.79 / 531.80 / 813.91 | 157.76 / 272.83 / 469.34 | 324.44 / 530.05 / 773.40 | 147.91 / 272.99 / 524.64 |
| `crypto` | 36.55 / 72.95 / 133.52 | 45.93 / 140.15 / 241.97 | 37.17 / 70.12 / 126.63 | 45.98 / 144.10 / 224.45 | 37.56 / 71.59 / 139.56 |
| `delta-blue` | 58.97 / 105.09 / 165.67 | 137.51 / 207.38 / 277.67 | 56.79 / 96.17 / 174.64 | 138.73 / 184.51 / 239.90 | 52.60 / 99.74 / 204.72 |
| `js-tokens` | 49.49 / 97.98 / 166.04 | 99.25 / 158.18 / 240.13 | 47.60 / 95.24 / 156.29 | 100.16 / 158.06 / 227.21 | 48.28 / 98.98 / 194.04 |
| `json-parse-inspector` | 41.00 / 50.85 / 75.07 | 45.73 / 55.58 / 116.95 | 40.24 / 48.49 / 101.54 | 44.57 / 56.45 / 143.54 | 29.05 / 36.63 / 110.13 |
| `json-stringify-inspector` | 19.06 / 17.78 / 112.33 | 21.13 / 24.61 / 186.01 | 22.43 / 40.11 / 136.52 | 27.23 / 43.98 / 203.24 | 11.67 / 18.76 / 117.42 |
| `lazy-collections` | 30.93 / 72.30 / 68.75 | 62.80 / 142.60 / 123.92 | 30.47 / 73.54 / 66.81 | 63.73 / 126.90 / 112.68 | 30.44 / 74.59 / 75.70 |
| `pdfjs` | 72.39 / 160.33 / 286.07 | 145.11 / 285.64 / 487.73 | 82.96 / 168.64 / 319.73 | 166.96 / 293.34 / 476.97 | 70.04 / 164.35 / 343.52 |
| `prettier-wtb` | 372.34 / 732.92 / 820.27 | 918.70 / 1079.57 / 1108.63 | 381.15 / 724.12 / 790.01 | 888.54 / 1092.81 / 1108.94 | 368.80 / 677.50 / 863.21 |
| `richards` | 71.11 / 131.76 / 235.59 | 159.77 / 245.15 / 382.39 | 72.17 / 113.48 / 208.45 | 160.80 / 245.25 / 304.61 | 76.10 / 117.84 / 267.49 |
| `typescript-octane` | 1660.31 / 2317.96 / 2607.36 | 3428.85 / 3631.92 / 3612.28 | 1633.99 / 2228.68 / 2721.06 | 3409.57 / 3624.86 / 3637.70 | 1428.91 / 2085.99 / 2748.34 |

## C → JS calls and the JavaScript loop

The first six numeric columns show Turbo defaults in ns. The last column includes all six cases, including `js_loop`, which stays inside JavaScript. For the five calls that cross the C boundary, see the [separate 32-block Linux test](BENCHMARK-turbo.6.md#calls-from-c-into-javascript).

| Target | `leaf_floor` | `closure_leaf` | `reactive_thunk` | `prop_getter` | `mount_component` | `js_loop` | **Geomean** (`def` / `off` / `NG` / `Bel`) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| **Linux x86-64** | 13.45 | 25.85 | 169.75 | 235.30 | 369.25 | 16.45 | **66.61** / 85.97 / 105.34 / 95.43 |
| **Linux ARM64 (Graviton2)** | 34.00 | 52.50 | 256.85 | 373.30 | 421.35 | 29.25 | **113.11** / 148.42 / 173.61 / 158.94 |
| **Android x86-64** | 13.45 | 25.30 | 176.95 | 235.15 | 286.90 | 16.55 | **63.76** / 80.81 / 108.72 / 88.93 |
| **Android ARM64 (Graviton2)** | 38.00 | 53.00 | 262.10 | 393.45 | 437.75 | 28.35 | **117.12** / 154.31 / 161.72 / 144.32 |
| **Windows x64 MSVC** | 42.40 | 42.30 | 262.30 | 325.65 | 405.10 | 16.00 | **99.81** / 122.10 / 156.34 / 117.78 |
| **Windows x64 MinGW** | 25.70 | 26.60 | 213.95 | 255.45 | 303.85 | 16.05 | **75.40** / 95.00 / 125.48 / 118.06 |
| **WASM · Wasmtime 48** | 43.90 | 45.00 | 348.85 | 462.40 | 882.00 | 55.25 | **158.00** / 157.23 / 164.27 / 146.70 |

### Five calls across the C boundary

The [workload data](workload-samples.json) records all six case times in each block. We exclude `js_loop_closure_leaf`, take the geometric mean of the five remaining times in each block and report the median across blocks. The Linux x86-64 result uses eight blocks here. The [32-block test](BENCHMARK-turbo.6.md#calls-from-c-into-javascript) ran separately.

| Target · ns/call ↓ | Default | JIT off | NG 0.18.0 | Bellard | Blocks |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 88.17 | 114.97 | 126.15 | 114.98 | 8 |
| Linux ARM64 | 148.41 | 189.23 | 206.17 | 190.61 | 8 |
| Android x86-64 | 83.57 | 106.70 | 130.76 | 105.43 | 8 |
| Android ARM64 | 155.60 | 198.17 | 195.83 | 172.77 | 8 |
| Windows x64 MSVC | 143.94 | 170.45 | 184.16 | 140.72 | 8 |
| Windows x64 MinGW | 102.74 | 126.72 | 150.81 | 141.06 | 8 |
| WASI · Wasmtime 48 | 195.13 | 193.46 | 194.08 | 170.06 | 6 |

## 100 npm packages

We checked output digests against Node.js. Win counts use packages with matching output on both engines. Each time covers matching packages with positive timings for that engine. The counts in parentheses above show how many timings contributed.

| Target | Digest parity vs Node | Turbo `default` ms ↓ | Turbo `--no-jit` ms ↓ | NG 0.18.0 ms ↓ | Bellard ms ↓ | `default` faster than NG | `default` faster than Bellard |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Linux x86-64** | 100/100 | **21.09** | 33.36 | 45.22 | 40.69 | 95/100 | 92/99 |
| **Linux ARM64 (Graviton2)** | 100/100 | **38.03** | 52.97 | 65.70 | 57.17 | 90/100 | 84/99 |
| **Android x86-64** | 100/100 | **21.39** | 32.23 | 42.27 | 37.64 | 94/100 | 92/99 |
| **Android ARM64 (Graviton2)** | 100/100 | **38.99** | 52.79 | 62.10 | 55.30 | 90/100 | 82/99 |
| **Windows x64 MSVC** | 99/100 (`ini` Win `os.EOL`) | **21.94** | 33.77 | 59.39 | 43.81 | 96/98 | 92/98 |
| **Windows x64 MinGW** | 99/100 (`ini` Win `os.EOL`) | **19.62** | 30.19 | 48.30 | 43.59 | 97/99 | 94/98 |
| **WASM · Wasmtime 48** | 100/100 | **55.42** | 55.52 | 71.54 | 69.07 | 96/100 | 94/99 |
| **WASM · Node.js 24 L2** | 99/100 (`ini` Win `os.EOL`) | **79.05** | 72.67 | 96.84 | 91.64 | 69/99 | 52/97 |

## WASI and compatibility notes

- **Wasmtime 48.** Without a host bridge, both modes ran Tier-0. V8-v7 scored 1,052 by default and 1,055 with JIT off. Bellard led the six-case call harness at 146.70 ns versus 158.00 ns for Turbo.
- **Node.js 24 WASI.** With `wasi-jit-host.mjs` bound, Layer 2 raised V8-v7 from 1,272 to 1,319 and cut Micro 56 from 60.30 to 46.42 ns/op. JetStream-11 took 144.23 ms versus 142.77 ms with JIT off. The package suite also took longer, 79.05 versus 72.67 ms.
- **Windows.** The `ini` package writes LF in the QuickJS shim and CRLF in the Windows Node.js reference. All four configurations agreed with each other. The mismatch accounts for Turbo’s 99/100 on both Windows builds and Node.js WASI on Windows. MSVC NG also reached its stack limit on `ajv`.
- **Bellard.** `p-queue` requires `DOMException` and failed on every target. On Node.js WASI, 98 packages matched the reference. The timer returned zero for `arktype`. The geometric mean and win count use the 97 positive timings.


## Workload data

[workload-samples.json](workload-samples.json) contains native Micro 56 medians, per-block call times in ns, package body medians in ms and hashes of the original result files. Matrix columns follow `engines`. The `bodyMs` rows follow `packages`. A null marks an unavailable timing. The two WASI controls used separate interpreter runs for the package suite. The [summary](multiplatform-summary.json) holds V8-v7 and JetStream cases. The WASI runner recorded only aggregate Micro 56 results.
