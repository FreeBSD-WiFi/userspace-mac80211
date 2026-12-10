/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    main.c
 * @brief   wifi-join - S5: WPA2-PSK/CCMP join, lwIP netif, ping and TCP.
 *
 * The boot brings up the same real stack as wifi-scan (rtw88 over libusb over
 * the KPI), then joins the bench AP with an in-image supplicant and hands the
 * mac80211 netdev to lwIP:
 *
 *   scan -> RSN IE check -> connect(auth/assoc) -> 4-way (msg1/2/3/4)
 *        -> key install + port authorized -> static netif -> ping -> TCP
 *
 * EAPOL RX reaches this app through the netdev egress' EAPOL sink (mac80211's
 * local netdev path, no control-port-over-nl80211; see ADR-0007); EAPOL TX goes
 * back through the same egress' transmit entry. Keys and port authorization go
 * through the nl80211 shim -> cfg80211 -> mac80211, never straight to rtw88.
 *
 * The PSK is a build input (build/sta_psk -> build/gen/sta_psk.h), never a
 * tracked file and never printed. Key material (PMK/PTK/GTK) is not printed.
 *
 * Anchors:
 *   wifi-join: boot
 *   wifi-join: crypto kat rc=<n>
 *   wifi-join: scan rc=<n>
 *   wifi-join: bss bssid=<mac> freq=<mhz> rsn=1 pairwise=CCMP akm=PSK
 *   wifi-join: connect rc=<n>
 *   wifi-join: assoc connected=1 bssid=<mac> progress=<bits>
 *   wifi-join: eapol msg1=1 msg3=<0|1> state=<n>
 *   wifi-join: key ptk_rc=<n> gtk_rc=<n> auth_rc=<n>
 *   wifi-join: netif up ip=192.168.99.2 mask=255.255.255.0 mac=<mac>
 *   wifi-join: ping tx=20 rx=<n> rtt_ms=<min>/<avg>/<max>
 *   wifi-join: tcp bytes=<n> ms=<n> kbit=<n>
 *   wifi-join: counters ...
 *   wifi-join: PASS E1..E8 / FAIL E<n> <reason>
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
#include "lkpi_usb_libusb.h"
#include "linuxkpi_usb.h"
#include "linux80211/stack_config.h"
#include "linux80211/driver_config.h"
#include "linux80211/nl80211_probe.h"
#include "linux80211/net.h"
#include "fw_registry.h"
#include "lkpinetif_seam.h"
#include "sta_crypto.h"
#include "sta_sm.h"
#include "sta_psk.h"

#include <linux/if_ether.h>
#include <linux/ieee80211.h>
#include <linux/netdevice.h>
#include <linux/random.h>
#include <net/cfg80211.h>
#include <net/net_namespace.h>

#define PROBE_VID	0x0bdaU
#define PROBE_PID	0xb82cU
#define PROBE_INTF	2U
#define PROBE_BUS	3U

#define AP_SSID		"labwifi-ar-ht20s"
#define AP_FREQ_MHZ	2432U
#define STA_IP		"192.168.99.2"
#define STA_MASK	"255.255.255.0"
#define STA_GW		"192.168.99.1"
#define TCP_PORT	5001U

#define EAPOL_RING	4u

extern const unsigned char rtw8822b_fw_data[];
extern const size_t rtw8822b_fw_size;
extern void lkpi_usb_init(void);
extern void lkpi_log_sink_register(void (*sink)(ulog_level_t level,
    const char *line));

static void
log_sink(ulog_level_t level, const char *line)
{
	(void)level;
	uart_early_puts(line);
	uart_early_putc('\n');
}

void
usb_console_line(const char *fmt, ...)
{
	char line[256];
	va_list ap;

	if (fmt == NULL)
		return;
	va_start(ap, fmt);
	(void)vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	uart_early_puts(line);
	uart_early_putc('\n');
}

static void
say_hex(const char *label, unsigned value)
{
	uart_early_puts(label);
	uart_early_put_hex32((uint32_t)value);
	uart_early_putc('\n');
}

static void
say_mac(const char *label, const unsigned char *m)
{
	usb_console_line("%s%02x:%02x:%02x:%02x:%02x:%02x", label,
	    m[0], m[1], m[2], m[3], m[4], m[5]);
}

/* --- state the fops and the join use ------------------------------------- */

