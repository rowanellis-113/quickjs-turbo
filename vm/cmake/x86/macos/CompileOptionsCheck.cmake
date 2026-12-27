# Generate-time capture of effective C compile options for MACOS_X86_64 targets
# (qjs-core and qjs).
# - On CMake 3.27+, queries the CMake File API codemodel-v2 so CheckCompileOptions
#   inspects every actual C compileGroup (including per-source-file options).
# - On all CMake 3.20+ versions, uses deferred file(GENERATE ... CONDITION
#   $<COMPILE_LANGUAGE:C> TARGET <tgt>) with single-argument
#   $<TARGET_PROPERTY:COMPILE_OPTIONS> plus per-source COMPILE_OPTIONS/COMPILE_FLAGS
#   (TARGET_DIRECTORY <tgt>), evaluating directory options, target options,
#   transitive INTERFACE/IMPORTED targets, per-source options, per-configuration
#   expressions, and $<TARGET_PROPERTY:TYPE> natively in target+language context.

function(_qjs_macos_x86_write_target_flag_file target_name bin_dir top_bin_dir)
    if(NOT TARGET "${target_name}")
        return()
    endif()
    get_property(_known_configs GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_CONFIGS)
    get_property(_vm_c_flags GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_C_FLAGS)

    get_target_property(_srcs "${target_name}" SOURCES)
    set(_sf_opts "")
    set(_sf_flags "")
    if(_srcs)
        foreach(_sf IN LISTS _srcs)
            if(_sf MATCHES [[^\$<TARGET_OBJECTS:]])
                continue()
            endif()
            set(_sf_path "${_sf}")
            set(_sf_cond "")
            if(_sf MATCHES [[^\$\<(.+):([^:<>]+\.[cC])\>$]])
                set(_sf_cond "${CMAKE_MATCH_1}")
                set(_sf_path "${CMAKE_MATCH_2}")
            elseif(_sf MATCHES [[^\$<]] OR NOT _sf MATCHES "\\.[cC]$")
                continue()
            endif()
            get_source_file_property(_o "${_sf_path}" TARGET_DIRECTORY "${target_name}"
                                                                       COMPILE_OPTIONS)
            if(_o)
                if(_sf_cond)
                    list(APPEND _sf_opts "$<${_sf_cond}:${_o}>")
                else()
                    list(APPEND _sf_opts ${_o})
                endif()
            endif()
            get_source_file_property(_f "${_sf_path}" TARGET_DIRECTORY "${target_name}"
                                                                       COMPILE_FLAGS)
            if(_f)
                if(_sf_cond)
                    list(APPEND _sf_flags "$<${_sf_cond}:${_f}>")
                else()
                    list(APPEND _sf_flags "${_f}")
                endif()
            endif()
        endforeach()
    endif()

    if(CMAKE_GENERATOR MATCHES "Makefiles")
        set(_compile_dir "${bin_dir}")
    else()
        set(_compile_dir "${top_bin_dir}")
    endif()

    string(
        CONCAT _content
               "set(QJS_CHECK_CONFIG [======[$<CONFIG>]======])\n"
               "set(QJS_CHECK_COMPILE_DIR [======[${_compile_dir}]======])\n"
               "set(QJS_CHECK_BINARY_DIR [======[${bin_dir}]======])\n"
               "set(QJS_CHECK_TOP_BINARY_DIR [======[${top_bin_dir}]======])\n"
               "set(QJS_CHECK_C_FLAGS [======[${_vm_c_flags}]======])\n"
               "set(QJS_CHECK_OPTIONS [======[$<TARGET_PROPERTY:COMPILE_OPTIONS>]======])\n"
               "set(QJS_CHECK_SOURCE_OPTIONS [======[${_sf_opts}]======])\n"
               "set(QJS_CHECK_SOURCE_FLAGS [======[${_sf_flags}]======])\n")
    foreach(_cfg IN LISTS _known_configs)
        string(TOUPPER "${_cfg}" _ucfg)
        if(_ucfg)
            get_property(_vm_cfg_flags GLOBAL PROPERTY "QJS_MACOS_X86_FLAG_CHECK_C_FLAGS_${_ucfg}")
            string(APPEND _content
                   "set(QJS_CHECK_C_FLAGS_${_ucfg} [======[${_vm_cfg_flags}]======])\n")
        endif()
    endforeach()

    set(_flags_file "${bin_dir}/generated/macos-x86-abi/flags-${target_name}-$<CONFIG>.cmake")
    file(
        GENERATE
        OUTPUT "${_flags_file}"
        CONTENT "${_content}"
        CONDITION $<COMPILE_LANGUAGE:C> TARGET "${target_name}")
