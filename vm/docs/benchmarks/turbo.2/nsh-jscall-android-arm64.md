# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (android-arm64)

Host: `AWS Graviton2 (CPU 1, static Bionic NDK r27c API 29, 16 KiB PT_LOAD)` · Date: `2026-12-15` · Commit: `4581f664` · 5 alternating blocks

| Case (ns/call ↓) | Android arm64-v8a (ANDROID_ARM64) | Android arm64-v8a (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 35.00 | 32.20 | 34.00 | **0.97×** |
| `closure_leaf` | 47.50 | 35.30 | 38.00 | **0.80×** |
| `js_loop_closure_leaf` | 43.80 | 51.90 | 73.40 | **1.68×** |
| `reactive_thunk` | 262.00 | 241.70 | 384.40 | **1.47×** |
| `prop_getter_thunk` | 380.90 | 367.30 | 495.80 | **1.30×** |
| `mount_component` | 762.50 | 756.50 | 1488.40 | **1.95×** |
| **Geomean** | **133.13** | **125.79** | **173.03** | **1.30×** |
