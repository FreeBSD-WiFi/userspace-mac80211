---
name: Bug report
about: Something in the build, the configuration or the image is wrong
title: ''
labels: bug
assignees: ''
---

## What happens

<!-- One or two sentences.  Do not paste a causal explanation you have not
tested; say what you observed. -->

## How to reproduce

- Profile (`./make.rtos list`): `<name>`
- Command(s):
  ```sh
  ./make.rtos image PROFILE=<name>
  ```
- Gate output (`./make.rtos check`, `check-static`, board log anchor):
  ```
  ...
  ```

## What you expected

## Environment

- Branch/commit:
- Toolchain (`aarch64-none-elf-gcc --version`):
- BSP repository commit:
- Board/device (if the report is from the bench):

## Notes

<!-- If this is a security report, do not post details here; see SECURITY.md. -->
