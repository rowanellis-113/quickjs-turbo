/* Linux policy and typed boundaries for the shared string algorithms. */
#define LINUX_STRING_CODE __attribute__((section(".text.qjs_strings"), noipa))
int JS_FrameStringIndexStep(JSFrameRegisterState *state);
__attribute__((visibility("hidden"),
               section(".bss.qjs_strings"))) _Atomic unsigned char qjs_linux_string_add_mode;
static _Atomic unsigned char qjs_linux_string_local_add_mode
    __attribute__((section(".bss.qjs_strings")));

static inline unsigned char linux_string_policy(_Atomic unsigned char *control, const char *name)
{
    unsigned char value = atomic_load_explicit(control, memory_order_relaxed);
    if (unlikely(!value)) {
        value = getenv(name) ? 2 : 1;
        atomic_store_explicit(control, value, memory_order_relaxed);
    }
    return value;
}

_Static_assert(ATOMIC_CHAR_LOCK_FREE == 2 && sizeof(JSValue) == 16 &&
                   offsetof(JSFrame, bytecode) == 80,
               "Linux native string lane uses the audited VM/value protocol");

static inline JSString *linux_try_grow_string(JSRuntime *rt, JSString *p, size_t new_alloc_size)
{
    JSString *grown;
#ifdef ENABLE_DUMPS
    list_del(&p->link);
#endif
    grown = (JSString *)js_realloc_rt(rt, p, new_alloc_size);
    if (grown) {
#ifdef ENABLE_DUMPS
        list_add_tail(&grown->link, &rt->string_list);
#endif
        return grown;
    }
#ifdef ENABLE_DUMPS
    list_add_tail(&p->link, &rt->string_list);
#endif
    return NULL;
}

LINUX_STRING_CODE JSValue JS_FrameLinuxSharedConcatSelect(JSContext *ctx, JSValue left,
                                                          JSValue right)
{
    int ltag = JS_VALUE_GET_TAG(left), rtag = JS_VALUE_GET_TAG(right);
    if (ltag == JS_TAG_STRING && rtag == JS_TAG_STRING) {
        JSString *a = JS_VALUE_GET_STRING(left), *b = JS_VALUE_GET_STRING(right);
        if (unlikely(a->len == 0)) {
            if (likely(JS_REF_COUNT(a) > 1))
                --JS_REF_COUNT(a);
            else
                JS_FreeValue(ctx, left);
            return right;
        }
        if (unlikely(b->len == 0)) {
            if (likely(JS_REF_COUNT(b) > 1))
                --JS_REF_COUNT(b);
            else
                JS_FreeValue(ctx, right);
            return left;
        }
        if (likely(!a->is_wide_char && !b->is_wide_char && a->len <= JS_STRING_ROPE_SHORT_LEN &&
                   b->len <= JS_STRING_ROPE_SHORT_LEN)) {
            size_t nlen = (size_t)a->len + (size_t)b->len;
            if (JS_REF_COUNT(a) == 1 && !a->atom_type && a->kind == JS_STRING_KIND_NORMAL) {
                size_t need = sizeof(*a) + nlen + 1u;
                bool can_append = js_malloc_usable_size(ctx, a) >= need;
                if (!can_append && a->len >= 24u && ctx->rt->fast_pool_ok &&
                    !ctx->rt->malloc_state.malloc_limit && need <= 256u) {
#if defined(__APPLE__) && defined(__aarch64__)
                    /* A flat binary concat can become a retained property value.
                     * Let the allocator round its size instead of reserving another append. */
                    size_t grow_bytes = need;
#else
                    size_t grow_bytes = need <= 128u ? 128u : 256u;
#endif
                    JSString *grown = linux_try_grow_string(ctx->rt, a, grow_bytes);
                    if (grown) {
                        a = grown;
                        left = JS_MKPTR(JS_TAG_STRING, a);
                        can_append = true;
                    }
                }
                if (can_append) {
                    if (unlikely(a->hash))
                        a->hash = 0;
                    memcpy(str8(a) + a->len, str8(b), b->len);
                    a->len = (uint32_t)nlen;
                    str8(a)[nlen] = '\0';
                    if (likely(JS_REF_COUNT(b) > 1))
                        --JS_REF_COUNT(b);
                    else
                        JS_FreeValue(ctx, right);
                    return left;
                }
            }
            JSString *out = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!out)) {
                JS_FreeValue(ctx, left);
                JS_FreeValue(ctx, right);
                return JS_EXCEPTION;
            }
            uint8_t *dst = str8(out);
            memcpy(dst, str8(a), a->len);
            memcpy(dst + a->len, str8(b), b->len);
            dst[nlen] = '\0';
            if (likely(JS_REF_COUNT(a) > 1))
                --JS_REF_COUNT(a);
            else
                JS_FreeValue(ctx, left);
            if (likely(JS_REF_COUNT(b) > 1))
                --JS_REF_COUNT(b);
            else
                JS_FreeValue(ctx, right);
            return JS_MKPTR(JS_TAG_STRING, out);
        }
        if (a->len > JS_STRING_ROPE_SHORT_LEN && a->len <= JS_STRING_ROPE_SHORT2_LEN &&
            JS_REF_COUNT(a) > 1 && b->len && b->len <= JS_STRING_ROPE_SHORT_LEN)
            return JS_FrameSharedConcatRope(ctx, left, right);
    } else if (ltag == JS_TAG_STRING && rtag == JS_TAG_INT) {
        JSString *a = JS_VALUE_GET_STRING(left);
        if (unlikely(a->len == 0)) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
            JSValue res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(right));
