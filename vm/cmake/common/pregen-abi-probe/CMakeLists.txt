cmake_minimum_required(VERSION 3.20)
project(qjs_pregen_abi LANGUAGES C)

add_library(qjs-core OBJECT ndebug_probe.c)
target_compile_options(qjs-core PRIVATE ${QJS_PROBE_OPTIONS})
target_compile_definitions(
    qjs-core PRIVATE ${QJS_PROBE_DEFINITIONS}
                     "QJS_PREGEN_EXPECT_DEBUG_BUILD=${QJS_PREGEN_EXPECT_DEBUG_BUILD}")
