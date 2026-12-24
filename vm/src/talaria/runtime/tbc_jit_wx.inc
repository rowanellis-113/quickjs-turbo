/*
 * Talaria TBC v1 Cross-Platform W^X Executable Code Slab Allocator
 *
 * Shared by tbc_jit_x86_64.inc (System V AMD64 & Microsoft x64) and
 * tbc_jit_aarch64.inc (Linux/Android/macOS/Windows ARM64 AAPCS64).
 *
 * Enforces strict W^X (never simultaneous write + execute on OSes without hardware APRR),
 * dynamic OS page granularity (4 KiB, 16 KiB Apple Silicon / Android 15+, 64 KiB ARM64 Linux),
 * trap instruction padding (INT3 0xCC on x86-64, BRK #0 0xD4200000 on ARM64),
 * split L1 I-cache / D-cache invalidation, and graceful Tier-A fallback on hardened sandboxes.
 */

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__wasm32__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__) &&      \
    !defined(__SANITIZE_MEMORY__)

#define TBC_HAS_NATIVE_JIT 1
#define TBC_WASM32_DYNAMIC_JIT 1

JS_EXTERN int JS_TalariaWasmJitAvailable(void);
JS_EXTERN int32_t JS_TalariaWasmJitCompile(const uint8_t *wasm_ptr, uint32_t wasm_len,
                                           uint32_t slot_or_uid);

static inline bool tbc_native_jit_ready(void)
{
    return JS_TalariaWasmJitAvailable() != 0;
}

static TLR_NOINLINE int TBC_JIT_CALLCONV tbc_jit_poll_interrupt(TbcExecFrame *ef)
{
    int irc = JS_TalariaPollInterrupt(ef->ctx);
    if (ef->fsp->saved_rt) {
        __tlr_ts->cur_rt = ef->fsp->saved_rt;
        ef->fsp->saved_rt->ctx = ef->fsp->saved_ctx;
        __tlr_ts->cur_len_atom = ef->fsp->saved_len_atom;
    }
    return irc;
}

static inline void tbc_free_worker_jit(TbcWorker *w)
{
    if (w->jit_map_len != 0u) {
        (void)JS_TalariaWasmJitCompile(NULL, 0u, (uint32_t)w->jit_map_len);
        w->jit_map_len = 0u;
    }
    w->jit_mem = NULL;
    w->jit_fn = NULL;
}

static inline void tbc_free_image_jit_slabs(TbcImage *img)
{
    (void)img;
}

#else /* !__wasm32__ dynamic Wasm JIT */

#if (defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)) &&       \
    !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__) &&                             \
    !defined(__SANITIZE_MEMORY__)
#if defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE &&                         \
    (!defined(TARGET_OS_OSX) || !TARGET_OS_OSX)
#define TBC_DISABLE_NATIVE_JIT 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(memory_sanitizer)
#define TBC_DISABLE_NATIVE_JIT 1
#endif
#endif
#else
#define TBC_DISABLE_NATIVE_JIT 1
#endif

#ifndef TBC_DISABLE_NATIVE_JIT

#define TBC_HAS_NATIVE_JIT 1
static inline bool tbc_native_jit_ready(void)
{
    return true;
}

#if defined(_WIN32)
/* windows.h already included by tbc_runtime.c */
#else
#include <sys/mman.h>
#include <unistd.h>
#ifndef MAP_ANONYMOUS
#ifdef MAP_ANON
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif
#if defined(__ANDROID__) || defined(__linux__)
#include <sys/prctl.h>
#ifndef PR_SET_VMA
#define PR_SET_VMA 0x53564d41
#endif
#ifndef PR_SET_VMA_ANON_NAME
#define PR_SET_VMA_ANON_NAME 0
#endif
#endif
#if defined(__APPLE__)
#include <libkern/OSCacheControl.h>
#if defined(__x86_64__)
#include <sys/sysctl.h>
#endif
#if defined(__aarch64__) && defined(MAP_JIT)
#define TBC_DARWIN_MAP_JIT 1
#endif
#endif
#endif

