/* x86-64 SSE2/SSSE3 16B/iter byte-run scanners for libregexp.c (MIT). */
#if defined(__SSE2__) || defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#include <tmmintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#elif defined(__GNUC__) || defined(__clang__)
#include <cpuid.h>
#endif

#define LRE_HAVE_X86_SIMD 1
#define LRE_HAVE_SIMD 1

static inline int lre_x86_has_ssse3(void)
{
#if defined(__SSSE3__)
    return 1;
#else
    static int cached = -1;
    int v = cached;
    if (v >= 0)
        return v;
    int has = 0;
#if defined(_MSC_VER) && !defined(__clang__)
    int info[4] = {0, 0, 0, 0};
    __cpuid(info, 1);
    has = (info[2] & (1 << 9)) != 0 ? 1 : 0;
#elif defined(__GNUC__) || defined(__clang__)
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (__get_cpuid(1, &eax, &ebx, &ecx, &edx))
        has = (ecx & (1u << 9)) != 0 ? 1 : 0;
#endif
    cached = has;
    return has;
#endif
}

static inline const uint8_t *lre_x86_scan_dot8(const uint8_t *cptr, const uint8_t *seg_end)
{
    const __m128i v_nl = _mm_set1_epi8('\n');
    const __m128i v_cr = _mm_set1_epi8('\r');
    while (cptr + 16 <= seg_end) {
        __m128i v = _mm_loadu_si128((const __m128i *)cptr);
        __m128i stop = _mm_or_si128(_mm_cmpeq_epi8(v, v_nl), _mm_cmpeq_epi8(v, v_cr));
        if (_mm_movemask_epi8(stop) != 0)
            break;
        cptr += 16;
    }
    return cptr;
}

static inline const uint8_t *lre_x86_scan_range1_8(const uint8_t *cptr, const uint8_t *seg_end,
                                                   uint8_t lo0, uint8_t hi0)
{
    const __m128i bias = _mm_set1_epi8((char)0x80u);
    const __m128i vlo0 = _mm_set1_epi8((char)(lo0 ^ 0x80u));
    const __m128i vhi0 = _mm_set1_epi8((char)(hi0 ^ 0x80u));
    while (cptr + 16 <= seg_end) {
        __m128i vb = _mm_xor_si128(_mm_loadu_si128((const __m128i *)cptr), bias);
        __m128i bad = _mm_or_si128(_mm_cmpgt_epi8(vlo0, vb), _mm_cmpgt_epi8(vb, vhi0));
        if (_mm_movemask_epi8(bad) != 0)
            break;
        cptr += 16;
    }
    return cptr;
}

static inline const uint8_t *lre_x86_scan_range2_8(const uint8_t *cptr, const uint8_t *seg_end,
                                                   uint8_t lo0, uint8_t hi0, uint8_t lo1,
                                                   uint8_t hi1)
{
    const __m128i bias = _mm_set1_epi8((char)0x80u);
    const __m128i vlo0 = _mm_set1_epi8((char)(lo0 ^ 0x80u));
    const __m128i vhi0 = _mm_set1_epi8((char)(hi0 ^ 0x80u));
    const __m128i vlo1 = _mm_set1_epi8((char)(lo1 ^ 0x80u));
    const __m128i vhi1 = _mm_set1_epi8((char)(hi1 ^ 0x80u));
    while (cptr + 16 <= seg_end) {
        __m128i vb = _mm_xor_si128(_mm_loadu_si128((const __m128i *)cptr), bias);
        __m128i bad0 = _mm_or_si128(_mm_cmpgt_epi8(vlo0, vb), _mm_cmpgt_epi8(vb, vhi0));
        __m128i bad1 = _mm_or_si128(_mm_cmpgt_epi8(vlo1, vb), _mm_cmpgt_epi8(vb, vhi1));
        if (_mm_movemask_epi8(_mm_and_si128(bad0, bad1)) != 0)
            break;
        cptr += 16;
    }
    return cptr;
}

#if (defined(__GNUC__) || defined(__clang__)) && !defined(__SSSE3__)
__attribute__((target("ssse3")))
#endif
static const uint8_t *lre_x86_find_bm8_ssse3(const uint8_t *p, const uint8_t *end,
                                             const uint8_t lo_arr[16], int non_ascii,
                                             const uint64_t bm[4])
{
    static const uint8_t hi_bits[16] = {1, 2, 4, 8, 16, 32, 64, 128, 0, 0, 0, 0, 0, 0, 0, 0};
    const __m128i lo_tbl = _mm_loadu_si128((const __m128i *)lo_arr);
    const __m128i hi_tbl = _mm_loadu_si128((const __m128i *)hi_bits);
    const __m128i mask_0f = _mm_set1_epi8(0x0f);
    const __m128i zero = _mm_setzero_si128();
    while (p + 16 <= end) {
        __m128i v = _mm_loadu_si128((const __m128i *)p);
        __m128i row = _mm_shuffle_epi8(lo_tbl, _mm_and_si128(v, mask_0f));
        __m128i hi_idx = _mm_and_si128(_mm_srli_epi16(v, 4), mask_0f);
        __m128i bit = _mm_shuffle_epi8(hi_tbl, hi_idx);
        __m128i hit = _mm_and_si128(row, bit);
        int any = _mm_movemask_epi8(_mm_cmpeq_epi8(hit, zero)) != 0xffff;
        if (!any && non_ascii)
            any = _mm_movemask_epi8(v) != 0;
        if (any) {
            for (unsigned i = 0; i < 16u; i++) {
                uint8_t ch = p[i];
                if ((bm[ch >> 6] >> (ch & 63)) & 1ULL)
                    return p + i;
            }
        }
        p += 16;
    }
    while (p < end) {
        uint8_t ch = *p;
        if ((bm[ch >> 6] >> (ch & 63)) & 1ULL)
            return p;
        p++;
    }
    return NULL;
}

static inline const uint8_t *lre_x86_find_bm8(const uint8_t *p, const uint8_t *end,
                                              const uint8_t lo_arr[16], int non_ascii,
                                              const uint64_t bm[4])
{
    if (lre_x86_has_ssse3())
        return lre_x86_find_bm8_ssse3(p, end, lo_arr, non_ascii, bm);
    while (p < end) {
        uint8_t ch = *p;
        if ((bm[ch >> 6] >> (ch & 63)) & 1ULL)
            return p;
        p++;
    }
    return NULL;
}
#endif
