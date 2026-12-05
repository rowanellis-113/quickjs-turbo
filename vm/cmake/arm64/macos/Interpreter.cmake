# Native macOS ARM64 (Darwin/Mach-O) generation is a normal dependency edge before core compilation.
enable_language(ASM)
if(QJS_INTERP_FRAME_SCALAR_OPS)
    list(APPEND qjs_defines QJS_AARCH64_SCALAR_OPS)
endif()
if(QJS_INTERP_FRAME_CALL_LEAVES)
    list(APPEND qjs_defines QJS_AARCH64_CALL_LEAVES)
endif()
if(QJS_INTERP_FRAME_STRING_WORKERS)
    list(APPEND qjs_defines QJS_AARCH64_STRING_WORKERS)
endif()
if(QJS_INTERP_FRAME_NATIVE_NUMERIC)
    list(APPEND qjs_defines QJS_AARCH64_NUMERIC_WORKERS)
endif()
if(QJS_INTERP_FRAME_COMPILER_PROJECTION AND QJS_BACKPORT_CONTEXT_OOM)
    list(APPEND qjs_defines QJS_AARCH64_COMPILER_PROJECTION)
endif()
set(qjs_arm_indexed_enabled OFF)
if(QJS_INTERP_FRAME_INDEXED
   AND (QJS_INTERP_FRAME_CONSTRUCT_CONTINUATION
        OR QJS_INTERP_FRAME_ITERATORS
        OR QJS_INTERP_FRAME_CALL_FORWARD))
    set(qjs_arm_indexed_enabled ON)
    list(APPEND qjs_defines QJS_AARCH64_INDEXED)
endif()
if(QJS_INTERP_FRAME_STACK_INSERT AND qjs_arm_indexed_enabled)
    list(APPEND qjs_defines QJS_AARCH64_STACK_INSERT)
endif()
set(qjs_arm_arguments_enabled OFF)
if(QJS_INTERP_FRAME_ARGUMENTS
   AND QJS_INTERP_FRAME_CALL_FORWARD
   AND QJS_INTERP_FRAME_CONSTRUCT_CONTINUATION)
    set(qjs_arm_arguments_enabled ON)
    list(APPEND qjs_defines QJS_AARCH64_ARGUMENTS)
endif()
set(qjs_arm_varargs_enabled OFF)
if(QJS_INTERP_FRAME_VARARGS
   AND qjs_arm_arguments_enabled
   AND QJS_INTERP_FRAME_ITERATORS)
    set(qjs_arm_varargs_enabled ON)
    list(APPEND qjs_defines QJS_AARCH64_VARARGS)
endif()
set(qjs_arm_literals_enabled OFF)
if(QJS_INTERP_FRAME_LITERALS AND qjs_arm_indexed_enabled)
    set(qjs_arm_literals_enabled ON)
    list(APPEND qjs_defines QJS_AARCH64_LITERALS)
endif()
if(QJS_INTERP_FRAME_NATIVE_NULL_PROTO)
    list(APPEND qjs_defines QJS_AARCH64_NULL_PROTO)
endif()
if(QJS_INTERP_FRAME_ARRAY_SORT)
    list(APPEND qjs_defines QJS_AARCH64_ARRAY_WORKERS)
endif()
if(QJS_INTERP_FRAME_CALL_FORWARD)
    list(APPEND qjs_defines QJS_AARCH64_FORWARDING)
endif()
if(QJS_INTERP_FRAME_ARRAY_OWN)
    list(APPEND qjs_defines QJS_AARCH64_ARRAY_OWN)
endif()
if(QJS_INTERP_FRAME_CONSTRUCT_CONTINUATION
   OR QJS_INTERP_FRAME_ITERATORS
   OR QJS_INTERP_FRAME_CALL_FORWARD)
    list(APPEND qjs_defines QJS_AARCH64_EXTENDED_CALLS)
endif()
if(QJS_INTERP_FRAME_ITERATORS)
    list(APPEND qjs_defines QJS_AARCH64_ITERATORS)
endif()
if(QJS_INTERP_FRAME_CONSTRUCT_CONTINUATION)
    list(APPEND qjs_defines QJS_AARCH64_CONSTRUCTORS QJS_LINUX_CONSTRUCT_CONTINUATION)
