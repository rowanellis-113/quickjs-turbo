#include <float.h>

/* Keep the native string layout, IEEE binary64 arithmetic, and optimized code generation. */
#ifndef NDEBUG
#error MACOS_ARM64 requires NDEBUG (24-byte JSString ABI)
#endif
#ifndef __OPTIMIZE__
#error MACOS_ARM64 requires optimized code generation
#endif
#if defined(__arm64e__) || defined(__PTRAUTH_INTRINSICS__) || defined(__ptrauth_abi_version__) ||  \
    defined(__ARM_FEATURE_BTI_DEFAULT) || defined(__ARM_FEATURE_PAC_DEFAULT)
#error MACOS_ARM64 does not qualify arm64e, pointer authentication (PAC), or BTI
#endif
#if defined(__has_feature)
#if __has_feature(ptrauth_calls) || __has_feature(ptrauth_returns) ||                              \
    __has_feature(ptrauth_intrinsics)
#error MACOS_ARM64 does not qualify Apple pointer authentication (arm64e)
#endif
#endif
#if defined(__FAST_MATH__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__ > 0)
#error MACOS_ARM64 requires IEEE double arithmetic without fast-math
#endif
_Static_assert(sizeof(double) == 8 && FLT_RADIX == 2 && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024,
               "MACOS_ARM64 requires IEEE binary64");

typedef int qjs_macos_arm64_abi_probe;
