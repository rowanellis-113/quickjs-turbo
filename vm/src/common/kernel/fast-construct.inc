/* Tier-1 inline constructor execution and shape cache for OP_call_constructor. */
#include "src/common/internal/rt-fast-cache.h"

enum {
    FAST_CTOR_SRC_ARG = 1,
    FAST_CTOR_SRC_I32 = 2,
    FAST_CTOR_SRC_NULL = 3,
    FAST_CTOR_SRC_UNDEF = 4,
    FAST_CTOR_SRC_BOOL = 5,
    FAST_CTOR_SRC_CPOOL = 6,
    FAST_CTOR_SRC_ARG_OR_DEF = 7,
};

typedef struct FastCtorMeta {
    uintptr_t rt_id;
    uintptr_t callee_id;
    uintptr_t bc_id;
    uintptr_t bc_buf_id;
    uintptr_t callee_shape_id;
    uintptr_t proto_id;
    uintptr_t proto_shape_id;
    uintptr_t init_holder_id;
    uintptr_t init_holder_shape_id;
    uintptr_t init_fn_id;
    uintptr_t init_fn_shape_id;
    uintptr_t fn_proto_id;
    uintptr_t fn_proto_shape_id;
    uintptr_t apply_id;
    uint64_t epoch;
    uint64_t mega_epoch;
    uint32_t bc_len;
    uint32_t bc_sig;
    uint32_t proto_slot;
    uint32_t init_slot;
    uint32_t apply_slot;
    JSShape *cached_shape;
    uint64_t cached_shape_epoch;
    uint8_t init_depth;
    uint8_t tier;
    uint8_t n_fields;
    uint8_t need_undef_varref0;
    uint8_t ret_this;
    uint8_t want_inline;
    uint8_t src_kind[16];
    uint8_t def_kind[16];
    int32_t src_imm[16];
    int32_t def_imm[16];
    JSAtom atoms[16];
} FastCtorMeta;

static inline FastCtorMeta *fast_ctor_cache_rt_ptr(JSRuntime *rt)
{
    return (FastCtorMeta *)qjs_rt_fast_cache_get(rt, QJS_RT_FAST_CACHE_CTOR,
                                                 sizeof(FastCtorMeta) * 256u);
}

extern int JS_LinuxVirtualArgumentsFastOk(void);
extern int JS_FrameArgumentsConstructFastOk(void);

static inline OrdSite *ord_ctor_site(JSFrameRegisterState *state, unsigned mode, uintptr_t key,
                                     uintptr_t bc)
{
    if (!(mode & 1) || (mode & 16) || state->iterator_checkpoint_depth || state->exception_pending)
        return NULL;
    if (ORD_ACTIVE(state) == 0) {
        if (ORD_LAZY(state) != 1 || (mode & 512))
            return NULL;
        OrdLazy *lazy = (OrdLazy *)state->cache_next;
        OrdScope *sc = js_malloc_rt(state->rt, sizeof(*sc));
        if (!sc) {
            ORD_LAZY(state) = 3;
            return NULL;
        }
        memset(sc, 0, sizeof(*sc));
        memcpy(sc->legacy.cache_next, lazy->cache_next, 8);
        lazy->scope = sc;
        state->cache_next = sc->legacy.cache_next;
        ORD_ACTIVE(state) = 4;
        ORD_LAZY(state) = 2;
    } else if (ORD_ACTIVE(state) != 4) {
        return NULL;
    }
    OrdScope *scope = (OrdScope *)state->cache_next;
    unsigned h = (key ^ (key >> 5) ^ (key >> 11)) & 63;
    for (OrdRecord *r = scope->bucket[h]; r; r = r->next) {
        if (r->site.site == key && r->site.bytecode == bc)
            return &r->site;
    }
    OrdChunk *c = scope->chunks;
    if (!c || c->used == 16) {
        if (scope->count == 16)
            return NULL;
        c = js_malloc_rt(state->rt, sizeof(*c));
        if (!c)
            return NULL;
        memset(c, 0, sizeof(*c));
        c->next = scope->chunks;
        scope->chunks = c;
        scope->count++;
    }
    OrdRecord *r = &c->records[c->used++];
    r->site.site = key;
    r->site.bytecode = bc;
    r->next = scope->bucket[h];
    scope->bucket[h] = r;
    return &r->site;
}

static inline bool fast_ctor_parse_val(JSFunctionBytecode *b, const uint8_t *buf, uint32_t len,
                                       uint32_t *pk, uint8_t *kind, int32_t *imm)
{
    uint32_t k = *pk;
    if (k >= len)
        return false;
    uint8_t op = buf[k];
    if (op >= OP_get_arg0 && op <= OP_get_arg3) {
        *kind = FAST_CTOR_SRC_ARG;
        *imm = op - OP_get_arg0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_get_arg) {
        if (k + 3 > len)
            return false;
        *kind = FAST_CTOR_SRC_ARG;
        *imm = (int32_t)get_u16(buf + k + 1);
        *pk = k + 3;
        return true;
    }
    if (op >= OP_push_minus1 && op <= OP_push_7) {
        *kind = FAST_CTOR_SRC_I32;
        *imm = (int32_t)op - OP_push_0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_push_i8) {
        if (k + 2 > len)
            return false;
        *kind = FAST_CTOR_SRC_I32;
        *imm = (int8_t)buf[k + 1];
        *pk = k + 2;
        return true;
    }
    if (op == OP_push_i16) {
        if (k + 3 > len)
            return false;
        *kind = FAST_CTOR_SRC_I32;
        *imm = (int16_t)get_u16(buf + k + 1);
        *pk = k + 3;
        return true;
    }
    if (op == OP_push_i32) {
        if (k + 5 > len)
            return false;
        *kind = FAST_CTOR_SRC_I32;
        *imm = (int32_t)get_u32(buf + k + 1);
        *pk = k + 5;
        return true;
    }
    if (op == OP_null) {
        *kind = FAST_CTOR_SRC_NULL;
        *imm = 0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_undefined) {
        *kind = FAST_CTOR_SRC_UNDEF;
        *imm = 0;
        *pk = k + 1;
        return true;
    }
    if (op == OP_push_false || op == OP_push_true) {
        *kind = FAST_CTOR_SRC_BOOL;
        *imm = (op == OP_push_true);
        *pk = k + 1;
        return true;
    }
    if (op == OP_push_const8 || op == OP_push_const) {
        uint32_t idx;
        if (op == OP_push_const8) {
            if (k + 2 > len)
                return false;
            idx = buf[k + 1];
            *pk = k + 2;
        } else {
            if (k + 5 > len)
                return false;
            idx = get_u32(buf + k + 1);
            *pk = k + 5;
        }
        if (idx >= b->cpool_count)
            return false;
        int tag = JS_VALUE_GET_TAG(b->cpool[idx]);
        if (tag != JS_TAG_INT && tag != JS_TAG_FLOAT64 && tag != JS_TAG_STRING &&
            tag != JS_TAG_BOOL && tag != JS_TAG_NULL && tag != JS_TAG_UNDEFINED)
            return false;
        *kind = FAST_CTOR_SRC_CPOOL;
        *imm = (int32_t)idx;
        return true;
    }
    return false;
}

#define FAST_CTOR_THIS_TAG 99

static inline bool fast_ctor_proto_ok(JSObject *proto_obj, JSAtom atom)
{
    if (atom == JS_ATOM___proto__ || __JS_AtomIsTaggedInt(atom))
        return false;
    unsigned depth = 0;
    for (JSObject *cur = proto_obj; cur; cur = cur->shape->proto) {
        JSProperty *p2;
        JSShapeProperty *prs;
        if (++depth > 16 || cur->is_exotic)
            return false;
        cur->is_prototype = true;
        prs = find_own_property(&p2, cur, atom);
        if (prs)
            return (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                   JS_PROP_WRITABLE;
    }
    return true;
}

static inline int fast_ctor_to_bool(JSValueConst v)
{
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
        return JS_VALUE_GET_INT(v) != 0;
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        return 0;
    case JS_TAG_FLOAT64: {
        double d = JS_VALUE_GET_FLOAT64(v);
        return !isnan(d) && d != 0.0;
    }
    case JS_TAG_STRING:
        return JS_VALUE_GET_STRING(v)->len != 0;
    case JS_TAG_OBJECT:
        return !JS_VALUE_GET_OBJ(v)->is_HTMLDDA;
    default:
        return -1;
    }
}

static inline bool fast_ctor_parse_arg_idx(const uint8_t *buf, uint32_t len, uint32_t arg_count,
                                           uint32_t *pk, uint32_t *out_idx)
{
    uint32_t k = *pk;
    if (k >= len)
        return false;
    uint8_t op = buf[k];
    uint32_t idx;
    if (op >= OP_get_arg0 && op <= OP_get_arg3) {
        idx = (uint32_t)(op - OP_get_arg0);
        if (idx >= arg_count || idx >= 8u)
            return false;
        *pk = k + 1;
        *out_idx = idx;
        return true;
    }
    if (op == OP_get_arg && k + 3 <= len) {
        idx = get_u16(buf + k + 1);
        if (idx >= arg_count || idx >= 8u)
            return false;
        *pk = k + 3;
        *out_idx = idx;
        return true;
    }
    return false;
}

