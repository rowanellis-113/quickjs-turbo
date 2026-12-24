cmake_minimum_required(VERSION 3.10)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" QJS_TURBO_VERSION_RAW)
string(STRIP "${QJS_TURBO_VERSION_RAW}" QJS_TURBO_VERSION_RAW)
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" QJS_TURBO_CMAKE_VERSION "${QJS_TURBO_VERSION_RAW}")
if(NOT QJS_TURBO_CMAKE_VERSION)
    message(FATAL_ERROR "Invalid vm/VERSION '${QJS_TURBO_VERSION_RAW}': expected X.Y.Z-turbo.N")
endif()

project(
    quickjs
    VERSION ${QJS_TURBO_CMAKE_VERSION}
    LANGUAGES C)

if(NOT DEFINED QJS_UPSTREAM_DIR)
    get_filename_component(QJS_UPSTREAM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
else()
    get_filename_component(QJS_UPSTREAM_DIR "${QJS_UPSTREAM_DIR}" ABSOLUTE)
endif()

include(CheckCCompilerFlag)
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_C_STANDARD 11)

macro(xoption OPTION_NAME OPTION_TEXT OPTION_DEFAULT)
    option(${OPTION_NAME} ${OPTION_TEXT} ${OPTION_DEFAULT})
    if(DEFINED ENV{${OPTION_NAME}})
        # Allow setting the option through an environment variable.
        set(${OPTION_NAME} $ENV{${OPTION_NAME}})
    endif()
    if(${OPTION_NAME})
        add_definitions(-D${OPTION_NAME})
    endif()
    message(STATUS "  ${OPTION_NAME}: ${${OPTION_NAME}}")
endmacro()

# note: QJS_ENABLE_TSAN is currently incompatible with the other sanitizers but we
# don't explicitly check for that because who knows what the future will bring?
# QJS_ENABLE_MSAN only works with clang at the time of writing; also not checked
# for the same reason
xoption(BUILD_SHARED_LIBS "Build a shared library" OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR OR QJS_PARENT_IS_TOP_LEVEL)
    set(qjs_default_top_level ON)
else()
    set(qjs_default_top_level OFF)
endif()
if(qjs_default_top_level
   AND NOT IOS
   AND NOT CMAKE_SYSTEM_NAME MATCHES "^(iOS|tvOS|watchOS|visionOS)$")
    set(qjs_default_build_cli ON)
else()
    set(qjs_default_build_cli OFF)
endif()
xoption(QJS_ENABLE_INSTALL "Enable quickjs installation" ${qjs_default_top_level})
xoption(QJS_BUILD_WERROR "Build with -Werror" OFF)
xoption(QJS_BUILD_EXAMPLES "Build examples" OFF)
xoption(QJS_BUILD_CLI "Build CLI and standalone tool executables" ${qjs_default_build_cli})
xoption(QJS_ENABLE_TALARIA_AOT
        "Embed self-hosted Talaria Zero-Frame AOT compiler (--aot) into qjsc" ON)
xoption(QJS_BUILD_CLI_STATIC "Build a static qjs executable" OFF)
xoption(QJS_BUILD_CLI_WITH_MIMALLOC "Build the qjs executable with mimalloc" OFF)
xoption(QJS_BUILD_CLI_WITH_STATIC_MIMALLOC
        "Build the qjs executable with mimalloc (statically linked)" OFF)
xoption(QJS_DISABLE_PARSER "Disable JS source code parser" OFF)
xoption(QJS_ENABLE_ASAN "Enable AddressSanitizer (ASan)" OFF)
xoption(QJS_ENABLE_MSAN "Enable MemorySanitizer (MSan)" OFF)
xoption(QJS_ENABLE_TSAN "Enable ThreadSanitizer (TSan)" OFF)
xoption(QJS_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer (UBSan)" OFF)
xoption(QJS_ENABLE_GC_STRESS "Force a full GC before every allocation (GC stress test)" OFF)
xoption(
    QJS_SANITIZE_NATIVE_VM
    "Allow ASan/UBSan hybrid instrumentation on qualified native VM backends (LINUX_X86_64, LINUX_AARCH64, MACOS_ARM64, MACOS_X86_64, ANDROID_ARM64, ANDROID_X86_64 UBSan-trap)"
    OFF)
xoption(QJS_ASAN_POISON_ARENA
        "Enable JSArena small-block pooling with manual ASan poisoning under QJS_ENABLE_ASAN" OFF)
xoption(QJS_SANITIZER_ALLOW_NATIVE
        "Allow native interpreter backend, Hybrid GC and Baseline JIT under ASan/UBSan" OFF)
if(QJS_ENABLE_GC_STRESS)
    add_compile_definitions(FORCE_GC_AT_MALLOC)
endif()

get_directory_property(qjs_dir_compile_defs COMPILE_DEFINITIONS)
get_directory_property(qjs_parent_dir PARENT_DIRECTORY)
set(qjs_parent_compile_defs "")
if(qjs_parent_dir)
    get_directory_property(qjs_parent_compile_defs DIRECTORY "${qjs_parent_dir}"
                                                             COMPILE_DEFINITIONS)
endif()
set(_qjs_gc_stress_active FALSE)
if(QJS_ENABLE_GC_STRESS
   OR "${qjs_dir_compile_defs};${qjs_parent_compile_defs}" MATCHES "(^|;)FORCE_GC_AT_MALLOC(=|;|$)"
   OR "${CMAKE_C_FLAGS}" MATCHES "(^|[ \t])-DFORCE_GC_AT_MALLOC([= \t]|$)")
    set(_qjs_gc_stress_active TRUE)
endif()
if(QJS_SANITIZE_NATIVE_VM
   AND (_qjs_gc_stress_active
        OR QJS_ENABLE_MSAN
        OR QJS_ENABLE_TSAN))
    message(
        FATAL_ERROR
            "QJS_SANITIZE_NATIVE_VM only supports ASan and/or UBSan (not MSan, TSan, or GC stress)")
endif()
if(QJS_ASAN_POISON_ARENA)
    if(NOT QJS_ENABLE_ASAN)
        message(FATAL_ERROR "QJS_ASAN_POISON_ARENA requires QJS_ENABLE_ASAN=ON")
    endif()
    if(_qjs_gc_stress_active)
        message(
            FATAL_ERROR
                "QJS_ASAN_POISON_ARENA cannot be combined with QJS_ENABLE_GC_STRESS / FORCE_GC_AT_MALLOC"
        )
    endif()
endif()
set(_qjs_jit_requested "AUTO")
if(DEFINED QJS_BASELINE_JIT AND NOT "${QJS_BASELINE_JIT}" STREQUAL "")
    string(TOUPPER "${QJS_BASELINE_JIT}" _qjs_jit_raw)
    if(_qjs_jit_raw STREQUAL "AUTO")
        set(_qjs_jit_requested "AUTO")
    elseif(_qjs_jit_raw MATCHES "^(ON|TRUE|1|YES)$")
        set(_qjs_jit_requested "ON")
    elseif(_qjs_jit_raw MATCHES "^(OFF|FALSE|0|NO)$")
        set(_qjs_jit_requested "OFF")
    else()
        message(FATAL_ERROR "QJS_BASELINE_JIT must be AUTO, ON, or OFF (got '${QJS_BASELINE_JIT}')")
    endif()
endif()
set(_qjs_wjit_requested "AUTO")
if(DEFINED QJS_WASM_JIT AND NOT "${QJS_WASM_JIT}" STREQUAL "")
    string(TOUPPER "${QJS_WASM_JIT}" _qjs_wjit_raw)
    if(_qjs_wjit_raw STREQUAL "AUTO")
        set(_qjs_wjit_requested "AUTO")
    elseif(_qjs_wjit_raw MATCHES "^(ON|TRUE|1|YES)$")
        set(_qjs_wjit_requested "ON")
    elseif(_qjs_wjit_raw MATCHES "^(OFF|FALSE|0|NO)$")
        set(_qjs_wjit_requested "OFF")
    else()
        message(FATAL_ERROR "QJS_WASM_JIT must be AUTO, ON, or OFF (got '${QJS_WASM_JIT}')")
    endif()
endif()
set(_qjs_san_native_ok FALSE)
if((QJS_SANITIZE_NATIVE_VM
    OR _qjs_jit_requested STREQUAL "ON"
    OR QJS_SANITIZER_ALLOW_NATIVE)
   AND NOT _qjs_gc_stress_active
   AND NOT QJS_ENABLE_MSAN
   AND NOT QJS_ENABLE_TSAN)
    set(_qjs_san_native_ok TRUE)
endif()
set(_qjs_wasm_ubsan_trap_only FALSE)
if(QJS_ENABLE_UBSAN
   AND NOT QJS_ENABLE_ASAN
   AND NOT QJS_ENABLE_MSAN
   AND NOT QJS_ENABLE_TSAN
   AND NOT _qjs_gc_stress_active
   AND (EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "WASI"))
    set(_qjs_wasm_ubsan_trap_only TRUE)
endif()
if(_qjs_gc_stress_active
   OR QJS_ENABLE_MSAN
   OR QJS_ENABLE_TSAN
   OR ((QJS_ENABLE_ASAN OR QJS_ENABLE_UBSAN)
       AND NOT _qjs_san_native_ok
       AND NOT _qjs_wasm_ubsan_trap_only))
    if(DEFINED QJS_FRAME_BACKEND AND NOT QJS_FRAME_BACKEND STREQUAL "PORTABLE")
        message(STATUS "Sanitizer or GC stress active; forcing PORTABLE backend")
    endif()
    set(QJS_FRAME_BACKEND
        "PORTABLE"
        CACHE STRING "Selected Turbo VM execution backend" FORCE)
endif()

include(cmake/QuickJSUpstreamPin.cmake)
include(cmake/common/Backports.cmake)
if(QJS_ASAN_POISON_ARENA AND NOT QJS_HYBRID_GC)
    message(FATAL_ERROR "QJS_ASAN_POISON_ARENA requires QJS_HYBRID_GC=ON")
endif()

# Used to properly define JS_LIBC_EXTERN.
add_compile_definitions(QUICKJS_NG_BUILD)

# MINGW doesn't exist in older cmake versions, newer versions don't know
# about CMAKE_COMPILER_IS_MINGW, and there is no unique CMAKE_C_COMPILER_ID
# for mingw-based compilers...
if(MINGW)
    # do nothing
elseif(CMAKE_C_COMPILER MATCHES "mingw")
    set(MINGW TRUE)
else()
    set(MINGW FALSE)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "tvOS")
    set(TVOS TRUE)
else()
    set(TVOS FALSE)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "watchOS")
    set(WATCHOS TRUE)
else()
    set(WATCHOS FALSE)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "SunOS")
    set(SUNOS TRUE)
else()
    set(SUNOS FALSE)
endif()

if(NOT CMAKE_BUILD_TYPE)
    message(STATUS "No build type selected, default to Release")
    set(CMAKE_BUILD_TYPE "Release")
endif()

if(QJS_USE_PREGEN_ASM
   AND NOT QJS_FRAME_BACKEND STREQUAL "PORTABLE"
   AND NOT QJS_FRAME_BACKEND STREQUAL "AUTO"
   AND NOT
       (QJS_FRAME_BACKEND STREQUAL "WASM32_TURBO"
        AND DEFINED QJS_WASM_TAILCALL
        AND NOT QJS_WASM_TAILCALL)
   AND (QJS_ENABLE_ASAN
        OR QJS_ENABLE_UBSAN
        OR QJS_ENABLE_TSAN
        OR QJS_ENABLE_MSAN
        OR QJS_ASAN_POISON_ARENA
       ))
    message(
        FATAL_ERROR
            "QJS_USE_PREGEN_ASM=ON cannot be combined with sanitized native VM builds (disable QJS_USE_PREGEN_ASM so native VM sources are generated with sanitizer instrumentation)"
    )
endif()

include(cmake/common/InterpreterOptions.cmake)
set(_qjs_jit_supported_backend FALSE)
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64"
   OR ((QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64" OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL
                                                               "MACOS_ARM64") AND CMAKE_SYSTEM_NAME
                                                                                  STREQUAL "Darwin"
      ))
    set(_qjs_jit_supported_backend TRUE)
endif()
set(_qjs_jit_tvm_active FALSE)
if(QJS_ENABLE_INTERP_FRAME
   AND QJS_ENABLE_TURBO_CORE_OVERLAY
   AND QJS_PROPERTY_IC
   AND QJS_HYBRID_GC
   AND QJS_TURBO_COROUTINE_SEGMENTS
   AND QJS_REALM_ISOLATION)
    set(_qjs_jit_tvm_active TRUE)
endif()
set(QJS_BASELINE_JIT_EFFECTIVE OFF)
if(_qjs_jit_requested STREQUAL "OFF")
    message(STATUS "QuickJS Baseline JIT (TJIT+RJIT): OFF (explicitly disabled)")
elseif(_qjs_jit_supported_backend AND _qjs_jit_tvm_active)
    set(QJS_BASELINE_JIT_EFFECTIVE ON)
    add_compile_definitions(QJS_BASELINE_JIT)
    message(
        STATUS
            "QuickJS Baseline JIT (TJIT+RJIT): ON (following TVM backend ${QJS_FRAME_BACKEND_EFFECTIVE}; requested ${_qjs_jit_requested})"
    )
else()
    if(_qjs_jit_requested STREQUAL "ON")
        if(NOT _qjs_jit_tvm_active)
            message(
                WARNING
                    "QJS_BASELINE_JIT=ON requested, but required native TVM features are not all active (effective backend=${QJS_FRAME_BACKEND_EFFECTIVE}, core_overlay=${QJS_ENABLE_TURBO_CORE_OVERLAY}, property_ic=${QJS_PROPERTY_IC}, hybrid_gc=${QJS_HYBRID_GC}, coro_segments=${QJS_TURBO_COROUTINE_SEGMENTS}); TJIT+RJIT follows TVM and is disabled for this build."
            )
        else()
            message(
                WARNING
                    "QJS_BASELINE_JIT=ON requested, but target backend '${QJS_FRAME_BACKEND_EFFECTIVE}' (system=${CMAKE_SYSTEM_NAME}) does not support native TJIT+RJIT (supported TVM backends: LINUX_X86_64, LINUX_AARCH64, ANDROID_ARM64, ANDROID_X86_64, WIN_X86_64, MACOS_X86_64/MACOS_ARM64 on Darwin); Baseline JIT is disabled for this build."
            )
        endif()
    else()
        message(
            STATUS
                "QuickJS Baseline JIT (TJIT+RJIT): OFF (unsupported or TVM inactive on backend=${QJS_FRAME_BACKEND_EFFECTIVE})"
        )
    endif()
