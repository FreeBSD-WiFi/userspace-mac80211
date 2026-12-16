# SPDX-License-Identifier: BSD-3-Clause
#
# wifi-stack-rtos build entry.
#
# ONE IMAGE = ONE PROFILE.  A profile is a defconfig under configs/; the
# generated fragment under build/config/<profile>/generated/ carries every
# configuration value:
#
#   config.mk   the make view (this file includes it)
#   config.h    the C view (force-included before every translation unit)
#   manifest.json  inputs, outputs and symbol values (image identity)
#
# A compile or link command must never carry a -D macro: the generated header
# is the only channel (tools/check-no-d.sh, `make check-no-d`).  The public
# entry points are `./make.rtos` (profiles, gates) and tools/build-image.sh
# (a full image, BSP library first); `make image` is the inner link step and
# needs BSP_FLAGS from tools/build-image.sh.
#
# Inputs:
#   LINUX_WIRELESS_DIR  GPL stack/driver/headers, tracked in this repo
#   LINUXKPI_DIR        BSD-3 LinuxKPI compatibility layer, tracked
#   LINUXKPI_GPL_DIR    the 18 used-surface GPL headers, tracked
#   BSP                 the BSP repository (default the sibling directory)
#   external/firmware   fetched blobs (never committed)

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
# The historical layout keeps this repository inside the BSP checkout
# (../PIN exists).  A standalone clone next to a sibling cherryusb_rk3568/
# is equally valid and is what tools/setup-dev.sh creates.
BSP ?= $(if $(wildcard $(ROOT)/../cherryusb_rk3568/PIN),$(ROOT)/../cherryusb_rk3568,$(ROOT)/..)
BSP_FLAGS ?= $(BSP)/build/bsp-flags.mk
-include $(BSP_FLAGS)
LINUX_WIRELESS_DIR ?= $(ROOT)/linux-wireless
LINUXKPI_DIR ?= $(ROOT)/linuxkpi
LINUXKPI_GPL_DIR ?= $(ROOT)/linuxkpi-gpl
BUILD ?= $(ROOT)/build
OPT ?= -O2

CC := aarch64-none-elf-gcc
LD := aarch64-none-elf-ld
AR := aarch64-none-elf-ar
OBJCOPY := aarch64-none-elf-objcopy
PYTHON ?= python3

OBJ := $(BUILD)/kpi/obj
PORT_OBJ := $(BUILD)/kpi/port-obj
GEN := $(BUILD)/gen
CONFIG_H := $(GEN)/generated/autoconf.h
GPL_OBJ := $(BUILD)/gpl/obj

# --- generated configuration -------------------------------------------------
#
# The include below is the single configuration channel.  GNU make remakes an
# included makefile when a rule says how, so a stale or missing fragment is
# regenerated before any target reads CONFIG_*.  If generation failed (unknown
# profile, Kconfig error) make would silently continue with an empty include,
# so the guard right after it turns that into a hard error.
PROFILE ?= rk3568-8822bu-tput
KCONFIG := $(ROOT)/Kconfig
DEFCONFIG := $(ROOT)/configs/$(PROFILE).defconfig
KCONFIG_GEN := $(ROOT)/tools/build/kconfig-gen.py
WIFI_CONFIG_DIR := $(BUILD)/config/$(PROFILE)
WIFI_CONFIG_MK := $(WIFI_CONFIG_DIR)/generated/config.mk
WIFI_CONFIG_H := $(WIFI_CONFIG_DIR)/generated/config.h
WIFI_MANIFEST := $(WIFI_CONFIG_DIR)/generated/manifest.json

$(WIFI_CONFIG_MK): $(KCONFIG) $(DEFCONFIG) $(KCONFIG_GEN) \
		$(ROOT)/tools/build/wifi_config.py \
		$(ROOT)/tools/kconfig/kconfiglib.py
	@$(PYTHON) $(KCONFIG_GEN) --profile $(PROFILE) --out $(WIFI_CONFIG_DIR)

# The fragment is generated during make's read phase, before the include below
# is evaluated: a conditional on CONFIG_* cannot be used to trigger the remake
# because make reparses the makefile for that, and the first parse would already
# have failed.  The generator is idempotent and only rewrites changed files, so
# running it on every make invocation costs a few hundred milliseconds and keeps
# a stale fragment impossible.
$(shell $(PYTHON) $(KCONFIG_GEN) --profile $(PROFILE) --out $(WIFI_CONFIG_DIR) >&2)
-include $(WIFI_CONFIG_MK)
ifeq ($(strip $(CONFIG_PROFILE_NAME)),)
$(error configuration generation failed for PROFILE='$(PROFILE)': run ./make.rtos list)
endif
ifneq ($(CONFIG_PROFILE_NAME),$(PROFILE))
$(error generated configuration is for '$(CONFIG_PROFILE_NAME)', not '$(PROFILE)': rerun the generator)
endif

APP := $(CONFIG_CASE_APP)

