#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Generate the one configuration fragment a profile's build consumes.

Inputs: the `Kconfig` tree and one defconfig (or a `.config` saved from
menuconfig).  Outputs, and only these, under build/config/<profile>/:

  generated/config.mk   the make view (booleans normalized to 1/0)
  generated/config.h    the C view (force-included; carries the legacy names)
  generated/manifest.json  inputs, outputs and every symbol value
  .config               the kconfiglib file menuconfig edits

The build reads config.mk directly and force-includes config.h; there is no -D
channel.  The generated header is also the image identity: its hash is printed
in the boot fingerprint and recorded in the manifest.

Usage:
  tools/build/kconfig-gen.py --profile <name>
  tools/build/kconfig-gen.py --profile <name> --check
  tools/build/kconfig-gen.py --check-all
  tools/build/kconfig-gen.py --profile <p> --from-config <path>
  tools/build/kconfig-gen.py --profile <p> --from-config <path> --savedefconfig configs/<p>.defconfig
"""

from __future__ import annotations

import argparse
import difflib
import hashlib
import json
import os
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CONFIGS = REPO / "configs"
KCONFIG = REPO / "Kconfig"
DEFAULT_OUT = REPO / "build" / "config"
VERSION_FILE = REPO / "VERSION"
FIXED_STACK_CONFIG = REPO / "manifests" / "config-mac80211.h"

KCONFIG_FILES = ["Kconfig"]
GENERATOR_INPUTS = [
    "tools/build/kconfig-gen.py",
    "tools/build/wifi_config.py",
    "tools/kconfig/kconfiglib.py",
]

# Symbols the rest of the build cannot do without.  An empty value here means
# the defconfig lost a select/dependency and the image would be mis-built.
REQUIRED = ["BSP_PROFILE", "CASE_APP"]

KC = None


class GenError(Exception):
    pass


def sha256_text(text: str) -> str:
    return hashlib.sha256(text.encode()).hexdigest()


def sha256_path(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_kconf():
    global KC
    sys.path.insert(0, str(REPO / "tools" / "kconfig"))
    import kconfiglib  # noqa: E402

    KC = kconfiglib
    if not KCONFIG.is_file():
        raise GenError(f"missing Kconfig tree: {KCONFIG}")
    kconf = kconfiglib.Kconfig(str(KCONFIG), warn_to_stderr=False)
    if kconf.warnings:
        raise GenError("Kconfig warnings:\n  " + "\n  ".join(kconf.warnings))
    return kconf


def all_symbols(kconf):
    """Every defined, non-choice symbol, in stable name order."""
    return sorted(kconf.unique_defined_syms, key=lambda s: s.name)


def is_bool(sym) -> bool:
    return sym.orig_type in (KC.BOOL, KC.TRISTATE)


def c_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def version_string() -> str:
    try:
        return VERSION_FILE.read_text().strip()
    except OSError:
        return "0.0.0"


def check_visible_help(kconf) -> None:
    """Every user-visible symbol must carry help; hidden ones need not."""
    missing = []
    for sym in kconf.unique_defined_syms:
        visible = any(getattr(node, "prompt", None) for node in sym.nodes)
        if not visible:
            continue
        if not any(getattr(node, "help", None) for node in sym.nodes):
            missing.append(sym.name)
    if missing:
        raise GenError("visible Kconfig symbols without help: " + ", ".join(missing))


def ensure_required(kconf) -> None:
    for name in REQUIRED:
        sym = kconf.syms.get(name)
        if sym is None:
            raise GenError(f"required symbol {name} is missing from Kconfig")
        if sym.str_value == "":
            raise GenError(f"required symbol {name} has no value; "
                           f"the defconfig/choice is incomplete")


def symbol_value(sym) -> str:
    if is_bool(sym):
        return sym.str_value
    if sym.str_value == "":
        return "0" if sym.orig_type in (KC.INT, KC.HEX) else ""
    return sym.str_value


def symbol_macros(kconf) -> list[str]:
    """The CONFIG_<name> block for the C header."""
    lines = ["/* ---- build symbols ---- */"]
    for sym in all_symbols(kconf):
        value = symbol_value(sym)
        if is_bool(sym):
            if value == "y":
                lines.append(f"#define CONFIG_{sym.name} 1")
            else:
                lines.append(f"/* CONFIG_{sym.name} is not set */")
        elif sym.orig_type == KC.STRING:
            lines.append(f"#define CONFIG_{sym.name} {c_string(value)}")
        elif sym.orig_type in (KC.INT, KC.HEX):
            lines.append(f"#define CONFIG_{sym.name} {value}")
    return lines


def legacy_aliases(kconf) -> list[str]:
    import wifi_config

    lines = ["", "/* ---- legacy names consumed by the existing sources ---- */",
             "/* Value aliases are always defined (0/1 or a number); presence",
             " * aliases are defined only when their feature is on, because the",
             " * consumer tests them with #ifdef/#ifndef.  See",
             " * tools/build/wifi_config.py for the table. */"]

    for name, symbol, mode in wifi_config.VALUE_ALIASES:
        lines.append(f"#define {name} "
                     f"{wifi_config.alias_value(kconf, symbol, mode, KC)}")

    for name, symbol, _mode in wifi_config.PRESENCE_ALIASES:
        if wifi_config.presence_on(kconf, symbol):
            lines.append(f"#define {name} 1")

    for name, symbol, mode, gate in wifi_config.CHERRYUSB_ALIASES:
        if wifi_config.presence_on(kconf, gate):
            lines.append(f"#define {name} "
                         f"{wifi_config.alias_value(kconf, symbol, mode, KC)}")

    return lines


def render_header(kconf, profile: str, config_hash: str) -> str:
    lines = [
        "/* Generated by tools/build/kconfig-gen.py; do not edit. */",
        "/* The build force-includes this header; it is the only configuration",
        " * channel (no -D macro may appear on a compile or link command).",
        " * Edit configs/<profile>.defconfig or run",
        " * `./make.rtos menuconfig PROFILE=<profile>` instead. */",
        "#ifndef WIFI_STACK_CONFIG_H",
        "#define WIFI_STACK_CONFIG_H",
        "",
    ]
    lines += symbol_macros(kconf)
    lines += [
        "",
        "/* ---- image identity ---- */",
        f"#define WF_PROFILE_NAME {c_string(profile)}",
        f"#define WF_CONFIG_HASH {c_string(config_hash)}",
        f"#define WF_VERSION {c_string(version_string())}",
    ]
    lines += legacy_aliases(kconf)
    lines += ["", "#endif /* WIFI_STACK_CONFIG_H */", ""]
    return "\n".join(lines)


def make_value(sym) -> str:
    value = symbol_value(sym)
    if is_bool(sym):
        return "1" if value == "y" else "0"
    return value


def render_config_mk(kconf, profile: str, config_hash: str) -> str:
    lines = [
        "# Generated by tools/build/kconfig-gen.py from "
        f"configs/{profile}.defconfig; do not edit.",
        "# Edit the defconfig or run `./make.rtos menuconfig` instead.",
        f"CONFIG_PROFILE_NAME={profile}",
        f"CONFIG_CONFIG_HASH={config_hash}",
    ]
    for sym in all_symbols(kconf):
        lines.append(f"CONFIG_{sym.name}={make_value(sym)}")
    lines.append("")
    return "\n".join(lines)


def config_hash(config_mk_without_hash: str) -> str:
    return hashlib.sha256(config_mk_without_hash.encode()).hexdigest()[:8]


def render_manifest(profile: str, defconfig: Path, config_mk: str,
                    header: str, kconf, kc_version: str) -> str:
    values = {sym.name: symbol_value(sym) for sym in all_symbols(kconf)}
    inputs = {p: sha256_path(REPO / p) for p in KCONFIG_FILES + GENERATOR_INPUTS
              if (REPO / p).is_file()}
    inputs[f"configs/{profile}.defconfig"] = sha256_path(defconfig)
    data = {
        "schema": 1,
        "profile": profile,
        "defconfig": f"configs/{profile}.defconfig",
        "generator": "tools/build/kconfig-gen.py",
        "kconfiglib": kc_version,
        "config_hash": re.search(r"^CONFIG_CONFIG_HASH=(\S+)$", config_mk, re.M).group(1),
        "inputs_sha256": inputs,
        "outputs_sha256": {
            "generated/config.mk": sha256_text(config_mk),
            "generated/config.h": sha256_text(header),
        },
        "symbols": values,
    }
    return json.dumps(data, indent=2, sort_keys=True) + "\n"


def check_no_fixed_conflict(header: str) -> None:
    """The kernel stack's fixed config header must not collide with ours."""
    if not FIXED_STACK_CONFIG.is_file():
        return
    fixed = set(re.findall(r"#define (CONFIG_[A-Z0-9_]+)", FIXED_STACK_CONFIG.read_text()))
    ours = set(re.findall(r"#define (CONFIG_[A-Z0-9_]+)", header))
    clash = sorted(fixed & ours)
    if clash:
        raise GenError(
            "generated config.h redefines the pinned stack config: "
            + ", ".join(clash))


