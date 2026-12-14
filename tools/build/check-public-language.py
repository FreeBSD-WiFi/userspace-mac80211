#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Reject internal stage identifiers in the public-facing documents.

This repository is the public side of the project.  Its first-party prose uses
descriptive words (compile, link, probe, attach, scan, join, data, throughput);
the private ledger's stage numbers (round identifiers, ADR numbers, phase
numbers) and the workshop vocabulary (arm, lever, face) are not part of the
public vocabulary.

The checker scans README.md, README_zh.md and docs/**/*.md.  A baseline records
historical occurrences: it is debt, not permission.  Remove a hit and
regenerate with --update; never add one.

Usage:
    tools/check-public-language.py
    tools/check-public-language.py --update
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
BASELINE = REPO / "tools" / "build" / "public-language-baseline.json"
EXCLUDE = {"docs/HISTORY.md", "docs/ARCHIVE-ARMS.md", "docs/CONSOLE-EVIDENCE.md",
           "docs/PUBLIC-LANGUAGE.md"}

TOKENS = [
    # private stage/round identifiers
    r"\bS[1-6]\b", r"\bG[0-7]\b", r"\bC0\b", r"\bT[0-6]\b", r"\bE[1-7]\b",
    r"\bADR-\d+\b", r"\bPhase [0-9]+\b",
    # workshop vocabulary
    r"\blever\b", r"\bface\b",
    r"\b(?:A/B|diagnostic|control|delivery|throughput) arm\b",
    r"硬门", r"诊断臂", r"臂",
]
TOKEN_RE = re.compile("|".join(f"(?:{t})" for t in TOKENS))


def public_files() -> list[Path]:
    files = [REPO / "README.md", REPO / "README_zh.md"]
    files += sorted((REPO / "docs").rglob("*.md"))
    return [p for p in files if p.is_file()]


def scan() -> dict[str, dict[str, int]]:
    found: dict[str, dict[str, int]] = {}
    for path in public_files():
        rel = str(path.relative_to(REPO))
        if rel in EXCLUDE:
            continue
        counts: dict[str, int] = {}
        for lineno, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            for match in TOKEN_RE.finditer(line):
                counts[match.group(0)] = counts.get(match.group(0), 0) + 1
        if counts:
            found[rel] = counts
    return found


def load_baseline() -> dict[str, dict[str, int]]:
    if not BASELINE.is_file():
        return {}
    return json.loads(BASELINE.read_text())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--update", action="store_true",
                    help="rewrite the baseline from the current tree")
    args = ap.parse_args()

    found = scan()
    if args.update:
        BASELINE.parent.mkdir(parents=True, exist_ok=True)
        BASELINE.write_text(json.dumps(found, indent=2, sort_keys=True) + "\n")
        print(f"check-public-language: baseline updated ({sum(sum(v.values()) for v in found.values())} hits)")
        return 0

    baseline = load_baseline()
    problems = []
    for rel, counts in found.items():
        allowed = baseline.get(rel, {})
        for token, n in counts.items():
            if n > allowed.get(token, 0):
                problems.append(f"{rel}: '{token}' x{n} (baseline {allowed.get(token, 0)})")
    if problems:
        print("check-public-language: FAIL", file=sys.stderr)
        for problem in problems:
            print(f"  {problem}", file=sys.stderr)
        print("  use a descriptive stage word; internal identifiers stay in the private run records",
              file=sys.stderr)
        return 1
    print("check-public-language: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
