"""Generate the isolated qjsc CLI overlay (generated/cli/qjsc.c) without editing qjsc.c.

Enables unified QBC v2 lazy bytecode output by default (with --legacy-bytecode
fallback to stock QuickJS-NG v29 eager bytecode), zero-copy .rodata loading
(QJS_READ_OBJ_STATIC_BUF = 1 << 17) in generated OUTPUT_C_MAIN executables,
and self-hosted zero-CC Talaria TBC v1 AOT (`--aot`, when built with
QJS_HAS_TALARIA_AOT=1).
"""

import argparse
import hashlib
import json
from pathlib import Path

SOURCE_SHA256 = "0d8ce14fce606a87bbdf9521badd2147c12a1ad5961510fec9e69a3292e59a47"

TALARIA_HELPERS_C = r"""static int strip;
static bool legacy_bytecode = false;
static bool aot_mode = false;
#ifdef QJS_HAS_TALARIA_AOT
static bool aot_stats = false;
#endif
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
JS_EXTERN uint8_t *QJS_WriteLazyBytecode(JSContext *ctx, size_t *psize, JSValueConst obj, int flags);

typedef struct {
    uint8_t *data;
    size_t len;
    bool load_only;
} TalariaQbcEntry;

static TalariaQbcEntry *aot_qbc_entries = NULL;
static size_t aot_qbc_count = 0;
static size_t aot_qbc_cap = 0;
static char aot_root_cname[1024];

static JSRuntime *aot_rt = NULL;
static JSContext *aot_ctx = NULL;
static JSValue aot_session;

static void dump_hex(FILE *f, const uint8_t *buf, size_t len);
void namelist_add(namelist_t *lp, const char *name, const char *short_name, int flags);

static void talaria_compiler_init(void)
{
    JSValue obj, ev, global_obj, create_fn;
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
    obj = JS_ReadObject(aot_ctx, qjsc_talaria, qjsc_talaria_size,
                        JS_READ_OBJ_BYTECODE | (1 << 17));
    if (JS_IsException(obj)) {
        js_std_dump_error(aot_ctx);
        exit(1);
    }
    if (JS_VALUE_GET_TAG(obj) == JS_TAG_MODULE) {
        if (JS_ResolveModule(aot_ctx, obj) < 0) {
            JS_FreeValue(aot_ctx, obj);
            js_std_dump_error(aot_ctx);
            exit(1);
        }
    }
    ev = JS_EvalFunction(aot_ctx, obj);
    if (JS_IsException(ev)) {
        js_std_dump_error(aot_ctx);
        exit(1);
    }
    JS_FreeValue(aot_ctx, ev);
    if (js_std_loop(aot_ctx)) {
        js_std_dump_error(aot_ctx);
        exit(1);
    }
    global_obj = JS_GetGlobalObject(aot_ctx);
    if (getenv("TALARIA_STRESS_ADMISSION") && getenv("TALARIA_STRESS_ADMISSION")[0] == '1') {
        JS_SetPropertyStr(aot_ctx, global_obj, "__TALARIA_STRESS_ADMISSION", JS_TRUE);
    }
    JS_SetPropertyStr(aot_ctx, global_obj, "__TALARIA_TBC_TARGET", JS_TRUE);
    if (aot_stats || (getenv("TALARIA_AOT_STATS") && getenv("TALARIA_AOT_STATS")[0] == '1') ||
        (getenv("TALARIA_AOT_STATS_JSON") && getenv("TALARIA_AOT_STATS_JSON")[0] != '\0')) {
        JS_SetPropertyStr(aot_ctx, global_obj, "__TALARIA_AOT_STATS", JS_TRUE);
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
                                      const char *label, bool force_module, size_t *out_len)
{
    JSValue fn, args[3], res;
    const char *cstr;
    size_t tlen = 0;
    uint8_t *copy_buf;

    if (!aot_mode)
        return NULL;
    talaria_compiler_init();
    fn = JS_GetPropertyStr(aot_ctx, aot_session, "transformFile");
    args[0] = JS_NewStringLen(aot_ctx, (const char *)buf, buf_len);
    args[1] = JS_NewString(aot_ctx, label ? label : "<input>");
    args[2] = JS_NewBool(aot_ctx, force_module);
    res = JS_Call(aot_ctx, fn, aot_session, 3, args);
    JS_FreeValue(aot_ctx, args[0]);
    JS_FreeValue(aot_ctx, args[1]);
    JS_FreeValue(aot_ctx, args[2]);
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

static uint32_t talaria_fnv1a32(const uint8_t *data, size_t len)
{
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint32_t)data[i];
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static void talaria_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint8_t *talaria_emit_tbc_malloc(size_t *out_len)
{
    JSValue fn, res;
    uint8_t *u8_ptr, *copy_buf = NULL;
    size_t blen = 0;

    *out_len = 0;
    if (!aot_mode)
        return NULL;
    talaria_compiler_init();
    fn = JS_GetPropertyStr(aot_ctx, aot_session, "emitTbcBinary");
    res = JS_Call(aot_ctx, fn, aot_session, 0, NULL);
    JS_FreeValue(aot_ctx, fn);
    if (JS_IsException(res)) {
        js_std_dump_error(aot_ctx);
        exit(1);
    }
    if (JS_IsNull(res) || JS_IsUndefined(res)) {
        JS_FreeValue(aot_ctx, res);
        return NULL;
    }
    u8_ptr = JS_GetUint8Array(aot_ctx, &blen, res);
    if (!u8_ptr || blen == 0) {
        JS_FreeValue(aot_ctx, res);
        return NULL;
    }
    copy_buf = malloc(blen);
    if (!copy_buf) {
        JS_FreeValue(aot_ctx, res);
        fprintf(stderr, "qjsc: out of memory allocating TBC payload\n");
        exit(1);
    }
    memcpy(copy_buf, u8_ptr, blen);
    *out_len = blen;
    JS_FreeValue(aot_ctx, res);
    return copy_buf;
}

static void talaria_dump_aot_stats_if_needed(void)
{
    const char *json_path = getenv("TALARIA_AOT_STATS_JSON");
    bool want_stderr = aot_stats || (getenv("TALARIA_AOT_STATS") && getenv("TALARIA_AOT_STATS")[0] == '1');
    if (!aot_mode || !aot_ctx || (!want_stderr && (!json_path || !json_path[0])))
        return;
    if (want_stderr) {
        JSValue fn = JS_GetPropertyStr(aot_ctx, aot_session, "formatStatsReport");
        if (JS_IsFunction(aot_ctx, fn)) {
            JSValue r = JS_Call(aot_ctx, fn, aot_session, 0, NULL);
            if (!JS_IsException(r)) {
                const char *s = JS_ToCString(aot_ctx, r);
                if (s && s[0])
                    fputs(s, stderr);
                JS_FreeCString(aot_ctx, s);
            }
            JS_FreeValue(aot_ctx, r);
        }
        JS_FreeValue(aot_ctx, fn);
    }
    if (json_path && json_path[0]) {
        JSValue fn = JS_GetPropertyStr(aot_ctx, aot_session, "getStatsJson");
        if (JS_IsFunction(aot_ctx, fn)) {
            JSValue r = JS_Call(aot_ctx, fn, aot_session, 0, NULL);
            if (!JS_IsException(r)) {
                size_t jlen = 0;
                const char *js = JS_ToCStringLen(aot_ctx, &jlen, r);
                if (js && jlen > 0) {
                    FILE *jf = fopen(json_path, "wb");
                    if (jf) {
                        fwrite(js, 1, jlen, jf);
                        fclose(jf);
                    }
                }
                JS_FreeCString(aot_ctx, js);
            }
            JS_FreeValue(aot_ctx, r);
        }
        JS_FreeValue(aot_ctx, fn);
    }
}

static uint8_t *talaria_build_qbc_tbc_malloc(size_t *out_len)
{
    size_t tbc_len = 0, i, total_len = 0;
    uint8_t *tbc_buf = talaria_emit_tbc_malloc(&tbc_len);
    talaria_dump_aot_stats_if_needed();
    uint8_t *buf = NULL;

    *out_len = 0;
    if (aot_qbc_count == 1 && !aot_qbc_entries[0].load_only) {
        uint8_t *qdata = aot_qbc_entries[0].data;
        size_t qlen = aot_qbc_entries[0].len;
        if (tbc_buf && tbc_len > 0) {
            uint32_t cur_flags = (uint32_t)qdata[8] | ((uint32_t)qdata[9] << 8) |
                                 ((uint32_t)qdata[10] << 16) | ((uint32_t)qdata[11] << 24);
            size_t pad = (8u - (qlen & 7u)) & 7u;
            uint32_t tbc_off = (uint32_t)(qlen + pad);
            total_len = qlen + pad + tbc_len + 16u;
            buf = calloc(1, total_len);
            if (!buf) {
                fprintf(stderr, "qjsc: out of memory assembling QBC+TBC image\n");
                exit(1);
            }
            memcpy(buf, qdata, qlen);
            talaria_put_le32(buf + 8, cur_flags | (1u << 12));
            memcpy(buf + tbc_off, tbc_buf, tbc_len);
            buf[tbc_off + tbc_len + 0] = 'T';
            buf[tbc_off + tbc_len + 1] = 'B';
            buf[tbc_off + tbc_len + 2] = 'C';
            buf[tbc_off + tbc_len + 3] = 1u;
            talaria_put_le32(buf + tbc_off + tbc_len + 4, tbc_off);
            talaria_put_le32(buf + tbc_off + tbc_len + 8, (uint32_t)tbc_len);
            talaria_put_le32(buf + tbc_off + tbc_len + 12, talaria_fnv1a32(tbc_buf, tbc_len));
        } else {
            total_len = qlen;
            buf = malloc(total_len);
            if (!buf) {
                fprintf(stderr, "qjsc: out of memory copying QBC image\n");
                exit(1);
            }
            memcpy(buf, qdata, qlen);
        }
    } else if (aot_qbc_count > 0) {
        uint32_t root_idx = (uint32_t)(aot_qbc_count - 1u);
        size_t dir_end = 32u + aot_qbc_count * 12u;
        size_t pad_head = (8u - (dir_end & 7u)) & 7u;
        size_t cur_off = dir_end + pad_head;
        for (i = 0; i < aot_qbc_count; i++) {
            if (!aot_qbc_entries[i].load_only)
                root_idx = (uint32_t)i;
        }
        total_len = cur_off;
        for (i = 0; i < aot_qbc_count; i++) {
            size_t slen = aot_qbc_entries[i].len;
            total_len += slen + ((8u - (slen & 7u)) & 7u);
        }
        if (tbc_buf && tbc_len > 0)
            total_len += tbc_len + 16u;
        buf = calloc(1, total_len);
        if (!buf) {
            fprintf(stderr, "qjsc: out of memory assembling QBC v4 bundle\n");
            exit(1);
        }
        buf[0] = 'Q';
        buf[1] = 'B';
        buf[2] = 'C';
        buf[3] = '\0';
        talaria_put_le32(buf + 4, 4u);
        talaria_put_le32(buf + 8, (tbc_buf && tbc_len > 0) ? (1u << 12) : 0u);
        talaria_put_le32(buf + 12, (uint32_t)aot_qbc_count);
        talaria_put_le32(buf + 16, 32u);
        talaria_put_le32(buf + 20, root_idx);
        for (i = 0; i < aot_qbc_count; i++) {
            size_t slen = aot_qbc_entries[i].len;
            size_t spad = (8u - (slen & 7u)) & 7u;
            uint8_t *de = buf + 32u + i * 12u;
            talaria_put_le32(de, (uint32_t)cur_off);
            talaria_put_le32(de + 4, (uint32_t)slen);
            talaria_put_le32(de + 8, aot_qbc_entries[i].load_only ? 1u : 0u);
            memcpy(buf + cur_off, aot_qbc_entries[i].data, slen);
            cur_off += slen + spad;
        }
        if (tbc_buf && tbc_len > 0) {
            memcpy(buf + cur_off, tbc_buf, tbc_len);
            buf[cur_off + tbc_len + 0] = 'T';
            buf[cur_off + tbc_len + 1] = 'B';
            buf[cur_off + tbc_len + 2] = 'C';
            buf[cur_off + tbc_len + 3] = 1u;
            talaria_put_le32(buf + cur_off + tbc_len + 4, (uint32_t)cur_off);
            talaria_put_le32(buf + cur_off + tbc_len + 8, (uint32_t)tbc_len);
            talaria_put_le32(buf + cur_off + tbc_len + 12, talaria_fnv1a32(tbc_buf, tbc_len));
        }
    }

    free(tbc_buf);
    for (i = 0; i < aot_qbc_count; i++)
        free(aot_qbc_entries[i].data);
    free(aot_qbc_entries);
    aot_qbc_entries = NULL;
    aot_qbc_count = 0;
    aot_qbc_cap = 0;
    *out_len = total_len;
    return buf;
}

static void talaria_emit_qbc_output(FILE *fo)
{
    size_t final_len = 0;
    uint8_t *final_buf = talaria_build_qbc_tbc_malloc(&final_len);
    if (!final_buf || final_len == 0) {
        free(final_buf);
        return;
    }
    if (output_type == OUTPUT_RAW) {
        fwrite(final_buf, 1, final_len, fo);
    } else {
        const char *cname = aot_root_cname[0] ? aot_root_cname : "qjsc_aot_bundle";
        fprintf(fo, "const uint32_t %s_size = %u;\n\n", cname, (unsigned int)final_len);
        fprintf(fo, "const uint8_t %s[%u] = {\n", cname, (unsigned int)final_len);
        dump_hex(fo, final_buf, final_len);
        fprintf(fo, "};\n\n");
        namelist_add(&cname_list, cname, NULL, 0);
    }
    free(final_buf);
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
#endif
"""


