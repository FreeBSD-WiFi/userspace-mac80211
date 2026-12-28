# Userspace mac80211 host port

This directory builds the real `cfg80211` + `mac80211` + `rtw88` stack into a
normal host process.  Linux x86_64 is the reference target; FreeBSD amd64 is
the second target.  The wireless protocol stack itself runs in userspace; the
only hardware access is a libusb backend, and the kernel wireless subsystem is
not involved.

The same imported `linux-wireless/`, `linuxkpi/`, `linuxkpi-gpl/` and driver
source trees are used by both host roles.  The station role uses the upstream
wpa_supplicant 2.12 tree and the AP role uses the upstream hostapd 2.12 tree;
both protocol stacks run in the same process as the wireless stack.

```text
Host network stack (Linux or FreeBSD; DHCP, ARP, IP, ping)
        |
    TAP uwifi0                         host/tap_netdev.c
        |  Ethernet frames
ports/netdev/lkpinetif.c               EAPOL sink + transmit hook
        |
    STA: wpa_supplicant 2.12           AP: hostapd 2.12
         ports/wpa_lkpi/                    ports/hostap/
        |  cfg80211/nl80211, keys, scan, association
        |
cfg80211 + mac80211 + rtw88            GPL-2.0
        |
LinuxKPI + POSIX OSAL (lkpi_os)        BSD-3-Clause
        |
libusb backend (host/usb_libusb.c)     BSD-3-Clause
        |
RTL8822BU / RTL8821CU USB radio
```

The host supports three ways to drive the stack:

- **scan** injects a scan through cfg80211's own nl80211 handler chain;
- **connect** starts the wpa_supplicant 2.12 station task, joins a WPA2-PSK or
  open network, and exposes the in-process station as the host's TAP interface;
- **AP mode** (`wifi-host-ap`) starts the in-process hostapd 2.12 AP MLME on
  the same cfg80211/mac80211 stack and exposes the AP's Ethernet side as a TAP
  interface for a DHCP server or bridge.

## Status

- Both roles build and link: `wifi-host` (station) and `wifi-host-ap` (AP).
- The host AP runtime test (`tests/host/hostap-runtime`) passes against a stub
  cfg80211 seam; it starts, enables and stops open and WPA2 configurations.
- The station uses upstream wpa_supplicant 2.12; the AP uses upstream hostapd
  2.12.  The station port was bench-tested on FreeBSD 15.1 with an RTL8822BU on
  2.4 GHz and 5 GHz after the architecture refactor; raw records are kept
  outside this repository.  The AP port has host runtime coverage only.
  Earlier join/throughput measurements were made with the previous station port
  and remain historical.
- The in-process `wlan0` remains invisible to the kernel.  Linux sees the TAP
  interface, not a wireless netdev, and there is no generic-netlink socket,
  `iw` integration or standard wpa_supplicant/hostapd control interface.

## Build

### Linux

Prerequisites: `gcc`, `make`, `python3`, `pkg-config`, the libusb development
headers (`libusb-1.0-0-dev` on Debian/Ubuntu), and for connect/AP mode
`/dev/net/tun` plus the privileges to configure it.

```sh
tools/fetch-firmware.sh
make -C host -j"$(nproc)"
```

`make -C host` builds both roles.  `make -C host station` and `make -C host ap`
build one role.  The station uses the `host-sta` profile (`CONFIG_WPA_STA=1`,
the 128/64/64 skb pool, USB endpoint depth 2); the AP uses `host-ap`
(`CONFIG_HOSTAP_AP=1`, the same geometry).

Outputs:

```text
build/linux-host/wifi-host
build/linux-host-ap/wifi-host-ap
```

### FreeBSD

Use `gmake` and the same prerequisite set; libusb and `pkg-config` come from
packages or the base system.  No external board or controller layer is needed.

```sh
gmake -C host -j"$(sysctl -n hw.ncpu)"
gmake -C host station
gmake -C host ap
```

Outputs are `build/freebsd-host/wifi-host` and
`build/freebsd-host-ap/wifi-host-ap`.  The TAP driver (`if_tuntap`) must be
available; see [`../docs/FREEBSD-PORT.md`](../docs/FREEBSD-PORT.md).

### Firmware

`tools/fetch-firmware.sh` fetches and verifies `rtw8822b_fw.bin` and
`rtw8821c_fw.bin` into `external/firmware/rtw88/`.  The binaries find this
directory from the executable path; use `--fw-dir DIR` to override.

## Run

The adapter must not be claimed by an in-kernel wireless driver.  If it is,
unload or unbind that driver first.  The USB device and, in connect or AP mode,
the TAP device normally require root or the corresponding capabilities.

### Scan

