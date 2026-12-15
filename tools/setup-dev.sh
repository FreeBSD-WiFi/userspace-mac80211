#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# setup-dev.sh - one-command development environment for this repository.
#
# From a fresh clone of rtos-wifi-stack this:
#   * clones the sibling cherryusb_rk3568 BSP (branch dev),
#   * materializes the pinned CherryUSB tree inside it,
#   * clones the pinned Linux, freewificam and CherryUSB reference checkouts,
#   * fetches the Linux wireless stack, BSD LinuxKPI and the firmware blobs,
#   * installs the pinned xPack aarch64-none-elf-gcc when no cross compiler
#     is on PATH (or uses AARCH64_CROSS_PATH),
#   * installs the WPA2 passphrase as build/sta_psk when asked, and
#   * builds and checks one profile (default: the station scan image).
#
# Run tools/setup-dev.sh --help for the options.  The guide that explains the
# repository graph and the manual equivalent is SETUP.md.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
STACK="$ROOT"
PARENT="$(cd "$ROOT/.." && pwd)"
WORKDIR="${WORKDIR:-}"
WORKDIR_SET=0
BSP="${BSP:-}"
BSP_SET=0
[ -n "$BSP" ] && BSP_SET=1
PROFILE="rk3568-8822bu-scan"
DO_BUILD=1
PSK_FILE=""
REFERENCE_DIR=""
TOOLCHAIN_ARCHIVE=""
TOOLCHAIN_DIR=""
NO_TOOLCHAIN=0
INSTALL_DEPS=0
FORCE=0
USE_SSH=0
FIRMWARE_DIR=""

BSP_BRANCH="${BSP_BRANCH:-dev}"
LINUX_BRANCH="${LINUX_BRANCH:-v7.3-rc2}"
FREEWIFICAM_BRANCH="${FREEWIFICAM_BRANCH:-linux-dev}"
CHERRYUSB_BRANCH="${CHERRYUSB_BRANCH:-master}"

# Source pins.  These are the same values recorded in docs/PINS.md and in the
# fetch scripts; a move must update all three in one change.
LINUX_PIN="${LINUX_PIN:-b98a1dfd4661670b9e16d9c74da43e0389ef7e62}"
FREEWIFICAM_PIN="${FREEWIFICAM_PIN:-57a7fb1307bba0c9b54279d915a348ea9274c009}"

# xPack GNU AArch64 Embedded GCC 13.2.1-1.1 (Linux x86_64), the toolchain the
# reproducibility checks were run with.  The archive hash is the release asset
# used by the lab.
TC_VERSION=13.2.1-1.1
TC_NAME="xpack-aarch64-none-elf-gcc-$TC_VERSION"
TC_ARCHIVE="$TC_NAME-linux-x64.tar.gz"
TC_URL="https://github.com/xpack-dev-tools/aarch64-none-elf-gcc-xpack/releases/download/v$TC_VERSION/$TC_ARCHIVE"
TC_SHA256=bda035138579b596d7b0ca8815c06d11df24e063bd12c2a5c410f5ad61ec67a4

