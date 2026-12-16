/* Runtime-owned, zero-allocation, zero-callback hard unwind and diagnostics.
 * Included by turbo-runtime.inc so it is available in both QJS_DEBUGGER=ON and
 * QJS_DEBUGGER=OFF builds with zero modification to upstream quickjs.h. */

static bool qjs_hard_unwind_is_sentinel(JSRuntime *rt, JSValueConst val)
{
    if (!rt || JS_IsUninitialized(rt->oom_interrupt_error))
        return false;
    return JS_VALUE_GET_TAG(val) == JS_TAG_OBJECT &&
           JS_VALUE_GET_OBJ(val) == JS_VALUE_GET_OBJ(rt->oom_interrupt_error);
}

static bool qjs_hard_unwind_is_module_error(JSRuntime *rt, JSValueConst val)
{
    if (!rt || JS_IsUninitialized(rt->oom_module_interrupt_error))
        return false;
    return JS_VALUE_GET_TAG(val) == JS_TAG_OBJECT &&
           JS_VALUE_GET_OBJ(val) == JS_VALUE_GET_OBJ(rt->oom_module_interrupt_error);
}

static void qjs_hard_unwind_clear_loc(JSRuntime *rt)
{
    if (!rt)
        return;
    if (rt->last_hard_unwind_loc.filename != JS_ATOM_NULL) {
        JS_FreeAtomRT(rt, rt->last_hard_unwind_loc.filename);
        rt->last_hard_unwind_loc.filename = JS_ATOM_NULL;
    }
    rt->last_hard_unwind_loc.has_frame = 0;
    rt->last_hard_unwind_loc.has_line_info = 0;
    rt->last_hard_unwind_loc.pc_captured = 0;
    rt->last_hard_unwind_loc.script_id = 0;
    rt->last_hard_unwind_loc.line_num = -1;
    rt->last_hard_unwind_loc.col_num = -1;
}

static JSValue qjs_hard_unwind_alloc_error_obj(JSContext *ctx, bool uncatchable)
{
    JSValue tmp_err, empty_str, name_str, msg_str, stack_str;
    JSObject *p;

    tmp_err = JS_NewObjectProtoClass(ctx, JS_NULL, JS_CLASS_ERROR);
    if (JS_IsException(tmp_err))
        return JS_EXCEPTION;

    empty_str = JS_NewStringLen(ctx, "", 0);
    if (JS_IsException(empty_str))
        goto fail_err;
    p = JS_VALUE_GET_OBJ(tmp_err);
    p->u.error_data.stack = empty_str;
    p->u.error_data.source = NULL;

    name_str = JS_NewStringLen(ctx, "InternalError", 13);
    if (JS_IsException(name_str))
        goto fail_err;
    if (JS_DefinePropertyValue(ctx, tmp_err, JS_ATOM_name, name_str, 0) < 0)
        goto fail_err;

    msg_str = JS_NewStringLen(ctx, "interrupted", 11);
    if (JS_IsException(msg_str))
        goto fail_err;
    if (JS_DefinePropertyValue(ctx, tmp_err, JS_ATOM_message, msg_str, 0) < 0)
        goto fail_err;

    stack_str = JS_NewStringLen(ctx, "", 0);
    if (JS_IsException(stack_str))
        goto fail_err;
    if (JS_DefinePropertyValue(ctx, tmp_err, JS_ATOM_stack, stack_str, 0) < 0)
        goto fail_err;

    if (uncatchable)
        JS_SetUncatchableError(ctx, tmp_err);
    else
        p->extensible = false;
    return tmp_err;

fail_err:
    JS_FreeValue(ctx, tmp_err);
    return JS_EXCEPTION;
}

