if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64" AND QJS_ENABLE_INSTALL)
    install(FILES "${qjs_arm_vm_dir}/VM.json" "${qjs_arm_vm_dir}/ANDROID-ADAPT.json"
                  "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
            DESTINATION "${CMAKE_INSTALL_DOCDIR}")
endif()
