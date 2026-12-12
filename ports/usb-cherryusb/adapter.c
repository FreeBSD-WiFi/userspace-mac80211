/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    adapter.c
 * @brief   The direct CherryUSB backend of the linuxkpi USB seam.
 *
 * The linuxkpi USB engine is the adapter-neutral core (lkpi_usb_backend.h):
 * submit, kill and a synchronous control transfer. This file maps those three
 * operations onto the imported CherryUSB host stack, with the completion
 * delivered straight from the controller's completion context and a static
 * non-cacheable transfer stage for every DMA buffer that did not already live
 * in the window.
 *
 * Why a direct backend exists: the sibling libre linux-dev line runs the same
 * engine through this shape on this board's DWC3 xHCI (documented prior, not
 * this repository's measurement). The libusb path keeps its request table,
 * event thread and 2 s kill wait; this path removes them so the same rtw88
 * workload can be compared with only the backend as the variable.
 *
 * Shape reference: project_linux_wcam/freewificam
 * components/liblinux80211/ports/usb-cherryusb/adapter.c at pin 57a7fb13
 * (BSD-3-Clause); it was written against a different CherryUSB revision and
 * is adapted here, not copied:
 *   - our struct usbh_urb.ep is a struct usbh_endpoint * (its was a
 *     descriptor pointer), so the endpoint is recovered through
 *     be_ep.hcpriv and its ep_desc is read from there;
 *   - our struct usbh_urb has no data_toggle field; the toggle is carried on
 *     struct usbh_endpoint and synchronised with the engine's be_ep;
 *   - the sibling's ep0-probe/aggregate-snapshot/controller-report helpers
 *     have no consumer in this image and are not carried.
 *
 * Completion contract: an asynchronous submit passes a wrapper completion to
 * the stack; the controller's completion context copies a staged IN transfer
 * back, fills actual_length/errorcode on the seam urb and calls the engine's
 * completion exactly once (a second call for the same transfer is counted and
 * dropped). A synchronous submit blocks in the stack and never calls a
 * completion; its outcome is placed in the seam urb and returned. Kill lets
 * the stack deliver the one completion itself; the stack's shutdown code is
 * translated to the seam's CANCELLED so the engine reports -ENOENT.
 *
 * Compile-time geometry is in lkpi_usb_cherryusb.h; lkpi_usb_cherryusb_init()
 * validates the stage alignment and installs the be_ops.
 */

#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "lkpi_usb_backend.h"
#include "lkpi_usb_cherryusb.h"

/* The seam's contract header and the imported stack define a handful of the
 * same utility macros. MIN/MAX/ARRAY_SIZE are #ifndef-guarded on the stack's
 * side and settle quietly; DIV_ROUND_CLOSEST is not, so release its spelling
 * before the stack headers are seen. This file uses neither. */
#undef DIV_ROUND_CLOSEST

#include "usbh_core.h"
#include "usb_errno.h"
#include "usb_glue.h"
#include "usb_domain.h"
#include "os/cmsis2/cmsis2.h"

/* ------------------------------------------------------------------ */
/* geometry                                                            */
/* ------------------------------------------------------------------ */

#define LKPI_CHU_CACHE_LINE	64

_Static_assert(CONFIG_LKPI_USB_CHERRYUSB_SLOTS > 0,
    "the transfer slot pool needs at least one slot");
_Static_assert(CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS > 0,
    "the stage pool needs at least one slot");
_Static_assert(CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE % LKPI_CHU_CACHE_LINE == 0,
    "a stage slot must be a whole number of cache lines");

/* The stack's zero-length delimiter bit. The xHCI port defines the same value;
 * keeping the fallback local keeps this adapter independent of a port header. */
#ifndef USBH_URB_ZERO_PACKET
#define USBH_URB_ZERO_PACKET	(1u << 0)
#endif

/* ------------------------------------------------------------------ */
/* counters                                                            */
/* ------------------------------------------------------------------ */

static struct lkpi_usb_chusb_stats chu_stats;

void
lkpi_usb_cherryusb_stats(struct lkpi_usb_chusb_stats *out)
{

	if (out == NULL)
		return;
	*out = chu_stats;
	out->stage_size = CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE;
	out->stage_slots = CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS;
}

