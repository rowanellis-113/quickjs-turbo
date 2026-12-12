/* Host binary that dlopen()s the shared consumer plugin and verifies host TLS integrity. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

/* 32 KiB host TLS canary detects any accidental local-exec TLS relocation in the plugin .so. */
_Thread_local uint64_t qjs_consumer_host_tls_canary[4096];

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *plugin_path = argv[1];
    volatile uint64_t *canary = qjs_consumer_host_tls_canary;
    for (size_t i = 0; i < 4096; i++) {
        canary[i] = 0xCAFEBABE00000000ULL ^ (uint64_t)i;
    }

    void *handle = dlopen(plugin_path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        fprintf(stderr, "dlopen(%s) failed: %s\n", plugin_path, dlerror());
        return 1;
    }
    int (*run_fn)(void) = NULL;
    *(void **)(&run_fn) = dlsym(handle, "qjs_consumer_shared_run");
    if (!run_fn) {
        fprintf(stderr, "dlsym(qjs_consumer_shared_run) failed: %s\n", dlerror());
        dlclose(handle);
        return 2;
    }

    int result = run_fn();
    int close_rc = dlclose(handle);
    assert(close_rc == 0);

    size_t corrupted = 0;
    for (size_t i = 0; i < 4096; i++) {
        if (canary[i] != (0xCAFEBABE00000000ULL ^ (uint64_t)i)) {
            corrupted++;
        }
    }
    if (corrupted != 0) {
        fprintf(stderr, "HOST_TLS_CANARY_CORRUPTED: %zu slots overwritten by shared plugin\n",
                corrupted);
        return 3;
    }
    /* Expected per run():
     *   sum_{i=0..299} (2*i + 3 + 16 + 97 + digits(i) + 1)
     *   = 2*(299*300/2) + 300*117 + (10*1 + 90*2 + 200*3)
     *   = 89700 + 35100 + 790 = 125590; 10 runs = 1255900. */
    if (result != 1255900) {
        fprintf(stderr, "SHARED_PLUGIN_RESULT_MISMATCH: expected 1255900, got %d\n", result);
        return 4;
    }
    puts("INSTALLED_SHARED_DLOPEN_PASS: PIC .so dlopen() + 32KiB host TLS canary intact");
    return 0;
}
