/* Layer 1 M4 Profiling & Read-Only Heap Snapshot Engine.
 *
 * Included at the bottom of debug-core.inc (inside overlaid quickjs.c after
 * #undef malloc/free/realloc/calloc). Uses ONLY standard C heap allocation so
 * taking a heap snapshot never perturbs QuickJS's rt->malloc_state, never
 * triggers re-entrant GC, never mutates JS_GC_MARK(p) or rt->gc_obj_list, and
 * safely skips rt->hybrid_gc_boundary.node.link when QJS_HYBRID_GC_OVERLAY is active.
 */

/* --- Stable Heap Entity ID Table (per-JSRuntime, stored on QJSDebugHost) --- */

enum {
    QJS_HS_KIND_SYNTHETIC = 0,
    QJS_HS_KIND_GC_OBJ = 1,
    QJS_HS_KIND_STRING = 2,
    QJS_HS_KIND_ROPE = 3,
    QJS_HS_KIND_BIGINT = 4,
    QJS_HS_KIND_SYMBOL = 5,
    QJS_HS_KIND_NATIVE_BUF = 6,
    QJS_HS_KIND_NUMBER = 7,
    QJS_HS_KIND_GC_INTERNAL = 8,
    QJS_HS_KIND_SHARED_SOURCE = 9,
};

#define QJS_HS_FIRST_PERSISTENT_ID UINT64_C(15)

typedef struct QJSDebugHeapIdEntry {
    uintptr_t ptr;
    uint64_t id;
    uint16_t class_id;
    uint8_t kind;
    uint8_t used; /* 0 = empty, 1 = live, 2 = tombstone */
} QJSDebugHeapIdEntry;

static uint64_t qjs_hs_hash_u64(uint64_t x)
{
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    x *= UINT64_C(0xc4ceb9fe1a85ec53);
    x ^= x >> 33;
    return x;
}

static void *qjs_hs_def_malloc(void *opaque, size_t size)
{
    (void)opaque;
    return malloc(size);
}

static void *qjs_hs_def_calloc(void *opaque, size_t count, size_t elem_size)
{
    (void)opaque;
    return calloc(count, elem_size);
}

static void qjs_hs_def_free(void *opaque, void *ptr, size_t size)
{
    (void)opaque;
    (void)size;
    free(ptr);
}

static const QJSDebugSnapshotAllocator k_qjs_hs_default_allocator = {
    qjs_hs_def_malloc, qjs_hs_def_calloc, NULL, qjs_hs_def_free, NULL,
};

typedef struct QjsHsMemLedger {
    size_t live_bytes;
    size_t peak_bytes;
    size_t max_bytes; /* 0 = unlimited */
    const QJSDebugSnapshotAllocator *alloc;
} QjsHsMemLedger;

static int qjs_hs_ledger_can_add(const QjsHsMemLedger *l, size_t bytes)
{
    if (!l || l->max_bytes == 0)
        return 1;
    if (bytes > l->max_bytes || bytes > l->max_bytes - l->live_bytes)
        return 0;
    return 1;
}

static void qjs_hs_ledger_add(QjsHsMemLedger *l, size_t bytes)
{
    if (!l)
        return;
    l->live_bytes += bytes;
    if (l->live_bytes > l->peak_bytes)
        l->peak_bytes = l->live_bytes;
}

static void qjs_hs_ledger_sub(QjsHsMemLedger *l, size_t bytes)
{
    if (!l)
        return;
    if (bytes <= l->live_bytes)
        l->live_bytes -= bytes;
    else
        l->live_bytes = 0;
}

static void *qjs_hs_alloc(QjsHsMemLedger *l, size_t size)
{
    void *p;
    if (size == 0)
        size = 1;
    if (!qjs_hs_ledger_can_add(l, size))
        return NULL;
    p = l->alloc->malloc_fn(l->alloc->opaque, size);
    if (!p)
        return NULL;
    qjs_hs_ledger_add(l, size);
    return p;
}

static void *qjs_hs_calloc(QjsHsMemLedger *l, size_t count, size_t elem_size)
{
    size_t total;
    void *p;
    if (count == 0 || elem_size == 0)
        return qjs_hs_alloc(l, 1);
    if (count > SIZE_MAX / elem_size)
        return NULL;
    total = count * elem_size;
    if (!qjs_hs_ledger_can_add(l, total))
        return NULL;
    p = l->alloc->calloc_fn(l->alloc->opaque, count, elem_size);
    if (!p)
        return NULL;
    qjs_hs_ledger_add(l, total);
    return p;
}

static void qjs_hs_free(QjsHsMemLedger *l, void *ptr, size_t size)
{
    if (!ptr)
        return;
    l->alloc->free_fn(l->alloc->opaque, ptr, size);
    qjs_hs_ledger_sub(l, size);
}

static void *qjs_hs_realloc(QjsHsMemLedger *l, void *ptr, size_t old_bytes, size_t new_bytes)
{
    if (new_bytes == old_bytes)
        return ptr;
    if (!ptr)
        return qjs_hs_alloc(l, new_bytes);
    if (new_bytes == 0) {
        qjs_hs_free(l, ptr, old_bytes);
        return NULL;
    }
    /* Class IV: shrink (in-place deducts without peak change; relocating shrink
     * accounts for transient old_bytes + new_bytes coexistence peak). */
    if (new_bytes < old_bytes) {
        if (l->alloc->try_expand_in_place_fn &&
            l->alloc->try_expand_in_place_fn(l->alloc->opaque, ptr, old_bytes, new_bytes)) {
            qjs_hs_ledger_sub(l, old_bytes - new_bytes);
            return ptr;
        }
        if (!qjs_hs_ledger_can_add(l, new_bytes))
            return NULL;
        if (l->alloc == &k_qjs_hs_default_allocator) {
            void *np;
            qjs_hs_ledger_add(l, new_bytes);
            np = realloc(ptr, new_bytes);
            if (!np) {
                qjs_hs_ledger_sub(l, new_bytes);
                return NULL;
            }
            qjs_hs_ledger_sub(l, old_bytes);
            return np;
        }
        {
            void *np = l->alloc->malloc_fn(l->alloc->opaque, new_bytes);
            if (!np)
                return NULL;
            qjs_hs_ledger_add(l, new_bytes);
            memcpy(np, ptr, new_bytes);
            l->alloc->free_fn(l->alloc->opaque, ptr, old_bytes);
            qjs_hs_ledger_sub(l, old_bytes);
            return np;
        }
    }
    /* Class III: contiguous growth — try observable in-place expansion first,
     * then observable relocating coexistence (malloc + memcpy + free). */
    {
        size_t delta = new_bytes - old_bytes;
        void *np;
        if (!qjs_hs_ledger_can_add(l, delta))
            return NULL;
        if (l->alloc->try_expand_in_place_fn &&
            l->alloc->try_expand_in_place_fn(l->alloc->opaque, ptr, old_bytes, new_bytes)) {
            qjs_hs_ledger_add(l, delta);
            return ptr;
        }
        if (!qjs_hs_ledger_can_add(l, new_bytes))
            return NULL;
        np = l->alloc->malloc_fn(l->alloc->opaque, new_bytes);
        if (!np)
            return NULL;
        qjs_hs_ledger_add(l, new_bytes);
        memcpy(np, ptr, old_bytes);
        l->alloc->free_fn(l->alloc->opaque, ptr, old_bytes);
        qjs_hs_ledger_sub(l, old_bytes);
        return np;
    }
}

