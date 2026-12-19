/* SPDX-License-Identifier: BSD-3-Clause */
/* The single wireless netif record the NXP entry uses. */
#ifndef HOST_LWIP_NETIF_H
#define HOST_LWIP_NETIF_H

#include <stdint.h>

#define NETIF_NAMESIZE		16
#define NETIF_MAX_HWADDR_LEN	6

struct netif {
	unsigned char	hwaddr[NETIF_MAX_HWADDR_LEN];
	uint8_t		hwaddr_len;
	uint8_t		num;
	char		name[NETIF_NAMESIZE];
};

int netif_get_index(const struct netif *netif);

#endif
