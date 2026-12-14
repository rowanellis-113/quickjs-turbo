# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (wasm32-wasi)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · Wasmtime v48.0.11` · Date: `2026-12-14` · Commit: `fedd99a0` · 5 alternating blocks

| Case (ns/call ↓) | WASM32_TURBO (0.18.0-turbo.1) | WASI PORTABLE (0.18.0-turbo.1) | QuickJS-NG 0.18.0 (WASI) | Turbo vs QuickJS-NG 0.18.0 (WASI) |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 39.70 | 26.80 | 27.40 | **0.69×** |
| `closure_leaf` | 40.50 | 28.80 | 28.90 | **0.71×** |
| `js_loop_closure_leaf` | 53.50 | 54.00 | 69.00 | **1.29×** |
| `reactive_thunk` | 332.30 | 313.10 | 427.20 | **1.29×** |
| `prop_getter_thunk` | 449.60 | 485.60 | 521.80 | **1.16×** |
| `mount_component` | 881.80 | 953.70 | 1464.40 | **1.66×** |
| **Geomean** | **150.09** | **135.24** | **162.41** | **1.08×** |
