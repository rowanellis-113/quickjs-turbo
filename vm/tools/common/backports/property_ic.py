"""Declared property IC overlay. Preserve upstream input bytes and core lines.

Append private runtime/bytecode fields and use the measured shape padding;
every existing native offset remains measured by the pinned ABI.
"""


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Property IC source anchor changed: " + old[:100])
    if new.count("\n") > old.count("\n"):
        raise ValueError("Property IC overlay must retain logical source lines")
    new += "\n" * (old.count("\n") - new.count("\n"))
    return text.replace(old, new, 1)


def private_types(text, conditional=False):
    from c_source_match import append_jsruntime_fields

    fields = [
        ("    uint8_t is_hashed;", "uint8_t property_ic_refs[3];"),
        (
            "    JSRuntimeFinalizerState *finalizers;",
            "uint64_t property_ic_epoch; uint32_t property_ic_mode, property_ic_gc_mode; struct JSPropertyIC *property_ic_list; uint32_t property_ic_warmup; struct JSPropertyICMegaEntry *property_ic_mega_cache; uint64_t property_ic_mega_epoch; void *fast_cache_slots[8]; struct JSPropertyICProtoIndex *property_ic_proto_index;",
        ),
        ("    char *source;\n} JSFunctionBytecode;", "struct JSPropertyIC *property_ic;"),
    ]
    for old, extra in fields:
        if old not in text:
            continue  # Private-source extractor unit fixtures need no engine types.
        if conditional:
            if old.endswith("JSFunctionBytecode;"):
                new = (
                    "    char *source;\n#ifdef QJS_PROPERTY_IC\n    "
                    + extra
                    + "\n#endif\n} JSFunctionBytecode;"
                )
            else:
                new = old + "\n#ifdef QJS_PROPERTY_IC\n    " + extra + "\n#endif"
            text = text.replace(old, new, 1)
        elif old == "    JSRuntimeFinalizerState *finalizers;":
            text = append_jsruntime_fields(text, extra)
        else:
            new = old.replace(";\n}", "; " + extra + "\n}") if "\n}" in old else old + " " + extra
            text = replace_once(text, old, new)
    from closure_templates import private_types as closure_private_types

    return closure_private_types(text, conditional)


def opcode_body(name):
    if name in ("get_field", "get_field2"):
        finish = (
            "JS_FreeValue(ctx, sp[-1]); sp[-1] = value;"
            if name == "get_field"
            else "*sp++ = value;"
        )
        return (
            """            { JSAtom atom = get_u32(pc); JSValue value; pc += 4;
                sf->cur_pc = pc;
                value = js_property_ic_get(ctx, b, pc - 5, sp[-1], atom);
                if (unlikely(JS_IsException(value))) goto exception;
                """
            + finish
            + """
            }
            BREAK;
"""
        )
    if name == "put_field":
        return """            { JSAtom atom = get_u32(pc); int ret; pc += 4;
                sf->cur_pc = pc;
                ret = js_property_ic_put(ctx, b, pc - 5, sp[-2], atom, sp[-1]);
                JS_FreeValue(ctx, sp[-2]); sp -= 2;
                if (unlikely(ret < 0)) goto exception;
            }
            BREAK;
"""
    if name == "define_field":
        return """            { JSAtom atom = get_u32(pc); int ret; pc += 4;
                sf->cur_pc = pc;
                bool _skip1 = false;
                if (!js_property_ic_is_ptr(b->property_ic) && b->property_ic != JS_IC_DISABLED &&
                    !ctx->rt->property_ic_warmup && b->byte_code_len >= 512 && b->func_name != JS_ATOM__eval_) {
                    uint32_t _off = (uint32_t)(pc - 5 - b->byte_code_buf);
                    uint32_t _bkt = (uint32_t)(((uint64_t)_off * 511u) / (uint32_t)b->byte_code_len);
                    uintptr_t _raw = (uintptr_t)b->property_ic;
                    if (_raw == 0) { b->property_ic = (struct JSPropertyIC *)(uintptr_t)(8u + (_bkt << 3)); _skip1 = true; }
                    else if ((_raw & 1u) == 0 && _raw >= 8u && _raw <= 4094u) {
                        uint32_t _pb = (uint32_t)((_raw - 8u) >> 3);
                        if (_bkt > _pb) { b->property_ic = (struct JSPropertyIC *)(uintptr_t)(8u + (_bkt << 3)); _skip1 = true; }
                        else if (_bkt == _pb && (_raw & 6u) < 6u) { b->property_ic = (struct JSPropertyIC *)(_raw + 2u); _skip1 = true; }
                        else { b->property_ic = NULL; }
                    }
                }
                ret = _skip1 ? JS_DefinePropertyValue(ctx, sp[-2], atom, sp[-1], JS_PROP_C_W_E | JS_PROP_THROW)
                             : js_property_ic_define(ctx, b, pc - 5, sp[-2], atom, sp[-1]);
                sp--;
                if (unlikely(ret < 0)) goto exception;
            }
            BREAK;
"""
    raise ValueError(name)


