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
#include "linux80211/stack_config.h"
#include "linux80211/driver_config.h"
#include "linux80211/nl80211_probe.h"
#include "linux80211/net.h"
#include "fw_registry.h"
#include "sta_crypto.h"
#include "sta_sm.h"
#include "sta_psk.h"
#include "wifi_sta.h"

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

static unsigned long g_tx_report_purges;

/* One line, one writer.  The console is a polled UART with no interlock, and
 * the case's own anchors are consumed by the bench harness: a monitor line
 * landing inside a `phase N begin` anchor splits it and the harness reads the
 * boot as "anchor absent" (measured 2026-12-11: two tasks printed through the
 * same UART at the same time).  The mutex is created before the scheduler
 * starts (console_line_init); an interrupt-context caller - the KPI log sink
 * can be reached from one - writes unserialised rather than taking a mutex it
 * may not use. */
static osMutexId_t g_console_mtx;

/* The KPI log sink formats a line before the platform sink sees it.  The
 * newlib formatter's state is shared, so that format must not run while the
 * console's own vsnprintf is in progress; the 2026-12-12 T2 360 s uplink
 * died in _svfprintf_r with the same 0xffffffc8 reent pointer the F10 fix
 * chased (the fix serialized usb_console_line only; the KPI log sink formats
 * outside it).  The log line is diagnostic, so the guard is a NON-BLOCKING
 * try-lock: format under the console mutex when it is immediately available,
 * otherwise drop the line.  A blocking acquire here is forbidden - the KPI
 * log is reachable from the engine's critical sections and from an IRQ
 * context (2026-12-11: the blocking sink wedged the tx-report worker). */
extern void lkpi_log_guard_register(int (*trylock)(void), void (*unlock)(void));
extern void usbh_console_guard_register(int (*trylock)(void), void (*unlock)(void));
extern volatile uint32_t os_crit_nest;

static int
console_line_try_acquire(void)
{
	uint64_t daif;

	if (g_console_mtx == NULL)
		return 0;
	/* IRQ-masked contexts (an IRQ body, or any kernel critical section) may
	 * not take a mutex; the KPI log line is dropped instead. */
	if (os_crit_nest != 0u)
		return 0;
	__asm__ __volatile__("mrs %0, daif" : "=r"(daif));
	if ((daif & (1ull << 7)) != 0ull)
		return 0;
	return osMutexAcquire(g_console_mtx, 0u) == osOK;
}

static void
console_line_release(void)
{
	(void)osMutexRelease(g_console_mtx);
}

void
console_line_init(void)
{
	if (g_console_mtx == NULL)
		g_console_mtx = osMutexNew(NULL);
	/* register even when the mutex creation failed: the try-lock then
	 * returns 0 and KPI log lines are dropped, never formatted unlocked */
	lkpi_log_guard_register(console_line_try_acquire, console_line_release);
	/* the BSP stack console (usbh_console_printf) formats with the same
	 * newlib reent: serialize it with the application's console lines too */
	usbh_console_guard_register(console_line_try_acquire, console_line_release);
}

/* Format AND write under one lock.  The 2026-12-11 fix serialised the UART
 * writes (two tasks' lines used to split a bench anchor), but the newlib
 * vsnprintf still ran outside the lock.  It keeps its state in one shared
 * reent block, so two task-context callers formatting at the same time
 * corrupted it: the F10 keepalive boot died in _svfprintf_r with a
 * 0xffffffc8 reent pointer from the tput-mon task.  The KPI log sink writes
 * the UART directly and never comes through here, so holding this mutex
 * across the format cannot wedge the engine (the 2026-12-11 wedge was the
 * sink taking it). */
/* Return: 1 = mutex acquired (release it); 0 = pre-scheduler/early boot
 * (single-threaded, write without the lock); -1 = restricted context (IRQ or
 * a task with interrupts masked: the newlib reent must not be touched, the
 * caller drops the line).  The two 2026-12-12 console-race fixes left this
 * path formatting unlocked from an ISR whenever osMutexAcquire returned
 * osErrorISR; the DAIF/nest check closes that hole. */
