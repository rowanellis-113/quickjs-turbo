# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-msvc)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-15` · Commit: `4581f664` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 41.60 | 41.60 | 35.30 | **0.85×** |
| `closure_leaf` | 41.30 | 41.40 | 35.70 | **0.86×** |
| `js_loop_closure_leaf` | 21.70 | 21.70 | 68.20 | **3.14×** |
| `reactive_thunk` | 261.10 | 258.50 | 329.00 | **1.26×** |
| `prop_getter_thunk` | 372.20 | 368.10 | 412.60 | **1.11×** |
| `mount_component` | 749.20 | 749.70 | 1168.30 | **1.56×** |
| **Geomean** | **118.30** | **117.72** | **155.19** | **1.31×** |
