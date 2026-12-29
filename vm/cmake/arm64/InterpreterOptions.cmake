# Linux AArch64 (glibc and musl) native backend options.
# AUTO falls back safely to PORTABLE on unsupported toolchains or sanitizers;
# explicit LINUX_AARCH64 fails fast.
set(frame_unavailable "")
string(TOUPPER "${CMAKE_BUILD_TYPE}" _qjs_arm64_build_type_upper)
set(_qjs_arm64_active_c_flags "${CMAKE_C_FLAGS}")
if(_qjs_arm64_build_type_upper AND DEFINED CMAKE_C_FLAGS_${_qjs_arm64_build_type_upper})
    set(_qjs_arm64_active_c_flags
        "${_qjs_arm64_active_c_flags} ${CMAKE_C_FLAGS_${_qjs_arm64_build_type_upper}}")
endif()
get_directory_property(_qjs_arm64_dir_defs COMPILE_DEFINITIONS)
set(_qjs_arm64_all_flags
    "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_DEBUG} ${CMAKE_C_FLAGS_RELEASE} ${CMAKE_C_FLAGS_RELWITHDEBINFO} ${CMAKE_C_FLAGS_MINSIZEREL} ${CMAKE_EXE_LINKER_FLAGS}"
)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"
   OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR NOT CMAKE_C_COMPILER_ID STREQUAL "GNU"
   OR CMAKE_C_COMPILER_VERSION VERSION_LESS 12
   OR (NOT QJS_USE_PREGEN_ASM AND NOT CMAKE_GENERATOR STREQUAL "Ninja")
   OR CMAKE_VERSION VERSION_LESS 3.20)
    set(frame_unavailable "LINUX_AARCH64 requires Linux LP64, GCC 13+, CMake 3.20+ and Ninja")
elseif(_qjs_arm64_active_c_flags MATCHES "(^|[ \t])-D(DUMP_LEAKS|ENABLE_DUMPS)(=|[ \t]|$)"
       OR "${_qjs_arm64_dir_defs}" MATCHES "(^|;)(DUMP_LEAKS|ENABLE_DUMPS)(=|;|$)")
    set(frame_unavailable
        "LINUX_AARCH64 requires an NDEBUG Release layout without DUMP_LEAKS/ENABLE_DUMPS (24-byte JSString ABI)"
    )
elseif(
    BUILD_SHARED_LIBS
    OR QJS_BUILD_CLI_STATIC
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR ((QJS_ENABLE_ASAN OR QJS_ENABLE_UBSAN)
        AND NOT QJS_SANITIZE_NATIVE_VM
        AND NOT _qjs_san_native_ok)
    OR QJS_INTERP_FRAME_DIAGNOSTICS
    OR NOT QJS_ENABLE_TURBO_CORE_OVERLAY)
    set(frame_unavailable
        "LINUX_AARCH64 currently requires static qjs, source overlays, no unqualified sanitizers or old VM diagnostics"
    )
elseif(
    _qjs_arm64_all_flags MATCHES "-mabi=|-fpack-struct|-fshort-enums"
    OR _qjs_arm64_all_flags MATCHES "-fsanitize=([^ \t]*,)?(thread|memory|fuzzer)"
    OR (NOT _qjs_san_native_ok AND _qjs_arm64_all_flags MATCHES "-fsanitize"))
    set(frame_unavailable "LINUX_AARCH64 does not admit ABI-altering or sanitizer/fuzz flags")
elseif(
    _qjs_arm64_all_flags
    MATCHES
    "-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant"
)
    set(frame_unavailable
        "LINUX_AARCH64 requires IEEE double arithmetic, signed zero and NaN semantics; unsafe floating-point flags are not qualified"
    )
endif()
foreach(required REGISTER_ABI INTERNAL_ENTRY)
    if(DEFINED QJS_INTERP_FRAME_${required} AND NOT QJS_INTERP_FRAME_${required})
        set(frame_unavailable
            "LINUX_AARCH64 requires register ABI and internal entry; select PORTABLE to disable them"
        )
    endif()
