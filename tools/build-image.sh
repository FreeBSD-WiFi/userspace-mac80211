#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Final wifi image: BSP lib first (Apache-2.0, no GPL), then the stack's KPI +
# GPL objects and the app. ADR-0003/0005: the GPL image is linked here, never
# by the BSP.
set -eu
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
BSP="${BSP:-$ROOT/..}"
PROFILE="${PROFILE:-rk3568-itx-wifi-bsp}"
# One image = one case + one arm, and both are named on the command line here
# so the run's commands.txt states exactly what was measured. APP is the case
# (wifi-join / wifi-tput / ...); POOL is the skb-pool arm (std / big), printed
# by the throughput case at boot; USBPOLL is the lost-completion seam arm
# (1 = the backend's thread-context poll is installed, 0 = the control arm);
# SOAK selects the case's two 360 s windows instead of the six 30 s ones;
# SKBQ turns on the pool queue-owner instrument (the census names the enqueue
# caller of every queue holding a live skb); LADDER swaps the phase table for
# the four-rate downlink ladder.
APP="${APP:-wifi-probe}"
# Two backend arms, one per image.  From 2026-12-11 the libusb line is the
# main line (community direction; it also measured the higher six-window
# throughput and the longer soak), so every case defaults to libusb; the direct
# CherryUSB backend is opt-in with BACKEND=cherryusb for the A/B arms.  An
# explicit BACKEND always wins, and the BSP's LIBUSB arm is derived from it so a
# half-libusb/half-direct image cannot be built by accident (libusb code in the
# BSP plus a direct adapter in the stack would link both backends into one
# image).
case "$APP" in
	*) DEF_BACKEND=libusb ;;
esac
BACKEND="${BACKEND:-$DEF_BACKEND}"
case "$BACKEND" in
	cherryusb) DEF_LIBUSB=0 ;;
	libusb)    DEF_LIBUSB=1 ;;
	*) echo "unknown BACKEND '$BACKEND': the arms are libusb and cherryusb" >&2; exit 2 ;;
esac
LIBUSB="${LIBUSB:-$DEF_LIBUSB}"
case "$BACKEND:$LIBUSB" in
	cherryusb:0|libusb:1) ;;
	*) echo "BACKEND=$BACKEND conflicts with LIBUSB=$LIBUSB (cherryusb needs LIBUSB=0, libusb needs LIBUSB=1)" >&2; exit 2 ;;
esac
STAGE_SIZE="${STAGE_SIZE:-32768}"
STAGE_SLOTS="${STAGE_SLOTS:-8}"
CHERRYUSB_SLOTS="${CHERRYUSB_SLOTS:-16}"
POOL="${POOL:-std}"
USBPOLL="${USBPOLL:-1}"
# The stuck-IN recovery arm cancels the eldest in-flight IN urb when nothing has
# completed for 700 ms.  On the direct backend that only fires for a genuinely
# stuck transfer; on the libusb line the receive urbs are ALWAYS armed and idle
# gaps (scan dwell, between TCP segments, the join handshake) exceed 700 ms all
# the time, so the arm cancels healthy RX urbs and feeds the driver zero-length
# completions (and discards their bytes): measured 2026-12-11, with the arm on
# the libusb line joined 1 of 9 cold boots; with it off the same image passed
# the six-window case on the first try.  Keep it for the direct backend, off by
# default on libusb; an explicit USBRECOVER always wins.
case "$BACKEND" in
	cherryusb) DEF_USBRECOVER=1 ;;
	libusb)    DEF_USBRECOVER=0 ;;
