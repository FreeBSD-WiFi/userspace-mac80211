# SPDX-License-Identifier: BSD-3-Clause
#
# wifi-stack-rtos build entry (S4, ADR-0005).
#
# Two external inputs, never committed:
#   LINUX_KERNEL_DIR  GPL stack/driver/GPL headers (default external/linux)
#   LINUXKPI_DIR      BSD-3 LinuxKPI compatibility layer (default external/linuxkpi)
#   LINUXKPI_GPL_DIR  the 18 used-surface GPL headers whose text differs from
#                     Linux (default external/linuxkpi-gpl)
#
# Targets:
#   make fetch     materialize the two pinned trees + firmware
#   make kpi       compile the BSD KPI bodies into build/kpi/liblinuxkpi.a
#   make check     license/manifest/pin gates (no compile)
#   make clean
#
# The GPL stack/driver compile and the final image link land in Phase 3/4; this
# file deliberately stops at the KPI so the boundary is testable first.

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BSP ?= $(ROOT)/..
LINUX_KERNEL_DIR ?= $(ROOT)/external/linux
LINUXKPI_DIR ?= $(ROOT)/external/linuxkpi
LINUXKPI_GPL_DIR ?= $(ROOT)/external/linuxkpi-gpl
LINUX := $(LINUX_KERNEL_DIR)
BUILD ?= $(ROOT)/build
OBJ := $(BUILD)/kpi/obj
PORT_OBJ := $(BUILD)/kpi/port-obj

CC := aarch64-none-elf-gcc
AR := aarch64-none-elf-ar
OPT ?= -O2

KPI_SRCS := \
	linuxkpi_core.c \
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

KPI_OBJS := $(addprefix $(OBJ)/,$(KPI_SRCS:.c=.o))

PORT_SRCS := \
	ports/libusb/lkpi_usb_libusb.c \
	ports/libusb/lkpi_usbh_libusb.c

PORT_OBJS := $(addprefix $(PORT_OBJ)/,$(PORT_SRCS:ports/%.c=%.o))
KPI_LIB := $(BUILD)/kpi/liblinuxkpi.a

KCONTRACT := -fno-strict-aliasing -fno-strict-overflow -fno-delete-null-pointer-checks
COMMON := $(OPT) -g -std=gnu11 -ffreestanding -fno-builtin -fno-stack-protector \
	$(KCONTRACT) -march=armv8-a -mgeneral-regs-only -mstrict-align \
	-mno-outline-atomics -ffunction-sections -fdata-sections \
	-ffile-prefix-map=$(ROOT)=. -MMD -MP \
	-include $(ROOT)/manifests/build-defs-rtos.h

# The BSD face wins; the GPL used-surface overlay fills the 18 trimmed headers;
# -idirafter lets LINUX_KERNEL_DIR supply the 58 verbatim GPL headers and the
# rest of the kernel API only when the face has no answer.
KPI_INC := -I$(ROOT)/ports/freertos -I$(ROOT)/ports/libusb \
	-I$(LINUXKPI_DIR)/include -I$(LINUXKPI_DIR) \
	-I$(LINUXKPI_DIR)/include/linux80211 -I$(LINUXKPI_DIR)/bus \
	-I$(LINUXKPI_GPL_DIR)/include -I$(BSP)/cherryusb/platform/libusb \
	-I$(BSP)/platform -I$(BSP)/platform/os/cmsis2 \
	-I$(BSP)/platform/os/cherryusb \
	-I$(BSP)/third-party/CMSIS_6/CMSIS/RTOS2/Include \
	-I$(BSP)/platform/arch/aarch64 -I$(BSP)/platform/board/rk3568-itx \
	-idirafter $(LINUX)/include -I$(LINUX)/include/uapi \
	-I$(LINUX)/arch/arm64/include -I$(LINUX)/arch/arm64/include/uapi

KPI_CFLAGS := $(COMMON) $(KPI_INC) -Wall -Wextra -Wno-unused-parameter \
	-Wno-sign-compare -Wno-missing-field-initializers \
	-Wno-address-of-packed-member -Wno-type-limits

# --- targets -----------------------------------------------------------------
$(OBJ)/%.o: $(LINUXKPI_DIR)/%.c
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(KPI_CFLAGS) -c $< -o $@

$(PORT_OBJ)/%.o: $(ROOT)/ports/%.c
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(KPI_CFLAGS) -c $< -o $@

$(KPI_LIB): $(KPI_OBJS) $(PORT_OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@ $^
	@printf '  AR  %s (%s objects)\n' '$(patsubst $(ROOT)/%,%,$@)' '$(words $(KPI_OBJS) $(PORT_OBJS))'

kpi: $(KPI_LIB)

check:
	@bash $(ROOT)/tools/check-license.sh
	@test -d '$(LINUX_KERNEL_DIR)' || { echo "LINUX_KERNEL_DIR missing: $(LINUX_KERNEL_DIR)" >&2; exit 1; }
	@test -d '$(LINUXKPI_DIR)' || { echo "LINUXKPI_DIR missing: $(LINUXKPI_DIR)" >&2; exit 1; }
	@test -d '$(LINUXKPI_GPL_DIR)' || { echo "LINUXKPI_GPL_DIR missing: $(LINUXKPI_GPL_DIR)" >&2; exit 1; }
	@echo "kpi sources: $(words $(KPI_SRCS)) external + $(words $(PORT_SRCS)) ports"

fetch:
	@$(ROOT)/tools/fetch-linux.sh
	@$(ROOT)/tools/fetch-linuxkpi.sh
	@$(ROOT)/tools/fetch-firmware.sh

clean:
	rm -rf $(BUILD)

.PHONY: kpi check fetch clean
