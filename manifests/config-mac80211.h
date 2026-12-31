/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Fixed feature configuration for the imported Linux wireless stack (the
 * `generated/autoconf.h` of this build).
 *
 * This is not a Linux .config: the host build force-includes it and the
 * imported headers consume it.  Only options with a consumer are set; an
 * undefined CONFIG_* is off.
 *
 * Scope:
 *   - real cfg80211/mac80211 for the station and AP roles over the in-process
 *     nl80211 handler chain;
 *   - no wext, no debugfs/PM/mesh, no kernel modules;
 *   - rtw88 8822B and 8821C over USB only; no other transport, no wowlan;
 *   - rtw88/mac80211 LED support is on: the LinuxKPI LED class/trigger
 *     service binds the rtw88 LED to mac80211's throughput trigger;
 *   - tracepoints off: trace.c is not compiled and trace headers compile to
 *     no-ops through the LinuxKPI face;
 *   - 64-bit build environment with the imported tree's configuration; the
 *     host backing is LinuxKPI and libusb, not a kernel.
 */

#ifndef WIFI_STACK_AUTOCONF_H
#define WIFI_STACK_AUTOCONF_H

/* --- 64-bit environment --------------------------------------------------- */
#define CONFIG_64BIT                  1
#define CONFIG_ARCH_DMA_ADDR_T_64BIT  1
#define CONFIG_GENERIC_ARCH_TOPOLOGY  1
#define CONFIG_HAVE_ARCH_SECCOMP      1

/* --- the two stacks ------------------------------------------------------- */
#define CONFIG_CFG80211               1
#define CONFIG_MAC80211               1
#define CONFIG_MAC80211_LEDS          1

/* The imported stack's feature identity, read by stack_config.h. */
#define CONFIG_LIBLINUX80211_CFG80211 1
#define CONFIG_LIBLINUX80211_MAC80211 1
#define CONFIG_LIBLINUX80211_RTW88    1

/* cfg80211: built-in world regulatory domain, no signed regdb, no wext.
 * The two key/regdb switches stay UNDEFINED on purpose: the stack tests them
 * with #ifdef, so defining them to 0 would still pull keys/asymmetric-type.h
 * and its kernel-only uidgid/rwsem/sysctl closure. */

/* --- rtw88 ---------------------------------------------------------------- */
#define CONFIG_RTW88_CORE             1
#define CONFIG_RTW88_8822B            1
#define CONFIG_RTW88_8822BU           1
#define CONFIG_RTW88_8821C            1
#define CONFIG_RTW88_8821CU           1
#define CONFIG_RTW88_USB              1
#define CONFIG_RTW88_LEDS             1

/* --- linuxkpi ------------------------------------------------------------- */
#define CONFIG_LKPI                   1
#define CONFIG_LKPI_USB               1
#define CONFIG_LKPI_NETDEV_MAX        4
#define CONFIG_LKPI_NOTIFIER_MAX      8
/* 0 = the engine allocates coherent buffers from the page allocator; the
 * fixed pool is a throughput tuning option, not a stack requirement. */
#define CONFIG_LKPI_USB_COHERENT_POOL 0

/* --- disabled on purpose (stated, not implied) ---------------------------- */
/* CONFIG_MAC80211_DEBUGFS, CONFIG_MAC80211_MESH,
 * CONFIG_MAC80211_RC_MINSTREL, CONFIG_PM, CONFIG_RFKILL, CONFIG_DEBUG_FS,
 * CONFIG_CFG80211_WEXT, CONFIG_MODULES, CONFIG_OF, CONFIG_INET,
 * CONFIG_TRACEPOINTS, CONFIG_RTW88_DEBUGFS;
 * non-USB rtw88 transport options: not defined. */

#endif /* WIFI_STACK_AUTOCONF_H */