```sh
sudo ./build/linux-host/wifi-host --init-only
sudo ./build/linux-host/wifi-host --timeout 12
sudo ./build/linux-host/wifi-host --ssid '<ssid>' --freq 2437 --timeout 8
sudo ./build/linux-host/wifi-host --chip rtl8821cu
sudo ./build/linux-host/wifi-host --fw-dir /path/to/firmware --chip rtl8822bu
```

`--init-only` initialises LinuxKPI, runs the module-init walk, registers the
rtw88 USB drivers and checks that the nl80211 family exists, without touching
the hardware.  A scan prints one line per BSS.  `--freq` restricts the raw scan
to one channel; with `--connect` it is a host-only scan hint.

### Station, TAP and DHCP

Put the WPA2 passphrase in a single-line file with restrictive permissions:

```sh
printf '%s\n' '<passphrase>' > /root/sta_psk
chmod 600 /root/sta_psk
```

Join and expose the station on a TAP interface:

```sh
sudo ./build/linux-host/wifi-host --connect --ssid '<ssid>' \
    --psk-file /root/sta_psk --tap uwifi0
```

`--open` joins an open network instead of using a passphrase.  `--bssid` pins
a particular BSS when the SSID is served by several access points and
`--join-timeout` controls the association wait (default 60 seconds).  The
passphrase file is read during startup and never logged; prefer `--psk-file`
over `--psk`.  Accepted passphrases are 8-63 characters.

`--ba-mode auto|always|off` controls the TID-0 TX block-ack policy.  `auto`
(the default) arms it while downlink traffic dominates and tears it down for
uplink or idle; `always` arms it at association; `off` disables it.

`--tx-agg-us US` controls how long the rtw88 TX workqueue waits before
draining.  The default of 500 microseconds lets queued frames collect in the
mac80211 TXQ so mac80211 can build A-MSDUs from them; `0` disables the wait.
This is independent of the BA policy above: it changes TX aggregation at the
mac80211/driver boundary, not the 802.11 block-ack state.

The host build carries one recorded rtw88 host-port delta: its USB TX
aggregation buffer is 40 KiB instead of upstream's 20 KiB.  The larger buffer
lets the RTL8822B's three-descriptor USB aggregation carry more of the
A-MSDUs produced above.  The per-chip descriptor count remains 3, the RTL8822B
HalMAC bulk-transfer limit.  See
[linux-wireless/README.md](../linux-wireless/README.md).

After association the program prints `host: READY tap=uwifi0`.  The TAP has the
same MAC address as the internal station.  The program does not configure IP;
use the host's normal DHCP client, NetworkManager, or `ip addr`.  When the host
uplink already uses the same AP and subnet, an isolated network namespace
avoids route interference:

```sh
sudo ip netns add uwifi
sudo ip netns exec uwifi ip link set lo up
sudo ip netns exec uwifi ./build/linux-host/wifi-host \
    --connect --ssid '<ssid>' --psk-file /root/sta_psk --tap uwifi0
```

In another terminal configure the TAP and ping.  The helper
`host/udhcpc.sh` can be used by BusyBox udhcpc:

```sh
sudo ip netns exec uwifi busybox udhcpc -i uwifi0 -n -q \
    -s ./host/udhcpc.sh
sudo ip netns exec uwifi ping -c 3 <gateway-address>
```

Outside a namespace, omit `ip netns exec`.  `--run-seconds N` exits after N
seconds of link uptime; the TAP disappears when the process exits.

`SIGUSR1` asks a running station for a one-shot diagnostic dump on stderr:
interface/channel, station and power-save state, RX/TX statistics, per-TID TXQ
depth and flags, block-ack state, mac80211 queue stop reasons, rtw88 TX worker
state, the AP's A-MPDU capabilities, the regulatory/TX-power table and the
hardware retry registers.  It is read-only and intended for triage.  The dump
and all other diagnostics go to stderr.

### FreeBSD run

The adapter must not be claimed by a kernel driver (`usbconfig list` and
`kldstat` show what is bound).  The process needs access to the USB device and,
in connect/AP mode, to the TAP control device.  Opening `/dev/tap` and
configuring or renaming the interface normally requires root.  `--tap` creates
a FreeBSD `tap` clone, renames it, installs the radio's MAC address and brings
it up; the interface is transient and disappears when the process exits.

The command line is the same as on Linux.  After `host: READY tap=uwifi0`:

```sh
sudo dhclient uwifi0
ping -c 3 <gateway-address>
```

For a static address use `ifconfig uwifi0 inet <address>/<prefix>` and
`route add default <gateway>`.  A vnet jail is optional.

### Host AP

