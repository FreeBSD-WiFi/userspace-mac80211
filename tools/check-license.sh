#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# License boundary gate (ADR-0003 / ADR-0005):
#   1. external/ is never tracked by the stack repo;
#   2. tracked files carry no GPL SPDX and no GPL source/header path;
#   3. the extracted BSD LinuxKPI tree (external/linuxkpi) has no GPL file;
#   4. the old tracked linuxkpi/ (if still present) has no GPL 802.11 header;
#   5. the BSP source tree does not reach into wifi-stack-rtos/.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
BSP="$(cd "$ROOT/.." && pwd)"
fail=0

note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

# 1) GPL source trees are fetched, never committed.
tracked="$(git -C "$ROOT" ls-files external)"
if [ -n "$tracked" ]; then
	bad "external/ is tracked by git:"
	printf '%s\n' "$tracked" >&2
else
	note "ok: git ls-files external is empty"
fi

# 2a) No tracked file declares a GPL SPDX. The GPL tree lives outside git.
if git -C "$ROOT" grep -lIE 'SPDX-License-Identifier:[[:space:]]*GPL' -- . \
	> /tmp/wifi-gpl-tracked.$$ 2>/dev/null; then
	bad "tracked file carries a GPL SPDX:"
	cat /tmp/wifi-gpl-tracked.$$ >&2
else
	note "ok: tracked files carry no GPL SPDX"
fi
rm -f /tmp/wifi-gpl-tracked.$$

# 2b) No tracked GPL source/header path, even without an SPDX line.
if git -C "$ROOT" ls-files |
	grep -E '(^|/)(net/(mac80211|wireless)|drivers/net/wireless/realtek/rtw88|stack/(mac80211|wireless))(/|$)' \
	> /tmp/wifi-gpl-paths.$$ 2>/dev/null; then
	bad "tracked GPL source path:"
	cat /tmp/wifi-gpl-paths.$$ >&2
else
	note "ok: no tracked GPL source path"
fi
rm -f /tmp/wifi-gpl-paths.$$

# 3) The extracted BSD KPI tree contains no GPL file.
if [ -d "$ROOT/external/linuxkpi" ]; then
	if grep -rlE 'SPDX-License-Identifier:[[:space:]]*GPL' "$ROOT/external/linuxkpi" \
		> /tmp/wifi-gpl-linuxkpi.$$ 2>/dev/null; then
		bad "external/linuxkpi contains GPL:"
		cat /tmp/wifi-gpl-linuxkpi.$$ >&2
	else
		note "ok: external/linuxkpi has no GPL file"
	fi
	rm -f /tmp/wifi-gpl-linuxkpi.$$
	# A tree that carries this repository's recorded patches is verified as
	# "pin + patches" (the clean-pin check would reject the patched files);
	# the patches/linuxkpi/ record is then the manifest of the delta.  With
	# no patches the tree must equal the clean pin manifest exactly.
	if [ -x "$ROOT/tools/fetch-linuxkpi.sh" ]; then
		if compgen -G "$ROOT/patches/linuxkpi/*.patch" > /dev/null; then
			"$ROOT/tools/apply-linuxkpi-patches.sh" --check ||
				bad "external/linuxkpi is not the pin plus patches/linuxkpi"
		else
			"$ROOT/tools/fetch-linuxkpi.sh" --check ||
				bad "external/linuxkpi does not match manifests/linuxkpi.tsv"
		fi
	fi
elif [ ! -f "$ROOT/manifests/linuxkpi.tsv" ]; then
	bad "neither external/linuxkpi nor manifests/linuxkpi.tsv exists"
else
	note "note: external/linuxkpi not materialized; manifest only"
fi

# 4) Transitional: the old tracked linuxkpi/ must not name a GPL stack header.
if [ -d "$ROOT/linuxkpi" ]; then
	if grep -rnE "^[[:space:]]*#[[:space:]]*include[[:space:]]*<(net/(cfg80211|mac80211|regulatory)\.h|linux/(ieee80211|nl80211)\.h)>" \
		"$ROOT/linuxkpi" > /tmp/wifi-gpl-hits.$$ 2>/dev/null; then
		bad "old linuxkpi/ includes a GPL 802.11 header:"
		cat /tmp/wifi-gpl-hits.$$ >&2
	else
		note "ok: old linuxkpi/ has no GPL 802.11 include"
	fi
	rm -f /tmp/wifi-gpl-hits.$$
fi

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

# 6) The extracted tree records its source pin.
if [ -f "$ROOT/external/linuxkpi/PIN" ]; then
	grep -q '^source project_linux_wcam/freewificam$' "$ROOT/external/linuxkpi/PIN" ||
		bad "external/linuxkpi/PIN has no source"
	grep -qE '^pin [0-9a-f]{40}$' "$ROOT/external/linuxkpi/PIN" ||
		bad "external/linuxkpi/PIN has no full pin"
fi

[ "$fail" = 0 ] && note "license gate: PASS"
exit "$fail"