static char *qjs_hs_strdup_len(QjsHsMemLedger *l, const char *s, size_t len)
{
    char *copy = (char *)qjs_hs_alloc(l, len + 1u);
    if (!copy)
        return NULL;
    if (len > 0)
        memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

static void qjs_dbg_heap_ids_free(QJSDebugHost *host)
{
    if (!host)
        return;
    host->head.has_heap_ids = 0;
    free(host->heap_id_entries);
    host->heap_id_entries = NULL;
    host->heap_id_cap = 0;
    host->heap_id_len = 0;
    host->heap_id_tombstones = 0;
    host->persistent_heap_id_bytes = 0;
}

static QjsHsMemLedger *qjs_hs_active_ledger(QJSDebugHost *host);

static int qjs_dbg_heap_ids_rehash(QJSDebugHost *host, uint32_t new_cap)
{
    QJSDebugHeapIdEntry *old_entries = host->heap_id_entries;
    uint32_t old_cap = host->heap_id_cap;
    size_t old_bytes = (size_t)old_cap * sizeof(QJSDebugHeapIdEntry);
    size_t new_bytes;
    QjsHsMemLedger *ledger = qjs_hs_active_ledger(host);
    QJSDebugHeapIdEntry *entries;
    uint32_t i, mask = new_cap - 1u;

    size_t cap_sz = (size_t)new_cap;
    if (cap_sz == 0 || cap_sz > SIZE_MAX / sizeof(QJSDebugHeapIdEntry))
        return -1;
    new_bytes = cap_sz * sizeof(QJSDebugHeapIdEntry);
    /* Class II: dual-table hash rebuild pre-check & peak coexistence accounting. */
    if (ledger && !qjs_hs_ledger_can_add(ledger, new_bytes))
        return -1;
    entries = (QJSDebugHeapIdEntry *)calloc(new_cap, sizeof(QJSDebugHeapIdEntry));
    if (!entries)
        return -1;
    if (ledger)
        qjs_hs_ledger_add(ledger, new_bytes);
    for (i = 0; i < old_cap; i++) {
        if (old_entries[i].used != 1)
            continue;
        uint32_t slot = (uint32_t)qjs_hs_hash_u64((uint64_t)old_entries[i].ptr) & mask;
        while (entries[slot].used)
            slot = (slot + 1u) & mask;
        entries[slot] = old_entries[i];
    }
    free(old_entries);
    if (ledger)
        qjs_hs_ledger_sub(ledger, old_bytes);
    host->heap_id_entries = entries;
    host->heap_id_cap = new_cap;
    host->heap_id_tombstones = 0;
    host->persistent_heap_id_bytes = new_bytes;
    return 0;
}

static int qjs_hs_grow_u32_cap(uint32_t cur, uint32_t init_cap, size_t elem_size, uint32_t *out_cap)
{
    uint32_t ncap;
    if (cur == 0) {
        ncap = init_cap;
    } else {
        if (cur > UINT32_MAX / 2u)
            return -1;
        ncap = cur * 2u;
    }
    if (elem_size > 0 && (size_t)ncap > SIZE_MAX / elem_size)
        return -1;
    *out_cap = ncap;
    return 0;
}

static uint64_t qjs_dbg_heap_id_assign(QJSDebugHost *host, const void *ptr, uint8_t kind,
                                       uint16_t class_id)
{
    uintptr_t key = (uintptr_t)ptr;
    uint32_t mask, slot, first_tomb = UINT32_MAX, target;

    if (!host || !ptr)
        return 0;
    if (host->next_heap_obj_id < QJS_HS_FIRST_PERSISTENT_ID)
        host->next_heap_obj_id = QJS_HS_FIRST_PERSISTENT_ID;
    if (host->heap_id_cap == 0 ||
        ((uint64_t)host->heap_id_len + (uint64_t)host->heap_id_tombstones + 1u) * 10u >=
            (uint64_t)host->heap_id_cap * 7u) {
        uint32_t ncap = host->heap_id_cap ? host->heap_id_cap : 256u;
        if (host->heap_id_cap != 0 &&
            ((uint64_t)host->heap_id_len + 1u) * 10u >= (uint64_t)host->heap_id_cap * 5u) {
            if (qjs_hs_grow_u32_cap(host->heap_id_cap, 256u, sizeof(QJSDebugHeapIdEntry), &ncap) <
                0)
                return 0;
        }
        if (qjs_dbg_heap_ids_rehash(host, ncap) < 0)
            return 0;
    }
    mask = host->heap_id_cap - 1u;
    slot = (uint32_t)qjs_hs_hash_u64((uint64_t)key) & mask;
    while (host->heap_id_entries[slot].used != 0) {
        if (host->heap_id_entries[slot].used == 1 && host->heap_id_entries[slot].ptr == key) {
            if (host->heap_id_entries[slot].kind == kind &&
                host->heap_id_entries[slot].class_id == class_id)
                return host->heap_id_entries[slot].id;
            /* Defensive: same address observed with a different kind/class gets a fresh odd ID. */
            host->heap_id_entries[slot].id = host->next_heap_obj_id;
            host->heap_id_entries[slot].kind = kind;
            host->heap_id_entries[slot].class_id = class_id;
            host->next_heap_obj_id += 2u;
            return host->heap_id_entries[slot].id;
        }
        if (host->heap_id_entries[slot].used == 2 && first_tomb == UINT32_MAX)
            first_tomb = slot;
        slot = (slot + 1u) & mask;
    }
    target = (first_tomb != UINT32_MAX) ? first_tomb : slot;
    if (first_tomb != UINT32_MAX && host->heap_id_tombstones > 0)
        host->heap_id_tombstones--;
    host->heap_id_entries[target].ptr = key;
    host->heap_id_entries[target].id = host->next_heap_obj_id;
    host->heap_id_entries[target].class_id = class_id;
    host->heap_id_entries[target].kind = kind;
    host->heap_id_entries[target].used = 1;
    host->heap_id_len++;
    host->head.has_heap_ids = 1;
    host->next_heap_obj_id += 2u;
    return host->heap_id_entries[target].id;
}

static void qjs_debug_on_heap_entity_free_slow(JSRuntime *rt, const void *ptr)
{
    QJSDebugHost *host;
    uintptr_t key;
    uint32_t mask, slot;

    if (!rt || !ptr)
        return;
    host = rt->debugger;
    if (!host || !host->heap_id_entries || host->heap_id_cap == 0 || host->heap_id_len == 0 ||
        host->active_heap_builder != NULL)
        return;
    key = (uintptr_t)ptr;
    mask = host->heap_id_cap - 1u;
    slot = (uint32_t)qjs_hs_hash_u64((uint64_t)key) & mask;
    while (host->heap_id_entries[slot].used != 0) {
        if (host->heap_id_entries[slot].used == 1 && host->heap_id_entries[slot].ptr == key) {
            host->heap_id_entries[slot].used = 2;
            host->heap_id_entries[slot].ptr = 0;
            host->heap_id_entries[slot].id = 0;
            host->heap_id_len--;
            host->heap_id_tombstones++;
            if (host->heap_id_len == 0) {
                host->head.has_heap_ids = 0;
                memset(host->heap_id_entries, 0,
                       (size_t)host->heap_id_cap * sizeof(QJSDebugHeapIdEntry));
                host->heap_id_tombstones = 0;
            } else if ((host->heap_id_len + host->heap_id_tombstones) * 10u >=
                       host->heap_id_cap * 8u) {
                uint32_t ncap = host->heap_id_cap;
                while (ncap > 256u && host->heap_id_len * 8u < ncap)
                    ncap /= 2u;
                (void)qjs_dbg_heap_ids_rehash(host, ncap);
            }
            return;
        }
        slot = (slot + 1u) & mask;
    }
}

static int qjs_dbg_heap_id_contains(const QJSDebugHost *host, const void *ptr)
{
    uintptr_t key;
    uint32_t mask, slot;

    if (!host || !ptr || !host->heap_id_entries || host->heap_id_cap == 0 || host->heap_id_len == 0)
        return 0;
    key = (uintptr_t)ptr;
    mask = host->heap_id_cap - 1u;
    slot = (uint32_t)qjs_hs_hash_u64((uint64_t)key) & mask;
    while (host->heap_id_entries[slot].used != 0) {
        if (host->heap_id_entries[slot].used == 1 && host->heap_id_entries[slot].ptr == key)
            return 1;
        slot = (slot + 1u) & mask;
    }
    return 0;
}

static void qjs_debug_on_array_buffer_free_slow(JSRuntime *rt, const JSObject *p,
                                                const JSArrayBuffer *abuf)
{
    QJSDebugHost *host;
    struct list_head *el;

    if (!rt || !abuf || !abuf->data)
        return;
    host = rt->debugger;
    if (!host || host->active_heap_builder != NULL || !qjs_dbg_heap_id_contains(host, abuf->data))
        return;
    if (qjs_array_buffer_is_alias(abuf)) {
        /* Aliased ArrayBuffers share one backing store via QJSArrayBufferAliasOwner.
         * Invalidation happens in qjs_array_buffer_alias_realloc when ref_count reaches 0
         * so surviving aliases keep a stable heap snapshot ID across detach and GC. */
        return;
    }
    if (abuf->shared) {
        /* A SharedArrayBuffer backing store is reference-counted across wrappers and workers.
         * Keep its persistent ID as long as another live SharedArrayBuffer wrapper in this
         * runtime still references the same backing store; invalidate once the last wrapper
         * in this runtime is finalized so a future buffer reusing the address gets a new ID. */
        list_for_each(el, &rt->gc_obj_list)
        {
#ifdef QJS_HYBRID_GC_OVERLAY
            if (el == &rt->hybrid_gc_boundary.node.link)
                continue;
#endif
            JSGCObjectHeader *gp = list_entry(el, JSGCObjectHeader, link);
            if ((const void *)gp == (const void *)p)
                continue;
            if (JS_GC_TYPE(gp) == JS_GC_OBJ_TYPE_JS_OBJECT && JS_REF_COUNT(gp) > 0) {
                const JSObject *other = (const JSObject *)gp;
                if (!other->free_mark && other->class_id == JS_CLASS_SHARED_ARRAY_BUFFER &&
                    other->u.array_buffer && !other->u.array_buffer->detached &&
                    other->u.array_buffer->data == abuf->data) {
                    return;
                }
            }
        }
    }
    qjs_debug_on_heap_entity_free_slow(rt, abuf->data);
}

JS_EXTERN int QJS_DebugGetHeapObjectId(JSRuntime *rt, JSValueConst val, uint64_t *out_id)
{
    QJSDebugHost *host;
    const JSObject *p;
    uint64_t id;

    if (!rt || !out_id)
        return -1;
    *out_id = 0;
    if (JS_VALUE_GET_TAG(val) != JS_TAG_OBJECT)
        return -1;
    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return -1;
#if defined(QJS_TJIT_ARCH_OK)
    if (!host->head.has_heap_ids)
        tjit_flush_pools(rt);
#endif
    p = JS_VALUE_GET_OBJ(val);
    id = qjs_dbg_heap_id_assign(host, p, QJS_HS_KIND_GC_OBJ, p->class_id);
    if (id == 0)
        return -1;
    *out_id = id;
    return 0;
}

JS_EXTERN int QJS_DebugGetHeapObjectById(JSRuntime *rt, JSContext *ctx, uint64_t heap_id,
                                         JSValue *out_val)
{
    QJSDebugHost *host;
    uintptr_t target_ptr = 0;
    uint16_t target_class = 0;
    uint32_t i;
    struct list_head *el;

    if (!rt || !ctx || !out_val || heap_id == 0)
        return -1;
    *out_val = JS_UNDEFINED;
    host = rt->debugger;
    if (!host || !host->heap_id_entries)
        return -1;
    for (i = 0; i < host->heap_id_cap; i++) {
        if (host->heap_id_entries[i].used == 1 &&
            host->heap_id_entries[i].kind == QJS_HS_KIND_GC_OBJ &&
            host->heap_id_entries[i].id == heap_id) {
            target_ptr = host->heap_id_entries[i].ptr;
            target_class = host->heap_id_entries[i].class_id;
            break;
        }
    }
    if (target_ptr == 0)
        return -1;

    /* Verify pointer is still a live JSObject on rt->gc_obj_list (zero UAF). */
    list_for_each(el, &rt->gc_obj_list)
    {
#ifdef QJS_HYBRID_GC_OVERLAY
        if (el == &rt->hybrid_gc_boundary.node.link)
            continue;
#endif
        JSGCObjectHeader *gp = list_entry(el, JSGCObjectHeader, link);
        if ((uintptr_t)gp == target_ptr) {
            if (JS_GC_TYPE(gp) == JS_GC_OBJ_TYPE_JS_OBJECT && JS_REF_COUNT(gp) > 0) {
                JSObject *p = (JSObject *)gp;
                if (p->class_id == target_class && !p->free_mark) {
                    *out_val = JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, p));
                    return 0;
                }
            }
            return -1;
        }
    }
    return -1;
}

/* --- Safepoint CPU Stack Capture (native VM + debug-interp frames) --- */

JS_EXTERN int QJS_DebugCaptureSampleStack(JSRuntime *rt, QJSDebugSampleFrame *out_frames,
                                          uint32_t max_frames, uint32_t *out_count)
{
    QJSDebugSession *s;
    JSStackFrame *sf;
    uint32_t count = 0;

    if (!rt)
        return -1;
    if (out_count)
        *out_count = 0;
    s = qjs_debug_session_active(rt) ? rt->debugger->head.active_session : NULL;
    JSStackFrame *inner_sf = NULL;
    sf = rt->current_stack_frame;
    while (sf) {
        if (JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);
            if (js_class_has_bytecode(p->class_id)) {
#if defined(QJS_TJIT_ARCH_OK)
                JSFunctionBytecode *inl_cb = NULL;
                uint32_t inl_cpc = 0;
                if (qjs_tjit_get_inlined_sample_frame(rt, sf, inner_sf, &inl_cb, &inl_cpc)) {
                    if (out_frames && count < max_frames) {
                        QJSDebugSampleFrame *ifr = &out_frames[count];
                        QJSDebugBytecodeMeta *im = s ? qjs_dbg_find_bc_meta(s, inl_cb) : NULL;
                        int icol = 0, iline = 0;
                        memset(ifr, 0, sizeof(*ifr));
                        if (inl_cb->byte_code_buf && inl_cb->byte_code_len > 0 && inl_cb->realm)
                            iline = find_line_num(inl_cb->realm, inl_cb, inl_cpc, &icol);
                        if (iline > 0) {
                            ifr->line = iline;
                            ifr->col = icol > 0 ? icol : 1;
                        }
                        ifr->func_line = inl_cb->line_num > 0 ? inl_cb->line_num : ifr->line;
                        ifr->func_col = inl_cb->col_num > 0 ? inl_cb->col_num : ifr->col;
                        if (inl_cb->func_name != JS_ATOM_NULL)
                            (void)JS_AtomGetStrRT(rt, ifr->function_name,
                                                  (int)sizeof(ifr->function_name),
                                                  inl_cb->func_name);
                        if (im && im->script_id != 0) {
                            QJSDebugScript *isc = qjs_dbg_find_script(s, im->script_id);
                            ifr->script_id = im->script_id;
                            if (isc && isc->url)
                                snprintf(ifr->url, sizeof(ifr->url), "%s", isc->url);
                        } else if (inl_cb->filename != JS_ATOM_NULL) {
                            char raw_ifn[256];
                            raw_ifn[0] = '\0';
                            (void)JS_AtomGetStrRT(rt, raw_ifn, (int)sizeof(raw_ifn),
                                                  inl_cb->filename);
                            if (raw_ifn[0])
                                (void)QJS_DebugCanonicalizeUrl(raw_ifn, ifr->url, sizeof(ifr->url));
                        }
                    }
                    count++;
                    if (max_frames > 0 && count >= max_frames)
                        break;
                }
#endif
                if (out_frames && count < max_frames) {
                    QJSDebugSampleFrame *fr = &out_frames[count];
                    JSFunctionBytecode *b = p->u.func.function_bytecode;
                    QJSDebugBytecodeMeta *m = s ? qjs_dbg_find_bc_meta(s, b) : NULL;
                    int col = 0;
                    int line = 0;

                    memset(fr, 0, sizeof(*fr));
                    if (sf->cur_pc && b->byte_code_buf && b->byte_code_len > 0 &&
                        sf->cur_pc > b->byte_code_buf &&
                        sf->cur_pc <= b->byte_code_buf + b->byte_code_len && b->realm) {
                        uint32_t pc_off = (uint32_t)(sf->cur_pc - b->byte_code_buf - 1);
                        line = find_line_num(b->realm, b, pc_off, &col);
                    }
                    if (line > 0) {
                        fr->line = line;
                        fr->col = col > 0 ? col : 1;
                    }
                    fr->func_line = b->line_num > 0 ? b->line_num : fr->line;
                    fr->func_col = b->col_num > 0 ? b->col_num : fr->col;
                    if (b->func_name != JS_ATOM_NULL) {
                        (void)JS_AtomGetStrRT(rt, fr->function_name, (int)sizeof(fr->function_name),
                                              b->func_name);
                    }
                    if (m && m->script_id != 0) {
                        QJSDebugScript *sc = qjs_dbg_find_script(s, m->script_id);
                        fr->script_id = m->script_id;
                        if (sc && sc->url)
                            snprintf(fr->url, sizeof(fr->url), "%s", sc->url);
                    } else if (b->filename != JS_ATOM_NULL) {
                        char raw_fn[256];
                        raw_fn[0] = '\0';
                        (void)JS_AtomGetStrRT(rt, raw_fn, (int)sizeof(raw_fn), b->filename);
                        if (raw_fn[0])
                            (void)QJS_DebugCanonicalizeUrl(raw_fn, fr->url, sizeof(fr->url));
                    }
                }
                count++;
                if (max_frames > 0 && count >= max_frames)
                    break;
                inner_sf = sf;
            }
        }
        sf = sf->prev_frame;
    }
    if (out_count)
        *out_count = count;
    return 0;
}

/* --- Read-Only V8 .heapsnapshot Builder & Streaming JSON Serializer --- */

enum {
    QJS_HS_NODE_HIDDEN = 0,
    QJS_HS_NODE_ARRAY = 1,
    QJS_HS_NODE_STRING = 2,
    QJS_HS_NODE_OBJECT = 3,
    QJS_HS_NODE_CODE = 4,
    QJS_HS_NODE_CLOSURE = 5,
    QJS_HS_NODE_REGEXP = 6,
    QJS_HS_NODE_NUMBER = 7,
    QJS_HS_NODE_NATIVE = 8,
    QJS_HS_NODE_SYNTHETIC = 9,
    QJS_HS_NODE_CONS_STRING = 10,
    QJS_HS_NODE_SLICED_STRING = 11,
    QJS_HS_NODE_SYMBOL = 12,
    QJS_HS_NODE_BIGINT = 13,
};

enum {
    QJS_HS_EDGE_CONTEXT = 0,
    QJS_HS_EDGE_ELEMENT = 1,
    QJS_HS_EDGE_PROPERTY = 2,
    QJS_HS_EDGE_INTERNAL = 3,
    QJS_HS_EDGE_HIDDEN = 4,
    QJS_HS_EDGE_SHORTCUT = 5,
    QJS_HS_EDGE_WEAK = 6,
};

#define QJS_HS_NODE_FIELD_COUNT 7u
#define QJS_HS_STR_PREVIEW_MAX 256u
#define QJS_HS_STREAM_CHUNK_SIZE 65536u

typedef struct QjsHsStrEntry {
    char *escaped; /* pre-escaped JSON string contents (without outer quotes) */
    uint32_t len;
    uint64_t hash;
} QjsHsStrEntry;

typedef struct QjsHsNode {
    uint8_t type;
    uint8_t kind;
    uint32_t name_idx;
    uint64_t id;
    uint32_t self_size;
    uint32_t edge_count;
    uint32_t last_edge_from; /* from_node + 1 dedup marker for fallback mark_children */
    const void *ptr;
} QjsHsNode;

