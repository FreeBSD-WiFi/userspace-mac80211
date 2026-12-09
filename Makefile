# SPDX-License-Identifier: BSD-3-Clause
#
# wifi-stack-rtos build entry (S4: compile/link closure first, image later).
#
# One source list, two compile domains:
#   - linuxkpi/   BSD-3.  Its include path intentionally does NOT contain
#                 external/linux/include, so a GPL header cannot be pulled in
#                 by accident (ADR-0003 / docs/GPL-SOURCES.md §4).
#   - LINUX_KERNEL_DIR  GPL-2.0 (rtw88 dual).  The pinned kernel tree supplies
#                 the GPL sources and the real cfg80211/mac80211 headers; the
#                 linuxkpi face shadows the kernel's linux/* and asm/* headers
#                 (docs/GPL-SOURCES.md §4).
#
# Targets:
#   make fetch        materialize external/linux + external/firmware
#   make check        license gate + source-list sanity
#   make census       compile every listed TU, write build/census/summary.*
#   make combined     ld -r the produced objects, dump nm -u (closure metric)
#   make clean
#
# The image target (tools/build-image.sh) is added in S4.3; this file exists to
# measure the closure before any board work.

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BSP ?= $(ROOT)/..
LINUX_KERNEL_DIR ?= $(ROOT)/external/linux
LINUX := $(LINUX_KERNEL_DIR)
BUILD ?= $(ROOT)/build
OBJ := $(BUILD)/obj
GEN := $(BUILD)/gen
GEN_KERNEL := $(BUILD)/gen-kernel
GEN_GPL := $(BUILD)/gen-gpl

CC := aarch64-none-elf-gcc
LD := aarch64-none-elf-ld
OPT ?= -O2

SOURCES_FILE := $(ROOT)/manifests/linux-b98a1dfd.sources
SRCS := $(shell sed -e 's/#.*//' -e 's/[[:space:]]*$$//' $(SOURCES_FILE) | grep -v '^$$')
BSD_SRCS := $(filter linuxkpi/%,$(SRCS))
GPL_SRCS := $(filter external/linux/%,$(SRCS))
OTHER_SRCS := $(filter-out linuxkpi/% external/linux/%,$(SRCS))
OBJS := $(addprefix $(OBJ)/,$(SRCS:.c=.o))
DEPS := $(OBJS:.o=.d)

# --- flags -------------------------------------------------------------------
#
# -fno-strict-aliasing is the house rule for every imported Linux TU: the
# rtw88 aggregate checksum was once optimised away under strict aliasing.
# -mgeneral-regs-only keeps the kernel code off FP/SIMD (the image does not
# save them), and -mstrict-align matches the BSP's contract.
KCONTRACT := -fno-strict-aliasing -fno-strict-overflow -fno-delete-null-pointer-checks
COMMON := $(OPT) -g -std=gnu11 -ffreestanding -fno-builtin -fno-stack-protector \
	$(KCONTRACT) -march=armv8-a -mgeneral-regs-only -mstrict-align \
	-mno-outline-atomics -ffunction-sections -fdata-sections \
	-ffile-prefix-map=$(ROOT)=. -MMD -MP \
	-include $(ROOT)/manifests/build-defs-rtos.h \
	-include $(GEN)/generated/autoconf.h

INC_BSD := -I$(ROOT)/linuxkpi -I$(ROOT)/linuxkpi/include \
	-I$(ROOT)/linuxkpi/skbuff -I$(ROOT)/linuxkpi/usb \
	-I$(BSP)/platform -I$(BSP)/platform/os/cmsis2 \
	-I$(BSP)/third-party/CMSIS_6/CMSIS/RTOS2/Include
INC_GPL := -I$(GEN_GPL) -I$(GEN_KERNEL) -I$(GEN_KERNEL)/uapi $(INC_BSD) -I$(GEN) \
	-I$(LINUX)/include -I$(LINUX)/include/uapi \
	-I$(LINUX)/arch/arm64/include -I$(LINUX)/arch/arm64/include/uapi \
	-I$(GEN_KERNEL) \
	-I$(LINUX)/drivers/net/wireless/realtek/rtw88

