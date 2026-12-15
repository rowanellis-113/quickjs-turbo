/* Targeted regression tests for Hybrid GC Wave G1:
 * - G1.1: Zeno-safe malloc_limit clamp + 512 KiB min step without premature OOM
 * - G1.2-B: Property IC prune epoch + dead-shape / prototype invalidation safety
 * - G1.3: Inline BYTECODE_FUNCTION + VAR_REF walker in Minor & Full GC
 * - G1.4: Batched cycle teardown, old-gen drop from young cycle, and Zombie
 *         JS_IsLiveObject() visibility invariant */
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
#define WAVE1_LIVE_INIT_COUNT "80"
#define WAVE1_CYC_INIT_COUNT "60"
#define WAVE1_CYC_CHURN_COUNT "80"
#define WAVE1_ZOMBIE_ROUNDS "2"
#define WAVE1_ZOMBIE_EXPECTED (2 * 7)
#define WAVE1_ZOMBIE_DEAD_EXPECTED (2 * 6)
#define WAVE1_OLD_HEAP_COUNT "64"
#define WAVE1_TRACKER_COUNT "16"
#define WAVE1_YOUNG_CHURN_COUNT "64"
#define WAVE1_IC_PAD_COUNT "64"
#define WAVE1_IC_ROUNDS "2"
#define WAVE1_IC_YOUNG_CHURN "32"
#else
#define WAVE1_LIVE_INIT_COUNT "3000"
#define WAVE1_CYC_INIT_COUNT "2000"
#define WAVE1_CYC_CHURN_COUNT "3000"
#define WAVE1_ZOMBIE_ROUNDS "16"
#define WAVE1_ZOMBIE_EXPECTED (16 * 7)
#define WAVE1_ZOMBIE_DEAD_EXPECTED (16 * 6)
#define WAVE1_OLD_HEAP_COUNT "16000"
#define WAVE1_TRACKER_COUNT "64"
#define WAVE1_YOUNG_CHURN_COUNT "12000"
#define WAVE1_IC_PAD_COUNT "12000"
#define WAVE1_IC_ROUNDS "6"
#define WAVE1_IC_YOUNG_CHURN "3000"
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

static bool is_partial_hybrid_gc_active(JSRuntime *rt)
{
    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    return info.hybrid_gc_compiled && getenv("QJS_DISABLE_HYBRID_GC") == NULL &&
           getenv("QJS_DISABLE_PARTIAL_CYCLE") == NULL;
}

/* --- Test 1 (G1.1): Tight malloc_limit must not Zeno-spin or prematurely OOM --- */
static void test_g1_1_memory_limit_zeno_and_cyclic_reclaim(void)
{
    /* Subtest A: Allocating live data against a tight limit must hit OOM cleanly
     * and back off threshold after zero-reclaim saturation (no Zeno Full-GC spin). */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        const bool partial_hybrid_active = is_partial_hybrid_gc_active(rt);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        assert(eval_int32(ctx,
                          "globalThis.__live = [];"
                          "for (let i = 0; i < " WAVE1_LIVE_INIT_COUNT "; i++) {"
                          "  globalThis.__live.push({ a: i, b: i + 1, c: i + 2, d: i + 3 });"
                          "}"
                          "globalThis.__retryOom = function() {"
                          "  let c = 0, head = null;"
                          "  for (let i = 0; i < 50000; i++) {"
                          "    try { head = { next: head, x: i }; }"
                          "    catch (e) { c++; if (c >= 200) break; }"
                          "  }"
                          "  return c;"
                          "};"
                          "globalThis.__live.length;",
                          "g1_1_live_init.js") == atoi(WAVE1_LIVE_INIT_COUNT));
        JS_RunGC(rt);

        JSMemoryUsage mem;
        JS_ComputeMemoryUsage(rt, &mem);
        size_t tight_limit = (size_t)mem.malloc_size + (96u * 1024u);
        JS_SetMemoryLimit(rt, tight_limit);
        if (partial_hybrid_active) {
            assert(JS_GetGCThreshold(rt) < tight_limit);
        }

        JSValue global = JS_GetGlobalObject(ctx);
        JSValue fn = JS_GetPropertyStr(ctx, global, "__retryOom");
        JSValue res = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, global);
        if (JS_IsException(res)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
        } else {
            int32_t caught = 0;
            assert(JS_ToInt32(ctx, &caught, res) == 0);
            JS_FreeValue(ctx, res);
            assert(caught > 0);
        }
