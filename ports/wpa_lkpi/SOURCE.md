# ports/wpa_lkpi - provenance

This directory is the first-party station bottom of the upstream
wpa_supplicant 2.12 repository (`third-party/wpa_supplicant/`, a submodule whose
history is `hostap_2_12` plus the FreeBSD ports `security/wpa_supplicant` 2.12_2
changes and this repository's lkpi driver-row commit).  Only `host/Makefile`
builds it, as the standard `wpa_supplicant` executable and its `wpa_cli`
companion.  The AP role uses the separate upstream hostapd 2.12 repository in
`ports/hostap/`.

The upstream tree provides the execution model and OS layer: upstream
`main.c` (CLI), `config_file.c` (`wpa_supplicant.conf`), `ctrl_iface*` (the
standard Unix control interface consumed by `wpa_cli`), `eloop.c` and
`os_unix.c`.  The files here provide only the driver glue, the EAPOL
`l2_packet` backend, the event/descriptor glue and the Unix-socket client.
The supplicant runs single-threaded on the upstream eloop; `lkpi_os` is not
used by this process.

`wpa_supplicant` and `wifi-host` are separate processes.  Three AF_UNIX
SOCK_SEQPACKET connections form the private station link:

- control: synchronous driver requests (init, modes, scan, scan results,
  connect, connection state, keys, disconnect, ready);
- event: asynchronous host -> supplicant notifications (scan done,
  association/assoc reject, deauthentication);
- EAPOL: 802.1X data in both directions.

Non-default paths are supplied through the standard `driver_param` string
(`control=PATH event=PATH eapol=PATH`), normally in `wpa_supplicant.conf`.
The protocol and its plain-C payload types are in `include/sta_link_proto.h`;
the client API is `include/sta_link_client.h`.

| File | Origin | Change |
|---|---|---|
| `driver_lkpi.c` | adapted from the earlier AP/STA driver port | Complete upstream 2.12 `wpa_driver_ops` table (`init2`, `set_param`, `scan2`, `get_scan_results2`, `associate`, `set_key`, `set_operstate`); control RPCs on the socket, async scan/association/disconnect events through the standard eloop |
| `l2_packet_lkpi.c` | adapted from the earlier `ports/hostap/l2_packet_lkpi.c` | EAPOL RX messages are read by an eloop callback and delivered on the supplicant thread; TX frames go to the EAPOL socket |
| `sta_link_client.c` | new here | Synchronous driver-seam RPC helper and raw event/EAPOL descriptor reads; implements the `hostap_drv.h`/`sta_drv.h` seam functions over the Unix sockets |
| `include/wpa_sta_config.h` | new here | 2.12 feature set: file config backend, Unix ctrl_iface, internal crypto, WPA2-PSK/open security (no TLS/EAP) |
| `include/sta_link_proto.h` | new here | Version-2 control, event and EAPOL message types shared with `wifi-host` |
| `include/sta_link_client.h` | new here | Supplicant-side socket/link API and event/EAPOL descriptor access |

The vendor repository records the upstream `hostap_2_12` tree plus the FreeBSD
port changes and local adaptation commits; the parent checks the submodule pin
and the adaptation.  All files here are BSD-3-Clause and are listed as
first-party port code in `LICENSES.md`.
