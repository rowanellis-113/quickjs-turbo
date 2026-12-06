# Build-time verification of effective C compile options for MACOS_ARM64 targets.
# Invoked by qjs-macos-arm64-flags-check-core and qjs-macos-arm64-flags-check-lib.
cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED QJS_FLAGS_FILE OR NOT EXISTS "${QJS_FLAGS_FILE}")
    message(FATAL_ERROR "Missing MACOS_ARM64 generated flags file: ${QJS_FLAGS_FILE}")
endif()

include("${QJS_FLAGS_FILE}")

string(TOUPPER "${QJS_CHECK_CONFIG}" _upper_cfg)
set(_flags "")

if(QJS_CHECK_C_FLAGS)
    separate_arguments(_c_flags UNIX_COMMAND "${QJS_CHECK_C_FLAGS}")
    list(APPEND _flags ${_c_flags})
endif()
if(_upper_cfg AND DEFINED "QJS_CHECK_C_FLAGS_${_upper_cfg}")
    separate_arguments(_cfg_flags UNIX_COMMAND "${QJS_CHECK_C_FLAGS_${_upper_cfg}}")
    list(APPEND _flags ${_cfg_flags})
endif()

function(_qjs_append_compile_options out_var raw_list)
    set(_acc "${${out_var}}")
    foreach(_opt IN LISTS raw_list)
        if(_opt STREQUAL "")
            continue()
        endif()
        if(_opt MATCHES "^SHELL:(.*)$")
            separate_arguments(_group UNIX_COMMAND "${CMAKE_MATCH_1}")
            list(APPEND _acc ${_group})
        else()
            list(APPEND _acc "${_opt}")
        endif()
    endforeach()
    set(${out_var}
        "${_acc}"
        PARENT_SCOPE)
endfunction()

_qjs_append_compile_options(_flags "${QJS_CHECK_DIRECT_OPTIONS}")

# Traverse effective per-config LINK_LIBRARIES / INTERFACE_LINK_LIBRARIES graph.
set(_queue "${QJS_CHECK_ROOT_LINKS}")
set(_visited "")
while(_queue)
    list(POP_FRONT _queue _dep)
    if(_dep STREQUAL "" OR _dep IN_LIST _visited)
        continue()
    endif()
    list(APPEND _visited "${_dep}")
    list(FIND QJS_CHECK_DEP_NAMES "${_dep}" _idx)
    if(_idx GREATER_EQUAL 0)
        _qjs_append_compile_options(_flags "${QJS_CHECK_DEP_OPTS_${_idx}}")
        if(QJS_CHECK_DEP_LINKS_${_idx})
            list(APPEND _queue ${QJS_CHECK_DEP_LINKS_${_idx}})
        endif()
    endif()
endwhile()

foreach(_flag IN LISTS _flags)
    if(_flag STREQUAL "-O0")
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 requires optimized code generation"
        )
    elseif(_flag MATCHES "^(-mabi=|-fpack-struct|-fshort-enums|-fsanitize|-mbranch-protection=)")
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
        )
    elseif(_flag STREQUAL "arm64e" OR _flag MATCHES "^(--target=|-target=)?arm64e($|-)")
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 does not qualify arm64e (pointer authentication)"
        )
    elseif(
        _flag
        MATCHES
        "^(-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant|-ffp-contract=fast|-fno-honor-nans|-fno-honor-infinities)$"
    )
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 requires IEEE double arithmetic, signed zero and NaN semantics"
        )
    endif()
endforeach()
