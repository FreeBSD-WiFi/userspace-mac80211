/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_sta.c
 * @brief   The 8822BU station bring-up shared by the board cases.
 *
 * Shape taken from the S5 join case (apps/wifi-join/main.c at the S5 close-out)
 * and moved here unchanged apart from the anchor tag: one case reads the
 * anchors as `wifi-join: ...`, the throughput case as `wifi-tput: ...`. The
 * comments that explain each step live with the step, because a future fix to
 * the join path must land in exactly one file.
 *
 * The control plane is ADR-0004/0007: scan/connect/key go through the nl80211
 * shim into cfg80211/mac80211, EAPOL reaches this task through the netdev
 * egress' EAPOL sink, and the PSK is a build input (never printed).
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"
#include "usb_domain.h"
#include "usb_glue.h"
#include "usbh_core.h"

/* After newlib/BSP: the KPI face defines kernel attribute macros. */
#if WIFI_BACKEND_CHERRYUSB
#include "lkpi_usb_cherryusb.h"
#else
#include "lkpi_usb_libusb.h"
#endif
#include "linuxkpi_usb.h"
#include "generated/autoconf.h"
#include "linux80211/stack_config.h"
#include "linux80211/driver_config.h"
#include "linux80211/nl80211_probe.h"
#include "linux80211/net.h"
#if !defined(CONFIG_STA_OPEN)
#include "sta_psk.h"
#endif
#include "wifi_sta.h"
#include "wifi_radio.h"
#include "linux80211/sta_wpa.h"
#include "linux80211/sta_drv.h"


#include <linux/if_ether.h>
#include <linux/ieee80211.h>
#include <linux/netdevice.h>
#include <linux/random.h>
#include <net/cfg80211.h>
#include <net/mac80211.h>
#include <net/net_namespace.h>

#define PROBE_VID	0x0bdaU
#define PROBE_PID	0xb82cU
#define PROBE_INTF	2U
#define PROBE_BUS	WIFI_STA_BUS

#define EAPOL_RING	4u

extern const unsigned char rtw8822b_fw_data[];
extern const size_t rtw8822b_fw_size;
extern void lkpi_usb_init(void);
extern void lkpi_log_sink_register(void (*sink)(ulog_level_t level,
    const char *line));

/* The linuxkpi USB engine hands every driver completion over from its drain
 * thread: for this line that is rtw88's receive re-arm, the transmit status
 * handoff and the TX pull.  The engine's default band is osPriorityNormal; on
 * this board that sits below the TCP/IP thread (band 5) and the KPI BH
 * workers, and the resulting re-arm delay was measured as silent 802.11 frame
 * loss with a TCP retransmission sawtooth (F7c/F7d).  Run the drain above the
 * TCP/IP thread.  A measurement arm may override the value on the command
 * line (make DRAINBAND=n); this default is the delivery value. */
#ifndef WIFI_USB_DRAIN_BAND
#define WIFI_USB_DRAIN_BAND	6u
#endif

/* --- state the fops and the join use ------------------------------------- */

static uint8_t g_bssid[6];
static int g_netif_up;

/* the console/lock, g_dev and g_wiphy live in wifi_radio.c */
static uint8_t g_ap[6];
static uint8_t g_sta[6];
static int g_freq;
static uint8_t g_rsn[64];
static unsigned g_rsn_len;

/* --- the case face -------------------------------------------------------- */

#ifndef WIFI_BA
#define WIFI_BA	1
#endif

#if WIFI_BA
/*
 * T2 downlink lever, moved out of the throughput case into the station
 * bring-up (ADR-0010, 2026-12-13).  rtw88's own trigger chain
 * (rtw_txq_check_agg -> ba_work -> ieee80211_start_tx_ba_session) never
 * establishes a session (deq_ampdu stayed 0 and the AP showed enable=0), while
 * this same entry called by hand from the case returned rc=0 for TIDs 0..7 and
 * lifted the AP->DUT downlink from 44 to 70-76 Mbit/s.  The BA must be part of
 * the delivery image, not of a case, so it lives here; the per-TID return codes
 * stay in the transcript as the first scene (a -EINVAL here means the station's
 * HT/WME state is not ready yet, which is what the rtw88 trigger hits).
 */
