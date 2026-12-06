# macOS x86-64 (Darwin/Mach-O) SysV backend. The source-derived ABI is measured
# at build time from Apple Clang / Clang; Windows compiler clones and COFF
# profiles are never admitted here. Host LTO/IPO is isolated locally via -fno-lto.
set(frame_unavailable "")
set(_qjs_macos_all_flags
    "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_DEBUG} ${CMAKE_C_FLAGS_RELEASE} ${CMAKE_C_FLAGS_RELWITHDEBINFO} ${CMAKE_C_FLAGS_MINSIZEREL} ${CMAKE_EXE_LINKER_FLAGS}"
)
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|iOS|tvOS|visionOS)$" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(frame_unavailable "macOS x86-64 native backend requires an Apple LP64 x86-64 target")
elseif(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
    set(frame_unavailable "macOS x86-64 native backend requires AppleClang or Clang")
elseif((NOT QJS_USE_PREGEN_ASM AND NOT CMAKE_GENERATOR STREQUAL "Ninja") OR CMAKE_VERSION
                                                                            VERSION_LESS 3.20)
    set(frame_unavailable "macOS x86-64 native backend requires CMake 3.20 and Ninja")
elseif(
    BUILD_SHARED_LIBS
    OR QJS_BUILD_CLI_STATIC
    OR QJS_ENABLE_ASAN
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR QJS_ENABLE_UBSAN)
    set(frame_unavailable
        "macOS shared-library, fully static CLI and sanitizer native profiles are not qualified yet"
    )
elseif(QJS_INTERP_FRAME_DIAGNOSTICS)
    set(frame_unavailable "macOS native diagnostic record profile is not implemented yet")
elseif(NOT QJS_BACKPORT_CONTEXT_OOM)
    set(frame_unavailable "macOS native backend requires the source-bound core overlay")
elseif(_qjs_macos_all_flags MATCHES "-mabi=|-mx32|-m32|-fpack-struct|-fshort-enums|-fsanitize")
    set(frame_unavailable
        "macOS native backend does not admit ABI-altering or sanitizer/fuzz flags")
endif()
foreach(required REGISTER_ABI INTERNAL_ENTRY)
    if(DEFINED QJS_INTERP_FRAME_${required} AND NOT QJS_INTERP_FRAME_${required})
        set(frame_unavailable
            "macOS native backend requires register ABI and internal entry; select PORTABLE to disable them"
        )
    endif()
endforeach()
option(QJS_INTERP_FRAME_GLOBAL_BINDING "Live global and lexical binding hints" ON)
foreach(unsupported TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    if(QJS_INTERP_FRAME_${unsupported})
        set(frame_unavailable
            "Win64-specific entry switches are not macOS configuration options. Use the integrated macOS profile and its component controls"
        )
    endif()
endforeach()
if(NOT frame_unavailable)
    include(CheckCSourceCompiles)
    unset(QJS_MACOS_NATIVE_TARGET CACHE)
    set(_qjs_saved_try_compile_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    endif()
    check_c_source_compiles(
        "#if !defined(__APPLE__) || !defined(__x86_64__) || !defined(__LP64__) || defined(_WIN32) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__\n#error Apple LP64 little-endian x86-64 required\n#endif\n_Static_assert(sizeof(long)==8 && sizeof(void*)==8,\"LP64\");\nint main(void){return 0;}"
        QJS_MACOS_NATIVE_TARGET)
    if(_qjs_saved_try_compile_type)
        set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_qjs_saved_try_compile_type}")
    else()
        unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
    endif()
    if(NOT QJS_MACOS_NATIVE_TARGET)
        set(frame_unavailable "Compiler target failed the macOS x86-64 LP64 capability probe")
    else()
        # MACOS_X86_64 native kernels require NDEBUG (24-byte JSString layout) in
        # both source and pregen builds. Probe actual per-configuration NDEBUG so
        # default Debug builds fall back cleanly under AUTO (and fail fast under
        # explicit MACOS_X86_64), while compatible Debug + -DNDEBUG builds succeed.
        get_property(_qjs_macos_x86_is_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
        if(_qjs_macos_x86_is_multi)
            if(CMAKE_CONFIGURATION_TYPES)
                set(_qjs_macos_x86_configs ${CMAKE_CONFIGURATION_TYPES})
            else()
                set(_qjs_macos_x86_configs "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
            endif()
        elseif(CMAKE_BUILD_TYPE)
            set(_qjs_macos_x86_configs "${CMAKE_BUILD_TYPE}")
        else()
            set(_qjs_macos_x86_configs "__QJS_DEFAULT__")
        endif()

        get_directory_property(_qjs_macos_x86_raw_opts COMPILE_OPTIONS)
        get_directory_property(_qjs_macos_x86_defs COMPILE_DEFINITIONS)
        if(NOT "${_qjs_macos_x86_raw_opts};${_qjs_macos_x86_defs}" MATCHES [[\$<TARGET_]])
            set(_qjs_macos_x86_opts "")
            set(_qjs_skip_next FALSE)
            foreach(_item IN LISTS _qjs_macos_x86_raw_opts)
                if(_qjs_skip_next)
                    set(_qjs_skip_next FALSE)
                    continue()
                endif()
                if(_item STREQUAL "-include" OR _item STREQUAL "-imacros")
                    set(_qjs_skip_next TRUE)
                    continue()
                elseif(_item MATCHES "^-(include|imacros)")
                    continue()
                elseif(_item MATCHES "^SHELL:(.*)$")
                    separate_arguments(_shell_args UNIX_COMMAND "${CMAKE_MATCH_1}")
                    set(_shell_kept "")
                    set(_shell_skip FALSE)
                    foreach(_tok IN LISTS _shell_args)
                        if(_shell_skip)
                            set(_shell_skip FALSE)
                            continue()
                        endif()
                        if(_tok STREQUAL "-include" OR _tok STREQUAL "-imacros")
                            set(_shell_skip TRUE)
                            continue()
                        elseif(_tok MATCHES "^-(include|imacros)")
                            continue()
                        endif()
                        list(APPEND _shell_kept "${_tok}")
                    endforeach()
                    if(_shell_kept)
                        list(APPEND _qjs_macos_x86_opts ${_shell_kept})
                    endif()
                else()
                    list(APPEND _qjs_macos_x86_opts "${_item}")
                endif()
            endforeach()

            set(_qjs_x86_probe_root "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-macos-x86-abi")
            set(_qjs_x86_probe_src "${_qjs_x86_probe_root}/src")
            file(MAKE_DIRECTORY "${_qjs_x86_probe_src}")
            set(_qjs_x86_inputs "${_qjs_x86_probe_root}/inputs.cmake")
            set(_qjs_x86_inputs_body "")
            foreach(_pair "QJS_PROBE_OPTIONS:_qjs_macos_x86_opts"
                          "QJS_PROBE_DEFINITIONS:_qjs_macos_x86_defs")
                string(REPLACE ":" ";" _parts "${_pair}")
                list(GET _parts 0 _dst)
                list(GET _parts 1 _src)
                string(APPEND _qjs_x86_inputs_body "set(${_dst}")
                foreach(_item IN LISTS ${_src})
                    string(REPLACE "\\" "\\\\" _escaped "${_item}")
                    string(REPLACE "\"" "\\\"" _escaped "${_escaped}")
                    string(REPLACE "\$" "\\\$" _escaped "${_escaped}")
                    string(REPLACE ";" "\\;" _escaped "${_escaped}")
                    string(APPEND _qjs_x86_inputs_body " \"${_escaped}\"")
                endforeach()
                string(APPEND _qjs_x86_inputs_body ")\n")
            endforeach()
            file(WRITE "${_qjs_x86_inputs}" "${_qjs_x86_inputs_body}")
            file(
                WRITE "${_qjs_x86_probe_src}/CMakeLists.txt"
                "cmake_minimum_required(VERSION 3.20)\n"
                "project(qjs_macos_x86_abi LANGUAGES C)\n"
                "include(\"\${QJS_PROBE_INPUTS}\")\n"
                "add_library(qjs_macos_x86_abi STATIC abi.c)\n"
                "if(QJS_PROBE_OPTIONS)\n"
                "    target_compile_options(qjs_macos_x86_abi PRIVATE \${QJS_PROBE_OPTIONS})\n"
                "endif()\n"
                "if(QJS_PROBE_DEFINITIONS)\n"
                "    target_compile_definitions(qjs_macos_x86_abi PRIVATE \${QJS_PROBE_DEFINITIONS})\n"
                "endif()\n")
            file(
                WRITE "${_qjs_x86_probe_src}/abi.c"
                "#ifndef NDEBUG\n"
                "#error MACOS_X86_64 requires NDEBUG (24-byte JSString layout)\n" "#endif\n"
                "typedef int qjs_macos_x86_abi_ok;\n")

            set(_qjs_x86_c_flags "${CMAKE_C_FLAGS}")
            if(_qjs_x86_c_flags MATCHES "(^|[ \t])(-include|-imacros)")
                separate_arguments(_c_toks UNIX_COMMAND "${_qjs_x86_c_flags}")
                set(_c_kept "")
                set(_c_skip FALSE)
                foreach(_tok IN LISTS _c_toks)
                    if(_c_skip)
                        set(_c_skip FALSE)
                        continue()
                    endif()
                    if(_tok STREQUAL "-include" OR _tok STREQUAL "-imacros")
                        set(_c_skip TRUE)
                        continue()
                    elseif(_tok MATCHES "^-(include|imacros)")
                        continue()
                    endif()
                    list(APPEND _c_kept "${_tok}")
                endforeach()
                list(JOIN _c_kept " " _qjs_x86_c_flags)
            endif()

            cmake_policy(PUSH)
            if(POLICY CMP0137)
                cmake_policy(SET CMP0137 NEW)
            endif()
            foreach(_cfg IN LISTS _qjs_macos_x86_configs)
                if(NOT _qjs_macos_x86_is_multi AND _cfg STREQUAL "__QJS_DEFAULT__")
                    set(_cfg_arg "")
                    set(_cfg_label "<default>")
                    set(_upper "")
                    set(_dir_slug "default")
                else()
                    set(_cfg_arg "${_cfg}")
                    set(_cfg_label "${_cfg}")
                    string(TOUPPER "${_cfg}" _upper)
                    set(_dir_slug "${_cfg}")
                endif()
                set(CMAKE_TRY_COMPILE_CONFIGURATION "${_cfg_arg}")
                set(_cmake_flags
                    "-DCMAKE_TRY_COMPILE_TARGET_TYPE:STRING=STATIC_LIBRARY"
                    "-DCMAKE_SYSTEM_NAME:STRING=${CMAKE_SYSTEM_NAME}"
                    "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
                    "-DCMAKE_C_COMPILER_TARGET:STRING=${CMAKE_C_COMPILER_TARGET}"
                    "-DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}"
                    "-DCMAKE_OSX_SYSROOT:STRING=${CMAKE_OSX_SYSROOT}"
                    "-DCMAKE_OSX_DEPLOYMENT_TARGET:STRING=${CMAKE_OSX_DEPLOYMENT_TARGET}"
                    "-DCMAKE_C_FLAGS:STRING=${_qjs_x86_c_flags}"
                    "-DQJS_PROBE_INPUTS:FILEPATH=${_qjs_x86_inputs}")
                if(_qjs_macos_x86_is_multi)
                    list(APPEND _cmake_flags "-DCMAKE_CONFIGURATION_TYPES:STRING=${_cfg_arg}")
                else()
                    list(APPEND _cmake_flags "-DCMAKE_BUILD_TYPE:STRING=${_cfg_arg}")
                endif()
                if(_upper)
                    set(_cfg_c_flags "${CMAKE_C_FLAGS_${_upper}}")
                    if(_cfg_c_flags MATCHES "(^|[ \t])(-include|-imacros)")
                        separate_arguments(_cf_toks UNIX_COMMAND "${_cfg_c_flags}")
                        set(_cf_kept "")
                        set(_cf_skip FALSE)
                        foreach(_tok IN LISTS _cf_toks)
                            if(_cf_skip)
                                set(_cf_skip FALSE)
                                continue()
                            endif()
                            if(_tok STREQUAL "-include" OR _tok STREQUAL "-imacros")
                                set(_cf_skip TRUE)
                                continue()
                            elseif(_tok MATCHES "^-(include|imacros)")
                                continue()
                            endif()
                            list(APPEND _cf_kept "${_tok}")
                        endforeach()
                        list(JOIN _cf_kept " " _cfg_c_flags)
                    endif()
                    list(APPEND _cmake_flags "-DCMAKE_C_FLAGS_${_upper}:STRING=${_cfg_c_flags}")
                endif()
                unset(QJS_MACOS_X86_ABI_OK CACHE)
                try_compile(
                    QJS_MACOS_X86_ABI_OK "${_qjs_x86_probe_root}/bld-${_dir_slug}"
                    "${_qjs_x86_probe_src}" qjs_macos_x86_abi qjs_macos_x86_abi
                    CMAKE_FLAGS ${_cmake_flags})
                if(NOT QJS_MACOS_X86_ABI_OK)
                    set(frame_unavailable
                        "MACOS_X86_64 requires NDEBUG (24-byte JSString layout); configuration '${_cfg_label}' compiles without NDEBUG (40-byte JSString)"
                    )
                    break()
                endif()
            endforeach()
            cmake_policy(POP)
        endif()
    endif()
    if(NOT frame_unavailable AND QJS_USE_PREGEN_ASM)
        if(NOT EXISTS "${QJS_PREGEN_DIR}/macos_x86_64/PREGEN-MANIFEST.json")
            set(frame_unavailable
                "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/macos_x86_64/PREGEN-MANIFEST.json"
            )
        endif()
    elseif(NOT frame_unavailable)
        find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
        if(NOT Python3_Interpreter_FOUND)
            set(frame_unavailable "macOS native generation requires Python 3.9 or newer")
        endif()
        find_program(QJS_MACOS_OTOOL NAMES otool)
        find_program(QJS_MACOS_DWARFDUMP NAMES dwarfdump)
        if(NOT QJS_MACOS_OTOOL OR NOT EXISTS "${QJS_MACOS_OTOOL}")
            set(frame_unavailable
                "macOS native validation requires otool (Xcode Command Line Tools)")
        elseif(NOT QJS_MACOS_DWARFDUMP OR NOT EXISTS "${QJS_MACOS_DWARFDUMP}")
            set(frame_unavailable
                "macOS native validation requires dwarfdump (Xcode Command Line Tools)")
        endif()
    endif()
endif()
set(QJS_ENABLE_INTERP_FRAME OFF)
set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
if(frame_unavailable)
    if(frame_requested STREQUAL "MACOS_X86_64")
        message(
            FATAL_ERROR
                "QJS_FRAME_BACKEND=MACOS_X86_64: ${frame_unavailable}. Use PORTABLE or AUTO for fallback."
        )
    endif()
    message(STATUS "QuickJS frame AUTO fallback: ${frame_unavailable}")
else()
    set(QJS_ENABLE_INTERP_FRAME ON)
    set(QJS_FRAME_BACKEND_EFFECTIVE MACOS_X86_64)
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
    "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\"}\n"
)

if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64")
    set(QJS_BACKPORT_PORTABLE_REGEXP_REQUIRED ON)
    set(QJS_FRAME_STRING_POOL_NATIVE ON)
endif()
