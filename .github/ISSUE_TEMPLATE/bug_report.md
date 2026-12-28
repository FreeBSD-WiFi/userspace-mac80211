---
name: Bug report
about: Something in the host build, configuration, supplicant port or TAP bridge is wrong
title: ''
labels: bug
assignees: ''
---

## What happens

<!-- One or two sentences.  Do not paste a causal explanation you have not
tested; say what you observed. -->

## How to reproduce

- Profile: `host-sta` / `host-ap`
- Command(s):
  ```sh
  make -C host station
  sudo ./build/linux-host/wifi-host --timeout 12
  ```
- Gate output (`make check-static`, `make check`, host log excerpt):
  ```
  ...
  ```

## What you expected

## Environment

- Branch/commit:
- Host OS and architecture:
- Compiler, libusb and firmware (`tools/fetch-firmware.sh --check`):
- Adapter (if the report is from hardware):
- Kernel driver bound to the adapter (if any):

## Notes

<!-- If this is a security report, do not post details here; see SECURITY.md. -->
