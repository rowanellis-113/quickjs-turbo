# Pure-CMake pre-generated assembly bundle loader (zero Python dependency).
# Verifies upstream pin and per-file SHA256 hashes from PREGEN-MANIFEST.json,
# probes effective per-configuration NDEBUG ABI (headerless, including directory
# LINK_LIBRARIES INTERFACE/IMPORTED targets), and emits compile-time ABI
# verification translation units compiled directly by the real qjs-core and qjs
# targets.
include("${CMAKE_CURRENT_LIST_DIR}/NdebugProbe.cmake")

function(_qjs_pregen_verify_ndebug manifest_path bundle_debug_build configs is_multi ptr_size)
    if(bundle_debug_build STREQUAL "ON")
        set(_expect_debug 1)
    else()
        set(_expect_debug 0)
    endif()
    if(ptr_size STREQUAL "4")
        set(_dbg_jsstring_bytes 24)
        set(_rel_jsstring_bytes 16)
    else()
        set(_dbg_jsstring_bytes 40)
        set(_rel_jsstring_bytes 24)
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

    qjs_probe_effective_ndebug(
        _probe_ok
        _failed_cfg
        _opaque_dep
        "qjs-pregen-ndebug-probe"
        "${_expect_debug}"
        "${configs}"
        "${is_multi}")
    if(NOT _probe_ok AND NOT _opaque_dep)
        if(is_multi)
            message(
                FATAL_ERROR
                    "Configuration '${_failed_cfg}' in CMAKE_CONFIGURATION_TYPES=${configs} effective NDEBUG ABI does not match pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between Debug (${_dbg_jsstring_bytes}-byte JSString) and Release (${_rel_jsstring_bytes}-byte JSString). Restrict CMAKE_CONFIGURATION_TYPES (for example -DCMAKE_CONFIGURATION_TYPES=Release), pass matching -DNDEBUG/-UNDEBUG flags, or use -DQJS_FRAME_BACKEND=PORTABLE."
            )
        else()
            message(
                FATAL_ERROR
                    "Configuration '${_failed_cfg}' (CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}) effective NDEBUG ABI does not match pregen bundle (${manifest_path} has debug_build=${bundle_debug_build}); ABI struct layouts differ between Debug (${_dbg_jsstring_bytes}-byte JSString) and Release (${_rel_jsstring_bytes}-byte JSString). Pass matching -DNDEBUG/-UNDEBUG flags or use -DQJS_FRAME_BACKEND=PORTABLE."
            )
        endif()
    endif()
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
    string(
        JSON
        bundle_baseline_jit
        ERROR_VARIABLE
        baseline_jit_error
        GET
        "${manifest_json}"
        baseline_jit)
    if(baseline_jit_error)
        set(bundle_baseline_jit "OFF")
        set(_jit_receipt_rel "generated/backports/BACKPORTS.json")
        string(
            JSON
            _jit_receipt_hash
            ERROR_VARIABLE
            _jit_receipt_missing
            GET
            "${manifest_json}"
            files
            "${_jit_receipt_rel}")
        set(_jit_receipt_path "${bundle_dir}/${_jit_receipt_rel}")
        if(NOT _jit_receipt_missing AND EXISTS "${_jit_receipt_path}")
            file(READ "${_jit_receipt_path}" _jit_core_receipt)
            string(
                JSON
                _receipt_jit
                ERROR_VARIABLE
                _jit_field_err
                GET
                "${_jit_core_receipt}"
                baseline_jit)
            if(NOT _jit_field_err AND _receipt_jit)
                set(bundle_baseline_jit "ON")
            endif()
        endif()
    endif()
    if(DEFINED QJS_BASELINE_JIT_EFFECTIVE)
        if(QJS_BASELINE_JIT_EFFECTIVE)
            set(expected_baseline_jit "ON")
        else()
            set(expected_baseline_jit "OFF")
        endif()
    elseif(QJS_BASELINE_JIT)
        set(expected_baseline_jit "ON")
    else()
        set(expected_baseline_jit "OFF")
    endif()
    if(NOT bundle_baseline_jit STREQUAL expected_baseline_jit)
        message(
            FATAL_ERROR
                "QJS_BASELINE_JIT=${expected_baseline_jit} does not match pregen bundle (${manifest_path} has baseline_jit=${bundle_baseline_jit})"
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
    set(_qjs_abi_ptr_size "")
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
        set(_qjs_abi_ptr_size "8")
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
            string(
                JSON
                _qjs_abi_ptr_json
                ERROR_VARIABLE
                _qjs_abi_ptr_err
                GET
                "${_qjs_abi_text}"
                pointer_size)
            if(NOT _qjs_abi_ptr_err AND _qjs_abi_ptr_json)
                set(_qjs_abi_ptr_size "${_qjs_abi_ptr_json}")
            endif()
        else()
            string(REGEX MATCH "#define[ \t]+QJS_ABI_SIZE_JSString[ \t]+\\(?([0-9]+)\\)?"
                         _qjs_abi_match "${_qjs_abi_text}")
            if(_qjs_abi_match)
                set(_qjs_abi_js_string_size "${CMAKE_MATCH_1}")
            endif()
            string(REGEX MATCH "#define[ \t]+QJS_ABI_POINTER_SIZE[ \t]+\\(?([0-9]+)\\)?"
                         _qjs_abi_ptr_match "${_qjs_abi_text}")
            if(_qjs_abi_ptr_match)
                set(_qjs_abi_ptr_size "${CMAKE_MATCH_1}")
            endif()
        endif()
        if(_qjs_abi_ptr_size STREQUAL "4")
            if(_qjs_abi_js_string_size STREQUAL "24")
                set(_qjs_inferred_debug_build "ON")
            elseif(_qjs_abi_js_string_size STREQUAL "16")
                set(_qjs_inferred_debug_build "OFF")
            endif()
        else()
            if(_qjs_abi_js_string_size STREQUAL "40")
                set(_qjs_inferred_debug_build "ON")
            elseif(_qjs_abi_js_string_size STREQUAL "24")
                set(_qjs_inferred_debug_build "OFF")
            endif()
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
    set(_qjs_expect_ptr_size "${_qjs_abi_ptr_size}")
    if(NOT _qjs_expect_ptr_size)
        if(bundle_slug MATCHES "^wasm32" OR CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(_qjs_expect_ptr_size "4")
        else()
            set(_qjs_expect_ptr_size "8")
        endif()
    endif()
    _qjs_pregen_verify_ndebug("${manifest_path}" "${bundle_debug_build}" "${_qjs_pregen_configs}"
                              "${_qjs_pregen_use_multi}" "${_qjs_expect_ptr_size}")
    set(manifest_files "")
    set(_qjs_required_receipt "${QJS_OWN_BYTECODE_RECEIPT_FILE}")
    if(NOT _qjs_required_receipt AND QJS_BACKEND_RECEIPT_FILE)
        set(_qjs_required_receipt "${QJS_BACKEND_RECEIPT_FILE}")
    endif()
    if(_qjs_required_receipt)
        file(RELATIVE_PATH own_receipt "${CMAKE_CURRENT_BINARY_DIR}" "${_qjs_required_receipt}")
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
    if("generated/cli/qjsc.c" IN_LIST manifest_files)
        set(QJS_PREGEN_HAS_QJSC
            TRUE
            PARENT_SCOPE)
    else()
        file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/generated/cli/qjsc.c")
        set(QJS_PREGEN_HAS_QJSC
            FALSE
            PARENT_SCOPE)
    endif()
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        if(_qjs_expect_ptr_size STREQUAL "4")
            if(bundle_debug_build STREQUAL "ON")
                set(_qjs_expect_debug_int 1)
                set(_qjs_expect_jsstring_size 24)
            else()
                set(_qjs_expect_debug_int 0)
                set(_qjs_expect_jsstring_size 16)
            endif()
        else()
            if(bundle_debug_build STREQUAL "ON")
                set(_qjs_expect_debug_int 1)
                set(_qjs_expect_jsstring_size 40)
            else()
                set(_qjs_expect_debug_int 0)
                set(_qjs_expect_jsstring_size 24)
            endif()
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
                "#error Pregen bundle requires debug_build=ON (NDEBUG undefined, ${_qjs_expect_jsstring_size}-byte JSString), but target defines NDEBUG\n"
                "#endif\n"
                "#else\n"
                "#ifndef NDEBUG\n"
                "#error Pregen bundle requires debug_build=OFF (NDEBUG defined, ${_qjs_expect_jsstring_size}-byte JSString), but target does not define NDEBUG\n"
                "#endif\n"
                "#endif\n"
                "typedef struct QJSPregenJSStringABI {\n"
                "    uint32_t len_flags;\n"
                "    uint32_t hash_flags;\n"
                "    uint32_t hash_next;\n"
                "    void *first_weak_ref;\n"
                "#ifndef NDEBUG\n"
                "    void *link_prev;\n"
                "    void *link_next;\n"
                "#endif\n"
                "} QJSPregenJSStringABI;\n"
                "_Static_assert(sizeof(QJSPregenJSStringABI) == ${_qjs_expect_jsstring_size},\n"
                "               \"Effective JSString ABI size does not match pregen bundle (expected ${_qjs_expect_jsstring_size} bytes)\");\n"
                "${_qjs_receipt_jsstring_check}"
                "_Static_assert(sizeof(void *) == ${_qjs_expect_ptr_size} && sizeof(double) == 8 && FLT_RADIX == 2 &&\n"
                "               DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024,\n"
                "               \"Pregen bundle requires ${_qjs_expect_ptr_size}-byte pointer IEEE binary64 target ABI\");\n"
                "#if defined(__FAST_MATH__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__ > 0)\n"
                "#error Pregen bundle requires IEEE double arithmetic without fast-math\n"
                "#endif\n")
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