def write_if_changed(path: Path, text: str) -> bool:
    if path.exists() and path.read_text() == text:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(text)
    os.replace(tmp, path)
    return True


def load_defconfig(kconf, defconfig: Path) -> None:
    if not defconfig.is_file():
        raise GenError(f"missing defconfig: {defconfig}")
    text = defconfig.read_text()
    if re.search(r"^CONFIG_PROFILE_NAME=", text, re.M):
        raise GenError(f"{defconfig}: CONFIG_PROFILE_NAME is set by the generator, "
                       f"not by a defconfig")
    kconf.load_config(str(defconfig))
    if kconf.missing_syms:
        raise GenError(
            f"{defconfig}: undefined symbols:\n  "
            + "\n  ".join(f"{name}={val}" for name, val in kconf.missing_syms))


def build_files(profile: str, out: Path, defconfig: Path) -> dict[Path, str]:
    kconf = load_kconf()
    load_defconfig(kconf, defconfig)
    check_visible_help(kconf)
    ensure_required(kconf)

    bare_config_mk = render_config_mk(kconf, profile, "PENDING")
    hash8 = config_hash(bare_config_mk)
    config_mk = render_config_mk(kconf, profile, hash8)
    header = render_header(kconf, profile, hash8)
    check_no_fixed_conflict(header)
    kc_version = ".".join(str(x) for x in KC.VERSION)

    import tempfile
    with tempfile.TemporaryDirectory() as td:
        dot = Path(td) / ".config"
        kconf.write_config(
            str(dot), save_old=False,
            header=(f"# Generated by tools/build/kconfig-gen.py from "
                    f"configs/{profile}.defconfig; edit the defconfig or use "
                    f"`./make.rtos menuconfig`.\n"))
        dotconfig_text = dot.read_text()

    return {
        out / "generated" / "config.mk": config_mk,
        out / "generated" / "config.h": header,
        out / "generated" / "manifest.json": render_manifest(
            profile, defconfig, config_mk, header, kconf, kc_version),
        out / ".config": dotconfig_text,
    }


