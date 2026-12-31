/* SPDX-License-Identifier: BSD-3-Clause */
#define _GNU_SOURCE
/*
 * wifi-host side of the Unix-socket station link.
 *
 * The control socket is a synchronous request/response service over
 * SOCK_SEQPACKET; it calls the same plain-C cfg80211/mac80211 seam the old
 * in-process supplicant called.  The event socket is a one-way host ->
 * supplicant channel for asynchronous driver events (scan done, association
 * completion/rejection, deauthentication).  The EAPOL socket is a full-duplex
 * frame channel: TX frames from the supplicant are handed to
 * lkpinetif_tx_frame() and RX PDUs from the mac80211 receive path are queued
 * by the sink and written to the supplicant without blocking that path.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "sta_link_server.h"
#include "sta_link_proto.h"
#include "lkpinetif_seam.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define STA_LINK_RX_QUEUE_MAX    32u
#define STA_LINK_EVENT_QUEUE_MAX 32u

struct sta_link_item {
    struct sta_link_item *next;
    uint32_t len;
    uint8_t src[6];
    uint8_t data[];
};

struct sta_link_server {
    int ctl_listen;
    int eap_listen;
    int evt_listen;
    char ctl_path[STA_LINK_PATH_MAX];
    char eap_path[STA_LINK_PATH_MAX];
    char evt_path[STA_LINK_PATH_MAX];

    int ctl_fd;
    int eap_fd;
    int evt_fd;
    pthread_t ctl_thread;
    pthread_t eap_rx_thread;
    pthread_t eap_tx_thread;
    pthread_t evt_tx_thread;
    int ctl_started;
    int eap_rx_started;
    int eap_tx_started;
    int evt_tx_started;

    pthread_mutex_t lock;
    pthread_cond_t rx_cond;
    pthread_cond_t evt_cond;

    int client_active;
    int ready;
    int gone;
    int closing;

    struct sta_link_item *rx_head;
    struct sta_link_item *rx_tail;
    unsigned int rx_count;
    unsigned long rx_drops;
    unsigned long tx_errors;

    struct sta_link_event evt[STA_LINK_EVENT_QUEUE_MAX];
    unsigned int evt_head;
    unsigned int evt_tail;
    unsigned int evt_count;
    unsigned long evt_drops;
};

static pthread_mutex_t g_event_lock = PTHREAD_MUTEX_INITIALIZER;
static struct sta_link_server *g_event_server;

static void link_mark_gone(struct sta_link_server *s);

static void link_set_error(char *err, size_t errlen, const char *what, const char *detail)
{
    if (err != NULL && errlen != 0u)
        (void)snprintf(err, errlen, "%s: %s", what, detail);
}

static int link_send_msg(int fd, const void *buf, size_t len)
{
    ssize_t n;

    for (;;) {
        n = send(fd, buf, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        break;
    }
    return n == (ssize_t)len ? 0 : -1;
}

static ssize_t link_recv_msg(int fd, void *buf, size_t len)
{
    ssize_t n;

    for (;;) {
        n = recv(fd, buf, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        return n;
    }
}

static int link_probe_socket(const char *path)
{
    struct sockaddr_un addr;
    int fd;
    int rc;

    fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (fd < 0)
        return -1;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    (void)snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc != 0) {
        int saved = errno;

        (void)close(fd);
        errno = saved;
        return -1;
    }
    (void)close(fd);
    return 0;
}

static int link_listener_open(const char *path, char *err, size_t errlen)
{
    struct sockaddr_un addr;
    struct stat st;
    int fd;
    int rc;

    if (path == NULL || path[0] == '\0' || strlen(path) >= sizeof(addr.sun_path) || strlen(path) >= STA_LINK_PATH_MAX) {
        link_set_error(err, errlen, "station link socket path", "invalid or too long");
        return -1;
    }
    if (lstat(path, &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) {
            link_set_error(err, errlen, "station link socket", "path exists and is not a socket");
            return -1;
        }
        rc = link_probe_socket(path);
        if (rc == 0) {
            link_set_error(err, errlen, "station link socket", "another listener is already active");
            return -1;
        }
        if (errno != ECONNREFUSED && errno != ENOENT) {
            link_set_error(err, errlen, "station link socket", strerror(errno));
            return -1;
        }
        if (unlink(path) != 0) {
            link_set_error(err, errlen, "unlink stale socket", strerror(errno));
            return -1;
        }
    } else if (errno != ENOENT) {
        link_set_error(err, errlen, "station link socket", strerror(errno));
        return -1;
    }

    fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (fd < 0) {
        link_set_error(err, errlen, "station link socket", strerror(errno));
        return -1;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    (void)snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        link_set_error(err, errlen, "bind station link socket", strerror(errno));
        (void)close(fd);
        return -1;
    }
    if (chmod(path, 0600) != 0) {
        link_set_error(err, errlen, "chmod station link socket", strerror(errno));
        (void)close(fd);
        (void)unlink(path);
        return -1;
    }
    if (listen(fd, 1) != 0) {
        link_set_error(err, errlen, "listen station link socket", strerror(errno));
        (void)close(fd);
        (void)unlink(path);
        return -1;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    rc = fcntl(fd, F_GETFL, 0);
    if (rc >= 0)
        (void)fcntl(fd, F_SETFL, rc | O_NONBLOCK);
    return fd;
}

static int link_accept_fd(int listen_fd, char *err, size_t errlen)
{
    int fd;
    int flags;

    for (;;) {
        fd = accept(listen_fd, NULL, NULL);
        if (fd < 0 && errno == EINTR)
            continue;
        break;
    }
    if (fd < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return -EAGAIN;
        link_set_error(err, errlen, "accept station link client", strerror(errno));
        return -1;
    }
    flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        (void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    flags = fcntl(fd, F_GETFD, 0);
    if (flags >= 0)
        (void)fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    return fd;
}

static void link_mark_gone(struct sta_link_server *s)
{
    pthread_mutex_lock(&s->lock);
    s->gone = 1;
    pthread_cond_broadcast(&s->rx_cond);
    pthread_cond_broadcast(&s->evt_cond);
    pthread_mutex_unlock(&s->lock);
}

static void link_eapol_sink(const uint8_t src[6], const uint8_t *pdu, size_t len, void *arg)
{
    struct sta_link_server *s = arg;
    struct sta_link_item *item;

    if (s == NULL)
        return;
    if (pdu == NULL || len == 0u || len > STA_LINK_MAX_EAPOL) {
        pthread_mutex_lock(&s->lock);
        s->rx_drops++;
        pthread_mutex_unlock(&s->lock);
        return;
    }
    item = malloc(sizeof(*item) + len);
    if (item == NULL) {
        pthread_mutex_lock(&s->lock);
        s->rx_drops++;
        pthread_mutex_unlock(&s->lock);
        return;
    }
    memset(item, 0, sizeof(*item));
    item->len = (uint32_t)len;
    memcpy(item->src, src, 6);
    memcpy(item->data, pdu, len);

    pthread_mutex_lock(&s->lock);
    if (!s->client_active || s->gone || s->closing || s->rx_count >= STA_LINK_RX_QUEUE_MAX) {
        s->rx_drops++;
        pthread_mutex_unlock(&s->lock);
        free(item);
        return;
    }
    if (s->rx_tail != NULL)
        s->rx_tail->next = item;
    else
        s->rx_head = item;
    s->rx_tail = item;
    s->rx_count++;
    pthread_cond_signal(&s->rx_cond);
    pthread_mutex_unlock(&s->lock);
}

/*
 * Called from the cfg80211 callback wrappers in sta_link_events.c.  It can be
 * reached from stack worker threads, so it copies the event into the queue
 * under the server lock and never blocks on socket I/O.
 */
