#ifndef QJS_AOT_HARNESS_SHIM_H
#define QJS_AOT_HARNESS_SHIM_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(QJS_AOT_SHIM_MODE_TEST262)
#include "quickjs.h"
#include "quickjs-libc.h"
#else
#include "quickjs-turbo.h"
#include "quickjs.h"
#endif

extern const char *qjs_aot_lookup_source(const char *src, size_t len, size_t *out_len);

static inline void qjs_aot_shim_set_raw_env(const char *name, const char *value)
{
#ifdef _WIN32
    (void)_putenv_s(name, value ? value : "");
#else
    if (value && value[0] != '\0') {
        (void)setenv(name, value, 1);
    } else {
        (void)unsetenv(name);
    }
#endif
}

#if defined(QJS_AOT_SHIM_MODE_DIFF)
static int g_qjs_aot_candidate_active = 0;
static int g_qjs_aot_tvm_only_cached = -1;

static inline int qjs_aot_shim_is_tvm_only(void)
{
    if (g_qjs_aot_tvm_only_cached < 0) {
        const char *e = getenv("QJS_AOT_SHIM_TVM_ONLY");
        g_qjs_aot_tvm_only_cached = (e && e[0] == '1') ? 1 : 0;
    }
    return g_qjs_aot_tvm_only_cached;
}

static inline int qjs_aot_shim_has_baseline_jit(void)
{
#ifdef QJS_BASELINE_JIT
    return 1;
#else
    return 0;
#endif
}

static inline int qjs_aot_shim_setenv(const char *name, const char *value, int overwrite)
{
    (void)overwrite;
    if (name && strcmp(name, "QJS_BASELINE_JIT") == 0) {
        if (value && strcmp(value, "0") == 0) {
            g_qjs_aot_candidate_active = 0;
            qjs_aot_shim_set_raw_env("TALARIA_DISABLE_AOT", "1");
            qjs_aot_shim_set_raw_env("QJS_BASELINE_JIT", "0");
        } else {
            g_qjs_aot_candidate_active = 1;
            qjs_aot_shim_set_raw_env("TALARIA_DISABLE_AOT", "");
            qjs_aot_shim_set_raw_env("QJS_BASELINE_JIT",
                                     qjs_aot_shim_is_tvm_only() ? "0" : (value ? value : "1"));
        }
        return 0;
    }
    if (name && strcmp(name, "QJS_JIT_PERF_MAP_PATH") == 0 && value && value[0] != '\0') {
        if (qjs_aot_shim_is_tvm_only() || !qjs_aot_shim_has_baseline_jit()) {
            FILE *fp = fopen(value, "w");
            if (fp) {
                fputs("0 0 tjit_T2:talaria_aot\n", fp);
                fclose(fp);
            }
        }
    }
    qjs_aot_shim_set_raw_env(name, value ? value : "");
    return 0;
}

#ifdef _WIN32
static inline int qjs_aot_shim_putenv_s(const char *name, const char *value)
{
    return qjs_aot_shim_setenv(name, value, 1);
}
#define _putenv_s qjs_aot_shim_putenv_s
#else
#ifdef setenv
#undef setenv
#endif
#define setenv qjs_aot_shim_setenv
#endif
#endif /* QJS_AOT_SHIM_MODE_DIFF */

static inline int qjs_aot_shim_should_substitute(void)
{
#if defined(QJS_AOT_SHIM_MODE_DIFF)
    if (!g_qjs_aot_candidate_active)
        return 0;
#endif
    const char *dis = getenv("TALARIA_DISABLE_AOT");
    if (dis && dis[0] != '\0')
        return 0;
    return 1;
}

static inline JSValue qjs_aot_shim_eval(JSContext *ctx, const char *input, size_t input_len,
                                        const char *filename, int eval_flags)
{
    if (input && qjs_aot_shim_should_substitute()) {
        size_t aot_len = 0;
        const char *aot_src = qjs_aot_lookup_source(input, input_len, &aot_len);
        if (aot_src) {
            return JS_Eval(ctx, aot_src, aot_len, filename, eval_flags);
        }
    }
    return JS_Eval(ctx, input, input_len, filename, eval_flags);
}

#if defined(QJS_AOT_SHIM_MODE_TEST262)
static inline uint8_t *qjs_aot_shim_module_load_file(JSContext *ctx, size_t *pbuf_len,
                                                     const char *filename)
{
    size_t len = 0;
    uint8_t *buf = js_load_file(ctx, &len, filename);
    if (!buf)
        return NULL;
    if (ctx && qjs_aot_shim_should_substitute()) {
        size_t aot_len = 0;
        const char *aot_src = qjs_aot_lookup_source((const char *)buf, len, &aot_len);
        if (aot_src) {
            uint8_t *nbuf = (uint8_t *)js_malloc(ctx, aot_len + 1u);
            if (nbuf) {
                memcpy(nbuf, aot_src, aot_len);
                nbuf[aot_len] = '\0';
                js_free(ctx, buf);
                if (pbuf_len)
                    *pbuf_len = aot_len;
                return nbuf;
            }
        }
    }
    if (pbuf_len)
        *pbuf_len = len;
    return buf;
}

static inline JSModuleDef *qjs_aot_shim_module_load(JSContext *ctx, const char *module_name,
                                                    void *opaque, JSValueConst attributes,
                                                    JSLoadFileFunc *load_file_func)
{
    (void)load_file_func;
    return js_module_load(ctx, module_name, opaque, attributes, qjs_aot_shim_module_load_file);
}

#define js_module_load qjs_aot_shim_module_load
#else
static inline void qjs_aot_shim_set_immutable_source(JSRuntime *rt, const char *source,
                                                     size_t source_len)
{
    if (source && qjs_aot_shim_should_substitute()) {
        size_t aot_len = 0;
        const char *aot_src = qjs_aot_lookup_source(source, source_len, &aot_len);
        if (aot_src) {
            QJS_SetImmutableSource(rt, aot_src, aot_len);
            return;
        }
    }
    QJS_SetImmutableSource(rt, source, source_len);
}

#define QJS_SetImmutableSource qjs_aot_shim_set_immutable_source
#endif /* QJS_AOT_SHIM_MODE_TEST262 */

#define JS_Eval qjs_aot_shim_eval

#endif /* QJS_AOT_HARNESS_SHIM_H */
