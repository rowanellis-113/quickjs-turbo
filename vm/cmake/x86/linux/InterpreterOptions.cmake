# Linux source/ELF backend. The source-derived ABI is measured at build time;
# Windows compiler clones and COFF profiles are never admitted here.
# Host LTO/IPO is isolated locally on qjs/qjs-core via -fno-lto.
set(frame_unavailable "")
string(TOUPPER "${CMAKE_BUILD_TYPE}" _qjs_linux_build_type_upper)
set(_qjs_linux_active_c_flags "${CMAKE_C_FLAGS}")
if(_qjs_linux_build_type_upper AND DEFINED CMAKE_C_FLAGS_${_qjs_linux_build_type_upper})
    set(_qjs_linux_active_c_flags
        "${_qjs_linux_active_c_flags} ${CMAKE_C_FLAGS_${_qjs_linux_build_type_upper}}")
endif()
get_directory_property(_qjs_linux_dir_defs COMPILE_DEFINITIONS)
set(_qjs_linux_all_flags
    "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_DEBUG} ${CMAKE_C_FLAGS_RELEASE} ${CMAKE_C_FLAGS_RELWITHDEBINFO} ${CMAKE_C_FLAGS_MINSIZEREL} ${CMAKE_EXE_LINKER_FLAGS}"
)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(frame_unavailable "Linux native backend requires a Linux LP64 x86-64 target")
elseif(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_VERSION VERSION_LESS 12)
    set(frame_unavailable "Linux native backend currently requires GCC 12 or newer")
elseif((NOT QJS_USE_PREGEN_ASM AND NOT CMAKE_GENERATOR MATCHES "^(Ninja|Unix Makefiles)$")
       OR CMAKE_VERSION VERSION_LESS 3.20)
    set(frame_unavailable "Linux native backend requires CMake 3.20 and Ninja or Unix Makefiles")
elseif(_qjs_linux_active_c_flags MATCHES "(^|[ \t])-D(DUMP_LEAKS|ENABLE_DUMPS)(=|[ \t]|$)"
       OR "${_qjs_linux_dir_defs}" MATCHES "(^|;)(DUMP_LEAKS|ENABLE_DUMPS)(=|;|$)")
    set(frame_unavailable
        "LINUX_X86_64 requires an NDEBUG Release layout without DUMP_LEAKS/ENABLE_DUMPS (24-byte JSString ABI)"
    )
elseif(
    BUILD_SHARED_LIBS
    OR QJS_BUILD_CLI_STATIC
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR QJS_ENABLE_GC_STRESS
    OR ((QJS_ENABLE_ASAN OR QJS_ENABLE_UBSAN)
        AND NOT QJS_SANITIZE_NATIVE_VM
        AND NOT _qjs_san_native_ok))
    set(frame_unavailable
        "Linux shared-library, fully static CLI and non-opted-in sanitizer native profiles are not qualified yet"
    )
elseif(QJS_INTERP_FRAME_DIAGNOSTICS)
    set(frame_unavailable "Linux native diagnostic record profile is not implemented yet")
elseif(NOT QJS_ENABLE_TURBO_CORE_OVERLAY)
    set(frame_unavailable "Linux native backend requires the source-bound core overlay")
elseif(
    _qjs_linux_all_flags MATCHES "-mabi=|-mx32|-m32|-fpack-struct|-fshort-enums|FORCE_GC_AT_MALLOC"
    OR _qjs_linux_all_flags MATCHES "-fsanitize=([^ \t]*,)?(thread|memory|fuzzer)"
    OR (NOT _qjs_san_native_ok AND _qjs_linux_all_flags MATCHES "-fsanitize"))
    set(frame_unavailable
        "Linux native backend does not admit ABI-altering or sanitizer/fuzz compiler flags")
elseif(
    _qjs_linux_all_flags
    MATCHES
    "-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant"
)
    set(frame_unavailable
        "LINUX_X86_64 requires IEEE double arithmetic, signed zero and NaN semantics; unsafe floating-point flags are not qualified"
    )
endif()
foreach(required REGISTER_ABI INTERNAL_ENTRY)
    if(DEFINED QJS_INTERP_FRAME_${required} AND NOT QJS_INTERP_FRAME_${required})
        set(frame_unavailable
            "Linux native backend requires register ABI and internal entry; select PORTABLE to disable them"
        )
    endif()
