# macOS ARM64 (Darwin/Mach-O Apple Silicon) native backend options.
# AUTO falls back safely to PORTABLE on unsupported toolchains or sanitizers;
# explicit MACOS_ARM64 fails fast.
set(frame_unavailable "")
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|iOS|tvOS|visionOS)$"
   OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR NOT CMAKE_C_COMPILER_ID MATCHES "Clang"
   OR (NOT QJS_USE_PREGEN_ASM AND NOT CMAKE_GENERATOR STREQUAL "Ninja")
   OR CMAKE_VERSION VERSION_LESS 3.20)
    set(frame_unavailable
        "MACOS_ARM64 requires Apple Darwin/iOS/tvOS/visionOS LP64, AppleClang/Clang, CMake 3.20+ and Ninja"
    )
elseif(NOT QJS_PROPERTY_IC)
    set(frame_unavailable "MACOS_ARM64 requires QJS_PROPERTY_IC=ON")
elseif(
    BUILD_SHARED_LIBS
    OR QJS_BUILD_CLI_STATIC
    OR QJS_ENABLE_ASAN
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR QJS_ENABLE_UBSAN
    OR QJS_INTERP_FRAME_DIAGNOSTICS
    OR NOT QJS_BACKPORT_CONTEXT_OOM)
    set(frame_unavailable
        "MACOS_ARM64 currently requires static qjs, source overlays, no sanitizers or old VM diagnostics"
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
include("${CMAKE_CURRENT_LIST_DIR}/../../common/ProbeInputs.cmake")

function(_qjs_macos_arm64_check_abi)
    set(_source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/abi-probe")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${_source}/CMakeLists.txt" "${_source}/abi.c")
    _qjs_collect_probe_context(_options _definitions _dir_includes _target_includes
                               _system_includes _has_target_genex)
    # A separate project cannot resolve properties of the embedding project's targets.
    if(_has_target_genex)
        set(frame_unavailable
            "MACOS_ARM64 cannot qualify target-dependent compiler settings"
            PARENT_SCOPE)
        return()
    endif()
    list(LENGTH _dir_includes _dir_inc_len)
    if(_dir_inc_len GREATER 1)
        math(EXPR _max_sys_prefix "${_dir_inc_len} - 1")
    else()
        set(_max_sys_prefix 0)
    endif()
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
        foreach(_sys_prefix RANGE 0 ${_max_sys_prefix})
            set(_pass_includes ${_target_includes})
            set(_pass_sys_includes ${_system_includes})
            if(_dir_inc_len GREATER 0)
                if(_sys_prefix EQUAL 0)
                    list(PREPEND _pass_includes ${_dir_includes})
                else()
                    list(SUBLIST _dir_includes 0 ${_sys_prefix} _head_sys)
                    list(SUBLIST _dir_includes ${_sys_prefix} -1 _tail_norm)
                    list(PREPEND _pass_includes ${_tail_norm})
                    list(PREPEND _pass_sys_includes ${_head_sys})
                endif()
            endif()
            set(_probe_inputs
                "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-arm64-abi-${_dir_slug}-p${_sys_prefix}-inputs.cmake"
            )
            _qjs_write_probe_inputs("${_probe_inputs}" _options _definitions _pass_includes
                                    _pass_sys_includes)
            set(_probe_dir
                "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-arm64-abi/${_dir_slug}-p${_sys_prefix}")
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
            if(_sys_prefix EQUAL 0)
                set(_eval_probe_dir "${_probe_dir}")
            endif()
            if(NOT QJS_MACOS_ARM64_VM_ABI_OK)
                break()
            endif()
        endforeach()
        # Check the same C options the probe received, including active generator expressions.
        separate_arguments(_flags UNIX_COMMAND "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_${_upper}}")
        file(READ "${_eval_probe_dir}/compile-options.txt" _evaluated_options)
        foreach(_option IN LISTS _evaluated_options)
            if(_option MATCHES "^SHELL:(.*)$")
                separate_arguments(_group UNIX_COMMAND "${CMAKE_MATCH_1}")
                list(APPEND _flags ${_group})
            else()
                list(APPEND _flags "${_option}")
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
            if(_flag MATCHES
               "^(-mabi=|-fpack-struct|-fshort-enums|-fsanitize|-mbranch-protection=)")
                set(frame_unavailable
                    "MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
                    PARENT_SCOPE)
                return()
            elseif(_flag STREQUAL "arm64e" OR _flag MATCHES "^(--target=|-target=)?arm64e($|-)")
                set(frame_unavailable
                    "MACOS_ARM64 does not qualify arm64e (pointer authentication)"
                    PARENT_SCOPE)
                return()
            elseif(
                _flag
                MATCHES
                "^(-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant)$"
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