endif()

set(_qjs_is_wasm32_target FALSE)
if((CMAKE_SYSTEM_NAME STREQUAL "WASI"
    OR EMSCRIPTEN
    OR CMAKE_SYSTEM_PROCESSOR MATCHES "^wasm32$")
   AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_qjs_is_wasm32_target TRUE)
endif()
set(_qjs_wjit_eligible FALSE)
if(_qjs_is_wasm32_target AND QJS_ENABLE_TURBO_CORE_OVERLAY)
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WASM32_TURBO")
        set(_qjs_wjit_eligible TRUE)
    elseif(
        QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "PORTABLE"
        AND NOT BUILD_SHARED_LIBS
        AND NOT QJS_ENABLE_ASAN
        AND NOT QJS_ENABLE_GC_STRESS)
        find_package(Python3 3.10 QUIET COMPONENTS Interpreter)
        if(Python3_FOUND)
            set(_qjs_wjit_eligible TRUE)
        endif()
    endif()
endif()
set(QJS_WASM_JIT_EFFECTIVE OFF)
if(_qjs_wjit_requested STREQUAL "OFF")
    message(STATUS "QuickJS WASM-JIT (WJIT): OFF (explicitly disabled)")
elseif(_qjs_wjit_eligible)
    set(QJS_WASM_JIT_EFFECTIVE ON)
    message(
        STATUS
            "QuickJS WASM-JIT (WJIT): ON (adaptive L1+L2 on ${QJS_FRAME_BACKEND_EFFECTIVE}; requested ${_qjs_wjit_requested})"
    )
else()
    if(_qjs_wjit_requested STREQUAL "ON")
        message(
            WARNING
                "QJS_WASM_JIT=ON requested, but target is not an eligible 32-bit WebAssembly build (system=${CMAKE_SYSTEM_NAME}, processor=${CMAKE_SYSTEM_PROCESSOR}, backend=${QJS_FRAME_BACKEND_EFFECTIVE}, core_overlay=${QJS_ENABLE_TURBO_CORE_OVERLAY}); WASM-JIT is disabled for this build."
        )
    endif()
endif()

if(QJS_USE_PREGEN_ASM
   AND QJS_ENABLE_INTERP_FRAME
   AND (QJS_ENABLE_ASAN
        OR QJS_ENABLE_UBSAN
        OR QJS_ENABLE_TSAN
        OR QJS_ENABLE_MSAN
        OR QJS_ASAN_POISON_ARENA
       ))
    message(
        FATAL_ERROR
            "QJS_USE_PREGEN_ASM=ON cannot be combined with sanitized native VM builds (disable QJS_USE_PREGEN_ASM so native VM sources are generated with sanitizer instrumentation)"
    )
endif()

message(STATUS "Building in ${CMAKE_BUILD_TYPE} mode")
message(
    STATUS "Building with ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION} on ${CMAKE_SYSTEM}")

macro(xcheck_add_c_compiler_flag FLAG)
    string(REPLACE "-" "" FLAG_NO_HYPHEN ${FLAG})
    string(MAKE_C_IDENTIFIER "${FLAG_NO_HYPHEN}" FLAG_NO_HYPHEN)
    check_c_compiler_flag(${FLAG} COMPILER_SUPPORTS_${FLAG_NO_HYPHEN})
    if(COMPILER_SUPPORTS_${FLAG_NO_HYPHEN})
        add_compile_options("$<$<COMPILE_LANGUAGE:C>:${FLAG}>")
    endif()
endmacro()

xcheck_add_c_compiler_flag(-Wall)
if(NOT MSVC
   AND NOT IOS
   AND NOT TVOS
   AND NOT WATCHOS)
    if(QJS_BUILD_WERROR)
        xcheck_add_c_compiler_flag(-Werror)
    endif()
    xcheck_add_c_compiler_flag(-Wextra)
endif()
xcheck_add_c_compiler_flag(-Wformat=2)
xcheck_add_c_compiler_flag(-Wno-implicit-fallthrough)
xcheck_add_c_compiler_flag(-Wno-sign-compare)
xcheck_add_c_compiler_flag(-Wno-missing-field-initializers)
xcheck_add_c_compiler_flag(-Wno-unused-parameter)
xcheck_add_c_compiler_flag(-Wno-unused-but-set-variable)
xcheck_add_c_compiler_flag(-Wno-unused-result)
xcheck_add_c_compiler_flag(-Wno-stringop-truncation)
xcheck_add_c_compiler_flag(-Wno-array-bounds)
if(NOT SUNOS)
    xcheck_add_c_compiler_flag(-funsigned-char)
endif()

# Clang on Windows without MSVC command line fails because the codebase uses
# functions like strcpy over strcpy_s
if(CMAKE_C_COMPILER_ID STREQUAL "Clang"
   AND WIN32
   AND NOT MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    add_compile_definitions(_CRT_NONSTDC_NO_DEPRECATE)
endif()

# ClangCL is command line compatible with MSVC, so 'MSVC' is set.
if(MSVC)
    xcheck_add_c_compiler_flag(-Wno-unsafe-buffer-usage)
    xcheck_add_c_compiler_flag(-Wno-sign-conversion)
    xcheck_add_c_compiler_flag(-Wno-nonportable-system-include-path)
    xcheck_add_c_compiler_flag(-Wno-implicit-int-conversion)
    xcheck_add_c_compiler_flag(-Wno-shorten-64-to-32)
    xcheck_add_c_compiler_flag(-Wno-reserved-macro-identifier)
    xcheck_add_c_compiler_flag(-Wno-reserved-identifier)
    xcheck_add_c_compiler_flag(-Wdeprecated-declarations)
    xcheck_add_c_compiler_flag(/utf-8)
    xcheck_add_c_compiler_flag(/experimental:c11atomics)
    xcheck_add_c_compiler_flag(/wd4018) # -Wno-sign-conversion
    xcheck_add_c_compiler_flag(/wd4061) # -Wno-implicit-fallthrough
    xcheck_add_c_compiler_flag(/wd4100) # -Wno-unused-parameter
    xcheck_add_c_compiler_flag(/wd4200) # -Wno-zero-length-array
    xcheck_add_c_compiler_flag(/wd4242) # -Wno-shorten-64-to-32
    xcheck_add_c_compiler_flag(/wd4244) # -Wno-shorten-64-to-32
    xcheck_add_c_compiler_flag(/wd4245) # -Wno-sign-compare
    xcheck_add_c_compiler_flag(/wd4267) # -Wno-shorten-64-to-32
    xcheck_add_c_compiler_flag(/wd4388) # -Wno-sign-compare
    xcheck_add_c_compiler_flag(/wd4389) # -Wno-sign-compare
    xcheck_add_c_compiler_flag(/wd4456) # Hides previous local declaration
    xcheck_add_c_compiler_flag(/wd4457) # Hides function parameter
    xcheck_add_c_compiler_flag(/wd4710) # Function not inlined
    xcheck_add_c_compiler_flag(/wd4711) # Function was inlined
    xcheck_add_c_compiler_flag(/wd4820) # Padding added after construct
    xcheck_add_c_compiler_flag(/wd4996) # -Wdeprecated-declarations
    xcheck_add_c_compiler_flag(/wd5045
    )# Compiler will insert Spectre mitigation for memory load if /Qspectre switch specified
    if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        add_compile_options(
            "$<$<AND:$<COMPILE_LANGUAGE:C>,$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>>:/Ob3>"
            "$<$<AND:$<COMPILE_LANGUAGE:C>,$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>>:/Oi>"
            "$<$<AND:$<COMPILE_LANGUAGE:C>,$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>>:/Ot>"
            "$<$<AND:$<COMPILE_LANGUAGE:C>,$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>>:/Gw>")
    endif()
endif()

# Set a 8MB default stack size on Windows.
# It defaults to 1MB on MSVC, which is the same as our current JS stack size,
# so it will overflow and crash otherwise.
# On MinGW it defaults to 2MB.
if(WIN32)
    if(MSVC)
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /STACK:8388608")
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang" AND NOT MINGW)
        # Clang frontend (clang.exe) targeting the MSVC ABI (using lld-link)
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Xlinker /STACK:8388608")
    else()
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--stack,8388608")
    endif()
endif()

# MacOS and GCC 11 or later need -Wno-maybe-uninitialized
# https://github.com/quickjs-ng/quickjs/issues/453
if(APPLE
   AND CMAKE_C_COMPILER_ID STREQUAL "GNU"
   AND CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 11)
    xcheck_add_c_compiler_flag(-Wno-maybe-uninitialized)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    add_compile_definitions(_WASI_EMULATED_PROCESS_CLOCKS _WASI_EMULATED_SIGNAL)
    add_link_options(-lwasi-emulated-process-clocks -lwasi-emulated-signal)
endif()

if(CMAKE_BUILD_TYPE MATCHES "Debug")
    xcheck_add_c_compiler_flag(/Od)
    xcheck_add_c_compiler_flag(-O0)
    xcheck_add_c_compiler_flag(-ggdb)
    xcheck_add_c_compiler_flag(-fno-omit-frame-pointer)
endif()

if(BUILD_SHARED_LIBS)
    message(STATUS "Building a shared library")
endif()

if(QJS_ENABLE_ASAN)
    message(STATUS "Building with ASan")
    add_compile_options(
        "$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=address;-fno-sanitize-recover=all;-fno-omit-frame-pointer>"
    )
    add_link_options(-fsanitize=address -fno-sanitize-recover=all -fno-omit-frame-pointer)
endif()

if(QJS_ENABLE_MSAN)
    message(STATUS "Building with MSan")
    add_compile_options(
        "$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=memory;-fno-sanitize-recover=all;-fno-omit-frame-pointer>"
    )
    add_link_options(-fsanitize=memory -fno-sanitize-recover=all -fno-omit-frame-pointer)
endif()

if(QJS_ENABLE_TSAN)
    message(STATUS "Building with TSan")
    add_compile_options(
        "$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=thread;-fno-sanitize-recover=all;-fno-omit-frame-pointer>"
    )
    add_link_options(-fsanitize=thread -fno-sanitize-recover=all -fno-omit-frame-pointer)
endif()

if(QJS_ENABLE_UBSAN)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        # Upstream quickjs-libc.c / qjs.c include cutils.h without <stddef.h>, triggering
        # cutils.h's fallback `#define offsetof(type, field) ((size_t) &((type *)0)->field)`
        # which traps under Clang UBSan null-dereference checks. Force-include <stddef.h>
        # so every TU receives ISO __builtin_offsetof without modifying pinned upstream files.
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-include;stddef.h>")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI"
       OR EMSCRIPTEN
       OR (ANDROID
           AND QJS_SANITIZE_NATIVE_VM
           AND NOT QJS_ENABLE_ASAN))
        message(STATUS "Building with UBSan (trap mode for ${CMAKE_SYSTEM_NAME})")
        add_compile_options(
            "$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=undefined;-fsanitize-trap=undefined;-fno-sanitize=function>"
        )
    else()
        message(STATUS "Building with UBSan")
        add_compile_options(
            "$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=undefined;-fno-sanitize-recover=all;-fno-omit-frame-pointer>"
        )
        add_link_options(-fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
        if(CMAKE_C_COMPILER_ID MATCHES "Clang")
            # Upstream quickjs.c casts void *(JSContext *, void *, size_t) to DynBufReallocFunc *.
            add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-fno-sanitize=function>")
            add_link_options(-fno-sanitize=function)
        endif()
    endif()
endif()

# QuickJS library
#

xoption(QJS_BUILD_LIBC "Build standard library modules as part of the library" OFF)
macro(add_qjs_libc_if_needed target)
    if(NOT QJS_BUILD_LIBC)
        target_link_libraries(${target} PRIVATE qjs-libc)
    endif()
endmacro()
macro(add_static_if_needed target)
    if(QJS_BUILD_CLI_STATIC OR (MINGW AND NOT BUILD_SHARED_LIBS))
        target_link_options(${target} PRIVATE -static)
        if(MINGW)
            target_link_options(${target} PRIVATE -static-libgcc)
        endif()
    elseif(MINGW)
        target_link_options(${target} PRIVATE -static-libgcc)
    endif()
endmacro()

set(qjs_sources "${QJS_UPSTREAM_DIR}/dtoa.c" "${QJS_UPSTREAM_DIR}/libregexp.c"
                "${QJS_UPSTREAM_DIR}/libunicode.c" "${QJS_UPSTREAM_DIR}/quickjs.c")

if(QJS_ENABLE_UBSAN)
    set(qjs_ubsan_copy_old "memcpy(cr->points, cr1->points, sizeof(cr->points[0]) * cr1->len);")
    set(qjs_ubsan_copy_new
        "if (cr1->len > 0) memcpy(cr->points, cr1->points, sizeof(cr->points[0]) * cr1->len);")
    set(qjs_ubsan_norm_old "memcpy(buf, src, src_len * sizeof(int));")
    set(qjs_ubsan_norm_new "if (src_len > 0) memcpy(buf, src, src_len * sizeof(int));")
    set(qjs_ubsan_libunicode_in "${CMAKE_CURRENT_BINARY_DIR}/generated/ubsan-libunicode.c.in")
    set(qjs_ubsan_libunicode_out "${CMAKE_CURRENT_BINARY_DIR}/generated/ubsan-libunicode.c")
    file(READ "${QJS_UPSTREAM_DIR}/libunicode.c" qjs_ubsan_libunicode)
    string(FIND "${qjs_ubsan_libunicode}" "${qjs_ubsan_copy_old}" qjs_ubsan_copy_pos)
    string(FIND "${qjs_ubsan_libunicode}" "${qjs_ubsan_norm_old}" qjs_ubsan_norm_pos)
    if(qjs_ubsan_copy_pos EQUAL -1 OR qjs_ubsan_norm_pos EQUAL -1)
        message(FATAL_ERROR "Expected empty-buffer memcpy sites missing in upstream libunicode.c")
    endif()
    string(REPLACE "${qjs_ubsan_copy_old}" "${qjs_ubsan_copy_new}" qjs_ubsan_libunicode
                   "${qjs_ubsan_libunicode}")
    string(REPLACE "${qjs_ubsan_norm_old}" "${qjs_ubsan_norm_new}" qjs_ubsan_libunicode
                   "${qjs_ubsan_libunicode}")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(WRITE "${qjs_ubsan_libunicode_in}" "${qjs_ubsan_libunicode}")
    configure_file("${qjs_ubsan_libunicode_in}" "${qjs_ubsan_libunicode_out}" COPYONLY)
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${QJS_UPSTREAM_DIR}/libunicode.c")
    list(REMOVE_ITEM qjs_sources "${QJS_UPSTREAM_DIR}/libunicode.c")
    list(APPEND qjs_sources "${qjs_ubsan_libunicode_out}")
endif()

set(qjs_use_turbo_regexp OFF)
if(QJS_BACKPORT_PORTABLE_REGEXP
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64")
    # Native workers share this common engine and its wire translation;
    # the portable backend selects the same ordinary C through its option.
    set(qjs_use_turbo_regexp ON)
    list(APPEND qjs_defines QJS_USE_TURBO_REGEXP)
    list(REMOVE_ITEM qjs_sources "${QJS_UPSTREAM_DIR}/libregexp.c")
    list(APPEND qjs_sources src/common/regexp/libregexp.c
         src/common/regexp/unicode/regexp-unicode.c)
    set_property(
        SOURCE src/common/regexp/libregexp.c
        APPEND
        PROPERTY COMPILE_DEFINITIONS QJS_FRAME_REGEXP_PRIVATE_UNICODE=1)
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64"
       OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64"
       OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64"
       OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64"
       OR (QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "PORTABLE"
           AND NOT EMSCRIPTEN
           AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI"
           AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i[3-6]86|x86)$"
          ))
        set_property(
            SOURCE src/common/regexp/libregexp.c
            APPEND
            PROPERTY COMPILE_DEFINITIONS
                     "QJS_LRE_SIMD_HEADER=\"src/x86/common/regexp/lre-simd-x86.inc\"")
    endif()
