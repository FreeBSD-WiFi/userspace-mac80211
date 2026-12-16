/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    ap_8189.c
 * @brief   RTL8189FTV SDIO AP case: vendor native AP MLME + imported hostapd
 *          beacon/WPA2/key seam, with the wifi-ap: anchors the existing AP
 *          bench and judge read.
 *
 * The FullMAC vendor driver owns auth/assoc in firmware/driver
 * (CONFIG_NATIVEAP_MLME); hostapd owns the beacon template, the AP-side
 * 4-way and the key installs.  The port forwards cfg80211_new_sta /
 * cfg80211_del_sta_sinfo into hostapd in task context, so this file only
 * prints the gate anchors and the read-only vendor AP/security gauges.
 */

#include "wifi_8189.h"

#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "wifi_log.h"
#include "linux80211/hostap_ap.h"
#include "linux80211/hostap_drv.h"
#include "linux80211/rtl8189fs_view.h"
#include "linux80211/nl80211_probe.h"
#include "linux80211/net.h"
#include "linux80211/stack_config.h"
#include "hostap_sta_view.h"

#include <linux/etherdevice.h>
#include <linux/ieee80211.h>
#include <linux/netdevice.h>
#include <net/cfg80211.h>

#if CONFIG_AP_WPA2
#include "sta_psk.h"
#define AP_PASSPHRASE		STA_PSK_VALUE
#define AP_WPA2_ENABLED		1
#else
#define AP_PASSPHRASE		NULL
#define AP_WPA2_ENABLED		0
#endif

#define AP_TAG			"wifi-ap"
#define AP_SSID			"labwifi-rtos-ap"
#ifndef CONFIG_AP_FREQ_MHZ
#define AP_FREQ_MHZ		2432u
#else
#define AP_FREQ_MHZ		((unsigned int)CONFIG_AP_FREQ_MHZ)
#endif
#define AP_BOARD_IP		"192.168.99.1"
#define AP_PEER_IP		"192.168.99.2"
#define AP_BOARD_MASK		"255.255.255.0"
#define AP_BEACON_INT		100u
#define AP_DTIM			2u
#define AP_WAIT_MS		45000u
#define AP_POLL_MS		100u
#define AP_PEER_WINDOW_MS	12000u
#define AP_SETTLE_MS		3000u
#define AP_PING_COUNT		20u
#define AP_PING_TIMEOUT_MS	300u
#define AP_PING_SMALL		56u
#define AP_PING_LARGE		1400u

static void
ap_mac_str(char out[18], const unsigned char mac[6])
{
	static const char hex[] = "0123456789abcdef";
	unsigned int i, j;

	for (i = 0u, j = 0u; i < 6u; i++) {
		out[j++] = hex[(mac[i] >> 4) & 0x0fu];
		out[j++] = hex[mac[i] & 0x0fu];
		if (i != 5u)
			out[j++] = ':';
	}
	out[j] = '\0';
}

static int
ap_fail(const char *reason)
{
	WLOG_ALWAYS("%s: FAIL %s", AP_TAG, reason != NULL ? reason : "unknown");
	return -1;
}

static void
ap_diag_line(const char *what)
{
	struct rtl8189f_ap_diag ad;
	struct rtl8189f_sec_diag sd;
	struct lkpinetif_diag d;
	unsigned q = 0u, drop = 0u, delivered = 0u;
	unsigned ptk = 0u, gtk = 0u, kfail = 0u;
	unsigned etx = 0u, erx = 0u, edrop = 0u;
	char mac[18];
	unsigned first_mac = 0u;

	memset(&ad, 0, sizeof(ad));
	memset(&sd, 0, sizeof(sd));
	memset(&d, 0, sizeof(d));
	if (lkpi_rtl8189fs_ap_diag_get(&ad) == 0 && ad.nr_sta > 0u) {
		ap_mac_str(mac, ad.sta[0].mac);
		first_mac = 1u;
	} else {
		unsigned char m[6];
		memset(m, 0, sizeof(m));
		if (lkpi_hostap_first_sta_mac(m) != 0) {
			ap_mac_str(mac, m);
			first_mac = 1u;
		}
	}
	(void)lkpi_rtl8189fs_sec_diag_get(&sd);
	lkpinetif_get_diag(&d);
	lkpi_hostap_sta_queue_counts(&q, &drop, &delivered);
	lkpi_hostap_key_counts(&ptk, &gtk, &kfail);
	lkpi_hostap_eapol_counts(&etx, &erx, &edrop);
	WLOG_ALWAYS("%s: apdiag %s fwstate=0x%x ap_state=%u bstart_bss=%u "
	    "ch=%u bcn=%u nr_sta=%u tx_pkts=%u rx_pkts=%u sec=%u/%u/%u "
	    "hostap_sta=%d ptk=%u gtk=%u kfail=%u eapol=%u/%u/%u "
	    "sta_q=%u/%u/%u rx=%lu/%lu tx=%lu/%lu tx_fail=%lu arp=%lu/%lu "
	    "mac=%s",
	    AP_TAG, what, ad.fwstate, ad.ap_state, ad.bstart_bss,
	    ad.cur_channel, ad.bcn_interval, ad.nr_sta, ad.tx_pkts,
	    ad.rx_pkts, sd.valid, sd.binstall_grpkey, sd.grp_privacy,
	    lkpi_hostap_sta_count(), ptk, gtk, kfail, etx, erx, edrop,
	    q, drop, delivered, d.rx_frames, d.rx_bytes, d.tx_frames,
	    d.tx_bytes, d.tx_fail, d.rx_arp_req, d.rx_arp_rep,
	    first_mac ? mac : "(none)");
}

