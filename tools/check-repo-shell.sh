#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Repository-shell gate: the files a public reader and a release need must
# exist, be non-empty and carry the metadata the rest of the tree promises.
# This is deliberately cheap (no toolchain, no external trees): it runs in the
# public CI and in `make check-static`.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

for f in LICENSE LICENSES.md VERSION CHANGELOG.md README.md README_zh.md \
	SECURITY.md CONTRIBUTING.md .editorconfig make.rtos Makefile Kconfig \
	configs/profiles.tsv configs/LEVERS.tsv \
	docs/ARCHITECTURE.md docs/BUILD.md docs/CONFIGURATION.md \
	docs/PROFILE-MAP.md docs/PATCH-POLICY.md docs/TESTING.md \
	docs/PUBLIC-LANGUAGE.md docs/LICENSE-BOUNDARY.md docs/DESIGN-RULES.md \
	docs/HISTORY.md docs/PINS.md docs/CONSOLE-EVIDENCE.md docs/ARCHIVE-ARMS.md \
	.github/workflows/ci.yml tools/ci.sh; do
	[ -s "$ROOT/$f" ] || bad "missing or empty: $f"
done

if [ -s "$ROOT/LICENSE" ]; then
	grep -q 'BSD 3-Clause License' "$ROOT/LICENSE" || bad "LICENSE is not the BSD-3-Clause text"
fi
if [ -s "$ROOT/VERSION" ]; then
	grep -qE '^[0-9]+\.[0-9]+\.[0-9]+$' "$ROOT/VERSION" || bad "VERSION is not x.y.z"
fi
for f in make.rtos tools/build-image.sh tools/check-image.sh tools/check-no-d.sh \
	tools/check-license.sh tools/ci.sh tools/install-hooks.sh tools/check-commit-msg.sh; do
	[ -x "$ROOT/$f" ] || bad "not executable: $f"
done

# A public README must not link into the private workspace.
if grep -nE '\]\(\.\./\.\./' "$ROOT/README.md" "$ROOT/README_zh.md" 2>/dev/null; then
	bad "README links outside the repository"
fi

# The generated profile map must be current.
"$ROOT/tools/build/profile-map.py" --check >/dev/null 2>&1 || \
	bad "docs/PROFILE-MAP.md is stale (run ./make.rtos profile-map)"

[ "$fail" = 0 ] && note "check-repo-shell: PASS"
exit "$fail"
