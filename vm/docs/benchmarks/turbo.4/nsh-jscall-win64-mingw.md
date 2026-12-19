# v0.18.0-turbo.4 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-mingw)

`Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · `2026-12-19` · Build `faa017e4` · 5 alternating blocks

| Case (ns ↓) | QuickJS-Turbo (0.18.0-turbo.4) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 23.90 | 23.10 | 25.70 | **1.08×** |
| `closure_leaf` | 24.40 | 24.60 | 25.80 | **1.06×** |
| `js_loop_closure_leaf` | 23.50 | 23.40 | 50.10 | **2.13×** |
| `reactive_thunk` | 204.90 | 204.50 | 288.90 | **1.41×** |
| `prop_getter_thunk` | 291.20 | 290.60 | 367.50 | **1.26×** |
| `mount_component` | 608.60 | 605.30 | 1195.70 | **1.96×** |
| **All six** | **88.62** | **88.48** | **127.47** | **1.44×** |

`js_loop_closure_leaf` measures one iteration inside JavaScript. The other five cases measure a call from C. The six-case row is the median of the per-block geometric means.
