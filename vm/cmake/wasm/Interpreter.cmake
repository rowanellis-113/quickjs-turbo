# WebAssembly 32-bit Hot-Core Split-Loop VM code generation and build rules.
set(qjs_wasm_vm_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/wasm32-vm")
set(qjs_wasm_core "${qjs_wasm_vm_dir}/quickjs-wasm32.c")
set(QJS_BACKEND_RECEIPT_FILE "${qjs_wasm_vm_dir}/WASM-VM.json")

set(qjs_wasm_compile_flags -mbulk-memory -mmultivalue -mnontrapping-fptoint -msign-ext)
if(QJS_WASM_SIMD128)
    list(APPEND qjs_wasm_compile_flags -msimd128)
endif()

if(QJS_USE_PREGEN_ASM)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/Pregen.cmake")
    qjs_load_pregen_bundle("wasm32_turbo")
    add_custom_target(qjs-wasm32-vm-inputs)
    set_source_files_properties("${qjs_wasm_core}" PROPERTIES GENERATED TRUE)
    return()
endif()

# Prepare overlaid generated/backports/quickjs.c before generating quickjs-wasm32.c.
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(qjs_wasm_backport_args
    "${Python3_EXECUTABLE}"
    -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/backports/backport-core.py"
    --source-root
    "${CMAKE_CURRENT_SOURCE_DIR}"
    --build-root
    "${CMAKE_CURRENT_BINARY_DIR}")
if(QJS_BACKPORT_PORTABLE_REGEXP OR QJS_BACKPORT_PORTABLE_REGEXP_REQUIRED)
    list(APPEND qjs_wasm_backport_args --portable-regexp)
endif()
if(QJS_BACKPORT_MAP_POINTER_HASH)
    list(APPEND qjs_wasm_backport_args --map-pointer-hash)
endif()
if(QJS_PROPERTY_IC)
    list(APPEND qjs_wasm_backport_args --property-ic)
endif()
if(QJS_TURBO_COROUTINE_SEGMENTS)
    list(APPEND qjs_wasm_backport_args --coroutine-segments)
endif()
if(QJS_HYBRID_GC)
    list(APPEND qjs_wasm_backport_args --hybrid-gc)
endif()
if(QJS_DEBUGGER)
    list(APPEND qjs_wasm_backport_args --debugger)
endif()
if(QJS_REALM_ISOLATION)
    list(APPEND qjs_wasm_backport_args --realm-isolation)
endif()

get_property(qjs_wasm_bp_ready GLOBAL PROPERTY QJS_DECLARED_BACKPORTS_READY)
if(NOT qjs_wasm_bp_ready)
    execute_process(
        COMMAND ${qjs_wasm_backport_args} --generate-only
        RESULT_VARIABLE qjs_wasm_bp_rc
        OUTPUT_VARIABLE qjs_wasm_bp_out
        ERROR_VARIABLE qjs_wasm_bp_err)
    if(NOT qjs_wasm_bp_rc EQUAL 0)
        message(
            FATAL_ERROR
                "WASM32_TURBO failed to prepare backported core:\n${qjs_wasm_bp_out}\n${qjs_wasm_bp_err}"
        )
    endif()
    set_property(GLOBAL PROPERTY QJS_DECLARED_BACKPORTS_READY TRUE)
endif()

set(qjs_wasm_gen_args --source "${CMAKE_CURRENT_SOURCE_DIR}" --build "${CMAKE_CURRENT_BINARY_DIR}"
                      --output "${qjs_wasm_vm_dir}")
string(TOUPPER "${CMAKE_BUILD_TYPE}" _qjs_wasm_bt_upper)
if(_qjs_wasm_bt_upper STREQUAL "DEBUG")
    list(APPEND qjs_wasm_gen_args --debug-build)
endif()

add_custom_command(
    OUTPUT "${qjs_wasm_core}" "${qjs_wasm_vm_dir}/interpreter-private-abi.h"
           "${qjs_wasm_vm_dir}/layout.json" "${qjs_wasm_vm_dir}/WASM-VM.json"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/wasm/prepare_wasm32.py"
            ${qjs_wasm_gen_args}
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/wasm/prepare_wasm32.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wasm32-runtime.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wasm32-hot-ops.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wasi-jit-bridge.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wjit-ir.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/common/jit/tjit_bc_analysis.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wjit-lifecycle.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wjit-c-helpers.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wjit-frontend-ir.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wjit-interp-l1.inc"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wjit-wasm-emit.inc"
            "${QJS_UPSTREAM_DIR}/quickjs-opcode.h"
            "${CMAKE_CURRENT_BINARY_DIR}/generated/backports/quickjs.c"
            "${CMAKE_CURRENT_BINARY_DIR}/generated/backports/BACKPORTS.json"
    COMMENT "Generate WASM32_TURBO Hot-Core Split-Loop interpreter core"
    VERBATIM)
add_custom_target(qjs-wasm32-vm-inputs DEPENDS "${qjs_wasm_vm_dir}/WASM-VM.json")
set_source_files_properties("${qjs_wasm_core}" PROPERTIES GENERATED TRUE)