# --- source sets -------------------------------------------------------------
# The backend is a choice in Kconfig; one image links exactly one adapter.
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
# The 8189 line reaches its card through the SDIO LinuxKPI engine and the
# BSP's generic sdio_host interface; it links no USB backend.
BACKEND_INC :=
BACKEND_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow.sdio
else ifeq ($(CONFIG_BACKEND_CHERRYUSB),1)
BACKEND_INC := \
	-I$(ROOT)/ports/usb-cherryusb \
	-I$(BSP)/cherryusb/core \
	-I$(BSP)/cherryusb/common \
	-I$(BSP)/cherryusb/class/hub \
	-I$(BSP)/cherryusb/osal \
	-I$(BSP)/cherryusb/port/xhci \
	-I$(BSP)/cherryusb/port/ehci \
	-I$(BSP)/platform/board/rk3568-itx/usb
BACKEND_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow.cherryusb
else
BACKEND_INC := -I$(ROOT)/ports/libusb -I$(BSP)/cherryusb/platform/libusb
BACKEND_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow
endif

KPI_SRCS := \
	linuxkpi_core.c \
	linuxkpi_wext.c \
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
	linuxkpi_nl80211_probe.c

ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
KPI_SRCS += bus/sdio.c bus/sdio_be.c
else
KPI_SRCS += bus/usb.c
endif

KPI_OBJS := $(addprefix $(OBJ)/,$(KPI_SRCS:.c=.o))

PORT_SRCS := \
	ports/freertos/freertos_hooks.c \
	ports/freertos/board_clock.c
ifneq ($(filter 1,$(CONFIG_HOSTAP_AP) $(CONFIG_WPA_STA)),)
PORT_SRCS += ports/hostap_nl80211.c
endif
ifeq ($(CONFIG_HOSTAP_AP),1)
PORT_SRCS += ports/hostap_rx_wrap.c
endif
ifeq ($(CONFIG_DIAG_HOSTAP_RX_CENSUS),1)
PORT_SRCS += ports/hostap_rx_census.c
endif
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
PORT_SRCS += ports/sdio/lkpi_sdio_bsp.c
ifneq ($(filter 1,$(CONFIG_CASE_8189_AP) $(CONFIG_DIAG_TCP_OBSERVER)),)
PORT_SRCS += ports/rtl8189fs/lkpi_rtl8189fs_view.c
endif
else ifeq ($(CONFIG_BACKEND_CHERRYUSB),1)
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

GPL_MANIFEST := $(ROOT)/manifests/linux-wireless.sources
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
GPL_CHIP_MANIFEST :=
else
ifeq ($(CONFIG_WIFI_CHIP_8821C),1)
GPL_CHIP_MANIFEST := $(ROOT)/manifests/rtw88-8821c.sources
else
GPL_CHIP_MANIFEST := $(ROOT)/manifests/rtw88-8822b.sources
endif
endif
GPL_SRCS := $(shell sed -e 's/#.*//' -e 's/[[:space:]]*$$//' \
	$(GPL_MANIFEST) $(GPL_CHIP_MANIFEST) | grep -v '^$$')
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
# The 8189 line links the same real cfg80211/mac80211 stack but not the rtw88
# driver: linux-wireless.sources carries the a/common rtw88 core for the USB
# line, and those units would collide with the FullMAC driver's own symbols.
GPL_SRCS := $(filter-out linux-wireless/drivers/net/wireless/realtek/rtw88/%,$(GPL_SRCS))
endif
GPL_OBJS := $(addprefix $(GPL_OBJ)/,$(GPL_SRCS:.c=.o))
GPL_LIB := $(BUILD)/gpl/libwifi-gpl.a

# The 8189 vendor driver world.  The Linux in-tree rtl8189fs is kernel code
# with its own feature face (driver_config.h) and its own include roots; it
# must see the real LinuxKPI + cfg80211 headers before its legacy copies, so
# those roots are ordered before the driver's own include/ tree.  The GPL
# helper next to it (the group-key privacy fixup) compiles in the same world.
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
VENDOR_MANIFEST := $(ROOT)/manifests/rtl8189fs.sources
VENDOR_DRIVER_DIR := $(LINUX_WIRELESS_DIR)/drivers/net/wireless/realtek/rtl8189fs
VENDOR_HELPER_DIR := $(LINUX_WIRELESS_DIR)/vendor/rtl8189fs
VENDOR_SRCS := $(shell sed -e 's/#.*//' -e 's/[[:space:]]*$$//' \
	$(VENDOR_MANIFEST) | grep -v '^$$')
VENDOR_SRCS += linux-wireless/vendor/rtl8189fs/ports/rtos/obs.c
VENDOR_OBJ := $(BUILD)/vendor/obj
VENDOR_OBJS := $(addprefix $(VENDOR_OBJ)/,$(VENDOR_SRCS:.c=.o))
VENDOR_INC := -I$(ROOT)/ports/freertos -I$(ROOT)/ports/gpl-shim/include \
	-I$(LINUXKPI_DIR)/include -I$(LINUXKPI_DIR) \
	-I$(LINUXKPI_DIR)/include/linux80211 -I$(LINUXKPI_DIR)/bus \
	-I$(LINUXKPI_GPL_DIR)/include -I$(GEN) \
	-I$(LINUX_WIRELESS_DIR)/include -I$(LINUX_WIRELESS_DIR)/include/uapi \
	-I$(ROOT)/ports/rtl8189fs \
	-I$(VENDOR_HELPER_DIR)/ports/rtos \
	-I$(VENDOR_DRIVER_DIR) -I$(VENDOR_DRIVER_DIR)/include \
	-I$(VENDOR_DRIVER_DIR)/platform -I$(VENDOR_DRIVER_DIR)/hal/phydm \
	-I$(VENDOR_DRIVER_DIR)/hal/btc \
	-I$(BSP)/platform -I$(BSP)/platform/os/cmsis2 \
	-I$(BSP)/platform/os/cherryusb \
	-I$(BSP)/third-party/CMSIS_6/CMSIS/RTOS2/Include \
	-I$(BSP)/platform/arch/aarch64 -I$(BSP)/platform/board/rk3568-itx
