/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Runtime face of the in-process wpa_supplicant 2.12 port.
 *
 * The station task owns the port's event loop; the driver and l2_packet only
 * hand events to it.  The event payloads they produce are small and
 * self-contained (scan results and association have no data; EAPOL RX owns
 * a copy of the PDU), so the queue copies them into the task's stack of
 * messages instead of sharing driver buffers.  Synchronization uses the
 * host's lkpi_os POSIX abstraction.
 */
#ifndef LKPI_WPA_RUNTIME_H
#define LKPI_WPA_RUNTIME_H

#include <stdint.h>

#include "lkpi_os.h"
#include "drivers/driver.h"

struct wpa_supplicant;

/* Bits in the event group that wakes the supplicant task. */
enum lkpi_wpa_event_bit {
	LKPI_WPA_EVENT_DUMMY = 0,
	LKPI_WPA_EVENT_QUEUE = 1,
};

/* Event group and mutex shared with eloop_lkpi.c. */
extern lkpi_os_event_t lkpi_wpa_event_handle;
extern lkpi_os_mutex_t lkpi_wpa_supplicant_mutex;

/* Start one interface and run its eloop until lkpi_wpa_stop().  Returns 0
 * once the interface exists and the single network has been selected. */
int lkpi_wpa_start(const char *ifname);
void lkpi_wpa_stop(void);
struct wpa_supplicant *lkpi_wpa_iface(void);

/* Events from the driver/l2_packet to the supplicant task. */
int lkpi_wpa_post_event(void *ctx, enum wpa_event_type event);
int lkpi_wpa_post_eapol(void *ctx, const u8 *src, const u8 *data, size_t len);

/* Provided by sta_wpa.c and called in the supplicant task after the
 * interface exists, before the event loop starts. */
int lkpi_wpa_sta_configure(struct wpa_supplicant *wpa_s);

/* Called by eloop_lkpi.c when its event bit is raised. */
void process_wpa_supplicant_event(void);

#endif /* LKPI_WPA_RUNTIME_H */
