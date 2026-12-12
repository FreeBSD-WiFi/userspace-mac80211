# SPDX-License-Identifier: BSD-3-Clause
# Host test for ports/libusb (fake libusb + pthread CMSIS facade).
ROOT := $(abspath ../../..)
CC ?= cc
# The recovery geometry is a scenario input in the host harness (like the skb
# pool's host contract geometry): 200 ms windows and a two-step stop rule make
# the backoff/give-up path observable in a one-second test; the board build
# keeps the header's 700 ms / 1.5 s / 8.
GEOM := -DLKPI_USB_RECOVER_US=200000ull -DLKPI_USB_RECOVER_GAP_US=200000ull \
	-DLKPI_USB_RECOVER_STOP_STREAK=2u
# the seam-entry census and a short kill wait: the contract test
# must not sleep the board's two seconds
SEAM := -DWIFI_SEAM=1 -DLKPI_USB_KILL_WAIT_MS=20u
# the URB ledger is a compile-time arm (the board delivery build defaults it
# off); the host tests drive the transition ring and the slot table, so they
# must build with it on
URBLEDGER := -DWIFI_URBLEDGER=1
CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter $(GEOM) $(SEAM) $(URBLEDGER) \
	-I$(ROOT)/tests/host/libusb-backend/shim \
	-I$(ROOT)/tests/host/libusb-backend \
	-I$(ROOT)/ports/libusb \
	-I$(ROOT)/external/linuxkpi/include/linux80211 \
	-I$(ROOT)/ports/freertos
SRCS := test_libusb_backend.c fake_libusb.c fake_cmsis.c fake_gtimer.c \
	$(ROOT)/ports/libusb/lkpi_usb_libusb.c
BIN := $(ROOT)/build/host-libusb-backend

all: $(BIN)
	$(BIN)

$(BIN): $(SRCS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SRCS) -pthread -o $@

clean:
	rm -f $(BIN)

.PHONY: all clean
