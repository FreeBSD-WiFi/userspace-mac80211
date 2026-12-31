/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostapd_runtime.c
 * @brief   Host-side in-process hostapd 2.12 runtime for the AP role.
 *
 * hostapd's own main() is a daemon/config-file entry.  The host AP port only
 * needs one programmatically configured interface and the ability to start and
 * stop it from the CLI, so this file supplies the equivalent of its startup:
 * interface collection, config callback, driver init, eloop thread, event
 * queue and teardown.  The hostapd core, OS layer and eloop are the upstream
 * 2.12/FreeBSD-ports tree; the first-party glue is the driver in
 * hostapd_driver.c and this runtime.
 *
 * The hostapd thread owns all hostapd state.  Driver/RX callbacks copy event
 * data into a bounded queue and wake the eloop through a socketpair; the eloop
 * read handler dispatches it with wpa_supplicant_event() in the hostapd
 * thread.  The CLI thread only starts/stops and polls an atomic ready flag.
 */
#include "includes.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

#include "utils/common.h"
#include "utils/eloop.h"
#include "common/ieee802_11_defs.h"
#include "drivers/driver.h"
#include "ap/hostapd.h"
#include "ap/ap_config.h"
#include "ap/ap_drv_ops.h"
#include "ap/sta_info.h"
#include "ap/wpa_auth.h"
#include "crypto/random.h"
#include "eap_server/eap_methods.h"
#include "eap_register.h"

#include "linux80211/hostap_drv.h"
#include "linux80211/hostap_ap.h"
#include "lkpinetif_seam.h"

#define LKPI_HAPD_EVENT_QUEUE_MAX  32u
#define LKPI_HAPD_START_TIMEOUT_MS 15000u
#define LKPI_HAPD_WAKE_BUF         16
#define LKPI_HAPD_PERIODIC_SEC     10

struct lkpi_hostap_cfg_store {
    int valid;
    char ifname[IFNAMSIZ + 1];
    char ssid[SSID_MAX_LEN + 1];
    size_t ssid_len;
    char passphrase[64];
    int has_passphrase;
    unsigned int channel;
    unsigned int beacon_int;
    unsigned int dtim;
    unsigned int freq_mhz;
    unsigned int hw_mode;
};

struct lkpi_hapd_event {
    struct lkpi_hapd_event *next;
    void *ctx;
    enum wpa_event_type event;
    int has_data;
    union wpa_event_data data;
    u8 mac[ETH_ALEN];
    u8 *buf;
    size_t buf_len;
};

struct lkpi_hapd_runtime {
    struct hapd_interfaces interfaces;
    struct hostapd_iface *iface;
    void **drv_priv;
    size_t drv_count;
    int program_initialized;
    int eap_methods_registered;
    int eloop_initialized;
    int read_sock_registered;
    int wake_fd[2];
    pthread_t thread;
    int thread_started;
};

static struct lkpi_hapd_runtime s_rt;
static struct lkpi_hostap_cfg_store s_cfg;

static pthread_mutex_t s_queue_lock = PTHREAD_MUTEX_INITIALIZER;
static struct lkpi_hapd_event *s_queue_head;
static struct lkpi_hapd_event *s_queue_tail;
static unsigned int s_queue_count;
static struct hostapd_data *s_hapd;

static atomic_int s_running;
static atomic_int s_ready;
static atomic_int s_start_error;
static atomic_int s_thread_exited;
static atomic_int s_stop_requested;
static atomic_uint s_sta_count;
static atomic_uint s_wpa2_count;
static atomic_uint s_ptk;
static atomic_uint s_gtk;
static atomic_uint s_key_fail;
static atomic_uint s_eapol_tx;
static atomic_uint s_eapol_rx;
static atomic_uint s_eapol_drop;

static int s_started;

static struct hostapd_config *lkpi_hostap_config_read(const char *fname);
static int lkpi_hostapd_driver_init(struct hostapd_iface *iface);
static int lkpi_hostap_start_thread(void);
static void lkpi_hapd_eapol_sink(const unsigned char src[6], const unsigned char *pdu, size_t len, void *arg);

static uint64_t lkpi_hapd_now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void lkpi_hapd_sleep_ms(unsigned int ms)
{
    struct timespec ts;

    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    (void)nanosleep(&ts, NULL);
}

static void lkpi_hapd_free_event(struct lkpi_hapd_event *msg)
{
    if (msg == NULL)
        return;
    os_free(msg->buf);
    os_free(msg);
}