static inline bool fast_ctor_parse_put_arg_idx(const uint8_t *buf, uint32_t len, uint32_t arg_count,
                                               uint32_t *pk, uint32_t *out_idx)
{
    uint32_t k = *pk;
    if (k >= len)
        return false;
    uint8_t op = buf[k];
    uint32_t idx;
    if (op >= OP_put_arg0 && op <= OP_put_arg3) {
        idx = (uint32_t)(op - OP_put_arg0);
        if (idx >= arg_count || idx >= 8u)
            return false;
        *pk = k + 1;
        *out_idx = idx;
        return true;
    }
    if (op == OP_put_arg && k + 3 <= len) {
        idx = get_u16(buf + k + 1);
        if (idx >= arg_count || idx >= 8u)
            return false;
        *pk = k + 3;
        *out_idx = idx;
        return true;
    }
    return false;
}

static inline bool fast_ctor_parse_const(JSFunctionBytecode *b, const uint8_t *buf, uint32_t len,
                                         uint32_t *pk, uint8_t *kind, int32_t *imm)
{
    uint32_t k = *pk;
    if (!fast_ctor_parse_val(b, buf, len, &k, kind, imm) || *kind == FAST_CTOR_SRC_ARG)
        return false;
    *pk = k;
    return true;
}

static inline bool fast_ctor_parse_branch(const uint8_t *buf, uint32_t len, uint32_t k,
                                          bool want_true, uint32_t *next_k, uint32_t *target)
{
    if (k >= len)
        return false;
    uint8_t op = buf[k];
    uint32_t ilen;
    int32_t disp;
    if (want_true ? (op == OP_if_true8) : (op == OP_if_false8)) {
        if (k + 2 > len)
            return false;
        ilen = 2;
        disp = (int8_t)buf[k + 1];
    } else if (want_true ? (op == OP_if_true) : (op == OP_if_false)) {
        if (k + 5 > len)
            return false;
        ilen = 5;
        disp = (int32_t)get_u32(buf + k + 1);
    } else {
        return false;
    }
    int32_t tgt = (int32_t)(k + 1) + disp;
    if (tgt < (int32_t)(k + ilen) || (uint32_t)tgt >= len)
        return false;
    *next_k = k + ilen;
    *target = (uint32_t)tgt;
    return true;
}

static inline bool fast_ctor_parse_goto(const uint8_t *buf, uint32_t len, uint32_t k,
                                        uint32_t *next_k, uint32_t *target)
{
    if (k >= len)
        return false;
    uint8_t op = buf[k];
    uint32_t ilen;
    int32_t disp;
    if (op == OP_goto8) {
        if (k + 2 > len)
            return false;
        ilen = 2;
        disp = (int8_t)buf[k + 1];
    } else if (op == OP_goto16) {
        if (k + 3 > len)
            return false;
        ilen = 3;
        disp = (int16_t)get_u16(buf + k + 1);
    } else if (op == OP_goto) {
        if (k + 5 > len)
            return false;
        ilen = 5;
        disp = (int32_t)get_u32(buf + k + 1);
    } else {
        return false;
    }
    int32_t tgt = (int32_t)(k + 1) + disp;
    if (tgt < (int32_t)(k + ilen) || (uint32_t)tgt >= len)
        return false;
    *next_k = k + ilen;
    *target = (uint32_t)tgt;
    return true;
}

static bool fast_ctor_compile_init(JSFunctionBytecode *ib, JSObject *proto_obj, FastCtorMeta *m)
{
    const uint8_t *buf = ib->byte_code_buf;
    uint32_t len = ib->byte_code_len;
    if (ib->arg_count > 8)
        return false;
    if (ib->var_count == 0) {
        if (len == 1 && buf[0] == OP_return_undef) {
            m->tier = 5;
            m->n_fields = 0;
            return true;
        }
        return false;
    }
    if (ib->var_count != 1 || len < 3 || buf[0] != OP_push_this || buf[1] != OP_put_loc0)
        return false;

    uint8_t arg_def_kind[8] = {0};
    int32_t arg_def_imm[8] = {0};
    uint32_t k = 2;

    /* Optional prefix: if (!argK) argK = <const>; */
    while (k < len) {
        uint32_t k0 = k, aidx = 0, k1 = 0, tgt = 0, put_idx = 0;
        uint8_t dk = 0;
        int32_t di = 0;
        if (!fast_ctor_parse_arg_idx(buf, len, ib->arg_count, &k, &aidx) ||
            arg_def_kind[aidx] != 0) {
            k = k0;
            break;
        }
        bool br_ok = false;
        if (fast_ctor_parse_branch(buf, len, k, true, &k1, &tgt)) {
            br_ok = true;
        } else if (k < len && buf[k] == OP_lnot &&
                   fast_ctor_parse_branch(buf, len, k + 1, false, &k1, &tgt)) {
            br_ok = true;
        }
        if (!br_ok || !fast_ctor_parse_const(ib, buf, len, &k1, &dk, &di) ||
            !fast_ctor_parse_put_arg_idx(buf, len, ib->arg_count, &k1, &put_idx) ||
            put_idx != aidx || k1 != tgt) {
            k = k0;
            break;
        }
        arg_def_kind[aidx] = dk;
        arg_def_imm[aidx] = di;
        k = k1;
    }

    uint8_t n_f = 0;
    while (k < len && buf[k] == OP_get_loc0) {
        if (n_f >= 16)
            return false;
        k++;
        uint32_t ke = k;
        uint8_t kind = 0, dk = 0;
        int32_t imm = 0, di = 0;
        bool matched = false;

        /* Pattern A: arg ? arg : <const> */
        uint32_t a1 = 0, a2 = 0, k1 = 0, t_def = 0, k2 = 0, t_end = 0;
        if (fast_ctor_parse_arg_idx(buf, len, ib->arg_count, &k, &a1) && arg_def_kind[a1] == 0 &&
            fast_ctor_parse_branch(buf, len, k, false, &k1, &t_def) &&
            fast_ctor_parse_arg_idx(buf, len, ib->arg_count, &k1, &a2) && a2 == a1 &&
            fast_ctor_parse_goto(buf, len, k1, &k2, &t_end) && k2 == t_def &&
            fast_ctor_parse_const(ib, buf, len, &k2, &dk, &di) && k2 == t_end) {
            kind = FAST_CTOR_SRC_ARG_OR_DEF;
            imm = (int32_t)a1;
            k = k2;
            matched = true;
        }

        /* Pattern B: arg || <const> */
        if (!matched) {
            k = ke;
            if (fast_ctor_parse_arg_idx(buf, len, ib->arg_count, &k, &a1) &&
                arg_def_kind[a1] == 0 && k < len && buf[k] == OP_dup &&
                fast_ctor_parse_branch(buf, len, k + 1, true, &k1, &t_end) && k1 < len &&
                buf[k1] == OP_drop) {
                uint32_t kc = k1 + 1;
                if (fast_ctor_parse_const(ib, buf, len, &kc, &dk, &di) && kc == t_end) {
                    kind = FAST_CTOR_SRC_ARG_OR_DEF;
                    imm = (int32_t)a1;
                    k = kc;
                    matched = true;
                }
            }
        }

        /* Pattern C: direct arg (possibly defaulted in prefix) or constant */
        if (!matched) {
            k = ke;
            if (!fast_ctor_parse_val(ib, buf, len, &k, &kind, &imm))
                return false;
            if (kind == FAST_CTOR_SRC_ARG) {
                if ((uint32_t)imm >= ib->arg_count)
                    return false;
                if ((uint32_t)imm < 8u && arg_def_kind[imm] != 0) {
                    kind = FAST_CTOR_SRC_ARG_OR_DEF;
                    dk = arg_def_kind[imm];
                    di = arg_def_imm[imm];
                }
            }
        }

        if (k + 5 > len || buf[k] != OP_put_field)
            return false;
        JSAtom atom = get_u32(buf + k + 1);
        k += 5;
        for (uint8_t j = 0; j < n_f; j++) {
            if (m->atoms[j] == atom)
                return false;
        }
        if (!fast_ctor_proto_ok(proto_obj, atom))
            return false;
        m->src_kind[n_f] = kind;
        m->src_imm[n_f] = imm;
        m->def_kind[n_f] = dk;
        m->def_imm[n_f] = di;
        m->atoms[n_f] = atom;
        n_f++;
    }

    if (k + 1 != len || buf[k] != OP_return_undef)
        return false;
    m->tier = 5;
    m->n_fields = n_f;
    return true;
}

static inline JSValue fast_ctor_eval_const(JSFunctionBytecode *b, uint8_t kind, int32_t imm)
{
    switch (kind) {
    case FAST_CTOR_SRC_I32:
        return js_int32(imm);
    case FAST_CTOR_SRC_NULL:
        return JS_NULL;
    case FAST_CTOR_SRC_UNDEF:
        return JS_UNDEFINED;
    case FAST_CTOR_SRC_BOOL:
        return JS_MKVAL(JS_TAG_BOOL, imm);
    default:
        return js_dup(b->cpool[imm]);
    }
}

