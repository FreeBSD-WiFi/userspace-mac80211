# Building and running

The repository builds host userspace binaries.  The GPL wireless stack, the BSD
LinuxKPI layer and its GPL used-surface headers are in this repository; the two
supplicant sources are independent git repositories recorded as submodules;
only the firmware blobs are fetched.  A clone must initialize the submodules
with `git clone --recurse-submodules` or
`git submodule update --init --recursive`.

## Prerequisites

| Input | Where | Notes |
|---|---|---|
| GPL wireless stack and driver | `linux-wireless/` | tracked; provenance in [`PINS.md`](PINS.md) |
| BSD LinuxKPI layer and GPL used-surface headers | `linuxkpi/`, `linuxkpi-gpl/` | tracked |
| upstream wpa_supplicant 2.12 | `third-party/wpa_supplicant/` | submodule; full hostap history, port and adaptation commits |
| upstream hostapd 2.12 | `third-party/hostapd/` | submodule; full hostap history, port and adaptation commits |
| rtw88 firmware (RTL8822BU, RTL8821CU) | `external/firmware/rtw88/` | fetched by `tools/fetch-firmware.sh`; gitignored |

Host tools: a C compiler, GNU make, `python3`, `pkg-config`, and the
libusb-1.0 development files.  Linux uses `make`; FreeBSD uses `gmake`.  The
TUN/TAP device is needed for station and AP mode.

## Build

```sh
tools/fetch-firmware.sh          # optional until runtime; verifies sha256
make -C host -j"$(nproc)"        # FreeBSD: gmake -C host -j"$(sysctl -n hw.ncpu)"
```

`make -C host` builds both roles.  `make -C host station` builds the station
role's three executables (`wifi-host`, standard `wpa_supplicant` and
`wpa_cli`); `make -C host ap` builds `wifi-host-ap`.  The defaults are the two
profiles:

| Profile | Role | Station/AP option | USB endpoint depth | skb pool |
|---|---|---|---|---|
| `host-sta` | station | `CONFIG_WPA_STA` | 2 | big (128/64/64) |
| `host-ap` | AP | `CONFIG_HOSTAP_AP` | 2 | big (128/64/64) |

The generated configuration is written under
`build/<host-build>/config/<profile>/generated/`:

```text
build/linux-host/config/host-sta/generated/config.mk
build/linux-host/config/host-sta/generated/config.h
build/linux-host/config/host-sta/generated/manifest.json
```

The corresponding AP build directory is `build/linux-host-ap/`; on FreeBSD the
base directories are `build/freebsd-host/` and `build/freebsd-host-ap/`.

Outputs:

```text
build/linux-host/wifi-host
build/linux-host/wpa_supplicant
build/linux-host/wpa_cli
build/linux-host-ap/wifi-host-ap
```

## Run a radio

The kernel must not own the adapter's Wi-Fi interface.  Use the device path
reported by your system; the host binary claims the interface through libusb.
Firmware is searched under `external/firmware/rtw88/` from the executable
path; use `--fw-dir DIR` to override.

```sh
sudo ./build/linux-host/wifi-host --init-only
sudo ./build/linux-host/wifi-host --timeout 12
sudo ./build/linux-host/wifi-host --chip rtl8821cu

# station: the stack server and the standard supplicant process
sudo ./build/linux-host/wifi-host --serve --tap uwifi0
sudo ./build/linux-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf

# AP
sudo ./build/linux-host-ap/wifi-host-ap --open --ssid hostap-test --freq 2432
```

The `wpa_supplicant.conf` network block, TAP setup, DHCP examples, AP mode and
every CLI option are in [`../host/README.md`](../host/README.md).  FreeBSD
specifics are in [`FREEBSD-PORT.md`](FREEBSD-PORT.md).

## Gates and cleaning

```sh
make check-static      # static gates only
make check             # static gates, both host builds and host regressions
make tests             # station link, standard supplicant and host AP runtime regressions
make clean             # remove host objects and the regression binaries
make distclean         # remove build/
```

On FreeBSD use `gmake` for these targets.  `tools/ci.sh static|host|full`
exposes the same tiers for CI; see [`TESTING.md`](TESTING.md).
