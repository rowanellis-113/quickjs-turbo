/* QuickJS-Turbo TJIT — Pre-Built index/input/groups/indices Shape-Cached Dense Capture Array
 * Direct-Fill Fast Path for Zero-Backtrack non-global String.prototype.match(/.../) &
 * RegExp.prototype.exec (Gated by QJS_RJIT_DISABLE_EXEC_SHAPE_FAST=1, also respecting
 * QJS_RJIT_DISABLE_ZERO_BT=1):
 *  1. O(1) Per-Bytecode Zero-Backtrack Session & Pre-Built Shape Cache (`TJitRegExpExecShapeCache`):
 *     Keyed by `(ctx, rx->u.regexp.bytecode)` and ABA-guarded by `lre_rjit_bc_free_gen()`,
 *     eliminating per-call `lre_exec` header scans, `rjit_compute_bc_sigs` FNV hashing,
 *     optional-capture `memset` when `all_caps_mandatory` is set, and dynamic property creation:
 *       - Standard 4-slot result shape (`[length, index, input, groups]`) verified once per realm.
 *       - Named capture `groups` null-prototype hashed `JSShape` (`[g_1, ..., g_G]`) + direct
 *         `cap_to_group_slot[1..K]` table built once per `re_bytecode` (zero per-call `JS_NewAtom`,
 *         `strlen`, `JS_HasProperty`, `JS_DefinePropertyValue`, or shape transitions, giving 100%
 *         monomorphic `m.groups.<name>` DataIC hits).
 *       - `/d` (`hasIndices`) 5-slot result shape (`[length, index, input, groups, indices]`) +
 *         2-slot `indices` array shape (`[length, groups]`) + pooled 2-element `[start, end]` pairs.
 *  2. Pooled & Co-Allocated Inline-Property Dense Capture Array Direct-Fill:
 *     Reuses 256-entry `jrt->re_res_pool` up to 16 capture groups (growing `u.array.u.values`
 *     in place when needed) or co-allocates `JSObject` + inline `JSProperty` slots in one block
 *     plus exact/bucketed `JSValue[]` storage, writing `prop[0..4]` and `u.array.u.values[0..K-1]`
 *     directly without `JS_DefinePropertyValue*` or `expand_fast_array` calls.
 *  3. Unified 8-Bit / 16-Bit Capture Slicing (`tjit_exec_slice_capture_fast`):
 *     Zero-alloc empty/1-char static atoms, `$0` immutable `rx->u.regexp.pattern` share,
 *     8-bit `substr_cache`, 16-bit O(1) boundary-checked 64-bit SWAR ASCII-narrowing into
 *     `substr_cache`, and 512-entry 16-bit wide token cache (`clen <= 40`). */

#if defined(QJS_TJIT_ARCH_OK)
#pragma push_macro("malloc")
#pragma push_macro("calloc")
#pragma push_macro("realloc")
#pragma push_macro("free")
#undef malloc
#undef calloc
#undef realloc
#undef free

#include "src/common/regexp/flag-atoms.inc"

typedef struct LREZeroBtSession {
    const void *entry_obj;
    const uint8_t *bc_buf;
    const uint8_t *cbuf;
    int clen;
    int shift;
    uint8_t cap_count;
    uint8_t zbt_flags;
    uint8_t is_unicode;
    uint8_t cbuf_type;
} LREZeroBtSession;

typedef struct LREGeneralRjitSession {
    const void *entry_obj;
    const uint8_t *bc_buf;
    void *exec_ctx;
    const uint8_t *cbuf;
    int clen;
    uint8_t cbuf_type, cap_count, zbt_flags, took_tls;
} LREGeneralRjitSession;
extern int lre_rjit_open_general_session(LREGeneralRjitSession *, const uint8_t *, const uint8_t *,
                                         int, int, void *);
extern int lre_rjit_step_general_session(LREGeneralRjitSession *, uint8_t **, int);
extern void lre_rjit_close_general_session(LREGeneralRjitSession *);

typedef struct TJitRegExpMatchGlobalProtoCache {
    JSContext *ctx;
    uint64_t epoch;
    JSObject *proto;
    JSShape *proto_shape, *ctor_shape;
    uint32_t proto_prop_count;
    JSObject *sm_obj, *exec_obj, *sr_obj, *sp_obj, *ctor_obj;
    uint32_t sm_slot, exec_slot, sr_slot, sp_slot, ctor_slot;
    uint8_t rep_ok, spl_ok;
} TJitRegExpMatchGlobalProtoCache;

extern int lre_rjit_open_zero_bt_session(LREZeroBtSession *sess, const uint8_t *bc_buf,
                                         const uint8_t *cbuf, int clen, int shift);

static inline JSValue tjit_split_throw_lre_err(JSContext *ctx, int status)
{
    if (status == LRE_RET_TIMEOUT) {
        JS_ThrowInterrupted(ctx);
        return JS_EXCEPTION;
    }
    if (status == LRE_RET_BYTECODE_ERROR)
        return JS_ThrowInternalError(ctx, "corrupted bytecode in regexp execution");
    return JS_ThrowOutOfMemory(ctx);
}

static inline bool tjit_get_regexp_flag_atoms(JSRuntime *rt, JSAtom out_atoms[8])
{
    static const struct {
        char name[12];
        uint8_t length;
        uint32_t hash;
    } fdefs[8] = {
        {"hasIndices", 10, 0x019d5f70u},  {"global", 6, 0x04fc0996u},
        {"ignoreCase", 10, 0x013805fdu},  {"multiline", 9, 0x0c342653u},
        {"dotAll", 6, 0x0ee820b3u},       {"unicode", 7, 0x0fad343du},
        {"unicodeSets", 11, 0x0c91f478u}, {"sticky", 6, 0x0694e038u},
    };
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->re_flag_atoms_ready)) {
        uint32_t asz = (uint32_t)rt->atom_size;
        bool all_valid = true;
        for (unsigned i = 0; i < 8u; i++) {
            uint32_t a = jrt->re_flag_atoms[i];
            if (unlikely(a == 0u || a >= asz || atom_is_free(rt->atom_array[a]))) {
                all_valid = false;
                break;
            }
            out_atoms[i] = (JSAtom)a;
        }
        if (likely(all_valid))
            return true;
        jrt->re_flag_atoms_ready = 0u;
    }
    for (unsigned i = 0; i < 8u; i++) {
        JSAtom a = js_regexp_borrow_flag_atom(rt, fdefs[i].name, fdefs[i].length, fdefs[i].hash);
        if (unlikely(a == JS_ATOM_NULL))
            return false;
        out_atoms[i] = a;
        if (jrt)
            jrt->re_flag_atoms[i] = (uint32_t)a;
    }
    if (jrt)
        jrt->re_flag_atoms_ready = 1u;
    return true;
}

static inline bool tjit_is_intrinsic_sm_fn(JSContext *ctx, JSValue v)
{
    if (JS_VALUE_GET_TAG(v) != JS_TAG_OBJECT)
        return false;
    JSObject *o = JS_VALUE_GET_OBJ(v);
    return o->class_id == JS_CLASS_C_FUNCTION && o->u.cfunc.cproto == JS_CFUNC_generic &&
           o->u.cfunc.realm == ctx &&
           (o->u.cfunc.c_function.generic == TJIT_CFUNC_REGEXP_MATCH ||
            o->u.cfunc.c_function.generic == js_regexp_Symbol_match);
}

static inline bool tjit_is_intrinsic_flags_getter(JSContext *ctx, JSObject *fg)
{
    return fg && fg->class_id == JS_CLASS_C_FUNCTION && fg->u.cfunc.cproto == JS_CFUNC_getter &&
           fg->u.cfunc.realm == ctx &&
           (fg->u.cfunc.c_function.getter == js_regexp_get_flags ||
            fg->u.cfunc.c_function.getter == TJIT_CFUNC_REGEXP_GET_FLAGS);
}

static inline void tjit_re_touch_autoinit_prop(JSContext *ctx, JSObject *proto,
                                               JSShapeProperty **ps, JSProperty **pp, JSAtom atom)
{
    if (*ps && ((*ps)->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT &&
        js_autoinit_get_realm(*pp) == ctx && ctx->rt->malloc_state.malloc_limit == 0) {
        JSValue tmp = JS_GetProperty(ctx, JS_MKPTR(JS_TAG_OBJECT, proto), atom);
        if (unlikely(JS_IsException(tmp)))
            JS_FreeValue(ctx, JS_GetException(ctx));
        else
            JS_FreeValue(ctx, tmp);
        *ps = find_own_property(pp, proto, atom);
    }
}

extern uint64_t lre_rjit_bc_free_gen(void);
extern uint64_t lre_rjit_tls_id(void);
extern uint64_t lre_rjit_bc_addr_gen(const uint8_t *bc_buf);
extern int lre_rjit_entry_still_valid(const void *entry_obj, const uint8_t *bc_buf);
extern int lre_rjit_rt_allowed(void *opaque);
extern int lre_rjit_exec_zero_bt_once(const LREZeroBtSession *sess, const uint8_t *cbuf, int clen,
                                      uint8_t **capture, int cindex, void *opaque);
extern int lre_rjit_exec_zero_bt_scalar(const LREZeroBtSession *sess, const uint8_t *cbuf, int clen,
                                        int cindex, int *out_start, int *out_end, void *opaque);
extern void lre_rjit_extract_sess_sticky_bm(const LREZeroBtSession *sess, uint8_t *out_mode,
                                            uint64_t out_bm[4]);
extern int lre_rjit_bind_bt_session(const uint8_t *bc_buf, int shift, const void **out_entry,
                                    uint8_t *out_sticky_mode, uint64_t out_start_bm[4],
                                    uint8_t *out_zbt_flags);
extern int lre_rjit_exec_bt_cached(const void *entry_obj, uint8_t **capture, const uint8_t *cbuf,
                                   int cindex, int clen, int shift, void *opaque);
extern void lre_rjit_note_zbt_exec_shape_hit(int shift, uint32_t caps_filled, int kind_mask);
extern void lre_rjit_note_zbt_test_search_hit(int shift, int kind);

/* tjit_af6_exec_enabled() defined in tjit_internal.h */

static inline int tjit_test_search_fast_enabled(void)
{
    static uint8_t cached = 0;
    uint8_t m = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (unlikely(m == 0)) {
        const char *env = getenv("QJS_RJIT_DISABLE_TEST_SEARCH_FAST");
        m = (env && env[0] == '1') ? 2u : 1u;
        __atomic_store_n(&cached, m, __ATOMIC_RELAXED);
    }
    return m == 1u;
}

static inline int tjit_exec_shape_fast_enabled(void)
{
    static uint8_t cached = 0;
    uint8_t m = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (unlikely(m == 0)) {
        const char *env = getenv("QJS_RJIT_DISABLE_EXEC_SHAPE_FAST");
        m = (env && env[0] == '1') ? 2u : 1u;
        __atomic_store_n(&cached, m, __ATOMIC_RELAXED);
    }
    return m == 1u;
}

/* AF3: 256-slot (128 sets x 2-way associative) Fibonacci-hashed RegExp bytecode cache.
 * Eliminates 32-slot arena-stride thrashing on 20+ RegExp lexer tables (js-tokens, marked)
 * and unifies Zero-BT (sess_state==1) + Backtracking RJIT/VM (sess_state==2) + O(1) inline
 * 256-bit start_bm sticky reject in a single lookup pass. */
#define TJIT_RE_EXEC_BC_CACHE_SIZE 256u
#define TJIT_RE_EXEC_BC_SETS 64u
#define TJIT_RE_EXEC_BC_SET_MASK (TJIT_RE_EXEC_BC_SETS - 1u)
#define TJIT_RE_EXEC_MAX_CAPS 32u
#define TJIT_RE_EXEC_MAX_ALLOC 128u
#define TJIT_RE_WIDE_TOK_SIZE 512u
#define TJIT_RE_WIDE_TOK_MASK (TJIT_RE_WIDE_TOK_SIZE - 1u)

typedef struct TJitWideTokEntry {
    uint32_t hash;
    uint32_t len;
    JSString *s;
} TJitWideTokEntry;

typedef struct TJitRegExpExecBcSlot {
    JSContext *ctx;
    JSString *bytecode_str;
    const uint8_t *bc_buf;
    uint64_t bc_hash;
    uint64_t verified_tls_id;
    uint64_t verified_free_gen;
    uint64_t verified_addr_gen;
    LREZeroBtSession sess[2];
    const void *bt_entry[2];
    uint64_t start_bm[2][4];
    uint8_t sess_state[2];     /* 0 = unprobed, 1 = zero-bt ready, 2 = bt RJIT/VM ready */
    uint8_t sticky_bm_mode[2]; /* 0 = none, 1 = full 0..255 + reject >=256, 2 = ASCII <256 filter */
    uint8_t bt_zbt_flags[2];
    uint8_t alloc_count;
    uint16_t re_flags;
    uint8_t cap_count;
    uint8_t has_groups;
    uint8_t has_indices;
    uint8_t unique_group_count;
    uint16_t groups_prop_cap;
    JSShape *groups_shape;
    int16_t cap_to_group_slot[TJIT_RE_EXEC_MAX_CAPS];
} TJitRegExpExecBcSlot;

typedef struct TJitRegExpExecShapeCache {
    JSContext *shapes_ctx;
    JSObject *array_proto;
    JSShape *res_std_shape;     /* borrowed reference to verified ctx->regexp_result_shape */
    JSShape *res_indices_shape; /* owned 5-prop JSShape [length, index, input, groups, indices] */
    JSShape *indices_arr_shape; /* owned 2-prop JSShape [length, groups] */
    JSShape *clean_rx_w_shape;  /* borrowed 1-prop writable lastIndex RegExp instance shape */
    uint64_t clean_rx_epoch;
    TJitRegExpMatchGlobalProtoCache mng_proto;
    JSObject *ss_obj;
    uint32_t ss_slot;
    uint32_t evict_rr;
    TJitRegExpExecBcSlot slots[TJIT_RE_EXEC_BC_CACHE_SIZE];
    TJitWideTokEntry wide_tok[TJIT_RE_WIDE_TOK_SIZE];
} TJitRegExpExecShapeCache;

static inline __attribute__((always_inline)) uint32_t
tjit_re_exec_bc_set_base(JSContext *ctx, const JSString *bc_str)
{
    uint64_t k = (uint64_t)(uintptr_t)bc_str ^
                 ((uint64_t)(uint32_t)bc_str->len * UINT64_C(0x9e3779b97f4a7c15));
    uint64_t h = (k * UINT64_C(11400714819323198485)) >> 58;
    return (uint32_t)((h ^ ((uint64_t)(uintptr_t)ctx >> 6)) & TJIT_RE_EXEC_BC_SET_MASK) << 2;
}

static inline __attribute__((always_inline)) int
tjit_try_renew_re_exec_bc_slot_gen(TJitRegExpExecBcSlot *s, const uint8_t *re_bc,
                                   uint64_t cur_tls_id, uint64_t cur_free_gen)
{
    if (unlikely(cur_tls_id == 0ULL || s->verified_tls_id != cur_tls_id))
        return 0;
    if (unlikely(s->verified_addr_gen != lre_rjit_bc_addr_gen(re_bc)))
        return 0;
    for (int sh = 0; sh < 2; sh++) {
        uint8_t st = s->sess_state[sh];
        if (st == 1u) {
            if (unlikely(!lre_rjit_entry_still_valid(s->sess[sh].entry_obj, re_bc)))
                return 0;
        } else if (st == 2u && s->bt_entry[sh] != NULL) {
            if (unlikely(!lre_rjit_entry_still_valid(s->bt_entry[sh], re_bc)))
                return 0;
        }
    }
    s->verified_free_gen = cur_free_gen;
    return 1;
}

static inline __attribute__((always_inline)) TJitRegExpExecBcSlot *
tjit_lookup_re_exec_bc_slot_fast(TJitRegExpExecShapeCache *sc, JSContext *ctx, JSString *bc_str,
                                 const uint8_t *re_bc, uint64_t cur_free_gen, int shift,
                                 int allow_bt, uint32_t *out_set_base)
{
    uint32_t sb = tjit_re_exec_bc_set_base(ctx, bc_str);
    *out_set_base = sb;
    if (unlikely(!lre_rjit_rt_allowed(ctx)))
        return (TJitRegExpExecBcSlot *)(uintptr_t)1u;
    uint64_t cur_tls_id = lre_rjit_tls_id();
    if (unlikely(cur_tls_id == 0ULL))
        return NULL;
    for (uint32_t w = 0; w < 4u; w++) {
        TJitRegExpExecBcSlot *s = &sc->slots[sb + w];
        if (s->bytecode_str == bc_str && s->ctx == ctx && s->bc_buf == re_bc &&
            s->verified_tls_id == cur_tls_id &&
            (s->verified_free_gen == cur_free_gen ||
             tjit_try_renew_re_exec_bc_slot_gen(s, re_bc, cur_tls_id, cur_free_gen))) {
            uint8_t st = s->sess_state[shift];
            if (likely(st == 1u || (allow_bt && st == 2u)))
                return s;
            if (st == 2u)
                return (TJitRegExpExecBcSlot *)(uintptr_t)1u;
        }
    }
    return NULL;
}

static void tjit_flush_re_exec_shape_cache(JSRuntime *rt, TJitRuntime *jrt)
{
    if (!jrt || !jrt->re_exec_shape_cache)
        return;
    TJitRegExpExecShapeCache *sc = (TJitRegExpExecShapeCache *)jrt->re_exec_shape_cache;
    if (sc->res_indices_shape) {
        JSShape *sh = sc->res_indices_shape;
        sc->res_indices_shape = NULL;
        js_free_shape(rt, sh);
    }
    if (sc->indices_arr_shape) {
        JSShape *sh = sc->indices_arr_shape;
        sc->indices_arr_shape = NULL;
        js_free_shape(rt, sh);
    }
    sc->shapes_ctx = NULL;
    sc->array_proto = NULL;
    sc->res_std_shape = NULL;
    sc->clean_rx_w_shape = NULL;
    sc->clean_rx_epoch = 0;
    memset(&sc->mng_proto, 0, sizeof(sc->mng_proto));
    sc->ss_obj = NULL;
    sc->ss_slot = 0;
    for (uint32_t i = 0; i < TJIT_RE_EXEC_BC_CACHE_SIZE; i++) {
        if (sc->slots[i].groups_shape) {
            JSShape *gsh = sc->slots[i].groups_shape;
            sc->slots[i].groups_shape = NULL;
            js_free_shape(rt, gsh);
        }
        memset(&sc->slots[i], 0, sizeof(sc->slots[i]));
    }
    for (uint32_t i = 0; i < TJIT_RE_WIDE_TOK_SIZE; i++) {
        if (sc->wide_tok[i].s) {
            JSString *ws = sc->wide_tok[i].s;
            sc->wide_tok[i].s = NULL;
            sc->wide_tok[i].hash = 0;
            sc->wide_tok[i].len = 0;
            JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_STRING, ws));
        }
    }
}

