/* SPDX-License-Identifier: BSD-3-Clause */
#define _GNU_SOURCE
/*
 * wpa_supplicant-side Unix-socket station link.
 *
 * The control socket carries the driver operations the station port needs
 * (INIT/modes/scan/scan results/connect/connection state/keys); the event
 * socket carries asynchronous host notifications; the EAPOL socket carries
 * 802.1X frames.  All three are AF_UNIX SOCK_SEQPACKET connections to the
 * process that owns the wireless stack, so the standard upstream
 * wpa_supplicant core here never touches cfg80211 or mac80211 memory
 * directly.  The descriptors are driven by the standard eloop; this module
 * keeps no threads of its own.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "sta_link_client.h"
#include "sta_link_proto.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static int s_ctl_fd = -1;
static int s_evt_fd = -1;
static int s_eap_fd = -1;
static volatile int s_alive;
static int s_mac_set;
static unsigned char s_mac[6];

static int link_connect_socket(const char *path)
{
    struct sockaddr_un addr;
    int fd;

    if (path == NULL || path[0] == '\0' || strlen(path) >= sizeof(addr.sun_path) || strlen(path) >= STA_LINK_PATH_MAX) {
        errno = EINVAL;
        return -1;
    }
    fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (fd < 0)
        return -1;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    (void)snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        int saved = errno;

        (void)close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static void link_mark_dead(void)
{
    s_alive = 0;
}

static ssize_t link_recv_blocking(int fd, void *buf, size_t len)
{
    ssize_t n;

    for (;;) {
        n = recv(fd, buf, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        return n;
    }
}

static int rpc_call(uint16_t type, const void *request, size_t request_len, void *response, size_t response_cap,
                    size_t *response_len)
{
    _Alignas(8) unsigned char tx[STA_LINK_MAX_MSG];
    _Alignas(8) unsigned char rx[STA_LINK_MAX_MSG];
    struct sta_link_msg *hdr = (struct sta_link_msg *)tx;
    struct sta_link_msg *resp = (struct sta_link_msg *)rx;
    size_t total = sizeof(*hdr) + request_len;
    ssize_t n;
    int rc;

    if (response_len != NULL)
        *response_len = 0;
    if (total > sizeof(tx))
        return -EMSGSIZE;
    if (request_len != 0 && request == NULL)
        return -EINVAL;

    memset(tx, 0, total);
    hdr->magic = STA_LINK_PROTO_MAGIC;
    hdr->version = STA_LINK_PROTO_VERSION;
    hdr->type = type;
    hdr->status = 0;
    hdr->len = (uint32_t)request_len;
    if (request_len != 0)
        memcpy(tx + sizeof(*hdr), request, request_len);

    if (s_alive == 0 || s_ctl_fd < 0)
        return -ENOTCONN;
    n = send(s_ctl_fd, tx, total, MSG_NOSIGNAL);
    if (n != (ssize_t)total) {
        link_mark_dead();
        return -EIO;
    }
    n = link_recv_blocking(s_ctl_fd, rx, sizeof(rx));
    if (n <= 0) {
        link_mark_dead();
        return -ECONNRESET;
    }
    if (n < (ssize_t)sizeof(*resp) || resp->magic != STA_LINK_PROTO_MAGIC || resp->version != STA_LINK_PROTO_VERSION ||
        resp->type != (uint16_t)(type | STA_LINK_RESPONSE_BIT) || resp->len != (uint32_t)((size_t)n - sizeof(*resp))) {
        link_mark_dead();
        return -EPROTO;
    }
    rc = resp->status;
    if (rc < 0)
        return rc;
    if (resp->len > response_cap)
        return -EMSGSIZE;
    if (resp->len != 0 && response != NULL)
        memcpy(response, rx + sizeof(*resp), resp->len);
    if (response_len != NULL)
        *response_len = resp->len;
    return 0;
}

int lkpi_sta_link_open(const char *control_path, const char *event_path, const char *eapol_path)
{
    if (s_ctl_fd >= 0 || s_evt_fd >= 0 || s_eap_fd >= 0)
        return -EBUSY;
    s_ctl_fd = link_connect_socket(control_path);
    if (s_ctl_fd < 0)
        return -1;
    s_evt_fd = link_connect_socket(event_path);
    if (s_evt_fd < 0) {
        int saved = errno;

        (void)close(s_ctl_fd);
        s_ctl_fd = -1;
        errno = saved;
        return -1;
    }
    s_eap_fd = link_connect_socket(eapol_path);
    if (s_eap_fd < 0) {
        int saved = errno;

        (void)close(s_evt_fd);
        s_evt_fd = -1;
        (void)close(s_ctl_fd);
        s_ctl_fd = -1;
        errno = saved;
        return -1;
    }
    s_mac_set = 0;
    s_alive = 1;
    return 0;
}

void lkpi_sta_link_close(void)
{
    s_alive = 0;
    if (s_ctl_fd >= 0) {
        (void)close(s_ctl_fd);
        s_ctl_fd = -1;
    }
    if (s_evt_fd >= 0) {
        (void)close(s_evt_fd);
        s_evt_fd = -1;
    }
    if (s_eap_fd >= 0) {
        (void)close(s_eap_fd);
        s_eap_fd = -1;
    }
    s_mac_set = 0;
}

int lkpi_sta_link_alive(void)
{
    return s_alive != 0;
}

int lkpi_sta_link_event_fd(void)
{
    return s_evt_fd;
}

int lkpi_sta_link_eapol_fd(void)
{
    return s_eap_fd;
}

int lkpi_sta_link_read_event(struct sta_link_event *event)
{
    struct sta_link_event ev;
    ssize_t n;

    if (event == NULL)
        return -EINVAL;
    memset(&ev, 0, sizeof(ev));
    n = link_recv_blocking(s_evt_fd, &ev, sizeof(ev));
    if (n <= 0) {
        link_mark_dead();
        return n == 0 ? 0 : -errno;
    }
    if (n != (ssize_t)sizeof(ev) || ev.magic != STA_LINK_PROTO_MAGIC || ev.type == 0u) {
        link_mark_dead();
        return -EPROTO;
    }
    *event = ev;
    return 1;
}

int lkpi_sta_link_read_eapol(unsigned char src[6], unsigned char *pdu, size_t pdu_max, size_t *pdu_len)
{
    _Alignas(8) unsigned char buf[sizeof(struct sta_link_eapol_hdr) + STA_LINK_MAX_EAPOL];
    struct sta_link_eapol_hdr *hdr = (struct sta_link_eapol_hdr *)buf;
    ssize_t n;

    if (src == NULL || pdu == NULL || pdu_len == NULL)
        return -EINVAL;
    n = link_recv_blocking(s_eap_fd, buf, sizeof(buf));
    if (n <= 0) {
        link_mark_dead();
        return n == 0 ? 0 : -errno;
    }
    if (n < (ssize_t)sizeof(*hdr) || hdr->magic != STA_LINK_PROTO_MAGIC || hdr->type != STA_LINK_EAPOL_RX ||
        hdr->len > STA_LINK_MAX_EAPOL || (size_t)n != sizeof(*hdr) + (size_t)hdr->len || hdr->len > pdu_max) {
        link_mark_dead();
        return -EPROTO;
    }
    memcpy(src, hdr->src, 6);
    if (hdr->len != 0)
        memcpy(pdu, buf + sizeof(*hdr), hdr->len);
    *pdu_len = hdr->len;
    return 1;
}

int lkpi_sta_link_send_ready(void)
{
    return rpc_call(STA_LINK_REQ_READY, NULL, 0, NULL, 0, NULL);
}

int lkpi_sta_link_eapol_tx(const void *frame, size_t len)
{
    _Alignas(8) unsigned char buf[sizeof(struct sta_link_eapol_hdr) + STA_LINK_MAX_EAPOL];
    struct sta_link_eapol_hdr *hdr = (struct sta_link_eapol_hdr *)buf;
    ssize_t n;

    if (frame == NULL || len == 0 || len > STA_LINK_MAX_EAPOL)
        return -EMSGSIZE;
    if (s_alive == 0 || s_eap_fd < 0)
        return -ENOTCONN;
    memset(buf, 0, sizeof(*hdr));
    hdr->magic = STA_LINK_PROTO_MAGIC;
    hdr->type = STA_LINK_EAPOL_TX;
    hdr->len = (uint32_t)len;
    memcpy(buf + sizeof(*hdr), frame, len);
    n = send(s_eap_fd, buf, sizeof(*hdr) + len, MSG_NOSIGNAL);
    if (n != (ssize_t)(sizeof(*hdr) + len)) {
        link_mark_dead();
        return -EIO;
    }
    return 0;
}

const unsigned char *lkpi_sta_link_mac(void)
{
    return s_mac_set ? s_mac : NULL;
}

/* --- driver seam: operations the supplicant world asks for ------------- */