static inline size_t tbc_os_page_size(void)
{
    static size_t s_page_sz = 0;
#ifdef _WIN32
    size_t psz = s_page_sz;
#else
    size_t psz = __atomic_load_n(&s_page_sz, __ATOMIC_RELAXED);
#endif
    if (TLR_UNLIKELY(psz == 0u)) {
#if defined(_WIN32)
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        psz = (si.dwPageSize > 4096u && (si.dwPageSize & (si.dwPageSize - 1u)) == 0u)
                  ? (size_t)si.dwPageSize
                  : (size_t)4096u;
#else
        long sc = sysconf(_SC_PAGESIZE);
        psz = (sc > 4096 && ((unsigned long)sc & ((unsigned long)sc - 1ul)) == 0ul) ? (size_t)sc
                                                                                    : (size_t)4096u;
#if defined(__APPLE__) && defined(__x86_64__)
        {
            int translated = 0;
            size_t tsz = sizeof(translated);
            if (sysctlbyname("sysctl.proc_translated", &translated, &tsz, NULL, 0) == 0 &&
                translated == 1 && psz < 16384u) {
                psz = 16384u;
            }
        }
#endif
#endif
#ifdef _WIN32
        s_page_sz = psz;
#else
        __atomic_store_n(&s_page_sz, psz, __ATOMIC_RELAXED);
#endif
    }
    return psz;
}

static inline void tbc_fill_jit_trap(uint8_t *p, size_t bytes)
{
#if defined(__aarch64__) || defined(_M_ARM64)
    static const uint32_t kBrk0 = 0xD4200000u;
    size_t i = 0u;
    for (; i + 4u <= bytes; i += 4u)
        memcpy(p + i, &kBrk0, 4u);
    for (; i < bytes; i++)
        p[i] = 0u;
#else
    if (bytes > 0u)
        memset(p, 0xCC, bytes);
#endif
}

static inline void tbc_flush_jit_icache(void *addr, size_t len)
{
#if defined(_WIN32)
    (void)FlushInstructionCache(GetCurrentProcess(), addr, len);
#elif defined(__APPLE__)
#if defined(__aarch64__)
    sys_icache_invalidate(addr, len);
#else
    (void)addr;
    (void)len;
#endif
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
    __builtin___clear_cache((char *)addr, (char *)addr + len);
#else
    (void)addr;
    (void)len;
#endif
}

static TLR_NOINLINE int TBC_JIT_CALLCONV tbc_jit_poll_interrupt(TbcExecFrame *ef)
{
    int irc = JS_TalariaPollInterrupt(ef->ctx);
    if (ef->fsp->saved_rt) {
        __tlr_ts->cur_rt = ef->fsp->saved_rt;
        ef->fsp->saved_rt->ctx = ef->fsp->saved_ctx;
        __tlr_ts->cur_len_atom = ef->fsp->saved_len_atom;
    }
    return irc;
}