static void lkpi_hapd_wake(void)
{
    char c = 'x';
    ssize_t n;

    if (s_rt.wake_fd[1] < 0)
        return;
    n = write(s_rt.wake_fd[1], &c, 1);
    (void)n;
}

static int lkpi_hapd_enqueue(struct lkpi_hapd_event *msg)
{
    int rc = 0;

    pthread_mutex_lock(&s_queue_lock);
    if (!atomic_load(&s_running) || s_hapd == NULL) {
        rc = -ENODEV;
    } else if (s_queue_count >= LKPI_HAPD_EVENT_QUEUE_MAX) {
        rc = -ENOSPC;
    } else {
        msg->ctx = s_hapd;
        msg->next = NULL;
        if (s_queue_tail != NULL)
            s_queue_tail->next = msg;
        else
            s_queue_head = msg;
        s_queue_tail = msg;
        s_queue_count++;
        lkpi_hapd_wake();
    }
    pthread_mutex_unlock(&s_queue_lock);
    if (rc != 0)
        lkpi_hapd_free_event(msg);
    return rc;
}

static struct lkpi_hapd_event *lkpi_hapd_event_alloc(size_t buf_len, int copy_mac, const void *mac)
{
    struct lkpi_hapd_event *msg;

    msg = os_zalloc(sizeof(*msg));
    if (msg == NULL)
        return NULL;
    if (buf_len != 0u) {
        msg->buf = os_zalloc(buf_len);
        if (msg->buf == NULL) {
            os_free(msg);
            return NULL;
        }
        msg->buf_len = buf_len;
    }
    if (copy_mac && mac != NULL)
        os_memcpy(msg->mac, mac, ETH_ALEN);
    return msg;
}

static void lkpi_hapd_update_counts(struct hostapd_data *hapd)
{
    struct sta_info *sta;
    unsigned int wpa2 = 0;

    if (hapd == NULL)
        return;
    atomic_store(&s_sta_count, (unsigned int)hapd->num_sta);
    for (sta = hapd->sta_list; sta != NULL; sta = sta->next) {
        if (sta->wpa_sm != NULL && wpa_auth_pairwise_set(sta->wpa_sm))
            wpa2++;
    }
    atomic_store(&s_wpa2_count, wpa2);
}

static void lkpi_hapd_drain_events(void)
{
    struct lkpi_hapd_event *msg;

    pthread_mutex_lock(&s_queue_lock);
    msg = s_queue_head;
    s_queue_head = NULL;
    s_queue_tail = NULL;
    s_queue_count = 0;
    pthread_mutex_unlock(&s_queue_lock);

    while (msg != NULL) {
        struct lkpi_hapd_event *next = msg->next;

        if (msg->ctx != NULL)
            wpa_supplicant_event(msg->ctx, msg->event, msg->has_data ? &msg->data : NULL);
        if (msg->ctx != NULL)
            lkpi_hapd_update_counts(msg->ctx);
        lkpi_hapd_free_event(msg);
        msg = next;
    }
}

static void lkpi_hapd_periodic(void *eloop_ctx, void *timeout_ctx)
{
    struct lkpi_hapd_runtime *rt = eloop_ctx;
    struct hostapd_data *hapd;

    (void)timeout_ctx;
    if (atomic_load(&s_stop_requested))
        return;
    if (rt->iface != NULL && rt->iface->bss != NULL && rt->iface->bss[0] != NULL) {
        hapd = rt->iface->bss[0];
        hostapd_periodic_iface(rt->iface);
        lkpi_hapd_update_counts(hapd);
    }
    if (!atomic_load(&s_stop_requested))
        (void)eloop_register_timeout(LKPI_HAPD_PERIODIC_SEC, 0, lkpi_hapd_periodic, rt, NULL);
}

static void lkpi_hapd_ready_poll(void *eloop_ctx, void *timeout_ctx)
{
    struct lkpi_hapd_runtime *rt = eloop_ctx;

    (void)timeout_ctx;
    if (atomic_load(&s_stop_requested))
        return;
    if (rt->iface != NULL && rt->iface->state == HAPD_IFACE_ENABLED) {
        atomic_store(&s_ready, 1);
        return;
    }
    (void)eloop_register_timeout(0, 100000, lkpi_hapd_ready_poll, rt, NULL);
}

