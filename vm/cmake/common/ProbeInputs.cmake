# Shared directory/interface compile-context helpers for ABI try_compile probes.
# Preserves full COMPILE_OPTIONS, COMPILE_DEFINITIONS, INCLUDE_DIRECTORIES, and
# LINK_LIBRARIES interface SYSTEM include directories across try_compile without
# CMake CMAKE_FLAGS semicolon list splitting.

function(
    _qjs_collect_probe_context
    out_options
    out_defs
    out_dir_includes
    out_target_includes
    out_system_includes
    out_has_target_genex)
    get_directory_property(_options COMPILE_OPTIONS)
    get_directory_property(_defs COMPILE_DEFINITIONS)
    get_directory_property(_dir_includes INCLUDE_DIRECTORIES)
    get_directory_property(_dir_is_system SYSTEM)
    get_directory_property(_link_libs LINK_LIBRARIES)

    set(_target_includes "")
    set(_system_includes "")
    if(_dir_is_system AND _dir_includes)
        list(APPEND _system_includes ${_dir_includes})
        set(_dir_includes "")
    endif()

    set(_queue ${_link_libs})
    set(_visited "")
    while(_queue)
        list(POP_FRONT _queue _lib)
        if(NOT TARGET "${_lib}")
            continue()
        endif()
        if("${_lib}" IN_LIST _visited)
            continue()
        endif()
        list(APPEND _visited "${_lib}")

        get_target_property(_t_opts "${_lib}" INTERFACE_COMPILE_OPTIONS)
        if(_t_opts)
            list(APPEND _options ${_t_opts})
        endif()
        get_target_property(_t_defs "${_lib}" INTERFACE_COMPILE_DEFINITIONS)
        if(_t_defs)
            list(APPEND _defs ${_t_defs})
        endif()
        get_target_property(_t_sys "${_lib}" SYSTEM)
        get_target_property(_t_inc "${_lib}" INTERFACE_INCLUDE_DIRECTORIES)
        get_target_property(_t_sys_inc "${_lib}" INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
        if(NOT _t_sys_inc)
            set(_t_sys_inc "")
        endif()
        if(_t_inc)
            foreach(_d IN LISTS _t_inc)
                if(_t_sys OR "${_d}" IN_LIST _t_sys_inc)
                    list(APPEND _system_includes "${_d}")
                else()
                    list(APPEND _target_includes "${_d}")
                endif()
            endforeach()
        endif()
        foreach(_d IN LISTS _t_sys_inc)
            if(NOT "${_d}" IN_LIST _system_includes)
                list(APPEND _system_includes "${_d}")
            endif()
        endforeach()
        get_target_property(_t_deps "${_lib}" INTERFACE_LINK_LIBRARIES)
        if(_t_deps)
            list(APPEND _queue ${_t_deps})
        endif()
    endwhile()

    if("${_options};${_defs};${_dir_includes};${_target_includes};${_system_includes}" MATCHES
       [[\$<TARGET_]])
        set(_has_target_genex TRUE)
    else()
        set(_has_target_genex FALSE)
    endif()

    set(${out_options}
        "${_options}"
        PARENT_SCOPE)
    set(${out_defs}
        "${_defs}"
        PARENT_SCOPE)
    set(${out_dir_includes}
        "${_dir_includes}"
        PARENT_SCOPE)
    set(${out_target_includes}
        "${_target_includes}"
        PARENT_SCOPE)
    set(${out_system_includes}
        "${_system_includes}"
        PARENT_SCOPE)
    set(${out_has_target_genex}
        "${_has_target_genex}"
        PARENT_SCOPE)
endfunction()

function(_qjs_write_probe_inputs out_file options_var definitions_var includes_var
         system_includes_var)
    set(_content "")
    foreach(_pair
            "QJS_PROBE_OPTIONS:${options_var}" "QJS_PROBE_DEFINITIONS:${definitions_var}"
            "QJS_PROBE_INCLUDES:${includes_var}" "QJS_PROBE_SYSTEM_INCLUDES:${system_includes_var}")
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