static void tjit_free_re_exec_shape_cache(JSRuntime *rt, TJitRuntime *jrt)
{
    if (!jrt || !jrt->re_exec_shape_cache)
        return;
    tjit_flush_re_exec_shape_cache(rt, jrt);
    free(jrt->re_exec_shape_cache);
    jrt->re_exec_shape_cache = NULL;
}

static inline uint64_t tjit_hash_re_bc_bytes(const uint8_t *buf, uint32_t len)
{
    uint64_t h = 1469598103934665603ULL ^ (uint64_t)len;
    uint32_t i = 0;
    while (i + 8u <= len) {
        uint64_t v;
        memcpy(&v, buf + i, 8);
        h = (h ^ v) * 1099511628211ULL;
        i += 8u;
    }
    while (i < len) {
        h = (h ^ buf[i]) * 1099511628211ULL;
        i++;
    }
    return h;
}

static __attribute__((noinline)) bool
tjit_verify_or_build_result_shapes_cold(JSContext *ctx, TJitRegExpExecShapeCache *sc,
                                        bool need_indices)
{
    JSShape *rsh = ctx->regexp_result_shape;
    if (unlikely(!rsh || !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY])))
        return false;
    JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    if (unlikely(rsh->proto != ap || rsh->prop_count != 4 || rsh->deleted_prop_count != 0 ||
                 rsh->prop_size < 4))
        return false;

    if (sc->shapes_ctx != ctx || sc->array_proto != ap || sc->res_std_shape != rsh) {
        JSShapeProperty *prs = get_shape_prop(rsh);
        if (unlikely(prs[0].atom != JS_ATOM_length ||
                     prs[0].flags != (JS_PROP_WRITABLE | JS_PROP_LENGTH) ||
                     prs[1].atom != JS_ATOM_index || prs[1].flags != JS_PROP_C_W_E ||
                     prs[2].atom != JS_ATOM_input || prs[2].flags != JS_PROP_C_W_E ||
                     prs[3].atom != JS_ATOM_groups || prs[3].flags != JS_PROP_C_W_E))
            return false;
        if (sc->res_indices_shape) {
            JSShape *old_i = sc->res_indices_shape;
            sc->res_indices_shape = NULL;
            js_free_shape(ctx->rt, old_i);
        }
        if (sc->indices_arr_shape) {
            JSShape *old_ia = sc->indices_arr_shape;
            sc->indices_arr_shape = NULL;
            js_free_shape(ctx->rt, old_ia);
        }
        sc->shapes_ctx = ctx;
        sc->array_proto = ap;
        sc->res_std_shape = rsh;
    }

    if (need_indices && (!sc->res_indices_shape || !sc->indices_arr_shape)) {
        static const JSShapeProperty res_indices_props[5] = {
            {.atom = JS_ATOM_length, .flags = JS_PROP_WRITABLE | JS_PROP_LENGTH},
            {.atom = JS_ATOM_index, .flags = JS_PROP_C_W_E},
            {.atom = JS_ATOM_input, .flags = JS_PROP_C_W_E},
            {.atom = JS_ATOM_groups, .flags = JS_PROP_C_W_E},
            {.atom = JS_ATOM_indices, .flags = JS_PROP_C_W_E},
        };
        static const JSShapeProperty indices_arr_props[2] = {
            {.atom = JS_ATOM_length, .flags = JS_PROP_WRITABLE | JS_PROP_LENGTH},
            {.atom = JS_ATOM_groups, .flags = JS_PROP_C_W_E},
        };
        if (!sc->res_indices_shape) {
            JSShape *nish = js_new_shape_with2(ctx, ap, 5, res_indices_props);
            if (unlikely(!nish))
                return false;
            sc->shapes_ctx = ctx;
            sc->array_proto = ap;
            sc->res_std_shape = rsh;
            if (sc->res_indices_shape)
                js_free_shape(ctx->rt, sc->res_indices_shape);
            sc->res_indices_shape = nish;
        }
        if (!sc->indices_arr_shape) {
            JSShape *nash = js_new_shape_with2(ctx, ap, 2, indices_arr_props);
            if (unlikely(!nash))
                return false;
            sc->shapes_ctx = ctx;
            sc->array_proto = ap;
            sc->res_std_shape = rsh;
            if (sc->indices_arr_shape)
                js_free_shape(ctx->rt, sc->indices_arr_shape);
            sc->indices_arr_shape = nash;
        }
        if (unlikely(!sc->res_indices_shape))
            return tjit_verify_or_build_result_shapes_cold(ctx, sc, true);
    }
    return true;
}

static bool tjit_build_named_groups_shape(JSContext *ctx, const uint8_t *re_bc, int cap_cnt,
                                          JSShape **out_gsh, uint8_t *out_has_groups,
                                          uint8_t *out_unique_cnt, uint16_t *out_prop_cap,
                                          int16_t *out_cap_to_slot)
{
    const char *gp = lre_get_groupnames(re_bc);
    if (!gp) {
        *out_gsh = NULL;
        *out_has_groups = 0;
        *out_unique_cnt = 0;
        *out_prop_cap = 0;
        return true;
    }

    JSShapeProperty gprops[TJIT_RE_EXEC_MAX_CAPS];
    uint32_t n_unique = 0;
    out_cap_to_slot[0] = -1;

    for (int i = 1; i < cap_cnt; i++) {
        out_cap_to_slot[i] = -1;
        size_t nlen = strlen(gp);
        if (nlen > 0) {
            JSAtom ga = JS_NewAtomLen(ctx, gp, nlen);
            if (unlikely(ga == JS_ATOM_NULL)) {
                for (uint32_t k = 0; k < n_unique; k++)
                    JS_FreeAtom(ctx, gprops[k].atom);
                return false;
            }
            int found_slot = -1;
            for (uint32_t k = 0; k < n_unique; k++) {
                if (gprops[k].atom == ga) {
                    found_slot = (int)k;
                    break;
                }
            }
            if (found_slot >= 0) {
                JS_FreeAtom(ctx, ga);
                out_cap_to_slot[i] = (int16_t)found_slot;
            } else {
                gprops[n_unique].atom = ga;
                gprops[n_unique].flags = JS_PROP_C_W_E;
                out_cap_to_slot[i] = (int16_t)n_unique;
                n_unique++;
            }
        }
        gp += nlen + LRE_GROUP_NAME_TRAILER_LEN;
    }

    if (unlikely(n_unique == 0)) {
        *out_gsh = NULL;
        *out_has_groups = 0;
        *out_unique_cnt = 0;
        *out_prop_cap = 0;
        return true;
    }

    JSShape *gsh = js_new_shape_with2(ctx, NULL, (int)n_unique, gprops);
    for (uint32_t k = 0; k < n_unique; k++)
        JS_FreeAtom(ctx, gprops[k].atom);
    if (unlikely(!gsh))
        return false;

    *out_gsh = gsh;
    *out_has_groups = 1u;
    *out_unique_cnt = (uint8_t)n_unique;
    *out_prop_cap =
        (uint16_t)((uint32_t)gsh->prop_size > n_unique ? (uint32_t)gsh->prop_size : n_unique);
    return true;
}

static __attribute__((noinline)) TJitRegExpExecBcSlot *
tjit_get_re_exec_bc_slot_cold(JSContext *ctx, TJitRegExpExecShapeCache *sc, uint32_t set_base,
                              JSString *bc_str, const uint8_t *re_bc, int shift,
                              const uint8_t *str_buf, int str_len, int allow_bt)
{
    if (unlikely(!lre_rjit_rt_allowed(ctx)))
        return NULL;
    uint64_t cur_free_gen = lre_rjit_bc_free_gen();
    TJitRegExpExecBcSlot *slot = NULL;
    for (uint32_t w = 0; w < 4u; w++) {
        TJitRegExpExecBcSlot *cand = &sc->slots[set_base + w];
        if (cand->ctx == ctx && cand->bytecode_str == bc_str && cand->bc_buf == re_bc) {
            slot = cand;
            break;
        }
    }

    if (slot != NULL) {
        uint64_t cur_tls_id = lre_rjit_tls_id();
        if (slot->verified_tls_id != cur_tls_id || cur_tls_id == 0ULL) {
            /* Migrated JSRuntime to a different thread: drop all foreign-TLS RJIT pointers
             * without dereferencing them (the originating thread's RJitGlobal may be freed). */
            for (int sh = 0; sh < 2; sh++) {
                slot->sess_state[sh] = 0u;
                slot->bt_entry[sh] = NULL;
                memset(&slot->sess[sh], 0, sizeof(slot->sess[sh]));
            }
            uint64_t h = tjit_hash_re_bc_bytes(re_bc, (uint32_t)bc_str->len);
            if (unlikely(h != slot->bc_hash))
                goto rebuild_slot;
            slot->verified_addr_gen = lre_rjit_bc_addr_gen(re_bc);
            slot->verified_free_gen = cur_free_gen;
        } else if (slot->verified_free_gen != cur_free_gen) {
            uint64_t h = tjit_hash_re_bc_bytes(re_bc, (uint32_t)bc_str->len);
            if (unlikely(h != slot->bc_hash))
                goto rebuild_slot;
            /* Only drop RJIT entry pointers whose RJitCacheEntry was actually invalidated/evicted */
            for (int sh = 0; sh < 2; sh++) {
                uint8_t st_s = slot->sess_state[sh];
                if (st_s == 1u && !lre_rjit_entry_still_valid(slot->sess[sh].entry_obj, re_bc)) {
                    slot->sess_state[sh] = 0u;
                } else if (st_s == 2u && slot->bt_entry[sh] != NULL &&
                           !lre_rjit_entry_still_valid(slot->bt_entry[sh], re_bc)) {
                    slot->bt_entry[sh] = NULL;
                    slot->sess_state[sh] = 0u;
                }
            }
            slot->verified_addr_gen = lre_rjit_bc_addr_gen(re_bc);
            slot->verified_free_gen = cur_free_gen;
        }
        uint8_t st = slot->sess_state[shift];
        if (st == 1u)
            return slot;
        if (st == 2u)
            return allow_bt ? slot : NULL;
        if (lre_rjit_open_zero_bt_session(&slot->sess[shift], re_bc, str_buf, str_len, shift)) {
            lre_rjit_extract_sess_sticky_bm(&slot->sess[shift], &slot->sticky_bm_mode[shift],
                                            slot->start_bm[shift]);
            slot->verified_tls_id = lre_rjit_tls_id();
            slot->verified_free_gen = lre_rjit_bc_free_gen();
            slot->verified_addr_gen = lre_rjit_bc_addr_gen(re_bc);
            slot->sess_state[shift] = 1u;
            return slot;
        }
        (void)lre_rjit_bind_bt_session(re_bc, shift, &slot->bt_entry[shift],
                                       &slot->sticky_bm_mode[shift], slot->start_bm[shift],
                                       &slot->bt_zbt_flags[shift]);
        slot->verified_tls_id = lre_rjit_tls_id();
        slot->verified_free_gen = lre_rjit_bc_free_gen();
        slot->verified_addr_gen = lre_rjit_bc_addr_gen(re_bc);
        slot->sess_state[shift] = 2u;
        return allow_bt ? slot : NULL;
    }

rebuild_slot:;
    int cap_cnt = lre_get_capture_count(re_bc);
    int alloc_cnt = lre_get_alloc_count(re_bc);
    if (unlikely(cap_cnt <= 0 || cap_cnt > (int)TJIT_RE_EXEC_MAX_CAPS || alloc_cnt <= 0 ||
                 alloc_cnt > (int)TJIT_RE_EXEC_MAX_ALLOC))
        return NULL;

    LREZeroBtSession tmp_sess;
    memset(&tmp_sess, 0, sizeof(tmp_sess));
    const void *tmp_bt_entry = NULL;
    uint8_t tmp_sbm_mode = 0u, tmp_bt_zfl = 0u;
    uint64_t tmp_sbm[4] = {0, 0, 0, 0};
    uint8_t new_st;
    if (lre_rjit_open_zero_bt_session(&tmp_sess, re_bc, str_buf, str_len, shift)) {
        new_st = 1u;
        lre_rjit_extract_sess_sticky_bm(&tmp_sess, &tmp_sbm_mode, tmp_sbm);
    } else {
        new_st = 2u;
        (void)lre_rjit_bind_bt_session(re_bc, shift, &tmp_bt_entry, &tmp_sbm_mode, tmp_sbm,
                                       &tmp_bt_zfl);
    }

    /* Build groups_shape into stack locals first in case js_new_shape_with2 triggers GC flush */
    JSShape *new_gsh = NULL;
    uint8_t has_groups = 0, unique_cnt = 0;
    uint16_t g_prop_cap = 0;
    int16_t cap_map[TJIT_RE_EXEC_MAX_CAPS];
    memset(cap_map, 0, sizeof(cap_map));
    if (!tjit_build_named_groups_shape(ctx, re_bc, cap_cnt, &new_gsh, &has_groups, &unique_cnt,
                                       &g_prop_cap, cap_map))
        return NULL;

    if (!slot) {
        for (uint32_t w = 0; w < 4u && !slot; w++)
            if (!sc->slots[set_base + w].bytecode_str)
                slot = &sc->slots[set_base + w];
        if (!slot)
            slot = &sc->slots[set_base + ((sc->evict_rr++) & 3u)];
    }

    if (slot->groups_shape) {
        JSShape *old_g = slot->groups_shape;
        slot->groups_shape = NULL;
        js_free_shape(ctx->rt, old_g);
    }
    memset(slot, 0, sizeof(*slot));

    int re_flags = lre_get_flags(re_bc);
    slot->ctx = ctx;
    slot->bytecode_str = bc_str;
    slot->bc_buf = re_bc;
    slot->bc_hash = tjit_hash_re_bc_bytes(re_bc, (uint32_t)bc_str->len);
    slot->verified_tls_id = lre_rjit_tls_id();
    slot->verified_free_gen = lre_rjit_bc_free_gen();
    slot->verified_addr_gen = lre_rjit_bc_addr_gen(re_bc);
    if (new_st == 1u)
        slot->sess[shift] = tmp_sess;
    else
        slot->bt_entry[shift] = tmp_bt_entry;
    slot->sess_state[shift] = new_st;
    slot->sticky_bm_mode[shift] = tmp_sbm_mode;
    slot->bt_zbt_flags[shift] = tmp_bt_zfl;
    memcpy(slot->start_bm[shift], tmp_sbm, 32);
    slot->alloc_count = (uint8_t)alloc_cnt;
    slot->re_flags = (uint16_t)re_flags;
    slot->cap_count = (uint8_t)cap_cnt;
    slot->has_groups = has_groups;
    slot->has_indices = (re_flags & LRE_FLAG_INDICES) ? 1u : 0u;
    slot->unique_group_count = unique_cnt;
    slot->groups_prop_cap = g_prop_cap;
    slot->groups_shape = new_gsh;
    if (has_groups)
        memcpy(slot->cap_to_group_slot, cap_map, (size_t)cap_cnt * sizeof(int16_t));
    return (new_st == 1u || allow_bt) ? slot : NULL;
}

