/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Test server for the Unix-socket station link.  It links the real
 * host/sta_link_server.c and replaces the cfg80211/mac80211 seam with canned
 * answers so the protocol, its threads and the TAP-independent part of the
 * host link can be exercised without a radio or a wpa_supplicant build.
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
#include "test_link.h"

static int g_open_called;
static int g_scan_called;
static int g_bss_called;
static int g_connect_called;
static int g_key_called;
static int g_del_key_called;
static int g_disconnect_called;
static int g_tx_ok;
static int g_connected;

static void (*g_sink)(const uint8_t src[6], const uint8_t *pdu, size_t len, void *arg);
static void *g_sink_arg;

static int test_ssid_eq(const char *ssid, unsigned int ssid_len)
{
    return ssid != NULL && ssid_len == TEST_SSID_LEN && memcmp(ssid, TEST_SSID, TEST_SSID_LEN) == 0;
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

int lkpi_hostap_drv_open(const char *ifname)
{
    if (ifname == NULL || (strcmp(ifname, "wl0") != 0 && strcmp(ifname, "wlan0") != 0))
        return -ENODEV;
    g_open_called = 1;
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
    modes[0].num_rates = 1;
    modes[0].rates[0] = 10;
    return 1;
}

int lkpi_sta_drv_scan(const char *ssid, unsigned int ssid_len, unsigned int freq_mhz)
{
    if (!test_ssid_eq(ssid, ssid_len) || freq_mhz != TEST_FREQ)
        return -EINVAL;
    g_scan_called = 1;
    post_event(STA_LINK_EVT_SCAN_DONE, 0, 0, 0, NULL);
    return 0;
}

int lkpi_sta_drv_scan_results_count(void)
{
    return 1;
}

int lkpi_sta_drv_scan_results_get(unsigned int index, struct lkpi_sta_bss *out, unsigned char *ie, unsigned int ie_max,
                                  unsigned int *ie_len)
{
    if (index != 0u || out == NULL || ie_len == NULL)
        return -ENOENT;
    if (ie_max < sizeof(test_ie))
        return -EMSGSIZE;
    memset(out, 0, sizeof(*out));
    memcpy(out->bssid, test_bssid, 6);
    out->freq = (int)TEST_FREQ;
    out->signal = -42;
    out->beacon_int = 100;
    out->capability = 0x0411;
    if (ie != NULL)
        memcpy(ie, test_ie, sizeof(test_ie));
    *ie_len = (unsigned int)sizeof(test_ie);
    g_bss_called = 1;
    return 0;
}

int lkpi_sta_drv_connect(const struct lkpi_sta_connect *c)
{
    if (c == NULL || !test_ssid_eq(c->ssid, c->ssid_len) || c->bssid == NULL || memcmp(c->bssid, test_bssid, 6) != 0 ||
        c->freq_mhz != TEST_FREQ || c->privacy != 1 || c->ie_len != sizeof(test_ie) || c->ie == NULL ||
        memcmp(c->ie, test_ie, sizeof(test_ie)) != 0)
        return -EINVAL;
    g_connect_called = 1;
    g_connected = 1;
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
    if (reason != 3u)
        return -EINVAL;
    g_disconnect_called = 1;
    g_connected = 0;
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
    if (key == NULL || key->cipher != TEST_KEY_CIPHER || key->key_idx != 0 || key->key_len != sizeof(test_key) ||
        key->pairwise != 1 || key->default_key != 0 || key->addr == NULL || memcmp(key->addr, test_bssid, 6) != 0 ||
        memcmp(key->key, test_key, sizeof(test_key)) != 0 || key->seq == NULL || key->seq_len != sizeof(test_seq) ||
        memcmp(key->seq, test_seq, sizeof(test_seq)) != 0)
        return -EINVAL;
    g_key_called = 1;
    return 0;
}

int lkpi_hostap_drv_del_key(const unsigned char *addr, int key_idx)
{
    if (addr == NULL || memcmp(addr, test_bssid, 6) != 0 || key_idx != 0)
        return -EINVAL;
    g_del_key_called = 1;
    return 0;
}

void lkpinetif_set_eapol_sink(void (*fn)(const uint8_t src[6], const uint8_t *pdu, size_t len, void *arg), void *arg)
{
    g_sink = fn;
    g_sink_arg = arg;
}

int lkpinetif_tx_frame(const uint8_t *frame, size_t len)
{
    if (frame == NULL || len != sizeof(test_tx_frame) || memcmp(frame, test_tx_frame, sizeof(test_tx_frame)) != 0)
        return -EINVAL;
    g_tx_ok = 1;
    return 0;
}

static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void sleep_ms(unsigned int ms)
{
    struct timespec ts;

    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}

static int wait_accept(struct sta_link_server *srv, unsigned int timeout_ms)
{
    uint64_t deadline = now_ms() + timeout_ms;

    for (;;) {
        int rc = sta_link_server_accept(srv, 100);

        if (rc < 0)
            return -1;
        if (rc > 0)
            return 1;
        if (now_ms() >= deadline)
            return 0;
    }
}

static int wait_gone(struct sta_link_server *srv, unsigned int timeout_ms)
{
    uint64_t deadline = now_ms() + timeout_ms;

    while (!sta_link_server_client_gone(srv)) {
        if (now_ms() >= deadline)
            return 0;
        sleep_ms(50u);
    }
    return 1;
}

int main(int argc, char **argv)
{
    struct sta_link_server *srv;
    char err[256];
    int ready;
    int rc;
    int ok;

    if (argc != 4) {
        fprintf(stderr, "fake_server: usage: %s CONTROL EVENT EAPOL\n", argv[0]);
        return 2;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    srv = sta_link_server_start(argv[1], argv[2], argv[3], err, sizeof(err));
    if (srv == NULL) {
        fprintf(stderr, "fake_server: %s\n", err);
        return 2;
    }

    /* Session 1: the full request, key and EAPOL sequence. */
    rc = wait_accept(srv, 10000u);
    if (rc != 1) {
        fprintf(stderr, "fake_server: first accept failed rc=%d\n", rc);
        sta_link_server_stop(srv);
        return 2;
    }
    /* Give the supplicant side time to place its receive callback. */
    sleep_ms(100u);
    if (g_sink == NULL || g_sink_arg == NULL) {
        fprintf(stderr, "fake_server: no EAPOL sink installed\n");
        sta_link_server_stop(srv);
        return 2;
    }
    g_sink(test_rx_src, test_rx_pdu, sizeof(test_rx_pdu), g_sink_arg);
    if (!wait_gone(srv, 20000u)) {
        fprintf(stderr, "fake_server: first client did not disconnect\n");
        sta_link_server_stop(srv);
        return 2;
    }
    ready = sta_link_server_link_ready(srv);
    sta_link_server_client_close(srv);

    ok = g_open_called && g_scan_called && g_bss_called && g_connect_called && g_key_called && g_del_key_called &&
         g_disconnect_called && g_tx_ok && ready;
    if (!ok) {
        fprintf(stderr,
                "fake_server: missing step open=%d scan=%d bss=%d "
                "connect=%d key=%d del_key=%d disconnect=%d tx=%d "
                "ready=%d\n",
                g_open_called, g_scan_called, g_bss_called, g_connect_called, g_key_called, g_del_key_called,
                g_disconnect_called, g_tx_ok, ready);
        sta_link_server_stop(srv);
        return 1;
    }

    if (sta_link_server_link_ready(srv)) {
        fprintf(stderr, "fake_server: READY survived the first client\n");
        sta_link_server_stop(srv);
        return 2;
    }

    /* Session 2: a fresh client must be accepted after the first closed. */
    rc = wait_accept(srv, 10000u);
    if (rc != 1) {
        fprintf(stderr, "fake_server: second accept failed rc=%d\n", rc);
        sta_link_server_stop(srv);
        return 2;
    }
    if (!wait_gone(srv, 10000u)) {
        fprintf(stderr, "fake_server: second client did not disconnect\n");
        sta_link_server_stop(srv);
        return 2;
    }
    ready = sta_link_server_link_ready(srv);
    sta_link_server_client_close(srv);
    sta_link_server_stop(srv);
    if (!ready) {
        fprintf(stderr, "fake_server: second client never reported READY\n");
        return 1;
    }
    return 0;
}
