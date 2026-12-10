/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    sta_crypto_host.c
 * @brief   The host-test backend of sta_crypto.h: OpenSSL, so the state
 *          machine and the RFC3394 unwrap run natively without the board's
 *          kernel lib/crypto tree.
 *
 * The target backend (apps/wifi-join/sta_crypto_kernel.c) is the one that
 * ships; this file exists only to make the same supplicant code testable on
 * the host. Its vectors are the same published KATs.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>

#include "sta_crypto.h"

void
sta_sha1(const uint8_t *data, size_t len, uint8_t out[20])
{
	SHA1(data, len, out);
}

void
sta_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data,
    size_t len, uint8_t out[20])
{
	unsigned int out_len = 0;

	(void)HMAC(EVP_sha1(), key, (int)key_len, data, len, out, &out_len);
}

int
sta_pbkdf2_sha1(const uint8_t *pass, size_t pass_len, const uint8_t *salt,
    size_t salt_len, unsigned iterations, uint8_t *out, size_t out_len)
{
	if (PKCS5_PBKDF2_HMAC((const char *)pass, (int)pass_len, salt,
	    (int)salt_len, (int)iterations, EVP_sha1(), (int)out_len,
	    out) != 1)
		return -1;
	return 0;
}

int
sta_aes128_setkey(struct sta_aes128 *ctx, const uint8_t key[16])
{
	if (ctx == NULL || key == NULL)
		return -1;
	memcpy(ctx->opaque, key, 16);
	return 0;
}

static void
aes128_ecb(const struct sta_aes128 *ctx, uint8_t out[16],
    const uint8_t in[16], int encrypt)
{
	EVP_CIPHER_CTX *evp = EVP_CIPHER_CTX_new();
	int len = 0;

	if (evp == NULL) {
		memset(out, 0, 16);
		return;
	}
	EVP_CIPHER_CTX_set_padding(evp, 0);
	if (encrypt)
		(void)EVP_EncryptInit_ex(evp, EVP_aes_128_ecb(), NULL,
		    ctx->opaque, NULL);
	else
		(void)EVP_DecryptInit_ex(evp, EVP_aes_128_ecb(), NULL,
		    ctx->opaque, NULL);
	if (encrypt) {
		(void)EVP_EncryptUpdate(evp, out, &len, in, 16);
		(void)EVP_EncryptFinal_ex(evp, out + len, &len);
	} else {
		(void)EVP_DecryptUpdate(evp, out, &len, in, 16);
		(void)EVP_DecryptFinal_ex(evp, out + len, &len);
	}
	EVP_CIPHER_CTX_free(evp);
}

void
sta_aes128_encrypt(const struct sta_aes128 *ctx, uint8_t out[16],
    const uint8_t in[16])
{
	aes128_ecb(ctx, out, in, 1);
}

void
sta_aes128_decrypt(const struct sta_aes128 *ctx, uint8_t out[16],
    const uint8_t in[16])
{
	aes128_ecb(ctx, out, in, 0);
}
