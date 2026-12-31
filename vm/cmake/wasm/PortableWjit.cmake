# WebAssembly 32-bit PORTABLE + adaptive WASM-JIT (L1+L2) core generation rules.
set(qjs_wasm_portable_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/wasm32-portable-wjit")
set(qjs_wasm_portable_core "${qjs_wasm_portable_dir}/quickjs-wasm32-portable.c")
set(qjs_wasm_compile_flags -mbulk-memory -mmultivalue -mnontrapping-fptoint -msign-ext)
if(QJS_WASM_SIMD128)
    list(APPEND qjs_wasm_compile_flags -msimd128)
endif()

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(qjs_wasm_portable_bp_args
    "${Python3_EXECUTABLE}"
    -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/backports/backport-core.py"
    --source-root
    "${CMAKE_CURRENT_SOURCE_DIR}"
    --build-root
    "${CMAKE_CURRENT_BINARY_DIR}")
if(QJS_BACKPORT_PORTABLE_REGEXP OR QJS_BACKPORT_PORTABLE_REGEXP_REQUIRED)
    list(APPEND qjs_wasm_portable_bp_args --portable-regexp)
endif()
if(QJS_BACKPORT_MAP_POINTER_HASH)
    list(APPEND qjs_wasm_portable_bp_args --map-pointer-hash)
endif()
if(QJS_PROPERTY_IC)
    list(APPEND qjs_wasm_portable_bp_args --property-ic)
endif()
if(QJS_TURBO_COROUTINE_SEGMENTS)
    list(APPEND qjs_wasm_portable_bp_args --coroutine-segments)
endif()
if(QJS_HYBRID_GC)
    list(APPEND qjs_wasm_portable_bp_args --hybrid-gc)
endif()
if(QJS_DEBUGGER)
    list(APPEND qjs_wasm_portable_bp_args --debugger)
endif()
if(QJS_REALM_ISOLATION)
    list(APPEND qjs_wasm_portable_bp_args --realm-isolation)
endif()

get_property(qjs_wasm_portable_bp_ready GLOBAL PROPERTY QJS_DECLARED_BACKPORTS_READY)
if(NOT qjs_wasm_portable_bp_ready)
    execute_process(
        COMMAND ${qjs_wasm_portable_bp_args} --generate-only
        RESULT_VARIABLE qjs_wasm_portable_bp_rc
        OUTPUT_VARIABLE qjs_wasm_portable_bp_out
        ERROR_VARIABLE qjs_wasm_portable_bp_err)
    if(NOT qjs_wasm_portable_bp_rc EQUAL 0)
        message(
            FATAL_ERROR
                "WASM32 PORTABLE+WJIT failed to prepare backported core:\n${qjs_wasm_portable_bp_out}\n${qjs_wasm_portable_bp_err}"
        )
    endif()
    set_property(GLOBAL PROPERTY QJS_DECLARED_BACKPORTS_READY TRUE)
endif()

set(qjs_wasm_portable_gen_args
    --source
    "${CMAKE_CURRENT_SOURCE_DIR}"
    --build
    "${CMAKE_CURRENT_BINARY_DIR}"
    --output
    "${qjs_wasm_portable_dir}"
    --portable-wjit)
string(TOUPPER "${CMAKE_BUILD_TYPE}" _qjs_wasm_p_bt_upper)
if(_qjs_wasm_p_bt_upper STREQUAL "DEBUG")
    list(APPEND qjs_wasm_portable_gen_args --debug-build)
endif()

add_custom_command(
    OUTPUT "${qjs_wasm_portable_core}" "${qjs_wasm_portable_dir}/WASM-PORTABLE-WJIT.json"
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/wasm/prepare_wasm32.py"
            ${qjs_wasm_portable_gen_args}
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/wasm/prepare_wasm32.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wasm32-runtime.inc"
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
    COMMENT "Generate WASM32 PORTABLE + WJIT interpreter core"
    VERBATIM)
add_custom_target(qjs-wasm32-portable-wjit-inputs
                  DEPENDS "${qjs_wasm_portable_dir}/WASM-PORTABLE-WJIT.json")
set_source_files_properties("${qjs_wasm_portable_core}" PROPERTIES GENERATED TRUE)
