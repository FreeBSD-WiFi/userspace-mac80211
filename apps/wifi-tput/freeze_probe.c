/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    freeze_probe.c
 * @brief   The 2026-12-10 freeze probe: an independent witness task, a
 *          raw-priority CNTP/PPI-30 sampler, and the stall snapshots that
 *          turn a silent whole-machine stop into a named state.
 *
 * Why two observers:
 *   - tput-wit (priority 55) does nothing but increment a counter and write
 *     one polled-UART line every 2 s.  It takes no lock, allocates nothing,
 *     and never calls a stats function.  Its stop is system-level (tick/PMR/
 *     DAIF/fault/scheduler-suspended); the old tput-mon at Normal(24) takes
 *     pool/engine/timer locks and is therefore a data-path observer, not a
 *     witness.
 *   - the PPI30 sampler runs above configMAX_API_CALL_INTERRUPT_PRIORITY
 *     (raw 0x60 vs PMR 0xd0), so it still runs inside a FreeRTOS PMR critical
 *     section.  It therefore sees "tick stopped + nest>0 + pmr=0xd0" that a
 *     lower-priority interrupt could never report.  It cannot run inside a
 *     DAIF-off osCriticalEnter() section; that residual case is the hardware
 *     watchdog/second-core arm, and the last heartbeat is the boundary.
 *
 * The probe may not call FreeRTOS: its priority is above the API ceiling, so
 * xTaskGetTickCountFromISR()/vTaskDelay() would assert.  It reads the tick
 * hook's own counter, the witness/monitor heartbeats, the FreeRTOS nesting
 * word, ICC_PMR_EL1, ELR_EL1 and the task name through freeze_rtos.h only.
 *
 * Anchors:
 *   PROBE armed intid=30 prio=0x60 en=1 reload=...
 *   PROBE hb n=... tick=... wit=... mon=... hb=... task=... nest=... pmr=...
 *   FREEZE <class> ...                          (one snapshot, then <=1/5 s)
 *   FREEZE pc ...                               (the last 8 sampled ELRs)
 *   WIT alive n=...
 */

#include <stdint.h>

#include "os/cmsis2/cmsis2.h"

#include "board_conf.h"
#include "generic_timer.h"
#include "gicv3.h"
#include "uart.h"
#include "arch_asm.h"
#include "freeze_probe.h"
#include "freeze_rtos.h"

void usb_console_line(const char *fmt, ...);

/* defined in main.c */
extern volatile uint32_t g_mon_beat;
extern volatile unsigned long g_hb_fires;
/* defined in skb_geo_probe.c (always compiled for wifi-tput) */
extern volatile uint32_t g_geo_bad;

volatile uint32_t g_wit_beat;

/*
 * Scheduler witness (WIFI_SCHEDOBS, F10): the 100 Hz PPI sampler records
 * *which task* is current every tick while the throughput case is inside a
 * detected stall.  The stall tokens can say the engine holds the receive
 * urb and the controller has not produced a completion; they cannot say
 * whether the drain thread was ever scheduled during those 6-11 s.  The F10
 * L1 Linux run starved its userspace iperf server for 7 s while the data
 * plane kept flowing, so "the receive path is fine, the process was not
 * scheduled" is a shape this line must be able to tell from "the endpoint
 * has no completion".  Reads only scheduler state; no FreeRTOS API call
 * (the sampler is above the API ceiling).
 */
#ifndef WIFI_SCHEDOBS
#define WIFI_SCHEDOBS	0
#endif
#if WIFI_SCHEDOBS
#include "schedobs.h"
static struct schedobs_row schedobs[SCHEDOBS_SLOTS];
static volatile uint32_t schedobs_other;
static volatile uint32_t schedobs_on;
static volatile uint32_t schedobs_total;

