/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wifi-probe - M1/E2 for the libusb backend/class hook.
 *
 * It starts the xHCI1 controller, lets usbh_initialize() create the libusb
 * event thread, then attaches the libusb class hook. A minimal usb_driver in
 * this file matches the selected chip and reads the device descriptor through the
 * Linux usb_control_msg path; that exercises the whole chain
 *   class hook -> lkpi_usb_probe_drivers -> usb_control_msg
 *   -> engine -> lkpi_usb_be_ops -> BSP libusb -> xHCI
 * without any GPL stack object.  For RTL8821CU the app runs the first-party
 * ZeroCD switch before attaching, so the M1 evidence carries both identities
 * and the full descriptor/topology.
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

/* After newlib/BSP headers: the KPI face defines kernel attribute macros that
 * would otherwise break <stdlib.h>'s declarations. */
#include "lkpi_usb_libusb.h"

#include "linuxkpi_usb.h"
#include "wifi_chip.h"

#include <linux/usb.h>

#if WIFI_CHIP_HAS_ZEROCD
#include "wifi_zerocd.h"
#endif

extern void lkpi_log_sink_register(void (*sink)(ulog_level_t level,
    const char *line));

static volatile int g_control_rc = -1;

/* The BSP glue's log sink (platform/board/.../usb/log.h). The app owns the
 * console on a no-app BSP library, so this is the one symbol the platform
 * cannot provide itself. */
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

static int
probe(struct usb_interface *intf, const struct usb_device_id *id)
{
	struct usb_device *udev = interface_to_usbdev(intf);
	u8 desc[18];
	int rc;

	(void)id;
	usb_console_line("wifi-probe: probe chip=%s vid=%04x pid=%04x",
	    WIFI_CHIP_NAME, WIFI_CHIP_VID, WIFI_CHIP_PID);
	say_hex("wifi-probe: intf=",
	    (unsigned)intf->cur_altsetting->desc.bInterfaceNumber);
	say_hex("wifi-probe: endpoints=",
	    (unsigned)intf->cur_altsetting->num_endpoints);
	for (unsigned i = 0; i < (unsigned)intf->cur_altsetting->num_endpoints; i++)
		say_hex("wifi-probe: ep=",
		    (unsigned)intf->cur_altsetting->endpoint[i].desc.bEndpointAddress);
	memset(desc, 0, sizeof(desc));
	rc = usb_control_msg(udev, usb_rcvctrlpipe(udev, 0), 6 /* GET_DESCRIPTOR */,
	    0x80 /* device-to-host, standard, device */, 0x0100, 0,
	    desc, sizeof(desc), 1000);
	g_control_rc = rc;
	say_hex("wifi-probe: control rc=", (unsigned)rc);
	if (rc == (int)sizeof(desc)) {
		say_hex("wifi-probe: bcdUSB=", ((unsigned)desc[3] << 8) | desc[2]);
		say_hex("wifi-probe: idVendor=", ((unsigned)desc[9] << 8) | desc[8]);
		say_hex("wifi-probe: idProduct=", ((unsigned)desc[11] << 8) | desc[10]);
	}
	return 0;
}

static const struct usb_device_id probe_ids[] = {
	{ USB_DEVICE(WIFI_CHIP_VID, WIFI_CHIP_PID) },
	{ }
};

static struct usb_driver probe_driver = {
	.name = "wifi-probe",
	.id_table = probe_ids,
	.probe = probe,
};

static void
runner(void *arg)
{
	libusb_context *lctx = NULL;
	int rc;

	(void)arg;
	uart_early_puts("wifi-probe: ready\n");
	lkpi_log_sink_register(log_sink);
	lkpi_core_init();
	lkpi_usb_force_sync_set(false);
	lkpi_usb_start();

	rc = usb_register(&probe_driver);
	say_hex("wifi-probe: usb_register rc=", (unsigned)rc);
	(void)lctx;

	if (usb_board_init(WIFI_CHIP_BUS) != 0) {
		uart_early_puts("wifi-probe: FAIL board init\n");
		goto park;
	}
	rc = usbh_initialize((uint8_t)WIFI_CHIP_BUS,
	    usb_board_reg_base(WIFI_CHIP_BUS),
	    usb_board_event_handler);
	say_hex("wifi-probe: usbh_initialize rc=", (unsigned)rc);
	if (rc != 0) {
		uart_early_puts("wifi-probe: FAIL usbh_initialize\n");
		goto park;
	}
	usb_board_after_start((uint8_t)WIFI_CHIP_BUS);

#if WIFI_CHIP_HAS_ZEROCD
	{
		int switched = 0;

		rc = wifi_zerocd_ensure("wifi-probe", &switched);
		say_hex("wifi-probe: zerocd rc=", (unsigned)rc);
		if (rc != 0) {
			uart_early_puts("wifi-probe: FAIL M1 ZeroCD\n");
			goto park;
		}
	}
#endif

	/* usbh_initialize() created the libusb context/event thread, but the
	 * device enumerates asynchronously; poll the attach (bounded) until the
	 * selected chip appears. */
	for (int i = 0; i < 100; i++) {
		rc = lkpi_usb_libusb_attach(NULL, WIFI_CHIP_VID, WIFI_CHIP_PID,
		    WIFI_CHIP_INTF);
		if (rc == 0)
			break;
		(void)osDelay(100u);
	}
	say_hex("wifi-probe: attach rc=", (unsigned)rc);
	if (rc == 0 && g_control_rc == 18) {
#if defined(CONFIG_WIFI_CHIP_8821C)
		uart_early_puts("wifi-probe: PASS M1\n");
#else
		uart_early_puts("wifi-probe: PASS E2\n");
#endif
	} else {
#if defined(CONFIG_WIFI_CHIP_8821C)
		uart_early_puts("wifi-probe: FAIL M1\n");
#else
		uart_early_puts("wifi-probe: FAIL E2\n");
#endif
	}

park:
	for (;;)
		(void)osDelay(1000u);
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "wifi-probe",
		.priority = osPriorityNormal,
		.stack_size = 16384u,
	};

	uart_early_init();
	uart_early_puts("wifi-probe: boot\n");
	if (osKernelInitialize() != osOK)
		for (;;) { }
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
