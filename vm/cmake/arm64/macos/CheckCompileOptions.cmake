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

function(_qjs_append_option_list out_var raw_list)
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

_qjs_append_option_list(_flags "${QJS_CHECK_OPTIONS}")
_qjs_append_option_list(_flags "${QJS_CHECK_SOURCE_OPTIONS}")
foreach(_sf_flag_str IN LISTS QJS_CHECK_SOURCE_FLAGS)
    if(NOT _sf_flag_str STREQUAL "")
        separate_arguments(_sf_toks UNIX_COMMAND "${_sf_flag_str}")
        list(APPEND _flags ${_sf_toks})
    endif()
endforeach()

# When CMake File API codemodel-v2 reply is present (CMake 3.27+), also inspect
# every actual C compileGroup for QJS_TARGET_NAME in QJS_CHECK_CONFIG so per-file
# compile options from any source-file property or generator path are verified.
if(DEFINED QJS_CHECK_TOP_BINARY_DIR AND EXISTS "${QJS_CHECK_TOP_BINARY_DIR}/.cmake/api/v1/reply")
    set(_reply_dir "${QJS_CHECK_TOP_BINARY_DIR}/.cmake/api/v1/reply")
    file(GLOB _idx_files "${_reply_dir}/index-*.json")
    if(_idx_files)
        list(SORT _idx_files)
        list(GET _idx_files -1 _latest_idx)
        file(READ "${_latest_idx}" _idx_json)
        string(JSON _obj_len ERROR_VARIABLE _obj_err LENGTH "${_idx_json}" objects)
        set(_cm_file "")
        if(NOT _obj_err AND _obj_len GREATER 0)
            math(EXPR _obj_last "${_obj_len} - 1")
            foreach(_oi RANGE 0 ${_obj_last})
                string(
                    JSON
                    _kind
                    ERROR_VARIABLE
                    _k_err
                    GET
                    "${_idx_json}"
                    objects
                    ${_oi}
                    kind)
                if(NOT _k_err AND _kind STREQUAL "codemodel")
                    string(
                        JSON
                        _cm_file
                        ERROR_VARIABLE
                        _f_err
                        GET
                        "${_idx_json}"
                        objects
                        ${_oi}
                        jsonFile)
                    break()
                endif()
            endforeach()
        endif()
        if(_cm_file AND EXISTS "${_reply_dir}/${_cm_file}")
            file(READ "${_reply_dir}/${_cm_file}" _cm_json)
            string(JSON _cfg_len ERROR_VARIABLE _c_err LENGTH "${_cm_json}" configurations)
            set(_tgt_file "")
            if(NOT _c_err AND _cfg_len GREATER 0)
                math(EXPR _cfg_last "${_cfg_len} - 1")
                foreach(_ci RANGE 0 ${_cfg_last})
                    string(
                        JSON
                        _cname
                        ERROR_VARIABLE
                        _cn_err
                        GET
                        "${_cm_json}"
                        configurations
                        ${_ci}
                        name)
                    if(NOT _cn_err AND (_cname STREQUAL "${QJS_CHECK_CONFIG}"
                                        OR (_cfg_len EQUAL 1 AND _cname STREQUAL "")))
                        string(JSON _tlen ERROR_VARIABLE _tl_err
                               LENGTH "${_cm_json}" configurations ${_ci} targets)
                        if(NOT _tl_err AND _tlen GREATER 0)
                            math(EXPR _tlast "${_tlen} - 1")
                            foreach(_ti RANGE 0 ${_tlast})
                                string(
                                    JSON
                                    _tname
                                    ERROR_VARIABLE
                                    _tn_err
                                    GET
                                    "${_cm_json}"
                                    configurations
                                    ${_ci}
                                    targets
                                    ${_ti}
                                    name)
                                if(NOT _tn_err AND _tname STREQUAL "${QJS_TARGET_NAME}")
                                    string(
                                        JSON
                                        _tgt_file
                                        ERROR_VARIABLE
                                        _tf_err
                                        GET
                                        "${_cm_json}"
                                        configurations
                                        ${_ci}
                                        targets
                                        ${_ti}
                                        jsonFile)
                                    break()
                                endif()
                            endforeach()
                        endif()
                        break()
                    endif()
                endforeach()
            endif()
            if(_tgt_file AND EXISTS "${_reply_dir}/${_tgt_file}")
                file(READ "${_reply_dir}/${_tgt_file}" _tgt_json)
                string(JSON _cg_len ERROR_VARIABLE _cg_err LENGTH "${_tgt_json}" compileGroups)
                if(NOT _cg_err AND _cg_len GREATER 0)
                    math(EXPR _cg_last "${_cg_len} - 1")
                    foreach(_gi RANGE 0 ${_cg_last})
                        string(
                            JSON
                            _lang
                            ERROR_VARIABLE
                            _l_err
                            GET
                            "${_tgt_json}"
                            compileGroups
                            ${_gi}
                            language)
                        if(NOT _l_err AND _lang STREQUAL "C")
                            string(JSON _fr_len ERROR_VARIABLE _fr_err
                                   LENGTH "${_tgt_json}" compileGroups ${_gi}
                                          compileCommandFragments)
                            if(NOT _fr_err AND _fr_len GREATER 0)
                                math(EXPR _fr_last "${_fr_len} - 1")
                                foreach(_fi RANGE 0 ${_fr_last})
                                    string(
                                        JSON
                                        _frag
                                        ERROR_VARIABLE
                                        _fg_err
                                        GET
                                        "${_tgt_json}"
                                        compileGroups
                                        ${_gi}
                                        compileCommandFragments
                                        ${_fi}
                                        fragment)
                                    if(NOT _fg_err AND NOT _frag STREQUAL "")
                                        separate_arguments(_fr_toks UNIX_COMMAND "${_frag}")
                                        list(APPEND _flags ${_fr_toks})
                                    endif()
                                endforeach()
                            endif()
                        endif()
                    endforeach()
                endif()
            endif()
        endif()
    endif()