static inline uint32_t tjit_re_res_obj_prop_cap(const JSObject *obj)
{
    if (obj->turbo_obj_flags == 32u) {
        size_t off = (sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
        return ((const TJitInlinePropHdr *)((const uint8_t *)obj + off - sizeof(TJitInlinePropHdr)))
            ->property_capacity;
    }
    JSMallocBlockHeader *pb = container_of(obj->prop, JSMallocBlockHeader, user_data);
    if (unlikely(pb->u.block_idx == JS_ARENA_FREE_NIL ||
                 pb->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT))
        return 0u;
    return (arena_block_sizes[pb->block_size_idx] - (uint32_t)sizeof(JSMallocBlockHeader)) /
           (uint32_t)sizeof(JSProperty);
}

static __attribute__((noinline)) JSObject *tjit_alloc_shaped_fast_array_cold(JSContext *ctx,
                                                                             JSShape *sh,
                                                                             uint32_t need_props,
                                                                             uint32_t cap_cnt)
{
    JSRuntime *rt = ctx->rt;
    uint32_t arr_cap =
        (cap_cnt <= 4u) ? 4u : ((cap_cnt <= 8u) ? 8u : ((cap_cnt <= 16u) ? 16u : cap_cnt));
    uint32_t alloc_props = (need_props < 6u) ? 6u : need_props;
    if ((uint32_t)sh->prop_size > alloc_props)
        alloc_props = (uint32_t)sh->prop_size;

    JSObject *p = NULL;
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
    if (likely(alloc_props <= 8u)) {
        size_t inl_bytes = qjs_inline_property_offset(0) + (size_t)alloc_props * sizeof(JSProperty);
        js_trigger_gc(rt, inl_bytes + sizeof(JSValue) * arr_cap);
        p = (JSObject *)js_malloc(ctx, inl_bytes);
        if (unlikely(!p)) {
            js_free_shape(rt, sh);
            return NULL;
        }
        JSValue *vbuf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * arr_cap);
        if (unlikely(!vbuf)) {
            js_free(ctx, p);
            js_free_shape(rt, sh);
            return NULL;
        }
        p->class_id = JS_CLASS_ARRAY;
        p->extensible = true;
        p->free_mark = 0;
        p->is_exotic = 1;
        p->fast_array = 1;
        p->is_constructor = 0;
        p->is_uncatchable_error = 0;
        p->tmp_mark = 0;
        p->is_HTMLDDA = 0;
        p->is_prototype = 0;
        p->turbo_obj_flags = 0;
        p->first_weak_ref = NULL;
        p->shape = sh;
        p->prop = qjs_inline_property_initialize(p, sh, 0, inl_bytes);
        p->u.array.u.values = vbuf;
        p->u.array.u1.size = (int)arr_cap;
        p->u.array.count = 0;
        JS_REF_COUNT(p) = 1;
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        return p;
    }
#endif

    js_trigger_gc(rt,
                  sizeof(JSObject) + sizeof(JSProperty) * alloc_props + sizeof(JSValue) * arr_cap);
    p = (JSObject *)js_malloc(ctx, sizeof(JSObject));
    if (unlikely(!p)) {
        js_free_shape(rt, sh);
        return NULL;
    }
    JSProperty *pbuf = (JSProperty *)js_malloc(ctx, sizeof(JSProperty) * alloc_props);
    if (unlikely(!pbuf)) {
        js_free(ctx, p);
        js_free_shape(rt, sh);
        return NULL;
    }
    JSValue *vbuf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * arr_cap);
    if (unlikely(!vbuf)) {
        js_free(ctx, pbuf);
        js_free(ctx, p);
        js_free_shape(rt, sh);
        return NULL;
    }
    p->class_id = JS_CLASS_ARRAY;
    p->extensible = true;
    p->free_mark = 0;
    p->is_exotic = 1;
    p->fast_array = 1;
    p->is_constructor = 0;
    p->is_uncatchable_error = 0;
    p->tmp_mark = 0;
    p->is_HTMLDDA = 0;
    p->is_prototype = 0;
    p->turbo_obj_flags = 0;
    p->first_weak_ref = NULL;
    p->shape = sh;
    p->prop = pbuf;
    p->u.array.u.values = vbuf;
    p->u.array.u1.size = (int)arr_cap;
    p->u.array.count = 0;
    JS_REF_COUNT(p) = 1;
    add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    return p;
}

/* Inline LIFO pool pop for pre-shaped fast JS_CLASS_ARRAY taking ownership of `sh`. */
static inline __attribute__((always_inline)) JSObject *
tjit_alloc_shaped_fast_array_take(JSContext *ctx, TJitRuntime *jrt, JSShape *sh,
                                  uint32_t need_props, uint32_t cap_cnt)
{
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    if (likely(cap_cnt <= 16u && jrt->re_res_pool_n > 0 && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && TJIT_NO_DUMP_FREE(rt))) {
        JSObject *top = (JSObject *)jrt->re_res_pool[--jrt->re_res_pool_n];
        uint32_t top_pcap = tjit_re_res_obj_prop_cap(top);
        uint32_t req_pcap =
            (uint32_t)sh->prop_count > need_props ? (uint32_t)sh->prop_count : need_props;
        if (likely(top_pcap >= req_pcap)) {
            if (unlikely((uint32_t)top->u.array.u1.size < cap_cnt)) {
                uint32_t arr_cap = (cap_cnt <= 4u) ? 4u : ((cap_cnt <= 8u) ? 8u : 16u);
                JSValue *nv =
                    (JSValue *)js_realloc(ctx, top->u.array.u.values, sizeof(JSValue) * arr_cap);
                if (unlikely(!nv)) {
                    jrt->re_res_pool[jrt->re_res_pool_n++] = top;
                    js_free_shape(rt, sh);
                    return NULL;
                }
                top->u.array.u.values = nv;
                top->u.array.u1.size = (int)arr_cap;
            }
            top->class_id = JS_CLASS_ARRAY;
            top->extensible = true;
            top->free_mark = 0;
            top->is_exotic = 1;
            top->fast_array = 1;
            top->is_constructor = 0;
            top->is_uncatchable_error = 0;
            top->tmp_mark = 0;
            top->is_HTMLDDA = 0;
            top->is_prototype = 0;
            top->turbo_obj_flags &= 32u;
            top->first_weak_ref = NULL;
            top->u.array.count = 0;
            top->shape = sh;
            JS_REF_COUNT(top) = 1;
            add_gc_object(rt, &top->header, JS_GC_OBJ_TYPE_JS_OBJECT);
            return top;
        }
        /* Evict undersized 4-prop external array so `/d` 5-prop requests never stall LIFO top */
        js_free_rt(rt, top->u.array.u.values);
        if (!tjit_obj_inline_prop_current(top))
            js_free_rt(rt, top->prop);
        js_free_rt(rt, top);
    }
#endif
    return tjit_alloc_shaped_fast_array_cold(ctx, sh, need_props, cap_cnt);
}

static inline JSValue tjit_exec_slice_wide16_fast(JSContext *ctx, TJitRegExpExecShapeCache *sc,
                                                  JSString *str, const uint16_t *u16, int st_i,
                                                  int en_i)
{
    uint32_t clen = (uint32_t)(en_i - st_i);
    if (clen == 1u)
        return tjit_new_char_fast(ctx, u16[st_i]);

#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    const uint16_t *src = u16 + st_i;
    if (likely(clen <= 40u && jrt != NULL && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit)) {
        /* Fast O(1) boundary check + 64-bit SWAR 4-char narrowing for pure Latin-1 captures */
        if ((src[0] | src[clen - 1u]) <= 0xFFu && clen <= 31u) {
            uint8_t narrow[32];
            uint32_t k = 0;
            while (k + 4u <= clen) {
                uint64_t w64;
                memcpy(&w64, src + k, 8);
                if (unlikely((w64 & UINT64_C(0xFF00FF00FF00FF00)) != 0))
                    goto try_wide_tok;
                narrow[k] = (uint8_t)src[k];
                narrow[k + 1u] = (uint8_t)src[k + 1u];
                narrow[k + 2u] = (uint8_t)src[k + 2u];
                narrow[k + 3u] = (uint8_t)src[k + 3u];
                k += 4u;
            }
            while (k < clen) {
                uint16_t ch = src[k];
                if (unlikely(ch > 0xFFu))
                    goto try_wide_tok;
                narrow[k++] = (uint8_t)ch;
            }
            TJitSubstrEntry *sc8 = (TJitSubstrEntry *)jrt->substr_cache;
            if (unlikely(!sc8)) {
                sc8 = (TJitSubstrEntry *)calloc(2048u, sizeof(TJitSubstrEntry));
                jrt->substr_cache = sc8;
            }
            if (likely(sc8 != NULL)) {
                uint32_t h = clen * 2654435761u;
                uint16_t head2, tail2;
                memcpy(&head2, narrow, 2);
                memcpy(&tail2, narrow + clen - 2u, 2);
                h ^= ((uint32_t)head2 << 16) ^ (uint32_t)tail2;
                if (clen >= 4u) {
                    uint32_t mid4;
                    memcpy(&mid4, narrow + (clen >> 1) - 2u, 4);
                    h = (h ^ mid4) * 2246822519u;
                    if (clen >= 8u) {
                        uint32_t q1, q3;
                        memcpy(&q1, narrow + (clen >> 2), 4);
                        memcpy(&q3, narrow + clen - 4u - (clen >> 2), 4);
                        h = (h ^ q1) * 3266489917u;
                        h = (h ^ q3) * 668265263u;
                    }
                }
                h ^= h >> 15;
                TJitSubstrEntry *e = &sc8[h & 2047u];
                if (likely(e->s && e->hash == h && e->len == clen &&
                           memcmp(str8(e->s), narrow, clen) == 0)) {
                    JS_REF_COUNT(e->s)++;
                    return JS_MKPTR(JS_TAG_STRING, e->s);
                }
                JSString *ns = js_alloc_string(ctx, (int)clen, 0);
                if (unlikely(!ns))
                    return JS_EXCEPTION;
                memcpy(str8(ns), narrow, clen);
                str8(ns)[clen] = '\0';
                sc8 = (TJitSubstrEntry *)jrt->substr_cache;
                if (likely(sc8 != NULL)) {
                    e = &sc8[h & 2047u];
                    if (e->s)
                        JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, e->s));
                    JS_REF_COUNT(ns)++;
                    e->hash = h;
                    e->len = clen;
                    e->s = ns;
                }
                return JS_MKPTR(JS_TAG_STRING, ns);
            }
        }

    try_wide_tok:
        if (likely(sc != NULL)) {
            uint32_t bsz = clen * 2u;
            uint32_t h = bsz * 2654435761u;
            uint32_t head4, tail4, mid4;
            memcpy(&head4, src, 4);
            memcpy(&tail4, (const uint8_t *)src + bsz - 4u, 4);
            memcpy(&mid4, (const uint8_t *)src + ((bsz >> 1) & ~1u) - 2u, 4);
            h = (h ^ head4) * 2246822519u;
            h = (h ^ mid4) * 3266489917u;
            h = (h ^ tail4) * 668265263u;
            if (bsz >= 16u) {
                uint32_t q1, q3;
                memcpy(&q1, (const uint8_t *)src + ((bsz >> 2) & ~1u), 4);
                memcpy(&q3, (const uint8_t *)src + bsz - 4u - ((bsz >> 2) & ~1u), 4);
                h = (h ^ q1) * 2246822519u;
                h = (h ^ q3) * 3266489917u;
            }
            h ^= h >> 15;
            TJitWideTokEntry *we = &sc->wide_tok[h & TJIT_RE_WIDE_TOK_MASK];
            if (likely(we->s && we->hash == h && we->len == clen &&
                       memcmp(str16(we->s), src, bsz) == 0)) {
                JS_REF_COUNT(we->s)++;
                return JS_MKPTR(JS_TAG_STRING, we->s);
            }
            JSValue wv = js_new_string16_len(ctx, src, (int)clen);
            if (likely(JS_VALUE_GET_TAG(wv) == JS_TAG_STRING)) {
                JSString *ws = JS_VALUE_GET_STRING(wv);
                if (ws->is_wide_char) {
                    if (we->s)
                        JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, we->s));
                    JS_REF_COUNT(ws)++;
                    we->hash = h;
                    we->len = clen;
                    we->s = ws;
                }
            }
            return wv;
        }
    }
#endif
    return js_sub_string(ctx, str, st_i, en_i);
}

static inline __attribute__((always_inline)) JSValue tjit_exec_slice_capture_fast(
    JSContext *ctx, TJitRegExpExecShapeCache *sc, JSString *str, const uint8_t *str_buf, int shift,
    JSString *pattern, int cap_idx, int st_i, int en_i)
{
    int clen = en_i - st_i;
    if (unlikely(clen <= 0))
        return js_empty_string(ctx->rt);
    if (cap_idx == 0 && pattern && unlikely(pattern->len == clen) && clen > 1 && clen <= 64 &&
        clen != str->len && pattern->is_wide_char == shift &&
        memcmp(str_buf + ((size_t)st_i << shift), str8(pattern), (size_t)clen << shift) == 0) {
        JS_REF_COUNT(pattern)++;
        return JS_MKPTR(JS_TAG_STRING, pattern);
    }
    if (likely(!shift)) {
        if (clen == 1)
            return tjit_new_char_fast(ctx, (uint32_t)str_buf[st_i]);
        return tjit_new_substr8_cached(ctx, str, str_buf + st_i, st_i, en_i);
    }
    return tjit_exec_slice_wide16_fast(ctx, sc, str, (const uint16_t *)str_buf, st_i, en_i);
}

/* Core zero-backtrack Shape-cached RegExp.prototype.exec & non-global match fast path.
 * Returns: 0 = handled (*pret set), 1 = exception thrown (*pret = JS_EXCEPTION), -1 = fallback */
