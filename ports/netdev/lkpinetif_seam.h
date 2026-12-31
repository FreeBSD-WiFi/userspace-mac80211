/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    lkpinetif_seam.h
 * @brief   The narrow seam between mac80211's net_device and the host's TAP
 *          bridge.
 *
 * The netdev half (ports/netdev/lkpinetif.c) sees the Linux compatibility
 * face (struct net_device, struct sk_buff) and splits EAPOL from data.  It
 * never sees the host bridge's headers.  The host TAP bridge
 * (host/tap_netdev.c) implements lkpinetif_deliver() and calls the plain-C
 * functions below.  This header names the crossing with plain C types only.
 *
 * @design adapter split at the world boundary.  The netdev half owns the
 *         skb-to-frame conversion and the EAPOL split; the TAP half owns the
 *         host interface and the receive queue.  Every function here is one
 *         of those crossings.
 */

#ifndef LKPINETIF_SEAM_H
#define LKPINETIF_SEAM_H

#include <stddef.h>
#include <stdint.h>

/* --- netdev half (lkpinetif.c) ------------------------------------------- */

/* Bind the adapter to the interface the driver registered.  The wireless
 * netdev keeps mac80211's default name "wlan0" in this process.  Returns 0 on
 * success, -ENODEV when the name is unknown. */
int lkpinetif_bind(const char *ifname);

/* The interface's hardware address (driver/efuse value). 0 on success. */
int lkpinetif_hwaddr(uint8_t addr[6]);

/* Hand one whole Ethernet frame to the driver's transmit entry.  The netdev
 * owns the frame once the entry returns.  0 when the driver took it; a
 * negative errno otherwise.  -ENOMEM means no skb was available and the frame
 * was not consumed (a caller may back off and retry); other errors mean the
 * frame was dropped. */
int lkpinetif_tx_frame(const uint8_t *frame, size_t len);

/* The supplicant's EAPOL receive: called with the source address and the
 * 802.1X PDU (no Ethernet header) of every EAPOL frame the interface
 * receives.  Runs in the mac80211 receive context: the sink must copy and
 * return, never block. */
void lkpinetif_set_eapol_sink(void (*fn)(const uint8_t src[6], const uint8_t *pdu, size_t len, void *arg), void *arg);

/* The adapter's own counters, copied out so the host can print them. */
struct lkpinetif_diag {
    unsigned long rx_frames;  /* frames the netdev face handed over */
    unsigned long rx_foreign; /* another interface's frames */
    unsigned long rx_eapol;   /* handed to the EAPOL sink */
    unsigned long rx_arp_req;
    unsigned long rx_arp_rep;
    unsigned long rx_ip;
    unsigned long rx_other;
    unsigned long rx_deliver_fail;
    unsigned long tx_frames;
    unsigned long tx_fail;
    unsigned long rx_bytes;
    unsigned long tx_bytes;
    unsigned long eapol_sink_null;
};

void lkpinetif_get_diag(struct lkpinetif_diag *out);

/* --- TAP half (host/tap_netdev.c) ---------------------------------------- */

/* Deliver one whole Ethernet frame to the host bridge.  Returns 0 when the
 * TAP accepted it, negative otherwise. */
int lkpinetif_deliver(const uint8_t *frame, size_t len);

#endif /* LKPINETIF_SEAM_H */
