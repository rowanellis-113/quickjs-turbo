/* Shared fast-resume (return 2) C leaves for slow opcodes across native VM backends.
 * Return values:
 *   2 = completed in current frame; native VM reloads pc/sp and dispatches next opcode directly
 *   3 = declined cleanly with untouched JS state; fall back to ordinary slow path
 *   0 / 1 = delegated to JS_FrameInterpSlow (0 = reload after catch, 1 = exit frame)
 */
#ifndef QJS_FAST_SLOW_OP_ATTR
#if defined(_MSC_VER)
#define QJS_FAST_SLOW_OP_ATTR __declspec(noinline)
#elif defined(__ELF__)
#define QJS_FAST_SLOW_OP_ATTR                                                                      \
    __attribute__((visibility("hidden"), noipa, section(".text.qjs_linux_opt")))
#elif defined(__APPLE__)
#define QJS_FAST_SLOW_OP_ATTR                                                                      \
    __attribute__((visibility("hidden"), noinline,                                                 \
                   section("__TEXT,__qjs_text,regular,pure_instructions")))
#elif defined(_WIN32)
#define QJS_FAST_SLOW_OP_ATTR __attribute__((noinline))
#else
#define QJS_FAST_SLOW_OP_ATTR __attribute__((visibility("hidden"), noinline))
#endif
#endif

_Static_assert(JS_CLASS_ARRAY_ITERATOR == 46 && JS_CFUNC_iterator_next == 12 &&
                   JS_ITERATOR_KIND_VALUE == 1 && offsetof(JSArrayIteratorData, obj) == 0 &&
                   offsetof(JSArrayIteratorData, kind) == 16 &&
                   offsetof(JSArrayIteratorData, idx) == 20 &&
                   offsetof(JSObject, u.array_iterator_data) == 48,
               "native inline iterator layout contract");

#if !defined(_WIN32)
__attribute__((visibility("hidden"))) void *const qjs_native_array_iterator_next_fn =
    (void *)&js_array_iterator_next;
#else
void *const qjs_native_array_iterator_next_fn = (void *)&js_array_iterator_next;
#endif

static inline JSValue qjs_fast_op_idx_to_str(JSContext *ctx, uint32_t idx)
{
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
    if (likely(idx <= (uint32_t)INT32_MAX))
        return qjs_int_to_string_fast(ctx, (int32_t)idx);
#endif
    return JS_AtomToValue(ctx, __JS_AtomFromUInt32(idx));
}

#ifdef QJS_PROPERTY_IC
typedef struct QjsFastInProtoCacheEntry {
    uint64_t epoch;
    uint64_t mega_epoch;
    uintptr_t shape_id;
    uint32_t atom;
    uint8_t ret;
} QjsFastInProtoCacheEntry;

typedef struct QjsFastInProtoCacheTable {
    QjsFastInProtoCacheEntry entries[64];
} QjsFastInProtoCacheTable;

QJS_CORE_FAST_TLS_VAR(QjsFastInProtoCacheTable, qjs_fast_in_proto_cache, 2048)
#endif

static inline int qjs_fast_op_has_own_or_proto(JSObject *obj, JSAtom prop)
{
    JSObject *cur = obj;
    JSProperty *pr;
    JSShapeProperty *prs;
    while (cur) {
        if (unlikely(cur->is_exotic))
            return -1;
        prs = find_own_property(&pr, cur, prop);
        if (prs) {
            if (unlikely((prs->flags & JS_PROP_TMASK) == JS_PROP_VARREF))
                return -1;
            return 1;
        }
        cur = cur->shape->proto;
    }
    return 0;
}

QJS_FAST_SLOW_OP_ATTR int JS_FastForInNext(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    JSContext *ctx = b->realm;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc;
    uint8_t *end = b->byte_code_buf + b->byte_code_len;
    JSValue enum_obj = sp[-1];
    JSObject *p;
    JSForInIterator *it;
    JSValue key;

    if (unlikely(JS_VALUE_GET_TAG(enum_obj) != JS_TAG_OBJECT))
        return 3;
    p = JS_VALUE_GET_OBJ(enum_obj);
    if (unlikely(p->class_id != JS_CLASS_FOR_IN_ITERATOR))
        return 3;
    it = p->u.for_in_iterator;
    if (it->is_array) {
        if (it->idx >= it->array_length)
            goto done;
        if (unlikely(JS_VALUE_GET_TAG(it->obj) != JS_TAG_OBJECT))
            return 3;
        JSObject *arr = JS_VALUE_GET_OBJ(it->obj);
        if (unlikely(arr->class_id != JS_CLASS_ARRAY || !arr->fast_array ||
                     it->idx >= arr->u.array.count))
            return 3;
        uint32_t idx = it->idx;
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
        if (likely(idx < 100u && ctx->rt->fast_pools != NULL &&
                   (idx < 10u || ctx->rt->fast_pools->small_int_strings[idx - 10u] != NULL))) {
            key = qjs_int_to_string_fast(ctx, (int32_t)idx);
        } else
#endif
        {
            frame->saved_sp = sp;
            frame->sf.cur_sp = sp;
            frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_begin_c(state);
#endif
            key = qjs_fast_op_idx_to_str(ctx, idx);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_finish_c(state);
#endif
            if (unlikely(JS_IsException(key))) {
                state->pc = pc + 1;
                state->sp = sp;
                state->exception_pending = true;
                return JS_FrameInterpSlow(state);
            }
        }
        it->idx = idx + 1;
    } else {
        JSShape *fast_sh = it->fast_shape;
        JSShape *sh = fast_sh ? fast_sh : p->shape;
        JSShapeProperty *props = get_shape_prop(sh);
        JSObject *target;
        JSAtom prop = JS_ATOM_NULL;
        uint32_t orig_idx = it->idx;
        if (unlikely(JS_VALUE_GET_TAG(it->obj) != JS_TAG_OBJECT))
            return 3;
        target = JS_VALUE_GET_OBJ(it->obj);
        if (unlikely(target->is_exotic))
            return 3;
        for (;;) {
            if (it->idx >= sh->prop_count)
                goto done;
            JSShapeProperty *prs = &props[it->idx];
            JSAtom cand = prs->atom;
            it->idx++;
            if (cand == JS_ATOM_NULL || !(prs->flags & JS_PROP_ENUMERABLE))
                continue;
            if (fast_sh) {
                if (!__JS_AtomIsTaggedInt(cand) &&
                    ctx->rt->atom_array[cand]->atom_type != JS_ATOM_TYPE_STRING)
                    continue;
                if (likely(target->shape == fast_sh)) {
                    prop = cand;
                    break;
                }
            }
            int has = qjs_fast_op_has_own_or_proto(target, cand);
            if (unlikely(has < 0)) {
                it->idx = orig_idx;
                return 3;
            }
            if (has) {
                prop = cand;
                break;
            }
        }
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_begin_c(state);
#endif
        if (__JS_AtomIsTaggedInt(prop))
            key = qjs_fast_op_idx_to_str(ctx, __JS_AtomToUInt32(prop));
        else
            key = JS_AtomToValue(ctx, prop);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        if (unlikely(JS_IsException(key))) {
            state->pc = pc + 1;
            state->sp = sp;
            state->exception_pending = true;
            return JS_FrameInterpSlow(state);
        }
    }

    if (likely(pc + 2 < end && pc[1] == OP_if_true8 && ctx->interrupt_counter > 1)) {
        --ctx->interrupt_counter;
        sp[0] = key;
        state->sp = sp + 1;
        frame->saved_sp = sp + 1;
        state->pc = pc + 3;
        return 2;
    }
    sp[0] = key;
    sp[1] = JS_FALSE;
    state->sp = sp + 2;
    frame->saved_sp = sp + 2;
    state->pc = pc + 1;
    return 2;

done:
    if (likely(pc + 2 < end && pc[1] == OP_if_true8 && ctx->interrupt_counter > 1)) {
        --ctx->interrupt_counter;
        sp[0] = JS_UNDEFINED;
        state->sp = sp + 1;
        frame->saved_sp = sp + 1;
        state->pc = pc + 2 + (int8_t)pc[2];
        return 2;
    }
    sp[0] = JS_UNDEFINED;
    sp[1] = JS_TRUE;
    state->sp = sp + 2;
    frame->saved_sp = sp + 2;
    state->pc = pc + 1;
    return 2;
}

QJS_FAST_SLOW_OP_ATTR int JS_FastForOfStart(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc;
    JSValue arr_val = sp[-1];
    JSObject *arr, *arr_proto, *iter_proto, *next_obj;
    JSProperty *pr;
    JSShapeProperty *prs;
    JSValue enum_obj, next_fn;
    JSArrayIteratorData *it;

    if (unlikely(JS_VALUE_GET_TAG(arr_val) != JS_TAG_OBJECT))
        return 3;
    arr = JS_VALUE_GET_OBJ(arr_val);
    if (unlikely(arr->class_id != JS_CLASS_ARRAY || !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY])))
        return 3;
    arr_proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    if (unlikely(arr->shape->proto != arr_proto))
        return 3;
    if (unlikely(arr->shape->prop_count > 1 &&
                 find_own_property(&pr, arr, JS_ATOM_Symbol_iterator)))
        return 3;
    if (unlikely(!qjs_default_array_iter_ctx_ok(ctx, &next_fn)))
        return 3;
    (void)iter_proto;
    (void)next_obj;
    (void)prs;

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
    enum_obj = qjs_new_array_iterator_object(ctx, JS_CLASS_ARRAY_ITERATOR, &it);
    if (unlikely(JS_IsException(enum_obj))) {
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        state->pc = pc + 1;
        state->sp = sp;
        state->exception_pending = true;
        return JS_FrameInterpSlow(state);
    }
    it->obj = arr_val; /* transfers ownership from sp[-1] without dup/free */
    it->kind = JS_ITERATOR_KIND_VALUE;
    it->idx = 0;
    JS_SetOpaqueInternal(enum_obj, it);
    sp[-1] = enum_obj;
    sp[0] = js_dup(next_fn);
    sp[1] = JS_NewCatchOffset(ctx, 0);
    sp += 2;
    state->sp = sp;
    frame->saved_sp = sp;
    state->pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_finish_c(state);
#endif
    return 2;
}

QJS_FAST_SLOW_OP_ATTR int JS_FastForOfExhaust(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    JSContext *ctx = b->realm;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc;
    uint8_t *end = b->byte_code_buf + b->byte_code_len;
    int offset = -3 - (int)pc[1];
    JSValue iter_val = sp[offset];
    JSObject *iter_obj;
    JSArrayIteratorData *it;
    JSValue old_arr;

    if (unlikely(JS_VALUE_GET_TAG(iter_val) != JS_TAG_OBJECT))
        return 3;
    iter_obj = JS_VALUE_GET_OBJ(iter_val);
    if (unlikely(iter_obj->class_id != JS_CLASS_ARRAY_ITERATOR))
        return 3;
    it = iter_obj->u.array_iterator_data;
    if (unlikely(!it || it->kind != JS_ITERATOR_KIND_VALUE))
        return 3;
    old_arr = it->obj;
    it->obj = JS_UNDEFINED;
    sp[offset] = JS_UNDEFINED;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 2;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
    JS_FreeValue(ctx, old_arr);
    JS_FreeValue(ctx, iter_val);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_finish_c(state);
#endif
    if (likely(pc + 3 < end && pc[2] == OP_if_true8 && ctx->interrupt_counter > 1)) {
        --ctx->interrupt_counter;
        sp[0] = JS_UNDEFINED;
        state->sp = sp + 1;
        frame->saved_sp = sp + 1;
        state->pc = pc + 3 + (int8_t)pc[3];
        return 2;
    }
    sp[0] = JS_UNDEFINED;
    sp[1] = JS_TRUE;
    state->sp = sp + 2;
    frame->saved_sp = sp + 2;
    state->pc = pc + 2;
    return 2;
}

#if defined(__aarch64__) || defined(__x86_64__) || defined(_M_X64)
#if !defined(_WIN32)
extern bool JS_LinuxArgumentsAdmit(JSFunctionBytecode *b);
#define QJS_FAST_VARARGS_DIRECT_OK(b) (((unsigned char *)(b))[FRAME_ITERATOR_OFFSET + 1] != 2)
#define QJS_FAST_VARARGS_FUSION_OK(b) (((unsigned char *)(b))[FRAME_ITERATOR_OFFSET + 2] != 2)
#else
#define QJS_FAST_VARARGS_DIRECT_OK(b) ((void)(b), !(js_win64_admit_flags() & 16u))
#define QJS_FAST_VARARGS_FUSION_OK(b) ((void)(b), !(js_win64_admit_flags() & 16u))
#endif

