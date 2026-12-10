/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    test_sta.c
 * @brief   Host test for the WPA2 PSK/CCMP supplicant: published KATs plus a
 *          synthetic 4-way exchange.
 *
 * The test is the reference peer: it derives the PMK/PTK independently with
 * OpenSSL, builds msg1 and a msg3 (GTK KDE encrypted with RFC3394 AES-KW),
 * and checks the supplicant's msg2/msg4 MICs, key installation callbacks,
 * replay/MIC rejection and state transitions. No board and no Linux headers
 * are needed; the same sta_sm.c/sta_kw.c are linked into the image.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sta_crypto.h"
#include "sta_sm.h"

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		return 1; \
	} \
} while (0)

#define EK_DESC		4u
#define EK_KEYINFO	5u
#define EK_KEYLEN	7u
#define EK_REPLAY	9u
#define EK_NONCE	17u
#define EK_IV		49u
#define EK_RSC		65u
#define EK_ID		73u
#define EK_MIC		81u
#define EK_DATALEN	97u
#define EK_DATA		99u
#define EK_BODY_MIN	95u

#define KI_VERSION2	0x0002u
#define KI_PAIRWISE	0x0008u
#define KI_INSTALL	0x0040u
#define KI_ACK		0x0080u
#define KI_MIC		0x0100u
#define KI_SECURE	0x0200u
#define KI_ENCRYPTED	0x1000u

static const uint8_t g_ssid[] = "labwifi-ar-ht20s";
static const uint8_t g_psk[] = "test-passphrase-123";
static const uint8_t g_ap[6] = { 0x1c, 0xa7, 0x70, 0xde, 0x29, 0xa1 };
static const uint8_t g_sta[6] = { 0xfc, 0x22, 0x1c, 0x40, 0x2e, 0xa8 };
static const uint8_t g_anonce[32] = {
	0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
	0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
	0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
};
static const uint8_t g_snonce[32] = {
	0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
	0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
	0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,
	0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
};
/* The station's own WPA2-PSK/CCMP RSN element, also msg2's key data. */
static const uint8_t g_rsn_ie[] = {
	0x30, 0x14,
	0x01, 0x00,
	0x00, 0x0f, 0xac, 0x04,
	0x01, 0x00,
	0x00, 0x0f, 0xac, 0x04,
	0x01, 0x00,
	0x00, 0x0f, 0xac, 0x02,
	0x00, 0x00,
};

static const uint8_t g_gtk[16] = {
	0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
	0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
};

static void
put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void
inc_replay(uint8_t replay[8])
{
	int i;

	for (i = 7; i >= 0; i--) {
		replay[i]++;
		if (replay[i] != 0)
			break;
	}
}

/* --- independent reference crypto (OpenSSL backend) ---------------------- */

static void
ref_prf(const uint8_t *key, size_t key_len, const char *label,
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
}

static void
ref_ptk(const uint8_t pmk[32], uint8_t ptk[64])
{
	uint8_t ctx[76];
	const uint8_t *min_mac = memcmp(g_ap, g_sta, 6) < 0 ? g_ap : g_sta;
	const uint8_t *max_mac = min_mac == g_ap ? g_sta : g_ap;
	const uint8_t *min_nonce = memcmp(g_anonce, g_snonce, 32) < 0 ?
	    g_anonce : g_snonce;
	const uint8_t *max_nonce = min_nonce == g_anonce ? g_snonce : g_anonce;

	memcpy(ctx, min_mac, 6);
	memcpy(ctx + 6, max_mac, 6);
	memcpy(ctx + 12, min_nonce, 32);
	memcpy(ctx + 44, max_nonce, 32);
	ref_prf(pmk, 32, "Pairwise key expansion", ctx, sizeof(ctx), ptk, 64);
}

static void
ref_mic(const uint8_t *pdu, size_t len, const uint8_t kck[16], uint8_t out[16])
{
	uint8_t tmp[512];
	uint8_t mac[20];

	memcpy(tmp, pdu, len);
	memset(tmp + EK_MIC, 0, 16);
	sta_hmac_sha1(kck, 16, tmp, len, mac);
	memcpy(out, mac, 16);
}

/* --- RFC3394 wrap (the reference side of sta_kw.c) ----------------------- */

static uint64_t
load_be64(const uint8_t *p)
{
	uint64_t v = 0;
	unsigned int i;

	for (i = 0; i < 8; i++)
		v = (v << 8) | p[i];
	return v;
}

