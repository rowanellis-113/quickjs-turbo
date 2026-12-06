# Post-`v0.17.0-turbo.9` Dev Snapshot (`0c9dce8c`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic) · CPU 1` · Date: `2026-12-06` · Primary cohort commit: `0c9dce8c` (post-`v0.17.0-turbo.9` dev snapshot; not included in the `v0.17.0-turbo.9` tag `c686813b` release assets) · Cohort excludes `Node --jitless`.

Executed natively on Linux ARM64 hardware (zero QEMU emulation) via `vm/ci/build_android_ndk.py --build-static-bench-cli` and `vm/tools/common/bench/linux-peers.py` (4 alternating blocks V8-v7, 6 alternating blocks micro56, 17/17 JetStream compatibility + 2 alternating blocks JetStream-17). Note: the Dec 6 static Bionic bench binaries below were linked before `-Wl,-z,max-page-size=16384` was added to `build_static_bionic_cli` (4 KiB `PT_LOAD`); CMake-built Android 64-bit JNI `.so` libraries and dynamic CLIs enforce 16 KiB (`0x4000`) `PT_LOAD` alignment.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64, `0c9dce8c`) | 1,305.8 | 58.98 | 226.40 | 173.1 | 10.05 | 203.93 |
| Android arm64-v8a (PORTABLE, `0c9dce8c`) | 1,034.7 | 82.97 | 252.42 | 155.7 | 9.12 | 213.48 |
| Linux ARM64 (LINUX_AARCH64) | 1,356.6 | 57.39 | 206.07 | 172.1 | 11.92 | 199.53 |
| QuickJS-NG 0.17.0 | 710.1 | 104.37 | 343.45 | 155.4 | 10.21 | 138.21 |

- **vs Stock QuickJS-NG 0.17.0**: **1.84×** V8-v7 · **1.77×** micro56 · **1.52×** JetStream-17 (`17/17` compatibility & sweep).
- **vs Android `arm64-v8a` `PORTABLE` (Clang 18)**: **+26.2%** V8-v7 · **1.41×** micro56 · **-10.3%** JetStream-17 body time.
- **vs GCC 13 `LINUX_AARCH64` (same Graviton2 CPU 1)**: **96.3%** V8-v7 · **97.3%** micro56 (`+1.59 ns/op` for PIC-safe Bionic TLS & zero `x18`) · **91.0%** JetStream-17.
- **Separate follow-up single-case binary (`8b121a08`, Hybrid GC RSS fix)**: bounding non-Windows low-yield full-GC backoff and promoting low-yield minor collections at `1.375×` post-full baseline cut Android `arm64-v8a` `typescript-octane` peak RSS from **203.93 MiB (`0c9dce8c`) → 146.16 MiB (`8b121a08`, `26496457…`)** (**-57.78 MiB / -28.3%**, within **+7.94 MiB** of Stock NG `138.21 MiB`).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1305.1, 1306.8, 1302.7, 1306.5 | 58.84–59.20 |
| Android arm64-v8a (PORTABLE) | 1038.0, 1033.5, 1026.8, 1035.9 | 82.41–84.51 |
| Linux ARM64 (LINUX_AARCH64) | 1355.8, 1368.9, 1239.8, 1357.3 | 57.26–57.75 |
| QuickJS-NG 0.17.0 | 711.0, 709.3, 711.1, 701.1 | 103.37–105.36 |

## V8-v7 scores ↑

| Workload | ANDROID_ARM64 | Android PORTABLE | Linux ARM64 | Stock NG | vs NG | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 755.13 | 577.74 | 774.94 | 458.44 | 1.65× | 1.31× |
| DeltaBlue | 764.50 | 589.11 | 800.49 | 478.35 | 1.60× | 1.30× |
| Crypto | 865.71 | 554.29 | 834.96 | 498.36 | 1.74× | 1.56× |
| RayTrace | 2062.80 | 1187.67 | 2298.43 | 971.65 | 2.12× | 1.74× |
| EarleyBoyer | 1542.47 | 1323.30 | 1830.09 | 1189.30 | 1.30× | 1.17× |
| RegExp | 1342.90 | 1401.60 | 1325.15 | 220.33 | 6.10× | 0.96× |
| Splay | 2742.12 | 2559.66 | 2805.20 | 2174.37 | 1.26× | 1.07× |
| NavierStokes | 1441.09 | 1232.10 | 1447.05 | 1064.89 | 1.35× | 1.17× |

## JetStream-17 body time (ms ↓)

| Workload | ANDROID_ARM64 | Android PORTABLE | Linux ARM64 | Stock NG | vs NG | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 80.35 | 72.59 | 70.44 | 95.49 | 1.19× | 0.90× |
| `delta-blue` | 170.06 | 222.51 | 166.11 | 278.88 | 1.64× | 1.31× |
| `Babylon` | 99.32 | 110.41 | 85.57 | 125.23 | 1.26× | 1.11× |
| `cdjs` | 518.46 | 684.52 | 474.87 | 807.89 | 1.56× | 1.32× |
| `FlightPlanner` | 53.42 | 58.22 | 48.04 | 84.16 | 1.58× | 1.09× |
| `pdfjs` | 317.76 | 457.35 | 291.96 | 481.64 | 1.52× | 1.44× |
| `typescript-octane` | 3675.13 | 3648.68 | 3201.14 | 3584.48 | 0.98× | 0.99× |
| `crypto` | 139.18 | 218.48 | 145.84 | 241.91 | 1.74× | 1.57× |
| `richards` | 235.73 | 302.46 | 239.09 | 383.02 | 1.62× | 1.28× |
| `json-parse-inspector` | 83.30 | 139.65 | 63.64 | 117.25 | 1.41× | 1.68× |
| `json-stringify-inspector` | 43.97 | 43.54 | 26.11 | 184.90 | 4.21× | 0.99× |
| `acorn-wtb` | 2493.65 | 2620.35 | 2360.51 | 3880.44 | 1.56× | 1.05× |
| `prettier-wtb` | 1146.44 | 993.24 | 1072.46 | 1105.99 | 0.96× | 0.87× |
| `async-fs` | 163.74 | 172.15 | 164.11 | 352.18 | 2.15× | 1.05× |
| `lazy-collections` | 118.71 | 101.12 | 118.53 | 121.28 | 1.02× | 0.85× |
| `js-tokens` | 141.91 | 136.98 | 141.90 | 239.97 | 1.69× | 0.97× |
| `bigint-noble-ed25519` | 259.25 | 231.83 | 252.16 | 372.11 | 1.44× | 0.89× |
| **17-Case Geomean** | **226.40** | **252.42** | **206.07** | **343.45** | **1.52×** | **1.11×** |

## Binary SHA-256 receipts

| Role | SHA-256 |
| --- | --- |
| Android arm64-v8a (ANDROID_ARM64) | `af6c7c497f60a03168e006c10d0ac2ee91483abbf316c6fe25a95761a6ec5958` |
| Android arm64-v8a (PORTABLE) | `efd9404f59c7d812c2591eb79abe5e5fd2a5107b64ac1f3ff5d159726223408c` |
| Linux ARM64 (LINUX_AARCH64) | `5333a1212c24feaa1b66c2acab4624e4cedcf73103d9e64ae92b263e797824a9` |
| QuickJS-NG 0.17.0 | `e47fd37aab5c0f51084ce2396e563233e19eaa01843839f40108e2a6759e0a93` |
| Android arm64-v8a (`8b121a08` Hybrid GC RSS follow-up) | `26496457b59e514875e7e4abfd81ace73e637376ad8ca15b38ac3703b3a60fbf` |