typedef struct QjsHsEdge {
    uint32_t from_node;
    uint8_t type;
    uint32_t name_or_index;
    uint32_t to_node;
} QjsHsEdge;

typedef struct QjsHsPtrSlot {
    uintptr_t ptr;
    uint8_t kind;
    uint8_t used;
    uint32_t node_idx;
} QjsHsPtrSlot;

struct QjsHsBuilder {
    JSRuntime *rt;
    QJSDebugHost *host;
    QjsHsMemLedger ledger;
    QJSDebugSnapshotAbortCheckFn should_abort;
    void *abort_opaque;
    uint32_t abort_poll_counter;
    uint8_t capture_numeric;
    uint8_t oom;
    uint8_t aborted;

    /* Pre-escaped deduplicated string table. */
    QjsHsStrEntry *strs;
    uint32_t str_len;
    uint32_t str_cap;
    uint32_t *str_hash_buckets; /* 0 = empty, else index + 1 */
    uint32_t str_hash_cap;

    /* Pointer -> node_idx map (pure C-heap, never touches JS_GC_MARK). */
    QjsHsPtrSlot *ptr_slots;
    uint32_t ptr_len;
    uint32_t ptr_cap;

    /* Nodes & raw edges. */
    QjsHsNode *nodes;
    uint32_t node_len;
    uint32_t node_cap;
    uint64_t next_synth_id;

    QjsHsEdge *edges;
    uint32_t edge_len;
    uint32_t edge_cap;

    /* Current node during fallback mark_children pass. */
    uint32_t cur_mark_from;
    uint32_t str_internal_idx;
};

static QjsHsMemLedger *qjs_hs_active_ledger(QJSDebugHost *host)
{
    if (!host || !host->active_heap_builder)
        return NULL;
    return &host->active_heap_builder->ledger;
}

static int qjs_hs_check_abort(struct QjsHsBuilder *b)
{
    if (!b || b->aborted)
        return 1;
    if (!b->should_abort)
        return 0;
    if ((b->abort_poll_counter++ & 63u) == 0u && b->should_abort(b->abort_opaque)) {
        b->aborted = 1;
        return 1;
    }
    return 0;
}

static uint64_t qjs_hs_fnv1a(const char *s, size_t len)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint8_t)s[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

typedef struct QjsHsEscBuf {
    QjsHsMemLedger *ledger;
    char *data;
    size_t len;
    size_t cap;
    int err;
} QjsHsEscBuf;

static void qjs_hs_eb_put(QjsHsEscBuf *eb, const char *s, size_t n)
{
    if (eb->err || n == 0)
        return;
    if (n > SIZE_MAX - eb->len - 1u) {
        eb->err = 1;
        return;
    }
    {
        size_t need = eb->len + n + 1u;
        if (need > eb->cap) {
            size_t ncap = eb->cap ? eb->cap : 128u;
            char *nd;
            while (ncap < need) {
                if (ncap > SIZE_MAX / 2u) {
                    ncap = need;
                    break;
                }
                ncap *= 2u;
            }
            nd = (char *)qjs_hs_realloc(eb->ledger, eb->data, eb->cap, ncap);
            if (!nd) {
                eb->err = 1;
                return;
            }
            eb->data = nd;
            eb->cap = ncap;
        }
    }
    memcpy(eb->data + eb->len, s, n);
    eb->len += n;
    eb->data[eb->len] = '\0';
}

static void qjs_hs_eb_putc(QjsHsEscBuf *eb, char c)
{
    qjs_hs_eb_put(eb, &c, 1);
}

static void qjs_hs_eb_escape_u16_unit(QjsHsEscBuf *eb, uint16_t u)
{
    char esc[7];
    if (u == '"') {
        qjs_hs_eb_put(eb, "\\\"", 2);
    } else if (u == '\\') {
        qjs_hs_eb_put(eb, "\\\\", 2);
    } else if (u == '\b') {
        qjs_hs_eb_put(eb, "\\b", 2);
    } else if (u == '\f') {
        qjs_hs_eb_put(eb, "\\f", 2);
    } else if (u == '\n') {
        qjs_hs_eb_put(eb, "\\n", 2);
    } else if (u == '\r') {
        qjs_hs_eb_put(eb, "\\r", 2);
    } else if (u == '\t') {
        qjs_hs_eb_put(eb, "\\t", 2);
    } else if (u < 0x20u || (u >= 0xD800u && u <= 0xDFFFu)) {
        snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)u);
        qjs_hs_eb_put(eb, esc, 6);
    } else if (u < 0x80u) {
        qjs_hs_eb_putc(eb, (char)u);
    } else if (u < 0x800u) {
        char utf8[2];
        utf8[0] = (char)(0xC0u | (u >> 6));
        utf8[1] = (char)(0x80u | (u & 0x3Fu));
        qjs_hs_eb_put(eb, utf8, 2);
    } else {
        char utf8[3];
        utf8[0] = (char)(0xE0u | (u >> 12));
        utf8[1] = (char)(0x80u | ((u >> 6) & 0x3Fu));
        utf8[2] = (char)(0x80u | (u & 0x3Fu));
        qjs_hs_eb_put(eb, utf8, 3);
    }
}

static void qjs_hs_eb_escape_utf8(QjsHsEscBuf *eb, const char *s, size_t len)
{
    size_t i = 0;
    while (i < len && !eb->err) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80u) {
            qjs_hs_eb_escape_u16_unit(eb, (uint16_t)c);
            i++;
        } else {
            const uint8_t *p = (const uint8_t *)(s + i);
            const uint8_t *next = p;
            uint32_t cp = utf8_decode_len(p, len - i, &next);
            if (next <= p || cp > 0x10FFFFu) {
                char esc[7];
                snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
                qjs_hs_eb_put(eb, esc, 6);
                i++;
            } else if (cp >= 0xD800u && cp <= 0xDFFFu) {
                qjs_hs_eb_escape_u16_unit(eb, (uint16_t)cp);
                i = (size_t)(next - (const uint8_t *)s);
            } else {
                qjs_hs_eb_put(eb, s + i, (size_t)(next - p));
                i = (size_t)(next - (const uint8_t *)s);
            }
        }
    }
}

