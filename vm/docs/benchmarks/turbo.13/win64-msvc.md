# v0.17.0-turbo.13 · Windows x64 MSVC `/MT` (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-12` · Engine commit: `4f390cbd`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 2,255.8 | 38.33 | 133.16 | 205.4 |
| Node v24.13.0 --jitless | 2,389.5 | 38.52 | 111.74 | 454.5 |
| Bellard QuickJS 2026-06-04 | 1,212.8 | 71.85 | 219.60 | 178.7 |
| QuickJS-NG 0.17.0 | 878.6 | 95.25 | — | 190.1 |
| QuickJS-Turbo (turbo.13 density) | 2,256.9 | 38.31 | 132.78 | 205.4 |
| QuickJS-Turbo (turbo.12) | 2,242.8 | 38.32 | 133.01 | 204.9 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.13) | 2,261.4, 2,250.2, 2,261.7, 2,248.8 | 38.31–38.37 |
| Node v24.13.0 --jitless | 2,387.2, 2,386.6, 2,398.2, 2,391.8 | 38.45–38.54 |
| Bellard QuickJS 2026-06-04 | 1,215.4, 1,209.6, 1,214.3, 1,211.3 | 71.78–72.03 |
| QuickJS-NG 0.17.0 | 879.8, 880.5, 870.2, 877.4 | 95.20–95.57 |
| QuickJS-Turbo (turbo.13 density) | 2,262.1, 2,255.8, 2,257.9, 2,246.3 | 38.31–38.39 |
| QuickJS-Turbo (turbo.12) | 2,241.7, 2,243.8, 2,248.3, 2,238.9 | 38.28–38.38 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,506.5 | 1,406.5 | 761.0 | 580.5 | 1,506.0 | 1,454.5 |
| DeltaBlue | 1,299.5 | 1,523.0 | 745.0 | 654.5 | 1,300.0 | 1,274.0 |
| Crypto | 1,809.0 | 1,166.5 | 959.0 | 576.0 | 1,794.5 | 1,808.5 |
| RayTrace | 2,533.0 | 3,522.5 | 1,499.5 | 1,180.5 | 2,559.0 | 2,512.0 |
| EarleyBoyer | 2,849.0 | 5,847.5 | 2,003.0 | 1,571.0 | 2,845.0 | 2,837.0 |
| RegExp | 1,750.5 | 3,009.0 | 432.5 | 299.0 | 1,752.5 | 1,782.0 |
| Splay | 4,250.5 | 3,946.5 | 3,253.0 | 2,570.5 | 4,261.0 | 4,204.5 |
| NavierStokes | 3,546.0 | 1,745.5 | 2,041.5 | 1,145.5 | 3,543.0 | 3,582.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 42.19 | 25.06 | 56.95 | 78.39 | 41.98 | 42.87 |
| `delta-blue` | 99.57 | 88.10 | 177.05 | 199.78 | 99.91 | 102.26 |
| `Babylon` | 60.69 | 44.93 | 90.82 | 111.02 | 61.24 | 59.15 |
| `cdjs` | 279.38 | 268.81 | 484.78 | 600.34 | 280.32 | 279.02 |
| `FlightPlanner` | 35.13 | 20.40 | 52.18 | 67.16 | 34.96 | 34.84 |
| `pdfjs` | 177.91 | 123.04 | 301.56 | 413.76 | 178.36 | 177.22 |
| `typescript-octane` | 1962.62 | 1431.52 | 2527.53 | 2996.65 | 1960.05 | 2037.87 |
| `crypto` | 66.95 | 104.54 | 126.31 | 210.28 | 67.29 | 66.87 |
| `richards` | 116.85 | 125.25 | 230.90 | 291.19 | 116.46 | 118.82 |
| `json-parse-inspector` | 50.94 | 37.03 | 81.39 | 96.04 | 50.32 | 49.42 |
| `json-stringify-inspector` | 18.11 | 21.53 | 94.48 | 142.53 | 17.59 | 17.88 |
| `acorn-wtb` | 1508.70 | 1173.43 | 2698.48 | 3312.96 | 1483.30 | 1452.69 |
| `prettier-wtb` | 686.72 | 389.92 | 784.37 | — | 687.53 | 702.23 |
| `async-fs` | 132.02 | 72.00 | 315.82 | 284.60 | 132.12 | 134.74 |
| `lazy-collections` | 82.99 | 96.55 | 76.43 | 108.11 | 83.09 | 79.96 |
| `js-tokens` | 112.49 | 106.25 | 154.59 | 212.60 | 113.12 | 111.28 |
| `bigint-noble-ed25519` | 161.55 | 195.34 | 205.34 | 305.28 | 160.33 | 163.21 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.13) | `7da0f92145f1e07a79d51f0e4b8742bec64197347293619df51ae2e516a4ae35` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.17.0 | `435b0abc611512a8f3d572da004438ab861919501b52d5fe69033d4f1f72be50` |
| `density` | QuickJS-Turbo (turbo.13 density) | `7da0f92145f1e07a79d51f0e4b8742bec64197347293619df51ae2e516a4ae35` |
| `previous` | QuickJS-Turbo (turbo.12) | `c0475e0d50d8768c803c107c30ea072670ea6161e7c581d229399c817f36a246` |
