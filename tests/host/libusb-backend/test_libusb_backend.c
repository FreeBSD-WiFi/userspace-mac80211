/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host test for the RTOS libusb backend: control, async bulk, sync bulk,
 * cancel and the ZLP chain. The fake libusb completes transfers synchronously.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lkpi_usb_libusb.h"
#include "libusb.h"
#include <linux/usb.h>

static libusb_device_handle *fake_handle = (libusb_device_handle *)0x1;
static int completions;
static int last_actual;
static int last_error;

static void
done(void *arg, int nbytes)
{
	(void)arg;
	completions++;
	last_actual = nbytes;
}

static struct lkpi_usb_be_ep ep;
static struct lkpi_usb_libusb_ep ep_ctx;
static struct lkpi_usb_be_hubport port;
static struct lkpi_usb_libusb ctx;

static void
setup(void)
{
	fake_libusb_reset();
	completions = 0;
	last_actual = -1;
	last_error = 0;
	memset(&ep_ctx, 0, sizeof(ep_ctx));
	ep_ctx.addr = 0x84;
	ep_ctx.type = USB_ENDPOINT_XFER_BULK;
	ep_ctx.maxp = 512;
	memset(&ep, 0, sizeof(ep));
	ep.hcpriv = &ep_ctx;
	memset(&port, 0, sizeof(port));
	port.hcpriv = &ctx;
	assert(lkpi_usb_libusb_init(&ctx, fake_handle) == 0);
}

static void
teardown(void)
{
	lkpi_usb_libusb_fini(&ctx);
}

static void
test_control(void)
{
	struct lkpi_usb_setup_packet sp = {
		.bmRequestType = 0x80, .bRequest = 6, .wValue = 0x0100,
		.wIndex = 0, .wLength = 18,
	};
	struct lkpi_usb_be_urb be;
	uint8_t buf[18];
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.setup = &sp;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	be.arg = NULL;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	assert(completions == 1);
	assert(be.errorcode == 0);
	assert(be.actual_length == sizeof(buf));
	teardown();
}

static void
test_async_bulk(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[64];
	struct libusb_transfer *t;
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);
	assert(completions == 1);
	assert(last_actual == 64);
	assert(be.actual_length == 64);
	assert(be.errorcode == 0);
	teardown();
}

static void
test_sync_bulk(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[32];
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.timeout = 1000;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	assert(completions == 0);
	assert(be.actual_length == sizeof(buf));
	assert(be.errorcode == 0);
	teardown();
}

static void
test_kill(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[64];
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	rc = lkpi_usb_libusb_be_ops()->kill_urb(&ctx, &be);
	assert(rc == 0);
	assert(completions == 1);
	assert(be.errorcode == -LKPI_USB_BE_ERR_CANCELLED);
	teardown();
}

static void
test_zlp(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[512];
	struct libusb_transfer *t;
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.transfer_flags = LKPI_USB_BE_URB_ZERO_PACKET;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL && t->length == 512);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 512);
	assert(completions == 0);
	t = fake_libusb_active();
	assert(t != NULL && t->length == 0);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 0);
	assert(completions == 1);
	assert(last_actual == 512);
	assert(be.errorcode == 0);
	teardown();
}

int
main(void)
{
	test_control();
	test_async_bulk();
	test_sync_bulk();
	test_kill();
	test_zlp();
	printf("libusb-backend: PASS (control/async/sync/kill/zlp)\n");
	return 0;
}
