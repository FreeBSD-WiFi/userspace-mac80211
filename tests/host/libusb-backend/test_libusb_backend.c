/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host test for the RTOS libusb backend: control, async bulk, sync bulk,
 * cancel and the ZLP chain. The fake libusb completes transfers synchronously.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "lkpi_usb_libusb.h"
#include "libusb.h"
#include <linux/usb.h>

static libusb_device_handle *fake_handle = (libusb_device_handle *)0x1;
static int completions;
static int last_actual;
static int last_error;

static void
done(void *arg, int nbytes)
{
	(void)arg;
	completions++;
	last_actual = nbytes;
}

static struct lkpi_usb_be_ep ep;
static struct lkpi_usb_libusb_ep ep_ctx;
static struct lkpi_usb_be_hubport port;
static struct lkpi_usb_libusb ctx;

static void
setup(void)
{
	fake_libusb_reset();
	completions = 0;
	last_actual = -1;
	last_error = 0;
	memset(&ep_ctx, 0, sizeof(ep_ctx));
	ep_ctx.addr = 0x84;
	ep_ctx.type = USB_ENDPOINT_XFER_BULK;
	ep_ctx.maxp = 512;
	memset(&ep, 0, sizeof(ep));
	ep.hcpriv = &ep_ctx;
	memset(&port, 0, sizeof(port));
	port.hcpriv = &ctx;
	assert(lkpi_usb_libusb_init(&ctx, fake_handle) == 0);
}

static void
teardown(void)
{
	lkpi_usb_libusb_fini(&ctx);
}

/* The lost-completion seam: the fake controller has a completion waiting that
 * no interrupt carried; one poll runs the controller path from this thread and
 * the backend counts it as a hit with the age of the eldest in-flight urb. */
static void
test_poll(void)
{
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	unsigned char buf[64];
	int rc;

	setup();
	completions = 0;
	memset(&st, 0, sizeof(st));
	lkpi_usb_libusb_stats_reset();
	assert(lkpi_usb_libusb_be_ops()->poll != NULL);

	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = 64;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	assert(completions == 0);

	/* the interrupt never arrives; the controller has the completion */
	fake_libusb_poll_arm(t);
	usleep(2000);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	assert(completions == 1);

	lkpi_usb_libusb_stats_get(&st);
	assert(st.poll_calls == 1u);
	assert(st.poll_hits == 1u);
	assert(st.poll_hit_max_age_us >= 1000u);
	assert(st.active_in == 0u);
	assert(st.completions == 1u);

	/* nothing waiting: a poll is a no-op and is not a hit */
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.poll_calls == 2u);
	assert(st.poll_hits == 1u);

	teardown();
}

/* The bounded recovery: a receive urb armed past the recovery window with
 * nothing completing is cancelled through the HCD and handed to the driver as
 * a zero-length short packet, which is what its receive path resubmits after.
 * The fake's cancel completes synchronously, as a real cancel would from the
 * cancelling thread. */
static void
test_recover(void)
{
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	unsigned char buf[64];
	int rc;

	setup();
	completions = 0;
	last_actual = -1;
	lkpi_usb_libusb_stats_reset();

	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = 64;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL);

	/* nothing pending in the controller: the poll recovers instead of
	 * draining, once the urb is older than the recovery window */
	usleep(800000);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.recover_tries == 1u);
	assert(st.recover_ok == 1u);
	assert(completions == 1);
	assert(last_actual == 0);
	assert(st.active_in == 0u);

	/* a fresh submit inside the recovery gap is not second-guessed */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = 64;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.recover_tries == 1u);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 20);
	assert(completions == 2);

	teardown();
}

/* The recovery backoff: a resync that keeps handing the driver a zero-length
 * completion is not evidence the endpoint recovered. The gap doubles per
 * zero-length resync, a run of them stops the resync entirely (a give-up, not
 * a silent change), and the first completion that carries bytes clears both.
 * The host harness shortens the three geometry constants (see this test's
 * Makefile) the same way the pool's host contract selects a scenario
 * geometry; the board build keeps 700 ms / 1.5 s / 8. */
