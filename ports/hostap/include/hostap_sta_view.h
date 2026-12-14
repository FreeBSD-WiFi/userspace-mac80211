/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_sta_view.h
 * @brief   Read-only view of hostapd's associated-station table for the case.
 *
 * The AP case needs the station's MAC to ask cfg80211/mac80211 whether the
 * same station is present in the kernel station table.  hostapd is the
 * authority for the MLME's association; this small first-party accessor only
 * returns its first station address without touching the imported tree.
 */
#ifndef HOSTAP_STA_VIEW_H
#define HOSTAP_STA_VIEW_H

int lkpi_hostap_first_sta_mac(unsigned char mac[6]);

#endif /* HOSTAP_STA_VIEW_H */
