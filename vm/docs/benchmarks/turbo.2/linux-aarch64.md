# v0.18.0-turbo.2 · Linux ARM64 (`LINUX_AARCH64`)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-15` · Engine commit: `4581f664`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 1,385.6 | 56.74 | 203.74 | 171.8 |
| Node v24.13.0 --jitless | 1,379.0 | 63.72 | 184.84 | 267.4 |
| Bellard QuickJS 2026-06-04 | 835.8 | 96.00 | 300.70 | 145.9 |
| QuickJS-NG 0.18.0 | 710.7 | 102.93 | 343.03 | 154.4 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 1,381.9 | 56.36 | 202.67 | 171.7 |
| QuickJS-Turbo (0.18.0-turbo.1) | 1,388.0 | 56.12 | 204.43 | 171.7 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 1,390.2, 1,388.0, 1,381.2, 1,383.2 | 50.94–54.78 |
| Node v24.13.0 --jitless | 1,376.8, 1,381.8, 1,381.3, 1,374.8 | 63.56–63.91 |
| Bellard QuickJS 2026-06-04 | 837.2, 827.4, 840.3, 834.4 | 95.72–96.53 |
| QuickJS-NG 0.18.0 | 706.8, 709.4, 712.0, 715.2 | 94.81–101.20 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 1,377.6, 1,387.7, 1,380.5, 1,383.4 | 49.49–53.88 |
| QuickJS-Turbo (0.18.0-turbo.1) | 1,384.1, 1,390.2, 1,388.2, 1,387.8 | 50.91–54.09 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 786.0 | 821.0 | 592.0 | 462.0 | 787.5 | 786.5 |
| DeltaBlue | 811.0 | 884.5 | 581.5 | 478.0 | 810.0 | 816.0 |
| Crypto | 863.5 | 628.0 | 596.5 | 501.0 | 863.5 | 866.0 |
| RayTrace | 2,458.0 | 2,199.0 | 1,174.0 | 993.5 | 2,441.0 | 2,477.5 |
| EarleyBoyer | 1,872.5 | 3,307.5 | 1,400.5 | 1,183.0 | 1,863.0 | 1,847.5 |
| RegExp | 1,359.5 | 1,854.0 | 258.0 | 220.0 | 1,357.0 | 1,374.5 |
| Splay | 2,712.0 | 2,267.0 | 2,370.5 | 2,153.0 | 2,685.0 | 2,685.0 |
| NavierStokes | 1,461.5 | 937.0 | 1,164.0 | 1,067.5 | 1,461.0 | 1,461.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 67.30 | 55.45 | 84.06 | 96.93 | 67.11 | 68.83 |
| `delta-blue` | 163.18 | 149.52 | 223.03 | 276.48 | 160.30 | 165.13 |
| `Babylon` | 84.70 | 64.29 | 101.58 | 123.20 | 85.72 | 85.74 |
| `cdjs` | 482.07 | 390.61 | 790.56 | 820.23 | 486.25 | 488.35 |
| `FlightPlanner` | 48.68 | 37.06 | 70.63 | 84.87 | 48.04 | 48.48 |
| `pdfjs` | 290.15 | 216.14 | 432.69 | 484.08 | 293.19 | 288.33 |
| `typescript-octane` | 3261.32 | 2141.25 | 3143.41 | 3645.76 | 3223.53 | 3286.10 |
| `crypto` | 141.68 | 193.86 | 202.95 | 242.27 | 139.58 | 139.49 |
| `richards` | 224.88 | 214.36 | 299.80 | 381.85 | 224.40 | 224.42 |
| `json-parse-inspector` | 64.93 | 62.34 | 115.65 | 116.84 | 63.25 | 64.56 |
| `json-stringify-inspector` | 26.57 | 32.71 | 142.33 | 182.21 | 26.82 | 26.61 |
| `acorn-wtb` | 2251.10 | 1732.32 | 3474.81 | 3864.83 | 2259.97 | 2268.04 |
| `prettier-wtb` | 1131.47 | 600.86 | 966.92 | 1106.20 | 1047.38 | 1051.58 |
| `async-fs` | 166.12 | 129.97 | 471.56 | 355.33 | 165.76 | 166.01 |
| `lazy-collections` | 112.87 | 176.80 | 105.47 | 120.07 | 113.45 | 113.75 |
| `js-tokens` | 136.30 | 167.35 | 196.06 | 238.56 | 138.80 | 147.18 |
| `bigint-noble-ed25519` | 243.07 | 283.36 | 283.08 | 362.78 | 245.61 | 244.13 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.2) | `b6474c8209035b86d8363f8ef0f44710e53bb15a258eb75a5e4ba9922a086427` |
| `node` | Node v24.13.0 --jitless | `a2085465bf4a45b1599902cafe2db010a47cd3f17e6335c04d8dede3ceae3806` |
| `bellard` | Bellard QuickJS 2026-06-04 | `6028bc87ced18a5b3dfbed66ef66d6c96e0d84eb54a8c7fabbc3c154bcbe4f94` |
| `ng` | QuickJS-NG 0.18.0 | `5b6b9e681a5178682d497c90231e272a289c16ebbaf0441793c8854c2285f55a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.2 density) | `b6474c8209035b86d8363f8ef0f44710e53bb15a258eb75a5e4ba9922a086427` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.1) | `395c6cc507cc0d71f61bf19317814af2e27516498b8b7bce68730eb550a82b49` |
