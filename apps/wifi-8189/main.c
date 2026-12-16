/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    main.c
 * @brief   wifi-8189 - RTL8189FTV SDIO station and throughput image.
 *
 * One image runs one case, selected by the profile's generated config:
 *   CASE_8189_SDIO       M1/M2: card, rtl8189fs probe/firmware, wiphy/netdev/MAC
 *   CASE_8189_STA        M3: scan, open join through nl80211, lwIP ping
 *   CASE_8189_STA_WPA2   WPA2-PSK/CCMP station via the NXP supplicant
 *   CASE_8189_TPUT       WPA2 station plus the six 30 s TCP windows
 *
 * The case owns only its verdicts and anchors; the attach, join, netif, ping
 * and phase machinery live in wifi_8189.c / tput_8189.c and are shared by the
 * throughput case.  All console output follows the existing wifi_log line
 * sink, so timestamps and the host-side anchor scan read this image the same
 * way they read the rtw88 line.
 */

#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"

#include "wifi_log.h"
#include "wifi_8189.h"

static const char *const g_tag = "wifi-8189";

static void
park(void)
{
	for (;;)
		(void)osDelay(1000u);
}

static void
runner(void *arg)
{
	struct wifi_8189_link link;
	struct lkpinetif_ping_report ping;
	int rc;

	(void)arg;
	memset(&link, 0, sizeof(link));

#ifdef CONFIG_CASE_8189_SDIO
	/* Attach evidence keeps the driver's info log level: the firmware and
	 * chip-version lines are the gate's own identity evidence. */
	rc = wifi_8189_attach(g_tag, &link, 1);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL ATTACH", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: PASS ATTACH", g_tag);
	park();
#elif defined(CONFIG_CASE_8189_STA)
	rc = wifi_8189_attach(g_tag, &link, 0);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL ATTACH", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: PASS ATTACH", g_tag);
	rc = wifi_8189_open_join(g_tag, &link);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL ASSOCIATION", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: PASS ASSOCIATION", g_tag);
	rc = wifi_8189_netif_up(g_tag, &link);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL NETIF", g_tag);
		park();
	}
	if (wifi_8189_ping(g_tag, 20u, 56u, &ping) != 0) {
		WLOG_ALWAYS("%s: FAIL PING_SMALL", g_tag);
		park();
	}
	if (wifi_8189_ping(g_tag, 20u, 1400u, &ping) != 0) {
		WLOG_ALWAYS("%s: FAIL PING_LARGE", g_tag);
		park();
	}
	/* The AP->board witness runs in this window (the host pings the station
	 * while the window is open); the board's own counters are printed at its
	 * close. */
	wifi_8189_peer_window(g_tag, 6000u);
	wifi_8189_diag(g_tag);
	WLOG_ALWAYS("%s: PASS M3", g_tag);
	park();
#elif defined(CONFIG_CASE_8189_STA_WPA2)
	rc = wifi_8189_attach(g_tag, &link, 0);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL ATTACH", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: PASS ATTACH", g_tag);
	rc = wifi_8189_netif_up(g_tag, &link);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL NETIF", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: security wpa2=1 ssid=%s", g_tag, WIFI_8189_AP_SSID);
	rc = wifi_8189_wpa2_join(g_tag, &link);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL ASSOCIATION", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: PASS ASSOCIATION", g_tag);
	if (wifi_8189_ping(g_tag, 20u, 56u, &ping) != 0) {
		WLOG_ALWAYS("%s: FAIL PING_SMALL", g_tag);
		park();
	}
	if (wifi_8189_ping(g_tag, 20u, 1400u, &ping) != 0) {
		WLOG_ALWAYS("%s: FAIL PING_LARGE", g_tag);
		park();
	}
	wifi_8189_peer_window(g_tag, 6000u);
	wifi_8189_diag(g_tag);
	WLOG_ALWAYS("%s: PASS WPA2", g_tag);
	park();
#elif defined(CONFIG_CASE_8189_TPUT)
	if (wifi_8189_cpu_setup() != 0) {
		WLOG_ALWAYS("wifi-tput: END ok=0 reason=cpu");
		park();
	}
	rc = wifi_8189_attach(g_tag, &link, 0);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL ATTACH", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: PASS ATTACH", g_tag);
	rc = wifi_8189_netif_up(g_tag, &link);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL NETIF", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: security wpa2=1 ssid=%s", g_tag, WIFI_8189_AP_SSID);
	rc = wifi_8189_wpa2_join(g_tag, &link);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL ASSOCIATION", g_tag);
		park();
	}
	WLOG_ALWAYS("%s: PASS ASSOCIATION", g_tag);
	(void)wifi_8189_tput_run(g_tag, &link);
	park();
#elif defined(CONFIG_CASE_8189_AP)
	(void)wifi_8189_ap_run(g_tag);
	park();
#else
#error "wifi-8189 built without a CASE_8189_* selection"
#endif
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "wifi-8189",
		.priority = osPriorityNormal,
		.stack_size = 65536u,
	};

	uart_early_init();
	if (osKernelInitialize() != osOK)
		for (;;) { }

	/* Create the console sink before any task can print. */
	wifi_log_init();
	WLOG_ALWAYS("%s: boot", g_tag);
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
