/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    tput_8189.c
 * @brief   The RTL8189FTV six-phase throughput case: three 30 s downlink and
 *          three 30 s uplink TCP windows, interleaved, after the WPA2 join.
 *
 * The phases, ports, window/arm times and the `wifi-tput:` begin/report/stall/
 * done/END anchor shapes are the same the existing throughput harness and
 * judge understand, so the board's numbers are read by the same instrument as
 * the 8822BU line; the 8189-specific gate (stability + same-chip Linux GT
 * ratio) is applied by the host-side 8189 extension, not by this case.
 *
 * The board is the TCP server for the downlink windows (a lwiperf listener;
 * the AP's iperf2 client connects to it) and the TCP client for the uplink
 * windows (lwiperf client to the AP's iperf2 server). A stall is a window in
 * which the receiver/sender progress stops for at least 5 s while the nominal
 * window is still open; it is printed so a missing report is not mistaken for
 * a clean window.
 */

#include "wifi_8189.h"

#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "wifi_log.h"
#include "generic_timer.h"
#include "cpu_freq.h"
#include "linux80211/rtl8189fs_view.h"
#include "linuxkpi_sdio.h"
#include "linuxkpi_core.h"

#ifndef WIFI_TCPOBS
#define WIFI_TCPOBS	0
#endif
#ifndef WIFI_KEEPALIVE
#define WIFI_KEEPALIVE	0
#endif

/*
 * Measurement scenario.  The throughput profile selects CPU_OPP_TOP
 * (WIFI_CPU_HZ), but this case never made the request, so the image ran at the
 * 816 MHz boot OPP while the Linux GT runs its cpufreq governor at up to
 * ~2 GHz.  Ask the firmware for the profile clock before radio work and report
 * all four numbers: what the boot OPP was, what was requested, what the
 * firmware reads back (the request, not the delivery), and the PMCCNTR-measured
 * clock.  A nonzero request the firmware refuses, or a measured clock below
 * the floor, fails the measurement arm.
 */
#ifndef WIFI_CPU_HZ
#define WIFI_CPU_HZ		0u
#endif
#ifndef WIFI_CPU_SPIN_MS
#define WIFI_CPU_SPIN_MS	50u
#endif
#ifndef WIFI_CPU_MIN_MHZ_X100
#define WIFI_CPU_MIN_MHZ_X100	150000u	/* 1.5 GHz, only for a nonzero request */
#endif

static int g_pmccntr_ok;

static inline uint64_t
read_pmccntr(void)
{
	uint64_t v;

	__asm__ volatile("mrs %0, pmccntr_el0" : "=r"(v));
	return v;
}

static void
pmccntr_init(void)
{
	uint64_t v = 0u;

	__asm__ volatile("mrs %0, pmcr_el0" : "=r"(v));
	v |= (1ull << 0) | (1ull << 2) | (1ull << 6);
	__asm__ volatile("msr pmcr_el0, %0" : : "r"(v));
	__asm__ volatile("msr pmcntenset_el0, %0" : : "r"(1ull << 31));
	__asm__ volatile("isb");
	__asm__ volatile("mrs %0, pmcr_el0" : "=r"(v));
	g_pmccntr_ok = ((v & 1ull) != 0ull) ? 1 : 0;
}

static uint32_t
spin_mhz_x100(uint32_t ms)
{
	uint64_t t0, want, c0, t1, c1, hz;

	if (!g_pmccntr_ok || gtimer_freq_get() == 0u)
		return 0u;
	t0 = gtimer_count_get();
	want = ((uint64_t)gtimer_freq_get() * ms) / 1000u;
	c0 = read_pmccntr();
	while ((gtimer_count_get() - t0) < want) {
	}
	t1 = gtimer_count_get();
	c1 = read_pmccntr();
	if (t1 == t0)
		return 0u;
	hz = ((c1 - c0) * (uint64_t)gtimer_freq_get()) / (t1 - t0);
	return (uint32_t)((hz * 100u) / 1000000u);
}

int
wifi_8189_cpu_setup(void)
{
	uint32_t boot_hz, readback_hz, mhz_x100;
	int probe, set_ret = -1, pass;

	pmccntr_init();
	probe = cpu_freq_probe();
	boot_hz = cpu_freq_get_hz();
	if (WIFI_CPU_HZ != 0u)
		set_ret = cpu_freq_set_hz(WIFI_CPU_HZ);
	readback_hz = cpu_freq_get_hz();
	mhz_x100 = spin_mhz_x100(WIFI_CPU_SPIN_MS);
	pass = readback_hz != 0u;
	if (WIFI_CPU_HZ != 0u &&
	    (set_ret != 0 || mhz_x100 < WIFI_CPU_MIN_MHZ_X100))
		pass = 0;
	WLOG_ALWAYS("wifi-tput: cpu boot_hz=%u req_hz=%u readback_hz=%u "
	    "mhz_x100=%u probe=%d set=%d pass=%d",
	    boot_hz, (unsigned)WIFI_CPU_HZ, readback_hz, mhz_x100,
	    probe, set_ret, pass);
	return pass ? 0 : -1;
}

enum {
	TPUT_DOWN = 0,
	TPUT_UP,
};

struct tput_phase {
	int		 kind;
	const char	*name;
	unsigned	 port;
	unsigned	 window_ms;
	unsigned	 arm_ms;
};

static const struct tput_phase g_phases[] = {
	{ TPUT_DOWN, "tcpdn",  WIFI_8189_TCP_PORT + 0u, 30000u, 0u },
	{ TPUT_UP,   "tcpup",  WIFI_8189_TCP_PORT,      30000u, 5000u },
	{ TPUT_DOWN, "tcpdn2", WIFI_8189_TCP_PORT + 1u, 30000u, 0u },
	{ TPUT_UP,   "tcpup2", WIFI_8189_TCP_PORT,      30000u, 5000u },
	{ TPUT_DOWN, "tcpdn3", WIFI_8189_TCP_PORT + 2u, 30000u, 0u },
	{ TPUT_UP,   "tcpup3", WIFI_8189_TCP_PORT,      30000u, 5000u },
};

#define TPUT_POLL_MS		50u
#define TPUT_SAMPLE_MS		1000u
#define TPUT_STALL_MS		5000u
#define TPUT_DOWN_GRACE_MS	15000u
#define TPUT_UP_GRACE_MS	15000u

static unsigned long
progress_of(int kind)
{
	struct lkpinetif_stack_diag sd;

	memset(&sd, 0, sizeof(sd));
	lkpinetif_get_stack_diag(&sd);
	/* Downlink: bytes the board's TCP stack received. Uplink: bytes the
	 * board's TCP stack handed to the interface. Both come from the same
	 * lwIP MIB the 8822BU throughput judge already knows. */
	return kind == TPUT_DOWN ? sd.tcp_recv : sd.tcp_xmit;
}

static void
tput_census(unsigned n)
{
	struct lkpinetif_diag d;
	struct lkpinetif_stack_diag sd;

	memset(&d, 0, sizeof(d));
	memset(&sd, 0, sizeof(sd));
	lkpinetif_get_diag(&d);
	lkpinetif_get_stack_diag(&sd);
	WLOG_ALWAYS("wifi-tput: phase %u census net rx_frames=%lu tx_frames=%lu "
	    "rx_bytes=%lu tx_bytes=%lu tx_fail=%lu tcp_recv=%lu tcp_xmit=%lu "
	    "tcp_drop=%lu pbuf_err=%lu ip_drop=%lu", n, d.rx_frames,
	    d.tx_frames, d.rx_bytes, d.tx_bytes, d.tx_fail, sd.tcp_recv,
	    sd.tcp_xmit, sd.tcp_drop, sd.pbuf_err, sd.ip_drop);
	{
		struct lkpi_sdio_stats st;
		struct lkpi_sdio_bus_info bi;

		memset(&st, 0, sizeof(st));
		memset(&bi, 0, sizeof(bi));
		lkpi_sdio_stats_get(&st);
		lkpi_sdio_bus_info_get(&bi);
		WLOG_ALWAYS("wifi-tput: phase %u census sdio io_direct=%u "
		    "io_extended=%u errors=%u pump_polls=%u clock=%u width=%u "
		    "blk=%u", n, st.io_direct, st.io_extended, st.errors,
		    st.pump_polls, bi.clock_hz, bi.bus_width, bi.blk_size);
	}
}

#if WIFI_TCPOBS
/*
 * Diagnostic observer (CONFIG_DIAG_TCP_OBSERVER, never in a delivery
 * profile): once every five seconds print the lwIP sender's own view and the
 * vendor driver's TX/rate/queue gauges.  The previous up-gap analysis could
 * tell the sender window, vendor queue depth/drops, hardware TX rate and RX
 * drops apart only with these fields; reading them changes no data-path
 * decision.  The console cost is bounded (four lines per five seconds).
 */
static void
tput_observe(unsigned phase, const char *name, unsigned waited_ms)
{
	struct lkpinetif_tcp_state st[2];
	struct lkpinetif_diag net;
	struct lkpinetif_stack_diag sd;
	struct rtl8189f_diag drv;
	struct lkpi_timer_stats tim;
	int cnt, i;

	cnt = lkpinetif_get_tcp_state(st, 2u);
	memset(&net, 0, sizeof(net));
	memset(&sd, 0, sizeof(sd));
	memset(&drv, 0, sizeof(drv));
	memset(&tim, 0, sizeof(tim));
	lkpinetif_get_diag(&net);
	lkpinetif_get_stack_diag(&sd);
	(void)lkpi_rtl8189fs_diag_get(&drv);
	lkpi_timer_stats_get(&tim);
	WLOG_ALWAYS("wifi-tput: obs phase=%u name=%s t_ms=%u tcp_n=%d "
	    "net_rx=%lu net_tx=%lu net_fail=%lu net_txb=%lu "
	    "tcp_routeerr=%lu tcp_retrans=%lu tcp_memerr=%lu tcp_drop=%lu "
	    "pbuf_err=%lu",
	    phase, name, waited_ms, cnt, net.rx_frames, net.tx_frames,
	    net.tx_fail, net.tx_bytes, sd.tcp_rterr, sd.tcp_retrans,
	    sd.tcp_memerr, sd.tcp_drop, sd.pbuf_err);
	for (i = 0; i < cnt && i < 2; i++) {
		if (!st[i].valid)
			continue;
		WLOG_ALWAYS("wifi-tput: obs phase=%u t_ms=%u tcp i=%d state=%d "
		    "cwnd=%lu snd_wnd=%lu snd_buf=%lu sndq=%lu mss=%lu "
		    "nrtx=%lu rterr=%lu dupacks=%lu flags=0x%lx",
		    phase, waited_ms, i, st[i].state, st[i].cwnd,
		    st[i].snd_wnd, st[i].snd_buf, st[i].snd_queuelen,
		    st[i].mss, st[i].nrtx, st[i].rterr, st[i].dupacks,
		    st[i].flags);
	}
	WLOG_ALWAYS("wifi-tput: obs phase=%u t_ms=%u drv valid=%u "
	    "tx_drop=%lu tx_pkts=%lu tx_bytes=%lu txframe_free=%u "
	    "txbuf_free=%u tx_oqt_free=%u tx_oqt_max=%u "
	    "pg=%u/%u/%u/%u", phase, waited_ms, drv.valid, drv.tx_drop,
	    drv.tx_pkts, drv.tx_bytes, drv.txframe_free, drv.txbuf_free,
	    drv.tx_oqt_free, drv.tx_oqt_max, drv.tx_pg_hi, drv.tx_pg_mid,
	    drv.tx_pg_lo, drv.tx_pg_pub);
	/* Vendor RX side (existing rtl8189f_diag fields): where the frame is
	 * counted and whether the RX frame/buffer pool is exhausted at the
	 * high-throughput stall.  recvbuf_free is the driver's init-time
	 * count (not live); recvfree is the live free recvframe count. */
	WLOG_ALWAYS("wifi-tput: obs phase=%u t_ms=%u rxvend "
	    "recvfree=%u recvbuf_free=%u rxfifo=%u "
	    "rx_vpkts=%u rx_vbytes=%u crc=%u icv=%u dbgdrop=%u",
	    phase, waited_ms, drv.recv_free, drv.recvbuf_free, drv.rx_fifo,
	    drv.rx_pkts, drv.rx_bytes, drv.rx_crc_err, drv.rx_icv_err,
	    drv.rx_dbg_drop);
	/* The AP-peer RX A-MPDU reorder window and the KPI timer daemon:
	 * a lost/blocked reorder window holds the TCP ACKs at the vendor RX
	 * before lwIP; the timer counters separate "timer not firing" from
	 * "timer firing but the window not advancing". */
	WLOG_ALWAYS("wifi-tput: obs phase=%u t_ms=%u reorder "
	    "en_mask=0x%x pend_tid0=%u pend_total=%u ind=%u wsize=%u "
	    "wend=%u wait=%u timer_mods=%u timer_modfail=%u timer_fires=%u",
	    phase, waited_ms, drv.peer_reorder_enable_mask,
	    drv.peer_reorder_pending_tid0, drv.peer_reorder_pending_total,
	    drv.peer_reorder_indicate_seq, drv.peer_reorder_wsize_b,
	    drv.peer_reorder_wend_b, drv.peer_reorder_waiting,
	    tim.mods, tim.mod_fail, tim.fires);
	WLOG_ALWAYS("wifi-tput: obs phase=%u t_ms=%u ld txok=%u rxok=%u "
	    "busy=%u hbusy_tx=%u rx_drop=%u ampdu_drop=%u ampdu_loss=%u "
	    "forced=%u win_shift=%u", phase, waited_ms, drv.ld_num_tx_ok,
	    drv.ld_num_rx_ok, drv.b_busy_traffic, drv.b_higher_busy_tx,
	    drv.rx_drops, drv.rx_dbg_ampdu_drop, drv.rx_dbg_ampdu_loss,
	    drv.rx_dbg_ampdu_forced, drv.rx_dbg_ampdu_win_shift);
	WLOG_ALWAYS("wifi-tput: obs phase=%u t_ms=%u peer=%u tx_rate=%u "
	    "rx_rate=%u tx_bw=%u retry=%u sgi=%u rate_id=%u "
	    "hisr=0x%x himr=0x%x", phase, waited_ms, drv.peer_valid,
	    drv.peer_curr_tx_rate, drv.peer_curr_rx_rate,
	    drv.peer_curr_tx_bw, drv.peer_curr_retry_ratio, drv.peer_sgi,
	    drv.peer_rate_id, drv.sdio_hisr, drv.sdio_himr);
}
#endif /* WIFI_TCPOBS */

#if WIFI_TCPOBS || WIFI_KEEPALIVE
/*
 * The loaded RTT, measured on the same air path with one ICMP echo per second
 * (56 B: far below the datapath load).  The 8822BU up-gap study used the same
 * probe; a 5 s window aligns with the observer's 5 s prints.  A timeout is
 * counted as loss, not dropped, so a starved ACK path shows up here too.
 */
#define TPUT_RTT_WIN_MS	5000u

static void
tput_rtt_task(void *arg)
{
	struct lkpinetif_ping_report rep;
	unsigned long n = 0ul, loss = 0ul, min_ms = 0ul, max_ms = 0ul;
	unsigned long sum_ms = 0ul;

	(void)arg;
	for (;;) {
		int rc;

		memset(&rep, 0, sizeof(rep));
		rc = lkpinetif_net_ping(WIFI_8189_AP_IP, 1u, 56u, 900u, &rep);
		if (rc == 0 && rep.rx == 1u) {
			if (n == 0ul || rep.rtt_min_ms < min_ms)
				min_ms = rep.rtt_min_ms;
			if (rep.rtt_max_ms > max_ms)
				max_ms = rep.rtt_max_ms;
			sum_ms += rep.rtt_avg_ms;
			n++;
		} else {
			loss++;
		}
		if ((n + loss) != 0ul &&
		    (n + loss) % (TPUT_RTT_WIN_MS / 1000u) == 0u) {
			WLOG_ALWAYS("wifi-tput: obs rtt win n=%lu loss=%lu "
			    "min_ms=%lu avg_ms=%lu max_ms=%lu", n, loss,
			    min_ms, n != 0ul ? sum_ms / n : 0ul, max_ms);
			n = 0ul;
			loss = 0ul;
			min_ms = 0ul;
			max_ms = 0ul;
			sum_ms = 0ul;
		}
		(void)osDelay(1000u);
	}
}
#endif /* WIFI_TCPOBS || WIFI_KEEPALIVE */

static int
run_phase(unsigned n, const struct tput_phase *ph)
{
	const char *role = ph->kind == TPUT_DOWN ? "server" : "client";
	struct lkpinetif_tcp_report rep;
	unsigned waited = 0u, since_sample = 0u, last_progress_ms = 0u;
	unsigned stall_n = 0u, stall_max = 0u, stall_total = 0u;
	unsigned long progress, prev_progress;
	int in_stall = 0;
	int done = 0;
	int ok = 0;

	memset(&rep, 0, sizeof(rep));

	if (ph->kind == TPUT_DOWN) {
		if (lkpinetif_tcp_down_window_arm(ph->port) != 0) {
			WLOG_ALWAYS("wifi-tput: phase %u begin proto=tcp role=%s "
			    "port=%u window_ms=%u arm_ms=%u name=%s",
			    n, role, ph->port, ph->window_ms, ph->arm_ms, ph->name);
			WLOG_ALWAYS("wifi-tput: phase %u done ok=0", n);
			return -1;
		}
	} else {
		/* The host starts its iperf2 server on the begin anchor; the
		 * arm_ms settle lets the peer be listening before the board
		 * connects. */
		WLOG_ALWAYS("wifi-tput: phase %u begin proto=tcp role=%s "
		    "port=%u window_ms=%u arm_ms=%u name=%s",
		    n, role, ph->port, ph->window_ms, ph->arm_ms, ph->name);
		(void)osDelay(ph->arm_ms);
		if (lkpinetif_tcp_up_window_start(WIFI_8189_AP_IP,
		    ph->port) != 0) {
			WLOG_ALWAYS("wifi-tput: phase %u done ok=0", n);
			return -1;
		}
	}
	if (ph->kind == TPUT_DOWN) {
		WLOG_ALWAYS("wifi-tput: phase %u begin proto=tcp role=%s "
		    "port=%u window_ms=%u arm_ms=%u name=%s",
		    n, role, ph->port, ph->window_ms, ph->arm_ms, ph->name);
	}

	progress = prev_progress = progress_of(ph->kind);
	while (waited < ph->window_ms + (ph->kind == TPUT_DOWN ?
	    TPUT_DOWN_GRACE_MS : TPUT_UP_GRACE_MS)) {
		(void)osDelay(TPUT_POLL_MS);
		waited += TPUT_POLL_MS;
		since_sample += TPUT_POLL_MS;
		done = ph->kind == TPUT_DOWN ?
		    lkpinetif_tcp_down_window_poll(ph->port, &rep) :
		    lkpinetif_tcp_up_window_poll(&rep);
		if (done == 0)
			break;
		if (since_sample >= TPUT_SAMPLE_MS) {
			since_sample = 0u;
			progress = progress_of(ph->kind);
			if (progress != prev_progress) {
				prev_progress = progress;
				last_progress_ms = waited;
				in_stall = 0;
			} else if (waited <= ph->window_ms &&
			    waited - last_progress_ms >= TPUT_STALL_MS &&
			    !in_stall) {
				unsigned dur = waited - last_progress_ms;

				in_stall = 1;
				stall_n++;
				stall_total += dur;
				if (dur > stall_max)
					stall_max = dur;
			}
		}
#if WIFI_TCPOBS
		if (waited % 5000u == 0u)
			tput_observe(n, ph->name, waited);
#endif
	}

	WLOG_ALWAYS("wifi-tput: phase %u stall n=%u max_ms=%u total_ms=%u "
	    "frontier=%s", n, stall_n, stall_max, stall_total,
	    in_stall ? "stalled" : "ok");
	if (done == 0 && rep.done != 0) {
		WLOG_ALWAYS("wifi-tput: phase %u report bytes=%lu ms=%u "
		    "kbit=%u type=%d", n, rep.bytes, rep.ms, rep.kbit, rep.type);
		ok = rep.ok != 0 && rep.bytes > 0u;
	} else {
		WLOG_ALWAYS("wifi-tput: phase %u report bytes=0 ms=0 kbit=0 "
		    "type=-1", n);
		ok = 0;
	}
	tput_census(n);
	WLOG_ALWAYS("wifi-tput: phase %u done ok=%d", n, ok ? 1 : 0);
	return ok ? 0 : -1;
}

int
wifi_8189_tput_run(const char *tag, struct wifi_8189_link *link)
{
	unsigned int i;
	int ok = 1;
	char mac[18];
	char bssid[18];
	static const char hex[] = "0123456789abcdef";
	unsigned int j, k;

	if (tag == NULL || link == NULL)
		return -1;
	for (j = 0u, k = 0u; j < 6u; j++) {
		mac[k++] = hex[(link->mac[j] >> 4) & 0x0fu];
		mac[k++] = hex[link->mac[j] & 0x0fu];
		if (j != 5u)
			mac[k++] = ':';
	}
	mac[k] = '\0';
	for (j = 0u, k = 0u; j < 6u; j++) {
		bssid[k++] = hex[(link->bssid[j] >> 4) & 0x0fu];
		bssid[k++] = hex[link->bssid[j] & 0x0fu];
		if (j != 5u)
			bssid[k++] = ':';
	}
	bssid[k] = '\0';
	WLOG_ALWAYS("%s: line=rtl8189fs tput join done mac=%s bssid=%s freq=%d",
	    tag, mac, bssid, link->freq_mhz);
	/* The existing throughput harness and judge key on this anchor shape. */
	WLOG_ALWAYS("wifi-tput: join done mac=%s bssid=%s freq=%d",
	    mac, bssid, link->freq_mhz);

#if WIFI_TCPOBS || WIFI_KEEPALIVE
	{
		const osThreadAttr_t rtt_attr = {
			.name = "tput-rtt",
			.priority = osPriorityLow,
			.stack_size = 4096u,
		};

		(void)osThreadNew(tput_rtt_task, NULL, &rtt_attr);
	}
#endif

	for (i = 0u; i < sizeof(g_phases) / sizeof(g_phases[0]); i++) {
		if (run_phase(i + 1u, &g_phases[i]) != 0)
			ok = 0;
	}
	WLOG_ALWAYS("wifi-8189: tput END ok=%d", ok);
	WLOG_ALWAYS("wifi-tput: END ok=%d reason=%s", ok, ok ? "phases" :
	    "phase");
	return ok ? 0 : -1;
}