def opcode_guard(name):
    slot = "-2" if name in ("put_field", "define_field") else "-1"
    extra = "JS_VALUE_GET_OBJ(sp[-2])->shape->prop_count < 64 && " if name == "define_field" else ""
    return (
        "JS_VALUE_GET_TAG(sp[" + slot + "]) == JS_TAG_OBJECT && "
        "!JS_VALUE_GET_OBJ(sp[" + slot + "])->is_exotic && "
        "JS_VALUE_GET_OBJ(sp["
        + slot
        + "])->shape->is_hashed && "
        + extra
        + "ctx->rt->property_ic_mode == 1 && "
        "b->property_ic != (struct JSPropertyIC *)(uintptr_t)1"
    )


def core_opcode_body(name):
    if name in ("get_field", "get_field2"):
        finish = (
            "JS_FreeValue(ctx, sp[-1]); sp[-1] = value;"
            if name == "get_field"
            else "*sp++ = value;"
        )
        return (
            """            { JSObject *_ic_r = JS_VALUE_GET_OBJ(sp[-1]); JSPropertyIC *_ic = b->property_ic;
                uint32_t _ic_pos = (uint32_t)(pc - 1 - b->byte_code_buf) >> 2;
                JSPropertyICSite *_ic_s = js_property_ic_is_ptr(_ic) && _ic_pos < _ic->map_count ? _ic->map[_ic_pos] : NULL;
                JSValue value;
                if (_ic_s && !_ic_s->megamorphic) {
                    JSPropertyICWay *_ic_w = NULL;
                    if (_ic_s->primary.shape == _ic_r->shape) {
                        _ic_w = &_ic_s->primary;
                    } else if (_ic_s->count > 1 && _ic_s->secondary) {
                        if (_ic_s->secondary[0].shape == _ic_r->shape)
                            _ic_w = &_ic_s->secondary[0];
                        else if (_ic_s->count > 2 && _ic_s->secondary[1].shape == _ic_r->shape)
                            _ic_w = &_ic_s->secondary[1];
                    }
                    if (_ic_w) {
                        uint32_t _k = _ic_w->kind;
                        if (_k == JS_IC_OWN) {
                            value = js_dup(_ic_r->prop[_ic_w->slot].u.value);
                            pc += 4;
                            sf->cur_pc = pc;
                            """
            + finish
            + """
                            BREAK;
                        }
                        if (ctx->rt->property_ic_epoch && _ic_w->epoch == ctx->rt->property_ic_epoch) {
                            if (_k == JS_IC_PROTO || _k == JS_IC_UNSET) {
                                value = _k == JS_IC_UNSET ? JS_UNDEFINED
                                                          : js_dup(_ic_w->holder->prop[_ic_w->slot].u.value);
                                pc += 4;
                                sf->cur_pc = pc;
                                """
            + finish
            + """
                                BREAK;
                            }
                            if ((_k == JS_IC_GETTER_FIELD || _k == JS_IC_GETTER_BOOL) && ctx->interrupt_counter > 2) {
                                ctx->interrupt_counter--;
                                value = _k == JS_IC_GETTER_BOOL ? JS_MKVAL(JS_TAG_BOOL, _ic_w->slot)
                                                                : js_dup(_ic_r->prop[_ic_w->slot].u.value);
                                pc += 4;
                                sf->cur_pc = pc;
                                """
            + finish
            + """
                                BREAK;
                            }
                        }
                    }
                }
                { JSAtom atom = get_u32(pc); pc += 4;
                    sf->cur_pc = pc;
                    value = js_property_ic_get(ctx, b, pc - 5, sp[-1], atom);
                    if (unlikely(JS_IsException(value))) goto exception;
                    """
            + finish
            + """
                }
            }
            BREAK;
"""
        )
    if name == "put_field":
        return """            { JSObject *_ic_r = JS_VALUE_GET_OBJ(sp[-2]); JSPropertyIC *_ic = b->property_ic;
                uint32_t _ic_pos = (uint32_t)(pc - 1 - b->byte_code_buf) >> 2;
                JSPropertyICSite *_ic_s = js_property_ic_is_ptr(_ic) && _ic_pos < _ic->map_count ? _ic->map[_ic_pos] : NULL;
                if (_ic_s && _ic_s->primary.shape == _ic_r->shape && _ic_s->primary.kind == JS_IC_REPLACE) {
                    pc += 4;
                    sf->cur_pc = pc;
                    set_value(ctx, &_ic_r->prop[_ic_s->primary.slot].u.value, sp[-1]);
                    JS_FreeValue(ctx, sp[-2]); sp -= 2;
                    BREAK;
                }
                {
                    JSAtom atom = get_u32(pc); int ret; pc += 4;
                    sf->cur_pc = pc;
                    ret = js_property_ic_put(ctx, b, pc - 5, sp[-2], atom, sp[-1]);
                    JS_FreeValue(ctx, sp[-2]); sp -= 2;
                    if (unlikely(ret < 0)) goto exception;
                    BREAK;
                }
            }
"""
    if name == "define_field":
        return """            { JSObject *_ic_r = JS_VALUE_GET_OBJ(sp[-2]); JSPropertyIC *_ic = b->property_ic;
                uint32_t _ic_pos = (uint32_t)(pc - 1 - b->byte_code_buf) >> 2;
                JSPropertyICSite *_ic_s = js_property_ic_is_ptr(_ic) && _ic_pos < _ic->map_count ? _ic->map[_ic_pos] : NULL;
                if (_ic_s && _ic_s->primary.shape == _ic_r->shape && _ic_s->primary.kind == JS_IC_TRANSITION &&
                    ctx->rt->property_ic_epoch && _ic_s->primary.epoch == ctx->rt->property_ic_epoch &&
                    _ic_r->class_id == JS_CLASS_OBJECT && _ic_r->extensible && !_ic_r->is_prototype) {
                    JSShape *_ic_old = _ic_r->shape;
                    pc += 4;
                    sf->cur_pc = pc;
                    _ic_r->prop[_ic_s->primary.slot].u.value = sp[-1];
                    _ic_r->shape = js_dup_shape(_ic_s->primary.transition);
                    js_free_shape(ctx->rt, _ic_old);
                    sp--;
                    BREAK;
                }
                {
                    JSAtom atom = get_u32(pc); int ret; pc += 4;
                    sf->cur_pc = pc;
                    bool _skip1 = false;
                    if (!js_property_ic_is_ptr(_ic) && _ic != JS_IC_DISABLED &&
                        !ctx->rt->property_ic_warmup && b->byte_code_len >= 512 && b->func_name != JS_ATOM__eval_) {
                        uint32_t _off = (uint32_t)(pc - 5 - b->byte_code_buf);
                        uint32_t _bkt = (uint32_t)(((uint64_t)_off * 511u) / (uint32_t)b->byte_code_len);
                        uintptr_t _raw = (uintptr_t)_ic;
                        if (_raw == 0) { b->property_ic = (struct JSPropertyIC *)(uintptr_t)(8u + (_bkt << 3)); _skip1 = true; }
                        else if ((_raw & 1u) == 0 && _raw >= 8u && _raw <= 4094u) {
                            uint32_t _pb = (uint32_t)((_raw - 8u) >> 3);
                            if (_bkt > _pb) { b->property_ic = (struct JSPropertyIC *)(uintptr_t)(8u + (_bkt << 3)); _skip1 = true; }
                            else if (_bkt == _pb && (_raw & 6u) < 6u) { b->property_ic = (struct JSPropertyIC *)(_raw + 2u); _skip1 = true; }
                            else { b->property_ic = NULL; }
                        }
                    }
                    ret = _skip1 ? JS_DefinePropertyValue(ctx, sp[-2], atom, sp[-1], JS_PROP_C_W_E | JS_PROP_THROW)
                                 : js_property_ic_define(ctx, b, pc - 5, sp[-2], atom, sp[-1]);
                    sp--;
                    if (unlikely(ret < 0)) goto exception;
                    BREAK;
                }
            }
"""
    raise ValueError(name)


