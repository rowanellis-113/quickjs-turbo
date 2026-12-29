# macOS ARM64 (Darwin/Mach-O Apple Silicon) native backend options.
# AUTO falls back safely to PORTABLE on unsupported toolchains or sanitizers;
# explicit MACOS_ARM64 fails fast.
set(frame_unavailable "")
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|iOS|tvOS|watchOS|visionOS)$"
   OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR NOT CMAKE_C_COMPILER_ID MATCHES "Clang"
   OR (NOT QJS_USE_PREGEN_ASM AND NOT CMAKE_GENERATOR STREQUAL "Ninja")
   OR CMAKE_VERSION VERSION_LESS 3.20)
    set(frame_unavailable
        "MACOS_ARM64 requires Apple Darwin/iOS/tvOS/watchOS/visionOS LP64, AppleClang/Clang, CMake 3.20+ and Ninja"
    )
elseif(NOT QJS_PROPERTY_IC)
    set(frame_unavailable "MACOS_ARM64 requires QJS_PROPERTY_IC=ON")
elseif(
    BUILD_SHARED_LIBS
    OR QJS_BUILD_CLI_STATIC
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR ((QJS_ENABLE_ASAN OR QJS_ENABLE_UBSAN) AND NOT QJS_SANITIZE_NATIVE_VM)
    OR QJS_INTERP_FRAME_DIAGNOSTICS
    OR NOT QJS_ENABLE_TURBO_CORE_OVERLAY)
    set(frame_unavailable
        "MACOS_ARM64 currently requires static qjs, source overlays, no unqualified sanitizers or old VM diagnostics"
    )
