/* Emit ELF64 .note.gnu.property declaring AArch64 BTI and/or PAC support so
 * -Wl,-z,force-bti links cleanly without dropping hardware branch protection. */
#if defined(__ELF__) &&                                                                            \
    ((defined(__ARM_FEATURE_BTI_DEFAULT) && __ARM_FEATURE_BTI_DEFAULT) ||                          \
     (defined(__ARM_FEATURE_PAC_DEFAULT) && __ARM_FEATURE_PAC_DEFAULT))
.pushsection .note.gnu.property,"a",%note
.p2align 3
.long 4
.long 16
.long 5
.asciz "GNU"
.long 0xc0000000
.long 4
#if (defined(__ARM_FEATURE_BTI_DEFAULT) && __ARM_FEATURE_BTI_DEFAULT) &&                           \
    (defined(__ARM_FEATURE_PAC_DEFAULT) && __ARM_FEATURE_PAC_DEFAULT)
.long 3
#elif defined(__ARM_FEATURE_BTI_DEFAULT) && __ARM_FEATURE_BTI_DEFAULT
.long 1
#else
.long 2
#endif
.long 0
.popsection
#endif
