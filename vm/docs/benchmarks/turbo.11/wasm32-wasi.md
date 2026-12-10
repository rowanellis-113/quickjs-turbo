# v0.17.0-turbo.11 (`6508eeea`) · WebAssembly `wasm32-wasi` (`WASM32_TURBO`)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · wasi-sdk-34 Clang 23.1.0 -O3 -DNDEBUG · Node.js v24.13.0 WASI + Wasmtime v48.0.11` · Date: `2026-12-09` · Engine commit: `6508eeea`

## Performance Summary (3 runs median)

| Runtime | Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ |
| --- | --- | ---: | ---: | ---: |
| Node.js v24 WASI | QuickJS-Turbo WASM32_TURBO | 1,298.0 | 8,341.4 | 158.30 |
| Node.js v24 WASI | QuickJS-Turbo PORTABLE | 1,197.0 | 8,728.6 | 165.81 |
| Node.js v24 WASI | Bellard QuickJS 2026-06-04 | 940.0 | 14,513.0 | 214.03 |
| Node.js v24 WASI | QuickJS-NG 0.17.0 | 935.0 | 11,079.6 | 229.22 |
| Wasmtime v48.0.11 | QuickJS-Turbo WASM32_TURBO | 1,073.0 | 8,990.6 | 177.23 |
| Wasmtime v48.0.11 | QuickJS-Turbo PORTABLE | 951.0 | 10,184.2 | 192.37 |
| Wasmtime v48.0.11 | Bellard QuickJS 2026-06-04 | 802.0 | 15,666.1 | 244.05 |
| Wasmtime v48.0.11 | QuickJS-NG 0.17.0 | 764.0 | 12,807.9 | 259.49 |

## Binary Size (`llvm-strip` → `wasm-opt --all-features -Oz` → `gzip -n -9`)

| Engine | Raw KiB | Stripped KiB | `gzip -9` KiB | `wasm-opt -Oz` KiB | `-Oz + gzip -9` KiB | Init Pages |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo WASM32_TURBO | 1,977.2 | 1,546.3 | 535.3 | 1,411.9 | 513.0 | 40 |
| QuickJS-Turbo PORTABLE | 1,896.3 | 1,466.5 | 519.4 | 1,337.5 | 499.2 | 36 |
| QuickJS-NG 0.17.0 | 1,572.4 | 1,151.9 | 399.7 | 1,039.8 | 381.8 | 35 |
| Bellard QuickJS 2026-06-04 | 1,336.7 | 970.8 | 329.7 | 886.1 | 316.9 | 34 |

Transfer delta (`WASM32_TURBO` vs `PORTABLE`, `-Oz + gzip -9`): **+13.7 KiB (+2.8%)**. `qjs_wasm_hot_loop` WAT audit: `19,526` lines, `$__stack_pointer` refs = `0`, direct calls = `167`, indirect calls = `1`.

## Linear Memory Peak (64 KiB Wasm pages / MiB via Node.js WASI)

| Workload | `WASM32_TURBO` | `PORTABLE` | `QuickJS-NG 0.17.0` | `Bellard 2026-06-04` | Delta vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: |
| `startup` | 42 (2.62 MiB) | 38 (2.38 MiB) | 37 (2.31 MiB) | 36 (2.25 MiB) | +4 pages (+0.25 MiB) |
| `V8-v7` | 1524 (95.25 MiB) | 1520 (95.00 MiB) | 1517 (94.81 MiB) | 2045 (127.81 MiB) | +4 pages (+0.25 MiB) |
| `Air` | 74 (4.62 MiB) | 70 (4.38 MiB) | 66 (4.12 MiB) | 91 (5.69 MiB) | +4 pages (+0.25 MiB) |
| `cdjs` | 71 (4.44 MiB) | 67 (4.19 MiB) | 64 (4.00 MiB) | 934 (58.38 MiB) | +4 pages (+0.25 MiB) |
| `pdfjs` | 212 (13.25 MiB) | 208 (13.00 MiB) | 211 (13.19 MiB) | 208 (13.00 MiB) | +4 pages (+0.25 MiB) |
| `typescript-octane` | 1192 (74.50 MiB) | 1188 (74.25 MiB) | 1050 (65.62 MiB) | 2080 (130.00 MiB) | +4 pages (+0.25 MiB) |
| `json-parse-inspector` | 1134 (70.88 MiB) | 1130 (70.62 MiB) | 1280 (80.00 MiB) | 1086 (67.88 MiB) | +4 pages (+0.25 MiB) |
| `bigint-noble-ed25519` | 120 (7.50 MiB) | 116 (7.25 MiB) | 139 (8.69 MiB) | 144 (9.00 MiB) | +4 pages (+0.25 MiB) |