static __attribute__((hot)) int tjit_fast_regexp_exec_zbt(JSContext *ctx, JSValueConst rx_val,
                                                          JSValueConst str_val, int from_match,
                                                          JSValue *pret)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !tjit_exec_shape_fast_enabled() ||
                 rt->malloc_state.malloc_limit != 0 || rt->interrupt_handler != NULL))
        return -1;

    if (unlikely(JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT))
        return -1;
    int stag = JS_VALUE_GET_TAG(str_val);
    if (unlikely(stag != JS_TAG_STRING && stag != JS_TAG_STRING_ROPE))
        return -1;

    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic || !rx->u.regexp.bytecode))
        return -1;

    TJitRegExpExecShapeCache *sc = (TJitRegExpExecShapeCache *)jrt->re_exec_shape_cache;
    if (unlikely(!sc)) {
        sc = (TJitRegExpExecShapeCache *)calloc(1u, sizeof(TJitRegExpExecShapeCache));
        if (unlikely(!sc))
            return -1;
        jrt->re_exec_shape_cache = sc;
    }

    JSShape *osh = rx->shape;
    bool li_writable;
    if (likely(osh == ctx->regexp_shape || (osh == sc->clean_rx_w_shape && (osh->is_hashed & 1u) &&
                                            sc->clean_rx_epoch == rt->property_ic_epoch))) {
        li_writable = true;
    } else {
        if (unlikely(osh->prop_count != 1 || osh->deleted_prop_count != 0))
            return -1;
        JSShapeProperty *own0 = get_shape_prop(osh);
        if (unlikely(own0->atom != JS_ATOM_lastIndex ||
                     (own0->flags & JS_PROP_TMASK) != JS_PROP_NORMAL))
            return -1;
        li_writable = (own0->flags & JS_PROP_WRITABLE) != 0;
        if (li_writable && (osh->is_hashed & 1u) && rt->property_ic_epoch != 0) {
            sc->clean_rx_w_shape = osh;
            sc->clean_rx_epoch = rt->property_ic_epoch;
        }
    }

    JSString *bc_str = rx->u.regexp.bytecode;
    const uint8_t *re_bc = str8(bc_str);
    int re_flags = lre_get_flags(re_bc);
    JSValue li_val = rx->prop[0].u.value;
    int li_tag = JS_VALUE_GET_TAG(li_val);
    int last_idx = 0;

    if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) {
        if (unlikely(!li_writable || li_tag != JS_TAG_INT))
            return -1;
        int32_t raw_li = JS_VALUE_GET_INT(li_val);
        last_idx = (raw_li > 0) ? (int)raw_li : 0;
    } else if (unlikely(li_tag != JS_TAG_INT)) {
        if (unlikely(li_tag != JS_TAG_FLOAT64 && li_tag != JS_TAG_UNDEFINED &&
                     li_tag != JS_TAG_NULL && li_tag != JS_TAG_BOOL && li_tag != JS_TAG_STRING))
            return -1;
    }

    JSValue rope_s = JS_UNDEFINED;
    JSString *str;
    if (likely(stag == JS_TAG_STRING)) {
        str = JS_VALUE_GET_STRING(str_val);
    } else {
        rope_s = JS_ToString(ctx, str_val);
        if (unlikely(JS_IsException(rope_s))) {
            *pret = JS_EXCEPTION;
            return 1;
        }
        str = JS_VALUE_GET_STRING(rope_s);
    }

    int shift = str->is_wide_char;
    const uint8_t *str_buf = str8(str);
    int str_len = str->len;

    const int allow_bt = tjit_af6_exec_enabled() ? 1 : 0;
    uint32_t set_base = 0u;
    TJitRegExpExecBcSlot *slot = tjit_lookup_re_exec_bc_slot_fast(
        sc, ctx, bc_str, re_bc, lre_rjit_bc_free_gen(), shift, allow_bt, &set_base);
    if (unlikely((uintptr_t)slot <= 1u)) {
        if (slot == (TJitRegExpExecBcSlot *)(uintptr_t)1u) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return -1;
        }
        slot = tjit_get_re_exec_bc_slot_cold(ctx, sc, set_base, bc_str, re_bc, shift, str_buf,
                                             str_len, allow_bt);
        if (unlikely(!slot)) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return -1;
        }
    }

    bool need_indices = (slot->has_indices != 0u);
    if (unlikely(sc->shapes_ctx != ctx || sc->res_std_shape != ctx->regexp_result_shape ||
                 (need_indices && (!sc->res_indices_shape || !sc->indices_arr_shape)))) {
        if (unlikely(!tjit_verify_or_build_result_shapes_cold(ctx, sc, need_indices))) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return -1;
        }
        if (unlikely(slot->ctx != ctx || slot->bytecode_str != bc_str)) {
            slot = tjit_get_re_exec_bc_slot_cold(ctx, sc, set_base, bc_str, re_bc, shift, str_buf,
                                                 str_len, allow_bt);
            if (unlikely(!slot ||
                         !tjit_verify_or_build_result_shapes_cold(ctx, sc, need_indices))) {
                if (!JS_IsUndefined(rope_s))
                    JS_FreeValue(ctx, rope_s);
                return -1;
            }
        }
    }

    const bool is_zbt = (slot->sess_state[shift] == 1u);
    int kind_mask = (slot->has_groups ? 1 : 0) | (slot->has_indices ? 2 : 0) | (from_match ? 4 : 0);

    if (unlikely(last_idx > str_len)) {
        rx->prop[0].u.value = js_int32(0);
        if (!JS_IsUndefined(rope_s))
            JS_FreeValue(ctx, rope_s);
        if (is_zbt)
            lre_rjit_note_zbt_exec_shape_hit(shift, 0u, kind_mask);
        *pret = JS_NULL;
        return 0;
    }

    /* AF3: O(1) inline 256-bit start-byte reject (zero FNV hash, zero RJIT/VM entry setup!) */
    uint8_t sbm_mode = slot->sticky_bm_mode[shift];
    if (sbm_mode != 0u) {
        bool sbm_miss;
        if (likely(!shift)) {
            sbm_miss =
                (last_idx >= str_len) ||
                !((slot->start_bm[0][str_buf[last_idx] >> 6] >> (str_buf[last_idx] & 63u)) & 1ULL);
        } else {
            int eff_idx = last_idx;
            const uint16_t *u16 = (const uint16_t *)str_buf;
            if ((re_flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) && 0 < eff_idx &&
                eff_idx < str_len &&
                unlikely(u16[eff_idx] >= 0xDC00u && u16[eff_idx] <= 0xDFFFu &&
                         u16[eff_idx - 1] >= 0xD800u && u16[eff_idx - 1] <= 0xDBFFu)) {
                eff_idx--;
            }
            if (eff_idx >= str_len) {
                sbm_miss = true;
            } else {
                uint16_t ch16 = u16[eff_idx];
                sbm_miss = (ch16 < 256u) ? !((slot->start_bm[1][ch16 >> 6] >> (ch16 & 63u)) & 1ULL)
                                         : (sbm_mode == 1u);
            }
        }
        if (sbm_miss) {
            if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
                rx->prop[0].u.value = js_int32(0);
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            if (is_zbt)
                lre_rjit_note_zbt_exec_shape_hit(shift, 0u, kind_mask);
            *pret = JS_NULL;
            return 0;
        }
    }

    uint8_t *small_cap[TJIT_RE_EXEC_MAX_ALLOC];
    int rc;
    if (is_zbt) {
        rc = lre_rjit_exec_zero_bt_once(&slot->sess[shift], str_buf, str_len, small_cap, last_idx,
                                        ctx);
    } else if (likely(slot->bt_entry[shift] != NULL)) {
        rc = lre_rjit_exec_bt_cached(slot->bt_entry[shift], small_cap, str_buf, last_idx, str_len,
                                     shift, ctx);
    } else {
        rc = lre_exec(small_cap, re_bc, str_buf, last_idx, str_len, shift, ctx);
    }
    if (unlikely(rc < 0)) {
        if (!JS_IsUndefined(rope_s))
            JS_FreeValue(ctx, rope_s);
        *pret = tjit_split_throw_lre_err(ctx, rc);
        return 1;
    }
    if (rc != 1) {
        if (rc == 2 || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)))
            rx->prop[0].u.value = js_int32(0);
        if (!JS_IsUndefined(rope_s))
            JS_FreeValue(ctx, rope_s);
        if (is_zbt)
            lre_rjit_note_zbt_exec_shape_hit(shift, 0u, kind_mask);
        *pret = JS_NULL;
        return 0;
    }

    if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
        rx->prop[0].u.value = js_int32((int32_t)((small_cap[1] - str_buf) >> shift));

    int match_index = (int)((small_cap[0] - str_buf) >> shift);
    uint32_t cap_cnt = (uint32_t)slot->cap_count;
    bool all_mandatory = is_zbt ? ((slot->sess[shift].zbt_flags & 2u) != 0u)
                                : ((slot->bt_zbt_flags[shift] & 2u) != 0u);
    bool has_groups = (slot->has_groups != 0u);
    bool has_indices = need_indices;
    JSString *pattern = rx->u.regexp.pattern;
    JSValue owned_s;
    if (likely(JS_IsUndefined(rope_s))) {
        JS_REF_COUNT(str)++;
        owned_s = str_val;
    } else {
        owned_s = rope_s;
    }

    /* Fast Case A: Standard 4-slot result (no named groups, no /d indices) */
    if (likely(!has_groups && !has_indices)) {
        JSShape *res_sh = js_dup_shape(sc->res_std_shape);
        JSObject *arp = tjit_alloc_shaped_fast_array_take(ctx, jrt, res_sh, 4u, cap_cnt);
        if (unlikely(!arp)) {
            JS_FreeValue(ctx, owned_s);
            *pret = JS_EXCEPTION;
            return 1;
        }
        JSValue obj = JS_MKPTR(JS_TAG_OBJECT, arp);
        arp->prop[0].u.value = js_int32((int32_t)cap_cnt);
        arp->prop[1].u.value = js_int32(match_index);
        arp->prop[2].u.value = owned_s;
        arp->prop[3].u.value = JS_UNDEFINED;

        str_buf = str8(str);
        JSValue *vals = arp->u.array.u.values;
        if (likely(all_mandatory)) {
            for (uint32_t i = 0; i < cap_cnt; i++) {
                int st_i = (int)((small_cap[2u * i] - str_buf) >> shift);
                int en_i = (int)((small_cap[2u * i + 1u] - str_buf) >> shift);
                JSValue cv = tjit_exec_slice_capture_fast(ctx, sc, str, str_buf, shift, pattern,
                                                          (int)i, st_i, en_i);
                if (unlikely(JS_IsException(cv))) {
                    arp->u.array.count = i;
                    JS_FreeValue(ctx, obj);
                    *pret = JS_EXCEPTION;
                    return 1;
                }
                vals[i] = cv;
            }
        } else {
            for (uint32_t i = 0; i < cap_cnt; i++) {
                JSValue cv = JS_UNDEFINED;
                if (small_cap[2u * i] && small_cap[2u * i + 1u]) {
                    int st_i = (int)((small_cap[2u * i] - str_buf) >> shift);
                    int en_i = (int)((small_cap[2u * i + 1u] - str_buf) >> shift);
                    cv = tjit_exec_slice_capture_fast(ctx, sc, str, str_buf, shift, pattern, (int)i,
                                                      st_i, en_i);
                    if (unlikely(JS_IsException(cv))) {
                        arp->u.array.count = i;
                        JS_FreeValue(ctx, obj);
                        *pret = JS_EXCEPTION;
                        return 1;
                    }
                }
                vals[i] = cv;
            }
        }
        arp->u.array.count = cap_cnt;
        if (is_zbt)
            lre_rjit_note_zbt_exec_shape_hit(shift, cap_cnt, kind_mask);
        *pret = obj;
        return 0;
    }

    /* Pin local JSShape references & group-slot map BEFORE any GC-triggering allocations */
    uint16_t groups_prop_cap = slot->groups_prop_cap;
    int16_t local_gmap[TJIT_RE_EXEC_MAX_CAPS];
    if (has_groups)
        memcpy(local_gmap, slot->cap_to_group_slot, (size_t)cap_cnt * sizeof(int16_t));

    JSShape *res_sh = js_dup_shape(has_indices ? sc->res_indices_shape : sc->res_std_shape);
    JSShape *ind_sh = has_indices ? js_dup_shape(sc->indices_arr_shape) : NULL;
    JSShape *grp_sh1 = has_groups ? js_dup_shape(slot->groups_shape) : NULL;
    JSShape *grp_sh2 = (has_groups && has_indices) ? js_dup_shape(slot->groups_shape) : NULL;

    JSValue groups_val = JS_UNDEFINED;
    JSObject *groups_obj = NULL;
    if (has_groups) {
        groups_val = tjit_alloc_object_with_cap(ctx, grp_sh1, (uint32_t)groups_prop_cap);
        grp_sh1 = NULL;
        if (unlikely(JS_IsException(groups_val))) {
            if (grp_sh2)
                js_free_shape(rt, grp_sh2);
            if (ind_sh)
                js_free_shape(rt, ind_sh);
            js_free_shape(rt, res_sh);
            JS_FreeValue(ctx, owned_s);
            *pret = JS_EXCEPTION;
            return 1;
        }
        groups_obj = JS_VALUE_GET_OBJ(groups_val);
    }

    if (!has_indices) {
        JSObject *arp = tjit_alloc_shaped_fast_array_take(ctx, jrt, res_sh, 4u, cap_cnt);
        if (unlikely(!arp)) {
            JS_FreeValue(ctx, groups_val);
            JS_FreeValue(ctx, owned_s);
            *pret = JS_EXCEPTION;
            return 1;
        }
        JSValue obj = JS_MKPTR(JS_TAG_OBJECT, arp);
        arp->prop[0].u.value = js_int32((int32_t)cap_cnt);
        arp->prop[1].u.value = js_int32(match_index);
        arp->prop[2].u.value = owned_s;
        arp->prop[3].u.value = groups_val;

        str_buf = str8(str);
        JSValue *vals = arp->u.array.u.values;
        for (uint32_t i = 0; i < cap_cnt; i++) {
            JSValue cv = JS_UNDEFINED;
            if (all_mandatory || (small_cap[2u * i] && small_cap[2u * i + 1u])) {
                int st_i = (int)((small_cap[2u * i] - str_buf) >> shift);
                int en_i = (int)((small_cap[2u * i + 1u] - str_buf) >> shift);
                cv = tjit_exec_slice_capture_fast(ctx, sc, str, str_buf, shift, pattern, (int)i,
                                                  st_i, en_i);
                if (unlikely(JS_IsException(cv))) {
                    arp->u.array.count = i;
                    JS_FreeValue(ctx, obj);
                    *pret = JS_EXCEPTION;
                    return 1;
                }
                int16_t gslot = local_gmap[i];
                if (gslot >= 0) {
                    JSValue old_gv = groups_obj->prop[gslot].u.value;
                    if (unlikely(JS_VALUE_HAS_REF_COUNT(old_gv)))
                        JS_FreeValue(ctx, old_gv);
                    groups_obj->prop[gslot].u.value = JS_DupValue(ctx, cv);
                }
            }
            vals[i] = cv;
        }
        arp->u.array.count = cap_cnt;
        if (is_zbt)
            lre_rjit_note_zbt_exec_shape_hit(shift, cap_cnt, kind_mask);
        *pret = obj;
        return 0;
    }

    /* Case C: `/d` (`hasIndices`) 5-slot result + 2-slot `indices` array + pooled `[st, en]` pairs */
    JSValue ind_groups_val = JS_UNDEFINED;
    JSObject *ind_groups_obj = NULL;
    if (has_groups) {
        ind_groups_val = tjit_alloc_object_with_cap(ctx, grp_sh2, (uint32_t)groups_prop_cap);
        grp_sh2 = NULL;
        if (unlikely(JS_IsException(ind_groups_val))) {
            js_free_shape(rt, ind_sh);
            js_free_shape(rt, res_sh);
            JS_FreeValue(ctx, groups_val);
            JS_FreeValue(ctx, owned_s);
            *pret = JS_EXCEPTION;
            return 1;
        }
        ind_groups_obj = JS_VALUE_GET_OBJ(ind_groups_val);
    }

    JSObject *ind_arp = tjit_alloc_shaped_fast_array_take(ctx, jrt, ind_sh, 4u, cap_cnt);
    if (unlikely(!ind_arp)) {
        js_free_shape(rt, res_sh);
        JS_FreeValue(ctx, ind_groups_val);
        JS_FreeValue(ctx, groups_val);
        JS_FreeValue(ctx, owned_s);
        *pret = JS_EXCEPTION;
        return 1;
    }
    JSValue ind_val = JS_MKPTR(JS_TAG_OBJECT, ind_arp);
    ind_arp->prop[0].u.value = js_int32((int32_t)cap_cnt);
    ind_arp->prop[1].u.value = ind_groups_val;

    JSObject *arp = tjit_alloc_shaped_fast_array_take(ctx, jrt, res_sh, 5u, cap_cnt);
    if (unlikely(!arp)) {
        JS_FreeValue(ctx, ind_val);
        JS_FreeValue(ctx, groups_val);
        JS_FreeValue(ctx, owned_s);
        *pret = JS_EXCEPTION;
        return 1;
    }
    JSValue obj = JS_MKPTR(JS_TAG_OBJECT, arp);
    arp->prop[0].u.value = js_int32((int32_t)cap_cnt);
    arp->prop[1].u.value = js_int32(match_index);
    arp->prop[2].u.value = owned_s;
    arp->prop[3].u.value = groups_val;
    arp->prop[4].u.value = ind_val;

    str_buf = str8(str);
    JSValue *vals = arp->u.array.u.values;
    JSValue *ivals = ind_arp->u.array.u.values;
    for (uint32_t i = 0; i < cap_cnt; i++) {
        JSValue cv = JS_UNDEFINED;
        JSValue pv = JS_UNDEFINED;
        if (all_mandatory || (small_cap[2u * i] && small_cap[2u * i + 1u])) {
            int st_i = (int)((small_cap[2u * i] - str_buf) >> shift);
            int en_i = (int)((small_cap[2u * i + 1u] - str_buf) >> shift);
            cv = tjit_exec_slice_capture_fast(ctx, sc, str, str_buf, shift, pattern, (int)i, st_i,
                                              en_i);
            if (unlikely(JS_IsException(cv))) {
                arp->u.array.count = i;
                ind_arp->u.array.count = i;
                JS_FreeValue(ctx, obj);
                *pret = JS_EXCEPTION;
                return 1;
            }
            JSValue pair_els[2] = {js_int32(st_i), js_int32(en_i)};
            pv = tjit_json_alloc_arr_fast(ctx, 2u, pair_els);
            if (unlikely(JS_IsException(pv))) {
                JS_FreeValue(ctx, cv);
                arp->u.array.count = i;
                ind_arp->u.array.count = i;
                JS_FreeValue(ctx, obj);
                *pret = JS_EXCEPTION;
                return 1;
            }
            if (has_groups) {
                int16_t gslot = local_gmap[i];
                if (gslot >= 0) {
                    JSValue old_gv = groups_obj->prop[gslot].u.value;
                    if (unlikely(JS_VALUE_HAS_REF_COUNT(old_gv)))
                        JS_FreeValue(ctx, old_gv);
                    groups_obj->prop[gslot].u.value = JS_DupValue(ctx, cv);

                    JSValue old_igv = ind_groups_obj->prop[gslot].u.value;
                    if (unlikely(JS_VALUE_HAS_REF_COUNT(old_igv)))
                        JS_FreeValue(ctx, old_igv);
                    ind_groups_obj->prop[gslot].u.value = JS_DupValue(ctx, pv);
                }
            }
        }
        vals[i] = cv;
        ivals[i] = pv;
    }
    arp->u.array.count = cap_cnt;
    ind_arp->u.array.count = cap_cnt;

    if (is_zbt)
        lre_rjit_note_zbt_exec_shape_hit(shift, cap_cnt, kind_mask);
    *pret = obj;
    return 0;
}

