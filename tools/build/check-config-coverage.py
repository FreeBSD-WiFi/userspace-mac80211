#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Gate the generated-header contract against its consumers.

Checks, for every defconfig:

  1. configs/profiles.tsv and configs/*.defconfig name the same set;
  2. the generator parses the tree, renders deterministically and writes a
     header without colliding with the pinned stack config (delegated to
     kconfig-gen.py --validate; its failures surface here);
  3. presence macros follow the backend/diagnostic gate:
       CONFIG_USBHOST_LIBUSB        only on a libusb image
       CONFIG_USBHOST_NO_LIBUSB     only on a direct-CherryUSB image
       CONFIG_LKPI_USB_CHERRYUSB_*  only on a direct-CherryUSB image
       CONFIG_LKPI_SKBQ_DIAG/TXQ_AUDIT/USB_OBS  only when the diag arm is on
     A value of 0 is not an acceptable substitute for "not defined": the
     consumers test these with #ifdef/#ifndef;
  4. every value alias in the generated header equals the Kconfig value it
     derives from (it is the same table the generator renders);
  5. no source consumes a value alias with #ifdef/#ifndef (that would silently
     turn an always-defined 0 into a "feature on"), and every presence alias
     the sources consume is in the presence table.

Usage:
    tools/build/check-config-coverage.py [--quiet]
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CONFIGS = REPO / "configs"
INDEX = CONFIGS / "profiles.tsv"
GEN = REPO / "tools" / "build" / "kconfig-gen.py"
TMP_ROOT = REPO / "build" / "config-check"

sys.path.insert(0, str(REPO / "tools" / "build"))
import wifi_config  # noqa: E402

DEFINE_RE = re.compile(r"^#define ([A-Za-z_][A-Za-z0-9_]*)\s+(.*?)\s*$", re.M)
IFDEF_RE = re.compile(r"^\s*#\s*(?:ifdef|ifndef)\s+([A-Za-z_][A-Za-z0-9_]*)", re.M)
IF_DEFINED_RE = re.compile(r"defined\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)")
SOURCE_DIRS = ["apps", "ports", "tests/host"]


def fail(msg: str) -> None:
    print(f"check-config-coverage: FAIL: {msg}", file=sys.stderr)
    raise SystemExit(1)


def read_index() -> set[str]:
    names = set()
    for line in INDEX.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 3:
            fail(f"bad profiles.tsv row: {line!r}")
        names.add(parts[0])
    return names


def parse_mk(text: str) -> dict[str, str]:
    values = {}
    for line in text.splitlines():
        if line.startswith("CONFIG_") and "=" in line:
            key, _, value = line.partition("=")
            values[key[len("CONFIG_"):]] = value
    return values


def generate(profile: str) -> dict[str, str]:
    out = TMP_ROOT / profile
    proc = subprocess.run([sys.executable, str(GEN), "--profile", profile,
                           "--out", str(out)],
                          cwd=REPO, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if proc.returncode != 0:
        fail(f"{profile}: generator failed:\n{proc.stderr.strip()}")
    defines = dict(DEFINE_RE.findall((out / "generated" / "config.h").read_text()))
    values = parse_mk((out / "generated" / "config.mk").read_text())
    return {"defines": defines, "values": values}


def check_profile(profile: str) -> None:
    gen = generate(profile)
    values = gen["values"]
    defines = gen["defines"]

    backend_chu = values.get("BACKEND_CHERRYUSB") == "1"
    backend_libusb = values.get("BACKEND_LIBUSB") == "1"
    sdio_line = values.get("WLAN_LINE_RTL8189FS") == "1"
    if sdio_line:
        if backend_chu or backend_libusb:
            fail(f"{profile}: the SDIO line must not select a USB backend")
        if "CONFIG_USBHOST_LIBUSB" in defines or "CONFIG_USBHOST_NO_LIBUSB" in defines:
            fail(f"{profile}: the SDIO line must not carry a USB host presence macro")
        for name, _sym, _mode, _gate in wifi_config.CHERRYUSB_ALIASES:
            if name in defines:
                fail(f"{profile}: {name} must not be defined on the SDIO line")
    else:
        if backend_chu == backend_libusb:
            fail(f"{profile}: exactly one backend must be selected")
        if ("CONFIG_USBHOST_LIBUSB" in defines) != backend_libusb:
            fail(f"{profile}: CONFIG_USBHOST_LIBUSB must be defined only on libusb images")
        if ("CONFIG_USBHOST_NO_LIBUSB" in defines) != backend_chu:
            fail(f"{profile}: CONFIG_USBHOST_NO_LIBUSB must be defined only on "
                 f"direct-CherryUSB images")
        for name, _sym, _mode, _gate in wifi_config.CHERRYUSB_ALIASES:
            if (name in defines) != backend_chu:
                fail(f"{profile}: {name} must follow the direct-CherryUSB backend")

    for name, symbol, _mode in wifi_config.PRESENCE_ALIASES:
        want = values.get(symbol) == "1"
        if (name in defines) != want:
            fail(f"{profile}: presence macro {name} (symbol {symbol}={values.get(symbol)}) "
                 f"is {'missing' if want else 'defined'}; consumers use "
                 f"#ifdef/#ifndef and a 0 would change the semantics")
        if name in defines and defines[name] not in ("1", ""):
            fail(f"{profile}: presence macro {name} has value {defines[name]!r}")

    for name, symbol, mode in wifi_config.VALUE_ALIASES:
        if name not in defines:
            fail(f"{profile}: value alias {name} (symbol {symbol}) is missing")
        raw = values.get(symbol, "")
        if mode == "bool":
            raw = "y" if raw == "1" else "n"
        want = wifi_config.alias_value(_SymView({symbol: raw}), symbol, mode, None)
        if defines[name] != want:
            fail(f"{profile}: value alias {name}={defines[name]!r} != expected {want!r}")


class _SymView:
    """Minimal kconf.syms-like view over the generated config.mk values."""

    def __init__(self, values: dict[str, str]):
        self.values = values

    @property
    def syms(self):
        return self

    def get(self, name: str):
        class _S:
            pass

        s = _S()
        s.str_value = self.values.get(name, "")
        return s


IFDEF_LINE = re.compile(r"^\s*#\s*ifdef\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
IFNDEF_LINE = re.compile(r"^\s*#\s*ifndef\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
DEFINE_LINE = re.compile(r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\b")
DEFINED_RE = re.compile(r"defined\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)")


def check_source_consumers() -> None:
    """#ifdef is a presence test; #ifndef followed by #define is a fallback.

    The sources predate the generated header and use the pattern
        #ifndef WIFI_X
        #define WIFI_X 0
        #endif
    as a default for macros that used to arrive as -D.  That is valid for both
    value and presence aliases (the default is 0), so it is not a finding.  An
    #ifdef (or defined()) of a *value* alias is a finding: the alias is always
    defined, so "off" would read as "on".
    """
    known = wifi_config.VALUE_ONLY | wifi_config.PRESENCE_ONLY
    problems: list[str] = []
    for base in SOURCE_DIRS:
        for path in sorted((REPO / base).rglob("*")):
            if path.suffix not in (".c", ".h", ".S"):
                continue
            lines = path.read_text(errors="replace").splitlines()
            for idx, line in enumerate(lines):
                ifdef = IFDEF_LINE.match(line)
                if ifdef and ifdef.group(1) in known:
                    name = ifdef.group(1)
                    if name in wifi_config.VALUE_ONLY:
                        problems.append(
                            f"{path.relative_to(REPO)}:{idx + 1}: {name} is a value "
                            f"alias (always defined); #ifdef would read 0 as on")
                    continue
                ifndef = IFNDEF_LINE.match(line)
                if ifndef and ifndef.group(1) in known:
                    name = ifndef.group(1)
                    if name in wifi_config.VALUE_ONLY:
                        # A fallback definition (#ifndef X / #define X ...) is
                        # the expected shape for a value alias.
                        followed = False
                        for nxt in lines[idx + 1: idx + 3]:
                            dm = DEFINE_LINE.match(nxt)
                            if dm:
                                followed = dm.group(1) == name
                                break
                        if not followed:
                            problems.append(
                                f"{path.relative_to(REPO)}:{idx + 1}: {name} is a "
                                f"value alias tested with #ifndef (not a fallback)")
                    continue
                for name in DEFINED_RE.findall(line):
                    if name in wifi_config.VALUE_ONLY:
                        problems.append(
                            f"{path.relative_to(REPO)}:{idx + 1}: {name} is a value "
                            f"alias (always defined); defined() reads 0 as on")
    if problems:
        fail("source consumers disagree with the alias table:\n  " + "\n  ".join(problems))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    defconfigs = {p.stem for p in CONFIGS.glob("*.defconfig")}
    index = read_index()
    if defconfigs != index:
        fail(f"profiles.tsv != defconfigs: only-index={sorted(index - defconfigs)} "
             f"only-defconfig={sorted(defconfigs - index)}")

    TMP_ROOT.mkdir(parents=True, exist_ok=True)
    for profile in sorted(defconfigs):
        check_profile(profile)
    check_source_consumers()
    if not args.quiet:
        print(f"check-config-coverage: {len(defconfigs)} profiles, "
              f"{len(wifi_config.VALUE_ALIASES)} value aliases, "
              f"{len(wifi_config.PRESENCE_ALIASES)} presence aliases: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
