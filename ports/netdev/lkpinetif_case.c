/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    lkpinetif_case.c
 * @brief   The stack's plain-C face over the wireless egress: bring the netif
 *          up with a static address, run an ICMP echo arm, and drive one
 *          lwiperf TCP uplink.
 *
 * This file is the lwIP side of the adapter (lwIP headers live here, never in
 * the GPL app), but its calls in and out are plain C: it implements the two
 * entries the external linux80211/net.h declares (lkpi_net_wlan_up,
 * lkpi_net_ping) and the app-only helpers declared in lkpinetif_seam.h. The
 * netif itself is assembled in lkpinetif_lwip.c.
 *
 * Shape taken from the reference line (project_linux_wcam/freewificam
 * third-party/lwip/ports/lkpinetif_case.c at pin 57a7fb13), trimmed to S5:
 * static address only, one ping arm, one TCP uplink. DHCP and the UDP/throughput
 * phases are not carried.
 */

#include <stddef.h>
#include <string.h>

#include "lwip/opt.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/raw.h"
#include "lwip/icmp.h"
#include "lwip/inet_chksum.h"
#include "lwip/ip4_addr.h"
#include "lwip/tcpip.h"
#include "lwip/sys.h"
#include "lwip/apps/lwiperf.h"

#include "os/cmsis2/cmsis2.h"

#include "linux80211/net.h"
#include "lkpinetif_seam.h"

/* The adapter's two halves meet here; lkpinetif_lwip.c defines these. */
err_t lkpinetif_add(struct netif *netif, const ip4_addr_t *ip,
    const ip4_addr_t *mask, const ip4_addr_t *gw);
void lkpinetif_start_static(struct netif *netif);

static struct netif g_netif;
static int g_stack_started;
static int g_net_up;

/* --- the TCP/IP thread ---------------------------------------------------- */

static osSemaphoreId_t g_stack_sem;

static void
net_stack_done(void *arg)
{
	(void)arg;
	(void)osSemaphoreRelease(g_stack_sem);
}

int
lkpinetif_net_init(void)
{
	if (g_stack_started)
		return 0;
	g_stack_sem = osSemaphoreNew(1u, 0u, NULL);
	if (g_stack_sem == NULL)
		return -1;
	tcpip_init(net_stack_done, NULL);
	if (osSemaphoreAcquire(g_stack_sem, 5000u) != osOK)
		return -1;
	g_stack_started = 1;
	return 0;
}

/* --- the netif ------------------------------------------------------------ */

int
lkpi_net_wlan_up(const char *ip, const char *mask, const char *gw,
    char mac[6])
{
	ip4_addr_t ipaddr, maskaddr, gwaddr;

	if (ip == NULL || mask == NULL)
		return -1;
	IP4_ADDR(&gwaddr, 0, 0, 0, 0);
	if (ip4addr_aton(ip, &ipaddr) == 0 ||
	    ip4addr_aton(mask, &maskaddr) == 0 ||
	    (gw != NULL && ip4addr_aton(gw, &gwaddr) == 0))
		return -1;
	if (lkpinetif_net_init() != 0)
		return -2;
	if (lkpinetif_bind("wlan0") != 0)
		return -3;
	if (lkpinetif_add(&g_netif, &ipaddr, &maskaddr, &gwaddr) != ERR_OK)
		return -4;

	LOCK_TCPIP_CORE();
	netif_set_default(&g_netif);
	UNLOCK_TCPIP_CORE();
	lkpinetif_start_static(&g_netif);

	if (mac != NULL) {
		if (lkpinetif_hwaddr((uint8_t *)mac) != 0)
			memset(mac, 0, 6);
	}
	g_net_up = 1;
	return 0;
}

int
lkpinetif_net_up(const char *ip, const char *mask, const char *gw, char mac[6])
{
	return lkpi_net_wlan_up(ip, mask, gw, mac);
}

/* --- raw ICMP echo -------------------------------------------------------- */

#define LKPINETIF_PING_ID	0x5a5aU
#define LKPINETIF_PING_MAX	64U

static struct raw_pcb *ping_pcb;
static ip_addr_t ping_dst;
static unsigned ping_tx;
static unsigned ping_rx;
static u32_t ping_sent_ms[LKPINETIF_PING_MAX];
static unsigned ping_rtt_n;
static u32_t ping_rtt_sum_ms;
static u32_t ping_rtt_min_ms;
static u32_t ping_rtt_max_ms;