static void qjs_hs_eb_escape_jsstring(QjsHsEscBuf *eb, JSString *str, uint32_t max_units)
{
    uint32_t n = str->len;
    uint32_t limit = (max_units > 0 && n > max_units) ? max_units : n;
    uint32_t i;

    if (!str->is_wide_char) {
        const uint8_t *buf = str8(str);
        for (i = 0; i < limit && !eb->err; i++)
            qjs_hs_eb_escape_u16_unit(eb, (uint16_t)buf[i]);
    } else {
        const uint16_t *buf = str16(str);
        for (i = 0; i < limit && !eb->err; i++) {
            uint16_t u = buf[i];
            if (u >= 0xD800u && u <= 0xDBFFu && i + 1 < limit) {
                uint16_t lo = buf[i + 1];
                if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                    uint32_t cp = 0x10000u + (((uint32_t)(u - 0xD800u) << 10) | (lo - 0xDC00u));
                    char utf8[4];
                    utf8[0] = (char)(0xF0u | (cp >> 18));
                    utf8[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
                    utf8[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                    utf8[3] = (char)(0x80u | (cp & 0x3Fu));
                    qjs_hs_eb_put(eb, utf8, 4);
                    i++;
                    continue;
                }
            }
            qjs_hs_eb_escape_u16_unit(eb, u);
        }
    }
    if (n > limit)
        qjs_hs_eb_put(eb, "...", 3);
}

static int qjs_hs_str_rehash(struct QjsHsBuilder *b, uint32_t new_cap)
{
    uint32_t *nb = (uint32_t *)qjs_hs_calloc(&b->ledger, new_cap, sizeof(uint32_t));
    uint32_t i, mask = new_cap - 1u;
    if (!nb) {
        b->oom = 1;
        return -1;
    }
    for (i = 0; i < b->str_len; i++) {
        uint32_t slot = (uint32_t)b->strs[i].hash & mask;
        while (nb[slot] != 0)
            slot = (slot + 1u) & mask;
        nb[slot] = i + 1u;
    }
    qjs_hs_free(&b->ledger, b->str_hash_buckets, (size_t)b->str_hash_cap * sizeof(uint32_t));
    b->str_hash_buckets = nb;
    b->str_hash_cap = new_cap;
    return 0;
}

static uint32_t qjs_hs_intern_escaped(struct QjsHsBuilder *b, const char *esc, size_t len)
{
    uint64_t h;
    uint32_t mask, slot;
    char *copy;

    if (b->oom || b->aborted)
        return 0;
    if (!esc) {
        esc = "";
        len = 0;
    }
    h = qjs_hs_fnv1a(esc, len);
    if (b->str_hash_cap == 0 ||
        ((uint64_t)b->str_len + 1u) * 10u >= (uint64_t)b->str_hash_cap * 7u) {
        uint32_t ncap;
        if (qjs_hs_grow_u32_cap(b->str_hash_cap, 512u, sizeof(uint32_t), &ncap) < 0 ||
            qjs_hs_str_rehash(b, ncap) < 0) {
            b->oom = 1;
            return 0;
        }
    }
    mask = b->str_hash_cap - 1u;
    slot = (uint32_t)h & mask;
    while (b->str_hash_buckets[slot] != 0) {
        uint32_t idx = b->str_hash_buckets[slot] - 1u;
        if (b->strs[idx].hash == h && b->strs[idx].len == (uint32_t)len &&
            (len == 0 || memcmp(b->strs[idx].escaped, esc, len) == 0)) {
            return idx;
        }
        slot = (slot + 1u) & mask;
    }
    if (b->str_len == b->str_cap) {
        uint32_t ncap;
        QjsHsStrEntry *ns;
        if (qjs_hs_grow_u32_cap(b->str_cap, 256u, sizeof(*ns), &ncap) < 0) {
            b->oom = 1;
            return 0;
        }
        ns = (QjsHsStrEntry *)qjs_hs_realloc(&b->ledger, b->strs, (size_t)b->str_cap * sizeof(*ns),
                                             (size_t)ncap * sizeof(*ns));
        if (!ns) {
            b->oom = 1;
            return 0;
        }
        b->strs = ns;
        b->str_cap = ncap;
    }
    copy = qjs_hs_strdup_len(&b->ledger, esc, len);
    if (!copy) {
        b->oom = 1;
        return 0;
    }
    {
        uint32_t idx = b->str_len++;
        b->strs[idx].escaped = copy;
        b->strs[idx].len = (uint32_t)len;
        b->strs[idx].hash = h;
        b->str_hash_buckets[slot] = idx + 1u;
        return idx;
    }
}

static uint32_t qjs_hs_intern_cstr(struct QjsHsBuilder *b, const char *s)
{
    QjsHsEscBuf eb;
    uint32_t idx;
    if (!s || !s[0])
        return 0;
    memset(&eb, 0, sizeof(eb));
    eb.ledger = &b->ledger;
    qjs_hs_eb_escape_utf8(&eb, s, strlen(s));
    if (eb.err) {
        qjs_hs_free(&b->ledger, eb.data, eb.cap);
        b->oom = 1;
        return 0;
    }
    idx = qjs_hs_intern_escaped(b, eb.data ? eb.data : "", eb.len);
    qjs_hs_free(&b->ledger, eb.data, eb.cap);
    return idx;
}

static uint32_t qjs_hs_intern_jsstring(struct QjsHsBuilder *b, JSString *str, uint32_t max_units)
{
    QjsHsEscBuf eb;
    uint32_t idx;
    if (!str || str->len == 0)
        return 0;
    memset(&eb, 0, sizeof(eb));
    eb.ledger = &b->ledger;
    qjs_hs_eb_escape_jsstring(&eb, str, max_units);
    if (eb.err) {
        qjs_hs_free(&b->ledger, eb.data, eb.cap);
        b->oom = 1;
        return 0;
    }
    idx = qjs_hs_intern_escaped(b, eb.data ? eb.data : "", eb.len);
    qjs_hs_free(&b->ledger, eb.data, eb.cap);
    return idx;
}

static uint32_t qjs_hs_intern_atom(struct QjsHsBuilder *b, JSAtom atom)
{
    JSRuntime *rt = b->rt;
    if (atom == JS_ATOM_NULL)
        return 0;
    if (__JS_AtomIsTaggedInt(atom)) {
        char num[32];
        snprintf(num, sizeof(num), "%u", (unsigned int)__JS_AtomToUInt32(atom));
        return qjs_hs_intern_cstr(b, num);
    }
    if (atom < rt->atom_size) {
        JSAtomStruct *p = rt->atom_array[atom];
        if (p && !atom_is_free(p)) {
            if (p->atom_type == JS_ATOM_TYPE_SYMBOL || p->atom_type == JS_ATOM_TYPE_GLOBAL_SYMBOL ||
                p->atom_type == JS_ATOM_TYPE_PRIVATE) {
                QjsHsEscBuf eb;
                uint32_t idx;
                memset(&eb, 0, sizeof(eb));
                eb.ledger = &b->ledger;
                qjs_hs_eb_put(&eb, "Symbol(", 7);
                if (p->len > 0)
                    qjs_hs_eb_escape_jsstring(&eb, p, QJS_HS_STR_PREVIEW_MAX);
                qjs_hs_eb_putc(&eb, ')');
                if (eb.err) {
                    qjs_hs_free(&b->ledger, eb.data, eb.cap);
                    b->oom = 1;
                    return 0;
                }
                idx = qjs_hs_intern_escaped(b, eb.data ? eb.data : "", eb.len);
                qjs_hs_free(&b->ledger, eb.data, eb.cap);
                return idx;
            }
            return qjs_hs_intern_jsstring(b, p, QJS_HS_STR_PREVIEW_MAX);
        }
    }
    return 0;
}

static int qjs_hs_ptr_rehash(struct QjsHsBuilder *b, uint32_t new_cap)
{
    QjsHsPtrSlot *ns = (QjsHsPtrSlot *)qjs_hs_calloc(&b->ledger, new_cap, sizeof(*ns));
    uint32_t i, mask = new_cap - 1u;
    if (!ns) {
        b->oom = 1;
        return -1;
    }
    for (i = 0; i < b->ptr_cap; i++) {
        if (!b->ptr_slots[i].used)
            continue;
        uint64_t hk =
            qjs_hs_hash_u64((uint64_t)b->ptr_slots[i].ptr ^ ((uint64_t)b->ptr_slots[i].kind << 56));
        uint32_t slot = (uint32_t)hk & mask;
        while (ns[slot].used)
            slot = (slot + 1u) & mask;
        ns[slot] = b->ptr_slots[i];
    }
    qjs_hs_free(&b->ledger, b->ptr_slots, (size_t)b->ptr_cap * sizeof(*ns));
    b->ptr_slots = ns;
    b->ptr_cap = new_cap;
    return 0;
}

static int qjs_hs_ptr_find(const struct QjsHsBuilder *b, const void *ptr, uint8_t kind,
                           uint32_t *out_idx)
{
    uint32_t mask, slot;
    uint64_t hk;
    if (!b->ptr_cap || !ptr)
        return 0;
    mask = b->ptr_cap - 1u;
    hk = qjs_hs_hash_u64((uint64_t)(uintptr_t)ptr ^ ((uint64_t)kind << 56));
    slot = (uint32_t)hk & mask;
    while (b->ptr_slots[slot].used) {
        if (b->ptr_slots[slot].ptr == (uintptr_t)ptr && b->ptr_slots[slot].kind == kind) {
            *out_idx = b->ptr_slots[slot].node_idx;
            return 1;
        }
        slot = (slot + 1u) & mask;
    }
    return 0;
}

static void qjs_hs_ptr_insert(struct QjsHsBuilder *b, const void *ptr, uint8_t kind,
                              uint32_t node_idx)
{
    uint32_t mask, slot;
    uint64_t hk;
    if (b->oom || !ptr)
        return;
    if (b->ptr_cap == 0 || ((uint64_t)b->ptr_len + 1u) * 10u >= (uint64_t)b->ptr_cap * 7u) {
        uint32_t ncap;
        if (qjs_hs_grow_u32_cap(b->ptr_cap, 1024u, sizeof(*b->ptr_slots), &ncap) < 0 ||
            qjs_hs_ptr_rehash(b, ncap) < 0) {
            b->oom = 1;
            return;
        }
    }
    mask = b->ptr_cap - 1u;
    hk = qjs_hs_hash_u64((uint64_t)(uintptr_t)ptr ^ ((uint64_t)kind << 56));
    slot = (uint32_t)hk & mask;
    while (b->ptr_slots[slot].used) {
        if (b->ptr_slots[slot].ptr == (uintptr_t)ptr && b->ptr_slots[slot].kind == kind)
            return;
        slot = (slot + 1u) & mask;
    }
    b->ptr_slots[slot].ptr = (uintptr_t)ptr;
    b->ptr_slots[slot].kind = kind;
    b->ptr_slots[slot].used = 1;
    b->ptr_slots[slot].node_idx = node_idx;
    b->ptr_len++;
}

static uint32_t qjs_hs_add_node(struct QjsHsBuilder *b, uint8_t type, uint8_t kind,
                                uint32_t name_idx, uint64_t id, uint32_t self_size, const void *ptr)
{
    uint32_t idx;
    if (b->oom || b->aborted)
        return UINT32_MAX;
    if (b->node_len == b->node_cap) {
        uint32_t ncap;
        QjsHsNode *nn;
        if (qjs_hs_grow_u32_cap(b->node_cap, 512u, sizeof(*nn), &ncap) < 0) {
            b->oom = 1;
            return UINT32_MAX;
        }
        nn = (QjsHsNode *)qjs_hs_realloc(&b->ledger, b->nodes, (size_t)b->node_cap * sizeof(*nn),
                                         (size_t)ncap * sizeof(*nn));
        if (!nn) {
            b->oom = 1;
            return UINT32_MAX;
        }
        b->nodes = nn;
        b->node_cap = ncap;
    }
    idx = b->node_len++;
    memset(&b->nodes[idx], 0, sizeof(b->nodes[idx]));
    b->nodes[idx].type = type;
    b->nodes[idx].kind = kind;
    b->nodes[idx].name_idx = name_idx;
    b->nodes[idx].id = id;
    b->nodes[idx].self_size = self_size;
    b->nodes[idx].ptr = ptr;
    if (ptr)
        qjs_hs_ptr_insert(b, ptr, kind, idx);
    return idx;
}

static uint32_t qjs_hs_add_synthetic(struct QjsHsBuilder *b, const char *name, uint64_t fixed_id)
{
    uint64_t id = fixed_id ? fixed_id : b->next_synth_id;
    if (!fixed_id)
        b->next_synth_id += 2u;
    return qjs_hs_add_node(b, QJS_HS_NODE_SYNTHETIC, QJS_HS_KIND_SYNTHETIC,
                           qjs_hs_intern_cstr(b, name), id, 0, NULL);
}

static void qjs_hs_add_edge(struct QjsHsBuilder *b, uint32_t from_node, uint8_t edge_type,
                            uint32_t name_or_index, uint32_t to_node)
{
    QjsHsEdge *e;
    if (b->oom || b->aborted || from_node >= b->node_len || to_node >= b->node_len)
        return;
    if (b->edge_len == b->edge_cap) {
        uint32_t ncap;
        QjsHsEdge *ne;
        if (qjs_hs_grow_u32_cap(b->edge_cap, 1024u, sizeof(*ne), &ncap) < 0) {
            b->oom = 1;
            return;
        }
        ne = (QjsHsEdge *)qjs_hs_realloc(&b->ledger, b->edges, (size_t)b->edge_cap * sizeof(*ne),
                                         (size_t)ncap * sizeof(*ne));
        if (!ne) {
            b->oom = 1;
            return;
        }
        b->edges = ne;
        b->edge_cap = ncap;
    }
    e = &b->edges[b->edge_len++];
    e->from_node = from_node;
    e->type = edge_type;
    e->name_or_index = name_or_index;
    e->to_node = to_node;
    b->nodes[from_node].edge_count++;
    b->nodes[to_node].last_edge_from = from_node + 1u;
}

static int qjs_hs_shape_has_strong_proto(const JSShape *sh)
{
    if (!sh || !sh->proto)
        return 0;
#ifdef QJS_PROPERTY_IC
    if (sh->is_hashed & JS_IC_PROTO_WEAK)
        return 0;
#endif
    return 1;
}

static uint32_t qjs_hs_object_name_idx(struct QjsHsBuilder *b, JSObject *p)
{
    JSRuntime *rt = b->rt;
    if (js_class_has_bytecode(p->class_id)) {
        JSFunctionBytecode *bc = p->u.func.function_bytecode;
        if (bc && bc->func_name != JS_ATOM_NULL)
            return qjs_hs_intern_atom(b, bc->func_name);
        return qjs_hs_intern_cstr(b, "(anonymous)");
    }
    if ((p->class_id == JS_CLASS_C_FUNCTION || p->class_id == JS_CLASS_C_FUNCTION_DATA ||
         p->class_id == JS_CLASS_C_CLOSURE || p->class_id == JS_CLASS_BOUND_FUNCTION) &&
        p->shape && p->prop) {
        JSShape *fsh = p->shape;
        JSShapeProperty *prs = get_shape_prop(fsh);
        int i;
        for (i = 0; i < fsh->prop_count; i++) {
            if (prs[i].atom == JS_ATOM_name && !(prs[i].flags & JS_PROP_TMASK)) {
                JSValueConst nv = p->prop[i].u.value;
                if (JS_VALUE_GET_TAG(nv) == JS_TAG_STRING) {
                    JSString *ns = JS_VALUE_GET_STRING(nv);
                    if (ns && ns->len > 0)
                        return qjs_hs_intern_jsstring(b, ns, QJS_HS_STR_PREVIEW_MAX);
                }
                break;
            }
        }
    }
    if (p->class_id == JS_CLASS_REGEXP && p->u.regexp.pattern) {
        return qjs_hs_intern_jsstring(b, p->u.regexp.pattern, QJS_HS_STR_PREVIEW_MAX);
    }
    if (p->class_id == JS_CLASS_OBJECT && qjs_hs_shape_has_strong_proto(p->shape)) {
        JSObject *proto = p->shape->proto;
        if (proto && proto->shape && proto->prop && !proto->free_mark) {
            JSShape *psh = proto->shape;
            JSShapeProperty *prs = get_shape_prop(psh);
            int i;
            for (i = 0; i < psh->prop_count; i++) {
                if (prs[i].atom == JS_ATOM_constructor && !(prs[i].flags & JS_PROP_TMASK)) {
                    JSValueConst cv = proto->prop[i].u.value;
                    if (JS_VALUE_GET_TAG(cv) == JS_TAG_OBJECT) {
                        JSObject *ctor = JS_VALUE_GET_OBJ(cv);
                        if (js_class_has_bytecode(ctor->class_id) &&
                            ctor->u.func.function_bytecode &&
                            ctor->u.func.function_bytecode->func_name != JS_ATOM_NULL) {
                            return qjs_hs_intern_atom(b, ctor->u.func.function_bytecode->func_name);
                        }
                    }
                    break;
                }
            }
        }
    }
    if (p->class_id < rt->class_count && rt->class_array[p->class_id].class_name != JS_ATOM_NULL)
        return qjs_hs_intern_atom(b, rt->class_array[p->class_id].class_name);
    return qjs_hs_intern_cstr(b, "Object");
}

static uint8_t qjs_hs_object_node_type(const JSObject *p)
{
    if (p->class_id == JS_CLASS_ARRAY)
        return QJS_HS_NODE_ARRAY;
    if (js_class_has_bytecode(p->class_id) || p->class_id == JS_CLASS_C_FUNCTION ||
        p->class_id == JS_CLASS_C_FUNCTION_DATA || p->class_id == JS_CLASS_C_CLOSURE ||
        p->class_id == JS_CLASS_BOUND_FUNCTION)
        return QJS_HS_NODE_CLOSURE;
    if (p->class_id == JS_CLASS_REGEXP)
        return QJS_HS_NODE_REGEXP;
    return QJS_HS_NODE_OBJECT;
}

static uint32_t qjs_hs_object_self_size(const JSObject *p)
{
    size_t sz = sizeof(JSObject);
    if (p->prop && p->shape)
        sz += (size_t)p->shape->prop_size * sizeof(JSProperty);
    switch (p->class_id) {
    case JS_CLASS_ARRAY:
    case JS_CLASS_ARGUMENTS:
        if (p->fast_array && p->u.array.u.values)
            sz += (size_t)p->u.array.count * sizeof(JSValue);
        break;
    case JS_CLASS_MAPPED_ARGUMENTS:
        if (p->fast_array && p->u.array.u.var_refs)
            sz += (size_t)p->u.array.count * sizeof(JSVarRef *);
        break;
    case JS_CLASS_BYTECODE_FUNCTION:
    case JS_CLASS_GENERATOR_FUNCTION:
    case JS_CLASS_ASYNC_FUNCTION:
    case JS_CLASS_ASYNC_GENERATOR_FUNCTION:
        if (p->u.func.var_refs && p->u.func.function_bytecode)
            sz += (size_t)p->u.func.function_bytecode->closure_var_count * sizeof(JSVarRef *);
        break;
    case JS_CLASS_BOUND_FUNCTION:
        if (p->u.bound_function)
            sz += sizeof(JSBoundFunction) + (size_t)p->u.bound_function->argc * sizeof(JSValue);
        break;
    case JS_CLASS_MAP:
    case JS_CLASS_SET:
    case JS_CLASS_WEAKMAP:
    case JS_CLASS_WEAKSET:
        if (p->u.map_state) {
            sz += sizeof(JSMapState) +
#ifdef QJS_BASELINE_JIT
                  (p->u.map_state->hash_table != p->u.map_state->inline_buckets
                       ? (size_t)p->u.map_state->hash_size * sizeof(struct list_head)
                       : 0) +
#else
                  (size_t)p->u.map_state->hash_size * sizeof(struct list_head) +
#endif
                  (size_t)p->u.map_state->record_count * sizeof(JSMapRecord);
        }
        break;
    case JS_CLASS_ARRAY_BUFFER:
    case JS_CLASS_SHARED_ARRAY_BUFFER:
        if (p->u.array_buffer)
            sz += sizeof(JSArrayBuffer);
        break;
    case JS_CLASS_PROXY:
        if (p->u.proxy_data)
            sz += sizeof(JSProxyData);
        break;
    default:
        break;
    }
    return (sz > UINT32_MAX) ? UINT32_MAX : (uint32_t)sz;
}

static uint32_t qjs_hs_ensure_gc_obj(struct QjsHsBuilder *b, JSGCObjectHeader *gp)
{
    uint32_t idx;
    uint8_t node_type = QJS_HS_NODE_HIDDEN;
    uint32_t name_idx = 0;
    uint32_t self_size = 0;
    uint64_t id = 0;

    if (!gp || b->oom)
        return UINT32_MAX;
    if (qjs_hs_ptr_find(b, gp, QJS_HS_KIND_GC_OBJ, &idx))
        return idx;

    switch (JS_GC_TYPE(gp)) {
    case JS_GC_OBJ_TYPE_JS_OBJECT: {
        JSObject *p = (JSObject *)gp;
        node_type = qjs_hs_object_node_type(p);
        name_idx = qjs_hs_object_name_idx(b, p);
        self_size = qjs_hs_object_self_size(p);
        id = qjs_dbg_heap_id_assign(b->host, p, QJS_HS_KIND_GC_OBJ, p->class_id);
        break;
    }
    case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE: {
        JSFunctionBytecode *bc = (JSFunctionBytecode *)gp;
        size_t sz = sizeof(JSFunctionBytecode) + (size_t)bc->byte_code_len +
                    (size_t)bc->cpool_count * sizeof(JSValue) +
                    (size_t)bc->closure_var_count * sizeof(JSClosureVar) +
                    (qjs_lazy_pc2line_is_borrowed(bc) ? 0u : (size_t)bc->pc2line_len);
        if (bc->source) {
#ifdef QJS_SHARED_SOURCE_OVERLAY
            if (!js_source_is_immutable(b->rt, bc->source) &&
                !js_shared_source_find(b->rt, bc->source))
                sz += (size_t)bc->source_len;
#else
            sz += (size_t)bc->source_len;
#endif
        }
        if (bc->vardefs)
            sz += (size_t)(bc->arg_count + bc->var_count) * sizeof(JSVarDef);
        node_type = QJS_HS_NODE_CODE;
        name_idx = (bc->func_name != JS_ATOM_NULL) ? qjs_hs_intern_atom(b, bc->func_name)
                                                   : qjs_hs_intern_cstr(b, "(bytecode)");
        self_size = (sz > UINT32_MAX) ? UINT32_MAX : (uint32_t)sz;
        break;
    }
    case JS_GC_OBJ_TYPE_SHAPE: {
        JSShape *sh = (JSShape *)gp;
        size_t sz = get_shape_size((int)(sh->prop_hash_mask + 1u), sh->prop_size);
        node_type = QJS_HS_NODE_HIDDEN;
        name_idx = qjs_hs_intern_cstr(b, "system / Map");
        self_size = (sz > UINT32_MAX) ? UINT32_MAX : (uint32_t)sz;
        break;
    }
    case JS_GC_OBJ_TYPE_VAR_REF:
        node_type = QJS_HS_NODE_HIDDEN;
        name_idx = qjs_hs_intern_cstr(b, "system / ContextCell");
        self_size = (uint32_t)sizeof(JSVarRef);
        break;
    case JS_GC_OBJ_TYPE_ASYNC_FUNCTION:
        node_type = QJS_HS_NODE_HIDDEN;
        name_idx = qjs_hs_intern_cstr(b, "system / AsyncFunctionState");
        self_size = (uint32_t)sizeof(JSAsyncFunctionData);
        break;
    case JS_GC_OBJ_TYPE_JS_CONTEXT: {
        size_t sz = sizeof(JSContext) + (size_t)b->rt->class_count * sizeof(JSValue);
        node_type = QJS_HS_NODE_NATIVE;
        name_idx = qjs_hs_intern_cstr(b, "JSContext");
        self_size = (sz > UINT32_MAX) ? UINT32_MAX : (uint32_t)sz;
        break;
    }
    default:
        node_type = QJS_HS_NODE_HIDDEN;
        name_idx = qjs_hs_intern_cstr(b, "system / GCObject");
        self_size = (uint32_t)sizeof(JSGCObjectHeader);
        break;
    }

    if (id == 0) {
        id = qjs_dbg_heap_id_assign(b->host, gp, QJS_HS_KIND_GC_INTERNAL, (uint16_t)JS_GC_TYPE(gp));
    }
    if (id == 0) {
        b->oom = 1;
        return UINT32_MAX;
    }
    return qjs_hs_add_node(b, node_type, QJS_HS_KIND_GC_OBJ, name_idx, id, self_size, gp);
}

static uint32_t qjs_hs_ensure_string(struct QjsHsBuilder *b, JSString *str)
{
    uint32_t idx;
    uint8_t ntype = QJS_HS_NODE_STRING;
    uint32_t sz;
    uint64_t id;

    if (!str || b->oom)
        return UINT32_MAX;
    if (qjs_hs_ptr_find(b, str, QJS_HS_KIND_STRING, &idx))
        return idx;

    if (str->kind == JS_STRING_KIND_SLICE) {
        ntype = QJS_HS_NODE_SLICED_STRING;
        sz = (uint32_t)(sizeof(JSString) + sizeof(JSStringSlice));
    } else if (str->kind == JS_STRING_KIND_INDIRECT) {
        sz =
            (uint32_t)(sizeof(JSString) + sizeof(void *) + ((size_t)str->len << str->is_wide_char));
    } else {
        sz = (uint32_t)(sizeof(JSString) + ((size_t)str->len << str->is_wide_char) +
                        (str->is_wide_char ? 0u : 1u));
    }
    id = qjs_dbg_heap_id_assign(b->host, str, QJS_HS_KIND_STRING, 0);
    if (id == 0) {
        b->oom = 1;
        return UINT32_MAX;
    }
    return qjs_hs_add_node(b, ntype, QJS_HS_KIND_STRING,
                           qjs_hs_intern_jsstring(b, str, QJS_HS_STR_PREVIEW_MAX), id, sz, str);
}

static uint32_t qjs_hs_ensure_rope(struct QjsHsBuilder *b, JSStringRope *rope)
{
    uint32_t idx;
    uint64_t id;
    if (!rope || b->oom)
        return UINT32_MAX;
    if (qjs_hs_ptr_find(b, rope, QJS_HS_KIND_ROPE, &idx))
        return idx;
    id = qjs_dbg_heap_id_assign(b->host, rope, QJS_HS_KIND_ROPE, 0);
    if (id == 0) {
        b->oom = 1;
        return UINT32_MAX;
    }
    return qjs_hs_add_node(b, QJS_HS_NODE_CONS_STRING, QJS_HS_KIND_ROPE,
                           qjs_hs_intern_cstr(b, "(concatenated string)"), id,
                           (uint32_t)sizeof(JSStringRope), rope);
}

static uint32_t qjs_hs_ensure_bigint(struct QjsHsBuilder *b, JSBigInt *bi)
{
    uint32_t idx;
    uint32_t sz;
    uint64_t id;
    if (!bi || b->oom)
        return UINT32_MAX;
    if (qjs_hs_ptr_find(b, bi, QJS_HS_KIND_BIGINT, &idx))
        return idx;
    sz = (uint32_t)(sizeof(JSBigInt) + (size_t)bi->len * sizeof(js_limb_t));
    id = qjs_dbg_heap_id_assign(b->host, bi, QJS_HS_KIND_BIGINT, 0);
    if (id == 0) {
        b->oom = 1;
        return UINT32_MAX;
    }
    return qjs_hs_add_node(b, QJS_HS_NODE_BIGINT, QJS_HS_KIND_BIGINT,
                           qjs_hs_intern_cstr(b, "BigInt"), id, sz, bi);
}

static uint32_t qjs_hs_ensure_symbol(struct QjsHsBuilder *b, JSAtomStruct *sym)
{
    uint32_t idx;
    uint32_t sz;
    uint64_t id;
    QjsHsEscBuf eb;
    uint32_t name_idx;

    if (!sym || b->oom)
        return UINT32_MAX;
    if (qjs_hs_ptr_find(b, sym, QJS_HS_KIND_SYMBOL, &idx))
        return idx;
    memset(&eb, 0, sizeof(eb));
    eb.ledger = &b->ledger;
    qjs_hs_eb_put(&eb, "Symbol(", 7);
    if (sym->len > 0)
        qjs_hs_eb_escape_jsstring(&eb, sym, QJS_HS_STR_PREVIEW_MAX);
    qjs_hs_eb_putc(&eb, ')');
    if (eb.err)
        b->oom = 1;
    name_idx = eb.err ? 0 : qjs_hs_intern_escaped(b, eb.data ? eb.data : "", eb.len);
    qjs_hs_free(&b->ledger, eb.data, eb.cap);
    sz = (uint32_t)(sizeof(JSString) + ((size_t)sym->len << sym->is_wide_char));
    id = qjs_dbg_heap_id_assign(b->host, sym, QJS_HS_KIND_SYMBOL, 0);
    if (id == 0) {
        b->oom = 1;
        return UINT32_MAX;
    }
    return qjs_hs_add_node(b, QJS_HS_NODE_SYMBOL, QJS_HS_KIND_SYMBOL, name_idx, id, sz, sym);
}

#ifdef QJS_SHARED_SOURCE_OVERLAY
static uint32_t qjs_hs_ensure_shared_source(struct QjsHsBuilder *b, QJSSharedSource *sh)
{
    uint32_t idx;
    uint64_t id;
    size_t sz;

    if (!sh || b->oom)
        return UINT32_MAX;
    if (qjs_hs_ptr_find(b, sh, QJS_HS_KIND_SHARED_SOURCE, &idx))
        return idx;
    sz = sizeof(QJSSharedSource) + (size_t)sh->len + 1u;
    id = qjs_dbg_heap_id_assign(b->host, sh, QJS_HS_KIND_SHARED_SOURCE, 0);
    if (id == 0) {
        b->oom = 1;
        return UINT32_MAX;
    }
    return qjs_hs_add_node(b, QJS_HS_NODE_HIDDEN, QJS_HS_KIND_SHARED_SOURCE,
                           qjs_hs_intern_cstr(b, "system / SharedSource"), id,
                           (sz > UINT32_MAX) ? UINT32_MAX : (uint32_t)sz, sh);
}
#endif

static uint32_t qjs_hs_value_to_node(struct QjsHsBuilder *b, JSValueConst val)
{
    int tag = JS_VALUE_GET_NORM_TAG(val);
    switch (tag) {
    case JS_TAG_OBJECT:
    case JS_TAG_FUNCTION_BYTECODE:
        return qjs_hs_ensure_gc_obj(b, (JSGCObjectHeader *)JS_VALUE_GET_PTR(val));
    case JS_TAG_STRING:
        return qjs_hs_ensure_string(b, JS_VALUE_GET_STRING(val));
    case JS_TAG_STRING_ROPE:
        return qjs_hs_ensure_rope(b, JS_VALUE_GET_STRING_ROPE(val));
    case JS_TAG_BIG_INT:
        return qjs_hs_ensure_bigint(b, (JSBigInt *)JS_VALUE_GET_PTR(val));
    case JS_TAG_SYMBOL:
        return qjs_hs_ensure_symbol(b, (JSAtomStruct *)JS_VALUE_GET_PTR(val));
    case JS_TAG_INT:
        if (b->capture_numeric) {
            char buf[32];
            uint64_t id = b->next_synth_id;
            b->next_synth_id += 2u;
            snprintf(buf, sizeof(buf), "%d", JS_VALUE_GET_INT(val));
            return qjs_hs_add_node(b, QJS_HS_NODE_NUMBER, QJS_HS_KIND_NUMBER,
                                   qjs_hs_intern_cstr(b, buf), id, 0, NULL);
        }
        return UINT32_MAX;
    case JS_TAG_FLOAT64:
        if (b->capture_numeric) {
            char buf[64];
            JSDTOATempMem dtoa_mem;
            uint64_t id = b->next_synth_id;
            b->next_synth_id += 2u;
            js_dtoa(buf, JS_VALUE_GET_FLOAT64(val), 10, 0, JS_DTOA_FORMAT_FREE | JS_DTOA_MINUS_ZERO,
                    &dtoa_mem);
            return qjs_hs_add_node(b, QJS_HS_NODE_NUMBER, QJS_HS_KIND_NUMBER,
                                   qjs_hs_intern_cstr(b, buf), id, 0, NULL);
        }
        return UINT32_MAX;
    case JS_TAG_SHORT_BIG_INT:
        if (b->capture_numeric) {
            char buf[32];
            uint64_t id = b->next_synth_id;
            b->next_synth_id += 2u;
            snprintf(buf, sizeof(buf), "%dn", (int)JS_VALUE_GET_SHORT_BIG_INT(val));
            return qjs_hs_add_node(b, QJS_HS_NODE_BIGINT, QJS_HS_KIND_NUMBER,
                                   qjs_hs_intern_cstr(b, buf), id, 0, NULL);
        }
        return UINT32_MAX;
    default:
        return UINT32_MAX;
    }
}

static void qjs_hs_add_val_edge(struct QjsHsBuilder *b, uint32_t from_node, uint8_t edge_type,
                                uint32_t name_or_index, JSValueConst val)
{
    uint32_t to_node = qjs_hs_value_to_node(b, val);
    if (to_node != UINT32_MAX)
        qjs_hs_add_edge(b, from_node, edge_type, name_or_index, to_node);
}

static void qjs_hs_fallback_mark(JSRuntime *rt, JSGCObjectHeader *child)
{
    struct QjsHsBuilder *b;
    uint32_t to_node;
    if (!rt || !rt->debugger || !child)
        return;
    b = rt->debugger->active_heap_builder;
    if (!b || b->oom)
        return;
    to_node = qjs_hs_ensure_gc_obj(b, child);
    if (to_node == UINT32_MAX)
        return;
    if (b->nodes[to_node].last_edge_from != b->cur_mark_from + 1u)
        qjs_hs_add_edge(b, b->cur_mark_from, QJS_HS_EDGE_INTERNAL, b->str_internal_idx, to_node);
}

static void qjs_hs_extract_object_edges(struct QjsHsBuilder *b, uint32_t from_idx, JSObject *p)
{
    JSShape *sh = p->shape;
    int i;

    if (sh) {
        uint32_t sh_node = qjs_hs_ensure_gc_obj(b, &sh->header);
        if (sh_node != UINT32_MAX)
            qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "map"),
                            sh_node);
        if (qjs_hs_shape_has_strong_proto(sh)) {
            uint32_t proto_node = qjs_hs_ensure_gc_obj(b, &sh->proto->header);
            if (proto_node != UINT32_MAX)
                qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                qjs_hs_intern_cstr(b, "__proto__"), proto_node);
        }
        if (p->prop) {
            JSShapeProperty *prs = get_shape_prop(sh);
            for (i = 0; i < sh->prop_count; i++) {
                JSProperty *pr = &p->prop[i];
                JSAtom atom = prs[i].atom;
                uint8_t ptype;
                if (atom == JS_ATOM_NULL)
                    continue;
                ptype = (uint8_t)(prs[i].flags & JS_PROP_TMASK);
                if (ptype == 0) {
                    if (__JS_AtomIsTaggedInt(atom)) {
                        qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_ELEMENT,
                                            __JS_AtomToUInt32(atom), pr->u.value);
                    } else {
                        qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_PROPERTY,
                                            qjs_hs_intern_atom(b, atom), pr->u.value);
                    }
                } else if (ptype == JS_PROP_GETSET) {
                    if (pr->u.getset.getter) {
                        uint32_t gn = qjs_hs_ensure_gc_obj(b, &pr->u.getset.getter->header);
                        if (gn != UINT32_MAX)
                            qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                            qjs_hs_intern_atom(b, atom), gn);
                    }
                    if (pr->u.getset.setter) {
                        uint32_t sn = qjs_hs_ensure_gc_obj(b, &pr->u.getset.setter->header);
                        if (sn != UINT32_MAX)
                            qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                            qjs_hs_intern_atom(b, atom), sn);
                    }
                } else if (ptype == JS_PROP_VARREF && pr->u.var_ref) {
                    JSVarRef *vr = pr->u.var_ref;
                    uint32_t ename = qjs_hs_intern_atom(b, atom);
                    if (vr->is_detached || vr->is_coro) {
                        uint32_t vn = qjs_hs_ensure_gc_obj(b, &vr->header);
                        if (vn != UINT32_MAX)
                            qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_PROPERTY, ename, vn);
                    } else if (vr->pvalue) {
                        qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_PROPERTY, ename, *vr->pvalue);
                    }
                }
            }
        }
    }

    switch (p->class_id) {
    case JS_CLASS_ARRAY:
    case JS_CLASS_ARGUMENTS:
        if (p->fast_array && p->u.array.u.values) {
            uint32_t k;
            for (k = 0; k < p->u.array.count; k++)
                qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_ELEMENT, k, p->u.array.u.values[k]);
        }
        break;
    case JS_CLASS_MAPPED_ARGUMENTS:
        if (p->fast_array && p->u.array.u.var_refs) {
            uint32_t k;
            for (k = 0; k < p->u.array.count; k++) {
                JSVarRef *vr = p->u.array.u.var_refs[k];
                if (!vr)
                    continue;
                if (vr->is_detached || vr->is_coro) {
                    uint32_t vn = qjs_hs_ensure_gc_obj(b, &vr->header);
                    if (vn != UINT32_MAX)
                        qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_ELEMENT, k, vn);
                } else if (vr->pvalue) {
                    qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_ELEMENT, k, *vr->pvalue);
                }
            }
        }
        break;
    case JS_CLASS_BYTECODE_FUNCTION:
    case JS_CLASS_GENERATOR_FUNCTION:
    case JS_CLASS_ASYNC_FUNCTION:
    case JS_CLASS_ASYNC_GENERATOR_FUNCTION: {
        JSFunctionBytecode *bc = p->u.func.function_bytecode;
        if (bc) {
            uint32_t bn = qjs_hs_ensure_gc_obj(b, &bc->header);
            if (bn != UINT32_MAX)
                qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "shared"),
                                bn);
            if (p->u.func.home_object) {
                uint32_t hn = qjs_hs_ensure_gc_obj(b, &p->u.func.home_object->header);
                if (hn != UINT32_MAX)
                    qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                    qjs_hs_intern_cstr(b, "home_object"), hn);
            }
            if (p->u.func.var_refs) {
                uint16_t k;
                for (k = 0; k < bc->closure_var_count; k++) {
                    JSVarRef *vr = p->u.func.var_refs[k];
                    uint32_t cname = qjs_hs_intern_atom(b, bc->closure_var[k].var_name);
                    if (!vr)
                        continue;
                    if (vr->is_detached || vr->is_coro) {
                        uint32_t vn = qjs_hs_ensure_gc_obj(b, &vr->header);
                        if (vn != UINT32_MAX)
                            qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_CONTEXT, cname, vn);
                    } else if (vr->pvalue) {
                        qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_CONTEXT, cname, *vr->pvalue);
                    }
                }
            }
        }
        break;
    }
    case JS_CLASS_BOUND_FUNCTION:
        if (p->u.bound_function) {
            JSBoundFunction *bf = p->u.bound_function;
            int k;
            qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                qjs_hs_intern_cstr(b, "bound_target_function"), bf->func_obj);
            qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                qjs_hs_intern_cstr(b, "bound_this"), bf->this_val);
            for (k = 0; k < bf->argc; k++)
                qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_ELEMENT, (uint32_t)k, bf->argv[k]);
        }
        break;
    case JS_CLASS_MAP:
    case JS_CLASS_SET:
    case JS_CLASS_WEAKMAP:
    case JS_CLASS_WEAKSET:
        if (p->u.map_state) {
            JSMapState *ms = p->u.map_state;
            uint8_t etype = ms->is_weak ? QJS_HS_EDGE_WEAK : QJS_HS_EDGE_INTERNAL;
            uint32_t kname = qjs_hs_intern_cstr(b, "key");
            uint32_t vname = qjs_hs_intern_cstr(b, "value");
            struct list_head *el;
            list_for_each(el, &ms->records)
            {
                JSMapRecord *mr = list_entry(el, JSMapRecord, link);
                if (mr->empty)
                    continue;
                qjs_hs_add_val_edge(b, from_idx, etype, kname, mr->key);
                if (p->class_id == JS_CLASS_MAP || p->class_id == JS_CLASS_WEAKMAP)
                    qjs_hs_add_val_edge(b, from_idx, etype, vname, mr->value);
            }
        }
        break;
    case JS_CLASS_PROXY:
        if (p->u.proxy_data) {
            qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "target"),
                                p->u.proxy_data->target);
            qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "handler"),
                                p->u.proxy_data->handler);
        }
        break;
    case JS_CLASS_ARRAY_BUFFER:
    case JS_CLASS_SHARED_ARRAY_BUFFER:
        if (p->u.array_buffer) {
            JSArrayBuffer *abuf = p->u.array_buffer;
            if (!abuf->detached && abuf->data && abuf->byte_length > 0) {
                uint32_t bn;
                if (!qjs_hs_ptr_find(b, abuf->data, QJS_HS_KIND_NATIVE_BUF, &bn)) {
                    uint64_t id =
                        qjs_dbg_heap_id_assign(b->host, abuf->data, QJS_HS_KIND_NATIVE_BUF, 0);
                    if (id == 0) {
                        b->oom = 1;
                        return;
                    }
                    uint32_t ab_sz =
                        (abuf->byte_length > UINT32_MAX) ? UINT32_MAX : (uint32_t)abuf->byte_length;
                    bn = qjs_hs_add_node(b, QJS_HS_NODE_NATIVE, QJS_HS_KIND_NATIVE_BUF,
                                         qjs_hs_intern_cstr(b, "ArrayBufferData"), id, ab_sz,
                                         abuf->data);
                }
                if (bn != UINT32_MAX)
                    qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                    qjs_hs_intern_cstr(b, "backing_store"), bn);
            }
        }
        break;
    case JS_CLASS_DATAVIEW:
        if (p->u.typed_array && p->u.typed_array->buffer) {
            uint32_t bn = qjs_hs_ensure_gc_obj(b, &p->u.typed_array->buffer->header);
            if (bn != UINT32_MAX)
                qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "buffer"),
                                bn);
        }
        break;
    case JS_CLASS_REGEXP:
        if (p->u.regexp.pattern) {
            uint32_t sn = qjs_hs_ensure_string(b, p->u.regexp.pattern);
            if (sn != UINT32_MAX)
                qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "source"),
                                sn);
        }
        break;
    case JS_CLASS_ERROR:
    case JS_CLASS_NUMBER:
    case JS_CLASS_STRING:
    case JS_CLASS_BOOLEAN:
    case JS_CLASS_SYMBOL:
    case JS_CLASS_DATE:
    case JS_CLASS_BIG_INT:
        qjs_hs_add_val_edge(b, from_idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "value"),
                            p->u.object_data);
        break;
    default:
        if (p->class_id >= JS_CLASS_UINT8C_ARRAY && p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
            JSTypedArray *ta = p->u.array.u1.typed_array;
            if (ta && ta->buffer) {
                uint32_t bn = qjs_hs_ensure_gc_obj(b, &ta->buffer->header);
                if (bn != UINT32_MAX)
                    qjs_hs_add_edge(b, from_idx, QJS_HS_EDGE_INTERNAL,
                                    qjs_hs_intern_cstr(b, "buffer"), bn);
            }
        }
        break;
    }

    /* Fallback read-only mark_children catches any remaining class-specific GC edges. */
    b->cur_mark_from = from_idx;
    mark_children(b->rt, &p->header, qjs_hs_fallback_mark);
}

