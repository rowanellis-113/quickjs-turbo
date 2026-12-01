"""Realm-isolation core overlay for the pinned QuickJS-NG 0.17.0 base.

DEFAULT ON. This overlay is applied by --realm-isolation / QJS_REALM_ISOLATION,
which defaults to ON in all official builds. Its two guest-visible contracts
are updated in lockstep with this overlay: (1) check_debugger.py pins the
realm-on debugger-OFF generated core baseline, and (2) the native class-host
owner test expects CData callbacks in the function's owning realm instead of
the caller context. Do not enable this overlay without keeping both pins in
sync; the ABI / receipt / debugger-baseline iron law still holds because every
change is a reviewed core overlay with preserved logical line count.

Fixes applied as line-count-preserving source overlays so the pinned core's
logical line table stays byte-identical for native creator-call proofs:

  A) promise reaction jobs are queued in the handler's realm
     (NewPromiseReactionJob), not the realm that settled the promise;
  B) C data functions (JS_NewCFunctionData) record and switch to their owning
     realm on call, using the same dup/free/mark pattern as NG's native
     JS_NewCFunction (p->u.cfunc.realm). C closures are intentionally left
     unchanged: they register with a NULL GC mark, so adding a realm to them
     breaks their finalization lifecycle (api-test closure_finalized); they
     are rare in practice and not needed for the Web-API binding case.

The helper body for (A) lives in vm/src/common/call/realm-isolation.inc; (B)
is inline single-line edits that preserve the pinned core's line count.
"""


def _replace_exact_lines(text, old, new, label):
    if text.count(old) != 1:
        raise ValueError(
            "realm-isolation anchor changed (%d matches): %s" % (text.count(old), label)
        )
    old_lines = old.count("\n")
    new_lines = new.count("\n")
    if new_lines > old_lines:
        raise ValueError(
            "realm-isolation overlay grew line count (%d > %d): %s" % (new_lines, old_lines, label)
        )
    new += "\n" * (old_lines - new_lines)
    return text.replace(old, new, 1)


