# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-mingw)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-14` · Commit: `fedd99a0` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-Turbo (0.17.0-turbo.13) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 29.80 | 23.10 | 25.80 | **0.87×** |
| `closure_leaf` | 30.40 | 24.50 | 25.70 | **0.85×** |
| `js_loop_closure_leaf` | 22.40 | 23.40 | 50.20 | **2.24×** |
| `reactive_thunk` | 209.00 | 211.60 | 289.90 | **1.39×** |
| `prop_getter_thunk` | 296.80 | 299.60 | 366.10 | **1.23×** |
| `mount_component` | 648.50 | 652.30 | 1109.20 | **1.71×** |
| **Geomean** | **96.57** | **90.82** | **125.84** | **1.30×** |
