# v0.17.0-turbo.12 · Linux x86-64 (`LINUX_X86_64`)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-11` · Engine commit: `fac9250c`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 2,388.2 | 35.35 | 126.41 | 172.1 |
| Node v24.13.0 --jitless | 2,362.9 | 36.58 | 115.46 | 462.8 |
| Bellard QuickJS 2026-06-04 | 1,444.0 | 55.86 | 190.70 | 146.1 |
| QuickJS-NG 0.17.0 | 1,163.0 | 61.68 | 221.88 | 154.6 |
| QuickJS-Turbo (turbo.12 density) | 2,379.6 | 35.46 | 126.48 | 172.0 |
| QuickJS-Turbo (turbo.11) | 2,379.2 | 36.06 | 127.09 | 172.1 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.12) | 2,401.2, 2,397.2, 2,379.2, 2,373.1 | 33.89–35.49 |
| Node v24.13.0 --jitless | 2,389.6, 2,349.8, 2,225.4, 2,376.0 | 36.50–36.63 |
| Bellard QuickJS 2026-06-04 | 1,443.9, 1,435.7, 1,444.0, 1,459.6 | 55.72–55.94 |
| QuickJS-NG 0.17.0 | 1,160.9, 1,164.9, 1,179.4, 1,161.2 | 59.21–60.35 |
| QuickJS-Turbo (turbo.12 density) | 2,367.7, 2,393.1, 2,389.5, 2,369.7 | 34.41–35.55 |
| QuickJS-Turbo (turbo.11) | 2,368.3, 2,384.5, 2,373.8, 2,408.9 | 34.90–36.37 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,439.0 | 1,350.0 | 1,045.0 | 739.0 | 1,420.0 | 1,430.5 |
| DeltaBlue | 1,384.5 | 1,550.0 | 985.0 | 795.0 | 1,380.0 | 1,366.0 |
| Crypto | 1,667.0 | 1,219.5 | 1,155.0 | 902.5 | 1,670.5 | 1,722.0 |
| RayTrace | 3,127.0 | 3,379.5 | 1,713.5 | 1,401.0 | 3,113.0 | 3,140.0 |
| EarleyBoyer | 3,113.5 | 5,643.0 | 2,364.5 | 1,947.5 | 3,094.5 | 3,089.0 |
| RegExp | 2,269.0 | 3,356.0 | 440.0 | 378.0 | 2,245.0 | 2,264.0 |
| Splay | 4,176.5 | 3,295.5 | 3,477.5 | 3,007.5 | 4,198.0 | 4,091.0 |
| NavierStokes | 3,446.0 | 1,781.5 | 2,580.5 | 2,050.5 | 3,452.0 | 3,453.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 38.65 | 27.89 | 50.72 | 60.60 | 37.34 | 38.36 |
| `delta-blue` | 94.10 | 84.54 | 130.85 | 164.83 | 94.23 | 94.49 |
| `Babylon` | 64.39 | 49.34 | 79.57 | 94.31 | 64.48 | 64.71 |
| `cdjs` | 244.56 | 231.85 | 393.56 | 490.24 | 245.93 | 247.62 |
| `FlightPlanner` | 36.98 | 22.61 | 52.40 | 63.67 | 36.02 | 36.41 |
| `pdfjs` | 151.27 | 125.07 | 239.81 | 285.70 | 158.17 | 161.13 |
| `typescript-octane` | 2169.38 | 1523.41 | 2219.15 | 2658.27 | 2170.85 | 2220.94 |
| `crypto` | 71.86 | 99.53 | 105.82 | 132.34 | 71.93 | 69.14 |
| `richards` | 124.47 | 125.52 | 168.04 | 230.72 | 123.18 | 123.41 |
| `json-parse-inspector` | 39.44 | 43.91 | 75.68 | 75.54 | 39.05 | 40.60 |
| `json-stringify-inspector` | 19.45 | 24.45 | 87.35 | 107.09 | 19.62 | 19.02 |
| `acorn-wtb` | 1621.39 | 1238.85 | 2448.00 | 2686.40 | 1627.65 | 1634.69 |
| `prettier-wtb` | 725.48 | 421.07 | 719.88 | 804.22 | 729.09 | 728.55 |
| `async-fs` | 99.82 | 73.95 | 302.35 | 226.49 | 100.09 | 101.17 |
| `lazy-collections` | 67.42 | 97.71 | 64.51 | 68.34 | 68.29 | 69.07 |
| `js-tokens` | 92.55 | 103.10 | 139.49 | 166.07 | 92.29 | 92.18 |
| `bigint-noble-ed25519` | 153.69 | 190.19 | 178.55 | 249.91 | 154.83 | 153.95 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.12) | `0671dd33cb15f6db84fef7d7e175c3146abc15b2e24f6c2e824dd743d3bf93ce` |
| `node` | Node v24.13.0 --jitless | `53fb205ae78805130177e24bcb459a69a1518c8d98f8965f31d85aae7ea840fc` |
| `bellard` | Bellard QuickJS 2026-06-04 | `320f09b5f702dd87baaba1e88c42f7bf197baebb845115a983b839e138dd1df6` |
| `ng` | QuickJS-NG 0.17.0 | `097820648e86d0ccb2c8ec28c5f69012e1db5dcbb14957c992d7ffb485a156a2` |
| `density` | QuickJS-Turbo (turbo.12 density) | `0671dd33cb15f6db84fef7d7e175c3146abc15b2e24f6c2e824dd743d3bf93ce` |
| `previous` | QuickJS-Turbo (turbo.11) | `c428a8a7acdf775fb2c717c51afc554a53dded5d812c343a2c6b1c5cfde498fc` |