#ifndef FORCE_GC_AT_MALLOC
        /* Repeated try/catch allocation retries after zero-reclaim saturation must back off
         * malloc_gc_threshold >= tight_limit rather than Zeno-spinning Full GC on every catch. */
        if (partial_hybrid_active) {
            assert(JS_GetGCThreshold(rt) >= tight_limit);
        }
#endif

        JS_SetMemoryLimit(rt, (size_t)-1);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Subtest B: Cyclic garbage under a limit between base_next and after + 512 KiB
     * must still trigger GC before hitting malloc_limit (no premature OOM). */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        assert(eval_int32(ctx,
                          "globalThis.__hold = [];"
                          "for (let i = 0; i < " WAVE1_CYC_INIT_COUNT "; i++) {"
                          "  globalThis.__hold.push({ id: i, s: 'k' + (i & 31) });"
                          "}"
                          "globalThis.__hold.length;",
                          "g1_1_cyc_init.js") == atoi(WAVE1_CYC_INIT_COUNT));
        JS_RunGC(rt);

        JSMemoryUsage mem;
        JS_ComputeMemoryUsage(rt, &mem);
        /* Choose limit strictly above after + after/2 (~1.5x) yet below after + 512 KiB
         * when after is ~350-600 KiB. */
        size_t after = (size_t)mem.malloc_size;
        size_t headroom = (after >> 1) + (128u * 1024u);
        if (headroom > 448u * 1024u)
            headroom = 448u * 1024u;
        if (headroom < (after >> 1) + (64u * 1024u))
            headroom = (after >> 1) + (64u * 1024u);
        JS_SetMemoryLimit(rt, after + headroom);

        /* Allocate cyclic pairs without exceeding live budget. */
        int32_t ok = eval_int32(ctx,
                                "let n = 0;"
                                "for (let i = 0; i < " WAVE1_CYC_CHURN_COUNT "; i++) {"
                                "  const a = { i, tag: 'c' };"
                                "  const b = { peer: a, arr: [i, a] };"
                                "  a.peer = b;"
                                "  n++;"
                                "}"
                                "n;",
                                "g1_1_cyc_reclaim.js");
        assert(ok == atoi(WAVE1_CYC_CHURN_COUNT));

        JS_SetMemoryLimit(rt, (size_t)-1);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Subtest C (QJT-1215-03): Tight memory limit in (after + 32 KiB, 1.5 * after]
     * (e.g. 1.25x resident heap) must still clamp malloc_gc_threshold below malloc_limit
     * so cyclic garbage triggers GC instead of prematurely hitting OOM. Only active when
     * Partial Hybrid GC is enabled (stock QuickJS-NG keeps 1.5x threshold on JS_SetMemoryLimit). */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        if (is_partial_hybrid_gc_active(rt)) {
            JSContext *ctx = JS_NewContext(rt);
            assert(ctx != NULL);

            assert(
                eval_int32(ctx,
                           "globalThis.__tightBase = [];"
                           "for (let i = 0; i < " WAVE1_LIVE_INIT_COUNT "; i++) {"
                           "  globalThis.__tightBase.push({ a: i, b: i + 1, c: i + 2, d: i + 3 });"
                           "}"
                           "globalThis.__tightBase.length;",
                           "g1_1_tight_init.js") == atoi(WAVE1_LIVE_INIT_COUNT));
            JS_RunGC(rt);

            JSMemoryUsage mem;
            JS_ComputeMemoryUsage(rt, &mem);
            size_t after = (size_t)mem.malloc_size;
            /* 1.25x resident heap: strictly <= 1.5 * after, and > after + 32 KiB on normal runs. */
            size_t tight_limit = after + (after >> 2);
            if (tight_limit <= after + (64u * 1024u))
                tight_limit = after + (64u * 1024u);
            JS_SetMemoryLimit(rt, tight_limit);
            assert(JS_GetGCThreshold(rt) < tight_limit);

            int32_t ok = eval_int32(ctx,
                                    "let n = 0;"
                                    "for (let i = 0; i < " WAVE1_CYC_CHURN_COUNT "; i++) {"
                                    "  const a = { i, tag: 'tight' };"
                                    "  const b = { peer: a, arr: [i, a] };"
                                    "  a.peer = b;"
                                    "  n++;"
                                    "}"
                                    "n;",
                                    "g1_1_tight_cyc_reclaim.js");
            assert(ok == atoi(WAVE1_CYC_CHURN_COUNT));

            JS_SetMemoryLimit(rt, (size_t)-1);
            JS_FreeContext(ctx);
        }
        JS_FreeRuntime(rt);
    }
}

