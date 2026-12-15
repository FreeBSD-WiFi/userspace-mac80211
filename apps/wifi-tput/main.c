/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    main.c
 * @brief   wifi-tput - S5 throughput: the phase runner and its censuses.
 *
 * The case brings the 8822BU up and joins the bench AP exactly as the S5 join
 * case does (wifi_sta.c), then drives six 30 s TCP windows - three downlink,
 * three uplink, interleaved so a drift over the boot cannot masquerade as a
 * direction difference - and reports, per window, what four layers did:
 *
 *   USB backend (submit/complete/bytes/bounce/in-flight/staging age)
 *   netdev egress (frames/bytes handed over, failures)
 *   lwIP (tcp_recv/tcp_xmit/drop, pbuf errors)
 *   mac80211/rtw88 TX (dequeue, status handoff, status processing, queue door)
 *
 * plus the skb pool's supply side. The host harness starts the AP-side iperf2
 * on each `begin` anchor, so no output is dated by a sleep.
 *
 * Anchors:
 *   wifi-tput: boot pool=<hdr>/<data>/<heap>
 *   wifi-tput: join done ...                        (from wifi_sta.c)
 *   wifi-tput: phase <n> begin proto=tcp role=<r> port=<p> window_ms=<w> arm_ms=<a> name=<name>
 *   wifi-tput: phase <n> report bytes=<n> ms=<n> kbit=<n> type=<t>
 *   wifi-tput: phase <n> census usb ... poll=<calls>/<hits> age=<max_us>
 *   wifi-tput: phase <n> census net ...
 *   wifi-tput: phase <n> census pool ...
 *   wifi-tput: phase <n> census eng polls=<n> drained=<n> recover=<tries>/<ok>
 *                  in_flight=<n> qlen=<n> done_pending=<n> idle_queued=<n>
 *                  irq=<n>
 *   wifi-tput: snap ...                             (first stalls of a boot,
 *                                                    <=3 lines: the counters
 *                                                    at the freeze instant)
 *   wifi-tput: phase <n> txhealth ...
 *   wifi-tput: phase <n> stall n=<n> max_ms=<n> total_ms=<n> frontier=<tok>
 *   wifi-tput: phase <n> done ok=<0|1>
 *   wifi-tput: lat <in|out> n=<n> avg_us=<n> max_us=<n> hot=<bucket>:<count>...
 *   wifi-tput: END ok=<0|1> reason=<tok>
 *
 * The counters are observations: this case never changes a lever to make a
 * number look better, and it never claims T1/T2 - the harness applies the T1
 * gate to the phase reports. A stall is reported as a span plus the layer
 * where progress stopped first; the mechanism is the next arm's business.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"
#include "generic_timer.h"
#include "cpu_freq.h"

#if WIFI_BACKEND_CHERRYUSB
#include "lkpi_usb_cherryusb.h"
#else
#include "lkpi_usb_libusb.h"
#endif
#include "linuxkpi_usb.h"
#include "linuxkpi_core.h"
#include <net/cfg80211.h>
#include <net/mac80211.h>
/* temporary diagnostic (AIR arm only): rtw88 firmware TX rate report;
 * defined by the recorded GPL helper patch, never by a delivery tree. */
/* Weak: an AIR=1 build against the pinned tree links with this symbol NULL
 * (prints nothing); the recorded temporary GPL helper patch makes it real. */
extern void lkpi_rtw_txrate(struct ieee80211_sta *sta,
    struct rate_info *out) __attribute__((weak));
#include "skbuff/skbuff_pool.h"
#include "lkpinetif_seam.h"
#include "usb_glue.h"
#include "wifi_sta.h"
#include "tx_health.h"
#include "freeze_probe.h"
#include "freeze_rtos.h"
#include "skb_hold.h"
#include "stab_probe.h"
#include "schedobs.h"

#ifndef WIFI_FREEZE
#define WIFI_FREEZE	0
#endif
#ifndef WIFI_GEOCHK
#define WIFI_GEOCHK	0
#endif
#ifndef WIFI_SEAM
#define WIFI_SEAM	0
#endif
#ifndef WIFI_SKBHOLD
#define WIFI_SKBHOLD	0
#endif
#ifndef WIFI_STALLSNAP
#define WIFI_STALLSNAP	0
#endif
#ifndef WIFI_URBLEDGER
#define WIFI_URBLEDGER	0
#endif
#ifndef WIFI_STOPPROBE
#define WIFI_STOPPROBE	0
#endif
#ifndef WIFI_URBPROBE
#define WIFI_URBPROBE	0
#endif
#ifndef WIFI_STAB
#define WIFI_STAB	0
#endif

/* Diagnostic arm only (ADR-0008 forced-kill control): the libusb backend's
 * late-enabled RX watchdog.  Off in delivery builds; when 1 the case switches
 * the watchdog on after the station is up, so the cancellation exercises the
 * kill+deliver handoff while the data path is live instead of during join. */
#ifndef WIFI_USBRECOVER_LATE
#define WIFI_USBRECOVER_LATE	0
#endif

/* BSP xHCI port: one active TD + one pending URB per bulk/int ring (T2
 * tail-bite).  The counters are the mechanism's evidence; see print_lat(). */
extern void usbh_xhci_pending_stats(uint32_t *hit, uint32_t *miss,
    uint32_t *kill);

/* The CPU-scenario arm (T2 round): 0 keeps the boot OPP (816 MHz), a nonzero
 * value asks the board firmware for that clock and records what it actually
 * delivered.  The T2 gate only compares the DUT with the Linux GT in the same
 * CPU scenario, so the image has to state and measure the requested clock. */
#ifndef WIFI_CPU_HZ
#define WIFI_CPU_HZ	0u
#endif
#ifndef WIFI_CPU_SPIN_MS
#define WIFI_CPU_SPIN_MS	50u
#endif
#ifndef WIFI_CPU_MIN_MHZ_X100
#define WIFI_CPU_MIN_MHZ_X100	150000u	/* 1.5 GHz: only for a nonzero request */
#endif
/* The KPI USB engine's per-endpoint software depth arm (T2 tail-bite): 1 is
 * the old single-be path, 2 is active-TD + pending-URB.  The boot prints it so
 * an image cannot be mistaken for another arm. */
#ifndef WIFI_USBINFLIGHT
#define WIFI_USBINFLIGHT	1
#endif
/* T2 BITE measurement arm: the BSP stamps the xHCI waitup entry and the
 * libusb completion callback with CNTPCT, so the completion-context tail is
 * readable in microseconds.  0 in every delivery build. */
#ifndef WIFI_BITE
#define WIFI_BITE	0
#endif
/* T2 AIR=1 arm: the tx/rx status MCS/A-MPDU census (the rx seam is only
 * wrapped in that build; the tx counters are always collected). */
#ifndef WIFI_AIR
#define WIFI_AIR	0
#endif
/* 2026-12-13 diagnostic arms (off in delivery builds):
 * STAD=1    print the cfg80211 station-view first scene (the -2 probe).
 * 2026-12-13: the BA kick moved into the station bring-up (wifi_sta.c,
 * ADR-0010); this case no longer starts or stops a BA session. */
#ifndef WIFI_STAD
#define WIFI_STAD	0
#endif
#ifndef WIFI_BA
#define WIFI_BA		1
#endif
/* T2 up-gap arm (2026-12-13): a 1 Hz TCP-state snapshot of the uplink
 * window's sender (cwnd/snd_wnd/nrtx/rttest) plus a 1 Hz ping RTT sample on
 * the same air path.  Observation only; 0 keeps a delivery build free of the
 * tcpip core lock and of the probe traffic. */
#ifndef WIFI_TCPOBS
#define WIFI_TCPOBS	0
#endif
/* The periodic observer task (two long counter lines every 2 s).  It is an
 * instrument, not verdict data (the phase-boundary censuses carry those), and
 * it was the crash victim of the 2026-12-13 delivery arm: 2 of 3 boots died in
 * _svfprintf_r from tput-mon (the F10-class reent corruption; the per-task
 * reent and the console lock did not remove it).  Delivery builds run with it
 * off; diagnostic builds keep it for the 10 s progress timeline. */
#ifndef WIFI_MON
#define WIFI_MON	1
#endif

/* freeze_probe.c: the independent witness and the raw-priority sampler. */
void freeze_witness_start(void);
int freeze_probe_start(void);
uint32_t freeze_probe_count(void);
extern volatile uint32_t g_wit_beat;
/* skb_geo_probe.c: bad geometry ops seen by the --wrap probe. */
extern volatile uint32_t g_geo_bad;
/* seam_probe.c (SEAM=1): cumulative observables, one per probe */
extern volatile unsigned long g_seam_qtail_owned;
extern volatile unsigned long g_seam_deq_owned;
extern volatile unsigned long g_seam_unlink_owned;
extern volatile unsigned long g_seam_spin_long;
extern volatile unsigned long g_seam_c2h_bad;
/* seam_probe.c: prints the raw __skb_* first-event snapshots from this task. */
void qledger_flush(void);

/* skb_hold.c: the allocator-holder table, built only for SKBHOLD=1. */
void skb_hold_report(unsigned int phase);
void skb_hold_tick(unsigned int phase, unsigned int at_ms);
unsigned int skb_hold_live(void);
void skb_hold_monitor_line(unsigned long t_ms);

/* The phase table: A/B/A/B interleaved, so a thermal or airtime drift over the
 * boot lands on both directions instead of on one. `arm_ms` is the settle time
 * the uplink phases give the AP side to start its iperf2 server after the
 * begin anchor; the downlink server is already listening.  The runner arms the
 * station's TX BA before phase 1 (via wifi_sta_netif_up), tears it down before
 * every uplink phase, and re-arms it before any later downlink phase. */
struct tput_phase {
	int		 kind;
	const char	*name;
	unsigned	 port;
	unsigned	 window_ms;
	unsigned	 arm_ms;
};

enum {
	TPUT_DOWN = 0,
	TPUT_UP,
};

#ifndef WIFI_TPUT_SOAK
#define WIFI_TPUT_SOAK	0
#endif
#ifndef WIFI_TPUT_LADDER
#define WIFI_TPUT_LADDER	0
#endif
/* The idle arm (build input PINGSOAK=<count> PING_GAP_MS=<ms>): count pings to
 * the AP with no TCP load at all.  600/200 is the "empty link, 120 s" state
 * that separates an unstable link from a load-only failure; 1800/1000 is the
 * T3.1 30 min shape.  One code path, two parameter sets. */
#ifndef WIFI_PINGSOAK
#define WIFI_PINGSOAK	0
#endif
#ifndef WIFI_PING_GAP_MS
#define WIFI_PING_GAP_MS	200
#endif
#ifdef CONFIG_LKPI_SKBQ_DIAG
#define TPUT_SKBQ_ARM	1
#else
#define TPUT_SKBQ_ARM	0
#endif

#if WIFI_PINGSOAK > 0
/* The idle arm has no TCP phase table: ping_soak_run() is the case. */
#elif WIFI_TPUT_LADDER
/* The rate ladder arm: one downlink window per peer rate, all 90 s, each with
 * its own listener port. The board always plays the same role (server), so the
 * only variable across the four windows is the rate the harness's iperf client
 * offers - which is what "is there a rate where the data plane stays up"
 * needs. The phase name carries the rate (dn2m/dn5m/dn10m/dn20m); window_ms
 * still comes from the begin anchor like every other phase. */
static const struct tput_phase g_phases[] = {
	{ TPUT_DOWN, "dn2m",  WIFI_STA_TCP_PORT + 0u, 90000u, 0u },
	{ TPUT_DOWN, "dn5m",  WIFI_STA_TCP_PORT + 1u, 90000u, 0u },
	{ TPUT_DOWN, "dn10m", WIFI_STA_TCP_PORT + 2u, 90000u, 0u },
	{ TPUT_DOWN, "dn20m", WIFI_STA_TCP_PORT + 3u, 90000u, 0u },
};
#elif WIFI_TPUT_SOAK
/* The soak arm: one continuous window per direction. This is the acceptance
 * shape ("the data plane runs for six minutes"), not a rate measurement: the
 * stall detector still samples at 1 Hz inside the window, so a freeze shows up
 * as a stalled span instead of being averaged away. The BSP's lwiperf client
 * leg is built with LWIPERF_CLIENT_SEC >= window/1000 for this arm (see
 * tools/build-image.sh), or the uplink client would stop early. */
static const struct tput_phase g_phases[] = {
	{ TPUT_DOWN, "tcpdn", WIFI_STA_TCP_PORT + 0u, 360000u, 0u },
#if !defined(CONFIG_CASE_TPUT_DOWN_ONLY)
	{ TPUT_UP,   "tcpup", WIFI_STA_TCP_PORT,      360000u, 5000u },
#endif
};
#else
static const struct tput_phase g_phases[] = {
	/* Each downlink window owns a port: a lwiperf report is stamped by the
	 * listener that produced it, so a late report from a stalled window
	 * cannot be read as the next window's. The uplink windows all connect to
	 * the AP's one server port; their report slot is per client session. */
	{ TPUT_DOWN, "tcpdn",  WIFI_STA_TCP_PORT + 0u, 30000u, 0u },
	{ TPUT_UP,   "tcpup",  WIFI_STA_TCP_PORT,      30000u, 5000u },
	{ TPUT_DOWN, "tcpdn2", WIFI_STA_TCP_PORT + 1u, 30000u, 0u },
	{ TPUT_UP,   "tcpup2", WIFI_STA_TCP_PORT,      30000u, 5000u },
	{ TPUT_DOWN, "tcpdn3", WIFI_STA_TCP_PORT + 2u, 30000u, 0u },
	{ TPUT_UP,   "tcpup3", WIFI_STA_TCP_PORT,      30000u, 5000u },
};
#endif

#define TPUT_ARM_MAX_MS		10000u	/* the window extends past its nominal
					 * length to let a stalled session's
					 * report still arrive */
/*
 * Downlink reports arrive from lwIP's server close.  On this bench the peer's
 * iperf client sends its 30 s and then keeps the socket open until the board's
 * listener completes; the report can land around 60 s.  A 10 s grace made a
 * window whose data plane carried 20 MB read as bytes=0, and the still-running
 * peer then overlapped the next phase.  Wait for the receiver's report before
 * declaring the window done; this is test-case timing, not the data path.
 */
#define TPUT_DOWN_REPORT_GRACE_MS	45000u
/* A re-armed TX BA session needs a moment to become operational; let it settle
 * outside the measured window, before the listener and the begin anchor.  It is
 * an observation guard, not a throughput parameter. */
#define TPUT_BA_REARM_SETTLE_MS		2000u

