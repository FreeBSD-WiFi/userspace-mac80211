/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host lwIP address-type shim.  The NXP hostap code only needs the address
 * record and the POSIX inet_* helpers, so use the host C library's.
 */
#ifndef HOST_LWIP_INET_H
#define HOST_LWIP_INET_H

#include <netinet/in.h>
#include <arpa/inet.h>

#endif
