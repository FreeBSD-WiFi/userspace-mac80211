/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    skb_hold.c
 * @brief   Which call site holds the pool's live skbs, and where a pointer
 *          came from (SKBHOLD=1 arm).
 *
 * The pool's own census names the queue a live skb is parked on; a skb that is
 * live but on no queue is invisible to it
 * (lkpi_skb_queue_owner(skb) == NULL).  The stall round's freeze left the
 * pool at its cap while every tracked queue was empty,
 * so the remaining question is "who allocated the ones that are not parked
 * anywhere": the allocator's caller, resolved offline with addr2line.
 *
 * F5 extends the same table into an origin ledger: the queue probes ask
 * whether the skb they are about to hand out / put was live or already
 * released, and who allocated/freed it.  A pointer released by this arm is
 * kept in a small tombstone ring, so the TX aggregation target's
 * "head=0x0" object can still be named after it left the live table.  A
 * release that this arm did not see is counted, not guessed; a pointer the
 * pool hands out again while its old row is still live is `reused`.
 *
 * This file is an observation, not a behaviour change, and it is built only
 * for the diagnostic arm: the Makefile adds --wrap for the pool's entry points,
 * so every call from the stack and the driver lands here, and the wrapper
 * calls the real allocator.  The pointers are pool slots and are reused, so
 * the table is keyed by pointer: at most one live object per address, which is
 * exactly the pool's contract.  Calls from interrupt and task contexts both
 * reach these wrappers; the table is changed under the board's critical
 * section and the print happens after it is released.
 */

#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "linuxkpi_core.h"
#include "usb_glue.h"
#include "skb_hold.h"
#include "stab_probe.h"

#include "wifi_log.h"

#ifndef WIFI_SKBHOLD
#define WIFI_SKBHOLD	0
#endif
#ifndef WIFI_STAB
#define WIFI_STAB	0
#endif

/* always defined: main.c's census/watch lines read them even without the arm */
volatile unsigned long g_hold_free_owned;
volatile unsigned long g_hold_reused;
volatile unsigned int g_hold_grave_n;
volatile unsigned long g_watch_set;
volatile unsigned long g_watch_realloc;
volatile unsigned long g_watch_free;

#if WIFI_SKBHOLD

/* The pool's compiled ceiling is 48 static headers + 32 heap headers; 192
 * leaves room for a geometry arm without a rebuild. */
#define SKBHOLD_MAX	192u
#define SKBHOLD_ROWS	12u
#define SKBHOLD_GRAVE	32u
#define SKBHOLD_PRINT	8u

struct skb_hold_ent {
	const void	*skb;
	const void	*ra;		/* allocation caller */
	unsigned long	tick;		/* lkpi_jiffies() at allocation */
};

/* A released pointer is kept with the pre-free geometry so a later
 * skb_put_data on it can still be named.  The live table stays compact: its
 * snapshot is copied into the monitor task's stack, and a 192-entry copy of a
 * full record overflowed that task in the first F5 boot. */
struct skb_hold_grave {
	const void	*skb;
	const void	*free_ra;
	unsigned long	free_tick;
	uint32_t	gen;
	const void	*queue;
	const void	*head;
	const void	*data;
	uint32_t	tail;
	uint32_t	end;
	uint32_t	len;
};

static struct skb_hold_ent g_hold[SKBHOLD_MAX];
static unsigned int g_hold_n;
static unsigned long g_hold_alloc, g_hold_free, g_hold_unmatched,
    g_hold_replaced;
static struct skb_hold_grave g_grave[SKBHOLD_GRAVE];
static unsigned int g_grave_next;

#if WIFI_STAB
/*
 * The TX aggregation head is the one object whose first skb_put was already
 * illegal in the F5 image.  dev_alloc_skb(20480) is the only allocation of
 * that size on this path, so the STAB arm watches the pointers it returns:
 * a later allocation of the same address is `realloc`, a free of it is `free`.
 * The report is printed from the GEO first site, which is the last task-context
 * point before the fault; no console I/O is done in the allocator.
 */
