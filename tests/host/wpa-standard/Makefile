# SPDX-License-Identifier: BSD-3-Clause
# End-to-end regression for the standard station architecture:
# real wpa_supplicant + real wpa_cli + real Unix-socket server, with only the
# cfg80211 seam replaced by a fake host.  No radio and no root are required,
# but the station build (wifi-host, wpa_supplicant, wpa_cli) must exist first.
ROOT := $(abspath ../../..)
CC ?= cc
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),FreeBSD)
HOST_BUILD ?= $(ROOT)/build/freebsd-host
TARGET_LIBS := -lrt
else
HOST_BUILD ?= $(ROOT)/build/linux-host
TARGET_LIBS :=
endif
WPA_SUPPLICANT ?= $(HOST_BUILD)/wpa_supplicant
WPA_CLI ?= $(HOST_BUILD)/wpa_cli

CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
	-I$(ROOT) -I$(ROOT)/host -I$(ROOT)/ports/netdev \
	-I$(ROOT)/ports/wpa_lkpi/include \
	-I$(ROOT)/linuxkpi/include -I$(ROOT)/linuxkpi/include/linux80211

FAKE_BIN := $(ROOT)/build/wpa-standard-test-fake-host
DRIVER_BIN := $(ROOT)/build/wpa-standard-test-driver
FAKE_SRCS := fake_host_main.c $(ROOT)/host/sta_link_server.c
DRIVER_SRCS := test_main.c
HDRS := test_wpa.h $(ROOT)/host/sta_link_server.h \
	$(ROOT)/ports/wpa_lkpi/include/sta_link_proto.h

all: $(DRIVER_BIN) $(FAKE_BIN)
	@test -x $(WPA_SUPPLICANT) || { \
		echo "wpa-standard-test: missing $(WPA_SUPPLICANT); run make station" >&2; \
		exit 1; \
	}
	@test -x $(WPA_CLI) || { \
		echo "wpa-standard-test: missing $(WPA_CLI); run make station" >&2; \
		exit 1; \
	}
	$(DRIVER_BIN) $(FAKE_BIN) $(WPA_SUPPLICANT) $(WPA_CLI)

$(FAKE_BIN): $(FAKE_SRCS) $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -pthread -o $@ $(FAKE_SRCS) $(TARGET_LIBS)

$(DRIVER_BIN): $(DRIVER_SRCS) $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -pthread -o $@ $(DRIVER_SRCS) $(TARGET_LIBS)

clean:
	rm -f $(FAKE_BIN) $(DRIVER_BIN)

.PHONY: all clean