esac
USBRECOVER="${USBRECOVER:-$DEF_USBRECOVER}"
SOAK="${SOAK:-0}"
# The idle arm: >0 runs that many pings to the AP (PING_GAP_MS apart) instead
# of the TCP phase table.  600/200 is the empty-link control, 1800/1000 T3.1.
PINGSOAK="${PINGSOAK:-0}"
PING_GAP_MS="${PING_GAP_MS:-200}"
SKBQ="${SKBQ:-0}"
LADDER="${LADDER:-0}"
SKBHOLD="${SKBHOLD:-0}"
# The freeze-probe arm: 1 starts the independent witness and the raw-priority
# CNTP/PPI30 sampler (app) and compiles the BSP's osCriticalEnter/Exit census
# (BSP lib).  GEOCHK wraps the pool geometry entry points at link time so the
# first refused object's fields/caller RA are printed; external/linuxkpi is
# not modified by either arm.
FREEZE="${FREEZE:-0}"
GEOCHK="${GEOCHK:-0}"
# The RX-park witness arm (F7c): 1 makes the throughput case print the engine's
# per-endpoint handoff state and the xHCI controller view when the receive
# byte counter stops while an IN transfer stays armed.  Diagnostic only.
STALLSNAP="${STALLSNAP:-0}"
# The drain-priority arm (F7d): 0 keeps the engine's drain band; 1..7 sets the
# linuxkpi USB completion thread's CMSIS band (band*8) before it starts.  The
# band is a runtime knob; the image only carries the call site and the value.
DRAINBAND="${DRAINBAND:-0}"
# The libusb seam-entry arm: 1 compiles the backend's in-critical-section /
# duration census and link-wraps lkpi_spin_lock (caller RA) and the rtw88 C2H
# handler (skb/offset pre-check).  Diagnostic only; the data path is unchanged.
SEAM="${SEAM:-0}"
TXAUDIT="${TXAUDIT:-0}"
USBOBS="${USBOBS:-0}"
# The soak arm's uplink window is one continuous 360 s client, so the BSP's
# lwiperf client leg has to be given a ceiling at least that long; the six 30 s
# windows keep the 30 s arm. It is a build lever of the BSP lib (NET_CFLAGS,
# in its flag stamp), hence the separate make variable.
if [ "$SOAK" = 1 ]; then
	LWIPERF_CLIENT_SEC="${LWIPERF_CLIENT_SEC:-360}"
else
	LWIPERF_CLIENT_SEC="${LWIPERF_CLIENT_SEC:-30}"
fi

make -C "$BSP" PROFILE="$PROFILE" LWIPERF_CLIENT_SEC="$LWIPERF_CLIENT_SEC" \
	FREEZE="$FREEZE" LIBUSB="$LIBUSB" lib
make -C "$ROOT" APP="$APP" POOL="$POOL" USBPOLL="$USBPOLL" \
	USBRECOVER="$USBRECOVER" SOAK="$SOAK" SKBQ="$SKBQ" LADDER="$LADDER" \
	PINGSOAK="$PINGSOAK" PING_GAP_MS="$PING_GAP_MS" \
	SKBHOLD="$SKBHOLD" FREEZE="$FREEZE" GEOCHK="$GEOCHK" SEAM="$SEAM" \
	STALLSNAP="$STALLSNAP" DRAINBAND="$DRAINBAND" \
	TXAUDIT="$TXAUDIT" USBOBS="$USBOBS" BACKEND="$BACKEND" \
	STAGE_SIZE="$STAGE_SIZE" STAGE_SLOTS="$STAGE_SLOTS" \
	CHERRYUSB_SLOTS="$CHERRYUSB_SLOTS" image
printf 'image: %s (%s bytes) app=%s backend=%s libusb=%s stage=%sx%s chu_slots=%s pool=%s usbpoll=%s usbrecover=%s soak=%s skbq=%s ladder=%s pingsoak=%s ping_gap_ms=%s skbhold=%s freeze=%s geochk=%s seam=%s txaudit=%s usbobs=%s stallsnap=%s drainband=%s lwiperf_client=%ss\n' \
	"$ROOT/build/rtos.bin" "$(stat -c '%s' "$ROOT/build/rtos.bin")" \
	"$APP" "$BACKEND" "$LIBUSB" "$STAGE_SIZE" "$STAGE_SLOTS" \
	"$CHERRYUSB_SLOTS" "$POOL" "$USBPOLL" "$USBRECOVER" "$SOAK" \
	"$SKBQ" "$LADDER" "$PINGSOAK" "$PING_GAP_MS" "$SKBHOLD" "$FREEZE" \
	"$GEOCHK" "$SEAM" "$TXAUDIT" "$USBOBS" "$STALLSNAP" "$DRAINBAND" \
	"$LWIPERF_CLIENT_SEC"
PROFILE="$PROFILE" "$ROOT/tools/check-image.sh"
