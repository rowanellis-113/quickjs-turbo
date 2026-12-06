/* The NULL_PROTO opcode produces one new owning value. On the non-observing
 * warm arena fast path no GC/reentry/failure can occur, so return 2 resumes
 * the register VM directly without TLS scope setup or interp_reload. */
static QJS_LINUX_NULL_CODE int js_linux_null_proto_body(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSStackFrame *sf = &frame->sf;
    JSContext *ctx = frame->bytecode->realm;
    JSValue *sp = state->sp, result;
    uint8_t *pc = state->pc;
    if (*pc != OP_special_object || pc[1] != OP_SPECIAL_OBJECT_NULL_PROTO)
        return JS_FrameInterpSlow(state);
    js_frame_begin_c(state);
    state->pc = pc + 2;
    sf->cur_pc = pc + 2;
    state->sp = frame->saved_sp = sf->cur_sp = sp;
    result = JS_LinuxNewNullObject(ctx, JS_NULL, JS_CLASS_OBJECT);
    *sp++ = result;
    state->sp = frame->saved_sp = sp;
    js_frame_finish_c(state);
    if (unlikely(JS_IsException(result))) {
        state->exception_pending = true;
        return JS_FrameInterpSlow(state);
    }
#ifdef QJS_LINUX_NULL_ARENA_FAST
    return 2;
#else
    return 0;
#endif
}

#ifdef QJS_LINUX_NULL_ARENA_FAST
static QJS_LINUX_NULL_CODE int js_linux_null_proto_slow(JSFrameRegisterState *state);

QJS_LINUX_NULL_CODE int JS_FrameLinuxNullProtoStep(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    if (likely(*pc == OP_special_object && pc[1] == OP_SPECIAL_OBJECT_NULL_PROTO)) {
        JSFrame *frame = state->frame;
        JSContext *ctx = frame->bytecode->realm;
        JSValue result = frame_null_try_arena(ctx);
        if (likely(!JS_IsUninitialized(result))) {
            JSValue *sp = state->sp;
            *sp++ = result;
            state->pc = pc + 2;
            state->sp = frame->saved_sp = sp;
            return 2;
        }
    }
    return js_linux_null_proto_slow(state);
}
#endif