void sta_link_server_post_event(const struct sta_link_event *in)
{
    struct sta_link_server *s;
    struct sta_link_event ev;

    if (in == NULL)
        return;
    pthread_mutex_lock(&g_event_lock);
    s = g_event_server;
    if (s != NULL) {
        ev = *in;
        ev.magic = STA_LINK_PROTO_MAGIC;
        ev.reserved = 0;
        pthread_mutex_lock(&s->lock);
        if (s->client_active && !s->gone && !s->closing && s->evt_count < STA_LINK_EVENT_QUEUE_MAX) {
            s->evt[s->evt_tail] = ev;
            s->evt_tail = (s->evt_tail + 1u) % STA_LINK_EVENT_QUEUE_MAX;
            s->evt_count++;
            pthread_cond_signal(&s->evt_cond);
        } else {
            s->evt_drops++;
        }
        pthread_mutex_unlock(&s->lock);
    }
    pthread_mutex_unlock(&g_event_lock);
}

static int control_dispatch(struct sta_link_server *s, uint16_t type, const unsigned char *payload, size_t len,
                            unsigned char *response, size_t *response_len)
{
    int rc;

    *response_len = 0;
    switch (type) {
        case STA_LINK_REQ_INIT: {
            const struct sta_link_init_req *req = (const struct sta_link_init_req *)payload;
            struct sta_link_init_resp *resp = (struct sta_link_init_resp *)response;
            const unsigned char *mac;

            if (len != sizeof(*req) || req->ifname_len == 0u || req->ifname_len >= sizeof(req->ifname))
                return -EINVAL;
            /*
		 * The host has exactly one wireless device and it is always the
		 * internal wlan0.  The standard wpa_supplicant interface name is
		 * an external label (it names the ctrl_iface socket); do not
		 * resolve it as a net_device.  In particular the TAP may later
		 * have that label, and a station driver must never bind to it.
		 */
            rc = lkpi_hostap_drv_open("wlan0");
            if (rc != 0)
                return rc;
            mac = lkpi_hostap_drv_mac();
            if (mac == NULL)
                return -ENODEV;
            memcpy(resp->mac, mac, 6);
            *response_len = sizeof(*resp);
            return 0;
        }
        case STA_LINK_REQ_GET_MODES: {
            struct sta_link_modes_resp *resp = (struct sta_link_modes_resp *)response;

            if (len != 0)
                return -EINVAL;
            rc = lkpi_hostap_drv_modes(resp->modes, (int)STA_LINK_MAX_MODES);
            if (rc < 0)
                return rc;
            if ((unsigned int)rc > STA_LINK_MAX_MODES)
                return -EIO;
            resp->count = (uint32_t)rc;
            *response_len = sizeof(*resp);
            return 0;
        }
        case STA_LINK_REQ_SCAN: {
            const struct sta_link_scan_req *req = (const struct sta_link_scan_req *)payload;
            char ssid[STA_LINK_MAX_SSID + 1];

            if (len != sizeof(*req) || req->ssid_len > STA_LINK_MAX_SSID)
                return -EINVAL;
            memset(ssid, 0, sizeof(ssid));
            if (req->ssid_len != 0u)
                memcpy(ssid, req->ssid, req->ssid_len);
            rc = lkpi_sta_drv_scan(req->ssid_len != 0u ? ssid : NULL, req->ssid_len, req->freq_mhz);
            return rc;
        }
        case STA_LINK_REQ_SCAN_RESULTS_COUNT: {
            struct sta_link_scan_results_count_resp *resp = (struct sta_link_scan_results_count_resp *)response;

            if (len != 0)
                return -EINVAL;
            rc = lkpi_sta_drv_scan_results_count();
            if (rc < 0)
                return rc;
            resp->count = (uint32_t)rc;
            *response_len = sizeof(*resp);
            return 0;
        }
        case STA_LINK_REQ_SCAN_RESULTS_GET: {
            const struct sta_link_scan_results_get_req *req = (const struct sta_link_scan_results_get_req *)payload;
            struct sta_link_bss_resp *resp = (struct sta_link_bss_resp *)response;
            unsigned int ie_len = 0;

            if (len != sizeof(*req))
                return -EINVAL;
            rc = lkpi_sta_drv_scan_results_get(req->index, &resp->bss, resp->ie, sizeof(resp->ie), &ie_len);
            if (rc < 0)
                return rc;
            resp->ie_len = ie_len;
            *response_len = sizeof(*resp);
            return 0;
        }
        case STA_LINK_REQ_CONNECT: {
            const struct sta_link_connect_req *req = (const struct sta_link_connect_req *)payload;
            struct lkpi_sta_connect c;
            char ssid[STA_LINK_MAX_SSID + 1];

            if (len != sizeof(*req) || req->ssid_len == 0u || req->ssid_len > STA_LINK_MAX_SSID ||
                req->ie_len > STA_LINK_MAX_IE)
                return -EINVAL;
            memset(ssid, 0, sizeof(ssid));
            memcpy(ssid, req->ssid, req->ssid_len);
            memset(&c, 0, sizeof(c));
            c.ssid = ssid;
            c.ssid_len = req->ssid_len;
            c.bssid = req->has_bssid != 0u ? req->bssid : NULL;
            c.freq_mhz = req->freq_mhz;
            c.ie = req->ie_len != 0u ? req->ie : NULL;
            c.ie_len = req->ie_len;
            c.privacy = req->privacy != 0u ? 1 : 0;
            return lkpi_sta_drv_connect(&c);
        }
        case STA_LINK_REQ_CONNECTED: {
            struct sta_link_connected_resp *resp = (struct sta_link_connected_resp *)response;
            unsigned char bssid[6];

            if (len != 0)
                return -EINVAL;
            memset(bssid, 0, sizeof(bssid));
            rc = lkpi_sta_drv_connected(bssid);
            if (rc < 0)
                return rc;
            resp->connected = rc;
            if (rc != 0)
                memcpy(resp->bssid, bssid, 6);
            *response_len = sizeof(*resp);
            return 0;
        }
        case STA_LINK_REQ_DISCONNECT: {
            const struct sta_link_disconnect_req *req = (const struct sta_link_disconnect_req *)payload;

            if (len != sizeof(*req))
                return -EINVAL;
            return lkpi_sta_drv_disconnect(req->reason);
        }
        case STA_LINK_REQ_SET_KEY: {
            const struct sta_link_key_req *req = (const struct sta_link_key_req *)payload;
            struct lkpi_hostap_key key;

            if (len != sizeof(*req) || req->key_len == 0u || req->key_len > STA_LINK_MAX_KEY ||
                req->seq_len > STA_LINK_MAX_SEQ)
                return -EINVAL;
            if (req->has_seq == 0u && req->seq_len != 0u)
                return -EINVAL;
            memset(&key, 0, sizeof(key));
            key.addr = req->has_addr != 0u ? req->addr : NULL;
            key.key_idx = req->key_idx;
            key.cipher = req->cipher;
            key.key = req->key;
            key.key_len = req->key_len;
            key.seq = req->has_seq != 0u ? req->seq : NULL;
            key.seq_len = req->seq_len;
            key.pairwise = req->pairwise;
            key.default_key = req->default_key;
            return lkpi_hostap_drv_set_key(&key);
        }
        case STA_LINK_REQ_DEL_KEY: {
            const struct sta_link_del_key_req *req = (const struct sta_link_del_key_req *)payload;

            if (len != sizeof(*req))
                return -EINVAL;
            return lkpi_hostap_drv_del_key(req->has_addr != 0u ? req->addr : NULL, req->key_idx);
        }
        case STA_LINK_REQ_READY:
            if (len != 0)
                return -EINVAL;
            pthread_mutex_lock(&s->lock);
            s->ready = 1;
            pthread_mutex_unlock(&s->lock);
            return 0;
        default:
            return -ENOSYS;
    }
}

