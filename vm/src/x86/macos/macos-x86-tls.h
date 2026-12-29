/* macOS x86-64 unified %gs:0 4-slot fast-VM TLS cache (eliminates Darwin _tlv_get_addr). MIT. */
#ifndef QJS_MACOS_X86_TLS_H
#define QJS_MACOS_X86_TLS_H

#define QJS_X86_TLS_PREFIX qjs_macos_x86
#define QJS_X86_TLS_SEG_LOAD "movq %%gs:0, %0"
#include "src/x86/common/x86-unified-tls-header.inc"

#endif /* QJS_MACOS_X86_TLS_H */
