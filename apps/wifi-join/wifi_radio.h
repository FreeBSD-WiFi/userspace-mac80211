/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_radio.h
 * @brief   The radio bring-up shared by the station and AP cases.
 *
 * wifi_radio.c owns the console/lock, the KPI log sink, the firmware
 * registration, the USB bring-up, wlan0 and dev_open.  The role-specific files
 * (wifi_sta.c, apps/wifi-ap/main.c) call this once and then own their own
 * control plane.
 */
#ifndef WIFI_RADIO_H
#define WIFI_RADIO_H

#include <stdint.h>

struct net_device;
struct wiphy;

/* The one wlan0 device and its wiphy.  Defined in wifi_radio.c; the station
 * file and the AP case both read them after wifi_radio_attach(). */
extern struct net_device *g_dev;
extern struct wiphy *g_wiphy;

/* Create the console line mutex and register the KPI/BSP console guards.  Call
 * once from the case's main() after osKernelInitialize() and before the first
 * task starts. */
void console_line_init(void);

/* The image's one console writer: format and write under one lock.  Also the
 * symbol the BSP USB stack's log calls resolve to; link exactly one owner. */
void usb_console_line(const char *fmt, ...);

/* The console lock for callers that must format AND write under one lock. */
int wifi_console_lock(void);
void wifi_console_unlock(void);

/* Probe, firmware, efuse/chip init, wlan0 wait, dev_open, EAPOL egress bind.
 * Prints the firmware/mac/wlan0 anchors under `tag`.  0 on success. */
int wifi_radio_attach(const char *tag);

/* The wlan0 net_device and its wiphy (NULL before attach succeeds). */
struct net_device *wifi_sta_netdev(void);
struct wiphy *wifi_radio_wiphy(void);

/* The driver's "failed to get tx report from firmware" log count. */
unsigned long wifi_sta_tx_report_purges(void);

/* Anchor helpers: one console line with a hex/mac value, under the console
 * lock. */
void wifi_say_tag_hex(const char *tag, const char *label, unsigned value);
void wifi_say_tag_mac(const char *tag, const char *label,
    const unsigned char *m);

#endif /* WIFI_RADIO_H */
