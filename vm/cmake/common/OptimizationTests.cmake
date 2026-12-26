# Register after the backend tests so the observer uses only counters built by this configuration.
set(qjs_opt_observe_args)
if(QJS_BASELINE_JIT_EFFECTIVE)
    list(APPEND qjs_opt_observe_args --baseline-jit)
endif()
if(TARGET interpreter-test-property_ic_adaptive)
    add_executable(interpreter-test-optimization_observe tests/common/optimization_observe.c)
    target_link_libraries(interpreter-test-optimization_observe PRIVATE qjs)
    list(APPEND qjs_opt_observe_args --observer
         "$<TARGET_FILE:interpreter-test-optimization_observe>")
    if(qjs_test_has_argument_counter)
        target_compile_definitions(interpreter-test-optimization_observe
                                   PRIVATE QJS_TEST_ARGUMENT_COUNTER)
        list(APPEND qjs_opt_observe_args --observe-arguments)
    endif()
endif()
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-optimization-fuzz
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_optimization_fuzz.py" --exe
            "$<TARGET_FILE:qjs_exe>" --qjsc "$<TARGET_FILE:qjsc>" ${qjs_opt_observe_args}
            --backend-receipt "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json" --toolchain
            "${CMAKE_C_COMPILER_ID}-${CMAKE_C_COMPILER_VERSION}" --output
            "${CMAKE_CURRENT_BINARY_DIR}/optimization-fuzz" --runner
            ${CMAKE_CROSSCOMPILING_EMULATOR})
    set_tests_properties(interpreter-optimization-fuzz PROPERTIES TIMEOUT 180 LABELS optimization)
endif()
