/* Regression & behavioral verification for Wave G1.5 GUI Frame-Budget GC Scheduler:
 * - Public API validation & null safety (QJS_SetGCScheduler, QJS_SetGCFrameMode, QJS_RunGCIdle)
 * - S1 + G1.5-1: 20k-node subtree peak-shaving & bounded VSync drain without double list_del
 * - G1.5-2: Pure-JS deferrability whitelist (WeakRef / prototype / ArrayBuffer / C finalizer)
 *           and JS_FreeContext top-level drain before --ref_count
 * - G1.5-3: Pre-Minor quantitative drain preventing dead young-cycle promotion
 * - G1.5-4: Strictly read-only JS_ComputeMemoryUsage while deferred_free_stack is non-empty
 * - S2 + G1.5-5: In-frame Full-GC suppression + cold-start EMA==0 large-heap guard */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs-turbo.h"
#include "quickjs.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef FORCE_GC_AT_MALLOC
#define G15_TREE_NODES "400"
#define G15_WEAK_NODES "300"
#define G15_OLD_PAD "64"
#define G15_MINOR_TREE "300"
#define G15_RESIDENT_NODES "400"
#else
#define G15_TREE_NODES "20000"
#define G15_WEAK_NODES "3000"
#define G15_OLD_PAD "16000"
#define G15_MINOR_TREE "4000"
#define G15_RESIDENT_NODES "30000"
#endif

static JSValue eval_val(JSContext *ctx, const char *code, const char *filename)
{
    return JS_Eval(ctx, code, strlen(code), filename, JS_EVAL_TYPE_GLOBAL);
}

static int32_t eval_int32(JSContext *ctx, const char *code, const char *filename)
{
    JSValue val = eval_val(ctx, code, filename);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "eval_int32 EXCEPTION in %s: %s\n", filename, s ? s : "(null)");
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        assert(0);
    }
    int32_t out = 0;
    assert(JS_ToInt32(ctx, &out, val) == 0);
    JS_FreeValue(ctx, val);
    return out;
}

static bool fast_rc_active(JSRuntime *rt)
{
    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    return info.hybrid_gc_compiled && !getenv("QJS_DISABLE_HYBRID_GC") &&
           !getenv("QJS_DISABLE_FAST_RC");
}

static void test_api_validation_and_null_safety(void)
{
    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(NULL);
    QJS_GCSchedulerConfigInit(&cfg);
    assert(cfg.struct_size == sizeof(cfg));
    assert(cfg.sync_free_budget == 0);
    assert(cfg.max_deferred_objs == 0);
    assert(cfg.reserved[0] == 0 && cfg.reserved[1] == 0);

    assert(QJS_SetGCScheduler(NULL, &cfg) < 0);
    QJS_SetGCFrameMode(NULL, 1);
    assert(QJS_RunGCIdle(NULL, 1500) == QJS_GC_IDLE_DONE);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    assert(QJS_SetGCScheduler(rt, NULL) < 0);

    QJSGCSchedulerConfig bad = cfg;
    bad.struct_size = 4;
    assert(QJS_SetGCScheduler(rt, &bad) < 0);

    bad = cfg;
    bad.reserved[0] = 1;
    assert(QJS_SetGCScheduler(rt, &bad) < 0);

    bad = cfg;
    bad.reserved[1] = 2;
    assert(QJS_SetGCScheduler(rt, &bad) < 0);

    /* struct_size == 0 is accepted for exact header-matched callers when Fast RC is active,
     * and rejected (< 0) when Hybrid GC / Fast RC is disabled (QJT-1216-02). */
    cfg.struct_size = 0;
    cfg.sync_free_budget = 256;
    if (fast_rc_active(rt))
        assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    else
        assert(QJS_SetGCScheduler(rt, &cfg) < 0);

    /* Resetting sync_free_budget = 0 succeeds cleanly. */
    QJS_GCSchedulerConfigInit(&cfg);
    assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);

    JS_FreeRuntime(rt);
}

