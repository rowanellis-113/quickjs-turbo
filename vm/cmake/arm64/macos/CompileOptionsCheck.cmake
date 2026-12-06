# Deferred generate-time capture of effective C compile options for MACOS_ARM64
# targets (qjs-core and qjs), including transitive INTERFACE library options and
# per-configuration generator expressions.

function(_qjs_macos_arm64_normalize_c_genex out_var raw_value)
    set(_val "${raw_value}")
    # Strip $<LINK_ONLY:...> wrappers which never propagate usage requirements.
    string(REGEX REPLACE [[\$<LINK_ONLY:[^<>]*>]] "" _val "${_val}")
    # Evaluate $<COMPILE_LANGUAGE:...> for C compilation units so file(GENERATE)
    # can resolve enclosing generator expressions cleanly.
    while(_val MATCHES [[\$<COMPILE_LANGUAGE:([^<>]*)>]])
        set(_full "${CMAKE_MATCH_0}")
        string(REPLACE "," ";" _langs "${CMAKE_MATCH_1}")
        if("C" IN_LIST _langs)
            set(_rep "1")
        else()
            set(_rep "0")
        endif()
        string(REPLACE "${_full}" "${_rep}" _val "${_val}")
    endwhile()
    while(_val MATCHES [[\$<COMPILE_LANG_AND_ID:([^,<>]*),([^<>]*)>]])
        set(_full "${CMAKE_MATCH_0}")
        set(_lang "${CMAKE_MATCH_1}")
        set(_ids "${CMAKE_MATCH_2}")
        if(_lang STREQUAL "C")
            set(_rep "$<C_COMPILER_ID:${_ids}>")
        else()
            set(_rep "0")
        endif()
        string(REPLACE "${_full}" "${_rep}" _val "${_val}")
    endwhile()
    set(${out_var}
        "${_val}"
        PARENT_SCOPE)
endfunction()

function(_qjs_macos_arm64_extract_candidate_targets out_var raw_links)
    set(_cleaned "${raw_links}")
    string(REGEX REPLACE [[\$<LINK_ONLY:[^<>]*>]] "" _cleaned "${_cleaned}")
    set(_found "")
    foreach(_entry IN LISTS _cleaned)
        if(_entry STREQUAL "")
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