/* ------------------------------------------------------------------ */
/* platform bindings and storage                                       */
/* ------------------------------------------------------------------ */

/* This is a port-layer file: it reaches the OS surface directly. The section is
 * the same short, never-sleeping mask the engine's own spinlocks take. */
static unsigned long
chu_lock(void)
{

	return (unsigned long)osCriticalEnter();
}

static void
chu_unlock(unsigned long flags)
{

	osCriticalExit((os_critical_state_t)flags);
}

/* The window's bounds (the linker script defines them; a link without them
 * leaves the region empty and every buffer is staged). */
extern unsigned char __noncacheable_start[] __attribute__((weak));
extern unsigned char __noncacheable_end[] __attribute__((weak));

static int
chu_in_window(const void *buf)
{
	uintptr_t a = (uintptr_t)buf;
	uintptr_t lo = (uintptr_t)__noncacheable_start;
	uintptr_t hi = (uintptr_t)__noncacheable_end;

	if (lo == 0 || hi == 0 || hi <= lo)
		return 0;
	return a >= lo && a < hi;
}

/* A request larger than a stage slot is refused every time the driver retries
 * it, so the counter alone hides the reason a transfer never completes. Name
 * the two numbers that decide it once. */
static void
chu_stage_overflow_report(unsigned int len)
{
	static int latched;

	if (latched)
		return;
	latched = 1;
	lkpi_printf(ULOG_ERROR_LEVEL,
	    "usbchu: transfer of %u bytes refused - a stage slot holds %u bytes "
	    "(raise CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE for this image)\n",
	    len, (unsigned int)CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE);
}

struct lkpi_chu_slot {
	struct usbh_urb		urb;		/* handed to the stack */
	struct lkpi_usb_be_urb	*be;		/* the seam's transfer */
	unsigned int		idx;		/* this slot's index (setup stage) */
	unsigned char		*stage;		/* staged buffer, NULL on pass-through */
	unsigned char		*user_buf;	/* caller's buffer, staged only */
	uint32_t		user_len;
	int			is_in;
	int			in_use;
	int			delivered;	/* completion already delivered */
	int			kill_in_flight;	/* a kill owns the completion */
	int			active_counted;	/* active_in/out already incremented */
};

static struct lkpi_chu_slot chu_slots[CONFIG_LKPI_USB_CHERRYUSB_SLOTS];

/* The setup packet is a DMA buffer the controller reads and must be aligned;
 * the seam lets the caller hand an unaligned 8-byte line, so each slot has its
 * own cache-line-aligned staging line. It stays cacheable: the stack cleans it
 * on submit. */
static unsigned char chu_setup[CONFIG_LKPI_USB_CHERRYUSB_SLOTS][LKPI_CHU_CACHE_LINE]
    __attribute__((aligned(LKPI_CHU_CACHE_LINE)));

/* The transfer stage: static, TD-aligned, in the non-cacheable window.  A
 * staged transfer needs no cache maintenance at all, which is why only buffers
 * already in this region pass through.
 *
 * The alignment is 32 KB, not just the cache line, for the same reason the
 * libusb staging block uses it: the xHCI port splits a TD at 64 KB TRB
 * boundaries, and a 32 KB receive buffer that crosses one becomes a two-TRB
 * TD.  The device ends most receives with a short packet inside the first
 * TRB; the port reaps the TD and the controller then fetches the leftover TRB
 * as a phantom TD whose completion arrives with no in-flight TD and is
 * dropped - a data frame the block-ack already ACKed, so the AP never
 * retransmits it and mac80211's reorder window stalls.  A 32 KB-aligned stage
 * starts at 0 or 32 KB modulo 64 KB, so a 32 KB transfer cannot cross.  The
 * F10 CHU baseline showed exactly this at a low rate (short_multi == multitrb
 * == drop_urb 29) with 6 s receive stalls; the libusb line's identical change
 * removed its stalls.  64 B (LKPI_CHU_CACHE_LINE) is the controller's cache
 * requirement and 32 KB is a multiple of it. */
#define LKPI_CHU_TD_ALIGN	0x8000
_Static_assert(CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE <= LKPI_CHU_TD_ALIGN,
    "a stage slot larger than the TD alignment could still cross a 64 KB boundary");
