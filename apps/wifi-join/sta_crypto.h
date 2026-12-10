/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    sta_crypto.h
 * @brief   The WPA2 supplicant's crypto face: the four primitives the 4-way
 *          handshake needs, behind an interface a host test can implement
 *          with OpenSSL.
 *
 * The target implementation wraps the pinned kernel's lib/crypto units
 * (sha1_init/update/final, hmac_sha1_usingrawkey, aes_preparekey/encrypt/
 * decrypt), which are compiled from the external GPL tree with zero patches.
 * The host test implementation uses OpenSSL; the state machine and the
 * RFC3394 unwrap are portable C and run against either backend.
 */

#ifndef STA_CRYPTO_H
#define STA_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

/* AES-128 block context: large enough for the kernel's struct aes_key and
 * aligned for its round-key words. The host backend stores its OpenSSL key
 * material in the same block. */
struct sta_aes128 {
	uint8_t opaque[1024] __attribute__((aligned(16)));
};

void sta_sha1(const uint8_t *data, size_t len, uint8_t out[20]);

void sta_hmac_sha1(const uint8_t *key, size_t key_len,
    const uint8_t *data, size_t len, uint8_t out[20]);

/* PBKDF2-HMAC-SHA1, as WPA2's passphrase-to-PMK derivation. */
int sta_pbkdf2_sha1(const uint8_t *pass, size_t pass_len,
    const uint8_t *salt, size_t salt_len, unsigned iterations,
    uint8_t *out, size_t out_len);

int sta_aes128_setkey(struct sta_aes128 *ctx, const uint8_t key[16]);
void sta_aes128_encrypt(const struct sta_aes128 *ctx, uint8_t out[16],
    const uint8_t in[16]);
void sta_aes128_decrypt(const struct sta_aes128 *ctx, uint8_t out[16],
    const uint8_t in[16]);

/* RFC3394 AES Key Unwrap. `out` receives the plaintext key material;
 * *out_len is its length. Returns 0 on success, -1 on a bad length or the
 * integrity check (the check word). */
int sta_aes_unwrap(const uint8_t *kek, size_t kek_len,
    const uint8_t *in, size_t in_len, uint8_t *out, size_t *out_len);

/* Known-answer self-test for the four primitives above. Returns 0 when all
 * vectors pass; nonzero is a bitmask of the failed vectors (1 PBKDF2,
 * 2 HMAC-SHA1, 4 AES-KW). The target app runs it before join; the host test
 * runs it as its first assertion. */
int sta_crypto_kat(void);

#endif /* STA_CRYPTO_H */