static void qjs_hs_extract_node_edges(struct QjsHsBuilder *b, uint32_t idx)
{
    uint8_t kind = b->nodes[idx].kind;
    const void *ptr = b->nodes[idx].ptr;

    if (!ptr || b->oom)
        return;

    if (kind == QJS_HS_KIND_GC_OBJ) {
        JSGCObjectHeader *gp = (JSGCObjectHeader *)(uintptr_t)ptr;
        switch (JS_GC_TYPE(gp)) {
        case JS_GC_OBJ_TYPE_JS_OBJECT:
            qjs_hs_extract_object_edges(b, idx, (JSObject *)gp);
            break;
        case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE: {
            JSFunctionBytecode *bc = (JSFunctionBytecode *)gp;
            int k;
            for (k = 0; k < bc->cpool_count; k++)
                qjs_hs_add_val_edge(b, idx, QJS_HS_EDGE_ELEMENT, (uint32_t)k, bc->cpool[k]);
            if (bc->realm) {
                uint32_t rn = qjs_hs_ensure_gc_obj(b, &bc->realm->header);
                if (rn != UINT32_MAX)
                    qjs_hs_add_edge(b, idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "realm"),
                                    rn);
            }
#ifdef QJS_SHARED_SOURCE_OVERLAY
            if (bc->source) {
                QJSSharedSource *sh = js_shared_source_find(b->rt, bc->source);
                if (sh) {
                    uint32_t sn = qjs_hs_ensure_shared_source(b, sh);
                    if (sn != UINT32_MAX)
                        qjs_hs_add_edge(b, idx, QJS_HS_EDGE_INTERNAL,
                                        qjs_hs_intern_cstr(b, "shared_source"), sn);
                }
            }
#endif
            break;
        }
        case JS_GC_OBJ_TYPE_VAR_REF: {
            JSVarRef *vr = (JSVarRef *)gp;
            if (vr->is_detached && vr->pvalue) {
                qjs_hs_add_val_edge(b, idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "value"),
                                    *vr->pvalue);
            } else if (vr->is_coro && vr->stack_frame && vr->stack_frame->cur_gc_obj) {
                uint32_t cn = qjs_hs_ensure_gc_obj(b, vr->stack_frame->cur_gc_obj);
                if (cn != UINT32_MAX)
                    qjs_hs_add_edge(b, idx, QJS_HS_EDGE_INTERNAL,
                                    qjs_hs_intern_cstr(b, "coroutine"), cn);
            }
            break;
        }
        case JS_GC_OBJ_TYPE_SHAPE: {
            JSShape *sh = (JSShape *)gp;
            if (qjs_hs_shape_has_strong_proto(sh)) {
                uint32_t pn = qjs_hs_ensure_gc_obj(b, &sh->proto->header);
                if (pn != UINT32_MAX)
                    qjs_hs_add_edge(b, idx, QJS_HS_EDGE_INTERNAL,
                                    qjs_hs_intern_cstr(b, "prototype"), pn);
            }
            break;
        }
        case JS_GC_OBJ_TYPE_ASYNC_FUNCTION:
        case JS_GC_OBJ_TYPE_JS_CONTEXT:
            b->cur_mark_from = idx;
            mark_children(b->rt, gp, qjs_hs_fallback_mark);
            break;
        default:
            break;
        }
    } else if (kind == QJS_HS_KIND_STRING) {
        JSString *str = (JSString *)(uintptr_t)ptr;
        if (str->kind == JS_STRING_KIND_SLICE) {
            JSStringSlice *sl = (JSStringSlice *)&str[1];
            if (sl->parent) {
                uint32_t pn = qjs_hs_ensure_string(b, sl->parent);
                if (pn != UINT32_MAX)
                    qjs_hs_add_edge(b, idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "parent"),
                                    pn);
            }
        }
    } else if (kind == QJS_HS_KIND_ROPE) {
        JSStringRope *rope = (JSStringRope *)(uintptr_t)ptr;
        qjs_hs_add_val_edge(b, idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "first"),
                            rope->left);
        qjs_hs_add_val_edge(b, idx, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(b, "second"),
                            rope->right);
    }
}

