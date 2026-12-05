/* Isolated regression test for Wave F1.5 trailing ASCII byte-set prefilter:
 * verifies that anchored and sticky patterns (whose start-position mismatch
 * fails in O(1)) NEVER enter the full-input trailing-byte scan (scan count 0),
 * while unanchored patterns like Hono's /(?:^|&)[^=&]*[%+]/ DO enter the scan
 * (scan count 1) without relying on machine-dependent timing thresholds. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "src/common/regexp/libregexp.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t qjs_test_regexp_trailing_scan_count = 0;

bool lre_check_stack_overflow(void *opaque, size_t alloca_size)
{
    (void)opaque;
    (void)alloca_size;
    return false;
}

int lre_check_timeout(void *opaque)
{
    (void)opaque;
    return 0;
}

void *lre_realloc(void *opaque, void *ptr, size_t size)
{
    (void)opaque;
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    return realloc(ptr, size);
}

static uint8_t *compile_pattern(const char *pat, int flags)
{
    char error[128];
    int len = 0;
    uint8_t *bc = lre_compile(&len, error, sizeof(error), pat, strlen(pat), flags, NULL);
    assert(bc != NULL && error[0] == '\0');
    assert(lre_prepare_bytecode(bc, len, true) == 0);
    return bc;
}

static int run_exec(const uint8_t *bc, const char *input, size_t len, uint64_t *scans_out)
{
    uint8_t *capture[16];
    memset(capture, 0, sizeof(capture));
    qjs_test_regexp_trailing_scan_count = 0;
    int rc = lre_exec(capture, bc, (const uint8_t *)input, 0, (int)len, 0, NULL);
    *scans_out = qjs_test_regexp_trailing_scan_count;
    return rc;
}

int main(void)
{
    char buf32[32];
    char buf4096[4096];
    uint64_t scans = 0;
    int rc = 0;

    buf32[0] = 'x';
    memset(buf32 + 1, 'a', sizeof(buf32) - 1);
    buf4096[0] = 'x';
    memset(buf4096 + 1, 'a', sizeof(buf4096) - 1);

    /* 1. Anchored /^GET[+%]/ on 32 B and 4,096 B first-byte mismatches: 0 scans. */
    uint8_t *bc_anc = compile_pattern("^GET[+%]", 0);
    rc = run_exec(bc_anc, buf32, sizeof(buf32), &scans);
    assert(rc == 0 && scans == 0);
    rc = run_exec(bc_anc, buf4096, sizeof(buf4096), &scans);
    assert(rc == 0 && scans == 0);
    /* Anchored positive match also skips the full-input scan (0 scans). */
    rc = run_exec(bc_anc, "GET%20", 6, &scans);
    assert(rc == 1 && scans == 0);
    free(bc_anc);

    /* 2. Sticky /GET[+%]/y on 4,096 B mismatch: 0 scans. */
    uint8_t *bc_sticky = compile_pattern("GET[+%]", LRE_FLAG_STICKY);
    rc = run_exec(bc_sticky, buf4096, sizeof(buf4096), &scans);
    assert(rc == 0 && scans == 0);
    free(bc_sticky);

    /* 3. Unanchored Hono query pattern /(?:^|&)[^=&]*[%+]/ negative & positive controls: 1 scan. */
    uint8_t *bc_hono = compile_pattern("(?:^|&)[^=&]*[%+]", 0);
    const char *q_miss = "region=eu-west&sort=desc&currency=EUR&limit=8";
    rc = run_exec(bc_hono, q_miss, strlen(q_miss), &scans);
    assert(rc == 0 && scans == 1);
    const char *q_hit = "region=eu-west&foo%20=bar";
    rc = run_exec(bc_hono, q_hit, strlen(q_hit), &scans);
    assert(rc == 1 && scans == 1);
    free(bc_hono);

    puts("REGEXP_TRAILING_PREFILTER_PASS");
    return 0;
}