static void
test_recover_backoff(void)
{
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	unsigned char buf[64];

	setup();
	completions = 0;
	lkpi_usb_libusb_stats_reset();

	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = 64;
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	assert(fake_libusb_active() != NULL);
	usleep(250000);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.recover_tries == 1u);
	assert(st.recovered == 1u);
	assert(st.recover_streak_max == 1u);
	assert(st.recover_giveup == 0u);
	assert(st.active_in == 0u);

	/* the gap doubled to 400 ms: a fresh urb is not resynced at 250 ms */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = 64;
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	usleep(250000);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.recover_tries == 1u);

	/* past the doubled gap: the second zero-length resync, and with the
	 * harness's two-step stop rule that is the give-up */
	usleep(250000);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.recover_tries == 2u);
	assert(st.recovered == 2u);
	assert(st.recover_giveup == 1u);
	assert(completions == 2);

	/* a given-up endpoint is left alone: no third cancel */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = 64;
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	usleep(250000);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.recover_tries == 2u);

	/* data proves the endpoint alive: the streak and the give-up clear */
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 20);
	lkpi_usb_libusb_stats_get(&st);
	assert(last_actual == 20);
	/* the give-up count is history and stays; the lift shows as the next
	 * recovery being possible again (asserted below) */
	assert(st.recover_giveup == 1u);

	/* and the recovery is allowed again (history is cumulative) */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = 64;
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	assert(fake_libusb_active() != NULL);
	usleep(250000);
	lkpi_usb_libusb_be_ops()->poll(&ctx);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.recover_tries == 3u);
	assert(st.recovered == 3u);

	teardown();
}

static void
test_control(void)
{
	struct lkpi_usb_setup_packet sp = {
		.bmRequestType = 0x80, .bRequest = 6, .wValue = 0x0100,
		.wIndex = 0, .wLength = 18,
	};
	struct lkpi_usb_be_urb be;
	uint8_t buf[18];
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.setup = &sp;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	be.arg = NULL;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	assert(completions == 1);
	assert(be.errorcode == 0);
	assert(be.actual_length == sizeof(buf));
	teardown();
}

static void
test_async_bulk(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[64];
	struct libusb_transfer *t;
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);
	assert(completions == 1);
	assert(last_actual == 64);
	assert(be.actual_length == 64);
	assert(be.errorcode == 0);
	teardown();
}

static void
test_sync_bulk(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[32];
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.timeout = 1000;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	assert(completions == 0);
	assert(be.actual_length == sizeof(buf));
	assert(be.errorcode == 0);
	teardown();
}

static void
test_kill(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[64];
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	rc = lkpi_usb_libusb_be_ops()->kill_urb(&ctx, &be);
	assert(rc == 0);
	assert(completions == 1);
	assert(be.errorcode == -LKPI_USB_BE_ERR_CANCELLED);
	teardown();
}

static void
test_zlp(void)
{
	struct lkpi_usb_be_urb be;
	uint8_t buf[512];
	struct libusb_transfer *t;
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.transfer_flags = LKPI_USB_BE_URB_ZERO_PACKET;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL && t->length == 512);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 512);
	assert(completions == 0);
	t = fake_libusb_active();
	assert(t != NULL && t->length == 0);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 0);
	assert(completions == 1);
	assert(last_actual == 512);
	assert(be.errorcode == 0);
	teardown();
}

static void
test_census(void)
{
	struct lkpi_usb_be_urb be;
	struct lkpi_usb_libusb_stats st;
	uint8_t raw[128 + 64];
	uint8_t *aligned;
	uint8_t *misaligned;
	struct libusb_transfer *t;
	uint64_t t0;
	int rc;

	setup();
	lkpi_usb_libusb_stats_reset();

	/* (1) an unaligned buffer takes the private aligned staging block */
	aligned = (uint8_t *)(((uintptr_t)raw + 63u) & ~(uintptr_t)63u);
	misaligned = aligned + 8u;
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = misaligned;
	be.transfer_buffer_length = 64;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.submits == 1u);
	assert(st.bounce_allocs == 1u);
	assert(st.bounce_bytes == 64u);
	assert(st.aligned_runs == 0u);
	assert(st.active_in == 1u);	/* the fake endpoint is 0x84: IN */
	assert(st.active_out == 0u);
	assert(st.active_high_in >= 1u);
	t = fake_libusb_active();
	assert(t != NULL);
	/* the age histogram needs a tick of wall time before the completion */
	t0 = lkpi_port_now_ticks();
	while (lkpi_port_now_ticks() - t0 < 4u) {
	}
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.completions == 1u);
	assert(st.active_in == 0u);
	assert(st.active_out == 0u);
	assert(st.lat_in.n == 1u);	/* ep_ctx.addr is 0x84: IN */
	assert(st.lat_out.n == 0u);

	/* (2) the aligned buffer is handed to the controller as-is */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = aligned;
	be.transfer_buffer_length = 64;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.bounce_allocs == 1u);
	assert(st.aligned_runs == 1u);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.lat_in.n == 2u);
	assert(st.active_in == 0u);

	/* (3) a sync transfer is one completion and one age sample too */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = aligned;
	be.transfer_buffer_length = 64;
	be.timeout = 1000;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.completions == 3u);
	assert(st.lat_in.n == 3u);
	assert(st.active_in == 0u);
	assert(st.active_out == 0u);

	teardown();
}

