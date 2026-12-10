/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    sta_crypto_kernel.c
 * @brief   The target backend of sta_crypto.h: the pinned kernel's GPL
 *          lib/crypto units, linked into the image without a source patch.
 *
 * @design the project's GPL source model (docs/GPL-SOURCES.md §4) says pure
 *         kernel algorithms are compiled from the external tree instead of
 *         being copied into BSD-3 code. SHA-1/HMAC-SHA1 come from
 *         external/linux/lib/crypto/sha1.c and the AES block from
 *         external/linux/lib/crypto/aes.c; both are listed in
 *         manifests/linux-b98a1dfd.sources and compiled by make gpl. This
 *         file only adapts their signatures to the plain-C face and owns the
 *         PBKDF2 loop (WPA2-specific, not a kernel library entry).
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <crypto/aes.h>
#include <crypto/sha1.h>

#include "sta_crypto.h"

_Static_assert(sizeof(struct aes_key) <= sizeof(((struct sta_aes128 *)0)->opaque),
    "sta_aes128 opaque block is too small for struct aes_key");

void
sta_sha1(const uint8_t *data, size_t len, uint8_t out[20])
{
	sha1(data, len, out);
}

void
sta_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data,
    size_t len, uint8_t out[20])
{
	hmac_sha1_usingrawkey(key, key_len, data, len, out);
}

int
sta_pbkdf2_sha1(const uint8_t *pass, size_t pass_len, const uint8_t *salt,
    size_t salt_len, unsigned iterations, uint8_t *out, size_t out_len)
{
	uint8_t u[20];
	uint8_t t[20];
	size_t produced = 0;
	uint32_t counter = 1;

	if (pass == NULL || salt == NULL || out == NULL || iterations == 0)
		return -1;
	while (produced < out_len) {
		struct hmac_sha1_ctx ctx;
		size_t i;
		size_t n;
		uint8_t be_counter[4];

		be_counter[0] = (uint8_t)(counter >> 24);
		be_counter[1] = (uint8_t)(counter >> 16);
		be_counter[2] = (uint8_t)(counter >> 8);
		be_counter[3] = (uint8_t)counter;

		hmac_sha1_init_usingrawkey(&ctx, pass, pass_len);
		hmac_sha1_update(&ctx, salt, salt_len);
		hmac_sha1_update(&ctx, be_counter, sizeof(be_counter));
		hmac_sha1_final(&ctx, u);
		memcpy(t, u, sizeof(t));
		for (i = 1; i < iterations; i++) {
			hmac_sha1_usingrawkey(pass, pass_len, u, sizeof(u), u);
			for (n = 0; n < sizeof(t); n++)
				t[n] ^= u[n];
		}
		n = out_len - produced;
		if (n > sizeof(t))
			n = sizeof(t);
		memcpy(out + produced, t, n);
		produced += n;
		counter++;
	}
	memset(u, 0, sizeof(u));
	memset(t, 0, sizeof(t));
	return 0;
}

int
sta_aes128_setkey(struct sta_aes128 *ctx, const uint8_t key[16])
{
	struct aes_key *k = (struct aes_key *)ctx->opaque;

	if (ctx == NULL || key == NULL)
		return -1;
	return aes_preparekey(k, key, 16) == 0 ? 0 : -1;
}

void
sta_aes128_encrypt(const struct sta_aes128 *ctx, uint8_t out[16],
    const uint8_t in[16])
{
	aes_encrypt((const struct aes_key *)ctx->opaque, out, in);
}

void
sta_aes128_decrypt(const struct sta_aes128 *ctx, uint8_t out[16],
    const uint8_t in[16])
{
	aes_decrypt((const struct aes_key *)ctx->opaque, out, in);
}