static void *control_main(void *arg)
{
    struct sta_link_server *s = arg;

    for (;;) {
        _Alignas(8) unsigned char req[STA_LINK_MAX_MSG];
        _Alignas(8) unsigned char resp[STA_LINK_MAX_MSG];
        struct sta_link_msg hdr;
        struct sta_link_msg *out = (struct sta_link_msg *)resp;
        size_t resp_len = 0;
        ssize_t n;
        int status;

        n = link_recv_msg(s->ctl_fd, req, sizeof(req));
        if (n <= 0)
            break;
        if (n < (ssize_t)sizeof(hdr))
            break;
        memcpy(&hdr, req, sizeof(hdr));
        if (hdr.magic != STA_LINK_PROTO_MAGIC || hdr.version != STA_LINK_PROTO_VERSION ||
            (hdr.type & STA_LINK_RESPONSE_BIT) != 0u || hdr.type == 0u ||
            hdr.len != (uint32_t)((size_t)n - sizeof(hdr)))
            break;
        memset(resp, 0, sizeof(resp));
        status = control_dispatch(s, hdr.type, req + sizeof(hdr), hdr.len, resp + sizeof(*out), &resp_len);
        if (resp_len > sizeof(resp) - sizeof(*out))
            break;
        out->magic = STA_LINK_PROTO_MAGIC;
        out->version = STA_LINK_PROTO_VERSION;
        out->type = (uint16_t)(hdr.type | STA_LINK_RESPONSE_BIT);
        out->status = status;
        out->len = (uint32_t)resp_len;
        if (link_send_msg(s->ctl_fd, resp, sizeof(*out) + resp_len) != 0)
            break;
    }
    link_mark_gone(s);
    return NULL;
}

