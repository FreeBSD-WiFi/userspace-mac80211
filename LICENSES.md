# LICENSES - the licence of every unit this repository builds

> Rule: new first-party files are BSD-3-Clause (the `SPDX-License-Identifier:
> BSD-3-Clause` header).  Imported and external trees keep their own licence.
> The BSD LinuxKPI compatibility layer is maintained in `linuxkpi/`; its 18
> GPL-2.0 used-surface headers are the one tracked GPL exception, in
> `linuxkpi-gpl/` (GPL text in `linuxkpi-gpl/COPYING`).  The GPL wireless stack
> and driver are fetched from a pin into `external/` (gitignored) and are linked
> into the final image but not redistributed by this repository.
>
> This file is provenance and boundary documentation, not legal advice.  The
> licence of the final image depends on the components a user chooses to link;
> that decision is the user's.

## First party (committed here)

| Unit | Path | Licence |
|---|---|---|
| libusb backend and class hook | `ports/libusb/` | BSD-3-Clause |
| LinuxKPI face overlay | `ports/linuxkpi-overlay/`, `ports/gpl-shim/` | BSD-3-Clause |
| OS glue | `ports/freertos/` | BSD-3-Clause |
| netdev-to-lwIP egress | `ports/netdev/` | BSD-3-Clause |
| direct CherryUSB adapter (A/B backend) | `ports/usb-cherryusb/` | BSD-3-Clause |
| cases (probe / scan / full scan / join / throughput) | `apps/` | BSD-3-Clause |
| host-side regression | `tests/host/` | BSD-3-Clause |
| build entry, generators and gates | `Makefile`, `make.rtos`, `Kconfig`, `configs/`, `tools/` | BSD-3-Clause |
| documentation | `docs/`, `README.md`, `README_zh.md` | CC-BY-4.0 for prose, BSD-3-Clause for code samples |

## Maintained in-tree third-party / compatibility code

| Unit | Path | Licence |
|---|---|---|
| BSD LinuxKPI compatibility layer | `linuxkpi/` | BSD-3-Clause / Apache-2.0 / MIT per file SPDX |
| GPL used-surface header overlay (18 headers) | `linuxkpi-gpl/` | GPL-2.0 (see `linuxkpi-gpl/COPYING`) |

## Vendored, committed

| Unit | Path | Licence |
|---|---|---|
| Kconfiglib 14.1.0 + menuconfig | `tools/kconfig/` | ISC (see `tools/kconfig/LICENSE.txt`; provenance in `tools/kconfig/VENDOR`) |
| NXP wpa_supplicant-rtos (hostapd AP MLME + wpa_supplicant STA) | `third-party/wpa_supplicant-rtos/` | BSD-3-Clause (see `third-party/wpa_supplicant-rtos/LICENSE` and `VENDOR`) |

The NXP tree is imported without its NXP SDK/mbedtls `port/` directory and is
changed only by `third-party/wpa_supplicant-rtos/patches/`; its
`patches/MANIFEST.sha256` records the upstream bytes.  One upstream file,
`src/utils/radiotap.c`, is dual-licensed GPL-2.0/ISC by its own header; it is
retained for upstream fidelity and is **not compiled** by any image.  The image
links the GPL wireless stack from `external/` (fetched, never committed), so
the final image still carries GPL obligations as described in
`docs/LICENSE-BOUNDARY.md`.

## Fetched, never committed (`external/`, `git ls-files external` must stay empty)

| Unit | Source | Pin | Licence |
|---|---|---|---|
| Linux wireless stack: cfg80211 + mac80211 | Linux release tree | `b98a1dfd4661` (v7.3-rc2) | GPL-2.0 |
| rtw88 driver | same tree | `b98a1dfd4661` | GPL-2.0 OR BSD-3-Clause |
| GPL headers used by the face | same tree | `b98a1dfd4661` | GPL-2.0 |
| RTL8822B firmware blob | linux-firmware (kernel.org) | sha256 `a72da690…` | vendor redistribution terms |

## Referenced, not committed

| Unit | Where | Licence |
|---|---|---|
| CherryUSB | BSP repository, upstream pin `8de1d6a6` plus the BSP's patches | Apache-2.0 |
| BSP platform layer | BSP repository | Apache-2.0 / imported BSD-3 files per file SPDX |

## Boundary rules enforced by `tools/check-license.sh`

1. `external/` is never tracked.
2. Tracked GPL is confined to `linuxkpi-gpl/`; no other tracked file declares a
   GPL SPDX licence or a GPL source/header path.
3. The in-tree BSD LinuxKPI tree (`linuxkpi/`) contains no GPL file.
4. The BSP source tree does not reference this repository's sources.
5. The recorded pins are checked (`tools/fetch-*.sh --check`).

The GPL wireless stack, driver and remaining GPL headers are only ever
materialized by their pin scripts.  The only GPL history in this repository is
the used-surface overlay under `linuxkpi-gpl/`; see `docs/LICENSE-BOUNDARY.md`
for the per-layer table and `docs/PATCH-POLICY.md` for the maintenance rules.