static void test_s1_subtree_peak_shaving_and_readonly_mem_usage(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);

    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 128;
    cfg.max_deferred_objs = 65536;
    if (fast_rc_active(rt))
        assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    else
        assert(QJS_SetGCScheduler(rt, &cfg) < 0);

    /* Build a wide + deep pure-JS component tree (objects, arrays, closures). */
    int32_t built = eval_int32(ctx,
                               "function buildTree(n) {"
                               "  const root = { kind: 'root', children: [] };"
                               "  let cur = root;"
                               "  for (let i = 0; i < n; i++) {"
                               "    const v = i;"
                               "    const node = {"
                               "      id: i,"
                               "      tag: 'node',"
                               "      items: [i, i + 1, { sub: i }],"
                               "      handler: function() { return v; },"
                               "      next: null"
                               "    };"
                               "    if ((i & 7) === 0) {"
                               "      root.children.push(node);"
                               "      cur = node;"
                               "    } else {"
                               "      cur.next = node;"
                               "      cur = node;"
                               "    }"
                               "  }"
                               "  return root;"
                               "}"
                               "globalThis.__tree = buildTree(" G15_TREE_NODES ");"
                               "globalThis.__tree.children.length;",
                               "g15_tree_build.js");
    assert(built > 0);

    JSMemoryUsage mem_live, mem_drop1, mem_drop2, mem_drained;
    JS_ComputeMemoryUsage(rt, &mem_live);

    /* Drop root: under sync_free_budget=128 most of the tree stays queued on
     * hybrid_deferred_free_stack instead of blocking the frame synchronously. */
    assert(eval_int32(ctx, "globalThis.__tree = null; 1;", "g15_tree_drop.js") == 1);

    /* G1.5-4: JS_ComputeMemoryUsage MUST be strictly read-only (zero drain/mutation). */
    JS_ComputeMemoryUsage(rt, &mem_drop1);
    JS_ComputeMemoryUsage(rt, &mem_drop2);
    assert(mem_drop1.malloc_count == mem_drop2.malloc_count);
    assert(mem_drop1.malloc_size == mem_drop2.malloc_size);
    assert(mem_drop1.obj_count == mem_drop2.obj_count);

#ifndef FORCE_GC_AT_MALLOC
    if (info.hybrid_gc_compiled && !getenv("QJS_DISABLE_HYBRID_GC") &&
        !getenv("QJS_DISABLE_FAST_RC") && !getenv("QJS_DISABLE_ZCT")) {
        /* Peak-shaving must have deferred a significant fraction of the 20k tree. */
        assert(mem_drop1.malloc_size > mem_live.malloc_size / 2);
    }
#endif

    /* Drive bounded VSync idle slices until completely drained (tests G1.5-1 unlinked loop). */
    int slices = 0;
    QJSGCIdleStatus st = QJS_GC_IDLE_MORE_WORK;
    while (st != QJS_GC_IDLE_DONE && slices < 5000) {
        st = QJS_RunGCIdle(rt, 200);
        slices++;
    }
    assert(st == QJS_GC_IDLE_DONE);

    JS_ComputeMemoryUsage(rt, &mem_drained);
#ifndef FORCE_GC_AT_MALLOC
    if (info.hybrid_gc_compiled && !getenv("QJS_DISABLE_HYBRID_GC") &&
        !getenv("QJS_DISABLE_FAST_RC") && !getenv("QJS_DISABLE_ZCT")) {
        assert(mem_drained.malloc_size < mem_live.malloc_size / 2);
    }
#endif

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* --- Test 3 (G1.5-2): WeakRef, Prototype, ArrayBuffer alias & C finalizer invariants --- */
static JSClassID g_host_handle_class_id = 0;
static int g_host_handle_finalized = 0;
static int g_host_abuf_freed = 0;

static void host_handle_finalizer(JSRuntime *rt, JSValue val)
{
    (void)rt;
    (void)val;
    g_host_handle_finalized++;
}

static void *host_abuf_realloc(JSRuntime *rt, void *opaque, void *ptr, size_t size)
{
    (void)rt;
    (void)opaque;
    if (size == 0) {
        free(ptr);
        g_host_abuf_freed++;
        return NULL;
    }
    return realloc(ptr, size);
}

static JSValue js_make_host_handle(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewObjectClass(ctx, g_host_handle_class_id);
}

static JSValue js_make_host_abuf_pair(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    uint8_t *buf = (uint8_t *)malloc(64);
    assert(buf != NULL);
    memset(buf, 0x5A, 64);
    JSValue ab = JS_NewArrayBuffer(ctx, buf, 64, 0, host_abuf_realloc, NULL, false);
    assert(!JS_IsException(ab));
#if !defined(QJS_TEST_HAS_CORE_OVERLAY) || QJS_TEST_HAS_CORE_OVERLAY
    JSValue alias = QJS_NewArrayBufferAlias(ctx, ab);
    assert(!JS_IsException(alias));
#else
    JSValue alias = JS_DupValue(ctx, ab);
#endif
    JSValue pair = JS_NewArray(ctx);
    assert(!JS_IsException(pair));
    assert(JS_SetPropertyUint32(ctx, pair, 0, ab) >= 0);
    assert(JS_SetPropertyUint32(ctx, pair, 1, alias) >= 0);
    return pair;
}

