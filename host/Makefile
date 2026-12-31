# SPDX-License-Identifier: BSD-3-Clause
#
# Host build of the real cfg80211/mac80211/rtw88 stack.
#
# The hosted ELFs share the common LinuxKPI/mac80211/rtw88 and USB/TAP objects
# where their roles need them:
#   wifi-host        station stack, TAP, libusb backend and Unix-socket server
#   wpa_supplicant   standard upstream wpa_supplicant 2.12 + ports/wpa_lkpi/
#                    over the Unix-socket station link
#   wpa_cli          standard upstream control tool for wpa_supplicant
#   wifi-host-ap     AP, upstream hostapd 2.12 + ports/hostap/
#
# The station role's processes communicate only through the station link
# sockets.  The host process uses the first-party POSIX OSAL in ports/posix/;
# the supplicant/CLI use upstream's POSIX os_unix.c and eloop.c, and the host
# processes use the libusb backend in host/usb_libusb.c.  `make -C host` builds
# both roles; `make -C host station` and `make -C host ap` build one.

ROOT		:= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
CC		?= cc
LD		:= $(CC)
PYTHON		?= python3
OPT		?= -O2
UNAME_S		:= $(shell uname -s)

ifeq ($(UNAME_S),FreeBSD)
HOST_BUILD_BASE	?= $(ROOT)/build/freebsd-host
TARGET_TAP_SRC	:= host/tap_freebsd.c
TARGET_LDFLAGS	:=
TARGET_LIBS	:= -lrt
else
HOST_BUILD_BASE	?= $(ROOT)/build/linux-host
TARGET_TAP_SRC	:= host/tap_linux.c
TARGET_LDFLAGS	:= -no-pie
TARGET_LIBS	:=
endif

STATION_PROFILE	?= host-sta
AP_PROFILE	?= host-ap
BUILD_STATION	?= $(HOST_BUILD_BASE)
BUILD_AP	?= $(HOST_BUILD_BASE)-ap
ROLE		?=

ifeq ($(ROLE),)
.PHONY: all station ap clean
all: station ap
station:
	+$(MAKE) --no-print-directory ROLE=station \
		PROFILE='$(or $(PROFILE),$(STATION_PROFILE))' \
		BUILD='$(BUILD_STATION)'
ap:
	+$(MAKE) --no-print-directory ROLE=ap \
		PROFILE='$(or $(PROFILE),$(AP_PROFILE))' BUILD='$(BUILD_AP)'
clean:
	rm -rf '$(BUILD_STATION)' '$(BUILD_AP)'
else

ifeq ($(ROLE),station)
PROFILE		?= $(STATION_PROFILE)
else ifeq ($(ROLE),ap)
PROFILE		?= $(AP_PROFILE)
else
$(error host: unknown ROLE='$(ROLE)' (use station or ap))
endif
BUILD		?= $(if $(filter ap,$(ROLE)),$(HOST_BUILD_BASE)-ap,$(HOST_BUILD_BASE))

CONFIG_DIR	:= $(BUILD)/config/$(PROFILE)
CONFIG_MK	:= $(CONFIG_DIR)/generated/config.mk
CONFIG_H	:= $(CONFIG_DIR)/generated/config.h

$(shell $(PYTHON) $(ROOT)/tools/build/kconfig-gen.py --profile $(PROFILE) \
	--out $(CONFIG_DIR) >&2)
-include $(CONFIG_MK)
ifeq ($(strip $(CONFIG_PROFILE_NAME)),)
$(error host: configuration generation failed for PROFILE='$(PROFILE)')
endif
ifeq ($(ROLE),station)
ifeq ($(filter 1,$(CONFIG_WPA_STA)),)
$(error host: PROFILE='$(PROFILE)' must enable CONFIG_WPA_STA; use \
	host-sta or another station profile)
endif
else
ifeq ($(filter 1,$(CONFIG_HOSTAP_AP)),)
$(error host: PROFILE='$(PROFILE)' must enable CONFIG_HOSTAP_AP; use \
	host-ap or another AP profile)
endif
endif

KPI_DIR		:= $(ROOT)/linuxkpi
KPI_GPL_DIR	:= $(ROOT)/linuxkpi-gpl
WIRELESS_DIR	:= $(ROOT)/linux-wireless

