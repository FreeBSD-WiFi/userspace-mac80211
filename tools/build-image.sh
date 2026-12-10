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
POOL="${POOL:-std}"
USBPOLL="${USBPOLL:-1}"
USBRECOVER="${USBRECOVER:-1}"
SOAK="${SOAK:-0}"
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
	FREEZE="$FREEZE" lib
make -C "$ROOT" APP="$APP" POOL="$POOL" USBPOLL="$USBPOLL" \
	USBRECOVER="$USBRECOVER" SOAK="$SOAK" SKBQ="$SKBQ" LADDER="$LADDER" \
	SKBHOLD="$SKBHOLD" FREEZE="$FREEZE" GEOCHK="$GEOCHK" SEAM="$SEAM" \
	TXAUDIT="$TXAUDIT" USBOBS="$USBOBS" image
printf 'image: %s (%s bytes) app=%s pool=%s usbpoll=%s usbrecover=%s soak=%s skbq=%s ladder=%s skbhold=%s freeze=%s geochk=%s seam=%s txaudit=%s usbobs=%s lwiperf_client=%ss\n' \
	"$ROOT/build/rtos.bin" "$(stat -c '%s' "$ROOT/build/rtos.bin")" \
	"$APP" "$POOL" "$USBPOLL" "$USBRECOVER" "$SOAK" "$SKBQ" "$LADDER" \
	"$SKBHOLD" "$FREEZE" "$GEOCHK" "$SEAM" "$TXAUDIT" "$USBOBS" "$LWIPERF_CLIENT_SEC"
PROFILE="$PROFILE" "$ROOT/tools/check-image.sh"
