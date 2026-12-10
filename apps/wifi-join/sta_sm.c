/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    sta_sm.c
 * @brief   The WPA2-PSK/CCMP 4-way handshake state machine.
 *
 * Message format is IEEE 802.11i / 802.1X-2004: the EAPOL-Key body is
 * descriptor type 2 (RSN), key descriptor version 2 (HMAC-SHA1 MIC, AES Key
 * Wrap for the GTK). Offsets are byte offsets in the EAPOL PDU, not C structs:
 * the wire format is big-endian and unaligned, and a packed struct would make
 * the field access depend on the compiler.
 *
 * Replay/nonce rules follow hostapd/wpa_supplicant's sta side:
 *   - msg1 arms the handshake and sets the replay counter;
 *   - msg2 echoes msg1's replay counter and carries the SNonce;
 *   - msg3 must have a replay counter greater than the stored one; its MIC is
 *     checked over the frame with the MIC field zeroed;
 *   - msg4 echoes msg3's replay counter with the secure bit set.
 *
 * The machine is deliberately transport-free and OS-free so the host test can
 * drive the same EAPOL parser and builders with OpenSSL as the crypto backend.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sta_crypto.h"
#include "sta_sm.h"

/* --- EAPOL / EAPOL-Key wire offsets -------------------------------------- */

#define EAPOL_HDR_LEN		4u
#define EAPOL_TYPE_KEY		3u
#define EAPOL_KEY_DESC_RSN	2u

#define EK_DESC			4u	/* descriptor type */
#define EK_KEYINFO		5u	/* 2 bytes */
#define EK_KEYLEN		7u	/* 2 bytes */
#define EK_REPLAY		9u	/* 8 bytes */
#define EK_NONCE		17u	/* 32 bytes */
#define EK_IV			49u	/* 16 bytes */
#define EK_RSC			65u	/* 8 bytes */
#define EK_ID			73u	/* 8 bytes */
#define EK_MIC			81u	/* 16 bytes */
#define EK_DATALEN		97u	/* 2 bytes */
#define EK_DATA			99u
#define EK_BODY_MIN		95u
#define EK_FRAME_MIN		(EAPOL_HDR_LEN + EK_BODY_MIN)

#define KEY_INFO_VERSION_MASK	0x0007u
#define KEY_INFO_VERSION_AES	2u
#define KEY_INFO_PAIRWISE	0x0008u
#define KEY_INFO_INSTALL	0x0040u
#define KEY_INFO_ACK		0x0080u
#define KEY_INFO_MIC		0x0100u
#define KEY_INFO_SECURE		0x0200u
#define KEY_INFO_ENCRYPTED	0x1000u

#define KDE_GTK_OUI_0		0x00u
#define KDE_GTK_OUI_1		0x0fu
#define KDE_GTK_OUI_2		0xacu
#define KDE_GTK_DATA_TYPE	1u

/* --- small big-endian helpers -------------------------------------------- */

static uint16_t
rd16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void
wr16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static int
mac_less(const uint8_t *a, const uint8_t *b, size_t n)
{
	return memcmp(a, b, n) < 0;
}

/* --- primitives ---------------------------------------------------------- */

static void
sta_prf(const uint8_t *key, size_t key_len, const char *label,
    const uint8_t *data, size_t data_len, uint8_t *out, size_t out_len)
{
	uint8_t buf[160];
	uint8_t hash[20];
	size_t label_len = strlen(label) + 1u;
	size_t pos = 0;
	uint8_t counter = 0;

	while (pos < out_len) {
		size_t n = 0;
		size_t take;

		memcpy(buf, label, label_len);
		n += label_len;
		memcpy(buf + n, data, data_len);
		n += data_len;
		buf[n++] = counter;
		sta_hmac_sha1(key, key_len, buf, n, hash);
		take = out_len - pos;
		if (take > sizeof(hash))
			take = sizeof(hash);
		memcpy(out + pos, hash, take);
		pos += take;
		counter++;
	}
	memset(buf, 0, sizeof(buf));
	memset(hash, 0, sizeof(hash));
}

