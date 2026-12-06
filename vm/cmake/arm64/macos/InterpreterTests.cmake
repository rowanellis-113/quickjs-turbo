# macOS ARM64 native test matrix (Mach-O binary/unwind policy + core ARM64 functional checks).
find_package(Threads REQUIRED)

add_test(NAME macos-arm64-macho-policy
         COMMAND "${Python3_EXECUTABLE}" -B
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_macho_arm64.py")

add_executable(macos-arm64-cvm-unwind
               "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_macos_cvm_unwind.c")
target_link_libraries(macos-arm64-cvm-unwind PRIVATE qjs)
add_test(NAME macos-arm64-cvm-unwind COMMAND macos-arm64-cvm-unwind)

add_executable(macos-arm64-c-invoke tests/common/linux/native_linux_c_invoke.c)
target_link_libraries(macos-arm64-c-invoke PRIVATE qjs)
foreach(
    mode
    native
    zero
    one
    shared-off
    direct-off
    retained
    register-off
    legacy)
    add_test(NAME interpreter-macos-arm64-c-invoke-${mode} COMMAND macos-arm64-c-invoke)
    set_tests_properties(interpreter-macos-arm64-c-invoke-${mode}
                         PROPERTIES PASS_REGULAR_EXPRESSION "LINUX_C_INVOKE_ABI_OK")
endforeach()
set_tests_properties(interpreter-macos-arm64-c-invoke-zero PROPERTIES ENVIRONMENT
                                                                      "QJS_DISABLE_C_INVOKE=0")
set_tests_properties(interpreter-macos-arm64-c-invoke-one PROPERTIES ENVIRONMENT
                                                                     "QJS_DISABLE_C_INVOKE=1")
set_tests_properties(interpreter-macos-arm64-c-invoke-shared-off
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_SHARED_ENTRY=0")
set_tests_properties(interpreter-macos-arm64-c-invoke-direct-off
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_DIRECT_HOST_CALL=0")
set_tests_properties(interpreter-macos-arm64-c-invoke-retained
                     PROPERTIES ENVIRONMENT "QJS_RETAIN_SCOPED_HOST=0")
set_tests_properties(interpreter-macos-arm64-c-invoke-register-off
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_REGISTER_INTERP=0")
set_tests_properties(
    interpreter-macos-arm64-c-invoke-legacy
    PROPERTIES
        ENVIRONMENT
        "QJS_DISABLE_REGISTER_INTERP=1;QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")

add_executable(macos-arm64-c-entry tests/common/linux/native_linux_c_entry.c)
target_compile_options(macos-arm64-c-entry PRIVATE -UNDEBUG)
target_link_libraries(macos-arm64-c-entry PRIVATE qjs)
add_test(NAME interpreter-macos-arm64-c-entry-native COMMAND macos-arm64-c-entry)
set_tests_properties(interpreter-macos-arm64-c-entry-native PROPERTIES PASS_REGULAR_EXPRESSION
                                                                       "LINUX_C_ENTRY_OK")
add_test(NAME interpreter-macos-arm64-c-entry-oom COMMAND macos-arm64-c-entry oom)
set_tests_properties(interpreter-macos-arm64-c-entry-oom PROPERTIES PASS_REGULAR_EXPRESSION
                                                                    "LINUX_C_ENTRY_OOM_OK")

add_executable(macos-arm64-dense-pop-leaf tests/common/native_dense_pop_leaf.c)
target_compile_definitions(macos-arm64-dense-pop-leaf PRIVATE LEAF_DIAGNOSTIC=0
                                                              LEAF_HAS_ARGC_WINDOW=0)
target_link_libraries(macos-arm64-dense-pop-leaf PRIVATE qjs)
add_test(NAME interpreter-macos-arm64-dense-pop-leaf COMMAND macos-arm64-dense-pop-leaf)
set_tests_properties(interpreter-macos-arm64-dense-pop-leaf
                     PROPERTIES PASS_REGULAR_EXPRESSION "DENSE_POP_LEAF_PASS" TIMEOUT 300)

add_executable(macos-arm64-global-api tests/common/linux/native_linux_global_bindings.c)
target_compile_features(macos-arm64-global-api PRIVATE c_std_11)
target_compile_options(macos-arm64-global-api PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_link_libraries(macos-arm64-global-api PRIVATE qjs Threads::Threads)
add_test(NAME interpreter-macos-arm64-global-api COMMAND macos-arm64-global-api)
set_tests_properties(
    interpreter-macos-arm64-global-api
    PROPERTIES PASS_REGULAR_EXPRESSION "LINUX_GLOBAL_BINDINGS_PUBLIC_OK" ENVIRONMENT
               "QJS_EXPERIMENT_ALLOCATOR=256" TIMEOUT 120)

add_test(NAME interpreter-macos-arm64-fast-vm
         COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/fast-vm.js")
add_test(NAME interpreter-macos-arm64-number-local
         COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/number-local.js")
add_test(NAME interpreter-macos-arm64-complete-dispatch
         COMMAND qjs_exe --std
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_aarch64_complete_dispatch.js")
add_test(NAME interpreter-macos-arm64-scalar-ops
         COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_aarch64_scalar_ops.js")
