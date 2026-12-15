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

/*
 * The URB ledger arm (WIFI_URBLEDGER): a per-slot transition transcript for
 * the receive stall the depth counters could not explain.
 *
 * Why it exists: on 2026-12-11 (F9, runs/rtw88/2026-12-11-s5-stab/f9-libusb)
 * one snapshot said the engine held an in-flight receive urb (in_flight=1,
 * qlen=3) while this backend reported active_in=0, and the controller view
 * said the TD was armed with the endpoint running. Three counters read at
 * three instants cannot say which shape is true: (a) a slot is active and the
 * completion was lost, (b) a slot was released while the engine still holds
 * the urb, or (c) a slot was released and a stale callback arrived later. A
 * depth counter is one number; this ledger keeps the transitions, so the
 * state machine is auditable after the fact instead of re-sampled and guessed.
 *
 * 0 (delivery default) compiles every recorder call to nothing: no clock
 * stamp, no ring store, no print. 1 turns on a 64-entry ring; each event
 * writer stays a handful of stores inside the same short critical section the
 * always-measured counters use. Observations only - no data-path decision
 * reads the ring, and recording never changes a return value or the ordering
 * of completions. Only the asynchronous slot state machine is recorded;
 * synchronous bulk/interrupt (timeout != 0) and control transfers never take
 * a slot and therefore produce no events.
 */
#ifndef WIFI_URBLEDGER
#define WIFI_URBLEDGER	0
#endif

/* one transition ring slot (see lkpi_usb_libusb_ev_dump()) */
#define LKPI_USB_EV_RING	64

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
	int				dir_in;		/* this transfer reads the device */
	int				recovering;	/* a lost-endpoint recovery owns it */
	uint64_t			t0_ticks;	/* submit stamp, see the seam below */
	unsigned long			submit_seq;	/* slots handed out for this slot */
	unsigned long			cb_seq;		/* data callbacks run */
	int				last_status;	/* be errorcode of the last completion */
};

/*
 * One recorded transition of a slot's state machine. tick is the image's
 * monotonic clock (lkpi_port_now_ticks()); slot is the table index; dir is 1
 * for IN (the urb reads the device) and 0 for OUT; ep is the endpoint address
 * the urb targeted; len and status mean what the kind says (see the enum); be
 * is the engine urb pointer, so a slot row and an event can be correlated
 * without guessing which transfer they describe.
 */
struct lkpi_usb_be_ev {
	uint64_t	tick;
	uint8_t		slot;
	uint8_t		kind;
	uint8_t		dir;
	uint8_t		ep;
	uint32_t	len;
	int		status;
	const void	*be;
};

/*
 * The transition kinds, in the order one completion cycle normally produces
 * them (the ring keeps oldest first, see lkpi_usb_libusb_ev_dump()):
 *   SUBMIT  libusb_submit_transfer() accepted the data transfer (status 0,
 *           len = the requested length)
 *   CB      the data transfer's libusb callback entered (status = the raw
 *           libusb_transfer_status value, len = actual_length)
 *   FINISH  slot_finish(): the completion is about to be handed to the driver
 *           (status = be->errorcode, 0 or negative, len = be->actual_length)
 *   RELEASE the slot was given back without a completion (a failed submit or
 *           a failed staging allocation; status 0, len = requested length)
 *   KILL    kill_urb() found the slot and started the cancel (status 0)
 *   DUP     a data callback arrived for a slot whose cb_seq has caught up with
 *           submit_seq: the libusb transfer object was delivered twice, or a
 *           stale completion arrived after the slot was reused (status = raw
 *           libusb status, len = xfer->length)
 *   ZLP     the zero-length-packet stage was re-submitted (status = the
 *           libusb_submit_transfer() return code, len 0)
 */
enum lkpi_usb_be_ev_kind {
	LKPI_USB_EV_SUBMIT = 0,
	LKPI_USB_EV_CB,
	LKPI_USB_EV_FINISH,
	LKPI_USB_EV_RELEASE,
	LKPI_USB_EV_KILL,
	LKPI_USB_EV_DUP,
	LKPI_USB_EV_ZLP,
};

