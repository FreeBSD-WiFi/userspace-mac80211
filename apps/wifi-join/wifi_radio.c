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
 * same disconnect and a second probe); the wait below follows that shape.  The
 * console lock and the KPI log sink keep the bench anchors intact; see the
 * comments carried over from wifi_sta.c.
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

/* The hostap world binds printf to this file's console writer; the header and
 * the setter exist only when the image links hostap (AP or NXP STA). */
#if defined(CONFIG_HOSTAP_AP) || defined(CONFIG_WPA_STA)
#include "hostap_console.h"
#define WIFI_RADIO_HAS_HOSTAP_CONSOLE 1
#else
#define WIFI_RADIO_HAS_HOSTAP_CONSOLE 0
#endif

extern void lkpi_usb_init(void);
extern void lkpi_log_sink_register(void (*sink)(ulog_level_t level,
    const char *line));

static unsigned long g_tx_report_purges;

/* One line, one writer.  The console is a polled UART with no interlock, and
 * the case's own anchors are consumed by the bench harness: a monitor line
 * landing inside a `phase N begin` anchor splits it and the harness reads the
 * boot as "anchor absent" (measured 2026-12-11: two tasks printed through the
 * same UART at the same time).  The mutex is created before the scheduler
 * starts (console_line_init); an interrupt-context caller - the KPI log sink
 * can be reached from one - writes unserialised rather than taking a mutex it
 * may not use. */
static osMutexId_t g_console_mtx;

/* The KPI log sink formats a line before the platform sink sees it.  The
 * newlib formatter's state is shared, so that format must not run while the
 * console's own vsnprintf is in progress; the 2026-12-12 T2 360 s uplink
 * died in _svfprintf_r with the same 0xffffffc8 reent pointer the F10 fix
 * chased (the fix serialized usb_console_line only; the KPI log sink formats
 * outside it).  The log line is diagnostic, so the guard is a NON-BLOCKING
 * try-lock: format under the console mutex when it is immediately available,
 * otherwise drop the line.  A blocking acquire here is forbidden - the KPI
 * log is reachable from the engine's critical sections and from an IRQ
 * context (2026-12-11: the blocking sink wedged the tx-report worker). */
extern void lkpi_log_guard_register(int (*trylock)(void), void (*unlock)(void));
extern void usbh_console_guard_register(int (*trylock)(void), void (*unlock)(void));
extern volatile uint32_t os_crit_nest;

static int
console_line_try_acquire(void)
{
	uint64_t daif;

	if (g_console_mtx == NULL)
		return 0;
	/* IRQ-masked contexts (an IRQ body, or any kernel critical section) may
	 * not take a mutex; the KPI log line is dropped instead. */
	if (os_crit_nest != 0u)
		return 0;
	__asm__ __volatile__("mrs %0, daif" : "=r"(daif));
	if ((daif & (1ull << 7)) != 0ull)
		return 0;
	return osMutexAcquire(g_console_mtx, 0u) == osOK;
}

static void
console_line_release(void)
{
	(void)osMutexRelease(g_console_mtx);
}

void
console_line_init(void)
{
	if (g_console_mtx == NULL)
		g_console_mtx = osMutexNew(NULL);
	/* register even when the mutex creation failed: the try-lock then
	 * returns 0 and KPI log lines are dropped, never formatted unlocked */
	lkpi_log_guard_register(console_line_try_acquire, console_line_release);
	/* the BSP stack console (usbh_console_printf) formats with the same
	 * newlib reent: serialize it with the application's console lines too */
	usbh_console_guard_register(console_line_try_acquire, console_line_release);
}

/* Format AND write under one lock.  The 2026-12-11 fix serialised the UART
 * writes (two tasks' lines used to split a bench anchor), but the newlib
 * vsnprintf still ran outside the lock.  It keeps its state in one shared
 * reent block, so two task-context callers formatting at the same time
 * corrupted it: the F10 keepalive boot died in _svfprintf_r with a
 * 0xffffffc8 reent pointer from the tput-mon task.  The KPI log sink writes
 * the UART directly and never comes through here, so holding this mutex
 * across the format cannot wedge the engine (the 2026-12-11 wedge was the
 * sink taking it). */
/* Return: 1 = mutex acquired (release it); 0 = pre-scheduler/early boot
 * (single-threaded, write without the lock); -1 = restricted context (IRQ or
 * a task with interrupts masked: the newlib reent must not be touched, the
 * caller drops the line).  The two 2026-12-12 console-race fixes left this
 * path formatting unlocked from an ISR whenever osMutexAcquire returned
 * osErrorISR; the DAIF/nest check closes that hole. */
static int
console_line_acquire(void)
{
	uint64_t daif;

	if (g_console_mtx == NULL || osThreadGetId() == NULL)
		return 0;
	if (os_crit_nest != 0u)
		return -1;
	__asm__ __volatile__("mrs %0, daif" : "=r"(daif));
	if ((daif & (1ull << 7)) != 0ull)
		return -1;
	return osMutexAcquire(g_console_mtx, osWaitForever) == osOK ? 1 : -1;
}

