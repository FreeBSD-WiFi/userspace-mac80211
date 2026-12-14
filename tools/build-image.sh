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
# The late-enable variant of that watchdog (ADR-0008 forced-kill control): the
# watchdog stays off through the join handshake and the case switches it on
# after the station is up, so the cancellation exercises the kill+deliver
# handoff while the data path is live.  Diagnostic only; libusb backend only.
USBRECOVER_LATE="${USBRECOVER_LATE:-0}"
case "$USBRECOVER_LATE" in
	0) ;;
	1)
		[ "$BACKEND" = libusb ] || {
			echo "USBRECOVER_LATE=1 is the libusb backend's arm; BACKEND=$BACKEND has its own recovery" >&2
			exit 2
		} ;;
	*) echo "unknown USBRECOVER_LATE '$USBRECOVER_LATE': the arms are 0 (off) and 1 (late-enabled RX recovery)" >&2; exit 2 ;;
esac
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
# The fault-context witness arm (F10): 1 compiles board_fatal_witness() into the
# case, so the BSP's fatal handler prints the backend's slot table and URB
# transition ledger through the raw polled UART before it parks.  It is what
# made the F10 KPI list-poison fatal readable (ADR-0008); the data path is not
# changed, only written to at fault time.  Off in delivery builds.
FATALHOOK="${FATALHOOK:-0}"
case "$FATALHOOK" in
	0) ;;
	1) ;;
	*) echo "unknown FATALHOOK '$FATALHOOK': the arms are 0 (off) and 1 (fault-context witness dump)" >&2; exit 2 ;;
esac
# The libusb backend's slot/URB transition ledger (WIFI_URBLEDGER): 1 records a
# 64-entry ring of slot state transitions (SUBMIT/CB/FINISH/RELEASE/KILL/DUP)
# that the fatal witness dumps.  It answers "which state machine path put this
# transfer into the drain" after a fatal, which depth counters cannot.  Off in
# delivery builds; the recorders compile to nothing at 0.
URBLEDGER="${URBLEDGER:-0}"
case "$URBLEDGER" in
	0) ;;
	1) ;;
	*) echo "unknown URBLEDGER '$URBLEDGER': the arms are 0 (off) and 1 (64-entry slot transition ring)" >&2; exit 2 ;;
esac
# The direct (CherryUSB) backend's URB transition ledger (F10 URBPROBE): 1
# records slot ALLOC/SUBMIT/CB/DELIVER/KILL/REFUSE/DUP/RELEASE transitions into
# a 128-event ring that the fatal witness prints.  It is the CHU line's "URB
# ledger" counterpart to URBLEDGER; only meaningful with FATALHOOK=1.
URBPROBE="${URBPROBE:-0}"
case "$URBPROBE" in
	0) ;;
	1) ;;
	*) echo "unknown URBPROBE '$URBPROBE': the arms are 0 (off) and 1 (CHU URB transition ring)" >&2; exit 2 ;;
esac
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
# The CPU-scenario arm (T2 round): boot keeps the 816 MHz boot OPP, top asks
# the firmware for the 1992 MHz OPP (~1.70 GHz measured).  The app requests it
# through the BSP's cpu_freq driver and prints the measured clock; the T2 gate
# only compares same-CPU-scenario numbers.
CPUOPP="${CPUOPP:-boot}"
case "$CPUOPP" in
	boot) ;;
	top) ;;
	*) echo "unknown CPUOPP '$CPUOPP': the arms are boot and top" >&2; exit 2 ;;
esac
# The tail-bite arm's KPI engine depth (1 = single be; 2 = active TD + pending
# URB).  The boot identity line prints it; the KPI patch reads the same name.
USBINFLIGHT="${USBINFLIGHT:-1}"
# T2 BITE completion-context census (measurement arm): the BSP stamps the
# xHCI waitup entry and the libusb callback with CNTPCT; 0 keeps the delivery
# builds byte-clean of the two reads.
AIR="${AIR:-0}"
case "$AIR" in
	0) ;;
	1) ;;
	*) echo "unknown AIR '$AIR': the arms are 0 and 1" >&2; exit 2 ;;