/* --- timer-daemon heartbeat ---------------------------------------------- */

/* One 1 s one-shot timer that re-arms itself from its own callback. The KPI
 * runs mac80211's timer callbacks inside the FreeRTOS timer task, so this
 * heartbeat dies with that task (a blocking callback, or a daemon that never
 * gets CPU) while the timer census keeps showing refused arms. The pair
 * "hb flat + mod_fail climbing" is therefore "nothing is consuming the timer
 * command queue", not "the queue is momentarily deep". */
static struct timer_list g_hb;
volatile unsigned long g_hb_fires;
volatile uint32_t g_mon_beat;

static void
hb_fn(struct timer_list *t)
{
	g_hb_fires++;
	mod_timer(t, lkpi_jiffies() + 1000u);
}

static void
hb_start(void)
{
	timer_setup(&g_hb, hb_fn, 0);
	mod_timer(&g_hb, lkpi_jiffies() + 1000u);
}

/* --- clock ---------------------------------------------------------------- */

static void
delay_ms(unsigned ms)
{
	(void)osDelay(ms == 0u ? 1u : ms);
}

#if WIFI_PINGSOAK > 0
/* The idle arm: no TCP, only a bounded ping stream to the AP.
 *
 * This is the control that tells an unstable link apart from a load-only
 * failure (board-test-ops S0: "empty link, 600 packets x 120 s, 2/2" before
 * any load).  It prints progress so a silent freeze is visible in the serial
 * capture, and it reports every lost sequence number it can (the first eight)
 * so the first-site is a ping sequence, not "some loss". */
static int
ping_soak_run(void)
{
	struct lkpinetif_ping_report rep;
	unsigned timeout = WIFI_PING_GAP_MS > 0u ?
	    (unsigned)WIFI_PING_GAP_MS : 1000u;
	int rc;

	usb_console_line("wifi-tput: ping soak begin count=%d gap_ms=%d",
	    WIFI_PINGSOAK, WIFI_PING_GAP_MS);
	memset(&rep, 0, sizeof(rep));
	/* One call, not one call per ping: the shared entry pays a 500 ms ARP
	 * warm-up per invocation, which turned a 600-ping soak into 600 warm-ups
	 * (the first F9 idle boot spent 430 s on 200 pings and ran into the boot
	 * timeout).  The gap variant keeps the send-to-send period fixed, so
	 * count/gap are the only two inputs of the shape.  The reply timeout is
	 * the gap itself: a healthy reply is a few ms, and a lost one must not
	 * stretch the 120 s shape. */
	rc = lkpinetif_net_ping_gap(WIFI_STA_GW, (unsigned)WIFI_PINGSOAK,
	    56u, timeout, (unsigned)WIFI_PING_GAP_MS, &rep);
	usb_console_line("wifi-tput: ping soak result tx=%u rx=%u loss=%u "
	    "rtt_min_ms=%u rtt_avg_ms=%u rtt_max_ms=%u rc=%d",
	    rep.tx, rep.rx, rep.tx - rep.rx, rep.rtt_min_ms, rep.rtt_avg_ms,
	    rep.rtt_max_ms, rc);
	return rc == 0 ? 0 : -1;
}
#endif /* WIFI_PINGSOAK */

/* --- one census sample ---------------------------------------------------- */

struct tput_sample {
	unsigned long	usb_sub, usb_done, usb_err, usb_to;
	unsigned long	usb_in, usb_out;
	unsigned long	usb_active_in, usb_active_out;
	/* the URB ledger's read-time table scan (libusb only): the active_*
	 * counters above stay as history, these are what the slot table holds
	 * at the same instant; the mismatch is the F9 contradiction's home */
	unsigned long	active_in_scan, active_out_scan;
	unsigned long	active_mismatch_in, active_mismatch_out;
	unsigned long	bounce, bounce_bytes, aligned;
	unsigned long	lat_in_n, lat_in_us, lat_out_n, lat_out_us;
	/* the D2/D3 measurements: completion->next-submit per direction and the
	 * staging allocation's own wall time */
	unsigned long	rearm_in_n, rearm_in_us, rearm_in_max_us;
	unsigned long	rearm_out_n, rearm_out_us, rearm_out_max_us;
	unsigned long	bounce_us_total, bounce_us_n;
	unsigned long	seam_rx, seam_tx, seam_rxb, seam_txb, seam_fail;
	unsigned long	tcp_recv, tcp_xmit, tcp_drop, pbuf_err;
	unsigned long	tx_irq, tx_skb, tx_mgmt, tx_data;
	/* air census deltas (see tx_health.h) */
	unsigned long	air_tx_n, air_tx_ampdu, air_tx_legacy;
	unsigned long	air_rx_n, air_rx_ampdu, air_rx_legacy;
	unsigned long	air_rx_sgi;
	unsigned long	air_deq_ampdu;
	unsigned long	air_tx_mcs[32];
	unsigned long	air_rx_mcs[32];
	unsigned long	deq_calls, deq_frames, stop, wake;
	unsigned long	purges;
	unsigned long	pool_skb, pool_data, pool_high_skb, pool_high_data;
	unsigned long	fail_hdr, fail_small, fail_large;
	unsigned long	heap_live, heap_cap;
	/* the lost-completion seam: what the engine's poll did, and what the
	 * backend caught through it (hits = completions the controller had
	 * produced that no interrupt carried; age = the elapsed submit-to-poll
	 * time of the eldest one) */
	unsigned long	poll_calls, poll_hits, poll_age_us;
	unsigned long	rec_tries, rec_ok, rec_giveup, rec_streak_max;
	unsigned long	usb_recovered;
	/* the seam-entry census: calls entered with interrupts already masked
	 * and the worst wall time of each seam operation (WIFI_SEAM) */
	unsigned long	seam_in_crit, seam_kill_crit, seam_ctrl_crit;
	unsigned long	seam_submit_max, seam_kill_max, seam_ctrl_max;
	unsigned long	seam_bounce_max;
	unsigned long	seam_dup;
	unsigned long	timer_mods, timer_fail, timer_fires, timer_new_fail;
	unsigned long	timer_hb;
	unsigned long	pool_alloc, pool_free;
	unsigned long	timer_fn[4], timer_fn_n[4];
	unsigned long	eng_polls, eng_drained, eng_in_flight, eng_qlen;
	unsigned long	eng_done_pending, eng_idle_queued;
	unsigned long	irq;
	/* The direct CherryUSB backend's own census (cumulative; the phase line
	 * prints deltas except for the compiled geometry, which is absolute).
	 * Kept alongside the neutral usb_* fields so the libusb arm's line shape
	 * and the direct arm's stage/slot detail can coexist. */
	unsigned long	chu_sub, chu_done, chu_refused, chu_kill_trans;
	unsigned long	chu_stage_ovf, chu_stage_x, chu_slots_x, chu_drop;
	unsigned long	chu_staged, chu_pass, chu_zlp;
	unsigned long	chu_rx_c, chu_rx_err, chu_tx_c, chu_tx_err;
	unsigned long	chu_rx_b, chu_tx_b;
	unsigned long	chu_active_in, chu_active_out;
	unsigned long	chu_stage_size, chu_stage_slots;
};

static void
sample_take(struct tput_sample *s)
{
#if WIFI_BACKEND_CHERRYUSB
	struct lkpi_usb_chusb_stats chu;
#else
	struct lkpi_usb_libusb_stats usb;
#endif
	unsigned int i;
	struct lkpinetif_diag diag;
	struct lkpinetif_stack_diag sd;
	struct lkpi_skb_pool_stats pool;
	struct wifi_tx_census tx;
	struct lkpi_usb_engine_stats eng;
	struct lkpi_timer_stats tim;

	memset(s, 0, sizeof(*s));
#if WIFI_BACKEND_CHERRYUSB
	lkpi_usb_cherryusb_stats(&chu);
	/* The neutral fields the progress/stall classifier reads are mapped from
	 * the direct adapter's cumulative counters: completions as done, bulk
	 * bytes as in/out, the adapter's in-flight bulk counts as active. */
	s->usb_sub = chu.submits;
	s->usb_done = chu.completed;
	s->usb_err = chu.rx_errors + chu.tx_errors + chu.refused +
	    chu.complete_dropped;
	s->usb_to = 0;
	s->usb_in = (unsigned long)chu.rx_bytes;
	s->usb_out = (unsigned long)chu.tx_bytes;
	s->usb_active_in = chu.active_in;
	s->usb_active_out = chu.active_out;
	/* the stage pool is the direct backend's bounce mechanism; keep the
	 * libusb line's labels meaningful where they map */
	s->bounce = chu.stage_staged;
	s->bounce_bytes = 0;
	s->aligned = chu.stage_passthrough;
	s->lat_in_n = 0;
	s->lat_in_us = 0;
	s->lat_out_n = 0;
	s->lat_out_us = 0;

	s->chu_sub = chu.submits;
	s->chu_done = chu.completed;
	s->chu_refused = chu.refused;
	s->chu_kill_trans = chu.kill_translated;
	s->chu_stage_ovf = chu.stage_overflow;
	s->chu_stage_x = chu.stage_exhausted;
	s->chu_slots_x = chu.slots_exhausted;
	s->chu_drop = chu.complete_dropped;
	s->chu_staged = chu.stage_staged;
	s->chu_pass = chu.stage_passthrough;
	s->chu_zlp = chu.zlp_added;
	s->chu_rx_c = chu.rx_completes;
	s->chu_rx_err = chu.rx_errors;
	s->chu_tx_c = chu.tx_completes;
	s->chu_tx_err = chu.tx_errors;
	s->chu_rx_b = (unsigned long)chu.rx_bytes;
	s->chu_tx_b = (unsigned long)chu.tx_bytes;
	s->chu_active_in = chu.active_in;
	s->chu_active_out = chu.active_out;
	s->chu_stage_size = chu.stage_size;
	s->chu_stage_slots = chu.stage_slots;
#else
	lkpi_usb_libusb_stats_get(&usb);
	s->usb_sub = usb.submits;
	s->usb_done = usb.completions;
	s->usb_err = usb.errors;
	s->usb_to = usb.timeouts;
	s->usb_in = (unsigned long)usb.bytes_in;
	s->usb_out = (unsigned long)usb.bytes_out;
	s->usb_active_in = usb.active_in;
	s->usb_active_out = usb.active_out;
	s->bounce = usb.bounce_allocs;
	s->bounce_bytes = (unsigned long)usb.bounce_bytes;
	s->aligned = usb.aligned_runs;
	s->lat_in_n = usb.lat_in.n;
	s->lat_in_us = (unsigned long)usb.lat_in.total_us;
	s->lat_out_n = usb.lat_out.n;
	s->lat_out_us = (unsigned long)usb.lat_out.total_us;
	s->rearm_in_n = usb.rearm_in_n;
	s->rearm_in_us = (unsigned long)usb.rearm_in_us;
	s->rearm_in_max_us = usb.rearm_in_max_us;
	s->rearm_out_n = usb.rearm_out_n;
	s->rearm_out_us = (unsigned long)usb.rearm_out_us;
	s->rearm_out_max_us = usb.rearm_out_max_us;
	s->bounce_us_total = usb.bounce_us_total;
	s->bounce_us_n = usb.bounce_us_n;
	s->active_in_scan = usb.active_in_scan;
	s->active_out_scan = usb.active_out_scan;
	s->active_mismatch_in = usb.active_mismatch_in;
	s->active_mismatch_out = usb.active_mismatch_out;
#endif
	lkpinetif_get_diag(&diag);
	lkpinetif_get_stack_diag(&sd);
	lkpi_skb_pool_stats(&pool);
	wifi_tx_census_get(&tx);
	lkpi_usb_engine_stats_get(&eng);

	s->seam_rx = diag.rx_frames;
	s->seam_tx = diag.tx_frames;
	s->seam_rxb = diag.rx_bytes;
	s->seam_txb = diag.tx_bytes;
	s->seam_fail = diag.rx_no_netif + diag.rx_alloc_fail +
	    diag.rx_post_fail + diag.rx_input_fail + diag.tx_fail;

	/* lwIP's counters are STAT_COUNTER: 16 bits with LWIP_STATS_LARGE=0,
	 * which used to wrap inside a 30 s window and printed a later phase's
	 * delta as a negative number.  The board's lwipopts now builds them 32
	 * bits wide; masking here keeps a future width change from leaking a
	 * 64-bit sign into the delta math. */
	s->tcp_recv = (uint32_t)sd.tcp_recv;
	s->tcp_xmit = (uint32_t)sd.tcp_xmit;
	s->tcp_drop = (uint32_t)sd.tcp_drop;
	s->pbuf_err = sd.pbuf_err;

	s->tx_irq = tx.tx_irq;
	s->tx_skb = tx.tx_skb;
	s->tx_mgmt = tx.status_mgmt;
	s->tx_data = tx.status_data;
	s->deq_calls = tx.deq_calls;
	s->deq_frames = tx.deq_frames;
	s->air_tx_n = tx.air_tx_n;
	s->air_tx_ampdu = tx.air_tx_ampdu;
	s->air_tx_legacy = tx.air_tx_legacy;
	s->air_rx_n = tx.air_rx_n;
	s->air_rx_ampdu = tx.air_rx_ampdu;
	s->air_rx_legacy = tx.air_rx_legacy;
	s->air_rx_sgi = tx.air_rx_sgi;
	s->air_deq_ampdu = tx.deq_ampdu;
	for (i = 0; i < 32u; i++) {
		s->air_tx_mcs[i] = tx.air_tx_mcs[i];
		s->air_rx_mcs[i] = tx.air_rx_mcs[i];
	}
	s->stop = tx.stop_queue;
	s->wake = tx.wake_queue;
	s->purges = wifi_sta_tx_report_purges();

	s->pool_skb = pool.skb_used;
	s->pool_high_skb = pool.skb_high;
	s->pool_data = pool.data_used;
	s->pool_high_data = pool.data_high;
	s->fail_hdr = pool.fail_hdr;
	s->fail_small = pool.fail_small;
	s->fail_large = pool.fail_large;
	s->pool_alloc = pool.n_alloc;
	s->pool_free = pool.n_free;
	s->heap_live = pool.heap_hdr_live;
	s->heap_cap = pool.heap_hdr_cap;

#if !WIFI_BACKEND_CHERRYUSB
	s->poll_calls = usb.poll_calls;
	s->poll_hits = usb.poll_hits;
	s->poll_age_us = usb.poll_hit_max_age_us;
	s->rec_tries = usb.recover_tries;
	s->rec_ok = usb.recover_ok;
	s->rec_giveup = usb.recover_giveup;
	s->rec_streak_max = usb.recover_streak_max;
	s->usb_recovered = usb.recovered;
	s->seam_in_crit = usb.submits_in_crit;
	s->seam_kill_crit = usb.kills_in_crit;
	s->seam_ctrl_crit = usb.ctrls_in_crit;
	s->seam_submit_max = usb.submit_us_max;
	s->seam_kill_max = usb.kill_us_max;
	s->seam_ctrl_max = usb.ctrl_us_max;
	s->seam_bounce_max = usb.bounce_us_max;
	s->seam_dup = usb.dup_callbacks;
#endif

	lkpi_timer_stats_get(&tim);
	s->timer_mods = tim.mods;
	s->timer_fail = tim.mod_fail;
	s->timer_fires = tim.fires;
	s->timer_new_fail = tim.new_fail;
	s->timer_hb = g_hb_fires;
	for (i = 0u; i < 4u; i++) {
		s->timer_fn[i] = (unsigned long)tim.fail_fn[i];
		s->timer_fn_n[i] = tim.fail_fn_n[i];
	}
	s->eng_polls = eng.polls;
	s->eng_drained = eng.poll_drained;
	s->eng_in_flight = eng.in_flight;
	s->eng_qlen = eng.qlen;
	s->eng_done_pending = eng.done_pending;
	s->eng_idle_queued = eng.idle_queued;
	s->irq = usb_board_irq_count(WIFI_STA_BUS);
}

