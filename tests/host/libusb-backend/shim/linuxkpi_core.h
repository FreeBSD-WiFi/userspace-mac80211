/* SPDX-License-Identifier: BSD-3-Clause */
/* Host-test subset of the KPI vocabulary the libusb backend uses. */
#ifndef _FAKE_LINUXKPI_CORE_H_
#define _FAKE_LINUXKPI_CORE_H_
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define ULOG_INFO_LEVEL 0
#define ULOG_ERROR_LEVEL 1
void lkpi_printf(int level, const char *fmt, ...);
#define __packed __attribute__((packed))
#endif