endif()

# Expand any @response-file arguments referenced in target/source/File API fragments.
# Keep the regex match and filesystem check in separate if() statements so
# CMAKE_MATCH_1 is expanded after MATCHES rather than before it. Resolve relative
# response files strictly against QJS_CHECK_COMPILE_DIR (the generator's actual
# compiler working directory: top-level CMAKE_BINARY_DIR for Ninja, target binary
# directory for Makefiles) so a same-named file in another directory cannot shadow
# the response file that the compiler actually reads.
set(_expanded_flags "")
set(_rsp_queue "${_flags}")
set(_rsp_seen "")
while(_rsp_queue)
    list(POP_FRONT _rsp_queue _f_item)
    set(_rsp_loaded FALSE)
    if(_f_item MATCHES "^@(.+)$")
        set(_rsp_candidate "${CMAKE_MATCH_1}")
        set(_rsp_resolved "")
        if(IS_ABSOLUTE "${_rsp_candidate}")
            if(EXISTS "${_rsp_candidate}" AND NOT IS_DIRECTORY "${_rsp_candidate}")
                set(_rsp_resolved "${_rsp_candidate}")
            endif()
        elseif(DEFINED QJS_CHECK_COMPILE_DIR AND NOT QJS_CHECK_COMPILE_DIR STREQUAL "")
            if(EXISTS "${QJS_CHECK_COMPILE_DIR}/${_rsp_candidate}"
               AND NOT IS_DIRECTORY "${QJS_CHECK_COMPILE_DIR}/${_rsp_candidate}")
                set(_rsp_resolved "${QJS_CHECK_COMPILE_DIR}/${_rsp_candidate}")
            endif()
        elseif(
            DEFINED QJS_CHECK_TOP_BINARY_DIR
            AND EXISTS "${QJS_CHECK_TOP_BINARY_DIR}/${_rsp_candidate}"
            AND NOT IS_DIRECTORY "${QJS_CHECK_TOP_BINARY_DIR}/${_rsp_candidate}")
            set(_rsp_resolved "${QJS_CHECK_TOP_BINARY_DIR}/${_rsp_candidate}")
        elseif(
            DEFINED QJS_CHECK_BINARY_DIR
            AND EXISTS "${QJS_CHECK_BINARY_DIR}/${_rsp_candidate}"
            AND NOT IS_DIRECTORY "${QJS_CHECK_BINARY_DIR}/${_rsp_candidate}")
            set(_rsp_resolved "${QJS_CHECK_BINARY_DIR}/${_rsp_candidate}")
        elseif(EXISTS "${_rsp_candidate}" AND NOT IS_DIRECTORY "${_rsp_candidate}")
            set(_rsp_resolved "${_rsp_candidate}")
        endif()
        if(_rsp_resolved)
            set(_rsp_loaded TRUE)
            get_filename_component(_rsp_real "${_rsp_resolved}" REALPATH)
            if(NOT _rsp_real IN_LIST _rsp_seen)
                list(APPEND _rsp_seen "${_rsp_real}")
                file(READ "${_rsp_resolved}" _rsp_text)
                separate_arguments(_rsp_toks UNIX_COMMAND "${_rsp_text}")
                if(_rsp_toks)
                    list(APPEND _rsp_queue ${_rsp_toks})
                endif()
            endif()
        endif()
    endif()
    if(NOT _rsp_loaded)
        list(APPEND _expanded_flags "${_f_item}")
    endif()
endwhile()
set(_flags "${_expanded_flags}")

foreach(_flag IN LISTS _flags)
    if(_flag STREQUAL "-O0")
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 requires optimized code generation"
        )
    elseif(_flag MATCHES "^(-mabi=|-fpack-struct|-fshort-enums|-mbranch-protection=)")
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
        )
    elseif(_flag MATCHES "^-fsanitize")
        if(NOT QJS_SANITIZE_NATIVE_VM
           OR NOT
              _flag
              MATCHES
              "^(-fsanitize=(address|undefined|address,undefined|undefined,address)|-fsanitize-trap=undefined)$"
        )
            message(
                FATAL_ERROR
                    "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
            )
        endif()
    elseif(_flag STREQUAL "arm64e" OR _flag MATCHES "^(--target=|-target=)?arm64e($|-)")
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 does not qualify arm64e (pointer authentication)"
        )
    elseif(
        _flag
        MATCHES
        "^(-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant|-ffp-contract=fast|-fno-honor-nans|-fno-honor-infinities|-ffp-model=(fast|aggressive).*|-fapprox-func|-menable-no-infs|-menable-no-nans|-menable-unsafe-fp-math|-mreassociate)$"
    )
        message(
            FATAL_ERROR
                "MACOS_ARM64 forbidden compile option '${_flag}' active on target ${QJS_TARGET_NAME} (${QJS_CHECK_CONFIG}): MACOS_ARM64 requires IEEE double arithmetic, signed zero and NaN semantics"
        )
    endif()
endforeach()
