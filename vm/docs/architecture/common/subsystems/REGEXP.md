# Guarded RegExp Flags Batching

The `WIN_X86_64` builtin worker proves each live canonical `RegExp` receiver and its immediate ordinary prototype, then checks all eight flag getters by property name, string-atom type, descriptor kind, native ABI, function identity, and magic. It reads the bytecode flags once and constructs the same flags string without retaining any object, shape, realm, or atom cache or adding public fields.

## Safety & Controls

- Debits eight interrupt polls as a group only when no interrupt poll or stack guard is due. Otherwise the original ordered property/getter path runs, preserving already-selected getters across interrupts and observing later mutations.
- Own overrides, proxies, noncanonical/foreign shapes, renamed or swapped getters, and generic receivers keep the existing protocol. String keys and same-text `Symbol` descriptions remain distinct (verified by the fresh-realm test).
- Presence controls (including value `"0"`):
  - `QJS_DISABLE_REGEXP_FLAGS_BATCH`: disables the batch path.
  - `QJS_DISABLE_REGEXP_FLAGS_LEAF`: disables the complete flags-leaf optimization.
- Independent coroutine controls and all `PORTABLE` behavior keep their prior semantics. The design borrows the idea of checking pre-existing property names from JSC without importing JSC layouts, ownership, or calling ABI.

## Retained Costs & Upgrade Checklist

- Retained historical primary costs vs `90ea211`: MSVC `regexp_ascii`/`regexp_utf16` (`~9.93%`/`9.58%` slower while retaining `~134.53%`/`133.31%` stock gains), `string_build2` (`8.55%`), `string_concat0` (`3.35%`), `float_to_string` (`4.04%`), and GNU `prop_delete` (`2.46%`).
- **Upstream upgrade checklist**: review the generator's pinned flags/getter bodies, prototype initializer order, private layout/enum/ABI checks, atom type, and eight-poll accounting before updating guards. Keep prototype/Symbol, poll boundary/abort, realm, GC, OOM, and same-image disabled-path tests across both native compilers and `PORTABLE`.
- Implementation paths: `vm/src/x86/win64/common/quickjs-regexp-flags.inc` and `vm/tools/x86/common/codegen/regexp.py` (all 19 upstream inputs untouched).
