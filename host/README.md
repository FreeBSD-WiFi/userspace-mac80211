# Userspace mac80211 host port

This directory builds the real `cfg80211` + `mac80211` core into a normal host
process and loads the separately built rtw88 driver as a shared object.  Linux
x86_64 is the reference target; FreeBSD amd64 is the second target.  The
wireless protocol stack itself runs in userspace; the only hardware access is
a libusb backend, and the kernel wireless subsystem is not involved.

The station role is three processes.  `wifi-host` owns the wireless stack, the
libusb radio backend and the TAP interface, and serves the private station
link.  `wpa_supplicant` is the standard upstream wpa_supplicant 2.12 program
with its standard `wpa_supplicant.conf` and Unix `ctrl_iface`; `wpa_cli` is the
standard upstream client for that control interface.  The AP role keeps the
upstream hostapd 2.12 runtime in the `wifi-host-ap` process.

The same imported `linux-wireless/`, `linuxkpi/`, `linuxkpi-gpl/` and driver
source trees are used by both host roles.

```text
wifi-host process                 wpa_supplicant process              wpa_cli
  TAP uwifi0 <-> lkpinetif          upstream main() + config_file       standard CTRL
        |                             + ctrl_iface (Unix socket)          commands
        |  EAPOL split                 standard eloop
        |                             ports/wpa_lkpi/ driver + l2        /var/run/wpa_supplicant/
        |                               (driver_lkpi, l2_packet_lkpi)      uwifi0
        |
        |  private station link:
        |    control socket  <--- driver request/response ---
        |    event socket    ---> scan/assoc/disconnect --->
        |    EAPOL socket    <--> 802.1X frames
        |
  cfg80211 + mac80211  <-- dlopen -->  drivers/rtw88.so
        |
  LinuxKPI + POSIX OSAL (lkpi_os)
        |
  libusb backend (host/usb_libusb.c)
        |
  RTL8822BU / RTL8821CU USB radio
```

The host supports three ways to drive the stack:

- **scan** injects a scan through cfg80211's own nl80211 handler chain;
- **station** (`wifi-host --serve` plus standard `wpa_supplicant`/`wpa_cli`)
  joins a WPA2-PSK or open network and exposes the station as the host's TAP
  interface;
- **AP mode** (`wifi-host-ap`) starts the in-process hostapd 2.12 AP MLME on
  the same cfg80211/mac80211 stack and exposes the AP's Ethernet side as a TAP
  interface for a DHCP server or bridge.

## The standard station interface

The public station interface is the upstream wpa_supplicant one:

```sh
wpa_supplicant -i uwifi0 -D lkpi -c /path/to/wpa_supplicant.conf
wpa_cli -i uwifi0 -p /var/run/wpa_supplicant status
```

- `wpa_supplicant` uses upstream `main.c`, the upstream `wpa_supplicant.conf`
  file backend and network blocks, and the upstream Unix `ctrl_iface`.
- `wpa_cli` is the upstream 2.12 client, built from the same tree.  It talks
  only to the standard ctrl_iface.
- The only compiled driver is `lkpi`, so `-D lkpi` may be explicit or omitted.
- The `-i` value is the logical supplicant interface label (it names the
  ctrl_iface socket).  The host maps it to its single wireless netdev,
  `wlan0`; the externally visible station interface remains the TAP
  (`uwifi0` by default).  The same label is used in `wpa_supplicant` and
  `wpa_cli`.
- `ctrl_interface` comes from `wpa_supplicant.conf`; the usual
  `ctrl_interface=/var/run/wpa_supplicant` gives
  `/var/run/wpa_supplicant/uwifi0`.
- The rtw88 LED class device is built and bound to mac80211's throughput
  trigger.  It is solid on with an active radio and idle link, blinks with
  traffic, and turns off when the trigger stops.  Brightness updates run on a
  dedicated LED workqueue.

The current security/crypto feature set remains the port's existing one:
WPA2-PSK/open and internal crypto.  EAP/TLS, WPA3/SAE, WPS, P2P and D-Bus are
not compiled into this build.  The standard control/config interface is
present, but those optional upstream features are not.

### Private station link

`wpa_supplicant`'s `lkpi` driver reaches `wifi-host` over three private
`AF_UNIX` `SOCK_SEQPACKET` sockets:

