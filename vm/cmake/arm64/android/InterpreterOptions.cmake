# Android ARM64 (arm64-v8a, NDK Clang + Bionic ELF64) native backend options.
# AUTO falls back safely to PORTABLE on unsupported toolchains, shared libraries
# or sanitizers; explicit ANDROID_ARM64 fails fast.
set(frame_unavailable "")
string(TOUPPER "${CMAKE_BUILD_TYPE}" _qjs_android_build_type_upper)
set(_qjs_android_active_c_flags "${CMAKE_C_FLAGS}")
if(_qjs_android_build_type_upper AND DEFINED CMAKE_C_FLAGS_${_qjs_android_build_type_upper})
    set(_qjs_android_active_c_flags
        "${_qjs_android_active_c_flags} ${CMAKE_C_FLAGS_${_qjs_android_build_type_upper}}")
endif()
set(_qjs_android_arm64_all_flags
    "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_DEBUG} ${CMAKE_C_FLAGS_RELEASE} ${CMAKE_C_FLAGS_RELWITHDEBINFO} ${CMAKE_C_FLAGS_MINSIZEREL} ${CMAKE_EXE_LINKER_FLAGS}"
)
if(NOT ANDROID
   OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR NOT CMAKE_C_COMPILER_ID MATCHES "Clang"
   OR (NOT QJS_USE_PREGEN_ASM AND NOT CMAKE_GENERATOR STREQUAL "Ninja")
   OR CMAKE_VERSION VERSION_LESS 3.20)
    set(frame_unavailable
        "ANDROID_ARM64 requires Android NDK Clang LP64 (arm64-v8a), CMake 3.20+ and Ninja")
elseif(NOT QJS_PROPERTY_IC)
    set(frame_unavailable
        "ANDROID_ARM64 requires QJS_PROPERTY_IC=ON (disable IC with QJS_FRAME_BACKEND=PORTABLE or AUTO)"
    )
elseif(
    CMAKE_CONFIGURATION_TYPES
    OR _qjs_android_build_type_upper STREQUAL "DEBUG"
    OR _qjs_android_active_c_flags MATCHES "(^|[ \t])-D(DUMP_LEAKS|ENABLE_DUMPS)(=|[ \t]|$)")
    set(frame_unavailable
        "ANDROID_ARM64 requires a non-Debug Release/RelWithDebInfo/MinSizeRel layout (sizeof(JSString)==24 without ENABLE_DUMPS/DUMP_LEAKS)"
    )
elseif(
    BUILD_SHARED_LIBS
    OR QJS_ENABLE_ASAN
    OR QJS_ENABLE_MSAN
    OR QJS_ENABLE_TSAN
    OR (QJS_ENABLE_UBSAN
        AND NOT QJS_SANITIZE_NATIVE_VM
        AND NOT _qjs_san_native_ok)
    OR QJS_ENABLE_GC_STRESS
    OR QJS_INTERP_FRAME_DIAGNOSTICS
    OR NOT QJS_ENABLE_TURBO_CORE_OVERLAY)
    set(frame_unavailable
        "ANDROID_ARM64 requires static qjs, source overlays, no unqualified sanitizers, GC stress, or old VM diagnostics"
    )
elseif(
    _qjs_android_arm64_all_flags MATCHES "-mabi=|-fpack-struct|-fshort-enums"
    OR _qjs_android_arm64_all_flags MATCHES "-fsanitize=([^ \t]*,)?(thread|memory|fuzzer|address)"
    OR (NOT _qjs_san_native_ok AND _qjs_android_arm64_all_flags MATCHES "-fsanitize"))
    set(frame_unavailable "ANDROID_ARM64 does not admit ABI-altering or sanitizer/fuzz flags")
