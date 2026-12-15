#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Split the BSD-3 part of components/liblinux80211 out of the reference tree
# and materialize it under external/linuxkpi (gitignored). The GPL half of
# that component (stack/ and the 76 GPL headers) is never copied: the build
# resolves those from LINUX_KERNEL_DIR.
#
#   tools/split-linuxkpi.sh                 # materialize + write manifest
#   tools/split-linuxkpi.sh --check         # verify pin, dest hashes, no GPL
#   tools/split-linuxkpi.sh --manifest-only # rewrite manifests/linuxkpi.tsv
#
# Options:
#   --from DIR    reference repo (default ../../../project_linux_wcam/freewificam)
#   --pin SHA     face pin (default 57a7fb1307bb...)
#   --dest DIR    extraction root (default external/linuxkpi)
#   --linux DIR   Linux tree for GPL-header resolution (default external/linux)
#
# License rules (ADR-0005):
#   - SPDX containing GPL  -> external (must exist in LINUX_KERNEL_DIR/include)
#   - SPDX BSD/Apache/MIT  -> import
#   - no SPDX              -> external, except two first-party BSD headers and
#                             the Apache-lineage skbuff pool header, which are
#                             imported with a manifest note.
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
SRC="${LINUXKPI_SRC:-}"
if [ -z "$SRC" ]; then
	# A setup-dev.sh workspace keeps the pinned reference next to the stack;
	# the historical lab keeps it one level above the BSP checkout.
	for candidate in \
		"$ROOT/../reference/freewificam" \
		"$ROOT/../../../project_linux_wcam/freewificam"; do
		if [ -d "$candidate/.git" ]; then
			SRC="$candidate"
			break
		fi
	done
	[ -n "$SRC" ] || SRC="$ROOT/../../../project_linux_wcam/freewificam"
fi
PIN="57a7fb1307bba0c9b54279d915a348ea9274c009"
DEST="$ROOT/external/linuxkpi"
GPL_DEST="$ROOT/external/linuxkpi-gpl"
LINUX="${LINUX_KERNEL_DIR:-$ROOT/external/linux}"
MANIFEST="$ROOT/manifests/linuxkpi.tsv"
MODE="materialize"

while [ $# -gt 0 ]; do
	case "$1" in
		--from) SRC="${2:?}"; shift 2 ;;
		--pin) PIN="${2:?}"; shift 2 ;;
		--dest) DEST="${2:?}"; shift 2 ;;
		--linux) LINUX="${2:?}"; shift 2 ;;
		--check) MODE="check"; shift ;;
		--manifest-only) MODE="manifest"; shift ;;
		-h|--help) sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown argument: $1" >&2; exit 2 ;;
	esac
done

note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

is_gpl_face() {
	local p="$1" f
	for f in "${GPL_FACE_FILES[@]}"; do
		[ "$f" = "$p" ] && return 0
	done
	return 1
}

# The one source-level fix: linuxkpi_params.c names ../../linuxkpi_core.h as
# if it still lived under a subdirectory. The extracted tree keeps the file at
# the face root, so the quoted path is corrected by this deterministic rule.
fix_import() {
	case "$1" in
		linuxkpi_params.c)
			sed 's|#include "../../linuxkpi_core.h"|#include "linuxkpi_core.h"|' ;;
		*) cat ;;
	esac
}

[ -d "$SRC/.git" ] || bad "reference repo not found: $SRC"
PIN="$(git -C "$SRC" rev-parse --verify "$PIN^{commit}")" || bad "pin not found in $SRC"
git -C "$SRC" cat-file -e "$PIN:components/liblinux80211" 2>/dev/null || \
	bad "components/liblinux80211 missing at $PIN"

