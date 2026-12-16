# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (wasm32-wasi)

Host: `Ryzen 3 3300X · WSL2 · CPU 2 · Wasmtime v48.0.11` · Date: `2026-12-16` · Commit: `60cf9195` · 5 alternating blocks

| Case (ns/call ↓) | WASM32_TURBO (0.18.0-turbo.3) | WASI PORTABLE (0.18.0-turbo.3) | QuickJS-NG 0.18.0 (WASI) | Turbo vs QuickJS-NG 0.18.0 (WASI) |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 40.50 | 29.10 | 27.30 | **0.67×** |
| `closure_leaf` | 41.40 | 31.90 | 29.20 | **0.71×** |
| `js_loop_closure_leaf` | 58.20 | 58.50 | 69.70 | **1.20×** |
| `reactive_thunk` | 342.40 | 315.30 | 426.50 | **1.25×** |
| `prop_getter_thunk` | 457.60 | 475.80 | 520.10 | **1.14×** |
| `mount_component` | 901.90 | 949.60 | 1471.70 | **1.63×** |
| **Geomean** | **155.16** | **140.60** | **162.39** | **1.05×** |