VENDOR_CFLAGS = $(COMMON) $(VENDOR_INC) -w \
	-include $(ROOT)/ports/rtl8189fs/driver_config.h
# The vendor driver and the imported hostap/supplicant world each define
# ap_free_sta, omac1_aes_128, hexstr2bin and the AES tables with different
# meanings; rename the vendor definitions (and their internal references) on
# the object so hostap's calls keep binding to hostap.  Vendor sources stay
# byte-identical to the Linux pin.
VENDOR_RENAME := \
	--redefine-sym ap_free_sta=rtw_ap_free_sta \
	--redefine-sym omac1_aes_128=rtw_omac1_aes_128 \
	--redefine-sym hexstr2bin=rtw_hexstr2bin \
	--redefine-sym Te0=rtw_Te0 \
	--redefine-sym Td0=rtw_Td0 \
	--redefine-sym Td4s=rtw_Td4s \
	--redefine-sym rcons=rtw_rcons
GPL_OBJS += $(VENDOR_OBJS)
else
VENDOR_MANIFEST :=
VENDOR_OBJS :=
endif

# --- hostap world (imported NXP wpa_supplicant / hostapd) --------------------
# The BSD-3 tree carries both roles; one image links exactly one source set.
# This world has its own headers and the NXP OSA abstraction, so it is a
# separate compile group with its own flags (see docs/PATCH-POLICY.md and
# ports/hostap/SOURCE.md).  The two face files (ports/hostap_nl80211.c,
# ports/hostap_rx_wrap.c) stay in the KPI world and are PORT_SRCS below.
HOSTAP_DIR := $(ROOT)/third-party/wpa_supplicant-rtos
include $(ROOT)/manifests/hostap-sources.mk
HOSTAP_OBJ := $(BUILD)/hostap/obj
HOSTAP_LIB := $(BUILD)/hostap/libhostap.a

ifeq ($(CONFIG_HOSTAP_AP),1)
HOSTAP_SRCS := $(HOSTAP_AP_SRCS)
else ifeq ($(CONFIG_WPA_STA),1)
HOSTAP_SRCS := $(HOSTAP_STA_SRCS)
else
HOSTAP_SRCS :=
endif

ifeq ($(CONFIG_HOSTAP_AP),1)
HOSTAP_CONFIG_HDR := $(ROOT)/ports/hostap/include/hostap_config.h
else
HOSTAP_CONFIG_HDR := $(ROOT)/ports/hostap/include/hostap_config_sta.h
endif

# The NXP tree and the port's bottom: hostap's own headers first, then the
# plain-C seam headers of the face, the lwIP netif surface, and the kernel this
# abstraction runs over.  The forced includes carry the platform choices, the
# symbol renames that keep hostap's crypto out of the kernel's names, and the
# printf binding to the image's own console.
HOSTAP_INC := \
	-I$(ROOT)/ports/hostap/include \
	-I$(HOSTAP_DIR) -I$(HOSTAP_DIR)/src -I$(HOSTAP_DIR)/src/utils \
	-I$(HOSTAP_DIR)/src/common -I$(HOSTAP_DIR)/src/ap \
	-I$(HOSTAP_DIR)/src/drivers -I$(HOSTAP_DIR)/src/crypto \
	-I$(HOSTAP_DIR)/src/eap_common -I$(HOSTAP_DIR)/src/eap_server \
	-I$(HOSTAP_DIR)/src/eapol_auth -I$(HOSTAP_DIR)/src/rsn_supp \
	-I$(HOSTAP_DIR)/src/l2_packet -I$(HOSTAP_DIR)/hostapd \
	-I$(HOSTAP_DIR)/wpa_supplicant -I$(HOSTAP_DIR)/freertos/src \
	-I$(LINUXKPI_DIR)/include \
	-I$(ROOT)/ports/netdev \
	-I$(BSP)/third-party/lwip/src/include -I$(BSP)/platform/net \
	-I$(BSP)/third-party/FreeRTOS-Kernel/include \
	-I$(BSP)/third-party/FreeRTOS-Kernel/portable/GCC/ARM_AARCH64_SRE \
	-I$(BSP)/platform/os/freertos \
	-I$(BSP)/platform -I$(BSP)/platform/os/cmsis2 \
	-I$(BSP)/platform/os/cherryusb \
	-I$(BSP)/third-party/CMSIS_6/CMSIS/RTOS2/Include \
	-I$(BSP)/platform/arch/aarch64 -I$(BSP)/platform/board/rk3568-itx

HOSTAP_FORCE := -include $(HOSTAP_CONFIG_HDR) \
	-include $(ROOT)/ports/hostap/include/hostap_symbols.h \
	-include $(ROOT)/ports/hostap/include/hostap_printf_bind.h

