# Pins

Every imported, vendored or fetched component this repository builds is
recorded with a provenance pin.  The GPL wireless core and its nested driver
repository, and the two supplicant sources, are independent git repositories
recorded as submodules; only the firmware blobs are fetched.

## Linux wireless submodules

| Component | Upstream source | Submodule repository | Pin | Path | Licence |
|---|---|---|---|---|---|
| Linux wireless core: `cfg80211`, `mac80211`, 2 lib helpers, 76-header closure | Linux mainline `v7.3-rc2` (`df2908090cda368b01ff43709f51890076c56157`) | `git@github.com:FreeBSD-WiFi/linux-wireless.git` | `e0905b625fd8df40c2604d0fb223d3a1ae288c5e` (nested `drivers` gitlink at `0ba4104b2740b4d197e0088248b1ef2534537467`) | `linux-wireless/` | GPL-2.0 |
| rtw88 driver (nested) | Linux mainline `v7.3-rc2` (`df2908090cda368b01ff43709f51890076c56157`) | `git@github.com:FreeBSD-WiFi/linux-wireless-drivers.git` | `0ba4104b2740b4d197e0088248b1ef2534537467` | `linux-wireless/drivers/` | GPL-2.0 OR BSD-3-Clause |

The filtered upstream baseline is Linux `v7.3-rc2`; the filtered base tags in
the two repositories are `v7.3-rc2` (`196e79585` in the core repository and
`c9e1043` in the driver repository).  The submodules do not use clang-format.
The core repository adds the host README and the nested driver gitlink; the
driver repository adds the recorded host-port delta below.  Refreshes track
mainline tags and regenerate the filtered histories as described in
[`FILTER-LINUX-WIRELESS.md`](FILTER-LINUX-WIRELESS.md).

The nested driver repository has one recorded functional host-port delta from
this base pin: the rtw88 USB TX aggregation buffer is 40 KiB instead of
upstream's 20 KiB.  The file, mechanism and bench result are recorded in
[`linux-wireless/README.md`](../linux-wireless/README.md); the base pin above
is unchanged.

## Maintained in-tree

The BSD LinuxKPI compatibility layer is maintained under `linuxkpi/`; its 18
GPL-2.0 used-surface headers are in `linuxkpi-gpl/` with the licence text in
`linuxkpi-gpl/COPYING`.  That is also the project's GPL-2.0 text used for the
wireless submodules.  Neither is fetched.  The LinuxKPI initial import came
from `freewificam@57a7fb1307bb`; the build does not depend on that reference
tree or on a Linux kernel source tree.

## Vendored, checked out as submodules

| Component | Version | Pin | Path | Licence |
|---|---|---|---|---|
| Kconfiglib + menuconfig | 14.1.0 | `0534e997eacb94bae1df6c9a7dd4a9a6cbf1cecf` (zephyrproject-rtos/zephyr) | `tools/kconfig/` | ISC |
| upstream wpa_supplicant 2.12 (FreeBSD ports `security/wpa_supplicant` 2.12_2 source; station role) | 2.12_2 | upstream tag `hostap_2_12` (`831364bf02710ad09c2f27d3efa92abeeb5634c0`), FreeBSD port tarball sha256 `08e23937e16d0155e55cab2b51f51fbe10d80a1aa91c4e15442645059b737ef6` and nine port commits; submodule gitlink in this repository | `third-party/wpa_supplicant/` | BSD-3-Clause (one upstream dual GPL-2.0/ISC file retained, not built) |
| upstream hostapd 2.12 (FreeBSD ports `net/hostapd` 2.12_3 source; AP role) | 2.12_3 | upstream tag `hostap_2_12` (`831364bf02710ad09c2f27d3efa92abeeb5634c0`), FreeBSD port tarball sha256 `f43502561c28ba47ab77e18e1a973d07361c68cc8b14178e619bd5796b70eabd` and five port commits; submodule gitlink in this repository | `third-party/hostapd/` | BSD-3-Clause (one upstream dual GPL-2.0/ISC file retained, not built) |

Each repository's `VENDOR` records the upstream tag and commit and the FreeBSD
port source.  The complete upstream hostap history, the port-patch commits and
the local adaptation commits are in the vendor repository itself; the exact pin
used by a build is the submodule gitlink recorded here.  The wpa_supplicant
repository has one local driver-row commit; the hostapd repository has two
(driver row and hardware-feature path).  The vendor repositories are
`FreeBSD-WiFi/wpa_supplicant` and `FreeBSD-WiFi/hostapd`, checked out on branch
`main` at the SSH remotes in `.gitmodules`.

## Fetched by this repository

| Component | Source | Pin | Lands in | Licence |
|---|---|---|---|---|
| `rtw8822b` firmware | linux-firmware (kernel.org) | sha256 `a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418` | `external/firmware/rtw88/rtw8822b_fw.bin` | vendor redistribution terms |
| `rtw8821c` firmware | linux-firmware (kernel.org) | sha256 `2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0` | `external/firmware/rtw88/rtw8821c_fw.bin` | vendor redistribution terms |

The per-file firmware hash list is `manifests/firmware.sha256`.  The source
pins are also summarised in `manifests/pins.md`.

## Verification

```sh
tools/fetch-firmware.sh --check
tools/check-hostapd.sh
tools/check-wpa-supplicant.sh
```

The firmware check runs in `tools/ci.sh full`; the two vendor-repository
checks and the licence boundary check run in `make check-static`.  The
licence boundary check verifies that the wireless core and nested driver
submodules are present and that the header closure is complete.  The vendor
submodule checks verify their pins and required history.  Initialize all
submodules with `git submodule update --init --recursive`.