static void
schedobs_sample(void)
{
	const char *name;
	uint32_t i;

	if (schedobs_on == 0u)
		return;
	name = freeze_task_name();
	schedobs_total++;
	for (i = 0u; i < SCHEDOBS_SLOTS; i++) {
		if (schedobs[i].name == name) {
			schedobs[i].n++;
			return;
		}
		if (schedobs[i].name == NULL) {
			schedobs[i].name = name;
			schedobs[i].n = 1u;
			return;
		}
	}
	schedobs_other++;
}

void
schedobs_start(void)
{
	uint32_t i;

	schedobs_on = 0u;
	for (i = 0u; i < SCHEDOBS_SLOTS; i++) {
		schedobs[i].name = NULL;
		schedobs[i].n = 0u;
	}
	schedobs_other = 0u;
	schedobs_total = 0u;
	schedobs_on = 1u;
}

void
schedobs_stop(void)
{
	schedobs_on = 0u;
}

unsigned int
schedobs_dump(struct schedobs_row *out, unsigned int max)
{
	unsigned int i, n = 0u;

	if (out == NULL)
		return 0u;
	for (i = 0u; i < SCHEDOBS_SLOTS && n < max; i++) {
		if (schedobs[i].name == NULL || schedobs[i].n == 0u)
			continue;
		out[n].name = schedobs[i].name;
		out[n].n = schedobs[i].n;
		n++;
	}
	return n;
}

unsigned int
schedobs_other_count(void)
{
	return (unsigned int)schedobs_other;
}

unsigned int
schedobs_total_count(void)
{
	return (unsigned int)schedobs_total;
}
#endif /* WIFI_SCHEDOBS */

#define PROBE_HZ		100u
#define PROBE_GRACE		300u	/* 3 s: let the monitor/witness start */
#define PROBE_HB_FIRES		1000u	/* 10 s */
#define PROBE_TICK_STALL	200u	/* 2 s without a tick */
#define PROBE_WIT_STALL		400u	/* 4 s without a witness line */
#define PROBE_MON_STALL		400u
#define PROBE_HB_STALL		400u
#define PROBE_SCHED_STALL	100u	/* 1 s suspended */
#define PROBE_CRIT_STALL	100u	/* 1 s with a FreeRTOS nesting > 0 */
#define PROBE_REPEAT_FIRES	500u	/* re-report a persisting class <= 1/5 s */

static uint32_t probe_reload;
static volatile uint32_t probe_n;

static uint32_t last_tick, last_wit, last_mon, last_hb;
static uint32_t tick_stall, wit_stall, mon_stall, hb_stall;
static uint32_t sched_stall, crit_stall;
static uint32_t tick_reported, wit_reported, mon_reported, hb_reported;
static uint32_t sched_reported, crit_reported;

static uint32_t pc_ring[8];
static uint32_t pc_head;

/* ------------------------------------------------------------------ */
/* the independent witness                                             */
/* ------------------------------------------------------------------ */

/* The highest application priority (55).  Above Tmr Svc (49) and the KPI
 * receive thread (48): a task that monopolizes either cannot starve it.  If
 * it stops, the scheduler/tick/IRQ path stopped, not a data-path lock. */
static void
witness_task(void *arg)
{
	(void)arg;
	for (;;) {
		g_wit_beat++;
		uart_early_puts("WIT alive n=");
		uart_early_put_hex32(g_wit_beat);
		uart_early_puts("\n");
		(void)osDelay(2000u);
	}
}

void
freeze_witness_start(void)
{
	const osThreadAttr_t attr = {
		.name = "tput-wit",
		.priority = osPriorityRealtime7,
		.stack_size = 4096u,
	};

	if (osThreadNew(witness_task, NULL, &attr) == NULL)
		usb_console_line("WIT FAIL");
}

/* ------------------------------------------------------------------ */
/* the raw-priority sampler                                            */
/* ------------------------------------------------------------------ */

