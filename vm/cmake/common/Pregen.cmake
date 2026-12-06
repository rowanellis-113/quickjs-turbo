# Pure-CMake pre-generated assembly bundle loader (zero Python dependency).
# Verifies upstream pin and per-file SHA256 hashes from PREGEN-MANIFEST.json,
# probes effective per-configuration NDEBUG ABI (headerless), and emits
# compile-time ABI verification translation units compiled directly by the real
# qjs-core and qjs targets.

function(_qjs_pregen_filter_headerless_options out_var options_list)
    set(_filtered "")
    set(_skip_next FALSE)
    foreach(_item IN LISTS ${options_list})
        if(_skip_next)
            set(_skip_next FALSE)
            continue()
        endif()
        if(_item STREQUAL "-include"
           OR _item STREQUAL "-imacros"
           OR _item STREQUAL "/FI")
            set(_skip_next TRUE)
            continue()
        elseif(_item MATCHES "^-(include|imacros)" OR _item MATCHES "^/FI")
            continue()
        elseif(_item MATCHES "^SHELL:(.*)$")
            separate_arguments(_shell_args UNIX_COMMAND "${CMAKE_MATCH_1}")
            set(_shell_kept "")
            set(_shell_skip FALSE)
            foreach(_tok IN LISTS _shell_args)
                if(_shell_skip)
                    set(_shell_skip FALSE)
                    continue()
                endif()
                if(_tok STREQUAL "-include"
                   OR _tok STREQUAL "-imacros"
                   OR _tok STREQUAL "/FI")
                    set(_shell_skip TRUE)
                    continue()
                elseif(_tok MATCHES "^-(include|imacros)" OR _tok MATCHES "^/FI")
                    continue()
                endif()
                list(APPEND _shell_kept "${_tok}")
            endforeach()
            if(_shell_kept)
                list(APPEND _filtered ${_shell_kept})
            endif()
        else()
            list(APPEND _filtered "${_item}")
        endif()
    endforeach()
    set(${out_var}
        "${_filtered}"
        PARENT_SCOPE)
endfunction()

function(_qjs_pregen_filter_c_flags_str out_var raw_flags)
    if(NOT "${raw_flags}" MATCHES "(^|[ \t])(-include|-imacros|/FI)")
        set(${out_var}
            "${raw_flags}"
            PARENT_SCOPE)
        return()
    endif()
    separate_arguments(_toks UNIX_COMMAND "${raw_flags}")
    _qjs_pregen_filter_headerless_options(_kept _toks)
    list(JOIN _kept " " _joined)
    set(${out_var}
        "${_joined}"
        PARENT_SCOPE)
endfunction()

function(_qjs_pregen_write_probe_inputs out_file options_var definitions_var)
    set(_content "")
    foreach(_pair "QJS_PROBE_OPTIONS:${options_var}" "QJS_PROBE_DEFINITIONS:${definitions_var}")
        string(REPLACE ":" ";" _parts "${_pair}")
        list(GET _parts 0 _dst)
        list(GET _parts 1 _src)
        string(APPEND _content "set(${_dst}")
        foreach(_item IN LISTS ${_src})
            string(REPLACE "\\" "\\\\" _escaped "${_item}")
            string(REPLACE "\"" "\\\"" _escaped "${_escaped}")
            string(REPLACE "\$" "\\\$" _escaped "${_escaped}")
            string(REPLACE ";" "\\;" _escaped "${_escaped}")
            string(APPEND _content " \"${_escaped}\"")
        endforeach()
        string(APPEND _content ")\n")
    endforeach()
    file(WRITE "${out_file}" "${_content}")
endfunction()

