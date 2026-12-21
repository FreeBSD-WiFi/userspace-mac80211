# wifi-stack-rtos

Run the Linux wireless stack on FreeRTOS: the real `cfg80211`/`mac80211` and
`rtw88` driver are compiled against a small BSD LinuxKPI compatibility layer and
talk to a USB RTL8822BU (xHCI) or RTL8821CU (EHCI) through a libusb interface,
on an RK3568 board.  An opt-in SDIO line additionally runs the in-tree
`rtl8189fs` FullMAC driver on the RTL8189FTV through the same `cfg80211` and the
stack's SDIO engine; it has no USB backend.

This repository is the radio-stack half of the project and is self-contained:
the GPL wireless stack and driver are tracked in-tree under `linux-wireless/`,
the BSD LinuxKPI compatibility layer and its 18 GPL used-surface headers are in
`linuxkpi/` and `linuxkpi-gpl/`.  The build no longer reads a Linux kernel
source tree; only the firmware blobs are fetched (gitignored).  The board
support package, USB host controller ports and the upstream CherryUSB checkout
live in the sibling BSP repository.

New to this repository?  Start with [`SETUP.md`](SETUP.md): it lists every
repository, branch and pin, and `tools/setup-dev.sh` clones the BSP and the
pinned CherryUSB reference, installs the cross compiler when needed and builds
the first image in one command.

## What this is

```
GPL components (tracked in this repository under linux-wireless/)
  cfg80211 + mac80211 + rtw88
        | Linux kernel API
BSD LinuxKPI compatibility layer (maintained in linuxkpi/)
  core/netdev/skb + the USB engine
        | lkpi_usb_be_ops   <- the stable seam this repository owns
this repository (BSD-3-Clause)
  ports/libusb            libusb backend and the USB class hook
  ports/netdev            mac80211 netdev -> lwIP netif bridge
  apps/                   one case per image (probe/scan/join/throughput)
        | libusb API
BSP repository (Apache-2.0)
  CherryUSB -> DWC3 xHCI / EHCI
```

A second backend, `ports/usb-cherryusb`, drives the same seam on CherryUSB
directly; it is used for A/B comparison, not as the main line.

## Status

Measured on the reference bench (RK3568 E4AP5G1-ITX) with both supported
chips: RTL8822BU `0bda:b82c` on the 5 GHz AP and RTL8821CU on the 2.4 GHz/HT20
AP.  The full transcripts are kept outside this repository; the excerpt in
[`docs/CONSOLE-EVIDENCE.md`](docs/CONSOLE-EVIDENCE.md) shows the anchors.

