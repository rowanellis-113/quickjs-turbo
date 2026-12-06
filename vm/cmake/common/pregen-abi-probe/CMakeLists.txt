cmake_minimum_required(VERSION 3.20)
project(qjs_pregen_abi LANGUAGES C)

if(QJS_PROBE_INPUTS)
    include("${QJS_PROBE_INPUTS}")
endif()

add_library(qjs-core OBJECT ndebug_probe.c)
if(QJS_PROBE_INCLUDES)
    target_include_directories(qjs-core PRIVATE ${QJS_PROBE_INCLUDES})
endif()
if(QJS_PROBE_SYSTEM_INCLUDES)
    target_include_directories(qjs-core SYSTEM PRIVATE ${QJS_PROBE_SYSTEM_INCLUDES})
endif()
target_compile_options(qjs-core PRIVATE ${QJS_PROBE_OPTIONS})
target_compile_definitions(
    qjs-core PRIVATE ${QJS_PROBE_DEFINITIONS}
                     "QJS_PREGEN_EXPECT_DEBUG_BUILD=${QJS_PREGEN_EXPECT_DEBUG_BUILD}")
