# v0.17.0-turbo.13 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-aarch64)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-12` · Commit: `4f390cbd` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (turbo.13) | QuickJS-Turbo (turbo.12) | QuickJS-NG 0.17.0 | Turbo vs QuickJS-NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 31.60 | 31.40 | 34.00 | **1.08×** |
| `closure_leaf` | 50.60 | 35.60 | 38.00 | **0.75×** |
| `js_loop_closure_leaf` | 43.60 | 43.50 | 73.50 | **1.69×** |
| `reactive_thunk` | 270.90 | 538.90 | 387.50 | **1.43×** |
| `prop_getter_thunk` | 402.20 | 680.20 | 503.40 | **1.25×** |
| `mount_component` | 762.20 | 1218.20 | 1493.30 | **1.96×** |
| **Geomean** | **133.95** | **167.01** | **173.68** | **1.30×** |
