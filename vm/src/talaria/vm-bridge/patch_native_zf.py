#!/usr/bin/env python3
"""
Cross-platform Zero-Frame + .qbc bit-14 hook patcher for QuickJS-Turbo.
Supports Linux (x86_64, aarch64), macOS (x86_64, arm64), Windows (win64 MSVC/clang-cl/MinGW),
and Portable C backends with zero sizeof(JSFunctionBytecode) growth (160B w/ TJIT, 144B untouched w/o TJIT).
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil


def sha256_file(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def replace_once(text: str, old: str, new: str, label: str, allow_two: bool = False) -> str:
    cnt = text.count(old)
    if cnt != 1 and not (allow_two and cnt in (1, 2, 3)):
        raise RuntimeError(f"[Talaria ZF {label}] Expected 1 occurrence, found {cnt}")
    return text.replace(old, new) if allow_two else text.replace(old, new, 1)


def patch_foundation_c(fnd_path: Path, backend: str) -> bool:
    src = fnd_path.read_text(encoding="utf-8")
    has_tjit = "struct TJitCode *tjit_code;" in src
    if "QJS_TALARIA_ZERO_FRAME" in src:
        return has_tjit

    emit_x86_tvm = backend in ("linux-x86_64", "macos-x86_64")
    hdr_defs = "#define QJS_TALARIA_ZERO_FRAME 1\n"
    if has_tjit:
        hdr_defs += "#define QJS_TALARIA_INLINE_BC 1\n"
    if emit_x86_tvm:
        hdr_defs += "#define QJS_TALARIA_X86_TVM_BRIDGE 1\n"
    src = hdr_defs + src

    common_decls = """#if defined(_MSC_VER) && !defined(__clang__)
