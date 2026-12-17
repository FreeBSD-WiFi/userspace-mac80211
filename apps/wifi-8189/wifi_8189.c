/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_8189.c
 * @brief   RTL8189FTV SDIO line: attach over the LinuxKPI SDIO engine and the
 *          BSP generic SDIO host interface, then the real cfg80211/nl80211
 *          open join or the NXP WPA2 supplicant, the lwIP netif and the ping
 *          arms.
 *
 * Everything below the vendor driver is the existing stack: the SDIO engine
 * speaks Linux sdio_func semantics and reaches the card through the BSP
 * interface, the driver registers a cfg80211 wiphy and a netdev, and the
 * control path is the same nl80211 handler dispatch the 8822BU cases use.
 * This file only composes those pieces; it owns no MLME, no key handling and
 * no 802.11 state machine.
 */

#include "wifi_8189.h"

#include <string.h>

#include "os/cmsis2/cmsis2.h"

#include "wifi_log.h"

#include "linuxkpi_core.h"
#include "linux80211/linux80211.h"
#include "linux80211/lkpi_sdio_backend.h"
#include "linux80211/net.h"
#include "linux80211/nl80211_probe.h"
#include "linux80211/sta_drv.h"
#include "linux80211/sta_wpa.h"
#include "linuxkpi_sdio.h"
#include "lkpi_sdio_bsp.h"

#ifdef CONFIG_CASE_USES_PSK
#include "sta_psk.h"
#endif

#include <linux/etherdevice.h>
#include <linux/mmc/sdio_func.h>
#include <linux/netdevice.h>
#include <net/cfg80211.h>
#include <net/net_namespace.h>

/* The vendor driver's module parameters.  The driver has no insmod channel on
 * the RTOS image, so the case states the same values the Linux GT round passed:
 * power management and LPS off; the attach case raises only the driver's own
 * log level so the firmware/probe lines reach the serial evidence. */
extern int rtw_power_mgnt;
extern int rtw_lps_level;
extern unsigned int rtw_drv_log_level;

#define RTW_LOG_ERR		2	/* _DRV_ERR_ */
#define RTW_LOG_INFO		4	/* _DRV_INFO_ */
#define PS_MODE_ACTIVE		0
#define LPS_OFF			0

#define WIFI_8189_WAIT_MS	30000u
#define WIFI_8189_SCAN_WAIT_MS	20000u
#define WIFI_8189_JOIN_WAIT_MS	20000u
#define WIFI_8189_POLL_MS	100u

static void
wifi_8189_mac_str(char out[18], const unsigned char mac[6])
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
wifi_8189_wait_netdev(const char *tag, struct wifi_8189_link *link,
    unsigned timeout_ms, int verbose, int open)
{
	unsigned int waited = 0u;
	struct net_device *dev = NULL;
	struct lkpi_sdio_stats stats;
	struct lkpi_sdio_bus_info bus;
	char mac[18];
	unsigned int funcs;
	int rc;

	while (waited < timeout_ms) {
		dev = dev_get_by_name(&init_net, "wlan0");
		if (dev != NULL && dev->ieee80211_ptr != NULL &&
		    dev->ieee80211_ptr->wiphy != NULL)
			break;
		dev = NULL;
		(void)osDelay(WIFI_8189_POLL_MS);
		waited += WIFI_8189_POLL_MS;
	}
	if (dev == NULL) {
		memset(&stats, 0, sizeof(stats));
		lkpi_sdio_stats_get(&stats);
		WLOG_ALWAYS("%s: FAIL no wlan0/wiphy after %u ms "
		    "(cards=%u drivers=%u probes=%u errors=%u)", tag, waited,
		    stats.cards, stats.drivers, stats.probes, stats.errors);
		return -1;
	}

	memset(link, 0, sizeof(*link));
	link->dev = dev;
	link->wiphy = dev->ieee80211_ptr->wiphy;
	memcpy(link->mac, dev->dev_addr, 6);
	wifi_8189_mac_str(mac, link->mac);
	WLOG_ALWAYS("%s: wlan0 present=1 ifindex=%d mac=%s",
	    tag, dev->ifindex, mac);

	memset(&stats, 0, sizeof(stats));
	memset(&bus, 0, sizeof(bus));
	lkpi_sdio_stats_get(&stats);
	lkpi_sdio_bus_info_get(&bus);
	funcs = 0u;
	{
		struct sdio_func *f1 = lkpi_sdio_func(1u);

		if (f1 != NULL)
			funcs = 1u;
	}
	WLOG_ALWAYS("%s: sdio cards=%u drivers=%u probes=%u funcs=%u "
	    "io_direct=%u io_extended=%u errors=%u clock=%u "
	    "width=%u blk=%u blk_max=%u max_req=%u", tag,
	    stats.cards, stats.drivers, stats.probes, funcs,
	    stats.io_direct, stats.io_extended, stats.errors,
	    bus.clock_hz, bus.bus_width, bus.blk_size,
	    bus.blk_max, bus.max_req_size);
	(void)verbose;

	if (open) {
		rc = dev_open(dev);
		WLOG_ALWAYS("%s: start rc=%d", tag, rc);
		if (rc != 0) {
			WLOG_ALWAYS("%s: FAIL dev_open rc=%d", tag, rc);
			return -1;
		}
	} else {
		WLOG_ALWAYS("%s: start skipped (interface left down for role switch)",
		    tag);
	}
	return 0;
}

