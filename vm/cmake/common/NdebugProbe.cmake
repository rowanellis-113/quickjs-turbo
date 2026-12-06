# Headerless per-configuration NDEBUG probe shared by pregen and native backend
# option checks. Evaluates C flags, directory options/definitions, and directory
# LINK_LIBRARIES (including transitive INTERFACE, directory-scoped IMPORTED
# targets in sibling SDK subdirectories, and target-existence queries such as
# $<TARGET_EXISTS:...> and $<TARGET_NAME_IF_EXISTS:...>) across both OBJECT and
# STATIC target types, without emulating parent header include search paths.

function(_qjs_ndebug_is_external_target_genex out_var raw_item)
    set(_stripped "${raw_item}")
    # Preserve target generator expressions that CMake can evaluate inside the
    # probe project (self-target properties and target-existence / name queries).
    string(REGEX REPLACE [[\$<TARGET_PROPERTY:[^,<>]+>]] "" _stripped "${_stripped}")
    string(REGEX REPLACE [[\$<TARGET_NAME_IF_EXISTS:[^<>]+>]] "" _stripped "${_stripped}")
    string(REGEX REPLACE [[\$<TARGET_EXISTS:[^<>]+>]] "" _stripped "${_stripped}")
    string(REGEX REPLACE [[\$<TARGET_NAME:[^<>]+>]] "" _stripped "${_stripped}")
    string(REGEX REPLACE [[\$<TARGET_POLICY:[^<>]+>]] "" _stripped "${_stripped}")
    if(_stripped MATCHES [[\$<TARGET_]])
        set(${out_var}
            TRUE
            PARENT_SCOPE)
    else()
        set(${out_var}
            FALSE
            PARENT_SCOPE)
    endif()
endfunction()

function(_qjs_ndebug_filter_options out_var options_list)
    set(_filtered "")
    set(_skip_next FALSE)
    foreach(_item IN LISTS ${options_list})
        if(_skip_next)
            set(_skip_next FALSE)
            continue()
        endif()
        if(_item STREQUAL "-include"
           OR _item STREQUAL "-imacros"
           OR _item STREQUAL "/FI")
            set(_skip_next TRUE)
            continue()
        elseif(_item MATCHES "^-(include|imacros)" OR _item MATCHES "^/FI")
            continue()
        endif()
        _qjs_ndebug_is_external_target_genex(_is_ext "${_item}")
        if(_is_ext)
            continue()
        endif()
        if(_item MATCHES "^SHELL:(.*)$")
            separate_arguments(_shell_args UNIX_COMMAND "${CMAKE_MATCH_1}")
            set(_shell_kept "")
            set(_shell_skip FALSE)
            foreach(_tok IN LISTS _shell_args)
                if(_shell_skip)
                    set(_shell_skip FALSE)
                    continue()
                endif()
                if(_tok STREQUAL "-include"
                   OR _tok STREQUAL "-imacros"
                   OR _tok STREQUAL "/FI")
                    set(_shell_skip TRUE)
                    continue()
                elseif(_tok MATCHES "^-(include|imacros)" OR _tok MATCHES "^/FI")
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

