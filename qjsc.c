/*
 * QuickJS command line compiler
 *
 * Copyright (c) 2018-2026 Fabrice Bellard
 * Copyright (c) 2023-2026 Ben Noordhuis
 * Copyright (c) 2023-2026 Saúl Ibarra Corretgé
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <inttypes.h>
#include <string.h>
#include <assert.h>
#include <errno.h>

#include "cutils.h"
#include "quickjs-libc.h"

typedef enum {
    OUTPUT_C,
    OUTPUT_C_MAIN,
    OUTPUT_RAW,
} OutputTypeEnum;

typedef struct {
    char *name;
    char *short_name;
    int flags;
} namelist_entry_t;

typedef struct namelist_t {
    namelist_entry_t *array;
    int count;
    int size;
} namelist_t;

static namelist_t cname_list;
static namelist_t cmodule_list;
static namelist_t init_module_list;
static OutputTypeEnum output_type;
static FILE *outfile;
static const char *c_ident_prefix = "qjsc_";
static int strip;
static bool aot_mode = false;
#if !defined(__SANITIZE_ADDRESS__) && defined(__has_feature)
#if __has_feature(address_sanitizer)
#define __SANITIZE_ADDRESS__ 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) && (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)
__attribute__((weak, visibility("default"))) const char *__asan_default_options(void)
{
    return "detect_stack_use_after_return=0";
}
#endif

#ifdef QJS_HAS_TALARIA_AOT
extern const uint8_t qjsc_talaria[];
extern const uint32_t qjsc_talaria_size;
extern void talaria_self_init(JSContext *ctx);
JS_EXTERN void JS_TalariaRegisterTableRT(JSRuntime *rt, const void *table);

static JSRuntime *aot_rt = NULL;
static JSContext *aot_ctx = NULL;
static JSValue aot_session;

static void talaria_compiler_init(void)
{
    JSValue global_obj, create_fn;
    if (aot_ctx)
        return;
    aot_rt = JS_NewRuntime();
    if (!aot_rt) {
        fprintf(stderr, "qjsc: failed to create Talaria AOT runtime\n");
        exit(1);
    }
    JS_SetMaxStackSize(aot_rt, 6 * 1024 * 1024);
    js_std_init_handlers(aot_rt);
    aot_ctx = JS_NewContext(aot_rt);
    if (!aot_ctx) {
        fprintf(stderr, "qjsc: failed to create Talaria AOT context\n");
        exit(1);
    }
    talaria_self_init(aot_ctx);
    js_std_eval_binary(aot_ctx, qjsc_talaria, qjsc_talaria_size, 0);
    if (js_std_loop(aot_ctx)) {
        js_std_dump_error(aot_ctx);
        exit(1);
    }
    global_obj = JS_GetGlobalObject(aot_ctx);
    if (getenv("TALARIA_STRESS_ADMISSION") && getenv("TALARIA_STRESS_ADMISSION")[0] == '1') {
        JS_SetPropertyStr(aot_ctx, global_obj, "__TALARIA_STRESS_ADMISSION", JS_TRUE);
    }
    create_fn = JS_GetPropertyStr(aot_ctx, global_obj, "TalariaCreateSession");
    JS_FreeValue(aot_ctx, global_obj);
    if (!JS_IsFunction(aot_ctx, create_fn)) {
        JS_FreeValue(aot_ctx, create_fn);
        fprintf(stderr, "qjsc: embedded Talaria qbc missing TalariaCreateSession\n");
        exit(1);
    }
    aot_session = JS_Call(aot_ctx, create_fn, JS_UNDEFINED, 0, NULL);
    JS_FreeValue(aot_ctx, create_fn);
    if (JS_IsException(aot_session)) {
        js_std_dump_error(aot_ctx);
        exit(1);
    }
}

static uint8_t *talaria_transform_buf(JSContext *compile_ctx, const uint8_t *buf, size_t buf_len,
                                      const char *label, size_t *out_len)
{
    JSValue fn, args[2], res;
    const char *cstr;
    size_t tlen = 0;
    uint8_t *copy_buf;

    if (!aot_mode)
        return NULL;
    talaria_compiler_init();
    fn = JS_GetPropertyStr(aot_ctx, aot_session, "transformFile");
    args[0] = JS_NewStringLen(aot_ctx, (const char *)buf, buf_len);
    args[1] = JS_NewString(aot_ctx, label ? label : "<input>");
    res = JS_Call(aot_ctx, fn, aot_session, 2, args);
    JS_FreeValue(aot_ctx, args[0]);
    JS_FreeValue(aot_ctx, args[1]);
    JS_FreeValue(aot_ctx, fn);
    if (JS_IsException(res)) {
        if (getenv("TALARIA_VERBOSE"))
            js_std_dump_error(aot_ctx);
        else
            JS_FreeValue(aot_ctx, JS_GetException(aot_ctx));
        return NULL;
    }
    if (!JS_IsString(res)) {
        JS_FreeValue(aot_ctx, res);
        return NULL;
    }
    cstr = JS_ToCStringLen(aot_ctx, &tlen, res);
    if (!cstr) {
        JS_FreeValue(aot_ctx, res);
        return NULL;
    }
    copy_buf = js_malloc(compile_ctx, tlen + 1);
    if (copy_buf) {
        memcpy(copy_buf, cstr, tlen);
        copy_buf[tlen] = '\0';
        *out_len = tlen;
    }
    JS_FreeCString(aot_ctx, cstr);
    JS_FreeValue(aot_ctx, res);
    return copy_buf;
}

static void talaria_emit_c_registry(FILE *fo, bool register_default)
{
    char init_name[256];
    JSValue fn, args[2], res;
    const char *cstr;
    size_t clen = 0;

    if (!aot_mode)
        return;
    talaria_compiler_init();
    snprintf(init_name, sizeof(init_name), "%stalaria_init", c_ident_prefix);
    fn = JS_GetPropertyStr(aot_ctx, aot_session, "emitRegistryC");
    args[0] = JS_NewString(aot_ctx, init_name);
    args[1] = JS_NewBool(aot_ctx, register_default);
    res = JS_Call(aot_ctx, fn, aot_session, 2, args);
    JS_FreeValue(aot_ctx, args[0]);
    JS_FreeValue(aot_ctx, args[1]);
    JS_FreeValue(aot_ctx, fn);
    if (JS_IsException(res)) {
        js_std_dump_error(aot_ctx);
        exit(1);
    }
    cstr = JS_ToCStringLen(aot_ctx, &clen, res);
    if (!cstr) {
        JS_FreeValue(aot_ctx, res);
        fprintf(stderr, "qjsc: failed to materialize Talaria AOT C registry\n");
        exit(1);
    }
    fwrite(cstr, 1, clen, fo);
    fputc('\n', fo);
    JS_FreeCString(aot_ctx, cstr);
    JS_FreeValue(aot_ctx, res);
}

static void talaria_compiler_free(void)
{
    if (!aot_ctx)
        return;
    JS_FreeValue(aot_ctx, aot_session);
    aot_session = JS_UNDEFINED;
    js_std_free_handlers(aot_rt);
    JS_FreeContext(aot_ctx);
    aot_ctx = NULL;
    JS_FreeRuntime(aot_rt);
    aot_rt = NULL;
}

static void dump_hex(FILE *f, const uint8_t *buf, size_t len);

typedef struct {
    uint64_t hash;
    uint8_t *orig;
    size_t orig_len;
    uint8_t *xfm;
    size_t xfm_len;
} TalariaHarnessItem;

static uint64_t talaria_fnv1a64(const uint8_t *data, size_t len)
{
    uint64_t h = UINT64_C(14695981039346656037);
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint64_t)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h ? h : 1u;
}

static uint8_t *talaria_transform_malloc(const uint8_t *buf, size_t buf_len,
                                         const char *label, size_t *out_len)
{
    JSValue fn, args[2], res;
    const char *cstr;
    size_t tlen = 0;
    uint8_t *copy_buf;

    talaria_compiler_init();
    fn = JS_GetPropertyStr(aot_ctx, aot_session, "transformFile");
    args[0] = JS_NewStringLen(aot_ctx, (const char *)buf, buf_len);
    args[1] = JS_NewString(aot_ctx, label ? label : "<harness>");
    res = JS_Call(aot_ctx, fn, aot_session, 2, args);
    JS_FreeValue(aot_ctx, args[0]);
    JS_FreeValue(aot_ctx, args[1]);
    JS_FreeValue(aot_ctx, fn);
    if (JS_IsException(res)) {
        JS_FreeValue(aot_ctx, JS_GetException(aot_ctx));
        return NULL;
    }
    if (!JS_IsString(res)) {
        JS_FreeValue(aot_ctx, res);
        return NULL;
    }
    cstr = JS_ToCStringLen(aot_ctx, &tlen, res);
    if (!cstr) {
        JS_FreeValue(aot_ctx, res);
        return NULL;
    }
    copy_buf = malloc(tlen + 1u);
    if (copy_buf) {
        memcpy(copy_buf, cstr, tlen);
        copy_buf[tlen] = 0;
        *out_len = tlen;
    }
    JS_FreeCString(aot_ctx, cstr);
    JS_FreeValue(aot_ctx, res);
    return copy_buf;
}

static int talaria_emit_harness_bundle(const char *manifest_path, const char *out_path)
{
    size_t mlen = 0, pos = 0, count = 0, cap = 0, bcap = 16, i;
    uint8_t *mbuf = js_load_file(NULL, &mlen, manifest_path);
    TalariaHarnessItem *items = NULL;
    uint32_t *buckets = NULL;
    FILE *fo;

    if (!mbuf && mlen != 0) {
        perror(manifest_path);
        return 1;
    }
    aot_mode = true;
    talaria_compiler_init();

    while (pos + 4u <= mlen) {
        uint32_t lbl_len = (uint32_t)mbuf[pos] | ((uint32_t)mbuf[pos + 1] << 8) |
                           ((uint32_t)mbuf[pos + 2] << 16) | ((uint32_t)mbuf[pos + 3] << 24);
        char lbl[256];
        uint32_t slen;
        size_t clen, xlen = 0;
        const uint8_t *sptr;
        uint8_t *xfm;
        uint64_t h;
        bool dup = false;

        pos += 4u;
        if (pos + lbl_len + 4u > mlen)
            break;
        clen = lbl_len < sizeof(lbl) - 1u ? lbl_len : sizeof(lbl) - 1u;
        memcpy(lbl, mbuf + pos, clen);
        lbl[clen] = '\0';
        pos += lbl_len;

        slen = (uint32_t)mbuf[pos] | ((uint32_t)mbuf[pos + 1] << 8) |
               ((uint32_t)mbuf[pos + 2] << 16) | ((uint32_t)mbuf[pos + 3] << 24);
        pos += 4u;
        if (pos + slen > mlen)
            break;
        sptr = mbuf + pos;
        pos += slen;

        h = talaria_fnv1a64(sptr, slen);
        for (i = 0; i < count; i++) {
            if (items[i].hash == h && items[i].orig_len == slen &&
                memcmp(items[i].orig, sptr, slen) == 0) {
                dup = true;
                break;
            }
        }
        if (dup)
            continue;

        xfm = talaria_transform_malloc(sptr, slen, lbl, &xlen);
        if (!xfm)
            continue;
        if (count == cap) {
            size_t ncap = cap ? cap * 2u : 32u;
            TalariaHarnessItem *ni = realloc(items, ncap * sizeof(*ni));
            if (!ni) {
                free(xfm);
                free(mbuf);
                return 1;
            }
            items = ni;
            cap = ncap;
        }
        items[count].orig = malloc(slen + 1u);
        if (!items[count].orig) {
            free(xfm);
            free(mbuf);
            return 1;
        }
        memcpy(items[count].orig, sptr, slen);
        items[count].orig[slen] = 0;
        items[count].orig_len = slen;
        items[count].xfm = xfm;
        items[count].xfm_len = xlen;
        items[count].hash = h;
        count++;
    }
    free(mbuf);

    fo = fopen(out_path ? out_path : "out.c", "w");
    if (!fo) {
        perror(out_path ? out_path : "out.c");
        return 1;
    }

    talaria_emit_c_registry(fo, true);

    while (bcap < count * 2u + 8u)
        bcap *= 2u;
    buckets = calloc(bcap, sizeof(*buckets));
    if (!buckets) {
        fclose(fo);
        return 1;
    }
    for (i = 0; i < count; i++) {
        size_t slot = (size_t)(items[i].hash & (uint64_t)(bcap - 1u));
        while (buckets[slot] != 0u)
            slot = (slot + 1u) & (bcap - 1u);
        buckets[slot] = (uint32_t)(i + 1u);

        fprintf(fo, "static const uint8_t __tlr_horig_%zu[] = {\n", i);
        dump_hex(fo, items[i].orig, items[i].orig_len + 1u);
        fprintf(fo, "};\nstatic const uint8_t __tlr_hxfm_%zu[] = {\n", i);
        dump_hex(fo, items[i].xfm, items[i].xfm_len + 1u);
        fprintf(fo, "};\n");
    }

    fprintf(fo,
            "typedef struct { uint64_t hash; size_t orig_len; size_t xfm_len; "
            "const uint8_t *orig; const uint8_t *xfm; } QjsAotHarnessMapItem;\n"
            "static const QjsAotHarnessMapItem __tlr_hitems[%zu] = {\n",
            count + 1u);
    for (i = 0; i < count; i++) {
        fprintf(fo, "  { UINT64_C(%" PRIu64 "), %zuu, %zuu, __tlr_horig_%zu, __tlr_hxfm_%zu },\n",
                items[i].hash, items[i].orig_len, items[i].xfm_len, i, i);
    }
    fprintf(fo, "  { 0u, 0u, 0u, NULL, NULL }\n};\n");

    fprintf(fo, "static const uint32_t __tlr_hbuckets[%zu] = {", bcap);
    for (i = 0; i < bcap; i++) {
        if ((i & 15u) == 0u)
            fprintf(fo, "\n ");
        fprintf(fo, " %uu,", buckets[i]);
    }
    fprintf(fo,
            "\n};\n"
            "const char *qjs_aot_lookup_source(const char *src, size_t len, size_t *out_len)\n"
            "{\n"
            "    uint64_t h = UINT64_C(14695981039346656037);\n"
            "    size_t i, slot;\n"
            "    if (!src || %zuu == 0u)\n"
            "        return NULL;\n"
            "    for (i = 0; i < len; i++) {\n"
            "        h ^= (uint64_t)(uint8_t)src[i];\n"
            "        h *= UINT64_C(1099511628211);\n"
            "    }\n"
            "    if (!h)\n"
            "        h = 1u;\n"
            "    slot = (size_t)(h & UINT64_C(%zu));\n"
            "    for (;;) {\n"
            "        uint32_t idx1 = __tlr_hbuckets[slot];\n"
            "        const QjsAotHarnessMapItem *it;\n"
            "        if (idx1 == 0u)\n"
            "            return NULL;\n"
            "        it = &__tlr_hitems[idx1 - 1u];\n"
            "        if (it->hash == h && it->orig_len == len && memcmp(it->orig, src, len) == 0) {\n"
            "            if (out_len)\n"
            "                *out_len = it->xfm_len;\n"
            "            return (const char *)it->xfm;\n"
            "        }\n"
            "        slot = (slot + 1u) & %zuu;\n"
            "    }\n"
            "}\n",
            count, bcap - 1u, bcap - 1u);

    fclose(fo);
    free(buckets);
    for (i = 0; i < count; i++) {
        free(items[i].orig);
        free(items[i].xfm);
    }
    free(items);
    talaria_compiler_free();
    return 0;
}
#endif

void namelist_add(namelist_t *lp, const char *name, const char *short_name,
                  int flags)
{
    namelist_entry_t *e;
    if (lp->count == lp->size) {
        size_t newsize = lp->size + (lp->size >> 1) + 4;
        namelist_entry_t *a =
            realloc(lp->array, sizeof(lp->array[0]) * newsize);
        /* XXX: check for realloc failure */
        lp->array = a;
        lp->size = newsize;
    }
    e =  &lp->array[lp->count++];
    e->name = strdup(name);
    if (short_name)
        e->short_name = strdup(short_name);
    else
        e->short_name = NULL;
    e->flags = flags;
}

