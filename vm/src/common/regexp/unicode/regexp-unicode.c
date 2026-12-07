/* Isolate the retained regexp dependency; keep upstream input files intact.
 * The three adjacent libunicode files are exact, licensed upstream sources.
 * This translation unit is used only by the pinned 0.15.1 native backend. */
#include "regexp-unicode.h"
#include "libunicode.c"

typedef struct {
    uint32_t canonical;
    uint16_t first;
    uint16_t count;
} RegExpFoldClass;

#include "regexp-casefold-data.h"

const uint32_t *qjs_frame_regexp_fold_char(uint32_t canonical, bool is_unicode, int *count)
{
    const RegExpFoldClass *classes =
        is_unicode ? regexp_fold_unicode_classes : regexp_fold_legacy_classes;
    const uint32_t *members = is_unicode ? regexp_fold_unicode_members : regexp_fold_legacy_members;
    size_t low = 0, high = is_unicode ? countof(regexp_fold_unicode_classes)
                                      : countof(regexp_fold_legacy_classes);
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (classes[mid].canonical < canonical)
            low = mid + 1;
        else if (classes[mid].canonical > canonical)
            high = mid;
        else {
            *count = classes[mid].count;
            return members + classes[mid].first;
        }
    }
    *count = 0;
    return NULL;
}

static bool regexp_fold_range_contains(const CharRange *range, uint32_t c)
{
    int low = 0, high = range->len / 2;
    while (low < high) {
        int mid = low + (high - low) / 2;
        if (c < range->points[2 * mid])
            high = mid;
        else if (c >= range->points[2 * mid + 1])
            low = mid + 1;
        else
            return true;
    }
    return false;
}

static int regexp_emit_ascii_mask(CharRange *cr, uint64_t lo, uint64_t hi)
{
    cr->len = 0;
    uint32_t base = 0;
    uint64_t words[2] = {lo, hi};
    int run_start = -1;
    for (int w = 0; w < 2; w++) {
        uint64_t m = words[w];
        for (int b = 0; b < 64; b++) {
            if ((m >> b) & 1ULL) {
                if (run_start < 0)
                    run_start = (int)(base + (uint32_t)b);
            } else if (run_start >= 0) {
                if (cr_add_interval(cr, (uint32_t)run_start, base + (uint32_t)b))
                    return -1;
                run_start = -1;
            }
        }
        base += 64;
    }
    if (run_start >= 0) {
        if (cr_add_interval(cr, (uint32_t)run_start, 128))
            return -1;
    }
    return 0;
}

static inline void regexp_build_ascii_mask(const CharRange *cr, uint64_t *plo, uint64_t *phi)
{
    uint64_t lo = 0, hi = 0;
    for (int i = 0; i < cr->len; i += 2) {
        uint32_t a = cr->points[i];
        uint32_t b = cr->points[i + 1];
        if (a < 64) {
            uint32_t end_lo = b < 64 ? b : 64;
            uint32_t cnt = end_lo - a;
            uint64_t mask = (cnt == 64) ? ~0ULL : (((1ULL << cnt) - 1ULL) << a);
            lo |= mask;
        }
        if (b > 64) {
            uint32_t start_hi = a > 64 ? a - 64 : 0;
            uint32_t end_hi = b - 64;
            uint32_t cnt = end_hi - start_hi;
            uint64_t mask = (cnt == 64) ? ~0ULL : (((1ULL << cnt) - 1ULL) << start_hi);
            hi |= mask;
        }
    }
    *plo = lo;
    *phi = hi;
}

