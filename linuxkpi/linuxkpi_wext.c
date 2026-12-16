/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    linuxkpi_wext.c
 * @brief   The legacy Wireless Extensions stream helpers the 8189 vendor
 *          driver's ioctl_linux.c references.
 *
 * The rtos image has no WEXT command channel: cfg80211's nl80211 handler path
 * is the control plane (ADR-0015), and the image has no netlink/ioctl bridge
 * that would dispatch the vendor driver's legacy iw_handler tables.  The
 * in-tree rtl8189fs source set nevertheless compiles ioctl_linux.c (the
 * Linux Kbuild object table includes it), and that unit references the WEXT
 * event builders below.  They are therefore the honest "no room" answer:
 * return the caller's stream unchanged, which is what the Linux helpers do
 * when the reply buffer cannot hold the event and what every caller checks.
 * A future WEXT surface must replace these with the real layout arithmetic.
 */

#include "linuxkpi_core.h"

#include <net/iw_handler.h>

char *
iwe_stream_add_event(struct iw_request_info *info, char *stream,
		     char *ends, struct iw_event *iwe, int event_len)
{

	(void)info;
	(void)ends;
	(void)iwe;
	(void)event_len;
	return stream;
}

char *
iwe_stream_add_point(struct iw_request_info *info, char *stream,
		     char *ends, struct iw_event *iwe, char *extra)
{

	(void)info;
	(void)ends;
	(void)iwe;
	(void)extra;
	return stream;
}
