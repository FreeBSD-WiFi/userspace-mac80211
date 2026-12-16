# Licence boundary

First-party code in this repository is permissively licensed; the BSD LinuxKPI
compatibility layer and its 18 GPL-2.0 used-surface headers are maintained
in-tree (`linuxkpi/`, `linuxkpi-gpl/`).  The wireless stack it runs is GPL, and
the final image therefore carries GPL obligations that are the user's to
decide.  This page states the boundary; it is not legal advice.

## Layers

| Layer | Where | Licence | Committed here? |
|---|---|---|---|
| First-party adapters and cases | `ports/`, `apps/`, `tests/host/` | BSD-3-Clause | yes |
| Build system and gates | `Makefile`, `make.rtos`, `Kconfig`, `configs/`, `tools/` | BSD-3-Clause | yes |
| Documentation | `README*.md`, `docs/` | prose CC-BY-4.0, code samples BSD-3-Clause | yes |
| Kconfiglib | `tools/kconfig/` | ISC | yes (vendored; provenance in `tools/kconfig/VENDOR`) |
| NXP wpa_supplicant-rtos (hostapd + wpa_supplicant) | `third-party/wpa_supplicant-rtos/` | BSD-3-Clause (one upstream dual GPL-2.0/ISC file, not built) | yes (vendored; provenance in `VENDOR`, patch series in `patches/`) |
| BSD LinuxKPI compatibility layer | `linuxkpi/` | BSD-3/Apache-2.0/MIT per file SPDX | yes (maintained in-tree; initial import from freewificam `57a7fb13`) |
| GPL used-surface header overlay | `linuxkpi-gpl/` | GPL-2.0 (see `linuxkpi-gpl/COPYING`) | yes (the only tracked GPL directory) |
| Wireless stack (`cfg80211`+`mac80211`) | `external/linux/` | GPL-2.0 | no (fetched at a pin) |
| `rtw88` driver | `external/linux/` | GPL-2.0 OR BSD-3-Clause | no (fetched at a pin) |
| Firmware blob | `external/firmware/` | vendor redistribution terms | no (fetched by hash) |
| Board support package, CherryUSB | sibling repository | Apache-2.0 (imported files keep their notices) | no |

## Why the rest of the GPL parts are not here

The wireless stack and driver are used as an optional linked component, not as
repository content:

- the GPL source tree is fetched at its pin into a gitignored directory; it is
  never committed and never modified (zero patches);
- the BSD compatibility layer and its 18 GPL used-surface headers are
  maintained in-tree; the remaining GPL headers come from the Linux pin;
- the final link happens in this repository's image builder.  Nothing is
  linked into the BSP repository or into CherryUSB, so those stay permissive;
- firmware is fetched by URL and verified by sha256; it is never committed.

A user who distributes an image built from this tree is distributing a work that
is linked with GPL-2 components and includes the GPL used-surface headers in
`linuxkpi-gpl/`.  The permissive licence of the first-party files does not
change that.  Choosing the licence of the combined work, and satisfying the
GPL's source-offer obligations, is outside what this repository can decide.

## What the gates enforce

`tools/check-license.sh` (run by `make check` and `make check-static`):

1. `git ls-files external` is empty;
2. tracked GPL is confined to `linuxkpi-gpl/`; no other tracked file declares a
   GPL SPDX licence or lives on a GPL source path;
3. the in-tree BSD compatibility tree (`linuxkpi/`) contains no GPL file;
4. `linuxkpi-gpl/` carries the 18 used-surface headers and `COPYING`;
5. the BSP source tree does not reference this repository's sources;
6. the remaining external pins are verified by `tools/fetch-*.sh --check`.

`tools/check-repo-shell.sh` additionally requires `LICENSE`, `LICENSES.md` and
`VERSION` to exist and be well-formed.  `./make.rtos check-no-d` and the image
gates cover the build side; `docs/PATCH-POLICY.md` covers the external trees.

## Adding a file

- First-party file: `SPDX-License-Identifier: BSD-3-Clause` header.
- Imported file: keep its own notice and record it in `LICENSES.md`; do not
  relabel it.
- Never paste GPL source, vendor firmware or the station passphrase into this
  repository, a test fixture or an issue.  GPL headers belong only in
  `linuxkpi-gpl/`; the wireless stack, driver and remaining GPL headers stay
  in the pinned Linux tree.