static int qjs_hard_unwind_ensure_resident(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;

    if (JS_IsUninitialized(rt->oom_interrupt_error)) {
        JSValue tmp_err = qjs_hard_unwind_alloc_error_obj(ctx, true);
        if (JS_IsException(tmp_err))
            goto fail_drain;
        rt->oom_interrupt_error = tmp_err;
    }
    if (JS_IsUninitialized(rt->oom_module_interrupt_error)) {
        JSValue mod_err = qjs_hard_unwind_alloc_error_obj(ctx, false);
        if (JS_IsException(mod_err))
            goto fail_drain;
        rt->oom_module_interrupt_error = mod_err;
    }
    return 0;

fail_drain:
    JS_FreeValueRT(rt, rt->current_exception);
    rt->current_exception = JS_UNINITIALIZED;
    return -1;
}

static void qjs_hard_unwind_free_runtime(JSRuntime *rt)
{
    if (!rt)
        return;
    qjs_hard_unwind_clear_loc(rt);
    if (!JS_IsUninitialized(rt->oom_interrupt_error)) {
        JSValue err = rt->oom_interrupt_error;
        rt->oom_interrupt_error = JS_UNINITIALIZED;
        JS_FreeValueRT(rt, err);
    }
    if (!JS_IsUninitialized(rt->oom_module_interrupt_error)) {
        JSValue merr = rt->oom_module_interrupt_error;
        rt->oom_module_interrupt_error = JS_UNINITIALIZED;
        JS_FreeValueRT(rt, merr);
    }
    rt->hard_unwind_active = 0;
    if (rt->hard_unwind_deferred_modules != 0) {
        struct list_head *cel, *cel1, *mel;
        list_for_each_safe(cel, cel1, &rt->context_list)
        {
            JSContext *c = list_entry(cel, JSContext, link);
            uint32_t rel = 0;
            list_for_each(mel, &c->loaded_modules)
            {
                JSModuleDef *m = list_entry(mel, JSModuleDef, link);
                if (m->hard_unwind_deferred) {
                    m->hard_unwind_deferred = 0;
                    if (rt->hard_unwind_deferred_modules > 0)
                        rt->hard_unwind_deferred_modules--;
                    rel++;
                }
            }
            while (rel-- > 0)
                JS_FreeContext(c);
        }
        rt->hard_unwind_deferred_modules = 0;
    }
}

static void qjs_hard_unwind_capture_loc(JSContext *ctx, bool finalize_pc)
{
    JSRuntime *rt = ctx->rt;
    JSStackFrame *sf;

    qjs_hard_unwind_clear_loc(rt);

    for (sf = rt->current_stack_frame; sf != NULL; sf = sf->prev_frame) {
        JSObject *p;
        JSFunctionBytecode *b;
        if (JS_VALUE_GET_TAG(sf->cur_func) != JS_TAG_OBJECT)
            continue;
        p = JS_VALUE_GET_OBJ(sf->cur_func);
        if (!js_class_has_bytecode(p->class_id))
            continue;
        b = p->u.func.function_bytecode;
        if (!b)
            continue;
        rt->last_hard_unwind_loc.has_frame = 1;
        rt->last_hard_unwind_loc.filename = JS_DupAtomRT(rt, b->filename);
        rt->last_hard_unwind_loc.script_id = 0;
#ifdef QJS_DEBUGGER
        rt->last_hard_unwind_loc.script_id = qjs_debug_lookup_script_id_noalloc(rt, b);
#endif
        if (b->byte_code_buf && sf->cur_pc >= b->byte_code_buf &&
            sf->cur_pc <= b->byte_code_buf + b->byte_code_len) {
            if (finalize_pc)
                rt->last_hard_unwind_loc.pc_captured = 1;
            if (b->pc2line_buf != NULL && b->pc2line_len > 0) {
                uint32_t pc_off = (sf->cur_pc > b->byte_code_buf)
                                      ? (uint32_t)(sf->cur_pc - b->byte_code_buf - 1)
                                      : 0u;
                int col = -1;
                int line = find_line_num(ctx, b, pc_off, &col);
                if (line > 0) {
                    rt->last_hard_unwind_loc.has_line_info = 1;
                    rt->last_hard_unwind_loc.line_num = line;
                    rt->last_hard_unwind_loc.col_num = col;
                }
            }
        }
        break;
    }
}