function(_qjs_pregen_verify_ndebug manifest_path bundle_debug_build configs is_multi)
    if(bundle_debug_build STREQUAL "ON")
        set(_expect_debug 1)
    else()
        set(_expect_debug 0)
    endif()
    # Script-mode (-P) unit tests have no generator or compiler; fall back to
    # configuration-name matching there.
    if(CMAKE_SCRIPT_MODE_FILE OR NOT CMAKE_GENERATOR)
        foreach(_cfg IN LISTS configs)
            if(NOT is_multi AND _cfg STREQUAL "__QJS_DEFAULT__")
                set(_cfg "")
            endif()
            string(TOUPPER "${_cfg}" _upper)
            if(_upper STREQUAL "DEBUG")
                set(_cfg_debug "ON")
            else()
                set(_cfg_debug "OFF")
            endif()
            if(NOT bundle_debug_build STREQUAL _cfg_debug)
                if(is_multi)
                    message(
                        FATAL_ERROR
                            "Configuration '${_cfg}' in CMAKE_CONFIGURATION_TYPES=${configs} (debug_build=${_cfg_debug}) does not match pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between Debug and Release. Restrict CMAKE_CONFIGURATION_TYPES (for example -DCMAKE_CONFIGURATION_TYPES=Release) or use -DQJS_FRAME_BACKEND=PORTABLE."
                    )
                else()
                    message(
                        FATAL_ERROR
                            "CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} (debug_build=${_cfg_debug}) does not match pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between Debug and Release"
                    )
                endif()
            endif()
        endforeach()
        return()
    endif()

    get_directory_property(_raw_options COMPILE_OPTIONS)
    get_directory_property(_definitions COMPILE_DEFINITIONS)
    # Defer target-dependent options/definitions to the real qjs-core and qjs ABI TUs.
    if("${_raw_options};${_definitions}" MATCHES [[\$<TARGET_]])
        return()
    endif()
    _qjs_pregen_filter_headerless_options(_options _raw_options)

    set(_probe_root "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-pregen-ndebug-probe")
    set(_probe_src "${_probe_root}/src")
    file(MAKE_DIRECTORY "${_probe_src}")
    set(_probe_inputs "${_probe_root}/inputs.cmake")
    _qjs_pregen_write_probe_inputs("${_probe_inputs}" _options _definitions)
    file(
        WRITE "${_probe_src}/CMakeLists.txt"
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(qjs_pregen_ndebug_probe LANGUAGES C)\n"
        "include(\"\${QJS_PROBE_INPUTS}\")\n"
        "add_library(qjs_pregen_ndebug_probe STATIC ndebug_probe.c)\n"
        "if(QJS_PROBE_OPTIONS)\n"
        "    target_compile_options(qjs_pregen_ndebug_probe PRIVATE \${QJS_PROBE_OPTIONS})\n"
        "endif()\n"
        "if(QJS_PROBE_DEFINITIONS)\n"
        "    target_compile_definitions(qjs_pregen_ndebug_probe PRIVATE \${QJS_PROBE_DEFINITIONS})\n"
        "endif()\n"
        "target_compile_definitions(qjs_pregen_ndebug_probe PRIVATE QJS_PREGEN_EXPECT_DEBUG_BUILD=\${QJS_PREGEN_EXPECT_DEBUG_BUILD})\n"
    )
    file(
        WRITE "${_probe_src}/ndebug_probe.c"
        "#if QJS_PREGEN_EXPECT_DEBUG_BUILD\n"
        "#ifdef NDEBUG\n"
        "#error Pregen bundle requires debug_build=ON (NDEBUG undefined)\n"
        "#endif\n"
        "#else\n"
        "#ifndef NDEBUG\n"
        "#error Pregen bundle requires debug_build=OFF (NDEBUG defined)\n"
        "#endif\n"
        "#endif\n"
        "typedef int qjs_pregen_ndebug_probe_ok;\n")

    _qjs_pregen_filter_c_flags_str(_probe_c_flags "${CMAKE_C_FLAGS}")

    cmake_policy(PUSH)
    if(POLICY CMP0137)
        cmake_policy(SET CMP0137 NEW)
    endif()
    foreach(_cfg IN LISTS configs)
        if(NOT is_multi AND _cfg STREQUAL "__QJS_DEFAULT__")
            set(_cfg_arg "")
            set(_cfg_label "<default>")
            set(_upper "")
            set(_dir_slug "default")
        else()
            set(_cfg_arg "${_cfg}")
            set(_cfg_label "${_cfg}")
            string(TOUPPER "${_cfg}" _upper)
            set(_dir_slug "${_cfg}")
        endif()
        set(CMAKE_TRY_COMPILE_CONFIGURATION "${_cfg_arg}")
        set(_cmake_flags
            "-DCMAKE_TRY_COMPILE_TARGET_TYPE:STRING=STATIC_LIBRARY"
            "-DCMAKE_SYSTEM_NAME:STRING=${CMAKE_SYSTEM_NAME}"
            "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
            "-DCMAKE_C_FLAGS:STRING=${_probe_c_flags}"
            "-DQJS_PROBE_INPUTS:FILEPATH=${_probe_inputs}"
            "-DQJS_PREGEN_EXPECT_DEBUG_BUILD:STRING=${_expect_debug}")
        if(is_multi)
            list(APPEND _cmake_flags "-DCMAKE_CONFIGURATION_TYPES:STRING=${_cfg_arg}")
        else()
            list(APPEND _cmake_flags "-DCMAKE_BUILD_TYPE:STRING=${_cfg_arg}")
        endif()
        if(_upper)
            _qjs_pregen_filter_c_flags_str(_probe_cfg_flags "${CMAKE_C_FLAGS_${_upper}}")
            list(APPEND _cmake_flags "-DCMAKE_C_FLAGS_${_upper}:STRING=${_probe_cfg_flags}")
        endif()
        if(CMAKE_TOOLCHAIN_FILE)
            list(APPEND _cmake_flags "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}")
        endif()
        foreach(
            _var
            CMAKE_C_COMPILER_TARGET
            CMAKE_SYSROOT
            CMAKE_SYSTEM_PROCESSOR
            ANDROID_ABI
            ANDROID_PLATFORM
            ANDROID_STL
            ANDROID_NDK
            CMAKE_ANDROID_NDK
            CMAKE_ANDROID_ARCH_ABI
            CMAKE_ANDROID_API)
            if(DEFINED ${_var} AND NOT "${${_var}}" STREQUAL "")
                list(APPEND _cmake_flags "-D${_var}:STRING=${${_var}}")
            endif()
        endforeach()
        if(APPLE)
            list(APPEND _cmake_flags "-DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}"
                 "-DCMAKE_OSX_SYSROOT:STRING=${CMAKE_OSX_SYSROOT}"
                 "-DCMAKE_OSX_DEPLOYMENT_TARGET:STRING=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
        unset(QJS_PREGEN_NDEBUG_OK CACHE)
        try_compile(
            QJS_PREGEN_NDEBUG_OK "${_probe_root}/bld-${_dir_slug}"
            "${_probe_src}" qjs_pregen_ndebug_probe qjs_pregen_ndebug_probe
            CMAKE_FLAGS ${_cmake_flags})
        if(NOT QJS_PREGEN_NDEBUG_OK)
            if(is_multi)
                message(
                    FATAL_ERROR
                        "Configuration '${_cfg_label}' in CMAKE_CONFIGURATION_TYPES=${configs} effective NDEBUG ABI does not match pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between Debug (40-byte JSString) and Release (24-byte JSString). Restrict CMAKE_CONFIGURATION_TYPES (for example -DCMAKE_CONFIGURATION_TYPES=Release), pass matching -DNDEBUG/-UNDEBUG flags, or use -DQJS_FRAME_BACKEND=PORTABLE."
                )
            else()
                message(
                    FATAL_ERROR
                        "Configuration '${_cfg_label}' (CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}) effective NDEBUG ABI does not match pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between Debug (40-byte JSString) and Release (24-byte JSString). Pass matching -DNDEBUG/-UNDEBUG flags or use -DQJS_FRAME_BACKEND=PORTABLE."
                )
            endif()
        endif()
    endforeach()
    cmake_policy(POP)
endfunction()
function(qjs_load_pregen_bundle bundle_slug)
    set(bundle_dir "${QJS_PREGEN_DIR}/${bundle_slug}")
    set(manifest_path "${bundle_dir}/PREGEN-MANIFEST.json")
    if(NOT EXISTS "${manifest_path}")
        message(FATAL_ERROR "Pre-generated bundle manifest not found: ${manifest_path}")
    endif()
    file(READ "${manifest_path}" manifest_json)
    string(JSON manifest_schema GET "${manifest_json}" schema)
    if(NOT manifest_schema STREQUAL "1")
        message(
            FATAL_ERROR
                "Unsupported pregen manifest schema '${manifest_schema}' in ${manifest_path}")
    endif()
    string(JSON manifest_upstream GET "${manifest_json}" upstream_revision)
    if(NOT manifest_upstream STREQUAL "${QJS_UPSTREAM_REVISION}")
        message(
            FATAL_ERROR
                "Pregen bundle upstream mismatch: bundle=${manifest_upstream}, expected=${QJS_UPSTREAM_REVISION}"
        )
    endif()
    string(JSON manifest_property_ic GET "${manifest_json}" property_ic)
    if(QJS_PROPERTY_IC AND NOT manifest_property_ic STREQUAL "ON")
        message(
            FATAL_ERROR
                "QJS_PROPERTY_IC=ON does not match pregen bundle (${manifest_path} has property_ic=${manifest_property_ic})"
        )
    elseif(NOT QJS_PROPERTY_IC AND manifest_property_ic STREQUAL "ON")
        message(
            FATAL_ERROR
                "QJS_PROPERTY_IC=OFF does not match pregen bundle (${manifest_path} has property_ic=ON)"
        )
    endif()
    string(
        JSON
        manifest_debugger
        ERROR_VARIABLE
        manifest_debugger_err
        GET
        "${manifest_json}"
        debugger)
    if(manifest_debugger_err)
        set(manifest_debugger "OFF")
    endif()
    if(QJS_DEBUGGER AND NOT manifest_debugger STREQUAL "ON")
        message(
            FATAL_ERROR
                "QJS_DEBUGGER=ON does not match pregen bundle (${manifest_path} has debugger=${manifest_debugger})"
        )
    elseif(NOT QJS_DEBUGGER AND manifest_debugger STREQUAL "ON")
        message(
            FATAL_ERROR
                "QJS_DEBUGGER=OFF does not match pregen bundle (${manifest_path} has debugger=ON)")
    endif()
    string(
        JSON
        bundle_realm
        ERROR_VARIABLE
        realm_error
        GET
        "${manifest_json}"
        realm_isolation)
    if(realm_error)
        # Released bundles before Realm isolation used caller-context behavior.
        set(bundle_realm "OFF")
        set(receipt_rel "generated/backports/BACKPORTS.json")
        string(
            JSON
            receipt_hash
            ERROR_VARIABLE
            receipt_missing
            GET
            "${manifest_json}"
            files
            "${receipt_rel}")
        set(receipt_path "${bundle_dir}/${receipt_rel}")
        if(NOT receipt_missing AND EXISTS "${receipt_path}")
            file(SHA256 "${receipt_path}" actual_receipt_sha)
            if(NOT actual_receipt_sha STREQUAL "${receipt_hash}")
                message(
                    FATAL_ERROR
                        "SHA256 mismatch for pregen file ${receipt_rel}: expected ${receipt_hash}, got ${actual_receipt_sha}"
                )
            endif()
            file(READ "${receipt_path}" core_receipt)
            string(
                JSON
                receipt_realm
                ERROR_VARIABLE
                field_error
                GET
                "${core_receipt}"
                realm_isolation)
            if(NOT field_error AND receipt_realm)
                set(bundle_realm "ON")
            endif()
        endif()
    endif()
    if(QJS_REALM_ISOLATION)
        set(expected_realm "ON")
    else()
        set(expected_realm "OFF")
    endif()
    if(NOT bundle_realm STREQUAL expected_realm)
        message(
            FATAL_ERROR
                "QJS_REALM_ISOLATION=${expected_realm} does not match pregen bundle (${manifest_path} has realm_isolation=${bundle_realm})"
        )
    endif()
    string(JSON file_count LENGTH "${manifest_json}" files)
    if(file_count EQUAL 0)
        message(FATAL_ERROR "Pregen manifest contains no files: ${manifest_path}")
    endif()
    set(_qjs_abi_layout_rel "")
    set(_qjs_abi_header_rel "")
    math(EXPR _qjs_scan_last "${file_count} - 1")
    foreach(_qjs_scan_idx RANGE 0 ${_qjs_scan_last})
        string(JSON _qjs_scan_rel MEMBER "${manifest_json}" files ${_qjs_scan_idx})
        if(_qjs_scan_rel MATCHES "^generated/[^/]+/layout\\.json$" AND NOT _qjs_abi_layout_rel)
            set(_qjs_abi_layout_rel "${_qjs_scan_rel}")
        elseif(_qjs_scan_rel MATCHES "^generated/[^/]+/interpreter-private-abi\\.h$"
               AND NOT _qjs_abi_header_rel)
            set(_qjs_abi_header_rel "${_qjs_scan_rel}")
        endif()
    endforeach()
    set(_qjs_inferred_debug_build "")
    set(_qjs_abi_js_string_size "")
    set(_qjs_abi_receipt_rel "")
    if(_qjs_abi_layout_rel)
        set(_qjs_abi_receipt_rel "${_qjs_abi_layout_rel}")
    elseif(_qjs_abi_header_rel)
        set(_qjs_abi_receipt_rel "${_qjs_abi_header_rel}")
    endif()
    if(_qjs_abi_receipt_rel)
        string(JSON _qjs_abi_expected_sha GET "${manifest_json}" files "${_qjs_abi_receipt_rel}")
        set(_qjs_abi_src_path "${bundle_dir}/${_qjs_abi_receipt_rel}")
        if(NOT EXISTS "${_qjs_abi_src_path}")
            message(FATAL_ERROR "Missing pregen ABI receipt file: ${_qjs_abi_src_path}")
        endif()
        file(SHA256 "${_qjs_abi_src_path}" _qjs_abi_actual_sha)
        if(NOT _qjs_abi_actual_sha STREQUAL "${_qjs_abi_expected_sha}")
            message(
                FATAL_ERROR
                    "SHA256 mismatch for pregen ABI receipt ${_qjs_abi_receipt_rel}: expected ${_qjs_abi_expected_sha}, got ${_qjs_abi_actual_sha}"
            )
        endif()
        file(READ "${_qjs_abi_src_path}" _qjs_abi_text)
        if(_qjs_abi_receipt_rel MATCHES "layout\\.json$")
            string(
                JSON
                _qjs_abi_js_string_size
                ERROR_VARIABLE
                _qjs_abi_size_err
                GET
                "${_qjs_abi_text}"
                sizes
                JSString)
            if(_qjs_abi_size_err)
                set(_qjs_abi_js_string_size "")
            endif()
        else()
            string(REGEX MATCH "#define[ \t]+QJS_ABI_SIZE_JSString[ \t]+\\(?([0-9]+)\\)?"
                         _qjs_abi_match "${_qjs_abi_text}")
            if(_qjs_abi_match)
                set(_qjs_abi_js_string_size "${CMAKE_MATCH_1}")
            endif()
        endif()
        if(_qjs_abi_js_string_size STREQUAL "40")
            set(_qjs_inferred_debug_build "ON")
        elseif(_qjs_abi_js_string_size STREQUAL "24")
            set(_qjs_inferred_debug_build "OFF")
        endif()
    endif()
    string(
        JSON
        bundle_debug_build
        ERROR_VARIABLE
        debug_build_err
        GET
        "${manifest_json}"
        debug_build)
    if(debug_build_err)
        if(NOT _qjs_inferred_debug_build STREQUAL "")
            set(bundle_debug_build "${_qjs_inferred_debug_build}")
        else()
            message(
                FATAL_ERROR
                    "Legacy pregen manifest ${manifest_path} omits 'debug_build' and verified ABI receipts do not report a recognized sizeof(JSString) (24 or 40); re-export the bundle with vm/tools/common/export-pregen.py"
            )
        endif()
    else()
        if(NOT bundle_debug_build STREQUAL "ON" AND NOT bundle_debug_build STREQUAL "OFF")
            message(
                FATAL_ERROR
                    "Invalid debug_build='${bundle_debug_build}' in ${manifest_path}; expected ON or OFF"
            )
        endif()
        if(NOT _qjs_inferred_debug_build STREQUAL "" AND NOT bundle_debug_build STREQUAL
                                                         _qjs_inferred_debug_build)
            message(
                FATAL_ERROR
                    "Pregen manifest ${manifest_path} declares debug_build=${bundle_debug_build}, but verified ABI receipt ${_qjs_abi_receipt_rel} measures sizeof(JSString)=${_qjs_abi_js_string_size} (debug_build=${_qjs_inferred_debug_build}); re-export the bundle with vm/tools/common/export-pregen.py"
            )
        endif()
    endif()
    get_property(_qjs_pregen_is_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(CMAKE_SCRIPT_MODE_FILE
       AND NOT CMAKE_GENERATOR
       AND CMAKE_CONFIGURATION_TYPES)
        set(_qjs_pregen_use_multi TRUE)
    else()
        set(_qjs_pregen_use_multi "${_qjs_pregen_is_multi}")
    endif()
    if(_qjs_pregen_use_multi)
        if(CMAKE_CONFIGURATION_TYPES)
            set(_qjs_pregen_configs ${CMAKE_CONFIGURATION_TYPES})
        else()
            set(_qjs_pregen_configs "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
        endif()
    elseif(CMAKE_BUILD_TYPE)
        set(_qjs_pregen_configs "${CMAKE_BUILD_TYPE}")
    else()
        set(_qjs_pregen_configs "__QJS_DEFAULT__")
    endif()
    _qjs_pregen_verify_ndebug("${manifest_path}" "${bundle_debug_build}" "${_qjs_pregen_configs}"
                              "${_qjs_pregen_use_multi}")
    set(manifest_files "")
    if(QJS_OWN_BYTECODE_RECEIPT_FILE)
        file(RELATIVE_PATH own_receipt "${CMAKE_CURRENT_BINARY_DIR}"
             "${QJS_OWN_BYTECODE_RECEIPT_FILE}")
        string(
            JSON
            own_sha
            ERROR_VARIABLE
            missing
            GET
            "${manifest_json}"
            files
            "${own_receipt}")
        if(missing)
            message(FATAL_ERROR "Missing required pregen receipt in manifest: ${own_receipt}")
        endif()
    endif()
    math(EXPR last_idx "${file_count} - 1")
    foreach(idx RANGE 0 ${last_idx})
        string(JSON rel_path MEMBER "${manifest_json}" files ${idx})
        string(JSON expected_sha GET "${manifest_json}" files "${rel_path}")
        set(src_file "${bundle_dir}/${rel_path}")
        if(NOT EXISTS "${src_file}")
            message(FATAL_ERROR "Missing pregen file: ${src_file}")
        endif()
        file(SHA256 "${src_file}" actual_sha)
        if(NOT actual_sha STREQUAL "${expected_sha}")
            message(
                FATAL_ERROR
                    "SHA256 mismatch for pregen file ${rel_path}: expected ${expected_sha}, got ${actual_sha}"
            )
        endif()
        list(APPEND manifest_files "${rel_path}")
        set(dst_file "${CMAKE_CURRENT_BINARY_DIR}/${rel_path}")
        get_filename_component(dst_parent "${dst_file}" DIRECTORY)
        file(MAKE_DIRECTORY "${dst_parent}")
        configure_file("${src_file}" "${dst_file}" COPYONLY)
        # Restore a deleted build-tree copy through the same manifest/hash checks.
        set_property(
            DIRECTORY
            APPEND
            PROPERTY CMAKE_CONFIGURE_DEPENDS "${dst_file}")
    endforeach()
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest_path}")
    if("generated/backports/BACKPORTS.json" IN_LIST manifest_files)
        set(QJS_PREGEN_BACKPORTS_READY
            TRUE
            PARENT_SCOPE)
    else()
        file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/generated/backports/BACKPORTS.json")
        set(QJS_PREGEN_BACKPORTS_READY
            FALSE
            PARENT_SCOPE)
    endif()
    if("generated/libc/quickjs-libc.c" IN_LIST manifest_files)
        set(QJS_PREGEN_HAS_LIBC
            TRUE
            PARENT_SCOPE)
    else()
        file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/generated/libc/quickjs-libc.c")
        set(QJS_PREGEN_HAS_LIBC
            FALSE
            PARENT_SCOPE)
    endif()
    if("generated/cli/qjs.c" IN_LIST manifest_files)
        set(QJS_PREGEN_HAS_CLI
            TRUE
            PARENT_SCOPE)
    else()
        file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/generated/cli/qjs.c")
        set(QJS_PREGEN_HAS_CLI
            FALSE
            PARENT_SCOPE)
    endif()
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        if(bundle_debug_build STREQUAL "ON")
            set(_qjs_expect_debug_int 1)
            set(_qjs_expect_jsstring_size 40)
        else()
            set(_qjs_expect_debug_int 0)
            set(_qjs_expect_jsstring_size 24)
        endif()
        set(_qjs_receipt_jsstring_check "")
        if(NOT _qjs_abi_js_string_size STREQUAL "")
            set(_qjs_receipt_jsstring_check
                "_Static_assert(sizeof(QJSPregenJSStringABI) == ${_qjs_abi_js_string_size},\n               \"Effective JSString size does not match verified pregen ABI receipt (${_qjs_abi_js_string_size} bytes)\");\n"
            )
        endif()
        set(_qjs_abi_check_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/pregen-abi")
        file(MAKE_DIRECTORY "${_qjs_abi_check_dir}")
        string(
            CONCAT
                _qjs_abi_check_src
                "/* Generated by Pregen.cmake: verify real target compile flags match pregen bundle ABI. */\n"
                "#include <float.h>\n"
                "#include <stddef.h>\n"
                "#include <stdint.h>\n"
                "#if ${_qjs_expect_debug_int}\n"
                "#ifdef NDEBUG\n"
                "#error Pregen bundle requires debug_build=ON (NDEBUG undefined, 40-byte JSString), but target defines NDEBUG\n"
                "#endif\n"
                "#else\n"
                "#ifndef NDEBUG\n"
                "#error Pregen bundle requires debug_build=OFF (NDEBUG defined, 24-byte JSString), but target does not define NDEBUG\n"
                "#endif\n"
                "#endif\n"
                "typedef struct QJSPregenJSStringABI {\n"
                "    uint64_t header;\n"
                "    uint32_t len_flags;\n"
                "    uint32_t hash;\n"
                "    uint32_t hash_next;\n"
                "#ifndef NDEBUG\n"
                "    void *link_prev;\n"
                "    void *link_next;\n"
                "#endif\n"
                "} QJSPregenJSStringABI;\n"
                "_Static_assert(sizeof(QJSPregenJSStringABI) == ${_qjs_expect_jsstring_size},\n"
                "               \"Effective JSString ABI size does not match pregen bundle (expected ${_qjs_expect_jsstring_size} bytes)\");\n"
                "${_qjs_receipt_jsstring_check}"
                "_Static_assert(sizeof(void *) == 8 && sizeof(double) == 8 && FLT_RADIX == 2 &&\n"
                "               DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024,\n"
                "               \"Pregen native bundle requires 64-bit IEEE binary64 target ABI\");\n"
        )
        set(_qjs_abi_check_core "${_qjs_abi_check_dir}/pregen-abi-check-core.c")
        set(_qjs_abi_check_lib "${_qjs_abi_check_dir}/pregen-abi-check-lib.c")
        file(WRITE "${_qjs_abi_check_core}"
             "${_qjs_abi_check_src}typedef int qjs_pregen_abi_check_core;\n")
        file(WRITE "${_qjs_abi_check_lib}"
             "${_qjs_abi_check_src}typedef int qjs_pregen_abi_check_lib;\n")
        set(QJS_PREGEN_ABI_CHECK_CORE
            "${_qjs_abi_check_core}"
            PARENT_SCOPE)
        set(QJS_PREGEN_ABI_CHECK_LIB
            "${_qjs_abi_check_lib}"
            PARENT_SCOPE)
    endif()
    message(STATUS "QuickJS pre-generated bundle verified: ${bundle_dir} (${file_count} files)")
endfunction()
