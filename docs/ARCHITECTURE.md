# Architecture

This repository builds a userspace wireless stack: the real Linux
`cfg80211` + `mac80211` core and the separately built `rtw88` driver shared
object run in a normal host process on Linux x86_64 or FreeBSD amd64.  A
first-party POSIX OS abstraction
(`ports/posix/`) replaces the kernel's thread, lock and timer environment, and a
libusb backend replaces the kernel's USB host stack.  The kernel sees only a TAP
interface; the in-process wireless netdev is not a kernel `net_device`.

## Processes and layers

The station role is three processes (`wifi-host`, standard `wpa_supplicant`,
and `wpa_cli`); the AP role is one.

```text
+-------------------------- wifi-host process --------------------------+
| station role                                                           |
|   scan mode, private station link server, TAP bridge, diagnostics      |
|   cfg80211 + mac80211 (GPL-2.0) <-- dlopen --> drivers/rtw88.so         |
|   LinuxKPI + USB URB engine                                            |
|   libusb backend -> RTL8822BU / RTL8821CU                              |
+-----------------------------------------------------------------------+
        | private AF_UNIX station link
        |   control socket: driver requests/responses
        |   event socket:   scan done / assoc / disconnect
        |   EAPOL socket:   802.1X frames
        v
+--------------------- wpa_supplicant process ---------------------------+
| station role                                                           |
|   upstream wpa_supplicant 2.12: main(), config_file, ctrl_iface_unix,  |
|   upstream eloop/os_unix, driver_lkpi + l2_packet_lkpi,                |
|   sta_link_client                                                       |
+-----------------------------------------------------------------------+
        ^
        | public standard Unix ctrl_iface
        |
+--------------------------- wpa_cli process ----------------------------+
| upstream wpa_cli 2.12 talking to the standard ctrl_iface               |
+-------------------------------------------------------------------------+

+------------------------ wifi-host-ap process --------------------------+
| AP role                                                                |
|   upstream hostapd 2.12 AP MLME + cfg80211/mac80211 + TAP               |
|   driver shared object: drivers/rtw88.so                               |
+-------------------------------------------------------------------------+

Host network stack (Linux or FreeBSD; DHCP, ARP, IP, ping)
        |
    TAP uwifi0
        |
  ports/netdev/lkpinetif.c  (EAPOL split + transmit hook)
```

`wifi-host` owns the radio, the wireless stack and the TAP interface.  It
serves the private three-socket station link.  `wpa_supplicant` is the standard
upstream program: it owns the wpa_supplicant station state machine, reads the
standard `wpa_supplicant.conf`, and exposes the standard Unix `ctrl_iface`
consumed by `wpa_cli`.  The host creates the TAP when the supplicant reports
the link ready; when the supplicant connection closes, the host tears the TAP
down, disconnects the station and waits for the next client.  A host link loss
does not remove the TAP while the supplicant stays connected; the supplicant
reconnects using its normal state machine.

The AP role links the upstream hostapd 2.12 runtime into `wifi-host-ap` and
starts the AP MLME over the same in-process cfg80211/mac80211 stack.  Its
Ethernet side is the same TAP bridge.

## The OSAL

`ports/posix/lkpi_os.c` implements the OS surface the LinuxKPI layer and the
host binaries use: threads, mutexes, semaphores, timers, message queues, event
groups, critical sections and the heap over pthreads, POSIX semaphores and a
first-party timer list driven by one service thread.  A timer expiry does not
create a thread: the service thread owns the sorted deadline list and invokes
the callback, which is the liveness property the LinuxKPI's self-rearming
mac80211 and LED timers assume.  Ticks are milliseconds.  Logical thread
priorities are kept for diagnostics but not forced onto the host scheduler.

`wifi-host` and `wifi-host-ap` start a 1 kHz tick thread
(`host/host_platform.c`) that advances the LinuxKPI jiffies clock and owns the
log sink.  The station supplicant and `wpa_cli` use upstream wpa_supplicant's
POSIX `os_unix.c` and `eloop.c`, not `lkpi_os`.  `wpa_supplicant` does not
start the LinuxKPI tick thread or link the wireless stack.  The AP port uses
hostapd's native host OS and eloop.