# The kernel TUs are upstream bytes: their warnings are not this repo's
# warning debt. Errors still stop the build; the census counts them.
BSD_CFLAGS := $(COMMON) $(INC_BSD) -Wall -Wextra
GPL_CFLAGS := $(COMMON) $(INC_GPL) -w

# --- generated config --------------------------------------------------------
CONFIG_H := $(GEN)/generated/autoconf.h

$(CONFIG_H): $(ROOT)/manifests/config-mac80211.h
	@mkdir -p $(dir $@)
	@cp $< $@

$(GEN)/generated/utsrelease.h: $(ROOT)/manifests/config-mac80211.h
	@mkdir -p $(dir $@)
	@printf '#define UTS_RELEASE "7.3.0-rc2-rtos"\n' > $@

$(GEN)/generated/uapi/linux/version.h: $(ROOT)/manifests/config-mac80211.h
	@mkdir -p $(dir $@)
	@printf '#define LINUX_VERSION_CODE 459520\n#define KERNEL_VERSION(a,b,c) (((a) << 16) + ((b) << 8) + (c))\n' > $@

$(GEN)/generated/bounds.h: $(ROOT)/manifests/config-mac80211.h
	@mkdir -p $(dir $@)
	@: > $@

$(GEN_KERNEL)/uapi/asm/stat.h:
	@mkdir -p $(dir $@)
	@printf '#include <asm-generic/stat.h>\n' > $@

$(GEN_KERNEL)/uapi/asm/types.h:
	@mkdir -p $(dir $@)
	@printf '#include <asm-generic/types.h>\n' > $@

$(GEN_KERNEL)/asm/percpu_types.h:
	@mkdir -p $(dir $@)
	@printf '#include <asm-generic/percpu_types.h>\n' > $@

$(GEN_KERNEL)/asm/cpucap-defs.h: $(LINUX)/arch/arm64/tools/cpucaps
	@mkdir -p $(dir $@)
	@awk -f $(LINUX)/arch/arm64/tools/gen-cpucaps.awk $< > $@

$(GEN_KERNEL)/asm/sysreg-defs.h: $(LINUX)/arch/arm64/tools/sysreg
	@mkdir -p $(dir $@)
	@awk -f $(LINUX)/arch/arm64/tools/gen-sysreg.awk $< > $@

$(GEN_KERNEL)/asm/kernel-hwcap.h: $(LINUX)/arch/arm64/tools/gen-kernel-hwcaps.sh $(LINUX)/arch/arm64/include/uapi/asm/hwcap.h
	@mkdir -p $(dir $@)
	@sh -e $(LINUX)/arch/arm64/tools/gen-kernel-hwcaps.sh $(LINUX)/arch/arm64/include/uapi/asm/hwcap.h > $@

# Two kernel-core headers are not part of the BSD face: the real linux/types.h
# carries the uid/gid/dev/pid vocabulary every cfg80211/mac80211 header uses,
# and the real linux/compiler.h carries the __cold/__noreturn attributes the
# same headers declare. In the GPL domain they pass through; the BSD domain
# keeps the smaller face and never sees external/linux.
$(GEN_GPL)/linux/types.h: $(LINUX_KERNEL_DIR)/include/linux/types.h
	@mkdir -p $(dir $@)
	@printf '#include "%s"\n' '$(abspath $<)' > $@

$(GEN_GPL)/linux/compiler.h: $(LINUX_KERNEL_DIR)/include/linux/compiler.h
	@mkdir -p $(dir $@)
	@printf '#include "%s"\n' '$(abspath $<)' > $@

$(GEN_GPL)/linux/time.h: $(LINUX_KERNEL_DIR)/include/linux/time.h
	@mkdir -p $(dir $@)
	@printf '#include "%s"\n' '$(abspath $<)' > $@

# The BSD face also spells the log2 helpers (as macros/one inline). The real
# kernel header declares the same names; in the GPL domain the kernel's
# definitions win, so drop the face's spellings before including it.
$(GEN_GPL)/linux/log2.h: $(LINUX_KERNEL_DIR)/include/linux/log2.h
	@mkdir -p $(dir $@)
	@printf '%s\n' \
	  '#undef ilog2' \
	  '#undef __roundup_pow_of_two' '#undef roundup_pow_of_two' \
	  '#undef __rounddown_pow_of_two' '#undef rounddown_pow_of_two' \
	  '#define is_power_of_2 __wifi_kernel_is_power_of_2' \
	  '#include "$(abspath $(LINUX_KERNEL_DIR)/include/linux/log2.h)"' > $@

