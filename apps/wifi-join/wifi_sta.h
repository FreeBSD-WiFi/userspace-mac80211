/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_sta.h
 * @brief   The station bring-up shared by the board cases (selected chip).
 *
 * One home for the sequence every radio case needs before it can measure or
 * judge anything: log sink, KPI init, firmware registration, USB bring-up
 * (the selected backend and chip), rtw88 probe and the radio netdev, the
 * WPA2-PSK/CCMP join (scan -> RSN check -> auth/assoc -> 4-way -> key install
 * -> port authorized) and the static netif.
 * The S5 join case and the S5 throughput case both call this file; a fix lands
 * once, and each case only owns its own verdicts.
 *
 * Anchors are printed under a case tag ("wifi-join" / "wifi-tput") because the
 * console transcript is the evidence: the tag is the case's identity, and the
 * anchors inside keep the shape the S5 run established. The PSK is a build
 * input (build/sta_psk -> build/gen/sta_psk.h); key material is never printed.
 */

#ifndef WIFI_STA_H
#define WIFI_STA_H

#include <stdint.h>

#include "lkpinetif_seam.h"
#include "wifi_radio.h"
#include "wifi_chip.h"

/* The bench AP and the static station address used by the S5/S6 cases. */
#define WIFI_STA_AP_SSID	"labwifi-ar-ht20s"
#define WIFI_STA_AP_FREQ_MHZ	2432U
#define WIFI_STA_IP		"192.168.99.2"
#define WIFI_STA_MASK		"255.255.255.0"
#define WIFI_STA_GW		"192.168.99.1"
#define WIFI_STA_TCP_PORT	5001U
/* The USB bus the selected chip sits on.  Kept as the legacy station name for
 * the 8822B throughput counters; 8821C throughput images are out of scope and
 * rejected in wifi_chip.h. */
#define WIFI_STA_BUS		WIFI_CHIP_BUS

/* Case-facing console line: the BSP library's log macros and the USB host
 * stack's own log calls resolve to this symbol, so it must stay non-static and
 * be linked exactly once (this file supplies it for every radio case). */
void usb_console_line(const char *fmt, ...);
/* The wlan0 netdev and the joined AP's BSSID (for the cfg80211 station view,
 * i.e. the driver's rate-adaptation txrate and the mac80211's rxrate). */
struct net_device;
struct net_device *wifi_sta_netdev(void);
const uint8_t *wifi_sta_bssid(void);
/* Console lock for callers that must format AND write under one lock (the
 * hot-histogram builder).  Returns 0 in a restricted/pre-scheduler context. */
int wifi_console_lock(void);
void wifi_console_unlock(void);

/* Create the console's line mutex.  Call once from the case's main() after
 * osKernelInitialize() and before the first task starts: the anchors this
 * console carries are consumed by the bench harness, and two tasks printing
 * at once split them (see console_line_write). */
void console_line_init(void);

/*
 * Everything up to and including the WPA2 join, with the anchors under `tag`:
 *   <tag>: firmware bytes=<n>
 *   <tag>: mac=<mac>
 *   <tag>: crypto kat rc=<n>
 *   <tag>: scan rc=<n> / bss bssid=... / assoc connected=1 ... / PASS E1
 *   <tag>: eapol msg1=... / PASS E2
 *   <tag>: join done mac=<mac> bssid=<mac> freq=<mhz>
 * Returns 0 when wlan0 exists and the 4-way completed, a negative value with a
 * FAIL line otherwise. The post-attach USB census window starts here.
 */
int wifi_sta_attach(const char *tag);

/* Static address on mac80211's netdev carried by the lwIP egress. */
int wifi_sta_netif_up(const char *tag);

/* The TX BA mechanism (ADR-0010): the station layer owns the mac80211 calls,
 * the throughput case owns its phase policy and calls these before an uplink
 * phase and again before a later downlink phase.  With the profile built
 * without STATION_BA both are harmless no-ops. */
void wifi_sta_ba_start(const char *tag);
void wifi_sta_ba_stop(const char *tag);

/* One ICMP echo arm at the AP, with the report anchor under `tag`. */
int wifi_sta_ping(const char *tag, unsigned count, unsigned payload_len,
    unsigned timeout_ms, struct lkpinetif_ping_report *out);

/* The transmit-report purge warnings the driver emitted on this boot ("failed
 * to get tx report from firmware", counted where the log sink sees them). A
 * purged report means frames were dropped waiting for a firmware C2H answer;
 * the throughput case reports it as a per-phase count. */
unsigned long wifi_sta_tx_report_purges(void);

#endif /* WIFI_STA_H */
