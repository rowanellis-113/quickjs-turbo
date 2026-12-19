# v0.18.0-turbo.4 · Windows x64 MSVC `/MT` (`WIN_X86_64`)

`Ryzen 3 3300X · MSVC /MT · CPU 2` · `2026-12-19` · Build `faa017e4`

Stock QuickJS-NG reached its stack limit in `prettier-wtb`. Its JetStream aggregate is unavailable.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,173.0 | 38.73 | 138.16 | 205.0 |
| Node v24.13.0 --jitless | 2,375.9 | 38.50 | 113.10 | 450.7 |
| Bellard QuickJS 2026-06-04 | 1,202.0 | 71.91 | 225.24 | 178.6 |
| QuickJS-NG 0.18.0 | 871.3 | 95.35 | — | 190.5 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 2,166.6 | 38.71 | 138.43 | 205.2 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,183.4 | 38.48 | 138.77 | 205.1 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,182.5, 2,170.1, 2,156.9, 2,175.9 | 38.72–39.00 |
| Node v24.13.0 --jitless | 2,374.9, 2,373.9, 2,380.8, 2,376.8 | 38.50–38.53 |
| Bellard QuickJS 2026-06-04 | 1,201.7, 1,202.7, 1,202.2, 1,201.4 | 71.87–72.01 |
| QuickJS-NG 0.18.0 | 871.0, 871.5, 871.8, 871.2 | 95.23–95.48 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 2,178.5, 2,154.7, 2,148.0, 2,179.9 | 38.67–38.77 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,183.6, 2,185.7, 2,181.5, 2,183.2 | 38.45–38.51 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,444.5 | 1,398.0 | 758.0 | 579.0 | 1,442.5 | 1,442.5 |
| DeltaBlue | 1,265.0 | 1,519.0 | 738.5 | 653.0 | 1,269.5 | 1,272.0 |
| Crypto | 1,695.0 | 1,163.5 | 955.0 | 574.0 | 1,701.5 | 1,691.5 |
| RayTrace | 2,332.0 | 3,502.5 | 1,464.5 | 1,139.0 | 2,353.0 | 2,390.0 |
| EarleyBoyer | 2,849.5 | 5,828.0 | 1,981.0 | 1,550.5 | 2,852.5 | 2,812.0 |
| RegExp | 1,758.0 | 2,993.0 | 428.0 | 302.0 | 1,766.5 | 1,785.0 |
| Splay | 4,093.0 | 3,861.5 | 3,204.0 | 2,524.0 | 3,966.5 | 4,074.5 |
| NavierStokes | 3,391.5 | 1,744.0 | 2,046.0 | 1,141.5 | 3,397.0 | 3,403.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 44.44 | 25.33 | 58.43 | 79.74 | 43.90 | 43.75 |
| `delta-blue` | 102.30 | 87.75 | 179.53 | 202.81 | 101.89 | 102.65 |
| `Babylon` | 63.98 | 45.37 | 92.15 | 113.99 | 63.66 | 63.80 |
| `cdjs` | 294.68 | 272.45 | 495.16 | 610.66 | 293.09 | 294.31 |
| `FlightPlanner` | 36.89 | 20.71 | 54.52 | 68.68 | 38.40 | 37.54 |
| `pdfjs` | 184.67 | 124.42 | 309.81 | 419.05 | 184.14 | 185.59 |
| `typescript-octane` | 2054.92 | 1445.45 | 2579.14 | 3053.78 | 2049.47 | 2039.02 |
| `crypto` | 69.91 | 105.59 | 128.85 | 211.29 | 69.80 | 70.67 |
| `richards` | 120.43 | 126.81 | 232.34 | 294.06 | 121.81 | 121.59 |
| `json-parse-inspector` | 52.84 | 37.94 | 86.44 | 96.77 | 52.44 | 51.11 |
| `json-stringify-inspector` | 18.11 | 21.47 | 95.35 | 147.19 | 18.22 | 18.18 |
| `acorn-wtb` | 1550.80 | 1179.06 | 2739.50 | 3369.28 | 1551.44 | 1553.09 |
| `prettier-wtb` | 719.05 | 397.24 | 800.21 | — | 720.74 | 724.11 |
| `async-fs` | 135.69 | 73.45 | 337.65 | 288.46 | 136.54 | 148.64 |
| `lazy-collections` | 83.94 | 98.55 | 77.90 | 108.71 | 84.12 | 83.17 |
| `js-tokens` | 117.96 | 107.70 | 157.72 | 220.42 | 118.10 | 117.17 |
| `bigint-noble-ed25519` | 168.15 | 199.08 | 211.28 | 314.37 | 169.00 | 168.54 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.4) | `02832fedc1b0d589f1fc71c6e270719d2f477ffbb83bcf3d0ff8b6067676336e` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.18.0 | `39c917483236f37ca6f3b7030071a6b0eec690bc8026841bd2c8d7e761502ab0` |
| `density` | QuickJS-Turbo (0.18.0-turbo.4 density) | `02832fedc1b0d589f1fc71c6e270719d2f477ffbb83bcf3d0ff8b6067676336e` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.3) | `badaacdfbc4412061a82f0452bfc252bd8ee5b6f84302f70a0f27fc80224f658` |