typedef struct QjsHsStream {
    char *buf;
    size_t len;
    size_t cap;
    QJSDebugHeapChunkFn chunk_fn;
    void *opaque;
    int err;
} QjsHsStream;

static size_t qjs_hs_utf8_trailing_incomplete(const char *buf, size_t len)
{
    size_t back = 0;
    uint8_t lead;
    size_t need;

    if (len == 0)
        return 0;
    while (back < len && back < 3u && (((uint8_t)buf[len - 1u - back]) & 0xC0u) == 0x80u)
        back++;
    if (back == len)
        return 0;
    lead = (uint8_t)buf[len - 1u - back];
    if ((lead & 0x80u) == 0)
        return 0;
    if ((lead & 0xE0u) == 0xC0u)
        need = 2u;
    else if ((lead & 0xF0u) == 0xE0u)
        need = 3u;
    else if ((lead & 0xF8u) == 0xF0u)
        need = 4u;
    else
        return 0;
    return (back + 1u < need) ? (back + 1u) : 0u;
}

static void qjs_hs_stream_flush(QjsHsStream *st)
{
    if (st->err || st->len == 0)
        return;
    if (st->chunk_fn(st->buf, st->len, st->opaque) < 0)
        st->err = 1;
    st->len = 0;
}

static void qjs_hs_stream_flush_utf8_safe(QjsHsStream *st)
{
    size_t carry, flush_len;
    if (st->err || st->len == 0)
        return;
    carry = qjs_hs_utf8_trailing_incomplete(st->buf, st->len);
    flush_len = st->len - carry;
    if (flush_len == 0) {
        flush_len = st->len;
        carry = 0;
    }
    if (st->chunk_fn(st->buf, flush_len, st->opaque) < 0) {
        st->err = 1;
        st->len = 0;
        return;
    }
    if (carry > 0)
        memmove(st->buf, st->buf + flush_len, carry);
    st->len = carry;
}