static struct net_device *g_dev;
static struct wiphy *g_wiphy;
static uint8_t g_ap[6];
static uint8_t g_sta[6];
static int g_freq;
static uint8_t g_rsn[64];
static unsigned g_rsn_len;

/* --- EAPOL handoff ring: filled in mac80211's receive context, drained by
 * this app's task. Copy-only in the sink; no lock, one producer/one consumer. */

struct eapol_slot {
	uint8_t	pdu[STA_EAPOL_MAX];
	size_t	len;
	uint8_t	src[6];
};

static struct eapol_slot g_ring[EAPOL_RING];
static volatile unsigned g_head;
static volatile unsigned g_tail;
static volatile unsigned g_dropped;

static void
eapol_sink(const uint8_t src[6], const uint8_t *pdu, size_t len, void *arg)
{
	unsigned next = (g_head + 1u) % EAPOL_RING;
	struct eapol_slot *s;

	(void)arg;
	if (next == g_tail || len > STA_EAPOL_MAX) {
		g_dropped++;
		return;
	}
	s = &g_ring[g_head];
	memcpy(s->src, src, 6);
	memcpy(s->pdu, pdu, len);
	s->len = len;
	g_head = next;
}

static int
eapol_pop(uint8_t src[6], uint8_t *pdu, size_t *len)
{
	struct eapol_slot *s;

	if (g_tail == g_head)
		return -1;
	s = &g_ring[g_tail];
	memcpy(src, s->src, 6);
	memcpy(pdu, s->pdu, s->len);
	*len = s->len;
	g_tail = (g_tail + 1u) % EAPOL_RING;
	return 0;
}

/* --- supplicant fops ------------------------------------------------------ */

static int
app_send_eapol(const uint8_t *pdu, size_t len, void *arg)
{
	uint8_t frame[ETH_HLEN + STA_EAPOL_MAX];

	(void)arg;
	if (len > STA_EAPOL_MAX)
		return -1;
	memcpy(frame, g_ap, 6);
	memcpy(frame + 6, g_sta, 6);
	frame[12] = (uint8_t)(ETH_P_PAE >> 8);
	frame[13] = (uint8_t)(ETH_P_PAE & 0xff);
	memcpy(frame + ETH_HLEN, pdu, len);
	return lkpinetif_tx_frame(frame, ETH_HLEN + len);
}

static int
app_install_ptk(const uint8_t tk[16], const uint8_t *seq, size_t seq_len,
    const uint8_t ap[6], void *arg)
{
	struct lkpi_nl80211_key key;
	int rc;

	(void)arg;
	memset(&key, 0, sizeof(key));
	key.cipher = WLAN_CIPHER_SUITE_CCMP;
	key.key_idx = 0;
	key.mac = ap;
	key.key = tk;
	key.key_len = 16;
	key.seq = seq;
	key.seq_len = (unsigned int)seq_len;
	rc = lkpi_nl80211_new_key(g_dev, &key);
	return rc;
}

static int
app_install_gtk(unsigned int idx, const uint8_t *gtk, size_t len,
    const uint8_t *rsc, size_t rsc_len, void *arg)
{
	struct lkpi_nl80211_key key;
	int rc;

	(void)arg;
	memset(&key, 0, sizeof(key));
	key.cipher = WLAN_CIPHER_SUITE_CCMP;
	key.key_idx = (int)idx;
	key.mac = NULL;
	key.key = gtk;
	key.key_len = (unsigned int)len;
	/* The GTK KDE's RSC field is eight bytes, but cfg80211 accepts a
	 * six-byte replay counter for CCMP (and only six: eight is EINVAL). */
	key.seq = rsc;
	key.seq_len = rsc_len >= 6u ? 6u : (unsigned int)rsc_len;
	rc = lkpi_nl80211_new_key(g_dev, &key);
	if (rc != 0)
		return rc;
	rc = lkpi_nl80211_set_default_key(g_dev, (int)idx, 1);
	return rc;
}

static int
app_set_authorized(const uint8_t ap[6], void *arg)
{
	int rc;

	(void)arg;
	rc = lkpi_nl80211_sta_set_authorized(g_dev, ap, 1);
	return rc;
}

static const struct sta_ops g_sta_ops = {
	.send_eapol = app_send_eapol,
	.install_ptk = app_install_ptk,
	.install_gtk = app_install_gtk,
	.set_authorized = app_set_authorized,
};