int
wifi_8189_attach_ex(const char *tag, struct wifi_8189_link *link, int verbose,
    int open)
{
	if (tag == NULL || link == NULL)
		return -1;

	lkpi_core_init();
	WLOG_ALWAYS("%s: core ready", tag);

	rtw_power_mgnt = PS_MODE_ACTIVE;
	rtw_lps_level = LPS_OFF;
	rtw_drv_log_level = verbose ? (unsigned int)RTW_LOG_INFO :
	    (unsigned int)RTW_LOG_ERR;

	/* The BSP SDIO backend before the engine starts; the vendor driver is
	 * registered by its module_init entry, so the walk comes before start. */
	lkpi_sdio_bsp_install();
	lkpi_module_init_run();
	WLOG_ALWAYS("%s: initcalls run", tag);

	lkpi_sdio_start();
	/* The measured station line ran the adaptive pump cadence with the
	 * fairness yield; keep that as this line's default rather than the
	 * polled-host fixed shape that stalled the earlier line. */
	lkpi_sdio_pump_mode_set(LKPI_SDIO_PUMP_MODE_ADAPTIVE);
	lkpi_sdio_pump_yield_set(true);
	if (WIFI_SDIO_PUMP_PRIO > 0) {
		lkpi_sdio_pump_prio_level_set((unsigned int)WIFI_SDIO_PUMP_PRIO);
		WLOG_ALWAYS("%s: sdio pump prio level=%u", tag,
		    (unsigned int)WIFI_SDIO_PUMP_PRIO);
	}
	if (WIFI_SDIO_PUMP_IRQ) {
		int irq_st;

		irq_st = lkpi_sdio_pump_irq_set(true);
		WLOG_ALWAYS("%s: sdio pump irq=%s st=%d", tag,
		    irq_st == 0 ? "on" : "refused", irq_st);
	}

	return wifi_8189_wait_netdev(tag, link, WIFI_8189_WAIT_MS, verbose, open);
}

int
wifi_8189_attach(const char *tag, struct wifi_8189_link *link, int verbose)
{
	return wifi_8189_attach_ex(tag, link, verbose, 1);
}

int
wifi_8189_netif_up(const char *tag, struct wifi_8189_link *link)
{
	char netif_mac[6];
	int rc;

	if (tag == NULL || link == NULL)
		return -1;
	memcpy(netif_mac, link->mac, 6);
	rc = lkpi_net_wlan_up(WIFI_8189_BOARD_IP, WIFI_8189_BOARD_MASK,
	    WIFI_8189_AP_IP, netif_mac);
	WLOG_ALWAYS("%s: netif up rc=%d name=wlan0 ip=%s/%s",
	    tag, rc, WIFI_8189_BOARD_IP, WIFI_8189_BOARD_MASK);
	return rc;
}

int
wifi_8189_netif_up_ap(const char *tag, struct wifi_8189_link *link)
{
	char netif_mac[6];
	int rc;

	if (tag == NULL || link == NULL)
		return -1;
	memcpy(netif_mac, link->mac, 6);
	rc = lkpi_net_wlan_up("192.168.99.1", "255.255.255.0", NULL,
	    netif_mac);
	WLOG_ALWAYS("%s: netif up rc=%d name=wlan0 ip=192.168.99.1/255.255.255.0",
	    tag, rc);
	return rc;
}

