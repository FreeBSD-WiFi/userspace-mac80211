/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    ap_tput_8189.c
 * @brief   RTL8189FTV AP six-phase throughput table (A4).
 *
 * The phase names and the `wifi-tput:` anchor grammar are the station case's;
 * only the board's role is reversed because the board is the AP:
 *   tcpdn*  AP -> client : board is the TCP client, Pi iperf2 server receives
 *   tcpup*  client -> AP : board is the TCP server, Pi iperf2 client sends
 * The host bench drives the peer from the phase anchors and the 8189 judge
 * maps direction by phase name (--dut-role ap); receiver-side bytes and
 * two-end agreement stay the same instrument.
 */

#include "wifi_8189.h"

#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "wifi_log.h"
#include "linuxkpi_sdio.h"
#include "cpu_freq.h"
#include "generic_timer.h"

enum {
	TPUT_DOWN = 0,	/* AP -> client */
	TPUT_UP,	/* client -> AP */
};

struct tput_phase {
	int		 kind;
	const char	*name;
	unsigned	 port;
	unsigned	 window_ms;
	unsigned	 arm_ms;
};

static const struct tput_phase g_phases[] = {
	/* Down: the board connects to the Pi iperf2 server; the bench starts
	 * the server on the begin anchor, so the board waits arm_ms first. */
	{ TPUT_DOWN, "tcpdn",  WIFI_8189_TCP_PORT + 0u, 30000u, 5000u },
	/* Up: the board arms its TCP server before printing the begin anchor;
	 * the Pi iperf2 client starts on the anchor. */
	{ TPUT_UP,   "tcpup",  WIFI_8189_TCP_PORT,      30000u, 0u },
	{ TPUT_DOWN, "tcpdn2", WIFI_8189_TCP_PORT + 1u, 30000u, 5000u },
	{ TPUT_UP,   "tcpup2", WIFI_8189_TCP_PORT,      30000u, 0u },
	{ TPUT_DOWN, "tcpdn3", WIFI_8189_TCP_PORT + 2u, 30000u, 5000u },
	{ TPUT_UP,   "tcpup3", WIFI_8189_TCP_PORT,      30000u, 0u },
};

#define TPUT_POLL_MS		50u
#define TPUT_SAMPLE_MS		1000u
#define TPUT_STALL_MS		5000u
#define TPUT_DOWN_GRACE_MS	15000u
#define TPUT_UP_GRACE_MS	15000u

/*
 * The AP tput profiles keep the same CPU OPP setting as rk3568-8189fs-tput;
 * the SCMI readback reports the request, so record the cycle-counter
 * measurement as well (the wifi-tput app's E0 shape).  This is observation
 * only: the app does not change the OPP.
 */
static int g_pmccntr_ok;

static inline uint64_t
ap_read_pmccntr(void)
{
	uint64_t v;

	__asm__ volatile("mrs %0, pmccntr_el0" : "=r"(v));
	return v;
}

static void
ap_pmccntr_init(void)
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
ap_spin_mhz_x100(uint32_t ms)
{
	uint64_t t0, want, c0, t1, c1, hz;

	if (!g_pmccntr_ok || gtimer_freq_get() == 0u)
		return 0u;
	t0 = gtimer_count_get();
	want = ((uint64_t)gtimer_freq_get() * ms) / 1000u;
	c0 = ap_read_pmccntr();
	while ((gtimer_count_get() - t0) < want) {
	}
	t1 = gtimer_count_get();
	c1 = ap_read_pmccntr();
	if (t1 == t0)
		return 0u;
	hz = ((c1 - c0) * (uint64_t)gtimer_freq_get()) / (t1 - t0);
	return (uint32_t)((hz * 100u) / 1000000u);
}