static void qjs_hs_stream_write(QjsHsStream *st, const char *s, size_t n)
{
    while (n > 0 && !st->err) {
        size_t avail = st->cap - st->len;
        size_t take = (n < avail) ? n : avail;
        memcpy(st->buf + st->len, s, take);
        st->len += take;
        s += take;
        n -= take;
        if (st->len == st->cap)
            qjs_hs_stream_flush_utf8_safe(st);
    }
}

static void qjs_hs_stream_puts(QjsHsStream *st, const char *s)
{
    qjs_hs_stream_write(st, s, strlen(s));
}

static void qjs_hs_stream_u64(QjsHsStream *st, uint64_t v)
{
    char num[32];
    int n = snprintf(num, sizeof(num), "%" PRIu64, v);
    if (n > 0)
        qjs_hs_stream_write(st, num, (size_t)n);
}

static void qjs_hs_builder_free(struct QjsHsBuilder *b)
{
    uint32_t i;
    for (i = 0; i < b->str_len; i++)
        qjs_hs_free(&b->ledger, b->strs[i].escaped, (size_t)b->strs[i].len + 1u);
    qjs_hs_free(&b->ledger, b->strs, (size_t)b->str_cap * sizeof(*b->strs));
    qjs_hs_free(&b->ledger, b->str_hash_buckets, (size_t)b->str_hash_cap * sizeof(uint32_t));
    qjs_hs_free(&b->ledger, b->ptr_slots, (size_t)b->ptr_cap * sizeof(*b->ptr_slots));
    qjs_hs_free(&b->ledger, b->nodes, (size_t)b->node_cap * sizeof(*b->nodes));
    qjs_hs_free(&b->ledger, b->edges, (size_t)b->edge_cap * sizeof(*b->edges));
}

JS_EXTERN int QJS_DebugGetHeapSnapshotMemoryStats(JSRuntime *rt, size_t *out_last_peak_bytes,
                                                  size_t *out_persistent_id_bytes)
{
    if (!rt)
        return -1;
    if (out_last_peak_bytes)
        *out_last_peak_bytes = rt->debugger ? rt->debugger->last_snapshot_peak_bytes : 0;
    if (out_persistent_id_bytes)
        *out_persistent_id_bytes = rt->debugger ? rt->debugger->persistent_heap_id_bytes : 0;
    return 0;
}

#ifdef QJS_DEBUGGER_TEST_PROBES
JS_EXTERN int qjs_debug_test_hs_realloc_shrink_probe(const QJSDebugSnapshotAllocator *alloc,
                                                     size_t max_bytes, size_t initial_bytes,
                                                     size_t shrink_bytes, int *out_shrunk,
                                                     size_t *out_live_bytes, size_t *out_peak_bytes)
{
    QjsHsMemLedger l;
    uint8_t *p, *np;
    size_t i, final_bytes;

    if (initial_bytes == 0 || shrink_bytes == 0 || shrink_bytes >= initial_bytes)
        return -1;
    memset(&l, 0, sizeof(l));
    l.alloc = alloc ? alloc : &k_qjs_hs_default_allocator;
    l.max_bytes = max_bytes;

    p = (uint8_t *)qjs_hs_alloc(&l, initial_bytes);
    if (!p)
        return -1;
    for (i = 0; i < initial_bytes; i++)
        p[i] = (uint8_t)((i * 13u + 7u) & 0xFFu);

    np = (uint8_t *)qjs_hs_realloc(&l, p, initial_bytes, shrink_bytes);
    if (np) {
        for (i = 0; i < shrink_bytes; i++) {
            if (np[i] != (uint8_t)((i * 13u + 7u) & 0xFFu)) {
                qjs_hs_free(&l, np, shrink_bytes);
                return -2;
            }
        }
        p = np;
        final_bytes = shrink_bytes;
        if (out_shrunk)
            *out_shrunk = 1;
    } else {
        for (i = 0; i < initial_bytes; i++) {
            if (p[i] != (uint8_t)((i * 13u + 7u) & 0xFFu)) {
                qjs_hs_free(&l, p, initial_bytes);
                return -3;
            }
        }
        final_bytes = initial_bytes;
        if (out_shrunk)
            *out_shrunk = 0;
    }
    if (out_live_bytes)
        *out_live_bytes = l.live_bytes;
    if (out_peak_bytes)
        *out_peak_bytes = l.peak_bytes;
    qjs_hs_free(&l, p, final_bytes);
    return l.live_bytes == 0 ? 0 : -4;
}
#endif

JS_EXTERN int QJS_DebugTakeHeapSnapshot(JSRuntime *rt, JSContext *ctx,
                                        const QJSDebugHeapSnapshotOptions *opts,
                                        QJSDebugHeapChunkFn chunk_fn,
                                        QJSDebugHeapProgressFn progress_fn, void *opaque)
{
    QJSDebugHost *host;
    struct QjsHsBuilder b;
    uint32_t super_root, gc_roots, ctx_root, mod_root, stack_root, job_root, unrooted_root;
    uint32_t i, ctx_elem = 0, stack_elem = 0, job_elem = 0, mod_elem = 0, global_elem = 2;
    struct list_head *el, *el1;
    uint32_t *edge_starts = NULL;
    uint32_t *edge_cursor = NULL;
    QjsHsEdge *sorted_edges = NULL;
    uint8_t *visited = NULL;
    uint32_t *bfs_q = NULL;
    size_t edge_starts_bytes = 0, edge_cursor_bytes = 0, sorted_edges_bytes = 0;
    size_t visited_bytes = 0, bfs_q_bytes = 0, st_buf_bytes = 0;
    QjsHsStream st;
    int report_progress = 0;
    int treat_globals_as_roots = 0;
    int has_ext_opts = 0;
    int rc = -1;

    (void)ctx;
    if (!rt || !chunk_fn)
        return -1;
    if (opts) {
        if (opts->struct_size == 0 ||
            opts->struct_size == offsetof(QJSDebugHeapSnapshotOptions, max_native_bytes))
            has_ext_opts = 0;
        else if (opts->struct_size == sizeof(*opts))
            has_ext_opts = 1;
        else
            return -1;
    }
    if (rt->in_free || rt->gc_phase != JS_GC_PHASE_NONE)
        return -1;

    host = qjs_dbg_get_or_create_host(rt);
    if (!host)
        return -1;
    if (host->active_heap_builder != NULL)
        return -1; /* disallow re-entrant snapshot */
    qjs_runtime_drain_fast_pools(rt);
#if defined(QJS_TJIT_ARCH_OK)
    tjit_flush_pools(rt);
#endif

    if (opts) {
        report_progress = opts->report_progress ? 1 : 0;
        treat_globals_as_roots = opts->treat_global_objects_as_roots ? 1 : 0;
    }

    memset(&b, 0, sizeof(b));
    memset(&st, 0, sizeof(st));
    b.rt = rt;
    b.host = host;
    b.ledger.alloc = &k_qjs_hs_default_allocator;
    b.ledger.live_bytes = host->persistent_heap_id_bytes;
    b.ledger.peak_bytes = host->persistent_heap_id_bytes;
    if (has_ext_opts && opts) {
        b.ledger.max_bytes = opts->max_native_bytes;
        if (opts->allocator) {
            if (!opts->allocator->malloc_fn || !opts->allocator->calloc_fn ||
                !opts->allocator->free_fn)
                return -1;
            b.ledger.alloc = opts->allocator;
        }
        b.should_abort = opts->should_abort;
        b.abort_opaque = opts->abort_opaque;
    }
    if (b.ledger.max_bytes > 0 && b.ledger.live_bytes > b.ledger.max_bytes) {
        host->last_snapshot_peak_bytes = b.ledger.peak_bytes;
        return -1;
    }
    host->active_heap_builder = &b;
    b.capture_numeric = (opts && opts->capture_numeric_value) ? 1 : 0;
    /* Fixed synthetic roots use 1, 2, 4, 6, 8, 10, 12; ephemeral numeric nodes use even >= 14;
     * persistent heap entities use monotonic odd IDs >= 15 stored on host->heap_id_entries. */
    b.next_synth_id = 14u;

    /* String index 0 MUST be "" (empty string). */
    (void)qjs_hs_intern_escaped(&b, "", 0);
    b.str_internal_idx = qjs_hs_intern_cstr(&b, "internal");

    /* 1. Create synthetic V8-compatible root hierarchy with fixed cross-snapshot IDs. */
    super_root = qjs_hs_add_synthetic(&b, "", 1u);
    gc_roots = qjs_hs_add_synthetic(&b, "(GC roots)", 2u);
    ctx_root = qjs_hs_add_synthetic(&b, "(Contexts)", 4u);
    mod_root = qjs_hs_add_synthetic(&b, "(Modules)", 6u);
    stack_root = qjs_hs_add_synthetic(&b, "(Stack)", 8u);
    job_root = qjs_hs_add_synthetic(&b, "(Jobs)", 10u);
    unrooted_root = qjs_hs_add_synthetic(&b, "(System / External roots)", 12u);

    qjs_hs_add_edge(&b, super_root, QJS_HS_EDGE_ELEMENT, 1u, gc_roots);
    qjs_hs_add_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(&b, "Contexts"),
                    ctx_root);
    qjs_hs_add_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(&b, "Modules"),
                    mod_root);
    qjs_hs_add_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(&b, "Stack"),
                    stack_root);
    qjs_hs_add_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(&b, "Jobs"), job_root);

    /* 2. Register all live GC objects from rt->gc_obj_list strictly read-only. */
    list_for_each(el, &rt->gc_obj_list)
    {
#ifdef QJS_HYBRID_GC_OVERLAY
        if (el == &rt->hybrid_gc_boundary.node.link)
            continue;
#endif
        JSGCObjectHeader *gp = list_entry(el, JSGCObjectHeader, link);
        if (qjs_hs_check_abort(&b))
            goto cleanup;
        (void)qjs_hs_ensure_gc_obj(&b, gp);
        if (b.oom || b.aborted)
            goto cleanup;
    }
#ifdef QJS_HYBRID_GC_OVERLAY
    /* 2b. Strictly read-only traversal of pending deferred-free containers (no drain/mutation). */
    if (rt->hybrid_deferred_free_stack) {
        uint64_t def_id = b.next_synth_id;
        uint32_t def_root;
        uint32_t def_elem = 1;
        b.next_synth_id += 2u;
        def_root = qjs_hs_add_synthetic(&b, "(Pending Deferred Free)", def_id);
        if (def_root != UINT32_MAX) {
            qjs_hs_add_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL,
                            qjs_hs_intern_cstr(&b, "PendingDeferredFree"), def_root);
        }
        for (JSGCObjectHeader *dp = rt->hybrid_deferred_free_stack; dp != NULL;
             dp = (JSGCObjectHeader *)dp->link.next) {
            uint32_t dn;
            if (qjs_hs_check_abort(&b))
                goto cleanup;
            dn = qjs_hs_ensure_gc_obj(&b, dp);
            if (b.oom || b.aborted)
                goto cleanup;
            if (def_root != UINT32_MAX && dn != UINT32_MAX)
                qjs_hs_add_edge(&b, def_root, QJS_HS_EDGE_ELEMENT, def_elem++, dn);
        }
    }