def _replace_once(text, old, new, label):
    if text.count(old) != 1:
        raise ValueError(
            f"upstream qjsc.c changed: review {label} anchor (count={text.count(old)})"
        )
    return text.replace(old, new, 1)


def compiler_input(root, build):
    root, build = Path(root), Path(build)
    original = root / "qjsc.c"
    if not original.is_file() and (root.parent / "qjsc.c").is_file():
        original = root.parent / "qjsc.c"
    raw = original.read_bytes()
    data = raw.replace(b"\r\n", b"\n")
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError("upstream qjsc.c changed: review the qjsc CLI overlay")
    text = data.decode("utf-8")

    # 1. Add legacy_bytecode toggle + self-hosted TBC-only Talaria AOT helpers.
    text = _replace_once(
        text,
        "static int strip;\n",
        TALARIA_HELPERS_C,
        "qjsc.c globals",
    )

    # 2. Handle Windows path separators in get_c_name().
    text = _replace_once(
        text,
        "    p = strrchr(file, '/');\n",
        "    p = strrchr(file, '/');\n"
        "#ifdef _WIN32\n"
        "    {\n"
        "        const char *p_bs = strrchr(file, '\\\\');\n"
        "        if (p_bs && (!p || p_bs > p))\n"
        "            p = p_bs;\n"
        "    }\n"
        "#endif\n",
        "qjsc.c get_c_name win32 sep",
    )

    # 3. Buffer QBC v2 entries when --aot is active (emitting unified QBC+TBC for
    #    both -b/.qbc and -o *.c / -e -o *.c), otherwise emit unified QBC v2 unless
    #    --legacy-bytecode is requested.
    text = _replace_once(
        text,
        "    int flags = JS_WRITE_OBJ_BYTECODE;\n",
        "    int flags = JS_WRITE_OBJ_BYTECODE;\n"
        "    if (!legacy_bytecode)\n"
        "        flags |= (1 << 16); /* QJS_WRITE_OBJ_LAZY: unified QBC v2 */\n",
        "qjsc.c output_object_code flags",
    )
    text = _replace_once(
        text,
        "    out_buf = JS_WriteObject(ctx, &out_buf_len, obj, flags);\n",
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "    if (aot_mode) {\n"
        "        int lflags = 0;\n"
        "        uint8_t *copy_q;\n"
        "        if (strip) {\n"
        "            lflags |= JS_WRITE_OBJ_STRIP_SOURCE;\n"
        "            if (strip > 1)\n"
        "                lflags |= JS_WRITE_OBJ_STRIP_DEBUG;\n"
        "        } else {\n"
        "            lflags |= (1 << 18); /* QJS_WRITE_OBJ_LAZY_INLINE_SOURCE */\n"
        "        }\n"
        "        out_buf = QJS_WriteLazyBytecode(ctx, &out_buf_len, obj, lflags);\n"
        "        if (!out_buf) {\n"
        "            js_std_dump_error(ctx);\n"
        "            exit(1);\n"
        "        }\n"
        "        if (!load_only || aot_root_cname[0] == '\\0')\n"
        "            js__pstrcpy(aot_root_cname, sizeof(aot_root_cname), c_name);\n"
        "        if (aot_qbc_count >= aot_qbc_cap) {\n"
        "            size_t ncap = aot_qbc_cap ? aot_qbc_cap * 2u : 8u;\n"
        "            TalariaQbcEntry *ne = realloc(aot_qbc_entries, ncap * sizeof(*ne));\n"
        "            if (!ne) {\n"
        '                fprintf(stderr, "qjsc: out of memory\\n");\n'
        "                exit(1);\n"
        "            }\n"
        "            aot_qbc_entries = ne;\n"
        "            aot_qbc_cap = ncap;\n"
        "        }\n"
        "        copy_q = malloc(out_buf_len);\n"
        "        if (!copy_q) {\n"
        '            fprintf(stderr, "qjsc: out of memory\\n");\n'
        "            exit(1);\n"
        "        }\n"
        "        memcpy(copy_q, out_buf, out_buf_len);\n"
        "        js_free(ctx, out_buf);\n"
        "        aot_qbc_entries[aot_qbc_count].data = copy_q;\n"
        "        aot_qbc_entries[aot_qbc_count].len = out_buf_len;\n"
        "        aot_qbc_entries[aot_qbc_count].load_only = load_only;\n"
        "        aot_qbc_count++;\n"
        "        return;\n"
        "    }\n"
        "#endif\n"
        "    out_buf = JS_WriteObject(ctx, &out_buf_len, obj, flags);\n",
        "qjsc.c output_object_code aot",
    )

    # 4. Transform ES modules and entry scripts with Talaria when --aot is active.
    text = _replace_once(
        text,
        "        /* compile the module */\n"
        "        func_val = JS_Eval(ctx, (char *)buf, buf_len, module_name,\n",
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "        if (aot_mode) {\n"
        "            size_t tlen = 0;\n"
        "            uint8_t *tbuf = talaria_transform_buf(ctx, buf, buf_len, module_name, true, &tlen);\n"
        "            if (tbuf) {\n"
        "                js_free(ctx, buf);\n"
        "                buf = tbuf;\n"
        "                buf_len = tlen;\n"
        "            }\n"
        "        }\n"
        "#endif\n"
        "        /* compile the module */\n"
        "        func_val = JS_Eval(ctx, (char *)buf, buf_len, module_name,\n",
        "qjsc.c jsc_module_loader aot",
    )
    text = _replace_once(
        text,
        "    if (module)\n        eval_flags |= JS_EVAL_TYPE_MODULE;\n",
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "    if (aot_mode) {\n"
        "        size_t tlen = 0;\n"
        "        uint8_t *tbuf = talaria_transform_buf(ctx, buf, buf_len,\n"
        "                                              script_name ? script_name : filename,\n"
        "                                              module != 0, &tlen);\n"
        "        if (tbuf) {\n"
        "            js_free(ctx, buf);\n"
        "            buf = tbuf;\n"
        "            buf_len = tlen;\n"
        "        }\n"
        "    }\n"
        "#endif\n"
        "    if (module)\n"
        "        eval_flags |= JS_EVAL_TYPE_MODULE;\n",
        "qjsc.c compile_file aot",
    )

    # 5. Document --aot and --legacy-bytecode in help().
    text = _replace_once(
        text,
        '           "-b          output raw bytecode instead of C code\\n"\n',
        '           "-b          output raw bytecode instead of C code\\n"\n'
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        '           "--aot       compile hot JS functions to Talaria TBC v1 AOT (.qbc or static C QBC)\\n"\n'
        '           "--aot-stats print loop-weighted Talaria AOT coverage & bailout histogram to stderr\\n"\n'
        "#endif\n",
        "qjsc.c help() aot",
    )
    text = _replace_once(
        text,
        "           \"-S n        set the maximum stack size to 'n' bytes (default=%d)\\n\",\n",
        "           \"-S n        set the maximum stack size to 'n' bytes (default=%d)\\n\"\n"
        '           "--legacy-bytecode  emit QuickJS-NG v29 eager bytecode instead of lazy QBC v2\\n",\n',
        "qjsc.c help() legacy",
    )

    # 6. Parse --aot and --legacy-bytecode in main().
    text = _replace_once(
        text,
        "            if (opt == 'h' || opt == '?' || !strcmp(longopt, \"help\")) {\n"
        "                help();\n"
        "                continue;\n"
        "            }\n",
        "            if (opt == 'h' || opt == '?' || !strcmp(longopt, \"help\")) {\n"
        "                help();\n"
        "                continue;\n"
        "            }\n"
        '            if (!strcmp(longopt, "aot")) {\n'
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "                aot_mode = true;\n"
        "                continue;\n"
        "#else\n"
        '                fprintf(stderr, "qjsc: --aot support was not enabled in this build\\n");\n'
        "                exit(1);\n"
        "#endif\n"
        "            }\n"
        '            if (!strcmp(longopt, "aot-stats")) {\n'
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "                aot_stats = true;\n"
        "                continue;\n"
        "#else\n"
        '                fprintf(stderr, "qjsc: --aot-stats support was not enabled in this build\\n");\n'
        "                exit(1);\n"
        "#endif\n"
        "            }\n"
        '            if (!strcmp(longopt, "legacy-bytecode")) {\n'
        "                legacy_bytecode = true;\n"
        "                continue;\n"
        "            }\n",
        "qjsc.c longopt parsing",
    )

    # 7. Auto-select OUTPUT_RAW for --aot -o *.qbc/*.hbc, reject --aot --legacy-bytecode,
    #    and default output filename to out.qbc when emitting raw AOT bytecode.
    text = _replace_once(
        text,
        "    if (load_system_modules) {\n",
        "    if (aot_mode && legacy_bytecode) {\n"
        '        fprintf(stderr, "qjsc: --aot requires QBC v2 output and cannot be combined with --legacy-bytecode\\n");\n'
        "        exit(1);\n"
        "    }\n"
        "    if (aot_mode && output_type == OUTPUT_C && out_filename &&\n"
        '        (js__has_suffix(out_filename, ".qbc") || js__has_suffix(out_filename, ".hbc"))) {\n'
        "        output_type = OUTPUT_RAW;\n"
        "    }\n\n"
        "    if (load_system_modules) {\n",
        "qjsc.c aot output_type inference",
    )
    text = _replace_once(
        text,
        '    if (!out_filename)\n        out_filename = "out.c";\n',
        "    if (!out_filename)\n"
        '        out_filename = (aot_mode && output_type == OUTPUT_RAW) ? "out.qbc" : "out.c";\n',
        "qjsc.c default out_filename",
    )

    # 8. Emit a self-contained static zero-copy evaluator (QJS_READ_OBJ_STATIC_BUF = 1 << 17)
    #    for OUTPUT_C_MAIN when emitting unified QBC v2 (including --aot QBC+TBC); keep stock
    #    js_std_eval_binary() when --legacy-bytecode is requested.
    text = _replace_once(
        text,
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        '        fprintf(fo, "#include \\"quickjs-libc.h\\"\\n"\n'
        '                "\\n"\n'
        "                );\n",
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        '        fprintf(fo, "#include \\"quickjs-libc.h\\"\\n");\n'
        "        if (!legacy_bytecode) {\n"
        "            fprintf(fo,\n"
        '                    "#include <stdlib.h>\\n\\n"\n'
        '                    "static void qjsc_eval_binary(JSContext *ctx, const uint8_t *buf,\\n"\n'
        '                    "                             size_t buf_len, int load_only)\\n"\n'
        '                    "{\\n"\n'
        '                    "  JSValue obj, val;\\n"\n'
        '                    "  obj = JS_ReadObject(ctx, buf, buf_len, JS_READ_OBJ_BYTECODE | (1 << 17));\\n"\n'
        '                    "  if (JS_IsException(obj))\\n"\n'
        '                    "    goto exception;\\n"\n'
        '                    "  if (load_only) {\\n"\n'
        '                    "    if (JS_VALUE_GET_TAG(obj) == JS_TAG_MODULE) {\\n"\n'
        '                    "      if (js_module_set_import_meta(ctx, obj, false, false) < 0) {\\n"\n'
        '                    "        JS_FreeValue(ctx, obj);\\n"\n'
        '                    "        goto exception;\\n"\n'
        '                    "      }\\n"\n'
        '                    "    }\\n"\n'
        '                    "    JS_FreeValue(ctx, obj);\\n"\n'
        '                    "  } else {\\n"\n'
        '                    "    if (JS_VALUE_GET_TAG(obj) == JS_TAG_MODULE) {\\n"\n'
        '                    "      if (JS_ResolveModule(ctx, obj) < 0) {\\n"\n'
        '                    "        JS_FreeValue(ctx, obj);\\n"\n'
        '                    "        goto exception;\\n"\n'
        '                    "      }\\n"\n'
        '                    "      if (js_module_set_import_meta(ctx, obj, false, true) < 0) {\\n"\n'
        '                    "        JS_FreeValue(ctx, obj);\\n"\n'
        '                    "        goto exception;\\n"\n'
        '                    "      }\\n"\n'
        '                    "      val = JS_EvalFunction(ctx, obj);\\n"\n'
        '                    "      val = js_std_await(ctx, val);\\n"\n'
        '                    "    } else {\\n"\n'
        '                    "      val = JS_EvalFunction(ctx, obj);\\n"\n'
        '                    "    }\\n"\n'
        '                    "    if (JS_IsException(val)) {\\n"\n'
        '                    "    exception:\\n"\n'
        '                    "      js_std_dump_error(ctx);\\n"\n'
        '                    "      exit(1);\\n"\n'
        '                    "    }\\n"\n'
        '                    "    JS_FreeValue(ctx, val);\\n"\n'
        '                    "  }\\n"\n'
        '                    "}\\n\\n");\n'
        "        } else {\n"
        '            fprintf(fo, "\\n");\n'
        "        }\n",
        "qjsc.c OUTPUT_C_MAIN header",
    )

    # 9. Emit the unified QBC+TBC payload (raw or static C array) after all inputs are compiled.
    text = _replace_once(
        text,
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        "        fprintf(fo,\n"
        '                "static JSContext *JS_NewCustomContext(JSRuntime *rt)\\n"\n',
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "    if (aot_mode) {\n"
        "        talaria_emit_qbc_output(fo);\n"
        "    }\n"
        "#endif\n\n"
        "    if (output_type == OUTPUT_C_MAIN) {\n"
        "        fprintf(fo,\n"
        '                "static JSContext *JS_NewCustomContext(JSRuntime *rt)\\n"\n',
        "qjsc.c emit aot qbc output",
    )

    text = _replace_once(
        text,
        '                fprintf(fo, "  js_std_eval_binary(ctx, %s, %s_size, 1);\\n",\n'
        "                        e->name, e->name);\n",
        '                fprintf(fo, "  %s(ctx, %s, %s_size, 1);\\n",\n'
        '                        legacy_bytecode ? "js_std_eval_binary" : "qjsc_eval_binary",\n'
        "                        e->name, e->name);\n",
        "qjsc.c OUTPUT_C_MAIN load_only call",
    )

    text = _replace_once(
        text,
        '                fprintf(fo, "  js_std_eval_binary(ctx, %s, %s_size, 0);\\n",\n'
        "                        e->name, e->name);\n",
        '                fprintf(fo, "  %s(ctx, %s, %s_size, 0);\\n",\n'
        '                        legacy_bytecode ? "js_std_eval_binary" : "qjsc_eval_binary",\n'
        "                        e->name, e->name);\n",
        "qjsc.c OUTPUT_C_MAIN eval call",
    )

    text = _replace_once(
        text,
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "\n"
        "    fclose(fo);\n"
        "\n"
        "    namelist_free(&cname_list);\n"
        "    namelist_free(&cmodule_list);\n"
        "    namelist_free(&init_module_list);\n"
        "    return 0;\n",
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "#ifdef QJS_HAS_TALARIA_AOT\n"
        "    talaria_compiler_free();\n"
        "#endif\n"
        "\n"
        "    fclose(fo);\n"
        "\n"
        "    namelist_free(&cname_list);\n"
        "    namelist_free(&cmodule_list);\n"
        "    namelist_free(&init_module_list);\n"
        "    namelist_free(&dynamic_module_list);\n"
        "    return 0;\n",
        "qjsc.c teardown",
    )

    content = ('#line 1 "' + original.as_posix() + '"\n' + text).encode("utf-8")
    directory = build.resolve() / "generated/cli"
    directory.mkdir(parents=True, exist_ok=True)
    target = directory / "qjsc.c"
    if not target.exists() or target.read_bytes() != content:
        target.write_bytes(content)

    receipt = dict(
        schema=1,
        upstream_source=str(original),
        upstream_source_sha256=SOURCE_SHA256,
        upstream_checkout_sha256=hashlib.sha256(raw).hexdigest(),
        original_file_modified=False,
        compiler_input=str(target),
        compiler_input_sha256=hashlib.sha256(content).hexdigest(),
        mechanism="Isolated qjsc overlay for unified QBC v2, --legacy-bytecode, .rodata zero-copy, and TBC-only --aot",
        scope="qjsc target; pinned qjsc.c unchanged",
    )
    (directory / "QJSC-CLI.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--build-root", type=Path, required=True)
    args = parser.parse_args()
    compiler_input(args.source_root, args.build_root)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