static void *eapol_tx_main(void *arg)
{
    struct sta_link_server *s = arg;

    for (;;) {
        _Alignas(8) unsigned char buf[sizeof(struct sta_link_eapol_hdr) + STA_LINK_MAX_EAPOL];
        struct sta_link_eapol_hdr *hdr = (struct sta_link_eapol_hdr *)buf;
        struct sta_link_item *item = NULL;

        pthread_mutex_lock(&s->lock);
        while (s->rx_head == NULL && !s->closing && !s->gone)
            (void)pthread_cond_wait(&s->rx_cond, &s->lock);
        if (s->rx_head == NULL || s->closing || s->gone) {
            pthread_mutex_unlock(&s->lock);
            break;
        }
        item = s->rx_head;
        s->rx_head = item->next;
        if (s->rx_head == NULL)
            s->rx_tail = NULL;
        s->rx_count--;
        pthread_mutex_unlock(&s->lock);

        memset(buf, 0, sizeof(*hdr));
        hdr->magic = STA_LINK_PROTO_MAGIC;
        hdr->type = STA_LINK_EAPOL_RX;
        hdr->len = item->len;
        memcpy(hdr->src, item->src, 6);
        memcpy(buf + sizeof(*hdr), item->data, item->len);
        if (link_send_msg(s->eap_fd, buf, sizeof(*hdr) + item->len) != 0) {
            pthread_mutex_lock(&s->lock);
            s->tx_errors++;
            pthread_mutex_unlock(&s->lock);
            free(item);
            link_mark_gone(s);
            break;
        }
        free(item);
    }
    return NULL;
}