#endif

    /* 3. Connect explicit runtime roots: contexts, globals, loaded modules, stack, jobs. */
    list_for_each(el, &rt->context_list)
    {
        JSContext *c = list_entry(el, JSContext, link);
        uint32_t cn = qjs_hs_ensure_gc_obj(&b, &c->header);
        if (cn != UINT32_MAX)
            qjs_hs_add_edge(&b, ctx_root, QJS_HS_EDGE_ELEMENT, ctx_elem++, cn);
        if (JS_VALUE_GET_TAG(c->global_obj) == JS_TAG_OBJECT) {
            uint32_t gn =
                qjs_hs_ensure_gc_obj(&b, (JSGCObjectHeader *)JS_VALUE_GET_OBJ(c->global_obj));
            if (gn != UINT32_MAX) {
                qjs_hs_add_edge(&b, super_root, QJS_HS_EDGE_ELEMENT, global_elem++, gn);
                if (treat_globals_as_roots)
                    qjs_hs_add_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL,
                                    qjs_hs_intern_cstr(&b, "globalThis"), gn);
            }
        }
        qjs_hs_add_val_edge(&b, ctx_root, QJS_HS_EDGE_INTERNAL,
                            qjs_hs_intern_cstr(&b, "globalVars"), c->global_var_obj);

        list_for_each(el1, &c->loaded_modules)
        {
            JSModuleDef *md = list_entry(el1, JSModuleDef, link);
            int k;
            qjs_hs_add_val_edge(&b, mod_root, QJS_HS_EDGE_ELEMENT, mod_elem++, md->module_ns);
            qjs_hs_add_val_edge(&b, mod_root, QJS_HS_EDGE_ELEMENT, mod_elem++, md->func_obj);
            qjs_hs_add_val_edge(&b, mod_root, QJS_HS_EDGE_ELEMENT, mod_elem++, md->meta_obj);
            qjs_hs_add_val_edge(&b, mod_root, QJS_HS_EDGE_ELEMENT, mod_elem++, md->promise);
            for (k = 0; k < md->export_entries_count; k++) {
                JSExportEntry *me = &md->export_entries[k];
                if (me->export_type == JS_EXPORT_TYPE_LOCAL && me->u.local.var_ref) {
                    JSVarRef *vr = me->u.local.var_ref;
                    uint32_t en = qjs_hs_intern_atom(&b, me->export_name);
                    if (vr->is_detached || vr->is_coro) {
                        uint32_t vn = qjs_hs_ensure_gc_obj(&b, &vr->header);
                        if (vn != UINT32_MAX)
                            qjs_hs_add_edge(&b, mod_root, QJS_HS_EDGE_PROPERTY, en, vn);
                    } else if (vr->pvalue) {
                        qjs_hs_add_val_edge(&b, mod_root, QJS_HS_EDGE_PROPERTY, en, *vr->pvalue);
                    }
                }
            }
        }
    }

    {
        JSStackFrame *sf = rt->current_stack_frame;
        while (sf) {
            qjs_hs_add_val_edge(&b, stack_root, QJS_HS_EDGE_ELEMENT, stack_elem++, sf->cur_func);
            if (sf->arg_buf) {
                int k;
                for (k = 0; k < sf->arg_count; k++)
                    qjs_hs_add_val_edge(&b, stack_root, QJS_HS_EDGE_ELEMENT, stack_elem++,
                                        sf->arg_buf[k]);
            }
            if (sf->var_buf && JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
                JSObject *fp = JS_VALUE_GET_OBJ(sf->cur_func);
                if (js_class_has_bytecode(fp->class_id) && fp->u.func.function_bytecode) {
                    uint16_t k, vc = fp->u.func.function_bytecode->var_count;
                    for (k = 0; k < vc; k++)
                        qjs_hs_add_val_edge(&b, stack_root, QJS_HS_EDGE_ELEMENT, stack_elem++,
                                            sf->var_buf[k]);
                }
            }
            sf = sf->prev_frame;
        }
    }

    list_for_each(el, &rt->job_list)
    {
        JSJobEntry *je = list_entry(el, JSJobEntry, link);
        int k = 0;
        if (je->job_func == js_async_func_fast_resume_job && je->argc >= 1) {
            JSAsyncFunctionData *as = (JSAsyncFunctionData *)JS_VALUE_GET_PTR(je->argv[0]);
            if (as) {
                uint32_t as_node = qjs_hs_ensure_gc_obj(&b, &as->header);
                if (as_node != UINT32_MAX)
                    qjs_hs_add_edge(&b, job_root, QJS_HS_EDGE_ELEMENT, job_elem++, as_node);
            }
            k = 1;
        }
        for (; k < je->argc; k++)
            qjs_hs_add_val_edge(&b, job_root, QJS_HS_EDGE_ELEMENT, job_elem++, je->argv[k]);
    }
    qjs_hs_add_val_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL,
                        qjs_hs_intern_cstr(&b, "current_exception"), rt->current_exception);

    /* 4. Extract outgoing edges from all nodes (growing loop handles newly discovered strings/ropes). */
    for (i = 0; i < b.node_len; i++) {
        if (qjs_hs_check_abort(&b))
            break;
        qjs_hs_extract_node_edges(&b, i);
        if (b.oom || b.aborted)
            break;
    }
    if (b.oom || b.aborted)
        goto cleanup;

    /* 5. Reachability BFS from super_root so every live node is dominated by node 0. */
    edge_starts_bytes = (size_t)(b.node_len + 1u) * sizeof(uint32_t);
    edge_cursor_bytes = (size_t)b.node_len * sizeof(uint32_t);
    sorted_edges_bytes = (size_t)(b.edge_len ? b.edge_len : 1u) * sizeof(QjsHsEdge);
    visited_bytes = (size_t)b.node_len * sizeof(uint8_t);
    bfs_q_bytes = (size_t)b.node_len * sizeof(uint32_t);
    edge_starts = (uint32_t *)qjs_hs_alloc(&b.ledger, edge_starts_bytes);
    edge_cursor = (uint32_t *)qjs_hs_alloc(&b.ledger, edge_cursor_bytes);
    sorted_edges = (QjsHsEdge *)qjs_hs_alloc(&b.ledger, sorted_edges_bytes);
    visited = (uint8_t *)qjs_hs_calloc(&b.ledger, b.node_len, sizeof(uint8_t));
    bfs_q = (uint32_t *)qjs_hs_alloc(&b.ledger, bfs_q_bytes);
    if (!edge_starts || !edge_cursor || !sorted_edges || !visited || !bfs_q)
        goto cleanup;

    {
        uint32_t acc = 0, qh = 0, qt = 0, unrooted_elem = 0;
        for (i = 0; i < b.node_len; i++) {
            edge_starts[i] = acc;
            edge_cursor[i] = acc;
            acc += b.nodes[i].edge_count;
        }
        edge_starts[b.node_len] = acc;
        for (i = 0; i < b.edge_len; i++) {
            uint32_t fn = b.edges[i].from_node;
            sorted_edges[edge_cursor[fn]++] = b.edges[i];
        }
        visited[super_root] = 1;
        bfs_q[qt++] = super_root;
        while (qh < qt) {
            uint32_t cur = bfs_q[qh++];
            uint32_t es = edge_starts[cur], ee = edge_starts[cur + 1u], k;
            for (k = es; k < ee; k++) {
                uint32_t nxt = sorted_edges[k].to_node;
                if (!visited[nxt]) {
                    visited[nxt] = 1;
                    bfs_q[qt++] = nxt;
                }
            }
        }
        /* Attach any unreached subgraphs (e.g. C-held JSValues or uncollected cycles)
         * under unrooted_root while preserving internal retainer chains via BFS. */
        qjs_hs_add_edge(&b, gc_roots, QJS_HS_EDGE_INTERNAL, qjs_hs_intern_cstr(&b, "External"),
                        unrooted_root);
        visited[unrooted_root] = 1;
        for (i = 0; i < b.node_len; i++) {
            if (!visited[i]) {
                qjs_hs_add_edge(&b, unrooted_root, QJS_HS_EDGE_ELEMENT, unrooted_elem++, i);
                visited[i] = 1;
                qh = 0;
                qt = 0;
                bfs_q[qt++] = i;
                while (qh < qt) {
                    uint32_t cur = bfs_q[qh++];
                    uint32_t es = edge_starts[cur], ee = edge_starts[cur + 1u], k;
                    for (k = es; k < ee; k++) {
                        uint32_t nxt = sorted_edges[k].to_node;
                        if (!visited[nxt]) {
                            visited[nxt] = 1;
                            bfs_q[qt++] = nxt;
                        }
                    }
                }
            }
        }
    }
    if (b.oom || b.aborted || qjs_hs_check_abort(&b))
        goto cleanup;

    /* 6. Final linear counting-sort of edges strictly grouped by from_node = 0 .. node_len - 1. */
    qjs_hs_free(&b.ledger, sorted_edges, sorted_edges_bytes);
    sorted_edges = NULL;
    sorted_edges_bytes = (size_t)(b.edge_len ? b.edge_len : 1u) * sizeof(QjsHsEdge);
    sorted_edges = (QjsHsEdge *)qjs_hs_alloc(&b.ledger, sorted_edges_bytes);
    if (!sorted_edges)
        goto cleanup;
    {
        uint32_t acc = 0;
        for (i = 0; i < b.node_len; i++) {
            edge_starts[i] = acc;
            edge_cursor[i] = acc;
            acc += b.nodes[i].edge_count;
        }
        edge_starts[b.node_len] = acc;
        for (i = 0; i < b.edge_len; i++) {
            uint32_t fn = b.edges[i].from_node;
            sorted_edges[edge_cursor[fn]++] = b.edges[i];
        }
    }

    /* 7. Stream V8 .heapsnapshot JSON in 64 KiB chunks. */
    st_buf_bytes = QJS_HS_STREAM_CHUNK_SIZE;
    st.buf = (char *)qjs_hs_alloc(&b.ledger, st_buf_bytes);
    if (!st.buf)
        goto cleanup;
    st.cap = QJS_HS_STREAM_CHUNK_SIZE;
    st.chunk_fn = chunk_fn;
    st.opaque = opaque;

    {
        uint32_t prog_total = b.node_len + b.edge_len + b.str_len;
        if (prog_total == 0)
            prog_total = 1;
        if (report_progress && progress_fn)
            progress_fn(0, prog_total, 0, opaque);

        qjs_hs_stream_puts(
            &st, "{\"snapshot\":{\"meta\":{"
                 "\"node_fields\":[\"type\",\"name\",\"id\",\"self_size\",\"edge_count\","
                 "\"trace_node_id\",\"detachedness\"],"
                 "\"node_types\":[[\"hidden\",\"array\",\"string\",\"object\",\"code\",\"closure\","
                 "\"regexp\",\"number\",\"native\",\"synthetic\",\"concatenated string\","
                 "\"sliced string\",\"symbol\",\"bigint\"],"
                 "\"string\",\"number\",\"number\",\"number\",\"number\",\"number\"],"
                 "\"edge_fields\":[\"type\",\"name_or_index\",\"to_node\"],"
                 "\"edge_types\":[[\"context\",\"element\",\"property\",\"internal\",\"hidden\","
                 "\"shortcut\",\"weak\"],\"string_or_number\",\"node\"],"
                 "\"trace_function_info_fields\":[\"function_id\",\"name\",\"script_name\","
                 "\"script_id\",\"line\",\"column\"],"
                 "\"trace_node_fields\":[\"id\",\"function_info_index\",\"count\",\"size\","
                 "\"children\"],"
                 "\"sample_fields\":[\"timestamp_us\",\"last_assigned_id\"],"
                 "\"location_fields\":[\"object_index\",\"script_id\",\"line\",\"column\"]},"
                 "\"node_count\":");
        qjs_hs_stream_u64(&st, b.node_len);
        qjs_hs_stream_puts(&st, ",\"edge_count\":");
        qjs_hs_stream_u64(&st, b.edge_len);
        qjs_hs_stream_puts(&st,
                           ",\"trace_function_count\":0,\"extra_native_bytes\":0},\"nodes\":[");

        for (i = 0; i < b.node_len && !st.err; i++) {
            const QjsHsNode *nd = &b.nodes[i];
            if (qjs_hs_check_abort(&b)) {
                st.err = 1;
                break;
            }
            if (i > 0)
                qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_u64(&st, nd->type);
            qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_u64(&st, nd->name_idx);
            qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_u64(&st, nd->id);
            qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_u64(&st, nd->self_size);
            qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_u64(&st, nd->edge_count);
            qjs_hs_stream_puts(&st, ",0,0");
        }
        if (report_progress && progress_fn && !st.err)
            progress_fn(b.node_len, prog_total, 0, opaque);

        qjs_hs_stream_puts(&st, "],\"edges\":[");
        for (i = 0; i < b.edge_len && !st.err; i++) {
            const QjsHsEdge *ed = &sorted_edges[i];
            if (qjs_hs_check_abort(&b)) {
                st.err = 1;
                break;
            }
            if (i > 0)
                qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_u64(&st, ed->type);
            qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_u64(&st, ed->name_or_index);
            qjs_hs_stream_write(&st, ",", 1);
            /* V8 format requires to_node = target_node_index * node_field_count (7). */
            qjs_hs_stream_u64(&st, (uint64_t)ed->to_node * (uint64_t)QJS_HS_NODE_FIELD_COUNT);
        }
        if (report_progress && progress_fn && !st.err)
            progress_fn(b.node_len + b.edge_len, prog_total, 0, opaque);

        qjs_hs_stream_puts(
            &st, "],\"trace_function_infos\":[],\"trace_tree\":[],\"samples\":[],\"locations\":[],"
                 "\"strings\":[");
        for (i = 0; i < b.str_len && !st.err; i++) {
            if (qjs_hs_check_abort(&b)) {
                st.err = 1;
                break;
            }
            if (i > 0)
                qjs_hs_stream_write(&st, ",", 1);
            qjs_hs_stream_write(&st, "\"", 1);
            if (b.strs[i].len > 0)
                qjs_hs_stream_write(&st, b.strs[i].escaped, b.strs[i].len);
            qjs_hs_stream_write(&st, "\"", 1);
        }
        qjs_hs_stream_puts(&st, "]}");
        qjs_hs_stream_flush(&st);

        if (!st.err && !b.aborted) {
            if (report_progress && progress_fn)
                progress_fn(prog_total, prog_total, 1, opaque);
            rc = 0;
        }
    }

cleanup:
    host->active_heap_builder = NULL;
    host->last_snapshot_peak_bytes = b.ledger.peak_bytes;
    qjs_hs_free(&b.ledger, st.buf, st_buf_bytes);
    qjs_hs_free(&b.ledger, bfs_q, bfs_q_bytes);
    qjs_hs_free(&b.ledger, visited, visited_bytes);
    qjs_hs_free(&b.ledger, sorted_edges, sorted_edges_bytes);
    qjs_hs_free(&b.ledger, edge_cursor, edge_cursor_bytes);
    qjs_hs_free(&b.ledger, edge_starts, edge_starts_bytes);
    qjs_hs_builder_free(&b);
    return rc;
}