| Image | Device | State | Measured |
|---|---|---|---|
| `rk3568-8822bu-tput` (libusb) | RTL8822BU | station bring-up, WPA2-PSK, two 360 s TCP windows | clean 360/360 boots in the stability rounds: 42.1-45.6 Mbit/s down, 27.0-30.7 Mbit/s up, no fatal; best clean delivery boot 76.4 Mbit/s down = 89.2% of the same-day Linux ground truth (85.7) |
| `rk3568-8822bu-tput-chu` (direct) | RTL8822BU | same case, A/B backend | 48.0/50.0 Mbit/s down, 31.0/30.8 Mbit/s up |
| `rk3568-8822bu-join` | RTL8822BU | scan, WPA2 join, netif, ping | 2/2 clean boots |
| `rk3568-8822bu-scan` | RTL8822BU | firmware, efuse/MAC, chip init, scan | 2/2 clean boots |
| `rk3568-8822bu-fullscan` | RTL8822BU | full-channel scan | 41/43 BSS in one sweep; 2/2 clean boots |
| `rk3568-8821cu-probe` | RTL8821CU | EHCI ZeroCD identity, no rtw88 | 2/2 cold boots (`PASS M1`) |
| `rk3568-8821cu-scan` | RTL8821CU | firmware, efuse/MAC, chip init, scan | 2/2 cold boots; firmware 139472 B / 24.11.0 / H2C 12 |
| `rk3568-8821cu-join` | RTL8821CU | scan, WPA2 join, netif, ping, ZLP witness | 2/2 cold boots; PASS (join), ping 20/20, TCP 30 s, ZLP 1/1 |
| `rk3568-8821cu-ap` / `-ap-wpa2` | RTL8821CU | 2.4 GHz AP hostapd | open/WPA2: each 1/1 PASS with client PS off (`soak 360/360`); default client PS soak fails; 2/2 not complete; see `docs/devices/rtl8821cu.md` |
| `rk3568-8821cu-tput` / `-tput-down` | RTL8821CU | 2.4 GHz / HT20 throughput | 360 s downlink 2/2: 40.26/39.17 Mbit/s = 110.0% of same-day Linux GT (36.09); uplink 10.79 = 43.3%, and the down+up soak hits the KPI drain fatal in up; see the 2026-12-15 tput RUN |
| `rk3568-8821cu-tput-phases-upba` (diagnostic) | RTL8821CU | 2.4 GHz / HT20, depth4 EHCI shared-QH + BA | 2/2 clean: down 40.12/41.52 Mbit/s = 111-115% of same-day Linux GT (36.09); up median 17.12/18.04, best clean phase 19.63; strict 90% up target (22.43) not met; see the 2026-12-16 RUN |
| `rk3568-8189fs-tput` (SDIO) | RTL8189FTV | 2.4 GHz / HT20 WPA2 station, six 30 s TCP windows | 2/2 clean: down 38.83/39.16 Mbit/s = 90.1/90.9% of same-day Linux GT (43.1); up 19.36/18.60 = 48.1-50.0% of GT (no hard up gate); no stalls, two-end <0.001%; see the 2026-12-16 8189 RUN |
| `rk3568-8189fs-ap` / `-ap-wpa2` (SDIO, diagnostic) | RTL8189FTV | 2.4 GHz / ch5 HT20 open and encrypted WPA2-PSK/CCMP AP (vendor FullMAC AP MLME + hostapd seam) | open and WPA2 images A1-A3 2/2 clean: beacon/SSID, association, WPA2 4-way (PTK/GTK, EAPOL), client/server ARP and ping 20/20; client `wpa_state=COMPLETED`; no vendor/hostapd source changes |
| `rk3568-8189fs-ap-tput` / `-ap-wpa2-tput` (SDIO, diagnostic) | RTL8189FTV | 2.4 GHz / ch5 HT20 AP throughput, six 30 s TCP windows (AP->client and client->AP) | encrypted WPA2 profile 2/2 clean: AP->client median 14.54/15.96 Mbit/s, client->AP 36.11/36.32 Mbit/s; open profile 1/2 clean (second boot incomplete after phase 2); the 10 Mbit/s AP->client floor is met on the clean boots; no same-day Linux AP GT, so ratio gate OPEN; the 30 min AP soak has not been run |

Known limitations: the RTL8189FTV AP throughput profiles have no same-day
Linux AP GT yet (the comparison gate is open, not passed) and the open
profile is 1/2 clean (the WPA2 profile is 2/2); the 30 min AP soak has not
been run.  No vendor driver or hostapd source was changed for this line.
Separately, the access point occasionally does not aggregate the
downlink for the RTL8822BU client (a driver/AP-side behaviour recorded during
the throughput work).  When it happens the downlink sits at 42-45 Mbit/s; the
throughput image still passes its acceptance window, and the number is reported
as measured.

## Throughput

Same-day Linux ground truth on the reference bench (iperf, same AP):
RTL8822BU on 5 GHz **85.67 Mbit/s down / 95.81 up**; RTL8821CU on 2.4 GHz/HT20
**36.09 down / 24.92 up**; RTL8189FTV on 2.4 GHz/HT20 WPA2 **43.1 down / 38.7
up**.  The 90% targets are 77.10/86.23 and 32.48/22.43 for the first two lines.