# Every file the KPI face needs, besides include/**. These are the BSD-3
# bodies the engine and the control shim compile; the CherryUSB class hook
# and the FreeBSD/PCI/SDIO ports are intentionally not extracted.
KPI_FILES=(
	linuxkpi_core.c
	linuxkpi_core.h
	linuxkpi_impl.h
	linuxkpi_txq_audit.h
	lkpi_census.h
	lkpi_rxtrace.h
	lkpi_tcp_trace.h
	fw_registry.h
	linuxkpi_compat.c
	linuxkpi_osdep.c
	linuxkpi_netdev.c
	linuxkpi_platform_target.c
	linuxkpi_containers.c
	linuxkpi_device.c
	linuxkpi_rfkill.c
	linuxkpi_netlink.c
	linuxkpi_util.c
	linuxkpi_params.c
	linuxkpi_crypto.c
	linuxkpi_ccm.c
	lkpi_census.c
	lkpi_rxtrace.c
	lkpi_tcp_trace.c
	fw_registry.c
	net_egress.c
	skbuff/skbuff_pool.c
	skbuff/skbuff_pool.h
	bus/usb.c
	bus/linuxkpi_usb.h
	linuxkpi_nl80211_probe.c
)

# The 18 GPL headers whose used-surface text differs from the Linux pin. They
# are a GPL-2.0 compatibility overlay (external, not committed): the RTOS face
# trims kernel-only includes/fields and the Linux headers cannot be used as-is.
# The other 58 GPL headers are byte-identical to Linux and are resolved from
# LINUX_KERNEL_DIR.
GPL_FACE_FILES=(
	include/linux/bitmap.h
	include/linux/build_bug.h
	include/linux/gcd.h
	include/linux/idr.h
	include/linux/irq_work.h
	include/linux/kcov.h
	include/linux/moduleparam.h
	include/linux/rculist.h
	include/linux/rhashtable.h
	include/linux/u64_stats_sync.h
	include/net/arp.h
	include/net/genetlink.h
	include/net/inet_connection_sock.h
	include/net/inet_ecn.h
	include/net/netlink.h
	include/net/pkt_sched.h
	include/net/sch_generic.h
	include/net/sock.h
)

spdx_of() {
	local path="$1" line
	line="$(git -C "$SRC" show "$PIN:components/liblinux80211/$path" |
		grep -m1 'SPDX-License-Identifier:' || true)"
	[ -n "$line" ] || { printf ''; return; }
	line="${line#*SPDX-License-Identifier:}"
	line="${line%%\*/}"
	printf '%s' "$line" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//'
}

disposition_of() {
	local path="$1" spdx="$2"
	if is_gpl_face "$path"; then
		printf 'gpl-face'
		return
	fi
	case "$spdx" in
		*GPL*) printf 'external' ;;
		*BSD*|*Apache*|*MIT*) printf 'import' ;;
		'')
			case "$path" in
				include/linux/device.h|include/linux/sysfs.h|skbuff/skbuff_pool.h)
					printf 'import' ;;
				*) printf 'external' ;;
			esac ;;
		*) printf 'external' ;;
	esac
}

note_of() {
	local path="$1" spdx="$2" disp="$3"
	if [ "$path" = "linuxkpi_params.c" ]; then
		printf 'include path fixed'
		return
	fi
	if [ "$disp" = "gpl-face" ]; then
		printf 'GPL used-surface overlay; external'
		return
	fi
	if [ -z "$spdx" ] && [ "$disp" = import ]; then
		case "$path" in
			skbuff/skbuff_pool.h) printf 'Apache-2.0 lineage; no SPDX' ;;
			*) printf 'first-party; no SPDX' ;;
		esac
	elif [ "$disp" = external ] && [ -n "$spdx" ]; then
		printf 'GPL header; use LINUX_KERNEL_DIR'
	elif [ "$disp" = external ]; then
		printf 'unclassified/no SPDX; use LINUX_KERNEL_DIR'
	fi
}

