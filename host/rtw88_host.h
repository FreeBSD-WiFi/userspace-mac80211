/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_RTW88_HOST_H
#define HOST_RTW88_HOST_H

struct net_device;

int rtw88_host_tx_agg_set_hold(struct net_device *dev, unsigned int hold_us);
void rtw88_host_tx_diag_dump(struct net_device *dev, const unsigned char bssid[6]);

#endif /* HOST_RTW88_HOST_H */
