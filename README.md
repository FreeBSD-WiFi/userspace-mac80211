# wifi-stack (host userspace)

Run the real Linux wireless stack in a normal userspace process.  `cfg80211`,
`mac80211` and the `rtw88` USB driver are compiled against a small BSD LinuxKPI
compatibility layer over a first-party POSIX OSAL, talk to an RTL8822BU or
RTL8821CU radio through libusb, and present a TAP interface to the host
network stack.  The station uses upstream wpa_supplicant 2.12 and the AP uses
upstream hostapd 2.12; both protocol stacks run in the same process as the
wireless stack.

The repository keeps its historical directory name.  The build is host-userspace
only: the real stack is not loaded into the kernel, and the kernel sees only the
TAP interface.

## What this is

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
        +----------------------------------+
        |
cfg80211 + mac80211 + rtw88            GPL-2.0
        |
LinuxKPI + POSIX OSAL (lkpi_os)        BSD-3-Clause
        |
libusb backend (host/usb_libusb.c)     BSD-3-Clause
        |
RTL8822BU / RTL8821CU USB radio
```

The station and AP binaries are separate executables built from the same
objects.  Scan mode injects a scan through cfg80211's own nl80211 handler chain;
connect mode starts the in-process wpa_supplicant station; AP mode starts the
in-process hostapd AP MLME.  The host supports RTL8822BU (`0bda:b82c`) and
RTL8821CU (`0bda:c820`, reached through its initial `0bda:1a2b` ZeroCD mode);
the device is chosen at run time.

## Status

- Both host roles build and link: `wifi-host` (station) and `wifi-host-ap` (AP).
- The host AP runtime regression (`tests/host/hostap-runtime`) passes with a
  stub cfg80211 layer.
- The host station is on upstream wpa_supplicant 2.12; the host AP is on
  upstream hostapd 2.12.  The station port has been bench-tested on FreeBSD
  15.1 with an RTL8822BU on 2.4 GHz and 5 GHz; the AP port has host runtime
  coverage without a real-radio pass.  Earlier bench joins and throughput runs
  used the previous station port.
- The in-process `wlan0` is not a kernel net_device.  Linux and FreeBSD see the
  TAP interface; there is no kernel generic-netlink socket or `iw` integration.
- See [`host/README.md`](host/README.md) for the option reference and current
  limits, and [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) for the FreeBSD
  target.

## Requirements

- Linux x86_64 or FreeBSD amd64 with a C compiler, GNU make, `python3`,
  `pkg-config` and the libusb-1.0 development files.
- `make` on Linux; use `gmake` on FreeBSD.
- For connect and AP mode: a TUN/TAP device and the privileges to configure
  it.  Linux uses `/dev/net/tun`; FreeBSD uses transient `/dev/tap` devices.
- For running a radio: the pinned `rtw88` firmware blobs, fetched by
  `tools/fetch-firmware.sh` and never committed.

## Quick start

```sh
git clone https://github.com/KevinACoder/rtos-wifi-stack.git
cd rtos-wifi-stack
./tools/setup-dev.sh
```

`setup-dev.sh` checks the host toolchain and libusb, fetches the pinned
firmware and builds both roles.  On FreeBSD it selects `gmake`.  The manual
path is:

```sh
tools/fetch-firmware.sh
make -C host -j4              # gmake -C host on FreeBSD
make check                    # static gates + host build + host regression
```

## Profiles and outputs

One host role is one profile: a defconfig under `configs/`.  The generated
configuration fragment is under `build/<host-build>/config/<profile>/generated/`.

| Profile | Role | Binary | USB depth | skb pool |
|---|---|---|---|---|
| `host-sta` | station | `wifi-host` | 2 | big (128/64/64) |
| `host-ap` | AP | `wifi-host-ap` | 2 | big (128/64/64) |

Outputs on Linux: `build/linux-host/wifi-host` and
`build/linux-host-ap/wifi-host-ap`.  On FreeBSD they are under
`build/freebsd-host/` and `build/freebsd-host-ap/`.  `make station` and
`make ap` build one role; `make` builds both.

## Run

```sh
sudo ./build/linux-host/wifi-host --timeout 12           # scan
sudo ./build/linux-host/wifi-host --connect --ssid '<ssid>' \
    --psk-file /root/sta_psk --tap uwifi0                # station
