# SPDX-License-Identifier: BSD-3-Clause
#
# Host AP source set: upstream hostapd 2.12 (third-party/hostapd) plus this
# repository's in-process driver/runtime in ports/hostap/.  The host station
# uses manifests/host-wpa-supplicant-sources.mk.
#
# hostapd's main.o/config_file.o/control-interface units are replaced by the
# host runtime; the list below is the upstream Makefile's minimal open/WPA2-PSK
# AP set with NEED_AP_MLME, internal crypto, no control interface, no
# RADIUS/VLAN/accounting and no random pool.
HOSTAPD_AP_SRCS := \
	ports/hostap/hostapd_runtime.c \
	ports/hostap/hostapd_driver.c \
	third-party/hostapd/hostapd/eap_register.c \
	third-party/hostapd/src/ap/hostapd.c \
	third-party/hostapd/src/ap/wpa_auth_glue.c \
	third-party/hostapd/src/ap/drv_callbacks.c \
	third-party/hostapd/src/ap/ap_drv_ops.c \
	third-party/hostapd/src/ap/utils.c \
	third-party/hostapd/src/ap/authsrv.c \
	third-party/hostapd/src/ap/ieee802_1x.c \
	third-party/hostapd/src/ap/ap_config.c \
	third-party/hostapd/src/ap/eap_user_db.c \
	third-party/hostapd/src/ap/ieee802_11_auth.c \
	third-party/hostapd/src/ap/sta_info.c \
	third-party/hostapd/src/ap/wpa_auth.c \
	third-party/hostapd/src/ap/tkip_countermeasures.c \
	third-party/hostapd/src/ap/ap_mlme.c \
	third-party/hostapd/src/ap/wpa_auth_ie.c \
	third-party/hostapd/src/ap/preauth_auth.c \
	third-party/hostapd/src/ap/pmksa_cache_auth.c \
	third-party/hostapd/src/ap/ieee802_11_shared.c \
	third-party/hostapd/src/ap/beacon.c \
	third-party/hostapd/src/ap/bss_load.c \
	third-party/hostapd/src/ap/neighbor_db.c \
	third-party/hostapd/src/ap/rrm.c \
	third-party/hostapd/src/common/ptksa_cache.c \
	third-party/hostapd/src/drivers/drivers.c \
	third-party/hostapd/src/utils/eloop.c \
	third-party/hostapd/src/utils/common.c \
	third-party/hostapd/src/utils/wpa_debug.c \
	third-party/hostapd/src/utils/wpabuf.c \
	third-party/hostapd/src/utils/os_unix.c \
	third-party/hostapd/src/utils/ip_addr.c \
	third-party/hostapd/src/utils/crc32.c \
	third-party/hostapd/src/common/ieee802_11_common.c \
	third-party/hostapd/src/common/wpa_common.c \
	third-party/hostapd/src/common/hw_features_common.c \
	third-party/hostapd/src/eapol_auth/eapol_auth_sm.c \
	third-party/hostapd/src/eapol_auth/eapol_auth_dump.c \
	third-party/hostapd/src/l2_packet/l2_packet_none.c \
	third-party/hostapd/src/eap_server/eap_server.c \
	third-party/hostapd/src/eap_common/eap_common.c \
	third-party/hostapd/src/eap_server/eap_server_methods.c \
	third-party/hostapd/src/eap_server/eap_server_identity.c \
	third-party/hostapd/src/crypto/crypto_internal.c \
	third-party/hostapd/src/crypto/tls_none.c \
	third-party/hostapd/src/crypto/aes-internal.c \
	third-party/hostapd/src/crypto/aes-internal-enc.c \
	third-party/hostapd/src/crypto/aes-wrap.c \
	third-party/hostapd/src/crypto/aes-omac1.c \
	third-party/hostapd/src/crypto/aes-unwrap.c \
	third-party/hostapd/src/crypto/aes-internal-dec.c \
	third-party/hostapd/src/crypto/sha1.c \
	third-party/hostapd/src/crypto/sha1-prf.c \
	third-party/hostapd/src/crypto/sha1-internal.c \
	third-party/hostapd/src/crypto/sha1-pbkdf2.c \
	third-party/hostapd/src/crypto/md5.c \
	third-party/hostapd/src/crypto/md5-internal.c \
	third-party/hostapd/src/crypto/rc4.c \
	third-party/hostapd/src/crypto/sha256.c \
	third-party/hostapd/src/crypto/sha256-prf.c \
	third-party/hostapd/src/crypto/sha256-internal.c \
	third-party/hostapd/src/crypto/sha384-internal.c \
	third-party/hostapd/src/crypto/sha512-internal.c \
	third-party/hostapd/src/ap/wmm.c \
	third-party/hostapd/src/ap/ap_list.c \
	third-party/hostapd/src/ap/comeback_token.c \
	third-party/hostapd/src/pasn/pasn_responder.c \
	third-party/hostapd/src/pasn/pasn_common.c \
	third-party/hostapd/src/ap/ieee802_11.c \
	third-party/hostapd/src/ap/hw_features.c \
	third-party/hostapd/src/ap/dfs.c \
	third-party/hostapd/src/ap/interference.c \
	third-party/hostapd/src/ap/ieee802_11_ht.c \
	third-party/hostapd/src/drivers/driver_common.c
