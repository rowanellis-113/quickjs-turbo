# Shared ARM64 register-VM feature options (used by both LINUX_AARCH64 and MACOS_ARM64).
option(
    QJS_AARCH64_FAST_VM
    "Enable fast VM paths (property IC, call leaves, constructors, numeric/branch, indexed/stack)"
    ON)
option(QJS_AARCH64_NUMBER_DATAFLOW "Opcode-owned value flow and native number operators" ON)
option(QJS_AARCH64_LINEAR_RETURN "Opcode-owned single-pass ordinary return cleanup" ON)
option(QJS_AARCH64_VM_INSTRUMENT
       "Instrument completed ARM64 VM activations for functional path proof" OFF)
option(QJS_INTERP_FRAME_GLOBAL_BINDING
       "Native global cells,activation hints and resolved Symbol continuations" ON)
option(QJS_INTERP_FRAME_COMPARISONS "Complete native loose/strict and C identity comparison family"
       ON)
option(QJS_INTERP_FRAME_CONSTRUCT_CONTINUATION
       "Ordinary same-activation construction and complete cleanup" ON)
option(QJS_INTERP_FRAME_ITERATORS "Complete synchronous iterator/checkpoint and dense-array family"
       ON)
option(QJS_INTERP_FRAME_CALL_FORWARD "Logical Function.call forwarding family" ON)
option(QJS_INTERP_FRAME_ARRAY_SORT "Complete array copy and default/cached/prepared sort C owners"
       ON)
option(QJS_INTERP_FRAME_NATIVE_NULL_PROTO
       "Complete native null-prototype admission and warm allocation" ON)
option(QJS_INTERP_FRAME_ARGUMENTS "Shared argument root,child and object owners" ON)
option(QJS_INTERP_FRAME_SCALAR_OPS "Source-owned base scalar,stack,atom and predicate opcodes" ON)
option(QJS_INTERP_FRAME_CALL_LEAVES "Source-owned frame-free root and child call leaves" ON)
option(QJS_INTERP_FRAME_STRING_WORKERS "Enable string worker owners on ARM64" ON)
option(QJS_INTERP_FRAME_NATIVE_NUMERIC "Native BigInt/local/decimal owners" ON)
option(QJS_INTERP_FRAME_COMPILER_PROJECTION "Independent target FD projection" ON)
option(QJS_INTERP_FRAME_LITERALS "Activation literal ownership and native scalar opcodes" ON)
option(QJS_INTERP_FRAME_INDEXED "Native indexed/append/instanceof mechanisms" ON)
option(QJS_INTERP_FRAME_VARARGS "Owned spread,fusion and intrinsic apply" ON)
option(QJS_INTERP_FRAME_ARRAY_OWN "Native ordinary numeric-array own-data leaf" ON)
option(QJS_INTERP_FRAME_STACK_INSERT "Enable native insert3 on ARM64" ON)