static void test_g1_5_2_non_deferral_whitelist_and_weakrefs(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    g_host_handle_class_id = 0;
    g_host_handle_finalized = 0;
    g_host_abuf_freed = 0;
    JS_NewClassID(rt, &g_host_handle_class_id);
    JSClassDef def = {"HostHandle", host_handle_finalizer, NULL, NULL, NULL};
    assert(JS_NewClass(rt, g_host_handle_class_id, &def) == 0);

    JSValue global = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, global, "makeHostHandle",
                             JS_NewCFunction(ctx, js_make_host_handle, "makeHostHandle", 0)) >= 0);
    assert(JS_SetPropertyStr(ctx, global, "makeHostAbufPair",
                             JS_NewCFunction(ctx, js_make_host_abuf_pair, "makeHostAbufPair", 0)) >=
           0);
    JS_FreeValue(ctx, global);

    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 64;
    if (fast_rc_active(rt))
        assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    else
        assert(QJS_SetGCScheduler(rt, &cfg) < 0);

    /* Direct shallow drop of custom C handle + ArrayBuffer alias must finalize synchronously. */
    assert(eval_int32(ctx,
                      "{"
                      "  let h = makeHostHandle();"
                      "  let p = makeHostAbufPair();"
                      "  h = null; p = null;"
                      "}"
                      "1;",
                      "g15_shallow_sync.js") == 1);
    assert(g_host_handle_finalized == 1);
    assert(g_host_abuf_freed == 1);

    /* Deep mixed tree with WeakRefs, prototypes, C handles, and ArrayBuffer aliases. */
    int32_t expected_handles = eval_int32(ctx,
                                          "globalThis.__wrs = [];"
                                          "let handles = 0;"
                                          "{"
                                          "  const root = { children: [] };"
                                          "  for (let i = 0; i < " G15_WEAK_NODES "; i++) {"
                                          "    const box = { id: i, payload: [i, i + 1] };"
                                          "    if ((i & 31) === 0) {"
                                          "      const proto = { p: i };"
                                          "      const child = Object.create(proto);"
                                          "      child.x = i;"
                                          "      box.protoChild = child;"
                                          "      globalThis.__wrs.push(new WeakRef(proto));"
                                          "      globalThis.__wrs.push(new WeakRef(box));"
                                          "    }"
                                          "    if ((i & 63) === 0) {"
                                          "      box.h = makeHostHandle();"
                                          "      box.ab = makeHostAbufPair();"
                                          "      handles++;"
                                          "    }"
                                          "    root.children.push(box);"
                                          "  }"
                                          "  globalThis.__mixedTree = root;"
                                          "}"
                                          "handles;",
                                          "g15_mixed_build.js");

    /* Drop tree and probe WeakRefs repeatedly while draining step-by-step via QJS_RunGCIdle. */
    assert(eval_int32(ctx, "globalThis.__mixedTree = null; 1;", "g15_mixed_drop.js") == 1);

    for (int step = 0; step < 200; step++) {
        /* Deref every WeakRef while deferred nodes exist: must NEVER touch poisoned/rc==0 obj. */
        assert(eval_int32(ctx,
                          "var sum = 0;"
                          "for (const w of globalThis.__wrs) {"
                          "  const o = w.deref();"
                          "  if (o !== undefined) sum += (o.id | o.p | 1);"
                          "}"
                          "sum >= 0 ? 1 : 0;",
                          "g15_wr_probe.js") == 1);
        if (QJS_RunGCIdle(rt, 100) == QJS_GC_IDLE_DONE)
            break;
    }
    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    JS_RunGC(rt);

    /* After complete drain + GC, all WeakRefs must be cleared and all C resources finalized. */
    int32_t alive_wrs = eval_int32(ctx,
                                   "let alive = 0;"
                                   "for (const w of globalThis.__wrs) {"
                                   "  if (w.deref() !== undefined) alive++;"
                                   "}"
                                   "alive;",
                                   "g15_wr_done.js");
    assert(alive_wrs == 0);
    assert(g_host_handle_finalized == 1 + expected_handles);
    assert(g_host_abuf_freed == 1 + expected_handles);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* --- Test 4 (G1.5-2): JS_FreeContext top-level drain prevents autoinit ctx ref leak --- */
