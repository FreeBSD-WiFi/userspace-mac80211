# Security policy

## Reporting a vulnerability

This repository builds a Wi-Fi station image for a specific board; the code is
not a general-purpose service.  If you find a security-relevant defect (memory
safety in first-party code, a credential leak, a licence-boundary violation, or
a build input that can be substituted silently), please report it privately:

- use GitHub's private vulnerability reporting for this repository
  ("Security" tab -> "Report a vulnerability"), or
- open a minimal public issue that says only "security report, please contact
  the maintainer privately" and wait for a private channel.

Do not include exploit details, credentials, firmware blobs or the lab's keys in
a public issue.

## Scope

In scope:

- first-party code in this repository (`ports/`, `apps/`, `tests/host/`,
  `tools/`, `Makefile`, `make.rtos`, `Kconfig`, `configs/`);
- the build gates and the configuration channel (e.g. a way to make an image
  whose recorded profile/hash does not match its bytes);
- licence-boundary rules: GPL source outside `linux-wireless/` and
  `linuxkpi-gpl/`, tracked `external/` content, firmware blobs in git.

Out of scope:

- the imported Linux source trees (`linux-wireless/`, `linuxkpi/`,
  `linuxkpi-gpl/`) - report those upstream (their provenance is recorded in
  `docs/PINS.md`);
- the BSP repository and CherryUSB - report them in their own repositories;
- the bench hardware, lab network and credentials.

## What to expect

- Acknowledgement within a few days.
- A fix or a documented decision in the next release notes; the changelog is
  the public record.
- Please give reasonable time to fix before public disclosure.

## Hardening already in the tree

- `tools/check-license.sh` refuses a tracked `external/` tree and GPL SPDX
  headers or source paths outside `linux-wireless/` and `linuxkpi-gpl/`.
- `tools/check-no-d.sh` refuses a configuration macro on a compile or link
  command, so an image cannot be built with a value that is not in its
  defconfig/manifest.
- `tools/check-image.sh` refuses an image with an undefined symbol, a leaked
  machine path, a missing/duplicated fingerprint, or a profile/hash that does
  not match the configuration.
- The lab WPA2 passphrase is a build input (`$STA_PSK_FILE`), never a tracked
  file; `tools/gen-sta-psk.sh` refuses a tracked destination.
