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
#include "linuxkpi_sdio.h"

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

	for (i = 0u; i < sizeof(g_phases) / sizeof(g_phases[0]); i++) {
		if (run_phase(i + 1u, &g_phases[i]) != 0)
			ok = 0;
	}
	WLOG_ALWAYS("wifi-8189: tput END ok=%d", ok);
	WLOG_ALWAYS("wifi-tput: END ok=%d reason=%s", ok, ok ? "phases" :
	    "phase");
	return ok ? 0 : -1;
}
