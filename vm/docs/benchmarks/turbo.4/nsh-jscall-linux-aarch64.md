# v0.18.0-turbo.4 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-aarch64)

`AWS Graviton2 · GCC 13 · CPU 1` · `2026-12-19` · Build `faa017e4` · 5 alternating blocks

| Case (ns ↓) | QuickJS-Turbo (0.18.0-turbo.4) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 31.70 | 31.70 | 34.00 | **1.07×** |
| `closure_leaf` | 50.80 | 50.80 | 37.90 | **0.75×** |
| `js_loop_closure_leaf` | 44.20 | 43.60 | 73.50 | **1.66×** |
| `reactive_thunk` | 270.30 | 267.70 | 383.30 | **1.42×** |
| `prop_getter_thunk` | 403.80 | 401.60 | 497.70 | **1.23×** |
| `mount_component` | 754.50 | 782.20 | 1489.70 | **1.97×** |
| **All six** | **134.51** | **134.46** | **173.23** | **1.29×** |

`js_loop_closure_leaf` measures one iteration inside JavaScript. The other five cases measure a call from C. The six-case row is the median of the per-block geometric means.
