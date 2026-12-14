# SPDX-License-Identifier: BSD-3-Clause
#
# wifi-stack-rtos build entry (S4, ADR-0005).
#
# Two external inputs, never committed:
#   LINUX_KERNEL_DIR  GPL stack/driver/GPL headers (default external/linux)
#   LINUXKPI_DIR      BSD-3 LinuxKPI compatibility layer (default external/linuxkpi)
#   LINUXKPI_GPL_DIR  the 18 used-surface GPL headers whose text differs from
#                     Linux (default external/linuxkpi-gpl)
#
# Targets:
#   make fetch     materialize the two pinned trees + firmware
#   make kpi       compile the BSD KPI bodies into build/kpi/liblinuxkpi.a
#   make check     license/manifest/pin gates (no compile)
#   make clean
#
# The GPL stack/driver compile and the final image link land in Phase 3/4; this
# file deliberately stops at the KPI so the boundary is testable first.

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BSP ?= $(ROOT)/..
BSP_FLAGS ?= $(BSP)/build/bsp-flags.mk
-include $(BSP_FLAGS)
LINUX_KERNEL_DIR ?= $(ROOT)/external/linux
LINUXKPI_DIR ?= $(ROOT)/external/linuxkpi
LINUXKPI_GPL_DIR ?= $(ROOT)/external/linuxkpi-gpl
LINUX := $(LINUX_KERNEL_DIR)
BUILD ?= $(ROOT)/build
OBJ := $(BUILD)/kpi/obj
PORT_OBJ := $(BUILD)/kpi/port-obj
GEN := $(BUILD)/gen
CONFIG_H := $(GEN)/generated/autoconf.h
GPL_OBJ := $(BUILD)/gpl/obj

CC := aarch64-none-elf-gcc
LD := aarch64-none-elf-ld
AR := aarch64-none-elf-ar
OBJCOPY := aarch64-none-elf-objcopy
OPT ?= -O2

# --- USB backend arm ---------------------------------------------------------
#
# Two implementations of the linuxkpi USB seam live in this repository:
#   libusb    the BSP's libusb adapter (ports/libusb, the legacy path);
#   cherryusb the direct CherryUSB adapter + wlan class hook
#             (ports/usb-cherryusb, the throughput path).
# The arm decides which port sources are compiled, which include paths are
# visible and which closure manifest is expected; it rides on COMMON so every
# KPI/GPL/app TU and the flag stamp agree on it.
BACKEND ?= libusb
ifeq ($(BACKEND),cherryusb)
BACKEND_CHERRYUSB := 1
BACKEND_INC := \
	-I$(ROOT)/ports/usb-cherryusb \
	-I$(BSP)/cherryusb/core \
	-I$(BSP)/cherryusb/common \
	-I$(BSP)/cherryusb/class/hub \
	-I$(BSP)/cherryusb/osal \
	-I$(BSP)/cherryusb/port/xhci \
	-I$(BSP)/cherryusb/port/ehci \
	-I$(BSP)/platform/board/rk3568-itx/usb
BACKEND_DEFS = -DWIFI_BACKEND_CHERRYUSB=1 -DCONFIG_USBHOST_NO_LIBUSB=1 \
	-DCONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE=$(STAGE_SIZE) \
	-DCONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS=$(STAGE_SLOTS) \
	-DCONFIG_LKPI_USB_CHERRYUSB_SLOTS=$(CHERRYUSB_SLOTS)
BACKEND_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow.cherryusb
else ifeq ($(BACKEND),libusb)
BACKEND_CHERRYUSB := 0
BACKEND_INC := -I$(ROOT)/ports/libusb -I$(BSP)/cherryusb/platform/libusb
BACKEND_DEFS := -DWIFI_BACKEND_CHERRYUSB=0 -DCONFIG_USBHOST_LIBUSB=1
BACKEND_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow
else
$(error unknown BACKEND '$(BACKEND)': the arms are libusb and cherryusb)
endif

# The direct backend's transfer geometry. The ceiling is the driver's widest
# single transfer (RTW_USB_MAX_RECVBUF_SZ=32768); the adapter refuses anything
# larger and reports it once, so a geometry mistake cannot silently stall RX.
# The slots are the adapter's own pools; 16 transfer slots cover the engine's
# one-deep endpoints plus the synchronous lane.
STAGE_SIZE ?= 32768
STAGE_SLOTS ?= 8
CHERRYUSB_SLOTS ?= 16

KPI_SRCS := \
	linuxkpi_core.c \
	linuxkpi_compat.c \
	linuxkpi_osdep.c \
	linuxkpi_netdev.c \
	linuxkpi_platform_target.c \
	linuxkpi_containers.c \
	linuxkpi_device.c \
	linuxkpi_rfkill.c \
	linuxkpi_netlink.c \
	linuxkpi_util.c \
	linuxkpi_params.c \
	linuxkpi_crypto.c \
	linuxkpi_ccm.c \
	lkpi_census.c \
	lkpi_rxtrace.c \
	lkpi_tcp_trace.c \
	fw_registry.c \
	net_egress.c \
	skbuff/skbuff_pool.c \
	bus/usb.c \
	linuxkpi_nl80211_probe.c

KPI_OBJS := $(addprefix $(OBJ)/,$(KPI_SRCS:.c=.o))

PORT_SRCS := \
	ports/freertos/freertos_hooks.c \
	ports/freertos/board_clock.c
ifeq ($(BACKEND),cherryusb)
PORT_SRCS += \
	ports/usb-cherryusb/adapter.c \
	ports/usb-cherryusb/lkpi_usbh_class.c
else
PORT_SRCS += \
	ports/libusb/lkpi_usb_libusb.c \
	ports/libusb/lkpi_usbh_libusb.c
endif

PORT_OBJS := $(addprefix $(PORT_OBJ)/,$(PORT_SRCS:ports/%.c=%.o))
KPI_LIB := $(BUILD)/kpi/liblinuxkpi.a

GPL_MANIFEST := $(ROOT)/manifests/linux-b98a1dfd.sources
GPL_SRCS := $(shell sed -e 's/#.*//' -e 's/[[:space:]]*$$//' $(GPL_MANIFEST) | grep -v '^$$')
GPL_OBJS := $(addprefix $(GPL_OBJ)/,$(GPL_SRCS:.c=.o))
GPL_LIB := $(BUILD)/gpl/libwifi-gpl.a