endif()
get_property(_qjs_macos_arm64_is_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_qjs_macos_arm64_is_multi)
    if(CMAKE_CONFIGURATION_TYPES)
        set(_qjs_macos_arm64_configs ${CMAKE_CONFIGURATION_TYPES})
    else()
        set(_qjs_macos_arm64_configs "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
    endif()
elseif(CMAKE_BUILD_TYPE)
    set(_qjs_macos_arm64_configs "${CMAKE_BUILD_TYPE}")
else()
    set(_qjs_macos_arm64_configs "NONE")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../FeatureOptions.cmake")
foreach(required FAST_VM NUMBER_DATAFLOW LINEAR_RETURN)
    if(NOT QJS_AARCH64_${required})
        set(frame_unavailable "MACOS_ARM64 requires QJS_AARCH64_${required}=ON")
        break()
    endif()
endforeach()
if(NOT frame_unavailable)
    foreach(
        required
        GLOBAL_BINDING
        COMPARISONS
        CONSTRUCT_CONTINUATION
        ITERATORS
        CALL_FORWARD
        ARRAY_SORT
        NATIVE_NULL_PROTO
        ARGUMENTS
        SCALAR_OPS
        CALL_LEAVES
        STRING_WORKERS
        NATIVE_NUMERIC
        COMPILER_PROJECTION
        LITERALS
        INDEXED
        VARARGS)
        if(NOT QJS_INTERP_FRAME_${required})
            set(frame_unavailable "MACOS_ARM64 requires QJS_INTERP_FRAME_${required}=ON")
            break()
        endif()
    endforeach()
endif()
if(QJS_AARCH64_VM_INSTRUMENT)
    set(frame_unavailable "MACOS_ARM64 does not support QJS_AARCH64_VM_INSTRUMENT=ON")
endif()
foreach(required REGISTER_ABI INTERNAL_ENTRY)
    if(DEFINED QJS_INTERP_FRAME_${required} AND NOT QJS_INTERP_FRAME_${required})
        set(frame_unavailable
            "MACOS_ARM64 requires register ABI and internal entry; select PORTABLE to disable them")
    endif()
endforeach()
foreach(unsupported TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    if(QJS_INTERP_FRAME_${unsupported})
        set(frame_unavailable
            "MACOS_ARM64 has not implemented ${unsupported}; omit this option for this backend")
    endif()
endforeach()
# Use the whole-project signature supported by CMake 3.20. The child target
# evaluates directory properties (including generator expressions) for each
# configuration using the same flag ordering as the product target.
cmake_policy(PUSH)
if(POLICY CMP0137)
    cmake_policy(SET CMP0137 NEW)
endif()
function(_qjs_macos_arm64_filter_probe_options out_var options_list)
    # Strip force-included headers (-include/-imacros) from the headerless configure
    # probe; the real qjs-core and qjs targets compile abi.c with the exact parent
    # include search order, SYSTEM flags, and conditional interface libraries.
    set(_filtered "")
    set(_skip_next FALSE)
    foreach(_item IN LISTS ${options_list})
        if(_skip_next)
            set(_skip_next FALSE)
            continue()
        endif()
        if(_item STREQUAL "-include" OR _item STREQUAL "-imacros")
            set(_skip_next TRUE)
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
                list(APPEND _filtered ${_shell_kept})
            endif()
        else()
            list(APPEND _filtered "${_item}")
        endif()
    endforeach()
    set(${out_var}
        "${_filtered}"
        PARENT_SCOPE)
endfunction()

function(_qjs_macos_arm64_write_probe_inputs out_file options_var definitions_var)
    set(_content "")
    foreach(_pair "QJS_PROBE_OPTIONS:${options_var}" "QJS_PROBE_DEFINITIONS:${definitions_var}")
        string(REPLACE ":" ";" _parts "${_pair}")
        list(GET _parts 0 _dst)
        list(GET _parts 1 _src)
        string(APPEND _content "set(${_dst}")
        foreach(_item IN LISTS ${_src})
            string(REPLACE "\\" "\\\\" _escaped "${_item}")
            string(REPLACE "\"" "\\\"" _escaped "${_escaped}")
            string(REPLACE "\$" "\\\$" _escaped "${_escaped}")
            string(REPLACE ";" "\\;" _escaped "${_escaped}")
            string(APPEND _content " \"${_escaped}\"")
        endforeach()
        string(APPEND _content ")\n")
    endforeach()
    file(WRITE "${out_file}" "${_content}")
endfunction()

function(_qjs_macos_arm64_check_abi)
    set(_source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/abi-probe")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${_source}/CMakeLists.txt" "${_source}/abi.c")
    get_directory_property(_raw_options COMPILE_OPTIONS)
    get_directory_property(_definitions COMPILE_DEFINITIONS)
    # A separate project cannot resolve properties of external embedding targets,
    # while self-target queries like $<TARGET_PROPERTY:TYPE> are valid on qjs-core.
    string(REGEX REPLACE [[\$<TARGET_PROPERTY:[^,<>]+>]] "" _non_self_target_check
                         "${_raw_options};${_definitions}")
    if(_non_self_target_check MATCHES [[\$<TARGET_]])
        set(frame_unavailable
            "MACOS_ARM64 cannot qualify target-dependent compiler settings"
            PARENT_SCOPE)
        return()
    endif()
    _qjs_macos_arm64_filter_probe_options(_options _raw_options)
    set(_probe_inputs "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-arm64-abi-inputs.cmake")
    _qjs_macos_arm64_write_probe_inputs("${_probe_inputs}" _options _definitions)
    foreach(_config IN LISTS _qjs_macos_arm64_configs)
        if(NOT _qjs_macos_arm64_is_multi AND NOT CMAKE_BUILD_TYPE)
            set(_config "")
            set(_dir_slug "default")
        else()
            set(_dir_slug "${_config}")
        endif()
        string(TOUPPER "${_config}" _upper)
        set(CMAKE_TRY_COMPILE_CONFIGURATION "${_config}")
        if(_qjs_macos_arm64_is_multi)
            set(_config_flag "-DCMAKE_CONFIGURATION_TYPES:STRING=${_config}")
        else()
            set(_config_flag "-DCMAKE_BUILD_TYPE:STRING=${_config}")
        endif()
        set(_probe_dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-arm64-abi/${_dir_slug}")
        unset(QJS_MACOS_ARM64_VM_ABI_OK CACHE)
        try_compile(
            QJS_MACOS_ARM64_VM_ABI_OK "${_probe_dir}"
            "${_source}" qjs_arm64_abi qjs-core
            CMAKE_FLAGS
                "${_config_flag}"
                "-DCMAKE_SYSTEM_NAME:STRING=${CMAKE_SYSTEM_NAME}"
                "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
                "-DCMAKE_C_COMPILER_TARGET:STRING=${CMAKE_C_COMPILER_TARGET}"
                "-DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}"
                "-DCMAKE_OSX_SYSROOT:STRING=${CMAKE_OSX_SYSROOT}"
                "-DCMAKE_OSX_DEPLOYMENT_TARGET:STRING=${CMAKE_OSX_DEPLOYMENT_TARGET}"
                "-DCMAKE_C_FLAGS:STRING=${CMAKE_C_FLAGS}"
                "-DCMAKE_C_FLAGS_${_upper}:STRING=${CMAKE_C_FLAGS_${_upper}}"
                "-DQJS_PROBE_INPUTS:FILEPATH=${_probe_inputs}")
        # Check the same C options the probe received, including active generator expressions.
        separate_arguments(_flags UNIX_COMMAND "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_${_upper}}")
        foreach(_opt_file "compile-options.txt" "compile-options-static.txt")
            if(EXISTS "${_probe_dir}/${_opt_file}")
                file(READ "${_probe_dir}/${_opt_file}" _evaluated_options)
                foreach(_option IN LISTS _evaluated_options)
                    if(_option MATCHES "^SHELL:(.*)$")
                        separate_arguments(_group UNIX_COMMAND "${CMAKE_MATCH_1}")
                        list(APPEND _flags ${_group})
                    else()
                        list(APPEND _flags "${_option}")
                    endif()
                endforeach()
            endif()
        endforeach()
        if(_upper STREQUAL "DEBUG"
           OR _config MATCHES "Debug"
           OR "-O0" IN_LIST _flags)
            set(frame_unavailable
                "MACOS_ARM64 requires optimized code generation (Debug and -O0 are unsupported)"
                PARENT_SCOPE)
            return()
        endif()
        separate_arguments(_link_flags UNIX_COMMAND
                           "${CMAKE_EXE_LINKER_FLAGS} ${CMAKE_EXE_LINKER_FLAGS_${_upper}}")
        list(APPEND _flags ${_link_flags})
        foreach(_flag IN LISTS _flags)
            if(_flag MATCHES "^(-mabi=|-fpack-struct|-fshort-enums|-mbranch-protection=)")
                set(frame_unavailable
                    "MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
                    PARENT_SCOPE)
                return()
            elseif(_flag MATCHES "^-fsanitize")
                if(NOT QJS_SANITIZE_NATIVE_VM
                   OR NOT
                      _flag
                      MATCHES
                      "^(-fsanitize=(address|undefined|address,undefined|undefined,address)|-fsanitize-trap=undefined)$"
                )
                    set(frame_unavailable
                        "MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
                        PARENT_SCOPE)
                    return()
                endif()
            elseif(_flag STREQUAL "arm64e" OR _flag MATCHES "^(--target=|-target=)?arm64e($|-)")
                set(frame_unavailable
                    "MACOS_ARM64 does not qualify arm64e (pointer authentication)"
                    PARENT_SCOPE)
                return()
            elseif(
                _flag
                MATCHES
                "^(-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant|-ffp-contract=fast|-fno-honor-nans|-fno-honor-infinities|-ffp-model=(fast|aggressive).*|-fapprox-func|-menable-no-infs|-menable-no-nans|-menable-unsafe-fp-math|-mreassociate)$"
            )
                set(frame_unavailable
                    "MACOS_ARM64 requires IEEE double arithmetic, signed zero and NaN semantics"
                    PARENT_SCOPE)
                return()
            endif()
        endforeach()
        if(NOT QJS_MACOS_ARM64_VM_ABI_OK)
            set(frame_unavailable
                "MACOS_ARM64 requires NDEBUG, optimized code generation, IEEE double arithmetic without fast-math, and no arm64e/BTI/PAC (24-byte JSString ABI)"
                PARENT_SCOPE)
            return()
        endif()
    endforeach()
endfunction()
cmake_policy(POP)

if(NOT frame_unavailable)
    if("arm64e" IN_LIST CMAKE_OSX_ARCHITECTURES OR CMAKE_C_COMPILER_TARGET MATCHES "^arm64e($|-)")
        set(frame_unavailable "MACOS_ARM64 does not qualify arm64e (pointer authentication)")
    endif()
    if(NOT frame_unavailable)
        include(CheckCSourceCompiles)
        unset(QJS_MACOS_ARM64_VM_TARGET CACHE)
        set(_qjs_saved_try_compile_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
        if(NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin")
            set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
        endif()
        check_c_source_compiles(
            "#if !defined(__APPLE__) || !defined(__aarch64__) || !defined(__LP64__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__\n#error Apple ARM64 LE LP64 required\n#endif\n#if defined(__arm64e__) || defined(__PTRAUTH_INTRINSICS__) || defined(__ptrauth_abi_version__) || defined(__ARM_FEATURE_BTI_DEFAULT) || defined(__ARM_FEATURE_PAC_DEFAULT)\n#error arm64e/BTI/PAC not qualified\n#endif\n#if defined(__has_feature)\n#if __has_feature(ptrauth_calls) || __has_feature(ptrauth_returns) || __has_feature(ptrauth_intrinsics)\n#error Apple pointer authentication not qualified\n#endif\n#endif\n_Static_assert(sizeof(long)==8 && sizeof(void*)==8,\"LP64\");\nint main(void){return 0;}"
            QJS_MACOS_ARM64_VM_TARGET)
        if(_qjs_saved_try_compile_type)
            set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_qjs_saved_try_compile_type}")
        else()
            unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
        endif()
        if(NOT QJS_MACOS_ARM64_VM_TARGET)
            set(frame_unavailable
                "MACOS_ARM64 requires an actual Darwin ARM64 LE LP64 compiler without arm64e/BTI/PAC"
            )
        else()
            _qjs_macos_arm64_check_abi()
            if(NOT frame_unavailable)
                if(NOT _qjs_macos_arm64_is_multi AND NOT CMAKE_BUILD_TYPE)
                    set(_qjs_arm64_ndebug_configs "__QJS_DEFAULT__")
                else()
                    set(_qjs_arm64_ndebug_configs "${_qjs_macos_arm64_configs}")
                endif()
                include("${CMAKE_CURRENT_LIST_DIR}/../../common/NdebugProbe.cmake")
                qjs_probe_effective_ndebug(
                    _qjs_arm64_ndebug_ok
                    _qjs_arm64_failed_cfg
                    _qjs_arm64_opaque_dep
                    "qjs-macos-arm64-ndebug"
                    0
                    "${_qjs_arm64_ndebug_configs}"
                    "${_qjs_macos_arm64_is_multi}")
                if(_qjs_arm64_opaque_dep)
                    if(NOT frame_requested STREQUAL "MACOS_ARM64")
                        set(frame_unavailable
                            "MACOS_ARM64 AUTO cannot verify NDEBUG ABI across opaque private dependency '${_qjs_arm64_opaque_dep}' at configure time; pass -DQJS_FRAME_BACKEND=MACOS_ARM64 to defer ABI verification to target compilation"
                        )
                    endif()
                elseif(NOT _qjs_arm64_ndebug_ok)
                    set(frame_unavailable
                        "MACOS_ARM64 requires NDEBUG (24-byte JSString ABI); configuration '${_qjs_arm64_failed_cfg}' compiles without NDEBUG (40-byte JSString)"
                    )
                endif()
            endif()
        endif()
    endif()
    if(NOT frame_unavailable AND NOT QJS_USE_PREGEN_ASM)
        find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
        if(NOT Python3_Interpreter_FOUND)
            set(frame_unavailable "MACOS_ARM64 native generation requires Python 3.9 or newer")
        endif()
        find_program(
            QJS_MACOS_OTOOL
            NAMES otool
            HINTS /Library/Developer/CommandLineTools/usr/bin /usr/bin)
        find_program(
            QJS_MACOS_DWARFDUMP
            NAMES dwarfdump
            HINTS /Library/Developer/CommandLineTools/usr/bin /usr/bin)
        if(NOT QJS_MACOS_OTOOL OR NOT EXISTS "${QJS_MACOS_OTOOL}")
            set(frame_unavailable
                "MACOS_ARM64 native validation requires otool (Xcode Command Line Tools)")
        elseif(NOT QJS_MACOS_DWARFDUMP OR NOT EXISTS "${QJS_MACOS_DWARFDUMP}")
            set(frame_unavailable
                "MACOS_ARM64 native validation requires dwarfdump (Xcode Command Line Tools)")
        endif()
    elseif(NOT frame_unavailable AND NOT EXISTS
                                     "${QJS_PREGEN_DIR}/macos_arm64/PREGEN-MANIFEST.json")
        set(frame_unavailable
            "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/macos_arm64/PREGEN-MANIFEST.json")
    elseif(NOT frame_unavailable)
        if(DEFINED _qjs_apple_expected_pregen_jit)
            file(READ "${QJS_PREGEN_DIR}/macos_arm64/PREGEN-MANIFEST.json" _qjs_arm64_pg_manifest)
            string(
                JSON
                _qjs_arm64_pg_jit
                ERROR_VARIABLE
                _qjs_arm64_pg_jit_err
                GET
                "${_qjs_arm64_pg_manifest}"
                baseline_jit)
            if(_qjs_arm64_pg_jit_err)
                set(_qjs_arm64_pg_jit "OFF")
                set(_qjs_arm64_pg_bp
                    "${QJS_PREGEN_DIR}/macos_arm64/generated/backports/BACKPORTS.json")
                if(EXISTS "${_qjs_arm64_pg_bp}")
                    file(READ "${_qjs_arm64_pg_bp}" _qjs_arm64_pg_bp_txt)
                    string(
                        JSON
                        _qjs_arm64_bp_jit
                        ERROR_VARIABLE
                        _qjs_arm64_bp_jit_err
                        GET
                        "${_qjs_arm64_pg_bp_txt}"
                        baseline_jit)
                    if(NOT _qjs_arm64_bp_jit_err AND _qjs_arm64_bp_jit)
                        set(_qjs_arm64_pg_jit "ON")
                    endif()
                endif()
            endif()
            unset(_qjs_arm64_pg_manifest)
            if(NOT _qjs_arm64_pg_jit STREQUAL "${_qjs_apple_expected_pregen_jit}")
                set(frame_unavailable
                    "MACOS_ARM64 pregen bundle has baseline_jit=${_qjs_arm64_pg_jit}, while target requires QJS_BASELINE_JIT=${_qjs_apple_expected_pregen_jit} (re-export pregen with -DQJS_BASELINE_JIT=${_qjs_apple_expected_pregen_jit} for iOS/tvOS/watchOS/visionOS/Mac Catalyst or zero-JIT builds)"
                )
            endif()
        endif()
    endif()
    if(NOT frame_unavailable AND QJS_USE_PREGEN_ASM)
        # Previously exported bundles may carry different native feature settings.
        set(_vm_receipt "${QJS_PREGEN_DIR}/macos_arm64/generated/aarch64-vm/VM.json")
        if(EXISTS "${_vm_receipt}")
            file(READ "${_vm_receipt}" _vm_json)
            string(
                JSON
                _bundle_target
                ERROR_VARIABLE
                _target_error
                GET
                "${_vm_json}"
                target)
            if(_target_error OR NOT _bundle_target MATCHES "^(arm64|aarch64)-apple-")
                set(frame_unavailable
                    "MACOS_ARM64 pregen requires an ordinary Apple ARM64 target in VM.json")
            endif()
            foreach(
                _feature_path
                "fast_vm"
                "number_dataflow"
                "number_dataflow;linear_return"
                "iterators"
                "numeric_workers;projection"
                "numeric_workers;numeric"
                "global_bindings"
                "comparisons"
                "constructors"
                "forwarding"
                "array_workers"
                "null_proto"
                "arguments"
                "scalar_ops"
                "call_leaves"
                "strings"
                "literals"
                "indexed"
                "varargs"
                "array_own"
                "stack_insert")
                set(_expected ON)
                if(_feature_path STREQUAL "array_own" OR _feature_path STREQUAL "stack_insert")
                    string(TOUPPER "${_feature_path}" _option)
                    if(NOT QJS_INTERP_FRAME_${_option})
                        set(_expected OFF)
                    endif()
                endif()
                string(
                    JSON
                    _type
                    ERROR_VARIABLE
                    _error
                    TYPE
                    "${_vm_json}"
                    ${_feature_path}
                    enabled)
                if(NOT _error AND _type STREQUAL "BOOLEAN")
                    string(JSON _enabled GET "${_vm_json}" ${_feature_path} enabled)
                    if(_enabled STREQUAL _expected)
                        continue()
                    endif()
                endif()
                list(JOIN _feature_path "." _feature_name)
                set(frame_unavailable
                    "MACOS_ARM64 pregen requires ${_feature_name}.enabled=${_expected} in VM.json")
                break()
            endforeach()
            unset(_vm_json)
        else()
            set(frame_unavailable "MACOS_ARM64 pregen requires generated/aarch64-vm/VM.json")
        endif()
    endif()
endif()
set(QJS_ENABLE_INTERP_FRAME OFF)
set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
if(frame_unavailable)
    if(frame_requested STREQUAL "MACOS_ARM64")
        message(
            FATAL_ERROR
                "QJS_FRAME_BACKEND=MACOS_ARM64: ${frame_unavailable}. Use PORTABLE or AUTO for fallback."
        )
    endif()
    message(STATUS "QuickJS frame AUTO fallback: ${frame_unavailable}")
else()
    set(CMAKE_EXPORT_COMPILE_COMMANDS
        ON
        CACHE BOOL "" FORCE)
    set(QJS_ENABLE_INTERP_FRAME ON)
    set(QJS_FRAME_BACKEND_EFFECTIVE MACOS_ARM64)
endif()
set(QJS_INTERP_FRAME_REGISTER_ABI ${QJS_ENABLE_INTERP_FRAME})
set(QJS_INTERP_FRAME_INTERNAL_ENTRY ${QJS_ENABLE_INTERP_FRAME})
foreach(feature TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    set(QJS_INTERP_FRAME_${feature} OFF)
endforeach()
if(NOT QJS_ENABLE_INTERP_FRAME)
    set(QJS_INTERP_FRAME_GLOBAL_BINDING OFF)
endif()
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
    set(QJS_BACKPORT_PORTABLE_REGEXP_REQUIRED ON)
endif()
message(
    STATUS "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
file(
    WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
    "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\"}\n"
)