/* The seam-entry census (WIFI_SEAM): a submit entered with interrupts already
 * masked is counted, the same call from task context is not. The fake defines
 * the BSP's os_crit_nest so the backend's weak reference resolves. */
extern volatile uint32_t os_crit_nest;

static void
test_seam_in_crit(void)
{
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	uint8_t buf[64];

	setup();
	lkpi_usb_libusb_stats_reset();
	os_crit_nest = 1;
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	os_crit_nest = 0;
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);

	/* the same shape from task context is not counted */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);

	lkpi_usb_libusb_stats_get(&st);
	assert(st.submits_in_crit == 1u);
	assert(st.completions == 2u);
	teardown();
}

/*
 * The kill contract (F4): the seam says a kill delivers the transfer's one
 * completion itself. The adapter's cancel only starts the HCD kill; the
 * completion is handed back by the event thread, and this backend waits a
 * bounded time for it and returns 0 even when it has not arrived. The fake's
 * deferred cancel reproduces that handoff: the test records the shape (the
 * fix round flips the assertion to require the completion before return).
 */
static void
test_kill_deferred(void)
{
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	uint8_t buf[64];
	int rc;

	setup();
	completions = 0;
	fake_libusb_set_cancel_deferred(1);
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	rc = lkpi_usb_libusb_be_ops()->kill_urb(&ctx, &be);
	assert(rc == 0);
	printf("libusb-backend: CONTRACT kill returned 0 before delivery\n");
	assert(completions == 0);

	fake_libusb_complete(t, LIBUSB_TRANSFER_CANCELLED, 0);
	assert(completions == 1);
	assert(be.errorcode == -LKPI_USB_BE_ERR_CANCELLED);
	teardown();
}

/* A kill's deferred cancel is overtaken by the real completion: exactly one
 * completion reaches the driver, and the late cancel does not add a second. */
static void
test_kill_race(void)
{
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	uint8_t buf[64];

	setup();
	completions = 0;
	fake_libusb_set_cancel_deferred(1);
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	assert(lkpi_usb_libusb_be_ops()->kill_urb(&ctx, &be) == 0);
	assert(completions == 0);

	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 32);
	assert(completions == 1);
	assert(last_actual == 32);
	assert(be.errorcode == 0);
	fake_libusb_complete(t, LIBUSB_TRANSFER_CANCELLED, 0);
	assert(completions == 1);
	teardown();
}

/* The two always-measured prices the F9 plan needs before it changes any
 * scheduling: (1) the completion->next-submit gap of one endpoint (the engine
 * drain + driver callback + resubmit hop) and (2) the staging allocation's own
 * wall time for an unaligned transfer.  The fake clock is real monotonic time
 * at 1 tick = 1 us, so a sleep between the completion and the resubmit is a
 * lower bound the test can assert. */
static void
test_rearm_bounce(void)
{
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	unsigned char raw[192];
	int rc;

	setup();
	lkpi_usb_libusb_stats_reset();

	/* first transfer, deliberately unaligned: the staging block runs */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = raw + 1;
	be.transfer_buffer_length = 64;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);
	assert(completions == 1);

	usleep(3000);

	/* the driver resubmits: this closes the re-arm gap */
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = raw + 1;
	be.transfer_buffer_length = 64;
	be.complete = done;
	rc = lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be);
	assert(rc == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);
	assert(completions == 2);

	lkpi_usb_libusb_stats_get(&st);
	assert(st.rearm_in_n == 1u);
	assert(st.rearm_in_us >= 3000u);
	assert(st.rearm_in_max_us >= 3000u);
	assert(st.rearm_out_n == 0u);
	assert(st.bounce_allocs == 2u);
	assert(st.bounce_us_n == 2u);
	assert(st.bounce_us_total <= st.bounce_us_max * st.bounce_us_n);
	teardown();
}