function(_qjs_ndebug_filter_definitions out_var defs_list)
    set(_filtered "")
    foreach(_item IN LISTS ${defs_list})
        if(_item STREQUAL "")
            continue()
        endif()
        _qjs_ndebug_is_external_target_genex(_is_ext "${_item}")
        if(NOT _is_ext)
            list(APPEND _filtered "${_item}")
        endif()
    endforeach()
    set(${out_var}
        "${_filtered}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_filter_c_flags_str out_var raw_flags)
    if(NOT "${raw_flags}" MATCHES "(^|[ \t])(-include|-imacros|/FI)")
        set(${out_var}
            "${raw_flags}"
            PARENT_SCOPE)
        return()
    endif()
    separate_arguments(_toks UNIX_COMMAND "${raw_flags}")
    _qjs_ndebug_filter_options(_kept _toks)
    list(JOIN _kept " " _joined)
    set(${out_var}
        "${_joined}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_escape_item out_var raw_item)
    string(REPLACE "\\" "\\\\" _e "${raw_item}")
    string(REPLACE "\"" "\\\"" _e "${_e}")
    string(REPLACE "\$" "\\\$" _e "${_e}")
    string(REPLACE ";" "\\;" _e "${_e}")
    set(${out_var}
        "${_e}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_is_dir_ancestor out_var candidate_dir child_dir)
    get_filename_component(_cand "${candidate_dir}" REALPATH)
    get_filename_component(_cur "${child_dir}" REALPATH)
    set(_guard 0)
    while(_cur AND _guard LESS 64)
        math(EXPR _guard "${_guard} + 1")
        if(_cur STREQUAL _cand)
            set(${out_var}
                TRUE
                PARENT_SCOPE)
            return()
        endif()
        get_filename_component(_parent "${_cur}" DIRECTORY)
        if(_parent STREQUAL _cur)
            break()
        endif()
        set(_cur "${_parent}")
    endwhile()
    set(${out_var}
        FALSE
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_find_import_owner out_dir_var out_found_var target_name start_dir)
    set(_cur "${start_dir}")
    set(_guard 0)
    while(
        _cur
        AND EXISTS "${_cur}"
        AND _guard LESS 32)
        math(EXPR _guard "${_guard} + 1")
        get_directory_property(_d_imps DIRECTORY "${_cur}" IMPORTED_TARGETS)
        if(_d_imps AND "${target_name}" IN_LIST _d_imps)
            set(${out_dir_var}
                "${_cur}"
                PARENT_SCOPE)
            set(${out_found_var}
                TRUE
                PARENT_SCOPE)
            return()
        endif()
        get_directory_property(_parent DIRECTORY "${_cur}" PARENT_DIRECTORY)
        if(NOT _parent OR _parent STREQUAL _cur)
            break()
        endif()
        set(_cur "${_parent}")
    endwhile()
    set(${out_dir_var}
        ""
        PARENT_SCOPE)
    set(${out_found_var}
        FALSE
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_collect_queried_targets out_var raw_list)
    set(_acc "${${out_var}}")
    foreach(_item IN LISTS ${raw_list})
        if(NOT _item MATCHES [[\$<TARGET_EXISTS:]])
            continue()
        endif()
        string(REGEX MATCHALL [[\$<TARGET_EXISTS:[^<>]+>]] _matches "${_item}")
        foreach(_m IN LISTS _matches)
            string(REGEX REPLACE [[^\$\<TARGET_EXISTS:([^<>]+)\>$]] "\\1" _qname "${_m}")
            if(_qname)
                list(APPEND _acc "${_qname}")
            endif()
        endforeach()
    endforeach()
    if(_acc)
        list(REMOVE_DUPLICATES _acc)
    endif()
    set(${out_var}
        "${_acc}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_extract_link_targets out_var raw_links)
    set(_cleaned "${raw_links}")
    string(REGEX REPLACE [[\$<LINK_ONLY:[^<>]*>]] "" _cleaned "${_cleaned}")
    set(_found "")
    foreach(_entry IN LISTS _cleaned)
        if(_entry STREQUAL "" OR _entry MATCHES "^::@")
            continue()
        endif()
        if(TARGET "${_entry}")
            list(APPEND _found "${_entry}")
        elseif(_entry MATCHES [[\$<]])
            string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*" _tokens "${_entry}")
            foreach(_tok IN LISTS _tokens)
                if(TARGET "${_tok}")
                    list(APPEND _found "${_tok}")
                endif()
            endforeach()
        endif()
    endforeach()
    if(_found)
        list(REMOVE_DUPLICATES _found)
    endif()
    set(${out_var}
        "${_found}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_detect_opaque_import_dirs out_dirs_var dep_links dep_src_dir)
    if(NOT dep_src_dir OR NOT EXISTS "${dep_src_dir}")
        return()
    endif()
    set(_acc "${${out_dirs_var}}")
    foreach(_entry IN LISTS dep_links)
        if(_entry STREQUAL "" OR _entry MATCHES "^::@")
            continue()
        endif()
        string(REGEX REPLACE [[\$<LINK_ONLY:[^<>]*>]] "" _clean "${_entry}")
        if(_clean STREQUAL "")
            continue()
        endif()
        string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*" _tokens "${_clean}")
        foreach(_tok IN LISTS _tokens)
            if(TARGET "${_tok}")
                continue()
            endif()
            _qjs_ndebug_find_import_owner(_owner_dir _is_priv "${_tok}" "${dep_src_dir}")
            if(_is_priv AND _owner_dir)
                _qjs_ndebug_is_dir_ancestor(_is_anc "${_owner_dir}" "${CMAKE_CURRENT_SOURCE_DIR}")
                if(NOT _is_anc)
                    list(APPEND _acc "${_owner_dir}")
                endif()
            endif()
        endforeach()
    endforeach()
    if(_acc)
        list(REMOVE_DUPLICATES _acc)
    endif()
    set(${out_dirs_var}
        "${_acc}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_filter_link_entries out_var raw_links stub_targets_var)
    set(_kept "")
    foreach(_entry IN LISTS ${raw_links})
        if(_entry STREQUAL "" OR _entry MATCHES "^::@")
            continue()
        endif()
        string(REGEX REPLACE [[\$<LINK_ONLY:[^<>]*>]] "" _no_link_only "${_entry}")
        if(_no_link_only STREQUAL "")
            continue()
        endif()
        if(_no_link_only IN_LIST ${stub_targets_var})
            list(APPEND _kept "${_no_link_only}")
        elseif(_no_link_only MATCHES [[\$<]])
            _qjs_ndebug_is_external_target_genex(_is_ext "${_no_link_only}")
            if(NOT _is_ext)
                list(APPEND _kept "${_no_link_only}")
            endif()
        endif()
    endforeach()
    set(${out_var}
        "${_kept}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_append_quoted_list out_var list_var)
    set(_buf "${${out_var}}")
    foreach(_item IN LISTS ${list_var})
        _qjs_ndebug_escape_item(_esc "${_item}")
        string(APPEND _buf " \"${_esc}\"")
    endforeach()
    set(${out_var}
        "${_buf}"
        PARENT_SCOPE)
endfunction()

function(
    qjs_probe_effective_ndebug
    out_ok
    out_failed_cfg
    probe_slug
    expect_debug
    configs
    is_multi)
    get_directory_property(_raw_options COMPILE_OPTIONS)
    get_directory_property(_raw_defs COMPILE_DEFINITIONS)
    get_directory_property(_raw_links LINK_LIBRARIES)
    _qjs_ndebug_filter_options(_options _raw_options)
    _qjs_ndebug_filter_definitions(_definitions _raw_defs)

    # Collect target-existence queries ($<TARGET_EXISTS:...>) from directory
    # options, definitions, and link expressions as well as visited targets.
    set(_queried_targets "")
    _qjs_ndebug_collect_queried_targets(_queried_targets _options)
    _qjs_ndebug_collect_queried_targets(_queried_targets _definitions)
    _qjs_ndebug_collect_queried_targets(_queried_targets _raw_links)

    # Walk directory LINK_LIBRARIES inside the current directory scope.
    # If any visited target links a private non-GLOBAL IMPORTED target from a
    # sibling SDK subdirectory, record that defining directory in _opaque_dirs
    # so the probe loads it via add_subdirectory(... EXCLUDE_FROM_ALL) and
    # preserves the private target's real compile definitions/options.
    _qjs_ndebug_extract_link_targets(_queue "${_raw_links}")
    set(_stubs "")
    set(_opaque_dirs "")
    set(_visited_src_dirs "${CMAKE_CURRENT_SOURCE_DIR}")
    while(_queue)
        list(POP_FRONT _queue _dep)
        if(_dep STREQUAL "" OR _dep IN_LIST _stubs)
            continue()
        endif()
        list(APPEND _stubs "${_dep}")
        get_target_property(_dep_src_dir "${_dep}" SOURCE_DIR)
        if(_dep_src_dir AND EXISTS "${_dep_src_dir}")
            list(APPEND _visited_src_dirs "${_dep_src_dir}")
        endif()
        get_target_property(_dep_opts_q "${_dep}" INTERFACE_COMPILE_OPTIONS)
        if(_dep_opts_q)
            _qjs_ndebug_collect_queried_targets(_queried_targets _dep_opts_q)
        endif()
        get_target_property(_dep_defs_q "${_dep}" INTERFACE_COMPILE_DEFINITIONS)
        if(_dep_defs_q)
            _qjs_ndebug_collect_queried_targets(_queried_targets _dep_defs_q)
        endif()
        get_target_property(_dep_links "${_dep}" INTERFACE_LINK_LIBRARIES)
        if(_dep_links)
            _qjs_ndebug_collect_queried_targets(_queried_targets _dep_links)
            _qjs_ndebug_detect_opaque_import_dirs(_opaque_dirs "${_dep_links}" "${_dep_src_dir}")
            _qjs_ndebug_extract_link_targets(_next "${_dep_links}")
            foreach(_n IN LISTS _next)
                if(NOT _n IN_LIST _stubs)
                    list(APPEND _queue "${_n}")
                endif()
            endforeach()
        endif()
    endwhile()
    if(_visited_src_dirs)
        list(REMOVE_DUPLICATES _visited_src_dirs)
    endif()

    # Prune nested subdirectories already covered by an ancestor in _opaque_dirs.
    set(_pruned_opaque_dirs "")
    foreach(_d IN LISTS _opaque_dirs)
        set(_covered FALSE)
        foreach(_other IN LISTS _opaque_dirs)
            if(NOT _other STREQUAL _d)
                _qjs_ndebug_is_dir_ancestor(_is_anc "${_other}" "${_d}")
                if(_is_anc)
                    set(_covered TRUE)
                    break()
                endif()
            endif()
        endforeach()
        if(NOT _covered)
            list(APPEND _pruned_opaque_dirs "${_d}")
        endif()
    endforeach()
    set(_opaque_dirs "${_pruned_opaque_dirs}")

    # Partition _stubs into targets defined inside _opaque_dirs (created natively
    # by add_subdirectory(... EXCLUDE_FROM_ALL)) vs targets mirrored as stubs.
    set(_opaque_stubs "")
    set(_plain_stubs "")
    foreach(_dep IN LISTS _stubs)
        set(_in_opaque FALSE)
        get_target_property(_dep_src_dir "${_dep}" SOURCE_DIR)
        if(_dep_src_dir)
            foreach(_odir IN LISTS _opaque_dirs)
                _qjs_ndebug_is_dir_ancestor(_is_anc "${_odir}" "${_dep_src_dir}")
                if(_is_anc)
                    set(_in_opaque TRUE)
                    break()
                endif()
            endforeach()
        endif()
        if(_in_opaque)
            list(APPEND _opaque_stubs "${_dep}")
        else()
            list(APPEND _plain_stubs "${_dep}")
        endif()
    endforeach()

    # Resolve $<TARGET_EXISTS:...> visibility in the real project so targets
    # queried only for existence (e.g. SDK::feature) remain visible in the probe.
    set(_existence_stubs "")
    foreach(_q IN LISTS _queried_targets)
        if(_q IN_LIST _stubs)
            continue()
        endif()
        set(_exists_in_real FALSE)
        if(TARGET "${_q}")
            set(_exists_in_real TRUE)
        else()
            foreach(_vdir IN LISTS _visited_src_dirs)
                _qjs_ndebug_find_import_owner(_q_owner _q_found "${_q}" "${_vdir}")
                if(_q_found)
                    set(_exists_in_real TRUE)
                    break()
                endif()
            endforeach()
        endif()
        if(_exists_in_real)
            list(APPEND _existence_stubs "${_q}")
        endif()
    endforeach()
    if(_existence_stubs)
        list(REMOVE_DUPLICATES _existence_stubs)
    endif()

    _qjs_ndebug_filter_link_entries(_root_links _raw_links _stubs)

    set(_probe_root "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${probe_slug}")
    set(_probe_src "${_probe_root}/src")
    file(MAKE_DIRECTORY "${_probe_src}")
    set(_probe_pre_inputs "${_probe_root}/pre_inputs.cmake")
    set(_probe_post_inputs "${_probe_root}/post_inputs.cmake")

    set(_pre_content "set(QJS_PROBE_OPTIONS")
    _qjs_ndebug_append_quoted_list(_pre_content _options)
    string(APPEND _pre_content ")\nset(QJS_PROBE_DEFINITIONS")
    _qjs_ndebug_append_quoted_list(_pre_content _definitions)
    string(APPEND _pre_content ")\nset(QJS_PROBE_ROOT_LINKS")
    _qjs_ndebug_append_quoted_list(_pre_content _root_links)
    string(APPEND _pre_content ")\n")

    foreach(_dep IN LISTS _plain_stubs)
        _qjs_ndebug_escape_item(_dep_esc "${_dep}")
        string(APPEND _pre_content "add_library(\"${_dep_esc}\" INTERFACE IMPORTED)\n")
    endforeach()

    # Load sibling SDK subdirectories that own private IMPORTED dependencies.
    set(_odir_idx 0)
    foreach(_odir IN LISTS _opaque_dirs)
        _qjs_ndebug_escape_item(_odir_esc "${_odir}")
        string(
            APPEND
            _pre_content
            "add_subdirectory(\"${_odir_esc}\" \"\${CMAKE_CURRENT_BINARY_DIR}/_qjs_sdk_${_odir_idx}\" EXCLUDE_FROM_ALL)\n"
        )
        math(EXPR _odir_idx "${_odir_idx} + 1")
    endforeach()
    file(WRITE "${_probe_pre_inputs}" "${_pre_content}")

    # Populate stub properties and existence-only targets after opaque
    # subdirectories have created their real targets (avoiding target collisions).
    set(_post_content "")
    foreach(_ex IN LISTS _existence_stubs)
        _qjs_ndebug_escape_item(_ex_esc "${_ex}")
        string(
            APPEND
            _post_content
            "if(NOT TARGET \"${_ex_esc}\")\n    add_library(\"${_ex_esc}\" INTERFACE IMPORTED)\nendif()\n"
        )
    endforeach()
    foreach(_dep IN LISTS _plain_stubs)
        _qjs_ndebug_escape_item(_dep_esc "${_dep}")
        get_target_property(_d_opts_raw "${_dep}" INTERFACE_COMPILE_OPTIONS)
        if(_d_opts_raw)
            _qjs_ndebug_filter_options(_d_opts _d_opts_raw)
            if(_d_opts)
                string(APPEND _post_content
                       "set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_COMPILE_OPTIONS")
                _qjs_ndebug_append_quoted_list(_post_content _d_opts)
                string(APPEND _post_content ")\n")
            endif()
        endif()
        get_target_property(_d_defs_raw "${_dep}" INTERFACE_COMPILE_DEFINITIONS)
        if(_d_defs_raw)
            _qjs_ndebug_filter_definitions(_d_defs _d_defs_raw)
            if(_d_defs)
                string(APPEND _post_content
                       "set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_COMPILE_DEFINITIONS")
                _qjs_ndebug_append_quoted_list(_post_content _d_defs)
                string(APPEND _post_content ")\n")
            endif()
        endif()
        get_target_property(_d_links_raw "${_dep}" INTERFACE_LINK_LIBRARIES)
        if(_d_links_raw)
            _qjs_ndebug_filter_link_entries(_d_links _d_links_raw _stubs)
            if(_d_links)
                string(APPEND _post_content
                       "set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_LINK_LIBRARIES")
                _qjs_ndebug_append_quoted_list(_post_content _d_links)
                string(APPEND _post_content ")\n")
            endif()
        endif()
    endforeach()
    # For targets created natively by opaque subdirectories, sync any filtered
    # INTERFACE_COMPILE_OPTIONS / INTERFACE_COMPILE_DEFINITIONS (e.g. added by
    # the parent after add_subdirectory(sdk)) while preserving their real
    # INTERFACE_LINK_LIBRARIES pointing to the directory's private IMPORTED targets.
    foreach(_dep IN LISTS _opaque_stubs)
        _qjs_ndebug_escape_item(_dep_esc "${_dep}")
        get_target_property(_d_opts_raw "${_dep}" INTERFACE_COMPILE_OPTIONS)
        if(_d_opts_raw)
            _qjs_ndebug_filter_options(_d_opts _d_opts_raw)
            string(
                APPEND
                _post_content
                "if(TARGET \"${_dep_esc}\")\n    set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_COMPILE_OPTIONS"
            )
            _qjs_ndebug_append_quoted_list(_post_content _d_opts)
            string(APPEND _post_content ")\nendif()\n")
        endif()
        get_target_property(_d_defs_raw "${_dep}" INTERFACE_COMPILE_DEFINITIONS)
        if(_d_defs_raw)
            _qjs_ndebug_filter_definitions(_d_defs _d_defs_raw)
            string(
                APPEND
                _post_content
                "if(TARGET \"${_dep_esc}\")\n    set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_COMPILE_DEFINITIONS"
            )
            _qjs_ndebug_append_quoted_list(_post_content _d_defs)
            string(APPEND _post_content ")\nendif()\n")
        endif()
    endforeach()
    file(WRITE "${_probe_post_inputs}" "${_post_content}")

    file(
        WRITE "${_probe_src}/CMakeLists.txt"
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(qjs_ndebug_probe LANGUAGES C)\n"
        "include(\"\${QJS_PROBE_PRE_INPUTS}\")\n"
        "include(\"\${QJS_PROBE_POST_INPUTS}\")\n"
        "add_library(__qjs_internal_ndebug_obj OBJECT ndebug_probe_obj.c)\n"
        "add_library(__qjs_internal_ndebug_lib STATIC ndebug_probe_lib.c \$<TARGET_OBJECTS:__qjs_internal_ndebug_obj>)\n"
        "foreach(_t IN ITEMS __qjs_internal_ndebug_obj __qjs_internal_ndebug_lib)\n"
        "    if(QJS_PROBE_OPTIONS)\n"
        "        target_compile_options(\${_t} PRIVATE \${QJS_PROBE_OPTIONS})\n"
        "    endif()\n"
        "    if(QJS_PROBE_DEFINITIONS)\n"
        "        target_compile_definitions(\${_t} PRIVATE \${QJS_PROBE_DEFINITIONS})\n"
        "    endif()\n"
        "    if(QJS_PROBE_ROOT_LINKS)\n"
        "        target_link_libraries(\${_t} PRIVATE \${QJS_PROBE_ROOT_LINKS})\n"
        "    endif()\n"
        "    target_compile_definitions(\${_t} PRIVATE QJS_PROBE_EXPECT_DEBUG=\${QJS_PROBE_EXPECT_DEBUG})\n"
        "endforeach()\n")
    set(_probe_c_body
        "#if QJS_PROBE_EXPECT_DEBUG\n"
        "#ifdef NDEBUG\n"
        "#error Expected NDEBUG undefined (40-byte JSString layout)\n"
        "#endif\n"
        "#else\n"
        "#ifndef NDEBUG\n"
        "#error Expected NDEBUG defined (24-byte JSString layout)\n"
        "#endif\n"
        "#endif\n")
    string(CONCAT _probe_c_src ${_probe_c_body})
    file(WRITE "${_probe_src}/ndebug_probe_obj.c"
         "${_probe_c_src}typedef int qjs_ndebug_probe_obj_ok;\n")
    file(WRITE "${_probe_src}/ndebug_probe_lib.c"
         "${_probe_c_src}typedef int qjs_ndebug_probe_lib_ok;\n")

    _qjs_ndebug_filter_c_flags_str(_probe_c_flags "${CMAKE_C_FLAGS}")

    set(_all_ok TRUE)
    set(_failed_cfg "")
    cmake_policy(PUSH)
    if(POLICY CMP0137)
        cmake_policy(SET CMP0137 NEW)
    endif()
    foreach(_cfg IN LISTS configs)
        if(NOT is_multi AND _cfg STREQUAL "__QJS_DEFAULT__")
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
            "-DCMAKE_C_FLAGS:STRING=${_probe_c_flags}"
            "-DQJS_PROBE_PRE_INPUTS:FILEPATH=${_probe_pre_inputs}"
            "-DQJS_PROBE_POST_INPUTS:FILEPATH=${_probe_post_inputs}"
            "-DQJS_PROBE_EXPECT_DEBUG:STRING=${expect_debug}")
        if(is_multi)
            list(APPEND _cmake_flags "-DCMAKE_CONFIGURATION_TYPES:STRING=${_cfg_arg}")
        else()
            list(APPEND _cmake_flags "-DCMAKE_BUILD_TYPE:STRING=${_cfg_arg}")
        endif()
        if(_upper)
            _qjs_ndebug_filter_c_flags_str(_probe_cfg_flags "${CMAKE_C_FLAGS_${_upper}}")
            list(APPEND _cmake_flags "-DCMAKE_C_FLAGS_${_upper}:STRING=${_probe_cfg_flags}")
        endif()
        if(CMAKE_TOOLCHAIN_FILE)
            list(APPEND _cmake_flags "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}")
        endif()
        foreach(
            _var
            CMAKE_C_COMPILER_TARGET
            CMAKE_SYSROOT
            CMAKE_SYSTEM_PROCESSOR
            CMAKE_PREFIX_PATH
            CMAKE_MODULE_PATH
            ANDROID_ABI
            ANDROID_PLATFORM
            ANDROID_STL
            ANDROID_NDK
            CMAKE_ANDROID_NDK
            CMAKE_ANDROID_ARCH_ABI
            CMAKE_ANDROID_API)
            if(DEFINED ${_var} AND NOT "${${_var}}" STREQUAL "")
                list(APPEND _cmake_flags "-D${_var}:STRING=${${_var}}")
            endif()
        endforeach()
        if(APPLE)
            list(APPEND _cmake_flags "-DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}"
                 "-DCMAKE_OSX_SYSROOT:STRING=${CMAKE_OSX_SYSROOT}"
                 "-DCMAKE_OSX_DEPLOYMENT_TARGET:STRING=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
        unset(QJS_NDEBUG_PROBE_RESULT CACHE)
        try_compile(
            QJS_NDEBUG_PROBE_RESULT "${_probe_root}/bld-${_dir_slug}"
            "${_probe_src}" qjs_ndebug_probe __qjs_internal_ndebug_lib
            CMAKE_FLAGS ${_cmake_flags})
        if(NOT QJS_NDEBUG_PROBE_RESULT)
            set(_all_ok FALSE)
            set(_failed_cfg "${_cfg_label}")
            break()
        endif()
    endforeach()
    cmake_policy(POP)

    set(${out_ok}
        "${_all_ok}"
        PARENT_SCOPE)
    set(${out_failed_cfg}
        "${_failed_cfg}"
        PARENT_SCOPE)
endfunction()