/* Cold RegExp.prototype verification & epoch-cache refill (stored on `sc->mng_proto`, zero TLS). */
static __attribute__((noinline)) bool
tjit_regexp_match_nonglobal_guard_cold(JSContext *ctx, TJitRegExpExecShapeCache *sc,
                                       JSObject *proto, int check_sm_prop)
{
    static const struct {
        char name[12];
        uint8_t length;
        uint16_t mask;
        uint32_t hash;
    } flag_defs[8] = {
        {"hasIndices", 10, LRE_FLAG_INDICES, 0x019d5f70u},
        {"global", 6, LRE_FLAG_GLOBAL, 0x04fc0996u},
        {"ignoreCase", 10, LRE_FLAG_IGNORECASE, 0x013805fdu},
        {"multiline", 9, LRE_FLAG_MULTILINE, 0x0c342653u},
        {"dotAll", 6, LRE_FLAG_DOTALL, 0x0ee820b3u},
        {"unicode", 7, LRE_FLAG_UNICODE, 0x0fad343du},
        {"unicodeSets", 11, LRE_FLAG_UNICODE_SETS, 0x0c91f478u},
        {"sticky", 6, LRE_FLAG_STICKY, 0x0694e038u},
    };

    JSShape *psh = proto->shape;
    if (psh->deleted_prop_count != 0)
        return false;

    JSProperty *p_sm = NULL, *p_ss = NULL, *p_exec = NULL, *p_flags = NULL;
    JSShapeProperty *s_sm = find_own_property(&p_sm, proto, JS_ATOM_Symbol_match);
    tjit_re_touch_autoinit_prop(ctx, proto, &s_sm, &p_sm, JS_ATOM_Symbol_match);
    JSShapeProperty *s_ss = find_own_property(&p_ss, proto, JS_ATOM_Symbol_search);
    tjit_re_touch_autoinit_prop(ctx, proto, &s_ss, &p_ss, JS_ATOM_Symbol_search);
    JSShapeProperty *s_exec = find_own_property(&p_exec, proto, JS_ATOM_exec);
    tjit_re_touch_autoinit_prop(ctx, proto, &s_exec, &p_exec, JS_ATOM_exec);
    s_sm = find_own_property(&p_sm, proto, JS_ATOM_Symbol_match);
    s_ss = find_own_property(&p_ss, proto, JS_ATOM_Symbol_search);
    JSShapeProperty *s_flags = find_own_property(&p_flags, proto, JS_ATOM_flags);
    psh = proto->shape;

    if (check_sm_prop) {
        if (!s_sm || (s_sm->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
            !tjit_is_intrinsic_sm_fn(ctx, p_sm->u.value))
            return false;
    }
    if (!s_exec || (s_exec->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !JS_IsCFunction(ctx, p_exec->u.value, js_regexp_exec, 0) ||
        JS_VALUE_GET_OBJ(p_exec->u.value)->u.cfunc.realm != ctx)
        return false;
    if (!s_flags || (s_flags->flags & JS_PROP_TMASK) != JS_PROP_GETSET ||
        !tjit_is_intrinsic_flags_getter(ctx, p_flags->u.getset.getter))
        return false;

    JSAtom fatoms[8];
    if (!tjit_get_regexp_flag_atoms(ctx->rt, fatoms))
        return false;
    for (unsigned i = 0; i < 8u; i++) {
        JSProperty *pf = NULL;
        JSShapeProperty *sf = find_own_property(&pf, proto, fatoms[i]);
        JSObject *go =
            (sf && (sf->flags & JS_PROP_TMASK) == JS_PROP_GETSET) ? pf->u.getset.getter : NULL;
        if (!go || go->class_id != JS_CLASS_C_FUNCTION ||
            go->u.cfunc.cproto != JS_CFUNC_getter_magic || go->u.cfunc.realm != ctx ||
            go->u.cfunc.c_function.getter_magic != js_regexp_get_flag ||
            go->u.cfunc.magic != flag_defs[i].mask)
            return false;
    }

    uint64_t epoch = ctx->rt->property_ic_epoch;
    psh = proto->shape;
    if (epoch != 0 && !psh->deleted_prop_count && s_sm &&
        (s_sm->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
        tjit_is_intrinsic_sm_fn(ctx, p_sm->u.value)) {
        TJitRegExpMatchGlobalProtoCache *c = &sc->mng_proto;
        proto->is_prototype = true;
        c->ctx = ctx;
        c->epoch = epoch;
        c->proto = proto;
        c->proto_shape = psh;
        c->proto_prop_count = (uint32_t)psh->prop_count;
        c->sm_slot = (uint32_t)(p_sm - proto->prop);
        c->exec_slot = (uint32_t)(p_exec - proto->prop);
        c->sm_obj = JS_VALUE_GET_OBJ(p_sm->u.value);
        c->exec_obj = JS_VALUE_GET_OBJ(p_exec->u.value);
        if (s_ss && (s_ss->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
            JS_IsCFunction(ctx, p_ss->u.value, js_regexp_Symbol_search, 0) &&
            JS_VALUE_GET_OBJ(p_ss->u.value)->u.cfunc.realm == ctx) {
            sc->ss_slot = (uint32_t)(p_ss - proto->prop);
            sc->ss_obj = JS_VALUE_GET_OBJ(p_ss->u.value);
        } else {
            sc->ss_slot = 0;
            sc->ss_obj = NULL;
        }
        JSProperty *p_sr = NULL, *p_sp = NULL, *p_ct = NULL, *p_cp = NULL, *p_cs = NULL;
        JSShapeProperty *s_sr = find_own_property(&p_sr, proto, JS_ATOM_Symbol_replace);
        tjit_re_touch_autoinit_prop(ctx, proto, &s_sr, &p_sr, JS_ATOM_Symbol_replace);
        JSShapeProperty *s_sp = find_own_property(&p_sp, proto, JS_ATOM_Symbol_split);
        tjit_re_touch_autoinit_prop(ctx, proto, &s_sp, &p_sp, JS_ATOM_Symbol_split);
        s_sr = find_own_property(&p_sr, proto, JS_ATOM_Symbol_replace);
        s_sp = find_own_property(&p_sp, proto, JS_ATOM_Symbol_split);
        JSProperty *p_src = NULL;
        JSShapeProperty *s_src = find_own_property(&p_src, proto, JS_ATOM_source);
        JSShapeProperty *s_ct = find_own_property(&p_ct, proto, JS_ATOM_constructor);
        c->proto_shape = proto->shape;
        c->proto_prop_count = (uint32_t)proto->shape->prop_count;
        JSObject *sro =
            (s_sr && (s_sr->flags & JS_PROP_TMASK) == JS_PROP_NORMAL && JS_IsObject(p_sr->u.value))
                ? JS_VALUE_GET_OBJ(p_sr->u.value)
                : NULL;
        JSObject *spo =
            (s_sp && (s_sp->flags & JS_PROP_TMASK) == JS_PROP_NORMAL && JS_IsObject(p_sp->u.value))
                ? JS_VALUE_GET_OBJ(p_sp->u.value)
                : NULL;
        JSObject *srcg = (s_src && (s_src->flags & JS_PROP_TMASK) == JS_PROP_GETSET)
                             ? p_src->u.getset.getter
                             : NULL;
        c->rep_ok = (sro && sro->class_id == JS_CLASS_C_FUNCTION && sro->u.cfunc.realm == ctx &&
                     (sro->u.cfunc.c_function.generic == TJIT_CFUNC_REGEXP_REPLACE ||
                      sro->u.cfunc.c_function.generic == js_regexp_Symbol_replace));
        c->sr_obj = c->rep_ok ? sro : NULL;
        c->sr_slot = c->rep_ok ? (uint32_t)(p_sr - proto->prop) : 0u;
        c->spl_ok = 0u;
        c->sp_obj = NULL;
        c->sp_slot = 0u;
        c->ctor_obj = NULL;
        c->ctor_slot = 0u;
        c->ctor_shape = NULL;
        if (spo && spo->class_id == JS_CLASS_C_FUNCTION && spo->u.cfunc.realm == ctx &&
            (spo->u.cfunc.c_function.generic == TJIT_CFUNC_REGEXP_SPLIT ||
             spo->u.cfunc.c_function.generic == js_regexp_Symbol_split) &&
            srcg && srcg->class_id == JS_CLASS_C_FUNCTION &&
            srcg->u.cfunc.cproto == JS_CFUNC_getter &&
            srcg->u.cfunc.c_function.getter == js_regexp_get_source && srcg->u.cfunc.realm == ctx &&
            s_ct && (s_ct->flags & JS_PROP_TMASK) == JS_PROP_NORMAL && JS_IsObject(p_ct->u.value) &&
            JS_IsObject(ctx->regexp_ctor) &&
            JS_VALUE_GET_OBJ(p_ct->u.value) == JS_VALUE_GET_OBJ(ctx->regexp_ctor)) {
            JSObject *rco = JS_VALUE_GET_OBJ(ctx->regexp_ctor);
            JSShapeProperty *s_cp = (!rco->is_exotic && !rco->shape->deleted_prop_count)
                                        ? find_own_property(&p_cp, rco, JS_ATOM_prototype)
                                        : NULL;
            JSShapeProperty *s_cs =
                s_cp ? find_own_property(&p_cs, rco, JS_ATOM_Symbol_species) : NULL;
            JSObject *gs = (s_cs && (s_cs->flags & JS_PROP_TMASK) == JS_PROP_GETSET)
                               ? p_cs->u.getset.getter
                               : NULL;
            if (s_cp && (s_cp->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                JS_IsObject(p_cp->u.value) && JS_VALUE_GET_OBJ(p_cp->u.value) == proto && gs &&
                gs->class_id == JS_CLASS_C_FUNCTION && gs->u.cfunc.cproto == JS_CFUNC_getter &&
                gs->u.cfunc.c_function.getter == js_get_this && gs->u.cfunc.realm == ctx) {
                rco->is_prototype = true;
                c->ctor_shape = rco->shape;
                c->sp_obj = spo;
                c->sp_slot = (uint32_t)(p_sp - proto->prop);
                c->ctor_obj = rco;
                c->ctor_slot = (uint32_t)(p_ct - proto->prop);
                c->spl_ok = 1u;
            }
        }
        c->epoch = ctx->rt->property_ic_epoch;
    }

    return true;
}

static __attribute__((hot)) JSValue tjit_fast_regexp_match_nonglobal(JSContext *ctx,
                                                                     JSValueConst str_val,
                                                                     JSValueConst rx_val,
                                                                     int check_sm_prop, int *p_ok)
{
    *p_ok = 0;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !tjit_exec_shape_fast_enabled()))
        return JS_UNDEFINED;

    int stag = JS_VALUE_GET_TAG(str_val);
    if (unlikely((stag != JS_TAG_STRING && stag != JS_TAG_STRING_ROPE) ||
                 JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP])))
        return JS_UNDEFINED;

    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic || rx->shape->proto != proto ||
                 !rx->u.regexp.bytecode || proto->is_exotic))
        return JS_UNDEFINED;

    if (lre_get_flags(str8(rx->u.regexp.bytecode)) & LRE_FLAG_GLOBAL)
        return JS_UNDEFINED;

    TJitRegExpExecShapeCache *sc = (TJitRegExpExecShapeCache *)jrt->re_exec_shape_cache;
    if (unlikely(!sc)) {
        sc = (TJitRegExpExecShapeCache *)calloc(1u, sizeof(TJitRegExpExecShapeCache));
        if (unlikely(!sc))
            return JS_UNDEFINED;
        jrt->re_exec_shape_cache = sc;
    }

    uint64_t epoch = rt->property_ic_epoch;
    JSShape *psh = proto->shape;
    TJitRegExpMatchGlobalProtoCache *c = &sc->mng_proto;
    if (unlikely(!(epoch != 0 && proto->is_prototype && !psh->deleted_prop_count && c->ctx == ctx &&
                   c->epoch == epoch && c->proto == proto && c->proto_shape == psh &&
                   c->proto_prop_count == (uint32_t)psh->prop_count &&
                   JS_VALUE_GET_TAG(proto->prop[c->exec_slot].u.value) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_OBJ(proto->prop[c->exec_slot].u.value) == c->exec_obj &&
                   (!check_sm_prop ||
                    (JS_VALUE_GET_TAG(proto->prop[c->sm_slot].u.value) == JS_TAG_OBJECT &&
                     JS_VALUE_GET_OBJ(proto->prop[c->sm_slot].u.value) == c->sm_obj))))) {
        if (!tjit_regexp_match_nonglobal_guard_cold(ctx, sc, proto, check_sm_prop))
            return JS_UNDEFINED;
    }

    JSValue res = JS_UNDEFINED;
    int xrc = tjit_fast_regexp_exec_zbt(ctx, rx_val, str_val, 1, &res);
    if (xrc < 0)
        return JS_UNDEFINED;
    *p_ok = 1;
    return (xrc == 0) ? res : JS_EXCEPTION;
}

static inline bool tjit_re_proto_exec_intact_fast(JSContext *ctx, TJitRegExpExecShapeCache *sc,
                                                  JSObject *proto)
{
    uint64_t epoch = ctx->rt->property_ic_epoch;
    JSShape *psh = proto->shape;
    TJitRegExpMatchGlobalProtoCache *c = &sc->mng_proto;
    if (likely(epoch != 0 && proto->is_prototype && !psh->deleted_prop_count && c->ctx == ctx &&
               c->epoch == epoch && c->proto == proto && c->proto_shape == psh &&
               c->proto_prop_count == (uint32_t)psh->prop_count &&
               JS_VALUE_GET_TAG(proto->prop[c->exec_slot].u.value) == JS_TAG_OBJECT &&
               JS_VALUE_GET_OBJ(proto->prop[c->exec_slot].u.value) == c->exec_obj))
        return true;
    return tjit_regexp_match_nonglobal_guard_cold(ctx, sc, proto, 0);
}

static inline bool tjit_re_proto_search_intact_fast(JSContext *ctx, TJitRegExpExecShapeCache *sc,
                                                    JSObject *proto, int check_ss_prop)
{
    uint64_t epoch = ctx->rt->property_ic_epoch;
    JSShape *psh = proto->shape;
    TJitRegExpMatchGlobalProtoCache *c = &sc->mng_proto;
    if (likely(epoch != 0 && proto->is_prototype && !psh->deleted_prop_count && c->ctx == ctx &&
               c->epoch == epoch && c->proto == proto && c->proto_shape == psh &&
               c->proto_prop_count == (uint32_t)psh->prop_count &&
               JS_VALUE_GET_TAG(proto->prop[c->exec_slot].u.value) == JS_TAG_OBJECT &&
               JS_VALUE_GET_OBJ(proto->prop[c->exec_slot].u.value) == c->exec_obj &&
               (!check_ss_prop ||
                (sc->ss_obj != NULL &&
                 JS_VALUE_GET_TAG(proto->prop[sc->ss_slot].u.value) == JS_TAG_OBJECT &&
                 JS_VALUE_GET_OBJ(proto->prop[sc->ss_slot].u.value) == sc->ss_obj))))
        return true;
    if (!tjit_regexp_match_nonglobal_guard_cold(ctx, sc, proto, 0))
        return false;
    if (!check_ss_prop)
        return true;
    JSProperty *p_ss = NULL;
    JSShapeProperty *s_ss = find_own_property(&p_ss, proto, JS_ATOM_Symbol_search);
    return s_ss && (s_ss->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
           JS_IsCFunction(ctx, p_ss->u.value, js_regexp_Symbol_search, 0) &&
           JS_VALUE_GET_OBJ(p_ss->u.value)->u.cfunc.realm == ctx;
}

/* Zero-Alloc Scalar RegExp.prototype.test & Boolean-Context exec() Fusion Fast Path.
 * Returns: 0 = handled (*pret = JS_TRUE/JS_FALSE), 1 = exception, -1 = fallback */
static __attribute__((hot)) int tjit_fast_regexp_test_zbt(JSContext *ctx, JSValueConst rx_val,
                                                          JSValueConst str_val,
                                                          int from_bool_fusion, JSValue *pret)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !tjit_test_search_fast_enabled() ||
                 rt->interrupt_handler != NULL))
        return -1;

    if (unlikely(JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP])))
        return -1;
    int stag = JS_VALUE_GET_TAG(str_val);
    if (unlikely(stag != JS_TAG_STRING && stag != JS_TAG_STRING_ROPE))
        return -1;

    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic || rx->shape->proto != proto ||
                 !rx->u.regexp.bytecode || proto->is_exotic))
        return -1;

    TJitRegExpExecShapeCache *sc = (TJitRegExpExecShapeCache *)jrt->re_exec_shape_cache;
    if (unlikely(!sc)) {
        sc = (TJitRegExpExecShapeCache *)calloc(1u, sizeof(TJitRegExpExecShapeCache));
        if (unlikely(!sc))
            return -1;
        jrt->re_exec_shape_cache = sc;
    }

    if (!from_bool_fusion) {
        /* For rx.test(s), ES 22.2.6.15 calls Get(rx, "exec"); verify prototype exec intact */
        if (unlikely(!tjit_re_proto_exec_intact_fast(ctx, sc, proto)))
            return -1;
    }

    JSShape *osh = rx->shape;
    bool li_writable;
    if (likely(osh == ctx->regexp_shape || (osh == sc->clean_rx_w_shape && (osh->is_hashed & 1u) &&
                                            sc->clean_rx_epoch == rt->property_ic_epoch))) {
        li_writable = true;
    } else {
        if (unlikely(osh->prop_count != 1 || osh->deleted_prop_count != 0))
            return -1;
        JSShapeProperty *own0 = get_shape_prop(osh);
        if (unlikely(own0->atom != JS_ATOM_lastIndex ||
                     (own0->flags & JS_PROP_TMASK) != JS_PROP_NORMAL))
            return -1;
        li_writable = (own0->flags & JS_PROP_WRITABLE) != 0;
        if (li_writable && (osh->is_hashed & 1u) && rt->property_ic_epoch != 0) {
            sc->clean_rx_w_shape = osh;
            sc->clean_rx_epoch = rt->property_ic_epoch;
        }
    }

    JSString *bc_str = rx->u.regexp.bytecode;
    const uint8_t *re_bc = str8(bc_str);
    int re_flags = lre_get_flags(re_bc);
    JSValue li_val = rx->prop[0].u.value;
    int li_tag = JS_VALUE_GET_TAG(li_val);
    int last_idx = 0;

    if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) {
        if (unlikely(!li_writable || li_tag != JS_TAG_INT))
            return -1;
        int32_t raw_li = JS_VALUE_GET_INT(li_val);
        last_idx = (raw_li > 0) ? (int)raw_li : 0;
    } else if (unlikely(li_tag != JS_TAG_INT)) {
        if (unlikely(li_tag != JS_TAG_FLOAT64 && li_tag != JS_TAG_UNDEFINED &&
                     li_tag != JS_TAG_NULL && li_tag != JS_TAG_BOOL && li_tag != JS_TAG_STRING))
            return -1;
    }

    JSValue rope_s = JS_UNDEFINED;
    JSString *str;
    if (likely(stag == JS_TAG_STRING)) {
        str = JS_VALUE_GET_STRING(str_val);
    } else {
        rope_s = JS_ToString(ctx, str_val);
        if (unlikely(JS_IsException(rope_s))) {
            *pret = JS_EXCEPTION;
            return 1;
        }
        str = JS_VALUE_GET_STRING(rope_s);
    }

    int shift = str->is_wide_char;
    const uint8_t *str_buf = str8(str);
    int str_len = str->len;

    const int allow_bt = tjit_af6_exec_enabled() ? 1 : 0;
    uint32_t set_base = 0u;
    TJitRegExpExecBcSlot *slot = tjit_lookup_re_exec_bc_slot_fast(
        sc, ctx, bc_str, re_bc, lre_rjit_bc_free_gen(), shift, allow_bt, &set_base);
    if (unlikely((uintptr_t)slot <= 1u)) {
        if (slot == (TJitRegExpExecBcSlot *)(uintptr_t)1u) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return -1;
        }
        slot = tjit_get_re_exec_bc_slot_cold(ctx, sc, set_base, bc_str, re_bc, shift, str_buf,
                                             str_len, allow_bt);
        if (unlikely(!slot)) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return -1;
        }
    }

    const bool is_zbt = (slot->sess_state[shift] == 1u);
    int hit_kind = (from_bool_fusion == 1) ? 2 : 0;
    if (unlikely(last_idx > str_len)) {
        rx->prop[0].u.value = js_int32(0);
        if (!JS_IsUndefined(rope_s))
            JS_FreeValue(ctx, rope_s);
        if (is_zbt)
            lre_rjit_note_zbt_test_search_hit(shift, hit_kind);
        *pret = JS_FALSE;
        return 0;
    }

    uint8_t sbm_mode = slot->sticky_bm_mode[shift];
    if (sbm_mode != 0u) {
        bool sbm_miss;
        if (likely(!shift)) {
            sbm_miss =
                (last_idx >= str_len) ||
                !((slot->start_bm[0][str_buf[last_idx] >> 6] >> (str_buf[last_idx] & 63u)) & 1ULL);
        } else {
            int eff_idx = last_idx;
            const uint16_t *u16 = (const uint16_t *)str_buf;
            if ((re_flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) && 0 < eff_idx &&
                eff_idx < str_len &&
                unlikely(u16[eff_idx] >= 0xDC00u && u16[eff_idx] <= 0xDFFFu &&
                         u16[eff_idx - 1] >= 0xD800u && u16[eff_idx - 1] <= 0xDBFFu)) {
                eff_idx--;
            }
            if (eff_idx >= str_len) {
                sbm_miss = true;
            } else {
                uint16_t ch16 = u16[eff_idx];
                sbm_miss = (ch16 < 256u) ? !((slot->start_bm[1][ch16 >> 6] >> (ch16 & 63u)) & 1ULL)
                                         : (sbm_mode == 1u);
            }
        }
        if (sbm_miss) {
            if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
                rx->prop[0].u.value = js_int32(0);
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            if (is_zbt)
                lre_rjit_note_zbt_test_search_hit(shift, hit_kind);
            *pret = JS_FALSE;
            return 0;
        }
    }

    int m_start = 0, m_end = 0, rc;
    if (is_zbt) {
        rc = lre_rjit_exec_zero_bt_scalar(&slot->sess[shift], str_buf, str_len, last_idx, &m_start,
                                          &m_end, ctx);
    } else {
        uint8_t *small_cap[TJIT_RE_EXEC_MAX_ALLOC];
        if (likely(slot->bt_entry[shift] != NULL)) {
            rc = lre_rjit_exec_bt_cached(slot->bt_entry[shift], small_cap, str_buf, last_idx,
                                         str_len, shift, ctx);
        } else {
            rc = lre_exec(small_cap, re_bc, str_buf, last_idx, str_len, shift, ctx);
        }
        if (rc == 1)
            m_end = (int)((small_cap[1] - str_buf) >> shift);
    }
    if (!JS_IsUndefined(rope_s))
        JS_FreeValue(ctx, rope_s);
    if (unlikely(rc < 0)) {
        *pret = tjit_split_throw_lre_err(ctx, rc);
        return 1;
    }
    if (rc == 1) {
        if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
            rx->prop[0].u.value = js_int32(m_end);
        if (is_zbt)
            lre_rjit_note_zbt_test_search_hit(shift, hit_kind);
        *pret = JS_TRUE;
        return 0;
    }
    if (rc == 2 || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)))
        rx->prop[0].u.value = js_int32(0);
    if (is_zbt)
        lre_rjit_note_zbt_test_search_hit(shift, hit_kind);
    *pret = JS_FALSE;
    return 0;
}

