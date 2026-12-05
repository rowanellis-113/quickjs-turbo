/* Shared fast path for OP_for_of_next when iterating native C iterator_next or
 * admitted bytecode .next() objects. */
extern int JS_FrameVarargsSlow(JSFrameRegisterState *state);

static inline int js_fast_bytecode_for_of_next_impl(JSFrameRegisterState *state, JSFrame *frame,
                                                    JSContext *ctx, uint8_t *pc, JSValue *sp,
                                                    int offset, JSObject *method)
{
    JSRuntime *rt = ctx->rt;
    JSFunctionBytecode *tb = method->u.func.function_bytecode;
    if (likely(tb->func_kind == JS_FUNC_NORMAL && tb->realm == ctx &&
               !tb->is_derived_class_constructor && FRAME_SUPPORTED(tb) &&
               ctx->interrupt_counter > 2 && !rt->dump_flags && js_frame_shared_enabled(rt) &&
               !(FRAME_SHARED_BITS(rt) & 8) && FRAME_STATE(rt) == 1 &&
               FRAME_REGISTER_STATE(rt) == 1 && rt->current_stack_frame == &frame->sf &&
               !js_check_stack_overflow(rt, 4096))) {
        JSFrameSegment *segment = state->segment;
        JSFrameSharedAnchor anchor, **slot = js_frame_shared_slot();
        unsigned char active;
        uint8_t *npc = pc + 2;
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = npc;
        js_frame_begin_c(state);
        state->pc = npc;
        state->sp = sp;
        anchor.prev = *slot;
        anchor.state = state;
        anchor.kind = 0;
        active = FRAME_SHARED_ACTIVE(rt);
        FRAME_SHARED_BITS(rt) |= 4;
        *slot = &anchor;
        JSValue res = js_frame_run_shared(ctx, sp[offset + 1], sp[offset], 0, NULL, 0, tb, &anchor);
        *slot = anchor.prev;
        FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
        if (unlikely(JS_IsException(res))) {
            JSValue old_it = sp[offset];
            sp[offset] = JS_UNDEFINED;
            JS_FreeValue(ctx, old_it);
            state->pc = npc;
            state->sp = sp;
            frame->saved_sp = sp;
            frame->sf.cur_pc = npc;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameVarargsSlow(state);
        }
        if (unlikely(!JS_IsObject(res))) {
            JS_FreeValue(ctx, res);
            JSValue old_it = sp[offset];
            sp[offset] = JS_UNDEFINED;
            JS_FreeValue(ctx, old_it);
            JS_ThrowTypeError(ctx, "iterator must return an object");
            state->pc = npc;
            state->sp = sp;
            frame->saved_sp = sp;
            frame->sf.cur_pc = npc;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameVarargsSlow(state);
        }
        JSObject *ro = JS_VALUE_GET_OBJ(res);
        int done = -1;
        if (likely(ro->class_id == JS_CLASS_OBJECT && !ro->is_exotic)) {
            JSProperty *dp = NULL;
            JSShapeProperty *dsp = find_own_property(&dp, ro, JS_ATOM_done);
            if (likely(dsp && !(dsp->flags & JS_PROP_TMASK))) {
                JSValue dv = dp->u.value;
                int dtag = JS_VALUE_GET_TAG(dv);
                if (likely(dtag == JS_TAG_BOOL))
                    done = JS_VALUE_GET_BOOL(dv);
                else if (dtag == JS_TAG_INT)
                    done = JS_VALUE_GET_INT(dv) != 0;
                else if (dtag == JS_TAG_UNDEFINED || dtag == JS_TAG_NULL)
                    done = 0;
                else
                    done = JS_ToBool(ctx, dv);
            }
        }
        if (unlikely(done < 0)) {
            JSValue dv = JS_GetProperty(ctx, res, JS_ATOM_done);
            if (unlikely(JS_IsException(dv))) {
                JS_FreeValue(ctx, res);
                JSValue old_it = sp[offset];
                sp[offset] = JS_UNDEFINED;
                JS_FreeValue(ctx, old_it);
                state->pc = npc;
                state->sp = sp;
                frame->saved_sp = sp;
                frame->sf.cur_pc = npc;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameVarargsSlow(state);
            }
            done = JS_ToBoolFree(ctx, dv);
        }
        JSValue val = JS_UNDEFINED;
        if (!done) {
            bool got_val = false;
            if (likely(ro->class_id == JS_CLASS_OBJECT && !ro->is_exotic)) {
                JSProperty *vp = NULL;
                JSShapeProperty *vsp = find_own_property(&vp, ro, JS_ATOM_value);
                if (likely(vsp && !(vsp->flags & JS_PROP_TMASK))) {
                    if (likely(JS_REF_COUNT(ro) == 1)) {
                        val = vp->u.value;
                        vp->u.value = JS_UNDEFINED;
                    } else {
                        val = js_dup(vp->u.value);
                    }
                    got_val = true;
                }
            }
            if (unlikely(!got_val)) {
                val = JS_GetProperty(ctx, res, JS_ATOM_value);
                if (unlikely(JS_IsException(val))) {
                    JS_FreeValue(ctx, res);
                    JSValue old_it = sp[offset];
                    sp[offset] = JS_UNDEFINED;
                    JS_FreeValue(ctx, old_it);
                    state->pc = npc;
                    state->sp = sp;
                    frame->saved_sp = sp;
                    frame->sf.cur_pc = npc;
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameVarargsSlow(state);
                }
            }
            JS_FreeValue(ctx, res);
        } else {
            JS_FreeValue(ctx, res);
            JSValue old_it = sp[offset];
            sp[offset] = JS_UNDEFINED;
            JS_FreeValue(ctx, old_it);
        }
        sp[0] = val;
        sp[1] = js_bool(done);
        sp += 2;
        if (unlikely(state->frame != frame || state->segment != segment)) {
            state->pc = npc;
            state->sp = sp;
            frame->saved_sp = sp;
            frame->sf.cur_pc = npc;
            if (state->frame && !FRAME_CHECKPOINT(state->frame))
                state->frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 0;
        }
        if (npc[0] == OP_if_false8 && ctx->interrupt_counter > 1) {
            sp -= 1;
            ctx->interrupt_counter--;
            npc = !done ? (npc + 1 + (int8_t)npc[1]) : (npc + 2);
        } else if (npc[0] == OP_if_true8 && ctx->interrupt_counter > 1) {
            sp -= 1;
            ctx->interrupt_counter--;
            npc = done ? (npc + 1 + (int8_t)npc[1]) : (npc + 2);
        } else if (npc[0] == OP_drop) {
            sp -= 1;
            npc += 1;
        }
        state->pc = npc;
        state->sp = sp;
        frame->saved_sp = sp;
        frame->sf.cur_pc = npc;
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }
    return 3;
}

