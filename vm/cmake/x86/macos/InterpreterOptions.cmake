# macOS x86-64 (Darwin/Mach-O) SysV backend. The source-derived ABI is measured
# at build time from Apple Clang / Clang; Windows compiler clones and COFF
# profiles are never admitted here. Host LTO/IPO is isolated locally via -fno-lto.
set(frame_unavailable "")
get_property(_qjs_macos_x86_is_multi_early GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_qjs_macos_x86_is_multi_early)
    if(CMAKE_CONFIGURATION_TYPES)
        set(_qjs_macos_x86_active_cfgs ${CMAKE_CONFIGURATION_TYPES})
    else()
        set(_qjs_macos_x86_active_cfgs "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
    endif()
elseif(CMAKE_BUILD_TYPE)
    set(_qjs_macos_x86_active_cfgs "${CMAKE_BUILD_TYPE}")
else()
    set(_qjs_macos_x86_active_cfgs "")
endif()
set(_qjs_macos_flag_tokens "")
separate_arguments(_qjs_macos_base_c_toks UNIX_COMMAND "${CMAKE_C_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}")
list(APPEND _qjs_macos_flag_tokens ${_qjs_macos_base_c_toks})
foreach(_qjs_mc IN LISTS _qjs_macos_x86_active_cfgs)
    string(TOUPPER "${_qjs_mc}" _qjs_muc)
    if(_qjs_muc)
        separate_arguments(_qjs_macos_cfg_toks UNIX_COMMAND
                           "${CMAKE_C_FLAGS_${_qjs_muc}} ${CMAKE_EXE_LINKER_FLAGS_${_qjs_muc}}")
        list(APPEND _qjs_macos_flag_tokens ${_qjs_macos_cfg_toks})
    endif()
endforeach()
get_directory_property(_qjs_macos_dir_opts COMPILE_OPTIONS)
foreach(_qjs_dopt IN LISTS _qjs_macos_dir_opts)
    if(_qjs_dopt MATCHES "\\$<")
        continue()
    elseif(_qjs_dopt MATCHES "^SHELL:(.*)$")
        separate_arguments(_qjs_shell_toks UNIX_COMMAND "${CMAKE_MATCH_1}")
        list(APPEND _qjs_macos_flag_tokens ${_qjs_shell_toks})
    else()
        list(APPEND _qjs_macos_flag_tokens "${_qjs_dopt}")
    endif()
endforeach()
function(_qjs_macos_x86_scan_flags out_bad_abi out_bad_fp tokens_var)
    set(_bad_abi "")
    set(_bad_fp "")
    foreach(_qjs_tok IN LISTS ${tokens_var})
        if(_qjs_tok MATCHES "^SHELL:(.*)$")
            separate_arguments(_qjs_shell_sub UNIX_COMMAND "${CMAKE_MATCH_1}")
            _qjs_macos_x86_scan_flags(_sub_abi _sub_fp _qjs_shell_sub)
            if(_sub_abi)
                set(_bad_abi "${_sub_abi}")
                break()
            elseif(_sub_fp)
                set(_bad_fp "${_sub_fp}")
                break()
            endif()
            continue()
        endif()
        if(_qjs_tok MATCHES "^(-mabi=|-mx32|-m32|-fpack-struct|-fshort-enums)")
            set(_bad_abi "${_qjs_tok}")
            break()
        elseif(_qjs_tok MATCHES "^-fsanitize")
            if(NOT QJS_SANITIZE_NATIVE_VM
               OR NOT
                  _qjs_tok
                  MATCHES
                  "^(-fsanitize=(address|undefined|address,undefined|undefined,address)|-fsanitize-trap=undefined)$"
            )
                set(_bad_abi "${_qjs_tok}")
                break()
            endif()
        elseif(
            _qjs_tok
            MATCHES
            "^(-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant|-ffp-contract=fast|-ffp-model=fast.*|-ffp-model=aggressive.*|-fapprox-func|-fno-honor-nans|-fno-honor-infinities|-menable-no-infs|-menable-no-nans|-menable-unsafe-fp-math|-mreassociate)$"
        )
            set(_bad_fp "${_qjs_tok}")
            break()
        endif()
    endforeach()
    set(${out_bad_abi}
        "${_bad_abi}"
        PARENT_SCOPE)
    set(${out_bad_fp}
        "${_bad_fp}"
        PARENT_SCOPE)
endfunction()

_qjs_macos_x86_scan_flags(_qjs_macos_bad_abi_flag _qjs_macos_bad_fp_flag _qjs_macos_flag_tokens)
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|iOS|tvOS|watchOS|visionOS)$" OR NOT CMAKE_SIZEOF_VOID_P
                                                                           EQUAL 8)
    set(frame_unavailable "macOS x86-64 native backend requires an Apple LP64 x86-64 target")
