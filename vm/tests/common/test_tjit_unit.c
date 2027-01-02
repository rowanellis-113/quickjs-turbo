/* Engine-level whitebox & semantic unit test suite for QuickJS-Turbo Baseline JIT (TJIT).
 * Covers:
 *  U1. Tier-1 -> Tier-2 upgrade, CallIC 1..4-way -> megamorphic, under/over-arg & receiver boxing.
 *  U2. Property IC & Mega-cache transitions, prototype mutation epoch eviction, dictionary delete.
 *  U3. Dual-Gear int32/float64 arithmetic, mid-loop int32 overflow deopt, -0, TypedArray/DataView LICM.
 *  U4. Bailout stack reconstruction (GOSUB finally + CATCH + scalarized FAST_ARR_ITER materialization).
 *  U5. Acyclic 1..4-way inliner, dual-field return SRO destructuring, mid-inline exception stack & TDZ.
 *  U6. Coroutines (Generator, Async, AsyncGenerator, for-await-of) resume table & .return()/.throw().
 *  U7. Fast JSON.parse / JSON.stringify & RegExp native execution parity with prototype trap fallback.
 *  U8. QJS_JIT_PERF_MAP_PATH native symbol map emission verification.
 */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <process.h>
#include <windows.h>
static inline int tjit_test_setenv(const char *k, const char *v, int ov)
{
    (void)ov;
    return _putenv_s(k, v ? v : "");
}
static inline int tjit_test_unsetenv(const char *k)
{
    return _putenv_s(k, "");
}
#define setenv(k, v, o) tjit_test_setenv((k), (v), (o))
#define unsetenv(k) tjit_test_unsetenv(k)
#define getpid() _getpid()
#define unlink(p) _unlink(p)
static inline const char *tjit_test_tmp_dir(void)
{
    const char *t = getenv("TEMP");
    if (!t || !t[0])
        t = getenv("TMP");
    return (t && t[0]) ? t : ".";
}
typedef struct TJitWinThreadArg {
    void *(*fn)(void *);
    void *arg;
} TJitWinThreadArg;
static DWORD WINAPI tjit_win_thread_tramp(LPVOID param)
{
    TJitWinThreadArg *ta = (TJitWinThreadArg *)param;
    void *(*fn)(void *) = ta->fn;
    void *arg = ta->arg;
    free(ta);
    (void)fn(arg);
    return 0;
}
typedef HANDLE pthread_t;
static inline int pthread_create(pthread_t *th, const void *attr, void *(*fn)(void *), void *arg)
{
    (void)attr;
    TJitWinThreadArg *ta = (TJitWinThreadArg *)malloc(sizeof(*ta));
    if (!ta)
        return -1;
    ta->fn = fn;
    ta->arg = arg;
    HANDLE h = CreateThread(NULL, 0, tjit_win_thread_tramp, ta, 0, NULL);
    if (!h) {
        free(ta);
        return -1;
    }
    *th = h;
    return 0;
}
static inline int pthread_join(pthread_t th, void **ret)
{
    (void)ret;
    if (WaitForSingleObject(th, INFINITE) != WAIT_OBJECT_0)
        return -1;
    CloseHandle(th);
    return 0;
}
#else
#include <pthread.h>
#include <unistd.h>
static inline const char *tjit_test_tmp_dir(void)
{
    return "/tmp";
}
#endif

#include "quickjs-turbo.h"
#include "quickjs.h"

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                        \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int eval_i32_once(const char *label, const char *src, int force_interp, int32_t *out_val)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    char saved_jit[16] = {0};
    int had_prev = (prev_jit != NULL);
    if (had_prev)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (force_interp)
        setenv("QJS_BASELINE_JIT", "0", 1);

    JSRuntime *rt = JS_NewRuntime();
    if (force_interp) {
        if (had_prev)
            setenv("QJS_BASELINE_JIT", saved_jit, 1);
        else
            unsetenv("QJS_BASELINE_JIT");
    }

    JSContext *ctx;
    JSValue val;
    JSMemoryUsage mu;

    CHECK(rt != NULL, label);
    ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, label);

    val = JS_Eval(ctx, src, strlen(src), label, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "[%s] (interp=%d) JS exception: %s\n", label, force_interp,
                s ? s : "<exc>");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    if (JS_ToInt32(ctx, out_val, val) != 0) {
        fprintf(stderr, "[%s] (interp=%d) non-int32 result\n", label, force_interp);
        JS_FreeValue(ctx, val);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    JS_FreeValue(ctx, val);

    for (;;) {
        JSContext *ctx1 = NULL;
        int jrc = JS_ExecutePendingJob(rt, &ctx1);
        if (jrc == 0)
            break;
        CHECK(jrc > 0, "pending job threw exception");
    }

    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &mu);
    /* v0.17.0-turbo.10 hard-unwind keeps 2 resident sentinel Error JSObjects on JSRuntime
     * (oom_interrupt_error & oom_module_interrupt_error) until JS_FreeRuntime(rt). */
    CHECK(mu.obj_count == 2,
          "zero leaked JSObjects after context teardown (2 hard-unwind resident sentinels)");
    JS_FreeRuntime(rt);
    return 0;
}