# hostapd/supplicant is imported vendor code: keep its warnings quiet, keep the
# strict-aliasing contract (the imported tree and the kernel stack both depend
# on it), and keep the general-register-only flag off the one supplicant unit
# that carries floating point (the STA roam heuristic, unreachable in the AP
# role; the port's context switch preserves integer registers only).
HOSTAP_CFLAGS = $(COMMON) $(HOSTAP_INC) $(HOSTAP_FORCE) -w
HOSTAP_FP_CFLAGS = $(filter-out -mgeneral-regs-only,$(HOSTAP_CFLAGS))

# wpa_supplicant/events.c holds the state machine (scan/assoc/4-way events);
# the AP role needs its wpa_supplicant.c references resolved too.  It is the one
# hostap unit that carries floating point, so it gets a rule without
# -mgeneral-regs-only.
ifeq ($(filter 1,$(CONFIG_HOSTAP_AP) $(CONFIG_WPA_STA)),1)
HOSTAP_SRCS += third-party/wpa_supplicant-rtos/wpa_supplicant/events.c
endif
HOSTAP_FP_OBJ := $(HOSTAP_OBJ)/third-party/wpa_supplicant-rtos/wpa_supplicant/events.o
HOSTAP_OBJS := $(addprefix $(HOSTAP_OBJ)/,$(HOSTAP_SRCS:.c=.o))

# --- include worlds ----------------------------------------------------------
# The BSD face wins; the GPL used-surface overlay fills the 18 trimmed headers;
# -idirafter lets the in-tree linux-wireless/include closure supply the rest.
KPI_INC := -I$(ROOT)/ports/freertos -I$(ROOT)/ports/netdev $(BACKEND_INC) \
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
	-idirafter $(LINUX_WIRELESS_DIR)/include \
	-I$(LINUX_WIRELESS_DIR)/include/uapi

GPL_INC := -I$(ROOT)/ports/freertos $(BACKEND_INC) \
	-I$(ROOT)/ports/gpl-shim/include \
	-I$(LINUXKPI_DIR)/include -I$(LINUXKPI_DIR) \
	-I$(LINUXKPI_DIR)/include/linux80211 -I$(LINUXKPI_DIR)/bus \
	-I$(LINUXKPI_GPL_DIR)/include -I$(GEN) \
	-I$(LINUX_WIRELESS_DIR)/include -I$(LINUX_WIRELESS_DIR)/include/uapi \
	-I$(LINUX_WIRELESS_DIR)/net/mac80211 -I$(LINUX_WIRELESS_DIR)/net/wireless \
	-I$(LINUX_WIRELESS_DIR)/drivers/net/wireless/realtek/rtw88 \
	-I$(BSP)/platform -I$(BSP)/platform/os/cmsis2 \
	-I$(BSP)/platform/os/cherryusb \
	-I$(BSP)/third-party/CMSIS_6/CMSIS/RTOS2/Include \
	-I$(BSP)/platform/arch/aarch64 -I$(BSP)/platform/board/rk3568-itx

KCONTRACT := -fno-strict-aliasing -fno-strict-overflow -fno-delete-null-pointer-checks
COMMON := $(OPT) -g -std=gnu11 -fms-extensions -ffreestanding -fno-builtin -fno-stack-protector \
	$(KCONTRACT) -march=armv8-a -mgeneral-regs-only -mstrict-align \
	-mno-outline-atomics -ffunction-sections -fdata-sections \
	-ffile-prefix-map=$(ROOT)=. -MMD -MP \
	-include $(WIFI_CONFIG_H) \
	-include $(ROOT)/manifests/build-defs-rtos.h

KPI_CFLAGS := $(COMMON) $(KPI_INC) \
	-Wall -Wextra -Wno-unused-parameter \
	-Wno-sign-compare -Wno-missing-field-initializers \
	-Wno-address-of-packed-member -Wno-type-limits

# The GPL world: the face/overlay first, then the kernel's include/ before its
# uapi/ (the reverse order lets include/uapi/linux/if_vlan.h shadow the kernel
# header and breaks the stack's VLAN macros). linux/kernel.h is force-included
# before linux/units.h's abs() macro, because the face's static inline abs()
# must be parsed before the macro owns the name.
GPL_CFLAGS := $(COMMON) $(GPL_INC) -w \
	-include $(ROOT)/ports/freertos/kpi_types_compat.h \
	-include linux/kernel.h -include linux/math.h -include $(CONFIG_H) \
	-include $(LINUXKPI_DIR)/include/linux80211/stack_config.h \
	-include $(LINUXKPI_DIR)/include/linux80211/driver_config.h

# --- generated kernel stack configuration ------------------------------------
# The pinned stack's fixed feature set (not a per-image choice); the Kconfig
# tree above describes this repository's build/OS/case options only.
$(CONFIG_H): $(ROOT)/manifests/config-mac80211.h
	@mkdir -p $(dir $@)
	@cp $< $@