/* Phase policy for the throughput case: the uplink phase must not run with
 * always-on TX BA.  The 2026-12-13 T2 air round measured 2/2 up-phase
 * tx_stuck (>=2000 ms) when BA stayed on across the down/up transition, and
 * its delivery candidate tore the sessions down after the downlink; that
 * image ran 2/2 clean, and this round's n5 reproduced the stall (75 s /
 * 140 s).  The mechanism (the mac80211 calls) lives here in the first-party
 * station layer; the CASE decides when its phases need it.  Reopening the
 * always-on question needs the up-phase stall root-caused (2026-12-13-t2-fix
 * RUN section 5).
 *
 * The start is armed by wifi_sta_netif_up before the case's first phase.  A
 * case that interleaves down/up/down must call wifi_sta_ba_start() again before
 * each later downlink phase: after the stop that precedes an uplink phase the
 * AP's TID-0 session is gone and a later downlink window would otherwise run
 * without the BA lever (the 2026-12-15 T1 boot measured 77/44/44 Mbit/s with
 * the AP's tid0 enable states 1/0/0).  The caller owns that phase policy. */
void
wifi_sta_ba_stop(const char *tag)
{
	struct net_device *dev = g_dev;
	struct ieee80211_vif *vif;
	struct ieee80211_sta *sta;
	unsigned tid, stopped = 0u;

	if (dev == NULL || dev->ieee80211_ptr == NULL)
		return;
	vif = wdev_to_ieee80211_vif(dev->ieee80211_ptr);
	if (vif == NULL) {
		usb_console_line("%s: ba stop vif=absent", tag);
		return;
	}
	sta = ieee80211_find_sta(vif, g_bssid);
	if (sta == NULL) {
		usb_console_line("%s: ba stop sta=absent", tag);
		return;
	}
	for (tid = 0u; tid < 8u; tid++) {
		int rc = ieee80211_stop_tx_ba_session(sta, (u16)tid);

		if (rc == 0)
			stopped++;
		usb_console_line("%s: ba stop tid=%u rc=%d", tag, tid, rc);
	}
	usb_console_line("%s: ba stopped n=%u", tag, stopped);
}

void
wifi_sta_ba_start(const char *tag)
{
	struct net_device *dev = g_dev;
	struct ieee80211_vif *vif;
	struct ieee80211_sta *sta;
	unsigned tid, started = 0u;

	if (dev == NULL || dev->ieee80211_ptr == NULL)
		return;
	vif = wdev_to_ieee80211_vif(dev->ieee80211_ptr);
	if (vif == NULL) {
		usb_console_line("%s: ba vif=absent", tag);
		return;
	}
	sta = ieee80211_find_sta(vif, g_bssid);
	if (sta == NULL) {
		usb_console_line("%s: ba sta=absent", tag);
		return;
	}
	for (tid = 0u; tid < 8u; tid++) {
		int rc = ieee80211_start_tx_ba_session(sta, (u16)tid, 0);

		if (rc == 0)
			started++;
		usb_console_line("%s: ba start tid=%u rc=%d", tag, tid, rc);
	}
	usb_console_line("%s: ba started n=%u", tag, started);
}
#else
void
wifi_sta_ba_start(const char *tag)
{
	(void)tag;
}
void
wifi_sta_ba_stop(const char *tag)
{
	(void)tag;
}
#endif