esac
BITE="${BITE:-0}"
case "$BITE" in
	0) ;;
	1) ;;
	*) echo "unknown BITE '$BITE': the arms are 0 and 1" >&2; exit 2 ;;
esac
# 2026-12-13 diagnostic arm: STAD=1 (cfg80211 station-view first scene).
# Off by default; the delivery image reports it as 0 in its stamp.
STAD="${STAD:-0}"
case "$STAD" in
	0) ;;
	1) ;;
	*) echo "unknown STAD '$STAD': the arms are 0 and 1" >&2; exit 2 ;;
esac
# BA=1 (delivery default, ADR-0010): the station bring-up starts the TX BA
# sessions after the join.  BA=0 is the A/B control arm (single-frame
# downlink).  The lever was measured in the case in 2026-12-13 and moved into
# apps/wifi-join/wifi_sta.c for the delivery image.
BA="${BA:-1}"
case "$BA" in
	0) ;;
	1) ;;
	*) echo "unknown BA '$BA': the arms are 0 and 1" >&2; exit 2 ;;
esac
# TCPOBS=1 (T2 up-gap arm): the throughput case prints the lwIP TCP sender
# state and runs a 1 Hz RTT probe.  Off in delivery builds.
TCPOBS="${TCPOBS:-0}"
case "$TCPOBS" in
	0) ;;
	1) ;;
	*) echo "unknown TCPOBS '$TCPOBS': the arms are 0 and 1" >&2; exit 2 ;;
esac
# MON=1 keeps the 2 s observer task (diagnostic); MON=0 is the delivery default
# (the observer crashed 2 of 3 delivery boots in _svfprintf_r, 2026-12-13).
MON="${MON:-1}"
case "$MON" in
	0) ;;
	1) ;;
	*) echo "unknown MON '$MON': the arms are 0 and 1" >&2; exit 2 ;;
esac
# Dedicated build directories are the norm for arms; the lab PSK is a shared
# build input under the repo's build/ (never tracked), not per-arm.
BUILD="${BUILD:-$ROOT/build}"
STA_PSK_FILE="${STA_PSK_FILE:-$ROOT/build/sta_psk}"

NETBUF="${NETBUF:-std}"
# The staging-block alignment (F10's phantom-TD fix): 32768 keeps a 32 KB
# receive staging block from crossing a 64 KB TD boundary; 64 is the
# historical A/B arm.  The delivery images must carry 32768.
TDALIGN="${TDALIGN:-32768}"
case "$TDALIGN" in
	64) ;;
	32768) ;;
	*) echo "unknown TDALIGN '$TDALIGN': the arms are 64 and 32768" >&2; exit 2 ;;
esac
case "$NETBUF" in
	std) ;;
	big) ;;
	xl) ;;
	*) echo "unknown NETBUF '$NETBUF': the arms are std (128K), big (256K) and xl (snd 512K)" >&2; exit 2 ;;
esac
make -C "$BSP" PROFILE="$PROFILE" LWIPERF_CLIENT_SEC="$LWIPERF_CLIENT_SEC" \
	NETBUF="$NETBUF" FREEZE="$FREEZE" LIBUSB="$LIBUSB" BITE="$BITE" lib
