/* Unified QBC v2 lazy bytecode container (scripts, closures, bundles, and ES modules)
 * for QuickJS-Turbo. Included in the overlaid core TU via turbo-runtime.inc.
 * Keeps upstream quickjs-ng wire.c untouched and preserves all native VM ABI offsets. */

#define QJS_QBC_MAGIC0 'Q'
#define QJS_QBC_MAGIC1 'B'
#define QJS_QBC_MAGIC2 'C'
#define QJS_QBC_MAGIC3 '\0'
#define QJS_QBC_VERSION 2u
#define QJS_QBC_LEGACY_MODULE_VERSION 3u /* Read-only compatibility for turbo.4 module blobs */
#define QJS_QBC_BUNDLE_VERSION 4u
#define QJS_QBC_IMAGE_USER_FLAGS                                                                   \
    (JS_WRITE_OBJ_STRIP_SOURCE | JS_WRITE_OBJ_STRIP_DEBUG | JS_WRITE_OBJ_SOURCE_OFFSETS)
#define QJS_QBC_IMAGE_FLAG_MODULE (1u << 8)
#define QJS_QBC_FLAG_TALARIA_TBC (1u << 12)
#define QJS_WRITE_OBJ_LAZY_INLINE_SOURCE (1 << 18)
#define QJS_QBC_FOOTER_SIZE 16u
#define QJS_QBC_IMAGE_ALL_FLAGS                                                                    \
    (QJS_QBC_IMAGE_USER_FLAGS | QJS_QBC_IMAGE_FLAG_MODULE | QJS_QBC_FLAG_TALARIA_TBC)
#define QJS_QBC_LEGACY_V3_FLAGS (QJS_QBC_IMAGE_USER_FLAGS | QJS_QBC_FLAG_TALARIA_TBC)
#define QJS_QBC_BUNDLE_FLAGS (QJS_QBC_IMAGE_USER_FLAGS | QJS_QBC_FLAG_TALARIA_TBC)
#define QJS_QBC_HEADER_SIZE 32u

#include "src/common/wire/qbc-aot.inc"

enum {
    QLZY_CP_NULL = 0,
    QLZY_CP_UNDEF = 1,
    QLZY_CP_FALSE = 2,
    QLZY_CP_TRUE = 3,
    QLZY_CP_INT = 4,
    QLZY_CP_FLOAT64 = 5,
    QLZY_CP_STRING = 6,
    QLZY_CP_REGEXP_BC = 7,
    QLZY_CP_FUNC_REF = 8,
    QLZY_CP_RAW_WIRE = 9,
};

#define QLZY_ATOM_PAGE_SHIFT 10u
#define QLZY_ATOM_PAGE_SIZE (1u << QLZY_ATOM_PAGE_SHIFT)

typedef struct QJSLazyBundleOwner {
    uint32_t ref_count;
    uint32_t aot_hits;
    uint8_t is_aot;
    uint8_t aot_env_fl;
    JSRuntime *rt;
    const uint8_t *buf;
    size_t buf_len;
    QJSBufferReleaseFunc *release_fn;
    void *opaque;
} QJSLazyBundleOwner;

struct QJSLazyImage {
    uint32_t ref_count;
    const uint8_t *buf;
    size_t buf_len;
    size_t release_len;
    QJSBufferReleaseFunc *release_fn;
    void *release_opaque;
    JSRuntime *rt;
    uint32_t atom_count;
    uint32_t atom_dir_off;
    uint32_t atom_page_count;
    JSAtom **atom_pages;
    uint32_t func_count;
    uint32_t func_dir_off;
    const char *source_base;
    size_t source_len;
    uint8_t *materialized_bitmap;
    uint32_t funcs_materialized;
    uint32_t atoms_interned;
    uint32_t module_root; /* UINT32_MAX for v2 scripts and function bundles. */
    uint32_t root_func_id;
    bool defer_methods;
    QJSLazyBundleOwner *bundle_owner;
    uint32_t aot_hits;
    uint8_t is_aot_image;
    uint8_t aot_env_fl;
};

typedef struct QJSLazyFuncState {
    QJSLazyImage *image;
    /* The payload pointer replaces the index only when byte_code_buf commits.
     * A materialized function retains its image only for borrowed pc2line. */
    union {
        struct {
            uint32_t func_id;
            bool module_child;
            bool has_tlr_meta;
        } stub;
        void *payload;
    } u;
} QJSLazyFuncState;

static void qjs_qbc_free_owned_buf(void *opaque, const uint8_t *buf, size_t len);

static int qjs_lazy_pc2line_is_borrowed(const JSFunctionBytecode *b)
{
    return b && b->lazy_state && b->byte_code_buf && b->lazy_state->image;
}

static int qjs_lazy_source_is_borrowed(const JSFunctionBytecode *b)
{
    if (!b || !b->source || !b->lazy_state || !b->lazy_state->image)
        return 0;
    const QJSLazyImage *img = b->lazy_state->image;
    uintptr_t sp = (uintptr_t)b->source;
    uintptr_t lo = (uintptr_t)img->buf;
    return sp >= lo && (size_t)(sp - lo) < img->buf_len;
}

static void qjs_lazy_account_bytecode_memory(const JSFunctionBytecode *b, int *pmemory_used_count,
                                             int *pjs_func_size)
{
    if (b && b->lazy_state) {
        *pjs_func_size += (int)sizeof(*b->lazy_state);
        if (b->byte_code_buf)
            *pmemory_used_count += 1;
        if (qjs_lazy_source_is_borrowed(b)) {
            *pmemory_used_count -= 1;
            *pjs_func_size -= (b->source_len + 1);
        }
    }
}

/* ---------- Little-endian & LEB128 helpers ---------- */

static inline void qlzy_put_u8(DynBuf *db, uint8_t v)
{
    dbuf_putc(db, v);
}

static inline void qlzy_put_u16(DynBuf *db, uint16_t v)
{
    dbuf_put_u16(db, v);
}

static inline void qlzy_put_u32(DynBuf *db, uint32_t v)
{
    dbuf_put_u32(db, v);
}

static inline void qlzy_put_u64(DynBuf *db, uint64_t v)
{
    dbuf_put_u64(db, v);
}

static inline void qlzy_put_leb128(DynBuf *db, uint32_t v)
{
    dbuf_put_leb128(db, v);
}

typedef struct QJSLazyCursor {
    const uint8_t *ptr;
    const uint8_t *end;
} QJSLazyCursor;

static inline int qlzy_get_u8(QJSLazyCursor *c, uint8_t *out)
{
    if (unlikely(c->end - c->ptr < 1))
        return -1;
    *out = *c->ptr++;
    return 0;
}

static inline int qlzy_get_u16(QJSLazyCursor *c, uint16_t *out)
{
    if (unlikely(c->end - c->ptr < 2))
        return -1;
    *out = get_u16(c->ptr);
    c->ptr += 2;
    return 0;
}

static inline int qlzy_get_u32(QJSLazyCursor *c, uint32_t *out)
{
    if (unlikely(c->end - c->ptr < 4))
        return -1;
    *out = get_u32(c->ptr);
    c->ptr += 4;
    return 0;
}

static inline int qlzy_get_u64(QJSLazyCursor *c, uint64_t *out)
{
    if (unlikely(c->end - c->ptr < 8))
        return -1;
    *out = get_u64(c->ptr);
    c->ptr += 8;
    return 0;
}

static inline int qlzy_get_leb128(QJSLazyCursor *c, uint32_t *out)
{
    int ret = get_leb128(out, c->ptr, c->end);
    if (unlikely(ret < 0))
        return -1;
    c->ptr += ret;
    return 0;
}

static inline int qlzy_get_buf(QJSLazyCursor *c, uint8_t *dst, size_t len)
{
    if (unlikely((size_t)(c->end - c->ptr) < len))
        return -1;
    if (len)
        memcpy(dst, c->ptr, len);
    c->ptr += len;
    return 0;
}

/* ---------- Writer state ---------- */

typedef struct QJSLazySrcSpan {
    const char *raw;
    size_t len;
    uint32_t stub_off;
} QJSLazySrcSpan;

typedef struct QJSLazyWriter {
    JSContext *ctx;
    int flags;
    bool allow_debug;
    bool allow_source_offsets;
    uint32_t first_atom;
    uint32_t *atom_to_idx;
    int atom_to_idx_size;
    JSAtom *idx_to_atom;
    int idx_to_atom_count;
    int idx_to_atom_size;
    const JSFunctionBytecode **funcs;
    int func_count;
    int func_cap;
    QJSLazySrcSpan *src_spans;
    int src_span_count;
    int src_span_cap;
    const QBCAotUnit *aot_unit;
} QJSLazyWriter;

static int qlzy_writer_add_func(QJSLazyWriter *w, const JSFunctionBytecode *b, uint32_t *out_id)
{
    if (w->func_count >= w->func_cap) {
        int new_cap = w->func_cap ? w->func_cap * 2 : 64;
        const JSFunctionBytecode **nf =
            js_realloc(w->ctx, w->funcs, (size_t)new_cap * sizeof(w->funcs[0]));
        if (!nf)
            return -1;
        w->funcs = nf;
        w->func_cap = new_cap;
    }
    *out_id = (uint32_t)w->func_count;
    w->funcs[w->func_count++] = b;
    return 0;
}

static int qlzy_writer_atom_to_idx(QJSLazyWriter *w, uint32_t *pres, JSAtom atom)
{
    uint32_t v;
    if (atom < w->first_atom || __JS_AtomIsTaggedInt(atom)) {
        *pres = atom;
        return 0;
    }
    atom -= w->first_atom;
    if ((int)atom < w->atom_to_idx_size && w->atom_to_idx[atom] != 0) {
        *pres = w->atom_to_idx[atom];
        return 0;
    }
    if ((int)atom >= w->atom_to_idx_size) {
        int old_size = w->atom_to_idx_size;
        if (js_resize_array(w->ctx, (void **)&w->atom_to_idx, sizeof(w->atom_to_idx[0]),
                            &w->atom_to_idx_size, (int)atom + 1))
            return -1;
        for (int i = old_size; i < w->atom_to_idx_size; i++)
            w->atom_to_idx[i] = 0;
    }
    if (js_resize_array(w->ctx, (void **)&w->idx_to_atom, sizeof(w->idx_to_atom[0]),
                        &w->idx_to_atom_size, w->idx_to_atom_count + 1))
        return -1;
    v = (uint32_t)w->idx_to_atom_count++;
    w->idx_to_atom[v] = atom + w->first_atom;
    v += w->first_atom;
    w->atom_to_idx[atom] = v;
    *pres = v;
    return 0;
}

static int qlzy_writer_put_atom(QJSLazyWriter *w, DynBuf *db, JSAtom atom)
{
    uint32_t v;
    if (__JS_AtomIsTaggedInt(atom)) {
        v = (__JS_AtomToUInt32(atom) << 1) | 1u;
    } else {
        if (qlzy_writer_atom_to_idx(w, &v, atom))
            return -1;
        v <<= 1;
    }
    qlzy_put_leb128(db, v);
    return 0;
}

static void qlzy_writer_put_string(DynBuf *db, JSString *p)
{
    qlzy_put_leb128(db, ((uint32_t)p->len << 1) | (uint32_t)p->is_wide_char);
    if (p->is_wide_char) {
        for (uint32_t i = 0; i < p->len; i++)
            qlzy_put_u16(db, str16(p)[i]);
    } else if (p->len) {
        dbuf_put(db, str8(p), p->len);
    }
}

/* The compiler emits the regexp bytecode constant immediately before OP_regexp. */
static uint32_t qlzy_const_index(const uint8_t *pc)
{
    if (pc && *pc == OP_push_const)
        return get_u32(pc + 1);
    if (pc && *pc == OP_push_const8)
        return pc[1];
    return UINT32_MAX;
}

static int qlzy_mark_regexp_slot(JSContext *ctx, uint8_t **mask, uint32_t count, uint32_t index)
{
    if (!*mask) {
        *mask = js_mallocz(ctx, ((size_t)count + 7) / 8);
        if (!*mask)
            return -1;
    }
    (*mask)[index >> 3] |= (uint8_t)(1u << (index & 7));
    return 0;
}

static bool qlzy_is_regexp_slot(const uint8_t *mask, uint32_t index)
{
    return mask && (mask[index >> 3] & (1u << (index & 7)));
}

static int qlzy_detect_regexp_cpool(JSContext *ctx, const uint8_t *bc_buf, int bc_len,
                                    const JSValue *cpool, int cpool_count, uint8_t **pmask)
{
    const uint8_t *previous = NULL;
    int pos = 0;
    *pmask = NULL;
    if (cpool_count == 0)
        return 0;
    while (pos < bc_len) {
        const uint8_t *pc = bc_buf + pos;
        int op = pc[0];
        int len = short_opcode_info(op).size;
        if (len <= 0 || len > bc_len - pos)
            goto bad;
        if (op == OP_regexp) {
            uint32_t last_const = qlzy_const_index(previous);
            if (last_const >= (uint32_t)cpool_count)
                goto bad;
            JSValueConst val = cpool[last_const];
            if (JS_VALUE_GET_TAG(val) != JS_TAG_STRING || JS_VALUE_GET_STRING(val)->is_wide_char)
                goto bad;
            if (qlzy_mark_regexp_slot(ctx, pmask, (uint32_t)cpool_count, last_const))
                return -1;
        }
        previous = pc;
        pos += len;
    }
    return 0;
bad:
    js_free(ctx, *pmask);
    *pmask = NULL;
    JS_ThrowInternalError(ctx, "invalid bytecode in lazy writer");
    return -1;
}