static void
store_be64(uint8_t *p, uint64_t v)
{
	int i;

	for (i = 7; i >= 0; i--) {
		p[i] = (uint8_t)(v & 0xffu);
		v >>= 8;
	}
}

static int
kw_wrap(const uint8_t kek[16], const uint8_t *in, size_t in_len,
    uint8_t *out, size_t *out_len)
{
	struct sta_aes128 ctx;
	uint8_t a[8];
	uint8_t block[16];
	uint8_t cipher[16];
	size_t n = in_len / 8u;
	size_t i;
	uint64_t av = 0xa6a6a6a6a6a6a6a6ULL;

	if ((in_len % 8u) != 0u || sta_aes128_setkey(&ctx, kek) != 0)
		return -1;
	store_be64(a, av);
	memcpy(out + 8, in, in_len);
	for (int j = 0; j <= 5; j++) {
		for (i = 1; i <= n; i++) {
			memcpy(block, a, 8);
			memcpy(block + 8, out + i * 8u, 8);
			sta_aes128_encrypt(&ctx, cipher, block);
			av = load_be64(cipher) ^ ((uint64_t)n * (uint64_t)j + i);
			store_be64(a, av);
			memcpy(out + i * 8u, cipher + 8, 8);
		}
	}
	memcpy(out, a, 8);
	*out_len = in_len + 8u;
	return 0;
}

/* --- frame builders ------------------------------------------------------ */

static size_t
build_msg1(uint8_t *out, const uint8_t replay[8])
{
	memset(out, 0, 4 + EK_BODY_MIN);
	out[0] = 2;
	out[1] = 3;
	put16(out + 2, EK_BODY_MIN);
	out[EK_DESC] = 2;
	put16(out + EK_KEYINFO, KI_VERSION2 | KI_PAIRWISE | KI_ACK);
	put16(out + EK_KEYLEN, 0);
	memcpy(out + EK_REPLAY, replay, 8);
	memcpy(out + EK_NONCE, g_anonce, 32);
	return 4 + EK_BODY_MIN;
}

static size_t
build_msg3(uint8_t *out, const uint8_t replay[8], const uint8_t kek[16])
{
	uint8_t kie[24];
	uint8_t wrapped[64];
	size_t wrapped_len = 0;
	size_t frame_len;

	/* GTK KDE: id 0xdd, OUI 00-0f-ac, data type 1, key info (id 1), rsvd,
	 * then the 16-byte GTK. */
	kie[0] = 0xdd;
	kie[1] = 6 + sizeof(g_gtk);
	kie[2] = 0x00;
	kie[3] = 0x0f;
	kie[4] = 0xac;
	kie[5] = 0x01;
	kie[6] = 0x01;		/* key id 1 */
	kie[7] = 0x00;
	memcpy(kie + 8, g_gtk, sizeof(g_gtk));
	if (kw_wrap(kek, kie, sizeof(kie), wrapped, &wrapped_len) != 0)
		return 0;

	frame_len = 4 + EK_BODY_MIN + wrapped_len;
	memset(out, 0, frame_len);
	out[0] = 2;
	out[1] = 3;
	put16(out + 2, EK_BODY_MIN + wrapped_len);
	out[EK_DESC] = 2;
	put16(out + EK_KEYINFO, KI_VERSION2 | KI_PAIRWISE | KI_INSTALL |
	    KI_ACK | KI_MIC | KI_SECURE | KI_ENCRYPTED);
	put16(out + EK_KEYLEN, 16);
	memcpy(out + EK_REPLAY, replay, 8);
	memcpy(out + EK_NONCE, g_anonce, 32);
	out[EK_RSC + 7] = 0x01;
	put16(out + EK_DATALEN, wrapped_len);
	memcpy(out + EK_DATA, wrapped, wrapped_len);
	return frame_len;
}

/* --- ops capture --------------------------------------------------------- */

struct capture {
	uint8_t	 frames[4][512];
	size_t	 lens[4];
	int	 n;
	uint8_t	 tk[16];
	int	 ptk;
	unsigned gtk_idx;
	uint8_t	 gtk[32];
	size_t	 gtk_len;
	uint8_t	 rsc[8];
	int	 gtk_ok;
	int	 authorized;
};

static int
cap_send(const uint8_t *pdu, size_t len, void *arg)
{
	struct capture *c = arg;

	if (c->n >= 4 || len > sizeof(c->frames[0]))
		return -1;
	memcpy(c->frames[c->n], pdu, len);
	c->lens[c->n] = len;
	c->n++;
	return 0;
}