static void
probe_report(const char *why, uint32_t pc, uint32_t nest, uint64_t pmr,
    uint32_t sched, int with_ring)
{
	usb_console_line("FREEZE %s n=%lu tick=%lu wit=%lu mon=%lu hb=%lu "
	    "task=%s nest=%lu pmr=0x%lx sched=%lu pc=0x%lx",
	    why, (unsigned long)probe_n,
	    (unsigned long)g_freeze_tick_hb, (unsigned long)g_wit_beat,
	    (unsigned long)g_mon_beat, (unsigned long)g_hb_fires,
	    freeze_task_name(), (unsigned long)nest, (unsigned long)pmr,
	    (unsigned long)sched, (unsigned long)pc);
	/* The PC ring is the expensive second line.  Print it only for the
	 * system-level classes; a data-observer stall (monitor/timer daemon)
	 * is diagnosed by its single line and must not mask the xHCI line for
	 * a second console write. */
	if (!with_ring)
		return;
	usb_console_line("FREEZE pc ring %lx %lx %lx %lx %lx %lx %lx %lx",
	    (unsigned long)pc_ring[(pc_head + 0u) & 7u],
	    (unsigned long)pc_ring[(pc_head + 1u) & 7u],
	    (unsigned long)pc_ring[(pc_head + 2u) & 7u],
	    (unsigned long)pc_ring[(pc_head + 3u) & 7u],
	    (unsigned long)pc_ring[(pc_head + 4u) & 7u],
	    (unsigned long)pc_ring[(pc_head + 5u) & 7u],
	    (unsigned long)pc_ring[(pc_head + 6u) & 7u],
	    (unsigned long)pc_ring[(pc_head + 7u) & 7u]);
}

static void
probe_irq(void *arg)
{
	uint64_t elr64;
	uint64_t pmr;
	uint32_t pc;
	uint32_t tick, wit, mon, hb;
	uint32_t nest;
	uint32_t sched;

	(void)arg;

	/* Level-sensitive line: re-arming clears it.  Do it first so a
	 * long print below can never look like a missed interrupt. */
	gtimer_ptimer_tval_set(probe_reload);

	ARCH_MRS(elr_el1, elr64);
	pc = (uint32_t)elr64;
	pc_ring[pc_head++ & 7u] = pc;

	probe_n++;
#if WIFI_SCHEDOBS
	schedobs_sample();
#endif
	tick = g_freeze_tick_hb;
	wit = g_wit_beat;
	mon = g_mon_beat;
	hb = (uint32_t)g_hb_fires;
	nest = (uint32_t)freeze_crit_nest();
	ARCH_MRS(s3_0_c4_c6_0, pmr);
	sched = (uint32_t)freeze_sched_state();

	if (probe_n > PROBE_GRACE) {
		if (tick != last_tick) {
			last_tick = tick;
			tick_stall = 0;
		} else {
			tick_stall++;
		}
		if (wit != last_wit) {
			last_wit = wit;
			wit_stall = 0;
		} else {
			wit_stall++;
		}
		if (mon != last_mon) {
			last_mon = mon;
			mon_stall = 0;
		} else {
			mon_stall++;
		}
		if (hb != last_hb) {
			last_hb = hb;
			hb_stall = 0;
		} else {
			hb_stall++;
		}
		if (sched == 0u)	/* taskSCHEDULER_SUSPENDED */
			sched_stall++;
		else
			sched_stall = 0;
		if (nest > 0u)
			crit_stall++;
		else
			crit_stall = 0;
	}

	if (tick_stall >= PROBE_TICK_STALL &&
	    (tick_reported == 0u ||
	     probe_n - tick_reported >= PROBE_REPEAT_FIRES)) {
		probe_report("tick-stalled", pc, nest, pmr, sched, 1);
		tick_reported = probe_n;
	} else if (tick_stall == 0u) {
		tick_reported = 0u;
	}

	if (wit_stall >= PROBE_WIT_STALL &&
	    (wit_reported == 0u ||
	     probe_n - wit_reported >= PROBE_REPEAT_FIRES)) {
		probe_report("witness-starved", pc, nest, pmr, sched, 1);
		wit_reported = probe_n;
	} else if (wit_stall == 0u) {
		wit_reported = 0u;
	}

	if (mon_stall >= PROBE_MON_STALL &&
	    (mon_reported == 0u ||
	     probe_n - mon_reported >= PROBE_REPEAT_FIRES)) {
		probe_report("monitor-stale", pc, nest, pmr, sched, 0);
		mon_reported = probe_n;
	} else if (mon_stall == 0u) {
		mon_reported = 0u;
	}

	if (hb_stall >= PROBE_HB_STALL &&
	    (hb_reported == 0u ||
	     probe_n - hb_reported >= PROBE_REPEAT_FIRES)) {
		probe_report("timer-daemon-stalled", pc, nest, pmr, sched, 0);
		hb_reported = probe_n;
	} else if (hb_stall == 0u) {
		hb_reported = 0u;
	}

	if (sched_stall >= PROBE_SCHED_STALL &&
	    (sched_reported == 0u ||
	     probe_n - sched_reported >= PROBE_REPEAT_FIRES)) {
		probe_report("scheduler-suspended", pc, nest, pmr, sched, 1);
		sched_reported = probe_n;
	} else if (sched_stall == 0u) {
		sched_reported = 0u;
	}

	if (crit_stall >= PROBE_CRIT_STALL &&
	    (crit_reported == 0u ||
	     probe_n - crit_reported >= PROBE_REPEAT_FIRES)) {
		probe_report("rtos-crit", pc, nest, pmr, sched, 1);
		crit_reported = probe_n;
	} else if (crit_stall == 0u) {
		crit_reported = 0u;
	}

	/* No periodic print from this ISR: the 0x60 handler is above the xHCI
	 * line (0xd0), so a long console write here masks USB completion for
	 * its duration.  The first F3 boot proved the point the hard way - a
	 * false "scheduler-suspended" every 5 s (the enum-order bug above)
	 * printed from this ISR while the RX path was starting, and the USB
	 * IN path stopped at the same 5 s.  Liveness is reported by the
	 * monitor's PROBE hb / watch lines from task context instead. */
}

