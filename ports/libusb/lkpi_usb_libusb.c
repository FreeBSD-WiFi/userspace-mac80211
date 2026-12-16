/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * lkpi_usb_libusb.c - lkpi_usb_be_ops over the BSP libusb API.
 *
 * The engine (external/linuxkpi/bus/usb.c) owns urbs and deferred
 * completions; this backend only moves one transfer and reports its outcome.
 * The one subtle rule is the completion handoff: a driver's completion may
 * resubmit the same endpoint, so the slot is freed for the next submit only
 * after the engine's callback has returned. A killer waits on the slot's
 * dedicated semaphore, which is released after that callback.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lkpi_usb_libusb.h"

#include <linux/usb.h>

/* The EHCI port's shared bulk QH is opt-in for stacks that really submit
 * more than one URB per endpoint; depth-1 builds must keep the historical
 * one-QH-per-URB path. */
#if LKPI_USB_EP_DEPTH > 1
int usbh_ehci_bulk_shared_enable = 1;
#else
int usbh_ehci_bulk_shared_enable = 0;
#endif

/* Transport counters (see lkpi_usb_libusb.h): observations only, read by the
 * join case's census. */
static struct lkpi_usb_libusb_stats g_stats;

/*
 * The attached backend instance. stats_get()/slot_rows()/ev_dump() take no
 * ctx argument (the app snapshot task calls them from a census), so
 * lkpi_usb_libusb_init()/fini() publish and clear the one live instance here.
 * On the board this is the same context the class hook owns as
 * g_lkpi_usb_libusb in ports/libusb/lkpi_usbh_libusb.c (that static is not
 * visible from this translation unit); the host test registers its own
 * context through init() the same way.
 */
static struct lkpi_usb_libusb *g_backend;

/*
 * EHCI splits a bulk URB into qTDs and cannot report a short packet that
 * lands in the first qTD of a chained URB without corrupting the stream: the
 * second qTD still writes at its fixed offset, and the completion length
 * counts both qTDs.  rtw88's 32 KiB receive URB therefore loses every packet
 * after the first 20 KiB qTD boundary on this EHCI port.  A 20 KiB transfer
 * fits one qTD; this is the same 20480-byte receive-buffer shape that made
 * the earlier 8821CU/EHCI bring-up pass (usb.md, "EHCI 大块 bulk 的 16 KiB 墙").
 * Keep the 8822BU/xHCI path at its full 32 KiB buffer.
 */
#if defined(CONFIG_WIFI_CHIP_8821C)
#define LKPI_USB_BULK_IN_CAP	20480u
#else
#define LKPI_USB_BULK_IN_CAP	0u
#endif

static size_t
bulk_in_len(const struct lkpi_usb_be_urb *be, int in,
	    int type)
{
	if (LKPI_USB_BULK_IN_CAP != 0u && in &&
	    type == USB_ENDPOINT_XFER_BULK &&
	    be->transfer_buffer_length > LKPI_USB_BULK_IN_CAP)
		return LKPI_USB_BULK_IN_CAP;
	return be->transfer_buffer_length;
}

/*
 * The URB ledger (WIFI_URBLEDGER, see lkpi_usb_libusb.h): a per-slot
 * transition ring. The writers sit in the submit callback/kill paths and take
 * one short critical section, which is the same synchronization the
 * always-measured counters use; the dump copies under the same section. Off
 * builds see only the empty macro below, so no store or clock read remains.
 */
#if WIFI_URBLEDGER
static struct lkpi_usb_be_ev g_ev[LKPI_USB_EV_RING];
static unsigned int g_ev_head;		/* next write index */
static unsigned long g_ev_n;		/* total recorded (saturating) */

static void
ledger_ev(uint8_t kind, unsigned int slot, int dir, uint8_t ep, uint32_t len,
    int status, const void *be)
{
	os_critical_state_t csr;
	struct lkpi_usb_be_ev *ev;

	csr = osCriticalEnter();
	ev = &g_ev[g_ev_head];
	ev->tick = lkpi_port_now_ticks();
	ev->slot = (uint8_t)slot;
	ev->kind = kind;
	ev->dir = (uint8_t)(dir != 0);
	ev->ep = ep;
	ev->len = len;
	ev->status = status;
	ev->be = be;
	if (++g_ev_head == LKPI_USB_EV_RING)
		g_ev_head = 0u;
	if (g_ev_n < 0xFFFFFFFFul)
		g_ev_n++;
	osCriticalExit(csr);
}

#define usb_ledger(kind, slot, dir, ep, len, status, be) \
	ledger_ev((kind), (slot), (dir), (ep), (len), (status), (be))
#else
/* arm off: every recorder call above compiles to nothing */
#define usb_ledger(kind, slot, dir, ep, len, status, be)	do { } while (0)
#endif

/* --- completion -> re-arm (D2) and staging cost (D3), always measured ----
 *
 * The engine hands a completion to its drain thread, which runs the driver's
 * callback; the callback normally resubmits the same urb, and only then does
 * the next transfer reach this backend.  That gap is the scheduling hop the
 * throughput work has to price before changing anything (F9 plan §7).  One
 * completion per endpoint is outstanding by design, so a single 64-bit stamp
 * per endpoint is the whole re-arm state; the table is small and touched only
 * on submit/completion.
 *
 * The staging cost is the second measurement: every unaligned buffer is
 * allocated/copied/freed per transfer, and a static stage pool is only worth
 * building if that allocation is a real fraction of the transfer (its wall
 * time is added here; the free is not measured, so the number is a lower
 * bound).
 */
#define LKPI_USB_REARM_EPS	8u

struct lkpi_usb_rearm_obs {
	uint8_t		addr;
	uint8_t		used;
	uint8_t		in;
	uint64_t	done_ticks;
	unsigned long	n;
	unsigned long long total_us;
	unsigned long	max_us;
};

static struct lkpi_usb_rearm_obs g_rearm[LKPI_USB_REARM_EPS];

static uint64_t
obs_now_us(void)
{
	uint32_t hz = lkpi_port_ticks_per_sec();
	uint64_t t = lkpi_port_now_ticks();

	return hz != 0u ? t * 1000000ull / (uint64_t)hz : 0ull;
}

static struct lkpi_usb_rearm_obs *
rearm_obs_find(uint8_t addr)
{
	unsigned int i;

	for (i = 0; i < LKPI_USB_REARM_EPS; i++) {
		if (g_rearm[i].used != 0u && g_rearm[i].addr == addr)
			return &g_rearm[i];
	}
	for (i = 0; i < LKPI_USB_REARM_EPS; i++) {
		if (g_rearm[i].used == 0u) {
			g_rearm[i].used = 1u;
			g_rearm[i].addr = addr;
			g_rearm[i].in = (addr & 0x80u) != 0u;
			return &g_rearm[i];
		}
	}
	return NULL;
}

static void
rearm_note_done(uint8_t addr)
{
	os_critical_state_t csr;
	struct lkpi_usb_rearm_obs *o;

	if (lkpi_port_ticks_per_sec() == 0u)
		return;
	csr = osCriticalEnter();
	o = rearm_obs_find(addr);
	if (o != NULL)
		o->done_ticks = lkpi_port_now_ticks();
	osCriticalExit(csr);
}

