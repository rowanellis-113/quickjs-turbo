# v0.17.0-turbo.12 · Linux ARM64 (`LINUX_AARCH64`)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-11` · Engine commit: `fac9250c`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 1,354.6 | 55.61 | 207.65 | 171.7 |
| Node v24.13.0 --jitless | 1,375.5 | 63.66 | 184.62 | 266.6 |
| Bellard QuickJS 2026-06-04 | 831.9 | 96.44 | 300.15 | 145.9 |
| QuickJS-NG 0.17.0 | 709.4 | 102.54 | 342.68 | 154.4 |
| QuickJS-Turbo (turbo.12 density) | 1,351.4 | 56.15 | 206.91 | 171.8 |
| QuickJS-Turbo (turbo.11) | 1,363.8 | 56.08 | 204.94 | 171.7 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.12) | 1,341.6, 1,361.2, 1,348.1, 1,363.4 | 48.70–52.53 |
| Node v24.13.0 --jitless | 1,377.1, 1,375.4, 1,375.6, 1,368.5 | 63.59–63.75 |
| Bellard QuickJS 2026-06-04 | 837.1, 830.8, 832.2, 831.5 | 96.17–97.21 |
| QuickJS-NG 0.17.0 | 709.2, 709.7, 711.1, 705.9 | 89.97–101.44 |
| QuickJS-Turbo (turbo.12 density) | 1,338.0, 1,350.8, 1,359.1, 1,352.0 | 50.98–55.00 |
| QuickJS-Turbo (turbo.11) | 1,375.1, 1,366.2, 1,361.4, 1,360.2 | 49.16–53.78 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 777.5 | 821.0 | 591.5 | 461.5 | 776.5 | 775.5 |
| DeltaBlue | 812.5 | 885.0 | 579.0 | 479.0 | 814.0 | 820.0 |
| Crypto | 851.0 | 627.5 | 593.5 | 501.0 | 850.0 | 857.5 |
| RayTrace | 2,283.0 | 2,199.5 | 1,172.5 | 995.0 | 2,288.5 | 2,317.5 |
| EarleyBoyer | 1,815.0 | 3,302.5 | 1,390.0 | 1,184.0 | 1,824.0 | 1,843.5 |
| RegExp | 1,345.0 | 1,848.0 | 258.0 | 220.0 | 1,341.0 | 1,365.5 |
| Splay | 2,637.5 | 2,234.5 | 2,319.5 | 2,096.5 | 2,576.5 | 2,683.5 |
| NavierStokes | 1,426.5 | 937.0 | 1,164.0 | 1,064.0 | 1,428.5 | 1,455.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 70.97 | 48.68 | 83.52 | 94.98 | 70.02 | 68.69 |
| `delta-blue` | 166.53 | 170.17 | 227.70 | 278.29 | 161.73 | 163.86 |
| `Babylon` | 88.36 | 64.74 | 101.88 | 121.94 | 86.33 | 86.10 |
| `cdjs` | 482.75 | 393.36 | 687.72 | 807.10 | 474.34 | 477.90 |
| `FlightPlanner` | 49.53 | 36.61 | 73.05 | 85.28 | 50.35 | 48.64 |
| `pdfjs` | 288.96 | 213.81 | 430.55 | 485.65 | 292.16 | 286.46 |
| `typescript-octane` | 3422.99 | 2179.50 | 3167.34 | 3640.98 | 3456.77 | 3473.79 |
| `crypto` | 141.45 | 194.82 | 203.11 | 242.08 | 142.60 | 142.50 |
| `richards` | 238.52 | 215.54 | 299.45 | 381.58 | 226.65 | 239.64 |
| `json-parse-inspector` | 62.57 | 61.55 | 116.92 | 116.70 | 62.55 | 62.21 |
| `json-stringify-inspector` | 26.55 | 32.93 | 143.12 | 182.02 | 26.64 | 26.84 |
| `acorn-wtb` | 2273.45 | 1718.68 | 3460.20 | 3892.97 | 2305.29 | 2242.86 |
| `prettier-wtb` | 1109.30 | 594.94 | 999.23 | 1109.53 | 1110.26 | 1062.35 |
| `async-fs` | 172.28 | 129.24 | 471.25 | 353.96 | 170.26 | 166.88 |
| `lazy-collections` | 115.22 | 176.23 | 106.49 | 120.15 | 115.35 | 113.56 |
| `js-tokens` | 143.25 | 167.01 | 196.63 | 239.23 | 145.58 | 139.95 |
| `bigint-noble-ed25519` | 249.96 | 282.28 | 282.64 | 366.28 | 251.21 | 245.66 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.12) | `66c1de72add4a1a3447ac0f4094583e66b89687459e835d7a0813c034ea7624a` |
| `node` | Node v24.13.0 --jitless | `a2085465bf4a45b1599902cafe2db010a47cd3f17e6335c04d8dede3ceae3806` |
| `bellard` | Bellard QuickJS 2026-06-04 | `f612c6f1ac65be81b58c6b787f4129ba0802e6a18b2a17385472d3839afbb2ab` |
| `ng` | QuickJS-NG 0.17.0 | `e47fd37aab5c0f51084ce2396e563233e19eaa01843839f40108e2a6759e0a93` |
| `density` | QuickJS-Turbo (turbo.12 density) | `66c1de72add4a1a3447ac0f4094583e66b89687459e835d7a0813c034ea7624a` |
| `previous` | QuickJS-Turbo (turbo.11) | `43cdab2ff8496fb92eb1591a5c333bd342cdf2b0bfb380ad4fc66916f11e05bd` |