#define SKB_WATCH_MAX	4u
#define SKB_WATCH_EV	16u
#define SKB_WATCH_AGG	16384u

struct skb_watch_ent {
	const void	*skb;
	const void	*alloc_ra;
	unsigned long	tick;
	uint32_t	gen;
	const void	*head;
	const void	*data;
	uint32_t	tail;
	uint32_t	end;
	const void	*queue;
	uint8_t		rx;
};

struct skb_watch_ev {
	uint8_t		kind;		/* 1 = realloc, 2 = free */
	const void	*skb;
	const void	*ra;
	unsigned long	tick;
	uint32_t	gen;
	const void	*head;
	const void	*data;
	uint32_t	tail;
	uint32_t	end;
	const void	*queue;
};

static struct skb_watch_ent g_watch[SKB_WATCH_MAX];
static unsigned int g_watch_next;
static struct skb_watch_ev g_watch_ev[SKB_WATCH_EV];
static unsigned int g_watch_ev_next;

static struct skb_watch_ent *
watch_find(const void *skb)
{
	unsigned int i;

	for (i = 0u; i < SKB_WATCH_MAX; i++)
		if (g_watch[i].skb == skb)
			return &g_watch[i];
	return NULL;
}

static void
watch_ev_add(unsigned int kind, const void *skb, const void *ra)
{
	struct skb_watch_ev *e;

	if (g_watch_ev_next >= SKB_WATCH_EV)
		return;		/* the first events are the evidence */
	e = &g_watch_ev[g_watch_ev_next++];
	e->kind = (uint8_t)kind;
	e->skb = skb;
	e->ra = ra;
	e->tick = lkpi_jiffies();
	if (skb != NULL) {
		const struct sk_buff *s = skb;

		e->gen = lkpi_skb_gen(s);
		e->head = s->head;
		e->data = s->data;
		e->tail = s->tail;
		e->end = s->end;
		e->queue = lkpi_skb_queue_owner(s);
	}
}

static void
hold_watch_alloc(const void *skb, const void *ra, int reused,
    unsigned int size)
{
	struct skb_watch_ent *e;

	if (skb == NULL)
		return;
	e = watch_find(skb);
	if (e != NULL) {
		if (reused)
			g_watch_realloc++;
		/* the newest allocation's snapshot is the one the put site
		 * will see; keep the address watched across reuse */
		e->alloc_ra = ra;
		e->tick = lkpi_jiffies();
		{
			const struct sk_buff *s = skb;

			e->gen = lkpi_skb_gen(s);
			e->head = s->head;
			e->data = s->data;
			e->tail = s->tail;
			e->end = s->end;
			e->queue = lkpi_skb_queue_owner(s);
			e->rx = lkpi_skb_is_rx(s);
		}
		return;
	}
	if (size < SKB_WATCH_AGG)
		return;
	e = &g_watch[g_watch_next++ % SKB_WATCH_MAX];
	memset(e, 0, sizeof(*e));
	e->skb = skb;
	e->alloc_ra = ra;
	e->tick = lkpi_jiffies();
	{
		const struct sk_buff *s = skb;

		e->gen = lkpi_skb_gen(s);
		e->head = s->head;
		e->data = s->data;
		e->tail = s->tail;
		e->end = s->end;
		e->queue = lkpi_skb_queue_owner(s);
		e->rx = lkpi_skb_is_rx(s);
	}
	g_watch_set++;
}

static void
hold_watch_free(const void *skb, const void *ra)
{
	if (watch_find(skb) == NULL)
		return;
	watch_ev_add(2u, skb, ra);
	g_watch_free++;
}
#else /* !WIFI_STAB */
static void
hold_watch_alloc(const void *skb, const void *ra, int reused,
    unsigned int size)
{
	(void)skb;
	(void)ra;
	(void)reused;
	(void)size;
}

static void
hold_watch_free(const void *skb, const void *ra)
{
	(void)skb;
	(void)ra;
}
#endif /* WIFI_STAB */

