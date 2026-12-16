# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-mingw)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-16` · Commit: `60cf9195` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 23.20 | 23.20 | 25.40 | **1.09×** |
| `closure_leaf` | 24.40 | 24.50 | 25.50 | **1.05×** |
| `js_loop_closure_leaf` | 23.10 | 22.30 | 49.90 | **2.16×** |
| `reactive_thunk` | 202.10 | 206.70 | 286.60 | **1.42×** |
| `prop_getter_thunk` | 289.70 | 291.50 | 367.60 | **1.27×** |
| `mount_component` | 602.80 | 622.50 | 1115.50 | **1.85×** |
| **Geomean** | **87.99** | **88.46** | **125.14** | **1.42×** |