static void
rearm_note_submit(uint8_t addr)
{
	os_critical_state_t csr;
	struct lkpi_usb_rearm_obs *o;
	uint32_t hz;
	uint64_t now, d;
	unsigned long us;

	hz = lkpi_port_ticks_per_sec();
	if (hz == 0u)
		return;
	csr = osCriticalEnter();
	o = rearm_obs_find(addr);
	if (o != NULL) {
		now = lkpi_port_now_ticks();
		if (o->done_ticks != 0u && now > o->done_ticks) {
			d = now - o->done_ticks;
			us = (unsigned long)(d * 1000000ull / (uint64_t)hz);
			o->n++;
			o->total_us += us;
			if (us > o->max_us)
				o->max_us = us;
		}
		o->done_ticks = 0u;
	}
	osCriticalExit(csr);
}

static void
rearm_aggregate(struct lkpi_usb_libusb_stats *out)
{
	os_critical_state_t csr;
	unsigned int i;

	csr = osCriticalEnter();
	for (i = 0; i < LKPI_USB_REARM_EPS; i++) {
		if (g_rearm[i].used == 0u)
			continue;
		if (g_rearm[i].in != 0u) {
			out->rearm_in_n += g_rearm[i].n;
			out->rearm_in_us += g_rearm[i].total_us;
			if (g_rearm[i].max_us > out->rearm_in_max_us)
				out->rearm_in_max_us = g_rearm[i].max_us;
		} else {
			out->rearm_out_n += g_rearm[i].n;
			out->rearm_out_us += g_rearm[i].total_us;
			if (g_rearm[i].max_us > out->rearm_out_max_us)
				out->rearm_out_max_us = g_rearm[i].max_us;
		}
	}
	osCriticalExit(csr);
}

static void
bounce_cost_note(uint64_t t0)
{
	uint64_t now;

	if (t0 == 0u)
		return;
	now = obs_now_us();
	if (now < t0)
		return;
	g_stats.bounce_us_total += (unsigned long)(now - t0);
	g_stats.bounce_us_n++;
}

/*
 * The seam-entry census (WIFI_SEAM, the F4 round).  A seam call that is
 * entered while interrupts are already masked and then takes a long time is
 * the "the calling task blocked inside a spinlock" shape: this backend takes
 * one blocking mutex (ctx->lock) and, for unaligned buffers, one heap
 * allocation per transfer, so either is a candidate.  The counters are read
 * by the throughput case's phase census; with the lever off the helpers
 * compile to nothing and no additional code runs.
 */
#ifndef WIFI_SEAM
#define WIFI_SEAM	0
#endif

#if WIFI_SEAM
/* the BSP's DAIF census (freeze_probe.h); weak so the host harness can link
 * this file without a BSP */
extern volatile uint32_t os_crit_nest __attribute__((weak));

static inline uint32_t
seam_crit(void)
{
	return &os_crit_nest != NULL ? os_crit_nest : 0u;
}

static inline uint64_t
seam_now_us(void)
{
	uint32_t hz = lkpi_port_ticks_per_sec();

	return hz != 0u ? lkpi_port_now_ticks() * 1000000ull / (uint64_t)hz :
	    0ull;
}

static inline void
seam_max(unsigned long *max, uint64_t t0)
{
	uint64_t now;
	uint64_t us;

	if (max == NULL || t0 == 0u)
		return;
	now = seam_now_us();
	if (now < t0)
		return;
	us = now - t0;
	if (us > (uint64_t)*max)
		*max = (unsigned long)us;
}
#else
static inline uint32_t
seam_crit(void)
{
	return 0u;
}

static inline uint64_t
seam_now_us(void)
{
	return 0ull;
}

static inline void
seam_max(unsigned long *max, uint64_t t0)
{
	(void)max;
	(void)t0;
}
#endif

/* A receive urb that has been armed this long with no completion is not
 * waiting for the device to have data any more - the endpoints in this lane
 * complete every few hundred microseconds while traffic flows.  The window is
 * deliberately loose (a genuinely quiet link arms an IN urb for seconds, and
 * that is normal); the gap keeps a recovery from becoming a poll-rate loop.
 *
 * The gap backs off: a resync that hands the driver a zero-length completion
 * with no bytes behind it is not evidence the endpoint came back, and doing it
 * every 1.5 s forever is the log flood that kept a boot's quiet window from
 * settling (2026-12-10, B2: 193 lines).  Each such completion doubles the gap
 * (capped), and after LKPI_USB_RECOVER_STOP_STREAK in a row the backend stops
 * cancelling the endpoint entirely until a completion that actually carried
 * bytes proves it alive.  The counters stay readable, so a give-up is an
 * observation, not a silent change. */
#ifndef LKPI_USB_RECOVER_US
#define LKPI_USB_RECOVER_US	700000ull
#endif
#ifndef LKPI_USB_RECOVER_GAP_US
#define LKPI_USB_RECOVER_GAP_US	1500000ull
#endif
#define LKPI_USB_RECOVER_GAP_MAX_US	30000000ull
#ifndef LKPI_USB_RECOVER_STOP_STREAK
#define LKPI_USB_RECOVER_STOP_STREAK	8u
#endif

/* How long a kill waits for the event thread to hand the cancel's completion
 * back.  The seam's contract says the kill delivers that completion itself;
 * this bounded wait is the difference being measured (F4).  The host harness
 * shortens it so the contract test does not sleep two seconds. */
#ifndef LKPI_USB_KILL_WAIT_MS
#define LKPI_USB_KILL_WAIT_MS	2000u
#endif

static uint64_t g_last_recover_ticks;
static unsigned int g_recover_streak;	/* 0-byte recoveries since data */
static int g_recover_given_up;

static void
lkpi_usb_libusb_recover_reset(void)
{
	g_last_recover_ticks = 0u;
	g_recover_streak = 0u;
	g_recover_given_up = 0;
}

/* A completion that carried bytes proves the endpoint is alive again: the
 * backoff starts over and a give-up is lifted (the counters keep the history,
 * so the boot's transcript still says a recovery happened). */
static void
lkpi_usb_libusb_recover_note_data(void)
{
	if (g_recover_streak != 0u || g_recover_given_up) {
		if (g_recover_given_up)
			lkpi_printf(ULOG_INFO_LEVEL,
			    "lkpiu: recovery resumed (data after %u zero-length "
			    "resyncs)\n", g_recover_streak);
		g_recover_streak = 0u;
		g_recover_given_up = 0;
	}
}


/* One walk of the slot table, called with ctx->lock held. It is the scan side
 * of the depth census: the slot table is the authority, g_stats.active_* is
 * what the counter machine believes, and the mismatch is their difference,
 * so a drifting counter is visible instead of silently trusted. The
 * historical counters are re-read under the same lock as the walk: the F9
 * snapshot compared numbers taken seconds apart and could not name the drift,
 * so a reader must not pair a scan from one instant with a counter from
 * another. */
static void
stats_scan_locked(struct lkpi_usb_libusb *ctx,
    struct lkpi_usb_libusb_stats *out)
{
	unsigned long state[3] = { 0ul, 0ul, 0ul };
	unsigned long in = 0ul, out_n = 0ul;
	unsigned int i;

	for (i = 0; i < LKPI_USB_LIBUSB_SLOTS; i++) {
		const struct lkpi_usb_libusb_slot *slot = &ctx->slots[i];
		int st = slot->state;

		if (st < 0 || st > 2)
			st = 0;
		state[st]++;
		if (st == 0)
			continue;
		if (slot->dir_in)
			in++;
		else
			out_n++;
	}