struct sk_buff *__real_lkpi_skb_alloc(unsigned int size, unsigned int gfp);
struct sk_buff *__real_lkpi_dev_alloc_skb(unsigned int size, unsigned int gfp);
struct sk_buff *__real___netdev_alloc_skb(struct net_device *dev,
	    unsigned int length, gfp_t gfp_mask);
struct sk_buff *__real_skb_clone(const struct sk_buff *skb, gfp_t gfp_mask);
void __real_lkpi_skb_free(struct sk_buff *skb);

static const char *
hold_task(void)
{
	const char *name = osThreadGetName(osThreadGetId());

	return name != NULL ? name : "?";
}

static void
grave_push(const struct sk_buff *skb, const void *free_ra,
    unsigned long free_tick)
{
	struct skb_hold_grave *g = &g_grave[g_grave_next];

	g->skb = skb;
	g->free_ra = free_ra;
	g->free_tick = free_tick;
	g->gen = lkpi_skb_gen(skb);
	g->queue = lkpi_skb_queue_owner(skb);
	g->head = skb->head;
	g->data = skb->data;
	g->tail = skb->tail;
	g->end = skb->end;
	g->len = skb->len;
	g_grave_next = (g_grave_next + 1u) % SKBHOLD_GRAVE;
	if (g_hold_grave_n < SKBHOLD_GRAVE)
		g_hold_grave_n++;
}

static int
hold_add(struct sk_buff *skb, const void *ra)
{
	const void *old_ra = NULL;
	unsigned long old_tick = 0ul;
	unsigned long tick;
	os_critical_state_t st;
	unsigned int i;
	int reused = 0;

	if (skb == NULL)
		return 0;
	tick = lkpi_jiffies();
	st = osCriticalEnter();
	for (i = 0u; i < g_hold_n; i++) {
		if (g_hold[i].skb != skb)
			continue;
		/* The pool handed the address out again while the old row is
		 * still live: a release this arm did not see, or a second
		 * allocation of the same slot.  Keep the old identity for the
		 * first-site line, then replace the row. */
		old_ra = g_hold[i].ra;
		old_tick = g_hold[i].tick;
		g_hold[i].ra = ra;
		g_hold[i].tick = tick;
		g_hold_reused++;
		reused = 1;
		break;
	}
	if (!reused && g_hold_n < SKBHOLD_MAX) {
		g_hold[g_hold_n].skb = skb;
		g_hold[g_hold_n].ra = ra;
		g_hold[g_hold_n].tick = tick;
		g_hold_n++;
		g_hold_alloc++;
	}
	osCriticalExit(st);

	if (reused && g_hold_reused <= SKBHOLD_PRINT)
		WLOG_INFO("HOLD reused skb=%p old_ra=0x%lx old_tick=%lu "
		    "new_ra=0x%lx tick=%lu gen=0x%08x task=%s",
		    (void *)skb, (unsigned long)(uintptr_t)old_ra, old_tick,
		    (unsigned long)(uintptr_t)ra, tick, lkpi_skb_gen(skb), hold_task());
	return reused;
}

static void
hold_del(struct sk_buff *skb, const void *ra)
{
	const void *owner = NULL;
	const void *head = NULL;
	const void *data = NULL;
	unsigned long now;
	uint32_t gen = 0u, tail = 0u, end = 0u, len = 0u;
	os_critical_state_t st;
	unsigned int i;
	int found = 0;
	int owned = 0;

	if (skb == NULL)
		return;
	now = lkpi_jiffies();
	st = osCriticalEnter();
	for (i = 0u; i < g_hold_n; i++) {
		if (g_hold[i].skb != skb)
			continue;
		owner = lkpi_skb_queue_owner(skb);
		head = skb->head;
		data = skb->data;
		gen = lkpi_skb_gen(skb);
		tail = skb->tail;
		end = skb->end;
		len = skb->len;
		owned = owner != NULL;
		g_hold[i] = g_hold[g_hold_n - 1u];
		g_hold_n--;
		g_hold_free++;
		grave_push(skb, ra, now);
		found = 1;
		break;
	}
	if (!found)
		g_hold_unmatched++;
	if (found && owned)
		g_hold_free_owned++;
	osCriticalExit(st);

	if (found && owned && g_hold_free_owned <= SKBHOLD_PRINT)
		WLOG_INFO("HOLD free owned skb=%p owner=%p gen=0x%08x "
		    "head=%p data=%p tail=%lu end=%lu len=%lu ra=0x%lx task=%s",
		    (void *)skb, (void *)owner, (unsigned int)gen,
		    (void *)head, (void *)data, (unsigned long)tail,
		    (unsigned long)end, (unsigned long)len,
		    (unsigned long)(uintptr_t)ra, hold_task());
}

