/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    tx_health.h
 * @brief   The transmit path's health counters, as the radio cases read them.
 *
 * The counters are link seams (see tx_health.c): the stack and the driver keep
 * their own behaviour, the port states what it observes. The numbers are
 * observations only - no data-path decision reads them.
 */

#ifndef WIFI_TX_HEALTH_H
#define WIFI_TX_HEALTH_H

/* The face's own struct (external/linuxkpi/include/linux80211/hostap_ap.h) has
 * no field for the driver->mac80211 handoff, and the pinned external face is
 * not ours to edit, so the census is stated here instead of being squeezed
 * into the face's iwl-specific slots. */
struct wifi_tx_census {
	unsigned long	tx_irq;		/* ieee80211_tx_status_irqsafe calls */
	unsigned long	tx_skb;		/* ieee80211_tx_status_skb calls */
	unsigned long	status_mgmt;	/* ... of which management frames */
	unsigned long	status_data;	/* ... of which data frames */
	unsigned long	deq_calls;	/* ieee80211_tx_dequeue calls */
	unsigned long	deq_frames;	/* ... that returned a frame */
	unsigned long	stop_queue;	/* public ieee80211_stop_queue calls */
	unsigned long	wake_queue;	/* public ieee80211_wake_queue calls */
	/*
	 * T2 air census (AIR=1 arm): the rate/aggregation shape the stack sees.
	 * tx side from the tx status, rx side from the rx status (the rx seam is
	 * only wrapped in an AIR=1 build; zero otherwise).  MCS index histogram:
	 * HT/VHT index 0..31; legacy frames counted separately.  Observation
	 * only, no data-path decision reads them.
	 */
	unsigned long	air_tx_n;
	unsigned long	air_tx_ampdu;
	unsigned long	air_tx_legacy;
	unsigned long	air_tx_mcs[32];
	unsigned long	air_rx_n;
	unsigned long	air_rx_ampdu;
	unsigned long	air_rx_legacy;
	unsigned long	air_rx_mcs[32];
	/* RX GI census (T2 down-residual arm, 2026-12-13): how many of the
	 * received frames carried RX_FLAG_SHORT_GI.  The 8.2% downlink residual
	 * is priced as MCS14 vs MCS15; whether the AP's rate to the DUT also
	 * differs in GI is the other half of the same rate question, and the
	 * driver's rx status is the only place it can be read. */
	unsigned long	air_rx_sgi;
	/* TX BA state seen at the dequeue handoff: mac80211 sets
	 * IEEE80211_TX_CTL_AMPDU on a frame only when the TID's BA session is
	 * operational, so a nonzero delta is first-party proof that TX BA is
	 * up (rtw88's own tx status clears that flag). */
	unsigned long	deq_ampdu;
};

void wifi_tx_census_get(struct wifi_tx_census *out);

#endif /* WIFI_TX_HEALTH_H */
