/* SPDX-License-Identifier: BSD-3-Clause */
/* Shared fixtures for the standard wpa_supplicant/wpa_cli integration test. */
#ifndef WPA_STANDARD_TEST_H
#define WPA_STANDARD_TEST_H

#define TEST_SSID     "sta-link-test"
#define TEST_SSID_LEN 13u
#define TEST_FREQ     2432u
#define TEST_FREQ_STR "2432"

static const unsigned char test_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const unsigned char test_bssid[6] = { 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee };

#endif /* WPA_STANDARD_TEST_H */
