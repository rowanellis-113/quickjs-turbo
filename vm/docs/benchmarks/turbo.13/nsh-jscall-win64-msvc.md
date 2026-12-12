# v0.17.0-turbo.13 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (win64-msvc)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-12` · Commit: `4f390cbd` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (turbo.13) | QuickJS-Turbo (turbo.12) | QuickJS-NG 0.17.0 | Turbo vs QuickJS-NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 41.50 | 41.30 | 35.40 | **0.85×** |
| `closure_leaf` | 41.40 | 41.40 | 36.90 | **0.89×** |
| `js_loop_closure_leaf` | 21.30 | 21.90 | 71.00 | **3.33×** |
| `reactive_thunk` | 258.00 | 297.30 | 328.20 | **1.27×** |
| `prop_getter_thunk` | 369.50 | 386.60 | 414.50 | **1.12×** |
| `mount_component` | 751.70 | 834.20 | 1168.80 | **1.55×** |
| **Geomean** | **117.38** | **123.36** | **156.53** | **1.33×** |