# Manifest generation is deterministic: sorted rows, no timestamps, no local
# absolute paths.
gen_manifest() {
	local out="$1" path spdx disp blob note
	{
		printf '%s\n' \
			'# generated by tools/split-linuxkpi.sh; do not edit' \
			"# source: project_linux_wcam/freewificam @ $PIN" \
			"# face: components/liblinux80211" \
			$'path\tspdx\tdisposition\tblob\tnote'
		{
			git -C "$SRC" ls-tree -r --name-only "$PIN" \
				components/liblinux80211/include |
				sed 's|^components/liblinux80211/||'
			printf '%s\n' "${KPI_FILES[@]}"
		} | LC_ALL=C sort -u | while IFS= read -r path; do
			spdx="$(spdx_of "$path")"
			disp="$(disposition_of "$path" "$spdx")"
			blob="$(git -C "$SRC" rev-parse "$PIN:components/liblinux80211/$path")"
			note="$(note_of "$path" "$spdx" "$disp")"
			[ -n "$note" ] || note="-"
			printf '%s\t%s\t%s\t%s\t%s\n' \
				"$path" "${spdx:--}" "$disp" "$blob" "$note"
		done
	} > "$out"
}

read_rows() {
	# path spdx disposition blob note
	awk -F'\t' '!/^#/ && NF >= 4 { print $1 "\t" $2 "\t" $3 "\t" $4 }' "$1"
}

make_manifest() {
	mkdir -p "$(dirname "$MANIFEST")"
	gen_manifest "$MANIFEST.tmp.$$"
	mv "$MANIFEST.tmp.$$" "$MANIFEST"
	note "manifest: $MANIFEST ($(($(wc -l < "$MANIFEST") - 4)) rows)"
}

do_check() {
	[ -f "$MANIFEST" ] || bad "manifest missing: $MANIFEST"
	local tmp="$MANIFEST.check.$$"
	gen_manifest "$tmp"
	if ! diff -u "$MANIFEST" "$tmp" >/tmp/linuxkpi-manifest.diff.$$ 2>&1; then
		bad "manifest is stale (expected != source); see /tmp/linuxkpi-manifest.diff.$$"
	fi
	rm -f "$tmp"

	[ -d "$DEST" ] || bad "extraction missing: run tools/split-linuxkpi.sh"
	[ -f "$DEST/PIN" ] || bad "extraction has no PIN marker"
	grep -q "^pin $PIN$" "$DEST/PIN" || bad "extraction PIN marker is stale"
	[ -d "$GPL_DEST" ] || bad "GPL face overlay missing: run tools/split-linuxkpi.sh"
	[ -f "$GPL_DEST/PIN" ] || bad "GPL face overlay has no PIN marker"
	grep -q "^pin $PIN$" "$GPL_DEST/PIN" || bad "GPL face PIN marker is stale"

	local path spdx disp blob dst src_sha dst_sha missing=0 gpl_leak=0 ext_leak=0
	local gpl_missing=0
	while IFS=$'\t' read -r path spdx disp blob; do
		case "$disp" in
			import)
				dst="$DEST/$path"
				[ -f "$dst" ] || { printf 'missing import: %s\n' "$path" >&2; missing=1; continue; }
				src_sha="$(git -C "$SRC" show "$PIN:components/liblinux80211/$path" | fix_import "$path" | sha256sum | cut -d' ' -f1)"
				dst_sha="$(sha256sum "$dst" | cut -d' ' -f1)"
				[ "$src_sha" = "$dst_sha" ] || {
					printf 'hash mismatch: %s\n' "$path" >&2; missing=1;
				}
				;;
			gpl-face)
				dst="$GPL_DEST/$path"
				[ -f "$dst" ] || { printf 'missing gpl-face: %s\n' "$path" >&2; missing=1; continue; }
				src_sha="$(git -C "$SRC" show "$PIN:components/liblinux80211/$path" | sha256sum | cut -d' ' -f1)"
				dst_sha="$(sha256sum "$dst" | cut -d' ' -f1)"
				[ "$src_sha" = "$dst_sha" ] || {
					printf 'hash mismatch (gpl-face): %s\n' "$path" >&2; missing=1;
				}
				;;
			external)
				if [ -e "$DEST/$path" ]; then
					printf 'external file leaked into extraction: %s\n' "$path" >&2
					ext_leak=1
				fi
				if [ ! -f "$LINUX/$path" ]; then
					printf 'external header missing in Linux tree: %s\n' "$path" >&2
					gpl_missing=1
				fi
				;;
		esac
	done < <(read_rows "$MANIFEST")

	[ "$missing" = 0 ] || bad "extraction is incomplete or differs from the pin"
	[ "$ext_leak" = 0 ] || bad "GPL/external file present under external/linuxkpi"
	[ "$gpl_missing" = 0 ] || bad "LINUX_KERNEL_DIR does not provide all GPL headers"

	if grep -rlE 'SPDX-License-Identifier:.*GPL' "$DEST" >/tmp/linuxkpi-gpl.$$ 2>/dev/null; then
		printf 'GPL SPDX found under %s:\n' "$DEST" >&2
		cat /tmp/linuxkpi-gpl.$$ >&2
		gpl_leak=1
	fi
	rm -f /tmp/linuxkpi-gpl.$$
	[ "$gpl_leak" = 0 ] || bad "extraction contains GPL files"

	[ -f "$GPL_DEST/linuxkpi_core.h" ] || bad "GPL face overlay lacks linuxkpi_core.h"
	if [ -e "$GPL_DEST/PIN" ] && [ "$(find "$GPL_DEST" -maxdepth 1 -type f | wc -l)" -lt 1 ]; then
		bad "GPL face overlay is empty"
	fi

	local tracked
	tracked="$(git -C "$ROOT" ls-files external)"
	[ -z "$tracked" ] || bad "external/ is tracked: $tracked"

	local imports externals gplface
	imports="$(read_rows "$MANIFEST" | awk -F'\t' '$3 == "import" { n++ } END { print n+0 }')"
	externals="$(read_rows "$MANIFEST" | awk -F'\t' '$3 == "external" { n++ } END { print n+0 }')"
	gplface="$(read_rows "$MANIFEST" | awk -F'\t' '$3 == "gpl-face" { n++ } END { print n+0 }')"
	note "linuxkpi face: import=$imports external=$externals gpl-face=$gplface"
	note "linuxkpi check: PASS (pin $PIN)"
}

