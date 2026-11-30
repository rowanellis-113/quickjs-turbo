/* Internal RegExp compiler and executor header shared by native and portable callers. */
#ifndef QJS_RE_BYTECODE_HEADER_H
#define QJS_RE_BYTECODE_HEADER_H

#define RE_HEADER_FLAGS 0
#define RE_HEADER_CAPTURE_COUNT 2
#define RE_HEADER_REGISTER_COUNT 3
#define RE_HEADER_BYTECODE_LEN 4

#define RE_HEADER_LEN 8

/* Compact programs retain the v29 header, opcodes and group-name trailer. For
   extended programs the length's high bit makes a legacy reader reject the
   buffer. The last capture index follows the body, before any group names. */
#define RE_EXTENDED_BODY (UINT32_C(1) << 31)

static inline uint32_t re_body_len(const uint8_t *bc)
{
    return get_u32(bc + RE_HEADER_BYTECODE_LEN) & ~RE_EXTENDED_BODY;
}

static inline int re_capture_count(const uint8_t *bc_buf)
{
    if (likely(bc_buf[RE_HEADER_CAPTURE_COUNT] != 0))
        return bc_buf[RE_HEADER_CAPTURE_COUNT];
    return 1 + (int)get_u16(bc_buf + RE_HEADER_LEN + re_body_len(bc_buf));
}

#endif
