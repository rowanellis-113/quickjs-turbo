# Bounded Compiler Planning

The compiler performs a must-initialized analysis before the inherited label resolver. It replaces redundant lexical checks with existing unchecked local operations and removes only independently proved first-entry sentinels. All value writes, releases, source locations, and loop reinitialization remain unchanged.

## Bounds & Isolation

- Covers the first `64` uncaptured lexical cells, at most `256` CFG blocks, and `65,536` worklist steps, requiring a `20 KiB` caller stack reserve.
- `eval`, `with`, aliases, `finally` subroutines, resumables, derived constructors, and implicit prologue bindings retain inherited handling. Unsupported or excessive inputs are left unchanged. No new opcode, public ABI, runtime frame field, retained metadata, or JS heap ownership is introduced.
- `vm/src/common/bytecode/` contains the common analysis and private typed projection. Native compiler code and read-only data are isolated from the runtime core TU. Private `JSFunctionDef` types must match the actual generated core exactly. `PORTABLE` builds compile the same common worker normally.

## Controls & Verification

- `QJS_DISABLE_TDZ_PLAN` and `QJS_DISABLE_TDZ_INIT` disable their respective compile transforms by environment-variable presence (including value `"0"`), affecting new compilation only.
- Private native function fingerprints validate reviewed transfer targets and function-address LEAs before normalizing displacements. Unknown shapes retain the exact original input without guessed worker refs.
- Follows the compile-time check-elision principle described by V8 `BytecodeGenerator::HoleCheckElisionScope` without importing V8 code, tagged representations, or GC ownership. Function qualification, public embedding/serialization, source readback, ownership traces, native route contracts, and full Test262 are required alongside actual installed-image timing.