static int
console_line_acquire(void)
{
	uint64_t daif;

	if (g_console_mtx == NULL || osThreadGetId() == NULL)
		return 0;
	if (os_crit_nest != 0u)
		return -1;
	__asm__ __volatile__("mrs %0, daif" : "=r"(daif));
	if ((daif & (1ull << 7)) != 0ull)
		return -1;
	return osMutexAcquire(g_console_mtx, osWaitForever) == osOK ? 1 : -1;
}

int
wifi_console_lock(void)
{
	return console_line_acquire() == 1 ? 1 : 0;
}

void
wifi_console_unlock(void)
{
	(void)osMutexRelease(g_console_mtx);
}

/* The KPI log sink must NOT take the line mutex.  It is reached from inside
 * the linuxkpi engine's own critical sections and from its worker threads, and
 * a blocking acquire there wedged the very thread that has to produce the
 * completions being logged about: on the libusb line the tx-report worker
 * stopped, the firmware report was purged, auth frames never left and the
 * station could not associate (measured 2026-12-11; the same image without the
 * lock joins and runs all six windows).  Sink lines are rare and carry no
 * bench anchors, so they may interleave; the anchors this lock protects are
 * the case's own usb_console_line lines, which all run in task context. */
static void
log_sink(ulog_level_t level, const char *line)
{
	(void)level;
	if (line != NULL &&
	    strstr(line, "failed to get tx report from firmware") != NULL)
		g_tx_report_purges++;
	uart_early_puts(line);
	uart_early_putc('\n');
}

unsigned long
wifi_sta_tx_report_purges(void)
{
	return g_tx_report_purges;
}

void
usb_console_line(const char *fmt, ...)
{
	char line[256];
	va_list ap;
	int locked;

	if (fmt == NULL)
		return;
	locked = console_line_acquire();
	if (locked < 0)
		return;	/* IRQ/critical section: never format on the shared reent */
	va_start(ap, fmt);
	(void)vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	uart_early_puts(line);
	uart_early_putc('\n');
	if (locked == 1)
		(void)osMutexRelease(g_console_mtx);
}

static void
say_tag_hex(const char *tag, const char *label, unsigned value)
{
	usb_console_line("%s: %s%08x", tag, label, value);
}

static void
say_tag_mac(const char *tag, const char *label, const unsigned char *m)
{
	usb_console_line("%s: %s%02x:%02x:%02x:%02x:%02x:%02x", tag, label,
	    m[0], m[1], m[2], m[3], m[4], m[5]);
}

/* --- state the fops and the join use ------------------------------------- */

static struct net_device *g_dev;
static uint8_t g_bssid[6];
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

#if WIFI_BACKEND_CHERRYUSB
	/* The direct backend must be registered before enumeration starts: the
	 * class hook builds the Linux view and runs the driver's probe, and the
	 * probe's first control transfer goes through this be_ops. */
	lkpi_usb_cherryusb_init();
#endif
	if (usb_board_init(PROBE_BUS) != 0)
		return -1;
	rc = usbh_initialize((uint8_t)PROBE_BUS, usb_board_reg_base(PROBE_BUS),
	    usb_board_event_handler);
	if (rc != 0)
		return -1;
	usb_board_after_start((uint8_t)PROBE_BUS);

#if WIFI_BACKEND_CHERRYUSB
	/* The 8822BU resets its USB after the first firmware boot (Linux GT
	 * shows the same disconnect and a second probe). The class hook follows
	 * that reset itself: connect/disconnect fire again and the driver is
	 * re-probed. Wait for wlan0 to be present across two consecutive polls
	 * so a brief first registration cannot be mistaken for the stable
	 * netdev; 30 s covers the firmware boot plus the re-enumeration. */
	{
		unsigned int waited_ms = 0u;
		unsigned int stable = 0u;

		for (i = 0; i < 300; i++) {
			g_dev = dev_get_by_name(&init_net, "wlan0");
			if (g_dev != NULL) {
				stable++;
				if (stable >= 2u)
					break;
			} else {
				stable = 0u;
			}
			(void)osDelay(100u);
			waited_ms += 100u;
		}
		if (g_dev == NULL || stable < 2u)
			return -1;
		usb_console_line("wlan0 ready waited_ms=%u", waited_ms);
		return 0;
	}