static unsigned char
    chu_stage[CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS]
	     [CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE]
    __attribute__((section(".noncacheable"), aligned(LKPI_CHU_TD_ALIGN)));
static unsigned int chu_stage_busy[CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS];

/* ------------------------------------------------------------------ */
/* the F10 URB transition ledger (WIFI_URBPROBE)                       */
/* ------------------------------------------------------------------ */

#ifndef WIFI_URBPROBE
#define WIFI_URBPROBE	0
#endif

enum {
	CHU_EV_ALLOC = 0,
	CHU_EV_SUBMIT = 1,
	CHU_EV_CB = 2,
	CHU_EV_DELIVER = 3,
	CHU_EV_KILL = 4,
	CHU_EV_REFUSE = 5,
	CHU_EV_DUP = 6,
	CHU_EV_RELEASE = 7,
};

#if WIFI_URBPROBE
#define CHU_EV_RING	128u

static struct lkpi_chu_urb_ev chu_ev[CHU_EV_RING];
static unsigned int chu_ev_head;
static unsigned long chu_ev_n;
static uint32_t chu_ev_seq;

/* One transition, recorded under the adapter's IRQ-off section (the same lock
 * the slot table uses).  Callable from the completion context and from the
 * submit/kill tasks; the fault dump takes the section too (osCriticalEnter is
 * a DAIF save/mask, no scheduler call). */
static void
chu_ev_record(unsigned int kind, const struct lkpi_chu_slot *slot,
    const struct lkpi_usb_be_urb *be, unsigned int len, int status)
{
	unsigned long flags = chu_lock();
	struct lkpi_chu_urb_ev *ev = &chu_ev[chu_ev_head];
	unsigned int ep = 0u;

	if (slot != NULL && slot->urb.ep != NULL)
		ep = slot->urb.ep->ep_desc.bEndpointAddress;
	ev->seq = chu_ev_seq++;
	ev->kind = (uint8_t)kind;
	ev->slot = slot != NULL ? (uint8_t)slot->idx : 0xffu;
	ev->dir = (slot != NULL && slot->is_in) ? 1u : 0u;
	ev->ep = (uint8_t)ep;
	ev->len = len;
	ev->status = status;
	ev->be = be;
	if (++chu_ev_head == CHU_EV_RING)
		chu_ev_head = 0u;
	if (chu_ev_n < 0xFFFFFFFFul)
		chu_ev_n++;
	chu_unlock(flags);
}

int
lkpi_chu_urb_ev_dump(struct lkpi_chu_urb_ev *out, int max)
{
	unsigned long flags = chu_lock();
	unsigned int n, start, i;

	if (out == NULL || max <= 0) {
		chu_unlock(flags);
		return 0;
	}
	n = chu_ev_n < (unsigned long)CHU_EV_RING ?
	    (unsigned int)chu_ev_n : CHU_EV_RING;
	if (n > (unsigned int)max)
		n = (unsigned int)max;
	start = (chu_ev_head + CHU_EV_RING - n) % CHU_EV_RING;
	for (i = 0u; i < n; i++)
		out[i] = chu_ev[(start + i) % CHU_EV_RING];
	chu_unlock(flags);
	return (int)n;
}
#else
static void
chu_ev_record(unsigned int kind, const struct lkpi_chu_slot *slot,
    const struct lkpi_usb_be_urb *be, unsigned int len, int status)
{
	(void)kind; (void)slot; (void)be; (void)len; (void)status;
}

int
lkpi_chu_urb_ev_dump(struct lkpi_chu_urb_ev *out, int max)
{
	(void)out; (void)max;
	return 0;
}
#endif /* WIFI_URBPROBE */

/* The fault-context slot read: no lock, no be dereference. */
int
lkpi_chu_slot_rows_raw(struct lkpi_chu_slot_row *out, int max)
{
	unsigned int i, n = 0u;

	if (out == NULL || max <= 0)
		return 0;
	for (i = 0u; i < CONFIG_LKPI_USB_CHERRYUSB_SLOTS &&
	    n < (unsigned int)max; i++) {
		const struct lkpi_chu_slot *slot = &chu_slots[i];
		struct lkpi_chu_slot_row *row = &out[n++];

		row->slot = i;
		row->in_use = slot->in_use;
		row->delivered = slot->delivered;
		row->kill_in_flight = slot->kill_in_flight;
		row->active_counted = slot->active_counted;
		row->is_in = slot->is_in;
		row->ep = slot->urb.ep != NULL ?
		    slot->urb.ep->ep_desc.bEndpointAddress : 0u;
		row->user_len = slot->user_len;
		row->be = slot->be;
	}
	return (int)n;
}

