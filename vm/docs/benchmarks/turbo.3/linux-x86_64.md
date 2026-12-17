# v0.18.0-turbo.3 · Linux x86-64 (`LINUX_X86_64`)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-16` · Engine commit: `60cf9195`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,433.0 | 35.54 | 124.08 | 172.1 |
| Node v24.13.0 --jitless | 2,307.4 | 38.58 | 118.13 | 463.1 |
| Bellard QuickJS 2026-06-04 | 1,430.1 | 55.74 | 191.16 | 146.0 |
| QuickJS-NG 0.18.0 | 1,164.5 | 61.56 | 222.86 | 154.6 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,431.5 | 35.46 | 124.46 | 172.2 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,433.1 | 35.40 | 124.82 | 172.1 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,419.9, 2,445.8, 2,434.1, 2,432.0 | 33.75–35.98 |
| Node v24.13.0 --jitless | 2,293.1, 2,310.6, 2,313.7, 2,304.2 | 38.55–38.61 |
| Bellard QuickJS 2026-06-04 | 1,441.9, 1,427.4, 1,432.8, 1,421.6 | 55.60–55.88 |
| QuickJS-NG 0.18.0 | 1,164.1, 1,170.0, 1,165.0, 1,140.3 | 57.09–61.64 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,418.0, 2,429.5, 2,433.4, 2,442.0 | 34.38–35.60 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,455.1, 2,433.6, 2,432.6, 2,419.4 | 33.79–35.45 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,502.0 | 1,317.0 | 1,028.5 | 739.0 | 1,501.5 | 1,502.5 |
| DeltaBlue | 1,383.0 | 1,503.0 | 975.5 | 794.0 | 1,382.0 | 1,380.5 |
| Crypto | 1,665.0 | 1,150.5 | 1,144.5 | 904.0 | 1,660.0 | 1,667.5 |
| RayTrace | 3,290.0 | 3,309.5 | 1,666.0 | 1,366.5 | 3,306.0 | 3,350.5 |
| EarleyBoyer | 3,201.0 | 5,514.5 | 2,301.0 | 1,944.5 | 3,185.5 | 3,210.0 |
| RegExp | 2,302.5 | 3,251.0 | 438.5 | 377.5 | 2,308.0 | 2,313.5 |
| Splay | 4,324.0 | 3,420.0 | 3,576.0 | 3,107.5 | 4,253.0 | 4,306.0 |
| NavierStokes | 3,429.0 | 1,731.5 | 2,557.0 | 2,049.5 | 3,436.5 | 3,404.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 32.87 | 27.83 | 51.67 | 60.91 | 33.47 | 36.70 |
| `delta-blue` | 93.61 | 87.96 | 132.14 | 165.24 | 93.86 | 93.75 |
| `Babylon` | 63.85 | 50.09 | 79.72 | 94.17 | 64.00 | 63.06 |
| `cdjs` | 240.78 | 235.06 | 397.03 | 489.82 | 242.59 | 242.83 |
| `FlightPlanner` | 34.92 | 23.07 | 52.58 | 66.85 | 34.52 | 37.11 |
| `pdfjs` | 155.24 | 130.08 | 238.43 | 285.60 | 155.55 | 160.20 |
| `typescript-octane` | 2033.04 | 1543.50 | 2221.16 | 2590.60 | 2041.86 | 2025.25 |
| `crypto` | 71.88 | 104.61 | 105.44 | 136.09 | 73.12 | 71.49 |
| `richards` | 116.75 | 129.05 | 165.92 | 235.31 | 117.59 | 116.74 |
| `json-parse-inspector` | 38.78 | 43.78 | 75.69 | 74.56 | 39.27 | 38.48 |
| `json-stringify-inspector` | 19.05 | 24.74 | 86.70 | 107.34 | 18.83 | 19.67 |
| `acorn-wtb` | 1639.83 | 1260.49 | 2474.96 | 2691.64 | 1641.74 | 1643.26 |
| `prettier-wtb` | 692.25 | 423.32 | 709.81 | 796.84 | 687.70 | 717.81 |
| `async-fs` | 110.67 | 73.96 | 304.18 | 222.98 | 110.89 | 98.83 |
| `lazy-collections` | 66.73 | 103.67 | 65.12 | 69.08 | 66.99 | 65.92 |
| `js-tokens` | 93.20 | 109.83 | 139.11 | 169.57 | 92.71 | 92.35 |
| `bigint-noble-ed25519` | 155.08 | 193.75 | 181.76 | 250.35 | 156.11 | 152.50 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.3) | `2f0d84636a954214bdcfc7864ca110691ab5f3a71bfe0e712505b83bcd34bd85` |
| `node` | Node v24.13.0 --jitless | `53fb205ae78805130177e24bcb459a69a1518c8d98f8965f31d85aae7ea840fc` |
| `bellard` | Bellard QuickJS 2026-06-04 | `320f09b5f702dd87baaba1e88c42f7bf197baebb845115a983b839e138dd1df6` |
| `ng` | QuickJS-NG 0.18.0 | `9e1b750249358a3f3eb93f73572743b3b8ee5a1ee71ba0f616831e8a3be504db` |
| `density` | QuickJS-Turbo (0.18.0-turbo.3 density) | `2f0d84636a954214bdcfc7864ca110691ab5f3a71bfe0e712505b83bcd34bd85` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.2) | `913e58c42e1e41fba94a92d1ea455e80e3a1f6c1fcfacafeca67227dfacbb61f` |
