# v0.18.0-turbo.1 · Windows x64 MinGW (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-14` · Engine commit: `fedd99a0`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,376.9 | 35.69 | 125.88 | 205.3 |
| Node v24.13.0 --jitless | 2,377.4 | 38.46 | 112.23 | 452.5 |
| Bellard QuickJS 2026-06-04 | 1,214.0 | 71.81 | 222.61 | 178.8 |
| QuickJS-NG 0.18.0 | 1,069.5 | 74.31 | 248.96 | 190.5 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,388.1 | 35.75 | 125.73 | 205.6 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,348.7 | 35.87 | 126.77 | 205.6 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,374.9, 2,368.2, 2,378.9, 2,391.5 | 35.64–35.83 |
| Node v24.13.0 --jitless | 2,369.9, 2,374.1, 2,389.1, 2,380.7 | 38.46–38.49 |
| Bellard QuickJS 2026-06-04 | 1,215.8, 1,215.4, 1,212.6, 1,209.2 | 71.77–71.97 |
| QuickJS-NG 0.18.0 | 1,069.8, 1,071.1, 1,066.6, 1,069.1 | 74.20–74.48 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,392.3, 2,379.7, 2,383.8, 2,394.7 | 35.72–35.77 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,346.0, 2,353.3, 2,350.2, 2,347.2 | 35.83–35.95 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,483.5 | 1,402.5 | 761.5 | 659.0 | 1,498.5 | 1,461.5 |
| DeltaBlue | 1,315.0 | 1,524.5 | 744.0 | 638.0 | 1,328.5 | 1,317.0 |
| Crypto | 1,794.5 | 1,164.0 | 955.0 | 872.0 | 1,792.5 | 1,699.0 |
| RayTrace | 2,711.5 | 3,516.0 | 1,491.5 | 1,346.0 | 2,703.5 | 2,688.5 |
| EarleyBoyer | 3,014.0 | 5,851.5 | 1,996.5 | 1,763.0 | 3,015.0 | 2,989.5 |
| RegExp | 2,138.0 | 3,003.5 | 433.5 | 347.5 | 2,136.5 | 2,165.5 |
| Splay | 4,673.5 | 3,872.5 | 3,286.5 | 2,920.0 | 4,700.5 | 4,713.0 |
| NavierStokes | 3,625.5 | 1,736.5 | 2,048.5 | 1,941.5 | 3,629.5 | 3,497.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 41.07 | 25.17 | 57.38 | 66.30 | 39.56 | 42.08 |
| `delta-blue` | 105.11 | 87.53 | 178.69 | 207.25 | 107.87 | 103.67 |
| `Babylon` | 61.32 | 44.89 | 102.74 | 103.29 | 61.77 | 63.07 |
| `cdjs` | 273.00 | 275.44 | 499.87 | 540.40 | 283.37 | 276.97 |
| `FlightPlanner` | 33.09 | 20.21 | 53.34 | 64.41 | 32.16 | 33.63 |
| `pdfjs` | 163.81 | 123.22 | 303.18 | 345.16 | 165.51 | 170.55 |
| `typescript-octane` | 1976.77 | 1430.66 | 2537.53 | 2749.60 | 1930.74 | 1978.78 |
| `crypto` | 66.90 | 104.87 | 127.57 | 139.69 | 66.94 | 69.89 |
| `richards` | 116.85 | 125.71 | 233.19 | 268.99 | 116.67 | 119.58 |
| `json-parse-inspector` | 45.05 | 38.52 | 81.77 | 110.29 | 44.41 | 43.68 |
| `json-stringify-inspector` | 19.31 | 21.88 | 94.31 | 118.93 | 19.49 | 19.42 |
| `acorn-wtb` | 1439.41 | 1166.77 | 2707.31 | 2858.60 | 1439.15 | 1492.26 |
| `prettier-wtb` | 641.64 | 389.48 | 785.72 | 865.17 | 643.46 | 654.78 |
| `async-fs` | 104.67 | 72.56 | 313.63 | 251.95 | 104.52 | 104.91 |
| `lazy-collections` | 72.36 | 96.05 | 76.33 | 75.63 | 71.98 | 64.84 |
| `js-tokens` | 91.15 | 106.37 | 154.06 | 196.24 | 90.85 | 91.22 |
| `bigint-noble-ed25519` | 149.04 | 195.78 | 208.23 | 253.79 | 149.25 | 151.69 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.1) | `fecf2f852fe884e79f5738cf9c31c0c256da232ec271a19c7d2817cd0503620c` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.18.0 | `5e89fed90014db20eca45065c082a5fc70ec04361bc2f2fcb12dafa5bb16dd5a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.1 density) | `fecf2f852fe884e79f5738cf9c31c0c256da232ec271a19c7d2817cd0503620c` |
| `previous` | QuickJS-Turbo (0.17.0-turbo.13) | `9970baaadad18a7a8c121a8ce55cbb330d275ec4c50900f74f5415e197ca7ef0` |
