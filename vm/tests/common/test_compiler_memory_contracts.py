"""Contract checks for compiler-memory shared-source registration and own-bytecode-tail metadata."""

import argparse
import json
from pathlib import Path
import sys

VM_ROOT = Path(__file__).resolve().parents[2]


def verify_receipt(receipt_path: Path):
    assert receipt_path.is_file(), f"Required own-bytecode receipt missing: {receipt_path}"
    key = "tail_bound" if receipt_path.name == "PROPERTIES.json" else "reservation"
    data = json.loads(receipt_path.read_text(encoding="utf-8"))
    entries = data.get("entries", [])
    if "JS_FrameOwnBytecodeAllocateContext" not in entries:
        return False
    assert "JS_FrameOwnBytecodeAllocateCodeContext" in entries, (receipt_path, entries)
    rule = data.get(key, "")
    assert rule == (
        "code_len in 1..2048: 6+code_len (JS_FrameOwnBytecodeAllocateCodeContext); 0 otherwise; "
        "legacy JS_FrameOwnBytecodeAllocateContext: 6+min(original allocation bytes,2048)"
    ), (receipt_path, key, rule)
    inv = data.get("creator_inventory", {})
    inv_res = inv.get("reservation", "")
    allocation_rules = (
        "JS_FrameOwnBytecodeAllocateCodeContext(ctx, function_size, code_len): "
        "extra=6+code_len for 0<code_len<=FRAME_MAX_CODE(2048), 0 otherwise "
        "(code_len 0/1/2047/2048/2049 -> extra 0/7/2053/2054/0 B). "
        "Legacy compatibility entry JS_FrameOwnBytecodeAllocateContext(ctx, function_size) "
        "retains extra=6+min(original_function_allocation_bytes,FRAME_MAX_CODE(2048))."
    )
    assert allocation_rules in inv_res, (receipt_path, inv_res)
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--require-receipt", action="append", default=[])
    args = ap.parse_args()
    build_dir = Path(args.build_dir)

    # 1. shared-source.inc and arena-pool.inc must stay registered in sources.json and Backports.cmake.
    sources = json.loads((VM_ROOT / "src/sources.json").read_text(encoding="utf-8"))
    assert sources.get("shared-source.inc") == "src/common/memory/shared-source.inc"
    assert sources.get("arena-pool.inc") == "src/common/memory/arena-pool.inc"
    backports_cmake = (VM_ROOT / "cmake/common/Backports.cmake").read_text(encoding="utf-8")
    assert "src/common/memory/shared-source.inc" in backports_cmake
    assert "src/common/memory/arena-pool.inc" in backports_cmake

    # 2. Verify required own-bytecode receipts explicitly, plus any generated in build_dir.
    checked_paths = set()
    for req in args.require_receipt:
        rp = Path(req).resolve()
        ok = verify_receipt(rp)
        assert ok, f"Required receipt lacked own-bytecode allocator inventory: {rp}"
        checked_paths.add(rp)

    generated = build_dir / "generated"
    if generated.is_dir():
        for filename in ("PROPERTIES.json", "PROPERTY-HINTS.json"):
            for receipt_path in sorted(generated.rglob(filename)):
                rp = receipt_path.resolve()
                if rp in checked_paths:
                    continue
                if verify_receipt(rp):
                    checked_paths.add(rp)

    assert len(checked_paths) >= len(args.require_receipt), (checked_paths, args.require_receipt)
    print(f"COMPILER_MEMORY_CONTRACTS_PASS receipts={len(checked_paths)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