static void qjs_hard_unwind_on_backtrace(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    if (!rt || rt->last_hard_unwind_loc.pc_captured)
        return;
    qjs_hard_unwind_capture_loc(ctx, true);
}

static void qjs_hard_unwind_on_get_exception(JSRuntime *rt)
{
    if (!rt || !rt->hard_unwind_active)
        return;
    rt->hard_unwind_active = 0;
    qjs_hard_unwind_clear_loc(rt);
}

static void qjs_hard_unwind_throw(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    JSValue old_exc;

    qjs_hard_unwind_capture_loc(ctx, false);

    old_exc = rt->current_exception;
    rt->current_exception = JS_UNINITIALIZED;
    JS_FreeValueRT(rt, old_exc);

    JS_FreeValueRT(rt, ctx->error_back_trace);
    ctx->error_back_trace = JS_UNDEFINED;

    rt->suppress_debug_throw_depth++;
    rt->hard_unwind_active = 1;
    if (!JS_IsUninitialized(rt->oom_interrupt_error)) {
        JS_SetUncatchableError(ctx, rt->oom_interrupt_error);
        rt->current_exception = JS_DupValue(ctx, rt->oom_interrupt_error);
    } else {
        rt->current_exception = JS_NULL;
    }
#ifdef QJS_DEBUGGER
    qjs_debug_clear_deferred_resume_throw(rt);
#endif
    rt->suppress_debug_throw_depth--;
}

static void qjs_hard_unwind_feed_cp(JSHardUnwindDiag *diag, uint64_t *fnv, size_t *pos,
                                    bool *prefix_open, const uint8_t *cp_bytes, size_t cp_len)
{
    size_t i;
    diag->filename_utf8_len += (uint32_t)cp_len;
    for (i = 0; i < cp_len; i++) {
        *fnv ^= cp_bytes[i];
        *fnv *= UINT64_C(0x100000001b3);
    }
    if (*prefix_open) {
        if (*pos + cp_len <= sizeof(diag->filename) - 1u) {
            memcpy(diag->filename + *pos, cp_bytes, cp_len);
            *pos += cp_len;
        } else {
            *prefix_open = false;
            diag->filename_truncated = 1;
        }
    }
}

