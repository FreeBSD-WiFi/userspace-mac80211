/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * RTL8821CU ZeroCD StandardEject over the BSP libusb API.
 *
 * Protocol source: usb-modeswitch 2.6.2-2 switchSendMessage()/StandardEject,
 * recorded in runs/rtw88/2026-12-15-8821cu-ehci/modeswitch-protocol.md.
 * Four 31-byte UFI CBWs are sent to the ZeroCD bulk-OUT endpoint; after each
 * CBW a 13-byte CSW is read.  The device normally disappears on the third
 * message, so a failed send/read stops the sequence and is not an error by
 * itself as long as c820 re-enumerates.  The helper claims interface 0 and
 * discovers the bulk endpoints from the device's own descriptors.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "wifi_chip.h"
#include "wifi_zerocd.h"

#if WIFI_CHIP_HAS_ZEROCD

#include "lkpi_usb_libusb.h"

#define ZCD_FIRST_WAIT_MS	10000U
#define ZCD_REENUM_WAIT_MS	10000U
#define ZCD_POLL_MS		100U
#define ZCD_BULK_TIMEOUT_MS	3000U

#define ZCD_EP_OUT	0U
#define ZCD_EP_IN	1U
#define ZCD_MSG_LEN	31U
#define ZCD_CSW_LEN	13U

/* usb_modeswitch 2.6.2 StandardEject, messages 1..4 (hex). */
static const char *const zcd_messages[] = {
	"5553424387654321000000000000061e000000000000000000000000000000",
	"5553424397654321000000000000061b000000020000000000000000000000",
	"5553424387654321000000000001061e000000000000000000000000000000",
	"5553424397654321000000000001061b000000020000000000000000000000",
};

