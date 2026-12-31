/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * l2_packet backend for the standard station supplicant process.
 *
 * The host station has no packet socket here: the Unix-socket station link
 * carries the EAPOL RX PDUs from wifi-host and the complete transmit frames
 * back.  The EAPOL descriptor is read by the standard upstream eloop and the
 * callback runs in the supplicant thread, just like the stock l2_packet
 * backends.
 */
#include "includes.h"
#include <errno.h>

#include "utils/common.h"
#include "utils/eloop.h"
#include "l2_packet/l2_packet.h"

#include "linux80211/hostap_drv.h"
#include "sta_link_client.h"

struct l2_packet_data {
    char ifname[17];
    u8 own_addr[ETH_ALEN];
    void (*rx_callback)(void *ctx, const u8 *src_addr, const u8 *buf, size_t len);
    void *rx_callback_ctx;
    int l2_hdr;
    u16 protocol;
    int fd;
};

/* The station port supports one EAPOL socket.  The normal wpa_supplicant
 * interface creates exactly one l2_packet object; a bridge packet socket is
 * not part of this port, so a second concurrent user is rejected rather than
 * risking two eloop handlers on the same descriptor. */
static struct l2_packet_data *s_eapol_owner;

static void lkpi_l2_rx_handler(int sock, void *eloop_ctx, void *sock_ctx)
{
    struct l2_packet_data *l2 = eloop_ctx;
    unsigned char src[6];
    unsigned char pdu[STA_LINK_MAX_EAPOL];
    size_t len = 0;
    int rc;

    (void)sock;
    (void)sock_ctx;
    if (l2 == NULL)
        return;
    rc = lkpi_sta_link_read_eapol(src, pdu, sizeof(pdu), &len);
    if (rc <= 0)
        return;
    if (l2->rx_callback != NULL)
        l2->rx_callback(l2->rx_callback_ctx, src, pdu, len);
}

int l2_packet_get_own_addr(struct l2_packet_data *l2, u8 *addr)
{
    if (l2 == NULL || addr == NULL)
        return -1;
    os_memcpy(addr, l2->own_addr, ETH_ALEN);
    return 0;
}

int l2_packet_send(struct l2_packet_data *l2, const u8 *dst_addr, u16 proto, const u8 *buf, size_t len)
{
    struct l2_ethhdr *eth;
    unsigned char *frame;
    size_t flen;
    int rc;

    if (l2 == NULL || buf == NULL || len == 0u)
        return -1;
    if (l2->l2_hdr) {
        rc = lkpi_sta_link_eapol_tx(buf, len);
        return rc == 0 ? 0 : -1;
    }
    if (dst_addr == NULL)
        return -1;
    flen = sizeof(*eth) + len;
    frame = os_malloc(flen);
    if (frame == NULL)
        return -1;
    eth = (struct l2_ethhdr *)frame;
    os_memcpy(eth->h_dest, dst_addr, ETH_ALEN);
    os_memcpy(eth->h_source, l2->own_addr, ETH_ALEN);
    eth->h_proto = host_to_be16(proto);
    os_memcpy(frame + sizeof(*eth), buf, len);
    rc = lkpi_sta_link_eapol_tx(frame, flen);
    os_free(frame);
    return rc == 0 ? 0 : -1;
}

struct l2_packet_data *l2_packet_init(const char *ifname, const u8 *own_addr, unsigned short protocol,
                                      void (*rx_callback)(void *ctx, const u8 *src_addr, const u8 *buf, size_t len),
                                      void *rx_callback_ctx, int l2_hdr)
{
    struct l2_packet_data *l2;
    int fd;

    if (s_eapol_owner != NULL)
        return NULL;
    fd = lkpi_sta_link_eapol_fd();
    if (fd < 0)
        return NULL;
    l2 = os_zalloc(sizeof(*l2));
    if (l2 == NULL)
        return NULL;
    if (ifname != NULL)
        os_strlcpy(l2->ifname, ifname, sizeof(l2->ifname));
    l2->rx_callback = rx_callback;
    l2->rx_callback_ctx = rx_callback_ctx;
    l2->l2_hdr = l2_hdr;
    l2->protocol = (u16)protocol;
    l2->fd = fd;
    if (own_addr != NULL) {
        os_memcpy(l2->own_addr, own_addr, ETH_ALEN);
    } else {
        const unsigned char *mac = lkpi_hostap_drv_mac();

        if (mac == NULL) {
            os_free(l2);
            return NULL;
        }
        os_memcpy(l2->own_addr, mac, ETH_ALEN);
    }
    if (eloop_register_read_sock(l2->fd, lkpi_l2_rx_handler, l2, NULL) != 0) {
        os_free(l2);
        return NULL;
    }
    s_eapol_owner = l2;
    wpa_printf(MSG_DEBUG, "lkpi: l2_packet ifname=%s mac=" MACSTR, l2->ifname, MAC2STR(l2->own_addr));
    return l2;
}

struct l2_packet_data *
l2_packet_init_bridge(const char *br_ifname, const char *ifname, const u8 *own_addr, unsigned short protocol,
                      void (*rx_callback)(void *ctx, const u8 *src_addr, const u8 *buf, size_t len),
                      void *rx_callback_ctx, int l2_hdr)
{
    (void)br_ifname;
    /* The host TAP is not wired as a Linux bridge in this port. */
    return l2_packet_init(ifname, own_addr, protocol, rx_callback, rx_callback_ctx, l2_hdr);
}

void l2_packet_deinit(struct l2_packet_data *l2)
{
    if (l2 == NULL)
        return;
    if (s_eapol_owner == l2) {
        eloop_unregister_read_sock(l2->fd);
        s_eapol_owner = NULL;
    }
    os_free(l2);
}

int l2_packet_get_ip_addr(struct l2_packet_data *l2, char *buf, size_t len)
{
    (void)l2;
    (void)buf;
    (void)len;
    return -1;
}

void l2_packet_notify_auth_start(struct l2_packet_data *l2)
{
    (void)l2;
}

int l2_packet_set_packet_filter(struct l2_packet_data *l2, enum l2_packet_filter_type type)
{
    (void)l2;
    (void)type;
    return 0;
}
