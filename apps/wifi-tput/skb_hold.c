/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    skb_hold.c
 * @brief   Which call site is holding the pool's live skbs (SKBHOLD=1 arm).
 *
 * The pool's own census names the queue a live skb is parked on; a skb that is
 * live but on no queue is invisible to it (skb->_queue == NULL).  The stall
 * round's freeze left the pool at its cap while every tracked queue was empty,
 * so the remaining question is "who allocated the ones that are not parked
 * anywhere": the allocator's caller, resolved offline with addr2line.
 *
 * This file is an observation, not a behaviour change, and it is built only
 * for the diagnostic arm: the Makefile adds --wrap for the pool's entry points,
 * so every call from the stack and the driver lands here, and the wrapper
 * calls the real allocator.  A small pointer->caller table follows each object
 * from allocation to release.  A release the table does not know (a path that
 * frees through an entry point this arm does not wrap) is counted, not guessed;
 * a slot the pool hands out again after such a release replaces its stale row
 * instead of adding a second one.
 *
 * The pointers are pool slots and are reused, so the table is keyed by
 * pointer: at most one live object per address, which is exactly the pool's
 * contract.  Calls from interrupt and task contexts both reach these wrappers;
 * the table is changed under the board's critical section.
 */

#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "linuxkpi_core.h"
#include "usb_glue.h"

#ifndef WIFI_SKBHOLD
#define WIFI_SKBHOLD	0
#endif

#if WIFI_SKBHOLD

/* The pool's compiled ceiling is 48 static headers + 32 heap headers; 192
 * leaves room for a geometry arm without a rebuild. */
#define SKBHOLD_MAX	192u
#define SKBHOLD_ROWS	12u

struct skb_hold_ent {
	const void	*skb;
	const void	*ra;
	unsigned long	tick;
};

static struct skb_hold_ent g_hold[SKBHOLD_MAX];
static unsigned int g_hold_n;
static unsigned long g_hold_alloc, g_hold_free, g_hold_unmatched,
    g_hold_replaced;

struct sk_buff *__real_lkpi_skb_alloc(unsigned int size, unsigned int gfp);
struct sk_buff *__real_lkpi_dev_alloc_skb(unsigned int size, unsigned int gfp);
struct sk_buff *__real___netdev_alloc_skb(struct net_device *dev,
	    unsigned int length, gfp_t gfp_mask);
struct sk_buff *__real_skb_clone(const struct sk_buff *skb, gfp_t gfp_mask);
void __real_lkpi_skb_free(struct sk_buff *skb);

static void
hold_add(struct sk_buff *skb, const void *ra)
{
	os_critical_state_t st;
	unsigned int i;

	if (skb == NULL)
		return;
	st = osCriticalEnter();
	for (i = 0u; i < g_hold_n; i++) {
		if (g_hold[i].skb == skb) {
			/* the pool handed the address out again: the previous
			 * live row belongs to a release this arm did not see */
			g_hold[i].ra = ra;
			g_hold[i].tick = lkpi_jiffies();
			g_hold_replaced++;
			osCriticalExit(st);
			return;
		}
	}
	if (g_hold_n < SKBHOLD_MAX) {
		g_hold[g_hold_n].skb = skb;
		g_hold[g_hold_n].ra = ra;
		g_hold[g_hold_n].tick = lkpi_jiffies();
		g_hold_n++;
	}
	g_hold_alloc++;
	osCriticalExit(st);
}

static void
hold_del(struct sk_buff *skb)
{
	os_critical_state_t st;
	unsigned int i;

	if (skb == NULL)
		return;
	st = osCriticalEnter();
	for (i = 0u; i < g_hold_n; i++) {
		if (g_hold[i].skb != skb)
			continue;
		g_hold[i] = g_hold[g_hold_n - 1u];
		g_hold_n--;
		g_hold_free++;
		osCriticalExit(st);
		return;
	}
	g_hold_unmatched++;
	osCriticalExit(st);
}

struct sk_buff *
__wrap_lkpi_skb_alloc(unsigned int size, unsigned int gfp)
{
	struct sk_buff *skb = __real_lkpi_skb_alloc(size, gfp);

	hold_add(skb, __builtin_return_address(0));
	return skb;
}

