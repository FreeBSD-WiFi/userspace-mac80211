/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wpa_driver_ops for the standard upstream 2.12 station port.
 *
 * The cfg80211/nl80211 work runs in wifi-host.  The operations below are the
 * upstream wpa_driver_ops table; each control-plane operation is a
 * synchronous request over the station link's Unix control socket, while
 * scan completion, association and deauthentication arrive asynchronously on
 * the event socket.  The event and EAPOL descriptors are driven by the
 * standard upstream eloop through the callbacks in this file and in
 * l2_packet_lkpi.c.
 */
#include "includes.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "utils/common.h"
#include "utils/eloop.h"
#include "common/ieee802_11_defs.h"
#include "drivers/driver.h"

#include "linux80211/hostap_drv.h"
#include "linux80211/sta_drv.h"

#include "sta_link_client.h"
#include "sta_link_proto.h"

#define LKPI_STA_CONNECT_RETRIES 50u
#define LKPI_STA_CONNECT_WAIT_MS 100u

struct lkpi_sta_drv {
    void *wpa_s;
    unsigned char mac[6];
    char ifname[17];
    char ssid[STA_LINK_MAX_SSID + 1];
    unsigned int ssid_len;
    unsigned int assoc_freq;
    int link_open;
    int event_registered;
    int event_fd;
};

static void lkpi_sta_sleep_ms(unsigned int ms)
{
    struct timespec ts;

    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}

static int lkpi_sta_param_copy(char *dst, size_t dst_len, const char *src, size_t len)
{
    if (len == 0u || len >= dst_len)
        return -1;
    memcpy(dst, src, len);
    dst[len] = '\0';
    return 0;
}

static void lkpi_sta_default_path(char *dst, size_t dst_len, const char *env, const char *fallback)
{
    const char *value = env != NULL ? getenv(env) : NULL;

    if (value != NULL && value[0] != '\0' && strlen(value) < dst_len) {
        (void)snprintf(dst, dst_len, "%s", value);
        return;
    }
    (void)snprintf(dst, dst_len, "%s", fallback);
}

/*
 * Paths are normally the defaults above.  When a deployment runs wifi-host
 * with non-default --control-socket/--event-socket/--eapol-socket paths, the
 * standard wpa_supplicant config can carry matching driver_param tokens:
 *
 *   driver_param="control=/path event=/path eapol=/path"
 *
 * or the usual -p command-line option can supply them.  Environment values
 * (WIFI_HOST_CONTROL_SOCKET, WIFI_HOST_EVENT_SOCKET,
 * WIFI_HOST_EAPOL_SOCKET) are used as the initial defaults.
 */
static int lkpi_sta_resolve_paths(const char *param, char *control, size_t control_len, char *event, size_t event_len,
                                  char *eapol, size_t eapol_len)
{
    const char *p = param != NULL ? param : "";

    lkpi_sta_default_path(control, control_len, "WIFI_HOST_CONTROL_SOCKET", STA_LINK_DEFAULT_CONTROL_SOCKET);
    lkpi_sta_default_path(event, event_len, "WIFI_HOST_EVENT_SOCKET", STA_LINK_DEFAULT_EVENT_SOCKET);
    lkpi_sta_default_path(eapol, eapol_len, "WIFI_HOST_EAPOL_SOCKET", STA_LINK_DEFAULT_EAPOL_SOCKET);

    while (*p != '\0') {
        const char *tok;
        const char *eq;
        size_t tok_len;
        size_t val_len;

        while (*p != '\0' && isspace((unsigned char)*p))
            p++;
        if (*p == '\0')
            break;
        tok = p;
        while (*p != '\0' && !isspace((unsigned char)*p))
            p++;
        tok_len = (size_t)(p - tok);
        eq = memchr(tok, '=', tok_len);
        if (eq == NULL)
            continue;
        val_len = tok_len - (size_t)(eq - tok) - 1u;
        if (val_len == 0u)
            continue;
        if ((size_t)(eq - tok) == 7u && memcmp(tok, "control", 7) == 0) {
            if (lkpi_sta_param_copy(control, control_len, eq + 1, val_len) != 0)
                return -EINVAL;
        } else if ((size_t)(eq - tok) == 5u && memcmp(tok, "event", 5) == 0) {
            if (lkpi_sta_param_copy(event, event_len, eq + 1, val_len) != 0)
                return -EINVAL;
        } else if ((size_t)(eq - tok) == 5u && memcmp(tok, "eapol", 5) == 0) {
            if (lkpi_sta_param_copy(eapol, eapol_len, eq + 1, val_len) != 0)
                return -EINVAL;
        }
    }
    return 0;
}

