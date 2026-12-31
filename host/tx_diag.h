/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_TX_DIAG_H
#define HOST_TX_DIAG_H

struct net_device;

/*
 * Print a one-shot mac80211 TXQ / BA / station view for the current station.
 * Called from the connect loop when SIGUSR1 asks for a snapshot.  The driver
 * module keeps the private mac80211/rtw88 view in host/tx_diag.c; this entry
 * point dispatches to the matching loaded module.
 */
void host_tx_diag_dump(struct net_device *dev, const unsigned char bssid[6]);

#endif