static unsigned
ap_vendor_sta(unsigned char peer[6])
{
	struct rtl8189f_ap_diag ad;

	memset(&ad, 0, sizeof(ad));
	if (lkpi_rtl8189fs_ap_diag_get(&ad) != 0 || ad.nr_sta == 0u)
		return 0u;
	memcpy(peer, ad.sta[0].mac, 6);
	return ad.nr_sta;
}

static int
ap_ping(unsigned payload)
{
	struct lkpinetif_ping_report r;
	int rc;

	memset(&r, 0, sizeof(r));
	rc = lkpinetif_net_ping(AP_PEER_IP, AP_PING_COUNT, payload,
	    AP_PING_TIMEOUT_MS, &r);
	WLOG_ALWAYS("%s: ping payload=%u tx=%u rx=%u rtt_ms=%u/%u/%u",
	    AP_TAG, payload, r.tx, r.rx, r.rtt_min_ms, r.rtt_avg_ms,
	    r.rtt_max_ms);
	if (rc != 0 || r.rx != AP_PING_COUNT)
		return -1;
	return 0;
}

int
wifi_8189_ap_run(const char *tag)
{
	struct wifi_8189_link link;
	struct net_device *dev;
	struct wireless_dev *wdev;
	struct ieee80211_channel *chan;
	struct cfg80211_chan_def chandef;
	struct lkpi_hostap_cfg cfg;
	unsigned char mac[6], peer[6];
	char macstr[18];
	unsigned n = 0u, hostap_n = 0u, waited = 0u;
	unsigned ap_channel;
	int can_beacon = 0;
	int rc;

	if (tag == NULL)
		return -1;
	WLOG_ALWAYS("%s: boot", AP_TAG);
	memset(&link, 0, sizeof(link));
	memset(peer, 0, sizeof(peer));
	/*
	 * The vendor wiphy's HT/band capabilities are filled by
	 * rtw_cfg80211_init_wiphy() on netdev_open(); leave the interface closed
	 * here and cfg80211_reg_can_beacon() would see no HT cap and reject the
	 * channel.  Open as station, then close and switch the down interface to
	 * AP as the handoff's bring-up order describes.
	 */
	rc = wifi_8189_attach(tag, &link, 0);
	if (rc != 0)
		return ap_fail("attach");
	dev = link.dev;
	if (dev == NULL) {
		(void)ap_fail("no netdev");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	wdev = dev->ieee80211_ptr;
	memcpy(mac, dev->dev_addr, 6);
	ap_mac_str(macstr, mac);
	WLOG_ALWAYS("%s: wlan0 present=1 ifindex=%d mac=%s iftype=%d",
	    AP_TAG, dev->ifindex, macstr, wdev != NULL ? (int)wdev->iftype :
	    -1);
	if (wdev == NULL || wdev->wiphy == NULL) {
		(void)ap_fail("no wireless_dev");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	ap_channel = (unsigned)ieee80211_frequency_to_channel(
	    (int)AP_FREQ_MHZ);
	chan = ieee80211_get_channel(wdev->wiphy, (int)AP_FREQ_MHZ);
	if (chan != NULL) {
		cfg80211_chandef_create(&chandef, chan, NL80211_CHAN_HT20);
		can_beacon = cfg80211_reg_can_beacon(wdev->wiphy, &chandef,
		    NL80211_IFTYPE_AP) ? 1 : 0;
	}
	WLOG_ALWAYS("%s: chan freq=%u present=%d flags=0x%08x can_beacon=%d",
	    AP_TAG, AP_FREQ_MHZ, chan != NULL ? 1 : 0,
	    chan != NULL ? (unsigned)chan->flags : 0u, can_beacon);
	if (chan == NULL || !can_beacon) {
		(void)ap_fail("channel not beaconable");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}

	if (netif_running(dev))
		(void)dev_close(dev);
	rc = lkpi_nl80211_set_interface(dev, NL80211_IFTYPE_AP);
	WLOG_ALWAYS("%s: set_iface rc=%d type=%d", AP_TAG, rc,
	    lkpi_nl80211_iftype(dev));
	if (rc != 0 || lkpi_nl80211_iftype(dev) != NL80211_IFTYPE_AP) {
		(void)ap_fail("set_iface");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	rc = dev_open(dev);
	WLOG_ALWAYS("%s: start rc=%d", AP_TAG, rc);
	if (rc != 0) {
		(void)ap_fail("dev_open");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	rc = wifi_8189_netif_up_ap(tag, &link);
	if (rc != 0) {
		(void)ap_fail("netif up");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}

	memset(&cfg, 0, sizeof(cfg));
	cfg.ifname = "wlan0";
	cfg.ssid = AP_SSID;
	cfg.channel = ap_channel;
	cfg.beacon_int = AP_BEACON_INT;
	cfg.dtim = AP_DTIM;
	cfg.passphrase = AP_PASSPHRASE;
	cfg.freq_mhz = AP_FREQ_MHZ;
	cfg.hw_mode = LKPI_HOSTAP_MODE_11G;
	WLOG_ALWAYS("%s: security wpa2=%d ssid=%s channel=%u bcn_int=%u "
	    "dtim_req=%u", AP_TAG, AP_WPA2_ENABLED, AP_SSID, ap_channel,
	    AP_BEACON_INT, AP_DTIM);
	rc = lkpi_hostap_start(&cfg);
	WLOG_ALWAYS("%s: hostap start rc=%d ready=%d", AP_TAG, rc,
	    lkpi_hostap_ready());
	if (rc != 0 || !lkpi_hostap_ready()) {
		(void)ap_fail("hostap start");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	WLOG_ALWAYS("%s: link freq=%d", AP_TAG, lkpi_nl80211_link_freq(dev));
	ap_diag_line("after_start");
	WLOG_ALWAYS("%s: PASS A1", AP_TAG);

	waited = 0u;
	n = 0u;
	hostap_n = 0u;
	while (waited < AP_WAIT_MS) {
		(void)lkpi_hostap_poll();
		n = ap_vendor_sta(peer);
		hostap_n = (unsigned)lkpi_hostap_sta_count();
		if (n > 0u && hostap_n > 0u)
			break;
		(void)osDelay(AP_POLL_MS);
		waited += AP_POLL_MS;
	}
	ap_mac_str(macstr, peer);
	WLOG_ALWAYS("%s: sta n=%u hostap=%u mac=%s waited_ms=%u", AP_TAG,
	    n, hostap_n, macstr, waited);
	if (n == 0u || hostap_n == 0u) {
		ap_diag_line("no_station");
		(void)ap_fail(n == 0u ? "no station" :
		    "hostap station notification");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	ap_diag_line("station");

#if AP_WPA2_ENABLED
	{
		unsigned ptk = 0u, gtk = 0u, fail = 0u, wpa_wait = 0u;

		while (wpa_wait < AP_WAIT_MS) {
			(void)lkpi_hostap_poll();
			lkpi_hostap_key_counts(&ptk, &gtk, &fail);
			if (lkpi_hostap_wpa2_sta_count() > 0 && ptk > 0u)
				break;
			(void)osDelay(AP_POLL_MS);
			wpa_wait += AP_POLL_MS;
		}
		WLOG_ALWAYS("%s: wpa2 station sta=%d ptk=%u gtk=%u fail=%u",
		    AP_TAG, lkpi_hostap_wpa2_sta_count(), ptk, gtk, fail);
		if (lkpi_hostap_wpa2_sta_count() <= 0 || ptk == 0u) {
			ap_diag_line("wpa2_fail");
			(void)ap_fail("wpa2 4-way");
			WLOG_ALWAYS("%s: parked", AP_TAG);
			return -1;
		}
	}
#endif
	WLOG_ALWAYS("%s: PASS A2", AP_TAG);

	/* The client bench clears its neighbour entry after PASS A2; the
	 * window gives it time, then the first board->client ping and the
	 * client->board ping exercise the group-key ARP path. */
	WLOG_ALWAYS("%s: peer window ms=%u", AP_TAG, AP_PEER_WINDOW_MS);
	(void)osDelay(AP_PEER_WINDOW_MS);
	(void)osDelay(AP_SETTLE_MS);
	{
		struct lkpinetif_ping_report warm;
		unsigned i;

		for (i = 0u; i < 20u; i++) {
			memset(&warm, 0, sizeof(warm));
			if (lkpinetif_net_ping(AP_PEER_IP, 1u, AP_PING_SMALL,
			    AP_PING_TIMEOUT_MS, &warm) == 0 && warm.rx == 1u)
				break;
			(void)osDelay(250u);
		}
	}
	if (ap_ping(AP_PING_SMALL) != 0) {
		ap_diag_line("ping56_fail");
		(void)ap_fail("ping 56");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	if (ap_ping(AP_PING_LARGE) != 0) {
		ap_diag_line("ping1400_fail");
		(void)ap_fail("ping 1400");
		WLOG_ALWAYS("%s: parked", AP_TAG);
		return -1;
	}
	ap_diag_line("after_ping");
	WLOG_ALWAYS("%s: PASS A3", AP_TAG);

#if CONFIG_AP_STOP_AFTER_A3
	WLOG_ALWAYS("%s: parked", AP_TAG);
	return 0;
#else
	rc = wifi_8189_ap_tput_run(tag, &link);
	WLOG_ALWAYS("%s: parked", AP_TAG);
	return rc;
#endif
}
