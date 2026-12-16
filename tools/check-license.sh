#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# License boundary gate (ADR-0003 / ADR-0005 / ADR-0013 / ADR-0014):
#   1. external/ is never tracked by the stack repo;
#   2. tracked GPL is confined to linuxkpi-gpl/ (the 18 used-surface headers)
#      and linux-wireless/ (the imported cfg80211/mac80211/rtw88 tree);
#      every other tracked file carries no GPL SPDX or GPL source path;
#   3. the in-tree BSD LinuxKPI tree (linuxkpi/) has no GPL file;
#   4. both GPL trees carry their headers/sources and the GPL text;
#   5. the BSP source tree does not reach into wifi-stack-rtos/.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
BSP="$(cd "$ROOT/.." && pwd)"
fail=0

note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

# 1) external/ (fetched firmware only) is never committed.
tracked="$(git -C "$ROOT" ls-files external)"
if [ -n "$tracked" ]; then
	bad "external/ is tracked by git:"
	printf '%s\n' "$tracked" >&2
else
	note "ok: git ls-files external is empty"
fi

# 2a) Tracked GPL is confined to the two maintained GPL directories.
if git -C "$ROOT" grep -lIE 'SPDX-License-Identifier:[[:space:]]*GPL' -- . \
	> /tmp/wifi-gpl-tracked.$$ 2>/dev/null; then
	grep -Ev '^(linuxkpi-gpl|linux-wireless)/' /tmp/wifi-gpl-tracked.$$ \
		> /tmp/wifi-gpl-tracked-outside.$$ || true
	if [ -s /tmp/wifi-gpl-tracked-outside.$$ ]; then
		bad "tracked file outside linuxkpi-gpl/ and linux-wireless/ carries a GPL SPDX:"
		cat /tmp/wifi-gpl-tracked-outside.$$ >&2
	else
		note "ok: tracked GPL is confined to linuxkpi-gpl/ and linux-wireless/"
	fi
	rm -f /tmp/wifi-gpl-tracked-outside.$$
else
	note "ok: no tracked file carries a GPL SPDX"
fi
rm -f /tmp/wifi-gpl-tracked.$$

# 2b) No tracked GPL source/header path outside the in-tree GPL tree, even
#     without an SPDX line.
if git -C "$ROOT" ls-files |
	grep -E '(^|/)(net/(mac80211|wireless)|drivers/net/wireless/realtek/rtw88|stack/(mac80211|wireless))(/|$)' |
	grep -Ev '^(linux-wireless|linuxkpi-gpl)/' \
	> /tmp/wifi-gpl-paths.$$ 2>/dev/null; then
	bad "tracked GPL source path:"
	cat /tmp/wifi-gpl-paths.$$ >&2
else
	note "ok: no tracked GPL source path"
fi
rm -f /tmp/wifi-gpl-paths.$$

# 3) The BSD KPI layer is in-tree and contains no GPL; the imported wireless
#    tree carries its own GPL text.
[ -d "$ROOT/linuxkpi" ] || bad "in-tree linuxkpi/ is missing"
[ -d "$ROOT/linuxkpi-gpl" ] || bad "in-tree linuxkpi-gpl/ is missing"
[ -d "$ROOT/linux-wireless" ] || bad "in-tree linux-wireless/ is missing"
if grep -rlE 'SPDX-License-Identifier:[[:space:]]*GPL' "$ROOT/linuxkpi" \
	> /tmp/wifi-gpl-linuxkpi.$$ 2>/dev/null; then
	bad "in-tree linuxkpi/ contains GPL:"
	cat /tmp/wifi-gpl-linuxkpi.$$ >&2
else
	note "ok: in-tree linuxkpi/ has no GPL file"
fi
rm -f /tmp/wifi-gpl-linuxkpi.$$
gpl_headers="$(git -C "$ROOT" ls-files 'linuxkpi-gpl/include/**/*.h' | wc -l | tr -d ' ')"
[ "$gpl_headers" = 18 ] || bad "linuxkpi-gpl/include must carry the 18 used-surface headers (found $gpl_headers)"
[ -s "$ROOT/linuxkpi-gpl/COPYING" ] || bad "linuxkpi-gpl/COPYING is missing"
grep -q 'GNU GENERAL PUBLIC LICENSE' "$ROOT/linuxkpi-gpl/COPYING" ||
	bad "linuxkpi-gpl/COPYING is not the GPL text"
note "ok: linuxkpi-gpl/ has $gpl_headers GPL used-surface headers and COPYING"
for dir in net/wireless net/mac80211 drivers/net/wireless/realtek/rtw88; do
	[ -d "$ROOT/linux-wireless/$dir" ] ||
		bad "linux-wireless/$dir is missing"
done
[ -s "$ROOT/linux-wireless/COPYING" ] || bad "linux-wireless/COPYING is missing"
grep -q 'GNU GENERAL PUBLIC LICENSE' "$ROOT/linux-wireless/COPYING" ||
	bad "linux-wireless/COPYING is not the GPL text"
wl_headers="$(git -C "$ROOT" ls-files 'linux-wireless/include/**/*.[hH]' | wc -l | tr -d ' ')"
[ "$wl_headers" = 76 ] ||
	bad "linux-wireless/include must carry the 76 imported headers (found $wl_headers)"
note "ok: linux-wireless/ has $wl_headers headers and COPYING"

# 5) BSP must not reach into the stack's sources.
if grep -rn --exclude-dir=wifi-stack-rtos --include='*.c' --include='*.h' --include='*.S' --include='*.mk' \
	'wifi-stack-rtos/' "$BSP" 2>/dev/null |
	grep -v '/wifi-stack-rtos/' | grep -v '^Binary' > /tmp/wifi-bsp-hits.$$; then
	bad "BSP references wifi-stack-rtos sources:"
	cat /tmp/wifi-bsp-hits.$$ >&2
else
	note "ok: BSP has no wifi-stack-rtos include"
fi
rm -f /tmp/wifi-bsp-hits.$$

[ "$fail" = 0 ] && note "license gate: PASS"
exit "$fail"
