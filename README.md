# wifi-stack (host userspace)

Run the real Linux wireless stack in ordinary userspace processes.  `cfg80211`,
`mac80211` and the `rtw88` USB driver are compiled against a small BSD LinuxKPI
compatibility layer over a first-party POSIX OSAL, talk to an RTL8822BU or
RTL8821CU radio through libusb, and present a TAP interface to the host
network stack.

The station role is split across three processes.  `wifi-host` owns the
wireless stack, the radio and the TAP interface.  `wpa_supplicant` is the
standard upstream wpa_supplicant 2.12 program: upstream `main()`, the
`wpa_supplicant.conf` parser, the standard Unix control interface and
`wpa_cli`.  It reaches `wifi-host` through an event-driven `wpa_driver_ops`
implementation (`-D lkpi`) over Unix sockets.  The AP role keeps upstream
hostapd 2.12 inside `wifi-host-ap`.

The repository keeps its historical directory name.  The build is host-userspace
only: the real stack is not loaded into the kernel, and the kernel sees only the
TAP interface.

## What this is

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
  cfg80211 + mac80211 + rtw88
        |
  LinuxKPI + POSIX OSAL (lkpi_os)
        |
  libusb backend (host/usb_libusb.c)
        |
  RTL8822BU / RTL8821CU USB radio
```

The three private station sockets are `AF_UNIX` `SOCK_SEQPACKET` connections
under `/var/run` by default:

- `wifi-host-control.sock` carries synchronous driver operations (init, modes,
  scan, scan-result enumeration, connect, connection state, keys, disconnect,
  READY);
- `wifi-host-event.sock` carries asynchronous host-to-supplicant events
  (scan done, association/association reject, deauthentication);
- `wifi-host-eapol.sock` carries 802.1X frames in both directions.

`wifi-host --serve` creates the listeners; `wpa_supplicant` connects all three
as part of driver initialisation.  `wifi-host` owns the TAP and creates it when
the supplicant reports the link ready.  If the supplicant exits, the host tears
the TAP down and accepts a new client; if the host exits, the supplicant exits
as well.

The public control interface of the station is the **standard wpa_supplicant
Unix `ctrl_iface`**, normally `/var/run/wpa_supplicant/uwifi0`.  `wpa_cli` is
the standard upstream client for it.  The private `wifi-host-*.sock` sockets are
not public management interfaces.

Scan mode injects a scan through cfg80211's own nl80211 handler chain.  The
host supports RTL8822BU (`0bda:b82c`) and RTL8821CU (`0bda:c820`, reached
through its initial `0bda:1a2b` ZeroCD mode); the device is chosen at run time.

## Status

- The station role builds `wifi-host`, `wpa_supplicant` and `wpa_cli`; the AP
  role builds `wifi-host-ap`.
- The rtw88 LED class device is bound to mac80211's throughput trigger: the
  adapter LED is solid on with an active radio and idle link, blinks with
  traffic, and turns off when the trigger is stopped.
- The station's external control surface is the standard upstream one:
  `wpa_supplicant -i IFNAME -c /path/wpa_supplicant.conf -D lkpi`, the
  `wpa_supplicant.conf` backend, the Unix `ctrl_iface`, and `wpa_cli`'s
  commands.  The station link protocol below it is private and versioned.
- The security feature set is still the port's WPA2-PSK/open set with internal
  crypto.  EAP/TLS, WPA3/SAE, WPS, P2P and D-Bus are not compiled in this
  build; the standard control/config interface is present, but those optional
  upstream features are not.  See `host/README.md` for the option reference.
- The station-link regression (`tests/host/sta-link`) exercises the real
  control/event/EAPOL socket server and client with a stub cfg80211 seam.
- The standard station regression (`tests/host/wpa-standard`) runs the real
  `wpa_supplicant` and `wpa_cli` binaries against a fake host, covering config
  parsing, ctrl_iface commands, scan-done/association events, local and remote
  disconnects, READY and save_config.
- The host AP runtime regression (`tests/host/hostap-runtime`) passes with a
  stub cfg80211 layer.
- The station uses upstream wpa_supplicant 2.12 and the AP uses upstream hostapd
  2.12.  The split station has host regression coverage and a recorded 5 GHz
  WPA2-PSK bench run on FreeBSD 15.1 with an RTL8822BU; see
  [`docs/TESTING.md`](docs/TESTING.md).  Earlier in-process station bench
  results on 2.4 GHz and 5 GHz remain historical.
- The in-process `wlan0` is not a kernel net_device.  Linux and FreeBSD see the
  TAP interface; there is no kernel generic-netlink socket or `iw` integration.
- See [`host/README.md`](host/README.md) for the option reference and current
  limits, and [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) for the FreeBSD
  target.

## Requirements

- Linux x86_64 or FreeBSD amd64 with a C compiler, GNU make, `python3`,
  `pkg-config` and the libusb-1.0 development files.
- `make` on Linux; use `gmake` on FreeBSD.
- For station and AP mode: a TUN/TAP device and the privileges to configure
  it.  Linux uses `/dev/net/tun`; FreeBSD uses transient `/dev/tap` devices.
- The station processes normally run as the same user (root for the radio and
  TAP); the private socket files and the default `ctrl_iface` socket are mode
  0600.
- For running a radio: the pinned `rtw88` firmware blobs, fetched by
  `tools/fetch-firmware.sh` and never committed.

## Quick start

```sh
git clone --recurse-submodules https://github.com/KevinACoder/rtos-wifi-stack.git
cd rtos-wifi-stack
./tools/setup-dev.sh
```

`setup-dev.sh` checks the host toolchain and libusb, fetches the pinned
firmware and builds both roles.  On FreeBSD it selects `gmake`.  The Linux
wireless core and driver repositories and the two supplicant vendor
repositories are submodules with their histories;
`--recurse-submodules` checks them out, and an existing checkout can use
`git submodule update --init --recursive`.  The manual path is:

```sh
tools/fetch-firmware.sh
make -C host -j4              # gmake -C host on FreeBSD
make check                    # static gates + host build + host regressions
```

## Profiles and outputs

One host role is one profile: a defconfig under `configs/`.  The generated
configuration fragment is under `build/<host-build>/config/<profile>/generated/`.

| Profile | Role | Binaries | USB depth | skb pool |
|---|---|---|---|---|
| `host-sta` | station | `wifi-host`, `wpa_supplicant`, `wpa_cli` | 2 | big (128/64/64) |
| `host-ap` | AP | `wifi-host-ap` | 2 | big (128/64/64) |

Outputs on Linux: `build/linux-host/wifi-host`,
`build/linux-host/drivers/rtw88.so`,
`build/linux-host/wpa_supplicant`, `build/linux-host/wpa_cli` and
`build/linux-host-ap/wifi-host-ap` and
`build/linux-host-ap/drivers/rtw88.so`.  On FreeBSD they are under
`build/freebsd-host/` and `build/freebsd-host-ap/`.  `make station` and
`make ap` build one role; `make` builds both roles.  The driver shared object
is built into the `drivers/` directory next to the host executable and is
loaded at runtime; `--driver-dir` or `WIFI_DRIVER_DIR` selects another
directory.

## Run

```sh
# scan with the station stack only
sudo ./build/linux-host/wifi-host --timeout 12

