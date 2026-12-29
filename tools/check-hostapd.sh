#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Gate for the host hostapd vendor repository:
#
#   1. third-party/hostapd is its own git repository and the parent index
#      records the commit it is checked out at;
#   2. VENDOR names upstream hostap 2.12 at hostap_2_12 and the FreeBSD
#      ports net/hostapd 2.12_3 source;
#   3. the complete upstream history is present: the hostap_2_12 commit and
#      the oldest hostap commit are ancestors of HEAD and the repository is
#      not shallow;
#   4. the branch is the hostapd subtree only, plus VENDOR, and the working
#      tree is clean;
#   5. the lkpi driver registration and the hardware-feature path are present,
#      and the upstream dual-licensed src/utils/radiotap.c is not in any
#      build source list.
#
# The gate needs no external tree, so it runs in `make check`,
# `make check-static` and `tools/ci.sh full`.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
REL="third-party/hostapd"
TREE="$ROOT/$REL"
UPSTREAM_COMMIT=831364bf02710ad09c2f27d3efa92abeeb5634c0
OLDEST_COMMIT=6fc6879bd55a394f807cbbe927df736c190cb8ab
fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

[ -e "$TREE/.git" ] || {
	bad "missing independent git repository: $REL"
	exit 1
}
if ! git -C "$TREE" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
	bad "$REL is not a git work tree"
	exit 1
fi
top="$(git -C "$TREE" rev-parse --show-toplevel)"
[ "$top" = "$(cd "$TREE" && pwd -P)" ] || {
	bad "$REL is not the root of its own repository"
	exit 1
}

# --- 1. the parent records this repository at its current commit ----------
entry="$(git -C "$ROOT" ls-files -s -- "$REL")"
mode="$(printf '%s\n' "$entry" | awk '{print $1}')"
pin="$(printf '%s\n' "$entry" | awk '$1 == "160000" {print $2; exit}')"
[ "$mode" = "160000" ] || bad "the parent does not record $REL as a submodule"
head="$(git -C "$TREE" rev-parse HEAD)"
[ -n "$pin" ] && [ "$pin" = "$head" ] ||
	bad "submodule HEAD $head is not the parent commit ${pin:-missing}"

# --- 2. provenance ---------------------------------------------------------
[ -s "$TREE/VENDOR" ] || bad "missing VENDOR"
grep -q '^version: 2\.12$' "$TREE/VENDOR" ||
	bad "VENDOR does not record version 2.12"
grep -q '^upstream-tag: hostap_2_12$' "$TREE/VENDOR" ||
	bad "VENDOR does not record the hostap_2_12 tag"
grep -q "^upstream-commit: $UPSTREAM_COMMIT\$" "$TREE/VENDOR" ||
	bad "VENDOR does not record the upstream commit"
grep -q '^port: FreeBSD ports net/hostapd 2\.12_3$' "$TREE/VENDOR" ||
	bad "VENDOR does not record FreeBSD ports net/hostapd 2.12_3"
grep -q '^port-patch-count: 5$' "$TREE/VENDOR" ||
	bad "VENDOR does not record the five port patches"
grep -q '^license:.*BSD-3' "$TREE/VENDOR" ||
	bad "VENDOR does not state the BSD-3 licence"

# --- 3. complete upstream history -----------------------------------------
[ "$(git -C "$TREE" rev-parse --is-shallow-repository)" = "false" ] ||
	bad "vendor repository is shallow"
[ "$(git -C "$TREE" rev-parse 'hostap_2_12^{commit}' 2>/dev/null || true)" = \
	"$UPSTREAM_COMMIT" ] ||
	bad "hostap_2_12 does not point at $UPSTREAM_COMMIT"
git -C "$TREE" cat-file -e "$UPSTREAM_COMMIT^{commit}" 2>/dev/null ||
	bad "upstream commit $UPSTREAM_COMMIT is missing"
git -C "$TREE" merge-base --is-ancestor "$UPSTREAM_COMMIT" HEAD ||
	bad "HEAD does not descend from hostap_2_12"
git -C "$TREE" cat-file -e "$OLDEST_COMMIT^{commit}" 2>/dev/null ||
	bad "oldest hostap commit $OLDEST_COMMIT is missing"
git -C "$TREE" merge-base --is-ancestor "$OLDEST_COMMIT" HEAD ||
	bad "HEAD does not descend from the oldest hostap commit"

# --- 4. component-only tree and clean checkout ----------------------------
top_paths="$(git -C "$TREE" ls-tree --name-only HEAD | LC_ALL=C sort | tr '\n' ' ')"
[ "$top_paths" = "COPYING README VENDOR hostapd src " ] ||
	bad "unexpected top-level tree: $top_paths"
[ -z "$(git -C "$TREE" status --porcelain)" ] ||
	bad "vendor working tree is not clean"

# --- 5. local adaptation and licence checks -------------------------------
grep -q 'CONFIG_DRIVER_LKPI' "$TREE/src/drivers/drivers.c" ||
	bad "CONFIG_DRIVER_LKPI is not registered in src/drivers/drivers.c"
grep -q 'wpa_driver_lkpi_ops' "$TREE/src/drivers/drivers.c" ||
	bad "wpa_driver_lkpi_ops is not registered in src/drivers/drivers.c"
grep -q 'defined(__FreeBSD__) && defined(CONFIG_DRIVER_BSD)' \
	"$TREE/src/ap/hostapd.c" ||
	bad "the FreeBSD hardware-feature guard is not narrowed to the BSD driver"
note "ok: driver-row registration and hardware-feature adaptation are present"

if grep -rInE '(hostapd|wpa_supplicant)/[^[:space:]]*radiotap\.c' \
	"$ROOT/Makefile" "$ROOT/host/Makefile" "$ROOT/manifests" 2>/dev/null \
	>/dev/null; then
	bad "the dual GPL-2.0/ISC radiotap parser is in a build source list"
else
	note "ok: radiotap parser is not in any build source list"
fi

if grep -rIlE 'SPDX-License-Identifier:[[:space:]]*GPL' \
	"$TREE/src" "$TREE/hostapd" \
	--include='*.c' --include='*.h' >/tmp/hostapd-gpl.$$ 2>/dev/null; then
	bad "imported file declares a GPL SPDX:"
	cat /tmp/hostapd-gpl.$$ >&2
else
	note "ok: no imported file declares a GPL SPDX"
fi
rm -f /tmp/hostapd-gpl.$$

[ "$fail" = 0 ] && note "hostapd gate: PASS"
exit "$fail"