sudo ./build/linux-host-ap/wifi-host-ap --open --ssid hostap-test --freq 2432
sudo ./build/linux-host-ap/wifi-host-ap --ssid hostap-test \
    --psk-file ~/.hostap-psk --freq 2432                 # WPA2 AP
```

Bring the TAP up and configure its address from the host side after
association; the program does not configure it.  The station and AP text logs
go to stderr.  See [`host/README.md`](host/README.md) for DHCP, addressing,
process namespaces and all options.

## Repository layout

| Path | Contents |
|---|---|
| `Kconfig`, `configs/` | host profile options and the two defconfigs |
| `host/` | host entry points, TAP bridge, libusb backend, tests bridge, platform tick/log |
| `ports/posix/` | first-party POSIX OSAL (`lkpi_os.c`, `lkpi_os.h`) used by the stack and the host binaries |
| `ports/netdev/` | mac80211 netdev to host TAP bridge seam |
| `ports/wpa_lkpi/` | upstream wpa_supplicant 2.12 in-process station driver/runtime/event loop |
| `ports/hostap/` | upstream hostapd 2.12 in-process AP runtime/driver |
| `ports/gpl-shim/`, `ports/posix/kpi_types_compat.h` | first-party GPL-build and type overlays |
| `linuxkpi/`, `linuxkpi-gpl/` | BSD LinuxKPI compatibility layer and its 18 GPL used-surface headers |
| `linux-wireless/` | GPL `cfg80211`, `mac80211`, `rtw88` sources and the included header closure |
| `third-party/` | upstream wpa_supplicant 2.12 and hostapd 2.12 trees, FreeBSD port sources plus the local driver-row patches |
| `manifests/` | fixed stack feature set, compiled source sets, pins and firmware hashes |
| `tools/` | profile generator, static gates, vendor-tree checks, firmware fetch, setup and CI |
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
| `make check-static` | licence boundary, docs links, repository shell, vendor-tree verification, public-language check, Kconfig parsing | python3 and git |
| `make check` | static gates + both host builds + host AP runtime regression | a C compiler, libusb-1.0, make |
| `tools/ci.sh host` | same gates as `make check` | public CI |
| `tools/ci.sh full` | host gates + firmware pin check | pre-fetched firmware |
| bench harness | radio measurements | hardware and the lab network; outside this repository |

Public CI runs `tools/ci.sh host`.  `tools/ci.sh static` runs the static gates
only.  See [`docs/TESTING.md`](docs/TESTING.md).

## Configuration

Profile values live in `Kconfig` and `configs/<profile>.defconfig`; the
generated `config.h` is force-included by the build.  Do not pass profile
configuration as a command-line macro.  The fixed feature set of the imported
Linux stack is separate, in `manifests/config-mac80211.h`.  See
[`docs/CONFIGURATION.md`](docs/CONFIGURATION.md).

## Licence

First-party code is BSD-3-Clause ([`LICENSE`](LICENSE)).  The linked
`cfg80211`/`mac80211` stack is GPL-2.0 and `rtw88` is GPL-2.0 OR BSD-3-Clause,
so a distributed binary carries GPL-2.0 obligations; the 18 used-surface GPL
headers live in `linuxkpi-gpl/`.  The full inventory is in
[`LICENSES.md`](LICENSES.md) and
[`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md).

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) - host layering, the libusb seam and the OSAL
- [`docs/BUILD.md`](docs/BUILD.md) - host build and run procedure
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) - Kconfig, profiles and generated headers
- [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) - FreeBSD target notes
- [`docs/TESTING.md`](docs/TESTING.md) - gates, host tests and bench evidence
- [`docs/RTOS-REMAINDERS.md`](docs/RTOS-REMAINDERS.md) - RTOS cleanup record
- [`docs/PATCH-POLICY.md`](docs/PATCH-POLICY.md) - imported, vendored and patched trees
- [`docs/PINS.md`](docs/PINS.md) - imported and fetched component pins
- [`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md) - licence layout
- [`docs/DESIGN-RULES.md`](docs/DESIGN-RULES.md) - deliberate constraints
- [`host/README.md`](host/README.md) - host binary reference