unsigned int
skb_hold_lookup(const void *skb, struct skb_hold_info *out)
{
	const struct sk_buff *s = skb;
	os_critical_state_t st;
	unsigned int i;
	unsigned int state = SKB_HOLD_NONE;

	if (out == NULL)
		return SKB_HOLD_NONE;
	memset(out, 0, sizeof(*out));
	if (skb == NULL)
		return SKB_HOLD_NONE;

	st = osCriticalEnter();
	for (i = 0u; i < g_hold_n; i++) {
		const struct skb_hold_ent *e = &g_hold[i];

		if (e->skb != skb)
			continue;
		out->state = SKB_HOLD_LIVE;
		out->ra = e->ra;
		out->tick = e->tick;
		out->gen = lkpi_skb_gen(s);
		out->queue = lkpi_skb_queue_owner(s);
		out->head = s->head;
		out->data = s->data;
		out->tail = s->tail;
		out->end = s->end;
		out->len = s->len;
		state = SKB_HOLD_LIVE;
		break;
	}
	if (state == SKB_HOLD_NONE) {
		for (i = 0u; i < g_hold_grave_n; i++) {
			const struct skb_hold_grave *g = &g_grave[i];

			if (g->skb != skb)
				continue;
			out->state = SKB_HOLD_FREED;
			out->ra = g->free_ra;
			out->tick = g->free_tick;
			out->gen = g->gen;
			out->queue = g->queue;
			out->head = g->head;
			out->data = g->data;
			out->tail = g->tail;
			out->end = g->end;
			out->len = g->len;
			state = SKB_HOLD_FREED;
			break;
		}
	}
	osCriticalExit(st);
	return state;
}

struct sk_buff *
__wrap_lkpi_skb_alloc(unsigned int size, unsigned int gfp)
{
	struct sk_buff *skb;
	const void *ra = __builtin_return_address(0);
	int reused;

	g_stab_pool_depth++;
	skb = __real_lkpi_skb_alloc(size, gfp);
	g_stab_pool_depth--;
	reused = hold_add(skb, ra);

	hold_watch_alloc(skb, ra, reused, size);
	return skb;
}

struct sk_buff *
__wrap_lkpi_dev_alloc_skb(unsigned int size, unsigned int gfp)
{
	struct sk_buff *skb;
	const void *ra = __builtin_return_address(0);
	int reused;

	g_stab_pool_depth++;
	skb = __real_lkpi_dev_alloc_skb(size, gfp);
	g_stab_pool_depth--;
	reused = hold_add(skb, ra);

	hold_watch_alloc(skb, ra, reused, size);
	return skb;
}

struct sk_buff *
__wrap___netdev_alloc_skb(struct net_device *dev, unsigned int length,
    gfp_t gfp_mask)
{
	struct sk_buff *skb;
	const void *ra = __builtin_return_address(0);
	int reused;

	g_stab_pool_depth++;
	skb = __real___netdev_alloc_skb(dev, length, gfp_mask);
	g_stab_pool_depth--;
	reused = hold_add(skb, ra);

	hold_watch_alloc(skb, ra, reused, length);
	return skb;
}

struct sk_buff *
__wrap_skb_clone(const struct sk_buff *skb, gfp_t gfp_mask)
{
	struct sk_buff *clone;
	const void *ra = __builtin_return_address(0);
	int reused;

	g_stab_pool_depth++;
	clone = __real_skb_clone(skb, gfp_mask);
	g_stab_pool_depth--;
	reused = hold_add(clone, ra);

	hold_watch_alloc(clone, ra, reused, 0u);
	return clone;
}