/*
 * The per-slot ledger's first question (F9, 2026-12-11): the engine said an IN
 * urb was in flight while the backend said active_in=0. This test arms one
 * receive transfer and reads the table before any completion, so it can show
 * what "armed" looks like when it is real: exactly one slot in state 1 with
 * the IN direction, the urb pointer and a nonzero submit age, and a scan side
 * that agrees with the historical counter.
 */
static void
test_slot_rows_lost_completion(void)
{
	struct lkpi_usb_libusb_slot_row rows[LKPI_USB_LIBUSB_SLOTS];
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	uint8_t buf[64];
	unsigned int active = 0;
	int n, i;

	setup();
	lkpi_usb_libusb_stats_reset();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	assert(fake_libusb_active() != NULL);

	/* the fake clock is real monotonic time: one sleep makes age nonzero */
	usleep(2000);

	n = lkpi_usb_libusb_slot_rows(rows,
	    (int)(sizeof(rows) / sizeof(rows[0])));
	assert(n == LKPI_USB_LIBUSB_SLOTS);
	for (i = 0; i < n; i++) {
		if (rows[i].state == 0)
			continue;
		active++;
		assert(rows[i].state == 1);
		assert(rows[i].dir_in == 1);
		assert(rows[i].ep == 0x84);
		assert(rows[i].len == sizeof(buf));
		assert(rows[i].be == &be);
		assert(rows[i].submit_seq == 1ul);
		assert(rows[i].cb_seq == 0ul);
		assert(rows[i].age_us > 0ul);
	}
	assert(active == 1u);

	lkpi_usb_libusb_stats_get(&st);
	assert(st.active_in == 1u);
	assert(st.active_in_scan == 1u);
	assert(st.active_out == 0u);
	assert(st.active_out_scan == 0u);
	assert(st.active_mismatch_in == 0u);
	assert(st.active_mismatch_out == 0u);
	assert(st.slot_state_count[0] == LKPI_USB_LIBUSB_SLOTS - 1u);
	assert(st.slot_state_count[1] == 1u);
	assert(st.slot_state_count[2] == 0u);

	/* kill the armed transfer so fini has nothing to abandon */
	assert(lkpi_usb_libusb_be_ops()->kill_urb(&ctx, &be) == 0);
	teardown();
}

/*
 * The second ledger shape: a slot handed out and given back without a
 * completion (a failed submit). The depth counters must come back to zero, the
 * table must show every slot free again, and the transcript must carry the
 * RELEASE transition that explains why no completion will arrive.
 */
static void
test_slot_rows_release(void)
{
	struct lkpi_usb_libusb_slot_row rows[LKPI_USB_LIBUSB_SLOTS];
	struct lkpi_usb_be_ev evs[LKPI_USB_EV_RING];
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	uint8_t buf[64];
	int n, i;

	setup();
	lkpi_usb_libusb_stats_reset();
	fake_libusb_set_submit_rc(LIBUSB_ERROR_NO_MEM);
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) ==
	    -LKPI_USB_BE_ERR_NOMEM);
	fake_libusb_set_submit_rc(0);

	n = lkpi_usb_libusb_slot_rows(rows,
	    (int)(sizeof(rows) / sizeof(rows[0])));
	assert(n == LKPI_USB_LIBUSB_SLOTS);
	for (i = 0; i < n; i++)
		assert(rows[i].state == 0);

	lkpi_usb_libusb_stats_get(&st);
	assert(st.submits == 1u);
	assert(st.completions == 0u);
	assert(st.active_in == 0u);
	assert(st.active_in_scan == 0u);
	assert(st.active_mismatch_in == 0u);
	assert(st.slot_state_count[0] == LKPI_USB_LIBUSB_SLOTS);
	assert(st.slot_state_count[1] == 0u);

	n = lkpi_usb_libusb_ev_dump(evs,
	    (int)(sizeof(evs) / sizeof(evs[0])));
	assert(n == 1);
	assert(evs[0].kind == LKPI_USB_EV_RELEASE);
	assert(evs[0].dir == 1u);
	assert(evs[0].ep == 0x84);
	assert(evs[0].len == sizeof(buf));
	assert(evs[0].be == &be);
	teardown();
}

/*
 * The duplicate/stale-callback shape and the ring's wrap. The fake delivers the
 * same transfer's callback a second time after the slot was freed; the backend
 * already counts that as a duplicate (dup_callbacks), and the ledger must name
 * it too. Then 30 submit/complete cycles (90 transitions) prove the ring keeps
 * the newest 64 in chronological order.
 */