int
wifi_8189_open_join(const char *tag, struct wifi_8189_link *link)
{
	unsigned char bssid[6];
	int freq = 0, sig = 0, rc;
	unsigned int waited;
	int connected = 0;
	char mac[18];

	if (tag == NULL || link == NULL || link->dev == NULL ||
	    link->wiphy == NULL)
		return -1;

	rc = lkpi_nl80211_trigger_scan(link->dev, WIFI_8189_AP_SSID,
	    WIFI_8189_AP_FREQ_MHZ);
	WLOG_ALWAYS("%s: scan ssid=%s freq=%u rc=%d", tag, WIFI_8189_AP_SSID,
	    WIFI_8189_AP_FREQ_MHZ, rc);
	if (rc != 0)
		return -1;

	for (waited = 0u; waited < WIFI_8189_SCAN_WAIT_MS;
	     waited += WIFI_8189_POLL_MS) {
		if (lkpi_nl80211_bss_find(link->wiphy, WIFI_8189_AP_SSID,
		    bssid, &freq, &sig) == 0)
			break;
		(void)osDelay(WIFI_8189_POLL_MS);
	}
	if (waited >= WIFI_8189_SCAN_WAIT_MS) {
		/* The directed scan missed; the wildcard scan is the bench's
		 * fallback, the same shape the 7260 and 8822BU rounds use. */
		rc = lkpi_nl80211_trigger_scan(link->dev, NULL, 0u);
		WLOG_ALWAYS("%s: scan wildcard rc=%d", tag, rc);
		if (rc != 0) {
			WLOG_ALWAYS("%s: FAIL scan rc=%d", tag, rc);
			return -1;
		}
		for (waited = 0u; waited < WIFI_8189_SCAN_WAIT_MS;
		     waited += WIFI_8189_POLL_MS) {
			if (lkpi_nl80211_bss_find(link->wiphy,
			    WIFI_8189_AP_SSID, bssid, &freq, &sig) == 0)
				break;
			(void)osDelay(WIFI_8189_POLL_MS);
		}
	}
	if (waited >= WIFI_8189_SCAN_WAIT_MS) {
		WLOG_ALWAYS("%s: FAIL bss timeout (scan started, no BSS)", tag);
		return -1;
	}
	wifi_8189_mac_str(mac, bssid);
	WLOG_ALWAYS("%s: bss ssid=%s bssid=%s freq=%d signal_dbm=%d", tag,
	    WIFI_8189_AP_SSID, mac, freq, sig / 100);

	rc = lkpi_nl80211_connect(link->dev, WIFI_8189_AP_SSID, bssid,
	    (unsigned int)freq);
	WLOG_ALWAYS("%s: connect ssid=%s bssid=%s freq=%d rc=%d", tag,
	    WIFI_8189_AP_SSID, mac, freq, rc);
	if (rc != 0)
		return -1;

	for (waited = 0u; waited < WIFI_8189_JOIN_WAIT_MS;
	     waited += WIFI_8189_POLL_MS) {
		connected = lkpi_nl80211_connected(link->dev, link->bssid);
		if (connected == 1)
			break;
		if (connected < 0)
			break;
		(void)osDelay(WIFI_8189_POLL_MS);
	}
	if (connected != 1) {
		WLOG_ALWAYS("%s: FAIL connect timeout waited_ms=%u rc=%d",
		    tag, waited, connected);
		(void)lkpi_nl80211_disconnect(link->dev, 3u);
		return -1;
	}
	link->freq_mhz = freq;
	wifi_8189_mac_str(mac, link->bssid);
	WLOG_ALWAYS("%s: connected bssid=%s waited_ms=%u", tag, mac, waited);
	return 0;
}

#if defined(CONFIG_CASE_8189_STA_WPA2) || defined(CONFIG_CASE_8189_TPUT)
int
wifi_8189_wpa2_join(const char *tag, struct wifi_8189_link *link)
{
	struct lkpi_sta_cfg cfg;
	unsigned int waited = 0u;
	unsigned int eapol_tx = 0u, eapol_rx = 0u, drop = 0u;
	unsigned int ptk = 0u, gtk = 0u, key_fail = 0u;
	unsigned char bssid[6];
	int state = -1;
	int rc;
	char mac[18];

	if (tag == NULL || link == NULL)
		return -1;
	memset(&cfg, 0, sizeof(cfg));
	cfg.ssid = WIFI_8189_AP_SSID;
	cfg.psk = STA_PSK_VALUE;
	cfg.freq_mhz = (int)WIFI_8189_AP_FREQ_MHZ;

	rc = lkpi_sta_start(&cfg);
	WLOG_ALWAYS("%s: sta start rc=%d", tag, rc);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL supplicant start rc=%d", tag, rc);
		return -1;
	}

	while (waited < 60000u) {
		state = lkpi_sta_state();
		if (lkpi_sta_ready())
			break;
		(void)osDelay(WIFI_8189_POLL_MS);
		waited += WIFI_8189_POLL_MS;
	}
	lkpi_sta_counts(&eapol_tx, &eapol_rx, &drop, &ptk, &gtk, &key_fail);
	memset(bssid, 0, sizeof(bssid));
	(void)lkpi_sta_drv_connected(bssid);
	wifi_8189_mac_str(mac, bssid);
	WLOG_ALWAYS("%s: sta state=%d waited_ms=%u bssid=%s", tag, state,
	    waited, mac);
	WLOG_ALWAYS("%s: sta eapol tx=%u rx=%u drop=%u", tag, eapol_tx,
	    eapol_rx, drop);
	WLOG_ALWAYS("%s: sta key ptk=%u gtk=%u fail=%u", tag, ptk, gtk,
	    key_fail);
	if (!lkpi_sta_ready()) {
		WLOG_ALWAYS("%s: FAIL wpa_state=%d", tag, state);
		lkpi_sta_stop();
		return -1;
	}
	memcpy(link->bssid, bssid, 6);
	return 0;
}
#else
int
wifi_8189_wpa2_join(const char *tag, struct wifi_8189_link *link)
{
	(void)tag;
	(void)link;
	return -1;
}
#endif

