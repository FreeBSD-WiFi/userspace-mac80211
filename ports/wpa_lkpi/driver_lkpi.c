/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wpa_driver_ops for the upstream 2.12 station port.
 *
 * This is the station half of the old ports/hostap/driver_lkpi.c table,
 * adapted to the 2.12 op signatures (init2 gained the P2P mode argument)
 * and wired to the port's own event queue.  The cfg80211/nl80211 work still
 * happens in ports/hostap_nl80211.c through the plain-C seam.
 */
#include "includes.h"

#include "utils/common.h"
#include "drivers/driver.h"

#include "linux80211/hostap_drv.h"
#include "linux80211/sta_drv.h"

#include "lkpi_os.h"

#include "wpa_lkpi_runtime.h"

struct lkpi_sta_drv {
	void			*wpa_s;
	unsigned char		 mac[6];
	char			 scan_ssid[33];
	unsigned int		 scan_ssid_len;
	unsigned int		 scan_freq;
};

static void *
lkpi_sta_init2(void *ctx, const char *ifname, void *global_priv,
	       enum wpa_p2p_mode p2p_mode)
{
	struct lkpi_sta_drv *d;

	(void)global_priv;
	(void)p2p_mode;
	if (ifname == NULL || lkpi_hostap_drv_open(ifname) != 0) {
		wpa_printf(MSG_ERROR, "lkpi: no netdev for STA %s",
			   ifname != NULL ? ifname : "(null)");
		return NULL;
	}
	d = os_zalloc(sizeof(*d));
	if (d == NULL) {
		lkpi_hostap_drv_close();
		return NULL;
	}
	d->wpa_s = ctx;
	(void)lkpi_sta_drv_mac(d->mac);
	return d;
}

static void
lkpi_sta_deinit(void *priv)
{
	struct lkpi_sta_drv *d = priv;

	lkpi_hostap_drv_close();
	os_free(d);
}

static int
lkpi_sta_scan2(void *priv, struct wpa_driver_scan_params *params)
{
	struct lkpi_sta_drv *d = priv;
	struct lkpi_sta_bss bss;
	const u8 *ssid = NULL;
	unsigned char want_bssid[6];
	const unsigned char *want = NULL;
	size_t ssid_len = 0;
	unsigned int freq = 0;
	unsigned int ielen = 0;
	unsigned int i;

	if (d == NULL || params == NULL)
		return -1;
	if (params->num_ssids > 0 && params->ssids != NULL) {
		ssid = params->ssids[0].ssid;
		ssid_len = params->ssids[0].ssid_len;
	}
	if (params->freqs != NULL && params->freqs[0] != 0)
		freq = (unsigned int)params->freqs[0];
	if (ssid == NULL || ssid_len == 0u || ssid_len > 32u)
		return -1;

	os_memcpy(d->scan_ssid, ssid, ssid_len);
	d->scan_ssid[ssid_len] = '\0';
	d->scan_ssid_len = (unsigned int)ssid_len;
	d->scan_freq = freq;
	if (lkpi_sta_target_bssid(want_bssid) == 0)
		want = want_bssid;

	if (lkpi_sta_drv_scan(d->scan_ssid, d->scan_ssid_len, freq) != 0)
		return -1;
	for (i = 0; i < 100u; i++) {
		if (lkpi_sta_drv_bss_get(d->scan_ssid, d->scan_ssid_len,
					 d->scan_freq, want, &bss, NULL, 0,
					 &ielen) == 0)
			break;
		(void)lkpi_os_delay(100);
	}
	if (i == 100u) {
		printf("lkpi: sta scan ssid=%s freq=%u no bss\n",
		       d->scan_ssid, freq);
		return -1;
	}
	printf("lkpi: sta scan ssid=%s bssid=%02x:%02x:%02x:%02x:%02x:%02x "
	       "freq=%d signal=%d\n", d->scan_ssid,
	       bss.bssid[0], bss.bssid[1], bss.bssid[2], bss.bssid[3],
	       bss.bssid[4], bss.bssid[5], bss.freq, bss.signal);
	(void)lkpi_wpa_post_event(d->wpa_s, EVENT_SCAN_RESULTS);
	return 0;
}

