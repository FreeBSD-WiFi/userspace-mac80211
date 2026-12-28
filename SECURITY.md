# Security policy

## Reporting a vulnerability

This repository builds a userspace Wi-Fi station/AP binary; the code is not a
general-purpose service.  If you find a security-relevant defect (memory safety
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
- the vendored upstream supplicant trees (`third-party/wpa_supplicant/`,
  `third-party/hostapd/`) - report those upstream;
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
  vendored trees against their port and local patch hashes, and keep the
  dual-licensed radiotap parsers out of every build.
- `make check-static` verifies the profile tree and Kconfig generation, the
  documentation links, the repository shell and the public-language rules.
- `make check` builds both host roles and runs the host AP runtime regression.
- Station and AP passphrases are runtime inputs (`--psk-file`), never build
  inputs or tracked files.
