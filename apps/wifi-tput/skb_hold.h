/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    skb_hold.h
 * @brief   The SKBHOLD arm's skb origin ledger: who allocated/freed a pointer.
 *
 * The queue probes need to say more than "this skb is still owned" - they need
 * the alloc/free caller behind the pointer, including a pointer that was
 * already released (the TX aggregation target case).  The table is owned by
 * skb_hold.c; this header is the read-only lookup the seam/geometry probes use.
 *
 * Nothing here dereferences the caller's pointer: a live row and a small
 * released-pointer tombstone ring are copies taken at alloc/free time.
 */

#ifndef WIFI_TPUT_SKB_HOLD_H
#define WIFI_TPUT_SKB_HOLD_H

#include <stdint.h>

struct sk_buff;

enum skb_hold_state {
	SKB_HOLD_NONE = 0,
	SKB_HOLD_LIVE = 1,
	SKB_HOLD_FREED = 2,
};

struct skb_hold_info {
	unsigned int	state;		/* SKB_HOLD_LIVE/FREED/NONE */
	const void	*ra;		/* alloc RA for LIVE, free RA for FREED */
	unsigned long	tick;		/* lkpi_jiffies() at that event */
	uint32_t	gen;
	const void	*queue;
	const void	*head;
	const void	*data;
	uint32_t	tail;
	uint32_t	end;
	uint32_t	len;
};

/*
 * Look up a pointer in the live table, then in the released tombstone ring.
 * Returns the state; fills info for LIVE/FREED.  Safe with an unknown/stale
 * pointer: it only compares addresses.
 */
unsigned int skb_hold_lookup(const void *skb, struct skb_hold_info *out);

/* Counters the census/watch lines read; always defined, zero without the arm. */
extern volatile unsigned long g_hold_free_owned;
extern volatile unsigned long g_hold_reused;
extern volatile unsigned int g_hold_grave_n;

/*
 * STAB arm: the TX aggregation head's ownership chain.  A watched pointer is
 * one returned by dev_alloc_skb() for the aggregate size; every later
 * allocation of the same address and every free of it becomes an event, and
 * the GEO first site prints the chain.  Always defined so a non-STAB image
 * links the same report surface.
 */
extern volatile unsigned long g_watch_set;
extern volatile unsigned long g_watch_realloc;
extern volatile unsigned long g_watch_free;

/* Print the watched pointer's snapshot and events (no-op when not watched). */
void skb_watch_report(const void *skb);

#endif /* WIFI_TPUT_SKB_HOLD_H */
