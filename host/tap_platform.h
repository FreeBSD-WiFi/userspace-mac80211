/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_TAP_PLATFORM_H
#define HOST_TAP_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

/*
 * OS-specific half of the TAP bridge.  Open/create the kernel TAP interface
 * requested by name, set its Ethernet address and bring it up.  Return the
 * control device descriptor, or -1 on error.  The actual interface name is
 * written to actual/actual_len.
 */
int	host_tap_platform_open(const char *name, const uint8_t mac[6],
	    char *actual, size_t actual_len);

/* Close the control device and release any interface the open created. */
void	host_tap_platform_close(int fd);

#endif