static void *eapol_rx_main(void *arg)
{
    struct sta_link_server *s = arg;

    for (;;) {
        _Alignas(8) unsigned char buf[sizeof(struct sta_link_eapol_hdr) + STA_LINK_MAX_EAPOL];
        struct sta_link_eapol_hdr *hdr = (struct sta_link_eapol_hdr *)buf;
        ssize_t n;

        n = link_recv_msg(s->eap_fd, buf, sizeof(buf));
        if (n <= 0)
            break;
        if (n < (ssize_t)sizeof(*hdr) || hdr->magic != STA_LINK_PROTO_MAGIC || hdr->len > STA_LINK_MAX_EAPOL ||
            (size_t)n != sizeof(*hdr) + (size_t)hdr->len || hdr->type != STA_LINK_EAPOL_TX)
            break;
        (void)lkpinetif_tx_frame(buf + sizeof(*hdr), hdr->len);
    }
    link_mark_gone(s);
    return NULL;
}

static void *event_tx_main(void *arg)
{
    struct sta_link_server *s = arg;

    for (;;) {
        struct sta_link_event ev;

        pthread_mutex_lock(&s->lock);
        while (s->evt_count == 0u && !s->closing && !s->gone)
            (void)pthread_cond_wait(&s->evt_cond, &s->lock);
        if (s->evt_count == 0u || s->closing || s->gone) {
            pthread_mutex_unlock(&s->lock);
            break;
        }
        ev = s->evt[s->evt_head];
        s->evt_head = (s->evt_head + 1u) % STA_LINK_EVENT_QUEUE_MAX;
        s->evt_count--;
        pthread_mutex_unlock(&s->lock);

        if (link_send_msg(s->evt_fd, &ev, sizeof(ev)) != 0) {
            pthread_mutex_lock(&s->lock);
            s->tx_errors++;
            pthread_mutex_unlock(&s->lock);
            link_mark_gone(s);
            break;
        }
    }
    return NULL;
}

