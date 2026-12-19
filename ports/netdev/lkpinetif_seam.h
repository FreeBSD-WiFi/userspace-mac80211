/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    lkpinetif_seam.h
 * @brief   The lwIP-free half of the wireless netdev presentation layer.
 *
 * The two sides of this adapter live in different header worlds: the netdev
 * side sees the Linux compatibility face (struct net_device, struct sk_buff),
 * the stack side sees lwIP's headers. Those worlds disagree about names they
 * both own, so no translation unit includes both. This header names the calls
 * that cross, with plain C types only; each side implements its own half:
 *
 *   ports/netdev/lkpinetif.c       netdev half (Linux world)
 *   ports/netdev/lkpinetif_lwip.c  lwIP half
 *   ports/netdev/lkpinetif_case.c  the stack's plain-C face for the app
 *
 * Shape taken from the reference line (project_linux_wcam/freewificam
 * third-party/lwip/ports/lkpinetif_seam.h at pin 57a7fb13), trimmed to what the
 * S5 join/ping image uses: no census timing, no throughput phases.
 *
 * @design adapter split at the world boundary. The GPL app owns the control
 *         plane and the WPA2 state machine; it calls the case face below and
 *         never sees lwIP or struct net_device. The netdev half owns the
 *         skb-to-frame conversion and the EAPOL split; the lwIP half owns
 *         pbuf/netif assembly. Every function here is one of those crossings.
 */

#ifndef LKPINETIF_SEAM_H
#define LKPINETIF_SEAM_H

#include <stddef.h>
#include <stdint.h>

/* --- netdev half (lkpinetif.c) ------------------------------------------- */

/* Bind the adapter to the interface the driver registered. The wireless
 * netdev keeps mac80211's default name "wlan0" in this image. Returns 0 on
 * success, -ENODEV when the name is unknown. */
int lkpinetif_bind(const char *ifname);

/* The interface's hardware address (driver/efuse value). 0 on success. */
int lkpinetif_hwaddr(uint8_t addr[6]);

/* Hand one whole Ethernet frame to the driver's transmit entry - the path
 * lwIP's linkoutput takes and the path the supplicant's EAPOL takes. The
 * netdev owns the frame once the entry returns. 0 when the driver took it; a
 * negative errno otherwise. -ENOMEM means no skb was available and the frame
 * was not consumed (a caller may back off and retry); other errors mean the
 * frame was dropped. */
int lkpinetif_tx_frame(const uint8_t *frame, size_t len);

/* The supplicant's EAPOL receive: called with the source address and the
 * 802.1X PDU (no Ethernet header) of every EAPOL frame the interface
 * receives. Runs in the mac80211 receive context: the sink must copy and
 * return, never block. */
void lkpinetif_set_eapol_sink(void (*fn)(const uint8_t src[6],
    const uint8_t *pdu, size_t len, void *arg), void *arg);

/* The adapter's own counters, copied out so the app can print them. */
struct lkpinetif_diag {
	unsigned long rx_frames;	/* frames the netdev face handed over */
	unsigned long rx_foreign;	/* another interface's frames */
	unsigned long rx_eapol;		/* handed to the EAPOL sink */
	unsigned long rx_arp_req;
	unsigned long rx_arp_rep;
	unsigned long rx_ip;
	unsigned long rx_other;
	unsigned long rx_no_netif;	/* arrived before the netif was added */
	unsigned long rx_input_fail;
	unsigned long rx_alloc_fail;
	unsigned long rx_post_fail;
	unsigned long tx_frames;
	unsigned long tx_fail;
	unsigned long rx_bytes;
	unsigned long tx_bytes;
	unsigned long eapol_sink_null;
};

void lkpinetif_get_diag(struct lkpinetif_diag *out);

/* --- lwIP half (lkpinetif_lwip.c) ---------------------------------------- */

/* Deliver one whole Ethernet frame to the stack. Returns 0 when the stack
 * took it, -1 when no interface has been assembled yet, -2 when a pbuf could
 * not be allocated, -3 when the stack refused the handoff. */
int lkpinetif_deliver(const uint8_t *frame, size_t len);

/* The stack's own counters (lwIP MIB), as plain integers. */
struct lkpinetif_stack_diag {
	unsigned long tcp_recv, tcp_xmit, tcp_drop, tcp_memerr, tcp_rterr;
	unsigned long tcp_retrans;	/* MIB2 tcpretranssegs (MIB2_STATS=1) */
	unsigned long pcb_avail, pcb_err;
	unsigned long pbuf_avail, pbuf_err;
	unsigned long tcpseg_avail, tcpseg_err;
	unsigned long ip_drop, ip_chkerr, link_drop;
	unsigned long icmp_in, icmp_out, icmp_drop;
	unsigned long netif_n;
};

void lkpinetif_get_stack_diag(struct lkpinetif_stack_diag *out);