static void lkpi_hapd_wake_handler(int sock, void *eloop_ctx, void *sock_ctx)
{
    char buf[LKPI_HAPD_WAKE_BUF];

    (void)eloop_ctx;
    (void)sock_ctx;
    while (read(sock, buf, sizeof(buf)) > 0)
        ;
    if (atomic_load(&s_stop_requested)) {
        eloop_terminate();
        return;
    }
    lkpi_hapd_drain_events();
}

static void lkpi_hapd_logger_cb(void *ctx, const u8 *addr, unsigned int module, int level, const char *txt, size_t len)
{
    (void)ctx;
    (void)addr;
    (void)module;
    (void)level;
    if (txt != NULL && len != 0u)
        fprintf(stderr, "hostapd: %.*s\n", (int)len, txt);
}

static const char *lkpi_hapd_msg_ifname(void *ctx)
{
    struct hostapd_data *hapd = ctx;

    if (hapd != NULL && hapd->conf != NULL)
        return hapd->conf->iface;
    return NULL;
}

static int lkpi_hapd_global_init(struct lkpi_hapd_runtime *rt)
{
    size_t i;

    hostapd_logger_register_cb(lkpi_hapd_logger_cb);
    wpa_msg_register_ifname_cb(lkpi_hapd_msg_ifname);

    if (eap_server_register_methods() != 0) {
        wpa_printf(MSG_ERROR, "hostapd: failed to register EAP methods");
        return -1;
    }
    rt->eap_methods_registered = 1;

    if (eloop_init() != 0) {
        wpa_printf(MSG_ERROR, "hostapd: failed to initialize eloop");
        return -1;
    }
    rt->eloop_initialized = 1;
    rt->interfaces.eloop_initialized = 1;

    random_init(NULL);

    for (i = 0; wpa_drivers[i] != NULL; i++)
        rt->drv_count++;
    if (rt->drv_count == 0u) {
        wpa_printf(MSG_ERROR, "hostapd: no drivers enabled");
        return -1;
    }
    rt->drv_priv = os_calloc(rt->drv_count, sizeof(void *));
    if (rt->drv_priv == NULL)
        return -1;
    return 0;
}

static void lkpi_hapd_global_deinit(struct lkpi_hapd_runtime *rt)
{
    size_t i;

    for (i = 0; wpa_drivers[i] != NULL && rt->drv_priv != NULL; i++) {
        if (rt->drv_priv[i] == NULL)
            continue;
        if (wpa_drivers[i]->global_deinit != NULL)
            wpa_drivers[i]->global_deinit(rt->drv_priv[i]);
    }
    os_free(rt->drv_priv);
    rt->drv_priv = NULL;
    rt->drv_count = 0;

    random_deinit();

    if (rt->read_sock_registered) {
        eloop_unregister_read_sock(rt->wake_fd[0]);
        rt->read_sock_registered = 0;
    }
    if (rt->eloop_initialized) {
        eloop_destroy();
        rt->eloop_initialized = 0;
        rt->interfaces.eloop_initialized = 0;
    }
    if (rt->eap_methods_registered) {
        eap_server_unregister_methods();
        rt->eap_methods_registered = 0;
    }
}

