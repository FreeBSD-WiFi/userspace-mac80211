/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    main.c
 * @brief   wifi-ap - S6: the selected chip as a 2.4 GHz AP, one client.
 *
 * The AP MLME is the imported NXP hostapd (ADR-0012): this case only brings
 * the radio up, switches the interface to AP, assembles the lwIP netif, applies
 * the one AP configuration and then reports the role's anchors.  Beacon,
 * auth/assoc, the AP-side 4-way and the station table are hostapd's.
 *
 * Anchors (the bench reads these; see tests/bench/wifi_ap.sh):
 *   wifi-ap: boot
 *   wifi-ap: wlan0 present=1 ifindex=<n> mac=<mac> iftype=<n>
 *   wifi-ap: chan freq=2432 present=<0|1> flags=0x<hex> can_beacon=<0|1>
 *   wifi-ap: set_iface rc=<n> type=<n>
 *   wifi-ap: start rc=<n>
 *   wifi-ap: netif up ip=192.168.99.1/24 mac=<mac>
 *   wifi-ap: security wpa2=<0|1> ssid=labwifi-rtos-ap channel=5 bcn_int=100 dtim_req=2
 *   wifi-ap: hostap start rc=<n> ready=<0|1>
 *   wifi-ap: link freq=<mhz>
 *   wifi-ap: PASS A1
 *   wifi-ap: waiting station ms=45000
 *   wifi-ap: sta n=<n> hostap=<n> mac=<mac>
 *   wifi-ap: PASS A2
 *   wifi-ap: wpa2 station sta=<n> ptk=<n> gtk=<n> fail=<n>
 *   wifi-ap: peer window ms=<n>
 *   wifi-ap: ping payload=<n> tx=20 rx=<n> rtt_ms=<min>/<avg>/<max>
 *   wifi-ap: PASS A3
 *   wifi-ap: tput up begin
 *   wifi-ap: tput up done type=<n> bytes=<n> ms=<n> kbit=<n>
 *   wifi-ap: tput down begin
 *   wifi-ap: tput down done type=<n> bytes=<n> ms=<n> kbit=<n> (report-only)
 *   wifi-ap: soak begin ms=1800000
 *   wifi-ap: soak done tx=<n> rx=<n> lost=<n> ms=<n>
 *   wifi-ap: PASS AP
 *   wifi-ap: FAIL <reason>
 *
 * These are the only per-state lines; hostap/supplicant debug output is at
 * MSG_INFO and goes through the same locked console sink, so no data-path
 * line is formatted per frame.
 */

#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"

#include "lkpinetif_seam.h"
#include "wifi_radio.h"
#include "wifi_chip.h"

#include "linux80211/hostap_ap.h"
#include "linux80211/hostap_drv.h"
#include "linux80211/nl80211_probe.h"
#include "linux80211/net.h"
#include "hostap_sta_view.h"

#include "generated/autoconf.h"
#include "linux80211/stack_config.h"

#include <linux/etherdevice.h>
#include <linux/netdevice.h>
#include <net/cfg80211.h>
#include <net/mac80211.h>

#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
#include "hostap_rx_census.h"
#endif

#if CONFIG_AP_WPA2
#include "sta_psk.h"
#define AP_PASSPHRASE	STA_PSK_VALUE
#define AP_WPA2_ENABLED	1
#else
#define AP_PASSPHRASE	NULL
#define AP_WPA2_ENABLED	0
#endif

#define AP_SSID		"labwifi-rtos-ap"
/* The profile selects the band through one frequency; the channel number and
 * the hostapd hw_mode are derived from it (2432 -> 2.4 GHz ch5 / 11g,
 * 5180 -> 5 GHz ch36 / 11a). */
#ifndef CONFIG_AP_FREQ_MHZ
#define AP_FREQ_MHZ	2432u
#else
#define AP_FREQ_MHZ	((unsigned int)CONFIG_AP_FREQ_MHZ)
#endif
#define AP_BEACON_INT	100u
#define AP_DTIM		2u
#define AP_BOARD_IP	"192.168.99.1"
#define AP_BOARD_MASK	"255.255.255.0"
#define AP_PEER_IP	"192.168.99.2"
#define AP_TCP_PORT	5001u