/* Zero-Alloc Scalar String.prototype.search & RegExp.prototype[Symbol.search] Fast Path. */
static __attribute__((hot)) JSValue tjit_fast_regexp_search(JSContext *ctx, JSValueConst str_val,
                                                            JSValueConst rx_val, int check_ss_prop,
                                                            int *p_ok)
{
    *p_ok = 0;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !tjit_test_search_fast_enabled() ||
                 rt->interrupt_handler != NULL))
        return JS_UNDEFINED;

    int stag = JS_VALUE_GET_TAG(str_val);
    if (unlikely((stag != JS_TAG_STRING && stag != JS_TAG_STRING_ROPE) ||
                 JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP])))
        return JS_UNDEFINED;

    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic || rx->shape->proto != proto ||
                 !rx->u.regexp.bytecode || proto->is_exotic))
        return JS_UNDEFINED;

    TJitRegExpExecShapeCache *sc = (TJitRegExpExecShapeCache *)jrt->re_exec_shape_cache;
    if (unlikely(!sc)) {
        sc = (TJitRegExpExecShapeCache *)calloc(1u, sizeof(TJitRegExpExecShapeCache));
        if (unlikely(!sc))
            return JS_UNDEFINED;
        jrt->re_exec_shape_cache = sc;
    }

    if (unlikely(!tjit_re_proto_search_intact_fast(ctx, sc, proto, check_ss_prop)))
        return JS_UNDEFINED;

    JSShape *osh = rx->shape;
    bool li_writable;
    if (likely(osh == ctx->regexp_shape || (osh == sc->clean_rx_w_shape && (osh->is_hashed & 1u) &&
                                            sc->clean_rx_epoch == rt->property_ic_epoch))) {
        li_writable = true;
    } else {
        if (unlikely(osh->prop_count != 1 || osh->deleted_prop_count != 0))
            return JS_UNDEFINED;
        JSShapeProperty *own0 = get_shape_prop(osh);
        if (unlikely(own0->atom != JS_ATOM_lastIndex ||
                     (own0->flags & JS_PROP_TMASK) != JS_PROP_NORMAL))
            return JS_UNDEFINED;
        li_writable = (own0->flags & JS_PROP_WRITABLE) != 0;
        if (li_writable && (osh->is_hashed & 1u) && rt->property_ic_epoch != 0) {
            sc->clean_rx_w_shape = osh;
            sc->clean_rx_epoch = rt->property_ic_epoch;
        }
    }

    JSString *bc_str = rx->u.regexp.bytecode;
    const uint8_t *re_bc = str8(bc_str);
    int re_flags = lre_get_flags(re_bc);
    JSValue li_val = rx->prop[0].u.value;
    int li_tag = JS_VALUE_GET_TAG(li_val);

    if (unlikely(!li_writable)) {
        bool is_pos_zero = false;
        if (li_tag == JS_TAG_INT) {
            is_pos_zero = (JS_VALUE_GET_INT(li_val) == 0);
        } else if (li_tag == JS_TAG_FLOAT64) {
            double d = JS_VALUE_GET_FLOAT64(li_val);
            uint64_t bits;
            memcpy(&bits, &d, sizeof(bits));
            is_pos_zero = (bits == 0ULL);
        }
        if (!is_pos_zero || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)))
            return JS_UNDEFINED;
    }

    JSValue rope_s = JS_UNDEFINED;
    JSString *str;
    if (likely(stag == JS_TAG_STRING)) {
        str = JS_VALUE_GET_STRING(str_val);
    } else {
        rope_s = JS_ToString(ctx, str_val);
        if (unlikely(JS_IsException(rope_s))) {
            *p_ok = 1;
            return JS_EXCEPTION;
        }
        str = JS_VALUE_GET_STRING(rope_s);
    }

    int shift = str->is_wide_char;
    const uint8_t *str_buf = str8(str);
    int str_len = str->len;

    uint32_t set_base = 0u;
    TJitRegExpExecBcSlot *slot = tjit_lookup_re_exec_bc_slot_fast(
        sc, ctx, bc_str, re_bc, lre_rjit_bc_free_gen(), shift, 0, &set_base);
    if (unlikely((uintptr_t)slot <= 1u)) {
        if (slot == (TJitRegExpExecBcSlot *)(uintptr_t)1u) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return JS_UNDEFINED;
        }
        slot = tjit_get_re_exec_bc_slot_cold(ctx, sc, set_base, bc_str, re_bc, shift, str_buf,
                                             str_len, 0);
        if (unlikely(!slot)) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return JS_UNDEFINED;
        }
    }

    int m_start = 0, m_end = 0;
    int rc = lre_rjit_exec_zero_bt_scalar(&slot->sess[shift], str_buf, str_len, 0, &m_start, &m_end,
                                          ctx);
    if (!JS_IsUndefined(rope_s))
        JS_FreeValue(ctx, rope_s);
    if (unlikely(rc < 0)) {
        *p_ok = 1;
        return tjit_split_throw_lre_err(ctx, rc);
    }
    lre_rjit_note_zbt_test_search_hit(shift, 1);
    *p_ok = 1;
    return js_int32((rc == 1) ? m_start : -1);
}

/* Boolean-Context `if (s.match(rx))` / `if (!s.match(rx))` Zero-Alloc Fusion (Non-Global & Global /g). */
static __attribute__((hot)) JSValue tjit_fast_regexp_match_bool_zbt(JSContext *ctx,
                                                                    JSValueConst str_val,
                                                                    JSValueConst rx_val,
                                                                    int check_sm_prop, int *p_ok)
{
    *p_ok = 0;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !tjit_test_search_fast_enabled() ||
                 rt->interrupt_handler != NULL))
        return JS_UNDEFINED;

    int stag = JS_VALUE_GET_TAG(str_val);
    if (unlikely((stag != JS_TAG_STRING && stag != JS_TAG_STRING_ROPE) ||
                 JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP])))
        return JS_UNDEFINED;

    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic || rx->shape->proto != proto ||
                 !rx->u.regexp.bytecode || proto->is_exotic))
        return JS_UNDEFINED;

    TJitRegExpExecShapeCache *sc = (TJitRegExpExecShapeCache *)jrt->re_exec_shape_cache;
    if (unlikely(!sc)) {
        sc = (TJitRegExpExecShapeCache *)calloc(1u, sizeof(TJitRegExpExecShapeCache));
        if (unlikely(!sc))
            return JS_UNDEFINED;
        jrt->re_exec_shape_cache = sc;
    }

    uint64_t epoch = rt->property_ic_epoch;
    JSShape *psh = proto->shape;
    TJitRegExpMatchGlobalProtoCache *c = &sc->mng_proto;
    if (unlikely(!(epoch != 0 && proto->is_prototype && !psh->deleted_prop_count && c->ctx == ctx &&
                   c->epoch == epoch && c->proto == proto && c->proto_shape == psh &&
                   c->proto_prop_count == (uint32_t)psh->prop_count &&
                   JS_VALUE_GET_TAG(proto->prop[c->exec_slot].u.value) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_OBJ(proto->prop[c->exec_slot].u.value) == c->exec_obj &&
                   (!check_sm_prop ||
                    (JS_VALUE_GET_TAG(proto->prop[c->sm_slot].u.value) == JS_TAG_OBJECT &&
                     JS_VALUE_GET_OBJ(proto->prop[c->sm_slot].u.value) == c->sm_obj))))) {
        if (!tjit_regexp_match_nonglobal_guard_cold(ctx, sc, proto, check_sm_prop))
            return JS_UNDEFINED;
    }

    JSString *bc_str = rx->u.regexp.bytecode;
    const uint8_t *re_bc = str8(bc_str);
    int re_flags = lre_get_flags(re_bc);
    if (!(re_flags & LRE_FLAG_GLOBAL)) {
        JSValue bres = JS_UNDEFINED;
        int trc = tjit_fast_regexp_test_zbt(ctx, rx_val, str_val, 1, &bres);
        if (trc < 0)
            return JS_UNDEFINED;
        *p_ok = 1;
        return (trc == 0) ? bres : JS_EXCEPTION;
    }

    /* Global /g match in boolean context: verify writable lastIndex, reset lastIndex = 0,
     * and test first match at cindex = 0 without scanning remaining matches or allocating JSArray! */
    JSShape *osh = rx->shape;
    bool li_writable;
    if (likely(osh == ctx->regexp_shape || (osh == sc->clean_rx_w_shape && (osh->is_hashed & 1u) &&
                                            sc->clean_rx_epoch == rt->property_ic_epoch))) {
        li_writable = true;
    } else {
        if (unlikely(osh->prop_count != 1 || osh->deleted_prop_count != 0))
            return JS_UNDEFINED;
        JSShapeProperty *own0 = get_shape_prop(osh);
        if (unlikely(own0->atom != JS_ATOM_lastIndex ||
                     (own0->flags & JS_PROP_TMASK) != JS_PROP_NORMAL))
            return JS_UNDEFINED;
        li_writable = (own0->flags & JS_PROP_WRITABLE) != 0;
    }
    if (unlikely(!li_writable))
        return JS_UNDEFINED;

    JSValue rope_s = JS_UNDEFINED;
    JSString *str;
    if (likely(stag == JS_TAG_STRING)) {
        str = JS_VALUE_GET_STRING(str_val);
    } else {
        rope_s = JS_ToString(ctx, str_val);
        if (unlikely(JS_IsException(rope_s))) {
            *p_ok = 1;
            return JS_EXCEPTION;
        }
        str = JS_VALUE_GET_STRING(rope_s);
    }

    int shift = str->is_wide_char;
    const uint8_t *str_buf = str8(str);
    int str_len = str->len;

    uint32_t set_base = 0u;
    TJitRegExpExecBcSlot *slot = tjit_lookup_re_exec_bc_slot_fast(
        sc, ctx, bc_str, re_bc, lre_rjit_bc_free_gen(), shift, 0, &set_base);
    if (unlikely((uintptr_t)slot <= 1u)) {
        if (slot == (TJitRegExpExecBcSlot *)(uintptr_t)1u) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return JS_UNDEFINED;
        }
        slot = tjit_get_re_exec_bc_slot_cold(ctx, sc, set_base, bc_str, re_bc, shift, str_buf,
                                             str_len, 0);
        if (unlikely(!slot)) {
            if (!JS_IsUndefined(rope_s))
                JS_FreeValue(ctx, rope_s);
            return JS_UNDEFINED;
        }
    }

    JSValue old_li = rx->prop[0].u.value;
    rx->prop[0].u.value = js_int32(0);
    if (unlikely(JS_VALUE_HAS_REF_COUNT(old_li)))
        JS_FreeValue(ctx, old_li);

    int m_start = 0, m_end = 0;
    int rc = lre_rjit_exec_zero_bt_scalar(&slot->sess[shift], str_buf, str_len, 0, &m_start, &m_end,
                                          ctx);
    if (!JS_IsUndefined(rope_s))
        JS_FreeValue(ctx, rope_s);
    if (unlikely(rc < 0)) {
        *p_ok = 1;
        return tjit_split_throw_lre_err(ctx, rc);
    }
    lre_rjit_note_zbt_test_search_hit(shift, 2);
    *p_ok = 1;
    return (rc == 1) ? JS_TRUE : JS_FALSE;
}

/* U64-lean R2 & R3: Compact generic 8-bit RJIT bridge for plain-literal replace & 0-cap split */
static inline int tjit_re_toggle_on(int which)
{
    static uint8_t st[2];
    uint8_t v = __atomic_load_n(&st[which], __ATOMIC_RELAXED);
    if (unlikely(!v)) {
        v = getenv(which ? "QJS_DISABLE_REGEXP_SPLIT" : "QJS_DISABLE_REGEXP_REPLACE_EMPTY") ? 2u
                                                                                            : 1u;
        __atomic_store_n(&st[which], v, __ATOMIC_RELAXED);
    }
    return v == 1u;
}

static inline TJitRegExpExecBcSlot *tjit_re_prepare_slot_shift(JSContext *ctx, JSValueConst rx_val,
                                                               const uint8_t *sbuf, int slen,
                                                               int shift, int need_li_int,
                                                               int check_kind, JSObject **out_rx,
                                                               int *out_flags)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !tjit_exec_shape_fast_enabled() ||
                 rt->malloc_state.malloc_limit != 0 || rt->interrupt_handler != NULL ||
                 JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP])))
        return NULL;
    JSObject *rx = JS_VALUE_GET_OBJ(rx_val),
             *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic || rx->shape->proto != proto ||
                 !rx->u.regexp.bytecode || proto->is_exotic))
        return NULL;
    TJitRegExpExecShapeCache *sc = (TJitRegExpExecShapeCache *)jrt->re_exec_shape_cache;
    if (unlikely(!sc && !(sc = (TJitRegExpExecShapeCache *)calloc(1u, sizeof(*sc)))))
        return NULL;
    jrt->re_exec_shape_cache = sc;
    JSShape *osh = rx->shape;
    if (unlikely(osh != ctx->regexp_shape &&
                 !(osh == sc->clean_rx_w_shape && (osh->is_hashed & 1u) &&
                   sc->clean_rx_epoch == rt->property_ic_epoch))) {
        JSShapeProperty *p0 =
            (osh->prop_count == 1 && !osh->deleted_prop_count) ? get_shape_prop(osh) : NULL;
        if (!p0 || p0->atom != JS_ATOM_lastIndex || (p0->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
            (need_li_int && !(p0->flags & JS_PROP_WRITABLE)))
            return NULL;
        if ((p0->flags & JS_PROP_WRITABLE) && (osh->is_hashed & 1u) && rt->property_ic_epoch != 0) {
            sc->clean_rx_w_shape = osh;
            sc->clean_rx_epoch = rt->property_ic_epoch;
        }
    }
    if ((need_li_int && unlikely(JS_VALUE_GET_TAG(rx->prop[0].u.value) != JS_TAG_INT)) ||
        unlikely(!tjit_re_proto_exec_intact_fast(ctx, sc, proto)))
        return NULL;
    TJitRegExpMatchGlobalProtoCache *c = &sc->mng_proto;
    if (unlikely(
            c->epoch != rt->property_ic_epoch ||
            ((check_kind & 1) &&
             (!c->rep_ok || JS_VALUE_GET_TAG(proto->prop[c->sr_slot].u.value) != JS_TAG_OBJECT ||
              JS_VALUE_GET_OBJ(proto->prop[c->sr_slot].u.value) != c->sr_obj)) ||
            ((check_kind & 4) &&
             (JS_VALUE_GET_TAG(proto->prop[c->sm_slot].u.value) != JS_TAG_OBJECT ||
              JS_VALUE_GET_OBJ(proto->prop[c->sm_slot].u.value) != c->sm_obj)) ||
            ((check_kind & 2) &&
             (!c->spl_ok || JS_VALUE_GET_TAG(proto->prop[c->sp_slot].u.value) != JS_TAG_OBJECT ||
              JS_VALUE_GET_OBJ(proto->prop[c->sp_slot].u.value) != c->sp_obj ||
              JS_VALUE_GET_TAG(proto->prop[c->ctor_slot].u.value) != JS_TAG_OBJECT ||
              JS_VALUE_GET_OBJ(proto->prop[c->ctor_slot].u.value) != c->ctor_obj ||
              !JS_IsObject(ctx->regexp_ctor) || JS_VALUE_GET_OBJ(ctx->regexp_ctor) != c->ctor_obj ||
              c->ctor_obj->shape != c->ctor_shape))))
        return NULL;
    JSString *bc_str = rx->u.regexp.bytecode;
    const uint8_t *re_bc = str8(bc_str);
    int flags = lre_get_flags(re_bc);
    if (unlikely(flags & LRE_FLAG_STICKY))
        return NULL;
    uint32_t sb = 0u;
    TJitRegExpExecBcSlot *slot = tjit_lookup_re_exec_bc_slot_fast(
        sc, ctx, bc_str, re_bc, lre_rjit_bc_free_gen(), shift, 1, &sb);
    if (unlikely((uintptr_t)slot <= 1u)) {
        slot = !slot
                   ? tjit_get_re_exec_bc_slot_cold(ctx, sc, sb, bc_str, re_bc, shift, sbuf, slen, 1)
                   : NULL;
        if (unlikely(!slot))
            return NULL;
    }
    *out_rx = rx;
    *out_flags = flags;
    return slot;
}

