/* Android x86-64 unified %fs:0 4-slot fast-VM TLS cache (eliminates Bionic emutls/__tls_get_addr). MIT. */
#ifndef QJS_ANDROID_X86_TLS_H
#define QJS_ANDROID_X86_TLS_H

#define QJS_X86_TLS_PREFIX qjs_android_x86
#define QJS_X86_TLS_SEG_LOAD "movq %%fs:0, %0"
#include "src/x86/common/x86-unified-tls-header.inc"

#endif /* QJS_ANDROID_X86_TLS_H */