def generate(profile: str, defconfig: Path, out: Path, check: bool) -> int:
    files = build_files(profile, out, defconfig)
    if check:
        diffs = []
        for path, text in files.items():
            if not path.exists():
                diffs.append(f"missing {path}")
                continue
            old = path.read_text()
            if old != text:
                diffs.append("\n".join(difflib.unified_diff(
                    old.splitlines(), text.splitlines(),
                    fromfile=str(path), tofile=str(path) + " (generated)",
                    lineterm="")))
        if diffs:
            print("\n".join(diffs))
            return 1
        return 0
    for path, text in files.items():
        write_if_changed(path, text)
    return 0


def validate_tree() -> None:
    """Parse the tree and every defconfig, without writing anything."""
    kconf = load_kconf()
    check_visible_help(kconf)
    profiles = sorted(p.stem for p in CONFIGS.glob("*.defconfig"))
    if not profiles:
        raise GenError(f"no defconfigs under {CONFIGS}")
    for profile in profiles:
        load_defconfig(kconf, CONFIGS / f"{profile}.defconfig")
        ensure_required(kconf)
        header = render_header(kconf, profile,
                               config_hash(render_config_mk(kconf, profile, "PENDING")))
        check_no_fixed_conflict(header)
    print(f"kconfig: {len(profiles)} defconfigs parse, render deterministically, "
          f"and do not collide with the pinned stack config")