static struct lkpi_chu_slot *
chu_slot_get(void)
{
	unsigned long flags = chu_lock();
	unsigned int i;
	struct lkpi_chu_slot *slot = NULL;

	for (i = 0; i < CONFIG_LKPI_USB_CHERRYUSB_SLOTS; i++) {
		if (!chu_slots[i].in_use) {
			slot = &chu_slots[i];
			memset(&slot->urb, 0, sizeof(slot->urb));
			slot->be = NULL;
			slot->stage = NULL;
			slot->user_buf = NULL;
			slot->user_len = 0;
			slot->is_in = 0;
			slot->delivered = 0;
			slot->kill_in_flight = 0;
			slot->active_counted = 0;
			slot->idx = i;
			slot->in_use = 1;
			break;
		}
	}
	chu_unlock(flags);
	chu_ev_record(CHU_EV_ALLOC, slot, NULL, 0u, 0);
	return slot;
}

static void
chu_slot_put(struct lkpi_chu_slot *slot)
{
	unsigned long flags;

	chu_ev_record(CHU_EV_RELEASE, slot, slot->be, 0u, 0);
	flags = chu_lock();

	slot->be = NULL;
	slot->in_use = 0;
	chu_unlock(flags);
}

static unsigned char *
chu_stage_get(void)
{
	unsigned long flags = chu_lock();
	unsigned char *p = NULL;
	unsigned int i;

	for (i = 0; i < CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS; i++) {
		if (!chu_stage_busy[i]) {
			chu_stage_busy[i] = 1;
			p = chu_stage[i];
			break;
		}
	}
	chu_unlock(flags);
	return p;
}

static void
chu_stage_put(unsigned char *p)
{
	unsigned long flags;
	unsigned int i;

	if (p == NULL)
		return;
	flags = chu_lock();
	for (i = 0; i < CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS; i++) {
		if (chu_stage[i] == p) {
			chu_stage_busy[i] = 0;
			break;
		}
	}
	chu_unlock(flags);
}

/* Give a transfer its DMA buffer: pass the caller's pointer through when it
 * already lives in the non-cacheable window, stage it otherwise. On success the
 * slot carries the stage and the copy-back target; on refusal the stage is
 * already released and the return is a negative seam error. */
static int
chu_slot_prepare(struct lkpi_chu_slot *slot, struct lkpi_usb_be_urb *be, int is_in)
{
	unsigned int len = be->transfer_buffer_length;

	slot->is_in = is_in;
	if (len == 0)
		return 0;			/* no data stage at all */
	if (be->transfer_buffer == NULL) {
		chu_stats.refused++;
		return -LKPI_USB_BE_ERR_INVAL;
	}
	if (chu_in_window(be->transfer_buffer)) {
		chu_stats.stage_passthrough++;
		slot->urb.transfer_buffer = be->transfer_buffer;
		return 0;
	}
	if (len > CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE) {
		chu_stats.stage_overflow++;
		chu_stage_overflow_report(len);
		return -LKPI_USB_BE_ERR_NOMEM;
	}
	slot->stage = chu_stage_get();
	if (slot->stage == NULL) {
		chu_stats.stage_exhausted++;
		return -LKPI_USB_BE_ERR_NOMEM;
	}
	chu_stats.stage_staged++;
	slot->user_buf = be->transfer_buffer;
	slot->user_len = len;
	if (!is_in)
		memcpy(slot->stage, be->transfer_buffer, len);
	slot->urb.transfer_buffer = slot->stage;
	return 0;
}

/* An IN transfer's bytes go back to the caller (the driver callback reads them
 * next); the stage is released either way. */
