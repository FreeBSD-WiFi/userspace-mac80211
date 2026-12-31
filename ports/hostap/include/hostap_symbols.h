/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_symbols.h
 * @brief   Prefix the three hostap crypto symbols that collide with the
 *          kernel's lib/crypto units this image also links.
 *
 * The upstream hostapd 2.12 AP tree and the upstream wpa_supplicant 2.12
 * station tree both carry hostap's internal crypto (BSD-3).  At the same time
 * the GPL wireless stack linked into each host binary uses
 * linux-wireless/lib/crypto/aes.c: mac80211's AES-CMAC needs aes_cmac_* from
 * it.  Three names
 * are defined by both worlds with *different signatures*:
 *
 *   aes_encrypt   hostap: int (void *ctx, const u8 *plain, u8 *crypt)
 *                 Linux : void (aes_encrypt_arg key, u8 out, const u8 *in)
 *   aes_decrypt   hostap: int (void *ctx, const u8 *crypt, u8 *plain)
 *                 Linux : void (const struct aes_key *key, u8 out, const u8 *in)
 *   hmac_sha1     hostap: int (const u8 *key, size_t key_len, ...)
 *                 Linux : void (const struct hmac_sha1_key *key, ...)
 *
 * Renaming the hostap side keeps both source trees byte-identical and gives
 * the linker one definition per name.  The forced include is part of the host
 * AP hostapd compile world and the host station wpa world (HOSTAP_CFLAGS /
 * WPA_FORCE), so the GPL world keeps the kernel spellings.
 */
#ifndef HOSTAP_SYMBOLS_H
#define HOSTAP_SYMBOLS_H

#define aes_encrypt hostap_aes_encrypt
#define aes_decrypt hostap_aes_decrypt
#define hmac_sha1   hostap_hmac_sha1

#endif /* HOSTAP_SYMBOLS_H */
