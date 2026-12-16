#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Summarize a `make census` log into pass/fail and the first error classes.

The census is deliberately allowed to fail: S4.0 measures the distance to a
compiling closure, it does not fix it. This tool reads the make output and the
object directory and writes a machine-readable and a human summary.
"""
import argparse
import collections
import json
import os
import re
import sys

CC_RE = re.compile(r"^\s+CC\s+(\S+)\s*$")
ERR_RE = re.compile(r"\[.*?: .*?(build/obj/\S+)\.o\] Error")
ERR_LINE_RE = re.compile(r"(?:fatal )?error:\s*(.*)")
FATAL_RE = re.compile(r"fatal error: (.*)")


def group_of(src: str) -> str:
    if src.startswith("linuxkpi/"):
        return "linuxkpi"
    if src.startswith("linux-wireless/net/wireless/"):
        return "cfg80211"
    if src.startswith("linux-wireless/net/mac80211/"):
        return "mac80211"
    if "/rtw88/" in src:
        return "rtw88"
    return "other"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--sources", required=True)
    ap.add_argument("--log", required=True)
    ap.add_argument("--obj", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    srcs = []
    for line in open(args.sources):
        line = line.split("#", 1)[0].strip()
        if line:
            srcs.append(line)

    log = open(args.log, errors="replace").read().splitlines()
    attempted = set()
    failed = []
    for line in log:
        m = CC_RE.match(line)
        if m:
            attempted.add(m.group(1))
            continue
        m = ERR_RE.search(line)
        if m:
            failed.append(m.group(1).replace("build/obj/", "", 1))

    failed = sorted(set(failed))
    ok = [s for s in srcs if os.path.exists(os.path.join(args.obj, s[:-2] + ".o"))]
    missing = [s for s in srcs if s not in ok]

    # Error classes: the text after "error:" without file paths. This is a
    # sample of the first failure per TU, enough to see the shape of the gap.
    classes = collections.Counter()
    fatal = collections.Counter()
    current = None
    for line in log:
        m = CC_RE.match(line)
        if m:
            current = m.group(1)
            continue
        m = FATAL_RE.search(line)
        if m:
            fatal[m.group(1).strip()] += 1
            continue
        m = ERR_LINE_RE.search(line)
        if m and current:
            classes[m.group(1).strip()] += 1

    per_group = collections.Counter(group_of(s) for s in srcs)
    ok_group = collections.Counter(group_of(s) for s in ok)
    fail_group = collections.Counter(group_of(s) for s in missing)

    summary = {
        "source": "linux-wireless/ (in-tree; provenance b98a1dfd4661670b9e16d9c74da43e0389ef7e62)",
        "sources": len(srcs),
        "attempted": len(attempted),
        "compiled_ok": len(ok),
        "missing": len(missing),
        "failed_targets": len(failed),
        "per_group": dict(per_group),
        "ok_per_group": dict(ok_group),
        "missing_per_group": dict(fail_group),
        "top_errors": classes.most_common(40),
        "top_fatal": fatal.most_common(20),
        "missing_sources": missing,
    }

    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, "summary.json"), "w") as f:
        json.dump(summary, f, indent=2)

    md = [
        "# S4 compile census",
        "",
        f"- source list: {len(srcs)} TUs",
        f"- compiled OK: {len(ok)}",
        f"- missing/failed: {len(missing)}",
        f"- per group (all/ok/missing): "
        + ", ".join(f"{g} {per_group[g]}/{ok_group[g]}/{fail_group[g]}" for g in sorted(per_group)),
        "",
        "## Missing",
        "",
    ]
    md += [f"- `{s}`" for s in missing] or ["(none)"]
    md += ["", "## Top error classes", ""]
    md += [f"- {n}x `{msg}`" for msg, n in classes.most_common(25)] or ["(none)"]
    with open(os.path.join(args.out, "summary.md"), "w") as f:
        f.write("\n".join(md) + "\n")

    print(f"census: {len(ok)}/{len(srcs)} compiled, {len(missing)} missing")
    for g in sorted(per_group):
        print(f"  {g:10s} {ok_group[g]:3d}/{per_group[g]:3d}")
    if classes:
        print("top errors:")
        for msg, n in classes.most_common(8):
            print(f"  {n:3d}x {msg}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
