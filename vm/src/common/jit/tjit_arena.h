/* QuickJS-Turbo Baseline JIT (TJIT) — Strict W^X Bounded Executable Code Arena.
 * Zero RWX invariant: chunks are mmap'd PROT_READ|PROT_WRITE during emission
 * and mprotect'd to PROT_READ|PROT_EXEC before execution. Never simultaneous RWX. */
#ifndef QJS_TJIT_ARENA_H
#define QJS_TJIT_ARENA_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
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
#endif
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <pthread.h>
#include <libkern/OSCacheControl.h>
#include <mach/vm_statistics.h>
#if defined(__x86_64__)
#include <sys/sysctl.h>
#endif
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#if defined(TARGET_OS_OSX) && TARGET_OS_OSX &&                                                     \
    !(defined(TARGET_OS_MACCATALYST) && TARGET_OS_MACCATALYST)
#define QJS_APPLE_MACOS_JIT_OK 1
#else
#define QJS_APPLE_MACOS_JIT_OK 0
#endif
#if defined(QJS_BASELINE_JIT) && !QJS_APPLE_MACOS_JIT_OK
#error                                                                                             \
    "QJS_BASELINE_JIT is only supported on macOS (TARGET_OS_OSX), not iOS/iPadOS/tvOS/watchOS/visionOS/Mac Catalyst"
#endif
#endif

#if defined(QJS_BASELINE_JIT) &&                                                                   \
    (defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__)) &&                            \
    (defined(__linux__) || defined(__ANDROID__) ||                                                 \
     (defined(__APPLE__) && QJS_APPLE_MACOS_JIT_OK) || defined(_WIN32))
#define QJS_TJIT_ARCH_OK 1
#define QJS_RJIT_ARCH_OK 1
#endif

#if defined(_WIN32)
#define TJIT_EXPORT
#define TJIT_HIDDEN
#else
#define TJIT_EXPORT __attribute__((visibility("default")))
#define TJIT_HIDDEN __attribute__((visibility("hidden")))
#endif

