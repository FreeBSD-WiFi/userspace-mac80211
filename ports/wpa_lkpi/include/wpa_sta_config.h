/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Build-time configuration for the host upstream 2.12 wpa_supplicant station
 * port (third-party/wpa_supplicant), forced into every translation unit.
 *
 * The station now uses the standard upstream execution model: main(),
 * wpa_supplicant.conf via the file backend, and the standard Unix control
 * interface (wpa_cli).  The upstream Makefile is not used; the host source
 * manifest picks the matching units.  The security/crypto feature set remains
 * the port's internal-crypto WPA2-PSK/open set (no TLS/EAP; tls_none.c is
 * linked for the unconditionally referenced TLS query helpers).  The OS
 * bottom is upstream's POSIX os_unix.c and eloop.c.
 */
#ifndef LKPI_WPA_STA_CONFIG_H
#define LKPI_WPA_STA_CONFIG_H

#define NDEBUG                      1

/* The driver row added to src/drivers/drivers.c by the vendor adaptation commit. */
#define CONFIG_DRIVER_LKPI          1

/* The standard control interface and configuration-file backend. */
#define CONFIG_BACKEND_FILE         1
#define CONFIG_CTRL_IFACE           1
#define CONFIG_CTRL_IFACE_UNIX      1
#define CONFIG_NO_RANDOM_POOL       1

/* Internal crypto only.  The matching objects are listed by the manifests;
 * defining the algorithm switches here is what keeps those objects and the
 * code that calls them on the same side of the fence. */
#define CONFIG_CRYPTO_INTERNAL      1
#define CONFIG_INTERNAL_AES         1
#define CONFIG_INTERNAL_AES_WRAP    1
#define CONFIG_INTERNAL_AES_UNWRAP  1
#define CONFIG_INTERNAL_OMAC1_AES   1
#define CONFIG_INTERNAL_MD4         1
#define CONFIG_INTERNAL_MD5         1
#define CONFIG_INTERNAL_DES         1
#define CONFIG_INTERNAL_RC4         1
#define CONFIG_INTERNAL_SHA1        1
#define CONFIG_INTERNAL_SHA256      1
#define CONFIG_SHA256               1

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

/* A few upstream diagnostics print through PRINTF; the host port maps that
 * to the host console. */
#ifndef PRINTF
#define PRINTF printf
#endif

#endif /* LKPI_WPA_STA_CONFIG_H */