void namelist_free(namelist_t *lp)
{
    while (lp->count > 0) {
        namelist_entry_t *e = &lp->array[--lp->count];
        free(e->name);
        free(e->short_name);
    }
    free(lp->array);
    lp->array = NULL;
    lp->size = 0;
}

namelist_entry_t *namelist_find(namelist_t *lp, const char *name)
{
    int i;
    for(i = 0; i < lp->count; i++) {
        namelist_entry_t *e = &lp->array[i];
        if (!strcmp(e->name, name))
            return e;
    }
    return NULL;
}

static void get_c_name(char *buf, size_t buf_size, const char *file)
{
    const char *p, *r;
    size_t len, i;
    int c;
    char *q;

    p = strrchr(file, '/');
#ifdef _WIN32
    {
        const char *p_bs = strrchr(file, '\\');
        if (p_bs && (!p || p_bs > p))
            p = p_bs;
    }
#endif
    if (!p)
        p = file;
    else
        p++;
    r = strrchr(p, '.');
    if (!r)
        len = strlen(p);
    else
        len = r - p;
    js__pstrcpy(buf, buf_size, c_ident_prefix);
    q = buf + strlen(buf);
    for(i = 0; i < len; i++) {
        c = p[i];
        if (!((c >= '0' && c <= '9') ||
              (c >= 'A' && c <= 'Z') ||
              (c >= 'a' && c <= 'z'))) {
            c = '_';
        }
        if ((q - buf) < buf_size - 1)
            *q++ = c;
    }
    *q = '\0';
}

