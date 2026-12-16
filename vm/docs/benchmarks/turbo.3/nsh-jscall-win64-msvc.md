# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-msvc)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-16` · Commit: `60cf9195` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 41.60 | 41.50 | 35.20 | **0.85×** |
| `closure_leaf` | 41.60 | 41.30 | 36.70 | **0.88×** |
| `js_loop_closure_leaf` | 22.50 | 20.80 | 68.20 | **3.03×** |
| `reactive_thunk` | 261.40 | 261.90 | 330.80 | **1.27×** |
| `prop_getter_thunk` | 374.60 | 376.90 | 416.00 | **1.11×** |
| `mount_component` | 737.30 | 752.10 | 1172.00 | **1.59×** |
| **Geomean** | **118.87** | **118.25** | **155.76** | **1.31×** |
