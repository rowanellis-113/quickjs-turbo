# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-aarch64)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-15` · Commit: `4581f664` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 31.50 | 31.80 | 34.20 | **1.09×** |
| `closure_leaf` | 50.60 | 50.80 | 38.20 | **0.75×** |
| `js_loop_closure_leaf` | 43.60 | 44.20 | 73.90 | **1.69×** |
| `reactive_thunk` | 268.50 | 269.70 | 384.70 | **1.43×** |
| `prop_getter_thunk` | 401.70 | 405.80 | 500.40 | **1.25×** |
| `mount_component` | 790.90 | 768.10 | 1496.60 | **1.89×** |
| **Geomean** | **134.93** | **134.97** | **174.95** | **1.30×** |
