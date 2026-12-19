/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_LWIP_NETIFAPI_H
#define HOST_LWIP_NETIFAPI_H

#include "lwip/err.h"
#include "lwip/netif.h"

err_t netifapi_netif_index_to_name(uint8_t index, char *name);

#endif
