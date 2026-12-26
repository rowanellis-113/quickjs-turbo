/* Page-aligned JSArena slab pool with deterministic OS page return.
 * Eliminates backing-allocator page-straddling fragmentation (e.g. Android Scudo 4112-byte
 * size class preventing M_PURGE from reclaiming 4KB pages) while preserving exact
 * sizeof(JSArena) == 40 and staying 100% transparent to custom JSMallocFunctions,
 * ASan/FORCE_GC_AT_MALLOC, and 4KB/16KB/64KB OS page sizes. */
#ifndef QJS_ARENA_POOL_INC
#define QJS_ARENA_POOL_INC

#if (!defined(_WIN32) || defined(_WIN64)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__) &&     \
    !JS_ARENA_LARGE_BLOCKS_ONLY
#if defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#if defined(__ANDROID__) || defined(__linux__)
#include <sys/prctl.h>
#ifndef PR_SET_VMA
#define PR_SET_VMA 0x53564d41
#endif
#ifndef PR_SET_VMA_ANON_NAME
#define PR_SET_VMA_ANON_NAME 0
#endif
#elif defined(__APPLE__)
#include <mach/vm_statistics.h>
#if defined(__x86_64__)
#include <sys/sysctl.h>
#endif
#endif

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

#if defined(__linux__) || defined(__ANDROID__)
#define QJS_ARENA_MADV_DISCARD MADV_DONTNEED
#elif defined(__APPLE__)
#ifdef MADV_FREE_REUSABLE
#define QJS_ARENA_MADV_DISCARD MADV_FREE_REUSABLE
#define QJS_ARENA_MADV_REUSE MADV_FREE_REUSE
#else
#define QJS_ARENA_MADV_DISCARD MADV_FREE
#endif
#elif defined(MADV_DONTNEED)
#define QJS_ARENA_MADV_DISCARD MADV_DONTNEED
#endif
#endif

#define QJS_ARENA_SLAB_PAGES 64u
#define QJS_ARENA_SLAB_BYTES ((size_t)QJS_ARENA_SLAB_PAGES * (size_t)JS_ARENA_SIZE)
#define QJS_ARENA_SLAB_ALL_FREE                                                                    \
    (~1ULL) /* slot 0 holds JSArenaSlab header; slots 1..63 are arenas */
#define QJS_ARENA_HOT_DIRTY_MAX 16u

typedef struct JSArenaSlab {
    struct list_head all_link;
    struct list_head free_link;
    uint64_t free_mask;     /* bit i (1..63) == 1 => 4KB arena slot i is free */
    uint64_t madvised_mask; /* bit i (1..63) == 1 => OS page backing slot i is clean/decommitted */
#if defined(_WIN64)
    void *raw_base; /* original MEM_RESERVE pointer for VirtualFree(MEM_RELEASE) */
#endif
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
#if defined(_MSC_VER)
    static const uint8_t debruijn64[64] = {
        0,  1,  48, 2,  57, 49, 28, 3,  61, 58, 50, 42, 38, 29, 17, 4,  62, 55, 59, 36, 53, 51,
        43, 22, 45, 39, 33, 30, 24, 18, 12, 5,  63, 47, 56, 27, 60, 41, 37, 16, 54, 35, 52, 21,
        44, 32, 23, 11, 46, 26, 40, 15, 34, 20, 31, 10, 25, 14, 19, 9,  13, 8,  7,  6,
    };
    return debruijn64[((v & (0ULL - v)) * 0x03f79d71b4cb0a89ULL) >> 58];
#else
    return (unsigned)__builtin_ctzll(v);
#endif
}

static inline uint32_t qjs_arena_popcount64(uint64_t v)
{
#if defined(_MSC_VER)
    v = v - ((v >> 1) & 0x5555555555555555ULL);
    v = (v & 0x3333333333333333ULL) + ((v >> 2) & 0x3333333333333333ULL);
    return (uint32_t)((((v + (v >> 4)) & 0x0F0F0F0F0F0F0F0FULL) * 0x0101010101010101ULL) >> 56);
#else
    return (uint32_t)__builtin_popcountll(v);
#endif
}