static void qjs_hard_unwind_format_atom(JSRuntime *rt, JSAtom atom, JSHardUnwindDiag *diag)
{
    uint64_t fnv = UINT64_C(0xcbf29ce484222325);
    size_t pos = 0;
    bool prefix_open = true;

    if (atom == JS_ATOM_NULL)
        return;

    if (__JS_AtomIsTaggedInt(atom)) {
        char num[32];
        int n = snprintf(num, sizeof(num), "%u", (unsigned int)__JS_AtomToUInt32(atom));
        int i;
        if (n > 0) {
            for (i = 0; i < n; i++) {
                uint8_t b = (uint8_t)num[i];
                qjs_hard_unwind_feed_cp(diag, &fnv, &pos, &prefix_open, &b, 1u);
            }
            diag->filename[pos] = '\0';
            diag->filename_fnv1a64 = fnv;
        }
        return;
    }

    if (atom < rt->atom_size) {
        JSAtomStruct *p = rt->atom_array[atom];
        if (p && !atom_is_free(p)) {
            uint32_t i;
            if (!p->is_wide_char) {
                const uint8_t *buf = str8(p);
                for (i = 0; i < p->len; i++) {
                    uint8_t ch = buf[i];
                    if (ch < 0x80u) {
                        qjs_hard_unwind_feed_cp(diag, &fnv, &pos, &prefix_open, &ch, 1u);
                    } else {
                        uint8_t u[2];
                        u[0] = (uint8_t)(0xC0u | (ch >> 6));
                        u[1] = (uint8_t)(0x80u | (ch & 0x3Fu));
                        qjs_hard_unwind_feed_cp(diag, &fnv, &pos, &prefix_open, u, 2u);
                    }
                }
            } else {
                const uint16_t *buf = str16(p);
                for (i = 0; i < p->len; i++) {
                    uint32_t cp = buf[i];
                    uint8_t u[4];
                    size_t ulen;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (i + 1u < p->len) {
                            uint32_t lo = buf[i + 1u];
                            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                                i++;
                            } else {
                                cp = 0xFFFDu;
                            }
                        } else {
                            cp = 0xFFFDu;
                        }
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        cp = 0xFFFDu;
                    }
                    if (cp < 0x80u) {
                        u[0] = (uint8_t)cp;
                        ulen = 1u;
                    } else if (cp < 0x800u) {
                        u[0] = (uint8_t)(0xC0u | (cp >> 6));
                        u[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
                        ulen = 2u;
                    } else if (cp < 0x10000u) {
                        u[0] = (uint8_t)(0xE0u | (cp >> 12));
                        u[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
                        u[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
                        ulen = 3u;
                    } else {
                        u[0] = (uint8_t)(0xF0u | (cp >> 18));
                        u[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
                        u[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
                        u[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
                        ulen = 4u;
                    }
                    qjs_hard_unwind_feed_cp(diag, &fnv, &pos, &prefix_open, u, ulen);
                }
            }
            diag->filename[pos] = '\0';
            diag->filename_fnv1a64 = fnv;
        }
    }
}

static bool qjs_hard_unwind_exception_matches(JSRuntime *rt)
{
    if (!rt || !rt->hard_unwind_active)
        return false;
    if (qjs_hard_unwind_is_sentinel(rt, rt->current_exception))
        return true;
    return JS_IsUninitialized(rt->oom_interrupt_error) && JS_IsNull(rt->current_exception);
}

JS_EXTERN int JS_IsHardUnwindActive(JSRuntime *rt)
{
    return qjs_hard_unwind_exception_matches(rt) ? 1 : 0;
}

JS_EXTERN int JS_ConsumeHardUnwindException(JSContext *ctx, JSHardUnwindDiag *out_diag)
{
    JSRuntime *rt;
    JSValue old_exc;

    if (!ctx || !ctx->rt)
        return -1;
    rt = ctx->rt;
    if (!rt->hard_unwind_active)
        return 0;
    if (!qjs_hard_unwind_exception_matches(rt)) {
        rt->hard_unwind_active = 0;
        qjs_hard_unwind_clear_loc(rt);
        return 0;
    }

    old_exc = rt->current_exception;
    rt->current_exception = JS_UNINITIALIZED;
    JS_FreeValueRT(rt, old_exc);
    rt->hard_unwind_active = 0;
#ifdef QJS_DEBUGGER
    QJS_DebugClearPendingTerminate(rt);
#endif

    if (out_diag) {
        memset(out_diag, 0, sizeof(*out_diag));
        out_diag->has_frame = rt->last_hard_unwind_loc.has_frame;
        out_diag->has_line_info = rt->last_hard_unwind_loc.has_line_info;
        out_diag->script_id = rt->last_hard_unwind_loc.script_id;
        out_diag->line_num = out_diag->has_line_info ? rt->last_hard_unwind_loc.line_num : -1;
        out_diag->col_num = out_diag->has_line_info ? rt->last_hard_unwind_loc.col_num : -1;
        if (out_diag->has_frame && rt->last_hard_unwind_loc.filename != JS_ATOM_NULL)
            qjs_hard_unwind_format_atom(rt, rt->last_hard_unwind_loc.filename, out_diag);
    }
    qjs_hard_unwind_clear_loc(rt);
    return 1;
}
