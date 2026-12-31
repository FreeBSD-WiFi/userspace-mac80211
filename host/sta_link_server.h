/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wifi-host side of the Unix-socket station link.
 *
 * The server owns three listening AF_UNIX SOCK_SEQPACKET sockets.  A
 * wpa_supplicant client connects to all three; the control socket serves the
 * station driver operations from the in-process cfg80211/mac80211 seam, the
 * event socket delivers asynchronous driver events, and the EAPOL socket
 * carries 802.1X frames between the link and the mac80211 netdev bridge.
 */
#ifndef STA_LINK_SERVER_H
#define STA_LINK_SERVER_H

#include <stddef.h>

struct sta_link_server;
struct sta_link_event;

/* Create the three listening sockets.  Existing stale sockets are removed; a
 * live listener on any path is an error.  Returns NULL and fills err on
 * failure. */
struct sta_link_server *sta_link_server_start(const char *control_path, const char *event_path, const char *eapol_path,
                                              char *err, size_t errlen);

/* Accept one supplicant client triple.  Returns 1 when all three sockets are
 * connected and the handler threads are running, 0 on timeout, -1 on error. */
int sta_link_server_accept(struct sta_link_server *s, int timeout_ms);

/* 1 after the client sent READY, i.e. the supplicant reached WPA_COMPLETED. */
int sta_link_server_link_ready(struct sta_link_server *s);

/* 1 after any client socket closed or a transport error occurred. */
int sta_link_server_client_gone(struct sta_link_server *s);

/* 1 while a complete client triple is active (from accept until close). */
int sta_link_server_client_active(struct sta_link_server *s);

/* Queue one asynchronous host->supplicant event.  Safe to call from the
 * cfg80211 callback context; it only copies fixed data under the server lock
 * and never waits for socket I/O.  Events are dropped when no client is
 * attached.  The magic field is filled here. */
void sta_link_server_post_event(const struct sta_link_event *event);

/* Tear down the current client triple (all sockets and handler threads) and
 * reset it for another accept.  Safe to call when no client is active. */
void sta_link_server_client_close(struct sta_link_server *s);

/* Close listeners, remove the socket files, tear down the client and free the
 * server. */
void sta_link_server_stop(struct sta_link_server *s);

#endif /* STA_LINK_SERVER_H */
