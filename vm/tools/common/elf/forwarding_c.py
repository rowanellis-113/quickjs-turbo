"""Complete shared .call normalization, logical frames and native ownership.

Private returning probes receive32 separate scratch bytes cleanly without cloning.
"""

from c_workers import replace_one


def literal(source, name, variable):
    import importlib.util
    from common.paths import tool_path

    if (name, variable) in {
        ("call-forward", "ENTER"),
        ("call-forward", "PARENTS"),
        ("call-forward-owned", "CAPTURED_PROOF"),
    }:
        import call_forward_c as m

        return getattr(m, variable)
    if (name, variable) in {("call-prepare-c", "DATA_TYPE"), ("call-prepare-c", "KERNEL")}:
        import call_prepare_c as m

        return getattr(m, variable)
    sp = importlib.util.spec_from_file_location(
        "fwd_lit_" + name.replace("-", "_"), tool_path(name)
    )
    m = importlib.util.module_from_spec(sp)
    sp.loader.exec_module(m)
    return getattr(m, variable)


def release(text):
    old = "    rt->current_stack_frame = frame->sf.prev_frame;"
    new = (
        """    /* Keep logical wrappers visible through every observable close/free. */
    size_t forward_bytes=js_frame_forward_take(frame);
    used_bytes-=forward_bytes;
#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY
    js_frame_release_stack(rt,forward_bytes);
#endif
"""
        + old
    )
    return replace_one(text, old, new, "logical wrapper release after child cleanup")
