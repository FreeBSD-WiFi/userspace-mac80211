/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * S4 kernel configuration (the `generated/autoconf.h` of this build).
 *
 * This is not a Linux .config: the build force-includes it and the kernel
 * headers consume it through <generated/autoconf.h>. Only options with a
 * consumer are set; an undefined CONFIG_* is off, exactly as on the target.
 *
 * Scope (S4, STA scan on 2.4 GHz):
 *   - real cfg80211/mac80211, STA interface only;
 *   - no nl80211/netlink user-space door, no wext, no debugfs/LED/PM/mesh;
 *   - rtw88 8822B USB only, no PCI/SDIO, no wowlan, no LED class;
 *   - tracepoints off: trace.c is not compiled and trace headers compile to
 *     no-ops through the linuxkpi face;
 *   - the target is a 64-bit ARM (A55) image with no MMU-managed vmalloc and
 *     no modules.
 */

#ifndef WIFI_STACK_AUTOCONF_H
#define WIFI_STACK_AUTOCONF_H

/* --- architecture / target ------------------------------------------------ */
#define CONFIG_64BIT			1
#define CONFIG_ARM64			1
#define CONFIG_ARM64_4K_PAGES		1
#define CONFIG_ARCH_DMA_ADDR_T_64BIT	1
#define CONFIG_GENERIC_ARCH_TOPOLOGY	1
#define CONFIG_HAVE_ARCH_SECCOMP		1

/* --- the two stacks ------------------------------------------------------- */
#define CONFIG_CFG80211			1
#define CONFIG_MAC80211			1

/* The imported stack's feature identity, read by stack_config.h. */
#define CONFIG_LIBLINUX80211_CFG80211	1
#define CONFIG_LIBLINUX80211_MAC80211	1
#define CONFIG_LIBLINUX80211_RTW88	1

/* cfg80211: built-in world regulatory domain, no signed regdb, no wext.
 * The two key/regdb switches stay UNDEFINED on purpose: the stack tests them
 * with #ifdef, so defining them to 0 would still pull keys/asymmetric-type.h
 * and its kernel-only uidgid/rwsem/sysctl closure. */

/* --- rtw88 ---------------------------------------------------------------- */
#define CONFIG_RTW88_CORE		1
#define CONFIG_RTW88_8822B		1
#define CONFIG_RTW88_8822BU		1
#define CONFIG_RTW88_8821C		1
#define CONFIG_RTW88_8821CU		1
#define CONFIG_RTW88_USB		1

/* --- linuxkpi ------------------------------------------------------------- */
#define CONFIG_LKPI			1
#define CONFIG_LKPI_USB			1
#define CONFIG_LKPI_NETDEV_MAX		4
#define CONFIG_LKPI_NOTIFIER_MAX	8
/* 0 = the engine allocates coherent buffers from the page allocator; the
 * fixed pool is a throughput lever, not an S4 requirement. */
#define CONFIG_LKPI_USB_COHERENT_POOL	0

/* --- disabled on purpose (stated, not implied) ---------------------------- */
/* CONFIG_MAC80211_LEDS, CONFIG_MAC80211_DEBUGFS, CONFIG_MAC80211_MESH,
 * CONFIG_MAC80211_RC_MINSTREL, CONFIG_PM, CONFIG_RFKILL, CONFIG_DEBUG_FS,
 * CONFIG_CFG80211_WEXT, CONFIG_MODULES, CONFIG_OF, CONFIG_INET,
 * CONFIG_TRACEPOINTS, CONFIG_RTW88_DEBUGFS, CONFIG_RTW88_LEDS,
 * CONFIG_RTW88_PCI, CONFIG_RTW88_SDIO: not defined. */

#endif /* WIFI_STACK_AUTOCONF_H */
