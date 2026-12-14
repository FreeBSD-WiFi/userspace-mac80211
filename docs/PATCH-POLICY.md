# Patch policy

This repository keeps its own code in the tree and everything GPL outside it.
The policy has three parts: external trees are read-only, first-party
adaptations are recorded patch series, and every pin has a verifier.

## The external trees

| Tree | Default path | Rule |
|---|---|---|
| GPL wireless stack / driver / GPL headers | `external/linux` | fetched at the Linux pin; **zero patches**; never committed |
| BSD LinuxKPI compatibility layer | `external/linuxkpi` | fetched at the compatibility-layer pin, then this repository's recorded series under `patches/linuxkpi/` is applied; never committed |
| GPL used-surface header overlay | `external/linuxkpi-gpl` | fetched with that layer; never committed |
| firmware blob | `external/firmware/` | fetched by URL/hash; never committed |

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
   and `LICENSES.md` states its licence.  GPL sources still live only in
   `external/`.

The GPL tree is not edited, not even for a diagnostic.  When a mechanism can
only be observed by changing it, the change is made on a scratch copy and the
finding is recorded as an external-tree observation, not as a patch to the GPL
source.  The BSD tree may be patched because its licence permits it, but the
patch is a recorded series applied by a script, not an in-place edit.

## The recorded series

`patches/linuxkpi/` holds one patch per change, with a README that explains
each.  The series is applied by:

```sh
tools/apply-linuxkpi-patches.sh          # apply (idempotent)
tools/apply-linuxkpi-patches.sh --check  # verify the tree is exactly pin + series
```

Rules for adding a patch:

1. Reproduce the problem first; record the observation (which profile, which
   console line, which image hash).
2. Edit the extracted tree only as a scratch copy; export the diff with a
   descriptive filename `NNNN-<area>-<why>.patch`.
3. The patch body explains the mechanism and the failure it prevents, not just
   the change.
4. `tools/apply-linuxkpi-patches.sh --check` must pass on a clean extraction.
5. `make check`, `./make.rtos check-no-d` and the affected profile's build must
   pass.  A board measurement is separate and is recorded outside this
   repository.
6. Update the patch README and `docs/PINS.md` if the compatibility-layer pin changes.

A change to the external tree that is not in the series is a broken tree; the
verifier fails and the build stops.

## Pins

- The Linux pin, the compatibility-layer pin and the firmware hash are in `docs/PINS.md` and
  are checked by `tools/fetch-*.sh --check`.
- The BSP pin (and its CherryUSB pin) belongs to the BSP repository; the image
  build records the values it saw in `build/image-manifest.json`.
- Updating a pin is its own change: read the diff, re-run the checks, rebuild
  the first-class matrix, and state in the commit what moved and why.

## What does not belong in either tree

- GPL sources or GPL headers in this repository;
- firmware blobs in git;
- the station passphrase or any lab credential;
- a patch that only exists to make a number look better without a recorded
  mechanism.

## Upstream CherryUSB

Controller fixes (xHCI/EHCI ports, the libusb adapter extensions) live in the
BSP repository's `patches/` and are proposed upstream from there, not from this
repository.  This repository consumes the BSP as a built library.