`wifi-host-ap` takes `--ssid`, exactly one of `--open` or `--psk`/`--psk-file`,
and a channel frequency via `--freq` (default 2432, 2.4 GHz channel 5).  It
changes the in-process `wlan0` to `NL80211_IFTYPE_AP`, starts hostapd 2.12 and
creates the TAP interface (default `uwifi0`).  Run a DHCP server or bridge on
that TAP; the AP binary does not configure IP addresses.

```sh
sudo ./build/linux-host-ap/wifi-host-ap --open --ssid hostap-test --freq 2432
sudo ./build/linux-host-ap/wifi-host-ap --ssid hostap-test \
    --psk-file ~/.hostap-psk --freq 2432
```

`--run-seconds` exits after that many seconds; `SIGUSR1` prints station, WPA2,
key and EAPOL counters.  There is no hostapd control socket or hostapd.conf.
The regression in `tests/host/hostap-runtime` exercises the runtime against a
stub seam; run it with `make tests` or `make check`.

## Options

### `wifi-host` (station)

| Option | Meaning |
|---|---|
| `--connect` | join `--ssid` and expose the station through TAP |
| `--open` | open network (requires `--connect`) |
| `--psk-file FILE` | WPA2 passphrase file, 8-63 characters |
| `--psk PASS` | WPA2 passphrase on the command line (prefer `--psk-file`) |
| `--bssid MAC` | optional BSSID for `--connect` |
| `--join-timeout SEC` | association timeout (default 60) |
| `--tap NAME` | TAP interface name (default `uwifi0`) |
| `--run-seconds SEC` | exit after SEC seconds of link uptime (0 = until Ctrl-C) |
| `--ba-mode MODE` | TID-0 TX block-ack policy: `auto` (default), `always`, `off` |
| `--tx-agg-us US` | rtw88 TX workqueue coalescing time in microseconds; default 500 (A-MSDU building), `0` disables |
| `--chip NAME` | `rtl8822bu`, `rtl8821cu`; default probes both |
| `--fw-dir DIR` | firmware directory (default found from the tree) |
| `--ssid SSID` | scan SSID, or the target for `--connect` |
| `--freq MHZ` | scan one channel, or restrict the connect scan |
| `--timeout SEC` | wait for scan results (default 12) |
| `--init-only` | initialise the userspace stack and exit |
| `--help` | usage text |

### `wifi-host-ap` (AP)

| Option | Meaning |
|---|---|
| `--ssid SSID` | AP SSID (required, 1-32 bytes) |
| `--open` | open network (otherwise WPA2-PSK/CCMP) |
| `--psk PASS` | WPA2 passphrase on the command line |
| `--psk-file FILE` | WPA2 passphrase file, 8-63 characters |
| `--freq MHZ` | AP channel frequency (default 2432) |
| `--tap NAME` | TAP interface name (default `uwifi0`) |
| `--run-seconds SEC` | exit after SEC seconds of AP/TAP uptime (0 = until Ctrl-C) |
| `--chip NAME` | `rtl8822bu`, `rtl8821cu`; default probes both |
| `--fw-dir DIR` | firmware directory (default found from the tree) |
| `--init-only` | initialise the userspace stack and exit |
| `--help` | usage text |

## Limits

- The kernel-visible interface is the TAP.  `wlan0` exists only inside the
  process, so there is no kernel wireless netdev, no nl80211 socket for external
  tools and no standard supplicant control interface.
- The station/AP CLIs configure one network or AP programmatically.  There is
  no configuration-file backend and no hostapd/wpa_supplicant control socket.
- Connect/AP mode needs TUN/TAP and the corresponding permissions.  Resetting
  or deleting the TAP while the process runs is not supported.
- The station port accepts a passphrase (8-63 characters), not a raw 64-hex PMK.
- The USB backend claims the Wi-Fi interface of a supported RTL8822BU/RTL8821CU
  adapter.  A kernel driver bound to that interface must be detached first.

## Provenance

The host station tree is upstream wpa_supplicant 2.12 (FreeBSD ports
`security/wpa_supplicant` 2.12_2 source plus its nine port patches) with a local
patch series that adds the `lkpi` driver row; the host AP tree is upstream
hostapd 2.12 (FreeBSD ports `net/hostapd` 2.12_3 plus its five port patches)
with the same kind of driver-row patch.  Both trees keep their dual-licensed
`src/utils/radiotap.c` for upstream fidelity; it is not compiled.

The in-process drivers and runtimes live in `ports/wpa_lkpi/` and
`ports/hostap/`; the POSIX OSAL is in `ports/posix/`; the libusb backend is
`host/usb_libusb.c`.  The full licence inventory is in `../LICENSES.md` and
`../docs/LICENSE-BOUNDARY.md`.
