/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The host build's transmit-dequeue context bracket.
 *
 * mac80211's ieee80211_tx_dequeue() starts with
 * WARN_ON_ONCE(softirq_count() == 0): on a board the driver pulls a frame
 * from its TXQ in a deferred (softirq-like) context.  LinuxKPI exposes
 * lkpi_tx_dequeue_depth for that fact; the host binary brackets the one
 * symbol here instead of linking a separate health-counter module.
 */
#include "linuxkpi_core.h"

#include <net/mac80211.h>

extern unsigned int lkpi_tx_dequeue_depth;
extern struct sk_buff *__real_ieee80211_tx_dequeue(struct ieee80211_hw *hw, struct ieee80211_txq *txq);

struct sk_buff *__wrap_ieee80211_tx_dequeue(struct ieee80211_hw *hw, struct ieee80211_txq *txq)
{
    struct sk_buff *skb;

    lkpi_tx_dequeue_depth++;
    skb = __real_ieee80211_tx_dequeue(hw, txq);
    lkpi_tx_dequeue_depth--;
    return skb;
}

/*
 * Driver shared objects are dynamically loaded, so the executable's
 * --wrap=ieee80211_tx_dequeue does not rewrite their calls.  The driver build
 * maps the symbol to this exported entry point, which keeps the same dequeue
 * context bracket around the real mac80211 function.
 */
struct sk_buff *host_ieee80211_tx_dequeue(struct ieee80211_hw *hw, struct ieee80211_txq *txq)
{
    struct sk_buff *skb;

    lkpi_tx_dequeue_depth++;
    skb = __real_ieee80211_tx_dequeue(hw, txq);
    lkpi_tx_dequeue_depth--;
    return skb;
}
