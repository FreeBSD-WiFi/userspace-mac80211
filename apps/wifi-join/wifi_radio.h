/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_radio.h
 * @brief   The radio bring-up shared by the scan, station and AP cases.
 *
 * wifi_radio.c owns the console/lock, the KPI log sink, the firmware
 * registration, the ZeroCD switch (when the chip has one), the USB bring-up
 * and the netdev wait.  wifi_radio_probe() stops at the netdev/wiphy;
 * wifi_radio_attach() adds dev_open and the EAPOL egress bind for the
 * role-specific files (wifi_sta.c, apps/wifi-ap/main.c).
 */
#ifndef WIFI_RADIO_H
#define WIFI_RADIO_H

#include <stdint.h>

struct net_device;
struct wiphy;

/* The one radio netdev and its wiphy.  Defined in wifi_radio.c; the station
 * file and the AP case read them after wifi_radio_attach(), the scan cases
 * after wifi_radio_probe(). */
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

/* Probe, firmware, efuse/chip init, ZeroCD (8821CU), netdev wait.  Prints the
 * chip/firmware/mac anchors under `tag`; does not open the netdev or bind the
 * egress.  0 on success. */
int wifi_radio_probe(const char *tag);

/* wifi_radio_probe() plus dev_open and the EAPOL egress bind.  Only compiled
 * in images that select CASE_USES_NETIF (station/AP).  0 on success. */
int wifi_radio_attach(const char *tag);

/* The radio net_device and its wiphy (NULL before probe succeeds). */
struct net_device *wifi_sta_netdev(void);
struct net_device *wifi_radio_netdev(void);
struct wiphy *wifi_radio_wiphy(void);

/* The driver's "failed to get tx report from firmware" log count. */
unsigned long wifi_sta_tx_report_purges(void);

/* Print the libusb ZLP-stage counters under `tag` (no-op on the direct
 * backend).  Scan and station cases use it to witness the URB_ZERO_PACKET
 * path at a frame-length boundary. */
void wifi_radio_usb_zlp(const char *tag);

/* Anchor helpers: one console line with a hex/mac value, under the console
 * lock. */
void wifi_say_tag_hex(const char *tag, const char *label, unsigned value);
void wifi_say_tag_mac(const char *tag, const char *label,
    const unsigned char *m);

#endif /* WIFI_RADIO_H */
