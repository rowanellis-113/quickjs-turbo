# v0.18.0-turbo.3 (`60cf9195`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · Date: `2026-12-16` · Primary cohort commit: `60cf9195` · Cohort excludes `Node --jitless`.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1,317.5 | 51.27 | 219.82 | 173.2 | 38.00 | 149.88 |
| Android arm64-v8a (PORTABLE) | 1,039.1 | 70.95 | 252.65 | 155.9 | 38.00 | 133.84 |
| Linux ARM64 (LINUX_AARCH64) | 1,365.8 | 55.95 | 202.93 | 171.9 | 38.00 | 154.08 |
| QuickJS-NG 0.18.0 | 708.6 | 102.22 | 343.58 | 154.4 | 38.00 | 127.23 |

## JetStream-17 body ms ↓

| Benchmark | Android `ANDROID_ARM64` | Android `PORTABLE` | Linux `LINUX_AARCH64` | Stock NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `Air` | 65.02 | 70.09 | 61.04 | 97.55 |
| `delta-blue` | 168.88 | 223.75 | 162.58 | 276.96 |
| `Babylon` | 96.71 | 109.61 | 85.11 | 121.63 |
| `cdjs` | 516.78 | 706.98 | 482.51 | 806.15 |
| `FlightPlanner` | 53.23 | 57.21 | 48.95 | 84.78 |
| `pdfjs` | 296.59 | 442.44 | 285.47 | 484.93 |
| `typescript-octane` | 3633.19 | 3729.15 | 3259.66 | 3636.10 |
| `crypto` | 139.44 | 223.00 | 140.37 | 241.30 |
| `richards` | 227.60 | 302.07 | 228.38 | 381.11 |
| `json-parse-inspector` | 80.06 | 133.06 | 64.70 | 117.31 |
| `json-stringify-inspector` | 43.08 | 43.29 | 26.29 | 185.99 |
| `acorn-wtb` | 2436.84 | 2568.60 | 2262.15 | 3894.92 |
| `prettier-wtb` | 1081.60 | 1001.92 | 1004.90 | 1104.56 |
| `async-fs` | 180.19 | 191.53 | 184.45 | 356.08 |
| `lazy-collections` | 114.47 | 98.63 | 112.61 | 119.43 |
| `js-tokens` | 136.17 | 138.66 | 142.26 | 245.10 |
| `bigint-noble-ed25519` | 256.13 | 232.07 | 246.76 | 363.60 |