static void
chu_slot_finish(struct lkpi_chu_slot *slot, int err)
{
	if (slot->stage == NULL)
		return;
	if (slot->is_in && err == 0 && slot->user_buf != NULL) {
		uint32_t actual = slot->urb.actual_length;
		uint32_t n = actual < slot->user_len ? actual : slot->user_len;

		if (n != 0)
			memcpy(slot->user_buf, slot->stage, n);
	}
	chu_stage_put(slot->stage);
	slot->stage = NULL;
	slot->user_buf = NULL;
	slot->user_len = 0;
}

static void
chu_slot_release(struct lkpi_chu_slot *slot)
{

	chu_stage_put(slot->stage);
	slot->stage = NULL;
	slot->user_buf = NULL;
	slot->user_len = 0;
}

/* The active counters are a property of the slot, not of the endpoint: a
 * completion, a failed submit and a kill must all release exactly one token. */
static void
chu_active_drop(struct lkpi_chu_slot *slot)
{

	if (!slot->active_counted)
		return;
	slot->active_counted = 0;
	if (slot->is_in) {
		if (chu_stats.active_in != 0u)
			chu_stats.active_in--;
	} else {
		if (chu_stats.active_out != 0u)
			chu_stats.active_out--;
	}
}

/* ------------------------------------------------------------------ */
/* the completion wrapper (async lane)                                 */
/* ------------------------------------------------------------------ */

/*
 * CherryUSB calls this from the controller's completion context with either the
 * byte count (errorcode == 0) or the negative error code. It fills the seam's
 * contract and calls the engine's completion exactly once per transfer.
 */
static void
chu_complete(void *arg, int nbytes)
{
	struct lkpi_chu_slot *slot = (struct lkpi_chu_slot *)arg;
	struct lkpi_usb_be_urb *be = slot->be;
	struct usbh_endpoint *ep = slot->urb.ep;
	int err = nbytes < 0 ? nbytes : 0;

	chu_ev_record(CHU_EV_CB, slot, be, nbytes > 0 ? (unsigned int)nbytes : 0u,
	    nbytes);

	/*
	 * The exactly-once guard. It catches a second completion arriving for
	 * the same transfer while the slot is still marked delivered. A
	 * completion arriving after the slot was reused for a new transfer
	 * cannot be told apart by an argument-only protocol; the engine's own
	 * in-flight claim is the second line there, and this adapter never
	 * fabricates a completion.
	 */
	if (be == NULL || slot->delivered) {
		chu_stats.complete_dropped++;
		chu_ev_record(CHU_EV_DUP, slot, be, 0u, nbytes);
		return;
	}
	slot->delivered = 1;

	/*
	 * A kill delivers this completion itself, and the HCD writes its own
	 * shutdown code for it. The seam's contract for a cancelled transfer is
	 * the CANCELLED code (the engine reports the Linux -ENOENT then).
	 */
	if (slot->kill_in_flight && err == -LKPI_USB_BE_ERR_SHUTDOWN) {
		err = -LKPI_USB_BE_ERR_CANCELLED;
		chu_stats.kill_translated++;
	}

	/*
	 * Directional census: a bulk-IN freeze and a bulk-OUT freeze look the
	 * same in a single completion counter, so the two directions carry
	 * their own counts and bytes.
	 */
	if (ep != NULL) {
		unsigned int type = USB_GET_ENDPOINT_TYPE(ep->ep_desc.bmAttributes);

		if (type == USB_ENDPOINT_TYPE_BULK) {
			unsigned int len = err == 0 ? (unsigned int)nbytes :
			    slot->urb.actual_length;

			if (slot->is_in) {
				chu_stats.rx_completes++;
				chu_stats.rx_last_len = len;
				if (err == 0)
					chu_stats.rx_bytes += len;
				else {
					chu_stats.rx_errors++;
					chu_stats.rx_last_err = err;
				}
			} else {
				chu_stats.tx_completes++;
				chu_stats.tx_last_len = len;
				if (err == 0)
					chu_stats.tx_bytes += len;
				else {
					chu_stats.tx_errors++;
					chu_stats.tx_last_err = err;
				}
			}
		}
		if (be->ep != &be->hport->ep0)
			be->ep->data_toggle = ep->data_toggle;
	}
	chu_active_drop(slot);

	be->actual_length = err == 0 ? (uint32_t)nbytes :
	    slot->urb.actual_length;
	be->errorcode = err;
	chu_slot_finish(slot, err);

	chu_stats.completed++;
	be->hcpriv = NULL;
	slot->be = NULL;
	slot->in_use = 0;

	chu_ev_record(CHU_EV_DELIVER, slot, be, be->actual_length,
	    err == 0 ? (int)be->actual_length : err);
	if (be->complete != NULL)
		be->complete(be->arg, err == 0 ? (int)be->actual_length : err);
}