static void
derive_ptk(struct sta_sm *sm)
{
	uint8_t context[76];
	const uint8_t *min_mac;
	const uint8_t *max_mac;
	const uint8_t *min_nonce;
	const uint8_t *max_nonce;

	if (mac_less(sm->cfg.ap, sm->cfg.sta, 6)) {
		min_mac = sm->cfg.ap;
		max_mac = sm->cfg.sta;
	} else {
		min_mac = sm->cfg.sta;
		max_mac = sm->cfg.ap;
	}
	if (mac_less(sm->anonce, sm->snonce, STA_NONCE_LEN)) {
		min_nonce = sm->anonce;
		max_nonce = sm->snonce;
	} else {
		min_nonce = sm->snonce;
		max_nonce = sm->anonce;
	}
	memcpy(context + 0, min_mac, 6);
	memcpy(context + 6, max_mac, 6);
	memcpy(context + 12, min_nonce, STA_NONCE_LEN);
	memcpy(context + 12 + STA_NONCE_LEN, max_nonce, STA_NONCE_LEN);
	sta_prf(sm->pmk, sizeof(sm->pmk), "Pairwise key expansion", context,
	    sizeof(context), sm->ptk, sizeof(sm->ptk));
	memset(context, 0, sizeof(context));
}

/* MIC over the EAPOL frame (EAPOL header included), MIC field zeroed. */
static int
eapol_mic(const uint8_t *pdu, size_t len, const uint8_t kck[16],
    uint8_t out[16])
{
	uint8_t tmp[STA_EAPOL_MAX];
	uint8_t mac[20];

	if (len > sizeof(tmp) || len < EK_MIC + 16u)
		return -1;
	memcpy(tmp, pdu, len);
	memset(tmp + EK_MIC, 0, 16);
	sta_hmac_sha1(kck, 16, tmp, len, mac);
	memcpy(out, mac, 16);
	memset(tmp, 0, sizeof(tmp));
	memset(mac, 0, sizeof(mac));
	return 0;
}

/* --- frame builders ------------------------------------------------------ */

static int
send_msg2(struct sta_sm *sm)
{
	uint8_t frame[STA_EAPOL_MAX];
	size_t frame_len;
	size_t ie_len = sm->cfg.rsn_ie_len;
	uint8_t mic[16];
	uint16_t key_info = KEY_INFO_VERSION_AES | KEY_INFO_PAIRWISE |
	    KEY_INFO_MIC;

	if (ie_len > STA_EAPOL_MAX - EK_DATA)
		return -1;
	frame_len = EK_DATA + ie_len;
	memset(frame, 0, frame_len);
	frame[0] = 2;			/* EAPOL version */
	frame[1] = EAPOL_TYPE_KEY;
	wr16(frame + 2, EK_BODY_MIN + ie_len);
	frame[EK_DESC] = EAPOL_KEY_DESC_RSN;
	wr16(frame + EK_KEYINFO, key_info);
	wr16(frame + EK_KEYLEN, 0);
	memcpy(frame + EK_REPLAY, sm->replay, 8);
	memcpy(frame + EK_NONCE, sm->snonce, STA_NONCE_LEN);
	wr16(frame + EK_DATALEN, (uint16_t)ie_len);
	if (ie_len != 0u)
		memcpy(frame + EK_DATA, sm->cfg.rsn_ie, ie_len);

	if (eapol_mic(frame, frame_len, sm->ptk, mic) != 0)
		return -1;
	memcpy(frame + EK_MIC, mic, sizeof(mic));
	if (sm->ops->send_eapol(frame, frame_len, sm->arg) != 0)
		return -1;
	sm->stats.eapol_tx++;
	return 0;
}

static int
send_msg4(struct sta_sm *sm)
{
	uint8_t frame[EAPOL_HDR_LEN + EK_BODY_MIN];
	uint8_t mic[16];
	uint16_t key_info = KEY_INFO_VERSION_AES | KEY_INFO_PAIRWISE |
	    KEY_INFO_MIC | KEY_INFO_SECURE;

	frame[0] = 2;
	frame[1] = EAPOL_TYPE_KEY;
	wr16(frame + 2, EK_BODY_MIN);
	frame[EK_DESC] = EAPOL_KEY_DESC_RSN;
	wr16(frame + EK_KEYINFO, key_info);
	wr16(frame + EK_KEYLEN, 0);
	memcpy(frame + EK_REPLAY, sm->replay, 8);
	memset(frame + EK_NONCE, 0, STA_NONCE_LEN);
	memset(frame + EK_IV, 0, 16);
	memset(frame + EK_RSC, 0, 8);
	memset(frame + EK_ID, 0, 8);
	memset(frame + EK_MIC, 0, 16);
	wr16(frame + EK_DATALEN, 0);

	if (eapol_mic(frame, sizeof(frame), sm->ptk, mic) != 0)
		return -1;
	memcpy(frame + EK_MIC, mic, sizeof(mic));
	if (sm->ops->send_eapol(frame, sizeof(frame), sm->arg) != 0)
		return -1;
	sm->stats.eapol_tx++;
	return 0;
}