# include <intrin.h>
# define TLR_THREAD_LOCAL __declspec(thread)
# define TLR_ALIGN64 __declspec(align(64))
# define TLR_NOINLINE __declspec(noinline)
# define TLR_UNUSED
# define TLR_HOT
# define TLR_HIDDEN
typedef volatile long tlr_atomic_i32;
typedef volatile __int64 tlr_atomic_u64;
static inline int tlr_atomic_xchg_i32(tlr_atomic_i32 *p, int v) { return (int)_InterlockedExchange(p, (long)v); }
static inline void tlr_atomic_store_i32(tlr_atomic_i32 *p, int v) { (void)_InterlockedExchange(p, (long)v); }
static inline uint64_t tlr_atomic_load_u64(const tlr_atomic_u64 *p) { return (uint64_t)_InterlockedCompareExchange64((volatile __int64 *)p, 0, 0); }
static inline uint64_t tlr_atomic_inc_u64(tlr_atomic_u64 *p) { return (uint64_t)_InterlockedExchangeAdd64(p, 1) + 1u; }
static inline uint16_t tlr_atomic_load_u16(const uint16_t *p) { return (uint16_t)_InterlockedCompareExchange16((volatile short *)p, 0, 0); }
static inline void tlr_atomic_store_u16(uint16_t *p, uint16_t v) { (void)_InterlockedExchange16((volatile short *)p, (short)v); }
#else
# if defined(_MSC_VER) && defined(__clang__)
#  define TLR_THREAD_LOCAL __declspec(thread)
#  define TLR_ALIGN64 __declspec(align(64))
# elif defined(__wasi__) && !defined(_REENTRANT) && !defined(__wasm_atomics__)
#  define TLR_THREAD_LOCAL
#  define TLR_ALIGN64 __attribute__((aligned(64)))
# else
#  define TLR_THREAD_LOCAL __thread
#  define TLR_ALIGN64 __attribute__((aligned(64)))
# endif
# define TLR_NOINLINE __attribute__((noinline))
# define TLR_UNUSED __attribute__((unused))
# define TLR_HOT __attribute__((hot))
# if defined(_WIN32)
#  define TLR_HIDDEN
# else
#  define TLR_HIDDEN __attribute__((visibility("hidden")))
# endif
typedef int tlr_atomic_i32;
typedef uint64_t tlr_atomic_u64;
static inline int tlr_atomic_xchg_i32(tlr_atomic_i32 *p, int v) { return __atomic_exchange_n(p, v, __ATOMIC_ACQUIRE); }
static inline void tlr_atomic_store_i32(tlr_atomic_i32 *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static inline uint64_t tlr_atomic_load_u64(const tlr_atomic_u64 *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline uint64_t tlr_atomic_inc_u64(tlr_atomic_u64 *p) { return __atomic_fetch_add(p, 1u, __ATOMIC_ACQ_REL) + 1u; }
static inline uint16_t tlr_atomic_load_u16(const uint16_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void tlr_atomic_store_u16(uint16_t *p, uint16_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
#endif
typedef int (*TlrZeroFrameKernelFn)(JSContext *ctx, JSFunctionBytecode *b, JSObject *func_obj, JSValue this_val, int argc, const JSValue *argv, const uint16_t *cap_map, JSValue *out_ret);
typedef struct TlrZeroFrameDesc { TlrZeroFrameKernelFn fn; uint16_t num_captures; const char *const *capture_names; uint16_t *cap_map; } TlrZeroFrameDesc;
typedef struct TlrZeroFrameTable { const TlrZeroFrameDesc *descs; uint32_t count; int (*ensure_ctx)(JSContext *ctx); void (*free_rt)(JSRuntime *rt); } TlrZeroFrameTable;
TLR_HIDDEN void JS_TalariaRegisterTableRT(JSRuntime *rt, const TlrZeroFrameTable *table);
TLR_HIDDEN int JS_TalariaPollInterrupt(JSContext *ctx);
TLR_HIDDEN int JS_TalariaDefaultArrayIterOk(JSContext *ctx);
TLR_HIDDEN int32_t JS_TalariaGetComparatorId(const void *bc_ptr);
TLR_HIDDEN uint32_t JS_TalariaGetStringHeaderSize(void);
TLR_HIDDEN JSValue JS_TalariaNewShapedObject(JSContext *ctx, JSValue *p_tmpl, int count, const JSAtom *atoms, const JSValue *values);
TLR_HIDDEN JSValue JS_TalariaNewShapedObjectProto(JSContext *ctx, JSValue *p_tmpl, JSValue proto_val, int count, const JSAtom *atoms, const JSValue *values);
TLR_HIDDEN JSValue JS_TalariaNewSubArray(JSContext *ctx, JSValue *p_tmpl, JSValueConst ctor_val, JSValueConst proto_val, JSAtom push_atom);
TLR_HIDDEN int JS_TalariaMapGet(JSContext *ctx, JSValueConst obj, JSValueConst key, JSValue *out);
TLR_HIDDEN int JS_TalariaCollectionHas(JSContext *ctx, JSValueConst obj, JSValueConst key, int is_set, int *out_has);
TLR_HIDDEN int JS_TalariaCollectionAddSet(JSContext *ctx, JSValueConst obj, JSValueConst key, JSValueConst val, int is_set, JSValue *out_norm_key, JSValue *out_old_val);
TLR_HIDDEN void JS_TalariaCollectionUndo(JSContext *ctx, JSValueConst obj, JSValue norm_key, JSValue old_val, int action);
TLR_HIDDEN JSValue JS_TalariaNumberToStringRadix(JSContext *ctx, double d, int radix, int check_only);
TLR_HIDDEN JSAtom JS_TalariaSymbolToAtom(JSRuntime *rt, JSValueConst sym);
TLR_HIDDEN uint16_t JS_TalariaGetKernelId(const void *bc_ptr);
TLR_HIDDEN uint16_t JS_TalariaGetAnyKernelId(const void *bc_ptr);
TLR_HIDDEN int JS_TalariaRegisterTbcBlob(JSContext *ctx, const uint8_t *buf, size_t len, uint16_t *out_kid_base, uint16_t *out_cid_base);
static void tlr_bind_or_stash_bytecode(JSContext *ctx, JSFunctionBytecode *b, uint16_t kid1);
static void tlr_unbind_bytecode(JSContext *ctx, JSFunctionBytecode *b);
static void tlr_on_free_runtime(JSRuntime *rt);
static void tlr_bc_get_wire_meta(const JSFunctionBytecode *b, uint16_t *out_kid, uint16_t *out_cid);
static void tlr_bc_set_cmp_id(JSFunctionBytecode *b, uint16_t cid);
static int tlr_invoke_bytecode_kernel(JSContext *ctx, JSFunctionBytecode *b, JSObject *func_obj, JSValueConst this_val, int argc, JSValueConst *argv, JSValue *out_ret);
static TLR_NOINLINE TLR_UNUSED JSValue tlr_invoke_bytecode_kernel_val(JSContext *ctx, JSFunctionBytecode *b, JSObject *func_obj, JSValueConst this_val, int argc, JSValueConst *argv);"""

    if has_tjit:
        tlr_decls = (
            "    char *source; struct JSPropertyIC *property_ic; struct TJitCode *tjit_code; "
            "uint32_t tjit_hotness; uint16_t tlr_kernel_id; uint8_t tlr_deopt_cnt; uint8_t tlr_orig_fk;\n"
            "struct QJSLazyFuncState *lazy_state; } JSFunctionBytecode;\n"
            "_Static_assert(sizeof(JSFunctionBytecode) == 160 && offsetof(JSFunctionBytecode, tlr_kernel_id) == 148 && "
            'offsetof(JSFunctionBytecode, lazy_state) == 152, "Talaria JSFunctionBytecode 160B zero-shift ABI");\n'
            "#define tlr_bc_has_kernel(b) ((b)->tlr_kernel_id != 0)\n" + common_decls
        )
        src = replace_once(
            src,
            "    char *source; struct JSPropertyIC *property_ic; struct TJitCode *tjit_code; uint32_t tjit_hotness;\nstruct QJSLazyFuncState *lazy_state; } JSFunctionBytecode;",
            tlr_decls,
            "JSFunctionBytecode 160B decls",
        )
        src = replace_once(
            src,
            "    rt->in_free = true; tjit_on_runtime_free(rt);",
            "    tlr_on_free_runtime(rt);\n    rt->in_free = true; tjit_on_runtime_free(rt);",
            "JS_FreeRuntime JIT cleanup",
        )
        src = replace_once(
            src,
            " restart: if (unlikely(rt->tjit_rt != NULL) && likely((b->func_kind == JS_FUNC_NORMAL",
            " restart: if (unlikely(rt->tjit_rt != NULL && !(flags & (1 << 15))) && likely((b->func_kind == JS_FUNC_NORMAL",
            "JS_LegacyCallInternal deopt bypass",
        )
    else:
        if "uint8_t wjit_state : 4;" in src:
            src = replace_once(
                src,
                "uint8_t wjit_state : 4;",
                "uint8_t wjit_state : 2; uint8_t tlr_has_kernel : 1; uint8_t tlr_has_meta : 1;",
                "JSFunctionBytecode wasm32 0-byte bitfields",
            )
            use_fk_byte = False
        elif backend == "portable":
            src = replace_once(
                src,
                "    uint8_t backtrace_barrier : 1; /* stop backtrace on this function */",
                "    uint8_t backtrace_barrier : 1; /* stop backtrace on this function */\n    uint8_t tlr_has_kernel : 1; uint8_t tlr_has_meta : 1;",
                "JSFunctionBytecode 144B portable bitfields",
            )
            use_fk_byte = False
        else:
            # Native TVM without TJIT: bits 4..6 of byte 17 belong to JS_FrameLeafGuard
            # (masked with 0x8F = 143 in leaf-entry.py); place tlr_has_meta in bit 7
            # and track kernel binding in FRAME_KIND(b) (byte 23 == 0x40u).
            src = replace_once(
                src,
                "    uint8_t backtrace_barrier : 1; /* stop backtrace on this function */",
                "    uint8_t backtrace_barrier : 1; /* stop backtrace on this function */\n    uint8_t _qjs_leaf_tag_reserved : 3; uint8_t tlr_has_meta : 1;",
                "JSFunctionBytecode 144B native non-tjit bitfields",
            )
            use_fk_byte = True
        if use_fk_byte:
            kern_pred_hdr = (
                "#define QJS_TALARIA_FK_KERNEL 1\n"
                "#define TLR_FRAME_KIND_BYTE(b) (((unsigned char *)(b))[offsetof(JSFunctionBytecode, byte_code_buf) - 1])\n"
                "#define tlr_bc_has_kernel(b) (unlikely(TLR_FRAME_KIND_BYTE(b) == 0x40u))\n"
            )
        else:
            kern_pred_hdr = "#define tlr_bc_has_kernel(b) (unlikely((b)->tlr_has_kernel != 0))\n"
        non_tjit_hdr = (
            "struct QJSLazyFuncState *lazy_state; } JSFunctionBytecode;\n"
            "#define tlr_bc_has_meta_fast(b) (unlikely((b)->tlr_has_meta != 0))\n"
            "static uint16_t tlr_bc_fast_kid(const JSFunctionBytecode *b);\n"
            "static void tlr_meta_erase(JSFunctionBytecode *b);\n" + kern_pred_hdr + common_decls
        )
        src = replace_once(
            src,
            "struct QJSLazyFuncState *lazy_state; } JSFunctionBytecode;",
            non_tjit_hdr,
            "JSFunctionBytecode 144B decls",
        )
        src = replace_once(
            src,
            "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{",
            "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n    if (tlr_bc_has_meta_fast(b)) tlr_meta_erase(b);",
            "free_function_bytecode meta cleanup",
        )
        src = replace_once(
            src,
            "    rt->in_free = true;",
            "    tlr_on_free_runtime(rt);\n    rt->in_free = true;",
            "JS_FreeRuntime non-JIT cleanup",
        )

    src = replace_once(
        src,
        "    b = p->u.func.function_bytecode; if (unlikely(!b->byte_code_buf && b->lazy_state)) { if (unlikely(qjs_lazy_materialize_func(caller_ctx, b) < 0)) return JS_EXCEPTION; }",
        """    b = p->u.func.function_bytecode; if (unlikely(!b->byte_code_buf && b->lazy_state)) { if (unlikely(qjs_lazy_materialize_func(caller_ctx, b) < 0)) return JS_EXCEPTION; }
    if (unlikely(tlr_bc_has_kernel(b) && !(flags & ((1 << 0) | (1 << 2) | (1 << 15))))) {
        JSValue _tlr_ret;
        (void)tlr_invoke_bytecode_kernel(caller_ctx, b, p, this_obj, argc, argv, &_tlr_ret);
        return _tlr_ret;
    }""",
        "JS_CallInternal / JS_LegacyCallInternal hook",
        allow_two=True,
    )

    if backend != "portable":
        ci_pat = re.compile(
            r"([ \t]*return JS_FrameCallEntryDispatch\(ctx,\s*func_obj,\s*this_obj,\s*new_target,\s*argc,\s*argv,\s*flags\);)"
        )
        src, n1 = ci_pat.subn(
            "    if (unlikely(tlr_bc_has_kernel(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode) && JS_IsUndefined(new_target))) {\n"
            "        JSObject *_tfp = JS_VALUE_GET_OBJ(func_obj); JSValue _tret;\n"
            "        (void)tlr_invoke_bytecode_kernel(ctx, _tfp->u.func.function_bytecode, _tfp, this_obj, argc, argv, &_tret);\n"
            "        return _tret;\n"
            "    }\n\\1",
            src,
            count=1,
        )
        if n1 != 1:
            raise RuntimeError(
                f"[Talaria ZF] Expected JS_CallInternal JS_FrameCallEntryDispatch in {fnd_path}"
            )

        pub_pat = re.compile(
            r"([ \t]*return JS_FrameCallEntryDispatch\(ctx,\s*func_obj,\s*this_obj,\s*JS_UNDEFINED,\s*argc,\s*argv,\s*JS_CALL_FLAG_COPY_ARGV\);)"
        )
        src, n2 = pub_pat.subn(
            "    if (unlikely(tlr_bc_has_kernel(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode))) {\n"
            "        JSObject *_tfp = JS_VALUE_GET_OBJ(func_obj); JSValue _tret;\n"
            "        (void)tlr_invoke_bytecode_kernel(ctx, _tfp->u.func.function_bytecode, _tfp, this_obj, argc, argv, &_tret);\n"
            "        return _tret;\n"
            "    }\n\\1",
            src,
            count=1,
        )
        if n2 != 1:
            raise RuntimeError(
                f"[Talaria ZF] Expected JS_Call JS_FrameCallEntryDispatch in {fnd_path}"
            )

    src = replace_once(
        src,
        "    JSModuleDef *module; /* != NULL when parsing a module */\n} JSFunctionDef;",
        "    JSModuleDef *module; /* != NULL when parsing a module */\n    uint16_t tlr_kernel_id;\n    uint16_t tlr_cmp_id;\n} JSFunctionDef;",
        "JSFunctionDef fields",
    )

    src = replace_once(
        src,
        """        if (!strcmp(str, "use strict")) {
            s->cur_func->has_use_strict = true;
            s->cur_func->is_strict_mode = true;
        }""",
        """        if (!strcmp(str, "use strict")) {
            s->cur_func->has_use_strict = true;
            s->cur_func->is_strict_mode = true;
        } else if (!strncmp(str, "use tlr:", 8)) {
            int _tk = atoi(str + 8);
            if (_tk > 0 && _tk <= 32767)
                s->cur_func->tlr_kernel_id = (uint16_t)_tk;
        } else if (!strncmp(str, "use tlr_c:", 10)) {
            int _tc = atoi(str + 10);
            if (_tc > 0 && _tc <= 32767)
                s->cur_func->tlr_cmp_id = (uint16_t)_tc;
        }""",
        "js_parse_directives",
    )

    src = replace_once(
        src,
        "    add_gc_object(ctx->rt, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);",
        """    add_gc_object(ctx->rt, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);
    if (fd->tlr_kernel_id != 0)
        tlr_bind_or_stash_bytecode(ctx, b, fd->tlr_kernel_id);
    else if (fd->tlr_cmp_id != 0)
        tlr_bc_set_cmp_id(b, (uint16_t)(fd->tlr_cmp_id & 0x7FFFu));""",
        "js_create_function hook",
    )

    bridge_impl = """
/* ============================================================================
 * Talaria Cross-Platform Zero-Frame Bridge (Linux / macOS / Windows / Portable)
 * ============================================================================ */
#if INTPTR_MAX == INT64_MAX
_Static_assert(JS_CLASS_BYTECODE_FUNCTION == 13 && offsetof(JSArrayBuffer, detached) == 8 && offsetof(JSArrayBuffer, immutable) == 9 && offsetof(JSObject, class_id) == 18 && offsetof(JSObject, shape) == 24 && offsetof(JSObject, prop) == 32 && offsetof(JSObject, u.array.u1) == 48 && offsetof(JSObject, u.array_buffer) == 48 && offsetof(JSObject, u.func.function_bytecode) == 48 && offsetof(JSObject, u.typed_array) == 48 && offsetof(JSObject, u.array.u) == 56 && offsetof(JSObject, u.array.u.values) == 56 && offsetof(JSObject, u.func.var_refs) == 56 && offsetof(JSObject, u.func.home_object) == 64 && offsetof(JSObject, u.array.count) == 64 && offsetof(JSFunctionBytecode, byte_code_buf) == 24 && offsetof(JSFunctionBytecode, byte_code_len) == 32 && offsetof(JSFunctionBytecode, closure_var) == 48 && offsetof(JSFunctionBytecode, closure_var_count) == 66 && offsetof(JSShape, prop_hash_mask) == 24 && offsetof(JSShape, prop_count) == 32 && offsetof(JSShape, proto) == 48 && offsetof(JSShape, hash_table) == 56 && offsetof(JSTypedArray, buffer) == 24 && offsetof(JSVarRef, is_const) == 18 && offsetof(JSVarRef, pvalue) == 24, "Talaria 64-bit cross-platform QuickJS ABI layout");
#else
_Static_assert(JS_CLASS_BYTECODE_FUNCTION == 13 && offsetof(JSArrayBuffer, detached) == 8 && offsetof(JSArrayBuffer, immutable) == 9 && offsetof(JSObject, class_id) == 10 && offsetof(JSObject, shape) == 12 && offsetof(JSObject, prop) == 16 && offsetof(JSObject, u.array.u1) == 24 && offsetof(JSObject, u.array_buffer) == 24 && offsetof(JSObject, u.func.function_bytecode) == 24 && offsetof(JSObject, u.typed_array) == 24 && offsetof(JSObject, u.array.u) == 28 && offsetof(JSObject, u.array.u.values) == 28 && offsetof(JSObject, u.func.var_refs) == 28 && offsetof(JSObject, u.func.home_object) == 32 && offsetof(JSObject, u.array.count) == 32 && offsetof(JSFunctionBytecode, byte_code_buf) == 12 && offsetof(JSFunctionBytecode, byte_code_len) == 16 && offsetof(JSFunctionBytecode, closure_var) == 28 && offsetof(JSFunctionBytecode, closure_var_count) == 42 && offsetof(JSShape, prop_hash_mask) == 16 && offsetof(JSShape, prop_count) == 24 && offsetof(JSShape, proto) == 36 && offsetof(JSShape, hash_table) == 40 && offsetof(JSTypedArray, buffer) == 12 && offsetof(JSVarRef, is_const) == 10 && offsetof(JSVarRef, pvalue) == 12, "Talaria 32-bit cross-platform QuickJS ABI layout");
#endif
typedef struct TlrRtSlotEntry { JSRuntime *rt; const TlrZeroFrameTable *table; JSContext *inited_ctx; int explicit_bind; } TlrRtSlotEntry;
static TlrRtSlotEntry *g_tlr_rt_slots = NULL; static uint32_t g_tlr_rt_cap = 0, g_tlr_rt_live = 0; static tlr_atomic_u64 g_tlr_epoch = 1;
static tlr_atomic_i32 g_tlr_rt_lock = 0; static TLR_ALIGN64 TLR_THREAD_LOCAL JSRuntime *g_tlr_tls_rt = NULL; static TLR_THREAD_LOCAL JSContext *g_tlr_tls_ctx = NULL;
static TLR_THREAD_LOCAL uint64_t g_tlr_tls_epoch = 0; static TLR_THREAD_LOCAL const TlrZeroFrameTable *g_tlr_tls_table = NULL;
static inline void tlr_spin_lock(tlr_atomic_i32 *lk) { while (tlr_atomic_xchg_i32(lk, 1) != 0) {} }
static inline void tlr_spin_unlock(tlr_atomic_i32 *lk) { tlr_atomic_store_i32(lk, 0); }
#ifndef QJS_TALARIA_INLINE_BC
typedef struct TlrBcMetaEntry { const JSFunctionBytecode *bc; uint16_t kernel_id; uint16_t wire_meta; uint8_t deopt_cnt; uint8_t orig_fk; } TlrBcMetaEntry;
typedef struct TlrTlsKidSlot { const JSFunctionBytecode *bc; uint64_t epoch; uint16_t kid; } TlrTlsKidSlot;
static TlrBcMetaEntry *g_tlr_meta_tab = NULL; static uint32_t g_tlr_meta_cap = 0, g_tlr_meta_used = 0, g_tlr_meta_live = 0;
static tlr_atomic_i32 g_tlr_meta_lock = 0; static tlr_atomic_u64 g_tlr_meta_epoch = 1;
static TLR_THREAD_LOCAL TlrTlsKidSlot g_tlr_tls_kids[64];
static inline uint32_t tlr_tls_kid_idx(const void *p) { return (uint32_t)((((uintptr_t)p >> 4) ^ ((uintptr_t)p >> 10)) & 63u); }
static inline uint32_t tlr_hash_ptr(const void *p) {
    uint64_t x = (uint64_t)(uintptr_t)p; x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL; x ^= x >> 33;
    return (uint32_t)x; }
static TlrBcMetaEntry *tlr_meta_find_locked(const JSFunctionBytecode *b) { if (!g_tlr_meta_tab || g_tlr_meta_cap == 0) return NULL;
    uint32_t mask = g_tlr_meta_cap - 1u, idx = tlr_hash_ptr(b) & mask; for (uint32_t n = 0; n < g_tlr_meta_cap; n++) {
        TlrBcMetaEntry *e = &g_tlr_meta_tab[idx]; if (e->bc == b) return e;
        if (e->bc == NULL) return NULL; idx = (idx + 1u) & mask;
    } return NULL;
} static TlrBcMetaEntry *tlr_meta_upsert_locked(JSFunctionBytecode *b) {
    TlrBcMetaEntry *ex = tlr_meta_find_locked(b); if (ex) { b->tlr_has_meta = 1; return ex; }
    if (g_tlr_meta_cap == 0 || (g_tlr_meta_used + 1u) * 10u >= g_tlr_meta_cap * 7u) {
        uint32_t ncap = g_tlr_meta_cap ? (g_tlr_meta_cap * 2u) : 256u;
        TlrBcMetaEntry *ntab = (TlrBcMetaEntry *)calloc(ncap, sizeof(TlrBcMetaEntry)); if (!ntab) return NULL;
        uint32_t nmask = ncap - 1u; for (uint32_t i = 0; i < g_tlr_meta_cap; i++) {
            const JSFunctionBytecode *ob = g_tlr_meta_tab[i].bc; if (ob && ob != (const JSFunctionBytecode *)(uintptr_t)1) {
                uint32_t j = tlr_hash_ptr(ob) & nmask; while (ntab[j].bc != NULL) j = (j + 1u) & nmask;
                ntab[j] = g_tlr_meta_tab[i]; }
        } free(g_tlr_meta_tab);
        g_tlr_meta_tab = ntab; g_tlr_meta_cap = ncap;
        g_tlr_meta_used = g_tlr_meta_live; }
    uint32_t mask = g_tlr_meta_cap - 1u, idx = tlr_hash_ptr(b) & mask; TlrBcMetaEntry *tomb = NULL;
    while (1) { TlrBcMetaEntry *e = &g_tlr_meta_tab[idx];
        if (e->bc == NULL) { if (!tomb) { tomb = e; g_tlr_meta_used++; }
            break; }
        if (e->bc == (const JSFunctionBytecode *)(uintptr_t)1 && !tomb) tomb = e; idx = (idx + 1u) & mask;
    } memset(tomb, 0, sizeof(*tomb));
    tomb->bc = b; b->tlr_has_meta = 1; g_tlr_meta_live++;
    return tomb; }
static void tlr_meta_erase(JSFunctionBytecode *b) {
#ifndef QJS_TALARIA_FK_KERNEL
    b->tlr_has_kernel = 0;
#endif
    b->tlr_has_meta = 0;
    tlr_spin_lock(&g_tlr_meta_lock);
    TlrBcMetaEntry *e = tlr_meta_find_locked(b); if (e) {
        memset(e, 0, sizeof(*e)); e->bc = (const JSFunctionBytecode *)(uintptr_t)1;
        if (g_tlr_meta_live > 0 && --g_tlr_meta_live == 0) { free(g_tlr_meta_tab);
            g_tlr_meta_tab = NULL; g_tlr_meta_cap = 0; g_tlr_meta_used = 0; }
        tlr_atomic_inc_u64(&g_tlr_meta_epoch); }
    tlr_spin_unlock(&g_tlr_meta_lock); }
static uint16_t tlr_bc_fast_kid(const JSFunctionBytecode *b) {
#ifdef QJS_TALARIA_FK_KERNEL
    if (likely(TLR_FRAME_KIND_BYTE(b) != 0x40u)) return 0;
#else
    if (likely(!b->tlr_has_kernel)) return 0;
#endif
    uint32_t sl = tlr_tls_kid_idx(b);
    uint64_t ep = tlr_atomic_load_u64(&g_tlr_meta_epoch);
    TlrTlsKidSlot *cs = &g_tlr_tls_kids[sl];
    if (likely(cs->bc == b && cs->epoch == ep)) return cs->kid;
    tlr_spin_lock(&g_tlr_meta_lock); TlrBcMetaEntry *e = tlr_meta_find_locked(b);
    uint16_t kid = e ? e->kernel_id : 0; tlr_spin_unlock(&g_tlr_meta_lock);
    cs->bc = b; cs->kid = kid; cs->epoch = ep;
    return kid;
}
#endif
static void tlr_bc_set_cmp_id(JSFunctionBytecode *b, uint16_t cid) { if (!b || cid == 0) return;
#ifdef QJS_TALARIA_INLINE_BC
    b->tlr_deopt_cnt = (uint8_t)(cid & 0xFFu); b->tlr_orig_fk = (uint8_t)((cid >> 8) & 0x7Fu);
#else
    tlr_spin_lock(&g_tlr_meta_lock); TlrBcMetaEntry *e = tlr_meta_upsert_locked(b);
    if (e) { e->wire_meta = (uint16_t)(cid & 0x7FFFu); tlr_atomic_inc_u64(&g_tlr_meta_epoch); }
    tlr_spin_unlock(&g_tlr_meta_lock);
#endif
} static void tlr_bc_get_wire_meta(const JSFunctionBytecode *b, uint16_t *out_kid, uint16_t *out_cid) {
    *out_kid = 0; *out_cid = 0;
    if (!b) return;
#ifdef QJS_TALARIA_INLINE_BC
    uint16_t kid = b->tlr_kernel_id; if (kid != 0) { *out_kid = kid; return; }
    uint16_t m16 = (uint16_t)b->tlr_deopt_cnt | ((uint16_t)b->tlr_orig_fk << 8);
    if (m16 & 0x8000u) *out_kid = (uint16_t)(m16 & 0x7FFFu); else *out_cid = m16;
#else
    if (!tlr_bc_has_meta_fast(b)) return; tlr_spin_lock(&g_tlr_meta_lock);
    TlrBcMetaEntry *e = tlr_meta_find_locked(b); if (e) {
        if (e->kernel_id != 0) *out_kid = e->kernel_id; else if (e->wire_meta & 0x8000u) *out_kid = (uint16_t)(e->wire_meta & 0x7FFFu);
        else *out_cid = e->wire_meta; }
    tlr_spin_unlock(&g_tlr_meta_lock);
#endif
} static inline void tlr_ensure_lazy_meta_materialized(const JSFunctionBytecode *b) {
#ifdef QJS_QBC_MAGIC0
    if (unlikely(!b->byte_code_buf && b->lazy_state && b->lazy_state->u.stub.has_tlr_meta && b->realm)) {
        if (qjs_lazy_materialize_func(b->realm, (JSFunctionBytecode *)b) < 0)
            JS_FreeValue(b->realm, JS_GetException(b->realm));
    }
#else
    (void)b;
#endif
} TLR_HIDDEN int32_t JS_TalariaGetComparatorId(const void *bc_ptr) {
    const JSFunctionBytecode *b = (const JSFunctionBytecode *)bc_ptr; if (unlikely(!b)) return 0;
    tlr_ensure_lazy_meta_materialized(b);
#ifdef QJS_TALARIA_INLINE_BC
    if (b->tlr_kernel_id != 0 || (b->tlr_orig_fk & 0x80u) != 0) return 0;
    return (int32_t)b->tlr_deopt_cnt | ((int32_t)b->tlr_orig_fk << 8);
#else
    if (likely(!tlr_bc_has_meta_fast(b) || tlr_bc_has_kernel(b))) return 0; int32_t res = 0;
    tlr_spin_lock(&g_tlr_meta_lock); TlrBcMetaEntry *e = tlr_meta_find_locked(b);
    if (e && e->kernel_id == 0 && !(e->wire_meta & 0x8000u)) res = (int32_t)e->wire_meta; tlr_spin_unlock(&g_tlr_meta_lock);
    return res;
#endif
} TLR_HIDDEN uint16_t JS_TalariaGetKernelId(const void *bc_ptr) {
    const JSFunctionBytecode *b = (const JSFunctionBytecode *)bc_ptr; if (unlikely(!b)) return 0;
    tlr_ensure_lazy_meta_materialized(b);
#ifdef QJS_TALARIA_INLINE_BC
    return b->tlr_kernel_id;
#else
    return tlr_bc_fast_kid(b);
#endif
} TLR_HIDDEN uint16_t JS_TalariaGetAnyKernelId(const void *bc_ptr) {
    const JSFunctionBytecode *b = (const JSFunctionBytecode *)bc_ptr; if (unlikely(!b)) return 0;
    tlr_ensure_lazy_meta_materialized(b);
#ifdef QJS_TALARIA_INLINE_BC
    if (b->tlr_kernel_id != 0) return b->tlr_kernel_id;
    uint16_t m16 = (uint16_t)b->tlr_deopt_cnt | ((uint16_t)b->tlr_orig_fk << 8);
    return (m16 & 0x8000u) ? (uint16_t)(m16 & 0x7FFFu) : 0u;
#else
    uint16_t kid = tlr_bc_fast_kid(b); if (kid != 0) return kid;
    if (likely(!tlr_bc_has_meta_fast(b))) return 0;
    tlr_spin_lock(&g_tlr_meta_lock); TlrBcMetaEntry *e = tlr_meta_find_locked(b);
    if (e && (e->wire_meta & 0x8000u)) kid = (uint16_t)(e->wire_meta & 0x7FFFu);
    tlr_spin_unlock(&g_tlr_meta_lock);
    return kid;
#endif
} TLR_HIDDEN JSValue JS_TalariaGetGlobalVarObj(JSContext *ctx) {
    return ctx ? ctx->global_var_obj : JS_NULL;

} TLR_HIDDEN uint32_t JS_TalariaGetStringHeaderSize(void) {
    return (uint32_t)sizeof(JSString); }
static TlrRtSlotEntry *tlr_find_or_alloc_rt_slot_locked(JSRuntime *rt, int mode) { if (!rt) return NULL;
    int free_ix = -1; for (uint32_t i = 0; i < g_tlr_rt_cap; i++) {
        if (g_tlr_rt_slots[i].rt == rt) return &g_tlr_rt_slots[i]; if (free_ix < 0 && g_tlr_rt_slots[i].rt == NULL) free_ix = (int)i;
    }
    if (mode != 2) return NULL;
    if (free_ix < 0) { uint32_t ncap = g_tlr_rt_cap ? (g_tlr_rt_cap * 2u) : 32u;
        TlrRtSlotEntry *ns = (TlrRtSlotEntry *)realloc(g_tlr_rt_slots, (size_t)ncap * sizeof(*ns)); if (!ns) return NULL;
        memset(ns + g_tlr_rt_cap, 0, (size_t)(ncap - g_tlr_rt_cap) * sizeof(*ns)); free_ix = (int)g_tlr_rt_cap; g_tlr_rt_slots = ns; g_tlr_rt_cap = ncap; }
    g_tlr_rt_slots[free_ix].rt = rt; g_tlr_rt_slots[free_ix].table = NULL;
    g_tlr_rt_slots[free_ix].inited_ctx = NULL; g_tlr_rt_slots[free_ix].explicit_bind = 0; g_tlr_rt_live++; tlr_atomic_inc_u64(&g_tlr_epoch);
    return &g_tlr_rt_slots[free_ix]; }
static TLR_NOINLINE const TlrZeroFrameTable *tlr_lookup_rt_table_slow(JSRuntime *rt) { tlr_spin_lock(&g_tlr_rt_lock);
    TlrRtSlotEntry *sl = tlr_find_or_alloc_rt_slot_locked(rt, 0);
    const TlrZeroFrameTable *tbl = sl ? sl->table : NULL;
    uint64_t ep = tlr_atomic_load_u64(&g_tlr_epoch); tlr_spin_unlock(&g_tlr_rt_lock);
    g_tlr_tls_rt = rt; g_tlr_tls_table = tbl; g_tlr_tls_epoch = ep; return tbl;
} static inline const TlrZeroFrameTable *tlr_fast_rt_table(JSRuntime *rt) {
    uint64_t ep = tlr_atomic_load_u64(&g_tlr_epoch); if (likely(g_tlr_tls_rt == rt && g_tlr_tls_epoch == ep)) return g_tlr_tls_table;
    return tlr_lookup_rt_table_slow(rt); }
TLR_HIDDEN void JS_TalariaRegisterTableRT(JSRuntime *rt, const TlrZeroFrameTable *table) { if (!rt) return;
    tlr_spin_lock(&g_tlr_rt_lock); TlrRtSlotEntry *sl = tlr_find_or_alloc_rt_slot_locked(rt, 2);
    if (sl) { sl->table = table; sl->inited_ctx = NULL; sl->explicit_bind = 1; g_tlr_tls_ctx = NULL; tlr_atomic_inc_u64(&g_tlr_epoch); }
    tlr_spin_unlock(&g_tlr_rt_lock);
} TLR_HIDDEN int JS_TalariaPollInterrupt(JSContext *ctx) {
    return (ctx && ctx->rt && ctx->rt->interrupt_handler) ? __js_poll_interrupts(ctx) : 0; }
TLR_HIDDEN int JS_TalariaDefaultArrayIterOk(JSContext *ctx) {
    if (unlikely(!ctx || !ctx->std_array_prototype)) return 0;
    if (likely(qjs_default_array_iter_ctx_ok(ctx, NULL))) return 1;
    if (JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) && JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])) {
        JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
        JSObject *aip = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
        JSProperty *pr = NULL;
        JSShapeProperty *ps = find_own_property(&pr, ap, JS_ATOM_Symbol_iterator);
        if (ps && (ps->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT)
            JS_FreeValue(ctx, JS_GetProperty(ctx, ctx->class_proto[JS_CLASS_ARRAY], JS_ATOM_Symbol_iterator));
        ps = find_own_property(&pr, aip, JS_ATOM_next);
        if (ps && (ps->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT)
            JS_FreeValue(ctx, JS_GetProperty(ctx, ctx->class_proto[JS_CLASS_ARRAY_ITERATOR], JS_ATOM_next));
        return qjs_default_array_iter_ctx_ok(ctx, NULL);
    }
    return 0;
} TLR_HIDDEN JSValue JS_TalariaNewShapedObject(JSContext *ctx, JSValue *p_tmpl, int count, const JSAtom *atoms, const JSValue *values) {
    if (unlikely(!ctx || count < 0)) return JS_EXCEPTION;
    if (count == 0) return JS_NewObject(ctx);
    if (!p_tmpl) return JS_NewObjectFrom(ctx, count, atoms, values);
    JSObject *def_proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
    if (unlikely(JS_VALUE_GET_TAG(*p_tmpl) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(*p_tmpl)->shape->proto != def_proto || JS_VALUE_GET_OBJ(*p_tmpl)->shape->prop_count != count)) {
        if (!JS_IsUndefined(*p_tmpl)) { JS_FreeValue(ctx, *p_tmpl); *p_tmpl = JS_UNDEFINED; }
        JSValue tmpl = JS_NewObject(ctx);
        if (unlikely(JS_IsException(tmpl))) goto oom_vals;
        for (int i = 0; i < count; i++) {
            if (unlikely(JS_DefinePropertyValue(ctx, tmpl, atoms[i], JS_UNDEFINED, JS_PROP_C_W_E) < 0)) {
                JS_FreeValue(ctx, tmpl);
                goto oom_vals;
            }
        }
        JSObject *tp = JS_VALUE_GET_OBJ(tmpl);
        if (unlikely(tp->is_exotic || tp->fast_array || tp->shape->prop_count != count)) {
            JS_FreeValue(ctx, tmpl);
            return JS_NewObjectFrom(ctx, count, atoms, values);
        }
        *p_tmpl = tmpl;
    }
    JSShape *sh = js_dup_shape(JS_VALUE_GET_OBJ(*p_tmpl)->shape);
    JSValue obj = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, NULL);
    if (unlikely(JS_IsException(obj))) {
    oom_vals:
        for (int i = 0; i < count; i++) JS_FreeValue(ctx, values[i]);
        return JS_EXCEPTION;
    }
    JSObject *op = JS_VALUE_GET_OBJ(obj);
    for (int i = 0; i < count; i++) op->prop[i].u.value = values[i];
    return obj;
} TLR_HIDDEN JSValue JS_TalariaNewShapedObjectProto(JSContext *ctx, JSValue *p_tmpl, JSValue proto_val, int count, const JSAtom *atoms, const JSValue *values) {
    if (unlikely(!ctx || count < 0)) return JS_EXCEPTION;
    int ptag = JS_VALUE_GET_TAG(proto_val);
    if (ptag != JS_TAG_OBJECT && ptag != JS_TAG_NULL) return JS_TalariaNewShapedObject(ctx, p_tmpl, count, atoms, values);
    if (count == 0) return JS_NewObjectProto(ctx, proto_val);
    JSObject *req_proto = (ptag == JS_TAG_OBJECT) ? JS_VALUE_GET_OBJ(proto_val) : NULL;
    if (!p_tmpl) {
        JSValue obj = JS_NewObjectProto(ctx, proto_val);
        if (unlikely(JS_IsException(obj))) { for (int i = 0; i < count; i++) JS_FreeValue(ctx, values[i]); return JS_EXCEPTION; }
        for (int i = 0; i < count; i++) {
            if (unlikely(JS_DefinePropertyValue(ctx, obj, atoms[i], values[i], JS_PROP_C_W_E) < 0)) {
                for (int j = i + 1; j < count; j++) JS_FreeValue(ctx, values[j]);
                JS_FreeValue(ctx, obj); return JS_EXCEPTION;
            }
        }
        return obj;
    }
    if (unlikely(JS_VALUE_GET_TAG(*p_tmpl) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(*p_tmpl)->shape->proto != req_proto || JS_VALUE_GET_OBJ(*p_tmpl)->shape->prop_count != count)) {
        if (!JS_IsUndefined(*p_tmpl)) { JS_FreeValue(ctx, *p_tmpl); *p_tmpl = JS_UNDEFINED; }
        JSValue tmpl = JS_NewObjectProto(ctx, proto_val);
        if (unlikely(JS_IsException(tmpl))) goto oom_pvals;
        for (int i = 0; i < count; i++) {
            if (unlikely(JS_DefinePropertyValue(ctx, tmpl, atoms[i], JS_UNDEFINED, JS_PROP_C_W_E) < 0)) {
                JS_FreeValue(ctx, tmpl); goto oom_pvals;
            }
        }
        JSObject *tp = JS_VALUE_GET_OBJ(tmpl);
        if (unlikely(tp->is_exotic || tp->fast_array || tp->shape->prop_count != count)) {
            JS_FreeValue(ctx, tmpl);
            return JS_TalariaNewShapedObjectProto(ctx, NULL, proto_val, count, atoms, values);
        }
        *p_tmpl = tmpl;
    }
    JSShape *sh = js_dup_shape(JS_VALUE_GET_OBJ(*p_tmpl)->shape);
    JSValue obj = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, NULL);
    if (unlikely(JS_IsException(obj))) {
    oom_pvals:
        for (int i = 0; i < count; i++) JS_FreeValue(ctx, values[i]);
        return JS_EXCEPTION;
    }
    JSObject *op = JS_VALUE_GET_OBJ(obj);
    for (int i = 0; i < count; i++) op->prop[i].u.value = values[i];
    return obj;
} static inline int tlr_check_builtin_cfunc_magic(JSObject *proto_obj, JSAtom atom, JSCFunctionMagic *fn, int16_t req_magic) {
    if (unlikely(!proto_obj)) return 0;
    JSProperty *pr; JSShapeProperty *prs = find_own_property(&pr, proto_obj, atom);
    if (unlikely(!prs)) return 0;
    int pkind = prs->flags & JS_PROP_TMASK;
    if (pkind == JS_PROP_AUTOINIT) return js_autoinit_get_id(pr) == JS_AUTOINIT_ID_PROP;
    if (pkind != JS_PROP_NORMAL || JS_VALUE_GET_TAG(pr->u.value) != JS_TAG_OBJECT) return 0;
    JSObject *fo = JS_VALUE_GET_OBJ(pr->u.value);
    return fo->class_id == JS_CLASS_C_FUNCTION && fo->u.cfunc.c_function.generic_magic == fn && fo->u.cfunc.magic == req_magic;
} TLR_HIDDEN JSValue JS_TalariaNewSubArray(JSContext *ctx, JSValue *p_tmpl, JSValueConst ctor_val, JSValueConst proto_val, JSAtom push_atom) {
    if (unlikely(!ctx || JS_VALUE_GET_TAG(ctor_val) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(proto_val) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(ctx->array_ctor) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_ARRAY]) != JS_TAG_OBJECT))
        return JS_UNINITIALIZED;
    JSObject *cp = JS_VALUE_GET_OBJ(ctor_val), *rp = JS_VALUE_GET_OBJ(proto_val);
    if (unlikely(cp->shape->proto != JS_VALUE_GET_OBJ(ctx->array_ctor) || rp->is_exotic ||
                 rp->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY])))
        return JS_UNINITIALIZED;
    JSProperty *pr;
    if (unlikely(push_atom != JS_ATOM_NULL && find_own_property(&pr, rp, push_atom) != NULL)) return JS_UNINITIALIZED;
    if (!p_tmpl) return JS_NewObjectProtoClass(ctx, proto_val, JS_CLASS_ARRAY);
    if (unlikely(JS_VALUE_GET_TAG(*p_tmpl) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(*p_tmpl)->shape->proto != rp ||
                 JS_VALUE_GET_OBJ(*p_tmpl)->shape->prop_count != 1)) {
        if (!JS_IsUndefined(*p_tmpl)) { JS_FreeValue(ctx, *p_tmpl); *p_tmpl = JS_UNDEFINED; }
        JSValue tmpl = JS_NewObjectProtoClass(ctx, proto_val, JS_CLASS_ARRAY);
        if (unlikely(JS_IsException(tmpl))) return JS_EXCEPTION;
        JSObject *tp = JS_VALUE_GET_OBJ(tmpl);
        if (unlikely(!tp->fast_array || tp->shape->prop_count != 1)) { JS_FreeValue(ctx, tmpl); return JS_UNINITIALIZED; }
        *p_tmpl = tmpl;
    }
    JSShape *sh = js_dup_shape(JS_VALUE_GET_OBJ(*p_tmpl)->shape);
    JSProperty p0; p0.u.value = JS_NewInt32(ctx, 0);
    JSValue res = JS_NewObjectFromShape(ctx, sh, JS_CLASS_ARRAY, &p0);
    if (likely(!JS_IsException(res))) {
        JSObject *ao = JS_VALUE_GET_OBJ(res);
        JSValue *arr = js_malloc(ctx, 8 * sizeof(JSValue));
        if (likely(arr)) {
            ao->u.array.u.values = arr;
            ao->u.array.u1.size = 8;
            ao->u.array.count = 0;
        }
    }
    return res;
} TLR_HIDDEN int JS_TalariaMapGet(JSContext *ctx, JSValueConst obj, JSValueConst key, JSValue *out) {
    if (unlikely(!ctx || JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_MAP]) != JS_TAG_OBJECT)) return -1;
    JSObject *p = JS_VALUE_GET_OBJ(obj), *mp = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_MAP]);
    if (unlikely(p->class_id != JS_CLASS_MAP || p->shape->proto != mp)) return -1;
    JSProperty *pr;
    if (unlikely(p->shape->prop_count != 0 && find_own_property(&pr, p, JS_ATOM_get) != NULL)) return -1;
    if (unlikely(!tlr_check_builtin_cfunc_magic(mp, JS_ATOM_get, js_map_get, 0))) return -1;
    JSMapState *s = (JSMapState *)p->u.opaque;
    if (unlikely(!s)) return -1;
    JSMapRecord *mr = map_find_record(ctx, s, map_normalize_key_const(ctx, key));
    *out = mr ? JS_DupValue(ctx, mr->value) : JS_UNDEFINED;
    return 0;
} TLR_HIDDEN int JS_TalariaCollectionHas(JSContext *ctx, JSValueConst obj, JSValueConst key, int is_set, int *out_has) {
    if (unlikely(!ctx || JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT)) return -1;
    JSObject *p = JS_VALUE_GET_OBJ(obj);
    uint16_t cid = p->class_id;
    uint16_t req_cid = (is_set == 2) ? cid : (is_set ? JS_CLASS_SET : JS_CLASS_MAP);
    if (unlikely((req_cid != JS_CLASS_MAP && req_cid != JS_CLASS_SET) || cid != req_cid ||
                 JS_VALUE_GET_TAG(ctx->class_proto[req_cid]) != JS_TAG_OBJECT)) return -1;
    JSObject *mp = JS_VALUE_GET_OBJ(ctx->class_proto[req_cid]);
    if (unlikely(p->shape->proto != mp)) return -1;
    JSProperty *pr;
    if (unlikely(p->shape->prop_count != 0 && find_own_property(&pr, p, JS_ATOM_has) != NULL)) return -1;
    if (unlikely(!tlr_check_builtin_cfunc_magic(mp, JS_ATOM_has, js_map_has, (req_cid == JS_CLASS_SET) ? MAGIC_SET : 0))) return -1;
    JSMapState *s = (JSMapState *)p->u.opaque;
    if (unlikely(!s)) return -1;
    JSMapRecord *mr = map_find_record(ctx, s, map_normalize_key_const(ctx, key));
    *out_has = (mr != NULL) ? 1 : 0;
    return 0;
} TLR_HIDDEN int JS_TalariaCollectionAddSet(JSContext *ctx, JSValueConst obj, JSValueConst key, JSValueConst val,
                                            int is_set, JSValue *out_norm_key, JSValue *out_old_val) {
    if (unlikely(!ctx || JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT)) return -1;
    JSObject *p = JS_VALUE_GET_OBJ(obj);
    if (unlikely(!p || !p->shape)) return -1;
    if (unlikely(JS_VALUE_HAS_REF_COUNT(key) && JS_VALUE_GET_PTR(key) == NULL)) return -1;
    if (unlikely(!is_set && JS_VALUE_HAS_REF_COUNT(val) && JS_VALUE_GET_PTR(val) == NULL)) return -1;
    uint16_t req_cid = is_set ? JS_CLASS_SET : JS_CLASS_MAP;
    JSAtom m_atom = is_set ? JS_ATOM_add : JS_ATOM_set;
    if (unlikely(p->class_id != req_cid || JS_VALUE_GET_TAG(ctx->class_proto[req_cid]) != JS_TAG_OBJECT)) return -1;
    JSObject *mp = JS_VALUE_GET_OBJ(ctx->class_proto[req_cid]);
    if (unlikely(!mp || p->shape->proto != mp)) return -1;
    JSProperty *pr;
    if (unlikely(p->shape->prop_count != 0 && find_own_property(&pr, p, m_atom) != NULL)) return -1;
    if (unlikely(!tlr_check_builtin_cfunc_magic(mp, m_atom, js_map_set, is_set ? MAGIC_SET : 0))) return -1;
    JSMapState *s = (JSMapState *)p->u.opaque;
    if (unlikely(!s || s->is_weak)) return -1;
    JSValueConst nkey = map_normalize_key_const(ctx, key);
    JSMapRecord *mr = map_find_record(ctx, s, nkey);
    if (mr) {
        if (is_set) {
            *out_norm_key = JS_UNDEFINED;
            *out_old_val = JS_UNDEFINED;
            return 0;
        }
        *out_norm_key = JS_DupValue(ctx, nkey);
        *out_old_val = mr->value;
        mr->value = JS_DupValue(ctx, val);
        return 2;
    }
    JSValue argv_buf[2];
    argv_buf[0] = key;
    argv_buf[1] = val;
    JSValue r = js_map_set(ctx, obj, is_set ? 1 : 2, (JSValueConst *)argv_buf, is_set ? MAGIC_SET : 0);
    if (unlikely(JS_IsException(r))) return -2;
    JS_FreeValue(ctx, r);
    *out_norm_key = JS_DupValue(ctx, nkey);
    *out_old_val = JS_UNDEFINED;
    return 1;
} TLR_HIDDEN void JS_TalariaCollectionUndo(JSContext *ctx, JSValueConst obj, JSValue norm_key, JSValue old_val, int action) {
    if (unlikely(!ctx || JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT)) {
        JS_FreeValue(ctx, norm_key);
        if (action == 2) JS_FreeValue(ctx, old_val);
        return;
    }
    JSObject *p = JS_VALUE_GET_OBJ(obj);
    JSMapState *s = p ? (JSMapState *)p->u.opaque : NULL;
    if (unlikely(!s)) {
        JS_FreeValue(ctx, norm_key);
        if (action == 2) JS_FreeValue(ctx, old_val);
        return;
    }
    if (action == 1) {
        int is_set = (p->class_id == JS_CLASS_SET) ? 1 : 0;
        JSValue dr = js_map_delete(ctx, obj, 1, (JSValueConst *)&norm_key, is_set ? MAGIC_SET : 0);
        if (!JS_IsException(dr)) JS_FreeValue(ctx, dr);
    } else if (action == 2) {
        JSMapRecord *mr = map_find_record(ctx, s, norm_key);
        if (mr) {
            JSValue cur_v = mr->value;
            mr->value = old_val;
            JS_FreeValue(ctx, cur_v);
        } else {
            JS_FreeValue(ctx, old_val);
        }
    }
    JS_FreeValue(ctx, norm_key);
} TLR_HIDDEN JSValue JS_TalariaNumberToStringRadix(JSContext *ctx, double d, int radix, int check_only) {
    if (unlikely(!ctx || JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_NUMBER]) != JS_TAG_OBJECT)) return JS_FALSE;
    int intact = tlr_check_builtin_cfunc_magic(JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_NUMBER]), JS_ATOM_toString, js_number_toString, 0);
    if (check_only) return intact ? JS_TRUE : JS_FALSE;
    if (unlikely(!intact || radix < 2 || radix > 36)) return JS_UNINITIALIZED;
    JSValue nv = JS_NewFloat64(ctx, d); JSValue rv = JS_NewInt32(ctx, radix);
    return js_number_toString(ctx, nv, 1, (JSValueConst *)&rv, 0);
} TLR_HIDDEN JSAtom JS_TalariaSymbolToAtom(JSRuntime *rt, JSValueConst sym) {
    if (unlikely(!rt || JS_VALUE_GET_TAG(sym) != JS_TAG_SYMBOL)) return JS_ATOM_NULL;
    return js_get_atom_index(rt, (JSAtomStruct *)JS_VALUE_GET_PTR(sym));
} static void tlr_on_free_runtime(JSRuntime *rt) {
    if (!rt) return; const TlrZeroFrameTable *tbl = NULL;
    tlr_spin_lock(&g_tlr_rt_lock); for (uint32_t i = 0; i < g_tlr_rt_cap; i++) {
        if (g_tlr_rt_slots[i].rt == rt) { tbl = g_tlr_rt_slots[i].table;
            memset(&g_tlr_rt_slots[i], 0, sizeof(g_tlr_rt_slots[i]));
            if (g_tlr_rt_live > 0 && --g_tlr_rt_live == 0) { free(g_tlr_rt_slots); g_tlr_rt_slots = NULL; g_tlr_rt_cap = 0; }
            tlr_atomic_inc_u64(&g_tlr_epoch); break; }
    } tlr_spin_unlock(&g_tlr_rt_lock);
    if (tbl && tbl->free_rt) tbl->free_rt(rt); if (g_tlr_tls_rt == rt) { g_tlr_tls_rt = NULL; g_tlr_tls_ctx = NULL; g_tlr_tls_table = NULL; }
} static void tlr_unbind_bytecode(JSContext *ctx, JSFunctionBytecode *b) {
    if (!b || !tlr_bc_has_kernel(b)) return;
#ifdef QJS_TALARIA_INLINE_BC
    uint8_t orig_fk = b->tlr_orig_fk; b->tlr_kernel_id = 0; b->tlr_deopt_cnt = 0; b->tlr_orig_fk = 0;
    JSRuntime *rt = ctx ? ctx->rt : (b->realm ? b->realm->rt : NULL); if (b->tjit_code && rt) {
        TJitCode *jc = b->tjit_code; if (jc->entry == (uint8_t *)(uintptr_t)tlr_tjit_state_entry || (rt->tjit_rt && jc->entry == rt->tjit_rt->tlr_state_entry)) {
            b->tjit_code = NULL;
            if (rt->tjit_rt) { jc->disabled = 1u; tjit_sync_code_call_entries(rt->tjit_rt, jc); }
            if (rt->tjit_rt) { jc->next_retired = rt->tjit_rt->retired_code_list; rt->tjit_rt->retired_code_list = jc; }
            else free(jc);
        } }
    FRAME_KIND(b) = orig_fk;
    if (unlikely(!b->byte_code_buf && b->lazy_state && (ctx || b->realm)))
        (void)qjs_lazy_materialize_func(ctx ? ctx : b->realm, b);
    if (b->byte_code_buf && b->tjit_hotness != UINT32_MAX && b->tjit_hotness < 64u) b->tjit_hotness = 64u;
#else
    (void)ctx; uint8_t orig_fk = 0;
#ifndef QJS_TALARIA_FK_KERNEL
    b->tlr_has_kernel = 0;
#endif
    tlr_spin_lock(&g_tlr_meta_lock); TlrBcMetaEntry *e = tlr_meta_find_locked(b);
    if (e) {
        orig_fk = e->orig_fk; e->kernel_id = 0; e->wire_meta = 0; e->deopt_cnt = 0; e->orig_fk = 0; tlr_atomic_inc_u64(&g_tlr_meta_epoch);
    }
    tlr_spin_unlock(&g_tlr_meta_lock);
#ifdef FRAME_KIND
    FRAME_KIND(b) = orig_fk;
#else
    (void)orig_fk;
#endif
#endif
} static void tlr_stash_pending_kid(JSFunctionBytecode *b, uint16_t kid1) {
    uint16_t tagged = (uint16_t)(0x8000u | (kid1 & 0x7FFFu));
#ifdef QJS_TALARIA_INLINE_BC
    b->tlr_kernel_id = 0; b->tlr_deopt_cnt = (uint8_t)(tagged & 0xFFu);
    b->tlr_orig_fk = (uint8_t)((tagged >> 8) & 0xFFu);
#else
#ifndef QJS_TALARIA_FK_KERNEL
    b->tlr_has_kernel = 0;
#endif
    tlr_spin_lock(&g_tlr_meta_lock); TlrBcMetaEntry *e = tlr_meta_upsert_locked(b);
    if (e) {
        e->kernel_id = 0; e->wire_meta = tagged; tlr_atomic_inc_u64(&g_tlr_meta_epoch);
    }
    tlr_spin_unlock(&g_tlr_meta_lock);
#endif
} static TLR_NOINLINE int tlr_lazy_prepare_call(JSContext *ctx, JSFunctionBytecode *b, const TlrZeroFrameTable *tbl, const TlrZeroFrameDesc *desc) {
    if (tbl->ensure_ctx && g_tlr_tls_ctx != ctx) {
        tlr_spin_lock(&g_tlr_rt_lock); TlrRtSlotEntry *sl = tlr_find_or_alloc_rt_slot_locked(ctx->rt, 1);
        int need_init = (sl && sl->inited_ctx != ctx); tlr_spin_unlock(&g_tlr_rt_lock);
        if (need_init) {
            if (!tbl->ensure_ctx(ctx)) return 0;
            tlr_spin_lock(&g_tlr_rt_lock); sl = tlr_find_or_alloc_rt_slot_locked(ctx->rt, 0); if (sl) sl->inited_ctx = ctx; tlr_spin_unlock(&g_tlr_rt_lock);
        }
        g_tlr_tls_ctx = ctx;
    }
    uint16_t ncap = (uint16_t)(desc->num_captures & 0x3FFFu);
    if (ncap > 0 && tlr_atomic_load_u16(&desc->cap_map[0]) == 65535u) {
        for (int k = (int)ncap - 1; k >= 0; k--) {
            JSAtom ca = JS_NewAtom(ctx, desc->capture_names[k]); if (ca == JS_ATOM_NULL) return 0;
            int found = -1; for (int i = 0; i < b->closure_var_count; i++) if (b->closure_var[i].var_name == ca) { found = i; break; }
            JS_FreeAtom(ctx, ca); if (found < 0) return 0;
            tlr_spin_lock(&g_tlr_rt_lock); tlr_atomic_store_u16(&desc->cap_map[k], (uint16_t)found); tlr_spin_unlock(&g_tlr_rt_lock);
        }
    }
    return 1;
} static void tlr_bind_or_stash_bytecode(JSContext *ctx, JSFunctionBytecode *b, uint16_t kid1) {
    if (!ctx || !b || kid1 == 0 || kid1 > 32767u) return;
    if (b->func_kind != JS_FUNC_NORMAL || b->is_derived_class_constructor) return;
    if (getenv("TALARIA_DISABLE_AOT")) { tlr_stash_pending_kid(b, kid1); return; }
    const TlrZeroFrameTable *tbl = tlr_fast_rt_table(ctx->rt);
    if (!tbl || !tbl->descs || (uint32_t)(kid1 - 1u) >= tbl->count || !tbl->descs[kid1 - 1u].fn ||
        (tbl->descs[kid1 - 1u].num_captures & 0x8000u) != 0u) {
        tlr_stash_pending_kid(b, kid1);
        return;
    }
#ifdef QJS_TALARIA_INLINE_BC
    b->tlr_orig_fk = FRAME_KIND(b); b->tlr_deopt_cnt = 0;
    b->tlr_kernel_id = kid1; FRAME_KIND(b) = 0x80u;
    JSRuntime *rt = ctx->rt; TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (jrt && tjit_is_enabled_rt(rt) && (tbl->descs[kid1 - 1u].num_captures & 0x4000u) != 0u && !getenv("TALARIA_REQUIRE_HITS")) {
        b->tlr_kernel_id = 0; FRAME_KIND(b) = b->tlr_orig_fk; b->tlr_orig_fk = 0;
        tlr_stash_pending_kid(b, kid1);
        return;
    }
    if (jrt && tjit_is_enabled_rt(rt)) {
#if defined(__aarch64__)
        (void)tjit_a64_ensure_direct_call_stub(jrt);
#else
        (void)tjit_ensure_direct_call_stub(jrt); (void)tjit_ensure_proto_call_stub(jrt);
#endif
        if (jrt->tlr_dcs_entry) { TJitCode *jc = (TJitCode *)calloc(1, sizeof(TJitCode));
            if (jc) { jc->owner_bc = (void *)b;
                jc->orig_frame_kind = b->tlr_orig_fk; jc->entry = jrt->tlr_state_entry ? jrt->tlr_state_entry : (uint8_t *)(uintptr_t)tlr_tjit_state_entry;
                jc->fast_call_entry = jrt->tlr_dcs_entry; jc->direct_entry = jrt->tlr_dcs_entry;
                jc->direct_borrow_entry = jrt->tlr_dcs_entry; jc->proto_call_entry = jrt->tlr_pcs_entry;
                jc->folded_entry_off = 1u; jc->flags = 1u | 16u | 64u | 524288u | 1048576u;
                jc->tier = 2u; jc->tier2_countdown = 0u;
                jc->bytecode_len = (b->byte_code_len > 16) ? (uint32_t)b->byte_code_len : 16u; b->tjit_code = jc;
            } }
    }
#else
    uint8_t orig_fk = 0;
#ifdef FRAME_KIND
    orig_fk = (FRAME_KIND(b) == 0x40u) ? 0u : FRAME_KIND(b);
#endif
    tlr_spin_lock(&g_tlr_meta_lock); TlrBcMetaEntry *e = tlr_meta_upsert_locked(b);
    if (!e) { tlr_spin_unlock(&g_tlr_meta_lock); return; }
    if (e->kernel_id != 0) orig_fk = e->orig_fk;
    e->kernel_id = kid1; e->wire_meta = 0; e->deopt_cnt = 0; e->orig_fk = orig_fk;
#ifndef QJS_TALARIA_FK_KERNEL
    b->tlr_has_kernel = 1;
#endif
    tlr_atomic_inc_u64(&g_tlr_meta_epoch); tlr_spin_unlock(&g_tlr_meta_lock);
#ifdef FRAME_KIND
    FRAME_KIND(b) = 0x40u;
#endif
#endif
} static inline int tlr_bump_deopt_and_check_unbind(JSFunctionBytecode *b) {
#ifdef QJS_TALARIA_INLINE_BC
    return (++b->tlr_deopt_cnt >= 4u);
#else
    int unbind = 0; tlr_spin_lock(&g_tlr_meta_lock);
    TlrBcMetaEntry *e = tlr_meta_find_locked(b); if (e && ++e->deopt_cnt >= 4u) unbind = 1;
    tlr_spin_unlock(&g_tlr_meta_lock); return unbind;
#endif
} static TLR_HOT int tlr_invoke_bytecode_kernel(
    JSContext *ctx, JSFunctionBytecode *b, JSObject *func_obj, JSValueConst this_val, int argc, JSValueConst *argv, JSValue *out_ret)
{ if (unlikely(ctx->rt->interrupt_handler != NULL)) {
        if (__js_poll_interrupts(ctx)) { *out_ret = JS_EXCEPTION; return 1; } }
#ifdef QJS_TALARIA_INLINE_BC
    if (unlikely(!b->byte_code_buf && b->lazy_state && ctx->rt->tjit_rt != NULL))
        (void)qjs_lazy_materialize_func(ctx, b);
#endif
#ifdef QJS_TALARIA_INLINE_BC
    uint16_t kid1 = b->tlr_kernel_id;
#else
    uint16_t kid1 = tlr_bc_fast_kid(b);
#endif
    const TlrZeroFrameTable *tbl = tlr_fast_rt_table(ctx->rt); if (likely(kid1 != 0 && tbl && (uint32_t)(kid1 - 1u) < tbl->count)) {
        const TlrZeroFrameDesc *desc = &tbl->descs[kid1 - 1u];
        if (unlikely((g_tlr_tls_ctx != b->realm && tbl->ensure_ctx) || ((desc->num_captures & 0x3FFFu) > 0 && tlr_atomic_load_u16(&desc->cap_map[0]) == 65535u))) {
            if (!tlr_lazy_prepare_call(b->realm, b, tbl, desc)) { tlr_unbind_bytecode(ctx, b); goto fb_call; } }
        int rc = desc->fn(b->realm, b, func_obj, this_val, argc, (const JSValue *)argv, desc->cap_map, out_ret);
        if (likely(rc == 0)) return 0; if (rc == -2) { tlr_unbind_bytecode(ctx, b); return 0; }
        if (rc > 0) return 1; if (tlr_bump_deopt_and_check_unbind(b)) tlr_unbind_bytecode(ctx, b);
    } fb_call:; JSValue fn_val = JS_MKPTR(JS_TAG_OBJECT, func_obj);
#ifdef FRAME_KIND
    JSValue fb_res = JS_LegacyCallInternal(ctx, fn_val, this_val, JS_UNDEFINED, argc, argv, (1 << 1) | (1 << 15));
#else
    JSValue fb_res = JS_CallInternal(ctx, fn_val, this_val, JS_UNDEFINED, argc, argv, (1 << 1) | (1 << 15));
#endif
    *out_ret = fb_res;
    return unlikely(JS_IsException(fb_res)) ? 1 : 0; }
