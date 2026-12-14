# v0.18.0-turbo.1 · Linux x86-64 (`LINUX_X86_64`)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-14` · Engine commit: `fedd99a0`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,414.4 | 35.20 | 124.64 | 172.0 |
| Node v24.13.0 --jitless | 2,326.9 | 38.62 | 117.77 | 463.6 |
| Bellard QuickJS 2026-06-04 | 1,419.8 | 56.45 | 191.67 | 146.1 |
| QuickJS-NG 0.18.0 | 1,153.4 | 61.69 | 221.77 | 154.6 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,421.3 | 35.27 | 125.09 | 172.0 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,425.0 | 35.13 | 125.29 | 172.1 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,396.8, 2,432.0, 2,123.7, 2,450.0 | 32.84–35.18 |
| Node v24.13.0 --jitless | 2,326.1, 2,327.8, 2,350.6, 2,317.2 | 38.56–38.66 |
| Bellard QuickJS 2026-06-04 | 1,422.6, 1,410.6, 1,423.1, 1,417.0 | 56.39–56.55 |
| QuickJS-NG 0.18.0 | 1,162.8, 1,152.9, 1,141.4, 1,154.0 | 59.92–61.85 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,417.1, 2,432.3, 2,336.6, 2,425.5 | 32.37–35.17 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,420.0, 2,430.0, 2,357.6, 2,438.4 | 33.89–35.60 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,502.5 | 1,335.5 | 1,025.0 | 737.0 | 1,488.0 | 1,498.0 |
| DeltaBlue | 1,378.5 | 1,509.0 | 987.0 | 799.0 | 1,354.5 | 1,379.5 |
| Crypto | 1,649.0 | 1,161.5 | 1,035.0 | 901.0 | 1,673.0 | 1,649.5 |
| RayTrace | 3,229.0 | 3,343.5 | 1,679.5 | 1,362.0 | 3,327.0 | 3,324.5 |
| EarleyBoyer | 3,119.5 | 5,530.5 | 2,356.0 | 1,943.5 | 3,120.5 | 3,103.0 |
| RegExp | 2,305.0 | 3,347.5 | 437.0 | 350.0 | 2,296.0 | 2,317.0 |
| Splay | 4,316.0 | 3,488.5 | 3,577.0 | 3,111.5 | 4,303.0 | 4,324.0 |
| NavierStokes | 3,369.5 | 1,732.0 | 2,541.5 | 2,026.0 | 3,389.5 | 3,408.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 36.32 | 28.00 | 51.65 | 61.26 | 36.69 | 37.00 |
| `delta-blue` | 94.67 | 87.76 | 131.57 | 165.43 | 96.30 | 95.08 |
| `Babylon` | 63.01 | 50.65 | 78.47 | 94.62 | 63.39 | 63.07 |
| `cdjs` | 242.08 | 234.37 | 395.63 | 487.91 | 242.64 | 245.50 |
| `FlightPlanner` | 35.15 | 23.07 | 50.70 | 62.32 | 34.93 | 36.32 |
| `pdfjs` | 157.66 | 130.17 | 238.66 | 287.40 | 157.38 | 160.15 |
| `typescript-octane` | 2023.34 | 1537.32 | 2192.58 | 2589.24 | 2039.03 | 2036.59 |
| `crypto` | 72.55 | 104.24 | 116.67 | 134.12 | 71.94 | 71.36 |
| `richards` | 118.25 | 128.60 | 167.50 | 235.78 | 118.31 | 116.88 |
| `json-parse-inspector` | 39.67 | 43.25 | 76.09 | 73.50 | 40.12 | 39.74 |
| `json-stringify-inspector` | 19.16 | 24.69 | 86.71 | 108.28 | 19.36 | 18.92 |
| `acorn-wtb` | 1641.10 | 1259.14 | 2429.85 | 2679.56 | 1627.32 | 1627.26 |
| `prettier-wtb` | 709.45 | 424.89 | 707.51 | 798.96 | 706.37 | 711.26 |
| `async-fs` | 101.61 | 75.93 | 304.09 | 223.66 | 101.60 | 101.66 |
| `lazy-collections` | 64.67 | 103.21 | 65.41 | 69.65 | 64.59 | 65.06 |
| `js-tokens` | 91.47 | 102.75 | 141.89 | 167.34 | 91.64 | 96.67 |
| `bigint-noble-ed25519` | 157.61 | 194.31 | 181.61 | 249.10 | 161.33 | 154.20 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.1) | `32ff7dc22272325da652743369887cb6392a6aebfbb66dbfda520cb91f384d3c` |
| `node` | Node v24.13.0 --jitless | `53fb205ae78805130177e24bcb459a69a1518c8d98f8965f31d85aae7ea840fc` |
| `bellard` | Bellard QuickJS 2026-06-04 | `320f09b5f702dd87baaba1e88c42f7bf197baebb845115a983b839e138dd1df6` |
| `ng` | QuickJS-NG 0.18.0 | `9e1b750249358a3f3eb93f73572743b3b8ee5a1ee71ba0f616831e8a3be504db` |
| `density` | QuickJS-Turbo (0.18.0-turbo.1 density) | `32ff7dc22272325da652743369887cb6392a6aebfbb66dbfda520cb91f384d3c` |
| `previous` | QuickJS-Turbo (0.17.0-turbo.13) | `3a5dc90f7e38ac3494d0ca1018097669fbee9b5aeed100d4d5325d49c7a4ddae` |
