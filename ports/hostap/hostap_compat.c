/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_compat.c
 * @brief   The few socket-era libc helpers the imported hostap tree calls but
 *          this freestanding image does not carry.
 *
 * The NXP port uses hostap's console/logging path with no sockets, and the
 * imported tree's `src/utils/includes.h` still includes lwIP's socket header
 * for the address types.  lwIP's `lwip_inet_ntop()`/`lwip_inet_pton()` live in
 * `src/api/sockets.c`, which this repository's pruned lwIP build does not
 * compile (LWIP_SOCKET=0).  Two hostap units call the POSIX spellings:
 *
 *   wpa_supplicant/robust_av.c   inet_ntop(AF_INET[6], ...) for a log line
 *   wpa_supplicant/config.c      inet_ntop(AF_INET, ...) for a config default
 *
 * The IPv4 forms are real (lwIP's own address parser/formatter); the IPv6
 * forms are stubs because the image is built with CONFIG_IPV6 0 and the
 * address path is unreachable.  A NULL/0 return is the documented "not
 * representable" answer, not a silent success.
 */
#include <stddef.h>

#include <lwip/ip_addr.h>

#define HOSTAP_AF_INET		2
#define HOSTAP_AF_INET6		10

const char *
inet_ntop(int af, const void *src, char *dst, int size)
{
	if (src == NULL || dst == NULL || size <= 0)
		return NULL;
	if (af == HOSTAP_AF_INET) {
		if (ip4addr_ntoa_r((const ip4_addr_t *)src, dst, size) == NULL)
			return NULL;
		return dst;
	}
	/* AF_INET6: CONFIG_IPV6 is 0 in this image; no IPv6 address path runs. */
	return NULL;
}

int
inet_pton(int af, const char *src, void *dst)
{
	if (src == NULL || dst == NULL)
		return 0;
	if (af == HOSTAP_AF_INET)
		return ip4addr_aton(src, (ip4_addr_t *)dst) ? 1 : 0;
	return 0;
}
