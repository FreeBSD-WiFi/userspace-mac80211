# Patch policy

This repository keeps its own code and the BSD LinuxKPI compatibility layer in
the tree, and tracks the GPL wireless core and drivers as history submodules.
The policy has three parts: the imported wireless repositories are kept
upstream-identical except for explicitly recorded host-port deltas, the
LinuxKPI layer is maintained in-tree, and fetched firmware has a pin verifier.
No clang-format pass is applied to the imported sources.

## The imported GPL wireless tree and fetched firmware

| Tree | Default path | Rule |
|---|---|---|
| GPL wireless core / driver | `linux-wireless/` and nested `drivers/` | submodule histories filtered from Linux mainline v7.3-rc2 (`df2908090cda`); **upstream-identical except the recorded driver host-port delta** |
| firmware blob | `external/firmware/` | fetched by URL/hash; never committed |

The imported `linux-wireless` submodule and its nested `drivers` submodule are
not edited in place for diagnostics or unapproved changes.  A host-port delta
requires explicit owner approval, must be minimal, state its mechanism and
bench result, and must be recorded in `linux-wireless/README.md` with its base
and local values.  The core is upstream-identical; the current driver import
has one such functional delta:

| File | Symbol | Base import | Local value | Recorded mechanism |
|---|---|---|---|---|
| `linux-wireless/drivers/net/wireless/realtek/rtw88/usb.h` | `RTW_USB_MAX_XMITBUF_SZ` | `(1024 * 20)` | `(1024 * 40)` | Host mac80211 A-MSDUs are multi-kilobyte frames; a 40 KiB buffer lets the RTL8822B three-descriptor USB aggregator carry three maximum-size A-MSDUs per URB.  The per-chip descriptor limit is unchanged. |

The RTL8822B per-chip `usb_tx_agg_desc_num` is not a host tuning knob: HalMAC
parses at most three descriptors per bulk transfer and the driver already uses
that value.

Its compiled subsets are frozen in `manifests/linux-wireless.sources` for the
core, `manifests/rtw88.sources` plus the two chip manifests for the driver
shared object, and the 76-header closure in
`manifests/linux-wireless-headers.txt`.  A refresh of the imported revisions
is its own change with the new provenance pin recorded in
`linux-wireless/README.md`, `docs/PINS.md`, `manifests/pins.md` and the source
manifests, and must re-evaluate every recorded host-port delta.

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

## The vendor repositories

The two BSD-3-Clause supplicant sources are independent git repositories,
recorded as submodules of this repository.  Each carries the complete upstream
hostap git history to the `hostap_2_12` tag, followed by commits for the
FreeBSD port patches and for this project's host-userspace adaptation.

| Repository | Default path | Rule |
|---|---|---|
| upstream wpa_supplicant 2.12, FreeBSD ports `security/wpa_supplicant` 2.12_2 source (station role only) | `third-party/wpa_supplicant` | independent git repository, checked out at the commit the parent gitlink records; history starts at `hostap_2_12` (`831364bf02710ad09c2f27d3efa92abeeb5634c0`), then nine FreeBSD port commits and the lkpi driver-row commit |
| upstream hostapd 2.12, FreeBSD ports `net/hostapd` 2.12_3 source (AP role only) | `third-party/hostapd` | independent git repository, checked out at the commit the parent gitlink records; history starts at `hostap_2_12` (`831364bf02710ad09c2f27d3efa92abeeb5634c0`), then five FreeBSD port commits and the two lkpi adaptation commits |

Rules for both repositories:

1. Do not flatten the vendor history into this repository or edit imported
   files outside its repository.  A change is a commit in the vendor repository
   naming the mechanism and the failure it prevents; the submodule pointer in
   this repository is updated in the same change.  The wpa_supplicant
   adaptation registers the host station driver row (`lkpi`); the hostapd
   adaptation registers the host AP driver row and keeps hostapd's
   hardware-feature path for it.
2. `tools/check-hostapd.sh` and `tools/check-wpa-supplicant.sh` must pass: they
   verify the parent gitlink, the complete upstream history (the `hostap_2_12`
   commit and the oldest hostap commit are ancestors), the component-only tree,
   the adaptation content, a clean checkout and the licence boundary.
3. Both repositories are built with hostap's internal BSD-3 crypto and no
   OpenSSL/TLS engine.  Both retain an upstream dual GPL-2.0/ISC
   `src/utils/radiotap.c` for fidelity; neither is in any build source list.
4. The repositories are referenced by submodules, not committed file by file.
   Their `.gitmodules` URLs are the SSH remotes of the published FreeBSD-WiFi
   repositories (`git@github.com:FreeBSD-WiFi/wpa_supplicant.git` and
   `git@github.com:FreeBSD-WiFi/hostapd.git`), checked out on branch `main`.  Each `VENDOR` is the provenance and `LICENSES.md` states its
   licence.  GPL wireless sources live in the `linux-wireless` submodule and
   its nested `drivers` submodule; tracked GPL is confined to `linuxkpi-gpl/`.

The vendor repositories start from the upstream source tree for their
component (the component program, shared `src/`, `COPYING`, `README`), record
their provenance in `VENDOR`, and carry the port and adaptation changes as
commits.  They are not patch-queue snapshots.

## Pins

- Linux wireless provenance and the firmware hashes are in `docs/PINS.md`;
  firmware is checked by `tools/fetch-firmware.sh --check`.
- LinuxKPI has no external pin: it is maintained in `linuxkpi/` and
  `linuxkpi-gpl/`.
- The vendor repositories pin the upstream tag and commit in `VENDOR`; the
  exact pin used by a build is the submodule gitlink in this repository.
- Initialize the submodules with `git submodule update --init --recursive`
  (or clone with `--recurse-submodules`) before building or running the vendor
  gates.

## What does not belong in the tree

- GPL-only sources or GPL headers outside `linux-wireless/` and
  `linuxkpi-gpl/` (the two upstream dual GPL-2.0/ISC radiotap parsers stay for
  fidelity and never enter a build);
- an unrecorded or unapproved edit to an imported tree or a vendor repository;
- firmware blobs in git;
- station or AP passphrases and any lab credential;
- a patch that only exists to make a number look better without a recorded
  mechanism.
