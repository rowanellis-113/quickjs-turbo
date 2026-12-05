# v0.17.0-turbo.9 Audit & Verification Summary

Date: 2026-12-05  
Engine snapshot: `ff322850` (strictly under `vm/`; all 19 upstream QuickJS-NG `0.17.0` root files and all 70 `native-frozen.json` entries untouched)

## 1. Completed Independent Audit Rounds

Every optimization wave targeting `v0.17.0-turbo.9` underwent independent cross-platform re-verification and sign-off prior to release:

1. **Capsid Stage 1 Embedder Hardening (`7480b4b5`) — Signed Off**
   - Safe `JS_NewArrayBuffer` / embedder API parity and runtime quota guards.
2. **Framework Fast Paths Waves F1–F6 (`fef50dd7..c36ded45`) — Independently Signed Off**
   - Common-C framework fast paths (`for..in`, ASCII case, `split`, `Object.assign`/spread shape clone, `RegExp.test`), object literal reserve, `OP_define_field` IC, `#private` field cache, lazy getter inlining, `Proxy`/`bind`, pending-promise direct `await`, `string+int32` concat, `slice`/`substring`, URI single-pass batch codecs, `parseInt`, `Object.keys`, exact-int64 `Number.prototype.toString`, and shape-cached `JSON.stringify`.
3. **Win64 Native Optimization Waves F7–F11 (`5fab5d6f..539650a8`) — Independently Signed Off**
   - Closed P1-01 (`JSON.stringify` per-Date prototype & `toJSON` validation across realms), P1-02 (`Array.indexOf`/`includes` mixed 8-bit/16-bit string equality), P2-01 (`Object.create(null)` 4-slot inline allocation), and P2-01a (gating inline slots on `rt->fast_pool_ok && !rt->malloc_state.malloc_limit` so 640 KiB custom-allocator budgets allocate 4,096 empty objects cleanly with `586,424 B` host delta across all platforms).
4. **Cross-Platform Parity Waves L1–L3 (`1ebdcc0b..7f714d22`) — Independently Signed Off**
   - Brought Wave F7–F11 native parity to `LINUX_X86_64`, `MACOS_X86_64` (`adapt_macho.py`), and `LINUX_AARCH64` (release & instrumented dual modes).
   - Closed audit P1-01 (`Reflect.apply` observable own normal integer `arguments.length == count` check mirroring Win64), P1-02 (`Reflect.apply` unconditional `JS_CALL_FLAG_COPY_ARGV`), P2-01 (ARM64 `js_arm_zero_sf_extra` single-attempt `qjs_json_decline_set`/`clear` verified at exact `24/24` QEMU unchained trace entries for both plain and getter cases), P1-T01 (moving `APPLY_SEMANTICS_OK` to end of `test_vm_apply_forward.js`), P2-T02 (`interpreter-aarch64-json-attempts` CTest gate), and pinned `clang-format 22.1.8` / `Ruff 0.14.14` formatting across all 8 languages (`515/515` receipts, 0 stale).
5. **Pre-Release JetStream-17 & macOS CI Hardening (`f93d5bf3`, `ff322850`)**
   - Fixed macOS `MALLOC_OVERHEAD == 0` strict `malloc_limit - 1` off-by-1 in `test_wave_f1_spread_shape_clone_hit` (`test_turbo_api.c`), turning macOS x86-64, macOS Portable, and `macos-15-intel` Debugger CI green.
   - Caught and fixed `OP_fclosure` 5-byte `u32` constant-pool index decoding (`get_u32(pc + 1)` / `pc + 5`) in `JS_FastFClosure8` (`fast-slow-ops.inc`) surfaced by JetStream-17 `acorn-wtb`, with a permanent >255 constant-pool regression test in `vm/tests/common/test_vm_closure_template.js`.

## 2. Full CI, Debugger & Test262 Matrix (`ff322850` — 21 / 21 PASS)

| Workflow | Jobs | Result | Run |
| --- | --- | ---: | --- |
| **CI** | Format/Receipts/DAG, Linux x86-64 + SDK, Linux ARM64 + PORTABLE, Linux ASan+UBSan, macOS x86-64 + SDK, macOS Portable + ARM64 cross, Windows MSVC `/MD`, Windows MSVC `/MT`, Windows MinGW | **9 / 9 PASS** | [47512931480](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47512931480) |
| **Debugger** | Linux x86-64, Linux ARM64, Windows, macOS Intel (`macos-15-intel`), Portable Debug, Portable ASan+UBSan, Portable TSan | **7 / 7 PASS** | [47512931477](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47512931477) |
| **Test262** | Linux x86-64, Linux ARM64, Windows MSVC, Windows MinGW, PORTABLE C (`82,220` cases, 0 new failures) | **5 / 5 PASS** | [47512931513](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47512931513) |

Additional local & contract verification:
- `npm --prefix vm run format:check` (8/8 languages: `clang-format 22.1.8`, `Ruff 0.14.14`, `cmakelang 0.6.13`, `shfmt-py 4.2.0`, `meson 1.12.1`, PowerShell, `Prettier 3.9.10`, and `515/515` source receipts with `0` stale).
- All 13 CI contract scripts (`test_format_contract.py`, `test_arch_boundaries.py`, `validate_layout.py --require-native`, `test_property_ic_generator.py`, `test_c_source_match.py`, `test_target_runner.py`, `test_vm_abi.py`, `test_publication_directive.py`, `test_elf_machine_x86.py`, `test_elf_machine_arm64.py`, `test_macho_x86.py`, `release_version.py`, `test_ci_helpers.py`).
- Linux ARM64 QEMU `check_vm.py` (`AARCH64_VM_ELF_OK native_opcodes=161 full-FDE PIE NX no-WX`, both `instrumented=False` and `instrumented=True`) and `interpreter-aarch64-json-attempts` (`AARCH64_JSON_ATTEMPTS_OK plain=24 getter=24`).
- `vm/ci/check_release_peers.py` verified against all four `v0.17.0-turbo.9` platform receipts.
