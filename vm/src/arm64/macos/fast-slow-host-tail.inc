/* macOS ARM64 fast-slow step and cached-TLS host entry wrappers. MIT. */
#include "macos-arm64-tls-ic.h"

ARM_C_ENTRY int JS_MacosArm64FastSlowStep(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    if (unlikely(state->exception_pending || !frame))
        return JS_FrameInterpSlow(state);
    uint8_t *pc = state->pc;
    uint8_t op = *pc;
    JSValue *sp = state->sp;
    if (op == OP_to_object) {
        if (likely(JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT)) {
            state->pc = pc + 1;
            return 0;
        }
        return JS_FrameInterpSlow(state);
    }
    JSStackFrame *sf = &frame->sf;
    JSContext *ctx = frame->bytecode->realm;
    if (op == OP_define_array_el) {
        JSValue obj = sp[-3];
        JSValue idx_val = sp[-2];
        if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(idx_val) == JS_TAG_INT)) {
            JSObject *arr = JS_VALUE_GET_OBJ(obj);
            int32_t idx = JS_VALUE_GET_INT(idx_val);
            if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array && arr->extensible &&
                       idx >= 0)) {
                js_frame_begin_c(state);
                sf->cur_pc = pc + 1;
                frame->saved_sp = sp;
                int ret = JS_DefinePropertyValueUint32(ctx, obj, (uint32_t)idx, sp[-1],
                                                       JS_PROP_C_W_E | JS_PROP_THROW);
                sp -= 1;
                if (unlikely(ret < 0)) {
                    state->pc = pc + 1;
                    state->sp = frame->saved_sp = sp;
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                state->pc = pc + 1;
                state->sp = frame->saved_sp = sp;
                sf->cur_pc = pc + 1;
                js_frame_finish_c(state);
                return 0;
            }
        }
        return JS_FrameInterpSlow(state);
    }
    if (op == OP_get_array_el) {
        JSValue obj = sp[-2];
        JSValue key = sp[-1];
        if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(key) == JS_TAG_STRING)) {
            JSObject *arr = JS_VALUE_GET_OBJ(obj);
            JSString *s = JS_VALUE_GET_STRING(key);
            if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array && !s->is_wide_char)) {
                uint32_t len = s->len;
                if (likely(len >= 1u && len <= 9u)) {
                    const uint8_t *p = str8(s);
                    uint32_t c0 = (uint32_t)(p[0] - '0');
                    if (likely(c0 <= 9u && (len == 1u || c0 != 0u))) {
                        uint32_t idx = c0;
                        bool ok = true;
                        for (uint32_t k = 1u; k < len; k++) {
                            uint32_t d = (uint32_t)(p[k] - '0');
                            if (unlikely(d > 9u)) {
                                ok = false;
                                break;
                            }
                            idx = idx * 10u + d;
                        }
                        if (likely(ok && idx < arr->u.array.count)) {
                            JSValue val = js_dup(arr->u.array.u.values[idx]);
                            js_frame_begin_c(state);
                            JS_FreeValue(ctx, key);
                            JS_FreeValue(ctx, obj);
                            sp[-2] = val;
                            sp -= 1;
                            state->pc = pc + 1;
                            state->sp = frame->saved_sp = sp;
                            sf->cur_pc = pc + 1;
                            js_frame_finish_c(state);
                            return 0;
                        }
                    }
                }
            }
        }
        return JS_FrameInterpSlow(state);
    }
    return JS_FrameInterpSlow(state);
}

ARM_C_ENTRY JSValue JS_FrameMacosArm64HostDirectValue(JSFrameRegisterState *state, JSValue *argv,
                                                      int argc, bool method, void *tls_base)
{
    return js_arm_c_invoke_inl(
        state, argv, argc, method, false,
        QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_SHARED_TOP, JSFrameSharedAnchor *));
}

ARM_C_ENTRY JSValue JS_FrameMacosArm64HostValue(JSFrameRegisterState *state, JSValue *argv,
                                                int argc, bool method, void *tls_base)
{
    return js_arm_c_invoke_inl(
        state, argv, argc, method, true,
        QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_SHARED_TOP, JSFrameSharedAnchor *));
}