## The libusb seam (`lkpi_usb_be_ops`)

The seam lives in `linuxkpi/include/linux80211/lkpi_usb_backend.h`; the host
backend that implements it is `host/usb_libusb.c`.  It is the one interface a
new USB backend has to provide, and a change to it is an interface change.

| Operation | Called from | Contract |
|---|---|---|
| `submit_urb` | driver probe, RX re-arm, TX | queues one URB; returns 0 or a negative errno; completion is delivered later through the done path, never from inside the call |
| `kill_urb` | driver teardown, reset | cancels an in-flight URB and waits (bounded) for its completion path to finish; must not deadlock with the drain thread |
| `control_transfer` | enumeration, class requests | synchronous control transfer; returns the byte count or a negative errno |
| completion delivery | engine drain thread | the backend hands finished URBs back to the engine, which runs the driver callback; no driver code runs on the interrupt |
| `poll` (optional) | engine completion fallback | runs the backend's completion path once from the engine's drain thread when an outstanding transfer has not completed within the poll period |

The host backend produces the Linux `usb_device`, `usb_interface` and endpoint
objects from libusb descriptors, claims the Wi-Fi interface of the selected
adapter and registers it with the engine.  The USB URB engine is
`linuxkpi/bus/usb.c`.

## The standard station interface

`wpa_supplicant` is built from upstream 2.12 `main.c`, `config_file.c`,
`ctrl_iface.c`/`ctrl_iface_unix.c`, `eloop.c` and `os_unix.c`, with the port's
`lkpi` driver and l2 backend.  The public surface is therefore the standard
one:

- `wpa_supplicant -i IFNAME -c wpa_supplicant.conf -D lkpi`;
- standard config-file network blocks and `ctrl_interface=DIR`;
- standard Unix `ctrl_iface` commands used by `wpa_cli`;
- standard driver name `lkpi` (the only compiled driver, so `-D` may be
  omitted).

The `-i` name is a logical label.  The host binds it to its single wireless
netdev (`wlan0`), while the kernel-visible station interface remains the TAP.
The same label is used for `wpa_cli`.

The compiled security/crypto set is the port's WPA2-PSK/open set with internal
crypto; EAP/TLS, WPA3/SAE, WPS, P2P and D-Bus are not enabled.  The driver
exposes the core station ops (`init2`, `set_param`, `get_capa`,
`get_hw_feature_data`, `scan2`, `get_scan_results2`, `associate`,
`deauthenticate`, `get_bssid`, `get_ssid`, `get_mac_addr`, `set_key`,
`set_operstate`, `set_supp_port`, `poll`) and drives them through the private
station link.

## The station link (Unix sockets)

The link is private to `wifi-host` and `wpa_supplicant`.  Both endpoints are
`AF_UNIX` `SOCK_SEQPACKET`; the default paths are
`/var/run/wifi-host-control.sock`, `/var/run/wifi-host-event.sock` and
`/var/run/wifi-host-eapol.sock`.  The server creates the files with mode 0600
and unlinks stale sockets; a live listener on any path is an error.

`wifi-host` selects paths with `--control-socket`, `--event-socket` and
`--eapol-socket`.  `wpa_supplicant` receives matching paths through the
standard driver parameter string:

```text
driver_param=control=/path event=/path eapol=/path
```

with `WIFI_HOST_CONTROL_SOCKET`, `WIFI_HOST_EVENT_SOCKET` and
`WIFI_HOST_EAPOL_SOCKET` environment variables as fallback values.  The
defaults are the three `/var/run/wifi-host-*.sock` paths.

