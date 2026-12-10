# SPDX-License-Identifier: BSD-3-Clause
# Host test for the WPA2 PSK/CCMP supplicant (apps/wifi-join): the portable
# state machine + RFC3394 unwrap against an OpenSSL crypto backend.
ROOT := $(abspath ../../..)
CC ?= cc
CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
	-I$(ROOT)/apps/wifi-join
LDLIBS := -lcrypto
SRCS := test_sta.c sta_crypto_host.c \
	$(ROOT)/apps/wifi-join/sta_sm.c \
	$(ROOT)/apps/wifi-join/sta_kw.c \
	$(ROOT)/apps/wifi-join/sta_crypto_kat.c
BIN := $(ROOT)/build/host-sta-supplicant

all: $(BIN)
	$(BIN)

$(BIN): $(SRCS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SRCS) $(LDLIBS) -o $@

clean:
	rm -f $(BIN)

.PHONY: all clean
