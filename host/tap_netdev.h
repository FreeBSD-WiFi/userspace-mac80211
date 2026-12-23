/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_TAP_NETDEV_H
#define HOST_TAP_NETDEV_H

#include <stddef.h>
#include <stdint.h>

/*
 * Create the host TAP interface that stands in for the in-process mac80211
 * wlan0, set its MAC to the radio's address and bring it up.  Returns 0 and
 * writes the kernel's chosen name to actual/actual_len.  The OS-specific
 * setup is in tap_linux.c or tap_freebsd.c.
 */
int	host_tap_open(const char *name, const uint8_t mac[6],
	    char *actual, size_t actual_len);

/* Start/stop the TAP -> mac80211 forwarder thread. */
int	host_tap_start(void);
void	host_tap_stop(void);

/* Cumulative bytes read from/written to the TAP, for the BA direction policy. */
uint64_t	host_tap_tx_bytes(void);
uint64_t	host_tap_rx_bytes(void);

/* The direct receive hook used by lkpinetif.c's lkpinetif_deliver(). */
int	lkpinetif_deliver(const uint8_t *frame, size_t len);

#endif
