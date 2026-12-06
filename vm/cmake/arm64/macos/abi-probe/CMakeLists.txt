cmake_minimum_required(VERSION 3.20)
project(qjs_arm64_abi LANGUAGES C)

if(QJS_PROBE_INPUTS)
    include("${QJS_PROBE_INPUTS}")
endif()

add_library(qjs-core OBJECT abi.c)
if(QJS_PROBE_INCLUDES)
    target_include_directories(qjs-core PRIVATE ${QJS_PROBE_INCLUDES})
endif()
if(QJS_PROBE_SYSTEM_INCLUDES)
    target_include_directories(qjs-core SYSTEM PRIVATE ${QJS_PROBE_SYSTEM_INCLUDES})
endif()
target_compile_options(qjs-core PRIVATE ${QJS_PROBE_OPTIONS})
target_compile_definitions(qjs-core PRIVATE ${QJS_PROBE_DEFINITIONS})
# Some Clang options (e.g. -fno-signed-zeros) have no predefined macro.
file(
    GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/compile-options.txt"
    CONTENT "$<TARGET_PROPERTY:qjs-core,COMPILE_OPTIONS>" TARGET qjs-core)
