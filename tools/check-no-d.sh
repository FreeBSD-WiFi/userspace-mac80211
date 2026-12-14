#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# No -D gate.  The generated header (build/config/<profile>/generated/config.h)
# is the only configuration channel; a compile or link command must not carry a
# configuration macro.
#
#   tools/check-no-d.sh --static   grep the first-party build inputs (no trees,
#                                  no toolchain: this is the public-CI mode)
#   tools/check-no-d.sh            static + a dry run of every first-class
#                                  profile's build commands (needs the fetched
#                                  external trees and the BSP checkout)
#   tools/check-no-d.sh --run      alias for the second form
#
# The host tests under tests/host/ keep their own local -D and are the one
# documented exception: they are not images.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
STATIC=1
RUN=0

while [ $# -gt 0 ]; do
	case "$1" in
		--static) STATIC=1; RUN=0; shift ;;
		--run) RUN=1; shift ;;
		-h|--help) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "check-no-d: unknown argument: $1" >&2; exit 2 ;;
	esac
done

fail=0

# --- static: no -D token in a build input -----------------------------------
# Comments are skipped: the prose explaining the rule is allowed to say "-D".
scan_static() {
	local f
	for f in "$ROOT/Makefile" "$ROOT/tools/build-image.sh" "$ROOT"/tools/build/*.sh; do
		[ -f "$f" ] || continue
		local hits
		hits="$(grep -nE '^[[:space:]]*[^#[:space:]].*[[:space:]]-D[A-Za-z_][A-Za-z0-9_]*' \
			"$f" | grep -v '^[0-9]*:[[:space:]]*#' || true)"
		if [ -n "$hits" ]; then
			echo "FAIL: $(realpath --relative-to="$ROOT" "$f"): compile flag -D in:" >&2
			printf '%s\n' "$hits" >&2
			fail=1
		fi
	done
	# A defconfig must not smuggle a macro either.
	if grep -RInE -- '-D[A-Za-z_][A-Za-z0-9_]*' "$ROOT"/configs 2>/dev/null \
		| grep -v ':.*#' >/dev/null; then
		echo "FAIL: configs/ names a -D macro" >&2
		grep -RInE -- '-D[A-Za-z_][A-Za-z0-9_]*' "$ROOT"/configs | grep -v ':.*#' >&2
		fail=1
	fi
}

scan_static
[ "$fail" = 0 ] && echo "check-no-d: static scan: PASS"

# --- dry run: the commands themselves ---------------------------------------
if [ "$RUN" = 1 ]; then
	for cfg in "$ROOT"/configs/*.defconfig; do
		profile="$(basename "$cfg" .defconfig)"
		tier="$(awk -F'\t' -v p="$profile" '$1 == p {print $2}' \
			"$ROOT/configs/profiles.tsv")"
		[ "$tier" = "first-class" ] || continue
		echo "check-no-d: dry run $profile"
		tmp="$(mktemp -d)"
		# The subject is THIS repository's commands.  The BSP has its own
		# profile system and its own -D (not in scope); a stub handshake file
		# lets the stack's dry run print its commands without building the BSP.
				{
			echo "BSP_LIB := $tmp/libbsp.a"
			echo "BSP_INC :="
			echo "BSP_LDFLAGS :="
			echo "BSP_NETBUF_DEFS :="
			echo "BSP_USB_BITE := 0"
		} > "$tmp/bsp-flags.mk"
		if ! make -n -C "$ROOT" BUILD="$tmp" BSP_FLAGS="$tmp/bsp-flags.mk" \
			STA_PSK_FILE="${STA_PSK_FILE:-$ROOT/build/sta_psk}" \
			PROFILE="$profile" image > "$tmp/out" 2>&1; then
			echo "FAIL: $profile: dry run failed (log follows)" >&2
			cat "$tmp/out" >&2
			rm -rf "$tmp"
			fail=1
			continue
		fi
		bad="$(grep -E 'aarch64-none-elf-(gcc|ld|ar)' "$tmp/out" \
			| grep -- ' -D' || true)"
		if [ -n "$bad" ]; then
			echo "FAIL: $profile: a compile/link command carries -D:" >&2
			printf '%s\n' "$bad" | head -3 >&2 || true
			fail=1
		else
			echo "check-no-d: $profile: PASS"
		fi
		rm -rf "$tmp"
	done
fi

[ "$fail" = 0 ] && echo "check-no-d: PASS"
exit "$fail"