/* ------------------------------------------------------------------ */
/* the seam operations                                                 */
/* ------------------------------------------------------------------ */

static int
chu_seam_submit(void *ctx, struct lkpi_usb_be_urb *be)
{
	struct usbh_hubport *hport;
	struct usbh_endpoint *ep = NULL;
	struct lkpi_chu_slot *slot;
	unsigned int type;
	uint32_t len;
	uint32_t mode_timeout;
	int is_in;
	int zlp = 0;
	int ret;

	(void)ctx;
	if (be == NULL || be->hport == NULL || be->ep == NULL) {
		chu_stats.refused++;
		chu_ev_record(CHU_EV_REFUSE, NULL, be, 0u,
		    -LKPI_USB_BE_ERR_INVAL);
		return -LKPI_USB_BE_ERR_INVAL;
	}
	hport = (struct usbh_hubport *)be->hport->hcpriv;
	if (hport == NULL) {
		chu_ev_record(CHU_EV_REFUSE, NULL, be, 0u,
		    -LKPI_USB_BE_ERR_NOTCONN);
		return -LKPI_USB_BE_ERR_NOTCONN;
	}

	len = be->transfer_buffer_length;
	if (be->ep == &be->hport->ep0) {
		type = USB_ENDPOINT_TYPE_CONTROL;
		if (be->setup == NULL) {
			chu_stats.refused++;
			chu_ev_record(CHU_EV_REFUSE, NULL, be, 0u,
			    -LKPI_USB_BE_ERR_INVAL);
			return -LKPI_USB_BE_ERR_INVAL;
		}
		is_in = (((const struct lkpi_usb_setup_packet *)be->setup)
		    ->bmRequestType & 0x80u) != 0;
	} else {
		ep = (struct usbh_endpoint *)be->ep->hcpriv;
		if (ep == NULL) {
			chu_stats.refused++;
			chu_ev_record(CHU_EV_REFUSE, NULL, be, 0u,
			    -LKPI_USB_BE_ERR_INVAL);
			return -LKPI_USB_BE_ERR_INVAL;
		}
		type = USB_GET_ENDPOINT_TYPE(ep->ep_desc.bmAttributes);
		is_in = (ep->ep_desc.bEndpointAddress & USB_EP_DIR_IN) != 0U;
	}

	/*
	 * URB_ZERO_PACKET keeps Linux semantics: the delimiter is only added
	 * when an OUT transfer ends exactly on a maxpacket boundary, because
	 * that is the case where the device's bulk FIFO holds the last full
	 * packet waiting for its short-packet terminator. The xHCI port takes
	 * the flag verbatim and appends a ZLP to every OUT, so the alignment
	 * test belongs here, not there.
	 */
	if ((be->transfer_flags & LKPI_USB_BE_URB_ZERO_PACKET) != 0) {
		unsigned int mps = 0U;

		if (ep != NULL)
			mps = USB_GET_MAXPACKETSIZE(ep->ep_desc.wMaxPacketSize);
		if (is_in || len == 0U || mps == 0U ||
		    (len % mps) != 0U)
			chu_stats.zero_packet_ignored++;
		else
			zlp = 1;
	}

	/*
	 * The submission mode is captured before the transfer is handed over:
	 * an asynchronous submission can complete - and recycle the slot, and
	 * the backend object with it - before this function reads anything back
	 * from `be`. Every branch below therefore uses the captured value.
	 */
	mode_timeout = be->timeout;

	slot = chu_slot_get();
	if (slot == NULL) {
		chu_stats.slots_exhausted++;
		chu_ev_record(CHU_EV_REFUSE, NULL, be, len,
		    -LKPI_USB_BE_ERR_NOMEM);
		return -LKPI_USB_BE_ERR_NOMEM;
	}
	ret = chu_slot_prepare(slot, be, is_in);
	if (ret != 0) {
		chu_ev_record(CHU_EV_REFUSE, slot, be, len, ret);
		chu_slot_put(slot);
		return ret;
	}
	slot->be = be;
	be->hcpriv = slot;

	switch (type) {
	case USB_ENDPOINT_TYPE_CONTROL:
		/* the setup line is staged, not passed through: the controller
		 * asserts its alignment and the caller's line is 8 bytes long */
		memcpy(chu_setup[slot->idx], be->setup,
		    sizeof(struct usb_setup_packet));
		usbh_control_urb_fill(&slot->urb, hport,
		    (struct usb_setup_packet *)chu_setup[slot->idx],
		    slot->urb.transfer_buffer, len, mode_timeout,
		    mode_timeout == 0 ? chu_complete : NULL, slot);
		break;
	case USB_ENDPOINT_TYPE_INTERRUPT:
		ep->data_toggle = be->ep->data_toggle;
		usbh_int_urb_fill(&slot->urb, hport, ep,
		    slot->urb.transfer_buffer, len, mode_timeout,
		    mode_timeout == 0 ? chu_complete : NULL, slot);
		break;
	default:
		ep->data_toggle = be->ep->data_toggle;
		usbh_bulk_urb_fill(&slot->urb, hport, ep,
		    slot->urb.transfer_buffer, len, mode_timeout,
		    mode_timeout == 0 ? chu_complete : NULL, slot);
		break;
	}

	if (zlp != 0) {
		slot->urb.transfer_flags |= USBH_URB_ZERO_PACKET;
		chu_stats.zlp_added++;
	}

	/* The active counters describe asynchronous bulk traffic: a synchronous
	 * submit blocks here and is released before it returns. */
	if (type == USB_ENDPOINT_TYPE_BULK && mode_timeout == 0) {
		slot->active_counted = 1;
		if (is_in)
			chu_stats.active_in++;
		else
			chu_stats.active_out++;
	}

	chu_stats.submits++;
	ret = usbh_submit_urb(&slot->urb);
	chu_ev_record(ret < 0 ? CHU_EV_REFUSE : CHU_EV_SUBMIT, slot, be, len,
	    ret);
	if (mode_timeout == 0) {
		/* asynchronous: accepted here, completed from the controller's
		 * context through the wrapper */
		if (ret < 0) {
			chu_stats.refused++;
			chu_active_drop(slot);
			be->hcpriv = NULL;
			chu_slot_release(slot);
			chu_slot_put(slot);
		}
		return ret;
	}

	/*
	 * Synchronous: the stack blocked until the transfer finished (or its own
	 * timeout expired) and never called a completion. The outcome travels in
	 * the seam urb and the finished transfer is reported to the engine,
	 * whose synchronous lane reads exactly those two fields.
	 */
	if (be->ep != &be->hport->ep0 && ep != NULL)
		be->ep->data_toggle = ep->data_toggle;
	be->actual_length = slot->urb.actual_length;
	be->errorcode = ret;
	chu_stats.completed++;
	chu_slot_finish(slot, ret >= 0 ? 0 : ret);
	be->hcpriv = NULL;
	chu_slot_put(slot);
	return 0;
}