say() { printf 'setup-dev: %s\n' "$*"; }
warn() { printf 'setup-dev: WARNING: %s\n' "$*" >&2; }
die() { printf 'setup-dev: ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
	sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'
	cat <<'EOF'

Options:
  --workdir DIR             workspace root; default: parent of this checkout
                            (a nested checkout keeps the BSP as its parent)
  --bsp-dir DIR             BSP checkout; default: sibling cherryusb_rk3568/
  --branch NAME             BSP branch to clone (default: dev)
  --profile PROFILE         profile to build and check
                            (default: rk3568-8822bu-scan)
  --sta-psk-file FILE       install a WPA2 passphrase file as build/sta_psk
                            (mode 0600); required for tput/join/WPA2-AP images
  --firmware-dir DIR        copy the two pinned firmware blobs from DIR
                            instead of downloading them
  --reference-dir DIR       reuse DIR/{linux-upstream,freewificam,CherryUSB}
                            checkouts instead of cloning them
  --toolchain-archive FILE  install the pinned xPack archive from a local file
  --no-toolchain            use PATH/AARCH64_CROSS_PATH only; do not download
  --no-build                fetch, verify and stop before building
  --install-deps            run the apt-get install line when a system tool is
                            missing (needs sudo; otherwise the command is shown)
  --ssh                     use git@github.com:KevinACoder/... URLs (private
                            repositories); HTTPS is the default
  --force                   replace a stale BSP cherryusb/ materialization
  -h, --help                this help

Environment overrides:
  BSP_URL, LINUX_URL, FREEWIFICAM_URL, CHERRYUSB_URL
  BSP_BRANCH, LINUX_BRANCH, FREEWIFICAM_BRANCH, CHERRYUSB_BRANCH
  LINUX_PIN, FREEWIFICAM_PIN
  GIT_TERMINAL_PROMPT=1     allow an interactive git credential prompt

Examples:
  ./tools/setup-dev.sh
  ./tools/setup-dev.sh --ssh
  ./tools/setup-dev.sh --sta-psk-file ~/.lab-psk --profile rk3568-8822bu-tput
  ./tools/setup-dev.sh --reference-dir /path/to/refs --firmware-dir /path/to/fw
EOF
}

while [ $# -gt 0 ]; do
	case "$1" in
		--workdir) WORKDIR="${2:?--workdir needs a directory}"; WORKDIR_SET=1; shift 2 ;;
		--workdir=*) WORKDIR="${1#*=}"; WORKDIR_SET=1; shift ;;
		--bsp-dir) BSP="${2:?--bsp-dir needs a directory}"; BSP_SET=1; shift 2 ;;
		--bsp-dir=*) BSP="${1#*=}"; BSP_SET=1; shift ;;
		--branch) BSP_BRANCH="${2:?--branch needs a name}"; shift 2 ;;
		--branch=*) BSP_BRANCH="${1#*=}"; shift ;;
		--profile) PROFILE="${2:?--profile needs a name}"; shift 2 ;;
		--profile=*) PROFILE="${1#*=}"; shift ;;
		--sta-psk-file) PSK_FILE="${2:?--sta-psk-file needs a path}"; shift 2 ;;
		--sta-psk-file=*) PSK_FILE="${1#*=}"; shift ;;
		--firmware-dir) FIRMWARE_DIR="${2:?--firmware-dir needs a directory}"; shift 2 ;;
		--firmware-dir=*) FIRMWARE_DIR="${1#*=}"; shift ;;
		--reference-dir) REFERENCE_DIR="${2:?--reference-dir needs a directory}"; shift 2 ;;
		--reference-dir=*) REFERENCE_DIR="${1#*=}"; shift ;;
		--toolchain-archive) TOOLCHAIN_ARCHIVE="${2:?--toolchain-archive needs a file}"; shift 2 ;;
		--toolchain-archive=*) TOOLCHAIN_ARCHIVE="${1#*=}"; shift ;;
		--no-toolchain) NO_TOOLCHAIN=1; shift ;;
		--no-build) DO_BUILD=0; shift ;;
		--install-deps) INSTALL_DEPS=1; shift ;;
		--ssh) USE_SSH=1; shift ;;
		--force) FORCE=1; shift ;;
		-h|--help) usage; exit 0 ;;
		*) die "unknown argument: $1 (see --help)" ;;
	esac
done

[ -f "$ROOT/configs/$PROFILE.defconfig" ] ||
	die "no configs/$PROFILE.defconfig; run ./make.rtos list for the profiles"

