#!/usr/bin/env python3
"""Compute safe GHCR image tags for multi-arch QuickJS-Turbo runtime builds."""

from __future__ import annotations

import argparse
import re
import sys

RELEASE_TAG_RE = re.compile(
    r"^v[0-9]+\.[0-9]+\.[0-9]+-turbo\.[0-9]+(?:-(?:alpha|beta|rc)\.[0-9]+)?$"
)
PRERELEASE_SUFFIX_RE = re.compile(r"-(?:alpha|beta|rc)\.[0-9]+$")


def _normalize_release_tag(raw: str) -> str:
    tag = raw.strip()
    if tag.startswith("refs/tags/"):
        tag = tag[len("refs/tags/") :]
    if not tag:
        return ""
    if not RELEASE_TAG_RE.match(tag):
        raise ValueError(f"Unsupported QuickJS-Turbo release tag: {raw!r}")
    return tag


def compute_tags(
    image: str,
    sha: str,
    event_name: str,
    ref: str,
    release_tag: str = "",
    prerelease: bool = False,
) -> list[str]:
    """Return ordered, deduplicated GHCR tags for a runtime image publish.

    Policy:
    - Always emit ``<image>:sha-<12>``.
    - A validated release tag emits ``:<tag>`` and ``:<tag-without-v>``; it
      emits ``:latest`` only when not marked/suffixed as a prerelease.
    - Without a release tag, ``:latest`` is emitted ONLY on trusted
      ``refs/heads/main`` pushes or explicit ``workflow_dispatch`` on ``main``;
      non-main branches never overwrite ``:latest``.
    """
    clean_image = image.strip().lower()
    if not clean_image:
        raise ValueError("image must be non-empty")
    clean_sha = sha.strip().lower()
    if len(clean_sha) < 12 or not re.fullmatch(r"[0-9a-f]+", clean_sha):
        raise ValueError(f"Invalid git SHA: {sha!r}")

    tags: list[str] = [f"{clean_image}:sha-{clean_sha[:12]}"]

    effective_tag = ""
    if release_tag.strip():
        effective_tag = _normalize_release_tag(release_tag)
    elif ref.startswith("refs/tags/v") and "-turbo." in ref:
        effective_tag = _normalize_release_tag(ref)

    is_prerelease = bool(prerelease) or bool(
        effective_tag and PRERELEASE_SUFFIX_RE.search(effective_tag)
    )

    if effective_tag:
        tags.append(f"{clean_image}:{effective_tag}")
        tags.append(f"{clean_image}:{effective_tag[1:]}")
        if not is_prerelease:
            tags.append(f"{clean_image}:latest")
    elif ref == "refs/heads/main" and event_name in {"push", "workflow_dispatch"}:
        tags.append(f"{clean_image}:latest")

    return list(dict.fromkeys(tags))


def _parse_bool(value: str) -> bool:
    norm = value.strip().lower()
    if norm in {"1", "true", "yes"}:
        return True
    if norm in {"0", "false", "no", ""}:
        return False
    raise argparse.ArgumentTypeError(f"Expected boolean value, got {value!r}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True)
    parser.add_argument("--sha", required=True)
    parser.add_argument("--event-name", required=True)
    parser.add_argument("--ref", required=True)
    parser.add_argument("--release-tag", default="")
    parser.add_argument("--prerelease", type=_parse_bool, default=False)
    args = parser.parse_args(argv)

    tags = compute_tags(
        image=args.image,
        sha=args.sha,
        event_name=args.event_name,
        ref=args.ref,
        release_tag=args.release_tag,
        prerelease=args.prerelease,
    )
    for tag in tags:
        print(tag)
    return 0


if __name__ == "__main__":
    sys.exit(main())
