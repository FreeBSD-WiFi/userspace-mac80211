/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host-side TX aggregation control.
 *
 * mac80211 builds an A-MSDU from frames that are still queued together, and
 * the rtw88 USB driver can combine consecutive frames into one USB transfer
 * only if more than one reaches its queue before the handler drains it.  The
 * host normally feeds the stack one TAP frame at a time, so the mac80211 TX
 * workqueue can wake and drain one frame before the next TAP read completes.
 * Holding that worker briefly lets the TXQ collect frames first.
 *
 * This file is compiled into the loadable rtw88 driver module because it
 * reads the rtw88 device from the netdev; it configures an explicit hold in
 * the host workqueue implementation.  Queueing continues while the worker
 * sleeps, so the mac80211 TXQ collects frames and the driver sees a
 * multi-frame batch.
 */
#include <linux/netdevice.h>
#include <linux/workqueue.h>

#include <net/cfg80211.h>
#include <net/mac80211.h>

#include "ieee80211_i.h"
#include "main.h"

#include "rtw88_host.h"

int rtw88_host_tx_agg_set_hold(struct net_device *dev, unsigned int hold_us)
{
    struct ieee80211_vif *vif;
    struct ieee80211_sub_if_data *sdata;
    struct ieee80211_local *local;
    struct rtw_dev *rtwdev;

    if (dev == NULL || dev->ieee80211_ptr == NULL)
        return -1;
    vif = wdev_to_ieee80211_vif(dev->ieee80211_ptr);
    if (vif == NULL)
        return -1;
    sdata = vif_to_sdata(vif);
    local = sdata->local;
    if (local == NULL || local->hw.priv == NULL)
        return -1;
    rtwdev = local->hw.priv;
    if (rtwdev->tx_wq == NULL)
        return -1;
    if (!lkpi_workqueue_set_batch_us(rtwdev->tx_wq, hold_us))
        return -1;
    return 0;
}
