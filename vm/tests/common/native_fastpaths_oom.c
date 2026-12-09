/* MIT. OOM fault-injection, strict zero-leak, and interrupt tests for platform fastpaths. */
#include "quickjs.h"
#include <assert.h>
#ifdef NDEBUG
#error Fault fixture requires active assertions.
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t bytes, reserved;
} Header;

typedef struct {
    size_t live, bytes, peak, sequence, fail_at, hard_limit, limit_rejects;
} Allocator;

static int reject(Allocator *a, size_t add_bytes)
{
    if (++a->sequence == a->fail_at)
        return 1;
    if (a->hard_limit && (add_bytes > a->hard_limit || a->bytes > a->hard_limit - add_bytes)) {
        a->limit_rejects++;
        return 1;
    }
    return 0;
}

static void *allocate(void *opaque, size_t n)
{
    Allocator *a = opaque;
    Header *h;
    if (n > SIZE_MAX - sizeof(*h) || reject(a, n))
        return NULL;
    h = malloc(sizeof(*h) + n);
    if (!h)
        return NULL;
    h->bytes = n;
    ++a->live;
    a->bytes += n;
    if (a->bytes > a->peak)
        a->peak = a->bytes;
    return h + 1;
}

static void *allocate_zero(void *opaque, size_t n, size_t size)
{
    void *p;
    if (size && n > SIZE_MAX / size)
        return NULL;
    p = allocate(opaque, n * size);
    if (p)
        memset(p, 0, n * size);
    return p;
}

static void release(void *opaque, void *ptr)
{
    Allocator *a = opaque;
    Header *h;
    if (!ptr)
        return;
    h = (Header *)ptr - 1;
    assert(a->live && a->bytes >= h->bytes);
    --a->live;
    a->bytes -= h->bytes;
    free(h);
}

static void *resize(void *opaque, void *ptr, size_t n)
{
    Allocator *a = opaque;
    Header *h, *p;
    size_t old;
    if (!ptr)
        return allocate(opaque, n);
    if (!n) {
        release(opaque, ptr);
        return NULL;
    }
    if (n > SIZE_MAX - sizeof(*h))
        return NULL;
    h = (Header *)ptr - 1;
    old = h->bytes;
    if (reject(a, n > old ? n - old : 0))
        return NULL;
    p = realloc(h, sizeof(*h) + n);
    if (!p)
        return NULL;
    p->bytes = n;
    a->bytes = a->bytes - old + n;
    if (a->bytes > a->peak)
        a->peak = a->bytes;
    return p + 1;
}

static size_t usable(const void *ptr)
{
    return ptr ? ((const Header *)ptr - 1)->bytes : 0;
}

static const JSMallocFunctions alloc_funcs = {allocate_zero, allocate, release, resize, usable};

static unsigned total_trials, total_oom, total_ok;

static const char *cases[] = {
    /* 0: ascii_chars[128] + split("") */
    "(function(){return function(){return 'abcdef0123456789'.split('').join('');};})()",
    /* 1: normalize() ASCII SWAR */
    "(function(){return function(){return 'HelloWorld0123456789'.normalize('NFC');};})()",
    /* 2: RegExp literal replace (normal) */
    "(function(){const r=/\\s+/g;return function(){return 'a b  c   d'.replace(r,'-');};})()",
    /* 3: RegExp literal replace (>64 capture slots) */
    "(function(){const r=new RegExp('(a?)'.repeat(80),'g');"
    "return function(){return 'aaaZaaa'.replace(r,'X');};})()",
    /* 4: RegExp global match (normal + >64 capture slots) */
    "(function(){const r=new RegExp('(a+)'.repeat(1)+'(b?)'.repeat(70),'g');"
    "return function(){return 'aaZaa'.match(r).join(',');};})()",
    /* 5: Dense Array HOF map + filter + nested */
    "(function(){const a=[1,2,3,4,5];return function(){"
    "return a.map(x=>x*2).filter(x=>x>4).join(',');};})()",
    /* 6: Dense Array reduce + reduceRight */
    "(function(){const a=[1,2,3,4,5];return function(){"
    "return String(a.reduce((x,y)=>x+y,0)+a.reduceRight((x,y)=>x+y));};})()",
    /* 7: Zero-iterator dense OP_append spread */
    "(function(){const a=[1,2,3,4];return function(){return [0,...a,5,...a].join(',');};})()",
    /* 8: Self instanceof ref_count==2 acyclic ctor leak check */
    "(function(){function pop(b){const x=b[0];b[0]=null;return x;}"
    "return function(){const b=[null];for(let i=0;i<32;i++){b[0]=function(){};"
    "delete b[0].prototype.constructor;if(b[0] instanceof pop(b))throw Error('bad');}"
    "return 'ok';};})()",
    /* 9: Property IC Getter/Setter direct dispatch + discarded heap return value */
    "(function(){class C{constructor(n){this._n=n;}get v(){return this._n+1;}"
    "set v(x){this._n=x*2;return {u:'h'+x};}}"
    "const c=new C(1);return function(){let s=0;for(let i=0;i<12;i++){c.v=i;s+=c.v;}"
    "return String(s);};})()",
};

