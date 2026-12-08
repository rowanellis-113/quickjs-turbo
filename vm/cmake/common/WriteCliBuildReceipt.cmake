# Write a link-time build-identity receipt for the just-linked qjs CLI binary.
# Invoked as a POST_BUILD step on qjs_exe so the receipt binds the exact linked
# file's SHA-256 and size to the active backend/sanitizer configuration (stale
# binaries after CMake reconfigure without relinking keep their prior receipt).
file(SHA256 "${FILE}" _qjs_sha256)
file(SIZE "${FILE}" _qjs_bytes)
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
    "  \"backend\": \"${BACKEND}\",\n"
    "  \"sanitizer\": \"${SANITIZER}\",\n"
    "  \"hybrid_gc\": ${_qjs_hybrid_json},\n"
    "  \"system_name\": \"${SYSTEM_NAME}\",\n"
    "  \"build_type\": \"${BUILD_TYPE}\"\n"
    "}\n")
