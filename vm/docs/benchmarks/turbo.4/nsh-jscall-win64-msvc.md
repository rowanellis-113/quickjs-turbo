# v0.18.0-turbo.4 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-msvc)

`Ryzen 3 3300X · MSVC /MT · CPU 2` · `2026-12-19` · Build `faa017e4` · 5 alternating blocks

| Case (ns ↓) | QuickJS-Turbo (0.18.0-turbo.4) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 41.70 | 41.60 | 36.00 | **0.86×** |
| `closure_leaf` | 41.20 | 41.10 | 36.70 | **0.89×** |
| `js_loop_closure_leaf` | 22.70 | 23.40 | 68.70 | **3.03×** |
| `reactive_thunk` | 263.10 | 263.90 | 332.30 | **1.26×** |
| `prop_getter_thunk` | 376.90 | 373.20 | 417.60 | **1.11×** |
| `mount_component` | 776.40 | 741.20 | 1175.70 | **1.51×** |
| **All six** | **120.02** | **120.08** | **156.52** | **1.30×** |

`js_loop_closure_leaf` measures one iteration inside JavaScript. The other five cases measure a call from C. The six-case row is the median of the per-block geometric means.
