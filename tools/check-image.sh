#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Final-image gates for the wifi-join image (the BSP's own `check` target does
# not cover the stack-side link):
#   - the ELF has no undefined symbol;
#   - the flat bin fits the TFTP/board budget;
#   - the image carries exactly one fingerprint and it names this profile;
#   - no machine path leaked;
#   - sha256 is printed for the run's evidence file.
set -eu
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
ELF="${ELF:-$ROOT/build/rtos.elf}"
BIN="${BIN:-$ROOT/build/rtos.bin}"
NM="${NM:-aarch64-none-elf-nm}"
PROFILE="${PROFILE:-rk3568-itx-wifi-bsp}"
BIN_MAX="${BIN_MAX:-2097152}"

[ -s "$ELF" ] || { echo "FAIL: missing $ELF" >&2; exit 1; }
[ -s "$BIN" ] || { echo "FAIL: missing $BIN" >&2; exit 1; }

undef="$("$NM" -u "$ELF")"
[ -z "$undef" ] || {
	echo "FAIL: undefined symbols:" >&2
	printf '%s\n' "$undef" >&2
	exit 1
}
bin="$(wc -c < "$BIN")"
[ "$bin" -le "$BIN_MAX" ] || {
	echo "FAIL: bin $bin bytes > $BIN_MAX" >&2
	exit 1
}
fp="$(strings "$BIN" | grep -c '^image: fingerprint profile=' || true)"
[ "$fp" = "1" ] || { echo "FAIL: fingerprint count=$fp" >&2; exit 1; }
strings "$BIN" | grep -q "profile=$PROFILE " || {
	echo "FAIL: fingerprint profile != $PROFILE" >&2
	exit 1
}
if strings "$BIN" | grep -qE '/(home|usr|tmp|opt)/'; then
	echo "FAIL: machine path leaked into the image" >&2
	exit 1
fi

printf 'PASS: image %s bytes, 0 undefined, fingerprint profile=%s\n' \
	"$bin" "$PROFILE"
sha256sum "$BIN"
