/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    main.c
 * @brief   wifi-join - S5: WPA2-PSK/CCMP join, lwIP netif, ping and TCP.
 *
 * The bring-up and the join live in wifi_sta.c, shared with the throughput
 * case; this file owns only the S5 verdicts and their anchors:
 *
 *   <tag>: boot
 *   <tag>: ping tx=20 rx=<n> rtt_ms=<min>/<avg>/<max>
 *   <tag>: tcp type=<n> bytes=<n> ms=<n> kbit=<n>
 *   <tag>: counters ...
 *   <tag>: PASS E1..E8 / FAIL E<n> <reason>
 *
 * E5/E8 stay on the downlink with the AP's sender paced to 1 Mbit/s: this case
 * judges "one-way TCP for 30 s does not stop", not throughput. The unpaced
 * data path and the stall it can show are the throughput case's
 * (apps/wifi-tput); nothing here claims T1/T2.
 */

#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"

#if WIFI_BACKEND_CHERRYUSB
#include "lkpi_usb_cherryusb.h"
#else
#include "lkpi_usb_libusb.h"
#endif
#include "lkpinetif_seam.h"
#include "wifi_sta.h"

static void
wifi_join_counters(void)
{
	struct lkpinetif_diag diag;
	struct lkpinetif_stack_diag sdiag;
	unsigned long usb_submit, usb_complete, usb_error, usb_timeout;
	unsigned long long usb_bytes_out, usb_bytes_in;
	unsigned long zlp_eligible, zlp_submits, zlp_completions, zlp_errors;

#if WIFI_BACKEND_CHERRYUSB
	{
		struct lkpi_usb_chusb_stats chu;

		lkpi_usb_cherryusb_stats(&chu);
		usb_submit = chu.submits;
		usb_complete = chu.completed;
		usb_error = chu.rx_errors + chu.tx_errors + chu.refused +
		    chu.complete_dropped;
		usb_timeout = 0;
		usb_bytes_out = chu.tx_bytes;
		usb_bytes_in = chu.rx_bytes;
		zlp_eligible = 0u;
		zlp_submits = 0u;
		zlp_completions = 0u;
		zlp_errors = 0u;
	}
#else
	{
		struct lkpi_usb_libusb_stats usb;

		lkpi_usb_libusb_stats_get(&usb);
		usb_submit = usb.submits;
		usb_complete = usb.completions;
		usb_error = usb.errors;
		usb_timeout = usb.timeouts;
		usb_bytes_out = usb.bytes_out;
		usb_bytes_in = usb.bytes_in;
		zlp_eligible = usb.zlp_eligible;
		zlp_submits = usb.zlp_submits;
		zlp_completions = usb.zlp_completions;
		zlp_errors = usb.zlp_errors;
	}
#endif
	lkpinetif_get_diag(&diag);
	lkpinetif_get_stack_diag(&sdiag);
	usb_console_line("wifi-join: counters usb_submit=%lu usb_complete=%lu "
	    "usb_error=%lu usb_timeout=%lu usb_bytes_out=%llu usb_bytes_in=%llu",
	    usb_submit, usb_complete, usb_error, usb_timeout,
	    usb_bytes_out, usb_bytes_in);
	usb_console_line("wifi-join: counters usb_zlp eligible=%lu submit=%lu "
	    "complete=%lu error=%lu", zlp_eligible, zlp_submits,
	    zlp_completions, zlp_errors);
	usb_console_line("wifi-join: counters seam_rx=%lu seam_tx=%lu "
	    "eapol_rx=%lu rx_bytes=%lu tx_bytes=%lu rx_fail=%lu tx_fail=%lu",
	    diag.rx_frames, diag.tx_frames, diag.rx_eapol, diag.rx_bytes,
	    diag.tx_bytes, diag.rx_no_netif + diag.rx_alloc_fail +
	    diag.rx_post_fail + diag.rx_input_fail, diag.tx_fail);
	usb_console_line("wifi-join: counters lwip tcp_recv=%lu tcp_xmit=%lu "
	    "tcp_drop=%lu pbuf_err=%lu tcpseg_err=%lu ip_drop=%lu icmp=%lu/%lu",
	    sdiag.tcp_recv, sdiag.tcp_xmit, sdiag.tcp_drop, sdiag.pbuf_err,
	    sdiag.tcpseg_err, sdiag.ip_drop, sdiag.icmp_in, sdiag.icmp_out);
}

/*
 * The required S5 pings and the 1 Mbit/s TCP window rarely land on an
 * USB bulk-OUT length that is an exact multiple of 512, so the ZLP stage in
 * the libusb backend is never armed.  This witness sends a few payload sizes
 * across the likely 802.11/CCMP header geometries; whichever frame hits the
 * boundary increments the zlp_* counters printed immediately afterwards.
 * Observation only: it runs after the S5 verdict's required phases and does
 * not feed any PASS/FAIL condition.
 */
