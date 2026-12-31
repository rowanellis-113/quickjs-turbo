# macOS ARM64 native test matrix (Mach-O binary/unwind policy + core ARM64 functional checks).
find_package(Threads REQUIRED)

if(Python3_EXECUTABLE)
    add_test(NAME macos-arm64-macho-policy
             COMMAND "${Python3_EXECUTABLE}" -B
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_macho_arm64.py")
endif()

add_executable(macos-arm64-cvm-unwind
               "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_macos_cvm_unwind.c")
target_link_libraries(macos-arm64-cvm-unwind PRIVATE qjs)
add_test(NAME macos-arm64-cvm-unwind COMMAND macos-arm64-cvm-unwind)

add_executable(macos-arm64-tls-mt
               "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_macos_arm64_tls_mt.c")
target_link_libraries(macos-arm64-tls-mt PRIVATE qjs Threads::Threads)
add_test(NAME macos-arm64-tls-mt COMMAND macos-arm64-tls-mt)
set_tests_properties(macos-arm64-tls-mt PROPERTIES PASS_REGULAR_EXPRESSION "MACOS_ARM64_TLS_MT_OK"
                                                   TIMEOUT 120)

add_executable(macos-arm64-c-invoke tests/common/linux/native_linux_c_invoke.c)
target_link_libraries(macos-arm64-c-invoke PRIVATE qjs)
foreach(
    mode
    native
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
set_tests_properties(interpreter-macos-arm64-c-invoke-native PROPERTIES LABELS
                                                                        "interpreter-whitebox")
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
set_tests_properties(
    interpreter-macos-arm64-c-entry-native
    PROPERTIES ENVIRONMENT "QJS_BASELINE_JIT=0" PASS_REGULAR_EXPRESSION "LINUX_C_ENTRY_OK" LABELS
               "interpreter-whitebox")
add_test(NAME interpreter-macos-arm64-c-entry-oom COMMAND macos-arm64-c-entry oom)
set_tests_properties(
    interpreter-macos-arm64-c-entry-oom
    PROPERTIES ENVIRONMENT "QJS_BASELINE_JIT=0" PASS_REGULAR_EXPRESSION "LINUX_C_ENTRY_OOM_OK"
               LABELS "interpreter-whitebox")

add_executable(macos-arm64-dense-pop-leaf tests/common/native_dense_pop_leaf.c)
target_compile_definitions(macos-arm64-dense-pop-leaf PRIVATE LEAF_DIAGNOSTIC=0
                                                              LEAF_HAS_ARGC_WINDOW=0)
target_link_libraries(macos-arm64-dense-pop-leaf PRIVATE qjs)
add_test(NAME interpreter-macos-arm64-dense-pop-leaf COMMAND macos-arm64-dense-pop-leaf)
set_tests_properties(
    interpreter-macos-arm64-dense-pop-leaf PROPERTIES PASS_REGULAR_EXPRESSION "DENSE_POP_LEAF_PASS"
                                                      LABELS "interpreter-whitebox" TIMEOUT 300)

add_executable(macos-arm64-global-api tests/common/linux/native_linux_global_bindings.c)
target_compile_features(macos-arm64-global-api PRIVATE c_std_11)
target_compile_options(macos-arm64-global-api PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_link_libraries(macos-arm64-global-api PRIVATE qjs Threads::Threads)
add_test(NAME interpreter-macos-arm64-global-api COMMAND macos-arm64-global-api)
set_tests_properties(
    interpreter-macos-arm64-global-api
    PROPERTIES PASS_REGULAR_EXPRESSION
               "LINUX_GLOBAL_BINDINGS_PUBLIC_OK"
               ENVIRONMENT
               "QJS_EXPERIMENT_ALLOCATOR=256"
               LABELS
               "interpreter-whitebox"
               TIMEOUT
               120)

add_test(NAME interpreter-macos-arm64-fast-vm
         COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/fast-vm.js")
add_test(NAME interpreter-macos-arm64-number-local
         COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/number-local.js")
add_test(NAME interpreter-macos-arm64-complete-dispatch
         COMMAND qjs_exe --std
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_aarch64_complete_dispatch.js")
add_test(NAME interpreter-macos-arm64-scalar-ops
         COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_aarch64_scalar_ops.js")
set_tests_properties(
    interpreter-macos-arm64-fast-vm interpreter-macos-arm64-number-local
    interpreter-macos-arm64-complete-dispatch interpreter-macos-arm64-scalar-ops
    PROPERTIES LABELS "interpreter-whitebox")

if(QJS_BASELINE_JIT_EFFECTIVE AND QJS_ENABLE_INTERP_FRAME)
    foreach(_tjit_thr 16 1)
        set(_mpfx "tjit-t${_tjit_thr}-macos-arm64")
        set(_menv "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=${_tjit_thr}")
        add_test(NAME ${_mpfx}-fast-vm COMMAND qjs_exe --std
                                               "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/fast-vm.js")
        add_test(NAME ${_mpfx}-number-local
                 COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/number-local.js")
        add_test(
            NAME ${_mpfx}-complete-dispatch
            COMMAND qjs_exe --std
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_aarch64_complete_dispatch.js")
        add_test(NAME ${_mpfx}-scalar-ops
                 COMMAND qjs_exe --std
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/arm64/test_aarch64_scalar_ops.js")
        add_test(NAME ${_mpfx}-global-api COMMAND macos-arm64-global-api)
        add_test(NAME ${_mpfx}-c-invoke COMMAND macos-arm64-c-invoke)
        add_test(NAME ${_mpfx}-dense-pop-leaf COMMAND macos-arm64-dense-pop-leaf)
        set_tests_properties(
            ${_mpfx}-fast-vm ${_mpfx}-number-local ${_mpfx}-complete-dispatch ${_mpfx}-scalar-ops
            PROPERTIES ENVIRONMENT "${_menv}" LABELS "baseline-jit" TIMEOUT 240)
        set_tests_properties(
            ${_mpfx}-global-api
            PROPERTIES ENVIRONMENT
                       "${_menv};QJS_EXPERIMENT_ALLOCATOR=256"
                       PASS_REGULAR_EXPRESSION
                       "LINUX_GLOBAL_BINDINGS_PUBLIC_OK"
                       LABELS
                       "baseline-jit"
                       TIMEOUT
                       240)
        set_tests_properties(
            ${_mpfx}-c-invoke
            PROPERTIES ENVIRONMENT
                       "${_menv}"
                       PASS_REGULAR_EXPRESSION
                       "LINUX_C_INVOKE_ABI_OK"
                       LABELS
                       "baseline-jit"
                       TIMEOUT
                       240)
        set_tests_properties(
            ${_mpfx}-dense-pop-leaf
            PROPERTIES ENVIRONMENT
                       "${_menv}"
                       PASS_REGULAR_EXPRESSION
                       "DENSE_POP_LEAF_PASS"
                       LABELS
                       "baseline-jit"
                       TIMEOUT
                       300)
    endforeach()
endif()