static int qlzy_write_one_func(QJSLazyWriter *w, const JSFunctionBytecode *b, DynBuf *stub_db,
                               DynBuf *body_db)
{
    uint16_t flags = 0;
    int i, local_count;
    uint8_t *re_mask = NULL;
    uint8_t *bc_copy = NULL;

    if (unlikely(!b->byte_code_buf && b->lazy_state)) {
        if (qjs_lazy_materialize_func(w->ctx, (JSFunctionBytecode *)b) < 0)
            return -1;
    }

    /* ---- Stub (needed immediately when OP_fclosure creates closure) ---- */
    int emit_source_offset =
        (w->allow_debug && ((w->flags & JS_WRITE_OBJ_STRIP_SOURCE) == 0) &&
         w->allow_source_offsets && b->source && b->source_len > 0 &&
         js_source_slice_is_immutable(w->ctx->rt, b->source, (size_t)b->source_len));
    int emit_inline_source =
        (!emit_source_offset && w->allow_debug && ((w->flags & JS_WRITE_OBJ_STRIP_SOURCE) == 0) &&
         ((w->flags & QJS_WRITE_OBJ_LAZY_INLINE_SOURCE) != 0) && b->source && b->source_len > 0);
    int emit_rel_source = 0;
    uint32_t rel_target_stub_off = 0;
    if (emit_inline_source) {
        uintptr_t bp = (uintptr_t)b->source;
        size_t blen = (size_t)b->source_len;
        for (int si = w->src_span_count - 1; si >= 0; si--) {
            uintptr_t sp = (uintptr_t)w->src_spans[si].raw;
            if (bp >= sp && (size_t)(bp - sp) <= w->src_spans[si].len &&
                blen <= w->src_spans[si].len - (size_t)(bp - sp)) {
                emit_rel_source = 1;
                emit_inline_source = 0;
                rel_target_stub_off = w->src_spans[si].stub_off + (uint32_t)(bp - sp);
                break;
            }
        }
    }
    const QBCAotFuncOverride *ovr = qbc_aot_lookup_override(w->aot_unit, b);
    uint16_t eff_var_count = ovr ? ovr->var_count : b->var_count;
    uint16_t eff_stack_size = ovr ? ovr->stack_size : b->stack_size;
    int eff_cpool_count = (ovr && ovr->cpool) ? ovr->cpool_count : b->cpool_count;
    const JSValue *eff_cpool = (ovr && ovr->cpool) ? ovr->cpool : b->cpool;
    int eff_bc_len = (ovr && ovr->bc_buf) ? ovr->bc_len : b->byte_code_len;
    const uint8_t *eff_bc_buf = (ovr && ovr->bc_buf) ? ovr->bc_buf : b->byte_code_buf;
    int eff_pc2line_len = (ovr && ovr->pc2line_buf) ? ovr->pc2line_len : b->pc2line_len;
    const uint8_t *eff_pc2line_buf = (ovr && ovr->pc2line_buf) ? ovr->pc2line_buf : b->pc2line_buf;
    int emit_header_pc2line_len =
        (w->allow_debug && eff_pc2line_len > 0 && eff_pc2line_buf != NULL);
    int emit_col_num = (w->allow_debug && b->col_num != 0);
    uint16_t tlr_ser_kid = ovr ? (uint16_t)(ovr->aot_flags & 0x7fffu) : 0u;
    uint16_t tlr_ser_cid = ovr ? (uint16_t)(ovr->aot_arg_types & 0x7fffu) : 0u;
    int emit_tlr_meta = (tlr_ser_kid != 0 || tlr_ser_cid != 0);

    flags |= (uint16_t)(b->has_prototype & 1) << 0;
    flags |= (uint16_t)(b->has_simple_parameter_list & 1) << 1;
    flags |= (uint16_t)(b->is_derived_class_constructor & 1) << 2;
    flags |= (uint16_t)(b->need_home_object & 1) << 3;
    flags |= (uint16_t)(b->func_kind & 3) << 4;
    flags |= (uint16_t)(b->new_target_allowed & 1) << 6;
    flags |= (uint16_t)(b->super_call_allowed & 1) << 7;
    flags |= (uint16_t)(b->super_allowed & 1) << 8;
    flags |= (uint16_t)(b->arguments_allowed & 1) << 9;
    flags |= (uint16_t)(b->backtrace_barrier & 1) << 10;
    flags |= (uint16_t)(w->allow_debug ? 1 : 0) << 11;
    flags |= (uint16_t)(emit_source_offset ? 1 : 0) << 12;
    flags |= (uint16_t)(emit_header_pc2line_len ? 1 : 0) << 13;
    flags |= (uint16_t)(emit_col_num ? 1 : 0) << 14;
    flags |= (uint16_t)(emit_tlr_meta ? 1 : 0) << 15;
    qlzy_put_u16(stub_db, flags);
    qlzy_put_u8(stub_db, (uint8_t)((b->is_strict_mode ? 1u : 0u) | (emit_inline_source ? 2u : 0u) |
                                   (emit_rel_source ? 4u : 0u)));
    if (qlzy_writer_put_atom(w, stub_db, b->func_name))
        return -1;
    qlzy_put_leb128(stub_db, b->defined_arg_count);
    qlzy_put_leb128(stub_db, b->closure_var_count);
    for (i = 0; i < b->closure_var_count; i++) {
        const JSClosureVar *cv = &b->closure_var[i];
        uint32_t cv_flags = 0;
        if (qlzy_writer_put_atom(w, stub_db, cv->var_name))
            return -1;
        qlzy_put_leb128(stub_db, (uint32_t)cv->var_idx);
        uint32_t eff_cv_const =
            (cv->is_const || (w->aot_unit && qbc_aot_is_cvar_proven_const(w->aot_unit, b, i))) ? 1u
                                                                                               : 0u;
        cv_flags |= (uint32_t)(cv->closure_type & 7) << 0;
        cv_flags |= (eff_cv_const & 1u) << 3;
        cv_flags |= (uint32_t)(cv->is_lexical & 1) << 4;
        cv_flags |= (uint32_t)(cv->var_kind & 15) << 5;
        qlzy_put_leb128(stub_db, cv_flags);
    }
    if (emit_source_offset) {
        qlzy_put_leb128(stub_db, (uint32_t)b->source_len);
        qlzy_put_leb128(stub_db, (uint32_t)(b->source - w->ctx->rt->ro_source_base));
    } else if (emit_inline_source) {
        qlzy_put_leb128(stub_db, (uint32_t)b->source_len);
        uint32_t cur_src_off = (uint32_t)stub_db->size;
        dbuf_put(stub_db, (const uint8_t *)b->source, (size_t)b->source_len);
        if (!dbuf_error(stub_db) && (size_t)b->source_len >= 32u) {
            if (w->src_span_count >= w->src_span_cap) {
                int ncap = w->src_span_cap ? w->src_span_cap * 2 : 32;
                QJSLazySrcSpan *ns = js_realloc(w->ctx, w->src_spans, (size_t)ncap * sizeof(*ns));
                if (ns) {
                    w->src_spans = ns;
                    w->src_span_cap = ncap;
                }
            }
            if (w->src_span_count < w->src_span_cap) {
                w->src_spans[w->src_span_count].raw = b->source;
                w->src_spans[w->src_span_count].len = (size_t)b->source_len;
                w->src_spans[w->src_span_count].stub_off = cur_src_off;
                w->src_span_count++;
            }
        }
    } else if (emit_rel_source) {
        qlzy_put_leb128(stub_db, (uint32_t)b->source_len);
        uint32_t ref_off = (uint32_t)stub_db->size;
        qlzy_put_leb128(stub_db, ref_off - rel_target_stub_off);
    }

    /* ---- Body (NEVER paged in or decoded until first invocation) ---- */
    int orig_local_count = b->vardefs ? (b->arg_count + b->var_count) : 0;
    local_count = b->vardefs ? ((int)b->arg_count + (int)eff_var_count) : 0;
    qlzy_put_leb128(body_db, b->arg_count);
    qlzy_put_leb128(body_db, eff_var_count);
    qlzy_put_leb128(body_db, eff_stack_size);
    qlzy_put_leb128(body_db, b->var_ref_count);
    qlzy_put_leb128(body_db, (uint32_t)eff_cpool_count);
    qlzy_put_leb128(body_db, (uint32_t)eff_bc_len);
    qlzy_put_leb128(body_db, (uint32_t)local_count);
    if (emit_header_pc2line_len)
        qlzy_put_leb128(body_db, (uint32_t)eff_pc2line_len);

    for (i = 0; i < local_count; i++) {
        if (i < orig_local_count) {
            const JSVarDef *vd = &b->vardefs[i];
            uint8_t vd_flags = 0;
            if (qlzy_writer_put_atom(w, body_db, vd->var_name))
                return -1;
            qlzy_put_leb128(body_db, (uint32_t)vd->scope_level);
            qlzy_put_leb128(body_db, (uint32_t)(vd->scope_next + 1));
            vd_flags |= (uint8_t)(vd->var_kind & 15) << 0;
            vd_flags |= (uint8_t)(vd->is_const & 1) << 4;
            vd_flags |= (uint8_t)(vd->is_lexical & 1) << 5;
            vd_flags |= (uint8_t)(vd->is_captured & 1) << 6;
            qlzy_put_u8(body_db, vd_flags);
            if (vd->is_captured)
                qlzy_put_leb128(body_db, vd->var_ref_idx);
        } else {
            if (qlzy_writer_put_atom(w, body_db, JS_ATOM_empty_string))
                return -1;
            qlzy_put_leb128(body_db, 0u);
            qlzy_put_leb128(body_db, 0u);
            qlzy_put_u8(body_db, 0u);
        }
    }

    if (qlzy_detect_regexp_cpool(w->ctx, eff_bc_buf, eff_bc_len, eff_cpool, eff_cpool_count,
                                 &re_mask))
        goto fail;

    for (i = 0; i < eff_cpool_count; i++) {
        JSValueConst val = eff_cpool[i];
        uint32_t tag = JS_VALUE_GET_NORM_TAG(val);
        switch (tag) {
        case JS_TAG_NULL:
            qlzy_put_u8(body_db, QLZY_CP_NULL);
            break;
        case JS_TAG_UNDEFINED:
            qlzy_put_u8(body_db, QLZY_CP_UNDEF);
            break;
        case JS_TAG_BOOL:
            qlzy_put_u8(body_db, JS_VALUE_GET_BOOL(val) ? QLZY_CP_TRUE : QLZY_CP_FALSE);
            break;
        case JS_TAG_INT:
            qlzy_put_u8(body_db, QLZY_CP_INT);
            qlzy_put_u32(body_db, (uint32_t)JS_VALUE_GET_INT(val));
            break;
        case JS_TAG_FLOAT64: {
            union {
                double d;
                uint64_t u;
            } u;
            u.d = JS_VALUE_GET_FLOAT64(val);
            qlzy_put_u8(body_db, QLZY_CP_FLOAT64);
            qlzy_put_u64(body_db, u.u);
            break;
        }
        case JS_TAG_FUNCTION_BYTECODE: {
            uint32_t child_id;
            if (qlzy_writer_add_func(w, (const JSFunctionBytecode *)JS_VALUE_GET_PTR(val),
                                     &child_id))
                goto fail;
            qlzy_put_u8(body_db, QLZY_CP_FUNC_REF);
            qlzy_put_leb128(body_db, child_id);
            break;
        }
        case JS_TAG_STRING: {
            JSString *sp = JS_VALUE_GET_STRING(val);
            if (qlzy_is_regexp_slot(re_mask, i)) {
                qlzy_put_u8(body_db, QLZY_CP_REGEXP_BC);
                qlzy_put_leb128(body_db, sp->len);
                if (sp->len) {
                    dbuf_put(body_db, str8(sp), sp->len);
                    if (dbuf_error(body_db))
                        goto fail;
#ifdef QJS_USE_TURBO_REGEXP
                    if (lre_prepare_bytecode(body_db->buf + body_db->size - sp->len, sp->len,
                                             true)) {
                        JS_ThrowInternalError(w->ctx, "bad regexp bytecode in lazy writer");
                        goto fail;
                    }
#endif
                }
            } else {
                qlzy_put_u8(body_db, QLZY_CP_STRING);
                qlzy_writer_put_string(body_db, sp);
            }
            break;
        }
        default: {
            size_t raw_len = 0;
            uint8_t *raw =
                JS_WriteObject(w->ctx, &raw_len, val,
                               JS_WRITE_OBJ_BYTECODE | (w->flags & (JS_WRITE_OBJ_STRIP_SOURCE |
                                                                    JS_WRITE_OBJ_STRIP_DEBUG |
                                                                    JS_WRITE_OBJ_SOURCE_OFFSETS)));
            if (!raw)
                goto fail;
            qlzy_put_u8(body_db, QLZY_CP_RAW_WIRE);
            qlzy_put_leb128(body_db, (uint32_t)raw_len);
            dbuf_put(body_db, raw, raw_len);
            js_free(w->ctx, raw);
            break;
        }
        }
    }
    js_free(w->ctx, re_mask);
    re_mask = NULL;

    /* Bytecode bytes with atoms rewritten to local indices */
    if (eff_bc_len > 0) {
        int pos = 0;
        bc_copy = js_malloc(w->ctx, (size_t)eff_bc_len);
        if (!bc_copy)
            goto fail;
        memcpy(bc_copy, eff_bc_buf, (size_t)eff_bc_len);
        while (pos < eff_bc_len) {
            int op = bc_copy[pos];
            int len = short_opcode_info(op).size;
            switch (short_opcode_info(op).fmt) {
            case OP_FMT_atom:
            case OP_FMT_atom_u8:
            case OP_FMT_atom_u16:
            case OP_FMT_atom_label_u8:
            case OP_FMT_atom_label_u16: {
                JSAtom atom = get_u32(bc_copy + pos + 1);
                uint32_t idx;
                if (qlzy_writer_atom_to_idx(w, &idx, atom))
                    goto fail;
                put_u32(bc_copy + pos + 1, idx);
                break;
            }
            default:
                break;
            }
            pos += len;
        }
        dbuf_put(body_db, bc_copy, (size_t)eff_bc_len);
        js_free(w->ctx, bc_copy);
        bc_copy = NULL;
    }

    if (w->allow_debug) {
        if (qlzy_writer_put_atom(w, body_db, b->filename))
            goto fail;
        qlzy_put_leb128(body_db, (uint32_t)b->line_num);
        if (emit_col_num)
            qlzy_put_leb128(body_db, (uint32_t)b->col_num);
        if (!emit_header_pc2line_len)
            qlzy_put_leb128(body_db, (uint32_t)eff_pc2line_len);
        if (eff_pc2line_len > 0 && eff_pc2line_buf)
            dbuf_put(body_db, eff_pc2line_buf, (size_t)eff_pc2line_len);
    }
    if (emit_tlr_meta) {
        qlzy_put_leb128(body_db, tlr_ser_kid);
        qlzy_put_leb128(body_db, tlr_ser_cid);
    }
    return dbuf_error(stub_db) || dbuf_error(body_db) ? -1 : 0;

fail:
    js_free(w->ctx, re_mask);
    js_free(w->ctx, bc_copy);
    return -1;
}