#if WIFI_STAB
/* skb_copy_expand allocates through pool_alloc() directly in the KPI face, so
 * it is invisible to the holder wrappers.  Registering it keeps `unmatched`
 * meaningful: a free of an object this ledger never saw would otherwise look
 * like a ledger gap instead of a missing allocation path. */
struct sk_buff *__real_skb_copy_expand(const struct sk_buff *skb,
    int newheadroom, int newtailroom, gfp_t gfp_mask);

struct sk_buff *
__wrap_skb_copy_expand(const struct sk_buff *skb, int newheadroom,
    int newtailroom, gfp_t gfp_mask)
{
	struct sk_buff *nskb;
	const void *ra = __builtin_return_address(0);
	int reused;

	g_stab_pool_depth++;
	nskb = __real_skb_copy_expand(skb, newheadroom, newtailroom, gfp_mask);
	g_stab_pool_depth--;
	reused = hold_add(nskb, ra);

	hold_watch_alloc(nskb, ra, reused, 0u);
	return nskb;
}

/* lkpi_skb_queue_purge() calls lkpi_skb_free() from inside skbuff_pool.c,
 * where the link-time free wrap cannot see it.  Re-expressing the purge with
 * the public dequeue and the wrapped free keeps every release in the ledger;
 * the operation is the same dequeue-then-free loop the real purge runs. */
void __real_lkpi_skb_queue_purge(struct sk_buff_head *q);

void
__wrap_lkpi_skb_queue_purge(struct sk_buff_head *q)
{
	struct sk_buff *skb;

	while ((skb = lkpi_skb_dequeue(q)) != NULL)
		lkpi_skb_free(skb);
}
int __real_pskb_expand_head(struct sk_buff *skb, int nhead, int ntail,
    gfp_t gfp);

int
__wrap_pskb_expand_head(struct sk_buff *skb, int nhead, int ntail, gfp_t gfp)
{
	int ret;

	g_stab_pool_depth++;
	ret = __real_pskb_expand_head(skb, nhead, ntail, gfp);
	g_stab_pool_depth--;
	return ret;
}
#endif /* WIFI_STAB */

void
__wrap_lkpi_skb_free(struct sk_buff *skb)
{
	const void *ra = __builtin_return_address(0);

	hold_watch_free(skb, ra);
	hold_del(skb, ra);
	g_stab_pool_depth++;
	__real_lkpi_skb_free(skb);
	g_stab_pool_depth--;
}

