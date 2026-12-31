/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_ap.h
 * @brief   The host AP face on the upstream hostapd 2.12 port: start, stop,
 *          status, and the RX queue the cfg80211_rx_mgmt_ext wrap feeds.
 *
 * The host AP runtime in ports/hostap/ builds the programmatic config, starts
 * hostapd in a pthread, and runs its eloop over the in-process cfg80211 seam.
 * Beaconing/auth/assoc/4-way logic stays in hostapd; this header is the C
 * entry used by the host CLI and the RX/event seam.
 */
#ifndef LINUX80211_HOSTAP_AP_H
#define LINUX80211_HOSTAP_AP_H

struct lkpi_hostap_cfg {
    const char *ifname; /* "wlan0" */
    const char *ssid;
    unsigned int channel;    /* 11 */
    unsigned int beacon_int; /* 100 */
    unsigned int dtim;       /* 2 */
    const char *passphrase;  /* NULL = open; WPA2-PSK otherwise */
    /* --- 5 GHz (docs/HANDOFF-5GHZ.md) ---
	 * freq_mhz != 0 makes the frequency authoritative: the channel number
	 * and the band come from it (hw_mode MUST agree with the band, because
	 * hostapd selects iface->current_mode by hw_mode before it ever looks
	 * at the channel).  freq_mhz == 0 keeps the 2.4 GHz path this struct
	 * has always described, so an existing caller needs no change. */
    unsigned int freq_mhz; /* 0 = derive nothing, use channel */
    unsigned int hw_mode;  /* LKPI_HOSTAP_MODE_11G unless 5 GHz */
};

/* 0 on success, negative errno otherwise.  The interface must already exist
 * and the stack's nl80211 AP start must be able to reach it. */
int lkpi_hostap_start(const struct lkpi_hostap_cfg *cfg);
void lkpi_hostap_stop(void);

/* 1 when hostapd reports HAPD_IFACE_ENABLED, 0 otherwise. */
int lkpi_hostap_ready(void);

/* Stations the host AP currently holds (hostapd's table, updated in the
 * hostapd thread). */
int lkpi_hostap_sta_count(void);
int lkpi_hostap_mgmt_tx_status(const void *frame, unsigned int len, int ack);

/* WPA2 round: stations that completed the 4-way (pairwise key installed),
 * and the key/EAPOL counters the case reports as anchors. */
int lkpi_hostap_wpa2_sta_count(void);
void lkpi_hostap_key_counts(unsigned *ptk, unsigned *gtk, unsigned *fail);
void lkpi_hostap_eapol_counts(unsigned *tx, unsigned *rx, unsigned *drop);
void lkpi_hostap_key_note(int pairwise, int default_key, int rc);
void lkpi_hostap_eapol_tx_note(int rc);
int lkpi_hostap_eapol_rx(const void *src, const void *pdu, unsigned int len);

/* --- AP station notifications ----------------------------------------------
 *
 * mac80211 reports an associated station through cfg80211_new_sta (and its
 * departure through cfg80211_del_sta_sinfo).  The host AP has no nl80211
 * listener, so the RX wrap forwards those records to hostapd through the two
 * task-context event builders below.
 */
int lkpi_hostap_sta_assoc(const void *mac, const void *ies, unsigned int ies_len);
int lkpi_hostap_sta_del(const void *mac);
void lkpi_hostap_sta_queue_counts(unsigned *queued, unsigned *dropped, unsigned *delivered);

/* RX path (interrupt-masked, from the --wrap shim): copy one management frame
 * into the port queue.  Never sleeps; returns 1 when queued, 0 when the queue
 * is full, or a negative errno for a frame the seam refuses. */
int lkpi_hostap_rx_push(const void *frame, unsigned int len, int freq);

/* Task context: hand queued frames to hostapd's event queue (which the
 * hostapd eloop thread then dispatches).  Returns the number of frames
 * delivered, or a negative errno. */
int lkpi_hostap_poll(void);

/* Task context, one frame: build the hostapd event and post it.  Exposed for
 * the host bench; lkpi_hostap_poll() is the image's path. */
int lkpi_hostap_mgmt_rx(const void *frame, unsigned int len, int freq);

#endif /* LINUX80211_HOSTAP_AP_H */
