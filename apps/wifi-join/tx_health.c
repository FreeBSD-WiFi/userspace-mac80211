/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    tx_health.c
 * @brief   The transmit path's health counters, as link seams.
 *
 * Two jobs, one file, because both are the same question asked from two ends:
 *
 *  1. The dequeue bracket. mac80211's ieee80211_tx_dequeue() starts with
 *     WARN_ON_ONCE(softirq_count() == 0): on Linux the driver pulls a frame
 *     from the TXQ in softirq context. On this port the driver's pull runs in a
 *     driver work item, which is a deferred transmit context all the same, and
 *     the LinuxKPI face keeps lkpi_tx_dequeue_depth for exactly this answer.
 *     Without the bracket the WARN fires once on the first data frame and the
 *     "no WARN" verdict cannot be judged true.
 *
 *  2. The counters that separate the possible transmit stalls when the data
 *     path stops: frames still leave mac80211 (deq_frames) or the queue is
 *     empty; the driver hands transmit statuses back (tx_irq) and mac80211
 *     processes them (tx_skb); the queue door closes (stop_queue) and reopens
 *     (wake_queue). Shape taken from the reference line
 *     (project_linux_wcam/freewificam components/liblinux80211/tx_health.c at
 *     pin 57a7fb13, BSD-3-Clause), trimmed to the generic counters: the
 *     iwlwifi/AP-only parts stay out.
 *
 * Link seams: the build adds --wrap for the four symbols, so the stack and the
 * driver keep their own bytes and this file only observes.
 */

#include "linuxkpi_core.h"

#include <net/mac80211.h>

#include "tx_health.h"

extern unsigned int lkpi_tx_dequeue_depth;

static struct wifi_tx_census g_tx;

void
wifi_tx_census_get(struct wifi_tx_census *out)
{
	if (out != NULL)
		*out = g_tx;
}

extern void __real_ieee80211_tx_status_irqsafe(struct ieee80211_hw *hw,
    struct sk_buff *skb);
extern void __real_ieee80211_tx_status_skb(struct ieee80211_hw *hw,
    struct sk_buff *skb);
extern void __real_ieee80211_stop_queue(struct ieee80211_hw *hw, int queue);
extern void __real_ieee80211_wake_queue(struct ieee80211_hw *hw, int queue);
extern struct sk_buff *__real_ieee80211_tx_dequeue(struct ieee80211_hw *hw,
    struct ieee80211_txq *txq);

/* the driver's handoff: rtw88's USB completion path queues the skb and
 * schedules mac80211's tasklet through this entry */
void
__wrap_ieee80211_tx_status_irqsafe(struct ieee80211_hw *hw, struct sk_buff *skb)
{
	g_tx.tx_irq++;
	__real_ieee80211_tx_status_irqsafe(hw, skb);
}

/* mac80211's processing of one handed-off status (the tasklet's entry) */
void
__wrap_ieee80211_tx_status_skb(struct ieee80211_hw *hw, struct sk_buff *skb)
{
	const struct ieee80211_hdr *hdr;

	g_tx.tx_skb++;
	if (skb != NULL && skb->data != NULL) {
		hdr = (const struct ieee80211_hdr *)skb->data;
		if (ieee80211_is_mgmt(hdr->frame_control))
			g_tx.status_mgmt++;
		else if (ieee80211_is_data(hdr->frame_control))
			g_tx.status_data++;
	}
	__real_ieee80211_tx_status_skb(hw, skb);
}

/* the driver's pull from mac80211: if this stops being called, frames are
 * stuck in the stack's queues rather than in the driver */
struct sk_buff *
__wrap_ieee80211_tx_dequeue(struct ieee80211_hw *hw, struct ieee80211_txq *txq)
{
	struct sk_buff *skb;

	lkpi_tx_dequeue_depth++;
	g_tx.deq_calls++;
	skb = __real_ieee80211_tx_dequeue(hw, txq);
	lkpi_tx_dequeue_depth--;
	if (skb != NULL)
		g_tx.deq_frames++;
	return skb;
}

/* The public queue-door entries: a driver that stops a queue because its own
 * ring is full calls this. On the rtw88 USB path nothing references these two
 * entries, so --gc-sections drops the wrappers and their counters cannot be
 * read: a zero here would mean "not observable", not "the queue never
 * stopped". mac80211's own stops go through the _by_reason helpers (declared
 * in the stack's private header, not wrapped here); the dequeue counters above
 * cover the empty-queue case those would explain. The wrappers stay so a path
 * that does use the public entries is counted the day it appears. */
void
__wrap_ieee80211_stop_queue(struct ieee80211_hw *hw, int queue)
{
	g_tx.stop_queue++;
	__real_ieee80211_stop_queue(hw, queue);
}

void
__wrap_ieee80211_wake_queue(struct ieee80211_hw *hw, int queue)
{
	g_tx.wake_queue++;
	__real_ieee80211_wake_queue(hw, queue);
}
