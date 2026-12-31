# Native Android ARM64 (arm64-v8a, NDK Clang + Bionic ELF64) VM generation.
enable_language(ASM)
option(QJS_AARCH64_NUMBER_DATAFLOW "Opcode-owned value flow and native number operators" ON)
option(QJS_AARCH64_LINEAR_RETURN "Opcode-owned single-pass ordinary return cleanup" ON)
if(NOT QJS_AARCH64_NUMBER_DATAFLOW
   OR NOT QJS_AARCH64_LINEAR_RETURN
   OR NOT QJS_AARCH64_FAST_VM)
    message(
        FATAL_ERROR
            "ANDROID_ARM64 requires QJS_AARCH64_NUMBER_DATAFLOW, QJS_AARCH64_LINEAR_RETURN and QJS_AARCH64_FAST_VM"
    )
endif()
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
if(QJS_INTERP_FRAME_COMPILER_PROJECTION AND QJS_ENABLE_TURBO_CORE_OVERLAY)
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
list(APPEND qjs_defines "QJS_UNIFIED_TLS_HEADER=\"android-arm64-tls-ic.h\"")

set(qjs_arm_vm_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/aarch64-vm")
set(qjs_arm_vm_core "${qjs_arm_vm_dir}/quickjs-aarch64.c")
set(qjs_arm_vm_assembly "${qjs_arm_vm_dir}/interpreter-aarch64-number-dataflow.S")
set(qjs_android_arm64_policy_c "${qjs_arm_vm_dir}/android-arm64-interpreter-policy.c")
set(qjs_android_arm64_scalar_policy_c "${qjs_arm_vm_dir}/android-arm64-scalar-policy.c")
set(qjs_android_arm64_tls_ic_c "${qjs_arm_vm_dir}/android-arm64-tls-ic.c")
set(QJS_OWN_BYTECODE_RECEIPT_FILE "${qjs_arm_vm_dir}/PROPERTY-HINTS.json")

if(QJS_USE_PREGEN_ASM)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/Pregen.cmake")
    qjs_load_pregen_bundle("android_arm64")
    add_custom_target(qjs-android-arm64-vm-inputs)
    set_source_files_properties(
        "${qjs_arm_vm_core}" "${qjs_arm_vm_assembly}" "${qjs_android_arm64_policy_c}"
        "${qjs_android_arm64_scalar_policy_c}" "${qjs_android_arm64_tls_ic_c}" PROPERTIES GENERATED
                                                                                          TRUE)
    return()
endif()

file(
    GLOB_RECURSE
    qjs_android_arm64_inputs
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
list(FILTER qjs_android_arm64_inputs EXCLUDE REGEX "/src/common/jit/.*\\.(inc|h|c)$")
list(APPEND qjs_android_arm64_inputs "${CMAKE_CURRENT_SOURCE_DIR}/src/common/jit/tjit_arena.h")

add_custom_command(
    OUTPUT "${qjs_arm_vm_core}"
           "${qjs_arm_vm_assembly}"
           "${qjs_android_arm64_policy_c}"
           "${qjs_android_arm64_scalar_policy_c}"
           "${qjs_android_arm64_tls_ic_c}"
           "${qjs_arm_vm_dir}/quickjs-aarch64-call-leaves.c"
           "${qjs_arm_vm_dir}/quickjs-linux-atod.c"
           "${qjs_arm_vm_dir}/quickjs-linux-compiler-projection.c"
           "${qjs_arm_vm_dir}/quickjs-linux-virtual-arguments.c"
           "${qjs_arm_vm_dir}/VM.json"
           "${qjs_arm_vm_dir}/ANDROID-ADAPT.json"
           "${qjs_arm_vm_dir}/FAST-VM.json"
           "${qjs_arm_vm_dir}/PROPERTY-HINTS.json"
           "${qjs_arm_vm_dir}/interpreter-aarch64-values.h"
           "${qjs_arm_vm_dir}/interpreter-private-abi.h"
           "${qjs_arm_vm_dir}/interpreter-aarch64-dispatch.inc"
           "${qjs_arm_vm_dir}/interpreter-aarch64-dispatch-c.inc"
           "${qjs_arm_vm_dir}/interpreter-aarch64-complete-ops.inc"
           "${qjs_arm_vm_dir}/interpreter-aarch64-publication.inc"
           "${qjs_arm_vm_dir}/interpreter-aarch64-publication-tables.inc"
           "${qjs_arm_vm_dir}/interpreter-aarch64-publication-proxies.inc"
           "${qjs_arm_vm_dir}/interpreter-aarch64-leaf-bridge.inc"
    BYPRODUCTS "${qjs_arm_vm_dir}/android-arm64-tls-ic.h"
               "${qjs_arm_vm_dir}/interpreter-aarch64-admission.h"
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
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/arm64/android/prepare_android_arm64.py" --source
        "${CMAKE_CURRENT_SOURCE_DIR}" --build "${CMAKE_CURRENT_BINARY_DIR}" --output
        "${qjs_arm_vm_dir}" --compiler "${CMAKE_C_COMPILER}"
    DEPENDS ${qjs_android_arm64_inputs}
            "${QJS_UPSTREAM_DIR}/quickjs.c"
            "${QJS_UPSTREAM_DIR}/quickjs.h"
            "${QJS_UPSTREAM_DIR}/quickjs-opcode.h"
            "${QJS_UPSTREAM_DIR}/quickjs-atom.h"
            "${CMAKE_CURRENT_BINARY_DIR}/generated/backports/BACKPORTS.json"
            "${CMAKE_BINARY_DIR}/compile_commands.json"
    COMMENT "Measure Android ARM64 private ABI and generate native ELF64 VM sources"
    VERBATIM)
add_custom_target(qjs-android-arm64-vm-inputs DEPENDS "${qjs_arm_vm_dir}/ANDROID-ADAPT.json")
set_source_files_properties(
    "${qjs_arm_vm_core}" "${qjs_arm_vm_assembly}" "${qjs_android_arm64_policy_c}"
    "${qjs_android_arm64_scalar_policy_c}" "${qjs_android_arm64_tls_ic_c}" PROPERTIES GENERATED
                                                                                      TRUE)
