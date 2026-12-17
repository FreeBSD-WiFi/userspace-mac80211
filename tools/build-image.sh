#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Final wifi image for one profile: the BSP library first (Apache-2.0, no GPL),
# then the stack's KPI + GPL objects and the case. ADR-0003/0005: the GPL image
# is linked here, never by the BSP.
#
#   tools/build-image.sh --profile <name> [--build DIR] [--dry-run] [--no-check]
#
# A profile is a defconfig under configs/; every value (backend, case, memory
# geometry, diagnostic arms, BSP handshake) is read from the generated
# build/config/<profile>/generated/config.mk.  There are no lever environment
# variables any more: setting one fails loudly instead of silently building a
# different image than the command line says.
#
# Allowed environment: paths and secrets only.
#   BSP, LINUX_WIRELESS_DIR, LINUXKPI_DIR, LINUXKPI_GPL_DIR, BUILD, STA_PSK_FILE
#   PYTHON, NL (BSP make jobserver pass-through is not needed)
#
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
# Keep the historical nested layout (stack inside the BSP checkout) working and
# accept a standalone clone with a sibling cherryusb_rk3568/ BSP.
BSP="${BSP:-}"
if [ -z "$BSP" ]; then
	if [ -f "$ROOT/../cherryusb_rk3568/PIN" ]; then
		BSP="$ROOT/../cherryusb_rk3568"
	else
		BSP="$ROOT/.."
	fi
fi
BUILD="${BUILD:-$ROOT/build}"
PYTHON="${PYTHON:-python3}"
PROFILE=""
DRY_RUN=0
RUN_CHECK=1

usage() {
	sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
	case "$1" in
		--profile) PROFILE="${2:?--profile needs a name}"; shift 2 ;;
		--profile=*) PROFILE="${1#*=}"; shift ;;
		--build) BUILD="${2:?--build needs a directory}"; shift 2 ;;
		--build=*) BUILD="${1#*=}"; shift ;;
		--dry-run) DRY_RUN=1; shift ;;
		--no-check) RUN_CHECK=0; shift ;;
		-h|--help) usage; exit 0 ;;
		*) echo "build-image: unknown argument: $1" >&2; exit 2 ;;
	esac
done

[ -n "$PROFILE" ] || {
	echo "build-image: --profile is required (./make.rtos list)" >&2
	exit 2
}

