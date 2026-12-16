# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-aarch64)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-16` · Commit: `60cf9195` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 31.80 | 31.70 | 34.00 | **1.07×** |
| `closure_leaf` | 50.90 | 50.70 | 38.10 | **0.75×** |
| `js_loop_closure_leaf` | 43.50 | 43.10 | 73.50 | **1.69×** |
| `reactive_thunk` | 266.30 | 266.50 | 385.80 | **1.45×** |
| `prop_getter_thunk` | 399.80 | 401.90 | 500.60 | **1.25×** |
| `mount_component` | 785.80 | 781.00 | 1502.90 | **1.91×** |
| **Geomean** | **134.24** | **134.51** | **173.71** | **1.29×** |