	out->active_in_scan = in;
	out->active_out_scan = out_n;
	out->slot_state_count[0] = state[0];
	out->slot_state_count[1] = state[1];
	out->slot_state_count[2] = state[2];
	/* these counters only move under this lock (slot_alloc/release/finish) */
	out->active_in = g_stats.active_in;
	out->active_out = g_stats.active_out;
	out->active_high_in = g_stats.active_high_in;
	out->active_high_out = g_stats.active_high_out;
	out->active_mismatch_in = in > out->active_in ?
	    in - out->active_in : out->active_in - in;
	out->active_mismatch_out = out_n > out->active_out ?
	    out_n - out->active_out : out->active_out - out_n;
}

void
lkpi_usb_libusb_stats_get(struct lkpi_usb_libusb_stats *out)
{
	struct lkpi_usb_libusb *ctx;

	if (out == NULL)
		return;
	*out = g_stats;
	rearm_aggregate(out);
	ctx = g_backend;
	if (ctx == NULL || ctx->lock == NULL)
		return;		/* not attached: the scan counters stay 0 */
	osMutexAcquire(ctx->lock, osWaitForever);
	stats_scan_locked(ctx, out);
	osMutexRelease(ctx->lock);
	{
		struct libusb_bite_stats b;

		memset(&b, 0, sizeof(b));
		libusb_get_bite_stats(&b);
		out->bite_n = b.n;
		out->bite_waitup_to_cb_us = b.waitup_to_cb_us;
		out->bite_waitup_to_cb_max_us = b.waitup_to_cb_max_us;
		out->bite_cb_to_evt_us = b.cb_to_evt_us;
		out->bite_cb_to_evt_max_us = b.cb_to_evt_max_us;
	}
}

void
lkpi_usb_libusb_stats_reset(void)
{
	os_critical_state_t csr;

	csr = osCriticalEnter();
	memset(&g_stats, 0, sizeof(g_stats));
	memset(g_rearm, 0, sizeof(g_rearm));
#if WIFI_URBLEDGER
	memset(g_ev, 0, sizeof(g_ev));
	g_ev_head = 0u;
	g_ev_n = 0ul;
#endif
	osCriticalExit(csr);
	lkpi_usb_libusb_recover_reset();
}

static uint8_t
urb_ep_addr(const struct lkpi_usb_be_urb *be)
{
	const struct lkpi_usb_libusb_ep *ep;

	if (be == NULL || be->ep == NULL)
		return 0u;
	ep = (const struct lkpi_usb_libusb_ep *)be->ep->hcpriv;
	return ep != NULL ? ep->addr : 0u;
}

static int
urb_is_in(const struct lkpi_usb_be_urb *be)
{
	const struct lkpi_usb_libusb_ep *ep;

	if (be == NULL)
		return 0;
	if (be->setup != NULL)
		return (((const unsigned char *)be->setup)[0] & 0x80u) != 0u;
	ep = (const struct lkpi_usb_libusb_ep *)be->ep->hcpriv;
	return ep != NULL && (ep->addr & 0x80u) != 0u;
}

/* --- the per-slot ledger readers (see lkpi_usb_libusb.h) ------------------ */

int
lkpi_usb_libusb_slot_rows(struct lkpi_usb_libusb_slot_row *out, int max)
{
	struct lkpi_usb_libusb *ctx = g_backend;
	uint64_t now = 0u;
	uint32_t hz;
	unsigned int i, n = 0u;

	if (out == NULL || max <= 0 || ctx == NULL || ctx->lock == NULL)
		return 0;
	hz = lkpi_port_ticks_per_sec();
	if (hz != 0u)
		now = lkpi_port_now_ticks();

	osMutexAcquire(ctx->lock, osWaitForever);
	for (i = 0u; i < LKPI_USB_LIBUSB_SLOTS && n < (unsigned int)max; i++) {
		const struct lkpi_usb_libusb_slot *slot = &ctx->slots[i];
		struct lkpi_usb_libusb_slot_row *row = &out[n++];

		row->slot = i;
		row->state = slot->state;
		row->dir_in = slot->dir_in;
		row->ep = urb_ep_addr(slot->be);
		row->len = slot->be != NULL ?
		    slot->be->transfer_buffer_length : 0u;
		row->bounce = slot->bounce != NULL;
		row->zlp = slot->zlp_pending != 0;
		row->age_us = 0ul;
		if (slot->state != 0 && slot->t0_ticks != 0u && hz != 0u &&
		    now > slot->t0_ticks)
			row->age_us = (unsigned long)
			    ((now - slot->t0_ticks) * 1000000ull /
			     (uint64_t)hz);
		row->be = slot->be;
		row->submit_seq = slot->submit_seq;
		row->cb_seq = slot->cb_seq;
		row->last_status = slot->last_status;
	}
	osMutexRelease(ctx->lock);
	return (int)n;
}

int
lkpi_usb_libusb_ev_dump(struct lkpi_usb_be_ev *out, int max)
{
#if WIFI_URBLEDGER
	os_critical_state_t csr;
	unsigned int n, start, i;

	if (out == NULL || max <= 0)
		return 0;
	csr = osCriticalEnter();
	n = g_ev_n < (unsigned long)LKPI_USB_EV_RING ?
	    (unsigned int)g_ev_n : LKPI_USB_EV_RING;
	if (n > (unsigned int)max)
		n = (unsigned int)max;	/* keep the newest max, in order */
	start = (g_ev_head + LKPI_USB_EV_RING - n) % LKPI_USB_EV_RING;
	for (i = 0u; i < n; i++)
		out[i] = g_ev[(start + i) % LKPI_USB_EV_RING];
	osCriticalExit(csr);
	return (int)n;
#else
	(void)out;
	(void)max;
	return 0;
#endif
}

/*
 * Fault-context slot read: the fault handler runs with interrupts masked and
 * the scheduler stopped, so it must not take the backend mutex (the faulting
 * task may hold it).  The raw variant copies the slot's own fields only and
 * never dereferences the engine urb: a stale be would fault again inside the
 * fault reporter.  Racy by design.
 */
int
lkpi_usb_libusb_slot_rows_raw(struct lkpi_usb_libusb_slot_row *out, int max)
{
	struct lkpi_usb_libusb *ctx = g_backend;
	unsigned int i, n = 0u;

	if (out == NULL || max <= 0 || ctx == NULL)
		return 0;
	for (i = 0u; i < LKPI_USB_LIBUSB_SLOTS && n < (unsigned int)max; i++) {
		const struct lkpi_usb_libusb_slot *slot = &ctx->slots[i];
		struct lkpi_usb_libusb_slot_row *row = &out[n++];

		row->slot = i;
		row->state = slot->state;
		row->dir_in = slot->dir_in;
		row->ep = 0u;
		row->len = 0u;
		row->bounce = slot->bounce != NULL;
		row->zlp = slot->zlp_pending != 0;
		row->age_us = 0ul;
		row->be = slot->be;
		row->submit_seq = slot->submit_seq;
		row->cb_seq = slot->cb_seq;
		row->last_status = slot->last_status;
	}
	return (int)n;
}

/* --- transfer age --------------------------------------------------------- */

static void
lat_add(struct lkpi_usb_lat *lat, uint64_t ticks)
{
	uint32_t hz = lkpi_port_ticks_per_sec();
	uint64_t us;
	unsigned int idx = 0u;

	if (lat == NULL || hz == 0u)
		return;
	us = ticks * 1000000u / (uint64_t)hz;
	lat->n++;
	lat->total_us += us;
	if (us > (uint64_t)lat->max_us)
		lat->max_us = (unsigned long)us;
	while ((us >>= 1) != 0u)
		idx++;
	if (idx >= LKPI_USB_LAT_BUCKETS)
		idx = LKPI_USB_LAT_BUCKETS - 1u;
	lat->bucket[idx]++;
}

