# Native Android x86-64 (x86_64, NDK Clang + Bionic ELF64) VM generation.
enable_language(ASM)
set(qjs_android_x86_native_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/android-x86-native")
set(qjs_android_x86_abi_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/android-x86-abi")
set(qjs_android_x86_core "${qjs_android_x86_native_dir}/quickjs-linux-foundation.c")
set(qjs_android_x86_numeric "${qjs_android_x86_native_dir}/quickjs-linux-atod.c")
set(qjs_android_x86_virtual_arguments
    "${qjs_android_x86_native_dir}/quickjs-linux-virtual-arguments.c")
set(qjs_android_x86_projection "${qjs_android_x86_native_dir}/quickjs-linux-compiler-projection.c")
set(qjs_android_x86_int_expr "${qjs_android_x86_native_dir}/quickjs-android-integer-expression.c")
set(qjs_android_x86_vm "${qjs_android_x86_native_dir}/quickjs-linux-vm.S")
set(qjs_android_x86_bridges "${qjs_android_x86_native_dir}/quickjs-linux-bridges.S")
set(qjs_android_x86_entry "${qjs_android_x86_native_dir}/quickjs-linux-entry.S")
list(APPEND qjs_defines "QJS_UNIFIED_TLS_HEADER=\"src/x86/android/android-x86-tls.h\"")

# Cap LLVM's pre-RA early tail duplication of shared indirectbr dispatch blocks in
# JS_LegacyCallInternal / JS_CVMResumeInternal so RAGreedy avoids stack-to-stack spill copies.
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
    include(CheckCSourceCompiles)
    set(_qjs_saved_req_flags "${CMAKE_REQUIRED_FLAGS}")
    set(_qjs_saved_try_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(CMAKE_REQUIRED_FLAGS
        "-mllvm -tail-dup-indirect-size=4 -mllvm -tail-dup-placement-threshold=8")
    check_c_source_compiles("int main(void){return 0;}" QJS_ANDROID_X86_CLANG_TAIL_DUP_FLAGS)
    set(CMAKE_REQUIRED_FLAGS "${_qjs_saved_req_flags}")
    if(_qjs_saved_try_type)
        set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_qjs_saved_try_type}")
    else()
        unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
    endif()
    if(QJS_ANDROID_X86_CLANG_TAIL_DUP_FLAGS)
        set_source_files_properties(
            "${qjs_android_x86_core}"
            PROPERTIES COMPILE_OPTIONS
                       "-mllvm;-tail-dup-indirect-size=4;-mllvm;-tail-dup-placement-threshold=8")
    endif()
endif()

if(QJS_PROPERTY_IC)
    set(QJS_OWN_BYTECODE_RECEIPT_FILE "${qjs_android_x86_native_dir}/PROPERTIES.json")
endif()
if(QJS_USE_PREGEN_ASM)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/Pregen.cmake")
    qjs_load_pregen_bundle("android_x86_64")
    return()
endif()

set(qjs_android_x86_global_outputs)
set(qjs_android_x86_generation_options)
if(QJS_INTERP_FRAME_GLOBAL_BINDING)
    list(APPEND qjs_android_x86_global_outputs "${qjs_android_x86_native_dir}/GLOBAL-BINDINGS.json"
         "${qjs_android_x86_native_dir}/GLOBAL-BINDINGS-VM.json"
         "${qjs_android_x86_native_dir}/quickjs-linux-global-bindings.h")
else()
    list(APPEND qjs_android_x86_generation_options --disable-global-bindings)
endif()
if(QJS_FRAME_EXPERIMENTAL_COMPARE)
    list(APPEND qjs_android_x86_generation_options --numeric-compare)
endif()
file(
    GLOB_RECURSE
    qjs_android_x86_generator_inputs
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/*.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/x86/*.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/*.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/*.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/*.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/*.json")
file(GLOB qjs_android_x86_assembly_inputs CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/asm/x86/linux/*.inc")
add_custom_command(
    OUTPUT "${qjs_android_x86_virtual_arguments}"
           "${qjs_android_x86_core}"
           "${qjs_android_x86_vm}"
           "${qjs_android_x86_bridges}"
           "${qjs_android_x86_entry}"
           "${qjs_android_x86_numeric}"
           "${qjs_android_x86_projection}"
           "${qjs_android_x86_int_expr}"
           "${qjs_android_x86_native_dir}/ANDROID-ADAPT.json"
           "${qjs_android_x86_native_dir}/VM.json"
           "${qjs_android_x86_native_dir}/quickjs-interpreter-slow.h"
           "${qjs_android_x86_abi_dir}/interpreter-private-abi.h"
           "${qjs_android_x86_abi_dir}/layout.json"
    BYPRODUCTS "${qjs_android_x86_native_dir}/BRIDGES.json"
               "${qjs_android_x86_abi_dir}/interpreter-private-abi-values.h"
               "${qjs_android_x86_native_dir}/PREPARE.json"
               "${qjs_android_x86_native_dir}/SLOW-HOST.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-loop.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-admission.h"
               "${qjs_android_x86_native_dir}/ADMISSION.json"
               "${qjs_android_x86_native_dir}/NULL-PROTO.json"
               "${qjs_android_x86_native_dir}/NULL-PROTO-VM.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-null-proto.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-c-workers.h"
               "${qjs_android_x86_native_dir}/C-WORKERS.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-prepared-callback.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-json.h"
               "${qjs_android_x86_native_dir}/JSON-WORKERS.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-strings.h"
               "${qjs_android_x86_native_dir}/STRING-WORKERS.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-arrays.h"
               "${qjs_android_x86_native_dir}/ARRAY-WORKERS.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-builtin.h"
               "${qjs_android_x86_native_dir}/BUILTIN-WORKERS.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-regexp.h"
               "${qjs_android_x86_native_dir}/REGEXP-WORKERS.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-captured-proof.h"
               "${qjs_android_x86_native_dir}/JS-CALLS.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-set-name.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-forward.h"
               "${qjs_android_x86_native_dir}/FORWARDING.json"
               "${qjs_android_x86_native_dir}/ENTRIES.json"
               "${qjs_android_x86_native_dir}/VM-LEAVES.json"
               "${qjs_android_x86_native_dir}/CONSTRUCT.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-construct.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-construct-dispatch.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-construct-host.h"
               "${qjs_android_x86_native_dir}/PUBLICATION.json"
               "${qjs_android_x86_native_dir}/ARGUMENTS.json"
               "${qjs_android_x86_native_dir}/ARGUMENTS-VM.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-arguments.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-virtual-arguments-private.h"
               "${qjs_android_x86_native_dir}/VIRTUAL-ARGUMENTS.json"
               "${qjs_android_x86_native_dir}/ITERATORS.json"
               "${qjs_android_x86_native_dir}/ITERATORS-VM.json"
               "${qjs_android_x86_native_dir}/VARARGS.json"
               "${qjs_android_x86_native_dir}/VARARGS-VM.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-varargs.h"
               "${qjs_android_x86_native_dir}/LITERALS.json"
               "${qjs_android_x86_native_dir}/LITERALS-VM.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-literals.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-indexed.h"
               "${qjs_android_x86_native_dir}/INDEXED.json"
               "${qjs_android_x86_native_dir}/INDEXED-VM.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-properties.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-property-wire.h"
               "${qjs_android_x86_native_dir}/PROPERTIES.json"
               "${qjs_android_x86_native_dir}/PROPERTIES-VM.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-comparisons.h"
               "${qjs_android_x86_native_dir}/COMPARISONS.json"
               "${qjs_android_x86_native_dir}/COMPARISONS-VM.json"
               "${qjs_android_x86_native_dir}/NUMERIC.json"
               "${qjs_android_x86_native_dir}/NUMERIC-VM.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-numeric.h"
               "${qjs_android_x86_native_dir}/quickjs-linux-bigint.h"
               "${qjs_android_x86_native_dir}/COMPILER-PROJECTION.json"
               "${qjs_android_x86_native_dir}/quickjs-linux-compiler-private.h"
               ${qjs_android_x86_global_outputs}
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/x86/android/prepare_android_x86_64.py" --source
        "${CMAKE_CURRENT_SOURCE_DIR}" --build "${CMAKE_CURRENT_BINARY_DIR}"
        ${qjs_android_x86_generation_options}
    DEPENDS ${qjs_android_x86_generator_inputs}
            ${qjs_android_x86_assembly_inputs}
            "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/linux/integer-expression.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/asm/x86/win64/common/array_own.S"
            "${CMAKE_CURRENT_SOURCE_DIR}/asm/x86/win64/mingw64/mingw-string_index_entry.S"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/common/value/instanceof.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/win64/mingw64/mingw-arguments.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/win64/mingw64/mingw-argument-constructor.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/win64/mingw64/mingw-apply-forward.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/win64/mingw64/mingw-ordinary_literal.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/asm/x86/win64/mingw64/mingw-ordinary_literal_entry.S"
            "${CMAKE_CURRENT_SOURCE_DIR}/asm/x86/win64/mingw64/mingw-arguments_entry.S"
            "${CMAKE_CURRENT_SOURCE_DIR}/asm/x86/win64/mingw64/mingw-arguments_access.S"
            "${CMAKE_CURRENT_SOURCE_DIR}/asm/x86/win64/mingw64/mingw-arguments_forward.S"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/paths.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/talaria/vm-bridge/patch_native_zf.py"
            "${QJS_UPSTREAM_DIR}/quickjs.c"
            "${QJS_UPSTREAM_DIR}/quickjs.h"
            "${QJS_UPSTREAM_DIR}/quickjs-opcode.h"
            "${QJS_UPSTREAM_DIR}/quickjs-atom.h"
            "${CMAKE_CURRENT_BINARY_DIR}/generated/backports/BACKPORTS.json"
            "${CMAKE_BINARY_DIR}/compile_commands.json"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    COMMENT "Measure Android x86-64 private ABI and generate native C/ELF64 sources"
    VERBATIM)
set_source_files_properties(
    "${qjs_android_x86_virtual_arguments}"
    "${qjs_android_x86_core}"
    "${qjs_android_x86_vm}"
    "${qjs_android_x86_bridges}"
    "${qjs_android_x86_entry}"
    "${qjs_android_x86_numeric}"
    "${qjs_android_x86_projection}"
    "${qjs_android_x86_int_expr}"
    PROPERTIES GENERATED TRUE)