| Chip | Link / backend | Down | Up | vs target |
|---|---|---|---|---|
| RTL8822BU | 5 GHz, xHCI, libusb | best delivery down **76.4** = 89.2% of GT (the down side was clean; that boot's up window was bench-INVALID; clean 360/360 boots 42.1-45.6 when the AP does not aggregate TID 0) | delivery **28.5-30.4** = 29.7-31.8% of GT | down close (89.2%), up far |
| RTL8821CU | 2.4 GHz/HT20, EHCI, libusb depth4 shared QH + BA | **40.1-41.5** = 111-115% of GT | median **17.1-18.0**, best clean phase **19.6** = 69-79% of GT | down pass, up short |
| RTL8189FTV | 2.4 GHz/HT20, SDIO FullMAC (`rtl8189fs`), WPA2 | **38.83/39.16** = 90.1/90.9% of same-day GT (43.1) | **19.36/18.60** = 48.1-50.0% of GT (38.7), report-only | down passes the 8189 70% gate; up has no hard gate |

The RTL8189FTV line uses its own gate: 2/2 clean boots, 6x30 s TCP, at least
70% of the same-day Linux GT downlink, uplink reported but not gated; its
measurement has 12/12 windows with `stall n=0` and two-end difference under
0.001%.  The GT is one clean Linux boot on the same board/AP/card and is not a
cross-day denominator.

The RTL8189FTV AP profiles reuse that six-window shape with the direction
mapped to the AP role: `tcpdn*` is AP->client and `tcpup*` is client->AP.
The encrypted WPA2 AP profile is 2/2 clean (AP->client 14.54/15.96,
client->AP 36.11/36.32 Mbit/s), while the open AP profile is 1/2 clean; both
are diagnostic profiles and no ratio is claimed until a same-day Linux AP
GT is measured.

The RTL8822BU and RTL8821CU rows use different bands/APs and different same-day
GT denominators, so they are not directly comparable to each other or to the
8189 row.  The RTL8821CU depth1 delivery image
(`rk3568-8821cu-tput`) measures 10.79 Mbit/s up (43.3% of GT) and hits the
KPI-drain fatal in the down+up soak; the RTL8821CU row above is the committed
depth4 shared-QH profile (`rk3568-8821cu-tput-phases-upba`).  A
BA-rearm variant reached 20.32 Mbit/s in one uplink phase, but it hit the
same fatal and is not a deliverable.  The strict 90% uplink target is still
open.

## Supported configurations

One image = one profile = one defconfig under `configs/`.  The generated
table in [`docs/PROFILE-MAP.md`](docs/PROFILE-MAP.md) lists every profile,
its backend, its case and whether it is first-class (in the CI matrix) or
diagnostic.

```sh
./make.rtos list
```

## Quick start

One-command development environment (recommended for a first checkout):

```sh
git clone -b dev https://github.com/KevinACoder/rtos-wifi-stack.git
cd rtos-wifi-stack
./tools/setup-dev.sh
```

The rest of this section is the manual path; [`SETUP.md`](SETUP.md) explains
the repository graph, the branch/pin table, the options and troubleshooting.

Prerequisites:

- `aarch64-none-elf-gcc` toolchain on `PATH`;
- the BSP repository checked out as a sibling of this repository (or `BSP=<dir>`);
- the firmware blob: `tools/fetch-firmware.sh` (the wireless stack and LinuxKPI
  layer are in-tree);
- a station passphrase file for the join/throughput images: `build/sta_psk`
  (mode 0600) or `STA_PSK_FILE=<path>`.  It is a build input and is never
  committed.

```sh
./make.rtos list
./make.rtos image PROFILE=rk3568-8822bu-tput     # build/rtos.bin (+ identity manifest)
./make.rtos check PROFILE=rk3568-8822bu-tput     # full gate + image gates
```

The image is a flat binary loaded at `0xa000000` and entered with `go`.  The
first console line is the image fingerprint: it names the profile and the
configuration hash (`wifi=<profile>+<hash>`), so a transcript always says which
configuration produced the bytes.  Transfer/flash steps are bench-specific and
described in [`docs/BUILD.md`](docs/BUILD.md).

## Host userspace port

The same in-tree wireless stack can also run as a Linux x86_64 or FreeBSD
amd64 userspace process, with its own `cfg80211`/`mac80211`/`rtw88` and libusb
driving an RTL8822BU or RTL8821CU.  The scan path remains available.  In
connect mode the host runs the imported NXP wpa_supplicant STA port, completes
WPA2-PSK association and the four-way handshake, and exposes the station
through a TAP interface so the normal host stack can run DHCP and ping:

```sh
make -C host -j"$(nproc)"
sudo ./build/linux-host/wifi-host --timeout 12
sudo ./build/linux-host/wifi-host --connect --ssid '<ssid>' \
    --psk-file /root/sta_psk --tap uwifi0
```

On FreeBSD 15.1/amd64 the same sources build with
`gmake -C host -j"$(sysctl -n hw.ncpu)"` into
`build/freebsd-host/wifi-host`; the TAP side
uses a transient `/dev/tap` clone instead of `/dev/net/tun`.  The FreeBSD
target's status and remaining validation gates are in
[`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md).

The in-process `wlan0` is not a kernel `net_device` and there is no standard
`iw`/`wpa_supplicant` control interface; the TAP is the kernel-facing data
interface.  See [`host/README.md`](host/README.md) for hardware ownership,
firmware paths, TAP and network-namespace setup, DHCP/ping examples, options
and the current limits.

## Repository layout

```
Kconfig                      configuration tree (the only place values are chosen)
configs/                     one defconfig per profile + the migrated-settings record and profile index
make.rtos                    single entry: list/config/menuconfig/image/check/...
Makefile                     inner build: KPI, GPL, application, link
docs/                        architecture, build, configuration, testing, policy
ports/                       first-party adapters: libusb, netdev, freertos glue, A/B backend
host/                        Linux x86_64 userspace port (see host/README.md)
apps/                        one directory per case; shared station bring-up lives in wifi-join/
tests/host/                  host-side regression (supplicant crypto/4-way, libusb backend)
manifests/                   source pins, the fixed stack feature set, closure allow-lists, firmware hash
linuxkpi/                    maintained BSD LinuxKPI compatibility layer
linuxkpi-gpl/                its 18 GPL used-surface headers (GPL-2.0, see COPYING)
linux-wireless/              in-tree GPL cfg80211/mac80211/rtw88 tree and headers
tools/                       fetch/verify/patch/closure/image gates, generators and checks
external/                    fetched firmware only (gitignored; never committed)
```

## Configuration

`Kconfig` and `configs/*.defconfig` are the only configuration source.  A
compile or link command carrying a `-D` macro is a defect: the generated
`build/config/<profile>/generated/config.h` is force-included, and
`tools/check-no-d.sh` rejects the alternative.  The BSP receives only the few
handshake values it needs (backend, memory geometry, measurement switches).

```sh
./make.rtos menuconfig PROFILE=<profile>   # edit one profile
./make.rtos savedefconfig PROFILE=<profile>
```

See [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) for the symbol groups, the
generated files and the rules for adding a profile or a symbol.

## Testing

| Command | What it covers | Needs |
|---|---|---|
| `./make.rtos check-static` | configuration regeneration, licence boundary, no-D rule, documentation gates, profile map | python3 only |
| `./make.rtos check` | the above plus closure (undefined-symbol allow-list), host tests and the built image's gates | BSP, firmware blobs, toolchain |
| `tools/ci.sh full` | clean-build matrix of the first-class profiles, image gates, reproducibility | the lab |
| bench harness | board measurements | the bench, outside this repository |

The public CI runs `./make.rtos check-static`.  A full build and any board
number are lab-side: the BSP, the firmware blobs and the station passphrase are
not in this repository.  See [`docs/TESTING.md`](docs/TESTING.md).

## License

First-party code is BSD-3-Clause ([`LICENSE`](LICENSE)).  [`LICENSES.md`](LICENSES.md)
lists every unit, the imported components and their licences.  The GPL wireless
stack and driver are tracked under `linux-wireless/`; the resulting image
carries GPL-2.0 obligations.  The tracked GPL files are confined to
`linux-wireless/` and the 18 used-surface headers under `linuxkpi-gpl/`; the
BSD compatibility layer in `linuxkpi/` is not GPL.

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) - layers, the libusb seam contract, both backends
- [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) - userspace mac80211 on FreeBSD: implementation, validation status and remaining gates
- [`docs/BUILD.md`](docs/BUILD.md) - toolchain, in-tree inputs and firmware, building and running an image
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) - Kconfig, defconfigs, generated files, no-D rule
- [`docs/PROFILE-MAP.md`](docs/PROFILE-MAP.md) - generated profile table
- [`docs/TESTING.md`](docs/TESTING.md) - host tests, gates, what only the bench can answer
- [`docs/PATCH-POLICY.md`](docs/PATCH-POLICY.md) - external pins, patch series, verification
- [`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md) - per-layer licence table and gates
- [`docs/DESIGN-RULES.md`](docs/DESIGN-RULES.md) - what this repository deliberately does not do
- [`docs/PINS.md`](docs/PINS.md) - every pin and where it lands
- [`SETUP.md`](SETUP.md) - from-zero environment, repository/branch/pin table, one-command setup
- [`docs/CONSOLE-EVIDENCE.md`](docs/CONSOLE-EVIDENCE.md) - selected console anchors
- [`docs/LOGGING.md`](docs/LOGGING.md) - console line format, levels and the print-site inventory
- [`docs/HISTORY.md`](docs/HISTORY.md) - why the tree has its current shape
- [`docs/ARCHIVE-ARMS.md`](docs/ARCHIVE-ARMS.md) - historical build settings and how they map now

## Contributing

Read [`CONTRIBUTING.md`](CONTRIBUTING.md).  In short: one profile per change,
no `-D` on a command line, no vendor binaries in git, commits prefixed with
`wifi:`, `docs:`, `runs:` or `skills:`.  Tracked GPL is confined to
`linux-wireless/` and `linuxkpi-gpl/`; changes there must state their licence
and provenance.
