/* QuickJS-Turbo API Tests: Part 3 */
typedef struct TestMemModule {
    const char *name;
    const char *src;
} TestMemModule;

static int g_hu_host_b_hits = 0;

static JSValue hu_host_hit_cb(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    g_hu_host_b_hits++;
    return JS_UNDEFINED;
}

static int hu_tight_quota_interrupt_handler(JSContext *ctx, void *opaque)
{
    int tight = opaque ? *(int *)opaque : 0;
    if (!g_hu_interrupt_fire)
        return 0;
    if (tight == 1) {
        JSRuntime *rt = JS_GetRuntime(ctx);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        JS_SetMemoryLimit(rt, (size_t)mu.malloc_size);
    } else if (tight == 2) {
        JSRuntime *rt = JS_GetRuntime(ctx);
        JS_SetMemoryLimit(rt, 1);
    }
    g_hu_interrupt_fire = 0;
    return 1;
}

static JSModuleDef *hu_mem_module_loader(JSContext *ctx, const char *module_name, void *opaque)
{
    const TestMemModule *mods = (const TestMemModule *)opaque;
    for (int i = 0; mods[i].name != NULL; i++) {
        if (strcmp(mods[i].name, module_name) == 0) {
            JSValue func_val = JS_Eval(ctx, mods[i].src, strlen(mods[i].src), module_name,
                                       JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            if (JS_IsException(func_val))
                return NULL;
            JSModuleDef *m = (JSModuleDef *)JS_VALUE_GET_PTR(func_val);
            JS_FreeValue(ctx, func_val);
            return m;
        }
    }
    JS_ThrowReferenceError(ctx, "module not found: %s", module_name);
    return NULL;
}

static JSPromiseStateEnum hu_load_module_and_drain(JSRuntime *rt, JSContext *ctx, const char *name,
                                                   int *out_job_rc, JSContext **out_jctx)
{
    JSValue p = JS_LoadModule(ctx, "<host>", name, JS_UNDEFINED);
    if (JS_IsException(p)) {
        if (out_job_rc)
            *out_job_rc = 0;
        if (out_jctx)
            *out_jctx = ctx;
        return (JSPromiseStateEnum)-1;
    }
    JSContext *jctx = NULL;
    int jrc = 0;
    while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
    if (out_job_rc)
        *out_job_rc = jrc;
    if (out_jctx)
        *out_jctx = jctx;
    JSPromiseStateEnum st = JS_PromiseState(ctx, p);
    JS_FreeValue(ctx, p);
    return st;
}

static void test_hard_unwind_module_evaluation(void)
{
    /* P1-01 matrix: 5 independent runtimes covering normal, normal throw 7,
     * sync hard unwind, pre-await TLA hard unwind, and post-await TLA hard unwind. */
    struct {
        const char *base_src;
        int arm_sync_interrupt;
        int arm_job_interrupt;
        int expect_first_exc;
        int expect_first_job_neg1;
        JSPromiseStateEnum expect_first_state;
        JSPromiseStateEnum expect_reload_state;
        JSPromiseStateEnum expect_dep_state;
        int expect_base_done;
        int expect_dep_ran;
    } cases[5] = {
        /* 0. Normal completion */
        {"globalThis.__mDone = 1; export const v = 42;\n", 0, 0, 0, 0, JS_PROMISE_FULFILLED,
         JS_PROMISE_FULFILLED, JS_PROMISE_FULFILLED, 1, 1},
        /* 1. Normal exception throw 7 */
        {"throw 7; globalThis.__mDone = 1; export const v = 42;\n", 0, 0, 0, 0, JS_PROMISE_REJECTED,
         JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
        /* 2. Sync hard unwind, consumed by host -> deterministic failure cached */
        {"for (let i = 0; i < 1e9; i++) {} globalThis.__mDone = 1; export const v = 42;\n", 1, 0, 1,
         0, (JSPromiseStateEnum)-1, JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
        /* 3. TLA hard unwind BEFORE first await, consumed by host -> deterministic failure */
        {"for (let i = 0; i < 1e9; i++) {} await Promise.resolve(1); globalThis.__mDone = 1; export const v = 42;\n",
         1, 0, 1, 0, (JSPromiseStateEnum)-1, JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
        /* 4. TLA hard unwind AFTER first await, consumed by host -> deterministic failure */
        {"await Promise.resolve(1); for (let i = 0; i < 1e9; i++) {} globalThis.__mDone = 1; export const v = 42;\n",
         0, 1, 0, 1, JS_PROMISE_PENDING, JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
    };

    for (int ci = 0; ci < 5; ci++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        int countdown = 0;
        TestMemModule mods[] = {
            {"base.js", cases[ci].base_src},
            {"dep.js", "import 'base.js'; globalThis.__mDepRan = 1;\n"},
            {"indep.js", "globalThis.__mIndepRan = 1;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
        const char *init_js =
            "globalThis.__mDone = 0; globalThis.__mDepRan = 0; globalThis.__mIndepRan = 0;";
        JSValue init_v = JS_Eval(ctx, init_js, strlen(init_js), "init.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_v));
        JS_FreeValue(ctx, init_v);

        g_hu_interrupt_fire = cases[ci].arm_sync_interrupt;
        countdown = 0;
        JSValue p1 = JS_LoadModule(ctx, "<host>", "base.js", JS_UNDEFINED);
        g_hu_interrupt_fire = 0;
        if (cases[ci].expect_first_exc) {
            assert(JS_IsException(p1));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(jrc == 0);
        } else {
            assert(!JS_IsException(p1));
            g_hu_interrupt_fire = cases[ci].arm_job_interrupt;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;
            if (cases[ci].expect_first_job_neg1) {
                assert(jrc == -1);
                assert(jctx == ctx);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            } else {
                assert(jrc == 0);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
                assert(JS_PromiseState(ctx, p1) == cases[ci].expect_first_state);
            }
            JS_FreeValue(ctx, p1);
        }

        /* Reload original module in same Context */
        int jrc2 = 0;
        JSPromiseStateEnum st_reload = hu_load_module_and_drain(rt, ctx, "base.js", &jrc2, NULL);
        assert(jrc2 == 0);
        assert(st_reload == cases[ci].expect_reload_state);

        /* Load static dependent module in same Context */
        int jrc3 = 0;
        JSPromiseStateEnum st_dep = hu_load_module_and_drain(rt, ctx, "dep.js", &jrc3, NULL);
        assert(jrc3 == 0);
        assert(st_dep == cases[ci].expect_dep_state);

        /* Load unrelated module in same Context -> must always fulfill */
        int jrc4 = 0;
        JSPromiseStateEnum st_indep = hu_load_module_and_drain(rt, ctx, "indep.js", &jrc4, NULL);
        assert(jrc4 == 0);
        assert(st_indep == JS_PROMISE_FULFILLED);

        assert(eval_int32(ctx, "__mDone", "chk_md.js") == cases[ci].expect_base_done);
        assert(eval_int32(ctx, "__mDepRan", "chk_mr.js") == cases[ci].expect_dep_ran);
        assert(eval_int32(ctx, "__mIndepRan", "chk_mi.js") == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P1-02 matrix: Async dependency fulfills -> parent module interrupted in microtask.
     * Both sync parent and TLA parent MUST cause JS_ExecutePendingJob to return -1 with
     * correct ctx on BOTH Debugger OFF and Debugger ON, and consume hard unwind once. */
    const char *parent_srcs[2] = {
        /* 0. Sync parent after async dep */
        "import { d } from 'adep.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__pDone = d;\n",
        /* 1. TLA parent after async dep (interrupted before parent's own await) */
        "import { d } from 'adep.js'; for (let i = 0; i < 1e9; i++) {} await Promise.resolve(2); globalThis.__pDone = d;\n",
    };
    for (int pi = 0; pi < 2; pi++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        int countdown = 0;
        TestMemModule mods[] = {
            {"adep.js",
             "await Promise.resolve(1); globalThis.__adDone = 1; export const d = 10;\n"},
            {"parent.js", parent_srcs[pi]},
            {"consumer.js", "import 'parent.js'; globalThis.__cRan = 1;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
        const char *init_pjs =
            "globalThis.__adDone = 0; globalThis.__pDone = 0; globalThis.__cRan = 0;";
        JSValue init_v = JS_Eval(ctx, init_pjs, strlen(init_pjs), "init_p.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_v));
        JS_FreeValue(ctx, init_v);

        JSValue p = JS_LoadModule(ctx, "<host>", "parent.js", JS_UNDEFINED);
        assert(!JS_IsException(p));
        g_hu_interrupt_fire = 1;
        countdown = 0;
        JSContext *jctx = NULL;
        int jrc = 0;
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        g_hu_interrupt_fire = 0;
        assert(jrc == -1);
        assert(jctx == ctx);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
        JS_FreeValue(ctx, p);

        /* Drain any remaining jobs cleanly */
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0);
        assert(eval_int32(ctx, "__adDone", "chk_ad.js") == 1);
        assert(eval_int32(ctx, "__pDone", "chk_pd.js") == 0);

        /* Reload parent and load new consumer -> both deterministically rejected, consumer never
         * executes */
        JSPromiseStateEnum st_rel = hu_load_module_and_drain(rt, ctx, "parent.js", &jrc, NULL);
        assert(jrc == 0 && st_rel == JS_PROMISE_REJECTED);
        JSPromiseStateEnum st_con = hu_load_module_and_drain(rt, ctx, "consumer.js", &jrc, NULL);
        assert(jrc == 0 && st_con == JS_PROMISE_REJECTED);
        assert(eval_int32(ctx, "__cRan", "chk_cr.js") == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P1-02 normal control: async dep + normal sync parent + normal throwing sync parent */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        TestMemModule mods[] = {
            {"adep.js", "await Promise.resolve(1); export const d = 10;\n"},
            {"ok_parent.js", "import { d } from 'adep.js'; globalThis.__okP = d;\n"},
            {"err_parent.js", "import { d } from 'adep.js'; throw 7;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        int jrc = 0;
        JSPromiseStateEnum st_ok = hu_load_module_and_drain(rt, ctx, "ok_parent.js", &jrc, NULL);
        assert(jrc == 0 && st_ok == JS_PROMISE_FULFILLED);
        assert(eval_int32(ctx, "__okP", "chk_okp.js") == 10);
        JSPromiseStateEnum st_err = hu_load_module_and_drain(rt, ctx, "err_parent.js", &jrc, NULL);
        assert(jrc == 0 && st_err == JS_PROMISE_REJECTED);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P1 sibling matrix: A and B share an async dependency (shared.js), with no dependency
     * between A and B. Interrupting A must fail ONLY A (and true dependents of A), preserving
     * B's execution opportunity after host consumes A's interrupt. */
    {
        struct {
            const char *a_src;
            int load_b_first;
            int load_b_after_consume;
            int expect_interrupt;
        } sib_cases[5] = {
            /* 0. Load A then B, A sync-interrupted */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n", 0, 0,
             1},
            /* 1. Load A then B, A TLA interrupted before first await */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} await 0; globalThis.__aRuns++;\n",
             0, 0, 1},
            /* 2. Load B then A, A sync-interrupted */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n", 1, 0,
             1},
            /* 3. Load A, interrupt & consume, then first-load B */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n", 0, 1,
             1},
            /* 4. Load A then B, A throws normal 7 */
            {"import 'shared.js'; throw 7;\n", 0, 0, 0},
        };

        for (int si = 0; si < 5; si++) {
            JSRuntime *rt = JS_NewRuntime();
            JSContext *ctx = JS_NewContext(rt);
            JSHardUnwindDiag diag;
            int countdown = 0;
            TestMemModule mods[] = {
                {"shared.js", "await 0; globalThis.__sharedRuns++;\n"},
                {"a.js", sib_cases[si].a_src},
                {"b.js", "import 'shared.js'; globalThis.__bRuns++;\n"},
                {"dep_a.js", "import 'a.js'; globalThis.__depARuns++;\n"},
                {NULL, NULL},
            };
            JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
            JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
            const char *init_sjs = "globalThis.__sharedRuns = 0; globalThis.__aRuns = 0; "
                                   "globalThis.__bRuns = 0; globalThis.__depARuns = 0;";
            JSValue init_v =
                JS_Eval(ctx, init_sjs, strlen(init_sjs), "init_s.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(init_v));
            JS_FreeValue(ctx, init_v);

            JSValue pA = JS_UNDEFINED, pB = JS_UNDEFINED;
            if (sib_cases[si].load_b_first) {
                pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
                pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
            } else {
                pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
                if (!sib_cases[si].load_b_after_consume)
                    pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
            }
            assert(!JS_IsException(pA));
            if (!sib_cases[si].load_b_after_consume)
                assert(!JS_IsException(pB));

            g_hu_interrupt_fire = sib_cases[si].expect_interrupt;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;

            if (sib_cases[si].expect_interrupt) {
                assert(jrc == -1);
                assert(jctx == ctx);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            } else {
                assert(jrc == 0);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            }

            if (sib_cases[si].load_b_after_consume) {
                pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
                assert(!JS_IsException(pB));
            }

            /* Continue draining after consuming A's interrupt -> B's original Promise must fulfill */
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(jrc == 0);
            assert(JS_PromiseState(ctx, pB) == JS_PROMISE_FULFILLED);
            JS_FreeValue(ctx, pA);
            JS_FreeValue(ctx, pB);

            /* Reload B -> fulfilled, and B body ran exactly once total */
            JSPromiseStateEnum st_b2 = hu_load_module_and_drain(rt, ctx, "b.js", &jrc, NULL);
            assert(jrc == 0 && st_b2 == JS_PROMISE_FULFILLED);
            assert(eval_int32(ctx, "__sharedRuns", "chk_sr.js") == 1);
            assert(eval_int32(ctx, "__bRuns", "chk_br.js") == 1);
            assert(eval_int32(ctx, "__aRuns", "chk_ar.js") == 0);

            /* Reload A and load true dependent dep_a -> both rejected, dep_a never executes */
            JSPromiseStateEnum st_a2 = hu_load_module_and_drain(rt, ctx, "a.js", &jrc, NULL);
            assert(jrc == 0 && st_a2 == JS_PROMISE_REJECTED);
            JSPromiseStateEnum st_da = hu_load_module_and_drain(rt, ctx, "dep_a.js", &jrc, NULL);
            assert(jrc == 0 && st_da == JS_PROMISE_REJECTED);
            assert(eval_int32(ctx, "__depARuns", "chk_dar.js") == 0);

            JS_SetInterruptHandler(rt, NULL, NULL);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
        }

        /* True dependent C (imports both shared.js and a.js) loaded alongside A -> C MUST fail
         * and never execute when A is interrupted. */
        {
            JSRuntime *rt = JS_NewRuntime();
            JSContext *ctx = JS_NewContext(rt);
            JSHardUnwindDiag diag;
            int countdown = 0;
            TestMemModule mods[] = {
                {"shared.js", "await 0;\n"},
                {"a.js",
                 "import 'shared.js'; for (let i = 0; i < 1e9; i++) {} export const x = 1;\n"},
                {"c.js", "import 'shared.js'; import { x } from 'a.js'; globalThis.__cRuns = x;\n"},
                {NULL, NULL},
            };
            JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
            JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
            JSValue init_v =
                JS_Eval(ctx, "globalThis.__cRuns = 0;", 23, "init_c.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(init_v));
            JS_FreeValue(ctx, init_v);
            JSValue pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
            JSValue pC = JS_LoadModule(ctx, "<host>", "c.js", JS_UNDEFINED);
            assert(!JS_IsException(pA) && !JS_IsException(pC));
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;
            assert(jrc == -1 && jctx == ctx);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(jrc == 0);
            JS_FreeValue(ctx, pA);
            JS_FreeValue(ctx, pC);
            JSPromiseStateEnum st_c2 = hu_load_module_and_drain(rt, ctx, "c.js", &jrc, NULL);
            assert(jrc == 0 && st_c2 == JS_PROMISE_REJECTED);
            assert(eval_int32(ctx, "__cRuns", "chk_cr2.js") == 0);
            JS_SetInterruptHandler(rt, NULL, NULL);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
        }

        /* Undrained teardown safety: interrupt A with sibling B queued, consume, destroy runtime
         * without draining -> must not abort or leak under ASan+UBSan in either OFF or ON. */
        {
            JSRuntime *rt = JS_NewRuntime();
            JSContext *ctx = JS_NewContext(rt);
            JSHardUnwindDiag diag;
            int countdown = 0;
            TestMemModule mods[] = {
                {"shared.js", "await 0;\n"},
                {"a.js", "import 'shared.js'; for (let i = 0; i < 1e9; i++) {}\n"},
                {"b.js", "import 'shared.js'; globalThis.__bUndrained = 1;\n"},
                {NULL, NULL},
            };
            JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
            JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
            JSValue pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
            JSValue pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
            assert(!JS_IsException(pA) && !JS_IsException(pB));
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;
            assert(jrc == -1 && jctx == ctx);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            JS_FreeValue(ctx, pA);
            JS_FreeValue(ctx, pB);
            JS_SetInterruptHandler(rt, NULL, NULL);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
        }
        /* P1 zero-alloc 1 B quota sibling matrix: even when A's interrupt handler sets memory
         * limit to 1 B (blocking JS_EnqueueJob), ready siblings B (sync, TLA, or transitive B->B2)
         * MUST still be preserved and execute after host consumes A's interrupt and restores quota.
         * Also verify that if deferred B throws normally, its dependent B2 rejects and never runs. */
        {
            struct {
                const char *a_src;
                const char *b_src;
                int b_throws;
            } oom_sib_cases[4] = {
                /* 0. Sync A interrupted under 1 B quota; sync B + transitive B2 succeed */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n",
                 "import 'shared.js'; globalThis.__bRuns++; export const bv = 7;\n", 0},
                /* 1. TLA A (pre-await) interrupted under 1 B quota; sync B + B2 succeed */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} await 0; globalThis.__aRuns++;\n",
                 "import 'shared.js'; globalThis.__bRuns++; export const bv = 7;\n", 0},
                /* 2. Sync A interrupted under 1 B quota; TLA B + B2 succeed */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n",
                 "import 'shared.js'; await 0; globalThis.__bRuns++; export const bv = 7;\n", 0},
                /* 3. Sync A interrupted under 1 B quota; deferred B throws normal 7 -> B2 rejects */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n",
                 "import 'shared.js'; globalThis.__bRuns++; throw 7; export const bv = 7;\n", 1},
            };

            for (int oi = 0; oi < 4; oi++) {
                JSRuntime *rt = JS_NewRuntime();
                JSContext *ctx = JS_NewContext(rt);
                JSHardUnwindDiag diag;
                int tight_1b = 2;
                TestMemModule mods[] = {
                    {"shared.js", "await 0; globalThis.__sharedRuns++;\n"},
                    {"a.js", oom_sib_cases[oi].a_src},
                    {"b.js", oom_sib_cases[oi].b_src},
                    {"b2.js", "import { bv } from 'b.js'; globalThis.__b2Runs += bv;\n"},
                    {"dep_a.js", "import 'a.js'; globalThis.__depARuns++;\n"},
                    {NULL, NULL},
                };
                JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
                JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight_1b);
                const char *init_1b =
                    "globalThis.__sharedRuns = 0; globalThis.__aRuns = 0; "
                    "globalThis.__bRuns = 0; globalThis.__b2Runs = 0; globalThis.__depARuns = 0;";
                JSValue init_v =
                    JS_Eval(ctx, init_1b, strlen(init_1b), "init_1b.js", JS_EVAL_TYPE_GLOBAL);
                assert(!JS_IsException(init_v));
                JS_FreeValue(ctx, init_v);

                JSValue pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
                JSValue pB2 = JS_LoadModule(ctx, "<host>", "b2.js", JS_UNDEFINED);
                assert(!JS_IsException(pA) && !JS_IsException(pB2));

                g_hu_interrupt_fire = 1;
                JSContext *jctx = NULL;
                int jrc = 0;
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                g_hu_interrupt_fire = 0;
                assert(jrc == -1 && jctx == ctx);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

                /* Deferred sibling B must be visible via JS_IsJobPending / JS_GetPendingJobContext */
                assert(JS_IsJobPending(rt));
                assert(JS_GetPendingJobContext(rt) == ctx);

                /* Restore quota and drain remaining jobs */
                JS_SetMemoryLimit(rt, (size_t)-1);
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                assert(jrc == 0);
                assert(!JS_IsJobPending(rt));
                assert(JS_GetPendingJobContext(rt) == NULL);

                JSPromiseStateEnum expect_b_st =
                    oom_sib_cases[oi].b_throws ? JS_PROMISE_REJECTED : JS_PROMISE_FULFILLED;
                assert(JS_PromiseState(ctx, pB2) == expect_b_st);
                JS_FreeValue(ctx, pA);
                JS_FreeValue(ctx, pB2);

                JSPromiseStateEnum st_b_rel = hu_load_module_and_drain(rt, ctx, "b.js", &jrc, NULL);
                assert(jrc == 0 && st_b_rel == expect_b_st);
                JSPromiseStateEnum st_b2_rel =
                    hu_load_module_and_drain(rt, ctx, "b2.js", &jrc, NULL);
                assert(jrc == 0 && st_b2_rel == expect_b_st);
                assert(eval_int32(ctx, "__sharedRuns", "chk_1b_sr.js") == 1);
                assert(eval_int32(ctx, "__bRuns", "chk_1b_br.js") == 1);
                assert(eval_int32(ctx, "__b2Runs", "chk_1b_b2r.js") ==
                       (oom_sib_cases[oi].b_throws ? 0 : 7));
                assert(eval_int32(ctx, "__aRuns", "chk_1b_ar.js") == 0);

                /* A and dep_a must still deterministically reject with "InternalError: interrupted" */
                JSValue pA2 = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
                assert(!JS_IsException(pA2));
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                assert(jrc == 0 && JS_PromiseState(ctx, pA2) == JS_PROMISE_REJECTED);
                JSValue a_reason = JS_PromiseResult(ctx, pA2);
                const char *a_rstr = JS_ToCString(ctx, a_reason);
                assert(a_rstr != NULL && strcmp(a_rstr, "InternalError: interrupted") == 0);
                JS_FreeCString(ctx, a_rstr);
                JS_FreeValue(ctx, a_reason);
                JS_FreeValue(ctx, pA2);

                JSPromiseStateEnum st_da =
                    hu_load_module_and_drain(rt, ctx, "dep_a.js", &jrc, NULL);
                assert(jrc == 0 && st_da == JS_PROMISE_REJECTED);
                assert(eval_int32(ctx, "__depARuns", "chk_1b_dar.js") == 0);

                JS_SetInterruptHandler(rt, NULL, NULL);
                JS_FreeContext(ctx);
                JS_FreeRuntime(rt);
            }
        }

        /* P1 GC lifetime: after interrupting A (normal quota or 1 B quota) and consuming,
         * releasing work_ctx and running JS_RunGC(rt) MUST NOT collect deferred sibling B
         * (sync or TLA): JS_IsJobPending stays true, draining executes B's host callback
         * exactly once, and the queue finishes empty. Also verify undrained teardown after
         * releasing work_ctx + JS_RunGC does not leak or abort under ASan+UBSan. */
        {
            struct {
                int tight;
                const char *b_src;
                int drain;
            } gc_cases[6] = {
                /* 0. Normal quota, sync B, free work_ctx + JS_RunGC + drain */
                {0, "import 'shared.js'; __hostHitB();\n", 1},
                /* 1. 1 B quota, sync B, free work_ctx + JS_RunGC + drain */
                {2, "import 'shared.js'; __hostHitB();\n", 1},
                /* 2. Normal quota, TLA B, free work_ctx + JS_RunGC + drain (with mid-drain GC) */
                {0, "import 'shared.js'; await 0; __hostHitB();\n", 1},
                /* 3. 1 B quota, TLA B, free work_ctx + JS_RunGC + drain (with mid-drain GC) */
                {2, "import 'shared.js'; await 0; __hostHitB();\n", 1},
                /* 4. Normal quota, sync B, free work_ctx + JS_RunGC + undrained JS_FreeRuntime */
                {0, "import 'shared.js'; __hostHitB();\n", 0},
                /* 5. 1 B quota, sync B, free work_ctx + JS_RunGC + undrained JS_FreeRuntime */
                {2, "import 'shared.js'; __hostHitB();\n", 0},
            };

            for (int gi = 0; gi < 6; gi++) {
                JSRuntime *rt = JS_NewRuntime();
                JSContext *keep_ctx = JS_NewContext(rt);
                JSContext *work_ctx = JS_NewContext(rt);
                JSHardUnwindDiag diag;
                int tight = gc_cases[gi].tight;
                TestMemModule mods[] = {
                    {"shared.js", "await 0;\n"},
                    {"a.js", "import 'shared.js'; for (let i = 0; i < 1e9; i++) {}\n"},
                    {"b.js", gc_cases[gi].b_src},
                    {NULL, NULL},
                };
                g_hu_host_b_hits = 0;
                JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
                JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight);

                JSValue gobj = JS_GetGlobalObject(work_ctx);
                JS_SetPropertyStr(work_ctx, gobj, "__hostHitB",
                                  JS_NewCFunction(work_ctx, hu_host_hit_cb, "__hostHitB", 0));
                JS_FreeValue(work_ctx, gobj);

                JSValue pA = JS_LoadModule(work_ctx, "<host>", "a.js", JS_UNDEFINED);
                JSValue pB = JS_LoadModule(work_ctx, "<host>", "b.js", JS_UNDEFINED);
                assert(!JS_IsException(pA) && !JS_IsException(pB));

                g_hu_interrupt_fire = 1;
                JSContext *jctx = NULL;
                int jrc = 0;
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                g_hu_interrupt_fire = 0;
                assert(jrc == -1 && jctx == work_ctx);
                assert(JS_ConsumeHardUnwindException(work_ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(work_ctx, &diag) == 0);
                JS_SetMemoryLimit(rt, (size_t)-1);
                assert(JS_IsJobPending(rt));

                /* Release Promises and host's work_ctx reference, then force full GC */
                JS_FreeValue(work_ctx, pA);
                JS_FreeValue(work_ctx, pB);
                JS_FreeContext(work_ctx);
                JS_RunGC(rt);

                /* Deferred B must survive GC */
                assert(JS_IsJobPending(rt));
                assert(JS_GetPendingJobContext(rt) != NULL);

                if (gc_cases[gi].drain) {
                    int first_rc = JS_ExecutePendingJob(rt, &jctx);
                    assert(first_rc == 1);
                    JS_RunGC(rt);
                    while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {
                        JS_RunGC(rt);
                    }
                    assert(jrc == 0);
                    assert(!JS_IsJobPending(rt));
                    assert(g_hu_host_b_hits == 1);
                    JS_RunGC(rt);
                } else {
                    assert(g_hu_host_b_hits == 0);
                }

                JS_SetInterruptHandler(rt, NULL, NULL);
                JS_FreeContext(keep_ctx);
                JS_FreeRuntime(rt);
            }
        }
    }

    /* P2: Tight memory quota (normal, malloc_size, and 1 B) during sync and post-await TLA module
     * hard unwind must preserve both "InternalError: interrupted" text AND strict identity of the
     * rejected Promise's reason object across reloads (never mutating a settled Promise result). */
    for (int tight = 0; tight < 3; tight++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        TestMemModule mods[] = {
            {"oom_mod.js", "for (let i = 0; i < 1e9; i++) {} globalThis.__omDone = 1;\n"},
            {"oom_dep.js", "import 'oom_mod.js'; globalThis.__odRan = 1;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight);
        const char *init_ojs = "globalThis.__omDone = 0; globalThis.__odRan = 0;";
        JSValue init_ov =
            JS_Eval(ctx, init_ojs, strlen(init_ojs), "init_o.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_ov));
        JS_FreeValue(ctx, init_ov);

        g_hu_interrupt_fire = 1;
        JSValue p1 = JS_LoadModule(ctx, "<host>", "oom_mod.js", JS_UNDEFINED);
        g_hu_interrupt_fire = 0;
        assert(JS_IsException(p1));
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

        /* Restore memory quota before reloading */
        JS_SetMemoryLimit(rt, (size_t)-1);

        JSValue p2 = JS_LoadModule(ctx, "<host>", "oom_mod.js", JS_UNDEFINED);
        assert(!JS_IsException(p2));
        JSContext *jctx = NULL;
        int jrc = 0;
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0);
        assert(JS_PromiseState(ctx, p2) == JS_PROMISE_REJECTED);
        JSValue reason1 = JS_PromiseResult(ctx, p2);
        const char *rstr1 = JS_ToCString(ctx, reason1);
        assert(rstr1 != NULL && strcmp(rstr1, "InternalError: interrupted") == 0);
        JS_FreeCString(ctx, rstr1);

        /* Second reload must yield the exact same reason object */
        JSValue p2b = JS_LoadModule(ctx, "<host>", "oom_mod.js", JS_UNDEFINED);
        assert(!JS_IsException(p2b));
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0 && JS_PromiseState(ctx, p2b) == JS_PROMISE_REJECTED);
        JSValue reason2 = JS_PromiseResult(ctx, p2b);
        assert(JS_IsStrictEqual(ctx, reason1, reason2) == 1);
        JS_FreeValue(ctx, reason2);
        JS_FreeValue(ctx, p2b);
        JS_FreeValue(ctx, p2);

        /* Dependent module must also reject with the exact same reason object */
        JSValue p3 = JS_LoadModule(ctx, "<host>", "oom_dep.js", JS_UNDEFINED);
        assert(!JS_IsException(p3));
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0);
        assert(JS_PromiseState(ctx, p3) == JS_PROMISE_REJECTED);
        JSValue reason3 = JS_PromiseResult(ctx, p3);
        const char *rstr3 = JS_ToCString(ctx, reason3);
        assert(rstr3 != NULL && strcmp(rstr3, "InternalError: interrupted") == 0);
        assert(JS_IsStrictEqual(ctx, reason1, reason3) == 1);
        JS_FreeCString(ctx, rstr3);
        JS_FreeValue(ctx, reason3);
        JS_FreeValue(ctx, reason1);
        JS_FreeValue(ctx, p3);
        assert(eval_int32(ctx, "__omDone", "chk_omd.js") == 0);
        assert(eval_int32(ctx, "__odRan", "chk_odr.js") == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P2 immutable Promise rejection reason across JS_EvalFunction reload (TLA post-await under
     * normal quota vs 1 B tight quota): reading JS_PromiseResult(p1) BEFORE and AFTER reloading
     * the same compiled module must yield strictly equal reason objects with "InternalError: interrupted". */
    for (int qi = 0; qi < 2; qi++) {
        int tight = qi ? 2 : 0;
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight);

        JSValue init_v =
            JS_Eval(ctx, "globalThis.__tlaDone = 0;", 25, "init_tla_id.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_v));
        JS_FreeValue(ctx, init_v);

        const char *tla_src =
            "await Promise.resolve(1);\nfor (let i = 0; i < 1e9; i++) {}\nglobalThis.__tlaDone = 1;\n";
        JSValue mod_fn = JS_Eval(ctx, tla_src, strlen(tla_src), "tla_id.js",
                                 JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(mod_fn));

        JSValue p1 = JS_EvalFunction(ctx, JS_DupValue(ctx, mod_fn));
        assert(!JS_IsException(p1));
        g_hu_interrupt_fire = 1;
        JSContext *jctx = NULL;
        int jrc = 0;
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        g_hu_interrupt_fire = 0;
        assert(jrc == -1 && jctx == ctx);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

        /* Restore quota, inspect p1 BEFORE reload */
        JS_SetMemoryLimit(rt, (size_t)-1);
        assert(JS_PromiseState(ctx, p1) == JS_PROMISE_REJECTED);
        JSValue r1 = JS_PromiseResult(ctx, p1);
        const char *s1 = JS_ToCString(ctx, r1);
        assert(s1 != NULL && strcmp(s1, "InternalError: interrupted") == 0);
        JS_FreeCString(ctx, s1);

        JSValue n1 = JS_GetPropertyStr(ctx, r1, "name");
        JSValue m1 = JS_GetPropertyStr(ctx, r1, "message");
        const char *ns1 = JS_ToCString(ctx, n1);
        const char *ms1 = JS_ToCString(ctx, m1);
        assert(ns1 != NULL && strcmp(ns1, "InternalError") == 0);
        assert(ms1 != NULL && strcmp(ms1, "interrupted") == 0);
        JS_FreeCString(ctx, ns1);
        JS_FreeCString(ctx, ms1);
        JS_FreeValue(ctx, n1);
        JS_FreeValue(ctx, m1);

        /* Reload same compiled module -> MUST return the exact same Promise & same reason object */
        JSValue p2 = JS_EvalFunction(ctx, JS_DupValue(ctx, mod_fn));
        assert(!JS_IsException(p2));
        assert(JS_IsStrictEqual(ctx, p1, p2) == 1);
        assert(JS_PromiseState(ctx, p1) == JS_PROMISE_REJECTED);
        JSValue r2 = JS_PromiseResult(ctx, p1);
        JSValue r3 = JS_PromiseResult(ctx, p2);
        assert(JS_IsStrictEqual(ctx, r1, r2) == 1);
        assert(JS_IsStrictEqual(ctx, r1, r3) == 1);
        const char *s2 = JS_ToCString(ctx, r2);
        assert(s2 != NULL && strcmp(s2, "InternalError: interrupted") == 0);
        JS_FreeCString(ctx, s2);

        JS_FreeValue(ctx, r3);
        JS_FreeValue(ctx, r2);
        JS_FreeValue(ctx, r1);
        JS_FreeValue(ctx, p2);
        JS_FreeValue(ctx, p1);
        JS_FreeValue(ctx, mod_fn);
        assert(eval_int32(ctx, "__tlaDone", "chk_tla_id.js") == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

static JSModuleDef *c03_oom_module_loader(JSContext *ctx, const char *module_name, void *opaque)
{
    (void)opaque;
    if (strncmp(module_name, "dep_", 4) == 0) {
        JSModuleDef *m = JS_NewCModule(ctx, module_name, NULL);
        if (!m)
            return NULL;
        if (JS_AddModuleExport(ctx, m, "x") < 0)
            return NULL;
        return m;
    }
    return NULL;
}

static void test_module_read_table_oom(void)
{
    /* P1 regression: JS_ReadModule must not publish req/export/star_export/import table
     * counts before js_mallocz succeeds, or js_free_module_def will NULL-deref on OOM.
     * Size every table above JS_ARENA_MAX_SMALL_SIZE (512 B) so default Release builds
     * with JSArena enabled still route all four tables through the failing host allocator:
     *   - 140 req_module_entries (>= 3360 B)
     *   - 140 star_export_entries (560 B)
     *   - 48 import_entries (>= 576 B)
     *   - 48 export_entries (>= 960 B) */
    char mod_src[16384];
    size_t pos = 0;
    for (int i = 0; i < 48; i++) {
        int n =
            snprintf(mod_src + pos, sizeof(mod_src) - pos,
                     "import { x as i%d } from 'dep_%d';\nexport const e%d = i%d;\n", i, i, i, i);
        assert(n > 0 && (size_t)n < sizeof(mod_src) - pos);
        pos += (size_t)n;
    }
    for (int i = 0; i < 140; i++) {
        int n = snprintf(mod_src + pos, sizeof(mod_src) - pos, "export * from 'dep_%d';\n", i);
        assert(n > 0 && (size_t)n < sizeof(mod_src) - pos);
        pos += (size_t)n;
    }

    JSRuntime *src_rt = JS_NewRuntime();
    assert(src_rt != NULL);
    JS_SetModuleLoaderFunc(src_rt, NULL, c03_oom_module_loader, NULL);
    JSContext *src_ctx = JS_NewContext(src_rt);
    assert(src_ctx != NULL);
    JSValue mod = JS_Eval(src_ctx, mod_src, pos, "oom_mod.mjs",
                          JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(mod));
    size_t bc_len = 0;
    uint8_t *bc = JS_WriteObject(src_ctx, &bc_len, mod, JS_WRITE_OBJ_BYTECODE);
    assert(bc != NULL && bc_len > 0);
    JS_FreeValue(src_ctx, mod);
    JS_FreeContext(src_ctx);

    /* Measure baseline host allocation count of JS_ReadObject on this module. */
    F4TrackAlloc base_st;
    memset(&base_st, 0, sizeof(base_st));
    JSRuntime *base_rt = JS_NewRuntime2(&f4_track_mf, &base_st);
    assert(base_rt != NULL);
    JS_SetModuleLoaderFunc(base_rt, NULL, c03_oom_module_loader, NULL);
    JSContext *base_ctx = JS_NewContext(base_rt);
    assert(base_ctx != NULL);
    size_t before_allocs = base_st.total_allocs;
    JSValue ok = JS_ReadObject(base_ctx, bc, bc_len, JS_READ_OBJ_BYTECODE);
    assert(!JS_IsException(ok));
    size_t alloc_span = base_st.total_allocs - before_allocs;
    assert(alloc_span >= 4);
    JS_FreeValue(base_ctx, ok);
    JS_FreeContext(base_ctx);
    JS_FreeRuntime(base_rt);
    assert(base_st.live_allocs == 0 && base_st.live_bytes == 0);

    /* Inject OOM at every host allocation site across JS_ReadModule (covering
     * req_module_entries, export_entries, star_export_entries, import_entries, func_obj). */
    size_t oom_rejected = 0;
    for (size_t fail_at = 1; fail_at <= alloc_span + 2; fail_at++) {
        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
        assert(rt != NULL);
        JS_SetModuleLoaderFunc(rt, NULL, c03_oom_module_loader, NULL);
        JSContext *c = JS_NewContext(rt);
        assert(c != NULL);
        st.fail_countdown = fail_at;
        JSValue r = JS_ReadObject(c, bc, bc_len, JS_READ_OBJ_BYTECODE);
        st.fail_countdown = 0;
        if (JS_IsException(r)) {
            oom_rejected++;
            JSValue ex = JS_GetException(c);
            JS_FreeValue(c, ex);
            assert(eval_int32(c, "6 * 7", "post_oom_ok.js") == 42);
        } else {
            JS_FreeValue(c, r);
        }
        JS_FreeContext(c);
        JS_FreeRuntime(rt);
        assert(st.live_allocs == 0 && st.live_bytes == 0);
    }
    assert(oom_rejected >= 4);

    js_free_rt(src_rt, bc);
    JS_FreeRuntime(src_rt);
}

static void test_audit_regressions(void)
{
    /* C-05: QJS_GetTurboInfo must respect caller struct_size and never overwrite past it. */
    {
        struct {
            QJSTurboInfo info;
            uint64_t canary;
        } boxed;
        memset(&boxed, 0xA5, sizeof(boxed));
        boxed.info.struct_size = (uint32_t)offsetof(QJSTurboInfo, backend_name);
        boxed.canary = 0xDEADBEEFCAFEBABEULL;
        assert(QJS_GetTurboInfo(NULL, &boxed.info) == 0);
        assert(boxed.info.struct_size == (uint32_t)offsetof(QJSTurboInfo, backend_name));
        assert(boxed.info.api_version == QJS_TURBO_API_VERSION);
        assert(boxed.canary == 0xDEADBEEFCAFEBABEULL);
        /* Bytes after caller struct_size inside QJSTurboInfo must remain untouched (0xA5). */
        const unsigned char *tail =
            (const unsigned char *)&boxed.info + offsetof(QJSTurboInfo, backend_name);
        assert(tail[0] == 0xA5 &&
               tail[sizeof(QJSTurboInfo) - offsetof(QJSTurboInfo, backend_name) - 1] == 0xA5);

        /* struct_size < sizeof(uint32_t) and > 0 must be rejected. */
        QJSTurboInfo bad = {0};
        bad.struct_size = 2;
        assert(QJS_GetTurboInfo(NULL, &bad) < 0);
    }

    /* F-03: JS_SetRuntimeTurboOptions rejects process-wide own_bytecode_tail without mutating
     * process defaults, and applies per-runtime binding_cell cleanly. */
    {
        QJSTurboOptions def_before, def_after;
        QJS_GetTurboDefaults(&def_before);

        JSRuntime *rt1 = JS_NewRuntime();
        JSRuntime *rt2 = JS_NewRuntime();
        assert(rt1 && rt2);

        QJSTurboOptions bad_tail;
        QJS_TurboOptionsInit(&bad_tail);
        bad_tail.own_bytecode_tail =
            (def_before.own_bytecode_tail == QJS_TURBO_OFF) ? QJS_TURBO_ON : QJS_TURBO_OFF;
        assert(JS_SetRuntimeTurboOptions(rt1, &bad_tail) < 0);
        QJS_GetTurboDefaults(&def_after);
        assert(def_after.own_bytecode_tail == def_before.own_bytecode_tail);

        QJSTurboOptions bc_off, bc_on;
        QJS_TurboOptionsInit(&bc_off);
        bc_off.binding_cell = QJS_TURBO_OFF;
        assert(JS_SetRuntimeTurboOptions(rt1, &bc_off) == 0);
        QJS_TurboOptionsInit(&bc_on);
        bc_on.binding_cell = QJS_TURBO_ON;
        assert(JS_SetRuntimeTurboOptions(rt2, &bc_on) == 0);

        JSContext *c1 = JS_NewContext(rt1);
        JSContext *c2 = JS_NewContext(rt2);
        assert(c1 && c2);
        const char *gsrc =
            "globalThis.gx = 10; function readG(){ let s = 0; for (let i = 0; i < 64; i++) s += gx; return s; } readG();";
        assert(eval_int32(c1, gsrc, "bc_off.js") == 640);
        assert(eval_int32(c2, gsrc, "bc_on.js") == 640);
        JS_FreeContext(c1);
        JS_FreeContext(c2);
        JS_FreeRuntime(rt1);
        JS_FreeRuntime(rt2);
    }

    /* C-03: ES Module JS_WriteObject + JS_ReadObject loop must not leak JSModuleDef (LSan). */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *src_ctx = JS_NewContext(rt);
        assert(src_ctx != NULL);
        const char *mod_src =
            "export const answer = 42; export function add(a, b) { return a + b; }";
        JSValue mod = JS_Eval(src_ctx, mod_src, strlen(mod_src), "leak_mod.mjs",
                              JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(mod));
        size_t bc_len = 0;
        uint8_t *bc = JS_WriteObject(src_ctx, &bc_len, mod, JS_WRITE_OBJ_BYTECODE);
        assert(bc != NULL && bc_len > 0);
        JS_FreeValue(src_ctx, mod);
        JS_FreeContext(src_ctx);

        for (int iter = 0; iter < 64; iter++) {
            JSContext *c = JS_NewContext(rt);
            assert(c != NULL);
            JSValue loaded = JS_ReadObject(c, bc, bc_len, JS_READ_OBJ_BYTECODE);
            assert(!JS_IsException(loaded));
            JSValue eval_res = JS_EvalFunction(c, loaded);
            assert(!JS_IsException(eval_res));
            JS_FreeValue(c, eval_res);
            JS_FreeContext(c);
        }
        js_free_rt(rt, bc);
        JS_FreeRuntime(rt);
    }
    test_module_read_table_oom();

    /* C-02: Malformed JS_ReadFunctionTag bytecode (negative LEB128, cpool overflow,
     * mismatched local_count) must fail cleanly without OOB write/read. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);
        const char *fn_src = "function f(a, b) { let c = a + b; return c; } f;";
        JSValue compiled = JS_Eval(ctx, fn_src, strlen(fn_src), "wire_fuzz.js",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(compiled));
        size_t bc_len = 0;
        uint8_t *bc = JS_WriteObject(ctx, &bc_len, compiled, JS_WRITE_OBJ_BYTECODE);
        assert(bc != NULL && bc_len > 16);
        JS_FreeValue(ctx, compiled);

        /* Craft a minimal BC_TAG_FUNCTION_BYTECODE payload with negative LEB128 (0x80000000)
         * and huge cpool_count to ensure bc_get_leb128_int & size_t overflow checks reject it. */
        uint8_t bad_neg[] = {
            bc[0],                         /* BC_VERSION */
            0x00,                          /* atom_count = 0 */
            0x0c,                          /* BC_TAG_FUNCTION_BYTECODE */
            0x00,  0x00,                   /* flags u16 */
            0x00,                          /* is_strict_mode u8 */
            0x00,                          /* func_name atom */
            0x01,  0x01,                   /* arg_count=1, var_count=1 */
            0x01,  0x04,                   /* defined_arg_count=1, stack_size=4 */
            0x00,  0x00,                   /* var_ref_count=0, closure_var_count=0 */
            0x80,  0x80, 0x80, 0x80, 0x08, /* cpool_count = 0x80000000 (negative int!) */
            0x01,                          /* byte_code_len = 1 */
            0x00                           /* local_count = 0 */
        };
        JSValue r1 = JS_ReadObject(ctx, bad_neg, sizeof(bad_neg), JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(r1));
        JS_FreeValue(ctx, JS_GetException(ctx));

        /* Huge positive cpool_count (0x10000000 * 16 = 4 GiB -> overflows int32 function_size). */
        uint8_t bad_ovf[] = {
            bc[0], 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01,
            0x01,  0x04, 0x00, 0x00, 0x80, 0x80, 0x80, 0x80, 0x01, /* cpool_count = 0x10000000 */
            0x01,  0x00};
        JSValue r2 = JS_ReadObject(ctx, bad_ovf, sizeof(bad_ovf), JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(r2));
        JS_FreeValue(ctx, JS_GetException(ctx));

        /* Mismatched local_count = 1 when arg_count(2) + var_count(2) = 4. */
        uint8_t bad_locals[] = {
            bc[0], 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x02, 0x02,
            0x02,  0x04, 0x00, 0x00, 0x00, 0x01, 0x01 /* cpool=0, bc_len=1, local_count=1 != 4 */
        };
        JSValue r3 = JS_ReadObject(ctx, bad_locals, sizeof(bad_locals), JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(r3));
        JS_FreeValue(ctx, JS_GetException(ctx));

        js_free(ctx, bc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* F-01: JSON.parse must ignore LC_NUMERIC comma decimal separator. */
    {
        const char *saved_loc = setlocale(LC_NUMERIC, NULL);
        char saved_copy[128] = "C";
        if (saved_loc && strlen(saved_loc) < sizeof(saved_copy))
            strcpy(saved_copy, saved_loc);
        const char *comma_locales[] = {"de_DE.UTF-8", "fr_FR.UTF-8",         "de_DE.utf8",
                                       "fr_FR.utf8",  "German_Germany.1252", NULL};
        for (int i = 0; comma_locales[i]; i++) {
            if (setlocale(LC_NUMERIC, comma_locales[i]) != NULL)
                break;
        }
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);
        /* Exercise repeated calls through the native JSON worker as well as
         * the portable parser under the host's decimal separator. */
        JSValue v = eval_val(ctx,
                             "(()=>{let r; for(let i=0;i<64;i++)"
                             "r=JSON.parse('{\"pi\":3.14159,\"neg\":-0.25,\"exp\":1.5e2}');"
                             "return r;})()",
                             "locale_json.js");
        assert(!JS_IsException(v));
        JSValue pi = JS_GetPropertyStr(ctx, v, "pi");
        JSValue neg = JS_GetPropertyStr(ctx, v, "neg");
        JSValue expv = JS_GetPropertyStr(ctx, v, "exp");
        double d_pi = 0, d_neg = 0, d_exp = 0;
        assert(JS_ToFloat64(ctx, &d_pi, pi) == 0 && fabs(d_pi - 3.14159) < 1e-12);
        assert(JS_ToFloat64(ctx, &d_neg, neg) == 0 && fabs(d_neg - (-0.25)) < 1e-12);
        assert(JS_ToFloat64(ctx, &d_exp, expv) == 0 && fabs(d_exp - 150.0) < 1e-12);
        JS_FreeValue(ctx, pi);
        JS_FreeValue(ctx, neg);
        JS_FreeValue(ctx, expv);
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        (void)setlocale(LC_NUMERIC, saved_copy);
    }
}

static int exo_len_proto_get_own_property(JSContext *ctx, JSPropertyDescriptor *desc,
                                          JSValueConst obj, JSAtom prop)
{
    (void)ctx;
    (void)desc;
    (void)obj;
    (void)prop;
    return 0;
}

static JSValue exo_len_proto_get_property(JSContext *ctx, JSValueConst obj, JSAtom atom,
                                          JSValueConst receiver)
{
    (void)obj;
    (void)receiver;
    JSAtom len_atom = JS_NewAtom(ctx, "length");
    bool is_len = (atom == len_atom);
    JS_FreeAtom(ctx, len_atom);
    if (is_len)
        return JS_NewInt32(ctx, 777);
    return JS_UNDEFINED;
}

static void test_length_cache_and_plain_indexed_get(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);

    /* Register a host exotic class whose prototype also carries an own JS_PROP_GETSET("length"). */
    static JSClassExoticMethods exo_methods = {
        .get_own_property = exo_len_proto_get_own_property,
        .get_property = exo_len_proto_get_property,
    };
    JSClassID exo_cid = 0;
    JS_NewClassID(rt, &exo_cid);
    JSClassDef exo_def;
    memset(&exo_def, 0, sizeof(exo_def));
    exo_def.class_name = "ExoticLenProto";
    exo_def.exotic = &exo_methods;
    assert(JS_NewClass(rt, exo_cid, &exo_def) == 0);

    JSContext *ctx1 = JS_NewContext(rt);
    JSContext *ctx2 = JS_NewContext(rt);
    assert(ctx1 && ctx2);

    JSValue exo_proto = JS_NewObjectClass(ctx1, exo_cid);
    assert(!JS_IsException(exo_proto));
    JSValue g1 = JS_GetGlobalObject(ctx1);
    assert(JS_SetPropertyStr(ctx1, g1, "__exoProto", exo_proto) >= 0);
    JS_FreeValue(ctx1, g1);

    const char *src1 =
        "function assertEq(a, b, m) { if (a !== b) throw new Error(m + ': ' + a + ' != ' + b); }\n"
        "function readLen(o) { let s = 0; for (let i = 0; i < 64; i++) s += o.length; return s; }\n"
        "function readEl(o, k) { let r; for (let i = 0; i < 64; i++) r = o[k]; return r; }\n"
        "function callEl(o, k) { let s = 0; for (let i = 0; i < 64; i++) s += o[k](); return s; }\n"
        /* 1. Nested static{} #private-in getter + plain-object integer keys */
        "const proto = {};\n"
        "class Box extends function(o) { return o; } {\n"
        "  #length;\n"
        "  constructor(o, n) { super(o); this.#length = n; }\n"
        "  static {\n"
        "    Object.defineProperty(proto, 'length', {\n"
        "      get: function() { if (#length in this) return this.#length; return -99; },\n"
        "      configurable: true\n"
        "    });\n"
        "  }\n"
        "}\n"
        "const o = Object.create(proto);\n"
        "for (let i = 0; i < 20; i++) o[i] = i * 10;\n"
        "new Box(o, 20);\n"
        "assertEq(readLen(o), 1280, 'initial #length');\n"
        "assertEq(readEl(o, 7), 70, 'initial o[7]');\n"
        "assertEq(readEl(o, 99), undefined, 'missing o[99]');\n"
        "const bad = Object.create(proto);\n"
        "assertEq(readLen(bad), -6336, 'no #length fallback');\n"
        /* 2. Prototype tamper: const int -> string */
        "Object.defineProperty(proto, 'length', { get() { return 42; }, configurable: true });\n"
        "assertEq(readLen(o), 2688, 'proto tampered const getter');\n"
        "Object.defineProperty(proto, 'length', { get() { return 'hi'; }, configurable: true });\n"
        "assertEq(o.length, 'hi', 'proto tampered string getter');\n"
        /* 3. Own length override, data prop, delete, setPrototypeOf */
        "Object.defineProperty(o, 'length', { get() { return 10; }, configurable: true });\n"
        "assertEq(readLen(o), 640, 'own const getter');\n"
        "Object.defineProperty(o, 'length', { value: 77, writable: true, configurable: true });\n"
        "assertEq(readLen(o), 4928, 'own data prop');\n"
        "delete o.length;\n"
        "assertEq(o.length, 'hi', 'after delete own length');\n"
        "const proto2 = { get length() { return 123; } };\n"
        "Object.setPrototypeOf(o, proto2);\n"
        "assertEq(readLen(o), 7872, 'after setPrototypeOf');\n"
        /* 4. Gate A-1 PoC 1: Two ordinary literals sharing the same hashed JSShape* */
        "const lit1 = { get length() { return 10; } };\n"
        "const lit2 = { get length() { return 999; } };\n"
        "assertEq(readLen(lit1), 640, 'PoC1 lit1');\n"
        "assertEq(readLen(lit2), 63936, 'PoC1 lit2 must not alias lit1');\n"
        /* 5. Gate A-1 PoC 2: In-place own getter redefinition with side effects */
        "let side = 0;\n"
        "const ownG = {};\n"
        "Object.defineProperty(ownG, 'length', { get() { return 10; }, configurable: true });\n"
        "assertEq(readLen(ownG), 640, 'PoC2 initial own getter');\n"
        "Object.defineProperty(ownG, 'length', { get() { side++; return 3; }, configurable: true });\n"
        "assertEq(readLen(ownG), 192, 'PoC2 replaced own getter value');\n"
        "assertEq(side, 64, 'PoC2 replaced own getter side effects');\n"
        "Object.defineProperty(ownG, 'length', { get() { side++; return 'str'; }, configurable: true });\n"
        "assertEq(ownG.length, 'str', 'PoC2 replaced own getter string');\n"
        "assertEq(side, 65, 'PoC2 replaced own getter string side effect');\n"
        /* 6. Host exotic prototype with own length getter must not be cached */
        "let exoHits = 0;\n"
        "Object.defineProperty(__exoProto, 'length', { get() { exoHits++; return 55; }, configurable: true });\n"
        "const childOfExo = Object.create(__exoProto);\n"
        "assertEq(readLen(childOfExo), 3520, 'exotic proto own getter value');\n"
        "assertEq(exoHits, 64, 'exotic proto own getter must not bypass');\n"
        /* 7. Plain-object integer accessor, method call (get_array_el2), Proxy, negative key */
        "let accHits = 0;\n"
        "Object.defineProperty(o, '3', { get() { accHits++; return 333; }, configurable: true });\n"
        "assertEq(readEl(o, 3), 333, 'integer accessor');\n"
        "assertEq(accHits, 64, 'integer accessor call count');\n"
        "const mobj = { 0: function() { return this.v; }, v: 9 };\n"
        "assertEq(callEl(mobj, 0), 576, 'plain object get_array_el2 method call');\n"
        "let pLen = 0, pEl = 0;\n"
        "const px = new Proxy(o, { get(t, k) { if (k === 'length') { pLen++; return 5; } pEl++; return 88; } });\n"
        "assertEq(readLen(px), 320, 'proxy length');\n"
        "assertEq(pLen, 64, 'proxy length trap count');\n"
        "assertEq(readEl(px, 2), 88, 'proxy el');\n"
        "assertEq(pEl, 64, 'proxy el trap count');\n"
        "o['-1'] = 999;\n"
        "assertEq(readEl(o, -1), 999, 'negative key');\n"
        /* 8. Float64 -> string dynamic transition on getter slot */
        "const fobj = { _l: 1.5 };\n"
        "Object.setPrototypeOf(fobj, { get length() { return this._l; } });\n"
        "assertEq(readLen(fobj), 96, 'float64 getter');\n"
        "fobj._l = 'str';\n"
        "assertEq(fobj.length, 'str', 'float64->string mutation');\n"
        /* 9. Borrowed leaf callback dispatch (map/filter) + negative const length getter */
        "const negProto = { get length() { return -5; } };\n"
        "const negItems = [Object.create(negProto), Object.create(negProto), Object.create(negProto)];\n"
        "assertEq(readLen(negItems[0]), -320, 'negative const length getter');\n"
        "assertEq(negItems[0].length === -5, true, 'negative const length strict_eq');\n"
        "assertEq(negItems.map(x => x.length).join(','), '-5,-5,-5', 'borrowed leaf length cache');\n"
        "const idxTbl = { 0: 11, 1: 22, 2: 33 };\n"
        "assertEq([0, 1, 2].map(i => idxTbl[i]).join(','), '11,22,33', 'borrowed leaf plain indexed get');\n"
        "42;\n";
    assert(eval_int32(ctx1, src1, "len_cache_soundness1.js") == 42);

    /* Verify JS_PurgePropertyIC + JS_FreeContext isolation */
    (void)JS_PurgePropertyIC(rt);
    assert(eval_int32(ctx1, "readLen(o);", "len_cache_post_purge.js") == 7872);
    JS_FreeContext(ctx1);

    const char *src2 =
        "const p = { get length() { return 7; } };\n"
        "const x = Object.create(p);\n"
        "function f(o) { let s = 0; for (let i = 0; i < 64; i++) s += o.length; return s; }\n"
        "f(x);\n";
    assert(eval_int32(ctx2, src2, "len_cache_soundness2.js") == 448);

    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static int borrowed_fusion_interrupt_cb(JSContext *ctx, void *opaque)
{
    int *counter = (int *)opaque;
    (void)ctx;
    if (counter && *counter > 0) {
        (*counter)--;
        return 0;
    }
    return 1;
}

static void test_borrowed_field_null_and_branch_fusion(void)
{
    F4TrackAlloc st = {0};
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    JSValue dda = JS_NewObject(ctx);
    assert(!JS_IsException(dda));
    JS_SetIsHTMLDDA(ctx, dda);
    JSValue global = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, global, "__dda", dda) >= 0);
    JS_FreeValue(ctx, global);

    const char *src = "const cases = [\n"
                      "  [null,            1, 0, 1, 0, 0],\n"
                      "  [undefined,       1, 0, 0, 1, 0],\n"
                      "  [__dda,           1, 0, 0, 1, 0],\n"
                      "  [{ k: 1 },        0, 1, 0, 1, 1],\n"
                      "  [0,               0, 1, 0, 1, 0],\n"
                      "  [1,               0, 1, 0, 1, 1],\n"
                      "  [-1,              0, 1, 0, 1, 1],\n"
                      "  [false,           0, 1, 0, 1, 0],\n"
                      "  [true,            0, 1, 0, 1, 1],\n"
                      "  [0.0,             0, 1, 0, 1, 0],\n"
                      "  [-0.0,            0, 1, 0, 1, 0],\n"
                      "  [NaN,             0, 1, 0, 1, 0],\n"
                      "  [1.5,             0, 1, 0, 1, 1],\n"
                      "  ['',              0, 1, 0, 1, 0],\n"
                      "  ['abc',           0, 1, 0, 1, 1],\n"
                      "  ['rope_' + 'val', 0, 1, 0, 1, 1],\n"
                      "  [Symbol('s'),     0, 1, 0, 1, 1],\n"
                      "  [0n,              0, 1, 0, 1, 0],\n"
                      "  [1n,              0, 1, 0, 1, 1],\n"
                      "];\n"
                      "function fEq(o)   { if (o.v == null) return 1; return 0; }\n"
                      "function fNeq(o)  { if (o.v != null) return 1; return 0; }\n"
                      "function fSeq(o)  { if (o.v === null) return 1; return 0; }\n"
                      "function fSneq(o) { if (o.v !== null) return 1; return 0; }\n"
                      "function fBr(o)   { if (o.v) return 1; return 0; }\n"
                      "function fTrueLoopNull(o) {\n"
                      "  let n = 0;\n"
                      "  do { n++; if (n > 2) break; } while (o.v == null);\n"
                      "  return n === 3 ? 1 : 0;\n"
                      "}\n"
                      "function fTrueLoopSneq(o) {\n"
                      "  let n = 0;\n"
                      "  do { n++; if (n > 2) break; } while (o.v !== null);\n"
                      "  return n === 3 ? 1 : 0;\n"
                      "}\n"
                      "function fTrueLoopBr(o) {\n"
                      "  let n = 0;\n"
                      "  do { n++; if (n > 2) break; } while (o.v);\n"
                      "  return n === 3 ? 1 : 0;\n"
                      "}\n"
                      "function fChain(o) {\n"
                      "  let r = 0;\n"
                      "  if (o.a.v == null) r |= 1;\n"
                      "  if (o.a.v !== null) r |= 2;\n"
                      "  if (o.a.v) r |= 4;\n"
                      "  return r;\n"
                      "}\n"
                      "const box = { v: null };\n"
                      "const outer = { a: box };\n"
                      "let ok = 1;\n"
                      "for (let round = 0; round < 32; round++) {\n"
                      "  for (let i = 0; i < cases.length; i++) {\n"
                      "    const c = cases[i];\n"
                      "    box.v = c[0];\n"
                      "    if (fEq(box) !== c[1]) ok = 0;\n"
                      "    if (fNeq(box) !== c[2]) ok = 0;\n"
                      "    if (fSeq(box) !== c[3]) ok = 0;\n"
                      "    if (fSneq(box) !== c[4]) ok = 0;\n"
                      "    if (fBr(box) !== c[5]) ok = 0;\n"
                      "    if (fTrueLoopNull(box) !== c[1]) ok = 0;\n"
                      "    if (fTrueLoopSneq(box) !== c[4]) ok = 0;\n"
                      "    if (fTrueLoopBr(box) !== c[5]) ok = 0;\n"
                      "    const wantChain = c[1] | (c[4] << 1) | (c[5] << 2);\n"
                      "    if (fChain(outer) !== wantChain) ok = 0;\n"
                      "  }\n"
                      "}\n"
                      "ok;\n";
    assert(eval_int32(ctx, src, "borrowed_field_null_br.js") == 1);

    /* Verify backward fused null/truthy branches still honor interrupt handlers. */
    int countdown = 3;
    JS_SetInterruptHandler(rt, borrowed_fusion_interrupt_cb, &countdown);
    JSValue r1 = JS_Eval(ctx,
                         "(function(){ const b = { next: {} }; let c = 0; "
                         "do { c++; } while (b.next != null); return c; })()",
                         sizeof("(function(){ const b = { next: {} }; let c = 0; "
                                "do { c++; } while (b.next != null); return c; })()") -
                             1,
                         "borrowed_null_interrupt.js", JS_EVAL_TYPE_GLOBAL);
    assert(JS_IsException(r1));
    JS_FreeValue(ctx, JS_GetException(ctx));

    countdown = 3;
    JSValue r2 = JS_Eval(ctx,
                         "(function(){ const b = { flag: 1 }; let c = 0; "
                         "do { c++; } while (b.flag); return c; })()",
                         sizeof("(function(){ const b = { flag: 1 }; let c = 0; "
                                "do { c++; } while (b.flag); return c; })()") -
                             1,
                         "borrowed_br_interrupt.js", JS_EVAL_TYPE_GLOBAL);
    assert(JS_IsException(r2));
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_SetInterruptHandler(rt, NULL, NULL);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_ic_binding_list_and_proto_eviction(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx1 = JS_NewContext(rt);
    JSContext *ctx2 = JS_NewContext(rt);
    assert(ctx1 != NULL && ctx2 != NULL);

    /* 1. Multi-realm global binding cell isolation & repeated re-arm/invalidation */
    const char *realm_src =
        "globalThis.gA = 10; globalThis.gB = 20;\n"
        "function readGlobals() { return gA + gB; }\n"
        "let acc = 0;\n"
        "for (let i = 0; i < 32; i++) acc += readGlobals();\n"
        "if (acc !== 960) throw new Error('initial=' + acc);\n"
        "for (let i = 0; i < 64; i++) {\n"
        "  globalThis['dyn_' + i] = i;\n"
        "  if (readGlobals() !== 30) throw new Error('mid=' + i);\n"
        "}\n"
        "Object.defineProperty(globalThis, 'gA', { get() { return 100; }, configurable: true });\n"
        "if (readGlobals() !== 120) throw new Error('getter=' + readGlobals());\n"
        "120;\n";
    assert(eval_int32(ctx1, realm_src, "binding_realm1.js") == 120);
    assert(eval_int32(ctx2, realm_src, "binding_realm2.js") == 120);

    /* Mutate ctx1 globals again and verify ctx2 binding cells stay exact */
    assert(eval_int32(ctx1, "globalThis.extra1 = 1; readGlobals();", "binding_realm1_mut.js") ==
           120);
    assert(eval_int32(ctx2, "gB = 5; readGlobals();", "binding_realm2_check.js") == 105);

    /* 2. Hot-toggle binding_cell OFF -> allocate slab (bind_cap == 0) -> ON -> linear fallback */
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.binding_cell = QJS_TURBO_OFF;
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    const char *toggle_src = "globalThis.tVal = 7;\n"
                             "function readToggle(o) { return o.x + tVal; }\n"
                             "const to = { x: 3 };\n"
                             "if (readToggle(to) !== 10) throw new Error('off');\n"
                             "10;\n";
    assert(eval_int32(ctx1, toggle_src, "binding_toggle_off.js") == 10);
    opts.binding_cell = QJS_TURBO_ON;
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    const char *toggle_on_src =
        "if (readToggle(to) !== 10) throw new Error('on1');\n"
        "if (readToggle(to) !== 10) throw new Error('on2');\n"
        "Object.defineProperty(globalThis, 'tVal', { get() { return 50; }, configurable: true });\n"
        "if (readToggle(to) !== 53) throw new Error('on_getter');\n"
        "53;\n";
    assert(eval_int32(ctx1, toggle_on_src, "binding_toggle_on.js") == 53);

    /* 3. Cross-realm function surviving context teardown (js_property_ic_context_free) */
    JSValue fn1 = JS_Eval(ctx1, "readGlobals", 11, "export_fn1.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(fn1));
    JSValue g2 = JS_GetGlobalObject(ctx2);
    assert(JS_SetPropertyStr(ctx2, g2, "foreignRead", fn1) >= 0);
    JS_FreeValue(ctx2, g2);
    JS_FreeContext(ctx1);
    assert(eval_int32(ctx2, "foreignRead();", "call_after_ctx1_free.js") == 120);

    /* 4. Prototype eviction: both >16 ways on one prototype (fallback path) and untouched protos */
    const char *proto_src =
        "function makeReaders(n) {\n"
        "  const fns = [];\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    fns.push(new Function('o', 'return o.p0 + o.p1 + ' + i + ';'));\n"
        "  }\n"
        "  return fns;\n"
        "}\n"
        "const readers = makeReaders(24);\n"
        "let total = 0;\n"
        "{\n"
        "  const sharedProto = { p0: 1, p1: 2 };\n"
        "  const inst = Object.create(sharedProto);\n"
        "  for (let i = 0; i < readers.length; i++) total += readers[i](inst);\n"
        "  /* Also create and drop many untouched prototypes (JS_TURBO_OBJ_IC_PROTO == 0) */\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    const u = { k: i };\n"
        "    Object.create(u);\n"
        "  }\n"
        "}\n"
        "total;\n";
    assert(eval_int32(ctx2, proto_src, "proto_evict_24.js") == 24 * 3 + (23 * 24) / 2);
    JS_RunGC(rt);
    /* Verify readers still work cleanly on a fresh prototype after eviction */
    assert(eval_int32(ctx2, "const np = { p0: 10, p1: 20 }; readers[0](Object.create(np));",
                      "proto_evict_reuse.js") == 30);

    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static int af_interrupt_immediate(JSContext *ctx, void *opaque)
{
    int *fired = (int *)opaque;
    (void)ctx;
    if (fired)
        (*fired)++;
    return 1;
}

static JSValue af_always_false_pred(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_FALSE;
}

static void test_array_find_interrupt_and_root_straightline(void)
{
    F4TrackAlloc st = {0};
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* 1. js_array_find double-free regression: C predicate ensures js_poll_interrupts
     * fires inside js_array_find after a previous iteration freed a refcount-1 val. */
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue pred = JS_NewCFunction(ctx, af_always_false_pred, "pred", 3);
    assert(!JS_IsException(pred));
    assert(JS_SetPropertyStr(ctx, global, "__af_pred", pred) >= 0);
    JS_FreeValue(ctx, global);

    const char *setup = "globalThis.__af_proxy = new Proxy({ length: 12000 }, {\n"
                        "  get(t, p) { return p === 'length' ? 12000 : { k: String(p) }; }\n"
                        "});\n"
                        "1;\n";
    assert(eval_int32(ctx, setup, "af_setup.js") == 1);

    const char *methods[4] = {
        "Array.prototype.find.call(__af_proxy, __af_pred);",
        "Array.prototype.findIndex.call(__af_proxy, __af_pred);",
        "Array.prototype.findLast.call(__af_proxy, __af_pred);",
        "Array.prototype.findLastIndex.call(__af_proxy, __af_pred);",
    };
    for (int i = 0; i < 4; i++) {
        int fired = 0;
        JS_SetInterruptHandler(rt, af_interrupt_immediate, &fired);
        JSValue r =
            JS_Eval(ctx, methods[i], strlen(methods[i]), "af_interrupt.js", JS_EVAL_TYPE_GLOBAL);
        JS_SetInterruptHandler(rt, NULL, NULL);
        assert(JS_IsException(r));
        assert(fired >= 1);
        JS_FreeValue(ctx, JS_GetException(ctx));
    }

    /* 2. Public JS_Call straightline closure filter + loopy closure parity. */
    const char *sl_src =
        "function makeStraight(base) {\n"
        "  function helper(x) { return x + base; }\n"
        "  return function(a, b) { return helper(a) + helper(b); };\n"
        "}\n"
        "function makeLoop(base) {\n"
        "  return function(n) {\n"
        "    let s = base;\n"
        "    for (let i = 0; i < n; i++) s += i;\n"
        "    return s;\n"
        "  };\n"
        "}\n"
        "function makeThrowing(tag) {\n"
        "  return function(x) { if (x < 0) throw new Error(tag); return x + 1; };\n"
        "}\n"
        "globalThis.__sl_fn = makeStraight(10);\n"
        "globalThis.__loop_fn = makeLoop(5);\n"
        "globalThis.__throw_fn = makeThrowing('boom');\n"
        "1;\n";
    assert(eval_int32(ctx, sl_src, "root_straightline.js") == 1);

    global = JS_GetGlobalObject(ctx);
    JSValue sl_fn = JS_GetPropertyStr(ctx, global, "__sl_fn");
    JSValue loop_fn = JS_GetPropertyStr(ctx, global, "__loop_fn");
    JSValue throw_fn = JS_GetPropertyStr(ctx, global, "__throw_fn");
    JS_FreeValue(ctx, global);

    for (int i = 0; i < 32; i++) {
        JSValue args[2] = {JS_NewInt32(ctx, i), JS_NewInt32(ctx, i + 1)};
        JSValue r = JS_Call(ctx, sl_fn, JS_UNDEFINED, 2, args);
        assert(!JS_IsException(r));
        int32_t v = 0;
        assert(JS_ToInt32(ctx, &v, r) == 0 && v == 2 * i + 21);
        JS_FreeValue(ctx, r);

        JSValue larg[1] = {JS_NewInt32(ctx, 10)};
        JSValue lr = JS_Call(ctx, loop_fn, JS_UNDEFINED, 1, larg);
        assert(!JS_IsException(lr));
        assert(JS_ToInt32(ctx, &v, lr) == 0 && v == 50);
        JS_FreeValue(ctx, lr);
    }

    JSValue neg[1] = {JS_NewInt32(ctx, -1)};
    JSValue tr = JS_Call(ctx, throw_fn, JS_UNDEFINED, 1, neg);
    assert(JS_IsException(tr));
    JS_FreeValue(ctx, JS_GetException(ctx));

    /* 3. Zero-closure straightline mutator, template/method helper call tree,
     * self-recursive guard, and read-only leaf IC warm-up parity. */
    const char *sl_ext_src =
        "globalThis.__presses = 0;\n"
        "globalThis.__press_mutator = () => globalThis.__presses++;\n"
        "const __PHOTOS = { a: 'imgA', b: 'imgB' };\n"
        "function __photoUrl(name, size = 'medium') {\n"
        "  return `https://example.test/${__PHOTOS[name]}?s=${size}`;\n"
        "}\n"
        "function __compact(n) {\n"
        "  return n >= 1000 ? `${(n / 1000).toFixed(1)}k` : String(n);\n"
        "}\n"
        "function __fibRec(n) {\n"
        "  return n < 2 ? n : __fibRec(n - 1) + __fibRec(n - 2);\n"
        "}\n"
        "const __fibClosure = (() => {\n"
        "  const f = (n) => (n < 2 ? n : f(n - 1) + f(n - 2));\n"
        "  return f;\n"
        "})();\n"
        "globalThis.__row_thunk = (() => {\n"
        "  let cur = { id: 0, name: 'a', views: 1500 };\n"
        "  return (id, views) => {\n"
        "    cur.id = id;\n"
        "    cur.views = views;\n"
        "    return `${__photoUrl(cur.name, 'small')}|${__compact(cur.views)}`;\n"
        "  };\n"
        "})();\n"
        "globalThis.__read_field_leaf = (o) => o.x;\n"
        "globalThis.__loop_mutator = (n) => {\n"
        "  const f = globalThis.__press_mutator;\n"
        "  let last = 0;\n"
        "  for (let i = 0; i < n; i++) last = f();\n"
        "  return last;\n"
        "};\n"
        "globalThis.__fib_check = () => __fibRec(12) + __fibClosure(12);\n"
        "globalThis.__leaf_obj = { x: 77 };\n"
        "1;\n";
    assert(eval_int32(ctx, sl_ext_src, "root_straightline_ext.js") == 1);

    global = JS_GetGlobalObject(ctx);
    JSValue press_fn = JS_GetPropertyStr(ctx, global, "__press_mutator");
    JSValue row_thunk = JS_GetPropertyStr(ctx, global, "__row_thunk");
    JSValue leaf_fn = JS_GetPropertyStr(ctx, global, "__read_field_leaf");
    JSValue leaf_obj = JS_GetPropertyStr(ctx, global, "__leaf_obj");
    JSValue loop_mut = JS_GetPropertyStr(ctx, global, "__loop_mutator");
    JSValue fib_check = JS_GetPropertyStr(ctx, global, "__fib_check");
    JS_FreeValue(ctx, global);

    for (int i = 0; i < 32; i++) {
        JSValue pr = JS_Call(ctx, press_fn, JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(pr));
        int32_t pv = -1;
        assert(JS_ToInt32(ctx, &pv, pr) == 0 && pv == i);
        JS_FreeValue(ctx, pr);

        JSValue rargs[2] = {JS_NewInt32(ctx, i), JS_NewInt32(ctx, (i & 1) ? 2500 : 420)};
        JSValue rr = JS_Call(ctx, row_thunk, JS_UNDEFINED, 2, rargs);
        assert(!JS_IsException(rr));
        const char *rs = JS_ToCString(ctx, rr);
        assert(rs != NULL);
        const char *want = (i & 1) ? "https://example.test/imgA?s=small|2.5k"
                                   : "https://example.test/imgA?s=small|420";
        assert(strcmp(rs, want) == 0);
        JS_FreeCString(ctx, rs);
        JS_FreeValue(ctx, rr);

        JSValue lr = JS_Call(ctx, leaf_fn, JS_UNDEFINED, 1, &leaf_obj);
        assert(!JS_IsException(lr));
        int32_t lv = 0;
        assert(JS_ToInt32(ctx, &lv, lr) == 0 && lv == 77);
        JS_FreeValue(ctx, lr);
    }

    /* Non-poisoning check: calling mutator from a native JS loop after C root calls. */
    JSValue lcnt = JS_NewInt32(ctx, 100);
    JSValue lres = JS_Call(ctx, loop_mut, JS_UNDEFINED, 1, &lcnt);
    assert(!JS_IsException(lres));
    int32_t last_press = 0;
    assert(JS_ToInt32(ctx, &last_press, lres) == 0 && last_press == 131);
    JS_FreeValue(ctx, lres);

    /* Self-recursive functions stay correct across both global and closure bindings. */
    JSValue fres = JS_Call(ctx, fib_check, JS_UNDEFINED, 0, NULL);
    assert(!JS_IsException(fres));
    int32_t fval = 0;
    assert(JS_ToInt32(ctx, &fval, fres) == 0 && fval == 288);
    JS_FreeValue(ctx, fres);

    JS_FreeValue(ctx, press_fn);
    JS_FreeValue(ctx, row_thunk);
    JS_FreeValue(ctx, leaf_fn);
    JS_FreeValue(ctx, leaf_obj);
    JS_FreeValue(ctx, loop_mut);
    JS_FreeValue(ctx, fib_check);

    /* 4. Small-heap startup growth (< 1 MiB) still reclaims cycles cleanly under Hybrid GC. */
    const char *small_gc_src = "(() => {\n"
                               "  function makeCycle() {\n"
                               "    const a = { tag: 'small-cycle' };\n"
                               "    const b = { peer: a };\n"
                               "    a.peer = b;\n"
                               "    return new WeakRef(a);\n"
                               "  }\n"
                               "  const wr = makeCycle();\n"
                               "  for (let i = 0; i < 4000; i++) {\n"
                               "    const x = { i, s: 'k' + i };\n"
                               "    const y = { x };\n"
                               "    x.y = y;\n"
                               "  }\n"
                               "  return wr.deref() === undefined ? 1 : 0;\n"
                               "})();\n";
    assert(eval_int32(ctx, small_gc_src, "small_heap_hybrid_gc.js") == 1);

    JS_FreeValue(ctx, sl_fn);
    JS_FreeValue(ctx, loop_fn);
    JS_FreeValue(ctx, throw_fn);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_purge_reclaims_rt_fast_cache_slots(void)
{
    F4TrackAlloc st = {0};
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.property_ic_warmup = 1000; /* Prevent IC slab / mega-cache allocation. */
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);

    /* Populate lazy fast_cache_slots[] (string-key / string-atom / ctor / instanceof)
     * while property_ic_slab_count == 0 and property_ic_mega_cache == NULL. */
    const char *setup = "globalThis.__fc_probe = function(n) {\n"
                        "  const o = { a: 1, b: 2 };\n"
                        "  const k = 'k_' + n;\n"
                        "  o[k] = n + 3;\n"
                        "  const d = new Date(1700000000000 + n);\n"
                        "  return (d instanceof Date) ? o[k] : -1;\n"
                        "};\n"
                        "__fc_probe(0);\n";
    assert(eval_int32(ctx, setup, "fast_cache_purge_setup.js") == 3);

    JS_RunGC(rt);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.property_ic_slab_count == 0 && info.property_ic_bytes == 0);
    size_t before_purge = st.live_bytes;

    (void)JS_PurgePropertyIC(rt);
    JS_RunGC(rt);
    size_t after_purge = st.live_bytes;
    if (info.property_ic_compiled && info.property_ic_enabled)
        assert(before_purge > after_purge && (before_purge - after_purge) >= 4096u);
    assert(JS_PurgePropertyIC(rt) == 0);

    /* Re-run and re-purge: idle live bytes must return to exact after_purge baseline. */
    for (int i = 0; i < 4; i++)
        assert(eval_int32(ctx, "__fc_probe(0);", "fast_cache_purge_step.js") == 3);

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_RunGC(rt);
    assert(st.live_bytes == after_purge);
    assert(JS_PurgePropertyIC(rt) == 0);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_qlzy_release_cb(void *opaque, const uint8_t *buf, size_t len)
{
    int *called = (int *)opaque;
    if (called && buf && len > 0)
        (*called)++;
}

/* Re-serialization materializes the lazy body without running it. */
static void check_lazy_regexp_rejection(JSContext *ctx, const uint8_t *buf, size_t len,
                                        const char *reason)
{
    int released = 0;
    JSValue root = QJS_ReadLazyBytecode(ctx, buf, len, test_qlzy_release_cb, &released, 0);
    assert(!JS_IsException(root));
    size_t size = 0;
    uint8_t *copy = QJS_WriteLazyBytecode(ctx, &size, root, 0);
    assert(copy == NULL && JS_HasException(ctx));
    JSValue exc = JS_GetException(ctx);
    const char *message = JS_ToCString(ctx, exc);
    assert(message && strstr(message, reason));
    JS_FreeCString(ctx, message);
    JS_FreeValue(ctx, exc);
    JS_FreeValue(ctx, root);
    assert(released == 1);
}

static void test_lazy_regexp_constants(JSContext *ctx)
{
    /* Keep one valid regexp in the pool while checking a different slot. */
    const char src[] = "[/aa/, /bb/]";
    JSValue compiled = JS_Eval(ctx, src, sizeof(src) - 1, "regexp.js", JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(compiled));
    size_t len = 0;
    uint8_t *buf = QJS_WriteLazyBytecode(ctx, &len, compiled,
                                         JS_WRITE_OBJ_STRIP_DEBUG | JS_WRITE_OBJ_STRIP_SOURCE);
    JS_FreeValue(ctx, compiled);
    assert(buf);

    /* Locate the short pattern and its bytecode by their writer-emitted tags. */
    enum { CP_STRING = 6, CP_REGEXP_BC = 7 };
    const uint8_t pattern[] = {CP_STRING, 2 << 1, 'b', 'b', CP_REGEXP_BC};
    size_t pos = 0;
    while (pos + sizeof(pattern) < len && memcmp(buf + pos, pattern, sizeof(pattern)) != 0)
        pos++;
    pos += sizeof(pattern);
    assert(pos < len);
    uint8_t size = buf[pos];
    assert(size > 0 && size < 64);

    buf[pos] = 0;
    check_lazy_regexp_rejection(ctx, buf, len, "invalid lazy regexp bytecode length");

    /* Preserve the bytes but give the slot the ordinary narrow string encoding. */
    buf[pos - 1] = CP_STRING;
    buf[pos] = (uint8_t)(size << 1);
    check_lazy_regexp_rejection(ctx, buf, len, "invalid lazy regexp constant");

    buf[pos - 1] = CP_REGEXP_BC;
    buf[pos] = size;
    JSValue root = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_BYTECODE);
    js_free(ctx, buf);
    assert(!JS_IsException(root));
    JSValue value = JS_EvalFunction(ctx, root);
    assert(JS_IsArray(value));
    JS_FreeValue(ctx, value);

    /* Force OP_push_const rather than OP_push_const8 for the final regexp. */
    char wide[4096] = "[";
    size_t used = 1;
    for (int i = 0; i < 260; i++) {
        int n = snprintf(wide + used, sizeof(wide) - used, "'item%d',", i);
        assert(n > 0 && (size_t)n < sizeof(wide) - used);
        used += (size_t)n;
    }
    snprintf(wide + used, sizeof(wide) - used, "/end/][260].test('end')");
    compiled = JS_Eval(ctx, wide, strlen(wide), "wide.js", JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(compiled));
    buf = QJS_WriteLazyBytecode(ctx, &len, compiled, 0);
    JS_FreeValue(ctx, compiled);
    assert(buf);
    root = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_BYTECODE);
    js_free(ctx, buf);
    assert(!JS_IsException(root));
    value = JS_EvalFunction(ctx, root);
    assert(JS_IsBool(value) && JS_ToBool(ctx, value) == 1);
    JS_FreeValue(ctx, value);
}

static void test_lazy_bytecode_roundtrip_and_execution(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    test_lazy_regexp_constants(ctx);

    const char *src = "(function() {\n"
                      "  function deadColdHelper(x) { return x * 999 + 'never_called'; }\n"
                      "  function restSpread(...xs) { return Math.max(10, ...xs); }\n"
                      "  function makeAdder(base) { let s = 1; return (y) => base + s + y - 1; }\n"
                      "  const box = { _v: 7, get v() { return this._v + 5; } };\n"
                      "  async function asyncStep(a) { return (await a) + 3; }\n"
                      "  globalThis.__qlzy_run = function() {\n"
                      "    const add4 = makeAdder(4);\n"
                      "    let acc = 0;\n"
                      "    for (let i = 0; i < 8; i++) {\n"
                      "      const o = {};\n"
                      "      o['k1'] = restSpread(i, add4(i));\n"
                      "      o['k2'] = box.v;\n"
                      "      const c = { ...o, ['k3']: i + 1 };\n"
                      "      acc += c.k1 + c.k2 + c.k3;\n"
                      "    }\n"
                      "    return acc;\n"
                      "  };\n"
                      "  globalThis.__qlzy_async = asyncStep;\n"
                      "  globalThis.__qlzy_dead = deadColdHelper;\n"
                      "})();\n";

    JSValue compiled =
        JS_Eval(ctx, src, strlen(src), "qlzy_roundtrip.js", JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(compiled));
    size_t qlzy_len = 0;
    uint8_t *qlzy_buf = QJS_WriteLazyBytecode(ctx, &qlzy_len, compiled, 0);
    assert(qlzy_buf != NULL && qlzy_len > 32);
    assert(qlzy_buf[0] == 'Q' && qlzy_buf[1] == 'B' && qlzy_buf[2] == 'C' && qlzy_buf[3] == '\0');

    /* Unified .qbc compatibility:
     * 1) JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY) emits QBC v2 ('QBC\0').
     * 2) Standard JS_ReadObject(..., JS_READ_OBJ_BYTECODE) transparently reads QBC v2 with an
     *    owned copy (caller may free buffer immediately) while keeping lazy materialization.
     * 3) JS_ReadObject(..., 0) without JS_READ_OBJ_BYTECODE must still reject QBC v2.
     * 4) QJS_ReadLazyBytecode() transparently loads legacy .qbc blobs and invokes release_fn once.
     * 5) JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY) on non-function objects
     *    falls through to standard wire format cleanly. */
    {
        size_t flag_qbc_len = 0;
        uint8_t *flag_qbc = JS_WriteObject(ctx, &flag_qbc_len, compiled,
                                           JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
        assert(flag_qbc != NULL && flag_qbc_len > 32);
        assert(flag_qbc[0] == 'Q' && flag_qbc[1] == 'B' && flag_qbc[2] == 'C' &&
               flag_qbc[3] == '\0');

        size_t legacy_qbc_len = 0;
        uint8_t *legacy_qbc = JS_WriteObject(ctx, &legacy_qbc_len, compiled, JS_WRITE_OBJ_BYTECODE);
        assert(legacy_qbc != NULL && legacy_qbc_len > 16);
        assert(legacy_qbc[0] != 'Q');

        JSRuntime *rt_compat = JS_NewRuntime();
        JSContext *ctx_compat = JS_NewContext(rt_compat);

        /* Security boundary: JS_ReadObject without JS_READ_OBJ_BYTECODE must reject QBC v2. */
        JSValue rejected = JS_ReadObject(ctx_compat, flag_qbc, flag_qbc_len, 0);
        assert(JS_IsException(rejected) && JS_HasException(ctx_compat));
        JS_FreeValue(ctx_compat, JS_GetException(ctx_compat));

        /* Transparent QBC v2 read via standard JS_ReadObject; immediately free caller's buffer. */
        uint8_t *tmp_qbc = (uint8_t *)malloc(flag_qbc_len);
        assert(tmp_qbc != NULL);
        memcpy(tmp_qbc, flag_qbc, flag_qbc_len);
        JSValue loaded = JS_ReadObject(ctx_compat, tmp_qbc, flag_qbc_len, JS_READ_OBJ_BYTECODE);
        free(tmp_qbc);
        assert(!JS_IsException(loaded));
        JSValue ev_compat = JS_EvalFunction(ctx_compat, loaded);
        assert(!JS_IsException(ev_compat));
        JS_FreeValue(ctx_compat, ev_compat);
        QJSLazyBytecodeStats st_compat = {0};
        QJS_GetLazyBytecodeStats(rt_compat, &st_compat);
        assert(st_compat.funcs_total >= 7u && st_compat.funcs_materialized < st_compat.funcs_total);
        assert(eval_int32(ctx_compat, "__qlzy_run()", "qbc_std_read.js") == 213);
        JS_FreeContext(ctx_compat);
        JS_FreeRuntime(rt_compat);

        /* Reverse compatibility: QJS_ReadLazyBytecode reads legacy .qbc and fires release_fn. */
        JSRuntime *rt_leg = JS_NewRuntime();
        JSContext *ctx_leg = JS_NewContext(rt_leg);
        int leg_released = 0;
        JSValue leg_fn = QJS_ReadLazyBytecode(ctx_leg, legacy_qbc, legacy_qbc_len,
                                              test_qlzy_release_cb, &leg_released, 0);
        assert(!JS_IsException(leg_fn) && leg_released == 1);
        JSValue ev_leg = JS_EvalFunction(ctx_leg, leg_fn);
        assert(!JS_IsException(ev_leg));
        JS_FreeValue(ctx_leg, ev_leg);
        assert(eval_int32(ctx_leg, "__qlzy_run()", "qbc_legacy_via_lazy.js") == 213);
        JS_FreeContext(ctx_leg);
        JS_FreeRuntime(rt_leg);

        /* Non-function object with QJS_WRITE_OBJ_LAZY falls through to standard wire format. */
        JSValue plain_obj = eval_val(ctx, "({ a: 42, b: 'ok' })", "qbc_plain_obj.js");
        size_t obj_len = 0;
        uint8_t *obj_buf =
            JS_WriteObject(ctx, &obj_len, plain_obj, JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
        assert(obj_buf != NULL && obj_len > 5 && obj_buf[0] != 'Q');
        JSValue obj_rt = JS_ReadObject(ctx, obj_buf, obj_len, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(obj_rt));
        JSValue a_prop = JS_GetPropertyStr(ctx, obj_rt, "a");
        int32_t a_val = 0;
        assert(JS_ToInt32(ctx, &a_val, a_prop) == 0 && a_val == 42);
        JS_FreeValue(ctx, a_prop);
        JS_FreeValue(ctx, obj_rt);
        JS_FreeValue(ctx, plain_obj);
        js_free(ctx, obj_buf);

        js_free(ctx, flag_qbc);
        js_free(ctx, legacy_qbc);
    }
    JS_FreeValue(ctx, compiled);

    /* Execute in a fresh runtime to verify cross-runtime lazy atom/function materialization. */
    JSRuntime *rt2 = JS_NewRuntime();
    assert(rt2 != NULL);
    JSContext *ctx2 = JS_NewContext(rt2);
    assert(ctx2 != NULL);

    int released = 0;
    uint8_t *owned_copy = (uint8_t *)malloc(qlzy_len);
    assert(owned_copy != NULL);
    memcpy(owned_copy, qlzy_buf, qlzy_len);
    js_free(ctx, qlzy_buf);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

    QJS_BeginStartupGCWindow(rt2, 8u * 1024u * 1024u);
    JSValue root_fn =
        QJS_ReadLazyBytecode(ctx2, owned_copy, qlzy_len, test_qlzy_release_cb, &released, 0);
    assert(!JS_IsException(root_fn));
    JSValue eval_res = JS_EvalFunction(ctx2, root_fn);
    assert(!JS_IsException(eval_res));
    JS_FreeValue(ctx2, eval_res);
    QJS_EndStartupGCWindow(rt2);

    QJSLazyBytecodeStats st_boot = {0};
    QJS_GetLazyBytecodeStats(rt2, &st_boot);
    assert(st_boot.funcs_total >= 7u);
    /* Uncalled closures (__qlzy_run, deadColdHelper, asyncStep, etc.) must remain lazy at boot! */
    assert(st_boot.funcs_materialized < st_boot.funcs_total);
    assert(released == 0);

    /* Expected sum over i=0..7: k1 = max(10, i, i+4) = [10,10,10,10,10,10,10,11] (sum=81),
     * k2 = 12 * 8 = 96, k3 = sum(1..8) = 36 => total = 213. */
    assert(eval_int32(ctx2, "__qlzy_run()", "qlzy_call.js") == 213);
    assert(eval_int32(ctx2, "let r = 0; __qlzy_async(9).then(v => { r = v; }); r;",
                      "qlzy_async_start.js") == 0);
    JSContext *pctx = NULL;
    while (JS_ExecutePendingJob(rt2, &pctx) > 0) {}
    QJSLazyBytecodeStats st_after = {0};
    QJS_GetLazyBytecodeStats(rt2, &st_after);
    /* deadColdHelper was never called, so materialized count must still be < funcs_total! */
    assert(st_after.funcs_materialized < st_after.funcs_total);

    /* Gate A-5: [].map(lazy_fn) must not prematurely materialize uncalled lazy_fn. */
    uint32_t mat_before_map = st_after.funcs_materialized;
    assert(eval_int32(ctx2, "[].map(__qlzy_dead).length", "qlzy_empty_map.js") == 0);
    QJSLazyBytecodeStats st_after_map = {0};
    QJS_GetLazyBytecodeStats(rt2, &st_after_map);
    assert(st_after_map.funcs_materialized == mat_before_map);
    assert(!JS_HasException(ctx2));

    /* Gate A-4: re-serializing an unmaterialized lazy stub (via QJS_WriteLazyBytecode and
     * JS_WriteObject) must materialize it instead of emitting a 0-byte empty function body. */
    {
        JSValue root2 = QJS_ReadLazyBytecode(ctx2, owned_copy, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(root2));
        size_t qlzy2_len = 0;
        uint8_t *qlzy2 = QJS_WriteLazyBytecode(ctx2, &qlzy2_len, root2, 0);
        assert(qlzy2 != NULL && qlzy2_len >= qlzy_len / 2u);
        size_t qbc_len = 0;
        uint8_t *qbc = JS_WriteObject(ctx2, &qbc_len, root2, JS_WRITE_OBJ_BYTECODE);
        assert(qbc != NULL && qbc_len > 64);
        JS_FreeValue(ctx2, root2);

        JSRuntime *rt3 = JS_NewRuntime();
        JSContext *ctx3 = JS_NewContext(rt3);
        JSValue r_qlzy2 = QJS_ReadLazyBytecode(ctx3, qlzy2, qlzy2_len, NULL, NULL, 0);
        assert(!JS_IsException(r_qlzy2));
        JSValue ev2 = JS_EvalFunction(ctx3, r_qlzy2);
        assert(!JS_IsException(ev2));
        JS_FreeValue(ctx3, ev2);
        assert(eval_int32(ctx3, "__qlzy_run()", "qlzy_reserialize.js") == 213);
        assert(eval_int32(ctx3, "__qlzy_dead(2).length", "qlzy_dead_reserialize.js") == 16);
        JS_FreeContext(ctx3);
        JS_FreeRuntime(rt3);

        JSRuntime *rt4 = JS_NewRuntime();
        JSContext *ctx4 = JS_NewContext(rt4);
        JSValue r_qbc = JS_ReadObject(ctx4, qbc, qbc_len, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(r_qbc));
        JSValue ev3 = JS_EvalFunction(ctx4, r_qbc);
        assert(!JS_IsException(ev3));
        JS_FreeValue(ctx4, ev3);
        assert(eval_int32(ctx4, "__qlzy_run()", "qbc_reserialize.js") == 213);
        assert(eval_int32(ctx4, "__qlzy_dead(2).length", "qbc_dead_reserialize.js") == 16);
        JS_FreeContext(ctx4);
        JS_FreeRuntime(rt4);

        js_free(ctx2, qlzy2);
        js_free(ctx2, qbc);
    }

    /* Gate A-3: corrupt body with bc_len == 0 or QLZY_CP_REGEXP_BC rlen == 0xffffffff must fail
     * cleanly with JS_IsException && JS_HasException and zero UAF under ENABLE_DUMPS. */
    {
        uint32_t func_count = (uint32_t)owned_copy[20] | ((uint32_t)owned_copy[21] << 8) |
                              ((uint32_t)owned_copy[22] << 16) | ((uint32_t)owned_copy[23] << 24);
        uint32_t func_dir_off = (uint32_t)owned_copy[24] | ((uint32_t)owned_copy[25] << 8) |
                                ((uint32_t)owned_copy[26] << 16) | ((uint32_t)owned_copy[27] << 24);
        assert(func_count >= 2u);
        uint32_t f1_body_off = (uint32_t)owned_copy[func_dir_off + 16u + 8u] |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 9u] << 8) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 10u] << 16) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 11u] << 24);
        uint32_t f1_body_len = (uint32_t)owned_copy[func_dir_off + 16u + 12u] |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 13u] << 8) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 14u] << 16) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 15u] << 24);
        assert(f1_body_len >= 12u);

        /* Case A-3a: cpool_count = 1, bc_len = 0 */
        uint8_t *corrupt_bc0 = (uint8_t *)malloc(qlzy_len);
        assert(corrupt_bc0 != NULL);
        memcpy(corrupt_bc0, owned_copy, qlzy_len);
        corrupt_bc0[f1_body_off + 0] = 0; /* arg_count */
        corrupt_bc0[f1_body_off + 1] = 0; /* var_count */
        corrupt_bc0[f1_body_off + 2] = 1; /* stack_size */
        corrupt_bc0[f1_body_off + 3] = 0; /* var_ref_count */
        corrupt_bc0[f1_body_off + 4] = 1; /* cpool_count */
        corrupt_bc0[f1_body_off + 5] = 0; /* bc_len == 0 (invalid!) */
        corrupt_bc0[f1_body_off + 6] = 0; /* local_count */
        /* Function 1 is the immediately-invoked IIFE; corrupting it must fail cleanly during
         * JS_EvalFunction with JS_IsException && JS_HasException (no SEGV / no silent empty exc). */
        JSRuntime *rtc = JS_NewRuntime();
        JSContext *ctxc = JS_NewContext(rtc);
        JSValue r0 = QJS_ReadLazyBytecode(ctxc, corrupt_bc0, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(r0));
        JSValue evc = JS_EvalFunction(ctxc, r0);
        assert(JS_IsException(evc) && JS_HasException(ctxc));
        JS_FreeValue(ctxc, JS_GetException(ctxc));
        JS_FreeContext(ctxc);
        JS_FreeRuntime(rtc);
        free(corrupt_bc0);

        /* Case A-3b: QLZY_CP_REGEXP_BC with rlen = 0xffffffff (negative cast UB / OOM). */
        uint8_t *corrupt_re = (uint8_t *)malloc(qlzy_len);
        assert(corrupt_re != NULL);
        memcpy(corrupt_re, owned_copy, qlzy_len);
        corrupt_re[f1_body_off + 0] = 0;    /* arg_count */
        corrupt_re[f1_body_off + 1] = 0;    /* var_count */
        corrupt_re[f1_body_off + 2] = 1;    /* stack_size */
        corrupt_re[f1_body_off + 3] = 0;    /* var_ref_count */
        corrupt_re[f1_body_off + 4] = 1;    /* cpool_count */
        corrupt_re[f1_body_off + 5] = 1;    /* bc_len */
        corrupt_re[f1_body_off + 6] = 0;    /* local_count */
        corrupt_re[f1_body_off + 7] = 7;    /* QLZY_CP_REGEXP_BC */
        corrupt_re[f1_body_off + 8] = 0xff; /* LEB128 0xffffffff */
        corrupt_re[f1_body_off + 9] = 0xff;
        corrupt_re[f1_body_off + 10] = 0xff;
        corrupt_re[f1_body_off + 11] = 0xff;
        corrupt_re[f1_body_off + 12] = 0x0f;
        JSRuntime *rtr = JS_NewRuntime();
        JSContext *ctxr = JS_NewContext(rtr);
        JSValue rr = QJS_ReadLazyBytecode(ctxr, corrupt_re, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(rr));
        JSValue evr = JS_EvalFunction(ctxr, rr);
        assert(JS_IsException(evr) && JS_HasException(ctxr));
        JS_FreeValue(ctxr, JS_GetException(ctxr));
        JS_FreeContext(ctxr);
        JS_FreeRuntime(rtr);
        free(corrupt_re);

        /* Case A-3c: QLZY_CP_REGEXP_BC allocates a valid JSString then fails lre_prepare_bytecode
         * (exercises ENABLE_DUMPS rt->string_list unlinking on JS_FreeValue cleanup). */
        uint8_t *corrupt_re2 = (uint8_t *)malloc(qlzy_len);
        assert(corrupt_re2 != NULL);
        memcpy(corrupt_re2, owned_copy, qlzy_len);
        corrupt_re2[f1_body_off + 0] = 0; /* arg_count */
        corrupt_re2[f1_body_off + 1] = 0; /* var_count */
        corrupt_re2[f1_body_off + 2] = 1; /* stack_size */
        corrupt_re2[f1_body_off + 3] = 0; /* var_ref_count */
        corrupt_re2[f1_body_off + 4] = 1; /* cpool_count */
        corrupt_re2[f1_body_off + 5] = 1; /* bc_len */
        corrupt_re2[f1_body_off + 6] = 0; /* local_count */
        corrupt_re2[f1_body_off + 7] = 7; /* QLZY_CP_REGEXP_BC */
        corrupt_re2[f1_body_off + 8] = 2; /* rlen = 2 (< RE_HEADER_LEN -> fails lre_prepare) */
        corrupt_re2[f1_body_off + 9] = 0;
        corrupt_re2[f1_body_off + 10] = 0;
        JSRuntime *rtr2 = JS_NewRuntime();
        JSContext *ctxr2 = JS_NewContext(rtr2);
        JSValue rr2 = QJS_ReadLazyBytecode(ctxr2, corrupt_re2, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(rr2));
        JSValue evr2 = JS_EvalFunction(ctxr2, rr2);
        assert(JS_IsException(evr2) && JS_HasException(ctxr2));
        JS_FreeValue(ctxr2, JS_GetException(ctxr2));
        JS_FreeContext(ctxr2);
        JS_FreeRuntime(rtr2);
        free(corrupt_re2);
    }

    /* Corrupt truncated buffer and obsolete QLZY magic must reject cleanly and invoke release_fn. */
    int bad_released = 0;
    uint8_t bad_buf[40] = {'Q', 'B', 'C', '\0', 2, 0, 0, 0};
    bad_buf[20] = 0xff;
    bad_buf[21] = 0xff;
    JSValue bad_fn = QJS_ReadLazyBytecode(ctx2, bad_buf, sizeof(bad_buf), test_qlzy_release_cb,
                                          &bad_released, 0);
    assert(JS_IsException(bad_fn) && bad_released == 1);
    JS_FreeValue(ctx2, JS_GetException(ctx2));

    int bad_magic_released = 0;
    uint8_t old_magic[40] = {'Q', 'L', 'Z', 'Y', 2, 0, 0, 0};
    JSValue bad_magic_fn = QJS_ReadLazyBytecode(ctx2, old_magic, sizeof(old_magic),
                                                test_qlzy_release_cb, &bad_magic_released, 0);
    assert(JS_IsException(bad_magic_fn) && bad_magic_released == 1);
    JS_FreeValue(ctx2, JS_GetException(ctx2));

    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt2);
    assert(released == 1);
    free(owned_copy);
}