/* --- RSN IE --------------------------------------------------------------- */

static int
rsn_cipher_is(const uint8_t *p, uint8_t c)
{
	return p[0] == 0x00 && p[1] == 0x0f && p[2] == 0xac && p[3] == c;
}

/* Validate a WPA2-PSK/CCMP RSN element (ID + length included in `ie`). */
static int
rsn_check_wpa2_psk_ccmp(const uint8_t *ie, size_t len)
{
	const uint8_t *p;
	size_t rem;
	uint16_t count, i;
	int ccmp = 0, psk = 0;

	if (len < 2u + 2u + 4u + 2u || ie[0] != WLAN_EID_RSN)
		return -1;
	p = ie + 2;
	rem = len - 2;
	if ((p[0] | ((uint16_t)p[1] << 8)) != 1u)	/* RSN version 1 */
		return -1;
	if (!rsn_cipher_is(p + 2, 4u))			/* group CCMP */
		return -1;
	p += 6;
	rem -= 6;
	count = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
	p += 2;
	rem -= 2;
	if (rem < (size_t)count * 4u + 2u)
		return -1;
	for (i = 0; i < count; i++) {
		if (rsn_cipher_is(p + i * 4u, 4u))
			ccmp = 1;
	}
	p += (size_t)count * 4u;
	rem -= (size_t)count * 4u;
	count = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
	p += 2;
	rem -= 2;
	if (rem < (size_t)count * 4u + 2u)
		return -1;
	for (i = 0; i < count; i++) {
		if (rsn_cipher_is(p + i * 4u, 2u))
			psk = 1;
	}
	return (ccmp && psk) ? 0 : -1;
}

/* Find one element by ID in the scan IE buffer; copies ID+len+body. */
static int
find_ie(const uint8_t *ies, size_t len, uint8_t id, uint8_t *out,
    size_t out_max, size_t *out_len)
{
	size_t i = 0;

	while (i + 2u <= len) {
		uint8_t elen = ies[i + 1];

		if (i + 2u + elen > len)
			return -1;
		if (ies[i] == id) {
			if (2u + elen > out_max)
				return -1;
			memcpy(out, ies + i, 2u + elen);
			*out_len = 2u + elen;
			return 0;
		}
		i += 2u + elen;
	}
	return -1;
}

/* --- USB bring-up (same shape as wifi-scan) ------------------------------- */

static int
bring_up_wlan(void)
{
	int rc, i;

	if (usb_board_init(PROBE_BUS) != 0)
		return -1;
	rc = usbh_initialize((uint8_t)PROBE_BUS, usb_board_reg_base(PROBE_BUS),
	    usb_board_event_handler);
	if (rc != 0)
		return -1;
	usb_board_after_start((uint8_t)PROBE_BUS);

	for (int attempt = 0; attempt < 3; attempt++) {
		/* 8822BU resets its USB after the first firmware boot (Linux GT
		 * shows the same disconnect and a second probe); wait for wlan0
		 * and detach/re-attach on the new device if needed. */
		for (i = 0; i < 200; i++) {
			rc = lkpi_usb_libusb_attach(NULL, PROBE_VID, PROBE_PID,
			    PROBE_INTF);
			if (rc == 0)
				break;
			(void)osDelay(100u);
		}
		if (rc != 0) {
			(void)osDelay(1000u);
			continue;
		}
		for (i = 0; i < 100; i++) {
			g_dev = dev_get_by_name(&init_net, "wlan0");
			if (g_dev != NULL)
				return 0;
			(void)osDelay(100u);
		}
		lkpi_usb_libusb_detach();
		(void)osDelay(1000u);
	}
	return g_dev != NULL ? 0 : -1;
}

/* --- the join ------------------------------------------------------------- */