def core_overlay(text):
    before = text.count("\n")

    # ============ Fix A: promise reaction job realm ============
    anchor = (
        "    return realm;\n"
        "}\n"
        "\n"
        "static JSValue js_create_from_ctor(JSContext *ctx, JSValueConst ctor,\n"
        "                                   int class_id)\n"
        "{\n"
    )
    repl = (
        "    return realm;\n"
        "}\n"
        '#include "src/common/call/realm-isolation.inc"\n'
        "static JSValue js_create_from_ctor(JSContext *ctx, JSValueConst ctor, int class_id)\n"
        "{\n"
        "\n"
    )
    text = _replace_exact_lines(text, anchor, repl, "realm helper include")

    text = _replace_exact_lines(
        text,
        "        args[4] = value;\n"
        "        JS_EnqueueJob(ctx, promise_reaction_job, 5, args);\n"
        "        list_del(&rd->link);\n",
        "        args[4] = value;\n"
        "        js_enqueue_reaction(ctx, promise_reaction_job, args);\n"
        "        list_del(&rd->link);\n",
        "reaction enqueue (settle)",
    )
    text = _replace_exact_lines(
        text,
        "        args[4] = s->promise_result;\n"
        "        JS_EnqueueJob(ctx, promise_reaction_job, 5, args);\n"
        "        for(i = 0; i < 2; i++)\n",
        "        args[4] = s->promise_result;\n"
        "        js_enqueue_reaction(ctx, promise_reaction_job, args);\n"
        "        for(i = 0; i < 2; i++)\n",
        "reaction enqueue (then)",
    )

    text = _replace_exact_lines(
        text,
        "    assert(argc == 5);\n    handler = argv[2];",
        "    assert(argc == 5 || argc == 6);\n    handler = argv[2];",
        "optional cross-realm job root",
    )

    text = _replace_exact_lines(
        text,
        """static __exception int perform_promise_then(JSContext *ctx,
                                            JSValueConst promise,
                                            JSValueConst *resolve_reject,
                                            JSValueConst *cap_resolving_funcs)
{
    JSPromiseData *s = JS_GetOpaque(promise, JS_CLASS_PROMISE);
    JSPromiseReactionData *rd_array[2], *rd;
    int i, j;

    rd_array[0] = NULL;
    rd_array[1] = NULL;
""",
        """static __exception int perform_promise_then(JSContext *ctx, JSValueConst promise,
                    JSValueConst *resolve_reject, JSValueConst *cap_resolving_funcs)
{
    JSPromiseData *s = JS_GetOpaque(promise, JS_CLASS_PROMISE);
    JSPromiseReactionData *rd_array[2], *rd;
    int i, j, ret;
    if (s->promise_state == JS_PROMISE_FULFILLED) {
        ret = js_enqueue_fulfilled_reaction(ctx, promise_reaction_job, resolve_reject[0], cap_resolving_funcs, s->promise_result);
        if (ret == 0) s->is_handled = true;
        return ret;
    }
""",
        "enqueue fulfilled reactions directly",
    )

    # ============ Fix B: C data functions own a realm ============
    # B1. Add a realm field to JSCFunctionDataRecord (merge onto magic line).
    text = _replace_exact_lines(
        text,
        "    uint8_t data_len;\n"
        "    uint16_t magic;\n"
        "    JSValue data[];\n"
        "} JSCFunctionDataRecord;\n",
        "    uint8_t data_len;\n"
        "    uint16_t magic; JSContext *realm;\n"
        "    JSValue data[];\n"
        "} JSCFunctionDataRecord;\n",
        "cdata realm field",
    )
    # B2. Record realm at creation (dup, exactly like JS_NewCFunction).
    text = _replace_exact_lines(
        text,
        "    s->magic = magic;\n"
        "    for(i = 0; i < data_len; i++)\n"
        "        s->data[i] = js_dup(data[i]);\n",
        "    s->magic = magic; s->realm = JS_DupContext(ctx);\n"
        "    for(i = 0; i < data_len; i++)\n"
        "        s->data[i] = js_dup(data[i]);\n",
        "cdata creation realm",
    )
    # B3. Free realm in cdata finalizer (compress loop to free a line).
    text = _replace_exact_lines(
        text,
        "    if (s) {\n"
        "        for(i = 0; i < s->data_len; i++) {\n"
        "            JS_FreeValueRT(rt, s->data[i]);\n"
        "        }\n"
        "        js_free_rt(rt, s);\n"
        "    }\n",
        "    if (s) {\n"
        "        for(i = 0; i < s->data_len; i++) JS_FreeValueRT(rt, s->data[i]);\n"
        "        if (s->realm) JS_FreeContext(s->realm); js_free_rt(rt, s);\n"
        "\n"
        "    }\n",
        "cdata finalizer realm",
    )
    # B4. Mark realm in cdata mark (compress loop to free a line).
    text = _replace_exact_lines(
        text,
        "    if (s) {\n"
        "        for(i = 0; i < s->data_len; i++) {\n"
        "            JS_MarkValue(rt, s->data[i], mark_func);\n"
        "        }\n"
        "    }\n",
        "    if (s) {\n"
        "        for(i = 0; i < s->data_len; i++) JS_MarkValue(rt, s->data[i], mark_func);\n"
        "        if (s->realm) mark_func(rt, &s->realm->header);\n"
        "        \n"
        "    }\n",
        "cdata mark realm",
    )
    # B5. Switch realm on call: cdata (the TODO line).
    text = _replace_exact_lines(
        text,
        "    rt->current_stack_frame = sf;\n"
        "    // TODO(bnoordhuis) switch realms like js_call_c_function does\n"
        "    sf->is_strict_mode = false;\n"
        "    sf->is_constructor = (flags & JS_CALL_FLAG_CONSTRUCTOR) != 0;\n"
        "    sf->cur_func = unsafe_unconst(func_obj);\n"
        "    sf->arg_count = argc;\n"
        "    ret = s->func(ctx, this_val, argc, arg_buf, s->magic, vc(s->data));\n",
        "    rt->current_stack_frame = sf;\n"
        "    ctx = s->realm ? s->realm : ctx; /* switch to owning realm */\n"
        "    sf->is_strict_mode = false;\n"
        "    sf->is_constructor = (flags & JS_CALL_FLAG_CONSTRUCTOR) != 0;\n"
        "    sf->cur_func = unsafe_unconst(func_obj);\n"
        "    sf->arg_count = argc;\n"
        "    ret = s->func(ctx, this_val, argc, arg_buf, s->magic, vc(s->data));\n",
        "cdata call realm switch",
    )
    # B6. Resolve realm in JS_GetFunctionRealm: add cdata case before default.
    # Compress the bound-function block to a single line to make room.
    text = _replace_exact_lines(
        text,
        "    case JS_CLASS_BOUND_FUNCTION:\n"
        "        {\n"
        "            JSBoundFunction *bf = p->u.bound_function;\n"
        "            realm = JS_GetFunctionRealm(ctx, bf->func_obj);\n"
        "        }\n"
        "        break;\n"
        "    default:\n"
        "        realm = ctx;\n"
        "        break;\n"
        "    }\n"
        "    return realm;\n"
        "}\n",
        "    case JS_CLASS_BOUND_FUNCTION: { JSBoundFunction *bf = p->u.bound_function; realm = JS_GetFunctionRealm(ctx, bf->func_obj); } break;\n"
        "    case JS_CLASS_C_FUNCTION_DATA: { JSCFunctionDataRecord *s = JS_GetOpaque(func_obj, JS_CLASS_C_FUNCTION_DATA); realm = (s && s->realm) ? s->realm : ctx; } break;\n"
        "    default:\n"
        "        realm = ctx;\n"
        "        break;\n"
        "    }\n"
        "    return realm;\n"
        "}\n",
        "getfunctionrealm cdata case",
    )

    if text.count("\n") != before:
        raise ValueError("realm-isolation overlay changed logical line count")
    return text
