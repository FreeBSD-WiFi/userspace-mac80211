/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdlib.h>
#include <string.h>
#include "libusb.h"

#define FAKE_MAX_ACTIVE 32
static struct libusb_transfer *active[FAKE_MAX_ACTIVE];
static int n_active;
static int control_rc;
static int bulk_rc;
static int submit_rc;
/* the completion the "controller" has produced but no interrupt carried:
 * armed by the test, delivered by libusb_poll_device() */
static struct libusb_transfer *poll_target;
static int cancel_deferred;
static unsigned int poll_calls;
static unsigned int poll_hits;

void libusb_get_bite_stats(struct libusb_bite_stats *out)
{
    if (out != NULL)
        memset(out, 0, sizeof(*out));
}

void fake_libusb_reset(void)
{
	memset(active, 0, sizeof(active));
	n_active = 0;
	control_rc = 0;
	bulk_rc = 0;
	submit_rc = 0;
	poll_target = NULL;
	poll_calls = 0;
	poll_hits = 0;
	cancel_deferred = 0;
}

void fake_libusb_poll_arm(struct libusb_transfer *transfer)
{
	poll_target = transfer;
}

void fake_libusb_set_cancel_deferred(int on) { cancel_deferred = on; }
void fake_libusb_set_control_rc(int rc) { control_rc = rc; }
void fake_libusb_set_bulk_rc(int rc) { bulk_rc = rc; }
void fake_libusb_set_submit_rc(int rc) { submit_rc = rc; }

struct libusb_transfer *fake_libusb_active(void)
{
	return n_active > 0 ? active[0] : NULL;
}

int fake_libusb_active_count(void)
{
	return n_active;
}

void fake_libusb_complete(struct libusb_transfer *transfer,
    enum libusb_transfer_status status, int actual)
{
	int i;

	for (i = 0; i < n_active; i++) {
		if (active[i] == transfer) {
			memmove(&active[i], &active[i + 1],
			    (size_t)(n_active - i - 1) * sizeof(active[0]));
			n_active--;
			break;
		}
	}
	transfer->status = status;
	transfer->actual_length = actual;
	if (transfer->callback != NULL)
		transfer->callback(transfer);
}

struct libusb_transfer *libusb_alloc_transfer(int iso_packets)
{
	(void)iso_packets;
	return calloc(1, sizeof(struct libusb_transfer));
}

void libusb_free_transfer(struct libusb_transfer *transfer)
{
	free(transfer);
}

static void fill(struct libusb_transfer *t, libusb_device_handle *h,
    unsigned char ep, unsigned char *buf, int len,
    libusb_transfer_cb_fn cb, void *user, unsigned int timeout)
{
	t->dev_handle = h;
	t->endpoint = ep;
	t->buffer = buf;
	t->length = len;
	t->callback = cb;
	t->user_data = user;
	t->timeout = timeout;
	t->status = LIBUSB_TRANSFER_COMPLETED;
	t->actual_length = 0;
}

void libusb_fill_bulk_transfer(struct libusb_transfer *t,
    libusb_device_handle *h, unsigned char ep, unsigned char *buf, int len,
    libusb_transfer_cb_fn cb, void *user, unsigned int timeout)
{
	fill(t, h, ep, buf, len, cb, user, timeout);
	t->type = 2;
}

void libusb_fill_interrupt_transfer(struct libusb_transfer *t,
    libusb_device_handle *h, unsigned char ep, unsigned char *buf, int len,
    libusb_transfer_cb_fn cb, void *user, unsigned int timeout)
{
	fill(t, h, ep, buf, len, cb, user, timeout);
	t->type = 3;
}

int libusb_submit_transfer(struct libusb_transfer *transfer)
{
	if (submit_rc != 0)
		return submit_rc;
	if (n_active >= FAKE_MAX_ACTIVE)
		return LIBUSB_ERROR_BUSY;
	active[n_active++] = transfer;
	return 0;
}

/* The controller's completion path run from the caller's thread: the transfer
 * armed by the test is the completion that is already waiting in the event
 * ring, so this is the "lost interrupt" the seam is meant to recover. */
int libusb_poll_device(libusb_device_handle *dev_handle)
{
	(void)dev_handle;
	poll_calls++;
	if (poll_target != NULL) {
		struct libusb_transfer *transfer = poll_target;

		poll_target = NULL;
		poll_hits++;
		fake_libusb_complete(transfer, LIBUSB_TRANSFER_COMPLETED, 20);
	}
	return LIBUSB_SUCCESS;
}

void libusb_get_poll_stats(struct libusb_poll_stats *out)
{
	if (out == NULL) {
		return;
	}
	out->polls = poll_calls;
	out->hits = poll_hits;
}

int libusb_cancel_transfer(struct libusb_transfer *transfer)
{
	int i;

	for (i = 0; i < n_active; i++) {
		if (active[i] == transfer) {
			if (cancel_deferred)
				return 0; /* the test delivers the completion */
			fake_libusb_complete(transfer, LIBUSB_TRANSFER_CANCELLED, 0);
			return 0;
		}
	}
	return LIBUSB_ERROR_NOT_FOUND;
}

int libusb_control_transfer(libusb_device_handle *h, uint8_t bm,
    uint8_t req, uint16_t val, uint16_t idx, unsigned char *data,
    uint16_t len, unsigned int timeout)
{
	(void)h; (void)bm; (void)req; (void)val; (void)idx; (void)data;
	(void)timeout;
	if (control_rc < 0)
		return control_rc;
	return len;
}

int libusb_bulk_transfer(libusb_device_handle *h, unsigned char ep,
    unsigned char *data, int len, int *transferred, unsigned int timeout)
{
	(void)h; (void)ep; (void)data; (void)len; (void)timeout;
	if (bulk_rc < 0) {
		if (transferred) *transferred = 0;
		return bulk_rc;
	}
	if (transferred) *transferred = len;
	return 0;
}

int libusb_interrupt_transfer(libusb_device_handle *h, unsigned char ep,
    unsigned char *data, int len, int *transferred, unsigned int timeout)
{
	return libusb_bulk_transfer(h, ep, data, len, transferred, timeout);
}
