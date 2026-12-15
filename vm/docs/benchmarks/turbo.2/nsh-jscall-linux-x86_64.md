# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-x86_64)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-15` · Commit: `4581f664` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 12.00 | 12.10 | 17.80 | 17.90 | **1.49×** |
| `closure_leaf` | 24.30 | 23.90 | 19.00 | 19.20 | **0.79×** |
| `js_loop_closure_leaf` | 19.70 | 19.80 | 27.50 | 42.90 | **2.18×** |
| `reactive_thunk` | 171.60 | 166.60 | 167.10 | 237.10 | **1.38×** |
| `prop_getter_thunk` | 252.60 | 255.70 | 245.20 | 299.00 | **1.18×** |
| `mount_component` | 499.70 | 662.20 | 836.30 | 1252.00 | **2.51×** |
| **Geomean** | **70.50** | **74.01** | **82.75** | **104.55** | **1.48×** |