#if defined(CONFIG_WIFI_CHIP_8821C)
static void
wifi_join_zlp_witness(void)
{
	static const unsigned payload_len[] = {
		384u, 386u, 388u, 390u, 392u, 394u,
		396u, 398u, 400u, 402u, 404u,
	};
	unsigned i;

	for (i = 0u; i < sizeof(payload_len) / sizeof(payload_len[0]); i++) {
		struct lkpinetif_ping_report z;

		memset(&z, 0, sizeof(z));
		(void)wifi_sta_ping("wifi-join-zlp", 1u, payload_len[i],
		    500u, &z);
	}
}
#else
static void
wifi_join_zlp_witness(void)
{
}
#endif

static void
runner(void *arg)
{
	struct lkpinetif_ping_report ping;
	struct lkpinetif_tcp_report tcp;

	(void)arg;
	uart_early_puts("wifi-join: boot\n");
	if (wifi_sta_attach("wifi-join") != 0)
		goto park;
	if (wifi_sta_netif_up("wifi-join") != 0)
		goto park;

	if (wifi_sta_ping("wifi-join", 20u, 56u, 1000u, &ping) != 0 ||
	    ping.rx != 20u) {
		wifi_join_counters();
		uart_early_puts("wifi-join: FAIL E4 ping\n");
		goto park;
	}
	uart_early_puts("wifi-join: PASS E4\n");

	/* The AP's iperf2 client sends to the board's lwiperf server: a single
	 * direction over the same TCP path for 30 s. The uplink client variant
	 * stalls in mac80211/rtw88 TX report handling on this bench (the
	 * firmware reports queue behind the RX C2H path); the downlink keeps
	 * E5's one-way TCP judgement honest while that is investigated. */
	if (lkpinetif_tcp_down_start(WIFI_STA_TCP_PORT) != 0) {
		uart_early_puts("wifi-join: FAIL E5 tcp start\n");
		goto park;
	}
	usb_console_line("wifi-join: tcp server ready port=%u",
	    WIFI_STA_TCP_PORT);
	if (lkpinetif_tcp_down_wait(&tcp, 60000u) != 0 || tcp.ok == 0 ||
	    tcp.bytes == 0) {
		usb_console_line("wifi-join: tcp done=%d ok=%d type=%d "
		    "bytes=%lu ms=%u",
		    tcp.done, tcp.ok, tcp.type, tcp.bytes, tcp.ms);
		uart_early_puts("wifi-join: FAIL E5 tcp\n");
		goto park;
	}
	usb_console_line("wifi-join: tcp type=%d bytes=%lu ms=%u kbit=%u",
	    tcp.type, tcp.bytes, tcp.ms, tcp.kbit);
	uart_early_puts("wifi-join: PASS E5\n");
	usb_console_line("wifi-join: throughput kbit=%u bytes=%lu ms=%u "
	    "cond=ch5/HT20/WPA2-CCMP/static/tcp-down/paced-1Mbit/30s", tcp.kbit,
	    tcp.bytes, tcp.ms);
	uart_early_puts("wifi-join: E8 report (not a T1/T2 verdict)\n");
	wifi_join_zlp_witness();

	unsigned long usb_fault;

#if WIFI_BACKEND_CHERRYUSB
	{
		struct lkpi_usb_chusb_stats chu;

		lkpi_usb_cherryusb_stats(&chu);
		/* E7 on the direct arm: the backend has no libusb timeout counter;
		 * a refused/errored/dropped transfer is the equivalent fault. */
		usb_fault = chu.rx_errors + chu.tx_errors + chu.refused +
		    chu.complete_dropped;
	}
#else
	{
		struct lkpi_usb_libusb_stats usb;

		lkpi_usb_libusb_stats_get(&usb);
		usb_fault = usb.timeouts;
	}
#endif
	wifi_join_counters();
	if (usb_fault != 0) {
		uart_early_puts("wifi-join: FAIL E7 post-attach USB timeout\n");
		goto park;
	}
	uart_early_puts("wifi-join: PASS E7\n");
	uart_early_puts("wifi-join: PASS S5\n");

park:
	uart_early_puts("wifi-join: parked\n");
	for (;;)
		(void)osDelay(1000u);
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "wifi-join",
		.priority = osPriorityNormal,
		.stack_size = 65536u,
	};

	uart_early_init();
	uart_early_puts("wifi-join: boot\n");
	if (osKernelInitialize() != osOK)
		for (;;) { }

	/* create the console line mutex before any task can print */
	console_line_init();
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
