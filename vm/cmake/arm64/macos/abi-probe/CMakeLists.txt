cmake_minimum_required(VERSION 3.20)
project(qjs_arm64_abi LANGUAGES C)

if(QJS_PROBE_INPUTS)
    include("${QJS_PROBE_INPUTS}")
endif()

add_library(qjs-core OBJECT abi.c)
target_compile_options(qjs-core PRIVATE ${QJS_PROBE_OPTIONS})
target_compile_definitions(qjs-core PRIVATE ${QJS_PROBE_DEFINITIONS})
add_library(qjs-lib STATIC abi.c)
target_compile_options(qjs-lib PRIVATE ${QJS_PROBE_OPTIONS})
target_compile_definitions(qjs-lib PRIVATE ${QJS_PROBE_DEFINITIONS})
# Some Clang options (e.g. -fno-signed-zeros) have no predefined macro.
file(
    GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/compile-options.txt"
    CONTENT "$<TARGET_PROPERTY:COMPILE_OPTIONS>"
    CONDITION $<COMPILE_LANGUAGE:C> TARGET qjs-core)
file(
    GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/compile-options-static.txt"
    CONTENT "$<TARGET_PROPERTY:COMPILE_OPTIONS>"
    CONDITION $<COMPILE_LANGUAGE:C> TARGET qjs-lib)
