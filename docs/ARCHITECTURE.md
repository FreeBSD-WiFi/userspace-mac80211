# Architecture

This repository builds a userspace wireless stack: the real Linux
`cfg80211` + `mac80211` + `rtw88` sources run in a normal host process on Linux
x86_64 or FreeBSD amd64.  A first-party POSIX OS abstraction
(`ports/posix/`) replaces the kernel's thread, lock and timer environment, and a
libusb backend replaces the kernel's USB host stack.  The kernel sees only a TAP
interface; the in-process wireless netdev is not a kernel `net_device`.

## Layers

```text
+------------------------------------------------------------------+
| host roles                 host/                                 |
|   wifi-host (station)     upstream wpa_supplicant 2.12           |
|   wifi-host-ap (AP)       upstream hostapd 2.12                  |
|   scan / TAP / diagnostics                                         |
+------------------------------------------------------------------+
| GPL wireless stack        cfg80211 + mac80211 + rtw88             |
|   tracked in-tree under linux-wireless/                           |
+------------------------------------------------------------------+
| LinuxKPI compatibility    BSD layer + USB URB engine              |
|   tracked in-tree under linuxkpi/ (BSD-3/Apache/MIT per file)     |
|   OS surface: lkpi_os POSIX OSAL (ports/posix/)                   |
|   the USB engine calls lkpi_usb_be_ops down into the backend      |
+------------------------------------------------------------------+
| backend                   host/usb_libusb.c                        |
|   implements the stable seam over libusb-1.0                      |
+------------------------------------------------------------------+
| host USB stack / radio    RTL8822BU or RTL8821CU USB device        |
+------------------------------------------------------------------+
```

The wireless stack is genuine Linux code; it is not reimplemented here.  The
LinuxKPI layer is the compatibility surface that lets that code exist outside
Linux.  The backend is the only part that talks to the host's USB stack.

## The OSAL

`ports/posix/lkpi_os.c` implements the OS surface the LinuxKPI layer and the
host binaries use: threads, mutexes, semaphores, timers, message queues, event
groups, critical sections and the heap over pthreads, POSIX semaphores and
POSIX timers.  Ticks are milliseconds.  Logical thread priorities are kept for
diagnostics but not forced onto the host scheduler.

The host binaries also start a 1 kHz tick thread (`host/host_platform.c`) that
advances the LinuxKPI jiffies clock and owns the log sink.  The station port's
upstream OS bottom is upstream wpa_supplicant's POSIX `os_unix.c`; its event
loop and driver runtime use the same `lkpi_os` synchronization.  The AP port
uses hostapd's native host OS and eloop.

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

## Control and data paths

**Station.**  `host/main.c` initialises LinuxKPI, probes the selected rtw88 USB
device through the libusb class hook, then either injects a scan through
cfg80211's own nl80211 handler chain or starts the in-process wpa_supplicant
station (`ports/wpa_lkpi/`).  The supplicant's driver glue (`driver_lkpi.c`)
uses the same in-process cfg80211/nl80211 seam; EAPOL is exchanged through the
netdev bridge's EAPOL sink.  After association, Ethernet frames between the TAP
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
`lkpinetif_tx_frame()` for frames the host stack transmits.  The TAP device has
the radio's MAC address.  DHCP, ARP and IP live in the host network stack; the
program does not configure the interface.

## Threads and memory

| Thread / context | Role |
|---|---|
| host tick thread | advances LinuxKPI jiffies at 1 kHz; logs through the registered sink |
| USB completion / drain thread | takes completed URBs and runs the driver callbacks |
| LinuxKPI workers | workqueue, BH and kernel-thread execution created from `lkpi_os` threads |
| station task | wpa_supplicant's event-driven station and port event loop |
| AP thread | hostapd's event loop and AP MLME |
| TAP reader | moves frames from the TAP to the wireless transmit path |
| main thread | CLI, setup and the diagnostic loop |

The receive and transmit paths use fixed skb pools in
`linuxkpi/skbuff/skbuff_pool.c`, sized by the selected profile.  Pool
allocation refuses rather than growing without bound; the TAP reader applies
backpressure and retries when the pool reports `-ENOMEM`.

## Configuration boundary

`Kconfig` describes this repository's host options: the role (station or AP),
the USB endpoint depth and the skb pool geometry.  The fixed feature set of the
imported Linux stack is in `manifests/config-mac80211.h`; the two Kconfig
namespaces are disjoint.  A profile's generated
`build/<host-build>/config/<profile>/generated/config.h` is force-included into
the build; profile values are not passed as command-line macros.

## Where the pieces live

| Concern | Path |
|---|---|
| host entry points, TAP bridge, platform tick/log | `host/` |
| libusb backend | `host/usb_libusb.c` |
| POSIX OSAL | `ports/posix/` |
| mac80211 netdev to TAP bridge | `ports/netdev/` |
| station supplicant port | `ports/wpa_lkpi/`, `third-party/wpa_supplicant/` |
| AP port | `ports/hostap/`, `third-party/hostapd/` |
| Linux USB URB engine and LinuxKPI | `linuxkpi/` |
| GPL used-surface headers | `linuxkpi-gpl/` |
| cfg80211, mac80211, rtw88 | `linux-wireless/` |
| fixed stack config, source sets, firmware hashes | `manifests/` |
| profile generator, gates, firmware fetch | `tools/` |
| host regression | `tests/host/` |