elseif(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
    set(frame_unavailable "macOS x86-64 native backend requires AppleClang or Clang")
elseif((NOT QJS_USE_PREGEN_ASM AND NOT CMAKE_GENERATOR STREQUAL "Ninja") OR CMAKE_VERSION
                                                                            VERSION_LESS 3.20)
    set(frame_unavailable "macOS x86-64 native backend requires CMake 3.20 and Ninja")
elseif(
    BUILD_SHARED_LIBS
    OR QJS_BUILD_CLI_STATIC
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR ((QJS_ENABLE_ASAN OR QJS_ENABLE_UBSAN) AND NOT QJS_SANITIZE_NATIVE_VM))
    set(frame_unavailable
        "macOS shared-library, fully static CLI and non-opted-in sanitizer native profiles are not qualified yet"
    )
elseif(QJS_INTERP_FRAME_DIAGNOSTICS)
    set(frame_unavailable "macOS native diagnostic record profile is not implemented yet")
elseif(NOT QJS_ENABLE_TURBO_CORE_OVERLAY)
    set(frame_unavailable "macOS native backend requires the source-bound core overlay")
elseif(_qjs_macos_bad_abi_flag)
    set(frame_unavailable
        "macOS native backend does not admit ABI-altering or sanitizer/fuzz flags")
elseif(_qjs_macos_bad_fp_flag)
    set(frame_unavailable
        "MACOS_X86_64 requires IEEE double arithmetic, signed zero and NaN semantics")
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
        # both source and pregen builds. Probe actual per-configuration NDEBUG
        # (including directory LINK_LIBRARIES INTERFACE/IMPORTED targets) so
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
        include("${CMAKE_CURRENT_LIST_DIR}/../../common/NdebugProbe.cmake")
        qjs_probe_effective_ndebug(
            _qjs_x86_ndebug_ok
            _qjs_x86_failed_cfg
            _qjs_x86_opaque_dep
            "qjs-macos-x86-abi"
            0
            "${_qjs_macos_x86_configs}"
            "${_qjs_macos_x86_is_multi}"
            _qjs_x86_eval_options)
        if(_qjs_x86_opaque_dep)
            if(NOT frame_requested STREQUAL "MACOS_X86_64")
                set(frame_unavailable
                    "MACOS_X86_64 AUTO cannot verify NDEBUG ABI across opaque private dependency '${_qjs_x86_opaque_dep}' at configure time; pass -DQJS_FRAME_BACKEND=MACOS_X86_64 to defer ABI verification to target compilation"
                )
            endif()
        elseif(NOT _qjs_x86_ndebug_ok)
            set(frame_unavailable
                "MACOS_X86_64 requires NDEBUG (24-byte JSString layout); configuration '${_qjs_x86_failed_cfg}' compiles without NDEBUG (40-byte JSString)"
            )
        endif()
        if(NOT frame_unavailable AND _qjs_x86_eval_options)
            _qjs_macos_x86_scan_flags(_qjs_eval_bad_abi _qjs_eval_bad_fp _qjs_x86_eval_options)
            if(_qjs_eval_bad_abi)
                set(frame_unavailable
                    "macOS native backend does not admit ABI-altering or sanitizer/fuzz flags")
            elseif(_qjs_eval_bad_fp)
                set(frame_unavailable
                    "MACOS_X86_64 requires IEEE double arithmetic, signed zero and NaN semantics")
            endif()
        endif()
    endif()
    if(NOT frame_unavailable AND QJS_USE_PREGEN_ASM)
        if(NOT EXISTS "${QJS_PREGEN_DIR}/macos_x86_64/PREGEN-MANIFEST.json")
            set(frame_unavailable
                "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/macos_x86_64/PREGEN-MANIFEST.json"
            )
        elseif(DEFINED _qjs_apple_expected_pregen_jit)
            file(READ "${QJS_PREGEN_DIR}/macos_x86_64/PREGEN-MANIFEST.json" _qjs_x86_pg_manifest)
            string(
                JSON
                _qjs_x86_pg_jit
                ERROR_VARIABLE
                _qjs_x86_pg_jit_err
                GET
                "${_qjs_x86_pg_manifest}"
                baseline_jit)
            if(_qjs_x86_pg_jit_err)
                set(_qjs_x86_pg_jit "OFF")
                set(_qjs_x86_pg_bp
                    "${QJS_PREGEN_DIR}/macos_x86_64/generated/backports/BACKPORTS.json")
                if(EXISTS "${_qjs_x86_pg_bp}")
                    file(READ "${_qjs_x86_pg_bp}" _qjs_x86_pg_bp_txt)
                    string(
                        JSON
                        _qjs_x86_bp_jit
                        ERROR_VARIABLE
                        _qjs_x86_bp_jit_err
                        GET
                        "${_qjs_x86_pg_bp_txt}"
                        baseline_jit)
                    if(NOT _qjs_x86_bp_jit_err AND _qjs_x86_bp_jit)
                        set(_qjs_x86_pg_jit "ON")
                    endif()
                endif()
            endif()
            unset(_qjs_x86_pg_manifest)
            if(NOT _qjs_x86_pg_jit STREQUAL "${_qjs_apple_expected_pregen_jit}")
                set(frame_unavailable
                    "MACOS_X86_64 pregen bundle has baseline_jit=${_qjs_x86_pg_jit}, while target requires QJS_BASELINE_JIT=${_qjs_apple_expected_pregen_jit} (re-export pregen with -DQJS_BASELINE_JIT=${_qjs_apple_expected_pregen_jit} for iOS/tvOS/watchOS/visionOS/Mac Catalyst or zero-JIT builds)"
                )
            endif()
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
