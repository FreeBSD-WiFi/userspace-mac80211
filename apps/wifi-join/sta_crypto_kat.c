/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    sta_crypto_kat.c
 * @brief   Known-answer tests for the supplicant's crypto face.
 *
 * Three published vectors, one per primitive group:
 *   - PBKDF2-HMAC-SHA1: IEEE 802.11i's passphrase "password", SSID "IEEE",
 *     4096 iterations -> the PMK every WPA2 text uses;
 *   - HMAC-SHA1: RFC 2202 test case 1;
 *   - RFC3394 AES Key Wrap: the 128-bit KEK vector from the RFC.
 *
 * The target app runs sta_crypto_kat() before join and refuses to continue on
 * a nonzero result; the host test runs it against the OpenSSL backend. The
 * unwrap path is exercised by feeding the RFC's ciphertext through the
 * portable sta_kw.c, not by re-implementing unwrap here.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sta_crypto.h"

static int
cat_pbkdf2(void)
{
	static const uint8_t pmk_expected[32] = {
		0xf4, 0x2c, 0x6f, 0xc5, 0x2d, 0xf0, 0xeb, 0xef,
		0x9e, 0xbb, 0x4b, 0x90, 0xb3, 0x8a, 0x5f, 0x90,
		0x2e, 0x83, 0xfe, 0x1b, 0x13, 0x5a, 0x70, 0xe2,
		0x3a, 0xed, 0x76, 0x2e, 0x97, 0x10, 0xa1, 0x2e,
	};
	uint8_t pmk[32];

	if (sta_pbkdf2_sha1((const uint8_t *)"password", 8,
	    (const uint8_t *)"IEEE", 4, 4096, pmk, sizeof(pmk)) != 0)
		return 1;
	return memcmp(pmk, pmk_expected, sizeof(pmk)) != 0 ? 1 : 0;
}

static int
cat_hmac(void)
{
	static const uint8_t expected[20] = {
		0xb6, 0x17, 0x31, 0x86, 0x55, 0x05, 0x72, 0x64,
		0xe2, 0x8b, 0xc0, 0xb6, 0xfb, 0x37, 0x8c, 0x8e,
		0xf1, 0x46, 0xbe, 0x00,
	};
	uint8_t key[20];
	uint8_t mac[20];

	memset(key, 0x0b, sizeof(key));
	sta_hmac_sha1(key, sizeof(key), (const uint8_t *)"Hi There", 8, mac);
	return memcmp(mac, expected, sizeof(mac)) != 0 ? 2 : 0;
}

static int
cat_aes_unwrap(void)
{
	static const uint8_t kek[16] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const uint8_t wrapped[24] = {
		0x1f, 0xa6, 0x8b, 0x0a, 0x81, 0x12, 0xb4, 0x47,
		0xae, 0xf3, 0x4b, 0xd8, 0xfb, 0x5a, 0x7b, 0x82,
		0x9d, 0x3e, 0x86, 0x23, 0x71, 0xd2, 0xcf, 0xe5,
	};
	static const uint8_t key_expected[16] = {
		0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
		0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
	};
	uint8_t out[32];
	size_t out_len = sizeof(out);

	if (sta_aes_unwrap(kek, sizeof(kek), wrapped, sizeof(wrapped),
	    out, &out_len) != 0)
		return 4;
	if (out_len != sizeof(key_expected) ||
	    memcmp(out, key_expected, sizeof(key_expected)) != 0)
		return 4;
	return 0;
}

int
sta_crypto_kat(void)
{
	return cat_pbkdf2() | cat_hmac() | cat_aes_unwrap();
}