endif()

if(QJS_BUILD_LIBC)
    list(APPEND qjs_sources "${QJS_UPSTREAM_DIR}/quickjs-libc.c")
    # The definition must be added to the entire project.
    add_compile_definitions(QJS_BUILD_LIBC)
endif()
list(APPEND qjs_defines _GNU_SOURCE)
if(WIN32)
    # NB: Windows 7 is EOL and we are only supporting in so far as it doesn't interfere with progress.
    list(APPEND qjs_defines WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
else()
    # UNIX-y platforms.
    list(APPEND qjs_libs m)
endif()
if(TVOS)
    list(APPEND qjs_defines _TVOS)
endif()
if(WATCHOS)
    list(APPEND qjs_defines _WATCHOS)
endif()
list(APPEND qjs_libs ${CMAKE_DL_LIBS})
set(QJS_EXPORT_QJS_NEEDS_THREADS OFF)
set(QJS_EXPORT_TURBO_NEEDS_THREADS OFF)
if(NOT WIN32
   AND NOT EMSCRIPTEN
   AND NOT ANDROID
   AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    find_package(Threads REQUIRED)
    list(APPEND qjs_libs ${CMAKE_THREAD_LIBS_INIT})
    if(NOT BUILD_SHARED_LIBS)
        set(QJS_EXPORT_QJS_NEEDS_THREADS ON)
        set(QJS_EXPORT_TURBO_NEEDS_THREADS ON)
    elseif(QJS_DEBUGGER)
        set(QJS_EXPORT_TURBO_NEEDS_THREADS ON)
    endif()
elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "WASI" AND NOT ANDROID)
    find_package(Threads)
    list(APPEND qjs_libs ${CMAKE_THREAD_LIBS_INIT})
endif()

if(ANDROID)
    option(QJS_ANDROID_16KB_PAGE_SIZE
           "Emit 16 KB ELF PT_LOAD alignment (-Wl,-z,max-page-size=16384) on 64-bit Android" ON)
endif()

# Always compile the runtime configuration API and environment helpers into qjs.
list(APPEND qjs_sources src/common/internal/turbo-config.c src/common/internal/interpreter-env.c)

set(qjs_turbo_backend_id 0)
set(qjs_turbo_backend_name "C_FALLBACK")
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64")
    set(qjs_turbo_backend_id 1)
    set(qjs_turbo_backend_name "LINUX_X86_64")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64")
    set(qjs_turbo_backend_id 2)
    set(qjs_turbo_backend_name "LINUX_AARCH64")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64")
    set(qjs_turbo_backend_id 3)
    set(qjs_turbo_backend_name "MACOS_X86_64")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64")
    set(qjs_turbo_backend_id 4)
    set(qjs_turbo_backend_name "WIN_X86_64")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
    set(qjs_turbo_backend_id 5)
    set(qjs_turbo_backend_name "MACOS_ARM64")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64")
    set(qjs_turbo_backend_id 6)
    set(qjs_turbo_backend_name "ANDROID_ARM64")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WASM32_TURBO")
    set(qjs_turbo_backend_id 7)
    set(qjs_turbo_backend_name "WASM32_TURBO")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64")
    set(qjs_turbo_backend_id 8)
    set(qjs_turbo_backend_name "ANDROID_X86_64")
endif()
if(QJS_USE_PREGEN_ASM AND QJS_ENABLE_INTERP_FRAME)
    set(qjs_turbo_pregen_asm 1)
else()
    set(qjs_turbo_pregen_asm 0)
endif()
list(APPEND qjs_defines QJS_TURBO_BACKEND_ID=${qjs_turbo_backend_id}
     "QJS_TURBO_BACKEND_NAME=\"${qjs_turbo_backend_name}\""
     QJS_TURBO_PREGEN_ASM=${qjs_turbo_pregen_asm})
if(NOT QJS_BACKPORT_CONTEXT_OOM)
    list(APPEND qjs_defines QJS_TURBO_NO_CORE_OVERLAY=1)
endif()

if(QJS_ENABLE_INTERP_FRAME)
    # Linux, macOS, ARM64 and WIN_X86_64 measure and generate source inputs first.
    # All keep the core in its own object target.
    list(REMOVE_ITEM qjs_sources "${QJS_UPSTREAM_DIR}/quickjs.c")
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64")
        include(cmake/x86/win64/NativeWin64.cmake)
        add_library(qjs-core OBJECT "${qjs_win64_core}")
        target_compile_definitions(
            qjs-core PRIVATE QJS_ENABLE_INTERP_FRAME QJS_INTERP_FRAME_INTERNAL_ENTRY
                             QJS_INTERP_FRAME_REGISTER_ABI QJS_WIN64_NATIVE_VM)
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_win64_native_dir}" "${qjs_win64_abi_dir}")
        list(APPEND qjs_sources "${qjs_win64_vm_object}")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64")
        include(cmake/arm64/Interpreter.cmake)
        add_library(qjs-core OBJECT "${qjs_arm_vm_core}")
        target_compile_definitions(
            qjs-core PRIVATE QJS_INTERP_FRAME_LINUX QJS_INTERP_FRAME_INTERNAL_ENTRY
                             QJS_INTERP_FRAME_REGISTER_ABI QJS_LINUX_REGISTER_FOUNDATION)
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_arm_vm_dir}")
        list(
            APPEND
            qjs_sources
            "${qjs_arm_vm_assembly}"
            asm/arm64/linux/comparison-identity.S
            asm/arm64/linux/array-own.S
            asm/arm64/linux/forwarding-probe.S
            asm/arm64/linux/forwarding-owned.S
            asm/arm64/linux/forwarding-prepared.S
            src/arm64/linux/interpreter-policy.c
            "${qjs_linux_aarch64_tls_ic_c}")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
        include(cmake/arm64/macos/Interpreter.cmake)
        add_library(qjs-core OBJECT "${qjs_arm_vm_core}")
        target_compile_definitions(
            qjs-core PRIVATE QJS_INTERP_FRAME_LINUX QJS_INTERP_FRAME_INTERNAL_ENTRY
                             QJS_INTERP_FRAME_REGISTER_ABI QJS_LINUX_REGISTER_FOUNDATION)
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_arm_vm_dir}")
        list(
            APPEND
            qjs_sources
            "${qjs_arm_vm_assembly}"
            "${qjs_macos_arm64_cmp_asm}"
            "${qjs_macos_arm64_array_own_asm}"
            "${qjs_macos_arm64_fwd_probe_asm}"
            "${qjs_macos_arm64_fwd_owned_asm}"
            "${qjs_macos_arm64_fwd_prep_asm}"
            "${qjs_macos_arm64_policy_c}"
            "${qjs_macos_arm64_tls_ic_c}")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64")
        include(cmake/arm64/android/Interpreter.cmake)
        add_library(qjs-core OBJECT "${qjs_arm_vm_core}")
        target_compile_definitions(
            qjs-core PRIVATE QJS_INTERP_FRAME_LINUX QJS_INTERP_FRAME_INTERNAL_ENTRY
                             QJS_INTERP_FRAME_REGISTER_ABI QJS_LINUX_REGISTER_FOUNDATION)
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_arm_vm_dir}")
        list(
            APPEND
            qjs_sources
            "${qjs_arm_vm_assembly}"
            asm/arm64/linux/comparison-identity.S
            asm/arm64/linux/array-own.S
            asm/arm64/linux/forwarding-probe.S
            asm/arm64/linux/forwarding-owned.S
            asm/arm64/linux/forwarding-prepared.S
            "${qjs_android_arm64_policy_c}"
            "${qjs_android_arm64_tls_ic_c}")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WASM32_TURBO")
        include(cmake/wasm/Interpreter.cmake)
        add_library(qjs-core OBJECT "${qjs_wasm_core}")
        add_dependencies(qjs-core qjs-wasm32-vm-inputs)
        target_compile_definitions(qjs-core PRIVATE QJS_WASM32_TURBO)
        target_compile_options(qjs-core PRIVATE ${qjs_wasm_compile_flags})
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_wasm_vm_dir}")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64")
        include(cmake/x86/macos/Interpreter.cmake)
        add_library(qjs-core OBJECT "${qjs_macos_core}" "${qjs_macos_numeric}"
                                    "${qjs_macos_projection}" "${qjs_macos_virtual_arguments}")
        target_compile_definitions(
            qjs-core
            PRIVATE QJS_INTERP_FRAME_LINUX QJS_INTERP_FRAME_INTERNAL_ENTRY
                    QJS_INTERP_FRAME_REGISTER_ABI QJS_LINUX_REGISTER_FOUNDATION
                    QJS_INTERP_FRAME_LINUX_SHARED)
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_macos_native_dir}" "${qjs_macos_abi_dir}")
        list(APPEND qjs_sources "${qjs_macos_vm}" "${qjs_macos_bridges}" "${qjs_macos_entry}")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64")
        include(cmake/x86/android/Interpreter.cmake)
        add_library(
            qjs-core OBJECT "${qjs_android_x86_core}" "${qjs_android_x86_numeric}"
                            "${qjs_android_x86_projection}" "${qjs_android_x86_virtual_arguments}")
        target_compile_definitions(
            qjs-core
            PRIVATE QJS_INTERP_FRAME_LINUX QJS_INTERP_FRAME_INTERNAL_ENTRY
                    QJS_INTERP_FRAME_REGISTER_ABI QJS_LINUX_REGISTER_FOUNDATION
                    QJS_INTERP_FRAME_LINUX_SHARED)
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_android_x86_native_dir}" "${qjs_android_x86_abi_dir}")
        list(APPEND qjs_sources "${qjs_android_x86_vm}" "${qjs_android_x86_bridges}"
             "${qjs_android_x86_entry}")
    else()
        include(cmake/x86/linux/Interpreter.cmake)
        add_library(qjs-core OBJECT "${qjs_linux_core}" "${qjs_linux_numeric}"
                                    "${qjs_linux_projection}" "${qjs_linux_virtual_arguments}")
        target_compile_definitions(
            qjs-core
            PRIVATE QJS_INTERP_FRAME_LINUX QJS_INTERP_FRAME_INTERNAL_ENTRY
                    QJS_INTERP_FRAME_REGISTER_ABI QJS_LINUX_REGISTER_FOUNDATION
                    QJS_INTERP_FRAME_LINUX_SHARED)
        target_include_directories(
            qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                    "${qjs_linux_native_dir}" "${qjs_linux_abi_dir}")
        list(APPEND qjs_sources "${qjs_linux_vm}" "${qjs_linux_bridges}" "${qjs_linux_entry}")
    endif()
    target_compile_definitions(qjs-core PRIVATE ${qjs_defines})
    target_include_directories(qjs-core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${QJS_UPSTREAM_DIR}"
                                                "${CMAKE_CURRENT_BINARY_DIR}")
    if(QJS_USE_PREGEN_ASM AND QJS_PREGEN_ABI_CHECK_CORE)
        target_sources(qjs-core PRIVATE "${QJS_PREGEN_ABI_CHECK_CORE}")
    endif()
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
        target_sources(qjs-core
                       PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm64/macos/abi-probe/abi.c")
    endif()
    list(APPEND qjs_sources $<TARGET_OBJECTS:qjs-core>)
elseif(QJS_WASM_JIT_EFFECTIVE AND QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "PORTABLE")
    list(REMOVE_ITEM qjs_sources "${QJS_UPSTREAM_DIR}/quickjs.c")
    include(cmake/wasm/PortableWjit.cmake)
    add_library(qjs-core OBJECT "${qjs_wasm_portable_core}")
    add_dependencies(qjs-core qjs-wasm32-portable-wjit-inputs)
    target_compile_options(qjs-core PRIVATE ${qjs_wasm_compile_flags})
    target_compile_definitions(qjs-core PRIVATE ${qjs_defines} QJS_WASM_PORTABLE_WJIT=1)
    target_include_directories(
        qjs-core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                                "${qjs_wasm_portable_dir}")
    target_include_directories(qjs-core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${QJS_UPSTREAM_DIR}"
                                                "${CMAKE_CURRENT_BINARY_DIR}")
    list(APPEND qjs_sources $<TARGET_OBJECTS:qjs-core>)
elseif(
    QJS_ENABLE_TALARIA_AOT
    AND QJS_ENABLE_TURBO_CORE_OVERLAY
    AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/talaria/vm-bridge/patch_native_zf.py")
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        set(qjs_portable_talaria_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/portable-talaria")
        set(qjs_portable_talaria_core "${qjs_portable_talaria_dir}/quickjs-portable-foundation.c")
        list(REMOVE_ITEM qjs_sources "${QJS_UPSTREAM_DIR}/quickjs.c")
        add_custom_command(
            OUTPUT "${qjs_portable_talaria_core}"
            BYPRODUCTS "${qjs_portable_talaria_dir}/quickjs-portable-property-wire.h"
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/src/talaria/vm-bridge/patch_native_zf.py" --backend
                portable --backports-dir "${CMAKE_CURRENT_BINARY_DIR}/generated/backports"
                --native-dir "${qjs_portable_talaria_dir}"
            DEPENDS "${QJS_UPSTREAM_DIR}/quickjs.c"
                    "${CMAKE_CURRENT_BINARY_DIR}/generated/backports/quickjs.c"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/talaria/vm-bridge/patch_native_zf.py"
            COMMENT "Generate Talaria Zero-Frame portable foundation C"
            VERBATIM)
        set_source_files_properties("${qjs_portable_talaria_core}" PROPERTIES GENERATED TRUE)
        list(APPEND qjs_sources "${qjs_portable_talaria_core}")
    endif()
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/talaria/runtime/tbc_runtime.c")
    set(_qjs_enable_tbc_rt FALSE)
    if(DEFINED qjs_portable_talaria_dir
       OR (QJS_WASM_JIT_EFFECTIVE AND QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "PORTABLE"))
        set(_qjs_enable_tbc_rt TRUE)
    elseif(QJS_ENABLE_INTERP_FRAME
           AND QJS_FRAME_BACKEND_EFFECTIVE MATCHES
               "^(LINUX|ANDROID|MACOS|WIN)_X86_64$|^(LINUX|ANDROID|MACOS)_A(RM|ARCH)64$|^WASM32_TURBO$")
        if(NOT QJS_USE_PREGEN_ASM)
            set(_qjs_enable_tbc_rt TRUE)
        else()
            foreach(_qjs_pg_cand IN ITEMS
                    "${qjs_linux_core}" "${qjs_macos_core}" "${qjs_android_x86_core}"
                    "${qjs_win64_core}" "${qjs_arm_vm_core}" "${qjs_wasm_core}")
                if(NOT _qjs_pg_cand STREQUAL "" AND EXISTS "${_qjs_pg_cand}")
                    file(READ "${_qjs_pg_cand}" _qjs_pg_hdr LIMIT 128)
                    if(_qjs_pg_hdr MATCHES "QJS_TALARIA_ZERO_FRAME")
                        set(_qjs_enable_tbc_rt TRUE)
                    endif()
                endif()
            endforeach()
        endif()
    endif()
    if(_qjs_enable_tbc_rt)
        list(APPEND qjs_sources src/talaria/runtime/tbc_runtime.c)
        list(APPEND qjs_defines QJS_HAS_TBC_RUNTIME=1)
        if(TARGET qjs-core)
            target_compile_definitions(qjs-core PRIVATE QJS_HAS_TBC_RUNTIME=1)
        endif()
    endif()
endif()
if(QJS_BACKPORT_CONTEXT_OOM)
    list(APPEND qjs_sources src/common/bytecode/compiler-plan.c)
endif()
if(QJS_BUILD_LIBC
   AND QJS_USE_PREGEN_ASM
   AND QJS_ENABLE_INTERP_FRAME)
    if(QJS_PREGEN_HAS_LIBC)
        list(REMOVE_ITEM qjs_sources "${QJS_UPSTREAM_DIR}/quickjs-libc.c")
        list(APPEND qjs_sources "${CMAKE_CURRENT_BINARY_DIR}/generated/libc/quickjs-libc.c")
    elseif(QJS_DEBUGGER)
        message(
            FATAL_ERROR
                "Pregen bundle manifest missing generated/libc/quickjs-libc.c required for QJS_DEBUGGER=ON"
        )
    endif()
endif()
add_library(qjs ${qjs_sources})
if(DEFINED qjs_portable_talaria_dir)
    target_include_directories(qjs BEFORE PRIVATE "${qjs_portable_talaria_dir}")
endif()
if(QJS_ENABLE_INTERP_FRAME
   AND QJS_USE_PREGEN_ASM
   AND QJS_PREGEN_ABI_CHECK_LIB)
    target_sources(qjs PRIVATE "${QJS_PREGEN_ABI_CHECK_LIB}")
endif()
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
    set(_qjs_macos_arm64_lib_abi_check
        "${CMAKE_CURRENT_BINARY_DIR}/generated/aarch64-vm/macos-arm64-abi-check-lib.c")
    file(WRITE "${_qjs_macos_arm64_lib_abi_check}"
         "#include \"${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm64/macos/abi-probe/abi.c\"\n")
    target_sources(qjs PRIVATE "${_qjs_macos_arm64_lib_abi_check}")
    include(cmake/arm64/macos/CompileOptionsCheck.cmake)
    qjs_macos_arm64_register_flag_checks()
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64" AND NOT QJS_USE_PREGEN_ASM)
    set(_qjs_macos_x86_abi_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/macos-x86-abi")
    file(MAKE_DIRECTORY "${_qjs_macos_x86_abi_dir}")
    string(CONCAT _qjs_macos_x86_abi_src "#ifndef NDEBUG\n"
                  "#error MACOS_X86_64 requires NDEBUG (24-byte JSString layout)\n" "#endif\n")
    file(WRITE "${_qjs_macos_x86_abi_dir}/macos-x86-abi-check-core.c"
         "${_qjs_macos_x86_abi_src}typedef int qjs_macos_x86_abi_check_core;\n")
    file(WRITE "${_qjs_macos_x86_abi_dir}/macos-x86-abi-check-lib.c"
         "${_qjs_macos_x86_abi_src}typedef int qjs_macos_x86_abi_check_lib;\n")
    target_sources(qjs-core PRIVATE "${_qjs_macos_x86_abi_dir}/macos-x86-abi-check-core.c")
    target_sources(qjs PRIVATE "${_qjs_macos_x86_abi_dir}/macos-x86-abi-check-lib.c")
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64" AND NOT QJS_USE_PREGEN_ASM)
    set(_qjs_android_x86_abi_chk_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/android-x86-abi")
    file(MAKE_DIRECTORY "${_qjs_android_x86_abi_chk_dir}")
    string(CONCAT _qjs_android_x86_abi_src "#ifndef NDEBUG\n"
                  "#error ANDROID_X86_64 requires NDEBUG (24-byte JSString layout)\n" "#endif\n")
    file(WRITE "${_qjs_android_x86_abi_chk_dir}/android-x86-abi-check-core.c"
         "${_qjs_android_x86_abi_src}typedef int qjs_android_x86_abi_check_core;\n")
    file(WRITE "${_qjs_android_x86_abi_chk_dir}/android-x86-abi-check-lib.c"
         "${_qjs_android_x86_abi_src}typedef int qjs_android_x86_abi_check_lib;\n")
    target_sources(qjs-core PRIVATE "${_qjs_android_x86_abi_chk_dir}/android-x86-abi-check-core.c")
    target_sources(qjs PRIVATE "${_qjs_android_x86_abi_chk_dir}/android-x86-abi-check-lib.c")
endif()
add_library(qjs::qjs ALIAS qjs)
add_library(quickjs-turbo::qjs ALIAS qjs)

# Isolate native ASM/bridge compilation units from host LTO/IPO so downstream
# projects can keep full LTO enabled on their own code.
if(QJS_ENABLE_INTERP_FRAME)
    foreach(_qjs_lto_target IN ITEMS qjs-core qjs)
        if(TARGET ${_qjs_lto_target})
            set_target_properties(
                ${_qjs_lto_target}
                PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF
                           INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                           INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF
                           INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL OFF
                           INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)
            if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
                target_compile_options(${_qjs_lto_target} PRIVATE "$<$<COMPILE_LANGUAGE:C>:/GL->")
            elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
                target_compile_options(${_qjs_lto_target}
                                       PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fno-lto>")
            endif()
        endif()
    endforeach()
endif()
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64"
   AND MINGW
   AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    foreach(_qjs_mingw_target IN ITEMS qjs-core qjs)
        if(TARGET ${_qjs_mingw_target})
            target_compile_options(
                ${_qjs_mingw_target}
                PRIVATE "$<$<COMPILE_LANGUAGE:C>:-falign-functions=32;-falign-loops=32>")
        endif()
    endforeach()
endif()
if((QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64" OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL
                                                           "ANDROID_X86_64") AND CMAKE_C_COMPILER_ID
                                                                                 MATCHES "Clang")
    foreach(_qjs_clang_x86_target IN ITEMS qjs-core qjs)
        if(TARGET ${_qjs_clang_x86_target})
            target_compile_options(
                ${_qjs_clang_x86_target}
                PRIVATE
                    "$<$<AND:$<COMPILE_LANGUAGE:C>,$<CONFIG:Release,MinSizeRel>>:-fomit-frame-pointer>"
            )
            if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64")
                set_target_properties(${_qjs_clang_x86_target} PROPERTIES POSITION_INDEPENDENT_CODE
                                                                          ON)
                target_compile_options(
                    ${_qjs_clang_x86_target}
                    PRIVATE
                        "$<$<COMPILE_LANGUAGE:C>:-fPIC;-Wno-unknown-attributes;-Wno-ignored-attributes;-Wno-misleading-indentation>"
                        "$<$<COMPILE_LANGUAGE:ASM>:-fPIC>")
            endif()
        endif()
    endforeach()
endif()
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WASM32_TURBO")
    add_dependencies(qjs qjs-wasm32-vm-inputs)
    target_compile_options(qjs PRIVATE ${qjs_wasm_compile_flags})
elseif(QJS_WASM_JIT_EFFECTIVE AND QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "PORTABLE")
    add_dependencies(qjs qjs-wasm32-portable-wjit-inputs)
    target_compile_options(qjs PRIVATE ${qjs_wasm_compile_flags})
elseif((EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "WASI") AND QJS_WASM_SIMD128)
    target_compile_options(qjs PRIVATE -msimd128)
endif()
if(QJS_WASM_JIT_EFFECTIVE)
    target_compile_definitions(qjs PRIVATE QJS_WASM_JIT=1)
    if(TARGET qjs-core)
        target_compile_definitions(qjs-core PRIVATE QJS_WASM_JIT=1)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options(
            qjs
            INTERFACE
            -Wl,--export-table
            -Wl,--growable-table
            -Wl,--undefined=QJS_WasmJitBindHost
            -Wl,--undefined=QJS_WasmJitGetAbiTable
            -Wl,--undefined=QJS_WasmJitGetStats
            -Wl,--export-if-defined=QJS_WasmJitBindHost
            -Wl,--export-if-defined=QJS_WasmJitGetAbiTable
            -Wl,--export-if-defined=QJS_WasmJitGetStats)
    endif()
endif()
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64"
   OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64")
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
        add_dependencies(qjs qjs-macos-arm64-vm-inputs)
        if(QJS_INTERP_FRAME_SCALAR_OPS)
            target_sources(qjs PRIVATE "${qjs_macos_arm64_scalar_policy_c}")
        endif()
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64")
        add_dependencies(qjs qjs-android-arm64-vm-inputs)
        target_compile_options(
            qjs PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wno-unknown-attributes;-ffixed-x18>")
        target_compile_options(
            qjs-core PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wno-unknown-attributes;-ffixed-x18>")
        if(QJS_INTERP_FRAME_SCALAR_OPS)
            target_sources(qjs PRIVATE "${qjs_android_arm64_scalar_policy_c}")
        endif()
        if(qjs_arm_arguments_enabled)
            set(qjs_arm_virtual "${qjs_arm_vm_dir}/quickjs-linux-virtual-arguments.c")
            set_source_files_properties(
                "${qjs_arm_virtual}"
                PROPERTIES
                    GENERATED TRUE
                    COMPILE_DEFINITIONS
                    "QJS_INTERP_FRAME_INTERNAL_ENTRY;QJS_INTERP_FRAME_REGISTER_ABI;QJS_INTERP_FRAME_LINUX;QJS_LINUX_REGISTER_FOUNDATION"
            )
            target_sources(qjs PRIVATE "${qjs_arm_virtual}")
            target_include_directories(qjs
                                       PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports")
        endif()
    else()
        add_dependencies(qjs qjs-aarch64-vm-inputs)
        if(QJS_INTERP_FRAME_SCALAR_OPS)
            target_sources(qjs PRIVATE src/arm64/linux/scalar-policy.c)
        endif()
    endif()
    if(NOT QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
        string(TOUPPER "${CMAKE_BUILD_TYPE}" _qjs_arm64_bt_upper)
        set(_qjs_arm64_c_flags "${CMAKE_C_FLAGS}")
        set(_qjs_arm64_asm_flags "${CMAKE_ASM_FLAGS}")
        if(_qjs_arm64_bt_upper)
            if(DEFINED CMAKE_C_FLAGS_${_qjs_arm64_bt_upper})
                set(_qjs_arm64_c_flags
                    "${_qjs_arm64_c_flags} ${CMAKE_C_FLAGS_${_qjs_arm64_bt_upper}}")
            endif()
            if(DEFINED CMAKE_ASM_FLAGS_${_qjs_arm64_bt_upper})
                set(_qjs_arm64_asm_flags
                    "${_qjs_arm64_asm_flags} ${CMAKE_ASM_FLAGS_${_qjs_arm64_bt_upper}}")
            endif()
        endif()
        if(NOT _qjs_arm64_asm_flags MATCHES "(^|[ \t])-mbranch-protection=")
            string(REGEX MATCHALL "(^|[ \t])-mbranch-protection=[^ \t;]+" _qjs_arm64_bp_matches
                         "${_qjs_arm64_c_flags}")
            if(_qjs_arm64_bp_matches)
                list(GET _qjs_arm64_bp_matches -1 _qjs_arm64_bp_flag)
                string(STRIP "${_qjs_arm64_bp_flag}" _qjs_arm64_bp_flag)
                target_compile_options(qjs
                                       PRIVATE "$<$<COMPILE_LANGUAGE:ASM>:${_qjs_arm64_bp_flag}>")
            endif()
        endif()
    endif()
    if(QJS_INTERP_FRAME_CALL_LEAVES)
        set(qjs_arm_leaves "${qjs_arm_vm_dir}/quickjs-aarch64-call-leaves.c")
        if(NOT QJS_USE_PREGEN_ASM)
            set_source_files_properties("${qjs_arm_leaves}" PROPERTIES GENERATED TRUE)
        endif()
        target_sources(qjs PRIVATE "${qjs_arm_leaves}")
    endif()
    if(QJS_INTERP_FRAME_NATIVE_NUMERIC)
        set(qjs_arm_atod "${qjs_arm_vm_dir}/quickjs-linux-atod.c")
        if(NOT QJS_USE_PREGEN_ASM)
            set_source_files_properties("${qjs_arm_atod}" PROPERTIES GENERATED TRUE)
        endif()
        if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
            target_sources(qjs PRIVATE "${qjs_arm_atod}" "${qjs_macos_arm64_bigint_asm}")
        else()
            target_sources(qjs PRIVATE "${qjs_arm_atod}" asm/arm64/linux/bigint-release.S)
        endif()
    endif()
    if(QJS_INTERP_FRAME_COMPILER_PROJECTION AND QJS_BACKPORT_CONTEXT_OOM)
        set(qjs_arm_projection "${qjs_arm_vm_dir}/quickjs-linux-compiler-projection.c")
        if(NOT QJS_USE_PREGEN_ASM)
            set_source_files_properties("${qjs_arm_projection}" PROPERTIES GENERATED TRUE)
        endif()
        set_source_files_properties(
            "${qjs_arm_projection}"
            PROPERTIES
                COMPILE_DEFINITIONS
                "QJS_INTERP_FRAME_INTERNAL_ENTRY;QJS_INTERP_FRAME_REGISTER_ABI;QJS_INTERP_FRAME_LINUX;QJS_LINUX_REGISTER_FOUNDATION;QJS_INTERP_FRAME_LINUX_SHARED"
        )
        target_sources(qjs PRIVATE "${qjs_arm_projection}")
    endif()
    target_include_directories(qjs PRIVATE "${qjs_arm_vm_dir}")
    if(QJS_AARCH64_VM_INSTRUMENT AND QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64")
        target_compile_definitions(qjs PRIVATE QJS_AARCH64_VM_INSTRUMENT)
        target_compile_definitions(qjs-core PRIVATE QJS_AARCH64_VM_INSTRUMENT)
        target_sources(qjs PRIVATE src/arm64/linux/interpreter-observe.c)
    endif()
endif()
qjs_apply_declared_backports(qjs)
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64")
    target_sources(qjs PRIVATE src/x86/linux/integer-expression.c)
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64")
    target_sources(qjs PRIVATE "${qjs_macos_int_expr}" src/x86/macos/macos-x86-tls.c)
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64")
    target_sources(qjs PRIVATE "${qjs_android_x86_int_expr}" src/x86/android/android-x86-tls.c)
endif()
target_compile_definitions(qjs PRIVATE ${qjs_defines})
if(QJS_DEBUGGER)
    target_compile_definitions(qjs PUBLIC QJS_DEBUGGER)
endif()
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/quickjs-turbo.h"
               "${CMAKE_CURRENT_BINARY_DIR}/public-include/quickjs-turbo.h" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/quickjs-turbo-debug.h"
               "${CMAKE_CURRENT_BINARY_DIR}/public-include/quickjs-turbo-debug.h" COPYONLY)
target_include_directories(
    qjs
    PRIVATE $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    PUBLIC $<BUILD_INTERFACE:${QJS_UPSTREAM_DIR}>
           $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/public-include>
           $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
if(QJS_FRAME_BACKEND_EFFECTIVE MATCHES "^(LINUX|ANDROID|MACOS|WIN)_X86_64$"
   OR (NOT QJS_FRAME_BACKEND_EFFECTIVE MATCHES "^(LINUX|ANDROID|MACOS)_A(RM|ARCH)64$"
       AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$"))
    include_directories("${CMAKE_CURRENT_SOURCE_DIR}/src/x86/common")
    target_include_directories(qjs PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/common")
    if(TARGET qjs-core)
        target_include_directories(qjs-core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/x86/common")
    endif()
elseif(QJS_FRAME_BACKEND_EFFECTIVE MATCHES "^(LINUX|ANDROID|MACOS)_A(RM|ARCH)64$"
       OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64|armv8.*)$")
    include_directories("${CMAKE_CURRENT_SOURCE_DIR}/src/arm64/common")
    target_include_directories(qjs PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/arm64/common")
    if(TARGET qjs-core)
        target_include_directories(qjs-core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/arm64/common")
    endif()
endif()
if(QJS_BASELINE_JIT_EFFECTIVE AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    foreach(_qjs_jit_target IN ITEMS qjs-core qjs)
        if(TARGET ${_qjs_jit_target})
            target_compile_options(
                ${_qjs_jit_target}
                PRIVATE "$<$<COMPILE_LANGUAGE:C>:--param=inline-unit-growth=200>"
                        "$<$<COMPILE_LANGUAGE:C>:--param=large-unit-insns=100000>")
        endif()
    endforeach()
endif()
target_link_libraries(qjs PUBLIC ${qjs_libs})
if(TARGET Threads::Threads
   AND NOT WIN32
   AND NOT EMSCRIPTEN
   AND NOT ANDROID
   AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    target_link_libraries(qjs PRIVATE Threads::Threads)
endif()
if(ANDROID
   AND QJS_ANDROID_16KB_PAGE_SIZE
   AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_link_options(qjs INTERFACE "-Wl,-z,max-page-size=16384")
    if(BUILD_SHARED_LIBS)
        target_link_options(qjs PRIVATE "-Wl,-z,max-page-size=16384")
    endif()
endif()

# Pass a compiler definition so that Windows gets its declspec's right.
get_target_property(QJS_LIB_TYPE qjs TYPE)
if(QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY")
    target_compile_definitions(
        qjs
        PRIVATE BUILDING_QJS_SHARED
        PUBLIC USING_QJS_SHARED)
    if(TARGET qjs-core)
        target_compile_definitions(qjs-core PRIVATE BUILDING_QJS_SHARED)
    endif()
endif()

if(QJS_DEBUGGER)
    # Layer 2 serverless CDP protocol core: zero socket or background-thread symbols.
    add_library(qjs-cdp-core STATIC src/common/cdp/cdp-json.c src/common/cdp/cdp-remote-object.c
                                    src/common/cdp/cdp-profiler.c src/common/cdp/cdp-protocol.c)
    add_library(quickjs-turbo::qjs-cdp-core ALIAS qjs-cdp-core)
    target_compile_features(qjs-cdp-core PRIVATE c_std_11)
    if(BUILD_SHARED_LIBS)
        set_target_properties(qjs-cdp-core PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
    target_include_directories(
        qjs-cdp-core
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src/common/cdp"
        PUBLIC $<BUILD_INTERFACE:${QJS_UPSTREAM_DIR}>
               $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/public-include>
               $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_link_libraries(qjs-cdp-core PUBLIC qjs)

    # Layer 3 built-in HTTP/WebSocket dev server (thin shell over qjs-cdp-core).
    add_library(qjs-cdp STATIC src/common/cdp/cdp-server.c)
    add_library(quickjs-turbo::qjs-cdp ALIAS qjs-cdp)
    target_compile_features(qjs-cdp PRIVATE c_std_11)
    if(BUILD_SHARED_LIBS)
        set_target_properties(qjs-cdp PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
    target_include_directories(
        qjs-cdp
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src/common/cdp"
        PUBLIC $<BUILD_INTERFACE:${QJS_UPSTREAM_DIR}>
               $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/public-include>
               $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_link_libraries(qjs-cdp PUBLIC qjs-cdp-core)
    if(NOT WIN32
       AND NOT EMSCRIPTEN
       AND NOT ANDROID
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        find_package(Threads REQUIRED)
        target_link_libraries(qjs-cdp PRIVATE Threads::Threads)
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "WASI" OR EMSCRIPTEN)
        # Flat WebAssembly/WASI host bridge over qjs-cdp-core for quickjs-wasi / Reactor embedders.
        add_library(qjs-wasi-cdp STATIC src/wasm/wasi-cdp-bridge.c)
        add_library(quickjs-turbo::qjs-wasi-cdp ALIAS qjs-wasi-cdp)
        target_compile_features(qjs-wasi-cdp PRIVATE c_std_11)
        target_include_directories(
            qjs-wasi-cdp
            PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
            PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/wasm>
                   $<BUILD_INTERFACE:${QJS_UPSTREAM_DIR}>
                   $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/public-include>
                   $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
        target_link_libraries(qjs-wasi-cdp PUBLIC qjs-cdp-core)
    endif()
endif()

# An interface library for modules.
add_library(qjs_module_lib INTERFACE)
target_include_directories(qjs_module_lib
                           INTERFACE $<TARGET_PROPERTY:qjs,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(
    qjs_module_lib INTERFACE QUICKJS_NG_MODULE_BUILD
                             $<TARGET_PROPERTY:qjs,INTERFACE_COMPILE_DEFINITIONS>)
if(WIN32)
    # Since Windows cannot resolve symbols at load time, we need to
    # explicitly link it to qjs.
    target_link_libraries(qjs_module_lib INTERFACE qjs)
endif()

if(NOT QJS_BUILD_LIBC)
    set(qjs_libc_source "${QJS_UPSTREAM_DIR}/quickjs-libc.c")
    if(QJS_USE_PREGEN_ASM AND QJS_ENABLE_INTERP_FRAME)
        if(QJS_PREGEN_HAS_LIBC)
            set(qjs_libc_source "${CMAKE_CURRENT_BINARY_DIR}/generated/libc/quickjs-libc.c")
        elseif(QJS_DEBUGGER)
            message(
                FATAL_ERROR
                    "Pregen bundle manifest missing generated/libc/quickjs-libc.c required for QJS_DEBUGGER=ON"
            )
        endif()
    endif()
    set(_qjs_install_libc OFF)
    if(QJS_ENABLE_INSTALL
       AND QJS_BUILD_CLI
       AND NOT IOS
       AND NOT TVOS
       AND NOT WATCHOS)
        set(_qjs_install_libc ON)
    endif()
    if(_qjs_install_libc)
        add_library(qjs-libc STATIC "${qjs_libc_source}")
    else()
        add_library(qjs-libc STATIC EXCLUDE_FROM_ALL "${qjs_libc_source}")
    endif()
    add_library(quickjs-turbo::qjs-libc ALIAS qjs-libc)
    qjs_apply_declared_backports(qjs-libc)
    target_include_directories(
        qjs-libc
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
        PUBLIC $<BUILD_INTERFACE:${QJS_UPSTREAM_DIR}>
               $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_compile_definitions(qjs-libc PRIVATE ${qjs_defines})
    if(WIN32 AND QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY")
        target_compile_definitions(qjs-libc INTERFACE QUICKJS_NG_BUILD)
    endif()
    target_link_libraries(
        qjs-libc
        PUBLIC qjs
        PRIVATE ${qjs_libs})
endif()

if(EMSCRIPTEN)
    set(qjs_wasm_sources ${qjs_sources})
    add_executable(qjs_wasm ${qjs_wasm_sources})
    target_include_directories(qjs_wasm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${QJS_UPSTREAM_DIR}")
    qjs_apply_declared_backports(qjs_wasm)
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WASM32_TURBO")
        add_dependencies(qjs_wasm qjs-wasm32-vm-inputs)
        target_compile_options(qjs_wasm PRIVATE ${qjs_wasm_compile_flags})
    elseif(QJS_WASM_JIT_EFFECTIVE AND QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "PORTABLE")
        add_dependencies(qjs_wasm qjs-wasm32-portable-wjit-inputs)
        target_compile_options(qjs_wasm PRIVATE ${qjs_wasm_compile_flags})
    endif()
    if(QJS_WASM_JIT_EFFECTIVE)
        target_compile_definitions(qjs_wasm PRIVATE QJS_WASM_JIT=1)
        target_link_options(
            qjs_wasm
            PRIVATE
            -Wl,--export-table
            -Wl,--growable-table
            -Wl,--undefined=QJS_WasmJitBindHost
            -Wl,--undefined=QJS_WasmJitGetAbiTable
            -Wl,--undefined=QJS_WasmJitGetStats
            -Wl,--export-if-defined=QJS_WasmJitBindHost
            -Wl,--export-if-defined=QJS_WasmJitGetAbiTable
            -Wl,--export-if-defined=QJS_WasmJitGetStats)
    endif()
    target_link_options(
        qjs_wasm
        PRIVATE
        # in emscripten 3.x, this will be set to 16k which is too small for quickjs. #write sth. to force github rebuild
        -sSTACK_SIZE=2097152 # let it be 2m = 2 * 1024 * 1024 = 2097152, otherwise, stack overflow may be occured at bootstrap
        -sNO_INVOKE_RUN
        -sNO_EXIT_RUNTIME
        -sMODULARIZE # do not mess the global
        -sEXPORT_ES6 # export js file to morden es module
        -sEXPORT_NAME=getQuickJs # give a name
        -sTEXTDECODER=1 # it will be 2 if we use -Oz, and that will cause js -> c string convertion fail
        -sNO_DEFAULT_TO_CXX # this project is pure c project, no need for c plus plus handle
        -sEXPORTED_RUNTIME_METHODS=ccall,cwrap)
    target_compile_definitions(qjs_wasm PRIVATE ${qjs_defines})
    target_link_libraries(qjs_wasm PRIVATE m)
endif()

# QuickJS bytecode compiler & CLI
#

if(QJS_BUILD_CLI)
    set(_qjs_talaria_aot_ready FALSE)
    set(_qjs_talaria_core_dep "")
    set(_qjs_talaria_abi_args "")
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64" AND DEFINED qjs_linux_core)
        set(_qjs_talaria_core_dep "${qjs_linux_core}")
        set(_qjs_talaria_abi_args --abi-header
                                  "${qjs_linux_abi_dir}/interpreter-private-abi-values.h")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64" AND DEFINED qjs_macos_core)
        set(_qjs_talaria_core_dep "${qjs_macos_core}")
        set(_qjs_talaria_abi_args --abi-header
                                  "${qjs_macos_abi_dir}/interpreter-private-abi-values.h")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64" AND DEFINED qjs_android_x86_core)
        set(_qjs_talaria_core_dep "${qjs_android_x86_core}")
        set(_qjs_talaria_abi_args --abi-header
                                  "${qjs_android_x86_abi_dir}/interpreter-private-abi-values.h")
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64" AND DEFINED qjs_win64_core)
        set(_qjs_talaria_core_dep "${qjs_win64_core}")
        set(_qjs_talaria_abi_args --abi-header
                                  "${qjs_win64_abi_dir}/interpreter-private-abi-values.h")
    elseif(
        (QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64"
         OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64"
         OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64")
        AND DEFINED qjs_arm_vm_core)
        set(_qjs_talaria_core_dep "${qjs_arm_vm_core}")
        set(_qjs_talaria_abi_args --abi-header "${qjs_arm_vm_dir}/interpreter-private-abi.h")
    elseif(NOT QJS_ENABLE_INTERP_FRAME AND DEFINED qjs_portable_talaria_core)
        set(_qjs_talaria_core_dep "${qjs_portable_talaria_core}")
    endif()

    if(QJS_ENABLE_TALARIA_AOT
       AND NOT _qjs_talaria_core_dep STREQUAL ""
       AND CMAKE_SIZEOF_VOID_P EQUAL 8
       AND (NOT QJS_USE_PREGEN_ASM OR NOT QJS_ENABLE_INTERP_FRAME)
       AND (NOT CMAKE_CROSSCOMPILING OR CMAKE_CROSSCOMPILING_EMULATOR)
       AND NOT EMSCRIPTEN
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI"
       AND NOT IOS
       AND NOT TVOS
       AND NOT WATCHOS
       AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/talaria/package.json")
        find_program(
            QJS_NODE_EXECUTABLE
            NAMES node nodejs
            NO_CMAKE_FIND_ROOT_PATH)
        find_program(
            QJS_NPM_EXECUTABLE
            NAMES npm.cmd npm
            NO_CMAKE_FIND_ROOT_PATH)
        if(QJS_NODE_EXECUTABLE AND QJS_NPM_EXECUTABLE)
            set(_qjs_talaria_aot_ready TRUE)
        else()
            message(
                WARNING
                    "QJS_ENABLE_TALARIA_AOT=ON requested, but node/npm were not found; building qjsc without --aot"
            )
        endif()
    endif()

    if(_qjs_talaria_aot_ready)
        set(talaria_vendor_dir "${CMAKE_CURRENT_SOURCE_DIR}/src/talaria")
        set(talaria_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/talaria")
        set(talaria_npm_stamp "${talaria_gen_dir}/npm-install.stamp")
        set(talaria_self_js "${talaria_gen_dir}/talaria_self_aot.mjs")
        set(talaria_self_c "${talaria_gen_dir}/talaria_self_kernels.c")
        set(talaria_qbc_c "${talaria_gen_dir}/talaria_qbc.c")

        add_custom_command(
            OUTPUT "${talaria_npm_stamp}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${talaria_gen_dir}"
            COMMAND
                "${QJS_NODE_EXECUTABLE}" "${talaria_vendor_dir}/scripts/npm_install.mjs"
                --vendor-dir "${talaria_vendor_dir}" --npm "${QJS_NPM_EXECUTABLE}" --stamp
                "${talaria_npm_stamp}"
            DEPENDS "${talaria_vendor_dir}/package.json"
                    "${talaria_vendor_dir}/scripts/npm_install.mjs"
            WORKING_DIRECTORY "${talaria_vendor_dir}"
            COMMENT "Install vm/src/talaria npm dependencies (npm install)"
            VERBATIM)

        add_custom_command(
            OUTPUT "${talaria_self_js}" "${talaria_self_c}"
            COMMAND
                "${QJS_NODE_EXECUTABLE}" "${talaria_vendor_dir}/scripts/bootstrap_self_aot.mjs"
                --vendor-dir "${talaria_vendor_dir}" ${_qjs_talaria_abi_args} --out-js
                "${talaria_self_js}" --out-c "${talaria_self_c}"
            DEPENDS "${talaria_npm_stamp}"
                    "${_qjs_talaria_core_dep}"
                    "${talaria_vendor_dir}/scripts/bootstrap_self_aot.mjs"
                    "${talaria_vendor_dir}/src/compiler.mjs"
                    "${talaria_vendor_dir}/src/tbc_emit.mjs"
                    "${talaria_vendor_dir}/src/core/ir.mjs"
                    "${talaria_vendor_dir}/src/core/dfg_passes.mjs"
            COMMENT
                "Self-compile vm/src/talaria with Node into Talaria AOT JS + Zero-Frame C kernels"
            VERBATIM)

        add_executable(qjsc_bootstrap EXCLUDE_FROM_ALL "${QJS_UPSTREAM_DIR}/qjsc.c")
        add_qjs_libc_if_needed(qjsc_bootstrap)
        add_static_if_needed(qjsc_bootstrap)
        target_compile_definitions(qjsc_bootstrap PRIVATE ${qjs_defines})
        target_link_libraries(qjsc_bootstrap PRIVATE qjs)

        add_custom_command(
            OUTPUT "${talaria_qbc_c}"
            COMMAND
                "${CMAKE_COMMAND}" -E env "ASAN_OPTIONS=detect_stack_use_after_return=0"
                ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:qjsc_bootstrap>" -m -s -N
                qjsc_talaria -o "${talaria_qbc_c}" "${talaria_self_js}"
            DEPENDS qjsc_bootstrap "${talaria_self_js}"
            COMMENT "Compile self-hosted Talaria AOT bundle into talaria_qbc.c (.qbc C array)"
            VERBATIM)

        set_source_files_properties("${talaria_self_c}" "${talaria_qbc_c}" PROPERTIES GENERATED
                                                                                      TRUE)
        if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
            set_source_files_properties(
                "${talaria_self_c}" PROPERTIES COMPILE_OPTIONS
                                               "/wd4100;/wd4101;/wd4102;/wd4189;/wd4505")
        elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
            set_source_files_properties(
                "${talaria_self_c}"
                PROPERTIES
                    COMPILE_OPTIONS
                    "-Wno-unused-parameter;-Wno-unused-label;-Wno-unused-function;-Wno-unused-variable"
            )
        else()
            set_source_files_properties(
                "${talaria_self_c}"
                PROPERTIES
                    COMPILE_OPTIONS
                    "-Wno-unused-parameter;-Wno-unused-label;-Wno-unused-function;-Wno-unused-variable;-Wno-misleading-indentation"
            )
        endif()

        add_executable(qjsc "${QJS_UPSTREAM_DIR}/qjsc.c" "${talaria_qbc_c}" "${talaria_self_c}")
        add_qjs_libc_if_needed(qjsc)
        add_static_if_needed(qjsc)
        target_compile_definitions(qjsc PRIVATE ${qjs_defines} QJS_HAS_TALARIA_AOT=1)
        target_include_directories(qjsc PRIVATE "${QJS_UPSTREAM_DIR}")
        target_link_libraries(qjsc PRIVATE qjs)
    else()
        add_executable(qjsc "${QJS_UPSTREAM_DIR}/qjsc.c")
        add_qjs_libc_if_needed(qjsc)
        add_static_if_needed(qjsc)
        target_compile_definitions(qjsc PRIVATE ${qjs_defines})
        target_link_libraries(qjsc PRIVATE qjs)
    endif()

    set(qjs_cli_source "${QJS_UPSTREAM_DIR}/qjs.c")
    set(qjs_cli_gen "${CMAKE_CURRENT_BINARY_DIR}/generated/cli/qjs.c")
    if(QJS_DEBUGGER)
        if(QJS_USE_PREGEN_ASM AND QJS_ENABLE_INTERP_FRAME)
            if(NOT QJS_PREGEN_HAS_CLI)
                message(
                    FATAL_ERROR
                        "Pregen bundle manifest missing generated/cli/qjs.c required for QJS_DEBUGGER=ON"
                )
            endif()
        else()
            find_package(Python3 REQUIRED COMPONENTS Interpreter)
            add_custom_command(
                OUTPUT "${qjs_cli_gen}" "${CMAKE_CURRENT_BINARY_DIR}/generated/cli/QJS-CLI.json"
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/backports/qjs_cli.py" --source-root
                    "${CMAKE_CURRENT_SOURCE_DIR}" --build-root "${CMAKE_CURRENT_BINARY_DIR}"
                DEPENDS "${QJS_UPSTREAM_DIR}/qjs.c"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/backports/qjs_cli.py"
                        "${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/inspect-spec.h"
                        "${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/qjs-cli-inspect.inc"
                COMMENT "Generate CLI inspector overlay (generated/cli/qjs.c)"
                VERBATIM)
        endif()
        set(qjs_cli_source "${qjs_cli_gen}")
        set_source_files_properties(
            "${qjs_cli_gen}"
            PROPERTIES
                OBJECT_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/inspect-spec.h;${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/qjs-cli-inspect.inc"
        )
    elseif(QJS_USE_PREGEN_ASM AND QJS_ENABLE_INTERP_FRAME)
        if(QJS_PREGEN_HAS_CLI)
            set(qjs_cli_source "${qjs_cli_gen}")
            set_source_files_properties(
                "${qjs_cli_gen}"
                PROPERTIES
                    OBJECT_DEPENDS
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/inspect-spec.h;${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/qjs-cli-inspect.inc"
            )
        endif()
    else()
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_FOUND)
            add_custom_command(
                OUTPUT "${qjs_cli_gen}" "${CMAKE_CURRENT_BINARY_DIR}/generated/cli/QJS-CLI.json"
                COMMAND
                    "${Python3_EXECUTABLE}" -B
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/backports/qjs_cli.py" --source-root
                    "${CMAKE_CURRENT_SOURCE_DIR}" --build-root "${CMAKE_CURRENT_BINARY_DIR}"
                DEPENDS "${QJS_UPSTREAM_DIR}/qjs.c"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/backports/qjs_cli.py"
                        "${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/inspect-spec.h"
                        "${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/qjs-cli-inspect.inc"
                COMMENT "Generate CLI inspector overlay (generated/cli/qjs.c)"
                VERBATIM)
            set(qjs_cli_source "${qjs_cli_gen}")
            set_source_files_properties(
                "${qjs_cli_gen}"
                PROPERTIES
                    OBJECT_DEPENDS
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/inspect-spec.h;${CMAKE_CURRENT_SOURCE_DIR}/src/common/debug/qjs-cli-inspect.inc"
            )
        endif()
    endif()
    add_executable(qjs_exe "${QJS_UPSTREAM_DIR}/gen/repl.c" "${QJS_UPSTREAM_DIR}/gen/standalone.c"
                           "${qjs_cli_source}")
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        # Match upstream CMakeLists.txt (2 MiB): stack_top must exceed
        # JS_DEFAULT_STACK_SIZE (1 MiB) so update_stack_limit() keeps a non-zero
        # linear-memory stack guard instead of disabling stack overflow checks.
        target_link_options(qjs_exe PRIVATE -Wl,-z,stack-size=2097152)
    endif()
    add_qjs_libc_if_needed(qjs_exe)
    add_static_if_needed(qjs_exe)
    set_target_properties(
        qjs_exe
        PROPERTIES OUTPUT_NAME "qjs"
                   PDB_NAME "qjs_cli"
                   COMPILE_PDB_NAME "qjs_cli")
    target_compile_definitions(qjs_exe PRIVATE ${qjs_defines})
    target_link_libraries(qjs_exe PRIVATE qjs)
    set(_qjs_cli_sanitizers "")
    if(QJS_ENABLE_ASAN)
        list(APPEND _qjs_cli_sanitizers "asan")
    endif()
    if(QJS_ENABLE_MSAN)
        list(APPEND _qjs_cli_sanitizers "msan")
    endif()
    if(QJS_ENABLE_TSAN)
        list(APPEND _qjs_cli_sanitizers "tsan")
    endif()
    if(QJS_ENABLE_UBSAN)
        if(CMAKE_SYSTEM_NAME STREQUAL "WASI"
           OR EMSCRIPTEN
           OR (ANDROID
               AND QJS_SANITIZE_NATIVE_VM
               AND NOT QJS_ENABLE_ASAN))
            list(APPEND _qjs_cli_sanitizers "ubsan-trap")
        else()
            list(APPEND _qjs_cli_sanitizers "ubsan")
        endif()
    endif()
    if(_qjs_cli_sanitizers)
        string(JOIN "+" _qjs_cli_sanitizer ${_qjs_cli_sanitizers})
    else()
        set(_qjs_cli_sanitizer "none")
    endif()
    # Compile a tiny private non-linked probe object with the exact active config flags
    # so qjs-cli-build-receipt.json reflects the true preprocessed backend (handling
    # per-config flags and multi-token -D macros without affecting qjs_exe bytes or SDK).
    add_library(qjs_cli_backend_probe OBJECT src/common/internal/cli-backend-probe.c)
    target_include_directories(qjs_cli_backend_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                             "${QJS_UPSTREAM_DIR}")
    target_compile_definitions(qjs_cli_backend_probe PRIVATE ${qjs_defines})
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        # Override explicit -flto / -flto=thin in CMAKE_C_FLAGS so the private non-linked
        # probe object is always emitted as a plain object (never LLVM/GCC bitcode).
        target_compile_options(qjs_cli_backend_probe PRIVATE -fno-lto)
    elseif(MSVC)
        target_compile_options(qjs_cli_backend_probe PRIVATE /GL-)
    endif()
    set_target_properties(
        qjs_cli_backend_probe
        PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                   INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF
                   INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL OFF
                   INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)
    add_dependencies(qjs_exe qjs_cli_backend_probe)
    set_property(
        TARGET qjs_exe
        APPEND
        PROPERTY LINK_DEPENDS "$<TARGET_OBJECTS:qjs_cli_backend_probe>"
                 "${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/WriteCliBuildReceipt.cmake")
    add_custom_command(
        TARGET qjs_exe
        POST_BUILD
        COMMAND
            "${CMAKE_COMMAND}" "-DFILE=$<TARGET_FILE:qjs_exe>"
            "-DPROBE_OBJ=$<TARGET_OBJECTS:qjs_cli_backend_probe>"
            "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/qjs-cli-build-receipt.json"
            "-DBACKEND=${QJS_FRAME_BACKEND_EFFECTIVE}" "-DSANITIZER=${_qjs_cli_sanitizer}"
            "-DHYBRID_GC=$<BOOL:${QJS_HYBRID_GC}>" "-DSYSTEM_NAME=${CMAKE_SYSTEM_NAME}"
            "-DBUILD_TYPE=$<CONFIG>" -P
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/WriteCliBuildReceipt.cmake"
        VERBATIM)
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
        set(qjs_macos_arm64_order_file
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm64/macos/hot-order.txt")
        target_link_options(qjs_exe PRIVATE "LINKER:-order_file,${qjs_macos_arm64_order_file}")
        set_property(
            TARGET qjs_exe
            APPEND
            PROPERTY LINK_DEPENDS "${qjs_macos_arm64_order_file}")
    endif()
    if(qjs_cli_source STREQUAL qjs_cli_gen OR QJS_DEBUGGER)
        target_include_directories(qjs_exe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    if(QJS_DEBUGGER)
        target_link_libraries(qjs_exe PRIVATE quickjs-turbo::qjs-cdp)
    endif()
    if(NOT WIN32)
        set_target_properties(qjs_exe PROPERTIES ENABLE_EXPORTS TRUE)
    endif()
endif()

# WASI Reactor
#

if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    option(QJS_WASI_REACTOR "Build WASI reactor (exports library functions, no _start)" OFF)
    if(QJS_WASI_REACTOR)
        add_executable(qjs_wasi "${QJS_UPSTREAM_DIR}/quickjs-libc.c"
                                "${QJS_UPSTREAM_DIR}/qjs-wasi-reactor.c")
        target_include_directories(qjs_wasi PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                    "${QJS_UPSTREAM_DIR}")
        qjs_apply_declared_backports(qjs_wasi)
        set_target_properties(qjs_wasi PROPERTIES OUTPUT_NAME "qjs" SUFFIX ".wasm")
        target_compile_definitions(qjs PRIVATE BUILDING_QJS_SHARED)
        target_compile_definitions(qjs_wasi PRIVATE ${qjs_defines} BUILDING_QJS_SHARED)
        target_link_libraries(qjs_wasi qjs)
        if(QJS_DEBUGGER)
            target_link_libraries(qjs_wasi qjs-wasi-cdp)
            # Pull wasi-cdp-bridge.c.o out of libqjs-wasi-cdp.a so the shipped
            # WASI Reactor exports all 9 QJS_WasmCdp* functions and imports the
            # 2 env.qjs_cdp_host_* callbacks without modifying upstream qjs-wasi-reactor.c.
            target_link_options(qjs_wasi PRIVATE -Wl,--undefined=QJS_WasmCdpAttach)
        endif()
        target_link_options(
            qjs_wasi
            PRIVATE
            -mexec-model=reactor
            # Export all symbols with default visibility (JS_EXTERN functions)
            -Wl,--export-dynamic
            # Memory management (libc symbols need explicit export)
            -Wl,--export=malloc
            -Wl,--export=free
            -Wl,--export=realloc
            -Wl,--export=calloc)
    endif()
endif()

if(QJS_BUILD_CLI)
    if(QJS_BUILD_CLI_WITH_MIMALLOC OR QJS_BUILD_CLI_WITH_STATIC_MIMALLOC)
        find_package(mimalloc REQUIRED)
        target_compile_definitions(qjs_exe PRIVATE QJS_USE_MIMALLOC)
        # Upstream mimalloc doesn't provide a way to know if both libraries are supported.
        if(QJS_BUILD_CLI_WITH_STATIC_MIMALLOC)
            target_link_libraries(qjs_exe PRIVATE mimalloc-static)
        else()
            target_link_libraries(qjs_exe PRIVATE mimalloc)
        endif()
    endif()

    # Test262 runner
    #

    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        add_executable(run-test262 tests/wasm/wasi_run_test262.c)
        add_qjs_libc_if_needed(run-test262)
        target_include_directories(run-test262 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                       "${QJS_UPSTREAM_DIR}")
        target_compile_definitions(run-test262 PRIVATE ${qjs_defines})
        if(QJS_WASM_JIT_EFFECTIVE)
            target_compile_definitions(run-test262 PRIVATE QJS_WASM_JIT=1)
        endif()
        target_link_libraries(run-test262 PRIVATE qjs)
        target_link_options(run-test262 PRIVATE -Wl,-z,stack-size=2097152)
    elseif(NOT EMSCRIPTEN)
        add_executable(run-test262 "${QJS_UPSTREAM_DIR}/run-test262.c")
        add_qjs_libc_if_needed(run-test262)
        target_compile_definitions(run-test262 PRIVATE ${qjs_defines})
        target_link_libraries(run-test262 PRIVATE qjs)
    endif()
    if(_qjs_talaria_aot_ready
       AND TARGET qjsc
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI"
       AND NOT EMSCRIPTEN)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(_qjs_aot_emu_joined "")
        if(CMAKE_CROSSCOMPILING_EMULATOR)
            string(JOIN "|" _qjs_aot_emu_joined ${CMAKE_CROSSCOMPILING_EMULATOR})
        endif()
        set(_qjs_aot_cl_rt "")
        if(MSVC AND CMAKE_MSVC_RUNTIME_LIBRARY)
            set(_qjs_aot_cl_rt "${CMAKE_MSVC_RUNTIME_LIBRARY}")
        endif()
        set(QJS_TEST262_DIR
            "${QJS_UPSTREAM_DIR}/test262"
            CACHE PATH "Path to Test262 corpus for AOT precompilation")
        set(_qjs_aot_t262_bundle
            "${CMAKE_CURRENT_BINARY_DIR}/generated/talaria/aot_test262_bundle.c")
        add_custom_command(
            OUTPUT "${_qjs_aot_t262_bundle}"
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/gen_aot_harness.py" --qjsc
                "$<TARGET_FILE:qjsc>" --output "${_qjs_aot_t262_bundle}" --stress-admission
                --emulator "${_qjs_aot_emu_joined}" --js-dir "${QJS_UPSTREAM_DIR}/tests"
                --test262-dir "${QJS_TEST262_DIR}"
            DEPENDS qjsc "${CMAKE_CURRENT_SOURCE_DIR}/tools/common/gen_aot_harness.py"
            COMMENT "Precompile upstream QuickJS & Test262 AOT kernels via self-hosted qjsc"
            VERBATIM)
        set_source_files_properties("${_qjs_aot_t262_bundle}" PROPERTIES GENERATED TRUE)
        add_executable(aot-run-test262 "${QJS_UPSTREAM_DIR}/run-test262.c"
                                       "${_qjs_aot_t262_bundle}")
        add_qjs_libc_if_needed(aot-run-test262)
        target_include_directories(aot-run-test262 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                           "${QJS_UPSTREAM_DIR}")
        target_compile_definitions(aot-run-test262 PRIVATE ${qjs_defines}
                                                           QJS_AOT_SHIM_MODE_TEST262=1)
        if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(
                aot-run-test262
                PRIVATE
                    "$<$<COMPILE_LANGUAGE:C>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/tests/common/aot_harness_shim.h>"
            )
        elseif(WIN32)
            target_compile_options(
                aot-run-test262
                PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/common/aot_harness_shim.h")
        endif()
        target_link_libraries(aot-run-test262 PRIVATE qjs)
    endif()

    # Interrupt test
    #

    if(NOT CMAKE_SYSTEM_NAME STREQUAL "WASI" AND NOT EMSCRIPTEN)
        add_executable(api-test "${QJS_UPSTREAM_DIR}/api-test.c")
        target_compile_definitions(api-test PRIVATE ${qjs_defines})
        target_link_libraries(api-test PRIVATE qjs)
        add_qjs_libc_if_needed(api-test)
    endif()

    if(qjs_use_turbo_regexp)
        add_executable(
            lre-test "${QJS_UPSTREAM_DIR}/lre-test.c" src/common/regexp/libregexp.c
                     src/common/regexp/unicode/regexp-unicode.c "${QJS_UPSTREAM_DIR}/libunicode.c")
        target_include_directories(lre-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                    "${QJS_UPSTREAM_DIR}")
    else()
        add_executable(lre-test "${QJS_UPSTREAM_DIR}/lre-test.c" "${QJS_UPSTREAM_DIR}/libregexp.c"
                                "${QJS_UPSTREAM_DIR}/libunicode.c")
        target_include_directories(lre-test PRIVATE "${QJS_UPSTREAM_DIR}")
    endif()
    target_compile_definitions(lre-test PRIVATE ${qjs_defines})
    if(TARGET Threads::Threads
       AND NOT WIN32
       AND NOT EMSCRIPTEN
       AND NOT ANDROID
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_libraries(lre-test PRIVATE Threads::Threads)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        if(QJS_WASM_SIMD128)
            target_compile_options(lre-test PRIVATE -msimd128)
        endif()
        target_link_options(lre-test PRIVATE -Wl,-z,stack-size=1048576)
    endif()

    # Unicode generator
    #

    # Note: do not link libunicode.c here, it needs the generated libunicode-table.h,
    # which would make it impossible to regenerate the table from scratch.
    add_executable(unicode_gen EXCLUDE_FROM_ALL "${QJS_UPSTREAM_DIR}/unicode_gen.c")
    target_include_directories(unicode_gen PRIVATE "${QJS_UPSTREAM_DIR}")
    target_compile_definitions(unicode_gen PRIVATE ${qjs_defines})

    add_executable(function_source "${QJS_UPSTREAM_DIR}/gen/function_source.c")
    add_qjs_libc_if_needed(function_source)
    target_include_directories(function_source PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                       "${QJS_UPSTREAM_DIR}")
    target_compile_definitions(function_source PRIVATE ${qjs_defines})
    target_link_libraries(function_source PRIVATE qjs)
    if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
        target_link_options(function_source PRIVATE -Wl,-z,stack-size=1048576)
    endif()
endif()

# Examples
#

if(QJS_BUILD_EXAMPLES)
    if(WIN32 AND NOT (QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY"))
        message(
            AUTHOR_WARNING
                "Binary modules used with static qjs on Windows. There might be\n"
                "runtime errors when the module is used due to two copies of qjs\n" "in memory.\n"
                "Please use \"-DBUILD_SHARED_LIBS=true\" if possible.")
    endif()

    add_executable(hello "${QJS_UPSTREAM_DIR}/gen/hello.c")
    add_qjs_libc_if_needed(hello)
    target_include_directories(hello PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${QJS_UPSTREAM_DIR}")
    target_compile_definitions(hello PRIVATE ${qjs_defines})
    target_link_libraries(hello PRIVATE qjs)

    add_executable(hello_module "${QJS_UPSTREAM_DIR}/gen/hello_module.c")
    add_qjs_libc_if_needed(hello_module)
    target_include_directories(hello_module PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                                    "${QJS_UPSTREAM_DIR}")
    target_compile_definitions(hello_module PRIVATE ${qjs_defines})
    target_link_libraries(hello_module PRIVATE qjs)

    add_library(fib MODULE "${QJS_UPSTREAM_DIR}/examples/fib.c")
    set_target_properties(fib PROPERTIES PREFIX "")
    target_link_libraries(fib PRIVATE qjs_module_lib)
    if(APPLE)
        target_link_options(fib PRIVATE -undefined dynamic_lookup)
    endif()

    add_library(point MODULE "${QJS_UPSTREAM_DIR}/examples/point.c")
    set_target_properties(point PROPERTIES PREFIX "")
    target_link_libraries(point PRIVATE qjs_module_lib)
    if(APPLE)
        target_link_options(point PRIVATE -undefined dynamic_lookup)
    endif()

    add_executable(test_fib "${QJS_UPSTREAM_DIR}/gen/test_fib.c")
    add_qjs_libc_if_needed(test_fib)
    target_include_directories(test_fib PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${QJS_UPSTREAM_DIR}")
    target_compile_definitions(test_fib PRIVATE ${qjs_defines})
    target_link_libraries(test_fib PRIVATE qjs)
    # Loads fib.so which depends on symbols from libqjs.
    set_target_properties(test_fib PROPERTIES ENABLE_EXPORTS TRUE)
endif()

# Install target
#

if(QJS_ENABLE_INSTALL)
    file(STRINGS "${QJS_UPSTREAM_DIR}/quickjs.h" quickjs_h REGEX QJS_VERSION)
    string(REGEX MATCH "QJS_VERSION_MAJOR ([0-9]*)" _ "${quickjs_h}")
    set(QJS_VERSION_MAJOR ${CMAKE_MATCH_1})
    string(REGEX MATCH "QJS_VERSION_MINOR ([0-9]*)" _ "${quickjs_h}")
    set(QJS_VERSION_MINOR ${CMAKE_MATCH_1})
    string(REGEX MATCH "QJS_VERSION_PATCH ([0-9]*)" _ "${quickjs_h}")
    set(QJS_VERSION_PATCH ${CMAKE_MATCH_1})
    set_target_properties(
        qjs PROPERTIES VERSION ${QJS_VERSION_MAJOR}.${QJS_VERSION_MINOR}.${QJS_VERSION_PATCH}
                       SOVERSION ${QJS_VERSION_MAJOR})
    install(FILES "${QJS_UPSTREAM_DIR}/quickjs.h" "${CMAKE_CURRENT_SOURCE_DIR}/quickjs-turbo.h"
                  "${CMAKE_CURRENT_SOURCE_DIR}/quickjs-turbo-debug.h"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    if(QJS_BUILD_LIBC
       OR (QJS_BUILD_CLI
           AND NOT IOS
           AND NOT TVOS
           AND NOT WATCHOS
          ))
        install(FILES "${QJS_UPSTREAM_DIR}/quickjs-libc.h" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    endif()
    if(QJS_BUILD_CLI
       AND NOT IOS
       AND NOT TVOS
       AND NOT WATCHOS)
        if(QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY"
           AND NOT WIN32
           AND NOT EMSCRIPTEN
           AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
            if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
                set(_qjs_cli_install_rpath "${CMAKE_INSTALL_LIBDIR}")
            else()
                if(IS_ABSOLUTE "${CMAKE_INSTALL_BINDIR}")
                    set(_qjs_cli_bindir_abs "${CMAKE_INSTALL_BINDIR}")
                else()
                    set(_qjs_cli_bindir_abs "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}")
                endif()
                file(RELATIVE_PATH _qjs_cli_bin_to_lib "${_qjs_cli_bindir_abs}"
                     "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}")
                string(REGEX REPLACE "/$" "" _qjs_cli_bin_to_lib "${_qjs_cli_bin_to_lib}")
                if(APPLE)
                    set(_qjs_cli_install_rpath "@loader_path/${_qjs_cli_bin_to_lib}")
                else()
                    set(_qjs_cli_install_rpath "\$ORIGIN/${_qjs_cli_bin_to_lib}")
                endif()
            endif()
            set_property(
                TARGET qjs_exe qjsc
                APPEND
                PROPERTY INSTALL_RPATH "${_qjs_cli_install_rpath}")
        endif()
        install(TARGETS qjs_exe RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(TARGETS qjsc RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
    install(
        TARGETS qjs
        EXPORT qjsTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(
        EXPORT qjsTargets
        FILE qjsTargets.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/qjs)
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/qjsConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/qjsConfig.cmake"
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/qjs)
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/qjsConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/qjsConfig.cmake"
                  "${CMAKE_CURRENT_BINARY_DIR}/qjsConfigVersion.cmake"
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/qjs)
    install(
        TARGETS qjs
        EXPORT quickjs-turboTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    if(NOT QJS_BUILD_LIBC
       AND QJS_BUILD_CLI
       AND NOT IOS
       AND NOT TVOS
       AND NOT WATCHOS)
        install(
            TARGETS qjs-libc
            EXPORT quickjs-turboTargets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    if(QJS_DEBUGGER)
        install(
            TARGETS qjs-cdp-core qjs-cdp
            EXPORT quickjs-turboTargets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
        if(TARGET qjs-wasi-cdp)
            install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/wasm/wasi-cdp-bridge.h"
                    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
            install(
                TARGETS qjs-wasi-cdp
                EXPORT quickjs-turboTargets
                RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
                LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
                ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
        endif()
    endif()
    install(
        EXPORT quickjs-turboTargets
        FILE quickjs-turboTargets.cmake
        NAMESPACE quickjs-turbo::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/quickjs-turbo)
    set(QJS_TURBO_EXE_SUFFIX "${CMAKE_EXECUTABLE_SUFFIX}")
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/quickjs-turboConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turboConfig.cmake"
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/quickjs-turbo)
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turboConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turboConfig.cmake"
                  "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turboConfigVersion.cmake"
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/quickjs-turbo)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" QJS_TURBO_PC_VERSION)
    string(STRIP "${QJS_TURBO_PC_VERSION}" QJS_TURBO_PC_VERSION)
    if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
        set(QJS_TURBO_PC_PREFIX "${CMAKE_INSTALL_PREFIX}")
        set(QJS_TURBO_PC_LIBDIR "${CMAKE_INSTALL_LIBDIR}")
    else()
        file(RELATIVE_PATH _qjs_pc_prefix_rel
             "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/pkgconfig"
             "${CMAKE_CURRENT_BINARY_DIR}")
        string(REGEX REPLACE "/$" "" _qjs_pc_prefix_rel "${_qjs_pc_prefix_rel}")
        set(QJS_TURBO_PC_PREFIX "\${pcfiledir}/${_qjs_pc_prefix_rel}")
        set(QJS_TURBO_PC_LIBDIR "\${exec_prefix}/${CMAKE_INSTALL_LIBDIR}")
    endif()
    if(IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
        set(QJS_TURBO_PC_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}")
    else()
        set(QJS_TURBO_PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
    endif()
    if(IS_ABSOLUTE "${CMAKE_INSTALL_BINDIR}")
        set(QJS_TURBO_PC_BINDIR "${CMAKE_INSTALL_BINDIR}")
    else()
        set(QJS_TURBO_PC_BINDIR "\${exec_prefix}/${CMAKE_INSTALL_BINDIR}")
    endif()
    set(_qjs_pc_dep_libs "")
    foreach(_qjs_lib IN LISTS qjs_libs)
        if(_qjs_lib STREQUAL "")
            continue()
        elseif(CMAKE_SYSTEM_NAME STREQUAL "WASI" AND _qjs_lib STREQUAL "dl")
            continue()
        elseif(_qjs_lib MATCHES "^-")
            list(APPEND _qjs_pc_dep_libs "${_qjs_lib}")
        else()
            list(APPEND _qjs_pc_dep_libs "-l${_qjs_lib}")
        endif()
    endforeach()
    if((QJS_DEBUGGER OR QJS_BASELINE_JIT_EFFECTIVE)
       AND NOT WIN32
       AND NOT EMSCRIPTEN
       AND NOT ANDROID
       AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
        # Modern glibc >= 2.34 leaves CMAKE_THREAD_LIBS_INIT empty, but libqjs.a
        # still references pthread_* symbols when QJS_DEBUGGER=ON or Baseline JIT
        # is enabled. Emit -lpthread explicitly so the installed .pc file also
        # links cleanly on glibc < 2.34, musl, and BSD consumers.
        list(APPEND _qjs_pc_dep_libs "-lpthread")
    endif()
    if(_qjs_pc_dep_libs)
        list(REMOVE_DUPLICATES _qjs_pc_dep_libs)
    endif()
    string(JOIN " " _qjs_pc_dep_libs_str ${_qjs_pc_dep_libs})
    set(QJS_TURBO_PC_CFLAGS "")
    if(QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY")
        string(APPEND QJS_TURBO_PC_CFLAGS " -DUSING_QJS_SHARED")
    endif()
    if(QJS_DEBUGGER)
        string(APPEND QJS_TURBO_PC_CFLAGS " -DQJS_DEBUGGER")
    endif()
    if(BUILD_SHARED_LIBS)
        set(QJS_TURBO_PC_LIBS "")
        set(QJS_TURBO_PC_LIBS_PRIVATE "${_qjs_pc_dep_libs_str}")
    else()
        if(_qjs_pc_dep_libs_str STREQUAL "")
            set(QJS_TURBO_PC_LIBS "")
        else()
            set(QJS_TURBO_PC_LIBS " ${_qjs_pc_dep_libs_str}")
        endif()
        set(QJS_TURBO_PC_LIBS_PRIVATE "")
    endif()
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/quickjs-turbo.pc.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo.pc" @ONLY)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo.pc"
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
    if(QJS_BUILD_LIBC
       OR (QJS_BUILD_CLI
           AND NOT IOS
           AND NOT TVOS
           AND NOT WATCHOS
          ))
        if(QJS_BUILD_LIBC)
            set(QJS_TURBO_LIBC_PC_LIBS "")
            set(QJS_TURBO_LIBC_PC_CFLAGS " -DQJS_BUILD_LIBC")
        else()
            set(QJS_TURBO_LIBC_PC_LIBS "-L\${libdir} -lqjs-libc")
            if(WIN32 AND QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY")
                set(QJS_TURBO_LIBC_PC_CFLAGS " -DQUICKJS_NG_BUILD")
            else()
                set(QJS_TURBO_LIBC_PC_CFLAGS "")
            endif()
        endif()
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/quickjs-turbo-libc.pc.in"
                       "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo-libc.pc" @ONLY)
        install(FILES "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo-libc.pc"
                DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
    endif()
    if(QJS_DEBUGGER)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/quickjs-turbo-cdp.pc.in"
                       "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo-cdp.pc" @ONLY)
        install(FILES "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo-cdp.pc"
                DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
        if(TARGET qjs-wasi-cdp)
            configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/quickjs-turbo-wasi-cdp.pc.in"
                           "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo-wasi-cdp.pc" @ONLY)
            install(FILES "${CMAKE_CURRENT_BINARY_DIR}/quickjs-turbo-wasi-cdp.pc"
                    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
        endif()
    endif()
    install(FILES "${QJS_UPSTREAM_DIR}/LICENSE" DESTINATION ${CMAKE_INSTALL_DOCDIR})
    install(DIRECTORY "${QJS_UPSTREAM_DIR}/examples" DESTINATION ${CMAKE_INSTALL_DOCDIR})
endif()

option(QJS_FRAME_BUILD_TESTS "Build and register frame integration tests" OFF)
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64")
    include(cmake/x86/linux/Install.cmake)
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64")
    include(cmake/x86/macos/Install.cmake)
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64")
    include(cmake/x86/android/Install.cmake)
endif()
if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64")
    include(cmake/arm64/Install.cmake)
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
    include(cmake/arm64/macos/Install.cmake)
elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64")
    include(cmake/arm64/android/Install.cmake)
endif()
if(QJS_ENABLE_INSTALL
   AND TARGET qjs_exe
   AND NOT QJS_USE_PREGEN_ASM
   AND QJS_FRAME_BACKEND_EFFECTIVE MATCHES "^MACOS_(ARM64|X86_64)$")
    cmake_policy(SET CMP0087 NEW)
    include(cmake/common/InstallArchiveReceipt.cmake)
endif()
if(QJS_FRAME_BUILD_TESTS)
    if(NOT QJS_BUILD_CLI)
        message(FATAL_ERROR "QJS_FRAME_BUILD_TESTS requires QJS_BUILD_CLI=ON")
    endif()
    if(QJS_DEBUGGER)
        target_compile_definitions(qjs PRIVATE QJS_DEBUGGER_TEST_PROBES=1)
        if(TARGET qjs-core)
            target_compile_definitions(qjs-core PRIVATE QJS_DEBUGGER_TEST_PROBES=1)
        endif()
    endif()
    # Internal tests may include vm/src/* headers without exposing vm/ on qjs's PUBLIC interface.
    include_directories("${CMAKE_CURRENT_SOURCE_DIR}")
    include(cmake/common/InterpreterTests.cmake)
    if(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64")
        include(cmake/arm64/InterpreterTests.cmake)
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64")
        include(cmake/arm64/macos/InterpreterTests.cmake)
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64")
        include(cmake/x86/linux/InterpreterTests.cmake)
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64")
        include(cmake/x86/macos/InterpreterTests.cmake)
    elseif(QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64")
        include(cmake/x86/android/InterpreterTests.cmake)
    elseif(
        QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WASM32_TURBO"
        OR CMAKE_SYSTEM_NAME STREQUAL "WASI"
        OR EMSCRIPTEN)
        include(cmake/wasm/InterpreterTests.cmake)
    endif()
    if(TARGET linux-argument-constructor OR TARGET aarch64-arguments-constructor)
        set(qjs_test_has_argument_counter ON)
    endif()
    include(cmake/common/OptimizationTests.cmake)
    if(QJS_BASELINE_JIT_EFFECTIVE
       AND (QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_X86_64"
            OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_X86_64"
            OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64"
            OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "WIN_X86_64"
           ))
        add_executable(tjit-test-emitter-wx tests/x86/linux/test_tjit_emitter_wx.c)
        target_compile_features(tjit-test-emitter-wx PRIVATE c_std_11)
        target_include_directories(tjit-test-emitter-wx PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME tjit-x86-emitter-wx COMMAND tjit-test-emitter-wx)
        set_tests_properties(
            tjit-x86-emitter-wx PROPERTIES LABELS "baseline-jit" PASS_REGULAR_EXPRESSION
                                           "TJIT_X86_EMITTER_WX_PASS")
    elseif(
        QJS_BASELINE_JIT_EFFECTIVE
        AND (QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "LINUX_AARCH64"
             OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "ANDROID_ARM64"
             OR QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64"))
        add_executable(tjit-test-aarch64-emitter-wx tests/arm64/linux/test_tjit_emitter_wx.c)
        target_compile_features(tjit-test-aarch64-emitter-wx PRIVATE c_std_11)
        target_include_directories(tjit-test-aarch64-emitter-wx
                                   PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${QJS_UPSTREAM_DIR}")
        target_link_libraries(tjit-test-aarch64-emitter-wx PRIVATE qjs)
        add_test(NAME tjit-aarch64-emitter-wx COMMAND tjit-test-aarch64-emitter-wx)
        set_tests_properties(
            tjit-aarch64-emitter-wx PROPERTIES LABELS "baseline-jit" PASS_REGULAR_EXPRESSION
                                               "PASS: test_tjit_emitter_aarch64_wx")
    endif()
endif()

if(_qjs_talaria_aot_ready
   AND TARGET qjsc
   AND TARGET qjs_exe)
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_qjs_talaria_libc_args)
    if(TARGET qjs-libc)
        list(APPEND _qjs_talaria_libc_args --libqjs-libc "$<TARGET_LINKER_FILE:qjs-libc>")
    endif()
    if(QJS_BUILD_LIBC)
        list(APPEND _qjs_talaria_libc_args --build-libc)
    endif()
    if(QJS_LIB_TYPE STREQUAL "SHARED_LIBRARY")
        list(
            APPEND
            _qjs_talaria_libc_args
            --shared
            --libqjs-runtime
            "$<TARGET_FILE:qjs>"
            --shlib-dir
            "$<TARGET_FILE_DIR:qjs>")
    endif()
    if(QJS_ENABLE_ASAN)
        list(APPEND _qjs_talaria_libc_args --asan)
    endif()
    if(QJS_ENABLE_UBSAN)
        list(APPEND _qjs_talaria_libc_args --ubsan)
    endif()
    if(QJS_ENABLE_TSAN)
        list(APPEND _qjs_talaria_libc_args --tsan)
    endif()
    list(APPEND _qjs_talaria_libc_args --cc-id "${CMAKE_C_COMPILER_ID}" --system-name
         "${CMAKE_SYSTEM_NAME}")
    if(MSVC AND CMAKE_MSVC_RUNTIME_LIBRARY)
        list(APPEND _qjs_talaria_libc_args "--msvc-rt=${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endif()
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        string(JOIN "|" _qjs_tlr_emu ${CMAKE_CROSSCOMPILING_EMULATOR})
        list(APPEND _qjs_talaria_libc_args "--emulator=${_qjs_tlr_emu}")
    endif()
    foreach(
        _tlr_case_spec IN
        ITEMS "self-hosted-cli:QJSC_TALARIA_AOT_SELF_HOSTED_CLI_PASS"
              "standalone-e:QJSC_TALARIA_AOT_STANDALONE_E_PASS"
              "esm-multi-module:QJSC_TALARIA_AOT_ESM_MULTI_MODULE_PASS"
              "library-no-e:QJSC_TALARIA_AOT_LIBRARY_NO_E_PASS.*live=0 bytes=0"
              "qbc-tbc-comprehensive:QJSC_TALARIA_AOT_QBC_TBC_COMPREHENSIVE_PASS.*live=0 bytes=0")
        string(REPLACE ":" ";" _tlr_parts "${_tlr_case_spec}")
        list(GET _tlr_parts 0 _tlr_case)
        list(GET _tlr_parts 1 _tlr_regex)
        set(_tlr_test_name "aot-unit-${_tlr_case}")
        add_test(
            NAME "${_tlr_test_name}"
            COMMAND
                "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/common/test_qjsc_talaria_aot.py" --qjsc
                "$<TARGET_FILE:qjsc>" --qjs "$<TARGET_FILE:qjs_exe>" --libqjs
                "$<TARGET_LINKER_FILE:qjs>" ${_qjs_talaria_libc_args} --cc "${CMAKE_C_COMPILER}"
                --upstream-dir "${QJS_UPSTREAM_DIR}" --vm-dir "${CMAKE_CURRENT_SOURCE_DIR}"
                --work-dir "${CMAKE_CURRENT_BINARY_DIR}/tests-qjsc-talaria-aot" --case
                "${_tlr_case}")
        set(_tlr_timeout 120)
        if(QJS_ENABLE_ASAN
           OR QJS_ENABLE_UBSAN
           OR QJS_ENABLE_TSAN
           OR QJS_ENABLE_GC_STRESS)
            set(_tlr_timeout 240)
        endif()
        set_tests_properties(
            "${_tlr_test_name}" PROPERTIES TIMEOUT ${_tlr_timeout} LABELS "talaria-aot;qjsc"
                                           PASS_REGULAR_EXPRESSION "${_tlr_regex}")
        if(QJS_ENABLE_ASAN AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
            set_property(
                TEST "${_tlr_test_name}"
                APPEND
                PROPERTY
                    ENVIRONMENT_MODIFICATION
                    "ASAN_OPTIONS=string_prepend:detect_stack_use_after_return=0:allocator_may_return_null=1:"
            )
        endif()
    endforeach()
endif()

if(QJS_ENABLE_INSTALL
   AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
   AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/docs/architecture/arm64/LINUX-AARCH64-HARDWARE.md"
            DESTINATION "${CMAKE_INSTALL_DOCDIR}")
endif()

option(QJS_AARCH64_BUILD_ABI_CHECKS
       "Build standalone Linux AArch64 ABI foundation checks (not a native VM)" OFF)
if(QJS_AARCH64_BUILD_ABI_CHECKS)
    include(cmake/arm64/ABI.cmake)
endif()