| Socket | Default path | Carries |
|---|---|---|
| control | `/var/run/wifi-host-control.sock` | synchronous driver requests: INIT/MAC, hardware modes, scan, scan-result enumeration, connect, connected, disconnect, set/delete key, READY |
| event | `/var/run/wifi-host-event.sock` | asynchronous host-to-supplicant events: scan done, association, association reject/timeout, deauthentication |
| EAPOL | `/var/run/wifi-host-eapol.sock` | 802.1X PDUs host -> supplicant, complete EAPOL Ethernet frames supplicant -> host |

All three files are created with mode `0600`; `wpa_supplicant` must run as the
same user (normally root).  The protocol is private and versioned; the
`wifi-host-*` sockets are not public management interfaces.

`wpa_supplicant` drives the sockets from the standard upstream eloop:

- `scan2` sends a scan request and returns; the host sends a scan-done event
  when cfg80211 finishes.  `get_scan_results2` enumerates the whole BSS table
  through the control socket.
- `associate` sends the connect request and returns; association completion or
  rejection arrives on the event socket.
- The host replaces cfg80211 callbacks with link-time wrappers
  (`host/sta_link_events.c`) so scan done, association results, authentication/
  association timeouts and deauthentication become event messages.
- EAPOL RX is an eloop read callback; EAPOL TX is a socket send.  There is no
  per-frame acknowledgement; 802.1X retransmission provides reliability.
- `set_operstate(1)` at `WPA_COMPLETED` sends READY so the host knows the link
  is up and may raise the TAP.

Paths can be changed with the standard `driver_param` string, normally in
`wpa_supplicant.conf`:

```text
driver_param=control=/path/control.sock event=/path/event.sock eapol=/path/eapol.sock
```

or with the `-p` command line option.  Environment variables
`WIFI_HOST_CONTROL_SOCKET`, `WIFI_HOST_EVENT_SOCKET` and
`WIFI_HOST_EAPOL_SOCKET` provide the fallback values; `driver_param` tokens
override them.  The defaults are the three `/var/run/wifi-host-*.sock` paths.
Driver initialisation retries the three sockets for up to five seconds, so
starting `wifi-host --serve` first is still the recommended order.

The host owns the TAP.  It creates the TAP after the first READY (supplicant
reached `WPA_COMPLETED`) and keeps it while that wpa_supplicant client is
connected, so a link loss and normal `wpa_cli` reconnect do not make the host
network interface disappear.  When the supplicant connection closes, the host
tears the TAP down, disconnects the station and waits for another client; the
radio and stack stay up.  A supplicant that loses the host exits.  The
non-EAPOL data path (ARP/IP and all other Ethernet frames) goes between the
host network stack and the TAP, then through `ports/netdev/lkpinetif.c` to
mac80211.

## Status

- The station role builds and links `wifi-host`, `wpa_supplicant` and
  `wpa_cli`; the AP role builds and links `wifi-host-ap`.
- The station-link regression (`tests/host/sta-link`) exercises the real
  control/event/EAPOL socket server and client with a stub cfg80211 seam and
  passes without a radio.
- The standard station regression (`tests/host/wpa-standard`) starts the real
  `wpa_supplicant` and `wpa_cli` binaries against a fake host.  It covers
  standard config parsing, ctrl_iface commands, async scan-done and association
  events, local and remote disconnects, READY and `save_config`.
- The host AP runtime test (`tests/host/hostap-runtime`) passes against a stub
  cfg80211 seam; it starts, enables and stops open and WPA2 configurations.
- The station uses upstream wpa_supplicant 2.12; the AP uses upstream hostapd
  2.12.  The split station has host regression coverage and a recorded 5 GHz
  WPA2-PSK bench run on FreeBSD 15.1 with an RTL8822BU; see
  [`../docs/TESTING.md`](../docs/TESTING.md).  Earlier bench records were made
  with the previous in-process station port and remain historical.
- The in-process `wlan0` remains invisible to the kernel.  Linux sees the TAP
  interface, not a wireless netdev, and there is no generic-netlink socket or
  `iw` integration.  `wpa_supplicant`/`wpa_cli` are visible through their
  standard Unix control interface.

## Build

### Linux

Prerequisites: `gcc`, `make`, `python3`, `pkg-config`, the libusb development
headers (`libusb-1.0-0-dev` on Debian/Ubuntu), and for station/AP mode
`/dev/net/tun` plus the privileges to configure it.

```sh
tools/fetch-firmware.sh
make -C host -j"$(nproc)"
```

`make -C host` builds both roles and the driver shared objects.  `make -C host
station` builds `wifi-host`, `wpa_supplicant`, `wpa_cli` and `rtw88.so`;
`make -C host ap` builds `wifi-host-ap` and its `rtw88.so`.
The station uses the `host-sta` profile (`CONFIG_WPA_STA=1`, the 128/64/64 skb
pool, USB endpoint depth 2); the AP uses `host-ap` (`CONFIG_HOSTAP_AP=1`, the
same geometry).