/* --- GTK KDE parser ------------------------------------------------------ */

static int
kde_find_gtk(const uint8_t *data, size_t len, unsigned int *idx,
    const uint8_t **gtk, size_t *gtk_len)
{
	size_t i = 0;

	while (i + 2u <= len) {
		uint8_t type = data[i];
		uint8_t elen = data[i + 1];

		if ((size_t)elen > len - i - 2u)
			break;
		if (type == 0xddu && elen >= 6u &&
		    data[i + 2] == KDE_GTK_OUI_0 &&
		    data[i + 3] == KDE_GTK_OUI_1 &&
		    data[i + 4] == KDE_GTK_OUI_2 &&
		    data[i + 5] == KDE_GTK_DATA_TYPE) {
			uint8_t key_info = data[i + 6];

			*idx = (unsigned int)(key_info & 0x03u);
			if (gtk != NULL) {
				*gtk = data + i + 8;
				*gtk_len = (size_t)elen - 6u;
			}
			return 0;
		}
		i += 2u + elen;
	}
	return -1;
}

/* --- msg1 / msg3 --------------------------------------------------------- */

static int
handle_msg1(struct sta_sm *sm, const uint8_t *pdu, size_t len)
{
	uint16_t key_info = rd16(pdu + EK_KEYINFO);

	if ((key_info & KEY_INFO_ACK) == 0u ||
	    (key_info & KEY_INFO_MIC) != 0u ||
	    (key_info & KEY_INFO_PAIRWISE) == 0u) {
		sm->stats.parse_fail++;
		return 0;
	}
	if ((key_info & KEY_INFO_VERSION_MASK) != KEY_INFO_VERSION_AES) {
		sm->stats.parse_fail++;
		return 0;
	}
	/* A msg1 with an older replay counter is a stale retransmission. */
	if (sm->state != STA_STATE_WAIT_MSG1 &&
	    memcmp(pdu + EK_REPLAY, sm->replay, 8) < 0) {
		sm->stats.replay_drop++;
		return 0;
	}
	if (len < EAPOL_HDR_LEN + EK_BODY_MIN)
		return 0;
	memcpy(sm->replay, pdu + EK_REPLAY, 8);
	memcpy(sm->anonce, pdu + EK_NONCE, STA_NONCE_LEN);
	derive_ptk(sm);
	sm->stats.msg1++;

	if (send_msg2(sm) != 0)
		goto fail;
	/* Install the PTK only after msg 4: an installed key makes mac80211
	 * encrypt the EAPOL frames that follow, and the AP cannot decrypt the
	 * msg 4 it expects in the clear (it retries msg 3). */
	sm->state = STA_STATE_WAIT_MSG3;
	return 0;
fail:
	sm->stats.key_fail++;
	sm->state = STA_STATE_FAIL;
	return -1;
}