static int lkpi_hapd_driver_init(struct hostapd_iface *iface)
{
    struct wpa_init_params params;
    struct hostapd_data *hapd;
    struct hostapd_bss_config *conf;
    u8 *b;
    size_t i;

    if (iface == NULL || iface->bss == NULL || iface->bss[0] == NULL)
        return -1;
    hapd = iface->bss[0];
    conf = hapd->conf;
    if (hapd->driver == NULL || hapd->driver->hapd_init == NULL) {
        wpa_printf(MSG_ERROR, "hostapd: no driver wrapper available");
        return -1;
    }
    b = conf->bssid;
    if (b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0 && b[4] == 0 && b[5] == 0)
        b = NULL;

    os_memset(&params, 0, sizeof(params));
    for (i = 0; wpa_drivers[i] != NULL; i++) {
        if (wpa_drivers[i] != hapd->driver)
            continue;
        if (s_rt.drv_priv[i] == NULL && wpa_drivers[i]->global_init != NULL) {
            s_rt.drv_priv[i] = wpa_drivers[i]->global_init(iface->interfaces);
            if (s_rt.drv_priv[i] == NULL) {
                wpa_printf(MSG_ERROR, "hostapd: failed to initialize driver '%s'", wpa_drivers[i]->name);
                return -1;
            }
        }
        params.global_priv = s_rt.drv_priv[i];
        break;
    }
    params.bssid = b;
    params.ifname = hapd->conf->iface;
    params.driver_params = hapd->iconf->driver_params;
    params.use_pae_group_addr = hapd->conf->use_pae_group_addr;
    params.num_bridge = hapd->iface->num_bss;
    params.bridge = os_calloc(hapd->iface->num_bss, sizeof(char *));
    if (params.bridge == NULL)
        return -1;
    for (i = 0; i < hapd->iface->num_bss; i++) {
        struct hostapd_data *bss = hapd->iface->bss[i];

        if (bss->conf->bridge[0] != '\0')
            params.bridge[i] = bss->conf->bridge;
    }
    params.own_addr = hapd->own_addr;

    hapd->drv_priv = hapd->driver->hapd_init(hapd, &params);
    os_free(params.bridge);
    if (hapd->drv_priv == NULL) {
        wpa_printf(MSG_ERROR, "hostapd: %s driver initialization failed", hapd->driver->name);
        hapd->driver = NULL;
        return -1;
    }

    if (hapd->driver->get_capa != NULL) {
        struct wpa_driver_capa capa;

        os_memset(&capa, 0, sizeof(capa));
        if (hapd->driver->get_capa(hapd->drv_priv, &capa) == 0) {
            iface->drv_flags = capa.flags;
            iface->drv_flags2 = capa.flags2;
            iface->drv_rrm_flags = capa.rrm_flags;
            iface->probe_resp_offloads = capa.probe_resp_offloads;
            iface->extended_capa = capa.extended_capa;
            iface->extended_capa_mask = capa.extended_capa_mask;
            iface->extended_capa_len = capa.extended_capa_len;
            iface->drv_max_acl_mac_addrs = capa.max_acl_mac_addrs;
            hostapd_get_ext_capa(iface);
        }
    }
    return 0;
}

static struct hostapd_config *lkpi_hostap_config_read(const char *fname)
{
    struct hostapd_config *conf;
    struct hostapd_bss_config *bss;
    unsigned int channel;
    int i;

    (void)fname;
    if (!s_cfg.valid || s_cfg.ssid_len == 0u)
        return NULL;
    conf = hostapd_config_defaults();
    if (conf == NULL)
        return NULL;
    for (i = 0; wpa_drivers[i] != NULL; i++) {
        if (os_strcmp(wpa_drivers[i]->name, "lkpi") == 0) {
            conf->driver = wpa_drivers[i];
            break;
        }
    }
    if (conf->driver == NULL) {
        wpa_printf(MSG_ERROR, "hostapd: lkpi driver is not registered");
        hostapd_config_free(conf);
        return NULL;
    }

    conf->last_bss = conf->bss[0];
    bss = conf->last_bss;
    bss->start_disabled = 0;
    bss->ssid.ssid_len = s_cfg.ssid_len;
    os_memcpy(bss->ssid.ssid, s_cfg.ssid, s_cfg.ssid_len);
    bss->ssid.ssid_set = 1;
    bss->ssid.short_ssid = 0;
    os_strlcpy(bss->iface, s_cfg.ifname, sizeof(bss->iface));
    bss->max_num_sta = 8;
    bss->auth_algs = WPA_AUTH_ALG_OPEN;
    bss->eap_server = 1;
    os_memcpy(conf->country, "WW ", 3);

    conf->hw_mode = (enum hostapd_hw_mode)s_cfg.hw_mode;
    conf->hw_mode_set = true;
    channel = s_cfg.channel;
    if (s_cfg.freq_mhz != 0u) {
        int ch = lkpi_hostap_drv_chan_of(s_cfg.freq_mhz);

        if (ch > 0)
            channel = (unsigned int)ch;
    }
    if (channel == 0u) {
        hostapd_config_free(conf);
        return NULL;
    }
    conf->channel = (u8)channel;
    conf->beacon_int = (u16)(s_cfg.beacon_int != 0u ? s_cfg.beacon_int : 100u);
    bss->dtim_period = (int)(s_cfg.dtim != 0u ? s_cfg.dtim : 2u);

    conf->ieee80211n = 1;
    conf->ht_capab = HT_CAP_INFO_SHORT_GI20MHZ;
    conf->secondary_channel = 0;
    conf->ieee80211ac = 0;
    conf->ieee80211h = 0;
    bss->wmm_enabled = 1;
    bss->wmm_uapsd = 0;

