"""Optional pinned ordinary-async worker; unknown compiler shapes stay original."""

import hashlib, importlib.util, json, re, struct, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from x86.common.paths_x86 import (
    activate_tools,
    tool_path,
    source_text,
    generated_file,
    build_file,
    normalized_source_digest,
    source_file,
)

activate_tools()
sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()


def module(name):
    spec = importlib.util.spec_from_file_location(
        "generator_capability_" + name.replace("-", "_"), tool_path(name + ".py")
    )
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


def fingerprint(co, name, transfers=(), addresses=()):
    return module("function-fingerprint").fingerprint(co, name, transfers, addresses)


def contract(source):
    value = json.loads(source_text(source, "generator-capability-abi.json"))
    assert (
        normalized_source_digest(source, "quickjs.c") == value["source_sha256"]
        and normalized_source_digest(source, "cutils.h") == value["cutils_sha256"]
    )
    raw = source_file(source, "quickjs.c").read_text(encoding="utf-8")
    functions = {m[2]: m[0] for m in module("object-adapter").FUNCTION.finditer(raw)}
    for name, digest in value["source_functions"].items():
        assert hashlib.sha256(functions[name].encode()).hexdigest() == digest, name
    return value


def pointer_sites(co, profile):
    """Prove the reviewed method table without depending on COFF section IDs."""
    table = profile["pointer_table"]
    owners = [
        s for s in co.all_symbols.values() if s["name"] == table["symbol"] and s["section"] > 0
    ]
    if len(owners) != 1:
        return None
    owner = owners[0]
    sn, begin = owner["section"], owner["value"]
    section = co.section_records[sn - 1]
    size = table["record_size"] * len(table["names"])
    if (
        co.sections[sn - 1]["name"] != table["section_name"]
        or not section["flags"] & 0x40000000
        or section["flags"] & 0xA0000000
        or begin + size > section["size"]
    ):
        return None
    payload = bytearray(co.data[section["raw"] + begin : section["raw"] + begin + size])
    positions = {}
    for at in co.relocation_positions(sn):
        offset, index, kind = struct.unpack_from("<IIH", co.data, at)
        if begin <= offset < begin + size:
            relative = offset - begin
            if kind != 1 or relative in positions or relative + 8 > size:
                return None
            positions[relative] = (index, struct.unpack_from("<Q", payload, relative)[0])
            payload[relative : relative + 8] = bytes(8)
    expected = {
        i * table["record_size"] + offset
        for i in range(len(table["names"]))
        for offset in (table["name_offset"], table["function_offset"])
    }
    if (
        set(positions) != expected
        or hashlib.sha256(payload).hexdigest() != table["normalized_sha256"]
    ):
        return None
    sites = []
    for i, name in enumerate(table["names"]):
        index, addend = positions[i * table["record_size"] + table["name_offset"]]
        symbol = co.all_symbols[index]
        if symbol["section"] <= 0:
            return None
        record = co.section_records[symbol["section"] - 1]
        offset = symbol["value"] + addend
        encoded = name.encode() + b"\0"
        if record["flags"] & 0xA0000000 or offset + len(encoded) > record["size"]:
            return None
        if (
            bytes(co.data[record["raw"] + offset : record["raw"] + offset + len(encoded)])
            != encoded
        ):
            return None
    for original in profile["sites"]:
        site = dict(original)
        if site["kind"] == "pointer":
            if site["owner"] != table["symbol"] or site["relative_offset"] not in positions:
                return None
            index, addend = positions[site["relative_offset"]]
            symbol = co.all_symbols[index]
            target = co.symbols.get(site["target"])
            if not target or (symbol["section"], symbol["value"] + addend) != (
                target["section"],
                target["value"],
            ):
                return None
            site.update(section=sn, offset=begin + site["relative_offset"])
        sites.append(site)
    return sites


