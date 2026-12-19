# Linux AArch64 (`LINUX_AARCH64`) Release & Architecture

**Turbo.4 candidate on Linux ARM64** · `faa017e4` · [suite results](../../benchmarks/turbo.4/linux-aarch64.md) and [C→JS timings](../../benchmarks/turbo.4/nsh-jscall-linux-aarch64.md) compared with turbo.3.

`v0.18.0-turbo.3` ships `manylinux_2_28` glibc and Alpine `musl` (`-fPIC`) Linux AArch64 SDKs. See [linux-aarch64.md](../../benchmarks/turbo.3/linux-aarch64.md) and [nsh-jscall-linux-aarch64.md](../../benchmarks/turbo.3/nsh-jscall-linux-aarch64.md) for the published release measurements, [AUDIT-SUMMARY-turbo.3.md](../../benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md) for the current verification matrix, and [PRODUCT-BASELINE.md](../common/PRODUCT-BASELINE.md) for SDK links. Historical native Graviton2 `turbo.10` receipts remain archived at [AUDIT-SUMMARY-turbo.10.md](../../benchmarks/turbo.10/AUDIT-SUMMARY-turbo.10.md).

## Build & Architecture

- Owned code lives under `vm/asm/arm64/`, `vm/src/arm64/`, and `vm/tools/arm64/`.
- Build wrapper (native ARM64 or x86 cross + QEMU):

```sh
bash vm/tools/arm64/build/product-linux-aarch64.sh build/arm64 out/sdk-arm64
```

- CMake `AUTO` automatically selects `LINUX_AARCH64` on supported Linux AArch64 (`glibc` & `musl`) hosts with GCC 13/14+ (including `-mbranch-protection=standard` BTI/PAC builds when `QJS_AARCH64_NUMBER_DATAFLOW=ON`; pass `-mbranch-protection=...` to both `CMAKE_C_FLAGS` and `CMAKE_ASM_FLAGS` — CMake also forwards a C `-mbranch-protection=*` flag to `qjs` ASM targets if `CMAKE_ASM_FLAGS` omits it), supports native VM ASan/UBSan + `QJS_ASAN_POISON_ARENA=ON` via `-DQJS_SANITIZE_NATIVE_VM=ON` (see [STABILITY-TESTING.md](../common/STABILITY-TESTING.md)), and falls back to `PORTABLE` under default sanitizer builds, fuzzers, TSan/MSan, or shared libraries. `JS_FrameInterp` is strictly 64-byte aligned via `check_vm.py` (`161` native opcodes, full FDE, PIE, NX, `no-WX`).
- Waves A1–A3 (`v0.17.0-turbo.4`) add: zero-spill native AArch64 `JS_CVMRunFastSegment` coroutine executor (`cvm_fast_arm64.py`, with TypedArray `class_id` and `is_HTMLDDA` guards), widened modern-JS extra-op admission + zero-exit try/catch ASM + direct hybrid string1 drop, Tier-5 straight-line VA constructor compiler (`fast-construct.inc`), inline compound-leaf hot paths, and zero-shift ASM island layout.
- Public `quickjs.h` ABI, installed `quickjs-turbo::qjs` CMake consumers, and `QJS_USE_PREGEN_ASM=ON` Python-free builds (`linux_aarch64`) are fully supported. See [ABI-AND-BASELINE-JIT.md](../common/ABI-AND-BASELINE-JIT.md) for the pinned register-frame ABI contract (`x19..x27`) and proposed optional Baseline JIT design.
- Portable cross/native fallback guide: [LINUX-AARCH64.md](LINUX-AARCH64.md).

## Prior Qualification

- **`v0.17.0-turbo.6`**: Linux ARM64 CI and Test262 passed (`82,220` cases, `40` inherited failures, `0` new or changed). See [PRODUCT-BASELINE.md](../common/PRODUCT-BASELINE.md) for release run links.
- **`v0.17.0-turbo.4` (`6ed860a`, 2026-11-28)**:
  - Measured binary SHA-256: `91c2ed014d0fcbc854ea3edd8e886cb8b52c66b61618f20b248e80fe6670416f` (pinned upstream QuickJS-NG `0.17.0` at `7b5f588e0f9b643e2996f291bfc861abeaceddc2`; all 19 upstream pins exact).
  - Native AWS Graviton2 Neoverse-N1 Test262 (`81,924`-case corpus): `39/81,924` errors (`4,785` excluded, `5,708` skipped, `0` crashes, `0` engine regressions vs stock QuickJS-NG `0.17.0`).
  - QEMU Release CTests: `1,267/1,267` passed; QEMU Instrumented CTests: `1,826/1,826` passed; Tier-5 constructor exact-byte-limit OOM fault injection (`47` OOM hits, `0` leaks / `0` double-frees) and `$262.IsHTMLDDA` `typeof` parity (`0/4` errors) pass under QEMU.
  - ELF & ABI hygiene: `check_vm.py` reports `AARCH64_VM_ELF_OK native_opcodes=161 full-FDE PIE NX no-WX`; all ARM64 JSON receipts normalized to pure LF (`CRLF_MISMATCH_COUNT=0`), verified via clean-checkout build producing byte-for-byte identical `qjs`.
  - Native Linux ARM64 CI (`ubuntu-24.04-arm`): Release CTest + full Test262 (`82,220` cases) run via `.github/workflows/ci.yml` and `.github/workflows/test262.yml`.
  - Real AWS Graviton2 Neoverse-N1 hardware benchmarks (`v0.17.0-turbo.4`, 2026-11-28):
    - 4-engine cohort: V8-v7 `1,320.47` (`1.86×` Stock, `1.57×` Bellard, `+4.5%` vs `turbo.3`), `micro56` `66.16 ns/op` (`1.50×` Stock, `1.45×` Bellard, `sort_bench 0.98 sum_us`), `JetStream-17` `220.48 ms` body / `218.16 ms` cold (`1.57×` / `1.60×` Stock, `1.37×` Bellard, TypeScript RSS `169.82 MiB` [`-24.1%` vs `turbo.3`]).
    - Paired vs Node `v24.13.0 --jitless`: `95.5%` V8-v7 (`1.67×` lower RSS, beats V8 on 4/8 subtests), `96.9%` `micro56` (`sort_bench` `1.34×` faster), and `83.7%` body / `90.3%` cold `JetStream-17` (`8.10×` lower median RSS, beats V8 on 5/17) — see [LINUX-AARCH64-HARDWARE.md](LINUX-AARCH64-HARDWARE.md).
  - Contracts & Boundaries: `contracts.py` (`511` receipts, `0` stale) and `test_arch_boundaries.py` (`ARCH_BOUNDARIES_OK`) pass.