static int
join_ap(void)
{
	uint8_t ies[1024];
	unsigned int ie_len = 0;
	size_t rsn_len = 0;
	uint8_t bssid[6];
	int freq = 0, signal = 0, beacon_int = 0, capability = 0;
	int rc, i;
	struct sta_cfg cfg;
	struct sta_sm *sm = NULL;
	uint8_t eap_pdu[STA_EAPOL_MAX];
	uint8_t src[6];
	size_t eap_len;
	struct sta_stats st;
	static struct sta_sm sm_store;

	memset(bssid, 0, sizeof(bssid));
	rc = lkpi_nl80211_trigger_scan(g_dev, AP_SSID, AP_FREQ_MHZ);
	say_hex("wifi-join: scan rc=", (unsigned)rc);
	if (rc != 0) {
		uart_early_puts("wifi-join: FAIL E1 scan trigger\n");
		return -1;
	}
	for (i = 0; i < 100; i++) {
		rc = lkpi_nl80211_bss_get(g_wiphy, AP_SSID,
		    (unsigned)strlen(AP_SSID), bssid, &freq, &signal,
		    &beacon_int, &capability, ies, sizeof(ies), &ie_len);
		if (rc == 0)
			break;
		(void)osDelay(100u);
	}
	if (rc != 0) {
		uart_early_puts("wifi-join: FAIL E1 no BSS\n");
		return -1;
	}
	if ((capability & WLAN_CAPABILITY_PRIVACY) == 0 ||
	    find_ie(ies, ie_len, WLAN_EID_RSN, g_rsn, sizeof(g_rsn),
	    &rsn_len) != 0) {
		uart_early_puts("wifi-join: FAIL E1 no WPA2 RSN IE\n");
		return -1;
	}
	if (rsn_check_wpa2_psk_ccmp(g_rsn, rsn_len) != 0) {
		uart_early_puts("wifi-join: FAIL E1 RSN is not PSK/CCMP\n");
		return -1;
	}
	memcpy(g_ap, bssid, 6);
	memcpy(g_sta, g_dev->dev_addr, 6);
	g_freq = freq;
	/* Send our own WPA2-PSK/CCMP RSN element, not the AP's beacon copy: the
	 * AP's RSN capabilities describe the AP's policy, while the association
	 * request must carry the station's. Validated above against the AP's. */
	{
		static const uint8_t wpa2_psk_ccmp[] = {
			0x30, 0x14,
			0x01, 0x00,
			0x00, 0x0f, 0xac, 0x04,
			0x01, 0x00,
			0x00, 0x0f, 0xac, 0x04,
			0x01, 0x00,
			0x00, 0x0f, 0xac, 0x02,
			0x00, 0x00,
		};

		memcpy(g_rsn, wpa2_psk_ccmp, sizeof(wpa2_psk_ccmp));
		g_rsn_len = sizeof(wpa2_psk_ccmp);
	}
	say_mac("wifi-join: bss bssid=", g_ap);
	say_hex("wifi-join: bss freq=", (unsigned)freq);
	uart_early_puts("wifi-join: bss rsn=1 pairwise=CCMP akm=PSK\n");

	/* SNonce: the only random input the supplicant needs. */
	{
		uint8_t snonce[STA_NONCE_LEN];

		get_random_bytes(snonce, sizeof(snonce));
		memset(&cfg, 0, sizeof(cfg));
		cfg.ssid = AP_SSID;
		cfg.ssid_len = strlen(AP_SSID);
		cfg.psk = STA_PSK_VALUE;
		cfg.psk_len = strlen(STA_PSK_VALUE);
		memcpy(cfg.ap, g_ap, 6);
		memcpy(cfg.sta, g_sta, 6);
		memcpy(cfg.snonce, snonce, sizeof(snonce));
		cfg.rsn_ie = g_rsn;
		cfg.rsn_ie_len = g_rsn_len;
	}

	sm = &sm_store;
	g_head = g_tail = 0;
	if (sta_init(sm, &cfg, &g_sta_ops, NULL) != 0) {
		uart_early_puts("wifi-join: FAIL E2 sta_init\n");
		return -1;
	}
	rc = lkpi_nl80211_connect_ex(g_dev, AP_SSID, (unsigned)strlen(AP_SSID),
	    g_ap, (unsigned)freq, g_rsn, g_rsn_len, 1);
	say_hex("wifi-join: connect rc=", (unsigned)rc);
	if (rc != 0) {
		uart_early_puts("wifi-join: FAIL E1 connect\n");
		return -1;
	}

	/* Association is asynchronous; the AP starts the 4-way right after it. */
	rc = 0;
	for (i = 0; i < 240; i++) {
		rc = lkpi_nl80211_connected(g_dev, bssid);
		if (rc == 1)
			break;
		(void)osDelay(50u);
	}
	if (rc != 1) {
		int progress = lkpi_nl80211_assoc_progress(g_dev, AP_SSID,
		    (unsigned)strlen(AP_SSID));

		say_hex("wifi-join: assoc progress=", (unsigned)progress);
		uart_early_puts("wifi-join: FAIL E1 assoc timeout\n");
		return -1;
	}
	say_mac("wifi-join: assoc connected=1 bssid=", bssid);
	uart_early_puts("wifi-join: PASS E1\n");

	/* Drain EAPOL in this task; the sink only copied it. The ring was reset
	 * before connect, so a msg1 that raced the association is still here. */
	for (i = 0; i < 500; i++) {
		if (eapol_pop(src, eap_pdu, &eap_len) == 0) {
			if (memcmp(src, g_ap, 6) == 0) {
				if (sta_rx_eapol(sm, eap_pdu, eap_len) != 0)
					break;
			}
		}
		if (sta_state(sm) == STA_STATE_DONE)
			break;
		(void)osDelay(10u);
	}
	sta_stats_get(sm, &st);
	usb_console_line("wifi-join: eapol msg1=%u msg3=%u state=%u mic_fail=%u "
	    "key_fail=%u replay_drop=%u", st.msg1, st.msg3, st.state,
	    st.mic_fail, st.key_fail, st.replay_drop);
	if (sta_state(sm) != STA_STATE_DONE) {
		uart_early_puts("wifi-join: FAIL E2 4-way timeout\n");
		return -1;
	}
	uart_early_puts("wifi-join: PASS E2\n");
	return 0;
}

