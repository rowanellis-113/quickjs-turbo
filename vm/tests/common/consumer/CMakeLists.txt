cmake_minimum_required(VERSION 3.20)
project(frame_installed_consumer C)
find_package(qjs 0.18 CONFIG REQUIRED)
find_package(quickjs-turbo 0.18 CONFIG REQUIRED)
enable_testing()
add_executable(interpreter-installed-consumer main.c)
target_link_libraries(interpreter-installed-consumer PRIVATE quickjs-turbo::qjs)
add_test(NAME installed-public-api COMMAND interpreter-installed-consumer)
option(QJS_CONSUMER_TEST_SHARED
       "Verify static SDK links into a PIC shared library loaded via dlopen()" OFF)
if(QJS_CONSUMER_TEST_SHARED
   AND UNIX
   AND NOT APPLE
   AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    add_library(interpreter-installed-consumer-shared SHARED shared_plugin.c)
    target_link_libraries(interpreter-installed-consumer-shared PRIVATE quickjs-turbo::qjs)
    target_link_options(interpreter-installed-consumer-shared PRIVATE "-Wl,--exclude-libs,ALL")
    add_executable(interpreter-installed-consumer-dlopen dlopen_host.c)
    target_link_libraries(interpreter-installed-consumer-dlopen PRIVATE ${CMAKE_DL_LIBS})
    add_test(NAME installed-shared-dlopen
             COMMAND interpreter-installed-consumer-dlopen
                     $<TARGET_FILE:interpreter-installed-consumer-shared>)
endif()
include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
    enable_language(CXX)
    add_executable(interpreter-installed-consumer-cxx cxx_consumer.cc)
    set_target_properties(
        interpreter-installed-consumer-cxx
        PROPERTIES CXX_STANDARD 11
                   CXX_STANDARD_REQUIRED ON
                   CXX_EXTENSIONS OFF)
    target_link_libraries(interpreter-installed-consumer-cxx PRIVATE qjs)
    add_test(NAME installed-public-api-cxx11 COMMAND interpreter-installed-consumer-cxx)
    if(TARGET quickjs-turbo::qjs-cdp-core)
        add_executable(interpreter-installed-consumer-cdp-core cdp_core_consumer.cc)
        set_target_properties(
            interpreter-installed-consumer-cdp-core
            PROPERTIES CXX_STANDARD 11
                       CXX_STANDARD_REQUIRED ON
                       CXX_EXTENSIONS OFF)
        target_link_libraries(interpreter-installed-consumer-cdp-core
                              PRIVATE quickjs-turbo::qjs-cdp-core)
        add_test(NAME installed-cdp-core-cxx11 COMMAND interpreter-installed-consumer-cdp-core)
    endif()
    if(TARGET quickjs-turbo::qjs-cdp)
        add_executable(interpreter-installed-consumer-cdp cdp_consumer.cc)
        set_target_properties(
            interpreter-installed-consumer-cdp
            PROPERTIES CXX_STANDARD 11
                       CXX_STANDARD_REQUIRED ON
                       CXX_EXTENSIONS OFF)
        target_link_libraries(interpreter-installed-consumer-cdp PRIVATE quickjs-turbo::qjs-cdp)
        add_test(NAME installed-cdp-cxx11 COMMAND interpreter-installed-consumer-cdp)
    endif()
endif()
if(FRAME_NATIVE_TEST_SOURCE)
    if(FRAME_NATIVE_UNWIND_FILE)
        set(consumer_unwind_src "${FRAME_NATIVE_UNWIND_FILE}")
    else()
        set(consumer_unwind_src "${FRAME_NATIVE_TEST_SOURCE}/tests/common/native_promise_oom.c")
    endif()
    add_executable(interpreter-installed-unwind "${consumer_unwind_src}")
    target_include_directories(
        interpreter-installed-unwind PRIVATE "${FRAME_NATIVE_TEST_SOURCE}"
                                             "${FRAME_NATIVE_TEST_SOURCE}/tests/common")
    target_link_libraries(interpreter-installed-unwind PRIVATE qjs)
    add_test(NAME installed-native-unwind COMMAND interpreter-installed-unwind)
endif()
