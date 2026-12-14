# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-msvc)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-14` · Commit: `fedd99a0` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-Turbo (0.17.0-turbo.13) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 41.50 | 41.50 | 35.40 | **0.85×** |
| `closure_leaf` | 41.50 | 41.30 | 36.70 | **0.88×** |
| `js_loop_closure_leaf` | 22.30 | 21.60 | 70.80 | **3.17×** |
| `reactive_thunk` | 258.90 | 258.40 | 330.70 | **1.28×** |
| `prop_getter_thunk` | 369.40 | 370.20 | 410.50 | **1.11×** |
| `mount_component` | 749.40 | 750.50 | 1170.80 | **1.56×** |
| **Geomean** | **118.41** | **117.58** | **155.96** | **1.32×** |