static void link_client_teardown(struct sta_link_server *s)
{
    struct sta_link_item *item;

    pthread_mutex_lock(&s->lock);
    s->client_active = 0;
    s->closing = 1;
    s->ready = 0;
    s->gone = 1;
    pthread_cond_broadcast(&s->rx_cond);
    pthread_cond_broadcast(&s->evt_cond);
    pthread_mutex_unlock(&s->lock);

    if (s->ctl_fd >= 0)
        (void)shutdown(s->ctl_fd, SHUT_RDWR);
    if (s->eap_fd >= 0)
        (void)shutdown(s->eap_fd, SHUT_RDWR);
    if (s->evt_fd >= 0)
        (void)shutdown(s->evt_fd, SHUT_RDWR);
    if (s->ctl_started) {
        (void)pthread_join(s->ctl_thread, NULL);
        s->ctl_started = 0;
    }
    if (s->eap_rx_started) {
        (void)pthread_join(s->eap_rx_thread, NULL);
        s->eap_rx_started = 0;
    }
    if (s->eap_tx_started) {
        (void)pthread_join(s->eap_tx_thread, NULL);
        s->eap_tx_started = 0;
    }
    if (s->evt_tx_started) {
        (void)pthread_join(s->evt_tx_thread, NULL);
        s->evt_tx_started = 0;
    }
    if (s->ctl_fd >= 0) {
        (void)close(s->ctl_fd);
        s->ctl_fd = -1;
    }
    if (s->eap_fd >= 0) {
        (void)close(s->eap_fd);
        s->eap_fd = -1;
    }
    if (s->evt_fd >= 0) {
        (void)close(s->evt_fd);
        s->evt_fd = -1;
    }

    pthread_mutex_lock(&s->lock);
    item = s->rx_head;
    s->rx_head = NULL;
    s->rx_tail = NULL;
    s->rx_count = 0;
    s->evt_head = 0;
    s->evt_tail = 0;
    s->evt_count = 0;
    s->closing = 0;
    s->gone = 0;
    pthread_mutex_unlock(&s->lock);
    while (item != NULL) {
        struct sta_link_item *next = item->next;

        free(item);
        item = next;
    }
}

static int link_client_start(struct sta_link_server *s)
{
    pthread_mutex_lock(&s->lock);
    s->client_active = 1;
    s->closing = 0;
    s->ready = 0;
    s->gone = 0;
    s->evt_head = 0;
    s->evt_tail = 0;
    s->evt_count = 0;
    pthread_mutex_unlock(&s->lock);

    if (pthread_create(&s->ctl_thread, NULL, control_main, s) != 0)
        goto fail;
    s->ctl_started = 1;
    if (pthread_create(&s->eap_rx_thread, NULL, eapol_rx_main, s) != 0)
        goto fail;
    s->eap_rx_started = 1;
    if (pthread_create(&s->eap_tx_thread, NULL, eapol_tx_main, s) != 0)
        goto fail;
    s->eap_tx_started = 1;
    if (pthread_create(&s->evt_tx_thread, NULL, event_tx_main, s) != 0)
        goto fail;
    s->evt_tx_started = 1;
    return 0;

fail:
    link_client_teardown(s);
    return -1;
}

