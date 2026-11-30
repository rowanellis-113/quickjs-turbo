/* MIT. Codegen regression: an anchored pattern must not carry the compiler's
 * retry-at-every-position search prefix, while an unanchored one must keep it.
 *
 * The 16-bit capture port widened save_start's capture operand from one to two
 * bytes. The anchored fast path located the first body opcode by a hardcoded
 * byte offset; after the widening that slot held the high byte of group zero,
 * so the anchored proof silently stopped firing and every anchored match
 * retried at every input position (a measurable capture/backref regression).
 * This fixture derives the offset from the opcode width so a future widening
 * cannot silently break it again.
 *
 * Run with the optional search hints disabled (see CMake ENVIRONMENT) so the
 * first body opcode is the compiler's real entry, not an execution wrapper. */
#include "quickjs.h"
#include "cutils.h"
#include "src/common/regexp/libregexp.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error Codegen fixture requires active assertions.
#endif

enum {
#define DEF(id, size) OP_##id,
#include "src/common/regexp/libregexp-opcode.h"
#undef DEF
    OP_COUNT_MARKER
};

/* Local opcode-size table, generated from the shared DEF list. */
static const uint8_t opcode_size[] = {
#define DEF(id, size) size,
#include "src/common/regexp/libregexp-opcode.h"
#undef DEF
};

/* Compact bytecode header: flags (u16), capture and register counts (u8), body length (u32). */
#define HDR_LEN 8
#define HDR_BYTECODE_LEN 4

static uint8_t *compile(JSContext *ctx, const char *pat, int *length)
{
    char error[128];
    uint8_t *code = lre_compile(length, error, sizeof(error), pat, strlen(pat), 0, ctx);
    assert(code && !error[0]);
    assert(!lre_prepare_bytecode(code, *length, true));
    return code;
}

static void check(JSContext *ctx, const char *pat, int expect_anchored)
{
    int length;
    uint8_t *code = compile(ctx, pat, &length);
    int body_len = (int)get_u32(code + HDR_BYTECODE_LEN);
    const uint8_t *body = code + HDR_LEN;
    const int save_size = opcode_size[OP_save_start];

    assert(body_len > 0);
    if (expect_anchored) {
        /* Anchored ^pat: retry prefix removed; body starts at save_start and
         * the mandatory line_start follows at the opcode-width-derived slot. */
        assert(body[0] == OP_save_start);
        assert(save_size < body_len);
        assert(body[save_size] == OP_line_start);
        printf("ANCHOR_OK pat='%s' first=%d body_len=%d save_size=%d line_start_at=%d\n", pat,
               body[0], body_len, save_size, save_size);
    } else {
        /* Unanchored pat: retry prefix retained (starts with split_goto_first). */
        assert(body[0] == OP_split_goto_first);
        printf("UNANCHOR_OK pat='%s' first=%d body_len=%d\n", pat, body[0], body_len);
    }
    js_free(ctx, code);
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    assert(rt && ctx);

    /* Anchored: no retry-at-every-position prefix. */
    check(ctx, "^ab", 1);
    check(ctx, "^a+b", 1);
    check(ctx, "^abc$", 1);
    /* Unanchored: retry prefix must be retained. */
    check(ctx, "ab", 0);
    check(ctx, "a+b", 0);
    check(ctx, "abc$", 0);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("ANCHOR_CODEGEN_OK\n");
    return 0;
}
