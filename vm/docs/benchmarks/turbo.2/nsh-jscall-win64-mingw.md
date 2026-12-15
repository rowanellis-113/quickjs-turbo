# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-mingw)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-15` · Commit: `4581f664` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 23.20 | 29.70 | 25.70 | **1.11×** |
| `closure_leaf` | 24.30 | 30.40 | 25.50 | **1.05×** |
| `js_loop_closure_leaf` | 22.40 | 21.80 | 50.00 | **2.23×** |
| `reactive_thunk` | 207.00 | 210.10 | 288.10 | **1.39×** |
| `prop_getter_thunk` | 291.20 | 296.20 | 365.20 | **1.25×** |
| `mount_component` | 622.80 | 643.80 | 1111.30 | **1.78×** |
| **Geomean** | **88.37** | **96.58** | **125.08** | **1.42×** |