    if (s_cfg.has_passphrase) {
        os_free(bss->ssid.wpa_passphrase);
        bss->ssid.wpa_passphrase = os_strdup(s_cfg.passphrase);
        if (bss->ssid.wpa_passphrase == NULL) {
            hostapd_config_free(conf);
            return NULL;
        }
        bss->ssid.wpa_passphrase_set = 1;
        bss->ssid.wpa_psk_set = 0;
        hostapd_config_clear_wpa_psk(&bss->ssid.wpa_psk);
        bss->wpa = WPA_PROTO_RSN;
        bss->wpa_key_mgmt = WPA_KEY_MGMT_PSK;
        bss->wpa_pairwise = WPA_CIPHER_CCMP;
        bss->rsn_pairwise = WPA_CIPHER_CCMP;
        bss->wpa_group = WPA_CIPHER_CCMP;
        bss->ieee802_1x = 0;
    } else {
        bss->wpa = 0;
        bss->ieee802_1x = 0;
        bss->wpa_key_mgmt = 0;
        bss->wpa_pairwise = 0;
        bss->rsn_pairwise = 0;
    }
    hostapd_set_security_params(bss, 1);
    if (hostapd_config_check(conf, 1) < 0) {
        wpa_printf(MSG_ERROR, "hostapd: configuration check failed");
        hostapd_config_free(conf);
        return NULL;
    }
    return conf;
}

static void lkpi_hapd_thread_cleanup(struct lkpi_hapd_runtime *rt)
{
    if (rt->iface != NULL) {
        rt->iface->driver_ap_teardown = !!(rt->iface->drv_flags & WPA_DRIVER_FLAGS_AP_TEARDOWN_SUPPORT);
        hostapd_interface_deinit_free(rt->iface);
        rt->iface = NULL;
    }
    if (rt->interfaces.iface != NULL) {
        os_free(rt->interfaces.iface);
        rt->interfaces.iface = NULL;
    }
    rt->interfaces.count = 0;

    if (rt->eloop_initialized) {
        eloop_cancel_timeout(lkpi_hapd_periodic, rt, NULL);
        eloop_cancel_timeout(lkpi_hapd_ready_poll, rt, NULL);
    }
    lkpi_hapd_global_deinit(rt);

    pthread_mutex_lock(&s_queue_lock);
    atomic_store(&s_running, 0);
    s_hapd = NULL;
    {
        struct lkpi_hapd_event *msg = s_queue_head;
        struct lkpi_hapd_event *next;

        s_queue_head = NULL;
        s_queue_tail = NULL;
        s_queue_count = 0;
        pthread_mutex_unlock(&s_queue_lock);
        while (msg != NULL) {
            next = msg->next;
            lkpi_hapd_free_event(msg);
            msg = next;
        }
    }
    if (rt->wake_fd[0] >= 0)
        close(rt->wake_fd[0]);
    if (rt->wake_fd[1] >= 0)
        close(rt->wake_fd[1]);
    rt->wake_fd[0] = -1;
    rt->wake_fd[1] = -1;
    if (rt->program_initialized) {
        os_program_deinit();
        rt->program_initialized = 0;
    }
}

static void *lkpi_hapd_thread(void *arg)
{
    struct lkpi_hapd_runtime *rt = &s_rt;
    struct hostapd_iface *iface;
    struct hostapd_data *hapd;
    int rc;

    (void)arg;
    if (os_program_init() != 0) {
        atomic_store(&s_start_error, -EIO);
        atomic_store(&s_thread_exited, 1);
        return NULL;
    }
    rt->program_initialized = 1;
    wpa_debug_level = MSG_INFO;

    os_memset(&rt->interfaces, 0, sizeof(rt->interfaces));
    rt->interfaces.config_read_cb = lkpi_hostap_config_read;
    rt->interfaces.for_each_interface = hostapd_for_each_interface;
    rt->interfaces.driver_init = lkpi_hapd_driver_init;
    rt->interfaces.count = 1;
    rt->interfaces.iface = os_calloc(1, sizeof(*rt->interfaces.iface));
    if (rt->interfaces.iface == NULL) {
        atomic_store(&s_start_error, -ENOMEM);
        goto cleanup;
    }

    if (lkpi_hapd_global_init(rt) != 0) {
        atomic_store(&s_start_error, -EIO);
        goto cleanup;
    }

    if (eloop_register_read_sock(rt->wake_fd[0], lkpi_hapd_wake_handler, rt, NULL) != 0) {
        atomic_store(&s_start_error, -EIO);
        goto cleanup;
    }
    rt->read_sock_registered = 1;
    (void)eloop_register_timeout(0, 100000, lkpi_hapd_ready_poll, rt, NULL);
    (void)eloop_register_timeout(LKPI_HAPD_PERIODIC_SEC, 0, lkpi_hapd_periodic, rt, NULL);

    iface = hostapd_init(&rt->interfaces, "hostapd-host-ap.conf");
    if (iface == NULL) {
        atomic_store(&s_start_error, -EIO);
        goto cleanup;
    }
    iface->interfaces = &rt->interfaces;
    rt->iface = iface;
    rt->interfaces.iface[0] = iface;
    hapd = iface->bss != NULL ? iface->bss[0] : NULL;
    if (hapd == NULL) {
        atomic_store(&s_start_error, -EIO);
        goto cleanup;
    }
    pthread_mutex_lock(&s_queue_lock);
    s_hapd = hapd;
    pthread_mutex_unlock(&s_queue_lock);

    rc = hostapd_enable_iface(iface);
    if (rc != 0) {
        wpa_printf(MSG_ERROR, "hostapd: interface enable failed");
        atomic_store(&s_start_error, -EIO);
        goto cleanup;
    }

    eloop_run();

cleanup:
    if (atomic_load(&s_start_error) == 0 && !atomic_load(&s_stop_requested)) {
        /* eloop_run returned without a stop request: the hostapd
		 * interface or a driver callback failed. */
        atomic_store(&s_start_error, -EIO);
    }
    atomic_store(&s_ready, 0);
    lkpi_hapd_thread_cleanup(rt);
    atomic_store(&s_thread_exited, 1);
    return NULL;
}

