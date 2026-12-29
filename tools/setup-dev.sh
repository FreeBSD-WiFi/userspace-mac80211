#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# setup-dev.sh - one-command development setup for the host userspace build.
#
#   * checks the host toolchain and libusb development files,
#   * optionally installs the Debian/Ubuntu build packages (--install-deps),
#   * fetches the pinned rtw88 firmware blobs (needs the network),
#   * builds wifi-host, wpa_supplicant, wpa_cli and wifi-host-ap.
#
# The firmware is needed at run time, not for the compile.  Use --no-fetch to
# skip the network step and --no-build to stop after the checks.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DO_BUILD=1
DO_FETCH=1
INSTALL_DEPS=0
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"

say() { printf 'setup-dev: %s\n' "$*"; }
die() { printf 'setup-dev: ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
	cat <<'USAGE'
Usage: tools/setup-dev.sh [options]

Options:
  --jobs N            parallel build jobs (default: online CPUs)
  --no-build          check the environment and fetch firmware, do not build
  --no-fetch          skip the firmware download
  --install-deps      apt-get install the Debian/Ubuntu build packages (needs sudo)
  -h, --help          this help

The build itself is `make -C host` (GNU make; on FreeBSD use `gmake -C host`).
USAGE
}

while [ $# -gt 0 ]; do
	case "$1" in
		--jobs) JOBS="${2:?--jobs needs a number}"; shift 2 ;;
		--jobs=*) JOBS="${1#*=}"; shift ;;
		--no-build) DO_BUILD=0; shift ;;
		--no-fetch) DO_FETCH=0; shift ;;
		--install-deps) INSTALL_DEPS=1; shift ;;
		-h|--help) usage; exit 0 ;;
		*) die "unknown argument: $1 (see --help)" ;;
	esac
done

if [ "$(uname -s)" = "FreeBSD" ] && command -v gmake >/dev/null 2>&1; then
	MAKE="${MAKE:-gmake}"
else
	MAKE="${MAKE:-make}"
fi
export MAKE

say "workspace: $ROOT"
say "make:      $(command -v "$MAKE" || echo "$MAKE")"

missing=""
for tool in git cc "$MAKE" python3 pkg-config; do
	command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
done

libusb_ok=0
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists libusb-1.0 2>/dev/null; then
	libusb_ok=1
fi

if [ -n "$missing" ] || [ "$libusb_ok" = 0 ]; then
	pkg_line="sudo apt-get update && sudo apt-get install -y build-essential pkg-config python3 curl libusb-1.0-0-dev"
	if [ "$INSTALL_DEPS" = 1 ] && command -v apt-get >/dev/null 2>&1; then
		if [ "$(id -u)" = 0 ]; then
			# shellcheck disable=SC2086
			apt-get update && apt-get install -y build-essential pkg-config python3 curl libusb-1.0-0-dev
		elif command -v sudo >/dev/null 2>&1; then
			# shellcheck disable=SC2086
			sudo apt-get update && sudo apt-get install -y build-essential pkg-config python3 curl libusb-1.0-0-dev
		else
			die "missing host build prerequisites and sudo is unavailable; run: $pkg_line"
		fi
	else
		[ -z "$missing" ] || die "missing tools:$missing; install them with the host build packages"
		die "libusb-1.0 development files not found (pkg-config libusb-1.0); install libusb-1.0-0-dev or use --install-deps"
	fi
fi
if ! command -v pkg-config >/dev/null 2>&1 ||
    ! pkg-config --exists libusb-1.0 2>/dev/null; then
	die "libusb-1.0 development files not found (pkg-config libusb-1.0)"
fi
say "libusb:    $(pkg-config --modversion libusb-1.0)"

# The two supplicant vendor repositories are submodules.  A plain git clone
# does not check them out, so initialize them before the build.
if git -C "$ROOT" submodule status 2>/dev/null | grep -q '^-'; then
	say "submodules: initializing wpa_supplicant and hostapd"
	git -C "$ROOT" submodule update --init --recursive ||
		die "cannot initialize the vendor submodules; publish ../wpa_supplicant.git and ../hostapd.git in this repository's namespace"
fi

if [ "$DO_FETCH" = 1 ]; then
	if "$ROOT/tools/fetch-firmware.sh" --check >/dev/null 2>&1; then
		say "firmware:  already present and verified"
	else
		say "firmware:  fetching the pinned rtw88 blobs"
		"$ROOT/tools/fetch-firmware.sh"
	fi
fi

if [ "$DO_BUILD" = 1 ]; then
	say "building host station and AP"
	"$MAKE" -C "$ROOT/host" -j"$JOBS"
	ls -l "$ROOT/build/"*-host/wifi-host \
		"$ROOT/build/"*-host/wpa_supplicant \
		"$ROOT/build/"*-host/wpa_cli \
		"$ROOT/build/"*-host-ap/wifi-host-ap 2>/dev/null || true
fi

say "done.  Next: make check, or run build/linux-host/wifi-host (FreeBSD: build/freebsd-host/wifi-host)"
say "station join: wifi-host --serve plus wpa_supplicant/wpa_cli (see host/README.md)"