static uint8_t
ping_recv(void *arg, struct raw_pcb *pcb, struct pbuf *p,
    const ip_addr_t *addr)
{
	struct icmp_echo_hdr *iecho;
	u32_t now;

	(void)arg;
	(void)pcb;
	(void)addr;
	/* lwIP's raw callback sees the IP header (raw_input() runs before
	 * ip4_input() strips it), unlike Linux's raw sockets. */
	if (p->len < IP_HLEN + sizeof(struct icmp_echo_hdr))
		goto keep;
	iecho = (struct icmp_echo_hdr *)((uint8_t *)p->payload + IP_HLEN);
	if (ICMPH_TYPE(iecho) != ICMP_ER ||
	    lwip_ntohs(iecho->id) != LKPINETIF_PING_ID)
		goto keep;
	if (ping_rx < LKPINETIF_PING_MAX) {
		unsigned seq = lwip_ntohs(iecho->seqno);

		now = sys_now();
		ping_rtt_n++;
		{
			u32_t d = now - ping_sent_ms[seq % LKPINETIF_PING_MAX];

			ping_rtt_sum_ms += d;
			if (ping_rtt_min_ms == 0u || d < ping_rtt_min_ms)
				ping_rtt_min_ms = d;
			if (d > ping_rtt_max_ms)
				ping_rtt_max_ms = d;
		}
	}
	ping_rx++;
	pbuf_free(p);
	return 1;
keep:
	return 0;
}

static void
ping_send(u16_t seq, unsigned payload_len)
{
	struct pbuf *p;
	struct icmp_echo_hdr *iecho;
	unsigned i;

	p = pbuf_alloc(PBUF_IP, (u16_t)(sizeof(struct icmp_echo_hdr) +
	    payload_len), PBUF_RAM);
	if (p == NULL)
		return;
	iecho = (struct icmp_echo_hdr *)p->payload;
	ICMPH_TYPE_SET(iecho, ICMP_ECHO);
	ICMPH_CODE_SET(iecho, 0);
	iecho->chksum = 0;
	iecho->id = PP_HTONS(LKPINETIF_PING_ID);
	iecho->seqno = lwip_htons(seq);
	for (i = 0; i < payload_len; i++) {
		((uint8_t *)p->payload + sizeof(struct icmp_echo_hdr))[i] =
		    (uint8_t)(0xa5u ^ (uint8_t)(seq + i));
	}
	iecho->chksum = inet_chksum(iecho, p->len);
	ping_sent_ms[seq % LKPINETIF_PING_MAX] = sys_now();
	if (raw_sendto(ping_pcb, p, &ping_dst) == ERR_OK)
		ping_tx++;
	pbuf_free(p);
}

int
lkpi_net_ping(const char *dst, unsigned count, unsigned payload_len,
    unsigned timeout_ms, unsigned *rx, unsigned *rtt_min_ms,
    unsigned *rtt_avg_ms, unsigned *rtt_max_ms)
{
	unsigned i;

	if (dst == NULL || count == 0u || count > 1000u)
		return -1;
	if (ip4addr_aton(dst, &ping_dst) == 0)
		return -1;

	LOCK_TCPIP_CORE();
	ping_pcb = raw_new(IP_PROTO_ICMP);
	if (ping_pcb != NULL)
		raw_recv(ping_pcb, ping_recv, NULL);
	UNLOCK_TCPIP_CORE();
	if (ping_pcb == NULL)
		return -1;

	/* Warm-up: one throwaway echo forces ARP resolution; the counted packets
	 * are not sent into an unresolved entry (lwIP drops them). */
	ping_send(0u, 8u);
	for (i = 0; i < 50u; i++)
		(void)osDelay(10u);

	ping_tx = 0u;
	ping_rx = 0u;
	ping_rtt_n = 0u;
	ping_rtt_sum_ms = 0u;
	ping_rtt_min_ms = 0u;
	ping_rtt_max_ms = 0u;

	for (i = 1u; i <= count; i++) {
		unsigned before = ping_rx;
		unsigned waited;

		LOCK_TCPIP_CORE();
		ping_send((u16_t)i, payload_len);
		UNLOCK_TCPIP_CORE();
		for (waited = 0u;
		     waited < timeout_ms && ping_rx == before;
		     waited += 10u)
			(void)osDelay(10u);
	}

	LOCK_TCPIP_CORE();
	raw_remove(ping_pcb);
	ping_pcb = NULL;
	UNLOCK_TCPIP_CORE();

	if (rx != NULL)
		*rx = ping_rx;
	if (rtt_min_ms != NULL)
		*rtt_min_ms = ping_rtt_min_ms;
	if (rtt_avg_ms != NULL)
		*rtt_avg_ms = ping_rtt_n != 0u ?
		    ping_rtt_sum_ms / ping_rtt_n : 0u;
	if (rtt_max_ms != NULL)
		*rtt_max_ms = ping_rtt_max_ms;
	return ping_rx == count ? 0 : -1;
}

int
lkpinetif_net_ping(const char *dst, unsigned count, unsigned payload_len,
    unsigned timeout_ms, struct lkpinetif_ping_report *out)
{
	unsigned rx = 0, mn = 0, avg = 0, mx = 0;
	int rc;

	if (out == NULL)
		return -1;
	memset(out, 0, sizeof(*out));
	rc = lkpi_net_ping(dst, count, payload_len, timeout_ms, &rx, &mn, &avg,
	    &mx);
	out->tx = count;
	out->rx = rx;
	out->rtt_min_ms = mn;
	out->rtt_avg_ms = avg;
	out->rtt_max_ms = mx;
	return rc;
}