#if defined(_MSC_VER) && !defined(__clang__) && (defined(_M_X64) || defined(_M_ARM64))
#define TJIT_THREAD_LOCAL __declspec(thread)
#define TJIT_ALIGNAS(n) __declspec(align(n))
#ifndef __ATOMIC_RELAXED
#define __ATOMIC_RELAXED 0
#define __ATOMIC_ACQUIRE 2
#define __ATOMIC_RELEASE 3
#define __ATOMIC_ACQ_REL 4
#endif
static inline int tjit_clz32(unsigned int x)
{
    unsigned long idx = 0;
    return _BitScanReverse(&idx, (unsigned long)x) ? (int)(31u - idx) : 32;
}
static inline int tjit_ctz32(unsigned int x)
{
    unsigned long idx = 0;
    return _BitScanForward(&idx, (unsigned long)x) ? (int)idx : 32;
}
static inline int tjit_ctz64(unsigned long long x)
{
    unsigned long idx = 0;
    return _BitScanForward64(&idx, (unsigned __int64)x) ? (int)idx : 64;
}
static inline int tjit_popcnt32(unsigned int x)
{
    x = x - ((x >> 1) & 0x55555555u);
    x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
    return (int)((((x + (x >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
}
static inline int tjit_popcnt64(unsigned long long x)
{
    return tjit_popcnt32((unsigned int)x) + tjit_popcnt32((unsigned int)(x >> 32));
}
void *_AddressOfReturnAddress(void);
#pragma intrinsic(_AddressOfReturnAddress)
static inline uintptr_t tjit_cur_frame_addr(void)
{
    return (uintptr_t)_AddressOfReturnAddress();
}
#ifndef __builtin_expect
#define __builtin_expect(cond, val) (cond)
#endif
#ifndef __builtin_clz
#define __builtin_clz(x) tjit_clz32((unsigned int)(x))
#endif
#ifndef __builtin_ctz
#define __builtin_ctz(x) tjit_ctz32((unsigned int)(x))
#endif
#ifndef __builtin_ctzll
#define __builtin_ctzll(x) tjit_ctz64((unsigned long long)(x))
#endif
#ifndef __builtin_popcount
#define __builtin_popcount(x) tjit_popcnt32((unsigned int)(x))
#endif
#ifndef __builtin_popcountll
#define __builtin_popcountll(x) tjit_popcnt64((unsigned long long)(x))
#endif
#ifndef __builtin_frame_address
#define __builtin_frame_address(n) ((void *)tjit_cur_frame_addr())
#endif
static inline uint8_t tjit_aload_u8(const uint8_t *p)
{
    uint8_t v = *(const volatile uint8_t *)p;
    _ReadWriteBarrier();
    return v;
}
static inline int tjit_aload_i32(const int *p)
{
    int v = *(const volatile int *)p;
    _ReadWriteBarrier();
    return v;
}
static inline uint64_t tjit_aload_u64(const uint64_t *p)
{
    uint64_t v = *(const volatile uint64_t *)p;
    _ReadWriteBarrier();
    return v;
}
static inline const uint8_t *tjit_aload_cu8p(const uint8_t *const *p)
{
    const uint8_t *v = *(const uint8_t *const volatile *)p;
    _ReadWriteBarrier();
    return v;
}
static inline void tjit_astore_u8(uint8_t *p, uint8_t v)
{
    _ReadWriteBarrier();
    *(volatile uint8_t *)p = v;
}
static inline void tjit_astore_i32(int *p, int v)
{
    _ReadWriteBarrier();
    *(volatile int *)p = v;
}
static inline void tjit_astore_u64(uint64_t *p, uint64_t v)
{
    _ReadWriteBarrier();
    *(volatile uint64_t *)p = v;
}
static inline void tjit_astore_cu8p(const uint8_t **p, const uint8_t *v)
{
    _ReadWriteBarrier();
    *(const uint8_t *volatile *)p = v;
}
static inline uint64_t tjit_afadd_u64(uint64_t *p, uint64_t v)
{
    return (uint64_t)InterlockedExchangeAdd64((volatile LONG64 *)p, (LONG64)v);
}
static inline uint64_t tjit_aaddf_u64(uint64_t *p, uint64_t v)
{
    return (uint64_t)InterlockedExchangeAdd64((volatile LONG64 *)p, (LONG64)v) + v;
}
static inline int tjit_acas_u64(uint64_t *p, uint64_t *exp, uint64_t des)
{
    uint64_t expected = *exp;
    uint64_t prev =
        (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)p, (LONG64)des, (LONG64)expected);
    if (prev == expected)
        return 1;
    *exp = prev;
    return 0;
}
#ifndef __atomic_load_n
#define __atomic_load_n(ptr, mo)                                                                   \
    _Generic((ptr),                                                                                \
        uint8_t *: tjit_aload_u8,                                                                  \
        const uint8_t *: tjit_aload_u8,                                                            \
        int *: tjit_aload_i32,                                                                     \
        const int *: tjit_aload_i32,                                                               \
        uint64_t *: tjit_aload_u64,                                                                \
        const uint64_t *: tjit_aload_u64,                                                          \
        const uint8_t **: tjit_aload_cu8p,                                                         \
        const uint8_t *const *: tjit_aload_cu8p)(ptr)
#endif
#ifndef __atomic_store_n
#define __atomic_store_n(ptr, val, mo)                                                             \
    _Generic((ptr),                                                                                \
        uint8_t *: tjit_astore_u8,                                                                 \
        int *: tjit_astore_i32,                                                                    \
        uint64_t *: tjit_astore_u64,                                                               \
        const uint8_t **: tjit_astore_cu8p)((ptr), (val))
#endif
#ifndef __atomic_fetch_add
#define __atomic_fetch_add(ptr, val, mo) tjit_afadd_u64((ptr), (uint64_t)(val))
#endif
#ifndef __atomic_add_fetch
#define __atomic_add_fetch(ptr, val, mo) tjit_aaddf_u64((ptr), (uint64_t)(val))
#endif
#ifndef __atomic_compare_exchange_n
#define __atomic_compare_exchange_n(ptr, exp, des, weak, smo, fmo)                                 \
    _Generic((ptr), uint64_t *: tjit_acas_u64)((ptr), (exp), (uint64_t)(des))
#endif
#else
#define TJIT_THREAD_LOCAL _Thread_local
#define TJIT_ALIGNAS(n) _Alignas(n)
#endif

#if defined(__APPLE__) && QJS_APPLE_MACOS_JIT_OK && defined(__aarch64__) && defined(MAP_JIT)
#define TJIT_DARWIN_MAP_JIT 1
#endif

static inline int tjit_arena_wx_mode(void)
{
#ifdef TJIT_DARWIN_MAP_JIT
    return 2; /* Darwin MAP_JIT + hardware APRR thread W^X */
#else
    return 1; /* Strict zero-RWX page-level mprotect / VirtualProtect W^X */
#endif
}

/* Dynamic OS page size (supports 4 KiB, Android 15+ 16 KiB, and 64 KiB __aarch64__ kernels). */
static inline size_t tjit_os_page_size(void)
{
    static size_t s_tjit_page_sz = 0;
    size_t psz = __atomic_load_n(&s_tjit_page_sz, __ATOMIC_RELAXED);
    if (__builtin_expect(psz == 0, 0)) {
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
        __atomic_store_n(&s_tjit_page_sz, psz, __ATOMIC_RELAXED);
    }
    return psz;
}

#if defined(__SANITIZE_ADDRESS__)
#define QJS_TJIT_ASAN_ACTIVE 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define QJS_TJIT_ASAN_ACTIVE 1
#endif
#endif

#if defined(__GLIBC__) && !defined(QJS_TJIT_ASAN_ACTIVE)
#include <malloc.h>
#endif

#ifdef QJS_TJIT_ASAN_ACTIVE
#include <sanitizer/asan_interface.h>
#define TJIT_STACK_MARGIN_SCALE 3
#define TJIT_ASAN_POISON(addr, sz) ASAN_POISON_MEMORY_REGION((addr), (sz))
#define TJIT_ASAN_UNPOISON(addr, sz) ASAN_UNPOISON_MEMORY_REGION((addr), (sz))
static inline int qjs_tjit_asan_pools_mode(void)
{
    static uint8_t cached = 0;
    uint8_t v = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (__builtin_expect(v == 0, 0)) {
        const char *e = getenv("QJS_TJIT_ASAN_POISON_POOLS");
        v = (e && e[0] == '1') ? 2u : 1u;
        __atomic_store_n(&cached, v, __ATOMIC_RELAXED);
    }
    return v == 2u;
}
#else
#define TJIT_STACK_MARGIN_SCALE 1
#define TJIT_ASAN_POISON(addr, sz) ((void)0)
#define TJIT_ASAN_UNPOISON(addr, sz) ((void)0)
#endif

#if !defined(QJS_DEBUGGER) && !defined(qjs_tjit_pools_allowed)
#ifdef QJS_TJIT_ASAN_ACTIVE
#define qjs_tjit_pools_allowed(rt)                                                                 \
    ((rt) != NULL && (rt)->fast_pool_ok != 0 && qjs_tjit_asan_pools_mode())
#else
#define qjs_tjit_pools_allowed(rt) ((rt) != NULL && (rt)->fast_pool_ok != 0)
#endif
#endif

#if defined(__clang__)
#define TJIT_NO_SAN_FUNC __attribute__((no_sanitize("function")))
#elif defined(__GNUC__) && __GNUC__ >= 8
#define TJIT_NO_SAN_FUNC __attribute__((no_sanitize_undefined))
#else
#define TJIT_NO_SAN_FUNC
#endif

#define TJIT_CHUNK_SIZE (64u * 1024u)
#define TJIT_DEFAULT_MAX_BYTES (32u * 1024u * 1024u)

#define TJIT_VREF_POOL_MAX 2048u
#define TJIT_CLOS_POOL_MAX 2048u
#define TJIT_CLOS_TAIL_CAP 16u
#define TJIT_NORM_SH_CACHE_SIZE 1024u
#define TJIT_NORM_SH_CACHE_MASK (TJIT_NORM_SH_CACHE_SIZE - 1u)
#define TJIT_NORM_SH_SLOT(sh_) ((uint32_t)(((uintptr_t)(sh_) >> 5) & TJIT_NORM_SH_CACHE_MASK))

typedef struct TJitChunk {
    struct TJitChunk *next;
    uint8_t *base;
    size_t size;
    size_t used;
    size_t rx_end;
    int is_exec;
    int is_subslice;
} TJitChunk;

#define TJIT_DCS_CFUNC_TAB_BITS 8u
#define TJIT_DCS_CFUNC_TAB_SIZE (1u << TJIT_DCS_CFUNC_TAB_BITS)
#define TJIT_DCS_CFUNC_TAB_MASK (TJIT_DCS_CFUNC_TAB_SIZE - 1u)

typedef struct TJitCFuncDispSlot {
    uint64_t cfunc;
    uint8_t *target;
    void *c_handler;
    uint64_t flags;
} TJitCFuncDispSlot;
_Static_assert(sizeof(TJitCFuncDispSlot) == 32,
               "TJitCFuncDispSlot must be 32 bytes for shift-5 indexing");

typedef struct TJitCode {
    /* Cache Line 0 (0x00..0x3f): All call-dispatch hot fields co-located in first 53 bytes! */
    uint8_t *entry;               /* +0x00 */
    uint8_t *fast_call_entry;     /* +0x08 */
    uint8_t *proto_call_entry;    /* +0x10 */
    uint8_t *direct_entry;        /* +0x18 */
    uint8_t *direct_borrow_entry; /* +0x20 */
    uint32_t flags;               /* +0x28 */
    uint32_t tier2_countdown;     /* +0x2c */
    uint8_t dcs_lane_idx;         /* +0x30 */
    uint8_t pcs_lane_idx;         /* +0x31 */
    uint8_t tier;                 /* +0x32 */
    uint8_t t2_retries;           /* +0x33 */
    uint8_t disabled;             /* +0x34 */
    uint8_t orig_frame_kind;      /* +0x35 */
    uint16_t obj_site_cnt;        /* +0x36 */
    uint16_t resume_cnt;          /* +0x38 */
    uint16_t call_ic_cnt;         /* +0x3a */
    uint16_t uninit_pic_cnt;      /* +0x3c */
    uint16_t poly_pic_init_cnt;   /* +0x3e */
    /* Cache Line 1+ (cold compile/coroutine/arena metadata) */
    size_t code_size;
    uint32_t bytecode_len;
    uint32_t bailout_streak;
    uint32_t folded_entry_off;
    uint16_t ctor_ic_cnt;
    uint16_t inl_call_cnt;
    uint16_t active_inl_call;
    uint16_t body_entry_off;
    void *resume_tab;
    uint32_t last_resume_pc_off;
    uint32_t last_resume_code_off;
    uint32_t osr_entry_off;
    uint32_t coro_proto_slot;
    void *coro_fn_shape;
    void *coro_inst_proto;
    void *coro_inst_shape;
    void *obj_sites;
    uint32_t call_ic_base;
    uint32_t ctor_ic_base;
    struct TJitCode *next_retired;
    void *inl_calls;
    uint64_t inl_epoch;
    struct TJitCode *prev_code;
    struct TJitCode *next_code;
    void *owner_bc;
    void **inl_pic_bcs;
    uint16_t inl_pic_bc_cnt;
    uint8_t folded_bkt;
} TJitCode;
_Static_assert(offsetof(TJitCode, disabled) < 64, "TJitCode hot call header fits in Cache Line 0");

typedef struct TJitRuntime {
    TJitChunk *chunks;
    TJitCode *code_list;
    size_t total_bytes;
    size_t max_bytes;
    uint32_t compiled_funcs;
    uint32_t bailouts;
    uint32_t threshold;
    uint8_t enabled;
    uint8_t verbose;
    uint8_t threshold_custom;
    void *io_pool;
    uint32_t io_pool_next;
    void *gcell_pool;
    uint32_t gcell_pool_next;
    void *ctor_pool;
    uint32_t ctor_pool_next;
    uint8_t *direct_call_stub;
    uint8_t *direct_ctor_stub;
    uint8_t *put_trans_stub;
    void *mega_cache;
    void *mega_trans_cache;
    void *sk_cache;
    uint8_t *mega_get_stub;
    uint8_t *mega_put_stub;
    uint8_t *ic_way_ext_stub;
    uint8_t *ic_poly_mega_get_stub;
    uint8_t *ic_poly_mega_put_stub;
    void *latin1_chars;
    uint8_t *str_idx_stub;
    uint8_t *getter_call_stub;
    uint8_t *str_key_get_stub;
    uint8_t *ta_get_stub;
    uint8_t *ta_put_stub;
    uint8_t *gen_for_of_next_stub;

    void *str_oob_sproto_shape;
    void *str_oob_oproto_shape;
    uint32_t str_oob_sproto_cnt;
    uint32_t str_oob_oproto_cnt;
    uint64_t str_oob_epoch;
    void *re_proto_cached;
    void *re_exec_proto_shape;
    uint32_t re_exec_slot;
    void *arr_proto_shape;
    uint32_t arr_iter_slot;
    void *arr_iter_proto_shape;
    uint32_t arr_next_slot;
    uint32_t arr_proto_cnt;
    uint32_t arr_iter_proto_cnt;
    void *sp_ap_shape;
    void *sp_ac_shape;
    void *sp_getter;
    uint32_t sp_ap_cnt;
    uint32_t sp_ac_cnt;
    uint32_t sp_ctor_slot;
    uint32_t sp_species_slot;
    void *arr_iter_fn;
    void *arr_next_fn;
    uint64_t arr_iter_epoch;
    void *vref_pool[TJIT_VREF_POOL_MAX];
    uint32_t vref_pool_n;
    void *clos_pool[TJIT_CLOS_POOL_MAX];
    uint32_t clos_pool_n;
#define TJIT_REGEXP_POOL_MAX 32u
    uint32_t regexp_pool_n;
    void *regexp_pool[TJIT_REGEXP_POOL_MAX];
    void *obj_pool[5][2048];
    uint32_t obj_pool_n[5];
    uint8_t *cmp_br_stub[10];
    uint8_t *cmp_val_stub[10];
    void *re_proto_clean_shape;
    uint64_t re_proto_clean_epoch;
    void **obj_pool4_big;
    uint32_t obj_pool4_big_n;
    uint8_t *put_this_trans_stub;
    uint8_t *get_el_tail_stub;
    uint8_t *get_el2_tail_stub;
    uint8_t *put_el_tail_stub;
    uint8_t *get_len_tail_stub;
    uint8_t *cca_fast_stub;
    void *cca_sproto_sh;
    void *cca_fn_obj;
    uint32_t cca_prs_off;
    uint32_t cca_atom;
    int32_t cca_slot;
    void *arr_oob_aproto_shape;
    void *arr_oob_oproto_shape;
    uint32_t arr_oob_aproto_cnt;
    uint32_t arr_oob_oproto_cnt;
    uint64_t arr_oob_epoch;
    uint32_t gc_low_yield_streak;
#define TJIT_ARR_POOL_MAX 8192u
#define TJIT_CORO_INST_CACHE_SIZE 32u
    uint32_t arr_pool_n;
    void *arr_pool_ctx;
    void *arr_pool_ash;
    void *clos_tmpl_shape;
    void *clos_tmpl_ctx;
    void *no_ret_ip_shape;
    void *iter_proto_shape;
    void *obj_proto_shape;
    uint32_t no_ret_ip_cnt;
    uint32_t iter_proto_cnt;
    uint32_t obj_proto_cnt;
    uint64_t no_ret_epoch;
    void **obj_pool_ext[5];
    uint32_t obj_pool_ext_n[5];
    void *prom_obj_pool[1024];
    uint32_t prom_obj_pool_n;
    void *prom_data_pool[1024];
    uint32_t prom_data_pool_n;
    void *gen_data_pool[512];
    uint32_t gen_data_pool_n;
    uint64_t bc_free_epoch;
    void *agen_data_pool[1024];
    uint32_t agen_data_pool_n;
    uint8_t *mega_this_put_stub;
    void *prom_react_pool[1024];
    uint32_t prom_react_pool_n;
    void *job2_pool[1024];
    uint32_t job2_pool_n;
    void *coro_buf_pool[2][1024];
    uint32_t coro_buf_pool_n[2];
    void *afunc_data_pool[512];
    uint32_t afunc_data_pool_n;
    void *re_res_pool[256];
    uint32_t re_res_pool_n;
    void *substr_cache;
    void *re_exec_shape_cache;
    void *prom_proto_std_shape;
    void *prom_ctor_cached;
    uint32_t prom_ctor_slot;
    uint64_t prom_proto_std_epoch;
    void *agen_proto_shape;
    void *aiter_proto_shape;
    void *aiter_fn_obj;
    void *agen_next_obj;
    uint32_t aiter_slot;
    uint32_t agen_next_slot;
    uint64_t agen_proto_epoch;
    void *map_proto_shape;
    void *miter_proto_shape;
    void *map_iter_obj;
    void *miter_next_obj;
    uint32_t map_iter_slot;
    uint32_t miter_next_slot;
    uint64_t map_proto_epoch;
    void *set_proto_shape;
    void *siter_proto_shape;
    void *set_iter_obj;
    void *siter_next_obj;
    uint32_t set_iter_slot;
    uint32_t siter_next_slot;
    uint64_t set_proto_epoch;
    void *gen_proto_shape;
    void *giter_proto_shape;
    void *giter_fn_obj;
    void *gen_iter_next_obj;
    uint32_t giter_slot;
    uint32_t gen_iter_next_slot;
    uint64_t gen_proto_epoch;
    void *re_test_clean_shape;
    void *re_test_exec_obj;
    uint32_t re_test_exec_slot;
    uint64_t re_test_clean_epoch;
    void *gen_close_inst_shape;
    void *gen_close_gp_shape;
    void *gen_close_ip_shape;
    void *gen_close_op_shape;
    void *gen_close_ret_obj;
    uint32_t gen_close_ret_slot;
    uint64_t gen_close_epoch;
    void *sp_op_shape;
    uint32_t sp_op_cnt;
    uint32_t sp_op_pad;
    void *json_op_shape;
    void *json_ap_shape;
    void *json_fp_shape;
    uint64_t json_proto_epoch;
    void *re_clean_sm_obj;
    void *re_clean_exec_obj;
    void *re_clean_flags_obj;
    uint32_t re_clean_sm_slot;
    uint32_t re_clean_exec_slot;
    uint32_t re_clean_flags_slot;
    uint8_t *arena_res_base;
    size_t arena_res_size;
    size_t arena_res_used;
    uint8_t *free_val_stub;
    uint8_t *num_binop_stubs[4];
    void *call_ic_pool;
    uint32_t call_ic_pool_next;
    TJitCode *retired_code_list;
    TJitChunk *tier1_chunks;
    size_t arena_t1_top;
    uint8_t *direct_call_t2_stub;
    uint8_t *to_bool_stub;
    uint8_t *bi_alu_stub[4];
    void *json_str_cache;
    uint32_t last_json_out_len;
    void *re_inst_clean_shape;
    uint64_t re_inst_clean_epoch;
    void *gen_next_cfunc_obj;
    void *gen_next_ctx;
    void *top_bailout_st;
    uint8_t *a64_helper_stub;
    void *perf_map_fp;
    uint8_t *call_helper_stub;
    uint8_t *proto_call_stub;
    uint8_t *dcs_lanes[8];
    uint8_t *pcs_lanes[6];
    void *coll_empty_shape[4];
    void *coll_empty_proto[4];
    void *coll_ctor_cached[4];
    void *coll_ctor_shape[4];
    uint64_t coll_ctor_epoch[4];
    void *coll_state_pool[256];
    uint32_t coll_state_pool_n;
    uint8_t *dec_rc_rax_stub;
    uint8_t *objlit_alloc_stub;
    uint8_t *array_from_small_stub;
    uint8_t *direct_call_borrow_stub;
    uint8_t *direct_call_borrow_t2_stub;
    uint8_t *proto_call_borrow_stub;
    uint8_t *dcs_t2_cd_tramp;
    uint8_t *pcs_t2_cd_tramp;
    TJitCFuncDispSlot dcs_cfunc_tab[TJIT_DCS_CFUNC_TAB_SIZE];
    void *owner_rt;
    uint64_t *prop_ic_epoch_ptr;
    void *istr_cache;
    uint8_t *arr_pop_fast_stub;
    uint8_t *arr_push1_fast_stub;
    void *ap_fast_sh;
    void *ap_pop_fn;
    void *ap_push_fn;
    uint32_t ap_pop_prs_off;
    uint32_t ap_push_prs_off;
    uint32_t ap_pop_atom;
    uint32_t ap_push_atom;
    int32_t ap_pop_slot;
    int32_t ap_push_slot;
    void *top_caller_st;
    void *top_caller_ctx;
    void *cur_compiling_bc;
    void *cur_inl_pic_bcs[64];
    uint16_t cur_inl_pic_cnt;
    uint8_t cur_inl_pic_overflow;
    uint8_t re_flag_atoms_ready;
    uint32_t re_flag_atoms[8];
    void *tz_cache;
    uint8_t *light_call_stub;
    uint8_t *light_call_lanes[9];
    void *clos_proto_pool[TJIT_CLOS_POOL_MAX];
    uint32_t clos_proto_pool_n;
    void *clos_proto_tmpl_shape;
    void *clos_proto_tmpl_ctx;
    void *norm_sh_cache[TJIT_NORM_SH_CACHE_SIZE];
    void *sp_ctx;
    uint64_t sp_epoch;
    uint8_t *dcs_cf_direct_c;
    uint8_t *dcs_cf_reentrant_c;
    uint8_t *dcs_cfunc_fast_entry;
    void *dyn_call_pool;
    uint32_t dyn_call_pool_next;
    uint8_t *dyn_call_stub;
    uint8_t *folded_ret_tail_stub;
    uint8_t *folded_prologues[4];
    uint8_t *folded_shared_epilogue_stub;
    uint8_t *recycle_rc1_obj_stub;
    uint8_t *free_vals_stub;
    uint8_t prop_bkt_by_size_idx[32];
    uint8_t prop_slots_by_size_idx[32];
    uint8_t val_slots_by_size_idx[32];
    uint8_t *dcs_bmat_tramp;
    uint8_t *call_leaf_helper_stub;
    uint8_t *a64_leaf_helper_stub;
    void *bric_pool;
    uint32_t bric_pool_next;
    uint8_t *bric_get_stub;
    uint8_t *str_key_put_stub;
    uint8_t *in_fast_stub;
    uint8_t *a64_str_key_get_stub;
    uint8_t *a64_put_el_tail_stub;
    void *ta_proto_ctx;
    uint64_t ta_proto_epoch;
    void *ta_len_getter;
    void *ta_blen_getter;
    void *ta_boff_getter;
    void *ta_buf_getter;
    uint32_t ta_atom_byteLength;
    uint32_t ta_atom_byteOffset;
    uint32_t ta_atom_buffer;
    void *prom_fndata_pool[1024];
    uint32_t prom_fndata_pool_n;
    void *prom_sr_pool[1024];
    uint32_t prom_sr_pool_n;
    void *prom_new_ctor_shape;
    uint64_t prom_new_std_epoch;
    uint8_t *fclosure_fast_stub;
    void *clos_site_chunks;
    uint16_t arena_bsize_by_idx[32];
    uint16_t arena_fsize_by_idx[32];
    uint32_t rec_obj_depth;
    uint32_t y1_pad0;
    uint64_t last_ic_prune_epoch;
    void *map_rec_pool[1024];
    uint32_t map_rec_pool_n;
    uint16_t med_fsize_by_bkt[6];
    void *shape_pool[4][512];
    uint32_t shape_pool_n[4];
    uint8_t *cmp_br_reg_stub[10];
    uint8_t *a64_cmp_br_stub[10];
    uint8_t *objlit_alloc_nozero_stub;
    uint8_t *a64_get_el2_stub;
    void *last_void_fwd_cb;
    const void *last_void_hof_pc;
    int8_t last_void_fwd_n;
    uint8_t last_void_hof_res;
    uint16_t ai_pad0;
    uint32_t ai_pad1;
    uint64_t obj_proto_min_plen_epoch;
    void *obj_proto_min_plen_ptr;
    uint32_t obj_proto_min_plen;
    uint32_t aj_pad0;
    struct {
        void *fp;
        void *fsh;
        void *proto;
        void *ish;
        uint32_t proto_slot;
        uint32_t pad;
    } coro_inst_cache[TJIT_CORO_INST_CACHE_SIZE];
    void *arr_pool[TJIT_ARR_POOL_MAX];
    void *top_reduce_st;
    struct {
        void *bp_cb;
        void *cc;
    } ctor_bc_cache[16];
    uint64_t rjit_owner_tls_id;
    uint8_t rjit_migrated;
    uint8_t top_bailout_ro_args;
    uint8_t rjit_pad[6];
    uint8_t *abi_enter_tramp;
    void *prom_species_ctor_shape;
    uint64_t prom_species_epoch;
    void *prom_catch_proto_shape;
    uint64_t prom_catch_epoch;
    void *dfg_scratch;
    size_t dfg_scratch_cap;
    uint8_t dfg_scratch_busy;
} TJitRuntime;

#define QJS_HAS_BC_AOT_HINTS 1
#ifndef QBC_AOT_HINTS_DEFINED
#define QBC_AOT_HINTS_DEFINED 1
#define QBC_AOT_FLAG_OPT (1u << 0) /* Function processed / bytecode-optimized by qjsc --aot */
#define QBC_AOT_FLAG_TIER2_DIRECT                                                                  \
    (1u << 1) /* Pure numeric/ALU/TypedArray kernel: Call-#1 & OSR-#1 Tier-2 */
#define QBC_AOT_FLAG_OSR_TIER2                                                                     \
    (1u << 2) /* Loop function: mid-loop OSR compiles straight to Tier-2 */
#define QBC_AOT_FLAG_HOT_FUNC (1u << 3)  /* Hot function: pre-seed tjit_hotness for rapid tier-up */
#define QBC_AOT_FLAG_COLD_ONCE (1u << 4) /* Root script/module without loops: skip JIT completely */
#define QBC_AOT_FLAG_INLINED_INTO (1u << 5) /* Received cross-function AOT bytecode inlining */
#define QBC_AOT_FLAG_CONST_PROP                                                                    \
    (1u << 6) /* Received interprocedural closure constant propagation */
#define QBC_AOT_FLAG_LOOP_IC (1u << 7)
#define QBC_AOT_ARG_UNK 0u
#define QBC_AOT_ARG_INT 1u
#define QBC_AOT_ARG_F64 2u
#define QBC_AOT_ARG_BOOL 3u
#endif
#define TJIT_SHAPE_POOL_MAX 512u

#define TJIT_CLOS_SITE_MAX_CAPS 8u
#define TJIT_CLOS_SITE_CHUNK_CAP 256u

typedef struct TJitClosCapOp {
    uint8_t
        kind; /* 0 = outer var_refs[src_idx], 1 = sf->var_buf[src_idx], 2 = sf->arg_buf[src_idx] */
    uint8_t pad;
    uint16_t src_idx; /* var_idx in outer var_refs / var_buf / arg_buf */
    uint16_t vri;     /* precomputed outer b->vardefs[...].var_ref_idx */
    uint16_t pad2;
} TJitClosCapOp;
_Static_assert(sizeof(TJitClosCapOp) == 8, "TJitClosCapOp must be 8 bytes");

typedef struct TJitClosSite {
    void *owner_b;
    void *ccb;
    void *nm_s;
    int32_t def_argc;
    uint8_t has_proto;
    uint8_t cvc;
    uint8_t need_sf;
    uint8_t pad;
    TJitClosCapOp caps[TJIT_CLOS_SITE_MAX_CAPS];
} TJitClosSite;

typedef struct TJitClosSiteChunk {
    struct TJitClosSiteChunk *next;
    uint32_t used;
    uint32_t pad;
    TJitClosSite sites[TJIT_CLOS_SITE_CHUNK_CAP];
} TJitClosSiteChunk;

static inline int tjit_wx_begin_write(TJitChunk *ch, size_t page_lo, size_t page_hi)
{
#ifdef TJIT_DARWIN_MAP_JIT
#ifdef MADV_FREE_REUSE
    if (page_hi > ch->rx_end) {
        size_t new_lo = (page_lo < ch->rx_end) ? ch->rx_end : page_lo;
        (void)madvise(ch->base + new_lo, page_hi - new_lo, MADV_FREE_REUSE);
    }
#else
    (void)ch;
    (void)page_lo;
    (void)page_hi;
#endif
    pthread_jit_write_protect_np(0);
    return 0;
#elif defined(_WIN32)
    DWORD old_prot = 0;
    if (page_lo < ch->rx_end) {
        size_t exist_hi = (page_hi < ch->rx_end) ? page_hi : ch->rx_end;
        if (!VirtualProtect(ch->base + page_lo, exist_hi - page_lo, PAGE_READWRITE, &old_prot))
            return -1;
    }
    size_t new_lo = (page_lo < ch->rx_end) ? ch->rx_end : page_lo;
    if (page_hi > new_lo) {
        if (!VirtualAlloc(ch->base + new_lo, page_hi - new_lo, MEM_COMMIT, PAGE_READWRITE)) {
            if (page_lo < ch->rx_end) {
                size_t exist_hi = (page_hi < ch->rx_end) ? page_hi : ch->rx_end;
                (void)VirtualProtect(ch->base + page_lo, exist_hi - page_lo, PAGE_EXECUTE_READ,
                                     &old_prot);
            }
            return -1;
        }
    }
    return 0;
#else
    if (mprotect(ch->base + page_lo, page_hi - page_lo, PROT_READ | PROT_WRITE) != 0)
        return -1;
#if defined(__APPLE__) && defined(MADV_FREE_REUSE)
    if (page_hi > ch->rx_end) {
        size_t new_lo = (page_lo < ch->rx_end) ? ch->rx_end : page_lo;
        (void)madvise(ch->base + new_lo, page_hi - new_lo, MADV_FREE_REUSE);
    }
#endif
    return 0;
#endif
}

static inline void tjit_wx_rollback(TJitChunk *ch, size_t page_lo, size_t page_hi)
{
#ifdef TJIT_DARWIN_MAP_JIT
    (void)ch;
    (void)page_lo;
    (void)page_hi;
    pthread_jit_write_protect_np(1);
#elif defined(_WIN32)
    DWORD old_prot = 0;
    if (page_lo < ch->rx_end) {
        size_t exist_hi = (page_hi < ch->rx_end) ? page_hi : ch->rx_end;
        (void)VirtualProtect(ch->base + page_lo, exist_hi - page_lo, PAGE_EXECUTE_READ, &old_prot);
    }
    size_t new_lo = (page_lo < ch->rx_end) ? ch->rx_end : page_lo;
    if (page_hi > new_lo)
        (void)VirtualFree(ch->base + new_lo, page_hi - new_lo, MEM_DECOMMIT);
#else
    if (page_lo < ch->rx_end)
        (void)mprotect(ch->base + page_lo, ch->rx_end - page_lo, PROT_READ | PROT_EXEC);
    size_t new_lo = (page_lo < ch->rx_end) ? ch->rx_end : page_lo;
    if (page_hi > new_lo)
        (void)mprotect(ch->base + new_lo, page_hi - new_lo, PROT_NONE);
#endif
}

static inline int tjit_wx_end_write_rx(TJitRuntime *jrt, TJitChunk *ch, size_t page_lo,
                                       size_t page_hi)
{
#ifdef TJIT_DARWIN_MAP_JIT
    (void)jrt;
    (void)ch;
    (void)page_lo;
    (void)page_hi;
    pthread_jit_write_protect_np(1);
    return 0;
#elif defined(_WIN32)
    DWORD old_prot = 0;
    if (!VirtualProtect(ch->base + page_lo, page_hi - page_lo, PAGE_EXECUTE_READ, &old_prot)) {
        DWORD err = GetLastError();
        tjit_wx_rollback(ch, page_lo, page_hi);
        if (err == ERROR_ACCESS_DENIED && jrt)
            jrt->enabled = 0; /* Graceful ACG / Code-Integrity fallback to native Tier-0 VM */
        return -1;
    }
    return 0;
#else
    if (mprotect(ch->base + page_lo, page_hi - page_lo, PROT_READ | PROT_EXEC) != 0) {
        int saved_errno = errno;
        tjit_wx_rollback(ch, page_lo, page_hi);
        if ((saved_errno == EACCES || saved_errno == EPERM) && jrt)
            jrt->enabled = 0; /* Graceful SELinux execmem fallback to native Tier-0 VM */
        return -1;
    }
    return 0;
#endif
}

#if defined(QJS_TJIT_ASAN_ACTIVE) || defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define TJIT_VM_ZALLOC_USE_HEAP 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define TJIT_VM_ZALLOC_USE_HEAP 1
#endif
#endif

static inline int tjit_vm_zalloc_tag_fd(void)
{
#if defined(__APPLE__) && defined(VM_MAKE_TAG) && defined(VM_MEMORY_APPLICATION_SPECIFIC_1)
    return (int)VM_MAKE_TAG((unsigned)VM_MEMORY_APPLICATION_SPECIFIC_1 + 2u);
#else
    return -1;
#endif
}

/* Demand-paged zero-initialized virtual pool allocation for large sparse JIT tables.
 * Avoids upfront multi-megabyte heap memset and physical page faults on short-lived runtimes
 * while keeping fixed virtual base addresses for direct pointer/index references in machine code. */
static inline void *tjit_vm_zalloc(size_t bytes)
{
    if (bytes == 0)
        return NULL;
#if defined(TJIT_VM_ZALLOC_USE_HEAP)
    return calloc(1u, bytes);
#elif defined(_WIN32)
    return VirtualAlloc(NULL, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    size_t pmask = tjit_os_page_size() - 1u;
    size_t sz = (bytes + pmask) & ~pmask;
    int fd = tjit_vm_zalloc_tag_fd();
    void *p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, fd, 0);
    if (p == MAP_FAILED && fd != -1)
        p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
#endif
}

static inline void tjit_vm_free(void *ptr, size_t bytes)
{
    if (!ptr || bytes == 0)
        return;
#if defined(TJIT_VM_ZALLOC_USE_HEAP)
    (void)bytes;
    free(ptr);
#elif defined(_WIN32)
    (void)bytes;
    VirtualFree(ptr, 0, MEM_RELEASE);
#else
    size_t pmask = tjit_os_page_size() - 1u;
    size_t sz = (bytes + pmask) & ~pmask;
    munmap(ptr, sz);
#endif
}

/* Zero and reclaim physical pages of a tjit_vm_zalloc() mapping without faulting untouched pages. */
static inline void tjit_vm_zero_and_discard(void *ptr, size_t bytes)
{
    if (!ptr || bytes == 0)
        return;
#if defined(TJIT_VM_ZALLOC_USE_HEAP)
    memset(ptr, 0, bytes);
#elif defined(_WIN32)
    memset(ptr, 0, bytes);
#elif defined(__APPLE__)
    size_t pmask = tjit_os_page_size() - 1u;
    size_t sz = (bytes + pmask) & ~pmask;
    int fd = tjit_vm_zalloc_tag_fd();
    void *p = mmap(ptr, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, fd, 0);
    if (p == MAP_FAILED && fd != -1)
        p = mmap(ptr, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (p != MAP_FAILED)
        return;
    memset(ptr, 0, bytes);
#else
    size_t pmask = tjit_os_page_size() - 1u;
    size_t sz = (bytes + pmask) & ~pmask;
    if (madvise(ptr, sz, MADV_DONTNEED) == 0)
        return;
    memset(ptr, 0, bytes);
#endif
}

static TJitChunk *tjit_arena_new_chunk_ex(TJitRuntime *jrt, size_t min_bytes, int is_temp_t1)
{
    size_t page_sz = tjit_os_page_size();
    size_t unit = (TJIT_CHUNK_SIZE >= page_sz) ? TJIT_CHUNK_SIZE : page_sz;
    size_t sz = unit;
    while (sz < min_bytes)
        sz += unit;
    if (jrt->total_bytes + sz > jrt->max_bytes)
        return NULL;
#if defined(_WIN32)
    if (!jrt->arena_res_base && jrt->chunks == NULL && jrt->tier1_chunks == NULL &&
        jrt->max_bytes >= sz) {
        size_t pmask = page_sz - 1u;
        size_t rsz = (jrt->max_bytes + pmask) & ~pmask;
        void *res = VirtualAlloc(NULL, rsz, MEM_RESERVE, PAGE_NOACCESS);
        if (res != NULL) {
            jrt->arena_res_base = (uint8_t *)res;
            jrt->arena_res_size = rsz;
            jrt->arena_res_used = 0;
            jrt->arena_t1_top = rsz;
        }
    }
    void *mem = NULL;
    int is_sub = 0;
    if (jrt->arena_res_base && jrt->arena_res_used + sz <= jrt->arena_t1_top) {
        mem = is_temp_t1 ? (jrt->arena_res_base + (jrt->arena_t1_top - sz))
                         : (jrt->arena_res_base + jrt->arena_res_used);
        is_sub = 1;
    }
    if (mem == NULL) {
        mem = VirtualAlloc(NULL, sz, MEM_RESERVE, PAGE_NOACCESS);
        if (mem == NULL)
            return NULL;
    }
#elif defined(TJIT_DARWIN_MAP_JIT)
    /* Apple Silicon hardened runtime enforces thread-level APRR W^X on MAP_JIT regions */
    int mmap_fd = -1;
#if defined(VM_MAKE_TAG) && defined(VM_MEMORY_APPLICATION_SPECIFIC_1)
    mmap_fd = (int)VM_MAKE_TAG((unsigned)VM_MEMORY_APPLICATION_SPECIFIC_1 + 1u);
#endif
    if (!jrt->arena_res_base && jrt->chunks == NULL && jrt->tier1_chunks == NULL &&
        jrt->max_bytes >= sz) {
        size_t pmask = page_sz - 1u;
        size_t rsz = (jrt->max_bytes + pmask) & ~pmask;
        void *res = mmap(NULL, rsz, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, mmap_fd, 0);
        if (res == MAP_FAILED && mmap_fd != -1)
            res = mmap(NULL, rsz, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
        if (res != MAP_FAILED) {
            pthread_jit_write_protect_np(1);
            jrt->arena_res_base = (uint8_t *)res;
            jrt->arena_res_size = rsz;
            jrt->arena_res_used = 0;
            jrt->arena_t1_top = rsz;
        }
    }
    void *mem = MAP_FAILED;
    int is_sub = 0;
    if (jrt->arena_res_base && jrt->arena_res_used + sz <= jrt->arena_t1_top) {
        mem = is_temp_t1 ? (jrt->arena_res_base + (jrt->arena_t1_top - sz))
                         : (jrt->arena_res_base + jrt->arena_res_used);
        is_sub = 1;
    }
    if (mem == MAP_FAILED) {
        mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, mmap_fd, 0);
        if (mem == MAP_FAILED && mmap_fd != -1)
            mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
        if (mem == MAP_FAILED) {
            if (errno == EPERM || errno == EACCES || errno == EINVAL)
                jrt->enabled =
                    0; /* Graceful hardened-runtime/sandbox fallback to native Tier-0 VM */
            return NULL;
        }
        pthread_jit_write_protect_np(1);
    }
#else
    int mmap_flags = MAP_PRIVATE | MAP_ANONYMOUS;
    int mmap_fd = -1;
#if defined(__APPLE__) && QJS_APPLE_MACOS_JIT_OK && defined(MAP_JIT)
    mmap_flags |= MAP_JIT;
#endif
#if defined(__APPLE__) && QJS_APPLE_MACOS_JIT_OK && defined(VM_MAKE_TAG) &&                        \
    defined(VM_MEMORY_APPLICATION_SPECIFIC_1)
    mmap_fd = (int)VM_MAKE_TAG((unsigned)VM_MEMORY_APPLICATION_SPECIFIC_1 + 1u);
#endif
    if (!jrt->arena_res_base && jrt->chunks == NULL && jrt->tier1_chunks == NULL &&
        jrt->max_bytes >= sz) {
        size_t pmask = page_sz - 1u;
        size_t rsz = (jrt->max_bytes + pmask) & ~pmask;
        void *res = mmap(NULL, rsz, PROT_NONE, mmap_flags, mmap_fd, 0);
#if defined(__APPLE__) && QJS_APPLE_MACOS_JIT_OK && defined(MAP_JIT)
        if (res == MAP_FAILED && mmap_fd != -1)
            res = mmap(NULL, rsz, PROT_NONE, mmap_flags, -1, 0);
        if (res == MAP_FAILED)
            res = mmap(NULL, rsz, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
        if (res != MAP_FAILED) {
#if defined(__ANDROID__) || defined(__linux__)
            (void)prctl(PR_SET_VMA, (unsigned long)PR_SET_VMA_ANON_NAME,
                        (unsigned long)(uintptr_t)res, (unsigned long)rsz,
                        (unsigned long)(uintptr_t)"qjs-jit-code");
#endif
            jrt->arena_res_base = (uint8_t *)res;
            jrt->arena_res_size = rsz;
            jrt->arena_res_used = 0;
            jrt->arena_t1_top = rsz;
        }
    }
    void *mem = MAP_FAILED;
    int is_sub = 0;
    if (jrt->arena_res_base && jrt->arena_res_used + sz <= jrt->arena_t1_top) {
        mem = is_temp_t1 ? (jrt->arena_res_base + (jrt->arena_t1_top - sz))
                         : (jrt->arena_res_base + jrt->arena_res_used);
        is_sub = 1;
    }
    if (mem == MAP_FAILED) {
        mem = mmap(NULL, sz, PROT_NONE, mmap_flags, mmap_fd, 0);
#if defined(__APPLE__) && QJS_APPLE_MACOS_JIT_OK && defined(MAP_JIT)
        if (mem == MAP_FAILED && mmap_fd != -1)
            mem = mmap(NULL, sz, PROT_NONE, mmap_flags, -1, 0);
        if (mem == MAP_FAILED)
            mem = mmap(NULL, sz, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
        if (mem == MAP_FAILED)
            return NULL;
#if defined(__ANDROID__) || defined(__linux__)
        (void)prctl(PR_SET_VMA, (unsigned long)PR_SET_VMA_ANON_NAME, (unsigned long)(uintptr_t)mem,
                    (unsigned long)sz, (unsigned long)(uintptr_t)"qjs-jit-code");
#endif
    }
#endif
    TJitChunk *ch = (TJitChunk *)malloc(sizeof(TJitChunk));
    if (!ch) {
        if (!is_sub) {
#if defined(_WIN32)
            VirtualFree(mem, 0, MEM_RELEASE);
#else
            munmap(mem, sz);
#endif
        }
        return NULL;
    }
    if (is_sub) {
        if (is_temp_t1)
            jrt->arena_t1_top -= sz;
        else
            jrt->arena_res_used += sz;
    }
    ch->base = (uint8_t *)mem;
    ch->size = sz;
    ch->used = 0;
    ch->rx_end = 0;
    ch->is_exec = 0;
    ch->is_subslice = is_sub;
    if (is_temp_t1) {
        ch->next = jrt->tier1_chunks;
        jrt->tier1_chunks = ch;
    } else {
        ch->next = jrt->chunks;
        jrt->chunks = ch;
    }
    jrt->total_bytes += sz;
    return ch;
}

static inline TJitChunk *tjit_arena_new_chunk(TJitRuntime *jrt, size_t min_bytes)
{
    return tjit_arena_new_chunk_ex(jrt, min_bytes, 0);
}

static inline uint8_t *tjit_arena_publish(TJitRuntime *jrt, const uint8_t *src, size_t len)
{
    size_t aligned_len = (len + 15u) & ~(size_t)15u;
    TJitChunk *ch = jrt->chunks;
    if (!ch || ch->used + aligned_len > ch->size) {
        ch = tjit_arena_new_chunk(jrt, aligned_len);
        if (!ch)
            return NULL;
    }
    size_t pmask = tjit_os_page_size() - 1u;
    size_t dst_off = ch->used;
    size_t page_lo = dst_off & ~pmask;
    size_t page_hi = (dst_off + aligned_len + pmask) & ~pmask;
    if (tjit_wx_begin_write(ch, page_lo, page_hi) != 0)
        return NULL;
    uint8_t *dst = ch->base + dst_off;
    memcpy(dst, src, len);
    size_t fill_end = (page_hi > ch->rx_end) ? (page_hi - dst_off) : aligned_len;
    if (fill_end > len) {
#ifdef __aarch64__
        /* __aarch64__ BRK #0 (0xD4200000 LE) on 4B slots; 0x00 (UDF #0) on sub-word tail */
        size_t pad_off = len;
        while ((pad_off & 3u) != 0u && pad_off < fill_end)
            dst[pad_off++] = 0x00u;
        const uint32_t brk0 = 0xD4200000u;
        for (; pad_off + 4u <= fill_end; pad_off += 4u)
            memcpy(dst + pad_off, &brk0, 4u);
#else
        memset(dst + len, 0xCC, fill_end - len); /* INT3 padding */
#endif
    }
    if (tjit_wx_end_write_rx(jrt, ch, page_lo, page_hi) != 0)
        return NULL;
#ifdef TJIT_DARWIN_MAP_JIT
    sys_icache_invalidate(dst, fill_end);
#elif defined(_WIN32)
    FlushInstructionCache(GetCurrentProcess(), dst, fill_end);
#elif defined(__aarch64__)
    __builtin___clear_cache((char *)dst, (char *)(dst + fill_end));
#endif
    ch->used += aligned_len;
    if (page_hi > ch->rx_end)
        ch->rx_end = page_hi;
    ch->is_exec = 1;
    return dst;
}

static inline void tjit_arena_free_all(TJitRuntime *jrt)
{
    for (int pass = 0; pass < 2; pass++) {
        TJitChunk *ch = (pass == 0) ? jrt->chunks : jrt->tier1_chunks;
        while (ch) {
            TJitChunk *next = ch->next;
            if (!ch->is_subslice) {
#if defined(_WIN32)
                VirtualFree(ch->base, 0, MEM_RELEASE);
#else
                munmap(ch->base, ch->size);
#endif
            }
            free(ch);
            ch = next;
        }
    }
    if (jrt->arena_res_base) {
#if defined(_WIN32)
        VirtualFree(jrt->arena_res_base, 0, MEM_RELEASE);
#else
        munmap(jrt->arena_res_base, jrt->arena_res_size);
#endif
        jrt->arena_res_base = NULL;
        jrt->arena_res_size = 0;
        jrt->arena_res_used = 0;
        jrt->arena_t1_top = 0;
    }
    jrt->chunks = NULL;
    jrt->tier1_chunks = NULL;
    jrt->total_bytes = 0;
}

#endif /* QJS_TJIT_ARENA_H */