static const char *expected[] = {
    "abcdef0123456789",
    "HelloWorld0123456789",
    "a-b-c-d",
    "XXZXX",
    "aa,aa",
    "6,8,10",
    "30",
    "0,1,2,3,4,5,1,2,3,4",
    "ok",
    "144",
};

static size_t run_case(unsigned idx, size_t at)
{
    Allocator mem = {0};
    JSRuntime *rt = JS_NewRuntime2(&alloc_funcs, &mem);
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
    JSValue fn = JS_Eval(ctx, cases[idx], strlen(cases[idx]), "fastpaths-oom", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(fn));
    for (unsigned w = 0; w < 2; w++) {
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(r));
        JS_FreeValue(ctx, r);
    }
    JS_RunGC(rt);
    size_t seq0 = mem.sequence;
    mem.fail_at = at ? mem.sequence + at : 0;
    JSValue res = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
    mem.fail_at = 0;
    size_t allocs = mem.sequence - seq0;
    if (JS_IsException(res)) {
        assert(at && JS_HasException(ctx));
        JSValue err = JS_GetException(ctx);
        JS_FreeValue(ctx, err);
        total_oom++;
    } else {
        const char *s = JS_ToCString(ctx, res);
        assert(s && !strcmp(s, expected[idx]));
        JS_FreeCString(ctx, s);
        total_ok++;
    }
    JS_FreeValue(ctx, res);
    JS_FreeValue(ctx, fn);
    JS_RunGC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(!mem.live && !mem.bytes);
    total_trials++;
    return allocs;
}

static int interrupt_cb(JSContext *ctx, void *opaque)
{
    unsigned *hits = opaque;
    (void)ctx;
    ++*hits;
    return 1;
}

