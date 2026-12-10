/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wifi-scan - S4 E3-E6: real rtw88 probe + firmware + efuse + init + scan.
 *
 * The GPL cfg80211/mac80211/rtw88 objects are linked into this image. This
 * app initialises the KPI core and the module-init section, registers the
 * compiled-in rtw8822b firmware, walks the .lkpi_module section (rtw88's USB
 * driver), starts xHCI1 and lets the libusb class hook claim interface 2.
 * The real rtw_usb_probe then downloads firmware, reads efuse, initialises the
 * chip and registers a wiphy/netdev. Finally the direct nl80211 shim triggers
 * one wildcard/SSID scan; the app prints the BSS it finds. It never calls
 * connect, so E7 (no auth/assoc) is the absence of that call.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"
#include "usb_domain.h"
#include "usb_glue.h"
#include "usbh_core.h"

/* After newlib/BSP: the KPI face defines kernel attribute macros. */
#include "lkpi_usb_libusb.h"
#include "linuxkpi_usb.h"
#include "linux80211/stack_config.h"
#include "linux80211/driver_config.h"
#include "fw_registry.h"

#include <linux/netdevice.h>
#include <net/cfg80211.h>
#include <net/net_namespace.h>

#define PROBE_VID	0x0bdaU
#define PROBE_PID	0xb82cU
#define PROBE_INTF	2U
#define PROBE_BUS	3U
#define AP_SSID		"labwifi-ar-ht20s"
#define AP_FREQ_MHZ	2432U

extern const unsigned char rtw8822b_fw_data[];
extern const size_t rtw8822b_fw_size;
extern void lkpi_usb_init(void);
extern void lkpi_log_sink_register(void (*sink)(ulog_level_t level,
    const char *line));

/* The nl80211 probe header re-includes the face's linux/types.h after
 * libusb/sys/types.h; declare the two entry points here instead. */
struct net_device;
struct wiphy;
int lkpi_nl80211_trigger_scan(struct net_device *dev, const char *ssid,
    unsigned int freq_mhz);
int lkpi_nl80211_bss_find(struct wiphy *wiphy, const char *ssid,
    unsigned char bssid[6], int *freq, int *signal);

static volatile int g_scan_rc = -1;

void
usb_console_line(const char *fmt, ...)
{
	char line[256];
	va_list ap;

	if (fmt == NULL)
		return;
	va_start(ap, fmt);
	(void)vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	uart_early_puts(line);
	uart_early_putc('\n');
}

static void
log_sink(ulog_level_t level, const char *line)
{
	(void)level;
	uart_early_puts(line);
	uart_early_putc('\n');
}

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
	lkpi_log_sink_register(log_sink);
	lkpi_core_init();
	lkpi_usb_force_sync_set(false);
	lkpi_module_init_run();

	rc = lkpi_fw_register("rtw88/rtw8822b_fw.bin", rtw8822b_fw_data,
	    rtw8822b_fw_size);
	say_hex("wifi-scan: firmware bytes=", (unsigned)rtw8822b_fw_size);
	say_hex("wifi-scan: firmware register rc=", (unsigned)rc);
	if (rc != 0) {
		uart_early_puts("wifi-scan: FAIL E3 firmware register\n");
		goto park;
	}

	lkpi_usb_init();
	say_hex("wifi-scan: usb drivers=", lkpi_usb_driver_count_get());

	if (usb_board_init(PROBE_BUS) != 0) {
		uart_early_puts("wifi-scan: FAIL board init\n");
		goto park;
	}
	rc = usbh_initialize((uint8_t)PROBE_BUS, usb_board_reg_base(PROBE_BUS),
	    usb_board_event_handler);
	say_hex("wifi-scan: usbh_initialize rc=", (unsigned)rc);
	if (rc != 0) {
		uart_early_puts("wifi-scan: FAIL usbh_initialize\n");
		goto park;
	}
	uart_early_puts("wifi-scan: after_start begin\n");
	usb_board_after_start((uint8_t)PROBE_BUS);
	uart_early_puts("wifi-scan: after_start done\n");

	uart_early_puts("wifi-scan: before attach\n");

	/* The 8822BU resets its USB after the first firmware boot (the Linux GT
	 * shows the same disconnect and a second probe; see
	 * runs/linux-gt/2026-12-10-s4/gt1). Attach, wait for wlan0, and if the
	 * device re-enumerated, release the stale handle and attach the new one. */
	for (int attempt = 0; attempt < 3 && dev == NULL; attempt++) {
		say_hex("wifi-scan: attach attempt=", (unsigned)attempt);
		for (i = 0; i < 200; i++) {
			rc = lkpi_usb_libusb_attach(NULL, PROBE_VID, PROBE_PID, PROBE_INTF);
			if (rc == 0)
				break;
			if (i < 3 || (i % 20) == 0) {
				say_hex("wifi-scan: attach try=", (unsigned)i);
				say_hex("wifi-scan: attach try rc=", (unsigned)rc);
			}
			(void)osDelay(100u);
		}
		say_hex("wifi-scan: attach rc=", (unsigned)rc);
		if (rc != 0) {
			(void)osDelay(1000u);
			continue;
		}

		/* The probe returns before the async firmware/chip path settles;
		 * wlan0 appears only after efuse/init. */
		for (i = 0; i < 100; i++) {
			dev = dev_get_by_name(&init_net, "wlan0");
			if (dev != NULL)
				break;
			(void)osDelay(100u);
		}
		if (dev != NULL)
			break;
		uart_early_puts("wifi-scan: device re-enumerated, detach and retry\n");
		lkpi_usb_libusb_detach();
		(void)osDelay(1000u);
	}
	if (dev == NULL) {
		uart_early_puts("wifi-scan: FAIL E5 no wlan0\n");
		goto park;
	}
	say_hex("wifi-scan: wlan0 ifindex=", (unsigned)dev->ifindex);
	say_mac("wifi-scan: mac=", dev->dev_addr);
	uart_early_puts("wifi-scan: E5 wiphy/netdev registered\n");

	wiphy = dev->ieee80211_ptr != NULL ? dev->ieee80211_ptr->wiphy : NULL;
	if (wiphy == NULL) {
		uart_early_puts("wifi-scan: FAIL E5 no wiphy\n");
		goto park;
	}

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
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
