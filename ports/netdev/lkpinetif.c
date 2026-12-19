/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    lkpinetif.c
 * @brief   The netdev half of the wireless presentation layer: bind to
 *          mac80211's registered net_device, own the receive hook, and hand
 *          frames to the driver's transmit entry.
 *
 * @design adapter split at the world boundary (lkpinetif_seam.h). This file
 *         sees the driver's world - the net device, the receive hook and
 *         struct sk_buff - and never lwIP's. The classification it owns is
 *         the one the netdev face cannot know: a received frame is either the
 *         supplicant's (EAPOL, handed to the sink the app installs) or the
 *         stack's. The transmit ownership rule is mac80211's: its
 *         ndo_start_xmit consumes the skb on every path, so this adapter
 *         hands the skb over through the egress seam and never frees it again.
 *
 * Shape taken from the reference line (project_linux_wcam/freewificam
 * third-party/lwip/ports/lkpinetif.c at pin 57a7fb13): the skb->data-ETH_HLEN
 * reconstruction, the EAPOL split and the single kfree_skb per path. The
 * census/timing extensions of that file are not carried.
 */

#include <stddef.h>
#include <string.h>

#include "linuxkpi_core.h"

#include <linux/if_ether.h>
#include <linux/netdevice.h>
#include <net/net_namespace.h>

#include "linux80211/net.h"
#include "lkpinetif_seam.h"

/* the interface this adapter serves */
static struct net_device *g_dev;

/* the supplicant's EAPOL receive (installed by the app before connect) */
static void (*g_eapol_sink)(const uint8_t src[6], const uint8_t *pdu,
    size_t len, void *arg);
static void *g_eapol_arg;

static struct lkpinetif_diag g_diag;

int
lkpinetif_bind(const char *ifname)
{
	if (ifname == NULL)
		return -EINVAL;
	g_dev = dev_get_by_name(&init_net, ifname);
	if (g_dev == NULL)
		return -ENODEV;
	return 0;
}

int
lkpinetif_hwaddr(uint8_t addr[6])
{
	if (g_dev == NULL || g_dev->dev_addr == NULL || addr == NULL)
		return -1;
	memcpy(addr, g_dev->dev_addr, ETH_ALEN);
	return 0;
}

void
lkpinetif_set_eapol_sink(void (*fn)(const uint8_t src[6],
    const uint8_t *pdu, size_t len, void *arg), void *arg)
{
	g_eapol_sink = fn;
	g_eapol_arg = arg;
}

void
lkpinetif_get_diag(struct lkpinetif_diag *out)
{
	if (out != NULL)
		*out = g_diag;
}

int
lkpinetif_tx_frame(const uint8_t *frame, size_t len)
{
	int ret;

	if (frame == NULL || len == 0)
		return -1;
	if (g_dev == NULL) {
		g_diag.tx_fail++;
		return -1;
	}
	ret = lkpi_netdev_xmit(g_dev, frame, len);
	if (ret != 0) {
		g_diag.tx_fail++;
		/* Preserve -ENOMEM: the frame was not consumed because no skb
		 * could be allocated, so a caller may apply backpressure and
		 * retry it.  Other errors mean the driver consumed and dropped
		 * the frame. */
		return ret;
	}
	g_diag.tx_frames++;
	g_diag.tx_bytes += (unsigned long)len;
	return 0;
}

/*
 * The stack's receive entry, defined here so the driver's frames have a
 * consumer (the hook is weak in the KPI netdev body; an image without this
 * adapter frees the frames instead). netif_rx has already transferred
 * ownership, so every path below releases the skb exactly once.
 */
void
lkpi_netdev_rx(struct sk_buff *skb)
{
	const struct ethhdr *eth;
	const uint8_t *frame;
	size_t len;
	unsigned int op = 0;
	int ret;

	if (skb == NULL)
		return;
	g_diag.rx_frames++;

	/* Only the interface this adapter was bound to. */
	if (g_dev == NULL || skb->dev != g_dev) {
		g_diag.rx_foreign++;
		kfree_skb(skb);
		return;
	}

	/* eth_type_trans() already pulled the 14-byte header: skb->data is the
	 * payload for EAPOL, and the source address sits one header length
	 * behind it. */
	eth = (const struct ethhdr *)(skb->data - ETH_HLEN);
	if (skb->protocol == htons(ETH_P_PAE)) {
		g_diag.rx_eapol++;
		if (g_eapol_sink != NULL) {
			g_eapol_sink(eth->h_source, skb->data, skb->len,
			    g_eapol_arg);
		} else {
			g_diag.eapol_sink_null++;
		}
		kfree_skb(skb);
		return;
	}

	/* Classify by ethertype for the verdict counters: whether a broadcast
	 * ARP request reaches the stack at all is invisible in lwIP's ARP
	 * table. */
	if (skb->protocol == htons(ETH_P_ARP)) {
		if (skb->len >= 8) {
			op = ((unsigned int)skb->data[6] << 8) |
			    (unsigned int)skb->data[7];
		}
		if (op == 2u)
			g_diag.rx_arp_rep++;
		else
			g_diag.rx_arp_req++;
	} else if (skb->protocol == htons(ETH_P_IP)) {
		g_diag.rx_ip++;
	} else {
		g_diag.rx_other++;
	}

	/* lwIP takes a whole Ethernet frame, header included. */
	frame = skb->data - ETH_HLEN;
	len = (size_t)skb->len + ETH_HLEN;
	ret = lkpinetif_deliver(frame, len);
	if (ret == -1)
		g_diag.rx_no_netif++;
	else if (ret == -2)
		g_diag.rx_alloc_fail++;
	else if (ret == -3)
		g_diag.rx_post_fail++;
	else if (ret != 0)
		g_diag.rx_input_fail++;
	else
		g_diag.rx_bytes += (unsigned long)len;
	kfree_skb(skb);
}