static int lkpi_hostap_start_thread(void)
{
    int rc;

    rc = pthread_create(&s_rt.thread, NULL, lkpi_hapd_thread, NULL);
    if (rc != 0)
        return -rc;
    s_rt.thread_started = 1;
    return 0;
}

int lkpi_hostap_start(const struct lkpi_hostap_cfg *cfg)
{
    const char *ssid;
    const char *pass;
    size_t slen;
    uint64_t deadline;
    int rc;

    if (cfg == NULL || cfg->ifname == NULL || cfg->ifname[0] == '\0' || cfg->ssid == NULL)
        return -EINVAL;
    if (s_started || atomic_load(&s_running))
        return -EBUSY;
    slen = strlen(cfg->ssid);
    if (slen == 0u || slen > SSID_MAX_LEN)
        return -EINVAL;
    if (strlen(cfg->ifname) > IFNAMSIZ)
        return -EINVAL;
    pass = cfg->passphrase;
    if (pass != NULL) {
        size_t plen = strlen(pass);

        if (plen < 8u || plen > 63u)
            return -EINVAL;
    }

    os_memset(&s_cfg, 0, sizeof(s_cfg));
    os_strlcpy(s_cfg.ifname, cfg->ifname, sizeof(s_cfg.ifname));
    os_memcpy(s_cfg.ssid, cfg->ssid, slen);
    s_cfg.ssid[slen] = '\0';
    s_cfg.ssid_len = slen;
    if (pass != NULL) {
        os_strlcpy(s_cfg.passphrase, pass, sizeof(s_cfg.passphrase));
        s_cfg.has_passphrase = 1;
    }
    s_cfg.channel = cfg->channel;
    s_cfg.beacon_int = cfg->beacon_int != 0u ? cfg->beacon_int : 100u;
    s_cfg.dtim = cfg->dtim != 0u ? cfg->dtim : 2u;
    s_cfg.freq_mhz = cfg->freq_mhz;
    s_cfg.hw_mode = cfg->hw_mode;
    if (s_cfg.freq_mhz != 0u) {
        s_cfg.hw_mode = s_cfg.freq_mhz >= 5000u ? LKPI_HOSTAP_MODE_11A : LKPI_HOSTAP_MODE_11G;
        {
            int ch = lkpi_hostap_drv_chan_of(s_cfg.freq_mhz);

            if (ch > 0)
                s_cfg.channel = (unsigned int)ch;
        }
    } else if (s_cfg.channel == 0u) {
        return -EINVAL;
    }
    if (s_cfg.hw_mode > LKPI_HOSTAP_MODE_11A)
        return -EINVAL;
    s_cfg.valid = 1;

    os_memset(&s_rt, 0, sizeof(s_rt));
    s_rt.wake_fd[0] = -1;
    s_rt.wake_fd[1] = -1;
    atomic_store(&s_ready, 0);
    atomic_store(&s_start_error, 0);
    atomic_store(&s_thread_exited, 0);
    atomic_store(&s_stop_requested, 0);
    atomic_store(&s_sta_count, 0);
    atomic_store(&s_wpa2_count, 0);
    atomic_store(&s_ptk, 0);
    atomic_store(&s_gtk, 0);
    atomic_store(&s_key_fail, 0);
    atomic_store(&s_eapol_tx, 0);
    atomic_store(&s_eapol_rx, 0);
    atomic_store(&s_eapol_drop, 0);

    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, s_rt.wake_fd) != 0)
        return -errno;
    (void)fcntl(s_rt.wake_fd[0], F_SETFL, fcntl(s_rt.wake_fd[0], F_GETFL, 0) | O_NONBLOCK);
    (void)fcntl(s_rt.wake_fd[1], F_SETFL, fcntl(s_rt.wake_fd[1], F_GETFL, 0) | O_NONBLOCK);

    pthread_mutex_lock(&s_queue_lock);
    atomic_store(&s_running, 1);
    s_hapd = NULL;
    pthread_mutex_unlock(&s_queue_lock);

    lkpinetif_set_eapol_sink(lkpi_hapd_eapol_sink, NULL);
    s_started = 1;
    rc = lkpi_hostap_start_thread();
    if (rc != 0) {
        pthread_mutex_lock(&s_queue_lock);
        atomic_store(&s_running, 0);
        pthread_mutex_unlock(&s_queue_lock);
        lkpinetif_set_eapol_sink(NULL, NULL);
        close(s_rt.wake_fd[0]);
        close(s_rt.wake_fd[1]);
        s_rt.wake_fd[0] = s_rt.wake_fd[1] = -1;
        s_started = 0;
        return rc;
    }

    deadline = lkpi_hapd_now_ms() + LKPI_HAPD_START_TIMEOUT_MS;
    while (!atomic_load(&s_ready) && !atomic_load(&s_start_error) && !atomic_load(&s_thread_exited) &&
           lkpi_hapd_now_ms() < deadline)
        lkpi_hapd_sleep_ms(10u);
    if (atomic_load(&s_start_error) != 0 || atomic_load(&s_thread_exited)) {
        int err = atomic_load(&s_start_error);

        lkpi_hostap_stop();
        return err != 0 ? err : -EIO;
    }
    if (!atomic_load(&s_ready)) {
        lkpi_hostap_stop();
        return -ETIMEDOUT;
    }
    return 0;
}

