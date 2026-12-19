# WASI benchmarks for `faa017e4`

December 19, 2026 · Ryzen 3 3300X · WSL2 · CPU 2 · wasi-sdk 34 · Clang 23.1.0 · Node.js 24.13.0 · Wasmtime 48.0.11

## Timings

| Runtime | Engine | V8-v7 score ↑ | Micro 56 ns/op ↓ | All 57 ns/op ↓ | JetStream 11 ms ↓ |
| --- | --- | ---: | ---: | ---: | ---: |
| WASI · Wasmtime | Turbo.4 | 1021.00 | 72.07 | 68.20 | 181.05 |
| WASI · Wasmtime | Turbo.3 | 1056.00 | 72.41 | 68.73 | 184.25 |
| WASI · Wasmtime | Portable | 923.00 | 89.01 | 83.57 | 196.47 |
| WASI · Wasmtime | QuickJS-NG 0.18.0 | 743.00 | 104.81 | 98.32 | 260.36 |
| WASI · Wasmtime | Bellard 2026-06-04 | 795.00 | 109.28 | 102.24 | 245.74 |
| WASI · Node.js | Turbo.4 | 1292.00 | 63.00 | 59.54 | 161.57 |
| WASI · Node.js | Turbo.3 | 1280.00 | 62.87 | 59.79 | 166.09 |
| WASI · Node.js | Portable | 1188.00 | 73.50 | 69.69 | 170.33 |
| WASI · Node.js | QuickJS-NG 0.18.0 | 924.00 | 84.44 | 79.36 | 232.22 |
| WASI · Node.js | Bellard 2026-06-04 | 923.00 | 91.40 | 85.43 | 215.22 |

The runner takes three samples per suite or JetStream case. Its `micro56` field includes `sort_bench`. The “All 57” column preserves that median of run-level geometric means. Micro 56 uses the geometric mean of 56 case medians after excluding `sort_bench`. The Turbo.3 measurements ran separately on the same CPU.

## Module size in bytes

| Engine | Raw | Stripped | Stripped + gzip | Optimized | Optimized + gzip |
| --- | ---: | ---: | ---: | ---: | ---: |
| Turbo.4 | 2,095,234 | 1,652,708 | 570,721 | 1,509,835 | 546,703 |
| Turbo.3 | 2,104,463 | 1,662,090 | 573,719 | 1,518,754 | 548,496 |
| Portable | 2,008,324 | 1,566,971 | 552,902 | 1,429,569 | 531,157 |
| QuickJS-NG 0.18.0 | 1,610,107 | 1,179,501 | 409,267 | 1,064,743 | 390,993 |
| Bellard 2026-06-04 | 1,368,814 | 994,132 | 337,588 | 907,407 | 324,543 |

Clang used `-O3 -DNDEBUG` and a 2 MiB stack. The size pipeline used `llvm-strip`, Binaryen 134 `wasm-opt --all-features -Oz` and `gzip -n -9`. Timings use the raw modules.

## Peak memory in MiB

| Workload | Turbo.4 linear | Turbo.3 linear | Turbo.4 RSS | Turbo.3 RSS |
| --- | ---: | ---: | ---: | ---: |
| startup | 2.62 | 2.62 | 23.86 | 23.75 |
| V8-v7 | 95.25 | 95.25 | 113.55 | 113.16 |
| Air | 5.00 | 5.00 | 22.75 | 23.50 |
| cdjs | 4.56 | 4.56 | 22.66 | 23.88 |
| pdfjs | 13.06 | 13.06 | 30.90 | 31.13 |
| typescript-octane | 72.69 | 72.69 | 90.80 | 90.97 |
| json-parse-inspector | 70.88 | 70.88 | 88.39 | 88.55 |
| bigint-noble-ed25519 | 6.88 | 6.88 | 25.12 | 24.96 |

Node.js reports the size of linear memory. Wasmtime RSS includes the host runtime.

[Platform data](wasm32-wasi.json) · [Samples](raw/wasm32-wasi-samples.json) · [Candidate and peers](raw/wasm32-wasi-raw.json) · [Baseline](raw/wasm32-wasi-turbo3-raw.json) · [C→JS](nsh-jscall-wasm32-wasi.md)
