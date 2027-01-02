/* QuickJS-Turbo WASM32 Hot-Core Split-Loop (`qjs_wasm_hot_loop`).
 *
 * Compact (~4.5k WAT lines), zero-shadow-stack, register-pinned `br_table`
 * hot loop designed for both V8 TurboFan and Wasmtime Cranelift:
 *   - 6 hot scalar locals (ctx, pc, sp, var_buf, b, wf) + pinned Wasm mem base
 *   - Zero address-taken locals anywhere in `qjs_wasm_hot_loop`
 *   - Shared `do_fuse_cmp:`, `do_arena_call:`, and `do_return_val:` blocks to
 *     minimize code size and maximize host I-cache / TurboFan tier-up speed
 *   - Automatic V8 TurboFan tier-up warm-up (first 48 arena calls invoke
 *     `qjs_wasm_hot_loop` directly, then switch to zero-call In-Loop Arena)
 *   - Direct `js_call_c_function` fast path for builtin calls (`Math.min`,
 *     `Array.push`, `Map.set`, `String.slice`, `Number.toString`, etc.)
 *   - Direct `js_add_slow` / `js_binary_arith_slow` / `js_for_of_next` paths
 *     so strings, BigInts, and `for..of` never pay `qjs_wasm_cold_step` entry
 *   - Inline 32-bit Property IC (1..3 way), Global Binding Cell, Dense Array
 *     (read/write/append/length), and TypedArray fast paths.
 */

static inline JSProperty *qjs_wasm_find_own_data_prop(JSObject *p, JSAtom atom)
{
    JSShape *sh = p->shape;
    intptr_t h = (intptr_t)hash_atom(atom, sh->prop_hash_mask);
    h = prop_hash_end(sh)[-h - 1];
    JSShapeProperty *prop = get_shape_prop(sh);
    while (h) {
        JSShapeProperty *prs = &prop[h - 1];
        if (likely(prs->atom == atom)) {
            if (likely(!(prs->flags & JS_PROP_TMASK)))
                return &p->prop[h - 1];
            return NULL;
        }
        h = prs->hash_next;
    }
    return NULL;
}

static __attribute__((noinline)) JSValue qjs_wasm_apply_cfunc_fast(JSContext *ctx,
                                                                   JSValueConst func_obj,
                                                                   JSValueConst this_obj,
                                                                   JSObject *ao)
{
    uint32_t argc_a = ao->u.array.count;
    JSValue tmp_argv[16];
    for (uint32_t ai = 0; ai < argc_a; ai++)
        tmp_argv[ai] = qjs_wasm_dup_fast(ao->u.array.u.values[ai]);
    ctx->interrupt_counter--;
    JSValue rv =
        js_call_c_function(ctx, func_obj, this_obj, (int)argc_a, argc_a ? vc(tmp_argv) : NULL, 0);
    for (uint32_t ai = 0; ai < argc_a; ai++)
        qjs_wasm_free_fast(ctx, tmp_argv[ai]);
    return rv;
}

