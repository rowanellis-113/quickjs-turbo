# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (wasm32-wasi)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · Wasmtime v48.0.11` · Date: `2026-12-15` · Commit: `4581f664` · 5 alternating blocks

| Case (ns/call ↓) | WASM32_TURBO (0.18.0-turbo.2) | WASI PORTABLE (0.18.0-turbo.2) | QuickJS-NG 0.18.0 (WASI) | Turbo vs QuickJS-NG 0.18.0 (WASI) |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 39.80 | 27.20 | 27.50 | **0.69×** |
| `closure_leaf` | 41.20 | 29.60 | 29.30 | **0.71×** |
| `js_loop_closure_leaf` | 55.00 | 52.60 | 70.00 | **1.27×** |
| `reactive_thunk` | 339.40 | 321.10 | 427.10 | **1.26×** |
| `prop_getter_thunk` | 449.90 | 479.50 | 528.50 | **1.17×** |
| `mount_component` | 877.60 | 965.90 | 1469.30 | **1.67×** |
| **Geomean** | **151.76** | **136.01** | **163.30** | **1.08×** |
