# v0.18.0-turbo.4 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (wasm32-wasi)

`Ryzen 3 3300X · WSL2 · CPU 2 · Wasmtime v48.0.11` · `2026-12-19` · Build `faa017e4` · 5 alternating blocks

| Case (ns ↓) | WASM32_TURBO (0.18.0-turbo.4) | WASM32_TURBO (0.18.0-turbo.3) | WASI PORTABLE (0.18.0-turbo.4) | QuickJS-NG 0.18.0 (WASI) | Turbo vs QuickJS-NG 0.18.0 (WASI) |
| --- | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 40.20 | 40.40 | 29.30 | 28.00 | **0.70×** |
| `closure_leaf` | 42.10 | 41.50 | 30.20 | 29.00 | **0.69×** |
| `js_loop_closure_leaf` | 54.30 | 57.50 | 58.00 | 70.70 | **1.30×** |
| `reactive_thunk` | 348.70 | 344.70 | 305.60 | 434.50 | **1.25×** |
| `prop_getter_thunk` | 461.20 | 462.20 | 478.50 | 527.30 | **1.14×** |
| `mount_component` | 858.40 | 919.10 | 959.00 | 1481.40 | **1.73×** |
| **All six** | **152.70** | **155.78** | **140.20** | **164.66** | **1.08×** |

`js_loop_closure_leaf` measures one iteration inside JavaScript. The other five cases measure a call from C. The six-case row is the median of the per-block geometric means.
