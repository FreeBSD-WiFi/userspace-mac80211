/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The host build's transmit-dequeue context bracket.
 *
 * mac80211's ieee80211_tx_dequeue() starts with
 * WARN_ON_ONCE(softirq_count() == 0): on a board the driver pulls a frame
 * from its TXQ in a deferred (softirq-like) context.  LinuxKPI exposes
 * lkpi_tx_dequeue_depth for that fact; the RTOS station images bracket the
 * call with a link-time --wrap in apps/wifi-join/tx_health.c.  The host
 * binary has no station app, so it brackets the one symbol here instead of
 * linking the whole health-counter module.
 */
#include "linuxkpi_core.h"

#include <net/mac80211.h>

extern unsigned int lkpi_tx_dequeue_depth;
extern struct sk_buff *__real_ieee80211_tx_dequeue(struct ieee80211_hw *hw,
    struct ieee80211_txq *txq);

struct sk_buff *
__wrap_ieee80211_tx_dequeue(struct ieee80211_hw *hw, struct ieee80211_txq *txq)
{
	struct sk_buff *skb;

	lkpi_tx_dequeue_depth++;
	skb = __real_ieee80211_tx_dequeue(hw, txq);
	lkpi_tx_dequeue_depth--;
	return skb;
}
