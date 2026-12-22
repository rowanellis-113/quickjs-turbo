/* Page-aligned JSArena slab pool with deterministic OS page return (madvise/munmap).
 * Eliminates backing-allocator page-straddling fragmentation (e.g. Android Scudo 4112-byte
 * size class preventing M_PURGE from reclaiming 4KB pages) while preserving exact
 * sizeof(JSArena) == 40 and staying 100% transparent to custom JSMallocFunctions,
 * ASan/FORCE_GC_AT_MALLOC, and both 4KB and 16KB OS page sizes. */
#ifndef QJS_ARENA_POOL_INC
#define QJS_ARENA_POOL_INC

#if !defined(_WIN32) && !JS_ARENA_LARGE_BLOCKS_ONLY
#include <sys/mman.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <sys/prctl.h>
#ifndef PR_SET_VMA
#define PR_SET_VMA 0x53564d41
#endif
#ifndef PR_SET_VMA_ANON_NAME
#define PR_SET_VMA_ANON_NAME 0
#endif
#endif

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

#if defined(__linux__) || defined(__ANDROID__)
#define QJS_ARENA_MADV_DISCARD MADV_DONTNEED
#elif defined(__APPLE__)
#define QJS_ARENA_MADV_DISCARD MADV_FREE
#elif defined(MADV_DONTNEED)
#define QJS_ARENA_MADV_DISCARD MADV_DONTNEED
#endif

#define QJS_ARENA_SLAB_PAGES 64u
#define QJS_ARENA_SLAB_BYTES ((size_t)QJS_ARENA_SLAB_PAGES * (size_t)JS_ARENA_SIZE)
#define QJS_ARENA_SLAB_ALL_FREE (~1ULL) /* slot 0 holds JSArenaSlab header; slots 1..63 are arenas */
#define QJS_ARENA_HOT_DIRTY_MAX 16u

typedef struct JSArenaSlab {
    struct list_head all_link;
    struct list_head free_link;
    uint64_t free_mask;     /* bit i (1..63) == 1 => 4KB arena slot i is free */
    uint64_t madvised_mask; /* bit i (1..63) == 1 => OS page backing slot i is clean/discarded */
} JSArenaSlab;

typedef struct JSArenaSlabPool {
    struct list_head all_slabs;
    struct list_head free_slabs;
    size_t os_page_size;
    uint64_t grp_mask;
    uint32_t arenas_per_os_pg;
    uint32_t slab_count;
    uint32_t dirty_free_count;
} JSArenaSlabPool;

static inline unsigned qjs_arena_ctz64(uint64_t v)
{
    return (unsigned)__builtin_ctzll(v);
}

static inline uint32_t qjs_arena_popcount64(uint64_t v)
{
    return (uint32_t)__builtin_popcountll(v);
}

static JSArenaSlabPool *js_arena_pool_ensure(JSRuntime *rt)
{
    JSArenaSlabPool *pool = rt->arena_slab_pool;
    if (likely(pool != NULL))
        return pool;
    long pg = sysconf(_SC_PAGESIZE);
    if (pg < (long)JS_ARENA_SIZE || pg > 65536L || ((size_t)pg & ((size_t)pg - 1u)) != 0) {
        rt->arena_slab_pool_ok = 0;
        return NULL;
    }
    pool = rt->mf.js_malloc(rt->malloc_state.opaque, sizeof(*pool));
    if (!pool)
        return NULL;
    init_list_head(&pool->all_slabs);
    init_list_head(&pool->free_slabs);
    pool->os_page_size = (size_t)pg;
    pool->arenas_per_os_pg = (uint32_t)((size_t)pg / (size_t)JS_ARENA_SIZE);
    pool->grp_mask =
        (pool->arenas_per_os_pg >= 64u) ? ~0ULL : ((1ULL << pool->arenas_per_os_pg) - 1ULL);
    pool->slab_count = 0;
    pool->dirty_free_count = 0;
    rt->arena_slab_pool = pool;
    return pool;
}