# The BSP make above built itself into this arm's BUILD directory (BUILD is in
# the environment), so link THAT lib and its flag file: the stack Makefile's
# default points at the BSP's shared build/, which is a stale arm's bytes.
make -C "$ROOT" BUILD="$BUILD" BSP_FLAGS="$BUILD/bsp-flags.mk" \
	STA_PSK_FILE="$STA_PSK_FILE" \
	LWIPERF_CLIENT_SEC="$LWIPERF_CLIENT_SEC" \
	APP="$APP" POOL="$POOL" USBPOLL="$USBPOLL" \
	USBRECOVER="$USBRECOVER" USBRECOVER_LATE="$USBRECOVER_LATE" \
	SOAK="$SOAK" SKBQ="$SKBQ" LADDER="$LADDER" \
	PINGSOAK="$PINGSOAK" PING_GAP_MS="$PING_GAP_MS" \
	SKBHOLD="$SKBHOLD" FREEZE="$FREEZE" GEOCHK="$GEOCHK" SEAM="$SEAM" \
	STALLSNAP="$STALLSNAP" DRAINBAND="$DRAINBAND" \
	FATALHOOK="$FATALHOOK" URBLEDGER="$URBLEDGER" URBPROBE="$URBPROBE" \
	TXAUDIT="$TXAUDIT" USBOBS="$USBOBS" BACKEND="$BACKEND" \
	CPUOPP="$CPUOPP" USBINFLIGHT="$USBINFLIGHT" TDALIGN="$TDALIGN" BITE="$BITE" AIR="$AIR" \
	STAD="$STAD" BA="$BA" TCPOBS="$TCPOBS" MON="$MON" \
	STAGE_SIZE="$STAGE_SIZE" STAGE_SLOTS="$STAGE_SLOTS" \
	CHERRYUSB_SLOTS="$CHERRYUSB_SLOTS" image
# The soak arm's uplink must be the phase's full window: a BSP lwiperf leg
# built for 30 s would end the 360 s window at 30 s (the F10 delivery did
# exactly that).  The BSP flag stamp is the authority; fail loudly instead of
# producing an image whose up window is a third of the phase.
if [ "$SOAK" = 1 ] && ! grep -q 'LWIPERF_CLIENT_DURATION_S=' "$BUILD/flags.stamp" 2>/dev/null; then
	echo "warning: cannot verify the BSP lwiperf client duration in $BUILD/flags.stamp" >&2
fi
printf 'image: %s (%s bytes) app=%s backend=%s libusb=%s stage=%sx%s chu_slots=%s pool=%s usbpoll=%s usbrecover=%s usbrecover_late=%s soak=%s skbq=%s ladder=%s pingsoak=%s ping_gap_ms=%s skbhold=%s freeze=%s geochk=%s seam=%s txaudit=%s usbobs=%s stallsnap=%s drainband=%s fatalhook=%s urbledger=%s urbprobe=%s lwiperf_client=%ss cpuopp=%s usbinflight=%s netbuf=%s tdalign=%s bite=%s air=%s stad=%s ba=%s tcpoobs=%s mon=%s build=%s\n' \
	"$BUILD/rtos.bin" "$(stat -c '%s' "$BUILD/rtos.bin")" \
	"$APP" "$BACKEND" "$LIBUSB" "$STAGE_SIZE" "$STAGE_SLOTS" \
	"$CHERRYUSB_SLOTS" "$POOL" "$USBPOLL" "$USBRECOVER" "$USBRECOVER_LATE" "$SOAK" \
	"$SKBQ" "$LADDER" "$PINGSOAK" "$PING_GAP_MS" "$SKBHOLD" "$FREEZE" \
	"$GEOCHK" "$SEAM" "$TXAUDIT" "$USBOBS" "$STALLSNAP" "$DRAINBAND" \
	"$FATALHOOK" "$URBLEDGER" "$URBPROBE" \
	"$LWIPERF_CLIENT_SEC" "$CPUOPP" "$USBINFLIGHT" "$NETBUF" "$TDALIGN" "$BITE" "$AIR" "$STAD" "$BA" "$TCPOBS" "$MON" "$BUILD"
ELF="$BUILD/rtos.elf" BIN="$BUILD/rtos.bin" PROFILE="$PROFILE" \
	"$ROOT/tools/check-image.sh"