int
freeze_probe_start(void)
{
	uint32_t freq = gtimer_freq_get();

	if (freq == 0u) {
		usb_console_line("PROBE FAIL cntfrq=0");
		return -1;
	}
	probe_reload = freq / PROBE_HZ;
	if (probe_reload == 0u) {
		usb_console_line("PROBE FAIL reload=0");
		return -1;
	}
	if (irq_register(BOARD_TICK_MON_INTID, probe_irq, 0) != 0) {
		usb_console_line("PROBE FAIL irq_register");
		return -1;
	}
	(void)irq_set_mode_level(BOARD_TICK_MON_INTID);
	(void)irq_set_priority(BOARD_TICK_MON_INTID,
	    BOARD_TICK_MON_PRIORITY_RAW);
	(void)irq_clear_pending(BOARD_TICK_MON_INTID);
	if (irq_enable(BOARD_TICK_MON_INTID) != 0) {
		usb_console_line("PROBE FAIL irq_enable");
		return -1;
	}

	last_tick = g_freeze_tick_hb;
	last_wit = g_wit_beat;
	last_mon = g_mon_beat;
	last_hb = (uint32_t)g_hb_fires;

	gtimer_ptimer_ctl_set(0u);
	gtimer_ptimer_tval_set(probe_reload);
	gtimer_ptimer_ctl_set(1u);

	usb_console_line("PROBE armed intid=%u prio=0x%02x en=%d reload=%lu",
	    (unsigned)BOARD_TICK_MON_INTID,
	    (unsigned)BOARD_TICK_MON_PRIORITY_RAW,
	    (int)gic_irq_is_enabled(BOARD_TICK_MON_INTID),
	    (unsigned long)probe_reload);
	return 0;
}

uint32_t
freeze_probe_count(void)
{
	return probe_n;
}
