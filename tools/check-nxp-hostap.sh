#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Gate for the vendored NXP wpa_supplicant-rtos tree:
#
#   1. VENDOR names the upstream repository, branch, commit and licence;
#   2. the tracked payload is exactly `patches/MANIFEST.sha256` plus the
#      recorded patch series: a temporary copy is reverse-patched in reverse
#      order and every file must then match the upstream manifest byte for
#      byte (this checks the tree and the series together, in one direction);
#   3. the upstream `port/` directory (NXP SDK/mbedtls accelerators) is not
#      imported;
#   4. no imported file declares a GPL SPDX and the one dual-licensed upstream
#      file (`src/utils/radiotap.c`, GPL-2.0/ISC) is not in any build source
#      list;
#   5. the payload count matches the manifest.
#
# The gate is cheap (a 21 MB temporary copy and a few thousand sha256 calls)
# and needs no external tree, so it runs in `make check`, `check-static` and
# `tools/ci.sh full`.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
TREE="$ROOT/third-party/wpa_supplicant-rtos"
fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

tmp=""
cleanup() { [ -z "$tmp" ] || rm -rf "$tmp"; }
trap cleanup EXIT

[ -d "$TREE" ] || { bad "missing vendored tree: third-party/wpa_supplicant-rtos"; exit 1; }
[ -s "$TREE/VENDOR" ] || bad "missing VENDOR"
[ -s "$TREE/patches/MANIFEST.sha256" ] || bad "missing patches/MANIFEST.sha256"
[ -d "$TREE/patches" ] || bad "missing patches/"
[ "$fail" = 0 ] || exit 1

# --- 1. provenance ---------------------------------------------------------
commit="$(sed -n 's/^commit:[[:space:]]*//p' "$TREE/VENDOR" | head -n1)"
[ -n "$commit" ] || bad "VENDOR has no commit line"
printf '%s' "$commit" | grep -qE '^[0-9a-f]{40}$' || bad "VENDOR commit is not a full sha1: $commit"
grep -q '^license:.*BSD-3' "$TREE/VENDOR" || bad "VENDOR does not state the BSD-3 licence"
grep -q 'nxp-mcuxpresso/wpa_supplicant-rtos' "$TREE/VENDOR" || bad "VENDOR does not name the upstream repository"
[ "$fail" = 0 ] || exit 1

# --- 2. no port/ -----------------------------------------------------------
if [ -e "$TREE/port" ]; then
	bad "the NXP SDK/mbedtls port/ directory must not be imported"
else
	note "ok: no NXP port/ directory"
fi

# --- 3. payload is manifest + series --------------------------------------
tmp="$(mktemp -d "${TMPDIR:-/tmp}/nxp-hostap-check.XXXXXX")"
cp -a "$TREE/." "$tmp/tree"
rm -rf "$tmp/tree/.git"

# reverse order: 0008 ... 0001
patches="$(ls "$TREE/patches"/[0-9][0-9][0-9][0-9]-*.patch 2>/dev/null | LC_ALL=C sort -r || true)"
[ -n "$patches" ] || { bad "no patch series under patches/"; exit 1; }
for p in $patches; do
	if ! ( cd "$tmp/tree" && patch -p1 -R -s --no-backup-if-mismatch < "$p" ); then
		bad "cannot reverse-apply $(basename "$p")"
		exit 1
	fi
done
note "ok: reverse-applied $(printf '%s\n' "$patches" | wc -l) patches"

if ! ( cd "$tmp/tree" && sha256sum --check --strict --quiet patches/MANIFEST.sha256 ); then
	bad "reverse-patched tree differs from patches/MANIFEST.sha256"
else
	note "ok: tree is upstream bytes plus the recorded patch series"
fi

want="$(wc -l < "$TREE/patches/MANIFEST.sha256")"
got="$(find "$tmp/tree" -type f ! -path '*/patches/*' ! -name VENDOR ! -name README-port.md \
	| wc -l)"
[ "$want" = "$got" ] || bad "payload count $got != manifest $want"
[ "$fail" = 0 ] || exit 1

# --- 4. licence boundary ---------------------------------------------------
if grep -rIlE 'SPDX-License-Identifier:[[:space:]]*GPL' "$TREE" \
	--include='*.c' --include='*.h' --include='*.S' >/tmp/nxp-gpl.$$ 2>/dev/null; then
	bad "imported file declares a GPL SPDX:"
	cat /tmp/nxp-gpl.$$ >&2
else
	note "ok: no imported file declares a GPL SPDX"
fi
rm -f /tmp/nxp-gpl.$$

# The one dual-licensed upstream file is kept for upstream fidelity but must
# never enter a build: it is GPL-2.0 OR ISC, and this image does not need the
# radiotap parser.
if grep -rn 'wpa_supplicant-rtos/[^[:space:]]*radiotap\.c' "$ROOT/Makefile" "$ROOT/manifests" 2>/dev/null | grep -v '^Binary'; then
	bad "the dual-licensed src/utils/radiotap.c is referenced by a build source list"
else
	note "ok: dual-licensed src/utils/radiotap.c is not built"
fi

[ "$fail" = 0 ] && note "check-nxp-hostap: PASS (commit $commit)"
exit "$fail"