#if WIFI_STAB
void
skb_watch_report(const void *skb)
{
	struct skb_watch_ent *e = skb != NULL ? watch_find(skb) : NULL;
	unsigned int i;

	if (e == NULL) {
		WLOG_INFO("WATCH report skb=%p watched=0", skb);
		return;
	}
	{
		const struct sk_buff *s = skb;

		WLOG_INFO("WATCH report skb=%p watched=1 alloc_ra=0x%lx "
		    "tick=%lu gen=0x%08x head=%p data=%p tail=%lu end=%lu "
		    "rx=%u queue=%p now_gen=0x%08x now_head=%p now_end=%lu",
		    skb, (unsigned long)(uintptr_t)e->alloc_ra, e->tick,
		    e->gen, (void *)e->head, (void *)e->data,
		    (unsigned long)e->tail, (unsigned long)e->end,
		    (unsigned int)e->rx, (void *)e->queue,
		    lkpi_skb_gen(s), (void *)s->head, (unsigned long)s->end);
	}
	for (i = 0u; i < SKB_WATCH_EV; i++) {
		const struct skb_watch_ev *ev = &g_watch_ev[i];

		if (ev->skb != skb)
			continue;
		WLOG_INFO("WATCH ev kind=%s skb=%p ra=0x%lx tick=%lu "
		    "gen=0x%08x head=%p data=%p tail=%lu end=%lu queue=%p",
		    ev->kind == 1u ? "realloc" : "free", ev->skb,
		    (unsigned long)(uintptr_t)ev->ra, ev->tick, ev->gen,
		    (void *)ev->head, (void *)ev->data,
		    (unsigned long)ev->tail, (unsigned long)ev->end,
		    (void *)ev->queue);
	}
}
#else
void
skb_watch_report(const void *skb)
{
	(void)skb;
}
#endif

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
	WLOG_INFO("wifi-tput: phase %u census hold live=%lu "
	    "alloc=%lu free=%lu unmatched=%lu replaced=%lu free_owned=%lu "
	    "reused=%lu grave=%u rows=%u wset=%lu wrealloc=%lu wfree=%lu",
	    phase, total, g_hold_alloc, g_hold_free, g_hold_unmatched,
	    g_hold_replaced, g_hold_free_owned, g_hold_reused,
	    g_hold_grave_n, g_hold_n, g_watch_set, g_watch_realloc,
	    g_watch_free);
	for (r = 0u; r < SKBHOLD_ROWS; r++) {
		unsigned int shown = 0u;

		if (ra[r] == NULL)
			continue;
		WLOG_INFO("wifi-tput: phase %u census hold ra=%08lx "
		    "live=%lu", phase, (unsigned long)(uintptr_t)ra[r], cnt[r]);
		/* the first few objects of the largest group, with their own
		 * linkage: a chained object names the list owner, an orphaned
		 * one has no next/prev/queue at all */
		for (i = 0u; i < n && shown < 3u; i++) {
			const struct sk_buff *skb = snap[i].skb;

			if (snap[i].ra != ra[r])
				continue;
			WLOG_INFO("wifi-tput: phase %u census hold obj "
			    "skb=%08lx next=%08lx prev=%08lx queue=%08lx "
			    "len=%u dev=%08lx proto=%04x pkt=%u age_ms=%lu",
			    phase, (unsigned long)(uintptr_t)skb,
			    (unsigned long)(uintptr_t)skb->next,
			    (unsigned long)(uintptr_t)skb->prev,
			    (unsigned long)(uintptr_t)lkpi_skb_queue_owner(skb), skb->len,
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
	WLOG_INFO("wifi-tput: phase %u hold at_ms=%u live=%u "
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
 * (next/prev/queue owner) - enough to see a leak grow and tell a chained object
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
		WLOG_INFO("wifi-tput: mon t=%lums hold live=%u alloc=%lu "
		    "free=%lu unmatched=%lu free_owned=%lu reused=%lu", t_ms, n,
		    g_hold_alloc, g_hold_free, g_hold_unmatched,
		    g_hold_free_owned, g_hold_reused);
		return;
	}
	for (i = 0u; i < n; i++) {
		const struct sk_buff *skb = snap[i].skb;

		if (snap[i].ra != ra[best])
			continue;
		WLOG_INFO("wifi-tput: mon t=%lums hold live=%u top=%08lx "
		    "top_n=%lu alloc=%lu free=%lu unmatched=%lu free_owned=%lu "
		    "reused=%lu first skb=%08lx next=%08lx prev=%08lx "
		    "queue=%08lx len=%u dev=%08lx proto=%04x pkt=%u age_ms=%lu",
		    t_ms, n, (unsigned long)(uintptr_t)ra[best], cnt[best],
		    g_hold_alloc, g_hold_free, g_hold_unmatched,
		    g_hold_free_owned, g_hold_reused,
		    (unsigned long)(uintptr_t)skb,
		    (unsigned long)(uintptr_t)skb->next,
		    (unsigned long)(uintptr_t)skb->prev,
		    (unsigned long)(uintptr_t)lkpi_skb_queue_owner(skb), skb->len,
		    (unsigned long)(uintptr_t)skb->dev,
		    (unsigned int)skb->protocol, (unsigned int)skb->pkt_type,
		    (unsigned long)(lkpi_jiffies() - snap[i].tick));
		return;
	}
}

#else /* !WIFI_SKBHOLD */

unsigned int
skb_hold_lookup(const void *skb, struct skb_hold_info *out)
{
	(void)skb;
	(void)out;
	return SKB_HOLD_NONE;
}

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

void
skb_watch_report(const void *skb)
{
	(void)skb;
}

#endif
