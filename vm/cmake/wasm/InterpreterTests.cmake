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

if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    find_program(QJS_WASI_NODE_EXECUTABLE NAMES node)
    set(QJS_WASI_JIT_CLI_RUNNER "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/run_wasi_jit_cli.mjs")
endif()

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

if(QJS_WASM_JIT_EFFECTIVE)
    # 1. Core WASM-JIT unit & 3-way differential host gate
    add_executable(interpreter-test-wasm_jit tests/wasm/test_wasm_jit.c)
    target_compile_features(interpreter-test-wasm_jit PRIVATE c_std_11)
    target_compile_definitions(interpreter-test-wasm_jit PRIVATE ${qjs_defines})
    target_include_directories(interpreter-test-wasm_jit PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(interpreter-test-wasm_jit PRIVATE quickjs-turbo::qjs)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options(interpreter-test-wasm_jit PRIVATE -Wl,-z,stack-size=2097152)
    endif()
    add_test(NAME interpreter-wasm-jit-l1 COMMAND interpreter-test-wasm_jit)
    set_tests_properties(
        interpreter-wasm-jit-l1 PROPERTIES PASS_REGULAR_EXPRESSION
                                           "WASM_JIT_TEST_PASS .*live_allocs=0 live_bytes=0"
                                           LABELS "wasm-jit")
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND QJS_WASI_NODE_EXECUTABLE)
        add_test(
            NAME interpreter-wasi-jit-host-l2
            COMMAND
                "${QJS_WASI_NODE_EXECUTABLE}" --no-warnings
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_jit_host.mjs"
                "$<TARGET_FILE:interpreter-test-wasm_jit>"
                "$<$<TARGET_EXISTS:qjs_exe>:$<TARGET_FILE:qjs_exe>>")
        set_tests_properties(
            interpreter-wasi-jit-host-l2 PROPERTIES PASS_REGULAR_EXPRESSION
                                                    "WASI_JIT_HOST_PASS zero_env_imports=1"
                                                    LABELS "wasm-jit")
    endif()

    # 2. Fuzz: In-process 3-way differential fuzzer + JSInterruptHandler reentry + OOM sweep
    add_executable(wjit-test-fuzz-diff tests/wasm/fuzz_wasm_jit_diff.c)
    target_compile_features(wjit-test-fuzz-diff PRIVATE c_std_11)
    target_compile_definitions(wjit-test-fuzz-diff PRIVATE ${qjs_defines})
    target_include_directories(wjit-test-fuzz-diff PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(wjit-test-fuzz-diff PRIVATE quickjs-turbo::qjs)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options(wjit-test-fuzz-diff PRIVATE -Wl,-z,stack-size=2097152)
    endif()
    add_test(NAME wjit-l1-fuzz-diff COMMAND wjit-test-fuzz-diff 120)
    set_tests_properties(
        wjit-l1-fuzz-diff
        PROPERTIES PASS_REGULAR_EXPRESSION
                   "WASM_JIT_FUZZ_DIFF_OK .*live_allocs=0 live_bytes=0"
                   LABELS "wasm-jit"
                   TIMEOUT 240)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND QJS_WASI_NODE_EXECUTABLE)
        add_test(
            NAME wjit-l2-fuzz-diff
            COMMAND
                "${QJS_WASI_NODE_EXECUTABLE}" --no-warnings "${QJS_WASI_JIT_CLI_RUNNER}"
                --require-l2 -- "$<TARGET_FILE:wjit-test-fuzz-diff>" 120)
        set_tests_properties(
            wjit-l2-fuzz-diff
            PROPERTIES PASS_REGULAR_EXPRESSION
                       "WASM_JIT_FUZZ_DIFF_OK .*host_l2=1 .*live_allocs=0 live_bytes=0"
                       LABELS "wasm-jit"
                       TIMEOUT 240)
    endif()

    # 3. GC Stress: Runtime JS_SetGCThreshold(rt, 0) torture with HOT=1, ALL=1 across L1 & L2
    add_executable(wjit-test-jit-gcstress tests/common/test_jit_gcstress.c)
    target_compile_features(wjit-test-jit-gcstress PRIVATE c_std_11)
    target_compile_definitions(wjit-test-jit-gcstress PRIVATE ${qjs_defines})
    target_include_directories(wjit-test-jit-gcstress PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(wjit-test-jit-gcstress PRIVATE quickjs-turbo::qjs)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options(wjit-test-jit-gcstress PRIVATE -Wl,-z,stack-size=2097152)
    endif()
    add_test(NAME wjit-l1-jit-gcstress COMMAND wjit-test-jit-gcstress)
    set_tests_properties(
        wjit-l1-jit-gcstress
        PROPERTIES PASS_REGULAR_EXPRESSION
                   "JIT_GCSTRESS_OK .*live_allocs=0 live_bytes=0"
                   LABELS "wasm-jit"
                   TIMEOUT 180)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND QJS_WASI_NODE_EXECUTABLE)
        add_test(
            NAME wjit-l2-jit-gcstress
            COMMAND
                "${QJS_WASI_NODE_EXECUTABLE}" --no-warnings "${QJS_WASI_JIT_CLI_RUNNER}"
                --require-l2 -- "$<TARGET_FILE:wjit-test-jit-gcstress>")
        set_tests_properties(
            wjit-l2-jit-gcstress
            PROPERTIES ENVIRONMENT "QJS_GCSTRESS_REQUIRE_L2=1"
                       PASS_REGULAR_EXPRESSION "JIT_GCSTRESS_OK .*live_allocs=0 live_bytes=0"
                       LABELS "wasm-jit"
                       TIMEOUT 180)
    endif()

    # 4. CDP Debug x WASM-JIT (D1-D5 parity across L1, L2, and WASI CDP Reactor dual-bridge)
    if(QJS_DEBUGGER AND TARGET qjs-cdp-core)
        add_executable(interpreter-test-wasm_jit_debug_cdp tests/wasm/test_wasm_jit_debug_cdp.c)
        target_compile_features(interpreter-test-wasm_jit_debug_cdp PRIVATE c_std_11)
        target_compile_definitions(interpreter-test-wasm_jit_debug_cdp PRIVATE ${qjs_defines})
        target_include_directories(interpreter-test-wasm_jit_debug_cdp
                                   PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(interpreter-test-wasm_jit_debug_cdp
                              PRIVATE quickjs-turbo::qjs-cdp-core quickjs-turbo::qjs)
        if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
            target_link_options(interpreter-test-wasm_jit_debug_cdp
                                PRIVATE -Wl,-z,stack-size=2097152)
        endif()
        add_test(NAME wjit-l1-debug-cdp COMMAND interpreter-test-wasm_jit_debug_cdp)
        set_tests_properties(
            wjit-l1-debug-cdp
            PROPERTIES PASS_REGULAR_EXPRESSION
                       "WASM_JIT_DEBUG_CDP_PASS .*live_allocs=0 live_bytes=0"
                       LABELS "wasm-jit"
                       TIMEOUT 180)
        if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND QJS_WASI_NODE_EXECUTABLE)
            add_test(
                NAME wjit-l2-debug-cdp-dual-bridge
                COMMAND
                    "${QJS_WASI_NODE_EXECUTABLE}" --no-warnings
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/test_wasi_jit_cdp_host.mjs"
                    "$<TARGET_FILE:interpreter-test-wasm_jit_debug_cdp>"
                    "$<$<TARGET_EXISTS:interpreter-test-wasi_cdp_reactor>:$<TARGET_FILE:interpreter-test-wasi_cdp_reactor>>")
            set_tests_properties(
                wjit-l2-debug-cdp-dual-bridge
                PROPERTIES PASS_REGULAR_EXPRESSION "WASI_JIT_CDP_DUAL_BRIDGE_PASS l1=1 l2=1"
                           LABELS "wasm-jit"
                           TIMEOUT 180)
        endif()
    endif()

    # 5. Stability: All 8 stability-* targets forced through WASM-JIT (HOT=1, ALL=1) on L1 & L2
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND Python3_EXECUTABLE)
        set(_wjit_force_l1_env "QJS_WASM_JIT=1;QJS_WASM_JIT_LAYER=1;QJS_WASM_JIT_HOT=1;QJS_WASM_JIT_ALL=1")
        set(_wjit_force_l2_env "QJS_WASM_JIT=1;QJS_WASM_JIT_LAYER=2;QJS_WASM_JIT_HOT=1;QJS_WASM_JIT_ALL=1")
        foreach(entry IN LISTS qjs_stability_targets)
            string(REPLACE ":" ";" parts "${entry}")
            list(GET parts 0 st_name)
            list(GET parts 2 st_regex)
            if(TARGET "${st_name}")
                add_test(
                    NAME "wjit-l1-${st_name}"
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                        --expect-regex "${st_regex}" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
                        "$<TARGET_FILE:${st_name}>")
                set_tests_properties(
                    "wjit-l1-${st_name}"
                    PROPERTIES ENVIRONMENT "${_wjit_force_l1_env}"
                               LABELS "wasm-jit"
                               TIMEOUT 240)
                if(QJS_WASI_NODE_EXECUTABLE)
                    add_test(
                        NAME "wjit-l2-${st_name}"
                        COMMAND
                            "${Python3_EXECUTABLE}" -B
                            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                            --expect-regex "${st_regex}" -- "${QJS_WASI_NODE_EXECUTABLE}"
                            --no-warnings "${QJS_WASI_JIT_CLI_RUNNER}" --
                            "$<TARGET_FILE:${st_name}>")
                    set_tests_properties(
                        "wjit-l2-${st_name}"
                        PROPERTIES ENVIRONMENT "${_wjit_force_l2_env}"
                                   LABELS "wasm-jit"
                                   TIMEOUT 240)
                endif()
            endif()
        endforeach()
    endif()

    # 6. Upstream tests.conf (~120 scripts incl. test_builtin.js & bug*.js) + Test262 on WASI L1 & L2
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        add_executable(wasi-run-test262 tests/wasm/wasi_run_test262.c)
        target_compile_features(wasi-run-test262 PRIVATE c_std_11)
        target_compile_definitions(wasi-run-test262 PRIVATE ${qjs_defines} QJS_WASM_JIT=1)
        target_include_directories(wasi-run-test262 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                            "${QJS_UPSTREAM_DIR}")
        if(NOT QJS_BUILD_LIBC AND TARGET qjs-libc)
            target_link_libraries(wasi-run-test262 PRIVATE qjs-libc)
        endif()
        target_link_libraries(wasi-run-test262 PRIVATE quickjs-turbo::qjs)
        target_link_options(wasi-run-test262 PRIVATE -Wl,-z,stack-size=2097152)

        if(Python3_EXECUTABLE)
            set(_wasi_wt_bin "wasmtime")
            if(CMAKE_CROSSCOMPILING_EMULATOR)
                list(GET CMAKE_CROSSCOMPILING_EMULATOR 0 _wasi_wt_bin)
            endif()
            add_test(
                NAME wjit-l1-upstream-tests-suite
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/run_wasi_test262_parallel.py"
                    --repo-root "${QJS_UPSTREAM_DIR}" --runner-wasm "$<TARGET_FILE:wasi-run-test262>"
                    --wasmtime "${_wasi_wt_bin}" --layer 1 --suite upstream)
            set_tests_properties(
                wjit-l1-upstream-tests-suite
                PROPERTIES PASS_REGULAR_EXPRESSION "WASI_SUITE_OK suite=upstream layer=1"
                           LABELS "wasm-jit"
                           TIMEOUT 300)
            if(QJS_WASI_NODE_EXECUTABLE)
                add_test(
                    NAME wjit-l2-upstream-tests-suite
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/run_wasi_test262_parallel.py"
                        --repo-root "${QJS_UPSTREAM_DIR}" --runner-wasm
                        "$<TARGET_FILE:wasi-run-test262>" --node "${QJS_WASI_NODE_EXECUTABLE}"
                        --layer 2 --suite upstream)
                set_tests_properties(
                    wjit-l2-upstream-tests-suite
                    PROPERTIES PASS_REGULAR_EXPRESSION "WASI_SUITE_OK suite=upstream layer=2"
                               LABELS "wasm-jit"
                               TIMEOUT 300)
            endif()

            if(EXISTS "${QJS_UPSTREAM_DIR}/test262/test/language")
                add_test(
                    NAME wjit-l1-test262-language
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/run_wasi_test262_parallel.py"
                        --repo-root "${QJS_UPSTREAM_DIR}" --runner-wasm
                        "$<TARGET_FILE:wasi-run-test262>" --wasmtime "${_wasi_wt_bin}" --layer 1
                        --suite test262 --fast --subdir test262/test/language)
                set_tests_properties(
                    wjit-l1-test262-language
                    PROPERTIES PASS_REGULAR_EXPRESSION "WASI_SUITE_OK suite=test262 layer=1"
                               LABELS "wasm-jit;test262"
                               TIMEOUT 900)
                if(QJS_WASI_NODE_EXECUTABLE)
                    add_test(
                        NAME wjit-l2-test262-language
                        COMMAND
                            "${Python3_EXECUTABLE}" -B
                            "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/run_wasi_test262_parallel.py"
                            --repo-root "${QJS_UPSTREAM_DIR}" --runner-wasm
                            "$<TARGET_FILE:wasi-run-test262>" --node "${QJS_WASI_NODE_EXECUTABLE}"
                            --layer 2 --suite test262 --fast --subdir test262/test/language)
                    set_tests_properties(
                        wjit-l2-test262-language
                        PROPERTIES PASS_REGULAR_EXPRESSION "WASI_SUITE_OK suite=test262 layer=2"
                                   LABELS "wasm-jit;test262"
                                   TIMEOUT 900)
                endif()
            endif()
        endif()
    endif()
endif()
