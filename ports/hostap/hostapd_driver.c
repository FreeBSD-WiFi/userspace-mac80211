/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostapd_driver.c
 * @brief   hostapd 2.12 wpa_driver_ops for the in-process cfg80211/nl80211
 *          stack, on top of the plain-C hostap_drv.h seam.
 *
 * The hostapd core, OS and eloop are the upstream 2.12/FreeBSD-ports tree;
 * the driver table is this repository's first-party adapter.  No Linux type
 * appears here: the seam passes channel/mode tables, management frames, keys
 * and station records as plain C buffers.
 */
#include "includes.h"

#include "utils/common.h"
#include "drivers/driver.h"
#include "l2_packet/l2_packet.h"
#include "ap/hw_features.h"

#include "linux80211/hostap_drv.h"
#include "linux80211/hostap_ap.h"

struct lkpi_hostap_drv {
    struct hostapd_data *hapd;
    int opened;
};

static void *lkpi_hapd_init(struct hostapd_data *hapd, struct wpa_init_params *params)
{
    struct lkpi_hostap_drv *drv;
    const unsigned char *mac;

    if (hapd == NULL || params == NULL || params->ifname == NULL)
        return NULL;
    if (lkpi_hostap_drv_open(params->ifname) != 0) {
        wpa_printf(MSG_ERROR, "hostapd/lkpi: no netdev for %s", params->ifname);
        return NULL;
    }
    drv = os_zalloc(sizeof(*drv));
    if (drv == NULL) {
        lkpi_hostap_drv_close();
        return NULL;
    }
    drv->hapd = hapd;
    drv->opened = 1;
    mac = lkpi_hostap_drv_mac();
    if (mac != NULL && params->own_addr != NULL)
        os_memcpy(params->own_addr, mac, ETH_ALEN);
    return drv;
}

static void lkpi_hapd_deinit(void *priv)
{
    struct lkpi_hostap_drv *drv = priv;

    if (drv != NULL && drv->opened) {
        (void)lkpi_hostap_drv_stop_ap();
        lkpi_hostap_drv_close();
    }
    os_free(drv);
}

static int lkpi_get_capa(void *priv, struct wpa_driver_capa *capa)
{
    (void)priv;
    if (capa == NULL)
        return -1;
    os_memset(capa, 0, sizeof(*capa));
    /* hostapd owns the AP MLME; the data path and station table are in
	 * mac80211.  The teardown flag is deliberately left clear so hostapd
	 * flushes station/key state through the driver before it stops the AP. */
    capa->flags = WPA_DRIVER_FLAGS_AP_MLME;
    return 0;
}

