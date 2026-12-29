# Headerless per-configuration NDEBUG probe shared by pregen and native backend
# option checks (CMake 3.20+ compatible). Evaluates C flags, directory
# options/definitions, visible directory LINK_LIBRARIES (including transitive
# INTERFACE targets and evaluable optional dependencies such as
# $<TARGET_NAME_IF_EXISTS:...> and $<TARGET_EXISTS:...>) across both OBJECT and
# STATIC target types. Never re-executes sibling subdirectories and never uses
# CMake 3.21+ directory properties; resolves link items strictly by declaring
# directory scope (ancestor scope has exhaustive TARGET visibility so non-target
# bare names are plain system libraries, while unresolved sibling/foreign-scope
# items are conservatively reported as opaque via out_opaque_dep so AUTO falls
# back safely and explicit native builds defer to real qjs-core/qjs assertions).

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

function(_qjs_ndebug_collect_ancestor_bin_dirs out_var start_bin_dir)
    set(_bins "")
    set(_cur "${start_bin_dir}")
    get_filename_component(_top_src_real "${CMAKE_SOURCE_DIR}" REALPATH)
    get_filename_component(_top_bin_real "${CMAKE_BINARY_DIR}" REALPATH)
    while(_cur)
        get_filename_component(_cur_real "${_cur}" REALPATH)
        if(_cur_real IN_LIST _bins)
            break()
        endif()
        list(APPEND _bins "${_cur_real}")
        if(_cur_real STREQUAL "${_top_bin_real}")
            break()
        endif()
        get_directory_property(_parent_src DIRECTORY "${_cur}" PARENT_DIRECTORY)
        if(NOT _parent_src)
            break()
        endif()
        get_filename_component(_parent_src_real "${_parent_src}" REALPATH)
        if(_parent_src_real STREQUAL "${_top_src_real}")
            set(_cur "${CMAKE_BINARY_DIR}")
            continue()
        endif()
        set(_next_bin "")
        # Prefer the filesystem parent build directory matching _parent_src_real
        # so two add_subdirectory(src bld_a) / add_subdirectory(src bld_b)
        # instances of the same source directory resolve to the exact enclosing
        # build directory.
        set(_fs "${_cur}")
        while(TRUE)
            get_filename_component(_fs_parent "${_fs}" DIRECTORY)
            if(NOT _fs_parent OR _fs_parent STREQUAL "${_fs}")
                break()
            endif()
            set(_fs "${_fs_parent}")
            if(EXISTS "${_fs}/CMakeFiles")
                get_directory_property(_fs_src DIRECTORY "${_fs}" SOURCE_DIR)
                if(_fs_src)
                    get_filename_component(_fs_src_real "${_fs_src}" REALPATH)
                    if(_fs_src_real STREQUAL "${_parent_src_real}")
                        set(_next_bin "${_fs}")
                        break()
                    endif()
                endif()
            endif()
            get_filename_component(_fs_real "${_fs}" REALPATH)
            if(_fs_real STREQUAL "${_top_bin_real}")
                break()
            endif()
        endwhile()
        if(NOT _next_bin)
            get_directory_property(_def_bin DIRECTORY "${_parent_src}" BINARY_DIR)
            if(_def_bin)
                set(_next_bin "${_def_bin}")
            endif()
        endif()
        set(_cur "${_next_bin}")
    endwhile()
    set(${out_var}
        "${_bins}"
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

function(
    _qjs_ndebug_is_verified_target_in_scope
    out_var
    token
    in_ancestors
    decl_bin_real
    ancestor_bins_var
    known_targets_var)
    if(token STREQUAL "" OR NOT token IN_LIST ${known_targets_var})
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    if(in_ancestors)
        # In the current build directory or an ancestor build directory, verify
        # that token is actually visible in decl_bin_real and NOT a directory-
        # private IMPORTED or private ALIAS target declared only in a strict
        # descendant (e.g. sub/ between root/ and vm/).
        list(FIND ${ancestor_bins_var} "${decl_bin_real}" _decl_idx)
        if(_decl_idx LESS 0)
            set(${out_var}
                FALSE
                PARENT_SCOPE)
            return()
        endif()
        if(_decl_idx EQUAL 0)
            set(${out_var}
                TRUE
                PARENT_SCOPE)
            return()
        endif()
        get_target_property(_tok_alias "${token}" ALIASED_TARGET)
        set(_tok_real "${token}")
        if(_tok_alias)
            set(_tok_real "${_tok_alias}")
        endif()
        get_target_property(_tok_imported "${_tok_real}" IMPORTED)
        if(NOT _tok_imported)
            set(${out_var}
                TRUE
                PARENT_SCOPE)
            return()
        endif()
        get_target_property(_tok_global "${_tok_real}" IMPORTED_GLOBAL)
        if(_tok_global)
            set(${out_var}
                TRUE
                PARENT_SCOPE)
            return()
        endif()
        if(_tok_alias)
            # An ALIAS to a non-GLOBAL IMPORTED target is scoped to the alias's
            # own declaring directory (which CMake does not expose separately from
            # the aliased target's BINARY_DIR); cannot prove it is visible in a
            # strict ancestor decl_bin_real.
            set(${out_var}
                FALSE
                PARENT_SCOPE)
            return()
        endif()
        get_target_property(_tok_bin "${_tok_real}" BINARY_DIR)
        if(_tok_bin)
            get_filename_component(_tok_bin_real "${_tok_bin}" REALPATH)
            list(FIND ${ancestor_bins_var} "${_tok_bin_real}" _tok_idx)
            if(NOT _tok_idx LESS _decl_idx)
                set(${out_var}
                    TRUE
                    PARENT_SCOPE)
                return()
            endif()
        endif()
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    # In a sibling/foreign declaring build directory (not an ancestor of the
    # current directory), a target visible in the current directory (even a
    # normal or IMPORTED GLOBAL target, or a second add_subdirectory() build
    # instance of the same source directory) can be shadowed by a same-named
    # directory-private IMPORTED or ALIAS target in decl_bin_real. Only confirm
    # identity when token is NOT an ALIAS and was defined in the exact same
    # BINARY_DIR (unique per add_subdirectory configuration instance).
    if(NOT decl_bin_real)
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    get_target_property(_tok_alias "${token}" ALIASED_TARGET)
    if(_tok_alias)
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    get_target_property(_tok_bin "${token}" BINARY_DIR)
    if(_tok_bin)
        get_filename_component(_tok_bin_real "${_tok_bin}" REALPATH)
        if(_tok_bin_real STREQUAL "${decl_bin_real}")
            set(${out_var}
                TRUE
                PARENT_SCOPE)
            return()
        endif()
    endif()
    set(${out_var}
        FALSE
        PARENT_SCOPE)
endfunction()

function(
    _qjs_ndebug_is_opaque_link_token
    out_var
    token
    in_ancestors
    decl_bin_real
    ancestor_bins_var
    known_targets_var
    is_target_only)
    if(token STREQUAL "")
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    _qjs_ndebug_is_verified_target_in_scope(
        _is_verified "${token}" "${in_ancestors}" "${decl_bin_real}" "${ancestor_bins_var}"
        "${known_targets_var}")
    if(_is_verified)
        set(${out_var}
            FALSE
            PARENT_SCOPE)
        return()
    endif()
    if(TARGET "${token}")
        # A target named "${token}" exists in the current directory scope, yet
        # could not be verified as visible/identical in decl_bin_real (e.g. a
        # private IMPORTED/ALIAS target declared only in a strict descendant
        # between decl_bin_real and the current directory, or a same-named target
        # from another build directory instance). Treat conservatively as opaque.
        set(${out_var}
            TRUE
            PARENT_SCOPE)
        return()
    endif()
    if(is_target_only)
        # Target-only generator expressions ($<TARGET_NAME_IF_EXISTS:...>,
        # $<TARGET_NAME:...>, $<TARGET_EXISTS:...>) evaluate in the declaring
        # directory scope of the link entry. In ancestor scopes when no target
        # of this name exists here either, it is absent in decl_bin_real too;
        # in sibling/foreign scopes a private target may still exist there.
        if(in_ancestors)
            set(${out_var}
                FALSE
                PARENT_SCOPE)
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
        # target is visible here. Any remaining bare name without "::" (e.g.
        # sqlite3) is a plain system library name, not a target.
        if(token MATCHES "::")
            set(${out_var}
                TRUE
                PARENT_SCOPE)
        else()
            set(${out_var}
                FALSE
                PARENT_SCOPE)
        endif()
    else()
        # In a sibling/foreign directory scope, CMake provides no exhaustive
        # query for private IMPORTED and private ALIAS targets (which may bear
        # any bare name or shadow a same-named target in the caller's scope).
        # Treat any unverified non-flag, non-path link item conservatively as opaque.
        set(${out_var}
            TRUE
            PARENT_SCOPE)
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

function(_qjs_ndebug_extract_link_targets out_var raw_links in_ancestors decl_bin_real
         ancestor_bins_var)
    set(_found "")
    set(_scope_depth 0)
    foreach(_entry IN LISTS raw_links)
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
        if(_scope_depth EQUAL 0)
            set(_entry_decl_bin "${decl_bin_real}")
        else()
            set(_entry_decl_bin "")
        endif()
        _qjs_ndebug_strip_ignored_link_genex(_cleaned "${_entry}")
        if(_cleaned STREQUAL "")
            continue()
        endif()
        set(_candidates "")
        if(TARGET "${_cleaned}")
            list(APPEND _candidates "${_cleaned}")
        elseif(_cleaned MATCHES [[\$<]])
            string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*" _tokens "${_cleaned}")
            foreach(_tok IN LISTS _tokens)
                if(TARGET "${_tok}")
                    list(APPEND _candidates "${_tok}")
                endif()
            endforeach()
        endif()
        foreach(_cand IN LISTS _candidates)
            set(_cand_list "${_cand}")
            _qjs_ndebug_is_verified_target_in_scope(
                _cand_ok "${_cand}" "${_entry_in_ancestors}" "${_entry_decl_bin}"
                "${ancestor_bins_var}" _cand_list)
            if(_cand_ok)
                list(APPEND _found "${_cand}")
            endif()
        endforeach()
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
    decl_bin_real
    ancestor_bins_var)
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
        if(_scope_depth EQUAL 0)
            set(_entry_decl_bin "${decl_bin_real}")
        else()
            set(_entry_decl_bin "")
        endif()
        _qjs_ndebug_strip_ignored_link_genex(_no_link_only "${_entry}")
        if(_no_link_only STREQUAL "")
            continue()
        endif()
        _qjs_ndebug_is_verified_target_in_scope(
            _is_verified_direct "${_no_link_only}" "${_entry_in_ancestors}" "${_entry_decl_bin}"
            "${ancestor_bins_var}" "${stub_targets_var}")
        if(_is_verified_direct)
            list(APPEND _kept "${_no_link_only}")
        elseif(_no_link_only MATCHES [[\$<]])
            _qjs_ndebug_is_external_target_genex(_is_ext "${_no_link_only}")
            if(_is_ext)
                continue()
            endif()
            set(_entry_opaque FALSE)
            # Check target-only wrappers in the declaring build directory scope:
            # $<TARGET_NAME_IF_EXISTS:...> and $<TARGET_NAME:...> resolve in the
            # declaring scope (so a sibling SDK's private imported/alias target
            # or a descendant-only target may differ from the current scope).
            string(REGEX MATCHALL [[\$<(TARGET_NAME_IF_EXISTS|TARGET_NAME):[^<>]+>]] _tn_matches
                         "${_no_link_only}")
            foreach(_m IN LISTS _tn_matches)
                string(REGEX REPLACE [[^\$\<(TARGET_NAME_IF_EXISTS|TARGET_NAME):([^<>]+)\>$]] "\\2"
                                     _tname "${_m}")
                _qjs_ndebug_is_opaque_link_token(
                    _tok_opaque
                    "${_tname}"
                    "${_entry_in_ancestors}"
                    "${_entry_decl_bin}"
                    "${ancestor_bins_var}"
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
                    "${_entry_decl_bin}"
                    "${ancestor_bins_var}"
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
                    "${_entry_decl_bin}"
                    "${ancestor_bins_var}"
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
                "${_entry_decl_bin}"
                "${ancestor_bins_var}"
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

    _qjs_ndebug_collect_ancestor_bin_dirs(_ancestor_bins "${CMAKE_CURRENT_BINARY_DIR}")
    get_filename_component(_cur_bin_real "${CMAKE_CURRENT_BINARY_DIR}" REALPATH)

    # Walk directory LINK_LIBRARIES inside the current directory scope so parent
    # INTERFACE libraries and scope-verified targets are mirrored as stubs.
    _qjs_ndebug_extract_link_targets(_queue "${_raw_links}" TRUE "${_cur_bin_real}" _ancestor_bins)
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
            set(_dep_real_tgt "${_dep}")
            get_target_property(_dep_alias "${_dep}" ALIASED_TARGET)
            if(_dep_alias)
                set(_dep_real_tgt "${_dep_alias}")
            endif()
            get_target_property(_dep_bin_dir "${_dep_real_tgt}" BINARY_DIR)
            set(_dep_in_ancestors FALSE)
            set(_dep_bin_real "")
            if(_dep_bin_dir)
                get_filename_component(_dep_bin_real "${_dep_bin_dir}" REALPATH)
                if(_dep_bin_real IN_LIST _ancestor_bins)
                    set(_dep_in_ancestors TRUE)
                endif()
            endif()
            _qjs_ndebug_extract_link_targets(_next "${_dep_links}" "${_dep_in_ancestors}"
                                             "${_dep_bin_real}" _ancestor_bins)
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

    set(_opaque_dep "")
    _qjs_ndebug_filter_link_entries(
        _root_links
        _opaque_dep
        _raw_links
        _stubs
        _existence_stubs
        TRUE
        "${_cur_bin_real}"
        _ancestor_bins)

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
            get_target_property(_dep_bin_dir "${_dep_real_tgt}" BINARY_DIR)
            set(_dep_in_ancestors FALSE)
            set(_dep_bin_real "")
            if(_dep_bin_dir)
                get_filename_component(_dep_bin_real "${_dep_bin_dir}" REALPATH)
                if(_dep_bin_real IN_LIST _ancestor_bins)
                    set(_dep_in_ancestors TRUE)
                endif()
            endif()
            _qjs_ndebug_filter_link_entries(
                _d_links
                _opaque_dep
                _d_links_raw
                _stubs
                _existence_stubs
                "${_dep_in_ancestors}"
                "${_dep_bin_real}"
                _ancestor_bins)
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
        "    file(\n"
        "        GENERATE\n"
        "        OUTPUT \"\${CMAKE_CURRENT_BINARY_DIR}/compile-options-\${_t}-\$<CONFIG>.txt\"\n"
        "        CONTENT \"\$<TARGET_PROPERTY:COMPILE_OPTIONS>\"\n"
        "        CONDITION \$<COMPILE_LANGUAGE:C> TARGET \${_t})\n"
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
    set(_eval_options "")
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
        file(GLOB _stale_opt_files "${_probe_root}/bld-${_dir_slug}/compile-options-*.txt")
        if(_stale_opt_files)
            file(REMOVE ${_stale_opt_files})
        endif()
        unset(QJS_NDEBUG_PROBE_RESULT CACHE)
        try_compile(
            QJS_NDEBUG_PROBE_RESULT "${_probe_root}/bld-${_dir_slug}"
            "${_probe_src}" qjs_ndebug_probe __qjs_internal_ndebug_lib
            CMAKE_FLAGS ${_cmake_flags})
        file(GLOB _opt_files "${_probe_root}/bld-${_dir_slug}/compile-options-*.txt")
        foreach(_of IN LISTS _opt_files)
            file(READ "${_of}" _of_text)
            if(NOT "${_of_text}" STREQUAL "")
                list(APPEND _eval_options ${_of_text})
            endif()
        endforeach()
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
    if(ARGC GREATER 7)
        set(${ARGV7}
            "${_eval_options}"
            PARENT_SCOPE)
    endif()
endfunction()

function(qjs_peek_pregen_expect_debug out_expect_debug manifest_path ptr_size)
    set(_exp 0)
    if(EXISTS "${manifest_path}")
        file(READ "${manifest_path}" _manifest_json)
        string(
            JSON
            _dbg_val
            ERROR_VARIABLE
            _dbg_err
            GET
            "${_manifest_json}"
            debug_build)
        if(NOT _dbg_err)
            if(_dbg_val STREQUAL "ON")
                set(_exp 1)
            else()
                set(_exp 0)
            endif()
        else()
            get_filename_component(_bundle_dir "${manifest_path}" DIRECTORY)
            string(JSON _file_count ERROR_VARIABLE _fc_err LENGTH "${_manifest_json}" files)
            if(NOT _fc_err AND _file_count GREATER 0)
                set(_layout_rel "")
                set(_header_rel "")
                math(EXPR _last_idx "${_file_count} - 1")
                foreach(_i RANGE 0 ${_last_idx})
                    string(
                        JSON
                        _rel
                        ERROR_VARIABLE
                        _rel_err
                        MEMBER
                        "${_manifest_json}"
                        files
                        ${_i})
                    if(NOT _rel_err)
                        if(_rel MATCHES "(^|/)layout\\.json$" AND NOT _layout_rel)
                            set(_layout_rel "${_rel}")
                        elseif(_rel MATCHES "(^|/)interpreter-private-abi\\.h$" AND NOT _header_rel)
                            set(_header_rel "${_rel}")
                        endif()
                    endif()
                endforeach()
                set(_abi_rel "")
                if(_layout_rel)
                    set(_abi_rel "${_layout_rel}")
                elseif(_header_rel)
                    set(_abi_rel "${_header_rel}")
                endif()
                if(_abi_rel AND EXISTS "${_bundle_dir}/${_abi_rel}")
                    file(READ "${_bundle_dir}/${_abi_rel}" _abi_text)
                    set(_js_string_size "")
                    if(_abi_rel MATCHES "layout\\.json$")
                        string(
                            JSON
                            _js_string_size
                            ERROR_VARIABLE
                            _sz_err
                            GET
                            "${_abi_text}"
                            sizes
                            JSString)
                        if(_sz_err)
                            set(_js_string_size "")
                        endif()
                    else()
                        string(REGEX MATCH
                                     "#define[ \t]+QJS_ABI_SIZE_JSString[ \t]+\\(?([0-9]+)\\)?"
                                     _abi_match "${_abi_text}")
                        if(_abi_match)
                            set(_js_string_size "${CMAKE_MATCH_1}")
                        endif()
                    endif()
                    if(ptr_size STREQUAL "4")
                        if(_js_string_size STREQUAL "24")
                            set(_exp 1)
                        endif()
                    else()
                        if(_js_string_size STREQUAL "40")
                            set(_exp 1)
                        endif()
                    endif()
                endif()
            endif()
        endif()
    endif()
    set(${out_expect_debug}
        "${_exp}"
        PARENT_SCOPE)
endfunction()