static void test_g1_5_2_free_context_drains_deferred_before_decref(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 32;
    if (fast_rc_active(rt))
        assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    else
        assert(QJS_SetGCScheduler(rt, &cfg) < 0);

    assert(eval_int32(ctx,
                      "{"
                      "  const arr = [];"
                      "  for (let i = 0; i < 2000; i++) {"
                      "    arr.push({ idx: i, nested: { a: i, b: [i, i + 1] } });"
                      "  }"
                      "  globalThis.__pending = arr;"
                      "}"
                      "globalThis.__pending = null;"
                      "1;",
                      "g15_ctx_drain.js") == 1);

    /* Immediately free context & runtime without calling QJS_RunGCIdle: must drain cleanly. */
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* --- Test 5 (G1.5-3 + S2 + G1.5-5): Pre-Minor drain, in-frame suppression & cold-start EMA --- */
static void test_s2_in_frame_suppression_and_cold_start_ema_guard(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);

    /* Build a large resident heap (> 3 MiB on normal builds) and establish old-gen boundary. */
    assert(eval_int32(ctx,
                      "globalThis.__resident = [];"
                      "for (let i = 0; i < " G15_RESIDENT_NODES "; i++) {"
                      "  globalThis.__resident.push({ a: i, b: i + 1, c: i + 2, d: i + 3 });"
                      "}"
                      "globalThis.__resident.length;",
                      "g15_resident.js") == atoi(G15_RESIDENT_NODES));
    /* Note: JS_RunGC directly does NOT warm hybrid_full_gc_ema_us (still 0 -> tests G1.5-5!). */
    JS_RunGC(rt);

    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 128;
    if (fast_rc_active(rt))
        assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    else
        assert(QJS_SetGCScheduler(rt, &cfg) < 0);

    /* Enter latency-critical GUI render frame: suppress Full GC escalation. */
    QJS_SetGCFrameMode(rt, 1);

    /* G1.5-3: Unmount a young tree containing cyclic pairs + WeakRefs while in-frame,
     * then allocate enough young garbage to trigger automatic GC inside the frame. */
    assert(eval_int32(ctx,
                      "globalThis.__cycleWRs = [];"
                      "{"
                      "  const sub = [];"
                      "  for (let i = 0; i < " G15_MINOR_TREE "; i++) {"
                      "    const a = { id: i };"
                      "    const b = { peer: a, tag: 'y' };"
                      "    a.peer = b;"
                      "    if ((i & 63) === 0) globalThis.__cycleWRs.push(new WeakRef(a));"
                      "    sub.push({ wrap: a, arr: [i, i + 1] });"
                      "  }"
                      "  globalThis.__sub = sub;"
                      "  globalThis.__sub = null;"
                      "}"
                      "/* Trigger repeated in-frame allocations to mark full_pending */"
                      "for (let round = 0; round < 16; round++) {"
                      "  for (let i = 0; i < " G15_OLD_PAD " / 8; i++) {"
                      "    const x = { k: i, r: round };"
                      "    const y = { x, arr: [i, x] };"
                      "    x.y = y;"
                      "  }"
                      "}"
                      "1;",
                      "g15_in_frame.js") == 1);

    QJS_SetGCFrameMode(rt, 0);

#ifndef FORCE_GC_AT_MALLOC
    if (info.hybrid_gc_compiled) {
        /* G1.5-5: On a ~6+ MiB resident heap with ema == 0, a tiny 50 us budget must NOT blow
         * the VSync slot by blindly running Full GC; after draining deferred frees it must
         * report QJS_GC_IDLE_FULL_PENDING (or DONE if full_pending wasn't needed). */
        QJSGCIdleStatus st = QJS_GC_IDLE_MORE_WORK;
        for (int i = 0; i < 500 && st == QJS_GC_IDLE_MORE_WORK; i++) {
            st = QJS_RunGCIdle(rt, 200);
        }
        /* Re-trigger with tiny 50 us budget if full_pending is set. */
        if (st == QJS_GC_IDLE_FULL_PENDING) {
            assert(QJS_RunGCIdle(rt, 50) == QJS_GC_IDLE_FULL_PENDING);
        }
    }
#endif

    /* Unbounded quiescent sweep must finish everything cleanly and calibrate EMA. */
    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    JS_RunGC(rt);

    int32_t alive = eval_int32(ctx,
                               "let n = 0;"
                               "for (const w of globalThis.__cycleWRs) {"
                               "  if (w.deref() !== undefined) n++;"
                               "}"
                               "n;",
                               "g15_cycle_wrs.js");
    assert(alive == 0);

    /* Test disabling hybrid_gc via JS_SetRuntimeTurboOptions while deferred items are queued. */
    assert(eval_int32(ctx,
                      "{"
                      "  const tmp = [];"
                      "  for (let i = 0; i < 1000; i++) tmp.push({ a: i, b: [i] });"
                      "  globalThis.__tmp = tmp;"
                      "}"
                      "globalThis.__tmp = null;"
                      "1;",
                      "g15_toggle_off.js") == 1);
    QJSTurboOptions topts;
    QJS_TurboOptionsInit(&topts);
    topts.hybrid_gc = QJS_TURBO_OFF;
    assert(JS_SetRuntimeTurboOptions(rt, &topts) == 0);
    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* --- Test 6 (Gate A-1): in_frame=1 with tight malloc_limit must not trigger false OOM --- */
static void test_gate_a1_in_frame_tight_limit_no_false_oom(void)
{
#ifdef FORCE_GC_AT_MALLOC
    return;
#else
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* Establish old-gen base (~800 KiB) containing ~500+ KiB of reclaimable cyclic pairs. */
    assert(eval_int32(ctx,
                      "globalThis.__keep = [];"
                      "for (let i = 0; i < 1200; i++) globalThis.__keep.push({ k: i, v: i + 1 });"
                      "globalThis.__oldCycles = [];"
                      "for (let i = 0; i < 2400; i++) {"
                      "  const a = { i, x: i + 1 };"
                      "  const b = { peer: a, y: i + 2 };"
                      "  a.peer = b;"
                      "  globalThis.__oldCycles.push(a);"
                      "}"
                      "globalThis.__oldCycles.length;",
                      "g15_a1_init.js") == 2400);
    JS_RunGC(rt);

    JSMemoryUsage mem;
    JS_ComputeMemoryUsage(rt, &mem);
    /* Tight limit: ~1 MiB above base so in-frame growth enters (lim - 512 KiB, 0.8 * lim]. */
    size_t lim = (size_t)mem.malloc_size + (1024u * 1024u);
    JS_SetMemoryLimit(rt, lim);

    /* Release old-gen cycles (still live in old-gen until Full GC) and enter frame mode. */
    assert(eval_int32(ctx, "globalThis.__oldCycles = null; 1;", "g15_a1_drop.js") == 1);
    QJS_SetGCFrameMode(rt, 1);

    /* Allocate ~1.1 MiB of live objects (> remaining headroom without reclaiming oldCycles,
     * well below limit once emergency Full GC reclaims oldCycles). Must NOT throw OOM. */
    int32_t ok = eval_int32(ctx,
                            "globalThis.__newLive = [];"
                            "for (let i = 0; i < 4200; i++) {"
                            "  globalThis.__newLive.push({ a: i, b: i + 1, c: i + 2, d: i + 3 });"
                            "}"
                            "globalThis.__newLive.length;",
                            "g15_a1_alloc.js");
    assert(ok == 4200);

    QJS_SetGCFrameMode(rt, 0);
    JS_SetMemoryLimit(rt, (size_t)-1);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#endif
}

/* --- Test 7 (Gate A-2): Deferred memory usage accounting parity (no phantom allocs) --- */
static void test_gate_a2_deferred_memory_usage_accounting_parity(void)
{
#ifdef FORCE_GC_AT_MALLOC
    return;
#else
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);

    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 64;
    if (fast_rc_active(rt))
        assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    else
        assert(QJS_SetGCScheduler(rt, &cfg) < 0);

    /* Mix inline-property objects, closures with inline var_refs, arrays, and dictionary shapes. */
    assert(eval_int32(ctx,
                      "{"
                      "  const arr = [];"
                      "  for (let i = 0; i < 4000; i++) {"
                      "    let captured = i;"
                      "    const dict = { a: i, tmp: i };"
                      "    delete dict.tmp;"
                      "    arr.push({"
                      "      a: i,"
                      "      b: i + 1,"
                      "      fn: () => captured,"
                      "      list: [i, i + 1],"
                      "      dict"
                      "    });"
                      "  }"
                      "  globalThis.__acctTree = arr;"
                      "}"
                      "1;",
                      "g15_a2_build.js") == 1);

    JSMemoryUsage mem_live, mem_def;
    JS_ComputeMemoryUsage(rt, &mem_live);
    assert(eval_int32(ctx, "globalThis.__acctTree = null; 1;", "g15_a2_drop.js") == 1);
    JS_ComputeMemoryUsage(rt, &mem_def);

    if (info.hybrid_gc_compiled && !getenv("QJS_DISABLE_HYBRID_GC") &&
        !getenv("QJS_DISABLE_FAST_RC") && !getenv("QJS_DISABLE_ZCT")) {
        /* Must NOT inflate memory_used_count with +4000 phantom inline-prop/closure blocks. */
        int64_t live_delta = mem_live.memory_used_count - mem_live.malloc_count;
        int64_t def_delta = mem_def.memory_used_count - mem_def.malloc_count;
        assert(def_delta <= live_delta + 64);
        assert(mem_def.array_count >= 3500);
        assert(mem_def.fast_array_count >= 3500);
    }

    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#endif
}