/* --- Test 2 (G1.4): Zombie JS_IsLiveObject() visibility during cycle teardown --- */
typedef struct ZombieProbe {
    JSValue peer;
} ZombieProbe;

static JSClassID g_zombie_probe_class_id = 0;
static int g_zombie_finalized = 0;
static int g_zombie_saw_dead = 0;

static void zombie_probe_gc_mark(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark_func)
{
    ZombieProbe *zp = (ZombieProbe *)JS_GetOpaque(val, g_zombie_probe_class_id);
    if (zp) {
        JS_MarkValue(rt, zp->peer, mark_func);
    }
}

static void zombie_probe_finalizer(JSRuntime *rt, JSValue val)
{
    ZombieProbe *zp = (ZombieProbe *)JS_GetOpaque(val, g_zombie_probe_class_id);
    if (zp) {
        /* Calling JS_IsLiveObject on a cyclic peer that was already torn down earlier in
         * tmp_obj_list exercises the Zombie deferral invariant (no UAF / ASan poison). */
        bool live = JS_IsLiveObject(rt, zp->peer);
        if (!live)
            g_zombie_saw_dead++;
        JS_FreeValueRT(rt, zp->peer);
        free(zp);
    }
    g_zombie_finalized++;
}

static JSValue js_make_zombie_probe(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv)
{
    (void)this_val;
    assert(argc >= 1);
    JSValue obj = JS_NewObjectClass(ctx, g_zombie_probe_class_id);
    assert(!JS_IsException(obj));
    ZombieProbe *zp = (ZombieProbe *)malloc(sizeof(*zp));
    assert(zp != NULL);
    zp->peer = JS_DupValue(ctx, argv[0]);
    JS_SetOpaque(obj, zp);
    return obj;
}

