# v0.17.0-turbo.11 · Linux x86-64 (`LINUX_X86_64`)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-09` · Engine commit: `6508eeea`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 2,425.6 | 35.25 | 124.74 | 172.0 |
| Node v24.13.0 --jitless | 2,375.1 | 38.45 | 115.65 | 463.5 |
| Bellard QuickJS 2026-06-04 | 1,455.8 | 55.42 | 188.95 | 146.1 |
| QuickJS-NG 0.17.0 | 1,193.7 | 61.38 | 219.78 | 154.6 |
| QuickJS-Turbo (turbo.11 density) | 2,416.5 | 35.21 | 124.90 | 172.0 |
| QuickJS-Turbo (turbo.10) | 2,395.4 | 34.95 | 127.18 | 171.9 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.11) | 2,374.3, 2,452.2, 2,424.1, 2,427.1 | 34.54–35.47 |
| Node v24.13.0 --jitless | 2,376.7, 2,365.8, 2,373.6, 2,378.2 | 38.33–38.57 |
| Bellard QuickJS 2026-06-04 | 1,463.4, 1,449.7, 1,461.8, 1,449.8 | 55.08–55.81 |
| QuickJS-NG 0.17.0 | 1,174.6, 1,199.6, 1,197.4, 1,189.9 | 57.15–62.46 |
| QuickJS-Turbo (turbo.11 density) | 2,395.5, 2,438.8, 2,437.6, 2,383.0 | 34.32–35.79 |
| QuickJS-Turbo (turbo.10) | 2,402.6, 2,398.0, 2,392.7, 2,385.2 | 32.88–35.07 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,449.0 | 1,354.0 | 1,044.5 | 762.0 | 1,431.0 | 1,465.0 |
| DeltaBlue | 1,366.5 | 1,509.0 | 982.5 | 807.0 | 1,383.5 | 1,399.5 |
| Crypto | 1,749.0 | 1,169.5 | 1,149.5 | 928.5 | 1,739.5 | 1,670.0 |
| RayTrace | 3,199.0 | 3,364.5 | 1,722.0 | 1,410.5 | 3,171.0 | 3,159.5 |
| EarleyBoyer | 3,122.0 | 5,608.5 | 2,383.5 | 1,962.5 | 3,127.0 | 3,075.5 |
| RegExp | 2,276.0 | 3,364.0 | 443.5 | 380.0 | 2,261.5 | 2,282.0 |
| Splay | 4,494.0 | 3,839.0 | 3,742.5 | 3,231.5 | 4,480.5 | 4,437.5 |
| NavierStokes | 3,414.0 | 1,760.5 | 2,551.0 | 2,074.5 | 3,422.5 | 3,215.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 37.88 | 27.30 | 51.55 | 60.63 | 37.14 | 42.92 |
| `delta-blue` | 94.70 | 87.47 | 130.65 | 165.51 | 94.89 | 93.59 |
| `Babylon` | 63.40 | 49.70 | 79.11 | 92.92 | 64.56 | 64.25 |
| `cdjs` | 248.08 | 233.69 | 392.28 | 490.05 | 247.95 | 246.92 |
| `FlightPlanner` | 34.38 | 22.08 | 50.90 | 61.79 | 34.25 | 35.02 |
| `pdfjs` | 154.75 | 129.69 | 236.54 | 281.55 | 159.13 | 163.32 |
| `typescript-octane` | 2084.54 | 1504.81 | 2156.43 | 2602.47 | 2099.79 | 2104.14 |
| `crypto` | 69.17 | 103.92 | 104.31 | 131.28 | 68.41 | 70.83 |
| `richards` | 121.56 | 127.14 | 162.43 | 229.96 | 120.75 | 119.19 |
| `json-parse-inspector` | 39.35 | 42.34 | 74.55 | 73.34 | 38.88 | 39.65 |
| `json-stringify-inspector` | 18.68 | 23.62 | 85.89 | 106.07 | 18.54 | 19.37 |
| `acorn-wtb` | 1608.54 | 1247.55 | 2427.10 | 2674.52 | 1620.60 | 1626.66 |
| `prettier-wtb` | 714.89 | 415.44 | 694.86 | 790.63 | 713.83 | 744.97 |
| `async-fs` | 99.25 | 73.13 | 298.51 | 221.29 | 99.29 | 99.05 |
| `lazy-collections` | 68.92 | 101.93 | 65.11 | 69.26 | 69.45 | 66.18 |
| `js-tokens` | 92.49 | 101.02 | 139.07 | 167.05 | 91.90 | 92.39 |
| `bigint-noble-ed25519` | 152.49 | 192.15 | 185.94 | 247.49 | 155.51 | 163.35 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.11) | `5b55434a402975d020e7520ca898b15eca9f55f2d28e05eed59da9118420bfba` |
| `node` | Node v24.13.0 --jitless | `53fb205ae78805130177e24bcb459a69a1518c8d98f8965f31d85aae7ea840fc` |
| `bellard` | Bellard QuickJS 2026-06-04 | `d8da5c4c68714a30ea47f7a185f23ff20e4845c6ffcf982f07eafc3ce65dacb1` |
| `ng` | QuickJS-NG 0.17.0 | `097820648e86d0ccb2c8ec28c5f69012e1db5dcbb14957c992d7ffb485a156a2` |
| `density` | QuickJS-Turbo (turbo.11 density) | `5b55434a402975d020e7520ca898b15eca9f55f2d28e05eed59da9118420bfba` |
| `previous` | QuickJS-Turbo (turbo.10) | `3130f79db57b2aa25f00f382a3a2962467c3b8498d4fc910d6bac780f05c0436` |
