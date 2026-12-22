/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    seam_probe.c
 * @brief   Queue-surgery and lock probes for the F4/F5 diagnostic arms.
 *
 * The F3 round left two questions the KPI's own messages could not answer:
 * a 16.8 s wall-clock section entered through lkpi_spin_lock, and a C2H data
 * abort with no record of which skb field was already corrupt.
 *
 * F4 added the spin and C2H probes.  F5 adds the queue ledger: the first
 * visible damage is an skb that is still owned by a queue but is being handed
 * to a caller (dequeue), tailed to another queue, or unlinked from a TX list.
 * The KPI guard only says "refused"; the ledger names the queue, the caller's
 * return address, the object's pre-state, and - through skb_hold_lookup() -
 * whether the object was live or already released.
 *
 * Both public entry points and raw __skb_* forms are covered.  A public call
 * does not hold q->lock, so it prints its first-site line immediately.  A raw
 * call runs with q->lock held (rtw88's TX aggregation unlink is one), so it
 * only stores a first-event snapshot; qledger_flush() prints it later from the
 * case's task context.  This keeps console I/O out of the locked caller.
 *
 * All probes are link-time wrappers: the wrapped function still decides the
 * behaviour and its return value.  linuxkpi/ and the rtw88 tree stay
 * byte-identical.
 */

#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "linuxkpi_core.h"
#include "skbuff/skbuff_pool.h"
#include "freeze_probe.h"
#include "skb_hold.h"

/* the image's monotonic clock (ports/freertos/board_clock.c); declared
 * here instead of including lkpi_usb_libusb.h, whose clockid_t rename
 * must be parsed before newlib's sys/types.h and this file needs only
 * these two symbols anyway */
extern uint64_t lkpi_port_now_ticks(void);
extern uint32_t lkpi_port_ticks_per_sec(void);

#include "wifi_log.h"

#ifndef WIFI_SEAM
#define WIFI_SEAM	0
#endif

/* read by main.c's census lines even when the arm is off; the counters are
 * the observation, the one-shot prints are only the first evidence */
volatile unsigned long g_seam_qtail_owned;
volatile unsigned long g_seam_deq_owned;
volatile unsigned long g_seam_unlink_owned;
volatile unsigned long g_seam_spin_long;
volatile unsigned long g_seam_c2h_bad;

#if WIFI_SEAM

#define SEAM_SPIN_DEPTH		8u
#define SEAM_SPIN_LONG_US	20000u
#define SEAM_PRINT_MAX		8u

struct seam_spin {
	spinlock_t	*l;
	void		*ra;
	uint64_t	t0;
	uint32_t	nest;
};

/* one first-event snapshot per raw queue primitive; printed by
 * qledger_flush() from task context, not while the caller holds q->lock */
struct seam_raw_evt {
	unsigned int	armed;
	unsigned int	qlen;
	const void	*q;
	const void	*qnext;
	const void	*qprev;
	const void	*skb;
	const void	*owner;
	const void	*prev;
	const void	*next;
	uint32_t	gen;
	unsigned long	len;
	const void	*ra;
};

static struct seam_spin seam_spins[SEAM_SPIN_DEPTH];
static unsigned int seam_spin_n;
static unsigned int seam_spin_printed;
static unsigned int seam_c2h_printed;
static unsigned int seam_qtail_printed;
static unsigned int seam_deq_printed;
static unsigned int seam_unlink_printed;
static struct seam_raw_evt seam_raw_qtail;
static struct seam_raw_evt seam_raw_deq;
static struct seam_raw_evt seam_raw_unlink;

static uint64_t
seam_now_us(void)
{
	uint32_t hz = lkpi_port_ticks_per_sec();

	return hz != 0u ? lkpi_port_now_ticks() * 1000000ull / (uint64_t)hz :
	    0ull;
}

static const char *
seam_task(void)
{
	const char *name = osThreadGetName(osThreadGetId());

	return name != NULL ? name : "?";
}

#if WIFI_SKBHOLD
static void
seam_origin(const char *tag, const struct sk_buff *skb)
{
	struct skb_hold_info hi;
	unsigned int st;
	const char *state;

	if (skb == NULL)
		return;
	st = skb_hold_lookup((const void *)skb, &hi);
	if (st == SKB_HOLD_LIVE)
		state = "live";
	else if (st == SKB_HOLD_FREED)
		state = "freed";
	else
		state = "unknown";
	WLOG_INFO("%s origin skb=%p state=%s ra=0x%lx tick=%lu "
	    "gen=0x%08x owner=%p head=%p data=%p tail=%lu end=%lu len=%lu",
	    tag, (void *)skb, state, (unsigned long)(uintptr_t)hi.ra,
	    hi.tick, (unsigned int)hi.gen, (void *)hi.queue,
	    (void *)hi.head, (void *)hi.data, (unsigned long)hi.tail,
	    (unsigned long)hi.end, (unsigned long)hi.len);
}
#else
static void
seam_origin(const char *tag, const struct sk_buff *skb)
{
	(void)tag;
	(void)skb;
}
#endif

static void
seam_raw_capture(struct seam_raw_evt *e, struct sk_buff_head *q,
    const struct sk_buff *skb, const void *ra, unsigned int qlen,
    const void *qnext, const void *qprev)
{
	if (e->armed)
		return;
	e->qlen = qlen;
	e->q = q;
	e->qnext = qnext;
	e->qprev = qprev;
	e->skb = skb;
	e->owner = skb != NULL ? lkpi_skb_queue_owner(skb) : NULL;
	e->prev = skb != NULL ? skb->prev : NULL;
	e->next = skb != NULL ? skb->next : NULL;
	e->gen = skb != NULL ? lkpi_skb_gen(skb) : 0u;
	e->len = skb != NULL ? skb->len : 0ul;
	e->ra = ra;
	e->armed = 1u;
}

static int
seam_raw_take(struct seam_raw_evt *dst, struct seam_raw_evt *src)
{
	os_critical_state_t st = osCriticalEnter();
	int got = 0;

	if (src->armed) {
		*dst = *src;
		src->armed = 0u;
		got = 1;
	}
	osCriticalExit(st);
	return got;
}

static void
seam_raw_print(const char *kind, const struct seam_raw_evt *e)
{
	WLOG_INFO("%s owned raw=1 q=%p qlen=%u qnext=%p qprev=%p "
	    "skb=%p owner=%p prev=%p next=%p gen=0x%08x len=%lu ra=0x%lx",
	    kind, (void *)e->q, e->qlen, (void *)e->qnext, (void *)e->qprev,
	    (void *)e->skb, (void *)e->owner, (void *)e->prev,
	    (void *)e->next, (unsigned int)e->gen, e->len,
	    (unsigned long)(uintptr_t)e->ra);
	seam_origin(kind, (const struct sk_buff *)e->skb);
}

/* --- P2: the spinlock caller and its wall time ---------------------------- */

void __real_lkpi_spin_lock(spinlock_t *l);
void __real_lkpi_spin_unlock(spinlock_t *l);

void
__wrap_lkpi_spin_lock(spinlock_t *l)
{
	if (seam_spin_n < SEAM_SPIN_DEPTH) {
		struct seam_spin *e = &seam_spins[seam_spin_n++];

		e->l = l;
		e->ra = __builtin_return_address(0);
		e->t0 = seam_now_us();
		e->nest = os_crit_nest;
	}
	__real_lkpi_spin_lock(l);
}

void
__wrap_lkpi_spin_unlock(spinlock_t *l)
{
	struct seam_spin hit;
	unsigned int i;
	int found = 0;

	for (i = seam_spin_n; i > 0u; i--) {
		if (seam_spins[i - 1u].l == l) {
			hit = seam_spins[i - 1u];
			seam_spins[i - 1u] = seam_spins[--seam_spin_n];
			found = 1;
			break;
		}
	}
	__real_lkpi_spin_unlock(l);

	if (found && hit.t0 != 0u) {
		uint64_t now = seam_now_us();
		uint64_t us = now > hit.t0 ? now - hit.t0 : 0u;

		if (us > SEAM_SPIN_LONG_US) {
			g_seam_spin_long++;
			if (seam_spin_printed < SEAM_PRINT_MAX) {
				seam_spin_printed++;
				WLOG_INFO("SPIN long ra=0x%lx lock=%p "
				    "us=%lu nest=%u task=%s",
				    (unsigned long)(uintptr_t)hit.ra, (void *)l,
				    (unsigned long)us, (unsigned)hit.nest,
				    seam_task());
			}
		}
	}
}

/*
 * The irqsave variant is a separate function (the caller carries the saved
 * flags), and it is the one the F4 boot1's 18.1 s section was entered
 * through: last_ra=0xa0211ac = lkpi_spin_lock_irqsave. Without this pair the
 * long section's caller is still unnamed, so wrap it the same way.
 */
unsigned long long __real_lkpi_spin_lock_irqsave(spinlock_t *l);
void __real_lkpi_spin_unlock_irqrestore(spinlock_t *l,
    unsigned long long flags);

unsigned long long
__wrap_lkpi_spin_lock_irqsave(spinlock_t *l)
{
	if (seam_spin_n < SEAM_SPIN_DEPTH) {
		struct seam_spin *e = &seam_spins[seam_spin_n++];

		e->l = l;
		e->ra = __builtin_return_address(0);
		e->t0 = seam_now_us();
		e->nest = os_crit_nest;
	}
	return __real_lkpi_spin_lock_irqsave(l);
}

void
__wrap_lkpi_spin_unlock_irqrestore(spinlock_t *l, unsigned long long flags)
{
	struct seam_spin hit;
	unsigned int i;
	int found = 0;

	for (i = seam_spin_n; i > 0u; i--) {
		if (seam_spins[i - 1u].l == l) {
			hit = seam_spins[i - 1u];
			seam_spins[i - 1u] = seam_spins[--seam_spin_n];
			found = 1;
			break;
		}
	}
	__real_lkpi_spin_unlock_irqrestore(l, flags);

	if (found && hit.t0 != 0u) {
		uint64_t now = seam_now_us();
		uint64_t us = now > hit.t0 ? now - hit.t0 : 0u;

		if (us > SEAM_SPIN_LONG_US) {
			g_seam_spin_long++;
			if (seam_spin_printed < SEAM_PRINT_MAX) {
				seam_spin_printed++;
				WLOG_INFO("SPIN long ra=0x%lx lock=%p "
				    "us=%lu nest=%u task=%s irqsave=1",
				    (unsigned long)(uintptr_t)hit.ra, (void *)l,
				    (unsigned long)us, (unsigned)hit.nest,
				    seam_task());
			}
		}
	}
}

/* --- P3: queue surgery ledger --------------------------------------------- */

/*
 * The KPI guard refuses a double enqueue but only names the class.  The F3
 * boot's first corruption was exactly that refusal; the queue that still
 * owned the skb (and the caller) is what says which path handed it out twice.
 * This wrapper reads the object's public pre-state and the caller RA before
 * the real primitive runs; the real primitive still decides.  It is a link
 * wrap rather than CONFIG_LKPI_TXQ_AUDIT because that audit's consumer hooks
 * are not implemented in this tree (the flag alone does not link).
 */
extern void __real_lkpi_skb_queue_tail(struct sk_buff_head *q,
    struct sk_buff *skb);
extern void __real_lkpi_skb_do_queue_tail(struct sk_buff_head *q,
    struct sk_buff *skb);

static void
seam_qtail_note(struct sk_buff_head *q, struct sk_buff *skb, const void *ra,
    unsigned int qlen, const void *qnext, const void *qprev, int raw)
{
	if (skb == NULL || lkpi_skb_queue_owner(skb) == NULL)
		return;
	g_seam_qtail_owned++;
	if (raw) {
		seam_raw_capture(&seam_raw_qtail, q, skb, ra, qlen, qnext,
		    qprev);
		return;
	}
	if (seam_qtail_printed >= SEAM_PRINT_MAX)
		return;
	seam_qtail_printed++;
	WLOG_INFO("QTAIL owned skb=%p q=%p owner=%p prev=%p next=%p "
	    "gen=0x%08x len=%lu ra=0x%lx task=%s",
	    (void *)skb, (void *)q, (void *)lkpi_skb_queue_owner(skb),
	    (void *)skb->prev, (void *)skb->next, lkpi_skb_gen(skb),
	    (unsigned long)skb->len,
	    (unsigned long)(uintptr_t)ra, seam_task());
	WLOG_INFO("QTAIL queue q=%p qlen=%u next=%p prev=%p",
	    (void *)q, qlen, (void *)qnext, (void *)qprev);
	seam_origin("QTAIL", skb);
}

void
__wrap_lkpi_skb_queue_tail(struct sk_buff_head *q, struct sk_buff *skb)
{
	unsigned int qlen = q != NULL ? (unsigned int)q->qlen : 0u;
	const void *qnext = q != NULL ? q->next : NULL;
	const void *qprev = q != NULL ? q->prev : NULL;

	seam_qtail_note(q, skb, __builtin_return_address(0), qlen, qnext,
	    qprev, 0);
	__real_lkpi_skb_queue_tail(q, skb);
}

void
__wrap_lkpi_skb_do_queue_tail(struct sk_buff_head *q, struct sk_buff *skb)
{
	unsigned int qlen = q != NULL ? (unsigned int)q->qlen : 0u;
	const void *qnext = q != NULL ? q->next : NULL;
	const void *qprev = q != NULL ? q->prev : NULL;

	seam_qtail_note(q, skb, __builtin_return_address(0), qlen, qnext,
	    qprev, 1);
	__real_lkpi_skb_do_queue_tail(q, skb);
}

extern struct sk_buff *__real_lkpi_skb_dequeue(struct sk_buff_head *q);
extern struct sk_buff *__real_lkpi_skb_do_dequeue(struct sk_buff_head *q);

static void
seam_deq_note(struct sk_buff_head *q, struct sk_buff *skb, const void *ra,
    unsigned int qlen, const void *qnext, const void *qprev, int raw)
{
	if (skb == NULL || lkpi_skb_queue_owner(skb) == NULL)
		return;
	g_seam_deq_owned++;
	if (raw) {
		seam_raw_capture(&seam_raw_deq, q, skb, ra, qlen, qnext, qprev);
		return;
	}
	if (seam_deq_printed >= SEAM_PRINT_MAX)
		return;
	seam_deq_printed++;
	WLOG_INFO("DEQ owned fn=deq q=%p qlen=%u qnext=%p skb=%p "
	    "owner=%p prev=%p next=%p gen=0x%08x len=%lu ra=0x%lx task=%s",
	    (void *)q, qlen, (void *)qnext, (void *)skb,
	    (void *)lkpi_skb_queue_owner(skb), (void *)skb->prev,
	    (void *)skb->next, lkpi_skb_gen(skb), (unsigned long)skb->len,
	    (unsigned long)(uintptr_t)ra, seam_task());
	seam_origin("DEQ", skb);
}

struct sk_buff *
__wrap_lkpi_skb_dequeue(struct sk_buff_head *q)
{
	struct sk_buff *skb;
	unsigned int qlen = q != NULL ? (unsigned int)q->qlen : 0u;
	const void *qnext = q != NULL ? q->next : NULL;
	const void *qprev = q != NULL ? q->prev : NULL;

	skb = __real_lkpi_skb_dequeue(q);
	seam_deq_note(q, skb, __builtin_return_address(0), qlen, qnext,
	    qprev, 0);
	return skb;
}

struct sk_buff *
__wrap_lkpi_skb_do_dequeue(struct sk_buff_head *q)
{
	struct sk_buff *skb;
	unsigned int qlen = q != NULL ? (unsigned int)q->qlen : 0u;
	const void *qnext = q != NULL ? q->next : NULL;
	const void *qprev = q != NULL ? q->prev : NULL;

	skb = __real_lkpi_skb_do_dequeue(q);
	seam_deq_note(q, skb, __builtin_return_address(0), qlen, qnext,
	    qprev, 1);
	return skb;
}

extern void __real_lkpi_skb_unlink(struct sk_buff *skb,
    struct sk_buff_head *q);
extern void __real_lkpi_skb_do_unlink(struct sk_buff *skb,
    struct sk_buff_head *q);

static void
seam_unlink_note(struct sk_buff_head *q, struct sk_buff *skb, const void *ra,
    int raw)
{
	if (skb == NULL || lkpi_skb_queue_owner(skb) == NULL)
		return;
	g_seam_unlink_owned++;
	if (raw) {
		seam_raw_capture(&seam_raw_unlink, q, skb, ra,
		    q != NULL ? (unsigned int)q->qlen : 0u,
		    q != NULL ? q->next : NULL,
		    q != NULL ? q->prev : NULL);
		return;
	}
	if (seam_unlink_printed >= SEAM_PRINT_MAX)
		return;
	seam_unlink_printed++;
	WLOG_INFO("UNLINK owned fn=unlink q=%p skb=%p owner=%p "
	    "prev=%p next=%p gen=0x%08x len=%lu ra=0x%lx task=%s",
	    (void *)q, (void *)skb, (void *)lkpi_skb_queue_owner(skb),
	    (void *)skb->prev, (void *)skb->next, lkpi_skb_gen(skb),
	    (unsigned long)skb->len,
	    (unsigned long)(uintptr_t)ra, seam_task());
	seam_origin("UNLINK", skb);
}

void
__wrap_lkpi_skb_unlink(struct sk_buff *skb, struct sk_buff_head *q)
{
	__real_lkpi_skb_unlink(skb, q);
	seam_unlink_note(q, skb, __builtin_return_address(0), 0);
}

void
__wrap_lkpi_skb_do_unlink(struct sk_buff *skb, struct sk_buff_head *q)
{
	__real_lkpi_skb_do_unlink(skb, q);
	seam_unlink_note(q, skb, __builtin_return_address(0), 1);
}

/* Called from the case thread / monitor: print the raw first-event snapshots
 * after the caller has released q->lock. */
void
qledger_flush(void)
{
	struct seam_raw_evt e;

	if (seam_raw_take(&e, &seam_raw_qtail))
		seam_raw_print("QTAIL", &e);
	if (seam_raw_take(&e, &seam_raw_deq))
		seam_raw_print("DEQ", &e);
	if (seam_raw_take(&e, &seam_raw_unlink))
		seam_raw_print("UNLINK", &e);
}

/* --- P4: the C2H object pre-check ----------------------------------------- */

struct rtw_dev;

extern void __real_rtw_fw_c2h_cmd_handle(struct rtw_dev *rtwdev,
    struct sk_buff *skb);

extern char __bss_start[];
extern char __heap_end[];

/*
 * The C2H handler computes c2h = skb->data + *((u32 *)skb->cb) and reads
 * c2h->id. Every field that expression touches is checked here, plus the
 * pool's freed marker and the queue owner the F3 corruption named. Returns 0
 * with the reason in *why when the object cannot be handed to the handler.
 */
static int
seam_c2h_ok(struct sk_buff *skb, const char **why, unsigned long *off_out)
{
	uintptr_t base = (uintptr_t)__bss_start;
	uintptr_t top = (uintptr_t)__heap_end;
	uintptr_t head, data;
	uint32_t off = 0u;

	*off_out = 0u;
	if (skb == NULL) {
		*why = "null";
		return 0;
	}
	if ((uintptr_t)skb < base || (uintptr_t)skb >= top) {
		*why = "skb-outside-pool";
		return 0;
	}
	if (skb->head == NULL) {
		*why = "null-head";
		return 0;
	}
	head = (uintptr_t)skb->head;
	data = (uintptr_t)skb->data;
	if (data < head) {
		*why = "data-before-head";
		return 0;
	}
	if (skb->tail > skb->end || (data - head) > skb->tail) {
		*why = "geometry";
		return 0;
	}
	if (lkpi_skb_gen(skb) == LKPI_SKB_FREED_MAGIC) {
		*why = "freed";
		return 0;
	}
	/* the C2H offset was written into cb by rx_irqsafe; read it safely */
	memcpy(&off, skb->cb, sizeof(off));
	*off_out = (unsigned long)off;
	if (off > skb->len || (skb->len - off) < 2u) {
		*why = "offset-outside-len";
		return 0;
	}
	if (data + off + 2u > head + skb->end) {
		*why = "offset-outside-buffer";
		return 0;
	}
	*why = "ok";
	return 1;
}

void
__wrap_rtw_fw_c2h_cmd_handle(struct rtw_dev *rtwdev, struct sk_buff *skb)
{
	const char *why = "?";
	unsigned long off = 0u;
	void *ra = __builtin_return_address(0);

	if (!seam_c2h_ok(skb, &why, &off)) {
		g_seam_c2h_bad++;
		if (seam_c2h_printed < SEAM_PRINT_MAX) {
			seam_c2h_printed++;
			WLOG_INFO("C2H bad why=%s skb=%p data=%p "
			    "head=%p off=%lu len=%lu gen=0x%08x q=%p "
			    "tail=%lu end=%lu ra=0x%lx",
			    why, (void *)skb,
			    skb != NULL ? (void *)skb->data : NULL,
			    skb != NULL ? (void *)skb->head : NULL, off,
			    skb != NULL ? (unsigned long)skb->len : 0ul,
			    skb != NULL ? lkpi_skb_gen(skb) : 0u,
			    skb != NULL ? (void *)lkpi_skb_queue_owner(skb) : NULL,
			    skb != NULL ? (unsigned long)skb->tail : 0ul,
			    skb != NULL ? (unsigned long)skb->end : 0ul,
			    (unsigned long)(uintptr_t)ra);
		}
		return;	/* already corrupt: do not dereference it */
	}
	__real_rtw_fw_c2h_cmd_handle(rtwdev, skb);
}

#else /* !WIFI_SEAM */

/* the wrappers are absent from a non-SEAM image; the app still links */
void
qledger_flush(void)
{
}

typedef int seam_probe_unused;

#endif /* WIFI_SEAM */
