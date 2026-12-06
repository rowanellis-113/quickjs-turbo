# WebAssembly 32-bit backend host regression tests.
add_executable(interpreter-test-wasm32_turbo tests/wasm/test_wasm32_turbo.c)
target_compile_features(interpreter-test-wasm32_turbo PRIVATE c_std_11)
target_compile_definitions(interpreter-test-wasm32_turbo PRIVATE ${qjs_defines})
target_link_libraries(interpreter-test-wasm32_turbo PRIVATE quickjs-turbo::qjs)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    target_link_options(interpreter-test-wasm32_turbo PRIVATE -Wl,-z,stack-size=1048576)
endif()
add_test(NAME interpreter-wasm32-turbo COMMAND interpreter-test-wasm32_turbo)
set_tests_properties(
    interpreter-wasm32-turbo PROPERTIES PASS_REGULAR_EXPRESSION
                                        "WASM32_TURBO_TEST_PASS live_allocs=0 live_bytes=0")
