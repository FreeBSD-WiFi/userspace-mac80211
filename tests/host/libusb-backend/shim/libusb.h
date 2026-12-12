/* SPDX-License-Identifier: BSD-3-Clause */
/* Host-test fake of the BSP libusb API (only the calls the backend makes). */
#ifndef _FAKE_LIBUSB_H_
#define _FAKE_LIBUSB_H_
#include <stdint.h>
#include <stddef.h>

typedef struct libusb_context libusb_context;
typedef struct libusb_device libusb_device;
typedef struct libusb_device_handle libusb_device_handle;
struct libusb_transfer;

enum libusb_error {
	LIBUSB_SUCCESS = 0,
	LIBUSB_ERROR_IO = -1,
	LIBUSB_ERROR_INVALID_PARAM = -2,
	LIBUSB_ERROR_NO_DEVICE = -4,
	LIBUSB_ERROR_NOT_FOUND = -5,
	LIBUSB_ERROR_BUSY = -6,
	LIBUSB_ERROR_TIMEOUT = -7,
	LIBUSB_ERROR_OVERFLOW = -8,
	LIBUSB_ERROR_PIPE = -9,
	LIBUSB_ERROR_NO_MEM = -11,
	LIBUSB_ERROR_NOT_SUPPORTED = -12
};

enum libusb_transfer_status {
	LIBUSB_TRANSFER_COMPLETED,
	LIBUSB_TRANSFER_ERROR,
	LIBUSB_TRANSFER_TIMED_OUT,
	LIBUSB_TRANSFER_CANCELLED,
	LIBUSB_TRANSFER_STALL,
	LIBUSB_TRANSFER_NO_DEVICE,
	LIBUSB_TRANSFER_OVERFLOW
};

typedef void (*libusb_transfer_cb_fn)(struct libusb_transfer *transfer);

struct libusb_transfer {
	libusb_device_handle *dev_handle;
	uint8_t flags;
	uint8_t endpoint;
	uint8_t type;
	unsigned int timeout;
	enum libusb_transfer_status status;
	int length;
	int actual_length;
	libusb_transfer_cb_fn callback;
	void *user_data;
	unsigned char *buffer;
};

struct libusb_transfer *libusb_alloc_transfer(int iso_packets);
void libusb_free_transfer(struct libusb_transfer *transfer);
void libusb_fill_bulk_transfer(struct libusb_transfer *transfer,
    libusb_device_handle *dev_handle, unsigned char endpoint,
    unsigned char *buffer, int length, libusb_transfer_cb_fn callback,
    void *user_data, unsigned int timeout);
void libusb_fill_interrupt_transfer(struct libusb_transfer *transfer,
    libusb_device_handle *dev_handle, unsigned char endpoint,
    unsigned char *buffer, int length, libusb_transfer_cb_fn callback,
    void *user_data, unsigned int timeout);
int libusb_submit_transfer(struct libusb_transfer *transfer);
int libusb_cancel_transfer(struct libusb_transfer *transfer);
int libusb_control_transfer(libusb_device_handle *dev_handle,
    uint8_t bmRequestType, uint8_t bRequest, uint16_t wValue,
    uint16_t wIndex, unsigned char *data, uint16_t wLength,
    unsigned int timeout);
int libusb_bulk_transfer(libusb_device_handle *dev_handle,
    unsigned char endpoint, unsigned char *data, int length, int *transferred,
    unsigned int timeout);
int libusb_interrupt_transfer(libusb_device_handle *dev_handle,
    unsigned char endpoint, unsigned char *data, int length, int *transferred,
    unsigned int timeout);

/* the lost-completion seam: run the controller's completion path from the
 * caller's thread, and the counters that tell a lost interrupt from a device
 * that merely had data at that instant */
struct libusb_poll_stats {
	unsigned int polls;
	unsigned int hits;
};
int libusb_poll_device(libusb_device_handle *dev_handle);
void libusb_get_poll_stats(struct libusb_poll_stats *out);

/* test control */
void fake_libusb_reset(void);
struct libusb_transfer *fake_libusb_active(void);
int fake_libusb_active_count(void);
void fake_libusb_complete(struct libusb_transfer *transfer,
    enum libusb_transfer_status status, int actual);
void fake_libusb_set_control_rc(int rc);
void fake_libusb_set_bulk_rc(int rc);
/* force the next libusb_submit_transfer() calls to fail with rc (the failed
 * submit's slot release is what the ledger's RELEASE transition records) */
void fake_libusb_set_submit_rc(int rc);
void fake_libusb_poll_arm(struct libusb_transfer *transfer);
/* 1 = cancel returns 0 and leaves the completion for the test to
 * deliver later (the real adapter's event-thread handoff shape) */
void fake_libusb_set_cancel_deferred(int on);
/* T2 BITE: the target adapter's completion-context census; the host fake
 * reports zeros (the measurements are a board-only arm). */
struct libusb_bite_stats {
    unsigned long n;
    unsigned long long waitup_to_cb_us;
    unsigned long waitup_to_cb_max_us;
    unsigned long long cb_to_evt_us;
    unsigned long cb_to_evt_max_us;
};
void libusb_get_bite_stats(struct libusb_bite_stats *out);

#endif
