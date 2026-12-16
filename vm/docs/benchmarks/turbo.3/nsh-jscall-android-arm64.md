# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (android-arm64)

Host: `AWS Graviton2 (CPU 1, static Bionic NDK r27c API 29, 16 KiB PT_LOAD)` · Date: `2026-12-16` · Commit: `60cf9195` · 5 alternating blocks

| Case (ns/call ↓) | Android arm64-v8a (ANDROID_ARM64) | Android arm64-v8a (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 35.30 | 33.00 | 34.20 | **0.97×** |
| `closure_leaf` | 48.20 | 36.50 | 38.10 | **0.79×** |
| `js_loop_closure_leaf` | 44.10 | 51.40 | 73.40 | **1.66×** |
| `reactive_thunk` | 263.90 | 244.20 | 383.80 | **1.45×** |
| `prop_getter_thunk` | 383.20 | 366.20 | 502.00 | **1.31×** |
| `mount_component` | 772.50 | 771.40 | 1494.30 | **1.93×** |
| **Geomean** | **133.94** | **127.44** | **173.81** | **1.30×** |
