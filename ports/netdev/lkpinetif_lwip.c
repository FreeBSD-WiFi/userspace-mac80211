/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    lkpinetif_lwip.c
 * @brief   The lwIP half of the wireless presentation layer: assemble the
 *          interface over mac80211's net device and hand frames to the stack.
 *
 * @design template instantiation of the upstream netif skeleton, with the
 *         address and transmit door taken from the adapter's other half
 *         through lkpinetif_seam.h. The split exists because lwIP's headers
 *         and the Linux compatibility face both own the same names (lwIP's
 *         htons against the contract header's), so no translation unit may
 *         see both.
 *
 *         Threading matches the BSP's wired bridge: NO_SYS=0 with core
 *         locking on, netif_add/tcpip_input on the tcpip thread, and the
 *         receive handoff (lkpinetif_deliver) called from mac80211's receive
 *         context - tcpip_input posts to the tcpip mailbox and does not touch
 *         the stack's core from that context.
 *
 * Shape taken from the reference line (project_linux_wcam/freewificam
 * third-party/lwip/ports/lkpinetif_lwip.c at pin 57a7fb13), trimmed to S5:
 * static address only, no DHCP, no census/timing.
 */

#include <stddef.h>
#include <string.h>

#include "lwip/opt.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/etharp.h"
#include "lwip/tcp.h"
#include "lwip/tcpip.h"
#include "lwip/stats.h"
#include "lwip/priv/tcp_priv.h"
#include "netif/ethernet.h"

#include "lkpinetif_seam.h"

#define LKPINETIF_MTU		1500u
#define LKPINETIF_FRAME_MAX	1600u	/* one Ethernet frame + margin */
#define LKPINETIF_ETH_ALEN	6

/* one linear staging buffer for the transmit direction (the stack
 * serializes linkoutput; LWIP_NETIF_TX_SINGLE_PBUF makes the common case a
 * single pbuf, chains still linearize here) */
static uint8_t tx_linear[LKPINETIF_FRAME_MAX] __attribute__((aligned(8)));

static struct netif *g_netif;

int
lkpinetif_deliver(const uint8_t *frame, size_t len)
{
	struct pbuf *p;

	if (g_netif == NULL)
		return -1;
	if (frame == NULL || len == 0)
		return -4;
	p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
	if (p == NULL)
		return -2;
	if (pbuf_take(p, frame, (u16_t)len) != ERR_OK) {
		pbuf_free(p);
		return -2;
	}
	if (g_netif->input(p, g_netif) != ERR_OK) {
		/* tcpip_input has not taken ownership on a refusal */
		pbuf_free(p);
		return -3;
	}
	return 0;
}

static err_t
lkpinetif_linkoutput(struct netif *netif, struct pbuf *p)
{
	struct pbuf *q;
	uint32_t len = 0;

	(void)netif;
	if (p->tot_len > LKPINETIF_FRAME_MAX)
		return ERR_BUF;
	for (q = p; q != NULL; q = q->next) {
		memcpy(&tx_linear[len], q->payload, q->len);
		len += q->len;
	}
	if (lkpinetif_tx_frame(tx_linear, len) != 0)
		return ERR_IF;
	return ERR_OK;
}

static err_t
lkpinetif_init(struct netif *netif)
{
	uint8_t mac[LKPINETIF_ETH_ALEN];

	netif->mtu = LKPINETIF_MTU;
	netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
	    NETIF_FLAG_ETHERNET;
	netif->name[0] = 'w';
	netif->name[1] = 'l';

	/* The driver set the address from efuse before registering; the open
	 * path may fill it, so a placeholder here is the documented state of an
	 * interface that is not up yet, not a failure. */
	if (lkpinetif_hwaddr(mac) != 0 ||
	    (mac[0] == 0 && mac[1] == 0 && mac[2] == 0 && mac[3] == 0 &&
	    mac[4] == 0 && mac[5] == 0)) {
		mac[0] = 0x02;
		mac[1] = 0x00;
		mac[2] = 0x00;
		mac[3] = 0x00;
		mac[4] = 0x00;
		mac[5] = 0x01;
	}
	netif->hwaddr_len = LKPINETIF_ETH_ALEN;
	memcpy(netif->hwaddr, mac, LKPINETIF_ETH_ALEN);

	netif->output = etharp_output;
	netif->linkoutput = lkpinetif_linkoutput;
	return ERR_OK;
}

err_t
lkpinetif_add(struct netif *netif, const ip4_addr_t *ip,
    const ip4_addr_t *mask, const ip4_addr_t *gw)
{
	if (netif == NULL)
		return ERR_ARG;
	LOCK_TCPIP_CORE();
	if (netif_add(netif, ip, mask, gw, netif, lkpinetif_init,
	    tcpip_input) == NULL) {
		UNLOCK_TCPIP_CORE();
		return ERR_IF;
	}
	g_netif = netif;
	UNLOCK_TCPIP_CORE();
	return ERR_OK;
}

void
lkpinetif_start_static(struct netif *netif)
{
	if (netif == NULL)
		return;
	LOCK_TCPIP_CORE();
	netif_set_up(netif);
	netif_set_link_up(netif);
	UNLOCK_TCPIP_CORE();
}

void
lkpinetif_get_stack_diag(struct lkpinetif_stack_diag *out)
{
	struct netif *n;
	unsigned int i = 0;

	if (out == NULL)
		return;
	memset(out, 0, sizeof(*out));
	out->tcp_recv = lwip_stats.tcp.recv;
	out->tcp_xmit = lwip_stats.tcp.xmit;
	out->tcp_drop = lwip_stats.tcp.drop;
	out->tcp_memerr = lwip_stats.tcp.memerr;
	out->tcp_rterr = lwip_stats.tcp.rterr;
#if defined(MIB2_STATS) && MIB2_STATS
	out->tcp_retrans = lwip_stats.mib2.tcpretranssegs;
#endif
	if (lwip_stats.memp[MEMP_TCP_PCB] != NULL) {
		out->pcb_avail =
		    (unsigned long)lwip_stats.memp[MEMP_TCP_PCB]->avail;
		out->pcb_err = lwip_stats.memp[MEMP_TCP_PCB]->err;
	}
	if (lwip_stats.memp[MEMP_PBUF_POOL] != NULL) {
		out->pbuf_avail =
		    (unsigned long)lwip_stats.memp[MEMP_PBUF_POOL]->avail;
		out->pbuf_err = lwip_stats.memp[MEMP_PBUF_POOL]->err;
	}
	if (lwip_stats.memp[MEMP_TCP_SEG] != NULL) {
		out->tcpseg_avail =
		    (unsigned long)lwip_stats.memp[MEMP_TCP_SEG]->avail;
		out->tcpseg_err = lwip_stats.memp[MEMP_TCP_SEG]->err;
	}
	out->ip_drop = lwip_stats.ip.drop;
	out->ip_chkerr = lwip_stats.ip.chkerr;
	out->link_drop = lwip_stats.link.drop;
	out->icmp_in = lwip_stats.icmp.recv;
	out->icmp_out = lwip_stats.icmp.xmit;
	out->icmp_drop = lwip_stats.icmp.drop;
	for (n = netif_list; n != NULL; n = n->next)
		i++;
	out->netif_n = i;
}

/*
 * The TCP sender's own view (T2 up-gap arm, 2026-12-13).  The uplink window
 * of the throughput case is sender-limited: the phase census shows
 * deq_frames == tcp_xmit while the USB OUT pipeline is only ~20% busy, so
 * "which wall holds the sender" cannot be answered from the USB counters.
 * This snapshot reads the active TCP PCBs under the lwIP core lock: cwnd and
 * snd_wnd price the window, snd_buf/snd_queuelen show how much the stack is
 * holding, nrtx/rterr separate loss from a pure ACK-clock/RTT limit.
 *
 * Observation only: no field is read by a data-path decision, and the caller
 * (a Normal-priority case task) takes the core lock for the duration of one
 * list walk, never from the tcpip thread or a critical section.
 */
int
lkpinetif_get_tcp_state(struct lkpinetif_tcp_state *out, unsigned max)
{
	struct tcp_pcb *pcb;
	unsigned n = 0;

	if (out == NULL || max == 0u)
		return -1;
	memset(out, 0, sizeof(*out) * max);
	LOCK_TCPIP_CORE();
	for (pcb = tcp_active_pcbs; pcb != NULL && n < max; pcb = pcb->next) {
		struct lkpinetif_tcp_state *s = &out[n];

		s->valid = 1;
		s->state = (int)pcb->state;
		s->local_port = pcb->local_port;
		s->remote_port = pcb->remote_port;
		s->cwnd = (unsigned long)pcb->cwnd;
		s->snd_wnd = (unsigned long)pcb->snd_wnd;
		s->snd_buf = (unsigned long)pcb->snd_buf;
		s->snd_queuelen = (unsigned long)pcb->snd_queuelen;
		s->mss = (unsigned long)pcb->mss;
		s->rttest = (unsigned long)pcb->rttest;
		s->nrtx = (unsigned long)pcb->nrtx;
		s->rterr = (unsigned long)lwip_stats.tcp.rterr;
		s->dupacks = (unsigned long)pcb->dupacks;
		s->flags = (unsigned long)pcb->flags;
		s->rcv_wnd = (unsigned long)pcb->rcv_wnd;
		n++;
	}
	UNLOCK_TCPIP_CORE();
	return (int)n;
}
