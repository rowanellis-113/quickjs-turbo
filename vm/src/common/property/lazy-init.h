/* Private bytecode initializers. Use a typed descriptor for both builtins and
 * dynamically owned entries so the realm keeps its original two tag bits. */
#ifndef QJS_LAZY_PROPERTY_H
#define QJS_LAZY_PROPERTY_H

enum {
    QJS_INIT_METHOD = JS_BUILTIN_ITERATOR_ZIP_KEYED + 1,
    QJS_INIT_GLOBAL,
};

typedef struct QJSPropertyInit {
    uint32_t kind;
    uint32_t func_id;
    union {
        struct QJSLazyImage *image;
        JSObject *loader;
    } u;
} QJSPropertyInit;

/* JS_DefineAutoInitProperty takes a void * even for shared, immutable entries. */
static QJSPropertyInit qjs_array_from_async_init = {JS_BUILTIN_ARRAY_FROMASYNC, 0, {NULL}};
static QJSPropertyInit qjs_iterator_zip_init = {JS_BUILTIN_ITERATOR_ZIP, 0, {NULL}};
static QJSPropertyInit qjs_iterator_zip_keyed_init = {JS_BUILTIN_ITERATOR_ZIP_KEYED, 0, {NULL}};

static inline QJSPropertyInit *qjs_deferred_init(JSProperty *pr)
{
    if (js_autoinit_get_id(pr) != JS_AUTOINIT_ID_BYTECODE)
        return NULL;
    QJSPropertyInit *init = pr->u.init.opaque;
    return init->kind >= QJS_INIT_METHOD ? init : NULL;
}

/* Called only for an AUTOINIT slot. A running loader holds its own reference. */
static inline bool qjs_global_is_loading(JSProperty *pr)
{
    QJSPropertyInit *init = qjs_deferred_init(pr);
    return init && init->kind == QJS_INIT_GLOBAL && !init->u.loader;
}

static int qjs_publish_deferred_value(JSContext *ctx, JSObject *p, JSProperty *pr,
                                      JSShapeProperty *prs, JSValue value, bool method);
static void qjs_free_deferred_init(JSRuntime *rt, QJSPropertyInit *init);
static int qjs_resolve_deferred_init(JSContext *ctx, JSObject *p, JSAtom atom, JSProperty *pr,
                                     JSShapeProperty *prs, QJSPropertyInit *init);
static int qjs_try_defer_method(JSContext *ctx, JSValueConst obj, JSAtom atom, JSValueConst method);

#endif