#else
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
#endif
}

/* --- the join ------------------------------------------------------------- */

static int
join_ap(const char *tag)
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
	rc = lkpi_nl80211_trigger_scan(g_dev, WIFI_STA_AP_SSID,
	    WIFI_STA_AP_FREQ_MHZ);
	say_tag_hex(tag, "scan rc=", (unsigned)rc);
	if (rc != 0) {
		usb_console_line("%s: FAIL E1 scan trigger", tag);
		return -1;
	}
	for (i = 0; i < 100; i++) {
		rc = lkpi_nl80211_bss_get(g_wiphy, WIFI_STA_AP_SSID,
		    (unsigned)strlen(WIFI_STA_AP_SSID), bssid, &freq, &signal,
		    &beacon_int, &capability, ies, sizeof(ies), &ie_len);
		if (rc == 0)
			break;
		(void)osDelay(100u);
	}
	if (rc != 0) {
		usb_console_line("%s: FAIL E1 no BSS", tag);
		return -1;
	}
	memcpy(g_bssid, bssid, sizeof(g_bssid));

	if ((capability & WLAN_CAPABILITY_PRIVACY) == 0 ||
	    find_ie(ies, ie_len, WLAN_EID_RSN, g_rsn, sizeof(g_rsn),
	    &rsn_len) != 0) {
		usb_console_line("%s: FAIL E1 no WPA2 RSN IE", tag);
		return -1;
	}
	if (rsn_check_wpa2_psk_ccmp(g_rsn, rsn_len) != 0) {
		usb_console_line("%s: FAIL E1 RSN is not PSK/CCMP", tag);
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
	say_tag_mac(tag, "bss bssid=", g_ap);
	say_tag_hex(tag, "bss freq=", (unsigned)freq);
	usb_console_line("%s: bss rsn=1 pairwise=CCMP akm=PSK", tag);

	/* SNonce: the only random input the supplicant needs. */
	{
		uint8_t snonce[STA_NONCE_LEN];

		get_random_bytes(snonce, sizeof(snonce));
		memset(&cfg, 0, sizeof(cfg));
		cfg.ssid = WIFI_STA_AP_SSID;
		cfg.ssid_len = strlen(WIFI_STA_AP_SSID);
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
		usb_console_line("%s: FAIL E2 sta_init", tag);
		return -1;
	}
	rc = lkpi_nl80211_connect_ex(g_dev, WIFI_STA_AP_SSID,
	    (unsigned)strlen(WIFI_STA_AP_SSID), g_ap, (unsigned)freq, g_rsn,
	    g_rsn_len, 1);
	say_tag_hex(tag, "connect rc=", (unsigned)rc);
	if (rc != 0) {
		usb_console_line("%s: FAIL E1 connect", tag);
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
		int progress = lkpi_nl80211_assoc_progress(g_dev,
		    WIFI_STA_AP_SSID, (unsigned)strlen(WIFI_STA_AP_SSID));

		say_tag_hex(tag, "assoc progress=", (unsigned)progress);
		usb_console_line("%s: FAIL E1 assoc timeout", tag);
		return -1;
	}
	say_tag_mac(tag, "assoc connected=1 bssid=", bssid);
	usb_console_line("%s: PASS E1", tag);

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
	usb_console_line("%s: eapol msg1=%u msg3=%u state=%u mic_fail=%u "
	    "key_fail=%u replay_drop=%u", tag, st.msg1, st.msg3, st.state,
	    st.mic_fail, st.key_fail, st.replay_drop);
	if (sta_state(sm) != STA_STATE_DONE) {
		usb_console_line("%s: FAIL E2 4-way timeout", tag);
		return -1;
	}
	usb_console_line("%s: PASS E2", tag);
	usb_console_line("%s: join done mac=%02x:%02x:%02x:%02x:%02x:%02x "
	    "bssid=%02x:%02x:%02x:%02x:%02x:%02x freq=%d", tag,
	    g_sta[0], g_sta[1], g_sta[2], g_sta[3], g_sta[4], g_sta[5],
	    g_ap[0], g_ap[1], g_ap[2], g_ap[3], g_ap[4], g_ap[5], g_freq);
	return 0;
}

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
 * RUN section 5). */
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

