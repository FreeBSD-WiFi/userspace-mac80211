/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    freertos_hooks.c
 * @brief   The radio image's FreeRTOS tick hook: advance the Linux
 *          compatibility layer's jiffies clock.
 *
 * The KPI face keeps `jiffies` as a plain variable and expects the platform
 * tick hook to call lkpi_tick_advance() once per tick (the FreeBSD port arms a
 * one-tick callout instead). Without this hook jiffies stays 0: mac80211's
 * MLME time comparisons then never see a timeout, the association timer
 * re-arms at the 1 ms clamp forever, and the assoc never leaves. The defect
 * and its mechanism are recorded in external/linuxkpi/linuxkpi_core.c next to
 * lkpi_tick_advance() ("2026-11-11 C5-open").
 *
 * The BSP's FreeRTOSConfig enables configUSE_TICK_HOOK and exports a weak
 * empty vApplicationTickHook; this strong definition replaces it in the radio
 * image only.
 */

#include "FreeRTOS.h"
#include "task.h"

#include "linuxkpi_core.h"
#include "freeze_rtos.h"

extern volatile uint64_t ullCriticalNesting;
extern void *volatile pxCurrentTCB;

/* See freeze_rtos.h: read-only scheduler state for the raw-priority probe,
 * which cannot call the kernel itself. */
const char *
freeze_task_name(void)
{
	return (pxCurrentTCB != NULL) ? pcTaskGetName(NULL) : "?";
}

int
freeze_sched_state(void)
{
	return (int)xTaskGetSchedulerState();
}

uint64_t
freeze_crit_nest(void)
{
	return ullCriticalNesting;
}

/*
 * Freeze-probe tick witness (2026-12-10). The freeze probe runs from a raw
 * priority 0x60 PPI and may not call any FreeRTOS API, so it cannot ask the
 * kernel for the tick count. This counter is advanced by the tick ISR's own
 * hook; it stops when the tick line is masked (PMR critical section, DAIF
 * section, or a stopped tick) and keeps running when a task merely monopolizes
 * the CPU. That is the first split the probe needs.
 *
 * The increment is unconditional: one store per tick (1 kHz) is below the
 * noise floor, and an image without the probe still links the same report.
 */
volatile uint32_t g_freeze_tick_hb;

void
vApplicationTickHook(void)
{
	lkpi_tick_advance();
	g_freeze_tick_hb++;
}
