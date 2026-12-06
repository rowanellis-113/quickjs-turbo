# Generate-time capture of effective C compile options for MACOS_ARM64 targets
# (qjs-core and qjs). Using file(GENERATE ... CONDITION $<COMPILE_LANGUAGE:C>
# TARGET <tgt>) with single-argument $<TARGET_PROPERTY:COMPILE_OPTIONS> lets
# CMake itself evaluate directory options, target options, transitive INTERFACE
# and directory-scoped IMPORTED targets, per-configuration expressions, and
# target-property expressions such as $<TARGET_PROPERTY:TYPE>.

function(_qjs_macos_arm64_register_target_flag_check target_name check_target script)
    set(_known_configs Debug Release RelWithDebInfo MinSizeRel)
    if(CMAKE_CONFIGURATION_TYPES)
        list(APPEND _known_configs ${CMAKE_CONFIGURATION_TYPES})
    endif()
    if(CMAKE_BUILD_TYPE)
        list(APPEND _known_configs "${CMAKE_BUILD_TYPE}")
    endif()
    list(REMOVE_DUPLICATES _known_configs)

    string(CONCAT _content "set(QJS_CHECK_CONFIG [======[$<CONFIG>]======])\n"
                  "set(QJS_CHECK_C_FLAGS [======[${CMAKE_C_FLAGS}]======])\n"
                  "set(QJS_CHECK_OPTIONS [======[$<TARGET_PROPERTY:COMPILE_OPTIONS>]======])\n")
    foreach(_cfg IN LISTS _known_configs)
        string(TOUPPER "${_cfg}" _ucfg)
        if(_ucfg)
            string(APPEND _content
                   "set(QJS_CHECK_C_FLAGS_${_ucfg} [======[${CMAKE_C_FLAGS_${_ucfg}}]======])\n")
        endif()
    endforeach()

    set(_flags_file
        "${CMAKE_CURRENT_BINARY_DIR}/generated/aarch64-vm/flags-${target_name}-$<CONFIG>.cmake")
    file(
        GENERATE
        OUTPUT "${_flags_file}"
        CONTENT "${_content}"
        CONDITION $<COMPILE_LANGUAGE:C> TARGET "${target_name}")

    add_custom_target(
        "${check_target}"
        COMMAND "${CMAKE_COMMAND}" "-DQJS_FLAGS_FILE=${_flags_file}"
                "-DQJS_TARGET_NAME=${target_name}" -P "${script}"
        COMMENT "Verify MACOS_ARM64 effective compile options for ${target_name}")
    add_dependencies("${target_name}" "${check_target}")
endfunction()

function(qjs_macos_arm64_register_flag_checks)
    set(_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CheckCompileOptions.cmake")
    _qjs_macos_arm64_register_target_flag_check(qjs-core qjs-macos-arm64-flags-check-core
                                                "${_script}")
    _qjs_macos_arm64_register_target_flag_check(qjs qjs-macos-arm64-flags-check-lib "${_script}")
endfunction()
