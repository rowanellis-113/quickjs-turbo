# Pure-CMake pre-generated assembly bundle loader (zero Python dependency).
# Verifies upstream pin and per-file SHA256 hashes from PREGEN-MANIFEST.json.
include("${CMAKE_CURRENT_LIST_DIR}/ProbeInputs.cmake")

function(_qjs_pregen_verify_ndebug manifest_path bundle_debug_build configs is_multi)
    if(bundle_debug_build STREQUAL "ON")
        set(_expect_debug 1)
    else()
        set(_expect_debug 0)
    endif()
    # Script-mode (-P) unit tests have no generator or compiler; fall back to
    # configuration-name matching there.
    if(NOT CMAKE_GENERATOR)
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

    set(_probe_src "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/pregen-abi-probe")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${_probe_src}/CMakeLists.txt"
                 "${_probe_src}/ndebug_probe.c")
    _qjs_collect_probe_context(_options _definitions _dir_includes _target_includes
                               _system_includes _has_target_genex)
    if(_has_target_genex)
        message(
            FATAL_ERROR
                "Pregen bundle (${manifest_path}) cannot verify effective NDEBUG ABI when directory compile options/definitions/includes depend on $<TARGET_...> generator expressions"
        )
    endif()

    list(LENGTH _dir_includes _dir_inc_len)
    if(_dir_inc_len GREATER 1)
        math(EXPR _max_sys_prefix "${_dir_inc_len} - 1")
    else()
        set(_max_sys_prefix 0)
    endif()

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
        set(_base_cmake_flags
            "-DCMAKE_TRY_COMPILE_TARGET_TYPE:STRING=STATIC_LIBRARY"
            "-DCMAKE_SYSTEM_NAME:STRING=${CMAKE_SYSTEM_NAME}"
            "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
            "-DCMAKE_C_FLAGS:STRING=${CMAKE_C_FLAGS}"
            "-DQJS_PREGEN_EXPECT_DEBUG_BUILD:STRING=${_expect_debug}")
        if(is_multi)
            list(APPEND _base_cmake_flags "-DCMAKE_CONFIGURATION_TYPES:STRING=${_cfg_arg}")
        else()
            list(APPEND _base_cmake_flags "-DCMAKE_BUILD_TYPE:STRING=${_cfg_arg}")
        endif()
        if(_upper)
            list(APPEND _base_cmake_flags
                 "-DCMAKE_C_FLAGS_${_upper}:STRING=${CMAKE_C_FLAGS_${_upper}}")
        endif()
        if(CMAKE_TOOLCHAIN_FILE)
            list(APPEND _base_cmake_flags "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}")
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
                list(APPEND _base_cmake_flags "-D${_var}:STRING=${${_var}}")
            endif()
        endforeach()
        if(APPLE)
            list(
                APPEND
                _base_cmake_flags
                "-DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}"
                "-DCMAKE_OSX_SYSROOT:STRING=${CMAKE_OSX_SYSROOT}"
                "-DCMAKE_OSX_DEPLOYMENT_TARGET:STRING=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()

        foreach(_sys_prefix RANGE 0 ${_max_sys_prefix})
            set(_pass_includes ${_target_includes})
            set(_pass_sys_includes ${_system_includes})
            if(_dir_inc_len GREATER 0)
                if(_sys_prefix EQUAL 0)
                    list(PREPEND _pass_includes ${_dir_includes})
                else()
                    list(SUBLIST _dir_includes 0 ${_sys_prefix} _head_sys)
                    list(SUBLIST _dir_includes ${_sys_prefix} -1 _tail_norm)
                    list(PREPEND _pass_includes ${_tail_norm})
                    list(PREPEND _pass_sys_includes ${_head_sys})
                endif()
            endif()
            set(_probe_inputs
                "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-pregen-abi-${_dir_slug}-p${_sys_prefix}-inputs.cmake"
            )
            _qjs_write_probe_inputs("${_probe_inputs}" _options _definitions _pass_includes
                                    _pass_sys_includes)
            set(_cmake_flags ${_base_cmake_flags} "-DQJS_PROBE_INPUTS:FILEPATH=${_probe_inputs}")
            set(_probe_dir
                "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/qjs-pregen-abi/${_dir_slug}-p${_sys_prefix}"
            )
            unset(_qjs_pregen_ndebug_ok CACHE)
            try_compile(
                _qjs_pregen_ndebug_ok "${_probe_dir}"
                "${_probe_src}" qjs_pregen_abi qjs-core
                CMAKE_FLAGS ${_cmake_flags})
            if(NOT _qjs_pregen_ndebug_ok)
                cmake_policy(POP)
                if(is_multi)
                    message(
                        FATAL_ERROR
                            "Configuration '${_cfg_label}' in CMAKE_CONFIGURATION_TYPES=${configs} compiles with effective NDEBUG incompatible with pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between NDEBUG (24-byte JSString) and non-NDEBUG (40-byte JSString). Ensure each enabled configuration defines/undefines NDEBUG matching the bundle, restrict CMAKE_CONFIGURATION_TYPES (for example -DCMAKE_CONFIGURATION_TYPES=Release), or use -DQJS_FRAME_BACKEND=PORTABLE."
                    )
                else()
                    message(
                        FATAL_ERROR
                            "Configuration '${_cfg_label}' (CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}) compiles with effective NDEBUG incompatible with pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between NDEBUG (24-byte JSString) and non-NDEBUG (40-byte JSString)."
                    )
                endif()
            endif()
        endforeach()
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
    message(STATUS "QuickJS pre-generated bundle verified: ${bundle_dir} (${file_count} files)")
endfunction()
