/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * lkpi_usb_libusb.h - the RTOS libusb backend of the stable lkpi_usb_be_ops
 * seam (ADR-0005).
 *
 * The backend is deliberately small: the engine owns urbs, queues and
 * lifetime; this file maps the three seam operations onto the BSP's libusb
 * API and carries one endpoint context per claimed endpoint.
 */
#ifndef LKPI_USB_LIBUSB_H
#define LKPI_USB_LIBUSB_H

#include <stdint.h>

#include "lkpi_clockid.h"
#include "lkpi_usb_backend.h"
#include "os/cmsis2/cmsis2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LKPI_USB_LIBUSB_SLOTS	32

struct usb_device;
struct usb_interface;

/* one claimed endpoint: the engine's be_ep.hcpriv points here */
struct lkpi_usb_libusb_ep {
	uint8_t		addr;
	uint8_t		type;		/* USB_ENDPOINT_XFER_* */
	uint16_t	maxp;
};

struct lkpi_usb_libusb_slot {
	int				state;	/* 0 free, 1 active, 2 completing */
	struct lkpi_usb_libusb		*ctx;
	struct libusb_transfer		*xfer;
	struct libusb_transfer		*zlp;
	struct lkpi_usb_be_urb		*be;
	osSemaphoreId_t			killed;
	int				kill_wait;
	int				zlp_pending;
	int				data_actual;
	int				data_status;
	void				*bounce;
	int				bounce_in;
};

struct lkpi_usb_libusb {
	libusb_device_handle		*handle;
	osMutexId_t			lock;
	struct lkpi_usb_libusb_slot	slots[LKPI_USB_LIBUSB_SLOTS];

	/* filled by the class hook; the backend only reads handle */
	struct usb_device		*udev;
	struct usb_interface		*intf;
	struct lkpi_usb_be_hubport	*hport;
	void				*build;
	uint8_t				intfno;
};

/*
 * Transport counters for the S5 four-layer census: every URB the engine hands
 * to this backend, every completion it delivers, and the byte counts split by
 * direction. They are read-only observations (no data-path decision reads
 * them); a counter reset is offered so the join case can exclude the known
 * first-firmware-boot reset/re-enumerate from E7's post-attach window.
 */
struct lkpi_usb_libusb_stats {
	unsigned long	submits;
	unsigned long	completions;
	unsigned long	errors;
	unsigned long	timeouts;	/* -110 class: the E7 signal */
	unsigned long	cancels;
	unsigned long long bytes_out;
	unsigned long long bytes_in;
};

void lkpi_usb_libusb_stats_get(struct lkpi_usb_libusb_stats *out);
void lkpi_usb_libusb_stats_reset(void);

int lkpi_usb_libusb_init(struct lkpi_usb_libusb *ctx,
	    libusb_device_handle *handle);
void lkpi_usb_libusb_fini(struct lkpi_usb_libusb *ctx);
int lkpi_usb_libusb_active_slots(struct lkpi_usb_libusb *ctx);
const struct lkpi_usb_be_ops *lkpi_usb_libusb_be_ops(void);

/*
 * Class hook: enumerate 0bda:b82c, claim interface `intf`, build the Linux
 * usb_device/usb_interface view, register the backend and run the driver
 * registry's probe. Returns 0 when a driver claimed the interface, or a
 * negative errno. `lctx` is the BSP libusb context (libusb_init).
 */
int lkpi_usb_libusb_attach(libusb_context *lctx, uint16_t vid, uint16_t pid,
	    uint8_t intf);
void lkpi_usb_libusb_detach(void);
int lkpi_usb_libusb_attached(void);

#ifdef __cplusplus
}
#endif

#endif /* LKPI_USB_LIBUSB_H */
