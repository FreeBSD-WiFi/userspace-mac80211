/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_rx_census.c
 * @brief   The S6 AP diagnostic arm: count management frames at the boundaries
 *          between the driver, mac80211, the cfg80211 userspace-mgmt seam and
 *          hostapd's event queue.
 *
 * This file is compiled only when CONFIG_DIAG_HOSTAP_RX_CENSUS is selected; the
 * delivery images link neither it nor the --wrap=ieee80211_rx_irqsafe entry.
 * The counters are observation only: the wrapper calls the real mac80211 entry
 * unchanged and the queued/delivered/dropped notes are taken by the AP seam.
 *
 * Link seam shape follows apps/wifi-join/tx_health.c: the GPL world keeps its
 * own bytes and only this file is added to the link.  The case prints one
 * cumulative snapshot every five seconds and one at the end of its station
 * wait, so the hot path never formats or writes the console.
 */
#include "linuxkpi_core.h"

#include "hostap/include/hostap_rx_census.h"

static struct hostap_rx_census g_rx;
static unsigned char g_ap_mac[6];
static int g_ap_mac_set;

static unsigned int
rx_subtype(const unsigned char *frame, unsigned int len)
{
	if (frame == NULL || len < 2u)
		return HOSTAP_RX_CENSUS_SUBTYPES;
	if (((frame[0] >> 2) & 0x3u) != 0u)	/* not a management frame */
		return HOSTAP_RX_CENSUS_SUBTYPES;
	return (unsigned int)((frame[0] >> 4) & 0xfu);
}

static int
mac_equal(const unsigned char *a, const unsigned char *b)
{
	unsigned int i;

	for (i = 0; i < 6u; i++) {
		if (a[i] != b[i])
			return 0;
	}
	return 1;
}

void
hostap_rx_census_set_ap_mac(const unsigned char mac[6])
{
	unsigned int i;

	if (mac == NULL)
		return;
	for (i = 0; i < 6u; i++)
		g_ap_mac[i] = mac[i];
	g_ap_mac_set = 1;
}

void
hostap_rx_census_note_entry(const unsigned char *frame, unsigned int len)
{
	unsigned int sub = rx_subtype(frame, len);

	if (sub >= HOSTAP_RX_CENSUS_SUBTYPES)
		return;
	g_rx.entry[sub]++;
	/* Auth requests are addressed to the AP.  Filter by A1 so an
	 * overlapping-BSS auth frame cannot look like this AP's traffic. */
	if (sub == 11u && len >= 24u && g_ap_mac_set &&
	    mac_equal(frame + 4, g_ap_mac))
		g_rx.entry_auth_ap++;
}

void
hostap_rx_census_note_cfg(unsigned int subtype)
{
	if (subtype < HOSTAP_RX_CENSUS_SUBTYPES)
		g_rx.cfg_seen[subtype]++;
}

void
hostap_rx_census_note_queued(unsigned int subtype)
{
	if (subtype < HOSTAP_RX_CENSUS_SUBTYPES)
		g_rx.queued[subtype]++;
}

void
hostap_rx_census_note_dropped(unsigned int subtype)
{
	if (subtype < HOSTAP_RX_CENSUS_SUBTYPES)
		g_rx.dropped[subtype]++;
}

void
hostap_rx_census_note_queue_depth(unsigned int depth)
{
	if ((unsigned long)depth > g_rx.queue_max)
		g_rx.queue_max = (unsigned long)depth;
}

void
hostap_rx_census_note_delivered(unsigned int subtype)
{
	if (subtype < HOSTAP_RX_CENSUS_SUBTYPES)
		g_rx.delivered[subtype]++;
}

void
hostap_rx_census_note_event(int ok)
{
	if (ok)
		g_rx.event_ok++;
	else
		g_rx.event_fail++;
}

void
hostap_rx_census_get(struct hostap_rx_census *out)
{
	if (out != NULL)
		*out = g_rx;
}
