# v0.17.0-turbo.11 · Linux ARM64 (`LINUX_AARCH64`)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-09` · Engine commit: `6508eeea`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 1,359.0 | 55.23 | 206.54 | 171.7 |
| Node v24.13.0 --jitless | 1,372.7 | 63.77 | 183.57 | 262.2 |
| Bellard QuickJS 2026-06-04 | 833.2 | 97.02 | 299.48 | 145.9 |
| QuickJS-NG 0.17.0 | 712.4 | 102.72 | 342.10 | 154.4 |
| QuickJS-Turbo (turbo.11 density) | 1,355.3 | 55.99 | 205.36 | 171.8 |
| QuickJS-Turbo (turbo.10) | 1,347.5 | 56.86 | 210.30 | 171.7 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.11) | 1,360.8, 1,357.2, 1,356.8, 1,360.8 | 51.20–54.13 |
| Node v24.13.0 --jitless | 1,367.6, 1,370.5, 1,379.3, 1,374.9 | 63.68–63.87 |
| Bellard QuickJS 2026-06-04 | 833.8, 832.6, 837.1, 827.4 | 96.41–97.48 |
| QuickJS-NG 0.17.0 | 712.7, 706.6, 712.1, 713.6 | 86.13–99.26 |
| QuickJS-Turbo (turbo.11 density) | 1,362.6, 1,350.6, 1,351.7, 1,358.9 | 51.66–55.84 |
| QuickJS-Turbo (turbo.10) | 1,347.2, 1,351.8, 1,346.9, 1,347.7 | 49.15–56.19 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 773.5 | 820.5 | 591.0 | 462.0 | 772.5 | 774.5 |
| DeltaBlue | 814.0 | 883.0 | 580.5 | 479.5 | 813.5 | 808.5 |
| Crypto | 855.5 | 626.0 | 589.5 | 498.0 | 852.5 | 829.5 |
| RayTrace | 2,232.5 | 2,199.5 | 1,183.0 | 1,021.5 | 2,226.5 | 2,247.0 |
| EarleyBoyer | 1,830.0 | 3,297.0 | 1,390.5 | 1,194.5 | 1,840.0 | 1,824.0 |
| RegExp | 1,361.5 | 1,847.5 | 258.0 | 220.0 | 1,354.5 | 1,312.5 |
| Splay | 2,671.5 | 2,219.5 | 2,310.0 | 2,112.5 | 2,662.5 | 2,692.0 |
| NavierStokes | 1,450.5 | 937.5 | 1,165.5 | 1,062.0 | 1,447.5 | 1,448.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 69.28 | 49.70 | 85.76 | 97.21 | 68.97 | 73.86 |
| `delta-blue` | 166.65 | 149.56 | 223.95 | 273.94 | 165.85 | 167.19 |
| `Babylon` | 87.33 | 64.55 | 102.19 | 121.76 | 85.53 | 87.32 |
| `cdjs` | 473.43 | 389.31 | 675.30 | 810.07 | 476.36 | 479.44 |
| `FlightPlanner` | 48.06 | 36.14 | 69.53 | 83.16 | 47.84 | 53.20 |
| `pdfjs` | 288.90 | 213.83 | 430.88 | 484.86 | 291.25 | 299.36 |
| `typescript-octane` | 3434.51 | 2173.50 | 3175.29 | 3624.87 | 3464.61 | 3411.25 |
| `crypto` | 141.06 | 193.94 | 202.82 | 242.40 | 140.66 | 145.12 |
| `richards` | 238.50 | 214.29 | 299.78 | 387.03 | 227.19 | 239.31 |
| `json-parse-inspector` | 62.47 | 65.37 | 115.52 | 116.72 | 62.67 | 64.23 |
| `json-stringify-inspector` | 26.24 | 32.46 | 142.57 | 182.33 | 26.27 | 26.23 |
| `acorn-wtb` | 2290.34 | 1727.52 | 3481.16 | 3864.86 | 2305.32 | 2324.32 |
| `prettier-wtb` | 1083.24 | 599.55 | 971.34 | 1100.26 | 1068.42 | 1129.93 |
| `async-fs` | 168.61 | 129.15 | 472.38 | 354.10 | 169.23 | 169.33 |
| `lazy-collections` | 116.71 | 175.80 | 107.93 | 120.90 | 114.87 | 117.33 |
| `js-tokens` | 149.98 | 164.98 | 203.14 | 237.60 | 145.97 | 142.09 |
| `bigint-noble-ed25519` | 246.52 | 284.36 | 283.54 | 363.24 | 248.48 | 252.60 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.11) | `b8b2c73c80a987837608c7b5fb4b399f22ab97798f1cd231a5a0ef6fea456bb6` |
| `node` | Node v24.13.0 --jitless | `a2085465bf4a45b1599902cafe2db010a47cd3f17e6335c04d8dede3ceae3806` |
| `bellard` | Bellard QuickJS 2026-06-04 | `2390c686582a6085f125c3bd643888b48caac25f247dd4676338b8718c76f85f` |
| `ng` | QuickJS-NG 0.17.0 | `e47fd37aab5c0f51084ce2396e563233e19eaa01843839f40108e2a6759e0a93` |
| `density` | QuickJS-Turbo (turbo.11 density) | `b8b2c73c80a987837608c7b5fb4b399f22ab97798f1cd231a5a0ef6fea456bb6` |
| `previous` | QuickJS-Turbo (turbo.10) | `bff7b6698b77cad86d1794ce6673e9f8682683c4e32f72bd7d72a92b4d7f5ae6` |