static void lkpi_sta_event_handler(int sock, void *eloop_ctx, void *sock_ctx)
{
    struct lkpi_sta_drv *d = eloop_ctx;
    struct sta_link_event ev;
    union wpa_event_data data;
    int rc;

    (void)sock;
    (void)sock_ctx;
    if (d == NULL)
        return;
    rc = lkpi_sta_link_read_event(&ev);
    if (rc <= 0) {
        wpa_printf(MSG_INFO, "lkpi: station link event socket closed (%d)", rc);
        eloop_terminate();
        return;
    }
    os_memset(&data, 0, sizeof(data));
    switch (ev.type) {
        case STA_LINK_EVT_SCAN_DONE:
            data.scan_info.aborted = ev.status != 0;
            data.scan_info.nl_scan_event = 1;
            wpa_supplicant_event(d->wpa_s, EVENT_SCAN_RESULTS, &data);
            break;
        case STA_LINK_EVT_ASSOC:
            /* get_bssid() asks the host for the result; the supplicant
		 * already has its own RSN IE.  Pass the associated frequency so
		 * standard status and later off-channel work see the real
		 * operating channel instead of freq=0. */
            data.assoc_info.freq = d->assoc_freq;
            wpa_supplicant_event(d->wpa_s, EVENT_ASSOC, &data);
            break;
        case STA_LINK_EVT_ASSOC_REJECT:
            data.assoc_reject.bssid = ev.bssid;
            data.assoc_reject.status_code = (u16)ev.status;
            data.assoc_reject.timed_out = ev.timed_out != 0u;
            wpa_supplicant_event(d->wpa_s, EVENT_ASSOC_REJECT, &data);
            break;
        case STA_LINK_EVT_DISCONNECT:
            data.deauth_info.addr = is_zero_ether_addr(ev.bssid) ? NULL : ev.bssid;
            data.deauth_info.reason_code = (u16)ev.reason;
            data.deauth_info.locally_generated = ev.locally_generated != 0u;
            wpa_supplicant_event(d->wpa_s, EVENT_DEAUTH, &data);
            break;
        default:
            wpa_printf(MSG_DEBUG, "lkpi: unknown station event %u", (unsigned int)ev.type);
            break;
    }
}

static void *lkpi_sta_init2(void *ctx, const char *ifname, void *global_priv, enum wpa_p2p_mode p2p_mode)
{
    struct lkpi_sta_drv *d;
    size_t len;

    (void)global_priv;
    (void)p2p_mode;
    if (ifname == NULL)
        return NULL;
    len = strlen(ifname);
    if (len == 0u || len >= sizeof(d->ifname))
        return NULL;
    d = os_zalloc(sizeof(*d));
    if (d == NULL)
        return NULL;
    d->wpa_s = ctx;
    os_strlcpy(d->ifname, ifname, sizeof(d->ifname));
    return d;
}