static int
chu_seam_kill(void *ctx, struct lkpi_usb_be_urb *be)
{
	struct lkpi_chu_slot *slot;
	int ret;

	(void)ctx;
	if (be == NULL || be->hcpriv == NULL)
		return -LKPI_USB_BE_ERR_INVAL;
	slot = (struct lkpi_chu_slot *)be->hcpriv;

	chu_stats.kills++;
	chu_ev_record(CHU_EV_KILL, slot, be, 0u, 0);
	slot->kill_in_flight = 1;
	ret = usbh_kill_urb(&slot->urb);
	chu_ev_record(CHU_EV_KILL, slot, be, 0u, ret);
	slot->kill_in_flight = 0;

	/*
	 * A zero return means the stack owned the transfer, cancelled it and
	 * delivered the one completion itself (through the wrapper above). A
	 * nonzero return means it did not own it - the engine's done path owns
	 * the delivery then, so nothing is delivered here.
	 */
	return ret;
}

static int
chu_seam_control(void *ctx, struct lkpi_usb_be_hubport *port,
    const struct lkpi_usb_setup_packet *setup, void *buffer)
{
	struct usbh_hubport *hport;
	unsigned char *stage = NULL;
	unsigned int len;
	int is_in;
	int ret;

	(void)ctx;
	if (port == NULL || setup == NULL)
		return -LKPI_USB_BE_ERR_INVAL;
	hport = (struct usbh_hubport *)port->hcpriv;
	if (hport == NULL)
		return -LKPI_USB_BE_ERR_NOTCONN;

	len = setup->wLength;
	is_in = (setup->bmRequestType & 0x80u) != 0;
	if (len != 0) {
		if (buffer == NULL)
			return -LKPI_USB_BE_ERR_INVAL;
		if (len > CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE) {
			chu_stats.stage_overflow++;
			chu_stage_overflow_report(len);
			return -LKPI_USB_BE_ERR_NOMEM;
		}
		if (chu_in_window(buffer)) {
			chu_stats.stage_passthrough++;
		} else {
			stage = chu_stage_get();
			if (stage == NULL) {
				chu_stats.stage_exhausted++;
				return -LKPI_USB_BE_ERR_NOMEM;
			}
			chu_stats.stage_staged++;
			if (!is_in)
				memcpy(stage, buffer, len);
		}
	}

	chu_stats.control_transfers++;
	ret = usbh_control_transfer(hport, (struct usb_setup_packet *)setup,
	    stage != NULL ? stage : buffer);

	/* the stack reports the data-stage byte count; the seam's contract is an
	 * error when the stage could not fill its length */
	if (ret >= 0 && (unsigned int)ret < len) {
		chu_stage_put(stage);
		return -LKPI_USB_BE_ERR_SHORT;
	}
	if (stage != NULL) {
		if (ret >= 0 && is_in && len != 0)
			memcpy(buffer, stage, len);
		chu_stage_put(stage);
	}
	return ret < 0 ? ret : 0;
}

