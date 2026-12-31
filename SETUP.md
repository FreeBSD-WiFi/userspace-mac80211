# Development environment setup

This is the from-zero guide for building and running the host userspace port.
The GPL wireless core and its nested driver repository, the LinuxKPI layer,
and the vendor supplicant repositories are in the checkout (the wireless and
vendor repositories are submodules); only the firmware blobs and the host's
normal build tools are outside it.

## Quick start

```sh
git clone --recurse-submodules https://github.com/KevinACoder/rtos-wifi-stack.git
cd rtos-wifi-stack
./tools/setup-dev.sh
```

`setup-dev.sh` checks the toolchain and libusb development files, fetches the
pinned rtw88 firmware, and builds both host roles.  On FreeBSD it selects
`gmake`.  The Linux wireless core/driver repositories and the two supplicant
vendor repositories are submodules with their histories;
`--recurse-submodules` checks them out, and an existing checkout can run
`git submodule update --init --recursive`.

### Options

```text
--jobs N            parallel build jobs (default: online CPUs)
--no-build          check the environment and fetch firmware, do not build
--no-fetch          skip the firmware download
--install-deps      apt-get install the Debian/Ubuntu build packages (needs sudo)
-h, --help          help
```

## Prerequisites

### Linux

A C compiler (`gcc` or `cc`), GNU make, `python3`, `pkg-config`, the libusb
development files, and `curl` for the firmware download.  On Debian/Ubuntu:

```sh
sudo apt-get install build-essential pkg-config python3 curl libusb-1.0-0-dev
```

### FreeBSD

A C compiler, `gmake`, `python3`, `pkg-config`, libusb and `curl`.  Use `gmake`
for every make command in this repository.

### TUN/TAP

Station and AP mode need a TUN/TAP device and the privileges to configure it.
Linux uses `/dev/net/tun`; FreeBSD uses a transient `/dev/tap` device.  A scan
or `--init-only` run does not need the TAP.

## Manual path

```sh
tools/fetch-firmware.sh            # two pinned rtw88 blobs
make -C host -j"$(nproc)"          # FreeBSD: gmake -C host -j"$(sysctl -n hw.ncpu)"
make check                         # FreeBSD: gmake check
```

`make -C host` builds both roles: `wifi-host`, `wpa_supplicant`, `wpa_cli` and
`wifi-host-ap`.  `make -C host station` and `make -C host ap` build one role.
On Linux the outputs are `build/linux-host/wifi-host`,
`build/linux-host/wpa_supplicant`, `build/linux-host/wpa_cli` and
`build/linux-host-ap/wifi-host-ap`; on FreeBSD they are under
`build/freebsd-host/` and `build/freebsd-host-ap/`.
The default profiles are `host-sta` and `host-ap`; see
[`docs/CONFIGURATION.md`](docs/CONFIGURATION.md).

## Firmware

```sh
tools/fetch-firmware.sh                 # fetch both chips
tools/fetch-firmware.sh --chip 8822b    # one chip
tools/fetch-firmware.sh --check         # verify an existing tree
```

The blobs land in `external/firmware/rtw88/` and are never committed.  At
runtime the binary finds them from its executable path; `--fw-dir DIR` overrides
the search.

## Run

```sh
sudo ./build/linux-host/wifi-host --init-only
sudo ./build/linux-host/wifi-host --timeout 12

# station: one terminal for the stack server, one for the standard supplicant
sudo ./build/linux-host/wifi-host --serve --tap uwifi0
sudo ./build/linux-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf

sudo ./build/linux-host-ap/wifi-host-ap --open --ssid hostap-test --freq 2432
```

The adapter must not be claimed by a kernel wireless driver.  The full option
reference and TAP setup are in [`host/README.md`](host/README.md).

## Verify

```sh
make check-static      # static gates
make check             # static gates + both builds + all host regressions
tools/fetch-firmware.sh --check
```

Public CI runs `tools/ci.sh host`; `tools/ci.sh full` adds the firmware pin
check.  Board measurements are run outside the repository.  See
[`docs/TESTING.md`](docs/TESTING.md).

## Pins and provenance

The imported Linux stack, both vendor supplicant repositories and the firmware
are recorded in [`docs/PINS.md`](docs/PINS.md) and
[`manifests/pins.md`](manifests/pins.md).  The licence layout is in
[`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md).

## Troubleshooting

- `pkg-config --exists libusb-1.0` fails: install the libusb development
  package, or rerun `setup-dev.sh --install-deps` on Debian/Ubuntu.
- The adapter is not found or cannot be claimed: check that no kernel wireless
  driver owns its Wi-Fi interface, and check permissions for the USB device.
- Firmware is not found: run `tools/fetch-firmware.sh` or pass `--fw-dir`.
- Station/AP mode fails to open the TAP: check `/dev/net/tun` (Linux) or the
  `if_tuntap` driver and `/dev/tap` (FreeBSD), and the process privileges.
- `wpa_supplicant` cannot connect: start `wifi-host --serve` first, check the
  host's `--control-socket`/`--event-socket`/`--eapol-socket` paths match the
  `driver_param` in `wpa_supplicant.conf`, and check the socket permissions
  (the host creates them mode 0600).
- `wpa_cli` cannot connect: check `ctrl_interface` in `wpa_supplicant.conf`,
  the `-i` label, and the `-p` ctrl_iface directory.
- The TAP name is rejected: use a name of at most 15 characters that does not
  already exist.
