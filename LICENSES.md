# LICENSES - the licence of every unit this repository builds

> Rule: new first-party files are BSD-3-Clause (the
> `SPDX-License-Identifier: BSD-3-Clause` header).  Imported and vendored
> components keep their own licence.  The BSD LinuxKPI compatibility layer is
> maintained in `linuxkpi/`; its 18 GPL-2.0 used-surface headers are in
> `linuxkpi-gpl/` (GPL text in `linuxkpi-gpl/COPYING`).  The GPL wireless stack
> and driver are tracked in the `linux-wireless` submodule and its nested
> `drivers` submodule.  The project GPL-2.0 text is `linuxkpi-gpl/COPYING`;
> the wireless submodules carry no separate `COPYING`.
>
> This file is provenance and boundary documentation, not legal advice.  The
> `wifi-host` and `wifi-host-ap` binaries link the GPL wireless stack and
> therefore carry GPL-2.0 obligations; `wpa_supplicant` and `wpa_cli` link the
> BSD-3-Clause supplicant tree and the first-party port code, not the GPL
> wireless stack.
> See `docs/LICENSE-BOUNDARY.md`.

## First party (committed here)

| Unit | Path | Licence |
|---|---|---|
| host entry points, TAP bridge, libusb backend, station link server, platform tick/log | `host/` | BSD-3-Clause |
| POSIX OSAL and type compatibility header | `ports/posix/` | BSD-3-Clause |
| mac80211 netdev to TAP bridge seam | `ports/netdev/` | BSD-3-Clause |
| station port layer (driver glue, l2_packet backend, Unix-socket client) | `ports/wpa_lkpi/` | BSD-3-Clause |
| AP port layer (in-process driver, runtime) | `ports/hostap/` | BSD-3-Clause |
| GPL-build shims | `ports/gpl-shim/` | BSD-3-Clause |
| host regressions | `tests/host/sta-link/`, `tests/host/wpa-standard/`, `tests/host/hostap-runtime/` | BSD-3-Clause |
| build entry, profile generator and gates | `Makefile`, `Kconfig`, `configs/`, `tools/` | BSD-3-Clause |
| documentation | `README.md`, `README_zh.md`, `docs/` | CC-BY-4.0 for prose, BSD-3-Clause for code samples |

## Maintained in-tree third-party / compatibility code

| Unit | Path | Licence |
|---|---|---|
| BSD LinuxKPI compatibility layer | `linuxkpi/` | BSD-3-Clause / Apache-2.0 / MIT per file SPDX |
| GPL used-surface header overlay (18 headers) | `linuxkpi-gpl/` | GPL-2.0 (see `linuxkpi-gpl/COPYING`) |

## Vendored, submodules

| Unit | Path | Licence |
|---|---|---|
| Kconfiglib 14.1.0 + menuconfig | `tools/kconfig/` | ISC (see `tools/kconfig/LICENSE.txt`; provenance in `tools/kconfig/VENDOR`) |
| Linux wireless core: `cfg80211` + `mac80211`, 2 lib helpers, GPL header closure | `linux-wireless/` | GPL-2.0 (provenance in `docs/PINS.md`) |
| `rtw88` driver (nested submodule) | `linux-wireless/drivers/` | GPL-2.0 OR BSD-3-Clause per file (provenance in `docs/PINS.md`) |
| upstream wpa_supplicant 2.12 (FreeBSD ports `security/wpa_supplicant` 2.12_2 source; station role, including `wpa_cli`) | `third-party/wpa_supplicant/` | BSD-3-Clause (see `COPYING` and `VENDOR`; one dual GPL-2.0/ISC file retained, not built) |
| upstream hostapd 2.12 (FreeBSD ports `net/hostapd` 2.12_3 source; AP role) | `third-party/hostapd/` | BSD-3-Clause (see `COPYING` and `VENDOR`; one dual GPL-2.0/ISC file retained, not built) |

The two vendor repositories and the Linux wireless repositories are independent
git repositories checked out as submodules.  The vendor repositories retain
the complete upstream hostap history to `hostap_2_12`, then commits for the
FreeBSD port patches and this repository's adaptation (one driver-row commit
for wpa_supplicant; driver-row and hardware-feature commits for hostapd).
Each retains the upstream dual GPL-2.0/ISC `src/utils/radiotap.c` for fidelity;
it is **not compiled** by any build.  The final host binaries link the GPL
wireless core and load the driver shared objects, so they carry GPL-2.0
obligations as described in `docs/LICENSE-BOUNDARY.md`.

## Fetched, never committed (`external/`, `git ls-files external` must stay empty)

| Unit | Source | Pin | Licence |
|---|---|---|---|
| RTL8822B firmware blob | linux-firmware (kernel.org) | sha256 `a72da690…` | vendor redistribution terms |
| RTL8821C firmware blob | linux-firmware (kernel.org) | sha256 `2ef409bc…` | vendor redistribution terms |

## Boundary rules enforced by `tools/check-license.sh`

1. `external/` is never tracked.
2. Tracked GPL is confined to `linuxkpi-gpl/` and the `linux-wireless`
   submodules; no other tracked file declares a GPL SPDX licence or a GPL
   source/header path.
3. The in-tree BSD LinuxKPI tree (`linuxkpi/`) contains no GPL file.
4. `linuxkpi-gpl/` carries the 18 used-surface headers and the project's
   `COPYING`; the `linux-wireless` submodule and its nested drivers submodule
   are present with the 76-header closure.

The two vendor supplicant repositories are checked separately by
`tools/check-wpa-supplicant.sh` and `tools/check-hostapd.sh`; firmware hashes
are checked by `tools/fetch-firmware.sh --check`.  See
`docs/LICENSE-BOUNDARY.md` for the per-layer table and `docs/PATCH-POLICY.md`
for the maintenance rules.