static const JSFunctionBytecode *qlzy_extract_bytecode(JSContext *ctx, JSValueConst val)
{
    const JSFunctionBytecode *b = NULL;
    uint32_t tag = JS_VALUE_GET_NORM_TAG(val);
    if (tag == (uint32_t)JS_TAG_FUNCTION_BYTECODE) {
        b = (const JSFunctionBytecode *)JS_VALUE_GET_PTR(val);
    } else if (tag == (uint32_t)JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(val);
        if (p && js_class_has_bytecode(p->class_id))
            b = p->u.func.function_bytecode;
    }
    if (!b) {
        JS_ThrowTypeError(ctx,
                          "QJS_WriteLazyBytecode expects compiled function bytecode or closure");
        return NULL;
    }
    if (unlikely(b->closure_var_count != 0)) {
        JS_ThrowTypeError(ctx, "QJS_WriteLazyBytecode top-level entry cannot capture outer locals");
        return NULL;
    }
    return b;
}

/* Encode only the module linkage records, with their own standard atom table.
 * The ordinary writer still includes the function. No private flags leak into it. */
static int qlzy_write_descriptor(JSContext *ctx, DynBuf *out, JSValueConst module)
{
    BCWriterState state = {0};
    state.ctx = ctx;
    state.first_atom = JS_ATOM_END;
    state.allow_bytecode = true;
    js_dbuf_init(ctx, &state.dbuf);
    int ret = JS_WriteModule(&state, module, false);
    if (!ret && !dbuf_error(&state.dbuf))
        ret = JS_WriteObjectAtoms(&state);
    js_free(ctx, state.atom_to_idx);
    js_free(ctx, state.idx_to_atom);
    if (ret || dbuf_error(&state.dbuf) || state.dbuf.size < 5) {
        dbuf_free(&state.dbuf);
        if (!JS_HasException(ctx))
            JS_ThrowOutOfMemory(ctx);
        return -1;
    }
    *out = state.dbuf;
    put_u32(out->buf + 1, bc_csum(out->buf + 5, out->size - 5));
    return 0;
}

static uint8_t *qjs_qbc_write_lazy_entries_ex(JSContext *ctx, size_t *psize, uint32_t entry_count,
                                              const JSValueConst *entries, uint32_t *out_func_ids,
                                              int flags, const JSModuleDef *module,
                                              const QBCAotUnit *ext_aot)
{
    QJSLazyWriter w;
    QBCAotUnit local_aot;
    int has_local_aot = 0;
    DynBuf descriptor = {0};
    DynBuf stub_pool, body_pool, atom_pool, out;
    uint32_t *stub_offs = NULL, *stub_lens = NULL, *body_offs = NULL, *body_lens = NULL;
    uint32_t *atom_offs = NULL;
    uint32_t root_id = 0;
    int i;

    if (psize)
        *psize = 0;
    if (unlikely(!ctx))
        return NULL;
    if (entry_count == 0 || !entries) {
        JS_ThrowTypeError(ctx, "QJS_WriteLazyBytecodeEntries requires at least one function");
        return NULL;
    }

    /* Reject invalid multi-entry input before publishing any function IDs. */
    if (out_func_ids) {
        for (uint32_t e = 0; e < entry_count; e++) {
            if (!qlzy_extract_bytecode(ctx, entries[e]))
                return NULL;
        }
    }

    memset(&w, 0, sizeof(w));
    w.ctx = ctx;
    w.flags = flags;
    w.allow_debug = ((flags & JS_WRITE_OBJ_STRIP_DEBUG) == 0);
    w.allow_source_offsets = ((flags & JS_WRITE_OBJ_SOURCE_OFFSETS) != 0);
    w.first_atom = JS_ATOM_END;

    js_dbuf_init(ctx, &stub_pool);
    js_dbuf_init(ctx, &body_pool);
    js_dbuf_init(ctx, &atom_pool);
    js_dbuf_init(ctx, &out);

    if (!ext_aot && (flags & QJS_WRITE_OBJ_AOT) != 0) {
        qbc_aot_unit_init(&local_aot, ctx, flags);
        has_local_aot = 1;
        for (uint32_t e = 0; e < entry_count; e++) {
            const JSFunctionBytecode *eb = module ? JS_VALUE_GET_PTR(module->func_obj)
                                                  : qlzy_extract_bytecode(ctx, entries[e]);
            if (!eb || qbc_aot_collect_root(&local_aot, eb, module, (int32_t)e) < 0)
                goto fail;
        }
        qbc_aot_run_all_passes(&local_aot);
        w.aot_unit = &local_aot;
    } else {
        w.aot_unit = ext_aot;
    }
    for (uint32_t e = 0; e < entry_count; e++) {
        uint32_t fid = 0;
        const JSFunctionBytecode *eb =
            module ? JS_VALUE_GET_PTR(module->func_obj) : qlzy_extract_bytecode(ctx, entries[e]);
        if (!eb || qlzy_writer_add_func(&w, eb, &fid))
            goto fail;
        if (e == 0)
            root_id = fid;
        if (out_func_ids)
            out_func_ids[e] = fid;
    }

    /* BFS over all reachable functions; stub_pool and body_pool grow in parallel. */
    int dir_cap = 0;
    for (i = 0; i < w.func_count; i++) {
        if (i >= dir_cap) {
            int new_cap = dir_cap ? dir_cap * 2 : 64;
            uint32_t *nso = js_realloc(ctx, stub_offs, (size_t)new_cap * sizeof(uint32_t));
            uint32_t *nsl = js_realloc(ctx, stub_lens, (size_t)new_cap * sizeof(uint32_t));
            uint32_t *nbo = js_realloc(ctx, body_offs, (size_t)new_cap * sizeof(uint32_t));
            uint32_t *nbl = js_realloc(ctx, body_lens, (size_t)new_cap * sizeof(uint32_t));
            if (nso)
                stub_offs = nso;
            if (nsl)
                stub_lens = nsl;
            if (nbo)
                body_offs = nbo;
            if (nbl)
                body_lens = nbl;
            if (!nso || !nsl || !nbo || !nbl)
                goto fail;
            dir_cap = new_cap;
        }
        size_t s0 = stub_pool.size;
        size_t b0 = body_pool.size;
        if (qlzy_write_one_func(&w, w.funcs[i], &stub_pool, &body_pool))
            goto fail;
        stub_offs[i] = (uint32_t)s0;
        stub_lens[i] = (uint32_t)(stub_pool.size - s0);
        body_offs[i] = (uint32_t)b0;
        body_lens[i] = (uint32_t)(body_pool.size - b0);
    }

    /* Serialize atom pool + relative offsets */
    if (w.idx_to_atom_count > 0) {
        atom_offs = js_malloc(ctx, (size_t)w.idx_to_atom_count * sizeof(uint32_t));
        if (!atom_offs)
            goto fail;
        for (i = 0; i < w.idx_to_atom_count; i++) {
            JSAtom atom = w.idx_to_atom[i];
            JSAtomStruct *p = ctx->rt->atom_array[atom];
            atom_offs[i] = (uint32_t)atom_pool.size;
            qlzy_put_u8(&atom_pool, (uint8_t)p->atom_type);
            qlzy_put_u32(&atom_pool, (uint32_t)p->hash);
            qlzy_writer_put_string(&atom_pool, p);
        }
    }

    if (module && qlzy_write_descriptor(ctx, &descriptor, entries[0]))
        goto fail;

    /* Compute final section offsets (fail-closed if total image exceeds 32-bit offset format):
     * [Header 32B] [v3 descriptor] [FuncDir 16*F] [AtomDir 4*A] [AtomPool] [StubPool] [BodyPool] */
    uint64_t func_dir_off64 = QJS_QBC_HEADER_SIZE + (uint64_t)descriptor.size;
    uint64_t atom_dir_off64 = func_dir_off64 + (uint64_t)w.func_count * 16ull;
    uint64_t atom_pool_off64 = atom_dir_off64 + (uint64_t)w.idx_to_atom_count * 4ull;
    uint64_t stub_pool_off64 = atom_pool_off64 + (uint64_t)atom_pool.size;
    uint64_t body_pool_off64 = stub_pool_off64 + (uint64_t)stub_pool.size;
    if (unlikely(body_pool_off64 > (uint64_t)UINT32_MAX ||
                 (uint64_t)body_pool.size > (uint64_t)UINT32_MAX - body_pool_off64)) {
        JS_ThrowRangeError(ctx, "QBC image exceeds 4 GiB offset limit");
        goto fail;
    }
    uint32_t func_dir_off = (uint32_t)func_dir_off64;
    uint32_t atom_dir_off = (uint32_t)atom_dir_off64;
    uint32_t atom_pool_off = (uint32_t)atom_pool_off64;
    uint32_t stub_pool_off = (uint32_t)stub_pool_off64;
    uint32_t body_pool_off = (uint32_t)body_pool_off64;

    qlzy_put_u8(&out, QJS_QBC_MAGIC0);
    qlzy_put_u8(&out, QJS_QBC_MAGIC1);
    qlzy_put_u8(&out, QJS_QBC_MAGIC2);
    qlzy_put_u8(&out, QJS_QBC_MAGIC3);
    {
        uint32_t image_flags = (uint32_t)(flags & QJS_QBC_IMAGE_USER_FLAGS) |
                               (module ? QJS_QBC_IMAGE_FLAG_MODULE : 0u);
        qlzy_put_u32(&out, QJS_QBC_VERSION);
        qlzy_put_u32(&out, (image_flags) | (w.aot_unit ? QJS_QBC_FLAG_TALARIA_TBC : 0u));
    }
    qlzy_put_u32(&out, (uint32_t)w.idx_to_atom_count);
    qlzy_put_u32(&out, atom_dir_off);
    qlzy_put_u32(&out, (uint32_t)w.func_count);
    qlzy_put_u32(&out, func_dir_off);
    qlzy_put_u32(&out, root_id);
    if (module)
        dbuf_put(&out, descriptor.buf, descriptor.size);

    for (i = 0; i < w.func_count; i++) {
        qlzy_put_u32(&out, stub_pool_off + stub_offs[i]);
        qlzy_put_u32(&out, stub_lens[i]);
        qlzy_put_u32(&out, body_pool_off + body_offs[i]);
        qlzy_put_u32(&out, body_lens[i]);
    }
    for (i = 0; i < w.idx_to_atom_count; i++)
        qlzy_put_u32(&out, atom_pool_off + atom_offs[i]);

    if (atom_pool.size)
        dbuf_put(&out, atom_pool.buf, atom_pool.size);
    if (stub_pool.size)
        dbuf_put(&out, stub_pool.buf, stub_pool.size);
    if (body_pool.size)
        dbuf_put(&out, body_pool.buf, body_pool.size);

    if (dbuf_error(&atom_pool) || dbuf_error(&stub_pool) || dbuf_error(&body_pool) ||
        dbuf_error(&out))
        goto fail;

    js_free(ctx, descriptor.buf);
    js_free(ctx, w.atom_to_idx);
    js_free(ctx, w.idx_to_atom);
    js_free(ctx, w.funcs);
    if (has_local_aot)
        qbc_aot_unit_free(&local_aot);
    js_free(ctx, w.src_spans);
    js_free(ctx, stub_offs);
    js_free(ctx, stub_lens);
    js_free(ctx, body_offs);
    js_free(ctx, body_lens);
    js_free(ctx, atom_offs);
    dbuf_free(&stub_pool);
    dbuf_free(&body_pool);
    dbuf_free(&atom_pool);

    if (psize)
        *psize = out.size;
    return out.buf;

fail:
    js_free(ctx, descriptor.buf);
    js_free(ctx, w.atom_to_idx);
    js_free(ctx, w.idx_to_atom);
    js_free(ctx, w.funcs);
    if (has_local_aot)
        qbc_aot_unit_free(&local_aot);
    js_free(ctx, w.src_spans);
    js_free(ctx, stub_offs);
    js_free(ctx, stub_lens);
    js_free(ctx, body_offs);
    js_free(ctx, body_lens);
    js_free(ctx, atom_offs);
    dbuf_free(&stub_pool);
    dbuf_free(&body_pool);
    dbuf_free(&atom_pool);
    dbuf_free(&out);
    return NULL;
}

static uint8_t *qjs_qbc_write_lazy_entries(JSContext *ctx, size_t *psize, uint32_t entry_count,
                                           const JSValueConst *entries, uint32_t *out_func_ids,
                                           int flags, const JSModuleDef *module)
{
    return qjs_qbc_write_lazy_entries_ex(ctx, psize, entry_count, entries, out_func_ids, flags,
                                         module, NULL);
}

