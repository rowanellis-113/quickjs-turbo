# v0.18.0-turbo.1 · Linux ARM64 (`LINUX_AARCH64`)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-14` · Engine commit: `fedd99a0`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 1,384.0 | 55.99 | 204.76 | 171.7 |
| Node v24.13.0 --jitless | 1,376.2 | 63.84 | 184.40 | 269.3 |
| Bellard QuickJS 2026-06-04 | 832.7 | 96.68 | 299.92 | 145.9 |
| QuickJS-NG 0.18.0 | 711.0 | 103.06 | 347.38 | 154.3 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 1,389.2 | 55.83 | 205.05 | 171.7 |
| QuickJS-Turbo (0.17.0-turbo.13) | 1,395.2 | 56.00 | 203.57 | 171.6 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 1,385.4, 1,381.5, 1,382.6, 1,389.9 | 50.84–54.97 |
| Node v24.13.0 --jitless | 1,378.8, 1,376.1, 1,376.3, 1,375.8 | 63.70–63.98 |
| Bellard QuickJS 2026-06-04 | 834.5, 830.8, 835.0, 826.1 | 95.96–97.12 |
| QuickJS-NG 0.18.0 | 711.2, 710.8, 714.5, 710.3 | 90.37–99.39 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 1,370.0, 1,391.3, 1,387.2, 1,391.6 | 47.75–54.09 |
| QuickJS-Turbo (0.17.0-turbo.13) | 1,391.0, 1,395.3, 1,395.0, 1,399.3 | 50.80–53.83 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 784.5 | 821.0 | 592.0 | 461.5 | 783.5 | 786.0 |
| DeltaBlue | 812.0 | 884.5 | 575.5 | 480.0 | 812.5 | 821.0 |
| Crypto | 865.5 | 628.0 | 595.5 | 501.0 | 863.5 | 864.0 |
| RayTrace | 2,486.5 | 2,204.0 | 1,172.5 | 1,016.5 | 2,487.0 | 2,534.0 |
| EarleyBoyer | 1,825.5 | 3,308.5 | 1,381.5 | 1,197.0 | 1,855.5 | 1,846.5 |
| RegExp | 1,385.5 | 1,848.5 | 258.0 | 220.0 | 1,386.5 | 1,387.5 |
| Splay | 2,688.0 | 2,248.0 | 2,324.5 | 2,101.5 | 2,685.5 | 2,708.5 |
| NavierStokes | 1,466.0 | 937.0 | 1,169.0 | 1,066.0 | 1,462.5 | 1,464.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 66.58 | 49.40 | 86.12 | 97.41 | 66.79 | 65.87 |
| `delta-blue` | 164.02 | 149.82 | 224.12 | 277.28 | 161.41 | 165.84 |
| `Babylon` | 85.19 | 64.92 | 103.28 | 120.99 | 84.95 | 84.97 |
| `cdjs` | 481.99 | 391.66 | 678.42 | 810.17 | 481.39 | 480.94 |
| `FlightPlanner` | 48.05 | 36.05 | 69.40 | 84.45 | 47.45 | 48.06 |
| `pdfjs` | 288.16 | 214.03 | 429.52 | 484.68 | 289.37 | 288.92 |
| `typescript-octane` | 3265.22 | 2174.49 | 3171.13 | 3689.05 | 3250.37 | 3281.69 |
| `crypto` | 139.20 | 193.21 | 203.07 | 241.66 | 142.17 | 139.36 |
| `richards` | 224.66 | 215.37 | 299.43 | 382.88 | 224.44 | 225.11 |
| `json-parse-inspector` | 63.44 | 60.84 | 116.16 | 137.12 | 63.70 | 63.41 |
| `json-stringify-inspector` | 26.62 | 32.37 | 143.50 | 182.45 | 26.63 | 26.78 |
| `acorn-wtb` | 2327.84 | 1728.55 | 3484.63 | 3854.92 | 2241.41 | 2230.89 |
| `prettier-wtb` | 1029.78 | 595.07 | 973.97 | 1106.61 | 1074.84 | 1030.71 |
| `async-fs` | 168.32 | 130.58 | 472.88 | 350.51 | 166.08 | 165.19 |
| `lazy-collections` | 129.42 | 175.82 | 105.63 | 120.42 | 130.88 | 111.64 |
| `js-tokens` | 140.07 | 188.88 | 205.17 | 253.61 | 139.74 | 146.28 |
| `bigint-noble-ed25519` | 249.67 | 285.55 | 285.33 | 369.55 | 257.13 | 263.39 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.1) | `395c6cc507cc0d71f61bf19317814af2e27516498b8b7bce68730eb550a82b49` |
| `node` | Node v24.13.0 --jitless | `a2085465bf4a45b1599902cafe2db010a47cd3f17e6335c04d8dede3ceae3806` |
| `bellard` | Bellard QuickJS 2026-06-04 | `6028bc87ced18a5b3dfbed66ef66d6c96e0d84eb54a8c7fabbc3c154bcbe4f94` |
| `ng` | QuickJS-NG 0.18.0 | `5b6b9e681a5178682d497c90231e272a289c16ebbaf0441793c8854c2285f55a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.1 density) | `395c6cc507cc0d71f61bf19317814af2e27516498b8b7bce68730eb550a82b49` |
| `previous` | QuickJS-Turbo (0.17.0-turbo.13) | `04089dd0599e04d620bfff2c598266da400fee79b641d23b22d17d6e0e353032` |
