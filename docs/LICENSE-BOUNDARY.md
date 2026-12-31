# Licence boundary

First-party code in this repository is permissively licensed.  The BSD LinuxKPI
compatibility layer and its 18 GPL-2.0 used-surface headers are maintained
in-tree (`linuxkpi/`, `linuxkpi-gpl/`).  The real wireless stack
(`cfg80211` + `mac80211`) and the `rtw88` driver are tracked in the
`linux-wireless` submodule and its nested `drivers` submodule and are GPL-2.0
(`rtw88` is GPL-2.0 OR BSD-3-Clause per file).  The `wifi-host` and
`wifi-host-ap` binaries built from this tree link that stack and load the
driver shared object, and therefore carry GPL-2.0 obligations that are the
user's to decide.  `wpa_supplicant` and `wpa_cli` link the BSD-3-Clause
wpa_supplicant tree and the first-party station port, not the GPL wireless
stack.  This page states the boundary; it is not legal advice.

## Layers

| Layer | Where | Licence | Committed here? |
|---|---|---|---|
| First-party host adapters, OSAL and tests | `host/`, `ports/`, `tests/host/` | BSD-3-Clause | yes |
| Build system and gates | `Makefile`, `Kconfig`, `configs/`, `tools/` | BSD-3-Clause | yes |
| Documentation | `README*.md`, `docs/` | prose CC-BY-4.0, code samples BSD-3-Clause | yes |
| Kconfiglib | `tools/kconfig/` | ISC | yes (vendored; provenance in `tools/kconfig/VENDOR`) |
| upstream wpa_supplicant 2.12 (FreeBSD ports source; station role) | `third-party/wpa_supplicant/` | BSD-3-Clause (one upstream dual GPL-2.0/ISC file, not built) | submodule (independent repository; full upstream history, port and adaptation commits; provenance in `VENDOR`) |
| upstream hostapd 2.12 (FreeBSD ports `net/hostapd` source; AP role) | `third-party/hostapd/` | BSD-3-Clause (one upstream dual GPL-2.0/ISC file, not built) | submodule (independent repository; full upstream history, port and adaptation commits; provenance in `VENDOR`) |
| BSD LinuxKPI compatibility layer | `linuxkpi/` | BSD-3-Clause / Apache-2.0 / MIT per file SPDX | yes (maintained in-tree) |
| GPL used-surface header overlay | `linuxkpi-gpl/` | GPL-2.0 (see `linuxkpi-gpl/COPYING`) | yes |
| Wireless stack (`cfg80211` + `mac80211`) | `linux-wireless/` | GPL-2.0 | submodule (filtered Linux mainline v7.3-rc2 history; provenance `df2908090cda`) |
| `rtw88` driver | `linux-wireless/drivers/` | GPL-2.0 OR BSD-3-Clause per file | nested submodule (filtered Linux mainline v7.3-rc2 history; host-port delta recorded) |
| Linux lib helpers and header closure | `linux-wireless/` | GPL-2.0 | submodule |
| Firmware blob | `external/firmware/` | vendor redistribution terms | no (fetched by hash) |

## Where the GPL parts live

- `linux-wireless/net/wireless/`, `linux-wireless/net/mac80211/`,
  `linux-wireless/drivers/net/wireless/realtek/rtw88/`,
  `linux-wireless/lib/math/reciprocal_div.c`,
  `linux-wireless/lib/crypto/aes.c`, the 76-header closure under `include/`
  are imported from Linux mainline v7.3-rc2 (`df2908090cda`) in the filtered
  submodule histories.  The core is upstream-identical; the nested rtw88
  repository has the one recorded host-port delta in
  `linux-wireless/README.md`.  No clang-format pass is applied.
- The two vendor supplicant repositories are BSD-3-Clause; each keeps its
  dual-licensed `src/utils/radiotap.c` out of every build source list.
- The BSD compatibility layer and its 18 GPL used-surface headers are
  maintained in `linuxkpi/` and `linuxkpi-gpl/`.
- No GPL file is placed outside `linux-wireless/` and `linuxkpi-gpl/`.
- Firmware is fetched by URL and verified by sha256; it is never committed.

A user who distributes `wifi-host` or `wifi-host-ap` is distributing a work
that includes GPL-2 components and the GPL used-surface headers in
`linuxkpi-gpl/`.  The permissive licence of the first-party files does not
change that.  Choosing the licence of the combined work, and satisfying the
GPL's source-offer obligations, is outside what this repository can decide.
`wpa_supplicant` and `wpa_cli` do not include the GPL stack, but a distribution
that pairs them with a host binary must still account for the host binary.

## What the gates enforce

`tools/check-license.sh` (run by `make check` and `make check-static`):

1. `git ls-files external` is empty;
2. tracked GPL is confined to `linuxkpi-gpl/` and the `linux-wireless`
   submodules; no other tracked file declares a GPL SPDX licence or lives on a
   GPL source path;
3. the in-tree BSD compatibility tree (`linuxkpi/`) contains no GPL file;
4. `linuxkpi-gpl/` carries the 18 used-surface headers and the project's
   `COPYING`; the `linux-wireless` submodule and its nested drivers submodule
   are present with the 76-header closure.

The two vendor supplicant repositories are verified separately by
`tools/check-wpa-supplicant.sh` and `tools/check-hostapd.sh` at their submodule
pins; the firmware hashes are verified by `tools/fetch-firmware.sh --check`.
See `docs/PATCH-POLICY.md` for the imported/vendored tree rules.

## Adding a file

- First-party file: `SPDX-License-Identifier: BSD-3-Clause` header.
- Imported or vendored file: keep its own notice and record it in `LICENSES.md`;
  do not relabel it.
- Vendor firmware and passphrases must never be committed or pasted into an
  issue.  GPL source/headers belong only in `linux-wireless/` or
  `linuxkpi-gpl/`; a change there must keep the proven licence and provenance.