#else
            char buf[16];
            int len = (int)i32toa(buf, JS_VALUE_GET_INT(right));
            JSValue res = js_new_string8_len(ctx, buf, len);
#endif
            if (likely(JS_REF_COUNT(a) > 1))
                --JS_REF_COUNT(a);
            else
                JS_FreeValue(ctx, left);
            return res;
        }
        if (likely(!a->is_wide_char && a->len <= JS_STRING_ROPE_SHORT2_LEN)) {
            char ibuf[16];
            size_t ilen = i32toa(ibuf, JS_VALUE_GET_INT(right));
            size_t nlen = (size_t)a->len + ilen;
            if (JS_REF_COUNT(a) == 1 && !a->atom_type && a->kind == JS_STRING_KIND_NORMAL) {
                size_t need = sizeof(*a) + nlen + 1u;
                bool can_append = js_malloc_usable_size(ctx, a) >= need;
                if (!can_append && a->len >= 24u && ctx->rt->fast_pool_ok &&
                    !ctx->rt->malloc_state.malloc_limit && need <= 256u) {
                    size_t grow_bytes = need <= 128u ? 128u : 256u;
                    JSString *grown = linux_try_grow_string(ctx->rt, a, grow_bytes);
                    if (grown) {
                        a = grown;
                        left = JS_MKPTR(JS_TAG_STRING, a);
                        can_append = true;
                    }
                }
                if (can_append) {
                    if (unlikely(a->hash))
                        a->hash = 0;
                    memcpy(str8(a) + a->len, ibuf, ilen);
                    a->len = (uint32_t)nlen;
                    str8(a)[nlen] = '\0';
                    return left;
                }
            }
            JSString *out = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!out)) {
                JS_FreeValue(ctx, left);
                return JS_EXCEPTION;
            }
            uint8_t *dst = str8(out);
            memcpy(dst, str8(a), a->len);
            memcpy(dst + a->len, ibuf, ilen);
            dst[nlen] = '\0';
            if (likely(JS_REF_COUNT(a) > 1))
                --JS_REF_COUNT(a);
            else
                JS_FreeValue(ctx, left);
            return JS_MKPTR(JS_TAG_STRING, out);
        }
    } else if (ltag == JS_TAG_STRING_ROPE && (rtag == JS_TAG_STRING || rtag == JS_TAG_INT)) {
        JSStringRope *rope = JS_VALUE_GET_STRING_ROPE(left);
        if (rtag == JS_TAG_STRING && JS_VALUE_GET_STRING(right)->len == 0) {
            JSString *b = JS_VALUE_GET_STRING(right);
            if (likely(JS_REF_COUNT(b) > 1))
                --JS_REF_COUNT(b);
            else
                JS_FreeValue(ctx, right);
            return left;
        }
        if (JS_REF_COUNT(rope) == 1 && JS_VALUE_GET_TAG(rope->right) == JS_TAG_STRING) {
            JSString *tail = JS_VALUE_GET_STRING(rope->right);
            if (JS_REF_COUNT(tail) == 1 && !tail->atom_type &&
                tail->kind == JS_STRING_KIND_NORMAL && !tail->is_wide_char) {
                char ibuf[16];
                const uint8_t *src_p = NULL;
                uint32_t added = 0;
                if (rtag == JS_TAG_INT) {
                    added = (uint32_t)i32toa(ibuf, JS_VALUE_GET_INT(right));
                    src_p = (const uint8_t *)ibuf;
                } else {
                    JSString *part = JS_VALUE_GET_STRING(right);
                    if (!part->is_wide_char && part->len <= JS_STRING_ROPE_SHORT_LEN) {
                        added = part->len;
                        src_p = str8(part);
                    }
                }
                if (src_p && rope->len <= JS_STRING_LEN_MAX - added) {
                    size_t nlen = (size_t)tail->len + added;
                    size_t need = sizeof(*tail) + nlen + 1u;
                    bool can_append = js_malloc_usable_size(ctx, tail) >= need;
                    if (!can_append && ctx->rt->fast_pool_ok &&
                        !ctx->rt->malloc_state.malloc_limit && need <= 256u) {
                        size_t grow_bytes = need <= 128u ? 128u : 256u;
                        JSString *grown = linux_try_grow_string(ctx->rt, tail, grow_bytes);
                        if (grown) {
                            tail = grown;
                            rope->right = JS_MKPTR(JS_TAG_STRING, tail);
                            can_append = true;
                        }
                    }
                    if (can_append) {
                        if (unlikely(tail->hash))
                            tail->hash = 0;
                        memcpy(str8(tail) + tail->len, src_p, added);
                        tail->len = (uint32_t)nlen;
                        str8(tail)[nlen] = '\0';
                        rope->len += added;
                        if (rtag == JS_TAG_STRING) {
                            JSString *part = JS_VALUE_GET_STRING(right);
                            if (likely(JS_REF_COUNT(part) > 1))
                                --JS_REF_COUNT(part);
                            else
                                JS_FreeValue(ctx, right);
                        }
                        return left;
                    }
                }
            }
        }
    } else if (ltag == JS_TAG_STRING && JS_VALUE_GET_STRING(left)->len == 0 &&
               rtag == JS_TAG_STRING_ROPE) {
        JSString *a = JS_VALUE_GET_STRING(left);
        if (likely(JS_REF_COUNT(a) > 1))
            --JS_REF_COUNT(a);
        else
            JS_FreeValue(ctx, left);
        return right;
    } else {
        JSValue empty_val, num_val;
        int ntag;
        if (ltag == JS_TAG_STRING && JS_VALUE_GET_STRING(left)->len == 0 &&
            (rtag == JS_TAG_INT || JS_TAG_IS_FLOAT64(rtag))) {
            empty_val = left;
            num_val = right;
            ntag = rtag;
        } else if (rtag == JS_TAG_STRING && JS_VALUE_GET_STRING(right)->len == 0 &&
                   (ltag == JS_TAG_INT || JS_TAG_IS_FLOAT64(ltag))) {
            empty_val = right;
            num_val = left;
            ntag = ltag;
        } else {
            return JS_ConcatString(ctx, left, right);
        }
        JSString *pe = JS_VALUE_GET_STRING(empty_val);
        JSValue res;
        if (ntag == JS_TAG_INT) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
            res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(num_val));