int main(void)
{
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t allocs = run_case(i, 0);
        size_t limit = allocs > 64 ? 64 : allocs;
        for (size_t at = 1; at <= limit; at++)
            run_case(i, at);
    }
    assert(total_oom > 0 && total_ok > 0);

    /* Interrupt check on dense HOF, reduce, and global match */
    const char *loops[] = {
        "(function(){const a=new Array(20000).fill(1);return a.map(x=>x+1);})",
        "(function(){const a=new Array(20000).fill(1);return a.reduce((x,y)=>x+y,0);})",
        "(function(){const s='a'.repeat(50000);return s.match(/a/g);})",
    };
    Allocator mem = {0};
    JSRuntime *rt = JS_NewRuntime2(&alloc_funcs, &mem);
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
    for (unsigned i = 0; i < sizeof(loops) / sizeof(loops[0]); i++) {
        JSValue fn = JS_Eval(ctx, loops[i], strlen(loops[i]), "fastpaths-int", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(fn));
        unsigned hits = 0;
        JS_SetInterruptHandler(rt, interrupt_cb, &hits);
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
        JS_SetInterruptHandler(rt, NULL, NULL);
        assert(JS_IsException(r) && hits > 0 && JS_HasException(ctx));
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, fn);
    }
    JS_RunGC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(!mem.live && !mem.bytes);

    /* Direct pre-GC leak check for self-instanceof (ref_count == 2 acyclic ctor).
     * Must NOT accumulate zombie ref_count==0 objects across iterations before GC. */
    {
        Allocator mem2 = {0};
        JSRuntime *rt2 = JS_NewRuntime2(&alloc_funcs, &mem2);
        assert(rt2);
        JSContext *ctx2 = JS_NewContext(rt2);
        assert(ctx2);
        const char *code =
            "(function(){function pop(b){const x=b[0];b[0]=null;return x;}"
            "return function(n){const b=[null];for(let i=0;i<n;i++){b[0]=function(){};"
            "delete b[0].prototype.constructor;if(b[0] instanceof pop(b))throw Error('bad');}};})()";
        JSValue fn = JS_Eval(ctx2, code, strlen(code), "instof-leak", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(fn));
        JSValue arg1 = JS_NewInt32(ctx2, 50);
        JSValue r1 = JS_Call(ctx2, fn, JS_UNDEFINED, 1, &arg1);
        assert(!JS_IsException(r1));
        JS_FreeValue(ctx2, r1);
        size_t live_after_50 = mem2.live;
        JSValue arg2 = JS_NewInt32(ctx2, 200);
        JSValue r2 = JS_Call(ctx2, fn, JS_UNDEFINED, 1, &arg2);
        assert(!JS_IsException(r2));
        JS_FreeValue(ctx2, r2);
        size_t live_after_250 = mem2.live;
        assert(live_after_250 <= live_after_50 + 8);
        JS_FreeValue(ctx2, fn);
        JS_RunGC(rt2);
        JS_FreeContext(ctx2);
        JS_FreeRuntime(rt2);
        assert(!mem2.live && !mem2.bytes);
    }

    /* Per-JSRuntime fast_cache_slots[8] isolation & zero-leak check across two
     * simultaneously live runtimes on the same thread (ctor, str-key, str-atom,
     * private-field, instanceof, and spread/VA cache paths). */
    {
        Allocator m_a = {0}, m_b = {0};
        JSRuntime *rt_a = JS_NewRuntime2(&alloc_funcs, &m_a);
        JSRuntime *rt_b = JS_NewRuntime2(&alloc_funcs, &m_b);
        assert(rt_a && rt_b);
        JSContext *ctx_a = JS_NewContext(rt_a);
        JSContext *ctx_b = JS_NewContext(rt_b);
        assert(ctx_a && ctx_b);
        const char *slot_script =
            "(function(){\n"
            "  class Box { #v; constructor(x){ this.#v = x; this.x = x; } get(){ return this.#v; } }\n"
            "  const o = { a: 1, b: 2, c: 3 };\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 64; i++) {\n"
            "    const b = new Box(i);\n"
            "    if (!(b instanceof Box)) throw Error('inst');\n"
            "    const k = 'k' + (i & 7);\n"
            "    o[k] = i;\n"
            "    sum += b.get() + o[k] + [i, ...[1, 2]].length;\n"
            "  }\n"
            "  return sum;\n"
            "})()";
        for (int round = 0; round < 3; round++) {
            JSValue ra =
                JS_Eval(ctx_a, slot_script, strlen(slot_script), "slot-a", JS_EVAL_TYPE_GLOBAL);
            JSValue rb =
                JS_Eval(ctx_b, slot_script, strlen(slot_script), "slot-b", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(ra) && !JS_IsException(rb));
            int32_t va = 0, vb = 0;
            assert(JS_ToInt32(ctx_a, &va, ra) == 0 && JS_ToInt32(ctx_b, &vb, rb) == 0);
            assert(va == vb && va > 0);
            JS_FreeValue(ctx_a, ra);
            JS_FreeValue(ctx_b, rb);
        }
        JS_RunGC(rt_a);
        JS_FreeContext(ctx_a);
        JS_FreeRuntime(rt_a);
        assert(!m_a.live && !m_a.bytes);

        /* rt_b must remain completely intact after rt_a freed its fast_cache_slots. */
        JSValue rb2 =
            JS_Eval(ctx_b, slot_script, strlen(slot_script), "slot-b2", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(rb2));
        JS_FreeValue(ctx_b, rb2);
        JS_RunGC(rt_b);
        JS_FreeContext(ctx_b);
        JS_FreeRuntime(rt_b);
        assert(!m_b.live && !m_b.bytes);
    }

    /* Host hard-quota & JS_SetMemoryLimit accounting check for fast_cache_slots[8]:
     * With only 32 KiB of remaining quota, ordinary JS object operations MUST NOT
     * allocate fast caches outside the host allocator or exceed the hard quota, and
     * must still succeed cleanly via the uncached slow path. */
    {
        Allocator mq = {0};
        JSRuntime *rt_q = JS_NewRuntime2(&alloc_funcs, &mq);
        assert(rt_q);
        JSContext *ctx_q = JS_NewContext(rt_q);
        assert(ctx_q);
        const char *quota_fn_src =
            "(function(){\n"
            "  class Box { #v; constructor(x){ this.#v = x; this.x = x; } get(){ return this.#v; } }\n"
            "  const o = { a: 1, b: 2, c: 3 };\n"
            "  return function(){\n"
            "    let sum = 0;\n"
            "    for (let i = 0; i < 32; i++) {\n"
            "      const b = new Box(i);\n"
            "      if (!(b instanceof Box)) throw Error('inst');\n"
            "      const k = 'k' + (i & 7);\n"
            "      o[k] = i;\n"
            "      sum += b.get() + o[k] + [i, ...[1, 2]].length;\n"
            "    }\n"
            "    return sum;\n"
            "  };\n"
            "})()";
        JSValue fn_q =
            JS_Eval(ctx_q, quota_fn_src, strlen(quota_fn_src), "quota-fn", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(fn_q));
        JS_RunGC(rt_q);

        /* Enforce a strict 32 KiB remaining cap on both Runtime memory limit and host allocator. */
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt_q, &mu);
        const size_t headroom = 32u * 1024u;
        mq.peak = mq.bytes;
        mq.hard_limit = mq.bytes + headroom;
        JS_SetMemoryLimit(rt_q, (size_t)mu.malloc_size + headroom);

        JSValue rq = JS_Call(ctx_q, fn_q, JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(rq));
        int32_t vq = 0;
        assert(JS_ToInt32(ctx_q, &vq, rq) == 0 && vq == 1088);
        JS_FreeValue(ctx_q, rq);
        assert(mq.peak <= mq.hard_limit);

        /* Remove limits, tear down cleanly, and verify exact zero-leak accounting. */
        mq.hard_limit = 0;
        JS_SetMemoryLimit(rt_q, (size_t)-1);
        JS_FreeValue(ctx_q, fn_q);
        JS_RunGC(rt_q);
        JS_FreeContext(ctx_q);
        JS_FreeRuntime(rt_q);
        assert(!mq.live && !mq.bytes);

