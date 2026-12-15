/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wifi-scan - S4 E3-E6: real rtw88 probe + firmware + efuse + init + scan.
 *
 * The GPL cfg80211/mac80211/rtw88 objects are linked into this image.  The
 * shared radio probe (wifi_radio.c) registers the selected chip's firmware,
 * starts its controller, runs the 8821CU ZeroCD switch when needed, attaches
 * the libusb class hook and waits for the netdev.  This app then opens the
 * netdev, triggers one wildcard/SSID scan and prints the BSS it finds.  It
 * never calls connect, so E7 (no auth/assoc) is the absence of that call.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"
#include "linux80211/stack_config.h"
#include "linux80211/driver_config.h"
#include "wifi_radio.h"

#include <linux/netdevice.h>
#include <net/cfg80211.h>

#define AP_SSID		"labwifi-ar-ht20s"
#define AP_FREQ_MHZ	2432U

int lkpi_nl80211_trigger_scan(struct net_device *dev, const char *ssid,
    unsigned int freq_mhz);
int lkpi_nl80211_bss_find(struct wiphy *wiphy, const char *ssid,
    unsigned char bssid[6], int *freq, int *signal);

static volatile int g_scan_rc = -1;

static void
say_hex(const char *label, unsigned value)
{
	uart_early_puts(label);
	uart_early_put_hex32((uint32_t)value);
	uart_early_putc('\n');
}

static void
say_mac(const char *label, const unsigned char *m)
{
	usb_console_line("%s%02x:%02x:%02x:%02x:%02x:%02x", label,
	    m[0], m[1], m[2], m[3], m[4], m[5]);
}

static void
runner(void *arg)
{
	struct net_device *dev = NULL;
	struct wiphy *wiphy = NULL;
	unsigned char bssid[6];
	int freq = 0, signal = 0;
	int rc, i;

	(void)arg;
	uart_early_puts("wifi-scan: ready\n");
	if (wifi_radio_probe("wifi-scan") != 0) {
		uart_early_puts("wifi-scan: FAIL E5 radio bring-up\n");
		goto park;
	}
	dev = wifi_radio_netdev();
	wiphy = wifi_radio_wiphy();
	if (dev == NULL || wiphy == NULL) {
		uart_early_puts("wifi-scan: FAIL E5 no netdev/wiphy\n");
		goto park;
	}
	say_hex("wifi-scan: wlan0 ifindex=", (unsigned)dev->ifindex);
	uart_early_puts("wifi-scan: E5 wiphy/netdev registered\n");

	if (dev_open(dev) != 0) {
		uart_early_puts("wifi-scan: FAIL dev_open\n");
		goto park;
	}
	rc = lkpi_nl80211_trigger_scan(dev, AP_SSID, AP_FREQ_MHZ);
	g_scan_rc = rc;
	say_hex("wifi-scan: scan rc=", (unsigned)rc);
	if (rc != 0) {
		uart_early_puts("wifi-scan: FAIL E6 scan trigger\n");
		goto park;
	}

	memset(bssid, 0, sizeof(bssid));
	for (i = 0; i < 200; i++) {
		rc = lkpi_nl80211_bss_find(wiphy, AP_SSID, bssid, &freq, &signal);
		if (rc == 0)
			break;
		(void)osDelay(100u);
	}
	say_hex("wifi-scan: bss_find rc=", (unsigned)rc);
	if (rc == 0) {
		say_mac("wifi-scan: bssid=", bssid);
		say_hex("wifi-scan: freq=", (unsigned)freq);
		say_hex("wifi-scan: signal=", (unsigned)signal);
		uart_early_puts("wifi-scan: PASS E6\n");
	} else {
		uart_early_puts("wifi-scan: FAIL E6 no BSS\n");
	}
	wifi_radio_usb_zlp("wifi-scan");

park:
	for (;;)
		(void)osDelay(1000u);
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "wifi-scan",
		.priority = osPriorityNormal,
		.stack_size = 32768u,
	};

	uart_early_init();
	uart_early_puts("wifi-scan: boot\n");
	if (osKernelInitialize() != osOK)
		for (;;) { }
	console_line_init();
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