int
wifi_sta_attach(const char *tag)
{
	int rc;

	if (tag == NULL)
		return -1;
	rc = wifi_radio_attach(tag);
	if (rc != 0)
		return rc;

	{
		struct lkpi_sta_cfg cfg;
		unsigned eapol_tx = 0u, eapol_rx = 0u, drop = 0u;
		unsigned ptk = 0u, gtk = 0u, key_fail = 0u;
		unsigned waited = 0u;
		unsigned char bssid[6];
		int state = -1;
		int freq;

		/* The NXP entry starts the supplicant only after it can find the
		 * wireless lwIP netif (net_get_sta_interface); the netif must
		 * therefore exist before lkpi_sta_start.  The app's own
		 * wifi_sta_netif_up call after attach is then a no-op. */
		if (wifi_sta_netif_up(tag) != 0)
			return -1;
		memset(&cfg, 0, sizeof(cfg));
		cfg.ssid = WIFI_STA_AP_SSID;
#if defined(CONFIG_STA_OPEN)
		/* The band arm joins an open AP: association is the gate and no
		 * 4-way/key is expected (sta_wpa.c accepts a NULL passphrase). */
		cfg.psk = NULL;
#else
		cfg.psk = STA_PSK_VALUE;
#endif
		cfg.freq_mhz = (int)WIFI_STA_AP_FREQ_MHZ;
		rc = lkpi_sta_start(&cfg);
		if (rc != 0) {
			usb_console_line("%s: FAIL E1 supplicant start rc=%d",
			    tag, rc);
			return -1;
		}
		while (waited < 60000u) {
			state = lkpi_sta_state();
			if (lkpi_sta_ready())
				break;
			(void)osDelay(100u);
			waited += 100u;
		}
		lkpi_sta_counts(&eapol_tx, &eapol_rx, &drop, &ptk, &gtk,
		    &key_fail);
		usb_console_line("%s: sta state=%d waited_ms=%u", tag, state,
		    waited);
		usb_console_line("%s: eapol tx=%u rx=%u drop=%u", tag,
		    eapol_tx, eapol_rx, drop);
		usb_console_line("%s: key ptk=%u gtk=%u fail=%u", tag, ptk, gtk,
		    key_fail);
		if (!lkpi_sta_ready()) {
			usb_console_line("%s: FAIL E1 wpa_state=%d", tag, state);
			return -1;
		}
		memset(bssid, 0, sizeof(bssid));
		(void)lkpi_sta_drv_connected(bssid);
		memcpy(g_bssid, bssid, 6);
		freq = lkpi_nl80211_link_freq(g_dev);
		usb_console_line("%s: PASS E1", tag);
		usb_console_line("%s: PASS E2", tag);
		usb_console_line("%s: join done mac=%02x:%02x:%02x:%02x:%02x:%02x "
		    "bssid=%02x:%02x:%02x:%02x:%02x:%02x freq=%d", tag,
		    g_dev->dev_addr[0], g_dev->dev_addr[1], g_dev->dev_addr[2],
		    g_dev->dev_addr[3], g_dev->dev_addr[4], g_dev->dev_addr[5],
		    bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5],
		    freq);
		return 0;
	}
}

int
wifi_sta_netif_up(const char *tag)
{
	char mac[6];

	if (tag == NULL)
		return -1;
	if (g_netif_up) {
		usb_console_line("%s: netif up already ip=" WIFI_STA_IP,
		    tag);
		/* The NXP path brings the netif up before the supplicant starts
		 * (the entry needs it); the BA sessions belong after the join,
		 * so this later call is where they are armed. */
		wifi_sta_ba_start(tag);
		return 0;
	}
	if (lkpi_net_wlan_up(WIFI_STA_IP, WIFI_STA_MASK, WIFI_STA_GW,
	    mac) != 0) {
		usb_console_line("%s: FAIL E3 netif up", tag);
		return -1;
	}
	wifi_say_tag_mac(tag, "netif up mac=", (const unsigned char *)mac);
	usb_console_line("%s: netif up ip=" WIFI_STA_IP " mask=" WIFI_STA_MASK,
	    tag);
	usb_console_line("%s: PASS E3", tag);
	g_netif_up = 1;
	/* BA after the netdev is up: the 2026-12-13 T2 air round's working
	 * kick ran at this point (attach + netif up, then the first data),
	 * and this round measured a TID-0 ADDBA that stayed unaggregated
	 * (42.016 Mbit/s, AP tid0 enable=0) when the start ran inside the
	 * attach instead (D1 n6).  Keeping it here is still the first-party
	 * station layer's job; the case only owns its phase policy. */
	wifi_sta_ba_start(tag);
	return 0;
}

int
wifi_sta_ping(const char *tag, unsigned count, unsigned payload_len,
    unsigned timeout_ms, struct lkpinetif_ping_report *out)
{
	int rc;

	if (tag == NULL || out == NULL)
		return -1;
	rc = lkpinetif_net_ping(WIFI_STA_GW, count, payload_len, timeout_ms,
	    out);
	usb_console_line("%s: ping tx=%u rx=%u rtt_ms=%u/%u/%u", tag, out->tx,
	    out->rx, out->rtt_min_ms, out->rtt_avg_ms, out->rtt_max_ms);
	return rc;
}

const uint8_t *
wifi_sta_bssid(void)
{
	return g_bssid;
}
