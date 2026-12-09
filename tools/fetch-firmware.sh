#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Fetch the RTL8822B firmware blob into external/firmware (gitignored) and
# verify its recorded sha256. The blob is never committed; the hash is the
# identity that goes into manifests/firmware.sha256 and the image fingerprint.
#
#   tools/fetch-firmware.sh [--from PATH] [--url URL] [--check]
#
# Default source is the linux-firmware tree at kernel.org. --from copies a
# local file (the lab's NFS root carries the same linux-firmware blob).
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
DEST="$ROOT/external/firmware/rtw88/rtw8822b_fw.bin"
NAME="rtw88/rtw8822b_fw.bin"
SHA="a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418"
URL="https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtw88/rtw8822b_fw.bin"
FROM=""
CHECK=0

while [ $# -gt 0 ]; do
	case "$1" in
		--from) FROM="${2:?}"; shift 2 ;;
		--url) URL="${2:?}"; shift 2 ;;
		--check) CHECK=1; shift ;;
		-h|--help) sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown argument: $1" >&2; exit 2 ;;
	esac
done

verify() {
	[ -s "$1" ] || { echo "empty firmware: $1" >&2; return 1; }
	have="$(sha256sum "$1" | cut -d' ' -f1)"
	[ "$have" = "$SHA" ] || {
		echo "sha256 mismatch: $have != $SHA" >&2; return 1;
	}
}

if [ "$CHECK" = 1 ]; then
	verify "$DEST" || exit 1
	echo "firmware ok: $NAME sha256=$SHA bytes=$(wc -c <"$DEST")"
	exit 0
fi

mkdir -p "$(dirname "$DEST")"
tmp="$DEST.tmp.$$"
trap 'rm -f "$tmp"' EXIT

if [ -n "$FROM" ]; then
	[ -f "$FROM" ] || { echo "not a file: $FROM" >&2; exit 2; }
	cp "$FROM" "$tmp"
else
	command -v curl >/dev/null 2>&1 || { echo "curl not found" >&2; exit 2; }
	curl -fsSL "$URL" -o "$tmp"
fi

verify "$tmp" || exit 1
mv "$tmp" "$DEST"
trap - EXIT

mkdir -p "$ROOT/manifests"
printf '%s  %s\n' "$SHA" "$NAME" > "$ROOT/manifests/firmware.sha256"
echo "firmware: $DEST"
echo "sha256:   $SHA"
echo "bytes:    $(wc -c <"$DEST")"
