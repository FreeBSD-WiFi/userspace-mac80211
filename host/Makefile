# SPDX-License-Identifier: BSD-3-Clause
#
# Host build of the real cfg80211/mac80211/rtw88 stack.
#
# The imported stack is the same source set the RTOS images compile; this
# target only swaps the OS/transport below it.  It is deliberately separate
# from the image Makefile: the image path stays BSP-coupled and byte-checked,
# while this one is a normal hosted ELF.
#
# Two host targets share this file:
#   Linux x86_64   (reference; /dev/net/tun + libusb-1.0)
#   FreeBSD amd64  (validated on 15.1-RELEASE; /dev/tap + base libusb)

ROOT		:= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
PROFILE		?= rk3568-8822bu-join-host
CC		?= cc
LD		:= $(CC)
PYTHON		?= python3
OPT		?= -O2
UNAME_S		:= $(shell uname -s)

ifeq ($(UNAME_S),FreeBSD)
BUILD		?= $(ROOT)/build/freebsd-host
TARGET_TAP_SRC	:= host/tap_freebsd.c
TARGET_LDFLAGS	:=
TARGET_LIBS	:= -lrt
else
BUILD		?= $(ROOT)/build/linux-host
TARGET_TAP_SRC	:= host/tap_linux.c
TARGET_LDFLAGS	:= -no-pie
TARGET_LIBS	:=
endif

CONFIG_DIR	:= $(BUILD)/config/$(PROFILE)
CONFIG_MK	:= $(CONFIG_DIR)/generated/config.mk
CONFIG_H	:= $(CONFIG_DIR)/generated/config.h

$(shell $(PYTHON) $(ROOT)/tools/build/kconfig-gen.py --profile $(PROFILE) \
	--out $(CONFIG_DIR) >&2)
-include $(CONFIG_MK)
ifeq ($(strip $(CONFIG_PROFILE_NAME)),)
$(error host: configuration generation failed for PROFILE='$(PROFILE)')
endif
ifeq ($(filter 1,$(CONFIG_WPA_STA)),)
$(error host: PROFILE='$(PROFILE)' must enable CONFIG_WPA_STA; use \
	rk3568-8822bu-join-host or another station profile)
endif

KPI_DIR		:= $(ROOT)/linuxkpi
KPI_GPL_DIR	:= $(ROOT)/linuxkpi-gpl
WIRELESS_DIR	:= $(ROOT)/linux-wireless
HOSTAP_DIR	:= $(ROOT)/third-party/wpa_supplicant-rtos

HOST_CFLAGS	:= $(OPT) -g -std=gnu11 -fms-extensions -ffreestanding \
	-fno-builtin -fno-stack-protector -fno-strict-aliasing \
	-fno-strict-overflow -fno-delete-null-pointer-checks \
	-ffunction-sections -fdata-sections -fno-pie \
	-ffile-prefix-map=$(ROOT)=. -DLKPI_USERSPACE=1 -MMD -MP

KPI_INC		:= -I$(ROOT)/ports/posix/include -I$(ROOT)/ports/posix \
	-I$(ROOT)/host \
	-I$(KPI_DIR)/include -I$(KPI_DIR) -I$(KPI_DIR)/include/linux80211 \
	-I$(KPI_DIR)/bus -I$(KPI_GPL_DIR)/include \
	-I$(ROOT)/ports/netdev \
	-idirafter $(WIRELESS_DIR)/include \
	-I$(WIRELESS_DIR)/include/uapi

GPL_INC		:= -I$(ROOT)/ports/posix/include -I$(ROOT)/ports/posix \
	-I$(ROOT)/ports/gpl-shim/include \
	-I$(KPI_DIR)/include -I$(KPI_DIR) -I$(KPI_DIR)/include/linux80211 \
	-I$(KPI_DIR)/bus -I$(KPI_GPL_DIR)/include -I$(CONFIG_DIR) \
	-I$(WIRELESS_DIR)/include -I$(WIRELESS_DIR)/include/uapi \
	-I$(WIRELESS_DIR)/net/mac80211 -I$(WIRELESS_DIR)/net/wireless \
	-I$(WIRELESS_DIR)/drivers/net/wireless/realtek/rtw88

KPI_FORCE	:= -include $(CONFIG_H)
GPL_FORCE	:= -include $(ROOT)/ports/freertos/kpi_types_compat.h \
	-include linux/kernel.h -include linux/math.h \
	-include $(ROOT)/manifests/config-mac80211.h \
	-include $(KPI_DIR)/include/linux80211/stack_config.h \
	-include $(KPI_DIR)/include/linux80211/driver_config.h

