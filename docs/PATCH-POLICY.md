# Patch policy

This repository keeps its own code, the GPL wireless stack/driver and the BSD
LinuxKPI compatibility layer in the tree.  The policy has three parts:
imported GPL source directories are kept verbatim except for explicitly
recorded host-port deltas, the LinuxKPI layer is maintained in-tree, and
fetched firmware has a pin verifier.

## The imported GPL wireless tree and fetched firmware

| Tree | Default path | Rule |
|---|---|---|
| GPL wireless stack / driver / GPL headers | `linux-wireless/` | imported from Linux `b98a1dfd4661`; **verbatim except recorded host-port deltas**; committed |
| firmware blob | `external/firmware/` | fetched by URL/hash; never committed |

The imported `linux-wireless/` tree is not edited in place for diagnostics or
unapproved changes.  A host-port delta requires explicit owner approval and
must be minimal, state its mechanism and bench result, and be recorded in
`linux-wireless/README.md` with its base and local values.  The current import
has one such delta:

| File | Symbol | Base import | Local value | Recorded mechanism |
|---|---|---|---|---|
| `linux-wireless/drivers/net/wireless/realtek/rtw88/usb.h` | `RTW_USB_MAX_XMITBUF_SZ` | `(1024 * 20)` | `(1024 * 40)` | Host mac80211 A-MSDUs are multi-kilobyte frames; a 40 KiB buffer lets the RTL8822B three-descriptor USB aggregator carry three maximum-size A-MSDUs per URB.  The per-chip descriptor limit is unchanged. |

The RTL8822B per-chip `usb_tx_agg_desc_num` is not a host tuning knob: HalMAC
parses at most three descriptors per bulk transfer and the driver already uses
that value.

Its compiled subsets are frozen in `manifests/linux-wireless.sources`,
`manifests/rtw88-8822b.sources`, `manifests/rtw88-8821c.sources` and the
76-header closure in `manifests/linux-wireless-headers.txt`.  A refresh of the
imported tree is its own change with the new provenance pin recorded in
`linux-wireless/README.md`, `docs/PINS.md` and the source manifests, and must
re-evaluate every recorded host-port delta.

## The in-tree LinuxKPI layer

| Tree | Default path | Rule |
|---|---|---|
| BSD LinuxKPI compatibility layer | `linuxkpi/` | maintained here; per-file BSD-3/Apache-2.0/MIT; no GPL |
| GPL used-surface headers (18) | `linuxkpi-gpl/` | maintained here; GPL-2.0; `COPYING` is the licence text; one of the two tracked GPL directories |

Changes to the LinuxKPI layer are normal reviewed commits:

1. Reproduce the problem and record the observation.
2. Keep the BSD layer free of GPL files and keep GPL text confined to
   `linuxkpi-gpl/`.
3. Update `linuxkpi/README.md` or `linuxkpi-gpl/README.md` and
   `docs/LICENSE-BOUNDARY.md` if the licence inventory changes.
4. Run `make check` and the affected profile's host build.
5. A change that only makes a number look better without a recorded mechanism
   is not a patch.

## The vendored third-party trees

Two BSD-3-Clause vendor source trees are committed, one for each host role.

| Tree | Default path | Rule |
|---|---|---|
| upstream wpa_supplicant 2.12, FreeBSD ports `security/wpa_supplicant` 2.12_2 source (station role only) | `third-party/wpa_supplicant` | the port distfile plus the port's nine `files/patch-*` are the import; the **only** changes after that are `third-party/wpa_supplicant/patches/`; `patches/MANIFEST.sha256` records the port-patched bytes and `tools/check-wpa-supplicant.sh` verifies "port source + local series" |
| upstream hostapd 2.12, FreeBSD ports `net/hostapd` 2.12_3 source (AP role only) | `third-party/hostapd` | the port distfile plus the port's five `files/patch-*` are the import; the **only** changes after that are `third-party/hostapd/patches/`; `patches/MANIFEST.sha256` records the port-patched bytes and `tools/check-hostapd.sh` verifies "port source + local series" |

Rules for both trees:

1. Do not edit the imported files in place.  A change is a new numbered patch
   under that tree's `patches/`, with the mechanism and the failure it prevents
   in the patch body.  The wpa_supplicant local series registers the host station
   driver row (`lkpi`); the hostapd local series registers the host AP driver
   and keeps hostapd's hardware-feature path for it.
2. `tools/check-hostapd.sh` and `tools/check-wpa-supplicant.sh` must pass: each
   reverse-applies its tree's series in a temporary copy and compares every file
   to that tree's `patches/MANIFEST.sha256`.
3. Both trees are built with hostap's internal BSD-3 crypto and no OpenSSL/TLS
   engine.  Both retain an upstream dual GPL-2.0/ISC `src/utils/radiotap.c`
   for fidelity; neither is in any build source list.
4. The trees are committed; they are not pins to fetch.  Each `VENDOR` is the
   provenance and `LICENSES.md` states its licence.  GPL wireless-stack sources
   live in `linux-wireless/`; tracked GPL is confined to `linux-wireless/` and
   `linuxkpi-gpl/`.

## Pins

- Linux wireless provenance and the firmware hashes are in `docs/PINS.md`;
  firmware is checked by `tools/fetch-firmware.sh --check`.
- LinuxKPI has no external pin: it is maintained in `linuxkpi/` and
  `linuxkpi-gpl/`.
- The vendored supplicant trees carry their distfile, port-patch and local
  series hashes in `VENDOR` and `patches/`.

## What does not belong in the tree

- GPL-only sources or GPL headers outside `linux-wireless/` and
  `linuxkpi-gpl/` (the two upstream dual GPL-2.0/ISC radiotap parsers stay for
  fidelity and never enter a build);
- an unrecorded or unapproved edit to an imported tree;
- firmware blobs in git;
- station or AP passphrases and any lab credential;
- a patch that only exists to make a number look better without a recorded
  mechanism.