static int lkpi_sta_set_param(void *priv, const char *param)
{
    struct lkpi_sta_drv *d = priv;
    char control[STA_LINK_PATH_MAX];
    char event[STA_LINK_PATH_MAX];
    char eapol[STA_LINK_PATH_MAX];
    unsigned int i;
    int rc;

    if (d == NULL)
        return -1;
    if (d->link_open)
        return 0;
    if (lkpi_sta_resolve_paths(param, control, sizeof(control), event, sizeof(event), eapol, sizeof(eapol)) != 0) {
        wpa_printf(MSG_ERROR, "lkpi: invalid driver_param");
        return -1;
    }
    for (i = 0; i < LKPI_STA_CONNECT_RETRIES; i++) {
        rc = lkpi_sta_link_open(control, event, eapol);
        if (rc == 0) {
            rc = lkpi_hostap_drv_open(d->ifname);
            if (rc == 0)
                break;
            lkpi_sta_link_close();
        }
        if (i + 1u < LKPI_STA_CONNECT_RETRIES)
            lkpi_sta_sleep_ms(LKPI_STA_CONNECT_WAIT_MS);
    }
    if (i == LKPI_STA_CONNECT_RETRIES) {
        wpa_printf(MSG_ERROR, "lkpi: cannot reach wifi-host control=%s event=%s eapol=%s", control, event, eapol);
        return -1;
    }
    if (lkpi_sta_drv_mac(d->mac) != 0) {
        lkpi_sta_link_close();
        return -1;
    }
    d->event_fd = lkpi_sta_link_event_fd();
    if (d->event_fd < 0 || eloop_register_read_sock(d->event_fd, lkpi_sta_event_handler, d, NULL) != 0) {
        wpa_printf(MSG_ERROR, "lkpi: cannot register station events");
        lkpi_sta_link_close();
        return -1;
    }
    d->event_registered = 1;
    d->link_open = 1;
    wpa_printf(MSG_INFO, "lkpi: station link connected ifname=%s mac=" MACSTR, d->ifname, MAC2STR(d->mac));
    return 0;
}

static void lkpi_sta_deinit(void *priv)
{
    struct lkpi_sta_drv *d = priv;

    if (d == NULL)
        return;
    if (d->event_registered) {
        eloop_unregister_read_sock(d->event_fd);
        d->event_registered = 0;
    }
    if (d->link_open) {
        lkpi_hostap_drv_close();
        lkpi_sta_link_close();
        d->link_open = 0;
    }
    os_free(d);
}

static int lkpi_sta_scan2(void *priv, struct wpa_driver_scan_params *params)
{
    struct lkpi_sta_drv *d = priv;
    const char *ssid = NULL;
    size_t ssid_len = 0;
    unsigned int freq = 0;
    int rc;

    if (d == NULL || params == NULL || !d->link_open)
        return -1;
    if (params->num_ssids > 0 && params->ssids != NULL && params->ssids[0].ssid != NULL &&
        params->ssids[0].ssid_len != 0u) {
        ssid = (const char *)params->ssids[0].ssid;
        ssid_len = params->ssids[0].ssid_len;
    }
    if (ssid_len > STA_LINK_MAX_SSID)
        return -1;
    if (params->freqs != NULL && params->freqs[0] > 0 && params->freqs[1] == 0)
        freq = (unsigned int)params->freqs[0];
    /* The host seam takes one SSID and one frequency.  Extra requested
	 * SSIDs/frequencies are deliberately dropped instead of failing the
	 * scan; scanning all channels is a superset of a directed scan. */
    rc = lkpi_sta_drv_scan(ssid, (unsigned int)ssid_len, freq);
    if (rc != 0) {
        wpa_printf(MSG_DEBUG, "lkpi: scan trigger failed rc=%d", rc);
        return -1;
    }
    return 0;
}

static struct wpa_scan_results *lkpi_sta_get_scan_results2(void *priv)
{
    struct lkpi_sta_drv *d = priv;
    struct wpa_scan_results *res;
    unsigned int count;
    unsigned int i;
    unsigned int num = 0;
    int rc;

    if (d == NULL || !d->link_open)
        return NULL;
    rc = lkpi_sta_drv_scan_results_count();
    if (rc < 0) {
        wpa_printf(MSG_DEBUG, "lkpi: scan count failed rc=%d", rc);
        return NULL;
    }
    count = (unsigned int)rc;
    res = os_zalloc(sizeof(*res));
    if (res == NULL)
        return NULL;
    if (count != 0u) {
        res->res = os_calloc(count, sizeof(*res->res));
        if (res->res == NULL) {
            os_free(res);
            return NULL;
        }
    }
    for (i = 0; i < count; i++) {
        struct lkpi_sta_bss bss;
        unsigned char ie[STA_LINK_MAX_IE];
        unsigned int ie_len = 0;
        struct wpa_scan_res *r;

        os_memset(&bss, 0, sizeof(bss));
        rc = lkpi_sta_drv_scan_results_get(i, &bss, ie, sizeof(ie), &ie_len);
        if (rc == -EMSGSIZE) {
            wpa_printf(MSG_DEBUG, "lkpi: skipping scan result %u with oversized IEs", i);
            continue;
        }
        if (rc == -ENOENT)
            break;
        if (rc < 0) {
            wpa_printf(MSG_DEBUG, "lkpi: scan result %u failed rc=%d", i, rc);
            break;
        }
        r = os_zalloc(sizeof(*r) + ie_len);
        if (r == NULL)
            break;
        os_memcpy(r->bssid, bss.bssid, ETH_ALEN);
        r->freq = bss.freq;
        r->beacon_int = (u16)bss.beacon_int;
        r->caps = (u16)bss.capability;
        r->level = bss.signal;
        r->flags = WPA_SCAN_LEVEL_DBM;
        r->ie_len = ie_len;
        if (ie_len != 0u)
            os_memcpy(r + 1, ie, ie_len);
        res->res[num++] = r;
    }
    res->num = num;
    os_get_reltime(&res->fetch_time);
    return res;
}