static void *tbc_alloc_jit_slab_code(TbcImage *img, const uint8_t *src, uint32_t len)
{
    size_t need = ((size_t)len + 15u) & ~(size_t)15u;
    if (need == 0u)
        need = 16u;

    size_t page_sz = tbc_os_page_size();
    size_t slab_unit = (16384u >= page_sz) ? 16384u : page_sz;
    TbcJitSlab *s = img->jit_slabs;

#if defined(TBC_DARWIN_MAP_JIT)
    if (s && s->used + need <= s->cap) {
        uint8_t *dst = (uint8_t *)s->mem + s->used;
        pthread_jit_write_protect_np(0);
        memcpy(dst, src, len);
        if (need > (size_t)len)
            tbc_fill_jit_trap(dst + len, need - (size_t)len);
        pthread_jit_write_protect_np(1);
        tbc_flush_jit_icache(dst, need);
        s->used += need;
        return dst;
    }
    {
        size_t base_cap = (need > slab_unit) ? need : slab_unit;
        size_t cap = (base_cap + page_sz - 1u) & ~(page_sz - 1u);
        void *mem = mmap(NULL, cap, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
        if (mem == MAP_FAILED)
            return NULL;
        TbcJitSlab *ns = (TbcJitSlab *)malloc(sizeof(*ns));
        if (!ns) {
            munmap(mem, cap);
            return NULL;
        }
        pthread_jit_write_protect_np(0);
        memcpy(mem, src, len);
        if (cap > (size_t)len)
            tbc_fill_jit_trap((uint8_t *)mem + len, cap - (size_t)len);
        pthread_jit_write_protect_np(1);
        tbc_flush_jit_icache(mem, need);
        ns->mem = mem;
        ns->cap = cap;
        ns->used = need;
        ns->next = img->jit_slabs;
        img->jit_slabs = ns;
        return mem;
    }
#elif defined(_WIN32)
    if (s && img->jit_exec_depth == 0u && s->used + need <= s->cap) {
        DWORD old_prot = 0;
        if (VirtualProtect(s->mem, s->cap, PAGE_READWRITE, &old_prot)) {
            uint8_t *dst = (uint8_t *)s->mem + s->used;
            memcpy(dst, src, len);
            if (!VirtualProtect(s->mem, s->cap, PAGE_EXECUTE_READ, &old_prot))
                return NULL;
            tbc_flush_jit_icache(dst, need);
            s->used += need;
            return dst;
        }
    }
    {
        size_t base_cap = (need > slab_unit) ? need : slab_unit;
        size_t cap = (base_cap + page_sz - 1u) & ~(page_sz - 1u);
        void *mem = VirtualAlloc(NULL, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!mem)
            return NULL;
        TbcJitSlab *ns = (TbcJitSlab *)malloc(sizeof(*ns));
        if (!ns) {
            VirtualFree(mem, 0, MEM_RELEASE);
            return NULL;
        }
        memcpy(mem, src, len);
        if (cap > (size_t)len)
            tbc_fill_jit_trap((uint8_t *)mem + len, cap - (size_t)len);
        DWORD old_prot = 0;
        if (!VirtualProtect(mem, cap, PAGE_EXECUTE_READ, &old_prot)) {
            free(ns);
            VirtualFree(mem, 0, MEM_RELEASE);
            return NULL;
        }
        tbc_flush_jit_icache(mem, need);
        ns->mem = mem;
        ns->cap = cap;
        ns->used = need;
        ns->next = img->jit_slabs;
        img->jit_slabs = ns;
        return mem;
    }
#else
    if (s && img->jit_exec_depth == 0u && s->used + need <= s->cap) {
        if (mprotect(s->mem, s->cap, PROT_READ | PROT_WRITE) == 0) {
            uint8_t *dst = (uint8_t *)s->mem + s->used;
            memcpy(dst, src, len);
            if (mprotect(s->mem, s->cap, PROT_READ | PROT_EXEC) != 0)
                return NULL;
            tbc_flush_jit_icache(dst, need);
            s->used += need;
            return dst;
        }
    }
    {
        size_t base_cap = (need > slab_unit) ? need : slab_unit;
        size_t cap = (base_cap + page_sz - 1u) & ~(page_sz - 1u);
        int mmap_flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(__APPLE__) && defined(MAP_JIT)
        mmap_flags |= MAP_JIT;
#endif
        void *mem = mmap(NULL, cap, PROT_READ | PROT_WRITE, mmap_flags, -1, 0);
#if defined(__APPLE__) && defined(MAP_JIT)
        if (mem == MAP_FAILED)
            mem = mmap(NULL, cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
        if (mem == MAP_FAILED)
            return NULL;
#if defined(__ANDROID__) || defined(__linux__)
        (void)prctl(PR_SET_VMA, (unsigned long)PR_SET_VMA_ANON_NAME, (unsigned long)(uintptr_t)mem,
                    (unsigned long)cap, (unsigned long)(uintptr_t)"qjs-talaria-aot");
#endif
        TbcJitSlab *ns = (TbcJitSlab *)malloc(sizeof(*ns));
        if (!ns) {
            munmap(mem, cap);
            return NULL;
        }
        memcpy(mem, src, len);
        if (cap > (size_t)len)
            tbc_fill_jit_trap((uint8_t *)mem + len, cap - (size_t)len);
        if (mprotect(mem, cap, PROT_READ | PROT_EXEC) != 0) {
            free(ns);
            munmap(mem, cap);
            return NULL;
        }
        tbc_flush_jit_icache(mem, need);
        ns->mem = mem;
        ns->cap = cap;
        ns->used = need;
        ns->next = img->jit_slabs;
        img->jit_slabs = ns;
        return mem;
    }
#endif
}

static inline void tbc_free_worker_jit(TbcWorker *w)
{
    w->jit_mem = NULL;
    w->jit_map_len = 0u;
    w->jit_fn = NULL;
}

static inline void tbc_free_image_jit_slabs(TbcImage *img)
{
    TbcJitSlab *s = img->jit_slabs;
    img->jit_slabs = NULL;
    while (s) {
        TbcJitSlab *nxt = s->next;
        if (s->mem && s->cap > 0u) {
#if defined(_WIN32)
            VirtualFree(s->mem, 0, MEM_RELEASE);
#else
            munmap(s->mem, s->cap);
#endif
        }
        free(s);
        s = nxt;
    }
}

#else /* TBC_DISABLE_NATIVE_JIT */

#define TBC_HAS_NATIVE_JIT 0
static inline bool tbc_native_jit_ready(void)
{
    return false;
}

static inline bool tbc_compile_worker_native(TbcImage *img, TbcWorker *w)
{
    (void)img;
    (void)w;
    return false;
}

static inline void tbc_free_worker_jit(TbcWorker *w)
{
    (void)w;
}

static inline void tbc_free_image_jit_slabs(TbcImage *img)
{
    (void)img;
}

#endif /* !TBC_DISABLE_NATIVE_JIT */

#endif /* !TBC_WASM32_DYNAMIC_JIT */
