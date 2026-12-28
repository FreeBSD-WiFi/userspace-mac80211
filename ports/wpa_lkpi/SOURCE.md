# ports/wpa_lkpi - provenance

This directory is the first-party host station bottom of the upstream
wpa_supplicant 2.12 tree (`third-party/wpa_supplicant/`, the FreeBSD ports
`security/wpa_supplicant` 2.12_2 source with its nine port patches and this
repository's one local driver-row patch).  Only `host/Makefile` links it.  The
AP role uses the separate upstream hostapd 2.12 port in `ports/hostap/`.

The upstream tree provides the POSIX OS layer (`src/utils/os_unix.c`, included
in the station source manifest).  The files here provide the in-process driver
glue, the event runtime and the event loop; synchronization uses the
first-party `lkpi_os` POSIX OSAL in `ports/posix/`.

| File | Origin | Change |
|---|---|---|
| `wpa_runtime.c` | new here | Owns the supplicant task, the event queue and its event group over `lkpi_os`; starts the upstream 2.12 core and its single interface |
| `driver_lkpi.c` | adapted from the earlier AP/STA driver port | Upstream 2.12 `wpa_driver_ops` signatures (`init2` P2P mode, `get_hw_feature_data` alpha2); cfg80211/nl80211 seam unchanged |
| `sta_wpa.c` | new here, same `linux80211/sta_wpa.h` API | Builds and selects the one WPA2-PSK/open network in the supplicant task |
| `l2_packet_lkpi.c` | adapted from the earlier `ports/hostap/l2_packet_lkpi.c` | EAPOL RX goes through `lkpi_wpa_post_eapol()`; TX uses the netdev bridge's transmit primitive |
| `eloop_lkpi.c` | adapted from the earlier station event loop | Host event loop; uses the port's event names and `lkpi_os` waits |
| `block_alloc.c`, `block_alloc.h` | imported earlier from NXP's `block_alloc.{c,h}` (BSD-3-Clause, copyright notices retained) | Uses `lkpi_os` mutexes and the host C library |
| `include/wpa_lkpi_runtime.h` | new here | Task/event API shared by the driver, l2_packet and runtime |
| `include/wpa_sta_config.h` | new here | 2.12 feature set (WPA2-PSK/open, internal crypto, no ctrl_iface/config file/TLS/EAP) |

The upstream 2.12 tree remains byte-identical to the FreeBSD port source plus
the local patch series in `third-party/wpa_supplicant/patches/` (the driver
row).  All files here are BSD-3-Clause and are listed as first-party port code
in `LICENSES.md`.
