# v0.17.0-turbo.13 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (android-arm64)

Host: `AWS Graviton2 (CPU 1, static Bionic NDK r27c API 29, 16 KiB PT_LOAD)` · Date: `2026-12-12` · Commit: `4f390cbd` · 5 alternating blocks

| Case (ns/call ↓) | Android arm64-v8a (ANDROID_ARM64) | Android arm64-v8a (PORTABLE) | QuickJS-NG 0.17.0 | Turbo vs QuickJS-NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 34.90 | 32.20 | 34.00 | **0.97×** |
| `closure_leaf` | 47.50 | 35.50 | 37.90 | **0.80×** |
| `js_loop_closure_leaf` | 43.70 | 51.90 | 73.30 | **1.68×** |
| `reactive_thunk` | 265.60 | 240.70 | 383.00 | **1.44×** |
| `prop_getter_thunk` | 382.60 | 367.60 | 499.60 | **1.31×** |
| `mount_component` | 757.40 | 754.30 | 1490.20 | **1.97×** |
| **Geomean** | **133.25** | **125.71** | **173.30** | **1.30×** |
