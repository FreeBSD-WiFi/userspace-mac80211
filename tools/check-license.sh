#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# License boundary gate (ADR-0003, docs/GPL-SOURCES.md §4/§6):
#   1. external/ is never tracked by the stack repo;
#   2. the BSD compile domain (linuxkpi/) names no GPL stack header -- the
#      Makefile also proves it by compiling that domain without
#      external/linux/include on the include path;
#   3. the BSP source tree contains no wifi-stack-rtos source/header include.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
BSP="$(cd "$ROOT/.." && pwd)"
fail=0

note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

# 1) GPL source tree is fetched, never committed.
tracked="$(git -C "$ROOT" ls-files external)"
if [ -n "$tracked" ]; then
	bad "external/ is tracked by git:"
	printf '%s\n' "$tracked" >&2
else
	note "ok: git ls-files external is empty"
fi

# 2) BSD domain does not name the GPL 802.11 headers.
gpl_headers='net/cfg80211\.h|net/mac80211\.h|net/regulatory\.h|linux/ieee80211\.h|linux/nl80211\.h'
if grep -rnE "^[[:space:]]*#[[:space:]]*include[[:space:]]*<(net/(cfg80211|mac80211|regulatory)\.h|linux/(ieee80211|nl80211)\.h)>" \
	"$ROOT/linuxkpi" >/tmp/wifi-gpl-hits.$$ 2>/dev/null; then
	bad "BSD domain includes a GPL 802.11 header:"
	cat /tmp/wifi-gpl-hits.$$ >&2
else
	note "ok: linuxkpi/ has no GPL 802.11 header include"
fi
rm -f /tmp/wifi-gpl-hits.$$

# The removed substitute faces must not come back by another name.
for f in net/cfg80211.h net/mac80211.h net/regulatory.h linux/ieee80211.h linux/nl80211.h; do
	if [ -e "$ROOT/linuxkpi/include/$f" ]; then
		bad "substitute face still present: linuxkpi/include/$f"
	fi
done

# 3) BSP must not reach into the stack's sources.
if grep -rn --exclude-dir=wifi-stack-rtos --include='*.c' --include='*.h' --include='*.S' --include='*.mk' \
	'wifi-stack-rtos/' "$BSP" 2>/dev/null \
	| grep -v '/wifi-stack-rtos/' | grep -v '^Binary' >/tmp/wifi-bsp-hits.$$; then
	bad "BSP references wifi-stack-rtos sources:"
	cat /tmp/wifi-bsp-hits.$$ >&2
else
	note "ok: BSP has no wifi-stack-rtos include"
fi
rm -f /tmp/wifi-bsp-hits.$$

# 4) The import records its provenance and divergences.
for f in PROVENANCE.md DIVERGENCES.md; do
	[ -s "$ROOT/linuxkpi/$f" ] || bad "missing linuxkpi/$f"
done

[ "$fail" = 0 ] && note "license gate: PASS"
exit "$fail"
