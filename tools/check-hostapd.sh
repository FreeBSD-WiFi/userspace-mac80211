#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Gate for the host-only vendored upstream hostapd 2.12 tree:
#
#   1. VENDOR names the upstream 2.12 tarball, the FreeBSD ports
#      net/hostapd 2.12_3 source and its five port patches;
#   2. the tracked payload is exactly patches/MANIFEST.sha256 plus the
#      recorded local patch series: a temporary copy is reverse-patched in
#      reverse order and every file must then match the manifest byte for byte;
#   3. the upstream dual-licensed src/utils/radiotap.c is retained for
#      upstream fidelity but is not in any build source list;
#   4. the payload count matches the manifest.
#
# The gate is cheap and needs no external tree, so it runs in `make check`,
# `make check-static` and `tools/ci.sh full`.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
TREE="$ROOT/third-party/hostapd"
fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

tmp=""
cleanup() { [ -z "$tmp" ] || rm -rf "$tmp"; }
trap cleanup EXIT

[ -d "$TREE" ] || { bad "missing vendored tree: third-party/hostapd"; exit 1; }
[ -s "$TREE/VENDOR" ] || bad "missing VENDOR"
[ -s "$TREE/patches/MANIFEST.sha256" ] || bad "missing patches/MANIFEST.sha256"
[ -s "$TREE/patches/PORT.sha256" ] || bad "missing patches/PORT.sha256"
[ -d "$TREE/patches" ] || bad "missing patches/"
[ "$fail" = 0 ] || exit 1

# --- 1. provenance ---------------------------------------------------------
grep -q '^version: 2\.12$' "$TREE/VENDOR" ||
	bad "VENDOR does not record version 2.12"
grep -q '^port: FreeBSD ports net/hostapd 2\.12_3$' "$TREE/VENDOR" ||
	bad "VENDOR does not record FreeBSD ports net/hostapd 2.12_3"
grep -q '^distfile-sha256: f43502561c28ba47ab77e18e1a973d07361c68cc8b14178e619bd5796b70eabd$' \
	"$TREE/VENDOR" ||
	bad "VENDOR distfile hash does not match the port distinfo"
grep -q '^distfile-size: 3037984$' "$TREE/VENDOR" ||
	bad "VENDOR distfile size does not match the port distinfo"
grep -q '^license:.*BSD-3' "$TREE/VENDOR" ||
	bad "VENDOR does not state the BSD-3 licence"
[ "$(grep -c '^[0-9a-f]\{64\}  patch-' "$TREE/patches/PORT.sha256")" = 5 ] ||
	bad "patches/PORT.sha256 does not list the five port patch files"
[ "$fail" = 0 ] || exit 1

# --- 2. payload is manifest + series --------------------------------------
tmp="$(mktemp -d "${TMPDIR:-/tmp}/hostapd-check.XXXXXX")"
cp -a "$TREE/." "$tmp/tree"
rm -rf "$tmp/tree/.git"

patches="$(ls "$TREE/patches"/[0-9][0-9][0-9][0-9]-*.patch 2>/dev/null | LC_ALL=C sort -r || true)"
[ -n "$patches" ] || { bad "no patch series under patches/"; exit 1; }
for p in $patches; do
	if ! ( cd "$tmp/tree" && patch -p1 -R -s -V none < "$p" ); then
		bad "cannot reverse-apply $(basename "$p")"
		exit 1
	fi
done
note "ok: reverse-applied $(printf '%s\n' "$patches" | wc -l | tr -d ' ') patches"

if ! ( cd "$tmp/tree" && sha256sum --check --strict --quiet patches/MANIFEST.sha256 ); then
	bad "reverse-patched tree differs from patches/MANIFEST.sha256"
else
	note "ok: tree is the port-patched bytes plus the recorded local series"
fi

want="$(wc -l < "$TREE/patches/MANIFEST.sha256" | tr -d ' ')"
got="$(find "$tmp/tree" -type f ! -path '*/patches/*' ! -name VENDOR | wc -l | tr -d ' ')"
[ "$want" = "$got" ] || bad "payload count $got != manifest $want"
[ "$fail" = 0 ] || exit 1

# --- 3. the one dual-licensed file is never built --------------------------
if grep -rInE '(hostapd|wpa_supplicant)/[^[:space:]]*radiotap\.c' \
	"$ROOT/Makefile" "$ROOT/host/Makefile" "$ROOT/manifests" 2>/dev/null |
	grep -v 'MANIFEST.sha256' >/tmp/hostapd-radiotap.$$; then
	bad "the dual GPL-2.0/ISC radiotap parser is in a build source list:"
	cat /tmp/hostapd-radiotap.$$ >&2
else
	note "ok: radiotap parser is not in any build source list"
fi
rm -f /tmp/hostapd-radiotap.$$

if grep -rIlE 'SPDX-License-Identifier:[[:space:]]*GPL' "$TREE" \
	--include='*.c' --include='*.h' >/tmp/hostapd-gpl.$$ 2>/dev/null; then
	bad "imported file declares a GPL SPDX:"
	cat /tmp/hostapd-gpl.$$ >&2
else
	note "ok: no imported file declares a GPL SPDX"
fi
rm -f /tmp/hostapd-gpl.$$

[ "$fail" = 0 ] && note "hostapd gate: PASS"
exit "$fail"