static void dump_hex(FILE *f, const uint8_t *buf, size_t len)
{
    size_t i, col;
    col = 0;
    for(i = 0; i < len; i++) {
        fprintf(f, " 0x%02x,", buf[i]);
        if (++col == 8) {
            fprintf(f, "\n");
            col = 0;
        }
    }
    if (col != 0)
        fprintf(f, "\n");
}

static void output_object_code(JSContext *ctx,
                               FILE *fo, JSValue obj, const char *c_name,
                               bool load_only)
{
    uint8_t *out_buf;
    size_t out_buf_len;
    int flags = JS_WRITE_OBJ_BYTECODE;

    if (strip) {
        flags |= JS_WRITE_OBJ_STRIP_SOURCE;
        if (strip > 1)
            flags |= JS_WRITE_OBJ_STRIP_DEBUG;
    }

    out_buf = JS_WriteObject(ctx, &out_buf_len, obj, flags);
    if (!out_buf) {
        js_std_dump_error(ctx);
        exit(1);
    }

    namelist_add(&cname_list, c_name, NULL, load_only);

    if (output_type == OUTPUT_RAW) {
        fwrite(out_buf, 1, out_buf_len, fo);
    } else {
        fprintf(fo, "const uint32_t %s_size = %u;\n\n",
                c_name, (unsigned int)out_buf_len);
        fprintf(fo, "const uint8_t %s[%u] = {\n",
                c_name, (unsigned int)out_buf_len);
        dump_hex(fo, out_buf, out_buf_len);
        fprintf(fo, "};\n\n");
    }

    js_free(ctx, out_buf);
}

