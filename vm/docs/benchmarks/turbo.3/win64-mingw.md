# v0.18.0-turbo.3 · Windows x64 MinGW (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-16` · Engine commit: `60cf9195`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,321.8 | 36.24 | 127.93 | 205.6 |
| Node v24.13.0 --jitless | 2,384.1 | 38.47 | 112.83 | 451.2 |
| Bellard QuickJS 2026-06-04 | 1,212.5 | 71.98 | 221.98 | 178.7 |
| QuickJS-NG 0.18.0 | 1,068.1 | 74.35 | 248.85 | 190.6 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,322.8 | 36.23 | 127.90 | 205.8 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,329.1 | 36.29 | 127.51 | 205.2 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,324.0, 2,295.9, 2,322.3, 2,321.2 | 36.17–36.38 |
| Node v24.13.0 --jitless | 2,385.0, 2,383.1, 2,363.3, 2,392.1 | 38.45–38.53 |
| Bellard QuickJS 2026-06-04 | 1,209.6, 1,211.1, 1,215.7, 1,213.9 | 71.85–72.05 |
| QuickJS-NG 0.18.0 | 1,065.4, 1,065.1, 1,070.7, 1,072.3 | 74.28–74.41 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,323.1, 2,319.2, 2,326.8, 2,322.4 | 36.14–36.66 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,329.0, 2,333.4, 2,329.1, 2,327.8 | 36.27–36.39 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,455.5 | 1,405.0 | 760.5 | 658.0 | 1,452.0 | 1,462.0 |
| DeltaBlue | 1,306.5 | 1,522.5 | 743.0 | 636.0 | 1,313.0 | 1,300.5 |
| Crypto | 1,723.0 | 1,165.5 | 957.0 | 872.5 | 1,730.0 | 1,692.5 |
| RayTrace | 2,612.5 | 3,533.5 | 1,495.5 | 1,351.0 | 2,605.0 | 2,576.5 |
| EarleyBoyer | 2,942.5 | 5,857.5 | 2,002.5 | 1,766.5 | 2,945.0 | 3,049.5 |
| RegExp | 2,116.5 | 3,010.0 | 432.5 | 349.0 | 2,116.0 | 2,107.5 |
| Splay | 4,691.0 | 3,866.5 | 3,278.0 | 2,920.5 | 4,715.5 | 4,687.5 |
| NavierStokes | 3,380.0 | 1,750.0 | 2,050.0 | 1,941.5 | 3,379.0 | 3,464.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 41.21 | 25.11 | 57.56 | 66.98 | 41.05 | 41.06 |
| `delta-blue` | 99.02 | 88.07 | 178.95 | 206.81 | 99.23 | 100.77 |
| `Babylon` | 62.96 | 46.06 | 92.24 | 100.54 | 63.02 | 61.67 |
| `cdjs` | 279.82 | 270.34 | 489.10 | 531.07 | 280.26 | 273.13 |
| `FlightPlanner` | 33.10 | 20.47 | 53.35 | 62.51 | 32.45 | 32.89 |
| `pdfjs` | 165.83 | 124.05 | 304.44 | 348.43 | 166.24 | 168.79 |
| `typescript-octane` | 1996.45 | 1444.10 | 2556.94 | 2767.27 | 1984.87 | 1976.97 |
| `crypto` | 69.29 | 105.08 | 127.27 | 140.93 | 69.10 | 70.91 |
| `richards` | 120.16 | 126.39 | 231.49 | 268.33 | 120.80 | 119.29 |
| `json-parse-inspector` | 44.80 | 37.15 | 82.95 | 111.29 | 44.51 | 44.99 |
| `json-stringify-inspector` | 19.74 | 22.35 | 96.06 | 118.84 | 19.80 | 19.81 |
| `acorn-wtb` | 1521.24 | 1177.47 | 2726.56 | 2876.55 | 1521.47 | 1518.65 |
| `prettier-wtb` | 657.79 | 393.50 | 792.16 | 872.51 | 658.42 | 669.46 |
| `async-fs` | 115.87 | 72.85 | 316.40 | 250.65 | 116.82 | 106.27 |
| `lazy-collections` | 67.91 | 97.58 | 77.62 | 76.02 | 68.52 | 70.11 |
| `js-tokens` | 94.44 | 107.51 | 155.72 | 197.14 | 94.44 | 93.19 |
| `bigint-noble-ed25519` | 152.66 | 197.49 | 206.15 | 256.07 | 152.75 | 152.93 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.3) | `3167f7e9d5a61c819440f5c0bcaac1cc9ea5147d4b76258cc2d5716a4cd331ac` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.18.0 | `5e89fed90014db20eca45065c082a5fc70ec04361bc2f2fcb12dafa5bb16dd5a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.3 density) | `3167f7e9d5a61c819440f5c0bcaac1cc9ea5147d4b76258cc2d5716a4cd331ac` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.2) | `59d6534da9656cc852edfdfd29b12d0ca4cfef88440ae2480ad21ca963ddb283` |
