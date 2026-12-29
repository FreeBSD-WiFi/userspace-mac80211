# Security policy

## Reporting a vulnerability

This repository builds userspace Wi-Fi station/AP programs (the station role
is three cooperating processes: `wifi-host`, standard `wpa_supplicant` and
`wpa_cli`); the code is not a general-purpose service.  If you find a
security-relevant defect (memory safety
in first-party code, a credential leak, a licence-boundary violation, or a
build input that can be substituted silently), please report it privately:

- use GitHub's private vulnerability reporting for this repository
  ("Security" tab -> "Report a vulnerability"), or
- open a minimal public issue that says only "security report, please contact
  the maintainer privately" and wait for a private channel.

Do not include exploit details, credentials, firmware blobs or private lab
information in a public issue.

## Scope

In scope:

- first-party code in this repository (`host/`, `ports/`, `tests/`,
  `tools/`, `Makefile`, `Kconfig`, `configs/`, `manifests/`);
- the BSD LinuxKPI layer (`linuxkpi/`);
- the build gates and the profile-configuration channel;
- licence-boundary rules: GPL source outside `linux-wireless/` and
  `linuxkpi-gpl/`, tracked `external/` content, firmware blobs in git.

Out of scope:

- the imported Linux wireless stack and driver (`linux-wireless/`) - report
  defects upstream; provenance is recorded in `docs/PINS.md`;
- the vendor upstream supplicant repositories (`third-party/wpa_supplicant/`
  and `third-party/hostapd/`, both submodules) - report those upstream;
- radio hardware, firmware redistribution terms, and host or lab credentials.

## What to expect

- Acknowledgement within a few days.
- A fix or a documented decision in the next release notes; the changelog is
  the public record.
- Please give reasonable time to fix before public disclosure.

## Hardening already in the tree

- `tools/check-license.sh` refuses tracked `external/` content and GPL SPDX
  headers or source paths outside `linux-wireless/` and `linuxkpi-gpl/`.
- `tools/check-wpa-supplicant.sh` and `tools/check-hostapd.sh` verify both
  vendor repositories at their submodule pins, with complete upstream history
  and the port and adaptation commits, and keep the dual-licensed radiotap
  parsers out of every build.
- `make check-static` verifies the profile tree and Kconfig generation, the
  documentation links, the repository shell and the public-language rules.
- `make check` builds both host roles and runs the station-link, standard
  wpa_supplicant/wpa_cli and host AP runtime regressions.
- Station passphrases live in the runtime `wpa_supplicant.conf`; AP passphrases
  are runtime inputs (`--psk`/`--psk-file`).  Neither is a build input or a
  tracked file.
- The station link's three socket files are created mode 0600 and a live
  listener is not replaced; the control protocol rejects a magic/version
  mismatch and the private protocol messages are length-checked.
