if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64" AND QJS_ENABLE_INSTALL)
    install(FILES "${qjs_android_x86_native_dir}/VM.json"
                  "${qjs_android_x86_native_dir}/ANDROID-ADAPT.json"
                  "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
            DESTINATION "${CMAKE_INSTALL_DOCDIR}")
endif()