endfunction()

function(_qjs_macos_x86_generate_flag_checks)
    get_property(_bin_dir GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_BIN)
    get_property(_top_bin_dir GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_TOP_BIN)
    _qjs_macos_x86_write_target_flag_file(qjs-core "${_bin_dir}" "${_top_bin_dir}")
    _qjs_macos_x86_write_target_flag_file(qjs "${_bin_dir}" "${_top_bin_dir}")
endfunction()

function(qjs_macos_x86_register_flag_checks)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
        cmake_file_api(QUERY API_VERSION 1 CODEMODEL 2)
    endif()
    set(_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CheckCompileOptions.cmake")
    set(_launcher "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/check-c-compile-options.sh")
    set_property(GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_BIN "${CMAKE_CURRENT_BINARY_DIR}")
    set_property(GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_TOP_BIN "${CMAKE_BINARY_DIR}")
    set_property(GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_C_FLAGS "${CMAKE_C_FLAGS}")
    set(_known_configs Debug Release RelWithDebInfo MinSizeRel)
    if(CMAKE_CONFIGURATION_TYPES)
        list(APPEND _known_configs ${CMAKE_CONFIGURATION_TYPES})
    endif()
    if(CMAKE_BUILD_TYPE)
        list(APPEND _known_configs "${CMAKE_BUILD_TYPE}")
    endif()
    list(REMOVE_DUPLICATES _known_configs)
    set_property(GLOBAL PROPERTY QJS_MACOS_X86_FLAG_CHECK_CONFIGS "${_known_configs}")
    foreach(_cfg IN LISTS _known_configs)
        string(TOUPPER "${_cfg}" _ucfg)
        if(_ucfg)
            set_property(GLOBAL PROPERTY "QJS_MACOS_X86_FLAG_CHECK_C_FLAGS_${_ucfg}"
                                         "${CMAKE_C_FLAGS_${_ucfg}}")
        endif()
    endforeach()

    if(CMAKE_GENERATOR MATCHES "Makefiles")
        set(_check_work_dir "${CMAKE_CURRENT_BINARY_DIR}")
    else()
        set(_check_work_dir "${CMAKE_BINARY_DIR}")
    endif()

    set(_san_ok FALSE)
    if(QJS_SANITIZE_NATIVE_VM OR _qjs_san_native_ok)
        set(_san_ok TRUE)
    endif()

    foreach(_pair "qjs-core:qjs-macos-x86-flags-check-core" "qjs:qjs-macos-x86-flags-check-lib")
        string(REPLACE ":" ";" _parts "${_pair}")
        list(GET _parts 0 _target_name)
        list(GET _parts 1 _check_target)
        set(_flags_file
            "${CMAKE_CURRENT_BINARY_DIR}/generated/macos-x86-abi/flags-${_target_name}-$<CONFIG>.cmake"
        )
        add_custom_target(
            "${_check_target}"
            COMMAND
                "${CMAKE_COMMAND}" "-DQJS_FLAGS_FILE=${_flags_file}"
                "-DQJS_TARGET_NAME=${_target_name}" "-DQJS_SANITIZE_NATIVE_VM=$<BOOL:${_san_ok}>" -P
                "${_script}"
            WORKING_DIRECTORY "${_check_work_dir}"
            COMMENT "Verify MACOS_X86_64 effective compile options for ${_target_name}")
        add_dependencies("${_target_name}" "${_check_target}")
        get_target_property(_existing_launch "${_target_name}" RULE_LAUNCH_COMPILE)
        set(_san_env "")
        if(_san_ok)
            set(_san_env "QJS_SANITIZE_NATIVE_VM=1 ")
        endif()
        if(_existing_launch)
            set(_launch_cmd
                "${_san_env}/bin/sh \"${_launcher}\" ${_target_name} ${_existing_launch}")
        else()
            set(_launch_cmd "${_san_env}/bin/sh \"${_launcher}\" ${_target_name}")
        endif()
        set_target_properties("${_target_name}" PROPERTIES RULE_LAUNCH_COMPILE "${_launch_cmd}")
    endforeach()

    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _qjs_macos_x86_generate_flag_checks)
endfunction()
