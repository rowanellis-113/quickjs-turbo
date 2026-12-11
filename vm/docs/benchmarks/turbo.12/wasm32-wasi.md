# v0.17.0-turbo.12 (`fac9250c`) · WebAssembly `wasm32-wasi` (`WASM32_TURBO`)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · wasi-sdk-34 Clang 23.1.0 -O3 -DNDEBUG · Node.js v24.13.0 WASI + Wasmtime v48.0.11` · Date: `2026-12-11` · Engine commit: `fac9250c14874cd33670b9d9c681eac4f0efcf5f`

## Performance Summary (3 runs median)

| Runtime | Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ |
| --- | --- | ---: | ---: | ---: |
| Node.js v24 WASI | QuickJS-Turbo WASM32_TURBO | 1,279.0 | 8,476.0 | 162.30 |
| Node.js v24 WASI | QuickJS-Turbo PORTABLE | 1,200.0 | 8,811.3 | 171.52 |
| Node.js v24 WASI | Bellard QuickJS 2026-06-04 | 923.0 | 15,146.9 | 217.32 |
| Node.js v24 WASI | QuickJS-NG 0.17.0 | 924.0 | 11,117.6 | 232.03 |
| Wasmtime v48.0.11 | QuickJS-Turbo WASM32_TURBO | 1,042.0 | 9,272.4 | 180.87 |
| Wasmtime v48.0.11 | QuickJS-Turbo PORTABLE | 930.0 | 10,339.5 | 194.93 |
| Wasmtime v48.0.11 | Bellard QuickJS 2026-06-04 | 796.0 | 15,780.9 | 247.25 |
| Wasmtime v48.0.11 | QuickJS-NG 0.17.0 | 755.0 | 12,792.5 | 261.27 |

## Binary Size (`llvm-strip` → `wasm-opt --all-features -Oz` → `gzip -n -9`)

| Engine | Raw KiB | Stripped KiB | `gzip -9` KiB | `wasm-opt -Oz` KiB | `-Oz + gzip -9` KiB | Init Pages |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo WASM32_TURBO | 1,979.0 | 1,548.0 | 535.8 | 1,413.5 | 513.5 | 40 |
| QuickJS-Turbo PORTABLE | 1,897.2 | 1,467.2 | 519.7 | 1,338.2 | 499.4 | 36 |
| QuickJS-NG 0.17.0 | 1,572.4 | 1,151.9 | 399.7 | 1,039.8 | 381.8 | 35 |
| Bellard QuickJS 2026-06-04 | 1,336.7 | 970.8 | 329.7 | 886.1 | 316.9 | 34 |

Transfer delta (`WASM32_TURBO` vs `PORTABLE`, `-Oz + gzip -9`): **+14.1 KiB (+2.8%)**. `qjs_wasm_hot_loop` WAT audit: `20,078` lines, `$__stack_pointer` refs = `0`, direct calls = `173`, indirect calls = `1`.

## Linear Memory Peak (64 KiB Wasm pages / MiB via Node.js WASI)

| Workload | `WASM32_TURBO` | `PORTABLE` | `QuickJS-NG 0.17.0` | `Bellard 2026-06-04` | Delta vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: |
| `startup` | 42 (2.62 MiB) | 38 (2.38 MiB) | 37 (2.31 MiB) | 36 (2.25 MiB) | +4 pages (+0.25 MiB) |
| `V8-v7` | 1524 (95.25 MiB) | 1520 (95.00 MiB) | 1517 (94.81 MiB) | 2046 (127.88 MiB) | +4 pages (+0.25 MiB) |
| `Air` | 74 (4.62 MiB) | 70 (4.38 MiB) | 66 (4.12 MiB) | 91 (5.69 MiB) | +4 pages (+0.25 MiB) |
| `cdjs` | 71 (4.44 MiB) | 67 (4.19 MiB) | 64 (4.00 MiB) | 934 (58.38 MiB) | +4 pages (+0.25 MiB) |
| `pdfjs` | 212 (13.25 MiB) | 208 (13.00 MiB) | 211 (13.19 MiB) | 208 (13.00 MiB) | +4 pages (+0.25 MiB) |
| `typescript-octane` | 1192 (74.50 MiB) | 1188 (74.25 MiB) | 1050 (65.62 MiB) | 2080 (130.00 MiB) | +4 pages (+0.25 MiB) |
| `json-parse-inspector` | 1134 (70.88 MiB) | 1130 (70.62 MiB) | 1280 (80.00 MiB) | 1086 (67.88 MiB) | +4 pages (+0.25 MiB) |
| `bigint-noble-ed25519` | 120 (7.50 MiB) | 116 (7.25 MiB) | 139 (8.69 MiB) | 144 (9.00 MiB) | +4 pages (+0.25 MiB) |