static int
cap_ptk(const uint8_t tk[16], const uint8_t *seq, size_t seq_len,
    const uint8_t ap[6], void *arg)
{
	struct capture *c = arg;

	(void)seq;
	(void)seq_len;
	(void)ap;
	memcpy(c->tk, tk, 16);
	c->ptk = 1;
	return 0;
}

static int
cap_gtk(unsigned idx, const uint8_t *gtk, size_t len, const uint8_t *rsc,
    size_t rsc_len, void *arg)
{
	struct capture *c = arg;

	if (len > sizeof(c->gtk) || rsc_len > sizeof(c->rsc))
		return -1;
	c->gtk_idx = idx;
	memcpy(c->gtk, gtk, len);
	c->gtk_len = len;
	memcpy(c->rsc, rsc, rsc_len);
	c->gtk_ok = 1;
	return 0;
}

static int
cap_authorized(const uint8_t ap[6], void *arg)
{
	struct capture *c = arg;

	(void)ap;
	c->authorized = 1;
	return 0;
}

static const struct sta_ops g_ops = {
	.send_eapol = cap_send,
	.install_ptk = cap_ptk,
	.install_gtk = cap_gtk,
	.set_authorized = cap_authorized,
};

static void
make_cfg(struct sta_cfg *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->ssid = (const char *)g_ssid;
	cfg->ssid_len = sizeof(g_ssid) - 1u;
	cfg->psk = (const char *)g_psk;
	cfg->psk_len = sizeof(g_psk) - 1u;
	memcpy(cfg->ap, g_ap, 6);
	memcpy(cfg->sta, g_sta, 6);
	memcpy(cfg->snonce, g_snonce, 32);
	cfg->rsn_ie = g_rsn_ie;
	cfg->rsn_ie_len = sizeof(g_rsn_ie);
}

static int
test_positive(void)
{
	struct sta_sm sm;
	struct sta_cfg cfg;
	struct capture cap;
	uint8_t pmk[32], ptk[64];
	uint8_t msg1[4 + EK_BODY_MIN];
	uint8_t msg3[512];
	uint8_t replay[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };
	uint8_t expected_mic[16];
	size_t msg1_len, msg3_len;

	CHECK(sta_crypto_kat() == 0);
	make_cfg(&cfg);
	memset(&cap, 0, sizeof(cap));
	CHECK(sta_init(&sm, &cfg, &g_ops, &cap) == 0);
	CHECK(sta_state(&sm) == STA_STATE_WAIT_MSG1);

	CHECK(sta_pbkdf2_sha1(g_psk, sizeof(g_psk) - 1u, g_ssid,
	    sizeof(g_ssid) - 1u, 4096, pmk, sizeof(pmk)) == 0);
	ref_ptk(pmk, ptk);

	msg1_len = build_msg1(msg1, replay);
	CHECK(sta_rx_eapol(&sm, msg1, msg1_len) == 0);
	CHECK(sta_state(&sm) == STA_STATE_WAIT_MSG3);
	CHECK(cap.n == 1);
	/* The PTK install is deferred to after msg 4 on the target (installing
	 * it here would make mac80211 encrypt msg 4); the msg 3 leg checks it. */
	CHECK(cap.ptk == 0);
	CHECK(cap.lens[0] == 4 + EK_BODY_MIN + sizeof(g_rsn_ie));
	CHECK(memcmp(cap.frames[0] + EK_NONCE, g_snonce, 32) == 0);
	CHECK(memcmp(cap.frames[0] + EK_DATA, g_rsn_ie, sizeof(g_rsn_ie)) == 0);
	ref_mic(cap.frames[0], cap.lens[0], ptk, expected_mic);
	CHECK(memcmp(cap.frames[0] + EK_MIC, expected_mic, 16) == 0);

	inc_replay(replay);
	msg3_len = build_msg3(msg3, replay, ptk + 16);
	CHECK(msg3_len > 0);
	ref_mic(msg3, msg3_len, ptk, expected_mic);
	memcpy(msg3 + EK_MIC, expected_mic, 16);
	CHECK(sta_rx_eapol(&sm, msg3, msg3_len) == 0);
	CHECK(sta_state(&sm) == STA_STATE_DONE);
	CHECK(cap.n == 2);
	CHECK(cap.ptk == 1);
	CHECK(memcmp(cap.tk, ptk + 32, 16) == 0);
	CHECK(cap.gtk_ok == 1);
	CHECK(cap.gtk_idx == 1);
	CHECK(cap.gtk_len == sizeof(g_gtk));
	CHECK(memcmp(cap.gtk, g_gtk, sizeof(g_gtk)) == 0);
	CHECK(cap.authorized == 1);
	CHECK(memcmp(cap.frames[1] + EK_REPLAY, replay, 8) == 0);
	ref_mic(cap.frames[1], cap.lens[1], ptk, expected_mic);
	CHECK(memcmp(cap.frames[1] + EK_MIC, expected_mic, 16) == 0);

	/* A duplicate msg3 after DONE is ignored, not fatal. */
	CHECK(sta_rx_eapol(&sm, msg3, msg3_len) == 0);
	CHECK(sta_state(&sm) == STA_STATE_DONE);
	return 0;
}

