# v0.18.0-turbo.4 · Windows x64 MinGW (`WIN_X86_64`)

`Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · `2026-12-19` · Build `faa017e4`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,328.1 | 36.27 | 125.75 | 205.1 |
| Node v24.13.0 --jitless | 2,361.0 | 38.47 | 112.54 | 476.3 |
| Bellard QuickJS 2026-06-04 | 1,204.9 | 71.71 | 221.22 | 178.6 |
| QuickJS-NG 0.18.0 | 1,059.0 | 74.64 | 248.89 | 190.1 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 2,327.3 | 36.26 | 126.21 | 205.3 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,341.1 | 36.10 | 126.94 | 205.2 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,329.1, 2,327.0, 2,326.9, 2,330.6 | 36.25–36.34 |
| Node v24.13.0 --jitless | 2,355.6, 2,373.8, 2,363.7, 2,358.3 | 38.42–38.54 |
| Bellard QuickJS 2026-06-04 | 1,199.3, 1,203.6, 1,206.2, 1,209.7 | 71.63–72.06 |
| QuickJS-NG 0.18.0 | 1,040.5, 1,059.1, 1,058.9, 1,059.6 | 74.63–74.70 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 2,324.8, 2,329.8, 2,334.4, 2,324.2 | 36.25–36.38 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,337.4, 2,341.3, 2,346.8, 2,340.9 | 36.04–36.20 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,466.0 | 1,399.5 | 754.0 | 657.0 | 1,458.5 | 1,461.0 |
| DeltaBlue | 1,307.0 | 1,520.0 | 738.5 | 634.5 | 1,306.0 | 1,302.0 |
| Crypto | 1,761.0 | 1,163.5 | 951.5 | 869.0 | 1,762.0 | 1,752.5 |
| RayTrace | 2,616.5 | 3,499.5 | 1,497.0 | 1,295.5 | 2,623.0 | 2,704.0 |
| EarleyBoyer | 2,984.0 | 5,821.0 | 1,985.0 | 1,749.0 | 2,982.0 | 3,021.0 |
| RegExp | 2,083.0 | 2,990.0 | 429.0 | 348.0 | 2,088.5 | 2,098.5 |
| Splay | 4,623.5 | 3,735.5 | 3,269.0 | 2,860.0 | 4,599.0 | 4,661.0 |
| NavierStokes | 3,433.5 | 1,739.0 | 2,043.5 | 1,934.0 | 3,433.0 | 3,392.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 39.82 | 25.64 | 57.80 | 67.21 | 39.89 | 40.17 |
| `delta-blue` | 98.84 | 87.81 | 177.53 | 206.04 | 99.58 | 99.13 |
| `Babylon` | 61.46 | 45.61 | 91.58 | 101.99 | 62.60 | 62.01 |
| `cdjs` | 275.76 | 269.61 | 488.15 | 530.99 | 274.30 | 274.30 |
| `FlightPlanner` | 32.86 | 20.57 | 53.74 | 63.26 | 33.29 | 33.16 |
| `pdfjs` | 164.09 | 122.97 | 305.12 | 349.93 | 166.36 | 164.02 |
| `typescript-octane` | 1981.56 | 1439.17 | 2558.70 | 2757.95 | 1974.85 | 1971.34 |
| `crypto` | 67.84 | 105.19 | 126.89 | 139.72 | 67.32 | 68.24 |
| `richards` | 119.30 | 127.27 | 230.14 | 269.51 | 120.03 | 119.33 |
| `json-parse-inspector` | 44.53 | 37.28 | 82.33 | 110.07 | 44.98 | 44.87 |
| `json-stringify-inspector` | 19.76 | 21.31 | 94.51 | 118.10 | 19.63 | 19.47 |
| `acorn-wtb` | 1485.08 | 1171.40 | 2716.94 | 2877.45 | 1492.02 | 1483.26 |
| `prettier-wtb` | 655.67 | 392.66 | 791.70 | 871.62 | 654.24 | 654.80 |
| `async-fs` | 105.31 | 72.99 | 314.87 | 249.32 | 106.35 | 115.71 |
| `lazy-collections` | 67.43 | 97.04 | 76.92 | 75.29 | 67.37 | 67.78 |
| `js-tokens` | 94.13 | 107.83 | 154.95 | 200.13 | 94.01 | 93.40 |
| `bigint-noble-ed25519` | 148.82 | 197.78 | 206.24 | 255.56 | 149.50 | 156.92 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.4) | `d3e09b698ebe7f7ba72534c3e195ee5faebfffe5fabbbd916e8eb3472b055a7d` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.18.0 | `5e89fed90014db20eca45065c082a5fc70ec04361bc2f2fcb12dafa5bb16dd5a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.4 density) | `d3e09b698ebe7f7ba72534c3e195ee5faebfffe5fabbbd916e8eb3472b055a7d` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.3) | `3167f7e9d5a61c819440f5c0bcaac1cc9ea5147d4b76258cc2d5716a4cd331ac` |
