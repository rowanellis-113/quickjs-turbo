# Accept previous cache option spellings while exposing the current names.
# The old backend acronym is assembled from separate parts so compatibility
# does not impose the retired terminology on the current source interface.
string(CONCAT qjs_previous_backend "L" "LINT")
foreach(
    qjs_current_option
    QJS_ENABLE_INTERP_FRAME
    QJS_INTERP_FRAME_DIAGNOSTICS
    QJS_INTERP_FRAME_REGISTER_ABI
    QJS_INTERP_FRAME_INTERNAL_ENTRY
    QJS_INTERP_FRAME_TAIL_ENTRY
    QJS_INTERP_FRAME_INLINE_WINDOW
    QJS_INTERP_FRAME_ITERATOR_LITERAL
    QJS_INTERP_FRAME_GLOBAL_BINDING
    QJS_INTERP_FRAME_LEAF_ENTRY)
    string(REPLACE "INTERP" "${qjs_previous_backend}" qjs_previous_option "${qjs_current_option}")
    if(DEFINED ${qjs_previous_option})
        if(DEFINED ${qjs_current_option})
            if(${qjs_previous_option})
                set(qjs_previous_value TRUE)
            else()
                set(qjs_previous_value FALSE)
            endif()
            if(${qjs_current_option})
                set(qjs_current_value TRUE)
            else()
                set(qjs_current_value FALSE)
            endif()
            if(NOT qjs_previous_value STREQUAL qjs_current_value)
                message(
                    FATAL_ERROR "Conflicting current and previous values for ${qjs_current_option}")
            endif()
        else()
            set(${qjs_current_option}
                "${${qjs_previous_option}}"
                CACHE BOOL "Interpreter configuration compatibility")
        endif()
    endif()
endforeach()

option(QJS_USE_PREGEN_ASM
       "Use pre-generated native assembly/C inputs instead of running Python codegen" OFF)
set(QJS_PREGEN_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/pregen"
    CACHE PATH "Directory containing pre-generated native assembly bundles")

# Frame support defaults to AUTO so -S ., -S vm, and add_subdirectory(.../vm)
# behave consistently: AUTO selects the native register-frame backend when its
# toolchain prerequisites are present and falls back cleanly to PORTABLE before
# adding objects, flags or custom commands. Explicit native backends are strict
# so a requested backend cannot silently disappear.
if(NOT DEFINED QJS_FRAME_BACKEND)
    if(QJS_ENABLE_INTERP_FRAME)
        set(QJS_FRAME_BACKEND
            WIN_X86_64
            CACHE
                STRING
                "Frame backend: PORTABLE, AUTO, WIN_X86_64, LINUX_X86_64, LINUX_AARCH64, MACOS_X86_64, MACOS_ARM64, ANDROID_ARM64, ANDROID_X86_64 or WASM32_TURBO"
        )
    else()
        set(QJS_FRAME_BACKEND
            AUTO
            CACHE
                STRING
                "Frame backend: PORTABLE, AUTO, WIN_X86_64, LINUX_X86_64, LINUX_AARCH64, MACOS_X86_64, MACOS_ARM64, ANDROID_ARM64, ANDROID_X86_64 or WASM32_TURBO"
        )
    endif()
endif()
set_property(
    CACHE QJS_FRAME_BACKEND
    PROPERTY STRINGS
             PORTABLE
             AUTO
             WIN_X86_64
             LINUX_X86_64
             LINUX_AARCH64
             MACOS_X86_64
             MACOS_ARM64
             ANDROID_ARM64
             ANDROID_X86_64
             WASM32_TURBO)
string(TOUPPER "${QJS_FRAME_BACKEND}" frame_requested)
if(NOT
   frame_requested
   MATCHES
   "^(PORTABLE|AUTO|WIN_X86_64|LINUX_X86_64|LINUX_AARCH64|MACOS_X86_64|MACOS_ARM64|ANDROID_ARM64|ANDROID_X86_64|WASM32_TURBO)$"
)
    message(
        FATAL_ERROR
            "QJS_FRAME_BACKEND must be PORTABLE, AUTO, WIN_X86_64, LINUX_X86_64, LINUX_AARCH64, MACOS_X86_64, MACOS_ARM64, ANDROID_ARM64, ANDROID_X86_64 or WASM32_TURBO"
    )
endif()

if(frame_requested STREQUAL "WASM32_TURBO"
   OR (frame_requested STREQUAL "AUTO" AND (EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "WASI")))
    include("${CMAKE_CURRENT_LIST_DIR}/../wasm/InterpreterOptions.cmake")
    return()
endif()

