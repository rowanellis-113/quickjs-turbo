/* Compile-time probe verifying whether effective NDEBUG matches pregen debug_build ABI. */
#if QJS_PREGEN_EXPECT_DEBUG_BUILD
#ifdef NDEBUG
#error Pregen bundle expects debug_build=ON (NDEBUG undefined), but NDEBUG is defined
#endif
#else
#ifndef NDEBUG
#error Pregen bundle expects debug_build=OFF (NDEBUG defined), but NDEBUG is undefined
#endif
#endif

typedef int qjs_pregen_ndebug_probe;