static struct wpa_scan_results *
lkpi_sta_get_scan_results2(void *priv)
{
	struct lkpi_sta_drv *d = priv;
	struct lkpi_sta_bss bss;
	struct wpa_scan_results *res;
	struct wpa_scan_res *r;
	unsigned char ie[1024];
	unsigned char want_bssid[6];
	const unsigned char *want = NULL;
	unsigned int ielen = 0;
	int rc;

	if (d == NULL || d->scan_ssid_len == 0u)
		return NULL;
	if (lkpi_sta_target_bssid(want_bssid) == 0)
		want = want_bssid;
	rc = lkpi_sta_drv_bss_get(d->scan_ssid, d->scan_ssid_len,
				  d->scan_freq, want, &bss, ie, sizeof(ie),
				  &ielen);
	if (rc != 0) {
		printf("lkpi: sta scan results rc=%d\n", rc);
		return NULL;
	}
	res = os_zalloc(sizeof(*res));
	if (res == NULL)
		return NULL;
	res->res = os_calloc(1, sizeof(*res->res));
	if (res->res == NULL) {
		os_free(res);
		return NULL;
	}
	r = os_zalloc(sizeof(*r) + ielen);
	if (r == NULL) {
		os_free(res->res);
		os_free(res);
		return NULL;
	}
	os_memcpy(r->bssid, bss.bssid, ETH_ALEN);
	r->freq = bss.freq;
	r->beacon_int = (u16)bss.beacon_int;
	r->caps = (u16)bss.capability;
	r->level = bss.signal;
	r->flags = WPA_SCAN_LEVEL_DBM;
	r->ie_len = ielen;
	os_memcpy(r + 1, ie, ielen);
	res->res[0] = r;
	res->num = 1;
	os_get_reltime(&res->fetch_time);
	return res;
}

static int
lkpi_sta_associate(void *priv, struct wpa_driver_associate_params *params)
{
	struct lkpi_sta_drv *d = priv;
	struct lkpi_sta_connect c;
	struct lkpi_sta_bss bss;
	unsigned char ie[1024];
	unsigned char bssid[6];
	unsigned int ielen = 0;
	unsigned int i;
	int rc;

	if (d == NULL || params == NULL || params->ssid == NULL ||
	    params->ssid_len == 0u || params->ssid_len > 32u)
		return -1;
	os_memset(&c, 0, sizeof(c));
	c.ssid = (const char *)params->ssid;
	c.ssid_len = (unsigned int)params->ssid_len;
	c.bssid = params->bssid;
	c.freq_mhz = params->freq.freq > 0 ?
		(unsigned int)params->freq.freq : 0u;
	c.ie = params->wpa_ie;
	c.ie_len = (unsigned int)params->wpa_ie_len;
	c.privacy = (params->wpa_proto != 0u || params->key_mgmt_suite != 0u);
	if (params->wpa_ie == NULL || params->wpa_ie_len == 0u)
		printf("lkpi: sta associate without RSN ie\n");

	os_memset(&bss, 0, sizeof(bss));
	if (lkpi_sta_drv_bss_get(c.ssid, c.ssid_len, c.freq_mhz, c.bssid,
				 &bss, ie, sizeof(ie), &ielen) != 0) {
		os_memset(ie, 0, sizeof(ie));
		ielen = 0;
	}
	rc = lkpi_sta_drv_connect(&c);
	if (rc != 0 && rc != -EALREADY) {
		printf("lkpi: sta connect rc=%d\n", rc);
		return -1;
	}
	for (i = 0; i < 200u; i++) {
		rc = lkpi_sta_drv_connected(bssid);
		if (rc == 1)
			break;
		if (rc < 0)
			return -1;
		if (i % 50u == 49u)
			printf("lkpi: sta wait i=%u progress=0x%x\n", i,
			       lkpi_sta_drv_assoc_progress());
		(void)lkpi_os_delay(100);
	}
	if (i == 200u) {
		printf("lkpi: sta connect timeout ssid=%s\n", d->scan_ssid);
		return -1;
	}
	printf("lkpi: sta assoc bssid=%02x:%02x:%02x:%02x:%02x:%02x\n",
	       bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);

	/* The supplicant already owns its RSN IE and reads the BSSID through
	 * get_bssid(); the event needs no association data. */
	(void)ie;
	(void)ielen;
	(void)lkpi_wpa_post_event(d->wpa_s, EVENT_ASSOC);
	return 0;
}