static __attribute__((noinline)) JSValue qjs_wasm_hot_loop(QJSWasmFrame *wf)
{
    JSRuntime *rt = wf->rt;
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    JSValue *var_buf = wf->var_buf;
    JSValue *arg_buf = wf->arg_buf;
    JSVarRef **var_refs = wf->var_refs;
    uint8_t *pc = wf->cur_pc;
    JSValue *sp = wf->cur_sp;

    /* Scratch scalars for shared branch-fusion, call, and return blocks
     * (never address-taken -> zero Wasm shadow-stack frame). */
    uint32_t op;
    int cmp_cond;
    int call_argc;
    JSValue call_fn;
    JSValue call_this;
    uint8_t *call_resume_pc;
    uint32_t call_free_count;
    uint32_t call_slow_op;
    uint8_t call_is_tail;
    uint32_t cold_op;
    JSValue ret_val;

#ifdef QJS_WASM_PROFILE_COLD
#define QJS_WASM_PROF_COLD_HIT(op_)                                                                \
    do {                                                                                           \
        if (unlikely(QJS_WASM_PROF_TRY_REGISTER()))                                                \
            atexit(qjs_wasm_prof_dump);                                                            \
        QJS_WASM_PROF_INC(qjs_wasm_prof_cold_total);                                               \
        QJS_WASM_PROF_INC(qjs_wasm_prof_cold_ops[(op_) & 255u]);                                   \
    } while (0)
#define QJS_WASM_PROF_HOT_TICK() QJS_WASM_PROF_INC(qjs_wasm_prof_hot_total)
#else
#define QJS_WASM_PROF_COLD_HIT(op_) ((void)0)
#define QJS_WASM_PROF_HOT_TICK() ((void)0)
#endif

#define QJS_COLD_OP(op_)                                                                           \
    do {                                                                                           \
        cold_op = (op_);                                                                           \
        goto do_cold_op;                                                                           \
    } while (0)

#define QJS_COLD_EXC()                                                                             \
    do {                                                                                           \
        goto do_cold_exc;                                                                          \
    } while (0)

#define QJS_COLD_DONE(rv_)                                                                         \
    do {                                                                                           \
        ret_val = (rv_);                                                                           \
        goto do_cold_done;                                                                         \
    } while (0)

#define QJS_POLL_BACKEDGE()                                                                        \
    do {                                                                                           \
        if (unlikely(--ctx->interrupt_counter <= 0))                                               \
            goto do_poll_slow;                                                                     \
    } while (0)

qjs_enter_frame:;
    for (;;) {
    qjs_next_op:;
        QJS_WASM_PROF_HOT_TICK();
        op = *pc++;
        switch (op) {
        case OP_nop:
#ifdef QJS_DEBUGGER
            if (unlikely(qjs_debug_session_active(rt))) {
                uint32_t _nop_off = (uint32_t)((pc - 1) - b->byte_code_buf);
                QJSDebugFrame _wdf;
                bool _pushed = (qjs_dbg_find_debug_frame(rt, wf->sf) == NULL);
                if (_pushed) {
                    uint8_t _ro =
                        (wf->caller_wf == NULL && wf->arg_allocated_size == 0 && b->arg_count > 0)
                            ? 1u
                            : 0u;
                    wf->cur_pc = pc;
                    wf->cur_sp = sp;
                    qjs_debug_push_frame(rt, &_wdf, wf->sf, b, wf->stack_buf, &wf->cur_sp,
                                         &wf->cur_pc, wf->this_obj, _ro);
                }
                int _drc = qjs_debug_on_fast_debugger_stmt(ctx, wf->sf, b, _nop_off);
                if (_pushed)
                    qjs_debug_pop_frame(rt, &_wdf, _drc != 0, false);
                if (unlikely(_drc != 0)) {
                    QJS_COLD_EXC();
                    continue;
                }
            }
#endif
            continue;
        case OP_undefined:
            *sp++ = JS_UNDEFINED;
            continue;
        case OP_null:
            *sp++ = JS_NULL;
            continue;
        case OP_push_this: {
            JSValue tv = wf->this_obj;
            if (likely(b->is_strict_mode || JS_VALUE_GET_TAG(tv) == JS_TAG_OBJECT)) {
                *sp++ = qjs_wasm_dup_fast(tv);
                continue;
            }
            QJS_COLD_OP(OP_push_this);
            continue;
        }
        case OP_push_false:
            *sp++ = JS_FALSE;
            continue;
        case OP_push_true:
            *sp++ = JS_TRUE;
            continue;
        case OP_object: {
            JSValue obj = JS_NewObject(ctx);
            if (unlikely(JS_IsException(obj))) {
                QJS_COLD_EXC();
            } else {
                *sp++ = obj;
            }
            continue;
        }
        case OP_fclosure8: {
            JSValue fn = js_closure(ctx, qjs_wasm_dup_fast(b->cpool[*pc++]), var_refs, wf->sf);
            if (unlikely(JS_IsException(fn))) {
                QJS_COLD_EXC();
            } else {
                *sp++ = fn;
            }
            continue;
        }
        case OP_special_object: {
            uint32_t kind = *pc;
            if (likely(kind == OP_SPECIAL_OBJECT_THIS_FUNC)) {
                pc++;
                *sp++ = qjs_wasm_dup_fast(wf->sf->cur_func);
                continue;
            }
            if (kind == OP_SPECIAL_OBJECT_NEW_TARGET) {
                pc++;
                *sp++ = qjs_wasm_dup_fast(wf->new_target);
                continue;
            }
            if (kind == OP_SPECIAL_OBJECT_ARGUMENTS) {
                pc++;
                wf->sf->cur_pc = pc;
                JSValue args = js_build_arguments(ctx, wf->argc, wf->argv);
                if (unlikely(JS_IsException(args)))
                    QJS_COLD_EXC();
                else
                    *sp++ = args;
                continue;
            }
            if (kind == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) {
                pc++;
                wf->sf->cur_pc = pc;
                JSValue args = js_build_mapped_arguments(ctx, wf->argc, wf->argv, wf->sf,
                                                         min_int(wf->argc, b->arg_count));
                if (unlikely(JS_IsException(args)))
                    QJS_COLD_EXC();
                else
                    *sp++ = args;
                continue;
            }
            QJS_COLD_OP(OP_special_object);
            continue;
        }
        case OP_array_from: {
            int argc_a = get_u16(pc);
            if (unlikely(argc_a <= CORE_SPREAD_ARGV_CAP &&
                         b->byte_code_buf + b->byte_code_len - pc > 2 &&
                         ((pc[2] >= OP_push_0 && pc[2] <= OP_push_i16) || pc[2] == OP_push_i32))) {
                int st = js_core_spread_call(ctx, b, wf->sf, pc, sp);
                if (likely(st != 0)) {
                    if (unlikely(st < 0)) {
                        int a = -st;
                        pc += a & 0xff;
                        sp -= a >> 8;
                        QJS_COLD_EXC();
                    } else {
                        pc += st & 0xff;
                        sp -= st >> 8;
                    }
                    continue;
                }
            }
            pc += 2;
            wf->sf->cur_pc = pc;
            JSValue arr = JS_NewArrayFrom(ctx, argc_a, sp - argc_a);
            sp -= argc_a;
            if (unlikely(JS_IsException(arr))) {
                QJS_COLD_EXC();
            } else {
                *sp++ = arr;
            }
            continue;
        }
        case OP_rest: {
            int first = get_u16(pc);
            pc += 2;
            int i = min_int(first, wf->argc);
            int n = wf->argc - i;
            wf->sf->cur_pc = pc;
            JSValue arr = js_create_array(ctx, n, n ? &wf->argv[i] : NULL);
            if (unlikely(JS_IsException(arr)))
                QJS_COLD_EXC();
            else
                *sp++ = arr;
            continue;
        }
        case OP_append: {
            wf->sf->cur_pc = pc;
            if (unlikely(js_append_enumerate(ctx, sp))) {
                QJS_COLD_EXC();
                continue;
            }
            qjs_wasm_free_fast(ctx, *--sp);
            if (*pc == OP_drop && qjs_wasm_debug_inactive(rt)) {
                pc++;
                qjs_wasm_free_fast(ctx, *--sp);
            }
            continue;
        }
        case OP_apply: {
            int magic = get_u16(pc);
            pc += 2;
            wf->sf->cur_pc = pc;
            JSValue rv;
            if (likely(magic == 0 && JS_VALUE_GET_TAG(sp[-3]) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT && ctx->interrupt_counter > 1)) {
                JSObject *fo = JS_VALUE_GET_OBJ(sp[-3]);
                JSObject *ao = JS_VALUE_GET_OBJ(sp[-1]);
                if (fo->class_id == JS_CLASS_C_FUNCTION && qjs_json_is_dense_fast_array(ao) &&
                    ao->u.array.count <= 16u) {
                    rv = qjs_wasm_apply_cfunc_fast(ctx, sp[-3], sp[-2], ao);
                } else {
                    rv = js_function_apply(ctx, sp[-3], 2, vc(sp - 2), 0);
                }
            } else {
                rv = js_function_apply(ctx, sp[-3], 2, vc(sp - 2), magic);
            }
            if (unlikely(JS_IsException(rv))) {
                QJS_COLD_EXC();
                continue;
            }
            qjs_wasm_free_fast(ctx, sp[-3]);
            qjs_wasm_free_fast(ctx, sp[-2]);
            qjs_wasm_free_fast(ctx, sp[-1]);
            sp -= 3;
            *sp++ = rv;
            continue;
        }
        case OP_check_ctor:
            if (likely(!JS_IsUndefined(wf->new_target)))
                continue;
            QJS_COLD_OP(OP_check_ctor);
            continue;
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
            *sp++ = qjs_wasm_box_int((int32_t)op - OP_push_0);
            continue;
        case OP_push_i8:
            *sp++ = qjs_wasm_box_int((int8_t)*pc++);
            continue;
        case OP_push_i16:
            *sp++ = qjs_wasm_box_int(get_i16(pc));
            pc += 2;
            continue;
        case OP_push_i32:
            *sp++ = qjs_wasm_box_int((int32_t)get_u32(pc));
            pc += 4;
            continue;
        case OP_push_const8:
            *sp++ = qjs_wasm_dup_fast(b->cpool[*pc++]);
            continue;
        case OP_push_const:
            *sp++ = qjs_wasm_dup_fast(b->cpool[get_u32(pc)]);
            pc += 4;
            continue;
        case OP_push_atom_value: {
            JSAtom atom = get_u32(pc);
            pc += 4;
            if (likely(!__JS_AtomIsTaggedInt(atom))) {
                JSAtomStruct *ap = rt->atom_array[atom];
                uint32_t tag =
                    likely(ap->atom_type == JS_ATOM_TYPE_STRING) ? JS_TAG_STRING : JS_TAG_SYMBOL;
                JS_REF_COUNT(ap)++;
                *sp++ = JS_MKPTR(tag, ap);
            } else {
                *sp++ = JS_AtomToValue(ctx, atom);
            }
            continue;
        }
        case OP_push_empty_string: {
            JSAtomStruct *ap = rt->atom_array[JS_ATOM_empty_string];
            JS_REF_COUNT(ap)++;
            *sp++ = JS_MKPTR(JS_TAG_STRING, ap);
            continue;
        }
        case OP_dup:
            sp[0] = qjs_wasm_dup_fast(sp[-1]);
            sp++;
            continue;
        case OP_dup1:
            sp[0] = sp[-1];
            sp[-1] = qjs_wasm_dup_fast(sp[-2]);
            sp++;
            continue;
        case OP_dup2:
            sp[0] = qjs_wasm_dup_fast(sp[-2]);
            sp[1] = qjs_wasm_dup_fast(sp[-1]);
            sp += 2;
            continue;
        case OP_drop:
            qjs_wasm_free_fast(ctx, sp[-1]);
            sp--;
            continue;
        case OP_nip:
            qjs_wasm_free_fast(ctx, sp[-2]);
            sp[-2] = sp[-1];
            sp--;
            continue;
        case OP_swap: {
            JSValue a = sp[-2];
            sp[-2] = sp[-1];
            sp[-1] = a;
            continue;
        }
        case OP_insert2:
            sp[0] = sp[-1];
            sp[-1] = sp[-2];
            sp[-2] = qjs_wasm_dup_fast(sp[0]);
            sp++;
            continue;
        case OP_insert3:
            sp[0] = sp[-1];
            sp[-1] = sp[-2];
            sp[-2] = sp[-3];
            sp[-3] = qjs_wasm_dup_fast(sp[0]);
            sp++;
            continue;
        case OP_perm3: {
            /* obj a b -> a obj b (213) */
            JSValue tmp = sp[-2];
            sp[-2] = sp[-3];
            sp[-3] = tmp;
            continue;
        }
        case OP_perm4: {
            /* obj prop a b -> a obj prop b */
            JSValue tmp = sp[-2];
            sp[-2] = sp[-3];
            sp[-3] = sp[-4];
            sp[-4] = tmp;
            continue;
        }
        case OP_rot3l: {
            JSValue a = sp[-3];
            sp[-3] = sp[-2];
            sp[-2] = sp[-1];
            sp[-1] = a;
            continue;
        }
        case OP_rot3r: {
            JSValue a = sp[-1];
            sp[-1] = sp[-2];
            sp[-2] = sp[-3];
            sp[-3] = a;
            continue;
        }
        case OP_get_loc0_loc1:
            *sp++ = qjs_wasm_dup_fast(var_buf[0]);
            *sp++ = qjs_wasm_dup_fast(var_buf[1]);
            continue;
        case OP_get_loc0:
            *sp++ = qjs_wasm_dup_fast(var_buf[0]);
            continue;
        case OP_get_loc1:
            *sp++ = qjs_wasm_dup_fast(var_buf[1]);
            continue;
        case OP_get_loc2:
            *sp++ = qjs_wasm_dup_fast(var_buf[2]);
            continue;
        case OP_get_loc3:
            *sp++ = qjs_wasm_dup_fast(var_buf[3]);
            continue;
        case OP_get_loc8:
            *sp++ = qjs_wasm_dup_fast(var_buf[*pc++]);
            continue;
        case OP_get_loc: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            *sp++ = qjs_wasm_dup_fast(var_buf[idx]);
            continue;
        }
        case OP_put_loc0:
            qjs_wasm_set_value_fast(ctx, &var_buf[0], *--sp);
            continue;
        case OP_put_loc1:
            qjs_wasm_set_value_fast(ctx, &var_buf[1], *--sp);
            continue;
        case OP_put_loc2:
            qjs_wasm_set_value_fast(ctx, &var_buf[2], *--sp);
            continue;
        case OP_put_loc3:
            qjs_wasm_set_value_fast(ctx, &var_buf[3], *--sp);
            continue;
        case OP_put_loc8:
            qjs_wasm_set_value_fast(ctx, &var_buf[*pc++], *--sp);
            continue;
        case OP_put_loc: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            qjs_wasm_set_value_fast(ctx, &var_buf[idx], *--sp);
            continue;
        }
        case OP_set_loc0:
            qjs_wasm_set_value_fast(ctx, &var_buf[0], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_loc1:
            qjs_wasm_set_value_fast(ctx, &var_buf[1], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_loc2:
            qjs_wasm_set_value_fast(ctx, &var_buf[2], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_loc3:
            qjs_wasm_set_value_fast(ctx, &var_buf[3], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_loc8:
            qjs_wasm_set_value_fast(ctx, &var_buf[*pc++], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_loc: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            qjs_wasm_set_value_fast(ctx, &var_buf[idx], qjs_wasm_dup_fast(sp[-1]));
            continue;
        }
        case OP_set_loc_uninitialized: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            qjs_wasm_set_value_fast(ctx, &var_buf[idx], JS_UNINITIALIZED);
            continue;
        }
        case OP_get_loc_check: {
            uint32_t idx = get_u16(pc);
            JSValue val = var_buf[idx];
            if (likely(!JS_IsUninitialized(val))) {
                pc += 2;
                *sp++ = qjs_wasm_dup_fast(val);
                continue;
            }
            QJS_COLD_OP(OP_get_loc_check);
            continue;
        }
        case OP_put_loc_check: {
            uint32_t idx = get_u16(pc);
            if (likely(!JS_IsUninitialized(var_buf[idx]))) {
                pc += 2;
                qjs_wasm_set_value_fast(ctx, &var_buf[idx], *--sp);
                continue;
            }
            QJS_COLD_OP(OP_put_loc_check);
            continue;
        }
        case OP_put_loc_check_init: {
            uint32_t idx = get_u16(pc);
            if (likely(JS_IsUninitialized(var_buf[idx]))) {
                pc += 2;
                var_buf[idx] = *--sp;
                continue;
            }
            QJS_COLD_OP(OP_put_loc_check_init);
            continue;
        }
        case OP_get_arg0:
            *sp++ = qjs_wasm_dup_fast(arg_buf[0]);
            continue;
        case OP_get_arg1:
            *sp++ = qjs_wasm_dup_fast(arg_buf[1]);
            continue;
        case OP_get_arg2:
            *sp++ = qjs_wasm_dup_fast(arg_buf[2]);
            continue;
        case OP_get_arg3:
            *sp++ = qjs_wasm_dup_fast(arg_buf[3]);
            continue;
        case OP_put_arg0:
            qjs_wasm_set_value_fast(ctx, &arg_buf[0], *--sp);
            continue;
        case OP_put_arg1:
            qjs_wasm_set_value_fast(ctx, &arg_buf[1], *--sp);
            continue;
        case OP_put_arg2:
            qjs_wasm_set_value_fast(ctx, &arg_buf[2], *--sp);
            continue;
        case OP_put_arg3:
            qjs_wasm_set_value_fast(ctx, &arg_buf[3], *--sp);
            continue;
        case OP_set_arg0:
            qjs_wasm_set_value_fast(ctx, &arg_buf[0], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_arg1:
            qjs_wasm_set_value_fast(ctx, &arg_buf[1], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_arg2:
            qjs_wasm_set_value_fast(ctx, &arg_buf[2], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_arg3:
            qjs_wasm_set_value_fast(ctx, &arg_buf[3], qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_get_arg: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            *sp++ = qjs_wasm_dup_fast(arg_buf[idx]);
            continue;
        }
        case OP_put_arg: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            qjs_wasm_set_value_fast(ctx, &arg_buf[idx], *--sp);
            continue;
        }
        case OP_set_arg: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            qjs_wasm_set_value_fast(ctx, &arg_buf[idx], qjs_wasm_dup_fast(sp[-1]));
            continue;
        }
        case OP_get_var_ref0:
            *sp++ = qjs_wasm_dup_fast(*var_refs[0]->pvalue);
            continue;
        case OP_get_var_ref1:
            *sp++ = qjs_wasm_dup_fast(*var_refs[1]->pvalue);
            continue;
        case OP_get_var_ref2:
            *sp++ = qjs_wasm_dup_fast(*var_refs[2]->pvalue);
            continue;
        case OP_get_var_ref3:
            *sp++ = qjs_wasm_dup_fast(*var_refs[3]->pvalue);
            continue;
        case OP_put_var_ref0:
            qjs_wasm_set_value_fast(ctx, var_refs[0]->pvalue, *--sp);
            continue;
        case OP_put_var_ref1:
            qjs_wasm_set_value_fast(ctx, var_refs[1]->pvalue, *--sp);
            continue;
        case OP_put_var_ref2:
            qjs_wasm_set_value_fast(ctx, var_refs[2]->pvalue, *--sp);
            continue;
        case OP_put_var_ref3:
            qjs_wasm_set_value_fast(ctx, var_refs[3]->pvalue, *--sp);
            continue;
        case OP_set_var_ref0:
            qjs_wasm_set_value_fast(ctx, var_refs[0]->pvalue, qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_var_ref1:
            qjs_wasm_set_value_fast(ctx, var_refs[1]->pvalue, qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_var_ref2:
            qjs_wasm_set_value_fast(ctx, var_refs[2]->pvalue, qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_set_var_ref3:
            qjs_wasm_set_value_fast(ctx, var_refs[3]->pvalue, qjs_wasm_dup_fast(sp[-1]));
            continue;
        case OP_get_var_ref: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            *sp++ = qjs_wasm_dup_fast(*var_refs[idx]->pvalue);
            continue;
        }
        case OP_put_var_ref: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            qjs_wasm_set_value_fast(ctx, var_refs[idx]->pvalue, *--sp);
            continue;
        }
        case OP_set_var_ref: {
            uint32_t idx = get_u16(pc);
            pc += 2;
            qjs_wasm_set_value_fast(ctx, var_refs[idx]->pvalue, qjs_wasm_dup_fast(sp[-1]));
            continue;
        }
        case OP_get_var_ref_check: {
            uint32_t idx = get_u16(pc);
            JSValue val = *var_refs[idx]->pvalue;
            if (likely(!JS_IsUninitialized(val))) {
                pc += 2;
                *sp++ = qjs_wasm_dup_fast(val);
                continue;
            }
            QJS_COLD_OP(OP_get_var_ref_check);
            continue;
        }
        case OP_put_var_ref_check: {
            uint32_t idx = get_u16(pc);
            if (likely(!JS_IsUninitialized(*var_refs[idx]->pvalue))) {
                pc += 2;
                qjs_wasm_set_value_fast(ctx, var_refs[idx]->pvalue, *--sp);
                continue;
            }
            QJS_COLD_OP(OP_put_var_ref_check);
            continue;
        }
        case OP_add: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                int64_t r = (int64_t)(int32_t)op1 + (int64_t)(int32_t)op2;
                sp[-2] = likely(r == (int32_t)r) ? qjs_wasm_box_int((int32_t)r)
                                                 : __JS_NewFloat64((double)r);
                sp--;
                continue;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                sp[-2] = __JS_NewFloat64(JS_VALUE_GET_FLOAT64(op1) + JS_VALUE_GET_FLOAT64(op2));
                sp--;
                continue;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                sp[-2] = __JS_NewFloat64(qjs_wasm_num_to_f64(op1) + qjs_wasm_num_to_f64(op2));
                sp--;
                continue;
            }
            wf->sf->cur_pc = pc;
            if (unlikely(js_add_slow(ctx, sp)))
                QJS_COLD_EXC();
            else
                sp--;
            continue;
        }
        case OP_sub: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                int64_t r = (int64_t)(int32_t)op1 - (int64_t)(int32_t)op2;
                sp[-2] = likely(r == (int32_t)r) ? qjs_wasm_box_int((int32_t)r)
                                                 : __JS_NewFloat64((double)r);
                sp--;
                continue;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                sp[-2] = __JS_NewFloat64(JS_VALUE_GET_FLOAT64(op1) - JS_VALUE_GET_FLOAT64(op2));
                sp--;
                continue;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                sp[-2] = __JS_NewFloat64(qjs_wasm_num_to_f64(op1) - qjs_wasm_num_to_f64(op2));
                sp--;
                continue;
            }
            goto do_binary_arith_slow;
        }
        case OP_mul: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                int32_t a = (int32_t)op1, bv = (int32_t)op2;
                int64_t r = (int64_t)a * (int64_t)bv;
                sp[-2] = likely(r == (int32_t)r && (r != 0 || (a >= 0 && bv >= 0)))
                             ? qjs_wasm_box_int((int32_t)r)
                             : __JS_NewFloat64((double)a * (double)bv);
                sp--;
                continue;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                sp[-2] = __JS_NewFloat64(JS_VALUE_GET_FLOAT64(op1) * JS_VALUE_GET_FLOAT64(op2));
                sp--;
                continue;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                sp[-2] = __JS_NewFloat64(qjs_wasm_num_to_f64(op1) * qjs_wasm_num_to_f64(op2));
                sp--;
                continue;
            }
            goto do_binary_arith_slow;
        }
        case OP_div: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                sp[-2] = js_number(JS_VALUE_GET_FLOAT64(op1) / JS_VALUE_GET_FLOAT64(op2));
                sp--;
                continue;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                sp[-2] = js_number(qjs_wasm_num_to_f64(op1) / qjs_wasm_num_to_f64(op2));
                sp--;
                continue;
            }
            goto do_binary_arith_slow;
        }
        case OP_mod: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2) && (int32_t)op1 >= 0 && (int32_t)op2 > 0)) {
                sp[-2] = qjs_wasm_box_int((int32_t)op1 % (int32_t)op2);
                sp--;
                continue;
            }
            goto do_binary_arith_slow;
        }
        case OP_pow:
            goto do_binary_arith_slow;
        case OP_shl: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                sp[-2] =
                    qjs_wasm_box_int((int32_t)((uint32_t)(int32_t)op1 << ((uint32_t)op2 & 31u)));
                sp--;
                continue;
            }
            if (qjs_wasm_is_fast_i32_num(op1) && qjs_wasm_is_fast_i32_num(op2)) {
                sp[-2] =
                    qjs_wasm_box_int((int32_t)((uint32_t)qjs_wasm_fast_num_to_i32(op1)
                                               << ((uint32_t)qjs_wasm_fast_num_to_i32(op2) & 31u)));
                sp--;
                continue;
            }
            goto do_binary_logic_slow;
        }
        case OP_sar: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                sp[-2] = qjs_wasm_box_int((int32_t)op1 >> ((uint32_t)op2 & 31u));
                sp--;
                continue;
            }
            if (qjs_wasm_is_fast_i32_num(op1) && qjs_wasm_is_fast_i32_num(op2)) {
                sp[-2] = qjs_wasm_box_int(qjs_wasm_fast_num_to_i32(op1) >>
                                          ((uint32_t)qjs_wasm_fast_num_to_i32(op2) & 31u));
                sp--;
                continue;
            }
            goto do_binary_logic_slow;
        }
        case OP_shr: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                uint32_t r = (uint32_t)op1 >> ((uint32_t)op2 & 31u);
                sp[-2] = likely((int32_t)r >= 0) ? qjs_wasm_box_int((int32_t)r)
                                                 : __JS_NewFloat64((double)r);
                sp--;
                continue;
            }
            if (qjs_wasm_is_fast_i32_num(op1) && qjs_wasm_is_fast_i32_num(op2)) {
                uint32_t r = (uint32_t)qjs_wasm_fast_num_to_i32(op1) >>
                             ((uint32_t)qjs_wasm_fast_num_to_i32(op2) & 31u);
                sp[-2] = likely((int32_t)r >= 0) ? qjs_wasm_box_int((int32_t)r)
                                                 : __JS_NewFloat64((double)r);
                sp--;
                continue;
            }
            wf->sf->cur_pc = pc;
            if (unlikely(js_shr_slow(ctx, sp)))
                QJS_COLD_EXC();
            else
                sp--;
            continue;
        }
        case OP_and: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                sp[-2] = op1 & op2;
                sp--;
                continue;
            }
            if (qjs_wasm_is_fast_i32_num(op1) && qjs_wasm_is_fast_i32_num(op2)) {
                sp[-2] =
                    qjs_wasm_box_int(qjs_wasm_fast_num_to_i32(op1) & qjs_wasm_fast_num_to_i32(op2));
                sp--;
                continue;
            }
            goto do_binary_logic_slow;
        }
        case OP_or: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                sp[-2] = op1 | op2;
                sp--;
                continue;
            }
            if (likely(qjs_wasm_is_float64(op1) && qjs_wasm_is_int(op2))) {
                double d = JS_VALUE_GET_FLOAT64(op1);
                if (likely(d >= -2147483648.0 && d <= 2147483647.0)) {
                    sp[-2] = qjs_wasm_box_int((int32_t)d | (int32_t)op2);
                    sp--;
                    continue;
                }
            }
            if (qjs_wasm_is_fast_i32_num(op1) && qjs_wasm_is_fast_i32_num(op2)) {
                sp[-2] =
                    qjs_wasm_box_int(qjs_wasm_fast_num_to_i32(op1) | qjs_wasm_fast_num_to_i32(op2));
                sp--;
                continue;
            }
            goto do_binary_logic_slow;
        }
        case OP_xor: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                sp[-2] = op1 ^ op2;
                sp--;
                continue;
            }
            if (qjs_wasm_is_fast_i32_num(op1) && qjs_wasm_is_fast_i32_num(op2)) {
                sp[-2] =
                    qjs_wasm_box_int(qjs_wasm_fast_num_to_i32(op1) ^ qjs_wasm_fast_num_to_i32(op2));
                sp--;
                continue;
            }
            goto do_binary_logic_slow;
        }
        case OP_not: {
            JSValue op1 = sp[-1];
            if (likely(qjs_wasm_is_fast_i32_num(op1))) {
                sp[-1] = qjs_wasm_box_int(~qjs_wasm_fast_num_to_i32(op1));
                continue;
            }
            wf->sf->cur_pc = pc;
            if (unlikely(js_not_slow(ctx, sp)))
                QJS_COLD_EXC();
            continue;
        }
        case OP_neg: {
            JSValue op1 = sp[-1];
            if (likely(qjs_wasm_is_int(op1) && (int32_t)op1 != 0 && (int32_t)op1 != INT32_MIN)) {
                sp[-1] = qjs_wasm_box_int(-(int32_t)op1);
                continue;
            }
            if (likely(qjs_wasm_is_float64(op1))) {
                sp[-1] = __JS_NewFloat64(-JS_VALUE_GET_FLOAT64(op1));
                continue;
            }
            goto do_unary_arith_slow;
        }
        case OP_inc: {
            JSValue op1 = sp[-1];
            if (likely(qjs_wasm_is_int(op1) && (int32_t)op1 != INT32_MAX)) {
                sp[-1] = qjs_wasm_box_int((int32_t)op1 + 1);
                continue;
            }
            goto do_unary_arith_slow;
        }
        case OP_dec: {
            JSValue op1 = sp[-1];
            if (likely(qjs_wasm_is_int(op1) && (int32_t)op1 != INT32_MIN)) {
                sp[-1] = qjs_wasm_box_int((int32_t)op1 - 1);
                continue;
            }
            goto do_unary_arith_slow;
        }
        case OP_post_inc: {
            JSValue op1 = sp[-1];
            if (likely(qjs_wasm_is_int(op1) && (int32_t)op1 != INT32_MAX)) {
                sp[0] = qjs_wasm_box_int((int32_t)op1 + 1);
                sp++;
                continue;
            }
            goto do_post_inc_slow;
        }
        case OP_post_dec: {
            JSValue op1 = sp[-1];
            if (likely(qjs_wasm_is_int(op1) && (int32_t)op1 != INT32_MIN)) {
                sp[0] = qjs_wasm_box_int((int32_t)op1 - 1);
                sp++;
                continue;
            }
            goto do_post_inc_slow;
        }
        case OP_inc_loc: {
            uint32_t idx = pc[0];
            JSValue val = var_buf[idx];
            if (likely(qjs_wasm_is_int(val) && (int32_t)val != INT32_MAX)) {
                var_buf[idx] = qjs_wasm_box_int((int32_t)val + 1);
                pc++;
                uint32_t nop = pc[0];
                if (likely(nop == OP_goto8)) {
                    int32_t diff = (int8_t)pc[1];
                    pc += 1 + diff;
                    if (diff <= 0)
                        QJS_POLL_BACKEDGE();
                } else if (nop == OP_goto16) {
                    int32_t diff = get_i16(pc + 1);
                    pc += 1 + diff;
                    if (diff <= 0)
                        QJS_POLL_BACKEDGE();
                }
                continue;
            }
            QJS_COLD_OP(OP_inc_loc);
            continue;
        }
        case OP_dec_loc: {
            uint32_t idx = pc[0];
            JSValue val = var_buf[idx];
            if (likely(qjs_wasm_is_int(val) && (int32_t)val != INT32_MIN)) {
                var_buf[idx] = qjs_wasm_box_int((int32_t)val - 1);
                pc++;
                if (likely(pc[0] == OP_goto8)) {
                    int32_t diff = (int8_t)pc[1];
                    pc += 1 + diff;
                    if (diff <= 0)
                        QJS_POLL_BACKEDGE();
                }
                continue;
            }
            QJS_COLD_OP(OP_dec_loc);
            continue;
        }
        case OP_add_loc: {
            uint32_t idx = pc[0];
            JSValue op1 = var_buf[idx], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                int64_t r = (int64_t)(int32_t)op1 + (int64_t)(int32_t)op2;
                var_buf[idx] = likely(r == (int32_t)r) ? qjs_wasm_box_int((int32_t)r)
                                                       : __JS_NewFloat64((double)r);
                sp--;
                pc++;
                continue;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                var_buf[idx] =
                    __JS_NewFloat64(JS_VALUE_GET_FLOAT64(op1) + JS_VALUE_GET_FLOAT64(op2));
                sp--;
                pc++;
                continue;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                var_buf[idx] = __JS_NewFloat64(qjs_wasm_num_to_f64(op1) + qjs_wasm_num_to_f64(op2));
                sp--;
                pc++;
                continue;
            }
            if (JS_VALUE_GET_TAG(op1) == JS_TAG_STRING && JS_VALUE_GET_TAG(op2) == JS_TAG_STRING) {
                JSString *p1 = JS_VALUE_GET_STRING(op1);
                JSString *p2 = JS_VALUE_GET_STRING(op2);
                pc++;
                sp--;
                if (likely(JS_REF_COUNT(p1) == 1 && !p1->atom_type &&
                           p1->kind == JS_STRING_KIND_NORMAL &&
                           p1->is_wide_char == p2->is_wide_char &&
                           js_malloc_usable_size(ctx, p1) >=
                               sizeof(JSString) +
                                   (((size_t)p1->len + (size_t)p2->len) << p1->is_wide_char) + 1 -
                                   p1->is_wide_char)) {
                    if (unlikely(p1->hash))
                        p1->hash = 0;
                    if (p1->is_wide_char) {
                        memcpy(str16(p1) + p1->len, str16(p2), (size_t)p2->len << 1);
                        p1->len += p2->len;
                    } else {
                        memcpy(str8(p1) + p1->len, str8(p2), p2->len);
                        p1->len += p2->len;
                        str8(p1)[p1->len] = '\0';
                    }
                    qjs_wasm_free_fast(ctx, op2);
                    continue;
                }
                wf->sf->cur_pc = pc;
                JSValue res = JS_ConcatString(ctx, qjs_wasm_dup_fast(op1), op2);
                if (unlikely(JS_IsException(res)))
                    QJS_COLD_EXC();
                else
                    qjs_wasm_set_value_fast(ctx, &var_buf[idx], res);
                continue;
            }
            QJS_COLD_OP(OP_add_loc);
            continue;
        }
        case OP_lt: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 < (int32_t)op2;
                goto do_fuse_cmp;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                cmp_cond = JS_VALUE_GET_FLOAT64(op1) < JS_VALUE_GET_FLOAT64(op2);
                goto do_fuse_cmp;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                cmp_cond = qjs_wasm_num_to_f64(op1) < qjs_wasm_num_to_f64(op2);
                goto do_fuse_cmp;
            }
            goto do_relational_slow;
        }
        case OP_lte: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 <= (int32_t)op2;
                goto do_fuse_cmp;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                cmp_cond = JS_VALUE_GET_FLOAT64(op1) <= JS_VALUE_GET_FLOAT64(op2);
                goto do_fuse_cmp;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                cmp_cond = qjs_wasm_num_to_f64(op1) <= qjs_wasm_num_to_f64(op2);
                goto do_fuse_cmp;
            }
            goto do_relational_slow;
        }
        case OP_gt: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 > (int32_t)op2;
                goto do_fuse_cmp;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                cmp_cond = JS_VALUE_GET_FLOAT64(op1) > JS_VALUE_GET_FLOAT64(op2);
                goto do_fuse_cmp;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                cmp_cond = qjs_wasm_num_to_f64(op1) > qjs_wasm_num_to_f64(op2);
                goto do_fuse_cmp;
            }
            goto do_relational_slow;
        }
        case OP_gte: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 >= (int32_t)op2;
                goto do_fuse_cmp;
            }
            if (likely(JS_VALUE_IS_BOTH_FLOAT(op1, op2))) {
                cmp_cond = JS_VALUE_GET_FLOAT64(op1) >= JS_VALUE_GET_FLOAT64(op2);
                goto do_fuse_cmp;
            }
            if (likely(qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2))) {
                cmp_cond = qjs_wasm_num_to_f64(op1) >= qjs_wasm_num_to_f64(op2);
                goto do_fuse_cmp;
            }
            goto do_relational_slow;
        }
        case OP_eq: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 == (int32_t)op2;
                goto do_fuse_cmp;
            }
            uint32_t t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
            if (t1 == JS_TAG_STRING && t2 == JS_TAG_STRING) {
                JSString *s1 = JS_VALUE_GET_STRING(op1), *s2 = JS_VALUE_GET_STRING(op2);
                cmp_cond = qjs_wasm_str_eq(ctx, s1, s2);
                qjs_wasm_free_ptr_fast(ctx, op1, s1);
                qjs_wasm_free_ptr_fast(ctx, op2, s2);
                goto do_fuse_cmp;
            }
            if (t1 == JS_TAG_OBJECT && t2 == JS_TAG_OBJECT) {
                cmp_cond = (op1 == op2);
                qjs_wasm_free_ptr_fast(ctx, op1, JS_VALUE_GET_OBJ(op1));
                qjs_wasm_free_ptr_fast(ctx, op2, JS_VALUE_GET_OBJ(op2));
                goto do_fuse_cmp;
            }
            if (qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2)) {
                cmp_cond = (qjs_wasm_num_to_f64(op1) == qjs_wasm_num_to_f64(op2));
                goto do_fuse_cmp;
            }
            if ((t1 == JS_TAG_NULL || t1 == JS_TAG_UNDEFINED) &&
                (t2 == JS_TAG_NULL || t2 == JS_TAG_UNDEFINED)) {
                cmp_cond = 1;
                goto do_fuse_cmp;
            }
            if ((t1 == JS_TAG_OBJECT && (t2 == JS_TAG_NULL || t2 == JS_TAG_UNDEFINED) &&
                 !JS_VALUE_GET_OBJ(op1)->is_HTMLDDA) ||
                (t2 == JS_TAG_OBJECT && (t1 == JS_TAG_NULL || t1 == JS_TAG_UNDEFINED) &&
                 !JS_VALUE_GET_OBJ(op2)->is_HTMLDDA)) {
                cmp_cond = 0;
                qjs_wasm_free_fast(ctx, op1);
                qjs_wasm_free_fast(ctx, op2);
                goto do_fuse_cmp;
            }
            goto do_eq_slow;
        }
        case OP_neq: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 != (int32_t)op2;
                goto do_fuse_cmp;
            }
            uint32_t t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
            if (t1 == JS_TAG_STRING && t2 == JS_TAG_STRING) {
                JSString *s1 = JS_VALUE_GET_STRING(op1), *s2 = JS_VALUE_GET_STRING(op2);
                cmp_cond = !qjs_wasm_str_eq(ctx, s1, s2);
                qjs_wasm_free_ptr_fast(ctx, op1, s1);
                qjs_wasm_free_ptr_fast(ctx, op2, s2);
                goto do_fuse_cmp;
            }
            if (t1 == JS_TAG_OBJECT && t2 == JS_TAG_OBJECT) {
                cmp_cond = (op1 != op2);
                qjs_wasm_free_ptr_fast(ctx, op1, JS_VALUE_GET_OBJ(op1));
                qjs_wasm_free_ptr_fast(ctx, op2, JS_VALUE_GET_OBJ(op2));
                goto do_fuse_cmp;
            }
            if (qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2)) {
                cmp_cond = (qjs_wasm_num_to_f64(op1) != qjs_wasm_num_to_f64(op2));
                goto do_fuse_cmp;
            }
            if ((t1 == JS_TAG_NULL || t1 == JS_TAG_UNDEFINED) &&
                (t2 == JS_TAG_NULL || t2 == JS_TAG_UNDEFINED)) {
                cmp_cond = 0;
                goto do_fuse_cmp;
            }
            if ((t1 == JS_TAG_OBJECT && (t2 == JS_TAG_NULL || t2 == JS_TAG_UNDEFINED) &&
                 !JS_VALUE_GET_OBJ(op1)->is_HTMLDDA) ||
                (t2 == JS_TAG_OBJECT && (t1 == JS_TAG_NULL || t1 == JS_TAG_UNDEFINED) &&
                 !JS_VALUE_GET_OBJ(op2)->is_HTMLDDA)) {
                cmp_cond = 1;
                qjs_wasm_free_fast(ctx, op1);
                qjs_wasm_free_fast(ctx, op2);
                goto do_fuse_cmp;
            }
            goto do_eq_slow;
        }
        case OP_strict_eq: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 == (int32_t)op2;
                goto do_fuse_cmp;
            }
            uint32_t t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
            if (t1 == JS_TAG_STRING && t2 == JS_TAG_STRING) {
                JSString *s1 = JS_VALUE_GET_STRING(op1), *s2 = JS_VALUE_GET_STRING(op2);
                cmp_cond = qjs_wasm_str_eq(ctx, s1, s2);
                qjs_wasm_free_ptr_fast(ctx, op1, s1);
                qjs_wasm_free_ptr_fast(ctx, op2, s2);
                goto do_fuse_cmp;
            }
            if (qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2)) {
                cmp_cond = (qjs_wasm_num_to_f64(op1) == qjs_wasm_num_to_f64(op2));
                goto do_fuse_cmp;
            }
            if (t1 == t2) {
                if (likely(t1 == JS_TAG_OBJECT || t1 == JS_TAG_SYMBOL || t1 == JS_TAG_BOOL ||
                           t1 == JS_TAG_NULL || t1 == JS_TAG_UNDEFINED)) {
                    cmp_cond = (op1 == op2);
                    qjs_wasm_free_fast(ctx, op1);
                    qjs_wasm_free_fast(ctx, op2);
                    goto do_fuse_cmp;
                }
            } else if (likely(t1 != JS_TAG_STRING_ROPE && t2 != JS_TAG_STRING_ROPE &&
                              t1 != JS_TAG_BIG_INT && t2 != JS_TAG_BIG_INT &&
                              t1 != JS_TAG_SHORT_BIG_INT && t2 != JS_TAG_SHORT_BIG_INT)) {
                cmp_cond = 0;
                qjs_wasm_free_fast(ctx, op1);
                qjs_wasm_free_fast(ctx, op2);
                goto do_fuse_cmp;
            }
            goto do_strict_eq_slow;
        }
        case OP_strict_neq: {
            JSValue op1 = sp[-2], op2 = sp[-1];
            if (likely(qjs_wasm_is_both_int(op1, op2))) {
                cmp_cond = (int32_t)op1 != (int32_t)op2;
                goto do_fuse_cmp;
            }
            uint32_t t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
            if (t1 == JS_TAG_STRING && t2 == JS_TAG_STRING) {
                JSString *s1 = JS_VALUE_GET_STRING(op1), *s2 = JS_VALUE_GET_STRING(op2);
                cmp_cond = !qjs_wasm_str_eq(ctx, s1, s2);
                qjs_wasm_free_ptr_fast(ctx, op1, s1);
                qjs_wasm_free_ptr_fast(ctx, op2, s2);
                goto do_fuse_cmp;
            }
            if (qjs_wasm_is_num(op1) && qjs_wasm_is_num(op2)) {
                cmp_cond = (qjs_wasm_num_to_f64(op1) != qjs_wasm_num_to_f64(op2));
                goto do_fuse_cmp;
            }
            if (t1 == t2) {
                if (likely(t1 == JS_TAG_OBJECT || t1 == JS_TAG_SYMBOL || t1 == JS_TAG_BOOL ||
                           t1 == JS_TAG_NULL || t1 == JS_TAG_UNDEFINED)) {
                    cmp_cond = (op1 != op2);
                    qjs_wasm_free_fast(ctx, op1);
                    qjs_wasm_free_fast(ctx, op2);
                    goto do_fuse_cmp;
                }
            } else if (likely(t1 != JS_TAG_STRING_ROPE && t2 != JS_TAG_STRING_ROPE &&
                              t1 != JS_TAG_BIG_INT && t2 != JS_TAG_BIG_INT &&
                              t1 != JS_TAG_SHORT_BIG_INT && t2 != JS_TAG_SHORT_BIG_INT)) {
                cmp_cond = 1;
                qjs_wasm_free_fast(ctx, op1);
                qjs_wasm_free_fast(ctx, op2);
                goto do_fuse_cmp;
            }
            goto do_strict_eq_slow;
        }
        case OP_to_object: {
            if (likely(JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT))
                continue;
            QJS_COLD_OP(OP_to_object);
            continue;
        }
        case OP_in: {
            wf->sf->cur_pc = pc;
            if (unlikely(js_operator_in(ctx, sp)))
                QJS_COLD_EXC();
            else
                sp--;
            continue;
        }
        case OP_instanceof: {
            wf->sf->cur_pc = pc;
            if (unlikely(js_operator_instanceof(ctx, sp)))
                QJS_COLD_EXC();
            else
                sp--;
            continue;
        }
        case OP_typeof: {
            JSValue op1 = sp[-1];
            JSAtom atom = js_operator_typeof(ctx, op1);
            qjs_wasm_free_fast(ctx, op1);
            JSAtomStruct *ap = rt->atom_array[atom];
            JS_REF_COUNT(ap)++;
            sp[-1] = JS_MKPTR(JS_TAG_STRING, ap);
            continue;
        }
        case OP_typeof_is_undefined: {
            JSValue op1 = sp[-1];
            int res = (js_operator_typeof(ctx, op1) == JS_ATOM_undefined);
            qjs_wasm_free_fast(ctx, op1);
            sp[-1] = JS_MKVAL(JS_TAG_BOOL, res);
            continue;
        }
        case OP_typeof_is_function: {
            JSValue op1 = sp[-1];
            int res = (js_operator_typeof(ctx, op1) == JS_ATOM_function);
            qjs_wasm_free_fast(ctx, op1);
            sp[-1] = JS_MKVAL(JS_TAG_BOOL, res);
            continue;
        }
        case OP_to_propkey2: {
            if (likely(!JS_IsUndefined(sp[-2]) && !JS_IsNull(sp[-2]))) {
                uint32_t kt = JS_VALUE_GET_TAG(sp[-1]);
                if (likely(kt == JS_TAG_INT || kt == JS_TAG_STRING || kt == JS_TAG_SYMBOL))
                    continue;
            }
            QJS_COLD_OP(OP_to_propkey2);
            continue;
        }
        case OP_lnot: {
            int res = qjs_wasm_to_bool_free(ctx, sp[-1]);
            sp[-1] = JS_MKVAL(JS_TAG_BOOL, res ? 0 : 1);
            continue;
        }
        case OP_is_undefined: {
            JSValue v = sp[-1];
            sp[-1] = JS_MKVAL(JS_TAG_BOOL, v == JS_UNDEFINED ? 1 : 0);
            qjs_wasm_free_fast(ctx, v);
            continue;
        }
        case OP_is_null: {
            JSValue v = sp[-1];
            sp[-1] = JS_MKVAL(JS_TAG_BOOL, v == JS_NULL ? 1 : 0);
            qjs_wasm_free_fast(ctx, v);
            continue;
        }
        case OP_if_false8: {
            int res = qjs_wasm_to_bool_free(ctx, *--sp);
            int32_t diff = (int8_t)pc[0];
            if (res == 0) {
                pc += diff;
                if (diff <= 0)
                    QJS_POLL_BACKEDGE();
            } else {
                pc++;
            }
            continue;
        }
        case OP_if_true8: {
            int res = qjs_wasm_to_bool_free(ctx, *--sp);
            int32_t diff = (int8_t)pc[0];
            if (res != 0) {
                pc += diff;
                if (diff <= 0)
                    QJS_POLL_BACKEDGE();
            } else {
                pc++;
            }
            continue;
        }
        case OP_if_false: {
            int res = qjs_wasm_to_bool_free(ctx, *--sp);
            int32_t diff = (int32_t)get_u32(pc);
            if (res == 0) {
                pc += diff;
                if (diff <= 0)
                    QJS_POLL_BACKEDGE();
            } else {
                pc += 4;
            }
            continue;
        }
        case OP_if_true: {
            int res = qjs_wasm_to_bool_free(ctx, *--sp);
            int32_t diff = (int32_t)get_u32(pc);
            if (res != 0) {
                pc += diff;
                if (diff <= 0)
                    QJS_POLL_BACKEDGE();
            } else {
                pc += 4;
            }
            continue;
        }
        case OP_goto8: {
            int32_t diff = (int8_t)pc[0];
            pc += diff;
            if (diff <= 0)
                QJS_POLL_BACKEDGE();
            continue;
        }
        case OP_goto16: {
            int32_t diff = get_i16(pc);
            pc += diff;
            if (diff <= 0)
                QJS_POLL_BACKEDGE();
            continue;
        }
        case OP_goto: {
            int32_t diff = (int32_t)get_u32(pc);
            pc += diff;
            if (diff <= 0)
                QJS_POLL_BACKEDGE();
            continue;
        }
        case OP_for_in_next: {
            wf->sf->cur_pc = pc;
            if (unlikely(js_for_in_next(ctx, sp)))
                QJS_COLD_EXC();
            else
                sp += 2;
            continue;
        }
        case OP_for_of_next: {
            int offset = -3 - *pc++;
            JSValue iter_obj = sp[offset];
            JSValue iter_m = sp[offset + 1];
            if (likely(JS_VALUE_GET_TAG(iter_obj) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_TAG(iter_m) == JS_TAG_OBJECT)) {
                JSObject *ip = JS_VALUE_GET_OBJ(iter_obj);
                JSObject *mp = JS_VALUE_GET_OBJ(iter_m);
                if (likely(ip->class_id == JS_CLASS_ARRAY_ITERATOR &&
                           mp->class_id == JS_CLASS_C_FUNCTION &&
                           mp->u.cfunc.cproto == JS_CFUNC_iterator_next &&
                           mp->u.cfunc.c_function.iterator_next == js_array_iterator_next)) {
                    JSArrayIteratorData *it = ip->u.array_iterator_data;
                    if (likely(it && it->kind == JS_ITERATOR_KIND_VALUE &&
                               JS_VALUE_GET_TAG(it->obj) == JS_TAG_OBJECT)) {
                        JSObject *arr = JS_VALUE_GET_OBJ(it->obj);
                        if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array &&
                                   it->idx < arr->u.array.count)) {
                            sp[0] = qjs_wasm_dup_fast(arr->u.array.u.values[it->idx++]);
                            sp[1] = JS_FALSE;
                            sp += 2;
                            continue;
                        }
                    }
                }
            }
            wf->sf->cur_pc = pc;
            if (unlikely(js_for_of_next(ctx, sp, offset)))
                QJS_COLD_EXC();
            else
                sp += 2;
            continue;
        }
        case OP_get_var: {
#ifdef QJS_PROPERTY_IC
            JSPropertyIC *ic = b->property_ic;
            if (likely(js_property_ic_is_ptr(ic) && rt->property_ic_mode == 1)) {
                uint32_t pos = (uint32_t)(pc - 1 - b->byte_code_buf) >> 2;
                if (likely(pos < ic->map_count)) {
                    uintptr_t entry = (uintptr_t)ic->map[pos];
                    if (likely(entry & 1u)) {
                        JSValue val = *(JSValue *)(entry & ~(uintptr_t)3u);
                        if (likely(!JS_IsUninitialized(val))) {
                            pc += 4;
                            *sp++ = qjs_wasm_dup_fast(val);
                            continue;
                        }
                    }
                }
            }
#endif
            QJS_COLD_OP(OP_get_var);
            continue;
        }
        case OP_put_var: {
            JSAtom atom = get_u32(pc);
            pc += 4;
            wf->sf->cur_pc = pc;
            int r = JS_SetGlobalVar(ctx, atom, sp[-1], 0);
            sp--;
            if (unlikely(r < 0))
                QJS_COLD_EXC();
            continue;
        }
        case OP_get_field: {
            JSValue obj = sp[-1];
            const uint8_t *op_pc = pc - 1;
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && js_property_ic_is_ptr(ic) &&
                           rt->property_ic_mode == 1)) {
                    uint32_t pos = (uint32_t)(op_pc - b->byte_code_buf) >> 2;
                    if (likely(pos < ic->map_count)) {
                        JSPropertyICSite *s = ic->map[pos];
                        if (likely(s != NULL && !s->megamorphic)) {
                            JSPropertyICWay *w = NULL;
                            if (likely(s->primary.shape == r->shape)) {
                                w = &s->primary;
                            } else if (s->count > 1 && s->secondary) {
                                if (s->secondary[0].shape == r->shape)
                                    w = &s->secondary[0];
                                else if (s->count > 2 && s->secondary[1].shape == r->shape)
                                    w = &s->secondary[1];
                            }
                            if (likely(w != NULL)) {
                                uint32_t k = w->kind;
                                if (likely(k == JS_IC_OWN)) {
                                    JSValue raw = r->prop[w->slot].u.value;
                                    uint8_t *npc = pc + 4;
                                    uint32_t nop = npc[0];
                                    if (nop == OP_null && qjs_wasm_debug_inactive(rt)) {
                                        uint32_t cmp_op = (uint32_t)npc[1] - (uint32_t)OP_eq;
                                        uint32_t br_op = (uint32_t)npc[2] - (uint32_t)OP_if_false8;
                                        if (cmp_op <= 3u && br_op <= 1u) {
                                            int tag = JS_VALUE_GET_TAG(raw);
                                            int is_null = -1;
                                            if (tag == JS_TAG_OBJECT) {
                                                if (!JS_VALUE_GET_OBJ(raw)->is_HTMLDDA)
                                                    is_null = 0;
                                            } else if (tag == JS_TAG_NULL) {
                                                is_null = 1;
                                            } else if (tag == JS_TAG_UNDEFINED) {
                                                is_null = (cmp_op & 2u) ? 0 : 1;
                                            } else if (tag == JS_TAG_INT || tag == JS_TAG_BOOL ||
                                                       JS_TAG_IS_FLOAT64(tag) || tag < 0) {
                                                is_null = 0;
                                            }
                                            if (is_null >= 0) {
                                                int cond = is_null ^ (int)(cmp_op & 1u);
                                                int32_t diff = (int8_t)npc[3];
                                                qjs_wasm_free_ptr_fast(ctx, obj, r);
                                                sp--;
                                                if (cond == (int)br_op) {
                                                    pc = npc + 3 + diff;
                                                    if (diff <= 0)
                                                        QJS_POLL_BACKEDGE();
                                                } else {
                                                    pc = npc + 4;
                                                }
                                                continue;
                                            }
                                        }
                                    } else if ((uint32_t)(nop - OP_if_false8) <= 1u &&
                                               qjs_wasm_debug_inactive(rt)) {
                                        int tag = JS_VALUE_GET_TAG(raw);
                                        int truthy = -1;
                                        if (tag == JS_TAG_OBJECT) {
                                            if (!JS_VALUE_GET_OBJ(raw)->is_HTMLDDA)
                                                truthy = 1;
                                        } else if (tag == JS_TAG_INT || tag == JS_TAG_BOOL) {
                                            truthy = JS_VALUE_GET_INT(raw) != 0;
                                        } else if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED) {
                                            truthy = 0;
                                        }
                                        if (truthy >= 0) {
                                            uint32_t br_op = nop - OP_if_false8;
                                            int32_t diff = (int8_t)npc[1];
                                            qjs_wasm_free_ptr_fast(ctx, obj, r);
                                            sp--;
                                            if (truthy == (int)br_op) {
                                                pc = npc + 1 + diff;
                                                if (diff <= 0)
                                                    QJS_POLL_BACKEDGE();
                                            } else {
                                                pc = npc + 2;
                                            }
                                            continue;
                                        }
                                    }
                                    JSValue val = qjs_wasm_dup_fast(raw);
                                    pc += 4;
                                    qjs_wasm_free_ptr_fast(ctx, obj, r);
                                    sp[-1] = val;
                                    continue;
                                }
                                if (likely(rt->property_ic_epoch &&
                                           w->epoch == rt->property_ic_epoch)) {
                                    if (likely(k == JS_IC_PROTO || k == JS_IC_UNSET)) {
                                        JSValue val = (k == JS_IC_UNSET)
                                                          ? JS_UNDEFINED
                                                          : qjs_wasm_dup_fast(
                                                                w->holder->prop[w->slot].u.value);
                                        pc += 4;
                                        qjs_wasm_free_ptr_fast(ctx, obj, r);
                                        sp[-1] = val;
                                        continue;
                                    }
                                    if (k == JS_IC_GETTER) {
                                        JSObject *gh = w->holder ? w->holder : r;
                                        JSObject *getter = gh->prop[w->slot].u.getset.getter;
                                        if (likely(getter != NULL &&
                                                   getter->class_id ==
                                                       JS_CLASS_BYTECODE_FUNCTION)) {
                                            JSFunctionBytecode *gb =
                                                getter->u.func.function_bytecode;
                                            if (likely(gb->func_kind == JS_FUNC_NORMAL &&
                                                       ctx->interrupt_counter > 1 &&
                                                       qjs_wasm_debug_inactive(rt))) {
                                                call_fn = JS_MKPTR(JS_TAG_OBJECT, getter);
                                                call_argc = 0;
                                                call_this = obj;
                                                call_resume_pc = pc + 4;
                                                call_free_count = 1u;
                                                call_is_tail = QJS_WASM_CALL_GETTER;
                                                goto do_arena_accessor;
                                            }
                                        }
                                    } else if ((k == JS_IC_GETTER_FIELD ||
                                                k == JS_IC_GETTER_BOOL) &&
                                               js_ic_inline_getter_allowed(rt) &&
                                               ctx->interrupt_counter > 2
#ifdef ENABLE_DUMPS
                                               && !rt->dump_flags
#endif
                                    ) {
                                        if (k == JS_IC_GETTER_FIELD) {
                                            JSValue gv = r->prop[w->slot].u.value;
                                            if (likely(!JS_IsUninitialized(gv))) {
                                                JSValue val = qjs_wasm_dup_fast(gv);
                                                ctx->interrupt_counter--;
                                                pc += 4;
                                                qjs_wasm_free_ptr_fast(ctx, obj, r);
                                                sp[-1] = val;
                                                continue;
                                            }
                                        } else {
                                            ctx->interrupt_counter--;
                                            pc += 4;
                                            qjs_wasm_free_ptr_fast(ctx, obj, r);
                                            sp[-1] = JS_NewBool(ctx, w->slot != 0);
                                            continue;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
#endif
            JSAtom atom = get_u32(pc);
            pc += 4;
            JSValue val = qjs_wasm_get_field_miss(ctx, b, wf->sf, op_pc, obj, atom);
            qjs_wasm_free_fast(ctx, obj);
            sp[-1] = val;
            if (unlikely(JS_IsException(val)))
                QJS_COLD_EXC();
            continue;
        }
        case OP_get_field2: {
            JSValue obj = sp[-1];
            const uint8_t *op_pc = pc - 1;
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && js_property_ic_is_ptr(ic) &&
                           rt->property_ic_mode == 1)) {
                    uint32_t pos = (uint32_t)(op_pc - b->byte_code_buf) >> 2;
                    if (likely(pos < ic->map_count)) {
                        JSPropertyICSite *s = ic->map[pos];
                        if (likely(s != NULL && !s->megamorphic)) {
                            JSPropertyICWay *w = NULL;
                            if (likely(s->primary.shape == r->shape)) {
                                w = &s->primary;
                            } else if (s->count > 1 && s->secondary) {
                                if (s->secondary[0].shape == r->shape)
                                    w = &s->secondary[0];
                                else if (s->count > 2 && s->secondary[1].shape == r->shape)
                                    w = &s->secondary[1];
                            }
                            if (likely(w != NULL)) {
                                uint32_t k = w->kind;
                                if (k == JS_IC_OWN) {
                                    pc += 4;
                                    *sp++ = qjs_wasm_dup_fast(r->prop[w->slot].u.value);
                                    continue;
                                }
                                if (likely(rt->property_ic_epoch &&
                                           w->epoch == rt->property_ic_epoch &&
                                           (k == JS_IC_PROTO || k == JS_IC_UNSET))) {
                                    pc += 4;
                                    *sp++ =
                                        (k == JS_IC_UNSET)
                                            ? JS_UNDEFINED
                                            : qjs_wasm_dup_fast(w->holder->prop[w->slot].u.value);
                                    continue;
                                }
                            }
                        }
                    }
                }
            }
#endif
            JSAtom atom = get_u32(pc);
            pc += 4;
            JSValue val = qjs_wasm_get_field_miss(ctx, b, wf->sf, op_pc, obj, atom);
            if (unlikely(JS_IsException(val)))
                QJS_COLD_EXC();
            else
                *sp++ = val;
            continue;
        }
        case OP_define_field: {
            JSValue obj = sp[-2];
            const uint8_t *op_pc = pc - 1;
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && r->class_id == JS_CLASS_OBJECT &&
                           js_property_ic_is_ptr(ic) && rt->property_ic_mode == 1)) {
                    uint32_t pos = (uint32_t)(op_pc - b->byte_code_buf) >> 2;
                    if (likely(pos < ic->map_count)) {
                        JSPropertyICSite *s = ic->map[pos];
                        if (likely(s != NULL && s->primary.shape == r->shape &&
                                   s->primary.kind == JS_IC_TRANSITION && rt->property_ic_epoch &&
                                   s->primary.epoch == rt->property_ic_epoch && r->extensible &&
                                   !r->is_prototype && r->prop != NULL)) {
                            JSShape *old = r->shape;
                            r->prop[s->primary.slot].u.value = sp[-1];
                            r->shape = js_dup_shape(s->primary.transition);
                            js_free_shape(rt, old);
                            pc += 4;
                            sp--;
                            continue;
                        }
                    }
                }
            }
