/* Thread-local unified hot-cache storage for Android x86-64 (4-slot %fs:0 TCB cache). MIT. */
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "src/x86/android/android-x86-tls.h"

typedef struct QJSAndroidX86FastVMTLS {
    _Alignas(8) struct JSFrameSharedAnchor *shared_top;
    _Alignas(16) unsigned char regexp_empty_cache[192];
    _Alignas(16) unsigned char regexp_test_cache[64];
    _Alignas(16) unsigned char for_in_proto_cache[48];
    _Alignas(16) unsigned char array_slice_cache[80];
    _Alignas(16) unsigned char array_iter_cache[80];
    _Alignas(16) unsigned char regexp_sym_replace_cache[64];
    _Alignas(16) unsigned char date_fields_cache[96];
    _Alignas(16) unsigned char fast_in_proto_cache[2048];
    _Alignas(16) unsigned char json_decline_tok[32];
} QJSAndroidX86FastVMTLS;

_Static_assert(offsetof(QJSAndroidX86FastVMTLS, shared_top) == QJS_ANDROID_X86_TLS_OFF_SHARED_TOP &&
                   offsetof(QJSAndroidX86FastVMTLS, regexp_empty_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_REGEXP_EMPTY_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, regexp_test_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_REGEXP_TEST_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, for_in_proto_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_FOR_IN_PROTO_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, array_slice_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_ARRAY_SLICE_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, array_iter_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_ARRAY_ITER_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, regexp_sym_replace_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_REGEXP_SYM_REPLACE_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, date_fields_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_DATE_FIELDS_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, fast_in_proto_cache) ==
                       QJS_ANDROID_X86_TLS_OFF_FAST_IN_PROTO_CACHE &&
                   offsetof(QJSAndroidX86FastVMTLS, json_decline_tok) ==
                       QJS_ANDROID_X86_TLS_OFF_JSON_DECLINE_TOK,
               "Android x86-64 unified TLS layout mismatch");

static _Alignas(64) _Thread_local QJSAndroidX86FastVMTLS qjs_android_x86_fast_vm_tls;
__attribute__((visibility("hidden"))) _Alignas(64)
    QJSAndroidX86TlsSlot qjs_android_x86_tls_slots[QJS_ANDROID_X86_TLS_CACHE_SLOTS] = {{0}};
static pthread_key_t qjs_android_x86_tls_dtor_key;
static pthread_once_t qjs_android_x86_tls_key_once = PTHREAD_ONCE_INIT;
static _Atomic(int) qjs_android_x86_tls_key_ready;

static void qjs_android_x86_tls_owner_dtor(void *arg)
{
    uintptr_t idx1 = (uintptr_t)arg;
    if (idx1 >= 1u && idx1 <= QJS_ANDROID_X86_TLS_CACHE_SLOTS) {
        atomic_store_explicit(&qjs_android_x86_tls_slots[idx1 - 1u].tsd, 2u, memory_order_release);
    }
}

static void qjs_android_x86_tls_create_key(void)
{
    if (pthread_key_create(&qjs_android_x86_tls_dtor_key, qjs_android_x86_tls_owner_dtor) == 0) {
        atomic_store_explicit(&qjs_android_x86_tls_key_ready, 1, memory_order_release);
    }
}

static __attribute__((constructor)) void qjs_android_x86_tls_lib_init(void)
{
    pthread_once(&qjs_android_x86_tls_key_once, qjs_android_x86_tls_create_key);
}

static __attribute__((destructor)) void qjs_android_x86_tls_lib_fini(void)
{
    if (atomic_exchange_explicit(&qjs_android_x86_tls_key_ready, 0, memory_order_acq_rel)) {
        for (unsigned i = 0; i < QJS_ANDROID_X86_TLS_CACHE_SLOTS; i++) {
            atomic_store_explicit(&qjs_android_x86_tls_slots[i].tsd, 2u, memory_order_release);
        }
        pthread_key_delete(qjs_android_x86_tls_dtor_key);
    }
}

__attribute__((visibility("hidden"), noinline)) void *qjs_android_x86_get_tls_slow(uintptr_t tsd)
{
    pthread_once(&qjs_android_x86_tls_key_once, qjs_android_x86_tls_create_key);
    QJSAndroidX86FastVMTLS *p = &qjs_android_x86_fast_vm_tls;
    if (tsd < 8u)
        return p;
    if (!atomic_load_explicit(&qjs_android_x86_tls_key_ready, memory_order_acquire))
        return p;
    for (unsigned i = 0; i < QJS_ANDROID_X86_TLS_CACHE_SLOTS; i++) {
        uintptr_t cur =
            atomic_load_explicit(&qjs_android_x86_tls_slots[i].tsd, memory_order_acquire);
        if (cur == tsd)
            return qjs_android_x86_tls_slots[i].ptr;
        if (cur == 0u || cur == 2u) {
            uintptr_t expected = cur;
            if (atomic_compare_exchange_strong_explicit(&qjs_android_x86_tls_slots[i].tsd,
                                                        &expected, 1u, memory_order_acq_rel,
                                                        memory_order_relaxed)) {
                if (pthread_setspecific(qjs_android_x86_tls_dtor_key,
                                        (void *)(uintptr_t)(i + 1u)) == 0) {
                    qjs_android_x86_tls_slots[i].ptr = p;
                    atomic_store_explicit(&qjs_android_x86_tls_slots[i].tsd, tsd,
                                          memory_order_release);
                } else {
                    atomic_store_explicit(&qjs_android_x86_tls_slots[i].tsd, 2u,
                                          memory_order_release);
                }
                return p;
            }
        }
    }
    return p;
}
