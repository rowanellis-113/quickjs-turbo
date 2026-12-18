# Two-digit string reuse with a custom allocator

On Linux x86-64, `JS_NewRuntime2` with fast value pools enabled reused the string for both conversions in all 9,000 pairs. The runtime retained 9,064 extra bytes until `JS_PurgePropertyIC` returned it to the starting value. With the default custom allocator policy or a 32 MiB limit, the runtime retained no additional bytes in this test.

Each pair converts the same integer twice and holds both strings live during the pointer comparison. One warm-up sweep and 100 measured sweeps each visit 10 through 99. The byte counts are changes in `JS_ComputeMemoryUsage().malloc_size` relative to a fresh context after configuration. They measure runtime accounting. They do not measure process RSS or application speed.

| Engine and policy | Identical pairs out of 9,000 | Extra bytes before purge | Extra bytes after purge |
| --- | ---: | ---: | ---: |
| QuickJS-NG 0.18.0 | 0 | 0 | n/a |
| turbo.3 default | 0 | 0 | 0 |
| turbo.4 default | 0 | 0 | 0 |
| turbo.4 opt-in | 9,000 | 9,064 | 0 |
| turbo.4 opt-in with 32 MiB limit | 0 | 0 | 0 |

## Reproduction

The run used clean Git archives of QuickJS-NG `d7215b0ad3`, turbo.3 `30851965` and the turbo.4 engine commit `a68b6f43`. The host ran Ubuntu 24.04 under WSL2 on an AMD Ryzen 3 3300X with GCC 13.3.0, glibc 2.39, CMake 3.28.3 and normal ASLR. Each process ran on CPU 2. The custom callbacks delegate to glibc.

Save this file's C block as `pools.c` in a fresh directory. From the repository root, set `out` to that directory's absolute path and run the shell block below.

```c
#include "quickjs.h"
#ifdef TURBO
#include "quickjs-turbo.h"
#endif
#include <assert.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>

static size_t calls, hits;
static void *alloc(void *o, size_t n) { calls++; return malloc(n); }
static void *zero(void *o, size_t n, size_t s) { calls++; return calloc(n, s); }
static void *resize(void *o, void *p, size_t n) { calls++; return realloc(p, n); }
static void drop(void *o, void *p) { free(p); }
static size_t usable(const void *p) { return malloc_usable_size((void *)p); }

static long long bytes(JSRuntime *rt)
{
    JSMemoryUsage usage = {0};
    JS_ComputeMemoryUsage(rt, &usage);
    return usage.malloc_size;
}

static size_t sweep(JSContext *ctx, int rounds)
{
    calls = 0;
    for (int k = 0; k < rounds; k++) {
        for (int n = 10; n <= 99; n++) {
            JSValue s = JS_ToString(ctx, JS_NewInt32(ctx, n));
            assert(JS_IsString(s));
            JSValue t = JS_ToString(ctx, JS_NewInt32(ctx, n));
            assert(JS_IsString(t));
            hits += JS_VALUE_GET_PTR(s) == JS_VALUE_GET_PTR(t);
            JS_FreeValue(ctx, t);
            JS_FreeValue(ctx, s);
        }
    }
    return calls;
}

int main(int argc, char **argv)
{
    const JSMallocFunctions mf = {zero, alloc, drop, resize, usable};
    JSRuntime *rt = JS_NewRuntime2(&mf, NULL);
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
#ifdef QJS_TURBO_OPT_FAST_POOLS_ON
    if (argc > 1) {
        QJSTurboOptions opts;
        QJS_TurboOptionsInit(&opts);
        opts.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    }
#endif
    if (argc > 2)
        JS_SetMemoryLimit(rt, 32u * 1024u * 1024u);
    long long base = bytes(rt);
    size_t first = sweep(ctx, 1);
    hits = 0;
    size_t warm = sweep(ctx, 100);
    long long retained = bytes(rt) - base;
#ifdef TURBO
    JS_PurgePropertyIC(rt);
#endif
    printf("%zu %zu %zu %lld %lld\n", first, warm, hits, retained, bytes(rt) - base);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}
```

```bash
set -euo pipefail
export CC=gcc-13 LC_ALL=C
unset QJS_ENABLE_CUSTOM_ALLOC_FAST_POOLS QJS_DISABLE_FAST_VALUE_POOLS
for rev in a68b6f43 30851965 d7215b0ad3; do
    mkdir -p "$out/$rev"
    git archive "$rev" | tar -xf - -C "$out/$rev"
done
cd "$out"
for mode in current previous ng; do
    case "$mode" in
        current) src=a68b6f43/vm;;
        previous) src=30851965/vm;;
        ng) src=d7215b0ad3;;
    esac
    opts=()
    if [ "$mode" != ng ]; then
        opts=(-DQJS_FRAME_BACKEND=LINUX_X86_64 -DQJS_FRAME_BUILD_TESTS=OFF)
    fi
    cmake -S "$src" -B "build-$mode" -G Ninja -DCMAKE_BUILD_TYPE=Release "${opts[@]}"
    cmake --build "build-$mode" -j1 --target qjs
done
gcc-13 -O2 -Id7215b0ad3 pools.c build-ng/libqjs.a -lm -ldl -pthread -o stock
for pair in previous:30851965 current:a68b6f43; do
    mode=${pair%:*}
    src=${pair#*:}
    gcc-13 -O2 -DTURBO -I"$src/vm" -I"$src" pools.c "build-$mode/libqjs.a" -lm -ldl -pthread -o "$mode"
done
sha256sum pools.c stock previous current
for run in stock previous current "current on" "current on cap" \
           "current on cap" "current on" current previous stock; do
    printf '%s ' "$run"
    taskset -c 2 ./$run
done
```

## Raw output

The five numbers on each row count allocator calls during warm-up, allocator calls during the measured sweeps, identical pairs, retained bytes and bytes remaining after purge. The callbacks count only requests that reach the allocator. An engine can serve requests from an existing arena. Stock QuickJS-NG has no Turbo purge API, so its final column repeats the unpurged measurement.

```text
9a345e81a976153b425ac71dd06d020788edc0c8448d35c642d00a42ffadaccd  pools.c
6ce9d6bdd281cf6b7efc72a0658d7f31a77a55218853cd861e37c2e4c2f48d81  stock
36e38938cab3c5faaa25daa3c9110d04dd1d036f5b5d2ef40a983123c09fda5a  previous
8069d5344f2a33a1987a740669084bf03cd39a809e2f5a9bed6e9e758caaba3b  current
stock 0 0 0 0 0
previous 0 0 0 0 0
current 0 0 0 0 0
current on 1 0 9000 9064 0
current on cap 0 0 0 0 0
current on cap 0 0 0 0 0
current on 1 0 9000 9064 0
current 0 0 0 0 0
previous 0 0 0 0 0
stock 0 0 0 0 0
```