# station: a standard wpa_supplicant.conf network block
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

# terminal 1: the stack server
sudo ./build/linux-host/wifi-host --serve --tap uwifi0

# terminal 2: standard wpa_supplicant against the station link
sudo ./build/linux-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf

# terminal 3: standard wpa_cli over the standard ctrl_iface
sudo ./build/linux-host/wpa_cli -i uwifi0 -p /var/run/wpa_supplicant status
```

The `-i` name is the logical wpa_supplicant interface label; it becomes the
`ctrl_iface` socket name.  The host binds that label to its single wireless
netdev (`wlan0`) and maps the externally visible station interface to the TAP
(`uwifi0` by default).  Use the same label for `wpa_supplicant` and `wpa_cli`.

`wifi-host --serve` prints `host: READY tap=uwifi0` once the driver reports the
link completed and the TAP is up.  Configure the TAP from the host side after
that; the programs do not configure IP addresses.  The station and AP text logs
go to stderr.  See [`host/README.md`](host/README.md) for socket paths, DHCP,
addressing, process namespaces and all options.

The standard config file can also be edited or driven through `wpa_cli`
(`list_networks`, `add_network`, `set_network`, `enable_network`,
`save_config`, ...).  The current build stores no TLS/EAP credentials because
those features are not compiled.

## Repository layout

| Path | Contents |
|---|---|
| `Kconfig`, `configs/` | host profile options and the two defconfigs |
| `host/` | host entry points, TAP bridge, libusb backend, station-link server, event callback wrappers, platform tick/log |
| `ports/posix/` | first-party POSIX OSAL (`lkpi_os.c`, `lkpi_os.h`) used by the stack and host binaries |
| `ports/netdev/` | mac80211 netdev to host TAP bridge seam |
| `ports/wpa_lkpi/` | upstream wpa_supplicant 2.12 station port: driver glue, l2_packet backend and Unix-socket client |
| `ports/hostap/` | upstream hostapd 2.12 in-process AP runtime/driver |
| `ports/gpl-shim/`, `ports/posix/kpi_types_compat.h` | first-party GPL-build and type overlays |
| `linuxkpi/`, `linuxkpi-gpl/` | BSD LinuxKPI compatibility layer and its 18 GPL used-surface headers |
| `linux-wireless/` | GPL wireless core submodule (`cfg80211`, `mac80211`, header closure) with nested `drivers/` rtw88 submodule |
| `third-party/` | independent wpa_supplicant 2.12 and hostapd 2.12 git repositories (submodules): complete upstream hostap history plus FreeBSD port and host adaptation commits |
| `manifests/` | fixed stack feature set, compiled source sets, pins and firmware hashes |
| `tools/` | profile generator, static gates, vendor repository checks, firmware fetch, setup and CI |
| `tests/host/sta-link/` | Unix-socket station link regression with a stub cfg80211 seam |
| `tests/host/wpa-standard/` | real wpa_supplicant/wpa_cli against a fake host over the standard config/ctrl_iface |
| `tests/host/hostap-runtime/` | host AP runtime regression with a stub cfg80211 seam |
| `docs/` | architecture, build, configuration, testing, licensing and provenance |
| `external/firmware/` | fetched firmware (gitignored) |
| `build/` | generated configuration, objects and binaries (gitignored) |

There is no target-image build, board support layer, or embedded OS path in
this tree.  The LinuxKPI layer, the wireless stack and the host ports are the
whole build.

## Tests and gates

| Command | Covers | Needs |
|---|---|---|
| `make check-static` | licence boundary, docs links, repository shell, vendor repository verification, public-language check, Kconfig parsing | python3 and git |
| `make check` | static gates + both host builds + the station-link, standard wpa_supplicant/wpa_cli and host AP runtime regressions | a C compiler, libusb-1.0, make, python3 |
| `tools/ci.sh host` | same gates as `make check` | public CI |
| `tools/ci.sh full` | host gates + firmware pin check | pre-fetched firmware |
| bench harness | radio measurements | hardware and the lab network; outside this repository |

Public CI runs `tools/ci.sh host`.  `tools/ci.sh static` runs the static gates
only.  See [`docs/TESTING.md`](docs/TESTING.md).

## Configuration

Profile values live in `Kconfig` and `configs/<profile>.defconfig`; the
generated `config.h` is force-included by the build.  Do not pass profile
configuration as a command-line macro.  The fixed feature set of the imported
Linux stack is separate, in `manifests/config-mac80211.h`.

Station runtime paths are process options, not profile values: `wifi-host`
takes `--control-socket`, `--event-socket` and `--eapol-socket`; `wpa_supplicant`
takes the matching paths in the standard `driver_param` string (or
`WIFI_HOST_CONTROL_SOCKET`, `WIFI_HOST_EVENT_SOCKET`,
`WIFI_HOST_EAPOL_SOCKET` environment variables as fallbacks).  The standard
`wpa_supplicant.conf` supplies `ctrl_interface` and its network blocks.  See
[`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) and
[`host/README.md`](host/README.md).

