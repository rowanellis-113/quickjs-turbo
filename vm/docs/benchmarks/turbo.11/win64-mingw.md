# v0.17.0-turbo.11 · Windows x64 MinGW (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-09` · Engine commit: `6508eeea`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 2,336.6 | 36.57 | 127.10 | 205.3 |
| Node v24.13.0 --jitless | 2,403.4 | 38.49 | 111.50 | 454.1 |
| Bellard QuickJS 2026-06-04 | 1,232.8 | 71.44 | 218.47 | 178.5 |
| QuickJS-NG 0.17.0 | 1,068.6 | 74.27 | 247.96 | 190.5 |
| QuickJS-Turbo (turbo.11 density) | 2,335.3 | 36.61 | 125.97 | 204.3 |
| QuickJS-Turbo (turbo.10) | 2,357.1 | 36.87 | 127.69 | 205.6 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.11) | 2,338.6, 2,334.7, 2,338.6, 2,331.7 | 36.57–36.60 |
| Node v24.13.0 --jitless | 2,402.3, 2,395.9, 2,407.2, 2,404.6 | 38.46–38.57 |
| Bellard QuickJS 2026-06-04 | 1,232.4, 1,232.5, 1,233.1, 1,233.8 | 71.41–71.62 |
| QuickJS-NG 0.17.0 | 1,068.3, 1,068.8, 1,057.5, 1,069.6 | 74.23–74.60 |
| QuickJS-Turbo (turbo.11 density) | 2,337.0, 2,333.6, 2,337.4, 2,333.6 | 36.57–36.74 |
| QuickJS-Turbo (turbo.10) | 2,356.9, 2,359.8, 2,355.0, 2,357.3 | 36.84–37.16 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,420.5 | 1,409.5 | 768.0 | 663.5 | 1,426.0 | 1,505.0 |
| DeltaBlue | 1,307.0 | 1,521.0 | 748.0 | 638.5 | 1,311.5 | 1,338.0 |
| Crypto | 1,719.5 | 1,166.0 | 964.0 | 863.0 | 1,708.5 | 1,809.5 |
| RayTrace | 2,690.5 | 3,543.5 | 1,524.5 | 1,357.5 | 2,680.0 | 2,787.0 |
| EarleyBoyer | 2,985.5 | 5,863.0 | 2,018.0 | 1,757.5 | 2,977.5 | 2,977.0 |
| RegExp | 2,132.0 | 3,013.5 | 464.5 | 341.5 | 2,131.0 | 2,062.5 |
| Splay | 4,779.0 | 4,060.5 | 3,350.5 | 2,965.0 | 4,763.5 | 4,746.0 |
| NavierStokes | 3,407.0 | 1,754.0 | 2,026.5 | 1,935.0 | 3,434.0 | 3,225.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 45.64 | 25.00 | 57.95 | 66.58 | 41.26 | 53.69 |
| `delta-blue` | 100.08 | 88.38 | 178.37 | 205.18 | 100.48 | 97.11 |
| `Babylon` | 61.11 | 45.24 | 90.69 | 99.37 | 60.96 | 59.28 |
| `cdjs` | 272.27 | 268.04 | 481.10 | 532.08 | 269.62 | 268.82 |
| `FlightPlanner` | 32.74 | 19.72 | 52.01 | 63.74 | 32.30 | 31.65 |
| `pdfjs` | 166.58 | 123.75 | 300.97 | 347.11 | 166.73 | 167.48 |
| `typescript-octane` | 2033.32 | 1426.29 | 2501.90 | 2746.31 | 2003.63 | 1980.08 |
| `crypto` | 70.70 | 104.49 | 125.85 | 140.50 | 70.40 | 66.04 |
| `richards` | 122.13 | 126.50 | 227.67 | 270.52 | 122.46 | 115.33 |
| `json-parse-inspector` | 44.08 | 36.72 | 81.11 | 108.50 | 45.28 | 48.84 |
| `json-stringify-inspector` | 20.05 | 21.26 | 93.41 | 119.52 | 19.08 | 19.06 |
| `acorn-wtb` | 1460.14 | 1163.86 | 2603.87 | 2875.57 | 1459.96 | 1430.22 |
| `prettier-wtb` | 662.72 | 388.33 | 774.51 | 861.59 | 664.03 | 668.33 |
| `async-fs` | 105.89 | 72.98 | 315.76 | 248.14 | 105.86 | 105.94 |
| `lazy-collections` | 65.32 | 96.39 | 75.52 | 76.06 | 65.55 | 69.14 |
| `js-tokens` | 91.92 | 106.41 | 157.42 | 195.57 | 92.21 | 93.13 |
| `bigint-noble-ed25519` | 148.95 | 195.39 | 202.69 | 256.07 | 149.06 | 158.30 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.11) | `2f2a3d3bb4d21e0ad916624ce0f01646e5daa06a4e3a736740001e78920bfab6` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `f21745d6f4f1006f2150a89b40908fac9ee58c4836d721025dfec44d746dbff9` |
| `ng` | QuickJS-NG 0.17.0 | `777e3c338a6393f6c41f6505a8dc6d7b3db57d77927483e16acd8a741fb37b3a` |
| `density` | QuickJS-Turbo (turbo.11 density) | `2f2a3d3bb4d21e0ad916624ce0f01646e5daa06a4e3a736740001e78920bfab6` |
| `previous` | QuickJS-Turbo (turbo.10) | `70eb4ff7812450961e367c82e5ebfbbbce308d67629d798f42f390eafbaf3859` |
