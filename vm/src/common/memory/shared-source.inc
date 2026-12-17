/* Refcounted shared source buffers for nested JSFunctionBytecode slices.
 *
 * Indexed by an intrusive AVL tree keyed on (uintptr_t)sh->buf for O(log M)
 * lookup/insert/remove across arbitrary release orders, plus a doubly-linked
 * list for O(M) iteration in JS_ComputeMemoryUsage, GC shrink, and HeapProfiler.
 */
#ifndef QJS_SHARED_SOURCE_OVERLAY
#define QJS_SHARED_SOURCE_OVERLAY 1

typedef struct QJSSharedSource {
    struct QJSSharedSource *next, *prev;
    struct QJSSharedSource *avl_left, *avl_right, *avl_parent;
    int32_t avl_height;
    uint32_t ref_count;
    uint32_t len;
    uint32_t shrink_flag;
    uint32_t shrink_off;
    uint32_t shrink_found;
    uint64_t live_bytes;
    char buf[];
} QJSSharedSource;

#ifdef QJS_TEST_CTOR_CACHE_PROBES
static uint64_t g_qjs_test_ss_shrink_gc_visits = 0;

/* Observed only by the isolated probe executable, per engine thread. */
#ifdef _MSC_VER
static __declspec(thread) uint64_t g_ss_lookup_calls, g_ss_lookup_comparisons;
#else
static _Thread_local uint64_t g_ss_lookup_calls, g_ss_lookup_comparisons;
#endif

void qjs_test_shared_source_take_lookups(uint64_t *calls, uint64_t *comparisons)
{
    *calls = g_ss_lookup_calls;
    *comparisons = g_ss_lookup_comparisons;
    g_ss_lookup_calls = g_ss_lookup_comparisons = 0;
}

void qjs_test_shared_source_shrink_reset_visits(void)
{
    g_qjs_test_ss_shrink_gc_visits = 0;
}

uint64_t qjs_test_shared_source_shrink_get_visits(void)
{
    return g_qjs_test_ss_shrink_gc_visits;
}
#endif

static inline int js_source_is_borrowed(JSRuntime *rt, const char *p)
{
    if (!p || !rt->compile_input_start)
        return 0;
    uintptr_t up = (uintptr_t)p;
    uintptr_t lo = (uintptr_t)rt->compile_input_start;
    uintptr_t hi = (uintptr_t)rt->compile_input_end;
    return up >= lo && up <= hi;
}

static inline int js_source_is_active_immutable(JSRuntime *rt, const char *p)
{
    if (!p || !rt || !rt->ro_source_base)
        return 0;
    uintptr_t up = (uintptr_t)p;
    uintptr_t lo = (uintptr_t)rt->ro_source_base;
    uintptr_t hi = (uintptr_t)rt->ro_source_end;
    return up >= lo && up <= hi;
}

static inline int js_source_is_immutable(JSRuntime *rt, const char *p)
{
    if (!p || !rt)
        return 0;
    uintptr_t up = (uintptr_t)p;
    if (rt->ro_source_base) {
        uintptr_t lo = (uintptr_t)rt->ro_source_base;
        uintptr_t hi = (uintptr_t)rt->ro_source_end;
        if (up >= lo && up <= hi)
            return 1;
    }
    uint32_t n = rt->ro_source_span_count;
    if (unlikely(n > 0)) {
        uint32_t inline_n = n < 4u ? n : 4u;
        for (uint32_t i = 0; i < inline_n; i++) {
            uintptr_t lo = (uintptr_t)rt->ro_source_spans[i].base;
            uintptr_t hi = (uintptr_t)rt->ro_source_spans[i].end;
            if (up >= lo && up <= hi)
                return 1;
        }
        if (n > 4u && rt->ro_source_extra) {
            uint32_t extra_n = n - 4u;
            for (uint32_t i = 0; i < extra_n; i++) {
                uintptr_t lo = (uintptr_t)rt->ro_source_extra[i].base;
                uintptr_t hi = (uintptr_t)rt->ro_source_extra[i].end;
                if (up >= lo && up <= hi)
                    return 1;
            }
        }
    }
    return 0;
}

