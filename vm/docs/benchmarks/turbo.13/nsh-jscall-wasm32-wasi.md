# v0.17.0-turbo.13 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (wasm32-wasi)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · Wasmtime v48.0.11` · Date: `2026-12-12` · Commit: `4f390cbd` · 5 alternating blocks

| Case (ns/call ↓) | WASM32_TURBO (turbo.13) | WASI PORTABLE (turbo.13) | QuickJS-NG 0.17.0 (WASI) | Turbo vs QuickJS-NG 0.17.0 (WASI) |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 40.00 | 26.30 | 27.10 | **0.68×** |
| `closure_leaf` | 41.20 | 29.20 | 29.90 | **0.73×** |
| `js_loop_closure_leaf` | 53.10 | 54.40 | 70.20 | **1.32×** |
| `reactive_thunk` | 334.40 | 311.60 | 431.60 | **1.29×** |
| `prop_getter_thunk` | 453.20 | 474.90 | 521.10 | **1.15×** |
| `mount_component` | 879.40 | 946.10 | 1476.70 | **1.68×** |
| **Geomean** | **150.74** | **134.27** | **168.07** | **1.11×** |
