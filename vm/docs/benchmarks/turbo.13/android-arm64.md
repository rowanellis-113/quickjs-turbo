# v0.17.0-turbo.13 (`4f390cbd`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · Date: `2026-12-12` · Primary cohort commit: `4f390cbd` · Cohort excludes `Node --jitless`.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1,332.5 | 50.40 | 223.77 | 173.1 | 38.25 | 136.62 |
| Android arm64-v8a (PORTABLE) | 1,038.8 | 70.18 | 253.60 | 155.8 | 38.25 | 143.37 |
| Linux ARM64 (LINUX_AARCH64) | 1,372.7 | 56.45 | 203.77 | 171.7 | 38.25 | 133.22 |
| QuickJS-NG 0.17.0 | 707.3 | 102.19 | 344.99 | 154.3 | 38.25 | 127.07 |

## JetStream-17 body ms ↓

| Benchmark | Android `ANDROID_ARM64` | Android `PORTABLE` | Linux `LINUX_AARCH64` | Stock NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: |
| `Air` | 70.42 | 69.72 | 73.47 | 95.76 |
| `delta-blue` | 169.21 | 223.62 | 166.04 | 277.39 |
| `Babylon` | 96.77 | 111.32 | 85.07 | 125.17 |
| `cdjs` | 512.57 | 704.08 | 476.54 | 804.46 |
| `FlightPlanner` | 64.43 | 67.82 | 47.96 | 84.83 |
| `pdfjs` | 299.39 | 443.44 | 291.32 | 485.92 |
| `typescript-octane` | 3607.57 | 3749.04 | 3315.79 | 3661.84 |
| `crypto` | 141.52 | 220.67 | 142.41 | 241.62 |
| `richards` | 226.42 | 300.24 | 225.38 | 381.21 |
| `json-parse-inspector` | 80.11 | 131.34 | 62.44 | 123.73 |
| `json-stringify-inspector` | 47.77 | 43.03 | 26.57 | 186.74 |
| `acorn-wtb` | 2447.81 | 2556.72 | 2274.04 | 3865.74 |
| `prettier-wtb` | 1100.82 | 1007.97 | 1068.35 | 1109.99 |
| `async-fs` | 163.02 | 170.96 | 164.57 | 354.52 |
| `lazy-collections` | 116.55 | 101.68 | 111.98 | 121.52 |
| `js-tokens` | 133.57 | 137.51 | 134.57 | 240.55 |
| `bigint-noble-ed25519` | 256.36 | 233.61 | 244.86 | 363.47 |