static int lkpi_get_ext_capab(void *priv, enum wpa_driver_if_type type, const u8 **ext_capab, const u8 **ext_capab_mask,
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

static struct hostapd_hw_modes *lkpi_get_hw_feature_data(void *priv, u16 *num_modes, u16 *flags, u8 *dfs, char *alpha2,
                                                         size_t alpha2_len)
{
    struct lkpi_hostap_mode modes[3]; /* 11a + 11g + 11b */
    struct hostapd_hw_modes *out;
    int n;
    int i;
    int j;

    (void)priv;
    if (num_modes == NULL || flags == NULL || dfs == NULL)
        return NULL;
    if (alpha2 != NULL && alpha2_len > 0)
        alpha2[0] = '\0';
    n = lkpi_hostap_drv_modes(modes, 3);
    if (n <= 0) {
        wpa_printf(MSG_ERROR, "hostapd/lkpi: no usable band");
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
        out[i].channels = os_zalloc((size_t)modes[i].num_channels * sizeof(struct hostapd_channel_data));
        out[i].num_rates = modes[i].num_rates;
        out[i].rates = os_zalloc((size_t)modes[i].num_rates * sizeof(int));
        if (out[i].channels == NULL || out[i].rates == NULL) {
            hostapd_free_hw_features(out, (u16)n);
            return NULL;
        }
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

static int lkpi_set_ap(void *priv, struct wpa_driver_ap_params *params)
{
    struct lkpi_hostap_ap_params p;

    (void)priv;
    if (params == NULL || params->head == NULL || params->head_len == 0)
        return -1;
    os_memset(&p, 0, sizeof(p));
    p.head = params->head;
    p.head_len = params->head_len;
    p.tail = params->tail;
    p.tail_len = params->tail_len;
    p.ssid = params->ssid;
    p.ssid_len = params->ssid_len;
    if (params->freq != NULL) {
        p.freq = params->freq->freq;
        p.bw_mhz = (int)params->freq->bandwidth;
    }
    p.beacon_int = params->beacon_int;
    p.dtim = params->dtim_period;
    p.privacy = params->privacy;
    if (lkpi_hostap_drv_set_ap(&p) != 0) {
        wpa_printf(MSG_ERROR, "hostapd/lkpi: START_AP failed");
        return -1;
    }
    return 0;
}

static int lkpi_stop_ap(void *priv, int link_id)
{
    (void)priv;
    (void)link_id;
    return lkpi_hostap_drv_stop_ap() == 0 ? 0 : -1;
}

static int lkpi_send_mlme(void *priv, const u8 *data, size_t data_len, int noack, unsigned int freq,
                          const u16 *csa_offs, size_t csa_offs_len, int no_encrypt, unsigned int wait, int link_id)
{
    (void)priv;
    (void)freq;
    (void)csa_offs;
    (void)csa_offs_len;
    (void)no_encrypt;
    (void)wait;
    (void)link_id;
    if (data == NULL || data_len < 24)
        return -1;
    if (lkpi_hostap_drv_send_mlme(data, data_len, noack) != 0) {
        wpa_printf(MSG_DEBUG, "hostapd/lkpi: mgmt tx len=%u failed", (unsigned)data_len);
        return -1;
    }
    /*
	 * A noack=0 management frame is one hostapd wants the fate of (the
	 * association responses are the ones that matter).  The hand-off
	 * returns once mac80211 accepted the frame, so the status is reported
	 * from that point; the ACK bit is the hand-off's, not the air's.
	 */
    if (!noack && lkpi_hostap_mgmt_tx_status(data, (unsigned int)data_len, 1) != 0)
        wpa_printf(MSG_DEBUG, "hostapd/lkpi: tx status post failed");
    return 0;
}

static int lkpi_send_eapol(void *priv, const u8 *addr, const u8 *data, size_t data_len, int encrypt, const u8 *own_addr,
                           u32 flags, int link_id)
{
    struct l2_ethhdr *eth;
    unsigned char *buf;
    size_t len;
    int rc;

    (void)priv;
    (void)encrypt;
    (void)flags;
    (void)link_id;
    if (addr == NULL || data == NULL || own_addr == NULL || data_len > 2000u)
        return -1;
    len = sizeof(*eth) + data_len;
    buf = os_malloc(len);
    if (buf == NULL)
        return -1;
    eth = (struct l2_ethhdr *)buf;
    os_memcpy(eth->h_dest, addr, ETH_ALEN);
    os_memcpy(eth->h_source, own_addr, ETH_ALEN);
    eth->h_proto = host_to_be16(ETH_P_EAPOL);
    os_memcpy(eth + 1, data, data_len);
    rc = lkpi_hostap_drv_eapol_tx(buf, len);
    os_free(buf);
    lkpi_hostap_eapol_tx_note(rc);
    return rc != 0 ? -1 : 0;
}

static int lkpi_set_key(void *priv, struct wpa_driver_set_key_params *params)
{
    struct lkpi_hostap_key key;
    int rc;

    (void)priv;
    if (params == NULL)
        return -1;
    if (params->alg == WPA_ALG_NONE) {
        rc = lkpi_hostap_drv_del_key(params->addr, params->key_idx);
        if (rc != 0 && rc != -ENOENT && rc != -ENOLINK)
            lkpi_hostap_key_note(0, 0, rc);
        return rc != 0 && rc != -ENOENT && rc != -ENOLINK ? -1 : 0;
    }
    if ((params->key_flag & KEY_FLAG_PMK) != 0u)
        return 0; /* no PMK offload: nothing to install */
    if ((params->key_flag & KEY_FLAG_MODIFY) != 0u) {
        /* The key is already installed; only its RX/TX state changes,
		 * which mac80211 owns. */
        return 0;
    }
    if (params->alg != WPA_ALG_CCMP || params->key == NULL || params->key_len != 16u)
        return -1;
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
    lkpi_hostap_key_note(key.pairwise, key.default_key, rc);
    return rc != 0 ? -1 : 0;
}

static int lkpi_sta_add(void *priv, struct hostapd_sta_add_params *params)
{
    struct lkpi_hostap_sta_add sta;

    (void)priv;
    if (params == NULL || params->addr == NULL)
        return -1;
    os_memset(&sta, 0, sizeof(sta));
    sta.addr = params->addr;
    sta.aid = params->aid;
    sta.capability = params->capability;
    sta.listen_interval = params->listen_interval;
    sta.rates = params->supp_rates;
    sta.rates_len = params->supp_rates_len;
    if (params->ht_capabilities != NULL) {
        sta.ht_capa = params->ht_capabilities;
        sta.ht_capa_len = sizeof(struct ieee80211_ht_capabilities);
    }
    sta.wmm = (params->flags & WPA_STA_WMM) != 0u;
    return lkpi_hostap_drv_sta_add(&sta) == 0 ? 0 : -1;
}

static int lkpi_sta_remove(void *priv, const u8 *addr)
{
    (void)priv;
    if (addr == NULL)
        return -1;
    return lkpi_hostap_drv_sta_del(addr) == 0 ? 0 : -1;
}

static int lkpi_sta_set_flags(void *priv, const u8 *addr, unsigned int total_flags, unsigned int flags_or,
                              unsigned int flags_and)
{
    unsigned int flags;

    (void)priv;
    if (addr == NULL)
        return -1;
    flags = total_flags;
    flags |= flags_or;
    flags &= flags_and;
    return lkpi_hostap_drv_sta_authorized(addr, (flags & WPA_STA_AUTHORIZED) != 0u) == 0 ? 0 : -1;
}

static int lkpi_set_freq(void *priv, struct hostapd_freq_params *freq)
{
    (void)priv;
    (void)freq;
    return 0;
}

static int lkpi_set_rts(void *priv, int rts)
{
    (void)priv;
    (void)rts;
    return 0;
}

static int lkpi_set_frag(void *priv, int frag)
{
    (void)priv;
    (void)frag;
    return 0;
}

static int lkpi_set_country(void *priv, const char *country)
{
    (void)priv;
    (void)country;
    return 0;
}

const struct wpa_driver_ops wpa_driver_lkpi_ops = {
    .name = "lkpi",
    .desc = "in-process cfg80211/nl80211 (host AP port)",
    .get_capa = lkpi_get_capa,
    .get_ext_capab = lkpi_get_ext_capab,
    .get_hw_feature_data = lkpi_get_hw_feature_data,
    .set_key = lkpi_set_key,
    .set_freq = lkpi_set_freq,
    .set_rts = lkpi_set_rts,
    .set_frag = lkpi_set_frag,
    .set_country = lkpi_set_country,
    .hapd_init = lkpi_hapd_init,
    .hapd_deinit = lkpi_hapd_deinit,
    .set_ap = lkpi_set_ap,
    .stop_ap = lkpi_stop_ap,
    .send_mlme = lkpi_send_mlme,
    .hapd_send_eapol = lkpi_send_eapol,
    .sta_add = lkpi_sta_add,
    .sta_remove = lkpi_sta_remove,
    .sta_set_flags = lkpi_sta_set_flags,
};