void lkpi_hostap_stop(void)
{
    if (!s_started && !s_rt.thread_started)
        return;
    atomic_store(&s_stop_requested, 1);
    lkpi_hapd_wake();
    if (s_rt.thread_started) {
        (void)pthread_join(s_rt.thread, NULL);
        s_rt.thread_started = 0;
    }
    s_started = 0;
    atomic_store(&s_ready, 0);
    lkpinetif_set_eapol_sink(NULL, NULL);
}

int lkpi_hostap_ready(void)
{
    return atomic_load(&s_ready);
}

int lkpi_hostap_sta_count(void)
{
    return (int)atomic_load(&s_sta_count);
}

int lkpi_hostap_wpa2_sta_count(void)
{
    return (int)atomic_load(&s_wpa2_count);
}

void lkpi_hostap_key_counts(unsigned *ptk, unsigned *gtk, unsigned *fail)
{
    if (ptk != NULL)
        *ptk = atomic_load(&s_ptk);
    if (gtk != NULL)
        *gtk = atomic_load(&s_gtk);
    if (fail != NULL)
        *fail = atomic_load(&s_key_fail);
}

void lkpi_hostap_eapol_counts(unsigned *tx, unsigned *rx, unsigned *drop)
{
    if (tx != NULL)
        *tx = atomic_load(&s_eapol_tx);
    if (rx != NULL)
        *rx = atomic_load(&s_eapol_rx);
    if (drop != NULL)
        *drop = atomic_load(&s_eapol_drop);
}

void lkpi_hostap_key_note(int pairwise, int default_key, int rc)
{
    if (rc != 0) {
        atomic_fetch_add(&s_key_fail, 1);
        return;
    }
    if (pairwise)
        atomic_fetch_add(&s_ptk, 1);
    else if (default_key)
        atomic_fetch_add(&s_gtk, 1);
}

void lkpi_hostap_eapol_tx_note(int rc)
{
    atomic_fetch_add(&s_eapol_tx, 1);
    if (rc != 0)
        atomic_fetch_add(&s_eapol_drop, 1);
}

