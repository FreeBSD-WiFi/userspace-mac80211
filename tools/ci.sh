#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# ci.sh - the host userspace gate tiers.
#
#   tools/ci.sh static   static gates only: no compiler, firmware or libusb
#   tools/ci.sh host     static gates + both host builds + host regressions
#   tools/ci.sh full     host gate + pinned firmware check (firmware pre-fetched)
#
# The radio measurements are not part of any tier: they need hardware and are
# run outside the repository.  Public CI runs the `host` tier.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

tier="${1:-host}"
case "$tier" in
	static|host|full) ;;
	*) echo "ci: usage: tools/ci.sh static|host|full" >&2; exit 2 ;;
esac

say() { printf 'ci: %s\n' "$*"; }
die() { printf 'ci: FAIL: %s\n' "$*" >&2; exit 1; }

if [ "$(uname -s)" = "FreeBSD" ] && command -v gmake >/dev/null 2>&1; then
	MAKE="${MAKE:-gmake}"
else
	MAKE="${MAKE:-make}"
fi
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"

say "tier=$tier"
say "static gates"
"$ROOT/tools/check-static.sh" || die "static gates failed"

if [ "$tier" = static ]; then
	say "static gates: PASS"
	exit 0
fi

say "host build (both roles)"
"$MAKE" -C host -j"$JOBS" || die "host build failed"

say "host regressions"
"$MAKE" -C tests/host/hostap-runtime || die "host regression failed"
"$MAKE" -C tests/host/sta-link || die "station link regression failed"
"$MAKE" -C tests/host/wpa-standard || die "standard wpa_supplicant/wpa_cli regression failed"
"$MAKE" -C tests/host/lkpi-timer || die "OSAL timer regression failed"

if [ "$tier" = full ]; then
	say "firmware pin"
	"$ROOT/tools/fetch-firmware.sh" --check || die "firmware pin check failed"
fi

say "$tier gate: PASS"
