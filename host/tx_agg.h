/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_TX_AGG_H
#define HOST_TX_AGG_H

struct net_device;

/*
 * Coalescing hold (microseconds) for the rtw88 data TX workqueue.  Frames
 * continue to enter the mac80211 TXQ while the worker is held, allowing
 * mac80211 to build A-MSDUs from the queued frames and giving downstream
 * USB TX aggregation more to work with.  Zero disables the hold.
 */
#define HOST_TX_AGG_DEFAULT_US 500u

/* Implemented by the generic driver-module loader. */
int host_tx_agg_set_hold(struct net_device *dev, unsigned int hold_us);

#endif /* HOST_TX_AGG_H */
