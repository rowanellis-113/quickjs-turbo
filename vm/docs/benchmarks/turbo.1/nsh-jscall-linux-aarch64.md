# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-aarch64)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-14` · Commit: `fedd99a0` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-Turbo (0.17.0-turbo.13) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 32.00 | 31.70 | 34.10 | **1.07×** |
| `closure_leaf` | 50.80 | 50.70 | 38.00 | **0.75×** |
| `js_loop_closure_leaf` | 43.20 | 43.60 | 73.60 | **1.70×** |
| `reactive_thunk` | 269.40 | 271.70 | 385.80 | **1.43×** |
| `prop_getter_thunk` | 401.70 | 404.30 | 502.00 | **1.25×** |
| `mount_component` | 762.00 | 764.90 | 1497.70 | **1.97×** |
| **Geomean** | **133.84** | **134.35** | **173.92** | **1.30×** |