static TLR_NOINLINE TLR_UNUSED JSValue tlr_invoke_bytecode_kernel_val(JSContext *ctx, JSFunctionBytecode *b, JSObject *func_obj, JSValueConst this_val, int argc, JSValueConst *argv) { JSValue rv; (void)tlr_invoke_bytecode_kernel(ctx, b, func_obj, this_val, argc, argv, &rv); return rv; }
#ifdef QJS_TALARIA_INLINE_BC
static void tlr_tjit_state_entry(TJitState *st) { JSValue ret;
    JSObject *fn = JS_VALUE_GET_OBJ(st->func_obj);
    int rc = tlr_invoke_bytecode_kernel(st->ctx, st->b, fn, st->this_obj, st->argc, (JSValueConst *)st->arg_buf, &ret);
    if (likely(rc == 0)) { st->result = ret; st->exit_kind = TJIT_EXIT_RETURN; } else { st->exit_kind = TJIT_EXIT_EXCEPTION; }
} static TLR_HOT int tlr_tjit_dcs_handler(TJitState *st, JSValue *call_argv, int argc, int call_mode) {
    JSContext *ctx = st->ctx; JSObject *fn = JS_VALUE_GET_OBJ(call_argv[-1]);
    JSFunctionBytecode *b = fn->u.func.function_bytecode; JSValue tval = (call_mode & 1) ? call_argv[-2] : JS_UNDEFINED;
    JSValue res; int rc = tlr_invoke_bytecode_kernel(ctx, b, fn, tval, argc, (JSValueConst *)call_argv, &res);
    if (likely(rc == 0)) return tjit_cf_commit_ok(ctx, fn, call_argv, argc, call_mode, res);
    return tjit_cf_commit_exc(ctx, st, call_argv, argc, call_mode); }