# The skb pool geometry is a named arm, not an ad-hoc flag: `POOL=std` is the
# bring-up build (the upstream header defaults, 48/48/32) and `POOL=big` the
# throughput arm (128/64/64, the geometry the sibling line's verified arms
# used). Every KPI/GPL/app TU must see the same values, so they ride on COMMON;
# the throughput case prints them at boot, which puts the arm's identity in the
# transcript instead of in a shell history.
# T2 AIR=1 arm: the tx/rx status MCS/A-MPDU census.  The tx seam is a counter
# read in the existing wrapper; the rx seam adds --wrap=ieee80211_rx_irqsafe
# (a call per received frame), so it is an observation arm only.
AIR ?= 0
ifeq ($(AIR),1)
AIR_DEFS := -DWIFI_AIR=1
AIR_LDFLAGS := -Wl,--wrap=ieee80211_rx_irqsafe
else ifeq ($(AIR),0)
AIR_DEFS := -DWIFI_AIR=0
AIR_LDFLAGS :=
else
$(error unknown AIR '$(AIR)': the arms are 0 and 1)
endif

# 2026-12-13 diagnostic arm (T2 air attribution), off in delivery builds:
# STAD=1 prints the cfg80211 station-view first scene (the -2 probe).
STAD ?= 0
ifeq ($(STAD),1)
STAD_DEFS := -DWIFI_STAD=1
else ifeq ($(STAD),0)
STAD_DEFS := -DWIFI_STAD=0
else
$(error unknown STAD '$(STAD)': the arms are 0 and 1)
endif

# BA=1 (the delivery default, ADR-0010): the station bring-up in
# apps/wifi-join/wifi_sta.c starts the TX BA sessions for TIDs 0..7 right
# after the join.  The lever was measured in the case first (2026-12-13:
# downlink 44.10 -> 70-76 Mbit/s, AP per-TID enable=1); it now lives in the
# delivery layer.  BA=0 is the A/B control arm and must show the downlink
# fall back to the single-frame shape.
BA ?= 1
ifeq ($(BA),1)
BA_DEFS := -DWIFI_BA=1
else ifeq ($(BA),0)
BA_DEFS := -DWIFI_BA=0
else
$(error unknown BA '$(BA)': the arms are 0 and 1)
endif

# TCPOBS=1 (T2 up-gap arm, 2026-12-13, off in delivery builds): the throughput
# case snapshots the active lwIP TCP PCBs at the phase boundaries and every
# 10 s, and runs a 1 Hz ICMP RTT probe on the same air path.  Observation
# only; 0 keeps the delivery image free of the tcpip core lock and the probe
# traffic.
TCPOBS ?= 0
ifeq ($(TCPOBS),1)
TCPOBS_DEFS := -DWIFI_TCPOBS=1
else ifeq ($(TCPOBS),0)
TCPOBS_DEFS := -DWIFI_TCPOBS=0
else
$(error unknown TCPOBS '$(TCPOBS)': the arms are 0 and 1)
endif

# MON=1 keeps the 2 s periodic observer task (diagnostic timelines); MON=0 is
# the delivery default after the 2026-12-13 delivery arm lost 2 of 3 boots to
# the observer's _svfprintf_r crash.  The verdict data (phase censuses) is
# printed by the case's own thread in both arms.
MON ?= 1
ifeq ($(MON),1)
MON_DEFS := -DWIFI_MON=1
else ifeq ($(MON),0)
MON_DEFS := -DWIFI_MON=0
else
$(error unknown MON '$(MON)': the arms are 0 and 1)
endif

POOL ?= std
ifeq ($(POOL),std)
POOL_DEFS := -DCONFIG_LKPI_SKB_POOL_NUM=48 \
	-DCONFIG_LKPI_SKB_DATA_POOL_NUM=48 \
	-DCONFIG_LKPI_SKB_HEAP_HDR_MAX=32
else ifeq ($(POOL),big)
POOL_DEFS := -DCONFIG_LKPI_SKB_POOL_NUM=128 \
	-DCONFIG_LKPI_SKB_DATA_POOL_NUM=64 \
	-DCONFIG_LKPI_SKB_HEAP_HDR_MAX=64
else
$(error unknown POOL '$(POOL)': the arms are std (48/48/32) and big (128/64/64))
endif