HOST_CFLAGS	:= $(OPT) -g -std=gnu11 -fms-extensions -ffreestanding \
	-fno-builtin -fno-stack-protector -fno-strict-aliasing \
	-fno-strict-overflow -fno-delete-null-pointer-checks \
	-ffunction-sections -fdata-sections -fno-pie \
	-ffile-prefix-map=$(ROOT)=. -MMD -MP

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
GPL_FORCE	:= -include $(ROOT)/ports/posix/kpi_types_compat.h \
	-include linux/kernel.h -include linux/math.h \
	-include $(ROOT)/manifests/config-mac80211.h \
	-include $(KPI_DIR)/include/linux80211/stack_config.h \
	-include $(KPI_DIR)/include/linux80211/driver_config.h

KPI_CFLAGS	:= $(HOST_CFLAGS) -mgeneral-regs-only $(KPI_INC) $(KPI_FORCE)
GPL_CFLAGS	:= $(HOST_CFLAGS) -mgeneral-regs-only $(GPL_INC) $(GPL_FORCE) -w
# The executable's --wrap=ieee80211_tx_dequeue does not rewrite references
# inside a dlopen'd object; map that symbol to the exported shim instead.
DRIVER_CFLAGS	:= -I$(WIRELESS_DIR)/drivers/net/wireless/realtek/rtw88 \
	-Dieee80211_tx_dequeue=host_ieee80211_tx_dequeue \
	$(filter-out -fno-pie,$(GPL_CFLAGS)) -fPIC -I$(ROOT)/host
APP_FORCE	:= -include $(CONFIG_H) \
	-include $(ROOT)/manifests/config-mac80211.h \
	-include $(KPI_DIR)/include/linux80211/stack_config.h \
	-include $(KPI_DIR)/include/linux80211/driver_config.h
USB_CFLAGS	:= $(shell pkg-config --cflags libusb-1.0 2>/dev/null)
USB_LIBS	:= $(shell pkg-config --libs libusb-1.0 2>/dev/null || echo -lusb-1.0)

HOSTED_CFLAGS	:= $(OPT) -g -std=gnu11 -fms-extensions \
	-fno-strict-aliasing -fno-strict-overflow \
	-fno-delete-null-pointer-checks -ffunction-sections -fdata-sections \
	-fno-pie -ffile-prefix-map=$(ROOT)=. -MMD -MP

UDEV_LIBDIR	:= $(shell pkg-config --variable=libdir libudev 2>/dev/null)
HOST_LDFLAGS	:=
ifneq ($(strip $(UDEV_LIBDIR)),)
HOST_LDFLAGS	+= -Wl,-rpath-link,$(UDEV_LIBDIR)
endif

KPI_SRCS	:= \
	linuxkpi_core.c \
	linuxkpi_led.c \
	linuxkpi_compat.c \
	linuxkpi_osdep.c \
	linuxkpi_netdev.c \
	linuxkpi_platform_stubs.c \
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
	fw_registry.c \
	net_egress.c \
	skbuff/skbuff_pool.c \
	bus/usb.c \
	linuxkpi_nl80211_probe.c

GPL_SRCS	:= $(shell sed -e 's/#.*//' -e 's/[[:space:]]*$$//' \
	$(ROOT)/manifests/linux-wireless.sources | grep -v '^$$')

DRIVER_SRCS	:= $(shell sed -e 's/#.*//' -e 's/[[:space:]]*$$//' \
	$(ROOT)/manifests/rtw88.sources \
	$(ROOT)/manifests/rtw88-8821c.sources \
	$(ROOT)/manifests/rtw88-8822b.sources | grep -v '^$$')
DRIVER_HOST_SRCS := host/tx_agg.c host/tx_diag.c host/rtw88_plugin.c
DRIVER_OBJ	:= $(addprefix $(BUILD)/drivers/obj/,$(DRIVER_SRCS:.c=.o) \
	$(DRIVER_HOST_SRCS:.c=.o))
DRIVER_SO	:= $(BUILD)/drivers/rtw88.so

HOST_COMMON_OBJS := $(BUILD)/posix/lkpi_os.o $(BUILD)/host/host_platform.o \
	$(BUILD)/host/usb_libusb.o $(BUILD)/host/tap_netdev.o \
	$(BUILD)/host/$(notdir $(TARGET_TAP_SRC:.c=.o)) \
	$(BUILD)/host/tx_dequeue_context.o $(BUILD)/host/host_common.o \
	$(BUILD)/host/driver_loader.o