static int
lkpi_sta_deauthenticate(void *priv, const u8 *addr, u16 reason_code)
{
	(void)priv;
	(void)addr;
	return lkpi_sta_drv_disconnect(reason_code);
}

static int
lkpi_sta_set_supp_port(void *priv, int authorized)
{
	(void)priv;
	(void)authorized;
	return 0;
}

static int
lkpi_sta_set_operstate(void *priv, int state)
{
	(void)priv;
	(void)state;
	return 0;
}

static void
lkpi_sta_poll(void *priv)
{
	(void)priv;
}

static int
lkpi_sta_get_bssid(void *priv, u8 *bssid)
{
	struct lkpi_sta_drv *d = priv;

	if (d == NULL || bssid == NULL || d->wpa_s == NULL)
		return -1;
	if (lkpi_sta_drv_connected(bssid) != 1)
		return -1;
	return 0;
}

static int
lkpi_sta_get_ssid(void *priv, u8 *ssid)
{
	struct lkpi_sta_drv *d = priv;

	if (d == NULL || ssid == NULL)
		return -1;
	if (d->scan_ssid_len == 0u)
		return 0;
	os_memcpy(ssid, d->scan_ssid, d->scan_ssid_len);
	return (int)d->scan_ssid_len;
}

static const u8 *
lkpi_sta_get_mac_addr(void *priv)
{
	struct lkpi_sta_drv *d = priv;

	return d != NULL ? d->mac : NULL;
}

static int
lkpi_get_capa(void *priv, struct wpa_driver_capa *capa)
{
	(void)priv;
	if (capa == NULL)
		return -1;
	os_memset(capa, 0, sizeof(*capa));
	return 0;
}

static int
lkpi_get_ext_capab(void *priv, enum wpa_driver_if_type type,
		   const u8 **ext_capab, const u8 **ext_capab_mask,
		   unsigned int *ext_capab_len)
{
	(void)priv;
	(void)type;
	if (ext_capab != NULL)
		*ext_capab = NULL;
	if (ext_capab_mask != NULL)
		*ext_capab_mask = NULL;
	if (ext_capab_len != NULL)
		*ext_capab_len = 0;
	return -1;
}

static struct hostapd_hw_modes *
lkpi_get_hw_feature_data(void *priv, u16 *num_modes, u16 *flags, u8 *dfs,
			 char *alpha2, size_t alpha2_len)
{
	struct lkpi_hostap_mode modes[3];	/* 11a + 11g + 11b */
	struct hostapd_hw_modes *out;
	int n;
	int i;
	int j;

	(void)priv;
	if (num_modes == NULL || flags == NULL || dfs == NULL)
		return NULL;
	if (alpha2 != NULL && alpha2_len > 0u)
		alpha2[0] = '\0';
	n = lkpi_hostap_drv_modes(modes, 3);
	if (n <= 0) {
		wpa_printf(MSG_ERROR, "lkpi: no usable band on the interface");
		return NULL;
	}
	out = os_zalloc((size_t)n * sizeof(*out));
	if (out == NULL)
		return NULL;
	*flags = 0;
	*dfs = 0;

	for (i = 0; i < n; i++) {
		out[i].mode = (enum hostapd_hw_mode)modes[i].mode;
		out[i].num_channels = modes[i].num_channels;
		out[i].channels = os_zalloc((size_t)modes[i].num_channels *
					    sizeof(struct hostapd_channel_data));
		out[i].num_rates = modes[i].num_rates;
		out[i].rates = os_zalloc((size_t)modes[i].num_rates *
					 sizeof(int));
		if (out[i].channels == NULL || out[i].rates == NULL)
			return NULL;
		for (j = 0; j < modes[i].num_channels; j++) {
			struct hostapd_channel_data *ch = &out[i].channels[j];

			ch->chan = (short)modes[i].channels[j].chan;
			ch->freq = modes[i].channels[j].freq;
			ch->flag = modes[i].channels[j].flags;
			ch->allowed_bw = modes[i].channels[j].allowed_bw;
			ch->max_tx_power = 20;
			dl_list_init(&ch->survey_list);
		}
		for (j = 0; j < modes[i].num_rates; j++)
			out[i].rates[j] = modes[i].rates[j];
		if (modes[i].ht_supported) {
			out[i].ht_capab = (u16)modes[i].ht_capab;
			os_memcpy(out[i].mcs_set, modes[i].mcs_set, 16);
			out[i].a_mpdu_params = modes[i].a_mpdu_params;
			out[i].flags |= HOSTAPD_MODE_FLAG_HT_INFO_KNOWN;
		}
	}
	*num_modes = (u16)n;
	return out;
}