#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
/* The Pi mt7921u takes tens of seconds to scan and send its first auth frame;
 * the delivery case's 45 s station wait ends just before that.  The
 * diagnostic arm therefore gives the client a 120 s observation window and
 * parks after A2, so it never enters the 30 min soak. */
#define AP_WAIT_MS	120000u
#else
#define AP_WAIT_MS	45000u
#endif
#define AP_POLL_MS	100u
#define AP_PEER_WINDOW_MS 12000u
#define AP_SETTLE_MS	3000u
#define AP_PING_COUNT	20u
#define AP_PING_TIMEOUT_MS 300u
#define AP_PING_SMALL	56u
#define AP_PING_LARGE	1400u
#define AP_SOAK_MS	1800000u
#define AP_SOAK_STEP_MS	5000u
#define AP_TPUT_TIMEOUT_MS 60000u

#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
static void
ap_rx_diag_line(void)
{
	struct hostap_rx_census c;

	hostap_rx_census_get(&c);
	usb_console_line("wifi-ap: rxdiag entry_4=%lu entry_11=%lu "
	    "entry_11_ap=%lu cfg_4=%lu cfg_11=%lu seam_q_4=%lu "
	    "seam_q_11=%lu seam_d_4=%lu seam_d_11=%lu seam_drop_4=%lu "
	    "seam_drop_11=%lu seam_qmax=%lu evt_ok=%lu evt_fail=%lu "
	    "t_ms=%lu", c.entry[4], c.entry[11], c.entry_auth_ap,
	    c.cfg_seen[4], c.cfg_seen[11], c.queued[4], c.queued[11],
	    c.delivered[4], c.delivered[11], c.dropped[4],
	    c.dropped[11], c.queue_max, c.event_ok, c.event_fail,
	    (unsigned long)osKernelGetTickCount());
}
#endif

/*
 * The station has two truths: hostapd's association/authorization table and
 * mac80211's station table.  The mac80211 atomic iterator is the primary
 * read; if it reports nothing, confirm the hostapd station through cfg80211
 * (the same read userspace `iw station dump` uses) instead of treating a
 * zero iterator alone as "no station".  In this stack the iterator's KPI
 * translation unit is configured without the mac80211 stack symbols, so it
 * compiles as -EOPNOTSUPP; cfg80211 is the working read.
 */
static unsigned int
ap_lookup_station(struct net_device *dev, unsigned char peer[6])
{
	unsigned int mine = 0u;
	unsigned char found[1][6];
	unsigned char sta_mac[6];
	struct station_info sinfo;

	memset(found, 0, sizeof(found));
	(void)lkpi_nl80211_sta_count(dev, found, 1u, &mine);
	if (mine != 0u) {
		memcpy(peer, found[0], 6);
		return mine;
	}
	if (lkpi_hostap_first_sta_mac(sta_mac) == 0)
		return 0u;
	memset(&sinfo, 0, sizeof(sinfo));
	if (cfg80211_get_station(dev, sta_mac, &sinfo) != 0) {
		cfg80211_sinfo_release_content(&sinfo);
		return 0u;
	}
	cfg80211_sinfo_release_content(&sinfo);
	memcpy(peer, sta_mac, 6);
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	{
		struct wireless_dev *wdev = dev->ieee80211_ptr;
		struct ieee80211_hw *hw = NULL;
		struct ieee80211_sta *ksta = NULL;

		if (wdev != NULL && wdev->wiphy != NULL)
			hw = (struct ieee80211_hw *)wiphy_priv(wdev->wiphy);
		if (hw != NULL)
			ksta = ieee80211_find_sta_by_ifaddr(hw, sta_mac, NULL);
		usb_console_line("wifi-ap: DIAG station mac=%02x:%02x:%02x:%02x:"
		    "%02x:%02x cfg80211=1 find_sta=%d", sta_mac[0], sta_mac[1],
		    sta_mac[2], sta_mac[3], sta_mac[4], sta_mac[5],
		    ksta != NULL ? 1 : 0);
	}
#endif
	return 1u;
}

static void
ap_diag_line(const char *tag, const char *what)
{
	struct lkpinetif_diag d;

	memset(&d, 0, sizeof(d));
	lkpinetif_get_diag(&d);
	usb_console_line("%s: %s rx_frames=%lu rx_eapol=%lu rx_bytes=%lu "
	    "tx_frames=%lu tx_fail=%lu eapol_sink_null=%lu", tag, what,
	    d.rx_frames, d.rx_eapol, d.rx_bytes, d.tx_frames, d.tx_fail,
	    d.eapol_sink_null);
}