static void *js_arena_mmap_aligned_slab(void)
{
    size_t sz = QJS_ARENA_SLAB_BYTES;
    uint8_t *raw = (uint8_t *)mmap(NULL, sz * 2u, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (unlikely(raw == MAP_FAILED))
        return NULL;
    uintptr_t addr = (uintptr_t)raw;
    uintptr_t aligned = (addr + sz - 1u) & ~(uintptr_t)(sz - 1u);
    size_t lead = (size_t)(aligned - addr);
    size_t trail = sz - lead;
    if (lead > 0)
        munmap(raw, lead);
    if (trail > 0)
        munmap((uint8_t *)aligned + sz, trail);
    return (void *)aligned;
}

static no_inline JSArenaSlab *js_arena_slab_create(JSRuntime *rt, JSArenaSlabPool *pool)
{
    (void)rt;
    JSArenaSlab *slab = (JSArenaSlab *)js_arena_mmap_aligned_slab();
    if (unlikely(!slab))
        return NULL;
#if defined(__ANDROID__)
    (void)prctl(PR_SET_VMA, PR_SET_VMA_ANON_NAME, slab, QJS_ARENA_SLAB_BYTES, "qjs-arena");
#endif
    slab->free_mask = QJS_ARENA_SLAB_ALL_FREE;
    /* Slot 0 holds JSArenaSlab in the first OS page, so slots sharing that OS page are dirty;
     * all subsequent OS pages in the 256 KiB anonymous mapping start clean/unfaulted. */
    slab->madvised_mask = ~pool->grp_mask;
    pool->dirty_free_count += qjs_arena_popcount64(slab->free_mask & ~slab->madvised_mask);
    list_add(&slab->all_link, &pool->all_slabs);
    list_add(&slab->free_link, &pool->free_slabs);
    pool->slab_count++;
    return slab;
}

static inline void js_arena_slab_unmap(JSArenaSlabPool *pool, JSArenaSlab *slab)
{
    uint32_t dirty_in_slab = qjs_arena_popcount64(slab->free_mask & ~slab->madvised_mask);
    if (dirty_in_slab <= pool->dirty_free_count)
        pool->dirty_free_count -= dirty_in_slab;
    else
        pool->dirty_free_count = 0;
    list_del(&slab->all_link);
    if (slab->free_mask != 0)
        list_del(&slab->free_link);
    pool->slab_count--;
    munmap(slab, QJS_ARENA_SLAB_BYTES);
}

static inline void js_arena_slab_discard_group(JSArenaSlabPool *pool, JSArenaSlab *slab,
                                               unsigned grp_base)
{
#ifdef QJS_ARENA_MADV_DISCARD
    if (grp_base == 0)
        return; /* OS page 0 hosts JSArenaSlab header */
    uint64_t gmask = pool->grp_mask << grp_base;
    if ((slab->free_mask & gmask) == gmask && (slab->madvised_mask & gmask) != gmask) {
        uint64_t newly_clean = gmask & ~slab->madvised_mask;
        (void)madvise((uint8_t *)slab + ((size_t)grp_base * (size_t)JS_ARENA_SIZE),
                      pool->os_page_size, QJS_ARENA_MADV_DISCARD);
        slab->madvised_mask |= gmask;
        uint32_t cnt = qjs_arena_popcount64(newly_clean);
        if (cnt <= pool->dirty_free_count)
            pool->dirty_free_count -= cnt;
        else
            pool->dirty_free_count = 0;
    }
#else
    (void)pool;
    (void)slab;
    (void)grp_base;
#endif
}

static no_inline JSArena *js_arena_backing_alloc(JSRuntime *rt, size_t alloc_size)
{
    if (likely(rt->arena_slab_pool_ok)) {
        JSArenaSlabPool *pool = js_arena_pool_ensure(rt);
        if (likely(pool != NULL)) {
            JSArenaSlab *slab;
            if (unlikely(list_empty(&pool->free_slabs))) {
                slab = js_arena_slab_create(rt, pool);
                if (unlikely(!slab))
                    goto fallback;
            } else {
                slab = list_entry(pool->free_slabs.next, JSArenaSlab, free_link);
            }
            uint64_t dirty_free = slab->free_mask & ~slab->madvised_mask;
            unsigned idx;
            if (dirty_free != 0) {
                idx = qjs_arena_ctz64(dirty_free);
                if (pool->dirty_free_count > 0)
                    pool->dirty_free_count--;
            } else {
                idx = qjs_arena_ctz64(slab->free_mask);
                unsigned grp_base = idx & ~(pool->arenas_per_os_pg - 1u);
                uint64_t gmask = pool->grp_mask << grp_base;
                uint64_t was_clean_free = slab->madvised_mask & slab->free_mask & gmask;
                slab->madvised_mask &= ~gmask;
                uint32_t newly_dirty = qjs_arena_popcount64(was_clean_free & ~(1ULL << idx));
                pool->dirty_free_count += newly_dirty;
            }
            slab->free_mask &= ~(1ULL << idx);
            if (slab->free_mask == 0)
                list_del(&slab->free_link);
            JSArena *ar = (JSArena *)((uint8_t *)slab + ((size_t)idx * (size_t)JS_ARENA_SIZE));
            ar->from_slab_pool = 1;
            return ar;
        }
    }
fallback: {
    JSArena *ar = rt->mf.js_malloc(rt->malloc_state.opaque, alloc_size);
    if (ar)
        ar->from_slab_pool = 0;
    return ar;
}
}

static no_inline void js_arena_backing_free(JSRuntime *rt, JSArena *ar)
{
    if (unlikely(!ar->from_slab_pool)) {
        rt->mf.js_free(rt->malloc_state.opaque, ar);
        return;
    }
    JSArenaSlab *slab = (JSArenaSlab *)((uintptr_t)ar & ~(uintptr_t)(QJS_ARENA_SLAB_BYTES - 1u));
    JSArenaSlabPool *pool = rt->arena_slab_pool;
    unsigned idx = (unsigned)(((uint8_t *)ar - (uint8_t *)slab) / (size_t)JS_ARENA_SIZE);
    uint64_t bit = 1ULL << idx;
    bool was_full = (slab->free_mask == 0);
    slab->free_mask |= bit;
    slab->madvised_mask &= ~bit;
    pool->dirty_free_count++;
    if (was_full)
        list_add(&slab->free_link, &pool->free_slabs);

    if (unlikely(slab->free_mask == QJS_ARENA_SLAB_ALL_FREE && pool->slab_count > 1u)) {
        js_arena_slab_unmap(pool, slab);
        return;
    }
    if (pool->dirty_free_count > QJS_ARENA_HOT_DIRTY_MAX) {
        unsigned grp_base = idx & ~(pool->arenas_per_os_pg - 1u);
        js_arena_slab_discard_group(pool, slab, grp_base);
    }
}

static void js_arena_backing_purge(JSRuntime *rt)
{
    JSArenaSlabPool *pool = rt->arena_slab_pool;
    if (!pool)
        return;
    struct list_head *el, *el1;
    list_for_each_safe(el, el1, &pool->free_slabs) {
        JSArenaSlab *slab = list_entry(el, JSArenaSlab, free_link);
        if (slab->free_mask == QJS_ARENA_SLAB_ALL_FREE) {
            js_arena_slab_unmap(pool, slab);
            continue;
        }
        uint64_t dirty_free = slab->free_mask & ~slab->madvised_mask;
        if (dirty_free == 0)
            continue;
        for (unsigned g = pool->arenas_per_os_pg; g < QJS_ARENA_SLAB_PAGES;
             g += pool->arenas_per_os_pg) {
            uint64_t gmask = pool->grp_mask << g;
            if ((dirty_free & gmask) != 0 && (slab->free_mask & gmask) == gmask) {
                js_arena_slab_discard_group(pool, slab, g);
            }
        }
    }
}

static void js_arena_backing_destroy(JSRuntime *rt)
{
    JSArenaSlabPool *pool = rt->arena_slab_pool;
    if (!pool)
        return;
    struct list_head *el, *el1;
    list_for_each_safe(el, el1, &pool->all_slabs) {
        JSArenaSlab *slab = list_entry(el, JSArenaSlab, all_link);
        list_del(&slab->all_link);
        if (slab->free_mask != 0)
            list_del(&slab->free_link);
        munmap(slab, QJS_ARENA_SLAB_BYTES);
    }
    rt->mf.js_free(rt->malloc_state.opaque, pool);
    rt->arena_slab_pool = NULL;
}

#else

static inline JSArena *js_arena_backing_alloc(JSRuntime *rt, size_t alloc_size)
{
    JSArena *ar = rt->mf.js_malloc(rt->malloc_state.opaque, alloc_size);
    if (ar)
        ar->from_slab_pool = 0;
    return ar;
}

static inline void js_arena_backing_free(JSRuntime *rt, JSArena *ar)
{
    rt->mf.js_free(rt->malloc_state.opaque, ar);
}

static inline void js_arena_backing_purge(JSRuntime *rt)
{
    (void)rt;
}

static inline void js_arena_backing_destroy(JSRuntime *rt)
{
    (void)rt;
}

#endif

#endif /* QJS_ARENA_POOL_INC */
