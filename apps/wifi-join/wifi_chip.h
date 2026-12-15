/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_chip.h
 * @brief   The one compile-time description of the radio chip in this image.
 *
 * One image is built for one chip (WIFI_CHIP in Kconfig).  The profile selects
 * the rtw88 source manifest and the firmware blob; this header carries the USB
 * identity, the busid, the interface, the netdev name and the ZeroCD pair the
 * first-party bring-up reads.  The 8822B values are exactly the constants the
 * station/AP cases used before this file existed; 8821C is the EHCI1 path that
 * starts as ZeroCD 0bda:1a2b and must be switched to 0bda:c820 first.
 *
 * The chip description is not a runtime probe: a dual-chip image is out of
 * scope for the first 8821CU round, so every case can use these as compile-time
 * constants (including the tput controller counters, which keep their 8822B
 * bus through WIFI_STA_BUS).
 */
#ifndef WIFI_CHIP_H
#define WIFI_CHIP_H

#include <stddef.h>

#if defined(CONFIG_WIFI_CHIP_8821C)

#if WIFI_BACKEND_CHERRYUSB
#error "RTL8821CU support is libusb-only in this round; use BACKEND_LIBUSB"
#endif
#if defined(CONFIG_CASE_TPUT)
#error "RTL8821CU throughput images are not part of this round"
#endif

#define WIFI_CHIP_NAME		"rtl8821cu"
#define WIFI_CHIP_VID		0x0bdaU
#define WIFI_CHIP_PID		0xc820U
#define WIFI_CHIP_INTF		2U
#define WIFI_CHIP_BUS		1U
#define WIFI_CHIP_NETDEV	"wlan0"

#define WIFI_CHIP_HAS_ZEROCD	1
#define WIFI_CHIP_ZEROCD_VID	0x0bdaU
#define WIFI_CHIP_ZEROCD_PID	0x1a2bU
#define WIFI_CHIP_ZEROCD_INTF	0U

#define WIFI_CHIP_FW_NAME	"rtw88/rtw8821c_fw.bin"
extern const unsigned char rtw8821c_fw_data[];
extern const size_t rtw8821c_fw_size;
#define WIFI_CHIP_FW_DATA	rtw8821c_fw_data
#define WIFI_CHIP_FW_SIZE	rtw8821c_fw_size

#else

#define WIFI_CHIP_NAME		"rtl8822bu"
#define WIFI_CHIP_VID		0x0bdaU
#define WIFI_CHIP_PID		0xb82cU
#define WIFI_CHIP_INTF		2U
#define WIFI_CHIP_BUS		3U
#define WIFI_CHIP_NETDEV	"wlan0"

#define WIFI_CHIP_HAS_ZEROCD	0
#define WIFI_CHIP_ZEROCD_VID	0U
#define WIFI_CHIP_ZEROCD_PID	0U
#define WIFI_CHIP_ZEROCD_INTF	0U

#define WIFI_CHIP_FW_NAME	"rtw88/rtw8822b_fw.bin"
extern const unsigned char rtw8822b_fw_data[];
extern const size_t rtw8822b_fw_size;
#define WIFI_CHIP_FW_DATA	rtw8822b_fw_data
#define WIFI_CHIP_FW_SIZE	rtw8822b_fw_size

#endif /* CONFIG_WIFI_CHIP_8821C */

#endif /* WIFI_CHIP_H */