struct sk_buff *
__wrap_lkpi_dev_alloc_skb(unsigned int size, unsigned int gfp)
{
	struct sk_buff *skb = __real_lkpi_dev_alloc_skb(size, gfp);

	hold_add(skb, __builtin_return_address(0));
	return skb;
}

struct sk_buff *
__wrap___netdev_alloc_skb(struct net_device *dev, unsigned int length,
    gfp_t gfp_mask)
{
	struct sk_buff *skb = __real___netdev_alloc_skb(dev, length, gfp_mask);

	hold_add(skb, __builtin_return_address(0));
	return skb;
}

struct sk_buff *
__wrap_skb_clone(const struct sk_buff *skb, gfp_t gfp_mask)
{
	struct sk_buff *clone = __real_skb_clone(skb, gfp_mask);

	hold_add(clone, __builtin_return_address(0));
	return clone;
}

void
__wrap_lkpi_skb_free(struct sk_buff *skb)
{
	hold_del(skb);
	__real_lkpi_skb_free(skb);
}

/* One line per phase: the live count, the bookkeeping edges, then the holder
 * call sites with their live counts (the addresses go through addr2line).
 * Printed from the case's thread, never from an allocator path. */
void
skb_hold_report(unsigned int phase)
{
	struct skb_hold_ent snap[SKBHOLD_MAX];
	unsigned int n, i, r;
	unsigned long total = 0u;
	const void *ra[SKBHOLD_ROWS];
	unsigned long cnt[SKBHOLD_ROWS];
	os_critical_state_t st;

	st = osCriticalEnter();
	n = g_hold_n;
	if (n > SKBHOLD_MAX)
		n = SKBHOLD_MAX;
	memcpy(snap, g_hold, n * sizeof(snap[0]));
	osCriticalExit(st);

	for (r = 0u; r < SKBHOLD_ROWS; r++) {
		ra[r] = NULL;
		cnt[r] = 0u;
	}
	for (i = 0u; i < n; i++) {
		total++;
		for (r = 0u; r < SKBHOLD_ROWS; r++) {
			if (ra[r] == snap[i].ra) {
				cnt[r]++;
				break;
			}
			if (ra[r] == NULL) {
				ra[r] = snap[i].ra;
				cnt[r] = 1u;
				break;
			}
		}
	}
	usb_console_line("wifi-tput: phase %u census hold live=%lu "
	    "alloc=%lu free=%lu unmatched=%lu replaced=%lu rows=%u",
	    phase, total, g_hold_alloc, g_hold_free, g_hold_unmatched,
	    g_hold_replaced, g_hold_n);
	for (r = 0u; r < SKBHOLD_ROWS; r++) {
		unsigned int shown = 0u;

		if (ra[r] == NULL)
			continue;
		usb_console_line("wifi-tput: phase %u census hold ra=%08lx "
		    "live=%lu", phase, (unsigned long)(uintptr_t)ra[r], cnt[r]);
		/* the first few objects of the largest group, with their own
		 * linkage: a chained object names the list owner, an orphaned
		 * one has no next/prev/queue at all */
		for (i = 0u; i < n && shown < 3u; i++) {
			const struct sk_buff *skb = snap[i].skb;

			if (snap[i].ra != ra[r])
				continue;
			usb_console_line("wifi-tput: phase %u census hold obj "
			    "skb=%08lx next=%08lx prev=%08lx queue=%08lx "
			    "len=%u dev=%08lx proto=%04x pkt=%u age_ms=%lu",
			    phase, (unsigned long)(uintptr_t)skb,
			    (unsigned long)(uintptr_t)skb->next,
			    (unsigned long)(uintptr_t)skb->prev,
			    (unsigned long)(uintptr_t)skb->_queue, skb->len,
			    (unsigned long)(uintptr_t)skb->dev,
			    (unsigned int)skb->protocol,
			    (unsigned int)skb->pkt_type,
			    (unsigned long)(lkpi_jiffies() - snap[i].tick));
			shown++;
		}
	}
}

/* Cheap per-second check for the window loop: prints only when the live
 * count changes, so the leak's start is dated inside the phase instead of
 * being noticed at its end. */