static bool fast_ctor_eval_init(JSFunctionBytecode *ib, uint16_t incoming_argc, const JSValue *argv,
                                JSObject *proto_obj, FastCtorMeta *m, JSAtom *out_atoms,
                                JSValue *out_vals, uint8_t *out_n, bool *hit_unsupported_op)
{
    const uint8_t *ibuf = ib->byte_code_buf;
    uint32_t len = ib->byte_code_len;
    *out_n = 0;
    *hit_unsupported_op = false;
    if (ib->arg_count > 8)
        return false;
    if (ib->var_count == 0) {
        if (len == 1 && ibuf[0] == OP_return_undef)
            return true;
        *hit_unsupported_op = true;
        return false;
    }
    if (ib->var_count != 1 || len < 3 || ibuf[0] != OP_push_this || ibuf[1] != OP_put_loc0) {
        *hit_unsupported_op = true;
        return false;
    }
    JSValue loc_args[8];
    for (uint32_t i = 0; i < ib->arg_count; i++)
        loc_args[i] = i < incoming_argc ? argv[i] : JS_UNDEFINED;
    JSValue eval_sp[16];
    int sp_top = 0;
    JSValue this_sentinel = JS_MKVAL(FAST_CTOR_THIS_TAG, 0);
    uint32_t ip = 2;
    uint8_t n = 0;
    for (unsigned step = 0; step < 64; step++) {
        if (ip >= len) {
            *hit_unsupported_op = true;
            return false;
        }
        uint8_t op = ibuf[ip];
        switch (op) {
        case OP_return_undef:
            if (sp_top != 0) {
                *hit_unsupported_op = true;
                return false;
            }
            *out_n = n;
            return true;
        case OP_get_loc0:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = this_sentinel;
            ip += 1;
            break;
        case OP_get_arg0:
        case OP_get_arg1:
        case OP_get_arg2:
        case OP_get_arg3: {
            uint32_t idx = (uint32_t)(op - OP_get_arg0);
            if (idx >= ib->arg_count || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = loc_args[idx];
            ip += 1;
            break;
        }
        case OP_get_arg: {
            if (ip + 3 > len) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = get_u16(ibuf + ip + 1);
            if (idx >= ib->arg_count || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = loc_args[idx];
            ip += 3;
            break;
        }
        case OP_put_arg0:
        case OP_put_arg1:
        case OP_put_arg2:
        case OP_put_arg3: {
            uint32_t idx = (uint32_t)(op - OP_put_arg0);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[--sp_top];
            ip += 1;
            break;
        }
        case OP_put_arg: {
            if (ip + 3 > len) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = get_u16(ibuf + ip + 1);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[--sp_top];
            ip += 3;
            break;
        }
        case OP_set_arg0:
        case OP_set_arg1:
        case OP_set_arg2:
        case OP_set_arg3: {
            uint32_t idx = (uint32_t)(op - OP_set_arg0);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[sp_top - 1];
            ip += 1;
            break;
        }
        case OP_set_arg: {
            if (ip + 3 > len) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = get_u16(ibuf + ip + 1);
            if (idx >= ib->arg_count || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            loc_args[idx] = eval_sp[sp_top - 1];
            ip += 3;
            break;
        }
        case OP_dup:
            if (sp_top < 1 || sp_top >= 16 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top] = eval_sp[sp_top - 1];
            sp_top++;
            ip += 1;
            break;
        case OP_drop:
            if (sp_top < 1) {
                *hit_unsupported_op = true;
                return false;
            }
            sp_top--;
            ip += 1;
            break;
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int32_t)op - OP_push_0);
            ip += 1;
            break;
        case OP_push_i8:
            if (ip + 2 > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int8_t)ibuf[ip + 1]);
            ip += 2;
            break;
        case OP_push_i16:
            if (ip + 3 > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int16_t)get_u16(ibuf + ip + 1));
            ip += 3;
            break;
        case OP_push_i32:
            if (ip + 5 > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = js_int32((int32_t)get_u32(ibuf + ip + 1));
            ip += 5;
            break;
        case OP_undefined:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = JS_UNDEFINED;
            ip += 1;
            break;
        case OP_null:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = JS_NULL;
            ip += 1;
            break;
        case OP_push_false:
        case OP_push_true:
            if (sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = JS_MKVAL(JS_TAG_BOOL, op == OP_push_true);
            ip += 1;
            break;
        case OP_push_const8:
        case OP_push_const: {
            uint32_t ilen = (op == OP_push_const8) ? 2 : 5;
            if (ip + ilen > len || sp_top >= 16) {
                *hit_unsupported_op = true;
                return false;
            }
            uint32_t idx = (op == OP_push_const8) ? ibuf[ip + 1] : get_u32(ibuf + ip + 1);
            if (idx >= ib->cpool_count) {
                *hit_unsupported_op = true;
                return false;
            }
            int ctag = JS_VALUE_GET_TAG(ib->cpool[idx]);
            if (ctag != JS_TAG_INT && ctag != JS_TAG_FLOAT64 && ctag != JS_TAG_STRING &&
                ctag != JS_TAG_BOOL && ctag != JS_TAG_NULL && ctag != JS_TAG_UNDEFINED) {
                *hit_unsupported_op = true;
                return false;
            }
            eval_sp[sp_top++] = ib->cpool[idx];
            ip += ilen;
            break;
        }
        case OP_lnot: {
            if (sp_top < 1 || JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            int bval = fast_ctor_to_bool(eval_sp[sp_top - 1]);
            if (bval < 0)
                return false;
            eval_sp[sp_top - 1] = JS_MKVAL(JS_TAG_BOOL, !bval);
            ip += 1;
            break;
        }
        case OP_if_false8:
        case OP_if_true8:
        case OP_if_false:
        case OP_if_true: {
            bool is8 = (op == OP_if_false8 || op == OP_if_true8);
            bool want_true = (op == OP_if_true8 || op == OP_if_true);
            uint32_t ilen = is8 ? 2 : 5;
            if (ip + ilen > len || sp_top < 1 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            int bval = fast_ctor_to_bool(eval_sp[--sp_top]);
            if (bval < 0)
                return false;
            if ((bval != 0) == want_true) {
                int32_t disp = is8 ? (int8_t)ibuf[ip + 1] : (int32_t)get_u32(ibuf + ip + 1);
                int32_t next_ip = (int32_t)(ip + 1) + disp;
                if (next_ip < 2 || (uint32_t)next_ip >= len) {
                    *hit_unsupported_op = true;
                    return false;
                }
                ip = (uint32_t)next_ip;
            } else {
                ip += ilen;
            }
            break;
        }
        case OP_goto8:
        case OP_goto16:
        case OP_goto: {
            uint32_t ilen = (op == OP_goto8) ? 2 : (op == OP_goto16 ? 3 : 5);
            if (ip + ilen > len) {
                *hit_unsupported_op = true;
                return false;
            }
            int32_t disp = (op == OP_goto8) ? (int8_t)ibuf[ip + 1]
                                            : (op == OP_goto16 ? (int16_t)get_u16(ibuf + ip + 1)
                                                               : (int32_t)get_u32(ibuf + ip + 1));
            int32_t next_ip = (int32_t)(ip + 1) + disp;
            if (next_ip < 2 || (uint32_t)next_ip >= len) {
                *hit_unsupported_op = true;
                return false;
            }
            ip = (uint32_t)next_ip;
            break;
        }
        case OP_put_field: {
            if (ip + 5 > len || sp_top < 2 ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 2]) != FAST_CTOR_THIS_TAG ||
                JS_VALUE_GET_TAG(eval_sp[sp_top - 1]) == FAST_CTOR_THIS_TAG) {
                *hit_unsupported_op = true;
                return false;
            }
            JSValue val = eval_sp[--sp_top];
            sp_top--;
            JSAtom atom = get_u32(ibuf + ip + 1);
            bool updated_slot = false;
            for (uint8_t j = 0; j < n; j++) {
                if (out_atoms[j] == atom) {
                    out_vals[j] = val;
                    updated_slot = true;
                    break;
                }
            }
            if (!updated_slot) {
                if (n >= 16) {
                    *hit_unsupported_op = true;
                    return false;
                }
                if (!(m->n_fields != 0xFF && n < m->n_fields && m->atoms[n] == atom)) {
                    if (!fast_ctor_proto_ok(proto_obj, atom))
                        return false;
                }
                out_atoms[n] = atom;
                out_vals[n] = val;
                n++;
            }
            ip += 5;
            break;
        }
        default:
            *hit_unsupported_op = true;
            return false;
        }
    }
    *hit_unsupported_op = true;
    return false;
}

static inline JSShape *fast_ctor_ensure_shape(JSContext *ctx, JSRuntime *rt, OrdSite *site,
                                              JSObject *proto_obj, uint8_t n_fields,
                                              const JSAtom *atoms)
{
    JSShape *sh = site->new_shape;
    if (sh && sh->proto == proto_obj && sh->is_hashed && !sh->deleted_prop_count &&
        sh->prop_count == n_fields) {
        bool match = true;
        for (uint8_t f = 0; f < n_fields; f++) {
            if (get_shape_prop(sh)[f].atom != atoms[f] ||
                get_shape_prop(sh)[f].flags != JS_PROP_C_W_E) {
                match = false;
                break;
            }
        }
        if (match)
            return sh;
    }
    sh = find_hashed_shape_proto(rt, proto_obj);
    sh = sh ? js_dup_shape(sh) : js_new_shape(ctx, proto_obj);
    if (!sh)
        return NULL;
    for (uint8_t f = 0; f < n_fields; f++) {
        JSShape *next = find_hashed_shape_prop(rt, sh, atoms[f], JS_PROP_C_W_E);
        if (next) {
            JSShape *old_sh = sh;
            sh = js_dup_shape(next);
            js_free_shape(rt, old_sh);
        } else {
            if (JS_REF_COUNT(sh) != 1) {
                JSShape *clone = js_clone_shape(ctx, sh);
                if (!clone) {
                    js_free_shape(rt, sh);
                    return NULL;
                }
                clone->is_hashed = true;
                js_shape_hash_link(rt, clone);
                js_free_shape(rt, sh);
                sh = clone;
            }
            if (add_shape_property(ctx, &sh, NULL, atoms[f], JS_PROP_C_W_E)) {
                js_free_shape(rt, sh);
                return NULL;
            }
        }
    }
    ord_release(rt, site->new_shape);
    site->new_shape = sh;
    return sh;
}

static inline int fast_ctor_decline(JSFrameRegisterState *state)
{
#ifdef QJS_FAST_CONSTRUCT_TRY_MODE
    (void)state;
    return -1;
#else
    return JS_FrameInterpProperty_call_constructor(state);
#endif
}

static inline int js_fast_construct_try_impl(JSFrameRegisterState *state)
{
    uint8_t *pc = state->pc;
    uint16_t incoming_argc = get_u16(pc + 1);
    if (!js_frame_construct_enabled() || incoming_argc > 32765)
        return fast_ctor_decline(state);
    JSFrame *frame = state->frame;
    JSRuntime *rt = state->rt;
    JSContext *ctx = frame->bytecode->realm;
    JSValue *sp = state->sp;
    JSValue *argv = sp - incoming_argc;
    JSValue func_obj = argv[-2];
    if (!JS_IsObject(func_obj) || !JS_IsObject(argv[-1]) ||
        JS_VALUE_GET_OBJ(func_obj) != JS_VALUE_GET_OBJ(argv[-1]))
        return fast_ctor_decline(state);
    JSObject *callee = JS_VALUE_GET_OBJ(func_obj);
    if (incoming_argc == 0 && callee->class_id == JS_CLASS_C_FUNCTION && callee->is_constructor &&
        !callee->is_exotic &&
        (callee->u.cfunc.cproto == JS_CFUNC_constructor ||
         callee->u.cfunc.cproto == JS_CFUNC_constructor_or_func) &&
        callee->u.cfunc.c_function.constructor == js_object_constructor &&
        callee->u.cfunc.realm == ctx) {
        if (FRAME_REGISTER_STATE(rt) != 1 || rt->dump_flags || ctx->interrupt_counter <= 2 ||
            state->iterator_checkpoint_depth || !JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]))
            return fast_ctor_decline(state);
        JSObject *op_proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 3;
        state->pc = pc;
        state->sp = sp;
        js_frame_begin_c(state);
        JSShape *sh = find_hashed_shape_proto(rt, op_proto);
        sh = sh ? js_dup_shape(sh) : js_new_shape(ctx, op_proto);
        if (!sh) {
            state->pc = pc + 3;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        JSProperty dummy_prop;
        dummy_prop.u.value = JS_UNDEFINED;
        JSValue this_obj = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, &dummy_prop);
        if (JS_IsException(this_obj)) {
            state->pc = pc + 3;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        ctx->interrupt_counter--;
        JSValue old_f0 = argv[-2], old_f1 = argv[-1];
        JSValue *new_sp = argv - 1;
        argv[-2] = this_obj;
        argv[-1] = JS_UNDEFINED;
        state->pc = pc + 3;
        state->sp = new_sp;
        frame->saved_sp = new_sp;
        frame->sf.cur_sp = new_sp;
        frame->sf.cur_pc = pc + 3;
        if (JS_REF_COUNT(callee) > 2) {
            JS_REF_COUNT(callee) -= 2;
        } else {
            JS_FreeValue(ctx, old_f0);
            JS_FreeValue(ctx, old_f1);
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }
    if (callee->class_id == JS_CLASS_C_FUNCTION && callee->is_constructor && !callee->is_exotic &&
        callee->u.cfunc.realm == ctx && FRAME_REGISTER_STATE(rt) == 1 && !rt->dump_flags &&
        ctx->interrupt_counter > 2 && !state->iterator_checkpoint_depth) {
        if (incoming_argc == 1 && callee->u.cfunc.cproto == JS_CFUNC_constructor_or_func &&
            callee->u.cfunc.c_function.constructor == js_array_constructor &&
            JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT) {
            int alen = JS_VALUE_GET_INT(argv[0]);
            if (likely(alen >= 0 && alen <= 1024 &&
                       JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]))) {
                frame->saved_sp = sp;
                frame->sf.cur_sp = sp;
                frame->sf.cur_pc = pc + 3;
                state->pc = pc + 3;
                state->sp = sp;
                js_frame_begin_c(state);
                JSValue arr = qjs_array_new_len_fast(ctx, argv[-1], alen);
                if (unlikely(JS_IsException(arr))) {
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                ctx->interrupt_counter--;
                JSValue old_f0 = argv[-2], old_f1 = argv[-1];
                JSValue *new_sp = argv - 1;
                argv[-2] = arr;
                argv[-1] = JS_UNDEFINED;
                argv[0] = JS_UNDEFINED;
                state->pc = pc + 3;
                state->sp = new_sp;
                frame->saved_sp = new_sp;
                frame->sf.cur_sp = new_sp;
                frame->sf.cur_pc = pc + 3;
                if (JS_REF_COUNT(callee) > 2) {
                    JS_REF_COUNT(callee) -= 2;
                } else {
                    JS_FreeValue(ctx, old_f0);
                    JS_FreeValue(ctx, old_f1);
                }
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 2;
            }
        } else if (incoming_argc == 0 && callee->u.cfunc.cproto == JS_CFUNC_constructor_magic &&
                   callee->u.cfunc.c_function.constructor_magic == js_map_constructor &&
                   (unsigned)callee->u.cfunc.magic <= 3u) {
            int magic = callee->u.cfunc.magic;
            if (likely(JS_IsObject(ctx->class_proto[JS_CLASS_MAP + magic]))) {
                frame->saved_sp = sp;
                frame->sf.cur_sp = sp;
                frame->sf.cur_pc = pc + 3;
                state->pc = pc + 3;
                state->sp = sp;
                js_frame_begin_c(state);
                JSValue mobj = qjs_map_new_empty_fast(ctx, argv[-1], JS_CLASS_MAP + magic,
                                                      (magic & MAGIC_WEAK) != 0);
                if (unlikely(JS_IsException(mobj))) {
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                ctx->interrupt_counter--;
                JSValue old_f0 = argv[-2], old_f1 = argv[-1];
                JSValue *new_sp = argv - 1;
                argv[-2] = mobj;
                argv[-1] = JS_UNDEFINED;
                state->pc = pc + 3;
                state->sp = new_sp;
                frame->saved_sp = new_sp;
                frame->sf.cur_sp = new_sp;
                frame->sf.cur_pc = pc + 3;
                if (JS_REF_COUNT(callee) > 2) {
                    JS_REF_COUNT(callee) -= 2;
                } else {
                    JS_FreeValue(ctx, old_f0);
                    JS_FreeValue(ctx, old_f1);
                }
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return 2;
            }
        } else if (incoming_argc == 2 && callee->u.cfunc.cproto == JS_CFUNC_constructor &&
                   callee->u.cfunc.c_function.constructor == js_proxy_constructor &&
                   JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(argv[1]) == JS_TAG_OBJECT) {
            frame->saved_sp = sp;
            frame->sf.cur_sp = sp;
            frame->sf.cur_pc = pc + 3;
            state->pc = pc + 3;
            state->sp = sp;
            js_frame_begin_c(state);
            JSValue pobj = JS_NewProxy(ctx, argv[0], argv[1]);
            if (unlikely(JS_IsException(pobj))) {
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            ctx->interrupt_counter--;
            JSValue old_f0 = argv[-2], old_f1 = argv[-1];
            JSValue old_a0 = argv[0], old_a1 = argv[1];
            JSValue *new_sp = argv - 1;
            argv[-2] = pobj;
            argv[-1] = JS_UNDEFINED;
            argv[0] = JS_UNDEFINED;
            argv[1] = JS_UNDEFINED;
            state->pc = pc + 3;
            state->sp = new_sp;
            frame->saved_sp = new_sp;
            frame->sf.cur_sp = new_sp;
            frame->sf.cur_pc = pc + 3;
            if (JS_REF_COUNT(callee) > 2) {
                JS_REF_COUNT(callee) -= 2;
            } else {
                JS_FreeValue(ctx, old_f0);
                JS_FreeValue(ctx, old_f1);
            }
            JS_FreeValue(ctx, old_a0);
            JS_FreeValue(ctx, old_a1);
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 2;
        }
    }
    if (callee->class_id != JS_CLASS_BYTECODE_FUNCTION || !callee->is_constructor ||
        callee->is_exotic)
        return fast_ctor_decline(state);
    JSFunctionBytecode *b = callee->u.func.function_bytecode;
    if (b->is_derived_class_constructor || b->func_kind != JS_FUNC_NORMAL || b->realm != ctx)
        return fast_ctor_decline(state);
    if (unlikely(!b->byte_code_buf && b->lazy_state))
        (void)qjs_lazy_materialize_func(ctx, b);
    if (FRAME_KIND(b) == 0 && b->byte_code_buf)
        (void)js_frame_validate(b);
    bool is_kind1 = (FRAME_KIND(b) & 1) != 0;
    bool is_va_wrapper = !is_kind1 && FRAME_KIND(b) == 2 && FRAME_ITERATOR_KIND(b) == 128 &&
                         !rt->interrupt_handler && ctx->interrupt_counter > 4 &&
                         b->byte_code_len == 21 && JS_FrameArgumentsConstructFastOk() &&
                         JS_LinuxVirtualArgumentsFastOk();
    if (!is_kind1 && !is_va_wrapper)
        return fast_ctor_decline(state);
#ifdef QJS_PROPERTY_IC
#define FAST_CTOR_PIC_ENABLED(rt_) ((rt_)->property_ic_mode == 1)
#define FAST_CTOR_PIC_EPOCH(rt_) ((rt_)->property_ic_epoch)
#define FAST_CTOR_PIC_MEGA_EPOCH(rt_) ((rt_)->property_ic_mega_epoch)
#else
#define FAST_CTOR_PIC_ENABLED(rt_) (0)
#define FAST_CTOR_PIC_EPOCH(rt_) (0ULL)
#define FAST_CTOR_PIC_MEGA_EPOCH(rt_) (0ULL)
#endif
    if (FRAME_REGISTER_STATE(rt) != 1 || rt->dump_flags || !FAST_CTOR_PIC_ENABLED(rt) ||
        !FAST_CTOR_PIC_EPOCH(rt) || ctx->interrupt_counter <= 2 ||
        state->iterator_checkpoint_depth ||
        !(ORD_ACTIVE(state) == 4 || (ORD_ACTIVE(state) == 0 && ORD_LAZY(state) == 1)))
        return fast_ctor_decline(state);
    if (unlikely(!FAST_CTOR_PIC_MEGA_EPOCH(rt))) {
#ifdef QJS_TEST_CTOR_CACHE_PROBES
        qjs_test_ctor_cache_record_decline();
#endif
        return fast_ctor_decline(state);
    }

    unsigned mode = atomic_load_explicit(&JS_FrameOrdinaryLiteralMode, memory_order_relaxed);
    if (!mode || !(mode & 1) || (mode & 16))
        return fast_ctor_decline(state);

    uint32_t slot =
        (uint32_t)((((uintptr_t)callee >> 4) ^ ((uintptr_t)callee >> 10) ^ ((uintptr_t)b >> 4)) &
                   255u);
    FastCtorMeta *ctor_cache = fast_ctor_cache_rt_ptr(rt);
    if (unlikely(!ctor_cache))
        return fast_ctor_decline(state);
    FastCtorMeta *m = &ctor_cache[slot];
    JSObject *proto_obj = NULL;
    JSFunctionBytecode *init_b = NULL;
    uint32_t bc_sig =
        b->byte_code_len >= 4
            ? (get_u32(b->byte_code_buf) ^ get_u32(b->byte_code_buf + b->byte_code_len - 4) ^
               (uint32_t)b->byte_code_buf[b->byte_code_len >> 1])
            : (b->byte_code_len ? (uint32_t)b->byte_code_buf[0] : 0u);
    if (m->rt_id == (uintptr_t)rt && m->tier != 0 &&
        (is_va_wrapper ? (m->tier >= 3) : (m->tier <= 2)) && m->callee_id == (uintptr_t)callee &&
        m->bc_id == (uintptr_t)b && m->bc_buf_id == (uintptr_t)b->byte_code_buf &&
        m->bc_len == b->byte_code_len && m->bc_sig == bc_sig &&
        m->callee_shape_id == (uintptr_t)callee->shape && m->epoch == FAST_CTOR_PIC_EPOCH(rt) &&
        m->mega_epoch == FAST_CTOR_PIC_MEGA_EPOCH(rt) &&
        m->proto_slot < (uint32_t)callee->shape->prop_count &&
        get_shape_prop(callee->shape)[m->proto_slot].atom == JS_ATOM_prototype &&
        (get_shape_prop(callee->shape)[m->proto_slot].flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
        JSValue pval = callee->prop[m->proto_slot].u.value;
        if (JS_IsObject(pval)) {
            JSObject *po = JS_VALUE_GET_OBJ(pval);
            if ((uintptr_t)po == m->proto_id && po->is_prototype && !po->is_exotic &&
                (uintptr_t)po->shape == m->proto_shape_id) {
                proto_obj = po;
            }
        }
    }
    if (proto_obj && is_va_wrapper) {
        if (m->tier == 4)
            return fast_ctor_decline(state);
        JSObject *cur = proto_obj;
        if (unlikely(m->init_depth != 1)) {
            for (uint8_t d = 1; d < m->init_depth && cur; d++) {
                if (cur->is_exotic || !cur->is_prototype) {
                    cur = NULL;
                    break;
                }
                cur = cur->shape->proto;
            }
        }
        if (cur && (uintptr_t)cur == m->init_holder_id && !cur->is_exotic && cur->is_prototype &&
            (uintptr_t)cur->shape == m->init_holder_shape_id &&
            m->init_slot < (uint32_t)cur->shape->prop_count &&
            get_shape_prop(cur->shape)[m->init_slot].atom == get_u32(b->byte_code_buf + 7) &&
            (get_shape_prop(cur->shape)[m->init_slot].flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
            JSValue iv = cur->prop[m->init_slot].u.value;
            if (JS_IsObject(iv)) {
                JSObject *ifo = JS_VALUE_GET_OBJ(iv);
                if ((uintptr_t)ifo == m->init_fn_id &&
                    ifo->class_id == JS_CLASS_BYTECODE_FUNCTION && !ifo->is_exotic &&
                    (uintptr_t)ifo->shape == m->init_fn_shape_id && ifo->shape->proto &&
                    (uintptr_t)ifo->shape->proto == m->fn_proto_id &&
                    ifo->shape->proto->is_prototype && !ifo->shape->proto->is_exotic &&
                    (uintptr_t)ifo->shape->proto->shape == m->fn_proto_shape_id &&
                    m->apply_slot < (uint32_t)ifo->shape->proto->shape->prop_count &&
                    get_shape_prop(ifo->shape->proto->shape)[m->apply_slot].atom == JS_ATOM_apply &&
                    (get_shape_prop(ifo->shape->proto->shape)[m->apply_slot].flags &
                     JS_PROP_TMASK) == JS_PROP_NORMAL) {
                    JSValue apv = ifo->shape->proto->prop[m->apply_slot].u.value;
                    if (JS_IsObject(apv) && (uintptr_t)JS_VALUE_GET_OBJ(apv) == m->apply_id)
                        init_b = ifo->u.func.function_bytecode;
                }
            }
        }
        if (!init_b)
            proto_obj = NULL;
    }
#ifdef QJS_TEST_CTOR_CACHE_PROBES
    if (proto_obj)
        qjs_test_ctor_cache_record_hit();
#endif
    if (!proto_obj) {
        JSProperty *pr = NULL;
        JSShapeProperty *ps = find_own_property(&pr, callee, JS_ATOM_prototype);
        if (!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value))
            return fast_ctor_decline(state);
        proto_obj = JS_VALUE_GET_OBJ(pr->u.value);
        if (proto_obj->is_exotic || proto_obj->class_id != JS_CLASS_OBJECT)
            return fast_ctor_decline(state);
        proto_obj->is_prototype = true;
#ifdef QJS_TEST_CTOR_CACHE_PROBES
        qjs_test_ctor_cache_record_miss();
#endif

        m->rt_id = (uintptr_t)rt;
        m->callee_id = (uintptr_t)callee;
        m->bc_id = (uintptr_t)b;
        m->bc_buf_id = (uintptr_t)b->byte_code_buf;
        m->bc_len = b->byte_code_len;
        m->bc_sig = bc_sig;
        m->callee_shape_id = (uintptr_t)callee->shape;
        m->proto_id = (uintptr_t)proto_obj;
        m->proto_shape_id = (uintptr_t)proto_obj->shape;
        m->proto_slot = (uint32_t)(pr - callee->prop);
        m->epoch = FAST_CTOR_PIC_EPOCH(rt);
        m->mega_epoch = FAST_CTOR_PIC_MEGA_EPOCH(rt);
        m->init_holder_id = 0;
        m->init_holder_shape_id = 0;
        m->init_depth = 0;
        m->init_fn_id = 0;
        m->init_fn_shape_id = 0;
        m->fn_proto_id = 0;
        m->fn_proto_shape_id = 0;
        m->apply_id = 0;
        m->init_slot = 0;
        m->apply_slot = 0;
        m->cached_shape = NULL;
        m->cached_shape_epoch = 0;
        m->tier = is_va_wrapper ? 4 : 2;
        m->n_fields = 0;
        m->need_undef_varref0 = 0;
        m->ret_this = 0;
        m->want_inline = 0;

        const uint8_t *buf = b->byte_code_buf;
        uint32_t len = b->byte_code_len;
        if (is_va_wrapper) {
            if (b->arg_count != 0 || b->var_count != 2 || b->var_ref_count != 0 ||
                b->closure_var_count != 0 || b->stack_size != 4 || buf[0] != OP_push_this ||
                buf[1] != OP_put_loc0 || buf[2] != OP_special_object ||
                (buf[3] != OP_SPECIAL_OBJECT_ARGUMENTS &&
                 buf[3] != OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) ||
                buf[4] != OP_put_loc1 || buf[5] != OP_get_loc0 || buf[6] != OP_get_field ||
                buf[11] != OP_get_field2 || get_u32(buf + 12) != JS_ATOM_apply ||
                buf[16] != OP_get_loc0_loc1 || buf[17] != OP_call_method ||
                get_u16(buf + 18) != 2 || buf[20] != OP_return_undef) {
                return fast_ctor_decline(state);
            }
            JSAtom init_atom = get_u32(buf + 7);
            JSObject *init_holder = proto_obj;
            JSProperty *init_pr = NULL, *own_apply = NULL, *proto_apply = NULL;
            JSShapeProperty *init_ps = NULL;
            uint8_t init_depth = 0;
            for (uint8_t d = 0; d < 8 && init_holder; d++) {
                if (init_holder->is_exotic || (d > 0 && !init_holder->is_prototype)) {
                    init_holder = NULL;
                    break;
                }
                init_holder->is_prototype = true;
                init_ps = find_own_property(&init_pr, init_holder, init_atom);
                if (init_ps) {
                    init_depth = (uint8_t)(d + 1);
                    break;
                }
                init_holder = init_holder->shape->proto;
            }
            if (!init_holder || !init_ps || (init_ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                !JS_IsObject(init_pr->u.value)) {
                m->tier = 0;
                return fast_ctor_decline(state);
            }
            JSObject *init_fn = JS_VALUE_GET_OBJ(init_pr->u.value);
            if (init_fn->class_id != JS_CLASS_BYTECODE_FUNCTION || init_fn->is_exotic ||
                find_own_property(&own_apply, init_fn, JS_ATOM_apply)) {
                m->tier = 0;
                return fast_ctor_decline(state);
            }
            JSObject *fn_proto = init_fn->shape->proto;
            if (!fn_proto || fn_proto->is_exotic) {
                m->tier = 0;
                return fast_ctor_decline(state);
            }
            JSShapeProperty *apply_ps = find_own_property(&proto_apply, fn_proto, JS_ATOM_apply);
            if (!apply_ps || (apply_ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                !JS_IsObject(proto_apply->u.value)) {
                m->tier = 0;
                return fast_ctor_decline(state);
            }
            JSObject *apply_obj = JS_VALUE_GET_OBJ(proto_apply->u.value);
            if (apply_obj->class_id != JS_CLASS_C_FUNCTION ||
                apply_obj->u.cfunc.cproto != JS_CFUNC_generic_magic ||
                apply_obj->u.cfunc.magic != 0 || apply_obj->u.cfunc.length != 2 ||
                apply_obj->u.cfunc.realm != ctx ||
                apply_obj->u.cfunc.c_function.generic_magic != js_function_apply) {
                m->tier = 0;
                return fast_ctor_decline(state);
            }
            init_b = init_fn->u.func.function_bytecode;
            if (unlikely(!init_b->byte_code_buf && init_b->lazy_state && init_b->realm == ctx))
                (void)qjs_lazy_materialize_func(ctx, init_b);
            if (FRAME_KIND(init_b) == 0 && init_b->byte_code_buf && !js_frame_validate(init_b))
                FRAME_KIND(init_b) = 2;
            if (FRAME_KIND(init_b) == 0) {
                m->tier = 0;
                return fast_ctor_decline(state);
            }
            if (init_b->realm != ctx || !(FRAME_KIND(init_b) & 1) ||
                init_b->func_kind != JS_FUNC_NORMAL || init_b->is_derived_class_constructor ||
                init_b->arg_count > 8 || init_b->var_count > 1 || init_b->var_ref_count != 0 ||
                init_b->closure_var_count != 0 || init_b->stack_size > 8 ||
                init_b->byte_code_len > 128) {
                m->tier = 4;
                return fast_ctor_decline(state);
            }
            fn_proto->is_prototype = true;
            m->init_holder_id = (uintptr_t)init_holder;
            m->init_holder_shape_id = (uintptr_t)init_holder->shape;
            m->init_depth = init_depth;
            m->init_fn_id = (uintptr_t)init_fn;
            m->init_fn_shape_id = (uintptr_t)init_fn->shape;
            m->fn_proto_id = (uintptr_t)fn_proto;
            m->fn_proto_shape_id = (uintptr_t)fn_proto->shape;
            m->apply_id = (uintptr_t)apply_obj;
            m->init_slot = (uint32_t)(init_pr - init_holder->prop);
            m->apply_slot = (uint32_t)(proto_apply - fn_proto->prop);
            m->tier = 3;
            m->n_fields = 0xFF;
            fast_ctor_compile_init(init_b, proto_obj, m);
        } else if (len == 1 && buf[0] == OP_return_undef && b->var_count == 0 &&
                   b->var_ref_count == 0 && b->closure_var_count == 0) {
            m->tier = 1;
        } else if (b->var_count == 1 && b->var_ref_count == 0 && len >= 3 &&
                   buf[0] == OP_push_this && buf[1] == OP_put_loc0) {
            uint32_t k = 2;
            uint8_t n_f = 0, need_vr0 = 0, ret_this = 0;
            bool ok = true;
            if (b->closure_var_count == 1) {
                if (len >= 15 && buf[2] == OP_check_ctor && buf[3] == OP_get_var_ref_check &&
                    buf[4] == 0 && buf[5] == 0 && buf[6] == OP_dup && buf[7] == OP_if_false8 &&
                    buf[8] == 6 && buf[9] == OP_get_loc0 && buf[10] == OP_swap &&
                    buf[11] == OP_call_method && buf[12] == 0 && buf[13] == 0 &&
                    buf[14] == OP_drop) {
                    need_vr0 = 1;
                    k = 15;
                } else {
                    ok = false;
                }
            } else if (b->closure_var_count == 0) {
                if (k < len && buf[k] == OP_check_ctor)
                    k++;
            } else {
                ok = false;
            }
            while (ok && k < len && buf[k] == OP_get_loc0) {
                if (k + 2 == len && buf[k + 1] == OP_return) {
                    ret_this = 1;
                    k += 2;
                    break;
                }
                if (n_f >= 16) {
                    ok = false;
                    break;
                }
                k++;
                uint8_t kind = 0;
                int32_t imm = 0;
                if (!fast_ctor_parse_val(b, buf, len, &k, &kind, &imm) || k + 5 > len ||
                    buf[k] != OP_put_field) {
                    ok = false;
                    break;
                }
                JSAtom atom = get_u32(buf + k + 1);
                k += 5;
                for (uint8_t j = 0; j < n_f; j++) {
                    if (m->atoms[j] == atom) {
                        ok = false;
                        break;
                    }
                }
                if (!ok || !fast_ctor_proto_ok(proto_obj, atom)) {
                    ok = false;
                    break;
                }
                m->src_kind[n_f] = kind;
                m->src_imm[n_f] = imm;
                m->atoms[n_f] = atom;
                n_f++;
            }
            if (ok && ((ret_this && k == len) ||
                       (!ret_this && k + 1 == len && buf[k] == OP_return_undef))) {
                m->tier = 1;
                m->n_fields = n_f;
                m->need_undef_varref0 = need_vr0;
                m->ret_this = ret_this;
            }
        }
        if (m->tier == 2) {
            uint8_t puts = 0;
            bool has_call = false;
            for (uint32_t pos = 0; pos < len && puts <= 8;) {
                uint8_t op = buf[pos];
                uint8_t sz = op < countof(js_frame_opcode_sizes) ? js_frame_opcode_sizes[op] : 0;
                if (unlikely(!sz))
                    break;
                if (op == OP_put_field || op == OP_define_field)
                    puts++;
                else if (op == OP_call || op == OP_tail_call || op == OP_call_method ||
                         op == OP_tail_call_method || op == OP_apply ||
                         (op >= OP_call0 && op <= OP_call3)) {
                    has_call = true;
                    break;
                }
                pos += sz;
            }
            m->want_inline = (!has_call && puts >= 1 && puts <= 8) ? 1 : 0;
        }
    }

    if (is_va_wrapper) {
        if (likely(m->tier == 5 && init_b)) {
            uint8_t n_f = m->n_fields;
            uint8_t truthy[16];
            for (unsigned f = 0; f < n_f; f++) {
                if (m->src_kind[f] == FAST_CTOR_SRC_ARG_OR_DEF) {
                    uint32_t aidx = (uint32_t)m->src_imm[f];
                    if (aidx < incoming_argc) {
                        JSValue a = argv[aidx];
                        int64_t tag = JS_VALUE_GET_TAG(a);
                        int bval;
                        if (tag == JS_TAG_FLOAT64) {
                            double d = JS_VALUE_GET_FLOAT64(a);
                            bval = (!isnan(d) && d != 0.0);
                        } else if (tag == JS_TAG_INT) {
                            bval = (JS_VALUE_GET_INT(a) != 0);
                        } else {
                            bval = fast_ctor_to_bool(a);
                            if (unlikely(bval < 0))
                                return fast_ctor_decline(state);
                        }
                        truthy[f] = (uint8_t)bval;
                    } else {
                        truthy[f] = 0;
                    }
                }
            }
            frame->saved_sp = sp;
            frame->sf.cur_sp = sp;
            frame->sf.cur_pc = pc + 3;
            state->pc = pc;
            state->sp = sp;
            js_frame_begin_c(state);
            OrdSite *site = ord_ctor_site(state, mode, ((uintptr_t)callee) | 1u, ~((uintptr_t)b));
            if (unlikely(!site)) {
                if (!FRAME_CHECKPOINT(frame))
                    frame->sf.cur_sp = NULL;
                js_frame_finish_c(state);
                return fast_ctor_decline(state);
            }
            JSShape *sh = site->new_shape;
            if (unlikely(!(sh && sh == m->cached_shape &&
                           m->cached_shape_epoch == FAST_CTOR_PIC_EPOCH(rt) &&
                           sh->proto == proto_obj && sh->is_hashed && !sh->deleted_prop_count &&
                           sh->prop_count == n_f))) {
                sh = fast_ctor_ensure_shape(ctx, rt, site, proto_obj, n_f, m->atoms);
                if (unlikely(!sh)) {
                    state->pc = pc + 3;
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                m->cached_shape = sh;
                m->cached_shape_epoch = FAST_CTOR_PIC_EPOCH(rt);
            }
            JSProperty props[16];
            uint32_t moved_mask = 0;
            props[0].u.value = JS_UNDEFINED;
            for (unsigned f = 0; f < n_f; f++) {
                uint8_t sk = m->src_kind[f];
                JSValue v;
                if (sk == FAST_CTOR_SRC_ARG_OR_DEF) {
                    if (truthy[f]) {
                        uint32_t aidx = (uint32_t)m->src_imm[f];
                        if (likely(aidx < 32u && !(moved_mask & (1u << aidx)))) {
                            moved_mask |= (1u << aidx);
                            v = argv[aidx];
                        } else {
                            v = js_dup(argv[aidx]);
                        }
                    } else {
                        v = fast_ctor_eval_const(init_b, m->def_kind[f], m->def_imm[f]);
                    }
                } else if (sk == FAST_CTOR_SRC_ARG) {
                    uint32_t aidx = (uint32_t)m->src_imm[f];
                    if (aidx < incoming_argc) {
                        if (likely(aidx < 32u && !(moved_mask & (1u << aidx)))) {
                            moved_mask |= (1u << aidx);
                            v = argv[aidx];
                        } else {
                            v = js_dup(argv[aidx]);
                        }
                    } else {
                        v = JS_UNDEFINED;
                    }
                } else {
                    v = fast_ctor_eval_const(init_b, sk, m->src_imm[f]);
                }
                props[f].u.value = v;
            }
            JSValue this_obj =
                JS_NewObjectFromShape(ctx, js_dup_shape(sh), JS_CLASS_OBJECT, n_f ? props : NULL);
            if (unlikely(JS_IsException(this_obj))) {
                /* JS_NewObjectFromShape already freed every props[0..n_f-1] on failure. */
                for (uint32_t i = 0; i < incoming_argc && i < 32u; i++) {
                    if (moved_mask & (1u << i))
                        argv[i] = JS_UNDEFINED;
                }
                state->pc = pc + 3;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            ctx->interrupt_counter -= 4;
            JSValue old_f0 = argv[-2], old_f1 = argv[-1];
            JSValue *new_sp = argv - 1;
            argv[-2] = this_obj;
            argv[-1] = JS_UNDEFINED;
            state->pc = pc + 3;
            state->sp = new_sp;
            frame->saved_sp = new_sp;
            frame->sf.cur_sp = new_sp;
            frame->sf.cur_pc = pc + 3;
            if (likely(JS_REF_COUNT(callee) > 2)) {
                JS_REF_COUNT(callee) -= 2;
            } else {
                JS_FreeValue(ctx, old_f0);
                JS_FreeValue(ctx, old_f1);
            }
            for (int i = 0; i < incoming_argc; i++) {
                if (likely((uint32_t)i < 32u && (moved_mask & (1u << (uint32_t)i)))) {
                    argv[i] = JS_UNDEFINED;
                } else {
                    JSValue a = argv[i];
                    argv[i] = JS_UNDEFINED;
                    if (JS_VALUE_HAS_REF_COUNT(a)) {
                        void *ap = JS_VALUE_GET_PTR(a);
                        if (likely(JS_REF_COUNT(ap) > 1))
                            --JS_REF_COUNT(ap);
                        else
                            JS_FreeValue(ctx, a);
                    }
                }
            }
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return 2;
        }
        if (m->tier != 3 || !init_b)
            return fast_ctor_decline(state);
        JSAtom out_atoms[16];
        JSValue out_vals[16];
        uint8_t n_f = 0;
        bool hit_unsup = false;
        if (!fast_ctor_eval_init(init_b, incoming_argc, argv, proto_obj, m, out_atoms, out_vals,
                                 &n_f, &hit_unsup)) {
            if (hit_unsup)
                m->tier = 4;
            return fast_ctor_decline(state);
        }
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 3;
        state->pc = pc;
        state->sp = sp;
        js_frame_begin_c(state);
        OrdSite *site = ord_ctor_site(state, mode, ((uintptr_t)callee) | 1u, ~((uintptr_t)b));
        if (!site) {
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return fast_ctor_decline(state);
        }
        if (m->n_fields == 0xFF) {
            m->n_fields = n_f;
            if (n_f)
                memcpy(m->atoms, out_atoms, (size_t)n_f * sizeof(JSAtom));
        }
        JSShape *sh = site->new_shape;
        bool atoms_ok =
            (n_f == m->n_fields && sh && sh == m->cached_shape &&
             m->cached_shape_epoch == FAST_CTOR_PIC_EPOCH(rt) && sh->proto == proto_obj &&
             sh->is_hashed && !sh->deleted_prop_count && sh->prop_count == n_f);
        if (atoms_ok) {
            for (uint8_t f = 0; f < n_f; f++) {
                if (out_atoms[f] != m->atoms[f]) {
                    atoms_ok = false;
                    break;
                }
            }
        }
        if (unlikely(!atoms_ok)) {
            sh = fast_ctor_ensure_shape(ctx, rt, site, proto_obj, n_f, out_atoms);
            if (!sh) {
                state->pc = pc + 3;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            if (n_f == m->n_fields) {
                bool match_m = true;
                for (uint8_t f = 0; f < n_f; f++) {
                    if (out_atoms[f] != m->atoms[f]) {
                        match_m = false;
                        break;
                    }
                }
                if (match_m) {
                    m->cached_shape = sh;
                    m->cached_shape_epoch = FAST_CTOR_PIC_EPOCH(rt);
                }
            }
        }
        JSProperty props[16];
        props[0].u.value = JS_UNDEFINED;
        for (unsigned f = 0; f < n_f; f++)
            props[f].u.value = js_dup(out_vals[f]);
        JSValue this_obj =
            JS_NewObjectFromShape(ctx, js_dup_shape(sh), JS_CLASS_OBJECT, n_f ? props : NULL);
        if (JS_IsException(this_obj)) {
            state->pc = pc + 3;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        ctx->interrupt_counter -= 4;
        JSValue old_f0 = argv[-2], old_f1 = argv[-1];
        JSValue *new_sp = argv - 1;
        argv[-2] = this_obj;
        argv[-1] = JS_UNDEFINED;
        state->pc = pc + 3;
        state->sp = new_sp;
        frame->saved_sp = new_sp;
        frame->sf.cur_sp = new_sp;
        frame->sf.cur_pc = pc + 3;
        if (JS_REF_COUNT(callee) > 2) {
            JS_REF_COUNT(callee) -= 2;
        } else {
            JS_FreeValue(ctx, old_f0);
            JS_FreeValue(ctx, old_f1);
        }
        for (int i = 0; i < incoming_argc; i++) {
            JSValue a = argv[i];
            argv[i] = JS_UNDEFINED;
            if (JS_VALUE_HAS_REF_COUNT(a)) {
                void *ap = JS_VALUE_GET_PTR(a);
                if (likely(JS_REF_COUNT(ap) > 1))
                    --JS_REF_COUNT(ap);
                else
                    JS_FreeValue(ctx, a);
            }
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }

    if (m->tier == 1 &&
        (!m->need_undef_varref0 || (callee->u.func.var_refs && callee->u.func.var_refs[0] &&
                                    JS_IsUndefined(*callee->u.func.var_refs[0]->pvalue)))) {
        frame->saved_sp = sp;
        frame->sf.cur_sp = sp;
        frame->sf.cur_pc = pc + 3;
        state->pc = pc;
        state->sp = sp;
        js_frame_begin_c(state);
        OrdSite *site = ord_ctor_site(state, mode, ((uintptr_t)callee) | 1u, ~((uintptr_t)b));
        if (!site) {
            if (!FRAME_CHECKPOINT(frame))
                frame->sf.cur_sp = NULL;
            js_frame_finish_c(state);
            return fast_ctor_decline(state);
        }
        JSShape *sh = site->new_shape;
        if (unlikely(!(sh && sh == m->cached_shape &&
                       m->cached_shape_epoch == FAST_CTOR_PIC_EPOCH(rt) && sh->proto == proto_obj &&
                       sh->is_hashed && !sh->deleted_prop_count &&
                       sh->prop_count == m->n_fields))) {
            sh = fast_ctor_ensure_shape(ctx, rt, site, proto_obj, m->n_fields, m->atoms);
            if (!sh) {
                state->pc = pc + 3;
                state->exception_pending = true;
                js_frame_finish_c(state);
                return JS_FrameInterpSlow(state);
            }
            m->cached_shape = sh;
            m->cached_shape_epoch = FAST_CTOR_PIC_EPOCH(rt);
        }
        JSProperty props[16];
        uint32_t moved_mask = 0;
        props[0].u.value = JS_UNDEFINED;
        for (unsigned f = 0; f < m->n_fields; f++) {
            JSValue v;
            switch (m->src_kind[f]) {
            case FAST_CTOR_SRC_ARG: {
                uint32_t aidx = (uint32_t)m->src_imm[f];
                if (aidx < incoming_argc) {
                    if (likely(aidx < 32u && !(moved_mask & (1u << aidx)))) {
                        moved_mask |= (1u << aidx);
                        v = argv[aidx];
                    } else {
                        v = js_dup(argv[aidx]);
                    }
                } else {
                    v = JS_UNDEFINED;
                }
                break;
            }
            case FAST_CTOR_SRC_I32:
                v = js_int32(m->src_imm[f]);
                break;
            case FAST_CTOR_SRC_NULL:
                v = JS_NULL;
                break;
            case FAST_CTOR_SRC_UNDEF:
                v = JS_UNDEFINED;
                break;
            case FAST_CTOR_SRC_BOOL:
                v = JS_MKVAL(JS_TAG_BOOL, m->src_imm[f]);
                break;
            default:
                v = js_dup(b->cpool[m->src_imm[f]]);
                break;
            }
            props[f].u.value = v;
        }
        JSValue this_obj = JS_NewObjectFromShape(ctx, js_dup_shape(sh), JS_CLASS_OBJECT,
                                                 m->n_fields ? props : NULL);
        if (unlikely(JS_IsException(this_obj))) {
            for (uint32_t i = 0; i < incoming_argc && i < 32u; i++) {
                if (moved_mask & (1u << i))
                    argv[i] = JS_UNDEFINED;
            }
            state->pc = pc + 3;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameInterpSlow(state);
        }
        ctx->interrupt_counter -= 2;
        JSValue old_f0 = argv[-2], old_f1 = argv[-1];
        JSValue *new_sp = argv - 1;
        argv[-2] = this_obj;
        argv[-1] = JS_UNDEFINED;
        state->pc = pc + 3;
        state->sp = new_sp;
        frame->saved_sp = new_sp;
        frame->sf.cur_sp = new_sp;
        frame->sf.cur_pc = pc + 3;
        if (likely(JS_REF_COUNT(callee) > 2)) {
            JS_REF_COUNT(callee) -= 2;
        } else {
            JS_FreeValue(ctx, old_f0);
            JS_FreeValue(ctx, old_f1);
        }
        for (int i = 0; i < incoming_argc; i++) {
            if (likely((uint32_t)i < 32u && (moved_mask & (1u << (uint32_t)i)))) {
                argv[i] = JS_UNDEFINED;
            } else {
                JSValue a = argv[i];
                argv[i] = JS_UNDEFINED;
                if (JS_VALUE_HAS_REF_COUNT(a)) {
                    void *ap = JS_VALUE_GET_PTR(a);
                    if (likely(JS_REF_COUNT(ap) > 1))
                        --JS_REF_COUNT(ap);
                    else
                        JS_FreeValue(ctx, a);
                }
            }
        }
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return 2;
    }

    if (FRAME_CAPTURED_ARGS(b))
        return fast_ctor_decline(state);
    uint16_t owned_args = incoming_argc < b->arg_count ? b->arg_count : 0;
    JSFrameSegment *segment = state->segment;
    size_t frame_size = FRAME_HEADER_BYTES +
                        sizeof(JSValue) * (owned_args + b->var_count + b->stack_size) +
                        FRAME_CAPTURE_BYTES(b);
    if (frame_size > segment->capacity - segment->used)
        return fast_ctor_decline(state);
    frame->saved_sp = sp;
    frame->sf.cur_sp = sp;
    frame->sf.cur_pc = pc + 3;
    state->pc = pc;
    state->sp = sp;
    js_frame_begin_c(state);
    if (unlikely(js_check_stack_overflow(rt, frame_size))) {
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return fast_ctor_decline(state);
    }
    OrdSite *site = ord_ctor_site(state, mode, ((uintptr_t)callee) | 1u, ~((uintptr_t)b));
    if (!site) {
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return fast_ctor_decline(state);
    }
    JSShape *sh = site->new_shape;
    if (unlikely(!(sh && sh == m->cached_shape &&
                   m->cached_shape_epoch == FAST_CTOR_PIC_EPOCH(rt) && sh->proto == proto_obj &&
                   sh->is_hashed && !sh->deleted_prop_count && sh->prop_count == 0))) {
        sh = fast_ctor_ensure_shape(ctx, rt, site, proto_obj, 0, NULL);
        if (!sh) {
            frame->pending = (uint16_t)(incoming_argc + 2);
            state->pc = pc + 3;
            state->exception_pending = true;
            js_frame_finish_c(state);
            return JS_FrameVarargsSlow(state);
        }
        m->cached_shape = sh;
        m->cached_shape_epoch = FAST_CTOR_PIC_EPOCH(rt);
    }
#undef FAST_CTOR_PIC_ENABLED
#undef FAST_CTOR_PIC_EPOCH
#undef FAST_CTOR_PIC_MEGA_EPOCH
    if (unlikely(state->segment != segment || frame_size > segment->capacity - segment->used)) {
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return fast_ctor_decline(state);
    }
    frame->pending = (uint16_t)(incoming_argc + 2);
    JSProperty dummy_prop;
    dummy_prop.u.value = JS_UNDEFINED;
    JSValue this_obj = JS_NewObjectFromShape(ctx, js_dup_shape(sh), JS_CLASS_OBJECT,
                                             m->want_inline ? &dummy_prop : NULL);
    if (JS_IsException(this_obj)) {
        state->pc = pc + 3;
        state->sp = sp;
        state->exception_pending = true;
        js_frame_finish_c(state);
        return JS_FrameVarargsSlow(state);
    }
    if (unlikely(state->segment != segment || frame_size > segment->capacity - segment->used)) {
        JS_FreeValue(ctx, this_obj);
        frame->pending = 0;
        if (!FRAME_CHECKPOINT(frame))
            frame->sf.cur_sp = NULL;
        js_frame_finish_c(state);
        return fast_ctor_decline(state);
    }
    ctx->interrupt_counter -= 2;
    assert(JS_REF_COUNT(callee) >= 2);
    JS_REF_COUNT(callee)--;
    argv[-2] = this_obj;
    JSFrame *child = (JSFrame *)(segment->data + segment->used);
    segment->used += frame_size;
    state->used_bytes += frame_size;
    js_frame_charge_stack(rt, frame_size);
    child->segment = segment;
    child->frame_bytes = frame_size;
    child->bytecode = b;
    child->this_value = this_obj;
    child->owned_args = owned_args;
    child->pending = 0;
    child->saved_sp = NULL;
    JSValue *base_buf = (JSValue *)((uint8_t *)child + FRAME_HEADER_BYTES);
    JSValue *arg_buf = argv;
    if (owned_args) {
        arg_buf = base_buf;
        for (uint16_t i = 0; i < incoming_argc; i++)
            arg_buf[i] = js_dup(argv[i]);
        for (uint16_t i = incoming_argc; i < owned_args; i++)
            arg_buf[i] = JS_UNDEFINED;
    }
    JSValue *var_buf = base_buf + owned_args;
    for (int i = 0; i < b->var_count; i++)
        var_buf[i] = JS_UNDEFINED;
    JSValue *stack_buf = var_buf + b->var_count;
    child->sf.prev_frame = &frame->sf;
    child->sf.cur_func = func_obj;
    child->sf.arg_buf = arg_buf;
    child->sf.var_buf = var_buf;
    child->sf.var_refs = b->var_ref_count ? (JSVarRef **)(stack_buf + b->stack_size) : NULL;
    child->sf.var_ref_count = b->var_ref_count;
    for (int i = 0; i < b->var_ref_count; i++)
        child->sf.var_refs[i] = NULL;
    child->sf.arg_count = owned_args ? owned_args : incoming_argc;
    child->sf.is_strict_mode = b->is_strict_mode;
    FRAME_INIT_STACK_AUX(&child->sf, true);
    child->sf.cur_pc = NULL;
    child->sf.cur_sp = NULL;
    FRAME_FLAGS(child) = 0;
    FRAME_ROOT(child) = 3;
    rt->current_stack_frame = &child->sf;
    state->frame = child;
    state->pc = b->byte_code_buf;
    state->sp = stack_buf;
    js_frame_finish_c(state);
    return 0;
}

#ifdef QJS_FAST_CONSTRUCT_TRY_MODE
__attribute__((visibility("hidden"), section(".text.qjs_frame"),
               noipa)) int JS_FastConstructTry(JSFrameRegisterState *state)
{
    return js_fast_construct_try_impl(state);
}
#else
__attribute__((visibility("hidden"), section(".text.qjs_frame"),
               noipa)) int JS_FastConstructCall(JSFrameRegisterState *state)
{
    return js_fast_construct_try_impl(state);
}
#endif
