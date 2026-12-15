#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Recorded patch series for the BSD-3 LinuxKPI face (external/linuxkpi).
#
# external/linuxkpi is materialized from the pin by tools/split-linuxkpi.sh
# and is gitignored; the changes this repository carries on top of the pin live
# here as patches (the same model as the BSP's patches/ for CherryUSB).  The
# clean-pin manifest (manifests/linuxkpi.tsv) stays untouched: it describes the
# pin, not the patched tree.
#
#   tools/apply-linuxkpi-patches.sh            # apply the series (idempotent)
#   tools/apply-linuxkpi-patches.sh --check [--from DIR]
#                                               # tree == pin + series? (+ report)
#   tools/apply-linuxkpi-patches.sh --revert   # reverse the series
#
# --check copies the tree, reverses the series and then runs the authoritative
# pin check (tools/split-linuxkpi.sh --check) against the copy, so "equals the
# pin plus this series" is proven by the same hash-per-file rule that builds
# the tree, not by a second implementation.  It also keeps the GPL overlay and
# Linux-header checks that the clean-pin check performs.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
DEST="$ROOT/external/linuxkpi"
PATCH_DIR="$ROOT/patches/linuxkpi"

MODE="apply"
FROM=""
while [ $# -gt 0 ]; do
	case "$1" in
		--apply|apply) MODE="apply"; shift ;;
		--check|check) MODE="check"; shift ;;
		--revert|revert) MODE="revert"; shift ;;
		--from) FROM="${2:?--from needs a reference checkout}"; shift 2 ;;
		--from=*) FROM="${1#*=}"; shift ;;
		-h|--help) sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown argument: $1" >&2; exit 2 ;;
	esac
done

note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

patch_list() {
	find "$PATCH_DIR" -maxdepth 1 -name '[0-9][0-9][0-9][0-9]-*.patch' -print |
		LC_ALL=C sort
}

patch_count() { patch_list | wc -l | tr -d ' '; }

[ -d "$DEST" ] || bad "external/linuxkpi is not materialized: run tools/split-linuxkpi.sh"

# The patches carry paths relative to external/linuxkpi (a/bus/usb.c); -p1
# drops the a/ prefix and -d names the tree, so the tool does not depend on
# where external/linuxkpi sits inside a git work tree.  --fuzz=0 keeps an
# "applied" patch from landing at a shifted offset: this series records exact
# bytes, not a merge.
try_forward() {
	patch --fuzz=0 -p1 --forward --dry-run --no-backup-if-mismatch \
		-d "$1" -i "$2" >/dev/null 2>&1
}

try_reverse() {
	patch --fuzz=0 -p1 --reverse --dry-run --no-backup-if-mismatch \
		-d "$1" -i "$2" >/dev/null 2>&1
}

do_apply() {
	local p n=0
	while IFS= read -r p; do
		if try_reverse "$DEST" "$p"; then
			note "skip (already applied): $(basename "$p")"
			continue
		fi
		try_forward "$DEST" "$p" ||
			bad "$(basename "$p") does not apply and is not already applied"
		patch --fuzz=0 -p1 --forward --no-backup-if-mismatch \
			-d "$DEST" -i "$p" >/dev/null ||
			bad "patch failed: $(basename "$p")"
		note "applied: $(basename "$p")"
		n=$((n + 1))
	done < <(patch_list)
	note "linuxkpi patches: $(patch_count) in series, $n applied now"
}

do_revert() {
	local p n=0
	# reverse order: 0002 may build on 0001's context
	while IFS= read -r p; do
		if try_forward "$DEST" "$p"; then
			note "skip (not applied): $(basename "$p")"
			continue
		fi
		try_reverse "$DEST" "$p" ||
			bad "$(basename "$p") is neither applied nor clean"
		patch --fuzz=0 -p1 --reverse --no-backup-if-mismatch \
			-d "$DEST" -i "$p" >/dev/null ||
			bad "patch --reverse failed: $(basename "$p")"
		note "reverted: $(basename "$p")"
		n=$((n + 1))
	done < <(patch_list | tac)
	note "linuxkpi patches: $(patch_count) in series, $n reverted now"
}

do_check() {
	local n p tmp
	n="$(patch_count)"

	note "patches/linuxkpi series ($n):"
	while IFS= read -r p; do
		note "  $(basename "$p")"
	done < <(patch_list)
	[ "$n" -gt 0 ] || bad "no patches under $PATCH_DIR"

	# "tree == pin + series": reverse the series on a copy, then let the
	# authoritative pin check (same hash-per-file rule that materializes the
	# tree) verify the copy against the pin, including the GPL overlay.
	tmp="$(mktemp -d)"
	cleanup() { [ -n "${tmp:-}" ] && rm -rf "$tmp" || true; }
	trap cleanup EXIT
	cp -a "$DEST/." "$tmp/tree"
	while IFS= read -r p; do
		try_reverse "$tmp/tree" "$p" || {
			bad "tree is not pin + series: $(basename "$p") is not applied"
		}
		patch --fuzz=0 -p1 --reverse --no-backup-if-mismatch \
			-d "$tmp/tree" -i "$p" >/dev/null ||
			bad "cannot reverse $(basename "$p") on the copy"
	done < <(patch_list | tac)

	if [ -n "$FROM" ]; then
		"$SELF_DIR/split-linuxkpi.sh" --check --dest "$tmp/tree" \
			--from "$FROM" >/dev/null ||
			bad "pin + series does not reproduce the pin (run tools/split-linuxkpi.sh --check for the diff)"
	else
		"$SELF_DIR/split-linuxkpi.sh" --check --dest "$tmp/tree" >/dev/null ||
			bad "pin + series does not reproduce the pin (run tools/split-linuxkpi.sh --check for the diff)"
	fi
	note "tree == pin + $(patch_count) patch(es): the copy reversed to a clean pin"
	note "linuxkpi patch check: PASS (pin $(sed -n 's/^pin //p' "$DEST/PIN" | head -n1), patches=$n)"
}

case "$MODE" in
	apply) do_apply ;;
	check) do_check ;;
	revert) do_revert ;;
esac