/*
 * One slot-table row, as read by lkpi_usb_libusb_slot_rows(). This is the
 * "is anything really armed" side of the F9 contradiction: state/be/dir_in
 * say what the backend owns at the sampling instant, while the depth counters
 * say what it believes it owns. len is the armed urb's requested length (0
 * when free); last_status is the be errorcode of the last completion that ran
 * on this slot and deliberately survives slot reuse (the history is the
 * point); bounce/zlp are the staging and zero-length-packet stages of the
 * armed transfer.
 */
struct lkpi_usb_libusb_slot_row {
	unsigned int	slot;		/* table index 0..LKPI_USB_LIBUSB_SLOTS-1 */
	int		state;		/* 0 free, 1 active, 2 completing */
	uint8_t		ep;		/* endpoint address of the armed urb */
	int		dir_in;		/* the armed urb reads the device */
	uint32_t	len;		/* be->transfer_buffer_length, 0 if free */
	unsigned int	bounce;		/* a private staging block is armed */
	unsigned int	zlp;		/* the ZLP stage is pending/armed */
	unsigned long	age_us;		/* submit -> now, 0 when free/no clock */
	const void	*be;		/* the engine urb, NULL when free */
	unsigned long	submit_seq;	/* slots handed out for this slot */
	unsigned long	cb_seq;		/* data callbacks run */
	int		last_status;	/* be->errorcode of the last completion */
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
 * Submit -> completion age, per direction, in microseconds. A log2 histogram
 * (bucket i counts samples in [2^i, 2^(i+1)) us) answers the two questions a
 * mean cannot: whether the mode is "a few hundred microseconds" and how long
 * the tail is. The counts are observations only.
 */
#define LKPI_USB_LAT_BUCKETS	24u

struct lkpi_usb_lat {
	unsigned long		n;
	unsigned long long	total_us;
	unsigned long		max_us;
	unsigned int		bucket[LKPI_USB_LAT_BUCKETS];
};

/*
 * Transport counters for the S5 four-layer census: every URB the engine hands
 * to this backend, every completion it delivers, the byte counts split by
 * direction, the staging (bounce) traffic, the in-flight depth and the
 * per-direction transfer age. They are read-only observations (no data-path
 * decision reads them); a counter reset is offered so the join case can exclude
 * the known first-firmware-boot reset/re-enumerate from E7's post-attach window.
 *
 * The bounce counters say how much of the traffic needs the private aligned
 * staging block (the BSP xHCI port requires 64 B-aligned transfer buffers and
 * rtw88's are not), and the aligned counter says how often the caller's buffer
 * could be handed through as-is. The active counters are the asynchronous
 * transfer depth this seam actually gives the driver, split by direction: the
 * libusb adapter holds one active request per endpoint, so a driver that arms
 * four receive URBs still sees depth one. The split matters to a stalled
 * window's diagnosis - "an IN urb is armed and producing nothing" and "no IN
 * urb is armed at all" are different faults.
 */
struct lkpi_usb_libusb_stats {
	unsigned long	submits;
	unsigned long	completions;
	unsigned long	errors;
	unsigned long	timeouts;	/* -110 class: the E7 signal */
	unsigned long	zlp_eligible;	/* OUT URBs whose length hit a maxp boundary */
	unsigned long	zlp_submits;
	unsigned long	zlp_completions;
	unsigned long	zlp_errors;
	unsigned long	cancels;
	unsigned long long bytes_out;
	unsigned long long bytes_in;
	/* staging: an unaligned buffer is copied through a private block */
	unsigned long	bounce_allocs;
	unsigned long	bounce_fails;
	unsigned long long bounce_bytes;
	unsigned long	aligned_runs;	/* handed through with no staging */
	/* the staging allocation's own wall time (alloc side; the free is not
	 * measured): a static aligned stage pool is only worth building if this
	 * is a real fraction of the transfer's cost */
	unsigned long	bounce_us_total;
	unsigned long	bounce_us_n;
	/*
	 * The D2 cost, always measured: completion handoff -> the next submit of
	 * the same endpoint, split by direction.  The engine's drain thread is
	 * between those two points (event thread -> done list -> drain -> driver
	 * callback -> resubmit), so this number is the whole "re-arm" hop, not a
	 * guess.  It is the throughput lever's first measurement: if it is a
	 * small fraction of the transfer time, the wall is the single in-flight
	 * transfer itself, not the scheduling.
	 */
	unsigned long	rearm_in_n;
	unsigned long long rearm_in_us;
	unsigned long	rearm_in_max_us;
	unsigned long	rearm_out_n;
	unsigned long long rearm_out_us;
	unsigned long	rearm_out_max_us;
	/*
	 * T2 BITE: the completion context's two segments, cumulative for the
	 * boot (the adapter's USB_BITE build only; zero otherwise):
	 * waitup_to_cb = HCD interrupt waitup -> adapter completion callback;
	 * cb_to_evt = that callback -> event-thread dispatch.  Diagnostic only.
	 */
	unsigned long	bite_n;
	unsigned long long bite_waitup_to_cb_us;
	unsigned long	bite_waitup_to_cb_max_us;
	unsigned long long bite_cb_to_evt_us;
	unsigned long	bite_cb_to_evt_max_us;
	/*
	 * The seam-entry census (WIFI_SEAM): how often a seam call was entered
	 * with interrupts already masked, and how long the call then took.  A
	 * long submit/kill/control entered with os_crit_nest != 0 is the
	 * "blocking inside a spinlock" shape the F4 round hunts: the wall time
	 * of the call is the time the calling task held the section.  The
	 * staging column is the worst bounce allocation, because that is the
	 * one heap touch this backend adds to every transfer.  Observations
	 * only; no data-path decision reads them.
	 */
	unsigned long	submits_in_crit;
	unsigned long	kills_in_crit;
	unsigned long	ctrls_in_crit;
	unsigned long	submit_us_max;
	unsigned long	kill_us_max;
	unsigned long	ctrl_us_max;
	unsigned long	bounce_us_max;
	/* a data-transfer callback entered with no new submit since the previous
	 * one: the libusb transfer object was delivered twice (or a stale
	 * completion arrived after the slot was reused).  The engine has its own
	 * duplicate-claim latch; this one names the layer below it. */
	unsigned long	dup_callbacks;
	/* asynchronous depth (one slot = one backend transfer in flight) */
	unsigned long	active_in;	/* async slots held by IN urbs */
	unsigned long	active_out;
	unsigned long	active_high_in;
	unsigned long	active_high_out;
	/*
	 * The scan side of the depth census. active_in/active_out above stay the
	 * historical counters (incremented when a slot is handed out, decremented
	 * when it is released or finished); the _scan values are recomputed by
	 * walking the slot table at read time, under the same backend lock, and
	 * the mismatch is the absolute difference between the two. They exist
	 * because the F9 stall (2026-12-11) left "engine: in_flight=1" and
	 * "backend: active_in=0" in the same snapshot: when the counter and the
	 * table disagree, that drift is itself the observation, and a reader must
	 * be able to see it instead of trusting one number. slot_state_count is
	 * the table walk's 0/1/2 histogram.
	 */
	unsigned long	active_in_scan;
	unsigned long	active_out_scan;
	unsigned long	active_mismatch_in;
	unsigned long	active_mismatch_out;
	unsigned long	slot_state_count[3];
	struct lkpi_usb_lat lat_in;
	struct lkpi_usb_lat lat_out;
	/*
	 * The lost-completion compensation (CONFIG/WIFI_USBPOLL): how many
	 * times the engine asked this backend to run the controller's
	 * completion path, and how many completions were already unclaimed
	 * when it ran.  A hit is a completion the controller had produced that
	 * no interrupt claimed; the age is the submit-to-poll age of the
	 * eldest completion caught that way, so "the urb had been armed for
	 * 800 ms" is on the ledger, not inferred.
	 */
	unsigned long	poll_calls;
	unsigned long	poll_hits;
	unsigned long	poll_hit_max_age_us;
	/*
	 * The bounded recovery of a receive endpoint that stopped completing:
	 * how many times the backend cancelled an IN urb that had been armed
	 * for longer than the recovery window (the cancel is the HCD's
	 * stop-endpoint + set-tr-dequeue + doorbell, i.e. the resync), and how
	 * many of those handed the driver a zero-length short packet so it
	 * re-arms.  discarded bytes is the requested length of those urbs - an
	 * upper bound on what the recovery threw away.
	 */
	unsigned long	recover_tries;
	unsigned long	recover_ok;
	unsigned long long recover_discarded_bytes;
	/*
	 * Consecutive recoveries that produced no real receive data: the
	 * backoff multiplier doubles with this streak, and after
	 * LKPI_USB_RECOVER_STOP_STREAK the backend stops resyncing the endpoint
	 * (recover_giveup) instead of cancelling it every gap forever.  A
	 * completion that actually carried bytes resets the streak.
	 */
	unsigned long	recover_streak_max;
	unsigned long	recover_giveup;
	/* completions the recovery produced by turning a cancel into a
	 * zero-length short packet: the driver sees them, but they are not
	 * data-plane progress and the throughput case subtracts them */
	unsigned long	recovered;
};

void lkpi_usb_libusb_stats_get(struct lkpi_usb_libusb_stats *out);
void lkpi_usb_libusb_stats_reset(void);

/*
 * The URB ledger readers (see the WIFI_URBLEDGER block at the top and the
 * ring/type comments above). Both are safe from task context, bounded by the
 * caller's buffer and never allocate.
 *
 * slot_rows() fills one row per slot in slot-index order and returns the
 * number of rows written; 0 when no backend is attached or its mutex is not
 * available. It takes the backend's mutex the same way the rest of this file
 * does, so a snapshot task may call it while transfers are in flight.
 *
 * ev_dump() copies the newest min(recorded, max) transition records in
 * chronological order, oldest first, and returns the number copied; 0 when
 * the WIFI_URBLEDGER arm is off or nothing has been recorded. The copy is
 * taken under the same short critical section the writers use. A census
 * phase boundary that calls lkpi_usb_libusb_stats_reset() empties the ring
 * too, so a dump after a reset covers only transitions since that reset.
 */
int lkpi_usb_libusb_slot_rows(struct lkpi_usb_libusb_slot_row *out, int max);
/* the no-mutex variant for the fault reporter (see the .c comment) */
int lkpi_usb_libusb_slot_rows_raw(struct lkpi_usb_libusb_slot_row *out, int max);
int lkpi_usb_libusb_ev_dump(struct lkpi_usb_be_ev *out, int max);

/*
 * The image's monotonic clock seam, in hardware ticks (24 MHz on this board:
 * CNTFRQ/cntvct_el0). The backend stamps one transfer at submit and ages it at
 * completion; the portable files carry no architectural register access, so
 * the image supplies the two functions (ports/freertos/board_clock.c on the
 * board, a fake clock in the host test). A zero frequency means "no clock",
 * and the backend then skips the age accounting.
 */
uint64_t lkpi_port_now_ticks(void);
uint32_t lkpi_port_ticks_per_sec(void);

int lkpi_usb_libusb_init(struct lkpi_usb_libusb *ctx,
	    libusb_device_handle *handle);
void lkpi_usb_libusb_fini(struct lkpi_usb_libusb *ctx);
int lkpi_usb_libusb_active_slots(struct lkpi_usb_libusb *ctx);
const struct lkpi_usb_be_ops *lkpi_usb_libusb_be_ops(void);

/*
 * The late RX-recovery arm (WIFI_USBRECOVER_LATE): the compile-time
 * WIFI_USBRECOVER watchdog cancels a receive urb that stays armed past
 * LKPI_USB_RECOVER_US, which is exactly the kill+deliver handoff the ADR-0008
 * residual lives on - but on this lane it also cancelled healthy urbs during
 * the join handshake (measured 2026-12-11: 1/9 cold boots joined with the arm
 * always on).  A diagnostic image may therefore build the same watchdog with a
 * runtime switch and have the case enable it AFTER the station is up, so the
 * cancellation only runs while the data path is live.  It is a forced-kill
 * control for the ADR-0008 reopen condition, not a delivery lever: the
 * delivery images build this out and the function then returns -1.
 */
int lkpi_usb_libusb_recover_late_enable(int on);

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