static inline int js_fast_cfunc_for_of_next_impl(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSFrameSegment *segment = state->segment;
    JSContext *ctx = frame->bytecode->realm;
    JSRuntime *rt = ctx->rt;
    size_t used = state->used_bytes;
    uint8_t *pc = state->pc;
    JSValue *sp = state->sp;
    int offset = -3 - (int)pc[1];
    if (JS_VALUE_GET_TAG(sp[offset]) == JS_TAG_OBJECT &&
        JS_VALUE_GET_TAG(sp[offset + 1]) == JS_TAG_OBJECT) {
        JSObject *method = JS_VALUE_GET_OBJ(sp[offset + 1]);
        if (method->class_id == JS_CLASS_BYTECODE_FUNCTION)
            return js_fast_bytecode_for_of_next_impl(state, frame, ctx, pc, sp, offset, method);
    }
    JSFrameSharedAnchor anchor, **slot = NULL;
    unsigned char active = 0;
    int shared_pushed = 0;

    js_frame_begin_c(state);
    js_frame_finish_c(state);
    if (js_frame_shared_enabled(rt) && state->rt == rt && state->frame == frame &&
        state->segment == segment && state->used_bytes == used &&
        rt->current_stack_frame == &frame->sf) {
        unsigned char control =
            atomic_load_explicit(&js_frame_slow_host_control, memory_order_relaxed);
        if (unlikely(!control)) {
            unsigned char expected = 0;
            control = getenv("QJS_DISABLE_SLOW_HOST_SHARE") ? 2 : 1;
            if (!atomic_compare_exchange_strong_explicit(&js_frame_slow_host_control, &expected,
                                                         control, memory_order_relaxed,
                                                         memory_order_relaxed))
                control = expected;
        }
        if (control == 1) {
            state->pc = pc;
            state->sp = sp;
            js_frame_finish_c(state);
            slot = js_frame_shared_slot();
            anchor.prev = *slot;
            anchor.state = state;
            anchor.kind = 0;
            active = FRAME_SHARED_ACTIVE(rt);
            FRAME_SHARED_BITS(rt) |= 4;
            *slot = &anchor;
            shared_pushed = 1;
        }
    }

    js_frame_begin_c(state);
    pc += 2;
    frame->sf.cur_pc = pc;
    frame->saved_sp = sp;
    int rc = js_for_of_next(ctx, sp, offset);
    if (shared_pushed) {
        *slot = anchor.prev;
        FRAME_SHARED_BITS(rt) = (FRAME_SHARED_BITS(rt) & ~4) | active;
    }
    if (unlikely(rc < 0)) {
        state->pc = pc;
        state->sp = sp;
        frame->saved_sp = sp;
        frame->sf.cur_pc = pc;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameVarargsSlow(state);
    }
    sp += 2;
    if (unlikely(state->frame != frame || state->segment != segment)) {
        state->pc = pc;
        state->sp = sp;
        frame->saved_sp = sp;
        frame->sf.cur_pc = pc;
        if (state->frame && !FRAME_CHECKPOINT(state->frame))
            state->frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 0;
    }
    if (pc[0] == OP_if_false8 && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_BOOL &&
        ctx->interrupt_counter > 1) {
        int done = JS_VALUE_GET_BOOL(sp[-1]);
        sp -= 1;
        ctx->interrupt_counter--;
        if (!done)
            pc = pc + 1 + (int8_t)pc[1];
        else
            pc += 2;
    } else if (pc[0] == OP_if_true8 && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_BOOL &&
               ctx->interrupt_counter > 1) {
        int done = JS_VALUE_GET_BOOL(sp[-1]);
        sp -= 1;
        ctx->interrupt_counter--;
        if (done)
            pc = pc + 1 + (int8_t)pc[1];
        else
            pc += 2;
    } else if (pc[0] == OP_drop) {
        sp -= 1;
        pc += 1;
    }
    state->pc = pc;
    state->sp = sp;
    frame->saved_sp = sp;
    frame->sf.cur_pc = pc;
    if (!FRAME_CHECKPOINT(frame))
        frame->sf.cur_sp = NULL;
    js_frame_finish_c(state);
    return 2;
}

#ifdef QJS_EMIT_FAST_FOR_OF_NEXT_SYMBOL
__attribute__((visibility("hidden"), section(".text.qjs_frame"),
               noipa)) int JS_FastCfuncForOfNext(JSFrameRegisterState *state)
{
    return js_fast_cfunc_for_of_next_impl(state);
}
#endif