Outputs:

```text
build/linux-host/wifi-host
build/linux-host/drivers/rtw88.so
build/linux-host/wpa_supplicant
build/linux-host/wpa_cli
build/linux-host-ap/drivers/rtw88.so
build/linux-host-ap/wifi-host-ap
```

The host loads every `*.so` from the `drivers/` directory next to the
executable at start-up.  Use `--driver-dir DIR` or `WIFI_DRIVER_DIR` to load
from another directory.  The driver module interface is
`host/wifi_driver_plugin.h`; the rtw88 module also carries the host-specific
TX aggregation and diagnostic callbacks.

### FreeBSD

Use `gmake` and the same prerequisite set; libusb and `pkg-config` come from
packages or the base system.  No external board or controller layer is needed.

```sh
gmake -C host -j"$(sysctl -n hw.ncpu)"
gmake -C host station
gmake -C host ap
```

Outputs are `build/freebsd-host/wifi-host`,
`build/freebsd-host/drivers/rtw88.so`,
`build/freebsd-host/wpa_supplicant`, `build/freebsd-host/wpa_cli` and
`build/freebsd-host-ap/wifi-host-ap` and
`build/freebsd-host-ap/drivers/rtw88.so`.  The TAP driver (`if_tuntap`) must
be available; see [`../docs/FREEBSD-PORT.md`](../docs/FREEBSD-PORT.md).

### Firmware

`tools/fetch-firmware.sh` fetches and verifies `rtw8822b_fw.bin` and
`rtw8821c_fw.bin` into `external/firmware/rtw88/`.  The binaries find this
directory from the executable path; use `--fw-dir DIR` on `wifi-host` to
override.

## Run

The adapter must not be claimed by an in-kernel wireless driver.  If it is,
unload or unbind that driver first.  The USB device and, in station or AP mode,
the TAP device normally require root or the corresponding capabilities.

### Scan

```sh
sudo ./build/linux-host/wifi-host --init-only
sudo ./build/linux-host/wifi-host --timeout 12
sudo ./build/linux-host/wifi-host --ssid '<ssid>' --freq 2437 --timeout 8
sudo ./build/linux-host/wifi-host --chip rtl8821cu
sudo ./build/linux-host/wifi-host --fw-dir /path/to/firmware --chip rtl8822bu
```

`--init-only` initialises LinuxKPI, runs the module-init walk, loads the
driver modules from the driver directory, registers the rtw88 USB drivers and
checks that the nl80211 family exists, without touching the hardware.  A scan
prints one line per BSS.  `--freq` restricts the raw scan to one channel.
Scan mode is the default when `--serve` is not given.

### Station, TAP and DHCP

Write a standard `wpa_supplicant.conf` with restricted permissions:

```sh
cat > /root/wpa_supplicant.conf <<'CONF'
ctrl_interface=/var/run/wpa_supplicant
update_config=1
driver_param=control=/var/run/wifi-host-control.sock event=/var/run/wifi-host-event.sock eapol=/var/run/wifi-host-eapol.sock
network={
    ssid="<ssid>"
    psk="<passphrase>"
}
CONF
chmod 600 /root/wpa_supplicant.conf
```

For an open network use `key_mgmt=NONE` instead of `psk=`.  The config file is
the standard backend; it is not committed and should be readable only by the
supplicant's user.  The current build accepts a passphrase or a precomputed
PSK in the standard fields; it does not build `wpa_passphrase`.

Terminal 1, the stack server:

```sh
sudo ./build/linux-host/wifi-host --serve --tap uwifi0
```

Terminal 2, the standard supplicant:

```sh
sudo ./build/linux-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf
```

Terminal 3, standard control commands:

```sh
sudo ./build/linux-host/wpa_cli -i uwifi0 -p /var/run/wpa_supplicant status
sudo ./build/linux-host/wpa_cli -i uwifi0 -p /var/run/wpa_supplicant list_networks
sudo ./build/linux-host/wpa_cli -i uwifi0 -p /var/run/wpa_supplicant scan_results
```

`wpa_cli` also supports the normal network-management commands (`add_network`,
`set_network`, `enable_network`, `remove_network`, `disconnect`, `reconnect`,
`save_config`, ...).  With `update_config=1`, changes can be persisted through
`save_config`.

