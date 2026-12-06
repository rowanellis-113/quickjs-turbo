# Resolved Symbol Conditions

Windows `WIN_X86_64` and Linux native Release builds with Property ICs fold an already-resolved global or lexical `Symbol` read followed by strict equality and a conditional branch. The existing binding cell supplies the current value, and the worker consumes the left operand only when another reference remains. No allocation, C/JS call, new cache, GC owner, public API, or runtime frame field is added.

## Invariants & Controls

- The native branch charges the original single interrupt poll. Missing/stale cells, TDZ, accessors, other value tags, last ownership, expired interrupt counters, and unsupported patterns preserve the original value/`PC`/`SP` and ready path. Global mutation and cell lifetime remain owned by the existing IC.
- Defaults to the validated `65,536`-byte maximum for ordinary supported bytecode, keeping the cold bitmap stack guard and original eligibility checks.
- Disable controls win and are tested by presence:

| Environment Variable | Effect |
| --- | --- |
| `QJS_DISABLE_SYMBOL_CASE=0` | Disables Symbol condition folding |
| `QJS_DISABLE_FRAME_LARGE_CODE=0` | Disables large-function admission |
| `QJS_DISABLE_FRAME_LONG_CODE=0` | Inherited alias for the same admission |

An explicit `QJS_ENABLE_FRAME_LARGE_CODE` remains an opt-in where default is `OFF`.

## Implementation & Testing

- MSVC keeps its inherited large-function policy with separate `get_var` and `get_var_undef` binding-cell fold entries preserving VM registers and ownership. Diagnostic, Property-IC-OFF, and `PORTABLE` configurations retain their original routes.
- All 19 pinned QuickJS-NG `0.17.0` upstream inputs remain byte-identical. Implementation lives in `vm/tools/x86/common/codegen/{own-bytecode,varargs}.py` and `vm/tools/x86/win64/prepare_win64_native.py`.
- CTest `interpreter-symbol-conditions-*` covers global and lexical symbols, live replacement, accessors, deletion, TDZ, short/long branches, last ownership, and component-OFF behavior across 16 fresh-runtime ON/OFF comparisons.
