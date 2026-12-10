/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    tx_dequeue_ctx.c
 * @brief   The mac80211 iTXQ dequeue's deferred-context marker.
 *
 * mac80211's ieee80211_tx_dequeue() starts with
 * WARN_ON_ONCE(softirq_count() == 0): on Linux the driver pulls a frame from
 * the TXQ in softirq context. On this port the driver's pull runs in a driver
 * work item, which is a deferred transmit context all the same. The LinuxKPI
 * face keeps lkpi_tx_dequeue_depth for exactly this answer (see
 * external/linuxkpi/linuxkpi_netdev.c around the NAPI depth), and the
 * reference port brackets the dequeue with it. Without the bracket the WARN
 * fires once on the first data frame and E7 ("no WARN") cannot be judged true.
 *
 * The wrapper is link-time only: the build adds
 * -Wl,--wrap=ieee80211_tx_dequeue, so the call in the driver reaches this
 * function and the real body stays untouched.
 */

#include "linuxkpi_core.h"

struct ieee80211_hw;
struct ieee80211_txq;
struct sk_buff;

extern unsigned int lkpi_tx_dequeue_depth;

struct sk_buff *__real_ieee80211_tx_dequeue(struct ieee80211_hw *hw,
    struct ieee80211_txq *txq);

struct sk_buff *
__wrap_ieee80211_tx_dequeue(struct ieee80211_hw *hw,
    struct ieee80211_txq *txq)
{
	struct sk_buff *skb;

	lkpi_tx_dequeue_depth++;
	skb = __real_ieee80211_tx_dequeue(hw, txq);
	lkpi_tx_dequeue_depth--;
	return skb;
}