static inline int js_source_slice_is_immutable(JSRuntime *rt, const char *p, size_t len)
{
    if (!p || len == 0 || len > (size_t)INT32_MAX || !rt || !rt->ro_source_base)
        return 0;
    uintptr_t up = (uintptr_t)p;
    uintptr_t lo = (uintptr_t)rt->ro_source_base;
    uintptr_t hi = (uintptr_t)rt->ro_source_end;
    return up >= lo && up <= hi && (uintptr_t)(up - lo) <= (uintptr_t)UINT32_MAX &&
           (size_t)(hi - up) >= len;
}

static void js_immutable_source_free_rt(JSRuntime *rt)
{
    if (!rt)
        return;
    if (rt->ro_source_extra) {
        (free)(rt->ro_source_extra);
        rt->ro_source_extra = NULL;
    }
    rt->ro_source_span_count = 0;
    rt->ro_source_extra_cap = 0;
    rt->ro_source_base = NULL;
    rt->ro_source_end = NULL;
}

JS_EXTERN void QJS_SetImmutableSource(JSRuntime *rt, const char *base, size_t len)
{
    if (!rt)
        return;
    if (!base || len == 0 || (uintptr_t)base > UINTPTR_MAX - (uintptr_t)len) {
        rt->ro_source_base = NULL;
        rt->ro_source_end = NULL;
        return;
    }
    const char *end = base + len;
    uintptr_t lo = (uintptr_t)base;
    uintptr_t hi = (uintptr_t)end;
    uint32_t n = rt->ro_source_span_count;
    uint32_t inline_n = n < 4u ? n : 4u;
    int already_tracked = 0;
    for (uint32_t i = 0; i < inline_n; i++) {
        if ((uintptr_t)rt->ro_source_spans[i].base <= lo &&
            (uintptr_t)rt->ro_source_spans[i].end >= hi) {
            already_tracked = 1;
            break;
        }
    }
    if (!already_tracked && n > 4u && rt->ro_source_extra) {
        uint32_t extra_n = n - 4u;
        for (uint32_t i = 0; i < extra_n; i++) {
            if ((uintptr_t)rt->ro_source_extra[i].base <= lo &&
                (uintptr_t)rt->ro_source_extra[i].end >= hi) {
                already_tracked = 1;
                break;
            }
        }
    }
    if (!already_tracked) {
        if (n < 4u) {
            rt->ro_source_spans[n].base = base;
            rt->ro_source_spans[n].end = end;
            rt->ro_source_span_count = n + 1u;
        } else {
            uint32_t extra_idx = n - 4u;
            if (extra_idx >= rt->ro_source_extra_cap) {
                uint32_t new_cap = rt->ro_source_extra_cap ? rt->ro_source_extra_cap * 2u : 8u;
                if (new_cap < rt->ro_source_extra_cap || new_cap > (1u << 24)) {
                    rt->ro_source_base = NULL;
                    rt->ro_source_end = NULL;
                    return;
                }
                void *grown =
                    (realloc)(rt->ro_source_extra, (size_t)new_cap * sizeof(*rt->ro_source_extra));
                if (!grown) {
                    rt->ro_source_base = NULL;
                    rt->ro_source_end = NULL;
                    return;
                }
                rt->ro_source_extra = grown;
                rt->ro_source_extra_cap = new_cap;
            }
            rt->ro_source_extra[extra_idx].base = base;
            rt->ro_source_extra[extra_idx].end = end;
            rt->ro_source_span_count = n + 1u;
        }
    }
    rt->ro_source_base = base;
    rt->ro_source_end = end;
}

static inline int32_t js_ss_height(const QJSSharedSource *n)
{
    return n ? n->avl_height : 0;
}

static inline void js_ss_update_height(QJSSharedSource *n)
{
    int32_t lh = js_ss_height(n->avl_left);
    int32_t rh = js_ss_height(n->avl_right);
    n->avl_height = (lh > rh ? lh : rh) + 1;
}

static inline void js_ss_replace_child(JSRuntime *rt, QJSSharedSource *parent,
                                       QJSSharedSource *old_c, QJSSharedSource *new_c)
{
    if (!parent)
        rt->shared_source_root = new_c;
    else if (parent->avl_left == old_c)
        parent->avl_left = new_c;
    else
        parent->avl_right = new_c;
    if (new_c)
        new_c->avl_parent = parent;
}