# The checkout may be the historical nested layout (this repository inside
# cherryusb_rk3568/) or a standalone clone next to a sibling BSP checkout.
if [ "$WORKDIR_SET" = 0 ]; then
	if [ -f "$PARENT/PIN" ] && [ -f "$PARENT/tools/fetch_cherryusb.sh" ]; then
		WORKDIR="$(cd "$PARENT/.." && pwd)"      # nested: grandparent
	else
		WORKDIR="$PARENT"
	fi
fi
mkdir -p "$WORKDIR"
WORKDIR="$(cd "$WORKDIR" && pwd)"

if [ "$BSP_SET" = 0 ]; then
	if [ -f "$PARENT/PIN" ] && [ -f "$PARENT/tools/fetch_cherryusb.sh" ] &&
		[ "$WORKDIR_SET" = 0 ]; then
		BSP="$PARENT"
	else
		BSP="$WORKDIR/cherryusb_rk3568"
	fi
fi
mkdir -p "$(dirname "$BSP")"
BSP="$(cd "$(dirname "$BSP")" && pwd)/$(basename "$BSP")"

if [ -n "$WORKDIR" ] && [ -z "${GIT_TERMINAL_PROMPT:-}" ]; then
	# A fresh clone should fail with an actionable access message rather than
	# block forever on a username prompt.  Override GIT_TERMINAL_PROMPT=1 if
	# interactive credentials are wanted.
	export GIT_TERMINAL_PROMPT=0
fi

GH_BASE="${GH_BASE:-}"
if [ -z "$GH_BASE" ]; then
	if [ "$USE_SSH" = 1 ]; then
		GH_BASE="git@github.com:KevinACoder"
	else
		GH_BASE="https://github.com/KevinACoder"
	fi
fi
BSP_URL="${BSP_URL:-$GH_BASE/cherryusb_rk3568.git}"
LINUX_URL="${LINUX_URL:-$GH_BASE/linux.git}"
FREEWIFICAM_URL="${FREEWIFICAM_URL:-$GH_BASE/freewificam.git}"
CHERRYUSB_URL="${CHERRYUSB_URL:-$GH_BASE/CherryUSB.git}"

say "workspace: $WORKDIR"
say "BSP:       $BSP"

# --- system tools -----------------------------------------------------------
missing=""
for tool in git make python3 gcc gzip tar curl xz sha256sum; do
	command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
done
if [ -n "$missing" ]; then
	apt_line="sudo apt-get update && sudo apt-get install -y git make build-essential python3 curl xz-utils ca-certificates"
	if [ "$INSTALL_DEPS" = 1 ]; then
		command -v apt-get >/dev/null 2>&1 || die "missing tools:$missing; install them with your package manager"
		if [ "$(id -u)" = 0 ]; then
			# shellcheck disable=SC2086
			apt-get update && apt-get install -y git make build-essential python3 curl xz-utils ca-certificates
		elif command -v sudo >/dev/null 2>&1; then
			# shellcheck disable=SC2086
			sudo apt-get update && sudo apt-get install -y git make build-essential python3 curl xz-utils ca-certificates
		else
			die "missing tools:$missing and sudo is not available; run: $apt_line"
		fi
	else
		die "missing tools:$missing; install them with: $apt_line (or rerun with --install-deps)"
	fi
fi

# --- BSP repository ---------------------------------------------------------
if [ -d "$BSP/.git" ]; then
	say "BSP checkout exists: $(git -C "$BSP" rev-parse --short HEAD) (branch $(git -C "$BSP" branch --show-current 2>/dev/null || echo detached))"
else
	[ -e "$BSP" ] && die "$BSP exists but is not a git checkout"
	mkdir -p "$(dirname "$BSP")"
	say "cloning BSP $BSP_URL ($BSP_BRANCH)"
	if ! git clone --branch "$BSP_BRANCH" --single-branch "$BSP_URL" "$BSP"; then
		die "cannot clone BSP; check repository access (private repos: use --ssh) or pass BSP_URL"
	fi