def opcode_with_fallback(name, original, core=False):
    """Leave dictionary/primitive/OFF operations in the original inline body."""
    opening = "\n            {"
    if original.count(opening) != 1:
        raise ValueError("Property opcode opening changed: " + name)
    if core:
        # This boundary has no preprocessor statements. Keep every old line ID
        # and original branch body while adding one declared IC eligibility arm.
        fast = " ".join(core_opcode_body(name).strip().splitlines())
        return original.replace(
            opening, opening + " if (" + opcode_guard(name) + ") { " + fast + " }", 1
        )
    return original.replace(
        opening,
        opening + "\n#ifdef QJS_PROPERTY_IC\n"
        "                if ("
        + opcode_guard(name)
        + ") {\n"
        + opcode_body(name)
        + "                }\n#endif",
        1,
    )


def core_overlay(text):
    text = private_types(text)
    marker = "static inline bool double_is_int32"
    text = replace_once(
        text, "\n\n" + marker, '\n#include "src/common/property/property-ic.h"\n' + marker
    )
    text = replace_once(
        text,
        "\n\nstatic const JSClassExoticMethods js_arguments_exotic_methods;",
        '\n#include "src/common/property/length-cache.h"\nstatic const JSClassExoticMethods js_arguments_exotic_methods;',
    )
    text = replace_once(
        text,
        "    rt->js_class_id_alloc = JS_CLASS_INIT_COUNT;",
        '    rt->js_class_id_alloc = JS_CLASS_INIT_COUNT; rt->property_ic_epoch = 1; rt->property_ic_mega_epoch = qjs_turbo_next_runtime_mega_epoch(); rt->property_ic_mode = qjs_turbo_default_property_ic_mode(); rt->property_ic_gc_mode = (getenv("QJS_DISABLE_PROPERTY_IC_WEAK_PROTO") ? JS_IC_RETAIN_ORPHANS : 0) | (qjs_turbo_default_binding_cell_disabled() ? JS_IC_DISABLE_BINDING_CELL : 0); rt->property_ic_warmup = qjs_turbo_default_property_ic_warmup();',
    )
    text = replace_once(
        text,
        "    rt->shape_hash_count--;\n}",
        "    rt->shape_hash_count--; if (unlikely(sh->is_hashed & JS_IC_MEGA_CACHED)) { sh->is_hashed &= ~JS_IC_MEGA_CACHED; js_property_ic_bump_mega_epoch(rt); }\n}",
    )
    text = replace_once(
        text,
        "    sh->proto = proto;\n    /* prop_hash_mask must be set",
        "    sh->proto = proto; if (proto) proto->is_prototype = true;\n    /* prop_hash_mask must be set",
    )
    # Allocation/cloning assign is_hashed=0/1. Its private validity bit makes
    # their padding unreadable until the first cache edge initializes it.
    # is_hashed remains boolean to all semantic users; normalize debug indexing.
    assert text.count('" *"[sh->is_hashed]') == 2
    text = text.replace('" *"[sh->is_hashed]', '" *"[!!sh->is_hashed]')
    # Other separately compiled allocation modules call this exact C boundary.
    text = replace_once(
        text,
        "static void js_free_shape0(JSRuntime *rt, JSShape *sh)\n{",
        "static no_inline void js_free_shape0(JSRuntime *rt, JSShape *sh)\n{",
    )
    text = replace_once(
        text,
        "static JSShape *js_dup_shape(JSShape *sh)\n{\n    JS_REF_COUNT(sh)++;\n    return sh;\n}",
        "static JSShape *js_dup_shape(JSShape *sh)\n{\n    return js_property_ic_acquire_shape_ref(sh);\n}",
    )
    text = replace_once(
        text,
        "    if (sh->proto != NULL) {\n        JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, sh->proto));",
        "    if (sh->proto != NULL && !(sh->is_hashed & JS_IC_PROTO_WEAK)) {\n        JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, sh->proto));",
    )
    text = replace_once(
        text,
        "            if (sh->proto != NULL) {\n                mark_func(rt, &sh->proto->header);",
        "            if (sh->proto != NULL && !(sh->is_hashed & JS_IC_PROTO_WEAK)) {\n                mark_func(rt, &sh->proto->header);",
    )
    text = replace_once(
        text,
        "    p->free_mark = 1; /* used to tell the object is invalid when",
        "    if (p->is_prototype) js_property_ic_prototype_free(rt, p); p->free_mark = 1; /* used to tell the object is invalid when",
    )
    text = replace_once(
        text,
        "        js_free_shape0(rt, sh);\n    }\n}\n\nstatic void js_free_shape_null",
        "        js_free_shape0(rt, sh);\n    } else if (js_property_ic_shape_refs(sh) && (uint32_t)JS_REF_COUNT(sh) == js_property_ic_shape_refs(sh)) { js_property_ic_shape_released(rt, sh); }\n}\n\nstatic void js_free_shape_null",
    )
    text = replace_once(
        text,
        "    if (unlikely(p->is_prototype)) {\n        /* track addition",
        "    js_property_ic_invalidate_proto(ctx, p); if (unlikely(p->is_prototype)) {\n        /* track addition",
    )
    text = replace_once(
        text,
        "    JS_FreeValue(ctx, ctx->global_obj);",
        "    js_len_cache_clear(rt); js_property_ic_context_free(ctx); JS_FreeValue(ctx, ctx->global_obj);",
    )
    text = replace_once(
        text,
        "    assert(JS_REF_COUNT(sh) == 0);\n    if (sh->is_hashed)",
        "    assert(JS_REF_COUNT(sh) == 0); js_len_cache_invalidate_shape(rt, sh);\n    if (sh->is_hashed)",
    )
    text = replace_once(
        text,
        "    sh = *psh;\n    new_size = max_int(count, sh->prop_size * 3 / 2);",
        "    sh = *psh; js_len_cache_invalidate_shape(ctx->rt, sh);\n    new_size = max_int(count, sh->prop_size * 3 / 2);",
    )
    text = replace_once(
        text,
        "    p->shape = sh;\n    js_free(ctx, get_alloc_from_shape(old_sh));",
        "    js_len_cache_invalidate_shape(ctx->rt, old_sh); p->shape = sh;\n    js_free(ctx, get_alloc_from_shape(old_sh));",
    )
    text = replace_once(
        text,
        "    /* update the shape hash */\n    if (sh->is_hashed) {",
        "    js_len_cache_invalidate_shape(rt, sh); /* update the shape hash */\n    if (sh->is_hashed) {",
    )
    text = replace_once(
        text,
        "static JSValue JS_GetPropertyInternal(JSContext *ctx, JSValueConst obj,",
        "static JSValue js_ic_invoke_getter_ex(JSContext *, JSObject *, JSObject *, JSValueConst, bool); static JSValue JS_GetPropertyInternal(JSContext *ctx, JSValueConst obj,",
    )
    text = replace_once(
        text,
        "    for(;;) {\n"
        "        prs = find_own_property(&pr, p, prop);\n"
        "        if (prs) {\n"
        "            /* found */\n"
        "            if (unlikely(prs->flags & JS_PROP_TMASK)) {\n"
        "                if ((prs->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {\n"
        "                    if (unlikely(!pr->u.getset.getter)) {\n"
        "                        return JS_UNDEFINED;\n"
        "                    } else {\n"
        "                        JSValue func = JS_MKPTR(JS_TAG_OBJECT, pr->u.getset.getter);",
        "    JSObject *receiver_obj = (prop == JS_ATOM_length && tag == JS_TAG_OBJECT && JS_VALUE_GET_TAG(this_obj) == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(obj) == JS_VALUE_GET_OBJ(this_obj) && !p->is_exotic) ? p : NULL; bool len_proto_clean = (receiver_obj != NULL); for(;;) {\n"
        "        if (unlikely(p->is_exotic)) len_proto_clean = false; prs = find_own_property(&pr, p, prop);\n"
        "        if (prs) {\n"
        "            /* found */\n"
        "            if (unlikely(prs->flags & JS_PROP_TMASK)) {\n"
        "                if ((prs->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {\n"
        "                    if (unlikely(!pr->u.getset.getter)) {\n"
        "                        return JS_UNDEFINED;\n"
        "                    } else {\n"
        "                        if (likely(JS_VALUE_GET_TAG(this_obj) == JS_TAG_OBJECT)) return js_ic_invoke_getter_ex(ctx, JS_VALUE_GET_OBJ(this_obj), pr->u.getset.getter, this_obj, len_proto_clean && (p != receiver_obj)); JSValue func = JS_MKPTR(JS_TAG_OBJECT, pr->u.getset.getter);",
    )
    start = text.rindex("static int js_shape_prepare_update(JSContext *ctx, JSObject *p,\n")
    end = text.index("\nstatic int js_update_property_flags", start)
    body = text[start:end]
    body = replace_once(
        body,
        "    sh = p->shape;",
        "    js_property_ic_invalidate_proto(ctx, p); sh = p->shape; js_len_cache_invalidate_shape(ctx->rt, sh);",
    )
    text = text[:start] + body + text[end:]
    text = replace_once(
        text,
        "                    pr->u.getset.getter = new_getter;",
        "                    js_property_ic_invalidate_proto(ctx, p); pr->u.getset.getter = new_getter;",
    )
    text = replace_once(
        text,
        "            int i;\n            for(i = 0; i < b->cpool_count; i++) {",
        "            int i; js_property_ic_mark(rt, b, mark_func);\n            for(i = 0; i < b->cpool_count; i++) {",
    )
    text = replace_once(
        text,
        "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n    int i;",
        "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n    int i; js_property_ic_free(rt, b);",
    )
    start = text.index("static void gc_scan(JSRuntime *rt)\n{")
    end = text.index("\nstatic void gc_free_cycles", start)
    scan = text[start:end]
    scan = replace_once(
        scan,
        "    struct list_head *el;",
        "    struct list_head *el, *ic_cursor; rt->property_ic_gc_mode |= JS_IC_GC_SCAN;",
    )
    scan = replace_once(
        scan,
        "    /* restore the refcount of the objects to be deleted. */",
        "    ic_cursor = rt->gc_obj_list.prev; while (js_property_ic_gc_propagate(rt, gc_scan_incref_child)) { while (ic_cursor->next != &rt->gc_obj_list) { ic_cursor = ic_cursor->next; p = list_entry(ic_cursor, JSGCObjectHeader, link); mark_children(rt, p, gc_scan_incref_child); } } js_property_ic_gc_restore(rt); rt->property_ic_gc_mode &= ~JS_IC_GC_SCAN; /* restore the refcount of the objects to be deleted. */",
    )
    scan = replace_once(
        scan,
        "        mark_children(rt, p, gc_scan_incref_child2);\n    }",
        "        mark_children(rt, p, gc_scan_incref_child2);\n    } rt->gc_phase = JS_GC_PHASE_REMOVE_CYCLES; js_property_ic_gc_prune(rt); rt->gc_phase = JS_GC_PHASE_NONE;",
    )
    text = text[:start] + scan + text[end:]
    text = replace_once(
        text,
        "    js_free_rt(rt, rt->atom_hash);\n    js_free_rt(rt, rt->shape_hash);",
        "    js_free_rt(rt, rt->atom_hash);\n    js_free_rt(rt, rt->shape_hash); js_property_ic_free_mega(rt); js_property_ic_free_proto_index(rt); assert(rt->property_ic_list == NULL);",
    )
    text = replace_once(
        text,
        "    js_func_size = sizeof(*b);\n",
        "    js_func_size = sizeof(*b); js_func_size += js_property_ic_memory_size(b, &memory_used_count);\n",
    )
    # Reuse one of the existing blank lines; preserve all subsequent line IDs.
    anchor = "\n\nstatic int JS_SetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop,"
    text = replace_once(
        text,
        anchor,
        '\n#include "src/common/property/property-ic.inc"\nstatic int JS_SetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop,',
    )
    text = replace_once(
        text,
        "                val = JS_GetGlobalVar(ctx, atom, opcode - OP_get_var_undef);",
        "                val = js_global_binding_cell_get(ctx, b, pc - 5, atom, opcode - OP_get_var_undef);",
    )
    for name in ("get_field", "get_field2", "put_field", "define_field"):
        start = text.index("        CASE(OP_" + name + "):")
        end = text.index("        CASE(", start + 1)
        old = text[start:end]
        text = replace_once(text, old, opcode_with_fallback(name, old, core=True))
    return text