ifeq ($(ROLE),station)
include $(ROOT)/manifests/host-wpa-supplicant-sources.mk
WPA_DIR		:= $(ROOT)/third-party/wpa_supplicant
WPA_SRCS	:= $(WPA_STA_SRCS)
WPA_INC		:= -I$(ROOT)/ports/posix/include \
	-I$(ROOT)/ports/wpa_lkpi/include -I$(ROOT)/ports/wpa_lkpi \
	-I$(WPA_DIR) -I$(WPA_DIR)/src -I$(WPA_DIR)/src/utils \
	-I$(WPA_DIR)/wpa_supplicant \
	-I$(ROOT)/ports/netdev \
	-idirafter $(KPI_DIR)/include
WPA_FORCE	:= -DHOST_LINUX_PORT=1 -include $(CONFIG_H) \
	-include $(ROOT)/ports/wpa_lkpi/include/wpa_sta_config.h \
	-include $(ROOT)/ports/hostap/include/hostap_symbols.h
WPA_CFLAGS	:= $(HOSTED_CFLAGS) -funsigned-char $(WPA_INC) \
	$(WPA_FORCE) -w
WPA_OBJ		:= $(addprefix $(BUILD)/wpa/obj/,$(WPA_SRCS:.c=.o))
WPA_CLI_OBJ	:= $(addprefix $(BUILD)/wpa/obj/,$(WPA_CLI_SRCS:.c=.o)) \
	$(BUILD)/wpa/obj/third-party/wpa_supplicant/src/utils/common.o \
	$(BUILD)/wpa/obj/third-party/wpa_supplicant/src/utils/wpa_debug.o \
	$(BUILD)/wpa/obj/third-party/wpa_supplicant/src/utils/os_unix.o \
	$(BUILD)/wpa/obj/third-party/wpa_supplicant/src/utils/eloop.o
STACK_KPI_SRCS	:= ports/hostap_nl80211.c ports/netdev/lkpinetif.c
HOST_OBJS	:= $(HOST_COMMON_OBJS) \
	$(BUILD)/host/main.o \
	$(BUILD)/host/sta_link_server.o $(BUILD)/host/sta_link_events.o
BIN		:= $(BUILD)/wifi-host
SUPP_BIN	:= $(BUILD)/wpa_supplicant
CLI_BIN		:= $(BUILD)/wpa_cli
LINK_WRAPS	:= -Wl,--wrap=ieee80211_tx_dequeue \
	-Wl,--wrap=cfg80211_scan_done \
	-Wl,--wrap=cfg80211_rx_assoc_resp \
	-Wl,--wrap=cfg80211_auth_timeout \
	-Wl,--wrap=cfg80211_assoc_failure \
	-Wl,--wrap=__cfg80211_disconnected
ROLE_OBJS	:=
else
include $(ROOT)/manifests/host-hostapd-sources.mk
HOSTAPD_DIR	:= $(ROOT)/third-party/hostapd
HOSTAPD_INC	:= -I$(ROOT)/ports/posix/include \
	-I$(ROOT)/ports/hostap/include -I$(ROOT)/ports/netdev \
	-I$(KPI_DIR)/include \
	-I$(HOSTAPD_DIR) -I$(HOSTAPD_DIR)/src \
	-I$(HOSTAPD_DIR)/src/utils -I$(HOSTAPD_DIR)/hostapd
HOSTAPD_FORCE	:= -include $(ROOT)/ports/hostap/include/hostapd_host_config.h \
	-include $(ROOT)/ports/hostap/include/hostap_symbols.h
HOSTAPD_CFLAGS	:= $(HOSTED_CFLAGS) -D_GNU_SOURCE -D_DEFAULT_SOURCE \
	$(HOSTAPD_INC) $(HOSTAPD_FORCE) -w
HOSTAPD_SRCS	:= $(HOSTAPD_AP_SRCS)
HOSTAPD_OBJ	:= $(addprefix $(BUILD)/hostapd/obj/,$(HOSTAPD_SRCS:.c=.o))
STACK_KPI_SRCS	:= ports/hostap_nl80211.c ports/hostap_rx_wrap.c \
	ports/netdev/lkpinetif.c
HOST_OBJS	:= $(HOST_COMMON_OBJS) $(BUILD)/host/ap_main.o
BIN		:= $(BUILD)/wifi-host-ap
SUPP_BIN	:=
CLI_BIN		:=
LINK_WRAPS	:= -Wl,--wrap=ieee80211_tx_dequeue \
	-Wl,--wrap=cfg80211_rx_mgmt_ext \
	-Wl,--wrap=cfg80211_new_sta \
	-Wl,--wrap=cfg80211_del_sta_sinfo
	ROLE_OBJS	:= $(HOSTAPD_OBJ)