endforeach()
option(QJS_INTERP_FRAME_GLOBAL_BINDING "Live global and lexical binding hints" ON)
foreach(unsupported TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    if(QJS_INTERP_FRAME_${unsupported})
        set(frame_unavailable
            "Win64-specific entry switches are not Linux configuration options. Use the integrated Linux profile and its component controls"
        )
    endif()
endforeach()
if(NOT frame_unavailable)
    include(CheckCSourceCompiles)
    unset(QJS_LINUX_NATIVE_TARGET CACHE)
    check_c_source_compiles(
        "#if !defined(__linux__) || !defined(__x86_64__) || !defined(__LP64__) || defined(_WIN32) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__\n#error Linux LP64 little-endian x86-64 required\n#endif\n_Static_assert(sizeof(long)==8 && sizeof(void*)==8,\"LP64\");\nint main(void){return 0;}"
        QJS_LINUX_NATIVE_TARGET)
    if(NOT QJS_LINUX_NATIVE_TARGET)
        set(frame_unavailable "Compiler target failed the Linux x86-64 LP64 capability probe")
    else()
        get_property(_qjs_linux_is_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
        if(_qjs_linux_is_multi)
            if(CMAKE_CONFIGURATION_TYPES)
                set(_qjs_linux_ndebug_configs ${CMAKE_CONFIGURATION_TYPES})
            else()
                set(_qjs_linux_ndebug_configs "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
            endif()
        elseif(CMAKE_BUILD_TYPE)
            set(_qjs_linux_ndebug_configs "${CMAKE_BUILD_TYPE}")
        else()
            set(_qjs_linux_ndebug_configs "__QJS_DEFAULT__")
        endif()
        include("${CMAKE_CURRENT_LIST_DIR}/../../common/NdebugProbe.cmake")
        qjs_probe_effective_ndebug(
            _qjs_linux_ndebug_ok
            _qjs_linux_failed_cfg
            _qjs_linux_opaque_dep
            "qjs-linux-x86-ndebug"
            0
            "${_qjs_linux_ndebug_configs}"
            "${_qjs_linux_is_multi}")
        if(_qjs_linux_opaque_dep)
            if(NOT frame_requested STREQUAL "LINUX_X86_64")
                set(frame_unavailable
                    "LINUX_X86_64 AUTO cannot verify NDEBUG ABI across opaque private dependency '${_qjs_linux_opaque_dep}' at configure time; pass -DQJS_FRAME_BACKEND=LINUX_X86_64 to defer ABI verification to target compilation"
                )
            endif()
        elseif(NOT _qjs_linux_ndebug_ok)
            set(frame_unavailable
                "LINUX_X86_64 requires NDEBUG (24-byte JSString ABI); configuration '${_qjs_linux_failed_cfg}' compiles without NDEBUG (40-byte JSString)"
            )
        endif()
    endif()
    if(NOT frame_unavailable)
        if(QJS_USE_PREGEN_ASM)
            if(NOT EXISTS "${QJS_PREGEN_DIR}/linux_x86_64/PREGEN-MANIFEST.json")
                set(frame_unavailable
                    "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/linux_x86_64/PREGEN-MANIFEST.json"
                )
            endif()
        else()
            find_package(Python3 3.10 QUIET COMPONENTS Interpreter)
            if(NOT Python3_Interpreter_FOUND)
                set(frame_unavailable "Linux native generation requires Python 3.10 or newer")
            endif()
            find_program(QJS_LINUX_READELF NAMES readelf)
            find_program(QJS_LINUX_OBJDUMP NAMES objdump)
            foreach(qjs_linux_tool IN ITEMS readelf objdump)
                string(TOUPPER "${qjs_linux_tool}" qjs_linux_tool_key)
                set(qjs_linux_tool_variable "QJS_LINUX_${qjs_linux_tool_key}")
                if(NOT ${qjs_linux_tool_variable}
                   OR NOT EXISTS "${${qjs_linux_tool_variable}}"
                   OR IS_DIRECTORY "${${qjs_linux_tool_variable}}")
                    set(frame_unavailable
                        "Linux native validation requires an existing GNU ${qjs_linux_tool}. Check ${qjs_linux_tool_variable}"
                    )
                    break()
                endif()
                execute_process(
                    COMMAND "${${qjs_linux_tool_variable}}" --version
                    RESULT_VARIABLE qjs_linux_tool_result
                    OUTPUT_VARIABLE qjs_linux_tool_version
                    ERROR_QUIET
                    TIMEOUT 10)
                if(NOT qjs_linux_tool_result EQUAL 0 OR NOT qjs_linux_tool_version MATCHES
                                                        "^GNU ${qjs_linux_tool}[ (]")
                    set(frame_unavailable
                        "Linux native validation requires GNU ${qjs_linux_tool}. ${qjs_linux_tool_variable} failed its version probe"
                    )
                    break()
                endif()
            endforeach()
        endif()
    endif()
endif()
set(QJS_ENABLE_INTERP_FRAME OFF)
set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
if(frame_unavailable)
    if(frame_requested STREQUAL "LINUX_X86_64")
        message(
            FATAL_ERROR
                "QJS_FRAME_BACKEND=LINUX_X86_64: ${frame_unavailable}. Use PORTABLE or AUTO for fallback."
        )
    endif()
    message(STATUS "QuickJS frame AUTO fallback: ${frame_unavailable}")
else()
    set(QJS_ENABLE_INTERP_FRAME ON)
    set(QJS_FRAME_BACKEND_EFFECTIVE LINUX_X86_64)
    set(CMAKE_EXPORT_COMPILE_COMMANDS
        ON
        CACHE BOOL "" FORCE)
endif()
foreach(option DIAGNOSTICS TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    set(QJS_INTERP_FRAME_${option} OFF)
endforeach()
if(NOT QJS_ENABLE_INTERP_FRAME)
    set(QJS_INTERP_FRAME_GLOBAL_BINDING OFF)
endif()
set(QJS_INTERP_FRAME_REGISTER_ABI ${QJS_ENABLE_INTERP_FRAME})
set(QJS_INTERP_FRAME_INTERNAL_ENTRY ${QJS_ENABLE_INTERP_FRAME})
message(
    STATUS "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
file(
    WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
    "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\",\"qualification\":\"See docs/architecture/x86/linux/LINUX-PORT.md for the current qualification scope\"}\n"
)

if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64")
    set(QJS_BACKPORT_PORTABLE_REGEXP_REQUIRED ON)
    set(QJS_FRAME_STRING_POOL_NATIVE ON)
endif()
