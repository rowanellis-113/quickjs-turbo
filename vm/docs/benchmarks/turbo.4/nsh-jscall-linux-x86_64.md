# v0.18.0-turbo.4 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-x86_64)

`Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · `2026-12-19` · Build `faa017e4` · 5 alternating blocks

| Case (ns ↓) | QuickJS-Turbo (0.18.0-turbo.4) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 12.00 | 12.00 | 19.70 | 18.10 | **1.51×** |
| `closure_leaf` | 24.70 | 23.40 | 20.20 | 19.40 | **0.79×** |
| `js_loop_closure_leaf` | 20.30 | 19.80 | 28.10 | 42.90 | **2.11×** |
| `reactive_thunk` | 175.30 | 164.00 | 159.50 | 238.10 | **1.36×** |
| `prop_getter_thunk` | 256.30 | 260.40 | 240.70 | 301.30 | **1.18×** |
| `mount_component` | 704.20 | 600.50 | 557.50 | 1243.60 | **1.77×** |
| **All six** | **75.76** | **72.57** | **78.77** | **105.15** | **1.39×** |

`js_loop_closure_leaf` measures one iteration inside JavaScript. The other five cases measure a call from C. The six-case row is the median of the per-block geometric means.
