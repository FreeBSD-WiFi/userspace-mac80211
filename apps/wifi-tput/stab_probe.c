/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    stab_probe.c
 * @brief   Witness the KPI critical-section window that FreeRTOS opens early.
 *
 * The pool and queue entry points in this image take lkpi_spin_lock_irqsave(),
 * which is osCriticalEnter() - a DAIF mask with no relation to FreeRTOS's own
 * critical-nesting counter.  pvPortMalloc()/vPortFree() inside an allocation or
 * a release call vTaskSuspendAll()/xTaskResumeAll(); the latter runs
 * taskEXIT_CRITICAL(), and vPortExitCritical() clears the interrupt mask when
 * ullCriticalNesting reaches zero.  The outer DAIF mask is invisible to that
 * counter, so the section can be interrupted exactly where it was meant to be
 * atomic (the pool's slot selection/initialisation and the queue surgery).
 *
 * This file wraps osMemoryAlloc/osMemoryFree, reads DAIF before and after the
 * real call, and counts the 1->0 transitions seen with os_crit_nest > 0.  It
 * does not change the allocator; the first events are stored and printed later
 * by stab_flush() from the census/monitor thread.  A fixed image must report
 * zero here (F7), which is the same-instrument proof that the BSP fix closed
 * the window.
 */

#include <stddef.h>
#include <stdint.h>

#include "os/cmsis2/cmsis2.h"
#include "linuxkpi_core.h"
#include "freeze_probe.h"
#include "stab_probe.h"

void usb_console_line(const char *fmt, ...);

#ifndef WIFI_STAB
#define WIFI_STAB	0
#endif

/* Always defined: main.c reads them in every arm. */
volatile unsigned long g_stab_alloc_in_crit;
volatile unsigned long g_stab_free_in_crit;
volatile unsigned long g_stab_unmask;
volatile unsigned long g_stab_unmask_events;

#if WIFI_STAB

#define STAB_EVT_MAX	8u

struct stab_evt {
	unsigned int	armed;
	const void	*ra;
	unsigned long	tick;
	unsigned int	in_crit;
	uint64_t	daif_before;
	uint64_t	daif_after;
	osThreadId_t	task;
};

static struct stab_evt stab_evts[STAB_EVT_MAX];
static unsigned int stab_next;

static inline uint64_t
stab_daif(void)
{
	uint64_t v;

	__asm__ __volatile__("mrs %0, daif" : "=r"(v));
	return v;
}

static const char *
stab_task_name(osThreadId_t id)
{
	const char *name = id != NULL ? osThreadGetName(id) : NULL;

	return name != NULL ? name : "?";
}

static void
stab_note(const void *ra, int in_crit, uint64_t before, uint64_t after)
{
	struct stab_evt *e;
	unsigned int slot;

	g_stab_unmask++;
	if (stab_next >= STAB_EVT_MAX)
		return;
	slot = stab_next++;
	e = &stab_evts[slot];
	e->armed = 1u;
	e->ra = ra;
	e->tick = lkpi_jiffies();
	e->in_crit = (unsigned int)in_crit;
	e->daif_before = before;
	e->daif_after = after;
	e->task = osThreadGetId();
}

void
stab_flush(void)
{
	unsigned int i;

	for (i = 0u; i < STAB_EVT_MAX; i++) {
		struct stab_evt *e = &stab_evts[i];

		if (!e->armed)
			continue;
		e->armed = 0u;
		g_stab_unmask_events++;
		usb_console_line("STAB unmask ra=0x%lx tick=%lu nest=%u "
		    "daif=%02llx->%02llx task=%s",
		    (unsigned long)(uintptr_t)e->ra, e->tick, e->in_crit,
		    (unsigned long long)e->daif_before,
		    (unsigned long long)e->daif_after,
		    stab_task_name(e->task));
	}
}

void *__real_osMemoryAlloc(size_t size);
void __real_osMemoryFree(void *ptr);

void *
__wrap_osMemoryAlloc(size_t size)
{
	uint64_t before = stab_daif();
	int in_crit = os_crit_nest != 0u;
	void *p;
	uint64_t after;

	if (in_crit)
		g_stab_alloc_in_crit++;
	p = __real_osMemoryAlloc(size);
	after = stab_daif();
	/* The I bit is DAIF bit 7.  Only a 1->0 transition inside a
	 * critical section is the defect; an already-open mask is not. */
	if (in_crit && (before & 0x80u) != 0u && (after & 0x80u) == 0u)
		stab_note(__builtin_return_address(0), in_crit, before, after);
	return p;
}

void
__wrap_osMemoryFree(void *ptr)
{
	uint64_t before = stab_daif();
	int in_crit = os_crit_nest != 0u;
	uint64_t after;

	if (in_crit)
		g_stab_free_in_crit++;
	__real_osMemoryFree(ptr);
	after = stab_daif();
	if (in_crit && (before & 0x80u) != 0u && (after & 0x80u) == 0u)
		stab_note(__builtin_return_address(0), in_crit, before, after);
}

#else /* !WIFI_STAB */

void
stab_flush(void)
{
}

#endif /* WIFI_STAB */