static void
lat_note(uint64_t t0_ticks, int in)
{
	uint64_t now;

	if (t0_ticks == 0u)
		return;
	now = lkpi_port_now_ticks();
	if (now < t0_ticks)
		return;
	lat_add(in ? &g_stats.lat_in : &g_stats.lat_out, now - t0_ticks);
}

static int lkpi_usb_libusb_control_transfer(void *arg,
    struct lkpi_usb_be_hubport *port,
    const struct lkpi_usb_setup_packet *setup, void *buffer);

/* The BSP xHCI port asserts that setup and transfer buffers are 64-byte
 * aligned.  rtw88's kmalloc'd firmware/efuse buffers are not, so the backend
 * bounces unaligned bulk/interrupt data through a private aligned block. */
/*
 * Staging alignment.  The BSP xHCI port chunks one TD at 64 KB TRB
 * boundaries (TRB_MAX_BUFF_SIZE); a 32 KB receive buffer that crosses such
 * a boundary becomes a two-TRB TD.  The device ends most receives with a
 * short packet inside the first TRB, the port reaps the TD, and the
 * controller then executes the leftover TRB as a phantom TD whose data is
 * dropped as an event with no in-flight TD (F10 I1c: multitrb == short_multi
 * == drop_urb within one count, ~20% of receive completions).  Those lost
 * bytes open holes in mac80211's block-ack reorder window, which is the
 * observed data-plane stall shape.  A 32 KB-aligned staging block starts at
 * 0 or 32 KB modulo 64 KB, so a 32 KB transfer can never cross the boundary
 * and the receive TD stays one TRB.  64 B is the controller's cache/DMA
 * requirement; 32 KB is a multiple of it.  The extra alignment slack is one
 * block per active transfer (the backend holds few).
 */
#define LKPI_USB_BOUNCE_ALIGN	64U
/* The staging block's alignment is a named build arm (TDALIGN): 64 keeps
 * the historical behaviour, 32768 makes a 32 KB staging transfer start at
 * 0 or 32 KB modulo 64 KB so it cannot cross a 64 KB TRB boundary and the
 * receive TD stays one TRB (the F10 multi-TRB phantom-TD fix).  Separate
 * from the caller-buffer requirement above: a caller buffer only needs 64 B
 * to be handed through, but one that would cross the boundary is bounced
 * too, otherwise its TD would split. */
#ifndef LKPI_USB_TD_ALIGN
#define LKPI_USB_TD_ALIGN	64U
#endif

static void *
bounce_alloc(size_t len)
{
	void *raw;
	uintptr_t p;
	uint64_t t0 = obs_now_us();

	raw = osMemoryAlloc(len + LKPI_USB_TD_ALIGN + sizeof(void *));
	if (raw == NULL) {
		seam_max(&g_stats.bounce_us_max, t0);
		return NULL;
	}
	p = ((uintptr_t)raw + sizeof(void *) + LKPI_USB_TD_ALIGN - 1U) &
	    ~(uintptr_t)(LKPI_USB_TD_ALIGN - 1U);
	((void **)p)[-1] = raw;
	bounce_cost_note(t0);
	seam_max(&g_stats.bounce_us_max, t0);
	return (void *)p;
}

static void
bounce_free(void *p)
{
	if (p != NULL)
		osMemoryFree(((void **)p)[-1]);
}

static bool
needs_bounce(const void *p, size_t len, int in)
{
	if (len == 0)
		return false;
	if (((uintptr_t)p & (LKPI_USB_BOUNCE_ALIGN - 1U)) != 0)
		return true;
	/* The capped 20 KiB receive transfer must also be page-aligned: the
	 * EHCI port slices at 0x5000 - (addr & 0xfff), so a 64-byte-aligned
	 * buffer with a non-zero page offset would split into two qTDs and
	 * recreate the short-packet hole.  The bounce block is 32 KiB aligned. */
	if (in && LKPI_USB_BULK_IN_CAP != 0u &&
	    (((uintptr_t)p & 0xfffU) + len) > 0x5000U)
		return true;
	/* a 64 B-aligned buffer that crosses a 64 KB boundary would make the
	 * port split the TD in two; bounce it so the staging block's 32 KB
	 * alignment can keep the receive TD a single TRB */
	return (((uintptr_t)p & 0xFFFFU) + len) > 0x10000U;
}

static int
map_libusb_error(int rc)
{
	switch (rc) {
	case LIBUSB_ERROR_IO:		return -LKPI_USB_BE_ERR_IO;
	case LIBUSB_ERROR_INVALID_PARAM:	return -LKPI_USB_BE_ERR_INVAL;
	case LIBUSB_ERROR_NO_DEVICE:	return -LKPI_USB_BE_ERR_NODEV;
	case LIBUSB_ERROR_NOT_FOUND:	return -LKPI_USB_BE_ERR_INVAL;
	case LIBUSB_ERROR_BUSY:		return -LKPI_USB_BE_ERR_BUSY;
	case LIBUSB_ERROR_TIMEOUT:	return -LKPI_USB_BE_ERR_TIMEOUT;
	case LIBUSB_ERROR_OVERFLOW:	return -LKPI_USB_BE_ERR_IO;
	case LIBUSB_ERROR_PIPE:		return -LKPI_USB_BE_ERR_STALL;
	case LIBUSB_ERROR_NO_MEM:	return -LKPI_USB_BE_ERR_NOMEM;
	case LIBUSB_ERROR_NOT_SUPPORTED:	return -LKPI_USB_BE_ERR_NOTSUPP;
	default:			return -LKPI_USB_BE_ERR_IO;
	}
}

static int
map_status(enum libusb_transfer_status status)
{
	switch (status) {
	case LIBUSB_TRANSFER_COMPLETED:	return 0;
	case LIBUSB_TRANSFER_ERROR:	return -LKPI_USB_BE_ERR_IO;
	case LIBUSB_TRANSFER_TIMED_OUT:	return -LKPI_USB_BE_ERR_TIMEOUT;
	case LIBUSB_TRANSFER_CANCELLED:	return -LKPI_USB_BE_ERR_CANCELLED;
	case LIBUSB_TRANSFER_STALL:	return -LKPI_USB_BE_ERR_STALL;
	case LIBUSB_TRANSFER_NO_DEVICE:	return -LKPI_USB_BE_ERR_NODEV;
	case LIBUSB_TRANSFER_OVERFLOW:	return -LKPI_USB_BE_ERR_IO;
	default:			return -LKPI_USB_BE_ERR_IO;
	}
}

static struct lkpi_usb_libusb_slot *
slot_find(struct lkpi_usb_libusb *ctx, struct lkpi_usb_be_urb *be)
{
	unsigned int i;

	for (i = 0; i < LKPI_USB_LIBUSB_SLOTS; i++) {
		if (ctx->slots[i].state != 0 && ctx->slots[i].be == be)
			return &ctx->slots[i];
	}
	return NULL;
}