int lkpi_hostap_drv_open(const char *ifname)
{
    struct sta_link_init_req req;
    struct sta_link_init_resp resp;
    size_t resp_len = 0;
    size_t len;
    int rc;

    if (ifname == NULL)
        return -EINVAL;
    len = strlen(ifname);
    if (len == 0 || len >= sizeof(req.ifname))
        return -EINVAL;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.ifname_len = (uint32_t)len;
    memcpy(req.ifname, ifname, len);
    rc = rpc_call(STA_LINK_REQ_INIT, &req, sizeof(req), &resp, sizeof(resp), &resp_len);
    if (rc < 0)
        return rc;
    if (resp_len != sizeof(resp))
        return -EPROTO;
    memcpy(s_mac, resp.mac, sizeof(s_mac));
    s_mac_set = 1;
    return 0;
}

void lkpi_hostap_drv_close(void)
{
    s_mac_set = 0;
}

const unsigned char *lkpi_hostap_drv_mac(void)
{
    return s_mac_set ? s_mac : NULL;
}

int lkpi_hostap_drv_modes(struct lkpi_hostap_mode *modes, int max_modes)
{
    struct sta_link_modes_resp resp;
    size_t resp_len = 0;
    unsigned int n;
    int rc;

    if (modes == NULL || max_modes < 1)
        return -EINVAL;
    memset(&resp, 0, sizeof(resp));
    rc = rpc_call(STA_LINK_REQ_GET_MODES, NULL, 0, &resp, sizeof(resp), &resp_len);
    if (rc < 0)
        return rc;
    if (resp_len != sizeof(resp) || resp.count > STA_LINK_MAX_MODES)
        return -EPROTO;
    n = resp.count;
    if (n > (unsigned int)max_modes)
        n = (unsigned int)max_modes;
    if (n != 0)
        memcpy(modes, resp.modes, n * sizeof(modes[0]));
    return (int)n;
}