def prepare_source(source, source_contract):
    """Prepare the reviewed C algorithm independently of object-file routing.

    The caller validates its platform's source contract first.  Win64 still
    requires reviewed COFF caller/callee shapes; a source-owned platform can
    compile this algorithm with the real private types in the core TU.
    """
    adapter = module("object-adapter")
    raw = source_file(source, "quickjs.c").read_text(encoding="utf-8")
    functions = {m[2]: m[0] for m in adapter.FUNCTION.finditer(raw)}
    begin = raw.index("typedef struct JSPromiseData {")
    end = raw.index("} JSPromiseReactionData;", begin) + len("} JSPromiseReactionData;")
    types = raw[begin:end]
    assert hashlib.sha256(types.encode()).hexdigest() == source_contract["promise_types_sha256"]
    begin = raw.index("typedef enum JSAsyncGeneratorStateEnum")
    end = raw.index("} JSAsyncGeneratorData;", begin) + len("} JSAsyncGeneratorData;")
    gen_types = raw[begin:end]
    assert (
        hashlib.sha256(gen_types.encode()).hexdigest() == source_contract["generator_types_sha256"]
    )
    expanded = raw.replace(
        "static inline bool double_is_int32",
        types + "\n" + gen_types + "\nstatic inline bool double_is_int32",
        1,
    )
    expanded = re.sub(r"^static const \w+ \w+(?:\[[^]\n]*\])?;\n", "", expanded, flags=re.M)
    boundary = "\n }\n\nstatic void js_async_generator_reject("
    assert expanded.count(boundary) == 1
    expanded = expanded.replace(boundary, "\n}\n\nstatic void js_async_generator_reject(", 1)
    formatted = "static int JS_PRINTF_FORMAT_ATTR(3, 4) JS_ThrowTypeErrorOrFalse("
    assert expanded.count(formatted) == 1
    expanded = expanded.replace(formatted, "static int JS_ThrowTypeErrorOrFalse(", 1)
    settle = functions["js_async_generator_resolve_or_reject"]
    call = "    ret = JS_Call(ctx, next->resolving_funcs[is_reject], JS_UNDEFINED, 1,\n                  &result);"
    assert settle.count(call) == 1
    settle = settle.replace(
        call,
        """    if (JS_IsUndefined(next->resolving_funcs[0]) && JS_IsUndefined(next->resolving_funcs[1]))
        ret = js_generator_capability_settle(ctx, next->promise, result, is_reject);
    else
"""
        + call,
        1,
    )
    assert expanded.count(functions["js_async_generator_resolve_or_reject"]) == 1
    expanded = expanded.replace(functions["js_async_generator_resolve_or_reject"], settle, 1)
    await_body = functions["js_async_generator_await"].replace(
        "static int js_async_generator_await(", "static int js_generator_capability_await(", 1
    )
    assert await_body.count("JSValue value)") == 1
    await_body = await_body.replace("JSValue value)", "JSValue value, unsigned await_flags)", 1)
    marker = "    if (JS_IsException(promise))\n        goto fail;"
    assert await_body.count(marker) == 1
    await_body = await_body.replace(
        marker,
        marker
        + """
    if (await_flags & 2) {
        int ready = js_ready_generator_await_try(ctx, s, promise);
        if (ready) {
            JS_FreeValue(ctx, promise);
            return ready < 0 ? -1 : 0;
        }
    }
""",
        1,
    )
    marker = "    promise = js_promise_resolve(ctx, ctx->promise_ctor,"
    assert await_body.count(marker) == 1
    await_body = await_body.replace(
        marker,
        """    if (await_flags & 1) {
        int ready = js_ready_generator_direct_try(ctx, s, value);
        if (ready) return ready < 0 ? -1 : 0;
    }
"""
        + marker,
        1,
    )
    parent = functions["js_async_generator_resume_next"].replace(
        "static void js_async_generator_resume_next(", "void JS_GeneratorCapabilityResume(", 1
    )
    opening = parent.index("\n{") + 2
    parent = (
        parent[:opening]
        + """
    unsigned char mode = js_generator_capability_get_mode();
    if (mode & 128) { qjs_generator_capability_original(ctx, s); return; }
"""
        + parent[opening:]
    )
    call = "js_async_generator_await(ctx, s, value)"
    assert parent.count(call) == 1
    parent = parent.replace(call, "js_generator_capability_await(ctx, s, value, mode & 3)", 1)
    promise_new = functions["js_promise_new"].replace(
        "static JSValue js_promise_new(", "static JSValue js_generator_capability_new(", 1
    )
    opening = promise_new.index("\n{") + 2
    promise_new = (
        promise_new[:opening]
        + "\n    resolving_funcs[0] = resolving_funcs[1] = JS_UNDEFINED;\n"
        + promise_new[opening:]
    )
    call = "    if (js_create_resolving_functions(ctx, resolving_funcs, obj)) {"
    assert promise_new.count(call) == 1
    promise_new = promise_new.replace(
        call,
        "    if (ctx->rt->promise_hook && js_create_resolving_functions(ctx, resolving_funcs, obj)) {",
        1,
    )
    next_body = functions["js_async_generator_next"].replace(
        "static JSValue js_async_generator_next(", "JSValue JS_GeneratorCapabilityNext(", 1
    )
    opening = next_body.index("\n{") + 2
    next_body = (
        next_body[:opening]
        + """
    if (!(js_generator_capability_get_mode() & 4) ||
        !JS_GetOpaque(this_val, JS_CLASS_ASYNC_GENERATOR) || !JS_IsObject(ctx->promise_ctor) ||
        ctx->rt->promise_hook ||
        js_check_stack_overflow(ctx->rt, 4096))
        return qjs_generator_capability_original_next(ctx, this_val, argc, argv, magic);
"""
        + next_body[opening:]
    )
    call = "JS_NewPromiseCapability(ctx, resolving_funcs)"
    assert next_body.count(call) == 1
    next_body = next_body.replace(
        call, "js_generator_capability_new(ctx, JS_UNDEFINED, resolving_funcs)", 1
    )
    call = "js_async_generator_resume_next(ctx, s)"
    assert next_body.count(call) == 1
    next_body = next_body.replace(call, "JS_GeneratorCapabilityResume(ctx, s)", 1)
    callback = functions["js_async_generator_resolve_function"].replace(
        "static JSValue js_async_generator_resolve_function(",
        "static JSValue JS_GeneratorCapabilityReaction(",
        1,
    )
    assert callback.count(call) == 1
    callback = callback.replace(call, "JS_GeneratorCapabilityResume(ctx, s)", 1)
    preface = """
#undef JS_CallInternal
#define JS_CallInternal JS_FrameDispatchInternal
extern JSValue JS_FrameDispatchInternal(JSContext *, JSValueConst, JSValueConst,
                                       JSValueConst, int, JSValueConst *, int);
#define js_async_generator_resolve_function JS_GeneratorCapabilityReaction
static JSValue JS_GeneratorCapabilityReaction(JSContext *, JSValueConst, int,
                                               JSValueConst *, int, JSValueConst *);
static JSValue js_generator_capability_settle(JSContext *, JSValueConst, JSValueConst, bool);
"""
    body = (
        source_text(source, "generator-capability.inc")
        + "\n"
        + promise_new
        + "\n"
        + await_body
        + "\n"
        + parent
        + "\n"
        + next_body
        + "\n"
        + callback
    )
    return expanded, preface, body