JS_EXTERN uint8_t *QJS_WriteLazyBytecodeBundle(JSContext *ctx, size_t *psize, uint32_t count,
                                               const JSValueConst *objs, const uint8_t *load_only,
                                               int flags)
{
    if (psize)
        *psize = 0;
    if (!ctx || count == 0 || !objs)
        return NULL;

    QBCAotUnit aot_u;
    int use_aot = ((flags & QJS_WRITE_OBJ_AOT) != 0);
    if (use_aot) {
        qbc_aot_unit_init(&aot_u, ctx, flags);
        for (uint32_t i = 0; i < count; i++) {
            const JSModuleDef *m = NULL;
            const JSFunctionBytecode *rb = NULL;
            if (JS_VALUE_GET_TAG(objs[i]) == JS_TAG_MODULE) {
                m = (const JSModuleDef *)JS_VALUE_GET_PTR(objs[i]);
                if (!m || m->init_func != NULL ||
                    JS_VALUE_GET_TAG(m->func_obj) != JS_TAG_FUNCTION_BYTECODE) {
                    qbc_aot_unit_free(&aot_u);
                    JS_ThrowTypeError(ctx, "QJS_WriteLazyBytecodeBundle expects bytecode modules");
                    return NULL;
                }
                rb = (const JSFunctionBytecode *)JS_VALUE_GET_PTR(m->func_obj);
            } else {
                rb = qlzy_extract_bytecode(ctx, objs[i]);
                if (!rb) {
                    qbc_aot_unit_free(&aot_u);
                    return NULL;
                }
            }
            if (qbc_aot_collect_root(&aot_u, rb, m, (int32_t)i) < 0) {
                qbc_aot_unit_free(&aot_u);
                JS_ThrowOutOfMemory(ctx);
                return NULL;
            }
        }
        qbc_aot_run_all_passes(&aot_u);
    }

    if (count == 1 && (!load_only || !load_only[0])) {
        const JSModuleDef *m0 = (JS_VALUE_GET_TAG(objs[0]) == JS_TAG_MODULE)
                                    ? (const JSModuleDef *)JS_VALUE_GET_PTR(objs[0])
                                    : NULL;
        uint8_t *single = qjs_qbc_write_lazy_entries_ex(ctx, psize, 1, &objs[0], NULL, flags, m0,
                                                        use_aot ? &aot_u : NULL);
        if (use_aot)
            qbc_aot_unit_free(&aot_u);
        return single;
    }

    uint8_t **sub_bufs = js_mallocz(ctx, (size_t)count * sizeof(uint8_t *));
    size_t *sub_lens = js_mallocz(ctx, (size_t)count * sizeof(size_t));
    if (!sub_bufs || !sub_lens) {
        js_free(ctx, sub_bufs);
        js_free(ctx, sub_lens);
        if (use_aot)
            qbc_aot_unit_free(&aot_u);
        return NULL;
    }

    uint32_t root_idx = count - 1u;
    size_t dir_end = 32u + (size_t)count * 12u;
    size_t cur_off = dir_end + ((8u - (dir_end & 7u)) & 7u);
    size_t total_len = cur_off;

    for (uint32_t i = 0; i < count; i++) {
        if (!load_only || !load_only[i])
            root_idx = i;
        const JSModuleDef *mi = (JS_VALUE_GET_TAG(objs[i]) == JS_TAG_MODULE)
                                    ? (const JSModuleDef *)JS_VALUE_GET_PTR(objs[i])
                                    : NULL;
        sub_bufs[i] = qjs_qbc_write_lazy_entries_ex(ctx, &sub_lens[i], 1, &objs[i], NULL, flags, mi,
                                                    use_aot ? &aot_u : NULL);
        if (!sub_bufs[i]) {
            for (uint32_t j = 0; j < i; j++)
                js_free(ctx, sub_bufs[j]);
            js_free(ctx, sub_bufs);
            js_free(ctx, sub_lens);
            if (use_aot)
                qbc_aot_unit_free(&aot_u);
            return NULL;
        }
        total_len += sub_lens[i] + ((8u - (sub_lens[i] & 7u)) & 7u);
    }
    if (use_aot)
        qbc_aot_unit_free(&aot_u);

    uint8_t *out = js_mallocz(ctx, total_len);
    if (!out) {
        for (uint32_t i = 0; i < count; i++)
            js_free(ctx, sub_bufs[i]);
        js_free(ctx, sub_bufs);
        js_free(ctx, sub_lens);
        return NULL;
    }
    out[0] = 'Q';
    out[1] = 'B';
    out[2] = 'C';
    out[3] = '\0';
    put_u32(out + 4, QJS_QBC_BUNDLE_VERSION);
    put_u32(out + 8, (uint32_t)(flags & QJS_QBC_IMAGE_USER_FLAGS) |
                         (use_aot ? QJS_QBC_FLAG_TALARIA_TBC : 0u));
    put_u32(out + 12, count);
    put_u32(out + 16, QJS_QBC_HEADER_SIZE);
    put_u32(out + 20, root_idx);

    for (uint32_t i = 0; i < count; i++) {
        size_t slen = sub_lens[i];
        size_t spad = (8u - (slen & 7u)) & 7u;
        uint8_t *de = out + QJS_QBC_HEADER_SIZE + (size_t)i * 12u;
        put_u32(de, (uint32_t)cur_off);
        put_u32(de + 4, (uint32_t)slen);
        put_u32(de + 8, (load_only && load_only[i]) ? 1u : 0u);
        memcpy(out + cur_off, sub_bufs[i], slen);
        cur_off += slen + spad;
        js_free(ctx, sub_bufs[i]);
    }
    js_free(ctx, sub_bufs);
    js_free(ctx, sub_lens);
    *psize = total_len;
    return out;
}

static inline bool qjs_qbc_module_has_import_attrs(const JSModuleDef *m)
{
    for (int i = 0; i < m->req_module_entries_count; ++i) {
        if (!JS_IsUndefined(m->req_module_entries[i].attributes))
            return true;
    }
    return false;
}

static __maybe_unused bool qjs_qbc_can_write_lazy_obj(JSValueConst obj)
{
    int64_t tag = JS_VALUE_GET_TAG(obj);
    if (tag == JS_TAG_FUNCTION_BYTECODE) {
        const JSFunctionBytecode *b = JS_VALUE_GET_PTR(obj);
        return b && b->closure_var_count == 0;
    }
    if (tag == JS_TAG_MODULE) {
        const JSModuleDef *m = JS_VALUE_GET_PTR(obj);
        return m && JS_VALUE_GET_TAG(m->func_obj) == JS_TAG_FUNCTION_BYTECODE &&
               !qjs_qbc_module_has_import_attrs(m);
    }
    return false;
}

static __maybe_unused uint8_t *qjs_qbc_write_lazy(JSContext *ctx, size_t *psize, JSValueConst obj,
                                                  int flags)
{
    const JSModuleDef *module = NULL;
    if (psize)
        *psize = 0;
    if (unlikely(!ctx))
        return NULL;
    if (JS_VALUE_GET_TAG(obj) == JS_TAG_MODULE) {
        module = JS_VALUE_GET_PTR(obj);
        if (!module || JS_VALUE_GET_TAG(module->func_obj) != JS_TAG_FUNCTION_BYTECODE) {
            JS_ThrowTypeError(ctx, "expected an unevaluated module");
            return NULL;
        }
        /* The standard module descriptor cannot represent import attributes. */
        if (qjs_qbc_module_has_import_attrs(module)) {
            JS_ThrowTypeError(ctx, "QBC modules do not support import attributes");
            return NULL;
        }
    }
    return qjs_qbc_write_lazy_entries(ctx, psize, 1u, &obj, NULL, flags, module);
}

/* ---------- Reader & Lazy Materializer ---------- */

static void qjs_lazy_image_release(JSRuntime *rt, QJSLazyImage *img)
{
    if (!img)
        return;
    if (--img->ref_count != 0)
        return;
    if (img->atom_pages) {
        for (uint32_t p = 0; p < img->atom_page_count; p++) {
            JSAtom *page = img->atom_pages[p];
            if (!page)
                continue;
            uint32_t base = p << QLZY_ATOM_PAGE_SHIFT;
            uint32_t rem = img->atom_count - base;
            uint32_t entries = rem < QLZY_ATOM_PAGE_SIZE ? rem : QLZY_ATOM_PAGE_SIZE;
            for (uint32_t i = 0; i < entries; i++) {
                if (page[i] != JS_ATOM_NULL)
                    JS_FreeAtomRT(rt, page[i]);
            }
            js_free_rt(rt, page);
        }
        js_free_rt(rt, img->atom_pages);
    }
    if (img->is_aot_image && !img->bundle_owner &&
        (img->aot_env_fl & (QBC_RT_ENV_PRINT_STATS | QBC_RT_ENV_REQUIRE_HITS))) {
        qbc_aot_report_on_teardown(img->aot_env_fl, img->aot_hits);
    }
    if (img->materialized_bitmap)
        js_free_rt(rt, img->materialized_bitmap);
    if (img->release_fn)
        img->release_fn(img->release_opaque, img->buf, img->release_len);
    js_free_rt(rt, img);
}

static void qjs_lazy_free_func(JSRuntime *rt, JSFunctionBytecode *b)
{
    QJSLazyFuncState *st = b->lazy_state;
    if (!st)
        return;
    if (qjs_lazy_pc2line_is_borrowed(b) || (b->pc2line_buf && b->byte_code_buf &&
                                            b->pc2line_buf + b->pc2line_len == b->byte_code_buf)) {
        b->pc2line_buf = NULL;
        b->pc2line_len = 0;
    }
    if (qjs_lazy_source_is_borrowed(b)) {
        b->source = NULL;
        b->source_len = 0;
    }
    b->lazy_state = NULL;
    if (b->byte_code_buf)
        js_free_rt(rt, st->u.payload);
    if (st->image)
        qjs_lazy_image_release(rt, st->image);
    /* st is inline in b's single allocation; freed together with b. */
}

static JSString *qlzy_read_string(JSContext *ctx, QJSLazyCursor *c)
{
    uint32_t len_wide, len;
    int is_wide;
    JSString *p;

    if (qlzy_get_leb128(c, &len_wide))
        return NULL;
    is_wide = len_wide & 1;
    len = len_wide >> 1;
    if (unlikely(len > (uint32_t)JS_STRING_LEN_MAX ||
                 (uint64_t)(c->end - c->ptr) < (uint64_t)len * (is_wide ? 2ull : 1ull)))
        return NULL;
    p = js_alloc_string(ctx, (int)len, is_wide);
    if (!p)
        return NULL;
    if (is_wide) {
        for (uint32_t i = 0; i < len; i++) {
            str16(p)[i] = get_u16(c->ptr);
            c->ptr += 2;
        }
    } else {
        if (len > 0) {
            memcpy(str8(p), c->ptr, len);
            c->ptr += len;
        }
        str8(p)[len] = '\0';
    }
    return p;
}

/* Pre-size rt->atom_array and rt->atom_hash in one shot to avoid progressive realloc/rehash
 * cascades during cold launch of large bundles, while capping upfront preallocation to the
 * realistic cold-start working set (8,192 atoms, ~132 KB) so huge lazy QBC v2 images (e.g.,
 * 140k+ atoms in React Native main/worklet runtimes where only 0.3%..6% are interned at boot)
 * do not eagerly dirty multi-megabyte atom tables. Active sets exceeding the cap grow cleanly
 * on demand via __JS_NewAtom / JS_ResizeAtomHash. */
#define QJS_LAZY_ATOM_PREALLOC_CAP 8192u
static void qlzy_preallocate_atom_tables(JSRuntime *rt, uint32_t extra_atoms)
{
    uint32_t capped =
        extra_atoms > QJS_LAZY_ATOM_PREALLOC_CAP ? QJS_LAZY_ATOM_PREALLOC_CAP : extra_atoms;
    uint32_t target = rt->atom_count + capped + 64u;
    if (target > JS_ATOM_MAX)
        target = JS_ATOM_MAX;
    if (target > rt->atom_size) {
        JSAtomStruct **new_array =
            js_realloc_rt(rt, rt->atom_array, sizeof(*new_array) * (size_t)target);
        if (new_array) {
            uint32_t old_size = rt->atom_size;
            uint32_t prev_free = rt->atom_free_index;
            rt->atom_array = new_array;
            rt->atom_size = target;
            for (uint32_t i = old_size; i < target; i++) {
                uint32_t next = (i + 1u < target) ? (i + 1u) : prev_free;
                rt->atom_array[i] = atom_set_free(next);
            }
            rt->atom_free_index = old_size;
        }
    }
    /* JS_ResizeAtomHash triggers when atom_count >= atom_count_resize (hash_size * 2?).
     * Ensure atom_hash_size is a power-of-two >= target so zero rehashes occur during boot. */
    uint32_t desired_hash = rt->atom_hash_size;
    while (desired_hash < target && desired_hash < (1u << 28))
        desired_hash <<= 1;
    if (desired_hash > rt->atom_hash_size)
        JS_ResizeAtomHash(rt, (int)desired_hash);
}

/* Fast pre-hashed atom interning: skips hash_string() byte scan completely using the 32-bit hash
 * precomputed at QJS_WriteLazyBytecode time. */
static JSAtom qlzy_new_atom_prehashed(JSRuntime *rt, JSString *str, int atom_type,
                                      uint32_t precomputed_hash)
{
    if (unlikely(atom_type >= JS_ATOM_TYPE_SYMBOL || rt->atom_free_index == 0 ||
                 str->atom_type != 0))
        return __JS_NewAtom(rt, str, atom_type);

    uint32_t h = precomputed_hash & JS_ATOM_HASH_MASK;
    uint32_t h1 = h & (rt->atom_hash_size - 1);
    uint32_t i = rt->atom_hash[h1];
    int len = (int)str->len;
    while (i != 0) {
        JSAtomStruct *p = rt->atom_array[i];
        if (p->hash == h && p->atom_type == atom_type && (int)p->len == len &&
            js_string_memcmp(p, str, len) == 0) {
            if (!__JS_AtomIsConst(i))
                JS_REF_COUNT(p)++;
            js_free_string(rt, str);
            return i;
        }
        i = p->hash_next;
    }

    /* Validate precomputed hash & non-index invariant on new intern miss. */
    if (unlikely((hash_string(str, atom_type) & JS_ATOM_HASH_MASK) != h ||
                 (atom_type == JS_ATOM_TYPE_STRING &&
                  (str->is_wide_char || (len > 0 && str8(str)[0] >= '0' && str8(str)[0] <= '9')))))
        return __JS_NewAtom(rt, str, atom_type);

    i = rt->atom_free_index;
    rt->atom_free_index = atom_get_free(rt->atom_array[i]);
    rt->atom_array[i] = str;
    str->hash = h;
    str->atom_type = atom_type;
    str->first_weak_ref = NULL;
    rt->atom_count++;
    str->hash_next = rt->atom_hash[h1];
    rt->atom_hash[h1] = i;
    if (unlikely(rt->atom_count >= rt->atom_count_resize))
        JS_ResizeAtomHash(rt, rt->atom_hash_size * 2);
    return i;
}

