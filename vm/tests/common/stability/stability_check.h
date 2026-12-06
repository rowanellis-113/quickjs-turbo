/* Always-on assertion macro for Release (-DNDEBUG) and Debug stability tests. MIT. */
#ifndef QJS_STABILITY_CHECK_H
#define QJS_STABILITY_CHECK_H

#include <stdio.h>
#include <stdlib.h>

#define STAB_CHECK(cond)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "STAB_CHECK_FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

#endif