The host prints `host: READY tap=uwifi0` when the driver reports
`WPA_COMPLETED` and the TAP is up.  The standard supplicant reports
`CTRL-EVENT-CONNECTED` in its log.  The TAP has the same MAC address as the
internal station.  The programs do not configure IP; use the host's normal
DHCP client, NetworkManager, or `ip addr` after the TAP appears.

When the host uplink already uses the same AP and subnet, an isolated network
namespace avoids route interference; start both processes in the namespace:

```sh
sudo ip netns add uwifi
sudo ip netns exec uwifi ip link set lo up
sudo ip netns exec uwifi ./build/linux-host/wifi-host --serve --tap uwifi0 &
sudo ip netns exec uwifi ./build/linux-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf
```

In another terminal configure the TAP and ping.  The helper
`host/udhcpc.sh` can be used by BusyBox udhcpc:

```sh
sudo ip netns exec uwifi busybox udhcpc -i uwifi0 -n -q \
    -s ./host/udhcpc.sh
sudo ip netns exec uwifi ping -c 3 <gateway-address>
```

Outside a namespace, omit `ip netns exec`.  `--run-seconds N` on `wifi-host`
exits after N seconds of link uptime; the TAP disappears and the supplicant
exits when its sockets close.  If `wpa_supplicant` exits or crashes, the host
closes the TAP, disconnects the station and goes back to accepting a new
supplicant client.  If `wifi-host` exits, the supplicant sees the event socket
close and exits.  A network link loss while `wpa_supplicant` remains running
is handled by the standard supplicant state machine via the event socket; the
TAP stays up.

`--ba-mode auto|always|off` on `wifi-host` controls the TID-0 TX block-ack
policy.  `auto` (the default) arms it while downlink traffic dominates and
tears it down for uplink or idle; `always` arms it at link ready; `off`
disables it.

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

`SIGUSR1` on `wifi-host` asks for a one-shot diagnostic dump on stderr:
interface/channel, station and power-save state, RX/TX statistics, per-TID TXQ
depth and flags, block-ack state, mac80211 queue stop reasons, rtw88 TX worker
state, the AP's A-MPDU capabilities, the regulatory/TX-power table and the
hardware retry registers.  It is read-only and intended for triage.  Standard
supplicant diagnostics are available through the normal `wpa_cli` and log
output.

### FreeBSD run

The adapter must not be claimed by a kernel driver (`usbconfig list` and
`kldstat` show what is bound).  The process needs access to the USB device and,
in station/AP mode, to the TAP control device.  Opening `/dev/tap` and
configuring or renaming the interface normally requires root.  `--tap` creates
a FreeBSD `tap` clone, renames it, installs the radio's MAC address and brings
it up; the interface is transient and disappears when the host process exits.

The command line is the same as on Linux:

```sh
sudo ./build/freebsd-host/wifi-host --serve --tap uwifi0
sudo ./build/freebsd-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf
sudo ./build/freebsd-host/wpa_cli -i uwifi0 -p /var/run/wpa_supplicant status
```

After `host: READY tap=uwifi0`:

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
| `--serve` | serve the private station control/event/EAPOL sockets; create TAP on READY |
| `--control-socket PATH` | control socket path (default `/var/run/wifi-host-control.sock`) |
| `--event-socket PATH` | event socket path (default `/var/run/wifi-host-event.sock`) |
| `--eapol-socket PATH` | EAPOL socket path (default `/var/run/wifi-host-eapol.sock`) |
| `--tap NAME` | TAP interface name (default `uwifi0`) |
| `--run-seconds SEC` | exit SEC seconds after TAP is up (0 = until Ctrl-C) |
| `--ba-mode MODE` | TID-0 TX block-ack policy: `auto` (default), `always`, `off` |
| `--tx-agg-us US` | rtw88 TX workqueue coalescing time in microseconds; default 500, `0` disables |
| `--chip NAME` | `rtl8822bu`, `rtl8821cu`; default probes both |
| `--fw-dir DIR` | firmware directory (default found from the tree) |
| `--driver-dir DIR` | driver module directory (default `<exe-dir>/drivers` or `$WIFI_DRIVER_DIR`) |
| `--ssid SSID` | scan SSID (scan mode only) |
| `--freq MHZ` | scan one channel (scan mode only) |
| `--timeout SEC` | wait for scan results (default 12; scan mode only) |
| `--init-only` | initialise the userspace stack and exit |
| `--help` | usage text |

The old `--connect`, `--open`, `--psk`, `--psk-file`, `--bssid` and
`--join-timeout` host options were removed.  Use a standard `network=` block in
`wpa_supplicant.conf` and the standard `wpa_supplicant` CLI instead.

