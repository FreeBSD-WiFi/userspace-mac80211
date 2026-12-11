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
	int				dir_in;		/* this transfer reads the device */
	int				recovering;	/* a lost-endpoint recovery owns it */
	uint64_t			t0_ticks;	/* submit stamp, see the seam below */
	unsigned long			submit_seq;	/* slots handed out for this slot */
	unsigned long			cb_seq;		/* data callbacks run */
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