**Control plane.**  One request is outstanding at a time.  Every message is a
fixed header (`magic`, protocol version, type, status, payload length) followed
by a payload.  The payload types are the plain-C structures in
`linuxkpi/include/linux80211/hostap_drv.h` and `sta_drv.h`, with `size_t` and
pointer fields replaced by fixed buffers and lengths on the wire.  The
operations are INIT (interface bind and MAC), hardware modes, scan, full BSS
scan-result enumeration, connect, connection state, key install/delete,
disconnect and READY.  The server dispatches them through
`ports/hostap_nl80211.c`; the client implements the seam names in
`ports/wpa_lkpi/sta_link_client.c`.

**Event plane.**  The host wraps the cfg80211 callbacks it cannot receive over
a netlink socket in `host/sta_link_events.c` using link-time `--wrap`:

- `cfg80211_scan_done` -> `STA_LINK_EVT_SCAN_DONE` -> `EVENT_SCAN_RESULTS`;
- `cfg80211_rx_assoc_resp` -> `STA_LINK_EVT_ASSOC` or
  `STA_LINK_EVT_ASSOC_REJECT`;
- `cfg80211_auth_timeout` / `cfg80211_assoc_failure` ->
  `STA_LINK_EVT_ASSOC_REJECT` with the timeout flag;
- `__cfg80211_disconnected` -> `STA_LINK_EVT_DISCONNECT` ->
  `EVENT_DEAUTH` with the reason and locally-generated flag.

The host event queue is non-blocking from the cfg80211 callback context; the
server event thread writes fixed event messages to the event socket.  The
supplicant reads the descriptor from the standard upstream eloop and calls
`wpa_supplicant_event`.  Scan and association driver operations therefore
return without waiting for completion, and link loss arrives without a
supplicant poll.

**Data plane.**  The EAPOL socket carries receive direction PDUs (source
address plus 802.1X payload) from `lkpinetif`'s EAPOL classification to the
supplicant, and transmit direction complete EAPOL Ethernet frames from the
supplicant to `lkpinetif_tx_frame()`.  The supplicant reads RX messages in an
eloop callback and transmits from `l2_packet_send()`.  There is no per-frame
acknowledgement; 802.1X retransmission provides reliability.  Non-EAPOL data
never uses this socket; it goes host network stack <-> TAP <-> `lkpinetif.c`
<-> mac80211.

**Lifecycle.**  `wifi-host --serve` accepts one control/event/EAPOL client
triple.  `wpa_supplicant` connects all three during driver initialisation and
registers the event and EAPOL descriptors with eloop.  A supplicant disconnect
causes the host to close the TAP and reset its side for the next client.  The
host does not restart the radio for a new supplicant.  A host exit closes the
event socket; the supplicant's event callback terminates eloop and the process
exits.  READY is sent from `set_operstate(1)` at `WPA_COMPLETED` and is what
allows the host to create and raise the TAP.

The protocol is versioned and is not a public management interface.  It has no
compatibility promise across builds; a mismatched magic/version or a malformed
message closes that client connection.

## Control and data paths

**Station.**  `host/main.c` initialises LinuxKPI, loads the driver shared
objects and registers their USB drivers, then probes the selected rtw88 USB
device through the libusb class hook.  It either injects a scan through
cfg80211's own nl80211 handler chain or enters `--serve` mode.  In serve mode
it opens the three listeners and the stack seam, waits for a `wpa_supplicant`
client, and follows the driver's READY to create and start the TAP.  The
supplicant's driver glue (`ports/wpa_lkpi/driver_lkpi.c`) issues the control
requests; EAPOL is exchanged through the data socket; host cfg80211 callbacks
arrive on the event socket.  After association, Ethernet frames between the TAP
and the in-process `wlan0` go through `host/tap_netdev.c` and
`ports/netdev/lkpinetif.c`.

**AP.**  `host/ap_main.c` starts the hostapd 2.12 runtime (`ports/hostap/`),
which owns the AP MLME, keys and station table.  Management frames from
mac80211 are delivered through the link-time wrappers in
`ports/hostap_rx_wrap.c`; the AP's Ethernet side is the same TAP bridge.
Station notifications from mac80211 are forwarded to hostapd through
`cfg80211_new_sta`/`cfg80211_del_sta_sinfo` wrappers.

