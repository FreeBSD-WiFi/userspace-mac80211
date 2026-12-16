/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    driver_config.h
 * @brief   The configuration face of the vendored rtl8189fs (RTL8188F, SDIO).
 *
 * @design The vendor tree is written against a Makefile and autoconf.h that
 *         state their answers as `-D` flags.  This repository has one
 *         configuration channel (one image = one profile, no `-D` on any
 *         compile line; docs/CONFIGURATION.md), so the answers are restated
 *         here once, in the same shape linux80211/driver_config.h uses.  This
 *         header is force-included in the rtl8189fs driver flag world only
 *         (`ports/rtl8189fs/` + the compiler invocation); no other world
 *         includes it.
 *
 *         The imported tree is the pinned Linux in-tree rtl8189fs
 *         (linux-wireless/drivers/net/wireless/realtek/rtl8189fs/, zero
 *         patches).  Its Kbuild describes a built-in Linux face; this header
 *         is the RTOS station face the real-cfg80211 precedent exercised
 *         (project_linux_wcam rk3568-rtl8189fs-sta-wpa2 and
 *         rk3568-rtl8189fs-throughput): the two profiles differ only in their
 *         test cases, not in the vendor feature face pinned below.
 *
 *         Three preprocessor answers depart from the Linux Kbuild's face; none
 *         removes a unit, so the 131-TU manifest is unchanged:
 *
 *           - CONFIG_PROC_DEBUG is off: no filesystem and no proc surface.
 *             The vendor unit (os_dep/linux/rtw_proc.c) is one #ifdef around
 *             its body and compiles empty.
 *           - CONFIG_WIFI_MONITOR is off: the station role (monitor is its own
 *             opt-in line, not enabled by this face).
 *           - CONFIG_BR_EXT is off: the bridge extension calls the bridge
 *             module's br_fdb_find_port(); the Linux Kbuild's built-in face
 *             drops it for the same reason.
 *
 *         No absent vendor-profile Kconfig symbols are consulted: the
 *         station face pins the precedent's choices directly.  In particular
 *         CONFIG_MP_INCLUDED is on (the four MP units make up the 131-unit
 *         set), CONFIG_CONCURRENT_MODE, CONFIG_POWER_SAVING, CONFIG_RTW_DEBUG,
 *         CONFIG_EFUSE_CONFIG_FILE, CONFIG_LOAD_PHY_PARA_FROM_FILE and
 *         CONFIG_RTW_NETIF_SG are on, and CONFIG_TDLS / CONFIG_BT_COEXIST stay
 *         absent.  CONFIG_AP_MODE and CONFIG_P2P remain on as autoconf.h
 *         states them, matching the precedent's station profiles (both were
 *         enabled there as well).
 *
 *         Driver compile world: this file is force-included (`-include`), and
 *         the driver's include root `linux-wireless/drivers/net/wireless/
 *         realtek/rtl8189fs/include` is on the include path (the vendor
 *         headers are included as <drv_types.h>, <hal_data.h>, ...).  The
 *         drv_conf.h include below resolves through that root, and pulls in
 *         the vendor tree's autoconf.h and hal_ic_cfg.h after these defines.
 * @date    16.12.2026
 */

#ifndef _RTL8189FS_DRIVER_CONFIG_H_
#define _RTL8189FS_DRIVER_CONFIG_H_

/*
 * The chip.  Stated here and not left to the vendor tree's own autoconf.h:
 * the driver's headers gate themselves on it before the first include
 * (hal/rtl8188f/hal8188f_fw.c tests it above #include "drv_types.h"), so a
 * face that waits for autoconf compiles the whole file away.  Defined without
 * a value, as autoconf.h and the Linux Kbuild state it, so the later identical
 * #define in autoconf.h is benign.
 */
#define CONFIG_RTL8188F

/* --- the control plane: real cfg80211/nl80211, as in the precedent -------- */
#define CONFIG_IOCTL_CFG80211			1
#define RTW_USE_CFG80211_STA_EVENT		1

/* --- station feature set, pinned from the precedent's profile face -------- */
/*
 * CONFIG_CONCURRENT_MODE (the precedent's CONCURRENT switch): the vendor
 * multi-interface core; the station path shares the adapter/interface records
 * it sets up.
 */
#define CONFIG_CONCURRENT_MODE			1
/*
 * CONFIG_MP_INCLUDED (the precedent's MP switch): keeps the four
 * manufacturing units (core/rtw_mp.c, os_dep/linux/ioctl_mp.c, hal/hal_mp.c,
 * hal/phydm/phydm_mp.c) in the 131-unit manifest, as the precedent's profiles
 * compiled them.
 */
#define CONFIG_MP_INCLUDED			1
#define CONFIG_POWER_SAVING			1
#define CONFIG_RTW_DEBUG			1
#define CONFIG_EFUSE_CONFIG_FILE		1
#define CONFIG_LOAD_PHY_PARA_FROM_FILE		1
#define CONFIG_RTW_NETIF_SG			1

#define CONFIG_TXPWR_BY_RATE			1
#define CONFIG_TXPWR_BY_RATE_EN			1
#define CONFIG_TXPWR_LIMIT			1
#define CONFIG_TXPWR_LIMIT_EN			0
#define CONFIG_RTW_ADAPTIVITY_EN		0
#define CONFIG_RTW_ADAPTIVITY_MODE		0
#define CONFIG_RTW_SDIO_PM_KEEP_POWER		1
#define CONFIG_LITTLE_ENDIAN			1
#define DM_ODM_SUPPORT_TYPE			0x04
#define HIGH_ACTIVE_HST2DEV			0

/*
 * The Linux Kbuild's default verbosity; the case lowers the runtime variable
 * before module init if a boot needs a quieter or louder console.
 */
#define RTW_LOG_LEVEL				4

/*
 * The vendor search paths.  These files do not exist on this board; the
 * macros are referenced unconditionally (hal_com.c) and are only opened when
 * the path exists.  Kept identical to the precedent/Linux Kbuild values.
 */
#define EFUSE_MAP_PATH		"/system/etc/wifi/wifi_efuse_rtl8189fs.map"
#define WIFIMAC_PATH		"/data/wifimac.txt"
#define REALTEK_CONFIG_PATH	"/lib/firmware/"

/*
 * Deliberately absent (the #ifdef arms stay closed, as in the precedent):
 *
 *   CONFIG_WIFI_MONITOR, CONFIG_TDLS, CONFIG_BT_COEXIST,
 *   CONFIG_PROC_DEBUG, CONFIG_BR_EXT
 *
 * drv_conf.h's own conditions leave WIFI_MONITOR and BR_EXT off unless a
 * customer/repeater profile asks for them; autoconf.h leaves TDLS off.
 */

/*
 * Pull in the vendor configuration header after the defines above.  It has
 * its own include guard and includes autoconf.h and hal_ic_cfg.h, which state
 * the chip/HCI answers (CONFIG_SDIO_HCI, CONFIG_AP_MODE, CONFIG_P2P, ...).
 */
#include <drv_conf.h>

#endif /* _RTL8189FS_DRIVER_CONFIG_H_ */
