/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wpa_supplicant-side face of the Unix-socket station link.
 *
 * wpa_supplicant connects the control, event and EAPOL sockets to wifi-host.
 * The driver and l2_packet glue register the event/EAPOL descriptors with the
 * standard upstream eloop and call these synchronous helpers when the loop is
 * readable.  There are no private reader threads here.
 */
#ifndef STA_LINK_CLIENT_H
#define STA_LINK_CLIENT_H

#include <stddef.h>

#include "sta_link_proto.h"

/* Connect the control, event and EAPOL sockets.  Driver operations may be
 * issued once this succeeds. */
int lkpi_sta_link_open(const char *control_path, const char *event_path,
    const char *eapol_path);

/* Close all three sockets. */
void lkpi_sta_link_close(void);

/* 1 while the sockets are usable, 0 after a transport error or close. */
int lkpi_sta_link_alive(void);

/* Descriptors to register with eloop.  Callers read at most one message per
 * readable event. */
int lkpi_sta_link_event_fd(void);
int lkpi_sta_link_eapol_fd(void);

/* Read one event message.  Returns 1, 0 on EOF, or a negative errno. */
int lkpi_sta_link_read_event(struct sta_link_event *event);

/* Read one EAPOL RX message.  Returns 1, 0 on EOF, or a negative errno. */
int lkpi_sta_link_read_eapol(unsigned char src[6], unsigned char *pdu,
    size_t pdu_max, size_t *pdu_len);

/* Tell the host that the supplicant reached WPA_COMPLETED so it may bring up
 * the TAP interface.  Returns 0 or a negative errno. */
int lkpi_sta_link_send_ready(void);

/* Send one complete EAPOL Ethernet frame to the host.  Returns 0 when the
 * local socket accepted it, a negative errno otherwise. */
int lkpi_sta_link_eapol_tx(const void *frame, size_t len);

/* The MAC address returned by the host at INIT, or NULL before INIT. */
const unsigned char *lkpi_sta_link_mac(void);

#endif /* STA_LINK_CLIENT_H */
