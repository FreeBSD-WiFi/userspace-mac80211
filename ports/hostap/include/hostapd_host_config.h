/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostapd_host_config.h
 * @brief   Build-time configuration for the upstream hostapd 2.12 host AP
 *          port (third-party/hostapd), forced into every hostapd translation
 *          unit.
 *
 * One open or WPA2-PSK/CCMP AP over the real cfg80211/nl80211 stack.  The
 * hostapd core, OS layer and eloop are the upstream/FreeBSD-ports tree; the
 * in-process driver and runtime are ports/hostap/.
 */
#ifndef LKPI_HOSTAPD_HOST_CONFIG_H
#define LKPI_HOSTAPD_HOST_CONFIG_H

/* hostapd's build-system switches; the host Makefile compiles the matching
 * source set directly, so state them here for the code. */
#define HOSTAPD                    1
#define NEED_AP_MLME               1

/* The driver row added to src/drivers/drivers.c by the vendor adaptation commit. */
#define CONFIG_DRIVER_LKPI         1

/* No control interface, no config-file backend: the host CLI configures one
 * AP through the in-process runtime. */
#define CONFIG_NO_CTRL_IFACE       1
#define CONFIG_NO_CONFIG_WRITE     1
#define CONFIG_NO_CONFIG_BLOBS     1
#define CONFIG_NO_RANDOM_POOL      1

/* The AP round is open/WPA2-PSK only: no RADIUS, no VLAN, no EAP methods
 * beyond the identity method hostapd always carries. */
#define CONFIG_NO_RADIUS           1
#define CONFIG_NO_ACCOUNTING       1
#define CONFIG_NO_VLAN             1
#define EAP_SERVER_IDENTITY        1

/* Internal crypto (BSD-3); no OpenSSL/TLS engine is compiled. */
#define CONFIG_CRYPTO_INTERNAL     1
#define CONFIG_SHA256              1
#define CONFIG_INTERNAL_AES        1
#define CONFIG_INTERNAL_AES_WRAP   1
#define CONFIG_INTERNAL_AES_UNWRAP 1
#define CONFIG_INTERNAL_OMAC1_AES  1
#define CONFIG_INTERNAL_MD4        1
#define CONFIG_INTERNAL_MD5        1
#define CONFIG_INTERNAL_DES        1
#define CONFIG_INTERNAL_RC4        1
#define CONFIG_INTERNAL_SHA1       1
#define CONFIG_INTERNAL_SHA256     1
#define CONFIG_INTERNAL_SHA384     1
#define CONFIG_INTERNAL_SHA512     1

/* Flat host daemon: no debug-file symbols. */
#define NDEBUG                     1

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof((a)) / sizeof((a)[0]))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

#endif /* LKPI_HOSTAPD_HOST_CONFIG_H */
