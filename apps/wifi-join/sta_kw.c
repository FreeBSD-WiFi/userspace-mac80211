/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    sta_kw.c
 * @brief   RFC3394 AES Key Unwrap, the one piece of key material handling the
 *          4-way handshake does itself.
 *
 * WPA2-PSK/CCMP (key descriptor version 2) delivers the GTK in msg3 encrypted
 * with the KEK by AES Key Wrap. The wrap/unwrap algorithm is RFC3394; the AES
 * block comes from sta_crypto.h, so this file is portable between the target
 * backend (kernel lib/crypto) and the host backend (OpenSSL) and is covered by
 * the RFC3394 known-answer vector in sta_crypto_kat.c.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sta_crypto.h"

#define KW_CHECK_WORD	0xa6a6a6a6a6a6a6a6ULL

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

int
sta_aes_unwrap(const uint8_t *kek, size_t kek_len, const uint8_t *in,
    size_t in_len, uint8_t *out, size_t *out_len)
{
	struct sta_aes128 ctx;
	uint8_t a[8];
	uint8_t block[16];
	uint8_t plain[16];
	uint64_t av;
	size_t n;
	int j;
	size_t i;

	if (kek == NULL || kek_len != 16u || in == NULL || in_len < 24u ||
	    (in_len % 8u) != 0u || out == NULL || out_len == NULL)
		return -1;
	n = in_len / 8u - 1u;
	if (n * 8u > *out_len)
		return -1;
	if (sta_aes128_setkey(&ctx, kek) != 0)
		return -1;

	memcpy(a, in, 8);
	memcpy(out, in + 8, n * 8u);
	for (j = 5; j >= 0; j--) {
		for (i = n; i >= 1; i--) {
			uint64_t t = (uint64_t)n * (uint64_t)j + (uint64_t)i;

			/* RFC3394 2.2.2: B = AES-1(K, (A ^ t) | R[i]); A = MSB(B),
			 * R[i] = LSB(B). The counter is mixed into A before the
			 * decryption, not after it. */
			av = load_be64(a) ^ t;
			store_be64(a, av);
			memcpy(block, a, 8);
			memcpy(block + 8, out + (i - 1u) * 8u, 8);
			sta_aes128_decrypt(&ctx, plain, block);
			memcpy(a, plain, 8);
			memcpy(out + (i - 1u) * 8u, plain + 8, 8);
		}
	}
	if (load_be64(a) != KW_CHECK_WORD)
		return -1;
	*out_len = n * 8u;
	return 0;
}
