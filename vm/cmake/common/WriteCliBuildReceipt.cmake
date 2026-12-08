# Write a link-time build-identity receipt for the just-linked qjs CLI binary.
# Invoked as a POST_BUILD step on qjs_exe so the receipt binds the exact linked
# file's SHA-256 and size to the active preprocessed backend and sanitizer mode.
file(SHA256 "${FILE}" _qjs_sha256)
file(SIZE "${FILE}" _qjs_bytes)

if(DEFINED PROBE_OBJ)
    set(_qjs_backend "unverified")
    if(EXISTS "${PROBE_OBJ}")
        file(STRINGS "${PROBE_OBJ}" _probe_hits REGEX "QJS_TURBO_COMPILED_BACKEND=[A-Za-z0-9_]+;")
        foreach(_hit IN LISTS _probe_hits)
            if(_hit MATCHES "QJS_TURBO_COMPILED_BACKEND=([A-Za-z0-9_]+);")
                set(_qjs_compiled_backend "${CMAKE_MATCH_1}")
                if(_qjs_compiled_backend STREQUAL "C_FALLBACK")
                    set(_qjs_backend "PORTABLE")
                else()
                    set(_qjs_backend "${_qjs_compiled_backend}")
                endif()
                break()
            endif()
        endforeach()
    endif()
else()
    set(_qjs_backend "${BACKEND}")
endif()

if(HYBRID_GC)
    set(_qjs_hybrid_json "true")
else()
    set(_qjs_hybrid_json "false")
endif()
file(
    WRITE "${OUT}"
    "{\n"
    "  \"schema\": 1,\n"
    "  \"qjs_sha256\": \"${_qjs_sha256}\",\n"
    "  \"qjs_bytes\": ${_qjs_bytes},\n"
    "  \"backend\": \"${_qjs_backend}\",\n"
    "  \"sanitizer\": \"${SANITIZER}\",\n"
    "  \"hybrid_gc\": ${_qjs_hybrid_json},\n"
    "  \"system_name\": \"${SYSTEM_NAME}\",\n"
    "  \"build_type\": \"${BUILD_TYPE}\"\n"
    "}\n")
