# Default-Active GNU Mechanism Coverage (Linux x86-64)

- Release CI and Test262: [LINUX-RELEASE.md](LINUX-RELEASE.md)
- Linux x86-64 release benchmarks: [linux-x86_64.md](../../../benchmarks/turbo.10/linux-x86_64.md)
- Historical `turbo.4` six-engine comparison and hotspot analysis: [LINUX-FINAL-REVIEW.md](LINUX-FINAL-REVIEW.md)
- Per-worker ABI and bring-up notes: `workers/LINUX-*.md`

## Summary

On pinned QuickJS-NG `0.17.0` (`7b5f588e0f9b643e2996f291bfc861abeaceddc2`), the default `LINUX_X86_64` product profile carries all active GNU interpreter, inline-cache, property, array, string, JSON, RegExp, compiler-planning, and Hybrid RC/GC mechanisms in native SysV ELF/ABI modules:

- `core-common`: `tools/common/backports/backport-core.py`, `src/common/{value,function,property,memory}`
- `regexp-core` & `regexp-builtins`: `src/common/regexp`, `tools/x86/linux/{regexp_workers,admission}.py`
- `allocator-environment`: `src/common/memory`, `src/common/internal/interpreter-env.c`
- `core-PIC-lifetime`: `src/common/property/{property-ic,property-ic-lifetime}.inc`
- `instanceof`: `src/common/value/instanceof-fast.inc`, `tools/x86/linux/vm_leaves.py`
- `native-entry-VM`: `tools/x86/linux/{build-foundation,generate-vm,native_entries,js_calls}.py`
- `C-scope-builtin`: `tools/x86/linux/{publication,c_invoke,builtin_vm}.py`, `asm/x86/linux/`
- `null-prototype`: `tools/x86/linux/null_proto.py`, `src/x86/linux/`
- `numeric-local`: `tools/x86/linux/{numeric,string_workers,string_vm}.py`, `src/common/call/`
- `property-supplements` & `literal-reserve`: `tools/x86/linux/{property_family,literal_shapes}.py`, `src/common/kernel/ordinary-literal.c`
- `iterator-literal`: `tools/x86/linux/{iterators,varargs_native}.py`
- `global-bindings`: `tools/x86/linux/global_bindings.py`
- `array-callback-sort`: `tools/x86/linux/{array_workers,c_workers}.py`
- `JSON`: `tools/x86/linux/json_workers.py`, `src/common/json`
- `async-generator` & `async-output`: `tools/x86/linux/c_workers.py`, `src/common/promise/{async-output,generator-capability}.inc`
- `strings`: `tools/x86/linux/{string_workers,string_vm}.py`, `src/common/string`
- `arguments-varargs`: `tools/x86/linux/{arguments,varargs_native,forwarding}.py`
- `comparisons` & `core-array-own`: `tools/x86/linux/{comparisons,indexed_ops}.py`
- `compiler-plan`: `tools/x86/linux/compiler_projection.py`, `src/common/bytecode/compiler-plan.c`
- `wire`: `src/common/wire/wire.c`, `tools/x86/linux/{build-foundation,property_family}.py`

## Explicit Boundaries

- Optional default-OFF weak VM call links and Win64-specific MSVC coroutine segment wrappers ([COROUTINES.md](../../common/subsystems/COROUTINES.md)) remain distinct from the Linux SysV ELF CVM executor (`cvm_fast_native.py` with CET-IBT `endbr64`); all active builtin C dispatch, capability-free ordinary async output Promises, and async-generator capability ownership are active on Linux.
- The `turbo.4` Linux x86-64 qualification covered all 22 families, passed `963/963` CTests, and recorded `40` inherited failures in `82,220` Test262 cases.