static int
hex_nibble(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int
hex_to_bytes(const char *hex, uint8_t *out, unsigned int len)
{
	unsigned int i;

	if (strlen(hex) != len * 2U)
		return -1;
	for (i = 0U; i < len; i++) {
		int hi = hex_nibble(hex[i * 2U]);
		int lo = hex_nibble(hex[i * 2U + 1U]);

		if (hi < 0 || lo < 0)
			return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return 0;
}

/* Report whether the target (c820) and/or ZeroCD (1a2b) identity is present. */
static int
zcd_presence(const char *tag, int *target, int *zerocd)
{
	libusb_device **list = NULL;
	ssize_t n, i;

	*target = 0;
	*zerocd = 0;
	n = libusb_get_device_list(NULL, &list);
	if (n < 0) {
		usb_console_line("%s: zcd list rc=%d", tag, (int)n);
		return -1;
	}
	for (i = 0; i < n; i++) {
		struct libusb_device_descriptor dd;

		if (libusb_get_device_descriptor(list[i], &dd) != 0)
			continue;
		if (dd.idVendor == WIFI_CHIP_VID && dd.idProduct == WIFI_CHIP_PID)
			*target = 1;
		else if (dd.idVendor == WIFI_CHIP_ZEROCD_VID &&
		    dd.idProduct == WIFI_CHIP_ZEROCD_PID)
			*zerocd = 1;
	}
	libusb_free_device_list(list, 1);
	return 0;
}

static int
zcd_wait_for(const char *tag, int want_target, unsigned int timeout_ms)
{
	unsigned int waited = 0U;

	while (waited <= timeout_ms) {
		int target = 0, zerocd = 0;

		if (zcd_presence(tag, &target, &zerocd) == 0) {
			if (want_target && target) {
				usb_console_line("%s: zcd target vid=%04x pid=%04x",
				    tag, WIFI_CHIP_VID, WIFI_CHIP_PID);
				return 1;
			}
			if (!want_target && (zerocd || target)) {
				if (target)
					usb_console_line("%s: zcd target vid=%04x pid=%04x",
					    tag, WIFI_CHIP_VID, WIFI_CHIP_PID);
				else
					usb_console_line("%s: zcd zero-cd vid=%04x pid=%04x",
					    tag, WIFI_CHIP_ZEROCD_VID,
					    WIFI_CHIP_ZEROCD_PID);
				return 1;
			}
		}
		if (waited >= timeout_ms)
			break;
		(void)osDelay(ZCD_POLL_MS);
		waited += ZCD_POLL_MS;
	}
	return 0;
}

static int
zcd_find_endpoints(libusb_device *ldev, uint8_t *out_ep, uint8_t *in_ep,
    uint8_t *if_class, unsigned int *if_no)
{
	struct libusb_config_descriptor *cfg = NULL;
	unsigned int i, j, k;
	int found = 0;

	*out_ep = 0U;
	*in_ep = 0U;
	*if_class = 0U;
	*if_no = 0U;
	if (libusb_get_config_descriptor(ldev, 0, &cfg) != 0 || cfg == NULL)
		return -1;
	for (i = 0U; i < (unsigned int)cfg->bNumInterfaces && !found; i++) {
		for (j = 0U; j < (unsigned int)cfg->interface[i].num_altsetting; j++) {
			const struct libusb_interface_descriptor *alt =
			    &cfg->interface[i].altsetting[j];

			if (alt->bInterfaceNumber != 0U)
				continue;
			*if_no = alt->bInterfaceNumber;
			*if_class = alt->bInterfaceClass;
			for (k = 0U; k < (unsigned int)alt->bNumEndpoints; k++) {
				const struct libusb_endpoint_descriptor *ep =
				    &alt->endpoint[k];

				if ((ep->bmAttributes & 0x03U) != 0x02U)
					continue;
				if ((ep->bEndpointAddress & 0x80U) == 0U) {
					if (*out_ep == 0U)
						*out_ep = ep->bEndpointAddress;
				} else if (*in_ep == 0U) {
					*in_ep = ep->bEndpointAddress;
				}
			}
			if (*out_ep != 0U && *in_ep != 0U)
				found = 1;
		}
	}
	libusb_free_config_descriptor(cfg);
	return found ? 0 : -1;
}

static int
zcd_eject(const char *tag)
{
	libusb_device **list = NULL;
	libusb_device *ldev = NULL;
	libusb_device_handle *handle = NULL;
	ssize_t n, i;
	uint8_t out_ep = 0U, in_ep = 0U, if_class = 0U;
	unsigned int if_no = 0U;
	int rc = -1;
	unsigned int m;

	n = libusb_get_device_list(NULL, &list);
	if (n < 0) {
		usb_console_line("%s: zcd open list rc=%d", tag, (int)n);
		return -1;
	}
	for (i = 0; i < n; i++) {
		struct libusb_device_descriptor dd;

		if (libusb_get_device_descriptor(list[i], &dd) != 0)
			continue;
		if (dd.idVendor == WIFI_CHIP_ZEROCD_VID &&
		    dd.idProduct == WIFI_CHIP_ZEROCD_PID) {
			ldev = list[i];
			break;
		}
	}
	if (ldev == NULL) {
		usb_console_line("%s: zcd device disappeared before open", tag);
		libusb_free_device_list(list, 1);
		return -1;
	}
	if (zcd_find_endpoints(ldev, &out_ep, &in_ep, &if_class, &if_no) != 0) {
		usb_console_line("%s: zcd no bulk endpoints on interface 0", tag);
		libusb_free_device_list(list, 1);
		return -1;
	}
	usb_console_line("%s: zcd interface=%u class=%02x out=%02x in=%02x",
	    tag, if_no, if_class, out_ep, in_ep);

	handle = libusb_open_device_with_vid_pid(NULL, WIFI_CHIP_ZEROCD_VID,
	    WIFI_CHIP_ZEROCD_PID);
	if (handle == NULL) {
		usb_console_line("%s: zcd open failed", tag);
		libusb_free_device_list(list, 1);
		return -1;
	}
	libusb_free_device_list(list, 1);
	list = NULL;

	if (libusb_claim_interface(handle, (int)if_no) != 0) {
		usb_console_line("%s: zcd claim interface %u failed", tag, if_no);
		goto out;
	}

	for (m = 0U; m < sizeof(zcd_messages) / sizeof(zcd_messages[0]); m++) {
		/* EHCI's DCACHE build asserts the URB transfer buffer is
		 * CONFIG_USB_ALIGN_SIZE (64) aligned; a stack array is not. */
		uint8_t msg[ZCD_MSG_LEN] __attribute__((aligned(64)));
		uint8_t csw[ZCD_CSW_LEN] __attribute__((aligned(64)));
		int transferred = 0;
		int got = 0;
		int src;

		if (hex_to_bytes(zcd_messages[m], msg, ZCD_MSG_LEN) != 0) {
			usb_console_line("%s: zcd message %u malformed", tag, m + 1U);
			goto out;
		}
		src = libusb_bulk_transfer(handle, out_ep, msg, (int)ZCD_MSG_LEN,
		    &transferred, ZCD_BULK_TIMEOUT_MS);
		if (src != 0 || transferred != (int)ZCD_MSG_LEN) {
			usb_console_line("%s: zcd message %u send rc=%d len=%d",
			    tag, m + 1U, src, transferred);
			break;
		}
		usb_console_line("%s: zcd message %u sent", tag, m + 1U);
		src = libusb_bulk_transfer(handle, in_ep, csw, (int)ZCD_CSW_LEN,
		    &got, ZCD_BULK_TIMEOUT_MS);
		if (src != 0 || got < (int)ZCD_CSW_LEN) {
			usb_console_line("%s: zcd csw %u rc=%d len=%d",
			    tag, m + 1U, src, got);
			break;
		}
		usb_console_line("%s: zcd csw %u status=%u", tag, m + 1U,
		    csw[ZCD_CSW_LEN - 1U]);
	}

	/* The device may already be gone; release/close on a vanished port is
	 * allowed to fail, and the caller only trusts the re-enumeration wait. */
	(void)libusb_release_interface(handle, (int)if_no);
	rc = 0;

out:
	if (handle != NULL)
		libusb_close(handle);
	if (list != NULL)
		libusb_free_device_list(list, 1);
	return rc;
}

int
wifi_zerocd_ensure(const char *tag, int *switched)
{
	int target = 0, zerocd = 0;

	if (switched != NULL)
		*switched = 0;

	/* The hub thread enumerates asynchronously after after_start(); wait
	 * for the card to show either personality before deciding. */
	if (!zcd_wait_for(tag, 0, ZCD_FIRST_WAIT_MS)) {
		usb_console_line("%s: zcd FAIL no device on bus", tag);
		return -1;
	}
	if (zcd_presence(tag, &target, &zerocd) != 0) {
		usb_console_line("%s: zcd FAIL presence read", tag);
		return -1;
	}
	if (target) {
		usb_console_line("%s: zcd already target, skip eject", tag);
		return 0;
	}
	if (!zerocd) {
		usb_console_line("%s: zcd FAIL neither target nor zero-cd", tag);
		return -1;
	}

	usb_console_line("%s: zcd eject begin", tag);
	if (zcd_eject(tag) != 0) {
		usb_console_line("%s: zcd FAIL eject transport", tag);
		return -1;
	}
	if (switched != NULL)
		*switched = 1;
	if (!zcd_wait_for(tag, 1, ZCD_REENUM_WAIT_MS)) {
		usb_console_line("%s: zcd FAIL target did not re-enumerate", tag);
		return -1;
	}
	usb_console_line("%s: zcd switched to c820", tag);
	return 0;
}

#endif /* WIFI_CHIP_HAS_ZEROCD */
