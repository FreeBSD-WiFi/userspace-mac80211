# SPDX-License-Identifier: BSD-3-Clause
# Unix-socket station link test: the real host server and supplicant client
# objects, with the stack seam replaced by canned answers.  No radio, no
# wpa_supplicant build and no root are required.
ROOT := $(abspath ../../..)
CC ?= cc
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),FreeBSD)
TARGET_LIBS := -lrt
else
TARGET_LIBS :=
endif

CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
	-I$(ROOT) -I$(ROOT)/host -I$(ROOT)/ports/netdev \
	-I$(ROOT)/ports/wpa_lkpi/include \
	-I$(ROOT)/linuxkpi/include -I$(ROOT)/linuxkpi/include/linux80211

SERVER_BIN := $(ROOT)/build/sta-link-test-server
CLIENT_BIN := $(ROOT)/build/sta-link-test-client
SERVER_SRCS := fake_server_main.c $(ROOT)/host/sta_link_server.c
CLIENT_SRCS := client_main.c $(ROOT)/ports/wpa_lkpi/sta_link_client.c
HDRS := test_link.h $(ROOT)/host/sta_link_server.h \
	$(ROOT)/ports/wpa_lkpi/include/sta_link_proto.h \
	$(ROOT)/ports/wpa_lkpi/include/sta_link_client.h

all: $(CLIENT_BIN) $(SERVER_BIN)
	$(CLIENT_BIN) $(SERVER_BIN)

$(SERVER_BIN): $(SERVER_SRCS) $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -pthread -o $@ $(SERVER_SRCS) $(TARGET_LIBS)

$(CLIENT_BIN): $(CLIENT_SRCS) $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -pthread -o $@ $(CLIENT_SRCS) $(TARGET_LIBS)

clean:
	rm -f $(SERVER_BIN) $(CLIENT_BIN)

.PHONY: all clean