/*
 * The polled drain (lkpi_usb_be_ops.poll): the controller's own completion path
 * run from the engine's drain thread. This board's DWC3 cores were measured
 * leaving an event interrupt undelivered with the event still in the ring
 * (documented in the BSP's xHCI port); the handler's first act is the status
 * read, so calling it costs two register reads when the interrupt was not
 * lost. Every bus the board has started is polled, EHCI included.
 *
 * usb_board_irq_dispatch() takes the stack's critical section itself, so this
 * poll does not nest one around it.
 */
static void
chu_seam_poll(void *ctx)
{
	uint8_t busid;

	(void)ctx;
	for (busid = 0; busid < USB_BOARD_BUS_COUNT; busid++) {
		if (!usb_board_bus_ready(busid))
			continue;
		usb_board_irq_dispatch(busid);
	}
}

static const struct lkpi_usb_be_ops chu_ops = {
	.submit_urb = chu_seam_submit,
	.kill_urb = chu_seam_kill,
	.control_transfer = chu_seam_control,
	.poll = chu_seam_poll,
};

/* ------------------------------------------------------------------ */
/* bring-up                                                            */
/* ------------------------------------------------------------------ */

/*
 * Install the backend. The USB domain's bring-up calls this once, after the
 * controller driver is registered and before enumeration starts. The stage
 * alignment is checked where it can still be reported instead of assumed: a
 * misaligned slot is a link-time layout problem, not a runtime one, so it is
 * refused loudly.
 */
void
lkpi_usb_cherryusb_init(void)
{
	unsigned int i;

	for (i = 0; i < CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS; i++) {
		if (((uintptr_t)chu_stage[i] % LKPI_CHU_CACHE_LINE) != 0) {
			chu_stats.refused++;
			lkpi_printf(ULOG_ERROR_LEVEL,
			    "usbchu: stage slot %u is not cache-line aligned; "
			    "backend not installed\n", i);
			return;
		}
	}
	lkpi_usb_be_register(&chu_ops, NULL);
	lkpi_printf(ULOG_INFO_LEVEL,
	    "usbchu: direct backend installed stage=%ux%u slots=%u\n",
	    (unsigned int)CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE,
	    (unsigned int)CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS,
	    (unsigned int)CONFIG_LKPI_USB_CHERRYUSB_SLOTS);
}
