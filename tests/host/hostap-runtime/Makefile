# SPDX-License-Identifier: BSD-3-Clause
# Host AP runtime test: real hostapd 2.12 objects + ports/hostap runtime and
# driver, with the cfg80211 seam replaced by a stub.  No radio is required.
ROOT := $(abspath ../../..)
CC ?= cc
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),FreeBSD)
BUILD := $(ROOT)/build/freebsd-host-ap
TARGET_LIBS := -lrt
else
BUILD := $(ROOT)/build/linux-host-ap
TARGET_LIBS :=
endif

CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
	-I$(ROOT)/linuxkpi/include -I$(ROOT)/ports/netdev -I.
SRCS := test_main.c stub.c
HDRS := stub.h $(ROOT)/linuxkpi/include/linux80211/hostap_ap.h \
	$(ROOT)/linuxkpi/include/linux80211/hostap_drv.h
BIN := $(ROOT)/build/hostap-runtime-test

all: $(BIN)
	$(BIN)

host-ap:
	+$(MAKE) --no-print-directory -C $(ROOT)/host ap

$(BIN): $(SRCS) $(HDRS) host-ap
	@mkdir -p $(dir $@)
	objs="$$(find "$(BUILD)/hostapd/obj" -name '*.o')"; \
	$(CC) $(CFLAGS) $(SRCS) $$objs -pthread -lm $(TARGET_LIBS) -o $@

clean:
	rm -f $(BIN)

.PHONY: all clean host-ap