static JSArenaSlabPool *js_arena_pool_ensure(JSRuntime *rt)
{
    JSArenaSlabPool *pool = rt->arena_slab_pool;
    if (likely(pool != NULL))
        return pool;
#if defined(_WIN64)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    long pg = (long)si.dwPageSize;
#else
    long pg = sysconf(_SC_PAGESIZE);
#if defined(__APPLE__) && defined(__x86_64__)
    {
        int translated = 0;
        size_t tsz = sizeof(translated);
        if (sysctlbyname("sysctl.proc_translated", &translated, &tsz, NULL, 0) == 0 &&
            translated == 1 && pg < 16384L) {
            pg = 16384L;
        }
    }
#endif
#endif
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

#if !defined(_WIN64)
static void *js_arena_mmap_aligned_slab(void)
{
    size_t sz = QJS_ARENA_SLAB_BYTES;
    int mmap_fd = -1;
#if defined(__APPLE__) && defined(VM_MAKE_TAG) && defined(VM_MEMORY_APPLICATION_SPECIFIC_1)
    mmap_fd = (int)VM_MAKE_TAG((unsigned)VM_MEMORY_APPLICATION_SPECIFIC_1);
#endif
    uint8_t *raw = (uint8_t *)mmap(NULL, sz * 2u, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, mmap_fd, 0);
#if defined(__APPLE__) && defined(VM_MAKE_TAG) && defined(VM_MEMORY_APPLICATION_SPECIFIC_1)
    if (unlikely(raw == MAP_FAILED))
        raw = (uint8_t *)mmap(NULL, sz * 2u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
                              -1, 0);
#endif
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
#endif

static no_inline JSArenaSlab *js_arena_slab_create(JSRuntime *rt, JSArenaSlabPool *pool)
{
    (void)rt;
#if defined(_WIN64)
    size_t sz = QJS_ARENA_SLAB_BYTES;
    uint8_t *raw = (uint8_t *)VirtualAlloc(NULL, sz * 2u, MEM_RESERVE, PAGE_NOACCESS);
    if (unlikely(!raw))
        return NULL;
    uintptr_t addr = (uintptr_t)raw;
    uintptr_t aligned = (addr + sz - 1u) & ~(uintptr_t)(sz - 1u);
    if (unlikely(!VirtualAlloc((void *)aligned, pool->os_page_size, MEM_COMMIT, PAGE_READWRITE))) {
        VirtualFree(raw, 0, MEM_RELEASE);
        return NULL;
    }
    JSArenaSlab *slab = (JSArenaSlab *)aligned;
    slab->raw_base = raw;
#else
    JSArenaSlab *slab = (JSArenaSlab *)js_arena_mmap_aligned_slab();
    if (unlikely(!slab))
        return NULL;
#if defined(__ANDROID__) || defined(__linux__)
    (void)prctl(PR_SET_VMA, (unsigned long)PR_SET_VMA_ANON_NAME, (unsigned long)(uintptr_t)slab,
                (unsigned long)QJS_ARENA_SLAB_BYTES, (unsigned long)(uintptr_t)"qjs-arena");
#endif
#endif
    slab->free_mask = QJS_ARENA_SLAB_ALL_FREE;
    /* Slot 0 holds JSArenaSlab in the first OS page, so slots sharing that OS page are dirty;
     * all subsequent OS pages in the 256 KiB mapping start clean/unfaulted (uncommitted on Win). */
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
#if defined(_WIN64)
    void *raw = slab->raw_base;
    VirtualFree(raw, 0, MEM_RELEASE);
#else
    munmap(slab, QJS_ARENA_SLAB_BYTES);
#endif
}

static inline void js_arena_slab_discard_group(JSArenaSlabPool *pool, JSArenaSlab *slab,
                                               unsigned grp_base)
{
#if defined(_WIN64) || defined(QJS_ARENA_MADV_DISCARD)
    if (grp_base == 0)
        return; /* OS page 0 hosts JSArenaSlab header */
    uint64_t gmask = pool->grp_mask << grp_base;
    if ((slab->free_mask & gmask) == gmask && (slab->madvised_mask & gmask) != gmask) {
        uint64_t newly_clean = gmask & ~slab->madvised_mask;
#if defined(_WIN64)
        if (!VirtualFree((uint8_t *)slab + ((size_t)grp_base * (size_t)JS_ARENA_SIZE),
                         pool->os_page_size, MEM_DECOMMIT))
            return;
#else
        if (madvise((uint8_t *)slab + ((size_t)grp_base * (size_t)JS_ARENA_SIZE),
                    pool->os_page_size, QJS_ARENA_MADV_DISCARD) != 0)
            return;
#endif
        slab->madvised_mask |= gmask;
        uint32_t cnt = qjs_arena_popcount64(newly_clean);
        if (cnt <= pool->dirty_free_count)
            pool->dirty_free_count -= cnt;
        else
            pool->dirty_free_count = 0;
        if ((slab->free_mask & ~slab->madvised_mask) == 0 && slab->free_mask != 0) {
            list_del(&slab->free_link);
            list_add_tail(&slab->free_link, &pool->free_slabs);
        }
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
#if defined(_WIN64)
                if (unlikely(
                        !VirtualAlloc((uint8_t *)slab + ((size_t)grp_base * (size_t)JS_ARENA_SIZE),
                                      pool->os_page_size, MEM_COMMIT, PAGE_READWRITE)))
                    goto fallback;
#elif defined(QJS_ARENA_MADV_REUSE)
                (void)madvise((uint8_t *)slab + ((size_t)grp_base * (size_t)JS_ARENA_SIZE),
                              pool->os_page_size, QJS_ARENA_MADV_REUSE);
#endif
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
    list_for_each_safe(el, el1, &pool->free_slabs)
    {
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
    list_for_each_safe(el, el1, &pool->all_slabs)
    {
        JSArenaSlab *slab = list_entry(el, JSArenaSlab, all_link);
        list_del(&slab->all_link);
        if (slab->free_mask != 0)
            list_del(&slab->free_link);
#if defined(_WIN64)
        {
            void *raw = slab->raw_base;
            VirtualFree(raw, 0, MEM_RELEASE);
        }
#else
        munmap(slab, QJS_ARENA_SLAB_BYTES);
#endif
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
