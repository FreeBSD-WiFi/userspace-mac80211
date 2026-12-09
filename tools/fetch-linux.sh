#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Materialize the pinned Linux build tree under external/linux (gitignored).
#
#   tools/fetch-linux.sh [--from DIR] [--pin SHA] [--check]
#
# The reference tree is read-only. This creates a --shared clone of it with a
# sparse checkout of exactly the directories the S4 build compiles/includes
# (ADR-0003, docs/GPL-SOURCES.md §2). The tree is a cache: delete it and run
# again to rebuild from the same pin. Nothing here writes to the reference.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
PIN="b98a1dfd4661670b9e16d9c74da43e0389ef7e62"
SRC="$ROOT/../../linux-upstream"
DEST="$ROOT/external/linux"
CHECK=0

# The S4 include/compile closure. `include` brings the GPL stack headers;
# `arch/arm64/include` the target's asm/ headers; `lib`/`crypto` the pure
# algorithm units the stack may name. Add a path only with a consumer.
SPARSE="net/wireless net/mac80211 drivers/net/wireless/realtek/rtw88 include lib crypto arch/arm64/include arch/arm64/tools"

while [ $# -gt 0 ]; do
	case "$1" in
		--from) SRC="${2:?}"; shift 2 ;;
		--pin) PIN="${2:?}"; shift 2 ;;
		--check) CHECK=1; shift ;;
		-h|--help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown argument: $1" >&2; exit 2 ;;
	esac
done

if [ "$CHECK" = 1 ]; then
	[ -d "$DEST/.git" ] || { echo "external/linux is not materialized" >&2; exit 1; }
	have="$(git -C "$DEST" rev-parse HEAD)"
	[ "$have" = "$PIN" ] || { echo "pin $have != $PIN" >&2; exit 1; }
	[ -z "$(git -C "$DEST" status --porcelain)" ] || {
		echo "external/linux has local changes" >&2; exit 1;
	}
	echo "external/linux ok: $PIN"
	exit 0
fi

[ -d "$SRC" ] || { echo "reference tree not found: $SRC" >&2; exit 2; }

if [ -e "$DEST" ]; then
	if [ ! -d "$DEST/.git" ]; then
		echo "refusing: $DEST exists and is not a git checkout" >&2
		exit 2
	fi
	# A previous run: move it to the pin, do not re-clone.
	git -C "$DEST" sparse-checkout set $SPARSE
	git -C "$DEST" checkout --detach "$PIN"
else
	mkdir -p "$ROOT/external"
	git clone --shared --sparse --no-checkout "$SRC" "$DEST"
	git -C "$DEST" sparse-checkout set $SPARSE
	git -C "$DEST" checkout --detach "$PIN"
fi

have="$(git -C "$DEST" rev-parse HEAD)"
[ "$have" = "$PIN" ] || { echo "checkout pin $have != $PIN" >&2; exit 1; }
[ -z "$(git -C "$DEST" status --porcelain)" ] || {
	echo "external/linux is dirty after checkout" >&2; exit 1;
}

for d in net/wireless net/mac80211 drivers/net/wireless/realtek/rtw88 \
	 include/net include/linux arch/arm64/include; do
	[ -e "$DEST/$d" ] || { echo "sparse path missing: $d" >&2; exit 1; }
done

echo "external/linux @ $PIN"
echo "sparse: $SPARSE"
echo "head: $(git -C "$DEST" rev-parse --short=12 HEAD)"