KPI_CFLAGS	:= $(HOST_CFLAGS) -mgeneral-regs-only $(KPI_INC) $(KPI_FORCE)
GPL_CFLAGS	:= $(HOST_CFLAGS) -mgeneral-regs-only $(GPL_INC) $(GPL_FORCE) -w
APP_FORCE	:= -include $(CONFIG_H) \
	-include $(ROOT)/manifests/config-mac80211.h \
	-include $(KPI_DIR)/include/linux80211/stack_config.h \
	-include $(KPI_DIR)/include/linux80211/driver_config.h
USB_CFLAGS	:= $(shell pkg-config --cflags libusb-1.0 2>/dev/null)
USB_LIBS	:= $(shell pkg-config --libs libusb-1.0 2>/dev/null || echo -lusb-1.0)
include $(ROOT)/manifests/hostap-sources.mk
#
# The Linux host supplies its own bottom for the imported NXP tree.  The NXP
# OSA/lwIP/console glue is replaced by host/include + host/osa_posix.c +
# host/lwip_shim.c; hostap_compat.c's lwIP inet wrappers are unnecessary
# because the host C library provides those symbols.
HOSTAP_DROP	:= ports/hostap/osa_lkpi.c ports/hostap/netif_lkpi.c \
	ports/hostap/hostap_compat.c ports/hostap/hostap_console.c
HOSTAP_SRCS	:= $(filter-out $(HOSTAP_DROP),$(HOSTAP_STA_SRCS)) \
	third-party/wpa_supplicant-rtos/wpa_supplicant/events.c
HOSTAP_SHIM_SRCS := host/osa_posix.c host/lwip_shim.c

HOSTED_CFLAGS	:= $(OPT) -g -std=gnu11 -fms-extensions \
	-fno-strict-aliasing -fno-strict-overflow \
	-fno-delete-null-pointer-checks -ffunction-sections -fdata-sections \
	-fno-pie -ffile-prefix-map=$(ROOT)=. -DLKPI_USERSPACE=1 -MMD -MP

HOSTAP_INC	:= -I$(ROOT)/host/include -I$(ROOT)/ports/hostap/include \
	-I$(HOSTAP_DIR) -I$(HOSTAP_DIR)/src -I$(HOSTAP_DIR)/src/utils \
	-I$(HOSTAP_DIR)/src/common -I$(HOSTAP_DIR)/src/ap \
	-I$(HOSTAP_DIR)/src/drivers -I$(HOSTAP_DIR)/src/crypto \
	-I$(HOSTAP_DIR)/src/eap_common -I$(HOSTAP_DIR)/src/eap_server \
	-I$(HOSTAP_DIR)/src/eapol_auth -I$(HOSTAP_DIR)/src/rsn_supp \
	-I$(HOSTAP_DIR)/src/l2_packet -I$(HOSTAP_DIR)/hostapd \
	-I$(HOSTAP_DIR)/wpa_supplicant -I$(HOSTAP_DIR)/freertos/src \
	-I$(ROOT)/ports/netdev \
	-idirafter $(KPI_DIR)/include

HOSTAP_FORCE	:= -DHOST_LINUX_PORT=1 -include $(CONFIG_H) \
	-include $(ROOT)/ports/hostap/include/hostap_config_sta.h \
	-include $(ROOT)/ports/hostap/include/hostap_symbols.h
# The imported tree was written for the Cortex-A core, where plain char is
# unsigned.  Use the same signedness here so byte-oriented code (including
# its MAC/BSSID debug prints) behaves as it does on the board.
HOSTAP_CFLAGS	:= $(HOSTED_CFLAGS) -funsigned-char $(HOSTAP_INC) \
	$(HOSTAP_FORCE) -w
HOSTAP_SHIM_CFLAGS := $(HOSTED_CFLAGS) -funsigned-char $(HOSTAP_INC) \
	$(HOSTAP_FORCE)
UDEV_LIBDIR	:= $(shell pkg-config --variable=libdir libudev 2>/dev/null)
HOST_LDFLAGS	:=
ifneq ($(strip $(UDEV_LIBDIR)),)
# libusb's shared object names libudev; some host linkers (e.g. a Homebrew ld
# ahead of the system one) will not search Debian's multiarch directory unless
# told where the dependency lives.
HOST_LDFLAGS	+= -Wl,-rpath-link,$(UDEV_LIBDIR)
endif

KPI_SRCS	:= \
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
	bus/usb.c \
	linuxkpi_nl80211_probe.c

STACK_KPI_SRCS	:= \
	ports/hostap_nl80211.c \
	ports/netdev/lkpinetif.c