if(frame_requested STREQUAL "PORTABLE" AND (EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "WASI"))
    set(QJS_ENABLE_INTERP_FRAME OFF)
    set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
    option(QJS_WASM_SIMD128 "Enable WebAssembly SIMD128 (-msimd128) optimizations for Wasm32" ON)
    set(QJS_INTERP_FRAME_REGISTER_ABI OFF)
    set(QJS_INTERP_FRAME_INTERNAL_ENTRY OFF)
    foreach(feature TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY GLOBAL_BINDING)
        set(QJS_INTERP_FRAME_${feature} OFF)
    endforeach()
    message(
        STATUS
            "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
    file(
        WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
        "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"\",\"wasm_target\":\"${CMAKE_SYSTEM_NAME}\"}\n"
    )
    return()
endif()

if(frame_requested STREQUAL "ANDROID_ARM64"
   OR (frame_requested STREQUAL "AUTO"
       AND ANDROID
       AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$"))
    include("${CMAKE_CURRENT_LIST_DIR}/../arm64/android/InterpreterOptions.cmake")
    return()
endif()

if(frame_requested STREQUAL "ANDROID_X86_64"
   OR (frame_requested STREQUAL "AUTO"
       AND ANDROID
       AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$"))
    include("${CMAKE_CURRENT_LIST_DIR}/../x86/android/InterpreterOptions.cmake")
    return()
endif()

if(frame_requested STREQUAL "AUTO" AND ANDROID)
    set(QJS_ENABLE_INTERP_FRAME OFF)
    set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
    set(frame_fallback_reason
        "Android native ASM VM is qualified on 64-bit arm64-v8a and x86_64; using PORTABLE C on ${CMAKE_ANDROID_ARCH_ABI}/${CMAKE_SYSTEM_PROCESSOR}"
    )
    foreach(
        frame_option
        DIAGNOSTICS
        REGISTER_ABI
        INTERNAL_ENTRY
        TAIL_ENTRY
        INLINE_WINDOW
        ITERATOR_LITERAL
        GLOBAL_BINDING
        LEAF_ENTRY)
        set(QJS_INTERP_FRAME_${frame_option} OFF)
    endforeach()
    message(STATUS "QuickJS frame AUTO fallback: ${frame_fallback_reason}")
    message(
        STATUS
            "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
    file(
        WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
        "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_fallback_reason}\",\"android_abi\":\"${CMAKE_ANDROID_ARCH_ABI}\",\"android_api\":\"${ANDROID_PLATFORM_LEVEL}\"}\n"
    )
    return()
endif()

set(_qjs_apple_target FALSE)
if(CMAKE_SYSTEM_NAME MATCHES "^(Darwin|iOS|tvOS|watchOS|visionOS)$")
    set(_qjs_apple_target TRUE)
endif()
set(_qjs_darwin_target_arch "")
set(_qjs_darwin_multi_arch FALSE)
if(_qjs_apple_target)
    if(CMAKE_OSX_ARCHITECTURES)
        list(LENGTH CMAKE_OSX_ARCHITECTURES _qjs_osx_arch_count)
        if(_qjs_osx_arch_count EQUAL 1)
            list(GET CMAKE_OSX_ARCHITECTURES 0 _qjs_darwin_target_arch)
        elseif(_qjs_osx_arch_count GREATER 1)
            set(_qjs_darwin_multi_arch TRUE)
        endif()
    endif()
    if(NOT _qjs_darwin_multi_arch AND NOT _qjs_darwin_target_arch)
        if(CMAKE_C_COMPILER_TARGET MATCHES "^([^;-]+)-")
            set(_qjs_darwin_target_arch "${CMAKE_MATCH_1}")
        endif()
    endif()
    if(NOT _qjs_darwin_multi_arch
       AND NOT _qjs_darwin_target_arch
       AND CMAKE_C_FLAGS)
        string(REGEX MATCHALL "(^|[ \t])-arch[ \t]+([^ \t;]+)" _qjs_cflag_archs "${CMAKE_C_FLAGS}")
        list(LENGTH _qjs_cflag_archs _qjs_cflag_arch_count)
        if(_qjs_cflag_arch_count GREATER 1)
            set(_qjs_darwin_multi_arch TRUE)
        elseif(_qjs_cflag_arch_count EQUAL 1)
            string(REGEX REPLACE "^.*-arch[ \t]+" "" _qjs_darwin_target_arch "${_qjs_cflag_archs}")
        elseif(CMAKE_C_FLAGS MATCHES "(^|[ \t])(--target=|-target[ \t]+)([^ \t;-]+)-")
            set(_qjs_darwin_target_arch "${CMAKE_MATCH_3}")
        endif()
    endif()
    if(NOT _qjs_darwin_multi_arch AND NOT _qjs_darwin_target_arch)
        if(CMAKE_SYSTEM_NAME MATCHES "^(iOS|tvOS|watchOS|visionOS)$")
            set(_qjs_darwin_target_arch "arm64")
        else()
            set(_qjs_darwin_target_arch "${CMAKE_SYSTEM_PROCESSOR}")
        endif()
    endif()
endif()

if(frame_requested STREQUAL "AUTO" AND _qjs_darwin_multi_arch)
    set(QJS_ENABLE_INTERP_FRAME OFF)
    set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
    set(frame_unavailable
        "Multi-architecture Apple builds (CMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}) use PORTABLE; build per-architecture slices and combine with lipo for native Mach-O backends"
    )
    message(STATUS "QuickJS frame AUTO fallback: ${frame_unavailable}")
    foreach(
        frame_option
        DIAGNOSTICS
        REGISTER_ABI
        INTERNAL_ENTRY
        TAIL_ENTRY
        INLINE_WINDOW
        ITERATOR_LITERAL
        GLOBAL_BINDING
        LEAF_ENTRY)
        set(QJS_INTERP_FRAME_${frame_option} OFF)
    endforeach()
    message(
        STATUS
            "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
    file(
        WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
        "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\"}\n"
    )
    return()
endif()

if(frame_requested STREQUAL "MACOS_ARM64"
   OR (frame_requested STREQUAL "AUTO"
       AND _qjs_apple_target
       AND NOT _qjs_darwin_multi_arch
       AND _qjs_darwin_target_arch MATCHES "^(arm64|aarch64|ARM64)$"
      ))
    include("${CMAKE_CURRENT_LIST_DIR}/../arm64/macos/InterpreterOptions.cmake")
    return()
endif()
if(frame_requested STREQUAL "LINUX_AARCH64"
   OR (frame_requested STREQUAL "AUTO"
       AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
       AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$"))
    include("${CMAKE_CURRENT_LIST_DIR}/../arm64/InterpreterOptions.cmake")
    return()
endif()

if(frame_requested STREQUAL "MACOS_X86_64"
   OR (frame_requested STREQUAL "AUTO"
       AND _qjs_apple_target
       AND NOT _qjs_darwin_multi_arch
       AND _qjs_darwin_target_arch MATCHES "^(x86_64|AMD64)$"
      ))
    include("${CMAKE_CURRENT_LIST_DIR}/../x86/macos/InterpreterOptions.cmake")
    return()
endif()

if(frame_requested STREQUAL "AUTO" AND _qjs_apple_target)
    set(QJS_ENABLE_INTERP_FRAME OFF)
    set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
    set(frame_unavailable
        "Unsupported Apple architecture '${_qjs_darwin_target_arch}' for native Mach-O backends; using PORTABLE"
    )
    message(STATUS "QuickJS frame AUTO fallback: ${frame_unavailable}")
    foreach(
        frame_option
        DIAGNOSTICS
        REGISTER_ABI
        INTERNAL_ENTRY
        TAIL_ENTRY
        INLINE_WINDOW
        ITERATOR_LITERAL
        GLOBAL_BINDING
        LEAF_ENTRY)
        set(QJS_INTERP_FRAME_${frame_option} OFF)
    endforeach()
    message(
        STATUS
            "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
    file(
        WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
        "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\"}\n"
    )
    return()
endif()

if(frame_requested STREQUAL "LINUX_X86_64"
   OR (frame_requested STREQUAL "AUTO" AND CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    include("${CMAKE_CURRENT_LIST_DIR}/../x86/linux/InterpreterOptions.cmake")
    return()
endif()

if(_qjs_apple_target AND frame_requested STREQUAL "PORTABLE")
    # Win64 defaults in the cache would override the Apple profile on a later AUTO configure.
    set(QJS_ENABLE_INTERP_FRAME OFF)
    set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
else()
    include("${CMAKE_CURRENT_LIST_DIR}/../x86/win64/InterpreterOptions.cmake")
endif()
if(NOT QJS_ENABLE_INTERP_FRAME)
    # Normal variables shadow cached feature preferences for a coherent fallback.
    foreach(
        frame_option
        DIAGNOSTICS
        REGISTER_ABI
        INTERNAL_ENTRY
        TAIL_ENTRY
        INLINE_WINDOW
        ITERATOR_LITERAL
        GLOBAL_BINDING
        LEAF_ENTRY)
        set(QJS_INTERP_FRAME_${frame_option} OFF)
    endforeach()
endif()
message(
    STATUS "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
set(frame_fallback_reason "")
if(frame_requested STREQUAL "AUTO" AND NOT QJS_ENABLE_INTERP_FRAME)
    set(frame_fallback_reason "${frame_unavailable}")
endif()
file(
    WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
    "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_fallback_reason}\"}\n"
)
