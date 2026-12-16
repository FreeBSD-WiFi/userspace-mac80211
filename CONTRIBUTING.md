# Contributing

This repository builds a Wi-Fi station image for the RK3568 E4AP5G1-ITX board
(FreeRTOS + CherryUSB + the Linux wireless stack behind a LinuxKPI compatibility
layer).  The board support package and CherryUSB live in the sibling BSP
repository; the GPL wireless stack and driver are imported in-tree under
`linux-wireless/`.

## Before you start

- Read `docs/ARCHITECTURE.md` (layers and the stable libusb seam) and
  `docs/BUILD.md` (how to build and run one image).
- Every image is one **profile**: edit `configs/<profile>.defconfig` (or run
  `./make.rtos menuconfig PROFILE=<profile>`), never add an environment lever.
- A compile or link command carrying `-D` is a defect: the generated config
  header is the only configuration channel.
- Do not commit `external/` content, firmware blobs or the lab WPA2 passphrase.

## Build and test

```sh
./make.rtos list                              # profiles
./make.rtos image PROFILE=rk3568-8822bu-tput  # build one image
./make.rtos check-static                      # no BSP/firmware, no toolchain
./make.rtos check PROFILE=<profile>           # full in-repo gate + image gates
```

`./make.rtos check-static` is what public CI runs.  The full gate needs the
BSP checkout, firmware (`tools/fetch-firmware.sh`) and the
`aarch64-none-elf-*` toolchain, so it runs in
the lab rather than on a public runner.  Board measurements are taken with the
bench harness and recorded outside this repository.

## Commits

- One change per commit; prefix with `wifi:` (code/build), `docs:` (readme, doc
  pages), `runs:` (a recorded round) or `skills:` (process documents).
- Subject: lowercase imperative after the prefix, at most 72 characters.
- Body: why, not what; cite the profile and the gate you ran.
- `./make.rtos hooks` installs the commit-message checker locally; CI runs the
  same checker.
- Commits are authored as `kevinacoder <kevinloudi@foxmail.com>`.  The
  maintainer pushes; contributors open pull requests.

## Pull requests

- Say which profile(s) you built and which gates you ran.
- If a measurement changed, say what was measured, on which bench, with which
  comparison - and keep unmeasured mechanisms out of causal sentences.
- Do not reformat unrelated files.
- Licence: first-party contributions are BSD-3-Clause; keep the SPDX header.

## Documentation

Public documentation is English (`README.md`); `README_zh.md` mirrors the front
page.  `docs/` describes design and procedure; measurements and lab evidence
stay outside this repository.  `tools/build/check-public-language.py` rejects
internal stage identifiers in public files.

## Licensing boundary

By contributing you agree your first-party code is licensed BSD-3-Clause.  Do
not paste vendor firmware into the repository.  GPL source and headers belong
only in the maintained import locations: `linux-wireless/` (the verbatim Linux
wireless tree and its header closure) and `linuxkpi-gpl/` (the 18 used-surface
headers).  Changes there must keep the original notice and provenance.  See
`LICENSES.md` and `docs/PATCH-POLICY.md`.
