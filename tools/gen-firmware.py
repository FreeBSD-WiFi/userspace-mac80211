#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Generate a C array for a firmware blob (the image has no filesystem)."""
import pathlib
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: gen-firmware.py <blob> <out.c>")

src = pathlib.Path(sys.argv[1])
out = pathlib.Path(sys.argv[2])
data = src.read_bytes()
if not data:
    raise SystemExit(f"empty firmware: {src}")

# The C symbol is the blob's basename: rtw8822b_fw.bin -> rtw8822b_fw_data,
# rtw8821c_fw.bin -> rtw8821c_fw_data.  Keep the existing 8822B output byte for
# byte identical.
name = src.stem
lines = [
    "/* Generated from %s; do not edit. */" % src.name,
    "#include <stddef.h>",
    "#include <stdint.h>",
    "",
    "const unsigned char %s_data[] = {" % name,
]
for i in range(0, len(data), 12):
    chunk = data[i:i + 12]
    lines.append("\t" + ", ".join("0x%02x" % b for b in chunk) + ",")
lines += [
    "};",
    "const size_t %s_size = sizeof(%s_data);" % (name, name),
    "",
]
out.parent.mkdir(parents=True, exist_ok=True)
out.write_text("\n".join(lines))
