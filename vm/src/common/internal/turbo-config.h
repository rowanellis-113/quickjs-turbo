/* Internal process-wide defaults and hook registry for QuickJS-Turbo. */
#ifndef QJS_TURBO_CONFIG_H
#define QJS_TURBO_CONFIG_H

#include <stddef.h>
#include <stdint.h>
#include "quickjs-turbo.h"

#ifndef QJS_TURBO_BACKEND_ID
#define QJS_TURBO_BACKEND_ID 0
#endif

#ifndef QJS_TURBO_BACKEND_NAME
#define QJS_TURBO_BACKEND_NAME "C_FALLBACK"
#endif

#if (QJS_TURBO_BACKEND_ID == 7) &&                                                                 \
    ((defined(QJS_WASM_FALLBACK_PORTABLE) && QJS_WASM_FALLBACK_PORTABLE) ||                        \
     (defined(QJS_WASM_TAILCALL) && !QJS_WASM_TAILCALL))
#define QJS_TURBO_EFFECTIVE_BACKEND_ID 0
#define QJS_TURBO_EFFECTIVE_BACKEND_NAME "C_FALLBACK"
#else
#define QJS_TURBO_EFFECTIVE_BACKEND_ID QJS_TURBO_BACKEND_ID
#define QJS_TURBO_EFFECTIVE_BACKEND_NAME QJS_TURBO_BACKEND_NAME
#endif

#ifndef QJS_TURBO_PREGEN_ASM
#define QJS_TURBO_PREGEN_ASM 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*qjs_turbo_tail_apply_fn)(int tail_enabled);
typedef int (*qjs_turbo_tail_query_fn)(void);

void qjs_turbo_register_own_bytecode_hooks(qjs_turbo_tail_apply_fn apply_fn,
                                           qjs_turbo_tail_query_fn query_fn);

/* Effective defaults combining explicit C API overrides and environment fallbacks. */
int qjs_turbo_own_bytecode_tail_disabled(void);
int qjs_turbo_own_bytecode_tail_active(void);
int qjs_turbo_default_property_ic_mode(void);
uint32_t qjs_turbo_default_property_ic_warmup(void);
int qjs_turbo_default_frame_backend_disabled(void);
int qjs_turbo_default_hybrid_gc_disabled(void);
int qjs_turbo_default_binding_cell_disabled(void);
int qjs_turbo_default_fast_value_pools(void);
int qjs_turbo_default_jit_disabled(void);
uint64_t qjs_turbo_next_runtime_mega_epoch(void);

static inline int qjs_turbo_valid_tristate(int32_t v)
{
    return v == QJS_TURBO_DEFAULT || v == QJS_TURBO_OFF || v == QJS_TURBO_ON;
}

static inline int qjs_turbo_valid_options(const QJSTurboOptions *opts)
{
    uint32_t fp_bits;
    uint32_t jit_bits;
    if (!opts)
        return 0;
    if (opts->struct_size != 0 && opts->struct_size != sizeof(*opts))
        return 0;
    if (!qjs_turbo_valid_tristate(opts->own_bytecode_tail) ||
        !qjs_turbo_valid_tristate(opts->property_ic) ||
        !qjs_turbo_valid_tristate(opts->frame_backend) ||
        !qjs_turbo_valid_tristate(opts->hybrid_gc) ||
        !qjs_turbo_valid_tristate(opts->binding_cell) ||
        opts->property_ic_warmup < QJS_TURBO_DEFAULT)
        return 0;
    if ((opts->flags & ~QJS_TURBO_OPT_VALID_MASK) != 0u)
        return 0;
    fp_bits = opts->flags & QJS_TURBO_OPT_FAST_POOLS_MASK;
    jit_bits = opts->flags & QJS_TURBO_OPT_JIT_MASK;
#ifdef QJS_TURBO_NO_CORE_OVERLAY
    if (fp_bits & QJS_TURBO_OPT_FAST_POOLS_ON)
        return 0;
#endif
    if ((fp_bits & (fp_bits - 1u)) != 0u || (jit_bits & (jit_bits - 1u)) != 0u)
        return 0;
    return 1;
}

#ifdef QJS_TEST_CTOR_CACHE_PROBES
void qjs_test_ctor_cache_record_hit(void);
void qjs_test_ctor_cache_record_miss(void);
void qjs_test_ctor_cache_record_decline(void);
void qjs_test_ctor_cache_get_stats(uint64_t out[3]);
void qjs_test_ctor_cache_reset_stats(void);
uint32_t qjs_test_runtime_mega_serial_swap(uint32_t new_val);
#endif

#ifdef __cplusplus
}
#endif

#endif /* QJS_TURBO_CONFIG_H */
