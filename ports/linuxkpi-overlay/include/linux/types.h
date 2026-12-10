/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * App-only compatibility overlay for the KPI face's legacy BSD spellings.
 *
 * The face's linux/types.h typedefs u_int64_t as u64 (unsigned long long).
 * Newlib's <sys/types.h> (pulled by the BSP libusb header) already defines
 * u_int64_t as unsigned long.  The app includes netdevice/cfg80211 after
 * libusb, so the face's typedef would be a second, incompatible declaration.
 * Rename only that typedef while the face is parsed; no KPI or GPL TU sees
 * this overlay (it is on APP_CFLAGS only).
 */
#ifndef LKPI_APP_TYPES_OVERLAY_H
#define LKPI_APP_TYPES_OVERLAY_H

#define u_int64_t lkpi_app_u_int64_t_avoid
#include_next <linux/types.h>
#undef u_int64_t

#endif /* LKPI_APP_TYPES_OVERLAY_H */