## Licence

First-party code is BSD-3-Clause ([`LICENSE`](LICENSE)).  The linked
`cfg80211`/`mac80211` stack is GPL-2.0 and `rtw88` is GPL-2.0 OR BSD-3-Clause,
so the `wifi-host` and `wifi-host-ap` binaries carry GPL-2.0 obligations when
distributed; the 18 used-surface GPL headers live in `linuxkpi-gpl/`.
`wpa_supplicant` and `wpa_cli` link the BSD-3-Clause wpa_supplicant tree and
the first-party station port, not the GPL wireless stack.  The full inventory is
in [`LICENSES.md`](LICENSES.md) and
[`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md).

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) - layering, the libusb seam, the OSAL and the station link
- [`docs/BUILD.md`](docs/BUILD.md) - host build and run procedure
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) - Kconfig, profiles and generated headers
- [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) - FreeBSD target notes
- [`docs/TESTING.md`](docs/TESTING.md) - gates, host tests and bench evidence
- [`docs/RTOS-REMAINDERS.md`](docs/RTOS-REMAINDERS.md) - RTOS cleanup record
- [`docs/PATCH-POLICY.md`](docs/PATCH-POLICY.md) - imported, vendored and submodule tree policy
- [`docs/PINS.md`](docs/PINS.md) - imported and fetched component pins
- [`docs/FILTER-LINUX-WIRELESS.md`](docs/FILTER-LINUX-WIRELESS.md) - filtering the Linux wireless sources into the history repositories
- [`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md) - licence layout
- [`docs/DESIGN-RULES.md`](docs/DESIGN-RULES.md) - deliberate constraints
- [`host/README.md`](host/README.md) - host binary reference
