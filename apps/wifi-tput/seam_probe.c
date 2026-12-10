/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    seam_probe.c
 * @brief   The F4 libusb-seam probes: who holds a spinlock for how long, and
 *          what object reaches the rtw88 C2H handler.
 *
 * The F3 round left two questions the KPI's own messages cannot answer:
 *
 *   1. a 16.8 s wall-clock section entered through lkpi_spin_lock() - the
 *      caller of lkpi_spin_lock was not recorded, so we could not tell a
 *      driver lock (with a libusb call inside it) from a benign long path;
 *   2. the C2H data abort was skb->data + pkt_offset, a wild pointer, with no
 *      record of whether the skb, its data pointer or its cb offset was the
 *      corrupted field.
 *
 * Both are link-time wrappers, the same shape as skb_geo_probe.c: the wrapped
 * function still decides the behavior and its return value; this file only
 * samples the state around it and prints a bounded line. external/linuxkpi
 * and the rtw88 tree stay byte-identical.
 *
 *   SPIN long ra=0x... lock=... us=... nest=... task=...
 *   C2H bad skb=... data=... off=... len=... gen=0x... q=... head=... end=...
 *
 * The spin sample also gives the libusb seam census (ports/libusb) the
 * DAIF depth of the caller: the backend only counts calls it sees enter with
 * os_crit_nest != 0; this wrapper is how a long one gets named.
 *
 * The C2H wrapper drops a skb whose pointer/offset invariant is broken: the
 * object is already corrupt at that point, and letting the handler dereference
 * it is what turned the fault into a park. Dropping keeps the boot alive so
 * the rest of the run can still be read; the counter and the one-shot line
 * are the finding.
 */

#include <stdint.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "linuxkpi_core.h"
#include "skbuff/skbuff_pool.h"
#include "freeze_probe.h"

/* the image's monotonic clock (ports/freertos/board_clock.c); declared
 * here instead of including lkpi_usb_libusb.h, whose clockid_t rename
 * must be parsed before newlib's sys/types.h and this file needs only
 * these two symbols anyway */
extern uint64_t lkpi_port_now_ticks(void);
extern uint32_t lkpi_port_ticks_per_sec(void);

void usb_console_line(const char *fmt, ...);

#ifndef WIFI_SEAM
#define WIFI_SEAM	0
#endif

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

static struct seam_spin seam_spins[SEAM_SPIN_DEPTH];
static unsigned int seam_spin_n;
static unsigned int seam_spin_printed;
static unsigned int seam_c2h_printed;
static unsigned int seam_qtail_printed;
/* read by main.c's census seam line (cumulative; the counters are the
 * observation, the one-shot prints are only the first evidence) */
volatile unsigned long g_seam_qtail_owned;
volatile unsigned long g_seam_spin_long;
volatile unsigned long g_seam_c2h_bad;
static volatile unsigned long seam_c2h_bad;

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
				usb_console_line("SPIN long ra=0x%lx lock=%p "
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
				usb_console_line("SPIN long ra=0x%lx lock=%p "
				    "us=%lu nest=%u task=%s irqsave=1",
				    (unsigned long)(uintptr_t)hit.ra, (void *)l,
				    (unsigned long)us, (unsigned)hit.nest,
				    seam_task());
			}
		}
	}
}

/* --- P3: who hands a skb to a second queue -------------------------------- */

/*
 * The KPI's own guard refuses a double enqueue but only names the class.  The
 * F3 boot's first corruption was exactly that refusal, and the queue that
 * still owned the skb (and the caller) is what says which path handed it out
 * twice.  This wrapper reads the object's public pre-state and the caller RA
 * before the real primitive runs; the real primitive still decides.  It is a
 * link wrap of lkpi_skb_queue_tail rather than CONFIG_LKPI_TXQ_AUDIT because
 * that audit's consumer hooks are not implemented in this tree (the flag
 * alone does not link); the datum is the same one the audit would print.
 */
extern void __real_lkpi_skb_queue_tail(struct sk_buff_head *q,
    struct sk_buff *skb);

void
__wrap_lkpi_skb_queue_tail(struct sk_buff_head *q, struct sk_buff *skb)
{
	void *ra = __builtin_return_address(0);

	if (skb != NULL && skb->_queue != NULL) {
		g_seam_qtail_owned++;
		if (seam_qtail_printed < SEAM_PRINT_MAX) {
			seam_qtail_printed++;
			usb_console_line("QTAIL owned skb=%p q=%p owner=%p "
			    "prev=%p next=%p gen=0x%08x len=%lu ra=0x%lx",
			    (void *)skb, (void *)q, (void *)skb->_queue,
			    (void *)skb->prev, (void *)skb->next, skb->_gen,
			    (unsigned long)skb->len,
			    (unsigned long)(uintptr_t)ra);
		}
	}
	__real_lkpi_skb_queue_tail(q, skb);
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
	if (skb->_gen == LKPI_SKB_FREED_MAGIC) {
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
			usb_console_line("C2H bad why=%s skb=%p data=%p "
			    "head=%p off=%lu len=%lu gen=0x%08x q=%p "
			    "tail=%lu end=%lu ra=0x%lx",
			    why, (void *)skb,
			    skb != NULL ? (void *)skb->data : NULL,
			    skb != NULL ? (void *)skb->head : NULL, off,
			    skb != NULL ? (unsigned long)skb->len : 0ul,
			    skb != NULL ? skb->_gen : 0u,
			    skb != NULL ? (void *)skb->_queue : NULL,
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
typedef int seam_probe_unused;

#endif /* WIFI_SEAM */
