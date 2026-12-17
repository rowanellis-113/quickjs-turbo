# v0.18.0-turbo.3 (`60cf9195`) · WebAssembly `wasm32-wasi` (`WASM32_TURBO`)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · wasi-sdk-34 Clang 23.1.0 -O3 -DNDEBUG · Node.js v24.13.0 WASI + Wasmtime v48.0.11` · Date: `2026-12-16` · Engine commit: `60cf91959cb039fc7de5928ee9170b0c3616a7cc`

## Performance Summary (3 runs median)

| Runtime | Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ |
| --- | --- | ---: | ---: | ---: |
| Node.js v24 WASI | QuickJS-Turbo WASM32_TURBO | 1,295.0 | 8,461.4 | 163.85 |
| Node.js v24 WASI | QuickJS-Turbo PORTABLE | 1,187.0 | 8,821.0 | 169.10 |
| Node.js v24 WASI | Bellard QuickJS 2026-06-04 | 922.0 | 14,713.4 | 215.76 |
| Node.js v24 WASI | QuickJS-NG 0.18.0 | 920.0 | 11,127.5 | 230.69 |
| Wasmtime v48.0.11 | QuickJS-Turbo WASM32_TURBO | 1,059.0 | 9,534.9 | 181.97 |
| Wasmtime v48.0.11 | QuickJS-Turbo PORTABLE | 929.0 | 10,180.4 | 194.31 |
| Wasmtime v48.0.11 | Bellard QuickJS 2026-06-04 | 804.0 | 15,594.7 | 244.59 |
| Wasmtime v48.0.11 | QuickJS-NG 0.18.0 | 756.0 | 12,830.6 | 260.14 |

## Binary Size (`llvm-strip` → `wasm-opt --all-features -Oz` → `gzip -n -9`)

| Engine | Raw KiB | Stripped KiB | `gzip -9` KiB | `wasm-opt -Oz` KiB | `-Oz + gzip -9` KiB | Init Pages |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo WASM32_TURBO | 2,055.1 | 1,623.1 | 560.3 | 1,483.2 | 535.6 | 40 |
| QuickJS-Turbo PORTABLE | 1,970.5 | 1,539.6 | 543.0 | 1,405.0 | 520.1 | 36 |
| QuickJS-NG 0.18.0 | 1,572.4 | 1,151.9 | 399.7 | 1,039.8 | 381.8 | 35 |
| Bellard QuickJS 2026-06-04 | 1,336.7 | 970.8 | 329.7 | 886.1 | 316.9 | 34 |

Transfer delta (`WASM32_TURBO` vs `PORTABLE`, `-Oz + gzip -9`): **+15.6 KiB (+3.0%)**. `qjs_wasm_hot_loop` WAT audit: `21,604` lines, `$__stack_pointer` refs = `0`, direct calls = `193`, indirect calls = `1`.

## Linear Memory Peak (64 KiB Wasm pages / MiB via Node.js WASI)

| Workload | `WASM32_TURBO` | `PORTABLE` | `QuickJS-NG 0.18.0` | `Bellard 2026-06-04` | Delta vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: |
| `startup` | 42 (2.62 MiB) | 38 (2.38 MiB) | 37 (2.31 MiB) | 36 (2.25 MiB) | +4 pages (+0.25 MiB) |
| `V8-v7` | 1524 (95.25 MiB) | 1520 (95.00 MiB) | 1517 (94.81 MiB) | 2045 (127.81 MiB) | +4 pages (+0.25 MiB) |
| `Air` | 80 (5.00 MiB) | 76 (4.75 MiB) | 66 (4.12 MiB) | 91 (5.69 MiB) | +4 pages (+0.25 MiB) |
| `cdjs` | 73 (4.56 MiB) | 69 (4.31 MiB) | 64 (4.00 MiB) | 934 (58.38 MiB) | +4 pages (+0.25 MiB) |
| `pdfjs` | 209 (13.06 MiB) | 205 (12.81 MiB) | 211 (13.19 MiB) | 208 (13.00 MiB) | +4 pages (+0.25 MiB) |
| `typescript-octane` | 1163 (72.69 MiB) | 1160 (72.50 MiB) | 1050 (65.62 MiB) | 2080 (130.00 MiB) | +3 pages (+0.19 MiB) |
| `json-parse-inspector` | 1134 (70.88 MiB) | 1130 (70.62 MiB) | 1280 (80.00 MiB) | 1086 (67.88 MiB) | +4 pages (+0.25 MiB) |
| `bigint-noble-ed25519` | 110 (6.88 MiB) | 106 (6.62 MiB) | 139 (8.69 MiB) | 144 (9.00 MiB) | +4 pages (+0.25 MiB) |