int lkpi_sta_drv_scan(const char *ssid, unsigned int ssid_len, unsigned int freq_mhz)
{
    struct sta_link_scan_req req;
    int rc;

    memset(&req, 0, sizeof(req));
    if (ssid == NULL) {
        req.ssid_len = 0;
    } else {
        if (ssid_len == 0 || ssid_len > STA_LINK_MAX_SSID)
            return -EINVAL;
        req.ssid_len = ssid_len;
        memcpy(req.ssid, ssid, ssid_len);
    }
    req.freq_mhz = freq_mhz;
    rc = rpc_call(STA_LINK_REQ_SCAN, &req, sizeof(req), NULL, 0, NULL);
    return rc < 0 ? rc : 0;
}

int lkpi_sta_drv_scan_results_count(void)
{
    struct sta_link_scan_results_count_resp resp;
    size_t resp_len = 0;
    int rc;

    memset(&resp, 0, sizeof(resp));
    rc = rpc_call(STA_LINK_REQ_SCAN_RESULTS_COUNT, NULL, 0, &resp, sizeof(resp), &resp_len);
    if (rc < 0)
        return rc;
    if (resp_len != sizeof(resp))
        return -EPROTO;
    if (resp.count > 0x7fffffffu)
        return -EPROTO;
    return (int)resp.count;
}

int lkpi_sta_drv_scan_results_get(unsigned int index, struct lkpi_sta_bss *out, unsigned char *ie, unsigned int ie_max,
                                  unsigned int *ie_len)
{
    struct sta_link_scan_results_get_req req;
    struct sta_link_bss_resp resp;
    size_t resp_len = 0;
    int rc;

    if (out == NULL || ie_len == NULL)
        return -EINVAL;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.index = index;
    rc = rpc_call(STA_LINK_REQ_SCAN_RESULTS_GET, &req, sizeof(req), &resp, sizeof(resp), &resp_len);
    if (rc < 0)
        return rc;
    if (resp_len != sizeof(resp) || resp.ie_len > STA_LINK_MAX_IE)
        return -EPROTO;
    if (ie != NULL && ie_max < resp.ie_len)
        return -EMSGSIZE;
    *out = resp.bss;
    if (ie != NULL && resp.ie_len != 0)
        memcpy(ie, resp.ie, resp.ie_len);
    *ie_len = resp.ie_len;
    return 0;
}