static int
ap_ping(const char *tag, unsigned payload)
{
	struct lkpinetif_ping_report r;
	int rc;

	memset(&r, 0, sizeof(r));
	rc = lkpinetif_net_ping(AP_PEER_IP, AP_PING_COUNT, payload,
	    AP_PING_TIMEOUT_MS, &r);
	usb_console_line("%s: ping payload=%u tx=%u rx=%u "
	    "rtt_ms=%u/%u/%u", tag, payload, r.tx, r.rx, r.rtt_min_ms,
	    r.rtt_avg_ms, r.rtt_max_ms);
	if (rc != 0 || r.rx != AP_PING_COUNT) {
		usb_console_line("%s: FAIL ping payload=%u rx=%u", tag, payload,
		    r.rx);
		return -1;
	}
	return 0;
}

static int
ap_tput_up(const char *tag)
{
	struct lkpinetif_tcp_report r;
	int rc;

	usb_console_line("%s: tput up begin", tag);
	memset(&r, 0, sizeof(r));
	if (lkpinetif_tcp_up_start(AP_PEER_IP, AP_TCP_PORT) != 0) {
		usb_console_line("%s: FAIL tput up start", tag);
		return -1;
	}
	rc = lkpinetif_tcp_up_wait(&r, AP_TPUT_TIMEOUT_MS);
	usb_console_line("%s: tput up done type=%d bytes=%lu ms=%u kbit=%u",
	    tag, r.type, r.bytes, r.ms, r.kbit);
	if (rc != 0 || r.ok == 0 || r.bytes == 0u) {
		usb_console_line("%s: FAIL tput up", tag);
		return -1;
	}
	return 0;
}

static int
ap_tput_down(const char *tag)
{
	struct lkpinetif_tcp_report r;
	int rc;

	usb_console_line("%s: tput down begin", tag);
	memset(&r, 0, sizeof(r));
	if (lkpinetif_tcp_down_start(AP_TCP_PORT) != 0) {
		usb_console_line("%s: FAIL tput down server", tag);
		return -1;
	}
	rc = lkpinetif_tcp_down_wait(&r, AP_TPUT_TIMEOUT_MS);
	usb_console_line("%s: tput down done type=%d bytes=%lu ms=%u kbit=%u",
	    tag, r.type, r.bytes, r.ms, r.kbit);
	/* report-only direction: no T6 verdict depends on this number */
	(void)rc;
	return 0;
}

static int
ap_soak(const char *tag)
{
	unsigned waited = 0u;
	unsigned tx = 0u, rx = 0u;
	unsigned char peer[6];

	usb_console_line("%s: soak begin ms=%u", tag, AP_SOAK_MS);
	while (waited < AP_SOAK_MS) {
		struct lkpinetif_ping_report r;
		unsigned start = waited;
		unsigned n = 0u;

		(void)lkpi_hostap_poll();
		memset(peer, 0, sizeof(peer));
		n = ap_lookup_station(g_dev, peer);
		memset(&r, 0, sizeof(r));
		tx++;
		if (lkpinetif_net_ping(AP_PEER_IP, 1u, AP_PING_SMALL,
		    AP_PING_TIMEOUT_MS, &r) == 0 && r.rx == 1u)
			rx++;
		(void)osDelay(AP_SOAK_STEP_MS);
		waited += AP_SOAK_STEP_MS;
		if (waited - start >= 300000u) {
			usb_console_line("%s: soak progress ms=%u station=%u "
			    "tx=%u rx=%u", tag, waited, n, tx, rx);
			ap_diag_line(tag, "soak diag");
		}
	}
	usb_console_line("%s: soak done tx=%u rx=%u lost=%u ms=%u", tag, tx,
	    rx, tx - rx, waited);
	return tx == rx ? 0 : -1;
}

