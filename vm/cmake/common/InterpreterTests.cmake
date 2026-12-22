# Keep the upstream test layout and run semantic checks for both C and native
# backends. Native-only executables link against the actual qjs archive.
enable_testing()
if(QJS_BACKPORT_CONTEXT_OOM)
    add_executable(interpreter-test-promise_oom tests/common/native_promise_oom.c)
    target_compile_features(interpreter-test-promise_oom PRIVATE c_std_11)
    target_link_libraries(interpreter-test-promise_oom PRIVATE qjs)
    add_test(NAME interpreter-promise-oom COMMAND interpreter-test-promise_oom)
    set_tests_properties(interpreter-promise-oom PROPERTIES PASS_REGULAR_EXPRESSION
                                                            "PROMISE_OOM_OK trials=[0-9]+ live=0")
endif()
add_executable(interpreter-env-compat-test tests/common/native_env_compat.c)
target_include_directories(interpreter-env-compat-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(interpreter-env-compat-test PRIVATE c_std_11)
add_test(NAME interpreter-env-compat COMMAND interpreter-env-compat-test)
if(QJS_USE_PREGEN_ASM)
    find_package(Python3 QUIET COMPONENTS Interpreter)
else()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND Python3_EXECUTABLE)
    add_test(NAME interpreter-target-runner
             COMMAND "${Python3_EXECUTABLE}" -B
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_target_runner.py")
endif()
add_executable(interpreter-test-realm_isolation tests/common/test_realm_isolation.c)
target_link_libraries(interpreter-test-realm_isolation PRIVATE qjs)
target_compile_definitions(interpreter-test-realm_isolation
                           PRIVATE QJS_TEST_REALM_ISOLATION=$<BOOL:${QJS_REALM_ISOLATION}>)
add_test(NAME interpreter-realm-isolation COMMAND interpreter-test-realm_isolation)
add_executable(interpreter-test-wire_interop tests/common/wire_interop.c)
target_link_libraries(interpreter-test-wire_interop PRIVATE qjs)
set(qjs_wire_interop_file "${CMAKE_CURRENT_BINARY_DIR}/wire-interop-local.bin")
add_test(NAME interpreter-wire-interop-write COMMAND interpreter-test-wire_interop write
                                                     "${qjs_wire_interop_file}")
set_tests_properties(
    interpreter-wire-interop-write PROPERTIES FIXTURES_SETUP qjs-wire-local PASS_REGULAR_EXPRESSION
                                              "WIRE_INTEROP_OK write")
add_test(NAME interpreter-wire-interop-read COMMAND interpreter-test-wire_interop read
                                                    "${qjs_wire_interop_file}")
set_tests_properties(
    interpreter-wire-interop-read PROPERTIES FIXTURES_REQUIRED qjs-wire-local
                                             PASS_REGULAR_EXPRESSION "WIRE_INTEROP_OK read")
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-cmake-options-compat
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_option_compat.py" --cmake
            "${CMAKE_COMMAND}")