#endif
            JSAtom atom = get_u32(pc);
            pc += 4;
            int ret = qjs_wasm_define_field_miss(ctx, b, wf->sf, op_pc, obj, atom, sp[-1]);
            sp--;
            if (unlikely(ret < 0))
                QJS_COLD_EXC();
            continue;
        }
        case OP_put_field: {
            JSValue obj = sp[-2];
            const uint8_t *op_pc = pc - 1;
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && js_property_ic_is_ptr(ic) &&
                           rt->property_ic_mode == 1)) {
                    uint32_t pos = (uint32_t)(op_pc - b->byte_code_buf) >> 2;
                    if (likely(pos < ic->map_count)) {
                        JSPropertyICSite *s = ic->map[pos];
                        if (likely(s != NULL && !s->megamorphic)) {
                            JSPropertyICWay *w = NULL;
                            if (likely(s->primary.shape == r->shape)) {
                                w = &s->primary;
                            } else if (s->count > 1 && s->secondary) {
                                if (s->secondary[0].shape == r->shape)
                                    w = &s->secondary[0];
                                else if (s->count > 2 && s->secondary[1].shape == r->shape)
                                    w = &s->secondary[1];
                            }
                            if (likely(w != NULL)) {
                                if (likely(w->kind == JS_IC_REPLACE)) {
                                    pc += 4;
                                    qjs_wasm_set_value_fast(ctx, &r->prop[w->slot].u.value, sp[-1]);
                                    qjs_wasm_free_ptr_fast(ctx, obj, r);
                                    sp -= 2;
                                    continue;
                                }
                                if (likely(w->kind == JS_IC_TRANSITION && rt->property_ic_epoch &&
                                           w->epoch == rt->property_ic_epoch && r->extensible &&
                                           !r->is_prototype && r->prop != NULL)) {
                                    JSShape *old = r->shape;
                                    r->shape = js_dup_shape(w->transition);
                                    r->prop[w->slot].u.value = sp[-1];
                                    js_free_shape(rt, old);
                                    pc += 4;
                                    qjs_wasm_free_ptr_fast(ctx, obj, r);
                                    sp -= 2;
                                    continue;
                                }
                                if (w->kind == JS_IC_SETTER && rt->property_ic_epoch &&
                                    w->epoch == rt->property_ic_epoch) {
                                    JSObject *sh = w->holder ? w->holder : r;
                                    JSObject *setter = sh->prop[w->slot].u.getset.setter;
                                    if (likely(setter != NULL &&
                                               setter->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                                        JSFunctionBytecode *sb = setter->u.func.function_bytecode;
                                        if (likely(sb->func_kind == JS_FUNC_NORMAL &&
                                                   ctx->interrupt_counter > 1 &&
                                                   qjs_wasm_debug_inactive(rt))) {
                                            call_fn = JS_MKPTR(JS_TAG_OBJECT, setter);
                                            call_argc = 1;
                                            call_this = obj;
                                            call_resume_pc = pc + 4;
                                            call_free_count = 2u;
                                            call_is_tail = QJS_WASM_CALL_SETTER;
                                            goto do_arena_accessor;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
#endif
            JSAtom atom = get_u32(pc);
            pc += 4;
            int ret = qjs_wasm_put_field_miss(ctx, b, wf->sf, op_pc, obj, atom, sp[-1]);
            qjs_wasm_free_fast(ctx, obj);
            sp -= 2;
            if (unlikely(ret < 0))
                QJS_COLD_EXC();
            continue;
        }
        case OP_get_array_el: {
            JSValue obj = sp[-2], iv = sp[-1];
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && qjs_wasm_is_int(iv))) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                int32_t sidx = (int32_t)iv;
                uint32_t idx = (uint32_t)sidx;
                uint32_t cid = p->class_id;
                if (likely(idx < p->u.array.count)) {
                    if (likely(cid == JS_CLASS_ARRAY)) {
                        JSValue val = qjs_wasm_dup_fast(p->u.array.u.values[idx]);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp[-2] = val;
                        sp--;
                        continue;
                    }
                    if (cid == JS_CLASS_INT32_ARRAY) {
                        JSValue val = qjs_wasm_box_int(p->u.array.u.int32_ptr[idx]);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp[-2] = val;
                        sp--;
                        continue;
                    }
                    if (cid == JS_CLASS_UINT8_ARRAY || cid == JS_CLASS_UINT8C_ARRAY) {
                        JSValue val = qjs_wasm_box_int((int32_t)p->u.array.u.uint8_ptr[idx]);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp[-2] = val;
                        sp--;
                        continue;
                    }
                    if (cid == JS_CLASS_FLOAT64_ARRAY) {
                        JSValue val = __JS_NewFloat64(p->u.array.u.double_ptr[idx]);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp[-2] = val;
                        sp--;
                        continue;
                    }
                }
                if (cid == JS_CLASS_OBJECT && !p->is_exotic && sidx >= 0) {
                    JSProperty *pr = qjs_wasm_find_own_data_prop(p, __JS_AtomFromUInt32(idx));
                    if (likely(pr != NULL)) {
                        JSValue val = qjs_wasm_dup_fast(pr->u.value);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp[-2] = val;
                        sp--;
                        continue;
                    }
                }
            }
            wf->sf->cur_pc = pc;
            JSValue val = JS_GetPropertyValue(ctx, obj, iv);
            qjs_wasm_free_fast(ctx, obj);
            sp[-2] = val;
            sp--;
            if (unlikely(JS_IsException(val)))
                QJS_COLD_EXC();
            continue;
        }
        case OP_get_array_el2: {
            JSValue obj = sp[-2], iv = sp[-1];
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && qjs_wasm_is_int(iv))) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                int32_t sidx = (int32_t)iv;
                uint32_t idx = (uint32_t)sidx;
                uint32_t cid = p->class_id;
                if (likely(cid == JS_CLASS_ARRAY && idx < p->u.array.count)) {
                    sp[-1] = qjs_wasm_dup_fast(p->u.array.u.values[idx]);
                    continue;
                }
                if (cid == JS_CLASS_OBJECT && !p->is_exotic && sidx >= 0) {
                    JSProperty *pr = qjs_wasm_find_own_data_prop(p, __JS_AtomFromUInt32(idx));
                    if (likely(pr != NULL)) {
                        sp[-1] = qjs_wasm_dup_fast(pr->u.value);
                        continue;
                    }
                }
            }
            wf->sf->cur_pc = pc;
            JSValue val = JS_GetPropertyValue(ctx, obj, iv);
            sp[-1] = val;
            if (unlikely(JS_IsException(val)))
                QJS_COLD_EXC();
            continue;
        }
        case OP_put_array_el: {
            JSValue obj = sp[-3], iv = sp[-2], val = sp[-1];
            if (likely(qjs_wasm_is_int(iv) && JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                uint32_t idx = (uint32_t)(int32_t)iv;
                uint32_t cid = p->class_id;
                if (likely(idx < (uint32_t)p->u.array.count)) {
                    if (likely(cid == JS_CLASS_ARRAY)) {
                        qjs_wasm_set_value_fast(ctx, &p->u.array.u.values[idx], val);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp -= 3;
                        continue;
                    }
                    if (cid == JS_CLASS_INT32_ARRAY && qjs_wasm_is_int(val) &&
                        !typed_array_is_immutable(p)) {
                        p->u.array.u.int32_ptr[idx] = (int32_t)val;
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp -= 3;
                        continue;
                    }
                    if (cid == JS_CLASS_UINT8_ARRAY && qjs_wasm_is_int(val) &&
                        !typed_array_is_immutable(p)) {
                        p->u.array.u.uint8_ptr[idx] = (uint8_t)(int32_t)val;
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp -= 3;
                        continue;
                    }
                    if (cid == JS_CLASS_FLOAT64_ARRAY && qjs_wasm_is_num(val) &&
                        !typed_array_is_immutable(p)) {
                        p->u.array.u.double_ptr[idx] = qjs_wasm_num_to_f64(val);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp -= 3;
                        continue;
                    }
                } else if (likely(cid == JS_CLASS_ARRAY && idx == (uint32_t)p->u.array.count &&
                                  p->fast_array && p->extensible &&
                                  p->shape->proto ==
                                      JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) &&
                                  ctx->std_array_prototype &&
                                  qjs_wasm_is_int(p->prop[0].u.value))) {
                    uint32_t new_len = idx + 1u;
                    uint32_t array_len = (uint32_t)(int32_t)p->prop[0].u.value;
                    if (likely(new_len <= p->u.array.u1.size &&
                               (new_len <= array_len ||
                                (get_shape_prop(p->shape)[0].flags & JS_PROP_WRITABLE)))) {
                        p->u.array.u.values[idx] = val;
                        p->u.array.count = new_len;
                        if (new_len > array_len)
                            p->prop[0].u.value = qjs_wasm_box_int((int32_t)new_len);
                        qjs_wasm_free_ptr_fast(ctx, obj, p);
                        sp -= 3;
                        continue;
                    }
                }
            }
            wf->sf->cur_pc = pc;
            int ret = JS_SetPropertyValue(ctx, obj, iv, val, JS_PROP_THROW_STRICT);
            qjs_wasm_free_fast(ctx, obj);
            sp -= 3;
            if (unlikely(ret < 0))
                QJS_COLD_EXC();
            continue;
        }
        case OP_define_array_el: {
            JSValue obj = sp[-3], iv = sp[-2], val = sp[-1];
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                if (likely(qjs_wasm_is_int(iv) && p->class_id == JS_CLASS_ARRAY && p->fast_array &&
                           p->extensible && (uint32_t)(int32_t)iv == p->u.array.count &&
                           p->u.array.count < p->u.array.u1.size &&
                           p->u.array.count < (uint32_t)INT32_MAX &&
                           qjs_wasm_is_int(p->prop[0].u.value) &&
                           (uint32_t)(int32_t)p->prop[0].u.value == p->u.array.count &&
                           (get_shape_prop(p->shape)[0].flags &
                            (JS_PROP_TMASK | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE)) {
                    uint32_t idx = p->u.array.count;
                    p->u.array.u.values[idx] = val;
                    idx++;
                    p->u.array.count = idx;
                    p->prop[0].u.value = qjs_wasm_box_int((int32_t)idx);
                    sp--;
                    continue;
                }
            }
            wf->sf->cur_pc = pc;
            int ret = JS_DefinePropertyValueValue(ctx, obj, qjs_wasm_dup_fast(iv), val,
                                                  JS_PROP_C_W_E | JS_PROP_THROW);
            sp--;
            if (unlikely(ret < 0))
                QJS_COLD_EXC();
#ifdef QJS_HAS_DYN_TRANS_SHAPE_CACHE
            else if (JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
                     JS_VALUE_GET_OBJ(obj)->class_id == JS_CLASS_OBJECT)
                qjs_retain_dyn_trans_shape(ctx, JS_VALUE_GET_OBJ(obj)->shape);
#endif
            continue;
        }
        case OP_get_length: {
            JSValue obj = sp[-1];
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                if (likely(p->class_id == JS_CLASS_ARRAY &&
                           !(get_shape_prop(p->shape)[0].flags & JS_PROP_TMASK))) {
                    JSValue len = qjs_wasm_dup_fast(p->prop[0].u.value);
                    qjs_wasm_free_ptr_fast(ctx, obj, p);
                    sp[-1] = len;
                    continue;
                }
#if QJS_ENABLE_NATIVE_LENGTH_CACHE
                if (likely(!p->is_exotic && rt->property_ic_mode == 1 &&
                           rt->property_ic_mega_epoch != 0
#ifdef ENABLE_DUMPS
                           && !rt->dump_flags
#endif
                           && ctx->interrupt_counter > 2)) {
                    QjsLengthCacheEntry *tab =
                        (QjsLengthCacheEntry *)rt->fast_cache_slots[QJS_LENGTH_CACHE_SLOT];
                    if (likely(tab != NULL)) {
                        QjsLengthCacheEntry *e = &tab[((uintptr_t)p->shape >> 6) & 63u];
                        if (likely(e->shape == p->shape &&
                                   e->mega_epoch == rt->property_ic_mega_epoch && e->ctx == ctx)) {
                            if (likely(e->kind == 2u)) {
                                JSValue lv =
                                    ((const JSProperty *)((const char *)p->prop + e->payload))
                                        ->u.value;
                                if (likely(qjs_wasm_is_num(lv))) {
                                    ctx->interrupt_counter--;
                                    qjs_wasm_free_ptr_fast(ctx, obj, p);
                                    sp[-1] = lv;
                                    continue;
                                }
                            } else if (e->kind == 3u) {
                                ctx->interrupt_counter--;
                                qjs_wasm_free_ptr_fast(ctx, obj, p);
                                sp[-1] = qjs_wasm_box_int(e->payload);
                                continue;
                            }
                        }
                    }
                }
#endif
            }
            if (JS_VALUE_GET_TAG(obj) == JS_TAG_STRING) {
                JSString *s = JS_VALUE_GET_STRING(obj);
                JSValue len = qjs_wasm_box_int((int32_t)s->len);
                qjs_wasm_free_ptr_fast(ctx, obj, s);
                sp[-1] = len;
                continue;
            }
            wf->sf->cur_pc = pc;
            JSValue val = JS_GetProperty(ctx, obj, JS_ATOM_length);
            qjs_wasm_free_fast(ctx, obj);
            sp[-1] = val;
            if (unlikely(JS_IsException(val)))
                QJS_COLD_EXC();
            continue;
        }
        case OP_call0:
        case OP_call1:
        case OP_call2:
        case OP_call3:
            call_argc = (int)op - OP_call0;
            call_this = JS_UNDEFINED;
            call_resume_pc = pc;
            call_free_count = (uint32_t)call_argc + 1u;
            call_slow_op = op;
            call_is_tail = 0;
            goto do_arena_call;
        case OP_call:
            call_argc = get_u16(pc);
            call_this = JS_UNDEFINED;
            call_resume_pc = pc + 2;
            call_free_count = (uint32_t)call_argc + 1u;
            call_slow_op = OP_call;
            call_is_tail = 0;
            goto do_arena_call;
        case OP_tail_call:
            call_argc = get_u16(pc);
            call_this = JS_UNDEFINED;
            call_resume_pc = pc + 2;
            call_free_count = (uint32_t)call_argc + 1u;
            call_slow_op = OP_tail_call;
            call_is_tail = 1;
            goto do_arena_call;
        case OP_call_method:
            call_argc = get_u16(pc);
            call_this = sp[-2 - call_argc];
            call_resume_pc = pc + 2;
            call_free_count = (uint32_t)call_argc + 2u;
            call_slow_op = OP_call_method;
            call_is_tail = 0;
            goto do_arena_call;
        case OP_tail_call_method:
            call_argc = get_u16(pc);
            call_this = sp[-2 - call_argc];
            call_resume_pc = pc + 2;
            call_free_count = (uint32_t)call_argc + 2u;
            call_slow_op = OP_tail_call_method;
            call_is_tail = 1;
            goto do_arena_call;
        case OP_call_constructor: {
            int argc_c = get_u16(pc);
            pc += 2;
            JSValue *cargv = sp - argc_c;
            wf->sf->cur_pc = pc;
            JSValue rv =
                JS_CallConstructorInternal(ctx, cargv[-2], cargv[-1], argc_c, vc(cargv), 0);
            if (unlikely(JS_IsException(rv))) {
                QJS_COLD_EXC();
                continue;
            }
            JSValue *fp = cargv - 2;
            for (JSValue *pp = fp; pp < sp; pp++)
                qjs_wasm_free_fast(ctx, *pp);
            sp = fp;
            *sp++ = rv;
            continue;
        }
        case OP_return:
            ret_val = *--sp;
            goto do_return_val;
        case OP_return_undef:
            ret_val = JS_UNDEFINED;
            goto do_return_val;
        case OP_yield:
            wf->sf->cur_pc = pc;
            wf->sf->cur_sp = sp;
            rt->current_stack_frame = wf->sf->prev_frame;
            return qjs_wasm_box_int(FUNC_RET_YIELD);
        case OP_yield_star:
        case OP_async_yield_star:
            wf->sf->cur_pc = pc;
            wf->sf->cur_sp = sp;
            rt->current_stack_frame = wf->sf->prev_frame;
            return qjs_wasm_box_int(FUNC_RET_YIELD_STAR);
        case OP_return_async:
        case OP_initial_yield:
            wf->sf->cur_pc = pc;
            wf->sf->cur_sp = sp;
            rt->current_stack_frame = wf->sf->prev_frame;
            return JS_UNDEFINED;
        default:
            QJS_COLD_OP(op);
            continue;
        }

    do_fuse_cmp:;
        {
            uint32_t nop = pc[0];
            if (likely(nop == OP_if_false8)) {
                int32_t diff = (int8_t)pc[1];
                sp -= 2;
                if (!cmp_cond) {
                    pc += 1 + diff;
                    if (diff <= 0)
                        QJS_POLL_BACKEDGE();
                } else {
                    pc += 2;
                }
                goto qjs_next_op;
            }
            if (nop == OP_if_false) {
                int32_t diff = (int32_t)get_u32(pc + 1);
                sp -= 2;
                if (!cmp_cond) {
                    pc += 1 + diff;
                    if (diff <= 0)
                        QJS_POLL_BACKEDGE();
                } else {
                    pc += 5;
                }
                goto qjs_next_op;
            }
            if (nop == OP_if_true8) {
                int32_t diff = (int8_t)pc[1];
                sp -= 2;
                if (cmp_cond) {
                    pc += 1 + diff;
                    if (diff <= 0)
                        QJS_POLL_BACKEDGE();
                } else {
                    pc += 2;
                }
                goto qjs_next_op;
            }
            if (nop == OP_if_true) {
                int32_t diff = (int32_t)get_u32(pc + 1);
                sp -= 2;
                if (cmp_cond) {
                    pc += 1 + diff;
                    if (diff <= 0)
                        QJS_POLL_BACKEDGE();
                } else {
                    pc += 5;
                }
                goto qjs_next_op;
            }
            sp[-2] = JS_MKVAL(JS_TAG_BOOL, cmp_cond ? 1 : 0);
            sp--;
            goto qjs_next_op;
        }

    do_poll_slow:;
        {
#if QJS_WASM_JIT_ACTIVE
            if (unlikely(qjs_wjit_fast_gate(wf->rt) && b->wjit_state != QJS_WJIT_DECLINED))
                goto do_wjit_poll_osr;
#endif
            /* pc points to the first byte of the jump target opcode; QuickJS's
             * build_backtrace / hard-unwind convention expects sf->cur_pc past the
             * active opcode byte so (cur_pc - 1) resolves to the loop target line. */
            uint8_t *poll_pc = (pc < b->byte_code_buf + b->byte_code_len) ? pc + 1 : pc;
            wf->sf->cur_pc = poll_pc;
            int prc = qjs_wasm_poll_slow(ctx);
            if (unlikely(prc == 1)) {
                pc = poll_pc;
                QJS_COLD_EXC();
                goto qjs_next_op;
            }
            if (prc == 2) {
                wf->cur_pc = pc;
                wf->cur_sp = sp;
                qjs_wasm_next_wf = wf;
                return JS_UNINITIALIZED;
            }
            goto qjs_next_op;
        }

    do_arena_call:;
        {
            JSValue *cargv = sp - call_argc;
            JSValue fn = cargv[-1];
            if (likely(JS_VALUE_GET_TAG(fn) == JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(fn);
                uint32_t cid = p->class_id;
                if (likely(cid == JS_CLASS_BYTECODE_FUNCTION)) {
                    JSFunctionBytecode *cb = p->u.func.function_bytecode;
                    if (likely(cb->func_kind == JS_FUNC_NORMAL && ctx->interrupt_counter > 1 &&
                               qjs_wasm_debug_inactive(rt))) {
                        call_fn = fn;
                        goto do_arena_accessor;
                    }
                } else if (likely(cid == JS_CLASS_C_FUNCTION && ctx->interrupt_counter > 1)) {
                    if (p->u.cfunc.cproto == JS_CFUNC_generic &&
                        p->u.cfunc.c_function.generic == js_function_call &&
                        JS_VALUE_GET_TAG(call_this) == JS_TAG_OBJECT &&
                        qjs_wasm_debug_inactive(rt)) {
                        JSObject *tp = JS_VALUE_GET_OBJ(call_this);
                        if (likely(tp->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                            JSFunctionBytecode *tcb = tp->u.func.function_bytecode;
                            if (likely(tcb->func_kind == JS_FUNC_NORMAL &&
                                       tcb->byte_code_buf != NULL)) {
                                call_fn = call_this;
                                if (call_argc > 0) {
                                    call_this = cargv[0];
                                    call_argc--;
                                } else {
                                    call_this = JS_UNDEFINED;
                                }
                                goto do_arena_accessor;
                            }
                        }
                    }
                    ctx->interrupt_counter--;
#ifdef QJS_WASM_PROFILE_COLD
                    QJS_WASM_PROF_INC(qjs_wasm_prof_c_calls);
#endif
                    pc = call_resume_pc;
                    wf->sf->cur_pc = pc;
                    JSValue rv = js_call_c_function(ctx, fn, call_this, call_argc, vc(cargv), 0);
                    if (unlikely(JS_IsException(rv))) {
                        QJS_COLD_EXC();
                        goto qjs_next_op;
                    }
                    JSValue *fp = sp - call_free_count;
                    for (JSValue *pp = fp; pp < sp; pp++)
                        qjs_wasm_free_fast(ctx, *pp);
                    sp = fp;
                    if (unlikely(call_is_tail)) {
                        ret_val = rv;
                        goto do_return_val;
                    }
                    *sp++ = rv;
                    goto qjs_next_op;
                }
            }
#ifdef QJS_WASM_PROFILE_COLD
            QJS_WASM_PROF_INC(qjs_wasm_prof_call_misses);
#endif
            QJS_COLD_OP(call_slow_op);
            goto qjs_next_op;
        }

    do_arena_accessor:;
        {
            JSValue *cargv = sp - call_argc;
            JSValue fn = call_fn;
            JSObject *p = JS_VALUE_GET_OBJ(fn);
            JSFunctionBytecode *cb = p->u.func.function_bytecode;
            if (unlikely(!cb->byte_code_buf))
                goto do_arena_accessor_decline;
            int arg_alloc = (call_argc < cb->arg_count) ? cb->arg_count : 0;
            size_t wf_b = (sizeof(QJSWasmFrame) + 7u) & ~7u;
            size_t sf_b = (sizeof(JSStackFrame) + 7u) & ~7u;
            size_t vl_b = sizeof(JSValue) * (size_t)(arg_alloc + cb->var_count + cb->stack_size);
            size_t rf_b = ((sizeof(JSVarRef *) * (size_t)cb->var_ref_count) + 7u) & ~7u;
            size_t tot = wf_b + sf_b + vl_b + rf_b;
            uint8_t *mark = qjs_wasm_arena_ptr;
            size_t arena_used = (size_t)(mark - qjs_wasm_arena_buf) + tot;
            size_t stack_limit = rt->stack_size;
            if (unlikely(stack_limit != 0 && arena_used > stack_limit)) {
                if (call_is_tail == QJS_WASM_CALL_TAIL) {
#ifdef QJS_WASM_PROFILE_COLD
                    QJS_WASM_PROF_INC(qjs_wasm_prof_call_misses);
#endif
                    QJS_COLD_OP(call_slow_op);
                    goto qjs_next_op;
                }
                pc = call_resume_pc;
                wf->sf->cur_pc = call_resume_pc;
                JS_ThrowStackOverflow(ctx);
                QJS_COLD_EXC();
                goto qjs_next_op;
            }
            if (likely(tot <= (size_t)((qjs_wasm_arena_buf + QJS_WASM_ARENA_BYTES) - mark))) {
                ctx->interrupt_counter--;
                if (unlikely(call_is_tail >= QJS_WASM_CALL_GETTER))
                    JS_REF_COUNT(p)++;
#ifdef QJS_WASM_PROFILE_COLD
                QJS_WASM_PROF_INC(qjs_wasm_prof_arena_calls);
#endif
                qjs_wasm_arena_ptr = mark + tot;
                QJSWasmFrame *cwf = (QJSWasmFrame *)mark;
                JSStackFrame *csf = (JSStackFrame *)(mark + wf_b);
                JSValue *lbuf = (JSValue *)(mark + wf_b + sf_b);
                JSValue *abuf = cargv;
                if (unlikely(arg_alloc != 0)) {
                    int k;
                    abuf = lbuf;
                    for (k = 0; k < call_argc; k++)
                        abuf[k] = qjs_wasm_dup_fast(cargv[k]);
                    for (; k < arg_alloc; k++)
                        abuf[k] = JS_UNDEFINED;
                }
                JSValue *vbuf = lbuf + arg_alloc;
                if (cb->var_count != 0) {
                    for (int k = 0; k < cb->var_count; k++)
                        vbuf[k] = JS_UNDEFINED;
                }
                JSValue *sbuf = vbuf + cb->var_count;
                JSVarRef **vrefs = (JSVarRef **)(sbuf + cb->stack_size);
                if (unlikely(cb->var_ref_count != 0)) {
                    for (int k = 0; k < cb->var_ref_count; k++)
                        vrefs[k] = NULL;
                }
                wf->sf->cur_pc = call_resume_pc;
                csf->prev_frame = rt->current_stack_frame;
                csf->cur_func = unsafe_unconst(fn);
                csf->arg_buf = abuf;
                csf->var_buf = vbuf;
                csf->var_refs = vrefs;
                csf->cur_pc = NULL;
                csf->cur_sp = NULL;
                csf->cur_gc_obj = NULL;
                csf->arg_count = arg_alloc ? arg_alloc : call_argc;
                csf->var_ref_count = cb->var_ref_count;
                csf->is_strict_mode = cb->is_strict_mode;
                csf->is_constructor = 0;
                rt->current_stack_frame = csf;
                cwf->rt = rt;
                cwf->ctx = cb->realm;
                cwf->caller_ctx = ctx;
                cwf->b = cb;
                cwf->sf = csf;
                cwf->local_buf = lbuf;
                cwf->stack_buf = sbuf;
                cwf->var_buf = vbuf;
                cwf->arg_buf = abuf;
                cwf->var_refs = p->u.func.var_refs;
                cwf->argv = vc(cargv);
                cwf->func_obj = fn;
                cwf->this_obj = call_this;
                cwf->new_target = JS_UNDEFINED;
                cwf->ret_val = JS_UNDEFINED;
                cwf->argc = call_argc;
                cwf->flags = 0;
                cwf->arg_allocated_size = arg_alloc;
                cwf->cur_pc = cb->byte_code_buf;
                cwf->cur_sp = sbuf;
                cwf->caller_wf = wf;
                cwf->caller_pc = call_resume_pc;
                cwf->caller_sp = sp;
                cwf->arena_mark = mark;
                cwf->caller_free_count = call_free_count;
                cwf->caller_is_tail = call_is_tail;
                ctx = cb->realm;
                b = cb;
                var_buf = vbuf;
                arg_buf = abuf;
                var_refs = p->u.func.var_refs;
                pc = cb->byte_code_buf;
                sp = sbuf;
                wf = cwf;
#if QJS_WASM_JIT_ACTIVE
                if (unlikely(qjs_wjit_fast_gate(wf->rt) && b->wjit_state != QJS_WJIT_DECLINED))
                    goto do_wjit_arena_entry;
#endif
                goto qjs_enter_frame;
            }
        do_arena_accessor_decline:;
            if (call_is_tail < QJS_WASM_CALL_GETTER) {
#ifdef QJS_WASM_PROFILE_COLD
                QJS_WASM_PROF_INC(qjs_wasm_prof_call_misses);
#endif
                QJS_COLD_OP(call_slow_op);
                goto qjs_next_op;
            }
            if (call_is_tail == QJS_WASM_CALL_GETTER) {
                const uint8_t *op_pc = pc - 1;
                JSValue obj = sp[-1];
                JSAtom atom = get_u32(pc);
                pc += 4;
                JSValue val = qjs_wasm_get_field_miss(ctx, b, wf->sf, op_pc, obj, atom);
                qjs_wasm_free_fast(ctx, obj);
                sp[-1] = val;
                if (unlikely(JS_IsException(val)))
                    QJS_COLD_EXC();
                goto qjs_next_op;
            }
            {
                const uint8_t *op_pc = pc - 1;
                JSValue obj = sp[-2];
                JSAtom atom = get_u32(pc);
                pc += 4;
                int ret = qjs_wasm_put_field_miss(ctx, b, wf->sf, op_pc, obj, atom, sp[-1]);
                qjs_wasm_free_fast(ctx, obj);
                sp -= 2;
                if (unlikely(ret < 0))
                    QJS_COLD_EXC();
                goto qjs_next_op;
            }
        }

    do_return_val:;
        {
            for (;;) {
                QJSWasmFrame *caller = wf->caller_wf;
                JSStackFrame *sf = wf->sf;
                if (likely(caller != NULL && sf->var_ref_count == 0)) {
                    if (wf->local_buf < sp) {
                        for (JSValue *pval = wf->local_buf; pval < sp; pval++)
                            qjs_wasm_free_fast(ctx, *pval);
                    }
                    uint8_t mode = wf->caller_is_tail;
                    if (unlikely(mode >= QJS_WASM_CALL_GETTER))
                        qjs_wasm_free_fast(ctx, wf->func_obj);
                    rt->current_stack_frame = sf->prev_frame;
                    uint8_t *caller_pc = wf->caller_pc;
                    JSValue *caller_sp = wf->caller_sp;
                    uint32_t free_count = wf->caller_free_count;
                    qjs_wasm_arena_ptr = wf->arena_mark;

                    wf = caller;
                    ctx = wf->ctx;
                    b = wf->b;
                    var_buf = wf->var_buf;
                    arg_buf = wf->arg_buf;
                    var_refs = wf->var_refs;
                    pc = caller_pc;
                    sp = caller_sp;
                    if (unlikely(mode == QJS_WASM_CALL_TAIL))
                        continue;
                    JSValue *fp = caller_sp - free_count;
                    for (JSValue *p = fp; p < caller_sp; p++)
                        qjs_wasm_free_fast(ctx, *p);
                    sp = fp;
                    if (unlikely(mode == QJS_WASM_CALL_SETTER))
                        qjs_wasm_free_fast(ctx, ret_val);
                    else
                        *sp++ = ret_val;
#if QJS_WASM_JIT_ACTIVE
                    if (unlikely(qjs_wjit_fast_gate(wf->rt) && b->wjit_state == QJS_WJIT_COLD &&
                                 ctx->interrupt_counter > 64))
                        ctx->interrupt_counter = 64;
#endif
                    goto qjs_next_op;
                }
                QJS_COLD_DONE(ret_val);
                goto qjs_next_op;
            }
        }

    do_binary_arith_slow:;
        {
            wf->sf->cur_pc = pc;
            if (unlikely(js_binary_arith_slow(ctx, sp, (OPCodeEnum)op)))
                goto do_cold_exc;
            sp--;
            goto qjs_next_op;
        }

    do_binary_logic_slow:;
        {
            wf->sf->cur_pc = pc;
            if (unlikely(js_binary_logic_slow(ctx, sp, (OPCodeEnum)op)))
                goto do_cold_exc;
            sp--;
            goto qjs_next_op;
        }

    do_unary_arith_slow:;
        {
            wf->sf->cur_pc = pc;
            if (unlikely(js_unary_arith_slow(ctx, sp, (OPCodeEnum)op)))
                goto do_cold_exc;
            goto qjs_next_op;
        }

    do_post_inc_slow:;
        {
            wf->sf->cur_pc = pc;
            if (unlikely(js_post_inc_slow(ctx, sp, (OPCodeEnum)op)))
                goto do_cold_exc;
            sp++;
            goto qjs_next_op;
        }

    do_relational_slow:;
        {
            wf->sf->cur_pc = pc;
            if (unlikely(js_relational_slow(ctx, sp, (OPCodeEnum)op)))
                goto do_cold_exc;
            sp--;
            goto qjs_next_op;
        }

    do_eq_slow:;
        {
            wf->sf->cur_pc = pc;
            if (unlikely(js_eq_slow(ctx, sp, op == OP_neq)))
                goto do_cold_exc;
            sp--;
            goto qjs_next_op;
        }

    do_strict_eq_slow:;
        {
            wf->sf->cur_pc = pc;
            js_strict_eq_slow(ctx, sp, op == OP_strict_neq);
            sp--;
            goto qjs_next_op;
        }

    do_cold_op:;
        {
            QJS_WASM_PROF_COLD_HIT(cold_op);
            wf->cur_pc = pc;
            wf->cur_sp = sp;
            int _rc = qjs_wasm_cold_step(wf, cold_op);
            if (unlikely(_rc != QJS_WASM_STEP_CONTINUE)) {
                wf = qjs_wasm_next_wf;
                if (_rc == QJS_WASM_STEP_RETURN)
                    return wf->ret_val;
                ctx = wf->ctx;
                b = wf->b;
                var_buf = wf->var_buf;
                arg_buf = wf->arg_buf;
                var_refs = wf->var_refs;
            }
            uint32_t _ctick = ++qjs_wasm_cold_ticks;
            if (unlikely((_ctick & (_ctick - 1u)) == 0u)) {
                qjs_wasm_next_wf = wf;
                return JS_UNINITIALIZED;
            }
            pc = wf->cur_pc;
            sp = wf->cur_sp;
            goto qjs_next_op;
        }

    do_cold_exc:;
        {
            wf->cur_pc = pc;
            wf->cur_sp = sp;
            int _rc = qjs_wasm_cold_exception(wf);
            wf = qjs_wasm_next_wf;
            if (_rc == QJS_WASM_STEP_RETURN)
                return wf->ret_val;
            ctx = wf->ctx;
            b = wf->b;
            var_buf = wf->var_buf;
            arg_buf = wf->arg_buf;
            var_refs = wf->var_refs;
            pc = wf->cur_pc;
            sp = wf->cur_sp;
            goto qjs_next_op;
        }

    do_cold_done:;
        {
            wf->cur_pc = pc;
            wf->cur_sp = sp;
            int _rc = qjs_wasm_cold_done(wf, ret_val);
            wf = qjs_wasm_next_wf;
            if (_rc == QJS_WASM_STEP_RETURN)
                return wf->ret_val;
            ctx = wf->ctx;
            b = wf->b;
            var_buf = wf->var_buf;
            arg_buf = wf->arg_buf;
            var_refs = wf->var_refs;
            pc = wf->cur_pc;
            sp = wf->cur_sp;
            goto qjs_next_op;
        }
#if QJS_WASM_JIT_ACTIVE
    do_wjit_arena_entry:;
        if (b->wjit_state >= QJS_WJIT_L1 || ++b->wjit_slot >= qjs_wjit_hot_thresh)
            goto do_wjit_dispatch;
        if (ctx->interrupt_counter > 64)
            ctx->interrupt_counter = 64;
        goto qjs_next_op;
    do_wjit_poll_osr:;
        {
            uint8_t *poll_pc = (pc < b->byte_code_buf + b->byte_code_len) ? pc + 1 : pc;
            wf->sf->cur_pc = poll_pc;
            if (unlikely(js_poll_interrupts(ctx) != 0)) {
                pc = poll_pc;
                QJS_COLD_EXC();
                goto qjs_next_op;
            }
            goto do_wjit_dispatch;
        }
    do_wjit_dispatch:;
        {
            wf->cur_pc = pc;
            wf->cur_sp = sp;
            int _wrc = qjs_wjit_dispatch_cold(wf, (uint32_t)(pc - b->byte_code_buf));
            if (_wrc >= 0) {
                if (likely(_wrc == QJS_WJIT_RET_DONE)) {
                    ret_val = wf->ret_val;
                    sp = wf->cur_sp;
                    goto do_return_val;
                }
                pc = wf->cur_pc;
                sp = wf->cur_sp;
                if (unlikely(_wrc == QJS_WJIT_RET_EXC))
                    goto do_cold_exc;
            }
            if (unlikely(qjs_wjit_fast_gate(wf->rt) && b->wjit_state == QJS_WJIT_COLD &&
                         ctx->interrupt_counter > 64))
                ctx->interrupt_counter = 64;
            goto qjs_next_op;
        }
#endif
    }
#undef QJS_POLL_BACKEDGE
#undef QJS_COLD_OP
#undef QJS_COLD_EXC
#undef QJS_COLD_DONE
}
