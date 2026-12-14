#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Check that every relative Markdown link in the public docs resolves.

A standalone clone of this repository must be readable on its own: a link like
`../../docs/architecture.md` is a defect (it only works inside the private
workspace).  External http(s) links and in-page anchors are ignored; fenced code
blocks are stripped before scanning so documentation examples do not count.

Usage:
    tools/check-doc-links.py [--quiet]
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
LINK_RE = re.compile(r"\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")
FENCE_RE = re.compile(r"^```.*?^```", re.M | re.S)
SKIP_PREFIXES = ("http://", "https://", "mailto:", "#")


def markdown_files() -> list[Path]:
    try:
        tracked = subprocess.check_output(
            ["git", "-C", str(REPO), "ls-files", "*.md"], text=True).split()
    except subprocess.CalledProcessError:
        tracked = []
    files = [REPO / name for name in tracked]
    if not files:
        files = [p for p in REPO.rglob("*.md")
                 if "build" not in p.parts and "external" not in p.parts]
    return sorted(p for p in files if p.is_file())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    problems: list[str] = []
    count = 0
    for path in markdown_files():
        text = FENCE_RE.sub("", path.read_text(errors="replace"))
        for target in LINK_RE.findall(text):
            if target.startswith(SKIP_PREFIXES):
                continue
            target = target.split("#", 1)[0].split("?", 1)[0]
            if not target:
                continue
            count += 1
            resolved = (path.parent / target).resolve()
            try:
                resolved.relative_to(REPO.resolve())
            except ValueError:
                problems.append(f"{path.relative_to(REPO)}: link escapes the repository: {target}")
                continue
            if not resolved.exists():
                problems.append(f"{path.relative_to(REPO)}: broken link: {target}")
    if problems:
        print("check-doc-links: FAIL", file=sys.stderr)
        for problem in problems:
            print(f"  {problem}", file=sys.stderr)
        return 1
    if not args.quiet:
        print(f"check-doc-links: {count} relative links resolve: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