int lkpi_sta_drv_connect(const struct lkpi_sta_connect *c)
{
    struct sta_link_connect_req req;
    int rc;

    if (c == NULL || c->ssid == NULL || c->ssid_len == 0 || c->ssid_len > STA_LINK_MAX_SSID ||
        c->ie_len > STA_LINK_MAX_IE)
        return -EINVAL;
    if (c->ie_len != 0 && c->ie == NULL)
        return -EINVAL;
    memset(&req, 0, sizeof(req));
    req.ssid_len = c->ssid_len;
    req.freq_mhz = c->freq_mhz;
    memcpy(req.ssid, c->ssid, c->ssid_len);
    if (c->bssid != NULL) {
        req.has_bssid = 1;
        memcpy(req.bssid, c->bssid, 6);
    }
    req.privacy = c->privacy != 0 ? 1 : 0;
    req.ie_len = c->ie_len;
    if (c->ie_len != 0)
        memcpy(req.ie, c->ie, c->ie_len);
    rc = rpc_call(STA_LINK_REQ_CONNECT, &req, sizeof(req), NULL, 0, NULL);
    return rc < 0 ? rc : 0;
}

int lkpi_sta_drv_connected(unsigned char bssid[6])
{
    struct sta_link_connected_resp resp;
    size_t resp_len = 0;
    int rc;

    memset(&resp, 0, sizeof(resp));
    rc = rpc_call(STA_LINK_REQ_CONNECTED, NULL, 0, &resp, sizeof(resp), &resp_len);
    if (rc < 0)
        return rc;
    if (resp_len != sizeof(resp))
        return -EPROTO;
    if (resp.connected != 0 && bssid != NULL)
        memcpy(bssid, resp.bssid, 6);
    return resp.connected != 0 ? 1 : 0;
}

int lkpi_sta_drv_disconnect(unsigned int reason)
{
    struct sta_link_disconnect_req req;

    memset(&req, 0, sizeof(req));
    req.reason = reason;
    return rpc_call(STA_LINK_REQ_DISCONNECT, &req, sizeof(req), NULL, 0, NULL);
}

int lkpi_sta_drv_mac(unsigned char mac[6])
{
    if (!s_mac_set || mac == NULL)
        return -ENODEV;
    memcpy(mac, s_mac, 6);
    return 0;
}

int lkpi_hostap_drv_set_key(const struct lkpi_hostap_key *key)
{
    struct sta_link_key_req req;
    int rc;

    if (key == NULL || key->key == NULL || key->key_len == 0 || key->key_len > STA_LINK_MAX_KEY ||
        key->seq_len > STA_LINK_MAX_SEQ)
        return -EINVAL;
    if (key->seq_len != 0 && key->seq == NULL)
        return -EINVAL;
    memset(&req, 0, sizeof(req));
    req.key_idx = key->key_idx;
    req.cipher = key->cipher;
    req.key_len = (uint32_t)key->key_len;
    req.seq_len = (uint32_t)key->seq_len;
    req.pairwise = key->pairwise;
    req.default_key = key->default_key;
    if (key->addr != NULL) {
        req.has_addr = 1;
        memcpy(req.addr, key->addr, 6);
    }
    memcpy(req.key, key->key, key->key_len);
    if (key->seq_len != 0) {
        req.has_seq = 1;
        memcpy(req.seq, key->seq, key->seq_len);
    }
    rc = rpc_call(STA_LINK_REQ_SET_KEY, &req, sizeof(req), NULL, 0, NULL);
    return rc < 0 ? rc : 0;
}

int lkpi_hostap_drv_del_key(const unsigned char *addr, int key_idx)
{
    struct sta_link_del_key_req req;

    memset(&req, 0, sizeof(req));
    req.key_idx = key_idx;
    if (addr != NULL) {
        req.has_addr = 1;
        memcpy(req.addr, addr, 6);
    }
    return rpc_call(STA_LINK_REQ_DEL_KEY, &req, sizeof(req), NULL, 0, NULL);
}