# A flag change must rebuild the world. The configuration hash plus the fixed
# compile flags are the stamp; the BSP writes its own flags.stamp, so this file
# deliberately keeps a distinct name (2026-12-13: sharing the name made the BSP
# clobber this stamp and silently mixed objects from two arms).
FLAG_STAMP := $(BUILD)/stack-flags.stamp
$(FLAG_STAMP): FORCE
	@mkdir -p $(BUILD)
	@printf '%s\n' 'config=$(CONFIG_CONFIG_HASH)' 'profile=$(CONFIG_PROFILE_NAME)' \
		'common=$(COMMON)' 'bsp_lib=$(BSP_LIB)' 'bsp_inc=$(BSP_INC)' \
		'hostap=$(CONFIG_HOSTAP_AP)/$(CONFIG_WPA_STA) $(HOSTAP_SRCS) $(HOSTAP_FORCE)' \
		> $(FLAG_STAMP).tmp
	@if cmp -s $(FLAG_STAMP).tmp $(FLAG_STAMP) 2>/dev/null; then \
		rm -f $(FLAG_STAMP).tmp; \
	else \
		mv $(FLAG_STAMP).tmp $(FLAG_STAMP); \
	fi
FORCE:

config: $(WIFI_CONFIG_MK) $(CONFIG_H)

# --- targets -----------------------------------------------------------------
$(OBJ)/%.o: $(LINUXKPI_DIR)/%.c $(FLAG_STAMP)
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

kpi: $(KPI_LIB)

# --- hostap objects ----------------------------------------------------------
ifeq ($(filter 1,$(CONFIG_HOSTAP_AP) $(CONFIG_WPA_STA)),1)
$(HOSTAP_OBJ)/%.o: $(ROOT)/%.c $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(HOSTAP_CFLAGS) -c $< -o $@

$(HOSTAP_FP_OBJ): $(HOSTAP_DIR)/wpa_supplicant/events.c $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(HOSTAP_FP_CFLAGS) -c $< -o $@