/* --- one lwiperf TCP uplink ---------------------------------------------- */

static struct lkpinetif_tcp_report g_tcp;

static void
tcp_report(void *arg, enum lwiperf_report_type type,
    const ip_addr_t *local_addr, u16_t local_port,
    const ip_addr_t *remote_addr, u16_t remote_port, u32_t bytes,
    u32_t ms, u32_t kbit)
{
	(void)arg;
	(void)local_addr;
	(void)local_port;
	(void)remote_addr;
	(void)remote_port;
	g_tcp.done = 1;
	g_tcp.ok = (type == LWIPERF_TCP_DONE_CLIENT) ? 1 : 0;
	g_tcp.type = (int)type;
	g_tcp.bytes = (unsigned long)bytes;
	g_tcp.ms = (unsigned)ms;
	g_tcp.kbit = (unsigned)kbit;
}

int
lkpinetif_tcp_up_start(const char *peer, unsigned port)
{
	ip_addr_t addr;
	void *session;

	if (peer == NULL || port == 0u || port > 65535u)
		return -1;
	if (!ipaddr_aton(peer, &addr))
		return -1;
	memset(&g_tcp, 0, sizeof(g_tcp));
	LOCK_TCPIP_CORE();
	session = lwiperf_start_tcp_client(&addr, (u16_t)port, LWIPERF_CLIENT,
	    tcp_report, NULL);
	UNLOCK_TCPIP_CORE();
	return session != NULL ? 0 : -1;
}

int
lkpinetif_tcp_up_window_start(const char *peer, unsigned port)
{
	return lkpinetif_tcp_up_start(peer, port);
}

int
lkpinetif_tcp_up_window_poll(struct lkpinetif_tcp_report *out)
{
	if (out == NULL)
		return -1;
	*out = g_tcp;
	return g_tcp.done ? 0 : 1;
}

static struct lkpinetif_tcp_report g_tcp_down;
static int g_tcp_down_server;

static void
tcp_down_report(void *arg, enum lwiperf_report_type type,
    const ip_addr_t *local_addr, u16_t local_port,
    const ip_addr_t *remote_addr, u16_t remote_port, u32_t bytes,
    u32_t ms, u32_t kbit)
{
	(void)arg;
	(void)local_addr;
	(void)local_port;
	(void)remote_addr;
	(void)remote_port;
	g_tcp_down.done = 1;
	g_tcp_down.ok = (type == LWIPERF_TCP_DONE_SERVER) ? 1 : 0;
	g_tcp_down.type = (int)type;
	g_tcp_down.bytes = (unsigned long)bytes;
	g_tcp_down.ms = (unsigned)ms;
	g_tcp_down.kbit = (unsigned)kbit;
}

int
lkpinetif_tcp_down_server_start(unsigned port)
{
	ip_addr_t addr;
	void *session;

	if (g_tcp_down_server)
		return 0;
	if (port == 0u || port > 65535u)
		return -1;
	memset(&g_tcp_down, 0, sizeof(g_tcp_down));
	ip_addr_set_any(0, &addr);
	LOCK_TCPIP_CORE();
	session = lwiperf_start_tcp_server(&addr, (u16_t)port,
	    tcp_down_report, NULL);
	UNLOCK_TCPIP_CORE();
	if (session == NULL)
		return -1;
	g_tcp_down_server = 1;
	return 0;
}

int
lkpinetif_tcp_down_window_arm(void)
{
	if (!g_tcp_down_server)
		return -1;
	memset(&g_tcp_down, 0, sizeof(g_tcp_down));
	return 0;
}

int
lkpinetif_tcp_down_window_poll(struct lkpinetif_tcp_report *out)
{
	if (out == NULL)
		return -1;
	*out = g_tcp_down;
	return g_tcp_down.done ? 0 : 1;
}

int
lkpinetif_tcp_down_start(unsigned port)
{
	if (lkpinetif_tcp_down_server_start(port) != 0)
		return -1;
	return lkpinetif_tcp_down_window_arm();
}

int
lkpinetif_tcp_down_wait(struct lkpinetif_tcp_report *out, unsigned timeout_ms)
{
	unsigned waited = 0u;

	if (out == NULL)
		return -1;
	while (waited <= timeout_ms) {
		if (lkpinetif_tcp_down_window_poll(out) == 0)
			return 0;
		(void)osDelay(50u);
		waited += 50u;
	}
	(void)lkpinetif_tcp_down_window_poll(out);
	return 1;
}

int
lkpinetif_tcp_up_wait(struct lkpinetif_tcp_report *out, unsigned timeout_ms)
{
	unsigned waited = 0u;

	if (out == NULL)
		return -1;
	while (waited <= timeout_ms) {
		if (lkpinetif_tcp_up_window_poll(out) == 0)
			return 0;
		(void)osDelay(50u);
		waited += 50u;
	}
	(void)lkpinetif_tcp_up_window_poll(out);
	return 1;
}