static void test_g1_4_zombie_is_live_object_invariant(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    g_zombie_probe_class_id = 0;
    g_zombie_finalized = 0;
    g_zombie_saw_dead = 0;

    JS_NewClassID(rt, &g_zombie_probe_class_id);
    JSClassDef def = {"ZombieProbe", zombie_probe_finalizer, zombie_probe_gc_mark, NULL, NULL};
    assert(JS_NewClass(rt, g_zombie_probe_class_id, &def) == 0);

    JSValue global = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, global, "makeZombieProbe",
                             JS_NewCFunction(ctx, js_make_zombie_probe, "makeZombieProbe", 2)) >=
           0);
    JS_FreeValue(ctx, global);

    /* Exercise BOTH creation orders (peer before probe AND probe before peer) across:
     * 1. Inline-prop ordinary object
     * 2. Heap-prop ordinary object (>4 properties)
     * 3. Dense Array
     * 4. Bytecode closure capturing VarRef
     * 5. Prototype object (is_prototype = 1)
     * 6. Object with WeakRef (first_weak_ref != NULL) */
    int32_t created = eval_int32(
        ctx,
        "let created = 0;"
        "const weakRefs = [];"
        "function makeCycles() {"
        "  for (let i = 0; i < " WAVE1_ZOMBIE_ROUNDS "; i++) {"
        "    /* 1. Inline-prop object (peer first) */"
        "    {"
        "      const peer = { a: i, b: i + 1 };"
        "      const zp = makeZombieProbe(peer, false);"
        "      peer.zp = zp;"
        "      created++;"
        "    }"
        "    /* 2. Heap-prop object (probe first via indirection) */"
        "    {"
        "      const holder = {};"
        "      const zp = makeZombieProbe(holder, false);"
        "      holder.p0 = 0; holder.p1 = 1; holder.p2 = 2; holder.p3 = 3;"
        "      holder.p4 = 4; holder.p5 = 5; holder.p6 = zp;"
        "      created++;"
        "    }"
        "    /* 3. Dense Array cycle */"
        "    {"
        "      const arr = [1, 2, 3, 4];"
        "      const zp = makeZombieProbe(arr, false);"
        "      arr.push(zp);"
        "      created++;"
        "    }"
        "    /* 4. Closure + VarRef cycle */"
        "    {"
        "      let captured = i;"
        "      const fn = function() { return ++captured; };"
        "      const zp = makeZombieProbe(fn, false);"
        "      fn.zp = zp;"
        "      captured = zp;"
        "      created++;"
        "    }"
        "    /* 5a. Prototype object cycle (child shape created after zp => zp freed first) */"
        "    {"
        "      const proto = { base: i };"
        "      const child = Object.create(proto);"
        "      const zp = makeZombieProbe(proto, true);"
        "      proto.child = child;"
        "      child.zp = zp;"
        "      created++;"
        "    }"
        "    /* 5b. Prototype object cycle (child shape created before zp => proto freed first) */"
        "    {"
        "      const proto = { base: i };"
        "      const child = Object.create(proto);"
        "      child.zp = null;"
        "      const zp = makeZombieProbe(proto, false);"
        "      proto.child = child;"
        "      child.zp = zp;"
        "      created++;"
        "    }"
        "    /* 6. WeakRef-tracked object cycle */"
        "    {"
        "      const tracked = { k: i };"
        "      weakRefs.push(new WeakRef(tracked));"
        "      const zp = makeZombieProbe(tracked, false);"
        "      tracked.zp = zp;"
        "      created++;"
        "    }"
        "  }"
        "}"
        "makeCycles();"
        "globalThis.__weakRefs = weakRefs;"
        "created;",
        "g1_4_zombie.js");

    assert(created == WAVE1_ZOMBIE_EXPECTED);
    JS_RunGC(rt);
    assert(g_zombie_finalized == created);
#ifdef FORCE_GC_AT_MALLOC
    assert(g_zombie_saw_dead > 0);
#else
    assert(g_zombie_saw_dead == WAVE1_ZOMBIE_DEAD_EXPECTED);
#endif

    int32_t alive_wr = eval_int32(ctx,
                                  "let alive = 0;"
                                  "for (const w of globalThis.__weakRefs) {"
                                  "  if (w.deref() !== undefined) alive++;"
                                  "}"
                                  "alive;",
                                  "g1_4_zombie_wr.js");
    assert(alive_wr == 0);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* --- Test 3 (G1.3 + G1.4): Closure/VarRef/home_object cycles + Minor GC old-gen drop --- */
static JSClassID g_tracker_class_id = 0;
static int g_tracker_finalized = 0;

static void tracker_finalizer(JSRuntime *rt, JSValue val)
{
    (void)rt;
    (void)val;
    g_tracker_finalized++;
}

static JSValue js_make_tracker(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewObjectClass(ctx, g_tracker_class_id);
}

