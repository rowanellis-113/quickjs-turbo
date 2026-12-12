/* Minimal <execinfo.h> backtrace() shim over libgcc <unwind.h> for musl CTest binaries. MIT. */
#ifndef QJS_TEST_MUSL_EXECINFO_H
#define QJS_TEST_MUSL_EXECINFO_H

#include <stdint.h>
#include <unwind.h>

typedef struct {
    void **frames;
    int count;
    int limit;
} qjs_musl_bt_state;

static _Unwind_Reason_Code qjs_musl_bt_step(struct _Unwind_Context *ctx, void *opaque)
{
    qjs_musl_bt_state *st = (qjs_musl_bt_state *)opaque;
    if (st->count >= st->limit) {
        return _URC_END_OF_STACK;
    }
    uintptr_t ip = _Unwind_GetIP(ctx);
    if (!ip) {
        return _URC_END_OF_STACK;
    }
    st->frames[st->count++] = (void *)ip;
    return _URC_NO_REASON;
}

static inline int backtrace(void **buffer, int size)
{
    if (!buffer || size <= 0) {
        return 0;
    }
    qjs_musl_bt_state st = {buffer, 0, size};
    _Unwind_Backtrace(qjs_musl_bt_step, &st);
    return st.count;
}

#endif /* QJS_TEST_MUSL_EXECINFO_H */
