/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * lkpi_usbh_libusb.c - the libusb class hook.
 *
 * It is the libusb counterpart of the CherryUSB class hook: enumerate the
 * device, claim the WiFi interface, build the Linux usb_device/usb_interface
 * view the driver's probe expects, bind the engine-level port/endpoints, and
 * run the registered usb_driver match chain. It does not call rtw_usb_probe
 * directly; the driver registry owns matching.
 */
#include <stdint.h>
#include <string.h>

#include "lkpi_usb_libusb.h"
#include "linuxkpi_usb.h"

#include <linux/usb.h>

#define LKPI_USB_LIBUSB_MAX_EPS	16

struct lkpi_usb_libusb_build {
	struct usb_device		udev;
	struct usb_interface		intf;
	struct usb_host_interface	alt;
	struct usb_host_config		config;
	struct usb_host_endpoint	eps[LKPI_USB_LIBUSB_MAX_EPS];
	struct lkpi_usb_be_hubport	hport;
	struct lkpi_usb_be_ep		be_eps[LKPI_USB_LIBUSB_MAX_EPS];
	struct lkpi_usb_libusb_ep	ep_ctx[LKPI_USB_LIBUSB_MAX_EPS];
	struct lkpi_usb_libusb_ep	ep0_ctx;
};

static struct lkpi_usb_libusb *g_lkpi_usb_libusb;

int
lkpi_usb_libusb_attached(void)
{
	return g_lkpi_usb_libusb != NULL;
}

static const struct libusb_interface_descriptor *
find_alt(const struct libusb_config_descriptor *cfg, uint8_t intfno)
{
	unsigned int i, j;

	for (i = 0; i < cfg->bNumInterfaces; i++) {
		const struct libusb_interface *itf = &cfg->interface[i];

		for (j = 0; j < (unsigned int)itf->num_altsetting; j++) {
			if (itf->altsetting[j].bInterfaceNumber == intfno)
				return &itf->altsetting[j];
		}
	}
	return NULL;
}

static int
build_linux_view(struct lkpi_usb_libusb *ctx,
    const struct libusb_device_descriptor *dd,
    const struct libusb_config_descriptor *cfg,
    const struct libusb_interface_descriptor *alt)
{
	struct lkpi_usb_libusb_build *b;
	unsigned int i, n;

	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (b == NULL)
		return -ENOMEM;

	b->udev.descriptor.bLength = dd->bLength;
	b->udev.descriptor.bDescriptorType = dd->bDescriptorType;
	b->udev.descriptor.bcdUSB = dd->bcdUSB;
	b->udev.descriptor.bDeviceClass = dd->bDeviceClass;
	b->udev.descriptor.bDeviceSubClass = dd->bDeviceSubClass;
	b->udev.descriptor.bDeviceProtocol = dd->bDeviceProtocol;
	b->udev.descriptor.bMaxPacketSize0 = dd->bMaxPacketSize0;
	b->udev.descriptor.idVendor = dd->idVendor;
	b->udev.descriptor.idProduct = dd->idProduct;
	b->udev.descriptor.bcdDevice = dd->bcdDevice;
	b->udev.descriptor.iManufacturer = dd->iManufacturer;
	b->udev.descriptor.iProduct = dd->iProduct;
	b->udev.descriptor.iSerialNumber = dd->iSerialNumber;
	b->udev.descriptor.bNumConfigurations = dd->bNumConfigurations;
	b->udev.devnum = 1;
	b->udev.speed = USB_SPEED_HIGH;
	b->udev.state = USB_STATE_CONFIGURED;
	b->udev._vendor = dd->idVendor;
	b->udev._product = dd->idProduct;
	b->udev.actconfig = &b->config;

	b->config.desc.bLength = cfg->bLength;
	b->config.desc.bDescriptorType = cfg->bDescriptorType;
	b->config.desc.bNumInterfaces = cfg->bNumInterfaces;
	b->config.desc.bConfigurationValue = cfg->bConfigurationValue;
	b->config.desc.bmAttributes = cfg->bmAttributes;
	b->config.desc.bMaxPower = cfg->MaxPower;

	b->alt.desc.bLength = alt->bLength;
	b->alt.desc.bDescriptorType = alt->bDescriptorType;
	b->alt.desc.bInterfaceNumber = alt->bInterfaceNumber;
	b->alt.desc.bAlternateSetting = alt->bAlternateSetting;
	b->alt.desc.bNumEndpoints = alt->bNumEndpoints;
	b->alt.desc.bInterfaceClass = alt->bInterfaceClass;
	b->alt.desc.bInterfaceSubClass = alt->bInterfaceSubClass;
	b->alt.desc.bInterfaceProtocol = alt->bInterfaceProtocol;
	b->alt.endpoint = b->eps;
	b->alt.num_endpoints = alt->bNumEndpoints;

	n = alt->bNumEndpoints;
	if (n > LKPI_USB_LIBUSB_MAX_EPS)
		n = LKPI_USB_LIBUSB_MAX_EPS;
	for (i = 0; i < n; i++) {
		const struct libusb_endpoint_descriptor *ed = &alt->endpoint[i];

		b->eps[i].desc.bLength = ed->bLength;
		b->eps[i].desc.bDescriptorType = ed->bDescriptorType;
		b->eps[i].desc.bEndpointAddress = ed->bEndpointAddress;
		b->eps[i].desc.bmAttributes = ed->bmAttributes;
		b->eps[i].desc.wMaxPacketSize = ed->wMaxPacketSize;
		b->eps[i].desc.bInterval = ed->bInterval;
		b->eps[i].enabled = true;

		b->ep_ctx[i].addr = ed->bEndpointAddress;
		b->ep_ctx[i].type = ed->bmAttributes & USB_ENDPOINT_XFERTYPE_MASK;
		b->ep_ctx[i].maxp = ed->wMaxPacketSize;
		b->be_eps[i].hcpriv = &b->ep_ctx[i];
		b->be_eps[i].data_toggle = 0;
		b->eps[i].hcpriv = &b->be_eps[i];
	}

	b->intf.altsetting = &b->alt;
	b->intf.cur_altsetting = &b->alt;
	b->intf.num_altsetting = 1;
	b->intf.udev = &b->udev;
	b->intf.dev.name = "lkpiu";

	b->ep0_ctx.addr = 0;
	b->ep0_ctx.type = USB_ENDPOINT_XFER_CONTROL;
	b->ep0_ctx.maxp = dd->bMaxPacketSize0;
	b->hport.ep0.hcpriv = &b->ep0_ctx;
	b->hport.ep0.data_toggle = 0;
	b->hport.hcpriv = ctx;
	b->hport.port = 1;

	ctx->udev = &b->udev;
	ctx->intf = &b->intf;
	ctx->hport = &b->hport;
	ctx->build = b;

	lkpi_usb_be_register(lkpi_usb_libusb_be_ops(), ctx);
	lkpi_usb_device_bind(&b->udev, &b->intf, &b->hport);
	return 0;
}

