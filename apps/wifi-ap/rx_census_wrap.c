/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    rx_census_wrap.c
 * @brief   AP diagnostic arm: observe the mac80211 receive entry.
 *
 * The driver hands every received skb to ieee80211_rx_irqsafe().  In the
 * diagnostic profile the link adds --wrap=ieee80211_rx_irqsafe and this file
 * counts management frames before the real mac80211 handler runs, so frames
 * mac80211 later drops are still visible at the boundary.  The counters live
 * in ports/hostap_rx_census.c; the real call is unchanged.
 *
 * Kept in the case's APP objects (the same shape as apps/wifi-join/tx_health.c)
 * so the KPI+hostap link closure does not acquire a dependency on the GPL
 * world's __real_ieee80211_rx_irqsafe.  The Makefile compiles this file only
 * when CONFIG_DIAG_HOSTAP_RX_CENSUS is selected.
 */
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
#include "linuxkpi_core.h"

#include <net/mac80211.h>

#include "hostap_rx_census.h"

extern void __real_ieee80211_rx_irqsafe(struct ieee80211_hw *hw,
    struct sk_buff *skb);

void
__wrap_ieee80211_rx_irqsafe(struct ieee80211_hw *hw, struct sk_buff *skb)
{
	if (skb != NULL)
		hostap_rx_census_note_entry(skb->data, skb->len);
	__real_ieee80211_rx_irqsafe(hw, skb);
}
#endif