endif

STACK_KPI_OBJ	:= $(addprefix $(BUILD)/stack/,$(STACK_KPI_SRCS:.c=.o))
KPI_OBJ		:= $(addprefix $(BUILD)/kpi/,$(KPI_SRCS:.c=.o))
GPL_OBJ		:= $(addprefix $(BUILD)/gpl/,$(GPL_SRCS:.c=.o))

all: $(BIN) $(DRIVER_SO) $(SUPP_BIN) $(CLI_BIN)

ifneq ($(strip $(SUPP_BIN)),)
$(SUPP_BIN): $(WPA_OBJ)
	@mkdir -p $(dir $@)
	$(LD) $(TARGET_LDFLAGS) -Wl,--gc-sections \
		-o $@ $(WPA_OBJ) -lpthread -lm $(TARGET_LIBS)

$(CLI_BIN): $(WPA_CLI_OBJ)
	@mkdir -p $(dir $@)
	$(LD) $(TARGET_LDFLAGS) -Wl,--gc-sections \
		-o $@ $(WPA_CLI_OBJ) -lpthread -lm $(TARGET_LIBS)
endif

$(BIN): $(KPI_OBJ) $(STACK_KPI_OBJ) $(GPL_OBJ) $(ROLE_OBJS) \
	$(HOST_OBJS) $(ROOT)/host/linux-host.ld
	@mkdir -p $(dir $@)
	$(LD) $(TARGET_LDFLAGS) -Wl,-T,$(ROOT)/host/linux-host.ld \
		-Wl,--export-dynamic \
		$(LINK_WRAPS) \
		$(HOST_LDFLAGS) \
		-o $@ $(KPI_OBJ) $(STACK_KPI_OBJ) $(GPL_OBJ) $(ROLE_OBJS) \
		$(HOST_OBJS) $(USB_LIBS) -lpthread -lm -ldl \
		$(TARGET_LIBS)

$(DRIVER_SO): $(DRIVER_OBJ) $(ROOT)/host/linux-driver.ld
	@mkdir -p $(dir $@)
	$(LD) -shared -Wl,-T,$(ROOT)/host/linux-driver.ld \
		-o $@ $(DRIVER_OBJ)

$(BUILD)/kpi/%.o: $(KPI_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(KPI_CFLAGS) -c $< -o $@

$(BUILD)/gpl/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(GPL_CFLAGS) -c $< -o $@

$(BUILD)/drivers/obj/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(DRIVER_CFLAGS) -c $< -o $@

$(BUILD)/stack/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(KPI_CFLAGS) -c $< -o $@

ifeq ($(ROLE),station)
$(BUILD)/wpa/obj/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(WPA_CFLAGS) -c $< -o $@
else
$(BUILD)/hostapd/obj/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOSTAPD_CFLAGS) -c $< -o $@
endif

$(BUILD)/posix/lkpi_os.o: $(ROOT)/ports/posix/lkpi_os.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -I$(ROOT)/ports/posix/include -c $< -o $@

$(BUILD)/host/%.o: $(ROOT)/host/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(KPI_INC) $(GPL_INC) $(USB_CFLAGS) \
		-I$(ROOT)/host -I$(ROOT)/ports/wpa_lkpi/include -c $< -o $@

$(BUILD)/host/main.o: $(ROOT)/host/main.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(APP_FORCE) $(KPI_INC) $(GPL_INC) $(USB_CFLAGS) \
		-I$(ROOT)/host -I$(ROOT)/ports/wpa_lkpi/include -c $< -o $@

$(BUILD)/host/ap_main.o: $(ROOT)/host/ap_main.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(APP_FORCE) $(KPI_INC) $(GPL_INC) $(USB_CFLAGS) \
		-I$(ROOT)/host -c $< -o $@

$(BUILD)/host/sta_link_events.o: $(ROOT)/host/sta_link_events.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(APP_FORCE) $(KPI_INC) $(GPL_INC) $(USB_CFLAGS) \
		-I$(ROOT)/host -I$(ROOT)/ports/wpa_lkpi/include -c $< -o $@

$(BUILD)/host/host_common.o: $(ROOT)/host/host_common.c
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
	$(ROLE_OBJS:.o=.d) $(WPA_OBJ:.o=.d) $(WPA_CLI_OBJ:.o=.d) \
	$(HOST_OBJS:.o=.d) $(DRIVER_OBJ:.o=.d)

endif
