# Pins

Every imported or fetched component this repository builds is recorded with a
provenance pin.  The GPL wireless stack is committed in-tree under
`linux-wireless/`; only firmware is fetched.  [`../SETUP.md`](../SETUP.md)
lists the reference repositories and the one-command helper.

## Imported, committed

| Component | Source | Pin | Lands in | Licence |
|---|---|---|---|---|
| Linux wireless stack: `cfg80211`, `mac80211`, `rtw88`, `rtl8189fs`, 2 lib helpers, 76-header closure | Linux release tree | `b98a1dfd4661670b9e16d9c74da43e0389ef7e62` (v7.3-rc2) | `linux-wireless/` | GPL-2.0 (rtw88: GPL-2.0 OR BSD-3-Clause); first-party GPL helpers for the 8189 line live in `linux-wireless/vendor/rtl8189fs/` |

## Fetched by this repository

| Component | Source | Pin | Lands in | Licence |
|---|---|---|---|---|
| `rtw8822b` firmware | linux-firmware (kernel.org) | sha256 `a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418` | `external/firmware/rtw88/rtw8822b_fw.bin` | vendor redistribution terms |
| `rtw8821c` firmware | linux-firmware (kernel.org) | sha256 `2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0` | `external/firmware/rtw88/rtw8821c_fw.bin` | vendor redistribution terms |

The BSD LinuxKPI compatibility layer is maintained in this repository under
`linuxkpi/`; its 18 GPL-2.0 used-surface headers are in `linuxkpi-gpl/` with
the licence text in `linuxkpi-gpl/COPYING`.  The GPL wireless tree is tracked
in `linux-wireless/` with its GPL text in `linux-wireless/COPYING`.  Neither
is fetched.  The LinuxKPI initial import came from `freewificam@57a7fb1307bb`;
the build and repository no longer depend on freewificam or on a Linux kernel
source tree.

The source pins are also recorded in `manifests/pins.md`; the per-file
firmware hash is in `manifests/firmware.sha256`.

## Vendored, committed

| Component | Version | Pin | Path | Licence |
|---|---|---|---|---|
| Kconfiglib + menuconfig | 14.1.0 | `0534e997eacb94bae1df6c9a7dd4a9a6cbf1cecf` (zephyrproject-rtos/zephyr) | `tools/kconfig/` | ISC |
| NXP wpa_supplicant-rtos (hostapd AP MLME + wpa_supplicant STA) | `release/25.06.00` | `c21bbad35c072d53cec51f268029109893846a14` | `third-party/wpa_supplicant-rtos/` | BSD-3-Clause (one upstream dual GPL-2.0/ISC file retained, not built; see `LICENSES.md`) |

The NXP tree is imported without its NXP SDK/mbedtls `port/` directory and is
changed only by `third-party/wpa_supplicant-rtos/patches/`; `VENDOR` records the
provenance and `patches/MANIFEST.sha256` records the upstream bytes.

## Referenced, owned by the BSP repository

| Component | Pin owner | Notes |
|---|---|---|
| CherryUSB | BSP repository `PIN` (`8de1d6a62735cb9e830162a7a019993a3602a6d1`, 1.6.1) plus the BSP's patch series | the controller ports and the libusb adapter extension live there |
| BSP platform layer | BSP repository `PIN` | the board glue, FreeRTOS configuration and lwIP build |

The image builder records the BSP values it saw (CherryUSB pin, lwIP pin,
platform import pin) in `build/image-manifest.json`, so an image's identity
never depends on remembering which BSP checkout was next to it.

## Verification

```sh
tools/fetch-firmware.sh --check
tools/check-nxp-hostap.sh
```

The firmware pin check runs in `tools/ci.sh full` and in the lab gate; the
licence boundary check (`tools/check-license.sh`) verifies the in-tree
`linuxkpi/`, `linuxkpi-gpl/` and `linux-wireless/` trees; `check-nxp-hostap.sh`
also runs in `make check` and `check-static` (neither needs an external source
tree; the toolchain/BSP/firmware still do for a full build).  A fetched tree
that does not match its recorded hash fails the check, and the build is not
allowed to proceed on it.
