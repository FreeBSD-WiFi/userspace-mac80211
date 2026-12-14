/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_rx_census.h
 * @brief   Diagnostic-only counters for the AP management receive path.
 *
 * The S6 AP diagnostic arm answers "where did the auth frame go" with three
 * aligned observations:
 *
 *   entry      ieee80211_rx_irqsafe(), before mac80211 processes the frame
 *   cfg seam   cfg80211_rx_mgmt_ext()'s AP branch, before queueing for hostapd
 *   delivery   the queue drain plus hostapd's event enqueue
 *
 * The entry wrap lives in apps/wifi-ap/rx_census_wrap.c and the state in
 * ports/hostap_rx_census.c; both are built only when
 * CONFIG_DIAG_HOSTAP_RX_CENSUS is selected.  The delivery images do not compile
 * either file and the call sites are preprocessor-guarded.  The counters are
 * plain increments on the receive path and are read only by the case's own
 * periodic snapshot line.
 *
 * This header is shared by the KPI world and the imported hostap world, so it
 * uses only plain C types and no kernel headers.
 */
#ifndef HOSTAP_RX_CENSUS_H
#define HOSTAP_RX_CENSUS_H

#define HOSTAP_RX_CENSUS_SUBTYPES	16u

struct hostap_rx_census {
	unsigned long entry[HOSTAP_RX_CENSUS_SUBTYPES];
	unsigned long entry_auth_ap;
	unsigned long cfg_seen[HOSTAP_RX_CENSUS_SUBTYPES];
	unsigned long queued[HOSTAP_RX_CENSUS_SUBTYPES];
	unsigned long delivered[HOSTAP_RX_CENSUS_SUBTYPES];
	unsigned long dropped[HOSTAP_RX_CENSUS_SUBTYPES];
	unsigned long queue_max;
	unsigned long event_ok;
	unsigned long event_fail;
};

void hostap_rx_census_set_ap_mac(const unsigned char mac[6]);
void hostap_rx_census_note_entry(const unsigned char *frame, unsigned int len);
void hostap_rx_census_note_cfg(unsigned int subtype);
void hostap_rx_census_note_queued(unsigned int subtype);
void hostap_rx_census_note_dropped(unsigned int subtype);
void hostap_rx_census_note_queue_depth(unsigned int depth);
void hostap_rx_census_note_delivered(unsigned int subtype);
void hostap_rx_census_note_event(int ok);
void hostap_rx_census_get(struct hostap_rx_census *out);

#endif /* HOSTAP_RX_CENSUS_H */
