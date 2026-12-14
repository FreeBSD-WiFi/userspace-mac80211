#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# The image-side gates for one profile (the BSP's own `check` target does not
# cover the stack-side link):
#   - the ELF has no undefined symbol;
#   - the flat bin fits the TFTP/board budget;
#   - the image carries exactly one fingerprint, it names the BSP profile and
#     the stack profile + configuration hash this build was configured with;
#   - no machine path leaked into the image;
#   - sha256 is printed for the run's evidence file.
#
# Inputs (environment):
#   ELF, BIN          build outputs
#   PROFILE           stack profile (defconfig stem)
#   BSP_PROFILE       BSP image profile the fingerprint line carries
#   WIFI_CONFIG_HASH  8-hex configuration hash of this profile
#   BIN_MAX           size budget (default 2097152)
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
ELF="${ELF:-$ROOT/build/rtos.elf}"
BIN="${BIN:-$ROOT/build/rtos.bin}"
NM="${NM:-aarch64-none-elf-nm}"
PROFILE="${PROFILE:?PROFILE (stack profile) is required}"
BSP_PROFILE="${BSP_PROFILE:-rk3568-itx-wifi-bsp}"
WIFI_CONFIG_HASH="${WIFI_CONFIG_HASH:?WIFI_CONFIG_HASH is required}"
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
strings "$BIN" | grep -q "profile=$BSP_PROFILE " || {
	echo "FAIL: fingerprint BSP profile != $BSP_PROFILE" >&2
	exit 1
}
grep -q "wifi=${PROFILE}+${WIFI_CONFIG_HASH}" <<<"$(strings "$BIN")" || {
	echo "FAIL: fingerprint does not name wifi=${PROFILE}+${WIFI_CONFIG_HASH}" >&2
	exit 1
}
if strings "$BIN" | grep -qE '/(home|usr|tmp|opt)/'; then
	echo "FAIL: machine path leaked into the image" >&2
	exit 1
fi

printf 'PASS: image %s bytes, 0 undefined, fingerprint profile=%s wifi=%s+%s\n' \
	"$bin" "$BSP_PROFILE" "$PROFILE" "$WIFI_CONFIG_HASH"
sha256sum "$BIN"
