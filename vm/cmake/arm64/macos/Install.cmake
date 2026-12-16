if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64" AND qjs_arm_arguments_enabled)
    set(qjs_arm_virtual "${qjs_arm_vm_dir}/quickjs-linux-virtual-arguments.c")
    if(NOT QJS_USE_PREGEN_ASM)
        set_source_files_properties("${qjs_arm_virtual}" PROPERTIES GENERATED TRUE)
    endif()
    set_source_files_properties(
        "${qjs_arm_virtual}"
        PROPERTIES
            COMPILE_DEFINITIONS
            "QJS_INTERP_FRAME_INTERNAL_ENTRY;QJS_INTERP_FRAME_REGISTER_ABI;QJS_INTERP_FRAME_LINUX;QJS_LINUX_REGISTER_FOUNDATION"
    )
    target_sources(qjs PRIVATE "${qjs_arm_virtual}")
    target_include_directories(qjs PRIVATE "${qjs_arm_vm_dir}"
                                           "${CMAKE_CURRENT_BINARY_DIR}/generated/backports")
endif()

if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
    if(TARGET qjs_exe AND NOT QJS_USE_PREGEN_ASM)
        set(qjs_macos_arm64_record_native_args "")
        if(QJS_DISABLE_PARSER)
            list(APPEND qjs_macos_arm64_record_native_args --parser-disabled)
        endif()
        add_custom_command(
            TARGET qjs_exe
            POST_BUILD
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/arm64/macos/record_native.py" --source
                "${CMAKE_CURRENT_SOURCE_DIR}" --build "${CMAKE_CURRENT_BINARY_DIR}" --binary
                "$<TARGET_FILE:qjs_exe>" --archive "$<TARGET_FILE:qjs>"
                ${qjs_macos_arm64_record_native_args}
            VERBATIM)
    endif()
    if(QJS_ENABLE_INSTALL)
        set(qjs_macos_arm64_install_files
            "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json" "${qjs_arm_vm_dir}/VM.json"
            "${qjs_arm_vm_dir}/MACOS-ADAPT.json")
        if(TARGET qjs_exe AND NOT QJS_USE_PREGEN_ASM)
            list(APPEND qjs_macos_arm64_install_files "${CMAKE_CURRENT_BINARY_DIR}/BUILD.json"
                 "${CMAKE_CURRENT_BINARY_DIR}/native-macho-arm64.txt")
        endif()
        install(FILES ${qjs_macos_arm64_install_files} DESTINATION "${CMAKE_INSTALL_DOCDIR}")
    endif()
endif()