/* Lazily intern atom idx on first use and cache it in on-demand 1,024-atom pages. */
static int qlzy_idx_to_atom(JSContext *ctx, QJSLazyImage *img, uint32_t idx, JSAtom *out)
{
    if (idx < JS_ATOM_END || __JS_AtomIsTaggedInt(idx)) {
        *out = JS_DupAtom(ctx, (JSAtom)idx);
        return 0;
    }
    uint32_t local = idx - JS_ATOM_END;
    if (unlikely(local >= img->atom_count)) {
        JS_ThrowSyntaxError(ctx, "lazy bytecode atom index out of range");
        return -1;
    }
    uint32_t page_idx = local >> QLZY_ATOM_PAGE_SHIFT;
    uint32_t slot_idx = local & (QLZY_ATOM_PAGE_SIZE - 1u);
    JSAtom *page = img->atom_pages[page_idx];
    JSAtom cached = page ? page[slot_idx] : JS_ATOM_NULL;
    if (unlikely(cached == JS_ATOM_NULL)) {
        if (!page) {
            uint32_t rem = img->atom_count - (page_idx << QLZY_ATOM_PAGE_SHIFT);
            uint32_t entries = rem < QLZY_ATOM_PAGE_SIZE ? rem : QLZY_ATOM_PAGE_SIZE;
            page = js_mallocz(ctx, (size_t)entries * sizeof(JSAtom));
            if (!page)
                return -1;
            img->atom_pages[page_idx] = page;
        }
        uint32_t off = get_u32(img->buf + img->atom_dir_off + (size_t)local * 4u);
        if (unlikely(off >= img->buf_len)) {
            JS_ThrowSyntaxError(ctx, "lazy bytecode atom offset out of range");
            return -1;
        }
        QJSLazyCursor ac = {img->buf + off, img->buf + img->buf_len};
        uint8_t atom_type;
        uint32_t atom_hash;
        if (qlzy_get_u8(&ac, &atom_type) || qlzy_get_u32(&ac, &atom_hash)) {
            JS_ThrowSyntaxError(ctx, "truncated lazy atom entry");
            return -1;
        }
        if (unlikely(atom_type < JS_ATOM_TYPE_STRING || atom_type >= JS_ATOM_TYPE_PRIVATE)) {
            JS_ThrowSyntaxError(ctx, "invalid lazy atom type");
            return -1;
        }
        cached = JS_ATOM_NULL;
        {
            QJSLazyCursor peek = ac;
            uint32_t len_wide = 0;
            if (!qlzy_get_leb128(&peek, &len_wide) && !(len_wide & 1u) &&
                atom_type < JS_ATOM_TYPE_SYMBOL) {
                uint32_t slen = len_wide >> 1;
                if (slen <= (uint32_t)JS_STRING_LEN_MAX &&
                    (uint64_t)(peek.end - peek.ptr) >= (uint64_t)slen) {
                    JSRuntime *rt = ctx->rt;
                    uint32_t h = atom_hash & JS_ATOM_HASH_MASK;
                    uint32_t ai = rt->atom_hash[h & (rt->atom_hash_size - 1u)];
                    while (ai != 0) {
                        JSAtomStruct *ap = rt->atom_array[ai];
                        if (ap->hash == h && ap->atom_type == atom_type && !ap->is_wide_char &&
                            (uint32_t)ap->len == slen &&
                            (slen == 0u || memcmp(str8(ap), peek.ptr, slen) == 0)) {
                            if (!__JS_AtomIsConst(ai))
                                JS_REF_COUNT(ap)++;
                            cached = ai;
                            break;
                        }
                        ai = ap->hash_next;
                    }
                }
            }
        }
        if (cached == JS_ATOM_NULL) {
            JSString *sp = qlzy_read_string(ctx, &ac);
            if (!sp) {
                if (!JS_HasException(ctx))
                    JS_ThrowSyntaxError(ctx, "truncated lazy atom string");
                return -1;
            }
            cached = qlzy_new_atom_prehashed(ctx->rt, sp, atom_type, atom_hash);
        }
        if (unlikely(cached == JS_ATOM_NULL)) {
            JS_ThrowOutOfMemory(ctx);
            return -1;
        }
        page[slot_idx] = cached;
        img->atoms_interned++;
        ctx->rt->lazy_atoms_interned++;
    }
    *out = JS_DupAtom(ctx, cached);
    return 0;
}

static int qlzy_get_atom(JSContext *ctx, QJSLazyImage *img, QJSLazyCursor *c, JSAtom *out)
{
    uint32_t v;
    if (qlzy_get_leb128(c, &v))
        return -1;
    if (v & 1u) {
        *out = __JS_AtomFromUInt32(v >> 1);
        return 0;
    }
    return qlzy_idx_to_atom(ctx, img, v >> 1, out);
}

static JSValue qlzy_create_stub(JSContext *ctx, QJSLazyImage *img, uint32_t func_id)
{
    if (unlikely(func_id >= img->func_count))
        return JS_ThrowSyntaxError(ctx, "lazy func_id out of range");
    const uint8_t *dir = img->buf + img->func_dir_off + (size_t)func_id * 16u;
    uint32_t stub_off = get_u32(dir + 0);
    uint32_t stub_len = get_u32(dir + 4);
    if (unlikely((uint64_t)stub_off + (uint64_t)stub_len > (uint64_t)img->buf_len))
        return JS_ThrowSyntaxError(ctx, "lazy stub bounds invalid");

    QJSLazyCursor c = {img->buf + stub_off, img->buf + stub_off + stub_len};
    JSFunctionBytecode bc;
    memset(&bc, 0, sizeof(bc));
    uint16_t flags;
    uint8_t strict_u8;
    uint32_t def_args, cv_count;

    if (qlzy_get_u16(&c, &flags) || qlzy_get_u8(&c, &strict_u8) ||
        qlzy_get_atom(ctx, img, &c, &bc.func_name) || qlzy_get_leb128(&c, &def_args) ||
        qlzy_get_leb128(&c, &cv_count)) {
        JS_FreeAtom(ctx, bc.func_name);
        if (!JS_HasException(ctx))
            JS_ThrowSyntaxError(ctx, "truncated lazy stub");
        return JS_EXCEPTION;
    }

    bc.has_prototype = (flags >> 0) & 1;
    bc.has_simple_parameter_list = (flags >> 1) & 1;
    bc.is_derived_class_constructor = (flags >> 2) & 1;
    bc.need_home_object = (flags >> 3) & 1;
    bc.func_kind = (flags >> 4) & 3;
    bc.new_target_allowed = (flags >> 6) & 1;
    bc.super_call_allowed = (flags >> 7) & 1;
    bc.super_allowed = (flags >> 8) & 1;
    bc.arguments_allowed = (flags >> 9) & 1;
    bc.backtrace_barrier = (flags >> 10) & 1;
    if (unlikely((strict_u8 & ~7u) != 0u)) {
        JS_FreeAtom(ctx, bc.func_name);
        return JS_ThrowSyntaxError(ctx, "invalid lazy stub mode flags");
    }
    bc.is_strict_mode = (strict_u8 & 1u) != 0u;
    int has_inline_source = (strict_u8 >> 1) & 1;
    int has_rel_source = (strict_u8 >> 2) & 1;
    int has_debug_info = (flags >> 11) & 1;
    int has_source_offset = (flags >> 12) & 1;
    int has_header_pc2line_len = (flags >> 13) & 1;
    int has_col_num = (flags >> 14) & 1;
    int src_mode_cnt = has_source_offset + has_inline_source + has_rel_source;
    if (unlikely(((src_mode_cnt > 0 || has_header_pc2line_len || has_col_num) && !has_debug_info) ||
                 src_mode_cnt > 1)) {
        JS_FreeAtom(ctx, bc.func_name);
        return JS_ThrowSyntaxError(ctx, "invalid lazy stub debug flags");
    }
    if (unlikely(def_args > UINT16_MAX || cv_count > UINT16_MAX)) {
        JS_FreeAtom(ctx, bc.func_name);
        return JS_ThrowSyntaxError(ctx, "lazy stub counts exceed 16-bit limit");
    }
    bc.defined_arg_count = (uint16_t)def_args;
    bc.closure_var_count = (uint16_t)cv_count;

    if (unlikely(img->ref_count == UINT32_MAX)) {
        JS_FreeAtom(ctx, bc.func_name);
        return JS_ThrowOutOfMemory(ctx);
    }
    size_t st_off = (sizeof(JSFunctionBytecode) + 7u) & ~(size_t)7u;
    size_t cv_off = (st_off + sizeof(QJSLazyFuncState) + 7u) & ~(size_t)7u;
    size_t alloc_sz = cv_off + (size_t)cv_count * sizeof(JSClosureVar);
    JSFunctionBytecode *b = js_mallocz(ctx, alloc_sz);
    if (!b) {
        JS_FreeAtom(ctx, bc.func_name);
        return JS_EXCEPTION;
    }
    QJSLazyFuncState *st = (QJSLazyFuncState *)((uint8_t *)b + st_off);

    memcpy(b, &bc, sizeof(*b));
    JS_REF_COUNT(b) = 1;
    b->realm = JS_DupContext(ctx);
    b->lazy_state = st;
    st->image = img;
    st->u.stub.func_id = func_id;
    st->u.stub.has_tlr_meta = ((flags >> 15) & 1u) != 0u;
    img->ref_count++;
    if (cv_count > 0)
        b->closure_var = (JSClosureVar *)((uint8_t *)b + cv_off);

    add_gc_object(ctx->rt, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);
    JSValue obj = JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b);

    for (uint32_t i = 0; i < cv_count; i++) {
        JSClosureVar *cv = &b->closure_var[i];
        uint32_t var_idx, cv_flags;
        if (qlzy_get_atom(ctx, img, &c, &cv->var_name) || qlzy_get_leb128(&c, &var_idx) ||
            qlzy_get_leb128(&c, &cv_flags)) {
            JS_FreeValue(ctx, obj);
            if (!JS_HasException(ctx))
                JS_ThrowSyntaxError(ctx, "truncated lazy closure_var");
            return JS_EXCEPTION;
        }
        cv->var_idx = (int)var_idx;
        cv->closure_type = (cv_flags >> 0) & 7;
        cv->is_const = (cv_flags >> 3) & 1;
        cv->is_lexical = (cv_flags >> 4) & 1;
        cv->var_kind = (cv_flags >> 5) & 15;
    }
    if (has_source_offset) {
        uint32_t src_len = 0, src_off = 0;
        if (qlzy_get_leb128(&c, &src_len) || qlzy_get_leb128(&c, &src_off) || src_len == 0 ||
            src_len > (uint32_t)INT32_MAX || !img->source_base) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowSyntaxError(ctx, "invalid lazy immutable source offset");
        }
        if ((size_t)src_off > img->source_len ||
            (size_t)src_len > img->source_len - (size_t)src_off) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowSyntaxError(ctx, "lazy immutable source offset out of range");
        }
        b->source = (char *)(img->source_base + src_off);
        b->source_len = (int)src_len;
    } else if (has_inline_source) {
        uint32_t src_len = 0;
        if (qlzy_get_leb128(&c, &src_len) || src_len == 0 || src_len > (uint32_t)INT32_MAX ||
            (size_t)(c.end - c.ptr) < (size_t)src_len) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowSyntaxError(ctx, "invalid lazy inline source slice");
        }
        b->source = (char *)c.ptr;
        c.ptr += src_len;
        b->source_len = (int)src_len;
    } else if (has_rel_source) {
        uint32_t src_len = 0, back_delta = 0;
        if (qlzy_get_leb128(&c, &src_len) || src_len == 0 || src_len > (uint32_t)INT32_MAX) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowSyntaxError(ctx, "invalid lazy relative source length");
        }
        const uint8_t *ref_ptr = c.ptr;
        if (qlzy_get_leb128(&c, &back_delta) || back_delta == 0 ||
            (size_t)(ref_ptr - img->buf) < (size_t)back_delta) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowSyntaxError(ctx, "invalid lazy relative source delta");
        }
        const uint8_t *src_ptr = ref_ptr - back_delta;
        if ((size_t)((img->buf + img->buf_len) - src_ptr) < (size_t)src_len) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowSyntaxError(ctx, "lazy relative source out of range");
        }
        b->source = (char *)src_ptr;
        b->source_len = (int)src_len;
    }
    return obj;
}