/* --- Test 8 (Gate B-1): Re-entrant QJS_SetGCScheduler / hybrid_gc toggle in C finalizer --- */
static JSClassID g_reentrant_class_id = 0;
static int g_reentrant_sched_rc = 0;
static int g_reentrant_opts_rc = 0;
static int g_reentrant_ran = 0;

static void reentrant_finalizer(JSRuntime *rt, JSValue val)
{
    (void)val;
    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 0;
    g_reentrant_sched_rc = QJS_SetGCScheduler(rt, &cfg);

    QJSTurboOptions topts;
    QJS_TurboOptionsInit(&topts);
    topts.hybrid_gc = QJS_TURBO_OFF;
    g_reentrant_opts_rc = JS_SetRuntimeTurboOptions(rt, &topts);
    g_reentrant_ran++;
}

static JSValue js_make_reentrant(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewObjectClass(ctx, g_reentrant_class_id);
}

static void test_gate_b1_reentrant_config_rejected_in_finalizer(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);

    g_reentrant_class_id = 0;
    g_reentrant_sched_rc = 0;
    g_reentrant_opts_rc = 0;
    g_reentrant_ran = 0;
    JS_NewClassID(rt, &g_reentrant_class_id);
    JSClassDef def = {"ReentrantGuard", reentrant_finalizer, NULL, NULL, NULL};
    assert(JS_NewClass(rt, g_reentrant_class_id, &def) == 0);

    JSValue global = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, global, "makeReentrant",
                             JS_NewCFunction(ctx, js_make_reentrant, "makeReentrant", 0)) >= 0);
    JS_FreeValue(ctx, global);

    assert(eval_int32(ctx,
                      "{"
                      "  let o = makeReentrant();"
                      "  o = null;"
                      "}"
                      "1;",
                      "g15_b1_reentrant.js") == 1);
    assert(g_reentrant_ran == 1);
    if (info.hybrid_gc_compiled) {
        assert(g_reentrant_sched_rc < 0);
        assert(g_reentrant_opts_rc < 0);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* --- Test 9 (QJT-1216-01): Lowering max_deferred_objs & idle slices must respect queue cap --- */
static void test_qjt_1216_01_lower_max_deferred_objs_and_idle_cap(void)
{
#ifdef FORCE_GC_AT_MALLOC
    return;
#else
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    if (!fast_rc_active(rt)) {
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return;
    }

    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 1;
    cfg.max_deferred_objs = 10000;
    assert(QJS_SetGCScheduler(rt, &cfg) == 0);

    /* Construct 200 wide-fanout parent arrays, each owning 8 child objects (1,800 dead objects),
     * then drop root so ~200 parent containers sit in hybrid_deferred_free_stack. */
    assert(eval_int32(ctx,
                      "{\n"
                      "  const roots = [];\n"
                      "  for (let i = 0; i < 200; i++) {\n"
                      "    const p = [];\n"
                      "    for (let j = 0; j < 8; j++) p.push({ i, j });\n"
                      "    roots.push(p);\n"
                      "  }\n"
                      "  globalThis.__wide = roots;\n"
                      "}\n"
                      "globalThis.__wide = null;\n"
                      "1;\n",
                      "qjt_1216_01_wide.js") == 1);

    JSMemoryUsage mem_before = {0}, mem_after_lower = {0}, mem_after_drain = {0};
    JS_ComputeMemoryUsage(rt, &mem_before);

    /* Lower max_deferred_objs to 10 (keeping sync_free_budget = 1): excess parents must be freed
     * synchronously along with their children rather than re-expanding deferred_free_stack. */
    cfg.max_deferred_objs = 10;
    assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    JS_ComputeMemoryUsage(rt, &mem_after_lower);

    /* Bounded idle slice must continue shrinking remaining dead objects, never inflating queue. */
    (void)QJS_RunGCIdle(rt, 1);
    JSMemoryUsage mem_after_slice = {0};
    JS_ComputeMemoryUsage(rt, &mem_after_slice);
    assert(mem_after_slice.obj_count <= mem_after_lower.obj_count);

    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    JS_ComputeMemoryUsage(rt, &mem_after_drain);

    /* At most 10 deferred parent arrays (each holding 8 child objects => <= 90 objects total)
     * may remain queued after lowering max_deferred_objs to 10 (previously 1,610 remained!). */
    assert(mem_before.obj_count > mem_after_drain.obj_count + 1000);
    assert(mem_after_lower.obj_count <= mem_after_drain.obj_count + 90);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#endif
}

/* --- Test 10 (QJT-1216-02): Disabled hybrid_gc rejects budget > 0 & resets symmetrically --- */
static void test_qjt_1216_02_disabled_hybrid_gc_and_symmetric_toggle(void)
{
#ifdef FORCE_GC_AT_MALLOC
    return;
#else
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    if (!fast_rc_active(rt)) {
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return;
    }

    QJSGCSchedulerConfig cfg, zero_cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    QJS_GCSchedulerConfigInit(&zero_cfg);
    cfg.sync_free_budget = 64;
    cfg.max_deferred_objs = 1024;
    assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    QJS_SetGCFrameMode(rt, 1);

    /* Disabling hybrid_gc must reset scheduler settings symmetrically and reject budget > 0. */
    QJSTurboOptions topts;
    QJS_TurboOptionsInit(&topts);
    topts.hybrid_gc = QJS_TURBO_OFF;
    assert(JS_SetRuntimeTurboOptions(rt, &topts) == 0);

    assert(QJS_SetGCScheduler(rt, &cfg) < 0);
    assert(QJS_SetGCScheduler(rt, &zero_cfg) == 0);

    /* Re-enabling hybrid_gc must start with sync_free_budget == 0 (symmetric with in_frame == 0):
     * dropping a large tree must free synchronously without queueing deferred objects. */
    topts.hybrid_gc = QJS_TURBO_ON;
    assert(JS_SetRuntimeTurboOptions(rt, &topts) == 0);

    assert(eval_int32(ctx,
                      "{\n"
                      "  const arr = [];\n"
                      "  for (let i = 0; i < 2000; i++) arr.push({ a: i, b: [i] });\n"
                      "  globalThis.__sym = arr;\n"
                      "}\n"
                      "globalThis.__sym = null;\n"
                      "1;\n",
                      "qjt_1216_02_sym.js") == 1);
    JSMemoryUsage mem_before_idle = {0}, mem_after_idle = {0};
    JS_ComputeMemoryUsage(rt, &mem_before_idle);
    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    JS_ComputeMemoryUsage(rt, &mem_after_idle);
    assert(mem_before_idle.obj_count == mem_after_idle.obj_count);

    /* Re-enabling scheduler explicitly after hybrid_gc=ON succeeds and defers again. */
    assert(QJS_SetGCScheduler(rt, &cfg) == 0);
    assert(eval_int32(ctx,
                      "{\n"
                      "  const arr = [];\n"
                      "  for (let i = 0; i < 2000; i++) arr.push({ a: i, b: [i] });\n"
                      "  globalThis.__sym2 = arr;\n"
                      "}\n"
                      "globalThis.__sym2 = null;\n"
                      "1;\n",
                      "qjt_1216_02_rearm.js") == 1);
    JS_ComputeMemoryUsage(rt, &mem_before_idle);
    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    JS_ComputeMemoryUsage(rt, &mem_after_idle);
    assert(mem_before_idle.obj_count > mem_after_idle.obj_count + 500);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#endif
}

static void test_qjt_1217_01_no_core_overlay_allow_dynamic_code(void)
{
#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
    /* QJT-1217-01: Under QJS_TURBO_NO_CORE_OVERLAY, QJS_SetAllowDynamicCode(ctx, false)
     * must fail-closed by raising InternalError and leaving QJS_GetAllowDynamicCode == true. */
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJS_SetAllowDynamicCode(NULL, false);
    QJS_SetAllowDynamicCode(ctx, true);
    assert(!JS_HasException(ctx));
    assert(QJS_GetAllowDynamicCode(ctx) == true);

    QJS_SetAllowDynamicCode(ctx, false);
    assert(JS_HasException(ctx));
    assert(QJS_GetAllowDynamicCode(ctx) == true);

    JSValue ex = JS_GetException(ctx);
    const char *msg = JS_ToCString(ctx, ex);
    assert(msg != NULL && strstr(msg, "InternalError") != NULL);
    JS_FreeCString(ctx, msg);
    JS_FreeValue(ctx, ex);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#endif
}

static void test_idle_gc_old_gen_full_cap_escalation(void)
{
    /* Verify that VSync idle Minor GCs escalate hybrid_gc_full_pending once
     * retained Old-Gen cyclic garbage exceeds js_hybrid_full_cap(base), and that
     * an unbounded QJS_RunGCIdle(rt, 0) runs Full GC and reclaims it cleanly. */
#ifndef FORCE_GC_AT_MALLOC
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    if (!info.hybrid_gc_compiled || !fast_rc_active(rt)) {
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return;
    }

    /* Establish a > 2 MiB resident heap so small_old_gen == false and cold-start
     * Full GC estimate exceeds a tight 200 us VSync idle budget. */
    assert(eval_int32(ctx,
                      "globalThis.__idleRes = [];"
                      "for (let i = 0; i < " G15_RESIDENT_NODES "; i++) {"
                      "  globalThis.__idleRes.push({ a: i, b: i + 1, c: i + 2, d: i + 3 });"
                      "}"
                      "globalThis.__idleRes.length;",
                      "idle_oldgen_res.js") == atoi(G15_RESIDENT_NODES));
    JS_RunGC(rt);
    JSMemoryUsage base_mu;
    JS_ComputeMemoryUsage(rt, &base_mu);

    QJSGCSchedulerConfig cfg;
    QJS_GCSchedulerConfigInit(&cfg);
    cfg.sync_free_budget = 128;
    assert(QJS_SetGCScheduler(rt, &cfg) == 0);

    /* Promote dead cyclic waves into Old Gen across simulated GUI frames until
     * retained Old-Gen cycles exceed js_hybrid_full_cap(base) and QJS_RunGCIdle
     * escalates to QJS_GC_IDLE_FULL_PENDING under a tight 200 us budget. */
    bool saw_full_pending = false;
    for (int wave = 0; wave < 24 && !saw_full_pending; wave++) {
        QJS_SetGCFrameMode(rt, 1);
        assert(eval_int32(ctx,
                          "(function(){"
                          "  var hold = [];"
                          "  for (var i = 0; i < 1500; i++) {"
                          "    var a = { id: i, pad: [i, i + 1, i + 2, i + 3] };"
                          "    var b = { back: a, tag: 'cyc_' + i };"
                          "    a.peer = b;"
                          "    hold.push(a);"
                          "  }"
                          "  globalThis.__waveKeep = hold;"
                          "  return hold.length;"
                          "})();",
                          "idle_oldgen_wave.js") == 1500);
        QJS_SetGCFrameMode(rt, 0);
        /* Run idle Minor GC while rooted -> promotes cyclic pairs into Old Gen. */
        QJSGCIdleStatus st = QJS_RunGCIdle(rt, 200);
        while (st == QJS_GC_IDLE_MORE_WORK)
            st = QJS_RunGCIdle(rt, 200);
        if (st == QJS_GC_IDLE_FULL_PENDING)
            saw_full_pending = true;
        QJS_SetGCFrameMode(rt, 1);
        assert(eval_int32(ctx, "globalThis.__waveKeep = null; 1;", "idle_oldgen_drop.js") == 1);
        QJS_SetGCFrameMode(rt, 0);
        st = QJS_RunGCIdle(rt, 200);
        while (st == QJS_GC_IDLE_MORE_WORK)
            st = QJS_RunGCIdle(rt, 200);
        if (st == QJS_GC_IDLE_FULL_PENDING)
            saw_full_pending = true;
    }
    assert(saw_full_pending);

    /* Unbounded quiescent slice must complete Full GC + flush empty arenas cleanly. */
    assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
    JSMemoryUsage after_mu;
    JS_ComputeMemoryUsage(rt, &after_mu);
    assert(after_mu.malloc_size < base_mu.malloc_size + (512u * 1024u));

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#endif
}

int main(void)
{
    test_api_validation_and_null_safety();
    test_s1_subtree_peak_shaving_and_readonly_mem_usage();
    test_g1_5_2_non_deferral_whitelist_and_weakrefs();
    test_g1_5_2_free_context_drains_deferred_before_decref();
    test_s2_in_frame_suppression_and_cold_start_ema_guard();
    test_gate_a1_in_frame_tight_limit_no_false_oom();
    test_gate_a2_deferred_memory_usage_accounting_parity();
    test_gate_b1_reentrant_config_rejected_in_finalizer();
    test_qjt_1216_01_lower_max_deferred_objs_and_idle_cap();
    test_qjt_1216_02_disabled_hybrid_gc_and_symmetric_toggle();
    test_qjt_1217_01_no_core_overlay_allow_dynamic_code();
    test_idle_gc_old_gen_full_cap_escalation();
    printf("GC_FRAME_SCHEDULER_PASS\n");
    return 0;
}