static struct lkpi_usb_libusb_slot *
slot_alloc(struct lkpi_usb_libusb *ctx, struct lkpi_usb_be_urb *be, int in)
{
	struct lkpi_usb_libusb_slot *slot = NULL;
	unsigned int i;

	osMutexAcquire(ctx->lock, osWaitForever);
	for (i = 0; i < LKPI_USB_LIBUSB_SLOTS; i++) {
		if (ctx->slots[i].state == 0) {
			slot = &ctx->slots[i];
			slot->state = 1;
			slot->submit_seq++;
			slot->be = be;
			slot->bounce = NULL;
			slot->bounce_in = 0;
			slot->zlp_pending = 0;
			slot->kill_wait = 0;
			slot->t0_ticks = 0u;
			slot->dir_in = in;
			if (in) {
				g_stats.active_in++;
				if (g_stats.active_in > g_stats.active_high_in)
					g_stats.active_high_in = g_stats.active_in;
			} else {
				g_stats.active_out++;
				if (g_stats.active_out >
				    g_stats.active_high_out)
					g_stats.active_high_out =
					    g_stats.active_out;
			}
			break;
		}
	}
	osMutexRelease(ctx->lock);
	if (slot != NULL)
		(void)osSemaphoreAcquire(slot->killed, 0); /* drain stale */
	return slot;
}

/* Give a slot back without a completion (a failed submit, or a staging
 * allocation that never reached the controller). Every async path that takes a
 * slot must release it through this or slot_finish, or the depth census drifts
 * above the real in-flight count. */
static void
slot_release(struct lkpi_usb_libusb *ctx, struct lkpi_usb_libusb_slot *slot)
{
	osMutexAcquire(ctx->lock, osWaitForever);
	usb_ledger(LKPI_USB_EV_RELEASE, (unsigned int)(slot - ctx->slots),
	    slot->dir_in, urb_ep_addr(slot->be),
	    slot->be != NULL ? slot->be->transfer_buffer_length : 0u, 0,
	    slot->be);
	slot->be = NULL;
	slot->state = 0;
	if (slot->dir_in) {
		if (g_stats.active_in != 0u)
			g_stats.active_in--;
	} else if (g_stats.active_out != 0u) {
		g_stats.active_out--;
	}
	osMutexRelease(ctx->lock);
}

static void
slot_finish(struct lkpi_usb_libusb *ctx, struct lkpi_usb_libusb_slot *slot,
    enum libusb_transfer_status status, int actual)
{
	struct lkpi_usb_be_urb *be = slot->be;

	if (be == NULL)
		return;

	be->actual_length = (u32)actual;
	be->errorcode = map_status(status);
	g_stats.completions++;
	if (be->errorcode != 0) {
		g_stats.errors++;
		if (be->errorcode == -LKPI_USB_BE_ERR_TIMEOUT)
			g_stats.timeouts++;
	} else if (urb_is_in(be)) {
		g_stats.bytes_in += (unsigned long long)be->actual_length;
	} else {
		g_stats.bytes_out += (unsigned long long)be->actual_length;
	}
	lat_note(slot->t0_ticks, urb_is_in(be));
	slot->t0_ticks = 0u;
	slot->last_status = be->errorcode;
	usb_ledger(LKPI_USB_EV_FINISH, (unsigned int)(slot - ctx->slots),
	    slot->dir_in, urb_ep_addr(be), (uint32_t)be->actual_length,
	    be->errorcode, be);
	/* The re-arm clock starts here: the driver callback below is what
	 * resubmits the urb, so the gap this stamps is the whole
	 * completion->next-submit hop the D2 question asks about. */
	rearm_note_done(urb_ep_addr(be));
	if (be->complete != NULL)
		be->complete(be->arg, actual);

	if (slot->bounce != NULL) {
		bounce_free(slot->bounce);
		slot->bounce = NULL;
	}

	osMutexAcquire(ctx->lock, osWaitForever);
	slot->be = NULL;
	slot->state = 0;
	if (slot->dir_in) {
		if (g_stats.active_in != 0u)
			g_stats.active_in--;
	} else if (g_stats.active_out != 0u) {
		g_stats.active_out--;
	}
	if (slot->kill_wait) {
		slot->kill_wait = 0;
		osSemaphoreRelease(slot->killed);
	}
	osMutexRelease(ctx->lock);
}

static struct lkpi_usb_libusb_ep *
urb_ep(struct lkpi_usb_be_urb *be)
{
	if (be == NULL || be->ep == NULL || be->ep->hcpriv == NULL)
		return NULL;
	return (struct lkpi_usb_libusb_ep *)be->ep->hcpriv;
}

static void
xfer_cb(struct libusb_transfer *xfer)
{
	struct lkpi_usb_libusb_slot *slot = xfer->user_data;
	struct lkpi_usb_libusb *ctx = slot->ctx;
	struct lkpi_usb_libusb_ep *ep = urb_ep(slot->be);

	if (xfer != slot->zlp) {
		usb_ledger(LKPI_USB_EV_CB,
		    (unsigned int)(slot - ctx->slots), slot->dir_in,
		    ep != NULL ? ep->addr : 0u, (uint32_t)xfer->length,
		    (int)xfer->status, slot->be);
		if (slot->cb_seq >= slot->submit_seq) {
			g_stats.dup_callbacks++;
			usb_ledger(LKPI_USB_EV_DUP,
			    (unsigned int)(slot - ctx->slots), slot->dir_in,
			    ep != NULL ? ep->addr : 0u, (uint32_t)xfer->length,
			    (int)xfer->status, slot->be);
			if (g_stats.dup_callbacks == 1u)
				lkpi_printf(ULOG_ERROR_LEVEL,
				    "lkpiu: duplicate completion slot=%u "
				    "cb=%lu sub=%lu len=%u\n",
				    (unsigned int)(slot - ctx->slots),
				    slot->cb_seq, slot->submit_seq,
				    xfer->length);
		}
		slot->cb_seq++;
	}
	if (xfer == slot->zlp) {
		enum libusb_transfer_status st = xfer->status == LIBUSB_TRANSFER_COMPLETED ?
		    (enum libusb_transfer_status)slot->data_status : xfer->status;

		if (xfer->status == LIBUSB_TRANSFER_COMPLETED)
			g_stats.zlp_completions++;
		else
			g_stats.zlp_errors++;
		slot_finish(ctx, slot, st, slot->data_actual);
		return;
	}
	if (slot->recovering) {
		/* this completion is the recovery cancel's: hand the driver the
		 * zero-length short packet its receive path resubmits after */
		slot->recovering = 0;
		if (xfer->status == LIBUSB_TRANSFER_CANCELLED) {
			g_stats.recover_ok++;
			g_stats.recovered++;
			/* the resync itself is not evidence the endpoint came
			 * back: count it toward the backoff, and stop cancelling
			 * once the endpoint keeps answering with nothing */
			if (g_recover_streak < 0xFFFFFFFFu)
				g_recover_streak++;
			if (g_recover_streak > g_stats.recover_streak_max)
				g_stats.recover_streak_max = g_recover_streak;
			if (g_recover_streak >= LKPI_USB_RECOVER_STOP_STREAK &&
			    !g_recover_given_up) {
				g_recover_given_up = 1;
				g_stats.recover_giveup++;
				lkpi_printf(ULOG_ERROR_LEVEL,
				    "lkpiu: recovery gave up after %u zero-length "
				    "resyncs; endpoint left alone until it "
				    "completes with data\n", g_recover_streak);
			}
			slot_finish(ctx, slot, LIBUSB_TRANSFER_COMPLETED, 0);
		} else {
			if (slot->dir_in && xfer->actual_length > 0)
				lkpi_usb_libusb_recover_note_data();
			slot_finish(ctx, slot, xfer->status,
			    xfer->actual_length);
		}
		return;
	}
	if (slot->dir_in && xfer->status == LIBUSB_TRANSFER_COMPLETED &&
	    xfer->actual_length > 0)
		lkpi_usb_libusb_recover_note_data();
	if (slot->bounce != NULL && slot->bounce_in &&
	    xfer->actual_length > 0 && slot->be != NULL &&
	    slot->be->transfer_buffer != NULL) {
		u32 n = (u32)xfer->actual_length;

		if (n > slot->be->transfer_buffer_length)
			n = slot->be->transfer_buffer_length;
		memcpy(slot->be->transfer_buffer, slot->bounce, n);
	}
	if (slot->zlp_pending && ep != NULL && xfer->status == LIBUSB_TRANSFER_COMPLETED) {
		int zrc;

		slot->data_actual = xfer->actual_length;
		slot->data_status = xfer->status;
		slot->zlp_pending = 0;
		libusb_fill_bulk_transfer(slot->zlp, ctx->handle, ep->addr, NULL,
		    0, xfer_cb, slot, 0);
		zrc = libusb_submit_transfer(slot->zlp);
		usb_ledger(LKPI_USB_EV_ZLP, (unsigned int)(slot - ctx->slots),
		    slot->dir_in, ep->addr, 0u, zrc, slot->be);
		if (zrc == 0) {
			g_stats.zlp_submits++;
			return;
		}
		g_stats.zlp_errors++;
	}
	slot_finish(ctx, slot, xfer->status, xfer->actual_length);
}