int lkpi_hostap_mgmt_tx_status(const void *frame, unsigned int len, int ack)
{
    struct lkpi_hapd_event *msg;
    const u8 *fc = frame;

    if (frame == NULL || len < 24u)
        return -EINVAL;
    msg = lkpi_hapd_event_alloc(len, 0, NULL);
    if (msg == NULL)
        return -ENOMEM;
    msg->event = EVENT_TX_STATUS;
    msg->has_data = 1;
    os_memcpy(msg->buf, frame, len);
    msg->data.tx_status.type = (u16)((fc[0] >> 2) & 0x3u);
    msg->data.tx_status.stype = (u16)((fc[0] >> 4) & 0xfu);
    msg->data.tx_status.data = msg->buf;
    msg->data.tx_status.data_len = len;
    msg->data.tx_status.ack = ack ? 1 : 0;
    msg->data.tx_status.link_id = -1;
    return lkpi_hapd_enqueue(msg);
}

int lkpi_hostap_mgmt_rx(const void *frame, unsigned int len, int freq)
{
    struct lkpi_hapd_event *msg;

    if (frame == NULL || len < 24u)
        return -EINVAL;
    msg = lkpi_hapd_event_alloc(len, 0, NULL);
    if (msg == NULL)
        return -ENOMEM;
    msg->event = EVENT_RX_MGMT;
    msg->has_data = 1;
    os_memcpy(msg->buf, frame, len);
    msg->data.rx_mgmt.frame = msg->buf;
    msg->data.rx_mgmt.frame_len = len;
    msg->data.rx_mgmt.freq = freq;
    msg->data.rx_mgmt.ssi_signal = 0;
    msg->data.rx_mgmt.link_id = -1;
    return lkpi_hapd_enqueue(msg);
}

int lkpi_hostap_sta_assoc(const void *mac, const void *ies, unsigned int ies_len)
{
    struct lkpi_hapd_event *msg;

    if (mac == NULL)
        return -EINVAL;
    msg = lkpi_hapd_event_alloc(ies_len, 1, mac);
    if (msg == NULL)
        return -ENOMEM;
    if (ies != NULL && ies_len != 0u)
        os_memcpy(msg->buf, ies, ies_len);
    msg->event = EVENT_ASSOC;
    msg->has_data = 1;
    msg->data.assoc_info.addr = msg->mac;
    msg->data.assoc_info.req_ies = msg->buf;
    msg->data.assoc_info.req_ies_len = ies_len;
    msg->data.assoc_info.reassoc = 0;
    return lkpi_hapd_enqueue(msg);
}

int lkpi_hostap_sta_del(const void *mac)
{
    struct lkpi_hapd_event *msg;

    if (mac == NULL)
        return -EINVAL;
    msg = lkpi_hapd_event_alloc(0, 1, mac);
    if (msg == NULL)
        return -ENOMEM;
    msg->event = EVENT_DISASSOC;
    msg->has_data = 1;
    msg->data.disassoc_info.addr = msg->mac;
    return lkpi_hapd_enqueue(msg);
}

int lkpi_hostap_eapol_rx(const void *src, const void *pdu, unsigned int len)
{
    struct lkpi_hapd_event *msg;

    if (src == NULL || pdu == NULL || len < 4u) {
        atomic_fetch_add(&s_eapol_drop, 1);
        return -EINVAL;
    }
    msg = lkpi_hapd_event_alloc(len, 1, src);
    if (msg == NULL) {
        atomic_fetch_add(&s_eapol_drop, 1);
        return -ENOMEM;
    }
    os_memcpy(msg->buf, pdu, len);
    msg->event = EVENT_EAPOL_RX;
    msg->has_data = 1;
    msg->data.eapol_rx.src = msg->mac;
    msg->data.eapol_rx.data = msg->buf;
    msg->data.eapol_rx.data_len = len;
    msg->data.eapol_rx.encrypted = FRAME_ENCRYPTION_UNKNOWN;
    msg->data.eapol_rx.link_id = -1;
    if (lkpi_hapd_enqueue(msg) != 0) {
        atomic_fetch_add(&s_eapol_drop, 1);
        return -EIO;
    }
    atomic_fetch_add(&s_eapol_rx, 1);
    return 0;
}

static void lkpi_hapd_eapol_sink(const unsigned char src[6], const unsigned char *pdu, size_t len, void *arg)
{
    (void)arg;
    (void)lkpi_hostap_eapol_rx(src, pdu, (unsigned int)len);
}
