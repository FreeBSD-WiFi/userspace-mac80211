# ports/hostap - host AP port layer

This directory is the first-party host AP port on top of the upstream hostapd
2.12 tree in `third-party/hostapd/` (FreeBSD ports `net/hostapd` 2.12_3).  The
host AP binary (`wifi-host-ap`) uses the upstream hostapd core, the native host
OS/eloop and this repository's in-process cfg80211/nl80211 seam.  The runtime
replaces hostapd's daemon `main`/config-file path with a programmatic
configuration and a pthread-owned event loop; there is no control interface
or hostapd.conf file.

| File | Role |
|---|---|
| `hostapd_runtime.c` | hostapd 2.12 init/config/enable/stop, hostapd thread, socketpair-woken event queue, EAPOL/management RX delivery, station/key counters |
| `hostapd_driver.c` | hostapd 2.12 `wpa_driver_ops` table over `linuxkpi/include/linux80211/hostap_drv.h` |
| `include/hostapd_host_config.h` | forced build configuration for the hostapd compile world (HOSTAPD, NEED_AP_MLME, internal crypto, no control interface/RADIUS/VLAN/accounting, no random pool) |
| `include/hostap_symbols.h` | renames `aes_encrypt`/`aes_decrypt`/`hmac_sha1` in the hostapd compile world so they do not collide with Linux `lib/crypto/aes.c`; both roles link the same GPL mac80211 stack |
| `../hostap_nl80211.c` | the Linux/KPI-world half of the seam, used by both host roles |
| `../hostap_rx_wrap.c` | the AP management-frame and station-notification receive wraps, used by the host AP binary |

The `../hostap_*.c` seam files stay in the Linux/KPI world
(`linuxkpi_core.h`, `net/cfg80211.h`); `hostapd_runtime.c` and
`hostapd_driver.c` carry hostapd's headers and are compiled in the hostapd
flag world.  The worlds meet only through the plain-C headers in
`linuxkpi/include/linux80211/` (`hostap_ap.h`, `hostap_drv.h`) and
`ports/netdev/lkpinetif_seam.h`.

The imported hostapd source is the upstream `hostap_2_12` tree plus the
FreeBSD port and local adaptation commits in the vendor repository;
`tools/check-hostapd.sh` verifies the submodule pin, the complete history and
the driver-row and hardware-feature adaptation.