int
lkpi_usb_libusb_attach(libusb_context *lctx, uint16_t vid, uint16_t pid,
    uint8_t intfno)
{
	struct libusb_device **list = NULL;
	struct libusb_device *ldev = NULL;
	struct libusb_device_handle *handle = NULL;
	struct libusb_config_descriptor *cfg = NULL;
	struct libusb_device_descriptor dd;
	const struct libusb_interface_descriptor *alt;
	struct lkpi_usb_libusb *ctx;
	ssize_t n;
	ssize_t i;
	int rc;

	if (g_lkpi_usb_libusb != NULL)
		return -EBUSY;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (ctx == NULL)
		return -ENOMEM;

	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: attach enter\n");
	n = libusb_get_device_list(lctx, &list);
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: list=%d\n", (int)n);
	if (n < 0) {
		rc = -ENODEV;
		goto fail;
	}
	for (i = 0; i < n; i++) {
		if (libusb_get_device_descriptor(list[i], &dd) != 0)
			continue;
		if (dd.idVendor == vid && dd.idProduct == pid) {
			ldev = list[i];
			break;
		}
	}
	if (ldev == NULL) {
		rc = -ENODEV;
		goto fail;
	}
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: match\n");
	if (libusb_get_config_descriptor(ldev, 0, &cfg) != 0) {
		rc = -EIO;
		goto fail;
	}
	alt = find_alt(cfg, intfno);
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: alt=%s\n", alt != NULL ? "yes" : "no");
	if (alt == NULL) {
		rc = -ENODEV;
		goto fail;
	}

	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: open\n");
	handle = libusb_open_device_with_vid_pid(lctx, vid, pid);
	if (handle == NULL) {
		rc = -EIO;
		goto fail;
	}
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: claim\n");
	if (libusb_claim_interface(handle, intfno) != 0) {
		rc = -EBUSY;
		goto fail;
	}
	if (lkpi_usb_libusb_init(ctx, handle) != 0) {
		rc = -ENOMEM;
		goto fail;
	}
	ctx->intfno = intfno;
	rc = build_linux_view(ctx, &dd, cfg, alt);
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: view rc=%d\n", rc);
	if (rc != 0)
		goto fail;

	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: probe\n");
	rc = lkpi_usb_probe_drivers(ctx->intf);
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: probe rc=%d\n", rc);
	if (rc != 0) {
		lkpi_usb_be_register(NULL, NULL);
		goto fail;
	}

	libusb_free_config_descriptor(cfg);
	libusb_free_device_list(list, 1);
	g_lkpi_usb_libusb = ctx;
	return 0;

fail:
	if (handle != NULL) {
		(void)libusb_release_interface(handle, intfno);
		libusb_close(handle);
	}
	if (cfg != NULL)
		libusb_free_config_descriptor(cfg);
	if (list != NULL)
		libusb_free_device_list(list, 1);
	if (ctx != NULL) {
		lkpi_usb_libusb_fini(ctx);
		kfree(ctx->build);
		kfree(ctx);
	}
	return rc;
}

void
lkpi_usb_libusb_detach(void)
{
	struct lkpi_usb_libusb *ctx = g_lkpi_usb_libusb;

	if (ctx == NULL)
		return;
	g_lkpi_usb_libusb = NULL;
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: detach enter\n");
	if (ctx->intf != NULL) {
		lkpi_usb_disconnect_drivers(ctx->intf);
		lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: detach drivers\n");
	}
	lkpi_usb_be_register(NULL, NULL);
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: detach be\n");
	/* Cancel transfers while the handle is still valid: the BSP cancel path
	 * dereferences transfer->dev_handle->ctx. */
	{
		libusb_device_handle *handle = ctx->handle;
		uint8_t intfno = ctx->intfno;
		int active = lkpi_usb_libusb_active_slots(ctx);

		lkpi_usb_libusb_fini(ctx);
		lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: detach fini active=%d\n",
		    active);
		if (active == 0) {
			if (handle != NULL) {
				(void)libusb_release_interface(handle, intfno);
				libusb_close(handle);
			}
			lkpi_printf(ULOG_INFO_LEVEL, "lkpi-usb: detach close\n");
			kfree(ctx->build);
			kfree(ctx);
		} else {
			lkpi_printf(ULOG_INFO_LEVEL,
			    "lkpi-usb: detach abandons %d in-flight slot(s)\n", active);
		}
	}
}
