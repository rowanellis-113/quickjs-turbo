# Headerless per-configuration NDEBUG probe shared by pregen and native backend
# option checks. Evaluates C flags, directory options/definitions, and directory
# LINK_LIBRARIES (including transitive INTERFACE, directory-scoped IMPORTED
# targets, and evaluable optional dependencies like $<TARGET_NAME_IF_EXISTS:...>)
# across both OBJECT and STATIC target types, without emulating parent header
# include search paths.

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

function(_qjs_ndebug_collect_dir_imports out_var start_dir)
    set(_imps "")
    set(_cur "${start_dir}")
    set(_guard 0)
    while(
        _cur
        AND EXISTS "${_cur}"
        AND _guard LESS 32)
        math(EXPR _guard "${_guard} + 1")
        get_directory_property(_d_imps DIRECTORY "${_cur}" IMPORTED_TARGETS)
        if(_d_imps)
            list(APPEND _imps ${_d_imps})
        endif()
        get_directory_property(_parent DIRECTORY "${_cur}" PARENT_DIRECTORY)
        if(NOT _parent OR _parent STREQUAL _cur)
            break()
        endif()
        set(_cur "${_parent}")
    endwhile()
    if(_imps)
        list(REMOVE_DUPLICATES _imps)
    endif()
    set(${out_var}
        "${_imps}"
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

function(_qjs_ndebug_filter_link_entries out_var placeholders_var raw_links stub_targets_var
         private_imports_var)
    set(_kept "")
    set(_placeholders "${${placeholders_var}}")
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
            if(_is_ext)
                continue()
            endif()
            # Ensure any unguarded private directory-scoped IMPORTED target (or
            # namespaced target) referenced inside this generator expression has
            # an empty placeholder stub so try_compile never hits a dangling
            # target error. Tokens inside $<TARGET_NAME_IF_EXISTS:...> or
            # $<TARGET_EXISTS:...> are intentionally optional and must stay absent
            # when not in stub_targets_var.
            set(_unguarded "${_no_link_only}")
            string(REGEX REPLACE [[\$<TARGET_NAME_IF_EXISTS:[^<>]+>]] "" _unguarded "${_unguarded}")
            string(REGEX REPLACE [[\$<TARGET_EXISTS:[^<>]+>]] "" _unguarded "${_unguarded}")
            string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*" _tokens "${_unguarded}")
            foreach(_tok IN LISTS _tokens)
                if(NOT _tok IN_LIST ${stub_targets_var})
                    if(_tok IN_LIST ${private_imports_var} OR _tok MATCHES "::")
                        list(APPEND _placeholders "${_tok}")
                    endif()
                endif()
            endforeach()
            list(APPEND _kept "${_no_link_only}")
        endif()
    endforeach()
    if(_placeholders)
        list(REMOVE_DUPLICATES _placeholders)
    endif()
    set(${out_var}
        "${_kept}"
        PARENT_SCOPE)
    set(${placeholders_var}
        "${_placeholders}"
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

    # Walk directory LINK_LIBRARIES inside the current directory scope so parent
    # INTERFACE libraries and visible IMPORTED targets are mirrored as stubs.
    # For each visited target, also record directory-scoped IMPORTED targets from
    # its defining SOURCE_DIR so private sibling SDK dependencies never become
    # dangling references in the isolated probe project.
    _qjs_ndebug_extract_link_targets(_queue "${_raw_links}")
    set(_stubs "")
    set(_private_imports "")
    _qjs_ndebug_collect_dir_imports(_cur_dir_imports "${CMAKE_CURRENT_SOURCE_DIR}")
    if(_cur_dir_imports)
        list(APPEND _private_imports ${_cur_dir_imports})
    endif()
    while(_queue)
        list(POP_FRONT _queue _dep)
        if(_dep STREQUAL "" OR _dep IN_LIST _stubs)
            continue()
        endif()
        list(APPEND _stubs "${_dep}")
        get_target_property(_dep_src_dir "${_dep}" SOURCE_DIR)
        if(_dep_src_dir)
            _qjs_ndebug_collect_dir_imports(_dep_dir_imps "${_dep_src_dir}")
            if(_dep_dir_imps)
                list(APPEND _private_imports ${_dep_dir_imps})
            endif()
        endif()
        get_target_property(_dep_links "${_dep}" INTERFACE_LINK_LIBRARIES)
        if(_dep_links)
            _qjs_ndebug_extract_link_targets(_next "${_dep_links}")
            foreach(_n IN LISTS _next)
                if(NOT _n IN_LIST _stubs)
                    list(APPEND _queue "${_n}")
                endif()
            endforeach()
        endif()
    endwhile()
    if(_private_imports)
        list(REMOVE_DUPLICATES _private_imports)
    endif()

    set(_placeholders "")
    _qjs_ndebug_filter_link_entries(_root_links _placeholders _raw_links _stubs _private_imports)

    set(_stub_props_content "")
    foreach(_dep IN LISTS _stubs)
        _qjs_ndebug_escape_item(_dep_esc "${_dep}")
        get_target_property(_d_opts_raw "${_dep}" INTERFACE_COMPILE_OPTIONS)
        if(_d_opts_raw)
            _qjs_ndebug_filter_options(_d_opts _d_opts_raw)
            if(_d_opts)
                string(APPEND _stub_props_content
                       "set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_COMPILE_OPTIONS")
                _qjs_ndebug_append_quoted_list(_stub_props_content _d_opts)
                string(APPEND _stub_props_content ")\n")
            endif()
        endif()
        get_target_property(_d_defs_raw "${_dep}" INTERFACE_COMPILE_DEFINITIONS)
        if(_d_defs_raw)
            _qjs_ndebug_filter_definitions(_d_defs _d_defs_raw)
            if(_d_defs)
                string(APPEND _stub_props_content
                       "set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_COMPILE_DEFINITIONS")
                _qjs_ndebug_append_quoted_list(_stub_props_content _d_defs)
                string(APPEND _stub_props_content ")\n")
            endif()
        endif()
        get_target_property(_d_links_raw "${_dep}" INTERFACE_LINK_LIBRARIES)
        if(_d_links_raw)
            _qjs_ndebug_filter_link_entries(_d_links _placeholders _d_links_raw _stubs
                                            _private_imports)
            if(_d_links)
                string(APPEND _stub_props_content
                       "set_property(TARGET \"${_dep_esc}\" PROPERTY INTERFACE_LINK_LIBRARIES")
                _qjs_ndebug_append_quoted_list(_stub_props_content _d_links)
                string(APPEND _stub_props_content ")\n")
            endif()
        endif()
    endforeach()

    set(_probe_root "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${probe_slug}")
    set(_probe_src "${_probe_root}/src")
    file(MAKE_DIRECTORY "${_probe_src}")
    set(_probe_inputs "${_probe_root}/inputs.cmake")

    set(_inputs_content "set(QJS_PROBE_OPTIONS")
    _qjs_ndebug_append_quoted_list(_inputs_content _options)
    string(APPEND _inputs_content ")\nset(QJS_PROBE_DEFINITIONS")
    _qjs_ndebug_append_quoted_list(_inputs_content _definitions)
    string(APPEND _inputs_content ")\nset(QJS_PROBE_ROOT_LINKS")
    _qjs_ndebug_append_quoted_list(_inputs_content _root_links)
    string(APPEND _inputs_content ")\n")

    foreach(_dep IN LISTS _stubs)
        _qjs_ndebug_escape_item(_dep_esc "${_dep}")
        string(APPEND _inputs_content "add_library(\"${_dep_esc}\" INTERFACE IMPORTED)\n")
    endforeach()
    foreach(_ph IN LISTS _placeholders)
        if(NOT _ph IN_LIST _stubs)
            _qjs_ndebug_escape_item(_ph_esc "${_ph}")
            string(APPEND _inputs_content "add_library(\"${_ph_esc}\" INTERFACE IMPORTED)\n")
        endif()
    endforeach()
    string(APPEND _inputs_content "${_stub_props_content}")
    file(WRITE "${_probe_inputs}" "${_inputs_content}")

    file(
        WRITE "${_probe_src}/CMakeLists.txt"
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(qjs_ndebug_probe LANGUAGES C)\n"
        "include(\"\${QJS_PROBE_INPUTS}\")\n"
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
            "-DQJS_PROBE_INPUTS:FILEPATH=${_probe_inputs}"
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
