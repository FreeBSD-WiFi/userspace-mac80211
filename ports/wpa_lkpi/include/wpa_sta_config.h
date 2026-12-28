/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Build-time configuration for the host upstream 2.12 wpa_supplicant station
 * port (third-party/wpa_supplicant), forced into every translation unit.
 *
 * The feature set is the one the host station has always built: one WPA2-PSK
 * station, internal crypto, no control interface, no configuration file and no
 * TLS/EAP.  The upstream Makefile is not used; the host source manifest picks
 * the matching units.  The OS bottom is upstream's POSIX os_unix.c.
 */
#ifndef LKPI_WPA_STA_CONFIG_H
#define LKPI_WPA_STA_CONFIG_H

#define NDEBUG 1

/* The driver row added to src/drivers/drivers.c by the local patch series. */
#define CONFIG_DRIVER_LKPI 1

/* No ctrl_iface and no config-file backend: the CLI configures one network
 * through the wpa_supplicant API.  Keeping CONFIG_CTRL_IFACE undefined is
 * what selects ctrl_iface.h's inline stubs. */
#define CONFIG_NO_CTRL_IFACE 1
#define CONFIG_NO_CONFIG_WRITE 1
#define CONFIG_NO_CONFIG_BLOBS 1
#define CONFIG_NO_RANDOM_POOL 1
#define CONFIG_BACKEND_NONE 1

/* Internal crypto only.  The matching objects are listed by the manifests;
 * defining the algorithm switches here is what keeps those objects and the
 * code that calls them on the same side of the fence. */
#define CONFIG_CRYPTO_INTERNAL 1
#define CONFIG_INTERNAL_AES 1
#define CONFIG_INTERNAL_AES_WRAP 1
#define CONFIG_INTERNAL_AES_UNWRAP 1
#define CONFIG_INTERNAL_OMAC1_AES 1
#define CONFIG_INTERNAL_MD4 1
#define CONFIG_INTERNAL_MD5 1
#define CONFIG_INTERNAL_DES 1
#define CONFIG_INTERNAL_RC4 1
#define CONFIG_INTERNAL_SHA1 1
#define CONFIG_INTERNAL_SHA256 1
#define CONFIG_SHA256 1

/* The supplicant task's own knob. */
#define CONFIG_LKPI_WPA_DEBUG_LEVEL 3 /* MSG_INFO */

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

/* The host OS/eloop units and block_alloc print through PRINTF; the
 * host port maps that to the host console. */
#ifndef PRINTF
#define PRINTF printf
#endif

#endif /* LKPI_WPA_STA_CONFIG_H */
