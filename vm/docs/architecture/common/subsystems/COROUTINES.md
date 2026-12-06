# Persistent Coroutine Execution on MSVC `WIN_X86_64`

The Windows `WIN_X86_64` MSVC/MinGW native backend resumes real suspended generator, async-function, and async-generator frames through a private generated entry (`JS_CVMRunFastSegment`). Arguments, locals, captures, and `PC`/`SP` remain in their existing storage, and the full inherited C opcode loop, exception walker, and suspension cleanup remain available.

## Mechanism

- The persistent resume loop is compiled in its own private C unit. The original core compiler input stays unchanged; one verified direct `async_func_resume` call relocation selects the new entry. Typed original helper imports preserve their identity and ABI.
- Contiguous supported operations run through 108 precompiled scalar handlers with direct successor dispatch and zero runtime machine-code generation. The native leaf uses volatile `WIN_X86_64` registers, no native stack, ordinary read-only dispatch targets with complete ASLR fixups, and standard SEH unwind metadata. Its temporary 48-byte view borrows the real persistent slots. No public API, `JSValue`, object, context, runtime, or suspended-frame layout changes are made, and the 19 pinned upstream files remain unchanged.
- Unsupported value types, final-owner release, overflow, negative zero, TDZ, callbacks, and interrupt boundaries return before modifying state; that opcode then executes once in the complete C loop.

## Controls and Compatibility

- GNU computed-goto, `PORTABLE`, and MSVC `Debug` builds use the original entry.
- Process-cached presence controls (set before process start; both `"0"` and `"1"` disable):
  - `QJS_DISABLE_CVM_NATIVE_SEGMENTS`: selects the original path (existing frame/internal/register disables do the same).
  - `QJS_DISABLE_CVM_NATIVE_SEGMENT_OPS`: selects the isolated C resume loop without native scalar segments.
- `Debug` builds retain original dump and stepping behavior.

## Historical Qualification (`90ea211`)

- Qualified raw native digest: `90ea211e2f32365d94211e931acd3a0d5bc2af0211bff4262267762cd08fc4f0`
- GNU/MSVC/portable CTest: `269`/`254`/`182` (`705/705` passed). Test262: `40` inherited upstream failures out of `82,220` (`31` fixed identities, `0` new failures).
- Installed public consumers passed `96` tests; additional JS/C coroutine consumers passed `96` processes across three packages and eight modes (`2,269` JS fixture conditions).
- Twenty-four independent allocator/working-set processes holding, resuming, and releasing 2,000 generator/async/async-generator activations matched exact requested allocation/live/peak rows and shut down with zero live requested bytes/blocks.
- MSVC CLI footprint delta: file `+43,520 B`, executable virtual sections `+39,792 B`, read-only virtual sections `+3,216 B`.

| Suite (installed-image throughput geomean vs prior product) | GNU | MSVC |
| --- | ---: | ---: |
| Selected 18 original bodies | `+0.161%` | `+0.445%` |
| Original V8-v7 eight categories | `-0.083%` | `-0.849%` |
| Original complete micro57 | `+0.334%` | `+0.490%` |

The design follows precompiled handler dispatch used by V8's `--jitless` Ignition interpreter (`https://v8.dev/blog/jitless`, `https://v8.dev/docs/ignition`). Profiles use exact installed images on CPU 2 with normal ASLR (no PGO, padding, or favorable-base selection).
