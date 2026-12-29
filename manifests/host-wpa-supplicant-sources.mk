# SPDX-License-Identifier: BSD-3-Clause
#
# Host station-supplicant source set: upstream wpa_supplicant 2.12 (the
# FreeBSD ports security/wpa_supplicant 2.12 source) plus this repository's
# station port layer.  Paths are relative to the repository root.
#
# This set builds the standard wpa_supplicant process and its control/config
# surface (wpa_cli is built from WPA_CLI_SRCS).  The supplicant reaches
# wifi-host's cfg80211 stack and EAPOL data path over Unix sockets.  The AP
# role uses manifests/host-hostapd-sources.mk.  The OS bottom is upstream's
# POSIX os_unix.c and eloop.c.

WPA_STA_SRCS := \
	ports/wpa_lkpi/sta_link_client.c \
	ports/wpa_lkpi/driver_lkpi.c \
	ports/wpa_lkpi/l2_packet_lkpi.c \
	third-party/wpa_supplicant/src/utils/os_unix.c \
	third-party/wpa_supplicant/src/utils/eloop.c \
	third-party/wpa_supplicant/wpa_supplicant/config.c \
	third-party/wpa_supplicant/wpa_supplicant/config_file.c \
	third-party/wpa_supplicant/wpa_supplicant/ctrl_iface.c \
	third-party/wpa_supplicant/wpa_supplicant/ctrl_iface_unix.c \
	third-party/wpa_supplicant/wpa_supplicant/main.c \
	third-party/wpa_supplicant/wpa_supplicant/notify.c \
	third-party/wpa_supplicant/wpa_supplicant/bss.c \
	third-party/wpa_supplicant/wpa_supplicant/eap_register.c \
	third-party/wpa_supplicant/wpa_supplicant/wpa_supplicant.c \
	third-party/wpa_supplicant/wpa_supplicant/events.c \
	third-party/wpa_supplicant/wpa_supplicant/bssid_ignore.c \
	third-party/wpa_supplicant/wpa_supplicant/wpas_glue.c \
	third-party/wpa_supplicant/wpa_supplicant/scan.c \
	third-party/wpa_supplicant/wpa_supplicant/rrm.c \
	third-party/wpa_supplicant/wpa_supplicant/op_classes.c \
	third-party/wpa_supplicant/wpa_supplicant/wmm_ac.c \
	third-party/wpa_supplicant/wpa_supplicant/robust_av.c \
	third-party/wpa_supplicant/wpa_supplicant/twt.c \
	third-party/wpa_supplicant/src/utils/common.c \
	third-party/wpa_supplicant/src/utils/config.c \
	third-party/wpa_supplicant/src/utils/wpa_debug.c \
	third-party/wpa_supplicant/src/utils/base64.c \
	third-party/wpa_supplicant/src/utils/wpabuf.c \
	third-party/wpa_supplicant/src/utils/bitfield.c \
	third-party/wpa_supplicant/src/utils/ip_addr.c \
	third-party/wpa_supplicant/src/utils/crc32.c \
	third-party/wpa_supplicant/src/common/ctrl_iface_common.c \
	third-party/wpa_supplicant/src/common/wpa_common.c \
	third-party/wpa_supplicant/src/common/ieee802_11_common.c \
	third-party/wpa_supplicant/src/common/hw_features_common.c \
	third-party/wpa_supplicant/src/common/ptksa_cache.c \
	third-party/wpa_supplicant/src/drivers/driver_common.c \
	third-party/wpa_supplicant/src/drivers/drivers.c \
	third-party/wpa_supplicant/src/rsn_supp/wpa.c \
	third-party/wpa_supplicant/src/rsn_supp/wpa_ie.c \
	third-party/wpa_supplicant/src/rsn_supp/preauth.c \
	third-party/wpa_supplicant/src/rsn_supp/pmksa_cache.c \
	third-party/wpa_supplicant/src/crypto/crypto_internal.c \
	third-party/wpa_supplicant/src/crypto/aes-internal.c \
	third-party/wpa_supplicant/src/crypto/aes-internal-enc.c \
	third-party/wpa_supplicant/src/crypto/aes-internal-dec.c \
	third-party/wpa_supplicant/src/crypto/aes-ccm.c \
	third-party/wpa_supplicant/src/crypto/aes-ctr.c \
	third-party/wpa_supplicant/src/crypto/aes-omac1.c \
	third-party/wpa_supplicant/src/crypto/aes-wrap.c \
	third-party/wpa_supplicant/src/crypto/aes-unwrap.c \
	third-party/wpa_supplicant/src/crypto/sha1.c \
	third-party/wpa_supplicant/src/crypto/sha1-internal.c \
	third-party/wpa_supplicant/src/crypto/sha1-prf.c \
	third-party/wpa_supplicant/src/crypto/sha1-pbkdf2.c \
	third-party/wpa_supplicant/src/crypto/sha256.c \
	third-party/wpa_supplicant/src/crypto/sha256-internal.c \
	third-party/wpa_supplicant/src/crypto/sha256-prf.c \
	third-party/wpa_supplicant/src/crypto/md5.c \
	third-party/wpa_supplicant/src/crypto/md5-internal.c \
	third-party/wpa_supplicant/src/crypto/rc4.c \
	third-party/wpa_supplicant/src/crypto/tls_none.c

# wpa_cli-specific objects.  The utils/common, utils/wpa_debug, utils/eloop
# and utils/os_unix objects are shared with the supplicant link through
# WPA_STA_SRCS.
WPA_CLI_SRCS := \
	third-party/wpa_supplicant/wpa_supplicant/wpa_cli.c \
	third-party/wpa_supplicant/src/common/wpa_ctrl.c \
	third-party/wpa_supplicant/src/common/cli.c \
	third-party/wpa_supplicant/src/utils/edit_simple.c
