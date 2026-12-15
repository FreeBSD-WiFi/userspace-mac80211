/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_zerocd.h
 * @brief   RTL8821CU ZeroCD (0bda:1a2b) -> Wi-Fi (0bda:c820) switch.
 *
 * First-party, EHCI/libusb only.  The sequence and the exact UFI CBW bytes are
 * recorded in runs/rtw88/2026-12-15-8821cu-ehci/modeswitch-protocol.md; this
 * helper does not carry an MSC stack and does not touch the GPL tree.
 */
#ifndef WIFI_ZEROCD_H
#define WIFI_ZEROCD_H

/* Non-static in every radio case (wifi_radio.c / wifi-probe/main.c). */
void usb_console_line(const char *fmt, ...);

/*
 * Wait for either the target c820 or the ZeroCD 1a2b, run StandardEject if the
 * ZeroCD personality is present, and wait for c820 to re-enumerate.
 * Returns 0 when c820 is present (with *switched = 1 if EJECT ran), -1 on
 * failure.  `switched` may be NULL.
 */
int wifi_zerocd_ensure(const char *tag, int *switched);

#endif /* WIFI_ZEROCD_H */
