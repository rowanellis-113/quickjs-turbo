# v0.18.0-turbo.4 · Linux ARM64 (`LINUX_AARCH64`)

`AWS Graviton2 · GCC 13 · CPU 1` · `2026-12-19` · Build `faa017e4`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 1,359.8 | 56.50 | 202.77 | 171.9 |
| Node v24.13.0 --jitless | 1,375.2 | 63.71 | 185.45 | 265.5 |
| Bellard QuickJS 2026-06-04 | 837.4 | 96.58 | 300.00 | 145.9 |
| QuickJS-NG 0.18.0 | 715.2 | 101.78 | 342.89 | 154.4 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 1,368.0 | 55.33 | 202.66 | 171.7 |
| QuickJS-Turbo (0.18.0-turbo.3) | 1,370.2 | 54.83 | 204.66 | 171.8 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 1,368.1, 1,351.4, 1,349.7, 1,377.0 | 52.02–55.92 |
| Node v24.13.0 --jitless | 1,375.0, 1,375.3, 1,367.4, 1,379.6 | 63.65–63.93 |
| Bellard QuickJS 2026-06-04 | 838.5, 843.1, 835.9, 836.3 | 95.79–96.91 |
| QuickJS-NG 0.18.0 | 715.8, 714.6, 715.9, 705.8 | 90.26–99.89 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 1,370.7, 1,350.5, 1,368.4, 1,367.5 | 47.90–53.68 |
| QuickJS-Turbo (0.18.0-turbo.3) | 1,374.8, 1,335.3, 1,373.3, 1,367.1 | 48.42–55.31 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 769.0 | 820.5 | 592.0 | 462.5 | 767.0 | 773.0 |
| DeltaBlue | 802.5 | 882.5 | 580.0 | 479.5 | 804.0 | 808.0 |
| Crypto | 844.5 | 628.0 | 595.5 | 501.5 | 846.5 | 853.5 |
| RayTrace | 2,372.5 | 2,175.5 | 1,184.0 | 1,015.5 | 2,368.5 | 2,380.0 |
| EarleyBoyer | 1,856.0 | 3,307.5 | 1,406.0 | 1,197.5 | 1,879.5 | 1,875.0 |
| RegExp | 1,380.5 | 1,858.0 | 258.0 | 218.0 | 1,375.5 | 1,379.5 |
| Splay | 2,655.5 | 2,235.5 | 2,386.5 | 2,169.0 | 2,668.5 | 2,664.0 |
| NavierStokes | 1,417.0 | 937.5 | 1,167.0 | 1,066.0 | 1,417.5 | 1,422.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 61.39 | 49.66 | 85.41 | 96.78 | 61.90 | 61.68 |
| `delta-blue` | 163.34 | 149.25 | 223.69 | 276.10 | 163.58 | 161.01 |
| `Babylon` | 86.46 | 74.44 | 102.75 | 121.55 | 86.34 | 86.76 |
| `cdjs` | 499.22 | 390.96 | 673.58 | 821.17 | 485.43 | 514.53 |
| `FlightPlanner` | 48.00 | 36.74 | 70.36 | 84.60 | 47.95 | 49.43 |
| `pdfjs` | 287.34 | 215.30 | 430.89 | 485.44 | 288.40 | 287.84 |
| `typescript-octane` | 3229.81 | 2154.57 | 3142.98 | 3622.35 | 3229.90 | 3298.32 |
| `crypto` | 142.40 | 192.43 | 202.52 | 241.92 | 140.01 | 140.18 |
| `richards` | 228.63 | 214.18 | 299.83 | 382.45 | 229.37 | 229.03 |
| `json-parse-inspector` | 63.93 | 61.54 | 115.88 | 117.59 | 64.64 | 64.28 |
| `json-stringify-inspector` | 26.42 | 32.49 | 142.33 | 181.87 | 26.33 | 26.71 |
| `acorn-wtb` | 2238.29 | 1718.27 | 3476.02 | 3903.68 | 2283.80 | 2274.96 |
| `prettier-wtb` | 1008.48 | 620.16 | 1001.82 | 1104.28 | 1007.41 | 1022.48 |
| `async-fs` | 168.07 | 128.35 | 475.82 | 351.61 | 173.41 | 181.42 |
| `lazy-collections` | 111.46 | 184.18 | 110.54 | 120.53 | 111.94 | 113.15 |
| `js-tokens` | 149.57 | 168.20 | 197.72 | 240.10 | 143.17 | 142.52 |
| `bigint-noble-ed25519` | 246.99 | 282.73 | 282.66 | 363.64 | 247.73 | 248.48 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.4) | `b6750a0ade90a6240640ad66f104019a89bc5b6740485ad8deda114b87187e0f` |
| `node` | Node v24.13.0 --jitless | `a2085465bf4a45b1599902cafe2db010a47cd3f17e6335c04d8dede3ceae3806` |
| `bellard` | Bellard QuickJS 2026-06-04 | `6028bc87ced18a5b3dfbed66ef66d6c96e0d84eb54a8c7fabbc3c154bcbe4f94` |
| `ng` | QuickJS-NG 0.18.0 | `5b6b9e681a5178682d497c90231e272a289c16ebbaf0441793c8854c2285f55a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.4 density) | `b6750a0ade90a6240640ad66f104019a89bc5b6740485ad8deda114b87187e0f` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.3) | `9832877fbce025cc7fd9782c9bce0f0426cd62cabe8895d1b6656263cbb38da3` |
