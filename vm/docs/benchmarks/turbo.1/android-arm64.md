# v0.18.0-turbo.1 (`fedd99a0`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · Date: `2026-12-14` · Primary cohort commit: `fedd99a0` · Cohort excludes `Node --jitless`.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1,335.3 | 51.47 | 224.40 | 173.2 | 36.34 | 136.65 |
| Android arm64-v8a (PORTABLE) | 1,035.8 | 69.59 | 254.85 | 155.9 | 36.34 | 143.48 |
| Linux ARM64 (LINUX_AARCH64) | 1,388.4 | 55.71 | 206.65 | 171.7 | 36.34 | 133.18 |
| QuickJS-NG 0.18.0 | 706.4 | 102.25 | 349.55 | 154.4 | 36.34 | 127.09 |

## JetStream-17 body ms ↓

| Benchmark | Android `ANDROID_ARM64` | Android `PORTABLE` | Linux `LINUX_AARCH64` | Stock NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `Air` | 72.92 | 70.22 | 67.37 | 96.47 |
| `delta-blue` | 173.72 | 226.57 | 171.89 | 286.04 |
| `Babylon` | 97.85 | 110.32 | 85.91 | 123.17 |
| `cdjs` | 505.72 | 696.70 | 471.21 | 809.17 |
| `FlightPlanner` | 54.30 | 62.95 | 52.68 | 84.00 |
| `pdfjs` | 298.70 | 440.32 | 287.26 | 485.70 |
| `typescript-octane` | 3583.82 | 3743.92 | 3269.69 | 3681.61 |
| `crypto` | 139.69 | 220.32 | 140.43 | 241.83 |
| `richards` | 227.76 | 299.28 | 225.22 | 382.79 |
| `json-parse-inspector` | 80.59 | 133.86 | 63.53 | 118.01 |
| `json-stringify-inspector` | 44.15 | 43.39 | 27.04 | 188.55 |
| `acorn-wtb` | 2460.35 | 2606.57 | 2238.13 | 3865.74 |
| `prettier-wtb` | 1210.76 | 995.08 | 1046.38 | 1105.99 |
| `async-fs` | 164.39 | 175.81 | 170.78 | 383.46 |
| `lazy-collections` | 127.94 | 109.68 | 119.56 | 130.07 |
| `js-tokens` | 135.16 | 138.97 | 152.20 | 259.68 |
| `bigint-noble-ed25519` | 265.60 | 238.84 | 249.10 | 368.45 |