endif()
if(QJS_INTERP_FRAME_COMPARISONS)
    list(APPEND qjs_defines QJS_AARCH64_COMPARISONS)
endif()
if(QJS_INTERP_FRAME_GLOBAL_BINDING)
    list(APPEND qjs_defines QJS_AARCH64_GLOBAL_BINDING)
endif()
set(qjs_arm_vm_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/aarch64-vm")
set(qjs_arm_vm_core "${qjs_arm_vm_dir}/quickjs-aarch64.c")
set(qjs_arm_vm_assembly "${qjs_arm_vm_dir}/interpreter-aarch64-number-dataflow.S")
set(qjs_macos_arm64_cmp_asm "${qjs_arm_vm_dir}/macos-arm64-comparison-identity.S")
set(qjs_macos_arm64_array_own_asm "${qjs_arm_vm_dir}/macos-arm64-array-own.S")
set(qjs_macos_arm64_fwd_probe_asm "${qjs_arm_vm_dir}/macos-arm64-forwarding-probe.S")
set(qjs_macos_arm64_fwd_owned_asm "${qjs_arm_vm_dir}/macos-arm64-forwarding-owned.S")
set(qjs_macos_arm64_fwd_prep_asm "${qjs_arm_vm_dir}/macos-arm64-forwarding-prepared.S")
set(qjs_macos_arm64_bigint_asm "${qjs_arm_vm_dir}/macos-arm64-bigint-release.S")
set(qjs_macos_arm64_policy_c "${qjs_arm_vm_dir}/macos-arm64-interpreter-policy.c")
set(qjs_macos_arm64_scalar_policy_c "${qjs_arm_vm_dir}/macos-arm64-scalar-policy.c")
set(qjs_macos_arm64_tls_ic_c "${qjs_arm_vm_dir}/macos-arm64-tls-ic.c")

if(QJS_USE_PREGEN_ASM)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/Pregen.cmake")
    qjs_load_pregen_bundle("macos_arm64")
    add_custom_target(qjs-macos-arm64-vm-inputs)
    return()
endif()

file(
    GLOB_RECURSE
    qjs_macos_arm64_inputs
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/*.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/arm64/*.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/arm64/*.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/arm64/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/arm64/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/arm64/*.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/asm/arm64/*.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/asm/arm64/*.S")

add_custom_command(
    OUTPUT "${qjs_arm_vm_core}"
           "${qjs_arm_vm_assembly}"
           "${qjs_macos_arm64_cmp_asm}"
           "${qjs_macos_arm64_array_own_asm}"
           "${qjs_macos_arm64_fwd_probe_asm}"
           "${qjs_macos_arm64_fwd_owned_asm}"
           "${qjs_macos_arm64_fwd_prep_asm}"
           "${qjs_macos_arm64_bigint_asm}"
           "${qjs_macos_arm64_policy_c}"
           "${qjs_macos_arm64_scalar_policy_c}"
           "${qjs_macos_arm64_tls_ic_c}"
           "${qjs_arm_vm_dir}/quickjs-aarch64-call-leaves.c"
           "${qjs_arm_vm_dir}/quickjs-linux-atod.c"
           "${qjs_arm_vm_dir}/quickjs-linux-compiler-projection.c"
           "${qjs_arm_vm_dir}/quickjs-linux-virtual-arguments.c"
           "${qjs_arm_vm_dir}/VM.json"
           "${qjs_arm_vm_dir}/MACOS-ADAPT.json"
           "${qjs_arm_vm_dir}/interpreter-aarch64-values.h"
           "${qjs_arm_vm_dir}/interpreter-private-abi.h"
           "${qjs_arm_vm_dir}/interpreter-aarch64-dispatch-c.inc"
           "${qjs_arm_vm_dir}/interpreter-aarch64-complete-ops.inc"
           "${qjs_arm_vm_dir}/FAST-VM.json"
    # Headers included transitively by the generated translation units must all have a producer.
    BYPRODUCTS "${qjs_arm_vm_dir}/interpreter-aarch64-admission.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-array-own.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-c-entry.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-captured-readonly.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-comparisons.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-construct-dispatch.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-construct-host.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-constructors.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-forward.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-global-types.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-globals.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-json-scan-test.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-leaf-supplements.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-loop.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-own-types.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-own-wire.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-own.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-property-primitives.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-property-types.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-proto-types.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-proto.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-regexp.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-shared-host.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-shared.h"
               "${qjs_arm_vm_dir}/quickjs-aarch64-call-leaves-private.h"
               "${qjs_arm_vm_dir}/quickjs-interpreter-slow.h"
               "${qjs_arm_vm_dir}/quickjs-linux-arguments.h"
               "${qjs_arm_vm_dir}/quickjs-linux-arrays.h"
               "${qjs_arm_vm_dir}/quickjs-linux-bigint.h"
               "${qjs_arm_vm_dir}/quickjs-linux-builtin.h"
               "${qjs_arm_vm_dir}/quickjs-linux-c-workers.h"
               "${qjs_arm_vm_dir}/quickjs-linux-compiler-private.h"
               "${qjs_arm_vm_dir}/quickjs-linux-indexed.h"
               "${qjs_arm_vm_dir}/quickjs-linux-json.h"
               "${qjs_arm_vm_dir}/quickjs-linux-literals.h"
               "${qjs_arm_vm_dir}/quickjs-linux-null-proto.h"
               "${qjs_arm_vm_dir}/quickjs-linux-numeric.h"
               "${qjs_arm_vm_dir}/quickjs-linux-prepared-callback.h"
               "${qjs_arm_vm_dir}/quickjs-linux-regexp.h"
               "${qjs_arm_vm_dir}/quickjs-linux-strings.h"
               "${qjs_arm_vm_dir}/quickjs-linux-varargs.h"
               "${qjs_arm_vm_dir}/quickjs-linux-virtual-arguments-private.h"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/common/number-rounding.h"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-arguments.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-c-entry-fast.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-c-entry.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-call-leaves-fast.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-call-leaves.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-compat.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-forward.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-indexed.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-literals.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/arm64/linux/interpreter-varargs.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/call/core-spread-call.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/call/fast-for-of-next.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/call/interpreter-context-types.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/call/interpreter-retained-context.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/call/large-code-policy.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/internal/framework-fastpaths.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/internal/turbo-runtime.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/kernel/fast-array-from.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/kernel/fast-slow-ops.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/linux/interpreter-linux-builtin.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/linux/interpreter-linux-c-invoke.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/linux/interpreter-linux-shared-tls.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/linux/interpreter-virtual-arguments.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/property/fast-transition-resize.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/property/inline-properties.h"
               "${qjs_arm_vm_dir}/macos-inc/src/common/property/property-ic.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/property/string-key-lookup.inc"
               "${qjs_arm_vm_dir}/macos-inc/src/common/value/dtoa-fast.inc"
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/arm64/macos/prepare_macos_arm64.py" --source
        "${CMAKE_CURRENT_SOURCE_DIR}" --build "${CMAKE_CURRENT_BINARY_DIR}" --output
        "${qjs_arm_vm_dir}" --number-dataflow --linear-return --fast-vm
    DEPENDS ${qjs_macos_arm64_inputs}
            "${QJS_UPSTREAM_DIR}/quickjs.c"
            "${QJS_UPSTREAM_DIR}/quickjs.h"
            "${QJS_UPSTREAM_DIR}/quickjs-opcode.h"
            "${QJS_UPSTREAM_DIR}/quickjs-atom.h"
            "${CMAKE_CURRENT_BINARY_DIR}/generated/backports/BACKPORTS.json"
            "${CMAKE_BINARY_DIR}/compile_commands.json"
    COMMENT "Measure macOS ARM64 private ABI and generate native C/Mach-O sources"
    VERBATIM)
add_custom_target(qjs-macos-arm64-vm-inputs DEPENDS "${qjs_arm_vm_dir}/MACOS-ADAPT.json")
set_source_files_properties(
    "${qjs_arm_vm_core}"
    "${qjs_arm_vm_assembly}"
    "${qjs_macos_arm64_cmp_asm}"
    "${qjs_macos_arm64_array_own_asm}"
    "${qjs_macos_arm64_fwd_probe_asm}"
    "${qjs_macos_arm64_fwd_owned_asm}"
    "${qjs_macos_arm64_fwd_prep_asm}"
    "${qjs_macos_arm64_bigint_asm}"
    "${qjs_macos_arm64_policy_c}"
    "${qjs_macos_arm64_scalar_policy_c}"
    "${qjs_macos_arm64_tls_ic_c}"
    PROPERTIES GENERATED TRUE)