int
wifi_8189_ping(const char *tag, unsigned count, unsigned payload_len,
    struct lkpinetif_ping_report *out)
{
	unsigned int rx = 0u, mn = 0u, avg = 0u, mx = 0u;
	int rc;

	rc = lkpi_net_ping(WIFI_8189_AP_IP, count, payload_len, 1000u,
	    &rx, &mn, &avg, &mx);
	if (out != NULL) {
		out->tx = count;
		out->rx = rx;
		out->rtt_min_ms = mn;
		out->rtt_avg_ms = avg;
		out->rtt_max_ms = mx;
	}
	WLOG_ALWAYS("%s: ping tx=%u rx=%u payload=%u rtt_ms=%u/%u/%u rc=%d",
	    tag, count, rx, payload_len, mn, avg, mx, rc);
	return (rc == 0 && rx == count) ? 0 : -1;
}

void
wifi_8189_diag(const char *tag)
{
	struct lkpinetif_diag diag;
	struct lkpinetif_stack_diag sd;

	memset(&diag, 0, sizeof(diag));
	memset(&sd, 0, sizeof(sd));
	lkpinetif_get_diag(&diag);
	lkpinetif_get_stack_diag(&sd);
	WLOG_ALWAYS("%s: diag rx_frames=%lu rx_bytes=%lu rx_arp_req=%lu "
	    "rx_arp_rep=%lu rx_ip=%lu rx_other=%lu rx_eapol=%lu "
	    "tx_frames=%lu tx_bytes=%lu tx_fail=%lu", tag,
	    diag.rx_frames, diag.rx_bytes, diag.rx_arp_req, diag.rx_arp_rep,
	    diag.rx_ip, diag.rx_other, diag.rx_eapol, diag.tx_frames,
	    diag.tx_bytes, diag.tx_fail);
	WLOG_ALWAYS("%s: lwip tcp_recv=%lu tcp_xmit=%lu tcp_drop=%lu "
	    "pbuf_err=%lu ip_drop=%lu", tag, sd.tcp_recv, sd.tcp_xmit,
	    sd.tcp_drop, sd.pbuf_err, sd.ip_drop);
}

void
wifi_8189_peer_window(const char *tag, unsigned ms)
{
	struct lkpinetif_diag before, after;
	struct lkpinetif_stack_diag sb, sa;

	memset(&before, 0, sizeof(before));
	memset(&after, 0, sizeof(after));
	memset(&sb, 0, sizeof(sb));
	memset(&sa, 0, sizeof(sa));
	lkpinetif_get_diag(&before);
	lkpinetif_get_stack_diag(&sb);
	WLOG_ALWAYS("%s: peer window ms=%u", tag, ms);
	(void)osDelay(ms);
	lkpinetif_get_diag(&after);
	lkpinetif_get_stack_diag(&sa);
	WLOG_ALWAYS("%s: window done ms=%u rx_frames=%lu rx_bytes=%lu "
	    "arp_req=%lu arp_rep=%lu ip=%lu other=%lu eapol=%lu tx_frames=%lu "
	    "tx_fail=%lu icmp_in=%lu", tag, ms,
	    after.rx_frames - before.rx_frames,
	    after.rx_bytes - before.rx_bytes,
	    after.rx_arp_req - before.rx_arp_req,
	    after.rx_arp_rep - before.rx_arp_rep,
	    after.rx_ip - before.rx_ip,
	    after.rx_other - before.rx_other,
	    after.rx_eapol - before.rx_eapol,
	    after.tx_frames - before.tx_frames,
	    after.tx_fail - before.tx_fail,
	    sa.icmp_in - sb.icmp_in);
}