#if defined(__x86_64__) || defined(_M_X64)
static TLR_HOT int tlr_tjit_pcs_handler( TJitState *st, JSObject *recv, JSObject *mo,
    JSValue *argv, uint64_t argc_bor, JSValue *out_ret) {
    JSContext *ctx = st->ctx; int argc = (int)(uint32_t)argc_bor;
    int is_borrowed = (argc_bor >> 32) != 0; JSFunctionBytecode *b = mo->u.func.function_bytecode;
    JSValue this_val = JS_MKPTR(JS_TAG_OBJECT, recv);
    int rc = tlr_invoke_bytecode_kernel(ctx, b, mo, this_val, argc, (JSValueConst *)argv, out_ret); if (likely(rc == 0)) {
        if (!is_borrowed) { for (int i = 0; i < argc; i++) tjit_dec_or_free_val(ctx, argv[i]);
        } return 0;
    } if (is_borrowed) tjit_materialize_borrowed_call_frame(argv, (uint32_t)argc, 2u);
    tjit_ensure_sf_for_cfunc(st); tjit_capture_backtrace_if_needed(ctx);
    return 1; }
#endif
#endif
#ifdef QJS_TALARIA_X86_TVM_BRIDGE
TLR_HIDDEN TLR_HOT int tlr_tvm_bridge( JSFrameRegisterState *state, JSContext *ctx, JSObject *fn,
    JSValue *argv, int argc, int is_method) {
    JSFunctionBytecode *b = fn->u.func.function_bytecode; JSValue tval = is_method ? argv[-2] : JS_UNDEFINED;
    if (unlikely(ctx->rt->interrupt_handler != NULL)) { if (__js_poll_interrupts(ctx)) {
            state->result = JS_EXCEPTION; state->exception_pending = 1; return 1; }
    }
#ifdef QJS_TALARIA_INLINE_BC
    uint16_t kid1 = b->tlr_kernel_id;
#else
    uint16_t kid1 = tlr_bc_fast_kid(b);
#endif
    const TlrZeroFrameTable *tbl = tlr_fast_rt_table(ctx->rt); if (likely(kid1 != 0 && tbl && (uint32_t)(kid1 - 1u) < tbl->count)) {
        const TlrZeroFrameDesc *desc = &tbl->descs[kid1 - 1u];
        if (unlikely((g_tlr_tls_ctx != b->realm && tbl->ensure_ctx) || ((desc->num_captures & 0x3FFFu) > 0 && tlr_atomic_load_u16(&desc->cap_map[0]) == 65535u))) {
            if (!tlr_lazy_prepare_call(b->realm, b, tbl, desc)) { tlr_unbind_bytecode(ctx, b); goto tvm_fb; } }
        int rc = desc->fn(b->realm, b, fn, tval, argc, (const JSValue *)argv, desc->cap_map, &state->result);
        if (likely(rc == 0)) return 0; if (rc == -2) { tlr_unbind_bytecode(ctx, b); return 0; }
        if (rc > 0) { state->exception_pending = 1; return 1; } if (tlr_bump_deopt_and_check_unbind(b)) tlr_unbind_bytecode(ctx, b);
    } tvm_fb:; js_frame_begin_c(state);
    JSValue fn_val = JS_MKPTR(JS_TAG_OBJECT, fn);
    state->result = JS_LegacyCallInternal(ctx, fn_val, tval, JS_UNDEFINED, argc, (JSValueConst *)argv, (1 << 1) | (1 << 15));
    state->exception_pending = JS_IsException(state->result); js_frame_finish_c(state);
    return state->exception_pending; }