struct sta_link_server *sta_link_server_start(const char *control_path, const char *event_path, const char *eapol_path,
                                              char *err, size_t errlen)
{
    struct sta_link_server *s;

    if (err != NULL && errlen != 0u)
        err[0] = '\0';
    s = calloc(1, sizeof(*s));
    if (s == NULL) {
        link_set_error(err, errlen, "station link server", strerror(ENOMEM));
        return NULL;
    }
    s->ctl_listen = -1;
    s->eap_listen = -1;
    s->evt_listen = -1;
    s->ctl_fd = -1;
    s->eap_fd = -1;
    s->evt_fd = -1;
    if (pthread_mutex_init(&s->lock, NULL) != 0) {
        link_set_error(err, errlen, "station link server", "cannot initialise the state lock");
        free(s);
        return NULL;
    }
    if (pthread_cond_init(&s->rx_cond, NULL) != 0) {
        link_set_error(err, errlen, "station link server", "cannot initialise the receive condition");
        (void)pthread_mutex_destroy(&s->lock);
        free(s);
        return NULL;
    }
    if (pthread_cond_init(&s->evt_cond, NULL) != 0) {
        link_set_error(err, errlen, "station link server", "cannot initialise the event condition");
        (void)pthread_cond_destroy(&s->rx_cond);
        (void)pthread_mutex_destroy(&s->lock);
        free(s);
        return NULL;
    }
    (void)snprintf(s->ctl_path, sizeof(s->ctl_path), "%s", control_path != NULL ? control_path : "");
    (void)snprintf(s->evt_path, sizeof(s->evt_path), "%s", event_path != NULL ? event_path : "");
    (void)snprintf(s->eap_path, sizeof(s->eap_path), "%s", eapol_path != NULL ? eapol_path : "");
    s->ctl_listen = link_listener_open(control_path, err, errlen);
    if (s->ctl_listen < 0)
        goto fail;
    s->evt_listen = link_listener_open(event_path, err, errlen);
    if (s->evt_listen < 0)
        goto fail;
    s->eap_listen = link_listener_open(eapol_path, err, errlen);
    if (s->eap_listen < 0)
        goto fail;
    lkpinetif_set_eapol_sink(link_eapol_sink, s);
    pthread_mutex_lock(&g_event_lock);
    g_event_server = s;
    pthread_mutex_unlock(&g_event_lock);
    return s;

fail:
    if (s->ctl_listen >= 0) {
        (void)close(s->ctl_listen);
        (void)unlink(s->ctl_path);
    }
    if (s->evt_listen >= 0) {
        (void)close(s->evt_listen);
        (void)unlink(s->evt_path);
    }
    if (s->eap_listen >= 0) {
        (void)close(s->eap_listen);
        (void)unlink(s->eap_path);
    }
    (void)pthread_cond_destroy(&s->evt_cond);
    (void)pthread_cond_destroy(&s->rx_cond);
    (void)pthread_mutex_destroy(&s->lock);
    free(s);
    return NULL;
}

