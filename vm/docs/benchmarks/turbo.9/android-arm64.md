# Post-`v0.17.0-turbo.9` Dev Snapshot (`80f3ca32`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · Date: `2026-12-06` · Primary cohort commit: `80f3ca32` (post-`v0.17.0-turbo.9` dev snapshot; includes Hybrid GC RSS fix & 3-phase stability suite) · Cohort excludes `Node --jitless`.

Executed natively on Linux ARM64 hardware (zero QEMU emulation) via `vm/ci/build_android_ndk.py --build-static-bench-cli` and `vm/tools/common/bench/linux-peers.py` (4 alternating blocks V8-v7, 6 alternating blocks micro56, 17/17 JetStream compatibility + 2 alternating blocks JetStream-17). All Android 64-bit binaries (static Bionic bench CLIs, JNI `.so`, and dynamic CLIs) enforce 16 KiB (`0x4000`) `PT_LOAD` alignment.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64, `80f3ca32`) | 1,301.5 | 58.72 | 226.74 | 173.1 | 10.08 | 146.10 |
| Android arm64-v8a (PORTABLE, `80f3ca32`) | 1,026.6 | 82.76 | 256.18 | 155.8 | 9.20 | 141.62 |
| Linux ARM64 (LINUX_AARCH64, `80f3ca32`) | 1,349.2 | 57.41 | 210.04 | 172.5 | 12.50 | 140.68 |
| QuickJS-NG 0.17.0 | 707.9 | 104.48 | 344.28 | 155.2 | 9.93 | 138.10 |

- **vs Stock QuickJS-NG 0.17.0**: **1.84×** V8-v7 · **1.78×** micro56 · **1.52×** JetStream-17 (`17/17` compatibility & sweep).
- **vs Android `arm64-v8a` `PORTABLE` (Clang 18)**: **+26.8%** V8-v7 · **1.41×** micro56 · **-11.5%** JetStream-17 body time.
- **vs GCC 13 `LINUX_AARCH64` (same Graviton2 CPU 1)**: **96.5%** V8-v7 · **97.8%** micro56 (`+1.31 ns/op` for PIC-safe Bionic TLS & zero `x18`) · **92.6%** JetStream-17.
- **Integrated Hybrid GC RSS fix (`80f3ca32`)**: full-cohort JetStream-17 peak RSS (`typescript-octane`) is **146.10 MiB** (down **-57.84 MiB / -28.4%** from pre-fix `0c9dce8c`'s `203.93 MiB`, within **+8.00 MiB** of Stock NG `138.10 MiB`).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1305.2, 1293.6, 1297.9, 1311.6 | 58.56–59.06 |
| Android arm64-v8a (PORTABLE) | 1030.9, 1023.4, 960.5, 1029.7 | 82.59–83.84 |
| Linux ARM64 (LINUX_AARCH64) | 1344.1, 1289.1, 1354.3, 1358.2 | 57.35–57.73 |
| QuickJS-NG 0.17.0 | 708.1, 698.1, 710.1, 707.6 | 104.11–105.50 |

## V8-v7 scores ↑

| Workload | ANDROID_ARM64 | Android PORTABLE | Linux ARM64 | Stock NG | vs NG | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 753.92 | 576.85 | 768.65 | 458.02 | 1.65× | 1.31× |
| DeltaBlue | 759.82 | 582.46 | 805.37 | 477.97 | 1.59× | 1.30× |
| Crypto | 865.48 | 563.51 | 825.07 | 493.99 | 1.75× | 1.54× |
| RayTrace | 2058.37 | 1182.68 | 2305.30 | 964.43 | 2.13× | 1.74× |
| EarleyBoyer | 1550.77 | 1303.92 | 1823.85 | 1186.65 | 1.31× | 1.19× |
| RegExp | 1330.63 | 1388.44 | 1318.82 | 219.84 | 6.05× | 0.96× |
| Splay | 2800.74 | 2518.24 | 2751.42 | 2179.97 | 1.28× | 1.11× |
| NavierStokes | 1419.36 | 1200.57 | 1447.41 | 1058.24 | 1.34× | 1.18× |

## JetStream-17 body time (ms ↓)

| Workload | ANDROID_ARM64 | Android PORTABLE | Linux ARM64 | Stock NG | vs NG | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 77.99 | 73.21 | 72.71 | 96.61 | 1.24× | 0.94× |
| `delta-blue` | 169.21 | 225.07 | 179.35 | 291.24 | 1.72× | 1.33× |
| `Babylon` | 100.43 | 116.52 | 87.82 | 122.29 | 1.22× | 1.16× |
| `cdjs` | 509.61 | 689.98 | 477.50 | 806.28 | 1.58× | 1.35× |
| `FlightPlanner` | 52.56 | 58.89 | 47.19 | 84.81 | 1.61× | 1.12× |
| `pdfjs` | 303.48 | 451.36 | 292.14 | 483.78 | 1.59× | 1.49× |
| `typescript-octane` | 3714.67 | 3813.39 | 3360.85 | 3607.24 | 0.97× | 1.03× |
| `crypto` | 140.47 | 217.66 | 146.73 | 247.18 | 1.76× | 1.55× |
| `richards` | 250.63 | 305.52 | 238.97 | 382.45 | 1.53× | 1.22× |
| `json-parse-inspector` | 82.11 | 140.63 | 64.49 | 117.19 | 1.43× | 1.71× |
| `json-stringify-inspector` | 44.12 | 44.02 | 31.00 | 185.07 | 4.19× | 1.00× |
| `acorn-wtb` | 2480.21 | 2621.84 | 2300.35 | 3881.55 | 1.57× | 1.06× |
| `prettier-wtb` | 1203.77 | 1047.08 | 1103.19 | 1104.17 | 0.92× | 0.87× |
| `async-fs` | 163.30 | 175.73 | 166.94 | 351.65 | 2.15× | 1.08× |
| `lazy-collections` | 121.63 | 102.94 | 115.03 | 120.94 | 0.99× | 0.85× |
| `js-tokens` | 140.10 | 138.83 | 139.33 | 239.99 | 1.71× | 0.99× |
| `bigint-noble-ed25519` | 260.94 | 231.37 | 249.89 | 364.21 | 1.40× | 0.89× |
| **17-Case Geomean** | **226.74** | **256.18** | **210.04** | **344.28** | **1.52×** | **1.13×** |

## Binary SHA-256 receipts

| Role | SHA-256 |
| --- | ---: |
| Android arm64-v8a (ANDROID_ARM64) | `dbca40251d738f2593610cceeb37f680cc3789295f4251437c758048d7ed89e4` |
| Android arm64-v8a (PORTABLE) | `7d22a54d91b4d0b058187690262b16dd4c0b99fc83c8c3ba33c0dce1cb24f409` |
| Linux ARM64 (LINUX_AARCH64) | `bff7b6698b77cad86d1794ce6673e9f8682683c4e32f72bd7d72a92b4d7f5ae6` |
| QuickJS-NG 0.17.0 | `e47fd37aab5c0f51084ce2396e563233e19eaa01843839f40108e2a6759e0a93` |

[Raw runs and per-workload summary](android-arm64.json)