static int
lkpi_set_key(void *priv, struct wpa_driver_set_key_params *params)
{
	struct lkpi_hostap_key key;
	int rc;

	(void)priv;
	if (params == NULL)
		return -1;
	if (params->alg == WPA_ALG_NONE) {
		rc = lkpi_hostap_drv_del_key(params->addr, params->key_idx);
		/* Deleting a key that was never installed is part of the
		 * handshake's reset order (wpa_auth clears keyidx 0 before the
		 * PTK exists). */
		if (rc != 0 && rc != -ENOENT && rc != -ENOLINK)
			lkpi_sta_note_key(0, 0, rc);
		printf("lkpi: del_key keyidx=%d rc=%d\n", params->key_idx, rc);
		return rc != 0 && rc != -ENOENT && rc != -ENOLINK ? -1 : 0;
	}
	if ((params->key_flag & KEY_FLAG_PMK) != 0u)
		return 0;	/* no PMK offload: nothing to install */
	/*
	 * Upstream 2.12 installs a pairwise key with KEY_FLAG_NEXT before it
	 * sends EAPOL-Key 4/4 and activates the RX/TX key afterwards.  This
	 * port does not implement extended key ID / an RX-only next TK, so
	 * defer that optional pre-install: installing it as a full key here
	 * makes the EAPOL-Key 4/4 frame get protected by a key the AP has not
	 * accepted yet.  The later RX/TX call installs the PTK.
	 */
	if ((params->key_flag & KEY_FLAG_PAIRWISE) != 0u &&
	    (params->key_flag & KEY_FLAG_NEXT) != 0u) {
		printf("lkpi: set_key keyidx=%d pairwise rx-next deferred\n",
		       params->key_idx);
		return 0;
	}
	if ((params->key_flag & KEY_FLAG_MODIFY) != 0u) {
		printf("lkpi: set_key modify keyidx=%d (no-op)\n",
		       params->key_idx);
		return 0;
	}
	if (params->alg != WPA_ALG_CCMP || params->key == NULL ||
	    params->key_len != 16u) {
		printf("lkpi: set_key unsupported alg=%d key_len=%u\n",
		       (int)params->alg, (unsigned)params->key_len);
		return -1;
	}
	os_memset(&key, 0, sizeof(key));
	key.addr = params->addr;
	key.key_idx = params->key_idx;
	key.cipher = LKPI_HOSTAP_CIPHER_CCMP;
	key.key = params->key;
	key.key_len = params->key_len;
	key.seq = params->seq;
	key.seq_len = params->seq_len;
	key.pairwise = (params->key_flag & KEY_FLAG_PAIRWISE) != 0u;
	key.default_key = (params->key_flag & KEY_FLAG_DEFAULT) != 0u;
	rc = lkpi_hostap_drv_set_key(&key);
	lkpi_sta_note_key(key.pairwise, key.default_key, rc);
	printf("lkpi: set_key keyidx=%d pairwise=%d default=%d rc=%d\n",
	       key.key_idx, key.pairwise, key.default_key, rc);
	return rc != 0 ? -1 : 0;
}

const struct wpa_driver_ops wpa_driver_lkpi_ops = {
	.name = "lkpi",
	.desc = "mac80211 nl80211 (in-process 2.12 port)",
	.get_capa = lkpi_get_capa,
	.get_ext_capab = lkpi_get_ext_capab,
	.get_hw_feature_data = lkpi_get_hw_feature_data,
	.init2 = lkpi_sta_init2,
	.deinit = lkpi_sta_deinit,
	.set_key = lkpi_set_key,
	.scan2 = lkpi_sta_scan2,
	.get_scan_results2 = lkpi_sta_get_scan_results2,
	.associate = lkpi_sta_associate,
	.deauthenticate = lkpi_sta_deauthenticate,
	.get_bssid = lkpi_sta_get_bssid,
	.get_ssid = lkpi_sta_get_ssid,
	.get_mac_addr = lkpi_sta_get_mac_addr,
	.set_supp_port = lkpi_sta_set_supp_port,
	.set_operstate = lkpi_sta_set_operstate,
	.poll = lkpi_sta_poll,
};