int
wifi_console_lock(void)
{
	return console_line_acquire() == 1 ? 1 : 0;
}

void
wifi_console_unlock(void)
{
	(void)osMutexRelease(g_console_mtx);
}

/* The KPI log sink must NOT take the line mutex.  It is reached from inside
 * the linuxkpi engine's own critical sections and from its worker threads, and
 * a blocking acquire there wedged the very thread that has to produce the
 * completions being logged about: on the libusb line the tx-report worker
 * stopped, the firmware report was purged, auth frames never left and the
 * station could not associate (measured 2026-12-11; the same image without the
 * lock joins and runs all six windows).  Sink lines are rare and carry no
 * bench anchors, so they may interleave; the anchors this lock protects are
 * the case's own usb_console_line lines, which all run in task context. */
static void
log_sink(ulog_level_t level, const char *line)
{
	(void)level;
	if (line != NULL &&
	    strstr(line, "failed to get tx report from firmware") != NULL)
		g_tx_report_purges++;
	uart_early_puts(line);
	uart_early_putc('\n');
}

unsigned long
wifi_sta_tx_report_purges(void)
{
	return g_tx_report_purges;
}

void
usb_console_line(const char *fmt, ...)
{
	char line[256];
	va_list ap;
	int locked;

	if (fmt == NULL)
		return;
	locked = console_line_acquire();
	if (locked < 0)
		return;	/* IRQ/critical section: never format on the shared reent */
	va_start(ap, fmt);
	(void)vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	uart_early_puts(line);
	uart_early_putc('\n');
	if (locked == 1)
		(void)osMutexRelease(g_console_mtx);
}

void
wifi_say_tag_hex(const char *tag, const char *label, unsigned value)
{
	usb_console_line("%s: %s%08x", tag, label, value);
}

void
wifi_say_tag_mac(const char *tag, const char *label, const unsigned char *m)
{
	usb_console_line("%s: %s%02x:%02x:%02x:%02x:%02x:%02x", tag, label,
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
		usb_console_line("%s ready waited_ms=%u", WIFI_CHIP_NETDEV,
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

#if WIFI_RADIO_HAS_HOSTAP_CONSOLE
/* hostap's printf_ formats one line and calls this; it must serialize with the
 * case's own lines, so it takes the same console lock. */
static void
wifi_radio_hostap_sink(const char *line)
{
	int locked;

	if (line == NULL)
		return;
	locked = console_line_acquire();
	if (locked < 0)
		return;
	uart_early_puts(line);
	uart_early_putc('\n');
	if (locked == 1)
		(void)osMutexRelease(g_console_mtx);
}
#endif

int
wifi_radio_probe(const char *tag)
{
	int rc;

	if (tag == NULL)
		return -1;
	lkpi_log_sink_register(log_sink);
#if WIFI_RADIO_HAS_HOSTAP_CONSOLE
	lkpi_hostap_console_set_sink(wifi_radio_hostap_sink);
#endif
	lkpi_core_init();
	lkpi_usb_force_sync_set(false);
	lkpi_module_init_run();

	usb_console_line("%s: chip=%s bus=%u", tag, WIFI_CHIP_NAME,
	    (unsigned)WIFI_CHIP_BUS);
	usb_console_line("%s: firmware name=%s", tag, WIFI_CHIP_FW_NAME);
	rc = lkpi_fw_register(WIFI_CHIP_FW_NAME, WIFI_CHIP_FW_DATA,
	    WIFI_CHIP_FW_SIZE);
	wifi_say_tag_hex(tag, "firmware bytes=", (unsigned)WIFI_CHIP_FW_SIZE);
	wifi_say_tag_hex(tag, "firmware register rc=", (unsigned)rc);
	if (rc != 0) {
		usb_console_line("%s: FAIL firmware register", tag);
		return -1;
	}
	lkpi_usb_init();
	wifi_say_tag_hex(tag, "usb drivers=", lkpi_usb_driver_count_get());
	/* set before the engine starts its drain thread (first submission) */
	lkpi_usb_drain_prio_band_set(WIFI_USB_DRAIN_BAND);
	if (bring_up_wlan(tag) != 0) {
		usb_console_line("%s: FAIL %s bring-up", tag, WIFI_CHIP_NETDEV);
		return -1;
	}
	wifi_say_tag_mac(tag, "mac=", g_dev->dev_addr);
	g_wiphy = g_dev->ieee80211_ptr != NULL ?
	    g_dev->ieee80211_ptr->wiphy : NULL;
	if (g_wiphy == NULL) {
		usb_console_line("%s: FAIL no wiphy", tag);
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
		usb_console_line("%s: FAIL dev_open", tag);
		return -1;
	}
	if (lkpinetif_bind(WIFI_CHIP_NETDEV) != 0) {
		usb_console_line("%s: FAIL egress bind", tag);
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
	usb_console_line("%s: usb_zlp eligible=%lu submit=%lu complete=%lu "
	    "error=%lu", tag, usb.zlp_eligible, usb.zlp_submits,
	    usb.zlp_completions, usb.zlp_errors);
#else
	(void)tag;
#endif
}
