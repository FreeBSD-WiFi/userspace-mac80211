/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    stab_probe.c
 * @brief   Witness the KPI critical-section hole through the port's own nesting.
 *
 * The pool and queue entry points in this image take lkpi_spin_lock_irqsave(),
 * which is osCriticalEnter() - a DAIF mask with no relation to FreeRTOS's own
 * critical-nesting counter.  pvPortMalloc()/vPortFree() inside an allocation or
 * a release call vTaskSuspendAll()/xTaskResumeAll(); the latter runs
 * taskENTER_CRITICAL()/taskEXIT_CRITICAL().  vPortEnterCritical() masks with
 * ICC_PMR and vPortExitCritical() restores PMR to 0xff when the port's
 * ullCriticalNesting reaches zero.  The outer osCriticalEnter() DAIF mask is
 * invisible to that counter, so with port nesting zero the inner exit reopens
 * PMR in the middle of the pool's slot selection/initialisation.
 *
 * The discriminator is therefore ullCriticalNesting at the allocator entry,
 * not DAIF: DAIF is unmasked by vPortEnterCritical even after the BSP fix, but
 * with the fix the port nesting stays >=1 and vPortExitCritical leaves PMR
 * masked.  Reading DAIF alone produced a false positive in the first F6 run;
 * this revision counts `os_crit_nest>0 && ullCriticalNesting==0` as the hole
 * and keeps the DAIF transition only as a secondary counter.
 *
 * This file wraps osMemoryAlloc/osMemoryFree; it does not change the
 * allocator.  The first hole events are stored and printed later by
 * stab_flush() from the census/monitor thread.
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

/* The port exports this symbol; it is the gate vPortExitCritical() uses. */
extern volatile uint64_t ullCriticalNesting;

/* Always defined: main.c reads them in every arm. */
volatile unsigned long g_stab_alloc_in_crit;
volatile unsigned long g_stab_free_in_crit;
volatile unsigned long g_stab_portnest0;
volatile unsigned long g_stab_portnest_ok;
volatile unsigned long g_stab_daif_open;
volatile unsigned long g_stab_pool_portnest0;
volatile unsigned long g_stab_pool_portnest_ok;
volatile unsigned int g_stab_pool_depth;

#if WIFI_STAB

#define STAB_EVT_MAX	8u

struct stab_evt {
	unsigned int	armed;
	const void	*ra;
	unsigned long	tick;
	unsigned int	in_crit;
	uint64_t	portnest;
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

static int
stab_note(const void *ra, int in_crit, uint64_t portnest, uint64_t before)
{
	struct stab_evt *e;
	unsigned int slot;

	if (stab_next >= STAB_EVT_MAX)
		return -1;
	slot = stab_next++;
	e = &stab_evts[slot];
	e->armed = 1u;
	e->ra = ra;
	e->tick = lkpi_jiffies();
	e->in_crit = (unsigned int)in_crit;
	e->portnest = portnest;
	e->daif_before = before;
	e->daif_after = before;
	e->task = osThreadGetId();
	return (int)slot;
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
		usb_console_line("STAB open ra=0x%lx tick=%lu nest=%u "
		    "portnest=%llu daif=%02llx->%02llx task=%s",
		    (unsigned long)(uintptr_t)e->ra, e->tick, e->in_crit,
		    (unsigned long long)e->portnest,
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
	int in_crit = os_crit_nest != 0u;
	int in_pool = g_stab_pool_depth != 0u;
	uint64_t portnest = in_crit ? ullCriticalNesting : 0u;
	uint64_t before = stab_daif();
	void *p;
	uint64_t after;
	int slot = -1;

	if (in_crit) {
		g_stab_alloc_in_crit++;
		if (portnest == 0u) {
			g_stab_portnest0++;
			if (in_pool)
				g_stab_pool_portnest0++;
			slot = stab_note(__builtin_return_address(0), in_crit,
			    portnest, before);
		} else {
			g_stab_portnest_ok++;
			if (in_pool)
				g_stab_pool_portnest_ok++;
		}
	}
	p = __real_osMemoryAlloc(size);
	after = stab_daif();
	if (slot >= 0)
		stab_evts[slot].daif_after = after;
	if (in_crit && (before & 0x80u) != 0u && (after & 0x80u) == 0u)
		g_stab_daif_open++;
	return p;
}

void
__wrap_osMemoryFree(void *ptr)
{
	int in_crit = os_crit_nest != 0u;
	int in_pool = g_stab_pool_depth != 0u;
	uint64_t portnest = in_crit ? ullCriticalNesting : 0u;
	uint64_t before = stab_daif();
	uint64_t after;
	int slot = -1;

	if (in_crit) {
		g_stab_free_in_crit++;
		if (portnest == 0u) {
			g_stab_portnest0++;
			if (in_pool)
				g_stab_pool_portnest0++;
			slot = stab_note(__builtin_return_address(0), in_crit,
			    portnest, before);
		} else {
			g_stab_portnest_ok++;
			if (in_pool)
				g_stab_pool_portnest_ok++;
		}
	}
	__real_osMemoryFree(ptr);
	after = stab_daif();
	if (slot >= 0)
		stab_evts[slot].daif_after = after;
	if (in_crit && (before & 0x80u) != 0u && (after & 0x80u) == 0u)
		g_stab_daif_open++;
}

#else /* !WIFI_STAB */

void
stab_flush(void)
{
}

#endif /* WIFI_STAB */
