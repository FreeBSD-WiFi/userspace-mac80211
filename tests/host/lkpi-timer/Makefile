# SPDX-License-Identifier: BSD-3-Clause
#
# OSAL timer regression: one-shot, self-rearming, stop/restart and
# delete-sync against a live callback.  No radio and no wireless stack.
ROOT := $(abspath ../../..)
CC ?= cc
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),FreeBSD)
TARGET_LIBS := -lrt
else
TARGET_LIBS :=
endif

CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
	-I$(ROOT)/ports/posix/include

BIN := $(ROOT)/build/lkpi-timer-test
SRCS := test_main.c $(ROOT)/ports/posix/lkpi_os.c
HDRS := $(ROOT)/ports/posix/include/lkpi_os.h

all: $(BIN)
	$(BIN)

$(BIN): $(SRCS) $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -pthread -o $@ $(SRCS) $(TARGET_LIBS)

clean:
	rm -f $(BIN)

.PHONY: all clean
