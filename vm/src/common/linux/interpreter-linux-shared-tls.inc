/* Compiler-managed ELF TLS. No Windows TLS index, GS offset, emutls allocator
 * or hand-chosen initial-exec assumption is part of this implementation.
 * The compiler selects a valid TLS model for the actual static/PIC build.
 * Targets providing QJS_UNIFIED_TLS_HEADER route through the unified TLS slot. */
#ifdef QJS_UNIFIED_TLS_HEADER
#include QJS_UNIFIED_TLS_HEADER
QJS_UNIFIED_TLS_ASSERT_SLOT(JSFrameSharedAnchor *, 1, SHARED_TOP, "unified TLS shared_top layout");
static SHARED_INLINE JSFrameSharedAnchor **js_frame_shared_slot(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(SHARED_TOP, JSFrameSharedAnchor *);
}
#else
static _Thread_local JSFrameSharedAnchor *js_frame_linux_shared_top;
static SHARED_INLINE JSFrameSharedAnchor **js_frame_shared_slot(void)
{
    return &js_frame_linux_shared_top;
}
#endif