static QJSSharedSource *js_ss_rotate_left(JSRuntime *rt, QJSSharedSource *x)
{
    QJSSharedSource *y = x->avl_right;
    QJSSharedSource *b = y->avl_left;
    js_ss_replace_child(rt, x->avl_parent, x, y);
    y->avl_left = x;
    x->avl_parent = y;
    x->avl_right = b;
    if (b)
        b->avl_parent = x;
    js_ss_update_height(x);
    js_ss_update_height(y);
    return y;
}

static QJSSharedSource *js_ss_rotate_right(JSRuntime *rt, QJSSharedSource *y)
{
    QJSSharedSource *x = y->avl_left;
    QJSSharedSource *b = x->avl_right;
    js_ss_replace_child(rt, y->avl_parent, y, x);
    x->avl_right = y;
    y->avl_parent = x;
    y->avl_left = b;
    if (b)
        b->avl_parent = y;
    js_ss_update_height(y);
    js_ss_update_height(x);
    return x;
}

static void js_ss_rebalance(JSRuntime *rt, QJSSharedSource *n)
{
    while (n) {
        js_ss_update_height(n);
        int32_t bal = js_ss_height(n->avl_left) - js_ss_height(n->avl_right);
        if (bal > 1) {
            if (js_ss_height(n->avl_left->avl_left) < js_ss_height(n->avl_left->avl_right))
                js_ss_rotate_left(rt, n->avl_left);
            n = js_ss_rotate_right(rt, n);
        } else if (bal < -1) {
            if (js_ss_height(n->avl_right->avl_right) < js_ss_height(n->avl_right->avl_left))
                js_ss_rotate_right(rt, n->avl_right);
            n = js_ss_rotate_left(rt, n);
        }
        n = n->avl_parent;
    }
}

static void js_shared_source_avl_insert(JSRuntime *rt, QJSSharedSource *sh)
{
    sh->avl_left = NULL;
    sh->avl_right = NULL;
    sh->avl_parent = NULL;
    sh->avl_height = 1;
    if (!rt->shared_source_root) {
        rt->shared_source_root = sh;
        return;
    }
    uintptr_t key = (uintptr_t)sh->buf;
    QJSSharedSource *cur = rt->shared_source_root;
    QJSSharedSource *parent = NULL;
    while (cur) {
        parent = cur;
        if (key < (uintptr_t)cur->buf)
            cur = cur->avl_left;
        else
            cur = cur->avl_right;
    }
    sh->avl_parent = parent;
    if (key < (uintptr_t)parent->buf)
        parent->avl_left = sh;
    else
        parent->avl_right = sh;
    js_ss_rebalance(rt, parent);
}

static void js_shared_source_avl_remove(JSRuntime *rt, QJSSharedSource *z)
{
    QJSSharedSource *rebalance_from;
    if (!z->avl_left) {
        rebalance_from = z->avl_parent;
        js_ss_replace_child(rt, z->avl_parent, z, z->avl_right);
    } else if (!z->avl_right) {
        rebalance_from = z->avl_parent;
        js_ss_replace_child(rt, z->avl_parent, z, z->avl_left);
    } else {
        QJSSharedSource *y = z->avl_right;
        while (y->avl_left)
            y = y->avl_left;
        if (y->avl_parent != z) {
            rebalance_from = y->avl_parent;
            js_ss_replace_child(rt, y->avl_parent, y, y->avl_right);
            y->avl_right = z->avl_right;
            y->avl_right->avl_parent = y;
        } else {
            rebalance_from = y;
        }
        js_ss_replace_child(rt, z->avl_parent, z, y);
        y->avl_left = z->avl_left;
        y->avl_left->avl_parent = y;
        y->avl_height = z->avl_height;
    }
    z->avl_left = NULL;
    z->avl_right = NULL;
    z->avl_parent = NULL;
    if (rebalance_from)
        js_ss_rebalance(rt, rebalance_from);
}