/* Progress is the receiver's own byte counter, not any USB completion.
 *
 * The 2026-12-11 soak2 freeze demonstrated why: while TCP was dead for 150 s
 * the aggregate USB completion counter kept climbing (~10/s - the interrupt
 * endpoint's C2H stream and other endpoints were still completing) and the old
 * test counted that as progress, so the boot reported stall n=0 and the freeze
 * had to be found in the peer's 5 s CSV.  A downlink window's progress is
 * "TCP received bytes advanced"; the uplink's is "mac80211 handed a frame on
 * (deq/seam_tx) or TCP sent bytes advanced".  USB counters stay as frontier
 * evidence inside stall_classify(), never as progress.
 *
 * lwIP's STAT_COUNTER was 16 bits (LWIP_STATS_LARGE=0) and wrapped every 65536
 * events, which is why a later phase printed 2^64-17971 as its delta; the
 * board's lwipopts now builds the stats counters 32 bits wide, and the deltas
 * are still taken modulo 32 bits so a wrap cannot look like a decrease.
 */
static unsigned long
u32_delta(unsigned long a, unsigned long b)
{
	return (unsigned long)(uint32_t)(b - a);
}

static int
sample_progress(int kind, const struct tput_sample *a,
    const struct tput_sample *b)
{
	if (kind == TPUT_DOWN)
		return u32_delta(a->tcp_recv, b->tcp_recv) != 0u;
	return a->deq_frames != b->deq_frames || a->seam_tx != b->seam_tx ||
	    u32_delta(a->tcp_xmit, b->tcp_xmit) != 0u;
}

/* --- stall bookkeeping ---------------------------------------------------- */

struct tput_stall {
	int		started;
	int		in_stall;
	unsigned long	stalled_ms;
	unsigned long	n;
	unsigned long	max_ms;
	unsigned long	total_ms;
	unsigned long	active_max_in;
	unsigned long	active_max_out;
	const char	*frontier;
};

static const char *
stall_classify(int kind, const struct tput_sample *a,
    const struct tput_sample *b)
{
	if (kind == TPUT_DOWN) {
		if (b->usb_in == a->usb_in)
			return b->usb_active_in == 0u ? "no_urb_armed" :
			    "usb_no_data";
		if (b->seam_rx == a->seam_rx)
			return "seam_stuck";
		if (b->tcp_recv == a->tcp_recv)
			return "lwip_stuck";
		return "ok";
	}
	/* uplink: the board is the sender */
	if (b->deq_frames == a->deq_frames)
		return "tx_stuck";
	if (b->usb_out == a->usb_out)
		return b->usb_active_out == 0u ? "no_urb_armed" :
		    "usb_no_data";
	if (b->tx_skb == a->tx_skb)
		return "seam_stuck";
	return "ok";
}

static void print_skbq(unsigned phase, const char *when);

/* The freeze instant's counters, once.  A periodic print would perturb the
 * path it observes and is not needed: the stall detector already fired, and
 * three samples per boot are enough to see which counter was parked when the
 * data plane stopped.  The poll counters are cumulative here on purpose -
 * "the seam has caught N completions so far" is the datum, not a window rate. */
static unsigned tput_snap_n;

static void
snap_print(unsigned phase, const struct tput_stall *st,
    const struct tput_sample *s, unsigned at_ms)
{
	if (tput_snap_n >= 3u)
		return;
	tput_snap_n++;
	usb_console_line("wifi-tput: snap n=%u phase=%u at_ms=%u frontier=%s "
	    "usb_active_in=%lu usb_active_out=%lu usb_in=%lu usb_out=%lu "
	    "poll=%lu/%lu age=%lu recover=%lu/%lu polls=%lu drained=%lu "
	    "in_flight=%lu qlen=%lu done_pending=%lu idle_queued=%lu irq=%lu "
	    "deq=%lu purged=%lu",
	    tput_snap_n, phase, at_ms, st->frontier, s->usb_active_in,
	    s->usb_active_out, s->usb_in, s->usb_out, s->poll_calls,
	    s->poll_hits, s->poll_age_us, s->rec_tries, s->rec_ok,
	    s->eng_polls, s->eng_drained,
	    s->eng_in_flight, s->eng_qlen, s->eng_done_pending,
	    s->eng_idle_queued, s->irq, s->deq_frames, s->purges);
	print_skbq(phase, "snap");
}

static void
stall_note(unsigned phase, struct tput_stall *st, int kind,
    const struct tput_sample *a, const struct tput_sample *b, unsigned at_ms)
{
	if (b->usb_active_in > st->active_max_in)
		st->active_max_in = b->usb_active_in;
	if (b->usb_active_out > st->active_max_out)
		st->active_max_out = b->usb_active_out;
	if (!st->started) {
		if (sample_progress(kind, a, b))
			st->started = 1;
		return;
	}
	if (sample_progress(kind, a, b)) {
		if (st->in_stall) {
#if WIFI_SCHEDOBS
			schedobs_stop();
#endif
			usb_console_line("wifi-tput: phase %u stall end "
			    "at_ms=%u dur_ms=%lu", phase, at_ms,
			    st->stalled_ms);
			if (st->stalled_ms > st->max_ms)
				st->max_ms = st->stalled_ms;
			st->in_stall = 0;
		}
		st->stalled_ms = 0u;
		return;
	}

	st->stalled_ms += 1000u;
	if (!st->in_stall && st->stalled_ms >= 2000u) {
		st->in_stall = 1;
		st->n++;
		st->total_ms += st->stalled_ms;
#if WIFI_SCHEDOBS
		schedobs_start();
#endif
		st->frontier = stall_classify(kind, a, b);
		usb_console_line("wifi-tput: phase %u stall begin at_ms=%u "
		    "frontier=%s usb_active_in=%lu usb_active_out=%lu "
		    "usb_in=%lu usb_out=%lu seam_rx=%lu tcp_recv=%lu "
		    "deq=%lu", phase, at_ms, st->frontier,
		    b->usb_active_in, b->usb_active_out, b->usb_in,
		    b->usb_out, b->seam_rx, b->tcp_recv, b->deq_frames);
		snap_print(phase, st, b, at_ms);
	} else if (st->in_stall) {
		st->total_ms += 1000u;
	}
}

static void
stall_close(unsigned phase, struct tput_stall *st, unsigned at_ms)
{
	if (!st->in_stall)
		return;
#if WIFI_SCHEDOBS
	schedobs_stop();
#endif
	usb_console_line("wifi-tput: phase %u stall end at_ms=%u dur_ms=%lu",
	    phase, at_ms, st->stalled_ms);
	if (st->stalled_ms > st->max_ms)
		st->max_ms = st->stalled_ms;
	st->in_stall = 0;
	st->stalled_ms = 0u;
}

/* --- census prints -------------------------------------------------------- */

/* Where the pool's live objects are parked. The pool total says how many are
 * held, never who holds them: the queue-owner census names the owning
 * sk_buff_head, its length, and (with the SKBQ arm) the caller that enqueued
 * into it, which is what turns "the pool is full" into "this path never gave
 * the frame back". Printed at the phase boundary - before the window, after
 * the uplink arm delay, and at the end - because the downlink-to-uplink
 * transition is where the saturation was observed. */
static void
print_skbq(unsigned phase, const char *when)
{
	struct lkpi_skbq_census cen[LKPI_SKBQ_CENSUS_MAX];
	struct lkpi_skbq_owner own[LKPI_SKBQ_OWNER_MAX];
	unsigned int n, m, i;

	memset(cen, 0, sizeof(cen));
	n = lkpi_skb_queue_census(cen, LKPI_SKBQ_CENSUS_MAX);
	usb_console_line("wifi-tput: phase %u skbq %s rows=%u", phase, when,
	    n);
	for (i = 0u; i < n; i++)
		usb_console_line("wifi-tput: phase %u skbq row q=%08lx "
		    "items=%lu bytes=%lu", phase,
		    (unsigned long)(uintptr_t)cen[i].q,
		    (unsigned long)cen[i].items,
		    (unsigned long)cen[i].bytes);
	memset(own, 0, sizeof(own));
	m = lkpi_skbq_owner_dump(own, LKPI_SKBQ_OWNER_MAX);
	for (i = 0u; i < m; i++) {
		const struct lkpi_skbq_owner *o = &own[i];

		usb_console_line("wifi-tput: phase %u skbq own q=%08lx "
		    "enq=%08lx deq=%08lx qlen=%lu owned=%lu len=%lu "
		    "head=%02x%02x%02x%02x%02x%02x%02x%02x", phase,
		    (unsigned long)(uintptr_t)o->q,
		    (unsigned long)(uintptr_t)o->enq_ra,
		    (unsigned long)(uintptr_t)o->deq_ra, o->qlen, o->owned,
		    o->first_len, o->first_head[0], o->first_head[1],
		    o->first_head[2], o->first_head[3], o->first_head[4],
		    o->first_head[5], o->first_head[6], o->first_head[7]);
	}
}

/* The DUT's own air view at the phase boundary: cfg80211's station view
 * reaches the rtw88's sta_statistics, which fills txrate from the driver's
 * rate-adaptation report (the rate the up data actually leaves at), and the
 * mac80211's rxrate from the last rx status (the AP->DUT data rate).  This is
 * the observation the tx status cannot provide: rtw88's tx status path calls
 * ieee80211_tx_info_clear_status(), so the HT MCS/AMPDU flags read through
 * the status are always zero (measured 2026-12-12). */
static const char *
sta_rate_mode(u16 flags)
{
	if ((flags & RATE_INFO_FLAGS_HE_MCS) != 0u)
		return "he";
	if ((flags & RATE_INFO_FLAGS_VHT_MCS) != 0u)
		return "vht";
	if ((flags & RATE_INFO_FLAGS_MCS) != 0u)
		return "ht";
	return "legacy";
}

