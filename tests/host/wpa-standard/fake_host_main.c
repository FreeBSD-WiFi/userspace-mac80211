/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Fake wifi-host for the standard wpa_supplicant/wpa_cli integration test.
 *
 * Links the real host/sta_link_server.c but replaces the cfg80211 seam.  The
 * seam emits the same asynchronous events a real host would (scan done,
 * association, deauthentication) and exposes one open network.  The test
 * parent asks for a remote deauthentication with SIGUSR1 and for the fake
 * host to resume accepting associations with SIGUSR2.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "sta_link_server.h"
#include "sta_link_proto.h"
#include "lkpinetif_seam.h"
#include "test_wpa.h"

static volatile sig_atomic_t g_remote_disconnect;
static volatile sig_atomic_t g_resume;
static volatile sig_atomic_t g_paused;
static volatile sig_atomic_t g_connected;

static const unsigned char scan_ies[] = { 0x00, 0x0d, 's', 't',  'a',  '-',  'l',  'i',  'n',  'k',  '-',  't',
                                          'e',  's',  't', 0x01, 0x04, 0x82, 0x84, 0x8b, 0x96, 0x03, 0x01, 0x05 };

static void sleep_ms(unsigned int ms)
{
    struct timespec ts;

    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}

static void post_event(uint16_t type, int32_t status, uint32_t reason, int locally, const unsigned char *bssid)
{
    struct sta_link_event ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.status = status;
    ev.reason = reason;
    ev.locally_generated = locally != 0 ? 1 : 0;
    if (bssid != NULL)
        memcpy(ev.bssid, bssid, 6);
    sta_link_server_post_event(&ev);
}

static void sigusr1(int sig)
{
    (void)sig;
    g_remote_disconnect = 1;
}

static void sigusr2(int sig)
{
    (void)sig;
    g_resume = 1;
}

int lkpi_hostap_drv_open(const char *ifname)
{
    if (ifname == NULL || ifname[0] == '\0')
        return -EINVAL;
    fprintf(stderr, "fake-host: bind wpa_supplicant ifname=%s\n", ifname);
    return 0;
}

void lkpi_hostap_drv_close(void)
{
}

const unsigned char *lkpi_hostap_drv_mac(void)
{
    return test_mac;
}

int lkpi_hostap_drv_modes(struct lkpi_hostap_mode *modes, int max_modes)
{
    if (modes == NULL || max_modes < 1)
        return -EINVAL;
    memset(&modes[0], 0, sizeof(modes[0]));
    modes[0].mode = LKPI_HOSTAP_MODE_11G;
    modes[0].num_channels = 1;
    modes[0].channels[0].chan = 5;
    modes[0].channels[0].freq = (int)TEST_FREQ;
    modes[0].channels[0].allowed_bw = LKPI_HOSTAP_CHAN_WIDTH_20;
    modes[0].num_rates = 4;
    modes[0].rates[0] = 10;
    modes[0].rates[1] = 20;
    modes[0].rates[2] = 55;
    modes[0].rates[3] = 110;
    return 1;
}

int lkpi_sta_drv_scan(const char *ssid, unsigned int ssid_len, unsigned int freq_mhz)
{
    (void)ssid;
    (void)ssid_len;
    (void)freq_mhz;
    fprintf(stderr, "fake-host: scan request\n");
    post_event(STA_LINK_EVT_SCAN_DONE, 0, 0, 0, NULL);
    return 0;
}

int lkpi_sta_drv_scan_results_count(void)
{
    return g_paused ? 0 : 1;
}

static int fill_bss(struct lkpi_sta_bss *out, unsigned char *ie, unsigned int ie_max, unsigned int *ie_len)
{
    if (out == NULL || ie_len == NULL)
        return -EINVAL;
    if (ie_max < sizeof(scan_ies))
        return -EMSGSIZE;
    memset(out, 0, sizeof(*out));
    memcpy(out->bssid, test_bssid, 6);
    out->freq = (int)TEST_FREQ;
    out->signal = -42;
    out->beacon_int = 100;
    out->capability = 0x0401; /* ESS, no privacy */
    if (ie != NULL)
        memcpy(ie, scan_ies, sizeof(scan_ies));
    *ie_len = (unsigned int)sizeof(scan_ies);
    return 0;
}