int qjs_frame_regexp_cr_canonicalize_fast(CharRange *cr, bool is_unicode)
{
    if (cr->len == 0)
        return 0;
    if (cr->points[cr->len - 1] <= 0x80) {
        uint64_t lo, hi;
        const uint64_t upper_mask = ((1ULL << 26) - 1ULL) << 1;
        const uint64_t lower_mask = ((1ULL << 26) - 1ULL) << 33;
        regexp_build_ascii_mask(cr, &lo, &hi);
        if (is_unicode) {
            uint64_t u = hi & upper_mask;
            if (!u)
                return 0;
            hi = (hi & ~upper_mask) | (u << 32);
        } else {
            uint64_t l = hi & lower_mask;
            if (!l)
                return 0;
            hi = (hi & ~lower_mask) | (l >> 32);
        }
        return regexp_emit_ascii_mask(cr, lo, hi);
    }

    const uint32_t *domain = is_unicode ? regexp_fold_unicode_domain : regexp_fold_legacy_domain;
    size_t domain_len =
        is_unicode ? countof(regexp_fold_unicode_domain) : countof(regexp_fold_legacy_domain);
    CharRange cr_inter, cr_sub, cr_result;
    int ret = -1;

    cr_init(&cr_inter, cr->mem_opaque, cr->realloc_func);
    cr_init(&cr_sub, cr->mem_opaque, cr->realloc_func);
    cr_init(&cr_result, cr->mem_opaque, cr->realloc_func);

    if (cr_op(&cr_inter, domain, (int)domain_len, cr->points, cr->len, CR_OP_INTER))
        goto done;
    if (cr_inter.len == 0) {
        ret = 0;
        goto done;
    }
    if (cr_op(&cr_sub, cr->points, cr->len, domain, (int)domain_len, CR_OP_SUB))
        goto done;

    uint32_t d_start = (uint32_t)-1;
    uint32_t d_end = (uint32_t)-1;
    for (int i = 0; i < cr_inter.len; i += 2) {
        uint32_t start = cr_inter.points[i];
        uint32_t end = cr_inter.points[i + 1];
        for (uint32_t c = start; c < end; c++) {
            uint32_t d = (uint32_t)lre_canonicalize(c, is_unicode);
            if (d_start == (uint32_t)-1) {
                d_start = d;
                d_end = d + 1;
            } else if (d_end == d) {
                d_end++;
            } else {
                if (cr_add_interval(&cr_result, d_start, d_end))
                    goto done;
                d_start = d;
                d_end = d + 1;
            }
        }
    }
    if (d_start != (uint32_t)-1) {
        if (cr_add_interval(&cr_result, d_start, d_end))
            goto done;
    }
    cr_sort_and_remove_overlap(&cr_result);
    cr->len = 0;
    if (cr_op(cr, cr_sub.points, cr_sub.len, cr_result.points, cr_result.len, CR_OP_UNION))
        goto done;
    ret = 0;
done:
    cr_free(&cr_inter);
    cr_free(&cr_sub);
    cr_free(&cr_result);
    return ret;
}

int qjs_frame_regexp_expand_ranges(CharRange *result, const CharRange *folded, bool is_unicode)
{
    if (folded->len == 0) {
        result->len = 0;
        return 0;
    }
    if (folded->points[folded->len - 1] <= 0x80) {
        uint64_t lo, hi;
        const uint64_t upper_mask = ((1ULL << 26) - 1ULL) << 1;
        const uint64_t lower_mask = ((1ULL << 26) - 1ULL) << 33;
        regexp_build_ascii_mask(folded, &lo, &hi);
        if (is_unicode) {
            hi &= ~upper_mask;
            uint64_t accepted = hi & lower_mask;
            hi |= (accepted >> 32);
            if (regexp_emit_ascii_mask(result, lo, hi))
                return -1;
            if (accepted & (1ULL << ('s' - 64))) {
                if (cr_add_interval(result, 0x017F, 0x0180))
                    return -1;
            }
            if (accepted & (1ULL << ('k' - 64))) {
                if (cr_add_interval(result, 0x212A, 0x212B))
                    return -1;
            }
            return 0;
        }
        hi &= ~lower_mask;
        uint64_t accepted = hi & upper_mask;
        hi |= (accepted << 32);
        return regexp_emit_ascii_mask(result, lo, hi);
    }

    const RegExpFoldClass *classes =
        is_unicode ? regexp_fold_unicode_classes : regexp_fold_legacy_classes;
    const uint32_t *members = is_unicode ? regexp_fold_unicode_members : regexp_fold_legacy_members;
    const uint32_t *domain = is_unicode ? regexp_fold_unicode_domain : regexp_fold_legacy_domain;
    size_t domain_len =
        is_unicode ? countof(regexp_fold_unicode_domain) : countof(regexp_fold_legacy_domain);
    size_t class_count =
        is_unicode ? countof(regexp_fold_unicode_classes) : countof(regexp_fold_legacy_classes);
    CharRange extra;
    size_t i, j;
    int ret = -1;

    /* For a complement, unioning aliases with folded alone is wrong: e.g.
       [^a]/iu contains 'A' in folded but must reject it after folding. Remove
       every nonidentity source first, then add exactly the accepted classes. */
    if (cr_op(result, folded->points, folded->len, domain, (int)domain_len, CR_OP_SUB))
        return -1;
    cr_init(&extra, result->mem_opaque, result->realloc_func);
    for (i = 0; i < class_count; i++) {
        if (!regexp_fold_range_contains(folded, classes[i].canonical))
            continue;
        for (j = 0; j < classes[i].count; j++) {
            uint32_t c = members[classes[i].first + j];
            if (cr_add_interval(&extra, c, c + 1))
                goto done;
        }
    }
    cr_sort_and_remove_overlap(&extra);
    ret = cr_op1(result, extra.points, extra.len, CR_OP_UNION);
done:
    cr_free(&extra);
    return ret;
}
