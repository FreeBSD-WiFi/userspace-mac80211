/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    skb_geo_probe.c
 * @brief   The skb geometry-op pre-state snapshot: what object did the pool
 *          refuse, who called it, and was the object live/stale/freed?
 *
 * The 2026-12-10 freeze (F2/D1/D2) ended with two
 *   lkpi_skb: geometry op on an object whose pre-state breaks the linear
 *   invariant refused
 * lines and no further output.  The KPI's refusal line names the class but
 * not the object or the caller; the pool's slot/free_ra fields are private to
 * the BSD face, and editing external/linuxkpi would break the pin check.  So
 * this is a link-time wrapper instead: --wrap=lkpi_skb_put/push/reserve
 * redirects the GPL/vendor call sites here, this file reads the object's
 * public fields and the caller's return address, and the real function still
 * decides the refusal and the return value.  The KPI face stays untouched.
 *
 * Output is one-shot per operation (first four), because the aim is the first
 * corrupt object, not a log storm:
 *
 *   GEO bad op=put skb=... gen=0x... head=... data=... tail=... end=...
 *           len=... dlen=... q=... ra=0x...
 *
 * gen=0xf2eef2ee is the pool's release marker (already freed); a live
 * generation with a broken geometry is a stale/reused object, and `ra` is the
 * call site that used it.  The pointer is not dereferenced unless it lies in
 * the image's [__bss_start, __heap_end) window.
 */

#include <stdint.h>

#include "linuxkpi_core.h"
#include "skbuff/skbuff_pool.h"
#include "skb_hold.h"

void usb_console_line(const char *fmt, ...);

#ifndef WIFI_GEOCHK
#define WIFI_GEOCHK	0
#endif
#ifndef WIFI_SKBHOLD
#define WIFI_SKBHOLD	0
#endif

/* read by the monitor/probe watch line; always defined so a non-GEOCHK image
 * links the same report (the wrappers are absent, the counter stays 0) */
volatile uint32_t g_geo_bad;

#if WIFI_GEOCHK

extern char __bss_start[];
extern char __heap_end[];

#if WIFI_SKBHOLD
static void
geo_origin(const struct sk_buff *skb)
{
	struct skb_hold_info hi;
	unsigned int st;
	const char *state;

	st = skb_hold_lookup((const void *)skb, &hi);
	if (st == SKB_HOLD_LIVE)
		state = "live";
	else if (st == SKB_HOLD_FREED)
		state = "freed";
	else
		state = "unknown";
	usb_console_line("GEO origin skb=%p state=%s ra=0x%lx tick=%lu "
	    "gen=0x%08x owner=%p head=%p data=%p tail=%lu end=%lu len=%lu",
	    (void *)skb, state, (unsigned long)(uintptr_t)hi.ra, hi.tick,
	    (unsigned int)hi.gen, (void *)hi.queue, (void *)hi.head,
	    (void *)hi.data, (unsigned long)hi.tail,
	    (unsigned long)hi.end, (unsigned long)hi.len);
}
#else
static void
geo_origin(const struct sk_buff *skb)
{
	(void)skb;
}
#endif

static void
geo_note(struct sk_buff *skb, unsigned int len, const char *op, void *ra)
{
	static unsigned int said_put, said_push, said_reserve;
	static unsigned int said_null, said_outside;
	unsigned int *said;
	uintptr_t base, top, addr;
	int is_push = (op[0] == 'p' && op[2] == 's');
	int is_reserve = (op[0] == 'r');
	int bad = 0;

	if (skb == NULL) {
		if (said_null++ < 4u)
			usb_console_line("GEO bad op=%s skb=NULL ra=0x%lx",
			    op, (unsigned long)(uintptr_t)ra);
		return;
	}

	base = (uintptr_t)__bss_start;
	top = (uintptr_t)__heap_end;
	addr = (uintptr_t)skb;
	if (addr < base || addr >= top) {
		if (said_outside++ < 4u)
			usb_console_line("GEO bad op=%s skb=%p outside-pool "
			    "ra=0x%lx", op, (void *)skb,
			    (unsigned long)(uintptr_t)ra);
		return;
	}

	if (skb->head == NULL || skb->data == NULL ||
	    skb->data < skb->head ||
	    (unsigned int)(skb->data - skb->head) > skb->tail ||
	    skb->tail > skb->end || skb->data_len != 0) {
		bad = 1;
	} else if (is_push) {
		if (len > (unsigned int)(skb->data - skb->head))
			bad = 1;
	} else if (len > skb->end - skb->tail) {
		/* put / reserve consume tailroom */
		bad = 1;
	}

	if (!bad)
		return;

	g_geo_bad++;
	said = is_reserve ? &said_reserve : (is_push ? &said_push : &said_put);
	if ((*said)++ >= 4u)
		return;

	usb_console_line("GEO bad op=%s skb=%p gen=0x%08x head=%p data=%p "
	    "tail=%lu end=%lu len=%lu dlen=%lu q=%p rx=%u next=%p prev=%p "
	    "truesize=%lu ra=0x%lx",
	    op, (void *)skb, skb->_gen, (void *)skb->head, (void *)skb->data,
	    (unsigned long)skb->tail, (unsigned long)skb->end,
	    (unsigned long)skb->len, (unsigned long)skb->data_len,
	    (void *)skb->_queue, (unsigned int)skb->_rx,
	    (void *)skb->next, (void *)skb->prev,
	    (unsigned long)skb->truesize,
	    (unsigned long)(uintptr_t)ra);
	geo_origin(skb);
	skb_watch_report((const void *)skb);
}

extern unsigned char *__real_lkpi_skb_put(struct sk_buff *skb, unsigned int len);
extern void *__real_lkpi_skb_push(struct sk_buff *skb, unsigned int len);
extern void __real_lkpi_skb_reserve(struct sk_buff *skb, unsigned int len);

unsigned char *
__wrap_lkpi_skb_put(struct sk_buff *skb, unsigned int len)
{
	geo_note(skb, len, "put", __builtin_return_address(0));
	return __real_lkpi_skb_put(skb, len);
}

void *
__wrap_lkpi_skb_push(struct sk_buff *skb, unsigned int len)
{
	geo_note(skb, len, "push", __builtin_return_address(0));
	return __real_lkpi_skb_push(skb, len);
}

void
__wrap_lkpi_skb_reserve(struct sk_buff *skb, unsigned int len)
{
	geo_note(skb, len, "reserve", __builtin_return_address(0));
	__real_lkpi_skb_reserve(skb, len);
}

#endif /* WIFI_GEOCHK */