static inline bool qjs_fast_spread_source_ok(JSContext *ctx, JSValue source, JSObject **out_obj,
                                             uint32_t *out_count)
{
    if (!JS_IsObject(source))
        return false;
    JSObject *obj = JS_VALUE_GET_OBJ(source);
    if (qjs_json_is_dense_fast_array(obj) && obj->u.array.count <= 32765u &&
        qjs_array_default_iter_ok(ctx, obj)) {
        *out_obj = obj;
        *out_count = obj->u.array.count;
        return true;
    }
    if (qjs_arguments_default_iter_ok(ctx, obj) && obj->u.array.count <= 32765u) {
        *out_obj = obj;
        *out_count = obj->u.array.count;
        return true;
    }
    return false;
}

/* Direct spread-call pusher onto state->segment (or C host leaf call) without
 * allocating an intermediate JSArray.
 * pending_slots = number of owned caller slots at [sp - pending_slots .. sp)
 * consumed on return (e.g. prefix_argc + 1 + method for OP_array_from..OP_apply,
 * or 3 for standalone OP_apply).
 * Returns:
 *   0 = pushed native child JSFrame onto state->segment (caller does .Lreload)
 *   2 = completed C function call in-place (caller reloads pc/sp)
 *   3 = declined cleanly without any side effects
 *   0/1 from JS_FrameInterpSlow on C function exception.
 */
