# Licence boundary

First-party code in this repository is permissively licensed; the BSD LinuxKPI
compatibility layer and its 18 GPL-2.0 used-surface headers are maintained
in-tree (`linuxkpi/`, `linuxkpi-gpl/`).  The wireless stack, the rtw88 driver
and the opt-in rtl8189fs FullMAC driver are also tracked in-tree
(`linux-wireless/`) and are GPL-2.0 (rtw88 dual
GPL-2.0/BSD-3-Clause).  The final image therefore carries GPL-2.0 obligations
that are the user's to decide.  This page states the boundary; it is not legal
advice.

## Layers

| Layer | Where | Licence | Committed here? |
|---|---|---|---|
| First-party adapters and cases | `ports/`, `apps/`, `tests/host/` | BSD-3-Clause | yes |
| Build system and gates | `Makefile`, `make.rtos`, `Kconfig`, `configs/`, `tools/` | BSD-3-Clause | yes |
| Documentation | `README*.md`, `docs/` | prose CC-BY-4.0, code samples BSD-3-Clause | yes |
| Kconfiglib | `tools/kconfig/` | ISC | yes (vendored; provenance in `tools/kconfig/VENDOR`) |
| NXP wpa_supplicant-rtos (hostapd + wpa_supplicant) | `third-party/wpa_supplicant-rtos/` | BSD-3-Clause (one upstream dual GPL-2.0/ISC file, not built) | yes (vendored; provenance in `VENDOR`, patch series in `patches/`) |
| BSD LinuxKPI compatibility layer | `linuxkpi/` | BSD-3/Apache-2.0/MIT per file SPDX | yes (maintained in-tree; initial import from freewificam `57a7fb13`) |
| GPL used-surface header overlay | `linuxkpi-gpl/` | GPL-2.0 (see `linuxkpi-gpl/COPYING`) | yes |
| Wireless stack (`cfg80211`+`mac80211`) | `linux-wireless/` | GPL-2.0 | yes (in-tree; provenance `b98a1dfd4661`) |
| `rtw88` driver | `linux-wireless/` | GPL-2.0 OR BSD-3-Clause per file | yes (in-tree; provenance `b98a1dfd4661`) |
| `rtl8189fs` FullMAC driver (opt-in SDIO line) | `linux-wireless/` | GPL-2.0 | yes (in-tree; provenance `b98a1dfd4661`, zero patches) |
| 8189 first-party GPL helper | `linux-wireless/vendor/rtl8189fs/` | GPL-2.0-only | yes (group-key privacy fixup and diagnostic accessors) |
| Firmware blob | `external/firmware/` | vendor redistribution terms | no (fetched by hash) |
| Board support package, CherryUSB | sibling repository | Apache-2.0 (imported files keep their notices) | no |

## Where the GPL parts live

The wireless stack and driver are tracked in `linux-wireless/`:

- `net/wireless/`, `net/mac80211/`,
  `drivers/net/wireless/realtek/rtw88/`,
  `drivers/net/wireless/realtek/rtl8189fs/` (the opt-in SDIO FullMAC line),
  `lib/math/reciprocal_div.c`, `lib/crypto/aes.c`, the 76-header closure under
  `include/` and `COPYING` are imported bytes from Linux `b98a1dfd4661`; they
  are kept verbatim; the rtw88 compiled subset is frozen in
  `manifests/linux-wireless.sources`, the 8189 driver subset in
  `manifests/rtl8189fs.sources`;
- the first-party 8189 GPL helper under `linux-wireless/vendor/rtl8189fs/`
  (the group-key privacy fixup the driver's station key path needs) is tracked
  there, not in the permissive KPI or BSP world;
- the BSD compatibility layer and its 18 GPL used-surface headers are
  maintained in `linuxkpi/` and `linuxkpi-gpl/`;
- the build no longer reads a Linux kernel source tree; nothing GPL is linked
  into the BSP repository or into CherryUSB, so those stay permissive;
- firmware is fetched by URL and verified by sha256; it is never committed.

A user who distributes an image built from this tree is distributing a work
that includes GPL-2 components and the GPL used-surface headers in
`linuxkpi-gpl/`.  The permissive licence of the first-party files does not
change that.  Choosing the licence of the combined work, and satisfying the
GPL's source-offer obligations, is outside what this repository can decide.

## What the gates enforce

`tools/check-license.sh` (run by `make check` and `make check-static`):

1. `git ls-files external` is empty;
2. tracked GPL is confined to `linuxkpi-gpl/` and `linux-wireless/`; no other
   tracked file declares a GPL SPDX licence or lives on a GPL source path;
3. the in-tree BSD compatibility tree (`linuxkpi/`) contains no GPL file;
4. `linuxkpi-gpl/` carries the 18 used-surface headers and `COPYING`; and
   `linux-wireless/` carries its three source directories, 76 headers and
   `COPYING`;
5. the BSP source tree does not reference this repository's sources;
6. the remaining external pins are verified by `tools/fetch-*.sh --check`.

`tools/check-repo-shell.sh` additionally requires `LICENSE`, `LICENSES.md` and
`VERSION` to exist and be well-formed.  `./make.rtos check-no-d` and the image
gates cover the build side; `docs/PATCH-POLICY.md` covers the imported/fetched trees.

## Adding a file

- First-party file: `SPDX-License-Identifier: BSD-3-Clause` header.
- Imported file: keep its own notice and record it in `LICENSES.md`; do not
  relabel it.
- Vendor firmware and the station passphrase must never be committed or pasted
  into an issue.  GPL source/headers belong only in `linux-wireless/` or
  `linuxkpi-gpl/`; any change there must keep the proven licence and provenance.
