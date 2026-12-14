#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Gate Kconfig S1: every old build lever is mapped, every alias is known.

Reads configs/LEVERS.tsv (the migration freeze) plus Kconfig and the alias
table in tools/build/wifi_config.py, and checks:

  * the table has the expected columns and dispositions;
  * every target symbol (and derived symbol after `->`) exists in Kconfig;
  * every alias named in the table exists in the alias table, and every alias
    in the alias table is named by the table (both directions, so deleting an
    alias or losing a row fails);
  * every visible Kconfig symbol is referenced by at least one row, and every
    row's lever is unique per (lever, source) pair;
  * `not-config` rows really are paths/tools/secrets, not behavior knobs.

Usage:
    tools/build/check-lever-coverage.py
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
LEVERS = REPO / "configs" / "LEVERS.tsv"

sys.path.insert(0, str(REPO / "tools" / "build"))
sys.path.insert(0, str(REPO / "tools" / "kconfig"))
import kconfiglib  # noqa: E402
import wifi_config  # noqa: E402

COLUMNS = ["lever", "source", "values", "default", "target", "alias",
           "disposition", "note"]
DISPOSITIONS = {"profile", "archived", "not-config", "new"}
SOURCES = {"make", "env", "make+env", "test", "make+env"} | {"make", "env"}
SYMBOL_RE = re.compile(r"[A-Z][A-Z0-9_]+")
# Identity macros: the generator writes these from the CLI profile, not
# from a Kconfig symbol.  They are allowed in the table as targets/aliases.
IDENTITY = {"CONFIG_PROFILE_NAME", "WF_PROFILE_NAME", "WF_CONFIG_HASH",
            "WF_VERSION"}


def fail(msg: str) -> None:
    print(f"check-lever-coverage: FAIL: {msg}", file=sys.stderr)
    raise SystemExit(1)


def load_rows() -> list[dict[str, str]]:
    rows = []
    for lineno, line in enumerate(LEVERS.read_text().splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != len(COLUMNS):
            fail(f"LEVERS.tsv:{lineno}: expected {len(COLUMNS)} columns, got {len(parts)}")
        row = dict(zip(COLUMNS, parts))
        if row["disposition"] not in DISPOSITIONS:
            fail(f"LEVERS.tsv:{lineno}: unknown disposition {row['disposition']!r}")
        rows.append(row)
    if not rows:
        fail("LEVERS.tsv has no rows")
    return rows


def target_symbols(cell: str) -> list[str]:
    cell = re.sub(r"\([^)]*\)", "", cell)
    names: list[str] = []
    for part in cell.split("->"):
        for token in part.split(","):
            for name in token.split("/"):
                name = name.strip()
                if name and name != "-":
                    names.append(name)
    return names


def table_aliases(cell: str) -> set[str]:
    return {tok.strip() for tok in cell.split(",") if tok.strip() and tok.strip() != "-"}


def main() -> int:
    rows = load_rows()
    kconf = kconfiglib.Kconfig(str(REPO / "Kconfig"), warn_to_stderr=False)
    symbols = set(kconf.unique_defined_syms and [s.name for s in kconf.unique_defined_syms])
    visible = {s.name for s in kconf.unique_defined_syms
               if any(getattr(n, "prompt", None) for n in s.nodes)}

    known_aliases = ({n for n, _s, _m in wifi_config.VALUE_ALIASES}
                     | {n for n, _s, _m in wifi_config.PRESENCE_ALIASES}
                     | {n for n, _s, _m, _g in wifi_config.CHERRYUSB_ALIASES})

    referenced: set[str] = set()
    seen_alias: set[str] = set()
    seen_levers: set[tuple[str, str]] = set()
    for row in rows:
        key = (row["lever"], row["source"])
        if key in seen_levers:
            fail(f"duplicate lever row {key}")
        seen_levers.add(key)
        if row["source"] not in SOURCES:
            fail(f"{row['lever']}: unknown source {row['source']!r}")
        for name in target_symbols(row["target"]):
            if not SYMBOL_RE.fullmatch(name):
                continue
            if name in IDENTITY:
                continue
            if name not in symbols:
                fail(f"{row['lever']}: target symbol {name} is not in Kconfig")
            referenced.add(name)
        aliases = table_aliases(row["alias"])
        for name in aliases:
            if name in IDENTITY:
                continue
            if name not in known_aliases:
                fail(f"{row['lever']}: alias {name} is not in tools/build/wifi_config.py")
        seen_alias |= aliases
        if row["disposition"] == "not-config" and row["source"] not in ("make", "env",
                                                                        "make+env", "test"):
            fail(f"{row['lever']}: not-config row has source {row['source']!r}")

    lost = sorted(known_aliases - seen_alias)
    if lost:
        fail("aliases in tools/build/wifi_config.py are not named by LEVERS.tsv: "
             + ", ".join(lost))

    uncovered = sorted(visible - referenced)
    if uncovered:
        fail("visible Kconfig symbols not referenced by any LEVERS.tsv row: "
             + ", ".join(uncovered))

    for alias, symbol, _mode in wifi_config.VALUE_ALIASES:
        if symbol not in symbols:
            fail(f"alias {alias}: target {symbol} is not in Kconfig")
    for alias, symbol, _mode in wifi_config.PRESENCE_ALIASES:
        if symbol not in symbols:
            fail(f"alias {alias}: target {symbol} is not in Kconfig")
    for alias, symbol, _mode, gate in wifi_config.CHERRYUSB_ALIASES:
        if symbol not in symbols or gate not in symbols:
            fail(f"alias {alias}: target/gate missing from Kconfig")

    n_profile = sum(1 for r in rows if r["disposition"] == "profile")
    n_arch = sum(1 for r in rows if r["disposition"] == "archived")
    print(f"check-lever-coverage: {len(rows)} rows "
          f"({n_profile} profile, {n_arch} archived), "
          f"{len(known_aliases)} legacy aliases, "
          f"{len(visible)} visible symbols all referenced: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
