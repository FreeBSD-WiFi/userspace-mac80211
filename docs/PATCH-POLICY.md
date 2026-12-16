# Patch policy

This repository keeps its own code, the GPL wireless stack/driver and the BSD
LinuxKPI compatibility layer in the tree.  The policy has three parts:
imported GPL source directories are kept verbatim, the LinuxKPI layer is
maintained in-tree, and fetched firmware has a pin verifier.

## The imported GPL wireless tree and fetched firmware

| Tree | Default path | Rule |
|---|---|---|
| GPL wireless stack / driver / GPL headers | `linux-wireless/` | imported from Linux `b98a1dfd4661`; **zero patches**; committed. Includes the in-tree `rtl8189fs` FullMAC driver; first-party GPL helpers for that line live only in `linux-wireless/vendor/rtl8189fs/` and are not part of the imported Linux bytes |
| firmware blob | `external/firmware/` | fetched by URL/hash; never committed |

The imported `linux-wireless/` tree is not edited in place, not even for a
diagnostic; its compiled subset and the 76-header closure are frozen in
`manifests/linux-wireless.sources` and `manifests/linux-wireless-headers.txt`.
When a mechanism can only be observed by changing it, the change is made on a
scratch copy and the finding is recorded as an imported-tree observation, not
as a patch to the GPL source.  First-party overrides belong in
`ports/gpl-shim/` or the KPI layer and are reviewed separately.  A refresh of
the imported tree is its own change with the new provenance pin recorded in
`linux-wireless/README.md`, `docs/PINS.md` and the source manifests.

## The in-tree LinuxKPI layer

| Tree | Default path | Rule |
|---|---|---|
| BSD LinuxKPI compatibility layer | `linuxkpi/` | maintained here; per-file BSD-3/Apache-2.0/MIT; initial import from freewificam `57a7fb13`; no GPL |
| GPL used-surface headers (18) | `linuxkpi-gpl/` | maintained here; GPL-2.0; `COPYING` is the licence text; one of the two tracked GPL directories |

These trees and `linux-wireless/` are tracked, not fetched.  The changes
formerly recorded under `patches/linuxkpi/` are folded into `linuxkpi/`; there
is no patch series to apply.  A change to the LinuxKPI layer is a normal
reviewed commit:

1. Reproduce the problem first; record the observation (which profile, which
   console line, which image hash).
2. Keep the BSD layer free of GPL files and keep GPL text confined to
   `linuxkpi-gpl/`.
3. Update `linuxkpi/README.md` or `linuxkpi-gpl/README.md` and
   `docs/LICENSE-BOUNDARY.md` if the licence inventory changes.
4. `tools/check-license.sh`, `make check`, `./make.rtos check-no-d` and the
   affected profile's build must pass.  A board measurement is separate and is
   recorded outside this repository.
5. A change that only makes a number look better without a recorded mechanism
   is not a patch.

The imported header closure under `linux-wireless/include/` contains the
headers the tracked sources include (76 files, list and count in
`manifests/linux-wireless-headers.txt`); the 18 used-surface headers stay in
`linuxkpi-gpl/`.

## The vendored third-party tree

The NXP `wpa_supplicant-rtos` tree is BSD-3-Clause, so it is the one third-party
source tree this repository commits:

| Tree | Default path | Rule |
|---|---|---|
| NXP wpa_supplicant-rtos (hostapd + wpa_supplicant) | `third-party/wpa_supplicant-rtos` | vendored at `VENDOR`'s commit; the **only** changes are `third-party/wpa_supplicant-rtos/patches/`; `patches/MANIFEST.sha256` records the upstream bytes and `tools/check-nxp-hostap.sh` verifies "upstream + series" |

Rules for this tree:

1. Do not edit the imported files in place.  A change is a new numbered patch
   in `third-party/wpa_supplicant-rtos/patches/`, with the mechanism and the
   failure it prevents in the patch body.
2. `tools/check-nxp-hostap.sh` must pass: it reverse-applies the series in a
   temporary copy and compares every file to `patches/MANIFEST.sha256`.
3. The NXP SDK/mbedtls `port/` directory is not imported; the imported tree is
   built with `CONFIG_WPA_SUPP_CRYPTO=0` and hostap's internal BSD-3 crypto.
   `src/utils/radiotap.c` is upstream dual GPL-2.0/ISC: it is retained for
   upstream fidelity but is not in any build source list.
4. The tree is committed; it is not a pin to fetch.  `VENDOR` is the provenance
   and `LICENSES.md` states its licence.  GPL wireless-stack sources live in
   `linux-wireless/`; tracked GPL is confined to `linux-wireless/` and
   `linuxkpi-gpl/`.

## Pins

- The Linux import provenance and the firmware hashes are in `docs/PINS.md`;
  firmware is checked by `tools/fetch-firmware.sh --check`, while the compiled
  bytes of `linux-wireless/` are the tracked copy itself.  LinuxKPI has no
  external pin: it is maintained in `linuxkpi/` and `linuxkpi-gpl/`.
- The BSP pin (and its CherryUSB pin) belongs to the BSP repository; the image
  build records the values it saw in `build/image-manifest.json`.
- Updating a pin is its own change: read the diff, re-run the checks, rebuild
  the first-class matrix, and state in the commit what moved and why.

## What does not belong in the tree

- GPL sources or GPL headers outside `linux-wireless/` and `linuxkpi-gpl/`;
- firmware blobs in git;
- the station passphrase or any lab credential;
- a patch that only exists to make a number look better without a recorded
  mechanism.

## Upstream CherryUSB

Controller fixes (xHCI/EHCI ports, the libusb adapter extensions) live in the
BSP repository's `patches/` and are proposed upstream from there, not from this
repository.  This repository consumes the BSP as a built library.