do_materialize() {
	case "$DEST" in
		"$ROOT/external/linuxkpi") ;;
		*) bad "refusing to replace unexpected destination: $DEST" ;;
	esac
	case "$GPL_DEST" in
		"$ROOT/external/linuxkpi-gpl") ;;
		*) bad "refusing to replace unexpected GPL destination: $GPL_DEST" ;;
	esac
	make_manifest
	rm -rf "$DEST" "$GPL_DEST"
	mkdir -p "$DEST" "$GPL_DEST"
	local path spdx disp blob
	while IFS=$'\t' read -r path spdx disp blob; do
		case "$disp" in
			import)
				mkdir -p "$DEST/$(dirname "$path")"
				git -C "$SRC" show "$PIN:components/liblinux80211/$path" |
					fix_import "$path" > "$DEST/$path"
				;;
			gpl-face)
				mkdir -p "$GPL_DEST/$(dirname "$path")"
				git -C "$SRC" show "$PIN:components/liblinux80211/$path" > "$GPL_DEST/$path"
				;;
		esac
	done < <(read_rows "$MANIFEST")
	ln -sfn ../linuxkpi/linuxkpi_core.h "$GPL_DEST/linuxkpi_core.h"
	{
		printf 'source project_linux_wcam/freewificam\n'
		printf 'pin %s\n' "$PIN"
		printf 'face components/liblinux80211\n'
	} > "$DEST/PIN"
	{
		printf 'source project_linux_wcam/freewificam\n'
		printf 'pin %s\n' "$PIN"
		printf 'face components/liblinux80211 GPL used-surface overlay\n'
	} > "$GPL_DEST/PIN"
	note "extracted to $DEST (+ $GPL_DEST)"
	do_check
}

case "$MODE" in
	check) do_check ;;
	manifest) make_manifest ;;
	materialize) do_materialize ;;
esac