fi
[ -f "$BSP/PIN" ] || die "$BSP does not look like the BSP repository (missing PIN)"
[ -f "$BSP/tools/fetch_cherryusb.sh" ] || die "$BSP/tools/fetch_cherryusb.sh missing"

CHERRYUSB_PIN="${CHERRYUSB_PIN:-$(sed -n 's/^cherryusb[[:space:]]*=[[:space:]]*\([0-9a-f]\{7,40\}\).*/\1/p' "$BSP/PIN" | head -n1)}"
[ -n "$CHERRYUSB_PIN" ] || die "no cherryusb pin in $BSP/PIN"

# --- reference checkouts ----------------------------------------------------
REF_ROOT="${REFERENCE_DIR:-$WORKDIR/reference}"
if [ -z "$REFERENCE_DIR" ]; then
	mkdir -p "$REF_ROOT"
fi

sparse_set_linux() {
	git -C "$1" sparse-checkout init --cone
	git -C "$1" sparse-checkout set \
		net/wireless net/mac80211 drivers/net/wireless/realtek/rtw88 \
		include lib crypto arch/arm64/include arch/arm64/tools
}

# Clone or move one reference checkout to a pin without touching a dirty tree.
ensure_pinned() {
	local name="$1" url="$2" branch="$3" pin="$4" dest="$5" sparse="$6"
	if [ -d "$dest/.git" ]; then
		[ -z "$(git -C "$dest" status --porcelain)" ] ||
			die "$name reference $dest has local changes; make it clean or use --reference-dir"
		if ! git -C "$dest" cat-file -e "$pin^{commit}" 2>/dev/null; then
			git -C "$dest" fetch --depth=1 origin "$pin" ||
				die "$name pin $pin is not in $dest; push it to $url (see SETUP.md)"
		fi
		[ "$sparse" = 1 ] && sparse_set_linux "$dest"
		git -C "$dest" checkout --detach "$pin" ||
			die "$name: cannot check out pin $pin"
	else
		mkdir -p "$(dirname "$dest")"
		say "cloning $name $url ($branch)"
		if ! git clone --filter=blob:none --depth=1 --no-checkout \
			--branch "$branch" --single-branch "$url" "$dest"; then
			rm -rf "$dest"
			git clone --depth=1 --no-checkout --branch "$branch" \
				--single-branch "$url" "$dest" ||
				die "cannot clone $name from $url; check repository access (private repos: use --ssh)"
		fi
		if ! git -C "$dest" cat-file -e "$pin^{commit}" 2>/dev/null; then
			git -C "$dest" fetch --depth=1 origin "$pin" ||
				die "$name pin $pin is not reachable from $url; push branch '$branch' with that commit (see SETUP.md)"
		fi
		[ "$sparse" = 1 ] && sparse_set_linux "$dest"
		git -C "$dest" checkout --detach "$pin" ||
			die "$name: cannot check out pin $pin"
	fi
	[ "$(git -C "$dest" rev-parse HEAD)" = "$pin" ] ||
		die "$name: expected pin $pin, got $(git -C "$dest" rev-parse HEAD)"
}

check_reference_pin() {
	local name="$1" dest="$2" pin="$3"
	[ -d "$dest/.git" ] || die "--reference-dir $REFERENCE_DIR is missing $name ($dest)"
	[ "$(git -C "$dest" rev-parse HEAD)" = "$pin" ] ||
		die "$name reference $dest is at $(git -C "$dest" rev-parse --short HEAD), expected $pin"
}

if [ -n "$REFERENCE_DIR" ]; then
	check_reference_pin linux-upstream "$REF_ROOT/linux-upstream" "$LINUX_PIN"
	check_reference_pin freewificam "$REF_ROOT/freewificam" "$FREEWIFICAM_PIN"
	check_reference_pin CherryUSB "$REF_ROOT/CherryUSB" "$CHERRYUSB_PIN"
