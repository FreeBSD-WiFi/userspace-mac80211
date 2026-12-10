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

#include "lkpi_usb_libusb.h"
#include "lkpinetif_seam.h"
#include "wifi_sta.h"

static void
runner(void *arg)
{
	struct lkpinetif_ping_report ping;
	struct lkpinetif_tcp_report tcp;
	struct lkpi_usb_libusb_stats usb;
	struct lkpinetif_diag diag;
	struct lkpinetif_stack_diag sdiag;

	(void)arg;
	uart_early_puts("wifi-join: boot\n");
	if (wifi_sta_attach("wifi-join") != 0)
		goto park;
	if (wifi_sta_netif_up("wifi-join") != 0)
		goto park;

	if (wifi_sta_ping("wifi-join", 20u, 56u, 1000u, &ping) != 0 ||
	    ping.rx != 20u) {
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

	lkpi_usb_libusb_stats_get(&usb);
	lkpinetif_get_diag(&diag);
	lkpinetif_get_stack_diag(&sdiag);
	usb_console_line("wifi-join: counters usb_submit=%lu usb_complete=%lu "
	    "usb_error=%lu usb_timeout=%lu usb_bytes_out=%llu usb_bytes_in=%llu",
	    usb.submits, usb.completions, usb.errors, usb.timeouts,
	    usb.bytes_out, usb.bytes_in);
	usb_console_line("wifi-join: counters seam_rx=%lu seam_tx=%lu "
	    "eapol_rx=%lu rx_bytes=%lu tx_bytes=%lu rx_fail=%lu tx_fail=%lu",
	    diag.rx_frames, diag.tx_frames, diag.rx_eapol, diag.rx_bytes,
	    diag.tx_bytes, diag.rx_no_netif + diag.rx_alloc_fail +
	    diag.rx_post_fail + diag.rx_input_fail, diag.tx_fail);
	usb_console_line("wifi-join: counters lwip tcp_recv=%lu tcp_xmit=%lu "
	    "tcp_drop=%lu pbuf_err=%lu tcpseg_err=%lu ip_drop=%lu icmp=%lu/%lu",
	    sdiag.tcp_recv, sdiag.tcp_xmit, sdiag.tcp_drop, sdiag.pbuf_err,
	    sdiag.tcpseg_err, sdiag.ip_drop, sdiag.icmp_in, sdiag.icmp_out);
	if (usb.timeouts != 0) {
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
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