static void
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
static void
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
	int rc, kat;

	if (tag == NULL)
		return -1;
	lkpi_log_sink_register(log_sink);
	lkpi_core_init();
	lkpi_usb_force_sync_set(false);
	lkpi_module_init_run();

	rc = lkpi_fw_register("rtw88/rtw8822b_fw.bin", rtw8822b_fw_data,
	    rtw8822b_fw_size);
	say_tag_hex(tag, "firmware bytes=", (unsigned)rtw8822b_fw_size);
	if (rc != 0) {
		usb_console_line("%s: FAIL firmware register", tag);
		return -1;
	}
	lkpi_usb_init();
	/* Set before the engine starts its drain thread (first submission). */
	lkpi_usb_drain_prio_band_set(WIFI_USB_DRAIN_BAND);
	if (bring_up_wlan() != 0) {
		usb_console_line("%s: FAIL wlan0 bring-up", tag);
		return -1;
	}
	say_tag_mac(tag, "mac=", g_dev->dev_addr);
	if (dev_open(g_dev) != 0) {
		usb_console_line("%s: FAIL dev_open", tag);
		return -1;
	}
	if (lkpinetif_bind("wlan0") != 0) {
		usb_console_line("%s: FAIL egress bind", tag);
		return -1;
	}
	lkpinetif_set_eapol_sink(eapol_sink, NULL);

	kat = sta_crypto_kat();
	say_tag_hex(tag, "crypto kat rc=", (unsigned)kat);
	if (kat != 0) {
		usb_console_line("%s: FAIL crypto KAT", tag);
		return -1;
	}

	/* Post-attach USB window: the first-firmware-boot reset is the known
	 * device behaviour recorded in runs/stack/2026-12-10-s4-scan; the case's
	 * USB timeout verdicts are about this window only. The direct backend's
	 * counters are cumulative and the throughput case reads deltas, so there
	 * is no reset to perform on that arm. */
#if !WIFI_BACKEND_CHERRYUSB
	lkpi_usb_libusb_stats_reset();
#endif

	g_wiphy = g_dev->ieee80211_ptr != NULL ?
	    g_dev->ieee80211_ptr->wiphy : NULL;
	if (g_wiphy == NULL) {
		usb_console_line("%s: FAIL no wiphy", tag);
		return -1;
	}
	rc = join_ap(tag);
	if (rc != 0)
		return rc;
	return 0;
}

int
wifi_sta_netif_up(const char *tag)
{
	char mac[6];

	if (tag == NULL)
		return -1;
	if (lkpi_net_wlan_up(WIFI_STA_IP, WIFI_STA_MASK, WIFI_STA_GW,
	    mac) != 0) {
		usb_console_line("%s: FAIL E3 netif up", tag);
		return -1;
	}
	say_tag_mac(tag, "netif up mac=", (const unsigned char *)mac);
	usb_console_line("%s: netif up ip=" WIFI_STA_IP " mask=" WIFI_STA_MASK,
	    tag);
	usb_console_line("%s: PASS E3", tag);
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

struct net_device *
wifi_sta_netdev(void)
{
	return g_dev;
}

const uint8_t *
wifi_sta_bssid(void)
{
	return g_bssid;
}