### `wpa_supplicant`

The standard upstream options apply (`-i`, `-c`, `-D`, `-C`, `-p`, `-P`, `-B`,
`-d`, `-t`, ...).  The port-specific details are:

| Item | Meaning |
|---|---|
| `-D lkpi` | the wifi-host driver; the only compiled driver, so it may be omitted |
| `driver_param` | `control=PATH event=PATH eapol=PATH` for non-default private socket paths |
| `ctrl_interface` | standard config-file setting naming the public ctrl_iface directory |
| environment fallbacks | `WIFI_HOST_CONTROL_SOCKET`, `WIFI_HOST_EVENT_SOCKET`, `WIFI_HOST_EAPOL_SOCKET` |
| config backend | standard `wpa_supplicant.conf` file backend with network blocks |
| compiled security set | WPA2-PSK/open, internal crypto; no EAP/TLS/WPA3/WPS/P2P |

The upstream usage text, `-h`, lists the full option set.

### `wpa_cli`

The standard upstream 2.12 client.  Use `-i IFNAME -p CTRL_IFACE_DIR`, then the
normal commands.  `-h` prints the compiled command list.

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
| `--driver-dir DIR` | driver module directory (default `<exe-dir>/drivers` or `$WIFI_DRIVER_DIR`) |
| `--init-only` | initialise the userspace stack and exit |
| `--help` | usage text |

## Limits

- The kernel-visible interface is the TAP.  `wlan0` exists only inside the
  host process, so there is no kernel wireless netdev, no nl80211 socket for
  external tools and no `iw` integration.
- The public station control interface is the standard wpa_supplicant Unix
  `ctrl_iface`; the private `wifi-host-*.sock` link is not a general management
  API.  The host accepts one control/event/EAPOL client triple at a time; run
  one `wpa_supplicant` against a given `wifi-host`.
- The host owns the TAP and the radio.  Closing the wpa_supplicant connection
  tears the TAP down; losing the host terminates the supplicant.
- The station security/crypto set is WPA2-PSK/open with internal crypto.
  EAP/TLS, WPA3/SAE, WPS, P2P, D-Bus and the optional upstream driver/control
  features are not built.  TLS/EAP networks, SAE, WPS and P2P commands will
  not work in this build.
- The standard `wpa_supplicant` config backend and ctrl_iface are compiled, but
  the current driver exposes a deliberately small core surface: no P2P, no
  WNM/roaming offload, no PMF/SAE, no 4-way handshake offload and no
  extended-key-ID support.  EAPOL-Key processing stays in the supplicant.
- The EAPOL data path has no acknowledgment; 802.1X retransmission handles
  losses.  The station link protocol is private and must be rebuilt as a pair.
- Connect/AP mode needs TUN/TAP and the corresponding permissions.  Resetting
  or deleting the TAP while the process runs is not supported.
- The USB backend claims the Wi-Fi interface of a supported RTL8822BU/RTL8821CU
  adapter.  A kernel driver bound to that interface must be detached first.
- The split station has host regression coverage and one recorded 5 GHz
  WPA2-PSK bench run on FreeBSD 15.1 with an RTL8822BU; longer soak runs,
  other adapters and other APs remain open.  The earlier in-process station
  port was bench-tested on radio hardware.

## Provenance

The station supplicant repository is upstream wpa_supplicant 2.12 (`hostap_2_12`
plus the FreeBSD ports `security/wpa_supplicant` 2.12_2 changes) with a commit
that adds the `lkpi` driver row; the hostapd repository is upstream hostapd
2.12 (`hostap_2_12` plus the FreeBSD ports `net/hostapd` 2.12_3 changes) with
the same driver-row commit and a hardware-feature commit.  Both repositories are
submodules with the complete upstream hostap history; both keep their
dual-licensed `src/utils/radiotap.c` for upstream fidelity, and it is not
compiled.

The station port lives in `ports/wpa_lkpi/`: the in-process driver seam is now
split into the `wifi-host` control/event/EAPOL server
(`host/sta_link_server.c`, with cfg80211 callback wrappers in
`host/sta_link_events.c`) and the supplicant-side client and driver glue
(`ports/wpa_lkpi/`).  The AP runtime and its driver remain in `ports/hostap/`;
the POSIX OSAL is in `ports/posix/`; the libusb backend is
`host/usb_libusb.c`.  The full licence inventory is in `../LICENSES.md` and
`../docs/LICENSE-BOUNDARY.md`.
