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

if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND TARGET qjs_exe)
    foreach(
        wasi_up_case
        "stack-limit:wasi-stack-limit.js"
        "language:test_language.js"
        "closure:test_closure.js"
        "loop:test_loop.js"
        "bigint:test_bigint.js"
        "base64:test_base64.js"
        "domexception:test_domexception.js"
        "queue-microtask:test_queue_microtask.js")
        string(REPLACE ":" ";" wasi_up_pair "${wasi_up_case}")
        list(GET wasi_up_pair 0 wasi_up_slug)
        list(GET wasi_up_pair 1 wasi_up_file)
        add_test(NAME "upstream-wasi-${wasi_up_slug}"
                 COMMAND qjs_exe "${QJS_UPSTREAM_DIR}/tests/${wasi_up_file}")
    endforeach()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    find_program(QJS_WASI_NODE_EXECUTABLE NAMES node)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND QJS_DEBUGGER)
    add_executable(interpreter-test-wasi_cdp_reactor tests/wasm/test_wasi_cdp_reactor.c)
    target_compile_features(interpreter-test-wasi_cdp_reactor PRIVATE c_std_11)
    target_compile_definitions(interpreter-test-wasi_cdp_reactor PRIVATE ${qjs_defines})
    target_link_libraries(interpreter-test-wasi_cdp_reactor PRIVATE quickjs-turbo::qjs-wasi-cdp
                                                                    quickjs-turbo::qjs)
    target_link_options(interpreter-test-wasi_cdp_reactor PRIVATE -mexec-model=reactor
                        -Wl,-z,stack-size=1048576)
    if(QJS_WASI_NODE_EXECUTABLE)
        if(Python3_EXECUTABLE)
            add_test(
                NAME interpreter-wasi-cdp-reactor
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-regex "WASI_CDP_REACTOR_PASS" -- "${QJS_WASI_NODE_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_cdp_host.mjs"
                    "$<TARGET_FILE:interpreter-test-wasi_cdp_reactor>")
        else()
            add_test(
                NAME interpreter-wasi-cdp-reactor
                COMMAND
                    "${QJS_WASI_NODE_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_cdp_host.mjs"
                    "$<TARGET_FILE:interpreter-test-wasi_cdp_reactor>")
        endif()
    endif()
    if(TARGET qjs_wasi AND QJS_WASI_NODE_EXECUTABLE)
        if(Python3_EXECUTABLE)
            add_test(
                NAME interpreter-wasi-cdp-shipped
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-regex "WASI_CDP_SHIPPED_PASS" -- "${QJS_WASI_NODE_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_cdp_shipped.mjs"
                    "$<TARGET_FILE:qjs_wasi>")
        else()
            add_test(
                NAME interpreter-wasi-cdp-shipped
                COMMAND
                    "${QJS_WASI_NODE_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_cdp_shipped.mjs"
                    "$<TARGET_FILE:qjs_wasi>")
        endif()
    endif()
elseif(
    CMAKE_SYSTEM_NAME STREQUAL "WASI"
    AND NOT QJS_DEBUGGER
    AND TARGET qjs_wasi
    AND QJS_WASI_NODE_EXECUTABLE)
    if(Python3_EXECUTABLE)
        add_test(
            NAME interpreter-wasi-cdp-shipped-off
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                --expect-regex "WASI_CDP_SHIPPED_OFF_PASS" -- "${QJS_WASI_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_cdp_shipped.mjs"
                "$<TARGET_FILE:qjs_wasi>" --expect-no-cdp)
    else()
        add_test(
            NAME interpreter-wasi-cdp-shipped-off
            COMMAND
                "${QJS_WASI_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_cdp_shipped.mjs"
                "$<TARGET_FILE:qjs_wasi>" --expect-no-cdp)
    endif()
endif()