config: $(CONFIG_H) $(GEN)/generated/utsrelease.h \
	$(GEN)/generated/uapi/linux/version.h $(GEN)/generated/bounds.h \
	$(GEN_KERNEL)/uapi/asm/stat.h $(GEN_KERNEL)/uapi/asm/types.h $(GEN_KERNEL)/asm/percpu_types.h $(GEN_KERNEL)/asm/cpucap-defs.h $(GEN_KERNEL)/asm/sysreg-defs.h $(GEN_KERNEL)/asm/kernel-hwcap.h $(GEN_GPL)/linux/types.h $(GEN_GPL)/linux/compiler.h $(GEN_GPL)/linux/time.h $(GEN_GPL)/linux/log2.h

# --- compile -----------------------------------------------------------------
$(OBJ)/linuxkpi/%.o: $(ROOT)/linuxkpi/%.c $(CONFIG_H) $(GEN_KERNEL)/uapi/asm/stat.h
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(BSD_CFLAGS) -c $< -o $@

$(OBJ)/external/linux/%.o: $(LINUX)/%.c $(CONFIG_H) $(GEN_KERNEL)/uapi/asm/stat.h $(GEN_KERNEL)/uapi/asm/types.h $(GEN_KERNEL)/asm/percpu_types.h $(GEN_KERNEL)/asm/cpucap-defs.h $(GEN_KERNEL)/asm/sysreg-defs.h $(GEN_KERNEL)/asm/kernel-hwcap.h $(GEN_GPL)/linux/types.h $(GEN_GPL)/linux/compiler.h $(GEN_GPL)/linux/time.h $(GEN_GPL)/linux/log2.h
	@mkdir -p $(dir $@)
	@printf '  CC  %s\n' '$(patsubst $(ROOT)/%,%,$<)'
	@$(CC) $(GPL_CFLAGS) -c $< -o $@

objs: $(OBJS)

census: config
	@mkdir -p $(BUILD)/census
	-@$(MAKE) --no-print-directory -j4 objs -k >$(BUILD)/census/build.log 2>&1
	@python3 $(ROOT)/tools/census.py --sources $(SOURCES_FILE) \
		--log $(BUILD)/census/build.log --obj $(OBJ) \
		--out $(BUILD)/census

combined: objs
	@mkdir -p $(BUILD)/closure
	@$(LD) -r -o $(BUILD)/closure/combined.o $(OBJS)
	@: > $(BUILD)/closure/nm-u.txt
	@aarch64-none-elf-nm -u $(BUILD)/closure/combined.o > $(BUILD)/closure/nm-u.txt || true
	@printf 'undefined symbols: %s\n' "$$(wc -l < $(BUILD)/closure/nm-u.txt)"
	@printf 'objects: %s\n' "$$(echo $(OBJS) | wc -w)"

check: config
	@bash $(ROOT)/tools/check-license.sh
	@test -z '$(OTHER_SRCS)' || { echo "unknown source group: $(OTHER_SRCS)" >&2; exit 1; }
	@test -n '$(BSD_SRCS)' -a -n '$(GPL_SRCS)' || { echo "source list is incomplete" >&2; exit 1; }
	@test -d '$(LINUX_KERNEL_DIR)' || { echo "LINUX_KERNEL_DIR missing: $(LINUX_KERNEL_DIR)" >&2; exit 1; }
	@echo "source list: $(words $(SRCS)) TUs ($(words $(BSD_SRCS)) BSD, $(words $(GPL_SRCS)) GPL)"
	@echo "LINUX_KERNEL_DIR: $(LINUX_KERNEL_DIR)"

fetch:
	@$(ROOT)/tools/fetch-linux.sh
	@$(ROOT)/tools/fetch-firmware.sh

clean:
	rm -rf $(BUILD)

.PHONY: config objs census combined check fetch clean