void
skb_hold_tick(unsigned int phase, unsigned int at_ms)
{
	static unsigned int last;
	os_critical_state_t st;
	unsigned int n;

	st = osCriticalEnter();
	n = g_hold_n;
	osCriticalExit(st);
	if (n == last)
		return;
	last = n;
	usb_console_line("wifi-tput: phase %u hold at_ms=%u live=%u "
	    "alloc=%lu free=%lu unmatched=%lu", phase, at_ms, n,
	    g_hold_alloc, g_hold_free, g_hold_unmatched);
}

unsigned int
skb_hold_live(void)
{
	os_critical_state_t st;
	unsigned int n;

	st = osCriticalEnter();
	n = g_hold_n;
	osCriticalExit(st);
	return n;
}

/* One compact line for the independent monitor task: the live count, the
 * largest caller group, and the first object of that group with its linkage
 * (next/prev/_queue) - enough to see a leak grow and tell a chained object
 * from an orphaned one while the case's own thread may be blocked. */
void
skb_hold_monitor_line(unsigned long t_ms)
{
	struct skb_hold_ent snap[SKBHOLD_MAX];
	unsigned int n, i, r;
	const void *ra[SKBHOLD_ROWS];
	unsigned long cnt[SKBHOLD_ROWS];
	os_critical_state_t st;
	unsigned int best = 0u;

	st = osCriticalEnter();
	n = g_hold_n;
	if (n > SKBHOLD_MAX)
		n = SKBHOLD_MAX;
	memcpy(snap, g_hold, n * sizeof(snap[0]));
	osCriticalExit(st);

	for (r = 0u; r < SKBHOLD_ROWS; r++) {
		ra[r] = NULL;
		cnt[r] = 0u;
	}
	for (i = 0u; i < n; i++) {
		for (r = 0u; r < SKBHOLD_ROWS; r++) {
			if (ra[r] == snap[i].ra) {
				cnt[r]++;
				break;
			}
			if (ra[r] == NULL) {
				ra[r] = snap[i].ra;
				cnt[r] = 1u;
				break;
			}
		}
	}
	for (r = 1u; r < SKBHOLD_ROWS; r++)
		if (cnt[r] > cnt[best])
			best = r;
	if (ra[best] == NULL) {
		usb_console_line("wifi-tput: mon t=%lums hold live=%u alloc=%lu "
		    "free=%lu unmatched=%lu", t_ms, n, g_hold_alloc,
		    g_hold_free, g_hold_unmatched);
		return;
	}
	for (i = 0u; i < n; i++) {
		const struct sk_buff *skb = snap[i].skb;

		if (snap[i].ra != ra[best])
			continue;
		usb_console_line("wifi-tput: mon t=%lums hold live=%u top=%08lx "
		    "top_n=%lu alloc=%lu free=%lu unmatched=%lu first skb=%08lx "
		    "next=%08lx prev=%08lx queue=%08lx len=%u dev=%08lx "
		    "proto=%04x pkt=%u age_ms=%lu", t_ms, n,
		    (unsigned long)(uintptr_t)ra[best], cnt[best],
		    g_hold_alloc, g_hold_free, g_hold_unmatched,
		    (unsigned long)(uintptr_t)skb,
		    (unsigned long)(uintptr_t)skb->next,
		    (unsigned long)(uintptr_t)skb->prev,
		    (unsigned long)(uintptr_t)skb->_queue, skb->len,
		    (unsigned long)(uintptr_t)skb->dev,
		    (unsigned int)skb->protocol, (unsigned int)skb->pkt_type,
		    (unsigned long)(lkpi_jiffies() - snap[i].tick));
		return;
	}
}

#else /* !WIFI_SKBHOLD */

void
skb_hold_report(unsigned int phase)
{
	(void)phase;
}

void
skb_hold_tick(unsigned int phase, unsigned int at_ms)
{
	(void)phase;
	(void)at_ms;
}

unsigned int
skb_hold_live(void)
{
	return 0u;
}

void
skb_hold_monitor_line(unsigned long t_ms)
{
	(void)t_ms;
}

#endif
