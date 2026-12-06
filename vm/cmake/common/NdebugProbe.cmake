# Headerless per-configuration NDEBUG probe shared by pregen and native backend
# option checks (CMake 3.20+ compatible). Evaluates C flags, directory
# options/definitions, visible directory LINK_LIBRARIES (including transitive
# INTERFACE targets and evaluable optional dependencies such as
# $<TARGET_NAME_IF_EXISTS:...> and $<TARGET_EXISTS:...>) across both OBJECT and
# STATIC target types. Never re-executes sibling subdirectories; determines by
# declaring directory scope (using IMPORTED_TARGETS on CMake 3.21+ and safe
# scope-based fallback on CMake 3.20) whether an unresolved link item is a plain
# system library or a potentially opaque target, reporting opaque dependencies
# via out_opaque_dep so AUTO can fall back safely while explicit native builds
# defer final ABI verification to the real qjs-core and qjs macro assertions.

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

function(_qjs_ndebug_collect_ancestor_dirs out_var start_dir)
    set(_dirs "")
    set(_cur "${start_dir}")
    while(_cur)
        get_filename_component(_real "${_cur}" REALPATH)
        if(_real IN_LIST _dirs)
            break()
        endif()
        list(APPEND _dirs "${_real}")
        get_directory_property(_parent DIRECTORY "${_cur}" PARENT_DIRECTORY)
        if(_parent AND NOT _parent STREQUAL "${_cur}")
            set(_cur "${_parent}")
        else()
            set(_cur "")
        endif()
    endwhile()
    set(${out_var}
        "${_dirs}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_collect_dir_imported_targets out_var has_exact_var start_dir)
    if(CMAKE_VERSION VERSION_LESS 3.21 OR NOT start_dir)
        set(${out_var}
            ""
            PARENT_SCOPE)
        set(${has_exact_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    set(_imps "")
    set(_seen_dirs "")
    set(_cur "${start_dir}")
    while(_cur)
        get_filename_component(_real "${_cur}" REALPATH)
        if(_real IN_LIST _seen_dirs)
            break()
        endif()
        list(APPEND _seen_dirs "${_real}")
        get_directory_property(_dir_imps DIRECTORY "${_cur}" IMPORTED_TARGETS)
        if(_dir_imps)
            list(APPEND _imps ${_dir_imps})
        endif()
        get_directory_property(_parent DIRECTORY "${_cur}" PARENT_DIRECTORY)
        if(_parent AND NOT _parent STREQUAL "${_cur}")
            set(_cur "${_parent}")
        else()
            set(_cur "")
        endif()
    endwhile()
    if(_imps)
        list(REMOVE_DUPLICATES _imps)
    endif()
    set(${out_var}
        "${_imps}"
        PARENT_SCOPE)
    set(${has_exact_var}
        TRUE
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_is_definitely_non_target_link out_var token)
    if(token STREQUAL ""
       OR token MATCHES "^-"
       OR token MATCHES "[/\\\\]|\\.(a|so|dylib|tbd|lib|dll|framework)$"
       OR token MATCHES "^(debug|optimized|general)$"
       OR token
          MATCHES
          "^(0|1|ON|OFF|TRUE|FALSE|Debug|Release|RelWithDebInfo|MinSizeRel|C|CXX|ASM|STATIC_LIBRARY|OBJECT_LIBRARY|SHARED_LIBRARY|EXECUTABLE|INTERFACE_LIBRARY|AppleClang|Clang|GNU)$"
    )
        set(${out_var}
            TRUE
            PARENT_SCOPE)
    else()
        set(${out_var}
            FALSE
            PARENT_SCOPE)
    endif()
endfunction()

function(_qjs_ndebug_is_known_system_lib out_var token)
    if(token
       MATCHES
       "^(m|c|dl|rt|pthread|z|bz2|lzma|iconv|resolv|util|execinfo|atomic|log|android|sqlite3|System|CoreFoundation|Foundation|Security|AppKit|UIKit|ws2_32|bcrypt|kernel32|user32|advapi32|shell32|ole32)$"
    )
        set(${out_var}
            TRUE
            PARENT_SCOPE)
    else()
        set(${out_var}
            FALSE
            PARENT_SCOPE)
    endif()
endfunction()

function(
    _qjs_ndebug_is_opaque_link_token
    out_var
    token
    in_ancestors
    has_exact
    dir_imported_var
    known_targets_var
    is_target_only)
    if(token STREQUAL "" OR token IN_LIST ${known_targets_var})
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    if(is_target_only)
        # Target-only generator expressions ($<TARGET_NAME_IF_EXISTS:...>,
        # $<TARGET_NAME:...>, $<TARGET_EXISTS:...>) evaluate in the declaring
        # directory scope of the link entry. In ancestor scopes every target is
        # visible here (already in known_targets_var); in foreign/sibling scopes
        # a private IMPORTED target may exist even though it is invisible here.
        if(in_ancestors)
            set(${out_var}
                FALSE
                PARENT_SCOPE)
        elseif(has_exact)
            if(token IN_LIST ${dir_imported_var})
                set(${out_var}
                    TRUE
                    PARENT_SCOPE)
            else()
                set(${out_var}
                    FALSE
                    PARENT_SCOPE)
            endif()
        else()
            set(${out_var}
                TRUE
                PARENT_SCOPE)
        endif()
        return()
    endif()
    _qjs_ndebug_is_definitely_non_target_link(_is_non_tgt "${token}")
    if(_is_non_tgt)
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    if(in_ancestors)
        # In the current directory or any ancestor directory, every visible CMake
        # target is already in known_targets_var. Any remaining bare name without
        # "::" (e.g. sqlite3) is a plain system library name, not a target.
        if(token MATCHES "::")
            set(${out_var}
                TRUE
                PARENT_SCOPE)
        else()
            set(${out_var}
                FALSE
                PARENT_SCOPE)
        endif()
    elseif(has_exact)
        if(token IN_LIST ${dir_imported_var} OR token MATCHES "::")
            set(${out_var}
                TRUE
                PARENT_SCOPE)
        else()
            set(${out_var}
                FALSE
                PARENT_SCOPE)
        endif()
    else()
        _qjs_ndebug_is_known_system_lib(_is_sys "${token}")
        if(_is_sys)
            set(${out_var}
                FALSE
                PARENT_SCOPE)
        else()
            set(${out_var}
                TRUE
                PARENT_SCOPE)
        endif()
    endif()
endfunction()

function(_qjs_ndebug_strip_ignored_link_genex out_var raw_entry)
    set(_s "${raw_entry}")
    if(_s MATCHES [[\$<(LINK_ONLY|INSTALL_INTERFACE):]])
        string(REGEX REPLACE [[\$<(LINK_ONLY|INSTALL_INTERFACE):[^<>]*>]] "" _s "${_s}")
        if(_s MATCHES [[^\$\<(LINK_ONLY|INSTALL_INTERFACE):.*\>$]])
            string(REGEX REPLACE [[^\$\<(LINK_ONLY|INSTALL_INTERFACE):]] "" _rest "${_s}")
            string(LENGTH "${_rest}" _len)
            set(_depth 1)
            set(_pos 0)
            set(_covers_all TRUE)
            while(_pos LESS _len)
                string(SUBSTRING "${_rest}" ${_pos} 1 _ch)
                if(_ch STREQUAL "<")
                    math(EXPR _depth "${_depth} + 1")
                elseif(_ch STREQUAL ">")
                    math(EXPR _depth "${_depth} - 1")
                    if(_depth EQUAL 0)
                        math(EXPR _next_pos "${_pos} + 1")
                        if(_next_pos LESS _len)
                            set(_covers_all FALSE)
                        endif()
                        break()
                    endif()
                endif()
                math(EXPR _pos "${_pos} + 1")
            endwhile()
            if(_covers_all AND _depth EQUAL 0)
                set(_s "")
            endif()
        endif()
    endif()
    set(${out_var}
        "${_s}"
        PARENT_SCOPE)
endfunction()

function(_qjs_ndebug_extract_link_targets out_var raw_links)
    set(_found "")
    foreach(_entry IN LISTS raw_links)
        if(_entry STREQUAL "" OR _entry MATCHES "^::@")
            continue()
        endif()
        _qjs_ndebug_strip_ignored_link_genex(_cleaned "${_entry}")
        if(_cleaned STREQUAL "")
            continue()
        endif()
        if(TARGET "${_cleaned}")
            list(APPEND _found "${_cleaned}")
        elseif(_cleaned MATCHES [[\$<]])
            string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*" _tokens "${_cleaned}")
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

function(
    _qjs_ndebug_filter_link_entries
    out_var
    opaque_var
    raw_links
    stub_targets_var
    existence_targets_var
    in_ancestors
    has_exact
    dir_imported_var)
    set(_kept "")
    set(_opaque "${${opaque_var}}")
    set(_all_visible_targets ${${stub_targets_var}} ${${existence_targets_var}})
    set(_scope_depth 0)
    foreach(_entry IN LISTS ${raw_links})
        if(_entry STREQUAL "")
            continue()
        elseif(_entry MATCHES "^::@\\(")
            math(EXPR _scope_depth "${_scope_depth} + 1")
            continue()
        elseif(_entry STREQUAL "::@")
            if(_scope_depth GREATER 0)
                math(EXPR _scope_depth "${_scope_depth} - 1")
            endif()
            continue()
        endif()
        if(in_ancestors AND _scope_depth EQUAL 0)
            set(_entry_in_ancestors TRUE)
        else()
            set(_entry_in_ancestors FALSE)
        endif()
        if(has_exact AND _scope_depth EQUAL 0)
            set(_entry_has_exact TRUE)
        else()
            set(_entry_has_exact FALSE)
        endif()
        _qjs_ndebug_strip_ignored_link_genex(_no_link_only "${_entry}")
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
            set(_entry_opaque FALSE)
            # Check target-only wrappers in the declaring directory scope:
            # $<TARGET_NAME_IF_EXISTS:...> and $<TARGET_NAME:...> resolve in the
            # declaring scope (so a sibling SDK's private imported target exists
            # there even though it is invisible here).
            string(REGEX MATCHALL [[\$<(TARGET_NAME_IF_EXISTS|TARGET_NAME):[^<>]+>]] _tn_matches
                         "${_no_link_only}")
            foreach(_m IN LISTS _tn_matches)
                string(REGEX REPLACE [[^\$\<(TARGET_NAME_IF_EXISTS|TARGET_NAME):([^<>]+)\>$]] "\\2"
                                     _tname "${_m}")
                _qjs_ndebug_is_opaque_link_token(
                    _tok_opaque
                    "${_tname}"
                    "${_entry_in_ancestors}"
                    "${_entry_has_exact}"
                    "${dir_imported_var}"
                    "${stub_targets_var}"
                    TRUE)
                if(_tok_opaque)
                    set(_entry_opaque TRUE)
                    if(NOT _opaque)
                        set(_opaque "${_tname}")
                    endif()
                endif()
            endforeach()
            string(REGEX MATCHALL [[\$<TARGET_EXISTS:[^<>]+>]] _te_matches "${_no_link_only}")
            foreach(_m IN LISTS _te_matches)
                string(REGEX REPLACE [[^\$\<TARGET_EXISTS:([^<>]+)\>$]] "\\1" _tname "${_m}")
                _qjs_ndebug_is_opaque_link_token(
                    _tok_opaque
                    "${_tname}"
                    "${_entry_in_ancestors}"
                    "${_entry_has_exact}"
                    "${dir_imported_var}"
                    _all_visible_targets
                    TRUE)
                if(_tok_opaque)
                    set(_entry_opaque TRUE)
                    if(NOT _opaque)
                        set(_opaque "${_tname}")
                    endif()
                endif()
            endforeach()
            # Inspect all remaining value tokens inside conditional/wrapper
            # expressions ($<$<CONFIG:...>:...>, $<IF:...,a,b>, $<BUILD_INTERFACE:...>).
            set(_unguarded "${_no_link_only}")
            string(REGEX REPLACE [[\$<TARGET_NAME_IF_EXISTS:[^<>]+>]] "," _unguarded
                                 "${_unguarded}")
            string(REGEX REPLACE [[\$<TARGET_NAME:[^<>]+>]] "," _unguarded "${_unguarded}")
            string(REGEX REPLACE [[\$<TARGET_EXISTS:[^<>]+>]] "," _unguarded "${_unguarded}")
            string(REGEX REPLACE [[\$<TARGET_POLICY:[^<>]+>]] "," _unguarded "${_unguarded}")
            string(REGEX REPLACE [[\$<TARGET_PROPERTY:[^<>]+>]] "," _unguarded "${_unguarded}")
            string(
                REGEX
                REPLACE
                    [[\$<(CONFIG|COMPILE_LANGUAGE|COMPILE_LANG_AND_ID|C_COMPILER_ID|CXX_COMPILER_ID|PLATFORM_ID|LINK_LANGUAGE|LINK_LANG_AND_ID|VERSION_[A-Z_]+|C_COMPILER_VERSION|CXX_COMPILER_VERSION|STREQUAL|IN_LIST):[^<>]*>]]
                    ","
                    _unguarded
                    "${_unguarded}")
            set(_prev_unguarded "")
            while(NOT _unguarded STREQUAL "${_prev_unguarded}")
                set(_prev_unguarded "${_unguarded}")
                string(REGEX REPLACE [[\$<[A-Za-z0-9_]*:]] "," _unguarded "${_unguarded}")
                string(REGEX REPLACE [[\$<[,]*>]] "," _unguarded "${_unguarded}")
                string(REGEX REPLACE "[,]*>:" "," _unguarded "${_unguarded}")
            endwhile()
            string(REGEX REPLACE [=[\$<|[<>]]=] "," _unguarded "${_unguarded}")
            string(REGEX MATCHALL "[^,;]+" _val_parts "${_unguarded}")
            foreach(_tok IN LISTS _val_parts)
                if(_tok MATCHES "^:([^:].*)$")
                    set(_tok "${CMAKE_MATCH_1}")
                elseif(_tok STREQUAL ":")
                    continue()
                endif()
                _qjs_ndebug_is_opaque_link_token(
                    _tok_opaque
                    "${_tok}"
                    "${_entry_in_ancestors}"
                    "${_entry_has_exact}"
                    "${dir_imported_var}"
                    "${stub_targets_var}"
                    FALSE)
                if(_tok_opaque)
                    set(_entry_opaque TRUE)
                    if(NOT _opaque)
                        set(_opaque "${_tok}")
                    endif()
                endif()
            endforeach()
            if(NOT _entry_opaque)
                list(APPEND _kept "${_no_link_only}")
            endif()
        else()
            _qjs_ndebug_is_opaque_link_token(
                _tok_opaque
                "${_no_link_only}"
                "${_entry_in_ancestors}"
                "${_entry_has_exact}"
                "${dir_imported_var}"
                "${stub_targets_var}"
                FALSE)
            if(_tok_opaque AND NOT _opaque)
                set(_opaque "${_no_link_only}")
            endif()
        endif()
    endforeach()
    set(${out_var}
        "${_kept}"
        PARENT_SCOPE)
    set(${opaque_var}
        "${_opaque}"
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
    out_opaque_dep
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

    # Walk directory LINK_LIBRARIES inside the current directory scope so parent
    # INTERFACE libraries and visible IMPORTED targets are mirrored as stubs.
    _qjs_ndebug_extract_link_targets(_queue "${_raw_links}")
    set(_stubs "")
    while(_queue)
        list(POP_FRONT _queue _dep)
        if(_dep STREQUAL "" OR _dep IN_LIST _stubs)
            continue()
        endif()
        list(APPEND _stubs "${_dep}")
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
            _qjs_ndebug_extract_link_targets(_next "${_dep_links}")
            foreach(_n IN LISTS _next)
                if(NOT _n IN_LIST _stubs)
                    list(APPEND _queue "${_n}")
                endif()
            endforeach()
        endif()
    endwhile()

    # Preserve $<TARGET_EXISTS:...> ONLY for targets actually visible to the
    # real caller in the current directory scope (never sibling private targets).
    set(_existence_stubs "")
    foreach(_q IN LISTS _queried_targets)
        if(NOT _q IN_LIST _stubs AND TARGET "${_q}")
            list(APPEND _existence_stubs "${_q}")
        endif()
    endforeach()
    if(_existence_stubs)
        list(REMOVE_DUPLICATES _existence_stubs)
    endif()

    _qjs_ndebug_collect_ancestor_dirs(_ancestor_dirs "${CMAKE_CURRENT_SOURCE_DIR}")

    set(_opaque_dep "")
    set(_empty_imported "")
    _qjs_ndebug_filter_link_entries(
        _root_links
        _opaque_dep
        _raw_links
        _stubs
        _existence_stubs
        TRUE
        FALSE
        _empty_imported)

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
            set(_dep_real_tgt "${_dep}")
            get_target_property(_dep_alias "${_dep}" ALIASED_TARGET)
            if(_dep_alias)
                set(_dep_real_tgt "${_dep_alias}")
            endif()
            get_target_property(_dep_src_dir "${_dep_real_tgt}" SOURCE_DIR)
            set(_dep_in_ancestors FALSE)
            set(_dep_has_exact FALSE)
            set(_dep_dir_imported "")
            if(_dep_src_dir)
                get_filename_component(_dep_src_real "${_dep_src_dir}" REALPATH)
                if(_dep_src_real IN_LIST _ancestor_dirs)
                    set(_dep_in_ancestors TRUE)
                else()
                    _qjs_ndebug_collect_dir_imported_targets(_dep_dir_imported _dep_has_exact
                                                             "${_dep_src_dir}")
                endif()
            endif()
            _qjs_ndebug_filter_link_entries(
                _d_links
                _opaque_dep
                _d_links_raw
                _stubs
                _existence_stubs
                "${_dep_in_ancestors}"
                "${_dep_has_exact}"
                _dep_dir_imported)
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
    foreach(_ex IN LISTS _existence_stubs)
        _qjs_ndebug_escape_item(_ex_esc "${_ex}")
        string(APPEND _inputs_content "add_library(\"${_ex_esc}\" INTERFACE IMPORTED)\n")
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
    set(${out_opaque_dep}
        "${_opaque_dep}"
        PARENT_SCOPE)
endfunction()
