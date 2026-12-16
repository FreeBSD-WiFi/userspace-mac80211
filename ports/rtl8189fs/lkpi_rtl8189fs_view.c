/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    lkpi_rtl8189fs_view.c
 * @brief   First-party bridge to the GPL rtl8189fs observation helpers.
 *
 * The GPL helper (linux-wireless/vendor/rtl8189fs/ports/rtos/obs.c) owns the
 * reads into the vendor driver's adapter/stapriv; this BSD-3 translation unit
 * only declares the weak symbols and exposes the plain-C structs from
 * rtl8189fs_view.h.  Images without that helper link normally and report
 * valid=0; no vendor driver source or header is included here.
 */
#include <string.h>

#include "linux80211/rtl8189fs_view.h"

extern void rtl8189f_diag_get(struct rtl8189f_diag *out)
	__attribute__((weak));
extern void rtl8189f_ap_diag_get(struct rtl8189f_ap_diag *out)
	__attribute__((weak));
extern void rtl8189f_sec_diag_get(struct rtl8189f_sec_diag *out)
	__attribute__((weak));

int
lkpi_rtl8189fs_diag_get(struct rtl8189f_diag *out)
{
	if (out == NULL)
		return -1;
	memset(out, 0, sizeof(*out));
	if (rtl8189f_diag_get == NULL)
		return -1;
	rtl8189f_diag_get(out);
	return out->valid ? 0 : -1;
}

int
lkpi_rtl8189fs_ap_diag_get(struct rtl8189f_ap_diag *out)
{
	if (out == NULL)
		return -1;
	memset(out, 0, sizeof(*out));
	if (rtl8189f_ap_diag_get == NULL)
		return -1;
	rtl8189f_ap_diag_get(out);
	return out->valid ? 0 : -1;
}

int
lkpi_rtl8189fs_sec_diag_get(struct rtl8189f_sec_diag *out)
{
	if (out == NULL)
		return -1;
	memset(out, 0, sizeof(*out));
	if (rtl8189f_sec_diag_get == NULL)
		return -1;
	rtl8189f_sec_diag_get(out);
	return out->valid ? 0 : -1;
}
