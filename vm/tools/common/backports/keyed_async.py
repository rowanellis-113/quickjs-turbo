"""Shared core overlays for unified Map/Set string hashing and ordinary async output.

Preserves exact logical source line counts so native creator-call and object
adapters retain identical upstream line tables across all backends.
"""


def replace_exact_lines(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Keyed/async source anchor changed: " + old[:100])
    old_lines = old.count("\n")
    new_lines = new.count("\n")
    if new_lines > old_lines:
        raise ValueError(
            f"Keyed/async overlay grew line count ({new_lines} > {old_lines}): " + old[:80]
        )
    new += "\n" * (old_lines - new_lines)
    return text.replace(old, new, 1)


def map_keys(text):
    before_lines = text.count("\n")
    has_ptr_hash = "/* float64 mixed */" in text
    text = replace_exact_lines(
        text,
        "    if (JS_REF_COUNT(p1) == 1 && p1->is_wide_char == p2->is_wide_char\n"
        "    &&  js_malloc_usable_size(ctx, p1) >= sizeof(*p1) + ((p1->len + p2->len) << p2->is_wide_char) + 1 - p1->is_wide_char) {\n"
        "        /* Concatenate in place in available space at the end of p1 */",
        "    if (JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL && p1->is_wide_char == p2->is_wide_char\n"
        "    &&  js_malloc_usable_size(ctx, p1) >= sizeof(*p1) + ((p1->len + p2->len) << p2->is_wide_char) + 1 - p1->is_wide_char) {\n"
        "        if (unlikely(p1->hash)) p1->hash = 0; /* Invalidate cached Map hash before in-place concat */",
    )
    ptr_def = "#define QJS_MAP_POINTER_HASH 1\n" if has_ptr_hash else ""
    text = replace_exact_lines(
        text,
        "static JSValueConst map_normalize_key_const(JSContext *ctx, JSValueConst key)\n"
        "{\n"
        "    return safe_const(map_normalize_key(ctx, unsafe_unconst(key)));\n"
        "}\n\n"
        "/* XXX: better hash ? */\n"
        "static uint32_t map_hash_key(JSContext *ctx, JSValueConst key)",
        "static inline JSValueConst map_normalize_key_const(JSContext *ctx, JSValueConst key) { return safe_const(map_normalize_key(ctx, unsafe_unconst(key))); }\n"
        + ptr_def
        + '#include "src/common/value/map-string-keys.inc"\n'
        + "static uint32_t map_hash_key(JSContext *ctx, JSValueConst key)",
    )
    text = replace_exact_lines(
        text,
        "    case JS_TAG_STRING:\n"
        "        h = hash_string(JS_VALUE_GET_STRING(key), 0);\n"
        "        break;\n"
        "    case JS_TAG_STRING_ROPE:\n"
        "        h = hash_string_rope(key, 0);\n"
        "        break;",
        "    case JS_TAG_STRING:\n"
        "        return js_map_flat_string_hash(JS_VALUE_GET_STRING(key)) ^ ctx->hash_seed ^ hash32((uint32_t)JS_TAG_STRING);\n"
        "    case JS_TAG_STRING_ROPE:\n"
        "        h = hash_string_rope(key, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK;\n"
        "        return h ^ ctx->hash_seed ^ hash32((uint32_t)JS_TAG_STRING);",
    )
    text = replace_exact_lines(
        text,
        "static JSMapRecord *map_find_record(JSContext *ctx, JSMapState *s,\n"
        "                                    JSValueConst key)\n"
        "{\n"
        "    struct list_head *el;\n"
        "    JSMapRecord *mr;\n"
        "    uint32_t h;\n"
        "    h = map_hash_key(ctx, key) & (s->hash_size - 1);\n"
        "    list_for_each(el, &s->hash_table[h]) {\n"
        "        mr = list_entry(el, JSMapRecord, hash_link);\n"
        "        if (js_same_value_zero(ctx, mr->key, key))\n"
        "            return mr;\n"
        "    }\n"
        "    return NULL;\n"
        "}",
        "static inline JSMapRecord *map_find_record(JSContext *ctx, JSMapState *s, JSValueConst key)\n"
        "{\n"
        "    uint32_t raw_h;\n"
        "    return js_map_find_record_hash(ctx, s, key, &raw_h);\n"
        "}",
    )
    text = replace_exact_lines(
        text,
        "    if (s->hash_size == 1)\n"
        "        new_hash_size = 4;\n"
        "    else\n"
        "        new_hash_size = s->hash_size * 2;",
        "    new_hash_size = (s->hash_size == 1) ? 8 : (s->hash_size * 2);",
    )
    text = replace_exact_lines(
        text,
        "        if (!mr->empty) {\n"
        "            h = map_hash_key(ctx, mr->key) & (new_hash_size - 1);\n"
        "            list_add_tail(&mr->hash_link, &new_hash_table[h]);\n"
        "        }\n"
        "    }\n"
        "    s->hash_table = new_hash_table;\n"
        "    s->hash_size = new_hash_size;\n"
        "    s->record_count_threshold = new_hash_size * 2;",
        "        if (!mr->empty) {\n"
        "            h = js_map_hash_key_fast(ctx, mr->key) & (new_hash_size - 1);\n"
        "            list_add_tail(&mr->hash_link, &new_hash_table[h]);\n"
        "        }\n"
        "    }\n"
        "    s->hash_table = new_hash_table;\n"
        "    s->hash_size = new_hash_size;\n"
        "    s->record_count_threshold = new_hash_size;",
    )
    text = replace_exact_lines(
        text,
        "static JSMapRecord *map_add_record(JSContext *ctx, JSMapState *s,\n"
        "                                   JSValueConst key)\n"
        "{\n"
        "    uint32_t h;\n"
        "    JSMapRecord *mr;\n"
        "\n"
        "    mr = js_malloc(ctx, sizeof(*mr));\n"
        "    if (!mr)\n"
        "        return NULL;\n"
        "    mr->ref_count = 1;\n"
        "    mr->map = s;\n"
        "    mr->empty = false;\n"
        "    if (s->is_weak) {\n"
        "        JSWeakRefRecord *wr = js_malloc(ctx, sizeof(*wr));\n"
        "        if (!wr) {\n"
        "            js_free(ctx, mr);\n"
        "            return NULL;\n"
        "        }\n"
        "        wr->kind = JS_WEAK_REF_KIND_MAP;\n"
        "        wr->u.map_record = mr;\n"
        "        insert_weakref_record(key, wr);\n"
        "        mr->key = unsafe_unconst(key);\n"
        "    } else {\n"
        "        mr->key = js_dup(key);\n"
        "    }\n"
        "    h = map_hash_key(ctx, key) & (s->hash_size - 1);\n"
        "    list_add_tail(&mr->hash_link, &s->hash_table[h]);\n"
        "    list_add_tail(&mr->link, &s->records);\n"
        "    s->record_count++;\n"
        "    if (s->record_count >= s->record_count_threshold) {\n"
        "        map_hash_resize(ctx, s);\n"
        "    }\n"
        "    return mr;\n"
        "}",
        "static JSMapRecord *map_add_record_hashed(JSContext *ctx, JSMapState *s, JSValueConst key, uint32_t raw_h)\n"
        "{\n"
        "    uint32_t h; JSMapRecord *mr = js_malloc(ctx, sizeof(*mr));\n"
        "    if (unlikely(!mr)) return NULL;\n"
        "    mr->ref_count = 1; mr->map = s; mr->empty = false;\n"
        "    if (s->is_weak) {\n"
        "        JSWeakRefRecord *wr = js_malloc(ctx, sizeof(*wr));\n"
        "        if (unlikely(!wr)) { js_free(ctx, mr); return NULL; }\n"
        "        wr->kind = JS_WEAK_REF_KIND_MAP; wr->u.map_record = mr; insert_weakref_record(key, wr); mr->key = unsafe_unconst(key);\n"
        "    } else if (JS_VALUE_GET_TAG(key) == JS_TAG_STRING_ROPE && string_rope_get_len(key) <= 4096) {\n"
        "        mr->key = js_linearize_string_rope(ctx, key); if (unlikely(JS_IsException(mr->key))) { js_free(ctx, mr); return NULL; }\n"
        "    } else { mr->key = js_dup(key); }\n"
        "    h = raw_h & (s->hash_size - 1);\n"
        "    list_add_tail(&mr->hash_link, &s->hash_table[h]);\n"
        "    list_add_tail(&mr->link, &s->records);\n"
        "    s->record_count++;\n"
        "    if (unlikely(s->record_count >= s->record_count_threshold)) map_hash_resize(ctx, s);\n"
        "    return mr;\n"
        "}\n"
        "static JSMapRecord *map_add_record(JSContext *ctx, JSMapState *s, JSValueConst key)\n"
        "{ return map_add_record_hashed(ctx, s, key, js_map_hash_key_fast(ctx, key)); }",
    )
    text = replace_exact_lines(
        text,
        "    mr = map_find_record(ctx, s, key);\n"
        "    if (mr) {\n"
        "        JS_FreeValue(ctx, mr->value);\n"
        "    } else {\n"
        "        mr = map_add_record(ctx, s, key);\n"
        "        if (!mr)\n"
        "            return JS_EXCEPTION;\n"
        "    }",
        "    { uint32_t raw_h; mr = js_map_find_record_hash(ctx, s, key, &raw_h);\n"
        "    if (mr) {\n"
        "        JS_FreeValue(ctx, mr->value);\n"
        "    } else {\n"
        "        mr = map_add_record_hashed(ctx, s, key, raw_h);\n"
        "        if (unlikely(!mr)) return JS_EXCEPTION;\n"
        "    } }",
    )
    if text.count("\n") != before_lines:
        raise ValueError("map_keys overlay changed logical line count")
    return text


def async_output(text):
    before_lines = text.count("\n")
    text = replace_exact_lines(
        text,
        "\n\nstatic void js_async_function_terminate(JSRuntime *rt, JSAsyncFunctionData *s)",
        '\n#include "src/common/promise/async-output.inc"\n'
        "static void js_async_function_terminate(JSRuntime *rt, JSAsyncFunctionData *s)",
    )
    for slot, arg, reject in ((1, "error", "true"), (0, "value", "false")):
        text = replace_exact_lines(
            text,
            f"            ret2 = JS_Call(ctx, s->resolving_funcs[{slot}], JS_UNDEFINED,\n"
            f"                           1, vc(&{arg}));",
            f"            ret2 = js_async_output_settle(ctx, s, {arg}, {reject});",
        )
    text = replace_exact_lines(
        text,
        "    promise = JS_NewPromiseCapability(ctx, s->resolving_funcs);",
        "    if (unlikely(ctx->rt->promise_hook)) { promise = JS_NewPromiseCapability(ctx, s->resolving_funcs); } else { promise = js_promise_new(ctx, JS_UNDEFINED, NULL); if (!JS_IsException(promise)) s->resolving_funcs[0] = js_dup(promise); }",
    )
    text = replace_exact_lines(
        text,
        "            /* await */\n"
        "            JS_FreeValue(ctx, func_ret); /* not used */\n"
        "            promise = js_promise_resolve(ctx, ctx->promise_ctor,\n"
        "                                         1, vc(&value), 0);\n"
        "            JS_FreeValue(ctx, value);",
        "            /* await */\n"
        "            JS_FreeValue(ctx, func_ret); /* not used */\n"
        "            { int _af = js_async_function_await_fast(ctx, s, value); if (likely(_af != 0)) { JS_FreeValue(ctx, value); if (_af < 0) goto fail; return is_success; } }\n"
        "            promise = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&value), 0);\n"
        "            JS_FreeValue(ctx, value);",
    )
    text = replace_exact_lines(
        text,
        "static int js_async_generator_await(JSContext *ctx,\n"
        "                                    JSAsyncGeneratorData *s,\n"
        "                                    JSValue value)\n"
        "{\n"
        "    JSValue promise, resolving_funcs[2], resolving_funcs1[2];\n"
        "    int i, res;\n\n"
        "    promise = js_promise_resolve(ctx, ctx->promise_ctor,\n"
        "                                 1, vc(&value), 0);",
        "static JSValue js_async_gen_core_resume_job(JSContext *ctx, int argc, JSValueConst *argv) { (void)argc; if (unlikely(js_poll_interrupts(ctx))) return JS_EXCEPTION; if (unlikely(!JS_GetOpaque(argv[0], JS_CLASS_ASYNC_GENERATOR))) return JS_UNDEFINED; return js_async_generator_resolve_function(ctx, JS_UNDEFINED, 1, &argv[1], 0, &argv[0]); }\n"
        "static int js_async_generator_await(JSContext *ctx, JSAsyncGeneratorData *s, JSValue value)\n"
        "{\n"
        "    JSValue promise, resolving_funcs[2], resolving_funcs1[2]; int i, res;\n"
        "    if (likely(!ctx->rt->promise_hook && !js_check_stack_overflow(ctx->rt, 4096) && JS_IsObject(ctx->promise_ctor))) { JSValueConst _rv = value; bool _ok = false, _dir = false; if (JS_IsObject(value)) { JSObject *_po = JS_VALUE_GET_OBJ(value); if (_po->class_id == JS_CLASS_PROMISE) { if (js_async_promise_try_fulfilled(ctx, value, &_rv)) _ok = true; } else if (ctx->interrupt_counter > 1 && js_async_value_non_thenable(ctx, value)) { _dir = true; _ok = true; } } else if (ctx->interrupt_counter > 1) { _dir = true; _ok = true; } if (_ok) { JSJobEntry *_j = qjs_job2_alloc_fast(ctx); if (unlikely(!_j)) return -1; if (unlikely(ctx->rt->promise_hook || (_dir && (ctx->interrupt_counter <= 1 || !js_async_value_non_thenable(ctx, value))) || (!_dir && !js_async_promise_try_fulfilled(ctx, value, &_rv)))) { js_free(ctx, _j); } else { if (_dir) --ctx->interrupt_counter; else js_async_promise_mark_handled(value); _j->ctx = ctx; _j->job_func = js_async_gen_core_resume_job; _j->argc = 2; _j->argv[0] = js_dup(JS_MKPTR(JS_TAG_OBJECT, s->generator)); _j->argv[1] = js_dup(_rv); list_add_tail(&_j->link, &ctx->rt->job_list); return 0; } } }\n"
        "    promise = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&value), 0);",
    )
    old_resolve_fn = """static JSValue js_promise_resolve_function_call(JSContext *ctx,
                                                JSValueConst func_obj,
                                                JSValueConst this_val,
                                                int argc, JSValueConst *argv,
                                                int flags)
{
    JSObject *p = JS_VALUE_GET_OBJ(func_obj);
    JSPromiseFunctionData *s;
    JSValueConst args[3];
    JSValueConst resolution;
    JSValue then;
    bool is_reject;

    s = p->u.promise_function_data;
    if (!s || s->presolved->already_resolved)
        return JS_UNDEFINED;
    s->presolved->already_resolved = true;
    is_reject = p->class_id - JS_CLASS_PROMISE_RESOLVE_FUNCTION;
    if (argc > 0)
        resolution = argv[0];
    else
        resolution = JS_UNDEFINED;
#ifdef ENABLE_DUMPS // JS_DUMP_PROMISE
    if (check_dump_flag(ctx->rt, JS_DUMP_PROMISE)) {
        printf("js_promise_resolving_function_call: is_reject=%d resolution=", is_reject);
        JS_DumpValue(ctx->rt, resolution);
        printf("\\n");
    }
#endif
    if (is_reject || !JS_IsObject(resolution)) {
        goto done;
    } else if (js_same_value(ctx, resolution, s->promise)) {
        JS_ThrowTypeError(ctx, "promise self resolution");
        goto fail_reject;
    }
    then = JS_GetProperty(ctx, resolution, JS_ATOM_then);
    if (JS_IsException(then)) {
        JSValue error;
    fail_reject:
        error = JS_GetException(ctx);
        fulfill_or_reject_promise(ctx, s->promise, error, true);
        JS_FreeValue(ctx, error);
    } else if (!JS_IsFunction(ctx, then)) {
        JS_FreeValue(ctx, then);
    done:
        fulfill_or_reject_promise(ctx, s->promise, resolution, is_reject);
    } else {
        args[0] = s->promise;
        args[1] = resolution;
        args[2] = then;
        JS_EnqueueJob(ctx, js_promise_resolve_thenable_job, 3, args);
        JS_FreeValue(ctx, then);
    }
    return JS_UNDEFINED;
}"""
    new_resolve_fn = """static int js_async_promise_try_fulfilled(JSContext *ctx, JSValueConst promise, JSValueConst *out_res)
{
    JSObject *po = JS_VALUE_GET_OBJ(promise); JSPromiseData *d = po->u.promise_data;
    if (!d || d->promise_state != JS_PROMISE_FULFILLED || po->is_exotic || po->shape->prop_count != 0 || po->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]) || !js_async_promise_proto_ctor_std(ctx)) return 0;
    *out_res = d->promise_result; return 1;
}
static void js_async_promise_mark_handled(JSValueConst promise)
{
    JSPromiseData *d = JS_GetOpaque(promise, JS_CLASS_PROMISE);
    if (likely(d)) d->is_handled = true;
}
static JSValue js_promise_settle(JSContext *ctx, JSValueConst promise, JSValueConst resolution, bool is_reject)
{
    JSValueConst args[3]; JSValue then;
    if (is_reject || !JS_IsObject(resolution)) { goto done; }
    else if (js_same_value(ctx, resolution, promise)) { JS_ThrowTypeError(ctx, "promise self resolution"); goto fail_reject; }
    if (js_async_value_non_thenable(ctx, resolution)) goto done;
    then = JS_GetProperty(ctx, resolution, JS_ATOM_then);
    if (JS_IsException(then)) { JSValue error; fail_reject: error = JS_GetException(ctx); fulfill_or_reject_promise(ctx, promise, error, true); JS_FreeValue(ctx, error); }
    else if (!JS_IsFunction(ctx, then)) { JS_FreeValue(ctx, then); done: fulfill_or_reject_promise(ctx, promise, resolution, is_reject); }
    else { args[0] = promise; args[1] = resolution; args[2] = then; JS_EnqueueJob(ctx, js_promise_resolve_thenable_job, 3, args); JS_FreeValue(ctx, then); }
    return JS_UNDEFINED;
}
static JSValue js_promise_resolve_function_call(JSContext *ctx, JSValueConst func_obj, JSValueConst this_val, int argc, JSValueConst *argv, int flags)
{
    JSObject *p = JS_VALUE_GET_OBJ(func_obj); JSPromiseFunctionData *s = p->u.promise_function_data; JSValueConst resolution; bool is_reject;
    if (!s || s->presolved->already_resolved) return JS_UNDEFINED;
    s->presolved->already_resolved = true; is_reject = p->class_id - JS_CLASS_PROMISE_RESOLVE_FUNCTION; resolution = argc > 0 ? argv[0] : JS_UNDEFINED;
#ifdef ENABLE_DUMPS // JS_DUMP_PROMISE
    if (check_dump_flag(ctx->rt, JS_DUMP_PROMISE)) { printf("js_promise_resolving_function_call: is_reject=%d resolution=", is_reject); JS_DumpValue(ctx->rt, resolution); printf("\\n"); }
#endif
    return js_promise_settle(ctx, s->promise, resolution, is_reject);
}"""
    text = replace_exact_lines(text, old_resolve_fn, new_resolve_fn)
    text = replace_exact_lines(
        text,
        "    if (js_create_resolving_functions(ctx, resolving_funcs, obj)) {",
        "    if (resolving_funcs && js_create_resolving_functions(ctx, resolving_funcs, obj)) {",
    )
    text = replace_exact_lines(
        text,
        "    result_promise = js_new_promise_capability(ctx, resolving_funcs, this_val);\n"
        "    if (JS_IsException(result_promise))\n"
        "        return result_promise;\n"
        "    ret = JS_Call(ctx, resolving_funcs[is_reject], JS_UNDEFINED, 1, argv);",
        "    if (!is_reject && !ctx->rt->promise_hook && !JS_IsObject(argv[0]) && js_same_value(ctx, this_val, ctx->promise_ctor)) { result_promise = js_promise_new(ctx, JS_UNDEFINED, NULL); if (unlikely(JS_IsException(result_promise))) return JS_EXCEPTION; if (unlikely(js_poll_interrupts(ctx))) { JS_FreeValue(ctx, result_promise); return JS_EXCEPTION; } fulfill_or_reject_promise(ctx, result_promise, argv[0], false); return result_promise; }\n"
        "    result_promise = js_new_promise_capability(ctx, resolving_funcs, this_val);\n"
        "    if (JS_IsException(result_promise)) return result_promise;\n"
        "    ret = JS_Call(ctx, resolving_funcs[is_reject], JS_UNDEFINED, 1, argv);",
    )
    text = replace_exact_lines(
        text,
        "static void promise_reaction_data_free(JSRuntime *rt,\n"
        "                                       JSPromiseReactionData *rd)\n"
        "{\n"
        "    JS_FreeValueRT(rt, rd->resolving_funcs[0]);\n"
        "    JS_FreeValueRT(rt, rd->resolving_funcs[1]);\n"
        "    JS_FreeValueRT(rt, rd->handler);\n"
        "    js_free_rt(rt, rd);\n"
        "}",
        "static void qjs_async_direct_reaction_free(JSRuntime *rt, JSPromiseReactionData *rd);\n"
        "static void qjs_async_direct_reaction_fire(JSContext *ctx, JSPromiseReactionData *rd, JSValueConst value, bool is_reject);\n"
        "static void promise_reaction_data_free(JSRuntime *rt, JSPromiseReactionData *rd) {\n"
        "    if (unlikely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) { qjs_async_direct_reaction_free(rt, rd); return; }\n"
        "    JS_FreeValueRT(rt, rd->resolving_funcs[0]);\n"
        "    JS_FreeValueRT(rt, rd->resolving_funcs[1]);\n"
        "    JS_FreeValueRT(rt, rd->handler);\n"
        "    js_free_rt(rt, rd); }",
    )
    text = replace_exact_lines(
        text,
        "    list_for_each_safe(el, el1, &s->promise_reactions[is_reject]) {\n"
        "        rd = list_entry(el, JSPromiseReactionData, link);",
        "    list_for_each_safe(el, el1, &s->promise_reactions[is_reject]) {\n"
        "        rd = list_entry(el, JSPromiseReactionData, link); if (likely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) { list_del(&rd->link); qjs_async_direct_reaction_fire(ctx, rd, value, is_reject); continue; }",
    )
    text = replace_exact_lines(
        text,
        "            JS_MarkValue(rt, rd->resolving_funcs[0], mark_func);\n"
        "            JS_MarkValue(rt, rd->resolving_funcs[1], mark_func);\n"
        "            JS_MarkValue(rt, rd->handler, mark_func);",
        "            if (unlikely(JS_VALUE_GET_TAG(rd->handler) == JS_TAG_UNINITIALIZED)) { JSAsyncFunctionData *_as = (JSAsyncFunctionData *)JS_VALUE_GET_PTR(rd->handler); JSContext *_ac = (JSContext *)JS_VALUE_GET_PTR(rd->resolving_funcs[0]); if (_as) mark_func(rt, &_as->header); if (_ac) mark_func(rt, &_ac->header); } else {\n"
        "            JS_MarkValue(rt, rd->resolving_funcs[0], mark_func); JS_MarkValue(rt, rd->resolving_funcs[1], mark_func);\n"
        "            JS_MarkValue(rt, rd->handler, mark_func); }",
    )
    if text.count("\n") != before_lines:
        raise ValueError("async_output overlay changed logical line count")
    return text


from fast_pools_overlay import (
    apply_fast_pools_overlay,
    free_and_generator_fast_paths,
    shared_source_and_compile_trim,
    string_key_lookup,
    value_fast_paths,
)


def core_overlay(text):
    return apply_fast_pools_overlay(async_output(map_keys(text)))
