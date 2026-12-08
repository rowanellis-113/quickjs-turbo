/* Private non-linked probe object emitting the exact preprocessed backend name
 * for the active build configuration (read by WriteCliBuildReceipt.cmake). MIT. */
#include "src/common/internal/turbo-config.h"

const char qjs_cli_compiled_backend_marker[] =
    "QJS_TURBO_COMPILED_BACKEND=" QJS_TURBO_EFFECTIVE_BACKEND_NAME ";";