static void test_g1_3_g1_4_closure_varref_and_minor_old_drop(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    g_tracker_class_id = 0;
    g_tracker_finalized = 0;
    JS_NewClassID(rt, &g_tracker_class_id);
    JSClassDef def = {"OldTracker", tracker_finalizer, NULL, NULL, NULL};
    assert(JS_NewClass(rt, g_tracker_class_id, &def) == 0);

    JSValue global = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, global, "makeTracker",
                             JS_NewCFunction(ctx, js_make_tracker, "makeTracker", 0)) >= 0);
    JS_FreeValue(ctx, global);

    /* Build >1.5 MiB old-gen heap so Minor GC activates instead of small_old_gen Full GC.
     * Then promote old trackers, attach them only to dead young closure/object cycles,
     * and trigger Minor GC via young allocation churn. */
    int32_t expected =
        eval_int32(ctx,
                   "globalThis.__oldHeap = [];"
                   "for (let i = 0; i < " WAVE1_OLD_HEAP_COUNT "; i++) {"
                   "  globalThis.__oldHeap.push({ a: i, b: i + 1, c: i + 2, d: i + 3 });"
                   "}"
                   "globalThis.__oldTrackers = [];"
                   "for (let i = 0; i < " WAVE1_TRACKER_COUNT "; i++) {"
                   "  globalThis.__oldTrackers.push(makeTracker());"
                   "}"
                   "globalThis.__oldTrackers.length;",
                   "g1_3_old_setup.js");
    assert(expected == atoi(WAVE1_TRACKER_COUNT));

    /* Promote __oldHeap and __oldTrackers to old generation. */
    JS_RunGC(rt);
    assert(g_tracker_finalized == 0);

    /* Detach old trackers into dead young cycles (inline var_refs, heap >4 var_refs,
     * super home_object methods, extra closure own props, and arrays), then churn young gen. */
    int32_t churn_ok = eval_int32(
        ctx,
        "function buildYoungClosureCycles(trackers) {"
        "  for (let i = 0; i < trackers.length; i++) {"
        "    const t = trackers[i];"
        "    if ((i & 3) === 0) {"
        "      /* Inline var_refs (<=4) closure self-cycle + old tracker */"
        "      let v0 = t, v1 = null;"
        "      const fn = function() { return v0 && v1; };"
        "      v1 = fn;"
        "      fn.extra0 = 1; fn.extra1 = 2; fn.extra2 = 3; fn.extra3 = 4; fn.extra4 = fn;"
        "    } else if ((i & 3) === 1) {"
        "      /* Heap var_refs (>4) closure cycle + nested closure */"
        "      let a = t, b = 1, c = 2, d = 3, e = 4, f = null;"
        "      const outer = function() { return [a, b, c, d, e, f]; };"
        "      const inner = function() { return outer(); };"
        "      f = inner;"
        "    } else if ((i & 3) === 2) {"
        "      /* Method with home_object (super) in cycle */"
        "      const base = { x: i, t };"
        "      const derived = {"
        "        __proto__: base,"
        "        m() { return super.x; }"
        "      };"
        "      base.back = derived;"
        "      derived.m.self = derived;"
        "    } else {"
        "      /* Young object + array cycle holding last ref to old tracker */"
        "      const y1 = { t, n: i };"
        "      const y2 = [y1, { p: y1 }];"
        "      y1.arr = y2;"
        "    }"
        "  }"
        "}"
        "buildYoungClosureCycles(globalThis.__oldTrackers);"
        "globalThis.__oldTrackers = null;"
        "/* Churn young cycles to trigger Minor GC without calling JS_RunGC */"
        "for (let i = 0; i < " WAVE1_YOUNG_CHURN_COUNT "; i++) {"
        "  let x = i;"
        "  const fn = function() { return x; };"
        "  const o = { fn, idx: i };"
        "  x = o;"
        "}"
        "1;",
        "g1_3_minor_churn.js");
    assert(churn_ok == 1);

    /* Final Full GC guarantees every tracker (whether collected in Minor or Full) is finalized. */
    JS_RunGC(rt);
    assert(g_tracker_finalized == expected);

    /* Verify surviving old-gen cohort remained completely intact. */
    int32_t intact = eval_int32(ctx,
                                "let ok = 1;"
                                "for (let i = 0; i < globalThis.__oldHeap.length; i += 251) {"
                                "  const e = globalThis.__oldHeap[i];"
                                "  if (e.a !== i || e.d !== i + 3) ok = 0;"
                                "}"
                                "ok;",
                                "g1_3_old_verify.js");
    assert(intact == 1);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* --- Test 4 (G1.2-B): Property IC pruning under shape churn + prototype epoch bump --- */
