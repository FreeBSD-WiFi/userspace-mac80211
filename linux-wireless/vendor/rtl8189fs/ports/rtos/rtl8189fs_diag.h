/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * @file   rtl8189fs_diag.h
 * @brief  GPL helper declarations for the vendor driver's own queue, security
 *         and AP gauges, plus the station group-key privacy fixup entry point.
 *
 * Ported from the real-cfg80211 precedent's first-party helper
 * (project_linux_wcam freewificam @ 57a7fb13,
 * wireless-drivers/rtl8189fs/ports/rtos/rtl8189fs_diag.h).  The RTOS build
 * links the vendor driver's Linux-facing translation units, but the observation
 * and diagnostic cases live outside that world.  The plain-C structures are
 * shared with the BSD-3 view header so consumers never include this GPL
 * header; this file only adds the GPL getter declarations.
 *
 * GPL-2.0-only: the helper includes the GPL vendor headers, so it lives under
 * linux-wireless/vendor/rtl8189fs/ (the tracked GPL area).
 */

#ifndef RTL8189F_RTOS_DIAG_H
#define RTL8189F_RTOS_DIAG_H

#include "linux80211/rtl8189fs_view.h"

void rtl8189f_diag_get(struct rtl8189f_diag *out);

/* --- the AP role (docs/HANDOFF-8189FTV-RTOS-AP.md) -----------------------
 *
 * The AP's MLME is the vendor's own (autoconf.h defines CONFIG_NATIVEAP_MLME),
 * so the station table that matters is this one.  hostapd's table is not a
 * witness here: this image has no netlink socket, so the vendor's
 * cfg80211_new_sta() indication is a multicast into nothing (ADR
 * 2026-11-10-nl80211-scope, D1) and the daemon never learns of the station.
 *
 * The fields are the vendor record's, named after the GT arm's
 * /proc/net/rtl88XXau/<if>/all_sta_info columns (aid/macid/rate/ba) so the two
 * arms can be compared field by field.  Scalars only: no vendor type crosses.
 */
void rtl8189f_ap_diag_get(struct rtl8189f_ap_diag *out);

/* --- the security state a WPA2 station's receive path turns on ------------
 *
 * The group key's install is the vendor's own decision, and its cfg80211
 * add_key returns 0 even when it took no action (the "Obtain Sta_info fail"
 * path leaves ret at its initial 0).  A host-side rc=0 therefore says nothing
 * about whether the GTK reached the CAM; these are the vendor's own flags, so
 * a boot can say which link is missing instead of inferring it from frames
 * that arrive malformed (docs/HANDOFF-8189FTV-STA-RX.md).  Scalars only.
 */
void rtl8189f_sec_diag_get(struct rtl8189f_sec_diag *out);

/* The station group-key fixup (see obs.c): the vendor's station group-key
 * install leaves dot118021XGrpPrivacy unset, which makes the receive path
 * treat encrypted group frames as plaintext.  The target's
 * ports/hostap_nl80211.c calls it through a weak reference after a group key
 * is installed; the symbol is defined only when this 8189 vendor helper is
 * linked, so images without rtl8189fs link unchanged.
 */
void rtl8189f_grp_privacy_fixup(void);

#endif /* RTL8189F_RTOS_DIAG_H */
