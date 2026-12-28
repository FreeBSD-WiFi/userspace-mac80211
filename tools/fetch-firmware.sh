#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Fetch the pinned RTL8822B / RTL8821C firmware blobs into external/firmware
# (gitignored) and verify their recorded sha256. The blobs are never committed;
# the hashes are the identity recorded in manifests/firmware.sha256 and the
# generated build manifest.
#
#   tools/fetch-firmware.sh [--chip all|8822b|8821c]
#                           [--from PATH] [--url URL] [--check]
#
# Default source is the linux-firmware tree at kernel.org. --from may name a
# file for a single selected chip, or a directory carrying the pinned blob
# names for both. --check verifies the installed blobs without networking.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
DEST_DIR="$ROOT/external/firmware/rtw88"
MANIFEST="$ROOT/manifests/firmware.sha256"
CHIP=all
FROM=""
URL=""
CHECK=0

chip_base() {
	case "$1" in
		8822b) printf '%s\n' rtw8822b ;;
		8821c) printf '%s\n' rtw8821c ;;
		*) echo "unknown chip: $1" >&2; exit 2 ;;
	esac
}

chip_file() { printf '%s\n' "$(chip_base "$1")_fw.bin"; }
chip_sha() {
	case "$1" in
		8822b) printf '%s\n' a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418 ;;
		8821c) printf '%s\n' 2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0 ;;
	esac
}
chip_url() {
	case "$1" in
		8822b) printf '%s\n' "https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtw88/rtw8822b_fw.bin" ;;
		8821c) printf '%s\n' "https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtw88/rtw8821c_fw.bin" ;;
	esac
}

while [ $# -gt 0 ]; do
	case "$1" in
		--chip) CHIP="${2:?}"; shift 2 ;;
		--from) FROM="${2:?}"; shift 2 ;;
		--url) URL="${2:?}"; shift 2 ;;
		--check) CHECK=1; shift ;;
		-h|--help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown argument: $1" >&2; exit 2 ;;
	esac
done

case "$CHIP" in
	all) CHIPS="8822b 8821c" ;;
	8822b|8821c) CHIPS="$CHIP" ;;
	*) echo "unknown chip: $CHIP" >&2; exit 2 ;;
esac

# --from FILE without --chip: accept the legacy single-blob call by naming the
# chip from the basename.  A directory is always usable for the selected set.
if [ -n "$FROM" ] && [ -f "$FROM" ] && [ "$CHIP" = all ]; then
	case "$(basename "$FROM")" in
		rtw8822b_fw.bin) CHIPS=8822b ;;
		rtw8821c_fw.bin) CHIPS=8821c ;;
		*) echo "--from FILE needs --chip (cannot infer chip from $(basename "$FROM"))" >&2; exit 2 ;;
	esac
fi

verify() { # file expected_sha name
	[ -s "$1" ] || { echo "empty firmware: $1" >&2; return 1; }
	have="$(sha256sum "$1" | cut -d' ' -f1)"
	[ "$have" = "$2" ] || {
		echo "sha256 mismatch for $3: $have != $2" >&2; return 1;
	}
}

if [ "$CHECK" = 1 ]; then
	for chip in $CHIPS; do
		file="$(chip_file "$chip")"
		verify "$DEST_DIR/$file" "$(chip_sha "$chip")" "rtw88/$file" || exit 1
		echo "firmware ok: rtw88/$file sha256=$(chip_sha "$chip") bytes=$(wc -c <"$DEST_DIR/$file")"
	done
	exit 0
fi

mkdir -p "$DEST_DIR"
for chip in $CHIPS; do
	file="$(chip_file "$chip")"
	sha="$(chip_sha "$chip")"
	if [ -n "$FROM" ]; then
		if [ -d "$FROM" ]; then src="$FROM/$file"; else src="$FROM"; fi
		[ -f "$src" ] || { echo "not a file: $src" >&2; exit 2; }
	else
		[ -n "$URL" ] || URL="$(chip_url "$chip")"
		command -v curl >/dev/null 2>&1 || { echo "curl not found" >&2; exit 2; }
		src=""
	fi
	tmp="$DEST_DIR/$file.tmp.$$"
	trap 'rm -f "$tmp"' EXIT
	if [ -n "$src" ]; then
		cp "$src" "$tmp"
	else
		curl -fsSL "$URL" -o "$tmp"
	fi
	verify "$tmp" "$sha" "rtw88/$file" || exit 1
	mv "$tmp" "$DEST_DIR/$file"
	trap - EXIT
	URL=""
	echo "firmware: $DEST_DIR/$file"
	echo "sha256:   $sha"
	echo "bytes:    $(wc -c <"$DEST_DIR/$file")"
done

mkdir -p "$(dirname "$MANIFEST")"
{
	printf '%s  rtw88/%s\n' "$(chip_sha 8822b)" "$(chip_file 8822b)"
	printf '%s  rtw88/%s\n' "$(chip_sha 8821c)" "$(chip_file 8821c)"
} > "$MANIFEST"
echo "manifest: $MANIFEST"
