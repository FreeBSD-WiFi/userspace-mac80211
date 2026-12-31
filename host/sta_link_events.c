/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * cfg80211 callback wrappers that turn real host-stack transitions into
 * asynchronous station-link events for wpa_supplicant.
 *
 * The stock nl80211 driver would receive scan-done, association and
 * deauthentication notifications through generic netlink.  This host has no
 * netlink socket, so the same cfg80211 callbacks are intercepted at link
 * time and copied to the station-link event socket.
 */
#include <stddef.h>
#include <string.h>

#include "linuxkpi_core.h"

#include <linux/ieee80211.h>
#include <net/cfg80211.h>

#include "sta_link_proto.h"
#include "sta_link_server.h"

void __real_cfg80211_scan_done(struct cfg80211_scan_request *request, struct cfg80211_scan_info *info);
void __real_cfg80211_rx_assoc_resp(struct net_device *dev, const struct cfg80211_rx_assoc_resp_data *data);
void __real_cfg80211_auth_timeout(struct net_device *dev, const u8 *addr);
void __real_cfg80211_assoc_failure(struct net_device *dev, struct cfg80211_assoc_failure *data);
void __real___cfg80211_disconnected(struct net_device *dev, const u8 *ie, size_t ie_len, u16 reason, bool from_ap);

static int lkpi_assoc_status(const struct cfg80211_rx_assoc_resp_data *data, u8 bssid[6])
{
    int status = 0;

    if (data->links[0].bss != NULL)
        memcpy(bssid, data->links[0].bss->bssid, 6);
    if (data->buf != NULL && data->len >= 24) {
        memcpy(bssid, data->buf + 16, 6);
        if (data->len >= 28)
            status = (int)(data->buf[26] | ((u16)data->buf[27] << 8));
    }
    if (status == 0 && data->links[0].status != 0)
        status = data->links[0].status;
    return status;
}

void __wrap_cfg80211_scan_done(struct cfg80211_scan_request *request, struct cfg80211_scan_info *info)
{
    struct sta_link_event ev;
    int aborted = info != NULL ? info->aborted : 0;

    memset(&ev, 0, sizeof(ev));
    ev.type = STA_LINK_EVT_SCAN_DONE;
    ev.status = aborted;
    __real_cfg80211_scan_done(request, info);
    sta_link_server_post_event(&ev);
}

void __wrap_cfg80211_rx_assoc_resp(struct net_device *dev, const struct cfg80211_rx_assoc_resp_data *data)
{
    struct sta_link_event ev;
    u8 bssid[6];
    int status;

    memset(bssid, 0, sizeof(bssid));
    status = data != NULL ? lkpi_assoc_status(data, bssid) : 0;
    memset(&ev, 0, sizeof(ev));
    memcpy(ev.bssid, bssid, 6);
    ev.status = status;
    ev.type = status == 0 ? STA_LINK_EVT_ASSOC : STA_LINK_EVT_ASSOC_REJECT;
    __real_cfg80211_rx_assoc_resp(dev, data);
    sta_link_server_post_event(&ev);
}

void __wrap_cfg80211_auth_timeout(struct net_device *dev, const u8 *addr)
{
    struct sta_link_event ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = STA_LINK_EVT_ASSOC_REJECT;
    ev.timed_out = 1;
    if (addr != NULL)
        memcpy(ev.bssid, addr, 6);
    __real_cfg80211_auth_timeout(dev, addr);
    sta_link_server_post_event(&ev);
}

void __wrap_cfg80211_assoc_failure(struct net_device *dev, struct cfg80211_assoc_failure *data)
{
    struct sta_link_event ev;
    const u8 *addr = NULL;

    if (data != NULL) {
        if (data->ap_mld_addr != NULL)
            addr = data->ap_mld_addr;
        else if (data->bss[0] != NULL)
            addr = data->bss[0]->bssid;
    }
    memset(&ev, 0, sizeof(ev));
    ev.type = STA_LINK_EVT_ASSOC_REJECT;
    ev.timed_out = data != NULL && data->timeout;
    if (addr != NULL)
        memcpy(ev.bssid, addr, 6);
    __real_cfg80211_assoc_failure(dev, data);
    sta_link_server_post_event(&ev);
}

void __wrap___cfg80211_disconnected(struct net_device *dev, const u8 *ie, size_t ie_len, u16 reason, bool from_ap)
{
    struct sta_link_event ev;
    struct wireless_dev *wdev = dev != NULL ? dev->ieee80211_ptr : NULL;

    memset(&ev, 0, sizeof(ev));
    ev.type = STA_LINK_EVT_DISCONNECT;
    ev.reason = reason;
    ev.locally_generated = from_ap ? 0 : 1;
    if (wdev != NULL && wdev->connected)
        memcpy(ev.bssid, wdev->u.client.connected_addr, 6);
    __real___cfg80211_disconnected(dev, ie, ie_len, reason, from_ap);
    sta_link_server_post_event(&ev);
}