static int
handle_msg3(struct sta_sm *sm, const uint8_t *pdu, size_t len)
{
	uint16_t key_info = rd16(pdu + EK_KEYINFO);
	uint16_t key_data_len = rd16(pdu + EK_DATALEN);
	uint8_t mic[16];
	uint8_t plain[STA_EAPOL_MAX];
	size_t plain_len = sizeof(plain);
	const uint8_t *gtk = NULL;
	size_t gtk_len = 0;
	unsigned int gtk_idx = 0;

	if ((key_info & KEY_INFO_MIC) == 0u ||
	    (key_info & KEY_INFO_ACK) == 0u ||
	    (key_info & KEY_INFO_PAIRWISE) == 0u ||
	    (key_info & KEY_INFO_VERSION_MASK) != KEY_INFO_VERSION_AES) {
		sm->stats.parse_fail++;
		return 0;
	}
	if (memcmp(pdu + EK_REPLAY, sm->replay, 8) <= 0) {
		sm->stats.replay_drop++;
		return 0;
	}
	if (eapol_mic(pdu, len, sm->ptk, mic) != 0)
		return 0;
	if (memcmp(mic, pdu + EK_MIC, 16) != 0) {
		sm->stats.mic_fail++;
		return 0;
	}
	if (memcmp(pdu + EK_NONCE, sm->anonce, STA_NONCE_LEN) != 0) {
		sm->stats.parse_fail++;
		return 0;
	}
	if ((size_t)key_data_len > len - EK_DATA) {
		sm->stats.parse_fail++;
		return 0;
	}
	memcpy(sm->replay, pdu + EK_REPLAY, 8);
	sm->stats.msg3++;

	if ((key_info & KEY_INFO_ENCRYPTED) != 0u) {
		if (sta_aes_unwrap(sm->ptk + 16, 16, pdu + EK_DATA,
		    key_data_len, plain, &plain_len) != 0) {
			sm->stats.key_fail++;
			return -1;
		}
	} else {
		if ((size_t)key_data_len > sizeof(plain))
			return -1;
		memcpy(plain, pdu + EK_DATA, key_data_len);
		plain_len = key_data_len;
	}

	if (kde_find_gtk(plain, plain_len, &gtk_idx, &gtk, &gtk_len) != 0 ||
	    gtk_len == 0u || gtk_len > sizeof(sm->gtk)) {
		sm->stats.key_fail++;
		return -1;
	}
	memcpy(sm->gtk, gtk, gtk_len);
	sm->gtk_len = (unsigned int)gtk_len;
	sm->gtk_idx = gtk_idx;

	if (send_msg4(sm) != 0) {
		sm->stats.key_fail++;
		sm->state = STA_STATE_FAIL;
		return -1;
	}
	if (!sm->ptk_installed) {
		if (sm->ops->install_ptk(sm->ptk + 32, NULL, 0, sm->cfg.ap,
		    sm->arg) != 0) {
			sm->stats.key_fail++;
			sm->state = STA_STATE_FAIL;
			return -1;
		}
		sm->ptk_installed = 1;
	}
	if (sm->ops->install_gtk(gtk_idx, sm->gtk, sm->gtk_len,
	    pdu + EK_RSC, 8, sm->arg) != 0) {
		sm->stats.key_fail++;
		sm->state = STA_STATE_FAIL;
		return -1;
	}
	sm->gtk_installed = 1;
	if (sm->ops->set_authorized(sm->cfg.ap, sm->arg) != 0) {
		sm->stats.key_fail++;
		sm->state = STA_STATE_FAIL;
		return -1;
	}
	sm->state = STA_STATE_DONE;
	return 0;
}

/* --- public -------------------------------------------------------------- */

int
sta_init(struct sta_sm *sm, const struct sta_cfg *cfg,
    const struct sta_ops *ops, void *arg)
{
	if (sm == NULL || cfg == NULL || ops == NULL || cfg->ssid == NULL ||
	    cfg->psk == NULL || cfg->ssid_len == 0u || cfg->ssid_len > 32u ||
	    cfg->psk_len < 8u || cfg->psk_len > 63u)
		return -1;
	if (cfg->rsn_ie == NULL || cfg->rsn_ie_len < 2u ||
	    cfg->rsn_ie_len > STA_EAPOL_MAX - EK_DATA)
		return -1;
	if (ops->send_eapol == NULL || ops->install_ptk == NULL ||
	    ops->install_gtk == NULL || ops->set_authorized == NULL)
		return -1;
	memset(sm, 0, sizeof(*sm));
	sm->cfg = *cfg;
	memcpy(sm->snonce, cfg->snonce, STA_NONCE_LEN);
	if (sta_pbkdf2_sha1((const uint8_t *)cfg->psk, cfg->psk_len,
	    (const uint8_t *)cfg->ssid, cfg->ssid_len, 4096, sm->pmk,
	    sizeof(sm->pmk)) != 0)
		return -1;
	sm->ops = ops;
	sm->arg = arg;
	sm->state = STA_STATE_WAIT_MSG1;
	return 0;
}

int
sta_rx_eapol(struct sta_sm *sm, const uint8_t *pdu, size_t len)
{
	uint16_t key_info;

	if (sm == NULL || pdu == NULL || len < EK_FRAME_MIN)
		return 0;
	sm->stats.eapol_rx++;
	if (sm->state == STA_STATE_DONE || sm->state == STA_STATE_FAIL)
		return 0;
	if (pdu[1] != EAPOL_TYPE_KEY || pdu[EK_DESC] != EAPOL_KEY_DESC_RSN)
		return 0;
	if ((size_t)rd16(pdu + 2) + EAPOL_HDR_LEN != len)
		return 0;
	key_info = rd16(pdu + EK_KEYINFO);
	if ((key_info & KEY_INFO_MIC) != 0u)
		return handle_msg3(sm, pdu, len);
	return handle_msg1(sm, pdu, len);
}

int
sta_state(const struct sta_sm *sm)
{
	return sm != NULL ? sm->state : STA_STATE_IDLE;
}

void
sta_stats_get(const struct sta_sm *sm, struct sta_stats *out)
{
	if (sm != NULL && out != NULL) {
		*out = sm->stats;
		out->state = (unsigned int)sm->state;
	}
}
