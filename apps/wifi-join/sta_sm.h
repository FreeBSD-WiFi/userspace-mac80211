/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    sta_sm.h
 * @brief   The WPA2-PSK/CCMP station's 4-way handshake state machine.
 *
 * The machine is transport-free and OS-free: it consumes EAPOL-Key PDUs, calls
 * the supplicant's fops to transmit msg2/msg4 and to install key material, and
 * reports its state/counters. The target app supplies the fops (cfg80211 key
 * path over the KPI shims); the host test supplies mocks so the same code is
 * exercised without a board.
 *
 * EAPOL RX path in this image: mac80211 hands the frame to the local netdev
 * (control-port-over-nl80211 is not requested), the netdev half of the egress
 * splits ETH_P_PAE and calls the app's sink; the app copies the PDU and feeds
 * it here. See docs/decisions/0007-s5-sta-4way-egress.md.
 */

#ifndef STA_SM_H
#define STA_SM_H

#include <stddef.h>
#include <stdint.h>

#define STA_EAPOL_MAX		512u
#define STA_PMK_LEN		32u
#define STA_PTK_LEN		64u
#define STA_NONCE_LEN		32u

enum sta_state {
	STA_STATE_IDLE = 0,
	STA_STATE_WAIT_MSG1,
	STA_STATE_WAIT_MSG3,
	STA_STATE_DONE,
	STA_STATE_FAIL,
};

struct sta_cfg {
	const char	*ssid;
	size_t		 ssid_len;
	const char	*psk;		/* 8..63-byte passphrase */
	size_t		 psk_len;
	uint8_t		 ap[6];
	uint8_t		 sta[6];
	uint8_t		 snonce[STA_NONCE_LEN];	/* caller fills (random) */
	/* The station's RSN element, sent as msg2's key data. hostapd tells a
	 * 2/4 from a 4/4 by the key-data length, so msg2 without an IE is read
	 * as msg 4/4 and the handshake stalls. */
	const uint8_t	*rsn_ie;
	size_t		 rsn_ie_len;
};

/* Supplicant-to-image operations. Every call returns 0 on success and a
 * negative value on failure; a failure moves the state machine to FAIL. */
struct sta_ops {
	int	(*send_eapol)(const uint8_t *pdu, size_t len, void *arg);
	int	(*install_ptk)(const uint8_t tk[16], const uint8_t *seq,
	    size_t seq_len, const uint8_t ap[6], void *arg);
	int	(*install_gtk)(unsigned int idx, const uint8_t *gtk,
	    size_t len, const uint8_t *rsc, size_t rsc_len, void *arg);
	int	(*set_authorized)(const uint8_t ap[6], void *arg);
};

struct sta_stats {
	unsigned int	eapol_rx;
	unsigned int	eapol_tx;
	unsigned int	msg1;
	unsigned int	msg3;
	unsigned int	parse_fail;
	unsigned int	mic_fail;
	unsigned int	replay_drop;
	unsigned int	key_fail;
	unsigned int	state;
};

struct sta_sm {
	struct sta_cfg		cfg;
	const struct sta_ops	*ops;
	void			*arg;

	uint8_t			pmk[STA_PMK_LEN];
	uint8_t			ptk[STA_PTK_LEN];
	uint8_t			anonce[STA_NONCE_LEN];
	uint8_t			snonce[STA_NONCE_LEN];
	uint8_t			replay[8];
	uint8_t			gtk[32];
	unsigned int		gtk_len;
	unsigned int		gtk_idx;
	int			state;
	int			ptk_installed;
	int			gtk_installed;
	struct sta_stats	stats;
};

/* Derive the PMK and arm the machine for msg1. Returns 0 on success. */
int sta_init(struct sta_sm *sm, const struct sta_cfg *cfg,
    const struct sta_ops *ops, void *arg);

/* Feed one received EAPOL-Key PDU (starting at the 802.1X header). Returns 0
 * when the PDU was handled or safely ignored, -1 on a fatal handshake error
 * (state becomes FAIL). */
int sta_rx_eapol(struct sta_sm *sm, const uint8_t *pdu, size_t len);

int sta_state(const struct sta_sm *sm);
void sta_stats_get(const struct sta_sm *sm, struct sta_stats *out);

#endif /* STA_SM_H */
