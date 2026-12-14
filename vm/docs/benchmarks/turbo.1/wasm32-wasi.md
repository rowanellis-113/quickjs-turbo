# v0.18.0-turbo.1 (`fedd99a0`) · WebAssembly `wasm32-wasi` (`WASM32_TURBO`)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · wasi-sdk-34 Clang 23.1.0 -O3 -DNDEBUG · Node.js v24.13.0 WASI + Wasmtime v48.0.11` · Date: `2026-12-14` · Engine commit: `fedd99a059e5955135ef206c7d65967ff67bc8d5`

## Performance Summary (3 runs median)

| Runtime | Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ |
| --- | --- | ---: | ---: | ---: |
| Node.js v24 WASI | QuickJS-Turbo WASM32_TURBO | 1,270.0 | 8,440.9 | 162.19 |
| Node.js v24 WASI | QuickJS-Turbo PORTABLE | 1,180.0 | 8,841.1 | 169.91 |
| Node.js v24 WASI | Bellard QuickJS 2026-06-04 | 922.0 | 14,463.2 | 218.09 |
| Node.js v24 WASI | QuickJS-NG 0.18.0 | 927.0 | 11,104.7 | 231.06 |
| Wasmtime v48.0.11 | QuickJS-Turbo WASM32_TURBO | 1,038.0 | 9,166.9 | 182.20 |
| Wasmtime v48.0.11 | QuickJS-Turbo PORTABLE | 924.0 | 10,411.2 | 194.78 |
| Wasmtime v48.0.11 | Bellard QuickJS 2026-06-04 | 795.0 | 15,779.3 | 245.17 |
| Wasmtime v48.0.11 | QuickJS-NG 0.18.0 | 758.0 | 12,678.5 | 259.57 |

## Binary Size (`llvm-strip` → `wasm-opt --all-features -Oz` → `gzip -n -9`)

| Engine | Raw KiB | Stripped KiB | `gzip -9` KiB | `wasm-opt -Oz` KiB | `-Oz + gzip -9` KiB | Init Pages |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo WASM32_TURBO | 1,982.7 | 1,551.7 | 537.0 | 1,417.1 | 515.1 | 40 |
| QuickJS-Turbo PORTABLE | 1,900.5 | 1,470.5 | 520.2 | 1,341.3 | 500.3 | 36 |
| QuickJS-NG 0.18.0 | 1,572.4 | 1,151.9 | 399.7 | 1,039.8 | 381.8 | 35 |
| Bellard QuickJS 2026-06-04 | 1,336.7 | 970.8 | 329.7 | 886.1 | 316.9 | 34 |

Transfer delta (`WASM32_TURBO` vs `PORTABLE`, `-Oz + gzip -9`): **+14.8 KiB (+3.0%)**. `qjs_wasm_hot_loop` WAT audit: `20,455` lines, `$__stack_pointer` refs = `0`, direct calls = `175`, indirect calls = `1`.

## Linear Memory Peak (64 KiB Wasm pages / MiB via Node.js WASI)

| Workload | `WASM32_TURBO` | `PORTABLE` | `QuickJS-NG 0.18.0` | `Bellard 2026-06-04` | Delta vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: |
| `startup` | 42 (2.62 MiB) | 38 (2.38 MiB) | 37 (2.31 MiB) | 36 (2.25 MiB) | +4 pages (+0.25 MiB) |
| `V8-v7` | 1524 (95.25 MiB) | 1520 (95.00 MiB) | 1517 (94.81 MiB) | 2046 (127.88 MiB) | +4 pages (+0.25 MiB) |
| `Air` | 74 (4.62 MiB) | 70 (4.38 MiB) | 66 (4.12 MiB) | 91 (5.69 MiB) | +4 pages (+0.25 MiB) |
| `cdjs` | 73 (4.56 MiB) | 69 (4.31 MiB) | 64 (4.00 MiB) | 934 (58.38 MiB) | +4 pages (+0.25 MiB) |
| `pdfjs` | 208 (13.00 MiB) | 204 (12.75 MiB) | 211 (13.19 MiB) | 208 (13.00 MiB) | +4 pages (+0.25 MiB) |
| `typescript-octane` | 1192 (74.50 MiB) | 1188 (74.25 MiB) | 1050 (65.62 MiB) | 2080 (130.00 MiB) | +4 pages (+0.25 MiB) |
| `json-parse-inspector` | 1134 (70.88 MiB) | 1130 (70.62 MiB) | 1280 (80.00 MiB) | 1086 (67.88 MiB) | +4 pages (+0.25 MiB) |
| `bigint-noble-ed25519` | 107 (6.69 MiB) | 103 (6.44 MiB) | 139 (8.69 MiB) | 144 (9.00 MiB) | +4 pages (+0.25 MiB) |
