# v0.17.0-turbo.13 · Linux x86-64 (`LINUX_X86_64`)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-12` · Engine commit: `4f390cbd`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 2,430.4 | 35.30 | 125.45 | 172.0 |
| Node v24.13.0 --jitless | 2,335.8 | 38.50 | 117.04 | 463.0 |
| Bellard QuickJS 2026-06-04 | 1,447.7 | 55.59 | 190.25 | 146.0 |
| QuickJS-NG 0.17.0 | 1,167.5 | 61.63 | 221.26 | 154.6 |
| QuickJS-Turbo (turbo.13 density) | 2,432.2 | 35.34 | 124.72 | 171.9 |
| QuickJS-Turbo (turbo.12) | 2,387.8 | 35.30 | 128.70 | 172.0 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.13) | 2,426.4, 2,434.4, 2,436.7, 2,412.7 | 35.18–35.32 |
| Node v24.13.0 --jitless | 2,371.5, 2,312.9, 2,339.2, 2,332.4 | 38.47–38.53 |
| Bellard QuickJS 2026-06-04 | 1,450.9, 1,445.0, 1,450.5, 1,439.2 | 55.55–55.79 |
| QuickJS-NG 0.17.0 | 1,171.8, 1,162.5, 1,167.8, 1,167.2 | 57.82–61.77 |
| QuickJS-Turbo (turbo.13 density) | 2,434.4, 2,430.0, 2,421.4, 2,434.6 | 34.90–35.44 |
| QuickJS-Turbo (turbo.12) | 2,397.8, 2,406.8, 2,317.3, 2,377.7 | 33.93–35.33 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,496.5 | 1,332.5 | 1,032.0 | 735.5 | 1,507.0 | 1,436.5 |
| DeltaBlue | 1,382.0 | 1,510.5 | 985.0 | 801.0 | 1,378.0 | 1,374.0 |
| Crypto | 1,670.5 | 1,162.0 | 1,147.0 | 903.0 | 1,674.0 | 1,659.5 |
| RayTrace | 3,362.0 | 3,354.5 | 1,696.5 | 1,385.0 | 3,367.0 | 3,128.5 |
| EarleyBoyer | 3,097.5 | 5,507.0 | 2,382.0 | 1,955.0 | 3,102.0 | 3,123.0 |
| RegExp | 2,348.0 | 3,347.0 | 437.5 | 378.5 | 2,338.5 | 2,273.5 |
| Splay | 4,244.0 | 3,563.0 | 3,638.5 | 3,138.5 | 4,238.0 | 4,287.5 |
| NavierStokes | 3,424.0 | 1,735.5 | 2,565.5 | 2,049.5 | 3,403.0 | 3,392.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 36.66 | 27.36 | 51.84 | 61.34 | 36.93 | 50.39 |
| `delta-blue` | 95.14 | 87.78 | 131.49 | 167.47 | 95.90 | 94.74 |
| `Babylon` | 63.50 | 49.97 | 79.03 | 94.38 | 63.14 | 63.62 |
| `cdjs` | 246.70 | 235.04 | 392.09 | 488.19 | 244.77 | 244.94 |
| `FlightPlanner` | 35.21 | 23.15 | 51.60 | 62.49 | 35.14 | 36.64 |
| `pdfjs` | 159.68 | 130.01 | 238.12 | 284.81 | 158.50 | 156.44 |
| `typescript-octane` | 2047.56 | 1538.52 | 2192.54 | 2587.33 | 2023.55 | 2139.01 |
| `crypto` | 71.50 | 104.54 | 105.58 | 134.15 | 72.53 | 72.32 |
| `richards` | 122.27 | 129.08 | 165.82 | 234.55 | 117.82 | 122.72 |
| `json-parse-inspector` | 40.21 | 42.50 | 75.41 | 73.93 | 39.23 | 40.55 |
| `json-stringify-inspector` | 19.41 | 24.59 | 86.86 | 106.72 | 19.29 | 19.39 |
| `acorn-wtb` | 1633.88 | 1253.06 | 2432.17 | 2673.11 | 1619.47 | 1632.16 |
| `prettier-wtb` | 714.64 | 422.70 | 706.76 | 797.88 | 712.67 | 725.52 |
| `async-fs` | 100.22 | 73.45 | 302.11 | 223.28 | 100.27 | 101.24 |
| `lazy-collections` | 66.21 | 102.84 | 65.46 | 68.76 | 65.93 | 68.40 |
| `js-tokens` | 91.86 | 102.33 | 139.61 | 166.14 | 91.20 | 92.07 |
| `bigint-noble-ed25519` | 154.50 | 192.38 | 180.98 | 248.00 | 154.00 | 151.83 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.13) | `11ab4985fa948f321edefd7c6003b9f0f830b40e3765f9763274c77ffc20a4f8` |
| `node` | Node v24.13.0 --jitless | `53fb205ae78805130177e24bcb459a69a1518c8d98f8965f31d85aae7ea840fc` |
| `bellard` | Bellard QuickJS 2026-06-04 | `320f09b5f702dd87baaba1e88c42f7bf197baebb845115a983b839e138dd1df6` |
| `ng` | QuickJS-NG 0.17.0 | `097820648e86d0ccb2c8ec28c5f69012e1db5dcbb14957c992d7ffb485a156a2` |
| `density` | QuickJS-Turbo (turbo.13 density) | `11ab4985fa948f321edefd7c6003b9f0f830b40e3765f9763274c77ffc20a4f8` |
| `previous` | QuickJS-Turbo (turbo.12) | `0671dd33cb15f6db84fef7d7e175c3146abc15b2e24f6c2e824dd743d3bf93ce` |
