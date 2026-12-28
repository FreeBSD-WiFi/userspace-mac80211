# Testing

The gates answer different questions.  A result from one tier is not evidence
for another.

| Tier | Command | Answers | Needs |
|---|---|---|---|
| static | `make check-static` / `tools/ci.sh static` | do the licence boundary, documentation, vendor trees and configuration agree with the tree? | python3 and git |
| host | `make check` / `tools/ci.sh host` | do both host roles build, and does the in-process host AP runtime regression pass? | a C compiler, make, libusb-1.0 and python3 |
| full | `tools/ci.sh full` | is the firmware pin present and verified? | the host tier plus pre-fetched firmware |
| bench | the lab harness | did the radio scan, join, beacon and move bytes? | the hardware, an AP and peer, and lab credentials outside this repository |

Public CI runs `tools/ci.sh host`.  Board measurements are not part of any CI
tier and their raw evidence is kept outside this repository.

## Static gates

`tools/check-static.sh` runs:

- `tools/check-license.sh`: `external/` is not tracked; GPL is confined to
  `linux-wireless/` and `linuxkpi-gpl/`; the BSD `linuxkpi/` tree has no GPL
  file; the GPL trees carry their headers and licence text.
- `tools/check-doc-links.py`: every relative Markdown link resolves inside the
  repository.
- `tools/check-repo-shell.sh`: required release files exist, `VERSION` and
  `LICENSE` are well formed, and the documented scripts are executable.
- `tools/check-wpa-supplicant.sh` and `tools/check-hostapd.sh`: the two
  vendored supplicant trees are exactly their port-patched source plus the
  recorded local patch series, and the dual-licensed radiotap parser is not in
  any build source list.
- `tools/build/check-public-language.py`: the public documents use descriptive
  vocabulary, not private run identifiers.
- `tools/build/kconfig-gen.py --validate`: `Kconfig` and both host defconfigs
  parse, render deterministically and do not collide with the fixed stack
  configuration.

## Host build and regression

`make check` runs the static gates, then `make -C host` (both roles) and
`make -C tests/host/hostap-runtime`.  The regression links the real hostapd
2.12 runtime and driver objects against a stub cfg80211 seam; it starts, enables
and stops open and WPA2 AP configurations without a radio.

The station supplicant and the AP runtime can also be exercised with
`--init-only`, which initialises LinuxKPI, runs the module-init walk, registers
the rtw88 USB drivers and checks that the in-process nl80211 family exists.  A
real-radio scan or join needs the hardware and firmware.

## Firmware pin

`tools/ci.sh full` runs `tools/fetch-firmware.sh --check`, which verifies the
two pinned firmware blobs against the hashes recorded in
`manifests/firmware.sha256`.  The same check is available directly:

```sh
tools/fetch-firmware.sh --check
```

## Bench measurements

A bench result needs the command, the console, the firmware and image identity,
and the boot or run index.  Record the host binary build (profile and
configuration hash from its generated manifest), the adapter and firmware, the
peer AP or station, the host network setup and the exact traffic command.
Numbers from different CPUs, adapters, access points or days are not directly
comparable; say so when reporting them.
