# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-x86_64)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-16` · Commit: `60cf9195` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 12.00 | 11.80 | 18.30 | 17.90 | **1.49×** |
| `closure_leaf` | 23.80 | 24.20 | 19.30 | 19.70 | **0.83×** |
| `js_loop_closure_leaf` | 20.50 | 20.30 | 27.50 | 42.90 | **2.09×** |
| `reactive_thunk` | 164.20 | 171.00 | 160.70 | 237.20 | **1.44×** |
| `prop_getter_thunk` | 259.00 | 255.20 | 242.50 | 301.20 | **1.16×** |
| `mount_component` | 600.40 | 504.80 | 503.30 | 1202.10 | **2.00×** |
| **Geomean** | **73.29** | **70.93** | **75.79** | **104.24** | **1.42×** |
