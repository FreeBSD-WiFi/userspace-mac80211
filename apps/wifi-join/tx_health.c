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
extern void __real_ieee80211_rx_irqsafe(struct ieee80211_hw *hw,
    struct sk_buff *skb);

/* T2 air census: the tx status carries the driver's report (the MCS it used,
 * whether the frame left as part of an A-MPDU); the rx status carries what
 * the device reported for the received frame.  Both are read, never changed. */
static void
wifi_air_tx_note(struct sk_buff *skb)
{
	const struct ieee80211_tx_info *info;
	unsigned int i;

	if (skb == NULL)
		return;
	info = IEEE80211_SKB_CB(skb);
	g_tx.air_tx_n++;
	if ((info->flags & IEEE80211_TX_STAT_AMPDU) != 0U)
		g_tx.air_tx_ampdu++;
	for (i = 0; i < IEEE80211_TX_MAX_RATES; i++) {
		if (info->status.rates[i].idx < 0)
			break;
		if ((info->status.rates[i].flags & IEEE80211_TX_RC_MCS) != 0U) {
			unsigned int m = (unsigned int)info->status.rates[i].idx;

			if (m < 32U)
				g_tx.air_tx_mcs[m]++;
			return;
		}
	}
	if (info->status.rates[0].idx >= 0)
		g_tx.air_tx_legacy++;
}

static void
wifi_air_rx_note(struct sk_buff *skb)
{
	const struct ieee80211_rx_status *rx;

	if (skb == NULL)
		return;
	rx = IEEE80211_SKB_RXCB(skb);
	g_tx.air_rx_n++;
	if ((rx->flag & RX_FLAG_AMPDU_DETAILS) != 0U)
		g_tx.air_rx_ampdu++;
	if ((rx->enc_flags & RX_ENC_FLAG_SHORT_GI) != 0U)
		g_tx.air_rx_sgi++;
	if (rx->encoding == RX_ENC_HT || rx->encoding == RX_ENC_VHT) {
		unsigned int m = rx->rate_idx;

		if (m < 32U)
			g_tx.air_rx_mcs[m]++;
		else
			g_tx.air_rx_legacy++;
	} else {
		g_tx.air_rx_legacy++;
	}
}

/* AIR=1 seam: the GPL world's rx entry.  The wrapper is only linked when the
 * build adds --wrap=ieee80211_rx_irqsafe, so a delivery image pays nothing. */
void
__wrap_ieee80211_rx_irqsafe(struct ieee80211_hw *hw, struct sk_buff *skb)
{
	wifi_air_rx_note(skb);
	__real_ieee80211_rx_irqsafe(hw, skb);
}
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
	wifi_air_tx_note(skb);
	__real_ieee80211_tx_status_irqsafe(hw, skb);
}

/* mac80211's processing of one handed-off status (the tasklet's entry) */
void
__wrap_ieee80211_tx_status_skb(struct ieee80211_hw *hw, struct sk_buff *skb)
{
	const struct ieee80211_hdr *hdr;

	g_tx.tx_skb++;
	wifi_air_tx_note(skb);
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
	if (skb != NULL) {
		g_tx.deq_frames++;
		/* BA-operational marker, set by mac80211 only inside an
		 * A-MPDU session (see tx_health.h). */
		if ((IEEE80211_SKB_CB(skb)->flags &
		     IEEE80211_TX_CTL_AMPDU) != 0u)
			g_tx.deq_ampdu++;
	}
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