static void test_g1_2b_ic_prune_shape_and_epoch(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    int32_t ok = eval_int32(ctx,
                            "globalThis.__oldPad = [];"
                            "for (let i = 0; i < " WAVE1_IC_PAD_COUNT "; i++) {"
                            "  globalThis.__oldPad.push({ k: i, v: i * 2, w: i * 3 });"
                            "}"
                            "1;",
                            "g1_2b_pad.js");
    assert(ok == 1);
    JS_RunGC(rt);

    /* Round 1: warm IC on dynamic prototypes, drop them, mutate surviving prototype
     * (bumping property_ic_epoch), and cycle GC repeatedly. */
    int32_t sum =
        eval_int32(ctx,
                   "const liveProto = { p: 10 };"
                   "const liveObj = Object.create(liveProto);"
                   "liveObj.x = 5;"
                   "function readLive(o) { return o.x + o.p; }"
                   "let acc = 0;"
                   "for (let i = 0; i < 200; i++) acc += readLive(liveObj);"
                   "const protoWRs = [];"
                   "for (let round = 0; round < " WAVE1_IC_ROUNDS "; round++) {"
                   "  const fn = eval('(function(o){ return o.x + o.p; })');"
                   "  for (let j = 0; j < 20; j++) {"
                   "    const dp = { p: j, ['k_' + round + '_' + j]: j };"
                   "    if (j === 0) protoWRs.push(new WeakRef(dp));"
                   "    const inst = Object.create(dp);"
                   "    inst.x = round;"
                   "    for (let k = 0; k < 20; k++) acc = (acc + fn(inst)) | 0;"
                   "  }"
                   "  /* Mutate prototype to bump property_ic_epoch */"
                   "  liveProto.p = 10 + round;"
                   "  for (let k = 0; k < 50; k++) acc = (acc + readLive(liveObj)) | 0;"
                   "  /* Churn young cycles to exercise Minor GC IC propagation + prune gating */"
                   "  for (let k = 0; k < " WAVE1_IC_YOUNG_CHURN "; k++) {"
                   "    const a = { k }; const b = { a }; a.b = b;"
                   "  }"
                   "}"
                   "globalThis.__protoWRs = protoWRs;"
                   "acc;",
                   "g1_2b_churn.js");
    assert(sum != 0);

    JS_RunGC(rt);

    int32_t wr_alive = eval_int32(ctx,
                                  "let alive = 0;"
                                  "for (const w of globalThis.__protoWRs) {"
                                  "  if (w.deref() !== undefined) alive++;"
                                  "}"
                                  "alive;",
                                  "g1_2b_wr.js");
    assert(wr_alive == 0);

    /* Ensure live IC reader still returns exact post-mutation result (5 + 10 + (ROUNDS - 1)). */
    assert(eval_int32(ctx, "readLive(liveObj);", "g1_2b_post.js") ==
           15 + atoi(WAVE1_IC_ROUNDS) - 1);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

int main(void)
{
    test_g1_1_memory_limit_zeno_and_cyclic_reclaim();
    test_g1_4_zombie_is_live_object_invariant();
    test_g1_3_g1_4_closure_varref_and_minor_old_drop();
    test_g1_2b_ic_prune_shape_and_epoch();
    printf("HYBRID_GC_WAVE1_PASS\n");
    return 0;
}