elseif(
    _qjs_android_arm64_all_flags
    MATCHES
    "-Ofast|-ffast-math|-ffinite-math-only|-funsafe-math-optimizations|-fno-signed-zeros|-freciprocal-math|-fassociative-math|-fno-trapping-math|-fsingle-precision-constant|-ffp-model=(fast|aggressive)|-ffp-contract=fast|-fapprox-func|-fno-honor-nans|-fno-honor-infinities|-menable-no-nans|-menable-no-infs|-menable-unsafe-fp-math|-mreassociate"
)
    set(frame_unavailable
        "ANDROID_ARM64 requires IEEE double arithmetic, signed zero and NaN semantics; unsafe floating-point flags are not qualified"
    )
endif()
foreach(required REGISTER_ABI INTERNAL_ENTRY)
    if(DEFINED QJS_INTERP_FRAME_${required} AND NOT QJS_INTERP_FRAME_${required})
        set(frame_unavailable
            "ANDROID_ARM64 requires register ABI and internal entry; select PORTABLE to disable them"
        )
    endif()
endforeach()
foreach(unsupported TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    if(QJS_INTERP_FRAME_${unsupported})
        set(frame_unavailable
            "ANDROID_ARM64 does not support ${unsupported}; omit this option for the native tier")
    endif()
endforeach()
if(NOT frame_unavailable)
    include(CheckCSourceCompiles)
    unset(QJS_ANDROID_ARM64_VM_TARGET CACHE)
    set(_qjs_saved_required_flags "${CMAKE_REQUIRED_FLAGS}")
    if(_qjs_android_build_type_upper AND DEFINED CMAKE_C_FLAGS_${_qjs_android_build_type_upper})
        set(CMAKE_REQUIRED_FLAGS
            "${CMAKE_REQUIRED_FLAGS} ${CMAKE_C_FLAGS_${_qjs_android_build_type_upper}}")
    endif()
    check_c_source_compiles(
        "#if !defined(__aarch64__) || !defined(__ANDROID__) || !defined(__LP64__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__\n#error Android AArch64 LE LP64 required\n#endif\n#if !defined(NDEBUG) || defined(DUMP_LEAKS) || defined(ENABLE_DUMPS)\n#error Release NDEBUG JSString layout (24B) required\n#endif\nint main(void){return 0;}"
        QJS_ANDROID_ARM64_VM_TARGET)
    set(CMAKE_REQUIRED_FLAGS "${_qjs_saved_required_flags}")
    if(NOT QJS_ANDROID_ARM64_VM_TARGET)
        set(frame_unavailable
            "ANDROID_ARM64 requires an Android AArch64 LE LP64 NDK Clang NDEBUG target (sizeof(JSString)==24)"
        )
    endif()
    if(NOT QJS_USE_PREGEN_ASM)
        find_package(Python3 3.10 QUIET COMPONENTS Interpreter)
        if(NOT Python3_Interpreter_FOUND)
            set(frame_unavailable "ANDROID_ARM64 native generation requires Python 3.10 or newer")
        endif()
    elseif(NOT EXISTS "${QJS_PREGEN_DIR}/android_arm64/PREGEN-MANIFEST.json")
        set(frame_unavailable
            "QJS_USE_PREGEN_ASM=ON requires ${QJS_PREGEN_DIR}/android_arm64/PREGEN-MANIFEST.json")
    endif()
endif()
set(QJS_ENABLE_INTERP_FRAME OFF)
set(QJS_FRAME_BACKEND_EFFECTIVE PORTABLE)
if(frame_unavailable)
    if(frame_requested STREQUAL "ANDROID_ARM64")
        message(
            FATAL_ERROR
                "QJS_FRAME_BACKEND=ANDROID_ARM64: ${frame_unavailable}. Use PORTABLE or AUTO for fallback."
        )
    endif()
    message(STATUS "QuickJS frame AUTO fallback: ${frame_unavailable}")
else()
    set(CMAKE_EXPORT_COMPILE_COMMANDS
        ON
        CACHE BOOL "" FORCE)
    set(QJS_ENABLE_INTERP_FRAME ON)
    set(QJS_FRAME_BACKEND_EFFECTIVE ANDROID_ARM64)
endif()
set(QJS_INTERP_FRAME_REGISTER_ABI ${QJS_ENABLE_INTERP_FRAME})
set(QJS_INTERP_FRAME_INTERNAL_ENTRY ${QJS_ENABLE_INTERP_FRAME})
foreach(feature TAIL_ENTRY INLINE_WINDOW ITERATOR_LITERAL LEAF_ENTRY)
    set(QJS_INTERP_FRAME_${feature} OFF)
endforeach()
option(QJS_INTERP_FRAME_GLOBAL_BINDING
       "Native global cells,activation hints and resolved Symbol continuations" ON)
if(NOT QJS_ENABLE_INTERP_FRAME)
    set(QJS_INTERP_FRAME_GLOBAL_BINDING OFF)
endif()
option(QJS_INTERP_FRAME_COMPARISONS "Complete native loose/strict and C identity comparison family"
       ON)
option(QJS_INTERP_FRAME_CONSTRUCT_CONTINUATION
       "Ordinary same-activation construction and complete cleanup" ON)
option(QJS_INTERP_FRAME_ITERATORS "Complete synchronous iterator/checkpoint and dense-array family"
       ON)
option(QJS_INTERP_FRAME_CALL_FORWARD "Logical Function.call forwarding family (experimental)" ON)
option(QJS_INTERP_FRAME_ARRAY_OWN "Native ordinary numeric-array own-data leaf" ON)
option(QJS_AARCH64_VM_INSTRUMENT
       "Instrument completed ARM64 VM activations for functional path proof" OFF)
if(QJS_AARCH64_VM_INSTRUMENT)
    message(
        FATAL_ERROR
            "ANDROID_ARM64 does not support QJS_AARCH64_VM_INSTRUMENT=ON (use LINUX_AARCH64 or omit this option)"
    )
endif()
message(
    STATUS "QuickJS frame backend: ${QJS_FRAME_BACKEND_EFFECTIVE} (requested ${frame_requested})")
file(
    WRITE "${CMAKE_CURRENT_BINARY_DIR}/interpreter-backend.json"
    "{\"schema\":1,\"requested\":\"${frame_requested}\",\"effective\":\"${QJS_FRAME_BACKEND_EFFECTIVE}\",\"fallback_reason\":\"${frame_unavailable}\",\"android_abi\":\"${CMAKE_ANDROID_ARCH_ABI}\",\"android_api\":\"${ANDROID_PLATFORM_LEVEL}\"}\n"
)
set(QJS_BACKPORT_PORTABLE_REGEXP_REQUIRED ON)

option(QJS_INTERP_FRAME_ARRAY_SORT
       "Complete array copy and default/cached/prepared sort C owners (experimental)" ON)
option(QJS_INTERP_FRAME_NATIVE_NULL_PROTO
       "Complete native null-prototype admission and warm allocation" ON)
option(QJS_INTERP_FRAME_ARGUMENTS "Shared argument root,child and object owners (experimental)" ON)
option(QJS_INTERP_FRAME_SCALAR_OPS
       "Source-owned base scalar,stack,atom and predicate opcodes (experimental)" ON)
option(QJS_INTERP_FRAME_CALL_LEAVES "Source-owned frame-free root and child call leaves" ON)
option(QJS_INTERP_FRAME_STACK_INSERT "Enable native insert3 on AArch64" ON)
option(QJS_INTERP_FRAME_STRING_WORKERS "Enable string worker owners on ARM64" ON)
option(QJS_INTERP_FRAME_NATIVE_NUMERIC "Native BigInt/local/decimal owners" ON)
option(QJS_INTERP_FRAME_COMPILER_PROJECTION "Independent target FD projection" ON)
option(QJS_INTERP_FRAME_LITERALS "Activation literal ownership and native scalar opcodes" ON)
option(QJS_INTERP_FRAME_INDEXED "Native indexed/append/instanceof mechanisms" ON)
option(QJS_INTERP_FRAME_VARARGS "Owned spread,fusion and intrinsic apply" ON)
option(
    QJS_AARCH64_FAST_VM
    "Enable fast VM paths (property IC, call leaves, constructors, numeric/branch, indexed/stack)"
    ON)
