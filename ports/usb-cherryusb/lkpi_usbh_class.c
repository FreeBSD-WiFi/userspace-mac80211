/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    lkpi_usbh_class.c
 * @brief   The CherryUSB class hook that hands a vendor-specific wlan
 *          interface to the Linux usb_driver registered through usb_register().
 *
 * CherryUSB enumerates (its own hub thread). When the interface walk reaches
 * this hook, it builds the Linux struct usb_device/usb_interface wrappers over
 * the hubport and calls lkpi_usb_probe_drivers(); the driver's own id_table
 * does the real matching, not a second copy of it. This is the direct-backend
 * counterpart of ports/libusb/lkpi_usbh_libusb.c's attach path.
 *
 * Shape reference: project_linux_wcam/freewificam
 * components/liblinux80211/bus/lkpi_usbh_class.c at pin 57a7fb13
 * (BSD-3-Clause), trimmed to the wlan consumer this image needs (the sibling's
 * mass-storage and CD-ROM/modeswitch hooks are not part of this build).
 *
 * The double indirection is load-bearing and differs from the sibling's
 * CherryUSB revision: the engine stores usb_host_endpoint.hcpriv as a
 * struct lkpi_usb_be_ep *, and its hcpriv is this repository's
 * struct usbh_endpoint * (whose ep_desc field the adapter reads). The sibling
 * stored the raw descriptor here because its struct usbh_urb.ep was a
 * descriptor pointer; binding a descriptor here would make the adapter read
 * descriptor bytes as an endpoint object - measured on the sibling line as a
 * data abort in the first bulk RX submission.
 */

#include <stdint.h>
#include <string.h>

/* CherryUSB headers first: with their USB_DEF_H set, linux/usb.h skips the
 * descriptor definitions and the whole TU uses one descriptor type. */
#include "usbh_core.h"
#include "usbh_hub.h"
#include "usb_errno.h"

#include "lkpi_usb_backend.h"	/* struct lkpi_usb_be_hubport: the engine port */
#include "linuxkpi_core.h"
#include "linuxkpi_usb.h"
#include <linux/usb.h>

/*
 * Build the Linux view over the CherryUSB interface: one usb_device, one
 * usb_interface with a single altsetting whose endpoint array mirrors the
 * hubport's descriptors. Everything the driver later resolves through pipes
 * (bulk IN/OUT, control ep0) hangs off this.
 */
static struct usb_device *
lkpi_usbh_build_device(struct usbh_hubport *hport, uint8_t intf_idx,
    struct usb_interface **intf_out)
{
	struct usbh_interface_altsetting *alt =
	    &hport->config.intf[intf_idx].altsetting[0];
	struct usb_device *dev;
	struct usb_interface *intf;
	struct usb_host_interface *hostif;
	struct usb_host_endpoint *eps;
	struct lkpi_usb_be_hubport *be;
	struct lkpi_usb_be_ep *be_eps;
	unsigned int n_ep = 0;
	unsigned int i;

	/* count the materialized endpoints first */
	for (i = 0; i < CONFIG_USBHOST_MAX_ENDPOINTS; i++) {
		if (alt->ep[i].ep_desc.bLength != 0)
			n_ep++;
	}

	dev = kzalloc(sizeof(*dev), GFP_KERNEL);
	intf = kzalloc(sizeof(*intf), GFP_KERNEL);
	hostif = kzalloc(sizeof(*hostif), GFP_KERNEL);
	eps = kzalloc(sizeof(*eps) * (n_ep != 0 ? n_ep : 1), GFP_KERNEL);
	/*
	 * The engine-level port and endpoint objects in one allocation: the
	 * engine stores usb_host_endpoint.hcpriv as a struct lkpi_usb_be_ep *
	 * and hands it to the backend, which reads ITS hcpriv as the imported
	 * stack's struct usbh_endpoint *. One free releases both.
	 */
	be = kzalloc(sizeof(*be) +
	    sizeof(*be_eps) * (n_ep != 0 ? n_ep : 1), GFP_KERNEL);
	if (dev == NULL || intf == NULL || hostif == NULL || eps == NULL ||
	    be == NULL)
		goto fail;
	be_eps = (struct lkpi_usb_be_ep *)(be + 1);
	be->hcpriv = hport;
	be->port = hport->port;

	hostif->endpoint = eps;
	hostif->num_endpoints = (int)n_ep;
	memcpy(&hostif->desc, &alt->intf_desc, sizeof(hostif->desc));

	n_ep = 0;
	for (i = 0; i < CONFIG_USBHOST_MAX_ENDPOINTS; i++) {
		if (alt->ep[i].ep_desc.bLength == 0)
			continue;
		memcpy(&eps[n_ep].desc, &alt->ep[i].ep_desc,
		    sizeof(eps[n_ep].desc));
		be_eps[n_ep].hcpriv = &alt->ep[i];
		eps[n_ep].hcpriv = &be_eps[n_ep];
		eps[n_ep].enabled = true;
		n_ep++;
	}