static QJSSharedSource *js_shared_source_find(JSRuntime *rt, const char *p)
{
    if (likely(!rt || !p || !rt->shared_source_root))
        return NULL;
    uintptr_t up = (uintptr_t)p;
    QJSSharedSource *cur = rt->shared_source_root;
#ifdef QJS_TEST_CTOR_CACHE_PROBES
    g_ss_lookup_calls++;
#endif
    while (cur) {
#ifdef QJS_TEST_CTOR_CACHE_PROBES
        g_ss_lookup_comparisons++;
#endif
        uintptr_t base = (uintptr_t)cur->buf;
        if (up < base) {
            cur = cur->avl_left;
        } else if (up - base <= (uintptr_t)cur->len) {
            return cur;
        } else {
            cur = cur->avl_right;
        }
    }
    return NULL;
}

static __maybe_unused QJSSharedSource *js_shared_source_create(JSContext *ctx, const char *raw,
                                                               size_t len)
{
    JSRuntime *rt = ctx->rt;
    QJSSharedSource *sh = js_malloc(ctx, sizeof(QJSSharedSource) + len + 1u);
    if (!sh)
        return NULL;
    memcpy(sh->buf, raw, len);
    sh->buf[len] = '\0';
    sh->ref_count = 1;
    sh->len = (uint32_t)len;
    sh->shrink_flag = 0;
    sh->live_bytes = (uint64_t)len + 1u;
    sh->prev = NULL;
    sh->next = rt->shared_source_list;
    if (sh->next)
        sh->next->prev = sh;
    rt->shared_source_list = sh;
    js_shared_source_avl_insert(rt, sh);
    return sh;
}

static void js_shared_source_unlink_and_free(JSRuntime *rt, QJSSharedSource *sh)
{
    if (sh->prev)
        sh->prev->next = sh->next;
    else
        rt->shared_source_list = sh->next;
    if (sh->next)
        sh->next->prev = sh->prev;
    js_shared_source_avl_remove(rt, sh);
    js_free_rt(rt, sh);
}

static void js_func_free_source(JSRuntime *rt, char *p, size_t source_len)
{
    if (!p || js_source_is_borrowed(rt, p) || js_source_is_immutable(rt, p))
        return;
    if (unlikely(rt->shared_source_root != NULL)) {
        QJSSharedSource *sh = js_shared_source_find(rt, p);
        if (sh) {
            uint64_t drop = (uint64_t)source_len + 1u;
            sh->live_bytes = (sh->live_bytes > drop) ? (sh->live_bytes - drop) : 0;
            if (--sh->ref_count == 0)
                js_shared_source_unlink_and_free(rt, sh);
            return;
        }
    }
    js_free_rt(rt, p);
}

/* Atomically commit or roll back detached copies for one multi-slice shared
 * source whose live JSFunctionBytecode pointers were collected in a single
 * gc_obj_list pass. */
static void js_shared_source_shrink_commit_multi(JSRuntime *rt, QJSSharedSource *sh,
                                                 JSFunctionBytecode **bcs, uint32_t expected)
{
    char *stack_copies[32];
    char **copies = stack_copies;
    uint32_t i;

    if (expected == 0)
        return;
    if (rt->malloc_state.malloc_limit != 0 &&
        rt->malloc_state.malloc_size + (size_t)sh->live_bytes > rt->malloc_state.malloc_limit) {
        return;
    }
    if (expected > 32u) {
        copies = js_malloc_rt(rt, (size_t)expected * sizeof(*copies));
        if (!copies)
            return;
    }

    for (i = 0; i < expected; i++) {
        copies[i] = js_malloc_rt(rt, (size_t)bcs[i]->source_len + 1u);
        if (!copies[i]) {
            while (i > 0)
                js_free_rt(rt, copies[--i]);
            goto cleanup;
        }
        memcpy(copies[i], bcs[i]->source, (size_t)bcs[i]->source_len);
        copies[i][bcs[i]->source_len] = '\0';
    }
    for (i = 0; i < expected; i++)
        bcs[i]->source = copies[i];
    js_shared_source_unlink_and_free(rt, sh);

cleanup:
    if (copies != stack_copies)
        js_free_rt(rt, copies);
}