endif()
foreach(
    instance_mode
    default
    off
    off-zero
    step-off
    step-off-zero
    leaf-off
    leaf-off-zero)
    add_test(NAME interpreter-instanceof-${instance_mode}
             COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_instanceof.js")
endforeach()
set_tests_properties(interpreter-instanceof-off PROPERTIES ENVIRONMENT
                                                           "QJS_DISABLE_FRAME_INSTANCEOF=1")
set_tests_properties(interpreter-instanceof-off-zero PROPERTIES ENVIRONMENT
                                                                "QJS_DISABLE_FRAME_INSTANCEOF=0")
set_tests_properties(interpreter-instanceof-step-off
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_INSTANCEOF_STEP=1")
set_tests_properties(interpreter-instanceof-step-off-zero
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_INSTANCEOF_STEP=0")
set_tests_properties(interpreter-instanceof-leaf-off
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_INSTANCEOF_LEAF=1")
set_tests_properties(interpreter-instanceof-leaf-off-zero
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_INSTANCEOF_LEAF=0")
# Same Number/reference semantics on all backends; GNU native alone emits
# the new no-C truth continuation. Keep explicit independent fallback runs.
add_executable(interpreter-test-number_truth tests/common/native_number_truth.c)
target_compile_features(interpreter-test-number_truth PRIVATE c_std_11)
target_link_libraries(interpreter-test-number_truth PRIVATE qjs)
foreach(number_mode default off off-zero c clean broad-off)
    foreach(number_fixture number_truth number_truth_all)
        add_test(NAME interpreter-${number_fixture}-${number_mode}
                 COMMAND qjs_exe --std
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_${number_fixture}.js")
    endforeach()
    add_test(NAME interpreter-number-truth-host-${number_mode}
             COMMAND interpreter-test-number_truth)
    set_tests_properties(interpreter-number_truth-${number_mode} PROPERTIES PASS_REGULAR_EXPRESSION
                                                                            "NUMBER_TRUTH_OK 12962")
    set_tests_properties(interpreter-number_truth_all-${number_mode}
                         PROPERTIES PASS_REGULAR_EXPRESSION "NUMBER_TRUTH_ALL_OK 7200")
    set_tests_properties(
        interpreter-number-truth-host-${number_mode}
        PROPERTIES
            PASS_REGULAR_EXPRESSION
            "NUMBER_TRUTH_HOST_OK born=240 finalized=240 collections=240 reentries=240 interrupts=3"
    )
endforeach()
foreach(number_test interpreter-number_truth interpreter-number_truth_all
                    interpreter-number-truth-host)
    set_tests_properties(${number_test}-off PROPERTIES ENVIRONMENT
                                                       "QJS_DISABLE_FRAME_NUMBER_TRUTH=1")
    set_tests_properties(${number_test}-off-zero PROPERTIES ENVIRONMENT
                                                            "QJS_DISABLE_FRAME_NUMBER_TRUTH=0")
    set_tests_properties(
        ${number_test}-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    set_tests_properties(${number_test}-clean PROPERTIES ENVIRONMENT
                                                         "QJS_DISABLE_DEFERRED_FRAME_PUBLISH=1")
    set_tests_properties(${number_test}-broad-off PROPERTIES ENVIRONMENT
                                                             "QJS_DISABLE_FRAME_TRUTHINESS=1")
endforeach()
# Existing bytecode semantics on every backend, plus exact public owner/GC
# regressions. Only GNU native emits insert3; all other modes retain C.
add_executable(interpreter-test-stack_insert tests/common/native_stack_insert.c)
target_compile_features(interpreter-test-stack_insert PRIVATE c_std_11)
target_link_libraries(interpreter-test-stack_insert PRIVATE qjs)
foreach(insert_mode default off off-zero c)
    add_test(NAME interpreter-stack-insert-${insert_mode}
             COMMAND qjs_exe --std
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_stack_insert.js")
    add_test(NAME interpreter-stack-insert-host-${insert_mode}
             COMMAND interpreter-test-stack_insert)
    set_tests_properties(interpreter-stack-insert-${insert_mode} PROPERTIES PASS_REGULAR_EXPRESSION
                                                                            "STACK_INSERT_OK 5185")
    set_tests_properties(
        interpreter-stack-insert-host-${insert_mode}
        PROPERTIES
            PASS_REGULAR_EXPRESSION
            "STACK_INSERT_HOST_OK born=160 finalized=160 collections=386 reentries=386 interrupts=3"
    )
endforeach()
foreach(insert_test interpreter-stack-insert interpreter-stack-insert-host)
    set_tests_properties(${insert_test}-off PROPERTIES ENVIRONMENT
                                                       "QJS_DISABLE_FRAME_STACK_INSERT=1")
    set_tests_properties(${insert_test}-off-zero PROPERTIES ENVIRONMENT
                                                            "QJS_DISABLE_FRAME_STACK_INSERT=0")
    set_tests_properties(
        ${insert_test}-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
endforeach()
# Semantic fallbacks run on every backend; only the GNU release worker owns
# these private counters. The host also proves both foreign realm guards.
foreach(apply_mode default off off-zero)
    add_test(NAME interpreter-apply-forward-${apply_mode}
             COMMAND qjs_exe --std --stack-size 2048k
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_apply_forward.js")
    set_tests_properties(
        interpreter-apply-forward-${apply_mode}
        PROPERTIES PASS_REGULAR_EXPRESSION "APPLY_SEMANTICS_OK collections=[1-9][0-9]*")
endforeach()
set_tests_properties(interpreter-apply-forward-off PROPERTIES ENVIRONMENT
                                                              "QJS_DISABLE_FRAME_APPLY_DIRECT=1")
set_tests_properties(interpreter-apply-forward-off-zero
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_APPLY_DIRECT=0")
foreach(argument_ctor_mode default off off-zero)
    add_test(NAME interpreter-argument-constructor-${argument_ctor_mode}
             COMMAND qjs_exe --std
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_argument_constructor.js")
endforeach()
set_tests_properties(interpreter-argument-constructor-off
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_ARGUMENTS_CONSTRUCTOR=1")
set_tests_properties(interpreter-argument-constructor-off-zero
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_ARGUMENTS_CONSTRUCTOR=0")
if(NOT QJS_BACKPORT_NATIVE_MODULES AND QJS_BACKPORT_PORTABLE_REGEXP)
    # Exercise the shared C module used by PORTABLE and the Linux backend.
    add_executable(interpreter-test-wire tests/common/native_wire.c)
    target_compile_features(interpreter-test-wire PRIVATE c_std_11)
    target_link_libraries(interpreter-test-wire PRIVATE qjs)
    add_test(NAME interpreter-portable-wire COMMAND interpreter-test-wire)
    foreach(regexp_case start differential portable_core bug1221)
        add_test(
            NAME interpreter-portable-regexp-${regexp_case}
            COMMAND qjs_exe -m
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_${regexp_case}.js")
    endforeach()
    set_tests_properties(interpreter-portable-regexp-differential
                         PROPERTIES PASS_REGULAR_EXPRESSION "REGEXP_DIFFERENTIAL 251621 9b20c58d")
endif()
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-source-layout
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/validate_layout.py" --source
            "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME interpreter-c-source-match
             COMMAND "${Python3_EXECUTABLE}" -B -O
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_c_source_match.py")
endif()
add_executable(interpreter-test-file_load tests/common/native_file_load.c)
target_compile_features(interpreter-test-file_load PRIVATE c_std_11)
target_compile_definitions(
    interpreter-test-file_load
    PRIVATE QJS_TEST_HAS_CORE_OVERLAY=$<BOOL:${QJS_ENABLE_TURBO_CORE_OVERLAY}>)
add_qjs_libc_if_needed(interpreter-test-file_load)
target_link_libraries(interpreter-test-file_load PRIVATE qjs)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(interpreter-test-file_load PRIVATE -UNDEBUG)
elseif(WIN32)
    target_compile_options(interpreter-test-file_load PRIVATE /UNDEBUG)
else()
    target_compile_options(interpreter-test-file_load PRIVATE -UNDEBUG)
endif()
foreach(file_mode default legacy compact-off)
    set(file_directory "${CMAKE_CURRENT_BINARY_DIR}/tests/file-load-${file_mode}")
    file(MAKE_DIRECTORY "${file_directory}")
    add_test(NAME interpreter-file-load-${file_mode} COMMAND interpreter-test-file_load
                                                             "${file_directory}")
endforeach()
set_tests_properties(interpreter-file-load-legacy PROPERTIES ENVIRONMENT
                                                             "QJS_DISABLE_FILE_LOAD_GROWTH=1")
set_tests_properties(interpreter-file-load-compact-off PROPERTIES ENVIRONMENT
                                                                  "QJS_DISABLE_FILE_LOAD_COMPACT=1")
if(QJS_ENABLE_INTERP_FRAME OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "PORTABLE")
    foreach(construct_mode native disabled zero noic register-c c)
        foreach(construct_fixture continuation boundary)
            add_test(
                NAME interpreter-construct-${construct_fixture}-${construct_mode}
                COMMAND
                    qjs_exe --std
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_construct_${construct_fixture}.js"
            )
        endforeach()
    endforeach()
    foreach(construct_fixture continuation boundary)
        set_tests_properties(interpreter-construct-${construct_fixture}-disabled
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_CONSTRUCT_CONTINUATION=1")
        set_tests_properties(interpreter-construct-${construct_fixture}-zero
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_CONSTRUCT_CONTINUATION=0")
        set_tests_properties(interpreter-construct-${construct_fixture}-noic
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_PROPERTY_IC=1")
        set_tests_properties(interpreter-construct-${construct_fixture}-register-c
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_REGISTER_INTERP=1")
        set_tests_properties(
            interpreter-construct-${construct_fixture}-c
            PROPERTIES
                ENVIRONMENT
                "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
        )
    endforeach()
    foreach(long_mode native disabled register-c c)
        add_test(NAME interpreter-long-code-${long_mode}
                 COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_long_code.js")
    endforeach()
    set_tests_properties(interpreter-long-code-disabled PROPERTIES ENVIRONMENT
                                                                   "QJS_DISABLE_FRAME_LONG_CODE=1")
    set_tests_properties(interpreter-long-code-register-c
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGISTER_INTERP=1")
    set_tests_properties(
        interpreter-long-code-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    foreach(
        large_mode
        native
        enabled
        enabled-zero
        enable-disable
        disabled
        zero
        long-off
        c
        bypass-off
        bypass-zero
        regexp-off
        regexp-zero)
        add_test(NAME interpreter-large-code-${large_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_large_code.js")
    endforeach()
    set_tests_properties(interpreter-large-code-enabled PROPERTIES ENVIRONMENT
                                                                   "QJS_ENABLE_FRAME_LARGE_CODE=1")
    set_tests_properties(interpreter-large-code-enabled-zero
                         PROPERTIES ENVIRONMENT "QJS_ENABLE_FRAME_LARGE_CODE=0")
    set_tests_properties(
        interpreter-large-code-enable-disable
        PROPERTIES ENVIRONMENT "QJS_ENABLE_FRAME_LARGE_CODE=1;QJS_DISABLE_FRAME_LARGE_CODE=0")
    set_tests_properties(interpreter-large-code-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_LARGE_CODE=1")
    set_tests_properties(interpreter-large-code-zero PROPERTIES ENVIRONMENT
                                                                "QJS_DISABLE_FRAME_LARGE_CODE=0")
    set_tests_properties(interpreter-large-code-long-off PROPERTIES ENVIRONMENT
                                                                    "QJS_DISABLE_FRAME_LONG_CODE=1")
    set_tests_properties(
        interpreter-large-code-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    set_tests_properties(interpreter-large-code-bypass-off
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_LARGE_GLOBAL_BYPASS=1")
    set_tests_properties(interpreter-large-code-bypass-zero
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_LARGE_GLOBAL_BYPASS=0")
    set_tests_properties(interpreter-large-code-regexp-off
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_LONG_REGEXP=1")
    set_tests_properties(interpreter-large-code-regexp-zero
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_LONG_REGEXP=0")
    foreach(reference_mode native disabled zero c)
        add_test(NAME interpreter-reference-equality-${reference_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_reference_equality.js")
    endforeach()
    set_tests_properties(interpreter-reference-equality-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_REFERENCE_EQUALITY=1")
    set_tests_properties(interpreter-reference-equality-zero
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_REFERENCE_EQUALITY=0")
    set_tests_properties(
        interpreter-reference-equality-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    foreach(wide_mode native disabled register-c c)
        add_test(NAME interpreter-wide-stack-${wide_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_wide_stack.js")
    endforeach()
    set_tests_properties(interpreter-wide-stack-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_WIDE_STACK=1")
    set_tests_properties(interpreter-wide-stack-register-c
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGISTER_INTERP=1")
    set_tests_properties(
        interpreter-wide-stack-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    foreach(proto_mode native c)
        add_test(NAME interpreter-prototype-chain-${proto_mode}
                 COMMAND qjs_exe --std
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_prototype_chain.js")
    endforeach()
    set_tests_properties(
        interpreter-prototype-chain-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
    if(NOT BUILD_SHARED_LIBS)
        add_executable(interpreter-test-property_store tests/common/native_property_store.c)
        target_link_libraries(interpreter-test-property_store PRIVATE qjs)
        foreach(store_mode native c)
            add_test(NAME interpreter-property-store-${store_mode}
                     COMMAND interpreter-test-property_store)
        endforeach()
        set_tests_properties(
            interpreter-property-store-c
            PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
    endif()
    foreach(array_mode native c disabled)
        add_test(NAME interpreter-array-copy-${array_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_array_splice.js")
    endforeach()
    set_tests_properties(
        interpreter-array-copy-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
    set_tests_properties(interpreter-array-copy-disabled PROPERTIES ENVIRONMENT
                                                                    "QJS_DISABLE_ARRAY_COPY_GROW=1")
endif()

if(QJS_BACKPORT_CONTEXT_OOM)
    foreach(concat_mode native c disabled)
        add_test(NAME interpreter-string-concat-${concat_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_string_concat.js")
    endforeach()
    set_tests_properties(
        interpreter-string-concat-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    set_tests_properties(interpreter-string-concat-disabled PROPERTIES ENVIRONMENT
                                                                       "QJS_DISABLE_CONCAT_ROPE=1")
    foreach(string_mode native c)
        add_test(NAME interpreter-rope-equality-${string_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_rope_equality.js")
    endforeach()
    set_tests_properties(
        interpreter-rope-equality-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    if(NOT BUILD_SHARED_LIBS)
        add_executable(interpreter-test-string_concat tests/common/native_string_concat.c)
        target_link_libraries(interpreter-test-string_concat PRIVATE qjs)
        foreach(concat_mode native c disabled)
            add_test(NAME interpreter-string-concat-host-${concat_mode}
                     COMMAND interpreter-test-string_concat)
        endforeach()
        set_tests_properties(
            interpreter-string-concat-host-c
            PROPERTIES
                ENVIRONMENT
                "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
        )
        set_tests_properties(interpreter-string-concat-host-disabled
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_CONCAT_ROPE=1")
        add_test(NAME interpreter-string-concat-host-spare-disabled
                 COMMAND interpreter-test-string_concat)
        set_tests_properties(interpreter-string-concat-host-spare-disabled
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_LOCAL_ROPE_SPARE=1")
        add_test(NAME interpreter-string-concat-spare-disabled
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_string_concat.js")
        set_tests_properties(interpreter-string-concat-spare-disabled
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_LOCAL_ROPE_SPARE=1")
        add_executable(interpreter-test-string_equality tests/common/native_string_equality.c)
        target_link_libraries(interpreter-test-string_equality PRIVATE qjs)
        foreach(string_mode native c)
            add_test(NAME interpreter-rope-equality-host-${string_mode}
                     COMMAND interpreter-test-string_equality)
        endforeach()
        set_tests_properties(
            interpreter-rope-equality-host-c
            PROPERTIES
                ENVIRONMENT
                "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
        )
    endif()
    foreach(locale_mode native c disabled)
        add_test(NAME interpreter-locale-compare-${locale_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_locale_compare.js")
    endforeach()
    set_tests_properties(
        interpreter-locale-compare-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
    set_tests_properties(interpreter-locale-compare-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_LOCALE_COMPARE_LATIN1=1")
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    foreach(regexp_split_mode native disabled)
        add_test(NAME interpreter-regexp-split-${regexp_split_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_split.js")
    endforeach()
    set_tests_properties(interpreter-regexp-split-disabled PROPERTIES ENVIRONMENT
                                                                      "QJS_DISABLE_REGEXP_SPLIT=1")
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    foreach(regexp_byte_mode native disabled start-disabled c)
        add_test(NAME interpreter-regexp-byte-${regexp_byte_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_lookahead.js")
    endforeach()
    set_tests_properties(interpreter-regexp-byte-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGEXP_LOOKAHEAD=1")
    set_tests_properties(interpreter-regexp-byte-start-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGEXP_START_FILTER=1")
    set_tests_properties(
        interpreter-regexp-byte-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    foreach(regexp_window_mode native disabled c)
        add_test(NAME interpreter-regexp-window-${regexp_window_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_window.js")
    endforeach()
    set_tests_properties(interpreter-regexp-window-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGEXP_WINDOW=1")
    set_tests_properties(
        interpreter-regexp-window-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    add_test(NAME interpreter-regexp-exec-result
             COMMAND qjs_exe --std
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_exec.js")
    set_tests_properties(interpreter-regexp-exec-result PROPERTIES PASS_REGULAR_EXPRESSION
                                                                   "REGEXP_EXEC_RESULT")
    add_executable(interpreter-test-regexp_exec tests/common/native_regexp_exec.c)
    target_link_libraries(interpreter-test-regexp_exec PRIVATE qjs)
    target_compile_features(interpreter-test-regexp_exec PRIVATE c_std_11)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(interpreter-test-regexp_exec PRIVATE -UNDEBUG)
    elseif(WIN32)
        target_compile_options(interpreter-test-regexp_exec PRIVATE /UNDEBUG)
    else()
        target_compile_options(interpreter-test-regexp_exec PRIVATE -UNDEBUG)
    endif()
    add_test(NAME interpreter-regexp-exec-ownership COMMAND interpreter-test-regexp_exec)
    foreach(regexp_literal_mode native disabled c)
        add_test(NAME interpreter-regexp-literal-${regexp_literal_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_literal.js")
        set_tests_properties(interpreter-regexp-literal-${regexp_literal_mode}
                             PROPERTIES PASS_REGULAR_EXPRESSION "REGEXP_LITERAL_OK 41061 730191268")
    endforeach()
    set_tests_properties(interpreter-regexp-literal-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGEXP_LITERAL=1")
    set_tests_properties(
        interpreter-regexp-literal-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    add_test(NAME interpreter-regexp-capture-width
             COMMAND qjs_exe --std
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_regexp_capture_width.js")
endif()
if((QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP) AND NOT BUILD_SHARED_LIBS)
    add_executable(interpreter-test-regexp_literal tests/common/native_regexp_literal.c)
    target_link_libraries(interpreter-test-regexp_literal PRIVATE qjs)
    target_compile_features(interpreter-test-regexp_literal PRIVATE c_std_11)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(interpreter-test-regexp_literal PRIVATE -UNDEBUG)
    elseif(WIN32)
        target_compile_options(interpreter-test-regexp_literal PRIVATE /UNDEBUG)
    else()
        target_compile_options(interpreter-test-regexp_literal PRIVATE -UNDEBUG)
    endif()
    add_test(NAME interpreter-regexp-literal-raw COMMAND interpreter-test-regexp_literal)
    add_executable(interpreter-test-regexp_anchor_codegen
                   tests/common/native_regexp_anchor_codegen.c)
    target_link_libraries(interpreter-test-regexp_anchor_codegen PRIVATE qjs)
    target_compile_features(interpreter-test-regexp_anchor_codegen PRIVATE c_std_11)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(interpreter-test-regexp_anchor_codegen PRIVATE -UNDEBUG)
    elseif(WIN32)
        target_compile_options(interpreter-test-regexp_anchor_codegen PRIVATE /UNDEBUG)
    else()
        target_compile_options(interpreter-test-regexp_anchor_codegen PRIVATE -UNDEBUG)
    endif()
    add_test(NAME interpreter-regexp-anchor-codegen COMMAND interpreter-test-regexp_anchor_codegen)
    set_tests_properties(
        interpreter-regexp-anchor-codegen
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_REGEXP_START_FILTER=1;QJS_DISABLE_REGEXP_LOOKAHEAD=1;QJS_DISABLE_REGEXP_WINDOW=1"
    )
    add_executable(interpreter-test-regexp_compile_oom tests/common/native_regexp_compile_oom.c)
    target_link_libraries(interpreter-test-regexp_compile_oom PRIVATE qjs)
    target_compile_features(interpreter-test-regexp_compile_oom PRIVATE c_std_11)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(interpreter-test-regexp_compile_oom PRIVATE -UNDEBUG)
    elseif(WIN32)
        target_compile_options(interpreter-test-regexp_compile_oom PRIVATE /UNDEBUG)
    else()
        target_compile_options(interpreter-test-regexp_compile_oom PRIVATE -UNDEBUG)
    endif()
    add_test(NAME interpreter-regexp-compile-oom COMMAND interpreter-test-regexp_compile_oom)
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    add_executable(
        interpreter-test-regexp_trailing_prefilter
        tests/common/native_regexp_trailing_prefilter.c src/common/regexp/libregexp.c
        src/common/regexp/unicode/regexp-unicode.c "${QJS_UPSTREAM_DIR}/libunicode.c")
    target_include_directories(interpreter-test-regexp_trailing_prefilter
                               PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${QJS_UPSTREAM_DIR}")
    target_compile_definitions(
        interpreter-test-regexp_trailing_prefilter
        PRIVATE ${qjs_defines} QJS_FRAME_REGEXP_PRIVATE_UNICODE=1
                QJS_TEST_REGEXP_TRAILING_SCAN_COUNTER=1)
    target_compile_features(interpreter-test-regexp_trailing_prefilter PRIVATE c_std_11)
    if(TARGET Threads::Threads
       AND NOT WIN32
       AND NOT EMSCRIPTEN
       AND NOT ANDROID
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_libraries(interpreter-test-regexp_trailing_prefilter PRIVATE Threads::Threads)
    endif()
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(interpreter-test-regexp_trailing_prefilter PRIVATE -UNDEBUG)
    elseif(WIN32)
        target_compile_options(interpreter-test-regexp_trailing_prefilter PRIVATE /UNDEBUG)
    else()
        target_compile_options(interpreter-test-regexp_trailing_prefilter PRIVATE -UNDEBUG)
    endif()
    add_test(NAME interpreter-regexp-trailing-prefilter
             COMMAND interpreter-test-regexp_trailing_prefilter)
    foreach(regexp_empty_mode native disabled)
        add_test(NAME interpreter-regexp-empty-replace-${regexp_empty_mode}
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_replace_empty.js")
    endforeach()
    set_tests_properties(interpreter-regexp-empty-replace-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGEXP_REPLACE_EMPTY=1")
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    add_executable(interpreter-test-regexp_replace_oom tests/common/native_regexp_replace_oom.c)
    target_link_libraries(interpreter-test-regexp_replace_oom PRIVATE qjs)
    target_compile_features(interpreter-test-regexp_replace_oom PRIVATE c_std_11)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(interpreter-test-regexp_replace_oom PRIVATE -UNDEBUG)
    elseif(WIN32)
        target_compile_options(interpreter-test-regexp_replace_oom PRIVATE /UNDEBUG)
    else()
        target_compile_options(interpreter-test-regexp_replace_oom PRIVATE -UNDEBUG)
    endif()
    foreach(regexp_replace_fault_mode native disabled)
        add_test(NAME interpreter-regexp-replace-oom-${regexp_replace_fault_mode}
                 COMMAND interpreter-test-regexp_replace_oom)
    endforeach()
    set_tests_properties(interpreter-regexp-replace-oom-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGEXP_REPLACE_EMPTY=1")
endif()
if(QJS_ENABLE_INTERP_FRAME OR QJS_BACKPORT_PORTABLE_REGEXP)
    foreach(regexp_unicode_mode native disabled)
        add_test(
            NAME interpreter-regexp-replace-unicode-${regexp_unicode_mode}
            COMMAND qjs_exe -m
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_regexp_replace_unicode.js")
    endforeach()
    set_tests_properties(interpreter-regexp-replace-unicode-disabled
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_REGEXP_REPLACE_EMPTY=1")
endif()
if(QJS_PROPERTY_IC)
    # Public embedding contracts also run against shared/PORTABLE libraries.
    add_executable(interpreter-test-property_ic_public tests/common/native_property_ic_public.c)
    target_compile_features(interpreter-test-property_ic_public PRIVATE c_std_11)
    target_link_libraries(interpreter-test-property_ic_public PRIVATE qjs)
    foreach(mode default c adaptive-off ic-off)
        add_test(NAME interpreter-property-ic-public-${mode}
                 COMMAND interpreter-test-property_ic_public)
    endforeach()
    set_tests_properties(
        interpreter-property-ic-public-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    set_tests_properties(interpreter-property-ic-public-adaptive-off
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_IC_ADAPTIVE_WAYS=1")
    set_tests_properties(interpreter-property-ic-public-ic-off
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_PROPERTY_IC=1")
    if(Python3_EXECUTABLE)
        add_test(NAME interpreter-property-generator
                 COMMAND "${Python3_EXECUTABLE}" -B
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_property_ic_generator.py")
    endif()
    add_test(NAME interpreter-property-ic
             COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_property_ic.js")
    add_test(NAME interpreter-property-ic-c
             COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_property_ic.js")
    set_tests_properties(
        interpreter-property-ic-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
    add_test(NAME interpreter-property-ic-disabled
             COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_property_ic.js")
    set_tests_properties(interpreter-property-ic-disabled PROPERTIES ENVIRONMENT
                                                                     "QJS_DISABLE_PROPERTY_IC=1")
    if(NOT BUILD_SHARED_LIBS)
        add_executable(interpreter-test-property_ic tests/common/native_property_ic.c)
        target_link_libraries(interpreter-test-property_ic PRIVATE qjs)
        add_test(NAME interpreter-property-ic-host COMMAND interpreter-test-property_ic)
        add_test(NAME interpreter-property-ic-host-c COMMAND interpreter-test-property_ic)
        set_tests_properties(
            interpreter-property-ic-host-c
            PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
        add_test(NAME interpreter-property-ic-host-disabled COMMAND interpreter-test-property_ic)
        set_tests_properties(interpreter-property-ic-host-disabled
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_PROPERTY_IC=1")
        add_test(NAME interpreter-property-ic-host-retain COMMAND interpreter-test-property_ic)
        set_tests_properties(interpreter-property-ic-host-retain
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_PROPERTY_IC_WEAK_PROTO=1")
        foreach(_ic_wb_test interpreter-property-ic-host interpreter-property-ic-host-c
                            interpreter-property-ic-host-retain)
            set_property(
                TEST ${_ic_wb_test}
                APPEND
                PROPERTY ENVIRONMENT "QJS_BASELINE_JIT=0")
            set_property(
                TEST ${_ic_wb_test}
                APPEND
                PROPERTY LABELS "interpreter-whitebox")
        endforeach()
        add_executable(interpreter-test-property_ic_adaptive
                       tests/common/native_property_ic_adaptive.c)
        target_link_libraries(interpreter-test-property_ic_adaptive PRIVATE qjs)
        add_test(NAME interpreter-property-ic-adaptive
                 COMMAND interpreter-test-property_ic_adaptive)
        add_test(NAME interpreter-property-ic-adaptive-c
                 COMMAND interpreter-test-property_ic_adaptive)
        set_tests_properties(interpreter-property-ic-adaptive-c
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_REGISTER_INTERP=1")
        add_test(NAME interpreter-property-ic-adaptive-off
                 COMMAND interpreter-test-property_ic_adaptive)
        set_tests_properties(interpreter-property-ic-adaptive-off
                             PROPERTIES ENVIRONMENT "QJS_DISABLE_IC_ADAPTIVE_WAYS=1")
    endif()
endif()
if(QJS_BACKPORT_MAP_POINTER_HASH)
    add_test(NAME interpreter-map-pointer-hash
             COMMAND qjs_exe -m
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_map_pointer_hash.js")
    add_test(NAME interpreter-map-pointer-hash-c
             COMMAND qjs_exe -m
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_map_pointer_hash.js")
    set_tests_properties(
        interpreter-map-pointer-hash-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
endif()
if(QJS_BACKPORT_VALUE64_INIT OR QJS_BACKPORT_MIXED_NUMBERS)
    add_test(NAME interpreter-bellard-numbers
             COMMAND qjs_exe -m
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_bellard_numbers.js")
    add_test(NAME interpreter-bellard-numbers-c
             COMMAND qjs_exe -m
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_bellard_numbers.js")
    set_tests_properties(
        interpreter-bellard-numbers-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
    add_executable(interpreter-test-value-payload tests/common/native_value_payload.c)
    target_link_libraries(interpreter-test-value-payload PRIVATE qjs)
    add_test(NAME interpreter-value-payload-host-abi COMMAND interpreter-test-value-payload)
    add_test(NAME interpreter-value-payload-host-abi-c COMMAND interpreter-test-value-payload)
    set_tests_properties(
        interpreter-value-payload-host-abi-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
endif()
if(QJS_ENABLE_INTERP_FRAME AND QJS_FRAME_EXPERIMENTAL_COMPARE)
    add_test(NAME interpreter-number-compare
             COMMAND qjs_exe -m
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_number_compare.js")
endif()
if(QJS_BACKPORT_COMPUTED_ASSIGN)
    add_test(NAME interpreter-computed-assign
             COMMAND qjs_exe -m
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_computed_assign.js")
endif()
if(TARGET run-test262 AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    add_test(NAME upstream-language COMMAND run-test262 -c tests.conf -f tests/test_language.js)
    add_test(NAME upstream-builtins COMMAND run-test262 -c tests.conf -f tests/test_builtin.js)
    if(UNIX)
        # Upstream tests/test_std.js runs four synchronous os.exec() fork()/exec()
        # calls inside a 100 ms pipe-handler timeout. Inside run-test262's shared
        # worker-threaded process (especially under ASan after 100+ prior tests),
        # fork() page-table duplication can push those spawns past 100 ms. Isolate
        # tests/test_std.js in a fresh single-threaded qjs process without touching
        # any pinned upstream file, while run-test262 runs the remaining 121 tests.
        file(READ "${QJS_UPSTREAM_DIR}/tests.conf" qjs_upstream_tests_conf)
        string(REPLACE "testdir=tests" "testdir=${QJS_UPSTREAM_DIR}/tests" qjs_upstream_tests_conf
                       "${qjs_upstream_tests_conf}")
        string(REPLACE "\ntests/" "\n${QJS_UPSTREAM_DIR}/tests/" qjs_upstream_tests_conf
                       "${qjs_upstream_tests_conf}")
        string(APPEND qjs_upstream_tests_conf "\n${QJS_UPSTREAM_DIR}/tests/test_std.js\n")
        set(qjs_upstream_tests_conf_file "${CMAKE_CURRENT_BINARY_DIR}/upstream-tests-suite.conf")
        file(WRITE "${qjs_upstream_tests_conf_file}" "${qjs_upstream_tests_conf}")
        if(Python3_EXECUTABLE)
            add_test(
                NAME upstream-tests-suite
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --max-nofile 256 --stream both --expect-regex "Result: 0/121 errors" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:run-test262>" -t 1 -c
                    "${qjs_upstream_tests_conf_file}")
            add_test(
                NAME upstream-test-std
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --max-nofile 256 --stream both --expect-regex "^$" --max-retries 2
                    --retry-on-regex "second pipe handler was not called" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:qjs_exe>" --std
                    tests/test_std.js)
        else()
            add_test(
                NAME upstream-tests-suite
                COMMAND
                    /bin/sh -c "ulimit -S -n 256 2>/dev/null || true; exec \"$@\"" _
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:run-test262>" -t 1 -c
                    "${qjs_upstream_tests_conf_file}")
            add_test(
                NAME upstream-test-std
                COMMAND
                    /bin/sh -c "ulimit -S -n 256 2>/dev/null || true; exec \"$@\"" _
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:qjs_exe>" --std
                    tests/test_std.js)
        endif()
        set_tests_properties(upstream-language upstream-builtins upstream-tests-suite
                             upstream-test-std PROPERTIES WORKING_DIRECTORY "${QJS_UPSTREAM_DIR}")
        set_tests_properties(upstream-tests-suite upstream-test-std PROPERTIES RESOURCE_LOCK
                                                                               upstream_worktree)
        set_tests_properties(upstream-test-std PROPERTIES RUN_SERIAL TRUE)
    else()
        if(Python3_EXECUTABLE)
            add_test(
                NAME upstream-tests-suite
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --stream both --expect-regex "Result: 0/122 errors" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:run-test262>" -t 1 -c
                    tests.conf)
        else()
            add_test(NAME upstream-tests-suite COMMAND run-test262 -t 1 -c tests.conf)
        endif()
        set_tests_properties(upstream-language upstream-builtins upstream-tests-suite
                             PROPERTIES WORKING_DIRECTORY "${QJS_UPSTREAM_DIR}")
        set_tests_properties(upstream-tests-suite PROPERTIES RESOURCE_LOCK upstream_worktree)
    endif()
endif()
if(TARGET api-test)
    add_test(NAME upstream-api COMMAND api-test)
endif()
if(TARGET lre-test)
    add_test(NAME upstream-lre COMMAND lre-test)
endif()
if(TARGET function_source)
    add_test(NAME upstream-function-source COMMAND function_source)
endif()
add_test(NAME interpreter-semantics
         COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_semantics.js")
add_test(NAME interpreter-character-set-leaf
         COMMAND qjs_exe --std -m
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_character_set_leaf.js")
add_test(NAME interpreter-character-set-leaf-off
         COMMAND qjs_exe --std -m
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_character_set_leaf.js")
set_tests_properties(interpreter-character-set-leaf-off
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_FRAME_CHARACTER_SET_LEAF=0")
add_test(NAME interpreter-minimum-calls
         COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_min_call_state.js")

# Closure storage remains observable through GC, OOM and public embedding.
if(QJS_TURBO_COROUTINE_SEGMENTS)
    add_executable(interpreter-test-coroutine_segments tests/common/native_coroutine_segments.c)
    target_compile_features(interpreter-test-coroutine_segments PRIVATE c_std_11)
    target_link_libraries(interpreter-test-coroutine_segments PRIVATE qjs)
    foreach(
        coroutine_mode
        default
        off
        off-zero
        clone-only
        c
        register-c
        noic
        closure-off)
        add_test(
            NAME interpreter-coroutine-segments-${coroutine_mode}
            COMMAND qjs_exe --std -m
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_coroutine_native_segments.js")
        add_test(NAME interpreter-coroutine-segments-host-${coroutine_mode}
                 COMMAND interpreter-test-coroutine_segments)
    endforeach()
    set_tests_properties(interpreter-coroutine-segments-off interpreter-coroutine-segments-host-off
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_CVM_NATIVE_SEGMENTS=1")
    set_tests_properties(
        interpreter-coroutine-segments-off-zero interpreter-coroutine-segments-host-off-zero
        PROPERTIES ENVIRONMENT "QJS_DISABLE_CVM_NATIVE_SEGMENTS=0")
    set_tests_properties(
        interpreter-coroutine-segments-clone-only interpreter-coroutine-segments-host-clone-only
        PROPERTIES ENVIRONMENT "QJS_DISABLE_CVM_NATIVE_SEGMENT_OPS=1")
    set_tests_properties(
        interpreter-coroutine-segments-c interpreter-coroutine-segments-host-c
        PROPERTIES
            ENVIRONMENT
            "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1"
    )
    set_tests_properties(
        interpreter-coroutine-segments-register-c interpreter-coroutine-segments-host-register-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_REGISTER_INTERP=1")
    set_tests_properties(
        interpreter-coroutine-segments-noic interpreter-coroutine-segments-host-noic
        PROPERTIES ENVIRONMENT "QJS_DISABLE_PROPERTY_IC=1")
    set_tests_properties(
        interpreter-coroutine-segments-closure-off interpreter-coroutine-segments-host-closure-off
        PROPERTIES ENVIRONMENT
                   "QJS_DISABLE_CLOSURE_INLINE_REFS=1;QJS_DISABLE_CLOSURE_SHAPE_TEMPLATE=1")
endif()
foreach(internal_function_mode native disabled disabled-zero c)
    add_test(
        NAME interpreter-internal-function-template-${internal_function_mode}
        COMMAND qjs_exe --std -m
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_internal_function_template.js")
endforeach()
set_tests_properties(interpreter-internal-function-template-disabled
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERNAL_FUNCTION_TEMPLATE=1")
set_tests_properties(interpreter-internal-function-template-disabled-zero
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERNAL_FUNCTION_TEMPLATE=0")
set_tests_properties(
    interpreter-internal-function-template-c
    PROPERTIES
        ENVIRONMENT
        "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1")
foreach(closure_mode native inline-disabled template-disabled c)
    add_test(NAME interpreter-closure-storage-${closure_mode}
             COMMAND qjs_exe --std -m
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_closure_template.js")
endforeach()
set_tests_properties(interpreter-closure-storage-inline-disabled
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_CLOSURE_INLINE_REFS=1")
set_tests_properties(interpreter-closure-storage-template-disabled
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_CLOSURE_SHAPE_TEMPLATE=1")
set_tests_properties(
    interpreter-closure-storage-c
    PROPERTIES
        ENVIRONMENT
        "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1;QJS_DISABLE_REGISTER_INTERP=1")

# The language fixture also covers the unchanged portable fallback.
add_test(NAME array-default-string-sort
         COMMAND qjs_exe --std
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_default_string_sort.js")
add_test(NAME array-default-string-sort-off-zero
         COMMAND qjs_exe --std
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_default_string_sort.js")
set_tests_properties(array-default-string-sort-off-zero
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_DEFAULT_STRING_RADIX=0")

# Promise representation and ownership semantics also exercise PORTABLE.
add_executable(interpreter-test-async_capability tests/common/native_async_capability.c)
target_compile_features(interpreter-test-async_capability PRIVATE c_std_11)
target_link_libraries(interpreter-test-async_capability PRIVATE qjs)
foreach(async_kind generator function)
    foreach(async_mode on off clone)
        add_test(
            NAME async-${async_kind}-capability-${async_mode}
            COMMAND
                qjs_exe --std
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_async_${async_kind}_capability.js"
        )
        set_tests_properties(
            async-${async_kind}-capability-${async_mode}
            PROPERTIES PASS_REGULAR_EXPRESSION "\"passed\":true" FAIL_REGULAR_EXPRESSION "FAIL")
    endforeach()
    set_tests_properties(async-${async_kind}-capability-off
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_GENERATOR_CAPABILITY=0")
    set_tests_properties(async-${async_kind}-capability-clone
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_GENERATOR_CAPABILITY_FAST=0")
endforeach()
foreach(async_kind generator ordinary)
    add_test(NAME async-${async_kind}-ownership COMMAND interpreter-test-async_capability
                                                        ${async_kind})
    add_test(NAME async-${async_kind}-oom-sweep COMMAND interpreter-test-async_capability
                                                        ${async_kind} sweep)
endforeach()

# Common compiler semantics and public owners; meaningful on native and portable backends.
if(QJS_BACKPORT_CONTEXT_OOM)
    add_executable(interpreter-test-compiler-plan tests/common/native_compiler_plan.c)
    target_compile_features(interpreter-test-compiler-plan PRIVATE c_std_11)
    target_link_libraries(interpreter-test-compiler-plan PRIVATE qjs)
    add_test(NAME interpreter-compiler-plan-bytecode COMMAND interpreter-test-compiler-plan
                                                             --bytecode)
    set_tests_properties(interpreter-compiler-plan-bytecode PROPERTIES PASS_REGULAR_EXPRESSION
                                                                       "COMPILER_PLAN_BYTECODE_OK")
    foreach(compiler_mode enabled checks-only entry-only disabled)
        add_test(NAME interpreter-compiler-plan-${compiler_mode}
                 COMMAND qjs_exe --std
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_compiler_plan.js")
        add_test(NAME interpreter-compiler-owner-${compiler_mode}
                 COMMAND interpreter-test-compiler-plan)
        set_tests_properties(
            interpreter-compiler-plan-${compiler_mode}
            PROPERTIES PASS_REGULAR_EXPRESSION "ENTRY_INIT_SEMANTICS_OK" FAIL_REGULAR_EXPRESSION
                       "Error:|Assertion failed")
        set_tests_properties(
            interpreter-compiler-owner-${compiler_mode}
            PROPERTIES PASS_REGULAR_EXPRESSION "ENTRY_INIT_OWNERSHIP_OK born=10 finalized=10")
        if(compiler_mode STREQUAL "checks-only")
            set(compiler_environment "QJS_DISABLE_TDZ_INIT=0")
        elseif(compiler_mode STREQUAL "entry-only")
            set(compiler_environment "QJS_DISABLE_TDZ_PLAN=0")
        elseif(compiler_mode STREQUAL "disabled")
            set(compiler_environment "QJS_DISABLE_TDZ_PLAN=0;QJS_DISABLE_TDZ_INIT=0")
        else()
            set(compiler_environment "")
        endif()
        set_tests_properties(
            interpreter-compiler-plan-${compiler_mode} interpreter-compiler-owner-${compiler_mode}
            PROPERTIES ENVIRONMENT "${compiler_environment}")
    endforeach()
endif()

# Public semantics and interrupt ownership for resolved Symbol conditions.
if(QJS_BACKPORT_CONTEXT_OOM)
    add_executable(interpreter-test-symbol-conditions tests/common/native_symbol_conditions.c)
    target_compile_features(interpreter-test-symbol-conditions PRIVATE c_std_11)
    target_link_libraries(interpreter-test-symbol-conditions PRIVATE qjs)
    foreach(symbol_mode enabled disabled bindings-off large-off)
        add_test(NAME interpreter-symbol-conditions-${symbol_mode}
                 COMMAND qjs_exe --std
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_symbol_conditions.js")
        set_tests_properties(
            interpreter-symbol-conditions-${symbol_mode}
            PROPERTIES PASS_REGULAR_EXPRESSION "SYMBOL_CONDITIONS_OK" FAIL_REGULAR_EXPRESSION
                       "Error:|Assertion failed")
        if(symbol_mode STREQUAL "disabled")
            set(symbol_environment "QJS_DISABLE_SYMBOL_CASE=0")
        elseif(symbol_mode STREQUAL "bindings-off")
            set(symbol_environment "QJS_DISABLE_FRAME_BINDING_CELL=0")
        elseif(symbol_mode STREQUAL "large-off")
            set(symbol_environment "QJS_DISABLE_FRAME_LARGE_CODE=0")
        else()
            set(symbol_environment "")
        endif()
        set_tests_properties(interpreter-symbol-conditions-${symbol_mode}
                             PROPERTIES ENVIRONMENT "${symbol_environment}")
    endforeach()
    if(Python3_EXECUTABLE)
        add_test(
            NAME interpreter-symbol-conditions-interrupt
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_symbol_conditions_interrupt.py"
                --exe "$<TARGET_FILE:interpreter-test-symbol-conditions>" --runner
                ${CMAKE_CROSSCOMPILING_EMULATOR})
        set_tests_properties(
            interpreter-symbol-conditions-interrupt
            PROPERTIES PASS_REGULAR_EXPRESSION "SYMBOL_CONDITIONS_PUBLIC_OK records=16")
    endif()
endif()

if(QJS_HYBRID_GC
   AND QJS_BACKPORT_CONTEXT_OOM
   AND NOT QJS_BACKPORT_NATIVE_MODULES)
    set(_qjs_hybrid_gc_specs
        "default::3" "off:QJS_DISABLE_HYBRID_GC=1:0" "no-partial:QJS_DISABLE_PARTIAL_CYCLE=1:2"
        "no-fast-rc:QJS_DISABLE_FAST_RC=1:1")
    foreach(_qjs_hgc_spec IN LISTS _qjs_hybrid_gc_specs)
        string(REPLACE ":" ";" _qjs_hgc_parts "${_qjs_hgc_spec}")
        list(GET _qjs_hgc_parts 0 hybrid_mode)
        list(GET _qjs_hgc_parts 1 hybrid_env)
        list(GET _qjs_hgc_parts 2 hybrid_expected_mode)
        set(_qjs_hgc_regex
            "HYBRID_GC_AB_TORTURE_OK[\\s\\S]*HYBRID_GC \\{\"mode\":${hybrid_expected_mode},")
        if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND CMAKE_CROSSCOMPILING_EMULATOR)
            set(_qjs_hgc_wasi_env --env QJS_HYBRID_GC_REPORT=1)
            if(hybrid_env)
                list(APPEND _qjs_hgc_wasi_env --env "${hybrid_env}")
            endif()
            if(Python3_EXECUTABLE)
                add_test(
                    NAME interpreter-hybrid-gc-${hybrid_mode}
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                        --stream both --expect-regex "${_qjs_hgc_regex}" --
                        ${CMAKE_CROSSCOMPILING_EMULATOR} ${_qjs_hgc_wasi_env}
                        "$<TARGET_FILE:qjs_exe>" --std
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_hybrid_gc_ab.js")
            else()
                add_test(
                    NAME interpreter-hybrid-gc-${hybrid_mode}
                    COMMAND
                        ${CMAKE_CROSSCOMPILING_EMULATOR} ${_qjs_hgc_wasi_env}
                        "$<TARGET_FILE:qjs_exe>" --std
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_hybrid_gc_ab.js")
                set_tests_properties(
                    interpreter-hybrid-gc-${hybrid_mode}
                    PROPERTIES PASS_REGULAR_EXPRESSION "${_qjs_hgc_regex}" FAIL_REGULAR_EXPRESSION
                               "Error:|Assertion failed")
            endif()
        else()
            if(Python3_EXECUTABLE)
                add_test(
                    NAME interpreter-hybrid-gc-${hybrid_mode}
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                        --stream both --expect-regex "${_qjs_hgc_regex}" --
                        ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:qjs_exe>" --std
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_hybrid_gc_ab.js")
            else()
                add_test(NAME interpreter-hybrid-gc-${hybrid_mode}
                         COMMAND qjs_exe --std
                                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_hybrid_gc_ab.js")
                set_tests_properties(
                    interpreter-hybrid-gc-${hybrid_mode}
                    PROPERTIES PASS_REGULAR_EXPRESSION "${_qjs_hgc_regex}" FAIL_REGULAR_EXPRESSION
                               "Error:|Assertion failed")
            endif()
            if(hybrid_env)
                set_tests_properties(interpreter-hybrid-gc-${hybrid_mode}
                                     PROPERTIES ENVIRONMENT "QJS_HYBRID_GC_REPORT=1;${hybrid_env}")
            else()
                set_tests_properties(interpreter-hybrid-gc-${hybrid_mode}
                                     PROPERTIES ENVIRONMENT "QJS_HYBRID_GC_REPORT=1")
            endif()
        endif()
    endforeach()
endif()

if(QJS_ENABLE_ASAN)
    add_executable(interpreter-test-arena_asan_poison tests/common/test_arena_asan_poison.c)
    target_compile_features(interpreter-test-arena_asan_poison PRIVATE c_std_11)
    target_link_libraries(interpreter-test-arena_asan_poison PRIVATE qjs)
    if(QJS_ASAN_POISON_ARENA)
        if(Python3_EXECUTABLE)
            add_test(
                NAME interpreter-arena-asan-poison
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-regex "ARENA_ASAN_POISON_OK host_mallocs=[1-4]\\b" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR}
                    "$<TARGET_FILE:interpreter-test-arena_asan_poison>")
        else()
            add_test(NAME interpreter-arena-asan-poison COMMAND interpreter-test-arena_asan_poison)
            set_tests_properties(interpreter-arena-asan-poison PROPERTIES PASS_REGULAR_EXPRESSION
                                                                          "ARENA_ASAN_POISON_OK")
        endif()
        if(Python3_EXECUTABLE)
            add_test(
                NAME interpreter-arena-asan-poison-trap
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-nonzero --stream both --forbid-regex "UNEXPECTED_SURVIVAL"
                    --expect-regex "ERROR: AddressSanitizer: use-after-poison" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR}
                    "$<TARGET_FILE:interpreter-test-arena_asan_poison>" --expect-poison-trap)
            add_test(
                NAME interpreter-arena-asan-hybrid-gc-trap
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-nonzero --stream both --forbid-regex "UNEXPECTED_SURVIVAL"
                    --expect-regex "ERROR: AddressSanitizer: use-after-poison" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR}
                    "$<TARGET_FILE:interpreter-test-arena_asan_poison>" --expect-hybrid-gc-trap)
            add_test(
                NAME interpreter-arena-asan-double-free-trap
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-nonzero --stream both --forbid-regex "UNEXPECTED_SURVIVAL"
                    --expect-regex
                    "JSArena double-free detected[\\s\\S]*AddressSanitizer: use-after-poison" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR}
                    "$<TARGET_FILE:interpreter-test-arena_asan_poison>" --expect-double-free-trap)
            set_tests_properties(
                interpreter-arena-asan-poison-trap interpreter-arena-asan-hybrid-gc-trap
                interpreter-arena-asan-double-free-trap
                PROPERTIES ENVIRONMENT
                           "ASAN_OPTIONS=abort_on_error=0:detect_leaks=0:halt_on_error=1")
        else()
            add_test(NAME interpreter-arena-asan-poison-trap
                     COMMAND interpreter-test-arena_asan_poison --expect-poison-trap)
            set_tests_properties(
                interpreter-arena-asan-poison-trap
                PROPERTIES ENVIRONMENT
                           "ASAN_OPTIONS=abort_on_error=0:detect_leaks=0:halt_on_error=1"
                           PASS_REGULAR_EXPRESSION
                           "ERROR: AddressSanitizer: use-after-poison"
                           FAIL_REGULAR_EXPRESSION
                           "UNEXPECTED_SURVIVAL")
            add_test(NAME interpreter-arena-asan-hybrid-gc-trap
                     COMMAND interpreter-test-arena_asan_poison --expect-hybrid-gc-trap)
            set_tests_properties(
                interpreter-arena-asan-hybrid-gc-trap
                PROPERTIES ENVIRONMENT
                           "ASAN_OPTIONS=abort_on_error=0:detect_leaks=0:halt_on_error=1"
                           PASS_REGULAR_EXPRESSION
                           "ERROR: AddressSanitizer: use-after-poison"
                           FAIL_REGULAR_EXPRESSION
                           "UNEXPECTED_SURVIVAL")
            add_test(NAME interpreter-arena-asan-double-free-trap
                     COMMAND interpreter-test-arena_asan_poison --expect-double-free-trap)
            set_tests_properties(
                interpreter-arena-asan-double-free-trap
                PROPERTIES ENVIRONMENT
                           "ASAN_OPTIONS=abort_on_error=0:detect_leaks=0:halt_on_error=1"
                           PASS_REGULAR_EXPRESSION
                           "JSArena double-free detected"
                           FAIL_REGULAR_EXPRESSION
                           "UNEXPECTED_SURVIVAL")
        endif()
    else()
        if(Python3_EXECUTABLE)
            add_test(
                NAME interpreter-arena-asan-default-bypass
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-regex "ARENA_ASAN_DEFAULT_BYPASS_OK host_mallocs=[0-9]+" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR}
                    "$<TARGET_FILE:interpreter-test-arena_asan_poison>")
        else()
            add_test(NAME interpreter-arena-asan-default-bypass
                     COMMAND interpreter-test-arena_asan_poison)
            set_tests_properties(interpreter-arena-asan-default-bypass
                                 PROPERTIES PASS_REGULAR_EXPRESSION "ARENA_ASAN_DEFAULT_BYPASS_OK")
        endif()
    endif()
endif()

if(QJS_BACKPORT_CONTEXT_OOM)
    add_test(NAME interpreter-keyed-async-fastpaths
             COMMAND qjs_exe --std
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_keyed_async_fastpaths.js")
    set_tests_properties(
        interpreter-keyed-async-fastpaths
        PROPERTIES PASS_REGULAR_EXPRESSION "KEYED_ASYNC_FASTPATHS_OK" FAIL_REGULAR_EXPRESSION
                   "KEYED_ASYNC_FASTPATHS_FAIL|Error:|Assertion failed")
endif()

add_executable(interpreter-test-turbo_api tests/common/test_turbo_api.c)
target_compile_features(interpreter-test-turbo_api PRIVATE c_std_11)
target_link_libraries(interpreter-test-turbo_api PRIVATE quickjs-turbo::qjs)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    target_link_options(interpreter-test-turbo_api PRIVATE -Wl,-z,stack-size=1048576)
endif()
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-turbo-api
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
            --expect-regex "TURBO_API_PASS" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
            "$<TARGET_FILE:interpreter-test-turbo_api>")
else()
    add_test(NAME interpreter-turbo-api COMMAND interpreter-test-turbo_api)
    set_tests_properties(interpreter-turbo-api PROPERTIES PASS_REGULAR_EXPRESSION "TURBO_API_PASS")
endif()

add_executable(interpreter-test-hybrid_gc_wave1 tests/common/test_hybrid_gc_wave1.c)
target_compile_features(interpreter-test-hybrid_gc_wave1 PRIVATE c_std_11)
target_link_libraries(interpreter-test-hybrid_gc_wave1 PRIVATE quickjs-turbo::qjs)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    target_link_options(interpreter-test-hybrid_gc_wave1 PRIVATE -Wl,-z,stack-size=1048576)
endif()
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-hybrid-gc-wave1
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
            --expect-regex "HYBRID_GC_WAVE1_PASS" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
            "$<TARGET_FILE:interpreter-test-hybrid_gc_wave1>")
else()
    add_test(NAME interpreter-hybrid-gc-wave1 COMMAND interpreter-test-hybrid_gc_wave1)
    set_tests_properties(interpreter-hybrid-gc-wave1 PROPERTIES PASS_REGULAR_EXPRESSION
                                                                "HYBRID_GC_WAVE1_PASS")
endif()

add_executable(interpreter-test-gc_frame_scheduler tests/common/test_gc_frame_scheduler.c)
target_compile_features(interpreter-test-gc_frame_scheduler PRIVATE c_std_11)
target_compile_definitions(
    interpreter-test-gc_frame_scheduler
    PRIVATE QJS_TEST_HAS_CORE_OVERLAY=$<BOOL:${QJS_ENABLE_TURBO_CORE_OVERLAY}>)
target_link_libraries(interpreter-test-gc_frame_scheduler PRIVATE quickjs-turbo::qjs)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    target_link_options(interpreter-test-gc_frame_scheduler PRIVATE -Wl,-z,stack-size=1048576)
endif()
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-gc-frame-scheduler
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
            --expect-regex "GC_FRAME_SCHEDULER_PASS" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
            "$<TARGET_FILE:interpreter-test-gc_frame_scheduler>")
else()
    add_test(NAME interpreter-gc-frame-scheduler COMMAND interpreter-test-gc_frame_scheduler)
    set_tests_properties(interpreter-gc-frame-scheduler PROPERTIES PASS_REGULAR_EXPRESSION
                                                                   "GC_FRAME_SCHEDULER_PASS")
endif()

add_executable(interpreter-test-no_core_overlay tests/common/test_no_core_overlay.c)
target_compile_features(interpreter-test-no_core_overlay PRIVATE c_std_11)
target_compile_definitions(
    interpreter-test-no_core_overlay
    PRIVATE QJS_TEST_HAS_CORE_OVERLAY=$<BOOL:${QJS_ENABLE_TURBO_CORE_OVERLAY}>)
target_link_libraries(interpreter-test-no_core_overlay PRIVATE quickjs-turbo::qjs)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    target_link_options(interpreter-test-no_core_overlay PRIVATE -Wl,-z,stack-size=1048576)
endif()
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-no-core-overlay
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
            --expect-regex "NO_CORE_OVERLAY_25_SYMBOLS_PASS" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
            "$<TARGET_FILE:interpreter-test-no_core_overlay>")
else()
    add_test(NAME interpreter-no-core-overlay COMMAND interpreter-test-no_core_overlay)
    set_tests_properties(interpreter-no-core-overlay PROPERTIES PASS_REGULAR_EXPRESSION
                                                                "NO_CORE_OVERLAY_25_SYMBOLS_PASS")
endif()

add_executable(qjs-bench-nsh-jscall tools/common/bench/nsh_root_jscall_microbench.c)
target_compile_features(qjs-bench-nsh-jscall PRIVATE c_std_11)
target_link_libraries(qjs-bench-nsh-jscall PRIVATE quickjs-turbo::qjs)
if(Python3_EXECUTABLE)
    add_test(
        NAME interpreter-bench-nsh-jscall-smoke
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
            --expect-regex "mount_component" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
            "$<TARGET_FILE:qjs-bench-nsh-jscall>" --smoke)
else()
    add_test(NAME interpreter-bench-nsh-jscall-smoke COMMAND qjs-bench-nsh-jscall --smoke)
    set_tests_properties(interpreter-bench-nsh-jscall-smoke PROPERTIES PASS_REGULAR_EXPRESSION
                                                                       "mount_component")
endif()
if(Python3_EXECUTABLE
   AND NOT EMSCRIPTEN
   AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    add_test(
        NAME interpreter-debugger-overlay-contract
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_debugger_overlay_contract.py"
            --source-root "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(
        interpreter-debugger-overlay-contract
        PROPERTIES PASS_REGULAR_EXPRESSION "DEBUGGER_OVERLAY_CONTRACT_OK" FAIL_REGULAR_EXPRESSION
                   "Traceback|RuntimeError|ValueError")
endif()
if(QJS_DEBUGGER)
    add_executable(interpreter-test-debugger_core tests/common/test_debugger_core.c)
    target_compile_features(interpreter-test-debugger_core PRIVATE c_std_11)
    target_link_libraries(interpreter-test-debugger_core PRIVATE quickjs-turbo::qjs)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options(interpreter-test-debugger_core PRIVATE -Wl,-z,stack-size=1048576)
    endif()
    add_test(NAME interpreter-debugger-core COMMAND interpreter-test-debugger_core)

    add_executable(interpreter-test-cdp_protocol tests/common/test_cdp_protocol.c)
    target_compile_features(interpreter-test-cdp_protocol PRIVATE c_std_11)
    target_link_libraries(interpreter-test-cdp_protocol PRIVATE quickjs-turbo::qjs-cdp)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options(interpreter-test-cdp_protocol PRIVATE -Wl,-z,stack-size=1048576)
    endif()
    add_test(NAME interpreter-cdp-protocol COMMAND interpreter-test-cdp_protocol)

    if(Python3_EXECUTABLE
       AND NOT EMSCRIPTEN
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        set(QJS_TEST_DEBUGGER_OFF_EXE
            ""
            CACHE FILEPATH "Optional matching debugger-OFF qjs for CLI parity tests")
        set(debugger_parity_args)
        if(QJS_TEST_DEBUGGER_OFF_EXE)
            list(APPEND debugger_parity_args --off-exe "${QJS_TEST_DEBUGGER_OFF_EXE}")
        endif()
        add_test(
            NAME interpreter-cli-inspect
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_cli_inspect.py" --exe
                "$<TARGET_FILE:qjs_exe>" ${debugger_parity_args} --runner
                ${CMAKE_CROSSCOMPILING_EMULATOR})
        add_test(
            NAME interpreter-debugger-bytecode
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_debugger_bytecode.py" --exe
                "$<TARGET_FILE:qjs_exe>" --qjsc "$<TARGET_FILE:qjsc>" --runner
                ${CMAKE_CROSSCOMPILING_EMULATOR})
        set_tests_properties(interpreter-cli-inspect interpreter-debugger-bytecode
                             PROPERTIES TIMEOUT 180)
    endif()
endif()
if(QJS_PROPERTY_IC)
    add_test(NAME interpreter-property-ic-pic-only
             COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_property_ic.js")
    set_tests_properties(interpreter-property-ic-pic-only
                         PROPERTIES ENVIRONMENT "QJS_DISABLE_OWN_BYTECODE_TAIL=1")
endif()

add_test(NAME interpreter-string-key-numeric
         COMMAND qjs_exe "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_string_key_numeric.js")
add_test(NAME interpreter-string-key-numeric-c
         COMMAND qjs_exe "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_string_key_numeric.js")
set_tests_properties(
    interpreter-string-key-numeric-c
    PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
add_test(NAME interpreter-string-key-numeric-disabled
         COMMAND qjs_exe "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_string_key_numeric.js")
set_tests_properties(interpreter-string-key-numeric-disabled
                     PROPERTIES ENVIRONMENT "QJS_DISABLE_STRING_KEY_FAST=1")
set_tests_properties(
    interpreter-string-key-numeric interpreter-string-key-numeric-c
    interpreter-string-key-numeric-disabled
    PROPERTIES PASS_REGULAR_EXPRESSION "STRING_KEY_NUMERIC_OK" FAIL_REGULAR_EXPRESSION
               "FAIL|Error:|Assertion failed")

add_test(NAME interpreter-p0-p2-opt
         COMMAND qjs_exe "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_interp_p0_p2.js")
add_test(NAME interpreter-bigint-boundaries
         COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_bigint.js")
set_tests_properties(
    interpreter-p0-p2-opt
    PROPERTIES PASS_REGULAR_EXPRESSION "INTERP_P0_P2_OK" FAIL_REGULAR_EXPRESSION
               "INTERP_P0_P2_FAIL|Error:|Assertion failed")

add_executable(interpreter-test-p0_p2_host tests/common/native_p0_p2_host.c)
target_compile_features(interpreter-test-p0_p2_host PRIVATE c_std_11)
target_link_libraries(interpreter-test-p0_p2_host PRIVATE quickjs-turbo::qjs)
add_test(NAME interpreter-p0-p2-host COMMAND interpreter-test-p0_p2_host)
set_tests_properties(interpreter-p0-p2-host PROPERTIES PASS_REGULAR_EXPRESSION "P0_P2_HOST_PASS")

add_test(NAME interpreter-platform-fastpaths
         COMMAND qjs_exe "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_platform_fastpaths.js")
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64")
    add_test(NAME interpreter-native-json-family
             COMMAND qjs_exe
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/linux/test_linux_json_family.js")
    set_tests_properties(
        interpreter-native-json-family
        PROPERTIES FAIL_REGULAR_EXPRESSION "JSON_FAMILY_CHECK|Error:|Assertion failed" TIMEOUT 120)
endif()
add_test(NAME interpreter-platform-fastpaths-script
         COMMAND qjs_exe --script
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_platform_fastpaths.js")
if(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND CMAKE_CROSSCOMPILING_EMULATOR)
    set(_qjs_wasi_emu ${CMAKE_CROSSCOMPILING_EMULATOR})
    list(GET _qjs_wasi_emu 0 _qjs_wasi_emu_bin)
    list(REMOVE_AT _qjs_wasi_emu 0)
    add_test(
        NAME interpreter-platform-fastpaths-c
        COMMAND
            "${_qjs_wasi_emu_bin}" --env QJS_DISABLE_INTERP_FRAME=1 --env
            QJS_DISABLE_INTERNAL_INTERP=1 ${_qjs_wasi_emu} $<TARGET_FILE:qjs_exe>
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_platform_fastpaths.js")
else()
    add_test(NAME interpreter-platform-fastpaths-c
             COMMAND qjs_exe "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_platform_fastpaths.js")
    set_tests_properties(
        interpreter-platform-fastpaths-c
        PROPERTIES ENVIRONMENT "QJS_DISABLE_INTERP_FRAME=1;QJS_DISABLE_INTERNAL_INTERP=1")
endif()
set_tests_properties(
    interpreter-platform-fastpaths interpreter-platform-fastpaths-script
    interpreter-platform-fastpaths-c
    PROPERTIES PASS_REGULAR_EXPRESSION "PLATFORM_FASTPATHS_OK" FAIL_REGULAR_EXPRESSION
               "FAIL|Error:|Assertion failed")

add_executable(interpreter-test-fastpaths_oom tests/common/native_fastpaths_oom.c)
target_compile_features(interpreter-test-fastpaths_oom PRIVATE c_std_11)
target_link_libraries(interpreter-test-fastpaths_oom PRIVATE quickjs-turbo::qjs)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    target_link_options(interpreter-test-fastpaths_oom PRIVATE -Wl,-z,stack-size=1048576)
endif()
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(interpreter-test-fastpaths_oom PRIVATE -UNDEBUG)
elseif(WIN32)
    target_compile_options(interpreter-test-fastpaths_oom PRIVATE /UNDEBUG)
endif()
add_test(NAME interpreter-fastpaths-oom COMMAND interpreter-test-fastpaths_oom)
set_tests_properties(
    interpreter-fastpaths-oom PROPERTIES PASS_REGULAR_EXPRESSION "FASTPATHS_OOM_OK.*live=0 bytes=0"
                                         FAIL_REGULAR_EXPRESSION "Assertion failed|Error:")

# Build an isolated, non-installed probe test target carrying QJS_TEST_CTOR_CACHE_PROBES=1
# so shipping qjs / qjs_exe / SDK artifacts never carry test-only probe code or symbols,
# BUILD_SHARED_LIBS=ON links cleanly, and native assembly compile_commands stay single-owned.
get_target_property(qjs_probe_defs qjs COMPILE_DEFINITIONS)
get_target_property(qjs_probe_inc qjs INCLUDE_DIRECTORIES)
get_target_property(qjs_probe_opts qjs COMPILE_OPTIONS)
get_target_property(qjs_probe_deps qjs MANUALLY_ADDED_DEPENDENCIES)
if(qjs_probe_defs)
    list(REMOVE_ITEM qjs_probe_defs BUILDING_QJS_SHARED USING_QJS_SHARED)
else()
    set(qjs_probe_defs)
endif()
if(TARGET qjs-core AND NOT BUILD_SHARED_LIBS)
    get_target_property(qjs_probe_core_sources qjs-core SOURCES)
    get_target_property(qjs_probe_core_defs qjs-core COMPILE_DEFINITIONS)
    get_target_property(qjs_probe_core_inc qjs-core INCLUDE_DIRECTORIES)
    get_target_property(qjs_probe_core_opts qjs-core COMPILE_OPTIONS)
    get_target_property(qjs_probe_core_deps qjs-core MANUALLY_ADDED_DEPENDENCIES)
    add_library(qjs-test-p0_p2_probe_core OBJECT ${qjs_probe_core_sources})
    if(qjs_probe_core_defs)
        target_compile_definitions(qjs-test-p0_p2_probe_core PRIVATE ${qjs_probe_core_defs})
    endif()
    target_compile_definitions(qjs-test-p0_p2_probe_core PRIVATE QJS_TEST_CTOR_CACHE_PROBES=1)
    if(qjs_probe_core_inc)
        target_include_directories(qjs-test-p0_p2_probe_core BEFORE PRIVATE ${qjs_probe_core_inc})
    endif()
    if(qjs_probe_core_opts)
        target_compile_options(qjs-test-p0_p2_probe_core PRIVATE ${qjs_probe_core_opts})
    endif()
    if(qjs_probe_core_deps)
        add_dependencies(qjs-test-p0_p2_probe_core ${qjs_probe_core_deps})
    endif()
    set_target_properties(
        qjs-test-p0_p2_probe_core
        PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF
                   INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL OFF
                   INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)

    add_library(qjs-test-p0_p2_probe_cfg OBJECT src/common/internal/turbo-config.c)
    if(qjs_probe_defs)
        target_compile_definitions(qjs-test-p0_p2_probe_cfg PRIVATE ${qjs_probe_defs})
    endif()
    target_compile_definitions(qjs-test-p0_p2_probe_cfg PRIVATE QJS_TEST_CTOR_CACHE_PROBES=1)
    if(qjs_probe_inc)
        target_include_directories(qjs-test-p0_p2_probe_cfg BEFORE PRIVATE ${qjs_probe_inc})
    endif()
    if(qjs_probe_opts)
        target_compile_options(qjs-test-p0_p2_probe_cfg PRIVATE ${qjs_probe_opts})
    endif()
    set_target_properties(
        qjs-test-p0_p2_probe_cfg
        PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF
                   INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL OFF
                   INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)

    if(QJS_BASELINE_JIT_EFFECTIVE AND QJS_ENABLE_INTERP_FRAME)
        add_library(qjs-test-p0_p2_probe_re OBJECT src/common/regexp/libregexp.c)
        if(qjs_probe_defs)
            target_compile_definitions(qjs-test-p0_p2_probe_re PRIVATE ${qjs_probe_defs})
        endif()
        target_compile_definitions(qjs-test-p0_p2_probe_re PRIVATE QJS_TEST_CTOR_CACHE_PROBES=1)
        if(qjs_probe_inc)
            target_include_directories(qjs-test-p0_p2_probe_re BEFORE PRIVATE ${qjs_probe_inc})
        endif()
        if(qjs_probe_opts)
            target_compile_options(qjs-test-p0_p2_probe_re PRIVATE ${qjs_probe_opts})
        endif()
        if(qjs_probe_deps)
            add_dependencies(qjs-test-p0_p2_probe_re ${qjs_probe_deps})
        endif()
        set_target_properties(
            qjs-test-p0_p2_probe_re
            PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF
                       INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                       INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF
                       INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL OFF
                       INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)
    endif()

    add_executable(
        interpreter-test-p0_p2_probes
        tests/common/native_p0_p2_host.c $<TARGET_OBJECTS:qjs-test-p0_p2_probe_core>
        $<TARGET_OBJECTS:qjs-test-p0_p2_probe_cfg>)
    target_link_libraries(interpreter-test-p0_p2_probes PRIVATE qjs)
else()
    get_target_property(qjs_probe_sources qjs SOURCES)
    get_target_property(qjs_probe_libs qjs LINK_LIBRARIES)
    get_target_property(qjs_probe_launcher qjs C_COMPILER_LAUNCHER)
    add_library(qjs-test-p0_p2_probe_lib STATIC ${qjs_probe_sources})
    if(qjs_probe_defs)
        target_compile_definitions(qjs-test-p0_p2_probe_lib PRIVATE ${qjs_probe_defs})
    endif()
    target_compile_definitions(qjs-test-p0_p2_probe_lib PRIVATE QJS_TEST_CTOR_CACHE_PROBES=1)
    if(qjs_probe_inc)
        target_include_directories(qjs-test-p0_p2_probe_lib BEFORE PRIVATE ${qjs_probe_inc})
    endif()
    target_include_directories(qjs-test-p0_p2_probe_lib PUBLIC "${QJS_UPSTREAM_DIR}"
                                                               "${CMAKE_CURRENT_SOURCE_DIR}")
    if(qjs_probe_opts)
        target_compile_options(qjs-test-p0_p2_probe_lib PRIVATE ${qjs_probe_opts})
    endif()
    if(qjs_probe_libs)
        target_link_libraries(qjs-test-p0_p2_probe_lib PUBLIC ${qjs_probe_libs})
    endif()
    if(qjs_probe_launcher)
        set_property(TARGET qjs-test-p0_p2_probe_lib PROPERTY C_COMPILER_LAUNCHER
                                                              "${qjs_probe_launcher}")
    endif()
    if(qjs_probe_deps)
        add_dependencies(qjs-test-p0_p2_probe_lib ${qjs_probe_deps})
    endif()
    set_target_properties(
        qjs-test-p0_p2_probe_lib
        PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF
                   INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL OFF
                   INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)

    add_executable(interpreter-test-p0_p2_probes tests/common/native_p0_p2_host.c)
    target_link_libraries(interpreter-test-p0_p2_probes PRIVATE qjs-test-p0_p2_probe_lib)
endif()
set(qjs_test_vm_instrument OFF)
if(qjs_probe_defs)
    string(FIND "${qjs_probe_defs}" "VM_INSTRUMENT" qjs_vm_inst_idx)
    if(NOT qjs_vm_inst_idx EQUAL -1)
        set(qjs_test_vm_instrument ON)
    endif()
endif()
target_compile_features(interpreter-test-p0_p2_probes PRIVATE c_std_11)
target_compile_definitions(
    interpreter-test-p0_p2_probes
    PRIVATE QJS_TEST_CTOR_CACHE_PROBES=1 QJS_TEST_HAS_PROPERTY_IC=$<BOOL:${QJS_PROPERTY_IC}>
            QJS_TEST_VM_INSTRUMENT=$<BOOL:${qjs_test_vm_instrument}>)
add_test(NAME interpreter-p0-p2-probes COMMAND interpreter-test-p0_p2_probes)
set_tests_properties(interpreter-p0-p2-probes PROPERTIES ENVIRONMENT "QJS_BASELINE_JIT=0" LABELS
                                                         "interpreter-whitebox")

if(QJS_BASELINE_JIT_EFFECTIVE AND QJS_ENABLE_INTERP_FRAME)
    if(TARGET qjs-test-p0_p2_probe_core AND TARGET qjs-test-p0_p2_probe_re)
        add_executable(
            tjit-test-unit
            tests/common/test_tjit_unit.c $<TARGET_OBJECTS:qjs-test-p0_p2_probe_core>
            $<TARGET_OBJECTS:qjs-test-p0_p2_probe_cfg> $<TARGET_OBJECTS:qjs-test-p0_p2_probe_re>)
        target_link_libraries(tjit-test-unit PRIVATE quickjs-turbo::qjs)
    elseif(TARGET qjs-test-p0_p2_probe_lib)
        add_executable(tjit-test-unit tests/common/test_tjit_unit.c)
        target_link_libraries(tjit-test-unit PRIVATE qjs-test-p0_p2_probe_lib)
    else()
        add_executable(tjit-test-unit tests/common/test_tjit_unit.c)
        target_link_libraries(tjit-test-unit PRIVATE quickjs-turbo::qjs)
    endif()
    if(TARGET Threads::Threads
       AND NOT WIN32
       AND NOT EMSCRIPTEN
       AND NOT ANDROID
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_libraries(tjit-test-unit PRIVATE Threads::Threads)
    endif()
    target_compile_features(tjit-test-unit PRIVATE c_std_11)
    set(_tjit_asan_env "")
    if(QJS_ENABLE_ASAN)
        set(_tjit_asan_env ";ASAN_OPTIONS=detect_stack_use_after_return=0")
    endif()
    add_test(NAME tjit-unit-t16 COMMAND tjit-test-unit)
    set_tests_properties(
        tjit-unit-t16
        PROPERTIES ENVIRONMENT "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=16${_tjit_asan_env}"
                   TIMEOUT 240)
    add_test(NAME tjit-unit-t1 COMMAND tjit-test-unit)
    set_tests_properties(
        tjit-unit-t1
        PROPERTIES ENVIRONMENT "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=1${_tjit_asan_env}"
                   TIMEOUT 240)

    option(QJS_LIBFUZZER
           "Build tjit-test-fuzz-diff in coverage-guided LibFuzzer / SanitizerCoverage mode" OFF)
    add_executable(tjit-test-fuzz-diff tests/common/fuzz_tjit_diff.c)
    target_compile_features(tjit-test-fuzz-diff PRIVATE c_std_11)
    target_link_libraries(tjit-test-fuzz-diff PRIVATE quickjs-turbo::qjs)
    if(QJS_LIBFUZZER)
        target_compile_definitions(tjit-test-fuzz-diff PRIVATE QJS_LIBFUZZER=1)
        if(CMAKE_C_COMPILER_ID MATCHES "Clang")
            if(TARGET qjs-core)
                target_compile_options(qjs-core
                                       PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fsanitize=fuzzer-no-link>")
            endif()
            target_compile_options(qjs PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fsanitize=fuzzer-no-link>")
            target_compile_options(tjit-test-fuzz-diff PRIVATE -fsanitize=fuzzer)
            target_link_options(tjit-test-fuzz-diff PRIVATE -fsanitize=fuzzer)
        elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
            if(TARGET qjs-core)
                target_compile_options(
                    qjs-core PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fsanitize-coverage=trace-pc>")
            endif()
            target_compile_options(qjs
                                   PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fsanitize-coverage=trace-pc>")
        endif()
    else()
        add_test(NAME tjit-fuzz-diff COMMAND tjit-test-fuzz-diff 300)
        set_tests_properties(tjit-fuzz-diff PROPERTIES TIMEOUT 180 PASS_REGULAR_EXPRESSION
                                                       "TJIT_FUZZ_DIFF_AND_OOM_PASS")
        if(QJS_ENABLE_ASAN)
            set_tests_properties(
                tjit-fuzz-diff PROPERTIES ENVIRONMENT
                                          "ASAN_OPTIONS=detect_stack_use_after_return=0")
        endif()
    endif()

    add_executable(tjit-test-jit-gcstress tests/common/test_jit_gcstress.c)
    target_compile_features(tjit-test-jit-gcstress PRIVATE c_std_11)
    target_link_libraries(tjit-test-jit-gcstress PRIVATE quickjs-turbo::qjs)
    add_test(NAME tjit-t1-jit-gcstress COMMAND tjit-test-jit-gcstress)
    set_tests_properties(
        tjit-t1-jit-gcstress
        PROPERTIES PASS_REGULAR_EXPRESSION "JIT_GCSTRESS_OK .*live_allocs=0 live_bytes=0" LABELS
                   "baseline-jit" TIMEOUT 180)
    if(QJS_ENABLE_ASAN)
        set_tests_properties(tjit-t1-jit-gcstress
                             PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_stack_use_after_return=0")
    endif()

    if(TARGET run-test262 AND EXISTS "${QJS_UPSTREAM_DIR}/test262/test/language")
        add_test(NAME tjit-t1-test262-fast COMMAND run-test262 -m -c test262.conf -x
                                                   test262-fast.conf -a)
        set_tests_properties(
            tjit-t1-test262-fast
            PROPERTIES WORKING_DIRECTORY
                       "${QJS_UPSTREAM_DIR}"
                       ENVIRONMENT
                       "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=1"
                       LABELS
                       "baseline-jit;test262"
                       TIMEOUT
                       900)
    endif()

    if(QJS_DEBUGGER)
        add_executable(tjit-test-debug-cdp tests/common/test_tjit_debug_cdp.c)
        target_compile_features(tjit-test-debug-cdp PRIVATE c_std_11)
        target_link_libraries(tjit-test-debug-cdp PRIVATE quickjs-turbo::qjs-cdp)
        add_test(NAME tjit-debug-cdp COMMAND tjit-test-debug-cdp)
        set_tests_properties(tjit-debug-cdp PROPERTIES TIMEOUT 120)
        if(QJS_ENABLE_ASAN)
            set_tests_properties(
                tjit-debug-cdp PROPERTIES ENVIRONMENT
                                          "ASAN_OPTIONS=detect_stack_use_after_return=0")
        endif()
    endif()
    set_tests_properties(tjit-unit-t16 tjit-unit-t1 PROPERTIES LABELS "baseline-jit")
    if(NOT QJS_LIBFUZZER)
        set_property(
            TEST tjit-fuzz-diff
            APPEND
            PROPERTY LABELS "baseline-jit")
    endif()
    if(TARGET tjit-test-debug-cdp)
        set_property(
            TEST tjit-debug-cdp
            APPEND
            PROPERTY LABELS "baseline-jit")
    endif()
    if(QJS_ENABLE_ASAN)
        add_test(NAME tjit-unit-asan-poison-pools COMMAND tjit-test-unit)
        set_tests_properties(
            tjit-unit-asan-poison-pools
            PROPERTIES
                ENVIRONMENT
                "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=1;QJS_TJIT_ASAN_POISON_POOLS=1;ASAN_OPTIONS=detect_stack_use_after_return=0"
                LABELS
                "baseline-jit"
                TIMEOUT
                240)
    endif()

    # Comprehensive semantic, IC, GC, coroutine, RegExp, OOM & stability suites in Baseline JIT
    foreach(_tjit_thr 16 1)
        set(_tjit_pfx "tjit-t${_tjit_thr}")
        set(_tjit_env "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=${_tjit_thr}")

        add_test(NAME ${_tjit_pfx}-upstream-language COMMAND run-test262 -c tests.conf -f
                                                             tests/test_language.js)
        add_test(NAME ${_tjit_pfx}-upstream-builtins COMMAND run-test262 -c tests.conf -f
                                                             tests/test_builtin.js)
        set_tests_properties(
            ${_tjit_pfx}-upstream-language ${_tjit_pfx}-upstream-builtins
            PROPERTIES WORKING_DIRECTORY
                       "${QJS_UPSTREAM_DIR}"
                       ENVIRONMENT
                       "${_tjit_env}"
                       LABELS
                       "baseline-jit"
                       TIMEOUT
                       240)
        if(UNIX
           AND DEFINED qjs_upstream_tests_conf_file
           AND Python3_EXECUTABLE)
            add_test(
                NAME ${_tjit_pfx}-upstream-tests-suite
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --max-nofile 256 --stream both --expect-regex "Result: 0/121 errors" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:run-test262>" -t 1 -c
                    "${qjs_upstream_tests_conf_file}")
            set_tests_properties(
                ${_tjit_pfx}-upstream-tests-suite
                PROPERTIES WORKING_DIRECTORY
                           "${QJS_UPSTREAM_DIR}"
                           ENVIRONMENT
                           "${_tjit_env}"
                           LABELS
                           "baseline-jit"
                           RESOURCE_LOCK
                           upstream_worktree
                           TIMEOUT
                           300)
        elseif(WIN32 AND Python3_EXECUTABLE)
            add_test(
                NAME ${_tjit_pfx}-upstream-tests-suite
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --stream both --expect-regex "Result: 0/122 errors" --
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:run-test262>" -t 1 -c
                    tests.conf)
            set_tests_properties(
                ${_tjit_pfx}-upstream-tests-suite
                PROPERTIES WORKING_DIRECTORY
                           "${QJS_UPSTREAM_DIR}"
                           ENVIRONMENT
                           "${_tjit_env}"
                           LABELS
                           "baseline-jit"
                           RESOURCE_LOCK
                           upstream_worktree
                           TIMEOUT
                           300)
        endif()

        add_test(NAME ${_tjit_pfx}-upstream-api COMMAND api-test)
        add_test(NAME ${_tjit_pfx}-semantics
                 COMMAND qjs_exe -m "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_semantics.js")
        add_test(NAME ${_tjit_pfx}-p0-p2-opt
                 COMMAND qjs_exe "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_interp_p0_p2.js")
        add_test(NAME ${_tjit_pfx}-p0-p2-host COMMAND interpreter-test-p0_p2_host)
        add_test(NAME ${_tjit_pfx}-bigint
                 COMMAND qjs_exe --std "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_bigint.js")
        add_test(NAME ${_tjit_pfx}-string-key-numeric
                 COMMAND qjs_exe
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_string_key_numeric.js")
        add_test(NAME ${_tjit_pfx}-array-splice
                 COMMAND qjs_exe -m
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_array_splice.js")
        add_test(NAME ${_tjit_pfx}-realm-isolation COMMAND interpreter-test-realm_isolation)
        add_test(NAME ${_tjit_pfx}-turbo-api COMMAND interpreter-test-turbo_api)
        set_tests_properties(
            ${_tjit_pfx}-upstream-api
            ${_tjit_pfx}-semantics
            ${_tjit_pfx}-p0-p2-opt
            ${_tjit_pfx}-p0-p2-host
            ${_tjit_pfx}-bigint
            ${_tjit_pfx}-string-key-numeric
            ${_tjit_pfx}-array-splice
            ${_tjit_pfx}-realm-isolation
            ${_tjit_pfx}-turbo-api
            PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS "baseline-jit" TIMEOUT 240)

        if(TARGET interpreter-test-property_store)
            add_test(NAME ${_tjit_pfx}-property-store COMMAND interpreter-test-property_store)
            set_tests_properties(
                ${_tjit_pfx}-property-store PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS
                                                       "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-property_ic_public)
            add_test(NAME ${_tjit_pfx}-property-ic-public
                     COMMAND interpreter-test-property_ic_public)
            set_tests_properties(
                ${_tjit_pfx}-property-ic-public PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS
                                                           "baseline-jit" TIMEOUT 180)
            add_test(NAME ${_tjit_pfx}-property-ic-public-adaptive-off
                     COMMAND interpreter-test-property_ic_public)
            set_tests_properties(
                ${_tjit_pfx}-property-ic-public-adaptive-off
                PROPERTIES ENVIRONMENT "${_tjit_env};QJS_DISABLE_IC_ADAPTIVE_WAYS=1" LABELS
                           "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-property_ic_adaptive)
            add_test(NAME ${_tjit_pfx}-property-ic-adaptive
                     COMMAND interpreter-test-property_ic_adaptive)
            set_tests_properties(
                ${_tjit_pfx}-property-ic-adaptive PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS
                                                             "baseline-jit" TIMEOUT 180)
            add_test(NAME ${_tjit_pfx}-property-ic-adaptive-off
                     COMMAND interpreter-test-property_ic_adaptive)
            set_tests_properties(
                ${_tjit_pfx}-property-ic-adaptive-off
                PROPERTIES ENVIRONMENT "${_tjit_env};QJS_DISABLE_IC_ADAPTIVE_WAYS=1" LABELS
                           "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-string_concat)
            add_test(NAME ${_tjit_pfx}-string-concat-host COMMAND interpreter-test-string_concat)
            set_tests_properties(
                ${_tjit_pfx}-string-concat-host PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS
                                                           "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-regexp_exec)
            add_test(NAME ${_tjit_pfx}-regexp-exec-ownership COMMAND interpreter-test-regexp_exec)
            set_tests_properties(
                ${_tjit_pfx}-regexp-exec-ownership PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS
                                                              "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-coroutine_segments)
            add_test(
                NAME ${_tjit_pfx}-coroutine-segments
                COMMAND
                    qjs_exe --std -m
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_coroutine_native_segments.js")
            add_test(NAME ${_tjit_pfx}-coroutine-segments-host
                     COMMAND interpreter-test-coroutine_segments)
            set_tests_properties(
                ${_tjit_pfx}-coroutine-segments ${_tjit_pfx}-coroutine-segments-host
                PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-promise_oom)
            add_test(NAME ${_tjit_pfx}-promise-oom COMMAND interpreter-test-promise_oom)
            set_tests_properties(
                ${_tjit_pfx}-promise-oom
                PROPERTIES ENVIRONMENT
                           "${_tjit_env}"
                           PASS_REGULAR_EXPRESSION
                           "PROMISE_OOM_OK trials=[0-9]+ live=0"
                           LABELS
                           "baseline-jit"
                           TIMEOUT
                           180)
        endif()
        if(QJS_HYBRID_GC
           AND QJS_BACKPORT_CONTEXT_OOM
           AND NOT QJS_BACKPORT_NATIVE_MODULES)
            add_test(NAME ${_tjit_pfx}-hybrid-gc
                     COMMAND qjs_exe --std
                             "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_hybrid_gc_ab.js")
            set_tests_properties(
                ${_tjit_pfx}-hybrid-gc
                PROPERTIES ENVIRONMENT
                           "${_tjit_env}"
                           PASS_REGULAR_EXPRESSION
                           "HYBRID_GC_AB_TORTURE_OK"
                           LABELS
                           "baseline-jit"
                           TIMEOUT
                           240)
        endif()
        if(QJS_BACKPORT_CONTEXT_OOM)
            add_test(
                NAME ${_tjit_pfx}-keyed-async-fastpaths
                COMMAND qjs_exe --std
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_keyed_async_fastpaths.js")
            set_tests_properties(
                ${_tjit_pfx}-keyed-async-fastpaths
                PROPERTIES ENVIRONMENT
                           "${_tjit_env}"
                           PASS_REGULAR_EXPRESSION
                           "KEYED_ASYNC_FASTPATHS_OK"
                           LABELS
                           "baseline-jit"
                           TIMEOUT
                           180)
        endif()
        if(TARGET interpreter-test-async_capability)
            add_test(NAME ${_tjit_pfx}-async-ordinary-ownership
                     COMMAND interpreter-test-async_capability ordinary)
            add_test(NAME ${_tjit_pfx}-async-generator-ownership
                     COMMAND interpreter-test-async_capability generator)
            set_tests_properties(
                ${_tjit_pfx}-async-ordinary-ownership ${_tjit_pfx}-async-generator-ownership
                PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-hybrid_gc_wave1)
            add_test(NAME ${_tjit_pfx}-hybrid-gc-wave1 COMMAND interpreter-test-hybrid_gc_wave1)
            set_tests_properties(
                ${_tjit_pfx}-hybrid-gc-wave1 PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS
                                                        "baseline-jit" TIMEOUT 180)
        endif()
        if(TARGET interpreter-test-gc_frame_scheduler)
            add_test(NAME ${_tjit_pfx}-gc-frame-scheduler
                     COMMAND interpreter-test-gc_frame_scheduler)
            set_tests_properties(
                ${_tjit_pfx}-gc-frame-scheduler PROPERTIES ENVIRONMENT "${_tjit_env}" LABELS
                                                           "baseline-jit" TIMEOUT 180)
        endif()
    endforeach()
endif()

if(Python3_EXECUTABLE)
    add_test(NAME interpreter-arch-boundaries
             COMMAND "${Python3_EXECUTABLE}" -B
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_arch_boundaries.py")
    set_tests_properties(interpreter-arch-boundaries PROPERTIES RESOURCE_LOCK upstream_worktree)
endif()

add_executable(interpreter-test-compiler_memory tests/common/native_compiler_memory.c)
target_compile_features(interpreter-test-compiler_memory PRIVATE c_std_11)
target_link_libraries(interpreter-test-compiler_memory PRIVATE quickjs-turbo::qjs)
if(QJS_OWN_BYTECODE_RECEIPT_FILE AND NOT BUILD_SHARED_LIBS)
    target_compile_definitions(interpreter-test-compiler_memory
                               PRIVATE QJS_TEST_OWN_BYTECODE_TAIL=1)
    add_test(NAME interpreter-own-bytecode-tail COMMAND interpreter-test-compiler_memory
                                                        --own-bytecode-tail)
endif()
if(WIN32
   AND CMAKE_C_COMPILER_ID STREQUAL "GNU"
   AND QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64"
   AND NOT BUILD_SHARED_LIBS)
    target_compile_definitions(interpreter-test-compiler_memory PRIVATE QJS_TEST_WRAP_MINGW_ARENA=1)
    target_link_options(interpreter-test-compiler_memory PRIVATE "-Wl,--wrap=malloc,--wrap=free")
endif()
if(NOT BUILD_SHARED_LIBS
   AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
   AND NOT ANDROID
   AND NOT EMSCRIPTEN)
    target_compile_definitions(interpreter-test-compiler_memory PRIVATE QJS_TEST_WRAP_MALLOC_TRIM=1)
    target_link_options(interpreter-test-compiler_memory PRIVATE "-Wl,--wrap=malloc_trim")
endif()
add_test(NAME interpreter-compiler-memory COMMAND interpreter-test-compiler_memory)

if(Python3_EXECUTABLE)
    set(qjs_cm_contract_args --build-dir "${CMAKE_CURRENT_BINARY_DIR}")
    if(QJS_OWN_BYTECODE_RECEIPT_FILE)
        list(APPEND qjs_cm_contract_args --require-receipt "${QJS_OWN_BYTECODE_RECEIPT_FILE}")
        if(NOT QJS_USE_PREGEN_ASM)
            add_test(
                NAME interpreter-pregen-compiler-memory
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_pregen_compiler_memory.py"
                    --cmake "${CMAKE_COMMAND}" --ctest "${CMAKE_CTEST_COMMAND}" --build-dir
                    "${CMAKE_CURRENT_BINARY_DIR}" --cache-dir "${CMAKE_BINARY_DIR}" --receipt
                    "${QJS_OWN_BYTECODE_RECEIPT_FILE}")
        endif()
    endif()
    add_test(
        NAME interpreter-compiler-memory-contracts
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_compiler_memory_contracts.py"
            ${qjs_cm_contract_args})

    if(CMAKE_BUILD_TYPE MATCHES "Debug"
       AND NOT EMSCRIPTEN
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        add_test(
            NAME interpreter-bytecode-dump-bounds
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_bytecode_dump_bounds.py" --exe
                "$<TARGET_FILE:qjs_exe>" --runner ${CMAKE_CROSSCOMPILING_EMULATOR})
        set_tests_properties(interpreter-bytecode-dump-bounds
                             PROPERTIES PASS_REGULAR_EXPRESSION "BYTECODE_DUMP_BOUNDS_PASS")
    endif()
endif()

# Production stability suite (OOM sweep, memory soak, fault recovery, multi-thread,
# bytecode round-trip, and standalone fuzz smoke harnesses).
set(qjs_stability_targets
    "stability-oom-sweep:tests/common/stability/test_oom_sweep.c:STABILITY_OOM_SWEEP_OK.*live=0 bytes=0"
    "stability-soak-memory:tests/common/stability/test_soak_memory.c:STABILITY_SOAK_MEMORY_OK.*drift_pct=.*live=0 bytes=0"
    "stability-fault-recovery:tests/common/stability/test_fault_recovery.c:STABILITY_FAULT_RECOVERY_OK.*live=0 bytes=0"
    "stability-mt-runtime:tests/common/stability/test_mt_runtime.c:STABILITY_MT_RUNTIME_OK.*live=0 bytes=0"
    "stability-bytecode-roundtrip:tests/common/stability/test_bytecode_roundtrip.c:STABILITY_BYTECODE_ROUNDTRIP_OK.*live=0 bytes=0"
    "stability-fuzz-bytecode-read:tests/common/fuzzing/fuzz_bytecode_read.c:FUZZ_BYTECODE_READ_OK.*live=0 bytes=0"
    "stability-fuzz-regexp-json:tests/common/fuzzing/fuzz_regexp_json.c:FUZZ_REGEXP_JSON_OK.*live=0 bytes=0"
    "stability-fuzz-gc-graph:tests/common/fuzzing/fuzz_gc_graph.c:FUZZ_GC_GRAPH_OK runs=132 curated_steps=24 total_steps=[1-9][0-9]* op_mask=0xffff .*live=0 bytes=0"
)
foreach(entry IN LISTS qjs_stability_targets)
    string(REPLACE ":" ";" parts "${entry}")
    list(GET parts 0 st_name)
    list(GET parts 1 st_src)
    list(GET parts 2 st_regex)
    add_executable("${st_name}" "${st_src}")
    target_compile_features("${st_name}" PRIVATE c_std_11)
    target_link_libraries("${st_name}" PRIVATE quickjs-turbo::qjs)
    if(st_src MATCHES "^tests/common/fuzzing/")
        target_compile_definitions("${st_name}" PRIVATE QJS_FUZZ_STANDALONE=1)
    endif()
    if(st_name STREQUAL "stability-mt-runtime"
       AND UNIX
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        find_package(Threads REQUIRED)
        target_link_libraries("${st_name}" PRIVATE Threads::Threads)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options("${st_name}" PRIVATE -Wl,-z,stack-size=1048576)
    endif()
    if(Python3_EXECUTABLE)
        add_test(
            NAME "${st_name}"
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                --expect-regex "${st_regex}" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
                "$<TARGET_FILE:${st_name}>")
    else()
        add_test(NAME "${st_name}" COMMAND "${st_name}")
    endif()
    if(QJS_BASELINE_JIT_EFFECTIVE
       AND QJS_ENABLE_INTERP_FRAME
       AND st_name
           MATCHES
           "^stability-(oom-sweep|soak-memory|fault-recovery|mt-runtime|bytecode-roundtrip|fuzz-bytecode-read|fuzz-regexp-json|fuzz-gc-graph)$"
    )
        foreach(_tjit_thr 16 1)
            set(_st_tjit "tjit-t${_tjit_thr}-${st_name}")
            if(Python3_EXECUTABLE)
                add_test(
                    NAME "${_st_tjit}"
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                        --expect-regex "${st_regex}" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
                        "$<TARGET_FILE:${st_name}>")
            else()
                add_test(NAME "${_st_tjit}" COMMAND "${st_name}")
            endif()
            set(_st_tjit_env "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=${_tjit_thr}")
            if(QJS_ENABLE_ASAN AND st_name STREQUAL "stability-oom-sweep")
                list(APPEND _st_tjit_env "QJS_DISABLE_NATIVE_OWN_BYTECODE=1")
            endif()
            set_tests_properties("${_st_tjit}" PROPERTIES ENVIRONMENT "${_st_tjit_env}" LABELS
                                                          "baseline-jit" TIMEOUT 240)
            if(QJS_ENABLE_ASAN
               AND QJS_ENABLE_INTERP_FRAME
               AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
                set_property(
                    TEST "${_st_tjit}"
                    APPEND
                    PROPERTY ENVIRONMENT_MODIFICATION
                             "ASAN_OPTIONS=string_prepend:detect_stack_use_after_return=0:")
            endif()
        endforeach()
    endif()
endforeach()

# Native ASM VM backends require ASan fake-stack disabled so JS_GetStackPointer()
# matches rt->stack_top even when developers run ctest without exporting ASAN_OPTIONS.
if(QJS_ENABLE_ASAN
   AND QJS_ENABLE_INTERP_FRAME
   AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
    set(_qjs_native_asan_tests
        interpreter-turbo-api
        stability-oom-sweep
        stability-soak-memory
        stability-fault-recovery
        stability-mt-runtime
        stability-bytecode-roundtrip
        stability-fuzz-bytecode-read
        stability-fuzz-regexp-json
        stability-fuzz-gc-graph)
    if(QJS_HYBRID_GC
       AND QJS_BACKPORT_CONTEXT_OOM
       AND NOT QJS_BACKPORT_NATIVE_MODULES)
        list(
            APPEND
            _qjs_native_asan_tests
            interpreter-hybrid-gc-default
            interpreter-hybrid-gc-off
            interpreter-hybrid-gc-no-partial
            interpreter-hybrid-gc-no-fast-rc
            interpreter-hybrid-gc-wave1
            interpreter-gc-frame-scheduler)
    endif()
    if(QJS_ASAN_POISON_ARENA)
        list(APPEND _qjs_native_asan_tests interpreter-arena-asan-poison)
    else()
        list(APPEND _qjs_native_asan_tests interpreter-arena-asan-default-bypass)
    endif()
    foreach(_t IN LISTS _qjs_native_asan_tests)
        if(TEST "${_t}")
            set_property(
                TEST "${_t}"
                APPEND
                PROPERTY ENVIRONMENT_MODIFICATION
                         "ASAN_OPTIONS=string_prepend:detect_stack_use_after_return=0:")
        endif()
    endforeach()
endif()

# Talaria AOT (`qjsc --aot`) parity across existing fuzz, gcstress, stability, upstream & test262 suites
if(_qjs_talaria_aot_ready
   AND TARGET qjsc
   AND Python3_EXECUTABLE)
    set(_qjs_aot_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/talaria-tests")
    file(MAKE_DIRECTORY "${_qjs_aot_gen_dir}")
    set(_qjs_aot_shim_hdr "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/aot_harness_shim.h")
    set(_qjs_aot_gen_py "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/gen_aot_harness.py")

    macro(_qjs_apply_aot_shim tgt)
        if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(
                "${tgt}" PRIVATE "$<$<COMPILE_LANGUAGE:C>:SHELL:-include ${_qjs_aot_shim_hdr}>")
        elseif(WIN32)
            target_compile_options("${tgt}" PRIVATE "/FI${_qjs_aot_shim_hdr}")
        endif()
    endmacro()

    macro(_qjs_build_aot_standalone_exe tgt_name out_stem extra_qjsc_flags)
        set(_aot_c "${_qjs_aot_gen_dir}/${out_stem}.c")
        add_custom_command(
            OUTPUT "${_aot_c}"
            COMMAND
                "${CMAKE_COMMAND}" -E env "TALARIA_STRESS_ADMISSION=1"
                "ASAN_OPTIONS=detect_stack_use_after_return=0:allocator_may_return_null=1"
                ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:qjsc>" --aot -e ${extra_qjsc_flags}
                -o "${_aot_c}" ${ARGN}
            DEPENDS qjsc ${ARGN}
            VERBATIM)
        set_source_files_properties("${_aot_c}" PROPERTIES GENERATED TRUE)
        add_executable("${tgt_name}" "${_aot_c}")
        add_qjs_libc_if_needed("${tgt_name}")
        target_include_directories("${tgt_name}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                         "${QJS_UPSTREAM_DIR}")
        target_compile_definitions("${tgt_name}" PRIVATE ${qjs_defines})
        target_link_libraries("${tgt_name}" PRIVATE qjs)
    endmacro()

    set(_aot_modes "tvm")
    if(QJS_BASELINE_JIT_EFFECTIVE)
        list(APPEND _aot_modes "tjit")
    endif()

    # 1. Existing fuzz_tjit_diff.c (differential grammar seeds + IRQ reentry + monotonic OOM sweeps)
    if(NOT QJS_LIBFUZZER)
        set(_aot_fuzz_bundle "${_qjs_aot_gen_dir}/aot_fuzz_diff_bundle.c")
        set(_aot_fuzz_seed_count 300)
        if(QJS_ENABLE_GC_STRESS)
            set(_aot_fuzz_seed_count 4)
        elseif(CMAKE_CROSSCOMPILING_EMULATOR)
            set(_aot_fuzz_seed_count 100)
        endif()
        add_custom_command(
            OUTPUT "${_aot_fuzz_bundle}"
            COMMAND
                "${Python3_EXECUTABLE}" -B "${_qjs_aot_gen_py}" --qjsc "$<TARGET_FILE:qjsc>"
                --output "${_aot_fuzz_bundle}" --c-source
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/fuzz_tjit_diff.c" --fuzz-tjit-seeds
                ${_aot_fuzz_seed_count} --stress-admission --emulator "${_qjs_aot_emu_joined}"
            DEPENDS qjsc "${_qjs_aot_gen_py}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/fuzz_tjit_diff.c"
            VERBATIM)
        set_source_files_properties("${_aot_fuzz_bundle}" PROPERTIES GENERATED TRUE)
        add_executable(aot-test-fuzz-diff tests/common/fuzz_tjit_diff.c "${_aot_fuzz_bundle}")
        target_compile_features(aot-test-fuzz-diff PRIVATE c_std_11)
        target_compile_definitions(aot-test-fuzz-diff PRIVATE QJS_AOT_SHIM_MODE_DIFF=1)
        _qjs_apply_aot_shim(aot-test-fuzz-diff)
        target_link_libraries(aot-test-fuzz-diff PRIVATE quickjs-turbo::qjs)

        add_test(NAME aot-tvm-fuzz-diff COMMAND aot-test-fuzz-diff ${_aot_fuzz_seed_count})
        set_tests_properties(
            aot-tvm-fuzz-diff
            PROPERTIES ENVIRONMENT
                       "QJS_AOT_SHIM_TVM_ONLY=1;TALARIA_REQUIRE_HITS=1"
                       PASS_REGULAR_EXPRESSION
                       "TJIT_FUZZ_DIFF_AND_OOM_PASS"
                       LABELS
                       "talaria-aot"
                       TIMEOUT
                       240)
        if(QJS_BASELINE_JIT_EFFECTIVE)
            add_test(NAME aot-tjit-fuzz-diff COMMAND aot-test-fuzz-diff ${_aot_fuzz_seed_count})
            set_tests_properties(
                aot-tjit-fuzz-diff
                PROPERTIES ENVIRONMENT
                           "TALARIA_REQUIRE_HITS=1"
                           PASS_REGULAR_EXPRESSION
                           "TJIT_FUZZ_DIFF_AND_OOM_PASS"
                           LABELS
                           "talaria-aot"
                           TIMEOUT
                           240)
        endif()
    endif()

    # 2. Existing fuzz_eval_diff.py (differential grammar fuzzer compiling via qjsc --aot -e)
    if(NOT BUILD_SHARED_LIBS
       AND NOT QJS_ENABLE_ASAN
       AND NOT QJS_ENABLE_UBSAN
       AND NOT QJS_ENABLE_TSAN
       AND NOT QJS_ENABLE_GC_STRESS)
        set(_aot_ediff_args
            --aot-qjsc
            "$<TARGET_FILE:qjsc>"
            --reference
            "$<TARGET_FILE:qjs_exe>"
            --aot-cc
            "${CMAKE_C_COMPILER}"
            --aot-libqjs
            "$<TARGET_LINKER_FILE:qjs>"
            --aot-upstream-dir
            "${QJS_UPSTREAM_DIR}"
            --aot-system-name
            "${CMAKE_SYSTEM_NAME}"
            --count
            16)
        if(NOT _qjs_aot_emu_joined STREQUAL "")
            list(APPEND _aot_ediff_args "--aot-emulator=${_qjs_aot_emu_joined}")
        endif()
        if(TARGET qjs-libc)
            list(APPEND _aot_ediff_args --aot-libqjs-libc "$<TARGET_LINKER_FILE:qjs-libc>")
        endif()
        if(DEFINED _qjs_aot_cl_rt AND NOT _qjs_aot_cl_rt STREQUAL "")
            list(APPEND _aot_ediff_args "--aot-cl-rt=${_qjs_aot_cl_rt}")
        endif()
        add_test(
            NAME aot-fuzz-eval-diff
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/fuzzing/fuzz_eval_diff.py"
                ${_aot_ediff_args})
        set_tests_properties(
            aot-fuzz-eval-diff PROPERTIES PASS_REGULAR_EXPRESSION "FUZZ_EVAL_DIFF_OK" LABELS
                                          "talaria-aot" TIMEOUT 240)
    endif()

    # 3. Existing test_jit_gcstress.c (runtime JS_SetGCThreshold(rt, 0) differential torture)
    set(_aot_gcstress_bundle "${_qjs_aot_gen_dir}/aot_gcstress_bundle.c")
    add_custom_command(
        OUTPUT "${_aot_gcstress_bundle}"
        COMMAND
            "${Python3_EXECUTABLE}" -B "${_qjs_aot_gen_py}" --qjsc "$<TARGET_FILE:qjsc>" --output
            "${_aot_gcstress_bundle}" --c-source
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_jit_gcstress.c" --stress-admission
            --emulator "${_qjs_aot_emu_joined}"
        DEPENDS qjsc "${_qjs_aot_gen_py}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_jit_gcstress.c"
        VERBATIM)
    set_source_files_properties("${_aot_gcstress_bundle}" PROPERTIES GENERATED TRUE)
    add_executable(aot-test-jit-gcstress tests/common/test_jit_gcstress.c "${_aot_gcstress_bundle}")
    target_compile_features(aot-test-jit-gcstress PRIVATE c_std_11)
    target_compile_definitions(aot-test-jit-gcstress PRIVATE QJS_AOT_SHIM_MODE_DIFF=1)
    _qjs_apply_aot_shim(aot-test-jit-gcstress)
    target_link_libraries(aot-test-jit-gcstress PRIVATE quickjs-turbo::qjs)

    add_test(NAME aot-tvm-jit-gcstress COMMAND aot-test-jit-gcstress)
    set_tests_properties(
        aot-tvm-jit-gcstress
        PROPERTIES ENVIRONMENT
                   "QJS_AOT_SHIM_TVM_ONLY=1;TALARIA_REQUIRE_HITS=1"
                   PASS_REGULAR_EXPRESSION
                   "JIT_GCSTRESS_OK .*live_allocs=0 live_bytes=0"
                   LABELS
                   "talaria-aot"
                   TIMEOUT
                   180)
    if(QJS_BASELINE_JIT_EFFECTIVE)
        add_test(NAME aot-tjit-jit-gcstress COMMAND aot-test-jit-gcstress)
        set_tests_properties(
            aot-tjit-jit-gcstress
            PROPERTIES ENVIRONMENT
                       "TALARIA_REQUIRE_HITS=1"
                       PASS_REGULAR_EXPRESSION
                       "JIT_GCSTRESS_OK .*live_allocs=0 live_bytes=0"
                       LABELS
                       "talaria-aot"
                       TIMEOUT
                       180)
    endif()

    # 4. Standalone `qjsc --aot -e` executables for existing VM & upstream JS suites
    _qjs_build_aot_standalone_exe(aot-exe-semantics aot_vm_semantics "-m"
                                  "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_semantics.js")
    _qjs_build_aot_standalone_exe(
        aot-exe-p0-p2-opt aot_vm_p0_p2 ""
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_interp_p0_p2.js")
    _qjs_build_aot_standalone_exe(aot-exe-bigint aot_vm_bigint "-m"
                                  "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_bigint.js")
    _qjs_build_aot_standalone_exe(
        aot-exe-string-key-numeric aot_string_key_numeric ""
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_string_key_numeric.js")
    _qjs_build_aot_standalone_exe(
        aot-exe-array-splice aot_vm_array_splice "-m"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_array_splice.js")
    if(TARGET interpreter-test-coroutine_segments)
        _qjs_build_aot_standalone_exe(
            aot-exe-coroutine-segments aot_vm_coro "-m"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_vm_coroutine_native_segments.js")
    endif()
    if(QJS_HYBRID_GC
       AND QJS_BACKPORT_CONTEXT_OOM
       AND NOT QJS_BACKPORT_NATIVE_MODULES)
        set(_aot_std_prelude "${_qjs_aot_gen_dir}/aot_std_global.mjs")
        file(WRITE "${_aot_std_prelude}" "import * as std from 'qjs:std'; globalThis.std = std;
")
        _qjs_build_aot_standalone_exe(
            aot-exe-hybrid-gc aot_hybrid_gc "" "${_aot_std_prelude}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_hybrid_gc_ab.js")
    endif()
    if(QJS_BACKPORT_CONTEXT_OOM)
        _qjs_build_aot_standalone_exe(
            aot-exe-keyed-async-fastpaths aot_keyed_async ""
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_keyed_async_fastpaths.js")
    endif()
    if(UNIX AND EXISTS "${QJS_UPSTREAM_DIR}/tests/test_std.js")
        _qjs_build_aot_standalone_exe(aot-exe-upstream-std aot_upstream_std "-m"
                                      "${QJS_UPSTREAM_DIR}/tests/test_std.js")
    endif()

    # 5. Upstream QuickJS 121/122 test suite, VM JS suites & Official Test262 across TVM+AOT & TJIT+AOT
    foreach(_amode IN LISTS _aot_modes)
        set(_apfx "aot-${_amode}")
        if(_amode STREQUAL "tjit")
            set(_aenv "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=1")
        else()
            set(_aenv "QJS_BASELINE_JIT=0")
        endif()

        if(TARGET aot-run-test262)
            add_test(NAME ${_apfx}-upstream-language COMMAND aot-run-test262 -c tests.conf -f
                                                             tests/test_language.js)
            add_test(NAME ${_apfx}-upstream-builtins COMMAND aot-run-test262 -c tests.conf -f
                                                             tests/test_builtin.js)
            set_tests_properties(
                ${_apfx}-upstream-language ${_apfx}-upstream-builtins
                PROPERTIES WORKING_DIRECTORY
                           "${QJS_UPSTREAM_DIR}"
                           ENVIRONMENT
                           "${_aenv};TALARIA_REQUIRE_HITS=1"
                           LABELS
                           "talaria-aot"
                           TIMEOUT
                           240)
            if(UNIX AND DEFINED qjs_upstream_tests_conf_file)
                add_test(
                    NAME ${_apfx}-upstream-tests-suite
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                        --max-nofile 256 --stream both --expect-regex "Result: 0/121 errors" --
                        ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:aot-run-test262>" -t 1 -c
                        "${qjs_upstream_tests_conf_file}")
                set_tests_properties(
                    ${_apfx}-upstream-tests-suite
                    PROPERTIES WORKING_DIRECTORY
                               "${QJS_UPSTREAM_DIR}"
                               ENVIRONMENT
                               "${_aenv};TALARIA_REQUIRE_HITS=1"
                               RESOURCE_LOCK
                               upstream_worktree
                               LABELS
                               "talaria-aot"
                               TIMEOUT
                               300)
                if(TARGET aot-exe-upstream-std)
                    add_test(
                        NAME ${_apfx}-upstream-test-std
                        COMMAND
                            "${Python3_EXECUTABLE}" -B
                            "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                            --max-nofile 256 --stream both --expect-regex "^$" --max-retries 2
                            --retry-on-regex "second pipe handler was not called" --
                            ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:aot-exe-upstream-std>")
                    set_tests_properties(
                        ${_apfx}-upstream-test-std
                        PROPERTIES WORKING_DIRECTORY
                                   "${QJS_UPSTREAM_DIR}"
                                   ENVIRONMENT
                                   "${_aenv};TALARIA_REQUIRE_HITS=1"
                                   RESOURCE_LOCK
                                   upstream_worktree
                                   RUN_SERIAL
                                   TRUE
                                   LABELS
                                   "talaria-aot"
                                   TIMEOUT
                                   180)
                endif()
            elseif(WIN32)
                add_test(
                    NAME ${_apfx}-upstream-tests-suite
                    COMMAND
                        "${Python3_EXECUTABLE}" -B
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                        --stream both --expect-regex "Result: 0/122 errors" --
                        ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:aot-run-test262>" -t 1 -c
                        tests.conf)
                set_tests_properties(
                    ${_apfx}-upstream-tests-suite
                    PROPERTIES WORKING_DIRECTORY
                               "${QJS_UPSTREAM_DIR}"
                               ENVIRONMENT
                               "${_aenv};TALARIA_REQUIRE_HITS=1"
                               RESOURCE_LOCK
                               upstream_worktree
                               LABELS
                               "talaria-aot"
                               TIMEOUT
                               300)
            endif()

            if(EXISTS "${QJS_UPSTREAM_DIR}/test262/test/language")
                add_test(NAME ${_apfx}-test262-fast COMMAND aot-run-test262 -m -c test262.conf -x
                                                            test262-fast.conf -a)
                set_tests_properties(
                    ${_apfx}-test262-fast
                    PROPERTIES WORKING_DIRECTORY
                               "${QJS_UPSTREAM_DIR}"
                               ENVIRONMENT
                               "${_aenv};TALARIA_REQUIRE_HITS=1"
                               LABELS
                               "talaria-aot;test262"
                               TIMEOUT
                               900)
            endif()
        endif()

        add_test(NAME ${_apfx}-semantics COMMAND aot-exe-semantics)
        add_test(NAME ${_apfx}-p0-p2-opt COMMAND aot-exe-p0-p2-opt)
        add_test(NAME ${_apfx}-bigint COMMAND aot-exe-bigint)
        add_test(NAME ${_apfx}-string-key-numeric COMMAND aot-exe-string-key-numeric)
        add_test(NAME ${_apfx}-array-splice COMMAND aot-exe-array-splice)
        set_tests_properties(
            ${_apfx}-semantics ${_apfx}-bigint ${_apfx}-string-key-numeric ${_apfx}-array-splice
            PROPERTIES ENVIRONMENT "${_aenv}" LABELS "talaria-aot" TIMEOUT 240)
        set_tests_properties(
            ${_apfx}-p0-p2-opt PROPERTIES ENVIRONMENT "${_aenv};TALARIA_REQUIRE_HITS=1" LABELS
                                          "talaria-aot" TIMEOUT 240)

        if(TARGET aot-exe-coroutine-segments)
            add_test(NAME ${_apfx}-coroutine-segments COMMAND aot-exe-coroutine-segments)
            set_tests_properties(${_apfx}-coroutine-segments
                                 PROPERTIES ENVIRONMENT "${_aenv}" LABELS "talaria-aot" TIMEOUT 180)
        endif()
        if(TARGET aot-exe-hybrid-gc)
            add_test(NAME ${_apfx}-hybrid-gc COMMAND aot-exe-hybrid-gc)
            set_tests_properties(
                ${_apfx}-hybrid-gc
                PROPERTIES ENVIRONMENT
                           "${_aenv};TALARIA_REQUIRE_HITS=1"
                           PASS_REGULAR_EXPRESSION
                           "HYBRID_GC_AB_TORTURE_OK"
                           LABELS
                           "talaria-aot"
                           TIMEOUT
                           240)
        endif()
        if(TARGET aot-exe-keyed-async-fastpaths)
            add_test(NAME ${_apfx}-keyed-async-fastpaths COMMAND aot-exe-keyed-async-fastpaths)
            set_tests_properties(
                ${_apfx}-keyed-async-fastpaths
                PROPERTIES ENVIRONMENT
                           "${_aenv}"
                           PASS_REGULAR_EXPRESSION
                           "KEYED_ASYNC_FASTPATHS_OK"
                           LABELS
                           "talaria-aot"
                           TIMEOUT
                           180)
        endif()
    endforeach()

    # 6. All 8 Production Stability Suites built with qjsc --aot Zero-Frame C kernels
    set(_aot_stab_c_args)
    set(_aot_stab_deps)
    foreach(entry IN LISTS qjs_stability_targets)
        string(REPLACE ":" ";" parts "${entry}")
        list(GET parts 1 st_src)
        list(APPEND _aot_stab_c_args --c-source "${CMAKE_CURRENT_SOURCE_DIR}/${st_src}")
        list(APPEND _aot_stab_deps "${CMAKE_CURRENT_SOURCE_DIR}/${st_src}")
    endforeach()
    set(_aot_stab_bundle "${_qjs_aot_gen_dir}/aot_stability_bundle.c")
    add_custom_command(
        OUTPUT "${_aot_stab_bundle}"
        COMMAND
            "${Python3_EXECUTABLE}" -B "${_qjs_aot_gen_py}" --qjsc "$<TARGET_FILE:qjsc>" --output
            "${_aot_stab_bundle}" ${_aot_stab_c_args} --stress-admission --emulator
            "${_qjs_aot_emu_joined}"
        DEPENDS qjsc "${_qjs_aot_gen_py}" ${_aot_stab_deps}
        VERBATIM)
    set_source_files_properties("${_aot_stab_bundle}" PROPERTIES GENERATED TRUE)

    foreach(entry IN LISTS qjs_stability_targets)
        string(REPLACE ":" ";" parts "${entry}")
        list(GET parts 0 st_name)
        list(GET parts 1 st_src)
        list(GET parts 2 st_regex)
        set(_aot_st_tgt "aot-${st_name}")
        add_executable("${_aot_st_tgt}" "${st_src}" "${_aot_stab_bundle}")
        target_compile_features("${_aot_st_tgt}" PRIVATE c_std_11)
        _qjs_apply_aot_shim("${_aot_st_tgt}")
        target_link_libraries("${_aot_st_tgt}" PRIVATE quickjs-turbo::qjs)
        if(st_src MATCHES "^tests/common/fuzzing/")
            target_compile_definitions("${_aot_st_tgt}" PRIVATE QJS_FUZZ_STANDALONE=1)
        endif()
        if(st_name STREQUAL "stability-mt-runtime" AND UNIX)
            find_package(Threads REQUIRED)
            target_link_libraries("${_aot_st_tgt}" PRIVATE Threads::Threads)
        endif()

        foreach(_amode IN LISTS _aot_modes)
            set(_aot_st_test "aot-${_amode}-${st_name}")
            add_test(
                NAME "${_aot_st_test}"
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/stability/run_stability_test.py"
                    --expect-regex "${st_regex}" -- ${CMAKE_CROSSCOMPILING_EMULATOR}
                    "$<TARGET_FILE:${_aot_st_tgt}>")
            if(_amode STREQUAL "tjit")
                set(_st_aenv "QJS_BASELINE_JIT=1;QJS_BASELINE_JIT_THRESHOLD=1")
            else()
                set(_st_aenv "QJS_BASELINE_JIT=0")
            endif()
            if(NOT st_name MATCHES "^stability-fuzz-(bytecode-read|regexp-json)$")
                list(APPEND _st_aenv "TALARIA_REQUIRE_HITS=1")
            endif()
            if(QJS_ENABLE_ASAN AND st_name STREQUAL "stability-oom-sweep")
                list(APPEND _st_aenv "QJS_DISABLE_NATIVE_OWN_BYTECODE=1")
            endif()
            set_tests_properties("${_aot_st_test}" PROPERTIES ENVIRONMENT "${_st_aenv}" LABELS
                                                              "talaria-aot" TIMEOUT 240)
        endforeach()
    endforeach()

    # Propagate ASan fake-stack & shared-lib runtime search paths to all talaria-aot CTests
    get_directory_property(_all_dir_tests TESTS)
    foreach(_dt IN LISTS _all_dir_tests)
        get_test_property("${_dt}" LABELS _dt_labels)
        if(_dt_labels MATCHES "(^|;)talaria-aot(;|$)")
            if(QJS_ENABLE_ASAN AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
                set_property(
                    TEST "${_dt}"
                    APPEND
                    PROPERTY
                        ENVIRONMENT_MODIFICATION
                        "ASAN_OPTIONS=string_prepend:detect_stack_use_after_return=0:allocator_may_return_null=1:"
                )
            endif()
            if(WIN32
               AND QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY"
               AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
                set_property(
                    TEST "${_dt}"
                    APPEND
                    PROPERTY ENVIRONMENT_MODIFICATION
                             "PATH=path_list_prepend:$<TARGET_FILE_DIR:qjs>")
            endif()
        endif()
    endforeach()
endif()
