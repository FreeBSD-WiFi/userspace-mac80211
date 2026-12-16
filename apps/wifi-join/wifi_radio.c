/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_radio.c
 * @brief   The radio bring-up every wireless case shares, independent of the
 *          chip and the WPA role.
 *
 * This file was split out of wifi_sta.c (2026-12-15, ADR-0012) because the
 * AP/scan cases need the same probe/firmware/efuse/netdev sequence without the
 * station flow.  The chip identity, firmware and bus come from wifi_chip.h;
 * wifi_radio_probe() stops after the netdev and wiphy exist, while
 * wifi_radio_attach() adds dev_open and the EAPOL egress bind for STA/AP.
 *
 * The 8822BU resets its USB after the first firmware boot (Linux GT shows the
 * same disconnect and a second probe); the wait below follows that shape.
 * The image's console sink lives in wifi_log.c; this file only prints
 * through its level macros so the bench anchors stay single stamped lines.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"
#include "usb_domain.h"
#include "usb_glue.h"
#include "usbh_core.h"

#if WIFI_BACKEND_CHERRYUSB
#include "lkpi_usb_cherryusb.h"
#else
#include "lkpi_usb_libusb.h"
#endif
#include "linuxkpi_usb.h"
#include "linux80211/stack_config.h"
#include "linux80211/driver_config.h"
#include "fw_registry.h"
#include "wifi_sta.h"
#include "wifi_radio.h"
#include "wifi_chip.h"
#include "wifi_log.h"
#include "linux80211/nl80211_probe.h"

#if WIFI_CHIP_HAS_ZEROCD
#include "wifi_zerocd.h"
#endif

#include <linux/netdevice.h>
#include <net/cfg80211.h>
#include <net/net_namespace.h>

#ifndef WIFI_USB_DRAIN_BAND
#define WIFI_USB_DRAIN_BAND	6u
#endif

extern void lkpi_usb_init(void);

void
wifi_say_tag_hex(const char *tag, const char *label, unsigned value)
{
	WLOG_INFO("%s: %s%08x", tag, label, value);
}

void
wifi_say_tag_mac(const char *tag, const char *label, const unsigned char *m)
{
	WLOG_ALWAYS("%s: %s%02x:%02x:%02x:%02x:%02x:%02x", tag, label,
	    m[0], m[1], m[2], m[3], m[4], m[5]);
}

struct net_device *g_dev;
struct wiphy *g_wiphy;

/* --- USB bring-up (same shape as wifi-scan) ------------------------------- */

static int
bring_up_wlan(const char *tag)
{
	int rc, i;

#if WIFI_BACKEND_CHERRYUSB
	/* The direct backend must be registered before enumeration starts: the
	 * class hook builds the Linux view and runs the driver's probe, and the
	 * probe's first control transfer goes through this be_ops. */
	lkpi_usb_cherryusb_init();
#endif
	if (usb_board_init(WIFI_CHIP_BUS) != 0)
		return -1;
	rc = usbh_initialize((uint8_t)WIFI_CHIP_BUS,
	    usb_board_reg_base(WIFI_CHIP_BUS),
	    usb_board_event_handler);
	if (rc != 0)
		return -1;
	usb_board_after_start((uint8_t)WIFI_CHIP_BUS);

#if WIFI_BACKEND_CHERRYUSB
	/* The 8822BU resets its USB after the first firmware boot (Linux GT
	 * shows the same disconnect and a second probe). The class hook follows
	 * that reset itself: connect/disconnect fire again and the driver is
	 * re-probed. Wait for wlan0 to be present across two consecutive polls
	 * so a brief first registration cannot be mistaken for the stable
	 * netdev; 30 s covers the firmware boot plus the re-enumeration. */
	{
		unsigned int waited_ms = 0u;
		unsigned int stable = 0u;

		for (i = 0; i < 300; i++) {
			g_dev = dev_get_by_name(&init_net, WIFI_CHIP_NETDEV);
			if (g_dev != NULL) {
				stable++;
				if (stable >= 2u)
					break;
			} else {
				stable = 0u;
			}
			(void)osDelay(100u);
			waited_ms += 100u;
		}
		if (g_dev == NULL || stable < 2u)
			return -1;
		WLOG_INFO("%s ready waited_ms=%u", WIFI_CHIP_NETDEV,
		    waited_ms);
		return 0;
	}
#else
	/* RTL8821CU starts as ZeroCD 0bda:1a2b on a cold boot; switch it to
	 * 0bda:c820 and wait for the hub thread to re-enumerate before the
	 * class hook is allowed to claim interface 2. */
#if WIFI_CHIP_HAS_ZEROCD
	{
		int switched = 0;

		if (wifi_zerocd_ensure(tag, &switched) != 0)
			return -1;
	}
#endif
	for (int attempt = 0; attempt < 3; attempt++) {
		/* The 8822BU (and the 8821CU after its first firmware boot) can
		 * reset its USB; wait for the netdev and detach/re-attach on the
		 * new device if needed. */
		for (i = 0; i < 200; i++) {
			rc = lkpi_usb_libusb_attach(NULL, WIFI_CHIP_VID,
			    WIFI_CHIP_PID, WIFI_CHIP_INTF);
			if (rc == 0)
				break;
			(void)osDelay(100u);
		}
		if (rc != 0) {
			(void)osDelay(1000u);
			continue;
		}
		for (i = 0; i < 100; i++) {
			g_dev = dev_get_by_name(&init_net, WIFI_CHIP_NETDEV);
			if (g_dev != NULL)
				return 0;
			(void)osDelay(100u);
		}
		lkpi_usb_libusb_detach();
		(void)osDelay(1000u);
	}
	return g_dev != NULL ? 0 : -1;
#endif
}