endforeach()
foreach(unsupported TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    if(QJS_INTERP_FRAME_${unsupported})
        set(frame_unavailable
            "LINUX_AARCH64 has not implemented ${unsupported}; omit this option for the experimental tier"
        )
    endif()
endforeach()
if(NOT frame_unavailable)
    include(CheckCSourceCompiles)
    unset(QJS_AARCH64_VM_TARGET CACHE)
    check_c_source_compiles(
        "#if !defined(__aarch64__) || !defined(__linux__) || !defined(__LP64__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__\n#error Linux AArch64 LE LP64 required\n#endif\nint main(void){return 0;}"
        QJS_AARCH64_VM_TARGET)
    if(NOT QJS_AARCH64_VM_TARGET)
        set(frame_unavailable "LINUX_AARCH64 requires an actual AArch64 LE LP64 compiler")
    elseif(DEFINED QJS_AARCH64_NUMBER_DATAFLOW AND NOT QJS_AARCH64_NUMBER_DATAFLOW)
        unset(QJS_AARCH64_NO_BTI CACHE)
        check_c_source_compiles(
            "#if defined(__ARM_FEATURE_BTI_DEFAULT) && __ARM_FEATURE_BTI_DEFAULT\n#error BTI requires QJS_AARCH64_NUMBER_DATAFLOW=ON\n#endif\nint main(void){return 0;}"
            QJS_AARCH64_NO_BTI)
        if(NOT QJS_AARCH64_NO_BTI)
            set(frame_unavailable
                "LINUX_AARCH64 with BTI enabled requires QJS_AARCH64_NUMBER_DATAFLOW=ON")
        endif()
    endif()
    if(NOT frame_unavailable)
        get_property(_qjs_arm64_is_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
        if(_qjs_arm64_is_multi)
            if(CMAKE_CONFIGURATION_TYPES)
                set(_qjs_arm64_ndebug_configs ${CMAKE_CONFIGURATION_TYPES})
            else()
                set(_qjs_arm64_ndebug_configs "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
            endif()
        elseif(CMAKE_BUILD_TYPE)
            set(_qjs_arm64_ndebug_configs "${CMAKE_BUILD_TYPE}")
        else()
            set(_qjs_arm64_ndebug_configs "__QJS_DEFAULT__")
        endif()
        include("${CMAKE_CURRENT_LIST_DIR}/../common/NdebugProbe.cmake")
        qjs_probe_effective_ndebug(
            _qjs_arm64_ndebug_ok
            _qjs_arm64_failed_cfg
            _qjs_arm64_opaque_dep
            "qjs-linux-arm64-ndebug"
            0
            "${_qjs_arm64_ndebug_configs}"
            "${_qjs_arm64_is_multi}")
        if(_qjs_arm64_opaque_dep)
            if(NOT frame_requested STREQUAL "LINUX_AARCH64")
                set(frame_unavailable
                    "LINUX_AARCH64 AUTO cannot verify NDEBUG ABI across opaque private dependency '${_qjs_arm64_opaque_dep}' at configure time; pass -DQJS_FRAME_BACKEND=LINUX_AARCH64 to defer ABI verification to target compilation"
                )
            endif()
        elseif(NOT _qjs_arm64_ndebug_ok)
            set(frame_unavailable
                "LINUX_AARCH64 requires NDEBUG (24-byte JSString ABI); configuration '${_qjs_arm64_failed_cfg}' compiles without NDEBUG (40-byte JSString)"
            )
        endif()
    endif()
    if(NOT frame_unavailable)
        if(NOT QJS_USE_PREGEN_ASM)
            find_package(Python3 3.10 QUIET COMPONENTS Interpreter)
            if(NOT Python3_Interpreter_FOUND)
                set(frame_unavailable
                    "LINUX_AARCH64 native generation requires Python 3.10 or newer")
            endif()
        elseif(NOT EXISTS "${QJS_PREGEN_DIR}/linux_aarch64/PREGEN-MANIFEST.json")
            set(frame_unavailable
                "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/linux_aarch64/PREGEN-MANIFEST.json"
            )
        endif()
    endif()
endif()
set(QJS_ENABLE_INTERP_FRAME OFF)
set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
if(frame_unavailable)
    if(frame_requested STREQUAL "LINUX_AARCH64")
        message(
            FATAL_ERROR
                "QJS_FRAME_BACKEND=LINUX_AARCH64: ${frame_unavailable}. Use PORTABLE or AUTO for fallback."
        )
    endif()
    message(STATUS "QuickJS frame AUTO fallback: ${frame_unavailable}")
else()
    set(CMAKE_EXPORT_COMPILE_COMMANDS
        ON
        CACHE BOOL "" FORCE)
    set(QJS_ENABLE_INTERP_FRAME ON)
    set(QJS_FRAME_BACKEND_EFFECTIVE LINUX_AARCH64)
endif()
set(QJS_INTERP_FRAME_REGISTER_ABI ${QJS_ENABLE_INTERP_FRAME})
set(QJS_INTERP_FRAME_INTERNAL_ENTRY ${QJS_ENABLE_INTERP_FRAME})
foreach(feature TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    set(QJS_INTERP_FRAME_${feature} OFF)
endforeach()
include("${CMAKE_CURRENT_LIST_DIR}/FeatureOptions.cmake")
if(NOT QJS_ENABLE_INTERP_FRAME)
    set(QJS_INTERP_FRAME_GLOBAL_BINDING OFF)
endif()
message(
    STATUS "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
file(
    WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
    "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\",\"qualification\":\"build receipt only; source-bound acceptance in docs/architecture/arm64/LINUX-AARCH64-RELEASE.md\"}\n"
)
set(QJS_BACKPORT_PORTABLE_REGEXP_REQUIRED ON)