static int
submit_async(struct lkpi_usb_libusb *ctx, struct lkpi_usb_be_urb *be,
    struct lkpi_usb_libusb_ep *ep)
{
	struct lkpi_usb_libusb_slot *slot;
	void *buf = be->transfer_buffer;
	int in = (ep->addr & USB_DIR_IN) != 0;
	size_t len = bulk_in_len(be, in, ep->type);
	int rc;

	slot = slot_alloc(ctx, be, in);
	if (slot == NULL)
		return -LKPI_USB_BE_ERR_NOMEM;
	slot->ctx = ctx;
#if defined(CONFIG_CASE_TPUT_NO_ZLP)
	slot->zlp_pending = 0;
#else
	slot->zlp_pending = (be->transfer_flags & LKPI_USB_BE_URB_ZERO_PACKET) != 0 &&
	    be->transfer_buffer_length != 0 && ep->maxp != 0 &&
	    (be->transfer_buffer_length % ep->maxp) == 0;
#endif
	if (slot->zlp_pending)
		g_stats.zlp_eligible++;

	if (needs_bounce(buf, len, in)) {
		slot->bounce = bounce_alloc(len);
		if (slot->bounce == NULL) {
			g_stats.bounce_fails++;
			slot_release(ctx, slot);
			return -LKPI_USB_BE_ERR_NOMEM;
		}
		g_stats.bounce_allocs++;
		g_stats.bounce_bytes +=
		    (unsigned long long)len;
		slot->bounce_in = in;
		if (!in && buf != NULL)
			memcpy(slot->bounce, buf, len);
		buf = slot->bounce;
	} else {
		g_stats.aligned_runs++;
	}

	if (ep->type == USB_ENDPOINT_XFER_INT)
		libusb_fill_interrupt_transfer(slot->xfer, ctx->handle, ep->addr,
		    buf, (int)len, xfer_cb, slot, 0);
	else
		libusb_fill_bulk_transfer(slot->xfer, ctx->handle, ep->addr,
		    buf, (int)len, xfer_cb, slot, 0);

	/* The age starts at the submit, not at the staging copy: the question is
	 * how long the controller and the device hold the buffer. */
	slot->t0_ticks = lkpi_port_now_ticks();
	rc = libusb_submit_transfer(slot->xfer);
	if (rc == 0) {
		usb_ledger(LKPI_USB_EV_SUBMIT,
		    (unsigned int)(slot - ctx->slots), in, ep->addr,
		    (uint32_t)len, 0, be);
		rearm_note_submit(ep->addr);
	}
	if (rc != 0) {
		slot->t0_ticks = 0u;
		if (slot->bounce != NULL) {
			bounce_free(slot->bounce);
			slot->bounce = NULL;
		}
		slot_release(ctx, slot);
		return map_libusb_error(rc);
	}
	return 0;
}

static int
submit_sync(struct lkpi_usb_libusb *ctx, struct lkpi_usb_be_urb *be,
    struct lkpi_usb_libusb_ep *ep)
{
	void *buf = be->transfer_buffer;
	void *bounce = NULL;
	int in = (ep->addr & USB_DIR_IN) != 0;
	size_t len = bulk_in_len(be, in, ep->type);
	int transferred = 0;
	int rc;
	uint64_t t0_ticks;

	if (needs_bounce(buf, len, in)) {
		bounce = bounce_alloc(len);
		if (bounce == NULL) {
			g_stats.bounce_fails++;
			return -LKPI_USB_BE_ERR_NOMEM;
		}
		g_stats.bounce_allocs++;
		g_stats.bounce_bytes +=
		    (unsigned long long)len;
		if (!in && buf != NULL)
			memcpy(bounce, buf, len);
		buf = bounce;
	} else {
		g_stats.aligned_runs++;
	}

	t0_ticks = lkpi_port_now_ticks();
	if (ep->type == USB_ENDPOINT_XFER_INT)
		rc = libusb_interrupt_transfer(ctx->handle, ep->addr, buf,
		    (int)len, &transferred, be->timeout);
	else
		rc = libusb_bulk_transfer(ctx->handle, ep->addr, buf,
		    (int)len, &transferred, be->timeout);
	lat_note(t0_ticks, in);

	if (bounce != NULL) {
		if (in && transferred > 0 && buf != NULL) {
			u32 n = (u32)transferred;

			if (n > be->transfer_buffer_length)
				n = be->transfer_buffer_length;
			memcpy(be->transfer_buffer, bounce, n);
		}
		bounce_free(bounce);
	}

	be->actual_length = (u32)transferred;
	be->errorcode = rc < 0 ? map_libusb_error(rc) : 0;
	g_stats.completions++;
	if (be->errorcode != 0) {
		g_stats.errors++;
		if (be->errorcode == -LKPI_USB_BE_ERR_TIMEOUT)
			g_stats.timeouts++;
	} else if (in) {
		g_stats.bytes_in += (unsigned long long)be->actual_length;
	} else {
		g_stats.bytes_out += (unsigned long long)be->actual_length;
	}
	return 0;
}

static int
lkpi_usb_libusb_submit_urb_inner(void *arg, struct lkpi_usb_be_urb *be)
{
	struct lkpi_usb_libusb *ctx = arg;
	struct lkpi_usb_libusb_ep *ep;

	if (ctx == NULL || ctx->handle == NULL)
		return -LKPI_USB_BE_ERR_NODEV;
	if (be == NULL)
		return -LKPI_USB_BE_ERR_INVAL;
	g_stats.submits++;

	if (be->setup != NULL) {
		int rc = lkpi_usb_libusb_control_transfer(ctx, be->hport,
		    (const struct lkpi_usb_setup_packet *)be->setup,
		    be->transfer_buffer);
		g_stats.completions++;
		if (rc != 0) {
			g_stats.errors++;
			if (rc == -LKPI_USB_BE_ERR_TIMEOUT)
				g_stats.timeouts++;
		} else if ((((const unsigned char *)be->setup)[0] & 0x80u) != 0u) {
			g_stats.bytes_in += (unsigned long long)be->transfer_buffer_length;
		} else {
			g_stats.bytes_out += (unsigned long long)be->transfer_buffer_length;
		}
		if (be->timeout == 0 && be->complete != NULL) {
			be->actual_length = rc == 0 ? be->transfer_buffer_length : 0;
			be->errorcode = rc;
			be->complete(be->arg, rc == 0 ? (int)be->transfer_buffer_length : 0);
		}
		return rc;
	}

	ep = urb_ep(be);
	if (ep == NULL)
		return -LKPI_USB_BE_ERR_INVAL;
	if (be->timeout != 0)
		return submit_sync(ctx, be, ep);
	return submit_async(ctx, be, ep);
}

