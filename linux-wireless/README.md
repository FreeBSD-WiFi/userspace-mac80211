# In-tree GPL wireless stack and drivers

This directory is maintained in this repository.  It vendors the Linux
cfg80211/mac80211 stack and the rtw88 and rtl8189fs drivers that the images
compile, so the build has no dependency on a Linux kernel source tree or on
the old `external/linux` fetch.

The imported bytes are from the project's Linux pin
`b98a1dfd4661670b9e16d9c74da43e0389ef7e62` (`v7.3-rc2` fork,
`github.com/KevinACoder/linux`), taken on 2026-12-16.  They are kept verbatim;
the files carry their original SPDX headers.

## Scope

| Path | Content | Files |
|---|---|---:|
| `net/wireless/` | cfg80211 source directory | 45 |
| `net/mac80211/` | mac80211 source directory | 96 |
| `drivers/net/wireless/realtek/rtw88/` | rtw88 driver directory (all chips in the upstream directory; images compile the 8822B/8821C subset in `manifests/rtw88-*.sources`) | 98 |
| `drivers/net/wireless/realtek/rtl8189fs/` | rtl8189fs driver directory (RTL8188F SDIO FullMAC, ADR-0015; zero-patch pin import; images compile the 131-unit set in `manifests/rtl8189fs.sources`) | 533 |
| `vendor/rtl8189fs/` | first-party GPL helpers for the 8189 line (`ports/rtos/obs.c`, `ports/rtos/rtl8189fs_diag.h`) and their provenance note (`README.md`); not imported Linux bytes | 3 |
| `lib/math/reciprocal_div.c`, `lib/crypto/aes.c`, `lib/crypto/fips-aes.h` | Linux library helpers linked by the GPL archive | 3 |
| `include/` | the Linux header closure the tracked sources actually include (list: `../manifests/linux-wireless-headers.txt`) | 76 |
| `COPYING` | GPL-2.0 licence text | 1 |

Only the source files listed in `manifests/linux-wireless.sources` and the
chip manifest are compiled for the rtw88 line; the 8189 line compiles
`manifests/rtl8189fs.sources` (131 units) plus the first-party `obs.c` helper
in the same driver flag world.  The rest of the directory trees is retained
for upstream fidelity and future enablement.  The 18 additional GPL headers
that shadow the BSD LinuxKPI face live separately in
[`../linuxkpi-gpl/`](../linuxkpi-gpl/README.md).

The rtl8189fs driver bytes are imported from the same Linux pin with zero
patches; its embedded NIC firmware array (20,306 B) travels as part of
`hal/rtl8188f/hal8188f_fw.c`.  The first-party GPL helper (station group-key
privacy fixup and diagnostics) lives only in `vendor/rtl8189fs/`; see
[`vendor/rtl8189fs/README.md`](vendor/rtl8189fs/README.md) for the provenance,
file counts, digest and include-root/face notes.

## Licence

The cfg80211/mac80211 sources are GPL-2.0.  The rtw88 files are
`GPL-2.0 OR BSD-3-Clause` per-file; the images link them against the GPL
cfg80211/mac80211 code, so the resulting image carries GPL-2.0 obligations.
The rtl8189fs driver is GPL-2.0 (embedded firmware included), and the
first-party helpers under `vendor/rtl8189fs/` are GPL-2.0-only by inclusion of
the vendor headers.  `COPYING` is the GPL-2.0 text.  This directory and
`linuxkpi-gpl/` are the tracked GPL locations in this repository; see the root
`LICENSE-BOUNDARY.md` and `tools/check-license.sh`.

## Updating

1. Materialize the new Linux pin in a scratch tree (or a local reference
   checkout).
2. Copy the needed source directories, `lib/math/reciprocal_div.c`,
   `lib/crypto/aes.c`, the closure headers and `COPYING` here;
   `drivers/net/wireless/realtek/rtl8189fs/` is copied whole and byte-for-byte.
3. Update the header list (`manifests/linux-wireless-headers.txt`), the source
   manifests (`linux-wireless.sources`, `rtl8189fs.sources`) and the provenance
   pin in this README (and `vendor/rtl8189fs/README.md` for the 8189 tree) in
   one commit.
4. Run `./make.rtos check-static`, `./make.rtos host-tests` and a representative
   profile build.  No external tree is consulted by the build.

The frozen source manifest is `../manifests/linux-wireless.sources`; the
project's clone hook is `tools/check-license.sh` and the documentation index is
`../docs/`.
