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
    if (unlikely(arr->class_id != JS_CLASS_ARRAY ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])))
        return 3;
    arr_proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    if (unlikely(arr->shape->proto != arr_proto))
        return 3;
    if (unlikely(arr->shape->prop_count > 1 &&
                 find_own_property(&pr, arr, JS_ATOM_Symbol_iterator)))
        return 3;
    prs = find_own_property(&pr, arr_proto, JS_ATOM_Symbol_iterator);
    if (unlikely(!prs || (prs->flags & JS_PROP_TMASK) ||
                 JS_VALUE_GET_TAG(pr->u.value) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_OBJ(pr->u.value) != JS_VALUE_GET_OBJ(ctx->array_proto_values)))
        return 3;
    iter_proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
    prs = find_own_property(&pr, iter_proto, JS_ATOM_next);
    if (unlikely(!prs || (prs->flags & JS_PROP_TMASK) ||
                 JS_VALUE_GET_TAG(pr->u.value) != JS_TAG_OBJECT))
        return 3;
    next_fn = pr->u.value;
    next_obj = JS_VALUE_GET_OBJ(next_fn);
    if (unlikely(next_obj->class_id != JS_CLASS_C_FUNCTION ||
                 next_obj->u.cfunc.cproto != JS_CFUNC_iterator_next ||
                 next_obj->u.cfunc.c_function.iterator_next != js_array_iterator_next))
        return 3;

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 1;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
    js_frame_begin_c(state);
#endif
    enum_obj = JS_NewObjectClass(ctx, JS_CLASS_ARRAY_ITERATOR);
    if (unlikely(JS_IsException(enum_obj))) {
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        state->pc = pc + 1;
        state->sp = sp;
        state->exception_pending = true;
        return JS_FrameInterpSlow(state);
    }
    it = js_malloc(ctx, sizeof(*it));
    if (unlikely(!it)) {
        JS_FreeValue(ctx, enum_obj);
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

    if (argc == 0 && pc + 3 < end) {
        if (pc[3] == OP_push_0 && pc + 4 < end && pc[4] == OP_for_of_next) {
            is_rest_destr = true;
        } else if (pc[3] == OP_push_0 || pc[3] == OP_append) {
            return 3;
        }
    }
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
        bool may_num = false;
        if (unlikely(s->is_wide_char))
            return 3;
        atom = js_find_existing_string_atom(ctx->rt, s, &may_num);
        if (unlikely(may_num))
            return 3;
        if (atom == JS_ATOM_NULL) {
            for (JSObject *cur = p; cur; cur = cur->shape->proto) {
                if (unlikely(cur->is_exotic))
                    return 3;
            }
            ret = 0;
        } else {
            ret = qjs_fast_op_has_own_or_proto(p, atom);
            if (unlikely(ret < 0))
                return 3;
        }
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
    fn = js_closure(ctx, js_dup(b->cpool[idx]), cur_func->u.func.var_refs, &frame->sf);
    if (unlikely(JS_IsException(fn))) {
        state->pc = next_pc;
        state->sp = sp;
        state->exception_pending = true;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY) || defined(_WIN32)
        js_frame_finish_c(state);
#endif
        return JS_FrameInterpSlow(state);
    }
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
                if (likely(way->shape == sh && way->kind == JS_IC_TRANSITION &&
                           rt->property_ic_epoch && way->epoch == rt->property_ic_epoch &&
                           p->class_id == JS_CLASS_OBJECT && p->extensible && !p->is_exotic &&
                           !p->is_prototype && p->prop != NULL &&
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
    int ret = js_property_ic_define(ctx, frame->bytecode, pc, sp[-2], atom, val);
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
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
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
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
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
                    if (likely(obj->prop != NULL && (uint32_t)next_sh->prop_size <= cap)) {
                        obj->prop[sh->prop_count].u.value = val;
                        obj->shape = js_dup_shape(next_sh);
                        js_free_shape(rt, sh);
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
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                        js_frame_begin_c(state);
#endif
                        JS_FreeValue(ctx, key_val);
                        if (!FRAME_CHECKPOINT(frame))
                            frame->sf.cur_sp = NULL;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
                        js_frame_finish_c(state);
#endif
                        return 2;
                    }
                }
            }
        }
    }

    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = next_pc;
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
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
#if defined(QJS_INTERP_FRAME_INTERNAL_ENTRY)
            js_frame_finish_c(state);
#endif
            return JS_FrameInterpSlow(state);
        }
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
#undef QJS_FAST_SLOW_OP_ATTR
