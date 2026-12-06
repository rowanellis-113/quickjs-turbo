# WebAssembly 32-bit Hot-Core Split-Loop VM backend options (WASI & Emscripten).
# AUTO activates on 32-bit wasm32 WASI/Emscripten Clang builds and falls back
# cleanly to PORTABLE on 64-bit wasm64, shared libs, sanitizers, or when
# QJS_WASM_TAILCALL=OFF; explicit WASM32_TURBO fails fast unless explicitly
# downgraded via QJS_WASM_TAILCALL=OFF.
option(QJS_WASM_TAILCALL
       "Enable WASM32_TURBO interpreter backend (set OFF to downgrade cleanly to PORTABLE)" ON)
set(frame_unavailable "")
set(frame_downgraded_portable FALSE)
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
elseif(
    BUILD_SHARED_LIBS
    OR QJS_ENABLE_ASAN
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR QJS_ENABLE_UBSAN
    OR QJS_ENABLE_GC_STRESS
    OR QJS_INTERP_FRAME_DIAGNOSTICS
    OR NOT QJS_BACKPORT_CONTEXT_OOM)
    set(frame_unavailable
        "WASM32_TURBO requires static qjs, source overlays, no sanitizers, GC stress, or old VM diagnostics"
    )
elseif(_qjs_wasm_all_flags MATCHES "-fsanitize")
    set(frame_unavailable "WASM32_TURBO does not admit sanitizer flags")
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
    if(NOT QJS_USE_PREGEN_ASM)
        find_package(Python3 3.10 QUIET COMPONENTS Interpreter)
        if(NOT Python3_Interpreter_FOUND)
            set(frame_unavailable "WASM32_TURBO generation requires Python 3.10 or newer")
        endif()
    elseif(NOT EXISTS "${QJS_PREGEN_DIR}/wasm32_turbo/PREGEN-MANIFEST.json")
        set(frame_unavailable
            "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/wasm32_turbo/PREGEN-MANIFEST.json")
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