int sta_link_server_accept(struct sta_link_server *s, int timeout_ms)
{
    struct pollfd pfd[6];
    int role[6];
    unsigned int n = 0;
    unsigned int i;
    int rc;

    if (s == NULL)
        return -1;
    pthread_mutex_lock(&s->lock);
    if (s->client_active) {
        pthread_mutex_unlock(&s->lock);
        return 1;
    }
    pthread_mutex_unlock(&s->lock);

    if (s->ctl_fd < 0) {
        pfd[n].fd = s->ctl_listen;
        pfd[n].events = POLLIN;
        pfd[n].revents = 0;
        role[n++] = 1;
    } else {
        pfd[n].fd = s->ctl_fd;
        pfd[n].events = 0;
        pfd[n].revents = 0;
        role[n++] = 2;
    }
    if (s->eap_fd < 0) {
        pfd[n].fd = s->eap_listen;
        pfd[n].events = POLLIN;
        pfd[n].revents = 0;
        role[n++] = 3;
    } else {
        pfd[n].fd = s->eap_fd;
        pfd[n].events = 0;
        pfd[n].revents = 0;
        role[n++] = 4;
    }
    if (s->evt_fd < 0) {
        pfd[n].fd = s->evt_listen;
        pfd[n].events = POLLIN;
        pfd[n].revents = 0;
        role[n++] = 5;
    } else {
        pfd[n].fd = s->evt_fd;
        pfd[n].events = 0;
        pfd[n].revents = 0;
        role[n++] = 6;
    }
    do {
        rc = poll(pfd, (nfds_t)n, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0)
        return -1;
    if (rc == 0)
        return 0;

    for (i = 0; i < n; i++) {
        if (pfd[i].revents == 0)
            continue;
        if (role[i] == 1) {
            int fd = link_accept_fd(s->ctl_listen, NULL, 0);

            if (fd == -EAGAIN)
                continue;
            if (fd < 0)
                return -1;
            s->ctl_fd = fd;
        } else if (role[i] == 3) {
            int fd = link_accept_fd(s->eap_listen, NULL, 0);

            if (fd == -EAGAIN)
                continue;
            if (fd < 0)
                return -1;
            s->eap_fd = fd;
        } else if (role[i] == 5) {
            int fd = link_accept_fd(s->evt_listen, NULL, 0);

            if (fd == -EAGAIN)
                continue;
            if (fd < 0)
                return -1;
            s->evt_fd = fd;
        } else if (role[i] == 2 && (pfd[i].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
            (void)close(s->ctl_fd);
            s->ctl_fd = -1;
        } else if (role[i] == 4 && (pfd[i].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
            (void)close(s->eap_fd);
            s->eap_fd = -1;
        } else if (role[i] == 6 && (pfd[i].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
            (void)close(s->evt_fd);
            s->evt_fd = -1;
        }
    }
    if (s->ctl_fd >= 0 && s->eap_fd >= 0 && s->evt_fd >= 0) {
        if (link_client_start(s) != 0)
            return -1;
        return 1;
    }
    return 0;
}

int sta_link_server_link_ready(struct sta_link_server *s)
{
    int ready;

    pthread_mutex_lock(&s->lock);
    ready = s->ready;
    pthread_mutex_unlock(&s->lock);
    return ready;
}

int sta_link_server_client_gone(struct sta_link_server *s)
{
    int gone;

    pthread_mutex_lock(&s->lock);
    gone = s->gone;
    pthread_mutex_unlock(&s->lock);
    return gone;
}

int sta_link_server_client_active(struct sta_link_server *s)
{
    int active;

    pthread_mutex_lock(&s->lock);
    active = s->client_active;
    pthread_mutex_unlock(&s->lock);
    return active;
}

void sta_link_server_client_close(struct sta_link_server *s)
{
    if (s == NULL)
        return;
    if (s->ctl_fd < 0 && s->eap_fd < 0 && s->evt_fd < 0 && !s->ctl_started && !s->eap_rx_started &&
        !s->eap_tx_started && !s->evt_tx_started)
        return;
    link_client_teardown(s);
}

void sta_link_server_stop(struct sta_link_server *s)
{
    if (s == NULL)
        return;
    pthread_mutex_lock(&g_event_lock);
    if (g_event_server == s)
        g_event_server = NULL;
    pthread_mutex_unlock(&g_event_lock);
    lkpinetif_set_eapol_sink(NULL, NULL);
    link_client_teardown(s);
    if (s->ctl_listen >= 0) {
        (void)close(s->ctl_listen);
        s->ctl_listen = -1;
    }
    if (s->evt_listen >= 0) {
        (void)close(s->evt_listen);
        s->evt_listen = -1;
    }
    if (s->eap_listen >= 0) {
        (void)close(s->eap_listen);
        s->eap_listen = -1;
    }
    if (s->ctl_path[0] != '\0')
        (void)unlink(s->ctl_path);
    if (s->evt_path[0] != '\0')
        (void)unlink(s->evt_path);
    if (s->eap_path[0] != '\0')
        (void)unlink(s->eap_path);
    (void)pthread_cond_destroy(&s->evt_cond);
    (void)pthread_cond_destroy(&s->rx_cond);
    (void)pthread_mutex_destroy(&s->lock);
    free(s);
}
