/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file   net.h
 * @brief  The network-egress seam: how a frame leaves the component for the
 *         host network stack, and how the stack hands one back.
 *
 * Downward (stack -> device): the egress module resolves the interface's
 * net_device and calls lkpi_netdev_xmit(), which allocates the skb, copies the
 * frame and enters the device's own ndo_start_xmit (mac80211's).  The host
 * TAP bridge supplies the frame.
 *
 * Upward (device -> stack): the egress module defines lkpi_netdev_rx().  The
 * component's netif_rx() calls it (the definition is a weak symbol, so a
 * build without an egress consumes the frame and says nothing).  The callee
 * owns the skb and must release it.
 *
 * Replaceability is link-time, not runtime: one program has exactly one
 * definition of lkpi_netdev_rx, the same discipline the bus seam's backends
 * follow.  The host's TAP bridge is the implementation.
 */

#ifndef LINUX80211_NET_H
#define LINUX80211_NET_H

#include <stddef.h>

struct sk_buff;
struct net_device;

/*
 * Provided by the egress module.  Called from netif_rx() with ownership of the
 * skb; must release it exactly once.  A weak declaration in the component lets
 * a build without an egress link.
 */
void lkpi_netdev_rx(struct sk_buff *skb);

/*
 * Provided by the component.  Allocates an skb, copies `len` bytes of `frame`
 * and enters the device's ndo_start_xmit; on success the device owns the skb.
 * Returns 0, -ENODEV when the device has no transmit entry, or -ENOMEM.
 */
int lkpi_netdev_xmit(struct net_device *dev, const void *frame, size_t len);

/* --- the monitor sink (2026-11-12, docs/HANDOFF-AC7260-MONITOR.md P3) -----
 *
 * mac80211 hands a monitor interface's frames (radiotap + 802.11, FCS already
 * stripped by ieee80211_rx_monitor()) to the same seam as data: netif_rx().
 * For a data interface that is the host bridge; for a monitor it is not,
 * because the frame has no ethernet header and no stack consumer.  The sink is therefore
 * a branch netif_rx() takes *before* the egress seam, keyed on the interface
 * type mac80211 sets for a monitor (ARPHRD_IEEE80211_RADIOTAP), and it owns
 * the skb: the frame never reaches lkpi_netdev_rx().
 *
 * The sink is a compile-in registry, not a Kconfig symbol: it costs a branch
 * and a 384-byte ring, and an image without a monitor case leaves it disabled
 * (enable defaults to 0), so the ordinary data path is unchanged.
 *
 * The keep ring is the first frames' evidence: len, radiotap length, the
 * 802.11 frame-control word and the first 64 bytes, which is what tells the
 * case whether the radiotap it built is the one GT built.
 */
#define LKPI_NET_MON_KEEP       4
#define LKPI_NET_MON_FREQS      4
#define LKPI_NET_MON_BSS        8
#define LKPI_NET_MON_KEEP_BYTES 64

struct lkpi_net_mon_frame {
    unsigned int len;    /* skb length as delivered */
    unsigned int it_len; /* radiotap header length */
    unsigned int fc;     /* 802.11 frame control (LE u16) */
    unsigned char head[LKPI_NET_MON_KEEP_BYTES];
};

struct lkpi_net_mon_diag {
    unsigned long frames; /* frames taken by the sink */
    unsigned long bytes;
    unsigned long beacons;
    unsigned long probes; /* probe requests + responses */
    unsigned long probe_resp;
    unsigned long auth;
    unsigned long assoc; /* assoc/reassoc request+response */
    unsigned long data;
    unsigned long ctrl;
    unsigned long other;
    unsigned long bad_radiotap; /* it_len < 8 or > skb->len */
    unsigned long too_short;    /* no room for a frame-control word */
    unsigned int it_len_min;
    unsigned int it_len_max;
    /* The channel each frame's radiotap names, as a small histogram: a
	 * monitor opened before its channel is set receives on the wiphy's
	 * default channel for a few frames (the 2026-11-12 arm saw 2412 before
	 * the switch to 2432), so "the frequency" is the dominant one and the
	 * minority is evidence, not noise to hide. */
    struct {
        unsigned int freq;
        unsigned long count;
    } freq[LKPI_NET_MON_FREQS];
    unsigned int freq_mhz; /* the dominant frequency */
    unsigned int kept;     /* entries filled in keep[] */
    struct lkpi_net_mon_frame keep[LKPI_NET_MON_KEEP];
    /*
	 * The beacon census per BSSID.  `beacons` above counts every beacon the
	 * sink saw, which on a bench with neighbours is several BSSes' worth;
	 * this table is what lets a case (and the A/B arm) talk about *the bench
	 * AP's* cadence instead of the channel's total.  Only beacons are keyed
	 * (addr3); probe responses are not, so an idle channel cannot grow the
	 * table into a scan result.
	 */
    struct {
        unsigned char bssid[6];
        unsigned long beacons;
    } bss[LKPI_NET_MON_BSS];
    unsigned int bss_kept;
    unsigned long bss_full; /* beacons whose BSS had no slot left */
};

/* Zero the counters and the ring.  Called before the interface is opened. */
void lkpi_net_monitor_reset(void);

/* 1 takes monitor-typed frames at netif_rx(); 0 leaves them to the egress
 * seam exactly as before.  Returns the previous state. */
int lkpi_net_monitor_enable(int enable);

int lkpi_net_monitor_enabled(void);

void lkpi_net_monitor_diag(struct lkpi_net_mon_diag *out);

#endif /* LINUX80211_NET_H */