#else
            char buf[16];
            int len = (int)i32toa(buf, JS_VALUE_GET_INT(num_val));
            res = js_new_string8_len(ctx, buf, len);
#endif
        } else {
            res = js_dtoa2(ctx, JS_VALUE_GET_FLOAT64(num_val), 10, 0, JS_DTOA_FORMAT_FREE);
        }
        if (likely(JS_REF_COUNT(pe) > 1))
            --JS_REF_COUNT(pe);
        else
            JS_FreeValue(ctx, empty_val);
        return res;
    }
    return JS_ConcatString(ctx, left, right);
}

LINUX_STRING_CODE int JS_FrameLinuxStringConcat(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    JSValue *sp = state->sp;
    JSContext *ctx = frame->bytecode->realm;
    JSValue result;
    /* Operands have already passed the primitive/string guard. The original
     * consuming helper still owns conversion, Symbol exceptions and OOM. */
    frame->sf.cur_pc = state->pc + 1;
    js_frame_begin_c(state);
    result = JS_FrameLinuxSharedConcatSelect(ctx, sp[-2], sp[-1]);
    state->pc++;
    if (JS_IsException(result)) {
        sp[-2] = JS_UNDEFINED;
        sp[-1] = JS_UNDEFINED;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameInterpSlow(state);
    }
    sp[-2] = result;
    state->sp = sp - 1;
    js_frame_finish_c(state);
    return 0;
}

LINUX_STRING_CODE int JS_FrameLinuxStringAdd(JSFrameRegisterState *state)
{
    JSValue *sp = state->sp;
    int left = JS_VALUE_GET_TAG(sp[-2]), right = JS_VALUE_GET_TAG(sp[-1]);
    if ((!tag_is_string(left) && !tag_is_string(right)) || left == JS_TAG_OBJECT ||
        right == JS_TAG_OBJECT ||
        linux_string_policy(&qjs_linux_string_add_mode, "QJS_DISABLE_NATIVE_ADD_BOUNDARY") != 1)
        return JS_FrameInterpBig_add(state);
    if (left == JS_TAG_STRING_ROPE && right == JS_TAG_STRING &&
        JS_REF_COUNT(JS_VALUE_GET_STRING_ROPE(sp[-2])) == 2)
        return JS_FrameLocalRopeAppendStep(state);
    return JS_FrameLinuxStringConcat(state);
}

LINUX_STRING_CODE int JS_FrameLinuxStringSlow(JSFrameRegisterState *state)
{
    if (!state->exception_pending && state->frame) {
        unsigned opcode = *state->pc;
        if ((opcode == OP_get_array_el || opcode == OP_get_array_el2) &&
            JS_VALUE_GET_TAG(state->sp[-2]) == JS_TAG_STRING &&
            JS_VALUE_GET_TAG(state->sp[-1]) == JS_TAG_INT)
            return JS_FrameStringIndexStep(state);
    }
    return JS_FrameInterpSlow(state);
}