/* --- main runner ---------------------------------------------------------- */

static void
runner(void *arg)
{
	char mac[6];
	struct lkpinetif_ping_report ping;
	struct lkpinetif_tcp_report tcp;
	struct lkpi_usb_libusb_stats usb;
	struct lkpinetif_diag diag;
	struct lkpinetif_stack_diag sdiag;
	int rc, kat;

	(void)arg;
	uart_early_puts("wifi-join: boot\n");
	lkpi_log_sink_register(log_sink);
	lkpi_core_init();
	lkpi_usb_force_sync_set(false);
	lkpi_module_init_run();

	rc = lkpi_fw_register("rtw88/rtw8822b_fw.bin", rtw8822b_fw_data,
	    rtw8822b_fw_size);
	say_hex("wifi-join: firmware bytes=", (unsigned)rtw8822b_fw_size);
	if (rc != 0) {
		uart_early_puts("wifi-join: FAIL firmware register\n");
		goto park;
	}
	lkpi_usb_init();
	if (bring_up_wlan() != 0) {
		uart_early_puts("wifi-join: FAIL wlan0 bring-up\n");
		goto park;
	}
	say_mac("wifi-join: mac=", g_dev->dev_addr);
	if (dev_open(g_dev) != 0) {
		uart_early_puts("wifi-join: FAIL dev_open\n");
		goto park;
	}
	if (lkpinetif_bind("wlan0") != 0) {
		uart_early_puts("wifi-join: FAIL egress bind\n");
		goto park;
	}
	lkpinetif_set_eapol_sink(eapol_sink, NULL);

	kat = sta_crypto_kat();
	say_hex("wifi-join: crypto kat rc=", (unsigned)kat);
	if (kat != 0) {
		uart_early_puts("wifi-join: FAIL crypto KAT\n");
		goto park;
	}

	/* Post-attach USB window: the first-firmware-boot reset is the known
	 * device behaviour recorded in runs/stack/2026-12-10-s4-scan; E7 is
	 * about this window only. */
	lkpi_usb_libusb_stats_reset();

	g_wiphy = g_dev->ieee80211_ptr != NULL ?
	    g_dev->ieee80211_ptr->wiphy : NULL;
	if (g_wiphy == NULL) {
		uart_early_puts("wifi-join: FAIL no wiphy\n");
		goto park;
	}
	if (join_ap() != 0)
		goto park;

	if (lkpi_net_wlan_up(STA_IP, STA_MASK, STA_GW, mac) != 0) {
		uart_early_puts("wifi-join: FAIL E3 netif up\n");
		goto park;
	}
	say_mac("wifi-join: netif up mac=", (const unsigned char *)mac);
	uart_early_puts("wifi-join: netif up ip=" STA_IP " mask=" STA_MASK "\n");
	uart_early_puts("wifi-join: PASS E3\n");

	if (lkpinetif_net_ping(STA_GW, 20u, 56u, 1000u, &ping) != 0 ||
	    ping.rx != 20u) {
		usb_console_line("wifi-join: ping tx=%u rx=%u", ping.tx, ping.rx);
		uart_early_puts("wifi-join: FAIL E4 ping\n");
		goto park;
	}
	usb_console_line("wifi-join: ping tx=%u rx=%u rtt_ms=%u/%u/%u",
	    ping.tx, ping.rx, ping.rtt_min_ms, ping.rtt_avg_ms,
	    ping.rtt_max_ms);
	uart_early_puts("wifi-join: PASS E4\n");

	/* The AP's iperf2 client sends to the board's lwiperf server: a single
	 * direction over the same TCP path for 30 s. The uplink client variant
	 * stalls in mac80211/rtw88 TX report handling on this bench (the
	 * firmware reports queue behind the RX C2H path); the downlink keeps
	 * E5's one-way TCP judgement honest while that is investigated. */
	if (lkpinetif_tcp_down_start(TCP_PORT) != 0) {
		uart_early_puts("wifi-join: FAIL E5 tcp start\n");
		goto park;
	}
	uart_early_puts("wifi-join: tcp server ready port=5001\n");
	if (lkpinetif_tcp_down_wait(&tcp, 60000u) != 0 || tcp.ok == 0 ||
	    tcp.bytes == 0) {
		usb_console_line("wifi-join: tcp done=%d ok=%d type=%d "
		    "bytes=%lu ms=%u",
		    tcp.done, tcp.ok, tcp.type, tcp.bytes, tcp.ms);
		uart_early_puts("wifi-join: FAIL E5 tcp\n");
		goto park;
	}
	usb_console_line("wifi-join: tcp type=%d bytes=%lu ms=%u kbit=%u",
	    tcp.type, tcp.bytes, tcp.ms, tcp.kbit);
	uart_early_puts("wifi-join: PASS E5\n");
	usb_console_line("wifi-join: throughput kbit=%u bytes=%lu ms=%u "
	    "cond=ch5/HT20/WPA2-CCMP/static/tcp-down/paced-1Mbit/30s", tcp.kbit,
	    tcp.bytes, tcp.ms);
	uart_early_puts("wifi-join: E8 report (not a T1/T2 verdict)\n");

	lkpi_usb_libusb_stats_get(&usb);
	lkpinetif_get_diag(&diag);
	lkpinetif_get_stack_diag(&sdiag);
	usb_console_line("wifi-join: counters usb_submit=%lu usb_complete=%lu "
	    "usb_error=%lu usb_timeout=%lu usb_bytes_out=%llu usb_bytes_in=%llu",
	    usb.submits, usb.completions, usb.errors, usb.timeouts,
	    usb.bytes_out, usb.bytes_in);
	usb_console_line("wifi-join: counters seam_rx=%lu seam_tx=%lu "
	    "eapol_rx=%lu rx_bytes=%lu tx_bytes=%lu rx_fail=%lu tx_fail=%lu",
	    diag.rx_frames, diag.tx_frames, diag.rx_eapol, diag.rx_bytes,
	    diag.tx_bytes, diag.rx_no_netif + diag.rx_alloc_fail +
	    diag.rx_post_fail + diag.rx_input_fail, diag.tx_fail);
	usb_console_line("wifi-join: counters lwip tcp_recv=%lu tcp_xmit=%lu "
	    "tcp_drop=%lu pbuf_err=%lu tcpseg_err=%lu ip_drop=%lu icmp=%lu/%lu",
	    sdiag.tcp_recv, sdiag.tcp_xmit, sdiag.tcp_drop, sdiag.pbuf_err,
	    sdiag.tcpseg_err, sdiag.ip_drop, sdiag.icmp_in, sdiag.icmp_out);
	if (usb.timeouts != 0) {
		uart_early_puts("wifi-join: FAIL E7 post-attach USB timeout\n");
		goto park;
	}
	uart_early_puts("wifi-join: PASS E7\n");
	uart_early_puts("wifi-join: PASS S5\n");

park:
	uart_early_puts("wifi-join: parked\n");
	for (;;)
		(void)osDelay(1000u);
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "wifi-join",
		.priority = osPriorityNormal,
		.stack_size = 65536u,
	};

	uart_early_init();
	uart_early_puts("wifi-join: boot\n");
	if (osKernelInitialize() != osOK)
		for (;;) { }
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