/* The seam-entry census wrapper (WIFI_SEAM): the whole submit, including the
 * staging allocation, the ctx mutex and the controller call, is timed; the
 * entry's DAIF depth says whether the caller entered with interrupts already
 * masked.  With the lever off these helpers expand to constants. */
static int
lkpi_usb_libusb_submit_urb(void *arg, struct lkpi_usb_be_urb *be)
{
	uint32_t crit = seam_crit();
	uint64_t t0 = seam_now_us();
	int rc = lkpi_usb_libusb_submit_urb_inner(arg, be);

	if (crit != 0u)
		g_stats.submits_in_crit++;
	seam_max(&g_stats.submit_us_max, t0);
	return rc;
}

static int
lkpi_usb_libusb_kill_urb_inner(void *arg, struct lkpi_usb_be_urb *be)
{
	struct lkpi_usb_libusb *ctx = arg;
	struct lkpi_usb_libusb_slot *slot;
	int rc = 0;

	if (ctx == NULL || be == NULL)
		return -LKPI_USB_BE_ERR_INVAL;

	osMutexAcquire(ctx->lock, osWaitForever);
	slot = slot_find(ctx, be);
	if (slot != NULL)
		g_stats.cancels++;
	if (slot == NULL) {
		osMutexRelease(ctx->lock);
		return -LKPI_USB_BE_ERR_INVAL;
	}
	slot->kill_wait = 1;
	usb_ledger(LKPI_USB_EV_KILL, (unsigned int)(slot - ctx->slots),
	    slot->dir_in, urb_ep_addr(slot->be),
	    slot->be != NULL ? slot->be->transfer_buffer_length : 0u, 0,
	    slot->be);
	osMutexRelease(ctx->lock);

	if (slot->xfer != NULL)
		rc = libusb_cancel_transfer(slot->xfer);
	if (slot->zlp != NULL && slot->zlp->status == LIBUSB_TRANSFER_COMPLETED)
		(void)libusb_cancel_transfer(slot->zlp);
	if (rc != 0 && rc != LIBUSB_ERROR_NOT_FOUND)
		return map_libusb_error(rc);

	(void)osSemaphoreAcquire(slot->killed, LKPI_USB_KILL_WAIT_MS);
	return 0;
}

static int
lkpi_usb_libusb_kill_urb(void *arg, struct lkpi_usb_be_urb *be)
{
	uint32_t crit = seam_crit();
	uint64_t t0 = seam_now_us();
	int rc = lkpi_usb_libusb_kill_urb_inner(arg, be);

	if (crit != 0u)
		g_stats.kills_in_crit++;
	seam_max(&g_stats.kill_us_max, t0);
	return rc;
}

static int
lkpi_usb_libusb_control_transfer_inner(void *arg,
    struct lkpi_usb_be_hubport *port,
    const struct lkpi_usb_setup_packet *setup, void *buffer)
{
	struct lkpi_usb_libusb *ctx = arg;
	int rc;

	(void)port;
	if (ctx == NULL || ctx->handle == NULL)
		return -LKPI_USB_BE_ERR_NODEV;
	if (setup == NULL)
		return -LKPI_USB_BE_ERR_INVAL;

	rc = libusb_control_transfer(ctx->handle, setup->bmRequestType,
	    setup->bRequest, setup->wValue, setup->wIndex, buffer,
	    setup->wLength, 5000);
	if (rc < 0)
		return map_libusb_error(rc);
	if ((setup->bmRequestType & 0x80) != 0 && rc < setup->wLength)
		return -LKPI_USB_BE_ERR_SHORT;
	return 0;
}

static int
lkpi_usb_libusb_control_transfer(void *arg, struct lkpi_usb_be_hubport *port,
    const struct lkpi_usb_setup_packet *setup, void *buffer)
{
	uint32_t crit = seam_crit();
	uint64_t t0 = seam_now_us();
	int rc = lkpi_usb_libusb_control_transfer_inner(arg, port, setup,
	    buffer);

	if (crit != 0u)
		g_stats.ctrls_in_crit++;
	seam_max(&g_stats.ctrl_us_max, t0);
	return rc;
}

/* The lost-completion compensation (see the `poll` member's contract in
 * lkpi_usb_backend.h).  The BSP's libusb layer runs the controller's
 * completion path from this thread and counts the completions that were
 * already unclaimed when it ran - that count is a lost interrupt.  This
 * wrapper adds the one datum the ledger cannot infer: the age of the eldest
 * in-flight transfer at that moment, sampled before the dispatch while the
 * rescued completion is still unclaimed.  "The urb had been armed 800 ms"
 * is then an observation, not an inference.  No print here: the census'
 * `poll` field and the stall snapshot read these counters. */
#ifndef WIFI_USBPOLL
#define WIFI_USBPOLL	1
#endif
#ifndef WIFI_USBRECOVER
#define WIFI_USBRECOVER	1
#endif
#ifndef WIFI_USBRECOVER_LATE
#define WIFI_USBRECOVER_LATE	0
#endif

#if WIFI_USBRECOVER_LATE
/*
 * The late-enable arm: same watchdog, runtime switch.  The case turns it on
 * after the station is up, so the cancellation cannot touch the join
 * handshake; the delivery image builds this out entirely.
 */
static int g_recover_late_on;

int
lkpi_usb_libusb_recover_late_enable(int on)
{
	g_recover_late_on = on != 0;
	return 0;
}
#else
int
lkpi_usb_libusb_recover_late_enable(int on)
{
	(void)on;
	return -1;	/* this image has no late-recovery arm */
}
#endif

/* Cancel a stuck IN urb: the libusb layer's cancel runs the HCD's
 * stop-endpoint + set-tr-dequeue + doorbell, which is the only path that
 * re-points an endpoint whose host and controller views have drifted.  The
 * cancellation is then delivered to the driver as a zero-length completion
 * (xfer_cb below), which is the short packet its receive path already knows
 * how to resubmit after. */
static void
lkpi_usb_libusb_recover(struct lkpi_usb_libusb *ctx,
    struct lkpi_usb_libusb_slot *slot)
{
	if (ctx == NULL || slot == NULL)
		return;
	osMutexAcquire(ctx->lock, osWaitForever);
	if (slot->state == 0 || slot->recovering || !slot->dir_in ||
	    slot->xfer == NULL) {
		osMutexRelease(ctx->lock);
		return;
	}
	slot->recovering = 1;
	g_stats.recover_tries++;
	g_stats.recover_discarded_bytes +=
	    slot->be != NULL ? slot->be->transfer_buffer_length : 0u;
#if WIFI_USBRECOVER_LATE
	{
		static unsigned int late_logs;

		/* bounded so the arm's own activity is visible in the evidence
		 * without turning into the log flood the F10 backoff fixed */
		if (late_logs < 8u) {
			late_logs++;
			lkpi_printf(ULOG_ERROR_LEVEL,
			    "lkpiu: late recover cancel slot=%u len=%u\n",
			    (unsigned int)(slot - ctx->slots),
			    slot->be != NULL ?
			    (unsigned int)slot->be->transfer_buffer_length : 0u);
		}
	}
#endif
	osMutexRelease(ctx->lock);