int
wifi_radio_probe(const char *tag)
{
	int rc;

	if (tag == NULL)
		return -1;
	lkpi_core_init();
	lkpi_usb_force_sync_set(false);
	lkpi_module_init_run();

	WLOG_INFO("%s: chip=%s bus=%u", tag, WIFI_CHIP_NAME,
	    (unsigned)WIFI_CHIP_BUS);
	WLOG_INFO("%s: firmware name=%s", tag, WIFI_CHIP_FW_NAME);
	rc = lkpi_fw_register(WIFI_CHIP_FW_NAME, WIFI_CHIP_FW_DATA,
	    WIFI_CHIP_FW_SIZE);
	wifi_say_tag_hex(tag, "firmware bytes=", (unsigned)WIFI_CHIP_FW_SIZE);
	wifi_say_tag_hex(tag, "firmware register rc=", (unsigned)rc);
	if (rc != 0) {
		WLOG_ALWAYS("%s: FAIL firmware register", tag);
		return -1;
	}
	lkpi_usb_init();
	wifi_say_tag_hex(tag, "usb drivers=", lkpi_usb_driver_count_get());
	/* set before the engine starts its drain thread (first submission) */
	lkpi_usb_drain_prio_band_set(WIFI_USB_DRAIN_BAND);
	if (bring_up_wlan(tag) != 0) {
		WLOG_ALWAYS("%s: FAIL %s bring-up", tag, WIFI_CHIP_NETDEV);
		return -1;
	}
	wifi_say_tag_mac(tag, "mac=", g_dev->dev_addr);
	g_wiphy = g_dev->ieee80211_ptr != NULL ?
	    g_dev->ieee80211_ptr->wiphy : NULL;
	if (g_wiphy == NULL) {
		WLOG_ALWAYS("%s: FAIL no wiphy", tag);
		return -1;
	}
	return 0;
}

#if defined(CONFIG_CASE_USES_NETIF)
int
wifi_radio_attach(const char *tag)
{
	int rc;

	if (tag == NULL)
		return -1;
	if (wifi_radio_probe(tag) != 0)
		return -1;
	if (dev_open(g_dev) != 0) {
		WLOG_ALWAYS("%s: FAIL dev_open", tag);
		return -1;
	}
	if (lkpinetif_bind(WIFI_CHIP_NETDEV) != 0) {
		WLOG_ALWAYS("%s: FAIL egress bind", tag);
		return -1;
	}
#if !WIFI_BACKEND_CHERRYUSB
	lkpi_usb_libusb_stats_reset();
#endif
	return 0;
}
#endif /* CONFIG_CASE_USES_NETIF */

struct net_device *
wifi_sta_netdev(void)
{
	return g_dev;
}

struct net_device *
wifi_radio_netdev(void)
{
	return g_dev;
}

struct wiphy *
wifi_radio_wiphy(void)
{
	return g_wiphy;
}

void
wifi_radio_usb_zlp(const char *tag)
{
#if !WIFI_BACKEND_CHERRYUSB
	struct lkpi_usb_libusb_stats usb;

	lkpi_usb_libusb_stats_get(&usb);
	WLOG_INFO("%s: usb_zlp eligible=%lu submit=%lu complete=%lu "
	    "error=%lu", tag, usb.zlp_eligible, usb.zlp_submits,
	    usb.zlp_completions, usb.zlp_errors);
#else
	(void)tag;
#endif
}