static int run_js_expect_i32(const char *label, const char *src, int32_t expected_hint)
{
    int32_t ref = 0, got = 0;
    (void)expected_hint;
    if (eval_i32_once(label, src, 1, &ref) != 0)
        return 1;
    if (eval_i32_once(label, src, 0, &got) != 0)
        return 1;
    if (got != ref) {
        fprintf(stderr, "[%s] JIT mismatch vs interpreter: ref=%" PRId32 " got=%" PRId32 "\n",
                label, ref, got);
        return 1;
    }
    return 0;
}

#include "test_tjit_unit_part1.inc"
#include "test_tjit_unit_part2.inc"
#include "test_tjit_unit_part3.inc"
#include "test_tjit_unit_part4.inc"

static int tjit_unit_filter_matches(int argc, char **argv, const char *tag, const char *fn)
{
    if (argc <= 1)
        return 1;
    for (int i = 1; i < argc; i++) {
        const char *pat = argv[i];
        if (strcmp(pat, tag) == 0 || strstr(fn, pat) != NULL)
            return 1;
        /* Case-insensitive match on short tag (e.g. u92 == U92) */
        const char *a = pat, *b = tag;
        while (*a && *b) {
            char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
            char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
            if (ca != cb)
                break;
            a++;
            b++;
        }
        if (*a == '\0' && *b == '\0')
            return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    static const struct {
        const char *tag;
        const char *name;
        int (*fn)(void);
        const char *pass_msg;
    } kTests[] = {
        {"U1", "test_u1_tier_up_and_call_ic", test_u1_tier_up_and_call_ic, NULL},
        {"U2", "test_u2_pic_and_epoch_eviction", test_u2_pic_and_epoch_eviction, NULL},
        {"U3", "test_u3_dual_gear_overflow_and_ta_licm", test_u3_dual_gear_overflow_and_ta_licm,
         NULL},
        {"U4", "test_u4_bailout_gosub_catch_fast_iter", test_u4_bailout_gosub_catch_fast_iter,
         NULL},
        {"U5", "test_u5_inliner_sro_and_stacktrace", test_u5_inliner_sro_and_stacktrace, NULL},
        {"U6", "test_u6_coroutines_and_map_iter", test_u6_coroutines_and_map_iter, NULL},
        {"U7", "test_u7_json_and_regexp_parity", test_u7_json_and_regexp_parity, NULL},
        {"U8", "test_u8_perf_map_emission", test_u8_perf_map_emission, NULL},
        {"U10", "test_u10_nibble8_rjit_parity", test_u10_nibble8_rjit_parity, NULL},
        {"U11", "test_u11_simd_greedy_quant_rjit_parity", test_u11_simd_greedy_quant_rjit_parity,
         NULL},
        {"U12", "test_u12_bounded_simd_quant_rjit_parity", test_u12_bounded_simd_quant_rjit_parity,
         NULL},
        {"U13", "test_u13_lazy_simd_quant_rjit_parity", test_u13_lazy_simd_quant_rjit_parity, NULL},
        {"U14", "test_u14_first_last_simd_anchor_rjit_parity",
         test_u14_first_last_simd_anchor_rjit_parity, NULL},
        {"U15", "test_u15_teddy_dual_nibble_simd_rjit_parity",
         test_u15_teddy_dual_nibble_simd_rjit_parity, NULL},
        {"U16", "test_u16_zero_backtrack_reg_direct_rjit_parity",
         test_u16_zero_backtrack_reg_direct_rjit_parity, NULL},
        {"U19", "test_u19_zero_bt_matchall_lazy_cursor_parity",
         test_u19_zero_bt_matchall_lazy_cursor_parity, NULL},
        {"U22", "test_u22_zero_bt_exec_and_match_nonglobal_shape_parity",
         test_u22_zero_bt_exec_and_match_nonglobal_shape_parity, NULL},
        {"U24", "test_u24_purge_property_ic_invalidation", test_u24_purge_property_ic_invalidation,
         NULL},
        {"U25", "test_u25_npm100_hotspots", test_u25_npm100_hotspots, NULL},
        {"U26", "test_u26_poly_call_ic_and_light_call", test_u26_poly_call_ic_and_light_call, NULL},
        {"U27", "test_u27_cfunc_multi_direct_fastpaths", test_u27_cfunc_multi_direct_fastpaths,
         NULL},
        {"U28", "test_u28_fast_free_and_object_pools", test_u28_fast_free_and_object_pools, NULL},
        {"U29", "test_u29_chained_hof_and_return_sro", test_u29_chained_hof_and_return_sro, NULL},
        {"U30", "test_u30_p1_p4_gc_call_array_regexp_fastpaths",
         test_u30_p1_p4_gc_call_array_regexp_fastpaths, NULL},
        {"U31", "test_u31_c1_c4_call_dispatch_and_lazy_vrefs_fastpaths",
         test_u31_c1_c4_call_dispatch_and_lazy_vrefs_fastpaths, NULL},
        {"U32", "test_u32_fast_teardown_nested_obj_array_closure_and_pools",
         test_u32_fast_teardown_nested_obj_array_closure_and_pools, NULL},
        {"U33", "test_u33_zero_stub_direct_jump_and_folded_frames",
         test_u33_zero_stub_direct_jump_and_folded_frames, NULL},
        {"U34", "test_u34_hotness_gated_bucketed_folded_frames",
         test_u34_hotness_gated_bucketed_folded_frames, NULL},
        {"U35", "test_u35_inline_objpool_recycle_and_folded_escape_teardown",
         test_u35_inline_objpool_recycle_and_folded_escape_teardown, NULL},
        {"U36", "test_u36_poly_call_ic_dyncall_and_zero_c_lazy_sf",
         test_u36_poly_call_ic_dyncall_and_zero_c_lazy_sf, NULL},
        {"U37", "test_u37_mega_bric_put_el", test_u37_mega_bric_put_el, NULL},
        {"U38", "test_u38_folded_ret_call_leaf_recycle", test_u38_folded_ret_call_leaf_recycle,
         NULL},
        {"U40", "test_u40_v1_v4_tblink_str_arena_recycle_and_fast_fclosure",
         test_u40_v1_v4_tblink_str_arena_recycle_and_fast_fclosure, NULL},
        {"U42", "test_u42_x1_x4_epilogue_leaf_recycle_slice_strkey_hetero_pic",
         test_u42_x1_x4_epilogue_leaf_recycle_slice_strkey_hetero_pic, NULL},
        {"U43", "test_u43_y1_y4_nested_recycle_minor_gc_leaf_sf_4way_call_ic",
         test_u43_y1_y4_nested_recycle_minor_gc_leaf_sf_4way_call_ic, NULL},
        {"U44", "test_u44_z1_z4_recycle_gc_call_prop_parity",
         test_u44_z1_z4_recycle_gc_call_prop_parity, NULL},
        {"U45", "test_u45_aa1_aa4_arena_medblk_recycle_and_pools",
         test_u45_aa1_aa4_arena_medblk_recycle_and_pools, NULL},
        {"U46", "test_u46_ab1_ab4_universal_pools_leaf_gc_and_direct_call_lanes",
         test_u46_ab1_ab4_universal_pools_leaf_gc_and_direct_call_lanes, NULL},
        {"U47", "test_u47_ac1_ac4_gc_recycle_sym_cmp_br", test_u47_ac1_ac4_gc_recycle_sym_cmp_br,
         NULL},
        {"U48", "test_u48_ad1_ad4_recycle_gc_objlit_strkey_dcs",
         test_u48_ad1_ad4_recycle_gc_objlit_strkey_dcs, NULL},
        {"U49", "test_u49_ae1_ae4_recycle_gc_hof_dcs", test_u49_ae1_ae4_recycle_gc_hof_dcs, NULL},
        {"U50", "test_u50_af1_af4_gc_recycle_re_exec_fclosure",
         test_u50_af1_af4_gc_recycle_re_exec_fclosure, NULL},
        {"U54", "test_u54_aj1_aj4_rc2_weakmap_mitt_coro_slugify",
         test_u54_aj1_aj4_rc2_weakmap_mitt_coro_slugify, NULL},
        {"U60", "test_u60_v018_turbo3_qbc_v2_wave_g15_and_pic_parity",
         test_u60_v018_turbo3_qbc_v2_wave_g15_and_pic_parity,
         "U60 v0.18.0-turbo.3 QBCv2 + WaveG1.5 + PIC parity: PASS\n"},
        {"U61", "test_u61_v018_array_proto_homo_mega_and_push_pop_parity",
         test_u61_v018_array_proto_homo_mega_and_push_pop_parity,
         "U61 v0.18.0-turbo.3 ArrayProto + HomoMega + PushPop parity: PASS\n"},
        {"U62", "test_u62_lean_c1_c8_fallback_parity", test_u62_lean_c1_c8_fallback_parity,
         "U62 C1-C8 lean subtraction parity: PASS\n"},
        {"U63", "test_u63_proto_holder_pic_and_dict_int_parity",
         test_u63_proto_holder_pic_and_dict_int_parity,
         "U63 3-way proto-holder PIC + dict-int parity: PASS\n"},
        {"U64", "test_u64_r1_r3_regexp_4way_replace_split_parity",
         test_u64_r1_r3_regexp_4way_replace_split_parity,
         "U64 R1-R3 4-wayBcCache + RJIT replace/split parity: PASS\n"},
        {"U65", "test_u65_g1_g2_ctor_full_shape_and_ext_const_parity",
         test_u65_g1_g2_ctor_full_shape_and_ext_const_parity,
         "U65 G1a+G1b+G2a ctor full shape + ext const parity: PASS\n"},
        {"U65B", "test_u65b_nonreentrant_external_array_buffer_jit_parity",
         test_u65b_nonreentrant_external_array_buffer_jit_parity,
         "U65b non-reentrant external ArrayBuffer & pin/revoke parity: PASS\n"},
        {"U66", "test_u66_typed_array_own_prop_and_proto_mega_parity",
         test_u66_typed_array_own_prop_and_proto_mega_parity,
         "U66 TypedArray own-prop & mega proto parity: PASS\n"},
        {"U67", "test_u67_sparse_dict_int_tail_inline_f64_loop_parity",
         test_u67_sparse_dict_int_tail_inline_f64_loop_parity,
         "U67 sparse dict-int + tail/get_var inline + f64 insert3 parity: PASS\n"},
        {"U68", "test_u68_wave4_poly_inline_fwd_tail_f64_bitops_pure_i32_arr",
         test_u68_wave4_poly_inline_fwd_tail_f64_bitops_pure_i32_arr,
         "U68 poly get_field + fwd tail_call + f64 bitops + pure_i32_arr parity: PASS\n"},
        {"U69", "test_u69_stripped_bytecode_captured_arg_and_tdz",
         test_u69_stripped_bytecode_captured_arg_and_tdz,
         "U69 stripped-bytecode captured arg/class/TDZ parity: PASS\n"},
        {"U70", "test_u70_fast_fmod_and_date_ieee754_parity",
         test_u70_fast_fmod_and_date_ieee754_parity,
         "U70 fast fmod & Date IEEE-754 bit-exact parity: PASS\n"},
        {"U71", "test_u71_zod_hono_array_objlit_in_closeloc_parity",
         test_u71_zod_hono_array_objlit_in_closeloc_parity,
         "U71 array_from_small + pre-sized {} + in_fast_stub + close_loc parity: PASS\n"},
        {"U72", "test_u72_pic_get_field_xmm_reload_parity",
         test_u72_pic_get_field_xmm_reload_parity,
         "U72 OP_get_field PIC/mega XMM8..XMM11 reload parity: PASS\n"},
        {"U73", "test_u73_rjit_cross_thread_runtime_migration",
         test_u73_rjit_cross_thread_runtime_migration,
         "U73 RJIT cross-thread JSRuntime migration TLS safety: PASS\n"},
        {"U74", "test_u74_audit_pr64_correctness_and_qw_parity",
         test_u74_audit_pr64_correctness_and_qw_parity,
         "U74 PR#64 audit Gate-A/B & QW#1/#2/#4 parity + A-09.2 gate: PASS\n"},
        {"U75", "test_u75_elide_rest_bailout_and_loop_parity",
         test_u75_elide_rest_bailout_and_loop_parity,
         "U75 elide_rest bailout & loop custom-iterator parity: PASS\n"},
        {"U76", "test_u76_waves_i_to_p_coro_args_promise_symbol_setter_hof_gc_parity",
         test_u76_waves_i_to_p_coro_args_promise_symbol_setter_hof_gc_parity,
         "U76 Waves I-P coro/args/promise/symbol/setter/SubArray-HOF/GC parity: PASS\n"},
        {"U77", "test_u77_audit_4cd2fb5f_regressions", test_u77_audit_4cd2fb5f_regressions,
         "U77 PR#64 4cd2fb5f audit Bugs 1-8 & Align-4 regressions: PASS\n"},
        {"U78", "test_u78_macos_x86_audit_b9fd2aa0_parity",
         test_u78_macos_x86_audit_b9fd2aa0_parity,
         "U78 PR#64 b9fd2aa0 audit P0-1 & P1-1..P1-6 parity: PASS\n"},
        {"U79", "test_u79_math_sqrt_json_decline_and_abi_canary",
         test_u79_math_sqrt_json_decline_and_abi_canary,
         "U79 Math.sqrt edges + JSON decline recovery + C-ABI canary: PASS\n"},
        {"U80", "test_u80_mid_alloc_gc_cache_reentrancy", test_u80_mid_alloc_gc_cache_reentrancy,
         "U80 mid-alloc GC substr_cache/sk_cache re-entrancy & 0-leak: PASS\n"},
        {"U81", "test_u81_f64_int_tag_invariant_and_typedarray_parity",
         test_u81_f64_int_tag_invariant_and_typedarray_parity,
         "U81 F64/INT tag invariant, OSR canonicalization & 9-TypedArray parity: PASS\n"},
        {"U82", "test_u82_typedarray_len_put_and_closure_cmp_parity",
         test_u82_typedarray_len_put_and_closure_cmp_parity,
         "U82 9-TypedArray .length/put/get, closure-cmp NaN & F64 stencil parity: PASS\n"},
        {"U83", "test_u83_set_class_proto_ta_len_and_audit_parity",
         test_u83_set_class_proto_ta_len_and_audit_parity,
         "U83 JS_SetClassProto TA.len + no-loop args + NEON Latin1 + IMM mul parity: PASS\n"},
        {"U84", "test_u84_elide_args_rest_in_and_large_t2_parity",
         test_u84_elide_args_rest_in_and_large_t2_parity,
         "U84 elide_args/elide_rest + OP_in fast stub + >4KB T2 parity: PASS\n"},
        {"test_inlined_zero_slot_throw_catch_args", "test_inlined_zero_slot_throw_catch_args",
         test_inlined_zero_slot_throw_catch_args, NULL},
        {"U85", "test_u85_short_recursion_and_interrupt", test_u85_short_recursion_and_interrupt,
         NULL},
        {"U86", "test_u86_audit_aab26937_regressions", test_u86_audit_aab26937_regressions, NULL},
        {"U87", "test_u87_dual_arch_audit_parity", test_u87_dual_arch_audit_parity, NULL},
        {"U88", "test_u88_mega_1hop_proto_invalidation", test_u88_mega_1hop_proto_invalidation,
         NULL},
        {"U89", "test_u89_tjit_hotloop_opt_parity", test_u89_tjit_hotloop_opt_parity, NULL},
        {"U90", "test_u90_template_cfunc_forin_concat_parity",
         test_u90_template_cfunc_forin_concat_parity, NULL},
        {"U91", "test_u91_audit_80ea32a9_gate_ab_parity", test_u91_audit_80ea32a9_gate_ab_parity,
         NULL},
        {"U92", "test_u92_elide_mapped_args_and_fncall_peeling",
         test_u92_elide_mapped_args_and_fncall_peeling, NULL},
        {"U93", "test_u93_elide_args_loop_proto_and_call_parity",
         test_u93_elide_args_loop_proto_and_call_parity, NULL},
        {"U94", "test_u94_folded_frame_tco_and_mixed_entry_parity",
         test_u94_folded_frame_tco_and_mixed_entry_parity, NULL},
    };
    size_t ran = 0;
    for (size_t i = 0; i < sizeof(kTests) / sizeof(kTests[0]); i++) {
        if (!tjit_unit_filter_matches(argc, argv, kTests[i].tag, kTests[i].name))
            continue;
        if (kTests[i].fn() != 0)
            return 1;
        if (kTests[i].pass_msg)
            printf("%s", kTests[i].pass_msg);
        ran++;
    }
    if (ran == 0) {
        fprintf(stderr, "TJIT_UNIT_NO_MATCH for filter: %s\n", argc > 1 ? argv[1] : "");
        return 1;
    }
    printf("TJIT_UNIT_PASS\n");
    return 0;
}