function(_qjs_macos_arm64_write_target_flags_genex target_name bin_dir src_dir)
    if(NOT TARGET "${target_name}")
        return()
    endif()
    get_directory_property(_dir_opts DIRECTORY "${src_dir}" COMPILE_OPTIONS)
    if(NOT _dir_opts)
        set(_dir_opts "")
    endif()
    get_target_property(_direct_opts "${target_name}" COMPILE_OPTIONS)
    if(NOT _direct_opts)
        set(_direct_opts "")
    endif()
    set(_all_direct_opts "")
    if(_dir_opts)
        list(APPEND _all_direct_opts ${_dir_opts})
    endif()
    if(_direct_opts)
        list(APPEND _all_direct_opts ${_direct_opts})
    endif()
    get_target_property(_root_links "${target_name}" LINK_LIBRARIES)
    if(NOT _root_links)
        set(_root_links "")
    endif()
    _qjs_macos_arm64_normalize_c_genex(_norm_direct "${_all_direct_opts}")
    _qjs_macos_arm64_normalize_c_genex(_norm_root_links "${_root_links}")

    # Discover all candidate targets reachable via LINK_LIBRARIES / INTERFACE_LINK_LIBRARIES.
    _qjs_macos_arm64_extract_candidate_targets(_queue "${_root_links}")
    set(_deps "")
    while(_queue)
        list(POP_FRONT _queue _dep)
        if(_dep STREQUAL "${target_name}" OR _dep IN_LIST _deps)
            continue()
        endif()
        list(APPEND _deps "${_dep}")
        get_target_property(_dep_links "${_dep}" INTERFACE_LINK_LIBRARIES)
        if(_dep_links)
            _qjs_macos_arm64_extract_candidate_targets(_next "${_dep_links}")
            foreach(_n IN LISTS _next)
                if(NOT _n IN_LIST _deps)
                    list(APPEND _queue "${_n}")
                endif()
            endforeach()
        endif()
    endwhile()

    set(_known_configs Debug Release RelWithDebInfo MinSizeRel)
    if(CMAKE_CONFIGURATION_TYPES)
        list(APPEND _known_configs ${CMAKE_CONFIGURATION_TYPES})
    endif()
    if(CMAKE_BUILD_TYPE)
        list(APPEND _known_configs "${CMAKE_BUILD_TYPE}")
    endif()
    list(REMOVE_DUPLICATES _known_configs)

    string(
        CONCAT _content
               "set(QJS_CHECK_CONFIG [======[$<CONFIG>]======])\n"
               "set(QJS_CHECK_C_FLAGS [======[${CMAKE_C_FLAGS}]======])\n"
               "set(QJS_CHECK_DIRECT_OPTIONS [======[${_norm_direct}]======])\n"
               "set(QJS_CHECK_ROOT_LINKS [======[${_norm_root_links}]======])\n")
    foreach(_cfg IN LISTS _known_configs)
        string(TOUPPER "${_cfg}" _ucfg)
        if(_ucfg)
            string(APPEND _content
                   "set(QJS_CHECK_C_FLAGS_${_ucfg} [======[${CMAKE_C_FLAGS_${_ucfg}}]======])\n")
        endif()
    endforeach()

    string(APPEND _content "set(QJS_CHECK_DEP_NAMES")
    foreach(_dep IN LISTS _deps)
        string(APPEND _content " [======[${_dep}]======]")
    endforeach()
    string(APPEND _content ")\n")

    set(_idx 0)
    foreach(_dep IN LISTS _deps)
        get_target_property(_dep_opts "${_dep}" INTERFACE_COMPILE_OPTIONS)
        if(NOT _dep_opts)
            set(_dep_opts "")
        endif()
        get_target_property(_dep_links "${_dep}" INTERFACE_LINK_LIBRARIES)
        if(NOT _dep_links)
            set(_dep_links "")
        endif()
        _qjs_macos_arm64_normalize_c_genex(_norm_dep_opts "${_dep_opts}")
        _qjs_macos_arm64_normalize_c_genex(_norm_dep_links "${_dep_links}")
        string(APPEND _content
               "set(QJS_CHECK_DEP_OPTS_${_idx} [======[${_norm_dep_opts}]======])\n"
               "set(QJS_CHECK_DEP_LINKS_${_idx} [======[${_norm_dep_links}]======])\n")
        math(EXPR _idx "${_idx} + 1")
    endforeach()

    file(
        GENERATE
        OUTPUT "${bin_dir}/generated/aarch64-vm/flags-${target_name}-$<CONFIG>.cmake"
        CONTENT "${_content}")
endfunction()

function(_qjs_macos_arm64_generate_flag_checks)
    get_property(_bin_dir GLOBAL PROPERTY QJS_MACOS_ARM64_FLAG_CHECK_BIN)
    get_property(_src_dir GLOBAL PROPERTY QJS_MACOS_ARM64_FLAG_CHECK_SRC)
    _qjs_macos_arm64_write_target_flags_genex(qjs-core "${_bin_dir}" "${_src_dir}")
    _qjs_macos_arm64_write_target_flags_genex(qjs "${_bin_dir}" "${_src_dir}")
endfunction()

function(qjs_macos_arm64_register_flag_checks)
    set(_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CheckCompileOptions.cmake")
    set_property(GLOBAL PROPERTY QJS_MACOS_ARM64_FLAG_CHECK_BIN "${CMAKE_CURRENT_BINARY_DIR}")
    set_property(GLOBAL PROPERTY QJS_MACOS_ARM64_FLAG_CHECK_SRC "${CMAKE_CURRENT_SOURCE_DIR}")
    add_custom_target(
        qjs-macos-arm64-flags-check-core
        COMMAND
            "${CMAKE_COMMAND}"
            "-DQJS_FLAGS_FILE=${CMAKE_CURRENT_BINARY_DIR}/generated/aarch64-vm/flags-qjs-core-$<CONFIG>.cmake"
            "-DQJS_TARGET_NAME=qjs-core" -P "${_script}"
        COMMENT "Verify MACOS_ARM64 effective compile options for qjs-core")
    add_dependencies(qjs-core qjs-macos-arm64-flags-check-core)

    add_custom_target(
        qjs-macos-arm64-flags-check-lib
        COMMAND
            "${CMAKE_COMMAND}"
            "-DQJS_FLAGS_FILE=${CMAKE_CURRENT_BINARY_DIR}/generated/aarch64-vm/flags-qjs-$<CONFIG>.cmake"
            "-DQJS_TARGET_NAME=qjs" -P "${_script}"
        COMMENT "Verify MACOS_ARM64 effective compile options for qjs")
    add_dependencies(qjs qjs-macos-arm64-flags-check-lib)

    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _qjs_macos_arm64_generate_flag_checks)
endfunction()