static inline TJitRegExpExecBcSlot *tjit_re_prepare_slot8(JSContext *ctx, JSValueConst rx_val,
                                                          const uint8_t *sbuf, int slen,
                                                          int need_li_int, int check_kind,
                                                          JSObject **out_rx, int *out_flags)
{
    return tjit_re_prepare_slot_shift(ctx, rx_val, sbuf, slen, 0, need_li_int, check_kind, out_rx,
                                      out_flags);
}

static __maybe_unused int tjit_fast_regexp_replace_miss16(JSContext *ctx, JSString *sp,
                                                          JSValueConst rx_val, int is_all,
                                                          int check_sr, JSValue *pret)
{
    const uint16_t *u16 = str16(sp);
    const uint8_t *sbuf = (const uint8_t *)u16;
    int slen = (int)sp->len, re_flags = 0;
    JSObject *rx = NULL;
    TJitRegExpExecBcSlot *slot = tjit_re_prepare_slot_shift(
        ctx, rx_val, sbuf, slen, 1, 1, (check_sr ? 1 : 0) | (is_all ? 4 : 0), &rx, &re_flags);
    if (unlikely(!slot || (is_all && !(re_flags & LRE_FLAG_GLOBAL))))
        return -1;
    uint8_t sbm_mode = slot->sticky_bm_mode[1];
    if (sbm_mode != 0u) {
        bool sbm_miss =
            (slen <= 0)
                ? true
                : ((u16[0] < 256u) ? !((slot->start_bm[1][u16[0] >> 6] >> (u16[0] & 63u)) & 1ULL)
                                   : (sbm_mode == 1u));
        if (sbm_miss) {
            if (re_flags & LRE_FLAG_GLOBAL)
                rx->prop[0].u.value = js_int32(0);
            *pret = JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, sp));
            return 0;
        }
    }
    const uint8_t *re_bc = str8(rx->u.regexp.bytecode);
    uint8_t *small_cap[TJIT_RE_EXEC_MAX_ALLOC];
    int rc;
    if (likely(slot->bc_buf == re_bc) && slot->sess_state[1] == 1u) {
        rc = lre_rjit_exec_zero_bt_once(&slot->sess[1], sbuf, slen, small_cap, 0, ctx);
    } else if (likely(slot->bt_entry[1] != NULL)) {
        rc = lre_rjit_exec_bt_cached(slot->bt_entry[1], small_cap, sbuf, 0, slen, 1, ctx);
    } else {
        rc = lre_exec(small_cap, re_bc, sbuf, 0, slen, 1, ctx);
    }
    if (unlikely(rc < 0)) {
        *pret = tjit_split_throw_lre_err(ctx, rc);
        return 1;
    }
    if (rc != 1) {
        if (rc == 2 || (re_flags & LRE_FLAG_GLOBAL))
            rx->prop[0].u.value = js_int32(0);
        *pret = JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, sp));
        return 0;
    }
    return -1;
}

static inline int tjit_re_step_slot8(JSContext *ctx, const TJitRegExpExecBcSlot *slot,
                                     const uint8_t *re_bc, const uint8_t *sbuf, int slen,
                                     LREGeneralRjitSession *gs, int *gs_st, uint8_t **cap,
                                     int cindex, int *ms, int *me)
{
    if (likely(slot->bc_buf == re_bc) && slot->sess_state[0] == 1u)
        return lre_rjit_exec_zero_bt_scalar(&slot->sess[0], sbuf, slen, cindex, ms, me, ctx);
    if (*gs_st == 0)
        *gs_st = lre_rjit_open_general_session(gs, re_bc, sbuf, slen, 0, ctx) ? 1 : -1;
    int rc = (*gs_st > 0) ? lre_rjit_step_general_session(gs, cap, cindex)
                          : lre_exec(cap, re_bc, (uint8_t *)sbuf, cindex, slen, 0, ctx);
    if (rc == 1) {
        *ms = (int)(cap[0] - sbuf);
        *me = (int)(cap[1] - sbuf);
    }
    return rc;
}

static inline int tjit_re_step_caps8(JSContext *ctx, const TJitRegExpExecBcSlot *slot,
                                     const uint8_t *re_bc, const uint8_t *sbuf, int slen,
                                     LREGeneralRjitSession *gs, int *gs_st, uint8_t **cap,
                                     int cindex, int *ms, int *me)
{
    if (slot->cap_count == 1u && likely(slot->bc_buf == re_bc) && slot->sess_state[0] == 1u) {
        int rc = lre_rjit_exec_zero_bt_scalar(&slot->sess[0], sbuf, slen, cindex, ms, me, ctx);
        if (rc == 1) {
            cap[0] = (uint8_t *)sbuf + *ms;
            cap[1] = (uint8_t *)sbuf + *me;
        }
        return rc;
    }
    if (*gs_st == 0)
        *gs_st = lre_rjit_open_general_session(gs, re_bc, sbuf, slen, 0, ctx) ? 1 : -1;
    int rc = (*gs_st > 0) ? lre_rjit_step_general_session(gs, cap, cindex)
                          : lre_exec(cap, re_bc, (uint8_t *)sbuf, cindex, slen, 0, ctx);
    if (rc == 1) {
        *ms = (int)(cap[0] - sbuf);
        *me = (int)(cap[1] - sbuf);
    }
    return rc;
}

static __attribute__((hot)) int tjit_fast_regexp_replace_subst8(JSContext *ctx, JSString *sp,
                                                                JSValueConst rx_val, JSString *repp,
                                                                int is_all, int check_sr,
                                                                JSValue *pret)
{
    if (unlikely(!tjit_re_toggle_on(0)))
        return -1;
    const uint8_t *sbuf = str8(sp), *rbuf = str8(repp);
    int slen = sp->len, rlen = repp->len, re_flags = 0, gs_st = 0, ms = 0, me = 0, cidx = 0, rc = 0;
    JSObject *rx = NULL;
    TJitRegExpExecBcSlot *slot = tjit_re_prepare_slot8(
        ctx, rx_val, sbuf, slen, 1, (check_sr ? 1 : 0) | (is_all ? 4 : 0), &rx, &re_flags);
    if (unlikely(!slot || (is_all && !(re_flags & LRE_FLAG_GLOBAL)) || slot->cap_count > 10u))
        return -1;
    const uint8_t *re_bc = str8(rx->u.regexp.bytecode);
    if (unlikely(lre_get_groupnames(re_bc) != NULL))
        return -1;
    uint32_t ncaps = slot->cap_count;
    for (int ri = 0; ri < rlen; ri++) {
        if (rbuf[ri] == '$') {
            if (ri + 1 >= rlen)
                continue;
            uint8_t nx = rbuf[++ri];
            if (nx == '$' || nx == '&' || nx == '`' || nx == '\'')
                continue;
            if (nx >= '1' && nx <= '9') {
                uint32_t g = (uint32_t)(nx - '0');
                if (unlikely(g >= ncaps ||
                             (ri + 1 < rlen && rbuf[ri + 1] >= '0' && rbuf[ri + 1] <= '9')))
                    return -1;
                continue;
            }
            return -1;
        }
    }
    if (re_flags & LRE_FLAG_GLOBAL)
        rx->prop[0].u.value = js_int32(0);

    LREGeneralRjitSession gs;
    memset(&gs, 0, sizeof(gs));
    uint8_t *cap_buf[TJIT_RE_EXEC_MAX_ALLOC];
    uint32_t stride = ncaps * 2u;
    int32_t stk_caps[16 * 20];
    int32_t *all_caps = stk_caps;
    uint32_t n_hits = 0, hit_cap = 16u;
    while (cidx <= slen) {
        rc = tjit_re_step_caps8(ctx, slot, re_bc, sbuf, slen, &gs, &gs_st, cap_buf, cidx, &ms, &me);
        if (rc <= 0)
            break;
        if (unlikely(n_hits == hit_cap)) {
            uint32_t nc = hit_cap * 2u;
            size_t bsz = (size_t)nc * (size_t)stride * sizeof(int32_t);
            int32_t *ns =
                (all_caps == stk_caps) ? (int32_t *)malloc(bsz) : (int32_t *)realloc(all_caps, bsz);
            if (unlikely(!ns)) {
                rc = LRE_RET_MEMORY_ERROR;
                break;
            }
            if (all_caps == stk_caps)
                memcpy(ns, stk_caps, (size_t)n_hits * (size_t)stride * sizeof(int32_t));
            all_caps = ns;
            hit_cap = nc;
        }
        int32_t *dst_c = all_caps + (size_t)n_hits * (size_t)stride;
        dst_c[0] = ms;
        dst_c[1] = me;
        for (uint32_t c = 1; c < ncaps; c++) {
            if (cap_buf[2u * c] && cap_buf[2u * c + 1u]) {
                dst_c[2u * c] = (int32_t)(cap_buf[2u * c] - sbuf);
                dst_c[2u * c + 1u] = (int32_t)(cap_buf[2u * c + 1u] - sbuf);
            } else {
                dst_c[2u * c] = -1;
                dst_c[2u * c + 1u] = -1;
            }
        }
        n_hits++;
        if (!(re_flags & LRE_FLAG_GLOBAL))
            break;
        cidx = (me == ms) ? (me + 1) : me;
    }
    if (gs_st > 0)
        lre_rjit_close_general_session(&gs);
    if (unlikely(rc < 0)) {
        if (all_caps != stk_caps)
            free(all_caps);
        *pret = tjit_split_throw_lre_err(ctx, rc);
        return 1;
    }
    if (n_hits == 0) {
        if (all_caps != stk_caps)
            free(all_caps);
        *pret = JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, sp));
        return 0;
    }

    int64_t olen = 0;
    int cur = 0;
    for (uint32_t h = 0; h < n_hits; h++) {
        const int32_t *hc = all_caps + (size_t)h * (size_t)stride;
        int a = hc[0], b = hc[1];
        if (a > cur)
            olen += (a - cur);
        for (int ri = 0; ri < rlen; ri++) {
            if (rbuf[ri] == '$' && ri + 1 < rlen) {
                uint8_t nx = rbuf[++ri];
                if (nx == '$') {
                    olen += 1;
                } else if (nx == '&') {
                    olen += (b - a);
                } else if (nx == '`') {
                    olen += a;
                } else if (nx == '\'') {
                    olen += (slen - b);
                } else {
                    uint32_t g = (uint32_t)(nx - '0');
                    if (hc[2u * g] >= 0)
                        olen += (hc[2u * g + 1u] - hc[2u * g]);
                }
            } else {
                olen += 1;
            }
        }
        if (unlikely(olen > JS_STRING_LEN_MAX)) {
            if (all_caps != stk_caps)
                free(all_caps);
            return -1;
        }
        cur = b;
    }
    if (slen > cur)
        olen += (slen - cur);
    if (unlikely(olen < 0 || olen > JS_STRING_LEN_MAX)) {
        if (all_caps != stk_caps)
            free(all_caps);
        return -1;
    }
    JSString *dst = js_alloc_string(ctx, (int)olen, 0);
    if (unlikely(!dst)) {
        if (all_caps != stk_caps)
            free(all_caps);
        *pret = JS_EXCEPTION;
        return 1;
    }
    uint8_t *o = str8(dst);
    cur = 0;
    for (uint32_t h = 0; h < n_hits; h++) {
        const int32_t *hc = all_caps + (size_t)h * (size_t)stride;
        int a = hc[0], b = hc[1];
        if (a > cur) {
            memcpy(o, sbuf + cur, (size_t)(a - cur));
            o += (a - cur);
        }
        for (int ri = 0; ri < rlen; ri++) {
            if (rbuf[ri] == '$' && ri + 1 < rlen) {
                uint8_t nx = rbuf[++ri];
                if (nx == '$') {
                    *o++ = '$';
                } else if (nx == '&') {
                    if (b > a) {
                        memcpy(o, sbuf + a, (size_t)(b - a));
                        o += (b - a);
                    }
                } else if (nx == '`') {
                    if (a > 0) {
                        memcpy(o, sbuf, (size_t)a);
                        o += a;
                    }
                } else if (nx == '\'') {
                    if (slen > b) {
                        memcpy(o, sbuf + b, (size_t)(slen - b));
                        o += (slen - b);
                    }
                } else {
                    uint32_t g = (uint32_t)(nx - '0');
                    int gs_i = hc[2u * g], ge_i = hc[2u * g + 1u];
                    if (gs_i >= 0 && ge_i > gs_i) {
                        memcpy(o, sbuf + gs_i, (size_t)(ge_i - gs_i));
                        o += (ge_i - gs_i);
                    }
                }
            } else {
                *o++ = rbuf[ri];
            }
        }
        cur = b;
    }
    if (slen > cur) {
        memcpy(o, sbuf + cur, (size_t)(slen - cur));
        o += (slen - cur);
    }
    *o = 0;
    if (all_caps != stk_caps)
        free(all_caps);
    *pret = JS_MKPTR(JS_TAG_STRING, dst);
    return 0;
}