static int qjs_fast_push_spread_call(JSFrameRegisterState *state, JSFrame *parent, JSContext *ctx,
                                     JSValue *sp, const uint8_t *resume_pc, JSValue callee,
                                     JSValue receiver, uint16_t pending_slots, uint32_t prefix_argc,
                                     const JSValue *prefix_argv, uint32_t spread_argc,
                                     const JSValue *spread_argv, int poll_cost)
{
    if (!JS_IsObject(callee))
        return 3;
    uint32_t total_argc = prefix_argc + spread_argc;
    if (unlikely(total_argc > 32765u || ctx->interrupt_counter <= poll_cost))
        return 3;
    JSRuntime *rt = state->rt;
    JSObject *fn_obj = JS_VALUE_GET_OBJ(callee);
    if (fn_obj->class_id == JS_CLASS_BYTECODE_FUNCTION) {
        if (unlikely(!fn_obj->u.func.function_bytecode->byte_code_buf))
            return 3;
        JSFunctionBytecode *target = js_frame_target(callee);
        bool is_arg_kind = false;
#if !defined(_WIN32)
        if (!target) {
            JSFunctionBytecode *cand = fn_obj->u.func.function_bytecode;
            if (JS_LinuxArgumentsAdmit(cand)) {
                target = cand;
                is_arg_kind = true;
            }
        }
#endif
        if (!target || target->realm != ctx)
            return 3;
        uint32_t capacity =
            total_argc > (uint32_t)target->arg_count ? total_argc : (uint32_t)target->arg_count;
        size_t rec_bytes = is_arg_kind ? 16u : 0u;
        size_t frame_size = FRAME_HEADER_BYTES + rec_bytes +
                            sizeof(JSValue) * (capacity + target->var_count + target->stack_size) +
                            FRAME_CAPTURE_BYTES(target);
        if (unlikely(frame_size > state->segment->capacity - state->segment->used))
            return 3;
        js_frame_begin_c(state);
        if (unlikely(js_check_stack_overflow(rt, frame_size + 4096u))) {
            js_frame_finish_c(state);
            return 3;
        }
        ctx->interrupt_counter -= poll_cost;
        parent->sf.cur_pc = (uint8_t *)resume_pc;
        parent->saved_sp = sp;
        if (!FRAME_CHECKPOINT(parent))
            parent->sf.cur_sp = NULL;
        parent->pending = pending_slots;

        JSFrame *child = (JSFrame *)(state->segment->data + state->segment->used);
        child->segment = state->segment;
        child->frame_bytes = frame_size;
        state->segment->used += frame_size;
        state->used_bytes += frame_size;
        js_frame_charge_stack(rt, frame_size);

        child->bytecode = target;
        child->this_value = receiver;
        child->owned_args = (uint16_t)capacity;
        child->pending = 0;

        JSValue *local_buf = (JSValue *)((uint8_t *)child + FRAME_HEADER_BYTES + rec_bytes);
        uint32_t k = 0;
        for (uint32_t i = 0; i < prefix_argc; i++)
            local_buf[k++] = js_dup(prefix_argv[i]);
        for (uint32_t i = 0; i < spread_argc; i++)
            local_buf[k++] = js_dup(spread_argv[i]);
        for (; k < capacity; k++)
            local_buf[k] = JS_UNDEFINED;

        if (is_arg_kind) {
            struct {
                JSValueConst *argv;
                uint32_t argc, signature;
            } *rec = (void *)((uint8_t *)child + FRAME_HEADER_BYTES);
            rec->argv = vc(local_buf);
            rec->argc = total_argc;
            rec->signature = 0x41524746u;
        }

        JSValue *var_buf = local_buf + capacity;
        for (int i = 0; i < target->var_count; i++)
            var_buf[i] = JS_UNDEFINED;
        JSValue *stack_buf = var_buf + target->var_count;
        child->saved_sp = stack_buf;

        JSStackFrame *csf = &child->sf;
        csf->prev_frame = &parent->sf;
        csf->cur_func = callee;
        csf->arg_buf = local_buf;
        csf->var_buf = var_buf;
        csf->var_refs =
            target->var_ref_count ? (JSVarRef **)(stack_buf + target->stack_size) : NULL;
        csf->var_ref_count = target->var_ref_count;
        for (int i = 0; i < csf->var_ref_count; i++)
            csf->var_refs[i] = NULL;
        csf->arg_count = (int)capacity;
        csf->is_strict_mode = target->is_strict_mode;
        FRAME_CLEAR_STACK_AUX(csf);
        csf->cur_pc = NULL;
        csf->cur_sp = NULL;
        FRAME_FLAGS(child) = 0;
        FRAME_ROOT(child) = 0;

        state->frame = child;
        state->pc = target->byte_code_buf;
        state->sp = stack_buf;
        rt->current_stack_frame = csf;
        js_frame_finish_c(state);
        return 0;
    }
    if (fn_obj->class_id == JS_CLASS_C_FUNCTION && total_argc <= 16u &&
        fn_obj->u.cfunc.realm == ctx && js_frame_shared_enabled(rt) &&
        rt->current_stack_frame == &parent->sf) {
        JSValue tmp_argv[16];
        uint32_t k = 0;
        for (uint32_t i = 0; i < prefix_argc; i++)
            tmp_argv[k++] = js_dup(prefix_argv[i]);
        for (uint32_t i = 0; i < spread_argc; i++)
            tmp_argv[k++] = js_dup(spread_argv[i]);
        if (poll_cost > 1)
            ctx->interrupt_counter -= (poll_cost - 1);
        state->pc = (uint8_t *)resume_pc;
        state->sp = sp;
        parent->saved_sp = sp;
        parent->sf.cur_pc = (uint8_t *)resume_pc;
        parent->sf.cur_sp = sp;
        js_frame_begin_c(state);
        js_frame_finish_c(state);

        JSFrameSharedAnchor anchor, **slot = js_frame_shared_slot();
        anchor.prev = *slot;
        anchor.state = state;
        anchor.kind = 0;
        unsigned char active = FRAME_SHARED_ACTIVE(rt);
        FRAME_SHARED_BITS(rt) |= 4;
        *slot = &anchor;
        JSValue ret_val =
            js_call_c_function(ctx, callee, receiver, (int)total_argc, vc(tmp_argv), 0);
        *slot = anchor.prev;
        FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;

        js_frame_begin_c(state);
        for (uint32_t i = 0; i < total_argc; i++)
            JS_FreeValue(ctx, tmp_argv[i]);
        JSValue *base = sp - pending_slots;
        for (JSValue *p = base; p < sp; p++) {
            JSValue old = *p;
            *p = JS_UNDEFINED;
            JS_FreeValue(ctx, old);
        }
        if (unlikely(JS_IsException(ret_val))) {
            state->pc = (uint8_t *)resume_pc;
            state->sp = base;
            parent->saved_sp = base;
            parent->sf.cur_sp = base;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        base[0] = ret_val;
        state->sp = base + 1;
        state->pc = (uint8_t *)resume_pc;
        parent->saved_sp = base + 1;
        parent->sf.cur_pc = (uint8_t *)resume_pc;
        if (!FRAME_CHECKPOINT(parent))
            parent->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }
    return 3;
}

#if !defined(_WIN32)
QJS_FAST_SLOW_OP_ATTR int JS_FastRest(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    if (unlikely(FRAME_KIND(b) != 2 || FRAME_ITERATOR_KIND(b) != 128))
        return 3;
    const struct {
        JSValueConst *argv;
        uint32_t argc, signature;
    } *rec = (const void *)((const uint8_t *)frame + FRAME_HEADER_BYTES);
    if (unlikely(rec->signature != 0x41524746u))
        return 3;

    JSContext *ctx = b->realm;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    uint16_t first = get_u16(pc + 1);
    uint32_t start = first < rec->argc ? first : rec->argc;
    uint32_t count = rec->argc - start;

#ifdef QJS_DEBUGGER
    bool dbg_off = likely(!qjs_debug_session_active(ctx->rt));
#else
    bool dbg_off = true;
#endif
    /* Zero-allocation direct rest->spread call fusion for wrappers like
     * (...t) => fn(...t), (...t) => wrap(fn(...t)), (...t) => obj.m(...t)
     * when arg0 (t) is never captured or referenced again after the spread. */
    if (dbg_off && first == 0 && b->arg_count == 1 && b->var_ref_count == 0 &&
        pc == b->byte_code_buf && b->byte_code_len >= 16 && b->byte_code_len <= 48 &&
        pc[3] == OP_put_arg0 && ((unsigned char *)b)[FRAME_ITERATOR_OFFSET + 1] != 2 &&
        ((unsigned char *)b)[FRAME_ITERATOR_OFFSET + 2] != 2 &&
        JS_VALUE_GET_TAG(frame->sf.cur_func) == JS_TAG_OBJECT) {
        const uint8_t *end = b->byte_code_buf + b->byte_code_len;
        const uint8_t *p = pc + 4;
        JSObject *cur_func = JS_VALUE_GET_OBJ(frame->sf.cur_func);
        JSValue loaded[2];
        int n_loads = 0;
        while (n_loads < 2 && p < end && *p >= OP_get_var_ref0 && *p <= OP_get_var_ref3) {
            unsigned vidx = (unsigned)(*p - OP_get_var_ref0);
            if (vidx >= (unsigned)b->closure_var_count)
                break;
            JSValue v = *cur_func->u.func.var_refs[vidx]->pvalue;
            if (unlikely(JS_IsUninitialized(v)))
                break;
            loaded[n_loads++] = v;
            p++;
        }
        if (n_loads >= 1 && end - p >= 11 && p[0] == OP_array_from && get_u16(p + 1) == 0 &&
            p[3] == OP_push_0 && p[4] == OP_get_arg0 && p[5] == OP_append && p[6] == OP_drop) {
            int method = -1;
            const uint8_t *resume_pc = NULL;
            if (p[7] == OP_undefined && p[8] == OP_swap && end - p >= 12 && p[9] == OP_apply &&
                get_u16(p + 10) == 0) {
                method = 0;
                resume_pc = p + 12;
            } else if (n_loads == 2 && p[7] == OP_perm3 && p[8] == OP_apply &&
                       get_u16(p + 9) == 0) {
                method = 1;
                resume_pc = p + 11;
            }
            if (method >= 0) {
                bool arg0_dead = true;
                for (const uint8_t *q = resume_pc; q < end;) {
                    uint8_t qop = *q;
                    uint8_t qsz =
                        qop < countof(js_frame_opcode_sizes) ? js_frame_opcode_sizes[qop] : 0;
                    if (unlikely(!qsz || q + qsz > end || qop == OP_get_arg0 ||
                                 qop == OP_put_arg0 || qop == OP_set_arg0 || qop == OP_get_arg ||
                                 qop == OP_put_arg || qop == OP_set_arg ||
                                 qop == OP_special_object || qop == OP_ret)) {
                        arg0_dead = false;
                        break;
                    }
                    switch (short_opcode_info(qop).fmt) {
                    case OP_FMT_label8:
                        if (q + 1 + (int8_t)q[1] < resume_pc)
                            arg0_dead = false;
                        break;
                    case OP_FMT_label16:
                        if (q + 1 + (int16_t)get_u16(q + 1) < resume_pc)
                            arg0_dead = false;
                        break;
                    case OP_FMT_label:
                    case OP_FMT_label_u16:
                        if (q + 1 + (int32_t)get_u32(q + 1) < resume_pc)
                            arg0_dead = false;
                        break;
                    case OP_FMT_atom_label_u8:
                    case OP_FMT_atom_label_u16:
                        if (q + 5 + (int32_t)get_u32(q + 5) < resume_pc)
                            arg0_dead = false;
                        break;
                    default:
                        break;
                    }
                    if (!arg0_dead)
                        break;
                    q += qsz;
                }
                if (arg0_dead && qjs_default_array_iter_ctx_ok(ctx, NULL)) {
                    for (int i = 0; i < n_loads; i++)
                        sp[i] = js_dup(loaded[i]);
                    JSValue *sp_after_loads = sp + n_loads;
                    JSValue callee = sp_after_loads[-1];
                    JSValue receiver = method ? sp_after_loads[-2] : JS_UNDEFINED;
                    int rc = qjs_fast_push_spread_call(
                        state, frame, ctx, sp_after_loads, resume_pc, callee, receiver,
                        (uint16_t)(1 + method), 0, NULL, count,
                        count ? (const JSValue *)&rec->argv[start] : NULL, 2);
                    if (rc != 3)
                        return rc;
                    for (int i = 0; i < n_loads; i++) {
                        if (JS_VALUE_HAS_REF_COUNT(sp[i]))
                            --JS_REF_COUNT(JS_VALUE_GET_PTR(sp[i]));
                    }
                }
            }
        }
    }

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 3;
    js_frame_begin_c(state);
    JSValue arr = js_create_array(ctx, (int)count, count ? &rec->argv[start] : NULL);
    if (unlikely(JS_IsException(arr))) {
        state->pc = pc + 3;
        state->sp = sp;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    sp[0] = arr;
    state->sp = sp + 1;
    state->pc = pc + 3;
    frame->saved_sp = sp + 1;
    frame->sf.cur_pc = pc + 3;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}
#endif

QJS_FAST_SLOW_OP_ATTR int JS_FastAppend(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    if (unlikely(!QJS_FAST_VARARGS_DIRECT_OK(b)))
        return 3;
    JSContext *ctx = b->realm;
    uint8_t *pc = state->pc;
    uint8_t *end = b->byte_code_buf + b->byte_code_len;
    JSValue *sp = state->sp;

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 1;
    js_frame_begin_c(state);
    int fast_ret = qjs_append_fast_array(ctx, sp);
    if (fast_ret == 0) {
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 3;
    }
    if (unlikely(fast_ret < 0)) {
        state->pc = pc + 1;
        state->sp = sp;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    JSValue consumed = sp[-1];
    sp[-1] = JS_UNDEFINED;
    sp -= 1;
    uint8_t *next_pc = pc + 1;
#ifdef QJS_DEBUGGER
    bool can_fuse_drop = likely(!qjs_debug_session_active(ctx->rt));
#else
    bool can_fuse_drop = true;
#endif
    if (can_fuse_drop && next_pc < end && *next_pc == OP_drop) {
        sp[-1] = JS_UNDEFINED;
        sp -= 1;
        next_pc += 1;
    }
    state->sp = sp;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
    if (JS_VALUE_HAS_REF_COUNT(consumed)) {
        if (JS_REF_COUNT(JS_VALUE_GET_PTR(consumed)) > 1)
            --JS_REF_COUNT(JS_VALUE_GET_PTR(consumed));
        else
            JS_FreeValue(ctx, consumed);
    }
    state->pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

QJS_FAST_SLOW_OP_ATTR int JS_FastApply(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    uint8_t *pc = state->pc;
    if (unlikely(get_u16(pc + 1) != 0 || !QJS_FAST_VARARGS_DIRECT_OK(b)))
        return 3;
    JSContext *ctx = b->realm;
    JSValue *sp = state->sp;
    JSValue arr_val = sp[-1];
    if (!JS_IsObject(arr_val))
        return 3;
    JSObject *arr = JS_VALUE_GET_OBJ(arr_val);
    uint32_t count = 0;
    if (qjs_json_is_dense_fast_array(arr) && arr->u.array.count <= 32765u) {
        count = arr->u.array.count;
    } else if (arr->class_id == JS_CLASS_ARGUMENTS && arr->fast_array &&
               arr->shape == ctx->arguments_shape &&
               JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT &&
               JS_VALUE_GET_INT(arr->prop[0].u.value) >= 0 &&
               (uint32_t)JS_VALUE_GET_INT(arr->prop[0].u.value) == arr->u.array.count &&
               arr->u.array.count <= 32765u) {
        count = arr->u.array.count;
    } else {
        return 3;
    }
    return qjs_fast_push_spread_call(state, frame, ctx, sp, pc + 3, sp[-3], sp[-2], 3u, 0u, NULL,
                                     count, arr->u.array.u.values, 1);
}
#endif

QJS_FAST_SLOW_OP_ATTR int JS_FastArrayFromDirect(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    JSContext *ctx = b->realm;
    uint8_t *pc = state->pc;
    uint8_t *end = b->byte_code_buf + b->byte_code_len;
    uint16_t argc = (uint16_t)pc[1] | ((uint16_t)pc[2] << 8);
    JSValue *sp = state->sp;
    JSValue *tab = sp - argc;
    JSValue arr;
    bool is_rest_destr = false;

#if defined(__aarch64__) || defined(__x86_64__) || defined(_M_X64)
#ifdef QJS_DEBUGGER
    bool allow_fuse = likely(!qjs_debug_session_active(ctx->rt));
#else
    bool allow_fuse = true;
#endif
    if (allow_fuse && argc <= 16u && pc + 10 <= end && QJS_FAST_VARARGS_DIRECT_OK(b) &&
        QJS_FAST_VARARGS_FUSION_OK(b)) {
        const uint8_t *p = pc + 3;
#ifdef QJS_MACOS_ARM64_SPREAD_PREFIX
        /* Decode the short prefix once. Mismatches still need the rest check below. */
        unsigned prefix = (unsigned)(*p - OP_push_0);
        if (prefix <= (unsigned)(OP_push_7 - OP_push_0)) {
            if (prefix != argc)
                goto materialize_array;
            p++;
        } else {
            if (end - p < 2 || *p != OP_push_i8 || (int8_t)p[1] != (int)argc)
                goto materialize_array;
            p += 2;
        }
        if (p < end) {
#else
        bool push_ok = false;
        if (*p >= OP_push_0 && *p <= OP_push_7) {
            if ((uint16_t)(*p - OP_push_0) == argc) {
                p++;
                push_ok = true;
            }
        } else if (end - p >= 2 && *p == OP_push_i8 && (int8_t)p[1] == (int)argc) {
            p += 2;
            push_ok = true;
        }
        if (push_ok && p < end) {
#endif
            uint8_t op = *p++;
            JSValue source = JS_UNINITIALIZED;
            bool src_ok = false;
            if (op >= OP_get_loc0 && op <= OP_get_loc3) {
                unsigned idx = (unsigned)(op - OP_get_loc0);
                if (idx < (unsigned)b->var_count) {
                    source = frame->sf.var_buf[idx];
                    src_ok = true;
                }
            } else if (op >= OP_get_arg0 && op <= OP_get_arg3) {
                unsigned idx = (unsigned)(op - OP_get_arg0);
                if (idx < (unsigned)b->arg_count) {
                    source = frame->sf.arg_buf[idx];
                    src_ok = true;
                }
            } else if (op >= OP_get_var_ref0 && op <= OP_get_var_ref3) {
                unsigned idx = (unsigned)(op - OP_get_var_ref0);
                if (idx < (unsigned)b->closure_var_count &&
                    JS_VALUE_GET_TAG(frame->sf.cur_func) == JS_TAG_OBJECT) {
                    source = *JS_VALUE_GET_OBJ(frame->sf.cur_func)->u.func.var_refs[idx]->pvalue;
                    src_ok = !JS_IsUninitialized(source);
                }
            } else if (op == OP_get_loc8 && p < end) {
                unsigned idx = *p++;
                if (idx < (unsigned)b->var_count) {
                    source = frame->sf.var_buf[idx];
                    src_ok = true;
                }
            } else if ((op == OP_get_loc || op == OP_get_loc_check || op == OP_get_arg ||
                        op == OP_get_var_ref || op == OP_get_var_ref_check) &&
                       end - p >= 2) {
                unsigned idx = get_u16(p);
                p += 2;
                if (op == OP_get_arg) {
                    if (idx < (unsigned)b->arg_count) {
                        source = frame->sf.arg_buf[idx];
                        src_ok = true;
                    }
                } else if (op == OP_get_loc || op == OP_get_loc_check) {
                    if (idx < (unsigned)b->var_count) {
                        source = frame->sf.var_buf[idx];
                        src_ok = !JS_IsUninitialized(source);
                    }
                } else if (idx < (unsigned)b->closure_var_count &&
                           JS_VALUE_GET_TAG(frame->sf.cur_func) == JS_TAG_OBJECT) {
                    source = *JS_VALUE_GET_OBJ(frame->sf.cur_func)->u.func.var_refs[idx]->pvalue;
                    src_ok = !JS_IsUninitialized(source);
                }
            }
            if (src_ok && end - p >= 6 && p[0] == OP_append && p[1] == OP_drop) {
                p += 2;
                int method = -1;
                if (*p == OP_perm3) {
                    method = 1;
                    p++;
                } else if (end - p >= 2 && p[0] == OP_undefined && p[1] == OP_swap) {
                    method = 0;
                    p += 2;
                }
                if (method >= 0 && end - p >= 3 && p[0] == OP_apply && get_u16(p + 1) == 0 &&
                    sp - (frame->sf.var_buf + b->var_count) >= (ptrdiff_t)(argc + 1 + method)) {
                    const uint8_t *resume_pc = p + 3;
                    JSObject *src_obj = NULL;
                    uint32_t spread_count = 0;
                    if (qjs_fast_spread_source_ok(ctx, source, &src_obj, &spread_count)) {
                        JSValue callee = tab[-1];
                        JSValue receiver = method ? tab[-2] : JS_UNDEFINED;
                        int rc = qjs_fast_push_spread_call(state, frame, ctx, sp, resume_pc, callee,
                                                           receiver, (uint16_t)(argc + 1 + method),
                                                           argc, tab, spread_count,
                                                           src_obj->u.array.u.values, 2);
                        if (rc != 3)
                            return rc;
                    }
                }
            }
        }
    }
#ifdef QJS_MACOS_ARM64_SPREAD_PREFIX
materialize_array:
#endif
    if (argc == 0 && pc + 4 < end && pc[3] == OP_push_0 && pc[4] == OP_for_of_next)
        is_rest_destr = true;
#else
    if (argc == 0 && pc + 3 < end) {
        if (pc[3] == OP_push_0 && pc + 4 < end && pc[4] == OP_for_of_next) {
            is_rest_destr = true;
        } else if (pc[3] == OP_push_0 || pc[3] == OP_append) {
            return 3;
        }
    }
#endif
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 3;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
    arr = JS_NewArrayFrom(ctx, argc, tab);
    if (is_rest_destr && likely(!JS_IsException(arr))) {
        JSObject *ap = JS_VALUE_GET_OBJ(arr);
        if (unlikely(expand_fast_array(ctx, ap, 4))) {
            JS_FreeValue(ctx, arr);
            arr = JS_EXCEPTION;
        }
    }
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_finish_c(state);
#endif
    state->pc = pc + 3;
    if (unlikely(JS_IsException(arr))) {
        state->sp = tab;
        frame->saved_sp = tab;
        frame->sf.cur_sp = tab;
        state->exception_pending = true;
        return JS_FrameInterpSlow(state);
    }
    tab[0] = arr;
    state->sp = tab + 1;
    frame->saved_sp = tab + 1;
    return 2;
}

#ifdef QJS_PROPERTY_IC
QJS_FAST_SLOW_OP_ATTR int JS_FastPutVarInitCell(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    JSContext *ctx = b->realm;
    if (!js_property_ic_is_ptr(b->property_ic) && b->property_ic != JS_IC_DISABLED &&
        ctx->rt->property_ic_mode == 1 && ctx == b->realm &&
        !(ctx->rt->property_ic_gc_mode & JS_IC_DISABLE_BINDING_CELL)) {
        frame->saved_sp = state->sp;
        frame->sf.cur_sp = state->sp;
        frame->sf.cur_pc = state->pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_begin_c(state);
#endif
        (void)js_ic_site(ctx, b, state->pc);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
    }
    return 2;
}
#endif

QJS_FAST_SLOW_OP_ATTR int JS_FastDelete(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    JSContext *ctx = b->realm;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc;
    JSValue op1 = sp[-2];
    JSValue op2 = sp[-1];
    JSObject *p;
    JSProperty *pr;
    JSShapeProperty *prs;
    JSAtom atom;
    int ret;

    if (unlikely(JS_VALUE_GET_TAG(op1) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(op2) != JS_TAG_INT))
        return 3;
    int32_t idx = JS_VALUE_GET_INT(op2);
    if (unlikely(idx < 0))
        return 3;
    p = JS_VALUE_GET_OBJ(op1);
    if (unlikely(p->class_id != JS_CLASS_OBJECT || p->is_exotic))
        return 3;
    atom = __JS_AtomFromUInt32((uint32_t)idx);
    prs = find_own_property(&pr, p, atom);
    if (!prs) {
        ret = 1;
    } else if (unlikely(!(prs->flags & JS_PROP_CONFIGURABLE))) {
        if (b->is_strict_mode)
            return 3;
        ret = 0;
    } else {
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_begin_c(state);
#endif
        ret = delete_property(ctx, p, atom);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        if (unlikely(ret < 0)) {
            state->pc = pc + 1;
            state->sp = sp;
            state->exception_pending = true;
            return JS_FrameInterpSlow(state);
        }
    }
    if (likely(JS_REF_COUNT(p) > 1)) {
        JS_REF_COUNT(p)--;
    } else {
        sp[-2] = js_bool(ret);
        frame->saved_sp = sp - 1;
        frame->sf.cur_sp = sp - 1;
        frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_begin_c(state);
#endif
        JS_FreeValue(ctx, op1);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        state->sp = sp - 1;
        state->pc = pc + 1;
        return 2;
    }
    sp[-2] = js_bool(ret);
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    state->pc = pc + 1;
    return 2;
}

QJS_FAST_SLOW_OP_ATTR int JS_FastPutObjectIntEl(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc;
    JSValue op1 = sp[-3];
    JSValue op2 = sp[-2];
    JSValue val = sp[-1];
    JSObject *p, *proto;
    JSProperty *pr;
    JSShapeProperty *prs;
    JSAtom atom;

    if (unlikely(JS_VALUE_GET_TAG(op1) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(op2) != JS_TAG_INT))
        return 3;
    int32_t idx = JS_VALUE_GET_INT(op2);
    if (unlikely(idx < 0))
        return 3;
    p = JS_VALUE_GET_OBJ(op1);
    if (unlikely(p->class_id != JS_CLASS_OBJECT || p->is_exotic || !p->extensible))
        return 3;
    atom = __JS_AtomFromUInt32((uint32_t)idx);
    prs = find_own_property(&pr, p, atom);
    if (prs) {
        if (unlikely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) !=
                     JS_PROP_WRITABLE))
            return 3;
        JSValue old = pr->u.value;
        pr->u.value = val;
        if (unlikely(JS_VALUE_HAS_REF_COUNT(old))) {
            frame->saved_sp = sp - 3;
            frame->sf.cur_sp = sp - 3;
            frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_begin_c(state);
#endif
            JS_FreeValue(ctx, old);
            JS_FreeValue(ctx, op1);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_finish_c(state);
#endif
            state->sp = sp - 3;
            state->pc = pc + 1;
            return 2;
        }
    } else {
        for (proto = p->shape->proto; proto; proto = proto->shape->proto) {
            if (unlikely(proto->is_exotic || find_own_property(&pr, proto, atom)))
                return 3;
        }
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_begin_c(state);
#endif
        pr = add_property(ctx, p, atom, JS_PROP_C_W_E);
        if (unlikely(!pr)) {
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_finish_c(state);
#endif
            state->pc = pc + 1;
            state->sp = sp;
            state->exception_pending = true;
            return JS_FrameInterpSlow(state);
        }
        pr->u.value = val;
        if (likely(JS_REF_COUNT(p) > 1)) {
            JS_REF_COUNT(p)--;
        } else {
            frame->saved_sp = sp - 3;
            frame->sf.cur_sp = sp - 3;
            JS_FreeValue(ctx, op1);
        }
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        state->sp = sp - 3;
        frame->saved_sp = sp - 3;
        state->pc = pc + 1;
        return 2;
    }
    if (likely(JS_REF_COUNT(p) > 1)) {
        JS_REF_COUNT(p)--;
    } else {
        frame->saved_sp = sp - 3;
        frame->sf.cur_sp = sp - 3;
        frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_begin_c(state);
#endif
        JS_FreeValue(ctx, op1);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
    }
    state->sp = sp - 3;
    frame->saved_sp = sp - 3;
    state->pc = pc + 1;
    return 2;
}

/* Fast OP_special_object(OP_SPECIAL_OBJECT_NULL_PROTO): single-block co-allocated
 * inline-property null-prototype object with direct fast-resume (return 2). */
QJS_FAST_SLOW_OP_ATTR int JS_FastNullProto(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    if (unlikely(pc[0] != OP_special_object || pc[1] != OP_SPECIAL_OBJECT_NULL_PROTO))
        return 3;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 2;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
    JSShape *sh = find_hashed_shape_proto(rt, NULL);
    sh = sh ? js_dup_shape(sh) : js_new_shape(ctx, NULL);
    JSValue obj;
    if (unlikely(!sh)) {
        obj = JS_EXCEPTION;
    } else {
        JSProperty dummy_prop;
        dummy_prop.u.value = JS_UNDEFINED;
        obj = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, &dummy_prop);
    }
    if (unlikely(JS_IsException(obj))) {
        state->pc = pc + 2;
        state->sp = sp;
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
    sp[0] = obj;
    sp += 1;
    state->sp = sp;
    state->pc = pc + 2;
    frame->saved_sp = sp;
    frame->sf.cur_pc = pc + 2;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_finish_c(state);
#endif
    return 2;
}

/* Fast OP_in: non-exotic object/prototype-chain membership and dense array int check. */
QJS_FAST_SLOW_OP_ATTR int JS_FastIn(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue *sp = state->sp;
    uint8_t *pc = state->pc;
    JSValue op1 = sp[-2];
    JSValue op2 = sp[-1];
    JSObject *p;
    JSAtom atom;
    int ret;

    if (unlikely(JS_VALUE_GET_TAG(op2) != JS_TAG_OBJECT))
        return 3;
    p = JS_VALUE_GET_OBJ(op2);
    if (JS_VALUE_GET_TAG(op1) == JS_TAG_INT) {
        int32_t idx = JS_VALUE_GET_INT(op1);
        if (unlikely(idx < 0))
            return 3;
        if (p->class_id == JS_CLASS_ARRAY && p->fast_array) {
            if ((uint32_t)idx < p->u.array.count) {
                ret = 1;
                goto commit_prim_key;
            }
            return 3;
        }
        if (unlikely(p->is_exotic))
            return 3;
        atom = __JS_AtomFromUInt32((uint32_t)idx);
        ret = qjs_fast_op_has_own_or_proto(p, atom);
        if (unlikely(ret < 0))
            return 3;
    commit_prim_key:
        sp[-2] = js_bool(ret);
        if (likely(JS_REF_COUNT(p) > 1)) {
            JS_REF_COUNT(p)--;
        } else {
            sp[-1] = JS_UNDEFINED;
            frame->saved_sp = sp - 1;
            frame->sf.cur_sp = sp - 1;
            frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_begin_c(state);
#endif
            JS_FreeValue(ctx, op2);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_finish_c(state);
#endif
        }
        state->sp = sp - 1;
        frame->saved_sp = sp - 1;
        state->pc = pc + 1;
        return 2;
    }
    if (JS_VALUE_GET_TAG(op1) == JS_TAG_STRING && !p->is_exotic) {
        JSString *s = JS_VALUE_GET_STRING(op1);
        JSRuntime *rt = ctx->rt;
        bool may_num = false;
        uint32_t c_slot = 0, c_idx = 0, c_h = 0;
        if (unlikely(s->is_wide_char))
            return 3;
        if (p->shape->prop_count != 0 &&
            (s->atom_type == 0 || s->atom_type == JS_ATOM_TYPE_STRING) &&
            js_str_key_cache_probe(rt, p, s, &c_slot, &c_idx, &c_h)) {
            ret = 1;
            goto fast_in_str_commit;
        }
        atom = js_find_existing_string_atom(rt, s, &may_num);
        if (unlikely(may_num))
            return 3;
        if (atom == JS_ATOM_NULL) {
            for (JSObject *cur = p; cur; cur = cur->shape->proto) {
                if (unlikely(cur->is_exotic))
                    return 3;
            }
            ret = 0;
        } else {
            JSProperty *own_pr = NULL;
            JSShapeProperty *own_prs = find_own_property(&own_pr, p, atom);
            if (own_prs) {
                if (unlikely((own_prs->flags & JS_PROP_TMASK) == JS_PROP_VARREF))
                    return 3;
                if (likely(!(own_prs->flags & JS_PROP_TMASK) && s->hash != 0 &&
                           !(s->len > 0 && str8(s)[0] >= '0' && str8(s)[0] <= '9'))) {
                    StrKeySlotCache *kc = js_str_key_cache_rt_ptr(rt);
                    if (likely(kc != NULL)) {
                        uint32_t kh = s->hash;
                        uint32_t kidx =
                            (uint32_t)((((uintptr_t)p->shape >> 5) ^ kh ^ (kh >> 8)) & 255u);
                        StrKeySlotCache *ke = &kc[kidx];
                        ke->rt_id = (uintptr_t)rt;
                        ke->shape_id = (uintptr_t)p->shape;
                        ke->hash = kh;
                        ke->atom = (uint32_t)atom;
                        ke->slot = (uint32_t)(own_pr - p->prop);
                        ke->len = s->len;
                    }
                }
                ret = 1;
            } else {
#ifdef QJS_PROPERTY_IC
                uint64_t epoch = rt->property_ic_epoch;
                uint64_t mega_epoch = rt->property_ic_mega_epoch;
                uint32_t nidx = (uint32_t)((((uintptr_t)p->shape >> 5) ^ (uint32_t)atom) & 63u);
                QjsFastInProtoCacheEntry *ne = &qjs_fast_in_proto_cache_tls_ptr()->entries[nidx];
                if (likely(epoch && mega_epoch && (p->shape->is_hashed & 1) && ne->epoch == epoch &&
                           ne->mega_epoch == mega_epoch && ne->shape_id == (uintptr_t)p->shape &&
                           ne->atom == (uint32_t)atom)) {
                    ret = ne->ret;
                    goto fast_in_str_commit;
                }
#endif
                ret = qjs_fast_op_has_own_or_proto(p->shape->proto, atom);
                if (unlikely(ret < 0))
                    return 3;
#ifdef QJS_PROPERTY_IC
                JSObject *proto = p->shape->proto;
                if (epoch && mega_epoch && (p->shape->is_hashed & 1) && proto &&
                    !proto->is_exotic && proto->shape->proto == NULL) {
                    p->shape->is_hashed |= JS_IC_MEGA_CACHED;
                    proto->is_prototype = true;
                    ne->epoch = epoch;
                    ne->mega_epoch = mega_epoch;
                    ne->shape_id = (uintptr_t)p->shape;
                    ne->atom = (uint32_t)atom;
                    ne->ret = (uint8_t)ret;
                }
#endif
            }
        }
    fast_in_str_commit:
        sp[-2] = js_bool(ret);
        if (likely(JS_REF_COUNT(s) > 1 && JS_REF_COUNT(p) > 1)) {
            JS_REF_COUNT(s)--;
            JS_REF_COUNT(p)--;
        } else {
            sp[-1] = JS_UNDEFINED;
            frame->saved_sp = sp - 1;
            frame->sf.cur_sp = sp - 1;
            frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_begin_c(state);
#endif
            JS_FreeValue(ctx, op1);
            JS_FreeValue(ctx, op2);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_finish_c(state);
#endif
        }
        state->sp = sp - 1;
        frame->saved_sp = sp - 1;
        state->pc = pc + 1;
        return 2;
    }
    return 3;
}

/* Fast OP_fclosure8 / OP_fclosure: construct closure with direct fast-resume (return 2). */
QJS_FAST_SLOW_OP_ATTR int JS_FastFClosure8(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFunctionBytecode *b = frame->bytecode;
    JSContext *ctx = b->realm;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSObject *cur_func;
    JSValue fn;
    uint32_t idx;
    uint8_t *next_pc;

    if (pc[0] == OP_fclosure8) {
        idx = pc[1];
        next_pc = pc + 2;
    } else if (pc[0] == OP_fclosure) {
        idx = get_u32(pc + 1);
        next_pc = pc + 5;
    } else {
        return 3;
    }
    if (unlikely(JS_VALUE_GET_TAG(frame->sf.cur_func) != JS_TAG_OBJECT))
        return 3;
    cur_func = JS_VALUE_GET_OBJ(frame->sf.cur_func);
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && defined(QJS_PROPERTY_IC)
    {
        JSValue cval = b->cpool[idx];
        if (likely(JS_VALUE_GET_TAG(cval) == JS_TAG_FUNCTION_BYTECODE &&
                   (ctx->closure_template_mode & 5u) == 5u)) {
            JSFunctionBytecode *cb = (JSFunctionBytecode *)JS_VALUE_GET_PTR(cval);
            JSAtom cname = cb->func_name ? cb->func_name : JS_ATOM_empty_string;
            JSRuntime *rt = ctx->rt;
            if (likely((cb->func_kind == JS_FUNC_NORMAL || cb->func_kind == JS_FUNC_ASYNC) &&
                       !__JS_AtomIsTaggedInt(cname) &&
                       rt->atom_array[cname]->atom_type == JS_ATOM_TYPE_STRING)) {
                int sidx = (cb->func_kind == JS_FUNC_ASYNC ? 2 : 0) + cb->has_prototype;
                JSShape *tsh = ctx->closure_template_shapes[sidx];
                JSClassID cid = (cb->func_kind == JS_FUNC_ASYNC) ? JS_CLASS_ASYNC_FUNCTION
                                                                 : JS_CLASS_BYTECODE_FUNCTION;
                JSValue cproto = ctx->class_proto[cid];
                size_t tail_bytes = (size_t)cb->closure_var_count * sizeof(JSVarRef *);
                if (likely(tsh != NULL &&
                           (JS_VALUE_GET_TAG(cproto) == JS_TAG_OBJECT || JS_IsNull(cproto)) &&
                           tsh->proto == (JS_IsNull(cproto) ? NULL : JS_VALUE_GET_OBJ(cproto)))) {
                    size_t inline_bytes = qjs_inline_property_plan(tsh, tail_bytes, 0u);
                    if (likely(inline_bytes != 0)) {
                        js_trigger_gc(rt, inline_bytes);
                        JSObject *p = js_malloc(ctx, inline_bytes);
                        if (unlikely(!p)) {
                            fn = JS_EXCEPTION;
                            goto fast_fclosure_exception;
                        }
                        p->class_id = cid;
                        p->extensible = true;
                        p->free_mark = 0;
                        p->is_exotic = 0;
                        p->fast_array = 0;
                        p->is_constructor = cb->has_prototype ? 1 : 0;
                        p->is_uncatchable_error = 0;
                        p->tmp_mark = 0;
                        p->is_HTMLDDA = 0;
                        p->is_prototype = 0;
                        p->turbo_obj_flags = tail_bytes ? 64 : 0;
                        p->first_weak_ref = NULL;
                        JS_REF_COUNT(cb)++;
                        p->u.func.function_bytecode = cb;
                        p->u.func.home_object = NULL;
                        JSVarRef **vrefs = tail_bytes ? (JSVarRef **)(p + 1) : NULL;
                        if (vrefs)
                            memset(vrefs, 0, tail_bytes);
                        p->u.func.var_refs = vrefs;
                        p->shape = js_dup_shape(tsh);
                        p->prop = qjs_inline_property_initialize(p, tsh, tail_bytes, inline_bytes);
                        p->prop[0].u.value = js_int32(cb->defined_arg_count);
                        p->prop[1].u.value = js_dup(JS_MKPTR(JS_TAG_STRING, rt->atom_array[cname]));
                        if (cb->has_prototype) {
                            p->prop[2].u.init.realm_and_id =
                                (uintptr_t)JS_DupContext(ctx) | JS_AUTOINIT_ID_PROTOTYPE;
                            p->prop[2].u.init.opaque = NULL;
                        }
                        JS_REF_COUNT(p) = 1;
                        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
                        fn = JS_MKPTR(JS_TAG_OBJECT, p);

                        if (cb->closure_var_count > 0) {
                            JSStackFrame *sf = &frame->sf;
                            JSVarRef **cur_vrefs = cur_func->u.func.var_refs;
                            JSVarDef *parent_vd = b->vardefs;
                            for (int ci = 0; ci < cb->closure_var_count; ci++) {
                                JSClosureVar *cv = &cb->closure_var[ci];
                                JSVarRef *vr = NULL;
                                switch (cv->closure_type) {
                                case JS_CLOSURE_LOCAL:
                                    if (likely(parent_vd != NULL && sf->var_refs != NULL)) {
                                        JSVarDef *vd = &parent_vd[b->arg_count + cv->var_idx];
                                        if (likely(vd->is_captured &&
                                                   (vr = sf->var_refs[vd->var_ref_idx]) != NULL)) {
                                            JS_REF_COUNT(vr)++;
                                            break;
                                        }
                                    }
                                    vr = get_var_ref(ctx, sf, cv->var_idx, false);
                                    break;
                                case JS_CLOSURE_ARG:
                                    if (likely(parent_vd != NULL && sf->var_refs != NULL)) {
                                        JSVarDef *vd = &parent_vd[cv->var_idx];
                                        if (likely(vd->is_captured &&
                                                   (vr = sf->var_refs[vd->var_ref_idx]) != NULL)) {
                                            JS_REF_COUNT(vr)++;
                                            break;
                                        }
                                    }
                                    vr = get_var_ref(ctx, sf, cv->var_idx, true);
                                    break;
                                case JS_CLOSURE_REF:
                                case JS_CLOSURE_GLOBAL_REF:
                                    vr = cur_vrefs[cv->var_idx];
                                    JS_REF_COUNT(vr)++;
                                    break;
                                default:
                                    abort();
                                }
                                if (unlikely(!vr)) {
                                    memset(&vrefs[ci], 0,
                                           (size_t)(cb->closure_var_count - ci) * sizeof(vrefs[0]));
                                    JS_FreeValue(ctx, fn);
                                    fn = JS_EXCEPTION;
                                    goto fast_fclosure_exception;
                                }
                                vrefs[ci] = vr;
                            }
                        }
                        goto fast_fclosure_done;
                    }
                }
            }
        }
    }
#endif
    fn = js_closure(ctx, js_dup(b->cpool[idx]), cur_func->u.func.var_refs, &frame->sf);
    if (unlikely(JS_IsException(fn))) {
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && defined(QJS_PROPERTY_IC)
    fast_fclosure_exception:
#endif
        state->pc = next_pc;
        state->sp = sp;
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && defined(QJS_PROPERTY_IC)
fast_fclosure_done:
#endif
    sp[0] = fn;
    sp += 1;
    state->sp = sp;
    state->pc = next_pc;
    frame->saved_sp = sp;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_finish_c(state);
#endif
    return 2;
}

#if !defined(_WIN32)
/* Fast OP_define_field: O(1) inline Property IC transition hit (zero C-frame
 * boundary, zero hash lookup), populating the IC via js_property_ic_define on
 * miss and declining cleanly to the ordinary literal owner when Property IC is off. */
QJS_FAST_SLOW_OP_ATTR int JS_FastDefineField(JSFrameRegisterState *state)
{
#ifdef QJS_PROPERTY_IC
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSPropertyIC *ic = frame->bytecode->property_ic;
    if (unlikely(rt->property_ic_mode != 1 || ic == JS_IC_DISABLED))
        return 3;
    JSAtom atom = get_u32(pc + 1);
    uint8_t *next_pc = pc + 5;
    if (likely(JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(sp[-2]);
        JSShape *sh = p->shape;
        if (likely(js_property_ic_is_ptr(ic))) {
            uint32_t pos = (uint32_t)(pc - frame->bytecode->byte_code_buf) >> 2;
            JSPropertyICSite *site = pos < ic->map_count ? ic->map[pos] : NULL;
            if (likely(site && !site->megamorphic && site->count > 0)) {
                JSPropertyICWay *way = &site->primary;
                if (likely(
                        way->shape == sh &&
                        (way->kind == JS_IC_TRANSITION || way->kind == JS_IC_TRANSITION_RESIZE) &&
                        rt->property_ic_epoch && way->epoch == rt->property_ic_epoch &&
                        p->class_id == JS_CLASS_OBJECT && p->extensible && !p->is_exotic &&
                        !p->is_prototype)) {
                    if (likely(way->kind == JS_IC_TRANSITION && p->prop != NULL &&
                               way->slot < (uint32_t)sh->prop_size)) {
                        p->prop[way->slot].u.value = sp[-1];
                        sp[-1] = JS_UNDEFINED;
                        p->shape = js_dup_shape(way->transition);
                        js_free_shape(rt, sh);
                        state->pc = next_pc;
                        state->sp = sp - 1;
                        frame->saved_sp = sp - 1;
                        frame->sf.cur_pc = next_pc;
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
                        return 2;
                    }
                    /* Inline JS_IC_TRANSITION_RESIZE without re-scanning js_ic_site / js_ic_match */
                    frame->saved_sp = sp;
                    frame->sf.cur_sp = sp;
                    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                    js_frame_begin_c(state);
#endif
                    JSProperty *props = qjs_inline_property_realloc(
                        ctx, p, (size_t)way->transition->prop_size * sizeof(p->prop[0]));
                    if (likely(props != NULL)) {
                        p->prop = props;
                        p->prop[way->slot].u.value = sp[-1];
                        sp[-1] = JS_UNDEFINED;
                        p->shape = js_dup_shape(way->transition);
                        js_free_shape(rt, sh);
                        state->pc = next_pc;
                        state->sp = sp - 1;
                        frame->saved_sp = sp - 1;
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                        js_frame_finish_c(state);
#endif
                        return 2;
                    }
                    state->pc = next_pc;
                    state->sp = sp;
                    state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                    js_frame_finish_c(state);
#endif
                    return JS_FrameInterpSlow(state);
                }
            }
        }
    }
    JSFunctionBytecode *dfb = frame->bytecode;
    bool skip_cold_1shot_ic = (JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT &&
                               JS_VALUE_GET_OBJ(sp[-2])->shape->prop_count >= 64);
    if (!skip_cold_1shot_ic && !js_property_ic_is_ptr(ic) && ic != JS_IC_DISABLED &&
        !rt->property_ic_warmup && dfb->byte_code_len >= 512 && dfb->func_name != JS_ATOM__eval_) {
        uint32_t pc_off = (uint32_t)(pc - dfb->byte_code_buf);
        uint32_t bucket = (uint32_t)(((uint64_t)pc_off * 511u) / (uint32_t)dfb->byte_code_len);
        uintptr_t raw = (uintptr_t)ic;
        if (raw == 0) {
            dfb->property_ic = (JSPropertyIC *)(uintptr_t)(8u + (bucket << 3));
            skip_cold_1shot_ic = true;
        } else if ((raw & 1u) == 0 && raw >= 8u && raw <= 4094u) {
            uint32_t prev_bucket = (uint32_t)((raw - 8u) >> 3);
            if (bucket > prev_bucket) {
                dfb->property_ic = (JSPropertyIC *)(uintptr_t)(8u + (bucket << 3));
                skip_cold_1shot_ic = true;
            } else if (bucket == prev_bucket && (raw & 6u) < 6u) {
                dfb->property_ic = (JSPropertyIC *)(raw + 2u);
                skip_cold_1shot_ic = true;
            } else {
                dfb->property_ic = NULL;
            }
        }
    }
    JSValue val = sp[-1];
    sp[-1] = JS_UNDEFINED;
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    frame->sf.cur_sp = sp - 1;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_begin_c(state);
#endif
    int ret = skip_cold_1shot_ic
                  ? JS_DefinePropertyValue(ctx, sp[-2], atom, val, JS_PROP_C_W_E | JS_PROP_THROW)
                  : js_property_ic_define(ctx, dfb, pc, sp[-2], atom, val);
    if (unlikely(ret < 0)) {
        state->pc = next_pc;
        state->sp = sp - 1;
        frame->saved_sp = sp - 1;
        frame->sf.cur_sp = sp - 1;
        frame->sf.cur_pc = next_pc;
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
    state->pc = next_pc;
    state->sp = sp - 1;
    frame->saved_sp = sp - 1;
    frame->sf.cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_finish_c(state);
#endif
    return 2;
#else
    (void)state;
    return 3;
#endif
}
#endif

/* Fast OP_check_brand: verify brand on object with direct fast-resume (return 2). */
QJS_FAST_SLOW_OP_ATTR int JS_FastCheckBrand(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    if (likely(JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT &&
               JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT)) {
        int ret = JS_CheckBrand(ctx, sp[-2], sp[-1]);
        if (likely(ret > 0)) {
            uint8_t *next_pc = pc + 1;
            state->pc = next_pc;
            frame->sf.cur_pc = next_pc;
            return 2;
        }
    }
    return 3;
}

/* Fast OP_add_brand: attach brand to instance with direct fast-resume (return 2). */
QJS_FAST_SLOW_OP_ATTR int JS_FastAddBrand(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue v0 = sp[-2], v1 = sp[-1];
    if (likely(JS_VALUE_GET_TAG(v0) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(v1) == JS_TAG_OBJECT)) {
        uint8_t *next_pc = pc + 1;
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
        js_frame_begin_c(state);
#endif
        int ret = JS_AddBrand(ctx, v0, v1);
        if (likely(ret >= 0)) {
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            state->pc = next_pc;
            state->sp = sp - 2;
            frame->saved_sp = sp - 2;
            frame->sf.cur_sp = sp - 2;
            JS_FreeValue(ctx, v0);
            JS_FreeValue(ctx, v1);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
            js_frame_finish_c(state);
#endif
            return 2;
        }
        state->pc = next_pc;
        state->sp = sp;
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
    return 3;
}

#if !defined(_WIN32)
/* Fast OP_get_private_field: zero-C-frame TLS shape-slot load when object and
 * private symbol do not trigger destruction. */
QJS_FAST_SLOW_OP_ATTR int JS_FastGetPrivateField(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue obj = sp[-2];
    JSValue name = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSAtom prop = js_symbol_to_atom(ctx, name);
        JSValue val;
        if (likely(qjs_priv_field_get_fast(ctx, p, prop, &val))) {
            uint8_t *next_pc = pc + 1;
            JSAtomStruct *sym = (JSAtomStruct *)JS_VALUE_GET_PTR(name);
            sp[-2] = val;
            sp[-1] = JS_UNDEFINED;
            state->pc = next_pc;
            state->sp = sp - 1;
            frame->saved_sp = sp - 1;
            frame->sf.cur_pc = next_pc;
            if (likely(JS_REF_COUNT(p) > 1 && JS_REF_COUNT(sym) > 1)) {
                --JS_REF_COUNT(p);
                --JS_REF_COUNT(sym);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                return 2;
            }
            frame->sf.cur_sp = sp - 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
            js_frame_begin_c(state);
#endif
            if (JS_REF_COUNT(sym) > 1)
                --JS_REF_COUNT(sym);
            else
                JS_FreeValue(ctx, name);
            if (JS_REF_COUNT(p) > 1)
                --JS_REF_COUNT(p);
            else
                JS_FreeValue(ctx, obj);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
            js_frame_finish_c(state);
#endif
            return 2;
        }
    }
    return 3;
}

/* Fast OP_put_private_field: zero-C-frame TLS shape-slot store when old value,
 * object, and private symbol do not trigger destruction. */
QJS_FAST_SLOW_OP_ATTR int JS_FastPutPrivateField(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue obj = sp[-3];
    JSValue val = sp[-2];
    JSValue name = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSRuntime *rt = state->rt;
        JSShape *sh = p->shape;
        JSAtom prop = js_symbol_to_atom(ctx, name);
        uint32_t idx =
            (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);
        PrivFieldSlotCache *pfc = js_priv_field_cache_rt_ptr(rt);
        PrivFieldSlotCache *e = pfc ? &pfc[idx] : NULL;
        JSProperty *pr = NULL;
        if (likely(e != NULL && e->rt_id == (uintptr_t)rt && e->shape_id == (uintptr_t)sh &&
                   e->atom == (uint32_t)prop && e->slot < (uint32_t)sh->prop_count)) {
            JSShapeProperty *prs = &get_shape_prop(sh)[e->slot];
            if (likely(prs->atom == prop && !(prs->flags & JS_PROP_TMASK)))
                pr = &p->prop[e->slot];
        }
        if (unlikely(!pr)) {
            JSProperty *found_pr = NULL;
            JSShapeProperty *prs = find_own_property(&found_pr, p, prop);
            if (likely(prs && !(prs->flags & JS_PROP_TMASK))) {
                if (likely(e != NULL)) {
                    e->rt_id = (uintptr_t)rt;
                    e->shape_id = (uintptr_t)sh;
                    e->atom = (uint32_t)prop;
                    e->slot = (uint32_t)(found_pr - p->prop);
                }
                pr = found_pr;
            }
        }
        if (likely(pr != NULL)) {
            uint8_t *next_pc = pc + 1;
            JSValue old_val = pr->u.value;
            JSAtomStruct *sym = (JSAtomStruct *)JS_VALUE_GET_PTR(name);
            pr->u.value = val;
            sp[-3] = JS_UNDEFINED;
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            state->pc = next_pc;
            state->sp = sp - 3;
            frame->saved_sp = sp - 3;
            frame->sf.cur_pc = next_pc;
            bool old_fast =
                !JS_VALUE_HAS_REF_COUNT(old_val) || JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1;
            if (likely(old_fast && JS_REF_COUNT(p) > 1 && JS_REF_COUNT(sym) > 1)) {
                if (JS_VALUE_HAS_REF_COUNT(old_val))
                    --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                --JS_REF_COUNT(p);
                --JS_REF_COUNT(sym);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                return 2;
            }
            frame->sf.cur_sp = sp - 3;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
            js_frame_begin_c(state);
#endif
            if (JS_VALUE_HAS_REF_COUNT(old_val)) {
                if (JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1)
                    --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                else
                    JS_FreeValue(ctx, old_val);
            }
            if (JS_REF_COUNT(sym) > 1)
                --JS_REF_COUNT(sym);
            else
                JS_FreeValue(ctx, name);
            if (JS_REF_COUNT(p) > 1)
                --JS_REF_COUNT(p);
            else
                JS_FreeValue(ctx, obj);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
            js_frame_finish_c(state);
#endif
            return 2;
        }
    }
    return 3;
}

/* Fast OP_define_private_field: zero-C-frame hashed-shape transition when
 * property capacity already fits, declining cleanly on first shape creation / error. */
QJS_FAST_SLOW_OP_ATTR int JS_FastDefinePrivateField(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSValue obj = sp[-3];
    JSValue name = sp[-2];
    JSValue val = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSAtom prop = js_symbol_to_atom(ctx, name);
        JSShape *sh = p->shape;
        if (likely(p->extensible && !p->is_exotic && p->class_id == JS_CLASS_OBJECT &&
                   !p->is_prototype && sh->is_hashed && !sh->deleted_prop_count &&
                   !__JS_AtomIsTaggedInt(prop))) {
            JSShape *next_sh = find_hashed_shape_prop(rt, sh, prop, JS_PROP_C_W_E);
            if (likely(next_sh != NULL)) {
                uint32_t cap =
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                    qjs_inline_property_current(p)
                        ? qjs_inline_property_header(p)->property_capacity
                        :
#endif
                        (uint32_t)sh->prop_size;
                uint8_t *next_pc = pc + 1;
                JSAtomStruct *sym = (JSAtomStruct *)JS_VALUE_GET_PTR(name);
                if (likely(p->prop != NULL && (uint32_t)next_sh->prop_size <= cap &&
                           JS_REF_COUNT(sym) > 1)) {
                    p->prop[sh->prop_count].u.value = val;
                    p->shape = js_dup_shape(next_sh);
                    js_free_shape(rt, sh);
                    --JS_REF_COUNT(sym);
                    sp[-2] = JS_UNDEFINED;
                    sp[-1] = JS_UNDEFINED;
                    state->pc = next_pc;
                    state->sp = sp - 2;
                    frame->saved_sp = sp - 2;
                    frame->sf.cur_pc = next_pc;
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    return 2;
                }
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                state->sp = sp - 2;
                frame->saved_sp = sp - 2;
                frame->sf.cur_sp = sp - 2;
                frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                js_frame_begin_c(state);
#endif
                if ((uint32_t)next_sh->prop_size > cap || unlikely(!p->prop)) {
                    size_t need = sizeof(JSProperty) * (size_t)next_sh->prop_size;
                    JSProperty *new_prop = qjs_inline_property_realloc(ctx, p, need);
                    if (unlikely(!new_prop)) {
                        JS_FreeValue(ctx, val);
                        if (JS_REF_COUNT(sym) > 1)
                            --JS_REF_COUNT(sym);
                        else
                            JS_FreeValue(ctx, name);
                        state->pc = next_pc;
                        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                        js_frame_finish_c(state);
#endif
                        return JS_FrameInterpSlow(state);
                    }
                    p->prop = new_prop;
                }
                p->prop[sh->prop_count].u.value = val;
                p->shape = js_dup_shape(next_sh);
                js_free_shape(rt, sh);
                if (JS_REF_COUNT(sym) > 1)
                    --JS_REF_COUNT(sym);
                else
                    JS_FreeValue(ctx, name);
                state->pc = next_pc;
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                js_frame_finish_c(state);
#endif
                return 2;
            }
        }
    }
    return 3;
}

/* Fast OP_get_array_el on JS_CLASS_OBJECT with JS_TAG_STRING key:
 * zero-C-frame TLS StrKeySlotCache lookup, falling back to js_try_get_property_string
 * and returning 3 to decline cleanly on exotic/accessor/numeric keys. */
QJS_FAST_SLOW_OP_ATTR int JS_FastGetArrayElStrObj(JSFrameRegisterState *state)
{
    if (unlikely(!js_string_key_lookup_enabled()))
        return 3;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSValue obj_val = sp[-2];
    JSValue key_val = sp[-1];
    JSObject *obj = JS_VALUE_GET_OBJ(obj_val);
    JSString *str = JS_VALUE_GET_STRING(key_val);
    uint8_t *next_pc = pc + 1;
    uint32_t c_slot = 0, c_idx = 0, c_h = 0;
    bool can_cache = false;

    if (likely(!obj->is_exotic && !str->is_wide_char &&
               (str->atom_type == 0 || str->atom_type == JS_ATOM_TYPE_STRING))) {
        if (js_str_key_cache_probe(rt, obj, str, &c_slot, &c_idx, &c_h)) {
            JSValue v = obj->prop[c_slot].u.value;
            if (likely(!JS_IsUninitialized(v))) {
                sp[-2] = js_dup(v);
                sp[-1] = JS_UNDEFINED;
                state->pc = next_pc;
                state->sp = sp - 1;
                frame->saved_sp = sp - 1;
                frame->sf.cur_pc = next_pc;
                if (likely(JS_REF_COUNT(obj) > 1 && JS_REF_COUNT(str) > 1)) {
                    --JS_REF_COUNT(obj);
                    --JS_REF_COUNT(str);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    return 2;
                }
                frame->sf.cur_sp = sp - 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                js_frame_begin_c(state);
#endif
                if (JS_REF_COUNT(str) > 1)
                    --JS_REF_COUNT(str);
                else
                    JS_FreeValue(ctx, key_val);
                if (JS_REF_COUNT(obj) > 1)
                    --JS_REF_COUNT(obj);
                else
                    JS_FreeValue(ctx, obj_val);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                js_frame_finish_c(state);
#endif
                return 2;
            }
        }
        can_cache = !(str->len > 0 && str8(str)[0] >= '0' && str8(str)[0] <= '9');
    }

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_begin_c(state);
#endif
    JSValue val = JS_UNDEFINED;
    bool ok = js_try_get_property_string_miss(ctx, obj_val, key_val, &val, can_cache, c_idx, c_h);
    if (likely(ok)) {
        sp[-2] = val;
        sp[-1] = JS_UNDEFINED;
        state->pc = next_pc;
        state->sp = sp - 1;
        frame->saved_sp = sp - 1;
        frame->sf.cur_sp = sp - 1;
        if (JS_REF_COUNT(obj) > 1)
            --JS_REF_COUNT(obj);
        else
            JS_FreeValue(ctx, obj_val);
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
        js_frame_finish_c(state);
#endif
        return 2;
    }
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_finish_c(state);
#endif
    return 3;
}
#endif

/* Fast OP_put_array_el on JS_CLASS_OBJECT with JS_TAG_STRING key:
 * zero-C-frame TLS StrKeySlotCache overwrite, plus direct hashed-shape transition
 * on null-proto objects and js_try_set_property_string fallback. */
QJS_FAST_SLOW_OP_ATTR int JS_FastPutArrayElStrObj(JSFrameRegisterState *state)
{
    if (unlikely(!js_string_key_lookup_enabled()))
        return 3;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSValue obj_val = sp[-3];
    JSValue key_val = sp[-2];
    JSValue val = sp[-1];
    JSObject *obj = JS_VALUE_GET_OBJ(obj_val);
    JSString *str = JS_VALUE_GET_STRING(key_val);
    uint8_t *next_pc = pc + 1;
    uint32_t c_slot = 0, c_idx = 0, c_h = 0;
    bool can_cache = false;

    if (likely(!obj->is_exotic && !str->is_wide_char &&
               (str->atom_type == 0 || str->atom_type == JS_ATOM_TYPE_STRING))) {
        JSShape *sh = obj->shape;
        if (sh->prop_count != 0 && js_str_key_cache_probe(rt, obj, str, &c_slot, &c_idx, &c_h)) {
            JSShapeProperty *prs = &get_shape_prop(sh)[c_slot];
            if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                       JS_PROP_WRITABLE)) {
                JSValue old_val = obj->prop[c_slot].u.value;
                obj->prop[c_slot].u.value = val;
                sp[-3] = JS_UNDEFINED;
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                state->pc = next_pc;
                state->sp = sp - 3;
                frame->saved_sp = sp - 3;
                frame->sf.cur_pc = next_pc;
                bool old_fast =
                    !JS_VALUE_HAS_REF_COUNT(old_val) || JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1;
                if (likely(old_fast && JS_REF_COUNT(obj) > 1 && JS_REF_COUNT(str) > 1)) {
                    if (JS_VALUE_HAS_REF_COUNT(old_val))
                        --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                    --JS_REF_COUNT(obj);
                    --JS_REF_COUNT(str);
                    if (!FRAME_CHECKPOINT(frame))
                        frame->sf.cur_sp = NULL;
                    return 2;
                }
                frame->sf.cur_sp = sp - 3;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                js_frame_begin_c(state);
#endif
                if (JS_VALUE_HAS_REF_COUNT(old_val)) {
                    if (JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1)
                        --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                    else
                        JS_FreeValue(ctx, old_val);
                }
                if (JS_REF_COUNT(str) > 1)
                    --JS_REF_COUNT(str);
                else
                    JS_FreeValue(ctx, key_val);
                if (JS_REF_COUNT(obj) > 1)
                    --JS_REF_COUNT(obj);
                else
                    JS_FreeValue(ctx, obj_val);
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                js_frame_finish_c(state);
#endif
                return 2;
            }
        }
        can_cache = !(str->len > 0 && str8(str)[0] >= '0' && str8(str)[0] <= '9');
        if (likely(obj->extensible && !obj->is_prototype && sh->is_hashed &&
                   !sh->deleted_prop_count && JS_REF_COUNT(obj) > 1)) {
            bool may_num = false;
            JSAtom atom = js_find_existing_string_atom(rt, str, &may_num);
            if (likely(!may_num && atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom) &&
                       js_proto_chain_clean_for_add(sh->proto, atom))) {
                JSShape *next_sh = find_hashed_shape_prop(rt, sh, atom, JS_PROP_C_W_E);
                if (likely(next_sh != NULL)) {
                    uint32_t cap =
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                        qjs_inline_property_current(obj)
                            ? qjs_inline_property_header(obj)->property_capacity
                            :
#endif
                            (uint32_t)sh->prop_size;
                    uint32_t added_slot = (uint32_t)sh->prop_count;
                    if (likely(obj->prop != NULL && (uint32_t)next_sh->prop_size <= cap)) {
                        obj->prop[added_slot].u.value = val;
                        obj->shape = js_dup_shape(next_sh);
                        js_free_shape(rt, sh);
                        if (can_cache && str->hash != 0) {
                            StrKeySlotCache *kc = js_str_key_cache_rt_ptr(rt);
                            if (likely(kc != NULL)) {
                                uint32_t kh = str->hash;
                                uint32_t kidx =
                                    (uint32_t)((((uintptr_t)next_sh >> 5) ^ kh ^ (kh >> 8)) & 255u);
                                StrKeySlotCache *ke = &kc[kidx];
                                ke->rt_id = (uintptr_t)rt;
                                ke->shape_id = (uintptr_t)next_sh;
                                ke->hash = kh;
                                ke->atom = (uint32_t)atom;
                                ke->slot = added_slot;
                                ke->len = str->len;
                            }
                        }
                        --JS_REF_COUNT(obj);
                        sp[-3] = JS_UNDEFINED;
                        sp[-2] = JS_UNDEFINED;
                        sp[-1] = JS_UNDEFINED;
                        state->pc = next_pc;
                        state->sp = sp - 3;
                        frame->saved_sp = sp - 3;
                        frame->sf.cur_pc = next_pc;
                        if (likely(JS_REF_COUNT(str) > 1)) {
                            --JS_REF_COUNT(str);
                            if (!FRAME_CHECKPOINT(frame))
                                frame->sf.cur_sp = NULL;
                            return 2;
                        }
                        frame->sf.cur_sp = sp - 3;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                        js_frame_begin_c(state);
#endif
                        JS_FreeValue(ctx, key_val);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                        js_frame_finish_c(state);
#endif
                        return 2;
                    }
                    /* In-place property storage realloc when transition shape exceeds capacity */
                    frame->saved_sp = sp;
                    frame->sf.cur_sp = sp;
                    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                    js_frame_begin_c(state);
#endif
                    size_t need_bytes = sizeof(JSProperty) * (size_t)next_sh->prop_size;
                    JSProperty *new_prop =
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                        qjs_inline_property_realloc(ctx, obj, need_bytes);
#else
                        js_realloc(ctx, obj->prop, need_bytes);
#endif
                    if (likely(new_prop != NULL)) {
                        obj->prop = new_prop;
                        obj->prop[added_slot].u.value = val;
                        obj->shape = js_dup_shape(next_sh);
                        js_free_shape(rt, sh);
                        if (can_cache && str->hash != 0) {
                            StrKeySlotCache *kc = js_str_key_cache_rt_ptr(rt);
                            if (likely(kc != NULL)) {
                                uint32_t kh = str->hash;
                                uint32_t kidx =
                                    (uint32_t)((((uintptr_t)next_sh >> 5) ^ kh ^ (kh >> 8)) & 255u);
                                StrKeySlotCache *ke = &kc[kidx];
                                ke->rt_id = (uintptr_t)rt;
                                ke->shape_id = (uintptr_t)next_sh;
                                ke->hash = kh;
                                ke->atom = (uint32_t)atom;
                                ke->slot = added_slot;
                                ke->len = str->len;
                            }
                        }
                        sp[-3] = JS_UNDEFINED;
                        sp[-2] = JS_UNDEFINED;
                        sp[-1] = JS_UNDEFINED;
                        state->pc = next_pc;
                        state->sp = sp - 3;
                        frame->saved_sp = sp - 3;
                        frame->sf.cur_sp = sp - 3;
                        frame->sf.cur_pc = next_pc;
                        if (JS_REF_COUNT(str) > 1)
                            --JS_REF_COUNT(str);
                        else
                            JS_FreeValue(ctx, key_val);
                        if (JS_REF_COUNT(obj) > 1)
                            --JS_REF_COUNT(obj);
                        else
                            JS_FreeValue(ctx, obj_val);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                        js_frame_finish_c(state);
#endif
                        return 2;
                    }
                    state->pc = next_pc;
                    state->sp = sp;
                    state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                    js_frame_finish_c(state);
#endif
                    return JS_FrameInterpSlow(state);
                }
            }
        }
    }

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
    int out_ret = 0;
    bool ok = js_try_set_property_string_miss(ctx, obj_val, key_val, val, 0, &out_ret, can_cache);
    if (likely(ok)) {
        sp[-3] = JS_UNDEFINED;
        sp[-2] = JS_UNDEFINED;
        sp[-1] = JS_UNDEFINED;
        state->pc = next_pc;
        state->sp = sp - 3;
        frame->saved_sp = sp - 3;
        frame->sf.cur_sp = sp - 3;
        if (JS_REF_COUNT(obj) > 1)
            --JS_REF_COUNT(obj);
        else
            JS_FreeValue(ctx, obj_val);
        if (unlikely(out_ret < 0)) {
            state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
            js_frame_finish_c(state);
#endif
            return JS_FrameInterpSlow(state);
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        return 2;
    }
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_finish_c(state);
#endif
    return 3;
}

/* Fast OP_define_array_el on JS_CLASS_OBJECT with JS_TAG_STRING key ({ [k]: v }, { ...a, [k]: v }):
 * consumes sp[-1] (val) while keeping sp[-3] (obj) and sp[-2] (key) on the stack (sp -= 1). */
QJS_FAST_SLOW_OP_ATTR int JS_FastDefineArrayElStrObj(JSFrameRegisterState *state)
{
    if (unlikely(!js_string_key_lookup_enabled()))
        return 3;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSStackFrame *sf = &frame->sf;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = state->rt;
    JSValue obj = sp[-3];
    JSValue idx_val = sp[-2];
    JSObject *o = JS_VALUE_GET_OBJ(obj);
    JSString *s = JS_VALUE_GET_STRING(idx_val);
    uint8_t *next_pc = pc + 1;

    if (unlikely(o->is_exotic || !o->extensible || o->is_prototype || s->is_wide_char ||
                 (s->len > 0 && str8(s)[0] >= '0' && str8(s)[0] <= '9') ||
                 (s->atom_type != 0 && s->atom_type != JS_ATOM_TYPE_STRING)))
        return 3;

    JSShape *sh = o->shape;
    uint32_t c_slot = 0, c_idx = 0, c_h = 0;
    if (sh->prop_count != 0 && js_str_key_cache_probe(rt, o, s, &c_slot, &c_idx, &c_h)) {
        JSShapeProperty *prs = &get_shape_prop(sh)[c_slot];
        if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE |
                                  JS_PROP_ENUMERABLE | JS_PROP_LENGTH)) == JS_PROP_C_W_E)) {
            JSValue old_val = o->prop[c_slot].u.value;
            o->prop[c_slot].u.value = sp[-1];
            sp[-1] = JS_UNDEFINED;
            sp -= 1;
            state->pc = next_pc;
            state->sp = frame->saved_sp = sp;
            sf->cur_pc = next_pc;
            if (JS_VALUE_HAS_REF_COUNT(old_val)) {
                if (JS_REF_COUNT(JS_VALUE_GET_PTR(old_val)) > 1) {
                    --JS_REF_COUNT(JS_VALUE_GET_PTR(old_val));
                } else {
                    sf->cur_sp = sp;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                    js_frame_begin_c(state);
#endif
                    JS_FreeValue(ctx, old_val);
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                    js_frame_finish_c(state);
#endif
                }
            }
            if (!FRAME_CHECKPOINT(frame))
                sf->cur_sp = NULL;
            return 2;
        }
    }

    if (likely(sh->is_hashed && !sh->deleted_prop_count)) {
        bool may_num = false;
        JSAtom atom = js_find_existing_string_atom(rt, s, &may_num);
        if (likely(!may_num && atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom))) {
            JSShape *next_sh = find_hashed_shape_prop(rt, sh, atom, JS_PROP_C_W_E);
            if (likely(next_sh != NULL)) {
                uint32_t cap =
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                    qjs_inline_property_current(o)
                        ? qjs_inline_property_header(o)->property_capacity
                        :
#endif
                        (uint32_t)sh->prop_size;
                uint32_t added_slot = (uint32_t)sh->prop_count;
                if (unlikely(o->prop == NULL || (uint32_t)next_sh->prop_size > cap)) {
                    sf->cur_sp = sp;
                    sf->cur_pc = next_pc;
                    frame->saved_sp = sp;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                    js_frame_begin_c(state);
#endif
                    size_t need_bytes = sizeof(JSProperty) * (size_t)next_sh->prop_size;
                    JSProperty *new_prop =
#ifdef QJS_HYBRID_INLINE_PROPERTIES
                        qjs_inline_property_realloc(ctx, o, need_bytes);
#else
                        js_realloc(ctx, o->prop, need_bytes);
#endif
                    if (unlikely(!new_prop)) {
                        JSValue v_free = sp[-1];
                        sp[-1] = JS_UNDEFINED;
                        state->pc = next_pc;
                        state->sp = frame->saved_sp = sf->cur_sp = sp - 1;
                        JS_FreeValue(ctx, v_free);
                        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                        js_frame_finish_c(state);
#endif
                        return JS_FrameInterpSlow(state);
                    }
                    o->prop = new_prop;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
                    js_frame_finish_c(state);
#endif
                }
                o->prop[added_slot].u.value = sp[-1];
                o->shape = js_dup_shape(next_sh);
                js_free_shape(rt, sh);
                if (s->hash != 0) {
                    StrKeySlotCache *kc = js_str_key_cache_rt_ptr(rt);
                    if (likely(kc != NULL)) {
                        uint32_t kh = s->hash;
                        uint32_t kidx =
                            (uint32_t)((((uintptr_t)next_sh >> 5) ^ kh ^ (kh >> 8)) & 255u);
                        StrKeySlotCache *ke = &kc[kidx];
                        ke->rt_id = (uintptr_t)rt;
                        ke->shape_id = (uintptr_t)next_sh;
                        ke->hash = kh;
                        ke->atom = (uint32_t)atom;
                        ke->slot = added_slot;
                        ke->len = s->len;
                    }
                }
                sp[-1] = JS_UNDEFINED;
                sp -= 1;
                state->pc = next_pc;
                state->sp = frame->saved_sp = sp;
                sf->cur_pc = next_pc;
                if (!FRAME_CHECKPOINT(frame))
                    sf->cur_sp = NULL;
                return 2;
            }
        }
    }

    sf->cur_sp = sp;
    sf->cur_pc = next_pc;
    frame->saved_sp = sp;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
    JSAtom atom = JS_ValueToAtom(ctx, idx_val);
    if (unlikely(atom == JS_ATOM_NULL)) {
        JSValue v_free = sp[-1];
        sp[-1] = JS_UNDEFINED;
        sp -= 1;
        state->pc = next_pc;
        state->sp = frame->saved_sp = sf->cur_sp = sp;
        JS_FreeValue(ctx, v_free);
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
    int ret = JS_DefinePropertyValue(ctx, obj, atom, sp[-1], JS_PROP_C_W_E | JS_PROP_THROW);
    JS_FreeAtom(ctx, atom);
    sp[-1] = JS_UNDEFINED;
    sp -= 1;
    if (unlikely(ret < 0)) {
        state->pc = next_pc;
        state->sp = frame->saved_sp = sf->cur_sp = sp;
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
#ifdef QJS_HAS_DYN_TRANS_SHAPE_CACHE
    qjs_retain_dyn_trans_shape(ctx, o->shape);
#endif
    state->pc = next_pc;
    state->sp = frame->saved_sp = sp;
    sf->cur_pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        sf->cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_finish_c(state);
#endif
    return 2;
}

/* Fast OP_for_in_start: direct fast-resume C leaf avoiding interp_slow frame walks. */
QJS_FAST_SLOW_OP_ATTR int JS_FastForInStart(JSFrameRegisterState *state)
{
    uint8_t *next_pc = state->pc + 1;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_begin_c(state);
#endif
    int ret = js_for_in_start(ctx, sp);
    if (unlikely(ret != 0)) {
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
    state->pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_finish_c(state);
#endif
    return 2;
}

/* Fast OP_copy_data_properties ({ ...src }): direct fast-resume C leaf avoiding interp_slow. */
QJS_FAST_SLOW_OP_ATTR int JS_FastCopyDataProperties(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    uint8_t *next_pc = pc + 2;
    int mask = pc[1];
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_begin_c(state);
#endif
    int ret = JS_CopyDataProperties(ctx, sp[-1 - (mask & 3)], sp[-1 - ((mask >> 2) & 7)],
                                    sp[-1 - ((mask >> 5) & 7)], 0);
    if (unlikely(ret != 0)) {
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
    state->pc = next_pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_finish_c(state);
#endif
    return 2;
}

/* W4C: Fast OP_put_array_el on dense fast_array when overwritten element has rc == 1. */
QJS_FAST_SLOW_OP_ATTR int JS_FastPutArrayElRcFree(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    uint8_t *next_pc = pc + 1;
    JSValue *sp = state->sp;
    JSFrame *frame = state->frame;
    JSContext *ctx = frame->bytecode->realm;
    JSValue obj_val = sp[-3];
    JSValue key_val = sp[-2];
    JSValue val = sp[-1];

    if (unlikely(JS_VALUE_GET_TAG(obj_val) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(key_val) != JS_TAG_INT))
        return 3;
    JSObject *arr = JS_VALUE_GET_OBJ(obj_val);
    uint32_t idx = (uint32_t)JS_VALUE_GET_INT(key_val);
    if (unlikely(arr->class_id != JS_CLASS_ARRAY || !arr->fast_array || idx >= arr->u.array.count))
        return 3;

    JSValue *slot = &arr->u.array.u.values[idx];
    JSValue old_val = *slot;
    *slot = val;
    sp[-3] = JS_UNDEFINED;
    sp[-2] = JS_UNDEFINED;
    sp[-1] = JS_UNDEFINED;
    state->pc = next_pc;
    state->sp = sp - 3;
    frame->saved_sp = sp - 3;
    frame->sf.cur_sp = sp - 3;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_begin_c(state);
#endif
    if (JS_VALUE_HAS_REF_COUNT(old_val))
        JS_FreeValue(ctx, old_val);
    if (likely(JS_REF_COUNT(arr) > 1))
        --JS_REF_COUNT(arr);
    else
        JS_FreeValue(ctx, obj_val);
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
    js_frame_finish_c(state);
#endif
    return 2;
}

#if defined(QJS_CVM_FAST_NATIVE) && !defined(QJS_AARCH64_VM_INSTRUMENT) && !defined(_WIN32)
static no_inline JSValue qjs_linux_find_hof_dispatch(JSContext *ctx, JSValueConst this_val,
                                                     int argc, JSValueConst *argv, int mode,
                                                     void *scope, bool writable)
{
    JSFrameCallbackScope *call = (JSFrameCallbackScope *)scope;
    JSRuntime *rt = ctx->rt;
    JSFrameSharedAnchor **slot = js_frame_shared_slot();
    JSFrameSharedAnchor *host = *slot;
    JSFunctionBytecode *b = call->bytecode;
    unsigned kind = FRAME_KIND(b) & 7;
    if (likely(host && host == call->host && !host->kind && host->state->rt == rt &&
               host->state->used_bytes == host->state->committed_bytes &&
               kind == (writable ? 1u : 3u) && call->reserved == (writable ? 1u : 0u) &&
               !b->var_ref_count)) {
        unsigned window = (writable || b->arg_count > 3) ? b->arg_count : 0;
        if (!writable && likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_OBJECT)) {
            JSObject *ao = JS_VALUE_GET_OBJ(this_val);
            uint32_t len = ao->u.array.count;
            size_t bytes = call->frame_bytes;
            JSFrameRegisterState *state = &call->native_state;
            if (likely(qjs_json_is_dense_fast_array(ao) && len <= (uint32_t)INT32_MAX &&
                       !call->segment.next && !call->segment.used && !state->frame &&
                       !js_check_stack_overflow(rt, bytes + 4096))) {
                int is_index = (mode == ArrayFindIndex || mode == ArrayFindLastIndex);
                int is_last = (mode == ArrayFindLast || mode == ArrayFindLastIndex);
                if (len == 0)
                    return is_index ? js_int32(-1) : JS_UNDEFINED;
                JSFrame *frame = (JSFrame *)call->data;
                JSStackFrame *sf = &frame->sf;
                JSValue *args_base = (JSValue *)(call->data + FRAME_HEADER_BYTES);
                JSValue *vars = args_base + window;
                JSValue *stack0 = vars + b->var_count;
                uint8_t *pc0 = b->byte_code_buf;
                int var_count = b->var_count;
                JSValue obj = js_dup(this_val);
                JSValue val = JS_UNDEFINED;
                JSValue ret = is_index ? js_int32(-1) : JS_UNDEFINED;
                JSValueConst func = argv[0];
                JSValueConst this_arg = argc > 1 ? argv[1] : JS_UNDEFINED;
                JSValue local_args[3];
                JSValue *arg_ptr = window ? args_base : local_args;
                arg_ptr[2] = obj;
                sf->prev_frame = rt->current_stack_frame;
                sf->cur_func = call->callee;
                sf->arg_buf = arg_ptr;
                sf->var_buf = vars;
                sf->var_refs = NULL;
                sf->var_ref_count = 0;
                sf->arg_count = window ? window : 3u;
                sf->is_strict_mode = b->is_strict_mode;
                FRAME_CLEAR_STACK_AUX(sf);
                FRAME_ROOT(frame) = 1;
                frame->bytecode = b;
                frame->this_value = unsafe_unconst(this_arg);
                frame->segment = &call->segment;
                frame->frame_bytes = bytes;
                frame->owned_args = 0;
                state->shared_stack_limit = rt->stack_limit;
                state->native_stack_limit = rt->stack_limit ? rt->stack_limit - bytes : 0;
                call->barrier.prev = host;
                call->barrier.state = state;
                call->barrier.kind = 4;

                int64_t k = is_last ? (int64_t)len - 1 : 0;
                int64_t end = is_last ? -1 : (int64_t)len;
                int64_t dir = is_last ? -1 : 1;
                for (; k != end; k += dir) {
                    JSValue res;
                    if (unlikely(js_poll_interrupts(ctx)))
                        goto ro_exception;
                    if (likely(ao->fast_array && (uint64_t)k < ao->u.array.count)) {
                        val = js_dup(ao->u.array.u.values[k]);
                    } else {
                        val = JS_GetPropertyInt64(ctx, obj, k);
                        if (unlikely(JS_IsException(val)))
                            goto ro_exception;
                    }
                    arg_ptr[0] = val;
                    arg_ptr[1] = js_int32((int32_t)k);
                    if (likely(!call->segment.next && !call->segment.used && !state->frame &&
                               ctx->interrupt_counter > 1)) {
                        --ctx->interrupt_counter;
                        for (int vi = 0; vi < var_count; ++vi)
                            vars[vi] = JS_UNDEFINED;
                        sf->cur_pc = NULL;
                        sf->cur_sp = NULL;
                        FRAME_FLAGS(frame) = 0;
                        frame->saved_sp = NULL;
                        frame->pending = 0;
                        call->segment.used = bytes;
                        state->frame = frame;
                        state->segment = &call->segment;
                        state->pc = pc0;
                        state->sp = stack0;
                        state->used_bytes = bytes;
                        state->committed_bytes = bytes;
                        state->result = JS_UNDEFINED;
                        state->exception_pending = false;
                        state->arities = 0;
                        state->iterator_checkpoint_depth = 0;
                        js_frame_charge_stack(rt, bytes);
                        rt->current_stack_frame = sf;
                        *slot = &call->barrier;
                        qjs_linux_callback_run_vm(state);
                        if (unlikely(state->used_bytes != state->committed_bytes))
                            js_frame_charge_stack(rt, state->used_bytes - state->committed_bytes);
                        *slot = host;
                        res = state->result;
                    } else {
                        JSValueConst cargs[3] = {val, arg_ptr[1], obj};
                        res = JS_CallInternal(ctx, func, this_arg, JS_UNDEFINED, 3, cargs,
                                              JS_CALL_FLAG_COPY_ARGV);
                    }
                    if (unlikely(JS_IsException(res)))
                        goto ro_exception;
                    {
                        uint32_t rtag = JS_VALUE_GET_TAG(res);
                        int truthy = likely(rtag == JS_TAG_BOOL)
                                         ? JS_VALUE_GET_BOOL(res)
                                         : (rtag == JS_TAG_INT ? (JS_VALUE_GET_INT(res) != 0)
                                                               : JS_ToBoolFree(ctx, res));
                        if (unlikely(truthy)) {
                            if (is_index) {
                                ret = js_int32((int32_t)k);
                            } else {
                                ret = val;
                                val = JS_UNDEFINED;
                            }
                            break;
                        }
                    }
                    if (JS_VALUE_HAS_REF_COUNT(val)) {
                        if (likely(JS_REF_COUNT(JS_VALUE_GET_PTR(val)) > 1))
                            --JS_REF_COUNT(JS_VALUE_GET_PTR(val));
                        else
                            JS_FreeValue(ctx, val);
                    }
                    val = JS_UNDEFINED;
                }
                JS_FreeValue(ctx, val);
                JS_FreeValue(ctx, obj);
                return ret;
            ro_exception:
                JS_FreeValue(ctx, val);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        }
        QjsLinuxHofInvokeCtx hctx;
        hctx.call = call;
        hctx.slot = slot;
        hctx.b = b;
        hctx.frame = (JSFrame *)call->data;
        hctx.args_base = (JSValue *)(call->data + FRAME_HEADER_BYTES);
        hctx.vars = hctx.args_base + window;
        hctx.stack = hctx.vars + b->var_count;
        hctx.window = window;
        hctx.owned_args = writable ? b->arg_count : 0;
        return qjs_array_find_dense_loop(
            ctx, this_val, argc, argv, mode,
            writable ? qjs_linux_hof_invoke_rw : qjs_linux_hof_invoke_ro, &hctx);
    }
    return JS_UNINITIALIZED;
}

static no_inline JSValue qjs_linux_find_hof_ro(JSContext *ctx, JSValueConst this_val, int argc,
                                               JSValueConst *argv, int mode, void *scope)
{
    return qjs_linux_find_hof_dispatch(ctx, this_val, argc, argv, mode, scope, false);
}

static no_inline JSValue qjs_linux_find_hof_rw(JSContext *ctx, JSValueConst this_val, int argc,
                                               JSValueConst *argv, int mode, void *scope)
{
    return qjs_linux_find_hof_dispatch(ctx, this_val, argc, argv, mode, scope, true);
}

static no_inline JSValue qjs_array_find_prepared_fast(JSContext *ctx, JSValueConst this_val,
                                                      int argc, JSValueConst *argv, int mode)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(argc < 1 || JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(argv[0]) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *ao = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(!qjs_json_is_dense_fast_array(ao) || ao->u.array.count == 0))
        return JS_UNINITIALIZED;
    JSObject *fo = JS_VALUE_GET_OBJ(argv[0]);
    if (unlikely(fo->class_id != JS_CLASS_BYTECODE_FUNCTION))
        return JS_UNINITIALIZED;
    if (unlikely(js_linux_callback_bypass_mode() != 1 || !FRAME_SHARED_ACTIVE(rt) ||
                 FRAME_SHARED_MODE(rt) != 1 || FRAME_STATE(rt) != 1 ||
                 FRAME_INTERNAL_STATE(rt) != 1 || FRAME_REGISTER_STATE(rt) != 1
#ifdef ENABLE_DUMPS
                 || check_dump_flag(rt, JS_DUMP_BYTECODE_STEP)
#endif
                     ))
        return JS_UNINITIALIZED;
    JSFunctionBytecode *b = fo->u.func.function_bytecode;
    if (unlikely(!FRAME_KIND(b))) {
        if (!js_frame_target(argv[0]))
            return JS_UNINITIALIZED;
    }
    unsigned kind = FRAME_KIND(b) & 7;
    if (unlikely((kind != 3u && kind != 1u) || b->var_ref_count))
        return JS_UNINITIALIZED;
    bool writable = (kind == 1u);
    JSFrameSharedAnchor *host = *js_frame_shared_slot();
    if (unlikely(!host || host->kind || host->state->rt != rt ||
                 host->state->used_bytes != host->state->committed_bytes))
        return JS_UNINITIALIZED;
    unsigned window = (writable || b->arg_count > 3) ? b->arg_count : 0;
    size_t bytes = 128 + sizeof(JSValue) * (window + b->var_count + b->stack_size);
    if (unlikely(bytes > 2048 || js_check_stack_overflow(rt, sizeof(JSFrameCallbackScope) + 4096)))
        return JS_UNINITIALIZED;
    if (writable)
        return JS_FrameCallbackWriteScopeRun(ctx, this_val, argc, argv, mode, host, b, bytes, 3,
                                             qjs_linux_find_hof_rw);
    return JS_FrameCallbackScopeRun(ctx, this_val, argc, argv, mode, host, b, bytes, 3,
                                    qjs_linux_find_hof_ro);
}
#endif
#undef QJS_FAST_SLOW_OP_ATTR
