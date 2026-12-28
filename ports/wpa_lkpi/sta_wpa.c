/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Station face for the in-process wpa_supplicant 2.12 port.
 *
 * The CLI's SSID/PSK/BSSID/frequency become one network in the upstream
 * supplicant.  The network is added and selected in the supplicant task,
 * after the interface exists and before its event loop starts, so the
 * supplicant core is never called from the host thread.
 */
#include "includes.h"

#include "utils/common.h"
#include "wpa_supplicant/config.h"
#include "wpa_supplicant/wpa_supplicant_i.h"
#include "crypto/sha1.h"

#include "wpa_lkpi_runtime.h"

#include "linux80211/sta_wpa.h"

static int s_started;
static char s_ssid[33];
static size_t s_ssid_len;
static char s_psk[64];
static unsigned char s_bssid[6];
static int s_bssid_set;
static int s_freq_mhz;

static unsigned s_eapol_tx;
static unsigned s_eapol_rx;
static unsigned s_eapol_drop;
static unsigned s_ptk;
static unsigned s_gtk;
static unsigned s_key_fail;

int
lkpi_wpa_sta_configure(struct wpa_supplicant *wpa_s)
{
	struct wpa_ssid *ssid;

	if (wpa_s == NULL || wpa_s->conf == NULL ||
	    s_ssid_len == 0u || s_ssid_len > 32u)
		return -1;

	wpa_s->conf->ap_scan = 1;
	wpa_s->conf->filter_ssids = 1;
	wpa_s->conf->okc = 1;

	ssid = wpa_config_add_network(wpa_s->conf);
	if (ssid == NULL)
		return -1;
	ssid->ssid = os_memdup(s_ssid, s_ssid_len);
	if (ssid->ssid == NULL)
		return -1;
	ssid->ssid_len = s_ssid_len;
	ssid->scan_ssid = 1;

#ifdef HOST_LINUX_PORT
	/* Host-only scan hint: on an SSID served by several BSSs, narrow the
	 * driver glue's lookup to the requested channel. */
	if (s_freq_mhz > 0) {
		ssid->scan_freq = os_zalloc(2 * sizeof(int));
		if (ssid->scan_freq == NULL)
			return -1;
		ssid->scan_freq[0] = s_freq_mhz;
		ssid->scan_freq[1] = 0;
	}
#endif

	if (s_psk[0] == '\0') {
		ssid->key_mgmt = WPA_KEY_MGMT_NONE;
		ssid->proto = 0;
		ssid->pairwise_cipher = WPA_CIPHER_NONE;
		ssid->group_cipher = WPA_CIPHER_NONE;
	} else {
		if (pbkdf2_sha1(s_psk, (const u8 *)s_ssid, s_ssid_len, 4096,
				ssid->psk, PMK_LEN) != 0)
			return -1;
		ssid->psk_set = 1;
		ssid->key_mgmt = WPA_KEY_MGMT_PSK;
		ssid->proto = WPA_PROTO_RSN;
		ssid->pairwise_cipher = WPA_CIPHER_CCMP;
		ssid->group_cipher = WPA_CIPHER_CCMP;
	}
	if (s_bssid_set) {
		os_memcpy(ssid->bssid, s_bssid, ETH_ALEN);
		ssid->bssid_set = 1;
	}

	printf("lkpi: sta network ssid=%s bssid=%02x:%02x:%02x:%02x:%02x:%02x\n",
	       s_ssid, s_bssid[0], s_bssid[1], s_bssid[2], s_bssid[3],
	       s_bssid[4], s_bssid[5]);
	wpa_supplicant_select_network(wpa_s, ssid);
	return 0;
}

int
lkpi_sta_start(const struct lkpi_sta_cfg *cfg)
{
	size_t len;

	if (cfg == NULL || cfg->ssid == NULL)
		return -1;
	len = os_strlen(cfg->ssid);
	if (len == 0u || len > 32u)
		return -1;
	/* A NULL passphrase is an open network, not a missing argument. */
	if (cfg->psk != NULL &&
	    (os_strlen(cfg->psk) < 8u || os_strlen(cfg->psk) > 63u))
		return -1;
	if (s_started)
		return -EBUSY;

	os_memcpy(s_ssid, cfg->ssid, len);
	s_ssid[len] = '\0';
	s_ssid_len = len;
	if (cfg->psk != NULL)
		os_strlcpy(s_psk, cfg->psk, sizeof(s_psk));
	else
		s_psk[0] = '\0';
	if (cfg->bssid != NULL) {
		os_memcpy(s_bssid, cfg->bssid, ETH_ALEN);
		s_bssid_set = 1;
	} else {
		os_memset(s_bssid, 0, sizeof(s_bssid));
		s_bssid_set = 0;
	}
	s_freq_mhz = cfg->freq_mhz;

	if (lkpi_wpa_start("wl0") != 0) {
		printf("lkpi: sta supplicant start failed\n");
		return -1;
	}
	s_started = 1;
	return 0;
}

int
lkpi_sta_state(void)
{
	struct wpa_supplicant *wpa_s = lkpi_wpa_iface();

	return wpa_s != NULL ? (int)wpa_s->wpa_state : -1;
}

int
lkpi_sta_ready(void)
{
	struct wpa_supplicant *wpa_s = lkpi_wpa_iface();

	return wpa_s != NULL && wpa_s->wpa_state == WPA_COMPLETED;
}

int
lkpi_sta_target_bssid(unsigned char bssid[6])
{
	if (!s_bssid_set || bssid == NULL)
		return -1;
	memcpy(bssid, s_bssid, ETH_ALEN);
	return 0;
}

void
lkpi_sta_counts(unsigned *eapol_tx, unsigned *eapol_rx, unsigned *drop,
		unsigned *ptk, unsigned *gtk, unsigned *fail)
{
	if (eapol_tx != NULL)
		*eapol_tx = s_eapol_tx;
	if (eapol_rx != NULL)
		*eapol_rx = s_eapol_rx;
	if (drop != NULL)
		*drop = s_eapol_drop;
	if (ptk != NULL)
		*ptk = s_ptk;
	if (gtk != NULL)
		*gtk = s_gtk;
	if (fail != NULL)
		*fail = s_key_fail;
}

void
lkpi_sta_note_eapol_tx(int rc)
{
	s_eapol_tx++;
	if (rc != 0)
		s_eapol_drop++;
}

void
lkpi_sta_note_eapol_rx(void)
{
	s_eapol_rx++;
}

void
lkpi_sta_note_key(int pairwise, int default_key, int rc)
{
	(void)default_key;
	if (rc != 0) {
		s_key_fail++;
		return;
	}
	if (pairwise)
		s_ptk++;
	else
		s_gtk++;
}

void
lkpi_sta_stop(void)
{
	if (!s_started)
		return;
	lkpi_wpa_stop();
	s_started = 0;
}
