# v0.17.0-turbo.13 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-x86_64)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-12` · Commit: `4f390cbd` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (turbo.13) | QuickJS-Turbo (turbo.12) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.17.0 | Turbo vs QuickJS-NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 12.00 | 13.20 | 17.90 | 17.90 | **1.49×** |
| `closure_leaf` | 38.00 | 41.50 | 19.20 | 19.40 | **0.51×** |
| `js_loop_closure_leaf` | 19.70 | 20.10 | 27.50 | 42.60 | **2.16×** |
| `reactive_thunk` | 178.80 | 224.00 | 167.00 | 238.40 | **1.33×** |
| `prop_getter_thunk` | 262.90 | 298.50 | 242.50 | 299.00 | **1.14×** |
| `mount_component` | 675.90 | 961.10 | 569.20 | 1235.10 | **1.83×** |
| **Geomean** | **81.36** | **94.56** | **78.29** | **104.71** | **1.29×** |