$(HOSTAP_LIB): $(HOSTAP_OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@ $^
	@printf '  AR  %s (%s objects)\n' '$(patsubst $(ROOT)/%,%,$@)' '$(words $(HOSTAP_OBJS))'
else
# Non-hostap images (probe/scan) still link $(HOSTAP_LIB) through the image
# rule; give them an empty archive instead of a missing-target error.  A fresh
# BUILD directory exposed this when the 8821CU probe image was first built.
$(HOSTAP_LIB):
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@
	@printf '  AR  %s (0 objects)\n' '$(patsubst $(ROOT)/%,%,$@)'
endif

hostap: $(HOSTAP_LIB)

# --- application -------------------------------------------------------------
APP_DIR := $(ROOT)/apps/$(APP)

# The case selects its shared translation units through Kconfig selects, not
# through an app-name conditional: CASE_USES_RADIO/STA/NETIF/FIRMWARE/PSK are
# hidden symbols the case choice selects (see Kconfig).
APP_SRCS_REL := $(patsubst $(ROOT)/apps/%,%,$(wildcard $(APP_DIR)/*.c))
# The AP diagnostic entry wrap is only built for the census arm; delivery AP
# images do not compile it.  The file is a no-op guard as well, so the case
# list and the profile choice cannot drift.
ifneq ($(CONFIG_DIAG_HOSTAP_RX_CENSUS),1)
APP_SRCS_REL := $(filter-out wifi-ap/rx_census_wrap.c,$(APP_SRCS_REL))
endif
# The 8189 AP case has its own app files; the non-AP 8189 images must not
# compile hostap references, and the AP images use the AP six-phase file
# instead of the station throughput case.
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
ifeq ($(CONFIG_CASE_8189_AP),1)
APP_SRCS_REL := $(filter-out wifi-8189/tput_8189.c,$(APP_SRCS_REL))
ifeq ($(CONFIG_AP_STOP_AFTER_A3),1)
# The short bring-up arm parks after PASS A3; the A4 six-phase file is
# only needed by the throughput profiles (same profile switch as the app's
# own #if CONFIG_AP_STOP_AFTER_A3).
APP_SRCS_REL := $(filter-out wifi-8189/ap_tput_8189.c,$(APP_SRCS_REL))
endif
else
APP_SRCS_REL := $(filter-out wifi-8189/ap_8189.c wifi-8189/ap_tput_8189.c,$(APP_SRCS_REL))
endif
endif
# The radio bring-up has one home (apps/wifi-join/wifi_radio.c) and every radio
# case shares it.  When the case itself is wifi-join its own sources are
# already in APP_SRCS_REL, so only the missing ones are added (another case's
# main.c is never pulled in).
# The console/level sink is shared by every case, including the no-radio
# probe image; it is the symbol the BSP USB stack's console binds to.
LOG_SRCS := wifi-join/wifi_log.c
APP_SRCS_REL += $(filter-out $(APP_SRCS_REL),$(LOG_SRCS))
ifeq ($(CONFIG_CASE_USES_RADIO),1)
RADIO_SRCS := wifi-join/wifi_radio.c
APP_SRCS_REL += $(filter-out $(APP_SRCS_REL),$(RADIO_SRCS))
endif
ifeq ($(CONFIG_WIFI_CHIP_8821C),1)
APP_SRCS_REL += $(filter-out $(APP_SRCS_REL),wifi-join/wifi_zerocd.c)
endif
ifeq ($(CONFIG_CASE_USES_STA),1)
STATION_SRCS := wifi-join/wifi_sta.c wifi-join/tx_health.c
APP_SRCS_REL += $(filter-out $(APP_SRCS_REL),$(STATION_SRCS))
endif
APP_OBJS := $(addprefix $(BUILD)/app/$(APP)/,$(APP_SRCS_REL:.c=.o))
APP_CFLAGS := $(COMMON) \
	-I$(ROOT)/ports/linuxkpi-overlay/include \
	-I$(ROOT)/ports/hostap/include \
	-I$(APP_DIR) -I$(ROOT)/apps/wifi-join -I$(GEN) \
	-I$(ROOT)/ports/netdev $(GPL_INC) $(BSP_INC) -Wall -Wextra
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
APP_CFLAGS += -I$(LINUX_WIRELESS_DIR)/vendor/rtl8189fs/ports/rtos \
	-I$(ROOT)/ports/sdio
endif

ifeq ($(CONFIG_WIFI_CHIP_8821C),1)
FW_BASE := rtw8821c_fw
else
FW_BASE := rtw8822b_fw
endif
FW_C := $(BUILD)/app/$(FW_BASE).c
FW_OBJ := $(BUILD)/app/$(FW_BASE).o
APP_EXTRA_OBJS :=
ifeq ($(CONFIG_CASE_USES_FIRMWARE),1)
APP_EXTRA_OBJS += $(FW_OBJ)
endif

# The wireless egress: the netdev half sees the Linux/netdev types, the lwIP
# half sees lwIP's headers, and the case face is plain C for the app.  Two
# worlds, two flag sets; no TU may include both header families.
NETIF_DIR := $(ROOT)/ports/netdev
NETIF_NETDEV_OBJ := $(BUILD)/netdev/lkpinetif.o
NETIF_LWIP_OBJS := $(BUILD)/netdev/lkpinetif_lwip.o \
	$(BUILD)/netdev/lkpinetif_case.o
NETIF_OBJS := $(NETIF_NETDEV_OBJ) $(NETIF_LWIP_OBJS)
LWIP_WORLD_CFLAGS := $(COMMON) $(BSP_INC) \
	-I$(BSP)/third-party/lwip/src/include -I$(BSP)/platform/net \
	-I$(ROOT)/ports/netdev -I$(LINUXKPI_DIR)/include \
	-Wall -Wextra -Wno-unused-parameter -Wno-sign-compare
ifeq ($(CONFIG_CASE_USES_NETIF),1)
APP_EXTRA_OBJS += $(NETIF_OBJS)
endif

# The lab PSK is a build input, never a tracked file: build/sta_psk (0600) is
# turned into build/gen/sta_psk.h.  The generator refuses tracked destinations.
STA_PSK_FILE ?= $(BUILD)/sta_psk
GEN_STA_PSK := $(GEN)/sta_psk.h
ifeq ($(CONFIG_CASE_USES_PSK),1)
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

$(FW_C): $(ROOT)/external/firmware/rtw88/$(FW_BASE).bin $(ROOT)/tools/gen-firmware.py
	@mkdir -p $(dir $@)
	@python3 $(ROOT)/tools/gen-firmware.py $< $@

$(FW_OBJ): $(FW_C) $(FLAG_STAMP)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(COMMON) -c $< -o $@

app: $(APP_OBJS) $(APP_EXTRA_OBJS)

# --- GPL world ---------------------------------------------------------------
$(GPL_OBJ)/%.o: $(ROOT)/%.c $(CONFIG_H) $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(GPL_CFLAGS) -c $< -o $@

ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
$(VENDOR_OBJ)/%.o: $(ROOT)/%.c $(CONFIG_H) $(FLAG_STAMP)
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(VENDOR_CFLAGS) -c $< -o $@
	@$(OBJCOPY) $(VENDOR_RENAME) $@
endif

$(GPL_LIB): $(GPL_OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@ $^
	@printf '  AR  %s (%s objects)\n' '$(patsubst $(ROOT)/%,%,$@)' '$(words $(GPL_OBJS))'

ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
GPL_EXTRA_DEPS := $(ROOT)/ports/rtl8189fs/driver_config.h
else
GPL_EXTRA_DEPS :=
endif

gpl: $(GPL_LIB) $(GPL_MANIFEST) $(GPL_CHIP_MANIFEST) $(VENDOR_MANIFEST) \
	$(GPL_EXTRA_DEPS)

# --- link-time observation arms ---------------------------------------------
# These are link flags, not configuration macros: the switches that used to be
# -D define the wrap sets here, and every wrapped symbol is defined by the
# imported/ported trees (no source change).
# The transmit-health wraps are implemented by the station bring-up's
# tx_health.c, so they exist only for cases that compile it.  A case without
# the station (probe, scan, full scan) links the stack without those wrappers:
# it does not run the transmit path that the counters describe.
ifeq ($(CONFIG_CASE_USES_STA),1)
LINK_WRAPS := \
	-Wl,--wrap=ieee80211_tx_dequeue \
	-Wl,--wrap=ieee80211_tx_status_irqsafe \
	-Wl,--wrap=ieee80211_tx_status_skb \
	-Wl,--wrap=ieee80211_stop_queue \
	-Wl,--wrap=ieee80211_wake_queue
else
LINK_WRAPS :=
endif
ifeq ($(CONFIG_HOSTAP_AP),1)
# The AP receive seam: cfg80211_rx_mgmt_ext is the call mac80211 makes for a
# management frame it would otherwise hand to a netlink socket this image does
# not have; the wrap body is ports/hostap_rx_wrap.c.
LINK_WRAPS += -Wl,--wrap=cfg80211_rx_mgmt_ext
endif
ifeq ($(CONFIG_CASE_8189_AP),1)
# FullMAC AP station notification: the vendor driver calls cfg80211_new_sta /
# cfg80211_del_sta_sinfo, not cfg80211_rx_mgmt for auth/assoc; the wraps feed
# hostapd's station/4-way state machine in task context.
LINK_WRAPS += -Wl,--wrap=cfg80211_new_sta \
	-Wl,--wrap=cfg80211_del_sta_sinfo
endif
ifeq ($(CONFIG_DIAG_AIR_CENSUS),1)
LINK_WRAPS += -Wl,--wrap=ieee80211_rx_irqsafe
endif
ifeq ($(CONFIG_DIAG_HOSTAP_RX_CENSUS),1)
# AP auth-localization arm: count management frames at the mac80211 entry.
# The wrapper lives in ports/hostap_rx_census.c, which is only compiled for
# this diagnostic configuration.
LINK_WRAPS += -Wl,--wrap=ieee80211_rx_irqsafe
endif
ifeq ($(CONFIG_DIAG_SKB_HOLDER),1)
LINK_WRAPS += -Wl,--wrap=lkpi_skb_alloc -Wl,--wrap=lkpi_dev_alloc_skb \
	-Wl,--wrap=__netdev_alloc_skb -Wl,--wrap=skb_clone \
	-Wl,--wrap=lkpi_skb_free
endif
ifeq ($(CONFIG_DIAG_STABILITY_WITNESS),1)
LINK_WRAPS += -Wl,--wrap=osMemoryAlloc -Wl,--wrap=osMemoryFree \
	-Wl,--wrap=skb_copy_expand -Wl,--wrap=lkpi_skb_queue_purge \
	-Wl,--wrap=pskb_expand_head
endif
ifeq ($(CONFIG_DIAG_GEO_CHECK),1)
LINK_WRAPS += -Wl,--wrap=lkpi_skb_put -Wl,--wrap=lkpi_skb_push \
	-Wl,--wrap=lkpi_skb_reserve
endif
ifeq ($(CONFIG_DIAG_SEAM_CENSUS),1)
LINK_WRAPS += -Wl,--wrap=lkpi_spin_lock -Wl,--wrap=lkpi_spin_unlock \
	-Wl,--wrap=lkpi_spin_lock_irqsave -Wl,--wrap=lkpi_spin_unlock_irqrestore \
	-Wl,--wrap=lkpi_skb_queue_tail -Wl,--wrap=lkpi_skb_do_queue_tail \
	-Wl,--wrap=lkpi_skb_dequeue -Wl,--wrap=lkpi_skb_do_dequeue \
	-Wl,--wrap=lkpi_skb_unlink -Wl,--wrap=lkpi_skb_do_unlink \
	-Wl,--wrap=rtw_fw_c2h_cmd_handle
endif

# --- closure / final image ----------------------------------------------------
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
		echo "undefined set differs from $(BACKEND_UNDEF_ALLOW)" >&2; exit 1; \
	fi
	@echo "undefined set (line=$(if $(CONFIG_WLAN_LINE_RTL8189FS),sdio-8189,usb)): matches $(patsubst $(ROOT)/%,%,$(BACKEND_UNDEF_ALLOW))"

# The hostap world adds its own unresolved set (newlib/FreeRTOS calls plus the
# console binding).  It gets its own allow-list rather than growing the
# non-hostap one, so a hostap-less image still checks the exact same set it
# always did.
ifeq ($(CONFIG_WLAN_LINE_RTL8189FS),1)
ifeq ($(CONFIG_HOSTAP_AP),1)
HOSTAP_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow.hostap.sdio.ap
else
HOSTAP_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow.hostap.sdio.sta
endif
else ifeq ($(CONFIG_HOSTAP_AP),1)
HOSTAP_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow.hostap
else
HOSTAP_UNDEF_ALLOW := $(ROOT)/manifests/undefined.allow.hostap.sta
endif
closure-hostap: kpi gpl hostap
	@mkdir -p $(BUILD)/closure-hostap
	@$(LD) -r -o $(BUILD)/closure-hostap/combined.o \
		--whole-archive $(KPI_LIB) $(HOSTAP_LIB) $(GPL_LIB) --no-whole-archive
	@aarch64-none-elf-nm -u $(BUILD)/closure-hostap/combined.o | \
		awk '{print $$2}' | sort -u > $(BUILD)/closure-hostap/nm-u.txt
	@printf 'undefined symbols (hostap image): %s\n' "$$(wc -l < $(BUILD)/closure-hostap/nm-u.txt)"
	@sed -e 's/#.*//' -e 's/[[:space:]]*$$//' $(HOSTAP_UNDEF_ALLOW) | \
		grep -v '^$$' | LC_ALL=C sort -u > $(BUILD)/closure-hostap/allow.txt
	@if ! diff -u $(BUILD)/closure-hostap/allow.txt $(BUILD)/closure-hostap/nm-u.txt; then \
		echo "undefined set differs from $(patsubst $(ROOT)/%,%,$(HOSTAP_UNDEF_ALLOW))" >&2; exit 1; \
	fi
	@echo "undefined set (hostap image): matches $(patsubst $(ROOT)/%,%,$(HOSTAP_UNDEF_ALLOW))"

image: kpi gpl hostap app
	@test -n '$(BSP_LIB)' || { echo "bsp-flags.mk missing: run tools/build-image.sh (or ./make.rtos image)" >&2; exit 1; }
	@mkdir -p $(BUILD)
	@printf '  LD  %s\n' 'build/rtos.elf'
	@$(CC) -o $(BUILD)/rtos.elf \
		-Wl,--whole-archive $(BSP_LIB) $(KPI_LIB) $(HOSTAP_LIB) $(GPL_LIB) \
		-Wl,--no-whole-archive \
		$(APP_OBJS) $(APP_EXTRA_OBJS) $(BSP_LDFLAGS) \
		$(LINK_WRAPS)
	@printf '  BIN %s\n' 'build/rtos.bin'
	@$(OBJCOPY) -O binary $(BUILD)/rtos.elf $(BUILD)/rtos.bin

# --- gates -------------------------------------------------------------------
# `check` is the full in-repo gate and needs the BSP and fetched firmware; the
# static subset (no BSP or firmware, no toolchain) is `check-static` and is what
# public CI runs.  The image gates are per profile: ./make.rtos check runs
# image + check-image after these.
check-config:
	@$(PYTHON) $(KCONFIG_GEN) --validate
	@$(PYTHON) $(ROOT)/tools/build/check-config-coverage.py
	@$(PYTHON) $(ROOT)/tools/build/check-lever-coverage.py
	@$(PYTHON) $(ROOT)/tools/build/profile-map.py --check

check: config check-config
	@bash $(ROOT)/tools/check-license.sh
	@bash $(ROOT)/tools/check-nxp-hostap.sh
	@test -d '$(LINUX_WIRELESS_DIR)' || { echo "LINUX_WIRELESS_DIR missing: $(LINUX_WIRELESS_DIR)" >&2; exit 1; }
	@test -d '$(LINUXKPI_DIR)' || { echo "LINUXKPI_DIR missing: $(LINUXKPI_DIR)" >&2; exit 1; }
	@test -d '$(LINUXKPI_GPL_DIR)' || { echo "LINUXKPI_GPL_DIR missing: $(LINUXKPI_GPL_DIR)" >&2; exit 1; }
ifeq ($(filter 1,$(CONFIG_HOSTAP_AP) $(CONFIG_WPA_STA)),1)
	@$(MAKE) --no-print-directory closure-hostap
else
	@$(MAKE) --no-print-directory closure
endif
	@$(MAKE) --no-print-directory host-tests
	@echo "kpi sources: $(words $(KPI_SRCS)) in-tree + $(words $(PORT_SRCS)) ports"
	@echo "gpl sources: $(words $(GPL_SRCS))"

check-static: check-config
	@bash $(ROOT)/tools/check-license.sh
	@bash $(ROOT)/tools/check-nxp-hostap.sh
	@$(ROOT)/tools/check-no-d.sh --static
	@$(PYTHON) $(ROOT)/tools/check-doc-links.py
	@$(PYTHON) $(ROOT)/tools/build/check-public-language.py
	@bash $(ROOT)/tools/check-repo-shell.sh
	@echo "static gates: PASS (profile $(PROFILE))"

check-no-d:
	@$(ROOT)/tools/check-no-d.sh

check-image:
	@ELF=$(BUILD)/rtos.elf BIN=$(BUILD)/rtos.bin PROFILE=$(PROFILE) \
		MANIFEST=$(WIFI_MANIFEST) BSP_PROFILE=$(CONFIG_BSP_PROFILE) \
		WIFI_CONFIG_HASH=$(CONFIG_CONFIG_HASH) \
		$(ROOT)/tools/check-image.sh

# Host-side regression for the parts that do not need the board: the libusb
# backend.  The first-party supplicant's host tests went with that code at the
# ADR-0012 exit; the imported supplicant's crypto is exercised by the NXP hostap
# KAT in `tests/host/nxp-hostap-crypto` (added separately).
host-tests:
	@$(MAKE) --no-print-directory -C $(ROOT)/tests/host/libusb-backend

fetch:
	@$(ROOT)/tools/fetch-firmware.sh

clean:
	rm -rf $(BUILD)

# Header dependencies: every object rule passes -MMD -MP; without these
# includes a header-only change (a face/overlay/shim) rebuilds nothing, which
# is exactly how a stale object can certify the wrong bytes.
-include $(KPI_OBJS:.o=.d) $(PORT_OBJS:.o=.d) $(GPL_OBJS:.o=.d) \
	$(VENDOR_OBJS:.o=.d) \
	$(HOSTAP_OBJS:.o=.d) $(APP_OBJS:.o=.d) $(NETIF_OBJS:.o=.d) $(FW_OBJ:.o=.d)

.PHONY: kpi gpl hostap closure closure-hostap app image config check check-config \
	check-static check-no-d check-image fetch clean host-tests FORCE