static void
print_station_rates(unsigned phase)
{
	struct station_info sinfo;
	struct net_device *dev = wifi_sta_netdev();
	const uint8_t *bssid = wifi_sta_bssid();
	int rc;

	if (dev == NULL || bssid == NULL)
		return;
	memset(&sinfo, 0, sizeof(sinfo));
	rc = cfg80211_get_station(dev, bssid, &sinfo);
#if WIFI_STAD
	{
		/* First-scene of the -2 (ENOENT): is the wireless_dev/sdata or the
		 * station entry missing?  wdev_to_ieee80211_vif + ieee80211_find_sta
		 * separate the two: vif!=NULL but sta==NULL => the AP's sta_info is
		 * not in mac80211; vif==NULL => g_dev is not a mac80211 netdev. */
		struct ieee80211_vif *vif = NULL;
		struct ieee80211_sta *sta = NULL;

		if (dev->ieee80211_ptr != NULL)
			vif = wdev_to_ieee80211_vif(dev->ieee80211_ptr);
		if (vif != NULL)
			sta = ieee80211_find_sta(vif, bssid);
		usb_console_line("wifi-tput: phase %u census stad diag dev=%p "
		    "wdev=%p vif=%p sta=%p rc=%d sdata=%p vif_wdev=%p "
		    "sta_addr=%02x:%02x:%02x:%02x:%02x:%02x "
		    "bssid=%02x:%02x:%02x:%02x:%02x:%02x",
		    phase, (void *)dev, (void *)dev->ieee80211_ptr,
		    (void *)vif, (void *)sta, rc,
		    (vif != NULL) ? netdev_priv(dev) : NULL,
		    (vif != NULL) ? (void *)ieee80211_vif_to_wdev(vif) : NULL,
		    (sta != NULL) ? sta->addr[0] : 0, (sta != NULL) ? sta->addr[1] : 0,
		    (sta != NULL) ? sta->addr[2] : 0, (sta != NULL) ? sta->addr[3] : 0,
		    (sta != NULL) ? sta->addr[4] : 0, (sta != NULL) ? sta->addr[5] : 0,
		    bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
	}
#endif /* WIFI_STAD */
#if WIFI_AIR
	/* 2026-12-13: the cfg80211_get_station path returns -2 on this port, and
	 * 7.3's struct ieee80211_hw no longer exposes the driver ops, so the AIR
	 * arm reads rtw88's firmware rate-adaptation report through the temporary
	 * GPL helper `lkpi_rtw_txrate(sta, &rate_info)` (patch recorded under
	 * runs/rtw88/2026-12-13-t2-air/gpl-tmp/, not committed).  That report is
	 * the uplink TX rate the cleared tx status cannot give.  AIR=0 delivery
	 * builds neither call nor link it. */
	if (dev->ieee80211_ptr != NULL) {
		struct ieee80211_vif *vif =
		    wdev_to_ieee80211_vif(dev->ieee80211_ptr);
		struct ieee80211_sta *rtwsta = vif != NULL ?
		    ieee80211_find_sta(vif, bssid) : NULL;

		if (rtwsta != NULL && lkpi_rtw_txrate != NULL) {
			struct rate_info rinfo;

			memset(&rinfo, 0, sizeof(rinfo));
			lkpi_rtw_txrate(rtwsta, &rinfo);
			usb_console_line("wifi-tput: phase %u census rtw "
			    "tx=%s mcs=%u nss=%u bw=%u sgi=%u",
			    phase, sta_rate_mode(rinfo.flags), rinfo.mcs,
			    rinfo.nss, rinfo.bw,
			    (unsigned)((rinfo.flags &
				RATE_INFO_FLAGS_SHORT_GI) != 0u));
		}
	}
#endif /* WIFI_AIR */
	if (rc != 0) {
		usb_console_line("wifi-tput: phase %u census sta rc=%d",
		    phase, rc);
		return;
	}
	usb_console_line("wifi-tput: phase %u census sta tx=%s mcs=%u nss=%u "
	    "bw=%u rx=%s mcs=%u nss=%u bw=%u tx_filled=%u rx_filled=%u",
	    phase, sta_rate_mode(sinfo.txrate.flags), sinfo.txrate.mcs,
	    sinfo.txrate.nss, sinfo.txrate.bw,
	    sta_rate_mode(sinfo.rxrate.flags), sinfo.rxrate.mcs,
	    sinfo.rxrate.nss, sinfo.rxrate.bw,
	    (unsigned)((sinfo.filled & BIT_ULL(NL80211_STA_INFO_TX_BITRATE))
		!= 0u),
	    (unsigned)((sinfo.filled & BIT_ULL(NL80211_STA_INFO_RX_BITRATE))
		!= 0u));
}

#if WIFI_TCPOBS
/*
 * T2 up-gap arm (2026-12-13): the sender's own view at a phase boundary.  The
 * uplink window is TCP-sender-limited (deq_frames == tcp_xmit while the USB
 * OUT pipeline is only ~20% busy), so the wall has to be read out of the
 * sender: a small cwnd with nrtx growing is loss, a small cwnd with nrtx flat
 * is an ACK-clock/RTT limit, and a large cwnd/snd_wnd with a slow dequeue
 * would move the question into the netif/mac80211 TXQ.  Read-only snapshot.
 */
static void
tcp_state_print(unsigned phase)
{
	struct lkpinetif_tcp_state st[2];
	int n, i;

	n = lkpinetif_get_tcp_state(st, 2u);
	if (n <= 0) {
		usb_console_line("wifi-tput: phase %u census tcp valid=0 rc=%d",
		    phase, n);
		return;
	}
	for (i = 0; i < n; i++) {
		usb_console_line("wifi-tput: phase %u census tcp i=%d "
		    "valid=%d state=%d lport=%u rport=%u cwnd=%lu snd_wnd=%lu "
		    "snd_buf=%lu sndq=%lu mss=%lu rttest=%lu nrtx=%lu "
		    "rterr=%lu rcv_wnd=%lu", phase, i, st[i].valid,
		    st[i].state, st[i].local_port, st[i].remote_port,
		    st[i].cwnd, st[i].snd_wnd, st[i].snd_buf,
		    st[i].snd_queuelen, st[i].mss, st[i].rttest, st[i].nrtx,
		    st[i].rterr, st[i].rcv_wnd);
	}
}

/* The loaded RTT, measured on the same air path with 1 ICMP echo per second
 * (56 B: 0.02% of the uplink and one small frame per direction).  Thirty
 * seconds per window, printed and reset; a ping timeout is counted, not
 * dropped, so a starved ACK path shows up as loss here too. */
#define RTT_WIN_MS	30000u

static void
rtt_probe_task(void *arg)
{
	struct lkpinetif_ping_report rep;
	unsigned long n = 0ul, loss = 0ul, min_ms = 0ul, max_ms = 0ul;
	unsigned long sum_ms = 0ul;

	(void)arg;
	for (;;) {
		int rc;

		memset(&rep, 0, sizeof(rep));
		/* the seam call, not wifi_sta_ping: the latter prints one
		 * anchor line per ping and would spend the console budget */
		rc = lkpinetif_net_ping(WIFI_STA_GW, 1u, 56u, 900u, &rep);
		if (rc == 0 && rep.rx == 1u) {
			if (n == 0ul || rep.rtt_min_ms < min_ms)
				min_ms = rep.rtt_min_ms;
			if (rep.rtt_max_ms > max_ms)
				max_ms = rep.rtt_max_ms;
			sum_ms += rep.rtt_avg_ms;
			n++;
		} else {
			loss++;
		}
		if ((n + loss) % (RTT_WIN_MS / 1000u) == 0u) {
			usb_console_line("wifi-tput: rtt win n=%lu loss=%lu "
			    "min_ms=%lu avg_ms=%lu max_ms=%lu", n, loss,
			    min_ms, n != 0ul ? sum_ms / n : 0ul, max_ms);
			n = 0ul;
			loss = 0ul;
			min_ms = 0ul;
			max_ms = 0ul;
			sum_ms = 0ul;
		}
		(void)osDelay(1000u);
	}
}
#else
static void
tcp_state_print(unsigned phase)
{
	(void)phase;
}
#endif /* WIFI_TCPOBS */

static void
print_census(unsigned phase, const struct tput_sample *a,
    const struct tput_sample *b, const struct tput_stall *st)
{
	/* raw __skb_* probes record a first-event snapshot under q->lock;
	 * this is the task context that may print it. */
	qledger_flush();
	stab_flush();
	usb_console_line("wifi-tput: phase %u census usb sub=%lu done=%lu "
	    "err=%lu to=%lu in=%lu out=%lu active_in=%lu/%lu "
	    "active_out=%lu/%lu bounce=%lu b=%lu aligned=%lu "
	    "poll=%lu/%lu age=%lu "
	    "rearm_in=%lu/%lu/%lu rearm_out=%lu/%lu/%lu "
	    "bounce_us=%lu/%lu scan=%lu/%lu mismatch=%lu/%lu", phase,
	    b->usb_sub - a->usb_sub, b->usb_done - a->usb_done,
	    b->usb_err - a->usb_err, b->usb_to - a->usb_to,
	    b->usb_in - a->usb_in, b->usb_out - a->usb_out,
	    b->usb_active_in, st->active_max_in, b->usb_active_out,
	    st->active_max_out, b->bounce - a->bounce,
	    b->bounce_bytes - a->bounce_bytes, b->aligned - a->aligned,
	    b->poll_calls - a->poll_calls, b->poll_hits - a->poll_hits,
	    b->poll_age_us,
	    b->rearm_in_n - a->rearm_in_n,
	    b->rearm_in_n - a->rearm_in_n != 0u ?
	    (b->rearm_in_us - a->rearm_in_us) /
	    (b->rearm_in_n - a->rearm_in_n) : 0u,
	    b->rearm_in_max_us,
	    b->rearm_out_n - a->rearm_out_n,
	    b->rearm_out_n - a->rearm_out_n != 0u ?
	    (b->rearm_out_us - a->rearm_out_us) /
	    (b->rearm_out_n - a->rearm_out_n) : 0u,
	    b->rearm_out_max_us,
	    b->bounce_us_n - a->bounce_us_n != 0u ?
	    (b->bounce_us_total - a->bounce_us_total) /
	    (b->bounce_us_n - a->bounce_us_n) : 0u,
	    b->bounce_us_total - a->bounce_us_total,
	    b->active_in_scan, b->active_out_scan,
	    b->active_mismatch_in, b->active_mismatch_out);
#if !WIFI_BACKEND_CHERRYUSB
	/* The per-direction transfer account, split at the source: the libusb
	 * backend's latencies are only recorded for asynchronous transfers, so
	 * this line and the lat line below are the pair that gives the RX
	 * completion rate and bytes per completion without hand arithmetic
	 * over the combined sub/done counters (the T2 single-flight account). */
	usb_console_line("wifi-tput: phase %u census iopath "
	    "in_n=%lu in_b=%lu in_avg_us=%lu out_n=%lu out_b=%lu "
	    "out_avg_us=%lu", phase,
	    b->lat_in_n - a->lat_in_n, b->usb_in - a->usb_in,
	    b->lat_in_n != a->lat_in_n ?
	    (b->lat_in_us - a->lat_in_us) /
	    (b->lat_in_n - a->lat_in_n) : 0u,
	    b->lat_out_n - a->lat_out_n, b->usb_out - a->usb_out,
	    b->lat_out_n != a->lat_out_n ?
	    (b->lat_out_us - a->lat_out_us) /
	    (b->lat_out_n - a->lat_out_n) : 0u);
#endif
#if WIFI_BACKEND_CHERRYUSB
	usb_console_line("wifi-tput: phase %u census chu sub=%lu done=%lu "
	    "refused=%lu slots_x=%lu stage_x=%lu stage_ovf=%lu staged=%lu "
	    "pass=%lu drop=%lu zlp=%lu rx_c=%lu rx_err=%lu tx_c=%lu "
	    "tx_err=%lu rx_b=%lu tx_b=%lu active_in=%lu/%lu "
	    "active_out=%lu/%lu stage=%lux%lu", phase,
	    b->chu_sub - a->chu_sub, b->chu_done - a->chu_done,
	    b->chu_refused - a->chu_refused, b->chu_slots_x - a->chu_slots_x,
	    b->chu_stage_x - a->chu_stage_x,
	    b->chu_stage_ovf - a->chu_stage_ovf,
	    b->chu_staged - a->chu_staged, b->chu_pass - a->chu_pass,
	    b->chu_drop - a->chu_drop, b->chu_zlp - a->chu_zlp,
	    b->chu_rx_c - a->chu_rx_c, b->chu_rx_err - a->chu_rx_err,
	    b->chu_tx_c - a->chu_tx_c, b->chu_tx_err - a->chu_tx_err,
	    b->chu_rx_b - a->chu_rx_b, b->chu_tx_b - a->chu_tx_b,
	    b->chu_active_in, st->active_max_in, b->chu_active_out,
	    st->active_max_out, b->chu_stage_size, b->chu_stage_slots);
	/* The libusb seam-entry census (P1) is a property of that backend; the
	 * direct backend keeps the backend-neutral first-site counters. */
	usb_console_line("wifi-tput: phase %u census seam qtail=%lu "
	    "deq_owned=%lu unlink_owned=%lu spin_long=%lu c2h=%lu", phase,
	    g_seam_qtail_owned, g_seam_deq_owned, g_seam_unlink_owned,
	    g_seam_spin_long, g_seam_c2h_bad);
#else
	usb_console_line("wifi-tput: phase %u census seam in_crit=%lu/%lu/%lu "
	    "max_us sub=%lu kill=%lu ctrl=%lu bounce=%lu dup=%lu "
	    "qtail=%lu deq_owned=%lu unlink_owned=%lu spin_long=%lu "
	    "c2h=%lu", phase,
	    b->seam_in_crit - a->seam_in_crit,
	    b->seam_kill_crit - a->seam_kill_crit,
	    b->seam_ctrl_crit - a->seam_ctrl_crit,
	    b->seam_submit_max, b->seam_kill_max, b->seam_ctrl_max,
	    b->seam_bounce_max, b->seam_dup,
	    g_seam_qtail_owned, g_seam_deq_owned, g_seam_unlink_owned,
	    g_seam_spin_long, g_seam_c2h_bad);
#endif
	usb_console_line("wifi-tput: phase %u census net seam_rx=%lu "
	    "seam_tx=%lu rx_b=%lu tx_b=%lu fail=%lu tcp_recv=%lu tcp_xmit=%lu "
	    "tcp_drop=%lu pbuf_err=%lu lat_in=%lu/%lu lat_out=%lu/%lu", phase,
	    b->seam_rx - a->seam_rx, b->seam_tx - a->seam_tx,
	    b->seam_rxb - a->seam_rxb, b->seam_txb - a->seam_txb,
	    b->seam_fail - a->seam_fail, u32_delta(a->tcp_recv, b->tcp_recv),
	    u32_delta(a->tcp_xmit, b->tcp_xmit),
	    u32_delta(a->tcp_drop, b->tcp_drop),
	    b->pbuf_err - a->pbuf_err, b->lat_in_n - a->lat_in_n,
	    b->lat_in_n - a->lat_in_n != 0u ?
	    (b->lat_in_us - a->lat_in_us) / (b->lat_in_n - a->lat_in_n) : 0u,
	    b->lat_out_n - a->lat_out_n,
	    b->lat_out_n - a->lat_out_n != 0u ?
	    (b->lat_out_us - a->lat_out_us) / (b->lat_out_n - a->lat_out_n) :
	    0u);
	usb_console_line("wifi-tput: phase %u census pool skb=%lu/%lu "
	    "data=%lu/%lu fail=%lu/%lu/%lu heap=%lu/%lu scrub=%u", phase,
	    b->pool_skb, b->pool_high_skb, b->pool_data, b->pool_high_data,
	    b->fail_hdr - a->fail_hdr, b->fail_small - a->fail_small,
	    b->fail_large - a->fail_large, b->heap_live, b->heap_cap,
	    lkpi_skb_scrub_count());
	usb_console_line("wifi-tput: phase %u census stab alloc_in_crit=%lu "
	    "free_in_crit=%lu portnest0=%lu portnest_ok=%lu daif_open=%lu "
	    "pool_pn0=%lu pool_ok=%lu", phase, g_stab_alloc_in_crit,
	    g_stab_free_in_crit, g_stab_portnest0, g_stab_portnest_ok,
	    g_stab_daif_open, g_stab_pool_portnest0,
	    g_stab_pool_portnest_ok);
	usb_console_line("wifi-tput: phase %u txhealth tx_irq=%lu tx_skb=%lu "
	    "mgmt=%lu data=%lu deq_calls=%lu deq_frames=%lu purged=%lu", phase,
	    b->tx_irq - a->tx_irq, b->tx_skb - a->tx_skb,
	    b->tx_mgmt - a->tx_mgmt, b->tx_data - a->tx_data,
	    b->deq_calls - a->deq_calls, b->deq_frames - a->deq_frames,
	    b->purges - a->purges);
	{
		/* 2026-12-13 correction: the old mean divided the MCS sum by ALL
		 * rx frames, so legacy/management frames (ACK/beacon) dragged a
		 * real ~13.5 HT mean down to the reported 9.  The mean here is
		 * over HT frames only, and the MAX bin is printed so a single
		 * low-MCS tail cannot hide a high-MCS head.  The full histogram
		 * comes from the air capture, not from this line. */
		unsigned long i;
		unsigned long txn = b->air_tx_n - a->air_tx_n;
		unsigned long rxn = b->air_rx_n - a->air_rx_n;
		unsigned long txs = 0ul, rxs = 0ul;
		unsigned long tx_ht = 0ul, rx_ht = 0ul;
		unsigned long tx_max = 0ul, rx_max = 0ul;

		for (i = 0ul; i < 32ul; i++) {
			unsigned long tc = b->air_tx_mcs[i] - a->air_tx_mcs[i];
			unsigned long rc = b->air_rx_mcs[i] - a->air_rx_mcs[i];

			txs += i * tc;
			rxs += i * rc;
			tx_ht += tc;
			rx_ht += rc;
			if (tc != 0ul)
				tx_max = i;
			if (rc != 0ul)
				rx_max = i;
		}
		/* 2026-12-13 T2 down-residual arm: the compact HT-only rx
		 * histogram and the SGI count are the first scene the
		 * "MCS14 vs MCS15" question needs (the earlier note that the
		 * full histogram would come from the air capture was wrong:
		 * the Pi monitors deliver no other-station unicast data, see
		 * 2026-12-13 RUN §0). */
		usb_console_line("wifi-tput: phase %u census airhist "
		    "rx_h0=%lu h1=%lu h2=%lu h3=%lu h4=%lu h5=%lu h6=%lu "
		    "h7=%lu h8=%lu h9=%lu h10=%lu h11=%lu h12=%lu h13=%lu "
		    "h14=%lu h15=%lu rx_sgi=%lu rx_legacy=%lu", phase,
		    b->air_rx_mcs[0] - a->air_rx_mcs[0],
		    b->air_rx_mcs[1] - a->air_rx_mcs[1],
		    b->air_rx_mcs[2] - a->air_rx_mcs[2],
		    b->air_rx_mcs[3] - a->air_rx_mcs[3],
		    b->air_rx_mcs[4] - a->air_rx_mcs[4],
		    b->air_rx_mcs[5] - a->air_rx_mcs[5],
		    b->air_rx_mcs[6] - a->air_rx_mcs[6],
		    b->air_rx_mcs[7] - a->air_rx_mcs[7],
		    b->air_rx_mcs[8] - a->air_rx_mcs[8],
		    b->air_rx_mcs[9] - a->air_rx_mcs[9],
		    b->air_rx_mcs[10] - a->air_rx_mcs[10],
		    b->air_rx_mcs[11] - a->air_rx_mcs[11],
		    b->air_rx_mcs[12] - a->air_rx_mcs[12],
		    b->air_rx_mcs[13] - a->air_rx_mcs[13],
		    b->air_rx_mcs[14] - a->air_rx_mcs[14],
		    b->air_rx_mcs[15] - a->air_rx_mcs[15],
		    b->air_rx_sgi - a->air_rx_sgi,
		    b->air_rx_legacy - a->air_rx_legacy);
		usb_console_line("wifi-tput: phase %u census air tx_n=%lu "
		    "tx_ht_n=%lu tx_mcs_ht=%lu tx_max=%lu tx_ampdu=%lu "
		    "tx_legacy=%lu deq_ampdu=%lu rx_n=%lu rx_ht_n=%lu "
		    "rx_mcs_ht=%lu rx_max=%lu rx_ampdu=%lu rx_legacy=%lu",
		    phase, txn, tx_ht, tx_ht != 0ul ? txs / tx_ht : 0ul,
		    tx_max, b->air_tx_ampdu - a->air_tx_ampdu,
		    b->air_tx_legacy - a->air_tx_legacy,
		    b->air_deq_ampdu - a->air_deq_ampdu,
		    rxn, rx_ht, rx_ht != 0ul ? rxs / rx_ht : 0ul, rx_max,
		    b->air_rx_ampdu - a->air_rx_ampdu,
		    b->air_rx_legacy - a->air_rx_legacy);
	}
	usb_console_line("wifi-tput: phase %u census timer mods=%lu "
	    "fail=%lu fires=%lu new_fail=%lu hb=%lu hb_d=%lu fn0=%08lx "
	    "n0=%lu fn1=%08lx n1=%lu", phase, b->timer_mods - a->timer_mods,
	    b->timer_fail - a->timer_fail, b->timer_fires - a->timer_fires,
	    b->timer_new_fail - a->timer_new_fail, b->timer_hb,
	    b->timer_hb - a->timer_hb, b->timer_fn[0], b->timer_fn_n[0],
	    b->timer_fn[1], b->timer_fn_n[1]);
	usb_console_line("wifi-tput: phase %u census eng polls=%lu "
	    "drained=%lu recover=%lu/%lu giveup=%lu streak_max=%lu "
	    "recovered=%lu in_flight=%lu qlen=%lu "
	    "done_pending=%lu idle_queued=%lu irq=%lu "
	    "drain=%u dphase=%u ddone=%u", phase,
	    b->eng_polls - a->eng_polls, b->eng_drained - a->eng_drained,
	    b->rec_tries - a->rec_tries, b->rec_ok - a->rec_ok,
	    b->rec_giveup - a->rec_giveup, b->rec_streak_max,
	    b->usb_recovered - a->usb_recovered,
	    b->eng_in_flight, b->eng_qlen, b->eng_done_pending,
	    b->eng_idle_queued, b->irq - a->irq,
	    lkpi_usb_drain_state(), lkpi_usb_drain_phase(),
	    lkpi_usb_drain_done_count());
	usb_console_line("wifi-tput: phase %u stall n=%lu max_ms=%lu "
	    "total_ms=%lu frontier=%s", phase, st->n, st->max_ms,
	    st->total_ms, st->frontier);
	tcp_state_print(phase);
	skb_hold_report(phase);
}

/* The boot-wide staging-age summary: count, mean and the busiest buckets. The
 * harness reads the median's bucket, not a hand-rounded average. The direct
 * backend has no submit-to-completion histogram (its completion is handed over
 * from the controller context), so this line belongs to the libusb arm only. */
#if !WIFI_BACKEND_CHERRYUSB
extern void uart_early_puts(const char *s);
extern void uart_early_putc(char c);

static void
print_lat_hot(const char *dir, const struct lkpi_usb_lat *lat)
{
	char buf[256];
	unsigned int i, pos = 0u;

	/* Format AND write under the one console lock: the histogram is built
	 * with a stack snprintf, and the monitor's line formatting shares the
	 * newlib reent (a 2026-12-12 fatal class).  This runs at the end of a
	 * boot, task context, so the lock is available. */
	if (!wifi_console_lock())
		return;
	/* bucket i is the population of [2^i, 2^(i+1)) microseconds (bucket 0
	 * is 0-1 us).  One line per direction so the mode (a few hundred us vs
	 * a multi-ms tail) is readable without re-running the boot. */
	for (i = 0u; i < LKPI_USB_LAT_BUCKETS; i++) {
		if (lat->bucket[i] == 0u)
			continue;
		pos += (unsigned)snprintf(buf + pos, sizeof(buf) - pos,
		    " b%u=%u", i, lat->bucket[i]);
		if (pos >= sizeof(buf) - 24u)
			break;
	}
	if (pos == 0u) {
		wifi_console_unlock();
		return;
	}
	buf[pos] = '\0';
	uart_early_puts("wifi-tput: lat hot ");
	uart_early_puts(dir);
	uart_early_puts(buf);
	uart_early_putc('\n');
	wifi_console_unlock();
}

static void
print_lat(void)
{
	struct lkpi_usb_libusb_stats usb;

	lkpi_usb_libusb_stats_get(&usb);
	usb_console_line("wifi-tput: lat in n=%lu avg_us=%lu max_us=%lu",
	    usb.lat_in.n, usb.lat_in.n != 0u ?
	    (unsigned long)(usb.lat_in.total_us / usb.lat_in.n) : 0u,
	    usb.lat_in.max_us);
	usb_console_line("wifi-tput: lat out n=%lu avg_us=%lu max_us=%lu",
	    usb.lat_out.n, usb.lat_out.n != 0u ?
	    (unsigned long)(usb.lat_out.total_us / usb.lat_out.n) : 0u,
	    usb.lat_out.max_us);
	print_lat_hot("in", &usb.lat_in);
	print_lat_hot("out", &usb.lat_out);
#if !defined(CONFIG_WIFI_CHIP_8821C)
	/* T2 tail-bite: the xHCI port's one-active-TD + one-pending-URB
	 * counters.  A high hit rate is the mechanism's direct evidence: the
	 * next TD was already on the ring when the previous transfer
	 * completed.  The symbol lives in the BSP's xHCI port (this image's
	 * controller); a port without it would fail the link, which is the
	 * honest signal that the arm is xHCI-specific. */
	{
		uint32_t hit = 0u, miss = 0u, kill = 0u;

		usbh_xhci_pending_stats(&hit, &miss, &kill);
		usb_console_line("wifi-tput: pending hit=%u miss=%u kill=%u",
		    hit, miss, kill);
	}
#endif
	/* T2 BITE: the completion-context segments (BSP USB_BITE build only).
	 * waitup_to_cb = HCD interrupt waitup entry -> adapter completion
	 * callback; cb_to_evt = that callback -> event-thread dispatch.  Both
	 * are cumulative for the boot; a zero n is the delivery build. */
	usb_console_line("wifi-tput: bite n=%lu waitup_to_cb=%llu/%lu avg=%lu "
	    "cb_to_evt=%llu/%lu avg=%lu",
	    usb.bite_n, usb.bite_waitup_to_cb_us, usb.bite_waitup_to_cb_max_us,
	    usb.bite_n != 0ul ?
	    (unsigned long)(usb.bite_waitup_to_cb_us / usb.bite_n) : 0ul,
	    usb.bite_cb_to_evt_us, usb.bite_cb_to_evt_max_us,
	    usb.bite_n != 0ul ?
	    (unsigned long)(usb.bite_cb_to_evt_us / usb.bite_n) : 0ul);
	/* the D2/D3 boot-wide summary: completion->next-submit, and the staging
	 * allocation's own cost.  Both are read-only observations. */
	usb_console_line("wifi-tput: rearm in n=%lu avg_us=%lu max_us=%lu "
	    "out n=%lu avg_us=%lu max_us=%lu bounce n=%lu avg_us=%lu "
	    "total_us=%lu", usb.rearm_in_n, usb.rearm_in_n != 0u ?
	    (unsigned long)(usb.rearm_in_us / usb.rearm_in_n) : 0u,
	    usb.rearm_in_max_us, usb.rearm_out_n, usb.rearm_out_n != 0u ?
	    (unsigned long)(usb.rearm_out_us / usb.rearm_out_n) : 0u,
	    usb.rearm_out_max_us, usb.bounce_us_n, usb.bounce_us_n != 0u ?
	    usb.bounce_us_total / usb.bounce_us_n : 0u,
	    usb.bounce_us_total);
}
#endif

/* --- data observer -------------------------------------------------------- */

/* Two seconds, no tcpip lock, no allocations: this task keeps reporting after
 * the case's own thread has blocked.  It is NOT the system-level witness -
 * it takes the pool/engine/timer locks, so its silence can mean a blocked
 * observer rather than a dead board; tput-wit (freeze_probe.c) is the
 * independent witness.  This task still provides the data-plane counters and
 * the first leaked object's linkage. */
static void __attribute__((unused))
monitor_task(void *arg)
{
	unsigned long t = 0u;

	(void)arg;
	for (;;) {
		struct lkpi_skb_pool_stats pool;
#if WIFI_BACKEND_CHERRYUSB
		struct lkpi_usb_chusb_stats chu;
#else
		struct lkpi_usb_libusb_stats usb;
#endif
		struct wifi_tx_census tx;
		struct lkpi_usb_engine_stats eng;
		struct lkpi_timer_stats tim;
		struct lkpinetif_diag ndiag;
		struct lkpinetif_stack_diag sd;
		unsigned long usb_sub, usb_done, usb_err, usb_in, usb_out;
		unsigned long usb_act_in, usb_act_out;

		(void)osDelay(2000u);
		t += 2000u;
		lkpi_skb_pool_stats(&pool);
#if WIFI_BACKEND_CHERRYUSB
		lkpi_usb_cherryusb_stats(&chu);
		usb_sub = chu.submits;
		usb_done = chu.completed;
		usb_err = chu.rx_errors + chu.tx_errors + chu.refused +
		    chu.complete_dropped;
		usb_in = (unsigned long)chu.rx_bytes;
		usb_out = (unsigned long)chu.tx_bytes;
		usb_act_in = chu.active_in;
		usb_act_out = chu.active_out;
#else
		lkpi_usb_libusb_stats_get(&usb);
		usb_sub = usb.submits;
		usb_done = usb.completions;
		usb_err = usb.errors;
		usb_in = (unsigned long)usb.bytes_in;
		usb_out = (unsigned long)usb.bytes_out;
		usb_act_in = usb.active_in;
		usb_act_out = usb.active_out;
#endif
		wifi_tx_census_get(&tx);
		lkpi_usb_engine_stats_get(&eng);
		lkpi_timer_stats_get(&tim);
		lkpinetif_get_diag(&ndiag);
		lkpinetif_get_stack_diag(&sd);
		/* every field is cast to the type its %lu length modifier
		 * expects: a bare uint32_t in a varargs call leaves the upper
		 * 32 bits undefined, which is how F2's mod_fail=4095 printed
		 * as 0xa5a5a5a500000fff */
		qledger_flush();
		usb_console_line("wifi-tput: mon t=%lums pool=%lu/%lu heap=%lu/%lu "
		    "fail=%lu usb=%lu/%lu/%lu in=%lu out=%lu act=%lu/%lu "
		    "eng=%lu/%lu rx=%lu tcp=%lu "
		    "tx_deq=%lu tx_irq=%lu tx_skb=%lu timer_fail=%lu hb=%lu "
		    "hold=%lu deq_owned=%lu unlink_owned=%lu free_owned=%lu "
		    "stab=%lu/%lu pn0=%lu/%lu pool_pn0=%lu/%lu "
		    "daif_open=%lu watch=%lu/%lu/%lu", t,
		    (unsigned long)pool.skb_used, (unsigned long)pool.skb_high,
		    (unsigned long)pool.heap_hdr_live,
		    (unsigned long)pool.heap_hdr_cap,
		    (unsigned long)pool.alloc_fail,
		    usb_sub, usb_done, usb_err, usb_in, usb_out,
		    usb_act_in, usb_act_out,
		    (unsigned long)eng.in_flight, (unsigned long)eng.qlen,
		    (unsigned long)ndiag.rx_frames,
		    (unsigned long)(uint32_t)sd.tcp_recv,
		    (unsigned long)tx.deq_frames, (unsigned long)tx.tx_irq,
		    (unsigned long)tx.tx_skb, (unsigned long)tim.mod_fail,
		    (unsigned long)g_hb_fires,
		    (unsigned long)skb_hold_live(),
		    g_seam_deq_owned, g_seam_unlink_owned, g_hold_free_owned,
		    g_stab_alloc_in_crit, g_stab_free_in_crit,
		    g_stab_portnest0, g_stab_portnest_ok,
		    g_stab_pool_portnest0, g_stab_pool_portnest_ok,
		    g_stab_daif_open, g_watch_set, g_watch_realloc,
		    g_watch_free);
		/* lock-free watchdog state: the tick hook's own counter, the
		 * independent witness, the DAIF section census, the geometry
		 * probe and the raw-priority sampler.  A frozen mon line next
		 * to a live watch line is a monitor problem, not a dead board. */
		usb_console_line("wifi-tput: watch t=%lums tick=%lu wit=%lu "
		    "crit=%lu/%lu/%lu last_ra=0x%lx geo=%lu probe=%lu",
		    t, (unsigned long)g_freeze_tick_hb,
		    (unsigned long)g_wit_beat, (unsigned long)os_crit_nest,
		    (unsigned long)os_crit_long, (unsigned long)os_crit_max_us,
		    (unsigned long)(uintptr_t)os_crit_last_ra,
		    (unsigned long)g_geo_bad,
		    (unsigned long)freeze_probe_count());
#if WIFI_TCPOBS
		/* the uplink sender's state, one line per 10 s (see
		 * tcp_state_print for the classifier) */
		if ((t % 10000u) == 0u) {
			struct lkpinetif_tcp_state tst[2];
			int tn = lkpinetif_get_tcp_state(tst, 2u);

			if (tn > 0)
				usb_console_line("wifi-tput: mon tcp t=%lums "
				    "cwnd=%lu snd_wnd=%lu snd_buf=%lu "
				    "sndq=%lu rttest=%lu nrtx=%lu rterr=%lu",
				    t, tst[0].cwnd, tst[0].snd_wnd,
				    tst[0].snd_buf, tst[0].snd_queuelen,
				    tst[0].rttest, tst[0].nrtx, tst[0].rterr);
		}
#endif
		/* The PPI30 sampler must not print from its 0x60 ISR: that
		 * masks the xHCI line (0xd0) for the console write.  Its
		 * liveness anchor is this task-context line, one per 10 s. */
		if ((t % 10000u) == 0u)
			usb_console_line("PROBE hb n=%lu tick=%lu wit=%lu "
			    "mon=%lu hb=%lu crit=%lu/%lu/%lu geo=%lu",
			    (unsigned long)freeze_probe_count(),
			    (unsigned long)g_freeze_tick_hb,
			    (unsigned long)g_wit_beat,
			    (unsigned long)g_mon_beat,
			    (unsigned long)g_hb_fires,
			    (unsigned long)os_crit_nest,
			    (unsigned long)os_crit_long,
			    (unsigned long)os_crit_max_us,
			    (unsigned long)g_geo_bad);
		skb_hold_monitor_line(t);
		g_mon_beat++;
	}
}

/* --- RX-park witness (F7c) ------------------------------------------------ */

/* --- the F9 three-view contradiction (libusb only) ------------------------ */
#if WIFI_SCHEDOBS
/* The per-stall current-task histogram, shared by both backends' witnesses:
 * "the drain thread was never scheduled" and "the endpoint had no completion"
 * are different first causes and the same 100 Hz PPI sampler answers both. */
static void
schedobs_print(void)
{
	struct schedobs_row srows[SCHEDOBS_SLOTS];
	unsigned int sn = schedobs_dump(srows, SCHEDOBS_SLOTS);
	unsigned int si;

	usb_console_line("wifi-tput: witness sched n=%u total=%u other=%u",
	    sn, schedobs_total_count(), schedobs_other_count());
	for (si = 0u; si < sn; si++)
		usb_console_line("wifi-tput: witness sched %s=%u",
		    srows[si].name != NULL ? srows[si].name : "?",
		    srows[si].n);
}
#endif /* WIFI_SCHEDOBS */

#if !WIFI_BACKEND_CHERRYUSB
#define WITNESS_RX_EP	0x84u

/*
 * The F9 stall snapshot said "engine: in_flight=1 qlen=3 done=0/0" and
 * "backend: active_in=0" in the same breath.  The two reads happened at
 * different instants, the depth counter is one number, and the per-slot table
 * was invisible.  This reader asks both sides at the snapshot instant: the
 * engine's receive endpoint row and the backend's slot table.  The token is
 * the shape that survives both:
 *
 *   usb_armed      engine has the RX urb in flight and a backend slot owns it:
 *                  the host side is consistent, the stall is below (xHCI TD or
 *                  the device) - the Stop Endpoint probe I2 splits those.
 *   usb_lost       engine holds the RX urb, no backend slot is active or
 *                  completing: the completion was lost in the backend/handoff.
 *   slot_orphan    a backend slot owns an RX transfer the engine does not know:
 *                  a stale/reused slot or a completion delivered twice.
 *   drain_stall    the RX completion sits in the engine's done slot and has not
 *                  been delivered: the drain thread is not running.
 *   engine_idle_queued  nothing in flight while urbs wait in the engine FIFO:
 *                  the kick/submit path is stuck.
 *   usb_idle       nothing armed at all (the driver stopped submitting).
 *
 * Read-only, task context, at most a handful of rows. */
static const char *g_witness_token = "none";

struct witness_counts {
	unsigned long	slot_active;
	unsigned long	slot_completing;
};

static const char *
witness_token(struct lkpi_usb_ep_stats *rx, struct witness_counts *wc)
{
	struct lkpi_usb_libusb_slot_row rows[LKPI_USB_LIBUSB_SLOTS];
	struct lkpi_usb_ep_stats ep;
	unsigned int i, j, n, neps;
	unsigned long slot_active = 0u, slot_completing = 0u, orphan = 0u;
	unsigned long eng_qlen = 0u;
	const char *token;

	memset(rx, 0, sizeof(*rx));
	neps = lkpi_usb_ep_count();
	for (j = 0u; j < neps; j++) {
		if (lkpi_usb_ep_stats_get(j, &ep) != 0)
			continue;
		eng_qlen += ep.qlen;
		if (ep.ep_addr == WITNESS_RX_EP)
			*rx = ep;
	}

	n = (unsigned int)lkpi_usb_libusb_slot_rows(rows,
	    LKPI_USB_LIBUSB_SLOTS);
	for (i = 0u; i < n; i++) {
		int armed = 0;

		if (rows[i].state == 0)
			continue;
		if (rows[i].ep == WITNESS_RX_EP) {
			if (rows[i].state == 1)
				slot_active++;
			else
				slot_completing++;
		}
		for (j = 0u; j < neps; j++) {
			if (lkpi_usb_ep_stats_get(j, &ep) != 0)
				continue;
			if ((ep.ep_addr == rows[i].ep) && (ep.in_flight != 0u)) {
				armed = 1;
				break;
			}
		}
		if (armed == 0 && rows[i].state == 1)
			orphan++;
	}

	wc->slot_active = slot_active;
	wc->slot_completing = slot_completing;
	if (rx->in_flight != 0u) {
		token = (slot_active == 0u && slot_completing == 0u) ?
		    "usb_lost" : "usb_armed";
	} else if (slot_active != 0u) {
		token = "slot_orphan";
	} else if (rx->done_pending != 0u || rx->done_listed != 0u) {
		token = "drain_stall";
	} else if (eng_qlen != 0u) {
		token = "engine_idle_queued";
	} else {
		token = "usb_idle";
	}
	g_witness_token = token;
	return token;
}

/* Print the RX engine row, the non-free backend slot rows and (URBLEDGER=1)
 * the transition ring's tail.  One call per snapshot; no allocation, no
 * mutex held longer than the two readers. */
/*
 * The fault-context witness (FATALHOOK=1): the F10 baseline boot died in
 * lkpi_usb_deliver_batch() with __list_del over 0xb4b4b4b4 (the KPI list
 * poison) while the console still worked.  That path must print the backend
 * ledger from the fault handler, through the raw polled UART: no mutex, no
 * FreeRTOS call, no formatting beyond hex.  The slot read is the raw variant
 * (the faulting task may hold the backend mutex); the ledger read already runs
 * inside osCriticalEnter(), which is a plain DAIF save/mask here.
 */
#ifndef WIFI_FATAL_WITNESS
#define WIFI_FATAL_WITNESS	0
#endif
#if WIFI_FATAL_WITNESS && !WIFI_BACKEND_CHERRYUSB
extern void uart_early_puts(const char *s);
extern void uart_early_put_hex32(uint32_t v);

void
board_fatal_witness(void)
{
	struct lkpi_usb_libusb_slot_row rows[LKPI_USB_LIBUSB_SLOTS];
	struct lkpi_usb_be_ev evs[16];
	unsigned int i, n;

	uart_early_puts("wifi-tput: fw slots\n");
	n = (unsigned int)lkpi_usb_libusb_slot_rows_raw(rows,
	    LKPI_USB_LIBUSB_SLOTS);
	for (i = 0u; i < n; i++) {
		uart_early_puts("wifi-tput: fw slot=");
		uart_early_put_hex32(rows[i].slot);
		uart_early_puts(" st=");
		uart_early_put_hex32((uint32_t)rows[i].state);
		uart_early_puts(" be=");
		uart_early_put_hex32((uint32_t)(uintptr_t)rows[i].be);
		uart_early_puts(" sub=");
		uart_early_put_hex32((uint32_t)rows[i].submit_seq);
		uart_early_puts(" cb=");
		uart_early_put_hex32((uint32_t)rows[i].cb_seq);
		uart_early_puts("\n");
	}
	n = (unsigned int)lkpi_usb_libusb_ev_dump(evs, 16);
	uart_early_puts("wifi-tput: fw ev n=");
	uart_early_put_hex32(n);
	uart_early_puts("\n");
	for (i = 0u; i < n; i++) {
		uart_early_puts("wifi-tput: fw ev k=");
		uart_early_put_hex32(evs[i].kind);
		uart_early_puts(" s=");
		uart_early_put_hex32(evs[i].slot);
		uart_early_puts(" ep=");
		uart_early_put_hex32(evs[i].ep);
		uart_early_puts(" dir=");
		uart_early_put_hex32(evs[i].dir);
		uart_early_puts(" len=");
		uart_early_put_hex32(evs[i].len);
		uart_early_puts(" st=");
		uart_early_put_hex32((uint32_t)evs[i].status);
		uart_early_puts(" be=");
		uart_early_put_hex32((uint32_t)(uintptr_t)evs[i].be);
		uart_early_puts("\n");
	}
	/*
	 * The URB object layer's own counters (no lock, no FreeRTOS call): a
	 * nonzero double_free/stray_free/uaf_write, or n_urb_free overtaking
	 * n_urb_alloc, is what separates "the drained urb was a stale pointer
	 * into a released block" from "two live paths removed a live node".
	 * first_witness is the first pointer a named guard refused.
	 */
	{
		struct lkpi_usb_mem_stats ms;

		lkpi_usb_mem_stats_get(&ms);
		uart_early_puts("wifi-tput: fw mem alloc=");
		uart_early_put_hex32(ms.n_urb_alloc);
		uart_early_puts(" free=");
		uart_early_put_hex32(ms.n_urb_free);
		uart_early_puts(" fail=");
		uart_early_put_hex32(ms.alloc_fail);
		uart_early_puts(" dbl=");
		uart_early_put_hex32(ms.double_free);
		uart_early_puts(" stray=");
		uart_early_put_hex32(ms.stray_free);
		uart_early_puts(" uaf=");
		uart_early_put_hex32(ms.uaf_write);
		uart_early_puts(" witness=");
		uart_early_put_hex32((uint32_t)(uintptr_t)
		    lkpi_usb_mem_first_witness());
		uart_early_puts(" park=");
		uart_early_put_hex32(lkpi_usb_park_count());
		uart_early_puts(" parked=");
		uart_early_put_hex32(lkpi_usb_parked_now());
		uart_early_puts("\n");
	}
}
#endif /* WIFI_FATAL_WITNESS && !WIFI_BACKEND_CHERRYUSB */


static void
witness_print(unsigned phase, unsigned at_ms, int full)
{
	struct lkpi_usb_libusb_slot_row rows[LKPI_USB_LIBUSB_SLOTS];
	struct lkpi_usb_ep_stats rx;
	struct witness_counts wc;
	unsigned int i, n;
	const char *token;

	memset(&wc, 0, sizeof(wc));
	token = witness_token(&rx, &wc);
	usb_console_line("wifi-tput: witness phase=%u at_ms=%u full=%d "
	    "token=%s rx flight=%u qlen=%u done=%u/%u parked=%u err=%u "
	    "comp=%u slot_active=%lu slot_completing=%lu", phase, at_ms,
	    full, token, rx.in_flight, rx.qlen, rx.done_pending,
	    rx.done_listed, rx.parked, rx.errors, rx.completions,
	    wc.slot_active, wc.slot_completing);
	if (full == 0)
		return;

	n = (unsigned int)lkpi_usb_libusb_slot_rows(rows,
	    LKPI_USB_LIBUSB_SLOTS);
	for (i = 0u; i < n; i++) {
		if (rows[i].state == 0)
			continue;
		usb_console_line("wifi-tput: witness slot=%u state=%d ep=%02x "
		    "dir_in=%d len=%u age_us=%lu be=%08lx sub=%lu cb=%lu "
		    "st=%d", rows[i].slot, rows[i].state, rows[i].ep,
		    rows[i].dir_in, rows[i].len, rows[i].age_us,
		    (unsigned long)(uintptr_t)rows[i].be, rows[i].submit_seq,
		    rows[i].cb_seq, rows[i].last_status);
	}
#if WIFI_SCHEDOBS
	schedobs_print();
#endif
#if WIFI_URBLEDGER
	{
		struct lkpi_usb_be_ev evs[16];
		int ne = lkpi_usb_libusb_ev_dump(evs, 16);

		for (i = 0u; i < (unsigned int)ne; i++) {
			usb_console_line("wifi-tput: witness ev kind=%u slot=%u "
			    "ep=%02x dir=%u len=%u status=%d be=%08lx",
			    evs[i].kind, evs[i].slot, evs[i].ep, evs[i].dir,
			    evs[i].len, evs[i].status,
			    (unsigned long)(uintptr_t)evs[i].be);
		}
	}
#endif
}
#endif /* !WIFI_BACKEND_CHERRYUSB */

#if WIFI_BACKEND_CHERRYUSB && WIFI_STALLSNAP
#define WITNESS_RX_EP	0x84u

static const char *g_witness_token_chu = "none";

/* The same token as the libusb witness, with the direct backend's slot table
 * as the backend view.  The CHU adapter has no separate "completing" state:
 * the completion is delivered inline, so a slot is armed until the wrapper
 * finishes (in_use), and delivered marks the window inside the wrapper. */
static const char *
witness_token_chu(struct lkpi_usb_ep_stats *rx, unsigned long *slot_active,
    unsigned long *slot_completing)
{
	struct lkpi_chu_slot_row rows[CONFIG_LKPI_USB_CHERRYUSB_SLOTS];
	struct lkpi_usb_ep_stats ep;
	unsigned int i, j, n, neps;
	unsigned long active = 0u, completing = 0u;
	unsigned long eng_qlen = 0u;
	const char *token;

	memset(rx, 0, sizeof(*rx));
	neps = lkpi_usb_ep_count();
	for (j = 0u; j < neps; j++) {
		if (lkpi_usb_ep_stats_get(j, &ep) != 0)
			continue;
		eng_qlen += ep.qlen;
		if (ep.ep_addr == WITNESS_RX_EP)
			*rx = ep;
	}
	n = (unsigned int)lkpi_chu_slot_rows_raw(rows,
	    CONFIG_LKPI_USB_CHERRYUSB_SLOTS);
	for (i = 0u; i < n; i++) {
		if (rows[i].in_use == 0 || rows[i].ep != WITNESS_RX_EP)
			continue;
		if (rows[i].delivered != 0)
			completing++;
		else
			active++;
	}
	*slot_active = active;
	*slot_completing = completing;
	if (rx->in_flight != 0u)
		token = (active == 0u && completing == 0u) ?
		    "usb_lost" : "usb_armed";
	else if (active != 0u)
		token = "slot_orphan";
	else if (rx->done_pending != 0u || rx->done_listed != 0u)
		token = "drain_stall";
	else if (eng_qlen != 0u)
		token = "engine_idle_queued";
	else
		token = "usb_idle";
	g_witness_token_chu = token;
	return token;
}

static void
witness_print_chu(unsigned phase, unsigned at_ms, int full)
{
	struct lkpi_usb_ep_stats rx;
	struct lkpi_chu_slot_row rows[CONFIG_LKPI_USB_CHERRYUSB_SLOTS];
	unsigned long active = 0u, completing = 0u;
	const char *token;
	unsigned int i, n;

	memset(&rx, 0, sizeof(rx));
	token = witness_token_chu(&rx, &active, &completing);
	usb_console_line("wifi-tput: witness phase=%u at_ms=%u full=%d "
	    "token=%s rx flight=%u qlen=%u done=%u/%u "
	    "slot_active=%lu slot_completing=%lu", phase, at_ms, full,
	    token, rx.in_flight, rx.qlen, rx.done_pending, rx.done_listed,
	    active, completing);
	if (full == 0)
		return;
#if WIFI_SCHEDOBS
	schedobs_print();
#endif
#if WIFI_URBPROBE
	n = (unsigned int)lkpi_chu_slot_rows_raw(rows,
	    CONFIG_LKPI_USB_CHERRYUSB_SLOTS);
	for (i = 0u; i < n; i++) {
		if (rows[i].in_use == 0)
			continue;
		usb_console_line("wifi-tput: witness chuslot=%u in_use=%d "
		    "delivered=%d kill=%d in=%d ep=%02x len=%u be=%08lx",
		    rows[i].slot, rows[i].in_use, rows[i].delivered,
		    rows[i].kill_in_flight, rows[i].is_in, rows[i].ep,
		    rows[i].user_len,
		    (unsigned long)(uintptr_t)rows[i].be);
	}
	{
		struct lkpi_chu_urb_ev evs[16];
		int ne = lkpi_chu_urb_ev_dump(evs, 16);

		for (i = 0u; i < (unsigned int)ne; i++)
			usb_console_line("wifi-tput: witness chuev s=%lu k=%u "
			    "sl=%u ep=%02x d=%u l=%u st=%d be=%08lx",
			    (unsigned long)evs[i].seq, evs[i].kind,
			    evs[i].slot, evs[i].ep, evs[i].dir,
			    evs[i].len, evs[i].status,
			    (unsigned long)(uintptr_t)evs[i].be);
	}
#endif
}
#endif /* WIFI_BACKEND_CHERRYUSB && WIFI_STALLSNAP */

#if WIFI_FATAL_WITNESS && WIFI_BACKEND_CHERRYUSB && WIFI_URBPROBE
extern void uart_early_puts(const char *s);
extern void uart_early_put_hex32(uint32_t v);

/*
 * The direct backend's fault witness: the CHU fatal was a KPI list poison in
 * usb_unanchor_urb/__list_del.  Print the slot table (lock-free, no be
 * dereference) and the newest URB transitions through the raw polled UART.
 */
void
board_fatal_witness(void)
{
	struct lkpi_chu_slot_row rows[CONFIG_LKPI_USB_CHERRYUSB_SLOTS];
	struct lkpi_chu_urb_ev evs[16];
	unsigned int i, n;

	uart_early_puts("wifi-tput: fwc slots\n");
	n = (unsigned int)lkpi_chu_slot_rows_raw(rows,
	    CONFIG_LKPI_USB_CHERRYUSB_SLOTS);
	for (i = 0u; i < n; i++) {
		uart_early_puts("wifi-tput: fwc slot=");
		uart_early_put_hex32(rows[i].slot);
		uart_early_puts(" use=");
		uart_early_put_hex32((uint32_t)rows[i].in_use);
		uart_early_puts(" dl=");
		uart_early_put_hex32((uint32_t)rows[i].delivered);
		uart_early_puts(" kil=");
		uart_early_put_hex32((uint32_t)rows[i].kill_in_flight);
		uart_early_puts(" in=");
		uart_early_put_hex32((uint32_t)rows[i].is_in);
		uart_early_puts(" len=");
		uart_early_put_hex32(rows[i].user_len);
		uart_early_puts(" be=");
		uart_early_put_hex32((uint32_t)(uintptr_t)rows[i].be);
		uart_early_puts("\n");
	}
	n = (unsigned int)lkpi_chu_urb_ev_dump(evs, 16);
	uart_early_puts("wifi-tput: fwc ev n=");
	uart_early_put_hex32(n);
	uart_early_puts("\n");
	for (i = 0u; i < n; i++) {
		uart_early_puts("wifi-tput: fwc ev s=");
		uart_early_put_hex32(evs[i].seq);
		uart_early_puts(" k=");
		uart_early_put_hex32(evs[i].kind);
		uart_early_puts(" sl=");
		uart_early_put_hex32(evs[i].slot);
		uart_early_puts(" ep=");
		uart_early_put_hex32(evs[i].ep);
		uart_early_puts(" d=");
		uart_early_put_hex32(evs[i].dir);
		uart_early_puts(" l=");
		uart_early_put_hex32(evs[i].len);
		uart_early_puts(" st=");
		uart_early_put_hex32((uint32_t)evs[i].status);
		uart_early_puts(" be=");
		uart_early_put_hex32((uint32_t)(uintptr_t)evs[i].be);
		uart_early_puts("\n");
	}
	{
		struct lkpi_usb_mem_stats ms;

		lkpi_usb_mem_stats_get(&ms);
		uart_early_puts("wifi-tput: fwc mem alloc=");
		uart_early_put_hex32(ms.n_urb_alloc);
		uart_early_puts(" free=");
		uart_early_put_hex32(ms.n_urb_free);
		uart_early_puts(" fail=");
		uart_early_put_hex32(ms.alloc_fail);
		uart_early_puts(" dbl=");
		uart_early_put_hex32(ms.double_free);
		uart_early_puts(" stray=");
		uart_early_put_hex32(ms.stray_free);
		uart_early_puts(" uaf=");
		uart_early_put_hex32(ms.uaf_write);
		uart_early_puts(" witness=");
		uart_early_put_hex32((uint32_t)(uintptr_t)
		    lkpi_usb_mem_first_witness());
		uart_early_puts("\n");
	}
}
#endif /* WIFI_FATAL_WITNESS && WIFI_BACKEND_CHERRYUSB && WIFI_URBPROBE */

#if WIFI_STALLSNAP
/*
 * When the case's own stall detector says the downlink window is stalled,
 * print the engine's per-endpoint handoff bookkeeping and ask the BSP for the
 * controller's own view (armed TD, endpoint context, event ring, interrupt
 * bits).  No register is written and no transfer is touched; the witness only
 * reads.
 *
 * The trigger is the detector's state, not a second heuristic.  The F7c arm
 * armed on "usb_in stopped advancing while an IN urb was armed"; the F9 probe
 * boots stalled in the opposite shape (USB bytes kept arriving while the
 * wireless seam did not deliver frames), so that gate never fired and the
 * seam_stuck stalls got no endpoint or controller view (2026-12-11,
 * boot-soak-probe1).  At most three snapshots per stall, at 2 / 4 / 8 s of
 * continuous stall; a recovery restarts the dwell and the budget.
 *
 * The budget reset branch below is dead unless the tick is called while NOT
 * in a stall: the F9 code called it only under `if (st.in_stall)`, so after
 * a phase's first stall snap_shots stayed at 1 and the 186 s / 311 s / 341 s
 * stalls got no endpoint, controller or ledger view at all (the serial log
 * has exactly one `stall snap phase=1` line for that boot).  The tick is
 * now called on every 1 s sample with the detector's state.
 */
static const unsigned snap_at_ms[3] = { 2000u, 4000u, 8000u };

static unsigned snap_phase;
static unsigned snap_shots;
/* F10: the full witness (slot rows, sched rows, 16 ledger rows, controller
 * dump) is ~70 console lines.  Printing that for every stall made the
 * instrument the dominant event: the first I1c boot measured 31 stalls /
 * 3.28 Mbit/s against F9's 5 stalls / 37 Mbit/s, i.e. the observer changed
 * the object.  The phase gets two full dumps (the first stalls, where the
 * mechanism lives) and thereafter one token line per stall. */
static unsigned witness_full_left;
static unsigned stop_probe_phase = 0xFFFFFFFFu;

static void
stallsnap_dump(unsigned phase, unsigned at_ms, unsigned parked_ms,
    const struct tput_sample *b, struct tput_stall *st, int full)
{
	struct lkpi_usb_ep_stats ep;
	unsigned int i;

#if !WIFI_BACKEND_CHERRYUSB
	/* The three-view adjudication first: the token is what the phase census
	 * reports as the stall's frontier (F9 printed seam_stuck instead, which
	 * was the aggregate-completion rule's artifact). */
	witness_print(phase, at_ms, full);
	st->frontier = g_witness_token;
#else
	witness_print_chu(phase, at_ms, full);
	st->frontier = g_witness_token_chu;
#endif
	usb_console_line("wifi-tput: stall snap phase=%u at_ms=%u "
	    "parked_ms=%u usb_in=%lu seam_rx=%lu tcp_recv=%lu active_in=%lu "
	    "eng=%lu/%lu irq=%lu timer_fail=%lu hb=%lu drain=%u",
	    phase, at_ms, parked_ms, b->usb_in, b->seam_rx, b->tcp_recv,
	    b->usb_active_in, b->eng_in_flight, b->eng_qlen, b->irq,
	    b->timer_fail, b->timer_hb, lkpi_usb_drain_state());
	if (full == 0)
		return;
	for (i = 0u; i < lkpi_usb_ep_count(); i++) {
		if (lkpi_usb_ep_stats_get(i, &ep) != 0)
			continue;
		if (ep.enqueued == 0u && ep.in_flight == 0u && ep.qlen == 0u)
			continue;
		usb_console_line("wifi-tput: stall snap ep i=%u addr=%02x "
		    "qlen=%u inflight=%u parked=%u done=%u/%u enq=%u "
		    "kicks=%u comp=%u parks=%u res=%u err=%u rec=%u "
		    "idle=%u last_in_len=%u words=%08x %08x %08x %08x",
		    ep.index, ep.ep_addr, ep.qlen, ep.in_flight, ep.parked,
		    ep.done_pending, ep.done_listed, ep.enqueued, ep.kicks,
		    ep.completions, ep.parks, ep.resumes, ep.errors,
		    ep.recovered, ep.idle_kicked, ep.last_in_len,
		    ep.last_in_words[0], ep.last_in_words[1],
		    ep.last_in_words[2], ep.last_in_words[3]);
	}
#if !defined(CONFIG_WIFI_CHIP_8821C)
	/* Both backends drive the same BSP xHCI controller; the controller's
	 * rings/context are the one view the engine cannot see, so the stall
	 * snapshot asks the BSP for it on the libusb arm too.  Read-only:
	 * usbh_xhci_stall_dump() writes no register.  EHCI (8821CU) has no
	 * xHCI ring/context to ask for. */
	usb_console_line("wifi-tput: stall snap xhci phase=%u", phase);
	usb_board_xhci_stall_dump(WIFI_STA_BUS);
#endif
#if WIFI_STOPPROBE
#if !defined(CONFIG_WIFI_CHIP_8821C)
	/* One active probe per phase, after the passive witness (the stop writes
	 * a controller command and aborts the armed TD, so it must not run before
	 * the read-only view).  Two independent witnesses then agree or not:
	 * event after the stop = the TD WAS fetched (device not draining);
	 * silence = the TD never reached the fetch stage (port/doorbell side). */
	if ((snap_shots == 2u) && (stop_probe_phase != phase)) {
		stop_probe_phase = phase;
		usb_console_line("wifi-tput: stop probe phase=%u at_ms=%u", phase,
		    at_ms);
		usb_board_xhci_stop_probe(WIFI_STA_BUS);
	}
#endif
#endif
}

static void
stallsnap_tick(unsigned phase, int kind, unsigned at_ms, unsigned stalled_ms,
    const struct tput_sample *b, struct tput_stall *st)
{
	if (phase != snap_phase) {
		snap_phase = phase;
		snap_shots = 0u;
		witness_full_left = 2u;
	}
	if (kind != TPUT_DOWN)
		return;
	if (stalled_ms <= 1000u) {
		snap_shots = 0u;	/* the stall ended: rearm the budget */
		return;
	}
	while (snap_shots < 3u && stalled_ms >= snap_at_ms[snap_shots]) {
		snap_shots++;
		stallsnap_dump(phase, at_ms, stalled_ms, b, st,
		    witness_full_left != 0u);
		if (witness_full_left != 0u)
			witness_full_left--;
	}
}
#endif /* WIFI_STALLSNAP */

/* --- one phase ------------------------------------------------------------ */

static int
run_phase(unsigned n, const struct tput_phase *ph)
{
	const char *role = ph->kind == TPUT_DOWN ? "server" : "client";
	struct lkpinetif_tcp_report rep;
	struct tput_sample before, prev, cur;
	struct tput_stall st;
	unsigned waited = 0u, since_sample = 0u, cap;

	memset(&rep, 0, sizeof(rep));
	memset(&st, 0, sizeof(st));
	st.frontier = "ok";

	if (ph->kind == TPUT_DOWN) {
		/* Arm the listener BEFORE the begin anchor.  The harness starts
		 * the peer on that anchor; arming after it left the AP's first
		 * connect without a listener (D3/F2 phase 1 = 0 bytes with the
		 * peer already connected).  Instrument fix only; the data path
		 * is unchanged. */
		if (lkpinetif_tcp_down_window_arm(ph->port) != 0) {
			usb_console_line("wifi-tput: phase %u done ok=0", n);
			return -1;
		}
		sample_take(&before);
		print_skbq(n, "before");
		usb_console_line("wifi-tput: phase %u begin proto=tcp role=%s "
		    "port=%u window_ms=%u arm_ms=%u name=%s", n, role, ph->port,
		    ph->window_ms, ph->arm_ms, ph->name);
	} else {
		usb_console_line("wifi-tput: phase %u begin proto=tcp role=%s "
		    "port=%u window_ms=%u arm_ms=%u name=%s", n, role, ph->port,
		    ph->window_ms, ph->arm_ms, ph->name);
		delay_ms(ph->arm_ms);
		/* the transition has had its settle time: this is the pool
		 * state the uplink window starts from */
		sample_take(&before);
		print_skbq(n, "armed");
		if (lkpinetif_tcp_up_window_start(WIFI_STA_GW, ph->port) != 0) {
			usb_console_line("wifi-tput: phase %u done ok=0", n);
			return -1;
		}
	}

	prev = before;
	cap = ph->window_ms + (ph->kind == TPUT_DOWN ?
	    TPUT_DOWN_REPORT_GRACE_MS : TPUT_ARM_MAX_MS);
	while (waited < cap) {
		int done;

		(void)osDelay(50u);
		waited += 50u;
		since_sample += 50u;
		done = ph->kind == TPUT_DOWN ?
		    lkpinetif_tcp_down_window_poll(ph->port, &rep) :
		    lkpinetif_tcp_up_window_poll(&rep);
		if (done == 0)
			break;
		if (since_sample >= 1000u) {
			since_sample = 0u;
			sample_take(&cur);
			/* The stall is a property of the measured window.  After
			 * window_ms the case is only waiting for the session's
			 * report (the downlink grace can be 45 s), and the peer's
			 * last byte has already been sent: counting that quiet tail
			 * as a stall would put one on every clean window. */
			if (waited <= ph->window_ms) {
				stall_note(n, &st, ph->kind, &prev, &cur, waited);
#if WIFI_STALLSNAP
				/* always, not only in_stall: the tick's reset branch is what
				 * re-arms the per-stall snapshot budget. */
				stallsnap_tick(n, ph->kind, waited,
				    st.stalled_ms, &cur, &st);
#endif
			}
			skb_hold_tick(n, waited);
			prev = cur;
		}
#if WIFI_TCPOBS
		/* The phase-boundary snapshot runs after the PCB has been
		 * closed, so it always reports valid=0.  Sample the live
		 * sender during an uplink window as well: cwnd/snd_wnd/nrtx
		 * says whether the wall is loss, ACK clock or the TX path. */
		if (ph->kind == TPUT_UP && waited <= ph->window_ms &&
		    waited != 0u && (waited % 5000u) == 0u)
			tcp_state_print(n);
#endif
	}
	stall_close(n, &st, waited);
	sample_take(&cur);
	print_skbq(n, "end");

	usb_console_line("wifi-tput: phase %u report bytes=%lu ms=%u "
	    "kbit=%u type=%d", n, rep.bytes, rep.ms, rep.kbit,
	    rep.done != 0 ? rep.type : -1);
	print_census(n, &before, &cur, &st);
	print_station_rates(n);
	usb_console_line("wifi-tput: phase %u done ok=%d", n,
	    rep.done != 0 ? 1 : 0);
	return rep.done != 0 ? 0 : -1;
}

/* --- CPU scenario --------------------------------------------------------- */

/* PMCCNTR_EL0 is the only cycle counter that tracks the core clock; it is off
 * at reset.  It stops while the core is clock-gated, so the value is only used
 * inside a pure busy spin (the network image's E0_cpu measurement, precedence
 * fdceccb9).  The SCMI readback reports the request, not the delivery; the
 * cycle counter is the measured number. */
static int g_pmccntr_ok;

static inline uint64_t
read_pmccntr(void)
{
	uint64_t v;

	__asm__ volatile("mrs %0, pmccntr_el0" : "=r"(v));
	return v;
}

static void
pmccntr_init(void)
{
	uint64_t v = 0u;

	__asm__ volatile("mrs %0, pmcr_el0" : "=r"(v));
	v |= (1ull << 0) | (1ull << 2) | (1ull << 6);
	__asm__ volatile("msr pmcr_el0, %0" : : "r"(v));
	__asm__ volatile("msr pmcntenset_el0, %0" : : "r"(1ull << 31));
	__asm__ volatile("isb");
	__asm__ volatile("mrs %0, pmcr_el0" : "=r"(v));
	g_pmccntr_ok = ((v & 1ull) != 0ull) ? 1 : 0;
}

static uint32_t
spin_mhz_x100(uint32_t ms)
{
	uint64_t t0, want, c0, t1, c1, hz;

	if (!g_pmccntr_ok || gtimer_freq_get() == 0u)
		return 0u;
	t0 = gtimer_count_get();
	want = ((uint64_t)gtimer_freq_get() * ms) / 1000u;
	c0 = read_pmccntr();
	while ((gtimer_count_get() - t0) < want) {
	}
	t1 = gtimer_count_get();
	c1 = read_pmccntr();
	if (t1 == t0)
		return 0u;
	hz = ((c1 - c0) * (uint64_t)gtimer_freq_get()) / (t1 - t0);
	return (uint32_t)((hz * 100u) / 1000000u);
}

/* Ask the firmware for the arm's clock and report the three numbers: the boot
 * OPP, the SCMI readback and the cycle-counter measurement.  A nonzero request
 * that the firmware refuses (or a measured clock below the floor) fails the
 * arm; the boot-OPP arm only records the numbers. */
static int
wifi_cpu_setup(void)
{
	uint32_t boot_hz, readback_hz, mhz_x100;
	int probe, set_ret = -1, pass;

	pmccntr_init();
	probe = cpu_freq_probe();
	boot_hz = cpu_freq_get_hz();
	if (WIFI_CPU_HZ != 0u)
		set_ret = cpu_freq_set_hz(WIFI_CPU_HZ);
	readback_hz = cpu_freq_get_hz();
	mhz_x100 = spin_mhz_x100(WIFI_CPU_SPIN_MS);
	pass = readback_hz != 0u;
	if (WIFI_CPU_HZ != 0u &&
	    (set_ret != 0 || mhz_x100 < WIFI_CPU_MIN_MHZ_X100))
		pass = 0;
	usb_console_line("wifi-tput: cpu boot_hz=%u req_hz=%u "
	    "readback_hz=%u mhz_x100=%u probe=%d set=%d pass=%d",
	    boot_hz, (unsigned)WIFI_CPU_HZ, readback_hz, mhz_x100,
	    probe, set_ret, pass);
	return pass ? 0 : -1;
}


/* --- runner --------------------------------------------------------------- */

static void
park(void)
{
	for (;;)
		(void)osDelay(1000u);
}

static void
runner(void *arg)
{
	struct lkpinetif_ping_report ping;
	struct tput_sample end;
#if WIFI_PINGSOAK == 0
	unsigned i;
#endif
	int ok = 1;

	(void)arg;
	uart_early_puts("wifi-tput: boot\n");
	usb_console_line("wifi-tput: boot pool=%d/%d/%d soak=%d ladder=%d "
	    "skbq=%d usbpoll=%d usbrecover=%d freeze=%d geochk=%d "
	    "seam=%d skbhold=%d stab=%d stallsnap=%d urblebger=%d "
	    "stopprobe=%d schedobs=%d urbprobe=%d pingsoak=%d "
	    "usbinflight=%d bite=%d air=%d ba=%d tcpo=%d mon=%d cpu_hz=%u",
	    CONFIG_LKPI_SKB_POOL_NUM, CONFIG_LKPI_SKB_DATA_POOL_NUM,
	    CONFIG_LKPI_SKB_HEAP_HDR_MAX, WIFI_TPUT_SOAK, WIFI_TPUT_LADDER,
	    TPUT_SKBQ_ARM, WIFI_USBPOLL, WIFI_USBRECOVER, WIFI_FREEZE,
	    WIFI_GEOCHK, WIFI_SEAM, WIFI_SKBHOLD, WIFI_STAB,
	    WIFI_STALLSNAP, WIFI_URBLEDGER, WIFI_STOPPROBE, WIFI_SCHEDOBS, WIFI_URBPROBE,
	    WIFI_PINGSOAK, WIFI_USBINFLIGHT, WIFI_BITE, WIFI_AIR,
	    WIFI_BA, WIFI_TCPOBS, WIFI_MON, (unsigned)WIFI_CPU_HZ);

	/* The CPU scenario is part of the measurement identity: record what the
	 * firmware delivered before any radio/stack work can hide it. */
	if (wifi_cpu_setup() != 0) {
		usb_console_line("wifi-tput: END ok=0 reason=cpu");
		park();
	}

	if (wifi_sta_attach("wifi-tput") != 0) {
		usb_console_line("wifi-tput: END ok=0 reason=attach");
		park();
	}
	if (wifi_sta_netif_up("wifi-tput") != 0) {
		usb_console_line("wifi-tput: END ok=0 reason=netif");
		park();
	}
#if WIFI_USBRECOVER_LATE && !WIFI_BACKEND_CHERRYUSB
	/*
	 * The forced-kill control: join is done, so the watchdog can no longer
	 * cancel the handshake's receive urbs; from here on it cancels a
	 * receive urb that stays armed past the recovery window, which is the
	 * kill+deliver handoff the ADR-0008 residual lives on.
	 */
	if (lkpi_usb_libusb_recover_late_enable(1) == 0)
		usb_console_line("wifi-tput: late recover arm on");
	else
		usb_console_line("wifi-tput: late recover arm unavailable");
#endif
#if WIFI_FREEZE
	/* The independent witness starts before the load so its line is the
	 * system-level liveness reference for every phase.  It is part of the
	 * probe arm, not of the delivery image. */
	freeze_witness_start();
#endif
	/* Warm the ARP path the peer's iperf client will use; this is not a
	 * verdict. */
	if (wifi_sta_ping("wifi-tput", 10u, 56u, 1000u, &ping) != 0 ||
	    ping.rx != 10u) {
		usb_console_line("wifi-tput: END ok=0 reason=ping");
		park();
	}
	hb_start();
#if WIFI_MON
	{
		/* The monitor formats two long counter lines through newlib's
		 * vsnprintf every 2 s for the whole boot, and an interrupt may
		 * land mid-format.  8 KiB left too little margin: a soak boot
		 * died inside _svfprintf_r with a corrupted va_list after ~3
		 * minutes of downlink (F8 soak boot1, 2026-12-11). */
		const osThreadAttr_t mon_attr = {
			.name = "tput-mon",
			.priority = osPriorityNormal,
			.stack_size = 16384u,
		};

		(void)osThreadNew(monitor_task, NULL, &mon_attr);
	}
#endif
#if WIFI_TCPOBS
	{
		const osThreadAttr_t rtt_attr = {
			.name = "tput-rtt",
			.priority = osPriorityLow,
			.stack_size = 4096u,
		};

		(void)osThreadNew(rtt_probe_task, NULL, &rtt_attr);
	}
#endif
#if WIFI_FREEZE
	/* The raw-priority sampler starts after the monitor so its first
	 * heartbeat already has a live monitor counter to compare against. */
	if (freeze_probe_start() != 0)
		usb_console_line("PROBE start failed");
#endif
#if WIFI_PINGSOAK > 0
	if (ping_soak_run() != 0)
		ok = 0;
#else
	for (i = 0u; i < sizeof(g_phases) / sizeof(g_phases[0]); i++) {
		/* A downlink phase that follows an uplink phase must re-arm the
		 * station's TX BA: the teardown before that uplink phase left
		 * the AP's TID-0 session off, and the first downlink's session
		 * (armed by wifi_sta_netif_up) is gone.  The settle is before
		 * the listener/begin anchor, so it is not part of the window. */
#if !defined(CONFIG_CASE_TPUT_UP_BA)
		if (g_phases[i].kind == TPUT_DOWN && i > 0u &&
		    g_phases[i - 1u].kind == TPUT_UP) {
			wifi_sta_ba_start("wifi-tput");
			usb_console_line("wifi-tput: ba rearm phase=%u "
			    "settle_ms=%u", i + 1u,
			    TPUT_BA_REARM_SETTLE_MS);
			delay_ms(TPUT_BA_REARM_SETTLE_MS);
		}
#endif
		if (run_phase(i + 1u, &g_phases[i]) != 0)
			ok = 0;
		/* The uplink phase runs without TX BA: with the sessions left on,
		 * the 2026-12-13 t2-air round measured 2/2 up-phase tx_stuck and
		 * this round's n5 reproduced it (75 s / 140 s).  The case owns its
		 * phase policy; the teardown call itself is in wifi_sta. */
#if !defined(CONFIG_CASE_TPUT_UP_BA)
		if (g_phases[i].kind == TPUT_DOWN &&
		    i + 1u < sizeof(g_phases) / sizeof(g_phases[0]) &&
		    g_phases[i + 1u].kind == TPUT_UP)
			wifi_sta_ba_stop("wifi-tput");
#endif
	}
#endif

	sample_take(&end);
	usb_console_line("wifi-tput: final pool skb=%lu/%lu data=%lu/%lu "
	    "fail=%lu/%lu/%lu heap=%lu/%lu timer_fail=%lu giveup=%lu "
	    "recovered=%lu", end.pool_skb, end.pool_high_skb,
	    end.pool_data, end.pool_high_data, end.fail_hdr, end.fail_small,
	    end.fail_large, end.heap_live, end.heap_cap, end.timer_fail,
	    end.rec_giveup, end.usb_recovered);
#if !WIFI_BACKEND_CHERRYUSB
	print_lat();
#endif
	usb_console_line("wifi-tput: END ok=%d reason=%s", ok,
	    ok != 0 ? "phases" : "phase");
	park();
}

int
main(void)
{
	const osThreadAttr_t attr = {
		.name = "wifi-tput",
		.priority = osPriorityNormal,
		.stack_size = 65536u,
	};

	uart_early_init();
	uart_early_puts("wifi-tput: boot\n");
	if (osKernelInitialize() != osOK)
		for (;;) { }

	/* create the console line mutex before any task can print */
	console_line_init();
	if (osThreadNew(runner, NULL, &attr) == NULL)
		for (;;) { }
	if (osKernelStart() != osOK)
		for (;;) { }
	for (;;) { }
}
