#!/usr/bin/env python3
"""Reproduce the two QuickJS-NG snapshot imports in a temporary repository."""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

# Each boundary pairs an upstream parent with the first Turbo commit that used it.
IMPORTS = (
    ("bf8988fc401e737f9946cd10a3463b48aab0fd7e", "288feb216e513f97f26129f7761ef31dc9dce4b7"),
    ("7b5f588e0f9b643e2996f291bfc861abeaceddc2", "70e2201626e7fb4013f61565ab8be8335bf6b496"),
)
REF = "refs/heads/turbo-history"


def git(repo: Path, *args: str, data: bytes | None = None) -> bytes:
    return subprocess.run(
        ["git", "--no-replace-objects", *args],
        cwd=repo,
        input=data,
        stdout=subprocess.PIPE,
        check=True,
    ).stdout


def resolve(repo: Path, ref: str) -> str:
    return (
        git(repo, "rev-parse", "--verify", "--end-of-options", ref + "^{commit}").decode().strip()
    )


def snapshot(repo: Path, upstream: str, child: str, parent: str) -> bytes:
    if upstream not in git(repo, "show", "-s", "--format=%P", child).decode().split():
        raise ValueError(f"Missing upstream parent of {child}")
    tree = git(repo, "rev-parse", upstream + "^{tree}").decode().strip()
    raw = git(repo, "cat-file", "commit", child)
    date = next(line for line in raw.splitlines() if line.startswith(b"committer ")).rsplit(
        b"> ", 1
    )[1]
    ident = "QuickJS-NG source snapshot <upstream-import@quickjs-turbo.invalid> " + date.decode()
    parents = f"parent {parent}\n" if parent else ""
    return (
        f"tree {tree}\n{parents}author {ident}\ncommitter {ident}\n\n"
        f"Import QuickJS-NG source snapshot {upstream[:12]}\n\n"
        "This generated snapshot preserves the upstream source tree and license.\n"
        "The original authors and commit history are available upstream.\n\n"
        f"Upstream: https://github.com/quickjs-ng/quickjs/commit/{upstream}\n"
        f"Upstream-tree: {tree}\n"
    ).encode()


def replay(raw: bytes, mapping: dict[str, str]) -> bytes:
    header, message = raw.split(b"\n\n", 1)
    lines = []
    for line in re.split(b"\n(?! )", header):
        key, value = line.split(b" ", 1)
        if key == b"parent":
            parent = value.decode()
            if parent not in mapping:
                raise ValueError(f"Unexpected parent {parent}")
            line = b"parent " + mapping[parent].encode()
        elif key in (b"gpgsig", b"gpgsig-sha256"):
            continue  # The signature applies only to the original commit.
        elif key not in (b"tree", b"author", b"committer", b"encoding"):
            raise ValueError(f"Unsupported commit header {key!r}")
        lines.append(line)
    return b"\n".join(lines) + b"\n\n" + message


def build(repo: Path, source: str) -> str:
    def store(raw: bytes) -> str:
        return git(repo, "hash-object", "-w", "-t", "commit", "--stdin", data=raw).decode().strip()

    mapping: dict[str, str] = {}
    previous = ""
    for upstream, child in IMPORTS:
        git(repo, "merge-base", "--is-ancestor", child, source)
        previous = mapping[upstream] = store(snapshot(repo, upstream, child, previous))

    commits = git(repo, "rev-list", "--topo-order", "--reverse", source, "^" + IMPORTS[-1][0])
    for commit in commits.decode().splitlines():
        mapping[commit] = store(replay(git(repo, "cat-file", "commit", commit), mapping))
    tip = mapping[source]
    roots = git(repo, "rev-list", "--max-parents=0", tip).decode().splitlines()
    if roots != [mapping[IMPORTS[0][0]]] or int(git(repo, "rev-list", "--count", tip)) != len(
        mapping
    ):
        raise ValueError("Unexpected root or missing commits")
    git(repo, "diff", "--exit-code", "--no-ext-diff", "--ignore-submodules=none", source, tip)
    return tip


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", help="original main commit or release tag")
    parser.add_argument("--expect", help="require an exact match with this candidate revision")
    parser.add_argument("--bundle", type=Path, help="export the candidate to a new local bundle")
    args = parser.parse_args()
    if any(key in os.environ for key in ("GIT_DIR", "GIT_OBJECT_DIRECTORY", "GIT_COMMON_DIR")):
        parser.error("run outside Git hooks with no repository overrides")
    src = Path.cwd()
    if git(src, "rev-parse", "--is-shallow-repository").strip() != b"false":
        parser.error("a full clone is required")
    source = resolve(src, args.source)
    expected = resolve(src, args.expect) if args.expect else None
    with tempfile.TemporaryDirectory() as tmp:
        repo = Path(tmp) / "history.git"
        git(src, "clone", "-q", "--bare", "--shared", "--no-tags", "--template=", ".", str(repo))
        tip = build(repo, source)
        if expected and tip != expected:
            parser.error(f"candidate mismatch, computed {tip}, expected {expected}")
        if args.bundle:
            git(repo, "update-ref", REF, tip)
            bundle = Path(tmp) / "history.bundle"
            git(repo, "bundle", "create", str(bundle), REF)
            with bundle.open("rb") as inp, args.bundle.open("xb") as out:
                shutil.copyfileobj(inp, out)
        print(f"{source} -> {tip}")


if __name__ == "__main__":
    main()