#endif
#if defined(__wasm32__)
TLR_HIDDEN int JS_TalariaWasmJitAvailable(void) {
#if defined(QJS_WASM_JIT_ACTIVE) && QJS_WASM_JIT_ACTIVE && !((defined(QJS_WASM_FALLBACK_PORTABLE) && QJS_WASM_FALLBACK_PORTABLE) || (defined(QJS_WASM_TAILCALL) && !QJS_WASM_TAILCALL))
    return (qjs_wjit_host_compile_cb > 0 && qjs_wjit_mode() == 1) ? 1 : 0;
#elif defined(QJS_WASM_JIT_ACTIVE) && QJS_WASM_JIT_ACTIVE && defined(QJS_TURBO_BACKEND_ID) && (QJS_TURBO_BACKEND_ID == 0)
    return (qjs_wjit_host_compile_cb > 0 && qjs_wjit_mode() == 1) ? 1 : 0;
#else
    return 0;
#endif
}
TLR_HIDDEN int32_t JS_TalariaWasmJitCompile(const uint8_t *wasm_ptr, uint32_t wasm_len, uint32_t slot_or_uid) {
#if defined(QJS_WASM_JIT_ACTIVE) && QJS_WASM_JIT_ACTIVE
    if (wasm_len == 0u) {
        if (qjs_wjit_host_compile_cb > 0 && slot_or_uid > 0u) {
            QJSWasmJitHostCompileFn hfn = (QJSWasmJitHostCompileFn)(uintptr_t)qjs_wjit_host_compile_cb;
            return hfn(NULL, 0u, slot_or_uid);
        }
        return 0;
    }
    if (qjs_wjit_host_compile_cb > 0 && qjs_wjit_mode() == 1) {
        QJSWasmJitHostCompileFn hfn = (QJSWasmJitHostCompileFn)(uintptr_t)qjs_wjit_host_compile_cb;
        int32_t slot = hfn(wasm_ptr, wasm_len, slot_or_uid);
        if (slot > 0)
            qjs_wjit_stat_l2_compiled++;
        return slot;
    }
#endif
    (void)wasm_ptr; (void)wasm_len; (void)slot_or_uid;
    return 0;
}
#endif
"""
    src += bridge_impl
    fnd_path.write_text(src, encoding="utf-8", newline="\n")
    return has_tjit


def patch_property_wire_h(pw_path: Path) -> None:
    src = pw_path.read_text(encoding="utf-8")
    if "emit_tlr_meta" in src:
        return

    src = replace_once(
        src,
        "    assert(idx <= 16);\n    bc_put_u16(s, flags);\n    bc_put_u8(s, b->is_strict_mode);",
        """    uint16_t tlr_ser_kid = 0, tlr_ser_cid = 0;
    tlr_bc_get_wire_meta(b, &tlr_ser_kid, &tlr_ser_cid);
    int emit_tlr_meta = (tlr_ser_kid != 0 || tlr_ser_cid != 0);
    bc_set_flags(&flags, &idx, emit_tlr_meta, 1);
    assert(idx <= 16);
    bc_put_u16(s, flags);
    bc_put_u8(s, b->is_strict_mode);
    if (emit_tlr_meta) {
        bc_put_leb128(s, tlr_ser_kid);
        bc_put_leb128(s, tlr_ser_cid);
    }""",
        "JS_WriteFunctionTag bit-14",
    )

    src = replace_once(
        src,
        '    has_debug_info = bc_get_flags(v16, &idx, 1); has_source_offset = bc_get_flags(v16, &idx, 1); has_header_pc2line_len = bc_get_flags(v16, &idx, 1); if ((has_source_offset || has_header_pc2line_len) && !has_debug_info) { JS_ThrowSyntaxError(ctx, "invalid function debug flags"); goto fail; }\n    if (bc_get_u8(s, &v8))\n        goto fail;\n    bc.is_strict_mode = (v8 > 0);',
        """    has_debug_info = bc_get_flags(v16, &idx, 1); has_source_offset = bc_get_flags(v16, &idx, 1); has_header_pc2line_len = bc_get_flags(v16, &idx, 1);
    int has_tlr_meta = bc_get_flags(v16, &idx, 1);
    uint16_t tlr_ser_kid = 0, tlr_ser_cid = 0;
    if ((has_source_offset || has_header_pc2line_len) && !has_debug_info) { JS_ThrowSyntaxError(ctx, "invalid function debug flags"); goto fail; }
    if (bc_get_u8(s, &v8))
        goto fail;
    bc.is_strict_mode = (v8 > 0);
    if (has_tlr_meta) {
        if (bc_get_leb128_u16(s, &tlr_ser_kid) || bc_get_leb128_u16(s, &tlr_ser_cid))
            goto fail;
    }""",
        "JS_ReadFunctionTag bit-14 read",
    )

    src = replace_once(
        src,
        " nodebug:\n    b->realm = JS_DupContext(ctx);\n    return obj;",
        """ nodebug:
    b->realm = JS_DupContext(ctx);
    if (tlr_ser_kid != 0)
        tlr_bind_or_stash_bytecode(ctx, b, tlr_ser_kid);
    else if (tlr_ser_cid != 0)
        tlr_bc_set_cmp_id(b, tlr_ser_cid);
    return obj;""",
        "JS_ReadFunctionTag nodebug bind",
    )

    pw_path.write_text(src, encoding="utf-8", newline="\n")


def patch_vm_s(vm_s_path: Path, has_tjit: bool) -> None:
    src = vm_s_path.read_text(encoding="utf-8")
    if "tlr_tvm_bridge" in src:
        return

    chk_clean = (
        "cmp WORD PTR [r9+148], 0\njne interp_tlr_zero_frame_call"
        if has_tjit
        else "cmp BYTE PTR [r9+23], 64\nje interp_tlr_zero_frame_call"
    )
    chk_dirty = (
        "cmp WORD PTR [r9+148], 0\njne dirty_interp_tlr_zero_frame_call"
        if has_tjit
        else "cmp BYTE PTR [r9+23], 64\nje dirty_interp_tlr_zero_frame_call"
    )

    src = replace_once(
        src,
        ".intel_syntax noprefix\n",
        ".hidden tlr_tvm_bridge\n.intel_syntax noprefix\n",
        "vm.S .hidden",
    )
    src = replace_once(
        src,
        "cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\ntest BYTE PTR [r9+23], 1\njz interp_slow",
        f"cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_clean}\ntest BYTE PTR [r9+23], 1\njz interp_slow",
        "vm.S interp_prepare_call",
    )
    if "cmp eax, 128\nje linux_forward_original_host" in src:
        src = replace_once(
            src,
            "cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\ncmp eax, 128\nje linux_forward_original_host",
            f"cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_clean}\nmovzx eax, BYTE PTR [r9+23]\ncmp eax, 128\nje linux_forward_original_host",
            "vm.S interp_meta_prepare_call",
        )
    elif "movzx eax, BYTE PTR [r9+23]\ntest al, 1\njz linux_forward_original_host" in src:
        src = replace_once(
            src,
            "cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\ntest al, 1\njz linux_forward_original_host",
            f"cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_clean}\nmovzx eax, BYTE PTR [r9+23]\ntest al, 1\njz linux_forward_original_host",
            "vm.S interp_meta_prepare_call non-tjit",
        )
    elif (
        "cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\nand eax, 21"
        in src
    ):
        src = replace_once(
            src,
            "cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\nand eax, 21",
            f"cmp WORD PTR [rdx+18], 13\njne interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_clean}\nmovzx eax, BYTE PTR [r9+23]\nand eax, 21",
            "vm.S interp_meta_prepare_call non-tjit leaf",
        )

    def make_tramp(lbl_pfx: str, rel_lbl: str, exc_lbl: str, tail_lbl: str) -> str:
        return (
            f"{lbl_pfx}interp_tlr_zero_frame_call:\n"
            "mov eax, DWORD PTR [rsp+56]\nadd r12, rax\nmov eax, DWORD PTR [rsp+48]\nlea eax, [rax+rcx+1]\n"
            "or eax, DWORD PTR [rsp+52]\nmov WORD PTR [rbp+126], ax\npush rdi\npush rsi\nmov rdi, rbx\n"
            "mov r9d, DWORD PTR [rsp+64]\nmov eax, ecx\nmov rcx, r8\nmov r8d, eax\ncall tlr_tvm_bridge\n"
            f"pop rsi\npop rdi\ntest eax, eax\njnz {lbl_pfx}interp_tlr_zf_exc\nmovdqu xmm0, XMMWORD PTR [rbx+40]\n"
            "mov r11, r13\nmovzx r10d, WORD PTR [rbp+126]\nand r10d, 32767\nshl r10, 4\nneg r10\n"
            f"add r10, r11\nmov r13, r10\nmov DWORD PTR [rsp+60], 1\njmp {rel_lbl}\n{lbl_pfx}interp_tlr_zf_exc:\n"
            "mov QWORD PTR [rbp+48], r12\nmov QWORD PTR [rbp+104], r13\nmov QWORD PTR [rbx], rbp\n"
            f"mov QWORD PTR [rbx+16], r12\nmov QWORD PTR [rbx+24], r13\njmp {exc_lbl}\n{tail_lbl}:"
        )

    src = replace_once(
        src,
        "\njmp interp_exit\ninterp_return:",
        "\njmp interp_exit\n"
        + make_tramp("", "interp_release_values", "interp_host_exception", "interp_return"),
        "vm.S clean_tramp",
    )
    src = replace_once(
        src,
        "cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\ntest BYTE PTR [r9+23], 1\njz dirty_interp_slow",
        f"cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_dirty}\ntest BYTE PTR [r9+23], 1\njz dirty_interp_slow",
        "vm.S dirty_interp_prepare_call",
    )
    if "cmp eax, 128\nje dirty_linux_forward_original_host" in src:
        src = replace_once(
            src,
            "cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\ncmp eax, 128\nje dirty_linux_forward_original_host",
            f"cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_dirty}\nmovzx eax, BYTE PTR [r9+23]\ncmp eax, 128\nje dirty_linux_forward_original_host",
            "vm.S dirty_interp_meta_prepare_call",
        )
    elif "movzx eax, BYTE PTR [r9+23]\ntest al, 1\njz dirty_linux_forward_original_host" in src:
        src = replace_once(
            src,
            "cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\ntest al, 1\njz dirty_linux_forward_original_host",
            f"cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_dirty}\nmovzx eax, BYTE PTR [r9+23]\ntest al, 1\njz dirty_linux_forward_original_host",
            "vm.S dirty_interp_meta_prepare_call non-tjit",
        )
    elif (
        "cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\nand eax, 21"
        in src
    ):
        src = replace_once(
            src,
            "cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\nmovzx eax, BYTE PTR [r9+23]\nand eax, 21",
            f"cmp WORD PTR [rdx+18], 13\njne dirty_interp_host_call\nmov r9, QWORD PTR [rdx+48]\n{chk_dirty}\nmovzx eax, BYTE PTR [r9+23]\nand eax, 21",
            "vm.S dirty_interp_meta_prepare_call non-tjit leaf",
        )
    src = replace_once(
        src,
        "\njmp interp_exit\ndirty_interp_call_capture_size:",
        "\njmp interp_exit\n"
        + make_tramp(
            "dirty_",
            "publish_interp_release_values",
            "dirty_interp_host_exception",
            "dirty_interp_call_capture_size",
        ),
        "vm.S dirty_tramp",
    )
    vm_s_path.write_text(src, encoding="utf-8", newline="\n")


def refresh_x86_receipts(native_dir: Path) -> None:
    prop_json = native_dir / "PROPERTIES.json"
    if prop_json.exists() and (native_dir / "quickjs-linux-property-wire.h").exists():
        prd = json.loads(prop_json.read_text(encoding="utf-8"))
        prd["wire_sha256"] = sha256_file(native_dir / "quickjs-linux-property-wire.h")
        prop_json.write_text(json.dumps(prd, indent=2) + "\n", encoding="utf-8")
    vm_sha = sha256_file(native_dir / "quickjs-linux-vm.S")
    fnd_sha = sha256_file(native_dir / "quickjs-linux-foundation.c")
    vm_json = native_dir / "VM.json"
    if vm_json.exists():
        vd = json.loads(vm_json.read_text(encoding="utf-8"))
        vd["assembly_sha256"] = vm_sha
        vm_json.write_text(json.dumps(vd, indent=2) + "\n", encoding="utf-8")
    prep_json = native_dir / "PREPARE.json"
    if prep_json.exists():
        pd = json.loads(prep_json.read_text(encoding="utf-8"))
        pd["generated_source_sha256"] = fnd_sha
        pd["vm_assembly_sha256"] = vm_sha
        if "c_workers" in pd and isinstance(pd["c_workers"], dict):
            for k in list(pd["c_workers"].keys()):
                kp = native_dir / k
                if kp.exists():
                    pd["c_workers"][k] = sha256_file(kp)
        prep_json.write_text(json.dumps(pd, indent=2) + "\n", encoding="utf-8")


def refresh_arm64_receipts(native_dir: Path) -> None:
    wire_sha = sha256_file(native_dir / "interpreter-aarch64-own-wire.h")
    ph_json = native_dir / "PROPERTY-HINTS.json"
    if ph_json.exists():
        phd = json.loads(ph_json.read_text(encoding="utf-8"))
        phd["wire_sha256"] = wire_sha
        ph_json.write_text(json.dumps(phd, indent=2) + "\n", encoding="utf-8")
    vm_json = native_dir / "VM.json"
    if vm_json.exists():
        vd = json.loads(vm_json.read_text(encoding="utf-8"))
        vd["core_sha256"] = sha256_file(native_dir / "quickjs-aarch64.c")
        if "property_hints" in vd and isinstance(vd["property_hints"], dict):
            vd["property_hints"]["wire_sha256"] = wire_sha
        if ph_json.exists():
            vd["property_hints_receipt_sha256"] = sha256_file(ph_json)
        vm_json.write_text(json.dumps(vd, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--native-dir", type=Path, required=True)
    ap.add_argument("--backports-dir", type=Path, default=None)
    ap.add_argument(
        "--backend",
        choices=["linux-x86_64", "macos-x86_64", "arm64", "win64", "portable", "wasm32"],
        default="linux-x86_64",
    )
    args = ap.parse_args()
    nd = args.native_dir.resolve()
    nd.mkdir(parents=True, exist_ok=True)

    if args.backend in ("linux-x86_64", "macos-x86_64"):
        has_tjit = patch_foundation_c(nd / "quickjs-linux-foundation.c", args.backend)
        patch_property_wire_h(nd / "quickjs-linux-property-wire.h")
        patch_vm_s(nd / "quickjs-linux-vm.S", has_tjit)
        refresh_x86_receipts(nd)
    elif args.backend == "arm64":
        patch_foundation_c(nd / "quickjs-aarch64.c", "arm64")
        patch_property_wire_h(nd / "interpreter-aarch64-own-wire.h")
        refresh_arm64_receipts(nd)
    elif args.backend == "win64":
        bp = (args.backports_dir or (nd.parent / "backports")).resolve()
        wire_dst = nd / "quickjs-win64-property-wire.h"
        shutil.copyfile(bp / "quickjs-portable-regexp-wire.h", wire_dst)
        patch_property_wire_h(wire_dst)
        fnd = nd / "quickjs-win64-foundation.c"
        ftxt = fnd.read_text(encoding="utf-8").replace(
            '#include "quickjs-portable-regexp-wire.h"',
            '#include "quickjs-win64-property-wire.h"',
            1,
        )
        fnd.write_text(ftxt, encoding="utf-8", newline="\n")
        patch_foundation_c(fnd, "win64")
        prep = nd / "PREPARE.json"
        if prep.exists():
            pd = json.loads(prep.read_text(encoding="utf-8"))
            pd["foundation_c_sha256"] = sha256_file(fnd)
            prep.write_text(json.dumps(pd, indent=2) + "\n", encoding="utf-8", newline="\n")
    elif args.backend == "portable":
        bp = (args.backports_dir or (nd.parent / "backports")).resolve()
        wire_src = bp / "quickjs-portable-regexp-wire.h"
        fnd = nd / "quickjs-portable-foundation.c"
        ftxt = (bp / "quickjs.c").read_text(encoding="utf-8")
        if wire_src.exists() and '#include "quickjs-portable-regexp-wire.h"' in ftxt:
            wire_dst = nd / "quickjs-portable-property-wire.h"
            shutil.copyfile(wire_src, wire_dst)
            patch_property_wire_h(wire_dst)
            ftxt = ftxt.replace(
                '#include "quickjs-portable-regexp-wire.h"',
                '#include "quickjs-portable-property-wire.h"',
                1,
            )
            fnd.write_text(ftxt, encoding="utf-8", newline="\n")
        else:
            fnd.write_text(ftxt, encoding="utf-8", newline="\n")
            patch_property_wire_h(fnd)
        patch_foundation_c(fnd, "portable")
    elif args.backend == "wasm32":
        bp = (args.backports_dir or (nd.parent / "backports")).resolve()
        wire_src = bp / "quickjs-portable-regexp-wire.h"
        fnd = nd / "quickjs-wasm32.c"
        if not fnd.exists():
            fnd = nd / "quickjs-wasm32-portable.c"
        ftxt = fnd.read_text(encoding="utf-8")
        if wire_src.exists() and '#include "quickjs-portable-regexp-wire.h"' in ftxt:
            wire_dst = nd / "quickjs-wasm32-property-wire.h"
            shutil.copyfile(wire_src, wire_dst)
            patch_property_wire_h(wire_dst)
            ftxt = ftxt.replace(
                '#include "quickjs-portable-regexp-wire.h"',
                '#include "quickjs-wasm32-property-wire.h"',
                1,
            )
            fnd.write_text(ftxt, encoding="utf-8", newline="\n")
        else:
            patch_property_wire_h(fnd)
        patch_foundation_c(fnd, "portable")


if __name__ == "__main__":
    main()