static void
test_ev_ring_dup(void)
{
	struct lkpi_usb_be_ev evs[LKPI_USB_EV_RING];
	struct lkpi_usb_libusb_stats st;
	struct lkpi_usb_be_urb be;
	struct libusb_transfer *t;
	uint8_t buf[64];
	unsigned int i, dup = 0, j;
	int n;

	setup();
	lkpi_usb_libusb_stats_reset();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	be.transfer_buffer = buf;
	be.transfer_buffer_length = sizeof(buf);
	be.complete = done;
	assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
	t = fake_libusb_active();
	assert(t != NULL);
	fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED, 64);
	assert(completions == 1);

	/* the same libusb transfer object delivered once more: a stale/duplicate
	 * completion after the slot was freed */
	fake_libusb_complete(t, LIBUSB_TRANSFER_CANCELLED, 0);
	assert(completions == 1);
	lkpi_usb_libusb_stats_get(&st);
	assert(st.dup_callbacks == 1u);
	n = lkpi_usb_libusb_ev_dump(evs,
	    (int)(sizeof(evs) / sizeof(evs[0])));
	assert(n >= 4);		/* SUBMIT, CB, FINISH, second CB, DUP */
	for (j = 0; j < (unsigned int)n; j++)
		if (evs[j].kind == LKPI_USB_EV_DUP)
			dup++;
	assert(dup == 1u);

	/* wrap: 30 transfers = 90 transitions, the ring keeps the newest 64 in
	 * oldest-first order. Event 26 (0-based) of the 90 is the FINISH of
	 * transfer 8 (len 9), then transfer 9..29 follow as SUBMIT/CB/FINISH.
	 * A fresh backend instance restarts the per-slot submit/cb sequence
	 * counters; the duplicate above deliberately left them out of phase. */
	teardown();
	setup();
	lkpi_usb_libusb_stats_reset();
	for (i = 0; i < 30u; i++) {
		memset(&be, 0, sizeof(be));
		be.hport = &port;
		be.ep = &ep;
		be.transfer_buffer = buf;
		be.transfer_buffer_length = i + 1u;
		be.complete = done;
		assert(lkpi_usb_libusb_be_ops()->submit_urb(&ctx, &be) == 0);
		t = fake_libusb_active();
		assert(t != NULL);
		fake_libusb_complete(t, LIBUSB_TRANSFER_COMPLETED,
		    (int)(i + 1u));
	}
	n = lkpi_usb_libusb_ev_dump(evs,
	    (int)(sizeof(evs) / sizeof(evs[0])));
	assert(n == LKPI_USB_EV_RING);
	assert(evs[0].kind == LKPI_USB_EV_FINISH);
	assert(evs[0].len == 9u);
	for (i = 1u; i < LKPI_USB_EV_RING; i += 3u) {
		unsigned int len = 10u + (i - 1u) / 3u;

		assert(evs[i].kind == LKPI_USB_EV_SUBMIT);
		assert(evs[i].len == len);
		assert(evs[i + 1u].kind == LKPI_USB_EV_CB);
		assert(evs[i + 1u].len == len);
		assert(evs[i + 2u].kind == LKPI_USB_EV_FINISH);
		assert(evs[i + 2u].len == len);
	}
	/* oldest first: the clock never runs backwards across the copy */
	for (i = 1u; i < LKPI_USB_EV_RING; i++)
		assert(evs[i - 1u].tick <= evs[i].tick);
	teardown();
}

/* A kill with no submitted transfer is an invalid request, not a completion. */
static void
test_kill_unsubmitted(void)
{
	struct lkpi_usb_be_urb be;
	int rc;

	setup();
	memset(&be, 0, sizeof(be));
	be.hport = &port;
	be.ep = &ep;
	rc = lkpi_usb_libusb_be_ops()->kill_urb(&ctx, &be);
	assert(rc == -LKPI_USB_BE_ERR_INVAL);
	teardown();
}

int
main(void)
{
	test_control();
	test_async_bulk();
	test_sync_bulk();
	test_kill();
	test_zlp();
	test_census();
	test_poll();
	test_recover();
	test_recover_backoff();
	test_seam_in_crit();
	test_kill_deferred();
	test_kill_race();
	test_kill_unsubmitted();
	test_rearm_bounce();
	test_slot_rows_lost_completion();
	test_slot_rows_release();
	test_ev_ring_dup();
	printf("libusb-backend: PASS (control/async/sync/kill/zlp/census/poll/recover/backoff/seam/kill-contract/rearm-bounce/urb-ledger)\n");
	return 0;
}
