/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wifi-fullscan - S4 E3-E6: real rtw88 probe + firmware + efuse + init + scan.
 *
 * The shared radio probe (wifi_radio.c) registers the selected chip's firmware,
 * starts its controller, runs the 8821CU ZeroCD switch when needed, attaches
 * the libusb class hook and waits for the netdev.  This app opens the netdev,
 * triggers a wildcard scan and walks cfg80211's BSS list.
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
#include <net/net_namespace.h>
#include <linux/rtnetlink.h>
#include <linux/ieee80211.h>
#include "core.h"

int lkpi_nl80211_trigger_scan(struct net_device *dev, const char *ssid,
    unsigned int freq_mhz);
int lkpi_nl80211_bss_find(struct wiphy *wiphy, const char *ssid,
    unsigned char bssid[6], int *freq, int *signal);

static void
say_hex(const char *label, unsigned value)
{
	uart_early_puts(label);
	uart_early_put_hex32((uint32_t)value);
	uart_early_putc('\n');
}

static void
runner(void *arg)
{
	struct net_device *dev = NULL;
	struct wiphy *wiphy = NULL;
	int rc, i;

	(void)arg;
	uart_early_puts("fullscan: ready\n");
	if (wifi_radio_probe("fullscan") != 0) {
		uart_early_puts("fullscan: FAIL E5 radio bring-up\n");
		goto park;
	}
	dev = wifi_radio_netdev();
	wiphy = wifi_radio_wiphy();
	if (dev == NULL || wiphy == NULL) {
		uart_early_puts("fullscan: FAIL E5 no netdev/wiphy\n");
		goto park;
	}
	say_hex("fullscan: wlan0 ifindex=", (unsigned)dev->ifindex);
	uart_early_puts("fullscan: E5 wiphy/netdev registered\n");

	if (dev_open(dev) != 0) {
		uart_early_puts("fullscan: FAIL dev_open\n");
		goto park;
	}
	/* Wildcard, all supported channels: no SSID and no FREQUENCIES attr. */
	rc = lkpi_nl80211_trigger_scan(dev, NULL, 0);
	say_hex("fullscan: scan rc=", (unsigned)rc);
	if (rc != 0) {
		uart_early_puts("fullscan: FAIL scan trigger\n");
		goto park;
	}

	/* Wait for cfg80211 to clear the in-progress request; then let the
	 * scan-done path settle before walking the BSS list. */
	for (i = 0; i < 200; i++) {
		bool done;

		rtnl_lock();
		done = wiphy_to_rdev(wiphy)->scan_req == NULL;
		rtnl_unlock();
		if (done)
			break;
		(void)osDelay(200u);
	}
	say_hex("fullscan: wait loops=", (unsigned)i);
	(void)osDelay(1000u);

	unsigned int count = 0;
	struct cfg80211_internal_bss *bss;

	list_for_each_entry(bss, &wiphy_to_rdev(wiphy)->bss_list, list) {
		struct cfg80211_bss *pub = &bss->pub;
		const struct cfg80211_bss_ies *ies;
		const struct element *ssid_elem;
		char ssid[33];
		unsigned int slen = 0;
		int freq_mhz = 0, chan = 0;

		if (pub->channel != NULL) {
			freq_mhz = pub->channel->center_freq;
			chan = ieee80211_frequency_to_channel(freq_mhz);
		}
		rcu_read_lock();
		ies = rcu_dereference(pub->ies);
		ssid_elem = ies != NULL ?
		    cfg80211_find_elem(WLAN_EID_SSID, ies->data, ies->len) : NULL;
		if (ssid_elem != NULL) {
			slen = ssid_elem->datalen;
			if (slen > sizeof(ssid) - 1)
				slen = sizeof(ssid) - 1;
			for (unsigned int k = 0; k < slen; k++) {
				unsigned char c = ssid_elem->data[k];

				ssid[k] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
			}
			ssid[slen] = '\0';
		}
		rcu_read_unlock();
		if (slen == 0)
			strcpy(ssid, "<hidden>");

		usb_console_line("fullscan: bss[%u] ssid=%s bssid=%02x:%02x:%02x:%02x:%02x:%02x freq=%d ch=%d signal=%d priv=%u",
		    count, ssid, pub->bssid[0], pub->bssid[1], pub->bssid[2],
		    pub->bssid[3], pub->bssid[4], pub->bssid[5], freq_mhz, chan,
		    pub->signal, (pub->capability & 0x10) != 0);
		count++;
	}
	say_hex("fullscan: count=", count);
	if (count > 0)
		uart_early_puts("fullscan: PASS\n");
	else
		uart_early_puts("fullscan: FAIL no BSS\n");
	wifi_radio_usb_zlp("fullscan");

park:
	for (;;)
		(void)osDelay(1000u);
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "fullscan",
		.priority = osPriorityNormal,
		.stack_size = 32768u,
	};

	uart_early_init();
	uart_early_puts("fullscan: boot\n");
	if (osKernelInitialize() != osOK)
		for (;;) { }
	console_line_init();
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
