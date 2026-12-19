# LICENSES - the licence of every unit this repository builds

> Rule: new first-party files are BSD-3-Clause (the `SPDX-License-Identifier:
> BSD-3-Clause` header).  Imported and fetched components keep their own licence.
> The BSD LinuxKPI compatibility layer is maintained in `linuxkpi/`; its 18
> GPL-2.0 used-surface headers are in `linuxkpi-gpl/` (GPL text in
> `linuxkpi-gpl/COPYING`).  The GPL wireless stack and driver are maintained
> in-tree under `linux-wireless/` (GPL text in `linux-wireless/COPYING`); the
> build no longer depends on a Linux kernel source tree.  Those two directories
> are the only tracked GPL locations.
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
| SDIO LinuxKPI adapter (BSP generic SDIO API) | `ports/sdio/` | BSD-3-Clause |
| RTL8189FTV driver feature face (`driver_config.h`) | `ports/rtl8189fs/` | BSD-3-Clause |
| direct CherryUSB adapter (A/B backend) | `ports/usb-cherryusb/` | BSD-3-Clause |
| POSIX OS facade (CMSIS-RTOS2 on pthreads) | `ports/posix/` | BSD-3-Clause |
| Linux x86_64 userspace port (build, host app, libusb backend) | `host/` | BSD-3-Clause |
| cases (probe / scan / full scan / join / throughput / AP / 8189 station and AP) | `apps/` | BSD-3-Clause |
| host-side regression | `tests/host/` | BSD-3-Clause |
| build entry, generators and gates | `Makefile`, `make.rtos`, `Kconfig`, `configs/`, `tools/` | BSD-3-Clause |
| documentation | `docs/`, `README.md`, `README_zh.md` | CC-BY-4.0 for prose, BSD-3-Clause for code samples |

## Maintained in-tree third-party / compatibility code

| Unit | Path | Licence |
|---|---|---|
| BSD LinuxKPI compatibility layer | `linuxkpi/` | BSD-3-Clause / Apache-2.0 / MIT per file SPDX |
| GPL used-surface header overlay (18 headers) | `linuxkpi-gpl/` | GPL-2.0 (see `linuxkpi-gpl/COPYING`) |
| GPL wireless stack: cfg80211 + mac80211, rtw88, rtl8189fs, 2 lib helpers, GPL headers | `linux-wireless/` | GPL-2.0 (rtw88: GPL-2.0 OR BSD-3-Clause); see `linux-wireless/COPYING` |
| 8189 first-party GPL helper (group-key privacy fixup, diagnostic accessors) | `linux-wireless/vendor/rtl8189fs/` | GPL-2.0-only (it includes the GPL driver headers; see `linux-wireless/vendor/rtl8189fs/README.md`) |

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
links the in-tree GPL wireless stack from `linux-wireless/`, so the final image
carries GPL obligations as described in
`docs/LICENSE-BOUNDARY.md`.

The Linux userspace binary built from `host/` likewise links the GPL-2.0
`cfg80211`/`mac80211` stack, the GPL-2.0-or-BSD-3-Clause rtw88 driver from
`linux-wireless/`, and (in connect mode) the BSD-3-Clause NXP
`wpa_supplicant-rtos` station tree.  Its first-party host/OS sources are
BSD-3-Clause, but a distributed binary of it carries the GPL-2.0 obligations
of the linked stack.

## Fetched, never committed (`external/`, `git ls-files external` must stay empty)

| Unit | Source | Pin | Licence |
|---|---|---|---|
| RTL8822B firmware blob | linux-firmware (kernel.org) | sha256 `a72da690…` | vendor redistribution terms |
| RTL8821C firmware blob | linux-firmware (kernel.org) | sha256 `2ef409bc…` | vendor redistribution terms |

## Referenced, not committed

| Unit | Where | Licence |
|---|---|---|
| CherryUSB | BSP repository, upstream pin `8de1d6a6` plus the BSP's patches | Apache-2.0 |
| BSP platform layer | BSP repository | Apache-2.0 / imported BSD-3 files per file SPDX |

## Boundary rules enforced by `tools/check-license.sh`

1. `external/` is never tracked.
2. Tracked GPL is confined to `linuxkpi-gpl/` and `linux-wireless/`; no other
   tracked file declares a GPL SPDX licence or a GPL source/header path.
3. The in-tree BSD LinuxKPI tree (`linuxkpi/`) contains no GPL file.
4. The BSP source tree does not reference this repository's sources.
5. The recorded pins are checked (`tools/fetch-*.sh --check`).

The GPL wireless stack, drivers (`rtw88` and the in-tree `rtl8189fs`) and
headers are tracked in `linux-wireless/` (provenance Linux `b98a1dfd4661`); the
used-surface overlay is in `linuxkpi-gpl/`, and the first-party GPL helper for
the 8189 line is in `linux-wireless/vendor/rtl8189fs/`.  See
`docs/LICENSE-BOUNDARY.md` for the per-layer table and `docs/PATCH-POLICY.md`
for the maintenance rules.
