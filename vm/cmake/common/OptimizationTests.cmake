# Register after the backend tests so the observer uses only counters built by this configuration.
set(qjs_opt_observe_args)
set(_qjs_opt_labels "optimization")
if(QJS_BASELINE_JIT_EFFECTIVE)
    list(APPEND qjs_opt_observe_args --baseline-jit)
endif()
if(_qjs_talaria_aot_ready AND TARGET qjsc)
    list(APPEND qjs_opt_observe_args --talaria-aot)
    list(APPEND _qjs_opt_labels "talaria-aot")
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
    set_tests_properties(interpreter-optimization-fuzz PROPERTIES TIMEOUT 240 LABELS
                                                                  "${_qjs_opt_labels}")
    if(QJS_ENABLE_ASAN AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
        set_property(
            TEST interpreter-optimization-fuzz
            APPEND
            PROPERTY
                ENVIRONMENT_MODIFICATION
                "ASAN_OPTIONS=string_prepend:detect_stack_use_after_return=0:allocator_may_return_null=1:"
        )
    endif()
endif()
