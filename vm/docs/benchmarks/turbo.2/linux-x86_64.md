# v0.18.0-turbo.2 · Linux x86-64 (`LINUX_X86_64`)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-15` · Engine commit: `4581f664`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,428.1 | 35.35 | 123.63 | 172.1 |
| Node v24.13.0 --jitless | 2,346.2 | 38.69 | 117.60 | 463.2 |
| Bellard QuickJS 2026-06-04 | 1,452.6 | 55.65 | 189.52 | 146.1 |
| QuickJS-NG 0.18.0 | 1,172.0 | 61.89 | 222.05 | 154.7 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 2,456.9 | 35.36 | 123.63 | 172.1 |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,434.3 | 35.06 | 125.18 | 172.0 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,399.2, 2,455.1, 2,431.3, 2,424.8 | 33.92–35.43 |
| Node v24.13.0 --jitless | 2,358.0, 2,332.0, 2,361.8, 2,334.3 | 38.66–38.78 |
| Bellard QuickJS 2026-06-04 | 1,451.4, 1,449.1, 1,457.7, 1,453.9 | 55.47–55.82 |
| QuickJS-NG 0.18.0 | 1,159.3, 1,172.9, 1,171.1, 1,173.2 | 59.61–62.25 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 2,420.3, 2,457.9, 2,460.0, 2,456.0 | 33.27–35.37 |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,415.3, 2,435.0, 2,433.6, 2,436.2 | 31.72–35.14 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,504.5 | 1,347.5 | 1,050.0 | 736.0 | 1,499.0 | 1,504.0 |
| DeltaBlue | 1,381.0 | 1,499.0 | 978.0 | 802.5 | 1,387.5 | 1,361.5 |
| Crypto | 1,667.0 | 1,163.0 | 1,147.5 | 907.5 | 1,676.5 | 1,670.5 |
| RayTrace | 3,229.5 | 3,356.0 | 1,706.5 | 1,379.5 | 3,371.0 | 3,326.5 |
| EarleyBoyer | 3,209.0 | 5,523.5 | 2,380.5 | 1,950.0 | 3,216.5 | 3,108.0 |
| RegExp | 2,310.0 | 3,363.5 | 443.0 | 380.0 | 2,298.5 | 2,317.0 |
| Splay | 4,322.5 | 3,612.5 | 3,650.0 | 3,158.0 | 4,390.0 | 4,352.5 |
| NavierStokes | 3,433.0 | 1,735.5 | 2,577.0 | 2,042.5 | 3,441.0 | 3,424.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 36.33 | 27.90 | 51.52 | 61.58 | 36.49 | 36.60 |
| `delta-blue` | 93.59 | 87.43 | 130.80 | 165.14 | 93.96 | 96.27 |
| `Babylon` | 62.66 | 50.20 | 78.35 | 94.42 | 63.45 | 63.64 |
| `cdjs` | 241.58 | 234.72 | 393.24 | 489.89 | 242.45 | 244.87 |
| `FlightPlanner` | 34.50 | 22.96 | 50.66 | 62.61 | 34.05 | 36.77 |
| `pdfjs` | 158.66 | 129.82 | 236.48 | 285.00 | 158.20 | 161.77 |
| `typescript-octane` | 2019.22 | 1541.73 | 2191.16 | 2582.76 | 2020.82 | 2047.13 |
| `crypto` | 72.74 | 104.00 | 105.39 | 134.18 | 71.49 | 71.59 |
| `richards` | 117.39 | 129.68 | 166.28 | 240.97 | 116.91 | 116.56 |
| `json-parse-inspector` | 38.99 | 43.14 | 75.58 | 74.10 | 39.62 | 39.12 |
| `json-stringify-inspector` | 18.96 | 25.78 | 86.65 | 106.82 | 18.96 | 19.41 |
| `acorn-wtb` | 1639.31 | 1259.31 | 2441.71 | 2703.84 | 1637.51 | 1664.95 |
| `prettier-wtb` | 710.34 | 422.94 | 704.98 | 797.07 | 709.34 | 714.92 |
| `async-fs` | 97.56 | 74.60 | 301.06 | 227.20 | 98.10 | 98.29 |
| `lazy-collections` | 64.11 | 102.19 | 64.89 | 69.52 | 64.87 | 64.94 |
| `js-tokens` | 91.37 | 102.14 | 137.93 | 165.82 | 90.53 | 91.84 |
| `bigint-noble-ed25519` | 154.14 | 191.47 | 180.95 | 247.65 | 152.61 | 153.87 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.2) | `913e58c42e1e41fba94a92d1ea455e80e3a1f6c1fcfacafeca67227dfacbb61f` |
| `node` | Node v24.13.0 --jitless | `53fb205ae78805130177e24bcb459a69a1518c8d98f8965f31d85aae7ea840fc` |
| `bellard` | Bellard QuickJS 2026-06-04 | `320f09b5f702dd87baaba1e88c42f7bf197baebb845115a983b839e138dd1df6` |
| `ng` | QuickJS-NG 0.18.0 | `9e1b750249358a3f3eb93f73572743b3b8ee5a1ee71ba0f616831e8a3be504db` |
| `density` | QuickJS-Turbo (0.18.0-turbo.2 density) | `913e58c42e1e41fba94a92d1ea455e80e3a1f6c1fcfacafeca67227dfacbb61f` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.1) | `32ff7dc22272325da652743369887cb6392a6aebfbb66dbfda520cb91f384d3c` |