	if (libusb_cancel_transfer(slot->xfer) != 0)
		slot->recovering = 0;	/* nothing to cancel after all */
}

static void
lkpi_usb_libusb_poll(void *arg)
{
	struct lkpi_usb_libusb *ctx = arg;
	struct libusb_poll_stats before, after;
	struct lkpi_usb_libusb_slot *eldest_slot = NULL;
	uint64_t now, eldest = 0u;
	unsigned int i;
	unsigned long hits, age_us = 0u;
	uint32_t hz;

	if (ctx == NULL || ctx->handle == NULL)
		return;

	now = lkpi_port_now_ticks();
	osMutexAcquire(ctx->lock, osWaitForever);
	for (i = 0u; i < LKPI_USB_LIBUSB_SLOTS; i++) {
		uint64_t age;

		if (ctx->slots[i].state == 0 || ctx->slots[i].t0_ticks == 0u ||
		    now <= ctx->slots[i].t0_ticks)
			continue;
		age = now - ctx->slots[i].t0_ticks;
		if (age > eldest) {
			eldest = age;
			eldest_slot = &ctx->slots[i];
		}
	}
	osMutexRelease(ctx->lock);

	libusb_get_poll_stats(&before);
	(void)libusb_poll_device(ctx->handle);
	libusb_get_poll_stats(&after);

	g_stats.poll_calls++;
	hits = (unsigned long)(after.hits - before.hits);
	hz = lkpi_port_ticks_per_sec();
	if (hz != 0u)
		age_us = (unsigned long)(eldest * 1000000u / hz);
	if (hits != 0u) {
		g_stats.poll_hits += hits;
		if (age_us > g_stats.poll_hit_max_age_us)
			g_stats.poll_hit_max_age_us = age_us;
	}

#if WIFI_USBRECOVER || WIFI_USBRECOVER_LATE
	/* nothing completed and the eldest receive urb is far past the point
	 * where this lane would have completed: resync the endpoint.  The gap
	 * doubles per zero-length resync in a row (up to the cap) and a run of
	 * LKPI_USB_RECOVER_STOP_STREAK stops the resync entirely, so a dead
	 * endpoint is left alone instead of being cancelled every gap.
	 * The late arm keeps the same code but runs it only after the case
	 * enabled the runtime switch (delivery builds compile this out). */
	if (
#if WIFI_USBRECOVER_LATE
	    g_recover_late_on != 0 &&
#endif
	    hz != 0u && eldest_slot != NULL && eldest_slot->dir_in != 0 &&
	    !g_recover_given_up &&
	    (
#if WIFI_USBRECOVER_LATE
	     /* The forced-kill control ignores the age window: an armed receive
	      * urb is cancelled on the gap's schedule while the arm is on, so
	      * the kill+deliver handoff is exercised on a live link.  The gap
	      * and its backoff below still bound the cancel rate. */
	     g_recover_late_on != 0 ||
#endif
	     age_us > (unsigned long)LKPI_USB_RECOVER_US)) {
		unsigned int shift = g_recover_streak;
		unsigned long long gap_us = LKPI_USB_RECOVER_GAP_US;
		unsigned long long since_us = 0u;

		if (shift > 5u)
			shift = 5u;
		gap_us <<= shift;
		if (gap_us > LKPI_USB_RECOVER_GAP_MAX_US)
			gap_us = LKPI_USB_RECOVER_GAP_MAX_US;
		if (g_last_recover_ticks != 0u && now > g_last_recover_ticks)
			since_us = (unsigned long long)
			    (now - g_last_recover_ticks) * 1000000ull /
			    (unsigned long long)hz;
		if (g_last_recover_ticks == 0u || since_us > gap_us) {
			g_last_recover_ticks = now;
			lkpi_usb_libusb_recover(ctx, eldest_slot);
		}
	}
#else
	(void)eldest_slot;
	(void)age_us;
#endif
}

static const struct lkpi_usb_be_ops lkpi_usb_libusb_ops = {
	.submit_urb = lkpi_usb_libusb_submit_urb,
	.kill_urb = lkpi_usb_libusb_kill_urb,
	.control_transfer = lkpi_usb_libusb_control_transfer,
#if WIFI_USBPOLL
	.poll = lkpi_usb_libusb_poll,
#else
	.poll = NULL,
#endif
};

const struct lkpi_usb_be_ops *
lkpi_usb_libusb_be_ops(void)
{
	return &lkpi_usb_libusb_ops;
}

int
lkpi_usb_libusb_init(struct lkpi_usb_libusb *ctx, libusb_device_handle *handle)
{
	unsigned int i;

	if (ctx == NULL || handle == NULL)
		return -1;
	memset(ctx, 0, sizeof(*ctx));
	ctx->handle = handle;
	ctx->lock = osMutexNew(NULL);
	if (ctx->lock == NULL)
		return -1;
	for (i = 0; i < LKPI_USB_LIBUSB_SLOTS; i++) {
		ctx->slots[i].state = 0;
		ctx->slots[i].ctx = ctx;
		ctx->slots[i].xfer = libusb_alloc_transfer(0);
		ctx->slots[i].zlp = libusb_alloc_transfer(0);
		ctx->slots[i].killed = osSemaphoreNew(1, 0, NULL);
		if (ctx->slots[i].xfer == NULL || ctx->slots[i].zlp == NULL ||
		    ctx->slots[i].killed == NULL) {
			lkpi_usb_libusb_fini(ctx);
			return -1;
		}
	}
	g_backend = ctx;
	return 0;
}

int
lkpi_usb_libusb_active_slots(struct lkpi_usb_libusb *ctx)
{
	unsigned int i;
	int active = 0;

	if (ctx == NULL)
		return 0;
	for (i = 0; i < LKPI_USB_LIBUSB_SLOTS; i++)
		if (ctx->slots[i].state != 0)
			active++;
	return active;
}

void
lkpi_usb_libusb_fini(struct lkpi_usb_libusb *ctx)
{
	unsigned int i;
	int active = 0;

	if (ctx == NULL)
		return;
	if (g_backend == ctx)
		g_backend = NULL;
	for (i = 0; i < LKPI_USB_LIBUSB_SLOTS; i++) {
		/* A transfer still in flight on a vanished device may not be
		 * cancellable: the BSP cancel waits for a completion that will
		 * never arrive.  Detach abandons those slots and the caller
		 * leaks this context; abandoning the completion (be = NULL)
		 * makes a later callback harmless. */
		if (ctx->slots[i].state != 0) {
			ctx->slots[i].be = NULL;
			active++;
			continue;
		}
		if (ctx->slots[i].xfer != NULL) {
			libusb_free_transfer(ctx->slots[i].xfer);
			ctx->slots[i].xfer = NULL;
		}
		if (ctx->slots[i].zlp != NULL) {
			libusb_free_transfer(ctx->slots[i].zlp);
			ctx->slots[i].zlp = NULL;
		}
		if (ctx->slots[i].killed != NULL) {
			osSemaphoreDelete(ctx->slots[i].killed);
			ctx->slots[i].killed = NULL;
		}
	}
	if (active == 0) {
		if (ctx->lock != NULL) {
			osMutexDelete(ctx->lock);
			ctx->lock = NULL;
		}
		ctx->handle = NULL;
	}
}