# Two more named arms, not ad-hoc flags.  USBPOLL is the lost-completion
# compensation: 1 installs the backend's thread-context poll (the seam the
# engine's 20 ms outstanding-transfer fallback calls), 0 is the control arm
# that keeps the seam NULL and therefore has no recovery from a completion
# interrupt the controller never delivered.  SOAK only changes the throughput
# case's phase table: 1 = two 360 s windows (downlink then uplink), 0 = the
# six 30 s windows.  Both ride on the flag stamp so a change rebuilds the
# world instead of mixing objects from two arms.
USBPOLL ?= 1
ifeq ($(filter $(USBPOLL),0 1),)
$(error unknown USBPOLL '$(USBPOLL)': the arms are 0 (seam off) and 1 (seam on))
endif
SOAK ?= 0
# The uplink lwiperf client's own duration (seconds).  The BSP passes its copy
# as -DLWIPERF_CLIENT_DURATION_S for its own net build, but the app's TU is
# built here: without this the 360 s soak uplink client still stopped at the
# lwipopts.h default of 30 s (2026-12-13 final5 n1 INVALID).
LWIPERF_CLIENT_SEC ?= 30
ifeq ($(filter $(SOAK),0 1),)
$(error unknown SOAK '$(SOAK)': the arms are 0 (six 30 s windows) and 1 (two 360 s windows))
endif
# The idle arm: >0 replaces the TCP phase table with that many pings to the AP,
# one every PING_GAP_MS ms.  600/200 is the board-test-ops "empty link, 120 s"
# control; 1800/1000 is the T3.1 30 min shape.  It is a case shape, not a data
# path change, and rides on the flag stamp like SOAK/LADDER.
PINGSOAK ?= 0
PING_GAP_MS ?= 200
# The CPU-scenario arm (T2 round): boot keeps the SoC's 816 MHz boot OPP, top
# asks the board firmware for the 1992 MHz OPP (the network image's E0_cpu
# recipe; measured ~1.70 GHz).  The T2 ratio is only judged against the Linux
# GT in the same CPU scenario, so this is part of the measurement identity and
# rides on the flag stamp.  The app requests the clock itself through the BSP
# cpu_freq driver and prints boot/request/readback/measured before any radio
# work starts.
CPUOPP ?= boot
ifeq ($(CPUOPP),boot)
WIFI_CPU_HZ := 0
else ifeq ($(CPUOPP),top)
WIFI_CPU_HZ := 1992000000
else
$(error unknown CPUOPP '$(CPUOPP)': the arms are boot (816 MHz OPP) and top (1992 MHz request))
endif
# The KPI USB engine's per-endpoint software depth arm (T2 tail-bite):
# 1 = the old single-be path, 2 = one active TD + one pending URB.  The KPI
# engine patch reads the same number (LKPI_USB_EP_DEPTH); the app prints it in
# the boot identity line.
USBINFLIGHT ?= 1
ifeq ($(filter $(USBINFLIGHT),1 2),)
$(error unknown USBINFLIGHT '$(USBINFLIGHT)': the arms are 1 (single be) and 2 (active + pending))
endif
# The external linuxkpi face carries this repository's recorded patch series
# (patches/linuxkpi/, applied to the pinned extraction by
# tools/apply-linuxkpi-patches.sh).  The tree is gitignored and materialized
# from the pin, so the series is applied before any KPI translation unit
# compiles: `make fetch` + `make image` is reproducible on a fresh tree.  The
# script is idempotent, so an already-patched tree costs one dry-run check.
LINUXKPI_PATCHES := $(wildcard $(ROOT)/patches/linuxkpi/*.patch)
ifneq ($(strip $(LINUXKPI_PATCHES)),)
KPI_PATCH_ORDER := | linuxkpi-patches
.PHONY: linuxkpi-patches
linuxkpi-patches:
	@$(ROOT)/tools/apply-linuxkpi-patches.sh apply
else
KPI_PATCH_ORDER :=
endif
# The bounded receive-endpoint recovery that rides on the poll seam: 1 hands a
# receive urb armed past the recovery window to the HCD's cancel (stop endpoint
# + set tr dequeue + doorbell) and reports it to the driver as a zero-length
# short packet, so a receive path whose endpoint view has drifted re-arms
# instead of hanging.  0 is the seam without recovery.
USBRECOVER ?= 1
ifeq ($(filter $(USBRECOVER),0 1),)
$(error unknown USBRECOVER '$(USBRECOVER)': the arms are 0 (no recovery) and 1 (recover a stuck IN urb))
endif
# The late-enable arm for that same watchdog (ADR-0008 forced-kill control):
# 1 compiles the watchdog with a runtime switch and exposes the setter, so the
# case can turn it on after the station is up instead of during the join
# handshake (the always-on arm cancelled healthy receive urbs there: 1/9 cold
# boots joined).  Diagnostic only; delivery builds keep it 0.
USBRECOVER_LATE ?= 0
ifeq ($(filter $(USBRECOVER_LATE),0 1),)
$(error unknown USBRECOVER_LATE '$(USBRECOVER_LATE)': the arms are 0 (off) and 1 (late-enabled RX recovery))
endif
ifeq ($(USBRECOVER_LATE),1)
ifeq ($(BACKEND),cherryusb)
$(error USBRECOVER_LATE=1 is the libusb backend's arm; the direct backend keeps its own recovery)
endif
USBRECOVER_LATE_DEFS := -DWIFI_USBRECOVER_LATE=1
else
USBRECOVER_LATE_DEFS :=
endif
# The pool-holder census arm: 1 turns on the LinuxKPI face's queue-owner
# diagnostic (CONFIG_LKPI_SKBQ_DIAG), so `census skbq` can name the enqueue
# caller of every queue that holds a live skb. It is an instrument arm, not a
# behaviour change; the hot path grows one return-address lookup per queue op.
SKBQ ?= 0
ifeq ($(filter $(SKBQ),0 1),)
$(error unknown SKBQ '$(SKBQ)': the arms are 0 (census only) and 1 (owner identity on))
endif
# The rate-ladder arm: 1 replaces the throughput case's phase table with four
# 90 s downlink windows the peer drives at 2/5/10/20 Mbit/s.  It answers "is
# there a rate where the data plane stays up" without touching the driver.
LADDER ?= 0
ifeq ($(filter $(LADDER),0 1),)
$(error unknown LADDER '$(LADDER)': the arms are 0 (S5 phase table) and 1 (four-rate ladder))
endif
# The holder-identity arm: 1 wraps the pool's allocation entry points so the
# case can say which call site is holding the live objects that are parked on
# no queue.  Diagnostic only; it must be off for a measured arm.
SKBHOLD ?= 0
ifeq ($(filter $(SKBHOLD),0 1),)
$(error unknown SKBHOLD '$(SKBHOLD)': the arms are 0 (no holder table) and 1 (wrap the allocator))
endif
ifeq ($(SKBHOLD),1)
SKBHOLD_LDFLAGS := -Wl,--wrap=lkpi_skb_alloc -Wl,--wrap=lkpi_dev_alloc_skb \
	-Wl,--wrap=__netdev_alloc_skb -Wl,--wrap=skb_clone \
	-Wl,--wrap=lkpi_skb_free
else
SKBHOLD_LDFLAGS :=
endif
# The stability witness arm: 1 wraps osMemoryAlloc/osMemoryFree to record a
# DAIF 1->0 transition inside osCriticalEnter, and completes the holder ledger
# (skb_copy_expand allocations, queue-purge frees) so the TX head's ownership
# chain is not missing.  It is an instrument, not a behaviour change, and it
# needs the holder/geometry arms whose tables it reports into.
STAB ?= 0
ifeq ($(filter $(STAB),0 1),)
$(error unknown STAB '$(STAB)': the arms are 0 (off) and 1 (unmask witness + TX watch))
endif
ifeq ($(STAB),1)
ifeq ($(SKBHOLD),0)
$(error STAB=1 needs SKBHOLD=1 (the watch reports into the holder ledger))
endif
ifeq ($(GEOCHK),0)
$(error STAB=1 needs GEOCHK=1 (the watch report is printed from the GEO first site))
endif
ifeq ($(FREEZE),0)
$(error STAB=1 needs FREEZE=1 (os_crit_nest is the in-section witness))
endif
STAB_DEFS := -DWIFI_STAB=1
STAB_LDFLAGS := -Wl,--wrap=osMemoryAlloc -Wl,--wrap=osMemoryFree \
	-Wl,--wrap=skb_copy_expand -Wl,--wrap=lkpi_skb_queue_purge \
	-Wl,--wrap=pskb_expand_head
else
STAB_DEFS :=
STAB_LDFLAGS :=
endif
# The freeze-probe arm: 1 starts the independent witness and the raw-priority
# CNTP/PPI30 sampler, and compiles the BSP's osCriticalEnter/Exit census.  It
# is diagnostic only; the delivery/soak arm keeps it 0.
FREEZE ?= 0
ifeq ($(filter $(FREEZE),0 1),)
$(error unknown FREEZE '$(FREEZE)': the arms are 0 (off) and 1 (witness + PPI30 + os_crit census))
endif
# The RX-park witness arm (F7c): 1 arms the throughput case's downlink
# watchdog; when the receive byte counter stops moving while an IN transfer is
# still armed for three seconds, the case prints the engine's per-endpoint
# handoff state and asks the BSP for the xHCI controller view (armed TD,
# endpoint context, event ring).  Diagnostic only; it never touches the path.
STALLSNAP ?= 0
ifeq ($(filter $(STALLSNAP),0 1),)
$(error unknown STALLSNAP '$(STALLSNAP)': the arms are 0 (off) and 1 (RX-park witness))
endif
# The libusb URB ledger arm: 1 compiles the backend's 64-entry per-slot
# transition ring (SUBMIT/CB/FINISH/RELEASE/KILL/DUP/ZLP) that makes the F9
# contradiction - engine says in_flight=1 while the backend says active_in=0 -
# auditable from the transcript instead of from counters sampled seconds
# apart.  It is an observation arm: no data-path decision reads it, and 0 (the
# delivery default) compiles every recorder call to nothing.
URBLEDGER ?= 0
ifeq ($(filter $(URBLEDGER),0 1),)
$(error unknown URBLEDGER '$(URBLEDGER)': the arms are 0 (recorders compile out) and 1 (64-entry slot transition ring))
endif
ifeq ($(URBLEDGER),1)
URBLEDGER_DEFS := -DWIFI_URBLEDGER=1
else
URBLEDGER_DEFS :=
endif
# The active controller discriminator (F10): at one stall per phase the case
# asks the xHCI port to issue Stop Endpoint on the armed TD.  A transfer event
# after the command means the controller had fetched the TD (the device is not
# draining it); silence means the TD never reached the fetch stage.  It writes
# a controller command, so it is a probe arm with its own image, never part of
# the passive witness.
STOPPROBE ?= 0
ifeq ($(filter $(STOPPROBE),0 1),)
$(error unknown STOPPROBE '$(STOPPROBE)': the arms are 0 (passive witness) and 1 (one Stop Endpoint probe per stall))
endif
ifeq ($(STOPPROBE),1)
STOPPROBE_DEFS := -DWIFI_STOPPROBE=1
else
STOPPROBE_DEFS :=
endif
# The scheduler witness (F10): the case starts the 100 Hz PPI30 sampler's
# current-task histogram for the duration of each detected stall, so "the
# drain thread never ran" can be told from "the endpoint had no completion".
# Needs FREEZE=1 (the sampler is the freeze probe's PPI timer); the F10 I0/I1
# images set FREEZE=1 SCHEDOBS=1.
SCHEDOBS ?= 0
ifeq ($(filter $(SCHEDOBS),0 1),)
$(error unknown SCHEDOBS '$(SCHEDOBS)': the arms are 0 (off) and 1 (per-stall current-task histogram))
endif
ifeq ($(SCHEDOBS),1)
ifeq ($(FREEZE),0)
$(error SCHEDOBS=1 needs FREEZE=1 (the sampler runs on the freeze probe's PPI timer))
endif
SCHEDOBS_DEFS := -DWIFI_SCHEDOBS=1
else
SCHEDOBS_DEFS :=
endif
# The staging-block alignment arm (F10): the xHCI port chunks one TD at 64 KB
# TRB boundaries, so a 32 KB receive staging block that crosses one becomes a
# two-TRB TD; the device's short packet ends the TD in the first TRB and the
# leftover TRB is fetched as a phantom TD whose completion is dropped.  32768
# removes that shape (a 32 KB block at 0/32K modulo 64K cannot cross); 64 is
# the historical behaviour and the A/B baseline.
TDALIGN ?= 64
ifeq ($(filter $(TDALIGN),64 32768),)
$(error unknown TDALIGN '$(TDALIGN)': the arms are 64 (historical staging alignment) and 32768 (never cross a 64 KB TD boundary))
endif
TDALIGN_DEFS := -DLKPI_USB_TD_ALIGN=$(TDALIGN)U
# The fault-context witness (F10): apps/wifi-tput/main.c defines the strong
# board_fatal_witness() the BSP's fatal reporter calls weakly.  It prints the
# libusb slot table (raw, no mutex) and the last 16 ledger transitions through
# the raw polled UART, so the KPI list-poison fatal has a first site on the
# console instead of a parked board.  libusb backend only (the CHU ledger is a
# separate future hook).
# The direct backend's URB transition ledger (F10 fatal first site): the
# CHU adapter records slot ALLOC/SUBMIT/CB/DELIVER/KILL/REFUSE/DUP/RELEASE
# transitions into a 128-event ring, and the fatal hook prints the newest
# ones plus a lock-free slot read from the fault context.  The libusb
# backend has its own URBLEDGER ring.
URBPROBE ?= 0
ifeq ($(filter $(URBPROBE),0 1),)
$(error unknown URBPROBE '$(URBPROBE)': the arms are 0 (off) and 1 (CHU URB transition ring))
endif
ifeq ($(URBPROBE),1)
URBPROBE_DEFS := -DWIFI_URBPROBE=1
else
URBPROBE_DEFS :=
endif
FATALHOOK ?= 0
ifeq ($(filter $(FATALHOOK),0 1),)
$(error unknown FATALHOOK '$(FATALHOOK)': the arms are 0 (off) and 1 (fault-context witness dump))
endif
ifeq ($(FATALHOOK),1)
FATALHOOK_DEFS := -DWIFI_FATAL_WITNESS=1
else
FATALHOOK_DEFS :=
endif
# The drain-priority arm (F7d): the linuxkpi USB engine delivers driver
# completions (including rtw88's receive re-arm) from its drain thread.  That
# thread's band is a runtime knob; this arm sets it before the engine starts
# so one boot can compare "the completion thread is below the TCP/IP thread"
# against a delivery image that lifts it.  0 = engine default.
DRAINBAND ?= 0
ifeq ($(filter $(DRAINBAND),0 1 2 3 4 5 6 7),)
$(error unknown DRAINBAND '$(DRAINBAND)': the bands are 0 (delivery default) and 1..7)
endif
ifeq ($(DRAINBAND),0)
DRAINBAND_DEFS :=
else
DRAINBAND_DEFS := -DWIFI_USB_DRAIN_BAND=$(DRAINBAND)
endif
# The geometry-op pre-state probe: 1 wraps the three pool geometry entry points
# so the first refused object's gen/fields/caller RA are printed before the
# KPI's own refusal line.  Link-time wrap: external/linuxkpi is not modified.
GEOCHK ?= 0
ifeq ($(filter $(GEOCHK),0 1),)
$(error unknown GEOCHK '$(GEOCHK)': the arms are 0 (off) and 1 (wrap put/push/reserve))
endif
ifeq ($(GEOCHK),1)
GEO_LDFLAGS := -Wl,--wrap=lkpi_skb_put -Wl,--wrap=lkpi_skb_push \
	-Wl,--wrap=lkpi_skb_reserve
else
GEO_LDFLAGS :=
endif
# The KPI queue-owner audit (CONFIG_LKPI_TXQ_AUDIT): the existing KPI hook that
# names q/skb/stale_list/prev/next/ra when an skb is enqueued on a second queue.
# NOTE: this tree's KPI face does not implement the audit's consumer hooks
# (txq_audit_op/reset/...), so the flag alone does not link; the F4 round used
# the lkpi_skb_queue_tail wrap in SEAM for the same datum.  The lever stays
# recorded for the face that grows the hooks.
TXAUDIT ?= 0
ifeq ($(filter $(TXAUDIT),0 1),)
$(error unknown TXAUDIT '$(TXAUDIT)': the arms are 0 (off) and 1 (KPI queue-owner audit))
endif
ifeq ($(TXAUDIT),1)
TXAUDIT_DEFS := -DCONFIG_LKPI_TXQ_AUDIT=1
else
TXAUDIT_DEFS :=
endif
# The libusb seam-entry arm: 1 compiles the backend's in-critical-section /
# call-duration census and duplicate-callback detector, and link-wraps the
# spinlock pairs (caller RA + wall time, both the plain and irqsave forms), the
# skb queue surgery (tail/dequeue/unlink, public and raw, with the caller RA
# and owner pre-state) and the rtw88 C2H handler (skb/offset pre-check).
# Diagnostic only; the data path is unchanged and external trees are not
# modified.
SEAM ?= 0
ifeq ($(filter $(SEAM),0 1),)
$(error unknown SEAM '$(SEAM)': the arms are 0 (off) and 1 (seam census + spin/C2H wraps))
endif
# The engine observation lever (CONFIG_LKPI_USB_OBS): the drain thread publishes
# which stage it is in and how many completions it carried, so a receive stall
# can be read as "drain parked" vs "inside a driver callback".  Diagnostic only.
USBOBS ?= 0
ifeq ($(filter $(USBOBS),0 1),)
$(error unknown USBOBS '$(USBOBS)': the arms are 0 (off) and 1 (drain stage census))
endif
ifeq ($(USBOBS),1)
USBOBS_DEFS := -DCONFIG_LKPI_USB_OBS=1
else
USBOBS_DEFS :=
endif
ifeq ($(SEAM),1)
SEAM_DEFS := -DWIFI_SEAM=1
SEAM_LDFLAGS := -Wl,--wrap=lkpi_spin_lock -Wl,--wrap=lkpi_spin_unlock \
	-Wl,--wrap=lkpi_spin_lock_irqsave -Wl,--wrap=lkpi_spin_unlock_irqrestore \
	-Wl,--wrap=lkpi_skb_queue_tail -Wl,--wrap=lkpi_skb_do_queue_tail \
	-Wl,--wrap=lkpi_skb_dequeue -Wl,--wrap=lkpi_skb_do_dequeue \
	-Wl,--wrap=lkpi_skb_unlink -Wl,--wrap=lkpi_skb_do_unlink \
	-Wl,--wrap=rtw_fw_c2h_cmd_handle
else
SEAM_DEFS :=
SEAM_LDFLAGS :=
endif

KCONTRACT := -fno-strict-aliasing -fno-strict-overflow -fno-delete-null-pointer-checks
ifeq ($(SKBQ),1)
SKBQ_DEFS := -DCONFIG_LKPI_SKBQ_DIAG=1
else
SKBQ_DEFS :=
endif
COMMON := $(OPT) -g -std=gnu11 -fms-extensions -ffreestanding -fno-builtin -fno-stack-protector \
	$(KCONTRACT) -march=armv8-a -mgeneral-regs-only -mstrict-align \
	-mno-outline-atomics -ffunction-sections -fdata-sections \
	-ffile-prefix-map=$(ROOT)=. -MMD -MP $(POOL_DEFS) $(SKBQ_DEFS) \
	$(URBLEDGER_DEFS) $(STOPPROBE_DEFS) $(TDALIGN_DEFS) $(URBPROBE_DEFS) \
	$(USBRECOVER_LATE_DEFS) \
	$(BACKEND_DEFS) \
	-include $(ROOT)/manifests/build-defs-rtos.h

# The BSD face wins; the GPL used-surface overlay fills the 18 trimmed headers;
# -idirafter lets LINUX_KERNEL_DIR supply the 58 verbatim GPL headers and the
# rest of the kernel API only when the face has no answer.
KPI_INC := -I$(ROOT)/ports/freertos $(BACKEND_INC) \
	-I$(BSP)/third-party/FreeRTOS-Kernel/include \
	-I$(BSP)/third-party/FreeRTOS-Kernel/portable/GCC/ARM_AARCH64_SRE \
	-I$(BSP)/platform/os/freertos \
	-I$(LINUXKPI_DIR)/include -I$(LINUXKPI_DIR) \
	-I$(LINUXKPI_DIR)/include/linux80211 -I$(LINUXKPI_DIR)/bus \
	-I$(LINUXKPI_GPL_DIR)/include \
	-I$(BSP)/platform -I$(BSP)/platform/os/cmsis2 \
	-I$(BSP)/platform/os/cherryusb \
	-I$(BSP)/third-party/CMSIS_6/CMSIS/RTOS2/Include \
	-I$(BSP)/platform/arch/aarch64 -I$(BSP)/platform/board/rk3568-itx \
	-idirafter $(LINUX)/include -I$(LINUX)/include/uapi \
	-I$(LINUX)/arch/arm64/include -I$(LINUX)/arch/arm64/include/uapi

KPI_CFLAGS := $(COMMON) $(KPI_INC) -DWIFI_USBPOLL=$(USBPOLL) \
	-DWIFI_USBRECOVER=$(USBRECOVER) \
	-DLKPI_USB_EP_DEPTH=$(USBINFLIGHT) \
	$(SEAM_DEFS) $(TXAUDIT_DEFS) $(USBOBS_DEFS) \
	-Wall -Wextra -Wno-unused-parameter \
	-Wno-sign-compare -Wno-missing-field-initializers \
	-Wno-address-of-packed-member -Wno-type-limits

# The GPL world: the face/overlay first, then the kernel's include/ before its
# uapi/ (the reverse order lets include/uapi/linux/if_vlan.h shadow the kernel
# header and breaks the stack's VLAN macros). linux/kernel.h is force-included
# before linux/units.h's abs() macro, because the face's static inline abs()
# must be parsed before the macro owns the name.
GPL_INC := -I$(ROOT)/ports/freertos $(BACKEND_INC) \
	-I$(ROOT)/ports/gpl-shim/include \
	-I$(LINUXKPI_DIR)/include -I$(LINUXKPI_DIR) \
	-I$(LINUXKPI_DIR)/include/linux80211 -I$(LINUXKPI_DIR)/bus \
	-I$(LINUXKPI_GPL_DIR)/include -I$(GEN) \
	-I$(LINUX)/include -I$(LINUX)/arch/arm64/include \
	-I$(LINUX)/include/uapi -I$(LINUX)/arch/arm64/include/uapi \
	-I$(LINUX)/net/mac80211 -I$(LINUX)/net/wireless \
	-I$(LINUX)/drivers/net/wireless/realtek/rtw88 \
	-I$(BSP)/platform -I$(BSP)/platform/os/cmsis2 \
	-I$(BSP)/platform/os/cherryusb \
	-I$(BSP)/third-party/CMSIS_6/CMSIS/RTOS2/Include \
	-I$(BSP)/platform/arch/aarch64 -I$(BSP)/platform/board/rk3568-itx

GPL_CFLAGS := $(COMMON) $(GPL_INC) -w \
	-include $(ROOT)/ports/freertos/kpi_types_compat.h \
	-include linux/kernel.h -include linux/math.h -include $(CONFIG_H) \
	-include $(LINUXKPI_DIR)/include/linux80211/stack_config.h \
	-include $(LINUXKPI_DIR)/include/linux80211/driver_config.h

# --- generated config --------------------------------------------------------
$(CONFIG_H): $(ROOT)/manifests/config-mac80211.h
	@mkdir -p $(dir $@)
	@cp $< $@

# A flag change must rebuild the world. The pool arm lives in COMMON, and an
# object built under one arm would otherwise certify the bytes of another (the
# BSP carries the same stamp for its own flags). The stamp is rewritten only
# when its content changes, so an unchanged tree keeps its object mtimes.
# Deliberately NOT $(BUILD)/flags.stamp: the BSP's own make uses that name for
# its flag set in the same build directory, and the two writing one file meant
# the BSP's stamp (which carries -DLWIPERF_CLIENT_DURATION_S) was clobbered by
# this one - every BSP object looked stale on the next arm, and the image's
# lwIP could silently carry the 30 s default (2026-12-13 D0 boot).
FLAG_STAMP := $(BUILD)/stack-flags.stamp
$(FLAG_STAMP): FORCE
	@mkdir -p $(BUILD)
	@printf '%s\n' '$(COMMON)' 'pool=$(POOL)' 'usbpoll=$(USBPOLL)' \
		'usbrecover=$(USBRECOVER)' 'usbrecover_late=$(USBRECOVER_LATE)' 'soak=$(SOAK)' 'skbq=$(SKBQ)' \
		'cpuopp=$(CPUOPP)' 'wifi_cpu_hz=$(WIFI_CPU_HZ)' 'usbinflight=$(USBINFLIGHT)' \
		'bsp_bite=$(BSP_USB_BITE)' 'air=$(AIR)' 'stad=$(STAD)' 'ba=$(BA)' 'tcpoobs=$(TCPOBS)' \
		'bsp_netbuf=$(BSP_NETBUF_DEFS)' \
		'ladder=$(LADDER)' 'pingsoak=$(PINGSOAK)' \
		'ping_gap_ms=$(PING_GAP_MS)' 'skbhold=$(SKBHOLD)' \
		'freeze=$(FREEZE)' 'geochk=$(GEOCHK)' 'seam=$(SEAM)' 'txaudit=$(TXAUDIT)' 'usbobs=$(USBOBS)' \
		'stab=$(STAB)' 'stallsnap=$(STALLSNAP)' 'drainband=$(DRAINBAND)' 'schedobs=$(SCHEDOBS)' \
		'urbledger=$(URBLEDGER)' 'stopprobe=$(STOPPROBE)' 'tdalign=$(TDALIGN)' 'fatalhook=$(FATALHOOK)' 'urbprobe=$(URBPROBE)' 'mon=$(MON)' \
		'backend=$(BACKEND)' 'stage_size=$(STAGE_SIZE)' \
		'stage_slots=$(STAGE_SLOTS)' 'chu_slots=$(CHERRYUSB_SLOTS)' > $(FLAG_STAMP).tmp
	@if cmp -s $(FLAG_STAMP).tmp $(FLAG_STAMP) 2>/dev/null; then \
		rm -f $(FLAG_STAMP).tmp; \
	else \
		mv $(FLAG_STAMP).tmp $(FLAG_STAMP); \
	fi
FORCE:

config: $(CONFIG_H)

# --- targets -----------------------------------------------------------------
$(OBJ)/%.o: $(LINUXKPI_DIR)/%.c $(FLAG_STAMP) $(KPI_PATCH_ORDER)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(KPI_CFLAGS) -c $< -o $@

$(PORT_OBJ)/%.o: $(ROOT)/ports/%.c $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(KPI_CFLAGS) -c $< -o $@

$(KPI_LIB): $(KPI_OBJS) $(PORT_OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@ $^
	@printf '  AR  %s (%s objects)\n' '$(patsubst $(ROOT)/%,%,$@)' '$(words $(KPI_OBJS) $(PORT_OBJS))'

kpi: $(KPI_LIB) $(KPI_PATCH_ORDER)

APP ?= wifi-probe
APP_DIR := $(ROOT)/apps/$(APP)

# Case sources are named relative to apps/ so one case can share another's
# translation units. The S5 throughput case reuses the join case's station
# bring-up (wifi_sta.[ch]), its WPA2 state machine, crypto and the link-seam
# counters: those live in apps/wifi-join/ and have exactly one home. The case's
# own main.c is the only file an app owns alone.
APP_SRCS_REL := $(patsubst $(ROOT)/apps/%,%,$(wildcard $(APP_DIR)/*.c))
ifeq ($(APP),wifi-tput)
APP_SRCS_REL += $(patsubst $(ROOT)/apps/%,%,$(filter-out \
	$(ROOT)/apps/wifi-join/main.c,$(wildcard $(ROOT)/apps/wifi-join/*.c)))
endif
APP_OBJS := $(addprefix $(BUILD)/app/$(APP)/,$(APP_SRCS_REL:.c=.o))
APP_CFLAGS := $(COMMON) -DWIFI_TPUT_SOAK=$(SOAK) -DWIFI_TPUT_LADDER=$(LADDER) \
	-DLWIPERF_CLIENT_DURATION_S=$(LWIPERF_CLIENT_SEC) \
	-DWIFI_CPU_HZ=$(WIFI_CPU_HZ)u -DWIFI_USBINFLIGHT=$(USBINFLIGHT) \
	-DWIFI_BITE=$(BSP_USB_BITE) $(AIR_DEFS) $(STAD_DEFS) $(BA_DEFS) \
	$(TCPOBS_DEFS) $(MON_DEFS) \
	-DWIFI_SKBHOLD=$(SKBHOLD) $(STAB_DEFS) \
	-DWIFI_USBPOLL=$(USBPOLL) -DWIFI_USBRECOVER=$(USBRECOVER) \
	-DWIFI_FREEZE=$(FREEZE) -DWIFI_GEOCHK=$(GEOCHK) \
	-DWIFI_STALLSNAP=$(STALLSNAP) $(SCHEDOBS_DEFS) $(FATALHOOK_DEFS) \
	-DWIFI_PINGSOAK=$(PINGSOAK) -DWIFI_PING_GAP_MS=$(PING_GAP_MS) \
	$(DRAINBAND_DEFS) \
	$(SEAM_DEFS) \
	-I$(ROOT)/ports/linuxkpi-overlay/include \
	-I$(APP_DIR) -I$(ROOT)/apps/wifi-join -I$(GEN) \
	-I$(ROOT)/ports/netdev $(GPL_INC) $(BSP_INC) -Wall -Wextra
FW_C := $(BUILD)/app/rtw8822b_fw.c
FW_OBJ := $(BUILD)/app/rtw8822b_fw.o
APP_EXTRA_OBJS :=
ifneq ($(filter wifi-scan wifi-fullscan wifi-join wifi-tput,$(APP)),)
APP_EXTRA_OBJS += $(FW_OBJ)
endif

# The wireless egress (S5): the netdev half sees the Linux/netdev types, the
# lwIP half sees lwIP's headers, and the case face is plain C for the app.
# Two worlds, two flag sets; no TU may include both header families.
NETIF_DIR := $(ROOT)/ports/netdev
NETIF_NETDEV_OBJ := $(BUILD)/netdev/lkpinetif.o
NETIF_LWIP_OBJS := $(BUILD)/netdev/lkpinetif_lwip.o \
	$(BUILD)/netdev/lkpinetif_case.o
NETIF_OBJS := $(NETIF_NETDEV_OBJ) $(NETIF_LWIP_OBJS)
LWIP_WORLD_CFLAGS := $(COMMON) $(BSP_INC) $(BSP_NETBUF_DEFS) \
	-I$(BSP)/third-party/lwip/src/include -I$(BSP)/platform/net \
	-I$(ROOT)/ports/netdev -I$(LINUXKPI_DIR)/include \
	-Wall -Wextra -Wno-unused-parameter -Wno-sign-compare
ifneq ($(filter wifi-join wifi-tput,$(APP)),)
APP_EXTRA_OBJS += $(NETIF_OBJS)
endif

# The lab PSA is a build input, never a tracked file: build/sta_psk (0600) is
# turned into build/gen/sta_psk.h. The generator refuses tracked destinations.
STA_PSK_FILE ?= $(BUILD)/sta_psk
GEN_STA_PSK := $(GEN)/sta_psk.h
ifneq ($(filter wifi-join wifi-tput,$(APP)),)
$(APP_OBJS): $(GEN_STA_PSK)
endif

$(GEN_STA_PSK): $(ROOT)/tools/gen-sta-psk.sh $(STA_PSK_FILE)
	@mkdir -p $(dir $@)
	@$(ROOT)/tools/gen-sta-psk.sh $(STA_PSK_FILE) $@

$(BUILD)/app/$(APP)/%.o: $(ROOT)/apps/%.c $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(APP_CFLAGS) -c $< -o $@

$(NETIF_NETDEV_OBJ): $(NETIF_DIR)/lkpinetif.c $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(KPI_CFLAGS) -I$(ROOT)/ports/netdev -c $< -o $@

$(BUILD)/netdev/lkpinetif_lwip.o: $(NETIF_DIR)/lkpinetif_lwip.c $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(LWIP_WORLD_CFLAGS) -c $< -o $@

$(BUILD)/netdev/lkpinetif_case.o: $(NETIF_DIR)/lkpinetif_case.c $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(LWIP_WORLD_CFLAGS) -c $< -o $@

$(FW_C): $(ROOT)/external/firmware/rtw88/rtw8822b_fw.bin $(ROOT)/tools/gen-firmware.py
	@mkdir -p $(dir $@)
	@python3 $(ROOT)/tools/gen-firmware.py $< $@

$(FW_OBJ): $(FW_C) $(FLAG_STAMP)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(COMMON) -c $< -o $@

app: $(APP_OBJS) $(APP_EXTRA_OBJS)

$(GPL_OBJ)/%.o: $(ROOT)/%.c $(CONFIG_H) $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(GPL_CFLAGS) -c $< -o $@

$(GPL_LIB): $(GPL_OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@ $^
	@printf '  AR  %s (%s objects)\n' '$(patsubst $(ROOT)/%,%,$@)' '$(words $(GPL_OBJS))'

gpl: $(GPL_LIB) $(KPI_PATCH_ORDER)

# C0 closure: fold both archives and list the remaining undefined symbols.
# The final link (Phase 4) resolves these against libbsp.a/newlib/libgcc and
# the BSP linker script's .lkpi_init/.lkpi_module brackets.
closure: kpi gpl
	@mkdir -p $(BUILD)/closure
	@$(LD) -r -o $(BUILD)/closure/combined.o \
		--whole-archive $(KPI_LIB) $(GPL_LIB) --no-whole-archive
	@aarch64-none-elf-nm -u $(BUILD)/closure/combined.o | \
		awk '{print $$2}' | sort -u > $(BUILD)/closure/nm-u.txt
	@printf 'undefined symbols: %s\n' "$$(wc -l < $(BUILD)/closure/nm-u.txt)"
	@printf 'defined symbols:   %s\n' "$$(aarch64-none-elf-nm -g --defined-only $(BUILD)/closure/combined.o | wc -l)"
	@sed -e 's/#.*//' -e 's/[[:space:]]*$$//' $(BACKEND_UNDEF_ALLOW) | \
		grep -v '^$$' | LC_ALL=C sort -u > $(BUILD)/closure/allow.txt
	@if ! diff -u $(BUILD)/closure/allow.txt $(BUILD)/closure/nm-u.txt; then \
		echo "C0 undefined set differs from $(BACKEND_UNDEF_ALLOW)" >&2; exit 1; \
	fi
	@echo "C0 undefined set (backend=$(BACKEND)): matches $(patsubst $(ROOT)/%,%,$(BACKEND_UNDEF_ALLOW))"

check: config
	@bash $(ROOT)/tools/check-license.sh
	@test -d '$(LINUX_KERNEL_DIR)' || { echo "LINUX_KERNEL_DIR missing: $(LINUX_KERNEL_DIR)" >&2; exit 1; }
	@test -d '$(LINUXKPI_DIR)' || { echo "LINUXKPI_DIR missing: $(LINUXKPI_DIR)" >&2; exit 1; }
	@test -d '$(LINUXKPI_GPL_DIR)' || { echo "LINUXKPI_GPL_DIR missing: $(LINUXKPI_GPL_DIR)" >&2; exit 1; }
	@echo "kpi sources: $(words $(KPI_SRCS)) external + $(words $(PORT_SRCS)) ports"
	@echo "gpl sources: $(words $(GPL_SRCS))"

fetch:
	@$(ROOT)/tools/fetch-linux.sh
	@$(ROOT)/tools/fetch-linuxkpi.sh
	@$(ROOT)/tools/fetch-firmware.sh

image: kpi gpl app
	@test -n '$(BSP_LIB)' || { echo "bsp-flags.mk missing: run tools/build-image.sh" >&2; exit 1; }
	@mkdir -p $(BUILD)
	@printf '  LD  %s\n' 'build/rtos.elf'
	@$(CC) -o $(BUILD)/rtos.elf \
		-Wl,--whole-archive $(BSP_LIB) $(KPI_LIB) $(GPL_LIB) -Wl,--no-whole-archive \
		$(APP_OBJS) $(APP_EXTRA_OBJS) $(BSP_LDFLAGS) \
		-Wl,--wrap=ieee80211_tx_dequeue \
		-Wl,--wrap=ieee80211_tx_status_irqsafe \
		-Wl,--wrap=ieee80211_tx_status_skb \
		-Wl,--wrap=ieee80211_stop_queue \
		-Wl,--wrap=ieee80211_wake_queue \
		$(AIR_LDFLAGS) \
		$(SKBHOLD_LDFLAGS) $(GEO_LDFLAGS) $(SEAM_LDFLAGS) $(STAB_LDFLAGS)
	@printf '  BIN %s\n' 'build/rtos.bin'
	@$(OBJCOPY) -O binary $(BUILD)/rtos.elf $(BUILD)/rtos.bin

# Host-side regression for the parts that do not need the board: the WPA2
# supplicant's KAT/4-way and the libusb backend.
host-tests:
	@$(MAKE) --no-print-directory -C $(ROOT)/tests/host/sta-supplicant
	@$(MAKE) --no-print-directory -C $(ROOT)/tests/host/libusb-backend

clean:
	rm -rf $(BUILD)

# Header dependencies: every object rule passes -MMD -MP; without these
# includes a header-only change (a face/overlay/shim) rebuilds nothing, which
# is exactly how a stale object can certify the wrong bytes.
-include $(KPI_OBJS:.o=.d) $(PORT_OBJS:.o=.d) $(GPL_OBJS:.o=.d) \
	$(APP_OBJS:.o=.d) $(NETIF_OBJS:.o=.d) $(FW_OBJ:.o=.d)

.PHONY: kpi gpl closure app image config check fetch clean host-tests FORCE
