# WebAssembly 32-bit Hot-Core Split-Loop VM backend options (WASI & Emscripten).
# AUTO activates on 32-bit wasm32 WASI/Emscripten Clang builds and falls back
# cleanly to PORTABLE on 64-bit wasm64, shared libs, sanitizers, or when
# QJS_WASM_TAILCALL=OFF; explicit WASM32_TURBO fails fast unless explicitly
# downgraded via QJS_WASM_TAILCALL=OFF.
option(QJS_WASM_TAILCALL
       "Enable WASM32_TURBO interpreter backend (set OFF to downgrade cleanly to PORTABLE)" ON)
set(frame_unavailable "")
set(frame_downgraded_portable FALSE)
get_property(_qjs_wasm_is_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
string(TOUPPER "${CMAKE_BUILD_TYPE}" _qjs_wasm_build_type_upper)
set(_qjs_wasm_active_c_flags "${CMAKE_C_FLAGS}")
if(_qjs_wasm_build_type_upper AND DEFINED CMAKE_C_FLAGS_${_qjs_wasm_build_type_upper})
    set(_qjs_wasm_active_c_flags
        "${_qjs_wasm_active_c_flags} ${CMAKE_C_FLAGS_${_qjs_wasm_build_type_upper}}")
endif()
get_directory_property(_qjs_wasm_dir_defs COMPILE_DEFINITIONS)
set(_qjs_wasm_all_flags
    "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_DEBUG} ${CMAKE_C_FLAGS_RELEASE} ${CMAKE_C_FLAGS_RELWITHDEBINFO} ${CMAKE_C_FLAGS_MINSIZEREL} ${CMAKE_EXE_LINKER_FLAGS}"
)

if(NOT QJS_WASM_TAILCALL)
    set(frame_unavailable "QJS_WASM_TAILCALL=OFF: downgraded WASM32_TURBO to PORTABLE")
    set(frame_downgraded_portable TRUE)
elseif(
    NOT (EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "WASI")
    OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4
    OR NOT CMAKE_C_COMPILER_ID MATCHES "Clang"
    OR CMAKE_VERSION VERSION_LESS 3.20)
    set(frame_unavailable
        "WASM32_TURBO requires a 32-bit WASI or Emscripten Clang target (wasm32) and CMake 3.20+")
elseif(_qjs_wasm_is_multi AND NOT QJS_USE_PREGEN_ASM)
    set(frame_unavailable
        "WASM32_TURBO source generation requires a single-config generator or QJS_USE_PREGEN_ASM=ON with matching configurations"
    )
elseif(QJS_USE_PREGEN_ASM AND NOT EXISTS "${QJS_PREGEN_DIR}/wasm32_turbo/PREGEN-MANIFEST.json")
    set(frame_unavailable
        "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/wasm32_turbo/PREGEN-MANIFEST.json")
elseif(
    BUILD_SHARED_LIBS
    OR QJS_ENABLE_ASAN
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR QJS_ENABLE_GC_STRESS
    OR QJS_INTERP_FRAME_DIAGNOSTICS
    OR NOT QJS_ENABLE_TURBO_CORE_OVERLAY)
    set(frame_unavailable
        "WASM32_TURBO requires static qjs, source overlays, no ASan/MSan/TSan, GC stress, or old VM diagnostics"
    )
elseif(_qjs_wasm_all_flags MATCHES "-fsanitize")
    set(frame_unavailable "WASM32_TURBO does not admit sanitizer flags")
elseif(
    _qjs_wasm_all_flags
    MATCHES
    "-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant|-ffp-model=(fast|aggressive)|-ffp-contract=fast|-fapprox-func|-fno-honor-nans|-fno-honor-infinities|-menable-no-nans|-menable-no-infs|-menable-unsafe-fp-math|-mreassociate"
)
    set(frame_unavailable
        "WASM32_TURBO requires IEEE double arithmetic, signed zero and NaN semantics; unsafe floating-point flags are not qualified"
    )
endif()

if(NOT frame_unavailable)
    include(CheckCSourceCompiles)
    unset(QJS_WASM32_TURBO_TARGET CACHE)
    check_c_source_compiles(
        "#if !defined(__wasm32__)
#error wasm32 required
#endif
int main(void) { return 0; }"
        QJS_WASM32_TURBO_TARGET)
    if(NOT QJS_WASM32_TURBO_TARGET)
        set(frame_unavailable "WASM32_TURBO requires a 32-bit __wasm32__ Clang target")
    endif()
    if(NOT frame_unavailable)
        include("${CMAKE_CURRENT_LIST_DIR}/../common/NdebugProbe.cmake")
        if(QJS_USE_PREGEN_ASM)
            qjs_peek_pregen_expect_debug(_qjs_wasm_expect_debug
                                         "${QJS_PREGEN_DIR}/wasm32_turbo/PREGEN-MANIFEST.json" 4)
        elseif(_qjs_wasm_build_type_upper STREQUAL "DEBUG")
            set(_qjs_wasm_expect_debug 1)
        else()
            set(_qjs_wasm_expect_debug 0)
        endif()
        if(_qjs_wasm_expect_debug EQUAL 0
           AND (_qjs_wasm_active_c_flags MATCHES "(^|[ \t])-D(DUMP_LEAKS|ENABLE_DUMPS)(=|[ \t]|$)"
                OR "${_qjs_wasm_dir_defs}" MATCHES "(^|;)(DUMP_LEAKS|ENABLE_DUMPS)(=|;|$)"))
            set(frame_unavailable
                "WASM32_TURBO requires an NDEBUG Release layout without DUMP_LEAKS/ENABLE_DUMPS (16-byte JSString ABI)"
            )
        else()
            if(_qjs_wasm_is_multi)
                if(CMAKE_CONFIGURATION_TYPES)
                    set(_qjs_wasm_ndebug_configs ${CMAKE_CONFIGURATION_TYPES})
                else()
                    set(_qjs_wasm_ndebug_configs "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
                endif()
            elseif(CMAKE_BUILD_TYPE)
                set(_qjs_wasm_ndebug_configs "${CMAKE_BUILD_TYPE}")
            else()
                set(_qjs_wasm_ndebug_configs "__QJS_DEFAULT__")
            endif()
            qjs_probe_effective_ndebug(
                _qjs_wasm_ndebug_ok
                _qjs_wasm_failed_cfg
                _qjs_wasm_opaque_dep
                "qjs-wasm32-ndebug"
                "${_qjs_wasm_expect_debug}"
                "${_qjs_wasm_ndebug_configs}"
                "${_qjs_wasm_is_multi}")
            if(_qjs_wasm_opaque_dep)
                if(NOT frame_requested STREQUAL "WASM32_TURBO")
                    set(frame_unavailable
                        "WASM32_TURBO AUTO cannot verify NDEBUG ABI across opaque private dependency '${_qjs_wasm_opaque_dep}' at configure time; pass -DQJS_FRAME_BACKEND=WASM32_TURBO to defer ABI verification to target compilation"
                    )
                endif()
            elseif(NOT _qjs_wasm_ndebug_ok)
                if(_qjs_wasm_expect_debug EQUAL 1)
                    set(frame_unavailable
                        "WASM32_TURBO Debug layout requires NDEBUG undefined (24-byte JSString ABI); configuration '${_qjs_wasm_failed_cfg}' defines NDEBUG (16-byte JSString)"
                    )
                else()
                    set(frame_unavailable
                        "WASM32_TURBO requires NDEBUG (16-byte JSString ABI); configuration '${_qjs_wasm_failed_cfg}' compiles without NDEBUG (24-byte JSString)"
                    )
                endif()
            endif()
        endif()
    endif()
    if(NOT frame_unavailable AND NOT QJS_USE_PREGEN_ASM)
        find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
        if(NOT Python3_Interpreter_FOUND)
            set(frame_unavailable "WASM32_TURBO generation requires Python 3.9 or newer")
        endif()
    endif()
endif()

set(QJS_ENABLE_INTERP_FRAME OFF)
set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
if(frame_unavailable)
    if(frame_requested STREQUAL "WASM32_TURBO" AND NOT frame_downgraded_portable)
        message(
            FATAL_ERROR
                "QJS_FRAME_BACKEND=WASM32_TURBO: ${frame_unavailable}. Use PORTABLE, AUTO, or -DQJS_WASM_TAILCALL=OFF for fallback."
        )
    endif()
    message(STATUS "QuickJS frame PORTABLE downgrade/fallback: ${frame_unavailable}")
else()
    set(QJS_ENABLE_INTERP_FRAME ON)
    set(QJS_FRAME_BACKEND_EFFECTIVE WASM32_TURBO)
endif()

option(QJS_WASM_SIMD128 "Enable WebAssembly SIMD128 (-msimd128) optimizations for WASM32_TURBO" ON)
set(QJS_INTERP_FRAME_REGISTER_ABI ${QJS_ENABLE_INTERP_FRAME})
set(QJS_INTERP_FRAME_INTERNAL_ENTRY ${QJS_ENABLE_INTERP_FRAME})
foreach(feature TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY GLOBAL_BINDING)
    set(QJS_INTERP_FRAME_${feature} OFF)
endforeach()

message(
    STATUS "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
file(
    WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
    "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\",\"wasm_target\":\"${CMAKE_SYSTEM_NAME}\"}\n"
)