static unsigned long
progress_of(int kind)
{
	struct lkpinetif_stack_diag sd;

	memset(&sd, 0, sizeof(sd));
	lkpinetif_get_stack_diag(&sd);
	/* In the AP role tcpdn is the board sending (lwIP output) and tcpup is
	 * the board receiving (lwIP input); the station case is the mirror. */
	return kind == TPUT_DOWN ? sd.tcp_xmit : sd.tcp_recv;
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

static int
run_phase(unsigned n, const struct tput_phase *ph)
{
	const char *role = ph->kind == TPUT_DOWN ? "client" : "server";
	struct lkpinetif_tcp_report rep;
	unsigned waited = 0u, since_sample = 0u, last_progress_ms = 0u;
	unsigned stall_n = 0u, stall_max = 0u, stall_total = 0u;
	unsigned long progress, prev_progress;
	int in_stall = 0;
	int done = 0;
	int ok = 0;

	memset(&rep, 0, sizeof(rep));
	if (ph->kind == TPUT_DOWN) {
		/* Board is the TCP client to the Pi iperf2 server.  The bench
		 * starts its server on the begin anchor; arm_ms covers it. */
		WLOG_ALWAYS("wifi-tput: phase %u begin proto=tcp role=%s "
		    "port=%u window_ms=%u arm_ms=%u name=%s", n, role,
		    ph->port, ph->window_ms, ph->arm_ms, ph->name);
		(void)osDelay(ph->arm_ms);
		if (lkpinetif_tcp_up_window_start("192.168.99.2",
		    ph->port) != 0) {
			WLOG_ALWAYS("wifi-tput: phase %u done ok=0", n);
			return -1;
		}
	} else {
		/* Board is the TCP server; arm before printing the anchor so
		 * the peer client started on the anchor can connect. */
		if (lkpinetif_tcp_down_window_arm(ph->port) != 0) {
			WLOG_ALWAYS("wifi-tput: phase %u begin proto=tcp role=%s "
			    "port=%u window_ms=%u arm_ms=%u name=%s", n, role,
			    ph->port, ph->window_ms, ph->arm_ms, ph->name);
			WLOG_ALWAYS("wifi-tput: phase %u done ok=0", n);
			return -1;
		}
		WLOG_ALWAYS("wifi-tput: phase %u begin proto=tcp role=%s "
		    "port=%u window_ms=%u arm_ms=%u name=%s", n, role,
		    ph->port, ph->window_ms, ph->arm_ms, ph->name);
	}

	progress = prev_progress = progress_of(ph->kind);
	while (waited < ph->window_ms + (ph->kind == TPUT_DOWN ?
	    TPUT_DOWN_GRACE_MS : TPUT_UP_GRACE_MS)) {
		(void)osDelay(TPUT_POLL_MS);
		waited += TPUT_POLL_MS;
		since_sample += TPUT_POLL_MS;
		done = ph->kind == TPUT_DOWN ?
		    lkpinetif_tcp_up_window_poll(&rep) :
		    lkpinetif_tcp_down_window_poll(ph->port, &rep);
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
wifi_8189_ap_tput_run(const char *tag, struct wifi_8189_link *link)
{
	unsigned int i;
	int ok = 1;
	char mac[18];
	static const char hex[] = "0123456789abcdef";
	unsigned int j, k;

	if (tag == NULL || link == NULL)
		return -1;
	link->freq_mhz = (int)WIFI_8189_AP_FREQ_MHZ;
	ap_pmccntr_init();
	(void)cpu_freq_probe();
	WLOG_ALWAYS("wifi-ap: cpu boot_hz=%u readback_hz=%u mhz_x100=%u",
	    cpu_freq_get_hz(), cpu_freq_get_hz(), ap_spin_mhz_x100(100u));
	for (j = 0u, k = 0u; j < 6u; j++) {
		mac[k++] = hex[(link->mac[j] >> 4) & 0x0fu];
		mac[k++] = hex[link->mac[j] & 0x0fu];
		if (j != 5u)
			mac[k++] = ':';
	}
	mac[k] = '\0';
	WLOG_ALWAYS("wifi-8189: line=rtl8189fs ap-tput join done mac=%s "
	    "freq=%d", mac, link->freq_mhz);
	WLOG_ALWAYS("wifi-tput: join done mac=%s bssid=%s freq=%d",
	    mac, mac, link->freq_mhz);

	for (i = 0u; i < sizeof(g_phases) / sizeof(g_phases[0]); i++) {
		if (run_phase(i + 1u, &g_phases[i]) != 0)
			ok = 0;
	}
	WLOG_ALWAYS("wifi-8189: ap-tput END ok=%d", ok);
	WLOG_ALWAYS("wifi-tput: END ok=%d reason=%s", ok, ok ? "phases" :
	    "phase");
	return ok ? 0 : -1;
}