static __attribute__((hot)) int tjit_fast_regexp_replace_fn8(JSContext *ctx, TJitState *st,
                                                             JSString *sp, JSValueConst rx_val,
                                                             JSValueConst rep_fn, int is_all,
                                                             int check_sr, JSValue *pret)
{
    if (unlikely(!tjit_re_toggle_on(0) || JS_VALUE_GET_TAG(rep_fn) != JS_TAG_OBJECT ||
                 !JS_IsFunction(ctx, rep_fn)))
        return -1;
    JSObject *fobj = JS_VALUE_GET_OBJ(rep_fn);
    int can_direct_js = (!fobj->is_exotic && fobj->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                         fobj->u.func.function_bytecode->realm == ctx);
    const uint8_t *sbuf = str8(sp);
    int slen = sp->len, re_flags = 0, gs_st = 0, ms = 0, me = 0, cidx = 0, rc = 0;
    JSObject *rx = NULL;
    TJitRegExpExecBcSlot *slot = tjit_re_prepare_slot8(
        ctx, rx_val, sbuf, slen, 1, (check_sr ? 1 : 0) | (is_all ? 4 : 0), &rx, &re_flags);
    if (unlikely(!slot || (is_all && !(re_flags & LRE_FLAG_GLOBAL)) || slot->cap_count > 12u))
        return -1;
    const uint8_t *re_bc = str8(rx->u.regexp.bytecode);
    if (unlikely(lre_get_groupnames(re_bc) != NULL))
        return -1;
    if (re_flags & LRE_FLAG_GLOBAL)
        rx->prop[0].u.value = js_int32(0);

    /* ECMA-262 22.2.5.11 Step 14: collect all RegExpExec matches upfront before calling rep_fn. */
    LREGeneralRjitSession gs;
    memset(&gs, 0, sizeof(gs));
    uint8_t *cap_buf[TJIT_RE_EXEC_MAX_ALLOC];
    uint32_t ncaps = slot->cap_count, stride = ncaps * 2u;
    int32_t stk_caps[16 * 24];
    int32_t *all_caps = stk_caps;
    uint32_t n_hits = 0, hit_cap = 16u;
    while (cidx <= slen) {
        rc = tjit_re_step_caps8(ctx, slot, re_bc, sbuf, slen, &gs, &gs_st, cap_buf, cidx, &ms, &me);
        if (rc <= 0)
            break;
        if (unlikely(n_hits == hit_cap)) {
            uint32_t nc = hit_cap * 2u;
            size_t bsz = (size_t)nc * (size_t)stride * sizeof(int32_t);
            int32_t *ns =
                (all_caps == stk_caps) ? (int32_t *)malloc(bsz) : (int32_t *)realloc(all_caps, bsz);
            if (unlikely(!ns)) {
                rc = LRE_RET_MEMORY_ERROR;
                break;
            }
            if (all_caps == stk_caps)
                memcpy(ns, stk_caps, (size_t)n_hits * (size_t)stride * sizeof(int32_t));
            all_caps = ns;
            hit_cap = nc;
        }
        int32_t *dst_c = all_caps + (size_t)n_hits * (size_t)stride;
        dst_c[0] = ms;
        dst_c[1] = me;
        for (uint32_t c = 1; c < ncaps; c++) {
            if (cap_buf[2u * c] && cap_buf[2u * c + 1u]) {
                dst_c[2u * c] = (int32_t)(cap_buf[2u * c] - sbuf);
                dst_c[2u * c + 1u] = (int32_t)(cap_buf[2u * c + 1u] - sbuf);
            } else {
                dst_c[2u * c] = -1;
                dst_c[2u * c + 1u] = -1;
            }
        }
        n_hits++;
        if (!(re_flags & LRE_FLAG_GLOBAL))
            break;
        cidx = (me == ms) ? (me + 1) : me;
    }
    if (gs_st > 0)
        lre_rjit_close_general_session(&gs);
    if (unlikely(rc < 0)) {
        if (all_caps != stk_caps)
            free(all_caps);
        if (st) {
            tjit_ensure_sf_for_cfunc(st);
        }
        *pret = tjit_split_throw_lre_err(ctx, rc);
        return 1;
    }
    /* Fast path: 0 matches -> zero allocations, zero callback invocations! */
    if (n_hits == 0) {
        if (all_caps != stk_caps)
            free(all_caps);
        *pret = JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, sp));
        return 0;
    }

    if (st)
        tjit_ensure_sf_for_cfunc(st);
    JSValue sp_pin = JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, sp));
    JSValue fn_pin = JS_DupValue(ctx, rep_fn);

    StringBuffer sb;
    if (unlikely(string_buffer_init(ctx, &sb, slen + 32))) {
        JS_FreeValue(ctx, fn_pin);
        JS_FreeValue(ctx, sp_pin);
        if (all_caps != stk_caps)
            free(all_caps);
        *pret = JS_EXCEPTION;
        return 1;
    }
    int cur = 0;
    int call_argc = (int)ncaps + 2;
    for (uint32_t h = 0; h < n_hits; h++) {
        const int32_t *hc = all_caps + (size_t)h * (size_t)stride;
        int a = hc[0], b = hc[1];
        if (a > cur) {
            if (unlikely(string_buffer_write8(&sb, sbuf + cur, a - cur) < 0))
                goto fn_fail;
        }
        JSValue cb_args[14];
        for (uint32_t c = 0; c < ncaps; c++) {
            int cs = hc[2u * c], ce = hc[2u * c + 1u];
            if (cs < 0) {
                cb_args[c] = JS_UNDEFINED;
            } else {
                int clen = ce - cs;
                cb_args[c] = (clen <= 0)      ? js_empty_string(ctx->rt)
                             : (clen == 1)    ? tjit_new_char_fast(ctx, (uint32_t)sbuf[cs])
                             : (clen == slen) ? JS_DupValue(ctx, sp_pin)
                                              : tjit_new_substr8_cached(ctx, sp, sbuf + cs, cs, ce);
                if (unlikely(JS_IsException(cb_args[c]))) {
                    for (uint32_t k = 0; k < c; k++)
                        JS_FreeValue(ctx, cb_args[k]);
                    goto fn_fail;
                }
            }
        }
        cb_args[ncaps] = js_int32(a);
        cb_args[ncaps + 1u] = JS_DupValue(ctx, sp_pin);

        JSValue rval = JS_UNDEFINED;
        int drc = can_direct_js
                      ? tjit_direct_call_js(ctx, fn_pin, JS_UNDEFINED, call_argc, cb_args, &rval)
                      : -1;
        if (unlikely(drc < 0)) {
            rval = JS_Call(ctx, fn_pin, JS_UNDEFINED, call_argc, (JSValueConst *)cb_args);
            drc = JS_IsException(rval) ? 1 : 0;
        }
        for (int k = 0; k < call_argc; k++)
            tjit_dec_or_free_val(ctx, cb_args[k]);
        if (unlikely(drc != 0))
            goto fn_fail;
        if (JS_VALUE_GET_TAG(rval) != JS_TAG_STRING &&
            JS_VALUE_GET_TAG(rval) != JS_TAG_STRING_ROPE) {
            rval = JS_ToStringFree(ctx, rval);
            if (unlikely(JS_IsException(rval)))
                goto fn_fail;
        }
        if (unlikely(string_buffer_concat_value_free(&sb, rval) < 0))
            goto fn_fail;
        cur = b;
    }
    if (slen > cur) {
        if (unlikely(string_buffer_write8(&sb, sbuf + cur, slen - cur) < 0))
            goto fn_fail;
    }
    JS_FreeValue(ctx, fn_pin);
    JS_FreeValue(ctx, sp_pin);
    if (all_caps != stk_caps)
        free(all_caps);
    *pret = string_buffer_end(&sb);
    return unlikely(JS_IsException(*pret)) ? 1 : 0;

fn_fail:
    string_buffer_free(&sb);
    JS_FreeValue(ctx, fn_pin);
    JS_FreeValue(ctx, sp_pin);
    if (all_caps != stk_caps)
        free(all_caps);
    *pret = JS_EXCEPTION;
    return 1;
}

static __attribute__((hot)) int tjit_fast_regexp_replace_plain8(JSContext *ctx, JSString *sp,
                                                                JSValueConst rx_val, JSString *repp,
                                                                int is_all, int check_sr,
                                                                JSValue *pret)
{
    if (unlikely(!tjit_re_toggle_on(0)))
        return -1;
    const uint8_t *sbuf = str8(sp), *rbuf = str8(repp);
    int slen = sp->len, rlen = repp->len, re_flags = 0, gs_st = 0, ms = 0, me = 0, cidx = 0, rc = 0;
    JSObject *rx = NULL;
    TJitRegExpExecBcSlot *slot = tjit_re_prepare_slot8(
        ctx, rx_val, sbuf, slen, 1, (check_sr ? 1 : 0) | (is_all ? 4 : 0), &rx, &re_flags);
    if (unlikely(!slot || (is_all && !(re_flags & LRE_FLAG_GLOBAL))))
        return -1;
    const uint8_t *re_bc = str8(rx->u.regexp.bytecode);
    if (re_flags & LRE_FLAG_GLOBAL)
        rx->prop[0].u.value = js_int32(0);
    LREGeneralRjitSession gs;
    memset(&gs, 0, sizeof(gs));
    uint8_t *cap_buf[TJIT_RE_EXEC_MAX_ALLOC];
    int32_t stk_sp[64], *spans = stk_sp;
    uint32_t n_hits = 0, sp_cap = 32;
    int64_t matched_sum = 0;
    while (cidx <= slen) {
        rc = tjit_re_step_slot8(ctx, slot, re_bc, sbuf, slen, &gs, &gs_st, cap_buf, cidx, &ms, &me);
        if (rc <= 0)
            break;
        if (unlikely(n_hits == sp_cap)) {
            uint32_t nc = sp_cap * 2u;
            int32_t *ns = (spans == stk_sp) ? (int32_t *)malloc((size_t)nc * 8u)
                                            : (int32_t *)realloc(spans, (size_t)nc * 8u);
            if (unlikely(!ns)) {
                rc = LRE_RET_MEMORY_ERROR;
                break;
            }
            if (spans == stk_sp)
                memcpy(ns, stk_sp, (size_t)n_hits * 8u);
            spans = ns;
            sp_cap = nc;
        }
        spans[n_hits * 2u] = ms;
        spans[n_hits * 2u + 1u] = me;
        n_hits++;
        matched_sum += (me - ms);
        if (!(re_flags & LRE_FLAG_GLOBAL))
            break;
        cidx = (me == ms) ? (me + 1) : me;
    }
    if (gs_st > 0)
        lre_rjit_close_general_session(&gs);
    if (unlikely(rc < 0)) {
        if (spans != stk_sp)
            free(spans);
        *pret = tjit_split_throw_lre_err(ctx, rc);
        return 1;
    }
    if (n_hits == 0 || (matched_sum == 0 && rlen == 0)) {
        if (spans != stk_sp)
            free(spans);
        *pret = JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, sp));
        return 0;
    }
    int64_t olen = (int64_t)slen - matched_sum + (int64_t)n_hits * rlen;
    if (unlikely(olen < 0 || olen > JS_STRING_LEN_MAX)) {
        if (spans != stk_sp)
            free(spans);
        return -1;
    }
    JSString *dst = js_alloc_string(ctx, (int)olen, 0);
    if (unlikely(!dst)) {
        if (spans != stk_sp)
            free(spans);
        *pret = JS_EXCEPTION;
        return 1;
    }
    uint8_t *o = str8(dst);
    int cur = 0;
    for (uint32_t i = 0; i < n_hits; i++) {
        int a = spans[i * 2u], b = spans[i * 2u + 1u];
        if (a > cur) {
            memcpy(o, sbuf + cur, (size_t)(a - cur));
            o += (a - cur);
        }
        if (rlen > 0) {
            memcpy(o, rbuf, (size_t)rlen);
            o += rlen;
        }
        cur = b;
    }
    if (slen > cur) {
        memcpy(o, sbuf + cur, (size_t)(slen - cur));
        o += (slen - cur);
    }
    *o = 0;
    if (spans != stk_sp)
        free(spans);
    *pret = JS_MKPTR(JS_TAG_STRING, dst);
    return 0;
}

static __attribute__((hot)) int tjit_fast_regexp_split_0cap8(JSContext *ctx, JSString *sp,
                                                             JSValueConst rx_val, uint32_t lim,
                                                             JSValue *pret)
{
    if (unlikely(!tjit_re_toggle_on(1)))
        return -1;
    const uint8_t *sbuf = str8(sp);
    int slen = sp->len, re_flags = 0, gs_st = 0, ms = 0, me = 0, rc = 0, p = 0, q = 0;
    JSObject *rx = NULL;
    TJitRegExpExecBcSlot *slot =
        tjit_re_prepare_slot8(ctx, rx_val, sbuf, slen, 0, 2, &rx, &re_flags);
    if (unlikely(!slot || slot->cap_count != 1u))
        return -1;
    if (unlikely(lim == 0u)) {
        *pret = tjit_json_alloc_arr_fast(ctx, 0, NULL);
        return JS_IsException(*pret) ? 1 : 0;
    }
    const uint8_t *re_bc = str8(rx->u.regexp.bytecode);
    LREGeneralRjitSession gs;
    memset(&gs, 0, sizeof(gs));
    uint8_t *cap_buf[TJIT_RE_EXEC_MAX_ALLOC];
    if (unlikely(slen == 0)) {
        rc = tjit_re_step_slot8(ctx, slot, re_bc, sbuf, 0, &gs, &gs_st, cap_buf, 0, &ms, &me);
        if (gs_st > 0)
            lre_rjit_close_general_session(&gs);
        if (unlikely(rc < 0)) {
            *pret = tjit_split_throw_lre_err(ctx, rc);
            return 1;
        }
        if (rc == 1) {
            *pret = tjit_json_alloc_arr_fast(ctx, 0u, NULL);
            return JS_IsException(*pret) ? 1 : 0;
        }
        JSValue e0 = js_empty_string(ctx->rt);
        *pret = tjit_json_alloc_arr_fast(ctx, 1u, &e0);
        if (unlikely(JS_IsException(*pret))) {
            JS_FreeValue(ctx, e0);
            return 1;
        }
        return 0;
    }
    JSValue stk_els[32], *els = stk_els;
    uint32_t cnt = 0, cap = 32;
    for (;;) {
        int seg_end = slen, hit = 0;
        while (q < slen) {
            rc =
                tjit_re_step_slot8(ctx, slot, re_bc, sbuf, slen, &gs, &gs_st, cap_buf, q, &ms, &me);
            if (rc <= 0 || unlikely(ms >= slen))
                break;
            if (unlikely(me == p)) {
                q = p + 1;
                continue;
            }
            seg_end = ms;
            hit = 1;
            break;
        }
        if (unlikely(rc < 0)) {
            *pret = tjit_split_throw_lre_err(ctx, rc);
            goto fail;
        }
        int len = seg_end - p;
        JSValue seg = (len <= 0)      ? js_empty_string(ctx->rt)
                      : (len == 1)    ? tjit_new_char_fast(ctx, (uint32_t)sbuf[p])
                      : (len == slen) ? JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, sp))
                                      : tjit_new_substr8_cached(ctx, sp, sbuf + p, p, seg_end);
        if (unlikely(JS_IsException(seg))) {
            *pret = JS_EXCEPTION;
            goto fail;
        }
        if (unlikely(cnt == cap)) {
            uint32_t nc = cap * 2u;
            JSValue *nv = (els == stk_els)
                              ? (JSValue *)js_malloc(ctx, (size_t)nc * sizeof(JSValue))
                              : (JSValue *)js_realloc(ctx, els, (size_t)nc * sizeof(JSValue));
            if (unlikely(!nv)) {
                JS_FreeValue(ctx, seg);
                *pret = JS_EXCEPTION;
                goto fail;
            }
            if (els == stk_els)
                memcpy(nv, stk_els, (size_t)cnt * sizeof(JSValue));
            els = nv;
            cap = nc;
        }
        els[cnt++] = seg;
        if (!hit || cnt == lim)
            break;
        p = q = me;
    }
    if (gs_st > 0)
        lre_rjit_close_general_session(&gs);
    if (els == stk_els && cnt <= 8u) {
        *pret = tjit_json_alloc_arr_fast(ctx, cnt, stk_els);
        if (unlikely(JS_IsException(*pret)))
            goto fail_nogs;
        return 0;
    }
    *pret = JS_NewArray(ctx);
    if (unlikely(JS_IsException(*pret)))
        goto fail_nogs;
    JSValue *vbuf =
        (els == stk_els) ? (JSValue *)js_malloc(ctx, (size_t)cnt * sizeof(JSValue)) : els;
    if (unlikely(!vbuf)) {
        JS_FreeValue(ctx, *pret);
        *pret = JS_EXCEPTION;
        goto fail_nogs;
    }
    if (els == stk_els)
        memcpy(vbuf, stk_els, (size_t)cnt * sizeof(JSValue));
    JSObject *ao = JS_VALUE_GET_OBJ(*pret);
    ao->u.array.u.values = vbuf;
    ao->u.array.u1.size = (els == stk_els) ? (int)cnt : (int)cap;
    ao->u.array.count = (int)cnt;
    ao->prop[0].u.value = JS_NewUint32(ctx, cnt);
    return 0;
fail:
    if (gs_st > 0)
        lre_rjit_close_general_session(&gs);
fail_nogs:
    for (uint32_t i = 0; i < cnt; i++)
        JS_FreeValue(ctx, els[i]);
    if (els != stk_els)
        js_free(ctx, els);
    return 1;
}

#pragma pop_macro("free")
#pragma pop_macro("realloc")
#pragma pop_macro("calloc")
#pragma pop_macro("malloc")

#else
static inline int tjit_fast_regexp_replace_plain8(JSContext *c, JSString *s, JSValueConst x,
                                                  JSString *r, int a, int k, JSValue *p)
{
    (void)c;
    (void)s;
    (void)x;
    (void)r;
    (void)a;
    (void)k;
    (void)p;
    return -1;
}
static inline int tjit_fast_regexp_replace_subst8(JSContext *c, JSString *s, JSValueConst x,
                                                  JSString *r, int a, int k, JSValue *p)
{
    (void)c;
    (void)s;
    (void)x;
    (void)r;
    (void)a;
    (void)k;
    (void)p;
    return -1;
}
static inline int tjit_fast_regexp_replace_fn8(JSContext *c, TJitState *st, JSString *s,
                                               JSValueConst x, JSValueConst f, int a, int k,
                                               JSValue *p)
{
    (void)c;
    (void)st;
    (void)s;
    (void)x;
    (void)f;
    (void)a;
    (void)k;
    (void)p;
    return -1;
}
static inline int tjit_fast_regexp_replace_miss16(JSContext *c, JSString *s, JSValueConst x, int a,
                                                  int k, JSValue *p)
{
    (void)c;
    (void)s;
    (void)x;
    (void)a;
    (void)k;
    (void)p;
    return -1;
}
static inline int tjit_fast_regexp_split_0cap8(JSContext *c, JSString *s, JSValueConst x,
                                               uint32_t l, JSValue *p)
{
    (void)c;
    (void)s;
    (void)x;
    (void)l;
    (void)p;
    return -1;
}

static inline int tjit_fast_regexp_exec_zbt(JSContext *ctx, JSValueConst rx_val,
                                            JSValueConst str_val, int from_match, JSValue *pret)
{
    (void)ctx;
    (void)rx_val;
    (void)str_val;
    (void)from_match;
    (void)pret;
    return -1;
}

static inline JSValue tjit_fast_regexp_match_nonglobal(JSContext *ctx, JSValueConst str_val,
                                                       JSValueConst rx_val, int check_sm_prop,
                                                       int *p_ok)
{
    (void)ctx;
    (void)str_val;
    (void)rx_val;
    (void)check_sm_prop;
    *p_ok = 0;
    return JS_UNDEFINED;
}

static inline int tjit_fast_regexp_test_zbt(JSContext *ctx, JSValueConst rx_val,
                                            JSValueConst str_val, int from_bool_fusion,
                                            JSValue *pret)
{
    (void)ctx;
    (void)rx_val;
    (void)str_val;
    (void)from_bool_fusion;
    (void)pret;
    return -1;
}

static inline JSValue tjit_fast_regexp_search(JSContext *ctx, JSValueConst str_val,
                                              JSValueConst rx_val, int check_ss_prop, int *p_ok)
{
    (void)ctx;
    (void)str_val;
    (void)rx_val;
    (void)check_ss_prop;
    *p_ok = 0;
    return JS_UNDEFINED;
}

static inline JSValue tjit_fast_regexp_match_bool_zbt(JSContext *ctx, JSValueConst str_val,
                                                      JSValueConst rx_val, int check_sm_prop,
                                                      int *p_ok)
{
    (void)ctx;
    (void)str_val;
    (void)rx_val;
    (void)check_sm_prop;
    *p_ok = 0;
    return JS_UNDEFINED;
}

#endif