static int lkpi_sta_has_wpa_ie(const u8 *ie, size_t len)
{
    while (ie != NULL && len >= 2u) {
        u8 id = ie[0];
        u8 elen = ie[1];

        if ((size_t)elen + 2u > len)
            break;
        if (id == WLAN_EID_RSN)
            return 1;
        if (id == WLAN_EID_VENDOR_SPECIFIC && elen >= 4u && ie[2] == 0x00 && ie[3] == 0x50 && ie[4] == 0xf2 &&
            ie[5] == 0x01)
            return 1;
        ie += 2u + elen;
        len -= 2u + (size_t)elen;
    }
    return 0;
}

static int lkpi_sta_associate(void *priv, struct wpa_driver_associate_params *params)
{
    struct lkpi_sta_drv *d = priv;
    struct lkpi_sta_connect c;
    unsigned int ielen;
    int rc;

    if (d == NULL || params == NULL || params->ssid == NULL || params->ssid_len == 0u ||
        params->ssid_len > STA_LINK_MAX_SSID || !d->link_open)
        return -1;
    ielen = (unsigned int)params->wpa_ie_len;
    if (ielen > STA_LINK_MAX_IE)
        return -1;
    os_memset(&c, 0, sizeof(c));
    c.ssid = (const char *)params->ssid;
    c.ssid_len = (unsigned int)params->ssid_len;
    c.bssid = params->bssid != NULL && !is_zero_ether_addr(params->bssid) ? params->bssid : NULL;
    c.freq_mhz = params->freq.freq > 0 ? (unsigned int)params->freq.freq : 0u;
    c.ie = params->wpa_ie;
    c.ie_len = ielen;
    /* WPA_KEY_MGMT_NONE is a non-zero bitmask value, and an open network
	 * still carries assoc IEs (for example supported operating classes).
	 * Only an RSN/WPA security IE or a WPA protocol selection means the
	 * BSS privacy bit should be set in the driver connect request. */
    c.privacy = params->wpa_proto != 0u || lkpi_sta_has_wpa_ie(params->wpa_ie, ielen);
    os_memcpy(d->ssid, params->ssid, params->ssid_len);
    d->ssid[params->ssid_len] = '\0';
    d->ssid_len = (unsigned int)params->ssid_len;
    d->assoc_freq = c.freq_mhz;
    wpa_printf(MSG_DEBUG,
               "lkpi: associate ssid_len=%u bssid_set=%d freq=%u privacy=%d "
               "wpa_ie_len=%u wpa_proto=%u key_mgmt_suite=%u",
               c.ssid_len, c.bssid != NULL, c.freq_mhz, c.privacy, c.ie_len, params->wpa_proto, params->key_mgmt_suite);
    rc = lkpi_sta_drv_connect(&c);
    if (rc != 0 && rc != -EALREADY) {
        wpa_printf(MSG_DEBUG, "lkpi: connect request failed rc=%d", rc);
        return -1;
    }
    /* Completion (or rejection) arrives on the event socket. */
    return 0;
}

static int lkpi_sta_deauthenticate(void *priv, const u8 *addr, u16 reason_code)
{
    struct lkpi_sta_drv *d = priv;

    (void)addr;
    if (d == NULL || !d->link_open)
        return -1;
    return lkpi_sta_drv_disconnect(reason_code) == 0 ? 0 : -1;
}