#ifdef QJS_PROPERTY_IC
        /* Positive host-accounting & reclamation proof (FAILS if fast_cache_slots
         * bypass the host allocator via raw calloc/free): compile the exact same script
         * in two runtimes so atom/shape tables match, execute it only in rt_warm so
         * fast_cache_slots are allocated (at least PrivFieldSlotCache >= 4 KiB on
         * PORTABLE/WASI and >64 KiB on native backends), then assert the host allocator
         * tracks and reclaims those exact cache bytes upon JS_FreeRuntime. */
        if (!getenv("QJS_DISABLE_PROPERTY_IC")) {
            Allocator m_nc = {0}, m_warm = {0};
            JSRuntime *rt_nc = JS_NewRuntime2(&alloc_funcs, &m_nc);
            assert(rt_nc);
            JSContext *ctx_nc = JS_NewContext(rt_nc);
            assert(ctx_nc);
            JSValue fn_nc =
                JS_Eval(ctx_nc, quota_fn_src, strlen(quota_fn_src), "warm-fn", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(fn_nc));
            JS_FreeValue(ctx_nc, fn_nc);
            JS_RunGC(rt_nc);
            JS_FreeContext(ctx_nc);
            size_t nc_rt_bytes = m_nc.bytes;
            JS_FreeRuntime(rt_nc);
            assert(!m_nc.live && !m_nc.bytes);

            JSRuntime *rt_warm = JS_NewRuntime2(&alloc_funcs, &m_warm);
            assert(rt_warm);
            JSContext *ctx_warm = JS_NewContext(rt_warm);
            assert(ctx_warm);
            JSValue fn_w = JS_Eval(ctx_warm, quota_fn_src, strlen(quota_fn_src), "warm-fn",
                                   JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(fn_w));
            JSValue rw = JS_Call(ctx_warm, fn_w, JS_UNDEFINED, 0, NULL);
            assert(!JS_IsException(rw));
            JS_FreeValue(ctx_warm, rw);
            JS_FreeValue(ctx_warm, fn_w);
            JS_RunGC(rt_warm);
            JS_FreeContext(ctx_warm);
            size_t warm_rt_bytes = m_warm.bytes;
            assert(warm_rt_bytes >= nc_rt_bytes + 4096u);
            JS_FreeRuntime(rt_warm);
            assert(!m_warm.live && !m_warm.bytes);
        }
#endif
    }

    printf("FASTPATHS_OOM_OK trials=%u oom=%u ok=%u live=0 bytes=0\n", total_trials, total_oom,
           total_ok);
    return 0;
}