else
	ensure_pinned linux-upstream "$LINUX_URL" "$LINUX_BRANCH" "$LINUX_PIN" \
		"$REF_ROOT/linux-upstream" 1
	ensure_pinned freewificam "$FREEWIFICAM_URL" "$FREEWIFICAM_BRANCH" \
		"$FREEWIFICAM_PIN" "$REF_ROOT/freewificam" 0
	ensure_pinned CherryUSB "$CHERRYUSB_URL" "$CHERRYUSB_BRANCH" \
		"$CHERRYUSB_PIN" "$REF_ROOT/CherryUSB" 0
fi
say "references: linux=$LINUX_PIN freewificam=$FREEWIFICAM_PIN cherryusb=$CHERRYUSB_PIN"

# --- cross toolchain --------------------------------------------------------
TOOLCHAIN_BIN=""
if [ -n "$TOOLCHAIN_ARCHIVE" ]; then
	[ -s "$TOOLCHAIN_ARCHIVE" ] || die "no toolchain archive: $TOOLCHAIN_ARCHIVE"
	TOOLCHAIN_DIR="${TOOLCHAIN_DIR:-$WORKDIR/toolchain}"
	mkdir -p "$TOOLCHAIN_DIR"
	archive_in="$TOOLCHAIN_DIR/$TC_ARCHIVE"
	if [ ! -s "$archive_in" ]; then
		cp "$TOOLCHAIN_ARCHIVE" "$archive_in"
	fi
elif command -v aarch64-none-elf-gcc >/dev/null 2>&1; then
	say "using aarch64-none-elf-gcc from PATH: $(command -v aarch64-none-elf-gcc)"
elif [ -n "${AARCH64_CROSS_PATH:-}" ] && [ -x "$AARCH64_CROSS_PATH/bin/aarch64-none-elf-gcc" ]; then
	TOOLCHAIN_BIN="$AARCH64_CROSS_PATH/bin"
	say "using AARCH64_CROSS_PATH: $AARCH64_CROSS_PATH"
elif [ "$NO_TOOLCHAIN" = 1 ]; then
	die "aarch64-none-elf-gcc not found and --no-toolchain was given; add it to PATH or set AARCH64_CROSS_PATH"
else
	TOOLCHAIN_DIR="${TOOLCHAIN_DIR:-$WORKDIR/toolchain}"
	mkdir -p "$TOOLCHAIN_DIR"
	archive_in="$TOOLCHAIN_DIR/$TC_ARCHIVE"
	say "downloading $TC_NAME (GCC 13.2.1, x86_64 Linux)"
	curl -fL --retry 3 -o "$archive_in.part" "$TC_URL" ||
		die "cannot download $TC_URL"
	mv "$archive_in.part" "$archive_in"
fi

if [ -n "$TOOLCHAIN_DIR" ]; then
	archive_in="${archive_in:-$TOOLCHAIN_DIR/$TC_ARCHIVE}"
	got="$(sha256sum "$archive_in" | cut -d' ' -f1)"
	[ "$got" = "$TC_SHA256" ] ||
		die "toolchain archive sha256 mismatch: $got != $TC_SHA256"
	if [ ! -x "$TOOLCHAIN_DIR/$TC_NAME/bin/aarch64-none-elf-gcc" ]; then
		tar -xzf "$archive_in" -C "$TOOLCHAIN_DIR" ||
			die "cannot unpack $archive_in"
	fi
	TOOLCHAIN_BIN="$TOOLCHAIN_DIR/$TC_NAME/bin"
	say "using toolchain: $TOOLCHAIN_DIR/$TC_NAME"
fi
if [ -n "$TOOLCHAIN_BIN" ]; then
	export PATH="$TOOLCHAIN_BIN:$PATH"
	export AARCH64_CROSS_PATH="${TOOLCHAIN_BIN%/bin}"
fi
command -v aarch64-none-elf-gcc >/dev/null 2>&1 ||
	die "aarch64-none-elf-gcc is still not on PATH; install the toolchain or pass --toolchain-archive"