	dev->devnum = hport->dev_addr;
	dev->speed = hport->speed;
	dev->descriptor = hport->device_desc;
	dev->_vendor = hport->device_desc.idVendor;
	dev->_product = hport->device_desc.idProduct;

	intf->altsetting = hostif;
	intf->cur_altsetting = hostif;
	intf->num_altsetting = 1;
	intf->dev.name = "lkpiu";	/* one claimed device per image */

	lkpi_usb_device_bind(dev, intf, be);
	*intf_out = intf;
	return dev;

fail:
	kfree(dev);
	kfree(intf);
	kfree(hostif);
	kfree(eps);
	kfree(be);
	return NULL;
}

static void
lkpi_usbh_free_device(struct usb_device *dev)
{
	struct usb_interface *intf;

	if (dev == NULL)
		return;
	intf = (struct usb_interface *)dev->_intf;
	kfree(dev->_hport);		/* the engine-level port built with the device */
	if (intf != NULL) {
		if (intf->cur_altsetting != NULL) {
			kfree(intf->cur_altsetting->endpoint);
			kfree(intf->cur_altsetting);
		}
		kfree(intf);
	}
	kfree(dev);
}

/*
 * The wireless hook: vendor-specific interfaces (ff/ff/ff). This board's
 * 8822BU presents interface 2 as ff/ff/ff (interfaces 0/1 are the BT
 * 0xe0/0x01/0x01 pair, measured in runs/stack/2026-12-10-s4-e2), so the
 * class triple is the match; the real chip matching is the driver's id_table,
 * run by lkpi_usb_probe_drivers() on the Linux view this hook builds.
 *
 * The guard: 0bda:1a2b is the same dongle's CD-ROM personality. Its interface
 * is not the vendor-specific triple, so the class match already misses it;
 * the VID/PID backstop is kept so a device whose personality flips while the
 * walk is in flight can never be probed by this hook.
 */
static int
lkpi_wlan_connect(struct usbh_hubport *hport, uint8_t intf)
{
	struct usb_device *dev;
	struct usb_interface *intfp = NULL;
	int ret;

	if (!hport->connected)
		/* a personality flip bounces the device: one connect fires
		 * against the hubport whose teardown is already in flight */
		return -USB_ERR_NODEV;
	if (hport->device_desc.idVendor == 0x0bda &&
	    hport->device_desc.idProduct == 0x1a2b)
		return -USB_ERR_NODEV;

	/* Name the controller, hub and port in the claim line so a board log
	 * answers "which bus claimed it" without a second discovery run. */
	lkpi_printf(ULOG_INFO_LEVEL,
	    "usbh: lkpiwlan claim %04x:%04x bus=%u hub=%u port=%u intf=%u spd=%u\n",
	    hport->device_desc.idVendor, hport->device_desc.idProduct,
	    (unsigned)(hport->bus != NULL ? hport->bus->busid : 0u),
	    (unsigned)(hport->parent != NULL ? hport->parent->index : 0u),
	    (unsigned)hport->port, (unsigned)intf, (unsigned)hport->speed);

	dev = lkpi_usbh_build_device(hport, intf, &intfp);
	if (dev == NULL)
		return -USB_ERR_NOMEM;

	/* Remember the Linux view on the interface: the disconnect hook runs
	 * before the hubport is torn down and reads it back. */
	hport->config.intf[intf].priv = dev;

	ret = lkpi_usb_probe_drivers(intfp);
	if (ret != 0) {
		lkpi_printf(ULOG_ERROR_LEVEL,
		    "usbh: usb_driver probe failed (ret %d) for %04x:%04x\n",
		    ret, dev->_vendor, dev->_product);
		hport->config.intf[intf].priv = NULL;
		lkpi_usbh_free_device(dev);
		return -USB_ERR_INVAL;
	}
	return 0;
}

static int
lkpi_wlan_disconnect(struct usbh_hubport *hport, uint8_t intf)
{
	struct usb_device *dev = hport->config.intf[intf].priv;

	if (dev == NULL)
		return 0;
	hport->config.intf[intf].priv = NULL;
	lkpi_usb_disconnect_drivers((struct usb_interface *)dev->_intf);
	lkpi_usbh_free_device(dev);
	return 0;
}

static const struct usbh_class_driver lkpi_wlan_class_driver = {
	.driver_name = "lkpiwlan",
	.driver_desc = "Linux usb_driver probes on the linuxkpi usb layer",
	.connect = lkpi_wlan_connect,
	.disconnect = lkpi_wlan_disconnect,
};

CLASS_INFO_DEFINE const struct usbh_class_info lkpi_wlan_class_info = {
	.match_flags = USB_CLASS_MATCH_INTF_CLASS |
	    USB_CLASS_MATCH_INTF_SUBCLASS | USB_CLASS_MATCH_INTF_PROTOCOL,
	.bInterfaceClass = 0xff,
	.bInterfaceSubClass = 0xff,
	.bInterfaceProtocol = 0xff,
	.class_driver = &lkpi_wlan_class_driver,
};
