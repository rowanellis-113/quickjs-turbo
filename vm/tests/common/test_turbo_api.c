/* Comprehensive verification of QuickJS-Turbo explicit C API (P0/P1/P2):
 * - P0.1: Decoupled own_bytecode tail OFF with native Property IC ON (PIC-only)
 * - P0.2: Low-bit tagged warmup lazy IC allocation + JS_PurgePropertyIC(rt)
 * - P1.3: Explicit QJS_SetTurboDefaults / JS_SetRuntimeTurboOptions without getenv races
 * - P2.7: Structured read-only QJS_GetTurboInfo(rt, &info) diagnostics */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs-turbo.h"
#include "quickjs-turbo-debug.h"
#include "quickjs.h"
#include <assert.h>
#include <locale.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static JSValue eval_val(JSContext *ctx, const char *code, const char *filename)
{
    return JS_Eval(ctx, code, strlen(code), filename, JS_EVAL_TYPE_GLOBAL);
}

static int32_t eval_int32(JSContext *ctx, const char *code, const char *filename)
{
    JSValue val = eval_val(ctx, code, filename);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "eval_int32 EXCEPTION in %s: %s\n", filename, s ? s : "(null)");
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        assert(0);
    }
    int32_t out = 0;
    assert(JS_ToInt32(ctx, &out, val) == 0);
    JS_FreeValue(ctx, val);
    return out;
}

#if !defined(__wasi__)
static void test_set_env_var(const char *name, const char *value)
{
#if defined(_WIN32)
    assert(_putenv_s(name, value ? value : "") == 0);
#else
    assert((value ? setenv(name, value, 1) : unsetenv(name)) == 0);
#endif
}
#endif

#include "test_turbo_api_part1.inc"
#include "test_turbo_api_part2.inc"
#include "test_turbo_api_part3.inc"
#include "test_turbo_api_part4.inc"

int main(int argc, char **argv)
{
    const char *case_filter = NULL;
    int list_only = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list") == 0) {
            list_only = 1;
        } else if (strncmp(argv[i], "--case=", 7) == 0) {
            case_filter = argv[i] + 7;
        } else if (strcmp(argv[i], "--case") == 0 && i + 1 < argc) {
            case_filter = argv[++i];
        }
    }

#ifdef QJS_DEBUGGER
    assert(QJS_DebugIsSupported() == 1);
#else
    assert(QJS_DebugIsSupported() == 0);
#endif
    static const struct {
        const char *name;
        void (*fn)(void);
    } kCases[] = {
        {"process_info_and_defaults", test_process_info_and_defaults},
        {"pic_only_no_tail_mode", test_pic_only_no_tail_mode},
        {"warmup_and_purge", test_warmup_and_purge},
        {"per_runtime_isolation", test_per_runtime_isolation},
        {"date_value_api", test_date_value_api},
        {"array_buffer_alias_and_transfer", test_array_buffer_alias_and_transfer},
        {"array_buffer_memory_usage_and_oom", test_array_buffer_memory_usage_and_oom},
        {"hybrid_gc_root_free_immediate_finalization",
         test_hybrid_gc_root_free_immediate_finalization},
        {"wave_f1_fastpaths", test_wave_f1_fastpaths},
        {"wave_f2_literals_and_string_keys", test_wave_f2_literals_and_string_keys},
        {"wave_f3_private_getters_proxy_bound", test_wave_f3_private_getters_proxy_bound},
        {"wave_f4_json_concat_slice", test_wave_f4_json_concat_slice},
        {"wave_f4_json_dense_array_hit", test_wave_f4_json_dense_array_hit},
        {"wave_f4_pending_await", test_wave_f4_pending_await},
        {"wave_f5_uri_parseint_string_fastpaths", test_wave_f5_uri_parseint_string_fastpaths},
        {"wave_f6_keys_iter_ctor_tostring", test_wave_f6_keys_iter_ctor_tostring},
        {"wave_f7_date_json_template_reflect_bound_private",
         test_wave_f7_date_json_template_reflect_bound_private},
        {"wave_f8_strkey_and_builtins", test_wave_f8_strkey_and_builtins},
        {"wave_f9_ctor_forof_and_primitives", test_wave_f9_ctor_forof_and_primitives},
        {"wave_f10_primitive_get_field2", test_wave_f10_primitive_get_field2},
        {"wave_f11_asm_host_leaves", test_wave_f11_asm_host_leaves},
        {"wave_f7_f11_audit_regressions", test_wave_f7_f11_audit_regressions},
        {"hard_unwind_oom_and_diagnostics", test_hard_unwind_oom_and_diagnostics},
        {"hard_unwind_module_evaluation", test_hard_unwind_module_evaluation},
        {"audit_regressions", test_audit_regressions},
        {"length_cache_and_plain_indexed_get", test_length_cache_and_plain_indexed_get},
        {"ic_binding_list_and_proto_eviction", test_ic_binding_list_and_proto_eviction},
        {"borrowed_field_null_and_branch_fusion", test_borrowed_field_null_and_branch_fusion},
        {"array_find_interrupt_and_root_straightline",
         test_array_find_interrupt_and_root_straightline},
        {"purge_reclaims_rt_fast_cache_slots", test_purge_reclaims_rt_fast_cache_slots},
        {"lazy_bytecode_roundtrip_and_execution", test_lazy_bytecode_roundtrip_and_execution},
        {"pr41_audit_regressions", test_pr41_audit_regressions},
        {"lazy_globals", test_lazy_globals},
        {"lazy_modules", test_lazy_modules},
        {"capsid_density_absorption", test_capsid_density_absorption},
        {"lazy_bytecode_bounded_atom_prealloc", test_lazy_bytecode_bounded_atom_prealloc},
        {"lazy_bytecode_multi_entry_and_error_stack",
         test_lazy_bytecode_multi_entry_and_error_stack},
        {"pr45_audit_regressions", test_pr45_audit_regressions},
        {"pr46_deep_audit_regressions", test_pr46_deep_audit_regressions},
        {"custom_alloc_fast_value_pools", test_custom_alloc_fast_value_pools},
        {"audit_2026_12_17_regressions", test_audit_2026_12_17_regressions},
        {"nonreentrant_external_array_buffer", test_nonreentrant_external_array_buffer},
        {"audit_2026_12_22_regressions", test_audit_2026_12_22_regressions},
        {"jit_toggle_api", test_jit_toggle_api},
    };
    const size_t case_count = sizeof(kCases) / sizeof(kCases[0]);
    if (list_only) {
        for (size_t i = 0; i < case_count; i++)
            puts(kCases[i].name);
        return 0;
    }
    size_t ran = 0;
    for (size_t i = 0; i < case_count; i++) {
        if (!case_filter || strstr(kCases[i].name, case_filter) != NULL) {
            kCases[i].fn();
            ran++;
        }
    }
    if (ran == 0) {
        fprintf(stderr, "No test_turbo_api case matched filter '%s'\n", case_filter);
        return 1;
    }
    puts("TURBO_API_PASS");
    return 0;
}