GPL_SRCS	:= $(shell sed -e 's/#.*//' -e 's/[[:space:]]*$$//' \
	$(ROOT)/manifests/linux-wireless.sources \
	$(ROOT)/manifests/rtw88-8821c.sources \
	$(ROOT)/manifests/rtw88-8822b.sources | grep -v '^$$')

KPI_OBJ		:= $(addprefix $(BUILD)/kpi/,$(KPI_SRCS:.c=.o))
STACK_KPI_OBJ	:= $(addprefix $(BUILD)/stack/,$(STACK_KPI_SRCS:.c=.o))
GPL_OBJ		:= $(addprefix $(BUILD)/gpl/,$(GPL_SRCS:.c=.o))
HOSTAP_OBJ	:= $(addprefix $(BUILD)/hostap/obj/,$(HOSTAP_SRCS:.c=.o))
HOSTAP_SHIM_OBJ := $(addprefix $(BUILD)/hostap/obj/,$(HOSTAP_SHIM_SRCS:.c=.o))
HOST_OBJS	:= $(BUILD)/posix/cmsis2.o $(BUILD)/host/host_platform.o \
	$(BUILD)/host/usb_libusb.o $(BUILD)/host/tap_netdev.o \
	$(BUILD)/host/$(notdir $(TARGET_TAP_SRC:.c=.o)) \
	$(BUILD)/host/tx_dequeue_context.o $(BUILD)/host/tx_diag.o \
	$(BUILD)/host/main.o

BIN		:= $(BUILD)/wifi-host

all: $(BIN)

$(BIN): $(KPI_OBJ) $(STACK_KPI_OBJ) $(GPL_OBJ) $(HOSTAP_OBJ) \
	$(HOSTAP_SHIM_OBJ) $(HOST_OBJS) $(ROOT)/host/linux-host.ld
	@mkdir -p $(dir $@)
	$(LD) $(TARGET_LDFLAGS) -Wl,-T,$(ROOT)/host/linux-host.ld \
		-Wl,--gc-sections \
		-Wl,--wrap=ieee80211_tx_dequeue \
		$(HOST_LDFLAGS) \
		-o $@ $(KPI_OBJ) $(STACK_KPI_OBJ) $(GPL_OBJ) $(HOSTAP_OBJ) \
		$(HOSTAP_SHIM_OBJ) $(HOST_OBJS) $(USB_LIBS) -lpthread -lm \
		$(TARGET_LIBS)

$(BUILD)/kpi/%.o: $(KPI_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(KPI_CFLAGS) -c $< -o $@

$(BUILD)/gpl/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(GPL_CFLAGS) -c $< -o $@

$(BUILD)/host/tx_diag.o: $(ROOT)/host/tx_diag.c
	@mkdir -p $(dir $@)
	$(CC) -I$(ROOT)/linux-wireless/drivers/net/wireless/realtek/rtw88 \
		$(GPL_CFLAGS) -c $< -o $@

$(BUILD)/stack/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(KPI_CFLAGS) -c $< -o $@

$(BUILD)/hostap/obj/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOSTAP_CFLAGS) -c $< -o $@

$(BUILD)/hostap/obj/host/%.o: $(ROOT)/host/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOSTAP_SHIM_CFLAGS) -c $< -o $@

$(BUILD)/posix/cmsis2.o: $(ROOT)/ports/posix/cmsis2.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -I$(ROOT)/ports/posix/include -c $< -o $@

$(BUILD)/host/%.o: $(ROOT)/host/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(KPI_INC) $(GPL_INC) $(USB_CFLAGS) \
		-I$(ROOT)/host -c $< -o $@

$(BUILD)/host/main.o: $(ROOT)/host/main.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(APP_FORCE) $(KPI_INC) $(GPL_INC) $(USB_CFLAGS) \
		-I$(ROOT)/host -c $< -o $@

$(BUILD)/host/tx_dequeue_context.o: $(ROOT)/host/tx_dequeue_context.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(APP_FORCE) $(KPI_INC) $(GPL_INC) \
		-I$(ROOT)/host -c $< -o $@

$(BUILD)/host/tap_%.o: $(ROOT)/host/tap_%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOSTED_CFLAGS) -I$(ROOT)/host -I$(ROOT)/ports/netdev \
		-c $< -o $@

clean:
	rm -rf $(BUILD)

.PHONY: all clean

-include $(KPI_OBJ:.o=.d) $(STACK_KPI_OBJ:.o=.d) $(GPL_OBJ:.o=.d) \
	$(HOSTAP_OBJ:.o=.d) $(HOSTAP_SHIM_OBJ:.o=.d) $(HOST_OBJS:.o=.d)