int lkpi_sta_drv_scan_results_get(unsigned int index, struct lkpi_sta_bss *out, unsigned char *ie, unsigned int ie_max,
                                  unsigned int *ie_len)
{
    if (g_paused || index != 0u)
        return -ENOENT;
    return fill_bss(out, ie, ie_max, ie_len);
}

int lkpi_sta_drv_connect(const struct lkpi_sta_connect *c)
{
    if (g_paused)
        return -EBUSY;
    if (c == NULL || c->ssid == NULL || c->ssid_len != TEST_SSID_LEN ||
        memcmp(c->ssid, TEST_SSID, TEST_SSID_LEN) != 0 || c->privacy != 0) {
        fprintf(stderr,
                "fake-host: reject connect ssid_len=%u privacy=%d "
                "ie_len=%u bssid=%d\n",
                c != NULL ? c->ssid_len : 0u, c != NULL ? c->privacy : -1, c != NULL ? c->ie_len : 0u,
                c != NULL && c->bssid != NULL);
        return -EINVAL;
    }
    g_connected = 1;
    fprintf(stderr, "fake-host: open-network association\n");
    post_event(STA_LINK_EVT_ASSOC, 0, 0, 0, test_bssid);
    return 0;
}

int lkpi_sta_drv_connected(unsigned char bssid[6])
{
    if (!g_connected)
        return 0;
    if (bssid != NULL)
        memcpy(bssid, test_bssid, 6);
    return 1;
}

int lkpi_sta_drv_disconnect(unsigned int reason)
{
    g_connected = 0;
    fprintf(stderr, "fake-host: local deauthentication reason=%u\n", reason);
    post_event(STA_LINK_EVT_DISCONNECT, 0, reason, 1, test_bssid);
    return 0;
}

int lkpi_sta_drv_mac(unsigned char mac[6])
{
    if (mac == NULL)
        return -EINVAL;
    memcpy(mac, test_mac, 6);
    return 0;
}

int lkpi_hostap_drv_set_key(const struct lkpi_hostap_key *key)
{
    (void)key;
    return 0;
}

int lkpi_hostap_drv_del_key(const unsigned char *addr, int key_idx)
{
    (void)addr;
    (void)key_idx;
    return 0;
}

void lkpinetif_set_eapol_sink(void (*fn)(const uint8_t src[6], const uint8_t *pdu, size_t len, void *arg), void *arg)
{
    (void)fn;
    (void)arg;
}

int lkpinetif_tx_frame(const uint8_t *frame, size_t len)
{
    (void)frame;
    (void)len;
    return 0;
}

int main(int argc, char **argv)
{
    struct sta_link_server *srv;
    struct sigaction sa;
    char err[256] = "";
    int rc;

    if (argc != 4) {
        fprintf(stderr, "fake-host: usage: %s CONTROL EVENT EAPOL\n", argv[0]);
        return 2;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigusr1;
    (void)sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, NULL) != 0) {
        fprintf(stderr, "fake-host: sigaction SIGUSR1: %s\n", strerror(errno));
        return 2;
    }
    sa.sa_handler = sigusr2;
    if (sigaction(SIGUSR2, &sa, NULL) != 0) {
        fprintf(stderr, "fake-host: sigaction SIGUSR2: %s\n", strerror(errno));
        return 2;
    }
    srv = sta_link_server_start(argv[1], argv[2], argv[3], err, sizeof(err));
    if (srv == NULL) {
        fprintf(stderr, "fake-host: %s\n", err);
        return 2;
    }
    for (;;) {
        rc = sta_link_server_accept(srv, 100);
        if (rc < 0) {
            fprintf(stderr, "fake-host: accept failed\n");
            sta_link_server_stop(srv);
            return 2;
        }
        if (rc > 0)
            break;
    }
    fprintf(stderr, "fake-host: wpa_supplicant connected\n");
    while (!sta_link_server_client_gone(srv)) {
        if (g_remote_disconnect) {
            g_remote_disconnect = 0;
            g_paused = 1;
            g_connected = 0;
            fprintf(stderr, "fake-host: injecting remote deauthentication\n");
            post_event(STA_LINK_EVT_DISCONNECT, 0, 3, 0, test_bssid);
        }
        if (g_resume) {
            g_resume = 0;
            g_paused = 0;
            fprintf(stderr, "fake-host: scan/association resumed\n");
        }
        sleep_ms(20u);
    }
    fprintf(stderr, "fake-host: wpa_supplicant disconnected\n");
    sta_link_server_stop(srv);
    return 0;
}
