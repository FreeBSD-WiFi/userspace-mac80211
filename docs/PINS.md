# Pins

Every external tree this repository builds is fetched at a recorded commit and
verified before use.  Nothing here is committed; the pins are the identity.
[`../SETUP.md`](../SETUP.md) lists the reference repositories and the
one-command helper that checks these pins out from a fresh workspace.

## Fetched by this repository

| Component | Source | Pin | Lands in | Licence |
|---|---|---|---|---|
| Linux wireless stack: `cfg80211`, `mac80211`, `rtw88`, GPL headers | Linux release tree | `b98a1dfd4661670b9e16d9c74da43e0389ef7e62` (v7.3-rc2) | `external/linux/` | GPL-2.0 (rtw88: GPL-2.0 OR BSD-3-Clause) |
| `rtw8822b` firmware | linux-firmware (kernel.org) | sha256 `a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418` | `external/firmware/rtw88/rtw8822b_fw.bin` | vendor redistribution terms |

The BSD LinuxKPI compatibility layer is maintained in this repository under
`linuxkpi/`; its 18 GPL-2.0 used-surface headers are in `linuxkpi-gpl/` with
the licence text in `linuxkpi-gpl/COPYING`.  They are not fetched and have no
external pin.  The initial import came from `freewificam@57a7fb1307bb`, but the
build and the repository no longer depend on freewificam.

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
tools/fetch-linux.sh --check
tools/fetch-firmware.sh --check
tools/check-nxp-hostap.sh
```

The external-tree checks run in `tools/ci.sh full` and in the lab gate; the
licence boundary check (`tools/check-license.sh`) verifies the in-tree
LinuxKPI and its GPL overlay; `check-nxp-hostap.sh` also runs in `make check`
and `check-static` (it needs no external tree).  A tree that does not match
its pin (or the recorded external bytes) fails the check, and the build is
not allowed to proceed on it.