static int js_module_dummy_init(JSContext *ctx, JSModuleDef *m)
{
    /* should never be called when compiling JS code */
    abort();
    return -1; // pacify compiler
}

static void find_unique_cname(char *cname, size_t cname_size)
{
    char cname1[1024];
    int suffix_num;
    size_t len, max_len;
    assert(cname_size >= 32);
    /* find a C name not matching an existing module C name by
       adding a numeric suffix */
    len = strlen(cname);
    max_len = cname_size - 16;
    if (len > max_len)
        cname[max_len] = '\0';
    suffix_num = 1;
    for(;;) {
        snprintf(cname1, sizeof(cname1), "%s_%d", cname, suffix_num);
        if (!namelist_find(&cname_list, cname1))
            break;
        suffix_num++;
    }
    js__pstrcpy(cname, cname_size, cname1);
}

JSModuleDef *jsc_module_loader(JSContext *ctx,
                              const char *module_name, void *opaque)
{
    JSModuleDef *m;
    namelist_entry_t *e;

    /* check if it is a declared C or system module */
    e = namelist_find(&cmodule_list, module_name);
    if (e) {
        /* add in the static init module list */
        namelist_add(&init_module_list, e->name, e->short_name, 0);
        /* create a dummy module */
        m = JS_NewCModule(ctx, module_name, js_module_dummy_init);
    } else if (js__has_suffix(module_name, ".so")) {
        JS_ThrowReferenceError(ctx, "%s: dynamically linking to shared libraries not supported",
        module_name);
        return NULL;
    } else {
        size_t buf_len;
        uint8_t *buf;
        JSValue func_val;
        char cname[1000];

        buf = js_load_file(ctx, &buf_len, module_name);
        if (!buf) {
            JS_ThrowReferenceError(ctx, "could not load module filename '%s'",
                                   module_name);
            return NULL;
        }

#ifdef QJS_HAS_TALARIA_AOT
        if (aot_mode) {
            size_t tlen = 0;
            uint8_t *tbuf = talaria_transform_buf(ctx, buf, buf_len, module_name, &tlen);
            if (tbuf) {
                js_free(ctx, buf);
                buf = tbuf;
                buf_len = tlen;
            }
        }
#endif
        /* compile the module */
        func_val = JS_Eval(ctx, (char *)buf, buf_len, module_name,
                           JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        js_free(ctx, buf);
        if (JS_IsException(func_val))
            return NULL;
        get_c_name(cname, sizeof(cname), module_name);
        if (namelist_find(&cname_list, cname)) {
            find_unique_cname(cname, sizeof(cname));
        }
        output_object_code(ctx, outfile, func_val, cname, true);

        /* the module is already referenced, so we must free it */
        m = JS_VALUE_GET_PTR(func_val);
        JS_FreeValue(ctx, func_val);
    }
    return m;
}

static void compile_file(JSContext *ctx, FILE *fo,
                         const char *filename,
                         const char *script_name,
                         const char *c_name1,
                         int module)
{
    uint8_t *buf;
    char c_name[1024];
    int eval_flags;
    JSValue obj;
    size_t buf_len;

    buf = js_load_file(ctx, &buf_len, filename);
    if (!buf) {
        fprintf(stderr, "Could not load '%s'\n", filename);
        exit(1);
    }
    eval_flags = JS_EVAL_FLAG_COMPILE_ONLY;
    if (module < 0) {
        module = (js__has_suffix(filename, ".mjs") ||
                  JS_DetectModule((const char *)buf, buf_len));
    }
#ifdef QJS_HAS_TALARIA_AOT
    if (aot_mode) {
        size_t tlen = 0;
        uint8_t *tbuf = talaria_transform_buf(ctx, buf, buf_len, script_name ? script_name : filename, &tlen);
        if (tbuf) {
            js_free(ctx, buf);
            buf = tbuf;
            buf_len = tlen;
        }
    }
#endif
    if (module)
        eval_flags |= JS_EVAL_TYPE_MODULE;
    else
        eval_flags |= JS_EVAL_TYPE_GLOBAL;
    obj = JS_Eval(ctx, (const char *)buf, buf_len, script_name ? script_name : filename, eval_flags);
    if (JS_IsException(obj)) {
        js_std_dump_error(ctx);
        exit(1);
    }
    js_free(ctx, buf);
    if (c_name1) {
        js__pstrcpy(c_name, sizeof(c_name), c_name1);
    } else {
        get_c_name(c_name, sizeof(c_name), filename);
    }
    output_object_code(ctx, fo, obj, c_name, false);
    JS_FreeValue(ctx, obj);
}

static const char main_c_template1[] =
    "int main(int argc, char **argv)\n"
    "{\n"
    "  int r;\n"
    "  JSRuntime *rt;\n"
    "  JSContext *ctx;\n"
    "  r = 0;\n"
    "  rt = JS_NewRuntime();\n"
    "  js_std_set_worker_new_context_func(JS_NewCustomContext);\n"
    "  js_std_init_handlers(rt);\n"
    ;

static const char main_c_template2[] =
    "  r = js_std_loop(ctx);\n"
    "  if (r) {\n"
    "    js_std_dump_error(ctx);\n"
    "  }\n"
    "  js_std_free_handlers(rt);\n"
    "  JS_FreeContext(ctx);\n"
    "  JS_FreeRuntime(rt);\n"
    "  return r;\n"
    "}\n";

#define PROG_NAME "qjsc"

void help(void)
{
    printf("QuickJS-ng Compiler version %s\n"
           "usage: " PROG_NAME " [options] [files]\n"
           "\n"
           "options are:\n"
           "-b          output raw bytecode instead of C code\n"
#ifdef QJS_HAS_TALARIA_AOT
           "--aot       compile hot JS functions to Talaria Zero-Frame AOT C kernels\n"
#endif
           "-e          output main() and bytecode in a C file\n"
           "-o output   set the output filename\n"
           "-n script_name    set the script name (as used in stack traces)\n"
           "-N cname    set the C name of the generated data\n"
           "-C          compile as JS classic script (default=autodetect)\n"
           "-m          compile as ES module (default=autodetect)\n"
           "-D module_name         compile a dynamically loaded module or worker\n"
           "-M module_name[,cname] add initialization code for an external C module\n"
           "-p prefix   set the prefix of the generated C names\n"
           "-P          do not add default system modules\n"
           "-s          strip the source code, specify twice to also strip debug info\n"
           "-S n        set the maximum stack size to 'n' bytes (default=%d)\n",
           JS_GetVersion(),
           JS_DEFAULT_STACK_SIZE);
    exit(1);
}

// TODO(bnoordhuis) share with qjs.c maybe
static int64_t parse_limit(const char *arg) {
    char *p;
    unsigned long unit = 1; // bytes for backcompat; qjs defaults to kilobytes
    double d = strtod(arg, &p);

    if (p == arg) {
        fprintf(stderr, "qjsc: invalid limit: %s\n", arg);
        return -1;
    }

    if (*p) {
        switch (*p++) {
        case 'b': case 'B': unit = 1UL <<  0; break;
        case 'k': case 'K': unit = 1UL << 10; break; /* IEC kibibytes */
        case 'm': case 'M': unit = 1UL << 20; break; /* IEC mebibytes */
        case 'g': case 'G': unit = 1UL << 30; break; /* IEC gigibytes */
        default:
            fprintf(stderr, "qjsc: invalid limit: %s, unrecognized suffix, only k,m,g are allowed\n", arg);
            return -1;
        }
        if (*p) {
            fprintf(stderr, "qjsc: invalid limit: %s, only one suffix allowed\n", arg);
            return -1;
        }
    }

    return (int64_t)(d * unit);
}

static void check_hasarg(int optind, int argc, int opt)
{
    if (optind >= argc) {
        fprintf(stderr, "qjsc: missing file for -%c\n", opt);
        exit(1);
    }
}

int main(int argc, char **argv)
{
    int optind = 1;
    int i;
    const char *out_filename, *cname, *script_name;
#ifdef QJS_HAS_TALARIA_AOT
    const char *aot_harness_manifest = NULL;
#endif
    char cfilename[1024];
    FILE *fo;
    JSRuntime *rt;
    JSContext *ctx;
    int module;
    size_t stack_size;
    namelist_t dynamic_module_list;
    bool load_system_modules = true;

    out_filename = NULL;
    script_name = NULL;
    output_type = OUTPUT_C;
    cname = NULL;
    module = -1;
    strip = 0;
    stack_size = 0;
    memset(&dynamic_module_list, 0, sizeof(dynamic_module_list));


    while (optind < argc && *argv[optind] == '-') {
        char *arg = argv[optind] + 1;
        char *longopt = "";
        char *optarg = NULL;
        /* a single - is not an option, it also stops argument scanning */
        if (!*arg)
            break;
        optind++;
        if (*arg == '-') {
            longopt = arg + 1;
            optarg = strchr(longopt, '=');
            if (optarg)
                *optarg++ = '\0';
            arg += strlen(arg);
            /* -- stops argument scanning */
            if (!*longopt)
                break;
        }
        for (; *arg || *longopt; longopt = "") {
            char opt = *arg;
            if (opt) {
                arg++;
                if (!optarg && *arg)
                    optarg = arg;
            }
            if (opt == 'h' || opt == '?' || !strcmp(longopt, "help")) {
                help();
                continue;
            }
            if (!strcmp(longopt, "aot")) {
#ifdef QJS_HAS_TALARIA_AOT
                aot_mode = true;
                continue;
#else
                fprintf(stderr, "qjsc: --aot support was not enabled in this build\n");
                exit(1);
#endif
            }
            if (!strcmp(longopt, "aot-harness")) {
#ifdef QJS_HAS_TALARIA_AOT
                if (!optarg) {
                    if (optind >= argc) {
                        fprintf(stderr, "qjsc: missing manifest file for --aot-harness\n");
                        exit(1);
                    }
                    optarg = argv[optind++];
                }
                aot_harness_manifest = optarg;
                continue;
#else
                fprintf(stderr, "qjsc: --aot-harness support was not enabled in this build\n");
                exit(1);
#endif
            }
            if (opt == 'b') {
                output_type = OUTPUT_RAW;
                continue;
            }
            if (opt == 'o') {
                if (!optarg) {
                    check_hasarg(optind, argc, opt);
                    optarg = argv[optind++];
                }
                out_filename = optarg;
                continue;
            }
            if (opt == 'e') {
                output_type = OUTPUT_C_MAIN;
                continue;
            }
            if (opt == 'n') {
                if (!optarg) {
                    check_hasarg(optind, argc, opt);
                    optarg = argv[optind++];
                }
                script_name = optarg;
                continue;
            }
            if (opt == 'N') {
                if (!optarg) {
                    check_hasarg(optind, argc, opt);
                    optarg = argv[optind++];
                }
                cname = optarg;
                continue;
            }
            if (opt == 'C') {
                module = 0;
                continue;
            }
            if (opt == 'm') {
                module = 1;
                continue;
            }
            if (opt == 'M') {
                char *p;
                char path[1024];
                char cname[1024];
                if (!optarg) {
                    check_hasarg(optind, argc, opt);
                    optarg = argv[optind++];
                }
                js__pstrcpy(path, sizeof(path), optarg);
                p = strchr(path, ',');
                if (p) {
                    *p = '\0';
                    js__pstrcpy(cname, sizeof(cname), p + 1);
                } else {
                    get_c_name(cname, sizeof(cname), path);
                }
                namelist_add(&cmodule_list, path, cname, 0);
                continue;
            }
            if (opt == 'D') {
                if (!optarg) {
                    check_hasarg(optind, argc, opt);
                    optarg = argv[optind++];
                }
                namelist_add(&dynamic_module_list, optarg, NULL, 0);
                continue;
            }
            if (opt == 'P') {
                load_system_modules = false;
                continue;
            }
            if (opt == 's') {
                strip++;
                continue;
            }
            if (opt == 'p') {
                if (!optarg) {
                    check_hasarg(optind, argc, opt);
                    optarg = argv[optind++];
                }
                c_ident_prefix = optarg;
                continue;
            }
            if (opt == 'S') {
                if (!optarg) {
                    check_hasarg(optind, argc, opt);
                    optarg = argv[optind++];
                }
                stack_size = parse_limit(optarg);
                continue;
            }
            help();
        }
    }

    if (aot_mode && output_type == OUTPUT_RAW) {
        fprintf(stderr, "qjsc: --aot generates C kernels and cannot be combined with -b\n");
        exit(1);
    }

    if (load_system_modules) {
        /* add system modules */
        namelist_add(&cmodule_list, "qjs:std", "std", 0);
        namelist_add(&cmodule_list, "qjs:os", "os", 0);
        namelist_add(&cmodule_list, "qjs:bjson", "bjson", 0);
        namelist_add(&cmodule_list, "std", "std", 0);
        namelist_add(&cmodule_list, "os", "os", 0);
        namelist_add(&cmodule_list, "bjson", "bjson", 0);
    }

#ifdef QJS_HAS_TALARIA_AOT
    if (aot_harness_manifest) {
        namelist_free(&cmodule_list);
        namelist_free(&dynamic_module_list);
        return talaria_emit_harness_bundle(aot_harness_manifest, out_filename);
    }
#endif
    if (optind >= argc)
        help();

    if (!out_filename)
        out_filename = "out.c";

    js__pstrcpy(cfilename, sizeof(cfilename), out_filename);

    if (output_type == OUTPUT_RAW)
        fo = fopen(cfilename, "wb");
    else
        fo = fopen(cfilename, "w");

    if (!fo) {
        perror(cfilename);
        exit(1);
    }
    outfile = fo;

    rt = JS_NewRuntime();
#ifdef QJS_HAS_TALARIA_AOT
    JS_TalariaRegisterTableRT(rt, NULL);
#endif
    ctx = JS_NewContext(rt);

    /* loader for ES6 modules */
    JS_SetModuleLoaderFunc(rt, NULL, jsc_module_loader, NULL);

    if (output_type != OUTPUT_RAW) {
        fprintf(fo, "/* File generated automatically by the QuickJS-ng compiler. */\n"
                "\n"
                );
    }

    if (output_type == OUTPUT_C_MAIN) {
        fprintf(fo, "#include \"quickjs-libc.h\"\n"
                "\n"
                );
    } else if (output_type == OUTPUT_C) {
        fprintf(fo, "#include <inttypes.h>\n"
                "\n"
                );
    }

    for(i = optind; i < argc; i++) {
        const char *filename = argv[i];
        compile_file(ctx, fo, filename, script_name, cname, module);
        cname = NULL;
    }

    for(i = 0; i < dynamic_module_list.count; i++) {
        if (!jsc_module_loader(ctx, dynamic_module_list.array[i].name, NULL)) {
            fprintf(stderr, "Could not load dynamic module '%s'\n",
                    dynamic_module_list.array[i].name);
            exit(1);
        }
    }

#ifdef QJS_HAS_TALARIA_AOT
    if (aot_mode) {
        talaria_emit_c_registry(fo, output_type != OUTPUT_C_MAIN);
    }
#endif

    if (output_type == OUTPUT_C_MAIN) {
        fprintf(fo,
                "static JSContext *JS_NewCustomContext(JSRuntime *rt)\n"
                "{\n"
                "  JSContext *ctx = JS_NewContext(rt);\n"
                "  if (!ctx)\n"
                "    return NULL;\n");
#ifdef QJS_HAS_TALARIA_AOT
        if (aot_mode) {
            fprintf(fo, "  %stalaria_init(ctx);\n", c_ident_prefix);
        }
#endif
        /* add the precompiled modules (XXX: could modify the module
           loader instead) */
        for(i = 0; i < init_module_list.count; i++) {
            namelist_entry_t *e = &init_module_list.array[i];
            /* initialize the static C modules */

            fprintf(fo,
                    "  {\n"
                    "    extern JSModuleDef *js_init_module_%s(JSContext *ctx, const char *name);\n"
                    "    js_init_module_%s(ctx, \"%s\");\n"
                    "  }\n",
                    e->short_name, e->short_name, e->name);
        }
        for(i = 0; i < cname_list.count; i++) {
            namelist_entry_t *e = &cname_list.array[i];
            if (e->flags) {
                fprintf(fo, "  js_std_eval_binary(ctx, %s, %s_size, 1);\n",
                        e->name, e->name);
            }
        }
        fprintf(fo,
                "  return ctx;\n"
                "}\n\n");

        fputs(main_c_template1, fo);

        if (stack_size != 0) {
            fprintf(fo, "  JS_SetMaxStackSize(rt, %u);\n",
                    (unsigned int)stack_size);
        }

        /* add the module loader */
        fprintf(fo, "  JS_SetModuleLoaderFunc2(rt, NULL, js_module_loader, js_module_check_attributes, NULL);\n");

        fprintf(fo,
                "  ctx = JS_NewCustomContext(rt);\n"
                "  js_std_add_helpers(ctx, argc, argv);\n");

        for(i = 0; i < cname_list.count; i++) {
            namelist_entry_t *e = &cname_list.array[i];
            if (!e->flags) {
                fprintf(fo, "  js_std_eval_binary(ctx, %s, %s_size, 0);\n",
                        e->name, e->name);
            }
        }
        fputs(main_c_template2, fo);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#ifdef QJS_HAS_TALARIA_AOT
    talaria_compiler_free();
#endif

    fclose(fo);

    namelist_free(&cname_list);
    namelist_free(&cmodule_list);
    namelist_free(&init_module_list);
    namelist_free(&dynamic_module_list);
    return 0;
}