def main() -> int:
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--profile", help="defconfig name (without .defconfig)")
    ap.add_argument("--defconfig", help="explicit defconfig path")
    ap.add_argument("--from-config", help="load a saved .config instead of a defconfig")
    ap.add_argument("--out", help="output directory (default build/config/<profile>)")
    ap.add_argument("--savedefconfig", help="write a minimal defconfig from --from-config")
    ap.add_argument("--check", action="store_true", help="compare against on-disk output")
    ap.add_argument("--check-all", action="store_true",
                    help="check every defconfig and the tree itself")
    ap.add_argument("--validate", action="store_true",
                    help="parse tree + defconfigs, write nothing")
    args = ap.parse_args()

    try:
        if args.validate:
            validate_tree()
            return 0
        if args.check_all:
            bad = 0
            for defconfig in sorted(CONFIGS.glob("*.defconfig")):
                profile = defconfig.stem
                rc = generate(profile, defconfig, DEFAULT_OUT / profile, check=True)
                print(f"kconfig-gen: check {profile}: {'ok' if rc == 0 else 'DIFF'}")
                bad += rc
            if bad:
                print(f"kconfig-gen: {bad} profile(s) out of date", file=sys.stderr)
                return 1
            return 0

        config = Path(args.from_config) if args.from_config else None
        defconfig = Path(args.defconfig) if args.defconfig else None
        profile = args.profile
        if profile is None and defconfig is not None:
            profile = defconfig.stem
        if profile is None:
            ap.error("pass --profile or --defconfig")
        if config is not None:
            if not config.is_file():
                raise GenError(f"missing config: {config}")
            defconfig = defconfig or (CONFIGS / f"{profile}.defconfig")
            if args.savedefconfig:
                kconf = load_kconf()
                kconf.load_config(str(config))
                check_visible_help(kconf)
                ensure_required(kconf)
                kconf.write_min_config(args.savedefconfig)
                print(f"kconfig-gen: saved {args.savedefconfig}")
                return 0
            if not defconfig.is_file():
                raise GenError(f"missing defconfig for profile {profile}: {defconfig}")
            # A menuconfig-saved .config wins over the defconfig, but the
            # defconfig path is still recorded as the profile's source.
            out = Path(args.out) if args.out else DEFAULT_OUT / profile
            kconf = load_kconf()
            kconf.load_config(str(config))
            if kconf.missing_syms:
                raise GenError(f"{config}: undefined symbols: "
                               + ", ".join(n for n, _ in kconf.missing_syms))
            check_visible_help(kconf)
            ensure_required(kconf)
            bare = render_config_mk(kconf, profile, "PENDING")
            hash8 = config_hash(bare)
            config_mk = render_config_mk(kconf, profile, hash8)
            header = render_header(kconf, profile, hash8)
            check_no_fixed_conflict(header)
            write_if_changed(out / "generated" / "config.mk", config_mk)
            write_if_changed(out / "generated" / "config.h", header)
            write_if_changed(out / "generated" / "manifest.json",
                             render_manifest(profile, defconfig, config_mk, header,
                                             kconf, ".".join(str(x) for x in KC.VERSION)))
            return 0

        if defconfig is None:
            defconfig = CONFIGS / f"{profile}.defconfig"
        out = Path(args.out) if args.out else DEFAULT_OUT / profile
        return generate(profile, defconfig, out, args.check)
    except GenError as exc:
        print(f"kconfig-gen: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