say "compiler: $(aarch64-none-elf-gcc --version | head -n1)"

# --- BSP CherryUSB materialization ------------------------------------------
if [ "$FORCE" = 1 ] && [ -e "$BSP/cherryusb" ]; then
	say "--force: removing $BSP/cherryusb"
	rm -rf "$BSP/cherryusb"
fi
if [ -d "$BSP/cherryusb/.git" ]; then
	"$BSP/tools/fetch_cherryusb.sh" --check ||
		die "BSP cherryusb/ is stale or dirty; rerun with --force to re-materialize it"
else
	"$BSP/tools/fetch_cherryusb.sh" --from "$REF_ROOT/CherryUSB"
fi

# --- external trees and firmware -------------------------------------------
say "fetching Linux wireless stack, BSD LinuxKPI and firmware"
"$STACK/tools/fetch-linux.sh" --from "$REF_ROOT/linux-upstream"
"$STACK/tools/fetch-linuxkpi.sh" --from "$REF_ROOT/freewificam"
"$STACK/tools/fetch-linuxkpi.sh" --check --from "$REF_ROOT/freewificam"
"$STACK/tools/apply-linuxkpi-patches.sh"
if [ -n "$FIRMWARE_DIR" ]; then
	"$STACK/tools/fetch-firmware.sh" --from "$FIRMWARE_DIR"
else
	"$STACK/tools/fetch-firmware.sh"
fi

"$STACK/tools/fetch-linux.sh" --check
"$STACK/tools/apply-linuxkpi-patches.sh" --check --from "$REF_ROOT/freewificam"
"$STACK/tools/fetch-firmware.sh" --check
"$BSP/tools/fetch_cherryusb.sh" --check

# --- WPA2 passphrase (build input, never tracked) ---------------------------
if [ -n "$PSK_FILE" ]; then
	[ -s "$PSK_FILE" ] || die "passphrase file is missing or empty: $PSK_FILE"
	mkdir -p "$STACK/build"
	install -m 0600 "$PSK_FILE" "$STACK/build/sta_psk"
	say "installed WPA2 passphrase as $STACK/build/sta_psk (0600)"
elif [ -n "${STA_PSK_FILE:-}" ] && [ -s "$STA_PSK_FILE" ]; then
	mkdir -p "$STACK/build"
	install -m 0600 "$STA_PSK_FILE" "$STACK/build/sta_psk"
	say "installed STA_PSK_FILE as $STACK/build/sta_psk (0600)"
fi

# --- build -----------------------------------------------------------------
export BSP
export LINUXKPI_SRC="$REF_ROOT/freewificam"
if [ "$DO_BUILD" = 0 ]; then
	say "environment is ready; --no-build requested"
else
	say "checking the configuration (no external trees required for this gate)"
	( cd "$STACK" && ./make.rtos check-static )
	say "building and checking profile $PROFILE"
	( cd "$STACK" && ./make.rtos check PROFILE="$PROFILE" )
	[ -f "$STACK/build/rtos.bin" ] || die "build finished without build/rtos.bin"
	say "image: $STACK/build/rtos.bin"
	sha256sum "$STACK/build/rtos.bin"
fi

cat <<EOF

Setup complete.
  workspace: $WORKDIR
  BSP:       $BSP
  stack:     $STACK
  profile:   $PROFILE
${TOOLCHAIN_BIN:+  PATH:      $TOOLCHAIN_BIN}
${TOOLCHAIN_BIN:+  export AARCH64_CROSS_PATH=${TOOLCHAIN_BIN%/bin}}
${TOOLCHAIN_BIN:+  export PATH="$TOOLCHAIN_BIN:\$PATH"}

Next:
  cd $STACK
  ./make.rtos list
  ./make.rtos check PROFILE=rk3568-8822bu-tput   # needs build/sta_psk
EOF