/* Detach surviving slices from any shared source whose live slice bytes dropped
 * below half of the backing block, preventing small escaping closures from
 * pinning large outer script sources across GC cycles. Uses a single O(G log M)
 * gc_obj_list pass to handle single-slice blocks and bucket multi-slice blocks
 * for per-block atomic commit/rollback. */
static void js_shared_source_shrink_bloated(JSRuntime *rt)
{
    QJSSharedSource *sh, *next;
    int any_single = 0;
    uint32_t total_multi_refs = 0;
    JSFunctionBytecode *stack_bcs[64];
    JSFunctionBytecode **flat_bcs = NULL;
    struct list_head *el;

    if (!rt->shared_source_list || rt->in_free || rt->compile_input_start != NULL)
        return;
    for (sh = rt->shared_source_list; sh; sh = sh->next) {
        sh->shrink_flag = 0;
        sh->shrink_off = 0;
        sh->shrink_found = 0;
        if (sh->ref_count > 0 && sh->live_bytes * 2u < (uint64_t)sh->len) {
            if (sh->ref_count == 1u) {
                sh->shrink_flag = 1u;
                any_single = 1;
            } else if (rt->malloc_state.malloc_limit == 0 ||
                       rt->malloc_state.malloc_size + (size_t)sh->live_bytes <=
                           rt->malloc_state.malloc_limit) {
                if (sh->ref_count <= UINT32_MAX - total_multi_refs) {
                    sh->shrink_flag = 2u;
                    sh->shrink_off = total_multi_refs;
                    total_multi_refs += sh->ref_count;
                }
            }
        }
    }
    if (!any_single && total_multi_refs == 0)
        return;

    if (total_multi_refs > 0) {
        if (total_multi_refs <= 64u) {
            flat_bcs = stack_bcs;
        } else {
            flat_bcs = js_malloc_rt(rt, (size_t)total_multi_refs * sizeof(*flat_bcs));
            if (!flat_bcs && !any_single) {
                for (sh = rt->shared_source_list; sh; sh = sh->next)
                    sh->shrink_flag = 0;
                return;
            }
        }
    }

    list_for_each(el, &rt->gc_obj_list)
    {
#ifdef QJS_HYBRID_GC_H
        if (el == &rt->hybrid_gc_boundary.node.link)
            continue;
#endif
#ifdef QJS_TEST_CTOR_CACHE_PROBES
        g_qjs_test_ss_shrink_gc_visits++;
#endif
        JSGCObjectHeader *gp = list_entry(el, JSGCObjectHeader, link);
        if (JS_GC_TYPE(gp) != JS_GC_OBJ_TYPE_FUNCTION_BYTECODE)
            continue;
        JSFunctionBytecode *b = (JSFunctionBytecode *)gp;
        if (!b->source)
            continue;
        sh = js_shared_source_find(rt, b->source);
        if (!sh || sh->shrink_flag == 0)
            continue;
        if (sh->shrink_flag == 1u) {
            char *copy = js_malloc_rt(rt, (size_t)b->source_len + 1u);
            if (!copy)
                continue;
            memcpy(copy, b->source, (size_t)b->source_len);
            copy[b->source_len] = '\0';
            b->source = copy;
            uint64_t drop = (uint64_t)b->source_len + 1u;
            sh->live_bytes = (sh->live_bytes > drop) ? (sh->live_bytes - drop) : 0;
            if (--sh->ref_count == 0)
                js_shared_source_unlink_and_free(rt, sh);
        } else if (sh->shrink_flag == 2u && flat_bcs != NULL) {
            if (sh->shrink_found < sh->ref_count)
                flat_bcs[sh->shrink_off + sh->shrink_found] = b;
            sh->shrink_found++;
        }
    }

    if (flat_bcs != NULL) {
        for (sh = rt->shared_source_list; sh; sh = next) {
            next = sh->next;
            if (sh->shrink_flag == 2u && sh->shrink_found == sh->ref_count) {
                js_shared_source_shrink_commit_multi(rt, sh, &flat_bcs[sh->shrink_off],
                                                     sh->ref_count);
            }
        }
        if (flat_bcs != stack_bcs)
            js_free_rt(rt, flat_bcs);
    }

    for (sh = rt->shared_source_list; sh; sh = sh->next)
        sh->shrink_flag = 0;
}

#endif