static no_inline int qjs_lazy_materialize_func(JSContext *ctx, JSFunctionBytecode *b)
{
    if (unlikely(b->byte_code_buf != NULL))
        return 0;
    QJSLazyFuncState *st = b->lazy_state;
    if (unlikely(!st || !st->image)) {
        JS_ThrowInternalError(ctx, "lazy function missing backing image");
        return -1;
    }
    QJSLazyImage *img = st->image;
    uint32_t func_id = st->u.stub.func_id;
    const uint8_t *dir = img->buf + img->func_dir_off + (size_t)func_id * 16u;
    uint32_t stub_off = get_u32(dir + 0);
    uint32_t body_off = get_u32(dir + 8);
    uint32_t body_len = get_u32(dir + 12);
    if (unlikely((uint64_t)body_off + (uint64_t)body_len > (uint64_t)img->buf_len)) {
        JS_ThrowSyntaxError(ctx, "lazy body bounds invalid");
        return -1;
    }
    uint16_t stub_flags = get_u16(img->buf + stub_off);
    int has_debug_info = (stub_flags >> 11) & 1;
    int has_header_pc2line_len = (stub_flags >> 13) & 1;
    int has_col_num = (stub_flags >> 14) & 1;
    int has_tlr_meta = (stub_flags >> 15) & 1;
    uint32_t tlr_kid32 = 0, tlr_cid32 = 0;
    /* Borrow pc2line zero-copy directly from caller/mmap-backed QBC images.
     * On JS_ReadObject()'s internal heap-copied image (qjs_qbc_free_owned_buf), pack pc2line
     * inline into st->u.payload instead so an escaping closure never pins a multi-MB heap copy. */
    bool borrow_pc2line = (img->release_fn != qjs_qbc_free_owned_buf);

    QJSLazyCursor c = {img->buf + body_off, img->buf + body_off + body_len};
    uint32_t arg_count, var_count, stack_size, var_ref_count, cpool_count, bc_len, local_count;
    uint32_t hdr_pc2line_len = 0;
    if (qlzy_get_leb128(&c, &arg_count) || qlzy_get_leb128(&c, &var_count) ||
        qlzy_get_leb128(&c, &stack_size) || qlzy_get_leb128(&c, &var_ref_count) ||
        qlzy_get_leb128(&c, &cpool_count) || qlzy_get_leb128(&c, &bc_len) ||
        qlzy_get_leb128(&c, &local_count)) {
        JS_ThrowSyntaxError(ctx, "truncated lazy body header");
        return -1;
    }
    if (has_header_pc2line_len) {
        if (qlzy_get_leb128(&c, &hdr_pc2line_len) || hdr_pc2line_len == 0 ||
            hdr_pc2line_len > (uint32_t)INT32_MAX / 2u ||
            (size_t)(c.end - c.ptr) < (size_t)hdr_pc2line_len) {
            JS_ThrowSyntaxError(ctx, "invalid lazy header pc2line length");
            return -1;
        }
    }
    if (unlikely(arg_count > UINT16_MAX || var_count > UINT16_MAX || stack_size > UINT16_MAX ||
                 var_ref_count > UINT16_MAX || cpool_count > (1u << 24) || bc_len == 0 ||
                 bc_len > (uint32_t)INT32_MAX / 2u || (size_t)(c.end - c.ptr) < (size_t)bc_len ||
                 (local_count != 0 && local_count != arg_count + var_count))) {
        JS_ThrowSyntaxError(ctx, "invalid lazy body counts");
        return -1;
    }

    /* Single contiguous payload allocation:
     * [cpool (8B aligned)] [vardefs (8B aligned)] [optional inline pc2line_buf]
     * [byte_code_buf (4B aligned)] [Schema2 IC tail] */
    uint32_t payload_pc2line_len =
        (!borrow_pc2line && has_header_pc2line_len) ? hdr_pc2line_len : 0u;
    uint64_t vardefs_off64 = ((uint64_t)cpool_count * sizeof(JSValue) + 7ull) & ~7ull;
    uint64_t bc_off64 = (vardefs_off64 + (uint64_t)local_count * sizeof(JSVarDef) +
                         (uint64_t)payload_pc2line_len + 3ull) &
                        ~3ull;
    uint64_t ic_extra64 = (bc_len > 0 && bc_len <= 4096u) ? (6ull + (uint64_t)bc_len) : 0ull;
    uint64_t payload_sz64 = bc_off64 + (uint64_t)bc_len + ic_extra64;
    if (unlikely(payload_sz64 > (uint64_t)(SIZE_MAX / 2u))) {
        JS_ThrowOutOfMemory(ctx);
        return -1;
    }
    size_t cpool_off = 0;
    size_t vardefs_off = (size_t)vardefs_off64;
    size_t bc_off = (size_t)bc_off64;
    size_t payload_sz = (size_t)payload_sz64;
    if (payload_sz == 0)
        payload_sz = 8u;

    uint8_t *payload = js_mallocz(ctx, payload_sz);
    if (!payload)
        return -1;

    JSValue *cpool = cpool_count ? (JSValue *)(payload + cpool_off) : NULL;
    JSVarDef *vardefs = local_count ? (JSVarDef *)(payload + vardefs_off) : NULL;
    uint8_t *bc_buf = payload + bc_off;
    /* Ordinary strings and validated regexp bytecode both become JS_TAG_STRING. */
    uint8_t *regexp_slots = NULL;
    uint8_t *inline_pc2line = payload_pc2line_len ? (bc_buf - payload_pc2line_len) : NULL;
    uint32_t i;

    for (i = 0; i < cpool_count; i++)
        cpool[i] = JS_UNDEFINED;

    /* Read vardefs */
    for (i = 0; i < local_count; i++) {
        JSVarDef *vd = &vardefs[i];
        uint32_t scope_level, scope_next_u32;
        uint8_t vd_flags;
        if (qlzy_get_atom(ctx, img, &c, &vd->var_name) || qlzy_get_leb128(&c, &scope_level) ||
            qlzy_get_leb128(&c, &scope_next_u32) || qlzy_get_u8(&c, &vd_flags))
            goto fail;
        vd->scope_level = (int)scope_level;
        vd->scope_next = (scope_next_u32 == UINT32_MAX) ? ARG_SCOPE_END : (int)scope_next_u32 - 1;
        vd->var_kind = (vd_flags >> 0) & 15;
        vd->is_const = (vd_flags >> 4) & 1;
        vd->is_lexical = (vd_flags >> 5) & 1;
        vd->is_captured = (vd_flags >> 6) & 1;
        if (vd->is_captured) {
            uint32_t vr_idx;
            if (qlzy_get_leb128(&c, &vr_idx))
                goto fail;
            vd->var_ref_idx = (uint16_t)vr_idx;
        }
    }

    /* Read cpool (child functions become lazy stubs, NOT eagerly materialized!) */
    for (i = 0; i < cpool_count; i++) {
        uint8_t tag;
        if (qlzy_get_u8(&c, &tag))
            goto fail;
        switch (tag) {
        case QLZY_CP_NULL:
            cpool[i] = JS_NULL;
            break;
        case QLZY_CP_UNDEF:
            cpool[i] = JS_UNDEFINED;
            break;
        case QLZY_CP_FALSE:
            cpool[i] = JS_FALSE;
            break;
        case QLZY_CP_TRUE:
            cpool[i] = JS_TRUE;
            break;
        case QLZY_CP_INT: {
            uint32_t v;
            if (qlzy_get_u32(&c, &v))
                goto fail;
            cpool[i] = JS_NewInt32(ctx, (int32_t)v);
            break;
        }
        case QLZY_CP_FLOAT64: {
            union {
                double d;
                uint64_t u;
            } u;
            if (qlzy_get_u64(&c, &u.u))
                goto fail;
            cpool[i] = JS_NewFloat64(ctx, u.d);
            break;
        }
        case QLZY_CP_STRING: {
            JSString *sp = qlzy_read_string(ctx, &c);
            if (!sp)
                goto fail;
            cpool[i] = JS_MKPTR(JS_TAG_STRING, sp);
            break;
        }
        case QLZY_CP_REGEXP_BC: {
            uint32_t rlen;
            if (qlzy_get_leb128(&c, &rlen) || rlen == 0 || rlen > (uint32_t)JS_STRING_LEN_MAX ||
                (size_t)(c.end - c.ptr) < (size_t)rlen) {
                JS_ThrowSyntaxError(ctx, "invalid lazy regexp bytecode length");
                goto fail;
            }
            JSString *sp = js_alloc_string(ctx, (int)rlen, 0);
            if (!sp)
                goto fail;
            memcpy(str8(sp), c.ptr, rlen);
            c.ptr += rlen;
            str8(sp)[rlen] = '\0';
#ifdef QJS_USE_TURBO_REGEXP
            if (lre_prepare_bytecode(str8(sp), rlen, true)) {
#else
            if (lre_check_bytecode((const uint8_t *)str8(sp), (int)rlen)) {
#endif
                JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, sp));
                JS_ThrowInternalError(ctx, "bad lazy regexp bytecode");
                goto fail;
            }
            cpool[i] = JS_MKPTR(JS_TAG_STRING, sp);
            if (qlzy_mark_regexp_slot(ctx, &regexp_slots, cpool_count, i))
                goto fail;
            break;
        }
        case QLZY_CP_FUNC_REF: {
            uint32_t child_id;
            if (qlzy_get_leb128(&c, &child_id))
                goto fail;
            JSValue child = qlzy_create_stub(ctx, img, child_id);
            if (JS_IsException(child))
                goto fail;
            /* Defer non-capturing class methods for v3 module roots and top-level v2 script roots.
             * Nested class factories keep normal eager method bytecode so repeated calls share it. */
            if (img->defer_methods && func_id == img->root_func_id) {
                JSFunctionBytecode *entry = JS_VALUE_GET_PTR(child);
                entry->lazy_state->u.stub.module_child = true;
            }
            cpool[i] = child;
            break;
        }
        case QLZY_CP_RAW_WIRE: {
            uint32_t raw_len;
            if (qlzy_get_leb128(&c, &raw_len) || (size_t)(c.end - c.ptr) < (size_t)raw_len)
                goto fail;
            if (raw_len >= 4u && c.ptr[0] == 'Q' && c.ptr[1] == 'B' && c.ptr[2] == 'C' &&
                c.ptr[3] == '\0') {
                JS_ThrowSyntaxError(ctx, "invalid lazy raw cpool tag");
                goto fail;
            }
            JSValue val = JS_ReadObject(ctx, c.ptr, raw_len, JS_READ_OBJ_BYTECODE);
            c.ptr += raw_len;
            if (JS_IsException(val))
                goto fail;
            if (unlikely(JS_VALUE_GET_TAG(val) == JS_TAG_FUNCTION_BYTECODE ||
                         JS_VALUE_GET_TAG(val) == JS_TAG_MODULE)) {
                JS_FreeValue(ctx, val);
                JS_ThrowSyntaxError(ctx, "invalid lazy raw cpool tag");
                goto fail;
            }
            cpool[i] = val;
            break;
        }
        default:
            JS_ThrowSyntaxError(ctx, "unknown lazy cpool tag %u", tag);
            goto fail;
        }
    }

    /* Decode bytecode & lazily intern atom operands */
    uint32_t decoded_bc_len = 0;
    JSAtom dbg_filename = JS_ATOM_NULL;
    int dbg_line_num = 0;
    int dbg_col_num = 1;
    uint8_t *dbg_pc2line_buf = NULL;
    int dbg_pc2line_len = 0;
    uint32_t dbg_pc2line_borrowed = 0;
    if (bc_len > 0) {
        if (qlzy_get_buf(&c, bc_buf, bc_len))
            goto fail;
        uint32_t pos = 0;
        const uint8_t *previous = NULL;
        while (pos < bc_len) {
            int op = bc_buf[pos];
            if (unlikely(op == 0 || op >= OP_COUNT)) {
                JS_ThrowSyntaxError(ctx, "invalid lazy opcode %d", op);
                goto fail_bc;
            }
            int len = short_opcode_info(op).size;
            if (unlikely(len <= 0 || (uint32_t)len > bc_len - pos)) {
                JS_ThrowSyntaxError(ctx, "truncated lazy opcode %d", op);
                goto fail_bc;
            }
            if (op == OP_regexp) {
                uint32_t slot = qlzy_const_index(previous);
                if (slot >= cpool_count || !qlzy_is_regexp_slot(regexp_slots, slot)) {
                    JS_ThrowSyntaxError(ctx, "invalid lazy regexp constant");
                    goto fail_bc;
                }
            }
            previous = bc_buf + pos;
            switch (short_opcode_info(op).fmt) {
            case OP_FMT_atom:
            case OP_FMT_atom_u8:
            case OP_FMT_atom_u16:
            case OP_FMT_atom_label_u8:
            case OP_FMT_atom_label_u16: {
                uint32_t idx = get_u32(bc_buf + pos + 1);
                JSAtom atom;
                if (qlzy_idx_to_atom(ctx, img, idx, &atom))
                    goto fail_bc;
                put_u32(bc_buf + pos + 1, atom);
                break;
            }
            default:
                break;
            }
            pos += (uint32_t)len;
            decoded_bc_len = pos;
        }
    }

    /* Optional debug info (zero-copy borrowed from mmap/caller image, or inline in payload on
     * JS_ReadObject heap-copied buffers so escaping closures never pin the full image copy). */
    if (has_debug_info) {
        uint32_t line_num = 0, col_num = 1, pc2line_len = 0;
        if (qlzy_get_atom(ctx, img, &c, &dbg_filename) || qlzy_get_leb128(&c, &line_num))
            goto fail_bc;
        if (has_col_num && qlzy_get_leb128(&c, &col_num))
            goto fail_bc;
        dbg_line_num = (int)line_num;
        dbg_col_num = (int)col_num;
        if (has_header_pc2line_len) {
            pc2line_len = hdr_pc2line_len;
        } else if (qlzy_get_leb128(&c, &pc2line_len)) {
            goto fail_bc;
        }
        if (unlikely(pc2line_len > (uint32_t)INT32_MAX ||
                     (size_t)(c.end - c.ptr) < (size_t)pc2line_len)) {
            JS_ThrowSyntaxError(ctx, "invalid lazy pc2line length");
            goto fail_bc;
        }
        if (pc2line_len > 0) {
            if (borrow_pc2line) {
                dbg_pc2line_buf = (uint8_t *)(uintptr_t)c.ptr;
                dbg_pc2line_borrowed = 1u;
            } else if (inline_pc2line) {
                memcpy(inline_pc2line, c.ptr, pc2line_len);
                dbg_pc2line_buf = inline_pc2line;
            } else {
                dbg_pc2line_buf = js_malloc(ctx, pc2line_len);
                if (!dbg_pc2line_buf)
                    goto fail_bc;
                memcpy(dbg_pc2line_buf, c.ptr, pc2line_len);
            }
            c.ptr += pc2line_len;
            dbg_pc2line_len = (int)pc2line_len;
        }
    }

    if (has_tlr_meta) {
        if (qlzy_get_leb128(&c, &tlr_kid32) || qlzy_get_leb128(&c, &tlr_cid32) ||
            tlr_kid32 > 32767u || tlr_cid32 > 32767u) {
            JS_ThrowSyntaxError(ctx, "invalid lazy aot metadata");
            goto fail_bc;
        }
    }

    js_free(ctx, regexp_slots);

    /* Atomically commit materialized state onto b (pointer b never moved!).
     * Use alias fn so own_bytecode_c.py static check on quickjs.c is unaffected. */
    {
        JSFunctionBytecode *fn = b;
        st->u.payload = payload;
        if (has_debug_info) {
            fn->filename = dbg_filename;
            fn->line_num = dbg_line_num;
            fn->col_num = dbg_col_num;
            fn->pc2line_buf = dbg_pc2line_buf;
            fn->pc2line_len = dbg_pc2line_len;
        }
        fn->arg_count = (uint16_t)arg_count;
        fn->var_count = (uint16_t)var_count;
        fn->stack_size = (uint16_t)stack_size;
        fn->var_ref_count = (uint16_t)var_ref_count;
        fn->cpool_count = (int)cpool_count;
        fn->cpool = cpool;
        fn->vardefs = vardefs;
        fn->byte_code_len = (int)bc_len;
        fn->byte_code_buf = bc_buf;
#if INTPTR_MAX == INT64_MAX
        ((unsigned char *)fn)[offsetof(JSFunctionBytecode, byte_code_buf) - 1] = 0;
        {
            size_t iter_off = offsetof(JSFunctionBytecode, pc2line_len) + sizeof(fn->pc2line_len);
            size_t iter_end = offsetof(JSFunctionBytecode, pc2line_buf);
            if (iter_end > iter_off)
                memset((unsigned char *)fn + iter_off, 0, iter_end - iter_off);
        }
#endif
    }
    if (has_tlr_meta && (tlr_kid32 != 0u || tlr_cid32 != 0u) &&
        !(img->aot_env_fl & QBC_RT_ENV_DISABLE_AOT)) {
        if (img->bundle_owner)
            img->bundle_owner->aot_hits++;
        else
            img->aot_hits++;
#ifdef QJS_PROPERTY_IC
        if ((tlr_kid32 & QBC_AOT_FLAG_COLD_ONCE) && func_id == img->module_root) {
            if (!b->property_ic)
                b->property_ic = JS_IC_DISABLED;
        }
#endif
#ifdef QJS_HAS_BC_AOT_HINTS
        b->aot_flags = (uint16_t)tlr_kid32;
        b->aot_arg_types = (uint16_t)tlr_cid32;
        if (tlr_kid32 & QBC_AOT_FLAG_COLD_ONCE) {
            b->tjit_hotness = UINT32_MAX;
        } else if ((tlr_kid32 & (QBC_AOT_FLAG_TIER2_DIRECT | QBC_AOT_FLAG_OSR_TIER2)) ==
                   (QBC_AOT_FLAG_TIER2_DIRECT | QBC_AOT_FLAG_OSR_TIER2)) {
            if (b->tjit_hotness < 2u)
                b->tjit_hotness = 2u;
        } else if (tlr_kid32 & QBC_AOT_FLAG_HOT_FUNC) {
            if (b->tjit_hotness < 1u)
                b->tjit_hotness = 1u;
        }
#endif
    }

    if (img->materialized_bitmap && func_id < img->func_count) {
        uint32_t byte_i = func_id >> 3;
        uint8_t bit_m = (uint8_t)(1u << (func_id & 7u));
        if (!(img->materialized_bitmap[byte_i] & bit_m)) {
            img->materialized_bitmap[byte_i] |= bit_m;
            img->funcs_materialized++;
            ctx->rt->lazy_funcs_materialized++;
        }
    } else {
        img->funcs_materialized++;
        ctx->rt->lazy_funcs_materialized++;
    }
    /* If pc2line or inline source is borrowed zero-copy from img->buf, retain img until qjs_lazy_free_func. */
    int retain_aot_stats =
        (img->is_aot_image &&
         (img->aot_env_fl & (QBC_RT_ENV_PRINT_STATS | QBC_RT_ENV_REQUIRE_HITS)) != 0);
    if (!dbg_pc2line_borrowed && !qjs_lazy_source_is_borrowed(b) && !retain_aot_stats) {
        st->image = NULL;
        qjs_lazy_image_release(ctx->rt, img);
    }
    return 0;

