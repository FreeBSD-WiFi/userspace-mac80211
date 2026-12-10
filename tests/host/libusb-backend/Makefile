# SPDX-License-Identifier: BSD-3-Clause
# Host test for ports/libusb (fake libusb + pthread CMSIS facade).
ROOT := $(abspath ../../..)
CC ?= cc
CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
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