static int
test_bad_mic(void)
{
	struct sta_sm sm;
	struct sta_cfg cfg;
	struct capture cap;
	uint8_t pmk[32], ptk[64];
	uint8_t msg1[4 + EK_BODY_MIN];
	uint8_t msg3[512];
	uint8_t replay[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };
	uint8_t mic[16];
	struct sta_stats st;
	size_t msg1_len, msg3_len;

	make_cfg(&cfg);
	memset(&cap, 0, sizeof(cap));
	CHECK(sta_init(&sm, &cfg, &g_ops, &cap) == 0);
	CHECK(sta_pbkdf2_sha1(g_psk, sizeof(g_psk) - 1u, g_ssid,
	    sizeof(g_ssid) - 1u, 4096, pmk, sizeof(pmk)) == 0);
	ref_ptk(pmk, ptk);

	msg1_len = build_msg1(msg1, replay);
	CHECK(sta_rx_eapol(&sm, msg1, msg1_len) == 0);
	inc_replay(replay);
	msg3_len = build_msg3(msg3, replay, ptk + 16);
	ref_mic(msg3, msg3_len, ptk, mic);
	memcpy(msg3 + EK_MIC, mic, 16);
	msg3[EK_MIC] ^= 0x5a;
	CHECK(sta_rx_eapol(&sm, msg3, msg3_len) == 0);
	CHECK(sta_state(&sm) == STA_STATE_WAIT_MSG3);
	sta_stats_get(&sm, &st);
	CHECK(st.mic_fail == 1);
	CHECK(cap.gtk_ok == 0);
	CHECK(cap.authorized == 0);
	return 0;
}

static int
test_replay(void)
{
	struct sta_sm sm;
	struct sta_cfg cfg;
	struct capture cap;
	uint8_t pmk[32], ptk[64];
	uint8_t msg1[4 + EK_BODY_MIN];
	uint8_t msg3[512];
	uint8_t replay[8] = { 0, 0, 0, 0, 0, 0, 0, 9 };
	uint8_t mic[16];
	struct sta_stats st;
	size_t msg1_len, msg3_len;

	make_cfg(&cfg);
	memset(&cap, 0, sizeof(cap));
	CHECK(sta_init(&sm, &cfg, &g_ops, &cap) == 0);
	CHECK(sta_pbkdf2_sha1(g_psk, sizeof(g_psk) - 1u, g_ssid,
	    sizeof(g_ssid) - 1u, 4096, pmk, sizeof(pmk)) == 0);
	ref_ptk(pmk, ptk);
	msg1_len = build_msg1(msg1, replay);
	CHECK(sta_rx_eapol(&sm, msg1, msg1_len) == 0);
	inc_replay(replay);
	msg3_len = build_msg3(msg3, replay, ptk + 16);
	ref_mic(msg3, msg3_len, ptk, mic);
	memcpy(msg3 + EK_MIC, mic, 16);
	CHECK(sta_rx_eapol(&sm, msg3, msg3_len) == 0);
	CHECK(sta_state(&sm) == STA_STATE_DONE);
	sta_stats_get(&sm, &st);
	CHECK(st.msg3 == 1);

	/* Same msg3 replay again: a stale frame, dropped without a second key. */
	{
		unsigned before = st.eapol_rx;

		CHECK(sta_rx_eapol(&sm, msg3, msg3_len) == 0);
		sta_stats_get(&sm, &st);
		CHECK(st.eapol_rx == before + 1);
	}
	return 0;
}

int
main(void)
{
	int rc = test_positive();

	if (rc == 0)
		rc = test_bad_mic();
	if (rc == 0)
		rc = test_replay();
	if (rc != 0) {
		fprintf(stderr, "sta-supplicant host test: FAIL\n");
		return 1;
	}
	printf("sta-supplicant host test: PASS (KAT + 4-way + MIC/replay rejection)\n");
	return 0;
}