/* The TCP sender's own view (T2 up-gap arm, 2026-12-13; 8189 TX-gap arm,
 * 2026-12-17).  The throughput case's uplink window is sender-limited, not
 * driver-limited, so the classifier needs the sender's own state.
 * cwnd/snd_wnd answer "window or ACK clock", snd_queuelen answers "the stack
 * is holding frames", mss gives the window's unit.  Observation only; no
 * field feeds a data-path decision.
 *
 * Loss accounting caveats (2026-12-17): pcb->nrtx is reset to 0 on every new
 * ACK (lwIP core/tcp_in.c), and lwip_stats.tcp.rterr is a routing-error
 * counter, not an RTO counter.  Use the cumulative MIB2 retransmission
 * counter in lkpinetif_stack_diag.tcp_retrans and the ping RTT window for
 * loss/RTT evidence; nrtx/rterr here are snapshots only. */
struct lkpinetif_tcp_state {
	int		valid;
	int		state;		/* lwIP tcp_state (ESTABLISHED = 4) */
	unsigned	local_port;
	unsigned	remote_port;
	unsigned long	cwnd;		/* bytes */
	unsigned long	snd_wnd;	/* peer's advertised window, bytes */
	unsigned long	snd_buf;	/* send window still available */
	unsigned long	snd_queuelen;	/* queued segments */
	unsigned long	mss;
	unsigned long	rttest;		/* last-RTT-timestamp ticks, not an RTT */
	unsigned long	nrtx;		/* retransmits on this pcb (resets on ACK) */
	unsigned long	rterr;		/* stats.tcp routing-error MIB */
	unsigned long	dupacks;	/* duplicate ACK count */
	unsigned long	flags;		/* lwIP tcpflags_t (TF_INFR/TF_RTO) */
	unsigned long	rcv_wnd;
};

/* Fill up to `max` active PCBs; returns the number filled, negative on a
 * caller error.  Takes the lwIP core lock (LWIP_TCPIP_CORE_LOCKING=1), so it
 * must not be called from the tcpip thread itself. */
int lkpinetif_get_tcp_state(struct lkpinetif_tcp_state *out, unsigned max);

/* --- case face (lkpinetif_case.c), called from the GPL app -------------- */

/* Start lwIP's TCP/IP thread once. Returns 0 when it is running. */
int lkpinetif_net_init(void);

/* Bring the wireless netif up with a static address. Wraps the external
 * linux80211/net.h contract (lkpi_net_wlan_up / lkpi_net_ping are implemented
 * in lkpinetif_case.c with those exact names); this copy exists so the app's
 * own header does not need the Linux face. */
int lkpinetif_net_up(const char *ip, const char *mask, const char *gw,
    char mac[6]);

struct lkpinetif_ping_report {
	unsigned tx;
	unsigned rx;
	unsigned rtt_min_ms;
	unsigned rtt_avg_ms;
	unsigned rtt_max_ms;
};

int lkpinetif_net_ping(const char *dst, unsigned count, unsigned payload_len,
    unsigned timeout_ms, struct lkpinetif_ping_report *out);
/* The idle arm's span: the same ping stream with a fixed send-to-send gap, so
 * count/gap map directly onto "600 packets over 120 s" (T3.1: 1800 over 30
 * min).  The back-to-back contract above stays unchanged. */
int lkpinetif_net_ping_gap(const char *dst, unsigned count, unsigned payload_len,
    unsigned timeout_ms, unsigned gap_ms,
    struct lkpinetif_ping_report *out);

/* lwiperf TCP uplink (the board is the sender). Start returns 0 when the
 * session is armed; wait returns 0 when the report arrived, 1 on timeout. */
struct lkpinetif_tcp_report {
	int done;
	int ok;
	int type;		/* lwiperf_report_type of the final callback */
	unsigned long bytes;
	unsigned ms;
	unsigned kbit;
};

int lkpinetif_tcp_up_start(const char *peer, unsigned port);
int lkpinetif_tcp_up_wait(struct lkpinetif_tcp_report *out,
    unsigned timeout_ms);

/* lwiperf TCP server: the AP's iperf client sends to the board (downlink). */
int lkpinetif_tcp_down_start(unsigned port);
int lkpinetif_tcp_down_wait(struct lkpinetif_tcp_report *out,
    unsigned timeout_ms);

/*
 * Windowed variants for the throughput case. The phase runner samples the
 * four-layer counters once a second while a window runs, so it cannot block
 * inside this layer: arm a window, poll its report, and stop when it says
 * done. The downlink server is started once per boot; a window only arms a
 * fresh report (the lwiperf listener survives a session, which is what makes
 * three consecutive downlink windows possible in one boot). Poll returns 0
 * when the window's report has arrived, 1 while still pending, and a negative
 * value on a caller error.
 */
int lkpinetif_tcp_down_server_start(unsigned port);
int lkpinetif_tcp_down_window_arm(unsigned port);
int lkpinetif_tcp_down_window_poll(unsigned port,
    struct lkpinetif_tcp_report *out);
int lkpinetif_tcp_up_window_start(const char *peer, unsigned port);
int lkpinetif_tcp_up_window_poll(struct lkpinetif_tcp_report *out);

#endif /* LKPINETIF_SEAM_H */
