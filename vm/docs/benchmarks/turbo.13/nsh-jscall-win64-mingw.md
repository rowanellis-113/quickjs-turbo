# v0.17.0-turbo.13 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-mingw)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-12` · Commit: `4f390cbd` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (turbo.13) | QuickJS-Turbo (turbo.12) | QuickJS-NG 0.17.0 | Turbo vs QuickJS-NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 23.30 | 22.20 | 26.10 | **1.12×** |
| `closure_leaf` | 24.50 | 23.40 | 25.80 | **1.05×** |
| `js_loop_closure_leaf` | 23.00 | 22.40 | 50.50 | **2.20×** |
| `reactive_thunk` | 213.40 | 242.90 | 291.50 | **1.37×** |
| `prop_getter_thunk` | 297.80 | 327.50 | 368.80 | **1.24×** |
| `mount_component` | 650.20 | 720.30 | 1126.90 | **1.73×** |
| **Geomean** | **90.77** | **93.59** | **126.81** | **1.40×** |