static void
runner(void *arg)
{
	struct net_device *dev = NULL;
	struct wireless_dev *wdev;
	struct ieee80211_channel *chan;
	struct cfg80211_chan_def chandef;
	struct lkpi_hostap_cfg cfg;
	unsigned char mac[6];
	unsigned char peer[6];
	unsigned n = 0u, hostap_n = 0u;
	unsigned waited = 0u;
	unsigned ap_channel = (unsigned)ieee80211_frequency_to_channel(
	    (int)AP_FREQ_MHZ);
	int can_beacon = 0;
	int rc, freq;

	(void)arg;
	uart_early_puts("wifi-ap: boot\n");
	rc = wifi_radio_attach("wifi-ap");
	if (rc != 0)
		goto park;
	dev = g_dev;
	wdev = dev->ieee80211_ptr;
	if (wdev == NULL || wdev->wiphy == NULL) {
		usb_console_line("wifi-ap: FAIL no wireless_dev");
		goto park;
	}
	memcpy(mac, dev->dev_addr, 6);
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	hostap_rx_census_set_ap_mac(mac);
#endif
	usb_console_line("wifi-ap: %s present=1 ifindex=%d "
	    "mac=%02x:%02x:%02x:%02x:%02x:%02x iftype=%d",
	    WIFI_CHIP_NETDEV, dev->ifindex,
	    mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
	    (int)wdev->iftype);

	chan = ieee80211_get_channel(wdev->wiphy, (int)AP_FREQ_MHZ);
	if (chan != NULL) {
		cfg80211_chandef_create(&chandef, chan, NL80211_CHAN_HT20);
		can_beacon = cfg80211_reg_can_beacon(wdev->wiphy, &chandef,
		    NL80211_IFTYPE_AP) ? 1 : 0;
	}
	usb_console_line("wifi-ap: chan freq=%u present=%d flags=0x%08x "
	    "can_beacon=%d", AP_FREQ_MHZ, chan != NULL ? 1 : 0,
	    chan != NULL ? (unsigned)chan->flags : 0u, can_beacon);
	if (chan == NULL || !can_beacon) {
		usb_console_line("wifi-ap: FAIL channel not beaconable");
		goto park;
	}

	if (netif_running(dev))
		(void)dev_close(dev);
	rc = lkpi_nl80211_set_interface(dev, NL80211_IFTYPE_AP);
	usb_console_line("wifi-ap: set_iface rc=%d type=%d", rc,
	    lkpi_nl80211_iftype(dev));
	if (rc != 0 || lkpi_nl80211_iftype(dev) != NL80211_IFTYPE_AP) {
		usb_console_line("wifi-ap: FAIL set_iface rc=%d type=%d", rc,
		    lkpi_nl80211_iftype(dev));
		goto park;
	}
	rc = dev_open(dev);
	usb_console_line("wifi-ap: start rc=%d", rc);
	if (rc != 0) {
		usb_console_line("wifi-ap: FAIL dev_open rc=%d", rc);
		goto park;
	}

	{
		char netif_mac[6];

		rc = lkpi_net_wlan_up(AP_BOARD_IP, AP_BOARD_MASK, NULL,
		    netif_mac);
		if (rc != 0) {
			usb_console_line("wifi-ap: FAIL netif up rc=%d", rc);
			goto park;
		}
		usb_console_line("wifi-ap: netif up ip=" AP_BOARD_IP "/24 "
		    "mac=%02x:%02x:%02x:%02x:%02x:%02x",
		    (unsigned char)netif_mac[0], (unsigned char)netif_mac[1],
		    (unsigned char)netif_mac[2], (unsigned char)netif_mac[3],
		    (unsigned char)netif_mac[4], (unsigned char)netif_mac[5]);
	}

	memset(&cfg, 0, sizeof(cfg));
	cfg.ifname = WIFI_CHIP_NETDEV;
	cfg.ssid = AP_SSID;
	cfg.channel = ap_channel;
	cfg.beacon_int = AP_BEACON_INT;
	cfg.dtim = AP_DTIM;
	cfg.passphrase = AP_PASSPHRASE;
	cfg.freq_mhz = AP_FREQ_MHZ;
	cfg.hw_mode = AP_FREQ_MHZ >= 5000u ? LKPI_HOSTAP_MODE_11A :
	    LKPI_HOSTAP_MODE_11G;
	usb_console_line("wifi-ap: security wpa2=%d ssid=%s channel=%u "
	    "bcn_int=%u dtim_req=%u", AP_WPA2_ENABLED, AP_SSID,
	    ap_channel, AP_BEACON_INT, AP_DTIM);
	rc = lkpi_hostap_start(&cfg);
	usb_console_line("wifi-ap: hostap start rc=%d ready=%d", rc,
	    lkpi_hostap_ready());
	if (rc != 0 || !lkpi_hostap_ready()) {
		usb_console_line("wifi-ap: FAIL hostap start rc=%d", rc);
		goto park;
	}
	freq = lkpi_nl80211_link_freq(dev);
	usb_console_line("wifi-ap: link freq=%d", freq);
	usb_console_line("wifi-ap: PASS A1");

	usb_console_line("wifi-ap: waiting station ms=%u", AP_WAIT_MS);
	{
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
		unsigned last_diag = 0u;

		ap_rx_diag_line();
#endif
		memset(peer, 0, sizeof(peer));
		while (waited < AP_WAIT_MS) {
			unsigned mine = 0u;

			(void)lkpi_hostap_poll();
			mine = ap_lookup_station(dev, peer);
			if (mine != 0u) {
				n = mine;
				break;
			}
			(void)osDelay(AP_POLL_MS);
			waited += AP_POLL_MS;
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
			if (waited - last_diag >= 5000u) {
				last_diag = waited;
				ap_rx_diag_line();
			}
#endif
		}
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
		ap_rx_diag_line();
#endif
	}
	hostap_n = (unsigned)lkpi_hostap_sta_count();
	usb_console_line("wifi-ap: sta n=%u hostap=%u mac=%02x:%02x:%02x:%02x:"
	    "%02x:%02x", n, hostap_n, peer[0], peer[1], peer[2], peer[3],
	    peer[4], peer[5]);
	if (n == 0u) {
		usb_console_line("wifi-ap: FAIL no station");
		goto park;
	}

#if AP_WPA2_ENABLED
	{
		unsigned ptk = 0u, gtk = 0u, fail = 0u;
		unsigned wpa_wait = 0u;

		while (wpa_wait < AP_WAIT_MS) {
			(void)lkpi_hostap_poll();
			lkpi_hostap_key_counts(&ptk, &gtk, &fail);
			if (lkpi_hostap_wpa2_sta_count() > 0 && ptk > 0u)
				break;
			(void)osDelay(AP_POLL_MS);
			wpa_wait += AP_POLL_MS;
		}
		usb_console_line("wifi-ap: wpa2 station sta=%d ptk=%u gtk=%u "
		    "fail=%u", lkpi_hostap_wpa2_sta_count(), ptk, gtk, fail);
		if (lkpi_hostap_wpa2_sta_count() <= 0 || ptk == 0u) {
			usb_console_line("wifi-ap: FAIL wpa2 4-way");
			goto park;
		}
	}
#endif
	usb_console_line("wifi-ap: PASS A2");
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	usb_console_line("wifi-ap: DIAG stop after A2");
	goto park;
#endif

	usb_console_line("wifi-ap: peer window ms=%u", AP_PEER_WINDOW_MS);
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
	ap_diag_line("wifi-ap", "pre-ping diag");
	if (ap_ping("wifi-ap", AP_PING_SMALL) != 0)
		goto park;
	if (ap_ping("wifi-ap", AP_PING_LARGE) != 0)
		goto park;
	ap_diag_line("wifi-ap", "post-ping diag");
	usb_console_line("wifi-ap: PASS A3");

	/* T6.4: AP -> client is the board's lwIP sender against the Pi's iperf2
	 * server; the client -> AP window is report-only. */
	if (ap_tput_up("wifi-ap") != 0)
		goto park;
	(void)ap_tput_down("wifi-ap");

	if (ap_soak("wifi-ap") != 0) {
		usb_console_line("wifi-ap: FAIL soak ping loss");
		goto park;
	}
	usb_console_line("wifi-ap: PASS AP");
park:
	uart_early_puts("wifi-ap: parked\n");
	for (;;)
		(void)osDelay(1000u);
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "wifi-ap",
		.priority = osPriorityNormal,
		.stack_size = 65536u,
	};

	uart_early_init();
	uart_early_puts("wifi-ap: boot\n");
	if (osKernelInitialize() != osOK)
		for (;;) { }
	console_line_init();
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