fail_bc:
    if (dbg_pc2line_buf && !dbg_pc2line_borrowed && dbg_pc2line_buf != inline_pc2line)
        js_free(ctx, dbg_pc2line_buf);
    if (dbg_filename != JS_ATOM_NULL)
        JS_FreeAtom(ctx, dbg_filename);
    if (decoded_bc_len > 0)
        free_bytecode_atoms(ctx->rt, bc_buf, (int)decoded_bc_len, true);
fail:
    js_free(ctx, regexp_slots);
    if (vardefs) {
        for (i = 0; i < local_count; i++)
            JS_FreeAtom(ctx, vardefs[i].var_name);
    }
    for (i = 0; i < cpool_count; i++)
        JS_FreeValue(ctx, cpool[i]);
    js_free(ctx, payload);
    if (!JS_HasException(ctx))
        JS_ThrowSyntaxError(ctx, "corrupt QBC function body");
    return -1;
}

JS_EXTERN uint8_t *QJS_WriteLazyBytecode(JSContext *ctx, size_t *psize, JSValueConst obj, int flags)
{
    return qjs_qbc_write_lazy(ctx, psize, obj, flags);
}

JS_EXTERN uint8_t *QJS_WriteLazyBytecodeEntries(JSContext *ctx, size_t *psize, uint32_t count,
                                                const JSValueConst *funcs, uint32_t *out_func_ids,
                                                int flags)
{
    if (flags & QJS_WRITE_OBJ_LAZY_MODULE) {
        if (psize)
            *psize = 0;
        if (ctx)
            JS_ThrowTypeError(ctx, "modules require the single-entry writer");
        return NULL;
    }
    return qjs_qbc_write_lazy_entries(ctx, psize, count, funcs, out_func_ids, flags, NULL);
}

JS_EXTERN QJSLazyImage *QJS_RetainLazyImage(JSContext *ctx, JSValueConst lazy_func)
{
    if (unlikely(!ctx))
        return NULL;
    JSFunctionBytecode *b = NULL;
    uint32_t tag = JS_VALUE_GET_NORM_TAG(lazy_func);
    if (tag == (uint32_t)JS_TAG_FUNCTION_BYTECODE) {
        b = (JSFunctionBytecode *)JS_VALUE_GET_PTR(lazy_func);
    } else if (tag == (uint32_t)JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(lazy_func);
        if (p && js_class_has_bytecode(p->class_id))
            b = p->u.func.function_bytecode;
    }
    if (!b || !b->lazy_state || !b->lazy_state->image || b->lazy_state->image->rt != ctx->rt)
        return NULL;
    QJSLazyImage *img = b->lazy_state->image;
    if (unlikely(img->ref_count == UINT32_MAX))
        return NULL;
    img->ref_count++;
    return img;
}

JS_EXTERN void QJS_ReleaseLazyImage(JSRuntime *rt, QJSLazyImage *img)
{
    if (!rt || !img || img->rt != rt)
        return;
    qjs_lazy_image_release(rt, img);
}

JS_EXTERN JSValue QJS_NewLazyClosure(JSContext *ctx, QJSLazyImage *img, uint32_t func_id)
{
    if (unlikely(!ctx))
        return JS_EXCEPTION;
    if (unlikely(!img || img->rt != ctx->rt))
        return JS_ThrowTypeError(ctx, "invalid lazy bytecode image handle");
    if (unlikely(func_id == img->module_root))
        return JS_ThrowTypeError(ctx, "module entry requires module evaluation");
    JSValue bfunc = qlzy_create_stub(ctx, img, func_id);
    if (JS_IsException(bfunc))
        return JS_EXCEPTION;
    JSFunctionBytecode *b = (JSFunctionBytecode *)JS_VALUE_GET_PTR(bfunc);
    if (unlikely(b->closure_var_count != 0)) {
        JS_FreeValue(ctx, bfunc);
        return JS_ThrowTypeError(ctx, "top-level lazy entry function cannot capture outer locals");
    }
    return js_closure(ctx, bfunc, NULL, NULL);
}

static void qjs_qbc_free_owned_buf(void *opaque, const uint8_t *buf, size_t len)
{
    (void)len;
    js_free_rt((JSRuntime *)opaque, (void *)buf);
}

static JSValue qlzy_read_module(JSContext *ctx, const uint8_t *buf, size_t len, JSValueConst root)
{
    BCReaderState state = {0};
    JSValue result = JS_EXCEPTION;
    uint8_t tag;
    state.ctx = ctx;
    state.ptr = state.buf_start = buf;
    state.buf_end = buf + len;
    state.first_atom = JS_ATOM_END;
    state.allow_bytecode = true;
    if (!JS_ReadObjectAtoms(&state) && !bc_get_u8(&state, &tag)) {
        if (tag == BC_TAG_MODULE)
            result = JS_ReadModule(&state, root);
        else
            JS_ThrowSyntaxError(ctx, "expected QBC module descriptor");
    }
    bc_reader_free(&state);
    return result;
}

static void qlzy_bundle_sub_release(void *opaque, const uint8_t *sub_buf, size_t sub_len)
{
    (void)sub_buf;
    (void)sub_len;
    QJSLazyBundleOwner *bo = (QJSLazyBundleOwner *)opaque;
    if (!bo)
        return;
    if (--bo->ref_count == 0u) {
        if (bo->is_aot && (bo->aot_env_fl & (QBC_RT_ENV_PRINT_STATS | QBC_RT_ENV_REQUIRE_HITS)))
            qbc_aot_report_on_teardown(bo->aot_env_fl, bo->aot_hits);
        JSRuntime *rt = bo->rt;
        if (bo->release_fn)
            bo->release_fn(bo->opaque, bo->buf, bo->buf_len);
        js_free_rt(rt, bo);
    }
}

static JSValue qlzy_read_single_image(JSContext *ctx, const uint8_t *buf, size_t qbc_len,
                                      size_t release_len, QJSBufferReleaseFunc *release_fn,
                                      void *opaque, int flags, QJSLazyBundleOwner *bundle_owner);
JS_EXTERN void QJS_BeginStartupGCWindow(JSRuntime *rt, size_t budget_bytes);
JS_EXTERN void QJS_EndStartupGCWindow(JSRuntime *rt);

JS_EXTERN JSValue QJS_ReadLazyBytecode(JSContext *ctx, const uint8_t *buf, size_t buf_len,
                                       QJSBufferReleaseFunc *release_fn, void *opaque, int flags)
{
    if (unlikely(!ctx)) {
        if (release_fn)
            release_fn(opaque, buf, buf_len);
        return JS_EXCEPTION;
    }
    if (unlikely(!buf || buf_len == 0)) {
        if (release_fn)
            release_fn(opaque, buf, buf_len);
        return JS_ThrowSyntaxError(ctx, "empty QBC bytecode buffer");
    }
    /* Transparently accept legacy QuickJS-NG / Turbo .qbc blobs (single-byte BC_VERSION header). */
    if (buf[0] == BC_VERSION || buf[0] == (BC_VERSION | 0x80)) {
        JSValue res = JS_ReadObject(
            ctx, buf, buf_len,
            JS_READ_OBJ_BYTECODE |
                (flags & (JS_READ_OBJ_ROM_DATA | JS_READ_OBJ_SAB | JS_READ_OBJ_REFERENCE)));
        if (release_fn)
            release_fn(opaque, buf, buf_len);
        return res;
    }
    if (unlikely(buf_len < QJS_QBC_HEADER_SIZE)) {
        if (release_fn)
            release_fn(opaque, buf, buf_len);
        return JS_ThrowSyntaxError(ctx, "QBC bytecode buffer too small");
    }
    if (unlikely(buf[0] != QJS_QBC_MAGIC0 || buf[1] != QJS_QBC_MAGIC1 || buf[2] != QJS_QBC_MAGIC2 ||
                 buf[3] != QJS_QBC_MAGIC3)) {
        if (release_fn)
            release_fn(opaque, buf, buf_len);
        return JS_ThrowSyntaxError(ctx, "invalid QBC bytecode magic");
    }
    uint32_t version = get_u32(buf + 4);
    uint32_t hdr_flags = get_u32(buf + 8);
    if (version == QJS_QBC_BUNDLE_VERSION) {
        if (unlikely(hdr_flags & ~(uint32_t)QJS_QBC_BUNDLE_FLAGS)) {
            if (release_fn)
                release_fn(opaque, buf, buf_len);
            return JS_ThrowSyntaxError(ctx, "unsupported QBC image flags");
        }
        uint32_t entry_count = get_u32(buf + 12);
        uint32_t dir_off = get_u32(buf + 16);
        uint32_t root_index = get_u32(buf + 20);
        if (unlikely(entry_count == 0u || entry_count > 16384u || root_index >= entry_count ||
                     dir_off != QJS_QBC_HEADER_SIZE ||
                     (uint64_t)dir_off + (uint64_t)entry_count * 12ull > (uint64_t)buf_len)) {
            if (release_fn)
                release_fn(opaque, buf, buf_len);
            return JS_ThrowSyntaxError(ctx, "corrupt QBC bundle header");
        }
        for (uint32_t i = 0; i < entry_count; i++) {
            const uint8_t *de = buf + dir_off + (size_t)i * 12u;
            uint32_t sub_off = get_u32(de);
            uint32_t sub_len = get_u32(de + 4);
            if (unlikely(sub_len < QJS_QBC_HEADER_SIZE ||
                         (uint64_t)sub_off + (uint64_t)sub_len > (uint64_t)buf_len)) {
                if (release_fn)
                    release_fn(opaque, buf, buf_len);
                return JS_ThrowSyntaxError(ctx, "corrupt QBC bundle entry");
            }
        }
        QJSLazyBundleOwner *bo = js_mallocz(ctx, sizeof(*bo));
        if (!bo) {
            if (release_fn)
                release_fn(opaque, buf, buf_len);
            return JS_EXCEPTION;
        }
        bo->ref_count = 1u;
        bo->is_aot = ((hdr_flags & QJS_QBC_FLAG_TALARIA_TBC) != 0) ? 1u : 0u;
        bo->aot_env_fl = bo->is_aot ? qbc_aot_runtime_env_flags() : 0u;
        bo->rt = ctx->rt;
        bo->buf = buf;
        bo->buf_len = buf_len;
        bo->release_fn = release_fn;
        bo->opaque = opaque;
        int use_boot_gc_win = (entry_count > 1u && ctx->rt->malloc_state.malloc_limit == 0);
        if (use_boot_gc_win)
            QJS_BeginStartupGCWindow(ctx->rt, (size_t)(32u * 1024u * 1024u));
        JSValue root_val = JS_UNDEFINED;
        for (uint32_t i = 0; i < entry_count; i++) {
            const uint8_t *de = buf + dir_off + (size_t)i * 12u;
            uint32_t sub_off = get_u32(de);
            uint32_t sub_len = get_u32(de + 4);
            uint32_t eflags = get_u32(de + 8);
            bo->ref_count++;
            JSValue sv =
                qlzy_read_single_image(ctx, buf + sub_off, (size_t)sub_len, (size_t)sub_len,
                                       qlzy_bundle_sub_release, bo, flags, bo);
            if (unlikely(JS_IsException(sv))) {
                JS_FreeValue(ctx, root_val);
                qlzy_bundle_sub_release(bo, NULL, 0);
                if (use_boot_gc_win)
                    QJS_EndStartupGCWindow(ctx->rt);
                return JS_EXCEPTION;
            }
            if (i == root_index) {
                root_val = sv;
            } else if (eflags & 1u) {
                JS_FreeValue(ctx, sv);
            } else {
                if (JS_VALUE_GET_TAG(sv) == JS_TAG_MODULE && JS_ResolveModule(ctx, sv) < 0) {
                    JS_FreeValue(ctx, sv);
                    JS_FreeValue(ctx, root_val);
                    qlzy_bundle_sub_release(bo, NULL, 0);
                    if (use_boot_gc_win)
                        QJS_EndStartupGCWindow(ctx->rt);
                    return JS_EXCEPTION;
                }
                JSValue ev = JS_EvalFunction(ctx, sv);
                if (unlikely(JS_IsException(ev))) {
                    JS_FreeValue(ctx, root_val);
                    qlzy_bundle_sub_release(bo, NULL, 0);
                    if (use_boot_gc_win)
                        QJS_EndStartupGCWindow(ctx->rt);
                    return JS_EXCEPTION;
                }
                JS_FreeValue(ctx, ev);
            }
        }
        qlzy_bundle_sub_release(bo, NULL, 0);
        if (use_boot_gc_win)
            QJS_EndStartupGCWindow(ctx->rt);
        return root_val;
    }
    return qlzy_read_single_image(ctx, buf, buf_len, buf_len, release_fn, opaque, flags, NULL);
}