static int lkpi_sta_set_supp_port(void *priv, int authorized)
{
    (void)priv;
    (void)authorized;
    return 0;
}

static int lkpi_sta_set_operstate(void *priv, int state)
{
    struct lkpi_sta_drv *d = priv;
    int rc;

    if (d == NULL || !d->link_open)
        return -1;
    if (state == 1) {
        rc = lkpi_sta_link_send_ready();
        if (rc != 0) {
            wpa_printf(MSG_DEBUG, "lkpi: READY request failed rc=%d", rc);
            return -1;
        }
    }
    return 0;
}

static void lkpi_sta_poll(void *priv)
{
    (void)priv;
}

static int lkpi_sta_get_bssid(void *priv, u8 *bssid)
{
    struct lkpi_sta_drv *d = priv;

    if (d == NULL || bssid == NULL || !d->link_open)
        return -1;
    return lkpi_sta_drv_connected(bssid) == 1 ? 0 : -1;
}

static int lkpi_sta_get_ssid(void *priv, u8 *ssid)
{
    struct lkpi_sta_drv *d = priv;

    if (d == NULL || ssid == NULL)
        return -1;
    if (d->ssid_len == 0u)
        return 0;
    os_memcpy(ssid, d->ssid, d->ssid_len);
    return (int)d->ssid_len;
}

static const u8 *lkpi_sta_get_mac_addr(void *priv)
{
    struct lkpi_sta_drv *d = priv;

    return d != NULL ? d->mac : NULL;
}

static int lkpi_get_capa(void *priv, struct wpa_driver_capa *capa)
{
    (void)priv;
    if (capa == NULL)
        return -1;
    os_memset(capa, 0, sizeof(*capa));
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
        out[i].channels = os_zalloc((size_t)modes[i].num_channels * sizeof(struct hostapd_channel_data));
        out[i].num_rates = modes[i].num_rates;
        out[i].rates = os_zalloc((size_t)modes[i].num_rates * sizeof(int));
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

static int lkpi_set_key(void *priv, struct wpa_driver_set_key_params *params)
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
            wpa_printf(MSG_DEBUG, "lkpi: del_key keyidx=%d rc=%d", params->key_idx, rc);
        return rc != 0 && rc != -ENOENT && rc != -ENOLINK ? -1 : 0;
    }
    if ((params->key_flag & KEY_FLAG_PMK) != 0u)
        return 0; /* no PMK offload: nothing to install */
    /*
	 * Upstream 2.12 installs a pairwise key with KEY_FLAG_NEXT before it
	 * sends EAPOL-Key 4/4 and activates the RX/TX key afterwards.  This
	 * port does not implement extended key ID / an RX-only next TK, so
	 * defer that optional pre-install: installing it as a full key here
	 * makes the EAPOL-Key 4/4 frame get protected by a key the AP has not
	 * accepted yet.  The later RX/TX call installs the PTK.
	 */
    if ((params->key_flag & KEY_FLAG_PAIRWISE) != 0u && (params->key_flag & KEY_FLAG_NEXT) != 0u)
        return 0;
    if ((params->key_flag & KEY_FLAG_MODIFY) != 0u)
        return 0;
    if (params->alg != WPA_ALG_CCMP || params->key == NULL || params->key_len != 16u) {
        wpa_printf(MSG_DEBUG, "lkpi: set_key unsupported alg=%d key_len=%u", (int)params->alg,
                   (unsigned)params->key_len);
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
    if (rc != 0)
        wpa_printf(MSG_DEBUG, "lkpi: set_key keyidx=%d pairwise=%d default=%d rc=%d", key.key_idx, key.pairwise,
                   key.default_key, rc);
    return rc != 0 ? -1 : 0;
}

const struct wpa_driver_ops wpa_driver_lkpi_ops = {
    .name = "lkpi",
    .desc = "mac80211 nl80211 (Unix-socket 2.12 station port)",
    .get_capa = lkpi_get_capa,
    .get_ext_capab = lkpi_get_ext_capab,
    .get_hw_feature_data = lkpi_get_hw_feature_data,
    .init2 = lkpi_sta_init2,
    .deinit = lkpi_sta_deinit,
    .set_param = lkpi_sta_set_param,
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
