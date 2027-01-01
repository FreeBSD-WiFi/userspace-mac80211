#!/usr/local/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
#
# Stage an immutable Wi-Fi station release directory.  The running deployment
# and the previous release are never overwritten.

import argparse
import hashlib
import json
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path


def copy_file(src, dst, mode=0o755):
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    os.chmod(dst, mode)


def hash_tree(directory):
    lines = []
    for path in sorted(directory.rglob("*")):
        if not path.is_file():
            continue
        relative = path.relative_to(directory).as_posix()
        if relative == "MANIFEST.sha256":
            continue
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        lines.append("%s  %s" % (digest, relative))
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description="stage a Wi-Fi station release")
    parser.add_argument("--root", default="/root/userspace_wifi")
    parser.add_argument("--id", required=True)
    parser.add_argument("--wifi-host", required=True)
    parser.add_argument("--wpa-supplicant", required=True)
    parser.add_argument("--wpa-cli", required=True)
    parser.add_argument("--config", required=True)
    parser.add_argument("--firmware", required=True)
    parser.add_argument("--driver-dir", default="")
    parser.add_argument("--source", default="")
    args = parser.parse_args()

    releases = Path(args.root) / "releases"
    releases.mkdir(parents=True, exist_ok=True)
    target = releases / args.id
    if target.exists():
        print("release already exists: %s" % target, file=sys.stderr)
        return 1
    tmp = Path(tempfile.mkdtemp(prefix="." + args.id + ".", dir=str(releases)))
    try:
        copy_file(Path(args.wifi_host), tmp / "bin" / "wifi-host")
        copy_file(Path(args.wpa_supplicant), tmp / "bin" / "wpa_supplicant")
        copy_file(Path(args.wpa_cli), tmp / "bin" / "wpa_cli")
        copy_file(Path(args.config), tmp / "etc" / "wpa_supplicant.conf", 0o600)
        fw_dst = tmp / "firmware" / "rtw88"
        shutil.copytree(args.firmware, fw_dst)
        for path in fw_dst.rglob("*"):
            if path.is_file():
                os.chmod(path, 0o644)
        driver_dir = None
        if args.driver_dir:
            driver_src = Path(args.driver_dir)
            driver_dir = "bin/drivers"
            (tmp / driver_dir).mkdir(parents=True, exist_ok=True)
            if driver_src.is_dir():
                for path in driver_src.iterdir():
                    if path.is_file() and path.suffix == ".so":
                        copy_file(path, tmp / driver_dir / path.name)
            else:
                copy_file(driver_src, tmp / driver_dir / driver_src.name)
        meta = {
            "id": args.id,
            "created": time.strftime("%Y-%m-%dT%H:%M:%S%z", time.localtime()),
            "source": args.source,
            "fw_dir": "firmware/rtw88",
            "wpa_conf": "etc/wpa_supplicant.conf",
            "driver_dir": driver_dir,
        }
        with open(tmp / "release.json", "w", encoding="utf-8") as f:
            json.dump(meta, f, indent=2, sort_keys=True)
            f.write("\n")
        (tmp / "MANIFEST.sha256").write_text(hash_tree(tmp), encoding="utf-8")
        os.chmod(tmp, 0o755)
        for path in tmp.rglob("*"):
            if path.is_dir():
                os.chmod(path, 0o755)
        os.chmod(tmp / "etc" / "wpa_supplicant.conf", 0o600)
        os.rename(tmp, target)
        print(target)
    except Exception:
        shutil.rmtree(tmp, ignore_errors=True)
        raise
    return 0


if __name__ == "__main__":
    sys.exit(main())