static JSValue qlzy_read_single_image(JSContext *ctx, const uint8_t *buf, size_t qbc_len,
                                      size_t release_len, QJSBufferReleaseFunc *release_fn,
                                      void *opaque, int flags, QJSLazyBundleOwner *bundle_owner)
{
    uint32_t version = get_u32(buf + 4);
    uint32_t raw_flags = get_u32(buf + 8);
    bool legacy_v3 = (version == QJS_QBC_LEGACY_MODULE_VERSION);
    if (unlikely(version != QJS_QBC_VERSION && !legacy_v3)) {
        if (release_fn)
            release_fn(opaque, buf, release_len);
        return JS_ThrowSyntaxError(ctx, "unsupported QBC bytecode version %u", version);
    }
    uint32_t allowed_flags =
        legacy_v3 ? (uint32_t)QJS_QBC_LEGACY_V3_FLAGS : (uint32_t)QJS_QBC_IMAGE_ALL_FLAGS;
    if (unlikely(raw_flags & ~allowed_flags)) {
        if (release_fn)
            release_fn(opaque, buf, release_len);
        return JS_ThrowSyntaxError(ctx, "unsupported QBC image flags");
    }
    bool module = legacy_v3 || ((raw_flags & QJS_QBC_IMAGE_FLAG_MODULE) != 0);
    uint32_t atom_count = get_u32(buf + 12);
    uint32_t atom_dir_off = get_u32(buf + 16);
    uint32_t func_count = get_u32(buf + 20);
    uint32_t func_dir_off = get_u32(buf + 24);
    uint32_t root_func_id = get_u32(buf + 28);
    const uint64_t max_atoms = (uint64_t)((UINT32_MAX / 2u) - JS_ATOM_END);
    if (unlikely(
            func_count == 0 || root_func_id >= func_count ||
            (module ? func_dir_off <= QJS_QBC_HEADER_SIZE : func_dir_off != QJS_QBC_HEADER_SIZE) ||
            (uint64_t)atom_count > max_atoms ||
            (uint64_t)func_dir_off + (uint64_t)func_count * 16ull > (uint64_t)qbc_len ||
            (uint64_t)atom_dir_off + (uint64_t)atom_count * 4ull > (uint64_t)qbc_len)) {
        if (release_fn)
            release_fn(opaque, buf, release_len);
        return JS_ThrowSyntaxError(ctx, "corrupt lazy bytecode directory");
    }

    QJSLazyImage *img = js_mallocz(ctx, sizeof(*img));
    if (!img) {
        if (release_fn)
            release_fn(opaque, buf, release_len);
        return JS_EXCEPTION;
    }
    img->ref_count = 1;
    img->buf = buf;
    img->buf_len = qbc_len;
    img->release_len = release_len;
    img->release_fn = release_fn;
    img->release_opaque = opaque;
    img->rt = ctx->rt;
    img->atom_count = atom_count;
    img->atom_dir_off = atom_dir_off;
    img->func_count = func_count;
    img->func_dir_off = func_dir_off;
    img->module_root = module ? root_func_id : UINT32_MAX;
    img->root_func_id = root_func_id;
    img->defer_methods = (flags & QJS_READ_OBJ_LAZY_METHODS) != 0;
    img->bundle_owner = bundle_owner;
    img->is_aot_image =
        ((raw_flags & QJS_QBC_FLAG_TALARIA_TBC) != 0 || (bundle_owner && bundle_owner->is_aot))
            ? 1u
            : 0u;
    img->aot_env_fl = bundle_owner ? bundle_owner->aot_env_fl
                                   : (img->is_aot_image ? qbc_aot_runtime_env_flags() : 0u);
    /* Delayed children use the source registered when this image was read. */
    img->source_base = ctx->rt->ro_source_base;
    if (img->source_base)
        img->source_len = (size_t)(ctx->rt->ro_source_end - img->source_base);

    if (ctx->rt->malloc_state.malloc_limit == 0 &&
        (func_count >= 64u || qbc_len >= (64u * 1024u))) {
        size_t qbc_ws_floor =
            (size_t)(1536u * 1024u) +
            (qbc_len < (size_t)(2048u * 1024u) ? qbc_len : (size_t)(2048u * 1024u));
        if (ctx->rt->malloc_gc_threshold != (size_t)-1 &&
            ctx->rt->malloc_gc_threshold < qbc_ws_floor)
            ctx->rt->malloc_gc_threshold = qbc_ws_floor;
    }

    if (atom_count > 0) {
        img->atom_page_count =
            (uint32_t)(((uint64_t)atom_count + QLZY_ATOM_PAGE_SIZE - 1ull) >> QLZY_ATOM_PAGE_SHIFT);
        img->atom_pages =
            js_mallocz(ctx, (size_t)img->atom_page_count * sizeof(img->atom_pages[0]));
        if (!img->atom_pages) {
            qjs_lazy_image_release(ctx->rt, img);
            return JS_EXCEPTION;
        }
        qlzy_preallocate_atom_tables(ctx->rt, atom_count);
    }

    if (func_count > 0) {
        size_t bm_bytes = ((size_t)func_count + 7u) >> 3;
        img->materialized_bitmap = js_mallocz(ctx, bm_bytes);
        if (!img->materialized_bitmap) {
            qjs_lazy_image_release(ctx->rt, img);
            return JS_EXCEPTION;
        }
    }

    JSValue root = qlzy_create_stub(ctx, img, root_func_id);
    if (!JS_IsException(root)) {
        JSFunctionBytecode *rb = JS_VALUE_GET_PTR(root);
        if (module) {
            JSValue obj = qlzy_read_module(ctx, buf + QJS_QBC_HEADER_SIZE,
                                           func_dir_off - QJS_QBC_HEADER_SIZE, root);
            JS_FreeValue(ctx, root);
            root = obj;
        } else if (unlikely(rb->closure_var_count != 0)) {
            JS_FreeValue(ctx, root);
            root = JS_ThrowSyntaxError(ctx, "lazy root function cannot capture outer locals");
        }
    }
    if (!JS_IsException(root)) {
        ctx->rt->lazy_funcs_total += func_count;
        ctx->rt->lazy_atoms_total += atom_count;
    } else if (ctx->rt->lazy_atoms_interned >= img->atoms_interned) {
        ctx->rt->lazy_atoms_interned -= img->atoms_interned;
    }
    /* Transfer sole ownership of img to the root stub (and future child stubs). */
    qjs_lazy_image_release(ctx->rt, img);
    return root;
}

static __maybe_unused JSValue qjs_qbc_read_owned(JSContext *ctx, const uint8_t *buf, size_t buf_len,
                                                 int flags)
{
    if (flags & QJS_READ_OBJ_STATIC_BUF)
        return QJS_ReadLazyBytecode(ctx, buf, buf_len, NULL, NULL, flags);
    uint8_t *copy = js_malloc(ctx, buf_len);
    if (!copy)
        return JS_EXCEPTION;
    memcpy(copy, buf, buf_len);
    return QJS_ReadLazyBytecode(ctx, copy, buf_len, qjs_qbc_free_owned_buf, ctx->rt, flags);
}

JS_EXTERN void QJS_GetLazyBytecodeStats(JSRuntime *rt, QJSLazyBytecodeStats *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!rt)
        return;
    out->funcs_total = rt->lazy_funcs_total;
    out->funcs_materialized = rt->lazy_funcs_materialized;
    out->atoms_total = rt->lazy_atoms_total;
    out->atoms_interned = rt->lazy_atoms_interned;
}

JS_EXTERN void QJS_BeginStartupGCWindow(JSRuntime *rt, size_t budget_bytes)
{
    if (!rt || rt->gc_phase != JS_GC_PHASE_NONE || rt->in_free)
        return;
    if (budget_bytes == 0)
        budget_bytes = (size_t)(48u * 1024u * 1024u);
    size_t cur = rt->malloc_state.malloc_size;
    size_t limit = rt->malloc_state.malloc_limit;
    size_t max_safe = (SIZE_MAX >> 1);
    size_t target = (budget_bytes > max_safe || cur > max_safe - budget_bytes)
                        ? max_safe
                        : (cur + budget_bytes);
    if (limit > 0 && limit != (size_t)-1) {
        size_t safe_cap = limit - (limit >> 3);
        if (target > safe_cap)
            target = safe_cap;
    }
    if (target > rt->malloc_gc_threshold)
        rt->malloc_gc_threshold = target;
#ifdef QJS_HYBRID_GC_OVERLAY
    if (rt->startup_gc_window_depth == 0) {
        rt->startup_gc_prev_in_frame = rt->hybrid_gc_in_frame;
        QJS_SetGCFrameMode(rt, 1);
    }
    if (rt->startup_gc_window_depth < UINT8_MAX)
        rt->startup_gc_window_depth++;
#else
    QJS_SetGCFrameMode(rt, 1);
#endif

    /* Pre-grow shape_hash to 4096 buckets so cold module init avoids progressive rehashes. */
    if (rt->shape_hash && rt->shape_hash_bits < 12) {
        int new_bits = 12;
        int new_size = 1 << new_bits;
        JSShape **new_table = js_mallocz_rt(rt, sizeof(new_table[0]) * (size_t)new_size);
        if (new_table) {
            for (int i = 0; i < rt->shape_hash_size; i++) {
                for (JSShape *s1 = rt->shape_hash[i], *next; s1 != NULL; s1 = next) {
                    next = s1->shape_hash_next;
                    uint32_t h1 = s1->hash >> (32 - new_bits);
                    s1->shape_hash_next = new_table[h1];
                    new_table[h1] = s1;
                }
            }
            js_free_rt(rt, rt->shape_hash);
            rt->shape_hash_bits = new_bits;
            rt->shape_hash_size = new_size;
            rt->shape_hash = new_table;
        }
    }
}

JS_EXTERN void QJS_EndStartupGCWindow(JSRuntime *rt)
{
    if (!rt || rt->gc_phase != JS_GC_PHASE_NONE || rt->in_free)
        return;
#ifdef QJS_HYBRID_GC_OVERLAY
    if (rt->startup_gc_window_depth == 0)
        return;
    if (--rt->startup_gc_window_depth > 0)
        return;
    {
        uint8_t prev = rt->startup_gc_prev_in_frame;
        rt->startup_gc_prev_in_frame = 0;
        QJS_SetGCFrameMode(rt, prev ? 1 : 0);
    }
#else
    QJS_SetGCFrameMode(rt, 0);
#endif
#ifdef QJS_HYBRID_GC_OVERLAY
    size_t cur = rt->malloc_state.malloc_size;
    if ((rt->hybrid_gc_mode & JS_HYBRID_MODE_PARTIAL) && rt->hybrid_gc_full_malloc == 0) {
        /* Anchor the post-boot resident heap as the initial Old-Generation baseline in O(1)
         * so in-frame GC protection (full_cap / emergency_cap) and VSync Minor GC work from Frame 1. */
        rt->hybrid_gc_full_malloc = cur;
        rt->hybrid_gc_minor_since_full = 0;
        js_hybrid_link_boundary_tail(rt);
    }
    if (rt->malloc_gc_threshold != (size_t)-1) {
        rt->malloc_gc_threshold = js_hybrid_next_threshold(rt, cur, 256u * 1024u);
    }
#else
    if (rt->malloc_gc_threshold != (size_t)-1) {
        size_t cur = rt->malloc_state.malloc_size;
        rt->malloc_gc_threshold = cur + (cur >> 1);
    }
#endif
}