# The build directory is handed to both make processes (the BSP resolves it
# from its own directory, the stack from this one), so a relative path would
# land in two different trees.  Make it absolute once, here.
case "$BUILD" in
	/*) ;;
	*) BUILD="$(pwd)/$BUILD" ;;
esac
[ -f "$ROOT/configs/$PROFILE.defconfig" ] || {
	echo "build-image: no configs/$PROFILE.defconfig; run ./make.rtos list" >&2
	exit 2
}

# --- retired lever environment ----------------------------------------------
# The build used to be configured by environment variables.  A stale runbook
# that still exports one must not build a silently different image.
RETIRED="APP BACKEND LIBUSB STAGE_SIZE STAGE_SLOTS CHERRYUSB_SLOTS TDALIGN
USBINFLIGHT USBPOLL USBRECOVER USBRECOVER_LATE DRAINBAND POOL CPUOPP NETBUF
BITE LWIPERF_CLIENT_SEC BA MON SOAK LADDER PINGSOAK PING_GAP_MS AIR STAD
TCPOBS FATALHOOK URBLEDGER URBPROBE STOPPROBE STALLSNAP SEAM TXAUDIT USBOBS
GEOCHK SKBQ SKBHOLD STAB FREEZE SCHEDOBS"
bad=""
for name in $RETIRED; do
	if [ -n "$(eval "printf '%s' \"\${$name+set}\"")" ]; then
		bad="$bad $name"
	fi
done
if [ -n "$bad" ]; then
	echo "build-image: retired configuration environment variable(s):$bad" >&2
	echo "  The image is configured by configs/$PROFILE.defconfig; edit it or run" >&2
	echo "  ./make.rtos menuconfig PROFILE=$PROFILE, then rebuild with --profile." >&2
	exit 2
fi

CONFIG_DIR="$BUILD/config/$PROFILE"
CONFIG_MK="$CONFIG_DIR/generated/config.mk"
CONFIG_HDR="$CONFIG_DIR/generated/config.h"
MANIFEST="$CONFIG_DIR/generated/manifest.json"

"$PYTHON" "$ROOT/tools/build/kconfig-gen.py" --profile "$PROFILE" --out "$CONFIG_DIR"

cfg() {
	sed -n "s/^CONFIG_$1=//p" "$CONFIG_MK" | head -n1
}

PROFILE_NAME="$(cfg PROFILE_NAME)"
CONFIG_HASH="$(cfg CONFIG_HASH)"
BSP_PROFILE="$(cfg BSP_PROFILE)"
APP="$(cfg CASE_APP)"
SDIO_LINE=0
[ "$(cfg WLAN_LINE_RTL8189FS)" = "1" ] && SDIO_LINE=1
LIBUSB=1
[ "$(cfg BACKEND_CHERRYUSB)" = "1" ] && LIBUSB=0
WIFI_CHIP=8822b
[ "$(cfg WIFI_CHIP_8821C)" = "1" ] && WIFI_CHIP=8821c
if [ "$WIFI_CHIP" = 8822b ]; then
	FW_NAME=rtw8822b_fw.bin
else
	FW_NAME=rtw8821c_fw.bin
fi
FW_CASE="$(cfg CASE_USES_FIRMWARE)"
if [ "$FW_CASE" = "1" ]; then
	FW_PATH="$ROOT/external/firmware/rtw88/$FW_NAME"
	[ -f "$FW_PATH" ] || {
		echo "build-image: missing firmware $FW_PATH" >&2
		echo "  run tools/fetch-firmware.sh --chip $WIFI_CHIP" >&2
		exit 1
	}
	FW_EXPECT="$(awk -v n="rtw88/$FW_NAME" '$2 == n {print $1}' \
		"$ROOT/manifests/firmware.sha256" | head -n1)"
	FW_HAVE="$(sha256sum "$FW_PATH" | cut -d' ' -f1)"
	[ -n "$FW_EXPECT" ] && [ "$FW_EXPECT" = "$FW_HAVE" ] || {
		echo "build-image: firmware hash mismatch for $FW_NAME: $FW_HAVE != ${FW_EXPECT:-<missing manifest row>}" >&2
		exit 1
	}
fi
BITE="$(cfg BSP_USB_BITE)"
FREEZE="$(cfg DIAG_FREEZE_PROBE)"
[ "$FREEZE" = "1" ] || FREEZE=0
LWIPERF="$(cfg LWIPERF_CLIENT_DURATION_S)"
if [ "$(cfg BSP_NETBUF_STD)" = "1" ]; then NETBUF=std
elif [ "$(cfg BSP_NETBUF_BIG)" = "1" ]; then NETBUF=big
elif [ "$(cfg BSP_NETBUF_XL)" = "1" ]; then NETBUF=xl
elif [ "$(cfg BSP_NETBUF_WND256)" = "1" ]; then NETBUF=wnd256
elif [ "$(cfg BSP_NETBUF_WND512)" = "1" ]; then NETBUF=wnd512
elif [ "$(cfg BSP_NETBUF_WND512MEM)" = "1" ]; then NETBUF=wnd512mem
else
	echo "build-image: no BSP netbuf choice in configs/$PROFILE.defconfig" >&2
	exit 1
fi
[ "$PROFILE_NAME" = "$PROFILE" ] || {
	echo "build-image: generated config names '$PROFILE_NAME', expected '$PROFILE'" >&2
	exit 1
}

# The image fingerprint names the stack profile and its configuration hash:
# FP_EXTRA rides on the BSP's own fingerprint line, so a boot log opens with
# exactly which profile and config bytes produced the image.
FP_EXTRA="wifi=${PROFILE_NAME}+${CONFIG_HASH}"

BSP_MAKE=(make -C "$BSP" PROFILE="$BSP_PROFILE" LIBUSB="$LIBUSB"
	NETBUF="$NETBUF" BITE="$BITE" FREEZE="$FREEZE"
	LWIPERF_CLIENT_SEC="$LWIPERF" FP_EXTRA="$FP_EXTRA" lib)
BSP_FLAGS="$BUILD/bsp-flags.mk"
# The lab passphrase is a build input, shared by every arm and never tracked;
# it lives in the repository's build/ directory, not in the per-arm output.
STA_PSK_FILE="${STA_PSK_FILE:-$ROOT/build/sta_psk}"
STACK_MAKE=(make -C "$ROOT" BUILD="$BUILD" BSP="$BSP" BSP_FLAGS="$BSP_FLAGS"
	STA_PSK_FILE="$STA_PSK_FILE" PROFILE="$PROFILE" image)

if [ "$DRY_RUN" = 1 ]; then
	mkdir -p "$BUILD"
	# A stub handshake file lets the stack's dry run print its commands before
	# the BSP library exists; no -D can come from it (it carries include dirs,
	# the library path and linker flags only).
	cat > "$BUILD/bsp-flags.dry-run.mk" <<EOF
BSP_LIB := $BUILD/libbsp.a
BSP_INC :=
BSP_LDFLAGS :=
BSP_NETBUF_DEFS :=
BSP_USB_BITE := $BITE
EOF
	STACK_MAKE=(make -C "$ROOT" BUILD="$BUILD" BSP="$BSP"
		BSP_FLAGS="$BUILD/bsp-flags.dry-run.mk"
		STA_PSK_FILE="$STA_PSK_FILE" PROFILE="$PROFILE" image)
	printf '+ %s\n' "${BSP_MAKE[*]} -n"
	"${BSP_MAKE[@]}" -n
	printf '+ %s\n' "${STACK_MAKE[*]} -n"
	"${STACK_MAKE[@]}" -n
	exit 0
fi

# The passphrase is required only for an image that actually consumes it: the
# station cases always, a WPA2 AP image; the open AP image does not need the
# secret at all.
if [ "$(cfg CASE_USES_PSK)" = 1 ]; then
	[ -s "$STA_PSK_FILE" ] || {
		echo "build-image: missing STA_PSK_FILE=$STA_PSK_FILE" >&2
		echo "  This profile needs the lab WPA2 passphrase as a build input;" >&2
		echo "  create the file (0600) or point STA_PSK_FILE at it." >&2
		exit 2
	}
fi
if [ "$SDIO_LINE" = 1 ]; then
	echo "build-image: profile=$PROFILE hash=$CONFIG_HASH line=rtl8189fs app=$APP (SDIO; no USB backend in the stack) netbuf=$NETBUF lwiperf=${LWIPERF}s"
else
	echo "build-image: profile=$PROFILE hash=$CONFIG_HASH chip=$WIFI_CHIP app=$APP backend=$([ "$LIBUSB" = 1 ] && echo libusb || echo cherryusb) netbuf=$NETBUF lwiperf=${LWIPERF}s"
fi

# 1) BSP library.  The BSP builds itself into this build directory (BUILD is in
# the environment), so the stack links THAT library and its flag file, never a
# stale sibling build.
BUILD="$BUILD" "${BSP_MAKE[@]}"

# 2) The handshake must be the one this profile asked for, or the image would
# mix a BSP built for another backend/memory arm.
[ -s "$BSP_FLAGS" ] || { echo "build-image: BSP did not write $BSP_FLAGS" >&2; exit 1; }
stamp="$BUILD/flags.stamp"
grep -q "^BSP_USB_BITE := $BITE$" "$BSP_FLAGS" || {
	echo "build-image: BSP BITE handshake mismatch in $BSP_FLAGS" >&2; exit 1; }
if [ "$SDIO_LINE" = 1 ]; then
	grep -q "^BSP_SDIO := 1$" "$BSP_FLAGS" || {
		echo "build-image: BSP SDIO handshake mismatch in $BSP_FLAGS" >&2; exit 1; }
fi
[ -f "$stamp" ] || { echo "build-image: BSP did not write $stamp" >&2; exit 1; }
grep -q "freeze=$FREEZE bite=$BITE" "$stamp" || {
	echo "build-image: BSP flag stamp has the wrong freeze/bite arm" >&2; exit 1; }
grep -q "LWIPERF_CLIENT_DURATION_S=$LWIPERF" "$stamp" || {
	echo "build-image: BSP flag stamp does not carry lwiperf duration $LWIPERF" >&2
	exit 1; }
# The BSP does not carry LIBUSB in its flag stamp (the macro rides per-file in
# USB_CFLAGS), so the adapter is verified from the library: libusb_* exists only
# when the BSP built its libusb adapter.
NM="${NM:-aarch64-none-elf-nm}"
if [ "$LIBUSB" = 1 ]; then
	"$NM" -g --defined-only "$BUILD/libbsp.a" | grep -q ' T libusb_control_transfer$' || {
		echo "build-image: BSP was not built with the libusb adapter" >&2; exit 1; }
else
	if "$NM" -g --defined-only "$BUILD/libbsp.a" | grep -q ' T libusb_control_transfer$'; then
		echo "build-image: BSP still carries the libusb adapter (LIBUSB=0 expected)" >&2
		exit 1
	fi
fi

# 3) Stack objects + the final link.
"${STACK_MAKE[@]}"

# 4) Image gates (undefined set, size, fingerprint, no machine path, sha256).
# The imported hostapd/wpa_supplicant tree is larger than the station stack it
# replaced: the AP image measured 2,473,952 bytes (2026-12-15) against the
# station images' ~1.6 MB, so a hostap image gets a 4 MiB budget.  The flat bin
# still loads at 0xa000000 with room to spare; the value is explicit here
# rather than silently raised for every profile.
if [ "$RUN_CHECK" = 1 ]; then
	BIN_MAX="${BIN_MAX:-}"
	if [ -z "$BIN_MAX" ]; then
		if [ "$SDIO_LINE" = 1 ]; then
			BIN_MAX=4194304
		elif [ "$(cfg HOSTAP_AP)" = 1 ] || [ "$(cfg WPA_STA)" = 1 ]; then
			BIN_MAX=4194304
		else
			BIN_MAX=2097152
		fi
	fi
	ELF="$BUILD/rtos.elf" BIN="$BUILD/rtos.bin" PROFILE="$PROFILE" \
		MANIFEST="$MANIFEST" BSP_PROFILE="$BSP_PROFILE" \
		WIFI_PROFILE="$PROFILE_NAME" WIFI_CONFIG_HASH="$CONFIG_HASH" \
		BIN_MAX="$BIN_MAX" \
		"$ROOT/tools/check-image.sh"
fi

# 5) Image manifest: the complete identity of the bytes just built.
python3 - "$ROOT" "$BSP" "$BUILD" "$PROFILE" "$CONFIG_MK" "$MANIFEST" <<'PY'
import hashlib, json, sys
from pathlib import Path

root, bsp, build = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
profile = sys.argv[4]
config_mk = Path(sys.argv[5])
manifest = Path(sys.argv[6])
cfg = {}
for line in config_mk.read_text().splitlines():
    if line.startswith("CONFIG_") and "=" in line:
        k, _, v = line.partition("=")
        cfg[k[len("CONFIG_"):]] = v
pin = {}
pin_file = bsp / "PIN"
if pin_file.is_file():
    for line in pin_file.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if "=" in line:
            k, _, v = line.partition("=")
            pin[k.strip()] = v.strip()
image = build / "rtos.bin"
chip_8821c = cfg.get("WIFI_CHIP_8821C") == "1"
fw_name = ("rtw8821c_fw.bin" if chip_8821c else "rtw8822b_fw.bin") \
    if cfg.get("CASE_USES_FIRMWARE") == "1" else None
fw_path = root / "external/firmware/rtw88" / fw_name if fw_name else None
data = {
    "schema": 1,
    "profile": profile,
    "config_hash": cfg.get("CONFIG_HASH") or json.loads(manifest.read_text())["config_hash"],
    "line": "rtl8189fs" if cfg.get("WLAN_LINE_RTL8189FS") == "1" else "rtw88",
    "backend": "sdio" if cfg.get("WLAN_LINE_RTL8189FS") == "1" else
               ("cherryusb" if cfg.get("BACKEND_CHERRYUSB") == "1" else "libusb"),
    "case": cfg.get("CASE_APP"),
    "bsp_profile": cfg.get("BSP_PROFILE"),
    "pins": {
        "bsp_cherryusb": pin.get("cherryusb"),
        "bsp_lwip": pin.get("lwip"),
        "bsp_platform": pin.get("reference-platform"),
    },
    "tracked": {
        "linux_wireless": "in-tree (provenance b98a1dfd4661670b9e16d9c74da43e0389ef7e62)",
        "linuxkpi": "in-tree",
    },
    "firmware_name": fw_name,
    "firmware_sha256": hashlib.sha256(fw_path.read_bytes()).hexdigest()
    if fw_path is not None and fw_path.is_file() else None,
    "image": {
        "sha256": hashlib.sha256(image.read_bytes()).hexdigest(),
        "bytes": image.stat().st_size,
    },
}
out = build / "image-manifest.json"
out.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n")
print(f"image: {image} ({data['image']['bytes']} bytes)")
print(f"image-manifest: {out}")
PY
