/* RegExp.prototype.test: validate R, ToString(S), then fast zero-alloc exec
 * when R is an ordinary RegExp with unmodified intrinsic exec (preserving exact
 * observable lastIndex read/write semantics), falling back to JS_RegExpExec
 * whenever exec is overridden, exotic, or under interrupt hooks.
 */
int lre_get_alloc_count(const uint8_t *bc_buf);

#ifdef QJS_PROPERTY_IC
#if defined(__GNUC__) || defined(__clang__)
typedef struct __attribute__((__may_alias__)) js_regexp_test_proto_cache {
#else
typedef struct js_regexp_test_proto_cache {
#endif
    JSContext *ctx;
    uint64_t epoch;
    uint64_t mega_epoch;
    JSObject *proto;
    JSShape *proto_shape;
    JSObject *exec_obj;
    uint32_t proto_prop_count;
    uint32_t exec_slot;
} js_regexp_test_proto_cache_t;

#ifdef QJS_UNIFIED_TLS_HEADER
#include QJS_UNIFIED_TLS_HEADER
QJS_UNIFIED_TLS_ASSERT_SLOT(js_regexp_test_proto_cache_t, 1, REGEXP_TEST_CACHE,
                            "unified TLS regexp_test_cache layout");
static inline __attribute__((always_inline)) js_regexp_test_proto_cache_t *
js_regexp_test_cache_tls_ptr(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(REGEXP_TEST_CACHE, js_regexp_test_proto_cache_t);
}
#elif defined(_MSC_VER)
static __declspec(thread) js_regexp_test_proto_cache_t js_regexp_test_cache;
static inline js_regexp_test_proto_cache_t *js_regexp_test_cache_tls_ptr(void)
{
    return &js_regexp_test_cache;
}
#elif defined(QJS_FAST_TLS_VAR)
QJS_FAST_TLS_VAR(js_regexp_test_proto_cache_t, js_regexp_test_cache, 64)
#elif defined(__wasi__) && !defined(_REENTRANT) && !defined(__wasm_atomics__)
static js_regexp_test_proto_cache_t js_regexp_test_cache;
static inline js_regexp_test_proto_cache_t *js_regexp_test_cache_tls_ptr(void)
{
    return &js_regexp_test_cache;
}
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
static _Thread_local js_regexp_test_proto_cache_t js_regexp_test_cache;
static inline js_regexp_test_proto_cache_t *js_regexp_test_cache_tls_ptr(void)
{
    return &js_regexp_test_cache;
}
#elif defined(__GNUC__) || defined(__clang__)
static __thread js_regexp_test_proto_cache_t js_regexp_test_cache;
static inline js_regexp_test_proto_cache_t *js_regexp_test_cache_tls_ptr(void)
{
    return &js_regexp_test_cache;
}
#else
static js_regexp_test_proto_cache_t js_regexp_test_cache;
static inline js_regexp_test_proto_cache_t *js_regexp_test_cache_tls_ptr(void)
{
    return &js_regexp_test_cache;
}
#endif
#endif

static inline bool js_regexp_test_has_intrinsic_exec(JSContext *ctx, JSObject *ro)
{
#ifdef QJS_PROPERTY_IC
    if (likely(JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP]))) {
        JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
        JSShape *osh = ro->shape;
        JSShape *psh = proto->shape;
        if (likely(osh->proto == proto && osh->prop_count == 1 && !osh->deleted_prop_count &&
                   get_shape_prop(osh)[0].atom == JS_ATOM_lastIndex && !proto->is_exotic &&
                   !psh->deleted_prop_count)) {
            uint64_t epoch = ctx->rt->property_ic_epoch;
            uint64_t mega_epoch = ctx->rt->property_ic_mega_epoch;
            js_regexp_test_proto_cache_t *c = js_regexp_test_cache_tls_ptr();
            if (likely(epoch && mega_epoch && proto->is_prototype && c->ctx == ctx &&
                       c->epoch == epoch && c->mega_epoch == mega_epoch && c->proto == proto &&
                       c->proto_shape == psh && c->proto_prop_count == (uint32_t)psh->prop_count)) {
                JSValue ev = proto->prop[c->exec_slot].u.value;
                if (likely(JS_VALUE_GET_TAG(ev) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(ev) == c->exec_obj))
                    return true;
            }
            JSProperty *pr;
            JSShapeProperty *prs = find_own_property(&pr, proto, JS_ATOM_exec);
            if (prs) {
                if ((prs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
                    return false;
                if (!JS_IsCFunction(ctx, pr->u.value,
#ifdef QJS_REGEXP_TEST_NATIVE_EXEC
                                    JS_FrameRegExpExec,
#else
                                    js_regexp_exec,
#endif
                                    0))
                    return false;
                JSObject *eobj = JS_VALUE_GET_OBJ(pr->u.value);
                if (eobj->u.cfunc.realm != ctx)
                    return false;
                if (epoch && mega_epoch) {
                    proto->is_prototype = true;
                    c->ctx = ctx;
                    c->epoch = epoch;
                    c->mega_epoch = mega_epoch;
                    c->proto = proto;
                    c->proto_shape = psh;
                    c->exec_obj = eobj;
                    c->proto_prop_count = (uint32_t)psh->prop_count;
                    c->exec_slot = (uint32_t)(pr - proto->prop);
                }
                return true;
            }
        }
    }
#endif
    JSObject *cur = ro;
    unsigned depth = 0;
    while (cur && !cur->is_exotic && depth++ < 4) {
        JSProperty *pr;
        JSShapeProperty *prs = find_own_property(&pr, cur, JS_ATOM_exec);
        if (prs) {
            if ((prs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
                return false;
            if (!JS_IsCFunction(ctx, pr->u.value,
#ifdef QJS_REGEXP_TEST_NATIVE_EXEC
                                JS_FrameRegExpExec,
#else
                                js_regexp_exec,
#endif
                                0))
                return false;
            return JS_VALUE_GET_OBJ(pr->u.value)->u.cfunc.realm == ctx;
        }
        cur = cur->shape->proto;
    }
    return false;
}

JSValue JS_FrameRegExpTest(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue str_val, val;
    bool borrowed_str = false;
    bool ret;

    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);

    /* ES 22.2.6.15 step 3: ToString(S) MUST run before inspecting R.exec. */
    if (likely(argc >= 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)) {
        str_val = argv[0];
        borrowed_str = true;
    } else {
        str_val = JS_ToString(ctx, argc >= 1 ? argv[0] : JS_UNDEFINED);
        if (unlikely(JS_IsException(str_val)))
            return JS_EXCEPTION;
    }

    {
        JSObject *ro = JS_VALUE_GET_OBJ(this_val);
        if (likely(ro->class_id == JS_CLASS_REGEXP && !ro->is_exotic &&
                   !ctx->rt->interrupt_handler && !js_check_stack_overflow(ctx->rt, 4096) &&
                   js_regexp_test_has_intrinsic_exec(ctx, ro))) {
            JSRegExp *re = &ro->u.regexp;
            int64_t last_index = 0;
            uint8_t *re_bytecode;
            int re_flags, alloc_count, shift, rc;
            uint8_t *small_capture[32];
            uint8_t **capture = NULL;
            JSString *s;
            uint8_t *str_buf;

            /* Read lastIndex non-observably from slot 0 when standard int32; else fall back. */
            if (likely(ro->shape->prop_count >= 1 &&
                       get_shape_prop(ro->shape)[0].atom == JS_ATOM_lastIndex &&
                       (get_shape_prop(ro->shape)[0].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                       JS_VALUE_GET_TAG(ro->prop[0].u.value) == JS_TAG_INT)) {
                int32_t li = JS_VALUE_GET_INT(ro->prop[0].u.value);
                last_index = li > 0 ? (int64_t)li : 0;
            } else {
                if (borrowed_str) {
                    str_val = js_dup(str_val);
                    borrowed_str = false;
                }
                val = JS_GetProperty(ctx, this_val, JS_ATOM_lastIndex);
                if (unlikely(JS_IsException(val) || JS_ToLengthFree(ctx, &last_index, val))) {
                    JS_FreeValue(ctx, str_val);
                    return JS_EXCEPTION;
                }
            }

            re_bytecode = str8(re->bytecode);
            re_flags = lre_get_flags(re_bytecode);
            if ((re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) == 0)
                last_index = 0;
            s = JS_VALUE_GET_STRING(str_val);
            alloc_count = lre_get_alloc_count(re_bytecode);
            if (alloc_count > 0) {
                if (likely(alloc_count <= (int)countof(small_capture))) {
                    capture = small_capture;
                } else {
                    capture = (uint8_t **)js_malloc(ctx, sizeof(capture[0]) * (size_t)alloc_count);
                    if (unlikely(!capture)) {
                        if (!borrowed_str)
                            JS_FreeValue(ctx, str_val);
                        return JS_EXCEPTION;
                    }
                }
            }
            shift = s->is_wide_char;
            str_buf = str8(s);
            if (last_index > s->len) {
                rc = 2;
            } else {
                rc = lre_exec(capture, re_bytecode, str_buf, (int)last_index, s->len, shift, ctx);
            }
            if (unlikely(rc < 0)) {
                if (capture && capture != small_capture)
                    js_free(ctx, capture);
                if (!borrowed_str)
                    JS_FreeValue(ctx, str_val);
                switch (rc) {
                case LRE_RET_TIMEOUT:
                    JS_ThrowInterrupted(ctx);
                    return JS_EXCEPTION;
                case LRE_RET_MEMORY_ERROR:
                    return JS_ThrowOutOfMemory(ctx);
                case LRE_RET_BYTECODE_ERROR:
                    return JS_ThrowInternalError(ctx, "corrupted bytecode in regexp execution");
                default:
                    abort();
                }
            }
            if (rc == 1) {
                if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) {
                    int32_t new_li = (int32_t)((capture[1] - str_buf) >> shift);
                    if (likely(!ro->is_exotic && ro->shape->prop_count >= 1 &&
                               get_shape_prop(ro->shape)[0].atom == JS_ATOM_lastIndex &&
                               (get_shape_prop(ro->shape)[0].flags &
                                (JS_PROP_TMASK | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE)) {
                        JSValue old_li = ro->prop[0].u.value;
                        ro->prop[0].u.value = js_int32(new_li);
                        if (unlikely(JS_VALUE_HAS_REF_COUNT(old_li)))
                            JS_FreeValue(ctx, old_li);
                    } else {
                        if (capture && capture != small_capture)
                            js_free(ctx, capture);
                        if (!borrowed_str)
                            JS_FreeValue(ctx, str_val);
                        if (JS_SetProperty(ctx, this_val, JS_ATOM_lastIndex, js_int32(new_li)) < 0)
                            return JS_EXCEPTION;
                        return JS_TRUE;
                    }
                }
                if (capture && capture != small_capture)
                    js_free(ctx, capture);
                if (!borrowed_str)
                    JS_FreeValue(ctx, str_val);
                return JS_TRUE;
            }
            if (capture && capture != small_capture)
                js_free(ctx, capture);
            if (!borrowed_str)
                JS_FreeValue(ctx, str_val);
            if (rc == 2 || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))) {
                if (likely(!ro->is_exotic && ro->shape->prop_count >= 1 &&
                           get_shape_prop(ro->shape)[0].atom == JS_ATOM_lastIndex &&
                           (get_shape_prop(ro->shape)[0].flags &
                            (JS_PROP_TMASK | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE)) {
                    JSValue old_li = ro->prop[0].u.value;
                    ro->prop[0].u.value = js_int32(0);
                    if (unlikely(JS_VALUE_HAS_REF_COUNT(old_li)))
                        JS_FreeValue(ctx, old_li);
                } else if (JS_SetProperty(ctx, this_val, JS_ATOM_lastIndex, js_int32(0)) < 0) {
                    return JS_EXCEPTION;
                }
            }
            return JS_FALSE;
        }
    }

    val = JS_RegExpExec(ctx, this_val, str_val);
    if (!borrowed_str)
        JS_FreeValue(ctx, str_val);
    if (JS_IsException(val))
        return JS_EXCEPTION;
    ret = !JS_IsNull(val);
    JS_FreeValue(ctx, val);
    return js_bool(ret);
}
