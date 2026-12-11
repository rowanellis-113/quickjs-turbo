# v0.17.0-turbo.12 · Windows x64 MinGW (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-11` · Engine commit: `fac9250c`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 2,395.7 | 35.65 | 123.83 | 205.5 |
| Node v24.13.0 --jitless | 2,394.1 | 38.50 | 111.46 | 451.8 |
| Bellard QuickJS 2026-06-04 | 1,213.5 | 71.68 | 219.97 | 178.6 |
| QuickJS-NG 0.17.0 | 1,070.1 | 74.20 | 246.74 | 190.2 |
| QuickJS-Turbo (turbo.12 density) | 2,394.5 | 35.66 | 124.05 | 204.3 |
| QuickJS-Turbo (turbo.11) | 2,333.5 | 36.56 | 126.70 | 205.3 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.12) | 2,394.4, 2,399.6, 2,397.0, 2,392.7 | 35.64–35.91 |
| Node v24.13.0 --jitless | 2,395.4, 2,394.2, 2,394.0, 2,393.1 | 38.42–38.55 |
| Bellard QuickJS 2026-06-04 | 1,208.1, 1,213.2, 1,215.0, 1,213.8 | 71.64–71.84 |
| QuickJS-NG 0.17.0 | 1,063.3, 1,070.2, 1,070.0, 1,072.1 | 74.16–74.38 |
| QuickJS-Turbo (turbo.12 density) | 2,384.9, 2,395.7, 2,393.3, 2,397.0 | 35.62–35.71 |
| QuickJS-Turbo (turbo.11) | 2,331.7, 2,315.8, 2,337.3, 2,335.3 | 36.53–36.72 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,480.0 | 1,403.0 | 761.0 | 658.5 | 1,479.5 | 1,409.0 |
| DeltaBlue | 1,313.0 | 1,527.0 | 743.5 | 638.5 | 1,313.5 | 1,306.0 |
| Crypto | 1,802.5 | 1,165.5 | 957.5 | 872.0 | 1,794.5 | 1,728.0 |
| RayTrace | 2,782.5 | 3,528.5 | 1,485.5 | 1,358.5 | 2,768.5 | 2,715.5 |
| EarleyBoyer | 3,026.0 | 5,852.5 | 1,999.0 | 1,765.0 | 3,025.5 | 2,965.0 |
| RegExp | 2,132.5 | 3,009.5 | 432.0 | 348.5 | 2,133.0 | 2,102.5 |
| Splay | 4,762.5 | 3,988.5 | 3,283.0 | 2,900.0 | 4,724.0 | 4,719.0 |
| NavierStokes | 3,647.5 | 1,746.0 | 2,055.0 | 1,941.0 | 3,653.0 | 3,446.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 40.28 | 24.69 | 57.15 | 66.08 | 40.71 | 41.04 |
| `delta-blue` | 99.15 | 87.01 | 177.57 | 205.46 | 99.26 | 99.35 |
| `Babylon` | 59.95 | 44.96 | 90.35 | 99.20 | 59.86 | 60.75 |
| `cdjs` | 268.63 | 267.96 | 483.73 | 525.97 | 269.09 | 273.90 |
| `FlightPlanner` | 31.69 | 20.08 | 52.31 | 62.94 | 32.32 | 32.68 |
| `pdfjs` | 161.77 | 122.77 | 302.00 | 344.92 | 161.86 | 172.71 |
| `typescript-octane` | 2011.22 | 1428.08 | 2530.21 | 2738.65 | 1992.24 | 2025.82 |
| `crypto` | 66.54 | 104.67 | 126.40 | 139.75 | 66.62 | 68.77 |
| `richards` | 117.07 | 126.43 | 230.85 | 269.00 | 118.69 | 122.84 |
| `json-parse-inspector` | 44.72 | 36.98 | 84.02 | 108.98 | 44.12 | 45.61 |
| `json-stringify-inspector` | 19.11 | 21.54 | 94.39 | 118.29 | 19.39 | 19.48 |
| `acorn-wtb` | 1441.95 | 1165.54 | 2696.29 | 2868.49 | 1432.03 | 1458.00 |
| `prettier-wtb` | 651.17 | 390.79 | 789.44 | 861.64 | 651.29 | 659.54 |
| `async-fs` | 104.69 | 72.23 | 313.94 | 248.82 | 105.16 | 106.02 |
| `lazy-collections` | 64.83 | 96.68 | 76.55 | 75.23 | 64.10 | 66.96 |
| `js-tokens` | 91.01 | 106.24 | 154.55 | 194.91 | 91.02 | 93.27 |
| `bigint-noble-ed25519` | 147.85 | 194.89 | 203.76 | 253.00 | 148.67 | 150.75 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.12) | `ddbfb263d7767af0aa7c0bc323d1edb6d7ae017cd9239d1f18179563cba4dfe6` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.17.0 | `a916bc30fe982da7f67db2aa61b4c4f28fb22da7b653c1e1ed3a557fbabe0df1` |
| `density` | QuickJS-Turbo (turbo.12 density) | `ddbfb263d7767af0aa7c0bc323d1edb6d7ae017cd9239d1f18179563cba4dfe6` |
| `previous` | QuickJS-Turbo (turbo.11) | `5324eefe0750f49de4aad36731434091a7015f91f07e9d9d998bcc2621284d41` |
