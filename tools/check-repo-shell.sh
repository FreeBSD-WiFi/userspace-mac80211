#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Repository-shell gate: the files a public reader and a release need must
# exist, be non-empty and carry the metadata the rest of the tree promises.
# This is deliberately cheap (no compiler, firmware or libusb): it runs in the
# public CI and in `make check-static`.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

for f in LICENSE LICENSES.md VERSION CHANGELOG.md README.md README_zh.md \
	SECURITY.md CONTRIBUTING.md .editorconfig .gitmodules Makefile Kconfig \
	configs/host-sta.defconfig configs/host-ap.defconfig \
	host/Makefile host/README.md \
	ports/posix/lkpi_os.c ports/posix/include/lkpi_os.h \
	docs/ARCHITECTURE.md docs/BUILD.md docs/CONFIGURATION.md \
	docs/DESIGN-RULES.md docs/FREEBSD-PORT.md \
	docs/LICENSE-BOUNDARY.md docs/PATCH-POLICY.md docs/PINS.md \
	docs/PUBLIC-LANGUAGE.md docs/TESTING.md \
	.github/workflows/ci.yml tools/ci.sh tools/check-static.sh; do
	[ -s "$ROOT/$f" ] || bad "missing or empty: $f"
done

if [ -s "$ROOT/LICENSE" ]; then
	grep -q 'BSD 3-Clause License' "$ROOT/LICENSE" || bad "LICENSE is not the BSD-3-Clause text"
fi
if [ -s "$ROOT/VERSION" ]; then
	grep -qE '^[0-9]+\.[0-9]+\.[0-9]+$' "$ROOT/VERSION" || bad "VERSION is not x.y.z"
fi
for f in tools/check-static.sh tools/check-license.sh tools/check-doc-links.py \
	tools/check-wpa-supplicant.sh tools/check-hostapd.sh tools/ci.sh \
	tools/install-hooks.sh tools/check-commit-msg.sh tools/fetch-firmware.sh \
	tools/setup-dev.sh; do
	[ -x "$ROOT/$f" ] || bad "not executable: $f"
done

# The public README must not link into the private workspace.
if grep -nE '\]\(\.\./\.\./' "$ROOT/README.md" "$ROOT/README_zh.md" 2>/dev/null; then
	bad "README links outside the repository"
fi

[ "$fail" = 0 ] && note "check-repo-shell: PASS"
exit "$fail"