**TAP.**  `host/tap_netdev.c` opens the TAP device (Linux `/dev/net/tun`,
FreeBSD transient `/dev/tap`), runs the reader thread, implements
`lkpinetif_deliver()` for the receive direction and calls
`lkpinetif_tx_frame()` for frames that the host stack transmits.  The TAP device
has the radio's MAC address.  DHCP, ARP and IP live in the host network stack;
the program does not configure the interface.

## Threads and memory

| Thread / context | Process | Role |
|---|---|---|
| host tick thread | wifi-host / wifi-host-ap | advances LinuxKPI jiffies at 1 kHz; logs through the registered sink |
| USB completion / drain thread | wifi-host / wifi-host-ap | takes completed URBs and runs the driver callbacks |
| LinuxKPI workers | wifi-host / wifi-host-ap | workqueue, BH and kernel-thread execution created from `lkpi_os` threads |
| station control thread | wifi-host | serves driver requests on the control socket |
| EAPOL reader / writer | wifi-host | receives EAPOL transmits and writes EAPOL receives to the data socket |
| event writer | wifi-host | writes asynchronous cfg80211 events to the event socket |
| station supplicant thread | wpa_supplicant | upstream wpa_supplicant's event-driven station on upstream eloop |
| AP thread | wifi-host-ap | hostapd's event loop and AP MLME |
| TAP reader | wifi-host / wifi-host-ap | moves frames from the TAP to the wireless transmit path |
| main thread | every process | CLI, setup, socket/TAP lifetime and the diagnostic loop |

The supplicant no longer has a private EAPOL reader thread or a private event
loop; the upstream eloop dispatches both event sockets.  The receive and
transmit paths use fixed skb pools in `linuxkpi/skbuff/skbuff_pool.c`, sized by
the selected profile.  Pool allocation refuses rather than growing without
bound; the TAP reader applies backpressure and retries when the pool reports
`-ENOMEM`.

## Configuration boundary

`Kconfig` describes this repository's host options: the role (station or AP),
the USB endpoint depth and the skb pool geometry.  The fixed feature set of the
imported Linux stack is in `manifests/config-mac80211.h`; the two Kconfig
namespaces are disjoint.  A profile's generated
`build/<host-build>/config/<profile>/generated/config.h` is force-included into
the build; profile values are not passed as command-line macros.  The station
role's private socket paths are runtime options, not profile configuration.
The public station configuration syntax is the standard `wpa_supplicant.conf`
file.

## Where the pieces live

| Concern | Path |
|---|---|
| host entry points, TAP bridge, platform tick/log | `host/` |
| station link server and cfg80211 event wrappers | `host/sta_link_server.c`, `host/sta_link_events.c` |
| libusb backend | `host/usb_libusb.c` |
| POSIX OSAL | `ports/posix/` |
| mac80211 netdev to TAP bridge | `ports/netdev/` |
| station supplicant port and socket client | `ports/wpa_lkpi/`, `third-party/wpa_supplicant/` |
| standard ctrl_iface/config backend | upstream `third-party/wpa_supplicant/wpa_supplicant/` |
| station link protocol | `ports/wpa_lkpi/include/sta_link_proto.h` |
| AP port | `ports/hostap/`, `third-party/hostapd/` |
| Linux USB URB engine and LinuxKPI | `linuxkpi/` |
| GPL used-surface headers | `linuxkpi-gpl/` |
| cfg80211, mac80211 | `linux-wireless/` |
| rtw88 driver (nested submodule) | `linux-wireless/drivers/` |
| driver module loader and host-plugin ABI | `host/driver_loader.c`, `host/wifi_driver_plugin.h` |
| fixed stack config, source sets, firmware hashes | `manifests/` |
| profile generator, gates, firmware fetch | `tools/` |
| station link, standard supplicant and AP regressions | `tests/host/sta-link/`, `tests/host/wpa-standard/`, `tests/host/hostap-runtime/` |
